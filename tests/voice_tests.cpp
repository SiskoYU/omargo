#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include "fakemicrophone.h"
#include "hearing.h"
#include "voice.h"

namespace {

constexpr int rate = 16000; // Of what comes out.
using Sound = FakeMicrophone::Sound;
Sound hiss(qreal seconds, int amplitude = 20) { return FakeMicrophone::hiss(seconds, amplitude); }
constexpr auto voice = FakeMicrophone::voice;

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

// Voice with a microphone and a transcriber that only pretend: the transcriber
// keeps what it was given and answers with answer.
struct Studio {
    QTemporaryDir directory;
    QByteArray runtimeDirectory = qgetenv("XDG_RUNTIME_DIR");
    QString transcriber = path("transcribe");
    FakeMicrophone microphone;

    explicit Studio(const QByteArray &answer = "Open the settings.") {
        QDir(directory.path()).mkdir("runtime");
        qputenv("XDG_RUNTIME_DIR", path("runtime").toUtf8());
        Voice::cards = {path("card")};
        // Only those that a test puts there.
        Voice::omarchys = {path("none"), path("none"), path("none")};
        Voice::hasCommand = [](const QString &) { return false; };
        hears(answer);
        script("echo $$ > transcriber.pid\necho \"$@\" > transcriber.arguments\necho >> times\n"
               "stat -Lc '%a %h' \"${@: -1}\" > given.stat\ncat \"${@: -1}\" > given.wav\ncat answer\n");
    }
    ~Studio() { qputenv("XDG_RUNTIME_DIR", runtimeDirectory); }

    QString path(const QString &name) const { return directory.filePath(name); }
    void script(const QByteArray &body) {
        write(transcriber, "#!/bin/bash\ncd '" + directory.path().toUtf8() + "'\nif [ \"$1\" = config ]; then cat languages; exit; fi\n" + body);
        QFile::setPermissions(transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    // Voxtype's own way for its dictation: it loads the model, says so, and then takes the
    // sound. It keeps what it was given, and answers with worker.
    void loadsFirst(const QByteArray &worker = "{\"ok\":true,\"text\":\"Open the mail.\",\"language\":\"en\"}", const QByteArray &engine = "whisper") {
        write(path("worker"), worker + "\n");
        write(path("engine"), engine + "\n");
        script("if [ \"$2\" = transcribe-worker ]; then echo $$ > worker.pid; echo \"$@\" >> worker.arguments; [ -e unable ] && exit 1; [ -e breaks ] && kill -KILL $$; [ -e processor ] || exec 7>card; echo READY; touch ready\n"
               "head -c 4 > count.$$; [ -s count.$$ ] || exit; head -c $((4 * $(od -An -tu4 count.$$))) > given.$$; mv given.$$ given.floats; echo >> worked\n"
               "while [ -e slow ]; do sleep 0.02; done; [ -e takes ] && sleep $(cat takes); [ -e full ] && kill -KILL $$; cat worker; exit; fi\n"
               "echo \"$@\" > transcriber.arguments\necho >> times\n"
               "if [ -e full ] && [ \"$VK_DRIVER_FILES\" != /dev/null ]; then echo >> crashed; kill -KILL $$; fi\ncat answer\n");
        QByteArray all = read(transcriber);
        all.replace("then cat languages; exit; fi", "then if [ \"$3\" = engine ]; then cat engine; else cat languages; fi; exit; fi");
        write(transcriber, all);
        QFile::setPermissions(transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    // Omarchy's own speech recognition, and what it hears or does wrong.
    void hasOmarchys(const QByteArray &hears = "Open the door.") {
        write(path("speech.gguf"), hears);
        write(path("vad.gguf"), "detector");
        Voice::omarchys = {QStringLiteral(FAKE_SPEECH), path("speech.gguf"), path("vad.gguf")};
    }
    // "samples loudest language" for each time it was asked.
    QByteArrayList omarchysHeard() const {
        const QByteArray all = read(path("speech.gguf.asked")).trimmed();
        return all.isEmpty() ? QByteArrayList() : all.split('\n');
    }
    void hasNoVoxtype() { QFile::remove(transcriber); }
    int worked() const { return read(path("worked")).size(); }
    // The model is there, and nothing was said about anything yet.
    bool isLoaded() const { return QFile::exists(path("ready")); }
    // As voxtype 1.4 prints it.
    void hears(const QByteArray &text) {
        write(path("answer"), "Loading audio file: \"/proc/self/fd/9\"\nAudio format: 16000 Hz, 1 channel(s), Int\n"
                              "Processing 35001 samples (2.19s)...\n\n" + text + "\n");
    }
    QByteArray pid() const { return read(path("transcriber.pid")).trimmed(); }
    // The languages Voxtype is set to, as it tells them.
    void understands(const QByteArray &languages) { write(path("languages"), languages + "\n"); }
    // How often it was asked.
    int times() const { return read(path("times")).size(); }
    // How long the clip was that the transcriber got; the header is 44 bytes.
    qreal given() const { return seconds(read(path("given.wav"))); }
    static qreal seconds(const QByteArray &wav) { return qreal(wav.size() - 44) / 2 / rate; }
    bool leftNothing() const {
        return !alive(pid()) && !microphone.isOpen
            && QDir(path("runtime")).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    }
};

Voice::Said said(const QSignalSpy &heard, int which = 0) { return heard.value(which).value(0).value<Voice::Said>(); }

} // namespace

class VoiceTests : public QObject {
    Q_OBJECT

private slots:
    void hearsWhatIsSaid() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        QVERIFY(voice.available());
        QVERIFY(voice.missing().isEmpty());

        voice.start();
        QVERIFY(voice.listening() && studio.microphone.isOpen);
        const qint64 before = Voice::now();
        studio.microphone.play(hiss(1) + ::voice(1) + hiss(1.5));
        voice.finish();
        QVERIFY(!voice.listening() && !studio.microphone.isOpen);
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "Open the settings.");
        QCOMPARE(said(heard).sound, read(studio.path("given.wav")));
        QVERIFY(said(heard).alone);
        QVERIFY(said(heard).began <= Voice::now() && said(heard).began > before - 3000);
        QCOMPARE(failed.size(), 0);
        QVERIFY(read(studio.path("transcriber.arguments")).startsWith("--quiet --source local transcribe /proc/self/fd/"));
        QVERIFY(studio.leftNothing());
    }

    // One of Omargo's own, next to the one that Voxtype has for everything.
    void hasAModelOfItsOwn() {
        Studio studio;
        studio.loadsFirst("{\"ok\":true,\"text\":\"Open the mail.\"}", "parakeet");
        const auto has = [&](bool small) {
            write(studio.path("models"), QByteArray("{\"engines\":{\"whisper\":{\"models\":[{\"name\":\"base\",\"installed\":true},{\"name\":\"small\",\"installed\":") + (small ? "true" : "false") + "}]}}}");
        };
        has(false);
        QByteArray all = read(studio.transcriber);
        all.replace("if [ \"$1\" = config ]", "if [ \"$1\" = info ]; then cat models; exit; fi\n"
                                              "if [ \"$1\" = setup ]; then echo \"$@\" >> setup.arguments; [ -e offline ] && exit 1; sed -i 's/false/true/' models; exit; fi\nif [ \"$1\" = config ]");
        write(studio.transcriber, all);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        const auto saysSomething = [&] {
            const qsizetype before = heard.size();
            studio.microphone.play(::voice(1) + hiss(0.4));
            QTest::qWait(150);
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), before + 1);
        };
        QCOMPARE(voice.modelState(), QString());
        voice.setModel("nonsense");
        QCOMPARE(voice.modelState(), QString());

        // Until it is there Voxtype does it as it always did.
        voice.setModel("small");
        QTRY_COMPARE(voice.modelState(), QString("missing"));
        voice.start(Voice::Always);
        QTest::qWait(100);
        saysSomething();
        QVERIFY2(!read(studio.path("transcriber.arguments")).contains("--model"), read(studio.path("transcriber.arguments")).constData());

        write(studio.path("offline"), {});
        voice.fetchModel();
        QCOMPARE(voice.modelState(), QString("fetching"));
        QTRY_VERIFY(!voice.modelTrouble().isEmpty());
        QCOMPARE(voice.modelState(), QString("missing"));
        QFile::remove(studio.path("offline"));
        voice.fetchModel();
        QVERIFY(voice.modelTrouble().isEmpty());
        QTRY_COMPARE(voice.modelState(), QString("here"));
        QCOMPARE(read(studio.path("setup.arguments")), QByteArray("setup --download --model small --no-post-install --quiet\n").repeated(2));

        // This one can be loaded beforehand, whatever Voxtype has for the rest.
        saysSomething();
        QVERIFY2(read(studio.path("worker.arguments")).startsWith("--quiet transcribe-worker --model small"), read(studio.path("worker.arguments")).constData());
        QCOMPARE(said(heard, 1).text, QString("Open the mail."));
        voice.cancel();
        write(studio.path("unable"), {});
        voice.start(Voice::Always);
        QTest::qWait(100);
        saysSomething();
        QVERIFY2(read(studio.path("transcriber.arguments")).startsWith("--quiet --source local --engine whisper --model small transcribe"), read(studio.path("transcriber.arguments")).constData());

        // And back to how it was.
        voice.setModel({});
        QCOMPARE(voice.modelState(), QString());
        saysSomething();
        QVERIFY(!read(studio.path("transcriber.arguments")).contains("--model"));
    }

