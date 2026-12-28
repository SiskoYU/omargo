#include "ui_fakes.h"

#include <QAccessible>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScreen>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QtTest>
#include <cmath>

#include "panelwindow.h"
#include "theme.h"

namespace {

QStringList messages;

// Everything the QML complains about, through the engine or past it.
void collect(QtMsgType type, const QMessageLogContext &, const QString &message) {
    // Layer surfaces and window masks are things the offscreen platform hasn't got.
    const bool expected = message.contains("is not a wayland window") || message.contains("does not support setting window masks");
    if (type != QtDebugMsg && type != QtInfoMsg && !expected && (message.contains("qrc:/") || message.contains("QML")))
        messages << message;
}

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

// What a Repeater or a Loader makes isn't a QObject child of the window, so
// walk the items.
QQuickItem *item(const QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

void walk(const QQuickItem *from, const std::function<void(QQuickItem *)> &visit) {
    for (auto *child : from->childItems()) {
        if (!child->isVisible() || child->opacity() == 0)
            continue;
        visit(child);
        walk(child, visit);
    }
}

double luminance(const QColor &c) {
    auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
}

double contrast(const QColor &a, const QColor &b) {
    const double one = luminance(a), other = luminance(b);
    return (std::max(one, other) + .05) / (std::min(one, other) + .05);
}

// Every text half as long again, as in a language with long words.
class Longer : public QTranslator {
public:
    bool isEmpty() const override { return false; }
    QString translate(const char *, const char *text, const char *, int) const override {
        const QString english = QString::fromUtf8(text);
        // A long word at the end, rather than more of the short ones.
        return english + QString(std::max(3, int(english.size() * .4)), 'n');
    }
};

QVariantMap mark(const char *shape, const QRect &box, const QString &label, int number = 0) {
    return {{"shape", shape}, {"x", box.x()}, {"y", box.y()}, {"width", box.width()}, {"height", box.height()},
            {"label", label}, {"number", number}};
}

// The whole of it, with made-up parts behind it.
struct Ui {
    QTemporaryDir home;
    Theme theme{home.path()};
    Fakes fakes{home.filePath("settings.json")};
    QQmlApplicationEngine engine;
    FakeAssistant &assistant = fakes.assistant;
    FakeProviders &providers = fakes.providers;
    Settings &settings = fakes.settings;

    explicit Ui(const QString &provider = "ollama") {
        messages.clear();
        settings.setProvider(provider);
        PanelWindow::setUp(&engine);
        fakes.introduce(&engine);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.load(QUrl("qrc:/Main.qml"));
    }

    static QList<QQuickWindow *> windows(const QString &name) {
        QList<QQuickWindow *> found;
        for (QWindow *one : QGuiApplication::allWindows())
            if (one->objectName() == name)
                found << qobject_cast<QQuickWindow *>(one);
        return found;
    }
    QQuickWindow *panel() const { return windows("panel").value(0); }
    QQuickWindow *settingsWindow() const { return windows("settings").value(0); }
    QQuickWindow *overlay(const QString &screen) const {
        for (QQuickWindow *one : windows("overlay"))
            if (one->screen()->name() == screen)
                return one;
        return nullptr;
    }
    QQuickItem *find(const QString &name) const { return item(panel()->contentItem(), name); }
    QQuickItem *inSettings(const QString &name) const { return item(settingsWindow()->contentItem(), name); }
    QQuickItem *inCard(const QString &ai, const QString &name) const { return item(inSettings("card-" + ai), name); }
    bool shows(const QString &name) const { return find(name) && find(name)->isVisible(); }
    QString text(const QString &name) const { return find(name)->property("text").toString(); }
    static QString focus(QQuickWindow *in) { return in->activeFocusItem() ? in->activeFocusItem()->objectName() : QString(); }

    void set(const char *name, const QVariant &value) { assistant.setProperty(name, value); }
    bool open(const QString &state = "ready") {
        assistant.become(state);
        panel()->requestActivate();
        const bool there = QTest::qWaitForWindowExposed(panel()) && QTest::qWaitForWindowActive(panel());
        // Laid out for this state, so that a click lands on what is shown.
        QTest::qWait(50);
        return there;
    }
    bool openSettings() {
        emit assistant.settingsRequested();
        return settingsWindow() && QTest::qWaitForWindowExposed(settingsWindow()) && QTest::qWaitForWindowActive(settingsWindow());
    }
    static QPoint middle(const QQuickItem *of) { return of->mapToScene(QPointF(of->width() / 2, of->height() / 2)).toPoint(); }
    static void click(QQuickItem *on) {
        const QPoint at = middle(on);
        if (!on->isVisible() || !QRect({}, on->window()->size()).contains(at))
            QTest::qFail(qPrintable(on->objectName() + " isn't there to click on"), __FILE__, __LINE__);
        QTest::mouseClick(on->window(), Qt::LeftButton, {}, at);
    }
    // On a page that scrolls: the page follows the keyboard, once it has
    // taken the shape it is getting.
    static void reach(QQuickItem *on) {
        QTest::qWait(250);
        on->forceActiveFocus();
        QTest::qWait(250);
        click(on);
    }
    // Fields take what is typed as an input method or a keyboard would send it.
    static void type(QQuickWindow *into, const QString &text) {
        for (const QChar c : text)
            QTest::keyClick(into, c.toLatin1());
    }
    QStringList taken() { return std::exchange(assistant.calls, {}); }
};

} // namespace

class UiTests : public QObject {
    Q_OBJECT

public:
    QList<QUrl> visited;

public slots:
    void visit(const QUrl &url) { visited << url; }

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qInstallMessageHandler(collect);
        QDesktopServices::setUrlHandler("https", this, "visit");
        QDesktopServices::setUrlHandler("file", this, "visit");
        QCOMPARE(QGuiApplication::screens().size(), 2);
    }

