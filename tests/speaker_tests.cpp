#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <QProcess>
#include <csignal>

#include "speaker.h"

// With programs of its own instead of Piper and eSpeak NG, so nothing is heard.
class SpeakerTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_home = std::make_unique<QTemporaryDir>();
        QDir(m_home->path()).mkpath("voices");
        // They note down what they were given, and take a moment over it.
        script("espeak", "echo \"$*\" > espeak.args; cat > espeak.said; cat espeak.wav; echo $$ > espeak.pid; exec sleep ${WAIT:-0.1}\n");
        script("piper", "echo \"$*\" > piper.args; cat > piper.said; echo $$ > piper.pid; printf 'sound of it'\n");
        script("player", "echo \"$*\" > player.args; cat > player.heard; echo $$ > player.pid; exec sleep ${WAIT:-0.1}\n");
        write("espeak.wav", soundFile(22050, "sound of a machine"));
        qunsetenv("WAIT");
    }

    void readsOut_data() {
        QTest::addColumn<QString>("written");
        QTest::addColumn<QString>("said");
        QTest::newRow("plain") << "The folder is open." << "The folder is open.";
        QTest::newRow("marks") << "**Done.** The _new_ file is `report.odt`." << "Done. The new file is report.odt.";
        QTest::newRow("a name with underscores") << "It is my_new_file." << "It is my_new_file.";
        QTest::newRow("a link") << "See [the manual](https://example.org/a/b?c=d) for more." << "See the manual for more.";
        QTest::newRow("an address") << "It is at https://example.org/some/long/path?x=1 now." << "It is at example.org now.";
        QTest::newRow("a list") << "You have:\n\n- milk\n- bread\n\nThat is all." << "You have: milk. bread. That is all.";
        QTest::newRow("numbers") << "1. Open it\n2. Close it" << "Open it. Close it";
        QTest::newRow("a heading") << "## Weather\nIt rains." << "Weather. It rains.";
        QTest::newRow("code") << "Run this:\n```bash\nrm -rf x\n```\nThen look." << "Run this: Then look.";
        QTest::newRow("code without an end") << "Run this:\n```\nls" << "Run this:";
        QTest::newRow("a table") << "Prices:\n| a | b |\n|---|---|\n| 1 | 2 |\nThat was it." << "Prices: That was it.";
        QTest::newRow("a picture and signs") << QString::fromUtf8("Klaar 🎉 → kijk ![foto](a.png) maar.") << "Klaar kijk foto maar.";
        QTest::newRow("sums") << "2 * 3 < 7 and 7 > 6." << "2 3 < 7 and 7 > 6.";
        QTest::newRow("nothing") << "```\ncode\n```" << "";
    }
    void readsOut() {
        QFETCH(QString, written);
        QFETCH(QString, said);
        QCOMPARE(Speaker::aloud(written), said);
    }

    void knowsWhatIsForReading() {
        QVERIFY(!Speaker::isForReading("The folder is open."));
        QVERIFY(!Speaker::isForReading("You have three: milk, bread and eggs. The *bread* is old."));
        QVERIFY(!Speaker::isForReading("- milk\n- bread"));
        QVERIFY(Speaker::isForReading("See [this](https://example.org)."));
        QVERIFY(Speaker::isForReading("Run:\n```\nls\n```"));
        QVERIFY(Speaker::isForReading("| a | b |\n|---|---|\n| 1 | 2 |"));
        QVERIFY(Speaker::isForReading("1. Open it\n2. Close it"));
        QVERIFY(Speaker::isForReading("- a\n- b\n- c\n- d"));
        QVERIFY(Speaker::isForReading(QString("word ").repeated(100)));
    }

    void knowsTheLanguage_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("language");
        QTest::newRow("English") << "The folder with your downloads is open." << "en";
        QTest::newRow("Dutch") << "De map met je downloads staat open." << "nl";
        QTest::newRow("short Dutch") << "Dat is gedaan." << "nl";
        QTest::newRow("German") << "Der Ordner mit den Dateien ist jetzt offen." << "de";
        QTest::newRow("French") << "Le dossier est ouvert dans une nouvelle fenêtre." << "fr";
        QTest::newRow("Spanish") << "La carpeta está abierta y lista para ti." << "es";
        QTest::newRow("Italian") << "La cartella è aperta, non c'è altro." << "it";
        QTest::newRow("Portuguese") << "A pasta está aberta, você não precisa de mais." << "pt";
        // "Do" and "a" are words in Portuguese as well.
        QTest::newRow("an English question") << "Do you mean CNN, or a website called TNN?" << "en";
        QTest::newRow("English with little to go by") << "Do a search in Outlook" << "en";
        QTest::newRow("a Dutch question") << "Bedoel je CNN, of een website die TNN heet?" << "nl";
        QTest::newRow("a name") << "LibreOffice Calc" << "";
        QTest::newRow("nothing") << "" << "";
    }
    void knowsTheLanguage() {
        QFETCH(QString, text);
        QFETCH(QString, language);
        QCOMPARE(Speaker::languageOf(text), language);
    }

    void knowsItsOwnVoice() {
        const QString said = "The folder with your downloads is open. Shall I sort it by date?";
        QVERIFY(Speaker::isEcho("The folder with your downloads is open", said));
        QVERIFY(Speaker::isEcho("shall I sort it by date", said));
        // The microphone never gets it quite right.
        QVERIFY(Speaker::isEcho("the folder with your down lots is open", said));
        QVERIFY(Speaker::isEcho("by date", said));
        QVERIFY(Speaker::isEcho("", said));
        QVERIFY(!Speaker::isEcho("no, sort them by size please", said));
        QVERIFY(!Speaker::isEcho("open the browser and look for a train to Utrecht", said));
        QVERIFY(!Speaker::isEcho("stop", "I'll stop there."));
        QVERIFY(!Speaker::isEcho("yes", "Is that a yes?"));
    }

    // Without anything to play it on, or with a voice that breaks off, nobody has heard
    // the answer.
    void saysWhenItWasNotHeard_data() {
        QTest::addColumn<QString>("which");
        QTest::addColumn<QByteArray>("does");
        QTest::addColumn<int>("times");
        QTest::newRow("the player") << "player" << QByteArray("cat >/dev/null\nexit 1\n") << 1;
        QTest::newRow("the player, at once") << "player" << QByteArray("exit 1\n") << 1;
        QTest::newRow("the player crashes") << "player" << QByteArray("kill -9 $$\n") << 1;
        QTest::newRow("the voice") << "espeak" << QByteArray("cat >/dev/null\nexit 1\n") << 1;
        QTest::newRow("nothing wrong") << "player" << QByteArray("cat >/dev/null\n") << 0;
    }
    void saysWhenItWasNotHeard() {
        QFETCH(QString, which);
        QFETCH(QByteArray, does);
        QFETCH(int, times);
        script(which, does);
        for (const char *player : {"player.sh", ""}) {
            if (which == "player" && !*player)
                continue;
            Speaker speaker({{"/nonexistent/piper"}, path("espeak.sh"), *player ? path(player) : QString("/nonexistent/player"), {path("voices")}});
            QVERIFY(speaker.available());
            QSignalSpy unheard(&speaker, &Speaker::unheard), speaking(&speaker, &Speaker::speakingChanged);
            speaker.say("It is three o'clock.");
            QVERIFY(speaker.speaking());
            QTRY_VERIFY(!speaker.speaking());
            QCOMPARE(unheard.size(), times);
            // To stop it is what the user wants, and nothing went wrong.
            speaker.say("It is three o'clock.");
            speaker.stop();
            QTest::qWait(50);
            QCOMPARE(unheard.size(), times);
            QCOMPARE(speaking.size(), 4);
        }
    }

    void withoutAVoice() {
        Speaker speaker({{"/nonexistent/piper"}, "/nonexistent/espeak", path("player.sh"), {path("voices")}});
        QVERIFY(!speaker.available());
        speaker.say("Hello there.");
        QVERIFY(!speaker.speaking());
        // Piper alone can't say anything.
        Speaker mute({{path("piper.sh")}, "/nonexistent/espeak", path("player.sh"), {path("voices")}});
        QVERIFY(!mute.available());
        QSignalSpy available(&mute, &Speaker::availableChanged);
        voice("en_US-amy-medium", 22050);
        mute.lookAgain();
        QVERIFY(mute.available());
        QCOMPARE(available.size(), 1);
    }

    void withESpeak() {
        Speaker speaker({{"/nonexistent/piper"}, path("espeak.sh"), path("player.sh"), {path("voices")}});
        QVERIFY(speaker.available());
        QSignalSpy speaking(&speaker, &Speaker::speakingChanged);
        speaker.say("De map staat **open**, dat is het.");
        QVERIFY(speaker.speaking());
        QCOMPARE(speaker.words(), QString("De map staat open, dat is het."));
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(speaking.size(), 2);
        QCOMPARE(read("espeak.said"), QByteArray("De map staat open, dat is het.\n"));
        // By this name the microphone knows it for Omargo's own.
        QVERIFY(read("player.args").contains("omargo-voice"));
        QCOMPARE(read("espeak.args"), QByteArray("--stdout -v nl -s 165 --stdin\n"));
        // What can't be told from the text goes by what the user speaks.
        speaker.setLanguage("de");
        speaker.say("LibreOffice Calc");
        QTRY_VERIFY(!speaker.speaking());
        // It can also play it by itself.
        Speaker alone({{"/nonexistent/piper"}, path("espeak.sh"), "/nonexistent/player", {}});
        QVERIFY(alone.available());
        alone.setLanguage("fr");
        alone.say("LibreOffice Calc");
        QTRY_VERIFY(!alone.speaking());
        QCOMPARE(read("espeak.args"), QByteArray("-v fr -s 165 --stdin\n"));
        speaker.say("LibreOffice Calc");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("espeak.args"), QByteArray("--stdout -v de -s 165 --stdin\n"));
        QVERIFY(findNoChildren(speaker));
    }

    void withPiper() {
        voice("en_US-amy-medium", 22050);
        voice("nl/nl_BE/nathalie/medium/nl_BE-nathalie-medium", 16000);
        Speaker speaker({{path("piper.sh")}, path("espeak.sh"), path("player.sh"), {"/nonexistent", path("voices")}});
        speaker.say("De map staat open, dat is het.");
        QVERIFY(speaker.speaking());
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("piper.said"), QByteArray("De map staat open, dat is het.\n"));
        QVERIFY(read("piper.args").contains("nl_BE-nathalie-medium.onnx --output-raw"));
        QCOMPARE(read("player.heard"), QByteArray("sound of it"));
        QVERIFY(read("player.args").contains("--rate 16000 "));
        QVERIFY(read("player.args").endsWith(" -\n"));
        speaker.say("The folder is open and that is it.");
        QTRY_VERIFY(!speaker.speaking());
        QVERIFY(read("piper.args").contains("en_US-amy-medium.onnx"));
        QVERIFY(read("player.args").contains("--rate 22050 "));
        // There is no French voice, but a machine that speaks it.
        QFile::remove(path("piper.said"));
        speaker.say("Le dossier est ouvert dans une nouvelle fenêtre.");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("espeak.args"), QByteArray("--stdout -v fr -s 165 --stdin\n"));
        QCOMPARE(read("piper.said"), QByteArray());
    }

    void stopsAtOnce() {
        qputenv("WAIT", "30");
        voice("en_US-amy-medium", 22050);
        for (const bool piper : {false, true}) {
            const QString last = piper ? "player.pid" : "espeak.pid";
            Speaker speaker({{piper ? path("piper.sh") : QString("/nonexistent")}, path("espeak.sh"), path("player.sh"), {path("voices")}});
            speaker.say("This is the first of the two.");
            QTRY_VERIFY(!read(last).isEmpty());
            const int first = read(last).trimmed().toInt();
            QFile::remove(path(last));
            // The next one takes its place.
            QSignalSpy speaking(&speaker, &Speaker::speakingChanged);
            speaker.say("This is the second of the two.");
            QTRY_VERIFY(::kill(first, 0) != 0);
            QVERIFY(speaker.speaking());
            QTRY_VERIFY(!read(last).isEmpty());
            const int second = read(last).trimmed().toInt();
            QElapsedTimer time;
            time.start();
            speaker.stop();
            QVERIFY(!speaker.speaking());
            QTRY_VERIFY(::kill(second, 0) != 0);
            QVERIFY(time.elapsed() < 500);
            QTRY_VERIFY(findNoChildren(speaker));
            QFile::remove(path(last));
        }
    }

    // The header is no sound, and says how the rest is to be played. Through a pipe
    // it can come in pieces, and with a length that eSpeak only guessed.
    void playsOnlyTheSamples_data() {
        QTest::addColumn<QByteArray>("file");
        QTest::addColumn<int>("piece");
        QTest::addColumn<int>("rate");
        const QByteArray samples = QByteArray("RIFFdata\0\1\2\3", 12).repeated(400);
        QTest::newRow("in one go") << soundFile(22050, samples) << 0 << 22050;
        QTest::newRow("another rate") << soundFile(16000, samples) << 0 << 16000;
        QTest::newRow("the header in pieces") << soundFile(16000, samples) << 10 << 16000;
        QTest::newRow("with more in the header") << soundFile(16000, samples, "LIST" + QByteArray("\5\0\0\0", 4) + "abcde" + '\0') << 0 << 16000;
    }
    void playsOnlyTheSamples() {
        QFETCH(QByteArray, file);
        QFETCH(int, piece);
        QFETCH(int, rate);
        write("espeak.wav", file);
        if (piece)
            script("espeak", QString("cat > espeak.said\nfor i in 0 1 2 3 4; do dd if=espeak.wav bs=%1 skip=$i count=1 2>/dev/null; sleep 0.03; done\ntail -c +%2 espeak.wav\n").arg(piece).arg(5 * piece + 1).toUtf8());
        Speaker speaker({{"/nonexistent/piper"}, path("espeak.sh"), path("player.sh"), {}});
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("The folder is open.");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("player.heard"), QByteArray("RIFFdata\0\1\2\3", 12).repeated(400));
        QVERIFY(read("player.args").contains("--rate " + QByteArray::number(rate) + " --channels 1 --format s16 "));
        QCOMPARE(unheard.size(), 0);
    }

    // What makes the sound can end badly, or well and without any sound. Then the
    // other voice on this PC says it, and only when that fails too it's for the screen.
    void triesTheOtherVoiceOnce_data() {
        QTest::addColumn<QByteArray>("piper");
        QTest::addColumn<QByteArray>("espeak");
        QTest::addColumn<QByteArray>("heard");
        QTest::addColumn<int>("times");
        const QByteArray works = "cat espeak.wav\n", breaks = "exit 1\n", silent = "exit 0\n", header = "head -c 44 espeak.wav\n", part = "printf 'sou'\nexit 1\n";
        QTest::newRow("a damaged voice") << breaks << works << QByteArray("sound of a machine") << 0;
        QTest::newRow("no sound") << silent << works << QByteArray("sound of a machine") << 0;
        QTest::newRow("a crash") << QByteArray("kill -9 $$\n") << works << QByteArray("sound of a machine") << 0;
        QTest::newRow("broken off") << part << works << QByteArray("sound of a machine") << 0;
        QTest::newRow("both") << breaks << breaks << QByteArray() << 1;
        QTest::newRow("both without a sound") << silent << header << QByteArray() << 1;
        QTest::newRow("both, of which one broke off") << breaks << QByteArray("head -c 47 espeak.wav\nexit 1\n") << QByteArray("sou") << 1;
    }
    void triesTheOtherVoiceOnce() {
        QFETCH(QByteArray, piper);
        QFETCH(QByteArray, espeak);
        QFETCH(QByteArray, heard);
        QFETCH(int, times);
        voice("en_US-amy-medium", 16000);
        script("piper", "cat > piper.said; printf p >> tried\n" + piper);
        script("espeak", "cat > espeak.said; printf e >> tried\n" + espeak);
        Speaker speaker({{path("piper.sh")}, path("espeak.sh"), path("player.sh"), {path("voices")}});
        QSignalSpy unheard(&speaker, &Speaker::unheard), speaking(&speaker, &Speaker::speakingChanged);
        speaker.say("The folder is open.");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("tried"), QByteArray("pe"));
        QCOMPARE(read("piper.said"), QByteArray("The folder is open.\n"));
        QCOMPARE(read("espeak.said"), QByteArray("The folder is open.\n"));
        QCOMPARE(read("player.heard"), heard);
        QCOMPARE(unheard.size(), times);
        // For who listens it was one answer.
        QCOMPARE(speaking.size(), 2);
        // The next one gets the same chances.
        speaker.say("The folder is open.");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("tried"), QByteArray("pepe"));
        QCOMPARE(unheard.size(), 2 * times);
        // Told to stop, neither goes on, and nothing went wrong.
        speaker.say("The folder is open.");
        speaker.stop();
        QTest::qWait(100);
        QVERIFY(!speaker.speaking());
        QCOMPARE(unheard.size(), 2 * times);
        QVERIFY(findNoChildren(speaker));
    }

    // The other way round too: a voice for another language beats none at all.
    void triesPiperWhenESpeakFails() {
        voice("en_US-amy-medium", 16000);
        script("espeak", "cat > espeak.said\nexit 1\n");
        Speaker speaker({{path("piper.sh")}, path("espeak.sh"), path("player.sh"), {path("voices")}});
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("De map staat open, dat is het.");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(read("espeak.said"), QByteArray("De map staat open, dat is het.\n"));
        QCOMPARE(read("player.heard"), QByteArray("sound of it"));
        QCOMPARE(unheard.size(), 0);
    }

    // The files of the only voice are gone since.
    void saysWhenItsVoiceIsGone() {
        voice("en_US-amy-medium", 16000);
        Speaker speaker({{path("piper.sh")}, "/nonexistent/espeak", path("player.sh"), {path("voices")}});
        QVERIFY(speaker.available());
        QFile::remove(path("voices/en_US-amy-medium.onnx"));
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("The folder is open.");
        QTRY_COMPARE(unheard.size(), 1);
        QVERIFY(!speaker.speaking());
    }

    // Omargo quits, or a program is gone since.
    void leavesNothingBehind() {
        qputenv("WAIT", "30");
        int last = 0;
        {
            Speaker speaker({{"/nonexistent"}, path("espeak.sh"), path("player.sh"), {}});
            speaker.say("This is the last of it.");
            QTRY_VERIFY(!read("espeak.pid").isEmpty());
            last = read("espeak.pid").trimmed().toInt();
        }
        QVERIFY(::kill(last, 0) != 0);
        Speaker speaker({{"/nonexistent"}, path("espeak.sh"), path("player.sh"), {}});
        QFile::remove(path("espeak.sh"));
        speaker.say("This is the last of it.");
        QTRY_VERIFY(!speaker.speaking());
        speaker.lookAgain();
        QVERIFY(!speaker.available());
    }

    void doesNotGoOnForever() {
        Speaker speaker({{"/nonexistent"}, path("espeak.sh"), path("player.sh"), {}});
        speaker.say(QString("This is one sentence of many. ").repeated(100));
        QVERIFY(speaker.words().size() <= 601);
        QVERIFY(speaker.words().endsWith("many."));
        speaker.stop();
    }

