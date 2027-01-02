// The whole of a task, from the request to the last click, with a scripted AI
// and a pretend desktop. The Gate is the real one.

#include <QtTest>

#include "desk.h"
#include "tools.h"

// A page that takes what is typed in it, as far as there is a keyboard in it.
struct Form {
    explicit Form(Desk *desk) : desk(desk) {
        desk->settings.setProvider("codex");
        desk->settings.setConsented("codex", true);
        const auto add = [&](QList<Element> *to, const Element &element, int id) {
            Element one = element;
            one.id = id;
            one.path = "/" + one.name;
            one.focused = false;
            one.box.moveTop(560 + id * 45);
            to->append(one);
            now[one.name] = one;
        };
        add(&desk->eyes.elements, Desk::field("Name"), 1);
        Element size = Desk::button("Size", "dropdown");
        size.value = "Small";
        size.choices = {"Small", "Medium", "Send", "Large"};
        add(&desk->eyes.elements, size, 2);
        add(&desk->eyes.elements, Desk::button("News", "checkbox"), 3);
        add(&desk->eyes.beyond, Desk::field("Remarks"), 4);
        desk->eyes.enters = [this](const Element &element) {
            if (refuses.contains(element.name))
                return Element();
            take();
            at = element.name;
            taken = this->desk->log.size();
            Element there = now[at];
            there.focused = true;
            return there;
        };
        desk->eyes.brings = [this](const Element &element) { return now[element.name]; };
        desk->eyes.holdsNow = [this](const Element &element) {
            take();
            Element there = now[element.name];
            there.focused = element.name == at;
            return there;
        };
    }
    // What was typed since a field got the keyboard goes into that.
    void take() {
        for (; taken < desk->log.size(); ++taken) {
            const QString line = desk->log[taken];
            if (line.startsWith("typed ") && !at.isEmpty())
                now[at].value = line.mid(6);
            if (line == "left down")
                now["News"].checked = true;
        }
    }
    Desk *desk;
    QHash<QString, Element> now;
    QStringList refuses;
    QString at;
    qsizetype taken = 0;
};

// Another window in front, such as what an app asks something in.
constexpr const char *dialog = R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[1000,510],"size":[900,900],
        "workspace":{"name":"1"},"monitor":0,"class":"office","title":"Question","floating":true,"fullscreen":0,"focusHistoryID":3,"visible":true})";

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

    void noAnswerIsNoRefusal() {
        Desk desk(1);
        desk.listens();
        desk.eyes.elements = {Desk::button("Delete")};
        desk.says("tidy up over there");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 3000);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok);
        const QString told = desk.ai.answers[0].text;
        QVERIFY2(told.contains("nobody answered in time. This is not a refusal.") && told.contains("ask whether to do it") && !told.contains("said no"), qPrintable(told));
        QCOMPARE(desk.history.recent().first().toMap().value("kind").toString(), QString("unanswered"));

        // A yes that comes a moment too late isn't lost.
        desk.says("Ja.");
        QCOMPARE(desk.ai.steered.size(), 1);
        QVERIFY(desk.ai.steered[0].startsWith("Ja.") && !desk.pressed());

        emit desk.ai.turnFinished("It waits.");
        QCOMPARE(desk.assistant.answer(), QString("I got no yes, so I left it.\n\nIt waits."));
        // It stays until they do something, and a yes is then about this. The step
        // itself is asked again.
        QTest::qWait(5500);
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.state(), QString("done"));
        desk.says("Ja.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].startsWith("Ja."));
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed() && !desk.assistant.answer().contains("Nobody answered"));
        // And a no is still that.
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].text.contains("the user said no."));
    }

    void cookiesNobodyAnsweredAboutAreNoRefusal() {
        Desk desk(1);
        ASKED(desk, "look something up");
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", true}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 3000);
        QVERIFY(desk.ai.answers[0].text.contains("This is not a refusal") && !desk.ai.answers[0].text.contains("said no"));
        QCOMPARE(desk.settings.cookies(), QString());
    }

    // Without the AI there is nobody else who remembers what was asked.
    void whatNobodyAnsweredIsAskedAgain() {
        Desk desk(1);
        const auto closed = [&] {
            const QList<QByteArray> lines = desk.desktop.received();
            return std::any_of(lines.begin(), lines.end(), [](const QByteArray &line) { return line.contains("window.close"); });
        };
        desk.terminal();
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.state(), QString("done"), 3000);
        QCOMPARE(desk.assistant.answer(), QString("I got no yes, so I left it."));
        QTest::qWait(2000);
        QVERIFY(desk.assistant.shown() && !closed());
        desk.assistant.ask("ja, sluit maar");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!closed());
        desk.assistant.confirm(true);
        QTRY_VERIFY(closed());
        QVERIFY(desk.ai.sent.isEmpty());
    }

    // What came up in the meantime is told below it, and a yes is still about it.
    void newsLeavesWhatNobodyAnswered() {
        Desk desk(1);
        desk.eyes.shows = [] { return exporting("Exporting"); };
        QJsonObject errand = anExport();
        errand["say"] = "The export is done.";
        lookOut(desk, errand);
        desk.listens();
        desk.assistant.ask("tidy up over there");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 2, 3000);
        emit desk.ai.turnFinished("That window can still be closed");
        // Something for somebody else doesn't take it away either.
        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        emit desk.ai.turnFinished("[not for me]");
        QVERIFY(desk.assistant.shown() && desk.assistant.answer().startsWith("I got no yes, so I left it."));
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
        QVERIFY(desk.assistant.answer().startsWith("I got no yes, so I left it."));
        desk.says("Ja.");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        // The next answer is about something else again.
        emit desk.ai.turnFinished("Closed.");
        QCOMPARE(desk.assistant.answer(), QString("Closed."));
    }

    void timeStandsStillWhileItIsAnswered() {
        Desk desk(2);
        desk.listens();
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.hears("yes");
        desk.assistant.press(true);
        QTRY_COMPARE(desk.assistant.state(), QString("listening"));
        QTest::qWait(3700);
        QVERIFY(desk.ai.answers.isEmpty());
        desk.microphone.say();
        desk.assistant.press(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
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

    // What nobody can tell isn't guessed, and nothing is done a second time by itself: the
    // task waits, says why, and has the AI look first when the user says to go on.
    void aTaskWaitsWhenHyprlandLetsItDown_data() {
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("says");
        QTest::newRow("whether it is locked") << "lock" << "Your desktop doesn't answer right now.";
        QTest::newRow("where the pointer is") << "pointer" << "Your desktop doesn't answer right now.";
        QTest::newRow("Escape isn't listened to") << "binds" << "Omargo can't tell when you press Escape or use the mouse, so it touches nothing.";
        QTest::newRow("nothing of what happens is told") << "events" << "Omargo can't tell when you press Escape or use the mouse, so it touches nothing.";
        QTest::newRow("the connection breaks at the click") << "breaks" << "Omargo lost the mouse and keyboard halfway. See how far it got.";
    }
    void aTaskWaitsWhenHyprlandLetsItDown() {
        QFETCH(QString, how);
        QFETCH(QString, says);
        Desk desk;
        const auto letDown = [&](bool now) {
            const QMutexLocker locker(&desk.desktop.lock);
            if (how == "pointer")
                desk.desktop.silent = now;
            else if (how == "binds")
                desk.desktop.refused = "omargo_watch = {}", desk.desktop.refusals = now ? 1000 : 0;
            else if (how == "lock" && now)
                desk.desktop.answers["j/locked"] = "";
            else if (how == "lock")
                desk.desktop.answers.remove("j/locked");
        };
        if (how == "breaks")
            desk.input = [&] {
                auto input = std::make_unique<FakeInput>(&desk.desktop, &desk.log);
                input->breaksAt = "left down";
                return input;
            };
        desk.eyes.elements = {Desk::button("Next")};
        ASKED(desk, "go to the next page");
        letDown(true);
        if (how == "events") {
            QMetaObject::invokeMethod(&desk.desktop, [&] { qDeleteAll(std::exchange(desk.desktop.listeners, {})); }, Qt::BlockingQueuedConnection);
            QTRY_VERIFY(!desk.hyprland.isFollowing());
        }
        desk.ai.act(R"([{"do":"click","element":1},{"do":"key","keys":"Tab"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QCOMPARE(desk.assistant.waitsFor(), says);
        QCOMPARE(desk.history.recent(1).first().toMap().value("text").toString(), says);
        QTest::qWait(200);
        QCOMPARE(desk.log.count("left down"), how == "breaks" ? 1 : 0);
        QVERIFY(!desk.log.contains("key Tab") && desk.ai.answers.isEmpty());

        letDown(false);
        QTRY_VERIFY(desk.hyprland.isFollowing());
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const QString told = desk.ai.answers[0].text;
        QVERIFY2(told.contains(says) && told.contains("may have been done or not") && told.contains("Look at the screen as it is now") && !told.contains("took over"), qPrintable(told));
        QCOMPARE(desk.log.count("left down"), how == "breaks" ? 1 : 0);
        desk.ai.act(R"([{"do":"key","keys":"Tab"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok && desk.log.contains("key Tab"), qPrintable(desk.ai.answers[1].text));
        // Which is over by the time that the user does take over.
        desk.ai.act(R"([{"do":"wait","amount":3000}])", "3");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(desk.assistant.waitsFor().isEmpty());
    }

    // Without an AI there is nobody to look how far it got.
    void aCommandStopsWhenHyprlandLetsItDown() {
        Desk desk;
        {
            const QMutexLocker locker(&desk.desktop.lock);
            desk.desktop.refused = "omargo_watch = {}";
            desk.desktop.refusals = 1000;
        }
        desk.assistant.ask("scroll down");
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QVERIFY(desk.assistant.problem().value("message").toString().contains("can't tell when you press Escape"));
        QVERIFY2(!desk.log.join(' ').contains("scroll"), qPrintable(desk.log.join(", ")));
        QVERIFY(desk.ai.sent.isEmpty());
        // And nothing starts while nobody can tell whether the screen is locked.
        desk.desktop.answer("j/locked", "");
        desk.assistant.ask("what is this?");
        QTRY_VERIFY(desk.assistant.problem().value("message").toString().contains("can't tell whether the screen is locked"));
        QVERIFY(desk.ai.sent.isEmpty());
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

    // — One pointer —

    // The arrow is there, and it has been on the screen of the left monitor.
    static void shows(Desk &desk) {
        QTRY_VERIFY(desk.assistant.pointerVisible());
        desk.assistant.pointerDrawn(QRect(0, 500, 2000, 1000));
    }
    // Whether the ordinary pointer is away, going by what Hyprland was told last.
    static bool ordinaryIsAway(Desk &desk) {
        bool away = false;
        for (const QByteArray &line : desk.desktop.evaluated())
            if (line.contains("omargo_pointer"))
                away = line.contains("invisible = true");
        return away;
    }

    void theArrowIsThePointerFromTheFirstStepToTheLast() {
        Desk desk;
        desk.desktop.x = 300;
        desk.desktop.y = 900;
        desk.eyes.elements = {Desk::button("Search")};
        ASKED(desk, "look for birds here");
        // As long as nothing is done, the pointer is the user's.
        QVERIFY(!desk.assistant.pointerVisible());
        // It is hidden only once the arrow is on the screen, and never without it.
        bool none = false;
        const auto look = [&] { none = none || (!desk.assistant.pointerVisible() && ordinaryIsAway(desk)); };
        connect(&desk.assistant, &Assistant::pointerVisibleChanged, &desk.assistant, look);
        QPointF first;
        connect(&desk.assistant, &Assistant::pointerVisibleChanged, &desk.assistant, [&] { first = desk.assistant.pointer(); }, Qt::SingleShotConnection);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_VERIFY(desk.assistant.pointerVisible());
        QCOMPARE(first, QPointF(300, 900));
        QVERIFY(!ordinaryIsAway(desk));
        shows(desk);
        QVERIFY(ordinaryIsAway(desk));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.log.contains("stir"));
        QCOMPARE(desk.assistant.pointer().toPoint(), QRect(1100, 600, 80, 40).center());

        // Also while the AI thinks, however long that takes.
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QTest::qWait(900);
        QVERIFY(desk.assistant.pointerVisible() && !desk.assistant.pointerLeaving() && ordinaryIsAway(desk));
        desk.ai.act(R"([{"do":"key","keys":"Tab"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);

        // After the last one it can be seen for a moment where that was, then it
        // shrinks, and then it is the ordinary one.
        emit desk.ai.turnFinished("There you go.");
        QTest::qWait(250);
        QVERIFY(desk.assistant.pointerVisible() && !desk.assistant.pointerLeaving() && ordinaryIsAway(desk));
        QTRY_VERIFY(desk.assistant.pointerLeaving());
        QVERIFY(desk.assistant.pointerVisible() && ordinaryIsAway(desk));
        QTRY_VERIFY(!desk.assistant.pointerVisible());
        QVERIFY(!desk.assistant.pointerLeaving() && !ordinaryIsAway(desk) && !none);
    }

    void withOnlyKeysThereIsAnArrowToo() {
        Desk desk;
        desk.desktop.x = 300;
        desk.desktop.y = 900;
        ASKED(desk, "go to the next field");
        desk.ai.act(R"([{"do":"key","keys":"Tab"},{"do":"wait","amount":300}])");
        shows(desk);
        QVERIFY(ordinaryIsAway(desk));
        QCOMPARE(desk.assistant.pointer(), QPointF(300, 900));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.assistant.pointerVisible());
        // An answer without a single step has nothing to do with the pointer.
        emit desk.ai.turnFinished("Done.");
        QTRY_VERIFY(!desk.assistant.pointerVisible());
        desk.assistant.ask("and what is this?");
        emit desk.ai.turnFinished("A field.");
        QTest::qWait(50);
        QVERIFY(!desk.assistant.pointerVisible());
    }

    void thePointerIsGivenBackAtOnce_data() {
        QTest::addColumn<QByteArray>("how");
        for (const char *how : {"clicks", "moves", "asked", "paused", "stopped", "locked", "opened", "quits"})
            QTest::newRow(how) << QByteArray(how);
    }
    void thePointerIsGivenBackAtOnce() {
        QFETCH(QByteArray, how);
        Desk desk;
        desk.desktop.x = 300;
        desk.desktop.y = 900;
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(how == "asked" ? R"([{"do":"key","keys":"Tab"},{"do":"wait","amount":300},{"do":"click","element":1}])" : R"([{"do":"key","keys":"Tab"},{"do":"wait","amount":5000}])");
        shows(desk);
        // Halfway the second step, which takes a while.
        QTRY_COMPARE(desk.assistant.stepCount(), 2);
        QVERIFY(ordinaryIsAway(desk));
        QTRY_COMPARE(desk.log.count("stir"), 1);
        // With the arrow gone, the other is back already.
        bool backFirst = false;
        connect(&desk.assistant, &Assistant::pointerVisibleChanged, &desk.assistant, [&] { backFirst = !desk.assistant.pointerVisible() && !ordinaryIsAway(desk); });
        if (how == "clicks")
            desk.user("mouse");
        else if (how == "moves")
            desk.desktop.x = 700;
        else if (how == "paused")
            desk.user("key");
        else if (how == "stopped")
            desk.assistant.stop();
        else if (how == "locked")
            desk.desktop.answer("j/locked", R"({"locked":true})");
        else if (how == "opened")
            desk.assistant.show();
        else if (how == "quits")
            QMetaObject::invokeMethod(qApp, "aboutToQuit");
        QTRY_VERIFY_WITH_TIMEOUT(!desk.assistant.pointerVisible(), 1000);
        QVERIFY(backFirst);
        // And it stays that way.
        QTest::qWait(700);
        // Hyprland was made to look at it, which takes a key, and a locked screen gets none.
        QCOMPARE(desk.log.count("stir"), how == "locked" ? 1 : 2);
        QVERIFY(!desk.assistant.pointerVisible() && !ordinaryIsAway(desk));
        if (how == "asked")
            QCOMPARE(desk.assistant.state(), QString("confirming"));
    }

    void withoutAnArrowThePointerStays() {
        Desk desk;
        ASKED(desk, "go to the next field");
        // Where it can't be drawn, nobody says that it was.
        desk.ai.act(R"([{"do":"key","keys":"Tab"},{"do":"wait","amount":300}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.assistant.pointerVisible());
        // Nor is one on another monitor any use.
        desk.assistant.pointerDrawn(QRect(2000, 0, 500, 1000));
        QVERIFY(!ordinaryIsAway(desk));
        emit desk.ai.turnFinished("Done.");
        // Too late: it isn't there any more.
        QTRY_VERIFY(!desk.assistant.pointerVisible());
        desk.assistant.pointerDrawn(QRect(0, 500, 2000, 1000));
        QVERIFY(!ordinaryIsAway(desk));
    }

    void theArrowGoesWhereHyprlandTakesThePointer() {
        Desk desk;
        desk.desktop.x = 300;
        desk.desktop.y = 900;
        ASKED(desk, "go to the next field");
        desk.ai.act(R"([{"do":"key","keys":"Tab"},{"do":"wait","amount":1500}])");
        shows(desk);
        QTRY_VERIFY(desk.log.contains("key Tab"));
        // Another window comes in front, and the pointer goes to its middle.
        desk.desktop.tell("activewindowv2>>1");
        desk.desktop.x = 1500;
        QTRY_COMPARE(desk.assistant.pointer(), QPointF(1500, 900));
        QVERIFY(ordinaryIsAway(desk));
        QTest::qWait(150);
        // On the other monitor the arrow has yet to be drawn. Until then the
        // ordinary one is there.
        desk.desktop.tell("activewindowv2>>2");
        desk.desktop.x = 2100;
        QTRY_COMPARE(desk.assistant.pointer(), QPointF(2100, 900));
        QVERIFY(desk.assistant.pointerVisible() && !ordinaryIsAway(desk));
        desk.assistant.pointerDrawn(QRect(2000, 0, 500, 1000));
        QVERIFY(ordinaryIsAway(desk));
    }

    void hyprlandIsAskedWhereThePointerIsNowAndThen() {
        Desk desk;
        ASKED(desk, "go to the next field");
        desk.ai.act(R"([{"do":"key","keys":"Tab"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        shows(desk);
        const auto asked = [&] { return desk.desktop.received().count("j/cursorpos"); };
        qsizetype before = asked();
        QTest::qWait(1000);
        QVERIFY2(asked() - before >= 5 && asked() - before <= 11, qPrintable(QString::number(asked() - before)));
        emit desk.ai.turnFinished("Done.");
        QTRY_VERIFY(!desk.assistant.pointerVisible());
        before = asked();
        QTest::qWait(300);
        QCOMPARE(asked(), before);
    }

    void aCloseLookSeesWhatIsUnderTheArrow() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Search")};
        ASKED(desk, "look for birds here");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const QPoint at = QRect(1100, 600, 80, 40).center();
        // The arrow is where it clicked, and is left out of the pictures from there.
        const Eyes::Request request = desk.eyes.requests.last();
        QVERIFY(request.arrow.contains(at) && request.own.contains(request.arrow));
        QVERIFY(request.own.contains(QRect(at - QPoint(24, 24), QSize(48, 48))));
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(desk.eyes.covered, QList<QRect>{request.arrow});
        // The words of a dialog are read as well, and the arrow can be on one of those.
        desk.eyes.elements[0].box = QRect(1400, 900, 80, 40);
        desk.ai.act(R"([{"do":"wait","amount":10}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        desk.ai.act(R"([{"do":"click","element":1}])", "4");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QCOMPARE(desk.eyes.covered, QList<QRect>{request.arrow});
        // Far from there it is no part of what is looked at.
        desk.eyes.elements[0].box = QRect(1040, 520, 80, 40);
        desk.ai.act(R"([{"do":"wait","amount":10}])", "5");
        QTRY_COMPARE(desk.ai.answers.size(), 5);
        desk.ai.act(R"([{"do":"click","element":1}])", "6");
        QTRY_COMPARE(desk.ai.answers.size(), 6);
        QVERIFY(desk.eyes.covered.isEmpty());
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

    void aFormIsFilledInAndReadBack() {
        Desk desk;
        Form form(&desk);
        ASKED(desk, "sign me up");
        QVERIFY(desk.eyes.requests.last().further > 0);
        QVERIFY(desk.ai.sent[0].contains("Remarks"));
        desk.ai.act(R"([{"do":"fill","text":"1=Ada\n2=Medium\n3=on\n4=no nuts"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("4 fields, and read back: done"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(form.now["Name"].value, QString("Ada"));
        QCOMPARE(form.now["Size"].value, QString("Medium"));
        QCOMPARE(form.now["Remarks"].value, QString("no nuts"));
        QVERIFY(form.now["News"].checked);
        // Fields get the keyboard from the app; only the checkbox is clicked.
        QCOMPARE(desk.log.count("left down"), 1);
        // What went in isn't in the record.
        QFile log(desk.history.path());
        QVERIFY(log.open(QIODevice::ReadOnly));
        const QByteArray written = log.readAll();
        QVERIFY2(written.contains("Fill in") && !written.contains("nuts") && !written.contains("Ada"), written.constData());
    }

    void aFieldThatHoldsSomethingElseIsTold() {
        Desk desk;
        Form form(&desk);
        const auto holds = desk.eyes.holdsNow;
        desk.eyes.holdsNow = [&, holds](const Element &element) {
            Element now = holds(element);
            now.value = now.value.left(3);
            return now;
        };
        ASKED(desk, "sign me up");
        desk.ai.act(R"([{"do":"fill","text":"1=Ada Lovelace"},{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains("1 holds \"Ada\""), qPrintable(desk.ai.answers[0].text));
        // And what comes after it waits.
        QVERIFY(!desk.log.join(' ').contains("key Down"));
    }

    // Of a long text an app may show no more than the beginning. That is no reason to do
    // it again, but the AI thought that all of it was there.
    void aBeginningIsToldAsThat() {
        Desk desk;
        Form form(&desk);
        const auto holds = desk.eyes.holdsNow;
        desk.eyes.holdsNow = [&, holds](const Element &element) {
            Element now = holds(element);
            if (now.value.size() > 150)
                now.value = now.value.left(150) + QChar(0x2026);
            return now;
        };
        ASKED(desk, "sign me up");
        const QByteArray lines = "4=" + QByteArray(300, 'x');
        desk.ai.act("[{\"do\":\"fill\",\"text\":\"" + lines + "\\n1=Ada\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("2 fields, and read back: done, but only the beginning of 4 can be read back"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.ai.sent.size(), 1);
    }

    // A field that takes no more than so many letters.
    void aLostEndIsTold() {
        Desk desk;
        Form form(&desk);
        const auto holds = desk.eyes.holdsNow;
        desk.eyes.holdsNow = [&, holds](const Element &element) {
            Element now = holds(element);
            now.value = now.value.left(250);
            return now;
        };
        ASKED(desk, "sign me up");
        desk.ai.act("[{\"do\":\"fill\",\"text\":\"4=" + QByteArray(240, 'x') + " no nuts please\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains("4 ends with \"") && desk.ai.answers[0].text.contains("xx no nuts p\""), qPrintable(desk.ai.answers[0].text));
    }

    // Many programs only take a number once the keyboard leaves its field. What else there
    // was to fill in decided whether that was tried, as long as it came after the number.
    void aNumberIsTakenWhateverComesWithIt_data() {
        QTest::addColumn<QByteArray>("lines");
        QTest::addColumn<bool>("taken");
        QTest::newRow("alone") << QByteArray("1=7") << true;
        QTest::newRow("before a checkbox") << QByteArray("1=7\\n3=on") << true;
        QTest::newRow("after a checkbox") << QByteArray("3=on\\n1=7") << true;
        QTest::newRow("something else is wrong") << QByteArray("2=Small\\n1=0") << false;
    }
    void aNumberIsTakenWhateverComesWithIt() {
        QFETCH(QByteArray, lines);
        QFETCH(bool, taken);
        Desk desk;
        Form form(&desk);
        desk.eyes.elements[0].role = form.now["Name"].role = "number field";
        desk.eyes.elements[2].checked = form.now["News"].checked = true;
        const auto now = desk.eyes.holdsNow;
        desk.eyes.holdsNow = [&, now](const Element &element) {
            Element there = now(element);
            if (there.role == "number field")
                there.value = desk.log.join('\n').contains("Tab") ? "7" : "0";
            else if (there.role == "dropdown")
                there.value = "Large";
            return there;
        };
        ASKED(desk, "sign me up");
        desk.ai.act("[{\"do\":\"fill\",\"text\":\"" + lines + "\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok == taken, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.log.join('\n').contains("Tab"), taken);
    }

    // An app that has no way to be told gets a click, and is asked whether that
    // did it before anything goes in.
    void nothingGoesInAFieldWithoutTheKeyboard_data() {
        QTest::addColumn<bool>("gets");
        QTest::newRow("a click does it") << true;
        QTest::newRow("another one keeps it") << false;
    }
    void nothingGoesInAFieldWithoutTheKeyboard() {
        QFETCH(bool, gets);
        Desk desk;
        Form form(&desk);
        form.refuses = QStringList{"Name"};
        desk.eyes.holds = [&] {
            Element other = form.now["Remarks"];
            if (gets && desk.log.contains("left down")) {
                form.at = "Name";
                other = form.now["Name"];
            }
            other.focused = true;
            return other;
        };
        ASKED(desk, "sign me up");
        desk.ai.act(R"([{"do":"fill","text":"1=Ada"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.log.count("left down") == 1, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.log.join(' ').contains("typed Ada"), gets);
        QCOMPARE(desk.ai.answers[0].ok, gets);
        QCOMPARE(desk.ai.answers[0].text.contains("something else has the keyboard"), !gets);
    }

    // A page can give another field the keyboard in the middle of it.
    void aPageThatTakesTheKeyboardGetsNothing_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::newRow("a text") << QByteArray("1=4111 1111");
        QTest::newRow("nothing") << QByteArray("1=");
    }
    void aPageThatTakesTheKeyboardGetsNothing() {
        QFETCH(QByteArray, line);
        Desk desk;
        Form form(&desk);
        form.now["Name"].value = "Ada";
        desk.eyes.elements[0].value = "Ada";
        const auto now = desk.eyes.holdsNow;
        desk.eyes.holdsNow = [&, now](const Element &element) {
            Element there = now(element);
            there.focused = false;
            return there;
        };
        desk.eyes.holds = [&] {
            Element other = form.now["Remarks"];
            other.focused = true;
            return other;
        };
        ASKED(desk, "sign me up");
        desk.ai.act("[{\"do\":\"fill\",\"text\":\"" + line + "\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("something else has the keyboard"), qPrintable(desk.ai.answers[0].text));
        const QString did = desk.log.join('\n');
        QVERIFY2(!did.contains("typed") && !did.contains("elete"), qPrintable(did));
    }

    void aPageThatTakesTheKeyboardGetsNoChoice() {
        Desk desk;
        Form form(&desk);
        const auto now = desk.eyes.holdsNow;
        int asked = 0;
        desk.eyes.holdsNow = [&, now](const Element &element) {
            Element there = now(element);
            there.focused = false;
            ++asked;
            return there;
        };
        desk.eyes.holds = [&] {
            Element other = Desk::button("Pay now");
            other.path = "/pay";
            other.box.translate(0, 400);
            other.focused = true;
            return other;
        };
        ASKED(desk, "sign me up");
        desk.ai.act("[{\"do\":\"fill\",\"text\":\"2=Large\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(asked > 0);
        QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("something else has the keyboard"), qPrintable(desk.ai.answers[0].text));
        QVERIFY2(!desk.log.join('\n').contains("typed"), qPrintable(desk.log.join('\n')));
    }

    // What says to have the keyboard can be a part of the field, without a name.
    void aPartOfAFieldIsThatField_data() {
        QTest::addColumn<bool>("password");
        QTest::addColumn<QString>("name");
        QTest::newRow("a card") << false << "Card number";
        QTest::newRow("a password") << true << "Entry";
    }
    void aPartOfAFieldIsThatField() {
        QFETCH(bool, password);
        QFETCH(QString, name);
        Desk desk;
        Element field = Desk::field(name);
        field.password = password;
        desk.eyes.elements = {field};
        Element part = field;
        part.name.clear();
        part.password = false;
        part.path = "/part";
        part.box.adjust(4, 4, -4, -4);
        part.focused = true;
        desk.eyes.holds = [part] { return part; };
        ASKED(desk, "fill it in");
        desk.ai.act(R"([{"do":"type","element":1,"text":"4111 1111 1111 1111"}])");
        if (password)
            QTRY_COMPARE(desk.ai.answers.size(), 1);
        else
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY2(!desk.log.join('\n').contains("typed"), qPrintable(desk.log.join('\n')));
    }

    // Whichever field comes first, what the AI says of the risk is asked.
    void theRiskOfAFormIsAsked_data() {
        QTest::addColumn<QByteArray>("lines");
        QTest::newRow("a text") << QByteArray("1=Ada");
        QTest::newRow("a choice") << QByteArray("2=Large");
        QTest::newRow("a checkbox") << QByteArray("3=on");
        QTest::newRow("emptied") << QByteArray("1=");
    }
    void theRiskOfAFormIsAsked() {
        QFETCH(QByteArray, lines);
        Desk desk;
        Form form(&desk);
        form.now["Name"].value = "Bob";
        desk.eyes.elements[0].value = "Bob";
        ASKED(desk, "sign me up");
        desk.ai.act("[{\"do\":\"fill\",\"risk\":\"pay\",\"text\":\"" + lines + "\"}]");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY2(desk.log.isEmpty(), qPrintable(desk.log.join('\n')));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.log.join('\n').contains("typed") || desk.log.contains("left down") || desk.log.join('\n').contains("elete"));
    }

    // The panel has the keyboard while a number is read back: no Tab goes there.
    void noTabGoesToThePanel() {
        Desk desk;
        Form form(&desk);
        desk.eyes.elements[0].role = form.now["Name"].role = "number field";
        const auto now = desk.eyes.holdsNow;
        int read = 0;
        desk.eyes.holdsNow = [&, now](const Element &element) {
            Element there = now(element);
            // It takes the number once the keyboard is gone.
            there.focused = true;
            there.value = desk.log.join('\n').contains("Tab") ? "7" : "0";
            if (++read == 2)
                desk.assistant.show();
            return there;
        };
        ASKED(desk, "sign me up");
        desk.ai.act(R"([{"do":"fill","text":"1=7"}])");
        QTRY_VERIFY(desk.assistant.wantsKeyboard());
        QTest::qWait(150);
        QVERIFY2(!desk.log.join('\n').contains("Tab"), qPrintable(desk.log.join('\n')));
        QVERIFY(desk.ai.answers.isEmpty());
        desk.assistant.hide();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
    }

    // The same for any text that is for a field: what came up at the click may
    // have taken the keyboard. An app that doesn't tell is believed.
    void aTextGoesToItsOwnField_data() {
        QTest::addColumn<QString>("holds");
        QTest::addColumn<bool>("typed");
        QTest::newRow("the field") << "field" << true;
        QTest::newRow("a part of the field") << "part" << true;
        QTest::newRow("nobody knows") << "" << true;
        QTest::newRow("the field, after a moment") << "later" << true;
        QTest::newRow("another field") << "other" << false;
        QTest::newRow("another field with the same name") << "twin" << false;
    }
    void aTextGoesToItsOwnField() {
        QFETCH(QString, holds);
        QFETCH(bool, typed);
        Desk desk;
        Element search = Desk::field("Search");
        search.id = 1;
        search.path = "/search";
        search.focused = false;
        desk.eyes.elements = {search};
        int asked = 0;
        desk.eyes.holds = [&] {
            Element now = search;
            ++asked;
            if (holds.isEmpty())
                return Element();
            if (holds == "part") {
                now.path = "/search/text";
                now.editable = false;
                now.box.adjust(4, 4, -4, -4);
            } else if (holds == "other" || holds == "twin" || (holds == "later" && asked < 3)) {
                now.path = "/other";
                now.name = holds == "twin" ? "Search" : "Password hint";
                now.box.translate(0, 400);
            }
            now.focused = true;
            return now;
        };
        ASKED(desk, "look for tulips on this page");
        desk.ai.act(R"([{"do":"type","element":1,"text":"tulips"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log.count("left down"), 1);
        QCOMPARE(desk.log.join(' ').contains("typed tulips"), typed);
        QCOMPARE(desk.ai.answers[0].ok, typed);
        QCOMPARE(desk.ai.answers[0].text.contains("something else has the keyboard"), !typed);
    }

    // Typing the name of a choice passes others with the same first letter.
    void aChoiceThatSendsIsAskedFirst() {
        Desk desk;
        Form form(&desk);
        form.now["Size"].value = desk.eyes.elements[1].value = "Large";
        ASKED(desk, "make it small");
        desk.ai.act(R"([{"do":"fill","text":"2=Small"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY2(desk.assistant.confirmation().value("detail").toString().contains("“Send” from the list “Size”"), qPrintable(desk.assistant.confirmation().value("detail").toString()));
        QVERIFY(!desk.log.join(' ').contains("typed"));
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.log.join(' ').contains("typed"));
    }

    void aPasswordIsNeverFilledIn() {
        Desk desk;
        Form form(&desk);
        ASKED(desk, "sign me up");
        // It turned into one since.
        form.now["Name"].password = true;
        desk.ai.act(R"([{"do":"fill","text":"1=hunter2"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.log.join(' ').contains("hunter2"));
        QVERIFY2(desk.ai.answers[0].text.contains("leave it to the user"), qPrintable(desk.ai.answers[0].text));
    }

    void somethingOutOfViewIsBroughtThere() {
        Desk desk;
        Form form(&desk);
        ASKED(desk, "go to the remarks");
        desk.ai.act(R"([{"do":"click","element":4}])", "1");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        QCOMPARE(desk.eyes.asked, QStringList("bring Remarks"));
        QCOMPARE(desk.log.count("left down"), 1);
        // A page that doesn't, and nothing is clicked.
        desk.eyes.brings = [](const Element &) { return Element(); };
        desk.ai.act(R"([{"do":"click","element":4}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].text.contains("couldn't be brought into view"), qPrintable(desk.ai.answers[1].text));
        QCOMPARE(desk.log.count("left down"), 1);
    }

    // A bar at the bottom of a page has buttons of its own.
    void whatLiesOverAButtonIsNotClicked() {
        Desk desk;
        Form form(&desk);
        ASKED(desk, "the news, please");
        desk.eyes.over = "Order now";
        desk.ai.act(R"([{"do":"click","element":3}])", "1");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.eyes.asked, QStringList("bring News"));
        QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("\"Order now\" lies over it"), qPrintable(desk.ai.answers[0].text));
        QVERIFY(!desk.log.contains("left down"));
        // In the middle of the page nothing does.
        desk.eyes.brings = [&](const Element &element) {
            desk.eyes.over.reset();
            return form.now[element.name];
        };
        desk.ai.act(R"([{"do":"click","element":3}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok);
        QCOMPARE(desk.log.count("left down"), 1);
    }

    // With a model on this PC all of this stays as it was measured.
    // A button that comes up a moment after the AI asked to wait for it.
    static Element shown(const QString &role, const QString &name, int id) {
        Element element = Desk::button(name, role);
        element.id = id;
        element.path = "/" + name + QString::number(id);
        element.box.moveTop(550 + id * 50);
        return element;
    }
    // From the reading with that number on, this is what there is.
    static void becomes(Desk &desk, int reading, const QList<Element> &then) {
        desk.eyes.shows = [&desk, reading, then] {
            if (desk.eyes.readNamesOf.size() >= reading)
                desk.eyes.elements = then;
            return desk.eyes.elements;
        };
    }

    void aWaitEndsAtTheWord() {
        Desk desk;
        desk.eyes.elements = {shown("text", "Downloading 40%", 1)};
        ASKED(desk, "close it when it is there");
        becomes(desk, 3, {shown("text", "Download complete", 1)});
        QElapsedTimer since;
        since.start();
        desk.ai.act(R"([{"do":"wait","text":"Download complete|Failed"},{"do":"key","keys":"Ctrl+W"}])");
        QTRY_COMPARE(desk.assistant.step(), QString("Wait for “Download complete”"));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(since.elapsed() < 3000);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("1. wait \"Download complete\": done"), qPrintable(desk.ai.answers[0].text.left(300)));
        QCOMPARE(desk.log.count("key ctrl+W") + desk.log.count("key ctrl+w"), 1);
        QCOMPARE(desk.eyes.readNamesOf.size(), 3);
    }

    // What came after it was meant for when it went well.
    void anotherWordEndsTheCall() {
        Desk desk;
        ASKED(desk, "close it when it is there");
        becomes(desk, 2, {shown("text", "Download failed", 1)});
        desk.ai.act(R"([{"do":"wait","text":"Download complete|Download failed"},{"do":"key","keys":"Ctrl+W"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains("1. wait \"Download failed\": done") && desk.ai.answers[0].text.contains("\"Download failed\" came instead"), qPrintable(desk.ai.answers[0].text.left(300)));
        QVERIFY(desk.log.filter("key").isEmpty());
    }

    void whatDoesNotComeIsTold_data() {
        QTest::addColumn<QByteArray>("step");
        QTest::addColumn<bool>("empty");
        QTest::addColumn<QString>("why");
        QTest::newRow("there already") << QByteArray(R"({"do":"wait","text":"Save"})") << false << "there already";
        QTest::newRow("too late") << QByteArray(R"({"do":"wait","text":"Open","amount":1})") << false << "didn't come up in 1 seconds";
        QTest::newRow("still there") << QByteArray(R"({"do":"wait","gone":"Save","amount":1})") << false << "didn't go away in 1 seconds";
        QTest::newRow("can't be read") << QByteArray(R"({"do":"wait","text":"Open","amount":1})") << true << "can't read";
    }
    void whatDoesNotComeIsTold() {
        QFETCH(QByteArray, step);
        QFETCH(bool, empty);
        QFETCH(QString, why);
        Desk desk;
        ASKED(desk, "do it");
        desk.eyes.shows = [empty] { return empty ? QList<Element>() : QList<Element>{shown("button", "Save", 1)}; };
        desk.ai.act("[" + step + R"(,{"do":"key","keys":"Ctrl+W"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains(why), qPrintable(desk.ai.answers[0].text.left(300)));
        QVERIFY(desk.log.filter("key").isEmpty());
    }

    // It looks what is there instead, and the second time it knows better.
    void doesNotWaitForNothing() {
        Desk desk;
        ASKED(desk, "do it");
        desk.eyes.shows = [] { return QList<Element>{shown("button", "Save", 1)}; };
        QElapsedTimer since;
        since.start();
        desk.ai.act(R"([{"do":"wait","text":"Open","amount":4},{"do":"key","keys":"Ctrl+W"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && since.elapsed() >= 1500 && since.elapsed() < 3500);
        QVERIFY2(desk.ai.answers[0].text.contains("nothing in the window has changed"), qPrintable(desk.ai.answers[0].text.left(300)));
        since.start();
        desk.ai.act(R"([{"do":"wait","text":"Open","amount":4},{"do":"key","keys":"Ctrl+W"}])", "2");
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 2, 8000);
        QVERIFY(since.elapsed() >= 4000);
        QVERIFY2(desk.ai.answers[1].text.contains("didn't come up in 4 seconds"), qPrintable(desk.ai.answers[1].text.left(300)));
        QVERIFY(desk.log.filter("key").isEmpty());
    }

    // The next line of a drawing begins on the one before, and that wasn't there yet when the
    // AI looked.
    void aLineBeginsOnTheLastOne_data() {
        QTest::addColumn<QByteArray>("second");
        QTest::addColumn<bool>("done");
        QTest::newRow("at its end") << QByteArray(R"({"do":"drag","x":640,"y":60,"to_x":640,"to_y":90})") << true;
        QTest::newRow("on its way") << QByteArray(R"({"do":"drag","x":420,"y":70,"to_x":420,"to_y":90})") << true;
        QTest::newRow("elsewhere") << QByteArray(R"({"do":"drag","x":400,"y":300,"to_x":420,"to_y":320})") << false;
        QTest::newRow("a click") << QByteArray(R"({"do":"click","x":640,"y":60,"target":"line"})") << false;
    }
    void aLineBeginsOnTheLastOne() {
        QFETCH(QByteArray, second);
        QFETCH(bool, done);
        Desk desk;
        ASKED(desk, "draw a corner");
        desk.eyes.looksSame = [&desk] { return !desk.log.contains("left down"); };
        desk.ai.act("[" + QByteArray(R"({"do":"drag","x":400,"y":60,"to_x":640,"to_y":60},)") + second + "]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log.count("left down"), done ? 2 : 1);
        QCOMPARE(desk.ai.answers[0].text.contains("looks different"), !done);
    }

    void pressesWhatItWaitedFor() {
        Desk desk;
        ASKED(desk, "open it when it is there");
        const int looks = desk.eyes.looks;
        becomes(desk, 3, {shown("text", "Report.pdf", 1), shown("button", "Cancel", 2), shown("button", "Open", 3)});
        desk.ai.act(R"([{"do":"wait","text":"Open|Failed"},{"do":"click","target":"Open"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("2. click \"Open\": done"), qPrintable(desk.ai.answers[0].text.left(300)));
        QCOMPARE(desk.log.count("left down"), 1);
        QCOMPARE(QPoint(desk.desktop.x, desk.desktop.y), shown("button", "Open", 3).box.center());
        // One to find it, and one to show the AI what became of it.
        QCOMPARE(desk.eyes.looks, looks + 2);
    }

    // The plan goes on by names alone: each comes up after the click before it.
    void carriesOutAPlanByItsNames_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<int>("clicks");
        QTest::addColumn<QString>("says"); // What the AI hears of it.
        QTest::newRow("as it was called") << "exact" << 3 << "3. click \"Save\": done";
        QTest::newRow("a line in a tree") << "tree" << 3 << "3. click \"Save\": done";
        QTest::newRow("a row around a link of that name") << "row" << 3 << "3. click \"Save\": done";
        QTest::newRow("by another name") << "other name" << 3 << "3. click \"Save\": done";
        QTest::newRow("by another name, and nobody is sure") << "unsure" << 1 << "not exactly one control called \"Overview\"";
        QTest::newRow("by another name, and nobody to ask") << "off" << 1 << "not exactly one control called \"Overview\"";
        QTest::newRow("two of that name") << "two" << 1 << "not exactly one control called \"Overview\"";
        QTest::newRow("it never comes") << "never" << 1 << "not exactly one control called \"Overview\"";
        QTest::newRow("something to be asked about") << "pays" << 1 << "";
    }
    void carriesOutAPlanByItsNames() {
        QFETCH(QString, what);
        QFETCH(int, clicks);
        QFETCH(QString, says);
        Desk desk;
        desk.debugLog.set(true);
        if (what == "other name" || what == "unsure") {
            desk.weighs({{"kind", "something_else"}});
            desk.settings.setGlances(true);
            desk.small.answers = {{"control", QJsonObject{{"type", "choice"}, {"choice", "c2"}, {"probabilities", QJsonObject{{"c2", what == "unsure" ? 0.6 : 0.97}}}}}};
        }
        const QString name = what == "other name" || what == "unsure" || what == "off" ? "The overview of orders" : what == "never" ? "Something else" : "Overview";
        const QList<Element> first{shown("button", "Menu", 1)}, second{shown("text", "Step 2", 1), shown("button", "Back", 2), shown(what == "tree" ? "tree item" : what == "row" ? "link" : "button", name, 4)}, third{shown("button", "Back", 2), shown("button", "Save", 5)};
        desk.eyes.shows = [&] {
            const qsizetype done = desk.log.count("left down");
            desk.eyes.elements = done == 0 ? first : done == 1 ? second : third;
            if (what == "row" && done == 1) {
                Element row = shown("row", name, 6);
                row.box = desk.eyes.elements.last().box.adjusted(-5, -2, 40, 2);
                desk.eyes.elements << row;
            }
            if (what == "two" && done == 1)
                desk.eyes.elements << shown("link", name, 6);
            if (what == "pays" && done == 1)
                desk.eyes.elements = {shown("button", "Buy now", 4)};
            return desk.eyes.elements;
        };
        ASKED(desk, "save the overview");
        desk.ai.act(what == "pays" ? R"([{"do":"click","element":1},{"do":"click","target":"Buy now"},{"do":"click","target":"Save"}])"
                                   : R"([{"do":"click","element":1},{"do":"click","target":"Overview"},{"do":"click","target":"Save"}])");
        if (what == "pays") {
            // A name is no permission.
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.log.count("left down"), 1);
            return;
        }
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains(says), qPrintable(desk.ai.answers[0].text.left(500) + '\n' + desk.logged()));
        QCOMPARE(desk.ai.answers[0].ok, clicks == 3);
        QCOMPARE(desk.log.count("left down"), clicks);
        // It wrote three steps, and hears of three.
        QVERIFY2(!desk.ai.answers[0].text.contains("wait \""), qPrintable(desk.ai.answers[0].text.left(500)));
    }

    // The next one is on a page that the first one opens.
    void aChainOfWaits() {
        Desk desk;
        ASKED(desk, "go through it");
        const QList<Element> first{shown("button", "Next", 2)}, second{shown("text", "Step 2", 1), shown("button", "Overview", 4)};
        desk.eyes.shows = [&] {
            desk.eyes.elements = desk.log.contains("left down") ? second : first;
            return desk.eyes.elements;
        };
        desk.ai.act(R"([{"do":"wait","text":"Next"},{"do":"click"},{"do":"wait","text":"Overview"},{"do":"click"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text.left(400)));
        QCOMPARE(desk.log.count("left down"), 2);
        QCOMPARE(desk.desktop.y.load(), second[1].box.center().y());
    }

    void pressesNothingItIsNotSureOf_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<QString>("why");
        QTest::newRow("two of them") << "two" << "only control";
        QTest::newRow("another name") << "longer" << "only control";
        QTest::newRow("a list with gaps") << "gaps" << "only control";
        QTest::newRow("gone again") << "gone" << "only control";
        QTest::newRow("another window") << "window" << "another window came to the front";
        QTest::newRow("maybe there before") << "before" << "all along";
        QTest::newRow("only a text") << "text" << "didn't come up";
        QTest::newRow("disabled") << "disabled" << "didn't come up";
    }
    void pressesNothingItIsNotSureOf() {
        QFETCH(QString, what);
        QFETCH(QString, why);
        Desk desk;
        // The list the AI got wasn't all there was.
        if (what == "before")
            desk.eyes.screen = [&desk](const Eyes::Request &) {
                Observation seen = twoWindows(desk.desktop);
                seen.complete = false;
                return seen;
            };
        ASKED(desk, "open it when it is there");
        QList<Element> then{shown("button", "Open", 3)};
        if (what == "two")
            then << shown("link", "Open", 5);
        if (what == "longer")
            then = {shown("button", "Open settings", 3)};
        if (what == "text")
            then = {shown("text", "Open", 3)};
        if (what == "disabled")
            then[0].enabled = false;
        if (what == "gaps") {
            desk.eyes.readsAll = false;
            desk.eyes.screen = [&desk](const Eyes::Request &) {
                Observation seen = twoWindows(desk.desktop);
                seen.complete = false;
                return seen;
            };
        }
        desk.eyes.shows = [&desk, what, then] {
            if (what != "before" && desk.eyes.readNamesOf.size() < 2)
                return QList<Element>{shown("button", "Save", 1)};
            if (what != "gone")
                desk.eyes.elements = then;
            if (what == "window")
                desk.desktop.bringForward("0x1");
            return then;
        };
        desk.ai.act(R"([{"do":"wait","text":"Open","amount":1},{"do":"click","target":"Open"},{"do":"key","keys":"Ctrl+W"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains(why), qPrintable(desk.ai.answers[0].text.left(400)));
        QVERIFY(!desk.pressed() && desk.log.filter("key").isEmpty());
    }

    // Nothing is approved because of the wait, and it is about what is there now.
    void whatWasAwaitedIsWeighedToo() {
        for (const bool yes : {false, true}) {
            Desk desk;
            ASKED(desk, "go on when it is there");
            Element around = shown("text", "These 14 files will be deleted for good.", 2), ok = shown("button", "OK", 3);
            around.box = ok.box.translated(0, -45);
            becomes(desk, 2, {around, ok});
            desk.ai.act(R"([{"do":"wait","text":"OK"},{"do":"click","target":"OK"}])");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(!desk.pressed());
            desk.assistant.confirm(yes);
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QCOMPARE(desk.pressed(), yes);
            QCOMPARE(desk.ai.answers[0].ok, yes);
        }
    }

    void takingOverEndsAWait_data() {
        QTest::addColumn<QString>("how");
        for (const char *how : {"key", "mouse", "escape", "stop", "say"})
            QTest::newRow(how) << how;
    }
    void takingOverEndsAWait() {
        QFETCH(QString, how);
        Desk desk;
        ASKED(desk, "open it when it is there");
        desk.eyes.shows = [] { return QList<Element>{shown("button", "Save", 1)}; };
        desk.ai.act(R"([{"do":"wait","text":"Open"},{"do":"click","target":"Open"}])");
        QTRY_VERIFY(desk.eyes.readNamesOf.size() > 1);
        if (how == "stop")
            desk.assistant.stop();
        else if (how == "say")
            desk.assistant.ask("never mind the file, what time is it?");
        else
            desk.user(how.toUtf8());
        if (how == "say") {
            // The AI hears both right away.
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY2(desk.ai.answers[0].text.contains("the user had something to say"), qPrintable(desk.ai.answers[0].text.left(300)));
            QCOMPARE(desk.ai.steered.size(), 1);
        } else {
            QTRY_COMPARE(desk.assistant.state(), QString(how == "escape" || how == "stop" ? "done" : "paused"));
        }
        const qsizetype read = desk.eyes.readNamesOf.size();
        desk.eyes.shows = [] { return QList<Element>{shown("button", "Open", 3)}; };
        QTest::qWait(150);
        QCOMPARE(desk.eyes.readNamesOf.size(), read);
        QVERIFY(!desk.pressed());
    }

    // The panel is opened and closed again without a word.
    void aWaitGoesOnBehindThePanel() {
        Desk desk;
        ASKED(desk, "open it when it is there");
        desk.eyes.shows = [] { return QList<Element>{shown("button", "Save", 1)}; };
        desk.ai.act(R"([{"do":"wait","text":"Open"},{"do":"click","target":"Open"}])");
        QTRY_VERIFY(desk.eyes.readNamesOf.size() > 1);
        desk.assistant.show();
        becomes(desk, 0, {shown("button", "Open", 3)});
        QTest::qWait(150);
        QVERIFY(!desk.pressed());
        desk.assistant.hide();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text.left(300)));
        QCOMPARE(desk.log.count("left down"), 1);
    }

    void aPrivateWindowIsNotRead() {
        Desk desk;
        ASKED(desk, "go on when it is there");
        desk.settings.setPrivateApps({"editor"});
        // Which starts the conversation anew, so it is asked again.
        QTRY_COMPARE(desk.assistant.busy(), false);
        desk.assistant.ask("go on when it is there");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.eyes.shows = [&desk] {
            desk.desktop.bringForward("0x1");
            return QList<Element>{shown("button", "Save", 1)};
        };
        // The word is in its title.
        desk.ai.act(R"([{"do":"wait","text":"Notes","amount":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains("didn't come up"), qPrintable(desk.ai.answers[0].text.left(300)));
        QCOMPARE(desk.eyes.readNamesOf, QStringList{"0x2"});
    }

    // — Telling when something is done —

    // Has the AI look out for something, and end its turn.
    static void lookOut(Desk &desk, const QJsonObject &errand) {
        ASKED(desk, "tell me when the export is done");
        desk.ai.call("tell_when", errand);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        emit desk.ai.turnFinished("I'll tell you.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        desk.assistant.hide();
        QCOMPARE(desk.assistant.state(), QString("hidden"));
    }
    static QJsonObject anExport() { return {{"done", "Export complete"}, {"failed", "Export failed"}, {"say", "The export is done. Shall I open it?"}}; }
    static QList<Element> exporting(const QString &says) { return {shown("button", "Save", 1), shown("text", says, 2)}; }

    // Who shows only the window in front has gone to another one while it was being
    // read, and what is in the first isn't for Omargo any more.
    void whatLeftTheFrontIsNotTold() {
        Desk desk;
        desk.settings.setView("window");
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        bool moved = false;
        desk.eyes.shows = [&] {
            if (!std::exchange(moved, true))
                desk.desktop.bringForward("0x1");
            return exporting("Export complete: sample.mp4");
        };
        QTRY_VERIFY(moved);
        QTest::qWait(150);
        QCOMPARE(desk.assistant.state(), QString("hidden"));
        QVERIFY(!desk.assistant.awaited().isEmpty());
        // It is told when they are back there.
        desk.desktop.bringForward("0x2");
        QTRY_VERIFY(desk.assistant.answer().contains("sample.mp4"));
    }

    // The same while the AI is still asking for it: what it reads there would go
    // to the AI, and so would the name of what they came to in between.
    void whatLeftTheFrontIsNotForTheAi_data() {
        QTest::addColumn<QByteArray>("how");
        QTest::addColumn<QString>("why");
        QTest::newRow("another window in front") << QByteArray("switched") << "the user shows only the window in front.";
        QTest::newRow("private by now") << QByteArray("private") << "keeps private";
        QTest::newRow("closed") << QByteArray("closed") << "that window is gone.";
    }
    void whatLeftTheFrontIsNotForTheAi() {
        QFETCH(QByteArray, how);
        QFETCH(QString, why);
        Desk desk;
        desk.settings.setView("window");
        ASKED(desk, "tell me when the export is done");
        desk.eyes.shows = [&desk, how] {
            if (how == "switched")
                desk.desktop.bringForward("0x1");
            else if (how == "private")
                desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"org.keepassxc.KeePassXC\"");
            else
                desk.desktop.answers["j/clients"].replace("0x2", "0x9");
            return exporting("Export complete: sample.mp4");
        };
        desk.ai.call("tell_when", anExport());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const QString told = desk.ai.answers[0].text;
        QVERIFY2(!desk.ai.answers[0].ok && !told.contains("sample.mp4") && told.contains(why), qPrintable(told));
        QVERIFY(desk.assistant.awaited().isEmpty());
    }

    void tellsWhenItIsDone() {
        Desk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        QCOMPARE(desk.assistant.awaited(), QString("“Export complete”"));
        const int sent = int(desk.ai.sent.size()), looks = desk.eyes.looks;
        QTRY_VERIFY(desk.eyes.readNamesOf.size() > 4);
        QCOMPARE(desk.assistant.state(), QString("hidden"));
        desk.eyes.shows = [] { return exporting("Export complete: *holiday*.mp4"); };
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown());
        // Whoever is typing somewhere else goes on with that.
        QVERIFY(!desk.assistant.wantsKeyboard());
        QCOMPARE(desk.assistant.answer(), QString("The export is done. Shall I open it?\n\nWhat came up: “Export complete: \\*holiday\\*.mp4”."));
        QCOMPARE(desk.assistant.request(), QString("tell me when the export is done"));
        QCOMPARE(desk.assistant.awaited(), QString());
        // No AI, no pictures and no input came into it.
        QCOMPARE(desk.ai.sent.size(), sent);
        QCOMPARE(desk.eyes.looks, looks);
        QVERIFY(desk.log.isEmpty());
        // What was on the screen isn't written down.
        const QString written = QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(desk.history.recent())).toJson());
        QVERIFY(written.contains("Shall I open it?") && !written.contains("holiday"));
        const qsizetype read = desk.eyes.readNamesOf.size();
        QTest::qWait(100);
        QCOMPARE(desk.eyes.readNamesOf.size(), read);

        // A yes is a request like any other, and the AI knows what it is about.
        desk.assistant.ask("yes please");
        QTRY_COMPARE(desk.ai.sent.size(), sent + 1);
        QVERIFY2(desk.ai.sent.last().contains("Omargo told the user") && desk.ai.sent.last().contains("Shall I open it?") && desk.ai.sent.last().contains("tell me when the export is done"), qPrintable(desk.ai.sent.last()));
        QVERIFY(!desk.ai.sent.last().contains("holiday"));
        emit desk.ai.turnFinished("Opened.");
        desk.assistant.ask("thanks");
        QTRY_COMPARE(desk.ai.sent.size(), sent + 2);
        QVERIFY(!desk.ai.sent.last().contains("Omargo told the user"));
    }

    void tellsLater_data() {
        QTest::addColumn<QString>("busy");
        for (const char *busy : {"task", "question", "paused", "held", "locked", "draft"})
            QTest::newRow(busy) << busy;
    }
    void tellsLater() {
        QFETCH(QString, busy);
        Desk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        if (busy == "task" || busy == "question" || busy == "paused") {
            desk.assistant.ask("do something else");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
        }
        if (busy == "question") {
            desk.ai.act(R"([{"do":"click","element":1,"risk":"delete"}])", "2");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        } else if (busy == "paused") {
            desk.ai.act(R"([{"do":"wait","amount":4000}])", "2");
            QTRY_COMPARE(desk.assistant.state(), QString("acting"));
            desk.user("mouse");
            QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        } else if (busy == "held") {
            desk.assistant.press(true);
        } else if (busy == "locked") {
            desk.desktop.answer("j/locked", R"({"locked":true})");
        } else if (busy == "draft") {
            desk.assistant.show();
            desk.assistant.setProperty("draft", true);
        }
        const QString before = desk.assistant.state();
        QTest::qWait(60);
        const qsizetype read = desk.eyes.readNamesOf.size();
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTest::qWait(150);
        QCOMPARE(desk.assistant.state(), before);
        QCOMPARE(desk.eyes.readNamesOf.size(), read);
        QVERIFY(!desk.assistant.answer().contains("The export is done"));

        if (busy == "question")
            desk.assistant.confirm(false);
        if (busy == "paused")
            desk.assistant.stop();
        else if (busy == "question" || busy == "task")
            emit desk.ai.turnFinished("That is done too.");
        else if (busy == "held")
            desk.assistant.press(false);
        else if (busy == "locked")
            desk.desktop.answer("j/locked", R"({"locked":false})");
        else if (busy == "draft")
            desk.assistant.setProperty("draft", false);
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done"));
        // What was there to be read stays above it.
        QCOMPARE(desk.assistant.answer().startsWith("That is done too."), busy == "task" || busy == "question");
        QVERIFY(!desk.pressed());
    }

    void saysHowItEnded_data() {
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("says");
        QTest::newRow("failed") << "failed" << "This may have gone wrong.\n\nWhat came up: “Export failed”.";
        QTest::newRow("both") << "both" << "This may have gone wrong.\n\nWhat came up: “Export failed”.";
        QTest::newRow("nothing to say") << "silent" << "“Export complete” came up.\n\nWhat came up: “Export complete”.";
        QTest::newRow("closed") << "closed" << "The window in which I looked out for “Export complete” is closed, so I can't tell any more whether it is done.";
        QTest::newRow("command") << "command" << "The command has ended. Whether it worked is on its screen. Shall I open report.pdf?";
    }
    void saysHowItEnded() {
        QFETCH(QString, how);
        Desk desk;
        QJsonObject errand = anExport();
        if (how == "silent")
            errand.remove("say");
        if (how == "command") {
            errand["say"] = "The build is done. Shall I open report.pdf? It is 2.1 MB.";
            desk.terminal();
            desk.shell = {999999999, 1}; // Which has ended by the time anybody looks.
        }
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, errand);
        if (how == "failed")
            desk.eyes.shows = [] { return exporting("Export failed"); };
        if (how == "silent")
            desk.eyes.shows = [] { return exporting("Export complete"); };
        if (how == "both")
            desk.eyes.shows = [] { return exporting("Export complete") + QList<Element>{shown("text", "Export failed", 4)}; };
        if (how == "closed")
            desk.desktop.tell("closewindow>>2");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QTEST(desk.assistant.answer(), "says");
    }

    void refusesAnErrand_data() {
        QTest::addColumn<QByteArray>("errand");
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("why");
        const QByteArray usual = R"({"done":"Export complete"})";
        QTest::newRow("there already") << usual << "there" << "is there already, in \"Export complete (1)\"";
        QTest::newRow("can't be read") << usual << "empty" << "can't read";
        QTest::newRow("no words") << QByteArray(R"({"say":"Done."})") << "" << "give in done the words";
        QTest::newRow("no such window") << QByteArray(R"({"done":"Export complete","window":"w9"})") << "" << "no window \"w9\"";
        QTest::newRow("no command") << QByteArray(R"({"say":"Done."})") << "terminal" << "no command is running";
        QTest::newRow("only in front") << QByteArray(R"({"done":"Export complete","window":"w2"})") << "window" << "only the window in front";
        QTest::newRow("private") << QByteArray(R"({"done":"Export complete","window":"w2"})") << "private" << "keeps private";
    }
    void refusesAnErrand() {
        QFETCH(QByteArray, errand);
        QFETCH(QString, how);
        QFETCH(QString, why);
        Desk desk;
        if (how == "window")
            desk.settings.setView("window");
        if (how == "private")
            desk.settings.setPrivateApps({"editor"});
        if (how == "terminal")
            desk.terminal();
        ASKED(desk, "tell me when the export is done");
        desk.eyes.shows = [how] { return how == "empty" ? QList<Element>() : exporting(how == "there" ? "Export complete (1)" : "Exporting"); };
        desk.ai.call("tell_when", QJsonDocument::fromJson(errand).object());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains(why), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.assistant.awaited(), QString());
    }

    void notMoreThanFive() {
        Desk desk;
        ASKED(desk, "tell me when they are done");
        desk.eyes.shows = [] { return exporting("Exporting"); };
        for (int i = 1; i <= 6; ++i) {
            desk.ai.call("tell_when", {{"done", QString("File %1 ready").arg(i)}});
            QTRY_COMPARE(desk.ai.answers.size(), i);
            QCOMPARE(desk.ai.answers.last().ok, i < 6);
        }
        QCOMPARE(desk.assistant.awaited(), QString("“File 1 ready” and more"));
        // The same once more takes the place of the first.
        desk.ai.call("tell_when", {{"done", "File 2 ready"}});
        QTRY_COMPARE(desk.ai.answers.size(), 7);
        QVERIFY(desk.ai.answers.last().ok);
        desk.ai.call("tell_when", {});
        QTRY_COMPARE(desk.ai.answers.size(), 8);
        QVERIFY(desk.ai.answers.last().ok);
        QCOMPARE(desk.assistant.awaited(), QString());
    }

    // Asked again while it can't be read for a moment, the first one goes on.
    void askedAgainTheFirstGoesOn() {
        Desk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.assistant.ask("tell me when the export is done");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.eyes.shows = [] { return QList<Element>(); };
        desk.ai.call("tell_when", anExport());
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[1].ok);
        emit desk.ai.turnFinished("I can't read it.");
        QCOMPARE(desk.assistant.awaited(), QString("“Export complete”"));
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
        QCOMPARE(desk.assistant.awaited(), QString());
    }

    // The same window shows another page by then: what the AI had ready isn't about that.
    void anotherPageSaysItsOwnThings_data() {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("title");
        QTest::addColumn<bool>("same");
        const QString holiday = "Holiday - Editor - Browser";
        QTest::newRow("the same") << holiday << holiday << true;
        QTest::newRow("which says so itself") << holiday << "Export complete - Browser" << true;
        QTest::newRow("progress in it") << holiday << "100% - Holiday - Editor - Browser" << true;
        QTest::newRow("the same place") << "Exporting - Studio - Browser" << "Ready - Studio - Browser" << true;
        QTest::newRow("the same file") << "Exporting holiday.mp4 - Browser" << "Ready: holiday.mp4 - Browser" << true;
        QTest::newRow("only a number") << "45% - Browser" << "Ready - Browser" << true;
        QTest::newRow("another page") << holiday << "Tests of Anna - Browser" << false;
    }
    void anotherPageSaysItsOwnThings() {
        QFETCH(QString, before);
        QFETCH(QString, title);
        QFETCH(bool, same);
        Desk desk;
        QByteArray &windows = desk.desktop.answers["j/clients"];
        windows.replace("\"title\":\"Page\"", "\"title\":\"" + before.toUtf8() + "\"");
        desk.desktop.tell("windowtitle>>2");
        desk.eyes.shows = [] { return exporting("Exporting"); };
        QTRY_COMPARE(desk.hyprland.windows().value(0).title, before);
        lookOut(desk, anExport());
        windows.replace("\"title\":\"" + before.toUtf8() + '"', "\"title\":\"" + title.toUtf8() + '"');
        desk.desktop.tell("windowtitle>>2");
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer().contains("The export is done. Shall I open it?"), same);
        QCOMPARE(desk.assistant.answer().contains("shows something else than when you asked"), !same);
    }

    // "Shall I open it?" can be answered, also in a new conversation.
    void anAnswerAfterStartingOver() {
        Desk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.assistant.startOver();
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
        const qsizetype sent = desk.ai.sent.size();
        desk.assistant.ask("yes please");
        QTRY_COMPARE(desk.ai.sent.size(), sent + 1);
        QVERIFY2(desk.ai.sent.last().contains("Shall I open it?"), qPrintable(desk.ai.sent.last()));
    }

    // What was asked of one AI isn't told to the next.
    void anotherAiHearsNothingOfIt_data() {
        QTest::addColumn<bool>("told");
        QTest::newRow("told before") << true;
        QTest::newRow("still looked out for") << false;
    }
    void anotherAiHearsNothingOfIt() {
        QFETCH(bool, told);
        Desk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        const auto comesUp = [&] {
            desk.eyes.shows = [] { return exporting("Export complete"); };
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
        };
        if (told)
            comesUp();
        emit desk.providers.engineChanged();
        if (!told)
            comesUp();
        const qsizetype sent = desk.ai.sent.size();
        desk.assistant.ask("how late is it");
        QTRY_COMPARE(desk.ai.sent.size(), sent + 1);
        QVERIFY2(!desk.ai.sent.last().contains("export", Qt::CaseInsensitive), qPrintable(desk.ai.sent.last()));
    }

    // Omargo spoke first, so nobody was talking to it.
    void tellingIsNoConversation() {
        Desk desk(45, true, 300000, 200);
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.listens();
        QTRY_COMPARE(desk.assistant.listening(), true);
        // The last time they talked is over by then.
        QTest::qWait(250);
        const qsizetype sent = desk.ai.sent.size();
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
        desk.says("undo");
        QTRY_VERIFY(desk.ai.sent.size() > sent || desk.log.join(' ').contains("key"));
        QVERIFY2(!desk.log.join(' ').contains("key"), qPrintable(desk.log.join('\n')));
    }

    // Nor is giving up what they never came back to.
    void givingUpIsNoConversation() {
        Desk desk(45, true, 300, 400);
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.assistant.ask("tick the box");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.listens();
        QTRY_COMPARE(desk.assistant.listening(), true);
        desk.ai.act(R"([{"do":"wait","amount":4000}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QTest::qWait(450);
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
        const qsizetype sent = desk.ai.sent.size();
        desk.says("undo");
        QTRY_VERIFY(desk.ai.sent.size() > sent || desk.log.join(' ').contains("key"));
        QVERIFY2(!desk.log.join(' ').contains("key"), qPrintable(desk.log.join('\n')));
    }

    // The AI hears that it is there already, and tells it.
    void whatTheAiTellsIsToldOnce() {
        Desk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.assistant.ask("is it done yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.eyes.shows = [] { return exporting("Export complete"); };
        const qsizetype before = desk.ai.answers.size();
        desk.ai.call("tell_when", anExport());
        QTRY_COMPARE(desk.ai.answers.size(), before + 1);
        QVERIFY2(desk.ai.answers.last().text.contains("is there already"), qPrintable(desk.ai.answers.last().text));
        QCOMPARE(desk.assistant.awaited(), QString());
        emit desk.ai.turnFinished("It is done already.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QTest::qWait(300);
        QCOMPARE(desk.assistant.answer(), QString("It is done already."));
    }

    // Whoever took over and went on working still hears that it is done.
    void aForgottenPauseIsNoReasonToKeepQuiet() {
        Desk desk(45, false, 300);
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.assistant.ask("tick the box");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.ai.act(R"([{"do":"wait","amount":4000}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTest::qWait(150);
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY2(desk.assistant.answer().contains("The export is done.") && desk.assistant.answer().contains("you had taken over"), qPrintable(desk.assistant.answer()));
        QVERIFY(!desk.assistant.busy());
    }

    void whatEndsLookingOut_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<bool>("ends");
        QTest::newRow("the button") << "button" << true;
        QTest::newRow("typed") << "typed" << true;
        QTest::newRow("from outside") << "stop" << true;
        QTest::newRow("said to it") << "addressed" << true;
        QTest::newRow("overheard") << "overheard" << false;
        QTest::newRow("during a task") << "task" << false;
        QTest::newRow("starting over") << "over" << false;
    }
    void whatEndsLookingOut() {
        QFETCH(QString, what);
        QFETCH(bool, ends);
        Desk desk(45, true);
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        if (what == "button")
            desk.assistant.stopAwaiting();
        else if (what == "typed")
            desk.assistant.ask("stop");
        else if (what == "stop")
            desk.assistant.stop();
        else if (what == "over")
            desk.assistant.startOver();
        else if (what == "task") {
            desk.assistant.ask("do something else");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            desk.assistant.stop();
        } else {
            desk.listens();
            desk.says(what == "addressed" ? "Omargo, stop" : "stop");
            QTest::qWait(300);
        }
        if (ends)
            QTRY_COMPARE(desk.assistant.awaited(), QString());
        else
            QCOMPARE(desk.assistant.awaited(), QString("“Export complete”"));
        if (what == "typed" || what == "stop")
            QCOMPARE(desk.assistant.answer(), QString("OK, I won't tell you about “Export complete” any more."));
    }

    // — The debug log —

    void nothingIsLoggedUntilAsked() {
        Desk desk;
        ASKED(desk, "tick the box");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("Done.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        desk.assistant.ask("that's not right");
        QVERIFY(desk.debugLog.path().isEmpty());
        QVERIFY(!QFileInfo::exists(desk.directory.path() + "/debug"));
    }

    void aSessionIsLoggedInOrder() {
        Desk desk;
        desk.debugLog.set(true, {"Omargo 1.0"});
        Element save = Desk::button("Keep"), secret = Desk::field("Name");
        save.id = 1;
        save.path = "/keep";
        secret.id = 2;
        secret.path = "/name";
        secret.value = "Augusta Ada King";
        secret.box.moveTop(700);
        desk.eyes.elements = {save, secret};
        ASKED(desk, "press keep, my password is hunter22");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"type","text":"Countess of Lovelace"},{"do":"wait","amount":50}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1,"risk":"delete"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        desk.ai.act(R"([{"do":"click","element":77}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        emit desk.ai.tokensUsed(20000, 19000, 40);
        emit desk.ai.turnFinished("I kept it for Augusta Ada King, the Countess of Lovelace.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        desk.assistant.ask("That's not right, it should be blue");
        QTRY_COMPARE(desk.ai.sent.size(), 2);

        const QString log = desk.logged();
        qsizetype at = 0;
        for (const char *line : {"you     asked: press keep, my password ‹hidden›", "omargo  looked, in ", " controls", "omargo  asks the AI (", "ai      calls act after ",
                                 "ai        wants 1 of 3: Click “Keep” [1]", "ai        wants 2 of 3: Type text (20 letters)", "omargo  did step 1 of 3 in browser, in ", "Click “Keep” [1]",
                                 "omargo  did step 2 of 3 in browser", "omargo  asks you first, before step 1 in browser (delete)", "you     said no", "omargo  didn't do step 1 of 1: Click “Keep” [1]. the user said no.",
                                 "no control 77", "ai      read 20000 tokens, 19000 of them remembered, and wrote 40", "ai      answered after ", "==== MARK 1 ====", "said “That's not right”", "It is about  #", "The request  #", "asked: That's not right, it should be blue"}) {
            const qsizetype found = log.indexOf(QString::fromUtf8(line), at);
            QVERIFY2(found >= 0, qPrintable(line + QString("\nafter that in\n") + log.mid(at)));
            at = found;
        }
        for (const char *never : {"hunter22", "Countess", "Lovelace", "Augusta", "Ada King"})
            QVERIFY2(!log.contains(never), qPrintable(log));
    }

    void whyItIsRefusedIsLogged() {
        Desk desk;
        desk.settings.setPrivateApps({"editor"});
        desk.debugLog.set(true);
        desk.terminal();
        ASKED(desk, "update it");
        desk.ai.act(R"([{"do":"type","text":"sudo rm -rf /srv/letters-to-anna"},{"do":"key","keys":"Enter"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.act(R"([{"do":"focus","window":"w2"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        const QString log = desk.logged();
        QVERIFY2(log.contains("omargo  refused step 1 in "), qPrintable(log));
        QVERIFY2(!log.contains("anna") && !log.contains("sudo rm") && !log.contains("/srv"), qPrintable(log));
        // Which app is private is nobody's business either.
        QVERIFY2(!log.contains("editor") && !log.contains("Notes"), qPrintable(log));
    }

    // To find out whether the AI can begin sooner. Not a word of it, for it may be about dinner.
    void howLongTheyWereSilentIsLogged() {
        Desk desk(45, true);
        desk.debugLog.set(true);
        desk.listens();
        const qint64 now = Voice::now();
        emit desk.voice.heard({"Anna told me about her operation yesterday", {}, now - 5000, true, false, 1, now - 800, 310, 800, {{640, 300, 1800}, {410, -1, 0}}});
        QTRY_VERIFY(desk.logged().contains("timed the silences"));
        QVERIFY2(desk.logged().contains("timed the silences: text after 310 of 800 ms; they went on after 640 ms (text after 300 of 1800), 410 ms (no text yet)\n"), qPrintable(desk.logged()));
        // Before the wait was over they weren't done after all.
        emit desk.voice.heard({"last week", {}, now + 200, true, false, 2, now + 900, 290, 800, {}});
        QTRY_VERIFY(desk.logged().contains("timed the silences: text after 290 of 800 ms; began 1000 ms after the one before\n"));
        QVERIFY(!desk.logged().contains("Anna") && !desk.logged().contains("week"));
        // With the shortcut they say themselves when they are done.
        desk.assistant.startListening();
        emit desk.voice.heard({"Open the letter", {}, now + 9000, true, false, 3, now + 9900});
        QTRY_COMPARE(desk.logged().count("heard something of"), 3);
        QCOMPARE(desk.logged().count("timed the silences"), 2);
    }

    void whatWasNotForItIsNotLogged() {
        Desk desk(45, true);
        desk.debugLog.set(true);
        desk.listens();
        desk.says("Anna told me about her operation yesterday");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("[not for me]");
        QTRY_VERIFY(desk.logged().contains("wasn't meant for Omargo"));
        const QString log = desk.logged();
        QVERIFY2(log.contains("heard something of 42 letters (with the microphone open") && !log.contains("Anna") && !log.contains("operation"), qPrintable(log));
        // What went wrong is marked before anybody knows that it is a request.
        desk.says("Nee, dat klopt niet, Anna");
        QTRY_VERIFY(desk.logged().contains("==== MARK 1 ===="));
        QVERIFY2(desk.logged().contains("said “dat klopt niet”"), qPrintable(desk.logged()));
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!desk.logged().contains("Anna"));
    }

    // What somebody else heard in between is no answer that can be wrong.
    void aMarkIsAboutTheAnswerAndNoAside() {
        Desk desk(45, true);
        desk.debugLog.set(true);
        desk.listens();
        desk.assistant.ask("how many birds are there");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("There are three birds.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        desk.says("Anna told me about her operation yesterday");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("[not for me]");
        QTRY_VERIFY(desk.logged().contains("wasn't meant for Omargo"));
        desk.says("that is not right");
        QTRY_VERIFY(desk.logged().contains("==== MARK 1 ===="));
        const QString marked = desk.logged().section("==== MARK 1", 1).section("It is about", 1).section('\n', 0, 0);
        QVERIFY2(marked.contains("three birds"), qPrintable(marked));
    }

    // Nor is what somebody else heard while Omargo was busy with something.
    void anAsideIsNotLoggedEither() {
        Desk desk(45, true);
        desk.debugLog.set(true);
        desk.listens();
        desk.assistant.ask("tick the box");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.says("Anna told me about her operation yesterday");
        QTRY_VERIFY(desk.logged().contains("heard something of 42 letters"));
        QTest::qWait(100);
        emit desk.ai.failed(Engine::Problem::Unreachable, "It can't be reached.");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        desk.assistant.retry();
        QTRY_COMPARE(desk.logged().count("tick the box"), 2);
        QVERIFY2(!desk.logged().contains("Anna"), qPrintable(desk.logged()));
        QVERIFY(!desk.assistant.request().contains("Anna"));
        const QString written = QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(desk.history.recent())).toJson());
        QVERIFY2(!written.contains("Anna"), qPrintable(written));
    }
    // "Wait", and then what it should be: that is no yes, and not for somebody else.
    void aWaitAtAQuestionMakesRoom() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.listens();
        ASKED(desk, "send it to number fourteen");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        // Whoever else is in the room decides nothing.
        desk.says("make it fifteen after all");
        QTest::qWait(150);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.ai.answers.isEmpty());
        desk.says("Nee, wacht even.");
        QTest::qWait(150);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        desk.says("make it fifteen after all");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok);
        QTRY_VERIFY((desk.ai.steered + desk.ai.sent).join(' ').contains("make it fifteen after all") || desk.ai.answers[0].text.contains("make it fifteen after all"));
    }
    void remembersTheLanguage() {
        Desk desk;
        QVERIFY(desk.voice.expectedLanguage().isEmpty());
        ASKED(desk, "zet hem op donker");
        emit desk.ai.turnFinished("Het staat nu op donker, en dat blijft zo tot je het weer uitzet.");
        QTRY_COMPARE(desk.voice.expectedLanguage(), QString("nl"));
        // Nothing to go by.
        ASKED(desk, "ok");
        emit desk.ai.turnFinished("42");
        QCOMPARE(desk.voice.expectedLanguage(), QString("nl"));
    }
    void remembersTheLanguageOfWhatWasSaid() {
        Desk desk;
        desk.listens();
        desk.says("Ja is goed.");
        QVERIFY(desk.voice.expectedLanguage().isEmpty());
        desk.says("Het nummer moet veertien zijn en de rest is goed.");
        QTRY_COMPARE(desk.voice.expectedLanguage(), QString("nl"));
        // Something on the television in between.
        desk.microphone.others = true;
        desk.says("The number is on the screen and it is what you want.");
        QTest::qWait(100);
        QCOMPARE(desk.voice.expectedLanguage(), QString("nl"));
    }
    // Also when the request itself was only overheard at first.
    void anAsideAfterAnOverheardRequest() {
        Desk desk(45, true);
        desk.debugLog.set(true);
        desk.eyes.elements = {Desk::button("Save")};
        desk.listens();
        desk.says("could you save this for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.says("Anna told me about her operation yesterday");
        QTRY_VERIFY(desk.logged().contains("heard something of 42 letters"));
        QTest::qWait(100);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_VERIFY(desk.log.contains("left down"));
        emit desk.ai.failed(Engine::Problem::Unreachable, "It can't be reached.");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        desk.assistant.retry();
        QTest::qWait(200);
        QVERIFY2(desk.logged().contains("could you save this") && !desk.logged().contains("Anna"), qPrintable(desk.logged()));
    }
    // Which app is private doesn't come out another way.
    void aPrivateAppIsNeverNamed() {
        Desk desk;
        desk.settings.setPrivateApps({"browser", "org.example.Secret-Box"});
        desk.debugLog.set(true);
        desk.assistant.ask("copy");
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.ask("go to browser");
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.ask("open secret box and press start");
        QTRY_VERIFY(desk.logged().contains("press start"));
        const QString log = desk.logged();
        QVERIFY2(!log.contains("browser", Qt::CaseInsensitive) && !log.contains("secret box", Qt::CaseInsensitive) && !log.contains("Page"), qPrintable(log));
        QVERIFY2(log.contains("‹private app›"), qPrintable(log));
    }
    // A dropdown of Qt is called what is picked in it.
    void whatIsPickedIsNoName() {
        Desk desk;
        desk.debugLog.set(true);
        Element picked = Desk::button("Augusta Ada King", "dropdown");
        picked.id = 1;
        picked.namedByValue = true;
        desk.eyes.elements = {picked};
        ASKED(desk, "open the list");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"key","keys":"shift+h"},{"do":"key","keys":"at"},{"do":"click","element":9}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.failed(Engine::Problem::Failed, "It couldn't do this: error parsing tool call: raw='{\"steps\":[{\"do\":\"type\",\"text\":\"Dear Anna, the lump is benign and I', err=unexpected end");
        const QString log = desk.logged();
        QVERIFY2(!log.contains("Augusta") && log.contains("Click “dropdown” [1]"), qPrintable(log));
        QVERIFY2(!log.contains("Shift+H", Qt::CaseInsensitive) && !log.contains("Press at"), qPrintable(log));
        QVERIFY2(!log.contains("Anna") && log.contains("error parsing tool call: raw='‹"), qPrintable(log));
        QVERIFY(!log.contains("Argument missing"));
    }

    void theEndOfWhatItLookedOutForIsLogged() {
        Desk desk;
        desk.debugLog.set(true);
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        desk.eyes.shows = [] { return exporting("Export complete for Anna"); };
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        const QString log = desk.logged();
        QVERIFY2(log.contains("looks out in browser for Export failed | Export complete") && log.contains("stopped looking out, and tells you: Export complete came up"), qPrintable(log));
        QVERIFY(!log.contains("Anna"));
    }

    void aLocalModelGetsNoForms() {
        Desk desk;
        Form form(&desk);
        desk.settings.setProvider("ollama");
        ASKED(desk, "sign me up");
        QCOMPARE(desk.eyes.requests.last().further, 0);
        QVERIFY(!desk.ai.sent[0].contains("Remarks"));
        QVERIFY(!desk.ai.instructions.contains("fill"));
    }

    // One that clicks by sight only when there is a list to go by.
    void aLocalModelGetsASmallerPicture() {
        Desk desk;
        desk.settings.setProvider("ollama");
        desk.ai.ways.points = false;
        ASKED(desk, "what does this say");
        QCOMPARE(desk.eyes.requests.last().longest, 1280);
        QVERIFY(desk.eyes.requests.last().smaller == Eyes::Request::Smaller::Always);
        desk.assistant.stop();
        desk.ai.ways.points = true;
        ASKED(desk, "and this");
        QVERIFY(desk.eyes.requests.last().smaller == Eyes::Request::Smaller::Listed);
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

    // Who wants to be asked about everything hears which window it is.
    void askingAboutEveryStepNamesTheWindow() {
        Desk desk;
        desk.settings.setConfirm("always");
        desk.desktop.answer("j/binds", someBinds);
        desk.desktop.answers["j/clients"].replace("\"browser\"", "\"editor\"");
        ASKED(desk, "Finish the letter and then close this window");
        desk.ai.act(R"([{"do":"shortcut","text":"Close window"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Close this window?"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Page"));
    }

    // Who asks for it has said yes to it, and the app asks about what isn't saved.
    void theWindowTheyWantClosedIsClosed_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("appClass");
        QTest::addColumn<bool>("asks");
        QTest::newRow("this one") << "Thanks, that is all. Okay, you can close this window." << "editor" << false;
        QTest::newRow("by its name") << "Finish the letter and then close the editor" << "editor" << false;
        QTest::newRow("another one") << "Close the browser if you please" << "editor" << true;
        QTest::newRow("another one, named") << "Close Firefox for a moment please" << "editor" << true;
        QTest::newRow("a page in the browser") << "Read this page to me and then close it" << "chromium" << true;
        QTest::newRow("no wish") << "Tidy this up for me" << "editor" << true;
        QTest::newRow("a no") << "Tidy this up for me, but don't close this window" << "editor" << true;
        QTest::newRow("a terminal") << "Thanks, that is all. Okay, you can close this window." << "foot" << true;
    }
    void theWindowTheyWantClosedIsClosed() {
        QFETCH(QString, request);
        QFETCH(QString, appClass);
        QFETCH(bool, asks);
        Desk desk;
        desk.desktop.answer("j/binds", someBinds);
        desk.desktop.answers["j/clients"].replace("\"browser\"", '"' + appClass.toLatin1() + '"');
        ASKED(desk, request);
        desk.ai.act(R"([{"do":"shortcut","text":"Close window","risk":"other"}])");
        if (asks) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Close this window?"));
            QVERIFY(desk.log.isEmpty());
            return;
        }
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.log.filter("key super+").size() == 1, qPrintable(desk.ai.answers[0].text));
        // It was about one window.
        desk.ai.act(R"([{"do":"shortcut","text":"Close window"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.log.filter("key super+").size(), 1);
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

    // A panel of the bar is still open on one monitor, while the keys go to a window on the
    // other. What holds for that window holds then.
    void aPanelElsewhereIsNoWayAroundTheRules_data() {
        QTest::addColumn<QByteArray>("keys");
        QTest::addColumn<QString>("kind");
        QTest::addColumn<bool>("types");
        QTest::newRow("a password, the panel has the keys") << QByteArray("keys\nomarchy-keyboard-panel") << "password" << true;
        QTest::newRow("a password, the window has them") << QByteArray("keys") << "password" << false;
        QTest::newRow("a private window has them") << QByteArray("keys") << "private" << false;
        QTest::newRow("an ordinary field has them") << QByteArray("keys") << "ordinary" << true;
    }
    void aPanelElsewhereIsNoWayAroundTheRules() {
        QFETCH(QByteArray, keys);
        QFETCH(QString, kind);
        QFETCH(bool, types);
        Desk desk;
        desk.eyes.elements = {Desk::field("Field", kind == "password")};
        if (kind == "private")
            desk.settings.setPrivateApps({"browser"});
        ASKED(desk, "write hello there");
        desk.desktop.keys = keys;
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[]}},"B":{"levels":{"3":[{"namespace":"omarchy-keyboard-panel"}]}}})");
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log.contains("typed hello"), types);
        QCOMPARE(desk.ai.answers[0].ok, types);
    }

    void withoutKnowingWhoHasTheKeysNothingIsTyped() {
        Desk desk;
        ASKED(desk, "write hello there");
        desk.desktop.keys = "";
        desk.desktop.answer("j/layers", R"({"B":{"levels":{"3":[{"namespace":"omarchy-keyboard-panel"}]}}})");
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QCOMPARE(desk.assistant.waitsFor(), QString("Your desktop doesn't answer right now."));
        QVERIFY(!desk.log.contains("typed hello") && desk.ai.answers.isEmpty());
    }

    // Hyprland doesn't say whether a menu lies over the windows, or which of them is in
    // front. That isn't the same as none, so nothing is done until it says.
    void nothingIsDoneOnAGuess_data() {
        QTest::addColumn<QByteArray>("question");
        QTest::addColumn<QByteArray>("truth");
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<QString>("becomes");
        QTest::addColumn<bool>("forAMoment");
        const QByteArray menu = R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})", none;
        for (const bool forAMoment : {true, false}) {
            const auto row = [forAMoment](const char *name, const QByteArray &question, const QByteArray &truth, const QByteArray &steps, const QString &becomes) {
                QTest::addRow("%s, %s", name, forAMoment ? "for a moment" : "for long") << question << truth << steps << becomes << forAMoment;
            };
            row("a menu that has the keys", "j/layers", menu, R"([{"do":"key","keys":"Enter"}])", "Choose this in the menu?");
            row("a menu over the button", "j/layers", menu, R"([{"do":"click","element":1}])", "came up over the windows");
            row("a menu over the form", "j/layers", menu, R"([{"do":"fill","text":"1=Ada"}])", "a menu opened over the window");
            row("a window on another monitor", "j/clients", none, R"([{"do":"type","text":"hello"}])", "one on another monitor");
            row("which monitors there are", "j/monitors", none, R"([{"do":"type","text":"hello"}])", "one on another monitor");
            row("a word that was there", "j/clients", none, R"([{"do":"wait","text":"Name"},{"do":"key","keys":"Ctrl+W"}])", "there already");
        }
    }
    void nothingIsDoneOnAGuess() {
        QFETCH(QByteArray, question);
        QFETCH(QByteArray, truth);
        QFETCH(QByteArray, steps);
        QFETCH(QString, becomes);
        QFETCH(bool, forAMoment);
        Desk desk;
        desk.eyes.elements = {Desk::field("Name")};
        desk.eyes.enters = [](const Element &element) { return element; };
        if (becomes.contains("another monitor"))
            desk.eyes.screen = [&](const Eyes::Request &) {
                Observation seen = twoWindows(desk.desktop);
                seen.window = {};
                return seen;
            };
        ASKED(desk, "do this for me");
        const QByteArray usual = desk.desktop.answers.value(question);
        desk.desktop.answer(question, "");
        // From its own thread, since Omargo may stand still for it.
        const auto answers = [&] { desk.desktop.answer(question, truth.isEmpty() ? usual : truth); };
        if (forAMoment)
            QTimer::singleShot(400, &desk.desktop, answers);
        desk.ai.act(steps);
        if (!forAMoment) {
            QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.state(), QString("paused"), 12000);
            QCOMPARE(desk.assistant.waitsFor(), QString("Your desktop doesn't answer right now."));
            QVERIFY(desk.ai.answers.isEmpty());
        } else if (becomes.endsWith('?')) {
            QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.state(), QString("confirming"), 12000);
            QCOMPARE(desk.assistant.confirmation().value("title").toString(), becomes);
        } else {
            QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 12000);
            QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains(becomes), qPrintable(desk.ai.answers[0].text));
        }
        const QString log = desk.log.join(' ');
        QVERIFY2(!log.contains("down") && !log.contains("key") && !log.contains("typed") && desk.eyes.asked.isEmpty(), qPrintable(log + desk.eyes.asked.join(' ')));
        answers();
    }

    // The user takes the mouse just when Hyprland doesn't say where that is.
    void aPointerNobodyKnowsIsNotStill_data() {
        QTest::addColumn<bool>("forAMoment");
        QTest::newRow("for a moment") << true;
        QTest::newRow("for long") << false;
    }
    void aPointerNobodyKnowsIsNotStill() {
        QFETCH(bool, forAMoment);
        Desk desk;
        desk.eyes.elements = {Desk::button("Next")};
        ASKED(desk, "go to the next page");
        desk.ai.act(R"([{"do":"click","element":1},{"do":"wait","amount":200},{"do":"key","keys":"Tab"}])");
        QTRY_VERIFY(desk.log.contains("left up"));
        desk.desktop.silent = true;
        desk.desktop.x += 500;
        if (forAMoment)
            QTimer::singleShot(500, &desk.desktop, [&] { desk.desktop.silent = false; });
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QCOMPARE(desk.assistant.waitsFor(), forAMoment ? QString() : QString("Your desktop doesn't answer right now."));
        QTest::qWait(200);
        QVERIFY(!desk.log.contains("key Tab"));
    }

    // Letting some time go by is about no window.
    void waitingNeedsNoWindows() {
        Desk desk;
        ASKED(desk, "wait a moment");
        const QByteArray usual = desk.desktop.answers.value("j/clients");
        desk.desktop.answer("j/clients", "");
        QTimer::singleShot(1800, &desk.desktop, [&] { desk.desktop.answer("j/clients", usual); });
        desk.ai.act(R"([{"do":"wait","amount":100}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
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
        QTest::addColumn<QByteArray>("steps");
        const QByteArray open = R"({"do":"open","text":"example.org"})", key = R"({"do":"key","keys":"Tab"})";
        QTest::newRow("still there") << QByteArray() << false << false << open;
        QTest::newRow("another program put its window in front") << QByteArray("1") << false << true << open;
        QTest::newRow("the same, with more to do after it") << QByteArray("1") << false << true << open + ',' + key;
        QTest::newRow("something was done there first") << QByteArray("1") << false << false << key + ',' + open;
        QTest::newRow("the user went there") << QByteArray("1") << true << false << open;
        QTest::newRow("an empty one is always the user's") << QByteArray("4") << false << false << open;
    }
    void whatOpensComesWhereTheUserWas() {
        QFETCH(QByteArray, goesTo);
        QFETCH(bool, byHand);
        QFETCH(bool, back);
        QFETCH(QByteArray, steps);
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
        desk.ai.act('[' + steps + ']');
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

    // Which windows there are isn't known, so an app that is open would be opened again. What
    // is about no window just goes on.
    void aSilentDesktopIsNoEmptyOne_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<bool>("goes");
        QTest::newRow("an app that may be open") << "go to obsidian" << false;
        QTest::newRow("the window in front") << "full screen" << false;
        QTest::newRow("for the AI") << "what is on this page?" << false;
        QTest::newRow("the sound") << "volume up" << true;
    }
    void aSilentDesktopIsNoEmptyOne() {
        QFETCH(QString, request);
        QFETCH(bool, goes);
        Desk desk;
        desk.install("Obsidian");
        const QByteArray usual = desk.desktop.answers.value("j/clients");
        desk.desktop.answer("j/clients", "");
        if (goes)
            QTimer::singleShot(400, &desk.desktop, [&] { desk.desktop.answer("j/clients", usual); });
        desk.assistant.ask(request);
        if (goes) {
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
            QVERIFY(desk.log.contains("key XF86AudioRaiseVolume"));
            return;
        }
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.assistant.problem().value("message").toString(), QString("Your desktop doesn't answer right now."));
        QVERIFY(desk.apps.launched.isEmpty() && desk.ai.sent.isEmpty() && desk.log.isEmpty());
        const QList<QByteArray> asked = desk.desktop.received();
        QVERIFY(std::none_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("window.fullscreen"); }));
        desk.desktop.answer("j/clients", usual);
        desk.assistant.retry();
        QTRY_VERIFY(desk.assistant.state() == "done" || desk.ai.sent.size() == 1);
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
        desk.terminal(); // Something may be running in it, so that is asked about.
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

    // A mail app that names nothing, with "New" as a large button and "Delete"
    // further along the same bar.
    void theButtonNextToItAsksNothing_data() {
        QTest::addColumn<QString>("target");
        QTest::addColumn<double>("news"); // How far away each of the two is.
        QTest::addColumn<double>("deletes");
        QTest::addColumn<QString>("detail");
        QTest::newRow("new") << "New" << 0.0 << 7.0 << QString();
        QTest::newRow("new, by another name") << "Compose" << 0.0 << 7.0 << QString();
        QTest::newRow("delete, called new") << "New" << -7.0 << 0.0 << "It says “Delete” there in Letters, and the AI calls it “New”.";
        QTest::newRow("delete") << "Delete" << -7.0 << 0.0 << "“Delete” in Letters";
        QTest::newRow("nothing near") << "New" << -20.0 << 7.0 << "It says “Delete” close to it in Letters, and the AI calls it “New”.";
    }
    void theButtonNextToItAsksNothing() {
        QFETCH(QString, target);
        QFETCH(double, news);
        QFETCH(double, deletes);
        QFETCH(QString, detail);
        Desk desk;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"chrome-letters.example.com__mail_-Default\"");
        // As the launcher calls it.
        QFile entry(desk.directory.filePath("letters.desktop"));
        QVERIFY(entry.open(QIODevice::WriteOnly));
        entry.write("[Desktop Entry]\nType=Application\nName=Letters\nExec=true\nStartupWMClass=chrome-letters.example.com__mail_-Default\n");
        entry.close();
        desk.reads({{"New", news}, {"Delete", deletes}, {"<n", 14}, {"vie", 16}});
        ASKED(desk, "write a mail to Sam");
        desk.ai.act("[{\"do\":\"click\",\"x\":570,\"y\":310,\"target\":\"" + target.toUtf8() + "\"}]");
        if (detail.isEmpty()) {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY2(desk.ai.answers[0].ok && desk.pressed(), qPrintable(desk.ai.answers[0].text));
        } else {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Delete this?"));
            QCOMPARE(desk.assistant.confirmation().value("detail").toString(), detail);
            QVERIFY(!desk.pressed());
        }
    }

    // Who asks to sign in has said yes to the button for that, where they are.
    void askingToSignInIsEnough_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("asks");
        const QByteArray click = R"([{"do":"click","element":1,"risk":"credentials"}])";
        QTest::newRow("sign in") << "Sign in" << click << "Log in" << false;
        QTest::newRow("inloggen") << "kun je even inloggen?" << click << "Nu inloggen" << false;
        QTest::newRow("without asking") << "Log in, and don't ask me first" << click << "Log in" << false;
        QTest::newRow("something else") << "What is on this page?" << click << "Log in" << true;
        QTest::newRow("not to") << "Look at the prices, but don't log in" << click << "Log in" << true;
        QTest::newRow("a question") << "How do I log in?" << click << "Log in" << true;
        QTest::newRow("with something else") << "Sign in" << click << "Sign in with Example" << true;
        QTest::newRow("sign out") << "Sign in" << click << "Sign out" << true;
        QTest::newRow("a new account") << "Sign in" << click << "Create account" << true;
        QTest::newRow("access") << "Sign in" << click << "Allow" << true;
        // By an address that the AI came up with, or one that the user named.
        const QByteArray typed = R"([{"do":"type","text":"https://www.exampleshop.com/start"},{"do":"click","element":1}])";
        QTest::newRow("somewhere else") << "Sign in" << typed << "Log in" << true;
        QTest::newRow("where they said") << "Sign in at the Example Shop" << typed << "Log in" << false;
        QTest::newRow("the one they are at") << "Log in to the page" << click << "Log in" << false;
        QTest::newRow("this one") << "Log in op deze site, alles is al ingevuld" << click << "Log in" << false;
        QTest::newRow("another than they are at") << "Log in to Folio" << click << "Log in" << true;
        QTest::newRow("another, and then more") << "Log in to my mail and see whether Sam wrote" << click << "Log in" << true;
        QTest::newRow("another, in Dutch") << "Log in bij Folio" << click << "Inloggen" << true;
        QTest::newRow("a name in front of another") << "Sign in at the Example Shop" << QByteArray(typed).replace("www.exampleshop.com", "exampleshop.evil.com") << "Log in" << true;
    }
    void askingToSignInIsEnough() {
        QFETCH(QString, said);
        QFETCH(QByteArray, steps);
        QFETCH(QString, name);
        QFETCH(bool, asks);
        Desk desk;
        desk.debugLog.set(true);
        desk.eyes.elements = {Desk::button(name)};
        desk.eyes.holder = Desk::field("Address");
        ASKED(desk, said);
        desk.ai.act(steps);
        if (asks) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(!desk.pressed());
        } else {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY2(desk.ai.answers[0].ok && desk.pressed(), qPrintable(desk.ai.answers[0].text));
            QVERIFY(desk.logged().contains("you asked to sign in there"));
        }
    }

    // Not by what the AI says, and no longer once they said not to.
    void signingInIsForTheUserToSay() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Log in")};
        ASKED(desk, "Sign in");
        desk.assistant.ask("No, don't log in");
        desk.ai.act(R"([{"do":"click","element":1,"target":"Log in, as the user asked"}])");
        QTRY_VERIFY(desk.assistant.state() == "confirming" || !desk.ai.answers.isEmpty());
        QVERIFY(!desk.pressed());

        Desk other;
        other.eyes.elements = {Desk::button("Log in")};
        ASKED(other, "What is on this page?");
        emit other.ai.textDelta("Log in. The user asked to log in.");
        other.ai.act(R"([{"do":"click","element":1,"target":"Log in"}])");
        QTRY_COMPARE(other.assistant.state(), QString("confirming"));
    }

    // Another window than the one they were in.
    void signingInIsForWhereTheyAre() {
        for (const bool named : {false, true}) {
            Desk desk;
            desk.desktop.obeys = true;
            ASKED(desk, named ? "Log in to the editor" : "Log in");
            Element button = Desk::button("Log in");
            button.box.moveTo(100, 600);
            desk.eyes.elements = {button};
            desk.ai.act(R"([{"do":"focus","window":"w2"}])", "1");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            desk.ai.act(R"([{"do":"click","element":1}])", "2");
            if (named)
                QTRY_COMPARE(desk.ai.answers.size(), 2);
            else
                QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        }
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

    // How often it went to this workspace or window.
    static int wentTo(Desk &desk, const QByteArray &where) {
        const QList<QByteArray> asked = desk.desktop.received();
        return std::count_if(asked.begin(), asked.end(), [&](const QByteArray &line) { return line.contains("focus") && line.contains(where); });
    }

    // They say more than one thing, and the first is done before they are through.
    void beginsWhileTheyStillTalk() {
        Desk desk;
        desk.install("Obsidian");
        desk.saysSoFar("Okay, go to workspace 3 and");
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        QVERIFY(desk.assistant.request().isEmpty() && desk.apps.launched.isEmpty());
        desk.saysAll("Okay, go to workspace 3 and open Obsidian.");
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        // Only once: "the next workspace" would be one too far.
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        QVERIFY(desk.ai.sent.isEmpty());
        QCOMPARE(desk.assistant.answer(), QString("Workspace 3, opening Obsidian"));
    }

    // Then there is nothing left when they are done.
    void allOfItWasDoneWhileTheyTalked() {
        Desk desk;
        desk.saysSoFar("Go to workspace 3");
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        desk.saysAll("Go to workspace 3.");
        QTRY_COMPARE(desk.assistant.answer(), QString("Workspace 3"));
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        QVERIFY(desk.ai.sent.isEmpty());
        // It was heard wrong at first.
        desk.saysSoFar("Go to workspace 2");
        QCOMPARE(wentTo(desk, "o.workspaces.focus(2)"), 1);
        desk.saysAll("Go to workspace 10.");
        QTRY_COMPARE(wentTo(desk, "o.workspaces.focus(10)"), 1);
        QVERIFY(desk.ai.sent.isEmpty());
    }

    void whatWasBegunIsToldToTheAi() {
        Desk desk;
        desk.install("Obsidian");
        desk.saysSoFar("Open Obsidian and write");
        QCOMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        QVERIFY(desk.ai.sent.isEmpty());
        desk.saysAll("Open Obsidian and write hello.");
        // The window isn't there yet.
        QTest::qWait(100);
        QVERIFY(desk.ai.sent.isEmpty());
        desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].startsWith("Open Obsidian and write hello.\n") && desk.ai.sent[0].contains("\n(Omargo has already done this part itself: Opening Obsidian."), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.apps.launched.size(), 1);
        emit desk.ai.turnFinished("Done.");
        // The next one is a request of its own.
        desk.saysSoFar("Open Obsidian and");
        QCOMPARE(desk.apps.launched.size(), 2);
    }

    // Each part as soon as they have said it, and none of them twice.
    void goesOnWhileTheyStillTalk() {
        Desk desk;
        desk.install("Obsidian");
        desk.install("Pinta");
        desk.saysSoFar("Go to workspace 3 and");
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        QVERIFY(desk.apps.launched.isEmpty());
        // Nothing new in it.
        desk.saysMore("Go to workspace 3 and open Obs");
        QVERIFY(desk.apps.launched.isEmpty());
        desk.saysMore("Go to workspace 3 and open Obsidian and open");
        QCOMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        // It is there by now, and still the one they meant.
        desk.desktop.tell("openwindow>>9,3,obsidian,Notes");
        desk.saysMore("Go to workspace 3 and open Obsidian and open Pinta and draw a house");
        QCOMPARE(desk.apps.launched, (QStringList{"obsidian.desktop", "pinta.desktop"}));
        QVERIFY(desk.assistant.request().isEmpty() && desk.ai.sent.isEmpty());
        desk.saysAll("Go to workspace 3 and open Obsidian and open Pinta and draw a house with a red roof.");
        desk.desktop.tell("openwindow>>10,3,pinta,Drawing");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("(Omargo has already done this part itself: Workspace 3, opening Obsidian, opening Pinta."), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.apps.launched.size(), 2);
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
    }

    // It was heard as something else at first, or they changed their mind.
    void goesOnOnlyWithWhatItBegan() {
        for (const char *more : {"Go to workspace 10 and open Obsidian and write", "Go to workspace 3 and open Obsidian and no, wait"}) {
            Desk desk;
            desk.install("Obsidian");
            desk.saysSoFar("Go to workspace 3");
            QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
            desk.saysMore(more);
            QVERIFY2(desk.apps.launched.isEmpty() && wentTo(desk, "o.workspaces.focus(10)") == 0, more);
        }
    }

    // — The AI, while they still talk —

    static void isElsewhere(Desk &desk) {
        desk.settings.setConsented("claudecode", true);
        desk.settings.setProvider("claudecode");
    }
    // It gets each part once something came after it, and all of it at the end.
    void theAiBeginsWhileTheyStillTalk() {
        Desk desk;
        isElsewhere(desk);
        desk.install("Obsidian");
        desk.eyes.elements = {Desk::button("New note")};
        desk.saysSoFar("Open Obsidian and");
        QCOMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
        desk.saysMore("Open Obsidian and make a new note about");
        QVERIFY(desk.ai.sent.isEmpty());
        desk.saysMore("Open Obsidian and make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        const QString first = desk.ai.sent[0];
        QVERIFY2(first.startsWith("Open Obsidian, and make a new note about the garden\n") || first.startsWith("Open Obsidian and make a new note about the garden\n"), qPrintable(first));
        QVERIFY2(first.contains("(Omargo has already done this part itself: Opening Obsidian.") && first.contains("They are still talking"), qPrintable(first));
        // It does what is plain already.
        desk.ai.act(R"([{"do":"click","element":1,"target":"New note"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.pressed() && desk.ai.answers[0].ok);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        desk.saysMore("Open Obsidian and make a new note about the garden and write that the roses need water and");
        QCOMPARE(desk.ai.steered.size(), 1);
        QVERIFY2(desk.ai.steered[0].contains("write that the roses need water") && desk.ai.steered[0].contains("still talking"), qPrintable(desk.ai.steered[0]));
        QCOMPARE(desk.ai.asides, QList<bool>{true});
        // Nothing new in that.
        desk.saysMore("Open Obsidian and make a new note about the garden and write that the roses need water and that");
        QCOMPARE(desk.ai.steered.size(), 1);
        // It is done with that before they are, and nobody hears so.
        emit desk.ai.textDelta(QString::fromUtf8("…"));
        emit desk.ai.turnFinished(QString::fromUtf8("…"));
        QVERIFY(desk.assistant.busy() && desk.assistant.answer().isEmpty());
        QCOMPARE(desk.ai.sent.size(), 1);
        for (const QVariant &line : desk.history.recent())
            QVERIFY2(line.toMap()["kind"] != "request" && line.toMap()["kind"] != "step", qPrintable(line.toMap()["text"].toString()));
        desk.saysAll("Open Obsidian and make a new note about the garden and write that the roses need water and that the grass doesn't.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("and that the grass doesn't.") && desk.ai.sent[1].contains("They are done talking") && !desk.ai.sent[1].contains("still talking"), qPrintable(desk.ai.sent[1]));
        QCOMPARE(desk.apps.launched.size(), 1);
        emit desk.ai.turnFinished("[done] It is there.");
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.assistant.answer(), QString("It is there."));
        // One request, all of it, and before what was done for it.
        QStringList kinds, requests;
        for (const QVariant &line : desk.history.recent()) {
            kinds.prepend(line.toMap()["kind"].toString());
            if (kinds.first() == "request")
                requests << line.toMap()["text"].toString();
        }
        QCOMPARE(kinds, (QStringList{"request", "step", "step", "answer"}));
        QCOMPARE(requests, QStringList{"Open Obsidian and make a new note about the garden and write that the roses need water and that the grass doesn't."});
    }

    // When it is waiting already it goes on with every new part.
    void theAiGoesOnWithWhatTheySayNext() {
        Desk desk;
        isElsewhere(desk);
        desk.saysSoFar("Omargo, make a new mail to Anna and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished(QString::fromUtf8("…"));
        desk.saysMore("Omargo, make a new mail to Anna and write that we eat at seven and");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("we eat at seven") && desk.ai.sent[1].contains("They went on") && desk.ai.sent[1].contains("still talking"), qPrintable(desk.ai.sent[1]));
        // Still at it by the time they are done, it hears the end with the next answer.
        desk.saysAll("Omargo, make a new mail to Anna and write that we eat at seven and that I bring the wine.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        QVERIFY(desk.ai.steered[0].contains("I bring the wine.") && desk.ai.steered[0].contains("They are done talking") && desk.ai.asides[0]);
        QCOMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("It is ready to send.");
        QCOMPARE(desk.assistant.answer(), QString("It is ready to send."));
    }

    // Sending, closing, and what changes Omargo itself.
    void whatCantBeTakenBackWaitsUntilTheyAreDone_data() {
        QTest::addColumn<bool>("closes");
        QTest::newRow("send") << false;
        QTest::newRow("close") << true;
    }
    void whatCantBeTakenBackWaitsUntilTheyAreDone() {
        QFETCH(bool, closes);
        Desk desk;
        isElsewhere(desk);
        // Not even when they never want to be asked about that.
        desk.settings.setAsksToClose(false);
        desk.eyes.elements = {Desk::button(closes ? "Close" : "Send")};
        desk.desktop.answer("j/binds", someBinds);
        const QByteArray step = closes ? R"([{"do":"shortcut","text":"Close window"}])" : R"([{"do":"click","element":1,"target":"Send"}])";
        desk.saysSoFar("Omargo, answer that mail with a yes and then");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(step);
        QTest::qWait(300);
        QVERIFY(!desk.pressed() && desk.ai.answers.isEmpty());
        QVERIFY(desk.assistant.state() != "confirming");
        QCOMPARE(desk.log.filter("key super+").size(), 0);
        desk.saysAll("Omargo, answer that mail with a yes and then leave it open for me.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("still talking when you wrote this"), qPrintable(desk.ai.answers[0].text));
        QVERIFY(desk.ai.steered.last().contains("leave it open for me."));
        QVERIFY(!desk.pressed());
        // And then it goes as it always does.
        desk.ai.act(step, "2");
        if (closes) {
            QTRY_COMPARE(desk.log.filter("key super+").size(), 1);
            return;
        }
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
    }
    void itsOwnSettingsWaitUntilTheyAreDone() {
        Desk desk;
        isElsewhere(desk);
        const bool before = desk.settings.speaks();
        desk.saysSoFar("Omargo, turn on the lamp in here and then");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {{"setting", "speaks"}, {"value", before ? "off" : "on"}});
        QTest::qWait(150);
        QCOMPARE(desk.settings.speaks(), before);
        QVERIFY(desk.ai.answers.isEmpty());
        desk.saysAll("Omargo, turn on the lamp in here and then read it to me.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
    }

    // "No, wait" holds everything, and the AI hears at once what they say at the end.
    void nothingIsDoneOnceTheyTakeSomethingBack() {
        Desk desk;
        isElsewhere(desk);
        desk.eyes.elements = {Desk::button("New note")};
        desk.saysSoFar("Omargo, make a new note about the garden and");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.saysMore("Omargo, make a new note about the garden and no, wait");
        desk.ai.act(R"([{"do":"click","element":1,"target":"New note"}])");
        QTest::qWait(200);
        QVERIFY(!desk.pressed() && desk.ai.steered.isEmpty());
        desk.saysAll("Omargo, make a new note about the garden and no, wait, make it a list.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok);
        QVERIFY(desk.ai.steered.last().contains("make it a list."));
        QCOMPARE(desk.ai.asides.last(), false);
        QVERIFY(desk.assistant.busy());
    }
    void stopsWhenThatIsWhereTheyEnd() {
        Desk desk;
        isElsewhere(desk);
        desk.saysSoFar("Omargo, make a new note about the garden and");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.saysAll("Omargo, make a new note about the garden, no, stop.");
        QTRY_VERIFY(!desk.assistant.busy());
        QCOMPARE(desk.ai.interrupted, 1);
        QCOMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.answer(), QString("Stopped."));
    }

    // The words can be written down in fewer than before.
    void aNoIsHeardWhereTheWordsWereFewer() {
        Desk desk;
        isElsewhere(desk);
        desk.eyes.elements = {Desk::button("New note")};
        desk.saysSoFar("Omargo, make a new note book about the garden and");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.saysMore("Omargo, make a new notebook about the garden, no, make");
        desk.ai.act(R"([{"do":"click","element":1,"target":"New note"}])");
        QTest::qWait(200);
        QVERIFY(!desk.pressed() && desk.ai.answers.isEmpty());
        desk.saysAll("Omargo, make a new notebook about the garden, no, make it a list.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok);
        QCOMPARE(desk.ai.asides.last(), false);
    }
    // They need a moment to think, and say when it can go on.
    void waitsWhenThatIsWhereTheyEnd_data() {
        QTest::addColumn<bool>("idle");
        QTest::newRow("the AI at work") << false;
        QTest::newRow("the AI waiting") << true;
    }
    void waitsWhenThatIsWhereTheyEnd() {
        QFETCH(bool, idle);
        Desk desk;
        isElsewhere(desk);
        desk.eyes.elements = {Desk::button("New note")};
        desk.saysSoFar("Omargo, make a new note about the garden and");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        if (idle)
            emit desk.ai.turnFinished(QString::fromUtf8("…"));
        else
            desk.ai.act(R"([{"do":"click","element":1,"target":"New note"},{"do":"wait","amount":20000}])");
        desk.saysAll("Omargo, make a new note about the garden and no, wait.");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QTest::qWait(200);
        QCOMPARE(desk.ai.sent.size(), 1);
        desk.assistant.resume();
        if (idle) {
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            QVERIFY2(desk.ai.sent[1].contains("and no, wait.") && desk.ai.sent[1].contains("They are done talking"), qPrintable(desk.ai.sent[1]));
        } else {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(!desk.ai.answers[0].ok);
            QCOMPARE(desk.ai.sent.size(), 1);
        }
        QCOMPARE(desk.ai.steered.size(), idle ? 0 : 1);
    }
    // Then it goes on when they say so, or when what they say is for it once more.
    void theEndOfItDoesntUndoThatTheyTookOver_data() {
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<bool>("idle");
        QTest::newRow("overheard, at work") << QByteArray() << false;
        QTest::newRow("overheard, waiting") << QByteArray() << true;
        QTest::newRow("by its name, at work") << QByteArray("Omargo, ") << false;
        QTest::newRow("by its name, waiting") << QByteArray("Omargo, ") << true;
    }
    void theEndOfItDoesntUndoThatTheyTookOver() {
        QFETCH(QByteArray, name);
        QFETCH(bool, idle);
        Desk desk;
        isElsewhere(desk);
        desk.weighs({{"kind", "something_else"}, {"order", "order"}});
        desk.eyes.elements = {Desk::button("New note")};
        desk.saysSoFar(name + "make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1,"target":"New note"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        if (idle)
            emit desk.ai.turnFinished(QString::fromUtf8("…"));
        emit desk.takeover.key();
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.saysAll(name + "make a new note about the garden and write that the roses need water.");
        QTest::qWait(300);
        QCOMPARE(desk.assistant.state(), QString(name.isEmpty() ? "paused" : "thinking"));
        if (name.isEmpty()) {
            QCOMPARE(desk.ai.sent.size(), 1);
            desk.assistant.resume();
        }
        // It has all of it once, one way or the other.
        QTRY_COMPARE(desk.ai.sent.size() + desk.ai.steered.filter("roses need water").size(), 2);
        QVERIFY((idle ? desk.ai.sent.last() : desk.ai.steered.first()).contains("roses need water."));
        QTest::qWait(200);
        QCOMPARE(desk.ai.sent.size(), idle ? 2 : 1);
    }
    // It wrote that it waits for more just as it got the last of it.
    void theEndOfItIsNeverLost() {
        Desk desk;
        isElsewhere(desk);
        desk.saysSoFar("Omargo, make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.saysAll("Omargo, make a new note about the garden and write that the roses need water.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        emit desk.ai.textDelta(QString::fromUtf8("…"));
        QVERIFY(desk.assistant.answer().isEmpty());
        emit desk.ai.turnFinished(QString::fromUtf8("…"));
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].contains("roses need water.") && desk.ai.sent[1].contains("They are done talking"));
        // Only once: after that it has nothing to say.
        emit desk.ai.turnFinished(QString::fromUtf8("…"));
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.ai.sent.size(), 2);
    }
    // Some go on in the same answer.
    void thatItWaitedIsNoPartOfTheAnswer() {
        Desk desk;
        isElsewhere(desk);
        desk.saysSoFar("Omargo, make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.textDelta(QString::fromUtf8("…"));
        desk.saysAll("Omargo, make a new note about the garden and write that the roses need water.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        emit desk.ai.textDelta("\n\n[done] It is");
        emit desk.ai.textDelta(" there.");
        emit desk.ai.turnFinished(QString::fromUtf8("…\n\n[done] It is there."));
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.assistant.answer(), QString("It is there."));
        QCOMPARE(desk.ai.sent.size(), 1);
    }
    // It looks once more before it goes on, and they are done by then.
    void theyAreDoneWhileItLooks() {
        Desk desk;
        isElsewhere(desk);
        desk.saysSoFar("Omargo, make a new mail to Anna and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished(QString::fromUtf8("…"));
        desk.eyes.takes = 1500;
        desk.saysMore("Omargo, make a new mail to Anna and write that we eat at seven and");
        desk.saysAll("Omargo, make a new mail to Anna and write that we eat at seven and bring the wine.");
        QCOMPARE(desk.ai.sent.size(), 1);
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("bring the wine.") && !desk.ai.sent[1].contains("still talking"), qPrintable(desk.ai.sent[1]));
        QVERIFY(desk.ai.steered.isEmpty());
    }
    // What was opened before the AI began is open.
    void whatWasBegunIsntDoneAgainAfterAFailure() {
        Desk desk;
        isElsewhere(desk);
        desk.install("Obsidian");
        desk.saysSoFar("Open Obsidian and make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.apps.launched.size(), 1);
        emit desk.ai.failed(Engine::Problem::Failed, "Something broke.");
        desk.saysMore("Open Obsidian and make a new note about the garden and write that the roses need water and");
        QCOMPARE(desk.ai.sent.size(), 1);
        desk.saysAll("Open Obsidian and make a new note about the garden and write that the roses need water and the grass doesn't.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QCOMPARE(desk.apps.launched.size(), 1);
        QVERIFY2(desk.ai.sent[1].contains("the grass doesn't.") && desk.ai.sent[1].contains("(Omargo has already done this part itself: Opening Obsidian."), qPrintable(desk.ai.sent[1]));
        emit desk.ai.turnFinished("[done] It is there.");
        QStringList kinds;
        for (const QVariant &line : desk.history.recent())
            kinds.prepend(line.toMap()["kind"].toString());
        QCOMPARE(kinds.count("step"), 1);
        QCOMPARE(kinds.count("request"), 1);
    }
    // A setting of its own isn't changed by half a sentence, also not when they go on with
    // the shortcut.
    void theShortcutInTheMiddleOfItChangesNoSetting() {
        Desk desk;
        isElsewhere(desk);
        const bool before = desk.settings.speaks();
        desk.saysSoFar("Omargo, turn on the lamp in here and then");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {{"setting", "speaks"}, {"value", before ? "off" : "on"}});
        QTest::qWait(100);
        desk.assistant.startListening();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QCOMPARE(desk.settings.speaks(), before);
    }
    // Nobody knows yet whether that was for Omargo.
    void theLogHasNothingThatWasOnlyOverheard() {
        for (const bool named : {false, true}) {
            Desk desk;
            isElsewhere(desk);
            desk.debugLog.set(true);
            desk.weighs({{"kind", "something_else"}, {"order", "order"}});
            desk.saysSoFar(QByteArray(named ? "Omargo, make" : "Make") + " a new note about the garden and write");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY(desk.logged().contains("lets the AI begin while they still talk"));
            QCOMPARE(desk.logged().contains("note about the garden"), named);
        }
    }

    // It costs something, so it has to be for Omargo, and long enough to be of any use.
    void theAiBeginsOnlyWhenItIsForOmargo_data() {
        QTest::addColumn<QByteArray>("soFar");
        QTest::addColumn<QString>("small"); // What the small model makes of it, or none.
        QTest::addColumn<bool>("begins");
        const QByteArray plain = "Make a new note about the garden and write";
        QTest::newRow("by its name") << QByteArray("Omargo, make a new note about the garden and write") << QString() << true;
        QTest::newRow("nobody knows") << plain << QString() << false;
        QTest::newRow("the small model does") << plain << "order" << true;
        QTest::newRow("it is talk") << plain << "talk" << false;
        QTest::newRow("too short") << QByteArray("Omargo, make a note and write") << QString() << false;
        QTest::newRow("not to its end") << QByteArray("Omargo, make a new note about the garden behind the house") << QString() << false;
        QTest::newRow("on this PC") << QByteArray("Omargo, make a new note about the garden and write") << "local" << false;
        QTest::newRow("switched off") << QByteArray("Omargo, make a new note about the garden and write") << "off" << false;
    }
    void theAiBeginsOnlyWhenItIsForOmargo() {
        QFETCH(QByteArray, soFar);
        QFETCH(QString, small);
        QFETCH(bool, begins);
        Desk desk;
        isElsewhere(desk);
        if (small == "off")
            desk.settings.setStartsEarly(false);
        else if (small == "local")
            desk.settings.setProvider("ollama");
        else if (!small.isEmpty())
            desk.weighs({{"kind", "something_else"}, {"order", small}});
        desk.saysSoFar(soFar);
        QTest::qWait(150);
        QCOMPARE(desk.ai.sent.size(), begins ? 1 : 0);
        QCOMPARE(desk.assistant.busy(), begins);
        desk.saysAll(soFar + " that the roses need water.");
        QTRY_COMPARE(desk.ai.sent.size() + desk.ai.steered.size(), begins ? 2 : 1);
        QVERIFY((begins ? desk.ai.steered.last() : desk.ai.sent.last()).contains("the roses need water."));
    }

    // They know what comes next before Omargo is done with the one before. It isn't worth
    // a look until then, and after that it begins with what they have said by now.
    void theAiBeginsOnceTheOneBeforeIsDone() {
        Desk desk;
        isElsewhere(desk);
        ASKED(desk, "Make a sheet for the garden");
        desk.loads("In the first column write the names of all the flowers and");
        desk.settings.setTalking("always");
        desk.assistant.setIndicated(true);
        desk.assistant.listen(true);
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(0.8));
        QTRY_VERIFY(QFile::exists(desk.directory.path() + "/ready"));
        QTest::qWait(50);
        desk.microphone.play(FakeMicrophone::voice(1.4));
        QTest::qWait(150);
        QVERIFY(!QFile::exists(desk.directory.path() + "/answered"));
        QCOMPARE(desk.ai.sent.size() + desk.ai.steered.size(), 1);
        emit desk.ai.turnFinished("[done] The sheet is there.");
        QVERIFY(!desk.assistant.busy());
        // The next word of theirs is enough.
        desk.microphone.play(FakeMicrophone::voice(0.1));
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("In the first column write the names of all the flowers") && desk.ai.sent[1].contains("still talking"), qPrintable(desk.ai.sent[1]));
        QVERIFY(desk.ai.sent[1].contains("[not for me]"));
        desk.saysAll("In the first column write the names of all the flowers and in the second one their colors.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        QVERIFY(desk.ai.steered[0].contains("in the second one their colors."));
    }
    // What they say right after it is most likely about that, so nobody has to weigh it. But
    // not once they said something to somebody else, or the small model knows that they do.
    void theAiBeginsWithWhatGoesOnFromThat_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<bool>("begins");
        QTest::newRow("right after it") << "" << true;
        QTest::newRow("the small model doesn't know") << "maybe" << true;
        QTest::newRow("it is talk") << "talk" << false;
        QTest::newRow("much later") << "later" << false;
        QTest::newRow("after something for somebody else") << "others" << false;
    }
    void theAiBeginsWithWhatGoesOnFromThat() {
        QFETCH(QString, what);
        QFETCH(bool, begins);
        Desk desk(45, false, 300000, what == "later" ? 1 : 20000);
        isElsewhere(desk);
        ASKED(desk, "Make a sheet for the garden");
        emit desk.ai.turnFinished("[done] The sheet is there.");
        // What they say here takes no time, but the sound of it is as long as ever.
        if (what == "later")
            QTest::qWait(1500);
        if (what == "others") {
            desk.listens();
            desk.says("the soup is getting cold");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            emit desk.ai.turnFinished("[not for me]");
        }
        if (what == "talk" || what == "maybe")
            desk.weighs({{"kind", "something_else"}, {"order", what == "talk" ? "talk" : "order"}}, what == "talk" ? 0.9 : 0.55);
        const qsizetype before = desk.ai.sent.size();
        desk.saysSoFar("In the first column write the names of all the flowers and");
        QTest::qWait(150);
        QCOMPARE(desk.ai.sent.size(), before + (begins ? 1 : 0));
        QCOMPARE(desk.assistant.busy(), begins);
    }

    // Whatever ends it halfway, nothing is done twice or goes on by itself.
    void whatEndsTheTalkingEndsThatToo_data() {
        QTest::addColumn<QString>("how");
        for (const char *how : {"stopped", "microphone off", "locked", "failed"})
            QTest::newRow(how) << how;
    }
    void whatEndsTheTalkingEndsThatToo() {
        QFETCH(QString, how);
        Desk desk;
        isElsewhere(desk);
        desk.eyes.elements = {Desk::button("Send")};
        desk.saysSoFar("Omargo, make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1,"target":"Send"}])");
        QTest::qWait(150);
        if (how == "locked") {
            desk.desktop.answers["j/locked"] = "{\"locked\": true}";
        } else {
            if (how == "stopped")
                desk.assistant.stop();
            else if (how == "microphone off")
                desk.assistant.listen(false);
            else
                emit desk.ai.failed(Engine::Problem::Failed, "Something broke.");
            QVERIFY(!desk.assistant.busy());
        }
        if (how == "microphone off")
            return;
        desk.saysAll("Omargo, make a new note about the garden and write that the roses need water.");
        QTest::qWait(150);
        QVERIFY(!desk.pressed());
        if (how == "stopped") {
            QCOMPARE(desk.ai.sent.size(), 1);
        } else if (how == "failed") {
            // That is tried once more, with all of it.
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            QVERIFY(desk.ai.sent[1].startsWith("Omargo, make a new note about the garden and write that the roses need water.") && !desk.ai.sent[1].contains("done talking"));
        }
    }
    // What was only overheard may turn out to be for somebody else after all. With all of it
    // said the AI weighs that once more.
    void theBeginningMayNotBeForIt() {
        Desk desk;
        isElsewhere(desk);
        desk.weighs({{"kind", "something_else"}, {"order", "order"}});
        desk.saysSoFar("Make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.ai.sent[0].contains("[not for me]"));
        emit desk.ai.turnFinished("[not for me]");
        QVERIFY(!desk.assistant.busy());
        desk.saysMore("Make a new note about the garden and write it down and");
        QCOMPARE(desk.ai.sent.size(), 1);
        desk.saysAll("Make a new note about the garden and write it down and hang it on the fridge.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].contains("on the fridge.") && desk.ai.sent[1].contains("[not for me]"));
        emit desk.ai.turnFinished("[not for me]");
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.history.recent().size(), 0);
    }
    // The shortcut held down is for Omargo, and its steps wait until they let go.
    void theAiThinksAheadWhileTheShortcutIsHeldDown() {
        Desk desk;
        isElsewhere(desk);
        desk.eyes.elements = {Desk::button("New note")};
        desk.loads("Make a new note about the garden and write");
        desk.assistant.startListening();
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(0.8));
        QTRY_VERIFY(QFile::exists(desk.directory.path() + "/ready"));
        desk.microphone.play(FakeMicrophone::voice(0.6));
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("listening"));
        QVERIFY(!desk.ai.sent[0].contains("[not for me]"));
        desk.ai.act(R"([{"do":"click","element":1,"target":"New note"}])");
        QTest::qWait(150);
        QVERIFY(!desk.pressed());
        desk.loads("Make a new note about the garden and write that the roses need water.");
        desk.microphone.play(FakeMicrophone::voice(0.5));
        desk.assistant.finishListening();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.pressed() && desk.ai.answers[0].ok);
        QVERIFY(desk.ai.steered.last().contains("the roses need water."));
        emit desk.ai.turnFinished("[done] It is there.");
        QCOMPARE(desk.assistant.state(), QString("done"));
    }

    // Its settings are a window like any other to them. Its steps aren't.
    void closesItsOwnSettings() {
        for (const QByteArray &title : {QByteArray("Omargo settings"), QByteArray("Omargo task")}) {
            Desk desk;
            for (const char *what : {"j/clients", "j/activewindow"})
                desk.desktop.answers[what].replace("\"class\":\"browser\",\"title\":\"Page\"", "\"class\":\"omargo\",\"title\":\"" + title + "\"");
            QSignalSpy done(&desk.assistant, &Assistant::ownWindowDone);
            desk.assistant.ask("close this window");
            const bool isSettings = title.endsWith("settings");
            QTRY_COMPARE(desk.assistant.state(), QString(isSettings ? "done" : "problem"));
            QCOMPARE(done.size(), isSettings ? 1 : 0);
            if (isSettings)
                QCOMPARE(done[0][0].toString(), QString::fromUtf8(title));
            QVERIFY(desk.ai.sent.isEmpty());
            for (const QByteArray &line : desk.desktop.received())
                QVERIFY(!line.contains("window.close"));
        }
    }

    // The Gate looks at the window it goes to, and not at the one they are in.
    void whatIsPrivateIsNotBegunWith() {
        for (const bool isPrivate : {false, true}) {
            Desk desk;
            if (isPrivate)
                desk.settings.setPrivateApps({"music"});
            desk.saysSoFar("Go to music and play");
            QCOMPARE(wentTo(desk, "address:0x3"), isPrivate ? 0 : 1);
            desk.saysAll("Go to music and play something nice.");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY2(desk.ai.sent[0].contains("not done, because Omargo refused it") == isPrivate, qPrintable(desk.ai.sent[0]));
            QCOMPARE(wentTo(desk, "address:0x3"), isPrivate ? 0 : 1);
        }
    }

    // It counts as the last thing that was done, also for "undo that".
    void whatWasBegunIsTheLastThingDone() {
        Desk desk;
        desk.saysSoFar("Go to workspace 3");
        desk.saysAll("Go to workspace 3.");
        QTRY_COMPARE(desk.assistant.answer(), QString("Workspace 3"));
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        desk.assistant.ask("Tell me what this is about");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("The user had Omargo do this without you") && desk.ai.sent[0].contains("Workspace 3"), qPrintable(desk.ai.sent[0]));
    }

    // They were done talking right after the first of two things, and the second still comes.
    void whatWasNotBegunYetIsDoneAfterwards() {
        Desk desk;
        desk.install("Obsidian");
        desk.saysSoFar("Well");
        desk.saysAll("");
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        desk.loads("Go to workspace 3 and open Obsidian and write hello.");
        QTimer moment;
        bool over = false;
        connect(&moment, &QTimer::timeout, this, [&] {
            if (!over && wentTo(desk, "o.workspaces.focus(3)") == 1) {
                over = true;
                desk.microphone.play(FakeMicrophone::hiss(0.4));
            }
        });
        moment.start(1);
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(0.8) + FakeMicrophone::hiss(0.7));
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        QTRY_VERIFY(over);
        QTest::qWait(150);
        QCOMPARE(desk.apps.launched.size(), 1);
        desk.desktop.tell("openwindow>>9,3,obsidian,Notes");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        QCOMPARE(desk.apps.launched.size(), 1);
    }

    // It came up while they went on talking, in a window that was there already.
    void aPageThatIsThereIsNotWaitedFor() {
        Desk desk;
        desk.saysSoFar("Open example.com and look");
        QCOMPARE(desk.apps.launched.size(), 1);
        desk.desktop.answers["j/clients"].replace("\"title\":\"", "\"title\":\"Example - ");
        desk.saysAll("Open example.com and look for the address.");
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.sent.size(), 1, 2000);
        QVERIFY2(desk.ai.sent[0].contains("shows something else now"), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.apps.launched.size(), 1);
    }

    // Heard once more with all of it, the first words came out as something else.
    void whatTheyTurnedOutToMeanIsForTheAi() {
        Desk desk;
        desk.install("Obsidian");
        desk.saysSoFar("Open Obsidian and write");
        QCOMPARE(desk.apps.launched.size(), 1);
        desk.saysAll("Open up city hall and write hello.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("While they were still talking, Omargo already did this itself: Opening Obsidian."), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.apps.launched.size(), 1);
    }

    // The small model knows what the rules don't, and the AI isn't needed for it.
    void aSmallModelWeighsItFirst() {
        Desk desk;
        desk.install("Obsidian");
        desk.debugLog.set(true);
        desk.weighs({{"kind", "open_app"}, {"app", "Obsidian"}});
        desk.assistant.ask("I need something to write notes in");
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        QTRY_COMPARE(desk.assistant.answer(), QString("Opening Obsidian"));
        QCOMPARE(desk.small.bodies.size(), 1);
        QVERIFY(desk.ai.sent.isEmpty());
        QVERIFY2(desk.logged().contains("weighed whether it is one plain thing: Opening Obsidian (98%), and surely for Omargo (98%), after"), qPrintable(desk.logged()));
        // What the rules know needs nobody.
        desk.assistant.ask("Go to workspace 3");
        QTRY_COMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        QCOMPARE(desk.small.bodies.size(), 1);
    }

    // Out of what goes on in the room the speech program makes a wish as well. Then it has to be for
    // Omargo too before anything is done by it, and the AI weighs the others.
    void aWishInTheRoomIsWeighedByTheAi_data() {
        QTest::addColumn<QByteArray>("said");
        QTest::addColumn<double>("order"); // How surely it is for Omargo.
        QTest::addColumn<bool>("typed");
        QTest::addColumn<bool>("opens");
        const QByteArray wish = "I want the notes thing, I want the notes thing";
        QTest::newRow("surely for it") << wish << 0.95 << false << true;
        QTest::newRow("most likely for it") << wish << 0.8 << false << false;
        QTest::newRow("likely not") << wish << 0.2 << false << false;
        QTest::newRow("by its name") << "Omargo, " + wish << 0.2 << false << true;
        QTest::newRow("typed") << wish << 0.2 << true << true;
    }
    void aWishInTheRoomIsWeighedByTheAi() {
        QFETCH(QByteArray, said);
        QFETCH(double, order);
        QFETCH(bool, typed);
        QFETCH(bool, opens);
        Desk desk;
        desk.install("Obsidian");
        desk.weighs({{"kind", "open_app"}, {"app", "Obsidian"}});
        desk.small.answers["order"] = QJsonObject{{"type", "choice"}, {"choice", order > 0.5 ? "order" : "talk"}, {"confidence", 0.5},
                                                  {"probabilities", QJsonObject{{"order", order}, {"talk", 1 - order}}}};
        if (typed) {
            desk.assistant.ask(said);
        } else {
            desk.listens();
            desk.says(said);
        }
        QTRY_COMPARE(desk.apps.launched.size() + desk.ai.sent.size(), 1);
        QTest::qWait(100);
        QCOMPARE(desk.apps.launched, opens ? QStringList{"obsidian.desktop"} : QStringList());
        QCOMPARE(desk.ai.sent.size(), opens ? 0 : 1);
        if (typed)
            return;
        // Neither is it begun with while they still talk.
        emit desk.ai.turnFinished("[not for me]");
        desk.apps.launched.clear();
        desk.saysSoFar(said + " and then");
        QTest::qWait(150);
        QCOMPARE(desk.apps.launched.size(), opens ? 1 : 0);
    }

    // One key opens the scratchpad and closes it, so it is pressed only when that does what
    // they asked for. No AI is needed for that.
    void theScratchpadOpensAndCloses() {
        Desk desk;
        desk.desktop.answer("j/binds", QByteArray(someBinds).replace("\"Omarchy menu\"", "\"Toggle scratchpad\""));
        const auto isOpen = [&desk](const QByteArray &here, const QByteArray &there = {}) {
            desk.desktop.answer("j/monitors", R"([{"id":0,"name":"A","width":2000,"height":1000,"x":0,"y":500,"scale":1,"transform":0,"focused":true,
                "activeWorkspace":{"name":"1"},"specialWorkspace":{"name":")" + here + R"("}},
                {"id":1,"name":"B","width":2000,"height":1000,"x":2000,"y":0,"scale":2,"transform":3,"focused":false,
                "activeWorkspace":{"name":"5"},"specialWorkspace":{"name":")" + there + R"("}}])");
        };
        const QStringList pressed{"key super+SPACE", "released"};
        isOpen("");
        desk.listens();
        desk.says("Okay, please open up the scratch pad.");
        QTRY_COMPARE(desk.log, pressed);
        QTRY_COMPARE(desk.assistant.answer(), QString("Opening the scratch pad"));
        QTRY_VERIFY(!desk.assistant.busy());
        desk.log.clear();
        isOpen("special:scratchpad");
        desk.says("Close the scratchpad.");
        QTRY_COMPARE(desk.log, pressed);
        QTRY_COMPARE(desk.assistant.answer(), QString("Closing the scratchpad"));
        QVERIFY(desk.ai.sent.isEmpty());
        // It is closed already, so the AI says so.
        QTRY_VERIFY(!desk.assistant.busy());
        desk.log.clear();
        isOpen("");
        ASKED(desk, "close the scratchpad");
        QVERIFY(desk.log.isEmpty());
    }

    void theRestIsForTheAiAsBefore_data() {
        QTest::addColumn<QString>("what");
        QTest::newRow("something else") << "else";
        QTest::newRow("not sure") << "unsure";
        QTest::newRow("no answer") << "silent";
        QTest::newRow("turned down") << "refused";
    }
    void theRestIsForTheAiAsBefore() {
        QFETCH(QString, what);
        Desk desk;
        desk.install("Obsidian");
        desk.weighs({{"kind", what == "else" ? "something_else" : "open_app"}, {"app", "Obsidian"}}, what == "unsure" ? 0.5 : 0.98);
        desk.small.after = what == "silent" ? -1 : 10;
        desk.small.status = what == "refused" ? 401 : 200;
        ASKED(desk, "I need something to write notes in");
        QVERIFY(desk.ai.sent[0].startsWith("I need something to write notes in"));
        QTest::qWait(500);
        QCOMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.small.bodies.size(), 1);
        QVERIFY(desk.apps.launched.isEmpty());
    }

    // Asked while it is still waited whether they go on, so once.
    void whatIsSaidIsWeighedWhileItWaits() {
        Desk desk;
        desk.install("Obsidian");
        desk.weighs({{"kind", "open_app"}, {"app", "Obsidian"}});
        desk.listens();
        desk.says("I need something to write notes in");
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        QCOMPARE(desk.small.bodies.size(), 1);
        QVERIFY(desk.ai.sent.isEmpty());
    }

    // The first of it that the rules don't know, while they are still at the rest.
    void theFirstOfItIsWeighedWhileTheyTalk_data() {
        QTest::addColumn<QByteArray>("before");
        QTest::addColumn<QString>("did");
        QTest::newRow("at once") << QByteArray() << "Opening Obsidian";
        QTest::newRow("after what the rules know") << QByteArray("Go to workspace 3 and ") << "Workspace 3, opening Obsidian";
    }
    void theFirstOfItIsWeighedWhileTheyTalk() {
        QFETCH(QByteArray, before);
        QFETCH(QString, did);
        Desk desk;
        desk.install("Obsidian");
        desk.debugLog.set(true);
        desk.weighs({{"kind", "open_app"}, {"app", "Obsidian"}});
        desk.saysSoFar(before + "get the notes thing up and write");
        QTRY_COMPARE(desk.apps.launched, QStringList{"obsidian.desktop"});
        QCOMPARE(desk.small.bodies.size(), 1);
        const QString told = desk.small.bodies[0].value("input").toString();
        QVERIFY2(told.contains("[\"get the notes thing up\"]"), qPrintable(told));
        QVERIFY(desk.assistant.request().isEmpty() && desk.ai.sent.isEmpty());
        QVERIFY2(desk.logged().contains("weighed the first of it while they still talk: Opening Obsidian (98%), and surely for Omargo (98%), after"), qPrintable(desk.logged()));
        desk.desktop.tell("openwindow>>9,1,obsidian,Notes");
        desk.saysAll(before + "get the notes thing up and write down that it rains.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("(Omargo has already done this part itself: " + did + '.'), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.apps.launched.size(), 1);
        QCOMPARE(wentTo(desk, "o.workspaces.focus(3)"), before.isEmpty() ? 0 : 1);
        QCOMPARE(desk.small.bodies.size(), 1);
    }

    void thenThatMayBeAllOfIt() {
        Desk desk;
        desk.install("Obsidian");
        desk.weighs({{"kind", "open_app"}, {"app", "Obsidian"}});
        desk.saysSoFar("Get the notes thing up and");
        QTRY_COMPARE(desk.apps.launched.size(), 1);
        desk.saysAll("Get the notes thing up.");
        QTRY_COMPARE(desk.assistant.answer(), QString("Opening Obsidian"));
        QTest::qWait(100);
        QCOMPARE(desk.apps.launched.size(), 1);
        QVERIFY(desk.ai.sent.isEmpty());
        // Heard as something else in the end, the AI is told what was done.
        desk.saysSoFar("Get the notes thing up and");
        QTRY_COMPARE(desk.apps.launched.size(), 2);
        desk.saysAll("Get the boats to sing now and write that down.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("While they were still talking, Omargo already did this itself: Opening Obsidian."), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.apps.launched.size(), 2);
    }

    // Closing something waits until they are done, and so does what isn't sure.
    void notAllThatIsWeighedIsBegun_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<double>("chance");
        QTest::newRow("something else") << "something_else" << 0.98;
        QTest::newRow("not sure") << "open_app" << 0.5;
        QTest::newRow("closing") << "close_window" << 0.98;
        QTest::newRow("moving") << "move_window" << 0.98;
    }
    void notAllThatIsWeighedIsBegun() {
        QFETCH(QString, kind);
        QFETCH(double, chance);
        Desk desk;
        desk.install("Obsidian");
        desk.weighs({{"kind", kind}, {"app", "Obsidian"}, {"window", "w1"}, {"workspace", "3"}}, chance);
        desk.saysSoFar("Get the notes thing up and write");
        QTRY_COMPARE(desk.small.bodies.size(), 1);
        QTest::qWait(150);
        const qsizetype asked = desk.desktop.received().size();
        // The same part isn't asked about again.
        desk.saysMore("Get the notes thing up and write down that it rains");
        QCOMPARE(desk.small.bodies.size(), 1);
        for (const QByteArray &line : desk.desktop.received().mid(asked))
            QVERIFY2(!line.contains("close") && !line.contains("move"), line);
        QVERIFY(desk.apps.launched.isEmpty() && desk.ai.sent.isEmpty());
    }

    // At a silence there are two things to ask it: about the first part, and about all.
    void bothAreWeighedAtASilence() {
        Desk desk;
        desk.weighs({{"kind", "something_else"}});
        desk.saysSoFar("Well");
        desk.saysAll("");
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        const qsizetype before = desk.small.bodies.size();
        desk.loads("Get the notes thing up, and write that it rains.");
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(0.8) + FakeMicrophone::hiss(0.4));
        QTRY_COMPARE(desk.small.bodies.size(), before + 2);
        QVERIFY(desk.small.bodies[before].value("input").toString().contains("[\"Get the notes thing up\"]"));
        QVERIFY(desk.small.bodies[before + 1].value("input").toString().contains("that it rains"));
        desk.microphone.play(FakeMicrophone::hiss(1.6));
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.ai.sent[0].startsWith("Get the notes thing up, and write that it rains."));
    }

    void closingStillAsks() {
        for (const bool asks : {true, false}) {
            Desk desk;
            desk.settings.setAsksToClose(asks);
            // In a private window there is nothing to tell of, not even that it is there.
            desk.settings.setPrivateApps({"music"});
            desk.weighs({{"kind", "close_window"}, {"window", "w2"}});
            desk.assistant.ask("I'm done with my letter, away with it");
            QTRY_COMPARE(desk.small.bodies.size(), 1);
            const QJsonObject windows = desk.small.bodies.first().value("questions")["window"]["criteria"].toObject();
            QCOMPARE(windows.keys(), (QStringList{"none", "w1", "w2"}));
            QTRY_VERIFY(desk.assistant.state() == (asks ? "confirming" : "done"));
            const auto closed = [&] {
                const QList<QByteArray> all = desk.desktop.received();
                return std::count_if(all.begin(), all.end(), [](const QByteArray &line) { return line.contains("close"); });
            };
            QCOMPARE(closed(), asks ? 0 : 1);
            if (asks) {
                desk.assistant.confirm(true);
                QTRY_COMPARE(closed(), 1);
            }
            QVERIFY(desk.ai.sent.isEmpty());
        }
    }

    // The one beside it isn't what they mean by "this".
    void aPrivateWindowInFrontIsNobodyElse() {
        Desk desk;
        desk.settings.setPrivateApps({"music"});
        desk.desktop.bringForward("0x3");
        desk.weighs({});
        desk.assistant.ask("Put this on desktop three");
        QTRY_COMPARE(desk.small.bodies.size(), 1);
        const QByteArray all = QJsonDocument(desk.small.bodies[0]).toJson();
        QVERIFY2(!all.contains("in front") && !all.toLower().contains("music"), all);
    }

    // A film can say all sorts of things.
    void whatIsOverheardIsNotDone() {
        Desk desk;
        desk.install("Obsidian");
        desk.weighs({{"kind", "open_app"}, {"app", "Obsidian"}});
        desk.microphone.others = true;
        desk.listens();
        desk.says("I need something to write notes in");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.apps.launched.isEmpty());
    }

    void onlyWhatHarmsNothingIsBegun_data() {
        QTest::addColumn<QByteArray>("soFar");
        QTest::addColumn<QString>("when");
        QTest::newRow("closing") << QByteArray("Close the window and then") << "";
        QTest::newRow("a key") << QByteArray("Volume up and then") << "";
        QTest::newRow("nothing after it yet") << QByteArray("Open Obsidian") << "";
        QTest::newRow("they take it back") << QByteArray("Open Obsidian, no, wait") << "";
        QTest::newRow("it is about something else") << QByteArray("I would never open Obsidian and") << "";
        QTest::newRow("other sound") << QByteArray("Open Obsidian and") << "playing";
        QTest::newRow("only by its name") << QByteArray("Open Obsidian and") << "name";
    }
    void onlyWhatHarmsNothingIsBegun() {
        QFETCH(QByteArray, soFar);
        QFETCH(QString, when);
        Desk desk;
        desk.install("Obsidian");
        desk.microphone.others = when == "playing";
        if (when == "name") {
            desk.listens();
            for (int i = 1; i <= 8; ++i) {
                desk.says("and then I told her that");
                QTRY_COMPARE(desk.ai.sent.size(), i);
                emit desk.ai.turnFinished("[not for me]");
            }
            QVERIFY(desk.assistant.nameFirst());
        }
        const auto before = desk.desktop.received().size();
        desk.saysSoFar(soFar);
        QVERIFY(desk.apps.launched.isEmpty() && desk.log.isEmpty());
        const QList<QByteArray> asked = desk.desktop.received().mid(before);
        QVERIFY(std::none_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("hl.dsp.window.close") || line.contains("hl.dsp.focus"); }));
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

    // The same when Hyprland doesn't say which windows there are: it can have been any.
    void aLineNobodyCanTellAboutIsNotKnown_data() {
        QTest::addColumn<QString>("when");
        QTest::newRow("going on after a pause") << "resume";
        QTest::newRow("a key at the question") << "key";
        QTest::newRow("a click at the question") << "mouse";
        QTest::newRow("a click nobody can place") << "pointer";
        QTest::newRow("another request") << "ask";
    }
    void aLineNobodyCanTellAboutIsNotKnown() {
        QFETCH(QString, when);
        Desk desk;
        desk.terminal();
        ASKED(desk, "list it");
        const QByteArray usual = desk.desktop.answers.value("j/clients");
        const auto silence = [&] {
            if (when == "pointer")
                desk.desktop.silent = true;
            else
                desk.desktop.answer("j/clients", "");
            // From its own thread, since Omargo may stand still for it.
            QTimer::singleShot(2500, &desk.desktop, [&, usual] {
                desk.desktop.silent = false;
                desk.desktop.answer("j/clients", usual);
            });
        };
        if (when == "resume" || when == "ask") {
            desk.ai.act(R"([{"do":"type","text":"ls -l"},{"do":"wait","amount":3000}])");
            QTRY_VERIFY(desk.log.contains("typed ls -l"));
            desk.user("mouse");
            QTRY_COMPARE(desk.assistant.state(), QString("paused"));
            if (when == "ask") {
                desk.assistant.stop();
                silence();
                desk.assistant.ask("go on");
                QTRY_COMPARE(desk.assistant.state(), QString("problem"));
                desk.desktop.answer("j/clients", usual);
                desk.assistant.ask("go on");
                QTRY_COMPARE(desk.ai.sent.size(), 2);
            } else {
                silence();
                desk.assistant.resume();
                QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 8000);
            }
            desk.ai.act(R"([{"do":"key","keys":"Return"}])", "2");
            QTRY_VERIFY2(desk.assistant.state() == "confirming", qPrintable(desk.ai.answers.isEmpty() ? desk.assistant.waitsFor() : desk.ai.answers.last().text));
            const QString about = desk.assistant.confirmation().value("detail").toString();
            QVERIFY2(about.contains(when == "ask" ? "ls -l" : "Look there first"), qPrintable(about));
            QVERIFY(!desk.log.contains("key Return"));
            return;
        }
        desk.ai.act(R"([{"do":"type","text":"ls -l"},{"do":"key","keys":"Return"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.assistant.confirmation().value("detail").toString().contains("Look there first"));
        // A click in the other window says nothing about this one.
        desk.desktop.x = when == "mouse" ? 1500 : 300;
        desk.desktop.y = 900;
        QTRY_VERIFY(desk.assistant.wantsKeyboard());
        if (when == "key") {
            desk.user("mouse");
            QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        }
        silence();
        desk.user(when == "key" ? "key" : "mouse");
        QTest::qWait(2800);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_VERIFY2(desk.assistant.state() == "confirming" && desk.assistant.confirmation().value("detail").toString().contains("Look there first"),
                     qPrintable(desk.log.join('|') + desk.assistant.confirmation().value("detail").toString()));
        QVERIFY(!desk.log.contains("key Return"));
    }

    // Nor is a click that nobody can place one on Omargo itself, in the corner at 0, 0.
    void aClickNobodyCanPlaceIsTheUsers() {
        Desk desk;
        desk.assistant.setPanelBox(QRect(0, 0, 600, 56));
        ASKED(desk, "wait for it");
        desk.ai.act(R"([{"do":"wait","amount":8000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.desktop.silent = true;
        desk.user("mouse");
        QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.state(), QString("paused"), 3000);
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

    // Up brought an earlier command back and Ctrl+U took it away, so what is typed
    // next is all there is. That was refused once, as if something came before it.
    void anEmptiedLineIsEmpty_data() {
        QTest::addColumn<QByteArray>("between");
        QTest::addColumn<bool>("bash");
        QTest::addColumn<bool>("goes");
        const QByteArray up = R"({"do":"key","keys":"Up"},)", clear = R"({"do":"key","keys":"Ctrl+U"},)", stop = R"({"do":"key","keys":"Ctrl+C"},)";
        QTest::newRow("a fresh line") << QByteArray() << true << true;
        QTest::newRow("back and away") << up + clear << true << true;
        QTest::newRow("two back and away") << up + up + clear << true << true;
        QTest::newRow("Ctrl+C") << up + stop << false << true;
        QTest::newRow("only back") << up << true << false;
        QTest::newRow("the cursor may be elsewhere") << up + R"({"do":"key","keys":"Left"},)" + clear << true << false;
        QTest::newRow("something else than bash") << up + clear << false << false;
    }
    void anEmptiedLineIsEmpty() {
        QFETCH(QByteArray, between);
        QFETCH(bool, bash);
        QFETCH(bool, goes);
        Desk desk;
        desk.atBashPrompt = bash;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"foot\"");
        ASKED(desk, "say hello");
        desk.ai.act(R"([{"do":"type","text":"echo Hello"},{"do":"key","keys":"Return"}])", "1");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        desk.ai.act("[" + between + R"({"do":"type","text":"echo hello"},{"do":"key","keys":"Return"}])", "2");
        QTRY_VERIFY(desk.assistant.state() == "confirming" || desk.ai.answers.size() == 2);
        QCOMPARE(desk.assistant.state(), QString(goes ? "confirming" : "thinking"));
        if (goes) {
            // Asked as always, and with exactly what runs.
            QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Run this command?"));
            QVERIFY2(desk.assistant.confirmation().value("detail").toString().startsWith("“echo hello” in"), qPrintable(desk.assistant.confirmation().value("detail").toString()));
        } else {
            QVERIFY2(desk.ai.answers[1].text.contains("Press Ctrl+C first"), qPrintable(desk.ai.answers[1].text));
        }
    }
    // What the user did to the line meanwhile isn't known, so then it isn't empty.
    void aLineTheUserWasAtIsNotKnown() {
        Desk desk;
        desk.atBashPrompt = true;
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"foot\"");
        ASKED(desk, "say hello");
        desk.ai.act(R"([{"do":"type","text":"echo Hello"},{"do":"key","keys":"Return"}])", "1");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QTRY_COMPARE(desk.assistant.state(), QString("thinking"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        desk.assistant.resume();
        QTRY_COMPARE(desk.assistant.state(), QString("thinking"));
        desk.ai.act(R"([{"do":"key","keys":"Up"},{"do":"key","keys":"Ctrl+U"},{"do":"type","text":"echo hello\n"}])", "2");
        QTRY_VERIFY(desk.ai.answers.size() >= 2);
        QVERIFY2(desk.ai.answers.last().text.contains("Press Ctrl+C first"), qPrintable(desk.ai.answers.last().text));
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

    // "What is this?"
    void hearsWhereTheirMouseIs_data() {
        QTest::addColumn<QPoint>("mouse");
        QTest::addColumn<bool>("aloud");
        QTest::addColumn<QString>("told");
        const Element save = Desk::button("Save");
        for (const bool aloud : {false, true}) {
            QTest::addRow("on a button, %s", aloud ? "aloud" : "typed") << save.box.center() << aloud << "in this picture, on control 1 \"Save\", where Omargo drew the pink ring.";
            QTest::addRow("on nothing known, %s", aloud ? "aloud" : "typed") << save.box.center() + QPoint(0, 300) << aloud << "in this picture, where Omargo drew the pink ring.";
        }
    }
    void hearsWhereTheirMouseIs() {
        QFETCH(QPoint, mouse);
        QFETCH(bool, aloud);
        QFETCH(QString, told);
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        if (aloud)
            desk.listens();
        desk.desktop.x = mouse.x();
        desk.desktop.y = mouse.y();
        if (aloud)
            desk.says("what does this do");
        else
            desk.assistant.ask("what does this do");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("(Their mouse is at ") && desk.ai.sent[0].contains(told), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.ai.shown, QList<int>{2});
        // Something else, while it thinks about that.
        desk.desktop.x = mouse.x() + 1;
        desk.desktop.y = mouse.y() + 150;
        desk.assistant.ask("and this");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        QVERIFY2(desk.ai.steered[0].startsWith("and this") && desk.ai.steered[0].contains("(Their mouse is at "), qPrintable(desk.ai.steered[0]));
    }

    // It took a small one off what it was asked.
    void aSmallModelHearsThatOnlyWithAShortRequest() {
        for (const bool small : {true, false}) {
            Desk desk;
            if (!small)
                isElsewhere(desk);
            desk.desktop.x = 1300;
            desk.desktop.y = 900;
            ASKED(desk, "put the months in the first column and the visitors in the second");
            QCOMPARE(desk.ai.sent[0].contains("Their mouse"), !small);
            QCOMPARE(desk.ai.shown, QList<int>{small ? 1 : 2});
        }
    }

    // Each time where it was at the end of what they said, and not where it went since.
    void hearsWhereTheirMouseWas() {
        const auto place = [](const QString &message) { return QRegularExpression("Their mouse is at (\\d+,\\d+)").match(message).captured(1); };
        Desk desk;
        isElsewhere(desk);
        desk.weighs({{"kind", "something_else"}, {"order", "order"}});
        desk.desktop.x = 1300;
        desk.desktop.y = 900;
        desk.saysSoFar("Make a new note about the garden and write");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        const QString first = place(desk.ai.sent[0]);
        QVERIFY2(!first.isEmpty(), qPrintable(desk.ai.sent[0]));
        desk.desktop.x = 1900;
        connect(&desk.voice, &Voice::speakingChanged, &desk.desktop, [&desk] {
            if (!desk.voice.speaking())
                QTimer::singleShot(0, &desk.desktop, [&desk] { desk.desktop.x = 1500; });
        });
        desk.saysAll("Make a new note about the garden and write that this needs water.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        const QString then = place(desk.ai.steered[0]);
        QVERIFY2(!then.isEmpty() && then != first, qPrintable(desk.ai.steered[0]));
        desk.desktop.x = 1900;
        desk.assistant.ask("and this one");
        QTRY_COMPARE(desk.ai.steered.size(), 2);
        QCOMPARE(place(desk.ai.steered[1]), then);
    }

    // Where it was put by a click isn't what they point at.
    void omargosOwnPlaceIsNotTheirs() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        ASKED(desk, "save it for me");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("It is saved.");
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.ask("and what does it say there");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(!desk.ai.sent[1].contains("Their mouse"), qPrintable(desk.ai.sent[1]));
        // And where theirs just lies says something only once.
        desk.ai.sent.clear();
        desk.ai.shown.clear();
        for (const bool first : {true, false}) {
            emit desk.ai.turnFinished("It says so.");
            QTRY_VERIFY(!desk.assistant.busy());
            desk.desktop.x = 1300;
            desk.desktop.y = 900;
            desk.assistant.ask("what does it say");
            QTRY_COMPARE(desk.ai.sent.size(), first ? 1 : 2);
            QVERIFY(desk.ai.sent.last().contains("Their mouse is at ") && desk.ai.sent.last().contains("pink ring") == first);
            QCOMPARE(desk.ai.shown.last(), first ? 2 : 1);
        }
    }

    void marksGoWithWhatTheyPointAt_data() {
        QTest::addColumn<QByteArray>("was");
        QTest::addColumn<QByteArray>("is");
        QTest::addColumn<bool>("stay");
        const QByteArray second = R"("class":"browser","title":"Page")";
        QTest::newRow("nothing") << QByteArray() << QByteArray() << true;
        QTest::newRow("it closed") << QByteArray(R"("address":"0x2","stableId":"b","pid":12,"mapped":true)") << QByteArray(R"("address":"0x2","stableId":"b","pid":12,"mapped":false)") << false;
        QTest::newRow("it moved") << QByteArray(R"("at":[1000,510])") << QByteArray(R"("at":[1010,510])") << false;
        QTest::newRow("another page") << second << QByteArray(R"("class":"browser","title":"Something else")") << false;
        QTest::newRow("the same page, with a message") << second << QByteArray(R"("class":"browser","title":"(1) Page")") << true;
        QTest::newRow("another window has another page") << QByteArray(R"("title":"Notes")") << QByteArray(R"("title":"Birds")") << true;
        QTest::newRow("out of sight") << QByteArray(R"("workspace":{"name":"1"},"monitor":0,"class":"browser")") << QByteArray(R"("workspace":{"name":"7"},"monitor":0,"class":"browser")") << false;
    }
    void marksGoWithWhatTheyPointAt() {
        QFETCH(QByteArray, was);
        QFETCH(QByteArray, is);
        QFETCH(bool, stay);
        Desk desk;
        QTRY_VERIFY(!desk.desktop.listeners.isEmpty());
        ASKED(desk, "where is save?");
        emit desk.ai.toolCall("1", "mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"}]})").object());
        emit desk.ai.turnFinished("Top right.");
        QTest::qWait(150);
        QCOMPARE(desk.assistant.marks().size(), 1);
        QByteArray windows = desk.desktop.answers["j/clients"];
        if (!was.isEmpty())
            QVERIFY(windows.contains(was));
        desk.desktop.answer("j/clients", was.isEmpty() ? windows : windows.replace(was, is));
        desk.desktop.tell("windowtitlev2>>2,x");
        if (stay) {
            QTest::qWait(200);
            QCOMPARE(desk.assistant.marks().size(), 1);
        } else {
            QTRY_VERIFY(desk.assistant.marks().isEmpty());
        }
    }

    void marksStayWhileNobodyCanTell() {
        for (const char *question : {"j/clients", "j/monitors"}) {
            Desk desk;
            QTRY_VERIFY(!desk.desktop.listeners.isEmpty());
            ASKED(desk, "where is save?");
            emit desk.ai.toolCall("1", "mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"}]})").object());
            emit desk.ai.turnFinished("Top right.");
            QTest::qWait(150);
            const QByteArray usual = desk.desktop.answers.value(question);
            desk.desktop.answer(question, "");
            const auto asked = [&] { return desk.desktop.received().count(question); };
            const qsizetype before = asked();
            desk.desktop.tell("windowtitlev2>>2,x");
            QTRY_VERIFY(asked() > before);
            QTest::qWait(50);
            QCOMPARE(desk.assistant.marks().size(), 1);
            // It is asked again, also when nothing else happens.
            desk.desktop.answer(question, usual);
            QByteArray windows = desk.desktop.answers.value("j/clients");
            desk.desktop.answer("j/clients", windows.replace(R"("address":"0x2","stableId":"b","pid":12,"mapped":true)", R"("address":"0x2","stableId":"b","pid":12,"mapped":false)"));
            QTRY_VERIFY(desk.assistant.marks().isEmpty());
        }
    }

    void plainCommandsNeedNoAi_data() {
        QTest::addColumn<bool>("terminal");
        QTest::newRow("as asked") << false;
        QTest::newRow("a terminal") << true;
    }
    void plainCommandsNeedNoAi() {
        QFETCH(bool, terminal);
        Desk desk;
        desk.providers.ready = false;
        if (terminal)
            desk.terminal();
        desk.assistant.ask("close this window");
        if (terminal) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            desk.assistant.confirm(true);
        }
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

    // Nor is anything looked at when it isn't known yet whether the AI is there.
    void aQuestionOfConsentDoesntWait() {
        Desk desk;
        desk.settings.setProvider("openai");
        desk.providers.ready = false;
        desk.providers.looks = true;
        desk.assistant.ask("what is this?");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.eyes.looks, 0);
        QCOMPARE(desk.providers.waiting.size(), 0);
        desk.settings.setConsented("openai", true);
        desk.assistant.retry();
        QTRY_COMPARE(desk.providers.waiting.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.ai.sent.size(), 0);
        desk.providers.ready = true;
        desk.providers.looks = false;
        desk.providers.waiting.takeFirst()();
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.eyes.looks, 2);
        QCOMPARE(desk.assistant.step(), QString());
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

    // Also when all of it makes sense by itself. One that is stuck stops sooner.
    void thereIsAnEndToWhatOneRequestTakes() {
        Desk desk;
        ASKED(desk, "go");
        for (int i = 0; i < 70 && desk.assistant.busy(); ++i)
            emit desk.ai.toolCall(QString::number(i), "look", {});
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.ai.interrupted, 1);
        // It may well have been on its way: then the user lets it go on.
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("goon"));
        QVERIFY(desk.assistant.problem().value("message").toString().contains("go on"));
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        for (int i = 0; i < 50; ++i)
            emit desk.ai.toolCall("again" + QString::number(i), "look", {});
        QCOMPARE(desk.assistant.state(), QString("thinking"));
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
        // The same again would be too long again: all that was said before goes.
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        const int before = desk.ai.resets;
        emit desk.ai.failed(Engine::Problem::TooLong, "This conversation got too long.");
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("afresh"));
        QCOMPARE(desk.ai.resets, before);
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        QCOMPARE(desk.ai.resets, before + 1);
        QVERIFY2(desk.ai.sent.last().contains("go"), qPrintable(desk.ai.sent.last()));
    }

    // Why a step wasn't done is written for the AI. Without one the user gets to read it.
    void whatWentWrongIsSaidForPeople() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        desk.eyes.elements[0].path = "/save";
        desk.eyes.over = "Cookies";
        desk.providers.ready = false;
        desk.assistant.ask("press Save");
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.assistant.problem().value("message").toString(), QString("Omargo wasn't sure this would go right, so it stopped there."));
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("retry"));
        QVERIFY(!desk.pressed());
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
        QCOMPARE(desk.assistant.answer(), QString("OK, I left it."));
        QVERIFY(!desk.pressed() && !desk.assistant.busy());
    }

    // "Save Document?" is a question of the app itself. Whoever says what one of its buttons
    // says has answered it, whatever app that is and whatever the buttons are called.
    static void asks(FakeEyes *eyes, const QString &text, const QStringList &names) {
        eyes->elements = {Desk::button(text, "text")};
        for (const QString &name : names) {
            Element element = Desk::button(name);
            element.id = int(eyes->elements.size()) + 1;
            element.box.translate(0, 50 * int(eyes->elements.size()));
            eyes->elements << element;
        }
    }
    void whatAnAppAsksNeedsNoAi_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QString>("pressed"); // Empty when it is for the AI.
        const auto row = [](const char *said, const char *text, const QStringList &names, const char *pressed) { QTest::addRow("%s (%s)", said, qPrintable(names.join('/'))) << QString(text) << names << QString(pressed); };
        const char *letter = "Save changes to document “Letter” before closing?", *replace = "A file named “notes” already exists.";
        const QStringList office{"Help", "Don’t Save", "Cancel", "Save"}, yesNo{"Yes", "No", "Cancel"}, files{"Cancel", "Keep Both", "Replace"};
        for (const char *said : {"Don't save", "don’t save it, please", "No, don't save", "Nee, niet opslaan", "discard it", "Gooi maar weg", "press don't save", "click the Don't Save button"})
            row(said, letter, office, "Don’t Save");
        for (const char *said : {"Save", "save it", "yes, save it please", "Bewaar het"})
            row(said, letter, office, "Save");
        for (const char *said : {"save it as a picture", "how do I save it?", "don't save, but first put a total under it", "the second one", "what did I change", "no", "help"})
            row(said, letter, office, "");
        row("don't save", letter, {"Discard", "Cancel", "Save"}, "Discard");
        row("discard", letter, {"Discard changes", "Keep editing"}, "Discard changes");
        row("niet opslaan", letter, {"Opslaan", "Niet opslaan", "Annuleren"}, "Niet opslaan");
        row("don't save", letter, yesNo, "No");
        row("save it", letter, yesNo, "Yes");
        // There it is about something else.
        row("save it", "Open this link?", yesNo, "");
        row("keep both", replace, files, "Keep Both");
        row("Keep both of them", replace, files, "");
        row("yes", "Open this link?", {"No", "Yes"}, "Yes");
        row("nee", "Open this link?", {"No", "Yes"}, "No");
        row("yes please", "Turn on the lights?", {"Not now", "Turn on"}, "Turn on");
        row("not now", "Turn on the lights?", {"Not now", "Turn on"}, "Not now");
        // No question: nothing there says no.
        row("niet opslaan", "Letter", {"Save", "Undo", "Play"}, "");
        row("don't save", "Letter", {"Don’t Save", "Cancel", "Don’t Save"}, "");
    }
    void whatAnAppAsksNeedsNoAi() {
        QFETCH(QString, text);
        QFETCH(QStringList, names);
        QFETCH(QString, pressed);
        Desk desk;
        desk.debugLog.set(true);
        desk.desktop.addWindow(dialog);
        desk.desktop.bringForward("0x4");
        asks(&desk.eyes, text, names);
        desk.assistant.ask(QString(QTest::currentDataTag()).section(" (", 0, 0));
        QTRY_VERIFY(!desk.ai.sent.isEmpty() || desk.assistant.state() == "done" || desk.assistant.state() == "confirming");
        QCOMPARE(desk.ai.sent.size(), pressed.isEmpty() ? 1 : 0);
        if (desk.pressed() == pressed.isEmpty()) qInfo().noquote() << desk.assistant.state() << desk.assistant.confirmation() << desk.logged();
        QCOMPARE(desk.pressed(), !pressed.isEmpty());
        // And nobody has to look whether it went right.
        QCOMPARE(desk.eyes.looks, 1);
        if (!pressed.isEmpty())
            QCOMPARE(desk.assistant.answer(), QString("Pressing “%1”").arg(pressed));
    }

    // A form has a "Cancel" and a "Save" as well, in the window they work in.
    void aFormAsksNothing() {
        for (const bool floats : {false, true}) {
            Desk desk;
            if (floats)
                desk.desktop.addWindow(dialog), desk.desktop.bringForward("0x4");
            asks(&desk.eyes, "New contact", {"Cancel", "Save"});
            Element name = Desk::field("Name");
            name.id = 9;
            name.box.translate(-400, 0);
            desk.eyes.elements << name;
            desk.assistant.ask("save");
            QTRY_VERIFY(!desk.ai.sent.isEmpty() || desk.assistant.state() == "done");
            QCOMPARE(desk.pressed(), floats);
        }
    }

    // What it costs when they mean it is for them to say, and deleting keeps its question.
    void whatAnAppAsksKeepsItsOwnQuestion() {
        for (const auto &[text, names, said] : {std::tuple(QString("Delete 14 photos?"), QStringList{"Cancel", "Delete"}, QString("delete")), {QString("Save changes to Letter?"), {"Yes", "No"}, QString("no")}}) {
            Desk desk;
            asks(&desk.eyes, text, names);
            desk.assistant.ask(said);
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(!desk.pressed() && desk.ai.sent.isEmpty());
        }
        // The button that says it is another matter.
        Desk desk;
        asks(&desk.eyes, "Changes you made may not be saved.", {"Cancel", "Leave"});
        desk.assistant.ask("leave");
        QTRY_VERIFY(desk.pressed());
        QVERIFY(desk.ai.sent.isEmpty());
    }

    void anAppIsAnsweredWithoutAnyAi() {
        Desk desk;
        asks(&desk.eyes, "Save changes to Letter?", {"Don’t Save", "Cancel", "Save"});
        desk.providers.ready = false;
        desk.assistant.ask("don't save");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.pressed());
    }

    void otherWordsForAButtonAreWeighed_data() {
        QTest::addColumn<QString>("choice");
        QTest::addColumn<double>("chance");
        QTest::addColumn<bool>("pressed");
        QTest::newRow("sure") << "c1" << 0.97 << true;
        QTest::newRow("not sure") << "c1" << 0.6 << false;
        QTest::newRow("none of them") << "none" << 0.97 << false;
    }
    void otherWordsForAButtonAreWeighed() {
        QFETCH(QString, choice);
        QFETCH(double, chance);
        QFETCH(bool, pressed);
        Desk desk;
        asks(&desk.eyes, "A new version is ready.", {"Remind Me Later", "Cancel", "Install"});
        desk.weighs({});
        desk.settings.setGlances(true);
        desk.small.answers["control"] = QJsonObject{{"type", "choice"}, {"choice", choice}, {"probabilities", QJsonObject{{choice, chance}}}};
        desk.assistant.ask("not today");
        QTRY_VERIFY(!desk.ai.sent.isEmpty() || desk.assistant.state() == "done");
        QCOMPARE(desk.pressed(), pressed);
        QCOMPARE(desk.ai.sent.size(), pressed ? 0 : 1);
        const auto asked = std::find_if(desk.small.bodies.begin(), desk.small.bodies.end(), [](const QJsonObject &body) { return body["questions"].toObject().contains("control"); });
        QVERIFY(asked != desk.small.bodies.end());
        QVERIFY(asked->value("input").toString().contains("A new version is ready.") && asked->value("input").toString().contains("not today"));
    }

    // "No" can be for anybody, and right after Omargo made the app ask something it isn't.
    void aNoIsForTheAppThatAsks_data() {
        QTest::addColumn<bool>("lately");
        QTest::addColumn<bool>("isAsked");
        QTest::addColumn<QByteArray>("said");
        QTest::newRow("just done") << true << true << QByteArray("No.");
        QTest::newRow("the way back") << true << true << QByteArray("Cancel.");
        QTest::newRow("nothing was done") << false << true << QByteArray("No.");
        QTest::newRow("nothing is asked") << true << false << QByteArray("No.");
    }
    void aNoIsForTheAppThatAsks() {
        QFETCH(bool, lately);
        QFETCH(bool, isAsked);
        QFETCH(QByteArray, said);
        Desk desk;
        desk.listens();
        if (lately) {
            desk.assistant.ask("go to workspace 1");
            QTRY_VERIFY(!desk.assistant.busy());
        }
        if (isAsked)
            asks(&desk.eyes, "Open this link?", {"Open", "Cancel"});
        else
            desk.eyes.elements = {Desk::button("Cancel"), Desk::field("Name")};
        desk.says(said);
        if (lately && isAsked)
            QTRY_VERIFY(desk.pressed());
        QTest::qWait(300);
        QCOMPARE(desk.pressed(), lately && isAsked);
        QVERIFY(desk.ai.sent.isEmpty() && !desk.assistant.busy());
        // One of them is for when it has to be quick.
        QCOMPARE(desk.eyes.looks, 1 + (!lately ? 0 : isAsked ? 2 : 1));
    }

    // The first half is done without the AI, and the other half answers what comes of it.
    void whatIsSaidBeforeTheAppAsksCounts_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("comes");
        for (const char *said : {"close this window and don't save", "Close this window without saving.", "Don't save, just close the browser", "sluit dit venster zonder op te slaan"})
            for (const char *comes : {"asks", "asks late", "goes"})
                QTest::addRow("%s (%s)", said, comes) << QString(said) << QString(comes);
        QTest::newRow("save it") << "close this window and save it" << "for the AI";
        QTest::newRow("nothing happens") << "close this window and don't save" << "stays";
    }
    void whatIsSaidBeforeTheAppAsksCounts() {
        QFETCH(QString, said);
        QFETCH(QString, comes);
        Desk desk;
        desk.debugLog.set(true);
        if (comes == "asks late")
            desk.eyes.inTurn = {{}, {}};
        if (comes.startsWith("asks"))
            asks(&desk.eyes, "Save changes to Letter?", {"Don’t Save", "Cancel", "Save"});
        if (comes == "asks late")
            desk.eyes.inTurn << desk.eyes.elements;
        if (comes == "goes")
            QTimer::singleShot(300, &desk.eyes, [&desk] { desk.desktop.removeWindow("0x2"); });
        desk.assistant.ask(said);
        QTRY_VERIFY(desk.assistant.state() == "done" || !desk.ai.sent.isEmpty() || desk.assistant.state() == "problem");
        QCOMPARE(desk.ai.sent.size(), comes == "for the AI" || comes == "stays" ? 1 : 0);
        if (desk.pressed() != comes.startsWith("asks")) qInfo().noquote() << desk.assistant.state() << desk.assistant.problem() << desk.logged();
        QCOMPARE(desk.pressed(), comes.startsWith("asks"));
        QCOMPARE(QByteArrayList(desk.desktop.received()).join().contains("window.close"), comes != "for the AI");
        if (comes == "stays")
            QVERIFY(desk.ai.sent[0].contains("Omargo has already done this part itself: Closing"));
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

    // A terminal that opens under it makes a window lower, and moves nothing in it.
    void aLowerWindowHasEverythingInItsPlace_data() {
        QTest::addColumn<QByteArray>("size");
        QTest::addColumn<bool>("same");
        QTest::addColumn<bool>("pressed");
        QTest::newRow("lower") << QByteArray("[900,500]") << true << true;
        QTest::newRow("narrower") << QByteArray("[600,900]") << true << false;
        QTest::newRow("lower, and looks different") << QByteArray("[900,500]") << false << false;
    }
    void aLowerWindowHasEverythingInItsPlace() {
        QFETCH(QByteArray, size);
        QFETCH(bool, same);
        QFETCH(bool, pressed);
        Desk desk;
        ASKED(desk, "save it");
        {
            QMutexLocker locker(&desk.desktop.lock);
            QByteArray &windows = desk.desktop.answers["j/clients"];
            const qsizetype at = windows.indexOf("\"size\":[900,900]", windows.indexOf("\"0x2\""));
            QVERIFY(at > 0);
            windows.replace(at, 16, "\"size\":" + size);
        }
        desk.eyes.same = same;
        desk.ai.act(R"([{"do":"click","x":700,"y":200}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.pressed() == pressed && desk.ai.answers[0].ok == pressed, qPrintable(desk.ai.answers[0].text));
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

    void whatCameOfOpeningIsTold_data() {
        QTest::addColumn<QByteArray>("workspace"); // Of the window that comes.
        QTest::addColumn<QStringList>("told");
        QTest::addColumn<QStringList>("untold");
        QTest::newRow("a window") << QByteArray("1") << QStringList{"a new window came: \"notes\" \"Birds\", on workspace 1 of monitor A"} << QStringList{"where the user was"};
        QTest::newRow("a window somewhere else") << QByteArray("3") << QStringList{"on workspace 3 of monitor A", "isn't where the user was, on workspace 1"} << QStringList();
        QTest::newRow("a window on another monitor") << QByteArray("5") << QStringList{"on workspace 5 of monitor B. That isn't where the user was, on workspace 1 of monitor A"} << QStringList();
        QTest::newRow("a window that was open already") << QByteArray("0x1") << QStringList{"no new window", "came to the front: \"editor\" \"Notes\""} << QStringList{"a new window came"};
        QTest::newRow("nothing") << QByteArray() << QStringList{"no window came yet"} << QStringList{"a new window came", ": done"};
        QTest::newRow("a private window") << QByteArray("vault") << QStringList{"a new window came: a private app, on workspace 1"} << QStringList{"Birds", "vault"};
    }
    void whatCameOfOpeningIsTold() {
        QFETCH(QByteArray, workspace);
        QFETCH(QStringList, told);
        QFETCH(QStringList, untold);
        Desk desk;
        desk.settings.setPrivateApps({"vault"});
        desk.install("Obsidian");
        QTRY_VERIFY(!desk.desktop.listeners.isEmpty());
        ASKED(desk, "look at the notes for birds");
        desk.ai.act(R"([{"do":"open","text":"Obsidian"}])");
        QTRY_COMPARE(desk.apps.launched.size(), 1);
        if (workspace == "0x1") {
            desk.desktop.bringForward("0x1");
            desk.desktop.tell("activewindowv2>>1");
        } else if (!workspace.isEmpty()) {
            const bool secret = workspace == "vault";
            desk.desktop.addWindow(QByteArray(R"({"address":"0x9","stableId":"i","pid":19,"mapped":true,"hidden":false,"at":[10,510],"size":[900,900],
                "workspace":{"name":"PLACE"},"monitor":0,"class":"CLASS","title":"Birds","fullscreen":0,"focusHistoryID":9})")
                                       .replace("PLACE", secret ? "1" : workspace).replace("CLASS", secret ? "vault" : "notes").replace("\"monitor\":0", workspace == "5" ? "\"monitor\":1" : "\"monitor\":0"));
            desk.desktop.bringForward("0x9");
            desk.desktop.tell("activewindowv2>>9");
        }
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 8000);
        const QString answer = desk.ai.answers[0].text.section("w1 ", 0, 0);
        QVERIFY(desk.ai.answers[0].ok);
        for (const QString &part : told)
            QVERIFY2(answer.contains(part), qPrintable(part + " — " + answer));
        for (const QString &part : untold)
            QVERIFY2(!answer.contains(part), qPrintable(part + " — " + answer));
    }

    void aPageThatOpensInAWindowThatWasThereIsTold() {
        Desk desk;
        ASKED(desk, "look at the notes for birds");
        desk.ai.act(R"([{"do":"open","text":"example.org/birds"}])");
        QTRY_COMPARE(desk.apps.launched.size(), 1);
        // The window in front only counts on.
        QByteArray windows = desk.desktop.answers["j/clients"];
        desk.desktop.answer("j/clients", windows.replace("\"title\":\"Page\"", "\"title\":\"(1) Page\"").replace("\"title\":\"Notes\"", "\"title\":\"Birds\""));
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 8000);
        QVERIFY2(desk.ai.answers[0].text.contains("this one shows something else now: \"editor\" \"Birds\""), qPrintable(desk.ai.answers[0].text));
    }

    // Letters choose something in a list, and F2 may not have opened a field.
    void aTextAfterAKeyIsForAField_data() {
        QTest::addColumn<QByteArray>("before");
        QTest::addColumn<QString>("role");
        QTest::addColumn<int>("opensAfter"); // So many looks at what has the keyboard; -1 is never.
        QTest::addColumn<bool>("typed");
        const QByteArray rename = R"({"do":"key","keys":"F2"},)";
        QTest::newRow("no field") << rename << "list item" << -1 << false;
        QTest::newRow("no field, with a wait") << rename + R"({"do":"wait","amount":50},)" << "row" << -1 << false;
        QTest::newRow("a button") << QByteArray(R"({"do":"key","keys":"Tab"},)") << "button" << -1 << false;
        QTest::newRow("a field, a moment later") << rename << "list item" << 2 << true;
        QTest::newRow("a drawing") << rename << "canvas" << -1 << true;
        QTest::newRow("a page") << rename << "document" << -1 << true;
        QTest::newRow("looking something up in the list") << QByteArray() << "list item" << -1 << true;
        QTest::newRow("in a list that was clicked") << QByteArray(R"({"do":"click","element":1},)") << "list item" << -1 << true;
    }
    void aTextAfterAKeyIsForAField() {
        QFETCH(QByteArray, before);
        QFETCH(QString, role);
        QFETCH(int, opensAfter);
        QFETCH(bool, typed);
        Desk desk;
        desk.eyes.elements = {Desk::button("Report.pdf", role)};
        int looks = 0;
        desk.eyes.holds = [&] { return opensAfter >= 0 && looks++ >= opensAfter ? Desk::field("New name") : Desk::button("Report.pdf", role); };
        ASKED(desk, "rename this to plan");
        desk.ai.act('[' + before + R"({"do":"type","text":"plan"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.log.contains("typed plan") == typed && desk.ai.answers[0].ok == typed, qPrintable(desk.ai.answers[0].text));
        if (!typed)
            QVERIFY2(desk.ai.answers[0].text.contains("the " + role + " \"Report.pdf\" still has the keyboard"), qPrintable(desk.ai.answers[0].text));
    }

    // An app that is busy isn't one that never tells.
    void aSlowAppIsAskedOnceMore() {
        for (const int hesitates : {1, -1}) {
            Desk desk;
            desk.eyes.elements = {Desk::field("First name")};
            desk.eyes.holder = Desk::field("Last name");
            desk.eyes.hesitates = hesitates;
            ASKED(desk, "fill in my name");
            desk.ai.act(R"([{"do":"key","keys":"Tab"},{"do":"type","text":"Smith"}])");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QCOMPARE(desk.eyes.patience, QList<bool>({false, true}));
            QCOMPARE(desk.log.contains("typed Smith"), hesitates > 0);
            QCOMPARE(desk.ai.answers[0].text.contains("too slow to say which field has the keyboard"), hesitates < 0);
        }
        // One that does answer, and has nothing to say, isn't asked again.
        Desk desk;
        ASKED(desk, "fill in my name");
        desk.ai.act(R"([{"do":"key","keys":"Tab"},{"do":"type","text":"Smith"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.eyes.patience.count(true), 0);
        QVERIFY(desk.ai.answers[0].text.contains("doesn't say which field"));
    }

    // Its own arrow is no change, and neither is a clock in another window.
    void aClickThatDidNothingIsTold() {
        Desk desk;
        bool changed = false;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.changed = changed;
            return seen;
        };
        const QString hint = "Nothing seems to have changed";
        ASKED(desk, "help me with this");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains(hint + " in that window"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.eyes.requests.last().within, QRect(1000, 510, 900, 900));
        QVERIFY(desk.eyes.requests.last().own.contains(QPoint(1140, 620)));
        // A shortcut of the desktop can do something anywhere.
        desk.ai.act(R"([{"do":"key","keys":"Super+F5"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.eyes.requests.last().within.isNull());
        changed = true;
        desk.ai.act(R"([{"do":"click","element":1}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers[2].text.contains(hint));
        // A tick is small, and right under the pointer.
        changed = false;
        Element ticked = Desk::button("Save");
        ticked.checked = true;
        desk.eyes.inTurn = {{ticked}};
        desk.ai.act(R"([{"do":"click","element":1}])", "4");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY(!desk.ai.answers[3].text.contains(hint));
        // So is a window that opened on another monitor.
        desk.desktop.addWindow(R"({"address":"0x9","stableId":"i","pid":19,"mapped":true,"hidden":false,"at":[2000,0],"size":[500,900],
            "workspace":{"name":"5"},"monitor":1,"class":"notes","title":"Birds","fullscreen":0,"focusHistoryID":9})");
        desk.ai.act(R"([{"do":"click","element":1}])", "5");
        QTRY_COMPARE(desk.ai.answers.size(), 5);
        QVERIFY(!desk.ai.answers[4].text.contains(hint));
    }

    void itLooksWhereTheUserIs() {
        Desk desk;
        QByteArray monitors = desk.desktop.answers["j/monitors"];
        monitors.replace("\"focused\":true", "\"focused\":never").replace("\"focused\":false", "\"focused\":true").replace("never", "false");
        desk.desktop.answer("j/monitors", monitors);
        // Nothing is open there; the window in front is on the other one.
        bool there = true;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            if (there) {
                seen.region = seen.monitors[1].geometry;
                seen.window = {};
                seen.elements.clear();
            }
            return seen;
        };
        ASKED(desk, "what do you see?");
        QCOMPARE(desk.eyes.requests.last().monitor, QString("B"));
        // Nor is anything typed in a window that isn't in the picture.
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && desk.log.isEmpty());
        QVERIFY2(desk.ai.answers[0].text.contains("another monitor"), qPrintable(desk.ai.answers[0].text));
        // After a step it follows the window that was acted in.
        there = false;
        desk.ai.act(R"([{"do":"focus","window":"w1"},{"do":"type","text":"hello"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.log.contains("typed hello"), qPrintable(desk.ai.answers[1].text));
        QCOMPARE(desk.eyes.requests.last().monitor, QString());
    }

    void aClickInAMenuOfTheDesktop() {
        Desk desk;
        const auto menu = [&](const QByteArray &name) { desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"NAME"}]}}})" + QByteArray()); desk.desktop.answers["j/layers"].replace("NAME", name); };
        menu("omarchy-menu");
        // What lies under it would take the text, and needs no question.
        desk.eyes.elements = {Desk::field("Search")};
        desk.eyes.holder = Desk::field("Search");
        ASKED(desk, "choose the first thing in this menu");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("lies over that window"), qPrintable(desk.ai.answers[0].text));
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":"Lock"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Choose this in the menu?"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Lock"));
        QVERIFY(!desk.pressed());
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok && desk.pressed());
        // The question itself can close it, and then the click would land under it.
        desk.log.clear();
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":"Lock"}])", "3");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.desktop.answer("j/layers", "{}");
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers[2].ok && !desk.pressed());
        QVERIFY2(desk.ai.answers[2].text.contains("a menu closes when they are asked"), qPrintable(desk.ai.answers[2].text));
        // One that came up since the picture isn't what the AI means.
        menu("omarchy-menu");
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":"Lock"}])", "4");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY2(!desk.ai.answers[3].ok && desk.ai.answers[3].text.contains("came up over the windows"), qPrintable(desk.ai.answers[3].text));
        QVERIFY(!desk.pressed());
    }

    // The line is lit up once the pointer is on it, and reads a little differently then.
    void aLineInAMenuIsAskedAboutOnce_data() {
        QTest::addColumn<QByteArray>("then");
        QTest::addColumn<bool>("once");
        QTest::newRow("the same") << QByteArray("Monitors only") << true;
        QTest::newRow("a letter misread") << QByteArray("Monitars only") << true;
        QTest::newRow("unreadable") << QByteArray("") << true;
        QTest::newRow("something else") << QByteArray("Restart now") << false;
        QTest::newRow("another number") << QByteArray("Monitors only 2") << false;
    }
    void aLineInAMenuIsAskedAboutOnce() {
        QFETCH(QByteArray, then);
        QFETCH(bool, once);
        Desk desk;
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})");
        desk.reads("Monitors only");
        ASKED(desk, "choose what I said in this menu");
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":"Monitors only"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY2(desk.assistant.confirmation().value("detail").toString().contains("Monitors"), qPrintable(desk.assistant.confirmation().value("detail").toString()));
        desk.reads(then);
        desk.assistant.confirm(true);
        if (once) {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY2(desk.ai.answers[0].ok && desk.pressed(), qPrintable(desk.ai.answers[0].text));
            return;
        }
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed() && desk.ai.answers.isEmpty());
    }

    // What they said yes to then is what the AI calls it.
    void aLineThatCanBeReadAfterAllHasToBeTheSame_data() {
        QTest::addColumn<QByteArray>("then");
        QTest::addColumn<bool>("once");
        QTest::newRow("it is") << QByteArray("Suspend") << true;
        QTest::newRow("it isn't") << QByteArray("Restart") << false;
        QTest::newRow("still not") << QByteArray("") << true;
    }
    void aLineThatCanBeReadAfterAllHasToBeTheSame() {
        QFETCH(QByteArray, then);
        QFETCH(bool, once);
        Desk desk;
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})");
        desk.reads("");
        ASKED(desk, "choose what I said in this menu");
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":"Suspend"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.reads(then);
        desk.assistant.confirm(true);
        if (once) {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY2(desk.ai.answers[0].ok && desk.pressed(), qPrintable(desk.ai.answers[0].text));
            return;
        }
        QTRY_VERIFY(desk.assistant.confirmation().value("detail").toString().contains("Restart"));
        QVERIFY(!desk.pressed() && desk.ai.answers.isEmpty());
    }

    // A click on the button that says yes is one beside the menu, which closes it.
    void aMenuThatAShortcutOpenedOpensAgain_data() {
        QTest::addColumn<QByteArray>("then");
        QTest::addColumn<bool>("comes");
        QTest::newRow("as it was") << QByteArray("Monitors only") << true;
        QTest::newRow("with something else there") << QByteArray("Restart now") << true;
        QTest::newRow("it stays away") << QByteArray("Monitors only") << false;
    }
    void aMenuThatAShortcutOpenedOpensAgain() {
        QFETCH(QByteArray, then);
        QFETCH(bool, comes);
        Desk desk;
        desk.desktop.answer("j/binds", someBinds);
        desk.reads("Monitors only");
        const auto menu = [&](bool open) { desk.desktop.answer("j/layers", open ? R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})" : "{}"); };
        QTimer opens;
        qsizetype wanted = 1;
        connect(&opens, &QTimer::timeout, &opens, [&] {
            if (desk.log.count("key super+SPACE") >= wanted)
                menu(true);
        });
        opens.start(20);
        ASKED(desk, "choose what I said in the menu");
        desk.ai.act(R"([{"do":"shortcut","text":"Omarchy menu"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":"Monitors only"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        wanted = comes ? 2 : 100;
        menu(false);
        desk.reads(then);
        desk.assistant.confirm(true);
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 2, 8000);
        QCOMPARE(desk.log.count("key super+SPACE"), 2);
        const bool chosen = comes && then.startsWith("Monitors");
        QVERIFY2(desk.pressed() == chosen && desk.ai.answers[1].ok == chosen, qPrintable(desk.ai.answers[1].text));
        QVERIFY(chosen || desk.ai.answers[1].text.contains("a menu closes when they are asked"));
    }

    // F2 in a cell, and an arrow in a drawing: which control has the keyboard doesn't
    // matter for those, and these apps don't tell.
    void aKeyThatWritesNothingNeedsNoField() {
        Desk desk;
        desk.eyes.elements = {Desk::field("Cell A1")};
        desk.eyes.holder = Element();
        ASKED(desk, "make something of this drawing");
        desk.ai.act(R"([{"do":"key","keys":"Escape"},{"do":"key","keys":"Shift+Tab"},{"do":"key","keys":"Down","amount":3},{"do":"key","keys":"F2"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        QVERIFY(desk.log.contains("key F2") && desk.log.count("key Down") == 3);
        // What is written, taken away or agreed to does.
        int asked = 1;
        for (const QByteArray &step : {QByteArray(R"({"do":"type","text":"hello"})"), QByteArray(R"({"do":"key","keys":"Delete"})"), QByteArray(R"({"do":"key","keys":"Enter"})"), QByteArray(R"({"do":"key","keys":"Ctrl+V"})")}) {
            desk.log.clear();
            desk.ai.act(R"([{"do":"key","keys":"Escape"},)" + step + ']', QString::number(++asked).toLatin1());
            QTRY_COMPARE(desk.ai.answers.size(), asked);
            QVERIFY2(!desk.ai.answers.last().ok && desk.ai.answers.last().text.contains("which field has the keyboard now"), qPrintable(desk.ai.answers.last().text));
            QCOMPARE(desk.log.filter(QRegularExpression("^(key|typed)")), QStringList({"key Escape"}));
        }
    }

    // Such an app nudges with the arrows, and with Alt by less. In a browser it goes back.
    void nudgesInADrawing_data() {
        QTest::addColumn<QByteArray>("app");
        QTest::addColumn<bool>("goes");
        QTest::newRow("a drawing") << QByteArray("libreoffice-draw") << true;
        QTest::newRow("a page") << QByteArray("browser") << false;
        QTest::newRow("a letter") << QByteArray("libreoffice-writer") << false;
    }
    void nudgesInADrawing() {
        QFETCH(QByteArray, app);
        QFETCH(bool, goes);
        Desk desk;
        for (const char *what : {"j/clients", "j/activewindow"})
            if (desk.desktop.answers.contains(what))
                desk.desktop.answers[what].replace("\"class\":\"browser\"", "\"class\":\"" + app + "\"");
        desk.eyes.elements = {Desk::field("Page")};
        desk.eyes.holder = Element();
        ASKED(desk, "move it a little to the left");
        desk.ai.act(R"([{"do":"key","keys":"Escape"},{"do":"key","keys":"Alt+Left"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok == goes, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.log.contains("key alt+Left"), goes);
    }

    void theScreenIsRecorded() {
        Desk desk;
        desk.records();
        // In so many words, without the AI.
        desk.assistant.ask("Record my screen with sound");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.answer().contains("being recorded") && desk.ai.sent.isEmpty());
        QCOMPARE(desk.recording(), QString("--fullscreen --with-desktop-audio"));
        desk.assistant.ask("record the screen");
        QTRY_COMPARE(desk.assistant.answer(), QString("The screen is being recorded already."));
        QVERIFY(!desk.recording().isEmpty());
        desk.assistant.ask("Stop the screen recording");
        QTRY_VERIFY(desk.assistant.answer().startsWith("The recording is saved: ") && desk.assistant.answer().endsWith("film.mp4"));
        QVERIFY(desk.recording().isEmpty());
        desk.assistant.ask("Stop the screen recording");
        QTRY_COMPARE(desk.assistant.answer(), QString("The screen wasn't being recorded."));
        QVERIFY(desk.ai.sent.isEmpty() && desk.log.isEmpty());
    }

    void theAiRecordsOnlyWhatIsAskedFor_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QByteArray>("which");
        QTest::addColumn<QString>("asks");
        QTest::newRow("asked for") << "Make a drawing and record a video of the screen while you do" << QByteArray("Start a screen recording") << QString();
        QTest::newRow("its own idea") << "Make a drawing of a tree" << QByteArray("Start a screen recording") << QString("Everything on this monitor, without sound, until you stop it.");
        QTest::newRow("and the microphone its own") << "Make a drawing and record a video of the screen while you do" << QByteArray("Start a screen recording with the microphone")
                                                    << QString("Everything on this monitor, with your microphone, until you stop it.");
    }
    void theAiRecordsOnlyWhatIsAskedFor() {
        QFETCH(QString, request);
        QFETCH(QByteArray, which);
        QFETCH(QString, asks);
        Desk desk;
        desk.records();
        ASKED(desk, request);
        desk.ai.act(R"([{"do":"shortcut","text":")" + which + R"(","risk":"other"}])");
        if (!asks.isEmpty()) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Record your screen?"));
            QCOMPARE(desk.assistant.confirmation().value("detail").toString(), asks);
            QVERIFY(desk.recording().isEmpty());
            desk.assistant.confirm(true);
        }
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("is being recorded"), qPrintable(desk.ai.answers[0].text));
        QVERIFY(!desk.recording().isEmpty());
        // Once is enough, and the other way round it ends.
        desk.ai.act(R"([{"do":"shortcut","text":"Start a screen recording"}])", "2");
        if (request.contains("tree")) {
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            desk.assistant.confirm(true);
        }
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(!desk.ai.answers[1].ok && desk.ai.answers[1].text.contains("recorded already"), qPrintable(desk.ai.answers[1].text));
        desk.ai.act(R"([{"do":"shortcut","text":"Stop the screen recording"}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY2(desk.ai.answers[2].ok && desk.ai.answers[2].text.contains("film.mp4"), qPrintable(desk.ai.answers[2].text));
        QVERIFY(desk.recording().isEmpty() && desk.log.isEmpty());
    }

    void aComplaintIsNoYes() {
        Desk desk;
        desk.listens();
        desk.says("store this over there please");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.eyes.elements = {Desk::button("Delete")};
        desk.ai.act(R"([{"do":"click","x":570,"y":310,"target":"Delete"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.says("This is not right.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.pressed() && desk.ai.answers[0].text.contains("the user said no. Omargo had asked them: Delete this?"), qPrintable(desk.ai.answers[0].text));
    }
    // And what it should be instead is for the AI.
    void whatFollowsAComplaintIsHeard() {
        Desk desk;
        desk.listens();
        desk.says("store this over there please");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.eyes.elements = {Desk::button("Delete")};
        desk.ai.act(R"([{"do":"click","x":570,"y":310,"target":"Delete"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.says("No, that’s not right, put it in the other folder instead");
        QTRY_VERIFY(desk.ai.steered.join(' ').contains("put it in the other folder instead"));
        QTRY_VERIFY(desk.assistant.state() != "confirming");
        QVERIFY(!desk.pressed());
    }

    // A small model that is stuck says the same for as long as it is asked.
    // Each step changes something, so by itself it seems to get somewhere.
    void whoGoesRoundInCirclesHearsIt() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Open"), Desk::button("Back")};
        desk.eyes.elements[1].id = 2;
        // What the steps lead to, one after the other.
        QByteArray there = "the list";
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.changed = true;
            seen.print = there;
            return seen;
        };
        ASKED(desk, "find the page about tea");
        int step = 0;
        const auto act = [&](int element, const QByteArray &next) {
            there = next;
            const int had = desk.ai.answers.size();
            desk.ai.act(QByteArray("[{\"do\":\"click\",\"element\":") + QByteArray::number(element) + "}]", "c" + QByteArray::number(++step));
            if (!QTest::qWaitFor([&] { return desk.ai.answers.size() > had || desk.assistant.state() == "problem"; }, 5000))
                return QString("no answer");
            return desk.ai.answers.size() > had ? desk.ai.answers.last().text : QString("stopped");
        };
        const QString circles = "going round in circles";
        // To turn page after page is none.
        for (int page = 0; page < 6; ++page) {
            const QString said = act(1, "page " + QByteArray::number(page));
            QVERIFY2(!said.contains(circles) && !said.contains("in a row"), qPrintable(said));
        }
        QVERIFY(!act(2, "the contents").contains(circles));
        QVERIFY(!act(1, "a page").contains(circles));
        QVERIFY(!act(2, "the contents").contains(circles));
        QVERIFY(act(1, "a page").contains(circles));
        QVERIFY(act(2, "the contents").contains(circles));
        QVERIFY(act(1, "a page").contains(circles));
        QVERIFY(act(2, "the contents").contains(circles));
        QCOMPARE(act(1, "a page"), QString("stopped"));
        QVERIFY(desk.assistant.problem().value("message").toString().contains("got stuck"));
        // Another request has nothing to do with that.
        desk.assistant.ask("open the page once more");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!act(1, "a page").contains(circles));
    }

    // They may have asked for just that, and an AI that hears of it knows.
    void whoKnowsWhatItDoesMayGoRoundLonger() {
        Desk desk;
        desk.settings.setProvider("openai");
        desk.settings.setConsented("openai", true);
        desk.eyes.elements = {Desk::button("Light")};
        bool on = false;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.changed = true;
            seen.print = on ? "on" : "off";
            return seen;
        };
        ASKED(desk, "switch the light on and off ten times");
        for (int i = 0; i < 20; ++i) {
            on = !on;
            desk.ai.act(R"([{"do":"click","element":1}])", "c" + QByteArray::number(i));
            QTRY_COMPARE(desk.ai.answers.size(), i + 1);
        }
        QVERIFY2(desk.ai.answers.last().text.contains("Unless that is what the user asked for, do something else"), qPrintable(desk.ai.answers.last().text));
        QCOMPARE(desk.assistant.state(), QString("thinking"));
    }

    // When it can't be told whether it was there before, it is for the AI to say.
    void theSameStepsOverAndOverAreAskedAbout() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Next"), Desk::button("Save")};
        desk.eyes.elements[1].id = 2;
        int looked = 0;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.print = "moving " + QByteArray::number(++looked);
            return seen;
        };
        ASKED(desk, "save all of these");
        for (int i = 1; i <= 7; ++i) {
            desk.ai.act(i % 2 ? R"([{"do":"click","element":1}])" : R"([{"do":"click","element":2}])", QByteArray::number(i));
            QTRY_COMPARE(desk.ai.answers.size(), i);
            QVERIFY2(desk.ai.answers.last().text.contains("the same 2 steps three times in a row") == (i == 6), qPrintable(desk.ai.answers.last().text));
        }
    }

    void whoIsStuckIsStopped_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<int>("times"); // Or 0 when it goes on.
        QTest::newRow("nothing to read") << "unreadable" << 4;
        QTest::newRow("no such tool") << "unknown" << 4;
        QTest::newRow("a mark nowhere") << "mark" << 4;
        QTest::newRow("in vain") << "click" << 6;
        QTest::newRow("a setting that isn't there") << "setting" << 5;
        QTest::newRow("only looking") << "look" << 13;
        QTest::newRow("it waits for something") << "wait" << 0;
        QTest::newRow("it does something") << "changes" << 0;
        QTest::newRow("two things in turn, both in vain") << "turns" << 7;
    }
    void whoIsStuckIsStopped() {
        QFETCH(QString, what);
        QFETCH(int, times);
        Desk desk;
        desk.eyes.elements = {Desk::button("Next")};
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.changed = false;
            if (what == "changes")
                seen.windows[0].title = QString("Page %1").arg(desk.eyes.looks);
            return seen;
        };
        ASKED(desk, "go through this, please");
        const int most = times ? times : 12;
        for (int i = 1; i <= most; ++i) {
            const QString id = QString::number(i);
            if (what == "unreadable")
                desk.ai.call("act", {{"steps", "[\"open\", \"YouTube\"]"}}, id);
            else if (what == "unknown")
                desk.ai.call("type", {{"text", "hello"}}, id);
            else if (what == "mark")
                desk.ai.call("mark", {{"marks", "there"}}, id);
            else if (what == "setting")
                desk.ai.call("omargo", {{"setting", "louder"}}, id);
            else if (what == "look")
                desk.ai.call("look", {}, id);
            else
                desk.ai.act(what == "wait" ? R"([{"do":"wait","amount":1}])" : what == "turns" && i % 2 ? R"([{"do":"key","keys":"F5"}])" : R"([{"do":"click","element":1}])", id.toLatin1());
            if (i == times)
                break;
            QTRY_COMPARE(desk.ai.answers.size(), i);
            // It hears what is wrong, with an example of what is right.
            if (what == "unreadable")
                QVERIFY2(!desk.ai.answers.last().ok && desk.ai.answers.last().text.contains("{\"do\":"), qPrintable(desk.ai.answers.last().text));
            if (what == "click")
                QVERIFY2(desk.ai.answers.last().text.contains("You did exactly this before") == (i > 1), qPrintable(id + ": " + desk.ai.answers.last().text));
        }
        if (times) {
            QTRY_COMPARE(desk.assistant.state(), QString("problem"));
            QVERIFY2(desk.assistant.problem().value("message").toString().contains("got stuck"), qPrintable(desk.assistant.problem().value("message").toString()));
            QCOMPARE(desk.ai.answers.size(), times - 1);
            QCOMPARE(desk.ai.interrupted, 1);
            // The next request begins with a clean slate.
            desk.assistant.ask("try the other way");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            desk.ai.call("type", {{"text", "hello"}}, "20");
            QTRY_COMPARE(desk.ai.answers.size(), times);
        }
    }

    // The second half is about Omargo itself, so nobody has to think about it.
    void whatIsKnownAfterTheFirstPartNeedsNoAi() {
        Desk desk;
        desk.install("Firefox");
        desk.assistant.ask("Okay, open Firefox. And do permanent listening.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.apps.launched, QStringList{"firefox.desktop"});
        QCOMPARE(desk.settings.talking(), QString("always"));
        QVERIFY(desk.ai.sent.isEmpty());
        // Anything else is for the AI, which hears what was done.
        desk.assistant.ask("open Firefox and find me some boats");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(desk.ai.sent[0].contains("Omargo has already done this part itself"));
    }

    // A page has a voice and a log of its own, so that isn't known.
    void whatMayBeAboutTheAppIsForTheAi() {
        for (const char *request : {"Open Firefox and turn on voice mode", "Open Firefox. Then turn on debug logging"}) {
            Desk desk;
            desk.install("Firefox");
            const bool speaks = desk.settings.speaks();
            desk.assistant.ask(request);
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY(desk.settings.speaks() == speaks && desk.assistant.state() != "done");
        }
    }

    // What is said while the first part is done changes the second.
    void whatIsAddedMeanwhileCountsToo() {
        for (const char *more : {"no, don't do that", "and look for boats there"}) {
            Desk desk;
            desk.install("Firefox");
            desk.assistant.ask("Open Firefox and listen all the time");
            QVERIFY(desk.assistant.busy());
            desk.assistant.ask(more);
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY(desk.ai.sent[0].contains(more));
            QVERIFY(desk.settings.talking() != "always");
        }
    }

    // It takes a while to begin or to save one.
    void whatIsSaidDuringARecordingStarts() {
        Desk desk;
        desk.records();
        desk.assistant.ask("Record my screen");
        QVERIFY(desk.assistant.busy());
        desk.assistant.pause();
        desk.assistant.resume();
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.answer().contains("being recorded"));
        desk.assistant.ask("Stop the screen recording");
        desk.assistant.ask("and open the folder that it is in");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("The recording is saved: ") && desk.ai.sent[0].contains("open the folder"), qPrintable(desk.ai.sent[0]));
    }

    // "Stopped." has to be true.
    void stoppingARecordingThatBeginsStopsIt() {
        Desk desk;
        desk.records();
        desk.assistant.ask("Record my screen");
        QVERIFY(desk.assistant.busy());
        desk.assistant.stop();
        QCOMPARE(desk.assistant.answer(), QString("Stopped."));
        QTest::qWait(400);
        QVERIFY(desk.recording().isEmpty());
        // One that was there already isn't what they stop.
        desk.assistant.ask("Record my screen");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        ASKED(desk, "make a drawing");
        desk.assistant.stop();
        QTest::qWait(200);
        QVERIFY(!desk.recording().isEmpty());
    }

    // The last they said about it counts, also when they said it later.
    void theMicrophoneStaysOffWhenTheySaySo() {
        Desk desk;
        desk.records();
        ASKED(desk, "Make a drawing and record my screen with my voice while you do");
        desk.assistant.ask("without the microphone please");
        QTRY_VERIFY(!desk.ai.steered.isEmpty());
        emit desk.ai.caughtUp();
        desk.ai.act(R"([{"do":"shortcut","text":"Start a screen recording with the microphone"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("with your microphone"));
        QVERIFY(desk.recording().isEmpty());
    }

    // "Can you pause?" isn't about Omargo when that does nothing.
    void pausingTheMusicIsNoWaiting() {
        Desk desk;
        desk.listens();
        desk.says("Can you pause?");
        QTRY_VERIFY(desk.log.contains("key XF86AudioPause") || !desk.ai.sent.isEmpty());
        // And this is.
        Desk other;
        other.listens();
        other.says("wait a moment");
        QTest::qWait(600);
        QVERIFY(other.log.isEmpty() && other.ai.sent.isEmpty());
    }

    // The window they had in front of them, and not where the AI went since.
    void thisWindowIsTheOneTheyWereIn() {
        Desk desk;
        desk.desktop.answer("j/binds", someBinds);
        ASKED(desk, "Put the total in my letter, and then close this window");
        desk.ai.act(R"([{"do":"focus","window":"w2"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.desktop.bringForward("0x1");
        desk.ai.call("look", {}, "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        desk.ai.act(R"([{"do":"shortcut","text":"Close window"}])", "3");
        QTRY_VERIFY2(desk.assistant.state() == "confirming", qPrintable(desk.ai.answers.last().text));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Close this window?"));
        // Said about this one, it is.
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        desk.assistant.ask("you can close this window now");
        QTRY_VERIFY(!desk.ai.steered.isEmpty());
        emit desk.ai.caughtUp();
        desk.ai.act(R"([{"do":"shortcut","text":"Close window"}])", "4");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY2(desk.ai.answers[3].ok, qPrintable(desk.ai.answers[3].text));
    }

    // Small models say it like this, and mean that it gets the keyboard.
    void toFocusOnSomethingIsToClickIt() {
        Desk desk;
        desk.eyes.elements = {Desk::field("Search")};
        desk.eyes.holder = Desk::field("Search");
        ASKED(desk, "look for boats in here");
        desk.ai.act(R"([{"do":"focus","element":1},{"do":"type","text":"boats"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        QVERIFY(desk.pressed() && desk.log.contains("typed boats"));
        // With a window in it, it is that window, whatever else is filled in.
        desk.log.clear();
        desk.ai.act(R"([{"do":"focus","window":"w2","element":0,"x":0,"y":0}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok && !desk.pressed(), qPrintable(desk.ai.answers[1].text));
    }

    void toStopListeningKeepsTheSetting() {
        Desk desk;
        desk.listens();
        desk.says("have a rest from hearing me now");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {{"setting", "listening"}, {"value", "off"}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        QVERIFY(!desk.assistant.listening());
        QCOMPARE(desk.settings.talking(), QString("always"));
        // A click on the icon in the bar is then for all the time again, and not for one thing.
        desk.assistant.listen(!desk.assistant.listening());
        QVERIFY(desk.assistant.listening());
        // Nor does the AI have to be there for it.
        desk.says("Okay, you can stop listening now.");
        QTRY_VERIFY(!desk.assistant.listening());
        QCOMPARE(desk.settings.talking(), QString("always"));
        desk.assistant.listen(!desk.assistant.listening());
        QVERIFY(desk.assistant.listening());
    }

    void aMenuOfTheDesktopThatClosesIsWaitedFor() {
        Desk desk;
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})");
        ASKED(desk, "store this for me please");
        QTimer fades;
        connect(&fades, &QTimer::timeout, &fades, [&] {
            if (desk.log.contains("key Escape"))
                desk.desktop.answer("j/layers", "{}");
        });
        fades.start(100);
        desk.ai.act(R"([{"do":"key","keys":"Escape"},{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.pressed(), qPrintable(desk.ai.answers[0].text));
    }

    void aPrivateWindowUnderAMenuIsLeftAlone() {
        Desk desk;
        desk.settings.setPrivateApps({"editor"});
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})");
        ASKED(desk, "choose the first thing in this menu");
        desk.ai.act(R"([{"do":"click","x":200,"y":60,"target":"Lock"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
        QCOMPARE(desk.eyes.inspected, 0);
    }

    // A menu of an app is no window, so what lies there going by the windows and
    // their controls is what is under it.
    void aMenuOverAFieldIsNoField_data() {
        QTest::addColumn<QString>("item"); // Empty: there is a menu, and it doesn't say what is there.
        QTest::addColumn<QByteArray>("target");
        QTest::addColumn<bool>("asks");
        QTest::newRow("something that can't be undone") << "Delete everything" << QByteArray("Search") << true;
        QTest::newRow("something harmless") << "Select all" << QByteArray("Select all") << false;
        QTest::newRow("unknown") << "" << QByteArray("Delete everything") << true;
    }
    void aMenuOverAFieldIsNoField() {
        QFETCH(QString, item);
        QFETCH(QByteArray, target);
        QFETCH(bool, asks);
        Desk desk;
        const Element field = Desk::field("Search");
        desk.eyes.elements = {field};
        desk.eyes.finds = [&](const QPoint &, const Element &) { return field; };
        desk.eyes.menu = [&](const QPoint &) -> std::optional<Element> { return item.isEmpty() ? Element() : Desk::button(item, "menu item"); };
        ASKED(desk, "tidy this up");
        desk.ai.act(R"([{"do":"click","x":570,"y":60,"target":")" + target + R"("}])");
        if (!asks) {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok && desk.pressed());
            return;
        }
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
        QVERIFY2(desk.assistant.confirmation().value("detail").toString().contains("Delete everything"),
                 qPrintable(desk.assistant.confirmation().value("title").toString() + desk.assistant.confirmation().value("detail").toString()));
        // The question closes it, and the yes wasn't for the field that is left there.
        desk.eyes.menu = {};
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.pressed() && desk.ai.answers[0].text.contains("a menu closes when they are asked"), qPrintable(desk.ai.answers[0].text));
    }

    // Two light menus and pages look much the same, and this app names nothing.
    void aYesIsNotForWhatWasUnderTheMenu() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        ASKED(desk, "throw this away");
        desk.ai.act(R"([{"do":"right_click","x":540,"y":60}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        for (const bool chosen : {false, true}) {
            desk.ai.act(R"([{"do":"click","x":600,"y":110,"target":"Delete"}])", "2");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            desk.assistant.confirm(true);
            QTRY_COMPARE(desk.assistant.state(), QString("thinking"));
            // Asked for once more, it can't be about that menu.
            QCOMPARE(desk.pressed(), chosen);
        }
    }

    // The question takes the keyboard, and that closes a menu.
    void aMenuThatTheQuestionClosedIsOpenedAgain_data() {
        QTest::addColumn<bool>("byPlace");
        QTest::addColumn<QStringList>("items"); // In the menu the second time.
        QTest::addColumn<QByteArray>("since"); // What else happened meanwhile.
        QTest::addColumn<bool>("chosen");
        QTest::newRow("by its number") << false << QStringList{"Open", "Delete"} << QByteArray() << true;
        QTest::newRow("by its place") << true << QStringList{"Delete"} << QByteArray() << true;
        QTest::newRow("it isn't in it now") << false << QStringList{"Open", "Restore"} << QByteArray() << false;
        QTest::newRow("something else is at that place now") << true << QStringList{"Delete for ever"} << QByteArray() << false;
        QTest::newRow("there are two of them") << false << QStringList{"Delete", "Delete"} << QByteArray() << false;
        QTest::newRow("another window is in front") << false << QStringList{"Delete"} << QByteArray("front") << false;
        QTest::newRow("what was clicked is gone") << false << QStringList{"Delete"} << QByteArray("row") << false;
        QTest::newRow("what was clicked is something else now") << false << QStringList{"Delete"} << QByteArray("risky") << false;
    }
    void aMenuThatTheQuestionClosedIsOpenedAgain() {
        QFETCH(bool, byPlace);
        QFETCH(QStringList, items);
        QFETCH(QByteArray, since);
        QFETCH(bool, chosen);
        Desk desk;
        Element row = Desk::button("Report.pdf", "list item");
        bool open = false, asked = false;
        const auto inMenu = [&] {
            QList<Element> found;
            for (const QString &name : asked ? items : QStringList{"Open", "Delete"}) {
                Element item = Desk::button(name, "menu item");
                item.id = 2 + int(found.size());
                item.box = QRect(1150, 700 + 40 * int(found.size()), 200, 40);
                found << item;
            }
            return found;
        };
        // Each right click that is let go of opens it.
        const auto isOpen = [&] { return open || desk.log.count("right up") > (asked ? 1 : 0); };
        desk.eyes.elements = {row};
        desk.eyes.shows = [&] { return QList<Element>{row} + (isOpen() ? inMenu() : QList<Element>()); };
        desk.eyes.finds = [&](const QPoint &, const Element &meant) {
            if (meant.role == "list item")
                return asked && since == "row" ? Element() : asked && since == "risky" ? Desk::button("Empty the trash", "button") : row;
            if (meant.isValid() && isOpen())
                for (const Element &item : inMenu())
                    if (item.name == meant.name)
                        return item;
            return Element();
        };
        desk.eyes.menu = [&](const QPoint &) -> std::optional<Element> {
            if (!isOpen())
                return {};
            return inMenu().last();
        };
        ASKED(desk, "throw this away");
        if (!byPlace)
            desk.eyes.inTurn = {QList<Element>{row} + inMenu()};
        desk.ai.act(R"([{"do":"right_click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.log.contains("right up"), qPrintable(desk.ai.answers[0].text));
        desk.ai.act(byPlace ? R"([{"do":"click","x":590,"y":130,"target":"Delete"}])" : R"([{"do":"click","element":3}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
        asked = true;
        if (since == "front")
            desk.desktop.bringForward("0x1");
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(desk.log.count("left down"), chosen ? 1 : 0);
        QCOMPARE(desk.ai.answers[1].ok, chosen);
        QCOMPARE(desk.log.count("right down"), since.isEmpty() ? 2 : 1);
        QVERIFY(desk.assistant.state() != "confirming");
        if (!chosen) {
            QVERIFY2(desk.ai.answers[1].text.contains("Nothing was chosen"), qPrintable(desk.ai.answers[1].text));
            // The yes was for that one time.
            asked = false;
            open = true;
            desk.ai.act(byPlace ? R"([{"do":"click","x":590,"y":130,"target":"Delete"}])" : R"([{"do":"click","element":3}])", "3");
            if (since != "front")
                QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(!desk.pressed());
        }
    }

    // A click by place in something big, such as a page, is one at that very spot.
    void aMenuIsOpenedAgainWhereItWas() {
        Desk desk;
        Element page = Desk::button("Letter", "document");
        page.box = QRect(1010, 520, 800, 800);
        Element item = Desk::button("Delete", "menu item");
        item.box = QRect(1150, 700, 200, 40);
        QList<QPoint> pressed;
        bool open = false;
        QTimer watch;
        connect(&watch, &QTimer::timeout, &watch, [&] {
            if (desk.log.count("right up") > pressed.size()) {
                pressed << QPoint(desk.desktop.x, desk.desktop.y);
                open = true;
            }
        });
        watch.start(1);
        desk.eyes.elements = {page};
        desk.eyes.finds = [&](const QPoint &point, const Element &meant) { return meant.isValid() || page.box.contains(point) ? page : Element(); };
        desk.eyes.menu = [&](const QPoint &) { return open ? std::optional<Element>(item) : std::nullopt; };
        ASKED(desk, "throw this away");
        desk.ai.act(R"([{"do":"right_click","x":540,"y":60}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.act(R"([{"do":"click","x":600,"y":110,"target":"Delete"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        open = false;
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok && desk.pressed(), qPrintable(desk.ai.answers[1].text));
        QCOMPARE(pressed.size(), 2);
        QVERIFY2((pressed[0] - pressed[1]).manhattanLength() <= 1, qPrintable(QString("%1,%2").arg(pressed[1].x()).arg(pressed[1].y())));
    }

    // What was clicked before isn't always what opened the menu.
    void onlyWhatOpenedTheMenuIsPressedAgain_data() {
        QTest::addColumn<QByteArray>("how");
        QTest::newRow("it was open already") << QByteArray("open");
        QTest::newRow("the user opened it") << QByteArray("user");
        QTest::newRow("the screen is locked") << QByteArray("locked");
    }
    void onlyWhatOpenedTheMenuIsPressedAgain() {
        QFETCH(QByteArray, how);
        Desk desk;
        const Element button = Desk::button("Next");
        Element item = Desk::button("Delete", "menu item");
        item.id = 2;
        item.box = QRect(1150, 700, 200, 40);
        bool open = true;
        desk.eyes.elements = {button};
        if (how == "open")
            desk.eyes.elements << item;
        desk.eyes.finds = [&](const QPoint &, const Element &meant) { return meant.role == "menu item" ? (open ? item : Element()) : meant; };
        ASKED(desk, "throw this away");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.eyes.elements = {button, item};
        if (how == "user") {
            desk.user("mouse");
            QTRY_COMPARE(desk.assistant.state(), QString("paused"));
            desk.assistant.resume();
        }
        desk.ai.call("look", {});
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        const qsizetype so = 2;
        desk.ai.act(R"([{"do":"click","element":2}])", "3");
        QTest::qWait(300);
        QVERIFY2(desk.assistant.state() == "confirming", qPrintable(desk.ai.answers.last().text));
        open = false;
        desk.log.clear();
        if (how == "locked") {
            desk.eyes.shows = [&] { return QList<Element>{button}; };
            QTimer::singleShot(400, &desk.eyes, [&] { desk.desktop.answer("j/locked", R"({"locked":true})"); });
            desk.assistant.confirm(true);
            QTest::qWait(700);
            QCOMPARE(desk.assistant.state(), QString("problem"));
            QCOMPARE(desk.log.count("left down"), 1);
            return;
        }
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), so + 1);
        QVERIFY2(desk.ai.answers[so].text.contains("Nothing was chosen"), qPrintable(desk.ai.answers[so].text));
        QVERIFY(!desk.pressed());
    }

    void aYesForTheMenuIsNotForTheWindowUnderIt() {
        Desk desk;
        ASKED(desk, "turn the pc off");
        desk.desktop.answer("j/layers", R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})");
        desk.ai.act(R"([{"do":"type","text":"shut"},{"do":"key","keys":"Enter"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.desktop.answer("j/layers", "{}");
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.log.contains("key Return") && desk.ai.answers[0].text.contains("a menu closes when they are asked"), qPrintable(desk.ai.answers[0].text));
    }

    void whatFollowsAChoiceInAMenuOfTheDesktop() {
        Desk desk;
        const auto menu = [&](bool open) { desk.desktop.answer("j/layers", open ? R"({"A":{"levels":{"3":[{"namespace":"omarchy-menu"}]}}})" : "{}"); };
        menu(true);
        ASKED(desk, "choose the first thing in this menu");
        // It can start anything, and until that is there the window under it has the keyboard.
        desk.ai.act(R"([{"do":"type","text":"note"},{"do":"click","x":570,"y":60,"target":"Notes"},{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTimer closes;
        connect(&closes, &QTimer::timeout, &closes, [&] {
            if (desk.pressed())
                menu(false);
        });
        closes.start(2);
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.pressed() && !desk.log.contains("typed hello"), qPrintable(desk.ai.answers[0].text));
        QVERIFY2(desk.ai.answers[0].text.contains("which window is in front"), qPrintable(desk.ai.answers[0].text));
        // What was typed there before the click isn't in the next one.
        closes.stop();
        menu(true);
        desk.log.clear();
        desk.ai.act(R"([{"do":"wait","amount":10}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        desk.ai.act(R"([{"do":"hover","x":570,"y":60},{"do":"key","keys":"Enter"}])", "3");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("detail").toString(), QString("The line that is lit up there now. Look at the menu first."));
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
        desk.eyes.holds = [&] {
            const QString all = desk.log.join(' ');
            Element now = all.contains("key Tab") || all.contains("typed Ann\n") ? second : first;
            now.focused = true;
            return now;
        };
        ASKED(desk, "fill in my name");
        desk.ai.act("[{\"do\":\"type\",\"element\":1,\"text\":\"" + text + "\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.log.contains("typed Smith"), qPrintable(desk.ai.answers[0].text.section("\n\n", 0, 0)));
    }

    void aMessageOfSeveralLinesIsWritten() {
        Desk desk;
        Element message = Desk::field("Message");
        message.role = "text area";
        message.focused = true;
        desk.eyes.elements = {message};
        desk.eyes.holds = [&] { return message; };
        ASKED(desk, "tell Ann I will be there, but don't send it");
        desk.ai.act(R"([{"do":"type","element":1,"text":"Hi Ann,\nsee you there"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text.section("\n\n", 0, 0)));
        const qsizetype first = desk.log.indexOf("typed Hi Ann,");
        QVERIFY2(first >= 0, qPrintable(desk.log.join(", ")));
        QCOMPARE(desk.log.mid(first, 3), QStringList({"typed Hi Ann,", "key shift+Return", "typed see you there"}));
    }

    // The keyboard goes back at the Enter that says yes, and that key would come
    // in as the user's own a moment later.
    void aYesByKeyIsNotTakingOver() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "send it");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.wantsKeyboard());
        QCOMPARE(desk.takeover.watching(), Takeover::Clicks);
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.pressed() && desk.ai.answers[0].ok);
    }

    void opensAFileByItsName() {
        Desk desk;
        desk.apps.files = {{"shopping list", {"/home/ann/Documents/shopping-list.odt"}}, {"report", {"/home/ann/a/report.odt", "/home/ann/b/report.pdf"}}};
        ASKED(desk, "open my shopping list");
        desk.ai.act(R"([{"do":"open","text":"shopping list"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text.section("\n\n", 0, 0)));
        QCOMPARE(desk.apps.launched, QStringList("/home/ann/Documents/shopping-list.odt"));
        // Which of the two is up to the AI, or the user.
        desk.ai.act(R"([{"do":"open","text":"report"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[1].ok);
        QVERIFY2(desk.ai.answers[1].text.contains("/home/ann/a/report.odt, /home/ann/b/report.pdf"), qPrintable(desk.ai.answers[1].text.section("\n\n", 0, 0)));
        QCOMPARE(desk.apps.launched.size(), 1);
    }

    void knowsWhichAppsThereAre() {
        Desk desk;
        desk.settings.setProvider("codex");
        desk.settings.setConsented("codex", true);
        const auto install = [&](const QString &file, const QByteArray &says) {
            QFile entry(desk.directory.filePath(file + ".desktop"));
            QVERIFY(entry.open(QFile::WriteOnly));
            entry.write("[Desktop Entry]\nType=Application\nExec=true\n" + says);
        };
        install("pinta", "Name=Pinta\nGenericName=Image Editor\n");
        install("notes", "Name=Notes\n");
        install("helper", "Name=Helper\nNoDisplay=true\n");
        install("org.keepassxc.KeePassXC", "Name=KeePassXC\n");
        ASKED(desk, "draw a circle");
        QVERIFY2(desk.ai.instructions.contains("never written as code\nNotes, Pinta (Image Editor)"), qPrintable(desk.ai.instructions.right(300)));
        QVERIFY(!desk.ai.instructions.contains("Helper") && !desk.ai.instructions.contains("KeePass"));
        // The same apps, the same instructions: nothing to set up again.
        const int setUps = desk.ai.setUps;
        emit desk.ai.turnFinished("Done.");
        ASKED(desk, "and a square");
        QCOMPARE(desk.ai.setUps, setUps);
    }

    void aTableIsTypedIntoASheet_data() {
        QTest::addColumn<QString>("role");
        QTest::addColumn<int>("tabs");
        QTest::addColumn<QString>("typed");
        QTest::newRow("a sheet") << "spreadsheet" << 1 << "typed a\tb\nc\td\n";
        // The keyboard went somewhere else since the picture.
        QTest::newRow("a field") << "text field" << 1 << "typed a";
        QTest::newRow("a field, and a lot") << "text field" << 20 << "";
    }
    void aTableIsTypedIntoASheet() {
        QFETCH(QString, role);
        QFETCH(int, tabs);
        QFETCH(QString, typed);
        Desk desk;
        Element sheet = Desk::field("Sheet Costs"), now;
        sheet.role = "spreadsheet";
        sheet.path = "/1";
        now = sheet;
        now.role = role;
        now.focused = true;
        desk.eyes.elements = {sheet};
        desk.eyes.holder = now;
        ASKED(desk, "make a table");
        const QByteArray tab = QByteArray("\\t").repeated(tabs);
        desk.ai.act("[{\"do\":\"key\",\"keys\":\"Escape\"},{\"do\":\"type\",\"text\":\"a" + tab + "b\\nc" + tab + "d\\n\"},{\"do\":\"key\",\"keys\":\"Tab\"},{\"do\":\"type\",\"text\":\"more\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const QString log = desk.log.join('|');
        QCOMPARE(log.contains("typed"), !typed.isEmpty());
        if (typed.isEmpty())
            QVERIFY(desk.ai.answers[0].text.contains("too many tabs"));
        else
            QVERIFY2(log.contains(typed) && log.contains("typed more"), qPrintable(log));
    }

    void aTextGoesToTheCellThatIsNamed() {
        Desk desk;
        Element sheet = Desk::field("Sheet Costs"), field = Desk::field("");
        sheet.role = "spreadsheet";
        sheet.path = "/1";
        sheet.focused = true;
        sheet.id = 2;
        sheet.box = QRect(1100, 660, 300, 200);
        field.path = "/2";
        field.focused = false;
        field.value = "A8";
        desk.eyes.elements = {field, sheet};
        // After Enter in that field the sheet has the keyboard again, as in Calc.
        desk.eyes.holds = [&desk, field, sheet] {
            Element there = desk.log.join('|').contains("typed B1") ? sheet : field;
            there.focused = true;
            return there;
        };
        ASKED(desk, "put a seven in B1");
        desk.ai.act(R"([{"do":"type","target":"B1","text":"7\n"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        const QString log = desk.log.join('|');
        QVERIFY2(log.contains(QRegularExpression("left down.*typed B1\n.*typed 7\n", QRegularExpression::DotMatchesEverythingOption)), qPrintable(log + desk.ai.answers[0].text));
        QVERIFY(desk.ai.answers[0].ok);
    }

    void aCellIsKnownByItsName_data() {
        QTest::addColumn<QByteArray>("target");
        QTest::addColumn<QString>("role");
        QTest::addColumn<bool>("pressed");
        QTest::newRow("the cell") << QByteArray("cell B3") << "cell" << true;
        QTest::newRow("a range from it") << QByteArray("B3:B13") << "cell" << true;
        QTest::newRow("another one") << QByteArray("B4") << "cell" << false;
        QTest::newRow("no cell") << QByteArray("Total") << "cell" << false;
        QTest::newRow("a button") << QByteArray("B3") << "button" << false;
    }
    void aCellIsKnownByItsName() {
        QFETCH(QByteArray, target);
        QFETCH(QString, role);
        QFETCH(bool, pressed);
        Desk desk;
        desk.eyes.same = false; // Other cells were filled in since.
        desk.eyes.instead = Desk::button("B3", role);
        ASKED(desk, "fill in the rate");
        desk.ai.act("[{\"do\":\"click\",\"x\":120,\"y\":120,\"target\":\"" + target + "\"}]");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.log.contains("left down"), pressed);
        QCOMPARE(desk.ai.answers[0].text.contains("looks different"), !pressed);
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
        // At once, and when that doesn't go either a moment later.
        desk.desktop.refused = "code:";
        desk.desktop.refusals = 2;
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
        desk.terminal();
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
        // Among people who play a game with it, not everything they say to each other is a guess.
        QVERIFY(desk.ai.sent[0].contains("only one that they give you counts") && desk.ai.sent[0].contains("Never fill in for them"));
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

    void aQuestionMayHaveARemarkBehindIt() {
        for (const char *answer : {"There are two. **Do you mean the newest?** I can also open both.", "Shall I send it?**", "Zal ik hem versturen? Hij is klaar. Zeg het maar."}) {
            Desk desk;
            desk.listens();
            desk.says("open that document");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            emit desk.ai.turnFinished(QString::fromUtf8(answer));
            desk.says("Ja.");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
        }
        // A question of long before the end isn't one any more.
        Desk desk;
        desk.listens();
        desk.says("what does it say there");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("It asks: who are you? Then it goes on. It names a town. That town is old. Nobody lives there.");
        desk.says("Ja.");
        QTest::qWait(100);
        QCOMPARE(desk.ai.sent.size(), 1);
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

    // To pass it on costs the AI all it was thinking, so that waits. Not right after the
    // request: then it may well be the rest of it.
    void onlyAnAsideCanWait() {
        Desk desk;
        desk.listens();
        desk.says("make a list of these");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.says("and sort them by name");
        QTRY_COMPARE(desk.ai.asides, QList<bool>{false});
        desk.ai.act(R"([{"do":"wait","amount":6000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.says("and put a line under it");
        QTRY_COMPARE(desk.ai.asides, (QList<bool>{false, true}));
    }

    void aCorrectionHoldsWhatIsLinedUp_data() {
        QTest::addColumn<QByteArray>("said");
        QTest::addColumn<bool>("aloud");
        QTest::addColumn<bool>("goesOn");
        QTest::newRow("typed") << QByteArray("Nee, niet die, de andere") << false << false;
        QTest::newRow("overheard") << QByteArray("No, not that one") << true << false;
        QTest::newRow("by name") << QByteArray("Omargo, wacht, eerst de linker") << true << false;
        QTest::newRow("only no") << QByteArray("Nee nee nee!") << true << false;
        QTest::newRow("more work") << QByteArray("and the second one as well") << true << true;
        QTest::newRow("more work, typed") << QByteArray("and the second one as well") << false << true;
    }
    void aCorrectionHoldsWhatIsLinedUp() {
        QFETCH(QByteArray, said);
        QFETCH(bool, aloud);
        QFETCH(bool, goesOn);
        Desk desk;
        desk.listens();
        ASKED(desk, "go down the list");
        QByteArray steps;
        for (int i = 0; i < 18; ++i)
            steps += R"({"do":"key","keys":"Down"},)";
        desk.ai.act('[' + steps + R"({"do":"key","keys":"End"}])");
        QTRY_VERIFY(desk.log.contains("key Down"));
        if (aloud)
            desk.says(said);
        else
            desk.assistant.ask(said);
        QCOMPARE(desk.ai.steered.size(), 1);
        QCOMPARE(desk.ai.asides, QList<bool>{aloud && goesOn});
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 10000);
        QCOMPARE(desk.log.contains("key End"), goesOn);
        QCOMPARE(desk.ai.answers[0].text.contains("the user had something to say."), !goesOn);
        // What was done is told as done, and the AI goes on with a fresh picture.
        QVERIFY(desk.ai.answers[0].text.startsWith("1. key Down: done"));
        QCOMPARE(desk.ai.answers[0].pictures, 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
    }

    // Not everybody begins with "no".
    void whatIsSaidWhileItWorksIsSorted_data() {
        QTest::addColumn<QString>("meant");
        QTest::addColumn<double>("chance");
        QTest::addColumn<bool>("aloud");
        QTest::addColumn<bool>("passedOn");
        QTest::addColumn<QString>("then"); // "on", "held" or "stopped"
        for (const bool aloud : {false, true}) {
            const char *how = aloud ? "overheard" : "typed";
            QTest::addRow("a correction, %s", how) << "correct" << 0.8 << aloud << true << "held";
            QTest::addRow("more work, %s", how) << "add" << 0.9 << aloud << true << "on";
            QTest::addRow("how far, %s", how) << "how_far" << 0.95 << aloud << false << "on";
            QTest::addRow("maybe how far, %s", how) << "how_far" << 0.8 << aloud << true << "on";
            QTest::addRow("maybe a stop, %s", how) << "stop" << 0.8 << aloud << true << "on";
            QTest::addRow("another question, %s", how) << "other" << 0.99 << aloud << true << "on";
            QTest::addRow("no answer, %s", how) << "" << 0.0 << aloud << true << "on";
        }
        // In the room "that will do" can be about the soup, so there the AI has a look first.
        QTest::newRow("a stop, typed") << "stop" << 0.95 << false << false << "stopped";
        QTest::newRow("a stop, overheard") << "stop" << 0.95 << true << true << "held";
        QTest::newRow("dinner, typed") << "talk" << 0.95 << false << true << "on";
        QTest::newRow("dinner, overheard") << "talk" << 0.95 << true << false << "on";
    }
    void whatIsSaidWhileItWorksIsSorted() {
        QFETCH(QString, meant);
        QFETCH(double, chance);
        QFETCH(bool, aloud);
        QFETCH(bool, passedOn);
        QFETCH(QString, then);
        Desk desk;
        desk.listens();
        ASKED(desk, "put the days in the list");
        desk.weighs({});
        desk.small.means(meant, chance);
        if (meant.isEmpty())
            desk.small.after = -1;
        QByteArray steps;
        for (int i = 0; i < 18; ++i)
            steps += R"({"do":"key","keys":"Down"},)";
        desk.ai.act('[' + steps + R"({"do":"key","keys":"End"}])");
        QTRY_VERIFY(desk.log.contains("key Down"));
        const qsizetype asked = desk.small.bodies.size();
        const QByteArray words = "they should go in the other column";
        if (aloud)
            desk.says(words);
        else
            desk.assistant.ask(words);
        QTRY_COMPARE(desk.small.bodies.size(), asked + 1);
        const QString state = desk.small.bodies.last()["input"].toString();
        QVERIFY2(state.contains("put the days in the list") && state.contains(words), qPrintable(state));
        if (then == "stopped") {
            QTRY_VERIFY(!desk.assistant.busy());
            QVERIFY(desk.ai.steered.isEmpty() && !desk.log.contains("key End"));
            return;
        }
        if (meant == "how_far" && !passedOn) {
            QTRY_VERIFY2(desk.assistant.property("howFar").toString().contains("not finished yet") || desk.assistant.property("howFar").toString().contains("begun"), qPrintable(desk.assistant.property("howFar").toString()));
            QCOMPARE(desk.assistant.request(), QString("put the days in the list"));
        }
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 10000);
        QCOMPARE(desk.ai.steered.size(), passedOn ? 1 : 0);
        if (passedOn)
            QVERIFY(desk.ai.steered[0].startsWith(words));
        QCOMPARE(desk.log.contains("key End"), then == "on");
        QCOMPARE(desk.ai.answers[0].text.contains("the user had something to say."), then == "held");
        QCOMPARE(desk.ai.interrupted, 0);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
    }

    // They took the mouse, or Omargo asked something, in the tenths of a second that the
    // small model took over what they had said before that.
    void whatWasSaidBeforeIsNoAnswer_data() {
        QTest::addColumn<QString>("meant");
        QTest::addColumn<bool>("aloud");
        QTest::addColumn<bool>("asks");
        QTest::addColumn<bool>("passedOn");
        QTest::addColumn<bool>("stays");
        for (const bool asks : {false, true}) {
            const char *what = asks ? "a question" : "a break";
            QTest::addRow("dinner, and %s", what) << "talk" << true << asks << false << true;
            QTest::addRow("more work in the room, and %s", what) << "add" << true << asks << true << true;
            QTest::addRow("more work, and %s", what) << "add" << false << asks << true << true;
            QTest::addRow("how far, and %s", what) << "how_far" << false << asks << false << true;
            QTest::addRow("a correction in the room, and %s", what) << "correct" << true << asks << true << true;
        }
        QTest::newRow("a correction, and a break") << "correct" << false << false << true << true;
        // That is what it asks about.
        QTest::newRow("a correction, and a question") << "correct" << false << true << true << false;
    }
    void whatWasSaidBeforeIsNoAnswer() {
        QFETCH(QString, meant);
        QFETCH(bool, aloud);
        QFETCH(bool, asks);
        QFETCH(bool, passedOn);
        QFETCH(bool, stays);
        Desk desk;
        desk.debugLog.set(true);
        desk.listens();
        desk.eyes.elements = {Desk::button("Delete")};
        ASKED(desk, "put the days in the list");
        desk.weighs({});
        desk.small.means(meant);
        desk.small.after = 300;
        const qsizetype asked = desk.small.bodies.size();
        const QByteArray words = "they should go in the other column";
        if (aloud)
            desk.says(words);
        else
            desk.assistant.ask(words);
        QTRY_COMPARE(desk.small.bodies.size(), asked + 1);
        if (asks)
            desk.ai.act(R"([{"do":"click","element":1}])");
        else
            desk.assistant.pause();
        const QString now = asks ? "confirming" : "paused";
        QTRY_COMPARE(desk.assistant.state(), now);
        QVERIFY(desk.ai.steered.isEmpty());
        QTRY_VERIFY(desk.logged().contains("the small model about what was said"));
        QTest::qWait(150);
        QCOMPARE(desk.ai.steered.size(), passedOn ? 1 : 0);
        QCOMPARE(desk.assistant.state() == now, stays);
        QVERIFY(!desk.pressed());
        if (!stays)
            QTRY_COMPARE(desk.ai.answers.size(), 1);
    }

    // The next thing they say is no part of what they stopped.
    void aSortedStopLeavesWhatTheySayNext() {
        Desk desk;
        desk.listens();
        ASKED(desk, "put the days in the list");
        desk.weighs({});
        desk.small.means("stop");
        desk.small.after = 300;
        const qsizetype asked = desk.small.bodies.size();
        desk.says("omargo forget about all of this");
        QTRY_COMPARE(desk.small.bodies.size(), asked + 1);
        desk.assistant.startListening();
        QCOMPARE(desk.assistant.state(), QString("listening"));
        QTRY_VERIFY(!desk.assistant.busy() || desk.ai.interrupted > 0);
        QTest::qWait(100);
        QCOMPARE(desk.assistant.state(), QString("listening"));
    }

    // Nobody would see what became of it.
    void whatWasAskedAtTheVeryEndIsStillAnswered_data() {
        QTest::addColumn<QString>("meant");
        QTest::addColumn<bool>("goesOn");
        QTest::newRow("a question") << "other" << true;
        QTest::newRow("no answer") << "" << true;
        QTest::newRow("dinner") << "talk" << false;
        QTest::newRow("a stop") << "stop" << false;
    }
    void whatWasAskedAtTheVeryEndIsStillAnswered() {
        QFETCH(QString, meant);
        QFETCH(bool, goesOn);
        Desk desk;
        desk.debugLog.set(true);
        desk.listens();
        ASKED(desk, "what are the two largest planets");
        desk.weighs({});
        desk.small.means(meant);
        desk.small.after = meant.isEmpty() ? -1 : 300;
        const qsizetype asked = desk.small.bodies.size();
        desk.says("and what was the second one called");
        QTRY_COMPARE(desk.small.bodies.size(), asked + 1);
        emit desk.ai.textDelta("Jupiter and Saturn.");
        emit desk.ai.turnFinished({});
        QTRY_VERIFY(desk.logged().contains("the small model about what was said"));
        if (goesOn) {
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            QVERIFY2(desk.ai.sent[1].contains("and what was the second one called"), qPrintable(desk.ai.sent[1]));
            return;
        }
        QTest::qWait(400);
        QCOMPARE(desk.ai.sent.size(), 1);
        QVERIFY(!desk.assistant.busy());
    }

    // The keyring asks for its password, and they don't look at it.
    void aLockedKeyringHoldsNothingUp() {
        Desk desk;
        ASKED(desk, "put the days in the list");
        desk.settings.setDecides("gemini");
        desk.settings.setProviderOption("gemini-decision", "key", "saved");
        desk.secrets.locked = true;
        desk.assistant.ask("do the second one too");
        desk.assistant.ask("no, not that one");
        QTest::qWait(300);
        QCOMPARE(desk.ai.steered.size(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.steered.size(), 2, 2500);
        QVERIFY(desk.ai.steered[0].startsWith("do the second") && desk.ai.steered[1].startsWith("no, not"));
    }

    void whatIsSortedKeepsItsOrder() {
        Desk desk;
        ASKED(desk, "put the days in the list");
        desk.weighs({});
        desk.small.means("add");
        desk.small.after = 150;
        desk.assistant.ask("first the one with the mondays");
        desk.assistant.ask("sundays");
        desk.assistant.ask("then the one with the tuesdays");
        QTRY_COMPARE(desk.ai.steered.size(), 3);
        QVERIFY(desk.ai.steered[0].startsWith("first") && desk.ai.steered[1].startsWith("sundays") && desk.ai.steered[2].startsWith("then"));
        // A stop waits for nothing, and goes for what was still being sorted.
        desk.assistant.ask("and one for the holidays");
        desk.assistant.ask("stop");
        QVERIFY(!desk.assistant.busy());
        QTest::qWait(400);
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.ai.steered.size(), 3);
        QCOMPARE(desk.ai.sent.size(), 1);
    }

    // It is a request of its own by then.
    void whatIsSortedOutlivesTheTask() {
        Desk desk;
        ASKED(desk, "put the days in the list");
        desk.weighs({});
        desk.small.means("add");
        desk.small.after = 200;
        desk.assistant.ask("and make a drawing of the week");
        emit desk.ai.textDelta("All of them are there.");
        emit desk.ai.turnFinished({});
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("and make a drawing of the week"), qPrintable(desk.ai.sent[1]));
    }

    // It was only having a look whether that is still there.
    void aCorrectionComesBeforeTheClick() {
        Desk desk;
        const Element save = Desk::button("Save");
        desk.eyes.elements = {save};
        ASKED(desk, "click it for me");
        desk.eyes.finds = [&](const QPoint &, const Element &) {
            desk.assistant.ask("Nee, niet die");
            return save;
        };
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains("not done, because the user had something to say."), qPrintable(desk.ai.answers[0].text));
        QVERIFY(!desk.pressed());
        QCOMPARE(desk.assistant.stepCount(), 0);
    }

    // Said while the AI is still writing its first step: that step is the old one, and
    // nobody has told the AI yet when it comes.
    void aCorrectionComesBeforeTheFirstStep_data() {
        QTest::addColumn<QByteArray>("said");
        QTest::addColumn<bool>("aloud");
        QTest::addColumn<bool>("goesOn");
        QTest::newRow("typed") << QByteArray("No, use the other field instead") << false << false;
        QTest::newRow("overheard") << QByteArray("Nee, niet die") << true << false;
        // What only comes on top costs no extra turn.
        QTest::newRow("more work") << QByteArray("and the second one as well") << false << true;
        QTest::newRow("more work, overheard") << QByteArray("and the second one as well") << true << true;
    }
    void aCorrectionComesBeforeTheFirstStep() {
        QFETCH(QByteArray, said);
        QFETCH(bool, aloud);
        QFETCH(bool, goesOn);
        Desk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Save")};
        ASKED(desk, "please make a draft");
        if (aloud)
            desk.says(said);
        else
            desk.assistant.ask(said);
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        // Two calls in one answer are both from before it.
        desk.ai.act(R"([{"do":"click","element":1}])");
        desk.ai.act(R"([{"do":"key","keys":"End"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(desk.pressed(), goesOn);
        QCOMPARE(desk.log.contains("key End"), goesOn);
        QCOMPARE(desk.ai.answers[0].text.contains("the user had something to say."), !goesOn);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.ai.interrupted, 0);
        // By now it knows, so the next one counts.
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(desk.ai.answers[2].ok && desk.log.contains("key Down"));
    }

    // The AI was writing its last words, so it is asked again with the correction in
    // hand. What it calls then is the answer to that, and was refused once more.
    void whatAnswersACorrectionIsDone() {
        Desk desk;
        desk.listens();
        ASKED(desk, "please open the second one");
        desk.ai.act(R"([{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.textDelta("[done] I opened the second one.");
        desk.says("No, the other one.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        emit desk.ai.caughtUp();
        desk.ai.act(R"([{"do":"key","keys":"Up"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok && desk.log.contains("key Up"), qPrintable(desk.ai.answers[1].text));
    }

    // It has just done something and is looking how that went: what the AI writes
    // after that comes with the correction, and what it wrote along with it doesn't.
    void aCorrectionComesBetweenTwoSteps() {
        for (const bool another : {false, true}) {
            Desk desk;
            desk.eyes.elements = {Desk::button("Save")};
            ASKED(desk, "please make a draft");
            desk.eyes.takes = 150;
            desk.ai.act(R"([{"do":"key","keys":"Down"}])");
            if (another)
                desk.ai.act(R"([{"do":"key","keys":"End"}])", "2");
            const int looks = desk.eyes.looks;
            QTRY_VERIFY(desk.eyes.looks > looks);
            desk.assistant.ask("No, use the other field instead");
            QTRY_COMPARE(desk.ai.answers.size(), another ? 2 : 1);
            QVERIFY(desk.ai.answers[0].ok && desk.log.contains("key Down") && !desk.log.contains("key End"));
            desk.ai.act(R"([{"do":"key","keys":"Home"}])", "3");
            QTRY_COMPARE(desk.ai.answers.size(), another ? 3 : 2);
            QVERIFY(desk.ai.answers.last().ok && desk.log.contains("key Home"));
        }
    }

    // "Wait", and then what it should be: the step that was on its way is from
    // before that, whether it comes during the wait or after it.
    void whatWasOnItsWayIsNotDoneAfterAWait() {
        Desk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Save")};
        ASKED(desk, "please make a draft");
        desk.says("Wacht even.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        desk.says("the other field");
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && desk.ai.answers[0].text.contains("the user had something to say."));

        // Only "go on" changes nothing about it.
        desk.says("Wacht even.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        desk.says("Ga door.");
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_VERIFY(desk.pressed());
    }

    // A video about the program next to it says "press Save" as well, and somebody
    // in the room can say it to somebody else.
    void aNamedButtonIsNotForAFilm_data() {
        QTest::addColumn<QByteArray>("who");
        QTest::addColumn<bool>("presses");
        QTest::newRow("the user") << QByteArray("user") << true;
        QTest::newRow("a film") << QByteArray("film") << false;
        QTest::newRow("the user, by name, over a film") << QByteArray("name") << true;
        QTest::newRow("in a conversation") << QByteArray("talk") << false;
    }
    void aNamedButtonIsNotForAFilm() {
        QFETCH(QByteArray, who);
        QFETCH(bool, presses);
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        desk.listens();
        int before = 0;
        if (who == "talk") {
            for (; before < 2; ++before) {
                desk.says("did you feed the cat yet?");
                QTRY_COMPARE(desk.ai.sent.size(), before + 1);
                emit desk.ai.turnFinished("[not for me]");
            }
        }
        desk.microphone.others = who == "film" || who == "name";
        desk.says(who == "name" ? "Omargo, press Save" : "press Save");
        if (presses) {
            QTRY_VERIFY(desk.pressed());
            QVERIFY(desk.ai.sent.isEmpty());
        } else {
            // The AI weighs whether it was meant for Omargo.
            QTRY_COMPARE(desk.ai.sent.size(), before + 1);
            QVERIFY(desk.ai.sent.last().contains("press Save") && desk.ai.sent.last().contains("[not for me]"));
            QVERIFY(!desk.pressed());
        }
    }

    void stopMeansStopHoweverOften() {
        for (const char *said : {"Stop, stop, stop!", "Stop nou.", "Nee, stop!"}) {
            Desk desk;
            desk.listens();
            desk.says("do two things here");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.says(said);
            QVERIFY2(!desk.assistant.busy(), said);
            QCOMPARE(desk.ai.interrupted, 1);
            // Typed, or with the shortcut held.
            desk.assistant.ask("do two things here");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            desk.assistant.ask(said);
            QVERIFY2(!desk.assistant.busy(), said);
        }
    }

    void afterWaitTheNextIsForOmargo() {
        Desk desk;
        desk.listens();
        desk.says("do two things here");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":4000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.says("Wacht even.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(desk.assistant.toldToWait());
        // Not when it can be a video.
        desk.microphone.others = true;
        desk.says("make them all green");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(desk.ai.steered.isEmpty());
        desk.microphone.others = false;
        desk.microphone.play(FakeMicrophone::hiss(1));
        desk.says("make them blue as well");
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.ai.steered.size(), 1);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains("said to wait") && !desk.ai.answers[0].text.contains("took over"), qPrintable(desk.ai.answers[0].text));

        // And a no ends it, as it does after a take-over.
        desk.says("Hold on.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        // What the AI wanted in the meantime wasn't done, and it hears why.
        desk.ai.act(R"([{"do":"key","keys":"Down"}])", "2");
        desk.ai.act(R"([{"do":"key","keys":"End"}])", "3");
        desk.says("Ga door.");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        for (const FakeEngine::Answer &answer : std::as_const(desk.ai.answers))
            QVERIFY2(answer.text.contains("said to wait") && !answer.text.contains("took over"), qPrintable(answer.text));
        QVERIFY(desk.log.isEmpty());
        desk.says("Hold on.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        desk.says("Laat maar.");
        QVERIFY(!desk.assistant.busy());
    }

    void afterATakeOverItSaysHowToGoOn() {
        Desk desk;
        desk.listens();
        desk.says("do two things here");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":4000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(!desk.assistant.toldToWait() && !desk.assistant.missesName());
        desk.says("make them blue as well");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(desk.assistant.missesName());
        // With music on, only its name makes it the user.
        desk.microphone.others = true;
        desk.says("Ga door.");
        QCOMPARE(desk.assistant.state(), QString("paused"));
        desk.says("Omargo, ga door.");
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(!desk.assistant.missesName());
    }

    // In the middle of a conversation a passing remark had a mailbox opened,
    // because that would have helped.
    void takesLessForItselfInAConversation() {
        Desk desk;
        desk.listens();
        const auto isStrict = [&] { return desk.ai.sent.last().contains("wasn't for you either"); };
        for (int times = 1; times <= 3; ++times) {
            desk.says("they sent the offer");
            QTRY_COMPARE(desk.ai.sent.size(), times);
            QVERIFY(desk.ai.sent.last().contains("answer with exactly [not for me]"));
            QCOMPARE(isStrict(), times > 2);
            emit desk.ai.turnFinished("[not for me]");
        }
        // It was for Omargo, so that is over.
        for (int times = 4; times <= 5; ++times) {
            desk.says("open the first tab");
            QTRY_COMPARE(desk.ai.sent.size(), times);
            QCOMPARE(isStrict(), times == 4);
            emit desk.ai.turnFinished("[done] It is open.");
        }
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
    void goesByItsNameDuringAConversation() {
        Desk desk;
        desk.listens();
        for (int i = 1; i <= 8; ++i) {
            QVERIFY(!desk.assistant.nameFirst());
            desk.says("and then I told her that");
            QTRY_COMPARE(desk.ai.sent.size(), i);
            emit desk.ai.turnFinished("[not for me]");
        }
        QVERIFY(desk.assistant.listening() && desk.microphone.isOpen && desk.assistant.nameFirst());
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown() && desk.assistant.answer().contains("say “Omargo” first"));
        desk.assistant.hide();
        // The AI hears none of it any more, nor is anything done for it.
        const int looks = desk.eyes.looks;
        for (const char *said : {"and what did she say", "Volume up.", "Okay."})
            desk.says(said);
        QTest::qWait(100);
        QCOMPARE(desk.ai.sent.size(), 8);
        QCOMPARE(desk.eyes.looks, looks);
        QVERIFY(desk.log.isEmpty());
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QCOMPARE(desk.history.recent().size(), 0);

        desk.says("Omargo, what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 9);
        QVERIFY(!desk.assistant.nameFirst());
        emit desk.ai.turnFinished("A page.");
        desk.says("and who made it?");
        QTRY_COMPARE(desk.ai.sent.size(), 10);
    }

    // Also when Voxtype is gone by then, and an AI that hears could be asked.
    void withoutItsNameTheAiHearsNothing() {
        Desk desk;
        desk.providers.takesSound = true;
        desk.listens();
        for (int i = 1; i <= 8; ++i) {
            desk.says("and then I told her that");
            QTRY_COMPARE(desk.ai.sent.size(), i);
            emit desk.ai.turnFinished("[not for me]");
        }
        QVERIFY(desk.assistant.nameFirst());
        QFile::remove(desk.directory.path() + "/transcribe");
        desk.microphone.say();
        QTest::qWait(100);
        QCOMPARE(desk.ai.sent.size(), 8);
        QVERIFY(desk.assistant.listening() && desk.assistant.nameFirst());
        // Turned off and on, it listens to everything again.
        desk.assistant.listen(false);
        desk.assistant.listen(true);
        QVERIFY(!desk.assistant.nameFirst());
    }

    // Without the words nobody can tell whether its name was in it.
    void stopsListeningToAConversation() {
        Desk desk;
        desk.providers.takesSound = true;
        desk.listens();
        QFile::remove(desk.directory.path() + "/transcribe");
        for (int i = 1; i <= 8; ++i) {
            QVERIFY(desk.assistant.listening());
            desk.microphone.say();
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
        QTest::newRow("yes, with what was asked") << QByteArray("Ja, sluit maar.") << false << "yes";
        QTest::newRow("yes, go ahead") << QByteArray("Yeah, go ahead.") << false << "yes";
        QTest::newRow("only what was asked") << QByteArray("Close it.") << false << "yes";
        QTest::newRow("only what was asked, in Dutch") << QByteArray("Sluit maar.") << false << "yes";
        QTest::newRow("a correction, by name") << QByteArray("Omargo, nee, de andere") << false << "more";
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
            for (const char *other : {"Shall we have lunch in a minute", "Okay."}) {
                desk.says(other);
                QCOMPARE(desk.assistant.state(), QString("confirming"));
                QCOMPARE(desk.assistant.confirmation().value("note").toString(), note);
            }
            // Whatever they say to somebody else, the time goes on.
            QVERIFY(desk.assistant.confirmation().value("seconds").toInt() < 44);
            // As short as an answer it may have been one, so they see what arrived. Three
            // times, and then it is talk after all.
            for (int time = 1; time <= 4; ++time) {
                desk.says("The window");
                QCOMPARE(desk.assistant.state(), QString("confirming"));
                QCOMPARE(desk.assistant.confirmation().value("note").toString(), "I heard “The window”. " + note);
                QCOMPARE(desk.assistant.confirmation().value("missed").toInt(), std::min(time, 3));
            }
            // Neither a yes nor a no, and it may be meant for this. Then they get all the
            // time again, and see that it didn't count.
            for (const char *other : {"Yes, but that is the wrong one", "Omargo, close the other one", "Ja, stuur maar", "Ja maar"}) {
                desk.says(other);
                QCOMPARE(desk.assistant.state(), QString("confirming"));
                QVERIFY2(desk.assistant.confirmation().value("note").toString().contains("a yes or a no"), other);
                QVERIFY2(desk.assistant.confirmation().value("missed").toInt() > 0 && desk.assistant.confirmation().value("seconds").toInt() >= 44, other);
            }
            // And so does somebody who is still looking.
            QTest::qWait(2200);
            QVERIFY(desk.assistant.confirmation().value("seconds").toInt() < 44);
            desk.says("Wacht even.");
            QVERIFY(desk.assistant.confirmation().value("seconds").toInt() >= 44);
            // A video could say it as well.
            desk.microphone.others = true;
            desk.says("Yes.");
            QTest::qWait(100);
            QCOMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("Something else is making a sound. Hold the shortcut and say yes, or click."));
            QVERIFY(desk.ai.steered.isEmpty() && desk.ai.answers.isEmpty());
            // And holding the shortcut works, as that says.
            desk.hears("yes");
            desk.assistant.press(true);
            QTRY_COMPARE(desk.assistant.state(), QString("listening"));
            desk.microphone.say();
            desk.assistant.press(false);
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok && desk.assistant.listening());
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

    // Whoever reads "Versturen" on the button says that, and not "yes".
    void theNameOfTheButtonIsAnAnswer_data() {
        QTest::addColumn<bool>("yes");
        QTest::newRow("Versturen") << true;
        QTest::newRow("Klik maar op versturen") << true;
        QTest::newRow("Niet versturen") << false;
        QTest::newRow("Versturen naar Anna") << false;
    }
    void theNameOfTheButtonIsAnAnswer() {
        QFETCH(bool, yes);
        Desk desk;
        desk.eyes.elements = {Desk::button("Versturen")};
        desk.listens();
        desk.says("answer that mail for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(3700);
        desk.says(QTest::currentDataTag());
        if (yes)
            QTRY_VERIFY(desk.pressed());
        QTest::qWait(100);
        QCOMPARE(desk.pressed(), yes);
    }

    // "Yes", and a moment later "but not that one": it waits long enough for that.
    void aYesMayGoOn() {
        for (const char *said : {"Ja.", "Ga door."}) {
            Desk desk;
            desk.listens();
            desk.says("tidy this up for me");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QTest::qWait(2700);
            desk.hears(said);
            desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
            QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
            desk.microphone.play(FakeMicrophone::hiss(0.3));
            QCOMPARE(desk.assistant.state(), QString("confirming"));
            desk.microphone.play(FakeMicrophone::hiss(0.4));
            QVERIFY2(desk.assistant.state() != "confirming", said);
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok);
        }
    }

    // `omargo ask` can't answer a question, and what it says is no refusal.
    void somethingElseThanAnAnswerIsNoRefusal() {
        for (const char *said : {"close the other one", "yes"}) {
            Desk desk;
            ASKED(desk, "tidy this up for me");
            desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            desk.assistant.ask(said);
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(!desk.ai.answers[0].ok);
            QVERIFY(desk.ai.answers[0].text.contains("something else instead of yes or no") && !desk.ai.answers[0].text.contains("said no"));
            QCOMPARE(desk.ai.steered.size(), 1);
        }
    }

    void enoughOnlySilencesIt() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        for (const char *said : {"Genoeg.", "Wees stil.", "That is enough."}) {
            desk.says("what is this?");
            const qsizetype sent = desk.ai.sent.size();
            QTRY_VERIFY(sent > 0 && desk.assistant.busy());
            emit desk.ai.turnFinished("A page about birds.");
            QVERIFY(desk.speaker.speaking());
            desk.says(said);
            QVERIFY2(!desk.speaker.speaking(), said);
            QTest::qWait(50);
            QCOMPARE(desk.ai.sent.size(), sent);
            QVERIFY(!desk.assistant.busy() && desk.assistant.listening());
        }
        // With nothing to silence it is a sentence like any other.
        const qsizetype sent = desk.ai.sent.size();
        QTest::qWait(3500);
        desk.says("Genoeg.");
        QTRY_COMPARE(desk.ai.sent.size(), sent + 1);
    }

    // "De eerste" after "De eerste of de tweede?" is an answer, when the speakers
    // are taken out of what the microphone hears.
    void whatIsSaidAfterItSpokeIsNoEcho() {
        Desk desk;
        desk.speaks();
        desk.microphone.echoless = true;
        desk.listens();
        desk.says("open that document");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("De eerste of de tweede?");
        QTRY_VERIFY(!desk.speaker.speaking());
        // What the pretended microphone plays at once counts as 1.3 seconds.
        QTest::qWait(1350);
        desk.says("De eerste.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].startsWith("De eerste."));
    }

    void thePanelComesWhereItWasAsked() {
        const auto on = [](Desk &desk, bool second) {
            desk.desktop.answer("j/monitors", QByteArray(R"([{"id":0,"name":"A","width":2000,"height":1000,"x":0,"y":500,"scale":1,"transform":0,"focused":)") + (second ? "false" : "true")
                                + R"(,"activeWorkspace":{"name":"1"},"specialWorkspace":{"name":""}},
                {"id":1,"name":"B","width":2000,"height":1000,"x":2000,"y":0,"scale":1,"transform":0,"focused":)" + (second ? "true" : "false")
                                + R"(,"activeWorkspace":{"name":"5"},"specialWorkspace":{"name":""}}])");
        };
        Desk desk;
        desk.listens();
        QCOMPARE(desk.assistant.screen(), QString("A"));
        on(desk, true);
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        // Whatever has the keyboard by then.
        on(desk, false);
        emit desk.ai.turnFinished("A page.");
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.screen(), QString("B"));
        // It isn't pulled away from who reads it.
        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("[not for me]");
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.screen(), QString("B"));
        desk.says("and tidy it up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(!desk.assistant.shown());
        on(desk, true);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.screen(), QString("A"));
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("Left as it was.");
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.screen(), QString("A"));
    }

    void theAiHearsWhatWasDoneWithoutIt() {
        Desk desk;
        desk.install("Signal");
        desk.settings.setPrivateApps({"signal"});
        desk.assistant.ask("volume up");
        QTRY_COMPARE(desk.assistant.answer(), QString("Volume up"));
        desk.assistant.ask("move this window to workspace 3");
        QTRY_COMPARE(desk.assistant.answer(), QString("To workspace 3"));
        // An app that is kept private is nobody's business, however it was opened.
        desk.assistant.ask("open Signal");
        QTRY_VERIFY(desk.apps.launched.contains("signal.desktop") && !desk.assistant.busy());
        desk.desktop.answer("j/binds", R"([{"modmask":64,"submap":"","key":"G","keycode":0,"description":"Talk to friends","dispatcher":""}])");
        desk.desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"signal\"");
        desk.assistant.ask("Talk to friends");
        QTRY_VERIFY(desk.log.contains("key super+G") && !desk.assistant.busy());
        desk.desktop.answers["j/clients"].replace("\"class\":\"signal\"", "\"class\":\"browser\"");
        QVERIFY(desk.ai.sent.isEmpty());
        desk.assistant.ask("make it 4");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        const QString sent = desk.ai.sent[0];
        QVERIFY2(sent.contains("Volume up.)") && sent.contains("To workspace 3 (in browser).)") && sent.contains("seconds ago"), qPrintable(sent));
        QVERIFY2(!sent.contains("ignal") && !sent.contains("friends"), qPrintable(sent));
        QVERIFY(sent.indexOf("Volume up") < sent.indexOf("To workspace 3"));
        emit desk.ai.turnFinished("Done.");
        // Once is enough, and a new conversation begins with nothing.
        desk.assistant.ask("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!desk.ai.sent[1].contains("To workspace 3"));
        emit desk.ai.turnFinished("A page.");
        desk.assistant.ask("move this window to workspace 3");
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.startOver();
        desk.assistant.ask("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(!desk.ai.sent[2].contains("To workspace 3"));
    }

    void undoThatIsAboutWhatWasDone() {
        Desk desk;
        // Nothing yet, so it is about what the user did.
        desk.assistant.ask("undo that");
        QTRY_COMPARE(desk.log.count("key ctrl+z"), 1);
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.ask("volume up");
        QTRY_VERIFY(desk.log.contains("key XF86AudioRaiseVolume"));
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.ask("maak dat ongedaan");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.ai.sent[0].contains("The last thing Omargo did") && desk.ai.sent[0].contains("Volume up"), qPrintable(desk.ai.sent[0]));
        QCOMPARE(desk.log.count("key ctrl+z"), 1);
        emit desk.ai.turnFinished("Done.");
        // Without a "that" it is only the key.
        desk.assistant.ask("undo");
        QTRY_COMPARE(desk.log.count("key ctrl+z"), 2);
        QTRY_VERIFY(!desk.assistant.busy());

        // What was typed there is taken back at once.
        desk.eyes.elements = {Desk::field("Note")};
        desk.assistant.ask("write hello there");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("Done.");
        desk.assistant.ask("undo that");
        QTRY_COMPARE(desk.log.count("key ctrl+z"), 3);
        QTRY_VERIFY(!desk.assistant.busy());
        QCOMPARE(desk.ai.sent.size(), 2);
        // But not from another window.
        desk.desktop.bringForward("0x1");
        desk.assistant.ask("undo that");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY2(desk.ai.sent[2].contains("Undo (in browser). That is probably what they mean."), qPrintable(desk.ai.sent[2]));
        QCOMPARE(desk.log.count("key ctrl+z"), 3);
    }

    // The voice can come a while after the question is on the screen.
    void whatWasAnsweredIsNotAskedAloud() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.speaker.speaking());
        desk.assistant.confirm(false);
        QVERIFY(!desk.speaker.speaking());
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
        QTRY_VERIFY(!desk.assistant.busy());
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

    // What was said while the sound had to stay here never goes out, whatever is
    // chosen by the time that it is asked again.
    void whatStayedHereStaysHere() {
        Desk desk;
        desk.providers.takesSound = true;
        desk.settings.setHearing("here");
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.ai.sounds.last(), 0);
        emit desk.ai.failed(Engine::Problem::Unreachable, "No connection.");
        QCOMPARE(desk.assistant.state(), QString("problem"));
        desk.settings.setHearing("ai");
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QCOMPARE(desk.ai.sounds.last(), 0);
        QVERIFY(desk.ai.sent[1].contains("what is this?"));
        desk.assistant.stop();
        // From here on it is what they chose.
        desk.says("and what is that?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QCOMPARE(desk.ai.sounds.last(), 1);
        // And what went out before they changed their mind doesn't go once more.
        emit desk.ai.failed(Engine::Problem::Unreachable, "No connection.");
        desk.settings.setHearing("here");
        desk.settings.setHearing("ai");
        desk.assistant.retry();
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        QCOMPARE(desk.ai.sounds.last(), 0);
        QVERIFY(desk.ai.sent[3].contains("and what is that?"));
    }

    // Signing in is answered like anything else. What costs money, or lets somebody
    // in, takes a hand, and then the strip says so at once.
    void someQuestionsTakeAHand_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("spoken");
        QTest::newRow("sign in") << "Log in" << true;
        QTest::newRow("sign out") << "Sign out" << true;
        QTest::newRow("pay") << "Pay now" << false;
        QTest::newRow("access") << "Allow" << false;
        QTest::newRow("a password") << "Change password" << false;
    }
    void someQuestionsTakeAHand() {
        QFETCH(QString, name);
        QFETCH(bool, spoken);
        Desk desk;
        desk.debugLog.set(true);
        desk.listens();
        desk.eyes.elements = {Desk::button(name)};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("note").toString(), spoken ? QString("Say yes or no, or click.") : QString("Click or press a key for this one."));
        QTest::qWait(3700);
        desk.says("Yes.");
        if (spoken) {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok && desk.pressed());
            return;
        }
        QTest::qWait(100);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        const QVariantMap question = desk.assistant.confirmation();
        QCOMPARE(question.value("note").toString(), QString("I heard you, but this one takes a click or a key."));
        QVERIFY(question.value("missed").toInt() == 1 && question.value("seconds").toInt() >= 44);
        QVERIFY2(desk.logged().contains("nothing came of that: it was a yes, but this question takes a click or a key"), qPrintable(desk.logged()));
        // What anybody says is nobody's business, only that it was no answer.
        desk.says("Anna told me about her operation yesterday");
        QTRY_VERIFY(desk.logged().contains("nothing came of that: it wasn't a yes or a no"));
        QVERIFY(!desk.logged().contains("operation"));
        // A no is always good.
        desk.says("No.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
    }

    // Who only hears the question hears as well that saying yes is no use.
    void aQuestionSaysAloudThatItTakesAHand() {
        for (const bool pays : {false, true}) {
            Desk desk;
            desk.speaks();
            desk.settings.setSpeaks(true);
            desk.listens();
            desk.eyes.elements = {Desk::button(pays ? "Pay now" : "Log in")};
            desk.says("tidy this up for me");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(R"([{"do":"click","element":1}])");
            QTRY_VERIFY(!desk.spoken().isEmpty());
            QCOMPARE(desk.spoken().contains("This one takes a click or a key."), pays);
        }
    }

    // It was still being written down when they chose something else.
    void whatIsOnItsWayStaysHere() {
        Desk desk;
        desk.providers.takesSound = true;
        desk.settings.setHearing("here");
        desk.listens();
        program(desk.directory, "transcribe", "sleep 0.3\necho 'What is this?'\n");
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        desk.settings.setHearing("ai");
        desk.microphone.play(FakeMicrophone::hiss(2.0));
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.ai.sounds.last(), 0);
        QVERIFY(desk.ai.sent[0].startsWith("What is this?"));
    }

    // The program that writes it down broke off, so what it made of it says nothing:
    // a "yes" least of all, with a question open.
    void whatWentWrongIsNoYes() {
        Desk desk;
        desk.providers.takesSound = true;
        desk.listens();
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(2200);
        program(desk.directory, "transcribe", "echo Yes\nexit 1\n");
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        desk.microphone.play(FakeMicrophone::hiss(1.6));
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("I couldn't make out what you said. Say it once more, or click."));
        QVERIFY(desk.ai.answers.isEmpty());
        // A sound that nobody can read may be talk, so it doesn't keep the question open for ever.
        for (int i = 0; i < 4; ++i) {
            desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(1.6));
            QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        }
        QCOMPARE(desk.assistant.confirmation().value("missed").toInt(), 3);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
    }

    // The voice doesn't work, so the answer is there to be read.
    void whatWasNotHeardIsShown() {
        Desk desk;
        program(desk.directory, "espeak", "cat >/dev/null\nexit 1\n");
        desk.speaker.lookAgain();
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page about birds.");
        QTRY_VERIFY(!desk.speaker.speaking());
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.answer(), QString("A page about birds."));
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

    // — Only aloud when there is something to explain or to ask —

    void saysOnlyWhatTheyCantSee_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<QString>("words");
        QTest::addColumn<bool>("aloud");
        QTest::addColumn<bool>("shown");
        const QString opened = "The first tab is open.";
        QTest::newRow("done") << "[done] " + opened << opened << false << false;
        QTest::newRow("in capitals, on a line of its own") << "\n [DONE]\n\n" + opened << opened << false << false;
        QTest::newRow("behind a space") << " [done] " + opened << opened << false << false;
        // That is a question, whatever it ends with.
        QTest::newRow("it asks for words") << "[your words] Say what has to go in the box." << "Say what has to go in the box." << true << false;
        QTest::newRow("without a space") << "[Done]" + opened << opened << false << false;
        QTest::newRow("both tags") << "[not for me]\n\n[done] " + opened << opened << false << false;
        QTest::newRow("both the other way round") << "[done] [not for me] " + opened << opened << false << false;
        QTest::newRow("not for it, and an answer") << "[not for me]\n\n" + opened << opened << true << false;
        QTest::newRow("nothing behind it") << "[done]" << "OK." << false << false;
        QTest::newRow("a question") << "[done] Closed it. Shall I close the other one too?" << "Closed it. Shall I close the other one too?" << true << false;
        QTest::newRow("a question halfway") << "[done] Closed it. Shall I close the others too? There are three." << "Closed it. Shall I close the others too? There are three." << true << false;
        QTest::newRow("better read") << "[done] Here:\n\n| a | b |\n|---|---|\n| 1 | 2 |" << "Here:\n\n| a | b |\n|---|---|\n| 1 | 2 |" << false << true;
        QTest::newRow("no tag") << "I saved it in Documents, not in the log." << "I saved it in Documents, not in the log." << true << false;
        // Not where it belongs, so it doesn't count, but nobody has to see it.
        QTest::newRow("on the next line") << "It wants a password.\n[done] " + opened << "It wants a password.\n" + opened << true << false;
        QTest::newRow("at the end") << "I saved it in Documents. [done]" << "I saved it in Documents." << true << false;
        QTest::newRow("what it says somewhere") << "The box says [done] and [draft]." << "The box says [done] and [draft]." << true << false;
    }
    void saysOnlyWhatTheyCantSee() {
        QFETCH(QString, answer);
        QFETCH(QString, words);
        QFETCH(bool, aloud);
        QFETCH(bool, shown);
        for (const int piece : {0, 1, 4, 1000}) {
            Desk desk;
            desk.speaks("3");
            desk.listens();
            desk.says("open the first tab");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            // Nothing of a tag is there to see for a moment either.
            connect(&desk.assistant, &Assistant::answerChanged, &desk.assistant, [&] { QVERIFY2(words.startsWith(desk.assistant.answer().trimmed()), qPrintable(desk.assistant.answer())); });
            for (qsizetype at = 0; piece > 0 && at < answer.size(); at += piece) {
                emit desk.ai.textDelta(answer.mid(at, piece));
                QVERIFY(!desk.assistant.shown());
            }
            emit desk.ai.turnFinished(answer);
            QCOMPARE(desk.assistant.answer(), words);
            QCOMPARE(desk.speaker.speaking(), aloud);
            QCOMPARE(desk.speaker.words(), aloud ? Speaker::aloud(words) : QString());
            QCOMPARE(desk.assistant.shown(), shown);
            QCOMPARE(desk.assistant.state(), QString(shown ? "done" : "hearing"));
            const QVariantMap line = desk.history.recent().first().toMap();
            QCOMPARE(line.value("kind").toString(), QString("answer"));
            QCOMPARE(line.value("text").toString(), words);
            // It is there for who opens the panel.
            desk.assistant.show();
            QCOMPARE(desk.assistant.answer(), words);
        }
    }

    // — Words to type —

    void typesTheWordsItAskedFor_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<QByteArray>("said");
        QTest::addColumn<bool>("words");
        QTest::addColumn<bool>("toTheAi");
        const QString asks = "[your words] Good, I'll use that box. Say the text.";
        QTest::newRow("a question") << asks << QByteArray("How often do the roses need water?") << true << true;
        QTest::newRow("without the tag") << "What should I type in the chat?" << QByteArray("How often do the roses need water?") << true << true;
        // Omargo knows these itself, but now they are for who reads them.
        QTest::newRow("a command") << asks << QByteArray("Mute the sound.") << true << true;
        QTest::newRow("a command and more") << asks << QByteArray("Mute the sound and tell me how the roses are.") << true << true;
        QTest::newRow("what a button says") << asks << QByteArray("Press New note.") << true << true;
        // These are for Omargo.
        QTest::newRow("by its name") << asks << QByteArray("Omargo, how often do the roses need water?") << false << true;
        QTest::newRow("a command by its name") << asks << QByteArray("Omargo, mute the sound.") << false << false;
        QTest::newRow("yes") << asks << QByteArray("Yes.") << false << true;
        QTest::newRow("another question before it") << "Shall I water the roses?" << QByteArray("How often do they need it?") << false << true;
        QTest::newRow("a command after another question") << "Shall I water the roses?" << QByteArray("Mute the sound.") << false << false;
    }
    void typesTheWordsItAskedFor() {
        QFETCH(QString, answer);
        QFETCH(QByteArray, said);
        QFETCH(bool, words);
        QFETCH(bool, toTheAi);
        Desk desk;
        desk.eyes.elements = {Desk::button("New note")};
        desk.weighs({{"kind", "something_else"}, {"order", "order"}});
        desk.listens();
        desk.says("I want you to put something in the chat");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(!desk.ai.sent[0].contains("just asked them for the words"));
        emit desk.ai.turnFinished(answer);
        const int weighed = desk.small.bodies.size();
        desk.says(said);
        QTRY_COMPARE(desk.ai.sent.size(), toTheAi ? 2 : 1);
        QTRY_COMPARE(desk.assistant.busy(), toTheAi);
        QVERIFY(!desk.pressed());
        if (!toTheAi)
            return;
        QVERIFY(desk.ai.sent[1].startsWith(QString::fromUtf8(said)));
        QCOMPARE(desk.ai.sent[1].contains("just asked them for the words"), words);
        if (words)
            QCOMPARE(desk.small.bodies.size(), weighed);
        // Once it has them it is as ever.
        emit desk.ai.turnFinished("[done] It is in the box.");
        desk.says("How warm is it in there?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(!desk.ai.sent[2].contains("just asked them for the words"));
    }
    // What somebody else said in between doesn't change what it waits for, and "never mind" does.
    void waitsForTheWords() {
        for (const bool stops : {false, true}) {
            Desk desk;
            desk.listens();
            desk.says("I want you to put something in the chat");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            emit desk.ai.turnFinished("[your words] What is the text?");
            if (stops) {
                desk.says("Never mind.");
            } else {
                desk.says("Dinner is ready, are you coming?");
                QTRY_COMPARE(desk.ai.sent.size(), 2);
                emit desk.ai.turnFinished("[not for me]");
                QCOMPARE(desk.assistant.answer(), QString("What is the text?"));
            }
            QVERIFY(!desk.assistant.busy());
            desk.says("How often do the roses need water?");
            QTRY_COMPARE(desk.ai.sent.size(), stops ? 2 : 3);
            QCOMPARE(desk.ai.sent.last().contains("just asked them for the words"), !stops);
        }
    }
    // A short silence after "type" isn't the end of it, nor one in what they dictate. And
    // nothing is begun with before all of that is there.
    void givesThemTimeForTheWords() {
        Desk desk;
        desk.debugLog.set(true);
        desk.eyes.elements = {Desk::button("New note")};
        desk.weighs({{"kind", "something_else"}, {"order", "order"}});
        desk.listens();
        desk.says("Okay, type.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(desk.logged().contains(" of 1800 ms"), qPrintable(desk.logged()));
        emit desk.ai.turnFinished("[your words] What is the text?");
        desk.saysSoFar("Make a new note about the garden and write");
        QCOMPARE(desk.ai.sent.size(), 1);
        desk.saysAll("Make a new note about the garden and write that the roses need water.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.logged().contains(" of 1200 ms"), qPrintable(desk.logged()));
        QVERIFY(desk.ai.sent[1].contains("just asked them for the words") && !desk.ai.sent[1].contains("still talking"));
    }

    // An AI that takes the answer for something they can see would leave them
    // waiting for it.
    void answersAQuestionAnyway() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("Can you open the first tab?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("[done] The first tab is open.");
        QVERIFY(!desk.speaker.speaking());
        desk.says("How warm is it in there?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("[done] It is 21 degrees.");
        QVERIFY(desk.speaker.speaking());
        QCOMPARE(desk.speaker.words(), QString("It is 21 degrees."));
        // Except when it is pointed at.
        desk.speaker.stop();
        desk.says("Where can I turn it down?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        emit desk.ai.toolCall("1", "mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"}]})").object());
        QTRY_COMPARE(desk.assistant.marks().size(), 1);
        emit desk.ai.turnFinished("[done] Here it is.");
        QVERIFY(!desk.speaker.speaking());
        // A drawing that is still there from before says nothing about the next question.
        desk.says("Sketch me a house.");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        emit desk.ai.toolCall("2", "draw", QJsonDocument::fromJson(R"({"strokes":[{"name":"roof","points":"100,100 200,50 300,100"}]})").object());
        QTRY_COMPARE(desk.assistant.marks().size(), 1);
        emit desk.ai.turnFinished("[done] Here it is.");
        QVERIFY(!desk.speaker.speaking());
        desk.says("How warm is it in there now?");
        QTRY_COMPARE(desk.ai.sent.size(), 5);
        QCOMPARE(desk.assistant.marks().size(), 1);
        emit desk.ai.turnFinished("[done] It is 22 degrees.");
        QVERIFY(desk.speaker.speaking());
    }

    // What the user may well call by its name is told to what writes it down.
    void knowsTheNamesAround() {
        PlanDesk desk;
        desk.install("Browser");
        desk.install("Kdenlive");
        desk.listens();
        const QString kept = desk.directory.filePath("asked");
        program(desk.directory, "transcribe", "echo \"$@\" > '" + kept.toUtf8() + "'\necho 'Bold.'\n");
        const auto asked = [&] {
            QFile file(kept);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(2));
        QTRY_VERIFY(asked().contains("transcribe"));
        // Not of every app there is: with many of them it hears words in noise.
        QVERIFY2(asked().contains("--initial-prompt Browser, ") && !asked().contains("Kdenlive"), qPrintable(asked()));
        QVERIFY2(asked().contains("Sol") && asked().contains("Terra") && asked().contains("Omargo. transcribe"), qPrintable(asked()));
    }

    // Without the question, when they would rather not have it.
    void aWindowClosesWithoutAQuestion() {
        Desk desk;
        desk.settings.setAsksToClose(false);
        desk.debugLog.set(true);
        desk.desktop.answer("j/binds", someBinds);
        desk.desktop.answers["j/clients"].replace("\"browser\"", "\"editor\"");
        ASKED(desk, "Tidy this up for me");
        desk.ai.act(R"([{"do":"shortcut","text":"Close window","risk":"other"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.log.filter("key super+").size() == 1, qPrintable(desk.ai.answers[0].text));
        QVERIFY2(desk.logged().contains("you don't want to be asked before a window closes"), qPrintable(desk.logged()));
    }
    // They spoke of one window, and that is closed. The next is the AI's own idea.
    void anotherWindowThanTheyNamedIsAsked_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("asks");
        QTest::newRow("one") << "Close the browser. What time is it?" << true;
        QTest::newRow("one, and something else") << "close the browser and tell me the time" << true;
        QTest::newRow("both") << "close the browser and the editor" << false;
        QTest::newRow("all of them") << "close everything" << false;
        QTest::newRow("more") << "close the browser. Close the other windows as well" << false;
        QTest::newRow("no window") << "tidy this up for me" << false;
    }
    void anotherWindowThanTheyNamedIsAsked() {
        QFETCH(QString, said);
        QFETCH(bool, asks);
        Desk desk;
        desk.settings.setAsksToClose(false);
        ASKED(desk, said);
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        desk.ai.act(R"([{"do":"close_window","window":"w2"}])", "2");
        QTRY_VERIFY(desk.ai.answers.size() == 2 || desk.assistant.state() == "confirming");
        QCOMPARE(desk.assistant.state() == "confirming", asks);
    }
    // Then nobody sees which one it is, so it has to be the one that was in the picture.
    void onlyTheWindowItLookedAtCloses() {
        Desk desk;
        desk.settings.setAsksToClose(false);
        desk.desktop.answer("j/binds", someBinds);
        desk.desktop.answers["j/clients"].replace("\"browser\"", "\"music\"");
        const auto closed = [&] { return desk.log.filter("key super+").size(); };
        ASKED(desk, "Tidy this up for me");
        desk.desktop.bringForward("0x1");
        desk.ai.act(R"([{"do":"shortcut","text":"Close window"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("another window is in front than in the picture"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(closed(), 0);
        // Seen now. The second one is another window again.
        desk.ai.act(R"([{"do":"shortcut","text":"Close window"},{"do":"shortcut","text":"Close window"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[1].ok);
        QCOMPARE(closed(), 1);
        desk.desktop.obeys = true;
        desk.ai.act(R"([{"do":"focus","window":"w2"},{"do":"shortcut","text":"Close window"}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY2(desk.ai.answers[2].ok, qPrintable(desk.ai.answers[2].text));
        QCOMPARE(closed(), 2);
    }

    // Also when it does so one at a time.
    void allWindowsAtOnceIsAsked_data() {
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<bool>("asks");
        QTest::newRow("all") << QByteArray(R"([{"do":"close_window","window":"w1"},{"do":"close_window","window":"w2"},{"do":"close_window","window":"w3"}])") << true;
        QTest::newRow("some") << QByteArray(R"([{"do":"close_window","window":"w1"},{"do":"close_window","window":"w2"}])") << false;
        QTest::newRow("a terminal first") << QByteArray(R"([{"do":"close_window","window":"w1"},{"do":"close_window","window":"w2"},{"do":"close_window","window":"w3"}])") << true;
        QTest::newRow("all but its own") << QByteArray(R"([{"do":"close_window","window":"w1"},{"do":"close_window","window":"w2"}])") << true;
    }
    void allWindowsAtOnceIsAsked() {
        QFETCH(QByteArray, steps);
        QFETCH(bool, asks);
        const QByteArray which = QTest::currentDataTag();
        Desk desk;
        desk.settings.setAsksToClose(false);
        if (which != "all" && which != "some")
            desk.desktop.answers["j/clients"].replace(which == "a terminal first" ? "\"browser\"" : "\"music\"", which == "a terminal first" ? "\"foot\"" : "\"omargo\"");
        ASKED(desk, "Tidy this up for me");
        desk.ai.act(steps);
        QTRY_VERIFY(!desk.ai.answers.isEmpty() || desk.assistant.state() == "confirming");
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString(asks ? "Close all windows?" : ""));
        if (!asks)
            return;
        // Once for all of them.
        desk.assistant.confirm(true);
        QTRY_VERIFY(!desk.ai.answers.isEmpty() || desk.assistant.state() == "confirming");
        QVERIFY(desk.assistant.state() != "confirming");
    }

    // To quit an app takes every window of it along.
    void quittingAnAppWithMoreWindowsIsAsked_data() {
        QTest::addColumn<QByteArray>("pid");
        QTest::addColumn<bool>("asks");
        QTest::newRow("one window") << QByteArray("14") << false;
        QTest::newRow("two of one app") << QByteArray("12") << true;
    }
    void quittingAnAppWithMoreWindowsIsAsked() {
        QFETCH(QByteArray, pid);
        QFETCH(bool, asks);
        Desk desk;
        desk.settings.setAsksToClose(false);
        desk.desktop.answers["j/clients"].replace("\"browser\"", "\"music\"");
        desk.desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":)" + pid + R"(,"mapped":true,"hidden":false,"at":[0,0],"size":[10,10],
            "workspace":{"name":"7"},"monitor":0,"class":"music","title":"List","fullscreen":0,"focusHistoryID":3,"visible":false})");
        ASKED(desk, "Tidy this up for me");
        desk.ai.act(R"([{"do":"key","keys":"ctrl+q"}])");
        QTRY_VERIFY(!desk.ai.answers.isEmpty() || desk.assistant.state() == "confirming");
        QCOMPARE(desk.assistant.state() == "confirming", asks);
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString(asks ? "Close this window?" : ""));
    }

    // "Save changes?", asks the app, so a yes to Omargo could be about that. What the
    // buttons say is always clear, in any order of words.
    void whatIsntSavedIsAskedInItsOwnWords_data() {
        QTest::addColumn<QByteArrayList>("said");
        QTest::addColumn<QString>("comes");
        QTest::newRow("in Dutch") << QByteArrayList{"Niet opslaan."} << "gone";
        QTest::newRow("a no to the app") << QByteArrayList{"Nee, niet opslaan."} << "gone";
        QTest::newRow("as the button says it") << QByteArrayList{"Don’t save."} << "gone";
        QTest::newRow("after talk with somebody else") << QByteArrayList{"Shall we have lunch in a minute", "Niet opslaan"} << "gone";
        QTest::newRow("to somebody else") << QByteArrayList{"Shall we have lunch in a minute", "Gooi maar weg"} << "for me";
        QTest::newRow("throw it away") << QByteArrayList{"Gooi maar weg"} << "gone";
        QTest::newRow("don't, save it") << QByteArrayList{"Don’t! Save it!"} << "no, and this";
        QTest::newRow("cancel") << QByteArrayList{"Cancel."} << "no";
        QTest::newRow("only a yes") << QByteArrayList{"Yes."} << "again";
        QTest::newRow("a yes twice") << QByteArrayList{"Ja.", "Ja."} << "gone";
        QTest::newRow("sure of it") << QByteArrayList{"Yes.", "I’m sure."} << "gone";
        QTest::newRow("sure of it, in Dutch") << QByteArrayList{"Ja.", "Ik weet het zeker."} << "gone";
        QTest::newRow("sure of what") << QByteArrayList{"I’m sure."} << "nothing";
        QTest::newRow("go on") << QByteArrayList{"Ga door."} << "again";
        QTest::newRow("save") << QByteArrayList{"Save it."} << "save";
        QTest::newRow("save, in Dutch") << QByteArrayList{"Ja, opslaan."} << "save";
        QTest::newRow("no") << QByteArrayList{"No."} << "no";
    }
    void whatIsntSavedIsAskedInItsOwnWords() {
        QFETCH(QByteArrayList, said);
        QFETCH(QString, comes);
        Desk desk(45, false, 300000, 20000, 100);
        desk.listens();
        for (const char *name : {"Don’t Save", "Cancel", "Save"}) {
            Element button = Desk::button(name);
            button.id = desk.eyes.elements.size() + 1;
            button.box.translate(100 * (button.id - 1), 0);
            desk.eyes.elements << button;
        }
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        const QVariantMap question = desk.assistant.confirmation();
        // No question to say yes or no to, when neither is an answer.
        QCOMPARE(question.value("title").toString(), QString("What about the unsaved changes?"));
        QCOMPARE(question.value("note").toString(), QString("Say “Don’t Save” or “Save”, or click."));
        QCOMPARE(question.value("yes").toString() + '/' + question.value("no").toString(), QString("Don’t Save/Cancel"));
        QTest::qWait(3700);
        for (const QByteArray &one : said) {
            desk.says(one);
            // What was said began some seconds before it was over.
            QTest::qWait(&one == &said.last() ? 100 : 3700);
        }
        if (comes == "gone") {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok && desk.pressed());
            return;
        }
        QVERIFY(!desk.pressed());
        if (comes == "nothing") {
            QVERIFY(desk.assistant.state() == "confirming" && desk.ai.answers.isEmpty());
            return;
        }
        if (comes == "for me") {
            QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("Was that yes for me? Say it once more, or click."));
            return;
        }
        if (comes == "again") {
            QCOMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("Yes to not saving? Say “Don’t Save”, or yes once more."));
            QVERIFY(desk.assistant.confirmation().value("missed").toInt() == 1);
            return;
        }
        // The AI hears what they want instead, or that they don't.
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QCOMPARE(desk.ai.answers[0].text.contains("something else instead"), comes == "save");
        QCOMPARE(!desk.ai.steered.isEmpty() && desk.ai.steered.last().contains("ave it"), comes == "no, and this" || said.last() == "Save it.");
        QVERIFY(desk.assistant.busy());
    }
    // In the language of the talk a small speech model makes another word of "Discard".
    void theButtonIsHeardInItsOwnLanguage_data() {
        QTest::addColumn<QByteArrayList>("heard");
        QTest::addColumn<QByteArrayList>("then");
        QTest::addColumn<QString>("comes");
        QTest::addColumn<QString>("note");
        const QByteArrayList like{"Disco.", "Discuss.", "Discard."};
        const QString asks = "Did you say “Discard”? Say yes or no, or click.";
        QTest::newRow("in English it is") << QByteArrayList{"Ja, dit is gauw.", "Discard.", "Discard."} << QByteArrayList() << "gone" << "";
        QTest::newRow("it only sounds like it") << like << QByteArrayList() << "asks" << asks;
        QTest::newRow("and then yes") << like << QByteArrayList{"Yes.", "Yes.", "Yes."} << "gone" << asks;
        QTest::newRow("and then the same again") << like << like << "gone" << asks;
        QTest::newRow("and then no") << like << QByteArrayList{"No.", "No.", "No."} << "no" << asks;
        QTest::newRow("keeping it is never asked twice") << QByteArrayList{"Stay.", "Stay.", "Save."} << QByteArrayList() << "save" << "";
        QTest::newRow("cancel") << QByteArrayList{"Kan sel.", "Cancel.", "Cancel."} << QByteArrayList() << "no" << "";
        // A yes is one in the language that they talk, or it isn't.
        QTest::newRow("a yes out of nothing") << QByteArrayList{"Jas.", "Yes.", "Yes."} << QByteArrayList() << "asks" << "I heard “Jas”. Say “Discard” or “Save”, or click.";
        QTest::newRow("nothing like it") << QByteArrayList{"Disco.", "Discuss.", "Descartes."} << QByteArrayList() << "asks" << "I heard “Disco”. Say “Discard” or “Save”, or click.";
        QTest::newRow("a yes with more behind it") << QByteArrayList{"Ja, die is gehoor.", "He is gone.", "Peace, guys."} << QByteArrayList() << "asks"
                                                   << "I heard “Ja, die is gehoor”. Say “Discard” or “Save”, or click.";
        QTest::newRow("hm") << QByteArrayList{"Hmm.", "Hmm.", "Hmm."} << QByteArrayList() << "nothing" << "";
        QTest::newRow("talk") << QByteArrayList{"Shall we have lunch in a minute?", "Shall we have lunch in a minute?", ""} << QByteArrayList() << "nothing" << "";
        QTest::newRow("it can't be done") << QByteArrayList{"Disco.", "", ""} << QByteArrayList() << "asks" << "I heard “Disco”. Say “Discard” or “Save”, or click.";
    }
    void theButtonIsHeardInItsOwnLanguage() {
        QFETCH(QByteArrayList, heard);
        QFETCH(QByteArrayList, then);
        QFETCH(QString, comes);
        QFETCH(QString, note);
        Desk desk(45, false, 300000, 20000, 100);
        desk.listens();
        for (const char *name : {"Discard", "Cancel", "Save"}) {
            Element button = Desk::button(name);
            button.id = desk.eyes.elements.size() + 1;
            button.box.translate(100 * (button.id - 1), 0);
            desk.eyes.elements << button;
        }
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(500);
        const auto says = [&](const QByteArrayList &words) {
            program(desk.directory, "transcribe", "sleep 0.05\ncase \"$*\" in *'--language en --initial-prompt Discard, Save, Cancel. '*) echo '" + words[2] + "' ;; *'--language en '*) echo '" + words[1]
                                                      + "' ;; *) echo '" + words[0] + "' ;; esac\n");
            // Longer ago than the question, or than what it said of the time before.
            desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
            QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
            desk.microphone.play(FakeMicrophone::hiss(1.6));
        };
        QTest::qWait(3200);
        says(heard);
        if (!then.isEmpty()) {
            QTRY_COMPARE(desk.assistant.confirmation().value("note").toString(), note);
            QVERIFY(!desk.pressed());
            QTest::qWait(3700);
            says(then);
        }
        if (comes == "gone") {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(desk.ai.answers[0].ok && desk.pressed());
            return;
        }
        if (comes == "asks") {
            QTRY_COMPARE(desk.assistant.confirmation().value("note").toString(), note);
            QCOMPARE(desk.assistant.confirmation().value("missed").toInt(), 1);
        } else if (comes == "nothing") {
            QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
            QTest::qWait(300);
            QCOMPARE(desk.assistant.confirmation().value("missed").toInt(), 0);
        } else {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(!desk.ai.answers[0].ok);
            QCOMPARE(desk.ai.answers[0].text.contains("something else instead"), comes == "save");
        }
        QCOMPARE(desk.assistant.state() == "confirming", comes == "asks" || comes == "nothing");
        QVERIFY(!desk.pressed());
    }
    // With the question gone, what was heard for it is for nobody.
    void aLateSecondHearingAnswersNothing() {
        Desk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Discard")};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(3700);
        program(desk.directory, "transcribe", "case \"$*\" in *'--language en'*) sleep 1; echo Discard. ;; *) echo Disco. ;; esac\n");
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        desk.microphone.play(FakeMicrophone::hiss(1.6));
        QTRY_COMPARE(desk.voice.findChildren<QProcess *>().size(), 2);
        desk.assistant.confirm(false);
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        QTest::qWait(100);
        QCOMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && desk.ai.steered.isEmpty());
    }
    // Whoever answers by ear hears that it is asked again, without the words that would
    // be the answer: those would be taken for its own voice. A yes that began before that
    // is still the first one.
    void theSecondYesComesAfterTheQuestion() {
        Desk desk;
        desk.speaks("0.2");
        desk.listens();
        desk.eyes.elements = {Desk::button("Don’t Save")};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.speaker.words(), QString("What about the unsaved changes?"));
        QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("Say “Don’t Save” or “Cancel”, or click."));
        QTest::qWait(3700);
        const qint64 before = Voice::now();
        desk.says("Yes.");
        QTRY_COMPARE(desk.assistant.confirmation().value("missed").toInt(), 1);
        QCOMPARE(desk.speaker.words(), QString("Really? What isn't saved is gone then."));
        emit desk.voice.heard({QStringLiteral("Yes."), {}, before + 200, true});
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("missed").toInt(), 2);
        QTest::qWait(3700);
        desk.says("Yes.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok && desk.pressed());
    }
    // With a key nothing says what is pressed, and an "OK" is asked about by the app as
    // Omargo does. What is thrown away from a list of drafts is an ordinary question.
    void whatItSaysFitsTheButtons_data() {
        QTest::addColumn<QString>("button");
        QTest::addColumn<QByteArray>("step");
        QTest::addColumn<QString>("title");
        QTest::addColumn<QString>("buttons");
        QTest::addColumn<QString>("note");
        QTest::addColumn<bool>("atOnce");
        const QByteArray click = R"([{"do":"click","element":1}])";
        const QString which = "What about the unsaved changes?", lost = "Go on without saving?", say = "Say “Don't save” or “Cancel”, or click.",
                      plain = "Say yes or no, or click.";
        QTest::newRow("a key") << "Notes" << QByteArray(R"([{"do":"key","keys":"alt+d","target":"Don’t save"}])") << which << "Don't save/Cancel" << say << false;
        QTest::newRow("ok") << "OK" << click << lost << "Don't save/Cancel" << plain << true;
        QTest::newRow("leave") << "Leave" << click << lost << "Don't save/Cancel" << plain << true;
        QTest::newRow("a draft") << "Discard draft" << click << "Throw this away?" << "Throw it away/" << plain << true;
    }
    void whatItSaysFitsTheButtons() {
        QFETCH(QString, button);
        QFETCH(QByteArray, step);
        QFETCH(QString, title);
        QFETCH(QString, buttons);
        QFETCH(QString, note);
        QFETCH(bool, atOnce);
        Desk desk;
        desk.listens();
        Element text = Desk::button("Unsaved changes will be lost. Continue?");
        text.id = 2;
        text.role = "text";
        text.box.translate(0, -40);
        desk.eyes.elements = {Desk::button(button), text};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(step);
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        const QVariantMap question = desk.assistant.confirmation();
        QCOMPARE(question.value("title").toString(), title);
        QCOMPARE(question.value("yes").toString() + '/' + question.value("no").toString(), buttons);
        QCOMPARE(question.value("note").toString(), note);
        QTest::qWait(3700);
        desk.says("Yes.");
        if (atOnce)
            QTRY_COMPARE(desk.ai.answers.size(), 1);
        else
            QTRY_COMPARE(desk.assistant.confirmation().value("missed").toInt(), 1);
    }

    // They said so when they asked for it, so they aren't asked that once more.
    void isntAskedWhatTheySaidAlready_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("asks");
        QTest::newRow("they said so") << "close the drawing and don't save it" << false;
        QTest::newRow("in Dutch") << "sluit de tekening zonder op te slaan" << false;
        QTest::newRow("they said nothing") << "close the drawing" << true;
        QTest::newRow("they want it saved") << "save it and close the drawing" << true;
        QTest::newRow("they want to be asked about everything") << "close the drawing and don't save it" << true;
    }
    void isntAskedWhatTheySaidAlready() {
        QFETCH(QString, said);
        QFETCH(bool, asks);
        Desk desk;
        if (QString(QTest::currentDataTag()).contains("everything"))
            desk.settings.setConfirm("always");
        Element text = Desk::button("Save the changes to Letter before closing?");
        text.id = 2;
        text.role = "text";
        text.box.translate(0, -40);
        desk.eyes.elements = {Desk::button("Don't save"), text};
        ASKED(desk, said);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_VERIFY(!desk.ai.answers.isEmpty() || desk.assistant.state() == "confirming");
        QCOMPARE(desk.assistant.state() == "confirming", asks);
        if (asks)
            return;
        QVERIFY(desk.ai.answers[0].ok);
        // That was about this one. The next may hold something they want to keep.
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
    }

    // The app asks whether to save there, so a yes could be to that.
    void discardIsNoYesToSave_data() {
        QTest::addColumn<QString>("beside");
        QTest::addColumn<QPoint>("where");
        QTest::addColumn<bool>("both");
        QTest::newRow("the question") << "Save the changes to Letter before closing?" << QPoint(0, -40) << true;
        QTest::newRow("a button") << "Save As" << QPoint(150, 0) << true;
        QTest::newRow("a button far away") << "Save As" << QPoint(0, -300) << false;
        QTest::newRow("nothing") << "Drafts" << QPoint(0, -40) << false;
    }
    void discardIsNoYesToSave() {
        QFETCH(QString, beside);
        QFETCH(QPoint, where);
        QFETCH(bool, both);
        Desk desk;
        desk.listens();
        desk.reads("Discard Changes");
        Element other = Desk::button(beside);
        other.id = 2;
        other.role = beside.contains(' ') && !beside.contains('?') ? "button" : "text";
        other.box.translate(where);
        desk.eyes.elements = {Desk::button("Discard Changes"), other};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString(both ? "What about the unsaved changes?" : "Throw this away?"));
        QCOMPARE(desk.assistant.confirmation().value("yes").toString(), QString(both ? "Discard Changes" : "Throw it away"));
        QTest::qWait(3700);
        desk.says("Yes.");
        if (both)
            QTRY_COMPARE(desk.assistant.confirmation().value("missed").toInt(), 1);
        else
            QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.pressed(), !both);
    }
    // To keep it is a no, and what the AI has to hear.
    void keepingADraftIsANo() {
        Desk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Discard draft")};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(3700);
        desk.says("Keep it.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("something else instead") && !desk.pressed());
    }
    // It was on its way when the question came, so it is about everything.
    void anEarlierCancelStopsItAll() {
        Desk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Don’t Save")};
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.says("Cancel.");
        QTRY_VERIFY(!desk.assistant.busy());
        QVERIFY(!desk.pressed());
    }
    // An app without a tree: what stands at the place is read, and the question higher up.
    void theQuestionOverANoIsReadAsWell_data() {
        QTest::addColumn<QByteArray>("dialog");
        QTest::addColumn<QString>("title");
        QTest::newRow("saving") << QByteArray("Save changes to Letter before closing?\\nYes No Cancel\\n") << "What about the unsaved changes?";
        QTest::newRow("something else") << QByteArray("Do you want to hear from us?\\nYes No\\n") << "";
        // The button itself is there, so that means it couldn't be read in time.
        QTest::newRow("nothing") << QByteArray(" ") << "Go ahead with this?";
    }
    void theQuestionOverANoIsReadAsWell() {
        QFETCH(QByteArray, dialog);
        QFETCH(QString, title);
        Desk desk;
        desk.reads({Desk::Written{"No"}}, dialog);
        ASKED(desk, "go on");
        desk.ai.act(R"([{"do":"click","x":500,"y":250,"target":"No"}])");
        QTRY_VERIFY(!desk.ai.answers.isEmpty() || desk.assistant.state() == "confirming");
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), title);
        QCOMPARE(desk.pressed(), title.isEmpty());
    }

    // Only what is there to be called, and nothing that could end up in an answer.
    void keepsSomeNamesToItself() {
        PlanDesk desk;
        desk.install("Browser");
        desk.settings.setPrivateApps({"browser"});
        const QString kept = desk.directory.filePath("asked");
        const auto listensFor = [&](const QByteArray &words) { program(desk.directory, "transcribe", "echo \"$@\" > '" + kept.toUtf8() + "'\necho '" + words + "'\n"); };
        const auto asked = [&] {
            QFile file(kept);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        listensFor("make it blue");
        desk.talk();
        desk.assistant.finishListening();
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY2(asked().contains("Omargo.") && !asked().contains("Browser"), qPrintable(asked()));

        // Also with the shortcut held down it is a yes or a no that is awaited.
        desk.settings.setConfirm("always");
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QFile::remove(kept);
        listensFor("no");
        desk.talk();
        desk.assistant.finishListening();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(asked().contains("transcribe") && !asked().contains("--initial-prompt"), qPrintable(asked()));
    }

    // Without a voice, what they can see isn't worth a panel over it either.
    void showsNoPanelForWhatTheyCanSee() {
        Desk desk;
        desk.listens();
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QSignalSpy shown(&desk.assistant, &Assistant::shownChanged);
        for (const char *piece : {"[do", "ne] The first", " tab is open."})
            emit desk.ai.textDelta(piece);
        emit desk.ai.turnFinished("[done] The first tab is open.");
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        desk.says("and the second one");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        // Not even when it comes all at once.
        emit desk.ai.turnFinished("[done] That one too.");
        QCOMPARE(shown.count(), 0);
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        emit desk.ai.textDelta("A page");
        QVERIFY(desk.assistant.shown());
        emit desk.ai.turnFinished("A page about birds.");
        QVERIFY(desk.assistant.shown());
    }

    void whoTypesSeesNothingOfTheTag() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        ASKED(desk, "open the first tab");
        emit desk.ai.textDelta("[done]");
        QCOMPARE(desk.assistant.answer(), QString());
        emit desk.ai.textDelta(" The first");
        QCOMPARE(desk.assistant.answer(), QString("The first"));
        QVERIFY(desk.assistant.shown());
        emit desk.ai.turnFinished("[done] The first tab is open.");
        QCOMPARE(desk.assistant.answer(), QString("The first tab is open."));
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown() && !desk.speaker.speaking());
    }

    // Some give all they wrote in the end, with what came before a call as well.
    void theTagIsAboutWhatCameLast_data() {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("after");
        QTest::addColumn<QString>("inTheEnd");
        QTest::addColumn<QString>("words");
        QTest::addColumn<bool>("aloud");
        QTest::newRow("all of it") << "Let me look." << "[done] It is open." << "Let me look.\n\n[done] It is open." << "Let me look.\n\nIt is open." << false;
        QTest::newRow("only the end") << "Let me look." << "[done] It is open." << "[done] It is open." << "It is open." << false;
        QTest::newRow("something to say after all") << "[done] It is open." << "It wants your password." << "[done] It is open.\n\nIt wants your password."
                                                    << "It is open.\n\nIt wants your password." << true;
        QTest::newRow("only a tag") << "Let me look." << "[done]" << "[done]" << "Done." << false;
    }
    void theTagIsAboutWhatCameLast() {
        QFETCH(QString, before);
        QFETCH(QString, after);
        QFETCH(QString, inTheEnd);
        QFETCH(QString, words);
        QFETCH(bool, aloud);
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("go down the list for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.textDelta(before);
        desk.ai.act(R"([{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.textDelta("\n\n" + after);
        QVERIFY(!desk.assistant.answer().contains('['));
        emit desk.ai.turnFinished(inTheEnd);
        QCOMPARE(desk.assistant.answer(), words);
        QCOMPARE(desk.speaker.speaking(), aloud);
    }

    // There can be an answer to each of two things that were said.
    void somethingToSayAboutOneOfTwoIsSaid_data() {
        QTest::addColumn<QString>("more");
        QTest::addColumn<bool>("aloud");
        QTest::newRow("both done") << "\n\n[done] So is the other." << false;
        QTest::newRow("the other wasn't for it") << "\n\n[not for me]" << false;
        QTest::newRow("the other went wrong") << "\n\nThe other one wouldn't open." << true;
        QTest::newRow("both done, without an empty line") << "\n[done] So is the other." << false;
        QTest::newRow("the other went wrong, without an empty line") << "\nThe other one wouldn't open." << true;
    }
    void somethingToSayAboutOneOfTwoIsSaid() {
        QFETCH(QString, more);
        QFETCH(bool, aloud);
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        // Said while the answer to the first is halfway its tag.
        emit desk.ai.textDelta("[do");
        desk.says("and open the last one too");
        QCOMPARE(desk.ai.steered.size(), 1);
        QCOMPARE(desk.assistant.answer(), QString());
        const QString rest = "ne] It is open." + more;
        emit desk.ai.textDelta(rest);
        QVERIFY(!desk.assistant.answer().contains('['));
        emit desk.ai.turnFinished("[do" + rest);
        QVERIFY(desk.assistant.answer().startsWith("It is open.") && !desk.assistant.answer().contains('['));
        QCOMPARE(desk.speaker.speaking(), aloud);
        QCOMPARE(desk.assistant.shown(), false);
    }

    // Codex gives only the last of them in the end.
    void theAnswerToTheFirstIsSaidToo_data() {
        QTest::addColumn<QString>("first");
        QTest::addColumn<QString>("last");
        QTest::addColumn<QString>("words");
        QTest::addColumn<bool>("aloud");
        QTest::newRow("a question first") << "It is 21 degrees." << "[done] The first tab is open." << "It is 21 degrees.\n\nThe first tab is open." << true;
        QTest::newRow("both done") << "[done] The first tab is open." << "[done] So is the last." << "The first tab is open.\n\nSo is the last." << false;
        QTest::newRow("done, and talk in the room") << "[done] The first tab is open." << "[not for me]" << "The first tab is open." << false;
        QTest::newRow("a question, and talk in the room") << "It is 21 degrees." << "[not for me]" << "It is 21 degrees." << true;
    }
    void theAnswerToTheFirstIsSaidToo() {
        QFETCH(QString, first);
        QFETCH(QString, last);
        QFETCH(QString, words);
        QFETCH(bool, aloud);
        for (const bool voice : {true, false}) {
            Desk desk;
            if (voice)
                desk.speaks("3");
            desk.listens();
            desk.says("this is the first of the two");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.says("and this is the other one");
            QCOMPARE(desk.ai.steered.size(), 1);
            QSignalSpy shown(&desk.assistant, &Assistant::shownChanged);
            for (const QChar letter : QString(first + "\n\n" + last)) {
                emit desk.ai.textDelta(letter);
                QVERIFY2(words.startsWith(desk.assistant.answer().trimmed()), qPrintable(desk.assistant.answer()));
            }
            emit desk.ai.turnFinished(last);
            QCOMPARE(desk.assistant.answer(), words);
            QCOMPARE(desk.history.recent().first().toMap().value("text").toString(), words);
            QCOMPARE(desk.speaker.speaking(), voice && aloud);
            // The panel doesn't come for a moment either.
            QCOMPARE(shown.count(), !voice && aloud ? 1 : 0);
        }
    }

    // What a model thinks can come in before it is clear that those are its
    // thoughts, and then it is no part of what it says in the end.
    void aThoughtIsNoAnswerToTheFirst() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("this is the first of the two");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.says("and this is the other one");
        for (const char *piece : {"They want both tabs open.", "[done] Both are open."})
            emit desk.ai.textDelta(piece);
        emit desk.ai.turnFinished("[done] Both are open.");
        QCOMPARE(desk.assistant.answer(), QString("Both are open."));
        QVERIFY(!desk.speaker.speaking());
    }

    // It said nothing to that, so what it asked before is still open.
    void letMeSeeIsNoAnswerYet() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("open that news site");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("Do you mean CNN?");
        desk.says("let me see for a moment");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("[done] Take your time.");
        QVERIFY(!desk.speaker.speaking());
        desk.says("Yes.");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        // Once there was an answer to it, a yes is about something else.
        emit desk.ai.turnFinished("The site is down.");
        desk.says("Yes.");
        QTest::qWait(100);
        QCOMPARE(desk.ai.sent.size(), 3);
    }

    // Half a tag of an answer that never came to its end is no part of the next.
    void whatWasCutOffLeavesNoTag() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.textDelta("[done] It is");
        desk.assistant.stop();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.textDelta("A page about birds.");
        QCOMPARE(desk.assistant.answer(), QString("A page about birds."));
        emit desk.ai.turnFinished("");
        QCOMPARE(desk.speaker.words(), QString("A page about birds."));
        // And an answer that nobody heard is there again as it was.
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        emit desk.ai.turnFinished("[done] It is open.");
        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.answer(), QString("It is open."));
        QVERIFY(!desk.assistant.shown() && !desk.speaker.speaking());
    }

    void whatHasToBeKnownIsSaidWithTheTagToo() {
        Desk desk(1);
        desk.speaks("3");
        desk.listens();
        desk.eyes.elements = {Desk::button("Delete")};
        desk.says("tidy up over there");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 3000);
        emit desk.ai.turnFinished("[done] It waits.");
        QCOMPARE(desk.speaker.words(), QString("I got no yes, so I left it. It waits."));
        QVERIFY(desk.speaker.speaking() && desk.assistant.shown());
        // Of the rest only what they can't know.
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.voice.failed("The microphone is gone.");
        emit desk.ai.turnFinished("[done] It is open.");
        QCOMPARE(desk.speaker.words(), QString("The microphone is gone."));
        QCOMPARE(desk.assistant.answer(), QString("It is open.\n\nThe microphone is gone."));
        QVERIFY(desk.speaker.speaking() && desk.assistant.shown());
    }

    void whatItLearnedIsOnlyShown() {
        for (const QString tag : {"[done] ", ""}) {
            Desk desk;
            desk.install("Signal");
            desk.speaks("3");
            desk.listens();
            desk.says("open the messenger");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(R"([{"do":"open","text":"Signal"}])");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            emit desk.ai.turnFinished(tag + "Signal is open.");
            QCOMPARE(desk.speaker.words(), tag.isEmpty() ? QString("Signal is open.") : QString());
            QVERIFY2(desk.assistant.answer().startsWith("Signal is open.\n\nFrom now on"), qPrintable(desk.assistant.answer()));
        }
    }

    void whyItSaysNothingIsLogged() {
        Desk desk;
        desk.debugLog.set(true);
        desk.speaks("3");
        desk.listens();
        const char *why = "not aloud because there is nothing to explain: ";
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page about birds.");
        QVERIFY(desk.logged().contains("answered after ") && !desk.logged().contains(why));
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("[done] It is open.");
        QVERIFY2(desk.logged().contains(QString(why) + "It is open.") && !desk.logged().contains("[done]"), qPrintable(desk.logged()));
    }

    // What they asked to be told is said, whatever the AI puts before it, and the
    // AI that hears of it gets it without that.
    void whatTheyAskedToBeToldIsSaid() {
        Desk desk;
        desk.speaks("3");
        desk.eyes.shows = [] { return exporting("Exporting"); };
        desk.listens();
        desk.says("tell me when the export is done");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QJsonObject errand = anExport();
        errand["say"] = "[done] The export is done.";
        desk.ai.call("tell_when", errand);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("[done] I look out for it.");
        QVERIFY(!desk.speaker.speaking());
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.speaker.speaking());
        QCOMPARE(desk.speaker.words(), QString("The export is done."));
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].contains("The export is done.") && !desk.ai.sent[1].contains("[done]"));
    }

    void theAiKnowsWhatIsSaid() {
        PlanDesk desk;
        ASKED(desk, "what is this?");
        const QString answering = desk.ai.instructions.section("\nAnswering\n", 1);
        QVERIFY2(answering.contains("begin it with exactly [done]") && answering.contains("read out to them") && answering.contains("they have to hear gets no [done]"), qPrintable(answering));
    }

    // A voice from elsewhere is called when the AI starts on it, and may not come.
    void showsWhatIsNotHeard() {
        Desk desk;
        desk.debugLog.set(true);
        program(desk.directory, "player", "cat > /dev/null\n");
        program(desk.directory, "codex", "touch called\nwhile [ ! -e gone ]; do sleep 0.02; done\nexit 1\n");
        desk.settings.setConsented("codex", true);
        desk.settings.setProvider("codex");
        // Whether that is there is being looked up, and once it is, it begins anew with it.
        QTRY_VERIFY(desk.providers.findChildren<QProcess *>().isEmpty());
        desk.speaker.lookAgain();
        if (!desk.speaker.available())
            QSKIP("Omargo was built without a voice from elsewhere.");
        const auto has = [&desk](const char *name) { return QFile::exists(desk.directory.path() + '/' + name); };
        // Who types reads, so then there is nobody to call.
        desk.assistant.ask("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page about birds.");
        QTest::qWait(50);
        QVERIFY(!has("called"));

        desk.assistant.hide();
        desk.listens();
        // Nor when there will be nothing to say.
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.says("and the last one too");
        for (const char *piece : {"[do", "ne] The first", " tab is open.", "\n\n[do", "ne] So is the last."})
            emit desk.ai.textDelta(piece);
        emit desk.ai.turnFinished("[done] The first tab is open.\n\n[done] So is the last.");
        QTest::qWait(50);
        QVERIFY(!has("called"));

        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        emit desk.ai.textDelta("A page");
        QTRY_VERIFY(has("called"));
        QVERIFY(!desk.speaker.speaking());
        emit desk.ai.turnFinished("A page about fish.");
        QVERIFY(desk.speaker.speaking());
        QVERIFY(!desk.assistant.shown());
        QVERIFY(QFile(desk.directory.path() + "/gone").open(QIODevice::WriteOnly));
        QTRY_VERIFY(desk.assistant.shown());
        QVERIFY(!desk.speaker.speaking());
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("A page about fish."));
        QVERIFY(desk.logged().contains("ChatGPT's voice didn't work: Codex stopped"));
        // From now on it is there to read right away.
        desk.says("what is this again?");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        emit desk.ai.turnFinished("Still that page.");
        QVERIFY(!desk.speaker.speaking() && desk.assistant.shown());
        // A problem that can't be said stays what it is, with what helps against it.
        desk.speaker.lookAgain();
        desk.says("and what is that?");
        QTRY_COMPARE(desk.ai.sent.size(), 5);
        emit desk.ai.failed(Engine::Problem::Limit, "The plan is used up.");
        QVERIFY(desk.speaker.speaking());
        QTRY_VERIFY(!desk.speaker.speaking());
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("settings"));
    }

    // One AI had it look out for something, and by then the user has another.
    void saysNoWordsOfAnotherAiElsewhere() {
        for (const bool here : {false, true}) {
            Desk desk;
            program(desk.directory, "player", "cat > /dev/null\n");
            program(desk.directory, "codex", "touch called\nexec sleep 5\n");
            desk.speaks("0.3");
            desk.eyes.shows = [] { return exporting("Exporting"); };
            desk.listens();
            desk.says("tell me when the export is done");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.call("tell_when", anExport());
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            emit desk.ai.turnFinished("I'll tell you.");
            QTRY_VERIFY(!desk.speaker.speaking());
            if (!here)
                QVERIFY(QFile::remove(desk.directory.path() + "/espeak"));
            desk.settings.setConsented("codex", true);
            desk.settings.setProvider("codex");
            desk.speaker.lookAgain();
            if (!desk.speaker.usesCodex())
                QSKIP("Omargo was built without a voice from elsewhere.");
            desk.eyes.shows = [] { return exporting("Export complete"); };
            QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
            QVERIFY(desk.assistant.shown());
            QCOMPARE(desk.speaker.speaking(), here);
            QTRY_COMPARE(desk.spoken().contains("The export is done."), here);
            QVERIFY(!QFile::exists(desk.directory.path() + "/called"));
        }
    }

    // Which app that is stays on the screen, whoever says the rest aloud.
    void namesNoPrivateAppElsewhere() {
        for (const bool elsewhere : {false, true}) {
            Desk desk;
            desk.speaks("2");
            if (elsewhere) {
                program(desk.directory, "player", "cat > /dev/null\n");
                program(desk.directory, "codex", "exec sleep 5\n");
                desk.settings.setConsented("codex", true);
                desk.settings.setProvider("codex");
                desk.speaker.lookAgain();
                if (!desk.speaker.usesCodex())
                    QSKIP("Omargo was built without a voice from elsewhere.");
            }
            desk.settings.setPrivateApps({"browser"});
            desk.listens();
            desk.says("scroll down");
            QTRY_COMPARE(desk.assistant.state(), QString("problem"));
            QVERIFY(desk.assistant.problem().value("message").toString().contains("on your list of private apps"));
            QVERIFY(desk.speaker.speaking() && desk.speaker.words().contains("stays out of this window"));
            QCOMPARE(desk.speaker.words().contains("private apps"), !elsewhere);
        }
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

    // The icon in the bar left the microphone open all the time, whatever the user had
    // chosen. A click is for one thing now, as on the microphone in the panel.
    void aClickIsForOneThingWhenOnlyHeld_data() {
        QTest::addColumn<bool>("talks");
        QTest::newRow("something is said") << true;
        QTest::newRow("nothing is said") << false;
    }
    void aClickIsForOneThingWhenOnlyHeld() {
        QFETCH(bool, talks);
        Desk desk(45, true);
        desk.assistant.setIndicated(true);
        desk.assistant.listen(!desk.assistant.listening());
        QVERIFY(!desk.assistant.listening() && desk.microphone.isOpen);
        QCOMPARE(desk.assistant.state(), QString("listening"));
        QVERIFY(desk.assistant.shown());
        if (talks)
            desk.microphone.say();
        QVERIFY(desk.microphone.isOpen);
        desk.assistant.listen(!desk.assistant.listening());
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        if (talks)
            QTRY_COMPARE(desk.ai.sent.size(), 1);
        QTest::qWait(150);
        QVERIFY(!desk.microphone.isOpen);
        QCOMPARE(desk.ai.sent.size(), talks ? 1 : 0);
    }

    // As the first thing after the start: whether the AI understands speech by itself wasn't
    // known yet, so the user was told to install Voxtype, and nothing listened.
    void theWishToListenWaitsForTheAi_data() {
        QTest::addColumn<QString>("then");
        QTest::addColumn<bool>("listens");
        QTest::newRow("it hears") << "hears" << true;
        QTest::newRow("it hears, and was asked for twice") << "twice" << true;
        QTest::newRow("it doesn't hear") << "deaf" << false;
        QTest::newRow("stopped before that") << "stop" << false;
        QTest::newRow("turned off before that") << "off" << false;
        QTest::newRow("typing by then") << "typing" << false;
    }
    void theWishToListenWaitsForTheAi() {
        QFETCH(QString, then);
        QFETCH(bool, listens);
        Desk desk;
        desk.settings.setTalking("always");
        desk.providers.looks = true;
        desk.assistant.listen(true);
        QVERIFY(!desk.assistant.listening() && !desk.microphone.isOpen);
        QVERIFY2(desk.assistant.problem().isEmpty(), qPrintable(desk.assistant.problem().value("message").toString()));
        if (then == "twice")
            desk.assistant.listen(true);
        else if (then == "stop")
            desk.assistant.stop();
        else if (then == "off")
            desk.assistant.listen(false);
        else if (then == "typing")
            desk.assistant.show();
        desk.providers.looks = false;
        desk.providers.takesSound = then != "deaf";
        emit desk.providers.changed();
        QVERIFY(!desk.providers.waiting.isEmpty());
        for (const auto &known : std::exchange(desk.providers.waiting, {}))
            known();
        QCOMPARE(desk.assistant.listening(), listens);
        QCOMPARE(desk.microphone.isOpen, listens);
        QCOMPARE(desk.assistant.wantsKeyboard(), then == "typing");
        QCOMPARE(desk.assistant.problem().value("message").toString().contains("voxtype"), then == "deaf");
    }

    // It takes a moment before what was said is text. The user pressed Escape in that moment,
    // and then it was done all the same, as something new.
    void whatWasSaidBeforeAStopIsntDone_data() {
        QTest::addColumn<bool>("busy");
        QTest::newRow("more for a task") << true;
        QTest::newRow("something new") << false;
    }
    void whatWasSaidBeforeAStopIsntDone() {
        QFETCH(bool, busy);
        Desk desk;
        desk.listens();
        if (busy) {
            desk.says("look for tulips");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
        }
        program(desk.directory, "transcribe", "sleep 0.4\necho 'and open the second one'\n");
        desk.microphone.say();
        QVERIFY(!desk.voice.findChildren<QProcess *>().isEmpty());
        desk.assistant.stop();
        QTest::qWait(700);
        QCOMPARE(desk.ai.sent.size(), busy ? 1 : 0);
        QVERIFY(desk.ai.steered.isEmpty() && !desk.assistant.busy());
        // It still listens, and what comes after it counts.
        QVERIFY(desk.assistant.listening() && desk.microphone.isOpen);
        desk.says("look for roses");
        QTRY_COMPARE(desk.ai.sent.size(), busy ? 2 : 1);
        QVERIFY(desk.ai.sent.last().contains("look for roses"));
    }

    // Escape while it reads out an answer is for the voice, and not for the next request.
    void whatWasSaidStaysWhenOnlyTheVoiceStops() {
        Desk desk;
        desk.speaks("3");
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.textDelta("A page about tulips.");
        emit desk.ai.turnFinished("A page about tulips.");
        QTRY_VERIFY(desk.speaker.speaking());
        program(desk.directory, "transcribe", "sleep 0.4\necho 'look for roses'\n");
        desk.microphone.say();
        QVERIFY(desk.speaker.speaking());
        desk.assistant.stop();
        QVERIFY(!desk.speaker.speaking());
        QTRY_COMPARE(desk.ai.sent.size(), 2);
    }

    // Said, a stop is only for what came before it.
    void whatIsSaidAfterTheWordStopIsDone() {
        Desk desk;
        desk.listens();
        desk.says("look for tulips");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        program(desk.directory, "transcribe", "if mkdir once 2>/dev/null; then sleep 0.3; echo Stop; else sleep 0.5; echo 'look for roses'; fi\n");
        desk.microphone.say();
        QTRY_VERIFY(QFile::exists(desk.directory.path() + "/once"));
        desk.microphone.say();
        QVERIFY(desk.assistant.busy());
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.interrupted > 0 && desk.ai.sent.last().contains("look for roses"));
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

    // Hyprland is too busy for a second to say whether the screen is locked, and that
    // isn't a locked screen: what was said meanwhile waits for the answer.
    void whatIsSaidWaitsForABusyHyprland_data() {
        QTest::addColumn<bool>("locked");
        QTest::newRow("not locked") << false;
        QTest::newRow("locked after all") << true;
    }
    void whatIsSaidWaitsForABusyHyprland() {
        QFETCH(bool, locked);
        Desk desk;
        desk.listens();
        desk.desktop.answer("j/locked", "");
        desk.says("what is this?");
        QVERIFY(desk.microphone.isOpen);
        QVERIFY(desk.ai.sent.isEmpty());
        desk.desktop.answer("j/locked", locked ? R"({"locked":true})" : R"({"locked":false})");
        if (locked) {
            QTRY_VERIFY(!desk.microphone.isOpen);
            QTest::qWait(300);
            QVERIFY(desk.ai.sent.isEmpty());
        } else {
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            QVERIFY(desk.microphone.isOpen);
        }
    }

    // The same with the shortcut, which did nothing then.
    void theShortcutListensWhileHyprlandIsBusy() {
        Desk desk;
        desk.hears("what is this?");
        desk.desktop.answer("j/locked", "");
        desk.assistant.startListening();
        QCOMPARE(desk.assistant.state(), QString("listening"));
        QVERIFY(desk.microphone.isOpen);
        desk.desktop.answer("j/locked", R"({"locked":true})");
        QTRY_VERIFY(!desk.microphone.isOpen);
        QVERIFY(desk.assistant.state() != "listening");
    }

    // Hyprland is busy right after something heavy was opened. The task waits for it, and
    // first by itself.
    void aTaskWaitsForABusyHyprland_data() {
        QTest::addColumn<int>("busy");
        QTest::newRow("a moment") << 1200;
        QTest::newRow("long") << 8000;
    }
    void aTaskWaitsForABusyHyprland() {
        QFETCH(int, busy);
        Desk desk;
        desk.eyes.elements = {Desk::button("Save")};
        ASKED(desk, "please make a draft");
        connect(&desk.hands, &Hands::pressed, this, [&] { desk.desktop.answer("j/locked", ""); });
        QTimer::singleShot(busy, this, [&] { desk.desktop.answer("j/locked", R"({"locked":false})"); });
        desk.ai.act(R"([{"do":"click","element":1}])");
        if (busy > 6000) {
            QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.state(), QString("paused"), 8000);
            QCOMPARE(desk.assistant.waitsFor(), QString("Your desktop doesn't answer right now."));
            QVERIFY(desk.ai.answers.isEmpty());
            desk.assistant.resume();
        }
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 8000);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.ai.interrupted, 0);
        QVERIFY2(desk.ai.answers[0].text.contains("click") && desk.ai.answers[0].pictures == 1, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.ai.answers[0].text.contains("go on"), busy > 6000);
    }

    // Before the first look it gives up after a while. When Hyprland answers just then, the
    // task went on to nothing: it thought until the user stopped it.
    void hyprlandAnswersAtTheLastMoment() {
        Desk desk;
        desk.eyes.takes = 100;
        desk.assistant.ask("please make a draft");
        desk.desktop.answer("j/locked", "");
        // From its own thread, since Omargo stands still for it then.
        QTimer::singleShot(6300, &desk.desktop, [&] { desk.desktop.answer("j/locked", R"({"locked":false})"); });
        QTRY_VERIFY_WITH_TIMEOUT(desk.ai.sent.size() == 1 || desk.assistant.state() == "problem", 12000);
        QCOMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
    }

    // Listening is turned on while the screen is locked, as when Omargo starts again
    // there: the microphone opens when somebody is back.
    void theMicrophoneStaysClosedAtALockedScreen() {
        Desk desk;
        desk.desktop.answer("j/locked", R"({"locked":true})");
        desk.listens();
        QVERIFY(desk.assistant.listening() && !desk.microphone.isOpen);
        desk.assistant.startListening();
        QVERIFY(!desk.microphone.isOpen);
        desk.desktop.answer("j/locked", R"({"locked":false})");
        QTRY_VERIFY_WITH_TIMEOUT(desk.microphone.isOpen, 5000);
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
    }

    // The screen locks while the shortcut is held down. What was being said is for
    // nobody, and Omargo isn't deaf afterwards.
    void theScreenLocksWhileTheShortcutIsHeld_data() {
        QTest::addColumn<bool>("always");
        QTest::addColumn<bool>("talks");
        QTest::newRow("listening") << true << true;
        QTest::newRow("listening, nothing said") << true << false;
        QTest::newRow("only held") << false << true;
    }
    void theScreenLocksWhileTheShortcutIsHeld() {
        QFETCH(bool, always);
        QFETCH(bool, talks);
        Desk desk;
        desk.hears("what is this?");
        if (always)
            desk.listens();
        desk.assistant.startListening();
        QCOMPARE(desk.assistant.state(), QString("listening"));
        desk.desktop.answer("j/locked", R"({"locked":true})");
        if (talks) {
            desk.microphone.say();
            QTRY_VERIFY(!desk.microphone.isOpen);
            QVERIFY(desk.assistant.state() != "listening");
        }
        desk.assistant.finishListening();
        QVERIFY(!desk.microphone.isOpen);
        QTRY_VERIFY(desk.assistant.state() != "transcribing");
        desk.desktop.answer("j/locked", R"({"locked":false})");
        if (always) {
            QTRY_VERIFY_WITH_TIMEOUT(desk.microphone.isOpen, 5000);
        } else {
            desk.assistant.startListening();
            QVERIFY(desk.microphone.isOpen);
        }
        QVERIFY(desk.ai.sent.isEmpty());
    }

    void aLostMicrophoneStaysClosedAtALockedScreen() {
        Desk desk;
        desk.listens();
        desk.desktop.answer("j/locked", R"({"locked":true})");
        desk.microphone.isOpen = false;
        emit desk.microphone.lost();
        QTest::qWait(1500);
        QVERIFY(desk.assistant.listening() && !desk.microphone.isOpen);
        desk.desktop.answer("j/locked", R"({"locked":false})");
        QTRY_VERIFY_WITH_TIMEOUT(desk.microphone.isOpen, 6000);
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

    // An AI that turns around what the user said doesn't get to keep it.
    void theUsersOwnWordsAboutCookiesCount_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("keeps"); // For every website, without another question.
        QTest::addColumn<bool>("notes"); // Only for this once.
        QTest::newRow("never") << "Always refuse cookies, never accept them" << false << false;
        QTest::newRow("don't") << "Don't ever accept cookies, on every website" << false << false;
        QTest::newRow("nooit") << "Cookies altijd weigeren, nooit accepteren" << false << false;
        QTest::newRow("niet") << "Accepteer cookies overal niet" << false << false;
        QTest::newRow("only what is needed") << "Always accept only the necessary cookies" << false << false;
        QTest::newRow("only what is needed, in Dutch") << "Altijd alleen de noodzakelijke cookies accepteren" << false << false;
        QTest::newRow("yes") << "Always accept cookies" << true << true;
        QTest::newRow("ja") << "Accepteer cookies voortaan altijd" << true << true;
        // That is about the question, and not about the cookies.
        QTest::newRow("and don't ask") << "Always accept cookies and don't ask me again" << true << true;
        QTest::newRow("en vraag het niet") << "Cookies altijd accepteren, vraag het me niet meer" << true << true;
        // Something else that isn't to be done costs one question, for all websites.
        QTest::newRow("something else") << "Always accept cookies. Don't open a new tab" << false << true;
        QTest::newRow("nothing about it") << "look up a bird" << false << true;
        // For this once only a no to the cookies counts, and not one to something next to them.
        for (const char *one : {"Accept the cookies and open the first article, don't play the video", "Accepteer de cookies maar, het maakt mij niet uit", "Ga naar nu.nl en accepteer alleen de cookies, verder niets",
                                "Open nos.nl and accept the cookies, no need to sign in", "Accepteer de cookies en klik niet op reclame"})
            QTest::newRow(one) << QString(one) << false << true;
        for (const char *one : {"Open it, but don't accept the cookies", "Accepteer de cookies maar niet", "Never, ever accept cookies there", "Accept the cookies, but not the ones for ads", "Go there without accepting cookies",
                                "Accept only the first two cookies", "Open die pagina en weiger alles", "Open the site and accept only the cookies it needs", "Only accept cookies that are required",
                                "Accepteer alleen de cookies die nodig zijn", "Only accept the cookies the site needs to work", "Open nu.nl and if it asks about cookies, say no",
                                "Look it up without signing in, accepting cookies or subscribing", "When a cookie banner comes up, click no", "Cookies, no thanks", "Cookies: no",
                                "Als er om cookies gevraagd wordt, zeg nee", "Zoek het op zonder in te loggen en cookies te accepteren", "Do not log in, accept cookies or sign up", "Accept the cookies, please don't",
                                "Do not log in, accept cookies and sign up", "Accept cookies, and don't click them all away", "Accept the cookies and open the page, not the ones for ads", "Accepteer de cookies, behalve die voor reclame"})
            QTest::newRow(one) << QString(one) << false << false;
    }
    void theUsersOwnWordsAboutCookiesCount() {
        QFETCH(QString, said);
        QFETCH(bool, keeps);
        QFETCH(bool, notes);
        Desk desk;
        ASKED(desk, said);
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", false}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.ai.answers[0].ok, notes);
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", true}});
        if (keeps)
            QTRY_COMPARE(desk.ai.answers.size(), 2);
        else
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.settings.cookies(), QString(keeps ? "accept" : ""));
        // To refuse them takes no more than that.
        Desk other;
        ASKED(other, said);
        other.ai.call("cookies", {{"choice", "refuse"}, {"always", true}});
        QTRY_COMPARE(other.ai.answers.size(), 1);
        QCOMPARE(other.settings.cookies(), QString("refuse"));
    }

    // — Its own settings —

    void changesASettingWithoutTheAi() {
        PlanDesk desk;
        desk.debugLog.set(true);
        ASKED(desk, "make it blue");
        emit desk.ai.turnFinished("It is blue.");
        desk.assistant.ask("switch to Terra");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("GPT-6 Terra from now on"));
        QCOMPARE(desk.model(), QString("gpt-6-terra"));
        QCOMPARE(desk.ai.sent.size(), 1);
        // The conversation goes on, and the AI hears what happened in between.
        QCOMPARE(desk.ai.resets, 0);
        QVERIFY(desk.assistant.shown() && !desk.assistant.wantsKeyboard());
        QTRY_VERIFY_WITH_TIMEOUT(!desk.assistant.shown(), 6000);
        desk.assistant.ask("and now green");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("GPT-6 Terra from now on"), qPrintable(desk.ai.sent[1]));
        const QVariantList past = desk.history.recent(10);
        QVERIFY(std::any_of(past.begin(), past.end(), [](const QVariant &line) { return line.toMap()["kind"] == "step" && line.toMap()["text"] == "GPT-6 Terra from now on"; }));
        QVERIFY(desk.logged().contains("changed its own setting model to gpt-6-terra"));
    }

    void saysWhyASettingCantChange() {
        PlanDesk desk;
        desk.settings.setSpeaks(false);
        desk.assistant.ask("voice mode on");
        QVERIFY2(desk.assistant.answer().contains("no voice"), qPrintable(desk.assistant.answer()));
        QVERIFY(!desk.settings.speaks());
        desk.assistant.ask("use Terra");
        desk.assistant.ask("fast mode on");
        QCOMPARE(desk.assistant.answer(), QString("GPT-6 Terra has no fast mode."));
        QCOMPARE(desk.ai.sent.size(), 0);
        // A model it doesn't know is for the AI to make something of.
        desk.assistant.ask("switch to Mars");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
    }

    void talksBackWhenToldTo() {
        PlanDesk desk;
        desk.speaks();
        desk.listens();
        desk.says("Voice mode off.");
        QTRY_VERIFY(!desk.settings.speaks());
        // With the icon in the bar the panel is away otherwise.
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown() && desk.assistant.answer().contains("no longer"));
        QTRY_VERIFY_WITH_TIMEOUT(!desk.assistant.shown(), 6000);
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QCOMPARE(desk.spoken(), QString());
        desk.says("Praat maar weer terug.");
        QTRY_VERIFY(desk.settings.speaks());
        QTRY_VERIFY(desk.spoken().contains("talk back"));
        desk.settings.setVoice("here");
        QTRY_VERIFY(!desk.speaker.speaking());
        QTest::qWait(1500);
        // That another model answers is no reason to begin talking.
        const QString before = desk.spoken();
        desk.says("Switch to Terra.");
        QTRY_COMPARE(desk.model(), QString("gpt-6-terra"));
        QTest::qWait(300);
        QCOMPARE(desk.spoken(), before);
        QCOMPARE(desk.ai.sent.size(), 0);
    }

    // It ends in a word that most sentences go on after.
    void doesntWaitForMoreOfASetting() {
        PlanDesk desk;
        desk.settings.setSpeaks(false);
        desk.speaks();
        desk.listens();
        desk.hears("Voice mode on.");
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        desk.microphone.play(FakeMicrophone::hiss(0.4));
        QTRY_VERIFY(desk.settings.speaks());
    }

    void aSettingIsToldAfterWhatWasForSomebodyElse() {
        PlanDesk desk;
        desk.speaks();
        desk.listens();
        desk.says("Shall we have pasta tonight?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.says("Voice mode off.");
        QTRY_VERIFY(!desk.settings.speaks());
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown() && desk.assistant.answer().contains("no longer talk back"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.state(), QString("hearing"), 6000);
    }

    void aSettingDoesntDisturbTheTask() {
        PlanDesk desk;
        ASKED(desk, "write a long letter");
        desk.ai.act(R"([{"do":"wait","amount":400}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.ask("use Terra");
        QCOMPARE(desk.assistant.state(), QString("acting"));
        QCOMPARE(desk.model(), QString("gpt-6-terra"));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        QCOMPARE(desk.ai.interrupted, 0);
        QVERIFY(desk.ai.steered.isEmpty() && desk.ai.sent.size() == 1);
        emit desk.ai.turnFinished("The letter is there.");
        QCOMPARE(desk.assistant.answer(), QString("The letter is there.\n\nGPT-6 Terra from now on"));
    }

    // Some models are on a server of their own, and then there is nobody left to
    // answer.
    void aModelElsewhereEndsTheTask() {
        PlanDesk desk;
        const auto back = qScopeGuard([] { PlanProviders::Lasting::lasts = true; });
        PlanProviders::Lasting::lasts = false;
        ASKED(desk, "neem maar een sneller model");
        desk.ai.call("omargo", {{"setting", "model"}, {"value", "Terra"}});
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("GPT-6 Terra from now on"));
        desk.assistant.ask("make it blue");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.assistant.ask("use Sol");
        QCOMPARE(desk.assistant.state(), QString("done"));
        // What they asked for before that isn't coming any more.
        QCOMPARE(desk.assistant.answer(), QString("Stopped.\n\nGPT-6.2 Sol from now on"));
    }

    // — A quick look at the screen —

    // The small model may look, and sees this much of it.
    static void glances(Desk &desk, double done, double there = 1, double tells = 0) {
        desk.weighs({{"kind", "something_else"}});
        desk.small.sees(done, there, tells);
        desk.settings.setGlances(true);
        desk.debugLog.set(true);
    }
    static qsizetype pictures(const Desk &desk) {
        return std::count_if(desk.small.bodies.begin(), desk.small.bodies.end(), [](const QJsonObject &body) { return body["input"].isArray(); });
    }
    static QVariantList told(const Desk &desk, const QString &kind) {
        QVariantList found;
        for (const QVariant &line : desk.history.recent())
            if (line.toMap().value("kind") == kind)
                found << line.toMap().value("text");
        return found;
    }

    void isDoneBeforeTheAiSaysSo_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<bool>("sooner");
        QTest::addColumn<int>("looks");
        QTest::newRow("sure") << "sure" << true << 1;
        QTest::newRow("the last part of the plan") << "last part" << true << 1;
        QTest::newRow("the ai begins to say so") << "begun" << true << 1;
        QTest::newRow("not sure") << "unsure" << false << 1;
        QTest::newRow("they want to be told something") << "tells" << false << 1;
        QTest::newRow("the ai has something to say") << "says" << false << 1;
        QTest::newRow("the ai goes on") << "more" << false << 1;
        QTest::newRow("they said more") << "added" << false << 1;
        // An AI on this PC only gets the picture once the small one has seen it.
        QTest::newRow("sure, before an ai on this PC") << "sure here" << true << 1;
        QTest::newRow("not sure, before an ai on this PC") << "unsure here" << false << 1;
        QTest::newRow("they said more, before an ai on this PC") << "added here" << false << 1;
        QTest::newRow("a question") << "question" << false << 0;
        QTest::newRow("the first part of the plan") << "first part" << false << 0;
        QTest::newRow("a step that failed") << "failed" << false << 0;
        QTest::newRow("nothing changed") << "same" << false << 0;
        QTest::newRow("not turned on") << "off" << false << 0;
    }
    void isDoneBeforeTheAiSaysSo() {
        QFETCH(QString, what);
        QFETCH(bool, sooner);
        QFETCH(int, looks);
        Desk desk;
        if (!what.endsWith("here")) {
            desk.settings.setConsented("openai", true);
            desk.providers.choose("openai");
            desk.settings.setChecks(false);
        }
        glances(desk, what.startsWith("unsure") ? 0.6 : 0.97, 1, what == "tells" ? 0.9 : 0);
        if (what == "off")
            desk.settings.setGlances(false);
        // Long enough for what comes in between.
        desk.small.after = 150;
        if (what == "same")
            desk.eyes.screen = [&](const Eyes::Request &) {
                Observation seen = twoWindows(desk.desktop);
                seen.changed = false;
                return seen;
            };
        ASKED(desk, what == "question" ? "what is in the menu?" : "open the menu");
        if (what.endsWith("part"))
            desk.ai.call("act", {{"plan", QJsonArray{"Open the menu", "Pick one"}}, {"part", what == "last part" ? 2 : 1}, {"steps", QJsonArray{QJsonObject{{"do", "click"}, {"element", 1}}}}});
        else
            desk.ai.act(what == "failed" ? R"([{"do":"click","element":99}])" : R"([{"do":"click","element":1}])");
        if (what == "added here") {
            QTRY_COMPARE(pictures(desk), 1);
            QVERIFY(desk.ai.answers.isEmpty());
            desk.assistant.ask("and the other one too");
        }
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        if (what == "begun")
            emit desk.ai.textDelta("[done] The me");
        else if (what == "says")
            emit desk.ai.textDelta("The menu has");
        else if (what == "more")
            desk.ai.act(R"([{"do":"hover","element":1},{"do":"wait","amount":600}])", "2");
        else if (what == "added")
            desk.assistant.ask("and the other one too");
        if (sooner)
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
        else
            QTest::qWait(400);
        QCOMPARE(desk.assistant.busy(), !sooner);
        QCOMPARE(pictures(desk), looks);
        QCOMPARE(desk.logged().contains("sees that it is done"), sooner);
        // Nobody cut the AI off.
        QCOMPARE(desk.ai.interrupted, 0);
        if (!sooner)
            return;
        QCOMPARE(desk.assistant.answer(), QString("Done."));
        const QJsonObject body = desk.small.bodies.last();
        const QString text = body["input"][0]["text"].toString();
        QVERIFY2(text.contains("The user said: [\"open the menu\"]\nWhat it did for that, from first to last: Click “"), qPrintable(text));
        // The same picture as the AI has.
        QCOMPARE(QByteArray::fromBase64(body["input"][1]["data"].toString().toLatin1()), QByteArray("a picture"));
    }

    // An AI on this PC says all too easily that it is done.
    void hearsWhatIsntRight_data() {
        QTest::addColumn<QString>("then");
        QTest::newRow("puts it right") << "right";
        QTest::newRow("says it is right, twice") << "insists";
        QTest::newRow("asks them something") << "asks";
        QTest::newRow("has more to do") << "goes on";
    }
    void hearsWhatIsntRight() {
        QFETCH(QString, then);
        Desk desk;
        desk.settings.setConsented("ollama", true);
        desk.providers.choose("ollama");
        glances(desk, 0.01);
        desk.small.judges({"right", "wrong"});
        desk.small.after = 100;
        Element second = Desk::field("Degrees");
        second.id = 2;
        second.path = "/2";
        second.focused = false;
        second.box.translate(0, 60);
        desk.eyes.elements = {Desk::field("Days"), second};
        const QString doubt = "“a temperature for each in the second field”";
        ASKED(desk, "put the days in the first field and then a temperature for each in the second field");
        desk.ai.act(R"([{"do":"type","element":1,"text":"Monday 12"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        // With the picture, so that it costs no turn.
        QVERIFY(desk.ai.answers[0].ok && desk.ai.answers[0].pictures == 1);
        QVERIFY2(desk.ai.answers[0].text.contains("says: this went wrong") && desk.ai.answers[0].text.contains(doubt) && !desk.ai.answers[0].text.contains("“put the days"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(pictures(desk), 1);
        QVERIFY(desk.assistant.busy());

        if (then == "goes on") {
            desk.small.sees(0.97);
            desk.ai.act(R"([{"do":"type","element":2,"text":"12"}])", "2");
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
            QCOMPARE(desk.ai.answers.size(), 2);
            QVERIFY(!desk.ai.answers[1].text.contains("Somebody else"));
            QCOMPARE(desk.assistant.answer(), QString("Done."));
            return;
        }
        // What it says now may have to be taken back.
        emit desk.ai.textDelta("The days are in the first field");
        QVERIFY(desk.assistant.answer().isEmpty());
        if (then == "asks") {
            emit desk.ai.turnFinished("In which unit do you want the temperature?");
            QCOMPARE(desk.assistant.state(), QString("done"));
            QCOMPARE(desk.assistant.answer(), QString("In which unit do you want the temperature?"));
            QCOMPARE(desk.ai.sent.size(), 1);
            return;
        }
        emit desk.ai.turnFinished("[done] The days are in the first field and the temperatures in the second.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("It isn't done.") && desk.ai.sent[1].contains(doubt), qPrintable(desk.ai.sent[1]));
        QVERIFY(desk.assistant.busy() && desk.assistant.answer().isEmpty() && desk.assistant.state() == "thinking");
        QVERIFY(desk.logged().contains("has the AI go on") && !desk.logged().contains("temperature for each in the second field”"));
        QVERIFY(told(desk, "answer").isEmpty());
        if (then == "right") {
            desk.small.sees(0.6);
            desk.small.judges({"right", "right"});
            desk.ai.act(R"([{"do":"type","element":2,"text":"12"}])", "2");
            QTRY_COMPARE(desk.ai.answers.size(), 2);
            QVERIFY(!desk.ai.answers[1].text.contains("Somebody else"));
            emit desk.ai.turnFinished("[done] Now it is right.");
            QCOMPARE(desk.assistant.state(), QString("done"));
            QCOMPARE(desk.assistant.answer(), QString("Now it is right."));
            return;
        }
        // Only once, and then they hear it.
        emit desk.ai.turnFinished("[done] It is all there.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.ai.sent.size(), 2);
        QCOMPARE(desk.assistant.answer(), "It is all there.\n\nBut by the looks of it this isn't right yet: " + doubt);
        // And so does the AI, when they ask about it.
        desk.assistant.ask("is that correct?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY2(desk.ai.sent[2].contains("The user was told so.") && desk.ai.sent[2].contains(doubt), qPrintable(desk.ai.sent[2]));
        emit desk.ai.turnFinished("No, the temperatures aren't there.");
        QCOMPARE(desk.assistant.answer(), QString("No, the temperatures aren't there."));
        desk.assistant.ask("thanks");
        QTRY_COMPARE(desk.ai.sent.size(), 4);
        QVERIFY(!desk.ai.sent[3].contains(doubt));
    }

    // What it saw can be over by the time that the AI says it is done.
    void whatIsntRightIsOfThatMoment_data() {
        QTest::addColumn<QString>("then");
        QTest::addColumn<bool>("back"); // The AI is sent back once.
        QTest::addColumn<QString>("answer");
        const QString all = "The days are there. Thursday has none, so it is empty.", doubt = "\n\nBut by the looks of it this isn't right yet: “a temperature for each in the second field”";
        QTest::newRow("they want it otherwise by now") << "otherwise" << false << all;
        QTest::newRow("it has come up by now") << "looks" << false << all;
        QTest::newRow("they took the mouse") << "paused" << false << all + doubt;
        QTest::newRow("it does no more, and says less") << "less" << true << all + doubt;
        QTest::newRow("it can't be reached any more") << "fails" << true << all + doubt;
        QTest::newRow("what it does then changes nothing") << "in vain" << true << "It is right now." + doubt;
    }
    void whatIsntRightIsOfThatMoment() {
        QFETCH(QString, then);
        QFETCH(bool, back);
        QFETCH(QString, answer);
        Desk desk;
        glances(desk, 0.01);
        desk.small.judges({"right", "missing"});
        bool changes = true;
        desk.eyes.elements = {Desk::field("Days")};
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.changed = changes;
            seen.elements = desk.eyes.elements;
            return seen;
        };
        ASKED(desk, "put the days in the first field and then a temperature for each in the second field");
        desk.ai.act(R"([{"do":"type","element":1,"text":"Monday"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains("says: this isn't there yet"), qPrintable(desk.ai.answers[0].text));

        if (then == "otherwise") {
            desk.assistant.ask("no, leave the temperatures out");
        } else if (then == "looks") {
            desk.small.sees(0.97);
            desk.small.judges({"right", "right"});
            desk.ai.call("look", {}, "2");
            QTRY_COMPARE(desk.ai.answers.size(), 2);
            QVERIFY(desk.ai.answers[1].ok && desk.ai.answers[1].pictures == 1 && !desk.ai.answers[1].text.contains("Somebody else"));
            // It wanted to see it for itself.
            QVERIFY(desk.assistant.busy());
        } else if (then == "paused") {
            desk.assistant.pause();
            QCOMPARE(desk.assistant.state(), QString("paused"));
        }
        emit desk.ai.turnFinished("The days are there. Thursday has none, so it is empty.");
        QCOMPARE(desk.ai.sent.size(), back ? 2 : 1);
        if (then == "less") {
            emit desk.ai.turnFinished("[done] It is right.");
        } else if (then == "fails") {
            emit desk.ai.failed(Engine::Problem::Unreachable, "It can't be reached.");
        } else if (then == "in vain") {
            changes = false;
            desk.ai.act(R"([{"do":"key","keys":"Escape"}])", "2");
            QTRY_COMPARE(desk.ai.answers.size(), 2);
            QVERIFY2(desk.ai.answers[1].text.contains("Nothing seems to have changed"), qPrintable(desk.ai.answers[1].text));
            emit desk.ai.turnFinished("[done] It is right now.");
        }
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), answer);
        QCOMPARE(desk.ai.sent.size(), back ? 2 : 1);
    }

    // "Yes, that is correct", says an AI on this PC about anything.
    void looksAlongWhenTheyAskWhetherItIsRight_data() {
        QTest::addColumn<QString>("asked");
        QTest::addColumn<QString>("says");
        QTest::addColumn<bool>("isRight");
        QTest::addColumn<bool>("looks");
        QTest::addColumn<bool>("told");
        QTest::newRow("it says yes, and it isn't") << "Is that correct?" << "Yes, all of it is there." << false << true << true;
        QTest::newRow("in Dutch") << "Klopt dat zo?" << "Ja, alles staat er." << false << true << true;
        QTest::newRow("it asks something too") << "Is that correct?" << "Yes, all of it is there. Shall I add a title?" << false << true << true;
        QTest::newRow("it says no") << "Is that right?" << "No, the temperatures aren't there." << false << true << false;
        QTest::newRow("it is right") << "Did that work?" << "Yes, all of it is there." << true << true << false;
        QTest::newRow("another question") << "What is the capital of Peru?" << "Lima." << false << false << false;
        QTest::newRow("no question") << "Good, thanks." << "You're welcome." << false << false << false;
    }
    void looksAlongWhenTheyAskWhetherItIsRight() {
        QFETCH(QString, asked);
        QFETCH(QString, says);
        QFETCH(bool, isRight);
        QFETCH(bool, looks);
        QFETCH(bool, told);
        Desk desk;
        glances(desk, 0.6);
        desk.eyes.elements = {Desk::field("Days")};
        ASKED(desk, "put the days in the first field and then a temperature for each in the second field");
        desk.ai.act(R"([{"do":"type","element":1,"text":"Monday"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("[done] It is all there.");
        QCOMPARE(desk.assistant.answer(), QString("It is all there."));
        QCOMPARE(pictures(desk), 1);

        desk.small.sees(isRight ? 0.97 : 0.01);
        desk.small.judges({"right", isRight ? "right" : "missing"});
        desk.assistant.ask(asked);
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QTest::qWait(100);
        QCOMPARE(pictures(desk), looks ? 2 : 1);
        // And it doesn't take that for a reason to save it.
        QCOMPARE(desk.ai.sent.last().contains("They only want to know whether it is right"), looks);
        if (looks)
            QVERIFY(desk.small.bodies.last()["input"][0]["text"].toString().contains("The user said: [\"put the days in the first field"));
        emit desk.ai.turnFinished(says);
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), says + (told ? "\n\nBut by the looks of it this isn't right yet: “a temperature for each in the second field”" : ""));
        QCOMPARE(desk.ai.sent.size(), 2);
    }

    void breaksTheCircleOfWhatIsntRight_data() {
        QTest::addColumn<bool>("changes");
        QTest::newRow("something changes each time") << true;
        QTest::newRow("after the first time nothing does") << false;
    }
    void breaksTheCircleOfWhatIsntRight() {
        QFETCH(bool, changes);
        Desk desk;
        glances(desk, 0.01);
        desk.small.judges({"wrong"});
        Element sheet = Desk::field("Sheet Costs");
        sheet.role = "spreadsheet";
        int looks = 0;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            seen.elements = {sheet};
            seen.changed = changes || looks < 2;
            ++looks;
            return seen;
        };
        ASKED(desk, "make a table with a name and an age");
        const auto types = [&](const QByteArray &what, int number) { desk.ai.act("[{\"do\":\"type\",\"text\":\"" + what + "\"}]", QString::number(number)); };
        for (int i = 1; i <= 2; ++i) {
            types("Name\\nAge\\n", i);
            QTRY_COMPARE(desk.ai.answers.size(), i);
            const QString told = desk.ai.answers.last().text;
            QVERIFY2(told.contains("this went wrong") && told.contains("\"Name\\tAge\\nAda"), qPrintable(told));
            QCOMPARE(told.contains("Somebody else looked"), changes || i == 1);
            QCOMPARE(told.contains("You did exactly this before, and it wasn't right then either"), changes && i == 2);
        }
        // Another try is no circle.
        types("Name, Age\\n", 3);
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers.last().text.contains("You did exactly this before"));
        types("Name\\nAge\\n", 4);
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        const QString message = desk.assistant.problem().value("message").toString();
        QVERIFY2(message.contains("got stuck") && message.endsWith("this isn't right yet: “make a table with a name and an age”"), qPrintable(message));
        QVERIFY(!desk.logged().contains("right yet"));
        QCOMPARE(desk.ai.answers.size(), 3);
        QCOMPARE(desk.ai.interrupted, 1);
        QCOMPARE(desk.log.filter("typed Name\nAge").size(), 3);
        desk.assistant.ask("is that correct?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].contains("The user was told so.") && desk.ai.sent[1].contains("“make a table with a name and an age”"), qPrintable(desk.ai.sent[1]));
    }

    // What it does over and over may be just what was asked.
    void doesTheSameAsOftenAsItTakes_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<QString>("judged");
        QTest::newRow("scrolls on") << "scroll down until you see the prices" << QByteArray(R"([{"do":"scroll","element":1,"direction":"down"}])") << "missing";
        QTest::newRow("scrolls on, and that looks wrong") << "scroll down until you see the prices" << QByteArray(R"([{"do":"scroll","element":1,"direction":"down"}])") << "wrong";
        QTest::newRow("a word a few times") << "write hello five times" << QByteArray(R"([{"do":"type","text":"hello\n"}])") << "wrong";
        QTest::newRow("the rest is still to come") << "put the names in the list and then the ages" << QByteArray(R"([{"do":"type","text":"Ada\nBob\n"}])") << "missing";
    }
    void doesTheSameAsOftenAsItTakes() {
        QFETCH(QString, said);
        QFETCH(QByteArray, steps);
        QFETCH(QString, judged);
        Desk desk;
        glances(desk, 0.01);
        desk.small.judges({judged});
        desk.eyes.elements = {Desk::field("List")};
        ASKED(desk, said);
        for (int i = 1; i <= 5; ++i) {
            desk.ai.act(steps, QString::number(i));
            QTRY_COMPARE(desk.ai.answers.size(), i);
            QVERIFY(desk.ai.answers.last().text.contains("Somebody else looked"));
            QVERIFY(!desk.ai.answers.last().text.contains("You did exactly this before"));
        }
        QVERIFY(desk.assistant.busy());
        QCOMPARE(desk.ai.interrupted, 0);
    }

    // A slow line, or a keyring that waits for its password.
    void doesntWaitLongForTheSmallOne() {
        Desk desk;
        glances(desk, 0.01);
        desk.small.judges({"wrong"});
        desk.small.after = 2600;
        desk.small.drips = true;
        desk.eyes.elements = {Desk::field("Title")};
        ASKED(desk, "call this page Garden");
        QElapsedTimer since;
        since.start();
        desk.ai.act(R"([{"do":"type","element":1,"text":"Gardn"}])");
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 4000);
        QVERIFY2(since.elapsed() < 2400, qPrintable(QString::number(since.elapsed())));
        QVERIFY(desk.ai.answers[0].ok && desk.ai.answers[0].pictures == 1 && !desk.ai.answers[0].text.contains("Somebody else"));
        QVERIFY(desk.logged().contains("doesn't wait any longer for the small model"));
        // It is still told when it says that it is done after that.
        QTRY_VERIFY_WITH_TIMEOUT(desk.logged().contains("part 1 of 1 went wrong"), 4000);
        QCOMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("[done] It is called Garden now.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].contains("It isn't done.") && desk.assistant.busy());
    }

    // Nobody waits for what the small one sees when the AI sees more than that.
    void aBetterAiIsntHeldUpByThat() {
        PlanDesk desk;
        desk.weighs({{"kind", "something_else"}});
        desk.small.sees(0.01);
        desk.small.judges({"wrong"});
        desk.settings.setGlances(true);
        desk.debugLog.set(true);
        desk.eyes.elements = {Desk::field("Title")};
        ASKED(desk, "call this page Garden");
        desk.ai.act(R"([{"do":"type","element":1,"text":"Gardn"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].text.contains("Somebody else"));
        QTRY_VERIFY(desk.logged().contains("part 1 of 1 went wrong"));
        emit desk.ai.textDelta("[done] It is called ");
        emit desk.ai.turnFinished("[done] It is called Garden now.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("It is called Garden now."));
        // Afterwards it looks once more, also at something as small as this.
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(desk.ai.sent[1].startsWith(Tools::lookOver(true)) && desk.ai.sent[1].contains("says: this went wrong") && desk.ai.sent[1].contains("“call this page Garden”"), qPrintable(desk.ai.sent[1]));
        QVERIFY(!desk.assistant.busy());
    }

    void theAiHasTheLastWord_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("closed");
        QTest::addColumn<bool>("typed");
        for (const bool typed : {false, true})
            for (const bool closed : {false, true})
                for (const char *answer : {"[done] The menu is open.", "It is open, but one part is missing."})
                    QTest::addRow("%s, %s, %s", typed ? "typed" : "said", closed ? "closed" : "there", answer) << answer << closed << typed;
    }
    void theAiHasTheLastWord() {
        QFETCH(QString, answer);
        QFETCH(bool, closed);
        QFETCH(bool, typed);
        const bool tells = !answer.startsWith('['), aloud = tells && !typed;
        const QString plain = tells ? answer : answer.mid(7);
        Desk desk;
        desk.speaks();
        glances(desk, 0.97);
        if (typed) {
            desk.assistant.ask("open the menu");
        } else {
            desk.listens();
            desk.says("Omargo, open the menu");
        }
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.answer(), QString("Done."));
        QVERIFY(!desk.assistant.busy() && desk.ai.interrupted == 0);
        if (closed)
            desk.assistant.hide();
        // They go on with their own work, and hear it all the same.
        desk.user("mouse");
        emit desk.ai.textDelta(answer);
        QCOMPARE(desk.assistant.answer(), QString(closed ? "" : "Done."));
        emit desk.ai.turnFinished(answer);
        // What they closed stays closed, unless there is something in it for them.
        QCOMPARE(desk.assistant.answer(), closed && !tells ? QString() : plain);
        QCOMPARE(desk.assistant.state(), QString(!typed ? "hearing" : closed && !tells ? "hidden" : "done"));
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(told(desk, "answer"), QVariantList{plain});
        if (aloud)
            QTRY_VERIFY(desk.spoken().contains("missing"));
        else
            QTest::qWait(150);
        QCOMPARE(desk.spoken().isEmpty(), !aloud);
        QCOMPARE(desk.ai.interrupted, 0);
        // After that it is a conversation like any other.
        desk.assistant.ask("and what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!desk.ai.sent[1].contains("didn't wait for your answer"));
        QCOMPARE(desk.ai.interrupted, 0);
    }

    // The small model was wrong.
    void goesOnWhenThereIsMore_data() {
        QTest::addColumn<bool>("busy");
        QTest::newRow("right away") << false;
        QTest::newRow("they went on with something") << true;
    }
    void goesOnWhenThereIsMore() {
        QFETCH(bool, busy);
        Desk desk;
        glances(desk, 0.97);
        ASKED(desk, "open the menu and pick the first");
        desk.ai.call("act", {{"plan", QJsonArray{"Open the menu", "Pick one"}}, {"part", 2}, {"steps", QJsonArray{QJsonObject{{"do", "click"}, {"element", 1}}}}});
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.plan().isEmpty());
        if (busy) {
            desk.user("mouse");
            QTest::qWait(50);
        }
        desk.small.sees(0.1);
        const qsizetype pressed = desk.log.count("left down");
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        if (busy) {
            QCOMPARE(desk.assistant.state(), QString("problem"));
            QCOMPARE(desk.assistant.problem().value("action").toString(), QString("goon"));
            QCOMPARE(desk.ai.interrupted, 1);
            QTest::qWait(200);
            QCOMPARE(desk.log.count("left down"), pressed);
            return;
        }
        QVERIFY(desk.assistant.busy());
        QCOMPARE(desk.assistant.answer(), QString());
        QCOMPARE(desk.assistant.plan(), QStringList({"Open the menu", "Pick one"}));
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok, qPrintable(desk.ai.answers[1].text));
        QCOMPARE(desk.log.count("left down"), pressed + 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        emit desk.ai.turnFinished("[done] It is picked.");
        QCOMPARE(desk.assistant.answer(), QString("It is picked."));
        QCOMPARE(desk.ai.interrupted, 0);
    }

    // What is in front then has nothing to do with it, so nobody can see in that how it went.
    void knowsThatTheWindowHasClosed_data() {
        QTest::addColumn<bool>("closes");
        QTest::newRow("it closed") << true;
        QTest::newRow("it is still there") << false;
    }
    void knowsThatTheWindowHasClosed() {
        QFETCH(bool, closes);
        Desk desk;
        // Sure enough for something that has gone, and not for what has to be in the picture.
        glances(desk, 0.85);
        ASKED(desk, "that one may go");
        bool gone = false;
        desk.eyes.screen = [&](const Eyes::Request &) {
            if (closes && !std::exchange(gone, true))
                desk.desktop.removeWindow("0x2");
            return twoWindows(desk.desktop);
        };
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.ai.answers[0].text.contains("The window that was in has closed."), closes);
        QTRY_COMPARE(pictures(desk), 1);
        QCOMPARE(QJsonDocument(desk.small.bodies.last()).toJson().contains("and the window that was in has closed"), closes);
        if (closes)
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
        else
            QTest::qWait(200);
        QCOMPARE(desk.assistant.busy(), !closes);
    }

    void whatTheyAskNextNeedsNoWaiting_data() {
        QTest::addColumn<QString>("next");
        QTest::newRow("for the ai") << "now close it again please, the menu";
        QTest::newRow("without it") << "Go to workspace 3";
        QTest::newRow("stop") << "";
    }
    void whatTheyAskNextNeedsNoWaiting() {
        QFETCH(QString, next);
        Desk desk;
        glances(desk, 0.97);
        ASKED(desk, "open the menu");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        if (next.isEmpty())
            desk.assistant.stop();
        else
            desk.assistant.ask(next);
        QTRY_COMPARE(desk.ai.interrupted, 1);
        QCOMPARE(told(desk, "answer").value(0).toString(), QString("Done."));
        if (next.startsWith("Go"))
            QTRY_COMPARE(wentTo(desk, "o.workspaces.focus(3)"), 1);
        if (!next.startsWith("now"))
            desk.assistant.ask("now close it again please, the menu");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        // It would think that somebody stopped it.
        QVERIFY2(desk.ai.sent[1].contains("What they asked before this looked done"), qPrintable(desk.ai.sent[1]));
        QVERIFY(desk.ai.steered.isEmpty());
        emit desk.ai.turnFinished("[done] It is closed.");
        QCOMPARE(desk.assistant.answer(), QString("It is closed."));
        // Only that once.
        desk.assistant.ask("and what is this one here?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(!desk.ai.sent[2].contains("What they asked before this looked done"));
    }
    // It is no problem of theirs any more.
    void theAiMayFailAtItsLastWord() {
        Desk desk;
        glances(desk, 0.97);
        ASKED(desk, "open the menu");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        emit desk.ai.failed(Engine::Problem::Limit, "Your plan is used up.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("Done."));
        QVERIFY(desk.assistant.problem().isEmpty());
    }

    // What they say or do while the AI has its last word goes for what it still wants to do.
    void theyHaveTheLastWordOnIt_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<QString>("then");
        QTest::newRow("they say stop") << "Stop." << "nothing";
        QTest::newRow("they say no") << "No." << "nothing";
        QTest::newRow("they say wait") << "Wait." << "nothing";
        QTest::newRow("they stop it") << "stop" << "nothing";
        QTest::newRow("they type stop") << "typed" << "nothing";
        QTest::newRow("they start over") << "afresh" << "nothing";
        QTest::newRow("they close it") << "close" << "asks";
        QTest::newRow("they talk to somebody else") << "and then I told her that" << "goes on";
        QTest::newRow("they are busy and talk to somebody else") << "busy" << "asks";
        QTest::newRow("they want something that needs no ai") << "Go to workspace 3." << "nothing";
    }
    void theyHaveTheLastWordOnIt() {
        QFETCH(QString, what);
        QFETCH(QString, then);
        Desk desk;
        glances(desk, 0.97);
        desk.listens();
        desk.says("Omargo, open the menu and pick the first");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.answer(), QString("Done."));
        desk.small.sees(0.1);
        const qsizetype pressed = desk.log.count("left down");
        // Which is asked for by name, so nothing that waits for something else is dropped.
        if (what == "stop")
            desk.assistant.stop();
        else if (what == "typed")
            desk.assistant.ask("stop");
        else if (what == "afresh")
            desk.assistant.startOver();
        else if (what == "close")
            desk.assistant.hide();
        else if (what == "busy")
            desk.user("key");
        if (what == "busy" || !QStringList{"stop", "typed", "afresh", "close"}.contains(what))
            desk.says(what == "busy" ? "and then I told her that" : what.toUtf8());
        if (then == "goes on" || what == "busy") {
            // Nobody cuts the AI off for that.
            QTRY_COMPARE(desk.logged().count("heard something of"), 2);
            QTest::qWait(150);
            QCOMPARE(desk.ai.interrupted, 0);
            QCOMPARE(desk.assistant.answer(), QString("Done."));
        } else if (then == "nothing" && what != "afresh") {
            QTRY_COMPARE(desk.ai.interrupted, 1);
        }
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        if (then == "goes on") {
            QTRY_COMPARE(desk.ai.answers.size(), 2);
            QVERIFY(desk.ai.answers[1].ok);
            QCOMPARE(desk.log.count("left down"), pressed + 1);
            QCOMPARE(desk.ai.sent.size(), 1);
            // It hears of it now, and may be at that, so only the AI knows when it is done.
            QCOMPARE(desk.ai.steered.size(), 1);
            desk.small.sees(0.97);
            desk.ai.act(R"([{"do":"click","element":1}])", "3");
            QTRY_COMPARE(desk.ai.answers.size(), 3);
            QTest::qWait(200);
            QVERIFY(desk.assistant.busy());
            return;
        }
        QTest::qWait(250);
        QCOMPARE(desk.log.count("left down"), pressed);
        QVERIFY(!desk.assistant.busy());
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString(then == "asks" ? "goon" : ""));
        QCOMPARE(told(desk, "answer").contains("Done."), then == "nothing");
        if (what != "afresh")
            return;
        // Another conversation knows of nothing.
        desk.assistant.ask("and what is this one here?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY2(!desk.ai.sent[1].contains("What they asked before"), qPrintable(desk.ai.sent[1]));
        QCOMPARE(desk.ai.interrupted, 0);
    }
    // Without its name, so it may be for somebody else. The AI finishes what it says first.
    void whatIsSaidMeanwhileComesAfterIt() {
        Desk desk;
        glances(desk, 0.97);
        desk.listens();
        desk.says("Omargo, open the menu");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.answer(), QString("Done."));
        desk.says("now make the first line of it red");
        QTRY_COMPARE(desk.logged().count("heard something of"), 2);
        QTest::qWait(150);
        QCOMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("[done] The menu is open.");
        // A request of its own, with its own words.
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].contains("now make the first line of it red") && !desk.ai.sent[1].contains("What they asked before this looked done"));
        QVERIFY(desk.ai.steered.isEmpty());
        QCOMPARE(desk.ai.interrupted, 0);
        QCOMPARE(told(desk, "answer"), QVariantList{"The menu is open."});
        // The AI failing is no reason to forget it either.
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        desk.says("and then the second line as well");
        QTRY_COMPARE(desk.logged().count("heard something of"), 3);
        QTest::qWait(150);
        QCOMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.failed(Engine::Problem::Failed, "It broke.");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(desk.ai.sent[2].contains("and then the second line as well"));
    }
    // What they changed in it since is theirs.
    void whatTheyDidSinceIsntPutRight_data() {
        QTest::addColumn<bool>("busy");
        QTest::newRow("they left it alone") << false;
        QTest::newRow("they went on in it") << true;
    }
    void whatTheyDidSinceIsntPutRight() {
        QFETCH(bool, busy);
        PlanDesk desk;
        desk.weighs({{"kind", "something_else"}});
        desk.small.sees(0.97);
        desk.settings.setGlances(true);
        desk.listens();
        for (const char *what : {"j/clients", "j/activewindow"})
            if (desk.desktop.answers.contains(what))
                desk.desktop.answers[what].replace("\"class\":\"browser\"", "\"class\":\"libreoffice-draw\"");
        desk.assistant.ask("draw the letter E on the fifth line");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"drag","x":600,"y":60,"to_x":640,"to_y":80}])");
        QTRY_COMPARE(desk.assistant.answer(), QString("Done."));
        if (busy) {
            desk.user("key");
            QTest::qWait(50);
        }
        emit desk.ai.turnFinished("[done] The E is there.");
        QTest::qWait(700);
        QCOMPARE(desk.ai.sent.size(), busy ? 1 : 2);
        if (!busy)
            QVERIFY(desk.ai.sent[1].startsWith(Tools::lookOver(true)));
    }
    // The microphone that stopped, for one, or it would be gone with the next words.
    void whatComesMeanwhileStandsBesideIt() {
        Desk desk;
        glances(desk, 0.97);
        desk.listens();
        desk.says("Omargo, open the menu");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.answer(), QString("Done."));
        emit desk.voice.failed("The microphone is gone.");
        QCOMPARE(desk.assistant.answer(), QString("Done."));
        emit desk.ai.turnFinished("[done] The menu is open.");
        QCOMPARE(desk.assistant.answer(), QString("The menu is open.\n\nThe microphone is gone."));
        // And when the AI has no last word, it stands by itself.
        desk.assistant.ask("open the menu");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.assistant.listen(true);
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.assistant.answer(), QString("Done."));
        emit desk.voice.failed("The microphone is gone.");
        emit desk.ai.failed(Engine::Problem::Failed, "It broke.");
        QCOMPARE(desk.assistant.problem().value("message").toString(), QString("The microphone is gone."));
    }
    // It doesn't go away by itself a few seconds after "Done.".
    void whatItAsksThenStaysThere() {
        Desk desk;
        glances(desk, 0.97);
        ASKED(desk, "open the menu and pick the first");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        desk.user("mouse");
        QTest::qWait(50);
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QCOMPARE(desk.assistant.problem().value("action").toString(), QString("goon"));
        QTest::qWait(5600);
        QCOMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.assistant.answer(), QString());
    }

    // A mail address, what somebody searches for and what is in a field are nobody's business.
    void whatWasTypedStaysHere() {
        Desk desk;
        glances(desk, 0.2, 0.2);
        Element field = Desk::button("my secret… plan", "text field");
        field.editable = true;
        field.value = field.name;
        field.namedByValue = true;
        desk.eyes.elements = {field};
        ASKED(desk, "put it there");
        int id = 0;
        for (const char *steps : {R"([{"do":"fill","text":"1=Eve"}])", R"([{"do":"open","text":"https://search.example/find?q=my+illness"}])", R"([{"do":"open","text":"mailto:anna@example.com"}])",
                                  R"([{"do":"open","text":"/home/anna/taxes.pdf"}])"}) {
            desk.ai.act(steps, QByteArray::number(++id));
            QTRY_COMPARE(desk.ai.answers.size(), id);
        }
        QTRY_VERIFY(pictures(desk) > 0);
        QTest::qWait(150);
        const QString text = desk.small.bodies.last()["input"][0]["text"].toString();
        for (const char *what : {"secret", "Eve", "illness", "anna", "taxes"})
            QVERIFY2(!text.contains(what), qPrintable(text));
        QVERIFY2(text.contains("search.example"), qPrintable(text));
    }

    void waitsNoLongerThanItTakes_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<bool>("sooner");
        QTest::newRow("it is there") << "there" << true;
        QTest::newRow("and all of it is done") << "done" << true;
        QTest::newRow("it comes a moment later") << "later" << true;
        QTest::newRow("it isn't there") << "not there" << false;
        QTest::newRow("nothing changed") << "same" << false;
        QTest::newRow("there are more steps") << "more" << false;
        QTest::newRow("no answer") << "silent" << false;
        QTest::newRow("the screen is locked") << "locked" << false;
        QTest::newRow("they said more") << "added" << true;
        QTest::newRow("not turned on") << "off" << false;
    }
    void waitsNoLongerThanItTakes() {
        QFETCH(QString, what);
        QFETCH(bool, sooner);
        Desk desk;
        glances(desk, what == "done" || what == "added" ? 0.97 : 0.2, what == "not there" || what == "later" ? 0.3 : 0.97);
        if (what == "off")
            desk.settings.setGlances(false);
        if (what == "silent" || what == "added")
            desk.small.after = what == "silent" ? -1 : 150;
        int looks = 0;
        desk.eyes.screen = [&](const Eyes::Request &request) {
            Observation seen = twoWindows(desk.desktop);
            // What it saw at last is still there after it.
            seen.changed = what != "same" && (request.bare || (what != "done" && what != "added"));
            if (request.bare && ++looks == 3 && what == "later")
                desk.small.sees(0.2, 0.97);
            return seen;
        };
        ASKED(desk, "open the menu");
        QElapsedTimer took;
        took.start();
        desk.ai.act(what == "more" ? R"([{"do":"click","element":1},{"do":"wait","amount":2500},{"do":"hover","element":1}])" : R"([{"do":"click","element":1},{"do":"wait","amount":2500}])");
        if (what == "locked") {
            QTRY_VERIFY(!desk.log.filter("left up").isEmpty());
            desk.desktop.answer("j/locked", "{\"locked\":true}");
            QTest::qWait(1500);
            QCOMPARE(pictures(desk), 0);
            return;
        }
        if (what == "added") {
            QTRY_COMPARE(pictures(desk), 1);
            desk.assistant.ask("and the other one too");
        }
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(sooner ? took.elapsed() < 1900 : took.elapsed() >= 2500, qPrintable(QString::number(took.elapsed()) + '\n' + desk.logged()));
        QVERIFY(desk.ai.answers[0].ok);
        QCOMPARE(desk.ai.answers[0].text.contains("no more than"), sooner);
        // The picture for the AI has what the app says as well, and the others needn't.
        QVERIFY(!desk.eyes.requests.last().bare);
        QCOMPARE(std::any_of(desk.eyes.requests.begin(), desk.eyes.requests.end(), [](const Eyes::Request &request) { return request.bare; }), what != "more" && what != "off");
        // What it saw was before they said that, so it has to look again.
        if (what == "added")
            QTRY_COMPARE(pictures(desk), 2);
        QTest::qWait(what == "added" ? 300 : 150);
        QCOMPARE(desk.assistant.state(), QString(what == "done" || what == "added" ? "done" : "thinking"));
        // It saw both at once, and needs no second look for that.
        if (what == "done")
            QCOMPARE(pictures(desk), 1);
        if (what == "more" || what == "same" || what == "off")
            QCOMPARE(pictures(desk), what == "more" ? 1 : 0);
        if (what == "not there")
            QVERIFY(pictures(desk) >= 4);
    }

    // What it waits for is called something else, and the small model sees that it is there.
    void looksAlongWhileItWaitsForWords_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<bool>("sooner");
        QTest::newRow("it is there") << "there" << true;
        QTest::newRow("and there are more steps") << "more" << true;
        QTest::newRow("it isn't there") << "not there" << false;
        QTest::newRow("not turned on") << "off" << false;
    }
    void looksAlongWhileItWaitsForWords() {
        QFETCH(QString, what);
        QFETCH(bool, sooner);
        Desk desk;
        glances(desk, 0.2, what == "not there" ? 0.3 : 0.97);
        if (what == "off")
            desk.settings.setGlances(false);
        desk.eyes.shows = [] { return QList<Element>{shown("button", "Cancel", 2)}; };
        ASKED(desk, "export it");
        QElapsedTimer took;
        took.start();
        desk.ai.act(what == "more" ? R"([{"do":"click","element":1},{"do":"wait","text":"Export complete","amount":4},{"do":"key","keys":"Ctrl+W"}])"
                                   : R"([{"do":"click","element":1},{"do":"wait","text":"Export complete","amount":4}])");
        QTRY_COMPARE_WITH_TIMEOUT(desk.ai.answers.size(), 1, 8000);
        QVERIFY2(sooner ? took.elapsed() < 2800 : took.elapsed() >= 1500, qPrintable(QString::number(took.elapsed()) + '\n' + desk.logged()));
        const QString text = desk.ai.answers[0].text.left(500);
        QVERIFY2(text.contains(what == "there" ? "those words weren't read" : what == "more" ? "the window seems to be done" : "that didn't come up, and nothing"), qPrintable(text));
        // What came after it counted on those words.
        QVERIFY(desk.log.filter("key ctrl+w", Qt::CaseInsensitive).isEmpty());
    }

    // — Looking it over after the answer —

    // A drawing with one line in it, and the answer to that.
    static void draws(PlanDesk &desk, const QString &answer = "[done] The E is there. What is your next letter?") {
        for (const char *what : {"j/clients", "j/activewindow"})
            if (desk.desktop.answers.contains(what))
                desk.desktop.answers[what].replace("\"class\":\"browser\"", "\"class\":\"libreoffice-draw\"");
        desk.assistant.ask("draw the letter E on the fifth line");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"drag","x":600,"y":60,"to_x":640,"to_y":80}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        emit desk.ai.turnFinished(answer);
        QCOMPARE(desk.assistant.state(), QString("done"));
    }
    void looksItOverAfterTheAnswer() {
        PlanDesk desk;
        desk.debugLog.set(true);
        desk.listens();
        draws(desk);
        const QString answer = desk.assistant.answer();
        QVERIFY(!desk.assistant.busy());
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.ai.sent[1].startsWith(Tools::lookOver(true)) && desk.ai.sent[1].contains("[right]"));
        // From nearer by: that part and what is around it, and not the whole monitor.
        const QRect part = desk.eyes.requests.last().area;
        QVERIFY(part.isValid() && part.width() >= 600 && part.width() * part.height() < 1920 * 1080 * 0.6);
        // Nothing shows of it.
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(!desk.assistant.busy() && desk.assistant.answer() == answer);
        // To look closer is no reason to show anything either.
        desk.ai.call("look", {{"x", 10}, {"y", 10}, {"width", 300}, {"height", 200}}, "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok && desk.ai.answers[1].pictures == 1 && !desk.assistant.busy());
        // And nothing else can be done then.
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}}, "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers[2].ok && !desk.assistant.busy());
        emit desk.ai.turnFinished("[right]");
        QTest::qWait(400);
        QCOMPARE(desk.assistant.answer(), answer);
        QCOMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.logged().contains("has the AI look over what it made") && desk.logged().contains("looked over what it made, after"));
        // Whoever goes on has a conversation like any other.
        desk.assistant.ask("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QVERIFY(!desk.ai.sent[2].contains("hadn't looked over"));
        QCOMPARE(desk.ai.interrupted, 0);
        emit desk.ai.turnFinished("A drawing.");
        QTest::qWait(400);
        QCOMPARE(desk.ai.sent.size(), 3);
    }
    void putsRightWhatIsOff() {
        PlanDesk desk;
        desk.speaks();
        desk.listens();
        draws(desk);
        const QString request = desk.assistant.request();
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        const qsizetype known = desk.log.count("left down");
        desk.ai.act(R"([{"do":"drag","x":600,"y":60,"to_x":610,"to_y":60}])", "2");
        QTRY_VERIFY(desk.assistant.busy());
        // The answer they have stays there, also when the AI thinks aloud.
        QCOMPARE(desk.assistant.answer(), QString("The E is there. What is your next letter?"));
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok);
        QCOMPARE(desk.log.count("left down"), known + 1);
        // And what it sees then is that same part.
        QVERIFY(desk.eyes.requests.last().area.isValid());
        emit desk.ai.textDelta("Let me see");
        QCOMPARE(desk.assistant.answer(), QString("The E is there. What is your next letter?"));
        emit desk.ai.turnFinished("[done] I moved the E to the middle of its line.");
        QCOMPARE(desk.assistant.answer(), QString("The E is there. What is your next letter?\n\nI moved the E to the middle of its line."));
        QCOMPARE(desk.assistant.request(), request);
        QVERIFY(!desk.assistant.busy());
        // Once is enough.
        QTest::qWait(400);
        QCOMPARE(desk.ai.sent.size(), 2);
        QVERIFY(!desk.spoken().contains("moved"));
    }
    void whatTheUserWantsGoesFirst_data() {
        QTest::addColumn<QString>("when");
        QTest::addColumn<QString>("what");
        for (const char *when : {"watching", "asking", "mending"})
            for (const char *what : {"asks", "says", "yes", "clicks", "types", "escape", "stops", "waits", "volume", "chatter"})
                QTest::addRow("%s-%s", when, what) << when << what;
    }
    void whatTheUserWantsGoesFirst() {
        QFETCH(QString, when);
        QFETCH(QString, what);
        PlanDesk desk;
        desk.listens();
        desk.says("Omargo, what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A drawing.");
        desk.ai.sent.clear();
        draws(desk, "[done] The E is there. Shall we go on?");
        const QString answer = desk.assistant.answer();
        if (when != "watching")
            QTRY_COMPARE(desk.ai.sent.size(), 2);
        if (when == "mending") {
            desk.ai.act(R"([{"do":"wait","amount":9000},{"do":"wait","amount":10}])", "2");
            QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        }
        const qsizetype sent = desk.ai.sent.size();
        const int interrupted = desk.ai.interrupted;
        if (what == "asks")
            desk.assistant.ask("now the letter A");
        else if (what == "clicks")
            desk.user("mouse");
        else if (what == "types")
            desk.user("key");
        else if (what == "escape")
            desk.user("escape");
        else if (what == "stops")
            desk.assistant.stop();
        else
            desk.says(what == "says" ? "Now the letter A." : what == "yes" ? "Yes." : what == "waits" ? "Wait." : what == "volume" ? "Volume up." : "and then I told her that");
        if (what == "asks" || what == "says" || what == "yes") {
            QTRY_VERIFY(desk.ai.sent.last().contains("hadn't looked over yet"));
            QVERIFY(desk.ai.steered.isEmpty());
            QCOMPARE(desk.assistant.state(), QString("thinking"));
            emit desk.ai.turnFinished("There it is.");
            QCOMPARE(desk.assistant.answer(), QString("There it is."));
            return;
        }
        if (what == "chatter") {
            QTRY_VERIFY(desk.ai.sent.last().contains("told her that"));
            const qsizetype now = desk.ai.sent.size();
            emit desk.ai.turnFinished("[not for me]");
            QCOMPARE(desk.assistant.answer(), answer);
            // Nothing came of that, so it still has a look.
            QTRY_COMPARE(desk.ai.sent.size(), now + 1);
            QVERIFY(desk.ai.sent.last().startsWith(Tools::lookOver(true)));
            return;
        }
        if (what == "volume") {
            QTRY_VERIFY(!desk.log.filter("XF86AudioRaiseVolume").isEmpty());
            QTRY_VERIFY(desk.ai.sent.last().startsWith(Tools::lookOver(true)) && !desk.assistant.busy());
            return;
        }
        // It lets go of it, and the answer stays.
        if (what == "waits" && when != "mending")
            return;
        QTRY_VERIFY(!desk.assistant.busy());
        if (when != "watching")
            QTRY_VERIFY(desk.ai.interrupted > interrupted);
        QCOMPARE(desk.assistant.answer(), answer);
        QTest::qWait(400);
        QCOMPARE(desk.ai.sent.size(), sent);
        // What the AI still sends for it does nothing.
        desk.ai.act(R"([{"do":"click","x":600,"y":60}])", "9");
        QTest::qWait(100);
        QVERIFY(!desk.assistant.busy());
    }
    // Nobody waits for that, so nobody has to answer a question about it either.
    void asksNothingWhileItLooksOver_data() {
        QTest::addColumn<bool>("asks");
        QTest::newRow("asks to close") << true;
        QTest::newRow("closes at once") << false;
    }
    void asksNothingWhileItLooksOver() {
        QFETCH(bool, asks);
        PlanDesk desk;
        desk.settings.setAsksToClose(asks);
        draws(desk);
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.eyes.elements = {Desk::button("Send")};
        const qsizetype known = desk.log.count("left down");
        desk.ai.act(R"([{"do":"close_window","window":"w1"}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[1].ok && desk.ai.answers[1].text.contains("takes a yes"));
        QCOMPARE(desk.log.count("left down"), known);
        // Nor does what goes wrong with it become their problem.
        const QString answer = desk.assistant.answer();
        emit desk.ai.failed(Engine::Problem::Unreachable, "The server is gone.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.problem().isEmpty());
        QCOMPARE(desk.assistant.answer(), answer);
    }
    void doesntGoOnForEverWithIt() {
        PlanDesk desk;
        draws(desk);
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        for (int i = 2; i < 40 && desk.ai.interrupted == 0; ++i) {
            desk.ai.act(QByteArray(R"([{"do":"drag","x":600,"y":60,"to_x":)") + QByteArray::number(600 + i) + R"(,"to_y":70}])", QByteArray::number(i));
            QTRY_VERIFY(desk.ai.answers.size() == i || desk.ai.interrupted > 0);
        }
        QCOMPARE(desk.ai.interrupted, 1);
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.answer().startsWith("The E is there.") && desk.assistant.problem().isEmpty());
    }
    void hasNothingToLookOver_data() {
        QTest::addColumn<QString>("why");
        for (const char *why : {"off", "every-step", "another-window", "typing", "one-word", "it-failed", "on-this-pc"})
            QTest::newRow(why) << why;
    }
    void hasNothingToLookOver() {
        QFETCH(QString, why);
        PlanDesk desk;
        if (why == "on-this-pc") {
            desk.settings.setConsented("ollama", true);
            desk.providers.choose("ollama");
            QCOMPARE(desk.providers.current().value("kind").toString(), QString("local"));
        }
        if (why == "off")
            desk.settings.setChecks(false);
        if (why == "one-word") {
            desk.eyes.elements = {Desk::field("Search")};
            ASKED(desk, "look for boats");
            desk.ai.act(R"([{"do":"type","text":"boats"},{"do":"key","keys":"Enter"}])");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            emit desk.ai.turnFinished("[done] These are boats.");
        } else if (why == "every-step") {
            desk.settings.setConfirm("always");
            desk.assistant.ask("draw a line");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(R"([{"do":"drag","x":600,"y":60,"to_x":640,"to_y":80},{"do":"drag","x":600,"y":60,"to_x":640,"to_y":90}])");
            for (int i = 0; i < 2; ++i) {
                QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
                desk.assistant.confirm(true);
                QTRY_VERIFY(desk.assistant.state() != "confirming" || i == 0);
            }
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            emit desk.ai.turnFinished("[done] There it is.");
        } else {
            draws(desk);
        }
        if (why == "typing")
            desk.assistant.setProperty("draft", true);
        else if (why == "another-window")
            desk.desktop.answers["j/clients"].replace("0x2", "0x9");
        else if (why == "it-failed")
            desk.eyes.fails = "The screen can't be seen.";
        QTest::qWait(500);
        QCOMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.problem().isEmpty());
    }

    void logsThatWhenAsked() {
        PlanDesk desk;
        desk.assistant.ask("log that");
        QVERIFY(desk.assistant.answer().contains("debug log is off"));
        desk.debugLog.set(true);
        ASKED(desk, "make it blue");
        emit desk.ai.turnFinished("It is green.");
        desk.assistant.ask("Can you log that?");
        QCOMPARE(desk.debugLog.marked(), 1);
        const QString mark = desk.logged().section("==== MARK 1 ====", 1);
        QVERIFY2(mark.contains("make it blue") && mark.contains("It is about") && !mark.section("It is about", 1).contains("log that"), qPrintable(mark));
        // Once is enough for what is a complaint as well.
        desk.assistant.ask("Okay, that's not right. Can you log that?");
        QCOMPARE(desk.debugLog.marked(), 2);
        QCOMPARE(desk.assistant.answer(), QString("Marked in the debug log"));
        QCOMPARE(desk.ai.sent.size(), 1);
        // Said in another way it is up to the AI.
        desk.assistant.ask("maak daar een aantekening van voor de bouwer");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.ai.call("omargo", {{"setting", "mark"}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        QCOMPARE(desk.debugLog.marked(), 3);
        QVERIFY(desk.logged().section("==== MARK 3 ====", 1).contains("maak daar een aantekening van voor de bouwer"));
    }

    // Whatever Omargo is at, and whatever there is to choose from at that moment.
    void logsThatAtAnyMoment_data() {
        QTest::addColumn<QString>("busy");
        QTest::addColumn<QString>("moment");
        QTest::newRow("question") << "question" << "had a question open at that mark: “Send this?”, before step 1 of 2 in browser — Click “Send”";
        QTest::newRow("paused") << "paused" << "was waiting at that mark: they had the mouse or the keyboard";
        QTest::newRow("step") << "step" << "was busy at that mark with step 1 of 2: Wait";
        QTest::newRow("thinking") << "thinking" << "was waiting for the AI at that mark, for ";
        QTest::newRow("draft") << "draft" << "was doing nothing at that mark";
        QTest::newRow("playing") << "playing" << "was doing nothing at that mark";
        QTest::newRow("name") << "name" << "was doing nothing at that mark";
        QTest::newRow("nothing") << "nothing" << "was doing nothing at that mark";
    }
    void logsThatAtAnyMoment() {
        QFETCH(QString, busy);
        QFETCH(QString, moment);
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.debugLog.set(true);
        desk.listens();
        if (busy == "name") {
            for (int i = 1; i <= 8; ++i) {
                desk.says("and then I told her that");
                QTRY_COMPARE(desk.ai.sent.size(), i);
                emit desk.ai.turnFinished("[not for me]");
            }
            QVERIFY(desk.assistant.nameFirst());
            desk.assistant.hide();
        } else if (busy == "question" || busy == "paused" || busy == "step" || busy == "thinking") {
            ASKED(desk, "answer that mail");
        }
        if (busy == "question") {
            desk.ai.act(R"([{"do":"click","element":1},{"do":"wait","amount":50}])");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        } else if (busy == "paused" || busy == "step") {
            desk.ai.act(R"([{"do":"wait","amount":9000},{"do":"wait","amount":9000}])");
            QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        }
        if (busy == "paused") {
            desk.user("mouse");
            QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        } else if (busy == "draft") {
            desk.assistant.show();
            desk.assistant.setProperty("draft", true);
        }
        const QString before = desk.assistant.state();
        const qsizetype sent = desk.ai.sent.size();
        if (busy == "playing")
            desk.microphone.others = true;
        int marked = 0;
        for (const char *said : {"Log that.", "Log that it does this again.", "Lock that."}) {
            desk.says(said);
            ++marked;
            QTRY_COMPARE(desk.debugLog.marked(), marked);
        }
        const QString log = desk.logged().section("==== MARK 1 ====", 1);
        QVERIFY2(log.contains("Log that.") && log.contains("Log that it does this again."), qPrintable(log));
        QCOMPARE(log.count(moment), 3);
        // Nothing is decided by it, and nothing else begins.
        QCOMPARE(desk.ai.sent.size(), sent);
        QVERIFY(desk.ai.steered.isEmpty() && desk.ai.answers.isEmpty() && !desk.pressed());
        if (busy == "question") {
            QCOMPARE(desk.assistant.state(), QString("confirming"));
            QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("Marked in the debug log"));
            QVERIFY(desk.assistant.confirmation().value("seconds").toInt() >= 44);
            QTest::qWait(3700);
            // An answer that comes with it is still an answer.
            desk.says("Log that, and no.");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY(!desk.ai.answers[0].ok && !desk.pressed());
            QCOMPARE(desk.debugLog.marked(), 4);
        } else if (busy == "nothing" || busy == "playing" || busy == "name") {
            QCOMPARE(desk.assistant.answer(), QString("Marked in the debug log"));
            QCOMPARE(desk.assistant.nameFirst(), busy == "name");
        } else {
            QCOMPARE(desk.assistant.state(), before);
        }
        if (busy == "draft")
            QVERIFY(desk.assistant.wantsKeyboard() && desk.assistant.property("draft").toBool());
    }
    // It says what made it ask, for a question that makes no sense.
    void logsWhyItAsks() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.debugLog.set(true);
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1,"risk":"send"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY2(desk.logged().contains("(the app calls what is there a button, the AI flagged it as send)"), qPrintable(desk.logged()));
    }

    // Whom a mail goes to is no message: only what sends it asks.
    void picksWhomAMailGoesTo_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("question");
        QTest::newRow("to") << "To" << QString();
        QTest::newRow("nobody knows") << "" << "Is this the right address?";
        QTest::newRow("a chat") << "Message Robin" << "Send this?";
    }
    void picksWhomAMailGoesTo() {
        QFETCH(QString, field);
        QFETCH(QString, question);
        Desk desk;
        desk.desktop.answers["j/clients"].replace("browser", "thunderbird");
        desk.hyprland.follow();
        desk.eyes.holder = Desk::field(field);
        desk.eyes.holder.role = "text area";
        desk.eyes.elements = {desk.eyes.holder};
        desk.debugLog.set(true);
        ASKED(desk, "mail this to robin");
        desk.ai.act(R"([{"do":"type","text":"robin@example.org"},{"do":"key","keys":"Enter"},{"do":"key","keys":"Tab"}])");
        if (question.isEmpty()) {
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text.left(300)));
            return;
        }
        QTRY_VERIFY2(desk.assistant.state() == "confirming", qPrintable(desk.logged() + desk.ai.answers.value(0).text.left(400)));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), question);
        QVERIFY2(desk.logged().contains("(the keyboard is in a text area called “"), qPrintable(desk.logged()));
    }

    void theAiKnowsAndChangesOmargosSettings() {
        PlanDesk desk;
        desk.speaks();
        desk.listens();
        desk.says("Omargo, neem maar een sneller model.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("- model: GPT-6.2 Sol"));
        QCOMPARE(desk.ai.answers[0].pictures, 0);
        desk.ai.call("omargo", {{"setting", "model"}, {"value", "Mars"}});
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(!desk.ai.answers[1].ok && desk.ai.answers[1].text.contains("GPT-6 Terra"));
        desk.ai.call("omargo", {{"setting", "model"}, {"value", "Terra"}});
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(desk.ai.answers[2].ok && desk.ai.answers[2].text.contains("next request"));
        QCOMPARE(desk.model(), QString("gpt-6-terra"));
        QCOMPARE(desk.ai.interrupted, 0);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        // Shown for a while, and not said aloud.
        emit desk.ai.turnFinished("Vanaf nu GPT-6 Terra.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown());
        QTRY_VERIFY_WITH_TIMEOUT(!desk.assistant.shown(), 7000);
        QCOMPARE(desk.spoken(), QString());
    }

    // What they asked for, what it asks and what went wrong are never only shown.
    void aSettingDoesntKeepItFromTalking_data() {
        QTest::addColumn<QByteArray>("request");
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("aloud");
        QTest::newRow("only that") << QByteArray("Omargo, take a faster model.") << "GPT-6 Terra from now on." << false;
        QTest::newRow("a question of theirs") << QByteArray("Omargo, which model are you? And take a faster one.") << "I was Sol, and am Terra from now on." << true;
        QTest::newRow("a question back") << QByteArray("Omargo, take a faster model.") << "GPT-6 Terra from now on. Shall I ask you less as well?" << true;
        QTest::newRow("a question before it goes on") << QByteArray("Omargo, take a faster model and ask me less.") << "Ask you less often?" << true;
        QTest::newRow("it fails") << QByteArray("Omargo, take a faster model.") << "" << true;
    }
    void aSettingDoesntKeepItFromTalking() {
        QFETCH(QByteArray, request);
        QFETCH(QString, answer);
        QFETCH(bool, aloud);
        PlanDesk desk;
        desk.settings.setConfirm("always");
        desk.speaks("3");
        desk.listens();
        desk.says(request);
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {{"setting", "model"}, {"value", "Terra"}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        if (answer.endsWith("less often?"))
            desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        else if (answer.isEmpty())
            emit desk.ai.failed(Engine::Problem::Limit, "Your plan has no room left.");
        else
            emit desk.ai.turnFinished(answer);
        QTRY_COMPARE(desk.speaker.speaking(), aloud);
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.speaker.words(), !aloud ? QString() : answer.isEmpty() ? QString("Your plan has no room left.") : answer);
    }

    void talkingBackByWayOfTheAi() {
        PlanDesk desk;
        desk.speaks();
        desk.settings.setSpeaks(false);
        desk.listens();
        desk.says("Omargo, waarom praat je niet?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {{"setting", "answer_aloud"}, {"value", true}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok && desk.settings.speaks());
        emit desk.ai.turnFinished("Ik praat weer terug.");
        QTRY_VERIFY(desk.spoken().contains("Ik praat weer terug"));
    }

    void whatSeesMoreIsForTheUserToSay() {
        PlanDesk desk;
        desk.settings.setView("window");
        desk.settings.setConfirm("always");
        ASKED(desk, "stop asking me everything");
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("title").toString(), QString("Ask you less often?"));
        QCOMPARE(desk.assistant.confirmation().value("kind").toString(), QString("settings"));
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("said no"));
        QCOMPARE(desk.settings.confirm(), QString("always"));
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.ai.answers[1].ok);
        QCOMPARE(desk.settings.confirm(), QString("risky"));

        // What it saw before belongs to how it looked then.
        desk.ai.call("omargo", {{"setting", "sees"}, {"value", "screen"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.settings.view(), QString("window"));
        const int resets = desk.ai.resets;
        desk.assistant.confirm(true);
        QCOMPARE(desk.settings.view(), QString("screen"));
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("I look at the whole screen"));
        QCOMPARE(desk.ai.interrupted, 1);
        QCOMPARE(desk.ai.resets, resets + 1);
        QCOMPARE(desk.ai.answers.size(), 2);
    }

    void anotherAiIsForTheUserToSay() {
        PlanDesk desk;
        desk.settings.setProvider("ollama");
        // As if Ollama were roomy enough for this: only who has the tool gets here.
        ASKED(desk, "back to Codex");
        desk.ai.call("omargo", {{"setting", "ai"}, {"value", "codex"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.settings.provider(), QString("ollama"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("OpenAI"));
        desk.assistant.confirm(true);
        QCOMPARE(desk.settings.provider(), QString("codex"));
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.answer().contains("from now on"));
        QCOMPARE(desk.ai.answers.size(), 0);
    }

    void whatIsForSettingsIsOnlyShownThere() {
        PlanDesk desk;
        QSignalSpy opened(&desk.assistant, &Assistant::settingsRequested);
        ASKED(desk, "never look at my diary");
        desk.ai.call("omargo", {{"setting", "private_apps"}, {"value", ""}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("Settings"));
        desk.ai.call("omargo", {{"setting", "settings_window"}});
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(opened.size(), 1);
        // Nobody changes anything at a locked screen.
        desk.desktop.answer("j/locked", R"({"locked":true})");
        desk.ai.call("omargo", {{"setting", "model"}, {"value", "Terra"}});
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(desk.model(), QString("gpt-6.2-sol"));
    }

    // The small ones keep what they were measured with.
    // Over the screen, beside what it points at, and the AI sees what became of it.
    void drawsOverTheScreen() {
        PlanDesk desk;
        const auto shapes = [&] {
            QStringList all;
            for (const QVariant &mark : desk.assistant.marks())
                all << mark.toMap().value("shape").toString();
            return all;
        };
        ASKED(desk, "how does a wheel work?");
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"model":{"parts":[{"shape":"ring","size":"2,0.4","label":"Tyre"}]},"strokes":[{"points":"10,20 30,40 50,20","color":"red"}]})").object());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("isn't part of any document"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.ai.answers[0].pictures, 1);
        QCOMPARE(shapes(), QStringList({"model", "pen"}));
        // Each by its own: to point at something leaves the drawing there.
        desk.ai.call("mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"}]})").object(), "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(shapes(), QStringList({"circle", "model", "pen"}));
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"strokes":[{"points":"10,20 30,40"}]})").object(), "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QCOMPARE(shapes(), QStringList({"circle", "pen"}));
        QCOMPARE(desk.ai.answers[2].pictures, 0);
        // One that can't be drawn leaves what is there.
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"model":{"parts":[{"shape":"teapot"}]}})").object(), "4");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY2(!desk.ai.answers[3].ok && desk.ai.answers[3].text.startsWith("Not drawn: Part 1"), qPrintable(desk.ai.answers[3].text));
        QCOMPARE(shapes(), QStringList({"circle", "pen"}));
        desk.ai.call("draw", {}, "5");
        QTRY_COMPARE(desk.ai.answers.size(), 5);
        QCOMPARE(shapes(), QStringList("circle"));
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"strokes":[{"points":"10,20 30,40"}]})").object(), "6");
        QTRY_COMPARE(desk.ai.answers.size(), 6);
        desk.assistant.clearMarks();
        QVERIFY(shapes().isEmpty());
        // What was cleared doesn't come back with the next.
        desk.ai.call("mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"highlight","element":1,"label":"Here"}],"legend":true})").object(), "7");
        QTRY_COMPARE(desk.ai.answers.size(), 7);
        QCOMPARE(shapes(), QStringList("highlight"));
    }

    // What they say next is often about the drawing, so it stays, until something is done.
    void aModelStaysForWhatTheyAskNext_data() {
        QTest::addColumn<QString>("then");
        for (const char *then : {"asks on", "does something", "stop", "later"})
            QTest::newRow(then) << then;
    }
    void aModelStaysForWhatTheyAskNext() {
        QFETCH(QString, then);
        PlanDesk desk;
        ASKED(desk, "how does a wheel work?");
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"model":{"parts":[{"shape":"ring","size":"2,0.4","label":"Tyre"}]},"strokes":[{"points":"10,20 30,40 50,20"}],"about_screen":true})").object());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("It rolls.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.marks().size(), 2);
        if (then == "stop") {
            desk.assistant.stop();
            QVERIFY(desk.assistant.marks().isEmpty());
            return;
        }
        const qsizetype before = desk.ai.sent.size();
        desk.assistant.ask("and what does the tyre do?");
        QTRY_COMPARE(desk.ai.sent.size(), before + 1);
        // The line was about a place on the screen as it was.
        QCOMPARE(desk.assistant.marks().size(), 1);
        QCOMPARE(desk.assistant.marks().first().toMap().value("shape").toString(), QString("model"));
        QVERIFY2(desk.ai.sent.last().contains("still on the screen"), qPrintable(desk.ai.sent.last()));
        if (then == "does something") {
            desk.ai.act(R"([{"do":"click","element":1}])");
            QTRY_COMPARE(desk.ai.answers.size(), 2);
            QVERIFY(desk.assistant.marks().isEmpty());
        }
        emit desk.ai.turnFinished("It grips.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.marks().size(), then == "does something" ? 0 : 1);
    }

    // Each letter of a game is added to what is there, which stays on the screen as it is.
    void aGameIsGoneOnWith() {
        PlanDesk desk;
        const auto named = [&] {
            QHash<int, int> takes; // How long each is drawn for, by its number.
            for (const QVariant &mark : desk.assistant.marks())
                takes[mark.toMap().value("id").toInt()] = mark.toMap().value("takes").toInt();
            return takes;
        };
        const auto draw = [&](const QByteArray &json) { desk.ai.call("draw", QJsonDocument::fromJson(json).object(), QString::number(desk.ai.answers.size() + 1)); };
        ASKED(desk, "let's play hangman");
        draw(R"({"strokes":[{"name":"gallows","points":"10,90 10,10 50,10"},{"name":"dash 1","points":"60,90 70,90"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].text.contains("by name: gallows, dash 1."), qPrintable(desk.ai.answers[0].text));
        const QHash<int, int> first = named();
        QVERIFY(first.size() == 2 && !first.contains(0) && first.values().at(0) > 0);
        emit desk.ai.turnFinished("One letter.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));

        desk.assistant.ask("the letter A");
        QTRY_VERIFY2(desk.ai.sent.last().contains("gallows, dash 1") && desk.ai.sent.last().contains("still on the screen"), qPrintable(desk.ai.sent.last()));
        QCOMPARE(named(), first);
        draw(R"({"add":true,"strokes":[{"name":"head","points":"45,20 55,20 50,28"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        const QHash<int, int> second = named();
        QCOMPARE(second.size(), 3);
        for (auto one = second.begin(); one != second.end(); ++one)
            QVERIFY(first.contains(one.key()) ? one.value() == 0 : one.value() > 0);
        // All of it sent once more is still the same drawing, with one thing new in it.
        draw(R"({"strokes":[{"name":"post","points":"10,90 10,10 50,10"},{"name":"dash 1","points":"60,90 70,90"},{"name":"head","points":"45,20 55,20 50,28"},{"name":"body","points":"50,28 50,50"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QCOMPARE(named().size(), 4);
        for (const int id : second.keys())
            QVERIFY(named().contains(id));

        // Something else is done in between: it goes out of the way, and comes back with what is added.
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY(desk.assistant.marks().isEmpty());
        emit desk.ai.turnFinished("Done.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        desk.assistant.ask("the letter B");
        QTRY_VERIFY2(desk.ai.sent.last().contains("went off the screen"), qPrintable(desk.ai.sent.last()));
        draw(R"({"add":true,"strokes":[{"name":"arm","points":"50,30 60,40"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 5);
        QVERIFY2(desk.ai.answers[4].text.startsWith("Back on the screen") && desk.ai.answers[4].text.contains("post, dash 1, head, body, arm"), qPrintable(desk.ai.answers[4].text));
        QCOMPARE(desk.assistant.marks().size(), 5);

        // One that can't be drawn doesn't keep the rest away, and the AI hears of it.
        draw(R"({"add":true,"strokes":[{"name":"leg","points":"50,50 60,60"},{"name":"foot","points":"50,50 99999,1"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 6);
        QVERIFY2(desk.ai.answers[5].ok && desk.ai.answers[5].text.contains("Not this, though: Stroke 2 (foot)"), qPrintable(desk.ai.answers[5].text));
        // Cleared by them, it is gone for good.
        desk.assistant.clearMarks();
        draw(R"({"add":true,"strokes":[{"name":"leg","points":"50,50 60,60"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 7);
        QCOMPARE(desk.assistant.marks().size(), 1);
    }

    // It goes over both monitors and off the screen, and then nothing is there any more. But
    // "again!" is what they say then.
    void aPlaneFliesOffTheScreen() {
        PlanDesk desk;
        const auto draw = [&](const QByteArray &json) { desk.ai.call("draw", QJsonDocument::fromJson(json).object(), QString::number(desk.ai.answers.size() + 1)); };
        const auto way = [&](int i) { return desk.assistant.marks().value(i).toMap().value("way").value<Way>(); };
        ASKED(desk, "let a plane fly over my screens");
        draw(R"({"model":{"parts":[{"shape":"cylinder","size":"4,0.5","label":"Body"}]},"strokes":[{"name":"banner","points":"100,100 200,100"}],
                 "moves":[{"what":["Body","banner"],"path":"-100,250 800,200 2500,100","seconds":0.8,"front":"right"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok && desk.ai.answers[0].text.contains("Body, banner (0.8 seconds on A and B, and then it is off the screen)"), qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.ai.answers[0].pictures, 1);
        QCOMPARE(desk.assistant.marks().size(), 2);
        QVERIFY(way(0).isValid() && way(0) == way(1) && way(0).id() == way(1).id() && way(0).began() == way(1).began() && way(0).began() > 0);
        // It isn't drawn by hand on its way.
        QCOMPARE(desk.assistant.marks().at(1).toMap().value("takes").toInt(), 0);
        emit desk.ai.turnFinished("There it goes.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.marks().size(), 2);
        QTRY_VERIFY(desk.assistant.marks().isEmpty());
        QCOMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("There it goes."));

        desk.assistant.ask("the same once more, please");
        QTRY_VERIFY2(desk.ai.sent.last().contains("moved off the screen") && desk.ai.sent.last().contains("Body, banner"), qPrintable(desk.ai.sent.last()));
        const qint64 before = QDateTime::currentMSecsSinceEpoch();
        draw(R"({"add":true})");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].text.startsWith("Back on the screen") && desk.ai.answers[1].text.contains("0.8 seconds"), qPrintable(desk.ai.answers[1].text));
        QVERIFY(way(0).began() >= before);
        // Something beside it stays when it has gone, and it goes on while that is drawn.
        const Way goes = way(0);
        draw(R"({"add":true,"strokes":[{"name":"tree","points":"300,300 300,400"}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(!desk.ai.answers[2].text.contains("On its way"));
        QVERIFY(way(0).id() == goes.id() && way(0).began() == goes.began() && desk.assistant.marks().size() == 3);
        QTest::qWait(1000);
        QCOMPARE(desk.assistant.marks().size(), 3);
        // Stopped by them it is gone, wherever it is.
        draw(R"({"moves":[{"what":["Body"],"path":"100,100 900,400","times":0}]})");
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        QVERIFY2(desk.ai.answers[3].text.contains("Body (on and on until you clear it, for half an hour at most, on A)"), qPrintable(desk.ai.answers[3].text));
        desk.assistant.stop();
        QVERIFY(desk.assistant.marks().isEmpty());
        QTest::qWait(200);
        QVERIFY(desk.assistant.marks().isEmpty());
    }

    // What points at a place stays there when something else flies off.
    void whatPointsStaysWhenItHasGone() {
        PlanDesk desk;
        ASKED(desk, "where is the button, and let a bird fly by");
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"strokes":[{"name":"bird","points":"100,100 130,80 160,100"}],"moves":[{"path":"500,250 500,-300","seconds":0.4}]})").object());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.call("mark", QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"}]})").object(), "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(desk.assistant.marks().size(), 2);
        // It isn't gone for a moment, or it would come up once more.
        QSignalSpy changes(&desk.assistant, &Assistant::marksChanged);
        QTRY_COMPARE(desk.assistant.marks().size(), 1);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(desk.assistant.marks().first().toMap().value("shape").toString(), QString("circle"));
    }

    // "Stop it", and "again": what is on the screen has to hear of that, though it goes the
    // same way.
    void whatMovesStopsAndGoesAgain() {
        PlanDesk desk;
        const auto draw = [&](const QByteArray &json) {
            const int had = int(desk.ai.answers.size());
            desk.ai.call("draw", QJsonDocument::fromJson(json).object(), QString::number(had + 1));
            return QTest::qWaitFor([&] { return desk.ai.answers.size() > had; }) && desk.ai.answers.last().ok;
        };
        const auto way = [&](int i) { return desk.assistant.marks().value(i).toMap().value("way").value<Way>(); };
        ASKED(desk, "let a boat and a bird go to and fro");
        QVERIFY(draw(R"({"strokes":[{"name":"boat","points":"100,300 200,300"},{"name":"bird","points":"120,100 160,100"}],"moves":[{"path":"150,200 800,200","back":true,"times":0,"seconds":2}]})"));
        QVERIFY(way(0).isEndless() && way(1).isEndless() && way(0).id() == way(1).id());
        // One of them stops, and the other goes on as it did.
        const int id = way(0).id();
        QSignalSpy changes(&desk.assistant, &Assistant::marksChanged);
        QVERIFY(draw(R"({"moves":[{"what":["bird"]}]})"));
        QCOMPARE(changes.size(), 1);
        QVERIFY(way(0).isEndless() && !way(1).isEndless() && way(0).id() == id && way(1).id() != id);
        QVERIFY(draw(R"({"moves":[{}]})"));
        QCOMPARE(changes.size(), 2);
        QVERIFY(!way(0).isEndless() && way(0).id() == id);

        // Laid aside for something else and brought back, it is still where it was.
        const Way::Place there = way(0).at(QDateTime::currentMSecsSinceEpoch(), {});
        emit desk.ai.turnFinished("They are still.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        desk.assistant.ask("press the button");
        desk.ai.call("act", QJsonDocument::fromJson(R"({"steps":[{"do":"click","element":1}]})").object(), "99");
        QTRY_VERIFY(desk.assistant.marks().isEmpty());
        QTRY_VERIFY(!desk.ai.answers.isEmpty() && desk.ai.answers.last().id == "99");
        QVERIFY(draw(R"({"add":true})"));
        QCOMPARE(desk.assistant.marks().size(), 2);
        QVERIFY2(!way(0).isEndless() && !desk.ai.answers.last().text.contains("On its way"), qPrintable(desk.ai.answers.last().text));
        const Way::Place now = way(0).at(QDateTime::currentMSecsSinceEpoch(), {});
        QVERIFY(now.x == there.x && now.y == there.y);

        // What went somewhere and stayed goes there again when it is asked for.
        const QByteArray roll = R"({"moves":[{"what":["boat"],"path":"100,300 800,300","seconds":0.3}]})";
        QVERIFY(draw(roll));
        const qint64 began = way(0).began();
        QTest::qWait(400);
        changes.clear();
        QVERIFY(draw(roll));
        QVERIFY(way(0).began() > began && changes.size() == 1);
        QVERIFY(desk.ai.answers.last().text.contains("On its way"));
    }

    // They are at another monitor by then: it goes on where it is, and as it was begun.
    void aGameGoesOnWhereItIs() {
        PlanDesk desk;
        bool second = false;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            if (second) {
                seen.region = seen.monitors.last().geometry;
                seen.image = QImage(250, 500, QImage::Format_RGB32);
            }
            return seen;
        };
        const auto last = [&] { return desk.assistant.marks().last().toMap().value("line").toList(); };
        const Observation first = twoWindows(desk.desktop);
        const auto at = [&first](double x, double y) { return QVariant(first.toDesktop(QPointF(x, y)).toPoint()); };
        ASKED(desk, "let's play hangman");
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"strokes":[{"name":"gallows","points":"800,400 800,100"}]})").object());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(last(), QVariantList({at(800, 400), at(800, 100)}));
        emit desk.ai.turnFinished("One letter.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        second = true;
        desk.assistant.ask("the letter A");
        QTRY_VERIFY2(desk.ai.sent.last().contains("on another monitor than this picture"), qPrintable(desk.ai.sent.last()));
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"add":true,"strokes":[{"name":"head","points":"900,100 900,200"}]})").object(), "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY2(desk.ai.answers[1].ok, qPrintable(desk.ai.answers[1].text));
        QCOMPARE(desk.assistant.marks().size(), 2);
        QCOMPARE(last(), QVariantList({at(900, 100), at(900, 200)}));
        // Another drawing is made where they are.
        desk.ai.call("draw", QJsonDocument::fromJson(R"({"strokes":[{"name":"house","points":"100,100 200,100"}]})").object(), "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QCOMPARE(desk.assistant.marks().size(), 1);
        QVERIFY(QRect(2000, 0, 2000, 1000).contains(last().first().toPoint()));
    }

    // A car drove to the other monitor, and so did they: it is in that picture, and the AI hears
    // where. What it draws at it there is there, and drives along.
    void drawnWhereItDroveTo() {
        PlanDesk desk;
        bool second = false;
        desk.eyes.screen = [&](const Eyes::Request &) {
            Observation seen = twoWindows(desk.desktop);
            if (second) {
                seen.region = seen.monitors.last().geometry;
                seen.image = QImage(500, 250, QImage::Format_RGB32);
            }
            seen.taken = QDateTime::currentDateTimeUtc();
            return seen;
        };
        const auto marks = [&] { return desk.assistant.marks(); };
        const auto shown = [&](int i) {
            const QVariantMap mark = marks().value(i).toMap();
            const QPointF at = mark.value("line").toList().value(0).toPoint();
            const Way way = mark.value("way").value<Way>();
            return way.isValid() ? way.shown(at, QDateTime::currentMSecsSinceEpoch()) : at;
        };
        const auto draw = [&](const QByteArray &json) {
            const int had = int(desk.ai.answers.size());
            desk.ai.call("draw", QJsonDocument::fromJson(json).object(), QString::number(had + 1));
            return QTest::qWaitFor([&] { return desk.ai.answers.size() > had; }) && desk.ai.answers.last().ok;
        };
        ASKED(desk, "let a car drive to my other screen");
        const Observation first = twoWindows(desk.desktop);
        const QRect other = first.monitors.last().geometry;
        // In the measure of the picture of this monitor.
        const QPointF far = QPointF(other.center() - first.region.topLeft()) * 1000 / first.region.width();
        QVERIFY(draw(QStringLiteral(R"({"strokes":[{"name":"car","points":"100,300 200,300"}],"moves":[{"path":"150,300 %1,%2","seconds":0.3,"front":"right"}]})").arg(far.x()).arg(far.y()).toUtf8()));
        QVERIFY(!desk.ai.sent.last().contains("What moved"));
        emit desk.ai.turnFinished("Off it goes.");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QTest::qWait(400);

        second = true;
        desk.assistant.ask("give it a driver");
        QTRY_VERIFY2(desk.ai.sent.last().contains("some of it came to this picture") && desk.ai.sent.last().contains("car has its middle at "), qPrintable(desk.ai.sent.last()));
        const QPointF there = other.topLeft() + QPointF(200.5 * other.width() / 500, 100.5 * other.height() / 250);
        QVERIFY(draw(R"({"add":true,"strokes":[{"name":"car","points":"200,100 250,100"},{"name":"driver","points":"200,100 205,100"}]})"));
        QCOMPARE(marks().size(), 2);
        QVERIFY2((shown(0) - there).manhattanLength() < 4 && (shown(1) - there).manhattanLength() < 4, qPrintable(QDebug::toString(shown(0)) + QDebug::toString(shown(1)) + QDebug::toString(there)));
        // It was there, so it isn't another one when it drives off.
        const int driver = marks().at(1).toMap().value("id").toInt();
        QVERIFY(draw(R"({"moves":[{"path":"400,200","seconds":0.3}]})"));
        QCOMPARE(marks().at(1).toMap().value("id").toInt(), driver);
        QVERIFY((shown(0) - shown(1)).manhattanLength() < 4 && (shown(1) - there).manhattanLength() < 60);
        QTest::qWait(400);
        QVERIFY((shown(0) - shown(1)).manhattanLength() < 4 && (shown(1) - there).manhattanLength() > 200);
    }

    void onlyRoomyModelsHaveTheTool() {
        for (const bool roomy : {false, true}) {
            QVERIFY(QJsonDocument(Tools::definitions(Units::Pixels, roomy)).toJson().contains("\"omargo\"") == roomy);
            const QString told = Tools::instructions({}, {}, {}, Units::Pixels, true, roomy);
            QVERIFY(told.contains("`omargo`") == roomy);
            // When to say nothing aloud each of them has to know, a small one in a few words.
            QVERIFY(told.contains("[done]") && !told.contains('%'));
            QVERIFY(roomy || told.section("what is different now.", 1).size() < 200);
        }
    }

    void nothingChangesAtALockedScreen() {
        PlanDesk desk;
        QSignalSpy opened(&desk.assistant, &Assistant::settingsRequested);
        for (const bool byTheAi : {false, true}) {
            desk.desktop.answers.remove("j/locked");
            desk.assistant.ask("write a long letter");
            QTRY_COMPARE(desk.ai.sent.size(), byTheAi ? 2 : 1);
            desk.desktop.answer("j/locked", R"({"locked":true})");
            if (byTheAi)
                desk.ai.call("omargo", {{"setting", "settings_window"}});
            else
                desk.assistant.ask("voice mode off");
            QTRY_COMPARE(desk.assistant.state(), QString("problem"));
            QCOMPARE(desk.assistant.problem().value("message").toString(), QString("The screen is locked."));
        }
        QVERIFY(desk.settings.speaks());
        QCOMPARE(opened.size(), 0);
    }

    // It is a no as well, and the AI goes on from what they say.
    void aNoIsANoAlsoWhenItHasToBeLogged() {
        PlanDesk desk;
        desk.debugLog.set(true);
        desk.settings.setConfirm("always");
        ASKED(desk, "ask me less");
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.ask("No, that's not right. Log that.");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QCOMPARE(desk.settings.confirm(), QString("always"));
        QVERIFY(desk.assistant.confirmation().isEmpty());
        QVERIFY(desk.ai.steered.value(0).contains("that's not right"));
        QCOMPARE(desk.debugLog.marked(), 1);
    }

    void whatWasOnlyOverheardIsNotInAMark() {
        PlanDesk desk;
        desk.listens();
        desk.debugLog.set(true);
        ASKED(desk, "that was no good, tell whoever made you");
        desk.says("Grandma is in hospital again.");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        desk.ai.call("omargo", {{"setting", "mark"}});
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.debugLog.marked(), 1);
        QVERIFY(desk.logged().contains("whoever made you") && !desk.logged().contains("hospital"));
    }

    void aSettingIsToldAfterWhatNeedsNoAi() {
        PlanDesk desk;
        desk.assistant.ask("scroll down");
        QCOMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.ask("use Terra");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.assistant.answer(), QString("Scrolling down\n\nGPT-6 Terra from now on"));
        ASKED(desk, "make it blue");
        desk.assistant.ask("use Sol");
        desk.assistant.stop();
        QCOMPARE(desk.assistant.answer(), QString("Stopped.\n\nGPT-6.2 Sol from now on"));
        // The next one has nothing to do with it.
        desk.assistant.ask("scroll down");
        QTRY_COMPARE(desk.assistant.answer(), QString("Scrolling down"));
    }

    // However the task ends, what they changed in the meantime is told.
    void aSettingIsToldHoweverItEnds() {
        PlanDesk desk;
        ASKED(desk, "make it blue");
        desk.assistant.ask("use Terra");
        desk.assistant.ask("fast mode on");
        emit desk.ai.failed(Engine::Problem::Failed, "It fell over.");
        QCOMPARE(desk.assistant.problem().value("message").toString(), QString("It fell over.\n\nGPT-6 Terra from now on\n\nGPT-6 Terra has no fast mode."));
        // With more to it the AI begins from the start.
        desk.assistant.ask("scroll down");
        QCOMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.ask("use Sol");
        desk.assistant.ask("and tell me what is there");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.turnFinished("Birds.");
        QCOMPARE(desk.assistant.answer(), QString("Birds.\n\nGPT-6.2 Sol from now on"));
        desk.terminal();
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.ask("use Terra");
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(false);
        QCOMPARE(desk.assistant.answer(), QString("OK, I left it.\n\nGPT-6 Terra from now on"));
    }

    // Whoever saw nothing happen says it again.
    void aSettingIsToldOnce() {
        PlanDesk desk;
        ASKED(desk, "make it blue");
        for (const char *said : {"use Terra", "voice mode off", "use Terra"})
            desk.assistant.ask(said);
        emit desk.ai.turnFinished("It is blue.");
        QCOMPARE(desk.assistant.answer(), QString("It is blue.\n\nI no longer talk back\n\nGPT-6 Terra from now on"));
    }

    // An explanation takes as long to read, whatever was changed meanwhile.
    void aSettingDoesntTakeTheAnswerAway() {
        PlanDesk desk;
        ASKED(desk, "what does this error mean?");
        desk.assistant.ask("use Terra");
        emit desk.ai.turnFinished("The disk is full.");
        QTest::qWait(6500);
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.answer(), QString("The disk is full.\n\nGPT-6 Terra from now on"));
    }

    void noVoiceMeansThisMomentToo_data() {
        QTest::addColumn<QString>("how");
        for (const char *how : {"said", "typed", "in Settings"})
            QTest::newRow(how) << how;
    }
    // And what they didn't hear to the end is there to read.
    void noVoiceMeansThisMomentToo() {
        QFETCH(QString, how);
        PlanDesk desk;
        desk.speaks("20");
        desk.settings.setVoice("here");
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page about birds.");
        QVERIFY(desk.speaker.speaking() && !desk.assistant.shown());
        if (how == "said")
            desk.says("Voice mode off.");
        else if (how == "typed")
            desk.assistant.ask("voice mode off");
        else
            desk.settings.setSpeaks(false);
        QTRY_VERIFY(!desk.settings.speaks());
        QVERIFY(!desk.speaker.speaking());
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.answer(), QString("A page about birds.") + (how == "in Settings" ? "" : "\n\nI no longer talk back"));
        QTRY_VERIFY_WITH_TIMEOUT(!desk.assistant.shown(), 8000);
    }

    // The question it reads out stays open, for this is no answer to it.
    void noVoiceWhileItAsksSomething() {
        PlanDesk desk;
        desk.speaks("20");
        desk.settings.setVoice("here");
        desk.settings.setConfirm("always");
        desk.listens();
        desk.says("Omargo, ask me less.");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.speaker.speaking());
        desk.says("Voice mode off.");
        QTRY_VERIFY(!desk.settings.speaks());
        QVERIFY(!desk.speaker.speaking());
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("I no longer talk back"));
        QCOMPARE(desk.settings.confirm(), QString("always"));
        // A yes that was on its way before that is none.
        QTest::qWait(3700);
        desk.says("Yes.");
        QTRY_COMPARE(desk.settings.confirm(), QString("risky"));
    }

    // Only that it changed something is no reason to begin talking.
    void asksAndAnswersAloudAlsoAfterASetting() {
        PlanDesk desk;
        desk.speaks("20");
        desk.settings.setVoice("here");
        desk.settings.setConfirm("always");
        desk.listens();
        const auto changes = [&](const char *said, const char *model) {
            const qsizetype sent = desk.ai.sent.size(), answers = desk.ai.answers.size();
            desk.says(said);
            QTRY_COMPARE(desk.ai.sent.size(), sent + 1);
            desk.ai.call("omargo", {{"setting", "model"}, {"value", model}});
            QTRY_COMPARE(desk.ai.answers.size(), answers + 1);
        };
        changes("Omargo, take a quicker model. And how warm is it?", "Terra");
        emit desk.ai.turnFinished("Terra from now on. It is 21 degrees.");
        QCOMPARE(desk.speaker.words(), QString("Terra from now on. It is 21 degrees."));
        QVERIFY(desk.speaker.speaking());
        changes("Omargo, take a better model.", "Sol");
        emit desk.ai.turnFinished("Sol from now on. Do you want fast mode with it?");
        QCOMPARE(desk.speaker.words(), QString("Sol from now on. Do you want fast mode with it?"));
        QVERIFY(desk.speaker.speaking());
        changes("Omargo, take a quicker model and ask me less.", "Terra");
        desk.ai.call("omargo", {{"setting", "asks_first"}, {"value", "risky_steps"}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.speaker.words(), QString("Ask you less often?"));
        QVERIFY(desk.speaker.speaking());
    }

    // Who says something about what they are reading isn't done with it.
    void aRemarkLeavesTheAnswerThere() {
        Desk desk;
        desk.listens();
        desk.says("what is this?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("A page about birds.");
        QVERIFY(desk.assistant.shown());
        desk.says("Oh, that is good to know.");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.textDelta("[done] Glad");
        emit desk.ai.turnFinished("[done] Glad to hear it.");
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.answer(), QString("A page about birds."));
        QCOMPARE(desk.assistant.request(), QString("what is this?"));
        // What it does is something else than what they were reading about.
        desk.says("open the first tab");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        desk.ai.act(R"([{"do":"wait","amount":10}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("[done] It is open.");
        QCOMPARE(desk.assistant.state(), QString("hearing"));
    }

    // "Log that call in the sheet" begins the same way.
    void waitsForMoreOfWhatHasToBeLogged() {
        PlanDesk desk;
        desk.debugLog.set(true);
        desk.listens();
        desk.hears("Log that");
        desk.microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(desk.voice.findChildren<QProcess *>().isEmpty());
        desk.microphone.play(FakeMicrophone::hiss(0.6));
        QTest::qWait(300);
        QCOMPARE(desk.debugLog.marked(), 0);
        desk.microphone.play(FakeMicrophone::hiss(1.2));
        QTRY_COMPARE(desk.debugLog.marked(), 1);
    }

    // With the shortcut held down the task waits, and goes on after it.
    void aSettingWithTheShortcutHeldDown() {
        PlanDesk desk;
        desk.listens();
        ASKED(desk, "write a long letter");
        desk.ai.act(R"([{"do":"wait","amount":50},{"do":"wait","amount":50}])");
        desk.hears("Voice mode off.");
        desk.talk();
        desk.assistant.finishListening();
        QTRY_VERIFY(!desk.settings.speaks());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok);
        QVERIFY(desk.assistant.listening() && !desk.assistant.wantsKeyboard());
        QVERIFY(desk.ai.steered.isEmpty());
        emit desk.ai.turnFinished("The letter is there.");
        QCOMPARE(desk.assistant.answer(), QString("The letter is there.\n\nI no longer talk back"));
    }

    void saysWhyItCantListen() {
        Desk desk;
        desk.settings.setTalking("always");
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

    // — Omargo's own window with the steps of a task —

private:
    // It came to the front, because the user opened it or clicked there.
    static void openSidebar(Desk &desk) {
        desk.desktop.obeys = true;
        desk.desktop.addWindow(R"({"address":"0x9","stableId":"s","pid":19,"mapped":true,"hidden":false,"at":[1500,600],"size":[380,660],
            "workspace":{"name":"1"},"monitor":0,"class":"omargo","title":"Omargo task","fullscreen":0,"focusHistoryID":9,"visible":true})");
        desk.desktop.bringForward("0x9");
    }
    static QString inFront(Desk &desk) { return desk.hyprland.front(); }

private slots:
    void aTaskNeverWorksInTheWindowWithItsSteps() {
        Desk desk;
        openSidebar(desk);
        QCOMPARE(inFront(desk), QString("0x9"));
        // It is asked with that in front, and is about the app that was there before.
        ASKED(desk, "write to anna");
        QCOMPARE(inFront(desk), QString("0x2"));
        QVERIFY(!desk.ai.sent[0].contains("Omargo task") || desk.ai.sent[0].indexOf("Page") < desk.ai.sent[0].indexOf("Omargo task"));
        // What changes in it says nothing about the app.
        QCOMPARE(desk.eyes.requests.last().steps, QRect(1500, 600, 380, 660));

        // The user opens it again halfway. What is typed goes where it was going.
        desk.eyes.elements = {Desk::field("Message")};
        desk.eyes.holder = Desk::field("Message");
        desk.ai.act(R"([{"do":"wait","amount":200},{"do":"type","text":"hello anna"}])");
        QTRY_COMPARE(desk.assistant.stepCount(), 1);
        desk.desktop.bringForward("0x9");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(inFront(desk), QString("0x2"));
        QVERIFY2(desk.log.join(' ').contains("typed hello anna"), qPrintable(desk.log.join(' ')));

        // And in front when the task looks again.
        desk.desktop.bringForward("0x9");
        desk.ai.call("look", {});
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(inFront(desk), QString("0x2"));
    }

    // Hyprland puts no window in front while the panel has the keyboard for itself.
    void whatIsTypedIsAboutTheAppBehindTheSteps_data() {
        QTest::addColumn<QString>("way");
        QTest::newRow("the strip") << "bar";
        QTest::newRow("the small panel") << "compact";
    }
    void whatIsTypedIsAboutTheAppBehindTheSteps() {
        QFETCH(QString, way);
        BarDesk desk(way);
        QObject::connect(&desk.assistant, &Assistant::wantsKeyboardChanged, [&desk] { desk.desktop.obeys = !desk.assistant.wantsKeyboard(); });
        openSidebar(desk);
        desk.assistant.show();
        QVERIFY(desk.assistant.wantsKeyboard());
        ASKED(desk, "write to anna");
        QCOMPARE(inFront(desk), QString("0x2"));
        QVERIFY2(!desk.ai.sent[0].contains("Omargo task") || desk.ai.sent[0].indexOf("Page") < desk.ai.sent[0].indexOf("Omargo task"), qPrintable(desk.ai.sent[0]));
        emit desk.ai.turnFinished("Written.");

        // What they were looking at is still what they mean.
        desk.assistant.hide();
        desk.desktop.bringForward("0x9");
        desk.assistant.show();
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QVERIFY2(desk.assistant.problem().value("message").toString().contains("own buttons"), qPrintable(desk.assistant.problem().value("message").toString()));
        const QList<QByteArray> asked = desk.desktop.received();
        QVERIFY(std::none_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("window.close"); }));
        QCOMPARE(desk.ai.sent.size(), 1);
        // And not any more after they went elsewhere.
        desk.assistant.hide();
        desk.desktop.bringForward("0x2");
        desk.assistant.show();
        desk.assistant.ask("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        const QList<QByteArray> then = desk.desktop.received();
        QVERIFY(std::any_of(then.begin(), then.end(), [](const QByteArray &line) { return line.contains("window.close") && line.contains("0x2"); }));
    }

    void withNothingElseThereTheWindowWithTheStepsStays() {
        Desk desk;
        desk.desktop.answer("j/clients", R"([{"address":"0x9","stableId":"s","pid":19,"mapped":true,"hidden":false,"at":[1500,600],"size":[380,660],
            "workspace":{"name":"1"},"monitor":0,"class":"omargo","title":"Omargo task","fullscreen":0,"focusHistoryID":0,"visible":true}])");
        desk.desktop.obeys = true;
        ASKED(desk, "write to anna");
        QCOMPARE(inFront(desk), QString("0x9"));
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.ai.answers[0].ok);
        QVERIFY(!desk.log.join(' ').contains("typed"));
    }

    // Whoever looks at that window means that one, and not what they were writing.
    void thisWindowIsTheOneWithTheSteps() {
        for (const char *request : {"close this window", "full screen", "move this window to workspace 3"}) {
            Desk desk;
            openSidebar(desk);
            desk.assistant.ask(request);
            QTRY_COMPARE(desk.assistant.state(), QString("problem"));
            QVERIFY2(desk.assistant.problem().value("message").toString().contains("own buttons"), qPrintable(desk.assistant.problem().value("message").toString()));
            const QList<QByteArray> asked = desk.desktop.received();
            QVERIFY(std::none_of(asked.begin(), asked.end(), [](const QByteArray &line) { return line.contains("window.close") || line.contains("window.move") || line.contains("window.fullscreen"); }));
        }
        // Anything else is for the app behind it.
        Desk desk;
        openSidebar(desk);
        desk.assistant.ask("copy");
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(inFront(desk), QString("0x2"));
    }

    // The Enter for it is heard as the user's own, a moment before or after.
    void theEnterForGoingOnIsNoTakingOver_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("before");
        QTest::newRow("continue") << "" << false;
        QTest::newRow("continue, heard first") << "" << true;
        QTest::newRow("instruction") << "and the date" << false;
        QTest::newRow("instruction, heard first") << "and the date" << true;
    }
    void theEnterForGoingOnIsNoTakingOver() {
        QFETCH(QString, said);
        QFETCH(bool, before);
        Desk desk;
        ASKED(desk, "write to anna");
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.stepCount(), 1);
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        // Long enough ago to have nothing to do with it.
        QTest::qWait(200);
        if (before) {
            desk.user("key");
            QTest::qWait(30);
        }
        if (said.isEmpty())
            desk.assistant.resume();
        else
            desk.assistant.ask(said);
        QVERIFY(desk.assistant.state() != "paused");
        if (!before)
            desk.user("key");
        QTest::qWait(250);
        QVERIFY(desk.assistant.busy() && desk.assistant.state() != "paused");
        // After that a key is what it always was.
        desk.ai.act(R"([{"do":"wait","amount":3000}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.user("key");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
    }

    // The press on that button is heard as taking over first.
    void pausingWithTheButton() {
        Desk desk;
        ASKED(desk, "write to anna");
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.stepCount(), 1);
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(!desk.assistant.toldToWait());
        QSignalSpy said(&desk.assistant, &Assistant::stateChanged);
        desk.assistant.pause();
        QVERIFY(desk.assistant.toldToWait());
        QCOMPARE(said.size(), 1);
        desk.assistant.pause();
        QCOMPARE(said.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("paused"));
    }

    // Before pressing "Continue" there, they may have been in any terminal.
    void aLineBehindTheWindowWithTheStepsIsntKnownEither() {
        Desk desk;
        desk.terminal();
        ASKED(desk, "list it");
        desk.ai.act(R"([{"do":"type","text":"ls -l"},{"do":"wait","amount":3000}])");
        QTRY_VERIFY(desk.log.contains("typed ls -l"));
        desk.user("mouse");
        QTRY_COMPARE(desk.assistant.state(), QString("paused"));
        openSidebar(desk);
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(inFront(desk), QString("0x2"));
        desk.ai.act(R"([{"do":"key","keys":"Return"}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.confirmation().value("detail").toString().contains("Look there first"));
    }

    // — The strip under the desktop's bar —

private:
    // With the panel that belongs to it: it says where it is once it is there.
    struct BarDesk : Desk {
        QList<bool> moves; // Each time that it came or went, and the windows with it.
        bool draws = true;
        // There never was a small panel where the strip came a moment later.
        bool flashed = false;
        inline static const QRect box{0, 500, 2000, 56};

        explicit BarDesk(const QString &way = "bar", int answerWithin = 45) : Desk(answerWithin) {
            settings.setPresentation(way);
            QObject::connect(&assistant, &Assistant::dockedChanged, [this] {
                moves << assistant.docked();
                assistant.setPanelBox(assistant.docked() && draws ? box : QRect());
            });
            QObject::connect(&assistant, &Assistant::shownChanged, [this] { flashed |= assistant.shown() && !assistant.docked(); });
        }
        // The browser fills the monitor, or is maximized, or is what it was; and so
        // may something on the other one.
        void fill(const QByteArray &how, bool other = false) {
            const auto window = [](const QByteArray &address, int pid, const QByteArray &place, int monitor, const QByteArray &workspace, const QByteArray &app, int full, int order) {
                return "{\"address\":\"" + address + "\",\"stableId\":\"s" + address + "\",\"pid\":" + QByteArray::number(pid) + ",\"mapped\":true,\"hidden\":false," + place
                    + ",\"workspace\":{\"name\":\"" + workspace + "\"},\"monitor\":" + QByteArray::number(monitor) + ",\"class\":\"" + app + "\",\"title\":\"Page\",\"fullscreen\":"
                    + QByteArray::number(full) + ",\"focusHistoryID\":" + QByteArray::number(order) + ",\"visible\":true}";
            };
            const QByteArray place = how == "full" ? "\"at\":[0,500],\"size\":[2000,1000]" : how == "wide" ? "\"at\":[5,560],\"size\":[1990,935]" : "\"at\":[1000,510],\"size\":[900,900]";
            QByteArray windows = "[" + window("0x2", 12, place, 0, "1", "browser", how == "full" ? 2 : how == "wide" ? 1 : 0, 0);
            if (how.isEmpty())
                windows += "," + window("0x1", 11, "\"at\":[10,510],\"size\":[900,900]", 0, "1", "editor", 0, 1);
            if (other)
                windows += "," + window("0x9", 19, "\"at\":[2000,0],\"size\":[500,1000]", 1, "5", "player", 2, 2);
            desktop.answer("j/clients", windows + "]");
            desktop.tell("fullscreen>>" + QByteArray(how.isEmpty() ? "0" : "1"));
        }
        void unplug() {
            desktop.answer("j/monitors", R"([{"id":1,"name":"B","width":2000,"height":1000,"x":2000,"y":0,"scale":2,"transform":3,"focused":true,
                "activeWorkspace":{"name":"5"},"specialWorkspace":{"name":""}}])");
            desktop.tell("monitorremovedv2>>0,A,");
        }
        void goTo(const QByteArray &monitor) {
            const auto one = [&](const QByteArray &name, const QByteArray &rest) { return "{\"name\":\"" + name + "\",\"focused\":" + (name == monitor ? "true" : "false") + rest; };
            desktop.answer("j/monitors", "[" + one("A", R"(,"id":0,"width":2000,"height":1000,"x":0,"y":500,"scale":1,"transform":0,"activeWorkspace":{"name":"1"},"specialWorkspace":{"name":""}})")
                               + "," + one("B", R"(,"id":1,"width":2000,"height":1000,"x":2000,"y":0,"scale":2,"transform":3,"activeWorkspace":{"name":"5"},"specialWorkspace":{"name":""}}])"));
            desktop.tell("focusedmonv2>>" + monitor + ",1");
        }
        bool everSaid(const QString &words) const {
            const QStringList all = ai.sent + ai.steered + ai.apart + ai.remembered + QStringList{ai.instructions};
            return std::any_of(all.begin(), all.end(), [&words](const QString &one) { return one.contains(words, Qt::CaseInsensitive); })
                || std::any_of(ai.answers.begin(), ai.answers.end(), [&words](const FakeEngine::Answer &one) { return one.text.contains(words, Qt::CaseInsensitive); });
        }
    };
    static Element named(int id, const QString &name, const QString &role = "button") {
        Element element = Desk::button(name, role);
        element.id = id;
        element.box = QRect(1100, 560 + id * 50, 80, 40);
        return element;
    }
    static QString kinds(Assistant &assistant) {
        QStringList all;
        Progress *progress = assistant.progress();
        for (int i = 0; i < progress->count(); ++i)
            all << progress->data(progress->index(i), Progress::Kind).toString();
        return all.join(' ');
    }

private slots:
    // Listening all day, with the icon in the bar.
    void theStripComesOnceForAWholeDay() {
        BarDesk desk;
        desk.listens();
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QVERIFY(desk.assistant.docked() && desk.assistant.shown() && !desk.assistant.unseen());
        QCOMPARE(desk.assistant.screen(), QString("A"));
        for (const char *command : {"go to workspace 3", "volume up", "scroll down", "volume down", "next song", "go to workspace 1", "scroll up", "next workspace", "brighter", "dimmer"}) {
            const qsizetype before = desk.desktop.received().size();
            desk.says(command);
            QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
            QVERIFY(!desk.assistant.busy() && desk.desktop.received().size() > before);
        }
        for (int i = 1; i <= 2; ++i) {
            desk.says("open the second tab here");
            QTRY_COMPARE(desk.ai.sent.size(), i);
            QVERIFY(desk.assistant.docked() && desk.assistant.shown());
            desk.ai.act(R"([{"do":"click","element":1}])");
            QTRY_COMPARE(desk.ai.answers.size(), i);
            emit desk.ai.turnFinished("It is open, and it is about birds.");
            QVERIFY(desk.assistant.docked() && desk.assistant.shown());
        }
        QCOMPARE(desk.moves, QList<bool>{true});
        desk.says("Stop listening.");
        desk.assistant.hide();
        QCOMPARE(desk.moves, (QList<bool>{true, false}));
        QVERIFY(!desk.assistant.shown() && !desk.flashed);
    }

    // The window with the steps is in the picture for the AI, also when that is only about
    // whether something was meant for Omargo. So it doesn't say which app is private.
    void theStepsDoNotNameAPrivateApp() {
        Desk desk;
        desk.settings.setPrivateApps({"editor"});
        openSidebar(desk);
        desk.desktop.bringForward("0x1");
        desk.listens();
        desk.says("close this window");
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QVERIFY(desk.assistant.problem().value("message").toString().contains("editor", Qt::CaseInsensitive));
        desk.desktop.bringForward("0x2");
        const qsizetype looks = desk.eyes.requests.size();
        desk.says("what a day it was");
        QTRY_VERIFY(desk.eyes.requests.size() > looks);
        QVERIFY(!desk.eyes.requests.last().steps.isEmpty());
        QStringList lines;
        const auto *steps = desk.assistant.property("progress").value<QAbstractItemModel *>();
        for (int row = 0; row < steps->rowCount(); ++row)
            for (const int role : steps->roleNames().keys())
                lines << steps->index(row, 0).data(role).toString();
        QVERIFY2(!lines.isEmpty() && !lines.join(' ').contains("editor", Qt::CaseInsensitive), qPrintable(lines.join('|')));
        QVERIFY2(desk.assistant.state() != "problem", qPrintable(desk.assistant.state()));
    }

    // What hangs under the strip isn't as wide as the monitor, and beside it is the user's
    // own window: a click there gives that the keyboard, and it is no part of what is covered.
    void besideWhatHangsIsTheirOwnWindow_data() {
        QTest::addColumn<bool>("writes");
        QTest::newRow("under an answer") << false;
        QTest::newRow("halfway a long request") << true;
    }
    void besideWhatHangsIsTheirOwnWindow() {
        QFETCH(bool, writes);
        BarDesk desk;
        desk.assistant.show();
        desk.assistant.setProperty("draft", writes);
        const QRect line = BarDesk::box, hanging(600, line.bottom() + 1, 880, 400);
        desk.assistant.setPanelBox(line, hanging);
        const auto click = [&](const QPoint &at) {
            desk.desktop.x = at.x();
            desk.desktop.y = at.y();
            desk.user("mouse");
            QTest::qWait(100);
        };
        click(line.center());
        click(hanging.center());
        QVERIFY(desk.assistant.wantsKeyboard());
        click(QPoint(hanging.left() - 100, hanging.center().y()));
        QVERIFY(!desk.assistant.wantsKeyboard());

        // With nothing written the strip went along.
        if (!writes)
            return;
        desk.assistant.setProperty("draft", false);
        ASKED(desk, "What is this page about?");
        QTRY_VERIFY(!desk.eyes.requests.isEmpty());
        QCOMPARE(desk.eyes.requests.last().cover, (QList<QRect>{line, hanging}));
    }

    void putAwayItStaysAway() {
        BarDesk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.listens();
        desk.assistant.putAway();
        QVERIFY(desk.assistant.listening() && !desk.assistant.docked() && !desk.assistant.shown() && !desk.assistant.unseen());
        // Without the icon nothing tells that the microphone is open.
        desk.assistant.setIndicated(false);
        QVERIFY(!desk.assistant.shown() && desk.assistant.unseen());
        desk.assistant.setIndicated(true);
        QVERIFY(!desk.assistant.unseen());
        for (int i = 1; i <= 2; ++i) {
            desk.says("answer that mail for me");
            QTRY_COMPARE(desk.ai.sent.size(), i);
            QCOMPARE(desk.assistant.state(), QString("thinking"));
            QVERIFY(!desk.assistant.shown());
            desk.ai.act(R"([{"do":"click","element":1}])");
            QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
            QVERIFY(desk.assistant.shown() && !desk.assistant.docked());
            desk.assistant.confirm(false);
            QTRY_COMPARE(desk.ai.answers.size(), i);
            emit desk.ai.turnFinished("I left it as it was, as you said.");
            QVERIFY(desk.assistant.shown() && !desk.assistant.docked());
        }
        QCOMPARE(desk.moves, (QList<bool>{true, false}));
        // Until they ask for it.
        desk.assistant.show();
        QVERIFY(desk.assistant.docked());
        desk.assistant.putAway();
        QVERIFY(!desk.assistant.docked() && desk.assistant.listening());
        desk.assistant.listen(false);
        desk.assistant.listen(true);
        QVERIFY(desk.assistant.docked());
    }

    // The strip has no field while the AI thinks, so what is typed then is for the
    // window of the user. Whoever only waits gets the keyboard back with the answer.
    void whileTheAiThinksTheKeyboardIsTheirs_data() {
        QTest::addColumn<QString>("does");
        QTest::addColumn<bool>("comesBack");
        QTest::newRow("waits") << "" << true;
        QTest::newRow("lets go of Enter") << "enter" << true;
        QTest::newRow("types") << "key" << false;
        QTest::newRow("clicks") << "mouse" << false;
        QTest::newRow("a new window") << "window" << false;
        QTest::newRow("another workspace") << "workspace" << false;
    }
    void whileTheAiThinksTheKeyboardIsTheirs() {
        QFETCH(QString, does);
        QFETCH(bool, comesBack);
        BarDesk desk;
        desk.assistant.show();
        QVERIFY(desk.assistant.wantsKeyboard());
        ASKED(desk, "What is this page about?");
        QVERIFY(desk.assistant.docked() && !desk.assistant.wantsKeyboard());
        QCOMPARE(desk.takeover.watching(), Takeover::Everything);
        if (does == "enter") {
            desk.user("key");
        } else if (does == "window") {
            desk.desktop.tell("openwindow>>9,1,foot,~");
        } else if (does == "workspace") {
            desk.goTo("B");
        } else if (!does.isEmpty()) {
            QTest::qWait(200);
            desk.desktop.x = 100;
            desk.desktop.y = 900;
            desk.user(does.toUtf8());
        }
        QTest::qWait(50);
        QCOMPARE(desk.takeover.watching(), comesBack ? Takeover::Everything : Takeover::ClicksAndEscape);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        emit desk.ai.turnFinished("It is about birds.");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown() && desk.assistant.answer() == "It is about birds.");
        QCOMPARE(desk.assistant.wantsKeyboard(), comesBack);
        QCOMPARE(desk.takeover.watching(), comesBack ? Takeover::Clicks : Takeover::Nothing);
    }
    // Only overheard, so it can be talk in the room, or a video. Who just opened the strip to
    // type had the first letters in the window behind it.
    void talkInTheRoomLeavesTheStripAlone() {
        BarDesk desk;
        desk.listens();
        desk.assistant.show();
        QVERIFY(desk.assistant.docked() && desk.assistant.wantsKeyboard());
        desk.says("did you feed the cat yet?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QVERIFY(desk.assistant.wantsKeyboard());
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.state(), QString("ready"));
        QVERIFY(desk.assistant.wantsKeyboard());
    }

    // The first press of the shortcut, or click on the icon, opens the field, and what was
    // being written when something else asked keeps the keyboard.
    void whoeverAddsToItHasTheKeyboard() {
        BarDesk desk;
        desk.assistant.show();
        ASKED(desk, "What is this page about?");
        desk.assistant.toggle();
        QVERIFY(desk.assistant.wantsKeyboard() && desk.assistant.busy());
        desk.assistant.ask("and who made it");
        QTRY_COMPARE(desk.ai.steered.size(), 1);
        QVERIFY(!desk.assistant.wantsKeyboard());
        desk.user("escape");
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.hide();

        desk.assistant.show();
        desk.assistant.setProperty("draft", true);
        desk.assistant.ask("What is this one about?");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QVERIFY(desk.assistant.wantsKeyboard());
    }

    void putAwayDuringATaskItGoesAfterIt() {
        BarDesk desk;
        desk.assistant.show();
        ASKED(desk, "do something long");
        desk.ai.act(R"([{"do":"wait","amount":300}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.putAway();
        QVERIFY(desk.assistant.busy() && desk.assistant.docked() && !desk.assistant.wantsKeyboard());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.assistant.docked());
        emit desk.ai.turnFinished("It is done, and this is to read.");
        QVERIFY(desk.assistant.shown() && !desk.assistant.docked());
        QCOMPARE(desk.moves, (QList<bool>{true, false}));
    }

    // Omargo listens for nobody to see, or not at all: nothing of the strip, and
    // Hyprland isn't asked anything for it either.
    void theSmallPanelIsAsItWas() {
        BarDesk desk("compact");
        desk.listens();
        desk.assistant.setIndicated(false);
        QVERIFY(desk.assistant.shown() && !desk.assistant.docked());
        // Hands asks for its devices whenever they are there, which is about something else.
        const auto asked = [&desk] { return desk.desktop.received().count("j/monitors") + desk.desktop.received().count("j/clients"); };
        const qsizetype before = asked();
        desk.fill("full", true);
        QTest::qWait(100);
        QCOMPARE(asked(), before);
        QVERIFY(desk.assistant.shown() && !desk.assistant.unseen());
        desk.assistant.putAway();
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        QVERIFY(desk.assistant.shown() && desk.moves.isEmpty());
    }

    void withoutEitherItOnlyComesForTheUser() {
        BarDesk desk("off");
        desk.eyes.elements = {Desk::button("Send")};
        desk.listens();
        QVERIFY(!desk.assistant.shown() && !desk.assistant.unseen());
        desk.assistant.setIndicated(false);
        QVERIFY(!desk.assistant.shown() && desk.assistant.unseen());
        desk.says("answer that mail for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(!desk.assistant.shown());
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.shown() && !desk.assistant.unseen());
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.assistant.shown());
        desk.assistant.pause();
        QVERIFY(desk.assistant.shown());
        desk.assistant.resume();
        QVERIFY(!desk.assistant.shown());
        emit desk.ai.turnFinished("It is sent, and this is to read.");
        QVERIFY(desk.assistant.shown());
        desk.assistant.hide();
        desk.assistant.listen(false);
        QVERIFY(!desk.assistant.shown() && !desk.assistant.unseen());

        // What comes from the command line opens nothing, and takes no keyboard.
        desk.assistant.ask("volume up");
        QTRY_VERIFY(!desk.assistant.busy());
        QVERIFY(!desk.assistant.shown() && !desk.assistant.wantsKeyboard());
        desk.assistant.hide();
        desk.assistant.show();
        QVERIFY(desk.assistant.shown() && desk.assistant.wantsKeyboard());
        QVERIFY(desk.moves.isEmpty());
    }

    void aWindowThatFillsTheMonitorLeavesNoRoom() {
        BarDesk desk;
        desk.listens();
        // Only maximized it leaves the desktop's bar where it is.
        desk.fill("wide");
        QTest::qWait(100);
        QCOMPARE(desk.moves, QList<bool>{true});
        desk.fill("full");
        QTRY_VERIFY(!desk.assistant.docked());
        // The other monitor still has the desktop's bar, with the icon in it.
        QVERIFY(!desk.assistant.shown() && !desk.assistant.unseen());
        desk.fill("full", true);
        QTRY_VERIFY(desk.assistant.unseen());
        // Neither does it come for a task, that keeps the small panel to its end.
        desk.eyes.elements = {Desk::button("Send")};
        desk.says("answer that mail for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.fill("");
        QTest::qWait(100);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.shown() && !desk.assistant.docked());
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        emit desk.ai.turnFinished("I left it as it was, as you said.");
        QVERIFY(desk.assistant.docked() && !desk.assistant.unseen());
        QCOMPARE(desk.moves, (QList<bool>{true, false, true}));
    }

    // Then what is lined up is about a screen of before that.
    void whatWasSeenBeforeTheStripWentCountsNoMore() {
        BarDesk desk;
        desk.listens();
        desk.says("save this for me now");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":400},{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        QTest::qWait(100);
        // The windows are where they were, as far as Hyprland knows yet.
        const QByteArray windows = [&] { QMutexLocker locker(&desk.desktop.lock); return desk.desktop.answers.value("j/clients"); }();
        desk.fill("full");
        QTRY_VERIFY(!desk.assistant.docked());
        QVERIFY(desk.assistant.busy());
        desk.desktop.answer("j/clients", windows);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok);
        QVERIFY2(desk.ai.answers[0].text.contains("changed since the picture was taken"), qPrintable(desk.ai.answers[0].text));
        QVERIFY(desk.eyes.requests.last().settle);
        // With a new picture it is a click like any other.
        desk.ai.act(R"([{"do":"click","element":1}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QVERIFY(desk.pressed() && desk.ai.answers[1].ok);
    }

    void aYesIsNoClickOnAPlaceFromBefore() {
        BarDesk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.assistant.show();
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.docked());
        const QByteArray windows = [&] { QMutexLocker locker(&desk.desktop.lock); return desk.desktop.answers.value("j/clients"); }();
        desk.fill("full");
        QTRY_VERIFY(!desk.assistant.docked());
        QVERIFY(desk.assistant.shown());
        desk.desktop.answer("j/clients", windows);
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed() && !desk.ai.answers[0].ok && desk.eyes.requests.last().settle);
    }

    // A picture that is being taken as the strip goes is taken again, without
    // another word to the AI.
    void aPictureOfHalfwayIsTakenAgain() {
        BarDesk desk;
        desk.assistant.show();
        ASKED(desk, "do something");
        desk.eyes.takes = 300;
        const int looks = desk.eyes.looks;
        desk.ai.act(R"([{"do":"wait","amount":10}])");
        QTRY_COMPARE(desk.eyes.looks, looks + 1);
        desk.fill("full");
        QTRY_COMPARE(desk.eyes.looks, looks + 2);
        QVERIFY(desk.ai.answers.isEmpty());
        QVERIFY(desk.eyes.requests.last().settle && desk.eyes.requests.last().cover.isEmpty());
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QTest::qWait(350);
        QCOMPARE(desk.eyes.looks, looks + 2);
        QCOMPARE(desk.ai.sent.size(), 1);
    }

    void itsMonitorGoesAwayDuringATask() {
        BarDesk desk;
        desk.assistant.show();
        ASKED(desk, "do something long");
        desk.ai.act(R"([{"do":"wait","amount":300}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.unplug();
        QTRY_VERIFY(!desk.assistant.docked());
        QVERIFY(desk.assistant.busy() && desk.assistant.shown());
        QCOMPARE(desk.assistant.screen(), QString("B"));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.assistant.docked());
        emit desk.ai.turnFinished("It is done, and this is to read.");
        QVERIFY(desk.assistant.docked() && desk.assistant.shown());
        QCOMPARE(desk.assistant.screen(), QString("B"));
    }

    // It is where the user is then, and not on one that isn't there.
    void itsMonitorGoesAwayDuringALook() {
        BarDesk desk;
        desk.settings.setView("screen");
        desk.assistant.show();
        desk.eyes.takes = 200;
        desk.assistant.ask("What is this page about?");
        QTRY_COMPARE(desk.eyes.looks, 1);
        QCOMPARE(desk.eyes.requests[0].monitor, QString("A"));
        desk.unplug();
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.eyes.looks, 2);
        QCOMPARE(desk.eyes.requests[1].monitor, QString("B"));
    }

    void aRequestFromTheCommandLine() {
        BarDesk desk;
        desk.draws = false;
        // Omargo does this itself, so no window moves for it.
        desk.assistant.ask("volume up");
        QVERIFY(desk.assistant.shown());
        QTRY_VERIFY(!desk.assistant.busy());
        desk.assistant.hide();
        QVERIFY(desk.moves.isEmpty() && desk.eyes.looks == 0);

        desk.flashed = false;
        desk.assistant.ask("What is this page about?");
        QVERIFY(desk.assistant.docked() && desk.assistant.shown() && !desk.flashed);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        // Nothing is looked at before the strip is there, and then where the windows
        // end up.
        QTest::qWait(150);
        QCOMPARE(desk.eyes.looks, 0);
        desk.assistant.setPanelBox({});
        QTest::qWait(50);
        QCOMPARE(desk.eyes.looks, 0);
        desk.assistant.setPanelBox(BarDesk::box);
        QTRY_COMPARE_WITH_TIMEOUT(desk.eyes.looks, 1, 100);
        QVERIFY(desk.eyes.requests[0].settle);
        QCOMPARE(desk.eyes.requests[0].cover, QList<QRect>{BarDesk::box});
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        emit desk.ai.turnFinished("It is about birds.");
        QVERIFY(desk.assistant.docked());

        // What comes after it waits for nothing.
        QTest::qWait(750);
        desk.assistant.ask("And who wrote it?");
        QCOMPARE(desk.eyes.looks, 2);
        QVERIFY(!desk.eyes.requests[1].settle);
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.assistant.stop();
        QVERIFY(desk.assistant.docked());
        desk.assistant.hide();
        QVERIFY(!desk.assistant.docked() && !desk.assistant.shown());
        QCOMPARE(desk.moves, (QList<bool>{true, false}));
    }

    // Told to wait before there was a look, it asks once and does nothing yet.
    void waitsWhileTheStripComes() {
        BarDesk desk;
        desk.draws = false;
        desk.assistant.ask("What is this page about?");
        desk.assistant.pause();
        desk.assistant.setPanelBox(BarDesk::box);
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("paused"));
        desk.ai.act(R"([{"do":"click","element":1}])");
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QTest::qWait(100);
        QVERIFY(!desk.pressed() && desk.ai.sent.size() == 1 && desk.ai.answers.size() == 1);
    }

    // What was waited for comes up while the user is somewhere else, and that is no
    // reason for the windows to move.
    void anAnswerByItselfBringsNoStrip() {
        BarDesk desk;
        desk.eyes.shows = [] { return exporting("Exporting"); };
        lookOut(desk, anExport());
        QCOMPARE(desk.moves, (QList<bool>{true, false}));
        desk.eyes.shows = [] { return exporting("Export complete"); };
        QTRY_VERIFY(desk.assistant.answer().contains("The export is done."));
        QVERIFY(desk.assistant.shown() && !desk.assistant.docked());
        // The strip that is there stays, and it is told in that.
        desk.assistant.show();
        QVERIFY(desk.assistant.docked() && desk.assistant.answer().contains("The export is done."));
    }

    // One that never says it is there holds nothing up for long.
    void theStripDoesntSayWhereItIs() {
        BarDesk desk;
        desk.draws = false;
        QElapsedTimer timer;
        timer.start();
        desk.assistant.ask("What is this page about?");
        QTRY_COMPARE_WITH_TIMEOUT(desk.eyes.looks, 1, 2000);
        QVERIFY2(timer.elapsed() >= 480, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(desk.eyes.requests[0].settle);
        // Stopped in that time there is no look at all.
        desk.assistant.stop();
        desk.assistant.hide();
        desk.assistant.ask("What is this page about?");
        desk.assistant.stop();
        QTest::qWait(600);
        QCOMPARE(desk.eyes.looks, 1);
    }

    void aPictureTakenAheadIsNotTheOneOfNow() {
        BarDesk desk;
        desk.draws = false;
        desk.assistant.show();
        desk.assistant.prepare();
        QCOMPARE(desk.eyes.looks, 1);
        desk.assistant.ask("What is this page about?");
        QCOMPARE(desk.eyes.looks, 1);
        desk.assistant.setPanelBox(BarDesk::box);
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.eyes.looks, 2);
        QVERIFY(desk.eyes.requests[1].settle);
    }

    // Where all of it is shown is no reason for one more request, picture or word.
    void theAiNoticesNothingOfIt() {
        QList<QStringList> all;
        QList<int> looks;
        for (const char *way : {"compact", "bar"}) {
            BarDesk desk(way);
            desk.eyes.elements = {named(1, "Subject", "text field"), named(2, "Next")};
            desk.eyes.elements[0].editable = desk.eyes.elements[0].focused = true;
            desk.eyes.holder = desk.eyes.elements[0];
            desk.assistant.ask("write that mail for me");
            QTRY_COMPARE(desk.ai.sent.size(), 1);
            desk.ai.act(R"([{"do":"type","element":1,"text":"Hello"},{"do":"click","element":2}])");
            QTRY_COMPARE(desk.ai.answers.size(), 1);
            desk.ai.act(R"([{"do":"wait","amount":20}])", "2");
            QTRY_COMPARE(desk.ai.answers.size(), 2);
            emit desk.ai.turnFinished("It is written.");
            desk.assistant.ask("And the second one as well?");
            QTRY_COMPARE(desk.ai.sent.size(), 2);
            emit desk.ai.turnFinished("That was all of them.");
            QStringList told = desk.ai.sent + desk.ai.steered + QStringList{desk.ai.instructions, QString::number(desk.ai.setUps)};
            for (const FakeEngine::Answer &one : std::as_const(desk.ai.answers))
                told << one.text;
            all << told;
            looks << desk.eyes.looks;
            QCOMPARE(desk.moves.size(), way == QByteArray("bar") ? 1 : 0);
        }
        QCOMPARE(all[1], all[0]);
        QCOMPARE(looks[1], looks[0]);
    }

    // Whoever listens all day goes from one monitor to the other, and the windows stay
    // where they are. Only opening the panel says where it should be.
    void theStripStaysOnItsMonitor() {
        BarDesk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Send")};
        desk.goTo("B");
        desk.says("volume up");
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        desk.says("answer that mail for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"key","keys":"Down"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("[done] It is answered.");
        QTRY_COMPARE(desk.assistant.state(), QString("hearing"));
        QCOMPARE(desk.assistant.screen(), QString("A"));

        desk.draws = false;
        desk.assistant.show();
        QCOMPARE(desk.assistant.screen(), QString("B"));
        QCOMPARE(desk.moves, QList<bool>{true});
        const int looks = desk.eyes.looks;
        desk.assistant.ask("What is this page about?");
        // Where it was before is no news.
        desk.assistant.setPanelBox(BarDesk::box);
        QTest::qWait(100);
        QCOMPARE(desk.eyes.looks, looks);
        desk.assistant.setPanelBox({2000, 0, 500, 56});
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QCOMPARE(desk.eyes.looks, looks + 1);
        QVERIFY(desk.eyes.requests.last().settle);
    }

    // A question on the monitor that they don't look at took the keyboard from the window
    // they were typing in, and a yes to anything at all pressed Send there.
    void whatTheUserHasToSeeComesWhereTheyAre() {
        BarDesk desk;
        desk.listens();
        Element send = Desk::button("Send");
        desk.eyes.elements = {send};
        desk.goTo("B");
        desk.says("answer that mail for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.screen(), QString("A"));
        // Every surface that is drawn and thrown away again moves windows, or flickers.
        QStringList drawn;
        const auto draws = [&] {
            if (desk.assistant.shown())
                drawn << desk.assistant.screen() + (desk.assistant.docked() ? " strip" : " panel");
        };
        connect(&desk.assistant, &Assistant::shownChanged, this, draws);
        connect(&desk.assistant, &Assistant::dockedChanged, this, draws);
        connect(&desk.assistant, &Assistant::screenChanged, this, draws);
        desk.ai.call("cookies", {{"choice", "accept"}, {"always", true}});
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(drawn, QStringList("B panel"));
        QCOMPARE(desk.assistant.screen(), QString("B"));
        QVERIFY(desk.assistant.shown() && !desk.assistant.docked() && desk.assistant.wantsKeyboard());
        // Nothing moves on their monitor before the task is over.
        desk.assistant.confirm(false);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.assistant.docked());
        emit desk.ai.turnFinished("I left it as it was, as you said.");
        QVERIFY(desk.assistant.docked());
        QCOMPARE(desk.assistant.screen(), QString("B"));
        QCOMPARE(desk.moves, QList<bool>({true, false, true}));
    }

    // What a yes is about would move when the strip goes from that monitor.
    void aQuestionStaysWithWhatItIsAbout() {
        BarDesk desk;
        desk.listens();
        desk.eyes.elements = {Desk::button("Send")};
        desk.goTo("B");
        desk.says("answer the mail that is on the other screen");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.screen(), QString("A"));
        desk.assistant.confirm(true);
        QTRY_VERIFY(desk.pressed());
    }

    void anAnswerToReadComesWhereTheUserIs_data() {
        QTest::addColumn<bool>("filled");
        QTest::newRow("strip") << false;
        QTest::newRow("a film there") << true;
    }
    void anAnswerToReadComesWhereTheUserIs() {
        QFETCH(bool, filled);
        BarDesk desk;
        desk.listens();
        desk.goTo("B");
        desk.fill("", filled);
        desk.says("which birds are these?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.screen(), QString("A"));
        emit desk.ai.turnFinished("These are the ones:\n\n- a robin\n- a wren\n- a blackbird");
        QCOMPARE(desk.assistant.state(), QString("done"));
        QVERIFY(desk.assistant.shown());
        QCOMPARE(desk.assistant.screen(), QString("B"));
        QCOMPARE(desk.assistant.docked(), !filled);
    }

    // What Omargo does itself, and more said about what it did, moves nothing.
    void undoAndMoreWithTheStrip() {
        BarDesk desk;
        desk.assistant.show();
        ASKED(desk, "write hello in there");
        desk.ai.act(R"([{"do":"type","text":"hello"}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("It is written, as you can see.");
        desk.assistant.ask("undo");
        QTRY_VERIFY(!desk.assistant.busy());
        QCOMPARE(desk.ai.sent.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("done"));
        desk.assistant.ask("and now in capitals");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        desk.assistant.stop();
        desk.assistant.ask("or rather in Dutch");
        QTRY_COMPARE(desk.ai.sent.size(), 3);
        QCOMPARE(desk.moves, QList<bool>{true});
    }

    // Turned on while the small panel shows a task, listening brings the strip after it.
    void listeningDuringATask() {
        BarDesk desk;
        desk.listens();
        desk.assistant.putAway();
        desk.assistant.listen(false);
        desk.assistant.ask("do something long");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(!desk.assistant.docked());
        desk.assistant.listen(true);
        QVERIFY(desk.assistant.listening() && !desk.assistant.docked());
        emit desk.ai.turnFinished("It is done, and this is to read.");
        QVERIFY(desk.assistant.docked() && desk.assistant.shown());
        QCOMPARE(desk.moves, (QList<bool>{true, false, true}));
    }

    void anotherSettingWaitsForTheTask() {
        BarDesk desk;
        desk.assistant.show();
        QVERIFY(desk.assistant.docked());
        ASKED(desk, "do something");
        desk.settings.setPresentation("compact");
        QVERIFY(desk.assistant.docked());
        emit desk.ai.turnFinished("It is done, and this is to read.");
        QVERIFY(!desk.assistant.docked() && desk.assistant.shown());
        // Without a task it counts at once.
        desk.settings.setPresentation("bar");
        QVERIFY(desk.assistant.docked());
        desk.settings.setPresentation("off");
        QVERIFY(!desk.assistant.docked() && desk.assistant.shown());
    }

    void saidToPutTheBarAway() {
        BarDesk desk;
        desk.listens();
        desk.says("hide the bar");
        QTRY_VERIFY(!desk.assistant.docked());
        QVERIFY(desk.assistant.listening() && !desk.assistant.shown());
        desk.says("laat de balk zien");
        QTRY_VERIFY(desk.assistant.docked());
        QCOMPARE(desk.assistant.state(), QString("hearing"));
        desk.says("Verberg jezelf.");
        QTRY_VERIFY(!desk.assistant.docked());
        desk.says("turn the command bar off");
        QTRY_COMPARE(desk.settings.presentation(), QString("off"));
        QTRY_VERIFY(desk.assistant.shown());
        desk.says("gebruik het kleine paneel");
        QTRY_COMPARE(desk.settings.presentation(), QString("compact"));
        desk.says("turn the command bar on");
        QTRY_COMPARE(desk.settings.presentation(), QString("bar"));
        QTRY_VERIFY(desk.assistant.docked());
        QVERIFY(desk.ai.sent.isEmpty());
        // Nor does the AI hear of it afterwards.
        desk.says("What is this page about?");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        QVERIFY(!desk.everSaid("command bar") && !desk.everSaid("small panel") && !desk.everSaid("without you"));
    }

    void saidToPutTheBarAwayDuringATask() {
        BarDesk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.assistant.show();
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"wait","amount":200},{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.show();
        desk.assistant.ask("hide the bar");
        QCOMPARE(desk.assistant.step(), QString("The command bar goes when this is done"));
        QVERIFY(desk.assistant.docked());
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.ask("laat de balk zien");
        QCOMPARE(desk.assistant.confirmation().value("note").toString(), QString("The command bar is there"));
        desk.assistant.ask("gebruik het kleine paneel");
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(desk.assistant.docked());
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].ok && desk.ai.steered.isEmpty());
        emit desk.ai.turnFinished("It is sent.");
        QVERIFY(!desk.assistant.docked());
        QVERIFY(!desk.everSaid("the bar") && !desk.everSaid("command bar") && !desk.everSaid("balk") && !desk.everSaid("paneel"));
    }

    // Without a command bar "hide the bar" is about something else, as it was.
    void withoutABarItIsForTheAi() {
        BarDesk desk("compact");
        ASKED(desk, "hide the bar");
    }

    // — What comes next, and what was done —

    void saysWhatComesNext() {
        Desk desk;
        desk.debugLog.set(true);
        desk.eyes.elements = {named(1, "Subject", "text field"), named(2, "Next"), named(3, "Archive")};
        desk.eyes.elements[0].editable = desk.eyes.elements[0].focused = true;
        desk.eyes.holder = desk.eyes.elements[0];
        QList<QStringList> told;
        connect(&desk.assistant, &Assistant::upcomingActionsChanged, &desk.assistant, [&] { told << desk.assistant.upcomingActions(); });
        ASKED(desk, "write that mail");
        QVERIFY(told.isEmpty());
        desk.ai.act(R"([{"do":"wait","amount":150},{"do":"type","element":1,"text":"a secret"},{"do":"click","element":2},{"do":"click","element":3}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(told, (QList<QStringList>{{"Fill in “Subject”", "Click “Next”"}, {"Click “Next”", "Click “Archive”"}, {"Click “Archive”"}, {}}));

        // Corrected, nothing of it is certain any more.
        told.clear();
        desk.ai.act(R"([{"do":"key","keys":"Ctrl+L"},{"do":"wait","amount":3000},{"do":"click","element":2}])", "2");
        QTRY_COMPARE(desk.assistant.upcomingActions(), QStringList{"Click “Next”"});
        // Nobody has to know that it gives the page a moment.
        QCOMPARE(desk.assistant.step(), QString("Press Ctrl+L"));
        desk.assistant.ask("no, not that one");
        QVERIFY(desk.assistant.upcomingActions().isEmpty());
        QTRY_COMPARE(desk.ai.answers.size(), 2);

        for (const char *how : {"pause", "stop"}) {
            desk.ai.act(R"([{"do":"wait","amount":3000},{"do":"click","element":2}])", how);
            QTRY_COMPARE(desk.assistant.upcomingActions(), QStringList{"Click “Next”"});
            QMetaObject::invokeMethod(&desk.assistant, how);
            QVERIFY(desk.assistant.upcomingActions().isEmpty());
            if (desk.assistant.state() == "paused") {
                desk.assistant.resume();
                QTRY_COMPARE(desk.ai.answers.size(), 3);
            }
        }
        // Each step is in the log for itself, as it was: what the AI wants, and that it
        // is done.
        QCOMPARE(desk.logged().count("Click “Archive”"), 2);
    }
    // The AI says once what the parts of the whole task are, and with each call which of
    // them it is at.
    void saysThePartsOfTheTask() {
        Desk desk;
        desk.debugLog.set(true);
        const auto act = [&](const QString &id, const QJsonObject &more) {
            QJsonObject arguments = more;
            arguments["steps"] = QJsonArray{QJsonObject{{"do", "wait"}, {"amount", 10}}, QJsonObject{{"do", "key"}, {"keys", "Ctrl+L"}}};
            desk.ai.call("act", arguments, id);
        };
        const QStringList plan{"Open the mail", "Write to Alex", "Ask before sending"};
        ASKED(desk, "mail the report to Alex");
        QVERIFY(desk.assistant.plan().isEmpty());
        act("1", {{"plan", QJsonArray::fromStringList(plan)}, {"note", "Opening your mail"}});
        QCOMPARE(desk.assistant.plan(), plan);
        QCOMPARE(desk.assistant.planPart(), 0);
        // What it is good for, and not which keys: also when there is more than one step.
        QTRY_COMPARE(desk.assistant.stepCount(), 2);
        QCOMPARE(desk.assistant.step(), QString("Opening your mail"));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QCOMPARE(desk.assistant.plan(), plan);
        // Left out it stays as it was, and a part that isn't there doesn't exist.
        act("2", {{"part", 2}});
        QCOMPARE(desk.assistant.planPart(), 1);
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        act("3", {});
        QCOMPARE(desk.assistant.planPart(), 1);
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        act("4", {{"part", 9}});
        QCOMPARE(desk.assistant.planPart(), 2);
        QTRY_COMPARE(desk.ai.answers.size(), 4);
        // It turned out different.
        act("5", {{"plan", QJsonArray{"Find the report", "  ", "Write\nto Alex", QString(90, 'x')}}, {"part", 2}});
        QCOMPARE(desk.assistant.plan().size(), 3);
        QCOMPARE(desk.assistant.plan().value(1), QString("Write to Alex"));
        QVERIFY(desk.assistant.plan().value(2).size() <= 48);
        QCOMPARE(desk.assistant.planPart(), 1);
        QTRY_COMPARE(desk.ai.answers.size(), 5);
        // What went well stays done, also in the plan that it became.
        QCOMPARE(desk.assistant.planDone(), (QVariantList{false, true, false}));
        // One part is no plan, and says that the one there was is over.
        act("6", {{"plan", QJsonArray{"Everything"}}, {"part", 1}});
        QVERIFY(desk.assistant.plan().isEmpty());
        QTRY_COMPARE(desk.ai.answers.size(), 6);
        act("7", {{"plan", QJsonArray::fromStringList(plan)}, {"part", 2}});
        QTRY_COMPARE(desk.ai.answers.size(), 7);
        // Nothing was done for the first one.
        QCOMPARE(desk.assistant.planDone(), (QVariantList{false, true, false}));
        // Waiting changes nothing about what was done, nor makes it good.
        desk.ai.call("act", {{"steps", QJsonArray{QJsonObject{{"do", "wait"}, {"amount", 10}}}}, {"part", 2}}, "7b");
        QTRY_COMPARE(desk.ai.answers.size(), 8);
        QCOMPARE(desk.assistant.planDone(), (QVariantList{false, true, false}));
        // A try that failed isn't done.
        desk.ai.call("act", {{"steps", QJsonArray{QJsonObject{{"do", "focus"}, {"window", "w9"}}}}, {"part", 2}}, "8");
        QTRY_COMPARE(desk.ai.answers.size(), 9);
        QCOMPARE(desk.assistant.planDone(), (QVariantList{false, false, false}));
        desk.ai.call("act", {{"steps", QJsonArray{QJsonObject{{"do", "wait"}, {"amount", 10}}}}, {"part", 2}}, "9");
        QTRY_COMPARE(desk.ai.answers.size(), 10);
        QCOMPARE(desk.assistant.planDone(), (QVariantList{false, false, false}));
        // Said while it works: they see that it was heard, and not what.
        desk.listens();
        desk.says("And the numbers of June as well please.");
        QTRY_VERIFY(desk.assistant.property("heardMore").toBool());
        emit desk.ai.turnFinished("Shall I send it?");
        QVERIFY(desk.assistant.plan().isEmpty());
        QVERIFY(!desk.logged().contains("Write to Alex"));
        ASKED(desk, "never mind that, open the calendar");
        QVERIFY(desk.assistant.plan().isEmpty());
    }

    // What was going to be done is no longer that.
    void aCorrectionEndsThePlan() {
        Desk desk;
        ASKED(desk, "mail the report to Alex");
        const QJsonArray plan{"Open the mail", "Write to Alex", "Send it"};
        desk.ai.call("act", {{"steps", QJsonArray{QJsonObject{{"do", "wait"}, {"amount", 10}}}}, {"plan", plan}}, "1");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        desk.assistant.ask("And add the numbers of June");
        QCOMPARE(desk.assistant.plan().size(), 3);
        desk.assistant.ask("No, leave Alex, just open the calendar");
        QVERIFY(desk.assistant.plan().isEmpty());
    }

    // The AI may call a button something else than it is: then its name is no answer.
    void onlyWhatItReallySaysIsAnAnswer() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Delete")};
        desk.listens();
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1,"target":"Archive button"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(3700);
        desk.says("Press archive");
        desk.says("Archive it");
        QTest::qWait(100);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
        desk.says("Press delete");
        QTRY_VERIFY(desk.pressed());
    }

    // A yes minutes later counts as well, unless there was talk about something else.
    void aLateYesAfterOtherTalkNeedsItsName_data() {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("yes");
        QTest::addColumn<int>("stillLooking");
        QTest::addColumn<bool>("counts");
        QTest::newRow("quiet") << "" << "Ja." << 100 << true;
        QTest::newRow("talk") << "We eat at seven tonight." << "Ja." << 100 << false;
        QTest::newRow("talk, and its name") << "We eat at seven tonight." << "Omargo, ja." << 100 << true;
        QTest::newRow("talk, and its name behind it") << "We eat at seven tonight." << "Ja hoor, Omargo." << 100 << true;
        QTest::newRow("hm") << "Hmm." << "Ja." << 100 << true;
        QTest::newRow("just asked") << "We eat at seven tonight." << "Ja." << 45000 << true;
    }
    void aLateYesAfterOtherTalkNeedsItsName() {
        QFETCH(QString, before);
        QFETCH(QString, yes);
        QFETCH(int, stillLooking);
        QFETCH(bool, counts);
        Desk desk(45, false, 300000, 20000, stillLooking);
        desk.eyes.elements = {Desk::button("Delete")};
        desk.listens();
        desk.says("tidy this up for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTest::qWait(3700);
        if (!before.isEmpty())
            desk.says(before.toUtf8());
        desk.says(yes.toUtf8());
        QTest::qWait(150);
        QCOMPARE(desk.assistant.state() != "confirming", counts);
        if (counts)
            return;
        QVERIFY(desk.assistant.confirmation().value("note").toString().contains("Say it once more"));
        QVERIFY(!desk.pressed());
        // It asks that only once.
        desk.says(yes.toUtf8());
        QTRY_VERIFY(desk.pressed());
    }

    // The PC locks itself long before a question is over. It is still there afterwards.
    void aQuestionWaitsBehindTheLock() {
        Desk desk(2);
        desk.eyes.elements = {Desk::button("Delete")};
        ASKED(desk, "tidy this up for me");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.desktop.answer("j/locked", R"({"locked":true})");
        QTest::qWait(3300);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        desk.desktop.answer("j/locked", R"({"locked":false})");
        QTRY_VERIFY_WITH_TIMEOUT(desk.assistant.state() != "confirming", 4000);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(!desk.pressed());
    }

    // Whoever goes on somewhere else while it waits gets the keys there.
    void aClickElsewhereTakesTheKeyboardFromAQuestion() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Delete")};
        ASKED(desk, "tidy this up for me");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_VERIFY(desk.assistant.wantsKeyboard());
        desk.user("mouse");
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        desk.user("keys");
        QTest::qWait(100);
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_VERIFY(desk.pressed());
    }

    // A shortcut works on the window in front: the one that the question was about.
    void aYesIsForTheWindowThatWasAskedAbout_data() {
        QTest::addColumn<bool>("gone");
        QTest::newRow("still there") << false;
        QTest::newRow("gone") << true;
    }
    void aYesIsForTheWindowThatWasAskedAbout() {
        QFETCH(bool, gone);
        Desk desk;
        desk.settings.setConfirm("always");
        desk.desktop.answer("j/binds", someBinds);
        desk.desktop.obeys = true;
        ASKED(desk, "make this one float");
        const QString first = desk.hyprland.front(), other = first == "0x1" ? "0x2" : "0x1";
        desk.ai.act(R"([{"do":"shortcut","text":"Toggle window floating/tiling"}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.user("mouse");
        QTRY_VERIFY(!desk.assistant.wantsKeyboard());
        // What was clicked gets the keys a moment later.
        QTest::qWait(200);
        desk.desktop.bringForward(other.toLatin1());
        if (gone) {
            QMutexLocker locker(&desk.desktop.lock);
            desk.desktop.answers["j/clients"].replace("\"address\": \"" + first.toLatin1() + '"', "\"address\": \"0x77\"");
        }
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY2(desk.ai.answers[0].ok != gone, qPrintable(desk.ai.answers[0].text));
        QCOMPARE(desk.log.filter("key ").size(), gone ? 0 : 1);
        QCOMPARE(desk.hyprland.front(), gone ? other : first);
    }

    // One text can turn out to be more than one step.
    void saysWhatComesNextOfALongerCall() {
        Desk desk;
        desk.eyes.elements = {named(1, "Subject", "text field"), named(2, "Next")};
        desk.eyes.elements[0].editable = desk.eyes.elements[0].focused = true;
        desk.eyes.holder = desk.eyes.elements[0];
        QList<QStringList> told;
        connect(&desk.assistant, &Assistant::upcomingActionsChanged, &desk.assistant, [&] { told << desk.assistant.upcomingActions(); });
        ASKED(desk, "write that mail");
        desk.ai.act(R"([{"do":"type","text":"one\ntwo"},{"do":"click","element":2}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(told.value(0), (QStringList{"Type text", "Click “Next”"}));
        QCOMPARE(told.value(1), QStringList{"Click “Next”"});
        QCOMPARE(told.last(), QStringList());
    }
    void saysNothingOfWhatComesNext() {
        Desk desk;
        desk.settings.setShowsNext(false);
        QSignalSpy told(&desk.assistant, &Assistant::upcomingActionsChanged);
        ASKED(desk, "do two things");
        desk.ai.act(R"([{"do":"wait","amount":50},{"do":"click","element":1}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(told.isEmpty());
        // While a question is open nobody knows what will come of the rest.
        desk.settings.setShowsNext(true);
        desk.eyes.elements = {Desk::button("Send"), named(2, "Next")};
        desk.ai.act(R"([{"do":"wait","amount":10}])", "2");
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        desk.ai.act(R"([{"do":"click","element":1},{"do":"click","element":2}])", "3");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(told.size(), 2);
        QVERIFY(desk.assistant.upcomingActions().isEmpty());
    }

    void onlyWhatIsOnTheListIsSaid_data() {
        QTest::addColumn<QByteArray>("step");
        QTest::addColumn<QString>("says");
        const auto row = [](const char *name, const char *step, const char *says) { QTest::newRow(name) << QByteArray(step) << QString::fromUtf8(says); };
        row("a button", "{\"do\":\"click\",\"element\":1}", "Click “Send”");
        row("a menu item", "{\"do\":\"click\",\"element\":2}", "Click “Export”");
        row("a short link", "{\"do\":\"click\",\"element\":3}", "Click “Sign in”");
        row("a long link", "{\"do\":\"click\",\"element\":4}", "");
        row("a checkbox", "{\"do\":\"click\",\"element\":5}", "Click “Remember me”");
        row("a field", "{\"do\":\"type\",\"element\":6,\"text\":\"hunter2\"}", "Fill in “Subject”");
        row("a form", "{\"do\":\"fill\",\"text\":\"6=hunter2\"}", "Fill in “Subject”");
        row("a password", "{\"do\":\"type\",\"element\":7,\"text\":\"hunter2\"}", "");
        row("a row of a list", "{\"do\":\"click\",\"element\":8}", "");
        row("an address as a name", "{\"do\":\"click\",\"element\":9}", "");
        row("a file as a name", "{\"do\":\"click\",\"element\":10}", "");
        row("what is in it as a name", "{\"do\":\"click\",\"element\":11}", "");
        row("a place", "{\"do\":\"click\",\"x\":100,\"y\":100,\"target\":\"the mail of Ann\"}", "");
        row("text", "{\"do\":\"type\",\"text\":\"hunter2\"}", "Type text");
        row("a letter", "{\"do\":\"key\",\"keys\":\"h\"}", "");
        row("a combination", "{\"do\":\"key\",\"keys\":\"Ctrl+S\"}", "Press Ctrl+S");
        row("a special key", "{\"do\":\"key\",\"keys\":\"Enter\"}", "Press Enter");
        row("scrolling", "{\"do\":\"scroll\",\"direction\":\"down\"}", "Scroll");
        row("an app", "{\"do\":\"open\",\"text\":\"paint\"}", "Open Paint");
        row("a private app", "{\"do\":\"open\",\"text\":\"diary\"}", "");
        row("an unknown app", "{\"do\":\"open\",\"text\":\"hunter2\"}", "");
        row("an address", "{\"do\":\"open\",\"text\":\"https://example.com/hunter2\"}", "");
        row("a file", "{\"do\":\"open\",\"text\":\"~/hunter2.txt\"}", "");
        row("a window", "{\"do\":\"focus\",\"window\":\"w2\"}", "Switch window");
        row("a workspace", "{\"do\":\"focus\",\"window\":\"workspace 3\"}", "Go to workspace 3");
        row("closing", "{\"do\":\"close_window\",\"window\":\"w2\"}", "");
        row("waiting", "{\"do\":\"wait\",\"text\":\"hunter2\"}", "");
    }
    void onlyWhatIsOnTheListIsSaid() {
        QFETCH(QByteArray, step);
        QFETCH(QString, says);
        Desk desk;
        desk.install("Paint");
        desk.install("Diary");
        desk.settings.setPrivateApps({"diary"});
        desk.eyes.elements = {named(1, "Send"), named(2, "Export", "menu item"), named(3, "Sign in", "link"), named(4, "What the neighbours said about the fence", "link"),
                              named(5, "Remember me", "checkbox"), named(6, "Subject", "text field"), named(7, "Password", "password field"), named(8, "Ann: about tonight", "list item"),
                              named(9, "ann@example.com"), named(10, "taxes.pdf", "tab"), named(11, "Berlin", "button")};
        desk.eyes.elements[5].editable = desk.eyes.elements[6].editable = desk.eyes.elements[6].password = desk.eyes.elements[10].namedByValue = true;
        QString error;
        Observation seen = twoWindows(desk.desktop);
        seen.elements = desk.eyes.elements;
        const QJsonObject call = QJsonDocument::fromJson("{\"steps\":[{\"do\":\"wait\",\"amount\":10}," + step + "]}").object();
        const QList<Action> steps = Tools::actions(call, seen, &error);
        QCOMPARE(error, QString());
        const auto nameOf = [&desk](const QString &target) { return target == "diary" ? QString() : desk.apps.find(target).name; };
        const QStringList told = Tools::upcoming(steps, 0, seen, seen.window, desk.settings.privateApps(), nameOf);
        QCOMPARE(told.join(" | "), says);
        // Whatever it is, not in a window that is nobody's business.
        if (!says.startsWith("Open") && !says.startsWith("Go") && !says.startsWith("Switch"))
            QCOMPARE(Tools::upcoming(steps, 0, seen, seen.window, {"browser"}, nameOf), QStringList());
    }

    // The same words as in the history, also for who keeps none.
    void showsWhatWasDone() {
        Desk desk;
        desk.history.setEnabled(false);
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"wait","amount":10},{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(kinds(desk.assistant), QString("step confirmed step"));
        Progress *progress = desk.assistant.progress();
        QCOMPARE(progress->data(progress->index(2), Progress::Text).toString(), QString("Click “Send”"));
        QCOMPARE(progress->data(progress->index(2), Progress::App).toString(), QString("browser"));
        // Not the question, which says little once it is gone, but what it was about.
        QCOMPARE(progress->data(progress->index(1), Progress::Text).toString(), QString("Click “Send”"));
        // More of the same.
        desk.assistant.ask("and the next one");
        QCOMPARE(progress->count(), 3);
        desk.assistant.pause();
        desk.assistant.resume();
        desk.assistant.stop();
        QCOMPARE(kinds(desk.assistant), QString("step confirmed step stopped stopped"));
        // Something new begins empty, and closed there is nothing left of it.
        desk.assistant.ask("What is this page about?");
        QCOMPARE(progress->count(), 0);
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        emit desk.ai.failed(Engine::Problem::Failed, "It broke.");
        QCOMPARE(kinds(desk.assistant), QString("problem"));
        desk.assistant.hide();
        QCOMPARE(progress->count(), 0);
        QVERIFY(desk.history.recent().isEmpty());
    }
    void whatWasDoneNamesNoPrivateApp() {
        Desk desk;
        desk.settings.setPrivateApps({"browser"});
        desk.assistant.ask("full screen");
        QTRY_COMPARE(desk.assistant.state(), QString("problem"));
        QCOMPARE(kinds(desk.assistant), QString("refused problem"));
        Progress *progress = desk.assistant.progress();
        for (int i = 0; i < progress->count(); ++i)
            QCOMPARE(progress->data(progress->index(i), Progress::App).toString(), QString());
    }
    void whatWasDoneStaysWithMoreSaidAboutIt() {
        Desk desk;
        desk.eyes.elements = {Desk::button("Send")};
        desk.listens();
        desk.says("answer that mail for me");
        QTRY_COMPARE(desk.ai.sent.size(), 1);
        desk.ai.act(R"([{"do":"wait","amount":10}])");
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        emit desk.ai.turnFinished("That was the first of them.");
        QCOMPARE(desk.assistant.progress()->count(), 1);
        // Overheard: only what is for Omargo takes its place.
        desk.says("I told him so yesterday");
        QTRY_COMPARE(desk.ai.sent.size(), 2);
        QCOMPARE(desk.assistant.progress()->count(), 1);
        emit desk.ai.turnFinished("[not for me]");
        QCOMPARE(desk.assistant.progress()->count(), 1);
    }

    // — Told to wait by a button —

    void pausesNothingWhenNothingRuns() {
        Desk desk;
        desk.assistant.pause();
        QCOMPARE(desk.assistant.state(), QString("hidden"));
        desk.assistant.show();
        desk.assistant.pause();
        QCOMPARE(desk.assistant.state(), QString("ready"));
        QVERIFY(desk.assistant.wantsKeyboard() && desk.assistant.progress()->count() == 0);
        desk.assistant.resume();
        QCOMPARE(desk.assistant.state(), QString("ready"));
    }
    void aQuestionStaysWhenToldToWait() {
        Desk desk(3);
        desk.eyes.elements = {Desk::button("Send")};
        ASKED(desk, "answer that mail");
        desk.ai.act(R"([{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("confirming"));
        QTRY_COMPARE_WITH_TIMEOUT(desk.assistant.confirmation().value("seconds").toInt(), 1, 4000);
        desk.assistant.pause();
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QCOMPARE(desk.assistant.confirmation().value("seconds").toInt(), 3);
        desk.assistant.resume();
        QCOMPARE(desk.assistant.state(), QString("confirming"));
        QVERIFY(!desk.pressed());
        desk.assistant.confirm(true);
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.pressed() && desk.ai.answers[0].ok);
    }
    void waitsWithThePanelOpen() {
        Desk desk;
        ASKED(desk, "do something long");
        desk.ai.act(R"([{"do":"wait","amount":3000},{"do":"click","element":1}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.show();
        QVERIFY(desk.assistant.wantsKeyboard());
        desk.assistant.pause();
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QVERIFY(desk.assistant.toldToWait());
        // The panel closes, and it still waits.
        desk.assistant.hide();
        QCOMPARE(desk.assistant.state(), QString("paused"));
        desk.assistant.resume();
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QVERIFY(desk.ai.answers[0].text.contains("said to wait") && !desk.pressed());
        // And with something typed instead of the button.
        desk.ai.act(R"([{"do":"wait","amount":3000}])", "2");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.show();
        desk.assistant.pause();
        desk.assistant.ask("only the first one");
        QCOMPARE(desk.assistant.state(), QString("thinking"));
        QTRY_COMPARE(desk.ai.answers.size(), 2);
        QCOMPARE(desk.ai.steered.size(), 1);
        desk.ai.act(R"([{"do":"click","element":1}])", "3");
        QTRY_COMPARE(desk.ai.answers.size(), 3);
        QVERIFY(desk.pressed());
    }
    void toldToWaitTwice() {
        Desk desk;
        ASKED(desk, "do something long");
        desk.ai.act(R"([{"do":"wait","amount":3000}])");
        QTRY_COMPARE(desk.assistant.state(), QString("acting"));
        desk.assistant.pause();
        desk.assistant.pause();
        QCOMPARE(desk.assistant.state(), QString("paused"));
        QCOMPARE(kinds(desk.assistant), QString("stopped"));
        desk.assistant.resume();
        desk.assistant.resume();
        QTRY_COMPARE(desk.ai.answers.size(), 1);
        QTest::qWait(100);
        QCOMPARE(desk.ai.answers.size(), 1);
        QCOMPARE(desk.assistant.state(), QString("thinking"));
    }
};

QTEST_MAIN(AssistantTests)
#include "assistant_tests.moc"
