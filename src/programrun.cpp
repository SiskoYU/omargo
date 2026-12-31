#include "programrun.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>

namespace {

// Which Omargo a folder is of, which program works in it, and what that one keeps elsewhere.
const char ownerFile[] = "owner", programFile[] = "program", tracesFile[] = "traces.json";

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

qint64 numberOf(const QByteArray &who) { return who.split(' ')[0].toLongLong(); }

// Whether the one that whoIs() said this of is still there.
bool isThere(const QByteArray &who) { return !who.isEmpty() && ProgramRun::whoIs(numberOf(who)) == who; }

// Goes on when Omargo ends.
void startApart(const QString &program, const QStringList &arguments) {
    QProcess process;
    process.setProgram(program);
    process.setArguments(arguments);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.startDetached();
}

} // namespace

ProgramRun::ProgramRun(const QString &program, QObject *parent)
    : QObject(parent), m_program(program), m_port(new ToolPort(this)) {}

// Where these folders are. What a program keeps has to be thrown away also when
// Omargo was killed or the PC went off, so this outlives both.
QString ProgramRun::place() {
    const QString path = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/omargo/programs";
    if (!QDir().mkpath(path))
        return {};
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

QStringList ProgramRun::folders() {
    const QString place = ProgramRun::place();
    if (place.isEmpty())
        return {};
    QStringList folders = QDir(place).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (QString &folder : folders)
        folder.prepend(place + '/');
    return folders;
}

// Another program can have the same number after a restart of the PC, so when it started
// belongs to it.
QByteArray ProgramRun::whoIs(qint64 pid) {
    const QByteArray stat = contents(QString("/proc/%1/stat").arg(pid));
    // The name before it can have anything in it, also a bracket.
    const QList<QByteArray> facts = stat.mid(stat.lastIndexOf(')') + 2).split(' ');
    const QByteArray started = facts.value(19);
    // One that has ended stays in the list until somebody notices, and in some containers nobody does.
    if (started.isEmpty() || facts[0] == "Z" || facts[0] == "X")
        return {};
    return QByteArray::number(pid) + ' ' + started + ' ' + contents("/proc/sys/kernel/random/boot_id").trimmed();
}

bool ProgramRun::prepare(const QJsonArray &tools) {
    static const auto atTheEnd = connect(qApp, &QCoreApplication::aboutToQuit, qApp, &ProgramRun::leaveTheCleaning);
    cleanUpAfterBefore();
    const QString place = ProgramRun::place();
    if (place.isEmpty())
        return false;
    QTemporaryDir folder(place + "/XXXXXX"); // Only this user can open it.
    if (!folder.isValid())
        return false;
    folder.setAutoRemove(false);
    m_folder = QFileInfo(folder.path()).canonicalFilePath(); // As the program will call it.
    return write(ownerFile, whoIs(getpid())) && m_port->open(m_folder + "/port", tools);
}

bool ProgramRun::write(const QString &name, const QByteArray &text) const {
    const QString path = m_folder + '/' + name;
    QDir().mkpath(path.section('/', 0, -2));
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
}

QProcessEnvironment ProgramRun::environmentWithout(const QStringList &beginnings) {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const QStringList names = environment.keys();
    for (const QString &name : names)
        for (const QString &beginning : beginnings)
            if (name.startsWith(beginning))
                environment.remove(name);
    return environment;
}

QString ProgramRun::variable(const QByteArray &name) const {
    const QList<QByteArray> all = contents(QString("/proc/%1/environ").arg(m_process ? m_process->processId() : 0)).split('\0');
    for (const QByteArray &one : all)
        if (one.startsWith(name + '='))
            return QFile::decodeName(one.mid(name.size() + 1));
    return {};
}

void ProgramRun::start(const QStringList &arguments, const QProcessEnvironment &environment) {
    m_process = new QProcess(this);
    m_process->setProgram(m_program);
    m_process->setArguments(arguments);
    m_process->setProcessEnvironment(environment);
    m_process->setWorkingDirectory(m_folder);
    // It can hold pieces of a conversation, so nothing ever reads it.
    m_process->setStandardErrorFile(QProcess::nullDevice());
    // It shouldn't stay behind when Omargo crashes. It is asked to end rather than
    // killed, so it can finish writing its sign-in.
    m_process->setChildProcessModifier([parent = getpid()] {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent)
            _exit(1);
    });
    connect(m_process, &QProcess::readyReadStandardOutput, this, &ProgramRun::read);
    // This can come before start() has returned, and nobody expects to lose it there. It isn't
    // always the program that is missing: Omargo can also have too many files open.
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            gone(QStandardPaths::findExecutable(m_program).isEmpty());
    }, Qt::QueuedConnection);
    // A launcher around it exits like a shell does when it isn't there.
    connect(m_process, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus status) { gone(status == QProcess::NormalExit && code == 127); });
    m_process->start();
    write(programFile, whoIs(m_process->processId()));
}