private:
    static bool findNoChildren(const Speaker &speaker) {
        return QTest::qWaitFor([&] { return speaker.findChildren<QProcess *>().isEmpty(); }, 2000);
    }
    QString path(const QString &name) const { return m_home->filePath(name); }
    QByteArray read(const QString &name) const {
        QFile file(path(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    void write(const QString &name, const QByteArray &what) {
        QDir().mkpath(QFileInfo(path(name)).absolutePath());
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(what);
    }
    // As eSpeak writes it to a pipe: the lengths are a guess, far too high.
    static QByteArray soundFile(int rate, const QByteArray &samples, const QByteArray &between = {}) {
        QByteArray file("RIFF\x24\xf0\xff\x7fWAVEfmt \x10\0\0\0\1\0\1\0", 24);
        for (const quint32 number : {quint32(rate), quint32(rate * 2)})
            for (int shift = 0; shift < 32; shift += 8)
                file.append(char(number >> shift));
        return file + QByteArray("\2\0\x10\0", 4) + between + QByteArray("data\0\xf0\xff\x7f", 8) + samples;
    }
    void script(const QString &name, const QByteArray &what) {
        write(name + ".sh", "#!/bin/sh\ncd '" + m_home->path().toUtf8() + "'\n" + what);
        QFile::setPermissions(path(name + ".sh"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    void voice(const QString &name, int rate) {
        write("voices/" + name + ".onnx", "a voice");
        write("voices/" + name + ".onnx.json", "{\"audio\":{\"sample_rate\":" + QByteArray::number(rate) + "}}");
    }

    std::unique_ptr<QTemporaryDir> m_home;
};

QTEST_GUILESS_MAIN(SpeakerTests)
#include "speaker_tests.moc"
