#include "secrets.h"

#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

namespace {

// secret-tool reads this much and drops the rest without failing, which would
// leave half a token in the keyring.
const int kLongest = 8191;

QStringList arguments(const QString &command, const QString &name) {
    QStringList list{command};
    if (command == "store")
        list << "--label=Omargo: " + name;
    return list << "application" << "omargo" << "name" << name;
}

} // namespace

Secrets::Secrets(const QString &program, QObject *parent)
    : QObject(parent), m_program(program.isEmpty() ? QStandardPaths::findExecutable("secret-tool") : program) {}

// A refresh token that was just renewed is worth a moment's wait at the very
// end: without it the user has to sign in again. Lookups are of no use anymore.
Secrets::~Secrets() {
    if (m_running) {
        m_running->disconnect(this);
        if (m_jobs.head().arguments.first() == "lookup" || !m_running->waitForFinished(2000))
            m_running->kill();
        m_running->waitForFinished(500);
        m_jobs.dequeue();
    }
    for (const Job &job : std::as_const(m_jobs)) {
        if (job.arguments.first() == "lookup" || !available())
            continue;
        QProcess process;
        process.start(m_program, job.arguments);
        process.write(job.input);
        process.closeWriteChannel();
        process.waitForFinished(2000);
    }
}

bool Secrets::available() const { return !m_program.isEmpty() && QFileInfo(m_program).isExecutable(); }

void Secrets::get(const QString &name, std::function<void(const QString &)> done) {
    add({arguments("lookup", name), {}, [done](bool ok, const QByteArray &output) {
        done(ok ? QString::fromUtf8(output) : QString());
    }});
}

void Secrets::set(const QString &name, const QString &value, std::function<void(bool, const QString &)> done) {
    const QByteArray input = value.toUtf8();
    if (input.size() > kLongest) {
        QTimer::singleShot(0, this, [done] { done(false, tr("This is too long to keep in your keyring.")); });
        return;
    }
    const QString trouble = available()
        ? tr("Your keyring didn't take it. Unlock your keyring and try again.")
        : tr("Omargo keeps this in your keyring, and needs “secret-tool” from the package libsecret for that.");
    add({arguments("store", name), input, [done, trouble](bool ok, const QByteArray &) {
        done(ok, ok ? QString() : trouble);
    }});
}

void Secrets::remove(const QString &name, std::function<void()> done) {
    // It also fails when there was nothing to remove, which is just as good.
    add({arguments("clear", name), {}, [done](bool, const QByteArray &) {
        if (done)
            done();
    }});
}

void Secrets::add(const Job &job) {
    m_jobs.enqueue(job);
    // Never at once, so a caller can count on its answer coming later.
    if (m_jobs.size() == 1)
        QTimer::singleShot(0, this, &Secrets::next);
}

void Secrets::next() {
    if (m_running || m_jobs.isEmpty())
        return;
    if (!available()) {
        finish(false, {});
        return;
    }
    auto *process = m_running = new QProcess(this);
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit && code == 0, process->readAllStandardOutput());
    });
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false, {});
    });
    process->start(m_program, m_jobs.head().arguments);
    // A program that can't start may already have said so.
    if (m_running != process)
        return;
    process->write(m_jobs.head().input);
    process->closeWriteChannel();
}

void Secrets::finish(bool ok, const QByteArray &output) {
    if (m_running) {
        m_running->disconnect(this);
        m_running->deleteLater();
        m_running = nullptr;
    }
    const Job job = m_jobs.dequeue();
    if (!m_jobs.isEmpty())
        QTimer::singleShot(0, this, &Secrets::next);
    job.done(ok, output);
}
