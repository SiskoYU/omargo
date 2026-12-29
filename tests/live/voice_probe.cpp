// Has the real Codex read texts aloud with one of ChatGPT's voices, on the plan
// of whoever is signed in. Nothing is heard: the sound goes into a file. Says
// how long the first sound took, and whether it was word for word.
//
//   voice_probe out.wav [--voice cove] "The folder is open." "And another one."
//
// The texts are said over one connection. With --stop it breaks off each one
// after that many milliseconds, and with --plan it says how much of the plan was
// used before and after.

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QTextStream>
#include <QTimer>

#include "codexserver.h"
#include "codexvoice.h"
#include "soundlink.h"

static QTextStream out(stdout);

// Only the percentages: the rest of the answer is the user's own.
static void sayPlan(const std::function<void()> &then) {
    auto *server = new CodexServer("codex", qApp);
    server->onGone = [](bool) { qFatal("Codex doesn't work here."); };
    server->onReady = [server, then] {
        server->request("account/rateLimits/read", {}, [server, then](const QJsonObject &result, const QJsonObject &) {
            for (const char *window : {"primary", "secondary"})
                if (const QJsonValue used = result["rateLimits"][QLatin1String(window)]["usedPercent"]; used.isDouble())
                    out << "of the plan (" << window << "): " << used.toDouble() << "%" << Qt::endl;
            server->close();
            then();
        });
    };
    server->start();
}

static void write(const QString &name, const QByteArray &samples) {
    QFile file(name);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("Can't write %s", qPrintable(name));
    QDataStream header(&file);
    header.setByteOrder(QDataStream::LittleEndian);
    file.write("RIFF");
    header << quint32(36 + samples.size());
    file.write("WAVEfmt ");
    header << quint32(16) << quint16(1) << quint16(1) << quint32(SoundLink::rate) << quint32(SoundLink::rate * 2) << quint16(2) << quint16(16);
    file.write("data");
    header << quint32(samples.size());
    file.write(samples);
}

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    QCommandLineParser options;
    options.addOption({"voice", "One of ChatGPT's.", "name", CodexVoice::voices().constFirst()});
    options.addOption({"stop", "Break off after this many ms.", "ms"});
    options.addOption({"plan", "Say what it took of the plan."});
    options.addPositionalArgument("file", "Where the sound goes.");
    options.addPositionalArgument("texts", "What to say.");
    options.addHelpOption();
    options.process(app);
    QStringList texts = options.positionalArguments();
    if (texts.size() < 2)
        options.showHelp(1);
    const QString file = texts.takeFirst();

    CodexVoice voice({"codex", options.value("voice")});
    QByteArray sound;
    QElapsedTimer time;
    qint64 first = -1;
    int trouble = 0;
    std::function<void()> next = [&] {
        if (texts.isEmpty()) {
            write(file, sound);
            voice.disconnect();
            return options.isSet("plan") ? sayPlan([&] { app.exit(trouble); }) : app.exit(trouble);
        }
        out << "\n" << (voice.isConnected() ? "connected" : "not connected yet") << ": " << texts.constFirst().left(70) << Qt::endl;
        first = -1;
        time.start();
        voice.say(texts.constFirst());
        if (options.isSet("stop"))
            QTimer::singleShot(options.value("stop").toInt(), &app, [&] {
                out << "  broken off" << Qt::endl;
                voice.stop();
                texts.removeFirst();
                next();
            });
    };
    QObject::connect(&voice, &CodexVoice::heard, &app, [&](const QByteArray &samples) {
        if (first < 0)
            out << "  first sound after " << (first = time.elapsed()) << " ms" << Qt::endl;
        sound += samples;
    });
    const auto done = [&](const QString &how) {
        const CodexVoice::Match match = CodexVoice::match(texts.constFirst(), voice.said(), true);
        out << "  " << how << " after " << time.elapsed() << " ms, " << (match.strange + match.missing == 0 ? "word for word" : QString("%1 other words, %2 left out").arg(match.strange).arg(match.missing)) << "\n  said: " << voice.said() << Qt::endl;
        texts.removeFirst();
        QTimer::singleShot(500, &app, next);
    };
    QObject::connect(&voice, &CodexVoice::finished, &app, [&] { done("ended"); });
    QObject::connect(&voice, &CodexVoice::failed, &app, [&](const QString &why, bool) {
        ++trouble;
        done("failed (" + why + ")");
    });
    QObject::connect(&voice, &CodexVoice::noted, &app, [](const QString &what) { out << "  noted: " << what << Qt::endl; });
    options.isSet("plan") ? sayPlan(next) : next();
    return app.exec();
}