    // Omarchy's own: when it is chosen, when there is nothing else, and for a Whisper that finds
    // no room on the graphics card.
    void goesByOmarchys_data() {
        QTest::addColumn<QString>("model");
        QTest::addColumn<QByteArray>("languages"); // That Voxtype is set to, or none without it.
        QTest::addColumn<QString>("language"); // That they picked in Omargo.
        QTest::addColumn<QByteArray>("card");
        QTest::addColumn<QByteArray>("hears");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QByteArray>("told");
        const QByteArray ours = "Open the door.";
        QTest::newRow("nothing else") << "" << QByteArray() << "" << QByteArray() << ours << "Open the door." << QByteArray("any");
        QTest::newRow("nothing else, a language") << "" << QByteArray() << "nl" << QByteArray() << ours << "Open the door." << QByteArray("nl");
        QTest::newRow("nothing else, another model") << "small" << QByteArray() << "en" << QByteArray() << ours << "Open the door." << QByteArray("en");
        QTest::newRow("nothing else, and it breaks down") << "" << QByteArray() << "" << QByteArray() << QByteArray("crash") << "" << QByteArray("any");
        QTest::newRow("nothing else, and it can't") << "" << QByteArray() << "" << QByteArray() << QByteArray("unable") << "" << QByteArray();
        QTest::newRow("chosen") << "omarchy" << QByteArray("en, nl") << "" << QByteArray() << ours << "Open the door." << QByteArray("any");
        QTest::newRow("chosen, one language") << "omarchy" << QByteArray("nl") << "" << QByteArray() << ours << "Open the door." << QByteArray("nl");
        QTest::newRow("chosen, as Omarchy sets Voxtype up") << "omarchy" << QByteArray("en") << "" << QByteArray() << ours << "Open the door." << QByteArray("any");
        QTest::newRow("chosen, a language it doesn't know") << "omarchy" << QByteArray("en") << "sv" << QByteArray() << ours << "Open the mail." << QByteArray();
        QTest::newRow("chosen, and it breaks down") << "omarchy" << QByteArray("en, nl") << "" << QByteArray() << QByteArray("crash") << "Open the mail." << QByteArray("any");
        QTest::newRow("chosen, and it hears nothing") << "omarchy" << QByteArray("en, nl") << "" << QByteArray() << QByteArray("nothing") << "Open the mail." << QByteArray("any");
        QTest::newRow("chosen, and it can't") << "omarchy" << QByteArray("en, nl") << "" << QByteArray() << QByteArray("unable") << "Open the mail." << QByteArray();
        QTest::newRow("Voxtype's own model") << "" << QByteArray("en, nl") << "" << QByteArray("processor") << ours << "Open the mail." << QByteArray();
        QTest::newRow("the card does") << "small" << QByteArray("en, nl") << "" << QByteArray() << ours << "Open the mail." << QByteArray();
        QTest::newRow("no card") << "small" << QByteArray("en, nl") << "" << QByteArray("processor") << ours << "Open the door." << QByteArray("any");
        QTest::newRow("no card, any language") << "small" << QByteArray("auto") << "" << QByteArray("processor") << ours << "Open the mail." << QByteArray();
        QTest::newRow("no card, a language it doesn't know") << "small" << QByteArray("en, sv") << "" << QByteArray("processor") << ours << "Open the mail." << QByteArray();
        QTest::newRow("sounds that are no words") << "omarchy" << QByteArray("en, nl") << "" << QByteArray() << QByteArray("Uh, open the, um, door, uh.") << "Open the, door." << QByteArray("any");
    }
    void goesByOmarchys() {
        QFETCH(QString, model);
        QFETCH(QByteArray, languages);
        QFETCH(QString, language);
        QFETCH(QByteArray, card);
        QFETCH(QByteArray, hears);
        QFETCH(QString, text);
        QFETCH(QByteArray, told);
        Studio studio;
        studio.hasOmarchys(hears);
        studio.loadsFirst();
        studio.hears("Open the mail.");
        studio.understands(languages);
        if (!card.isEmpty())
            write(studio.path(card), {});
        write(studio.path("models"), "{\"engines\":{\"whisper\":{\"models\":[{\"name\":\"small\",\"installed\":true}]}}}");
        QByteArray all = read(studio.transcriber);
        all.replace("if [ \"$1\" = config ]", "if [ \"$1\" = info ]; then cat models; exit; fi\nif [ \"$1\" = config ]");
        write(studio.transcriber, all);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        if (languages.isEmpty())
            studio.hasNoVoxtype();
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        QVERIFY(voice.canWrite());
        voice.setModel(model);
        voice.setLanguage(language);
        if (!model.isEmpty() && !languages.isEmpty())
            QTRY_COMPARE(voice.modelState(), QString("here"));
        for (int i = 0; i < 2; ++i) {
            // It stops listening when nothing comes of it, and can be started again.
            if (!voice.listening())
                voice.start(Voice::Always);
            QTest::qWait(150);
            studio.microphone.play(::voice(1) + hiss(0.4));
            QTest::qWait(150);
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size() + failed.size(), i + 1);
        }
        QCOMPARE(failed.size(), text.isEmpty() ? 2 : 0);
        if (!text.isEmpty())
            QCOMPARE(said(heard, 1).text, text);
        const QByteArrayList asked = studio.omarchysHeard();
        QCOMPARE(asked.isEmpty(), told.isEmpty());
        for (const QByteArray &one : asked) {
            const QByteArrayList parts = one.split(' ');
            // All of it gets there, and as loud as it was.
            QVERIFY2(parts[0].toInt() > rate && parts[1].toInt() > 1000 && parts[2] == told, one.constData());
        }
        if (text == "Open the door.")
            QVERIFY(voice.way().contains("Omarchy") && voice.recognizer() == "omarchy");
        // Once is enough to know that it doesn't work, when something else does.
        if (text == "Open the mail." && !told.isEmpty())
            QCOMPARE(asked.size(), 1);
    }

    // A few words are told the language of the time before, also where Voxtype is set to
    // English, for that is how Omarchy always set it up.
    void tellsOmarchysWhatWasSpokenBefore() {
        Studio studio;
        studio.hasOmarchys();
        studio.understands("en");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.setModel("omarchy");
        voice.expectLanguage("nl");
        voice.start(Voice::Always);
        QTest::qWait(150);
        studio.microphone.play(::voice(0.5) + hiss(0.4));
        QTest::qWait(150);
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        const QByteArrayList asked = studio.omarchysHeard();
        QVERIFY2(!asked.isEmpty() && asked.last().endsWith(" nl"), asked.join('|').constData());
    }

    // One that can't even begin isn't started over and over while they talk.
    void startsOmarchysNoMoreThanItHelps() {
        Studio studio;
        studio.hasOmarchys("unable");
        studio.hasNoVoxtype();
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy failed(&voice, &Voice::failed);
        QVERIFY(voice.modelTrouble().isEmpty());
        voice.start(Voice::Always);
        for (int i = 0; i < 20; ++i) {
            QTest::qWait(20);
            studio.microphone.play(::voice(0.25));
        }
        QTest::qWait(150);
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(failed.size(), 1);
        const QByteArray begun = read(studio.path("speech.gguf.begun"));
        QVERIFY2(!begun.isEmpty() && begun.size() <= 3, begun.constData());
        QVERIFY2(voice.modelTrouble().contains("doesn't start"), qPrintable(voice.modelTrouble()));
        // An update can have mended it.
        voice.lookAgain();
        QVERIFY(!voice.modelTrouble().isEmpty());
        voice.lookAgain(true);
        QVERIFY(voice.modelTrouble().isEmpty());
        studio.hasOmarchys("Open the door.");
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QTest::qWait(150);
        studio.microphone.play(::voice(1) + hiss(0.4));
        QTest::qWait(150);
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(voice.modelTrouble().isEmpty());
    }

    // The graphics card is full: once it is known, nobody waits for it again for a while.
    void leavesAFullCardToOmarchys_data() {
        QTest::addColumn<bool>("loadsFirst");
        QTest::newRow("with the model loaded") << true;
        QTest::newRow("the usual way") << false;
    }
    void leavesAFullCardToOmarchys() {
        QFETCH(bool, loadsFirst);
        Studio studio;
        studio.hasOmarchys();
        studio.loadsFirst();
        if (!loadsFirst)
            write(studio.path("unable"), {});
        studio.hears("Open the mail.");
        studio.understands("en, nl");
        write(studio.path("models"), "{\"engines\":{\"whisper\":{\"models\":[{\"name\":\"small\",\"installed\":true}]}}}");
        QByteArray all = read(studio.transcriber);
        all.replace("if [ \"$1\" = config ]", "if [ \"$1\" = info ]; then cat models; exit; fi\nif [ \"$1\" = config ]");
        write(studio.transcriber, all);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        write(studio.path("full"), {});
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.setModel("small");
        QTRY_COMPARE(voice.modelState(), QString("here"));
        voice.start(Voice::Always);
        QByteArray tried;
        for (int i = 0; i < 3; ++i) {
            QTest::qWait(150);
            studio.microphone.play(::voice(1) + hiss(0.4));
            QTest::qWait(150);
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), i + 1);
            QCOMPARE(said(heard, i).text, QString("Open the door."));
            const QByteArray now = read(studio.path("times")) + read(studio.path("worked"));
            if (i == 0)
                tried = now;
            else
                QCOMPARE(now, tried);
        }
    }

    // What there is to install for it changed with Omarchy, and not every language is known to all.
    void saysHowToGetIt() {
        Studio studio;
        studio.hasNoVoxtype();
        QStringList commands;
        Voice::hasCommand = [&commands](const QString &command) { return commands.contains(command); };
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QVERIFY(!voice.available() && !voice.canWrite() && voice.recognizer().isEmpty());
        QVERIFY2(voice.missing().contains("voxtype-bin") && voice.missing().contains("setup --download"), qPrintable(voice.missing()));
        commands = QStringList{"omarchy-pkg-add"};
        QVERIFY2(voice.missing().endsWith("omarchy pkg add omarchy-speech"), qPrintable(voice.missing()));
        commands << "omarchy-install-dictation-voxtype";
        QVERIFY2(voice.missing().endsWith("omarchy install dictation voxtype"), qPrintable(voice.missing()));
        commands = QStringList{"omarchy-pkg-add"};
        voice.setLanguage("sv");
        QVERIFY2(voice.missing().contains("voxtype-bin"), qPrintable(voice.missing()));

        // It is seen once it is there, without a restart.
        QSignalSpy changed(&voice, &Voice::availableChanged), model(&voice, &Voice::modelChanged);
        studio.hasOmarchys();
        voice.lookAgain();
        QVERIFY(!voice.available());
        QVERIFY2(voice.missing().contains("doesn't know Swedish") && voice.missing().contains("voxtype-bin"), qPrintable(voice.missing()));
        voice.setLanguage("nl");
        QVERIFY(voice.available() && changed.size() == 1 && model.size() >= 2);
        QCOMPARE(voice.recognizer(), QString("omarchy"));
        voice.setLanguage("sv");
        // They can still go back to one that it knows.
        QVERIFY(!voice.available() && voice.hasRecognizer());
        QCOMPARE(voice.advice()["problem"].toString(), QString("Omarchy's speech recognition doesn't know Swedish."));
        QCOMPARE(Voice::models().first().toMap().value("id").toString(), QString("omarchy"));
    }

    void leavesOutSoundsThatAreNoWords_data() {
        QTest::addColumn<QString>("heard");
        QTest::addColumn<QString>("text");
        QTest::newRow("none") << "Open the browser." << "Open the browser.";
        QTest::newRow("first") << "Uh, open the browser." << "Open the browser.";
        QTest::newRow("within") << "Open the, uh, browser." << "Open the, browser.";
        QTest::newRow("last") << "Open the browser, uh." << "Open the browser.";
        QTest::newRow("two") << "Um, uh, open the browser." << "Open the browser.";
        QTest::newRow("after a sentence") << "Open the browser. Uhm, and then the mail." << "Open the browser. And then the mail.";
        QTest::newRow("nothing else") << "Uh." << "";
        QTest::newRow("another language") << "Ähm, öffne um fünf Uhr den Browser." << "Öffne um fünf Uhr den Browser.";
        QTest::newRow("a word that looks like one") << "Um cinco, por favor." << "Um cinco, por favor.";
        QTest::newRow("counting") << "Liga para nove, um, dois, três." << "Liga para nove, um, dois, três.";
        QTest::newRow("counting, and a sound") << "Uh, nove, um, eh, dois." << "Nove, um, dois.";
        QTest::newRow("a word that begins like one") << "Open the umbrella, hum along." << "Open the umbrella, hum along.";
    }
    void leavesOutSoundsThatAreNoWords() {
        QFETCH(QString, heard);
        QFETCH(QString, text);
        QCOMPARE(Hearing::withoutFillers(heard), text);
        QCOMPARE(Hearing::withoutFillers("Um."), QString());
        QCOMPARE(Hearing::withoutFillers("Um.", "pt"), QString("Um."));
        QCOMPARE(Hearing::withoutFillers("Nove, um.", "pt"), QString("Nove, um."));
        QCOMPARE(Hearing::withoutFillers("Nove, um.", "en"), QString("Nove."));
    }

    // A model that is quick without a graphics card: as the one they chose, and instead of a
    // Whisper that finds no room on it.
    void goesByParakeet_data() {
        QTest::addColumn<QString>("model");
        QTest::addColumn<QByteArray>("languages");
        QTest::addColumn<QByteArray>("there");
        QTest::addColumn<QByteArray>("card"); // What is wrong with it.
        QTest::addColumn<bool>("isIt");
        const QString parakeet = "parakeet-tdt-0.6b-v3-Q8_0.gguf";
        QTest::newRow("chosen") << parakeet << QByteArray("en, nl") << QByteArray("parakeet") << QByteArray() << true;
        QTest::newRow("chosen, any language") << parakeet << QByteArray("auto") << QByteArray("parakeet") << QByteArray() << true;
        QTest::newRow("chosen, a language it doesn't know") << parakeet << QByteArray("en, ja") << QByteArray("parakeet") << QByteArray() << false;
        QTest::newRow("chosen, not there yet") << parakeet << QByteArray("en, nl") << QByteArray("small") << QByteArray() << false;
        QTest::newRow("the card does") << "small" << QByteArray("en, nl") << QByteArray("small parakeet") << QByteArray() << false;
        QTest::newRow("the card is full") << "small" << QByteArray("en, nl") << QByteArray("small parakeet") << QByteArray("full") << true;
        QTest::newRow("the card is full, any language") << "small" << QByteArray("auto") << QByteArray("small parakeet") << QByteArray("full") << false;
        QTest::newRow("the card is full, and it isn't there") << "small" << QByteArray("en, nl") << QByteArray("small") << QByteArray("full") << false;
        QTest::newRow("no card") << "small" << QByteArray("en, nl") << QByteArray("small parakeet") << QByteArray("processor") << true;
        QTest::newRow("Voxtype's own model") << QString() << QByteArray("en, nl") << QByteArray("small parakeet") << QByteArray("full") << false;
        QTest::newRow("it breaks down") << parakeet << QByteArray("en, nl") << QByteArray("parakeet") << QByteArray("broken") << false;
        QTest::newRow("it breaks down on a full card") << "small" << QByteArray("en, nl") << QByteArray("small parakeet") << QByteArray("full broken") << false;
    }
    void goesByParakeet() {
        QFETCH(QString, model);
        QFETCH(QByteArray, languages);
        QFETCH(QByteArray, there);
        QFETCH(QByteArray, card);
        QFETCH(bool, isIt);
        Studio studio;
        studio.loadsFirst();
        studio.understands(languages);
        for (const QByteArray &wrong : card.split(' '))
            write(studio.path(wrong), {});
        const auto one = [&](const char *name, const char *is) { return QByteArray("[{\"name\":\"") + name + "\",\"installed\":" + (there.contains(is) ? "true" : "false") + "}]"; };
        write(studio.path("models"), "{\"engines\":{\"whisper\":{\"models\":" + one("small", "small") + "},\"parakeet\":{\"models\":" + one("parakeet-tdt-0.6b-v3-Q8_0.gguf", "parakeet") + "}}}");
        QByteArray all = read(studio.transcriber);
        all.replace("if [ \"$1\" = config ]", "if [ \"$1\" = info ]; then cat models; exit; fi\n"
                                              "if [ \"$5\" = parakeet ]; then echo \"$@ $VK_DRIVER_FILES\" >> parakeet.arguments; cat \"${@: -1}\" > parakeet.wav; [ -e broken ] && exit 1; echo; echo 'Open the door.'; exit; fi\nif [ \"$1\" = config ]");
        write(studio.transcriber, all);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.setModel(model);
        if (!model.isEmpty())
            QTRY_VERIFY(!voice.modelState().isEmpty());
        voice.start(Voice::Always);
        QTest::qWait(150);
        for (int i = 0; i < 2; ++i) {
            studio.microphone.play(::voice(1) + hiss(0.4));
            QTest::qWait(150);
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), i + 1);
        }
        QCOMPARE(failed.size(), 0);
        QCOMPARE(said(heard, 1).text == "Open the door.", isIt);
        QCOMPARE(voice.way().contains("Parakeet"), isIt);
        const QByteArray asked = read(studio.path("parakeet.arguments"));
        if (card.contains("broken"))
            QCOMPARE(asked.count('\n'), 1); // Once is enough to know.
        if (!isIt)
            return;
        QVERIFY2(asked.startsWith("--quiet --source local --engine parakeet --model parakeet-tdt-0.6b-v3-Q8_0.gguf transcribe /proc/self/fd/") && asked.endsWith(" /dev/null\n"), asked.constData());
        // It hears more with some quiet around it, and what is kept of what they said is without.
        QCOMPARE(qRound((Studio::seconds(read(studio.path("parakeet.wav"))) - Studio::seconds(said(heard, 1).sound)) * 10), 6);
    }

    // It is quick enough to begin with what they said so far.
    void parakeetListensAlong() {
        Studio studio;
        studio.loadsFirst();
        studio.understands("en, nl");
        write(studio.path("models"), "{\"engines\":{\"parakeet\":{\"models\":[{\"name\":\"parakeet-tdt-0.6b-v3-Q8_0.gguf\",\"installed\":true}]}}}");
        QByteArray all = read(studio.transcriber);
        all.replace("if [ \"$1\" = config ]", "if [ \"$1\" = info ]; then cat models; exit; fi\nif [ \"$5\" = parakeet ]; then echo; echo 'Open the mail and'; exit; fi\nif [ \"$1\" = config ]");
        write(studio.transcriber, all);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QStringList soFar;
        voice.setMeanwhile([&](const Voice::Said &said) {
            soFar << said.text;
            return true;
        });
        voice.setModel("parakeet-tdt-0.6b-v3-Q8_0.gguf");
        QTRY_COMPARE(voice.modelState(), QString("here"));
        voice.start(Voice::Always);
        QTest::qWait(100);
        studio.microphone.play(::voice(3));
        QTRY_VERIFY(!soFar.isEmpty());
        QCOMPARE(soFar.first(), QString("Open the mail and"));
        QVERIFY(!QFile::exists(studio.path("worker.arguments")));
    }

    // The model is loaded while they talk, so that only the writing down is left.
    void loadsTheModelWhileTheyTalk_data() {
        QTest::addColumn<bool>("always");
        QTest::newRow("held") << false;
        QTest::newRow("always") << true;
    }
    void loadsTheModelWhileTheyTalk() {
        QFETCH(bool, always);
        Studio studio;
        studio.loadsFirst();
        studio.understands("en,nl");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.expectLanguage("nl");
        voice.setNames([] { return QStringList{"Folio"}; });
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(always ? Voice::Always : Voice::Held);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        // Nothing takes up room while it is quiet.
        studio.microphone.play(hiss(1));
        QVERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(::voice(1));
        QTRY_VERIFY(studio.isLoaded());
        QTRY_VERIFY(!voice.findChildren<QProcess *>().isEmpty());
        // Long enough for it to be over as well when the text takes longer than all of this.
        studio.microphone.play(hiss(2));
        if (!always)
            voice.finish();
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "Open the mail.");
        QCOMPARE(read(studio.path("given.floats")).size() / 4, (said(heard).sound.size() - 44) / 2);
        QCOMPARE(qFromLittleEndian<float>(read(studio.path("given.floats")).constData() + 4 * 9000), qFromLittleEndian<qint16>(said(heard).sound.constData() + 44 + 2 * 9000) / 32768.f);
        QVERIFY2(read(studio.path("worker.arguments")).startsWith("--quiet transcribe-worker --language nl --initial-prompt Ja, doe maar."), read(studio.path("worker.arguments")).constData());
        QVERIFY(read(studio.path("worker.arguments")).trimmed().endsWith("Ga door. Folio."));
        QCOMPARE(studio.times(), 0);
        QCOMPARE(failed.size(), 0);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QVERIFY(!alive(read(studio.path("worker.pid")).trimmed()));
    }

    // Then it goes the way it always went, and nothing that was said is lost.
    void doesWithoutTheLoadedModel_data() {
        QTest::addColumn<QByteArray>("worker");
        QTest::addColumn<QByteArray>("engine");
        QTest::addColumn<bool>("able");
        QTest::addColumn<int>("asked");
        QTest::newRow("another engine") << QByteArray("{\"ok\":true,\"text\":\"No\"}") << QByteArray("parakeet") << true << 0;
        QTest::newRow("it can't load") << QByteArray("{}") << QByteArray("whisper") << false << 1;
        QTest::newRow("no room for it") << QByteArray("{\"ok\":false,\"error\":\"out of memory\"}") << QByteArray("whisper") << true << 1;
        QTest::newRow("it says something else") << QByteArray("Segmentation fault") << QByteArray("whisper") << true << 1;
    }
    void doesWithoutTheLoadedModel() {
        QFETCH(QByteArray, worker);
        QFETCH(QByteArray, engine);
        QFETCH(bool, able);
        QFETCH(int, asked);
        Studio studio;
        studio.loadsFirst(worker, engine);
        if (!able)
            write(studio.path("unable"), "");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(0.5) + ::voice(1));
        if (asked > 0 && able)
            QTRY_VERIFY(studio.isLoaded());
        else
            QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "Open the settings.");
        QCOMPARE(studio.times(), 1);
        QCOMPARE(read(studio.path("worker.arguments")).count('\n'), asked);
        QCOMPARE(failed.size(), 0);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
    }

    // A sentence is told of in another way than a few words are.
    void aFewWordsBecomeASentence() {
        Studio studio;
        studio.loadsFirst();
        studio.understands("en,nl");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.expectLanguage("nl");
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(0.5) + ::voice(1));
        QTRY_VERIFY(studio.isLoaded());
        QFile::remove(studio.path("ready"));
        studio.microphone.play(::voice(3));
        QTRY_VERIFY(studio.isLoaded());
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "Open the mail.");
        const QList<QByteArray> lines = read(studio.path("worker.arguments")).trimmed().split('\n');
        QCOMPARE(lines.size(), 2);
        QVERIFY(lines[0].contains("--language nl"));
        QCOMPARE(lines[1], QByteArray("--quiet transcribe-worker"));
    }

    // While nothing can begin it isn't worth a look, and right after that it is.
    void looksOnceNothingIsInTheWay() {
        Studio studio;
        studio.loadsFirst("{\"ok\":true,\"text\":\"Open the mail and\"}");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QStringList soFar;
        bool busy = true;
        voice.setMeanwhile([&](const Voice::Said &said) {
            soFar << said.text;
            return true;
        }, [&busy] { return busy; });
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(0.5) + ::voice(0.6));
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(50);
        studio.microphone.play(::voice(1.5));
        QTest::qWait(150);
        QCOMPARE(soFar.size(), 0);
        QCOMPARE(studio.worked(), 0);
        busy = false;
        studio.microphone.play(::voice(0.05));
        QTRY_COMPARE(soFar, QStringList{"Open the mail and"});
    }

    // They go on talking, and what they said so far is there already.
    void hearsWhatWasSaidSoFar() {
        Studio studio;
        studio.loadsFirst("{\"ok\":true,\"text\":\"Open the mail and\"}");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QStringList soFar;
        bool more = true;
        voice.setMeanwhile([&](const Voice::Said &said) {
            soFar << said.text;
            return more;
        });
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        const auto talkOn = [&](qreal seconds) {
            QFile::remove(studio.path("ready"));
            studio.microphone.play(::voice(seconds));
        };
        studio.microphone.play(hiss(0.5));
        talkOn(0.6);
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(50);
        QCOMPARE(soFar.size(), 0);
        talkOn(0.6);
        QTRY_COMPARE(soFar, QStringList{"Open the mail and"});
        QCOMPARE(heard.size(), 0);
        // A pause that is no end is a moment for it as well.
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(50);
        write(studio.path("slow"), "");
        studio.microphone.play(hiss(0.3));
        QTRY_COMPARE(studio.worked(), 2);
        talkOn(0.2);
        QFile::remove(studio.path("slow"));
        QTRY_COMPARE(soFar.size(), 2);
        // Enough was heard of it, so nothing more is asked.
        more = false;
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(50);
        talkOn(1.1);
        QTRY_COMPARE(soFar.size(), 3);
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(50);
        talkOn(1.1);
        write(studio.path("worker"), "{\"ok\":true,\"text\":\"Open the mail and read it.\"}\n");
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "Open the mail and read it.");
        QCOMPARE(soFar.size(), 3);
        // The next thing they say is another one.
        studio.microphone.play(::voice(0.6));
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(50);
        studio.microphone.play(::voice(0.6));
        QTRY_COMPARE(soFar.size(), 4);
        voice.cancel();
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QVERIFY(!alive(read(studio.path("worker.pid")).trimmed()));
        QCOMPARE(heard.size(), 1);
    }

    // Voxtype broke off, and what it had written by then can be anything.
    void whatABrokenTranscriberSaysIsNothing() {
        Studio studio;
        studio.script("echo Yes\nexit 1\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.setSoundWillDo(true);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(said(heard).sound.startsWith("RIFF"));
        QCOMPARE(said(heard).text, QString());
    }

    // Voxtype is taken away or replaced while something is being said. Whoever waits
    // for the text hears that there won't be any.
    void theTranscriberGoesWhileSomethingIsSaid_data() {
        QTest::addColumn<bool>("always");
        QTest::newRow("held") << false;
        QTest::newRow("always") << true;
    }
    void theTranscriberGoesWhileSomethingIsSaid() {
        QFETCH(bool, always);
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(always ? Voice::Always : Voice::Held);
        studio.microphone.play(hiss(0.2) + ::voice(1));
        QVERIFY(QFile::remove(studio.transcriber));
        studio.microphone.play(hiss(2));
        voice.finish();
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1500);
        QVERIFY(failed[0][0].toString().contains("Voxtype"));
        QVERIFY(heard.isEmpty() && !voice.listening());
    }

    // The sound is only for an AI that was to get it from the first word on.
    void theSoundStaysHere() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.play(hiss(0.2) + ::voice(1));
        voice.setSoundWillDo(true);
        studio.microphone.play(::voice(0.5) + hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(said(heard).staysHere);
        // Nothing was being said when it changed, so what comes next is fine.
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 2);
        QVERIFY(!said(heard, 1).staysHere);
        voice.setSoundWillDo(false);
        voice.setSoundWillDo(true);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 3);
        QVERIFY(!said(heard, 2).staysHere);
        studio.microphone.play(hiss(0.2) + ::voice(1));
        voice.setSoundWillDo(false);
        voice.setSoundWillDo(true);
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 4);
        QVERIFY(said(heard, 3).staysHere);
    }

    void tellsVoxtypeTheLanguage_data() {
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("told");
        QTest::newRow("Dutch") << "nl" << "--quiet --source local --language nl --initial-prompt Ja, doe maar.";
        QTest::newRow("none") << "" << "--quiet --source local transcribe";
        QTest::newRow("not a language") << "--model x" << "--quiet --source local transcribe";
    }
    void tellsVoxtypeTheLanguage() {
        QFETCH(QString, code);
        QFETCH(QString, told);
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.setLanguage(code);
        QSignalSpy heard(&voice, &Voice::heard);
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY2(read(studio.path("transcriber.arguments")).startsWith(told.toUtf8()), read(studio.path("transcriber.arguments")).constData());
    }

    // "Ja, doe maar" was heard as "Yeah, do more". But "no, CNN" became "não se
    // enan", when the answer before it had looked Portuguese.
    void goesByTheLanguageOfBefore_data() {
        QTest::addColumn<double>("seconds");
        QTest::addColumn<QByteArray>("languages");
        QTest::addColumn<QString>("chosen");
        QTest::addColumn<QString>("told");
        const QString plain = "--quiet --source local transcribe", dutch = "--quiet --source local --language nl --initial-prompt Ja, doe maar.";
        QTest::newRow("a few words") << 1.0 << QByteArray("en,nl") << "" << dutch;
        QTest::newRow("a sentence, which can be told by itself") << 4.0 << QByteArray("en,nl") << "" << plain;
        QTest::newRow("any language") << 1.0 << QByteArray("auto") << "" << dutch;
        QTest::newRow("a language the user doesn't speak") << 1.0 << QByteArray("en,de") << "" << plain;
        QTest::newRow("only one language") << 1.0 << QByteArray("en") << "" << plain;
        QTest::newRow("nobody knows which") << 1.0 << QByteArray() << "" << plain;
        QTest::newRow("the user chose one") << 1.0 << QByteArray("en,nl") << "de" << "--quiet --source local --language de transcribe";
        QTest::newRow("a sentence, in the chosen one") << 4.0 << QByteArray("en,nl") << "nl" << "--quiet --source local --language nl transcribe";
    }
    void goesByTheLanguageOfBefore() {
        QFETCH(double, seconds);
        QFETCH(QByteArray, languages);
        QFETCH(QString, chosen);
        QFETCH(QString, told);
        Studio studio;
        studio.understands(languages);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.setLanguage(chosen);
        voice.expectLanguage("nl");
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start();
        // It was asked for its languages first.
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(1) + ::voice(seconds) + hiss(1.5));
        voice.finish();
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY2(read(studio.path("transcriber.arguments")).startsWith(told.toUtf8()), read(studio.path("transcriber.arguments")).constData());
    }

    // Told that it is English, Voxtype makes English of what is Dutch as well. It
    // hears by itself that it is, as long as it has only a few to choose from.
    void hearsEnglishByItself_data() {
        QTest::addColumn<QByteArray>("languages");
        QTest::addColumn<QString>("told");
        QTest::newRow("between two") << QByteArray("en,nl") << "--quiet --source local transcribe";
        QTest::newRow("between all of them") << QByteArray("auto") << "--quiet --source local --language en transcribe";
    }
    void hearsEnglishByItself() {
        QFETCH(QByteArray, languages);
        QFETCH(QString, told);
        Studio studio;
        studio.understands(languages);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.expectLanguage("en");
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start();
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(1) + ::voice(1) + hiss(1.5));
        voice.finish();
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY2(read(studio.path("transcriber.arguments")).startsWith(told.toUtf8()), read(studio.path("transcriber.arguments")).constData());
    }

    // The same sound, in another language, by itself and with the words that are awaited.
    void hearsTheSameOnceMore() {
        Studio studio;
        studio.script("echo \"$@\" >> all.arguments\ncat \"${@: -1}\" > given.wav\ncase \"$*\" in *prompt*) echo Discard. ;; *) echo Disco. ;; esac\n");
        auto voice = std::make_unique<Voice>(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(voice.get(), &Voice::heard);
        auto asker = std::make_unique<QObject>();
        QStringList came;
        const auto then = [&](const QString &plain, const QString &guess) { came << plain + '/' + guess; };
        const QByteArray sound = "RIFF and what was said";
        voice->hearAgain(sound, "en", {"Discard", "Save"}, asker.get(), then);
        QTRY_COMPARE(came, QStringList{"Disco./Discard."});
        const QByteArray all = read(studio.path("all.arguments"));
        QVERIFY(all.contains("--quiet --source local --language en transcribe /proc/self/fd/") && all.contains("--quiet --source local --language en --initial-prompt Discard, Save. transcribe /proc/self/fd/"));
        QCOMPARE(read(studio.path("given.wav")), sound);
        voice->hearAgain(sound, {}, {"Discard"}, asker.get(), then);
        QTRY_COMPARE(came.size(), 2);
        QVERIFY(read(studio.path("all.arguments")).contains("\n--quiet --source local transcribe"));
        // What was written before it broke off can be anything, and films end in thanks.
        studio.script("case \"$*\" in *prompt*) echo Discard.; exit 1 ;; *) echo Thank you. ;; esac\n");
        voice->hearAgain(sound, "en", {"Discard"}, asker.get(), then);
        QTRY_COMPARE(came.size(), 3);
        QCOMPARE(came.last(), QString("/"));
        // Nobody to tell any more, and without Voxtype there is nothing to tell.
        voice->hearAgain(sound, "en", {"Discard"}, asker.get(), then);
        asker = std::make_unique<QObject>();
        QTRY_VERIFY(voice->findChildren<QProcess *>().isEmpty());
        QFile::remove(studio.transcriber);
        voice->hearAgain(sound, "en", {"Discard"}, asker.get(), then);
        QTRY_COMPARE(came.size(), 4);
        QCOMPARE(came.last(), QString("/"));
        // It ends with the voice itself.
        studio.script("exec sleep 30\n");
        voice->hearAgain(sound, "en", {"Discard"}, asker.get(), then);
        voice.reset();
        QCOMPARE(came.size(), 4);
        QCOMPARE(heard.size(), 0);
        QVERIFY(QDir(studio.path("runtime")).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot));
        QVERIFY(Voice::isShort(QByteArray(44 + 2 * 2 * rate, 0)) && !Voice::isShort(QByteArray(44 + 3 * 2 * rate, 0)));
    }

    // "Switch to Sol" was written down as "which is cool".
    void tellsVoxtypeTheNames() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QStringList names{"Omawrite", "Sol", "Omargo"};
        voice.setNames([&] { return names; });
        QSignalSpy heard(&voice, &Voice::heard);
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(read(studio.path("transcriber.arguments")).startsWith("--quiet --source local --initial-prompt Omawrite, Sol, Omargo. transcribe"));
        voice.setLanguage("nl");
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 2);
        QVERIFY(read(studio.path("transcriber.arguments")).contains("Ga door. Omawrite, Sol, Omargo. transcribe"));
        names.clear();
        voice.setLanguage({});
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), 3);
        QVERIFY(read(studio.path("transcriber.arguments")).startsWith("--quiet --source local transcribe"));
    }

    void givesTheTranscriberOnlyTheSpeech() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start();
        studio.microphone.play(hiss(1) + ::voice(1) + hiss(1.5));
        voice.finish();
        QTRY_COMPARE(heard.size(), 1);

        // A second of speech, with some room on either side.
        QVERIFY2(qAbs(studio.given() - 1.5) < 0.05, qPrintable(QString::number(studio.given())));
        const QByteArray wav = read(studio.path("given.wav"));
        QCOMPARE(wav.left(4), "RIFF");
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 4), quint32(wav.size() - 8));
        QCOMPARE(wav.mid(8, 8), "WAVEfmt ");
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 24), quint32(rate));
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 40), quint32(wav.size() - 44));
        // In the middle it is as loud as the voice.
        int loudest = 0;
        for (int i = 0; i < rate / 4; ++i)
            loudest = qMax(loudest, qAbs(int(qFromLittleEndian<qint16>(wav.constData() + 44 + 2 * (rate / 2 + i)))));
        QVERIFY2(qAbs(loudest - 7000) < 150, qPrintable(QString::number(loudest)));
        // Only this user can open it, and it has no name to find it by.
        QCOMPARE(read(studio.path("given.stat")).trimmed(), "600 0");
    }

    // What 16000 samples a second can't hold would come out as something else.
    void leavesOutWhatIsTooHigh() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        Sound whistle(Microphone::rate);
        for (int i = 0; i < whistle.size(); ++i)
            whistle[i] = 8000 * qSin(2 * M_PI * 12000 * i / Microphone::rate);
        voice.start();
        studio.microphone.play(whistle);
        voice.finish();
        QTRY_COMPARE(heard.size(), 1);
        const QByteArray wav = said(heard).sound;
        for (int i = rate / 4; i < rate / 2; ++i)
            QVERIFY(qAbs(int(qFromLittleEndian<qint16>(wav.constData() + 44 + 2 * i))) < 80);
    }

    void refusesSilence_data() {
        QTest::addColumn<Sound>("sound");
        Sound click = hiss(2);
        for (int i = 0; i < Microphone::rate / 50; ++i)
            click[6000 + i] = click[80000 + i] = i % 2 ? 12000 : -12000;
        QTest::newRow("a quiet room") << hiss(2, 20);
        QTest::newRow("a noisy one") << hiss(2, 500);
        QTest::newRow("the click of a key") << click;
        QTest::newRow("too short") << voice(0.08);
        QTest::newRow("nothing yet") << Sound();
    }
    void refusesSilence() {
        QFETCH(Sound, sound);
        Studio studio("Thank you.");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start();
        studio.microphone.play(sound);
        voice.finish();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().startsWith("I didn't hear anything."));
        QCOMPARE(heard.size(), 0);

        // With the microphone open there is nobody waiting to be told.
        voice.start(Voice::Always);
        studio.microphone.play(sound + hiss(2));
        QTest::qWait(50);
        QCOMPARE(heard.size(), 0);
        QCOMPARE(failed.size(), 1);
        QVERIFY(voice.listening());
        voice.cancel();
        QVERIFY(studio.pid().isEmpty());
        QVERIFY(studio.leftNothing());
    }

    void suspectsAMutedMicrophone() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy failed(&voice, &Voice::failed);
        voice.start();
        studio.microphone.play(Sound(2 * Microphone::rate, 0));
        voice.finish();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("switched on"));

        voice.start(Voice::Always);
        QCOMPARE(voice.obstacle(), "");
        studio.microphone.play(Sound(2 * Microphone::rate, 0));
        QCOMPARE(voice.obstacle(), "muted");
        studio.microphone.play(hiss(0.1));
        QCOMPARE(voice.obstacle(), "");
        // And one that gives nothing at all any more.
        QTRY_COMPARE_WITH_TIMEOUT(voice.obstacle(), "muted", 3000);
        voice.cancel();
        QCOMPARE(voice.obstacle(), "");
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
        Studio studio(answer);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        talk(voice, studio);
        QTRY_COMPARE(heard.size() + failed.size(), 1);
        if (text.isEmpty())
            QCOMPARE(failed.value(0).value(0).toString(), "I didn't hear anything.");
        else
            QCOMPARE(said(heard).text, text);
    }

    // Whisper learned from films, and hears their credits in a hum.
    void leavesOutWhatIsMadeUp_data() {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<bool>("made");
        for (const char *text : {"Thanks for watching!", "Thank you very much for watching.", "Ondertitels ingediend door de Amara.org gemeenschap", "TV GELDERLAND 2021", "you",
                                 "Untertitelung des ZDF, 2020", "Subtitles by the community"})
            QTest::newRow(text) << QByteArray(text) << true;
        for (const char *text : {"Thanks, now open the settings.", "You can close it", "Turn on subtitles", "Close the subtitles window", "Subtitles on.", "Subtitles off, please.",
                                 "Subtitles in English.", "Ondertitels aan.", "Untertitel ausschalten."})
            QTest::newRow(text) << QByteArray(text) << false;
    }
    void leavesOutWhatIsMadeUp() {
        QFETCH(QByteArray, answer);
        QFETCH(bool, made);
        Studio studio(answer);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        studio.microphone.say();
        QTRY_COMPARE(studio.times(), 1);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QCOMPARE(heard.size(), made ? 0 : 1);
        QVERIFY(voice.listening());

        // Whoever holds the key down and says thank you, says thank you.
        talk(voice, studio);
        QTRY_COMPARE(heard.size(), made ? 1 : 2);
    }

    // — With the microphone open —

    void goesOnListening() {
        Studio studio("Open the browser.");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed), speaking(&voice, &Voice::speakingChanged);
        voice.start(Voice::Always);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(speaking.size(), 2);
        QVERIFY(voice.listening() && studio.microphone.isOpen);
        studio.hears("And now the notes.");
        studio.microphone.say(2);
        QTRY_COMPARE(heard.size(), 2);
        QCOMPARE(said(heard, 1).text, "And now the notes.");
        QVERIFY(qAbs(Studio::seconds(said(heard, 1).sound) - 2.5) < 0.05);
        voice.cancel();
        QVERIFY(!voice.listening());
        QCOMPARE(failed.size(), 0);
        QVERIFY(studio.leftNothing());
    }

    void waitsForTheRestOfASentence() {
        Studio studio("Open the");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QStringList asked;
        voice.setPatience([&](const QString &text) {
            asked << text;
            return text == "Stop." ? 300 : text == "Open the" ? 1800 : 800;
        });
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.play(hiss(0.2) + ::voice(1) + hiss(0.4));
        QTRY_COMPARE(asked, QStringList{"Open the"});
        studio.hears("Open the browser.");
        // A pause that is longer than usual, and still the same sentence.
        studio.microphone.play(hiss(1));
        QCOMPARE(heard.size(), 0);
        studio.microphone.play(::voice(1) + hiss(0.4));
        QTRY_COMPARE(asked.size(), 2);
        QCOMPARE(heard.size(), 0);
        studio.microphone.play(hiss(0.5));
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "Open the browser.");
        QVERIFY(Studio::seconds(said(heard).sound) > 3.4);

        // Nobody has to wait for more of "stop".
        studio.hears("Stop.");
        studio.microphone.play(::voice(0.4) + hiss(0.34));
        QTRY_COMPARE(asked.size(), 3);
        studio.microphone.play(hiss(0.04));
        QTRY_COMPARE(heard.size(), 2);
    }

    void aSlowTranscriberHoldsNothingUp() {
        Studio studio;
        studio.script("n=$(cat n || echo 0); echo $((n + 1)) > n\nif [ $n = 0 ]; then sleep 0.4; echo first; else echo second; fi\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.say(1, 2);
        QTRY_COMPARE(read(studio.path("n")).trimmed(), "1");
        studio.microphone.say(1, 2);
        QTRY_COMPARE(heard.size(), 2);
        // In the order in which it was said.
        QCOMPARE(said(heard, 0).text, "first");
        QCOMPARE(said(heard, 1).text, "second");
    }

    // Many short sentences, and a transcriber that takes longer than those. Each had one of
    // its own, all at the same time, with the whole speech model in it.
    void aFewTranscribersAtATime() {
        Studio studio;
        studio.script("echo >> times\ntouch run.$$\nls run.* | wc -l >> together\nsleep 0.25\nrm run.$$\nstat -Lc %s \"${@: -1}\"\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        for (int i = 0; i < 6; ++i)
            studio.microphone.say(0.5 + 0.1 * i, 2);
        QTRY_COMPARE(heard.size(), 6);
        // In the order in which it was said, and each only once.
        for (int i = 0; i < 6; ++i)
            QCOMPARE(said(heard, i).text.toLongLong(), said(heard, i).sound.size());
        for (int i = 1; i < 6; ++i)
            QVERIFY(said(heard, i).sound.size() > said(heard, i - 1).sound.size());
        QCOMPARE(studio.times(), 6);
        const QByteArrayList together = read(studio.path("together")).split('\n');
        for (const QByteArray &count : together)
            QVERIFY2(count.toInt() <= 2, count.constData());
    }

    // Voxtype is gone by the time it is the turn of those that wait. The AI gets the sound then.
    void whatWaitsForALostTranscriberIsStillHeard() {
        Studio studio;
        studio.script("echo >> times\nsleep 0.4\necho text\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        voice.setSoundWillDo(true);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        for (int i = 0; i < 6; ++i)
            studio.microphone.say(0.5, 2);
        QTRY_COMPARE(studio.times(), 2);
        QVERIFY(QFile::remove(studio.transcriber));
        QTRY_COMPARE(heard.size(), 6);
        QCOMPARE(failed.size(), 0);
        QVERIFY(said(heard, 5).text.isEmpty() && !said(heard, 5).sound.isEmpty());
    }

    // And none of them begins any more once the user has had enough.
    void whatWaitsForATranscriberGoesToo_data() {
        QTest::addColumn<bool>("listens");
        QTest::newRow("it stops listening") << false;
        QTest::newRow("it goes on listening") << true;
    }
    void whatWaitsForATranscriberGoesToo() {
        QFETCH(bool, listens);
        Studio studio;
        studio.script("echo >> times\nexec sleep 0.3\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        for (int i = 0; i < 5; ++i)
            studio.microphone.say(0.5, 2);
        QTRY_COMPARE(studio.times(), 2);
        if (listens)
            voice.forgetSaid();
        else
            voice.cancel();
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QTest::qWait(400);
        QCOMPARE(studio.times(), 2);
        QCOMPARE(heard.size() + failed.size(), 0);
        QCOMPARE(voice.listening(), listens);
        if (!listens)
            return;
        // Of what is being said at that moment nothing is lost.
        studio.script("stat -Lc %s \"${@: -1}\"\n");
        studio.microphone.play(hiss(0.2) + ::voice(1));
        voice.forgetSaid();
        QVERIFY(voice.speaking());
        studio.microphone.play(hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(Studio::seconds(said(heard).sound) > 1);
        // But when it was quiet already it is over.
        studio.microphone.play(hiss(0.2) + ::voice(1) + hiss(0.4));
        voice.forgetSaid();
        QVERIFY(!voice.speaking());
        studio.microphone.play(hiss(2));
        QTest::qWait(200);
        QCOMPARE(heard.size(), 1);
    }

    void nobodyTalksForever() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.play(::voice(70));
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(qAbs(Studio::seconds(said(heard).sound) - 60) < 0.1);
        QVERIFY(voice.listening());
    }

    void makesWayForAnotherApp() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.play(::voice(0.5));
        QVERIFY(voice.speaking());
        emit studio.microphone.shared(true);
        QCOMPARE(voice.obstacle(), "taken");
        QVERIFY(!voice.speaking());
        studio.microphone.say();
        QTest::qWait(50);
        QCOMPARE(heard.size(), 0);
        emit studio.microphone.shared(false);
        QCOMPARE(voice.obstacle(), "");
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);

        // Holding the key down is meant for Omargo, whatever else records.
        voice.start();
        emit studio.microphone.shared(true);
        studio.microphone.say();
        voice.finish();
        QTRY_COMPARE(heard.size(), 2);
    }

    // An interruption the user didn't ask for: a call that goes on is still one.
    void knowsWhenItOnlyGoesOn() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QVERIFY(!studio.microphone.goesOn);
        voice.start(Voice::Held, true);
        QVERIFY(studio.microphone.goesOn);
        voice.cancel();
        voice.start(Voice::Always, true);
        QVERIFY(studio.microphone.goesOn);

        // Who else records is found out again after it was lost.
        emit studio.microphone.shared(true);
        QCOMPARE(voice.obstacle(), "taken");
        studio.microphone.isOpen = studio.microphone.goesOn = false;
        emit studio.microphone.lost();
        QCOMPARE(voice.obstacle(), "");
        QTRY_VERIFY(studio.microphone.isOpen);
        QVERIFY(studio.microphone.goesOn);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);
    }

    // Until there is a text, nobody knows whether they are done.
    void waitsForTheTextOfHalfASentence() {
        Studio studio;
        studio.script("sleep 0.4\necho 'Open the'\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.setPatience([](const QString &) { return 1700; });
        voice.start(Voice::Always);
        studio.microphone.play(hiss(0.2) + ::voice(1) + hiss(1.2));
        QVERIFY(voice.speaking());
        studio.microphone.play(::voice(1) + hiss(2));
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(Studio::seconds(said(heard).sound) > 3);
        // And one that is slower than the longest wait doesn't hold it up.
        studio.script("sleep 1\necho done\n");
        studio.microphone.say(1, 2);
        QVERIFY(!voice.speaking());
        QTRY_COMPARE(heard.size(), 2);
    }

    // For the debug log: whether the AI could begin already in a silence, or they go on after it.
    void knowsHowLongTheSilencesWere() {
        Studio studio;
        studio.script("echo >> times\nwhile [ -e slow ]; do sleep 0.02; done\necho 'Open the'\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        int waits = 1700;
        QStringList asked;
        voice.setPatience([&](const QString &text) {
            asked << text;
            return waits;
        });
        QSignalSpy heard(&voice, &Voice::heard);
        const auto near = [](int one, int other) { return qAbs(one - other) <= 60; };
        voice.start(Voice::Always);
        // Too short to be one.
        studio.microphone.play(hiss(0.2) + ::voice(1) + hiss(0.2) + ::voice(1) + hiss(0.4));
        QTRY_COMPARE(asked.size(), 1);
        studio.microphone.play(hiss(0.5));
        // They go on before there is a text.
        write(studio.path("slow"), "");
        studio.microphone.play(::voice(1) + hiss(0.6));
        QTRY_COMPARE(studio.times(), 2);
        studio.microphone.play(::voice(1));
        QFile::remove(studio.path("slow"));
        waits = 800;
        studio.microphone.play(hiss(0.5));
        QTRY_COMPARE(asked.size(), 2);
        QCOMPARE(heard.size(), 0);
        studio.microphone.play(hiss(0.5));
        QTRY_COMPARE(heard.size(), 1);
        const Voice::Said what = said(heard);
        QCOMPARE(what.pauses.size(), 2);
        const Voice::Pause first = what.pauses.first(), second = what.pauses.last();
        QVERIFY2(near(first.lasted, 950) && near(first.written, 400) && first.patience == 1700, qPrintable(QString("%1 %2 %3").arg(first.lasted).arg(first.written).arg(first.patience)));
        QVERIFY2(near(second.lasted, 650) && second.written == -1 && second.patience == 0, qPrintable(QString("%1 %2 %3").arg(second.lasted).arg(second.written).arg(second.patience)));
        QVERIFY2(near(what.written, 500) && what.patience == 800, qPrintable(QString("%1 %2").arg(what.written).arg(what.patience)));

        // The next thing they say begins anew.
        studio.microphone.play(hiss(0.5) + ::voice(1) + hiss(0.4));
        QTRY_COMPARE(asked.size(), 3);
        studio.microphone.play(hiss(0.6));
        QTRY_COMPARE(heard.size(), 2);
        QVERIFY(said(heard, 1).pauses.isEmpty() && near(said(heard, 1).written, 400));
        // And so it does after something that was dropped halfway.
        studio.microphone.play(hiss(0.5) + ::voice(1) + hiss(0.4));
        QTRY_COMPARE(asked.size(), 4);
        studio.microphone.play(::voice(1));
        voice.cancel();
        voice.start(Voice::Always);
        studio.microphone.play(hiss(0.5) + ::voice(1) + hiss(0.4));
        QTRY_COMPARE(asked.size(), 5);
        studio.microphone.play(hiss(0.6));
        QTRY_COMPARE(heard.size(), 3);
        QVERIFY(said(heard, 2).pauses.isEmpty());

        // With the shortcut held down there is nothing to wait for.
        voice.cancel();
        voice.start();
        studio.microphone.play(hiss(0.2) + ::voice(1) + hiss(0.9) + ::voice(1) + hiss(0.3));
        voice.finish();
        QTRY_COMPARE(heard.size(), 4);
        QVERIFY(said(heard, 3).pauses.isEmpty());
    }

    // The model comes in when they are quiet already, between the two moments to begin at.
    void aModelThatIsReadyInAPauseIsUsedInIt() {
        Studio studio;
        studio.loadsFirst();
        QByteArray script = read(studio.transcriber);
        script.replace("echo READY;", "while [ ! -e go ]; do sleep 0.01; done; echo READY;");
        write(studio.transcriber, script);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QStringList asked;
        voice.setPatience([&](const QString &text) {
            asked << text;
            return 1800;
        });
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        // It knows by then that Voxtype can do that.
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        studio.microphone.play(hiss(0.2) + ::voice(0.8) + hiss(0.25));
        write(studio.path("go"), "");
        QTRY_VERIFY(studio.isLoaded());
        QTest::qWait(100);
        QVERIFY(asked.isEmpty());
        studio.microphone.play(hiss(0.1));
        QTRY_COMPARE(asked, QStringList{"Open the mail."});
        studio.microphone.play(hiss(0.8));
        QCOMPARE(heard.size(), 0);
        studio.microphone.play(hiss(1));
        QTRY_COMPARE(heard.size(), 1);
    }

    // Somebody finds out a moment later that this is all of it.
    void isHeardSoonerOnceItIsClear() {
        Studio studio;
        studio.script("echo 'I need something to draw with'\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.setPatience([](const QString &) { return 800; });
        voice.start(Voice::Always);
        studio.microphone.play(hiss(0.2) + ::voice(1) + hiss(0.32));
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        // Not about what they have said since, or said before.
        voice.hurry("I need something", 450);
        studio.microphone.play(hiss(0.24));
        QCOMPARE(heard.size(), 0);
        voice.hurry("I need something to draw with", 450);
        studio.microphone.play(hiss(0.08));
        QCOMPARE(heard.size(), 1);
        voice.hurry("I need something to draw with", 450);
        QCOMPARE(heard.size(), 1);
    }

    void listeningCanGoOnFromWhatWasHeard() {
        // Without Voxtype it is heard at once, while finish() is at work.
        Studio studio;
        Voice voice(&studio.microphone, studio.path("nowhere"), FakeMicrophone::detect);
        voice.setSoundWillDo(true);
        int heard = 0;
        connect(&voice, &Voice::heard, &voice, [&] {
            ++heard;
            voice.start(Voice::Always, true);
        });
        voice.start();
        studio.microphone.say();
        voice.finish();
        QTRY_COMPARE(heard, 1);
        QVERIFY(voice.listening() && studio.microphone.isOpen);
        studio.microphone.say();
        QTRY_COMPARE(heard, 2);

        // Now only a text will do, and nothing here makes one.
        QSignalSpy failed(&voice, &Voice::failed);
        voice.setSoundWillDo(false);
        QCOMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("oxtype"));
        QVERIFY(!voice.listening() && !studio.microphone.isOpen);
    }

    void tellsWhetherAnythingElseWasPlaying() {
        Studio studio("Yes.");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        studio.microphone.others = true;
        studio.microphone.play(hiss(1) + ::voice(0.2));
        studio.microphone.others = false;
        studio.microphone.say(0.5);
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(!said(heard).alone);
        // What played long before it doesn't matter.
        studio.microphone.others = true;
        studio.microphone.play(hiss(1));
        studio.microphone.others = false;
        studio.microphone.play(hiss(1));
        studio.microphone.say(0.5);
        QTRY_COMPARE(heard.size(), 2);
        QVERIFY(said(heard, 1).alone);
    }

    void comesBackWhenTheMicrophoneDoes() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        studio.microphone.isOpen = false;
        emit studio.microphone.lost();
        QVERIFY(voice.listening());
        QTRY_VERIFY(studio.microphone.isOpen);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);

        // It was unplugged. However long that takes, the user has listening on.
        studio.microphone.broken = true;
        const int before = studio.microphone.opened;
        emit studio.microphone.lost();
        QCOMPARE(voice.obstacle(), "");
        QTRY_COMPARE(voice.obstacle(), "gone");
        QTRY_VERIFY_WITH_TIMEOUT(studio.microphone.opened > before + 6, 15000);
        QVERIFY(voice.listening());
        QCOMPARE(failed.size(), 0);
        QCOMPARE(voice.obstacle(), "gone");
        studio.microphone.broken = false;
        QTRY_VERIFY(studio.microphone.isOpen);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 2);
        QCOMPARE(voice.obstacle(), "");
    }

    void opensOnlyWhenItMay() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        bool may = false;
        int asked = 0;
        voice.setMayOpen([&] { return ++asked, may; });
        voice.start(Voice::Always);
        studio.microphone.isOpen = false;
        emit studio.microphone.lost();
        QTRY_COMPARE(asked, 1);
        QVERIFY(voice.listening() && !studio.microphone.isOpen);
        may = true;
        QTRY_VERIFY(studio.microphone.isOpen);
        // Not any more once listening is off.
        emit studio.microphone.lost();
        voice.cancel();
        QVERIFY(!QTest::qWaitFor([&] { return asked > 2; }, 1500));
    }

    void goesWithoutVoxtypeWhenTheAiHears() {
        Studio studio;
        Voice voice(&studio.microphone, studio.path("nowhere"), FakeMicrophone::detect);
        QSignalSpy available(&voice, &Voice::availableChanged), heard(&voice, &Voice::heard);
        QVERIFY(!voice.available());
        voice.setSoundWillDo(true);
        QVERIFY(voice.available());
        QCOMPARE(available.size(), 1);
        voice.start(Voice::Always);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, "");
        QVERIFY(qAbs(Studio::seconds(said(heard).sound) - 1.4) < 0.05);
        voice.start();
        studio.microphone.say();
        voice.finish();
        QTRY_COMPARE(heard.size(), 2);

        // And a Voxtype that fails is no reason to give up.
        studio.script("exit 1\n");
        Voice other(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        other.setSoundWillDo(true);
        QSignalSpy also(&other, &Voice::heard);
        other.start(Voice::Always);
        studio.microphone.say();
        QTRY_COMPARE(also.size(), 1);
    }

    // — How loud —

    void showsHowLoudItIs() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QList<qreal> levels;
        connect(&voice, &Voice::levelChanged, &voice, [&] { levels << voice.level(); });
        voice.start();
        studio.microphone.play(hiss(0.6, 500));
        QVERIFY(levels.size() > 5 && levels.size() <= 15);
        QVERIFY(levels.first() > 0 && levels.first() < 0.4);
        studio.microphone.play(::voice(1));
        QVERIFY(voice.level() > 0.4);
        QVERIFY(*std::max_element(levels.cbegin(), levels.cend()) > 0.7);
        for (const qreal level : std::as_const(levels))
            QVERIFY(level >= 0 && level <= 1);
        voice.finish();
        QCOMPARE(voice.level(), 0.0);

        // With the microphone open, a fan is nothing to look at.
        voice.start(Voice::Always);
        studio.microphone.play(hiss(1, 500));
        QCOMPARE(voice.level(), 0.0);
        studio.microphone.play(::voice(1));
        QVERIFY(voice.level() > 0.4);
    }

    // — Ending it —

    void cancelLeavesNothing_data() {
        QTest::addColumn<int>("moment");
        for (int moment : {0, 1, 5, 20, 50, 100})
            QTest::addRow("%d ms", moment) << moment;
    }
    // After finish(), while the transcriber takes its time.
    void cancelLeavesNothing() {
        QFETCH(int, moment);
        for (const Voice::Mode mode : {Voice::Held, Voice::Always}) {
            Studio studio;
            studio.script("echo $$ > transcriber.pid\nexec sleep 60\n");
            Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
            QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
            voice.start(mode);
            studio.microphone.say();
            if (mode == Voice::Held)
                voice.finish();
            QTest::qWait(moment);
            voice.cancel();
            QVERIFY(!voice.listening());
            QCOMPARE(voice.level(), 0.0);
            QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
            QVERIFY(studio.leftNothing());
            QTest::qWait(20);
            QCOMPARE(heard.size() + failed.size(), 0);
        }
    }

    // Whoever shows the microphone may close it the moment something changes.
    void canBeCancelledFromItsOwnSignals() {
        for (const Voice::Mode mode : {Voice::Held, Voice::Always}) {
            Studio studio;
            Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
            QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
            for (const auto signal : {&Voice::listeningChanged, &Voice::levelChanged, &Voice::speakingChanged}) {
                const auto closing = connect(&voice, signal, &voice, &Voice::cancel);
                voice.start(mode);
                studio.microphone.say();
                QVERIFY(!voice.listening());
                disconnect(closing);
            }
            // And start again.
            bool once = false;
            const auto restarting = connect(&voice, &Voice::heard, &voice, [&] {
                if (!std::exchange(once, true)) {
                    voice.cancel();
                    voice.start(mode);
                }
            });
            voice.start(mode);
            studio.microphone.say();
            // On a slow machine it was heard while the quiet after it still came in.
            if (!once)
                voice.finish();
            QTRY_COMPARE(heard.size(), 1);
            QVERIFY(voice.listening());
            disconnect(restarting);
            voice.cancel();
            QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
            QVERIFY(studio.leftNothing());
            QCOMPARE(failed.size(), 0);
        }
    }

    void startsOver() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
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
        Studio studio;
        studio.script("echo $$ > transcriber.pid\nexec sleep 60\n");
        {
            Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
            voice.start(Voice::Always);
            studio.microphone.say();
            QTRY_VERIFY(alive(studio.pid()));
        }
        QVERIFY(studio.leftNothing());
    }

    void stopsAfterTwoMinutes() {
        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start();
        studio.microphone.play(::voice(125));
        QTRY_COMPARE(heard.size(), 1);
        QVERIFY(!voice.listening());
        QCOMPARE(studio.given(), 120.0);
    }

    // — On any computer —

    // No graphics card: loaded beforehand it takes three times as long there.
    void isWrittenFromAFileWithoutACard() {
        Studio studio;
        studio.loadsFirst();
        write(studio.path("processor"), {});
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        for (int i = 1; i <= 2; ++i) {
            studio.microphone.play(hiss(0.5) + ::voice(1));
            QTRY_COMPARE(read(studio.path("worker.arguments")).count('\n'), 1);
            QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), i);
            QCOMPARE(said(heard, i - 1).text, QString("Open the settings."));
            QCOMPARE(studio.times(), i);
        }
        QCOMPARE(studio.worked(), 0);
        // It isn't even asked any more, also not when it listens anew.
        QCOMPARE(read(studio.path("worker.arguments")).count('\n'), 1);
        QVERIFY(voice.way().startsWith("from a file"));
    }

    // A light card, or one in a laptop: what comes of it decides, not what it is called.
    void goesTheWayThatIsQuickest_data() {
        QTest::addColumn<QByteArray>("takes"); // Loaded beforehand, in seconds.
        QTest::addColumn<QByteArray>("fromFile");
        QTest::addColumn<int>("loaded"); // Of five sentences.
        QTest::newRow("a good card") << QByteArray("0.05") << QByteArray("0.5") << 5;
        QTest::newRow("slow, and quicker from a file") << QByteArray("1") << QByteArray("0.1") << 2;
        QTest::newRow("slow, and from a file even more so") << QByteArray("0.8") << QByteArray("1.3") << 4;
    }
    void goesTheWayThatIsQuickest() {
        QFETCH(QByteArray, takes);
        QFETCH(QByteArray, fromFile);
        QFETCH(int, loaded);
        Studio studio;
        studio.loadsFirst();
        QByteArray all = read(studio.transcriber);
        all.replace("\ncat answer\n", "\nsleep " + fromFile + "\ncat answer\n");
        write(studio.transcriber, all);
        QFile::setPermissions(studio.transcriber, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        write(studio.path("takes"), takes);
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        for (int i = 1; i <= 5; ++i) {
            QFile::remove(studio.path("ready"));
            studio.microphone.play(hiss(0.5) + ::voice(1));
            QTest::qWait(150);
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), i);
        }
        QCOMPARE(studio.worked(), loaded);
        QCOMPARE(studio.times(), 5 - loaded);
    }

    // A language model or a game has filled the card: whatever the program says about that, or
    // when it only crashes. They wait for that once, and not at every sentence.
    void leavesAFullCardAlone() {
        Studio studio;
        studio.loadsFirst();
        write(studio.path("full"), {});
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        const auto saysSomething = [&] {
            const qsizetype before = heard.size();
            QFile::remove(studio.path("ready"));
            studio.microphone.play(hiss(0.5) + ::voice(1));
            QTest::qWait(150);
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), before + 1);
        };
        const auto loaded = [&] { return read(studio.path("worker.arguments")).count('\n'); };
        QVERIFY(voice.way().isEmpty());
        for (int i = 1; i <= 3; ++i) {
            saysSomething();
            QCOMPARE(said(heard, i - 1).text, QString("Open the settings."));
            QCOMPARE(studio.times(), i);
        }
        QCOMPARE(loaded(), 1);
        QVERIFY(!QFile::exists(studio.path("crashed")));
        QVERIFY(voice.way().startsWith("without the graphics card"));
        QVERIFY(voice.listening());
        QCOMPARE(failed.size(), 0);
        // Another AI: there may be room now.
        QFile::remove(studio.path("full"));
        voice.tryCardAgain();
        saysSomething();
        QCOMPARE(loaded(), 2);
        QCOMPARE(said(heard, 3).text, QString("Open the mail."));
        QVERIFY(voice.way().isEmpty());
    }

    // It is the loading beforehand that breaks down here, and the card is fine: then it isn't
    // the card that is left alone.
    void blamesTheCardOnlyForWhatItDid() {
        Studio studio;
        studio.loadsFirst();
        write(studio.path("breaks"), {});
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        for (int i = 1; i <= 3; ++i) {
            studio.microphone.play(hiss(0.5) + ::voice(1));
            QTRY_COMPARE(read(studio.path("worker.arguments")).count('\n'), 1);
            QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
            studio.microphone.play(hiss(2));
            QTRY_COMPARE(heard.size(), i);
            QCOMPARE(said(heard, i - 1).text, QString("Open the settings."));
        }
        QCOMPARE(studio.times(), 3);
        QVERIFY(voice.way().isEmpty());
    }

    // — What can go wrong —

    // With a large model of an AI loaded there may be no room for this one. Listening
    // stopped altogether then.
    void doesWithoutTheGraphicsCard() {
        Studio studio;
        studio.script("echo >> times\nif [ \"$VK_DRIVER_FILES\" != /dev/null ]; then echo 'Error: Transcription failed: native engine: out of device memory' >&2; exit 1; fi\n"
                      "cat \"${@: -1}\" > given.wav\ncat answer\n");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
        voice.start(Voice::Always);
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(said(heard).text, QString("Open the settings."));
        QCOMPARE(said(heard).sound, read(studio.path("given.wav")));
        QCOMPARE(studio.times(), 2);
        QVERIFY(voice.listening());
        // From then on at once.
        studio.microphone.say();
        QTRY_COMPARE(heard.size(), 2);
        QCOMPARE(studio.times(), 3);
        // Once is enough to know that it is something else.
        voice.tryCardAgain();
        studio.script("echo >> times\necho 'out of memory' >&2\nexit 1\n");
        studio.microphone.say();
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(studio.times(), 5);
        QVERIFY(!voice.listening());
    }

    void saysWhatWentWrong_data() {
        QTest::addColumn<QByteArray>("transcriber");
        QTest::addColumn<QString>("message");
        QTest::newRow("a program that can't run") << QByteArray("#") << "voxtype doctor";
        QTest::newRow("no model") << QByteArray("echo \"Error: Model not found: Model 'base' not found.\" >&2\nexit 1\n") << "omarchy voxtype model";
        QTest::newRow("a crash") << QByteArray("kill -KILL $$\n") << "voxtype doctor";
        QTest::newRow("an error") << QByteArray("echo 'Open it'\nexit 1\n") << "voxtype doctor";
    }
    void saysWhatWentWrong() {
        QFETCH(QByteArray, transcriber);
        QFETCH(QString, message);
        for (const Voice::Mode mode : {Voice::Held, Voice::Always}) {
            Studio studio;
            Voice::hasCommand = [](const QString &command) { return command == "omarchy-voxtype-model"; };
            if (transcriber == "#")
                write(studio.transcriber, "#!/no/such/interpreter\n");
            else
                studio.script(transcriber);
            Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
            QSignalSpy heard(&voice, &Voice::heard), failed(&voice, &Voice::failed);
            voice.start(mode);
            studio.microphone.say();
            if (mode == Voice::Held)
                voice.finish();
            QTRY_COMPARE(failed.size(), 1);
            QVERIFY2(failed[0][0].toString().contains(message), qPrintable(failed[0][0].toString()));
            QVERIFY(!voice.listening());
            QCOMPARE(heard.size(), 0);
            QTRY_VERIFY(studio.leftNothing());
        }
    }

    void saysThatThereIsNoMicrophone() {
        Studio studio;
        studio.microphone.broken = true;
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy failed(&voice, &Voice::failed);
        voice.start();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("microphone"));
        QVERIFY(!voice.listening());
    }

    void saysWhatIsMissing() {
        Studio studio;
        Voice::hasCommand = [](const QString &command) { return command == "omarchy-install-dictation-voxtype"; };
        const QString later = studio.path("later");
        Voice voice(&studio.microphone, later, FakeMicrophone::detect);
        QSignalSpy available(&voice, &Voice::availableChanged), failed(&voice, &Voice::failed), heard(&voice, &Voice::heard);
        QVERIFY(!voice.available());
        QVERIFY(voice.missing().contains("omarchy install dictation voxtype"));
        voice.start();
        QVERIFY(!voice.listening() && !studio.microphone.isOpen);
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), voice.missing());

        // Installed in the meantime.
        QVERIFY(QFile::rename(studio.transcriber, later));
        QVERIFY(voice.available());
        talk(voice, studio);
        QCOMPARE(available.size(), 1);
        QTRY_COMPARE(heard.size(), 1);
    }

    void needsAPlaceInMemory() {
        Studio studio;
        qunsetenv("XDG_RUNTIME_DIR");
        Voice voice(&studio.microphone, studio.transcriber, FakeMicrophone::detect);
        QSignalSpy failed(&voice, &Voice::failed);
        talk(voice, studio);
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("memory"));
    }

    // RNNoise itself, with the words that ALSA's speaker test says.
    void tellsSpeechFromNoise() {
        const QByteArray recording = read("/usr/share/sounds/alsa/Front_Center.wav");
        QVERIFY2(!recording.isEmpty(), "alsa-utils has the recording for this");
        const qsizetype at = recording.indexOf("data") + 8;
        Sound words((recording.size() - at) / 2);
        qFromLittleEndian<qint16>(recording.constData() + at, words.size(), words.data());

        Studio studio;
        Voice voice(&studio.microphone, studio.transcriber);
        QSignalSpy heard(&voice, &Voice::heard);
        voice.start(Voice::Always);
        // A fan, and somebody who types.
        Sound noise = hiss(4, 300);
        for (int key = 0; key < 24; ++key)
            for (int i = 0; i < Microphone::rate / 100; ++i)
                noise[key * Microphone::rate / 7 + 5000 + i] += (i % 7 - 3) * 2500 * qExp(-i / 80.0);
        studio.microphone.play(noise);
        QVERIFY(!voice.speaking());
        QCOMPARE(studio.times(), 0);
        studio.microphone.play(words + hiss(2, 300));
        QTRY_COMPARE(heard.size(), 1);
        const qreal length = Studio::seconds(said(heard).sound);
        QVERIFY2(length > 1 && length < 2.2, qPrintable(QString::number(length)));
    }

private:
    // One thing, with the key held down.
    static void talk(Voice &voice, Studio &studio) {
        voice.start();
        studio.microphone.say();
        voice.finish();
    }
};

// This program is also the one that Omargo starts to have something written down, as Omargo is
// itself, see Hearing.
int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    if (app.arguments().value(1) == "hear")
        return Hearing::run(app.arguments().mid(2));
    VoiceTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "voice_tests.moc"
