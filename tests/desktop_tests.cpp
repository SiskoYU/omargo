// The parts that touch the desktop, with a pretend compositor and a pretend
// mouse and keyboard.

#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include "capture.h"
#include "eyes.h"
#include "fakes.h"
#include "hands.h"
#include "hyprland.h"
#include "input.h"
#include "settings.h"
#include "shortcut.h"
#include "takeover.h"
#include "tools.h"

class DesktopTests : public QObject {
    Q_OBJECT

private slots:
    void monitorsAreInLayoutUnits() {
        FakeHyprland desktop;
        const Hyprland hyprland(desktop.directory.path());
        const QList<Monitor> monitors = hyprland.monitors();
        QCOMPARE(monitors.size(), 2);
        QCOMPARE(monitors[0].geometry, QRect(0, 500, 2000, 1000));
        // On its side and at scale 2.
        QCOMPARE(monitors[1].geometry, QRect(2000, 0, 500, 1000));
        QCOMPARE(Hyprland::layout(monitors), QRect(0, 0, 2500, 1500));
    }

    void windowsComeMostRecentFirst() {
        FakeHyprland desktop;
        const QList<Window> windows = Hyprland(desktop.directory.path()).windows();
        QCOMPARE(windows.size(), 3);
        QCOMPARE(windows[0].address, QString("0x2"));
        QVERIFY(windows[0].focused && windows[0].onScreen && windows[1].onScreen);
        // Hyprland calls it visible, but its scratchpad is closed.
        QVERIFY(!windows[2].onScreen);
    }

    void withoutACompositorThereIsNothing() {
        QTemporaryDir empty;
        const Hyprland hyprland(empty.path());
        QVERIFY(!hyprland.available());
        QVERIFY(hyprland.windows().isEmpty());
        QVERIFY(!hyprland.dispatch("hl.dsp.focus({})"));
    }

    void nothingEscapesALuaString() {
        QCOMPARE(Hyprland::quoted("address:0x1"), QString("\"address:0x1\""));
        const QString nasty = Hyprland::quoted("\" .. os.execute(\"x\") .. \"\\\n]]é");
        // Only the two quotes around it are left.
        QCOMPARE(nasty.count('"'), 2);
        QVERIFY(!nasty.contains('\n') && !nasty.contains('(') && !nasty.contains(']'));
        QVERIFY(nasty.contains("\\195\\169"));
    }

    void eventsArriveByName() {
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        QSignalSpy connected(&hyprland, &Hyprland::connected), events(&hyprland, &Hyprland::happened);
        hyprland.follow();
        QTRY_COMPARE(connected.count(), 1);
        QTRY_VERIFY(!desktop.listeners.isEmpty());
        desktop.tell("custom>>omargo:down");
        QTRY_COMPARE(events.count(), 1);
        QCOMPARE(events[0][0].toString(), QString("custom"));
        QCOMPARE(events[0][1].toString(), QString("omargo:down"));
    }

