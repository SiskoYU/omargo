#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtMath>
#include <QtTest>

#include "voice.h"

namespace {

constexpr int rate = 16000;

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Dead is also what has stopped but wasn't cleared away: in a container there
// may be nobody who does that for a program whose parent is gone.
bool alive(const QByteArray &pid) {
    QFile about("/proc/" + pid + "/stat");
    if (pid.isEmpty() || !about.open(QIODevice::ReadOnly))
        return false;
    // "123 (its name) S …", and the name may hold anything.
    const QByteArray line = about.readAll();
    return !QByteArray("ZX").contains(line.mid(line.lastIndexOf(')') + 2, 1));
}

// The hiss of a quiet room, in seconds.
QList<qint16> hiss(qreal seconds, int amplitude = 20) {
    QRandomGenerator random(7);
    QList<qint16> samples(qRound(seconds * rate));
    for (qint16 &sample : samples)
        sample = random.bounded(-amplitude, amplitude + 1);
    return samples;
}

// Something as loud as a voice, going up and down four times a second as
// syllables do.
QList<qint16> voice(qreal seconds) {
    QList<qint16> samples(qRound(seconds * rate));
    for (int i = 0; i < samples.size(); ++i)
        samples[i] = 7000 * (0.6 + 0.4 * qSin(2 * M_PI * 4 * i / rate)) * qSin(2 * M_PI * 180 * i / rate);
    return samples;
}

QByteArray au(const QList<qint16> &samples) {
    QByteArray file(24 + samples.size() * 2, Qt::Uninitialized);
    const quint32 header[] = {0x2e736e64, 24, 0xffffffff, 3, rate, 1};
    qToBigEndian<quint32>(header, 6, file.data());
    qToBigEndian<qint16>(samples.constData(), samples.size(), file.data() + 24);
    return file;
}

// Voice with programs that only pretend: the recorder plays clip.au back, and
// the transcriber keeps what it was given and answers with answer.
struct Studio {
    QTemporaryDir directory;
    QByteArray runtimeDirectory = qgetenv("XDG_RUNTIME_DIR");
    QString recorder = path("record"), transcriber = path("transcribe");

    explicit Studio(const QList<qint16> &sound = {}, const QByteArray &answer = "Open the settings.") {
        QDir(directory.path()).mkdir("runtime");
        qputenv("XDG_RUNTIME_DIR", path("runtime").toUtf8());
        write(path("clip.au"), au(sound));
        hears(answer);
        script(recorder, "echo $$ > recorder.pid\necho \"$@\" > recorder.arguments\ncat clip.au\ntouch played\nexec sleep 60\n");
        script(transcriber, "echo $$ > transcriber.pid\necho \"$@\" > transcriber.arguments\n"
                            "stat -Lc '%a %h' \"${@: -1}\" > given.stat\ncat \"${@: -1}\" > given.wav\n"
                            "cat answer\n");
    }
    ~Studio() { qputenv("XDG_RUNTIME_DIR", runtimeDirectory); }

    QString path(const QString &name) const { return directory.filePath(name); }
    void script(const QString &file, const QByteArray &body) {
        write(file, "#!/bin/bash\ncd '" + directory.path().toUtf8() + "'\n" + body);
        QFile::setPermissions(file, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    // As voxtype 1.4 prints it.
    void hears(const QByteArray &text) {
        write(path("answer"), "Loading audio file: \"/proc/self/fd/9\"\nAudio format: 16000 Hz, 1 channel(s), Int\n"
                              "Processing 35001 samples (2.19s)...\n\n" + text + "\n");
    }
    QByteArray pid(const QString &program) const { return read(path(program + ".pid")).trimmed(); }
    // How long the clip was that the transcriber got; the header is 44 bytes.
    qreal given() const { return qreal(read(path("given.wav")).size() - 44) / 2 / rate; }
    bool leftNothing() const {
        return !alive(pid("recorder")) && !alive(pid("transcriber"))
            && QDir(path("runtime")).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    }
};

// Talks until the recorder has played its clip, or has given up.
void talk(Voice &voice, const Studio &studio) {
    const QString played = studio.path("played");
    QFile::remove(played);
    voice.start();
    QVERIFY(QTest::qWaitFor([&] { return QFile::exists(played) || !voice.listening(); }));
    voice.finish();
}

} // namespace

class VoiceTests : public QObject {
    Q_OBJECT

private slots:
    void hearsWhatIsSaid() {
        Studio studio(hiss(1) + voice(1) + hiss(1.5));
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        QVERIFY(voice.available());
        QVERIFY(voice.missing().isEmpty());

        voice.start();
        QVERIFY(voice.listening());
        QTest::qWait(300);
        voice.finish();
        QVERIFY(!voice.listening());
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(heard[0][0].toString(), "Open the settings.");
        QCOMPARE(failed.size(), 0);

        QCOMPARE(read(studio.path("recorder.arguments")).trimmed(),
                 "--rate 16000 --channels 1 --format s16 --latency 40ms -");
        QVERIFY(read(studio.path("transcriber.arguments")).startsWith("--quiet --source local transcribe /proc/self/fd/"));
        QVERIFY(studio.leftNothing());
    }

