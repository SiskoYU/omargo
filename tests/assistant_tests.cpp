// The whole of a task, from the request to the last click, with a scripted AI
// and a pretend desktop. The Gate is the real one.

#include <QtTest>

#include "apps.h"
#include "assistant.h"
#include "binds.h"
#include "engine.h"
#include "eyes.h"
#include "fakemicrophone.h"
#include "fakes.h"
#include "hands.h"
#include "history.h"
#include "learned.h"
#include "providers.h"
#include "reader.h"
#include "secrets.h"
#include "settings.h"
#include "speaker.h"
#include "takeover.h"
#include "voice.h"

namespace {

class FakeEngine : public Engine {
public:
    struct Answer {
        QString id, text;
        int pictures;
        bool ok;
    };
    QStringList sent, steered;
    QList<qsizetype> sounds; // How many came with each request.
    QList<QByteArray> heard;
    QList<Answer> answers;
    int interrupted = 0, setUps = 0, warm = 0, resets = 0;

    QString instructions;
    void setUp(const QString &told, const QJsonArray &) override {
        ++setUps;
        instructions = told;
    }
    void warmUp() override { ++warm; }
    void send(const Message &message) override {
        sent << message.text;
        sounds << message.sounds.size();
    }
    void answerTool(const QString &id, const Message &result, bool ok) override { answers << Answer{id, result.text, int(result.pictures.size()), ok}; }
    void steer(const Message &message) override { steered << message.text; heard << message.sounds; }
    void interrupt() override { ++interrupted; }
    void reset() override { ++resets; }
    bool busy() const override { return false; }

    void act(const QByteArray &steps, const QString &id = "1") {
        emit toolCall(id, "act", QJsonDocument::fromJson("{\"steps\":" + steps + "}").object());
    }
    void call(const QString &tool, const QJsonObject &arguments) { emit toolCall("1", tool, arguments); }
};

// A program that isn't there, or one that pretends.
QString program(const QTemporaryDir &directory, const QString &name, const QByteArray &body) {
    const QString path = directory.path() + '/' + name;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write("#!/bin/bash\ncd '" + directory.path().toUtf8() + "'\n" + body);
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

class FakeSecrets : public Secrets {
public:
    void get(const QString &, std::function<void(const QString &)> done) override { done({}); }
    void set(const QString &, const QString &, std::function<void(bool, const QString &)> done) override { done(true, {}); }
    void remove(const QString &, std::function<void()> done) override {
        if (done)
            done();
    }
};

// The user may have a local AI running, which is none of a test's business.
ProviderPlaces nowhere() {
    const QString closed = "http://127.0.0.1:1";
    ProviderPlaces places;
    places.ollama = places.lmStudio = closed;
    places.llamaCpp = {closed, closed};
    places.openAi = places.anthropic = places.gemini = places.mistral = places.openRouter = closed;
    return places;
}

class FakeProviders : public Providers {
public:
    FakeProviders(Settings *settings, Secrets *secrets) : Providers(settings, secrets, nowhere()) {}
    FakeEngine fake;
    bool ready = true, takesSound = false;
    bool hears() const override { return takesSound; }
    Engine *engine(QString *why) override {
        if (!ready && why)
            *why = "Not ready.";
        return ready ? &fake : nullptr;
    }
};

class FakeEyes : public Eyes {
public:
    FakeEyes(Hyprland *hyprland, FakeHyprland *desktop) : Eyes(hyprland), desktop(desktop) {}
    FakeHyprland *desktop;
    QList<Element> elements;
    int looks = 0, inspected = 0;
    // How long a picture takes.
    int takes = 0;
    bool same = true;
    // Why there is no new picture.
    QString fails;
    // For each look its own, the last one for all after it.
    QList<QList<Element>> inTurn;
    QList<Request> requests;
    QList<QRect> covered;
    // What has the keyboard now, going by the tree.
    Element holder;
    void focused(const Window &, std::function<void(const Element &)> done) override {
        QMetaObject::invokeMethod(this, [this, done] { done(holder); }, Qt::QueuedConnection);
    }
    // What the tree says is there now, when that is something else.
    Element instead;

    void look(const Request &request, std::function<void(const Observation &, const QString &)> done) override {
        ++looks;
        requests << request;
        Observation seen = twoWindows(*desktop);
        if (!elements.isEmpty())
            seen.elements = elements;
        if (!inTurn.isEmpty())
            seen.elements = inTurn.size() > 1 ? inTurn.takeFirst() : inTurn.first();
        QTimer::singleShot(takes, this, [seen, done, fails = fails] { done(fails.isEmpty() ? seen : Observation(), fails); });
    }
    void inspect(const Observation &, const QPoint &, const Element &element, const Window &, const QList<QRect> &cover, std::function<void(const Inspection &)> done) override {
        Inspection found;
        ++inspected;
        covered = cover;
        found.crop = QImage(8, 8, QImage::Format_RGB32);
        // Something that could be letters, for a stand-in that reads.
        found.dialog = QImage(200, 60, QImage::Format_RGB32);
        found.dialog.fill(Qt::white);
        for (int letter = 0; letter < 8; ++letter)
            for (int y = 20; y < 32; ++y)
                for (int x = 0; x < 3; ++x)
                    found.dialog.setPixelColor(40 + letter * 9 + x, y, Qt::black);
        found.same = same;
        found.element = instead.isValid() ? instead : element;
        QMetaObject::invokeMethod(this, [found, done] { done(found); }, Qt::QueuedConnection);
    }
};

class FakeApps : public Apps {
public:
    explicit FakeApps(const QString &directory) : Apps({directory}) {}
    QStringList launched;
    bool launch(const App &app, QString *) override {
        launched << app.id;
        return true;
    }
    bool open(const QString &target, QString *) override {
        launched << target;
        return true;
    }
    // Never the real ones: those would lock the screen of whoever runs this.
    std::function<void()> locks;
    bool use(Tool tool, QString *) override {
        launched << (tool == LockScreen ? "lock" : "screenshot");
        if (tool == LockScreen && locks)
            locks();
        return true;
    }
};

// Everything there is, put together as main() does.
struct Desk {
    QTemporaryDir directory;
    FakeHyprland desktop;
    QStringList log;
    Settings settings{directory.path() + "/settings.json"};
    FakeSecrets secrets;
    FakeProviders providers{&settings, &secrets};
    Hyprland hyprland{desktop.directory.path()};
    FakeEyes eyes{&hyprland, &desktop};
    Hands hands{[this] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path()};
    Takeover takeover{&hyprland};
    FakeApps apps{directory.path()};
    Reader reader{directory.path() + "/tesseract"}; // Which isn't there, unless reads() puts it there.
    FakeMicrophone microphone;
    Voice voice{&microphone, directory.path() + "/transcribe", FakeMicrophone::detect};
    Speaker speaker{{{}, directory.path() + "/espeak", "/nonexistent/player", {}}};
    History history{directory.path() + "/history.jsonl"};
    Learned learned{directory.path() + "/learned.json"};
    Binds binds{&hyprland};
    Assistant assistant;
    FakeEngine &ai = providers.fake;

    explicit Desk(int answerWithin = 45, bool talks = false)
        : assistant([&] {
              Assistant::Parts parts{&settings, &providers, &hyprland, &eyes, &hands, &takeover, &apps, &reader, &voice, &history, &learned, &binds, &speaker};
              parts.answerWithin = answerWithin;
              return parts;
          }()) {
        settings.setProvider("ollama");
        settings.setSpeed("fast");
        settings.setTalking("held");
        if (talks)
            hears("send that mail");
        hyprland.follow();
    }
    // What this PC makes of the next thing that is said.
    void hears(const QByteArray &text) { program(directory, "transcribe", "sleep 0.05\necho '" + text + "'\n"); }
    // Listens all the time from now on, with something else to show it.
    void listens() {
        settings.setTalking("always");
        hears("");
        assistant.setIndicated(true);
        assistant.listen(true);
    }
    // Something is said to the open microphone, and it is quiet for long enough.
    void says(const QByteArray &text) {
        hears(text);
        microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        microphone.play(FakeMicrophone::hiss(1.6));
    }
    // Gives answers aloud from now on; each takes as long as asked for.
    void speaks(const QByteArray &seconds = "0.05") {
        program(directory, "espeak", "cat >> spoken\nexec sleep " + seconds + "\n");
        speaker.lookAgain();
    }
    QString spoken() const {
        QFile file(directory.path() + "/spoken");
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
    }

    static Element button(const QString &name, const QString &role = "button") {
        Element element;
        element.id = 1;
        element.role = role;
        element.name = name;
        element.box = QRect(1100, 600, 80, 40);
        return element;
    }
    static Element field(const QString &name, bool password = false) {
        Element element = button(name, password ? "password field" : "text field");
        element.editable = element.focused = true;
        element.password = password;
        return element;
    }
    // Talks for as long as the clip takes.
    void talk() {
        assistant.startListening();
        microphone.say();
    }
    void terminal() { desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"foot\""); }
    void install(const QByteArray &name) {
        QFile file(directory.path() + '/' + name.toLower() + ".desktop");
        if (file.open(QIODevice::WriteOnly))
            file.write("[Desktop Entry]\nType=Application\nName=" + name + "\nExec=true\n");
    }
    // A stand-in for tesseract that finds these words in any picture.
    void reads(const QByteArray &words) {
        QFile file(directory.path() + "/tesseract");
        if (file.open(QIODevice::WriteOnly))
            file.write("#!/bin/sh\n[ \"$1\" = --list-langs ] && echo eng && exit\ncat >/dev/null\nprintf '" + words + "'\n");
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    bool pressed() const { return log.contains("left down"); }
    void user(const QByteArray &what) { desktop.tell("custom>>omargo:" + what); }
};

} // namespace

#define ASKED(desk, text)                     \
    (desk).assistant.ask(text);               \
    QTRY_COMPARE((desk).ai.sent.size(), 1);   \
    QCOMPARE((desk).assistant.state(), QString("thinking"))

class AssistantTests : public QObject {
    Q_OBJECT

    QTemporaryDir m_runtime;

private slots:
    // Where what was said is kept for a moment. Not everywhere is there one, and
    // the user's own is none of a test's business.
    void initTestCase() { qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8()); }

    void aQuestionIsAnsweredWithoutTouchingAnything() {
        Desk desk;
        desk.assistant.show();
        QVERIFY(desk.assistant.wantsKeyboard());
        ASKED(desk, "What is this page about?");
        QVERIFY(desk.ai.sent[0].startsWith("What is this page about?"));
        QVERIFY(desk.ai.sent[0].contains("w1 browser"));
        emit desk.ai.textDelta("It is ");
        emit desk.ai.textDelta("about birds.");
        QCOMPARE(desk.assistant.answer(), QString("It is about birds."));
        emit desk.ai.turnFinished("It is about birds.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(!desk.assistant.busy());
        QVERIFY(desk.log.isEmpty());
        // The compositor tells of a click next to the panel, and of no key but
        // Super, with which the user goes elsewhere.
        for (QByteArray line : desk.desktop.evaluated()) {
            line.replace("for _, code in ipairs({ 133, 134 }) do watch(\"code:\" .. code, \"modifier\") end", "");
            QVERIFY2(!line.contains("code:") && !line.contains("ESCAPE"), line);
        }
        desk.assistant.hide();
        QCOMPARE(desk.takeover.watching(), Takeover::Nothing);
    }

    void stepsAreDoneAndReported() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Search", "text field")};
        desk.assistant.show();
        ASKED(desk, "look for birds here");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"type","text":"birds"},{"do":"key","keys":"Tab"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log, QStringList({"left down", "left up", "released", "typed birds", "released", "key Tab", "released"}));
        // The panel let go of the keyboard first.
        QVERIFY(!desk.assistant.wantsKeyboard());
        QVERIFY(desk.ai.answers[0].ok);
        QCOMPARE(desk.ai.answers[0].pictures, 1);
        QVERIFY2(desk.ai.answers[0].text.contains("typed 5 characters: done"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.assistant.pointer().toPoint(), QRect(1100, 600, 80, 40).center());
        emit desk.ai.turnFinished("There you go.");
        QVERIFY(!desk.takeover.watching());
        // What was typed is nobody's business afterwards.
        for (const QVariant &line : desk.history.recent())
            QVERIFY(!line.toMap().value("text").toString().contains("birds") || line.toMap().value("kind") == "request");
    }