void ProgramRun::send(const QJsonObject &message) {
    if (m_process)
        m_process->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void ProgramRun::read() {
    const QPointer<ProgramRun> alive(this);
    while (alive && m_process && m_process->canReadLine()) {
        const QJsonObject message = QJsonDocument::fromJson(m_process->readLine()).object();
        if (!message.isEmpty())
            onMessage(message);
    }
}

void ProgramRun::letGo() {
    QProcess *process = std::exchange(m_process, nullptr);
    const QString folder = std::exchange(m_folder, QString());
    if (process)
        process->disconnect(this);
    if (!process || process->state() == QProcess::NotRunning) {
        if (process)
            process->deleteLater();
        if (!folder.isEmpty())
            clean(folder);
        return;
    }
    // Deleting a running QProcess waits for it, so this one outlives us until the
    // program is gone. Only then is all that it kept there to be thrown away.
    process->setParent(nullptr);
    connect(process, &QProcess::finished, process, [process, folder] {
        clean(folder);
        process->deleteLater();
    });
    connect(process, &QProcess::errorOccurred, process, [process, folder](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        clean(folder);
        process->deleteLater();
    });
    process->closeWriteChannel();
    // Until it has started it is a copy of Omargo, signal handlers and all.
    if (process->state() == QProcess::Starting)
        connect(process, &QProcess::started, process, &QProcess::terminate);
    else
        process->terminate();
    // Antigravity takes three seconds for it.
    QTimer::singleShot(8000, process, &QProcess::kill);
}

void ProgramRun::remember(const Traces &traces) {
    write(tracesFile, QJsonDocument(QJsonObject{{"paths", QJsonArray::fromStringList(traces.paths)},
                                                {"command", QJsonArray::fromStringList(traces.command)}}).toJson(QJsonDocument::Compact));
}

void ProgramRun::clean(const QString &folder) {
    const QJsonObject traces = QJsonDocument::fromJson(contents(folder + '/' + tracesFile)).object();
    for (const QJsonValue &one : traces["paths"].toArray()) {
        const QString path = one.toString();
        if (path.startsWith('/') && !path.contains("/../") && !path.endsWith("/..") && !QFile::remove(path))
            QDir(path).removeRecursively();
    }
    const QStringList command = traces["command"].toVariant().toStringList();
    QDir(folder).removeRecursively();
    if (!command.isEmpty())
        startApart(command[0], command.mid(1));
}

// What was left behind by an Omargo that ended before the program did. One that is still
// ending would write it down again.
void ProgramRun::cleanUpAfterBefore() {
    const QStringList all = folders();
    for (const QString &folder : all)
        if (!isThere(contents(folder + '/' + ownerFile)) && !isThere(contents(folder + '/' + programFile)))
            clean(folder);
}

void ProgramRun::leaveTheCleaning() {
    // Another program than Omargo that is made of this doesn't know what that is, and would
    // start itself for it, over and over.
    if (QCoreApplication::arguments().value(1) == "clean-up")
        return;
    const QByteArray owner = whoIs(getpid());
    const QStringList all = folders();
    for (const QString &folder : all)
        if (contents(folder + '/' + ownerFile) == owner)
            return startApart(QCoreApplication::applicationFilePath(), {"clean-up", QString::fromLatin1(owner)});
}

int ProgramRun::cleanUpAfter(const QByteArray &owner) {
    // Logging out asks everything to end. This takes no longer than the program does.
    for (const int ending : {SIGTERM, SIGHUP, SIGINT})
        ::signal(ending, [](int) {});
    const auto patient = [](const std::function<bool(int tenth)> &busy) {
        for (int tenth = 0; tenth < 100; ++tenth) {
            if (!busy(tenth))
                return true;
            QThread::msleep(100);
        }
        return false;
    };
    if (!patient([&owner](int) { return isThere(owner); }))
        return 1;
    return patient([&owner](int tenth) {
        bool ending = false;
        const QStringList all = folders();
        for (const QString &folder : all) {
            if (contents(folder + '/' + ownerFile) != owner)
                continue;
            const QByteArray program = contents(folder + '/' + programFile);
            if (!isThere(program)) {
                clean(folder);
                continue;
            }
            ending = true;
            if (tenth == 80) // As long as letGo() gives it.
                ::kill(pid_t(numberOf(program)), SIGKILL);
        }
        return ending;
    }) ? 0 : 1;
}