    void tellsVoxtypeTheLanguage_data() {
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("told");
        QTest::newRow("Dutch") << "nl" << "--quiet --source local --language nl transcribe";
        QTest::newRow("none") << "" << "--quiet --source local transcribe";
        QTest::newRow("not a language") << "--model x" << "--quiet --source local transcribe";
    }
    void tellsVoxtypeTheLanguage() {
        QFETCH(QString, code);
        QFETCH(QString, told);
        Studio studio(hiss(0.5) + ::voice(1) + hiss(0.5));
        Voice voice(studio.recorder, studio.transcriber);
        voice.setLanguage(code);
        QSignalSpy heard(&voice, &Voice::heard);
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY2(read(studio.path("transcriber.arguments")).startsWith(told.toUtf8()), read(studio.path("transcriber.arguments")).constData());
    }

    void givesTheTranscriberOnlyTheSpeech() {
        Studio studio(hiss(1) + voice(1) + hiss(1.5));
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard);
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 1);

        // A second of speech, with a fifth of a second on either side.
        QVERIFY2(qAbs(studio.given() - 1.4) < 0.03, qPrintable(QString::number(studio.given())));
        const QByteArray wav = read(studio.path("given.wav"));
        QCOMPARE(wav.left(4), "RIFF");
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 4), quint32(wav.size() - 8));
        QCOMPARE(wav.mid(8, 8), "WAVEfmt ");
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 24), quint32(rate));
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 40), quint32(wav.size() - 44));
        // In the middle it is the voice, sample for sample.
        const QList<qint16> said = ::voice(1);
        const int from = 44 + 2 * (rate / 5 + 5000);
        QCOMPARE(qFromLittleEndian<qint16>(wav.constData() + from), said[5000]);
        // Only this user can open it, and it has no name to find it by.
        QCOMPARE(read(studio.path("given.stat")).trimmed(), "600 0");
    }

    void refusesSilence_data() {
        QTest::addColumn<QList<qint16>>("sound");
        QList<qint16> click = hiss(2);
        for (int i = 0; i < rate / 50; ++i)
            click[2000 + i] = click[28000 + i] = i % 2 ? 12000 : -12000;
        QTest::newRow("a quiet room") << hiss(2);
        QTest::newRow("a noisy one") << hiss(2, 500);
        QTest::newRow("the click of a key") << click;
        QTest::newRow("too short") << voice(0.25);
        QTest::newRow("nothing yet") << QList<qint16>();
    }
    void refusesSilence() {
        QFETCH(QList<qint16>, sound);
        Studio studio(sound, "Thank you.");
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        talk(voice, studio);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), "I didn't hear anything.");
        QCOMPARE(heard.size(), 0);
        QVERIFY(studio.pid("transcriber").isEmpty());
        QVERIFY(studio.leftNothing());
    }

    void suspectsAMutedMicrophone() {
        Studio studio(QList<qint16>(2 * rate, 0));
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy failed(&voice, &Voice::failed);
        voice.start();
        QTest::qWait(1100);
        voice.finish();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("switched on"));
    }

    void leavesOutWhatWasNotSaid_data() {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("text");
        QTest::newRow("a tag") << QByteArray("[BLANK_AUDIO]") << "";
        QTest::newRow("music") << QByteArray("(music) \xe2\x99\xaa") << "";
        QTest::newRow("only a full stop") << QByteArray(" [Muziek] .") << "";
        QTest::newRow("nothing") << QByteArray() << "";
        QTest::newRow("a tag in between") << QByteArray(" Open it *sighs* [MUSIC PLAYING] now.") << "Open it now.";
        QTest::newRow("two lines") << QByteArray(" Zoek een recept.\n En open het.") << "Zoek een recept. En open het.";
        QTest::newRow("a phone number") << QByteArray("Call (555) 010-0199.") << "Call (555) 010-0199.";
        QTest::newRow("accents") << QByteArray("Één café.") << QString::fromUtf8("Één café.");
    }
    void leavesOutWhatWasNotSaid() {
        QFETCH(QByteArray, answer);
        QFETCH(QString, text);
        Studio studio(hiss(0.5) + voice(1), answer);
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        talk(voice, studio);
        QTRY_COMPARE(heard.size() + failed.size(), 1);
        if (text.isEmpty())
            QCOMPARE(failed.value(0).value(0).toString(), "I didn't hear anything.");
        else
            QCOMPARE(heard.value(0).value(0).toString(), text);
    }

    void showsHowLoudItIs() {
        Studio studio(hiss(0.6, 500) + voice(1.4));
        // In far smaller pieces than are worth showing, 10 ms each.
        studio.script(studio.recorder, "exec 3< clip.au\nhead -c 24 <&3\n"
                                       "for i in {1..200}; do head -c 320 <&3; sleep 0.008; done\nexec sleep 60\n");
        Voice voice(studio.recorder, studio.transcriber);
        QList<qreal> levels;
        connect(&voice, &Voice::levelChanged, &voice, [&] { levels << voice.level(); });
        QSignalSpy heard(&voice, &Voice::heard);

        voice.start();
        QTRY_VERIFY(!levels.isEmpty());
        QElapsedTimer watch;
        watch.start();
        const int before = levels.size();
        QTest::qWait(1200);
        const qreal perSecond = (levels.size() - before) * 1000.0 / watch.elapsed();
        QVERIFY2(perSecond > 5 && perSecond <= 30, qPrintable(QString::number(perSecond)));
        QVERIFY(levels.first() > 0 && levels.first() < 0.4);
        QTRY_VERIFY(voice.level() > 0.7);
        for (const qreal level : std::as_const(levels))
            QVERIFY(level >= 0 && level <= 1);

        voice.finish();
        QCOMPARE(voice.level(), 0.0);
        const int after = levels.size();
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(levels.size(), after);
    }

    void cancelLeavesNothing_data() {
        QTest::addColumn<int>("moment");
        for (int moment : {0, 1, 5, 20, 100, 400, 401, 405, 420, 450, 600})
            QTest::addRow("%d ms", moment) << moment;
    }
    // finish() is after 400 ms; the transcriber takes its time.
    void cancelLeavesNothing() {
        QFETCH(int, moment);
        Studio studio(hiss(0.2) + voice(1));
        studio.script(studio.transcriber, "echo $$ > transcriber.pid\nexec sleep 60\n");
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        QElapsedTimer watch;
        watch.start();
        voice.start();
        bool finished = false;
        while (watch.elapsed() < moment) {
            if (watch.elapsed() >= 400 && !std::exchange(finished, true))
                voice.finish();
            QTest::qWait(1);
        }
        voice.cancel();
        QVERIFY(!voice.listening());
        QCOMPARE(voice.level(), 0.0);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QVERIFY(studio.leftNothing());
        QTest::qWait(50);
        QCOMPARE(heard.size() + failed.size(), 0);
    }

    // Whoever shows the microphone may close it the moment something changes.
    void canBeCancelledFromItsOwnSignals() {
        Studio studio(hiss(0.2) + voice(1));
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        const auto closing = connect(&voice, &Voice::listeningChanged, &voice, &Voice::cancel);
        voice.start();
        QVERIFY(!voice.listening());
        disconnect(closing);
        connect(&voice, &Voice::levelChanged, &voice, &Voice::cancel);
        voice.start();
        QTRY_VERIFY(!voice.listening());
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QVERIFY(studio.leftNothing());
        QCOMPARE(heard.size() + failed.size(), 0);
    }

    void startsOver() {
        Studio studio(hiss(0.2) + voice(1));
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        talk(voice, studio);
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 1);
        voice.finish();
        voice.cancel();
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 2);
        QCOMPARE(failed.size(), 0);
        QVERIFY(studio.leftNothing());
    }

    void deletingItLeavesNothing() {
        Studio studio(voice(1));
        {
            Voice voice(studio.recorder, studio.transcriber);
            voice.start();
            QTRY_VERIFY(alive(studio.pid("recorder")));
        }
        QVERIFY(studio.leftNothing());
    }

    // The user's microphone must not stay open because Omargo crashed. This
    // program runs itself with a Voice that is recording, and kills it.
    void theRecorderDiesWithTheApp() {
        Studio studio(voice(1));
        QProcess app;
        app.start(QCoreApplication::applicationFilePath(), {"--record", studio.recorder, studio.transcriber});
        QTRY_VERIFY(alive(studio.pid("recorder")));
        QTest::qWait(100);
        QVERIFY(alive(studio.pid("recorder")));
        app.kill();
        QVERIFY(app.waitForFinished());
        QTRY_VERIFY(!alive(studio.pid("recorder")));
    }

    void killsARecorderThatWillNotStop() {
        Studio studio(hiss(0.2) + voice(1));
        studio.script(studio.recorder, "trap '' TERM\necho $$ > recorder.pid\ncat clip.au\ntouch played\nexec sleep 60\n");
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard);
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(studio.leftNothing());
    }

    void stopsAfterTwoMinutes() {
        Studio studio(voice(125));
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start();
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(!voice.listening());
        QCOMPARE(studio.given(), 120.0);
    }

    void saysWhatWentWrong_data() {
        QTest::addColumn<QByteArray>("recorder");
        QTest::addColumn<QByteArray>("transcriber");
        QTest::addColumn<QString>("message");
        QTest::newRow("no sound server") << QByteArray("echo 'Host is down' >&2\nexit 1\n") << QByteArray() << "microphone";
        QTest::newRow("a program that can't run") << QByteArray("#") << QByteArray() << "microphone";
        QTest::newRow("no model") << QByteArray()
                                  << QByteArray("echo \"Error: Model not found: Model 'base' not found.\" >&2\nexit 1\n")
                                  << "omarchy voxtype model";
        QTest::newRow("a crash") << QByteArray() << QByteArray("kill -SEGV $$\n") << "voxtype doctor";
        QTest::newRow("an error") << QByteArray() << QByteArray("echo 'Open it'\nexit 1\n") << "voxtype doctor";
    }
    void saysWhatWentWrong() {
        QFETCH(QByteArray, recorder);
        QFETCH(QByteArray, transcriber);
        QFETCH(QString, message);
        Studio studio(hiss(0.2) + voice(1));
        if (recorder == "#")
            write(studio.recorder, "#!/no/such/interpreter\n");
        else if (!recorder.isEmpty())
            studio.script(studio.recorder, recorder);
        if (!transcriber.isEmpty())
            studio.script(studio.transcriber, transcriber);
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        talk(voice, studio);
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY2(failed[0][0].toString().contains(message), qPrintable(failed[0][0].toString()));
        QVERIFY(!voice.listening());
        QCOMPARE(heard.size(), 0);
        QTRY_VERIFY(studio.leftNothing());
    }

    void saysWhatIsMissing() {
        Studio studio(hiss(0.2) + voice(1));
        const QString later = studio.path("later");
        Voice voice(studio.recorder, later);
        QSignalSpy available(&voice, &Voice::availableChanged), failed(&voice, &Voice::failed), heard(&voice, &Voice::heard);
        QVERIFY(!voice.available());
        QVERIFY(voice.missing().contains("omarchy install dictation voxtype"));
        voice.start();
        QVERIFY(!voice.listening());
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), voice.missing());
        QVERIFY(Voice(studio.path("nowhere"), studio.transcriber).missing().contains("omarchy pkg add pipewire-audio"));

        // Installed in the meantime.
        QVERIFY(QFile::rename(studio.transcriber, later));
        QVERIFY(voice.available());
        talk(voice, studio);
        QCOMPARE(available.size(), 1);
        QTRY_COMPARE(heard.size(), 1);
    }

    void needsAPlaceInMemory() {
        Studio studio(hiss(0.2) + voice(1));
        qunsetenv("XDG_RUNTIME_DIR");
        Voice voice(studio.recorder, studio.transcriber);
        QSignalSpy failed(&voice, &Voice::failed);
        talk(voice, studio);
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("memory"));
    }
};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    if (arguments.value(1) == "--record") {
        Voice voice(arguments.value(2), arguments.value(3));
        voice.start();
        return app.exec();
    }
    VoiceTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "voice_tests.moc"