    void theKeyboardGoesAlongWithAClick() {
        Desk desk;
        ASKED(desk, "what is this?");
        QVERIFY(desk.assistant.wantsKeyboard());
        QCOMPARE(desk.takeover.watching(), Takeover::Clicks);
        emit desk.ai.turnFinished("A page about birds.");
        QVERIFY(desk.assistant.wantsKeyboard());
        desk.assistant.setPanelBox(QRect(900, 0, 600, 300));
        // On the panel itself it is about the panel.
        desk.desktop.x = 1000;
        desk.desktop.y = 100;
        desk.user("mouse");
        QTest::qWait(30);
        QVERIFY(desk.assistant.wantsKeyboard());
        // Next to it, on the window that isn't in front.
        desk.desktop.x = 100;
        desk.desktop.y = 900;
        desk.user("mouse");
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("A page about birds."));
        QCOMPARE(desk.takeover.watching(), Takeover::Nothing);
        const auto focused = [&](const QByteArray &address) {
            const QList<QByteArray> asked = desk.desktop.received();
            return std::any_of(asked.begin(), asked.end(), [&](const QByteArray &line) { return line.contains("hl.dsp.focus") && line.contains(address); });
        };
        QTRY_VERIFY(focused("0x1"));
    }

    void theKeyboardGoesAlongWithANewWindow_data() {
        QTest::addColumn<bool>("draft");
        QTest::newRow("reading") << false;
        QTest::newRow("writing") << true;
    }
    void theKeyboardGoesAlongWithANewWindow() {
        QFETCH(bool, draft);
        Desk desk;
        ASKED(desk, "what is this?");
        emit desk.ai.turnFinished("A page about birds.");
        desk.assistant.setProperty("draft", draft);
        desk.desktop.tell("openwindow>>9,1,foot,~");
        QTest::qWait(50);
        QCOMPARE(desk.assistant.wantsKeyboard(), draft);
        QCOMPARE(desk.assistant.state(), QString("done"));
    }

    void anEmptyPanelClosesNextToIt() {
        for (const bool draft : {false, true}) {
            Desk desk;
            desk.assistant.show();
            desk.assistant.setPanelBox(QRect(900, 0, 600, 300));
            desk.assistant.setProperty("draft", draft);
            desk.desktop.x = 100;
            desk.desktop.y = 900;
            desk.user("mouse");
            // What was written stays, for whoever only went to look something up.
            QTRY_VERIFY(!desk.assistant.wantsKeyboard());
            QCOMPARE(desk.assistant.state(), QString(draft ? "ready" : "hidden"));
        }
    }

    void aRiskyStepWaitsForAYes_data() {
        QTest::addColumn<bool>("yes");
        QTest::newRow("yes") << true;
        QTest::newRow("no") << false;
    }
    void aRiskyStepWaitsForAYes() {
        QFETCH(bool, yes);
        Desk desk;
        // The model says it is harmless; the button says otherwise.
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1,"target":"Close"},{"do":"wait","amount":50}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(150);
        QVERIFY(!desk.pressed());
        QVERIFY(!desk.assistant.confirmation().value("title").toString().isEmpty());
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Send"));
        desk.assistant.confirm(yes);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.pressed(), yes);
        QCOMPARE(desk.ai.answers[0].ok, yes);
        QCOMPARE(desk.ai.answers[0].text.contains("the user said no"), !yes);
        QVERIFY(desk.assistant.confirmation().isEmpty());
    }

    void noAnswerIsANo() {
        Desk desk(1);
        desk.eyes.elements = {Desk::button("Delete")};
        ASKED(desk, "tidy up");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 3000);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok);
    }

    void aYesIsForThatStepOnly() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        // While the question was open, the button became another one.
        desk.eyes.instead = Desk::button("Delete");
        desk.assistant.confirm(true);
        QTest::qWait(200);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Delete"));
    }

    void aPasswordFieldIsLeftAlone() {
        Desk desk;
        Element field = Desk::button("Password", "text field");
        field.password = field.editable = true;
        desk.eyes.elements = {field};
        ASKED(desk, "log me in");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"type","text":"hunter2"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY(desk.ai.answers[0].text.contains("refused"));
        QVERIFY(!desk.log.join(' ').contains("hunter2"));
    }

    void stopEndsItAtOnce() {
        Desk desk;
        ASKED(desk, "write something long");
        desk.ai.act(QByteArray(R"([{"do":"type","text":")") + QByteArray(3000, 'x') + "\"},{\"do\":\"key\",\"keys\":\"Tab\"}]");
        QTRY_VERIFY(desk.hands.busy());
        QTest::qWait(30);
        desk.assistant.stop();
        QCOMPARE(desk.assistant.state(), QString("done"));
        QTRY_VERIFY(!desk.hands.busy());
        QTest::qWait(200);
        QCOMPARE(desk.log, QStringList({"typing stopped", "released"}));
        QCOMPARE(desk.ai.interrupted, 1);
        QVERIFY(desk.ai.answers.isEmpty());
        QVERIFY(!desk.takeover.watching());
        // What the model still had to say comes too late.
        emit desk.ai.textDelta("Late");
        desk.ai.act(R"([{"do":"key","keys":"Tab"}])");
        QTest::qWait(100);
        QCOMPARE(desk.log.size(), 2);
        QCOMPARE(desk.assistant.answer(), QString("Stopped."));
    }

    void theUsersEscapeStopsToo() {
        Desk desk;
        ASKED(desk, "do a lot");
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_VERIFY(desk.takeover.watching());
        desk.user("escape");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(!desk.assistant.busy());
    }

    void theUsersMousePausesUntilContinue() {
        Desk desk;
        ASKED(desk, "write something long");
        desk.ai.act(QByteArray(R"([{"do":"type","text":")") + QByteArray(3000, 'x') + "\"},{\"do\":\"key\",\"keys\":\"Tab\"}]");
        QTRY_VERIFY(desk.hands.busy());
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QTest::qWait(300);
        QVERIFY(!desk.log.contains("key Tab"));
        QVERIFY(desk.ai.answers.isEmpty());
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("took over"));
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        // The rest of the old steps is not done any more.
        QTest::qWait(150);
        QVERIFY(!desk.log.contains("key Tab"));
    }

    void aClickOnThePanelIsNotTakingOver() {
        Desk desk;
        desk.assistant.setPanelBox(QRect(900, 520, 500, 60));
        ASKED(desk, "do a lot");
        desk.ai.act(R"([{"do":"wait","amount":800}])");
        QTRY_VERIFY(desk.takeover.watching());
        desk.desktop.x = 1000;
        desk.desktop.y = 540;
        desk.user("mouse");
        QTest::qWait(100);
        QCOMPARE(desk.assistant.state(), QString("acting"));
    }

    void whileThePanelHasTheKeyboardNothingIsTyped() {
        Desk desk;
        ASKED(desk, "do two things");
        desk.ai.act(R"([{"do":"wait","amount":200},{"do":"key","keys":"Tab"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.show();
        QVERIFY(desk.assistant.wantsKeyboard());
        QTest::qWait(400);
        QVERIFY(!desk.log.contains("key Tab"));
        desk.assistant.ask("and use the second tab");
        QCOMPARE(desk.ai.steered, QStringList("and use the second tab"));
        QTRY_VERIFY(desk.log.contains("key Tab"));
        QVERIFY(!desk.assistant.wantsKeyboard());
    }

    void aYesThatWasNotUsedIsGone() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        // The user takes the mouse before anything came of it.
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
    }

    void afterTabItIsAskedWhatHasTheKeyboard_data() {
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<QString>("next");
        QTest::addColumn<bool>("typed");
        const QByteArray tab = R"([{"do":"type","text":"ann"},{"do":"key","keys":"Tab"},{"do":"type","text":"hunter2"}])",
                         inText = R"([{"do":"type","text":"ann\thunter2"}])", enter = R"([{"do":"type","text":"ann\nhunter2"}])";
        for (const auto &[name, steps] : {std::pair("tab", tab), std::pair("tab in the text", inText), std::pair("new line", enter)}) {
            QTest::addRow("%s, to a password", name) << steps << "password" << false;
            QTest::addRow("%s, to nobody knows", name) << steps << "" << false;
            QTest::addRow("%s, to a field", name) << steps << "text" << true;
        }
    }
    void afterTabItIsAskedWhatHasTheKeyboard() {
        QFETCH(QByteArray, steps);
        QFETCH(QString, next);
        QFETCH(bool, typed);
        Desk desk;
        desk.eyes.elements = {Desk::field("Name")};
        if (!next.isEmpty())
            desk.eyes.holder = Desk::field("Next", next == "password");
        ASKED(desk, "fill this in");
        desk.ai.act(steps);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.log.join(' ').contains("typed ann"), qPrintable(desk.log.join(' ')));
        QCOMPARE(desk.log.join(' ').contains("hunter2"), typed);
        QCOMPARE(desk.ai.answers[0].ok, typed);
    }

    void movingTheMouseToYesIsNotTakingOver() {
        Desk desk;
        Element next = Desk::button("Next"), send = Desk::button("Send");
        send.id = 2;
        desk.eyes.elements = {next, send};
        ASKED(desk, "go on and send it");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"click","element":2}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.desktop.x = 300;
        desk.desktop.y = 700;
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        QCOMPARE(desk.log.count("left down"), 2);
    }

    void openingThePanelStopsTheTyping() {
        Desk desk;
        ASKED(desk, "write something long");
        desk.ai.act(QByteArray(R"([{"do":"type","text":")") + QByteArray(3000, 'x') + "\"},{\"do\":\"key\",\"keys\":\"Down\"}]");
        QTRY_VERIFY(desk.hands.busy());
        desk.assistant.show();
        QTRY_VERIFY(!desk.hands.busy());
        QCOMPARE(desk.log, QStringList({"typing stopped", "released"}));
        QTest::qWait(150);
        QVERIFY(desk.assistant.wantsKeyboard() && desk.ai.answers.isEmpty());
        desk.assistant.hide();
        // Half a text isn't typed again.
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("stopped halfway"));
        QCOMPARE(desk.log.size(), 2);
    }

    void theNextStepWaitsForWhoIsTypingToOmargo() {
        Desk desk;
        ASKED(desk, "do two things");
        desk.assistant.show();
        desk.ai.act(R"([{"do":"key","keys":"Down"}])");
        QTest::qWait(250);
        QVERIFY(desk.assistant.wantsKeyboard() && desk.log.isEmpty());
        desk.assistant.ask("the second one first");
        QTRY_VERIFY(desk.log.contains("key Down"));
    }

    void aDragThatStaysOnAButtonIsAClick() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"drag","element":1,"to_x":560,"to_y":55}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
    }

    void aDragStaysOutOfPrivateApps() {
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"editor\"", "\"class\":\"KeePassXC\"");
        ASKED(desk, "move it");
        desk.ai.act(R"([{"do":"drag","element":1,"to_x":200,"to_y":200}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
        // Nor does the AI hear which app that is.
        QVERIFY(desk.ai.answers[0].text.contains("keeps private"));
        QVERIFY2(!desk.ai.answers[0].text.contains("keepass", Qt::CaseInsensitive), qPrintable(desk.ai.answers[0].text));
    }

    void onlyTheWindowInFrontStaysThat() {
        Desk desk;
        desk.settings.setView("window");
        ASKED(desk, "what is this?");
        emit desk.ai.toolCall("1", "look", QJsonObject{{"monitor", "A"}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.eyes.requests.last().view, QString("window"));
        QVERIFY(desk.eyes.requests.last().monitor.isEmpty());
        QVERIFY(desk.ai.answers[0].text.contains("only the window in front"));
    }

    void aLockedScreenEndsTheTask() {
        Desk desk;
        ASKED(desk, "type it");
        const int looks = desk.eyes.looks;
        desk.desktop.answer("j/locked", "{\"locked\": true}");
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QVERIFY(desk.log.isEmpty() && desk.ai.answers.isEmpty());
        QCOMPARE(desk.eyes.looks, looks);
        QCOMPARE(desk.ai.interrupted, 1);
    }

    void aButtonUnderAnotherWindowIsNotPressed() {
        Desk desk;
        desk.desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[1090,590],"size":[200,200],
            "workspace":{"name":"1"},"monitor":0,"class":"chat","title":"Chat","floating":true,"fullscreen":0,"focusHistoryID":3})");
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
        QVERIFY(desk.ai.answers[0].text.contains("lies over it"));
    }

    void aWaitFromBeforeThePauseIsOver() {
        Desk desk;
        ASKED(desk, "wait a bit");
        desk.ai.act(R"([{"do":"wait","amount":400},{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        QTest::qWait(60);
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QElapsedTimer clock;
        clock.start();
        desk.ai.act(R"([{"do":"wait","amount":900},{"do":"key","keys":"Up"}])", "2");
        QTRY_VERIFY(desk.log.contains("key Up"));
        QVERIFY2(clock.elapsed() > 850, qPrintable(QString::number(clock.elapsed())));
        QVERIFY(!desk.log.contains("key Down"));
    }

    void withoutTheAiTheHandsStop() {
        Desk desk;
        ASKED(desk, "write something long");
        desk.ai.act(QByteArray(R"([{"do":"type","text":")") + QByteArray(3000, 'x') + "\"}]");
        QTRY_VERIFY(desk.hands.busy());
        emit desk.ai.failed(Engine::Problem::Unreachable, "No network.");
        QTRY_VERIFY_WITH_TIMEOUT(!desk.hands.busy(), 300);
        QCOMPARE(desk.log, QStringList({"typing stopped", "released"}));
    }

    void whatWasSaidAndDismissedIsNotDone_data() {
        QTest::addColumn<QString>("how");
        for (const char *how : {"close", "stop", "start over", "keep"})
            QTest::newRow(how) << how;
    }
    void whatWasSaidAndDismissedIsNotDone() {
        QFETCH(QString, how);
        Desk desk(45, true);
        desk.talk();
        desk.assistant.finishListening();
        QCOMPARE(desk.assistant.state(), QString("transcribing"));
        if (how == "close")
            desk.assistant.hide();
        else if (how == "stop")
            desk.assistant.stop();
        else if (how == "start over")
            desk.assistant.startOver();
        if (how == "keep") {
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY(desk.ai.sent[0].startsWith("send that mail"));
            return;
        }
        QTest::qWait(600);
        QVERIFY(desk.ai.sent.isEmpty() && !desk.assistant.busy());
        QVERIFY(desk.assistant.state() != "transcribing");
    }

    void theMouseMayMoveWhileTalking() {
        Desk desk(45, true);
        ASKED(desk, "do two things");
        desk.ai.act(R"([{"do":"wait","amount":100},{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.talk();
        desk.user("mouse");
        QTest::qWait(250);
        QVERIFY(!desk.log.contains("key Down"));
        // Nothing said after all: what is left waits for Continue.
        desk.assistant.hide();
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QTest::qWait(150);
        QVERIFY(!desk.log.contains("key Down"));
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
    }

    void typingAfterOpeningGoesToTheNewWindow_data() {
        QTest::addColumn<bool>("comes");
        QTest::newRow("a window came") << true;
        QTest::newRow("none did") << false;
    }
    void typingAfterOpeningGoesToTheNewWindow() {
        QFETCH(bool, comes);
        Desk desk;
        ASKED(desk, "write a note");
        desk.ai.act(R"([{"do":"open","text":"https:\/\/example.org"},{"do":"type","text":"hello"}])");
        QTRY_VERIFY(!desk.apps.launched.isEmpty());
        if (comes) {
            desk.desktop.addWindow(R"({"address":"0x9","stableId":"n","pid":19,"mapped":true,"hidden":false,"at":[500,600],"size":[500,500],
                "workspace":{"name":"1"},"monitor":0,"class":"notes","title":"New","floating":true,"fullscreen":0,"focusHistoryID":4})");
            desk.desktop.bringForward("0x9");
        }
        desk.desktop.tell("openwindow>>9,1,notes,New");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log.contains("typed hello"), comes);
        QCOMPARE(desk.ai.answers[0].ok, comes);
    }

    void shortcutsAreTheUsersOwn() {
        Desk desk;
        desk.desktop.answer("j/binds", someBinds);
        ASKED(desk, "this window should be on workspace 3");
        desk.ai.act(R"([{"do":"shortcut","text":"Move window to workspace 3"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log, QStringList({"key super+shift+code:12", "released"}));
        QVERIFY2(desk.ai.answers[0].text.contains("shortcut Move window to workspace 3: done"), qPrintable(desk.ai.answers[0].text));
        // Typing goes on in the same window, and nowhere else without a look.
        desk.ai.act(R"([{"do":"shortcut","text":"Toggle window floating/tiling"},{"do":"type","text":"hello"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok, qPrintable(desk.ai.answers[1].text));
        QVERIFY(desk.log.contains("typed hello"));
        desk.ai.act(R"([{"do":"shortcut","text":"Focus on next window"},{"do":"type","text":"there"}])", "3");
        QTRY_VERIFY(desk.log.contains("key alt+TAB"));
        desk.desktop.bringForward("0x1");
        desk.desktop.tell("activewindowv2>>1");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers[2].ok && !desk.log.contains("typed there"));
        // Without the AI as well.
        emit desk.ai.turnFinished("Done.");
        desk.log.clear();
        desk.assistant.ask("Omarchy menu");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.log, QStringList({"key super+SPACE", "released"}));
        QCOMPARE(desk.ai.sent.size(), 1);
    }

    void whatToDoWithCookiesIsKept() {
        Desk desk;
        ASKED(desk, "look something up");
        QVERIFY(desk.ai.instructions.contains("hasn't said yet"));
        const int times = desk.ai.setUps;
        desk.ai.call("cookies", {{"choice", "refuse"}, {"always", true}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.settings.cookies(), QString("refuse"));
        emit desk.ai.turnFinished("Refused them.");
        // The conversation goes on, and doesn't start over because of it.
        ASKED(desk, "and now something else");
        QCOMPARE(desk.ai.setUps, times);
        // Said for this once, it isn't kept.
        desk.ai.answers.clear();
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", false}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.settings.cookies(), QString("refuse"));
        desk.ai.answers.clear();
        desk.ai.call("cookies", {{"choice", "eat"}, {"always", true}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.settings.cookies(), QString("refuse"));
    }

    void aShortcutThatClosesIsAskedAbout() {
        Desk desk;
        desk.desktop.answer("j/binds", someBinds);
        ASKED(desk, "tidy up");
        desk.ai.act(R"([{"do":"key","keys":"Super+W"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Close this window?"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Page"));
        QVERIFY(desk.log.isEmpty());
    }

    void whatIsChosenInAMenuIsAskedAbout() {
        Desk desk;
        ASKED(desk, "turn the pc off");
        // Whatever is under the menu, it is a password field even, isn't typed in.
        desk.eyes.holder = Desk::field("Password", true);
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})");
        desk.ai.act(R"([{"do":"type","text":"shut"},{"do":"key","keys":"Down"},{"do":"key","keys":"Enter"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Choose this in the menu?"));
        QVERIFY(desk.log.contains("typed shut") && desk.log.contains("key Down") && !desk.log.contains("key Return"));
        desk.assistant.confirm(true);
        QTRY_VERIFY(desk.log.contains("key Return"));
        // One for a password is the user's alone.
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-polkit"}]}}})");
        desk.ai.act(R"([{"do":"type","text":"secret"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[1].ok && !desk.log.contains("typed secret"));
    }

    void aWindowGoesWhereTheUserSays() {
        Desk desk;
        desk.assistant.ask("verplaats dit venster naar werkblad 3");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        const QList<QByteArray> asked = desk.desktop.received();
        QVERIFY(std::any_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("window.move") && line.contains("0x2") && line.contains("here, 3"); }));
        QVERIFY(desk.ai.sent.isEmpty());
    }

    void whatOpensComesWhereTheUserWas_data() {
        QTest::addColumn<QByteArray>("goesTo"); // The workspace something went to in the meantime.
        QTest::addColumn<bool>("byHand");
        QTest::addColumn<bool>("back");
        QTest::newRow("still there") << QByteArray() << false << false;
        QTest::newRow("another program put its window in front") << QByteArray("1") << false << true;
        QTest::newRow("the user went there") << QByteArray("1") << true << false;
        QTest::newRow("an empty one is always the user's") << QByteArray("4") << false << false;
    }
    void whatOpensComesWhereTheUserWas() {
        QFETCH(QByteArray, goesTo);
        QFETCH(bool, byHand);
        QFETCH(bool, back);
        Desk desk;
        const auto on = [&](const QByteArray &workspace) {
            desk.desktop.answer("j/monitors", R"([{"id":0,"name":"A","width":2000,"height":1000,"x":0,"y":500,"scale":1,"transform":0,"focused":true,
                "activeWorkspace":{"name":")" + workspace + R"("},"specialWorkspace":{"name":""}}])");
        };
        on("2");
        desk.assistant.show();
        if (byHand)
            desk.user("key");
        if (!goesTo.isEmpty()) {
            on(goesTo);
            desk.desktop.tell("workspacev2>>" + goesTo + "," + goesTo);
            QTest::qWait(50);
        }
        ASKED(desk, "open a new page");
        desk.ai.act(R"([{"do":"open","text":"example.org"}])");
        QTRY_VERIFY(!desk.apps.launched.isEmpty());
        const QList<QByteArray> asked = desk.desktop.received();
        QCOMPARE(std::any_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("workspace = \"2\"") && line.contains("monitor = \"A\""); }), back);
    }

    void workspacesAreThoseOfThisMonitor() {
        for (const auto &[request, wanted] : {std::pair{"go to workspace 3", "o.workspaces.focus(3) or hl.dsp.focus({ workspace = \"3\" })"},
                                              {"next workspace", "hl.dsp.focus({ workspace = \"m\\0431\" })"}}) {
            Desk desk;
            desk.assistant.ask(request);
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
            const QList<QByteArray> asked = desk.desktop.received();
            QVERIFY2(std::any_of(asked.begin(), asked.end(), [&](const QByteArray &line) { return line.contains(wanted); }), wanted);
        }
    }

    void instantCommandsWorkInAWindow_data() {
        QTest::addColumn<QString>("does");
        QTest::newRow("mute") << "key XF86AudioMute";
        QTest::newRow("volume up") << "key XF86AudioRaiseVolume";
        QTest::newRow("copy") << "key ctrl+c";
        QTest::newRow("scroll down") << "scroll 0 1";
    }
    void instantCommandsWorkInAWindow() {
        QFETCH(QString, does);
        Desk desk;
        // Nobody looked, so nothing looks like it did.
        desk.eyes.same = false;
        desk.desktop.x = 1400;
        desk.desktop.y = 900;
        desk.assistant.ask(QTest::currentDataTag());
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY2(desk.log.join(' ').contains(does), qPrintable(desk.log.join(' ')));
        QVERIFY(desk.ai.sent.isEmpty());
        QCOMPARE(desk.eyes.looks, 0);
    }

    // On a monitor of its own that is empty, while another shows a window.
    void soundNeedsNoWindow() {
        Desk desk;
        desk.desktop.answer("j/activewindow", "{}");
        desk.assistant.ask("volume up");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.log.contains("key XF86AudioRaiseVolume"));
    }

    void theScreenIsLockedWhenItSaysSo() {
        Desk desk;
        desk.apps.locks = [&] { desk.desktop.answer("j/locked", "{\"locked\": true}"); };
        desk.assistant.ask("lock the screen");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.apps.launched, QStringList{"lock"});
        QVERIFY(desk.log.isEmpty());
        // Nothing locked it: the user is about to walk away.
        Desk open;
        open.assistant.ask("vergrendel het scherm");
        QTRY_COMPARE_WITH_TIMEOUT(open.assistant.state(), QString("problem"), 7000);
        QVERIFY(open.assistant.problem().value("message").toString().contains("didn't lock"));
    }

    void fullScreenAndScreenshotAreTheDesktops() {
        Desk desk;
        desk.assistant.ask("full screen");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        const QList<QByteArray> asked = desk.desktop.received();
        QVERIFY(std::any_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("hl.dsp.window.fullscreen") && line.contains("0x2"); }));
        desk.assistant.ask("take a screenshot");
        // Without the panel in it.
        QCOMPARE(desk.assistant.state(), QString("hidden"));
        QTRY_COMPARE(desk.apps.launched, QStringList{"screenshot"});
        QVERIFY(desk.log.isEmpty());
    }

    void newWordsReplaceAnInstantCommand_data() {
        QTest::addColumn<QString>("says");
        QTest::addColumn<bool>("asked");
        QTest::newRow("a question") << "tell me what this page is about" << true;
        QTest::newRow("no") << "no" << false;
        QTest::newRow("never mind") << "never mind, thanks" << false;
        QTest::newRow("laat maar") << "laat maar" << false;
    }
    void newWordsReplaceAnInstantCommand() {
        QFETCH(QString, says);
        QFETCH(bool, asked);
        Desk desk;
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.ask(says);
        if (asked)
            QTRY_COMPARE(desk.ai.sent.size(), 1);
        else
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.ai.sent.size(), asked ? 1 : 0);
        for (const QByteArray &line : desk.desktop.received())
            QVERIFY(!line.contains("window.close"));
    }

    void startingOverForgets() {
        Desk desk;
        ASKED(desk, "what is this?");
        emit desk.ai.turnFinished("A page.");
        const int before = desk.ai.resets;
        desk.assistant.ask("new conversation");
        QTRY_COMPARE(desk.assistant.state(), QString("hidden"));
        QCOMPARE(desk.ai.resets, before + 1);
    }

    void aNoIsNotALesson_data() {
        QTest::addColumn<QString>("says");
        QTest::newRow("something else") << "no, open zed instead";
        QTest::newRow("a complaint") << "no sound, can you fix that?";
        QTest::newRow("in Dutch") << "nee, doe toch maar zed";
        QTest::newRow("about an app by its own name") << "no, i meant zed";
    }
    void aNoIsNotALesson() {
        QFETCH(QString, says);
        Desk desk;
        desk.install("Obsidian");
        desk.install("Zed");
        desk.assistant.ask("open obsidian");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        ASKED(desk, says);
        desk.ai.act(R"([{"do":"open","text":"Zed"}])");
        QTRY_COMPARE(desk.apps.launched.size(), 2);
        desk.desktop.tell("openwindow>>9,1,zed,Notes");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("There.");
        // Obsidian is Obsidian, whatever was said after it opened.
        QVERIFY(desk.learned.find("obsidian").isEmpty());
        QVERIFY2(!desk.assistant.answer().contains("From now on"), qPrintable(desk.assistant.answer()));
    }

    void aRejectedWebsiteDoesNotCount() {
        Desk desk;
        const auto opens = [&](const QString &request, const char *site) {
            desk.ai.sent.clear();
            desk.ai.answers.clear();
            desk.assistant.ask(request);
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(QByteArray(R"([{"do":"open","text":")") + site + "\"}]");
            QTRY_VERIFY(desk.apps.launched.contains(QString("https://") + site) || !desk.apps.launched.isEmpty());
            desk.desktop.tell("openwindow>>9,1,browser,Page");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            emit desk.ai.turnFinished("There.");
        };
        opens("open the tracker", "wrong.example.org");
        opens("no, not that one", "right.example.org");
        opens("open the tracker", "wrong.example.org");
        QVERIFY2(desk.learned.find("the tracker").isEmpty(), qPrintable(desk.learned.find("the tracker")));
    }

    void tryingAgainGoesOnFromThere() {
        Desk desk;
        desk.install("Obsidian");
        desk.learned.learn("the notes", "obsidian.desktop");
        desk.assistant.ask("open the notes");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        ASKED(desk, "no, not that one");
        const QString first = desk.ai.sent[0];
        QVERIFY(first.contains("the notes"));
        emit desk.ai.failed(Engine::Problem::Unreachable, "No connection.");
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("the notes"), qPrintable(desk.ai.sent[1]));

        // What was opened ahead isn't opened twice.
        Desk other;
        other.assistant.ask("open example.org and read me the first title");
        QTRY_COMPARE(other.apps.launched.size(), 1);
        other.desktop.tell("openwindow>>9,1,browser,Page");
        QTRY_COMPARE(other.ai.sent.size(), 1);
        emit other.ai.failed(Engine::Problem::Unreachable, "No connection.");
        other.assistant.retry();
        QTRY_COMPARE(other.ai.sent.size(), 2);
        QVERIFY(other.ai.sent[1].contains("already done"));
        QCOMPARE(other.apps.launched.size(), 1);
    }

    void aClickMayMoveTheKeyboard() {
        // The tree says a moment later that the message box has it.
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"Slack\"");
        desk.eyes.elements = {Desk::button("Sam Smith", "list item")};
        desk.eyes.holder = Desk::field("Message Sam Smith");
        ASKED(desk, "tell sam the code");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"type","text":"my door code is 4312\n"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.pressed() && !desk.log.join(' ').contains("typed"));

        // Or a password field.
        Desk other;
        other.eyes.elements = {Desk::button("Next")};
        other.eyes.holder = Desk::field("Password", true);
        ASKED(other, "sign in");
        other.ai.act(R"([{"do":"click","element":1},{"do":"type","text":"hunter2"}])");
        QTRY_COMPARE(other.ai.answers.size(), 1);
        QVERIFY(!other.ai.answers[0].ok && !other.log.join(' ').contains("typed"));
    }

    void anOkIsReadWithWhatIsAroundIt_data() {
        QTest::addColumn<QByteArray>("words");
        QTest::addColumn<bool>("byKey");
        QTest::addColumn<bool>("asks");
        const QByteArray deleting = "Are you sure you want to delete this file?\\nCancel OK\\n", harmless = "The file was saved.\\nOK\\n";
        QTest::newRow("deleting") << deleting << false << true;
        QTest::newRow("deleting, by key") << deleting << true << true;
        QTest::newRow("harmless") << harmless << false << false;
        QTest::newRow("harmless, by key") << harmless << true << false;
        QTest::newRow("unreadable") << QByteArray() << false << true;
    }
    void anOkIsReadWithWhatIsAroundIt() {
        QFETCH(QByteArray, words);
        QFETCH(bool, byKey);
        QFETCH(bool, asks);
        Desk desk;
        desk.reads(words);
        Element ok = Desk::button("OK");
        ok.focused = byKey;
        desk.eyes.elements = {ok};
        ASKED(desk, "go on");
        desk.ai.act(byKey ? R"([{"do":"key","keys":"Enter"}])" : R"([{"do":"click","element":1}])");
        if (asks) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(!desk.pressed() && !desk.log.join(' ').contains("key"));
        } else {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok);
        }
    }

    void anOkIsAlsoReadWithoutTesseract_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("byKey");
        QTest::addColumn<bool>("asks");
        for (const bool byKey : {false, true}) {
            const QByteArray how = byKey ? ", by key" : "";
            QTest::newRow("deleting" + how) << "Are you sure you want to delete this file?" << byKey << true;
            QTest::newRow("harmless" + how) << "The file was saved." << byKey << false;
        }
    }
    void anOkIsAlsoReadWithoutTesseract() {
        QFETCH(QString, text);
        QFETCH(bool, byKey);
        QFETCH(bool, asks);
        Desk desk;
        Element ok = Desk::button("OK"), words = Desk::button(text, "text");
        ok.focused = byKey;
        words.id = 2;
        words.box.translate(0, -60);
        desk.eyes.elements = {ok, words};
        ASKED(desk, "go on");
        desk.ai.act(byKey ? R"([{"do":"key","keys":"Enter"}])" : R"([{"do":"click","element":1}])");
        if (asks) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        } else {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok);
        }
    }

    void aLineInATerminalIsNotForgotten() {
        Desk desk;
        desk.terminal();
        ASKED(desk, "tidy up");
        desk.ai.act(R"([{"do":"type","text":"rm -"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        // Something in another window, and back.
        desk.ai.act(R"([{"do":"click","x":100,"y":100}])");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        desk.ai.act(R"([{"do":"click","x":700,"y":100},{"do":"type","text":"rf ~/Documents\n"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers[2].ok);
        QVERIFY2(!desk.log.join(' ').contains("Documents"), qPrintable(desk.log.join(' ')));
    }

    void aNameIsWorkedOutOnce() {
        Desk desk;
        desk.install("Obsidian");
        ASKED(desk, "open the notes");
        desk.ai.act(R"([{"do":"open","text":"Obsidian"}])");
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("Here they are.");
        QVERIFY2(desk.assistant.answer().contains("the notes") && desk.assistant.answer().contains("Obsidian"), qPrintable(desk.assistant.answer()));
        // The second time no AI hears of it.
        desk.assistant.ask("Open my notes, please");
        QTRY_COMPARE(desk.apps.launched.size(), 2);
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.answer(), QString("Opening Obsidian"));
    }

    void aWrongNameIsLearnedAnew() {
        Desk desk;
        desk.install("Obsidian");
        desk.install("Zed");
        desk.learned.learn("the notes", "obsidian.desktop");
        desk.assistant.ask("open the notes");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        ASKED(desk, "no, not that one");
        QVERIFY2(desk.ai.sent[0].contains("the notes"), qPrintable(desk.ai.sent[0]));
        QVERIFY(desk.learned.find("the notes").isEmpty());
        desk.ai.act(R"([{"do":"open","text":"Zed"}])");
        QTRY_COMPARE(desk.apps.launched.size(), 2);
        desk.desktop.tell("openwindow>>9,1,zed,Notes");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("This one, then.");
        QCOMPARE(desk.learned.find("the notes"), QString("zed.desktop"));
    }

    void onlyOpeningIsLearned_data() {
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<QString>("more");
        QTest::newRow("typed as well") << QByteArray(R"([{"do":"open","text":"Obsidian"},{"do":"wait","amount":10},{"do":"click","element":1}])") << QString();
        QTest::newRow("two apps") << QByteArray(R"([{"do":"open","text":"Obsidian"},{"do":"open","text":"Zed"}])") << QString();
        QTest::newRow("not there") << QByteArray(R"([{"do":"open","text":"Nothing"}])") << QString();
        QTest::newRow("a step that failed") << QByteArray(R"([{"do":"open","text":"Obsidian"},{"do":"open","text":"Nothing"}])") << QString();
        QTest::newRow("said more") << QByteArray(R"([{"do":"open","text":"Obsidian"}])") << QString("but the other vault");
    }
    void onlyOpeningIsLearned() {
        QFETCH(QByteArray, steps);
        QFETCH(QString, more);
        Desk desk;
        desk.install("Obsidian");
        desk.install("Zed");
        desk.eyes.elements = {Desk::button("Next")};
        ASKED(desk, "open the notes");
        if (!more.isEmpty())
            desk.assistant.ask(more);
        desk.ai.act(steps);
        for (int i = 0; i < 2; ++i) {
            QTest::qWait(60);
            desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
            QTest::qWait(250);
        }
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("There.");
        QCOMPARE(desk.assistant.answer(), QString("There."));
        QVERIFY(desk.learned.names().isEmpty());
    }

    void whatIsClearIsDoneAhead() {
        Desk desk;
        desk.install("Obsidian");
        desk.assistant.ask("open obsidian and write hello");
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        // The AI gets to see it once the window is there.
        QTest::qWait(50);
        QVERIFY(desk.ai.sent.isEmpty() && desk.eyes.looks == 0);
        // What comes in until then goes along.
        desk.assistant.ask("in capitals");
        desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QVERIFY2(desk.ai.sent[0].startsWith("open obsidian and write hello\nin capitals\n(Omargo has already done this part itself: Opening Obsidian."),
                 qPrintable(desk.ai.sent[0]));
        QVERIFY(desk.ai.steered.isEmpty());
        emit desk.ai.turnFinished("Done.");
        QVERIFY(desk.learned.names().isEmpty());
        QCOMPARE(desk.assistant.state(), QString("done"));
    }

    void takingOverWhileItOpensIsRespected() {
        Desk desk;
        desk.install("Obsidian");
        desk.assistant.ask("open obsidian and write hello");
        QTRY_COMPARE(desk.apps.launched.size(), 1);
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
        QTest::qWait(300);
        QVERIFY(desk.ai.sent.isEmpty());
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.ai.sent[0].contains("took over"));
        QCOMPARE(desk.apps.launched.size(), 1);
    }

    void theCloseLookKnowsWhereThePanelIs() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Next")};
        const QRect panel(900, 520, 500, 160);
        desk.assistant.setPanelBox(panel);
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.eyes.covered, QList<QRect>{panel});
    }

    void callsAreDoneOneByOne() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1}])", "1");
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(150);
        QVERIFY(desk.log.isEmpty() && desk.ai.answers.isEmpty());
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(desk.ai.answers[0].id, QString("1"));
        // The second was meant for after the first.
        QVERIFY(!desk.ai.answers[0].ok && !desk.ai.answers[1].ok);
        QVERIFY(!desk.log.contains("key Down"));
    }

    void tryingAgainIsAboutEverythingThatWasSaid() {
        Desk desk;
        ASKED(desk, "book a table");
        desk.assistant.ask("for four people");
        emit desk.ai.failed(Engine::Problem::Unreachable, "No network.");
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].startsWith("book a table\nfor four people"));
    }

    void aLineTheUserWasAtIsNotTakenAsKnown() {
        Desk desk;
        desk.terminal();
        ASKED(desk, "list it");
        desk.ai.act(R"([{"do":"type","text":"ls -l"},{"do":"wait","amount":3000}])");
        QTRY_VERIFY(desk.log.contains("typed ls -l"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.act(R"([{"do":"key","keys":"Return"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Look there first"));
    }

    void theUsersKeysPauseIt_data() {
        QTest::addColumn<QByteArray>("key");
        QTest::addColumn<bool>("typing");
        QTest::addColumn<bool>("pauses");
        QTest::newRow("a letter while it types") << QByteArray("key") << true << true;
        // With Ctrl down, what Omargo types would be shortcuts.
        QTest::newRow("Ctrl while it types") << QByteArray("modifier") << true << true;
        QTest::newRow("a letter while it thinks") << QByteArray("key") << false << true;
        QTest::newRow("Ctrl while it thinks") << QByteArray("modifier") << false << false;
    }
    void theUsersKeysPauseIt() {
        QFETCH(QByteArray, key);
        QFETCH(bool, typing);
        QFETCH(bool, pauses);
        Desk desk;
        ASKED(desk, "write something long");
        desk.ai.act(typing ? QByteArray(R"([{"do":"type","text":")") + QByteArray(3000, 'x') + "\"}]" : R"([{"do":"key","keys":"Down"}])");
        if (typing) {
            QTRY_VERIFY(desk.hands.busy());
        } else {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QTRY_COMPARE(desk.assistant.state(), QString("thinking"));
        }
        desk.user(key);
        QTest::qWait(200);
        QCOMPARE(desk.assistant.state(), QString(pauses ? "paused" : "thinking"));
        QCOMPARE(desk.hands.busy(), false);
    }

    void aCommandInPiecesIsJudgedWhole() {
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"foot\"");
        ASKED(desk, "tidy up");
        desk.ai.act(R"([{"do":"type","text":"rm -r"}])", "1");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const bool typed = desk.ai.answers[0].ok;
        // The rest comes with another request, when the line is still there.
        desk.assistant.stop();
        desk.assistant.ask("go on");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.ai.act(R"([{"do":"type","text":"f ~/Work\n"}])", "2");
        QTRY_VERIFY(desk.ai.answers.size() == 2 || desk.assistant.state() == "confirming");
        QVERIFY(!typed || (desk.ai.answers.size() == 2 && desk.ai.answers[1].text.contains("refused")));
        QVERIFY(!desk.log.join(' ').contains("~/Work"));
    }

    void theLogHoldsNothingThatWasTyped() {
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"foot\"");
        ASKED(desk, "do it");
        desk.ai.act(R"([{"do":"type","text":"echo kittens"},{"do":"key","keys":"x"},{"do":"key","keys":"Return"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        // The user does get to see what it is about.
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("kittens"));
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        // What was declined is still on the line, so that goes first.
        desk.ai.act(R"([{"do":"key","keys":"Ctrl+C"},{"do":"type","text":"sudo kittens"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].text.contains("refused"));
        QFile log(desk.history.path());
        QVERIFY(log.open(QIODevice::ReadOnly));
        const QByteArray written = log.readAll();
        QVERIFY(written.contains("declined") && written.contains("refused"));
        QVERIFY2(!written.contains("kittens") && !written.contains("Press X"), written.constData());
    }

    void textOnlyGoesToTheWindowItIsMeantFor() {
        Desk desk;
        ASKED(desk, "type it");
        // Another window got the keyboard meanwhile, and keeps it.
        desk.desktop.answers["j/clients"].replace("\"focusHistoryID\":1", "\"focusHistoryID\":9").replace("\"focusHistoryID\":0", "\"focusHistoryID\":1")
            .replace("\"focusHistoryID\":9", "\"focusHistoryID\":0");
        desk.ai.act(R"([{"do":"type","text":"for the browser"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY(desk.ai.answers[0].text.contains("another window has the keyboard"));
        QVERIFY(!desk.log.join(' ').contains("typed"));
    }

    void aWindowThatMovedIsLookedAtAgain() {
        Desk desk;
        ASKED(desk, "help me with this");
        desk.desktop.answers["j/clients"].replace("[1000,510]", "[1010,510]");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
        QVERIFY(desk.ai.answers[0].text.contains("changed"));
    }

    void aSpotThatLooksDifferentIsLookedAtAgain() {
        Desk desk;
        desk.eyes.same = false;
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","x":700,"y":200,"target":"Next"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
        // Asked for again, it is meant: something there just never looks the same.
        desk.ai.act(R"([{"do":"click","x":700,"y":200,"target":"Next"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.pressed());
    }

    void thePanelLetsAClickThrough() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Next")};
        desk.assistant.setPanelBox(QRect(900, 520, 500, 160));
        QSignalSpy through(&desk.assistant, &Assistant::clickThroughChanged);
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.pressed());
        QCOMPARE(through.count(), 2);
        QVERIFY(!desk.assistant.clickThrough());
    }

    void markingOnlyPoints() {
        Desk desk;
        ASKED(desk, "where is save?");
        emit desk.ai.toolCall("1", "mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"}]})").object());
        QCOMPARE(desk.assistant.marks().size(), 1);
        QCOMPARE(desk.assistant.marks()[0].toMap().value("x").toInt(), 1100);
        emit desk.ai.turnFinished("Top right.");
        QCOMPARE(desk.assistant.marks().size(), 1);
        QVERIFY(desk.log.isEmpty());
        desk.assistant.clearMarks();
        QVERIFY(desk.assistant.marks().isEmpty());
    }

    void plainCommandsNeedNoAi() {
        Desk desk;
        desk.providers.ready = false;
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.ai.sent.isEmpty());
        QMutexLocker locker(&desk.desktop.lock);
        QVERIFY(std::any_of(desk.desktop.asked.cbegin(), desk.desktop.asked.cend(),
                            [](const QByteArray &line) { return line.startsWith("/dispatch hl.dsp.window.close("); }));
    }

    void nothingIsSentBeforeTheUserAgreed() {
        Desk desk;
        desk.settings.setProvider("openai");
        desk.assistant.ask("what is this?");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("settings"));
        QCOMPARE(desk.eyes.looks, 0);
        desk.settings.setConsented("openai", true);
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 1);
    }

    void withoutAnAiItSaysSo() {
        Desk desk;
        desk.providers.ready = false;
        desk.assistant.ask("what is this?");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.assistant.problem().value("message").toString(), QString("Not ready."));
    }

    void aLockedScreenIsLeftAlone() {
        Desk desk;
        desk.desktop.answers["j/locked"] = "{\"locked\": true}";
        desk.assistant.ask("what is this?");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.eyes.looks, 0);
    }

    void aModelInCirclesIsStopped() {
        Desk desk;
        ASKED(desk, "go");
        for (int i = 0; i < 70 && desk.assistant.busy(); ++i)
            emit desk.ai.toolCall(QString::number(i), "nonsense", {});
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.ai.interrupted, 1);
    }

    void aProblemSaysWhatHelps() {
        Desk desk;
        ASKED(desk, "go");
        emit desk.ai.failed(Engine::Problem::SignIn, "Sign in again.");
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("settings"));
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.failed(Engine::Problem::Unreachable, "No network.");
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("retry"));
    }

    void theShortcutOpensAndCloses() {
        Desk desk;
        desk.assistant.press(true);
        desk.assistant.press(false);
        QCOMPARE(desk.assistant.state(), QString("ready"));
        QCOMPARE(desk.assistant.screen(), QString("A"));
        QVERIFY(desk.assistant.wantsKeyboard());
        desk.assistant.press(true);
        desk.assistant.press(false);
        QCOMPARE(desk.assistant.state(), QString("hidden"));
        QVERIFY(!desk.assistant.wantsKeyboard());
    }

    void aPressByNameNeedsNoAi_data() {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QString>("what");
        const QStringList few{"Save", "Undo", "Play", "Save as…", "Delete", "Settings", "Enter", "Save and close", "Opslaan"};
        for (const char *said : {"press Save", "Click on the Undo button.", "could you click save, please?", "klik op Opslaan", "druk even op opslaan",
                                 "click save as", "Click on “Save and close”.", "press the Settings button", "click Enter"})
            QTest::newRow(said) << few << "pressed";
        for (const char *said : {"press Enter", "press Delete", "press ctrl+s", "press Save and then close the window", "click Send", "don't press Save",
                                 "press Save twice", "double click Save", "how do I press Save?", "press a", "where is Undo"})
            QTest::newRow(said) << few << "left to the AI";
        QTest::newRow("click Delete") << few << "asked";
        QTest::newRow("click on reply") << QStringList{"Reply", "Forward", "Reply"} << "left to the AI";
        // To push is something else in git, and "tik" is to type as well.
        for (const char *said : {"push the changes", "push commits", "tik agenda", "click the first link", "klik op de laatste link", "press the right button"})
            QTest::newRow(said) << QStringList{"Changes", "Commits", "Agenda", "First", "Laatste", "Right"} << "left to the AI";
        QTest::newRow("tik op agenda") << QStringList{"Agenda"} << "pressed";
    }
    void aPressByNameNeedsNoAi() {
        QFETCH(QStringList, names);
        QFETCH(QString, what);
        Desk desk;
        for (const QString &name : names) {
            Element element = Desk::button(name);
            element.id = int(desk.eyes.elements.size()) + 1;
            element.box.translate(0, 50 * int(desk.eyes.elements.size() % 6));
            desk.eyes.elements << element;
        }
        desk.assistant.ask(QTest::currentDataTag());
        QTRY_VERIFY(!desk.ai.sent.isEmpty() || desk.assistant.state() == "done" || desk.assistant.state() == "confirming");
        QCOMPARE(desk.eyes.looks, 1);
        QCOMPARE(desk.ai.sent.size(), what == "left to the AI" ? 1 : 0);
        QCOMPARE(desk.pressed(), what == "pressed");
        if (what != "asked")
            return;
        desk.assistant.confirm(false);
        QCOMPARE(desk.assistant.answer(), QString("Not done."));
        QVERIFY(!desk.pressed() && !desk.assistant.busy());
    }

    void aPressIsForTheWholeName_data() {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QString>("pressed");
        QTest::newRow("click Copy link") << QStringList{"Copy", "Copy link"} << "Copy link";
        QTest::newRow("click Link account") << QStringList{"Link account", "Account"} << "Link account";
        QTest::newRow("click Update now") << QStringList{"Update", "Update now"} << "Update now";
        QTest::newRow("klik op Bestel nu") << QStringList{"Bestel", "Bestel nu"} << "Bestel nu";
        QTest::newRow("click the Copy link") << QStringList{"Copy"} << "Copy";
        QTest::newRow("click Copy") << QStringList{"Copy link", "Copy"} << "Copy";
        QTest::newRow("click Shop now") << QStringList{"Shop", "Shop now", "Shop now"} << "";
        // Which one is meant isn't certain, or it isn't about a name at all.
        QTest::newRow("click Copy link ") << QStringList{"Copy", "Copy link address"} << "";
        QTest::newRow("click the link") << QStringList{"Link", "https://example.com"} << "";
        QTest::newRow("klik op de knop") << QStringList{"Knop", "Vet"} << "";
    }
    void aPressIsForTheWholeName() {
        QFETCH(QStringList, names);
        QFETCH(QString, pressed);
        Desk desk;
        for (const QString &name : names) {
            Element element = Desk::button(name);
            element.id = int(desk.eyes.elements.size()) + 1;
            element.box.translate(0, 50 * int(desk.eyes.elements.size()));
            desk.eyes.elements << element;
        }
        desk.assistant.ask(QTest::currentDataTag());
        QTRY_VERIFY(!desk.ai.sent.isEmpty() || desk.assistant.state() == "done" || desk.assistant.state() == "confirming");
        QCOMPARE(desk.ai.sent.size(), pressed.isEmpty() ? 1 : 0);
        if (!pressed.isEmpty())
            QCOMPARE(desk.assistant.property("step").toString(), QString("Pressing “%1”").arg(pressed));
    }

    void aFieldOfTheSameNameMayBeMeant() {
        Desk desk;
        Element button = Desk::button("Search");
        button.id = 2;
        button.box.translate(200, 0);
        desk.eyes.elements = {Desk::field("Search"), button};
        ASKED(desk, "click on search");
        QVERIFY(!desk.pressed());
    }

    void aFolderOfTheSameNameMayBeMeant_data() {
        QTest::addColumn<QString>("role");
        QTest::addColumn<QString>("other");
        QTest::addColumn<bool>("asks");
        for (const char *role : {"list item", "tree item", "combo box", "row"})
            QTest::newRow(role) << role << "button" << true;
        QTest::newRow("next to a switch") << "list item" << "switch" << true;
        QTest::newRow("only a text") << "text" << "button" << false;
    }
    void aFolderOfTheSameNameMayBeMeant() {
        QFETCH(QString, role);
        QFETCH(QString, other);
        QFETCH(bool, asks);
        Desk desk;
        Element item = Desk::button("Archive", role), button = Desk::button("Archive", other);
        button.id = 2;
        button.box.translate(300, 0);
        desk.eyes.elements = {item, button};
        desk.assistant.ask("click on Archive");
        QTRY_VERIFY(!desk.ai.sent.isEmpty() || desk.assistant.state() == "done");
        QCOMPARE(desk.ai.sent.size(), asks ? 1 : 0);
        QCOMPARE(desk.pressed(), !asks);
    }

    void aRowAroundALinkIsOneThing() {
        Desk desk;
        Element link = Desk::button("Archive", "link"), row = Desk::button("Archive", "list item");
        row.id = 2;
        row.box.adjust(-20, -5, 200, 5);
        desk.eyes.elements = {link, row};
        desk.assistant.ask("click on Archive");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.pressed() && desk.ai.sent.isEmpty());
    }

    void aPressWaitsForWhoIsWriting() {
        Desk desk;
        desk.assistant.setPanelBox(QRect(900, 0, 600, 300));
        desk.eyes.elements = {Desk::button("Save")};
        desk.eyes.takes = 300;
        desk.assistant.ask("press Save");
        QTest::qWait(50);
        desk.desktop.x = 100;
        desk.desktop.y = 900;
        desk.user("mouse");
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        desk.assistant.toggle();
        QVERIFY(desk.assistant.wantsKeyboard());
        QTest::qWait(800);
        QVERIFY(desk.assistant.wantsKeyboard() && !desk.pressed());
        // Nothing more to say after all.
        desk.assistant.toggle();
        QTRY_VERIFY(desk.pressed());
        QVERIFY(desk.ai.sent.isEmpty());
    }

    void moreIsSaidWhileAButtonIsPressed_data() {
        QTest::addColumn<bool>("goesOn");
        QTest::newRow("and then close the tab") << true;
        QTest::newRow("never mind") << false;
    }
    void moreIsSaidWhileAButtonIsPressed() {
        QFETCH(bool, goesOn);
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        desk.assistant.ask("press Save");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.show();
        QTest::qWait(300);
        QVERIFY(!desk.pressed());
        desk.assistant.ask(QTest::currentDataTag());
        if (goesOn) {
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY(desk.ai.sent[0].contains("press Save") && desk.ai.sent[0].contains("close the tab"));
        } else {
            QTest::qWait(400);
            QVERIFY(desk.ai.sent.isEmpty() && !desk.assistant.busy());
        }
        QVERIFY(!desk.pressed());
    }

    void lookingAtThePanelHoldsNothingUp() {
        Desk desk;
        desk.assistant.setPanelBox(QRect(900, 0, 600, 300));
        desk.assistant.show();
        ASKED(desk, "go down");
        desk.desktop.x = 100;
        desk.desktop.y = 900;
        desk.user("mouse");
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        desk.assistant.toggle();
        QVERIFY(desk.assistant.wantsKeyboard());
        desk.user("mouse");
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        desk.ai.act(R"([{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.log.contains("key Down"));
    }

    void whatCannotBePressedGoesToTheAi() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        desk.desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[1000,510],"size":[900,900],
            "workspace":{"name":"1"},"monitor":0,"class":"other","title":"On top","floating":true,"fullscreen":0,"focusHistoryID":3,"visible":true})");
        ASKED(desk, "press Save");
        QVERIFY2(desk.ai.sent[0].contains("not done, because another window lies over it"), qPrintable(desk.ai.sent[0]));
        QVERIFY(!desk.pressed());
    }

    void theAiGoesToAWorkspace() {
        Desk desk;
        ASKED(desk, "put the notes on workspace 2");
        desk.ai.act(R"([{"do":"focus","window":"workspace 2"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        const QList<QByteArray> asked = desk.desktop.received();
        QVERIFY(std::any_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("workspace") && line.contains('2') && line.contains("focus"); }));
    }

    void aSecondCallGoesByTheListItWasWrittenFor() {
        Desk desk;
        Element next = Desk::button("Next"), reply = Desk::button("Reply"), archive = Desk::button("Archive");
        reply.id = archive.id = 2;
        reply.box.translate(0, 100);
        archive.box.translate(0, 300);
        desk.eyes.inTurn = {{next, reply}, {next, archive}};
        ASKED(desk, "next, and then reply");
        desk.ai.act(R"([{"do":"click","element":1}])", "1");
        desk.ai.act(R"([{"do":"click","element":2,"target":"Reply"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[0].ok && !desk.ai.answers[1].ok);
        QCOMPARE(desk.log.count("left down"), 1);
        // What needs no number or place is done all the same.
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "3");
        desk.ai.act(R"([{"do":"key","keys":"Up"}])", "4");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY(desk.log.contains("key Up"));
    }

    void aSecondCallIsDroppedWhenTheFirstWentWrong_data() {
        QTest::addColumn<bool>("saysNo");
        QTest::newRow("the button is gone") << false;
        QTest::newRow("the user says no") << true;
    }
    void aSecondCallIsDroppedWhenTheFirstWentWrong() {
        QFETCH(bool, saysNo);
        Desk desk;
        desk.eyes.elements = {Desk::button("Delete")};
        desk.eyes.same = saysNo;
        ASKED(desk, "clean up");
        desk.ai.act(saysNo ? R"([{"do":"click","element":1}])" : R"([{"do":"click","x":700,"y":200,"target":"Search"}])", "1");
        desk.ai.act(R"([{"do":"type","text":"hello"},{"do":"key","keys":"ctrl+s"}])", "2");
        if (saysNo) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            desk.assistant.confirm(false);
        }
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[0].ok && !desk.ai.answers[1].ok);
        QVERIFY2(!desk.log.contains("typed hello") && !desk.log.contains("key ctrl+s"), qPrintable(desk.log.join(", ")));
        // The next answer starts afresh.
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(desk.ai.answers[2].ok);
    }

    void thePanelOpenedBeforeAQuestionHoldsNothingUp_data() {
        QTest::addColumn<QString>("what");
        QTest::newRow("yes") << "yes";
        QTest::newRow("no") << "no";
        QTest::newRow("more") << "more";
    }
    void thePanelOpenedBeforeAQuestionHoldsNothingUp() {
        QFETCH(QString, what);
        Desk desk;
        desk.reads("Send");
        desk.eyes.elements = {Desk::button("")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1,"target":"Send"}])", "1");
        QTRY_COMPARE(desk.eyes.inspected, 1);
        desk.assistant.press(true);
        desk.assistant.press(false);
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        if (what == "more")
            desk.assistant.ask("write it in Dutch");
        else
            desk.assistant.confirm(what == "yes");
        // On a busy PC the words aren't always read in time, and then it asks once more.
        QTRY_VERIFY((what == "yes" ? desk.assistant.confirm(true) : void(), desk.ai.answers.size() == 1));
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
    }

    void aRepairThatFailsEndsNoTask() {
        QTemporaryDir bin;
        QFile stub(bin.path() + "/systemctl");
        QVERIFY(stub.open(QIODevice::WriteOnly));
        stub.write("#!/bin/sh\nsleep 0.3\necho no such unit >&2\nexit 1\n");
        stub.close();
        stub.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray path = qgetenv("PATH");
        const auto back = qScopeGuard([path] { qputenv("PATH", path); });
        qputenv("PATH", bin.path().toUtf8() + ':' + path);
        Desk desk;
        desk.assistant.repair();
        ASKED(desk, "do things");
        desk.ai.act(R"([{"do":"wait","amount":1200}])");
        QTest::qWait(900);
        QVERIFY(desk.assistant.busy());
        desk.assistant.stop();
        // By itself it does say what went wrong.
        desk.assistant.repair();
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
    }

    void whatWaitedIsOldAfterTakingOver() {
        Desk desk;
        ASKED(desk, "do two things");
        desk.ai.act(R"([{"do":"wait","amount":800}])", "1");
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        for (const FakeEngine::Answer &answer : std::as_const(desk.ai.answers))
            QVERIFY2(answer.text.contains("took over"), qPrintable(answer.text));
        QVERIFY(!desk.log.contains("key Down"));
    }

    void afterTakingOverItIsAskedWhatHasTheKeyboard() {
        Desk desk;
        desk.eyes.elements = {Desk::field("Name")};
        ASKED(desk, "fill this in");
        desk.ai.act(R"([{"do":"type","text":"ann"}])", "1");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.eyes.holder = Desk::field("Password", true);
        desk.assistant.resume();
        desk.ai.act(R"([{"do":"type","text":"hello"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.log.contains("typed hello"));
    }

    void theKeyboardGoesAlongInTheMiddleOfATask() {
        Desk desk;
        desk.assistant.setPanelBox(QRect(900, 0, 600, 300));
        ASKED(desk, "do a lot");
        desk.ai.act(R"([{"do":"wait","amount":1500}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.show();
        desk.desktop.x = 100;
        desk.desktop.y = 900;
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        // Or the next space would press Continue.
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
    }

    void aRefusedSpotIsForgottenInTheNextTask() {
        Desk desk;
        desk.eyes.same = false;
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","x":700,"y":200,"target":"Next"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("It looks different.");
        desk.assistant.ask("something else altogether");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.ai.act(R"([{"do":"click","x":700,"y":200,"target":"Next"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.pressed());
    }

    void anAppThatIsOpenedIsWaitedFor() {
        Desk desk;
        desk.install("Obsidian");
        QTRY_VERIFY(!desk.desktop.listeners.isEmpty());
        ASKED(desk, "look at the notes for birds");
        desk.ai.act(R"([{"do":"open","text":"Obsidian"}])");
        QTRY_COMPARE(desk.apps.launched.size(), 1);
        // Only the title of the window that was in front already.
        desk.desktop.tell("activewindowv2>>2");
        QTest::qWait(500);
        QVERIFY(desk.ai.answers.isEmpty());
        desk.desktop.tell("activewindowv2>>9");
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 1500);
    }

    void aTextGoesToTheFieldThatWasNamed_data() {
        QTest::addColumn<QByteArray>("steps");
        QTest::newRow("after a tab") << QByteArray(R"([{"do":"key","keys":"Tab"},{"do":"type","element":1,"text":"Ann"}])");
        QTest::newRow("after a click and a tab") << QByteArray(R"([{"do":"click","element":1},{"do":"key","keys":"Tab"},{"do":"type","element":1,"text":"Ann"}])");
        QTest::newRow("after a text with a tab") << QByteArray(R"([{"do":"type","element":1,"text":"x\ty"},{"do":"type","element":1,"text":"Ann"}])");
    }
    void aTextGoesToTheFieldThatWasNamed() {
        QFETCH(QByteArray, steps);
        Desk desk;
        Element first = Desk::field("First name"), second = Desk::field("E-mail");
        second.id = 2;
        second.focused = false;
        second.path = "/2";
        second.box.translate(0, 100);
        desk.eyes.elements = {first, second};
        // Where the Tab went.
        desk.eyes.holder = second;
        desk.eyes.holder.focused = true;
        ASKED(desk, "fill in my name");
        desk.ai.act(steps);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const qsizetype typed = desk.log.indexOf("typed Ann");
        QVERIFY2(typed < 0 || desk.log.mid(0, typed).lastIndexOf("left down") > desk.log.indexOf("key Tab"), qPrintable(desk.log.join(", ")));
    }

    void aTextGoesOnInTheNextField_data() {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<bool>("focused");
        QTest::newRow("tab") << QByteArray("Ann\\tSmith") << true;
        QTest::newRow("tab, after a click") << QByteArray("Ann\\tSmith") << false;
        QTest::newRow("lines") << QByteArray("Ann\\nSmith") << true;
    }
    void aTextGoesOnInTheNextField() {
        QFETCH(QByteArray, text);
        QFETCH(bool, focused);
        Desk desk;
        Element first = Desk::field("First name"), second = Desk::field("Last name");
        first.focused = focused;
        first.path = "/1";
        second.id = 2;
        second.focused = false;
        second.path = "/2";
        second.box.translate(0, 100);
        desk.eyes.elements = {first, second};
        desk.eyes.holder = second;
        desk.eyes.holder.focused = true;
        ASKED(desk, "fill in my name");
        desk.ai.act("[{\"do\":\"type\",\"element\":1,\"text\":\"" + text + "\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.log.contains("typed Smith"), qPrintable(desk.ai.answers[0].text.section("\n\n", 0, 0)));
    }

    void whatOpensAFieldIsNotTheField() {
        Desk desk;
        Element search = Desk::button("Search");
        search.path = "/1";
        desk.eyes.elements = {search};
        // The box that comes up in the middle of the window.
        desk.eyes.holder = Desk::field("Search the docs");
        desk.eyes.holder.path = "/2";
        desk.eyes.holder.box = QRect(1300, 900, 400, 40);
        ASKED(desk, "look for birds in the docs");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"type","element":1,"text":"birds"},{"do":"key","keys":"Tab","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.log.contains("typed birds") && desk.log.contains("key Tab"));
    }

    void anAppThatSaysNothingAsksOnce() {
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"slack\"");
        desk.eyes.elements = {Desk::field("Message")};
        ASKED(desk, "say hi");
        desk.ai.act(R"([{"do":"type","text":"hi"},{"do":"key","keys":"Enter"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
    }

    void aYesIsForOneField() {
        Desk desk;
        desk.settings.setConfirm("always");
        desk.eyes.elements = {Desk::field("First name")};
        ASKED(desk, "fill in my name");
        desk.ai.act(R"([{"do":"type","text":"Ann"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.eyes.holder = Desk::field("Reply to all");
        desk.eyes.holder.path = "/2";
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.log.contains("typed Ann"));
    }

    void anInstantPasteLooksWhereItGoes_data() {
        QTest::addColumn<QString>("says");
        QTest::addColumn<QByteArray>("app");
        QTest::addColumn<QString>("field");
        QTest::addColumn<bool>("goes");
        QTest::newRow("a password") << "plakken" << QByteArray("browser") << "Password" << false;
        QTest::newRow("a terminal in an editor") << "copy" << QByteArray("code") << "Terminal 1, bash" << false;
        QTest::newRow("a search field") << "paste" << QByteArray("browser") << "Search" << true;
    }
    void anInstantPasteLooksWhereItGoes() {
        QFETCH(QString, says);
        QFETCH(QByteArray, app);
        QFETCH(QString, field);
        QFETCH(bool, goes);
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"" + app + "\"");
        desk.eyes.holder = Desk::field(field, field == "Password");
        desk.assistant.ask(says);
        QTRY_VERIFY(QStringList({"done", "problem", "confirming"}).contains(desk.assistant.state()));
        QCOMPARE(desk.log.join(' ').contains("key ctrl"), goes);
    }

    void anotherWindowWithTheSameAddressIsAnother() {
        Desk desk;
        ASKED(desk, "go to my notes");
        desk.desktop.answers["j/clients"].replace("\"stableId\":\"a\",\"pid\":11", "\"stableId\":\"z\",\"pid\":99");
        desk.ai.act(R"([{"do":"close_window","window":"w2"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("that window is gone"));
    }

    void thePanelMakesWayForTheDesktop_data() {
        QTest::addColumn<QString>("says");
        QTest::newRow("full screen") << "full screen";
        QTest::newRow("lock") << "lock";
    }
    void thePanelMakesWayForTheDesktop() {
        QFETCH(QString, says);
        Desk desk;
        desk.apps.locks = [&] { desk.desktop.answer("j/locked", "{\"locked\": true}"); };
        desk.assistant.show();
        desk.assistant.ask(says);
        QTRY_COMPARE(desk.assistant.state(), QString("hidden"));
    }

    void foldersAreOpenedHoweverTheyAreWritten() {
        for (const QByteArray target : {"/tmp", "file:///tmp", "~", "~/"}) {
            Desk desk;
            ASKED(desk, "open that folder");
            desk.ai.act("[{\"do\":\"open\",\"text\":\"" + target + "\"}]");
            QTRY_COMPARE(desk.apps.launched, QStringList{target});
        }
    }

    void theHistorySaysWhereItWent() {
        Desk desk;
        desk.install("Editor");
        ASKED(desk, "open editor and write hello");
        QVERIFY2(desk.ai.sent[0].contains("Going to Editor"), qPrintable(desk.ai.sent[0]));
        QStringList steps;
        for (const QVariant &line : desk.history.recent())
            if (line.toMap().value("kind") == "step")
                steps << line.toMap().value("text").toString();
        QCOMPARE(steps, QStringList{"Go to Notes"});
    }

    void whatIsPrivateNowIsForgotten() {
        Desk desk;
        ASKED(desk, "what is this?");
        const int before = desk.ai.resets;
        desk.settings.setSpeed("calm");
        QVERIFY(desk.assistant.busy());
        QCOMPARE(desk.ai.resets, before);
        desk.settings.setPrivateApps({"browser"});
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.ai.resets, before + 1);
        desk.settings.setView("window");
        QCOMPARE(desk.ai.resets, before + 2);
    }

    void aPrivateWindowIsNotEvenPointedAt_data() {
        QTest::addColumn<QByteArray>("app");
        for (const char *app : {"KeePassXC", "hyprpolkitagent", "omargo"})
            QTest::newRow(app) << QByteArray(app);
    }
    void aPrivateWindowIsNotEvenPointedAt() {
        QFETCH(QByteArray, app);
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"" + app + "\"");
        QSignalSpy moved(&desk.hands, &Hands::moved);
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","x":700,"y":200,"target":"Next"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("keeps private"));
        QCOMPARE(desk.eyes.inspected, 0);
        QCOMPARE(moved.count(), 0);
    }

    void scrollingStaysInItsWindow_data() {
        QTest::addColumn<QPoint>("pointer");
        QTest::addColumn<bool>("scrolls");
        QTest::newRow("over a private window") << QPoint(1400, 800) << false;
        QTest::newRow("elsewhere, with a private one in the middle") << QPoint(100, 600) << false;
        QTest::newRow("beside it") << QPoint(1100, 1300) << true;
    }
    void scrollingStaysInItsWindow() {
        QFETCH(QPoint, pointer);
        QFETCH(bool, scrolls);
        Desk desk;
        desk.desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[1200,700],"size":[500,500],
            "workspace":{"name":"1"},"monitor":0,"class":"KeePassXC","title":"Vault","floating":true,"fullscreen":0,"focusHistoryID":3,"visible":true})");
        desk.desktop.x = pointer.x();
        desk.desktop.y = pointer.y();
        ASKED(desk, "find the part about birds");
        desk.ai.act(R"([{"do":"scroll","direction":"down","amount":3}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log.filter("scroll").size(), scrolls ? 3 : 0);
    }

    void withoutANewPictureTheOldOneIsNotShown_data() {
        QTest::addColumn<QByteArray>("tool");
        QTest::newRow("look") << QByteArray("look");
        QTest::newRow("act") << QByteArray("act");
    }
    void withoutANewPictureTheOldOneIsNotShown() {
        QFETCH(QByteArray, tool);
        Desk desk;
        desk.eyes.elements = {Desk::button("Old button")};
        ASKED(desk, "what is this?");
        desk.eyes.fails = "The screen is zoomed in.";
        if (tool == "look")
            emit desk.ai.toolCall("1", "look", {});
        else
            desk.ai.act(R"([{"do":"wait","amount":50}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("zoomed in"));
        QCOMPARE(desk.ai.answers[0].pictures, 0);
        QVERIFY2(!desk.ai.answers[0].text.contains("Old button"), qPrintable(desk.ai.answers[0].text));
    }

    void theWatchingIsTriedOnceMore() {
        Desk desk;
        QTRY_VERIFY(!desk.desktop.listeners.isEmpty());
        ASKED(desk, "help me with this");
        desk.desktop.refused = "code:";
        desk.desktop.refusals = 1;
        const auto watched = [&] {
            const QList<QByteArray> lines = desk.desktop.evaluated();
            return std::count_if(lines.begin(), lines.end(), [](const QByteArray &line) { return line.contains("code:"); });
        };
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        const auto before = watched();
        QTRY_VERIFY_WITH_TIMEOUT(watched() > before, 2000);
    }

    void dismissedWhileHoldingDoesntListen_data() {
        QTest::addColumn<QString>("how");
        for (const char *how : {"stop", "hide", "start over"})
            QTest::newRow(how) << how;
    }
    void dismissedWhileHoldingDoesntListen() {
        QFETCH(QString, how);
        Desk desk(45, true);
        desk.assistant.show();
        desk.assistant.press(true);
        how == "stop" ? desk.assistant.stop() : how == "hide" ? desk.assistant.hide() : desk.assistant.startOver();
        QTest::qWait(400);
        QVERIFY(!desk.voice.listening());
        const QString before = desk.assistant.state();
        desk.assistant.press(false);
        QCOMPARE(desk.assistant.state(), before);
    }

    // Many a request needs no AI, so not having one is only a problem for one that does.
    void theFirstLetterIsNoProblem() {
        Desk desk(45, true);
        desk.providers.ready = false;
        desk.assistant.show();
        desk.assistant.prepare();
        QCOMPARE(desk.assistant.state(), QString("ready"));
        desk.talk();
        desk.assistant.hide();
        QCOMPARE(desk.history.recent().size(), 0);
    }

    void theQuestionKeepsTheKeyboardWhenNothingWasHeard() {
        Desk desk(45, true);
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.press(true);
        QTRY_COMPARE(desk.assistant.state(), QString("listening"));
        desk.assistant.press(false);
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.wantsKeyboard());
    }

    // With the shortcut or with "omargo talk".
    void talkingStopsTheTyping_data() {
        QTest::addColumn<bool>("held");
        QTest::newRow("the shortcut") << true;
        QTest::newRow("omargo talk") << false;
    }
    void talkingStopsTheTyping() {
        QFETCH(bool, held);
        Desk desk(45, true);
        ASKED(desk, "write it");
        desk.eyes.holder = Desk::field("Body");
        desk.ai.act("[{\"do\":\"type\",\"text\":\"" + QByteArray(1500, 'a') + "\"}]");
        QTRY_VERIFY(desk.hands.busy());
        held ? desk.assistant.press(true) : desk.assistant.startListening();
        QTRY_VERIFY(desk.log.contains("typing stopped"));
        QTRY_COMPARE(desk.assistant.state(), QString("listening"));
    }

    void aFolderIsLearnedHoweverItIsWritten() {
        Desk desk;
        for (const QByteArray place : {"file:///tmp/", "/tmp"}) {
            desk.assistant.ask("open my scratch folder");
            QTRY_COMPARE(desk.ai.sent.size(), desk.ai.answers.size() + 1);
            desk.ai.act("[{\"do\":\"open\",\"text\":\"" + place + "\"}]");
            QTRY_COMPARE(desk.apps.launched.size(), desk.ai.sent.size());
            desk.desktop.tell("activewindowv2>>9");
            QTRY_COMPARE(desk.ai.answers.size(), desk.ai.sent.size());
            emit desk.ai.turnFinished("There.");
        }
        desk.assistant.ask("open my scratch folder");
        QTRY_COMPARE(desk.apps.launched, QStringList({"file:///tmp/", "/tmp", "/tmp"}));
        QCOMPARE(desk.ai.sent.size(), 2);
    }

    void whatWasSeenAfterTakingOverWaits_data() {
        QTest::addColumn<bool>("soon");
        QTest::newRow("until it is there") << false;
        QTest::newRow("going on before it is there") << true;
    }
    void whatWasSeenAfterTakingOverWaits() {
        QFETCH(bool, soon);
        Desk desk;
        ASKED(desk, "help me with this");
        desk.eyes.takes = 400;
        desk.ai.act(R"([{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.eyes.looks, 2);
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        if (!soon) {
            QTest::qWait(600);
            QVERIFY(desk.ai.answers.isEmpty());
        }
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        // One that was taken since, with what was done and why it looks different.
        QCOMPARE(desk.eyes.looks, 3);
        QCOMPARE(desk.ai.answers[0].pictures, 1);
        QCOMPARE(desk.ai.answers[0].text.count("took over"), 1);
        QVERIFY(desk.ai.answers[0].text.contains("Down"));
        desk.ai.act(R"([{"do":"key","keys":"Up"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok && !desk.ai.answers[1].text.contains("took over"));
    }

    void aPrivateWindowStaysAsItIs_data() {
        QTest::addColumn<QString>("says");
        for (const char *says : {"full screen", "close the window", "scroll down"})
            QTest::newRow(says) << says;
    }
    void aPrivateWindowStaysAsItIs() {
        QFETCH(QString, says);
        Desk desk;
        desk.settings.setPrivateApps({"browser"});
        desk.assistant.ask(says);
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QVERIFY(desk.assistant.problem().value("message").toString().contains("stays out"));
        for (const QByteArray &line : desk.desktop.received())
            QVERIFY2(!line.contains("fullscreen") && !line.contains("window.close"), line.constData());
    }

    // — Listening all the time —

    void listensUntilToldNotTo() {
        Desk desk;
        QSignalSpy keyboard(&desk.assistant, &Assistant::wantsKeyboardChanged);
        desk.listens();
        QVERIFY(desk.assistant.listening() && desk.microphone.isOpen);
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QVERIFY(!desk.assistant.shown());
        // Somebody starts to talk, so everything is made ready.
        desk.microphone.play(FakeMicrophone::voice(0.3));
        QCOMPARE(desk.ai.warm, 1);
        desk.says("What is this page about?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.assistant.request(), QString("What is this page about?"));
        QVERIFY(!desk.assistant.shown());
        QVERIFY(desk.ai.sent[0].startsWith("What is this page about?"));
        QVERIFY(desk.ai.sent[0].contains("a word may be wrong") && desk.ai.sent[0].contains("[not for me]"));
        QCOMPARE(desk.ai.sounds, QList<qsizetype>{0});
        // Something to read is worth the panel.
        emit desk.ai.textDelta("It is about birds.");
        QVERIFY(desk.assistant.shown());
        emit desk.ai.turnFinished("It is about birds.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown());

        desk.says("And who wrote it?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("Somebody.");
        // The user was typing somewhere all this time.
        QCOMPARE(keyboard.size(), 0);
        desk.says("Stop listening.");
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        QCOMPARE(desk.ai.sent.size(), 2);
    }

    void withNothingElseToShowItThePanelDoes() {
        Desk desk;
        desk.listens();
        desk.assistant.setIndicated(false);
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QVERIFY(desk.assistant.shown());
        desk.assistant.setIndicated(true);
        QVERIFY(!desk.assistant.shown());
        desk.assistant.listen(false);
        QCOMPARE(desk.assistant.state(), QString("hidden"));
        desk.assistant.setIndicated(false);
        QVERIFY(!desk.assistant.shown());
        // And one who types has the panel for it, whatever else there is.
        desk.assistant.setIndicated(true);
        desk.assistant.listen(true);
        desk.assistant.show();
        QCOMPARE(desk.assistant.state(), QString("ready"));
        QVERIFY(desk.assistant.shown() && desk.assistant.listening());
        desk.assistant.hide();
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QVERIFY(desk.assistant.listening() && desk.microphone.isOpen);
    }

    void aSingleWordIsForOmargo_data() {
        QTest::addColumn<QByteArray>("word");
        QTest::addColumn<QString>("when");
        QTest::addColumn<QString>("state");
        QTest::newRow("stop") << QByteArray("Stop!") << "busy" << "hearing";
        QTest::newRow("in Dutch") << QByteArray("Stop maar.") << "busy" << "hearing";
        QTest::newRow("wait") << QByteArray("Wacht even.") << "busy" << "paused";
        QTest::newRow("thanks, while it works") << QByteArray("Okay.") << "busy" << "acting";
        QTest::newRow("go on") << QByteArray("Ga door.") << "paused" << "thinking";
        QTest::newRow("go on, nicely") << QByteArray("Ga maar door alsjeblieft.") << "paused" << "thinking";
        QTest::newRow("no") << QByteArray("Nee.") << "paused" << "hearing";
        QTest::newRow("never mind") << QByteArray("Never mind.") << "paused" << "hearing";
        QTest::newRow("thanks") << QByteArray("Dank je wel!") << "idle" << "hearing";
        QTest::newRow("yes, to somebody") << QByteArray("Ja.") << "idle" << "hearing";
    }
    void aSingleWordIsForOmargo() {
        QFETCH(QByteArray, word);
        QFETCH(QString, when);
        QFETCH(QString, state);
        Desk desk;
        desk.listens();
        if (when != "idle") {
            desk.says("do two things here");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(R"([{"do":"wait","amount":4000}])");
            QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        }
        if (when == "paused") {
            desk.user("mouse");
            QTRY_COMPARE(desk.assistant.state(), QString("paused"));
            QVERIFY(desk.assistant.shown());
        }
        const qsizetype sent = desk.ai.sent.size();
        desk.says(word);
        QCOMPARE(desk.assistant.state(), state);
        QVERIFY(desk.assistant.listening());
        QCOMPARE(desk.ai.sent.size(), sent);
        QVERIFY(desk.ai.steered.isEmpty());
    }

    void aWordAnswersTheQuestionOfTheAi() {
        Desk desk;
        desk.listens();
        desk.says("open that document");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("There are two. Do you mean the newest?");
        desk.says("Ja.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].startsWith("Ja."));
        // And "go on" is about what was stopped.
        desk.assistant.stop();
        desk.says("Ga door.");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
    }

    void moreIsSaidWhileItWorks() {
        Desk desk;
        desk.listens();
        desk.says("make a list of these");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.says("and sort them by name");
        QCOMPARE(desk.ai.steered.size(), 1);
        QVERIFY(desk.ai.steered[0].startsWith("and sort them by name"));
        QVERIFY(desk.ai.steered[0].contains("as if it wasn't said") && !desk.ai.steered[0].contains("[not for me]"));
        QCOMPARE(desk.assistant.state(), QString("acting"));
    }

    void whatIsForSomebodyElseLeavesNothing() {
        Desk desk;
        desk.listens();
        desk.assistant.show();
        ASKED(desk, "where is the button?");
        desk.eyes.elements = {Desk::button("Send")};
        desk.ai.call("mark", {{"marks", QJsonArray{QJsonObject{{"shape", "box"}, {"x", 10}, {"y", 10}, {"width", 50}, {"height", 20}, {"label", "Here"}}}}});
        QTRY_COMPARE(desk.assistant.marks().size(), 1);
        emit desk.ai.turnFinished("Up there.");
        desk.assistant.hide();
        desk.assistant.show();
        emit desk.ai.turnFinished("");
        desk.assistant.hide();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("A page.");
        QVERIFY(desk.assistant.shown());
        const qsizetype known = desk.history.recent().size();

        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        for (const char *piece : {"[not", " for", " me", "]"}) {
            emit desk.ai.textDelta(piece);
            QCOMPARE(desk.assistant.answer(), QString("A page."));
        }
        emit desk.ai.turnFinished("[not for me]");
        // The answer from before is there again, with its request.
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("A page."));
        QCOMPARE(desk.assistant.request(), QString("what is this?"));
        QCOMPARE(desk.history.recent().size(), known);
        QVERIFY(!desk.assistant.busy() && desk.assistant.listening());

        // One that begins like it is an answer after all.
        desk.says("what does it say there?");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        emit desk.ai.textDelta("[not");
        emit desk.ai.textDelta(" found]");
        QCOMPARE(desk.assistant.answer(), QString("[not found]"));
        emit desk.ai.turnFinished("[not found]");
        QCOMPARE(desk.assistant.answer(), QString("[not found]"));
        QCOMPARE(desk.history.recent().size(), known + 2);
    }

    // A conversation is going on that is none of anybody's business.
    void stopsListeningToAConversation() {
        Desk desk;
        desk.listens();
        for (int i = 1; i <= 8; ++i) {
            QVERIFY(desk.assistant.listening());
            desk.says("and then I told her that");
            QTRY_COMPARE(desk.ai.sent.size(), i);
            emit desk.ai.turnFinished("[not for me]");
        }
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.answer().contains("stopped listening"));
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.history.recent().size(), 0);
    }

    void aQuestionCanBeAnsweredAloud_data() {
        QTest::addColumn<QByteArray>("word");
        QTest::addColumn<bool>("playing");
        QTest::addColumn<QString>("comes");
        QTest::newRow("yes") << QByteArray("Yes.") << false << "yes";
        QTest::newRow("yes, in Dutch") << QByteArray("Ja, doe maar.") << false << "yes";
        QTest::newRow("go on") << QByteArray("Ga door.") << false << "yes";
        QTest::newRow("no") << QByteArray("Nee!") << false << "no";
        QTest::newRow("something else") << QByteArray("No, close the other one instead") << false << "more";
        QTest::newRow("something else, by name") << QByteArray("Omargo, close the other one") << false << "more";
        QTest::newRow("no, while something plays") << QByteArray("No.") << true << "no";
        // The rest of them one after the other, since it stays open.
        QTest::newRow("anything else") << QByteArray() << false << "";
    }
    void aQuestionCanBeAnsweredAloud() {
        QFETCH(QByteArray, word);
        QFETCH(bool, playing);
        QFETCH(QString, comes);
        Desk desk;
        desk.listens();
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.shown());
        const QString note = desk.assistant.confirmation().value("note").toString();
        QVERIFY(note.contains("Say yes or no"));
        // One that was on its way before the question was there is no answer.
        desk.says("Yes.");
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(3700);
        if (word.isEmpty()) {
            for (const char *other : {"The window", "Shall we have lunch in a minute", "Yes I told her", "Okay."}) {
                desk.says(other);
                QCOMPARE(desk.assistant.state(), QString("confirming"));
                QCOMPARE(desk.assistant.confirmation().value("note").toString(), note);
            }
            // A video could say it as well.
            desk.microphone.others = true;
            desk.says("Yes.");
            QTest::qWait(100);
            QCOMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(desk.assistant.confirmation().value("note").toString() != note);
            QVERIFY(desk.ai.steered.isEmpty() && desk.ai.answers.isEmpty());
            return;
        }
        desk.microphone.others = playing;
        desk.says(word);
        const auto closed = [&] {
            for (const QByteArray &line : desk.desktop.received())
                if (line.contains("window.close"))
                    return true;
            return false;
        };
        if (comes == "yes") {
            QTRY_VERIFY(closed());
            return;
        }
        QTest::qWait(100);
        QVERIFY(!closed());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("said no"));
        QCOMPARE(desk.ai.steered.size(), comes == "more" ? 1 : 0);
    }

    void theAiHearsItItself() {
        Desk desk;
        desk.providers.takesSound = true;
        desk.listens();
        desk.says("Maak een en pee vee sheet");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.ai.sounds, QList<qsizetype>{1});
        // Not what this PC made of it: that would only lead it astray.
        QVERIFY(!desk.ai.sent[0].contains("pee vee") && desk.ai.sent[0].contains("in the sound"));
        QCOMPARE(desk.assistant.request(), QString("Maak een en pee vee sheet"));
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.says("with three years in it");
        QCOMPARE(desk.ai.heard.size(), 1);
        QVERIFY(desk.ai.heard[0].startsWith("RIFF"));
        desk.assistant.stop();

        // Unless the user wants what they say to stay here.
        desk.settings.setHearing("here");
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QCOMPARE(desk.ai.sounds.last(), 0);
        QVERIFY(desk.ai.sent[1].startsWith("what is this?"));
        desk.assistant.stop();

        // What needs no AI doesn't go to one.
        desk.settings.setHearing("ai");
        desk.says("Volume up.");
        QTRY_VERIFY(desk.log.contains("key XF86AudioRaiseVolume"));
        QCOMPARE(desk.ai.sent.size(), 2);
        // Without Voxtype there is still the sound.
        QFile::remove(desk.directory.path() + "/transcribe");
        desk.assistant.listen(false);
        desk.assistant.listen(true);
        QVERIFY(desk.assistant.listening());
        desk.microphone.say();
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QCOMPARE(desk.ai.sounds.last(), 1);
        QCOMPARE(desk.assistant.request(), QString("What you just said"));
    }

    void answersAloud() {
        Desk desk;
        desk.speaks("1");
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.textDelta("A **page** about");
        QVERIFY(!desk.assistant.shown());
        emit desk.ai.turnFinished("A **page** about birds.");
        QTRY_COMPARE(desk.spoken(), QString("A page about birds."));
        QVERIFY(desk.speaker.speaking());
        // Heard, so it needn't be read; but it is there for who opens the panel.
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QVERIFY(!desk.assistant.shown());
        // Its own voice isn't an order.
        desk.says("page about birds");
        QTest::qWait(50);
        QCOMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.speaker.speaking());
        // Somebody else's is, and gets the word.
        desk.says("and who wrote it?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!desk.speaker.speaking());
        const QString answer = "Three people:\n\n| Name | Year |\n|---|---|\n| A | 1 |";
        emit desk.ai.turnFinished(answer);
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown());
        desk.assistant.show();
        QCOMPARE(desk.assistant.answer(), answer);

        // Escape is enough to have it quiet.
        QCOMPARE(desk.takeover.watching(), Takeover::Clicks);
        desk.user("escape");
        QTRY_VERIFY(!desk.speaker.speaking());

        // Who types reads.
        const QString before = desk.spoken();
        desk.assistant.ask("what is this again?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        emit desk.ai.turnFinished("Still that page.");
        QVERIFY(!desk.speaker.speaking());
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown());
        // And it can be turned off.
        desk.settings.setSpeaks(false);
        desk.assistant.hide();
        desk.says("what is this again?");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        emit desk.ai.turnFinished("Still that page.");
        QVERIFY(!desk.speaker.speaking() && desk.assistant.shown());
        QCOMPARE(desk.spoken(), before);
    }

    void aTapStartsAndStopsListening() {
        Desk desk(45, true);
        desk.settings.setTalking("always");
        desk.assistant.setIndicated(true);
        desk.assistant.press(true);
        desk.assistant.press(false);
        QVERIFY(desk.assistant.listening() && !desk.assistant.wantsKeyboard() && !desk.assistant.shown());
        // Held down by accident, that means nothing.
        desk.assistant.press(true);
        QTest::qWait(350);
        desk.assistant.press(false);
        QVERIFY(desk.assistant.listening());
        desk.assistant.press(true);
        desk.assistant.press(false);
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        QCOMPARE(desk.assistant.state(), QString("hidden"));

        // For one thing, it can still be held down.
        desk.assistant.press(true);
        QTRY_COMPARE(desk.assistant.state(), QString("listening"));
        desk.microphone.say();
        desk.assistant.press(false);
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        QVERIFY(!desk.ai.sent[0].contains("[not for me]"));

        // Without anything to listen with, a tap is for typing.
        desk.assistant.stop();
        desk.assistant.hide();
        QFile::remove(desk.directory.path() + "/transcribe");
        desk.assistant.press(true);
        desk.assistant.press(false);
        QVERIFY(desk.assistant.wantsKeyboard() && !desk.assistant.listening());
    }

    void oneThingSaidOnPurposeEndsNothing() {
        Desk desk(45, true);
        desk.listens();
        emit desk.microphone.shared(true);
        QCOMPARE(desk.voice.obstacle(), QString("taken"));
        desk.hears("write that down");
        desk.assistant.press(true);
        QTRY_COMPARE(desk.assistant.state(), QString("listening"));
        desk.microphone.say();
        desk.assistant.press(false);
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.assistant.listening() && desk.microphone.isOpen);
        desk.assistant.stop();
        // Nor does saying nothing, or thinking better of it.
        desk.assistant.startListening();
        desk.assistant.finishListening();
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        desk.assistant.startListening();
        desk.assistant.hide();
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        desk.says("and what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
    }

    void nobodyIsHeardAtALockedScreen() {
        Desk desk;
        desk.listens();
        desk.desktop.answers["j/locked"] = R"({"locked":true})";
        desk.says("what is this?");
        desk.says("volume up");
        QTest::qWait(50);
        QVERIFY(desk.ai.sent.isEmpty() && desk.log.isEmpty());
        QCOMPARE(desk.assistant.state(), QString("hearing"));
    }

    // — What was said to somebody else —

    void talkInTheRoomGivesNothingBack() {
        Desk desk;
        desk.listens();
        desk.says("do two things here");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":4000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        // The user has the mouse and talks to whoever just came in.
        desk.says("yes come in and sit down");
        desk.says("shall we have lunch in a minute");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        // Nor is it a video that says when.
        desk.microphone.others = true;
        desk.says("Go on.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(desk.ai.steered.isEmpty());
        // Called by its name it is meant, and so it is with the shortcut held.
        desk.says("Omargo, make them blue as well");
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.ai.steered.size(), 1);
    }

    void talkInTheRoomLeavesTheKeyboardAlone() {
        Desk desk;
        desk.listens();
        desk.assistant.show();
        QVERIFY(desk.assistant.wantsKeyboard());
        desk.assistant.setProperty("draft", true);
        desk.says("did you feed the cat yet?");
        QTest::qWait(50);
        QVERIFY(desk.ai.sent.isEmpty() && desk.assistant.wantsKeyboard());
        QCOMPARE(desk.assistant.state(), QString("ready"));

        // And while it works, what is added is no order to go on at once.
        desk.assistant.setProperty("draft", false);
        desk.assistant.hide();
        desk.says("make a list of these");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        const qsizetype known = desk.history.recent().size();
        desk.says("did you feed the cat yet?");
        QCOMPARE(desk.ai.steered.size(), 1);
        QCOMPARE(desk.assistant.request(), QString("make a list of these"));
        QCOMPARE(desk.history.recent().size(), known);
        desk.says("Omargo, sort them by name");
        QCOMPARE(desk.ai.steered.size(), 2);
        QCOMPARE(desk.assistant.request(), QString("Omargo, sort them by name"));
        // Two answers in one, of which one is for nobody.
        emit desk.ai.turnFinished("[not for me]\n\nSorted them.");
        QCOMPARE(desk.assistant.answer(), QString("Sorted them."));
    }

    void aFilmPressesNoKeys() {
        Desk desk;
        desk.listens();
        // A word from a film, and a key in the window the user works in.
        desk.says("Undo.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.log.isEmpty());
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        desk.microphone.others = true;
        desk.says("Volume up.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.log.isEmpty());
        emit desk.ai.turnFinished("[not for me]");
        // Nobody else is there, or it is called by its name.
        desk.microphone.others = false;
        desk.microphone.play(FakeMicrophone::hiss(1));
        desk.says("Volume up.");
        QTRY_VERIFY(desk.log.contains("key XF86AudioRaiseVolume"));
        QTRY_VERIFY(!desk.assistant.busy());
        // They were at it just now.
        desk.says("Undo.");
        QTRY_VERIFY(desk.log.contains("key ctrl+z"));
        QTRY_VERIFY(!desk.assistant.busy());
        desk.says("Omargo, undo.");
        QCOMPARE(desk.ai.sent.size(), 2);
    }

    void aStrayAfterAnAnswerLeavesIt() {
        Desk desk;
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page. Do you want to know more?");
        QVERIFY(desk.assistant.shown());
        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        // The answer there is keeps its own question for as long as it is there.
        QCOMPARE(desk.assistant.request(), QString("what is this?"));
        // Thinking aloud first looks like an answer.
        emit desk.ai.textDelta("They ask about a cat. ");
        QCOMPARE(desk.assistant.request(), QString("did you feed the cat yet?"));
        const qsizetype known = desk.history.recent().size();
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.answer(), QString("A page. Do you want to know more?"));
        QCOMPARE(desk.assistant.request(), QString("what is this?"));
        QCOMPARE(desk.history.recent().size(), known);
        QCOMPARE(known, 2);
        // It asked something, and still did.
        desk.says("Yes.");
        QTRY_COMPARE(desk.ai.sent.size(), 3);

        // The panel was opened in the meantime, and stays open.
        emit desk.ai.turnFinished("It is about birds.");
        desk.assistant.hide();
        desk.says("and the dog?");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        desk.assistant.show();
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.state(), QString("ready"));
        QVERIFY(desk.assistant.shown());
    }

    void aStrayDuringAnAnswerLeavesItToBeRead() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page about birds.");
        QVERIFY(desk.speaker.speaking() && !desk.assistant.shown());
        // A nod doesn't stop it.
        desk.says("Okay.");
        QVERIFY(desk.speaker.speaking());
        // What may be more does, and when it wasn't, the rest can be read.
        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!desk.speaker.speaking());
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.answer(), QString("A page about birds."));
        QVERIFY(desk.assistant.shown());
        // Said with the shortcut held down it isn't the echo of the answer.
        desk.assistant.hide();
        desk.speaker.say("A page about birds.");
        desk.hears("page about birds");
        desk.assistant.startListening();
        desk.microphone.say();
        desk.assistant.finishListening();
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(desk.ai.sent[2].startsWith("page about birds"));
    }

    void whatWasLearnedIsOnlyForgottenForTheUser() {
        Desk desk;
        desk.install("Signal");
        desk.listens();
        desk.assistant.ask("open the messenger");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"open","text":"Signal"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("Opened.");
        QCOMPARE(desk.learned.find("messenger").isEmpty(), false);
        desk.says("no I will be home at six");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("[not for me]");
        QVERIFY(!desk.learned.find("messenger").isEmpty());
    }

    void whyItStoppedListeningIsSaidInTheEnd() {
        Desk desk;
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.voice.failed("The microphone is gone.");
        QVERIFY(!desk.assistant.listening() && desk.assistant.busy());
        emit desk.ai.turnFinished("A page.");
        QVERIFY(desk.assistant.answer().startsWith("A page."));
        QVERIFY(desk.assistant.answer().contains("The microphone is gone."));
    }

    void onlyWhileHeldMeansOnlyWhileHeld() {
        Desk desk(45, true);
        desk.listens();
        QVERIFY(desk.microphone.isOpen);
        desk.settings.setTalking("held");
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        // However it was turned on, a tap turns it off.
        desk.assistant.listen(true);
        desk.assistant.press(true);
        desk.assistant.press(false);
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);

        // Held down for one that won't open, letting go is no tap.
        desk.settings.setTalking("always");
        desk.microphone.broken = true;
        desk.assistant.press(true);
        QTest::qWait(500);
        desk.microphone.broken = false;
        desk.assistant.press(false);
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
    }

    void aNewConversationHasItsInstructions() {
        Desk desk;
        ASKED(desk, "look something up");
        emit desk.ai.turnFinished("Found it.");
        const int times = desk.ai.setUps;
        desk.assistant.startOver();
        ASKED(desk, "and something else");
        QCOMPARE(desk.ai.setUps, times + 1);
    }

    void theMicrophoneClosesAtALockedScreen() {
        Desk desk;
        desk.listens();
        desk.desktop.answers["j/locked"] = R"({"locked":true})";
        desk.says("what is this?");
        QTRY_VERIFY(!desk.microphone.isOpen);
        QVERIFY(desk.assistant.listening());
        desk.desktop.answers["j/locked"] = R"({"locked":false})";
        QTRY_VERIFY_WITH_TIMEOUT(desk.microphone.isOpen, 5000);
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
    }

    void alwaysAcceptingCookiesIsForTheUserToSay() {
        Desk desk;
        ASKED(desk, "look something up");
        // It may have that from a page.
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", true}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Always accept cookies?"));
        QCOMPARE(desk.settings.cookies(), QString());
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("said no"));
        QCOMPARE(desk.settings.cookies(), QString());
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", true}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok);
        QCOMPARE(desk.settings.cookies(), QString("accept"));

        // In so many words, once is enough.
        Desk other;
        ASKED(other, "altijd accepteren");
        other.ai.call("cookies", {{"choice", "accept"}, {"always", true}});
        QTRY_COMPARE(other.ai.answers.size(), 1);
        QCOMPARE(other.settings.cookies(), QString("accept"));
    }

    void saysWhyItCantListen() {
        Desk desk;
        desk.assistant.listen(true);
        QVERIFY(!desk.assistant.listening());
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QVERIFY(desk.assistant.problem().value("message").toString().contains("voxtype"));

        desk.hears("");
        desk.assistant.listen(true);
        QVERIFY(desk.assistant.listening());
        emit desk.voice.failed("The microphone is gone.");
        QVERIFY(!desk.assistant.listening());
        QCOMPARE(desk.assistant.problem().value("message").toString(), QString("The microphone is gone."));
    }
};

QTEST_GUILESS_MAIN(AssistantTests)
#include "assistant_tests.moc"