    void handsClickWhereTheyAreTold() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished), pressed(&hands, &Hands::pressed);
        Hands::Step step;
        step.action.type = Action::DoubleClick;
        step.position = {700, 300};
        step.hasPosition = true;
        step.layout = QRect(0, 0, 2500, 1500);
        step.speed = "fast";
        QVERIFY(hands.perform(step));
        QVERIFY(!hands.perform(step));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), Hands::Done);
        QCOMPARE(log, QStringList({"left down", "left up", "left down", "left up", "released"}));
        QCOMPARE(pressed.count(), 1);
        QCOMPARE(hands.lastPosition(), QPoint(700, 300));
        QVERIFY(hands.pointerKnown() && !hands.busy());
    }

    void theUsersMouseWins() {
        FakeHyprland desktop;
        QStringList log;
        desktop.userMovesAfter = 8;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Click;
        step.position = {1900, 1400};
        step.hasPosition = true;
        step.layout = QRect(0, 0, 2500, 1500);
        step.speed = "calm";
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), Hands::Taken);
        QVERIFY(!log.contains("left down"));
    }

    void aStopIsImmediate() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Type_;
        step.action.text = QString(5000, 'a');
        hands.perform(step);
        QTest::qWait(50);
        QElapsedTimer clock;
        clock.start();
        hands.halt();
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY2(clock.elapsed() < 100, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), Hands::Stopped);
        QCOMPARE(log, QStringList({"typing stopped", "released"}));
    }

    void onlyMediaKeysReachTheUsersShortcuts() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Key;
        step.action.keys = QStringList{"super", "Return"};
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 1);
        // Barred before the first key, under the names Hyprland gave them.
        QCOMPARE(desktop.evaluated().size(), 1);
        const QByteArray barred = desktop.evaluated()[0];
        QVERIFY(barred.contains("\"hl-virtual-keyboard-unknown\"") && barred.contains("\"hl-virtual-keyboard-unknown-1\""));
        QVERIFY(barred.contains("keybinds = false") && !barred.contains("true") && !barred.contains("\"keyboard\""));
        step.action.keys = QStringList{"XF86AudioMute"};
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(desktop.evaluated().size(), 3);
        QVERIFY(desktop.evaluated()[1].contains("keybinds = true"));
        QCOMPARE(desktop.evaluated()[2], barred);
    }

    void withoutAKnownKeyboardNothingIsTyped() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] {
            auto input = std::make_unique<FakeInput>(&desktop, &log);
            input->named = false;
            return input;
        }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Key;
        step.action.keys = QStringList{"super", "Return"};
        for (int time = 1; time <= 2; ++time) {
            QVERIFY(hands.perform(step));
            QTRY_COMPARE(finished.count(), time);
            QCOMPARE(finished.last()[0].value<Hands::Outcome>(), Hands::Failed);
        }
        QVERIFY(log.isEmpty());
    }

    void typingStopsWhenAnotherWindowGetsTheKeyboard_data() {
        QTest::addColumn<bool>("byTheUser");
        QTest::newRow("a window came up") << false;
        QTest::newRow("the user moved the mouse") << true;
    }
    void typingStopsWhenAnotherWindowGetsTheKeyboard() {
        QFETCH(bool, byTheUser);
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Type_;
        step.action.text = QString(3000, 'a');
        step.window = "0x2";
        hands.perform(step);
        QTest::qWait(60);
        QCOMPARE(finished.count(), 0);
        if (byTheUser)
            desktop.x = desktop.x + 80;
        if (!byTheUser)
            desktop.bringForward("0x1");
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 300);
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), byTheUser ? Hands::Taken : Hands::Failed);
        QCOMPARE(finished[0][1].toString().contains("another window"), !byTheUser);
        QCOMPARE(log, QStringList({"typing stopped", "released"}));
    }

    void nothingIsTypedIntoALockScreen() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Type_;
        step.action.text = QString(3000, 'a');
        hands.perform(step);
        QTest::qWait(60);
        desktop.answer("j/locked", "{\"locked\": true}");
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 300);
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), Hands::Failed);
        QCOMPARE(log, QStringList({"typing stopped", "released"}));
        step.action.type = Action::Key;
        step.action.keys = QStringList{"Return"};
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<Hands::Outcome>(), Hands::Failed);
        QVERIFY(!log.contains("key Return"));
    }

    void aPointerThatEndsUpElsewhereDoesntClick() {
        FakeHyprland desktop;
        QStringList log;
        desktop.shift = 400;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Click;
        step.position = {700, 300};
        step.hasPosition = true;
        step.layout = QRect(0, 0, 2500, 1500);
        step.speed = "fast";
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), Hands::Failed);
        // Without a monitor to be on there is no place at all.
        step.layout = {};
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<Hands::Outcome>(), Hands::Failed);
        QCOMPARE(log, QStringList({"released", "released"}));
    }

    void aBusyCompositorIsNotTheUser() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished);
        Hands::Step step;
        step.action.type = Action::Click;
        step.position = {700, 300};
        step.hasPosition = true;
        step.layout = QRect(0, 0, 2500, 1500);
        step.speed = "fast";
        desktop.silent = true;
        hands.perform(step);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<Hands::Outcome>(), Hands::Done);
        QVERIFY(!Hyprland(desktop.directory.path()).cursor());
    }

    void whatIsOverAFullscreenWindowIsSeen() {
        FakeHyprland desktop;
        desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[300,600],"size":[500,400],
            "workspace":{"name":"1"},"monitor":0,"class":"KeePassXC","title":"Vault","floating":true,"fullscreen":0,"focusHistoryID":3,
            "allowedOverFullscreen":true})");
        desktop.answers["j/clients"].replace("\"title\":\"Page\",\"fullscreen\":0", "\"title\":\"Page\",\"fullscreen\":2");
        const QList<Window> windows = Hyprland(desktop.directory.path()).windows();
        QVERIFY(windows[0].fullscreen && windows[0].onScreen);
        for (const Window &window : windows)
            if (window.address == "0x4")
                QVERIFY(window.onScreen);
            else if (window.address == "0x1")
                QVERIFY(!window.onScreen);
    }

    void aDragLetsGoWhenStopped() {
        FakeHyprland desktop;
        QStringList log;
        Hands hands([&] { return std::make_unique<FakeInput>(&desktop, &log); }, desktop.directory.path());
        QSignalSpy finished(&hands, &Hands::finished), pressed(&hands, &Hands::pressed);
        Hands::Step step;
        step.action.type = Action::Drag;
        step.position = {10, 10};
        step.hasPosition = true;
        step.end = {2000, 1000};
        step.layout = QRect(0, 0, 2500, 1500);
        step.speed = "calm";
        hands.perform(step);
        QTRY_COMPARE(pressed.count(), 1);
        hands.halt();
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(log.count("left down"), 1);
        QCOMPARE(log.count("left up"), 1);
    }

    void takeoverRegistersOnlyWhileWatching() {
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        hyprland.follow();
        QTRY_VERIFY(!desktop.listeners.isEmpty());
        // What an Omargo that crashed left behind goes first.
        const qsizetype before = desktop.evaluated().size();
        Takeover takeover(&hyprland);
        takeover.setOwn({"hl-virtual-keyboard-x"}, {"unknown-device-3"});
        QSignalSpy escape(&takeover, &Takeover::escape), mouse(&takeover, &Takeover::mouse);
        desktop.tell("custom>>omargo:escape");
        QTest::qWait(30);
        QCOMPARE(escape.count(), 0);
        takeover.watch(Takeover::Everything);
        QCOMPARE(desktop.evaluated().size(), before + 1);
        const QByteArray watching = desktop.evaluated().last();
        QVERIFY(watching.contains("list = { \"hl-virtual-keyboard-x\", \"unknown-device-3\" }"));
        desktop.tell("custom>>omargo:escape\ncustom>>omargo:mouse\ncustom>>other:mouse");
        QTRY_COMPARE(mouse.count(), 1);
        QCOMPARE(escape.count(), 1);
        // A reload of the configuration forgets what was registered.
        desktop.tell("configreloaded>>");
        QTRY_COMPARE(desktop.evaluated().size(), before + 2);
        takeover.watch(Takeover::Nothing);
        QVERIFY(!desktop.evaluated().last().contains("hl.bind"));
    }

    void shortcutsAreWrittenOneWay_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("written");
        QTest::newRow("order") << "alt+super+o" << "SUPER + ALT + O";
        QTest::newRow("spaces") << "Ctrl + Shift + space" << "CTRL + SHIFT + space";
        QTest::newRow("function key") << "f8" << "F8";
        QTest::newRow("a letter alone") << "o" << "";
        QTest::newRow("shift isn't enough") << "shift+o" << "";
        QTest::newRow("modifiers alone") << "super+alt" << "";
        QTest::newRow("nonsense") << "super+blorp" << "";
    }
    void shortcutsAreWrittenOneWay() {
        QFETCH(QString, typed);
        QFETCH(QString, written);
        QCOMPARE(Shortcut::normalized(typed), written);
    }

    void whatACrashLeftIsClearedAway() {
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Takeover takeover(&hyprland);
        hyprland.follow();
        QTRY_COMPARE(desktop.evaluated().size(), 1);
        QVERIFY(desktop.evaluated()[0].contains("omargo_watch = nil") && !desktop.evaluated()[0].contains("hl.bind"));
    }

    void aShortcutBoundByPlaceIsTakenToo() {
        FakeHyprland desktop;
        // The key that says 1 on a US keyboard, and "ampersand" on a French one.
        desktop.answers["j/binds"] = R"([{"modmask":64,"submap":"","key":"","keycode":10,"description":"Switch to workspace 1"}])";
        desktop.answers["j/devices"] = R"({"keyboards":[{"name":"keyboard","layout":"us","main":true}]})";
        QTemporaryDir directory;
        Settings settings(directory.path() + "/settings.json");
        Hyprland hyprland(desktop.directory.path());
        Shortcut shortcut(&hyprland, &settings);
        QVERIFY(!shortcut.set("super+1"));
        QVERIFY(shortcut.problem().contains("Switch to workspace 1"));
        QVERIFY(shortcut.set("super+2"));
        desktop.answer("j/devices", R"({"keyboards":[{"name":"keyboard","layout":"fr","main":true}]})");
        QVERIFY(shortcut.set("super+1"));
    }

    void aTakenShortcutIsRefused() {
        FakeHyprland desktop;
        desktop.answers["j/binds"] = R"([{"modmask":64,"submap":"","key":"space","description":"Launch apps"}])";
        QTemporaryDir directory;
        Settings settings(directory.path() + "/settings.json");
        Hyprland hyprland(desktop.directory.path());
        Shortcut shortcut(&hyprland, &settings);
        QVERIFY(!shortcut.set("super+space"));
        QVERIFY(shortcut.problem().contains("Launch apps"));
        QCOMPARE(settings.shortcut(), QString("SUPER + ALT + O"));
        QVERIFY(shortcut.set("super+alt+p"));
        QCOMPARE(settings.shortcut(), QString("SUPER + ALT + P"));
        QVERIFY(shortcut.problem().isEmpty());
        QVERIFY(desktop.evaluated().last().contains("omargo:up"));
        // Or letting go of Super first would leave the microphone on.
        QVERIFY(desktop.evaluated().last().contains("release = true, transparent = true"));
    }

    void aTaskDoesNotTakeTheShortcut() {
        FakeHyprland desktop;
        QTemporaryDir directory;
        Settings settings(directory.path() + "/settings.json");
        Hyprland hyprland(desktop.directory.path());
        Takeover takeover(&hyprland);
        Shortcut shortcut(&hyprland, &settings);
        QVERIFY(shortcut.set("F8"));
        hyprland.follow();
        takeover.watch(Takeover::Everything);
        const QByteArray watch = desktop.evaluated().last();
        QVERIFY(watch.contains("description = \"Omargo\""));
        // Hyprland lists the keys Omargo watches, F8 (code 74) among them.
        desktop.answer("j/binds", R"([{"modmask":0,"submap":"","key":"","keycode":74,"description":"Omargo"}])");
        const int before = int(desktop.evaluated().size());
        QTest::qWait(50);
        desktop.tell("configreloaded>>");
        QTRY_VERIFY(desktop.evaluated().size() >= before + 2);
        QVERIFY2(shortcut.problem().isEmpty(), qPrintable(shortcut.problem()));
    }

    void bytesThatAreNoTextHideNothing() {
        FakeHyprland desktop;
        desktop.answers["j/clients"].replace("\"title\":\"Song\"", "\"title\":\"caf\xe9\"");
        const Observation seen = twoWindows(desktop);
        QCOMPARE(seen.windows.size(), 3);
        QVERIFY(seen.windows.last().title.startsWith("caf"));
        // And without an answer nobody can tell which windows are private.
        const Hyprland hyprland(desktop.directory.path());
        bool known = false;
        hyprland.windows(hyprland.monitors(), &known);
        QVERIFY(known);
        desktop.answer("j/clients", "[]");
        QVERIFY(hyprland.windows(hyprland.monitors(), &known).isEmpty() && known);
        desktop.answer("j/clients", "");
        QVERIFY(hyprland.windows(hyprland.monitors(), &known).isEmpty() && !known);

        Hyprland asked(desktop.directory.path());
        Eyes eyes(&asked);
        QString error;
        bool answered = false;
        eyes.look({}, [&](const Observation &observation, const QString &why) {
            answered = !observation.isValid();
            error = why;
        });
        QTRY_VERIFY(answered);
        QVERIFY2(error.contains("which windows are open"), qPrintable(error));
    }

    void aMonitorOnItsSideComesOutRight() {
        // As the panel scans it out: mirrored first, then turned.
        QImage right(4, 2, QImage::Format_RGB32);
        right.fill(Qt::white);
        right.setPixelColor(0, 0, Qt::red);
        right.setPixelColor(3, 0, Qt::green);
        right.setPixelColor(0, 1, Qt::blue);
        for (uint32_t transform = 0; transform < 8; ++transform) {
            const QImage mirrored = transform >= 4 ? right.transformed(QTransform::fromScale(-1, 1)) : right;
            QTransform turn;
            turn.rotate(-90 * int(transform % 4));
            const QImage scanned = mirrored.transformed(turn);
            QVERIFY2(Capture::upright(scanned, transform).convertToFormat(QImage::Format_RGB32) == right, qPrintable(QString::number(transform)));
        }
    }

    void privateWindowsAreBlackInThePicture() {
        FakeHyprland desktop;
        const Observation seen = twoWindows(desktop);
        QImage picture(2000, 1000, QImage::Format_RGB32);
        picture.fill(Qt::white);
        Eyes::mask(&picture, seen.region, seen.windows, {"browser"});
        QCOMPARE(picture.pixelColor(1400, 400), QColor(Qt::black));
        QCOMPARE(picture.pixelColor(400, 400), QColor(Qt::white));
    }

    void keysAreCalledWhatIsWrittenOnThem() {
        FakeHyprland desktop;
        const Observation seen = twoWindows(desktop);
        for (const auto &[keys, shown] : {std::pair{"Return", "Press Enter"}, {"ctrl+a", "Press Ctrl+A"}, {"Ctrl+Shift+Tab", "Press Ctrl+Shift+Tab"},
                                          {"Page_Down", "Press Page Down"}, {"F5", "Press F5"}}) {
            Action action;
            action.type = Action::Key;
            action.keys = Input::parseCombination(keys);
            QCOMPARE(Tools::inWords(action, seen), QString(shown));
        }
    }

    void eachEnterIsAStepOfItsOwn() {
        FakeHyprland desktop;
        const Observation seen = twoWindows(desktop);
        const auto count = [&](const char *keys) {
            QString error;
            return Tools::actions(QJsonObject{{"steps", QJsonArray{QJsonObject{{"do", "key"}, {"keys", keys}, {"amount", 3}}}}}, seen, &error).size();
        };
        // The first may open what the second agrees to.
        QCOMPARE(count("Enter"), 3);
        QCOMPARE(count("space"), 3);
        QCOMPARE(count("Down"), 1);
        QCOMPARE(count("BackSpace"), 1);
    }

    void hiddenKeysAreNotTyped() {
        FakeHyprland desktop;
        const Observation seen = twoWindows(desktop);
        for (const char *text : {"su\bdo", "su\x7f" "do", "a\x1b[A", "a\x03"}) {
            QString error;
            QVERIFY(Tools::actions(QJsonObject{{"steps", QJsonArray{QJsonObject{{"do", "type"}, {"text", text}}}}}, seen, &error).isEmpty());
            QVERIFY2(error.contains("control characters"), qPrintable(error));
        }
    }

    void theModelIsToldWhatIsThere() {
        FakeHyprland desktop;
        const QString told = Tools::describe(twoWindows(desktop), {"editor"});
        QVERIFY2(told.contains("w1 browser \"Page\" — in front, has the keyboard"), qPrintable(told));
        QVERIFY(told.contains("w2 a private app"));
        QVERIFY(!told.contains("Notes"));
        QVERIFY(told.contains("w3 music \"Song\" — workspace special:other"));
        // The middle of the button, in the picture, which is half the size.
        QVERIFY2(told.contains("[1] button \"Save\" 569,59") || told.contains("[1] button \"Save\" 570,60"), qPrintable(told));
    }

    void aTabIsAStepOfItsOwn() {
        FakeHyprland desktop;
        const Observation seen = twoWindows(desktop);
        QString error;
        const QList<Action> steps = Tools::actions(QJsonDocument::fromJson(
            R"({"steps":[{"do":"type","element":1,"text":"ann\tsecret\r\n"}]})").object(), seen, &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(steps.size(), 4);
        // And the field that was meant gets the keyboard first.
        QCOMPARE(steps[0].type, Action::Click);
        QCOMPARE(steps[0].element, 1);
        QCOMPARE(steps[1].text, QString("ann"));
        QCOMPARE(steps[1].element, 0);
        QCOMPARE(steps[2].keys, QStringList("Tab"));
        QCOMPARE(steps[3].text, QString("secret\n"));
    }

    void stepsBecomeActions() {
        FakeHyprland desktop;
        const Observation seen = twoWindows(desktop);
        QString error;
        const QJsonObject call = QJsonDocument::fromJson(R"({"steps":[
            {"do":"click","x":550,"y":100,"target":"Search"},
            {"do":"type","text":"hello"},
            {"do":"key","keys":"Ctrl+Enter"},
            {"do":"click","element":1,"risk":"send"},
            {"do":"scroll","direction":"up","amount":3},
            {"do":"focus","window":"w2"}]})").object();
        const QList<Action> steps = Tools::actions(call, seen, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(steps.size(), 6);
        QCOMPARE(steps[0].position, QPointF(1101, 701));
        QCOMPARE(steps[2].keys, QStringList({"ctrl", "Return"}));
        QCOMPARE(steps[3].risk, QString("send"));
        QVERIFY(!steps[3].hasPosition);
        QCOMPARE(steps[4].amount, -3);
        QCOMPARE(steps[5].window, QString("0x1"));
        QCOMPARE(Tools::inWords(steps[3], seen), QString("Click “Save”"));
        QVERIFY(!Tools::report(steps[1]).contains("hello"));
    }

    void wrongStepsAreExplained_data() {
        QTest::addColumn<QByteArray>("step");
        QTest::addColumn<QString>("why");
        QTest::newRow("kind") << QByteArray(R"({"do":"explode"})") << "do";
        QTest::newRow("place") << QByteArray(R"({"do":"click"})") << "say where";
        QTest::newRow("outside") << QByteArray(R"({"do":"click","x":5000,"y":1})") << "outside";
        QTest::newRow("element") << QByteArray(R"({"do":"click","element":99})") << "no control 99";
        QTest::newRow("text") << QByteArray(R"({"do":"type"})") << "no text";
        QTest::newRow("keys") << QByteArray(R"({"do":"key","keys":"Ctrl+Blorp"})") << "combination";
        QTest::newRow("window") << QByteArray(R"({"do":"focus","window":"w9"})") << "w2";
        QTest::newRow("drag") << QByteArray(R"({"do":"drag","x":1,"y":1})") << "to_x";
    }
    void wrongStepsAreExplained() {
        QFETCH(QByteArray, step);
        QFETCH(QString, why);
        FakeHyprland desktop;
        QString error;
        const QJsonObject call{{"steps", QJsonArray{QJsonObject{{"do", "wait"}}, QJsonDocument::fromJson(step).object()}}};
        const QList<Action> steps = Tools::actions(call, twoWindows(desktop), &error);
        // What came before it still counts.
        QCOMPARE(steps.size(), 1);
        QVERIFY2(error.startsWith("Step 2") && error.contains(why), qPrintable(error));
    }

    void marksLandOnTheDesktop() {
        FakeHyprland desktop;
        QString error;
        const QJsonObject call = QJsonDocument::fromJson(R"({"marks":[{"shape":"circle","element":1,"label":"Here"},
            {"shape":"box","x":100,"y":50,"width":100,"height":50}]})").object();
        const QList<Mark> marks = Tools::marks(call, twoWindows(desktop), &error);
        QCOMPARE(marks.size(), 2);
        QCOMPARE(marks[0].box, QRect(1100, 600, 80, 40));
        QCOMPARE(marks[0].number, 1);
        QVERIFY(QRect(195, 595, 210, 110).contains(marks[1].box));
        QVERIFY(marks[1].box.contains(QRect(205, 605, 190, 90)));
    }

    void combinations() {
        QCOMPARE(Input::parseCombination("Ctrl+Shift+T"), QStringList({"ctrl", "shift", "t"}));
        QCOMPARE(Input::parseCombination("Ctrl++"), QStringList({"ctrl", "plus"}));
        QCOMPARE(Input::parseCombination("Enter"), QStringList({"Return"}));
        QVERIFY(Input::parseCombination("a+b").isEmpty());
    }

    void aWindowHasTheScaleOfItsMonitor() {
        FakeHyprland desktop;
        desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[2010,10],"size":[400,400],
            "workspace":{"name":"5"},"monitor":1,"class":"viewer","title":"Photo","fullscreen":0,"focusHistoryID":3})");
        const QList<Window> windows = Hyprland(desktop.directory.path()).windows();
        QCOMPARE(windows.first().scale, 1.0);
        QCOMPARE(windows.last().scale, 2.0);
    }

    void aSlowAnswerHasHalfASecondInAll() {
        // Each piece comes in time. The whole of it takes three seconds.
        QTemporaryDir directory;
        std::atomic<bool> there{false}, enough{false};
        const std::unique_ptr<QThread> compositor(QThread::create([&] {
            QLocalServer server;
            server.listen(directory.path() + "/.socket.sock");
            there = true;
            if (!server.waitForNewConnection(5000))
                return;
            QLocalSocket *socket = server.nextPendingConnection();
            for (int piece = 0; piece < 30 && !enough; ++piece) {
                socket->write("piece ");
                socket->waitForBytesWritten();
                QThread::msleep(100);
            }
        }));
        compositor->start();
        QTRY_VERIFY(there);
        QElapsedTimer clock;
        clock.start();
        Hyprland(directory.path()).request("j/clients");
        const qint64 took = clock.elapsed();
        enough = true;
        compositor->wait();
        QVERIFY2(took < 1500, qPrintable(QString::number(took)));
    }

    void allKeysBoundByPlaceAreKnown() {
        FakeHyprland desktop;
        QJsonArray binds;
        for (int digit = 1; digit <= 9; ++digit)
            binds << QJsonObject{{"modmask", 64}, {"submap", ""}, {"key", ""}, {"keycode", 9 + digit}, {"description", QString("Workspace %1").arg(digit)}};
        desktop.answer("j/binds", QJsonDocument(binds).toJson());
        desktop.answer("j/devices", R"({"keyboards":[{"name":"keyboard","layout":"us","main":true}]})");
        QTemporaryDir directory;
        Settings settings(directory.path() + "/settings.json");
        Hyprland hyprland(desktop.directory.path());
        Shortcut shortcut(&hyprland, &settings);
        for (int digit = 1; digit <= 9; ++digit) {
            QVERIFY(!shortcut.set(QString("super+%1").arg(digit)));
            QVERIFY2(shortcut.problem().endsWith(QString("Workspace %1").arg(digit)), qPrintable(shortcut.problem()));
        }
        QVERIFY(shortcut.set("super+0"));
    }
};

QTEST_GUILESS_MAIN(DesktopTests)
#include "desktop_tests.moc"