    void cleanup() { QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n'))); }

    void nothingIsThereAtRest() {
        Ui ui;
        QVERIFY(ui.panel());
        QVERIFY(!ui.panel()->isVisible());
        QCOMPARE(ui.windows("overlay").size(), 2);
        for (QQuickWindow *overlay : ui.windows("overlay"))
            QVERIFY(!overlay->isVisible());
        QVERIFY(!ui.settingsWindow());
        QCOMPARE(ui.assistant.box, QRect());
    }

    void typingARequest() {
        Ui ui;
        QVERIFY(ui.open());
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QCOMPARE(ui.text("placeholder"), QString("Ask, or tell me what to do"));
        QCOMPARE(ui.text("ai"), QString("Ollama · on this PC"));
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList());

        Ui::type(ui.panel(), "open the");
        QCOMPARE(ui.taken(), QStringList{"prepare"});
        QTest::keyClick(ui.panel(), Qt::Key_Return, Qt::ShiftModifier);
        Ui::type(ui.panel(), "door");
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"ask open the\ndoor"});
        QCOMPARE(ui.text("field"), QString());

        // Each opening prepares once.
        ui.set("request", "open the\ndoor");
        ui.assistant.hide();
        QVERIFY(!ui.panel()->isVisible());
        ui.taken();
        QVERIFY(ui.open());
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Up);
        QCOMPARE(ui.text("field"), QString("open the\ndoor"));
        QCOMPARE(ui.taken(), QStringList{"prepare"});
    }

    void theKeysOfThePanel() {
        Ui ui;
        QVERIFY(ui.open());
        Ui::type(ui.panel(), "abc");
        ui.taken();
        QTest::keyClick(ui.panel(), Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(ui.taken(), QStringList{"startOver"});
        QCOMPARE(ui.text("field"), QString());

        // Tab goes round the buttons and comes back to the field.
        QStringList reached;
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(ui.panel(), Qt::Key_Tab);
            reached << ui.panel()->activeFocusItem()->objectName();
        }
        QCOMPARE(reached, QStringList({"talk", "gear", "field"}));

        for (const QString state : {"thinking", "acting", "confirming", "paused"}) {
            QVERIFY(ui.open(state));
            QTest::keyClick(ui.panel(), Qt::Key_Escape);
            QCOMPARE(ui.taken(), QStringList{"stop"});
        }
        for (const QString state : {"ready", "listening", "done", "problem"}) {
            QVERIFY(ui.open(state));
            QTest::keyClick(ui.panel(), Qt::Key_Escape);
            QCOMPARE(ui.taken(), QStringList{"hide"});
            QVERIFY(!ui.panel()->isVisible());
        }

        QVERIFY(ui.open());
        QTest::keyClick(ui.panel(), Qt::Key_Comma, Qt::ControlModifier);
        QCOMPARE(ui.taken(), QStringList{"hide"});
        QTRY_VERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
    }

    void talking() {
        Ui ui;
        ui.settings.setTalking("held");
        QVERIFY(ui.open());
        QQuickItem *talk = ui.find("talk");
        // Held down, it listens until it is let go.
        QTest::mousePress(ui.panel(), Qt::LeftButton, {}, Ui::middle(talk));
        QCOMPARE(ui.taken(), QStringList{"startListening"});
        QVERIFY(talk->isVisible());
        QCOMPARE(ui.text("hearing"), QString("Listening… let go to send"));
        ui.fakes.voice.hear(.5);
        QTest::qWait(400);
        QTest::mouseRelease(ui.panel(), Qt::LeftButton, {}, Ui::middle(talk));
        QCOMPARE(ui.taken(), QStringList{"finishListening"});
        QCOMPARE(ui.text("hearing"), QString("Writing down what you said…"));

        // A short click keeps it open until the next one.
        QVERIFY(ui.open());
        Ui::click(talk);
        QCOMPARE(ui.taken(), QStringList{"startListening"});
        QCOMPARE(ui.text("hearing"), QString("Listening… click again to send"));
        Ui::click(talk);
        QCOMPARE(ui.taken(), QStringList{"finishListening"});

        // By the shortcut, Enter ends it too.
        QVERIFY(ui.open("listening"));
        QCOMPARE(ui.text("hearing"), QString("Listening… let go to send"));
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"finishListening"});

        ui.fakes.voice.setProperty("available", false);
        QVERIFY(ui.open());
        QVERIFY(!talk->isVisible());
    }

    // A hand that holds a button down is never quite still.
    void lettingGoEndsTheTalking_data() {
        QTest::addColumn<QPoint>("moved");
        QTest::newRow("dead still") << QPoint();
        QTest::newRow("one pixel") << QPoint(1, 0);
        QTest::newRow("far away") << QPoint(-200, 150);
    }
    void lettingGoEndsTheTalking() {
        QFETCH(QPoint, moved);
        Ui ui;
        QVERIFY(ui.open());
        const QPoint at = Ui::middle(ui.find("talk"));
        QTest::mousePress(ui.panel(), Qt::LeftButton, {}, at);
        QTest::qWait(400);
        QTest::mouseMove(ui.panel(), at + moved);
        QTest::mouseRelease(ui.panel(), Qt::LeftButton, {}, at + moved);
        QCOMPARE(ui.taken(), QStringList({"startListening", "finishListening"}));
    }

    void aSecondClickOnTheSameSpotSends() {
        Ui ui;
        ui.settings.setTalking("held");
        QVERIFY(ui.open());
        const QPoint at = Ui::middle(ui.find("talk"));
        QTest::mouseClick(ui.panel(), Qt::LeftButton, {}, at);
        QTRY_VERIFY(!ui.shows("field"));
        // Drawn, it also has everything in its new place.
        ui.panel()->grabWindow();
        QTest::mouseClick(ui.panel(), Qt::LeftButton, {}, at);
        QCOMPARE(ui.taken(), QStringList({"startListening", "finishListening"}));
    }

    // The microphone can also stay on. One click for that, and one to end it.
    void aClickKeepsListening() {
        Ui ui;
        QVERIFY(ui.open());
        QQuickItem *talk = ui.find("talk");
        const QPoint at = Ui::middle(talk);
        QTest::mouseClick(ui.panel(), Qt::LeftButton, {}, at);
        QCOMPARE(ui.taken(), QStringList({"startListening", "listen"}));
        QVERIFY(!ui.shows("entry"));
        QCOMPARE(ui.text("listens"), QString("Listening. Just say it."));

        // Held down, it is for one thing that is said.
        QVERIFY(ui.open());
        QCOMPARE(talk->property("text").toString(), QString("Stop listening"));
        QTest::mousePress(ui.panel(), Qt::LeftButton, {}, at);
        QTest::qWait(400);
        QTest::mouseRelease(ui.panel(), Qt::LeftButton, {}, at);
        QCOMPARE(ui.taken(), QStringList({"startListening", "finishListening"}));

        QVERIFY(ui.open());
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QTest::keyClick(ui.panel(), Qt::Key_Space);
        QCOMPARE(ui.taken(), QStringList{"don't listen"});
    }

    void whileItListens() {
        Ui ui;
        ui.assistant.listen(true);
        QTRY_VERIFY(ui.panel()->isVisible());
        QTRY_VERIFY(ui.shows("hearingLine"));
        QVERIFY(!ui.shows("entry"));
        QTest::qWait(300);
        QVERIFY(ui.find("box")->width() <= 320);
        QVERIFY(ui.find("box")->height() < 70);
        // What it hears, instead of the words.
        ui.fakes.voice.setProperty("speaking", true);
        QVERIFY(!ui.shows("listens"));
        ui.fakes.voice.hear(.5);
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            for (int i = 0; i < 30; ++i)
                ui.fakes.voice.hear(.1 + .5 * (i * 7 % 11) / 11);
            QTest::qWait(100);
            ui.panel()->grabWindow().save(path + "/hearing.png");
        }
        ui.fakes.voice.setProperty("speaking", false);
        // Why it might not hear anything.
        ui.fakes.voice.setProperty("obstacle", "taken");
        QCOMPARE(ui.text("listens"), QString("Another app uses the microphone"));
        ui.fakes.voice.setProperty("obstacle", "muted");
        QCOMPARE(ui.text("listens"), QString("I hear nothing. Is your microphone on?"));
        ui.fakes.voice.setProperty("obstacle", "");
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            ui.panel()->grabWindow().save(path + "/listens.png");
        ui.taken();
        Ui::click(ui.find("deaf"));
        QCOMPARE(ui.taken(), QStringList{"don't listen"});
        QTRY_VERIFY(!ui.panel()->isVisible());
    }

    // The icon in the bar shows it, so the panel doesn't have to.
    void somethingElseShowsIt() {
        Ui ui;
        ui.assistant.setAway(true);
        ui.assistant.listen(true);
        QTest::qWait(100);
        QVERIFY(!ui.panel()->isVisible());
        ui.assistant.become("acting");
        QTest::qWait(100);
        QVERIFY(!ui.panel()->isVisible());
        ui.assistant.away = false;
        ui.assistant.become("confirming");
        QTRY_VERIFY(ui.panel()->isVisible());
        ui.assistant.setAway(true);
        QTRY_VERIFY(!ui.panel()->isVisible());
    }

    void talkingByKeyboard_data() {
        QTest::addColumn<int>("key");
        QTest::newRow("Return") << int(Qt::Key_Return);
        QTest::newRow("Enter") << int(Qt::Key_Enter);
        QTest::newRow("Space") << int(Qt::Key_Space);
    }
    void talkingByKeyboard() {
        QFETCH(int, key);
        Ui ui;
        ui.settings.setTalking("held");
        QVERIFY(ui.open());
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QTest::keyClick(ui.panel(), Qt::Key(key));
        QCOMPARE(ui.taken(), QStringList{"startListening"});
        QCOMPARE(ui.text("hearing"), QString("Listening… click again to send"));
        QTest::keyClick(ui.panel(), Qt::Key(key));
        QCOMPARE(ui.taken(), QStringList{"finishListening"});
    }

    void whileItWorks() {
        Ui ui;
        ui.set("request", "Mail the printer");
        QVERIFY(ui.open("thinking"));
        QCOMPARE(ui.text("line"), QString("Thinking…"));
        QCOMPARE(ui.text("request"), QString("Mail the printer"));
        QVERIFY(!ui.shows("field"));
        ui.set("slow", true);
        QCOMPARE(ui.text("line"), QString("Still working on it…"));

        ui.set("step", "Click “Save”");
        ui.set("stepCount", 1);
        ui.assistant.become("acting");
        QCOMPARE(ui.text("line"), QString("Click “Save”"));
        QCOMPARE(ui.text("request"), QString("Still working on it…"));
        // It gets smaller, and doesn't jump when the AI says something.
        QTRY_VERIFY(ui.find("box")->width() < 480 && ui.find("box")->height() < 70);
        ui.set("answer", "First the menu.");
        ui.assistant.become("thinking");
        QVERIFY(!ui.shows("answerView"));
        Ui::click(ui.find("stop"));
        QCOMPARE(ui.taken(), QStringList{"stop"});

        // More to go on, while it goes on.
        ui.assistant.become("acting");
        QTRY_VERIFY(ui.shows("more"));
        Ui::click(ui.find("more"));
        QCOMPARE(ui.taken(), QStringList{"show"});
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        Ui::type(ui.panel(), "and hurry");
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList({"prepare", "ask and hurry"}));
        QVERIFY(!ui.shows("field"));

        ui.assistant.become("paused");
        QCOMPARE(ui.text("line"), QString("You took over"));
        QTRY_VERIFY(ui.shows("resume"));
        QTest::qWait(200);
        Ui::click(ui.find("resume"));
        Ui::click(ui.find("stop"));
        QCOMPARE(ui.taken(), QStringList({"resume", "stop"}));
    }

    void aQuestionIsNotAnsweredByAccident() {
        Ui ui;
        const QVariantMap question{{"title", "Send this message?"}, {"detail", "To print@example.org"}, {"kind", "send"}, {"seconds", 30}};
        ui.set("confirmation", question);
        QVERIFY(ui.open("confirming"));
        QCOMPARE(ui.text("questionTitle"), QString("Send this message?"));
        QCOMPARE(ui.text("yes"), QString("Send"));
        QTRY_VERIFY(ui.find("no")->hasActiveFocus());
        // Too soon to be meant, whichever button it lands on.
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        Ui::click(ui.find("yes"));
        QCOMPARE(ui.taken(), QStringList());

        ui.find("no")->forceActiveFocus();
        QTest::qWait(700);
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm no"});

        // A second less on the clock is the same question.
        QVariantMap later = question;
        later["seconds"] = 29;
        ui.set("confirmation", later);
        QTRY_VERIFY(ui.find("timeLeft")->width() < ui.find("box")->width() - 4);
        QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QVERIFY(ui.find("yes")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm yes"});

        // Another one isn't: the keyboard is back on "No", and it waits again.
        ui.set("confirmation", QVariantMap{{"title", "Delete 3 files?"}, {"kind", "delete"}, {"seconds", 30}});
        QCOMPARE(ui.text("yes"), QString("Delete"));
        QVERIFY(ui.find("no")->hasActiveFocus());
        Ui::click(ui.find("yes"));
        QCOMPARE(ui.taken(), QStringList());
        QTest::qWait(700);
        Ui::click(ui.find("yes"));
        QCOMPARE(ui.taken(), QStringList{"confirm yes"});
    }

    void aLongQuestionCanBeReadToItsEnd() {
        Ui ui;
        QString command = "echo";
        for (int i = 0; i < 160; ++i)
            command += QString(" line-%1").arg(i);
        ui.set("confirmation", QVariantMap{{"title", "Run this command?"}, {"detail", command}, {"kind", "command"}, {"seconds", 30}});
        QVERIFY(ui.open("confirming"));
        QQuickItem *view = ui.find("questionReading");
        QTRY_VERIFY(view->height() > 100 && view->height() < 260);
        QVERIFY(view->property("contentHeight").toReal() > view->height() + 50);
        QTRY_VERIFY(ui.find("no")->hasActiveFocus());
        for (int i = 0; i < 40; ++i)
            QTest::keyClick(ui.panel(), Qt::Key_Down);
        QTRY_VERIFY(qAbs(view->property("contentY").toReal() + view->height() - view->property("contentHeight").toReal()) < 1);
        QVERIFY(ui.find("no")->hasActiveFocus());
        // And its buttons are still there, below it.
        QTRY_VERIFY(ui.find("yes")->mapToScene(QPointF(0, ui.find("yes")->height())).y() <= ui.find("box")->mapToScene(QPointF(0, ui.find("box")->height())).y());
        QVERIFY(ui.find("yes")->mapToScene(QPointF()).y() >= view->mapToScene(QPointF(0, view->height())).y());
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            QTest::qWait(400);
            ui.panel()->grabWindow().save(path + "/long-question.png");
        }
        // The next one starts at its first line.
        ui.set("confirmation", QVariantMap{{"title", "Run this command?"}, {"detail", command + " more"}, {"kind", "command"}, {"seconds", 30}});
        QCOMPARE(view->property("contentY").toReal(), 0.0);
    }

    void theKeyboardComesBackWithAClick() {
        Ui ui;
        ui.set("answer", "A page about birds.");
        QVERIFY(ui.open("done"));
        Ui::click(ui.find("answerView"));
        QVERIFY(ui.taken().isEmpty());
        // The user went on elsewhere, and the answer stayed.
        ui.set("wantsKeyboard", false);
        Ui::click(ui.find("answerView"));
        QCOMPARE(ui.taken(), QStringList{"show"});
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QVERIFY(!ui.assistant.draft);
        Ui::type(ui.panel(), "and");
        QVERIFY(ui.assistant.draft);
        ui.find("field")->setProperty("text", "");
        QVERIFY(!ui.assistant.draft);
    }

    void theAnswer() {
        Ui ui;
        // While a plain question is answered, it shows as it is written.
        ui.set("answer", "It is under");
        QVERIFY(ui.open("thinking"));
        QTRY_VERIFY(ui.shows("answerView"));
        QCOMPARE(ui.text("line"), QString("Answering…"));

        ui.set("answer", "It is under **Look** in [the manual](https://example.org/look).");
        ui.assistant.become("done");
        QQuickItem *answer = ui.find("answer");
        QString plain;
        QMetaObject::invokeMethod(answer, "getText", Q_RETURN_ARG(QString, plain), Q_ARG(int, 0), Q_ARG(int, 1000));
        QCOMPARE(plain, QString("It is under Look in the manual."));
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());

        // A link opens when it is clicked, and only then.
        auto link = [&]() -> QPoint {
            for (int y = 4; y < answer->height(); y += 6)
                for (int x = 4; x < answer->width(); x += 6) {
                    QString found;
                    QMetaObject::invokeMethod(answer, "linkAt", Q_RETURN_ARG(QString, found), Q_ARG(double, x), Q_ARG(double, y));
                    if (!found.isEmpty())
                        return answer->mapToScene(QPointF(x, y)).toPoint();
                }
            return {};
        };
        QTRY_VERIFY(!link().isNull());
        QVERIFY(visited.isEmpty());
        QTest::mouseMove(ui.panel(), link());
        QTRY_COMPARE(ui.text("hint"), QString("https://example.org/look"));
        QTest::mouseClick(ui.panel(), Qt::LeftButton, {}, link());
        QCOMPARE(visited, QList<QUrl>{QUrl("https://example.org/look")});
        QCOMPARE(ui.taken(), QStringList{"hide"});

        // One to a file on this PC doesn't.
        visited.clear();
        ui.set("answer", "See [this](file:///etc/hostname).");
        QVERIFY(ui.open("done"));
        QTRY_VERIFY(!link().isNull());
        QTest::mouseClick(ui.panel(), Qt::LeftButton, {}, link());
        QVERIFY(visited.isEmpty());

        // Typing after selecting something lands in the field.
        QVERIFY(answer->hasActiveFocus());
        Ui::type(ui.panel(), "why");
        QCOMPARE(ui.text("field"), QString("why"));

        // The marks go when they are asked to, also after coming back to them.
        ui.taken();
        QVERIFY(!ui.shows("clearMarks"));
        ui.set("marks", QVariantList{mark("box", QRect(10, 600, 50, 50), "Here")});
        for (const QString state : {"done", "ready"}) {
            QVERIFY(ui.open(state));
            QTRY_VERIFY(ui.shows("clearMarks"));
            QTest::qWait(200);
            Ui::click(ui.find("clearMarks"));
            QCOMPARE(ui.taken(), QStringList{"clearMarks"});
            ui.assistant.hide();
            QVERIFY(ui.overlay("left")->isVisible());
            ui.taken();
        }
    }

    // Links as [words](address), and a picture that is one still as !(address).
    void whatAnAnswerShows_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<QString>("shown");
        const QString picture = "file:///nowhere/x.png", tag = "<img src=\"" + picture + "\">", link = "[x](" + picture + ")";
        QTest::newRow("a tag") << "Fill in <name> and press <Enter>." << "Fill in <name> and press <Enter>.";
        QTest::newRow("a tag after a backslash") << "Fill in \\<name> and press Enter.\n\nThen click Save." << "Fill in <name> and press Enter.\nThen click Save.";
        QTest::newRow("a list after it") << "Press \\<Tab>, then \\<Enter>.\n\n1. One\n2. Two" << "Press <Tab>, then <Enter>.\nOne\nTwo";
        QTest::newRow("tags that mean something") << "<h1>Big</h1> <b>x</b> <a href=\"https://example.org\">y</a><br>z"
                                                  << "<h1>Big</h1> <b>x</b> <a href=\"https://example.org\">y</a><br>z";
        QTest::newRow("a comment") << "a <!-- b --> c" << "a <!-- b --> c";
        QTest::newRow("a picture as a tag") << "a " + tag + " b" << "a " + tag + " b";
        QTest::newRow("after a backslash") << "a \\<img src=\"" + picture + "\"/> b" << "a <img src=\"" + picture + "\"/> b";
        QTest::newRow("two ticks and one") << "a ``" + tag + "` b" << "a ``" + tag + "` b";
        QTest::newRow("escaped ticks") << "a \\`" + tag + "\\` b" << "a `" + tag + "` b";
        QTest::newRow("a picture") << "a !" + link + " b" << "a " + link + " b";
        QTest::newRow("by a name") << "a ![x][it] ![it] b\n\n[it]: " + picture << "a " + link + " [it](" + picture + ") b";
        QTest::newRow("in a link") << "[!" + link + "](https://example.org)" << link;
        QTest::newRow("in a table") << "| a | b |\n|---|---|\n| !" + link + " | c |" << "\na\nb\n" + link + "\nc\n";
        QTest::newRow("a tick in what looks like a fence") << "```a`\n\n!" + link + "\n\n# Big\n\nb" << "```a`\n" + link + "\nBig\nb";
        QTest::newRow("a fence in a list") << "- ```\n  a\n\n!" + link << "a\n\n" + link;
        QTest::newRow("a tick over lines") << "`a\n!" + link + "\nb` c" << "a !" + link + " b c";
        QTest::newRow("code") << "```\n# a <b>\n!" + link + "\n```\n\nb `<i>` c" << "# a <b>\n!" + link + "\nb <i> c";
        QTest::newRow("headings") << "# One\ntwo\n\n### Three ###\n\nFour\n===\n\n> # Five" << "One\ntwo\nThree\nFour\nFive";
        QTest::newRow("links") << "[here](https://example.org/a) and https://example.org/b" << "[here](https://example.org/a) and [https://example.org/b](https://example.org/b)";
    }
    void whatAnAnswerShows() {
        QFETCH(QString, answer);
        QFETCH(QString, shown);
        Ui ui;
        ui.set("answer", answer);
        QVERIFY(ui.open("done"));
        const QTextDocument *document = ui.find("answer")->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        QStringList lines;
        for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
            QString line;
            // One size for all of it: a heading is a bold line.
            QCOMPARE(block.blockFormat().headingLevel(), 0);
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat format = it.fragment().charFormat();
                QCOMPARE(format.intProperty(QTextFormat::FontSizeAdjustment), 0);
                QVERIFY(format.fontWeight() <= QFont::DemiBold);
                line += format.isImageFormat() ? "!(" + format.toImageFormat().name() + ")"
                    : format.isAnchor() ? "[" + it.fragment().text() + "](" + format.anchorHref() + ")" : it.fragment().text();
            }
            lines << line;
        }
        QCOMPARE(lines.join('\n'), shown);
        // A picture that was looked for has left a complaint by now, see cleanup().
    }

    void aHeadingLooksLikeABoldLine() {
        Ui ui;
        QVERIFY(ui.open("done"));
        const auto html = [&](const QString &answer) {
            ui.set("answer", answer);
            return ui.find("answer")->property("textDocument").value<QQuickTextDocument *>()->textDocument()->toHtml();
        };
        const QString bold = html("**The `foo` of [it](https://example.org)**\n\nText");
        QVERIFY(bold.contains("font-weight:600"));
        QCOMPARE(html("## The `foo` of [it](https://example.org)\n\nText"), bold);
    }

    void aLongAnswerScrolls() {
        Ui ui;
        ui.set("answer", QString("A line of the answer.\n\n").repeated(200));
        QVERIFY(ui.open("done"));
        QQuickItem *view = ui.find("answerView");
        QTRY_VERIFY(view->height() > 100);
        QVERIFY(view->height() <= ui.panel()->screen()->geometry().height() * .4 + 1);
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_PageDown);
        const auto scrolled = [&] { return -ui.find("answer")->mapToItem(view, QPointF()).y(); };
        QVERIFY(scrolled() > 100);
        // More of it coming in leaves the reader where he was.
        const qreal was = scrolled();
        ui.set("answer", ui.assistant.answer + "And one more.");
        QCOMPARE(scrolled(), was);
        // Everything still fits in the window it is drawn in.
        QTRY_COMPARE(ui.find("box")->height(), std::min(ui.find("box")->height(), qreal(ui.panel()->height())));
    }

    void thePanelFitsASmallMonitor() {
        Ui ui;
        ui.panel()->resize(344, 400);
        ui.set("answer", QString("A line of the answer.\n\n").repeated(200));
        ui.set("marks", QVariantList{mark("box", QRect(10, 600, 50, 50), "Here")});
        QVERIFY(ui.open("done"));
        ui.find("field")->setProperty("text", "one\ntwo\nthree\nfour\nfive\nsix");
        QTRY_VERIFY(ui.find("answerView")->height() < 200);
        QTRY_VERIFY(ui.find("box")->height() <= 400);
        QVERIFY(ui.find("answerView")->height() > 50);
        const QQuickItem *foot = ui.find("ai");
        QVERIFY(foot->mapToScene(QPointF(0, foot->height())).y() < 400);
        // Out of the way it is narrower, never wider than the panel.
        ui.assistant.become("acting");
        QVERIFY(ui.panel()->property("slim").toBool());
        QCOMPARE(ui.panel()->property("boxTarget").toRectF().width(), 344.);
    }

    void theKeyboardIsSeenWhereItIs() {
        Ui ui;
        ui.set("answer", "A page about birds.");
        QVERIFY(ui.open("done"));
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        const auto picture = [&](QQuickWindow *window, const QQuickItem *around) {
            return window->grabWindow().copy(around->mapRectToScene(QRectF(0, 0, around->width(), around->height())).toRect().adjusted(-6, -6, 6, 6));
        };
        const QQuickItem *view = ui.find("answerView");
        QTest::qWait(200);
        const QImage without = picture(ui.panel(), view);
        for (int i = 0; i < 4 && Ui::focus(ui.panel()) != "answer"; ++i)
            QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QCOMPARE(Ui::focus(ui.panel()), QString("answer"));
        QVERIFY(picture(ui.panel(), view) != without);
        // Not when a click put it there.
        ui.find("field")->forceActiveFocus();
        Ui::click(ui.find("answer"));
        QCOMPARE(Ui::focus(ui.panel()), QString("answer"));
        QCOMPARE(picture(ui.panel(), view), without);

        ui.fakes.history.fill();
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 3);
        QTRY_VERIFY(ui.inSettings("historyList"));
        QQuickItem *list = ui.inSettings("historyList");
        QTRY_VERIFY(list->height() > 100);
        const QImage quiet = picture(ui.settingsWindow(), list);
        list->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(picture(ui.settingsWindow(), list) != quiet);
    }

    void anAnswerFetchesNothing() {
        // What it says may come from a page that wants to know who reads it.
        QTcpServer spy;
        QVERIFY(spy.listen(QHostAddress::LocalHost));
        const QString address = QString("http://127.0.0.1:%1/seen.png").arg(spy.serverPort());
        Ui ui;
        ui.set("answer", "![a](" + address + ") <img src=\"" + address + "\"> `![a](" + address + ")`\n\n~~~\n<b>code</b>\n~~~\n\n![a][b]\n\n[b]: " + address);
        QVERIFY(ui.open("done"));
        QTest::qWait(300);
        QVERIFY(!spy.hasPendingConnections());

        // Even when a picture gets past the tidying up.
        QQmlComponent component(&ui.engine);
        component.setData("import QtQuick\nImage { source: \"" + address.toUtf8() + "\" }", QUrl("qrc:/Picture.qml"));
        std::unique_ptr<QObject> picture(component.create());
        QVERIFY(picture);
        QTest::qWait(300);
        QVERIFY(!spy.hasPendingConnections());
        messages.clear();
    }

    void aProblemOffersWhatHelps() {
        Ui ui;
        const QList<QStringList> offers{{"retry", "Try again", "retry"}, {"repair", "Repair it", "repair"}, {"settings", "Open settings", "hide"}};
        for (const QStringList &offer : offers) {
            ui.set("problem", QVariantMap{{"message", "That didn't work."}, {"action", offer[0]}});
            QVERIFY(ui.open("problem"));
            QTRY_VERIFY(ui.shows("noticeButton"));
            QCOMPARE(ui.text("noticeButton"), offer[1]);
            QTRY_VERIFY(ui.find("field")->hasActiveFocus());
            // Enter with nothing typed is the button.
            QTest::keyClick(ui.panel(), Qt::Key_Return);
            QCOMPARE(ui.taken(), QStringList{offer[2]});
        }
        QTRY_VERIFY(ui.settingsWindow());
        ui.set("problem", QVariantMap{{"message", "The AI declined that."}});
        QVERIFY(ui.open("problem"));
        QVERIFY(!ui.shows("noticeButton"));
    }

    void withoutAnAiItSaysSo() {
        Ui ui("");
        QVERIFY(ui.open());
        QTRY_VERIFY(ui.shows("noticeButton"));
        QTest::qWait(200);
        Ui::click(ui.find("noticeButton"));
        QTRY_VERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
        QVERIFY(!ui.panel()->isVisible());
    }

    void onlyThePanelTakesClicks() {
        Ui ui;
        ui.set("screen", "left");
        QVERIFY(ui.open());
        QQuickItem *box = ui.find("box");
        const QSize ready(box->width(), box->height());
        QTRY_COMPARE(ui.panel()->mask(), QRegion(QRect(QPoint(0, 0), ready)));
        QCOMPARE(ui.assistant.box.size(), ready);
        // Under the bar, in the middle of its monitor.
        QCOMPARE(ui.assistant.box.center().x(), 960 - 1);

        // At once where the box is going, not where it is on its way.
        ui.set("request", "Mail the printer");
        ui.assistant.become("acting");
        QTRY_VERIFY(ui.assistant.box.width() < ready.width());
        QTest::qWait(50);
        const QRect slim = ui.assistant.box;
        QCOMPARE(ui.panel()->mask().boundingRect().size(), slim.size());
        QTRY_COMPARE(QSize(box->width(), box->height()), slim.size());

        // Out of the way of a step: nothing of the window takes a click.
        ui.set("clickThrough", true);
        QVERIFY(!ui.panel()->mask().intersects(QRect(QPoint(0, 0), ui.panel()->size())));
        QVERIFY(!ui.panel()->mask().isEmpty());
        ui.set("clickThrough", false);
        QCOMPARE(ui.panel()->mask().boundingRect().size(), slim.size());

        ui.assistant.hide();
        QCOMPARE(ui.assistant.box, QRect());
    }

    void itLearnsWhereItIsFromTheCompositor() {
        QTemporaryDir hyprland;
        QLocalServer server;
        QVERIFY(server.listen(hyprland.filePath(".socket.sock")));
        QByteArray asked;
        connect(&server, &QLocalServer::newConnection, &server, [&] {
            QLocalSocket *client = server.nextPendingConnection();
            connect(client, &QLocalSocket::readyRead, client, [&, client] {
                asked += client->readAll();
                auto layer = [](const QString &name, qint64 pid, int y) {
                    return QJsonObject{{"namespace", name}, {"pid", pid}, {"x", 680}, {"y", y}, {"w", 560}, {"h", 700}};
                };
                const qint64 own = QCoreApplication::applicationPid();
                const QJsonObject levels{{"2", QJsonArray{layer("bar", own, 0)}},
                                         {"3", QJsonArray{layer("omargo-panel", own + 1, 5), layer("omargo-panel", own, 42)}}};
                client->write(QJsonDocument(QJsonObject{{"left", QJsonObject{{"levels", levels}}}}).toJson());
                client->flush();
                client->disconnectFromServer();
            });
        });
        PanelWindow place(hyprland.path());
        QQuickWindow window;
        window.setScreen(QGuiApplication::screens().first());
        window.resize(560, 700);
        place.setInput(&window, QRect(0, 0, 10, 10), false);
        place.locate(&window, "omargo-panel", 10);
        // A good guess until the answer is in.
        QCOMPARE(place.position(), QPoint(680, 10));
        QTRY_COMPARE(place.position(), QPoint(680, 42));
        QCOMPARE(asked, QByteArray("j/layers"));
    }

    void whereItWasIsNotWhereItIs() {
        QTemporaryDir hyprland;
        QLocalServer server;
        QVERIFY(server.listen(hyprland.filePath(".socket.sock")));
        QList<QLocalSocket *> asked;
        connect(&server, &QLocalServer::newConnection, &server, [&] {
            QLocalSocket *client = server.nextPendingConnection();
            connect(client, &QLocalSocket::readyRead, client, [&, client] {
                client->readAll();
                asked << client;
            });
        });
        const auto answer = [&](QLocalSocket *client, int y) {
            const QJsonObject layer{{"namespace", "omargo-panel"}, {"pid", QCoreApplication::applicationPid()}, {"x", 680}, {"y", y}};
            const QJsonObject levels{{"3", QJsonArray{layer}}};
            client->write(QJsonDocument(QJsonObject{{"left", QJsonObject{{"levels", levels}}}}).toJson());
            client->flush();
            QSignalSpy gone(client, &QLocalSocket::disconnected);
            client->disconnectFromServer();
            QVERIFY(!gone.isEmpty() || gone.wait());
        };
        PanelWindow place(hyprland.path());
        QQuickWindow window;
        window.setScreen(QGuiApplication::screens().first());
        window.resize(560, 700);
        place.locate(&window, "omargo-panel", 10);
        QTRY_COMPARE(asked.size(), 1);
        // It moves down to make room, and only then hears where it was.
        place.locate(&window, "omargo-panel", 10, true);
        QTRY_COMPARE(asked.size(), 2);
        QCOMPARE(place.position(), QPoint(680, 370));
        QSignalSpy moved(&place, &PanelWindow::positionChanged);
        answer(asked[0], 42);
        answer(asked[1], 365);
        QTRY_COMPARE(place.position(), QPoint(680, 365));
        QCOMPARE(moved.size(), 1);
    }

    void itFollowsTheMonitor() {
        Ui ui;
        ui.set("screen", "left");
        QVERIFY(ui.open());
        QCOMPARE(ui.panel()->screen()->name(), QString("left"));
        // It goes away and comes back there: a layer surface can't move.
        QSignalSpy visibility(ui.panel(), &QWindow::visibleChanged);
        ui.set("screen", "right");
        QCOMPARE(ui.panel()->screen()->name(), QString("right"));
        QVERIFY(ui.panel()->isVisible());
        QCOMPARE(visibility.size(), 2);
        QTRY_VERIFY(ui.assistant.box.x() > 1920);
        // One that isn't there leaves it where it is.
        ui.set("screen", "gone");
        QCOMPARE(ui.panel()->screen()->name(), QString("right"));
        QCOMPARE(visibility.size(), 2);
    }

    void theOverlay() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left"), *right = ui.overlay("right");
        QVERIFY(left->flags() & Qt::WindowTransparentForInput);
        // The pointer, on the monitor it is on.
        ui.set("pointer", QPointF(2020, 300));
        QVERIFY(!right->isVisible());
        ui.set("pointerVisible", true);
        QVERIFY(right->isVisible() && !left->isVisible());
        QQuickItem *companion = item(right->contentItem(), "companion");
        QCOMPARE(companion->position(), QPointF(106, 308));
        QTest::qWait(50);
        // It trails behind, and gets there.
        ui.set("pointer", QPointF(2420, 500));
        QVERIFY(companion->x() < 500);
        QTRY_COMPARE(companion->position(), QPointF(506, 508));
        emit ui.assistant.pressed();
        QQuickItem *ripple = item(right->contentItem(), "ripple");
        QTRY_VERIFY(ripple->isVisible());
        QCOMPARE(ripple->position(), QPointF(500 - 24, 500 - 24));
        QTRY_VERIFY(!ripple->isVisible());
        ui.set("pointer", QPointF(100, 100));
        QVERIFY(left->isVisible() && !right->isVisible());
        QCOMPARE(item(left->contentItem(), "companion")->position(), QPointF(106, 108));
        ui.set("pointerVisible", false);
        QVERIFY(!left->isVisible() && !right->isVisible());

        // Marks, each on its own monitor.
        ui.set("marks", QVariantList{mark("circle", QRect(1950, 40, 100, 30), "There")});
        QVERIFY(right->isVisible() && !left->isVisible());
        QTRY_VERIFY(item(right->contentItem(), "ring"));
        QCOMPARE(item(right->contentItem(), "ring")->position(), QPointF(30 - 11.5, 40 - 11.5));
        ui.set("marks", QVariantList());
        QVERIFY(!right->isVisible());
    }

    void marksThatWereThereStayAsTheyAre() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        const QVariantMap one = mark("circle", QRect(500, 400, 40, 30), "There"), two = mark("box", QRect(900, 700, 40, 30), "And there");
        const auto first = [&] { return item(left->contentItem(), "ring"); };
        ui.set("marks", QVariantList{one});
        QTRY_VERIFY(first() && first()->scale() > 1);
        // The monitor changes while the ring closes in: it still gets there.
        left->resize(1921, 1080);
        QTRY_COMPARE(first()->scale(), 1.);
        QTRY_COMPARE(first()->parentItem()->opacity(), 1.);

        ui.set("marks", QVariantList{one, two});
        QTRY_VERIFY(first() && first()->parentItem()->opacity() > 0);
        QCOMPARE(first()->scale(), 1.);
        QCOMPARE(first()->parentItem()->opacity(), 1.);
        // The new one does come in.
        const auto *repeated = first()->parentItem()->parentItem();
        QList<QQuickItem *> rings;
        walk(repeated, [&](QQuickItem *ring) {
            if (ring->objectName() == "ring")
                rings << ring;
        });
        QCOMPARE(rings.size(), 2);
        QVERIFY(rings[1]->scale() > 1);
    }

    void marksComeInTheColorAskedFor() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        QVariantMap red = mark("box", QRect(500, 400, 40, 30), "Out"), green = mark("box", QRect(900, 700, 40, 30), "In"), plain = mark("box", QRect(200, 200, 40, 30), "This");
        red["color"] = "red";
        green["color"] = "green";
        ui.set("marks", QVariantList{red, green, plain});
        QList<QColor> inks;
        QTRY_VERIFY([&] {
            inks.clear();
            walk(left->contentItem(), [&](QQuickItem *one) {
                if (one->objectName() == "ring")
                    inks << one->parentItem()->property("ink").value<QColor>();
            });
            return inks.size() == 3;
        }());
        QVERIFY(inks[0].red() > 200 && inks[0].green() < 100);
        QVERIFY(inks[1].green() > 150 && inks[1].red() < 100);
        QCOMPARE(inks[2], ui.theme.accent());
        // A label is read on the colour it stands on.
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            QTest::qWait(400);
            left->grabWindow().save(path + "/marks.png");
        }
    }

    void labelsKeepToTheScreenAndApart() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        const QString words = "Press this one and wait until it is done";
        const QVariantList marks{
            mark("circle", QRect(0, 0, 40, 30), words, 1), mark("box", QRect(1880, 0, 40, 30), words, 2),
            mark("arrow", QRect(0, 1050, 40, 30), words, 3), mark("arrow", QRect(1880, 1050, 40, 30), words, 4),
            mark("box", QRect(800, 500, 100, 30), words, 5), mark("box", QRect(800, 545, 100, 30), words, 6),
            mark("circle", QRect(800, 590, 100, 30), words, 7), mark("arrow", QRect(940, 545, 60, 30), words, 8),
            mark("note", QRect(1900, 540, 0, 0), words)};
        ui.set("marks", marks);
        QTRY_VERIFY(left->isVisible());
        QList<QRectF> plates;
        QTRY_VERIFY([&] {
            plates.clear();
            walk(left->contentItem(), [&](QQuickItem *one) {
                if (one->objectName() == "plate")
                    plates << QRectF(one->position(), one->size());
            });
            return plates.size() == marks.size() && plates.last().x() > 0;
        }());
        const QRectF screen(0, 0, 1920, 1080);
        for (int i = 0; i < plates.size(); ++i) {
            QVERIFY2(screen.contains(plates[i]), qPrintable(QString("label %1 is off the screen").arg(i + 1)));
            for (int j = 0; j < plates.size(); ++j) {
                QVERIFY2(i == j || !plates[i].intersects(plates[j]), qPrintable(QString("labels %1 and %2").arg(i + 1).arg(j + 1)));
                const QVariantMap m = marks[j].toMap();
                const QRectF thing(m["x"].toReal(), m["y"].toReal(), m["width"].toReal(), m["height"].toReal());
                QVERIFY2(thing.isEmpty() || !plates[i].intersects(thing), qPrintable(QString("label %1 covers %2").arg(i + 1).arg(j + 1)));
            }
        }
    }

    void standingStillCostsNothing() {
        Ui ui;
        ui.set("marks", QVariantList{mark("arrow", QRect(500, 500, 80, 30), "Here", 1)});
        QVERIFY(ui.open());
        QTest::qWait(500);
        QSignalSpy panel(ui.panel(), &QQuickWindow::frameSwapped), overlay(ui.overlay("left"), &QQuickWindow::frameSwapped);
        QTest::qWait(700);
        QCOMPARE(panel.size(), 0);
        QCOMPARE(overlay.size(), 0);
        // And while it thinks, something moves.
        ui.assistant.become("thinking");
        QTest::qWait(400);
        QVERIFY(panel.size() > 5);
        ui.assistant.hide();
        QTest::qWait(100);
        panel.clear();
        QTest::qWait(300);
        QCOMPARE(panel.size(), 0);
    }

    void settingsByKeyboard() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        QObject *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QVERIFY(window->isVisible());

        QTest::keyClick(window, Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(window->property("section").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(ui.inSettings("privateApp"));
        // In a field it is only a question mark.
        ui.inSettings("privateApp")->forceActiveFocus();
        QTest::keyClick(window, '?');
        QVERIFY(!help->property("opened").toBool());
        QCOMPARE(ui.inSettings("privateApp")->property("text").toString(), QString("?"));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(ui.inSettings("section-privacy")->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(window->property("section").toInt(), 3);
        QVERIFY(ui.inSettings("section-history")->hasActiveFocus());

        // Closed, it is gone, and there again when asked for.
        QPointer<QQuickWindow> closing(window);
        // Only the press: there is no window left to let go of the key in.
        QTest::keyPress(window, Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!closing);
        QVERIFY(ui.openSettings());
        // Also when that is asked in the same breath.
        ui.settingsWindow()->close();
        emit ui.assistant.settingsRequested();
        QCoreApplication::sendPostedEvents();
        QCoreApplication::processEvents();
        QVERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
    }

    void theHelpFitsALowWindow() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(880, 360);
        QObject *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        auto *body = help->property("contentItem").value<QQuickItem *>();
        QVERIFY(body->clip());
        QVERIFY(body->mapRectToScene(QRectF(0, 0, body->width(), body->height())).bottom() < 360);
        const auto lowest = [&] {
            qreal bottom = 0;
            walk(body, [&](QQuickItem *one) {
                if (one->inherits("QQuickText"))
                    bottom = std::max(bottom, one->mapRectToItem(body, QRectF(0, 0, one->width(), one->height())).bottom());
            });
            return bottom;
        };
        QVERIFY(lowest() > body->height());
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(window, Qt::Key_Down);
        QVERIFY(lowest() <= body->height());
    }

    void nothingLeavesThePcBeforeItIsAgreedTo() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QCOMPARE(ui.providers.calls, QStringList{"refresh"});
        ui.providers.calls.clear();
        Ui::reach(ui.inSettings("header-chatgpt"));
        QTest::qWait(400);
        QVERIFY(!ui.inCard("chatgpt", "consent")->isVisible());
        Ui::reach(ui.inCard("chatgpt", "use"));
        QVERIFY(ui.inCard("chatgpt", "consent")->isVisible());
        QTRY_VERIFY(ui.inCard("chatgpt", "notNow")->hasActiveFocus());
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QVERIFY(!ui.settings.consented("chatgpt"));
        QCOMPARE(ui.settings.provider(), QString("ollama"));

        QTest::qWait(300);
        Ui::reach(ui.inCard("chatgpt", "use"));
        QTest::qWait(400);
        Ui::reach(ui.inCard("chatgpt", "agree"));
        QVERIFY(ui.settings.consented("chatgpt"));
        QCOMPARE(ui.providers.calls, QStringList{"choose chatgpt"});
        QCOMPARE(ui.inCard("chatgpt", "standing")->property("text").toString(), QString("In use"));
        QVERIFY(!ui.inCard("chatgpt", "consent")->isVisible());

        // Back, and to it again: once is enough. One on this PC never asks.
        Ui::reach(ui.inSettings("header-ollama"));
        QTest::qWait(500);
        Ui::reach(ui.inCard("ollama", "use"));
        QCOMPARE(ui.settings.provider(), QString("ollama"));
        // Chosen without agreeing, by hand in the file say, it asks as well.
        ui.settings.setConsented("chatgpt", false);
        ui.settings.setProvider("chatgpt");
        QCOMPARE(ui.inCard("chatgpt", "standing")->property("text").toString(), QString("Needs your OK"));
    }

    void warmingUpShowsNothing() {
        Ui ui;
        QSignalSpy shown(ui.panel(), &QWindow::visibleChanged);
        QMetaObject::invokeMethod(ui.panel(), "warmUp");
        QVERIFY(ui.panel()->isVisible());
        QVERIFY(ui.assistant.box.isEmpty());
        const QImage picture = ui.panel()->grabWindow();
        for (int y = 0; y < picture.height(); y += 3)
            for (int x = 0; x < picture.width(); x += 3)
                QCOMPARE(qAlpha(picture.pixel(x, y)), 0);
        QTRY_VERIFY(!ui.panel()->isVisible());
        QCOMPARE(shown.size(), 2);

        // Asked for in the middle of it, it is simply there.
        QMetaObject::invokeMethod(ui.panel(), "warmUp");
        QVERIFY(ui.open());
        QTest::qWait(100);
        QVERIFY(ui.panel()->isVisible() && !ui.assistant.box.isEmpty());
        QCOMPARE(ui.find("box")->opacity(), 1.);
    }

    void fastModeIsASwitchWhereThereIsOne() {
        Ui ui;
        ui.settings.setConsented("chatgpt", true);
        QVERIFY(ui.openSettings());
        QMetaObject::invokeMethod(ui.inSettings("header-chatgpt"), "clicked");
        QTest::qWait(400);
        ui.providers.calls.clear();
        QQuickItem *fast = ui.inCard("chatgpt", "fast");
        QVERIFY(fast->isVisible() && !fast->property("checked").toBool());
        Ui::reach(fast);
        QCOMPARE(ui.providers.calls, QStringList{"setFast chatgpt on"});
        QVERIFY(fast->property("checked").toBool());
        Ui::reach(fast);
        QVERIFY(!fast->property("checked").toBool());
        ui.providers.change("chatgpt", {{"canBeFast", false}});
        QTRY_VERIFY(!fast->isVisible());
        QVERIFY(!ui.inCard("ollama", "fast")->isVisible());
    }

    void speechLanguageAndRepair() {
        Ui ui;
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("speechLanguage"));
        QQuickItem *language = ui.inSettings("speechLanguage");
        QCOMPARE(language->property("text").toString(), QString("As set in Voxtype"));
        language->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QTest::qWait(100);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Down);
        // What a screen reader hears of it.
        QCOMPARE(QAccessible::queryAccessibleInterface(language)->role(), QAccessible::ComboBox);
        QAccessibleInterface *row = QAccessible::queryAccessibleInterface(ui.settingsWindow()->activeFocusItem());
        QCOMPARE(row->role(), QAccessible::ListItem);
        QCOMPARE(row->text(QAccessible::Name), QString("Dutch, Nederlands"));
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.settings.speechLanguage(), QString("nl"));
        QCOMPARE(language->property("text").toString(), QString("Dutch"));

        QVERIFY(!ui.inSettings("repair")->isVisible());
        ui.set("needsRepair", true);
        QTRY_VERIFY(ui.inSettings("repair")->isVisible());
        ui.taken();
        Ui::reach(item(ui.inSettings("repair"), "noticeButton"));
        QCOMPARE(ui.taken(), QStringList{"repair"});
    }

    void whatAnAiStillNeeds() {
        Ui ui;
        QVERIFY(ui.openSettings());
        auto open = [&](const QString &ai) {
            QMetaObject::invokeMethod(ui.inSettings("header-" + ai), "clicked");
            QTest::qWait(400);
            ui.providers.calls.clear();
        };
        open("anthropic");
        QQuickItem *key = ui.inCard("anthropic", "key");
        QCOMPARE(key->property("text").toString(), QString());
        QCOMPARE(key->property("echoMode").toInt(), 2);
        key->forceActiveFocus();
        Ui::type(ui.settingsWindow(), "made-up-key");
        // The list changing under it doesn't lose what is being typed.
        ui.providers.change("ollama", {{"status", "Busy"}});
        QCOMPARE(ui.inCard("anthropic", "key"), key);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.providers.calls, QStringList{"setKey anthropic made-up-key"});
        QCOMPARE(key->property("text").toString(), QString());
        // Saved, it still isn't shown.
        ui.providers.change("anthropic", {{"state", "ready"}, {"status", "Ready"}});
        QCOMPARE(key->property("text").toString(), QString());
        ui.providers.calls.clear();
        QTest::qWait(300);
        Ui::reach(ui.inCard("anthropic", "removeKey"));
        Ui::reach(ui.inCard("anthropic", "test"));
        QCOMPARE(ui.providers.calls, QStringList({"removeKey anthropic", "test anthropic"}));
        QVERIFY(!ui.inCard("anthropic", "test")->isEnabled());
        // A server of one's own may want a key too, and then there is a place for it.
        QVERIFY(ui.inCard("custom", "key")->property("echoMode").toInt() == 2);
        open("ollama");
        QVERIFY(!ui.inCard("ollama", "key")->isVisible());
        ui.providers.change("ollama", {{"state", "key"}, {"status", "This server wants a key"}});
        QTRY_VERIFY(ui.inCard("ollama", "key")->isVisible());
        ui.providers.change("ollama", {{"state", "ready"}, {"hasKey", true}});
        QTRY_VERIFY(ui.inCard("ollama", "removeKey")->isVisible());
        ui.providers.change("ollama", {{"hasKey", false}});
        QTRY_VERIFY(!ui.inCard("ollama", "removeKey")->isVisible());
        open("anthropic");
        emit ui.providers.tested("anthropic", false, "It can't see pictures.");
        QVERIFY(ui.inCard("anthropic", "test")->isEnabled());
        QVERIFY(ui.inCard("anthropic", "outcome")->isVisible());

        ui.providers.change("chatgpt", {{"state", "signin"}, {"status", "Not signed in"}});
        open("chatgpt");
        QCOMPARE(ui.inCard("chatgpt", "signIn")->property("text").toString(), QString("Continue with ChatGPT"));
        Ui::reach(ui.inCard("chatgpt", "signIn"));
        Ui::reach(ui.inCard("chatgpt", "signIn"));
        QCOMPARE(ui.providers.calls, QStringList({"signIn chatgpt", "cancelSignIn"}));

        // Codex signs in by itself: say how.
        open("codex");
        QVERIFY(!ui.inCard("codex", "signIn")->isVisible());
        QVERIFY(ui.inCard("codex", "command")->isVisible());
        Ui::reach(ui.inCard("codex", "copyCommand"));
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("codex login"));

        open("llamacpp");
        Ui::reach(ui.inCard("llamacpp", "lookAgain"));
        QQuickItem *address = ui.inCard("llamacpp", "address");
        address->forceActiveFocus();
        Ui::type(ui.settingsWindow(), "1/");
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(address->property("text").toString(), QString("http://localhost:80801"));
        // Leaving the field has nothing more to save.
        ui.inCard("llamacpp", "lookAgain")->forceActiveFocus();
        QCOMPARE(ui.providers.calls, QStringList({"refreshOne llamacpp", "setAddress llamacpp http://localhost:80801/"}));

        // One of thirty models, by its name.
        open("openrouter");
        ui.inCard("openrouter", "model")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QTest::qWait(100);
        Ui::type(ui.settingsWindow(), "model 27");
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.providers.calls, QStringList{"setModel openrouter house/model-27"});
        QCOMPARE(ui.inCard("openrouter", "model")->property("text").toString(), QString("Model 27"));
    }

    void theGeneralPage() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("view"));
        Ui::reach(ui.inSettings("choice-window"));
        QCOMPARE(ui.settings.view(), QString("window"));
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(ui.settings.view(), QString("screen"));
        QVERIFY(ui.inSettings("choice-screen")->property("checked").toBool());
        QVERIFY(!ui.inSettings("choice-window")->property("checked").toBool());
        Ui::reach(item(ui.inSettings("confirm"), "choice-always"));
        QCOMPARE(ui.settings.confirm(), QString("always"));
        Ui::reach(ui.inSettings("choice-calm"));
        QCOMPARE(ui.settings.speed(), QString("calm"));
        // Nothing is chosen for cookies until the user does.
        for (const char *choice : {"choice-refuse", "choice-accept", "choice-ask"})
            QVERIFY(!ui.inSettings(choice)->property("checked").toBool());
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            window->grabWindow().save(path + "/settings-general.png");
        QMetaObject::invokeMethod(ui.inSettings("choice-refuse"), "click");
        QCOMPARE(ui.settings.cookies(), QString("refuse"));
        QCOMPARE(ui.settings.talking(), QString("always"));
        QMetaObject::invokeMethod(ui.inSettings("choice-held"), "click");
        QCOMPARE(ui.settings.talking(), QString("held"));
        QVERIFY(ui.settings.speaks());
        QMetaObject::invokeMethod(ui.inSettings("speaks"), "click");
        QVERIFY(!ui.settings.speaks());
        QMetaObject::invokeMethod(ui.inSettings("barIcon"), "click");
        QVERIFY(ui.fakes.barIcon.shown);
        QVERIFY(ui.inSettings("choice-refuse")->property("checked").toBool());
        QMetaObject::invokeMethod(ui.inSettings("startAtLogin"), "click");
        QVERIFY(ui.settings.startAtLogin());
        ui.inSettings("instructions")->forceActiveFocus();
        Ui::type(window, "Be brief");
        QCOMPARE(ui.settings.instructions(), QString("Be brief"));

        ui.fakes.shortcut.taken = "SUPER + K";
        QTest::qWait(200);
        Ui::reach(ui.inSettings("changeShortcut"));
        QQuickItem *catcher = ui.inSettings("shortcutCatcher"), *problem = ui.inSettings("shortcutProblem");
        QTRY_VERIFY(catcher->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_K);
        QVERIFY(problem->property("text").toString().startsWith("Hold Super"));
        QTest::keyClick(window, Qt::Key_K, Qt::MetaModifier);
        QCOMPARE(problem->property("text").toString(), QString("The desktop already uses that one."));
        QVERIFY(catcher->isVisible());
        // Also one that means something in this window.
        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(ui.settings.shortcut(), QString("CTRL + ALT + W"));
        QVERIFY(!catcher->isVisible());
        QVERIFY(window->isVisible());
        Ui::reach(ui.inSettings("changeShortcut"));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!catcher->isVisible() && window->isVisible());
    }

    void aNewShortcutGivesTheKeyboardBack_data() {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("modifiers");
        QTest::addColumn<QString>("chosen");
        QTest::newRow("a letter") << int(Qt::Key_K) << int(Qt::MetaModifier) << "SUPER + K";
        // Letting go of these would press the button that gets the keyboard, or move on from it.
        QTest::newRow("the space bar") << int(Qt::Key_Space) << int(Qt::MetaModifier) << "SUPER + SPACE";
        QTest::newRow("Tab with Shift") << int(Qt::Key_Backtab) << int(Qt::MetaModifier | Qt::ShiftModifier) << "SUPER + SHIFT + TAB";
        QTest::newRow("Enter with the digits") << int(Qt::Key_Enter) << int(Qt::MetaModifier | Qt::KeypadModifier) << "SUPER + KP_ENTER";
        QTest::newRow("a digit on the keypad") << int(Qt::Key_5) << int(Qt::ControlModifier | Qt::AltModifier | Qt::KeypadModifier) << "CTRL + ALT + KP_5";
        QTest::newRow("a digit above the letters") << int(Qt::Key_5) << int(Qt::ControlModifier | Qt::AltModifier) << "CTRL + ALT + 5";
        QTest::newRow("what closes this window") << int(Qt::Key_W) << int(Qt::ControlModifier) << "CTRL + W";
        QTest::newRow("Escape") << int(Qt::Key_Escape) << 0 << "SUPER + ALT + O";
    }
    void aNewShortcutGivesTheKeyboardBack() {
        QFETCH(int, key);
        QFETCH(int, modifiers);
        QFETCH(QString, chosen);
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("changeShortcut"));
        QQuickItem *change = ui.inSettings("changeShortcut"), *catcher = ui.inSettings("shortcutCatcher");
        Ui::reach(change);
        QVERIFY(catcher->hasActiveFocus());
        QTest::keyPress(window, Qt::Key(key), Qt::KeyboardModifiers(modifiers));
        QCOMPARE(ui.settings.shortcut(), chosen);
        // Held a little long, it repeats.
        QKeyEvent again(QEvent::KeyPress, key, Qt::KeyboardModifiers(modifiers), QString(), true);
        QCoreApplication::sendEvent(window, &again);
        QTest::keyRelease(window, Qt::Key(key), Qt::KeyboardModifiers(modifiers));
        QVERIFY(change->hasActiveFocus() && !catcher->isVisible());
        QVERIFY(window->isVisible());

        QPointer<QQuickWindow> closing(window);
        QTest::keyPress(window, Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(ui.settings.shortcut(), chosen);
        QTRY_VERIFY(!closing);
    }

    void whatWasWrongWithAnotherShortcutGoes() {
        Ui ui;
        ui.fakes.shortcut.taken = "SUPER + K";
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("changeShortcut"));
        QQuickItem *problem = ui.inSettings("shortcutProblem");
        Ui::reach(ui.inSettings("changeShortcut"));
        for (const Qt::KeyboardModifiers held : {Qt::KeyboardModifiers(Qt::MetaModifier), Qt::KeyboardModifiers()}) {
            QTest::keyClick(window, Qt::Key_K, held);
            QVERIFY(problem->isVisible());
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY(!problem->isVisible());
            QTest::keyClick(window, Qt::Key_Return);
        }
        // What is wrong with the one in use stays.
        QTest::keyClick(window, Qt::Key_Escape);
        ui.settings.setShortcut("SUPER + K");
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_K, Qt::MetaModifier);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(problem->property("text").toString(), QString("The desktop already uses that one."));
        QVERIFY(problem->isVisible());
    }

    void overlaysStartOnTheirMonitor() {
        Ui ui;
        for (QWindow *window : QGuiApplication::topLevelWindows())
            if (window->objectName() == "overlay")
                QCOMPARE(window->position(), window->screen()->geometry().topLeft());
    }

    void thePanelMakesRoomForAMark() {
        Ui ui;
        QQuickWindow *panel = ui.panel();
        ui.fakes.assistant.become("thinking");
        QTRY_VERIFY(panel->isVisible());
        const QRect screen = panel->screen()->geometry();
        const auto mark = [&](int y) {
            ui.fakes.assistant.marks = {QVariantMap{{"x", screen.center().x() - 20}, {"y", y}, {"width", 40}, {"height", 20}, {"label", "Here"}}};
            emit ui.fakes.assistant.marksChanged();
        };
        mark(screen.center().y());
        QVERIFY(!panel->property("low").toBool());
        mark(screen.y() + 60);
        QVERIFY(panel->property("low").toBool() && panel->isVisible());
        ui.fakes.assistant.become("hidden");
        ui.fakes.assistant.become("thinking");
        QVERIFY(!panel->property("low").toBool());
        // A note has a place and no size.
        ui.set("marks", QVariantList{::mark("note", QRect(screen.center().x(), screen.y() + 60, 0, 0), "Look here")});
        QVERIFY(panel->property("low").toBool());
        QTRY_VERIFY(!ui.fakes.assistant.box.isEmpty());
        QVERIFY2(ui.fakes.assistant.box.y() > screen.center().y(), qPrintable(QString::number(ui.fakes.assistant.box.y())));
        ui.fakes.assistant.become("done");
        QVERIFY(panel->property("low").toBool());
        ui.fakes.assistant.become("hidden");
        ui.fakes.assistant.marks.clear();
        emit ui.fakes.assistant.marksChanged();
        ui.fakes.assistant.become("ready");
        QVERIFY(!panel->property("low").toBool());
    }

    void learnedNamesCanBeForgotten() {
        Ui ui;
        for (const char *name : {"the notes", "de rekenmachine", "mail"})
            ui.fakes.learned.learn(name, QString("org.example.%1.desktop").arg(QString(name).section(' ', -1)));
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 2);
        QTRY_VERIFY(ui.inSettings("learnedNames") && ui.inSettings("learnedNames")->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("remove-the notes"), "clicked");
        QVERIFY(ui.fakes.learned.find("the notes").isEmpty());
        QCOMPARE(ui.fakes.learned.names().size(), 2);
        QMetaObject::invokeMethod(ui.inSettings("forgetNames"), "clicked");
        QVERIFY(ui.fakes.learned.names().isEmpty());
        QTRY_VERIFY(!ui.inSettings("learnedNames")->isVisible() && !ui.inSettings("forgetNames")->isVisible());
        // One that isn't sure enough to be used is there all the same.
        QVERIFY(!ui.fakes.learned.learn("the tracker", "https://tracker.example.org/"));
        QTRY_VERIFY(ui.inSettings("forgetNames")->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("forgetNames"), "clicked");
        QVERIFY(!ui.fakes.learned.any());
        QMetaObject::invokeMethod(ui.inSettings("learns"), "click");
        QVERIFY(!ui.settings.learns());
    }

    void privacyAndHistory() {
        Ui ui;
        ui.fakes.history.fill();
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 2);
        QTRY_VERIFY(ui.inSettings("privateApp"));
        ui.inSettings("privateApp")->forceActiveFocus();
        const qsizetype before = ui.settings.privateApps().size();
        Ui::type(window, "org.example.Diary");
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(ui.settings.privateApps().size(), before + 1);
        // Once is enough, however it is written.
        Ui::type(window, "org.example.diary");
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(ui.settings.privateApps().size(), before + 1);
        QMetaObject::invokeMethod(ui.inSettings("remove-org.example.Diary"), "clicked");
        QVERIFY(!ui.settings.privateApps().contains("org.example.Diary"));
        QMetaObject::invokeMethod(ui.inSettings("keepLog"), "click");
        QVERIFY(!ui.settings.keepLog());

        window->setProperty("section", 3);
        QTRY_VERIFY(ui.inSettings("historyList"));
        // Ten entries and two days, and a request before what came of it.
        QCOMPARE(ui.inSettings("historyList")->property("count").toInt(), 12);
        const QVariantList lines = ui.inSettings("page")->property("item").value<QObject *>()->property("lines").value<QJSValue>().toVariant().toList();
        QCOMPARE(lines[1].toMap()["entry"].toMap()["kind"].toString(), QString("request"));
        QCOMPARE(lines[5].toMap()["entry"].toMap()["kind"].toString(), QString("answer"));
        Ui::reach(ui.inSettings("clearHistory"));
        QCOMPARE(ui.fakes.history.entries.size(), 10);
        QVERIFY(ui.inSettings("keepHistory")->hasActiveFocus());
        QTest::qWait(50);
        Ui::reach(ui.inSettings("clearHistory"));
        QCOMPARE(ui.fakes.history.entries.size(), 0);
        QVERIFY(ui.inSettings("noHistory")->isVisible());
        QVERIFY(window->activeFocusItem()->isVisible());

        emit ui.settings.saveFailed("No space left");
        QVERIFY(ui.inSettings("trouble")->isVisible());
    }

    void longWordsFit() {
        Longer longer;
        QCoreApplication::installTranslator(&longer);
        // What is somebody's own text may be cut short; what Omargo says may not.
        const QStringList cut{"request", "line", "hint", "ai", "standing"};
        QStringList clipped;
        auto check = [&](QQuickWindow *window, const QString &where) {
            QTest::qWait(250);
            walk(window->contentItem(), [&](QQuickItem *one) {
                if (!one->inherits("QQuickText") || cut.contains(one->objectName()))
                    return;
                const bool over = one->property("truncated").toBool() || one->property("contentWidth").toReal() > one->width() + 1;
                const QRectF at = one->mapRectToScene(QRectF(0, 0, one->width(), 1));
                if (over || at.left() < 0 || at.right() > window->width() + 1)
                    clipped << where + ": " + one->property("text").toString();
            });
        };
        for (const Qt::LayoutDirection direction : {Qt::LeftToRight, Qt::RightToLeft}) {
            Ui ui;
            QGuiApplication::setLayoutDirection(direction);
            ui.set("confirmation", QVariantMap{{"title", "Send this message?"}, {"detail", "To print@example.org"}, {"kind", "credentials"}, {"seconds", 30}});
            ui.set("problem", QVariantMap{{"message", "That didn't work."}, {"action", "settings"}});
            for (const QString state : {"ready", "listening", "transcribing", "thinking", "acting", "confirming", "paused", "done", "problem"}) {
                QVERIFY(ui.open(state));
                check(ui.panel(), state);
            }
            ui.assistant.hide();
            QVERIFY(ui.openSettings());
            for (const int width : {880, 460}) {
                ui.settingsWindow()->resize(width, 700);
                for (int section = 0; section < 4; ++section) {
                    ui.settingsWindow()->setProperty("section", section);
                    check(ui.settingsWindow(), QString("settings %1 at %2").arg(section).arg(width));
                }
            }
        }
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
        QCoreApplication::removeTranslator(&longer);
        QVERIFY2(clipped.isEmpty(), qPrintable(clipped.join('\n')));
    }

    void everyThemeCanBeRead_data() {
        QTest::addColumn<QString>("accent");
        QTest::addColumn<QString>("background");
        QTest::addColumn<QString>("foreground");
        // The hard ones: an accent close to the background, or little contrast at all.
        QTest::newRow("dark") << "#7aa2f7" << "#1a1b26" << "#a9b1d6";
        QTest::newRow("light") << "#1e66f5" << "#eff1f5" << "#4c4f69";
        QTest::newRow("pale accent on paper") << "#56949f" << "#faf4ed" << "#575279";
        QTest::newRow("olive on grey") << "#78824b" << "#222222" << "#c2c2b0";
        QTest::newRow("grey on white") << "#6e6e6e" << "#ffffff" << "#000000";
        QTest::newRow("grey on black") << "#798186" << "#101315" << "#cacccc";
        QTest::newRow("faint") << "#505050" << "#404040" << "#8a8a8a";
        // And the ones that are here, on an Omarchy PC.
        const QDir themes("/usr/share/omarchy/themes");
        for (const QString &name : themes.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile file(themes.filePath(name + "/colors.toml"));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const QString colors = QString::fromUtf8(file.readAll());
            auto colour = [&](const QString &key) {
                static const QString pattern = "^%1\\s*=\\s*\"(#[0-9a-fA-F]{6})\"";
                return QRegularExpression(pattern.arg(key), QRegularExpression::MultilineOption).match(colors).captured(1);
            };
            if (!colour("accent").isEmpty() && !colour("background").isEmpty() && !colour("foreground").isEmpty())
                QTest::newRow(qPrintable(name)) << colour("accent") << colour("background") << colour("foreground");
        }
    }

    void everyThemeCanBeRead() {
        QFETCH(QString, accent);
        QFETCH(QString, background);
        QFETCH(QString, foreground);
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.filePath("theme/colors.toml"), QString("accent = \"%1\"\nbackground = \"%2\"\nforeground = \"%3\"\n")
                                                              .arg(accent, background, foreground).toUtf8()));
        Theme theme(dir.path());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nQtObject {\n"
                          "property color text: Look.text; property color quiet: Look.quiet; property color accent: Look.accentText\n"
                          "property color surface: Look.surface; property color raised: Look.raised; property color hovered: Look.hovered\n"
                          "property color accentHovered: Look.accentHovered; property color accentPressed: Look.accentPressed\n"
                          "}", QUrl("qrc:/Probe.qml"));
        std::unique_ptr<QObject> probe(component.create());
        QVERIFY2(probe != nullptr, qPrintable(component.errorString()));
        auto colour = [&](const char *name) { return probe->property(name).value<QColor>(); };
        for (const char *ink : {"text", "quiet"})
            for (const char *paper : {"surface", "raised", "hovered"})
                QVERIFY2(contrast(colour(ink), colour(paper)) >= 4.5,
                         qPrintable(QString("%1 on %2: %3").arg(ink, paper).arg(contrast(colour(ink), colour(paper)))));
        QVERIFY(contrast(colour("accent"), colour("surface")) >= 4.5);
        for (const QColor &ground : {theme.accent(), colour("accentHovered"), colour("accentPressed")})
            QVERIFY(contrast(theme.accentForeground(), ground) >= 4.5);
        QVERIFY(contrast(theme.accent(), colour("accentPressed")) > 1.05);
    }

    void aModelIsNamedWhereThereIsNoList() {
        Ui ui("custom");
        QVERIFY(ui.openSettings());
        ui.providers.change("custom", {{"address", "http://localhost:8000/v1"}, {"state", "model"}, {"byName", true}});
        QQuickItem *name = ui.inCard("custom", "modelName");
        QVERIFY(name && name->isVisible());
        QVERIFY(!ui.inCard("custom", "model")->isVisible());
        ui.providers.calls.clear();
        Ui::reach(name);
        Ui::type(ui.settingsWindow(), "some-vl ");
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        ui.providers.change("custom", {{"state", "ready"}});
        // Leaving the field has nothing more to save, and it stays for a slip in the name.
        ui.inCard("custom", "test")->forceActiveFocus();
        QCOMPARE(ui.providers.calls, QStringList{"setModel custom some-vl"});
        QVERIFY(name->isVisible());
        QCOMPARE(name->property("text").toString(), QString("some-vl"));
        ui.providers.change("custom", {{"byName", false}});
        QVERIFY(!name->isVisible());
    }

    void saysWhereWhatIsSaidGoes() {
        // With an AI that hears, and nothing here that writes down what is said.
        Ui ui("codex");
        ui.fakes.voice.available = ui.fakes.voice.writes = false;
        ui.providers.change("codex", {{"state", "ready"}, {"hears", true}});
        QVERIFY(ui.openSettings());
        QVERIFY(ui.inCard("codex", "saying")->property("words").toString().contains("the sound of it"));
        QMetaObject::invokeMethod(ui.inSettings("header-anthropic"), "clicked");
        QVERIFY(ui.inCard("anthropic", "saying")->property("words").toString().contains("on this PC first"));
        // Voices and the icon can have come since.
        QCOMPARE(ui.fakes.speaker.looked, 1);
        QCOMPARE(ui.fakes.barIcon.refreshed, 1);

        QTest::keyClick(ui.settingsWindow(), Qt::Key_Tab, Qt::ControlModifier);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(ui.inSettings("hearing"));
        QVERIFY(ui.inSettings("hearing")->isVisible());
        const auto about = [&] {
            for (QQuickItem *item = ui.inSettings("hearing"); item; item = item->parentItem())
                if (item->property("about").isValid())
                    return item->property("about").toString();
            return QString();
        };
        QVERIFY(about().startsWith("Codex gets the sound"));
        ui.settings.setHearing("here");
        QVERIFY(about().startsWith("This needs Voxtype"));
    }

    void whatNoLongerWorksCanStillBeTakenAway() {
        Ui ui("anthropic");
        QVERIFY(ui.openSettings());
        ui.settings.setConsented("anthropic", true);
        for (const char *state : {"key", "missing", "model"}) {
            ui.providers.change("anthropic", {{"state", state}, {"hasKey", true}});
            QVERIFY(ui.inCard("anthropic", "removeKey")->isVisible());
            QVERIFY(!ui.inCard("anthropic", "test")->isVisible());
        }
        ui.providers.change("anthropic", {{"state", "key"}, {"hasKey", false}});
        QVERIFY(!ui.inCard("anthropic", "removeKey")->isVisible());

        QMetaObject::invokeMethod(ui.inSettings("header-chatgpt"), "clicked");
        ui.providers.change("chatgpt", {{"state", "signin"}});
        QVERIFY(ui.inCard("chatgpt", "signIn")->isVisible());
        QVERIFY(ui.inCard("chatgpt", "signOut")->isVisible());
        ui.providers.change("chatgpt", {{"account", ""}});
        QVERIFY(!ui.inCard("chatgpt", "signOut")->isVisible());
    }

    void aSlipInTheAddressNeedsNoYes() {
        Ui ui("custom");
        QVERIFY(ui.openSettings());
        ui.providers.change("custom", {{"address", "http://192.168.1.2:8000/v1"}, {"state", "ready"}, {"leavesPc", true}});
        QVERIFY(ui.inCard("custom", "consent")->isVisible());
        QVERIFY(!ui.inCard("custom", "test")->isVisible());
        QVERIFY(!ui.inCard("custom", "key")->isVisible());
        QQuickItem *address = ui.inCard("custom", "address");
        QVERIFY(address->isVisible());
        QCOMPARE(QAccessible::queryAccessibleInterface(address)->text(QAccessible::Name), QString("Address of the server"));
        ui.providers.calls.clear();
        Ui::reach(address);
        QMetaObject::invokeMethod(address, "clear");
        Ui::type(ui.settingsWindow(), "http://192.168.1.20:8000/v1");
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.providers.calls, QStringList{"setAddress custom http://192.168.1.20:8000/v1"});
        QVERIFY(!ui.settings.consented("custom"));
    }

    void anEmptyAddressGoesBackToThisPc() {
        Ui ui("ollama");
        QVERIFY(ui.openSettings());
        ui.providers.change("ollama", {{"address", "http://10.0.0.5:11434"}, {"state", "ready"}});
        QQuickItem *address = ui.inCard("ollama", "address");
        QVERIFY(address);
        ui.providers.calls.clear();
        Ui::reach(address);
        QMetaObject::invokeMethod(address, "clear");
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.providers.calls, QStringList{"setAddress ollama "});
        // Once is enough.
        ui.inSettings("header-ollama")->forceActiveFocus();
        QCOMPARE(ui.providers.calls.size(), 1);
    }

    void theOldAddressCanBeTypedAgain() {
        Ui ui("custom");
        QVERIFY(ui.openSettings());
        const QString old = "http://localhost:8000/v1";
        ui.providers.change("custom", {{"address", old}, {"state", "ready"}});
        QQuickItem *address = ui.inCard("custom", "address");
        ui.providers.calls.clear();
        // The real one keeps the address when what was typed is none.
        ui.providers.keepsAddress = true;
        for (const QString &typed : {QString("local host"), old}) {
            Ui::reach(address);
            QMetaObject::invokeMethod(address, "clear");
            Ui::type(ui.settingsWindow(), typed);
            QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
            ui.providers.change("custom", {{"state", "missing"}});
        }
        QCOMPARE(ui.providers.calls, QStringList({"setAddress custom local host", "setAddress custom " + old}));
    }

    void whatASignInSaidGoesWithIt() {
        Ui ui("chatgpt");
        QVERIFY(ui.openSettings());
        ui.settings.setConsented("chatgpt", true);
        ui.providers.change("chatgpt", {{"state", "ready"}, {"account", "sam@example.com"}});
        emit ui.providers.signInFinished("chatgpt", true, made("You're signed in."));
        QTRY_VERIFY(ui.inCard("chatgpt", "outcome")->isVisible());
        QMetaObject::invokeMethod(ui.inCard("chatgpt", "signOut"), "clicked");
        QVERIFY(!ui.inCard("chatgpt", "outcome")->isVisible());

        QMetaObject::invokeMethod(ui.inSettings("header-anthropic"), "clicked");
        ui.settings.setConsented("anthropic", true);
        ui.providers.change("anthropic", {{"state", "ready"}, {"hasKey", true}});
        emit ui.providers.tested("anthropic", true, made("It works."));
        QTRY_VERIFY(ui.inCard("anthropic", "outcome")->isVisible());
        QMetaObject::invokeMethod(ui.inCard("anthropic", "removeKey"), "clicked");
        QVERIFY(!ui.inCard("anthropic", "outcome")->isVisible());
    }

    void theAddressFieldSaysWhichServerIsInUse() {
        Ui ui("custom");
        QVERIFY(ui.openSettings());
        const QString inUse = "http://localhost:8000/v1";
        ui.providers.change("custom", {{"address", inUse}, {"state", "ready"}});
        QQuickItem *address = ui.inCard("custom", "address"), *key = ui.inCard("custom", "key");
        // Another way to write the same one.
        Ui::reach(address);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_End);
        Ui::type(ui.settingsWindow(), "/");
        key->forceActiveFocus();
        QCOMPARE(address->property("text").toString(), inUse);
        // While there is no server to use, it is what the message is about.
        ui.providers.change("custom", {{"state", "missing"}});
        address->forceActiveFocus();
        QTest::keyClick(ui.settingsWindow(), Qt::Key_End);
        Ui::type(ui.settingsWindow(), "/");
        key->forceActiveFocus();
        QCOMPARE(address->property("text").toString(), inUse + '/');
        ui.providers.change("custom", {{"state", "ready"}});
        QCOMPARE(address->property("text").toString(), inUse);
    }
};

// Two monitors side by side, which the offscreen platform makes from a file.
int main(int argc, char *argv[]) {
    QTemporaryDir dir;
    auto screen = [](const char *name, int x) {
        return QJsonObject{{"name", name}, {"x", x}, {"y", 0}, {"width", 1920}, {"height", 1080},
                           {"logicalDpi", 96}, {"logicalBaseDpi", 96}, {"dpr", 1}};
    };
    write(dir.filePath("screens.json"), QJsonDocument(QJsonObject{{"screens", QJsonArray{screen("left", 0), screen("right", 1920)}}}).toJson());
    qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + dir.filePath("screens.json").toUtf8());
    // The compositor the tests may be run under is none of their business.
    qunsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    UiTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "moc_ui_fakes.cpp"
#include "ui_tests.moc"
