#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTimer>
#include <cmath>
#include <cstdio>

#include "pipewiremicrophone.h"
#include "voice.h"

// Listens to the default microphone for some seconds and says what comes of it.
//   microphone_probe 10                how loud it is, and who else uses it
//   microphone_probe 10 --voice nl     what is said, with Voxtype
//   microphone_probe 10 --expect       with the speakers taken out from the start
//   microphone_probe 10 --keep a.raw   keeps the sound: 48000 Hz, 16 bits, mono
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    const auto after = [&](const char *option) { return arguments.value(arguments.indexOf(option) + 1); };
    PipeWireMicrophone microphone;
    QElapsedTimer time;
    time.start();
    const auto say = [&](const QString &what) {
        std::printf("%6.2f  %s\n", time.elapsed() / 1000.0, qPrintable(what));
        std::fflush(stdout);
    };
    QFile kept(arguments.contains("--keep") ? after("--keep") : QString());
    if (!kept.fileName().isEmpty() && !kept.open(QIODevice::WriteOnly))
        return 1;
    double sum = 0;
    qint64 count = 0, all = 0;
    bool echo = false;
    QObject::connect(&microphone, &Microphone::sound, &app, [&](const QList<qint16> &samples) {
        if (all == 0)
            say("first sound");
        all += samples.size();
        kept.write(reinterpret_cast<const char *>(samples.constData()), samples.size() * 2);
        for (const qint16 one : samples)
            sum += double(one) * one;
        count += samples.size();
        if (echo != microphone.withoutEcho()) {
            echo = !echo;
            say(echo ? "the speakers are taken out" : "the speakers are left in");
        }
        if (count >= Microphone::rate / 2) {
            say(QString("%1 dB%2").arg(20 * std::log10(std::sqrt(sum / count) / 32768 + 1e-6), 0, 'f', 1).arg(microphone.playing() ? ", something plays" : ""));
            sum = count = 0;
        }
    });
    QObject::connect(&microphone, &Microphone::shared, &app, [&](bool shared) { say(shared ? "another app records" : "no other app records any more"); });
    QObject::connect(&microphone, &Microphone::lost, &app, [&] { say("lost"); });

    Voice voice(&microphone);
    if (arguments.contains("--voice")) {
        voice.setLanguage(after("--voice"));
        QObject::connect(&voice, &Voice::heard, &app, [&](const Voice::Said &what) {
            say(QString("SAID \"%1\", %2 s of sound, %3").arg(what.text).arg((what.sound.size() - 44) / 32000.0, 0, 'f', 2).arg(what.alone ? "nothing else played" : "over something else"));
        });
        QObject::connect(&voice, &Voice::speakingChanged, &app, [&] { say(voice.speaking() ? "somebody speaks" : "silence"); });
        QObject::connect(&voice, &Voice::obstacleChanged, &app, [&] { say("obstacle: " + voice.obstacle()); });
        QObject::connect(&voice, &Voice::failed, &app, [&](const QString &why) { say("failed: " + why); });
        voice.start(Voice::Always);
    } else {
        microphone.open();
    }
    if (arguments.contains("--expect"))
        microphone.expectSound(true);
    QTimer::singleShot(arguments.value(1, "5").toInt() * 1000, &app, [&] {
        microphone.close();
        say(QString("%1 s of sound").arg(double(all) / Microphone::rate, 0, 'f', 2));
        app.quit();
    });
    return app.exec();
}
