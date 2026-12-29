#include "recorder.h"

#include <QFileInfo>
#include <QStandardPaths>
#include <QTimer>

#include <memory>
#include <utility>

Recorder::Recorder(const QString &command, int patience, QObject *parent)
    : QObject(parent), m_name(command), m_patience(patience) {}

// Looked up each time: Omarchy can have been updated since.
QString Recorder::command() const { return QStandardPaths::findExecutable(m_name); }

Recorder::~Recorder() {
    // To end a recording is also to save it, which may take longer than Omargo is there.
    // A process that is deleted would be killed, so these aren't.
    for (const QPointer<QProcess> &process : std::as_const(m_working)) {
        if (!process)
            continue;
        process->disconnect();
        process->setParent(nullptr);
    }
}

QList<Binds::Bind> Recorder::offers() const {
    if (command().isEmpty())
        return {};
    return {{"Start a screen recording", {}, true, "record"},
            {"Start a screen recording with the sound of this PC", {}, true, "record sound"},
            {"Start a screen recording with the microphone", {}, true, "record microphone"},
            {"Start a screen recording with the sound of this PC and the microphone", {}, true, "record sound microphone"},
            {"Stop the screen recording", {}, true, "record stop"}};
}

QProcess *Recorder::begin(const QStringList &line) {
    auto *process = new QProcess(this);
    process->setProgram(line.first());
    process->setArguments(line.mid(1));
    process->setStandardInputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    m_working.removeIf([](const QPointer<QProcess> &one) { return !one; });
    return process;
}

// Whether there is a recording now, as Omarchy itself knows it. No value: it didn't say.
void Recorder::ask(std::function<void(std::optional<bool>)> then) {
    QProcess *process = begin({command(), "--status"});
    const auto told = std::make_shared<bool>(false);
    const auto tell = [process, told, then = std::move(then)](std::optional<bool> records) {
        if (std::exchange(*told, true))
            return;
        process->deleteLater();
        then(records);
    };
    connect(process, &QProcess::finished, this, [tell](int code, QProcess::ExitStatus how) { tell(how != QProcess::NormalExit || code > 1 ? std::optional<bool>() : code == 0); });
    connect(process, &QProcess::errorOccurred, this, [tell] { tell({}); });
    QTimer::singleShot(3000, process, [tell] { tell({}); });
    process->start();
}

void Recorder::run(const QString &own, Done done) {
    if (command().isEmpty()) {
        QTimer::singleShot(0, this, [done] { done({false, false, {}, tr("Omargo knows no program on this PC that records the screen.")}); });
        return;
    }
    const bool stops = own == "record stop";
    QStringList with{"--fullscreen"};
    if (own.contains("sound"))
        with << "--with-desktop-audio";
    if (own.contains("microphone"))
        with << "--with-microphone-audio";
    const auto beginning = std::make_shared<Beginning>();
    if (!stops)
        m_beginning = beginning;
    // First as it is: the command to begin ends one that runs, and the other way round.
    ask([this, stops, with, beginning, done = Done([this, beginning, done](const Outcome &outcome) {
        if (m_beginning == beginning)
            m_beginning.reset();
        done(outcome);
    })](std::optional<bool> records) {
        if (!beginning->wanted)
            done({false, false, {}, tr("The recording was stopped before it began.")});
        else if (!records)
            done({false, false, {}, tr("Omarchy doesn't say whether the screen is being recorded, so nothing was changed.")});
        else if (*records != stops)
            done({false, true, {}, stops ? tr("The screen wasn't being recorded.") : tr("The screen is being recorded already.")});
        else if (stops)
            stop(done);
        else
            start(with, [this, beginning, done](const Outcome &outcome) {
                if (beginning->wanted || !outcome.ok)
                    return done(outcome);
                stop([beginning, done](const Outcome &ended) {
                    if (!ended.ok && beginning->goesOn)
                        beginning->goesOn();
                    done(ended);
                });
            });
    });
}

void Recorder::giveUp(std::function<void()> goesOn) {
    if (!m_beginning)
        return;
    m_beginning->wanted = false;
    m_beginning->goesOn = std::move(goesOn);
    m_beginning.reset();
}

void Recorder::start(const QStringList &with, Done done) {
    // In a place of its own, or it would end together with Omargo.
    const QString scope = m_name.contains('/') ? QString() : QStandardPaths::findExecutable("uwsm-app");
    QProcess *process = begin((scope.isEmpty() ? QStringList() : QStringList{scope, "--"}) + QStringList{command()} + with);
    m_working << process;
    process->setStandardOutputFile(QProcess::nullDevice());
    const auto told = std::make_shared<bool>(false);
    const auto see = [this, told, done] {
        if (std::exchange(*told, true))
            return;
        // Not what the command says about itself, but whether there is one now.
        ask([done](std::optional<bool> records) {
            const bool ok = records.value_or(false);
            done({ok, false, {}, ok ? QString() : tr("The recording didn't start.")});
        });
    };
    connect(process, &QProcess::finished, this, [process, see] {
        process->deleteLater();
        see();
    });
    connect(process, &QProcess::errorOccurred, this, [process, see](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        see();
    });
    QTimer::singleShot(m_patience, process, see);
    process->start();
}

void Recorder::stop(Done done) {
    QProcess *process = begin({command(), "--stop-recording"});
    m_working << process;
    const auto told = std::make_shared<bool>(false);
    const auto tell = [told, done](const Outcome &outcome) {
        if (!std::exchange(*told, true))
            done(outcome);
    };
    const auto see = [this, tell](const QString &file) {
        ask([tell, file](std::optional<bool> records) {
            const bool ok = records.has_value() && !*records;
            tell({ok, false, ok ? file : QString(), ok ? QString() : tr("The recording didn't stop.")});
        });
    };
    connect(process, &QProcess::finished, this, [process, see] {
        // The last line is where it is. Only a file with something in it counts.
        const QString last = QString::fromUtf8(process->readAllStandardOutput()).trimmed().section('\n', -1);
        const QFileInfo file(last);
        process->deleteLater();
        see(file.isAbsolute() && file.isFile() && file.size() > 0 ? last : QString());
    });
    connect(process, &QProcess::errorOccurred, this, [process, see](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        see({});
    });
    // A long one takes a while to save, and by then the recording itself is over.
    QTimer::singleShot(m_patience, process, [see] { see({}); });
    process->start();
}
