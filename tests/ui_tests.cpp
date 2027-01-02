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
#include <QPainter>
#include <QPointer>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScreen>
#include <QStyleHints>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QtTest>
#include <cmath>
#include <LayerShellQt/Window>

#include "panelwindow.h"
#include "theme.h"
#include "way.h"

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

// The colors of another theme, to look at pictures in: OMARGO_TEST_THEME is its folder.
QString withTheme(const QString &home) {
    if (const QString from = qEnvironmentVariable("OMARGO_TEST_THEME"); !from.isEmpty())
        QFile::link(from, home + "/theme");
    return home;
}

// The whole of it, with made-up parts behind it.
struct Ui {
    QTemporaryDir home;
    Theme theme{withTheme(home.path())};
    Fakes fakes;
    QQmlApplicationEngine engine;
    FakeAssistant &assistant = fakes.assistant;
    FakeProviders &providers = fakes.providers;
    Settings &settings = fakes.settings;

    explicit Ui(const QString &provider = "ollama", const QString &file = {}) : fakes(file.isEmpty() ? home.filePath("settings.json") : file) {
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
    // As main.cpp does it at the first start.
    void openWelcome() { QVERIFY(QMetaObject::invokeMethod(engine.rootObjects().constFirst(), "openWelcome")); }
    // On the page with the AIs: this one, in its group, and also what is folded away under it.
    void look(const QString &ai, bool unfolded = false) {
        QMetaObject::invokeMethod(inSettings("header-" + ai), "clicked");
        QQuickItem *fold = inCard(ai, "fold");
        if (unfolded && !fold->property("open").toBool())
            QMetaObject::invokeMethod(fold, "clicked");
        QTest::qWait(100);
    }
    QString standing(const QString &ai) const { return item(inSettings("header-" + ai), "standing")->property("text").toString(); }
    static QPoint middle(const QQuickItem *of) { return of->mapToScene(QPointF(of->width() / 2, of->height() / 2)).toPoint(); }
    static void click(QQuickItem *on) {
        // The page may still be on its way to it.
        const bool there = QTest::qWaitFor([&] { return on->isVisible() && QRect({}, on->window()->size()).contains(middle(on)); });
        const QPoint at = middle(on);
        if (!there)
            QTest::qFail(qPrintable(on->objectName() + " isn't there to click on"), __FILE__, __LINE__);
        QTest::mouseClick(on->window(), Qt::LeftButton, {}, at);
    }
    // On a page that scrolls: the page follows the keyboard, once it has
    // taken the shape it is getting.
    static void reach(QQuickItem *on) {
        standsStill(on);
        on->forceActiveFocus();
        standsStill(on);
        click(on);
    }
    // For a while, for on a slow machine a single picture can take a quarter of a second.
    static void standsStill(const QQuickItem *one) {
        QPoint at = middle(one);
        for (int same = 0, waited = 0; same < 5 && waited < 100; ++waited) {
            QTest::qWait(50);
            same = middle(one) == at ? same + 1 : 0;
            at = middle(one);
        }
    }
    // Fields take what is typed as an input method or a keyboard would send it.
    static void type(QQuickWindow *into, const QString &text) {
        for (const QChar c : text)
            QTest::keyClick(into, c.toLatin1());
    }
    QStringList taken() { return std::exchange(assistant.calls, {}); }
};

// ---- The strip under the desktop's bar ----

// The one that shows, if there is one: the field has a hidden gear and microphone of its own.
QQuickItem *onStrip(const Ui &ui, const QString &name) {
    const QQuickItem *strip = item(ui.panel()->contentItem(), "strip");
    QQuickItem *found = nullptr;
    walk(strip, [&](QQuickItem *one) { found = !found && one->objectName() == name ? one : found; });
    return found ? found : item(strip, name);
}
bool stripShows(const Ui &ui, const QString &name) { return onStrip(ui, name) && onStrip(ui, name)->isVisible(); }
QString stripSays(const Ui &ui, const QString &name) { return onStrip(ui, name)->property("text").toString(); }

LayerShellQt::Window *layerOf(QWindow *window) { return LayerShellQt::Window::get(window); }
QVariantMap yesOrNo(const QString &title, const QString &detail, int seconds = 30) {
    return {{"title", title}, {"detail", detail}, {"kind", "delete"}, {"yes", "Delete"}, {"seconds", seconds}};
}

// As much of Hyprland as the panel asks: where its surfaces are.
struct Compositor {
    QTemporaryDir dir;
    QLocalServer server;
    QByteArray layers = "{}";
    int asked = 0;
    const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");

    Compositor() {
        QDir(dir.path()).mkpath("hypr/pretend");
        server.listen(dir.filePath("hypr/pretend/.socket.sock"));
        QObject::connect(&server, &QLocalServer::newConnection, &server, [this] {
            QLocalSocket *client = server.nextPendingConnection();
            QObject::connect(client, &QLocalSocket::readyRead, client, [this, client] {
                client->readAll();
                ++asked;
                client->write(layers);
                client->disconnectFromServer();
            });
        });
        qputenv("XDG_RUNTIME_DIR", dir.path().toUtf8());
        qputenv("HYPRLAND_INSTANCE_SIGNATURE", "pretend");
    }
    ~Compositor() {
        qputenv("XDG_RUNTIME_DIR", runtime);
        qunsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    }
    void put(const QString &scope, const QRect &at) {
        const QJsonObject layer{{"namespace", scope}, {"pid", QCoreApplication::applicationPid()}, {"x", at.x()}, {"y", at.y()}, {"w", at.width()}, {"h", at.height()}};
        layers = QJsonDocument(QJsonObject{{"left", QJsonObject{{"levels", QJsonObject{{"3", QJsonArray{layer}}}}}}}).toJson();
    }
};

// Everything it can show, each as it comes from the one before.
struct Scene {
    QString name, state;
    std::function<void(Ui &)> set;
};
QList<Scene> scenes() {
    const QVariantMap question{{"title", "Send this message?"}, {"detail", "To print@example.org"}, {"kind", "send"}, {"seconds", 30}};
    return {
        {"ready", "ready", [](Ui &) {}},
        {"typing", "ready", [](Ui &ui) { onStrip(ui, "field")->setProperty("text", "Send Alex the sales report"); }},
        {"typing more", "ready", [](Ui &ui) { onStrip(ui, "field")->setProperty("text", "Send Alex the sales report\nand the one of last year\nand say hello"); }},
        {"marks", "ready", [](Ui &ui) {
             onStrip(ui, "field")->setProperty("text", "");
             ui.set("marks", QVariantList{mark("box", QRect(10, 600, 50, 50), "Here")});
             ui.set("awaited", "“Export complete”");
         }},
        {"listening", "hearing", [](Ui &ui) {
             ui.set("marks", QVariantList());
             ui.set("awaited", QString());
             ui.assistant.listening = true;
             emit ui.assistant.listeningChanged();
             ui.fakes.voice.setProperty("speaking", true);
             for (int i = 0; i < 30; ++i)
                 ui.fakes.voice.hear(.05 + .5 * (i * 7 % 11) / 11);
         }},
        {"name first", "hearing", [](Ui &ui) {
             ui.fakes.voice.setProperty("speaking", false);
             ui.set("nameFirst", true);
             emit ui.assistant.stateChanged();
         }},
        {"muted", "hearing", [](Ui &ui) { ui.fakes.voice.setProperty("obstacle", "muted"); }},
        {"held", "listening", [](Ui &ui) {
             ui.fakes.voice.setProperty("obstacle", "");
             ui.set("nameFirst", false);
             emit ui.assistant.stateChanged();
             for (int i = 0; i < 30; ++i)
                 ui.fakes.voice.hear(.05 + .5 * (i * 7 % 11) / 11);
         }},
        {"writing down", "transcribing", [](Ui &) {}},
        {"thinking", "thinking", [](Ui &ui) { ui.set("request", "Send Alex the sales report of the first quarter"); }},
        {"acting", "acting", [](Ui &ui) {
             ui.set("step", "Fill in the subject");
             ui.set("stepCount", 2);
             ui.assistant.expect({"Type the message", "Click “Send”"});
         }},
        {"slow", "acting", [](Ui &ui) { ui.set("slow", true); }},
        {"adding", "acting", [](Ui &ui) {
             ui.set("slow", false);
             Ui::click(onStrip(ui, "more"));
         }},
        // The mouse was moved while they were writing, and the keyboard is still here.
        {"adding, paused", "paused", [](Ui &ui) { ui.panel()->setProperty("adding", true); }},
        {"paused", "paused", [](Ui &ui) {
             ui.assistant.become("acting");
             ui.panel()->setProperty("adding", false);
             ui.assistant.become("paused");
         }},
        {"waits for Hyprland", "paused", [](Ui &ui) { ui.set("waitsFor", "Omargo can't tell when you press Escape or use the mouse, so it touches nothing."); }},
        {"misses its name", "paused", [](Ui &ui) {
             ui.set("waitsFor", "");
             ui.set("missesName", true);
             emit ui.assistant.stateChanged();
         }},
        {"asking", "confirming", [question](Ui &ui) {
             ui.set("missesName", false);
             ui.set("confirmation", question);
         }},
        {"asking more", "confirming", [question](Ui &ui) {
             QVariantMap longer = question;
             longer["detail"] = "To print@example.org\n\nHello,\n\nThe posters can be collected on Friday, after ten in the morning. " + QString("And there is more to say. ").repeated(12);
             ui.set("confirmation", longer);
         }},
        {"answering", "thinking", [](Ui &ui) {
             ui.set("step", QString());
             ui.set("stepCount", 0);
             ui.set("answer", "It is under **Look**, in");
         }},
        {"short answer", "done", [](Ui &ui) { ui.set("answer", "The calculator is open."); }},
        {"long answer", "done", [](Ui &ui) {
             ui.set("answer", "It is under **Look**, in [the manual](https://example.org/look):\n\n1. Open Settings\n2. Choose *Look*\n3. Turn on dark mode\n\n"
                              "It takes effect at once, for every app that follows the theme of the desktop. An app that doesn't has a setting of its own.");
         }},
        {"problem", "problem", [](Ui &ui) { ui.set("problem", QVariantMap{{"message", "Ollama isn't running."}, {"action", "retry"}}); }},
        {"long problem", "problem", [](Ui &ui) {
             ui.set("problem", QVariantMap{{"message", "Ollama answered with an error that Omargo doesn't know. " + QString("This is what it said about that. ").repeated(6)}, {"action", "settings"}});
         }},
        {"logged", "acting", [](Ui &ui) {
             ui.fakes.debugLog.setProperty("path", "/nowhere/omargo-debug-1.log");
             ui.fakes.debugLog.setProperty("on", true);
             ui.set("step", "Fill in the subject");
             ui.set("stepCount", 2);
         }},
        {"ready and logged", "ready", [](Ui &) {}},
    };
}
void playScene(Ui &ui, const Scene &scene, int width) {
    ui.assistant.become(scene.state);
    QVERIFY(QTest::qWaitForWindowExposed(ui.panel()));
    ui.panel()->setWidth(width);
    scene.set(ui);
    ui.panel()->setWidth(width);
    // New words get their place with the next picture, and a busy PC is late with it.
    QSignalSpy drawn(ui.panel(), &QQuickWindow::frameSwapped);
    ui.panel()->update();
    QTRY_VERIFY(!drawn.isEmpty());
    QTest::qWait(40);
}

// To look at, one under the other.
QImage pictureOf(const Ui &ui) {
    return qEnvironmentVariableIsEmpty("OMARGO_TEST_PICTURES") ? QImage() : ui.panel()->grabWindow().convertToFormat(QImage::Format_ARGB32_Premultiplied);
}
void saveSheet(const QList<QImage> &pictures, const QString &name) {
    const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES");
    if (path.isEmpty())
        return;
    int height = 0, y = 0;
    for (const QImage &one : pictures)
        height += one.height() + 12;
    QImage sheet(pictures.first().width(), height, QImage::Format_ARGB32_Premultiplied);
    sheet.fill(QColor("#7f8c99"));
    QPainter painter(&sheet);
    for (const QImage &one : pictures) {
        painter.drawImage(0, y, one);
        y += one.height() + 12;
    }
    painter.end();
    sheet.save(QString("%1/%2.png").arg(path, name));
}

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
        // "Close this window": only when it is this one.
        emit ui.assistant.ownWindowDone("Something else");
        QTest::qWait(50);
        QVERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
        emit ui.assistant.ownWindowDone(ui.settingsWindow()->title());
        QTRY_VERIFY(!ui.settingsWindow());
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
        ui.fakes.voice.setProperty("obstacle", "gone");
        QCOMPARE(ui.text("listens"), QString("No microphone. Is it connected?"));
        ui.fakes.voice.setProperty("obstacle", "");
        // Whatever else is said moves nothing.
        ui.assistant.nameFirst = true;
        emit ui.assistant.stateChanged();
        ui.fakes.voice.setProperty("speaking", true);
        QCOMPARE(ui.text("listens"), QString("Say “Omargo” first"));
        QVERIFY(ui.shows("listens"));
        ui.fakes.voice.setProperty("speaking", false);
        ui.assistant.nameFirst = false;
        emit ui.assistant.stateChanged();
        QCOMPARE(ui.text("listens"), QString("Listening. Just say it."));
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
        // Right after the start, with an AI that takes its time.
        ui.set("step", "Waiting for Codex");
        QCOMPARE(ui.text("line"), QString("Waiting for Codex"));
        ui.set("step", QString());
        ui.set("slow", true);
        QCOMPARE(ui.text("line"), QString("Still thinking…"));

        ui.set("step", "Click “Save”");
        ui.set("stepCount", 1);
        QCOMPARE(ui.text("line"), QString("Still looking at the screen…"));
        ui.set("slow", false);
        QCOMPARE(ui.text("line"), QString("Looking at the screen…"));
        ui.set("slow", true);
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
        QCOMPARE(ui.text("line"), QString("You used the mouse or keyboard"));
        QTRY_VERIFY(ui.shows("resume"));
        // Something was said that didn't count, and why it did not.
        ui.assistant.missesName = true;
        emit ui.assistant.stateChanged();
        QCOMPARE(ui.text("request"), QString("Say “Omargo, go on” to continue"));
        ui.assistant.missesName = false;
        ui.assistant.toldToWait = true;
        emit ui.assistant.stateChanged();
        QCOMPARE(ui.text("line"), QString("Waiting for you"));
        QVERIFY(!ui.text("request").contains("Omargo"));
        // Or it isn't them that it waits for.
        ui.assistant.waitsFor = "Your desktop doesn't answer right now.";
        emit ui.assistant.stateChanged();
        QCOMPARE(ui.text("line"), QString("Your desktop doesn't answer right now."));
        ui.assistant.waitsFor = "Omargo can't tell when you press Escape or use the mouse, so it touches nothing.";
        emit ui.assistant.stateChanged();
        QTRY_VERIFY(!ui.find("line")->property("truncated").toBool());
        QTest::qWait(200);
        Ui::click(ui.find("resume"));
        Ui::click(ui.find("stop"));
        QCOMPARE(ui.taken(), QStringList({"resume", "stop"}));
    }

    // The shortcut, the icon in the bar and the command line open it as well during a
    // task. The keyboard then came here, and there was nothing to write in.
    void openedDuringATaskItHasAField_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<bool>("docked");
        QTest::addColumn<bool>("away");
        for (const char *state : {"acting", "thinking"})
            for (const bool docked : {false, true})
                for (const bool away : {false, true})
                    if (!docked || !away)
                        QTest::addRow("%s%s%s", state, docked ? ", the strip" : "", away ? ", from the bar" : "") << state << docked << away;
    }
    void openedDuringATaskItHasAField() {
        QFETCH(QString, state);
        QFETCH(bool, docked);
        QFETCH(bool, away);
        Ui ui;
        ui.set("request", "Mail Alex the report");
        ui.assistant.setDocked(docked);
        ui.assistant.setAway(away);
        ui.assistant.become(state);
        QCOMPARE(ui.panel()->isVisible(), !away);
        const auto field = [&] { return docked ? onStrip(ui, "field") : ui.find("field"); };
        ui.assistant.show();
        ui.assistant.setAway(false);
        QVERIFY(QTest::qWaitForWindowActive(ui.panel()));
        QTRY_VERIFY(field()->isVisible() && field()->hasActiveFocus());
        ui.taken();
        Ui::type(ui.panel(), "only a draft");
        // Closed the same way the task goes on, and what they wrote is there the next time.
        ui.assistant.wantsKeyboard = false;
        emit ui.assistant.wantsKeyboardChanged();
        QTRY_VERIFY(!field()->isVisible());
        ui.assistant.show();
        QTRY_VERIFY(field()->isVisible() && field()->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QVERIFY(ui.taken().contains("ask only a draft"));
        QVERIFY(!field()->isVisible());
    }

    void aQuestionIsNotAnsweredByAccident() {
        Ui ui;
        const QVariantMap question{{"title", "Send this message?"}, {"detail", "To print@example.org"}, {"kind", "send"}, {"yes", "Send"}, {"seconds", 30}};
        ui.set("confirmation", question);
        QVERIFY(ui.open("confirming"));
        QCOMPARE(ui.text("questionTitle"), QString("Send this message?"));
        // Without a word of its own it is only a yes.
        QVariantMap bare = question;
        bare.remove("yes");
        ui.set("confirmation", bare);
        QCOMPARE(ui.text("yes"), QString("Yes, do it"));
        ui.set("confirmation", question);
        QCOMPARE(ui.text("yes"), QString("Send"));
        QTRY_VERIFY(ui.find("no")->hasActiveFocus());
        // Too soon to be meant, whichever button it lands on.
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        Ui::click(ui.find("yes"));
        QCOMPARE(ui.taken(), QStringList());

        // Where "No" could be either, it says what it does.
        QCOMPARE(ui.text("no"), QString("No"));
        QVariantMap unsaved = question;
        unsaved["no"] = "Cancel";
        ui.set("confirmation", unsaved);
        QCOMPARE(ui.text("no"), QString("Cancel"));
        ui.set("confirmation", question);

        ui.find("no")->forceActiveFocus();
        QTest::qWait(700);
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm no"});

        // A second less on the clock is the same question.
        QVariantMap later = question;
        later["seconds"] = 29;
        ui.set("confirmation", later);
        QTRY_VERIFY(ui.find("timeLeft")->width() < ui.find("box")->width() - 4);
        // Only at the end: until then it just waits for them.
        later["seconds"] = 500;
        ui.set("confirmation", later);
        QVERIFY(!ui.find("timeLeft")->isVisible());
        later["seconds"] = 28;
        ui.set("confirmation", later);
        QVERIFY(ui.find("timeLeft")->isVisible());
        QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QVERIFY(ui.find("yes")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm yes"});

        // Another one isn't: the keyboard is back on "No", and it waits again.
        ui.set("confirmation", QVariantMap{{"title", "Delete 3 files?"}, {"kind", "delete"}, {"yes", "Delete"}, {"seconds", 30}});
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

        // So does what it looks out for, under those.
        QVERIFY(!ui.shows("stopAwaiting"));
        ui.set("awaited", "“Export complete”");
        QVERIFY(ui.open("ready"));
        QTRY_VERIFY(ui.shows("stopAwaiting"));
        QTest::qWait(200);
        QVERIFY(ui.find("stopAwaiting")->property("text").toString().contains("Export complete"));
        QVERIFY(ui.find("stopAwaiting")->mapToScene(QPointF()).y() >= ui.find("clearMarks")->mapToScene(QPointF(0, ui.find("clearMarks")->height())).y());
        Ui::click(ui.find("stopAwaiting"));
        QCOMPARE(ui.taken(), QStringList{"stopAwaiting"});
        ui.set("awaited", QString());
        QTRY_VERIFY(!ui.shows("stopAwaiting"));
    }

    // Whoever has everything written down sees that, whatever is going on.
    void saysThatItIsLogged() {
        Ui ui;
        for (const QString state : {"ready", "thinking", "acting", "confirming", "paused", "done", "problem", "listening", "hearing"}) {
            ui.fakes.debugLog.setProperty("on", false);
            QVERIFY(ui.open(state));
            QVERIFY2(!ui.shows("debugging"), qPrintable(state));
            ui.fakes.debugLog.setProperty("on", true);
            QTRY_VERIFY2(ui.shows("debugOn"), qPrintable(state));
            QTRY_VERIFY2(ui.find("debugOn")->mapToItem(ui.find("box"), QPointF(0, ui.find("debugOn")->height())).y() <= ui.find("box")->height(), qPrintable(state));
            QCOMPARE(ui.shows("notRight"), QStringList({"ready", "done", "problem", "listening"}).contains(state));
            ui.assistant.hide();
        }
        ui.fakes.debugLog.setProperty("path", "/nowhere/omargo-debug-1.log");
        QVERIFY(ui.open("done"));
        QTRY_VERIFY(ui.shows("notRight") && ui.shows("readLog"));
        QTest::qWait(200);
        Ui::click(ui.find("notRight"));
        QCOMPARE(ui.fakes.debugLog.marked, 1);
        QTRY_VERIFY(ui.text("debugOn").contains("Marked"));
        visited.clear();
        ui.taken();
        Ui::click(ui.find("readLog"));
        QCOMPARE(visited, QList<QUrl>{QUrl("file:///nowhere/omargo-debug-1.log")});
        QCOMPARE(ui.taken(), QStringList{"hide"});
        visited.clear();
        QVERIFY(ui.open("ready"));
        ui.fakes.debugLog.setProperty("problem", "Omargo can't write the debug log: no room");
        QTRY_VERIFY(ui.text("debugOn").contains("no room"));
        QVERIFY(!ui.shows("notRight"));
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
        const QList<QStringList> offers{{"retry", "Try again", "retry"}, {"goon", "Go on", "retry"}, {"repair", "Repair it", "repair"}, {"settings", "Open settings", "hide"}};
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
        // In the same moment Hyprland would now and then forget to give it the keyboard.
        QVERIFY(!ui.panel()->isVisible());
        QTRY_VERIFY(ui.panel()->isVisible());
        QCOMPARE(ui.panel()->screen()->name(), QString("right"));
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
        QCOMPARE(companion->position(), QPointF(100, 300));
        QTest::qWait(50);
        // It is there at once.
        ui.set("pointer", QPointF(2420, 500));
        QCOMPARE(companion->position(), QPointF(500, 500));
        emit ui.assistant.pressed();
        QQuickItem *ripple = item(right->contentItem(), "ripple");
        QTRY_VERIFY(ripple->isVisible());
        QCOMPARE(ripple->position(), QPointF(500 - 24, 500 - 24));
        QTRY_VERIFY(!ripple->isVisible());
        ui.set("pointer", QPointF(100, 100));
        QVERIFY(left->isVisible() && !right->isVisible());
        QCOMPARE(item(left->contentItem(), "companion")->position(), QPointF(100, 100));
        ui.set("pointerVisible", false);
        QVERIFY(!left->isVisible() && !right->isVisible());

        // Marks, each on its own monitor.
        ui.set("marks", QVariantList{mark("circle", QRect(1950, 40, 100, 30), "There")});
        QVERIFY(right->isVisible() && !left->isVisible());
        QTRY_VERIFY(item(right->contentItem(), "ring"));
        QCOMPARE(item(right->contentItem(), "ring")->position(), QPointF(30 - 11.5, 40 - 11.5));
        ui.set("marks", QVariantList());
        // A moment later, in which something else could have taken its place.
        QTRY_VERIFY(!right->isVisible());
    }

    void theArrowIsThePointer() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left"), *right = ui.overlay("right");
        // What is painted, with its tip as the corner.
        const auto painted = [&] {
            const QImage picture = right->grabWindow().convertToFormat(QImage::Format_ARGB32);
            QRect found;
            for (int y = 0; y < picture.height(); ++y)
                for (int x = 0; x < picture.width(); ++x)
                    if (qAlpha(picture.pixel(x, y)) > 60)
                        found |= QRect(x, y, 1, 1);
            return found.translated(-100, -300);
        };
        ui.set("pointer", QPointF(2020, 300));
        ui.set("pointerVisible", true);
        QQuickItem *companion = item(right->contentItem(), "companion");
        // As big as the one it takes the place of, and nobody takes that away yet.
        QCOMPARE(companion->scale(), 0.5);
        QVERIFY(ui.assistant.drawn.isEmpty());
        QTRY_COMPARE(ui.assistant.drawn, QList<QRect>{QRect(1920, 0, 1920, 1080)});
        QTRY_COMPARE(companion->scale(), 1.);
        // Its tip is on the spot, and all of it is where the assistant leaves out
        // what is its own.
        const QRect big = painted();
        QVERIFY2(big.height() >= 36 && big.height() <= 44, qPrintable(QString::number(big.height())));
        QVERIFY(qAbs(big.x()) <= 3 && qAbs(big.y()) <= 3);
        QVERIFY(QRect(-4, -4, 44, 44).contains(big));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            right->grabWindow().copy(60, 260, 120, 120).save(path + "/arrow.png");

        // It gives with a press.
        emit ui.assistant.pressed();
        QTRY_VERIFY(companion->scale() < 0.9);
        QCOMPARE(companion->position(), QPointF(100, 300));
        QTRY_COMPARE(companion->scale(), 1.);

        // Told once, and once more for each monitor it comes to.
        QCOMPARE(ui.assistant.drawn.size(), 1);
        ui.set("pointer", QPointF(700, 300));
        QTRY_COMPARE(ui.assistant.drawn.size(), 2);
        QCOMPARE(ui.assistant.drawn[1], QRect(0, 0, 1920, 1080));

        // Becomes an ordinary one again before it goes.
        QQuickItem *there = item(left->contentItem(), "companion");
        QTRY_COMPARE(there->scale(), 1.);
        ui.set("pointerLeaving", true);
        QTRY_COMPARE(there->scale(), 0.5);
        QVERIFY(left->isVisible());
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
        QTRY_VERIFY([&] {
            rings.clear();
            walk(repeated, [&](QQuickItem *ring) {
                if (ring->objectName() == "ring")
                    rings << ring;
            });
            return rings.size() == 2;
        }());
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
        QMetaObject::invokeMethod(ui.inSettings("managePrivateApps"), "click");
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

    // Settings may be closed right when something on the page has opened.
    void closesWhileAPartOfItOpens() {
        Ui ui;
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 2);
        QTRY_VERIFY(ui.inSettings("managePrivateApps"));
        QQuickItem *apps = ui.inSettings("managePrivateApps");
        while (apps && !apps->property("opening").isValid())
            apps = apps->parentItem();
        QVERIFY(apps);
        ui.settingsWindow()->close();
        apps->setProperty("opening", true);
        apps->setHeight(apps->height() + 40);
        QTRY_VERIFY(!ui.settingsWindow());
    }

    void theIntroductionLeadsToAnAi() {
        Ui ui("");
        // Settings may be open already, at another page.
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 1);
        ui.openWelcome();
        QPointer<QQuickWindow> window = Ui::windows("welcome").value(0);
        QVERIFY(window && QTest::qWaitForWindowActive(window));
        // It doesn't come by itself again, also when it is closed halfway.
        QVERIFY(ui.settings.introduced());
        const auto part = [&](const QString &name) { return item(window->contentItem(), name); };
        const auto heading = [&] { return part("heading")->property("text").toString(); };
        const auto says = [&](const QString &text) {
            bool found = false;
            walk(window->contentItem(), [&](QQuickItem *one) { found |= one->property("text").toString().contains(text); });
            return found;
        };
        QCOMPARE(heading(), QString("Ask your desktop"));
        QCOMPARE(part("back")->property("text").toString(), QString("Skip"));
        // The keyboard is on the way on, and the arrows turn the pages as well.
        QCOMPARE(Ui::focus(window), QString("onward"));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(heading(), QString("One shortcut"));
        QCOMPARE(part("shortcut")->property("keys").toString(), ui.settings.shortcut());
        // It can start at login from here on, and only for whoever says so.
        QVERIFY(!ui.settings.startAtLogin() && !part("startsAtLogin")->property("checked").toBool());
        QMetaObject::invokeMethod(part("startsAtLogin"), "click");
        QVERIFY(ui.settings.startAtLogin());
        // When that couldn't be done, the switch says so.
        ui.settings.setStartAtLogin(false);
        QVERIFY(!part("startsAtLogin")->property("checked").toBool());
        // So can the icon come in the bar, and what went wrong is said there.
        QVERIFY(part("iconRow")->isVisible() && !ui.fakes.barIcon.shown && !part("showsIcon")->property("checked").toBool());
        QMetaObject::invokeMethod(part("showsIcon"), "click");
        QVERIFY(ui.fakes.barIcon.shown && part("showsIcon")->property("checked").toBool());
        // As long as the bar is at it, the switch stays as it was asked, also when it is clicked again.
        ui.fakes.barIcon.shown = false;
        ui.fakes.barIcon.busy = true;
        emit ui.fakes.barIcon.changed();
        QMetaObject::invokeMethod(part("showsIcon"), "click");
        QVERIFY(!ui.fakes.barIcon.shown && part("showsIcon")->property("checked").toBool());
        ui.fakes.barIcon.busy = false;
        ui.fakes.barIcon.shown = false;
        ui.fakes.barIcon.problem = "Omarchy's bar didn't answer.";
        emit ui.fakes.barIcon.changed();
        QVERIFY(!part("showsIcon")->property("checked").toBool() && says(ui.fakes.barIcon.problem));
        QTest::keyClick(window, Qt::Key_Left);
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(heading(), QString("Ask your desktop"));
        QTest::keyClick(window, Qt::Key_Right);
        QTest::keyClick(window, Qt::Key_Right);
        // The switch is gone with its page, and the keyboard is on the way on again.
        QCOMPARE(Ui::focus(window), QString("onward"));
        // The shortcuts of this very desktop.
        QTRY_VERIFY(says("128") && says("Full screen") && says("Clipboard manager"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(says("without the AI"));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(heading(), QString("You stay in charge"));
        QTest::keyClick(window, Qt::Key_Right);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(heading(), QString("Is everything here?"));
        QCOMPARE(part("onward")->property("text").toString(), QString("Choose your AI"));
        QTest::keyPress(window, Qt::Key_Return);
        QTRY_VERIFY(!window);
        QTRY_VERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
        QCOMPARE(ui.settingsWindow()->property("section").toInt(), 0);
        ui.settingsWindow()->close();
        QTRY_VERIFY(!ui.settingsWindow());
        // Whoever has had enough of it needs an AI all the same.
        ui.openWelcome();
        window = Ui::windows("welcome").value(0);
        QVERIFY(window && QTest::qWaitForWindowActive(window));
        QTest::keyPress(window, Qt::Key_Escape);
        QTRY_VERIFY(!window && ui.settingsWindow() && ui.settingsWindow()->isVisible());
    }

    void theIntroductionSaysWhatIsSoHere() {
        Ui ui("");
        ui.fakes.voice.available = ui.fakes.voice.writes = false;
        ui.openWelcome();
        QQuickWindow *window = Ui::windows("welcome").value(0);
        QVERIFY(window && QTest::qWaitForWindowActive(window));
        window->resize(340, 320);
        window->setProperty("page", 1);
        const auto texts = [&] {
            QStringList all;
            walk(window->contentItem(), [&](QQuickItem *one) { if (one->inherits("QQuickText") && one->isVisible()) all << one->property("text").toString(); });
            return all.join('\n');
        };
        // Nothing to talk with yet, and an AI that hears may come next.
        QTRY_VERIFY(texts().contains("Tap it and type"));
        QVERIFY(texts().contains("such as Codex") && texts().contains("the last page says what to install") && texts().contains("Press Escape to stop"));
        QVERIFY(!texts().contains("“stop”") && !texts().contains("another one in Settings"));
        // Somebody else has the shortcut.
        ui.fakes.shortcut.taken = "SUPER + K";
        QVERIFY(!ui.fakes.shortcut.set("SUPER + K"));
        QTRY_VERIFY(texts().contains("another one in Settings"));
        // Only the sound of what is said goes along, so nothing here knows the word "stop".
        ui.fakes.voice.available = true;
        emit ui.fakes.voice.availableChanged();
        QTRY_VERIFY(texts().contains("just talk"));
        QVERIFY(!texts().contains("“stop”") && !texts().contains("“stop listening”"));
        ui.fakes.voice.available = false;
        emit ui.fakes.voice.availableChanged();
        ui.fakes.voice.available = ui.fakes.voice.writes = true;
        emit ui.fakes.voice.availableChanged();
        QTRY_VERIFY(texts().contains("“stop”") && texts().contains("“stop listening”"));
        // The rest of a page that doesn't fit is there for the keyboard too.
        const QQuickItem *scroller = item(window->contentItem(), "scroller");
        QTRY_VERIFY(scroller->property("contentHeight").toReal() > scroller->height());
        // The page may still be settling after the last change.
        const auto end = [&] { return scroller->property("contentHeight").toReal() - scroller->height(); };
        QTest::keyClick(window, Qt::Key_Down);
        QVERIFY(scroller->property("contentY").toReal() > 0);
        for (int times = 0; times < 5; ++times)
            QTest::keyClick(window, Qt::Key_PageDown);
        QTRY_COMPARE(scroller->property("contentY").toReal(), end());
        for (int times = 0; times < 5; ++times)
            QTest::keyClick(window, Qt::Key_PageUp);
        QCOMPARE(scroller->property("contentY").toReal(), 0.0);
        // And the next page begins at its top.
        QTest::keyClick(window, Qt::Key_PageDown);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(scroller->property("contentY").toReal(), 0.0);
    }

    void theIntroductionCanBeSeenAgain() {
        Ui ui;
        ui.fakes.binds.known = {{"count", 0}, {"examples", QVariantList()}};
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 1);
        QMetaObject::invokeMethod(ui.inSettings("introduction"), "click");
        QPointer<QQuickWindow> window = Ui::windows("welcome").value(0);
        QVERIFY(window && QTest::qWaitForWindowActive(window));
        ui.settingsWindow()->close();
        QTRY_VERIFY(!ui.settingsWindow());
        for (int page = 0; page < 5; ++page)
            QTest::keyClick(window, Qt::Key_Right);
        // There is an AI already, so nothing comes after it.
        QCOMPARE(item(window->contentItem(), "onward")->property("text").toString(), QString("Done"));
        QTest::keyPress(window, Qt::Key_Return);
        QTRY_VERIFY(!window);
        QVERIFY(!ui.settingsWindow());
        // Away with Escape as well.
        ui.openWelcome();
        window = Ui::windows("welcome").value(0);
        QVERIFY(window && QTest::qWaitForWindowActive(window));
        QTest::keyPress(window, Qt::Key_Escape);
        QTRY_VERIFY(!window);
    }

    void theIntroductionFits() {
        Longer longer;
        QStringList wrong;
        for (const bool wordy : {false, true}) {
            if (wordy)
                QCoreApplication::installTranslator(&longer);
            for (const Qt::LayoutDirection direction : {Qt::LeftToRight, Qt::RightToLeft}) {
                QGuiApplication::setLayoutDirection(direction);
                for (const char *talking : {"always", "held"}) {
                    Ui ui("");
                    ui.settings.setTalking(talking);
                    ui.openWelcome();
                    QQuickWindow *window = Ui::windows("welcome").value(0);
                    QVERIFY(window && QTest::qWaitForWindowActive(window));
                    for (const QSize size : {QSize(720, 620), QSize(340, 320), QSize(1280, 1360)}) {
                        window->resize(size);
                        QSet<qreal> heights;
                        for (int page = 0; page < 6; ++page) {
                            window->setProperty("page", page);
                            QTRY_COMPARE(item(window->contentItem(), "looks")->opacity(), 1.0);
                            const QString where = QString("page %1 at %2 x %3%4").arg(page).arg(size.width()).arg(size.height()).arg(wordy ? ", long words" : "");
                            const QQuickItem *scroller = item(window->contentItem(), "scroller");
                            if (size.width() > 340 && !wordy && (page < 5 || size.height() > 1000) && scroller->property("contentHeight").toReal() > scroller->height())
                                wrong << where + ": scrolls without a need";
                            heights << item(window->contentItem(), "heading")->mapToScene(QPointF()).y();
                            const auto across = [&](const QString &name) {
                                const QQuickItem *one = item(window->contentItem(), name);
                                return one->isVisible() ? one->mapRectToScene(QRectF(0, 0, one->width(), one->height())) : QRectF();
                            };
                            if (across("dots").intersects(across("onward")) || across("dots").intersects(across("back")) || across("back").intersects(across("onward")))
                                wrong << where + ": the buttons are over each other";
                            walk(window->contentItem(), [&](QQuickItem *one) {
                                if (!one->inherits("QQuickText"))
                                    return;
                                const QRectF at = one->mapRectToScene(QRectF(0, 0, one->width(), 1));
                                if (one->property("truncated").toBool() || one->property("contentWidth").toReal() > one->width() + 1 || at.left() < 0 || at.right() > size.width() + 1)
                                    wrong << where + ": " + one->property("text").toString();
                            });
                            if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty() && !wordy && direction == Qt::LeftToRight)
                                window->grabWindow().save(QString("%1/welcome-%2-%3-%4.png").arg(path, talking).arg(size.width()).arg(page));
                        }
                        // The title stays where it is when the page is turned.
                        if (!wordy && heights.size() != 1)
                            wrong << QString("the title jumps at %1 x %2").arg(size.width()).arg(size.height());
                    }
                }
            }
            QCoreApplication::removeTranslator(&longer);
        }
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join('\n')));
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
        Ui::reach(ui.inSettings("choice-subscription"));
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
        QCOMPARE(ui.standing("chatgpt"), QString("In use"));
        QVERIFY(!ui.inCard("chatgpt", "consent")->isVisible());

        // Back, and to it again: once is enough. One on this PC never asks.
        Ui::reach(ui.inSettings("choice-local"));
        Ui::reach(ui.inSettings("header-ollama"));
        QTest::qWait(500);
        Ui::reach(ui.inCard("ollama", "use"));
        QCOMPARE(ui.settings.provider(), QString("ollama"));
        // Chosen without agreeing, by hand in the file say, it asks as well.
        ui.settings.setConsented("chatgpt", false);
        ui.settings.setProvider("chatgpt");
        QCOMPARE(ui.standing("chatgpt"), QString("Needs your OK"));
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

    // What this PC has for it, and how to get the rest.
    void checksWhatIsHere() {
        Ui ui;
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 1);
        QMetaObject::invokeMethod(ui.inSettings("checkSetUp"), "clicked");
        QPointer<QQuickWindow> window = Ui::windows("welcome").value(0);
        QVERIFY(window && QTest::qWaitForWindowActive(window));
        const auto part = [&](const QString &name) { return item(window->contentItem(), name); };
        QCOMPARE(part("heading")->property("text").toString(), QString("Is everything here?"));
        QTRY_VERIFY(part("setUpAi"));
        const auto says = [&](const char *name) { return part(QString(name) + "Says")->property("text").toString(); };
        const auto now = [&](const char *name) { return part(name)->property("now").toString(); };
        const auto shown = [&](const QString &name) { return part(name) && part(name)->isVisible(); };
        QTRY_COMPARE(part("looks")->opacity(), 1.0);
        window->resize(720, 1000);
        const auto picture = [&](const char *name) {
            QTest::qWait(50);
            if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
                window->grabWindow().save(QString("%1/check-%2.png").arg(path, name));
        };
        // Each of them may have something to run.
        const auto copies = [&] {
            QQuickItem *found = nullptr;
            walk(window->contentItem(), [&](QQuickItem *one) { found = one->objectName() == "copyCommand" && one->isVisible() ? one : found; });
            return found;
        };
        QVERIFY(ui.fakes.voice.looked > 0);

        // All on this PC, so nothing leaves it.
        QCOMPARE(now("setUpAi"), QString("good"));
        QCOMPARE(says("setUpAi"), QString("Ollama is ready."));
        QCOMPARE(now("setUpVoice"), QString("good"));
        QVERIFY(says("setUpVoice").startsWith("What you say is turned into text on this PC. With the model that your dictation uses."));
        QVERIFY(shown("speechModel") && shown("setUpLanguage") && !copies());
        QCOMPARE(now("setUpQuick"), QString("extra"));
        QVERIFY(says("setUpQuick").contains("this can as well") && !says("setUpQuick").contains("key"));
        QVERIFY2(says("setUpLeaves").startsWith("Nothing."), qPrintable(says("setUpLeaves")));
        picture("here");
        // The language is the one in Settings.
        QMetaObject::invokeMethod(part("setUpLanguage"), "picked", Q_ARG(QString, "nl"));
        QCOMPARE(ui.settings.speechLanguage(), QString("nl"));

        // A better model comes with a button, as in Settings.
        ui.settings.setSpeechModel("small");
        ui.fakes.voice.becomes("missing");
        QTRY_VERIFY(shown("fetchModel"));
        QVERIFY(says("setUpVoice").contains("488 MB"));
        QMetaObject::invokeMethod(part("fetchModel"), "clicked");
        QCOMPARE(ui.fakes.voice.fetched, 1);
        ui.fakes.voice.becomes("here");

        // Without Voxtype it is what Omarchy has, and then there is nothing to choose.
        ui.fakes.voice.voxtype = false;
        ui.fakes.voice.becomes("");
        QTRY_VERIFY(says("setUpVoice").contains("Omarchy's own speech recognition"));
        QVERIFY(!shown("speechModel") && shown("setUpLanguage"));
        picture("omarchys");

        // Nothing at all: what to run for it.
        ui.fakes.voice.available = ui.fakes.voice.writes = false;
        ui.fakes.voice.lookAgain();
        QTRY_COMPARE(now("setUpVoice"), QString("needs"));
        QVERIFY(says("setUpVoice").contains("you can only type") && copies() && !shown("setUpLanguage"));
        QGuiApplication::clipboard()->setText("other");
        QMetaObject::invokeMethod(copies(), "clicked");
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("omarchy install dictation voxtype"));
        picture("nothing");
        const int looked = ui.fakes.voice.looked;
        QMetaObject::invokeMethod(part("setUpAgain"), "clicked");
        QCOMPARE(ui.fakes.voice.looked, looked + 1);

        // It is there after that, with all that belongs to it.
        ui.fakes.voice.available = ui.fakes.voice.writes = ui.fakes.voice.voxtype = true;
        ui.fakes.voice.lookAgain();
        QTRY_COMPARE(now("setUpVoice"), QString("good"));
        QTRY_VERIFY(shown("speechModel") && shown("setUpLanguage") && !copies());
        // What is here doesn't know the chosen language, and then they can choose another one.
        ui.fakes.voice.available = ui.fakes.voice.writes = ui.fakes.voice.voxtype = ui.fakes.voice.knows = false;
        ui.fakes.voice.lookAgain();
        QTRY_COMPARE(now("setUpVoice"), QString("needs"));
        QVERIFY2(says("setUpVoice").startsWith("Omarchy's speech recognition doesn't know Swedish. Choose another language here, or install Voxtype, which does."), qPrintable(says("setUpVoice")));
        QTRY_VERIFY(shown("setUpLanguage") && copies());
        picture("language");
        ui.fakes.voice.writes = ui.fakes.voice.voxtype = false;
        ui.fakes.voice.knows = true;
        ui.fakes.voice.lookAgain();

        // What the keyboard goes to comes into sight.
        window->resize(720, 620);
        QQuickItem *scroller = part("scroller");
        QTRY_VERIFY(scroller->property("contentHeight").toReal() > scroller->height() + 50);
        scroller->setProperty("contentY", 0);
        part("setUpAgain")->forceActiveFocus(Qt::TabFocusReason);
        const auto inSight = [&] {
            const qreal top = part("setUpAgain")->mapToItem(scroller, QPointF(0, 0)).y();
            return top >= 0 && top + part("setUpAgain")->height() <= scroller->height();
        };
        QTRY_VERIFY(inSight());
        window->resize(720, 1000);

        // Somebody else's AI, that hears.
        ui.fakes.voice.available = true;
        ui.providers.change("codex", {{"state", "ready"}, {"hears", true}});
        ui.settings.setProvider("codex");
        ui.fakes.voice.lookAgain();
        QTRY_COMPARE(now("setUpVoice"), QString("extra"));
        QVERIFY(says("setUpVoice").startsWith("Codex hears what you say"));
        QCOMPARE(says("setUpLeaves").section('\n', 0, 0), QString("To OpenAI: pictures of your screen, the titles of your open windows and what is in the one in front, the names of your apps, your own instructions, what you ask, and the sound of it."));
        ui.settings.setDecides("gemini");
        QCOMPARE(now("setUpQuick"), QString("extra"));
        ui.fakes.decider.hasKey = ui.fakes.decider.mayLook = true;
        emit ui.fakes.decider.changed();
        QTRY_COMPARE(now("setUpQuick"), QString("good"));
        QCOMPARE(says("setUpLeaves").section('\n', 1, 1), QString("To Google: what you say, the names of your apps, pictures of your screen, and the names of what can be clicked there."));

        picture("leaves");
        // One that hears and isn't OpenAI's, next to a voice of ChatGPT, and a program here that
        // may use a model on another PC.
        ui.fakes.speaker.setProperty("voices", QVariantList{QVariantMap{{"id", "marin"}, {"name", "ChatGPT: Marin"}}});
        QVERIFY(!says("setUpLeaves").contains("with a voice of ChatGPT"));
        ui.providers.change("llamacpp", {{"id", "lmstudio"}, {"name", "LM Studio"}, {"state", "ready"}});
        ui.settings.setProvider("lmstudio");
        QTRY_VERIFY2(says("setUpLeaves").startsWith("Your AI gets everything on this PC, unless LM Studio"), qPrintable(says("setUpLeaves")));
        QVERIFY(says("setUpLeaves").contains("To OpenAI: the answers that Omargo says aloud"));
        // In another look, and from right to left.
        QVERIFY(QDir(ui.home.path()).mkpath("theme"));
        QVERIFY(write(ui.home.filePath("theme/colors.toml"), "accent = \"#1e66f5\"\nbackground = \"#eff1f5\"\nforeground = \"#4c4f69\"\n"));
        QTRY_COMPARE(ui.theme.accent(), QColor("#1e66f5"));
        QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        QTRY_VERIFY(part("setUpAgain")->mapToScene({0, 0}).x() > window->width() / 2);
        picture("light-reversed");
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);

        // What there is to do is done in Settings, at the right place, and this stays.
        ui.settings.setDecides("");
        ui.fakes.decider.hasKey = ui.fakes.decider.mayLook = false;
        emit ui.fakes.decider.changed();
        QMetaObject::invokeMethod(part("setUpQuickDoes"), "clicked");
        QCOMPARE(ui.settingsWindow()->property("section").toInt(), 0);
        QTRY_VERIFY(ui.inSettings("decides"));
        const auto inView = [&](QQuickItem *one) { return QRectF({}, ui.settingsWindow()->size()).contains(one->mapRectToScene(one->boundingRect())); };
        QTRY_VERIFY(inView(ui.inSettings("decides")));
        QVERIFY(window && window->isVisible());
    }

    // Voxtype has one model for everything, and Omargo may have a better one of its own.
    void aBetterSpeechModel() {
        Ui ui;
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("speechModel"));
        QQuickItem *model = ui.inSettings("speechModel"), *get = ui.inSettings("fetchModel");
        QCOMPARE(model->property("text").toString(), QString("As set in Voxtype"));
        QVERIFY(!get->isVisible());
        const auto about = [&] { return aboutOf(get); };
        QVERIFY2(about().contains("Whisper Small and Parakeet make fewer mistakes"), qPrintable(about()));
        ui.settings.setSpeechModel("small");
        ui.fakes.voice.becomes("missing");
        QTRY_VERIFY(get->isVisible());
        QCOMPARE(model->property("text").toString(), QString("Whisper Small"));
        QVERIFY2(about().contains("Hugging Face: 488 MB"), qPrintable(about()));
        Ui::reach(get);
        QTRY_COMPARE(ui.fakes.voice.fetched, 1);
        QTRY_VERIFY(!get->isVisible());
        QVERIFY2(about().startsWith("Downloading 488 MB"), qPrintable(about()));
        ui.fakes.voice.becomes("missing", "Voxtype couldn't download it.");
        QTRY_VERIFY(get->isVisible());
        QCOMPARE(get->property("text").toString(), QString("Try again"));
        QCOMPARE(about(), QString("Voxtype couldn't download it."));
        ui.fakes.voice.becomes("here");
        QTRY_VERIFY(!get->isVisible());
        QVERIFY2(about().contains("your dictation keeps its own"), qPrintable(about()));
        ui.settings.setSpeechModel("parakeet-tdt-0.6b-v3-Q8_0.gguf");
        QTRY_COMPARE(model->property("text").toString(), QString("Parakeet v3"));
        QVERIFY2(about().contains("needs no graphics card"), qPrintable(about()));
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
        ui.look("anthropic", true);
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
        ui.look("ollama", true);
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

    // How a model on this PC is asked to work, and what that made of it.
    void howALocalModelWorks() {
        Ui ui;
        ui.providers.change("ollama", {{"tuning", tuning(true)}});
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        // The one in use is shown by itself, with this under it.
        QTRY_VERIFY(part("tuning")->isVisible());
        QVERIFY(!ui.inCard("chatgpt", "tuning")->isVisible());
        QTest::qWait(400);
        ui.providers.calls.clear();
        QCOMPARE(part("resetTuning")->property("text").toString(), QString("Standard settings"));
        QVERIFY(!part("resetTuning")->isEnabled());
        QVERIFY(!part("pressing")->isVisible());
        for (const char *option : {"direct", "compact", "normalized"})
            Ui::reach(part(option));
        QCOMPARE(ui.providers.calls, QStringList({"tune ollama direct true", "tune ollama compact true", "tune ollama normalized true"}));
        ui.providers.calls.clear();
        part("context")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QTest::qWait(150);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Up);
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.providers.calls, QStringList{"tune ollama context 8192"});
        ui.providers.calls.clear();

        QVariantMap tuned = tuning(false);
        ui.providers.change("ollama", {{"tuning", tuned}});
        QVERIFY(part("direct")->property("checked").toBool() && part("compact")->property("checked").toBool());
        QVERIFY(part("resetTuning")->isEnabled());
        QVERIFY(part("pressing")->property("text").toString().contains("only presses controls that the app names"));
        tuned["tried"] = QVariantMap{{"hits", 5}, {"of", 6}, {"ok", true}};
        ui.providers.change("ollama", {{"tuning", tuned}});
        QVERIFY(part("pressing")->property("text").toString().contains("hit 5 of 6 buttons"));

        const auto score = [](const char *name, int pointed, int chosen, int late, double seconds) {
            return QVariantMap{{"name", name}, {"pointed", pointed}, {"points", 6}, {"chosen", chosen}, {"choices", 6}, {"missed", 12 - pointed - chosen - late}, {"timedOut", late}, {"seconds", seconds}, {"onCard", 78}};
        };
        Ui::reach(part("compare"));
        QCOMPARE(ui.providers.calls, QStringList{"compare ollama"});
        QCOMPARE(part("compare")->property("text").toString(), QString("Cancel"));
        ui.providers.compareSays("ollama", {score("now", 6, 3, 0, 8.4), score("usual", 0, 2, 3, 41)}, false, "");
        QTRY_VERIFY(part("scores")->isVisible());
        // Another card's news isn't about this one.
        emit ui.providers.compared("custom", {}, true, "Nothing.");
        QCOMPARE(part("compare")->property("text").toString(), QString("Cancel"));
        // What came of it is in sight, also in a card taller than the window.
        QTest::qWait(400);
        const QRectF shown = part("scores")->mapRectToScene(QRectF(0, 0, part("scores")->width(), part("scores")->height()));
        QVERIFY(QRectF(QPointF(), ui.settingsWindow()->size()).contains(shown));
        Ui::reach(part("compare"));
        QCOMPARE(ui.providers.calls.last(), QString("cancelComparing ollama"));
        ui.providers.compareSays("ollama", {score("now", 6, 3, 0, 8.4), score("usual", 0, 2, 3, 41)}, true, "Done.");
        QCOMPARE(part("compare")->property("text").toString(), QString("Compare"));
        QTest::qWait(300);
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            part("compare")->forceActiveFocus();
            QTest::qWait(300);
            ui.settingsWindow()->grabWindow().save(path + "/settings-tuning.png");
        }
        // What was measured is about how it was.
        Ui::reach(part("normalized"));
        QTRY_VERIFY(!part("scores")->isVisible());
        // It can't be asked: then it can't be turned on either.
        tuned["canBeDirect"] = false;
        ui.providers.change("ollama", {{"tuning", tuned}});
        QVERIFY(!part("direct")->isEnabled() && !part("direct")->property("checked").toBool());
    }

    // Also after they were used themselves: what the user says to Omargo changes the
    // same settings.
    void theControlsFollowWhatIsSaid() {
        Ui ui;
        ui.settings.setConsented("chatgpt", true);
        QVERIFY(ui.openSettings());
        QMetaObject::invokeMethod(ui.inSettings("header-chatgpt"), "clicked");
        QTest::qWait(400);
        QQuickItem *fast = ui.inCard("chatgpt", "fast"), *model = ui.inCard("chatgpt", "model");
        QTRY_VERIFY(fast->isVisible());
        Ui::reach(fast);
        QVERIFY(fast->property("checked").toBool());
        ui.providers.change("chatgpt", {{"fast", false}, {"model", "small"}});
        QVERIFY(!fast->property("checked").toBool());
        QCOMPARE(model->property("text").toString(), QString("Small"));

        ui.settingsWindow()->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("speaks"));
        const auto isOn = [&](const char *name) { return ui.inSettings(name)->property("checked").toBool(); };
        QMetaObject::invokeMethod(ui.inSettings("speaks"), "click");
        QMetaObject::invokeMethod(ui.inSettings("choice-calm"), "click");
        QMetaObject::invokeMethod(ui.inSettings("choice-window"), "click");
        QVERIFY(!isOn("speaks") && isOn("choice-calm") && isOn("choice-window"));
        ui.settings.setSpeaks(true);
        ui.settings.setSpeed("fast");
        ui.settings.setView("screen");
        QVERIFY(isOn("speaks") && !isOn("choice-calm") && isOn("choice-fast") && !isOn("choice-window") && isOn("choice-screen"));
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
        QVERIFY(ui.settings.checks());
        QMetaObject::invokeMethod(ui.inSettings("checks"), "click");
        QVERIFY(!ui.settings.checks());
        QVERIFY(ui.settings.asksToClose());
        QMetaObject::invokeMethod(ui.inSettings("asksToClose"), "click");
        QVERIFY(!ui.settings.asksToClose());
        QMetaObject::invokeMethod(ui.inSettings("barIcon"), "click");
        QVERIFY(ui.fakes.barIcon.shown);
        QMetaObject::invokeMethod(ui.inSettings("browsers"), "click");
        QVERIFY(ui.fakes.browsers.telling && ui.inSettings("browsers")->property("checked").toBool());
        QMetaObject::invokeMethod(ui.inSettings("browsers"), "click");
        QVERIFY(!ui.fakes.browsers.telling);
        // The switch shows how it is, not how it was meant.
        ui.fakes.browsers.fails = true;
        QMetaObject::invokeMethod(ui.inSettings("browsers"), "click");
        QVERIFY(!ui.inSettings("browsers")->property("checked").toBool());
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
        // With the keyboard it takes a moment, see itFollowsTheMonitor().
        mark(screen.y() + 60);
        QVERIFY(panel->property("low").toBool() && !panel->isVisible());
        QTRY_VERIFY(panel->isVisible());
        QVERIFY(panel->property("low").toBool());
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
        QMetaObject::invokeMethod(ui.inSettings("managePrivateApps"), "click");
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

        QVERIFY(!ui.settings.debug() && !ui.inSettings("debug")->property("checked").toBool());
        QMetaObject::invokeMethod(ui.inSettings("debug"), "click");
        QVERIFY(ui.settings.debug());
        QVERIFY(!ui.inSettings("clearDebugLogs")->isVisible());
        ui.fakes.debugLog.setProperty("path", "~/debug/omargo-debug-1.log");
        QTRY_VERIFY(ui.inSettings("clearDebugLogs")->isVisible() && ui.inSettings("readDebugLog")->isVisible());
        QCOMPARE(ui.inSettings("debugPlace")->property("text").toString(), QString("~/debug/omargo-debug-1.log"));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            ui.inSettings("clearDebugLogs")->forceActiveFocus(Qt::TabFocusReason);
            QTest::qWait(400);
            window->grabWindow().save(path + "/settings-privacy.png");
        }
        // Not with one click.
        QMetaObject::invokeMethod(ui.inSettings("clearDebugLogs"), "click");
        QVERIFY(!ui.fakes.debugLog.path.isEmpty());
        QMetaObject::invokeMethod(ui.inSettings("keepDebugLogs"), "click");
        QMetaObject::invokeMethod(ui.inSettings("clearDebugLogs"), "click");
        QMetaObject::invokeMethod(ui.inSettings("clearDebugLogs"), "click");
        QVERIFY(ui.fakes.debugLog.path.isEmpty());

        window->setProperty("section", 3);
        QTRY_VERIFY(ui.inSettings("historyList"));
        // Ten entries in three requests on two days, and each with what came of it.
        QCOMPARE(ui.inSettings("historyList")->property("count").toInt(), 3);
        const QVariantList groups = ui.inSettings("page")->property("item").value<QObject *>()->property("groups").value<QJSValue>().toVariant().toList();
        QStringList kinds, days;
        for (const QVariant &group : groups) {
            for (const QVariant &entry : group.toList())
                kinds << entry.toMap()["kind"].toString();
            days << QDateTime::fromString(group.toList().first().toMap()["time"].toString(), Qt::ISODate).date().toString(Qt::ISODate);
        }
        QCOMPARE(kinds, QStringList({"request", "step", "step", "confirmed", "answer", "request", "problem", "request", "declined", "stopped"}));
        QVERIFY(days[0] == days[1] && days[1] > days[2]);
        // Nobody said no to that.
        QString words;
        QVERIFY(QMetaObject::invokeMethod(ui.inSettings("page")->property("item").value<QObject *>(), "words", Q_RETURN_ARG(QString, words),
                                          Q_ARG(QVariant, QVariantMap({{"kind", "unanswered"}, {"text", "Send this?"}}))));
        QCOMPARE(words, QString("Not answered: Send this?"));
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
        const QStringList cut{"request", "line", "hint", "ai", "standing", "came"};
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
            ui.set("confirmation", QVariantMap{{"title", "Send this message?"}, {"detail", "To print@example.org"}, {"kind", "signin"}, {"yes", "Give access"}, {"seconds", 30}});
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
        // Codex gets its instructions before the first request, and the others nothing.
        QVERIFY(ui.inCard("codex", "early")->isVisible() && !ui.inCard("anthropic", "early")->isVisible());
        QVERIFY(!ui.inCard("codex", "keeps")->isVisible() && !ui.inCard("codex", "terms")->isVisible());
        // Those get the same with every request: an AI on this PC does without the apps.
        const auto own = [&](const QString &ai) { return ui.inCard(ai, "own")->property("words").toString(); };
        QVERIFY(own("anthropic").contains("Your own instructions") && own("anthropic").contains("shortcuts and of your apps"));
        QVERIFY(own("ollama").contains("shortcuts") && !own("ollama").contains("apps"));
        ui.settings.setHearing("here");
        QVERIFY(ui.inCard("codex", "saying")->property("words").toString().contains("on this PC first"));
        ui.settings.setHearing("ai");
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
        const auto overhears = [&] { return ui.inSettings("overhears")->property("about").toString(); };
        QVERIFY(about().startsWith("Codex gets the sound"));
        ui.settings.setHearing("here");
        QVERIFY(ui.inSettings("overhears")->isVisible());
        QVERIFY(about().startsWith("This needs something on this PC") && overhears().endsWith("it stops listening by itself."));
        // With the words written down its name is enough to go by.
        ui.fakes.voice.writes = true;
        ui.settings.setHearing("ai");
        QVERIFY(overhears().contains("when you say its name first") && !overhears().contains("stops listening"));
    }

    void saysWhereItsWordsGo() {
        Ui ui("codex");
        QVERIFY(ui.openSettings());
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(ui.inSettings("voice"));
        // With only a voice on this PC there is nothing to choose.
        QVERIFY(!ui.inSettings("voice")->isVisible());
        const auto about = [&](const char *name) {
            for (QQuickItem *item = ui.inSettings(name); item; item = item->parentItem())
                if (item->property("about").isValid())
                    return item->property("about").toString();
            return QString();
        };
        QVERIFY(about("speaks").contains("with a voice on this PC") && about("speaks").contains("something to explain or to ask"));
        ui.fakes.speaker.voices = {QVariantMap{{"id", "marin"}, {"name", "ChatGPT: Marin"}}, QVariantMap{{"id", "cove"}, {"name", "ChatGPT: Cove"}},
                                   QVariantMap{{"id", "here"}, {"name", "A voice on this PC"}}};
        emit ui.fakes.speaker.availableChanged();
        QVERIFY(ui.inSettings("voice")->isVisible());
        QCOMPARE(ui.inSettings("voice")->property("text").toString(), QString("ChatGPT: Marin"));
        QVERIFY(about("speaks").contains("go to OpenAI") && about("speaks").contains("something to explain or to ask"));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            ui.settingsWindow()->grabWindow().save(path + "/settings-voice.png");
        QMetaObject::invokeMethod(ui.inSettings("voice"), "picked", Q_ARG(QString, "cove"));
        QCOMPARE(ui.settings.voice(), QString("cove"));
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(ui.inSettings("whereWordsGo"));
        QVERIFY(ui.inSettings("whereWordsGo")->isVisible());
        ui.settings.setVoice("here");
        QVERIFY(!ui.inSettings("whereWordsGo")->isVisible());
        // What isn't one of them counts as not chosen.
        ui.settings.setVoice("somebody");
        QCOMPARE(ui.settings.voice(), QString("marin"));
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
        ui.look("ollama", true);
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
        ui.look("custom", true);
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
        ui.look("custom", true);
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

    // ---- The strip under the desktop's bar ----

    void nothingFallsOffTheStrip_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<QString>("how");
        for (const int width : {2560, 1440, 1024, 800, 640, 480})
            for (const char *how : {"plain", "long", "large", "reversed"})
                QTest::addRow("%d %s", width, how) << width << how;
    }
    void nothingFallsOffTheStrip() {
        QFETCH(int, width);
        QFETCH(QString, how);
        Longer longer;
        if (how == "long" || how == "reversed")
            QCoreApplication::installTranslator(&longer);
        const QFont usual = QGuiApplication::font();
        if (how == "large") {
            QFont wide = usual;
            wide.setStretch(130);
            QGuiApplication::setFont(wide);
        }
        QGuiApplication::setLayoutDirection(how == "reversed" ? Qt::RightToLeft : Qt::LeftToRight);
        const auto back = qScopeGuard([&] {
            QGuiApplication::setLayoutDirection(Qt::LeftToRight);
            QGuiApplication::setFont(usual);
            QCoreApplication::removeTranslator(&longer);
        });
        // What comes from elsewhere may be cut short; what Omargo says may not.
        const QStringList cut{"request", "ai", "model", "link", "next", "afterNext", "listener"};
        QStringList wrong;
        QList<QImage> pictures;
        Ui ui;
        ui.settings.setShowsRequest(true);
        ui.assistant.setDocked(true);
        for (const Scene &scene : scenes()) {
            playScene(ui, scene, width);
            const QQuickItem *strip = item(ui.panel()->contentItem(), "strip");
            QCOMPARE(ui.panel()->width(), width);
            QCOMPARE(ui.panel()->height(), int(strip->implicitHeight()));
            QList<QPair<QString, QRectF>> buttons;
            walk(strip, [&](QQuickItem *one) {
                const QRectF at = one->mapRectToScene(QRectF(0, 0, one->width(), one->height()));
                const QString name = scene.name + ": " + one->objectName() + " " + one->property("text").toString();
                if (one->inherits("QQuickText")) {
                    const bool over = one->property("truncated").toBool() || one->property("contentWidth").toReal() > one->width() + 1;
                    if (over && !cut.contains(one->objectName()))
                        wrong << name + " is cut off";
                    if (at.top() < 0 || at.bottom() > ui.panel()->height() + 1)
                        wrong << name + " is too high";
                }
                if (one->inherits("QQuickAbstractButton"))
                    buttons << qMakePair(name, at);
                if ((one->inherits("QQuickText") || one->inherits("QQuickAbstractButton")) && (at.left() < -1 || at.right() > width + 1))
                    wrong << name + QString(" is off the strip, from %1 to %2").arg(at.left()).arg(at.right());
            });
            for (int i = 0; i < buttons.size(); ++i)
                for (int j = 0; j < i; ++j)
                    if (buttons[i].second.adjusted(1, 1, -1, -1).intersects(buttons[j].second))
                        wrong << buttons[i].first + " lies over " + buttons[j].first;
            pictures << pictureOf(ui);
        }
        saveSheet(pictures, QString("strip-%1-%2").arg(how).arg(width));
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join('\n')));
    }

    // What fits on the line hangs under it as soon as it doesn't any more.
    void whatNoLongerFitsHangsUnderTheStrip() {
        Ui ui;
        ui.assistant.setDocked(true);
        playScene(ui, {"answer", "done", [](Ui &one) { one.set("answer", "Your next meeting is at half past three this afternoon."); }}, 2560);
        const QQuickItem *strip = item(ui.panel()->contentItem(), "strip"), *hang = item(strip, "hang"), *answer = item(strip, "answerView");
        QVERIFY(strip->property("briefly").toBool() && !hang->isVisible());
        ui.panel()->setWidth(480);
        QTRY_VERIFY(!strip->property("briefly").toBool());
        QTRY_VERIFY(hang->isVisible() && answer->isVisible() && answer->height() > 10);
        ui.panel()->setWidth(2560);
        QTRY_VERIFY(!hang->isVisible());
    }

    // Why Omargo itself waits can be read to the end, on the line or under it.
    void whyItWaitsCanBeReadToItsEnd() {
        const QString why = "Omargo can't type safely right now: it could set off your own shortcuts. Restart Omargo and try again.";
        Ui ui;
        ui.assistant.setDocked(true);
        for (const int width : {2560, 480}) {
            playScene(ui, {"waits", "paused", [why](Ui &one) { one.set("waitsFor", why); }}, width);
            QQuickItem *strip = item(ui.panel()->contentItem(), "strip");
            QCOMPARE(strip->property("explains").toBool(), width == 480);
            const QQuickItem *line = item(strip, "line"), *reason = item(strip, "reason");
            QVERIFY(line && !line->property("truncated").toBool());
            QCOMPARE(line->property("text").toString(), width == 480 ? QString("See below why") : why);
            QCOMPARE(reason && reason->isVisible(), width == 480);
            if (const QImage picture = pictureOf(ui); !picture.isNull())
                saveSheet({picture}, QString("strip-waits-%1").arg(width));
            if (width == 480)
                QCOMPARE(reason->property("title").toString(), why);
        }
        // Taking over yourself needs no explanation.
        playScene(ui, {"yours", "paused", [](Ui &one) { one.set("waitsFor", ""); }}, 480);
        QVERIFY(!item(ui.panel()->contentItem(), "strip")->property("explains").toBool());
    }

    void theStripCanBeReadInEveryTheme_data() {
        QTest::addColumn<QString>("colors");
        QTest::newRow("light") << "accent = \"#1e66f5\"\nbackground = \"#eff1f5\"\nforeground = \"#4c4f69\"\nred = \"#d20f39\"\nyellow = \"#df8e1d\"\n";
        QTest::newRow("pale") << "accent = \"#56949f\"\nbackground = \"#faf4ed\"\nforeground = \"#575279\"\nred = \"#eb6f92\"\nyellow = \"#f6c177\"\n";
        QTest::newRow("faint") << "accent = \"#505050\"\nbackground = \"#404040\"\nforeground = \"#8a8a8a\"\n";
    }
    void theStripCanBeReadInEveryTheme() {
        QFETCH(QString, colors);
        Ui ui;
        QVERIFY(QDir(ui.home.path()).mkpath("theme"));
        const QColor before = ui.theme.background();
        QVERIFY(write(ui.home.filePath("theme/colors.toml"), colors.toUtf8()));
        QTRY_VERIFY(ui.theme.background() != before);
        ui.settings.setShowsRequest(true);
        ui.assistant.setDocked(true);
        QStringList faint;
        QList<QImage> pictures;
        for (const Scene &scene : scenes()) {
            playScene(ui, scene, 1440);
            walk(item(ui.panel()->contentItem(), "strip"), [&](QQuickItem *one) {
                const QQuickItem *button = one;
                while (button && !button->inherits("QQuickAbstractButton"))
                    button = button->parentItem();
                // Words on the accent have a test of their own.
                if (!one->inherits("QQuickText") || (button && button->property("look").toString() == "main"))
                    return;
                const double clear = contrast(one->property("color").value<QColor>(), ui.theme.background());
                if (clear < 4.5)
                    faint << QString("%1: %2 %3").arg(scene.name, one->property("text").toString()).arg(clear);
            });
            pictures << pictureOf(ui);
        }
        saveSheet(pictures, QString("strip-theme-") + QTest::currentDataTag());
        QVERIFY2(faint.isEmpty(), qPrintable(faint.join('\n')));
    }

    void theStripHasOnePlaceOfItsOwn() {
        Ui ui;
        QVERIFY(ui.open());
        const LayerShellQt::Window *layer = layerOf(ui.panel());
        QCOMPARE(layer->scope(), QString("omargo-panel"));
        QCOMPARE(layer->exclusionZone(), 0);
        QCOMPARE(ui.panel()->width(), 560);
        ui.assistant.hide();

        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        QCOMPARE(layer->scope(), QString("omargo-bar"));
        QCOMPARE(layer->layer(), LayerShellQt::Window::LayerOverlay);
        QCOMPARE(layer->anchors(), LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight));
        QCOMPARE(layer->margins(), QMargins());
        QCOMPARE(layer->exclusionZone(), 56);
        QCOMPARE(ui.panel()->size(), QSize(1920, 56));
        QVERIFY(!ui.shows("box"));
        // What hangs under it moves no window.
        ui.set("answer", "One\n\nTwo\n\nThree");
        ui.assistant.become("done");
        QTRY_VERIFY(ui.panel()->height() > 100);
        QCOMPARE(layer->exclusionZone(), 56);
        // Beside it, clicks go to the window that is there.
        const QQuickItem *hang = onStrip(ui, "hang");
        QCOMPARE(ui.assistant.box, QRect(0, 0, 1920, 56));
        QCOMPARE(ui.assistant.hanging, QRectF(hang->position(), hang->size()).toRect());
        const QRegion input = ui.panel()->mask();
        QVERIFY(input.contains(QPoint(5, 20)));
        QVERIFY(input.contains(QPoint(hang->x() + 20, 80)));
        QVERIFY(!input.contains(QPoint(hang->x() - 20, 80)));
        QVERIFY(!input.contains(QPoint(hang->x() + hang->width() + 20, 80)));

        ui.assistant.hide();
        QCOMPARE(ui.assistant.box, QRect());
        QVERIFY(ui.assistant.hanging.isEmpty());
    }

    // A window tells nothing of the size it gets while it is hidden, and going by the
    // height of the small panel no label would come near what it is about.
    void theStripComesBackAsHighAsItIs() {
        Ui ui;
        for (int time = 0; time < 3; ++time) {
            ui.assistant.setDocked(true);
            ui.panel()->setHeight(900);
            QVERIFY(ui.open());
            QCOMPARE(ui.panel()->property("taken").toInt(), 56);
            QCOMPARE(ui.assistant.box, QRect(0, 0, 1920, 56));
            ui.assistant.hide();
            ui.assistant.setDocked(false);
            QVERIFY(ui.open());
            QCOMPARE(ui.panel()->property("boxTarget").toRect().width(), 560);
            QCOMPARE(ui.assistant.box.x(), 680);
            ui.assistant.hide();
        }
    }

    // What the user goes on typing while Omargo thinks is no part of the task: it would be
    // sent with their next Enter, from a field that they can't see.
    void aFieldThatIsNotThereTakesNoKeys_data() {
        QTest::addColumn<bool>("docked");
        QTest::newRow("strip") << true;
        QTest::newRow("small panel") << false;
    }
    void aFieldThatIsNotThereTakesNoKeys() {
        QFETCH(bool, docked);
        Ui ui;
        ui.assistant.setDocked(docked);
        const auto field = [&] { return docked ? onStrip(ui, "field") : ui.find("field"); };
        QVERIFY(ui.open());
        QTRY_VERIFY(field()->hasActiveFocus());
        Ui::type(ui.panel(), "where is it");
        // The keyboard is still here for a moment.
        ui.assistant.asked = "thinking";
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), (QStringList{"prepare", "ask where is it"}));
        QTRY_VERIFY(!field()->isVisible());
        Ui::type(ui.panel(), "see you");
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList());
        QCOMPARE(field()->property("text").toString(), QString());
        // To add something it is there again, with the keyboard in it.
        ui.panel()->setProperty("adding", true);
        QMetaObject::invokeMethod(ui.panel(), "focusRight");
        QTRY_VERIFY(field()->hasActiveFocus());
        Ui::type(ui.panel(), "and");
        QCOMPARE(field()->property("text").toString(), QString("and"));
    }

    // Somebody talks in the room, or a video does, right after they opened it to type. The
    // field went, and what they typed then was gone, or went to the window behind.
    void talkInTheRoomLeavesTheField_data() { aFieldThatIsNotThereTakesNoKeys_data(); }
    void talkInTheRoomLeavesTheField() {
        QFETCH(bool, docked);
        Ui ui;
        ui.assistant.setDocked(docked);
        const auto field = [&] { return docked ? onStrip(ui, "field") : ui.find("field"); };
        QVERIFY(ui.open());
        QTRY_VERIFY(field()->hasActiveFocus());
        ui.assistant.becomeHere("thinking");
        QTest::qWait(50);
        QVERIFY(field()->isVisible() && field()->hasActiveFocus());
        Ui::type(ui.panel(), "write to alex");
        ui.assistant.becomeHere("ready");
        QTRY_VERIFY(field()->hasActiveFocus());
        QCOMPARE(field()->property("text").toString(), QString("write to alex"));
    }

    void afterTheTaskTheFieldIsForANewOne() {
        Ui ui;
        ui.assistant.setDocked(true);
        ui.set("request", "where is it");
        QVERIFY(ui.open("thinking"));
        ui.assistant.show();
        QTRY_VERIFY(ui.panel()->property("adding").toBool());
        QTRY_COMPARE(stripSays(ui, "placeholder"), QString("Add something to this"));
        for (const char *after : {"done", "problem"}) {
            ui.panel()->setProperty("adding", true);
            ui.assistant.state = after;
            emit ui.assistant.stateChanged();
            QVERIFY(!ui.panel()->property("adding").toBool());
            QTRY_COMPARE(stripSays(ui, "placeholder"), QString("Ask, or tell me what to do"));
            QTest::keyClick(ui.panel(), Qt::Key_Up);
            QCOMPARE(stripSays(ui, "field"), QString("where is it"));
            onStrip(ui, "field")->setProperty("text", "");
            ui.assistant.state = "thinking";
            emit ui.assistant.stateChanged();
        }
    }

    // Enter means "No", and that has to be seen, wherever the question is.
    void theFocusOnNoIsSeen() {
        Ui ui;
        ui.assistant.setDocked(true);
        const auto seen = [&] { return onStrip(ui, "no")->hasActiveFocus() && onStrip(ui, "no")->property("visualFocus").toBool(); };
        const QVariantMap brief = yesOrNo("Delete 3 files?", "From Downloads"), lengthy = yesOrNo("Run this command?", QString("echo and some more ").repeated(30));
        for (const QVariantMap &question : {brief, lengthy, brief}) {
            QVERIFY(ui.open("acting"));
            ui.set("confirmation", question);
            QVERIFY(ui.open("confirming"));
            QCOMPARE(stripShows(ui, "questionTitle"), question == lengthy);
            QVERIFY(seen());
            if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
                ui.panel()->grabWindow().save(path + (question == lengthy ? "/strip-no-hangs.png" : "/strip-no.png"));
        }
        // There is less room for it.
        ui.panel()->setWidth(420);
        QTRY_VERIFY(stripShows(ui, "questionTitle"));
        QTRY_VERIFY(seen());

        // The keyboard comes after the question, as it does on the desktop.
        QVERIFY(ui.openSettings());
        for (const QVariantMap &question : {lengthy, brief}) {
            ui.assistant.become("acting");
            ui.settingsWindow()->requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(ui.settingsWindow()));
            ui.set("confirmation", question);
            ui.assistant.become("confirming");
            QTest::qWait(50);
            QVERIFY(!onStrip(ui, "no")->hasActiveFocus());
            ui.panel()->requestActivate();
            QTRY_VERIFY(seen());
        }
    }

    // It would cover what it points at, but the windows made room for it.
    void theStripDoesNotDodge() {
        Ui ui;
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        QSignalSpy visibility(ui.panel(), &QWindow::visibleChanged);
        ui.set("marks", QVariantList{mark("box", QRect(900, 20, 100, 30), "Here")});
        QTest::qWait(50);
        QCOMPARE(visibility.size(), 0);
        QVERIFY(!ui.panel()->property("low").toBool());
    }

    void aDraftSurvivesTheOtherFace() {
        Ui ui;
        QVERIFY(ui.open());
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        Ui::type(ui.panel(), "write to alex");
        ui.taken();
        // It turns out of sight: a surface keeps the name it was made with.
        QList<QPair<bool, QString>> seen;
        connect(ui.panel(), &QWindow::visibleChanged, this, [&](bool visible) { seen << qMakePair(visible, layerOf(ui.panel())->scope()); });
        const auto done = qScopeGuard([&] { disconnect(ui.panel(), &QWindow::visibleChanged, this, nullptr); });
        ui.assistant.setDocked(true);
        QTRY_COMPARE(seen, (QList<QPair<bool, QString>>{{false, "omargo-panel"}, {true, "omargo-bar"}}));
        QCOMPARE(stripSays(ui, "field"), QString("write to alex"));
        QCOMPARE(ui.text("field"), QString());
        QVERIFY(ui.assistant.draft);
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        Ui::type(ui.panel(), "!");
        // It was got ready for this request already.
        QCOMPARE(ui.taken(), QStringList());

        ui.assistant.setDocked(false);
        QTRY_VERIFY(ui.panel()->isVisible());
        QCOMPARE(ui.text("field"), QString("write to alex!"));
        QCOMPARE(stripSays(ui, "field"), QString());
        QTRY_VERIFY(ui.find("field")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"ask write to alex!"});
        QVERIFY(!ui.assistant.draft);
    }

    void warmingUpTakesNoPlace() {
        Ui ui;
        ui.assistant.docked = true;
        QList<int> zones;
        connect(ui.panel(), &QWindow::visibleChanged, this, [&](bool visible) { if (visible) zones << layerOf(ui.panel())->exclusionZone(); });
        const auto done = qScopeGuard([&] { disconnect(ui.panel(), &QWindow::visibleChanged, this, nullptr); });
        QSignalSpy drawn(ui.panel(), &QQuickWindow::frameSwapped);
        QRegion input;
        const auto stop = connect(ui.panel(), &QQuickWindow::frameSwapped, this, [&] { input = ui.panel()->mask(); });
        const auto stopped = qScopeGuard([&] { disconnect(stop); });
        QMetaObject::invokeMethod(ui.panel(), "warmUp");
        QVERIFY(ui.panel()->isVisible());
        QCOMPARE(layerOf(ui.panel())->keyboardInteractivity(), LayerShellQt::Window::KeyboardInteractivityNone);
        QCOMPARE(ui.assistant.box, QRect());
        // The strip is drawn along with it, too faint to see.
        QVERIFY(stripShows(ui, "stripRow"));
        QVERIFY(item(ui.panel()->contentItem(), "strip")->opacity() < .002);
        QTRY_VERIFY(!ui.panel()->isVisible());
        QVERIFY(!drawn.isEmpty());
        // No click ends in it: the only spot that takes one is outside of it.
        QCOMPARE(input, QRegion(-1, -1, 1, 1));
        QCOMPARE(zones, QList<int>{0});
        // And then it opens as itself.
        QVERIFY(ui.open());
        QCOMPARE(zones, (QList<int>{0, 56}));
        QCOMPARE(item(ui.panel()->contentItem(), "strip")->opacity(), 1.0);
    }

    // Qt makes up a monitor without a size when the last one goes, and a surface as
    // wide as that ends the connection to the compositor.
    void withoutAMonitorThereIsNoSurface() {
        Ui ui;
        const auto chosen = [&](const QVariantList &screens) {
            QVariant result;
            QMetaObject::invokeMethod(ui.panel(), "choose", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, QVariant(screens)));
            return result;
        };
        const QVariantMap none{{"name", ""}, {"width", 0}, {"height", 0}}, real{{"name", "real"}, {"width", 1920}, {"height", 1080}};
        QVERIFY(chosen({}).isNull());
        QVERIFY(chosen({none}).isNull());
        QCOMPARE(chosen({none, real}).toMap().value("name").toString(), QString("real"));
        ui.panel()->setProperty("monitor", QVariant::fromValue(nullptr));
        QMetaObject::invokeMethod(ui.panel(), "warmUp");
        QVERIFY(!ui.panel()->isVisible());
    }

    void thePlaceComesFromTheCompositor() {
        Compositor hyprland;
        Ui ui;
        auto *place = ui.engine.rootContext()->contextProperty("panelWindow").value<PanelWindow *>();
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        // Not there yet, or without a size while it is being made: then nobody is told a place.
        QTRY_VERIFY(hyprland.asked > 0);
        hyprland.put("omargo-bar", QRect(0, 0, 0, 0));
        place->happened("openlayer", "omargo-bar");
        QTRY_COMPARE(hyprland.asked, 2);
        QTest::qWait(50);
        QCOMPARE(ui.assistant.box, QRect());

        hyprland.put("omargo-bar", QRect(0, 26, 1920, 56));
        place->happened("openlayer", "omargo-bar");
        QTRY_COMPARE(ui.assistant.box, QRect(0, 26, 1920, 56));

        // The desktop's own bar goes, and comes back.
        hyprland.put("omargo-bar", QRect(0, 0, 1920, 56));
        place->happened("closelayer", "omarchy-bar");
        QTRY_COMPARE(ui.assistant.box, QRect(0, 0, 1920, 56));
        hyprland.put("omargo-bar", QRect(0, 30, 1920, 56));
        place->happened("openlayer", "omarchy-bar");
        QTRY_COMPARE(ui.assistant.box, QRect(0, 30, 1920, 56));
        // The arrow of Omargo itself moves nothing, and comes with every task.
        const int asked = hyprland.asked;
        place->happened("openlayer", "omargo-overlay");
        QTest::qWait(50);
        QCOMPARE(hyprland.asked, asked);

        // Another monitor, or another size of this one.
        for (const char *event : {"monitoradded", "monitorremoved", "configreloaded"}) {
            static int y = 40;
            hyprland.put("omargo-bar", QRect(0, ++y, 1920, 56));
            place->happened(event, "");
            QTRY_COMPARE(ui.assistant.box, QRect(0, y, 1920, 56));
        }

        ui.assistant.hide();
        QCOMPARE(ui.assistant.box, QRect());
        const int hidden = hyprland.asked;
        place->happened("closelayer", "omarchy-bar");
        QTest::qWait(50);
        QCOMPARE(hyprland.asked, hidden);
        // Where it was last time is a guess; only the answer counts.
        hyprland.layers = "{}";
        QVERIFY(ui.open());
        QTRY_VERIFY(hyprland.asked > hidden);
        QTest::qWait(50);
        QCOMPARE(ui.assistant.box, QRect());
    }

    void aQuestionOnTheStrip() {
        Ui ui;
        ui.assistant.setDocked(true);
        ui.set("confirmation", yesOrNo("Delete 3 files?", "From Downloads"));
        QVERIFY(ui.open("confirming"));
        // All of it on the line, with nothing else to press.
        QCOMPARE(ui.panel()->height(), 56);
        QVERIFY(stripShows(ui, "flatTitle") && stripShows(ui, "flatDetail"));
        QCOMPARE(stripSays(ui, "flatTitle"), QString("Delete 3 files?"));
        QCOMPARE(stripSays(ui, "yes"), QString("Delete"));
        for (const char *other : {"stop", "more", "gear", "close", "field"})
            QVERIFY2(!stripShows(ui, other), other);
        QTRY_VERIFY(onStrip(ui, "no")->hasActiveFocus());
        // Too soon to be meant.
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        Ui::click(onStrip(ui, "yes"));
        QCOMPARE(ui.taken(), QStringList());
        onStrip(ui, "no")->forceActiveFocus();
        QTest::qWait(700);

        // It no longer fits, so it is somewhere else, and starts over there.
        ui.panel()->setWidth(420);
        QTRY_VERIFY(stripShows(ui, "questionTitle"));
        QVERIFY(!stripShows(ui, "flatTitle"));
        QVERIFY(ui.panel()->height() > 100);
        onStrip(ui, "yes")->forceActiveFocus();
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList());
        onStrip(ui, "no")->forceActiveFocus();
        QTest::qWait(700);
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm no"});
        // Counting down is the same question, and Tab goes to the other answer.
        ui.set("confirmation", yesOrNo("Delete 3 files?", "From Downloads", 29));
        QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QVERIFY(onStrip(ui, "yes")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm yes"});
        QTest::keyClick(ui.panel(), Qt::Key_Escape);
        QCOMPARE(ui.taken(), QStringList{"stop"});
    }

    // A yes that doesn't count is told so on the spot, and the clock starts again.
    void saysWhenAnAnswerDidntCount_data() {
        QTest::addColumn<bool>("strip");
        QTest::newRow("panel") << false;
        QTest::newRow("strip") << true;
    }
    void saysWhenAnAnswerDidntCount() {
        QFETCH(bool, strip);
        Ui ui;
        ui.assistant.setDocked(strip);
        QVariantMap question = yesOrNo("Delete 3 files?", "From Downloads", 30);
        question["note"] = "Click or press a key for this one.";
        question["missed"] = 0;
        ui.set("confirmation", question);
        QVERIFY(ui.open("confirming"));
        const auto note = [&] { return strip ? onStrip(ui, "questionNote") : ui.find("questionNoteBelow"); };
        QTRY_VERIFY(note() && note()->isVisible());
        QCOMPARE(note()->property("text").toString(), QString("Click or press a key for this one."));
        const QColor before = note()->property("color").value<QColor>();
        QTest::qWait(700);
        question["seconds"] = 3;
        ui.set("confirmation", question);
        for (int time = 1; time <= 2; ++time) {
            question["note"] = "I heard you, but this one takes a click or a key.";
            question["missed"] = time;
            question["seconds"] = 30;
            ui.set("confirmation", question);
            QCOMPARE(note()->property("text").toString(), QString("I heard you, but this one takes a click or a key."));
            QVERIFY(note()->isVisible() && note()->property("color").value<QColor>() != before);
            // Also the second time something happens there.
            QVERIFY(note()->opacity() < 0.9);
            QTRY_COMPARE(note()->opacity(), 1.0);
            QVERIFY(!note()->property("truncated").toBool());
        }
        // It is still the same question, so a key does what it did.
        QTRY_VERIFY((strip ? onStrip(ui, "no") : ui.find("no"))->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"confirm no"});
    }

    // Enter for what was being typed is no answer to what comes in its place.
    void anEarlierEnterSaysNothingToTheStrip() {
        Ui ui;
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        QTest::keyPress(ui.panel(), Qt::Key_Return);
        ui.set("confirmation", yesOrNo("Delete 3 files?", "From Downloads"));
        ui.assistant.become("confirming");
        QTest::keyRelease(ui.panel(), Qt::Key_Return);
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList());
    }

    void whatDoesNotFitTheLineHangsAsAWhole_data() {
        QTest::addColumn<QString>("title");
        QTest::addColumn<QString>("detail");
        QTest::newRow("long detail") << "Run this command?" << QString("tar --exclude=node_modules ").repeated(9);
        QTest::newRow("long title") << QString("Send this message to everybody there is? ").repeated(6) << "";
        QTest::newRow("two lines") << "Send this message?" << "To alex\nHello";
        QTest::newRow("a line of another kind") << "Send this message?" << QString("To alex") + QChar(0x2028) + "And to all the others";
        QTest::newRow("hundreds of lines") << "Run this command?" << QString("one more line\n").repeated(300);
    }
    void whatDoesNotFitTheLineHangsAsAWhole() {
        QFETCH(QString, title);
        QFETCH(QString, detail);
        Ui ui;
        ui.assistant.setDocked(true);
        QVERIFY(ui.open("acting"));
        ui.set("confirmation", yesOrNo(title, detail));
        ui.assistant.become("confirming");
        // From the first moment.
        QVERIFY(!stripShows(ui, "flatTitle"));
        QTRY_VERIFY(stripShows(ui, "questionTitle"));
        QCOMPARE(stripSays(ui, "questionTitle"), title);
        QCOMPARE(stripSays(ui, "questionDetail"), detail);
        // As it is drawn, which is after the parts have got their places.
        QTRY_VERIFY(!onStrip(ui, "questionTitle")->property("truncated").toBool());
        QTRY_VERIFY(!onStrip(ui, "questionDetail")->property("truncated").toBool());
        QTest::qWait(50);
        const QQuickItem *reading = onStrip(ui, "questionReading"), *yes = onStrip(ui, "yes");
        QVERIFY(yes->mapToScene(QPointF(0, yes->height())).y() < ui.panel()->height());
        QVERIFY(ui.panel()->height() < 1080 - 56);
        QTRY_VERIFY(onStrip(ui, "no")->hasActiveFocus());
        for (int i = 0; i < 200; ++i)
            QTest::keyClick(ui.panel(), Qt::Key_PageDown);
        if (reading->isVisible())
            QVERIFY(reading->property("contentY").toReal() + reading->height() >= reading->property("contentHeight").toReal() - 1);
    }

    void anAnswerIsOnTheLineOrHangs_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("onTheLine");
        QTest::newRow("short") << "The calculator is open." << true;
        QTest::newRow("a sum") << "That is 3 * 4 = 12." << false;
        QTest::newRow("bold") << "It is under **Look**." << false;
        QTest::newRow("link") << "See https://example.org/look" << false;
        QTest::newRow("list") << "- One" << false;
        QTest::newRow("numbered") << "1. One" << false;
        QTest::newRow("two lines") << "One\nTwo" << false;
        QTest::newRow("long") << QString("More to say. ").repeated(20) << false;
    }
    void anAnswerIsOnTheLineOrHangs() {
        QFETCH(QString, answer);
        QFETCH(bool, onTheLine);
        Ui ui;
        ui.assistant.setDocked(true);
        ui.set("answer", answer);
        QVERIFY(ui.open("done"));
        QCOMPARE(stripShows(ui, "told"), onTheLine);
        QCOMPARE(stripShows(ui, "answerView"), !onTheLine);
        QCOMPARE(ui.panel()->height() == 56, onTheLine);
        // Either way the next one can be typed at once, and this one copied.
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        QGuiApplication::clipboard()->clear();
        Ui::click(onStrip(ui, onTheLine ? "copyTold" : "copy"));
        QVERIFY(QGuiApplication::clipboard()->text().contains(onTheLine ? answer : answer.left(3).remove(QRegularExpression("[-\\d.* ]")).left(1)));
    }

    void anAnswerBeingWrittenHangsAndMovesNothing() {
        Ui ui;
        ui.assistant.setDocked(true);
        QVERIFY(ui.open("thinking"));
        QCOMPARE(ui.panel()->height(), 56);
        const QPointF stop = onStrip(ui, "stop")->mapToScene(QPointF());
        QString answer;
        QSignalSpy visibility(ui.panel(), &QWindow::visibleChanged);
        for (int i = 0; i < 30; ++i) {
            answer += "Some more of it. ";
            ui.set("answer", answer);
            QCOMPARE(onStrip(ui, "stop")->mapToScene(QPointF()), stop);
        }
        QTRY_VERIFY(ui.panel()->height() > 80);
        QVERIFY(!stripShows(ui, "told"));
        QCOMPARE(stripSays(ui, "line"), QString("Answering…"));
        QCOMPARE(layerOf(ui.panel())->exclusionZone(), 56);
        QCOMPARE(visibility.size(), 0);
    }

    // What has hung there from its first word on doesn't move when it is finished.
    void anAnswerStaysWhereItBegan_data() {
        QTest::addColumn<bool>("reversed");
        QTest::addColumn<bool>("request");
        QTest::newRow("alone") << false << false;
        QTest::newRow("after the request") << false << true;
        QTest::newRow("reversed") << true << true;
    }
    void anAnswerStaysWhereItBegan() {
        QFETCH(bool, reversed);
        QFETCH(bool, request);
        QGuiApplication::setLayoutDirection(reversed ? Qt::RightToLeft : Qt::LeftToRight);
        const auto back = qScopeGuard([] { QGuiApplication::setLayoutDirection(Qt::LeftToRight); });
        const auto edge = [&](const QQuickItem *of) { return of->mapToScene(QPointF(reversed ? of->width() : 0, 0)).x(); };
        Ui ui;
        ui.settings.setShowsRequest(request);
        ui.set("request", "Where do I find the dark mode?");
        ui.assistant.setDocked(true);
        for (const int width : {2560, 1440, 1024}) {
            ui.assistant.become("thinking");
            QVERIFY(QTest::qWaitForWindowExposed(ui.panel()));
            ui.panel()->setWidth(width);
            ui.set("answer", "It is under **Look**, in the settings:\n\n1. Open Settings\n2. Choose *Look*");
            QTRY_VERIFY(stripShows(ui, "answerView"));
            QTest::qWait(40);
            const QRectF hang(onStrip(ui, "hang")->x(), 0, onStrip(ui, "hang")->width(), 1);
            const QPointF words = onStrip(ui, "answerView")->mapToScene(QPointF());
            ui.assistant.become("done");
            ui.panel()->setWidth(width);
            QTRY_VERIFY(stripShows(ui, "field"));
            QTest::qWait(40);
            QCOMPARE(QRectF(onStrip(ui, "hang")->x(), 0, onStrip(ui, "hang")->width(), 1), hang);
            QCOMPARE(onStrip(ui, "answerView")->mapToScene(QPointF()), words);
            // Right under the field.
            QCOMPARE(edge(onStrip(ui, "answerView")), edge(onStrip(ui, "frame")));
            ui.assistant.hide();
        }
    }

    void severalLinesHangUnderTheStrip() {
        Ui ui;
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        Ui::type(ui.panel(), "one");
        const QPointF before = onStrip(ui, "field")->mapToScene(QPointF());
        QCOMPARE(ui.panel()->height(), 56);
        for (const char *line : {"two", "three"}) {
            QTest::keyClick(ui.panel(), Qt::Key_Return, Qt::ShiftModifier);
            Ui::type(ui.panel(), line);
        }
        QTRY_VERIFY(ui.panel()->height() > 80);
        QCOMPARE(onStrip(ui, "field")->mapToScene(QPointF()), before);
        const QQuickItem *frame = onStrip(ui, "frame");
        QVERIFY(frame->mapToScene(QPointF(0, frame->height())).y() < ui.panel()->height());
        QVERIFY(ui.panel()->mask().contains(frame->mapToScene(QPointF(20, frame->height() - 2)).toPoint()));
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), (QStringList{"prepare", "ask one\ntwo\nthree"}));
        QTRY_COMPARE(ui.panel()->height(), 56);
    }

    void theButtonsOfTheStrip() {
        Ui ui;
        ui.settings.setSidebar(true);
        ui.assistant.setDocked(true);
        QVERIFY(ui.open("hearing"));
        ui.assistant.listening = true;
        emit ui.assistant.listeningChanged();
        // To stop hearing is not to stop a task.
        QVERIFY(stripShows(ui, "deaf") && !stripShows(ui, "stop"));
        QCOMPARE(stripSays(ui, "deaf"), QString("Stop listening"));
        Ui::click(onStrip(ui, "pen"));
        QCOMPARE(ui.taken(), QStringList{"show"});
        QSignalSpy sidebar(ui.panel(), SIGNAL(sidebarWanted()));
        Ui::click(onStrip(ui, "sidebar"));
        QCOMPARE(sidebar.size(), 1);
        Ui::click(onStrip(ui, "deaf"));
        QCOMPARE(ui.taken(), QStringList{"don't listen"});

        QVERIFY(ui.open("acting"));
        QVERIFY(stripShows(ui, "stop") && !stripShows(ui, "deaf") && !stripShows(ui, "close"));
        Ui::click(onStrip(ui, "stop"));
        QCOMPARE(ui.taken(), QStringList{"stop"});
        Ui::click(onStrip(ui, "more"));
        QCOMPARE(ui.taken(), QStringList{"show"});
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        QVERIFY(stripShows(ui, "stop"));
        Ui::type(ui.panel(), "in blue");
        ui.taken();
        QTest::qWait(50);
        Ui::click(onStrip(ui, "run"));
        QCOMPARE(ui.taken(), QStringList{"ask in blue"});

        QVERIFY(ui.open("paused"));
        QCOMPARE(stripSays(ui, "line"), QString("You used the mouse or keyboard"));
        Ui::click(onStrip(ui, "resume"));
        QCOMPARE(ui.taken(), QStringList{"resume"});
        ui.set("toldToWait", true);
        emit ui.assistant.stateChanged();
        QCOMPARE(stripSays(ui, "line"), QString("Waiting for you"));

        QVERIFY(ui.open());
        Ui::click(onStrip(ui, "close"));
        QCOMPARE(ui.taken(), QStringList{"putAway"});
        ui.settings.setSidebar(false);
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        QVERIFY(!stripShows(ui, "sidebar"));
        Ui::click(onStrip(ui, "gear"));
        QCOMPARE(ui.taken(), QStringList{"hide"});
        QTRY_VERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
    }

    // Whoever wants to stop goes where "Stop" has been all the time.
    void stopKeepsItsPlace() {
        Ui ui;
        ui.settings.setSidebar(true);
        ui.assistant.setDocked(true);
        for (const int width : {2560, 1440, 1024, 640}) {
            playScene(ui, {"acting", "acting", [](Ui &one) { one.set("step", "Fill in the subject"); }}, width);
            const QRectF stop = onStrip(ui, "stop")->mapRectToScene(QRectF(0, 0, onStrip(ui, "stop")->width(), 36));
            QVERIFY(stop.right() > width - 40);
            for (const char *state : {"acting", "paused"}) {
                ui.assistant.become(state);
                ui.panel()->setProperty("adding", true);
                ui.panel()->setWidth(width);
                QTest::qWait(40);
                QVERIFY(stripShows(ui, "close"));
                QCOMPARE(onStrip(ui, "stop")->mapRectToScene(QRectF(0, 0, onStrip(ui, "stop")->width(), 36)), stop);
            }
            ui.panel()->setProperty("adding", false);
            ui.assistant.hide();
        }
    }

    // With nothing to send it is there, and can be read, but it isn't what the eye goes to.
    void runStandsOutOnceThereIsSomethingToSend() {
        Ui ui;
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        const QQuickItem *run = onStrip(ui, "run");
        QCOMPARE(run->property("look").toString(), QString("plain"));
        QCOMPARE(run->opacity(), 1.0);
        QVERIFY(contrast(run->property("ink").value<QColor>(), ui.theme.background()) >= 4.5);
        const qreal width = run->width();
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        Ui::type(ui.panel(), "a");
        QCOMPARE(run->property("look").toString(), QString("main"));
        QCOMPARE(run->property("ink").value<QColor>(), ui.theme.property("accentForeground").value<QColor>());
        QCOMPARE(run->width(), width);
    }

    // Between other small words nobody would see that these can be pressed.
    void theButtonsOfTheDebugLogHaveAnEdgeOnTheStrip() {
        Ui ui;
        ui.fakes.debugLog.setProperty("path", "/nowhere/omargo-debug-1.log");
        ui.fakes.debugLog.setProperty("on", true);
        ui.assistant.setDocked(true);
        playScene(ui, {"logged", "ready", [](Ui &) {}}, 2560);
        for (const char *name : {"notRight", "readLog"}) {
            QTRY_VERIFY(stripShows(ui, name));
            QCOMPARE(onStrip(ui, name)->property("look").toString(), QString("plain"));
        }
    }

    // On a wide monitor there is room for it beside the field.
    void aHintIsOneLineWhereThereIsRoom() {
        Ui ui;
        ui.assistant.setDocked(true);
        for (const int width : {2560, 1600}) {
            playScene(ui, {"typing", "ready", [](Ui &one) { onStrip(one, "field")->setProperty("text", "Send Alex the sales report"); }}, width);
            QTRY_VERIFY(stripShows(ui, "hint"));
            QVERIFY(stripSays(ui, "hint").contains("Shift+Enter"));
            QCOMPARE(onStrip(ui, "hint")->property("lineCount").toInt(), 1);
        }
    }

    void withoutAnAiTheStripKeepsWhatWasWritten() {
        Ui ui("");
        ui.assistant.setDocked(true);
        QVERIFY(ui.open());
        QCOMPARE(stripSays(ui, "helping"), QString("Choose an AI"));
        QVERIFY(stripShows(ui, "helping"));
        QTRY_VERIFY(onStrip(ui, "field")->hasActiveFocus());
        Ui::type(ui.panel(), "tidy up");
        QTest::keyClick(ui.panel(), Qt::Key_Return);
        QCOMPARE(ui.taken(), (QStringList{"prepare", "hide"}));
        QTRY_VERIFY(ui.settingsWindow() && ui.settingsWindow()->isVisible());
        ui.settings.setProvider("ollama");
        QVERIFY(ui.open());
        QCOMPARE(stripSays(ui, "field"), QString("tidy up"));
    }

    void whatTheMicrophoneDoes() {
        Ui ui;
        ui.assistant.setDocked(true);
        ui.assistant.listening = true;
        emit ui.assistant.listeningChanged();
        QVERIFY(ui.open("hearing"));
        QCOMPARE(stripSays(ui, "hearing"), QString("Listening. Just say it."));
        QCOMPARE(stripSays(ui, "listenerLabel"), QString("Your voice stays"));
        QCOMPARE(stripSays(ui, "listener"), QString("on this PC"));
        ui.set("nameFirst", true);
        emit ui.assistant.stateChanged();
        QCOMPARE(stripSays(ui, "hearing"), QString("Say “Omargo” first"));
        const QHash<QString, QString> obstacles{{"muted", "I hear nothing. Is your microphone on?"}, {"taken", "Another app uses the microphone"}, {"gone", "No microphone. Is it connected?"}};
        for (auto it = obstacles.begin(); it != obstacles.end(); ++it) {
            ui.fakes.voice.setProperty("obstacle", it.key());
            QCOMPARE(stripSays(ui, "hearing"), it.value());
            QVERIFY(!onStrip(ui, "wave")->property("live").toBool());
        }
        // Until its name is said, nothing of it goes to an AI that understands speech itself.
        ui.fakes.voice.setProperty("obstacle", "");
        ui.settings.setHearing("ai");
        ui.providers.change("ollama", {{"hears", true}});
        QCOMPARE(stripSays(ui, "listenerLabel"), QString("Your voice stays"));
        QCOMPARE(stripSays(ui, "listener"), QString("on this PC"));
        ui.set("nameFirst", false);
        emit ui.assistant.stateChanged();
        QCOMPARE(stripSays(ui, "listener"), QString("on this PC, with Ollama"));
    }

    void whatTheStripLeavesOutFirst() {
        Ui ui;
        ui.settings.setShowsRequest(true);
        ui.assistant.setDocked(true);
        // Longer than the name above it, or it would take no room to leave out.
        ui.providers.change("ollama", {{"model", "seer-vision:30b-long"}});
        ui.set("request", "Send Alex the sales report");
        QVERIFY(ui.open("acting"));
        ui.set("step", "Fill in the subject");
        ui.set("stepCount", 1);
        ui.assistant.expect({"Type the message", "Click “Send”"});
        const QStringList order{"request", "afterNext", "next", "model", "lineLabel"};
        QSet<int> seen;
        for (int width = 2560; width >= 380; width -= 10) {
            ui.panel()->setWidth(width);
            QCoreApplication::processEvents();
            if (width == 2560)
                QTRY_VERIFY(!onStrip(ui, "request")->property("truncated").toBool());
            // Whatever is gone, all that goes before it is gone too.
            int gone = 0;
            while (gone < order.size() && !stripShows(ui, order[gone]))
                ++gone;
            for (int i = gone; i < order.size(); ++i)
                QVERIFY2(stripShows(ui, order[i]), qPrintable(QString("%1 is gone too soon at %2").arg(order[i]).arg(width)));
            seen << gone;
            QVERIFY(stripShows(ui, "line") && stripShows(ui, "stop"));
            QVERIFY(!onStrip(ui, "line")->property("truncated").toBool());
            QVERIFY(onStrip(ui, "stop")->mapToScene(QPointF(onStrip(ui, "stop")->width(), 0)).x() <= width);
        }
        // One by one, and not all at the first pinch.
        QCOMPARE(seen.size(), order.size() + 1);
        // Without its words a button still has a name.
        QCOMPARE(QAccessible::queryAccessibleInterface(onStrip(ui, "more"))->text(QAccessible::Name), QString("Add instruction"));

        ui.panel()->setWidth(1920);
        QTRY_VERIFY(stripShows(ui, "next") && stripShows(ui, "model") && stripShows(ui, "request"));
        ui.settings.setShowsNext(false);
        ui.settings.setShowsModel(false);
        ui.settings.setShowsRequest(false);
        QTRY_VERIFY(!stripShows(ui, "next") && !stripShows(ui, "afterNext") && !stripShows(ui, "model") && !stripShows(ui, "request"));
        ui.assistant.listening = true;
        emit ui.assistant.listeningChanged();
        QVERIFY(stripShows(ui, "wave"));
        ui.settings.setShowsLevels(false);
        QVERIFY(!stripShows(ui, "wave"));
    }

    // The whole task on one line: what is done, what is in hand and what still comes.
    void thePlanOnTheStrip_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("done");
        QTest::addColumn<int>("coming");
        // In letters as wide as those of this PC. In wider ones there is room for less.
        QTest::newRow("2560") << 2560 << 2 << 3;
        QTest::newRow("1920") << 1920 << 2 << 3;
        QTest::newRow("1440") << 1440 << 0 << 3;
        QTest::newRow("1024") << 1024 << 0 << 1;
        QTest::newRow("640") << 640 << 0 << 0;
    }
    void thePlanOnTheStrip() {
        QFETCH(int, width);
        QFETCH(int, done);
        QFETCH(int, coming);
        Ui ui;
        ui.assistant.setDocked(true);
        ui.providers.change("ollama", {{"model", "seer-vision:30b"}});
        ui.assistant.follow({"Open the mail", "Find the report", "Write to Alex", "Add the report", "Check the address", "Ask before sending"}, 2);
        ui.set("stepCount", 4);
        ui.set("step", "Filling in who it is for");
        QVERIFY(ui.open("acting"));
        ui.panel()->setWidth(width);
        QCoreApplication::processEvents();
        QTRY_COMPARE(stripSays(ui, "line"), QString("Write to Alex"));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            ui.panel()->grabWindow().save(path + QString("/plan-%1.png").arg(width));
        int before = 0, after = stripShows(ui, "next") + stripShows(ui, "afterNext");
        while (stripShows(ui, "done-" + QString::number(before)))
            ++before;
        while (stripShows(ui, "later-" + QString::number(after - 2)))
            ++after;
        qInfo("%d wide: %d done, %d to come", width, before, after);
        const bool wideLetters = QFontMetrics(QGuiApplication::font()).horizontalAdvance("Check the address") > 8.7 * QFontInfo(QGuiApplication::font()).pixelSize();
        QVERIFY2(before <= done && after <= coming && (wideLetters || (before == done && after == coming)), qPrintable(QString("%1 done, %2 to come").arg(before).arg(after)));
        // Whatever the letters, on a large monitor all of it is there.
        QVERIFY(width < 2560 || (before == done && after == coming));
        QVERIFY(width < 1440 || after > 1);
        if (before > 0) {
            QCOMPARE(stripSays(ui, "done-0Label"), QString("Done"));
            QCOMPARE(stripSays(ui, "done-" + QString::number(before - 1)), QString("Find the report"));
        }
        if (after > 0)
            QCOMPARE(stripSays(ui, "next"), QString("Add the report"));
        QCOMPARE(stripShows(ui, "more-to-come"), after > 0 && after < 3);
        if (after > 0 && after < 3)
            QCOMPARE(stripSays(ui, "more-to-come"), QString("+%1").arg(3 - after));
        // Nor is there "seer-visi…" with half a screen to spare.
        QCOMPARE(stripShows(ui, "model"), width > 640);
        for (const QString &name : {QString("line"), QString("next"), QString("afterNext"), QString("later-0"), QString("done-0"), QString("done-1"), QString("model")})
            QVERIFY2(!stripShows(ui, name) || !onStrip(ui, name)->property("truncated").toBool(), qPrintable(name));
        QVERIFY(onStrip(ui, "stop")->mapToScene(QPointF(onStrip(ui, "stop")->width(), 0)).x() <= width);
        if (width >= 1024)
            QVERIFY2(stripSays(ui, "lineLabel").startsWith("Now, 3 of 6 · Filling in"), qPrintable(stripSays(ui, "lineLabel")));

        // It stays there while the AI thinks, and nothing moves: only the small words change.
        const double at = onStrip(ui, "line")->mapToScene(QPointF()).x(), wide = onStrip(ui, "line")->width();
        ui.assistant.become("thinking");
        QCoreApplication::processEvents();
        QCOMPARE(stripSays(ui, "line"), QString("Write to Alex"));
        QCOMPARE(onStrip(ui, "line")->mapToScene(QPointF()).x(), at);
        QCOMPARE(onStrip(ui, "line")->width(), wide);
        if (width >= 1024) {
            QCOMPARE(stripSays(ui, "lineLabel"), QString("Now, 3 of 6 · Looking at the screen…"));
            ui.set("heardMore", true);
            QCOMPARE(stripSays(ui, "lineLabel"), QString("I heard you, and take it along"));
            ui.set("heardMore", false);
        }
        // Why it waits comes before how far it is.
        ui.assistant.become("paused");
        QTRY_COMPARE(stripSays(ui, "line"), QString("You used the mouse or keyboard"));
        // And who doesn't want to see what comes next sees the step, as always.
        ui.settings.setShowsNext(false);
        ui.assistant.become("acting");
        QTRY_COMPARE(stripSays(ui, "line"), QString("Filling in who it is for"));
        QVERIFY(!stripShows(ui, "next") && !stripShows(ui, "done-0") && !stripShows(ui, "more-to-come"));
    }

    void alwaysThereOnTheStrip() {
        Ui ui;
        ui.fakes.debugLog.setProperty("path", "/nowhere/omargo-debug-1.log");
        ui.fakes.debugLog.setProperty("on", true);
        ui.set("marks", QVariantList{mark("box", QRect(10, 600, 50, 50), "Here")});
        ui.set("awaited", "“Export complete”");
        ui.set("confirmation", yesOrNo("Delete 3 files?", "From Downloads"));
        ui.assistant.setDocked(true);
        for (const char *state : {"ready", "hearing", "acting", "paused", "confirming", "done"}) {
            QVERIFY(ui.open(state));
            for (const int width : {2560, 1440, 1024, 800, 640, 480}) {
                ui.panel()->setWidth(width);
                QCoreApplication::processEvents();
                QVERIFY2(stripShows(ui, "debugging"), qPrintable(QString("%1 at %2").arg(state).arg(width)));
                const bool open = QString(state) == "ready" || QString(state) == "done";
                QCOMPARE(stripShows(ui, "clearMarks"), open);
                QCOMPARE(stripShows(ui, "stopAwaiting"), open);
            }
        }
        QTest::qWait(50);
        Ui::click(onStrip(ui, "clearMarks"));
        Ui::click(onStrip(ui, "stopAwaiting"));
        QCOMPARE(ui.taken(), (QStringList{"clearMarks", "stopAwaiting"}));
    }

    void aMicrophoneNobodySees() {
        Ui ui;
        QQuickWindow *mark = Ui::windows("unseenMark").value(0);
        QVERIFY(mark && !mark->isVisible());
        ui.set("screen", "right");
        ui.set("unseen", true);
        QVERIFY(mark->isVisible());
        QCOMPARE(mark->screen()->name(), QString("right"));
        const LayerShellQt::Window *layer = layerOf(mark);
        QCOMPARE(layer->layer(), LayerShellQt::Window::LayerOverlay);
        QCOMPARE(layer->exclusionZone(), 0);
        QCOMPARE(layer->keyboardInteractivity(), LayerShellQt::Window::KeyboardInteractivityNone);
        QVERIFY(mark->flags() & Qt::WindowTransparentForInput);
        ui.set("screen", "left");
        QCOMPARE(mark->screen()->name(), QString("left"));
        ui.set("unseen", false);
        QVERIFY(!mark->isVisible());
    }

    void theStripAtRestCostsNothing() {
        Ui ui;
        ui.assistant.setDocked(true);
        QSignalSpy drawn(ui.panel(), &QQuickWindow::frameSwapped);
        for (const char *state : {"ready", "hearing", "paused", "done"}) {
            ui.set("answer", "One\n\nTwo");
            QVERIFY(ui.open(state));
            QTest::qWait(400);
            drawn.clear();
            QTest::qWait(600);
            QVERIFY2(drawn.isEmpty(), qPrintable(QString("%1: %2 frames").arg(state).arg(drawn.size())));
        }
        // Only the line at the edge moves while it thinks.
        ui.assistant.become("thinking");
        QTest::qWait(400);
        QVERIFY(drawn.size() > 5);
    }

    void theWaveMovesOnlyWithTheSound() {
        Ui ui;
        ui.assistant.setDocked(true);
        ui.assistant.listening = true;
        emit ui.assistant.listeningChanged();
        ui.fakes.voice.setProperty("speaking", true);
        QVERIFY(ui.open("hearing"));
        QQuickItem *wave = onStrip(ui, "wave");
        const qreal width = wave->width();
        QTest::qWait(200);
        QSignalSpy drawn(ui.panel(), &QQuickWindow::frameSwapped);
        ui.fakes.voice.hear(.4);
        QTRY_VERIFY(!drawn.isEmpty());
        QCOMPARE(wave->property("heard").toList().size(), 1);
        QTest::qWait(100);
        drawn.clear();
        QTest::qWait(300);
        QCOMPARE(drawn.size(), 0);
        QCOMPARE(wave->width(), width);
        // Nobody sees it, so it does nothing.
        ui.settings.setShowsLevels(false);
        QTest::qWait(100);
        const int before = wave->property("heard").toList().size();
        drawn.clear();
        for (int i = 0; i < 50; ++i)
            ui.fakes.voice.hear(.01 * i);
        QTest::qWait(50);
        QCOMPARE(wave->property("heard").toList().size(), before);
        QCOMPARE(drawn.size(), 0);
    }

    // Each step comes with other words, and each opening makes the same thing visible.
    void theStripStaysQuick() {
        Ui ui;
        ui.settings.setShowsRequest(true);
        ui.assistant.setDocked(true);
        ui.set("request", "Send Alex the sales report");
        QVERIFY(ui.open("acting"));
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 200; ++i) {
            ui.set("step", QString("Click “Field %1”").arg(i));
            ui.assistant.expect({QString("Type text %1").arg(i), "Click “Send”"});
            ui.panel()->contentItem()->polish();
            QCoreApplication::sendPostedEvents();
        }
        const double each = timer.nsecsElapsed() / 1e6 / 200;
        fprintf(stderr, "new words: %.2f ms\n", each);
        QVERIFY2(each < 10, qPrintable(QString::number(each)));

        const auto open = [&] {
            ui.assistant.hide();
            QTest::qWait(5);
            QSignalSpy drawn(ui.panel(), &QQuickWindow::frameSwapped);
            QElapsedTimer opening;
            opening.start();
            ui.assistant.become("ready");
            while (drawn.isEmpty() && opening.elapsed() < 2000)
                QCoreApplication::processEvents();
            return opening.nsecsElapsed() / 1e6;
        };
        const auto things = [&] { return ui.panel()->findChildren<QObject *>().size(); };
        open();
        QList<double> early, late;
        for (int i = 0; i < 10; ++i)
            early << open();
        const int before = things();
        for (int i = 0; i < 80; ++i)
            open();
        for (int i = 0; i < 10; ++i)
            late << open();
        std::sort(early.begin(), early.end());
        std::sort(late.begin(), late.end());
        fprintf(stderr, "opening: %.1f ms at first, %.1f ms after a hundred\n", early[5], late[5]);
        QCOMPARE(things(), before);
        QVERIFY(late[5] < early[5] * 2 + 5);
    }

    // ---- The frame of Settings ----

    // What is wrong with how a page looks now: something beside the window, words that
    // are cut off, or two things on top of each other.
    static QStringList faults(QQuickWindow *window) {
        // Somebody's own text may be cut short.
        const QStringList cut{"standing", "request", "came"};
        const QQuickItem *page = item(window->contentItem(), "page"), *trouble = item(window->contentItem(), "trouble");
        const auto box = [](const QQuickItem *of) { return of->mapRectToScene(QRectF(0, 0, of->width(), of->height())); };
        const auto name = [](const QQuickItem *of) {
            const QString text = of->property("text").toString().left(40);
            return QString("%1 “%2”").arg(of->objectName().isEmpty() ? of->metaObject()->className() : of->objectName(), text);
        };
        const QRectF whole(QPointF(), window->size());
        // Without what a list or a page that scrolls cuts off.
        const auto seen = [&box](const QQuickItem *of) {
            QRectF left = box(of);
            for (const QQuickItem *up = of->parentItem(); up; up = up->parentItem())
                if (up->clip())
                    left &= box(up);
            return left;
        };
        QStringList wrong;
        QList<QQuickItem *> things;
        walk(window->contentItem(), [&](QQuickItem *one) {
            const bool text = one->inherits("QQuickText"), control = one->inherits("QQuickControl") || one->inherits("QQuickTextInput") || one->inherits("QQuickTextEdit");
            if ((!text && !control) || one->inherits("QQuickScrollBar") || one->inherits("QQuickOverlay") || one->width() <= 0 || (text && one->property("text").toString().isEmpty()))
                return;
            const QRectF at = box(one);
            const bool inPage = page->isAncestorOf(one);
            const QRectF room = inPage ? box(page) : whole;
            if (at.left() < room.left() || at.right() > room.right() + .5 || (!inPage && (at.top() < 0 || at.bottom() > room.bottom() + .5)))
                wrong << name(one) + " sticks out";
            if (text && !cut.contains(one->objectName())
                && (one->property("truncated").toBool() || one->property("contentWidth").toReal() > one->width() + 1 || one->property("contentHeight").toReal() > one->height() + 1))
                wrong << name(one) + " is cut off";
            things << one;
        });
        for (int i = 0; i < things.size(); ++i)
            for (int j = i + 1; j < things.size(); ++j) {
                QQuickItem *one = things[i], *other = things[j];
                if (one->isAncestorOf(other) || other->isAncestorOf(one) || page->isAncestorOf(one) != page->isAncestorOf(other))
                    continue;
                const QRectF both = seen(one).intersected(seen(other));
                if (both.width() > 1 && both.height() > 1)
                    wrong << name(one) + " lies over " + name(other);
            }
        if (trouble->isVisible() && box(trouble).intersects(box(page)))
            wrong << "what went wrong lies over the page";
        return wrong;
    }

    // For somebody to look at, if they said where to put it.
    static void picture(QQuickWindow *window, const QString &name) {
        const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES");
        if (path.isEmpty())
            return;
        // Without a graphics card Qt leaves bits of icons behind where they scrolled past,
        // unless everything is drawn again, as it is at another size.
        const QSize size = window->size();
        window->resize(size + QSize(0, 1));
        QTest::qWait(100);
        window->grabWindow();
        window->resize(size);
        QTest::qWait(100);
        window->grabWindow().save(path + '/' + name + ".png");
    }

    static bool isInSight(const QQuickItem *one, const QQuickItem *page) {
        const QRectF at = one->mapRectToScene(QRectF(0, 0, one->width(), one->height()));
        const QRectF room = page->isAncestorOf(one) ? page->mapRectToScene(QRectF(0, 0, page->width(), page->height())) : QRectF(QPointF(), one->window()->size());
        return at.top() >= room.top() - .5 && (at.bottom() <= room.bottom() + .5 || at.height() > room.height());
    }

    void theFrameFits_data() {
        QTest::addColumn<QSize>("size");
        for (const QSize &size : {QSize(2560, 1440), QSize(1270, 1440), QSize(1024, 575), QSize(700, 900), QSize(500, 950), QSize(420, 360),
                                 // The lowest of each layout.
                                 QSize(1500, 360), QSize(960, 360), QSize(640, 360)})
            QTest::newRow(qPrintable(QString("%1x%2").arg(size.width()).arg(size.height()))) << size;
    }
    void theFrameFits() {
        QFETCH(QSize, size);
        const QString prefix = QString("frame-%1x%2-").arg(size.width()).arg(size.height());
        Ui ui;
        ui.fakes.history.fill();
        ui.fakes.learned.learn("the notes", "org.example.Notes.desktop");
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(size);
        for (int section = 0; section < 4; ++section) {
            window->setProperty("section", section);
            const QString name = window->property("sections").value<QJSValue>().property(section).property("id").toString();
            QTRY_VERIFY(ui.inSettings("section-" + name));
            QTest::qWait(250);
            QCOMPARE(faults(window).join('\n'), QString());
            picture(window, prefix + name);

            QCOMPARE(ui.inSettings("page")->property("item").value<QQuickItem *>()->property("contentY").toReal(), 0.);

            // Tab goes past everything there is to use, and each of them is in sight then.
            const auto *page = ui.inSettings("page");
            QSet<QQuickItem *> wanted;
            walk(window->contentItem(), [&](QQuickItem *one) {
                if (one->activeFocusOnTab() && one->isEnabled() && !one->inherits("QQuickOverlay"))
                    wanted << one;
            });
            QVERIFY(wanted.size() >= 6);
            ui.inSettings("section-" + name)->forceActiveFocus(Qt::TabFocusReason);
            const auto *first = window->activeFocusItem();
            QSet<QQuickItem *> reached;
            do {
                QQuickItem *here = window->activeFocusItem();
                // A list has it through the line that is current.
                for (QQuickItem *up = here; up; up = up->parentItem())
                    reached << up;
                QTRY_VERIFY2(isInSight(here, page), qPrintable(name + ": " + here->objectName() + " is out of sight"));
                // Out of the box with the instructions as well.
                QTest::keyClick(window, Qt::Key_Tab);
            } while (window->activeFocusItem() != first && reached.size() < 100);
            QStringList missed;
            for (const QQuickItem *one : wanted - reached)
                missed << one->objectName() + " " + one->property("text").toString();
            QCOMPARE(missed.join('\n'), QString());
        }
        emit ui.settings.saveFailed("No space left");
        QTest::qWait(150);
        QCOMPARE(faults(window).join('\n'), QString());
        picture(window, prefix + "trouble");
    }

    // In a language with long words, and from right to left.
    void theFrameFitsLongWords_data() { theFrameFits_data(); }
    void theFrameFitsLongWords() {
        QFETCH(QSize, size);
        Longer longer;
        QCoreApplication::installTranslator(&longer);
        QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        const auto usual = qScopeGuard([&] {
            QGuiApplication::setLayoutDirection(Qt::LeftToRight);
            QCoreApplication::removeTranslator(&longer);
        });
        Ui ui;
        ui.fakes.history.fill();
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(size);
        for (int section = 0; section < 4; ++section) {
            window->setProperty("section", section);
            QTest::qWait(250);
            picture(window, QString("frame-%1x%2-%3-long").arg(size.width()).arg(size.height()).arg(section));
            QCOMPARE(faults(window).join('\n'), QString());
        }
    }

    void theFrameFollowsTheWindow() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("instructions"));
        QQuickItem *words = ui.inSettings("instructions"), *page = ui.inSettings("page");
        words->forceActiveFocus(Qt::TabFocusReason);
        Ui::type(window, "Be brief");
        QTest::qWait(250);
        QPointer<QQuickItem> made(page->property("item").value<QQuickItem *>());
        const QList<QSize> sizes{{2000, 1200}, {1100, 700}, {700, 500}, {420, 360}, {1100, 700}};
        for (const QSize &size : sizes) {
            window->resize(size);
            QTest::qWait(300);
            QVERIFY(made && ui.inSettings("instructions") == words);
            QVERIFY(words->hasActiveFocus() && isInSight(words, page));
            QCOMPARE(words->property("text").toString(), QString("Be brief"));
        }

        // Without the keyboard on the page it is what was at the top that stays.
        ui.inSettings("section-general")->forceActiveFocus(Qt::TabFocusReason);
        QQuickItem *landmark = nullptr;
        walk(made, [&](QQuickItem *one) {
            if (one->property("text").toString() == "What it sees")
                landmark = one;
        });
        QVERIFY(landmark);
        made->setProperty("contentY", made->property("contentY").toReal() + landmark->mapToItem(page, QPointF()).y() - 5);
        QTest::qWait(50);
        for (const QSize &size : sizes) {
            window->resize(size);
            QTest::qWait(300);
            const double y = landmark->mapToItem(page, QPointF()).y();
            const bool end = made->property("contentY").toReal() >= made->property("contentHeight").toReal() - made->height() - 1;
            QVERIFY2(y >= 0 && (y < 40 || (end && size.width() == 2000)), qPrintable(QString("%1 at %2").arg(y).arg(size.width())));
        }

        // With icons alone, the one that has the keyboard says its name.
        window->resize(700, 700);
        QObject *name = ui.inSettings("section-general")->findChild<QObject *>("nameOf-general");
        QTRY_VERIFY(name && name->property("visible").toBool());
        QTest::qWait(100);
        picture(window, "frame-name");

        // The tabs on top go by the arrows that point along them.
        window->resize(500, 700);
        QTest::qWait(100);
        QVERIFY(ui.inSettings("section-general")->y() < 10 && ui.inSettings("section-ai")->x() < ui.inSettings("section-general")->x());
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(ui.inSettings("section-privacy")->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Left);
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(ui.inSettings("section-ai")->hasActiveFocus());
        QCOMPARE(window->property("section").toInt(), 0);
    }

    void theHelpGivesTheKeyboardBack() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("speaks"));
        QObject *help = window->findChild<QObject *>("help");
        for (const char *name : {"speaks", "showHelp"}) {
            QQuickItem *before = ui.inSettings(name);
            before->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, '?');
            QTRY_VERIFY(help->property("opened").toBool() && !before->hasActiveFocus());
            picture(window, "frame-help");
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!help->property("visible").toBool());
            QVERIFY(before->hasActiveFocus() && window->isVisible());
        }
    }

    // Nothing is chosen for cookies until the user does, but the keyboard gets there.
    void unsetCookiesReachableByTab() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("choice-risky"));
        QCOMPARE(ui.settings.cookies(), QString());
        ui.inSettings("choice-risky")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(Ui::focus(window), QString("asksToClose"));
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(Ui::focus(window), QString("choice-refuse"));
        QCOMPARE(ui.settings.cookies(), QString());
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(ui.settings.cookies(), QString("refuse"));
    }

    // A row and its control, in a window of their own.
    void aRowMakesRoomForItsControl() {
        Ui ui;
        QQmlComponent component(&ui.engine);
        component.setData("import QtQuick\nimport QtQuick.Layouts\nWindow { id: probe; color: Look.surface; width: 700; height: 500; visible: true; property string chosen: 'b'\n"
                          "Binding { target: Room; property: 'width'; value: 1200 }\n"
                          "ColumnLayout { width: parent.width; spacing: 0\n"
                          "SettingRow { objectName: 'small'; sign: 'window'; title: 'A switch'; about: 'With a few words that explain what it is for, and some more.'; end: OnOff { objectName: 'switch' } }\n"
                          "SettingRow { objectName: 'joined'; sign: 'key'; title: 'A choice'; about: 'With a few words that explain what it is for.'\n"
                          "end: Choice { objectName: 'pair'; Layout.fillWidth: true; look: 'joined'; label: 'A choice'; value: probe.chosen; onPicked: value => probe.chosen = value\n"
                          "options: [{ value: 'a', text: 'Tap to toggle' }, { value: 'b', text: 'Hold to talk' }] } }\n"
                          "SettingRow { whole: true; title: 'Cards'; Choice { objectName: 'cards'; Layout.fillWidth: true; look: 'cards'; label: 'Cards'; value: 'y'\n"
                          "picture: Rectangle { objectName: 'drawing-' + parent.value; color: parent.chosen ? 'red' : 'blue' }\n"
                          "options: [{ value: 'x', text: 'One' }, { value: 'y', text: 'Two' }, { value: 'z', text: 'Three' }] } } } }", QUrl("qrc:/Probe.qml"));
        std::unique_ptr<QObject> made(component.create());
        QVERIFY2(made != nullptr, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(made.get());
        QVERIFY(QTest::qWaitForWindowExposed(window) && QTest::qWaitForWindowActive(window));
        const auto part = [&](const char *name) { return item(window->contentItem(), name); };
        const auto shown = [&](const char *name) { return part(name)->property("shown").toString(); };
        QTRY_COMPARE(part("small")->width(), 700);
        QVERIFY(!part("small")->property("line").toBool() && part("joined")->property("line").toBool());
        QVERIFY(!part("small")->property("under").toBool() && !part("joined")->property("under").toBool());
        QCOMPARE(part("switch")->mapToItem(part("small"), QPointF(40, 0)).x(), 700);
        QCOMPARE(shown("cards"), QString("cards"));
        QVERIFY(part("drawing-y")->isVisible() && part("drawing-y")->width() > 100);
        QCOMPARE(part("drawing-y")->property("color").value<QColor>(), QColor("red"));
        QCOMPARE(part("drawing-x")->property("color").value<QColor>(), QColor("blue"));
        const QPointer<QQuickItem> held = part("choice-b");
        picture(window, "row-roomy");

        // The switch stays beside the words, the pair goes below them and takes the width.
        window->resize(400, 500);
        QTRY_VERIFY(part("joined")->property("under").toBool());
        QVERIFY(!part("small")->property("under").toBool());
        QTRY_VERIFY(part("pair")->width() > 300);
        QCOMPARE(part("choice-a")->y(), part("choice-b")->y());
        QCOMPARE(part("choice-a")->width(), part("choice-b")->width());
        QCOMPARE(shown("cards"), QString("joined"));
        QVERIFY(!part("drawing-y")->isVisible());
        QTest::qWait(200);
        picture(window, "row-small");
        // And under each other where even that doesn't fit.
        window->resize(200, 500);
        QTRY_VERIFY(part("choice-a")->y() < part("choice-b")->y());

        QVERIFY(held && held == part("choice-b"));
        held->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(window->property("chosen").toString(), QString("a"));
        QVERIFY(part("choice-a")->hasActiveFocus() && !part("choice-b")->property("checked").toBool());
        QTest::keyClick(window, Qt::Key_Up);
        QVERIFY(part("choice-b")->hasActiveFocus() && part("choice-b")->property("checked").toBool());
    }
    // ---- up to here ----

    // ---- The page General ----

    static QString aboutOf(const QQuickItem *control) {
        for (const QQuickItem *up = control; up; up = up->parentItem())
            if (up->property("about").isValid())
                return up->property("about").toString();
        return {};
    }

    void whereOmargoShowsItself() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(1270, 1440);
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("presentation"));
        QQuickItem *way = ui.inSettings("presentation");
        QTRY_COMPARE(way->property("shown").toString(), QString("cards"));
        QTest::qWait(250);
        const auto about = [&] { return aboutOf(ui.inSettings("tryTyping")); };
        QVERIFY(ui.inSettings("choice-bar")->property("checked").toBool());
        QVERIFY(about().contains("windows move down"));
        Ui::click(ui.inSettings("choice-compact"));
        QCOMPARE(ui.settings.presentation(), QString("compact"));
        QVERIFY(about().contains("lies over your windows"));
        picture(window, "general-compact");
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(ui.settings.presentation(), QString("off"));
        // What still comes then.
        for (const char *what : {"question", "problem", "waits for you", "read", "microphone is on"})
            QVERIFY2(about().contains(what), what);
        picture(window, "general-off");
        // Told to Omargo, it is the same setting.
        ui.settings.setPresentation("bar");
        QVERIFY(ui.inSettings("choice-bar")->property("checked").toBool() && !ui.inSettings("choice-off")->property("checked").toBool());

        // Only the panel opens, and no AI hears of it.
        ui.taken();
        ui.providers.calls.clear();
        Ui::click(ui.inSettings("tryTyping"));
        QCOMPARE(ui.taken(), QStringList{"show"});
        QCOMPARE(ui.providers.calls, QStringList());
    }

    void whatTheBarShows() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("barDetails"));
        const QStringList details{"showsLevels", "showsModel", "showsNext", "showsRequest"};
        for (const QString &name : details)
            QVERIFY(!ui.inSettings(name)->isVisible());
        QQuickItem *fold = ui.inSettings("barDetails");
        fold->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Return);
        for (const QString &name : details) {
            QTRY_VERIFY(isInSight(ui.inSettings(name), ui.inSettings("page")));
            const bool before = ui.settings.property(qPrintable(name)).toBool();
            QCOMPARE(before, name != "showsRequest");
            QCOMPARE(ui.inSettings(name)->property("checked").toBool(), before);
            // Down the page is also the way of Tab.
            QTest::keyClick(window, Qt::Key_Tab);
            QCOMPARE(Ui::focus(window), name);
            QTest::keyClick(window, Qt::Key_Space);
            QCOMPARE(ui.settings.property(qPrintable(name)).toBool(), !before);
            ui.settings.setProperty(qPrintable(name), before);
            QCOMPARE(ui.inSettings(name)->property("checked").toBool(), before);
        }
        // It stays open when the window gets another size.
        window->resize(500, 700);
        QTest::qWait(300);
        QVERIFY(ui.inSettings("showsNext")->isVisible());
        QMetaObject::invokeMethod(fold, "click");
        QVERIFY(!ui.inSettings("showsNext")->isVisible());
    }

    void theSidebarCanBeTried() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("previewSidebar"));
        QSignalSpy wanted(window, SIGNAL(previewWanted()));
        Ui::reach(ui.inSettings("previewSidebar"));
        QCOMPARE(wanted.count(), 1);
        QCOMPARE(ui.taken(), QStringList());
        QVERIFY(ui.inSettings("sidebar")->property("checked").toBool());
        Ui::reach(ui.inSettings("sidebar"));
        QVERIFY(!ui.settings.sidebar() && !ui.inSettings("previewSidebar")->isEnabled());
    }

    void moreSettingsInASmallWindow() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("moreSettings"));
        const QStringList lesser{"view", "confirm", "asksToClose", "cookies", "checks", "startsEarly", "speed", "speechLanguage", "speechModel", "browsers", "startAtLogin", "keepLog", "instructions"};
        const auto there = [&] { return std::count_if(lesser.begin(), lesser.end(), [&](const QString &name) { return ui.inSettings(name)->isVisible(); }); };
        const auto resize = [&](int width, int height) {
            window->resize(width, height);
            QTest::qWait(300);
        };
        QVERIFY(!ui.inSettings("moreSettings")->isVisible());
        QCOMPARE(there(), lesser.size());
        resize(500, 950);
        QVERIFY(ui.inSettings("moreSettings")->isVisible());
        QCOMPARE(there(), 0);
        for (const char *name : {"presentation", "barIcon", "sidebar", "changeShortcut", "talking", "speaks"})
            QVERIFY2(ui.inSettings(name)->isVisible(), name);
        // What goes wrong in there shows all the same.
        ui.fakes.browsers.fails = true;
        ui.fakes.browsers.set(true);
        QVERIFY(ui.inSettings("browsers")->isVisible() && aboutOf(ui.inSettings("browsers")) == "It can't be changed.");
        QCOMPARE(there(), 1);
        QTest::qWait(50);
        QCOMPARE(faults(window).join('\n'), QString());
        picture(window, "general-problem");
        ui.fakes.browsers.fails = false;
        ui.fakes.browsers.set(false);
        QCOMPARE(there(), 0);

        // Opened, it shows some of what there is, and stays open.
        resize(500, 500);
        ui.inSettings("moreSettings")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(there(), lesser.size());
        QTRY_VERIFY(isInSight(ui.inSettings("view"), ui.inSettings("page")));
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(Ui::focus(window), QString("choice-screen"));
        resize(1100, 700);
        resize(420, 360);
        QCOMPARE(there(), lesser.size());
        window->setProperty("section", 2);
        QTRY_VERIFY(!ui.inSettings("moreSettings"));
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("moreSettings"));
        QCOMPARE(there(), lesser.size());
        QMetaObject::invokeMethod(ui.inSettings("moreSettings"), "click");
        QCOMPARE(there(), 0);

        // What somebody is busy with, or looks at, isn't folded away under their hands.
        resize(1100, 700);
        ui.inSettings("instructions")->forceActiveFocus(Qt::TabFocusReason);
        QTRY_VERIFY(isInSight(ui.inSettings("instructions"), ui.inSettings("page")));
        QTest::qWait(200);
        resize(500, 500);
        QVERIFY(ui.inSettings("instructions")->hasActiveFocus() && isInSight(ui.inSettings("instructions"), ui.inSettings("page")));
        QMetaObject::invokeMethod(ui.inSettings("moreSettings"), "click");
        QCOMPARE(there(), 0);
        ui.inSettings("section-general")->forceActiveFocus(Qt::TabFocusReason);
        resize(1100, 700);
        auto *page = ui.inSettings("page")->property("item").value<QQuickItem *>();
        page->setProperty("contentY", page->property("contentY").toReal() + ui.inSettings("startAtLogin")->mapToItem(page, QPointF()).y() - 40);
        QTest::qWait(50);
        resize(500, 500);
        QVERIFY(isInSight(ui.inSettings("startAtLogin"), page));
    }

    // One setting, on two pages.
    void theHistoryIsKeptAsUnderPrivacy() {
        Ui ui;
        QVERIFY(ui.openSettings());
        ui.settingsWindow()->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("startAtLogin"));
        QVERIFY(ui.settings.keepLog());
        Ui::reach(ui.inSettings("keepLog"));
        QVERIFY(!ui.settings.keepLog());
        ui.settingsWindow()->setProperty("section", 2);
        QTRY_VERIFY(ui.inSettings("privateApp"));
        QVERIFY(!ui.inSettings("keepLog")->property("checked").toBool());
    }

    // With everything there can be on it, open.
    void theGeneralPageFits_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<bool>("elsewhere");
        for (const QSize &size : {QSize(2560, 1440), QSize(1270, 1440), QSize(1024, 575), QSize(700, 900), QSize(500, 950), QSize(420, 360)})
            for (const bool elsewhere : {false, true})
                QTest::newRow(qPrintable(QString("%1x%2%3").arg(size.width()).arg(size.height()).arg(elsewhere ? " in long words from right to left" : ""))) << size << elsewhere;
    }
    void theGeneralPageFits() {
        QFETCH(QSize, size);
        QFETCH(bool, elsewhere);
        Longer longer;
        if (elsewhere) {
            QCoreApplication::installTranslator(&longer);
            QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        }
        const auto usual = qScopeGuard([&] {
            QGuiApplication::setLayoutDirection(Qt::LeftToRight);
            QCoreApplication::removeTranslator(&longer);
        });
        const QString prefix = QString("general-%1x%2%3-").arg(size.width()).arg(size.height()).arg(elsewhere ? "-long" : "");
        QTemporaryDir home;
        QVERIFY(write(home.filePath("settings.json"), "{ \"view\": \"window\", }"));
        Ui ui("ollama", home.filePath("settings.json"));
        QVERIFY(!ui.settings.setAside().isEmpty());
        ui.set("needsRepair", true);
        ui.fakes.speaker.voices = {QVariantMap{{"id", "marin"}, {"name", "ChatGPT: Marin"}}, QVariantMap{{"id", "here"}, {"name", made("A voice on this PC")}}};
        ui.fakes.shortcut.taken = "SUPER + K";
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(size);
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("setAside"));
        QVERIFY(ui.inSettings("setAside")->isVisible() && ui.inSettings("repair")->isVisible());
        QTest::qWait(250);
        const QQuickItem *view = ui.inSettings("page");
        auto *page = view->property("item").value<QQuickItem *>();
        const auto pictures = [&](const QString &name) {
            QTest::qWait(250);
            QCOMPARE(faults(window).join('\n'), QString());
            int part = 0;
            for (qreal y = page->property("contentY").toReal();; y += page->height() * .9) {
                page->setProperty("contentY", std::min(y, std::max(0., page->property("contentHeight").toReal() - page->height())));
                picture(window, prefix + name + QString::number(part++));
                if (qEnvironmentVariableIsEmpty("OMARGO_TEST_PICTURES") || y >= page->property("contentHeight").toReal() - page->height())
                    break;
            }
        };
        pictures("top");
        if (ui.inSettings("moreSettings")->isVisible())
            QMetaObject::invokeMethod(ui.inSettings("moreSettings"), "click");
        QMetaObject::invokeMethod(ui.inSettings("barDetails"), "click");
        QTest::qWait(250);
        page->setProperty("contentY", 0);
        pictures("open");

        // Everything there is to set, at every size.
        for (const char *name : {"noticeButton", "tryTyping", "choice-compact", "choice-bar", "choice-off", "barDetails", "showsLevels", "showsModel", "showsNext", "showsRequest",
                                 "barIcon", "previewSidebar", "sidebar", "shortcutKeys", "changeShortcut", "choice-held", "speaks", "voice", "choice-screen", "choice-window",
                                 "choice-risky", "choice-always", "asksToClose", "choice-refuse", "choice-accept", "choice-ask", "checks", "startsEarly", "choice-calm", "choice-balanced", "choice-fast",
                                 "speechLanguage", "speechModel", "browsers", "startAtLogin", "keepLog", "instructions"}) {
            QQuickItem *one = ui.inSettings(name);
            QVERIFY2(one && one->isVisible() && one->width() > 20, name);
            one->forceActiveFocus(Qt::TabFocusReason);
            QTRY_VERIFY2(isInSight(one, view), name);
        }

        // While another shortcut is chosen, and when that one can't be had.
        Ui::reach(ui.inSettings("changeShortcut"));
        QTRY_VERIFY(ui.inSettings("shortcutCatcher")->hasActiveFocus());
        QTest::qWait(250);
        QCOMPARE(faults(window).join('\n'), QString());
        picture(window, prefix + "recording");
        QTest::keyClick(window, Qt::Key_K, Qt::MetaModifier);
        QTest::qWait(250);
        QVERIFY(ui.inSettings("shortcutProblem")->isVisible());
        QCOMPARE(faults(window).join('\n'), QString());
        picture(window, prefix + "taken");
    }

    // Somebody who goes on while the page is still on its way.
    void thePageGoesWhereTheKeyboardIsNow() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(1024, 575);
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("instructions"));
        QTest::qWait(300);
        const QQuickItem *view = ui.inSettings("page");
        const auto *page = view->property("item").value<QQuickItem *>();
        ui.inSettings("instructions")->forceActiveFocus(Qt::TabFocusReason);
        QTRY_VERIFY(page->property("contentY").toReal() > 0);
        // One that is there to see right now, and that the page is about to pass. Between two
        // of them the page may show none, and on a busy computer it may be at its end.
        const auto inView = [&]() -> QQuickItem * {
            for (const char *name : {"barIcon", "sidebar", "changeShortcut", "choice-always", "speaks", "choice-screen", "choice-risky", "startAtLogin", "keepLog"}) {
                const double y = ui.inSettings(name)->mapToItem(view, QPointF()).y();
                if (y > 40 && y < view->height() - 80)
                    return ui.inSettings(name);
            }
            return nullptr;
        };
        QQuickItem *now = nullptr;
        QTRY_VERIFY((now = inView()));
        now->forceActiveFocus(Qt::TabFocusReason);
        QTest::qWait(400);
        QVERIFY2(isInSight(now, view), qPrintable(now->objectName()));
    }

    // Without a voice, a bar or a browser there is less, and no gaps for it.
    void theGeneralPageWithLess() {
        Ui ui;
        ui.fakes.voice.available = false;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(2560, 1440);
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("instructions"));
        const auto row = [&](const char *name) {
            QQuickItem *up = ui.inSettings(name);
            while (up && !up->property("whole").isValid())
                up = up->parentItem();
            return up;
        };
        const auto beside = [&](const char *one, const char *other) { return row(one)->y() == row(other)->y() && row(one)->x() < row(other)->x(); };
        QTest::qWait(250);
        for (const char *spoken : {"talking", "speaks", "speechLanguage", "speechModel", "startsEarly"})
            QVERIFY2(!ui.inSettings(spoken)->isVisible(), spoken);
        QVERIFY(aboutOf(ui.inSettings("changeShortcut")).startsWith("Opens Omargo from anywhere"));
        QVERIFY(beside("startAtLogin", "keepLog"));
        QCOMPARE(row("instructions")->width(), ui.inSettings("presentation")->width());
        picture(window, "general-less");
        ui.fakes.voice.available = true;
        emit ui.fakes.voice.availableChanged();
        QTRY_VERIFY(beside("keepLog", "instructions"));
        QVERIFY(beside("barIcon", "sidebar") && beside("changeShortcut", "talking") && beside("confirm", "asksToClose") && beside("cookies", "checks"));
        ui.fakes.speaker.available = false;
        emit ui.fakes.speaker.availableChanged();
        QVERIFY(!ui.inSettings("speaks")->isEnabled() && aboutOf(ui.inSettings("speaks")).contains("sudo pacman -S espeak-ng"));
        ui.fakes.barIcon.problem = "Omarchy's bar didn't answer.";
        emit ui.fakes.barIcon.changed();
        QCOMPARE(aboutOf(ui.inSettings("barIcon")), ui.fakes.barIcon.problem);
        QTest::qWait(100);
        QCOMPARE(faults(window).join('\n'), QString());
    }
    // ---- up to here: General ----

    // ---- Privacy and History ----
    // Something is written down now, or was some time ago.
    static void happens(FakeHistory &history, const char *kind, const QString &text, const QString &app = {}, const QString &outcome = {}, const QDateTime &time = QDateTime::currentDateTime()) {
        history.entries.prepend(QVariantMap{{"time", time}, {"kind", kind}, {"text", text}, {"app", app}, {"outcome", outcome}});
    }
    // As many requests of two steps as are asked for, a minute after each other.
    static void fillWith(FakeHistory &history, int requests) {
        const QDateTime begun = QDateTime(QDate::currentDate(), QTime(12, 0)).addDays(-2);
        for (int i = 0; i < requests; ++i) {
            happens(history, "request", QString("Request %1").arg(i), {}, {}, begun.addSecs(60 * i));
            happens(history, "step", QString("Click “Button %1”").arg(i), "Mail", {}, begun.addSecs(60 * i + 5));
            happens(history, "answer", QString("Answer %1").arg(i), {}, {}, begun.addSecs(60 * i + 9));
        }
    }
    static QStringList texts(const QQuickItem *in) {
        QStringList all;
        walk(in, [&](const QQuickItem *one) {
            if (one->inherits("QQuickText") && !one->property("text").toString().isEmpty())
                all << one->property("text").toString();
        });
        return all;
    }
    static QQuickItem *goTo(Ui &ui, int section, const QSize &size) {
        if (!ui.openSettings())
            return nullptr;
        ui.settingsWindow()->resize(size);
        ui.settingsWindow()->setProperty("section", section);
        QTest::qWait(250);
        return ui.inSettings("page")->property("item").value<QQuickItem *>();
    }

    void privacyAndHistoryFit_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<bool>("longer");
        for (const QSize &size : {QSize(2560, 1440), QSize(1270, 1440), QSize(1024, 575), QSize(500, 950), QSize(420, 360)})
            for (const bool longer : {false, true})
                QTest::newRow(qPrintable(QString("%1x%2%3").arg(size.width()).arg(size.height()).arg(longer ? "-long" : ""))) << size << longer;
    }
    // With everything there can be on them.
    void privacyAndHistoryFit() {
        QFETCH(QSize, size);
        QFETCH(bool, longer);
        Longer words;
        if (longer) {
            QCoreApplication::installTranslator(&words);
            QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        }
        const auto usual = qScopeGuard([&] {
            QGuiApplication::setLayoutDirection(Qt::LeftToRight);
            QCoreApplication::removeTranslator(&words);
        });
        const QString suffix = QString("-%1x%2%3").arg(size.width()).arg(size.height()).arg(longer ? "-long" : "");
        Ui ui("chatgpt");
        ui.providers.change("chatgpt", {{"hears", true}});
        ui.fakes.speaker.voices = {QVariantMap{{"id", "marin"}, {"name", "ChatGPT: Marin"}}};
        ui.fakes.debugLog.path = "~/.local/state/omargo/debug/omargo-debug-1.log";
        ui.fakes.debugLog.on = true;
        for (int i = 1; i < 10; ++i)
            ui.fakes.learned.learn(QString("name %1").arg(i), QString("org.example.App%1.desktop").arg(i));
        QQuickItem *page = goTo(ui, 2, size);
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        const auto look = [&](const char *name, const char *at = nullptr) {
            if (at) {
                QMetaObject::invokeMethod(page, "reveal", Q_ARG(QQuickItem *, ui.inSettings(at)));
                QTest::qWait(250);
            }
            picture(window, name + suffix);
            return faults(window).join('\n');
        };
        QCOMPARE(look("privacy"), QString());
        QMetaObject::invokeMethod(ui.inSettings("managePrivateApps"), "click");
        QTest::qWait(100);
        QCOMPARE(look("privacy-apps", "privateApps"), QString());
        QMetaObject::invokeMethod(ui.inSettings("clearDebugLogs"), "click");
        QMetaObject::invokeMethod(item(ui.inSettings("learnedNames"), "showAll"), "click");
        QTest::qWait(100);
        QCOMPARE(look("privacy-debug", "clearDebugLogs"), QString());

        const QDateTime then = QDateTime(QDate::currentDate(), QTime(9, 0)).addDays(-1);
        FakeHistory &history = ui.fakes.history;
        happens(history, "step", "Go to workspace 3", {}, "ok", then);
        happens(history, "answer", "That is done.", {}, {}, then.addSecs(4));
        happens(history, "request", "Look through the invoices of this year, add up what each of the suppliers was paid, put that in a new sheet with the largest at the top, and tell me "
                                    "which of them got more than last year. Leave the sheet open and don't send anything to anybody.", {}, {}, then.addSecs(100));
        happens(history, "step", "Click “Invoices”", "Files", "ok", then.addSecs(110));
        happens(history, "step", "Click “Totals”", "Calc", "It was gone", then.addSecs(120));
        happens(history, "refused", "Omargo stays out of this window", "KeePassXC", "Click “Copy”", then.addSecs(130));
        happens(history, "confirmed", "Save over “Totals.ods”?", "Calc", "Click “Save”", then.addSecs(140));
        happens(history, "unanswered", "Send this message?", "Mail", "Click “Send”", then.addSecs(150));
        happens(history, "declined", "Delete 14 files?", "Files", "Press Delete", then.addSecs(160));
        happens(history, "stopped", "You used the mouse or keyboard", {}, {}, then.addSecs(170));
        happens(history, "answer", "Three suppliers got more than last year:\n\n- North, 1,200 more\n- Quay, 340 more\n- Lamp & Son, 12 more\n\nThe sheet is open. Nothing was sent.", {}, {}, then.addSecs(180));
        happens(history, "request", "Go to workspace 3");
        happens(history, "step", "Go to workspace 3");
        page = goTo(ui, 3, size);
        QQuickItem *list = ui.inSettings("historyList"), *deeds = ui.inSettings("deeds");
        QCOMPARE(list->property("count").toInt(), 3);
        QCOMPARE(look("history"), QString());
        list->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(deeds->hasActiveFocus() && deeds->isVisible());
        QTest::qWait(100);
        QCOMPARE(look("history-request"), QString());
        // All of it can be read, also the end.
        QTest::keyClick(window, Qt::Key_End);
        QTest::qWait(100);
        QVERIFY(deeds->property("atYEnd").toBool());
        QVERIFY(texts(deeds).contains(history.entries[2].toMap()["text"].toString()));
        QCOMPARE(look("history-end"), QString());
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::keyClick(window, Qt::Key_End);
        QTest::keyClick(window, Qt::Key_Return);
        QTest::qWait(100);
        QCOMPARE(look("history-earlier"), QString());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(list->hasActiveFocus());
        ui.settings.setKeepLog(false);
        QMetaObject::invokeMethod(ui.inSettings("clearHistory"), "click");
        QTest::qWait(100);
        QCOMPARE(look("history-clear"), QString());
        QMetaObject::invokeMethod(ui.inSettings("clearHistory"), "click");
        QTest::qWait(100);
        QCOMPARE(look("history-off"), QString());
    }

    // As high as everything else to press in Settings, on every page.
    void theButtonsOfPrivacyAndHistoryAreNoSmaller() {
        for (const auto &[size, height, small] : {std::tuple(QSize(2560, 1440), 40, 14), std::tuple(QSize(1270, 1440), 38, 13), std::tuple(QSize(1024, 720), 38, 13), std::tuple(QSize(500, 950), 36, 12)}) {
            Ui ui;
            fillWith(ui.fakes.history, 3);
            ui.fakes.learned.learn("mail", "org.example.Mail.desktop");
            ui.fakes.debugLog.path = "~/debug/omargo-debug-1.log";
            QVERIFY(goTo(ui, 2, size));
            QCOMPARE(ui.inSettings("page")->property("item").value<QObject *>()->property("controlHeight").toInt(), height);
            for (const char *name : {"managePrivateApps", "forgetNames", "readDebugLog", "clearDebugLogs", "keepDebugLogs"})
                QVERIFY2(ui.inSettings(name)->height() == height || !ui.inSettings(name)->isVisible(), name);
            QMetaObject::invokeMethod(ui.inSettings("clearDebugLogs"), "click");
            QTest::qWait(50);
            QCOMPARE(ui.inSettings("keepDebugLogs")->height(), qreal(height));
            QVERIFY(goTo(ui, 3, size));
            for (const char *name : {"clearHistory", "keepHistory", "backToHistory"})
                QVERIFY2(ui.inSettings(name)->height() == height, name);
            // What came of a request grows along with the request, and its row ends where the button over it does.
            const QQuickItem *title = item(ui.inSettings("historyList"), "request"), *clear = ui.inSettings("clearHistory");
            QCOMPARE(item(title->parentItem(), "came")->property("font").value<QFont>().pixelSize(), small);
            QCOMPARE(title->parentItem()->mapToScene(QPointF(title->parentItem()->width(), 0)).x(), clear->mapToScene(QPointF(clear->width(), 0)).x());
        }
    }

    void privacySaysWhereThingsGo() {
        Ui ui("");
        QQuickItem *page = goTo(ui, 2, QSize(1270, 1440));
        const auto about = [&](const char *name) {
            for (QQuickItem *item = ui.inSettings(name); item; item = item->parentItem())
                if (item->property("about").isValid())
                    return item->property("about").toString();
            return QString();
        };
        QVERIFY(about("whereScreenGoes").startsWith("Nowhere yet"));
        // Nothing here promises that it stays on this PC when it doesn't.
        ui.settings.setProvider("chatgpt");
        QVERIFY(about("whereScreenGoes").startsWith("Your screen goes to OpenAI") && about("whereScreenGoes").endsWith("You chose ChatGPT, with the model Large."));
        ui.settings.setProvider("custom");
        QVERIFY(about("whereScreenGoes").endsWith("You chose Another server."));

        // The same setting as under General.
        QCOMPARE(ui.settings.view(), QString("screen"));
        QVERIFY(about("view").contains("also gets the titles"));
        Ui::click(item(ui.inSettings("view"), "choice-window"));
        QCOMPARE(ui.settings.view(), QString("window"));
        QVERIFY(about("view").contains("still gets the titles"));

        // One that hears may still be at work after another was chosen.
        QVERIFY(!ui.inSettings("hearing")->isVisible());
        QVERIFY(about("hearing").contains("This PC turns what you say into text, and the AI gets only the text"));
        ui.providers.setProperty("hearsNow", true);
        QVERIFY(ui.inSettings("hearing")->isVisible());
        QVERIFY(about("hearing").contains("still working gets the sound"));
        ui.settings.setHearing("here");
        QVERIFY(ui.inSettings("hearing")->isVisible());
        QVERIFY(about("hearing").contains("This PC turns what you say into text, and the AI gets only the text"));

        QVERIFY(ui.inSettings("wordsStayHere")->isVisible() && !ui.inSettings("whereWordsGo")->isVisible());
        ui.fakes.speaker.setProperty("voices", QVariantList{QVariantMap{{"id", "marin"}, {"name", "ChatGPT: Marin"}}});
        QVERIFY(!ui.inSettings("wordsStayHere")->isVisible() && ui.inSettings("whereWordsGo")->isVisible());
        ui.settings.setSpeaks(false);
        QVERIFY(!ui.inSettings("wordsStayHere")->isVisible() && !ui.inSettings("whereWordsGo")->isVisible());
        QVERIFY(page->isVisible());
    }

    void privateAppsAreFoldedAway() {
        Ui ui;
        QQuickItem *page = goTo(ui, 2, QSize(1024, 700));
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        // As people call them, and each of them once.
        QCOMPARE(ui.inSettings("somePrivateApps")->property("text").toString(), QString("1password, KeePassXC, Bitwarden and 7 more"));
        QVERIFY(!ui.inSettings("privateApp")->isVisible() && !ui.inSettings("privateApps")->isVisible());
        ui.inSettings("managePrivateApps")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.inSettings("privateApps")->isVisible() && !ui.inSettings("somePrivateApps")->isVisible());
        // What opened is in sight.
        QTest::qWait(300);
        QVERIFY(isInSight(ui.inSettings("managePrivateApps"), page));
        QVERIFY(isInSight(item(ui.inSettings("privateApps"), "remove-polkit-gnome-authentication-agent-1"), page));
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(Ui::focus(window), QString("privateApp"));
        Ui::type(window, "org.exam");
        window->resize(500, 700);
        QTest::qWait(250);
        QCOMPARE(ui.inSettings("privateApp")->property("text").toString(), QString("org.exam"));
        QVERIFY(ui.inSettings("privateApp")->hasActiveFocus() && ui.inSettings("privateApps")->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("privateApp"), "clear");

        // The keyboard goes on through the list while things are taken away.
        ui.settings.setPrivateApps({"one.One", "two.Two", "three.Three"});
        ui.inSettings("remove-two.Two")->forceActiveFocus(Qt::TabFocusReason);
        ui.settings.setSpeed("calm");
        QCOMPARE(Ui::focus(window), QString("remove-two.Two"));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(ui.settings.privateApps(), QStringList({"one.One", "three.Three"}));
        QCOMPARE(Ui::focus(window), QString("remove-three.Three"));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(Ui::focus(window), QString("remove-one.One"));
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.settings.privateApps().isEmpty());
        QCOMPARE(Ui::focus(window), QString("privateApp"));
        QMetaObject::invokeMethod(ui.inSettings("managePrivateApps"), "click");
        QVERIFY(ui.inSettings("somePrivateApps")->property("text").toString().startsWith("There are none"));
    }

    void manyLearnedNames() {
        Ui ui;
        for (int i = 1; i < 10; ++i)
            ui.fakes.learned.learn(QString("name %1").arg(i), QString("org.example.App%1.desktop").arg(i));
        QQuickItem *page = goTo(ui, 2, QSize(1024, 700));
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        QQuickItem *names = ui.inSettings("learnedNames"), *all = item(names, "showAll");
        QVERIFY(item(names, "remove-name 5") && !item(names, "remove-name 6"));
        QCOMPARE(all->property("text").toString(), QString("Show all 9"));
        Ui::reach(all);
        QVERIFY(item(names, "remove-name 9") && all->property("text").toString() == "Show fewer");
        // The right one goes, and the last of a few isn't hidden for one line less.
        item(names, "remove-name 8")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.fakes.learned.find("name 8").isEmpty());
        QCOMPARE(Ui::focus(window), QString("remove-name 9"));
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.fakes.learned.find("name 9").isEmpty() && !all->isVisible());
        QCOMPARE(Ui::focus(window), QString("remove-name 7"));

        QVERIFY(!ui.inSettings("namesRest")->isVisible());
        ui.settings.setLearns(false);
        QVERIFY(ui.inSettings("namesRest")->isVisible() && names->isVisible());
        ui.inSettings("forgetNames")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(!ui.fakes.learned.any());
        QCOMPARE(Ui::focus(window), QString("learns"));
    }

    void throwingAwayTheDebugLogsTakesAnAnswer() {
        Ui ui;
        ui.fakes.debugLog.setProperty("path", "~/debug/omargo-debug-1.log");
        QVERIFY(goTo(ui, 2, QSize(1024, 700)));
        QQuickWindow *window = ui.settingsWindow();
        QQuickItem *clear = ui.inSettings("clearDebugLogs");
        clear->forceActiveFocus();
        QTest::qWait(250);
        // Two quick clicks are one answer short.
        QTest::mouseDClick(window, Qt::LeftButton, {}, Ui::middle(clear));
        QVERIFY(!ui.fakes.debugLog.path.isEmpty());
        QTRY_COMPARE(Ui::focus(window), QString("keepDebugLogs"));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(Ui::focus(window), QString("clearDebugLogs"));
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.fakes.debugLog.path.isEmpty());
        QCOMPARE(Ui::focus(window), QString("debug"));

        QVERIFY(!ui.inSettings("debugOn")->isVisible());
        ui.fakes.debugLog.setProperty("path", "~/debug/omargo-debug-2.log");
        ui.fakes.debugLog.setProperty("on", true);
        QVERIFY(ui.inSettings("debugOn")->isVisible());
        ui.fakes.debugLog.setProperty("problem", "There is no room to write");
        QVERIFY(!ui.inSettings("debugOn")->isVisible());
        QCOMPARE(ui.inSettings("debugPlace")->property("text").toString(), QString("There is no room to write"));
    }

    void historyByTheKeyboard() {
        Ui ui;
        ui.fakes.history.fill();
        QQuickItem *page = goTo(ui, 3, QSize(1270, 900));
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        QQuickItem *list = ui.inSettings("historyList"), *deeds = ui.inSettings("deeds");
        // The newest is there already, with its steps in the order they happened.
        const auto request = [&] { return ui.inSettings("chosenRequest")->property("text").toString(); };
        QVERIFY(request().startsWith("Write to the printer"));
        QCOMPARE(deeds->property("count").toInt(), 4);
        QVERIFY(!ui.inSettings("backToHistory")->isVisible());
        const QStringList told = texts(deeds);
        QVERIFY(told.indexOf("Click “New message”") > 0 && told.indexOf("Click “New message”") < told.indexOf("The message is on its way."));
        QVERIFY(told.contains("You said yes: Send this message?"));
        QVERIFY(ui.inSettings("chosenTime")->property("text").toString().startsWith("Today at"));

        ui.inSettings("clearHistory")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Tab);
        QVERIFY(list->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(request(), QString("Where do I turn on dark mode here?"));
        // Who can't see the list hears which one it is, and what came of it.
        const QString spoken = QAccessible::queryAccessibleInterface(window->activeFocusItem())->text(QAccessible::Name);
        QVERIFY2(spoken.startsWith("Where do I turn on dark mode here?, Today") && spoken.endsWith("Ollama isn't running."), qPrintable(spoken));
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(request(), QString("Clean up my downloads"));
        QVERIFY(texts(deeds).contains("You said no: Delete 14 files?") && texts(deeds).contains("Stopped"));
        QVERIFY(texts(list).contains("Yesterday"));
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(deeds->hasActiveFocus());
        // Back to the list first, and only then out of the window.
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(list->hasActiveFocus() && window->isVisible());
        QPointer<QQuickWindow> closing(window);
        QTest::keyPress(window, Qt::Key_Escape);
        QTRY_VERIFY(!closing);
    }

    void historyGoesBackToItsPlace() {
        Ui ui;
        fillWith(ui.fakes.history, 40);
        QQuickItem *page = goTo(ui, 3, QSize(500, 700));
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        QQuickItem *list = ui.inSettings("historyList"), *deeds = ui.inSettings("deeds"), *back = ui.inSettings("backToHistory");
        QVERIFY(list->isVisible() && !deeds->isVisible());
        list->forceActiveFocus(Qt::TabFocusReason);
        for (int i = 0; i < 20; ++i)
            QTest::keyClick(window, Qt::Key_Down);
        QTest::qWait(50);
        const double place = list->property("contentY").toReal();
        QVERIFY(place > 200);
        const auto isBack = [&] {
            QTest::qWait(100);
            return list->isVisible() && list->hasActiveFocus() && !deeds->isVisible() && list->property("contentY").toReal() == place && list->property("currentIndex").toInt() == 20;
        };
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(deeds->hasActiveFocus() && !list->isVisible() && back->isVisible());
        QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), QString("Request 19"));
        // The arrows are for reading now.
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), QString("Request 19"));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(isBack());
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(back->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(isBack());
        // By the mouse as well.
        Ui::click(list->property("currentItem").value<QQuickItem *>());
        QTRY_VERIFY(deeds->isVisible());
        QTest::qWait(100);
        // What happens in the meantime doesn't take it elsewhere.
        happens(ui.fakes.history, "request", "Another one");
        emit ui.fakes.history.changed();
        QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), QString("Request 19"));
        Ui::click(back);
        QTRY_VERIFY(list->isVisible());
        QTest::qWait(100);
        QCOMPARE(list->property("currentIndex").toInt(), 21);
        QVERIFY(isInSight(list->property("currentItem").value<QQuickItem *>(), list));

        // A request that is read stays there in any size, and so does the list.
        QTest::keyClick(window, Qt::Key_Return);
        window->resize(1270, 700);
        QTest::qWait(250);
        QVERIFY(list->isVisible() && deeds->hasActiveFocus());
        window->resize(500, 700);
        QTest::qWait(250);
        QVERIFY(!list->isVisible() && deeds->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Escape);
        window->resize(1270, 700);
        QTest::qWait(250);
        window->resize(420, 360);
        QTest::qWait(250);
        QVERIFY(list->hasActiveFocus() && !deeds->isVisible());
        QCOMPARE(list->property("currentIndex").toInt(), 21);
        QVERIFY(isInSight(list->property("currentItem").value<QQuickItem *>(), list));
    }

    void whatHappensLeavesHistoryInItsPlace() {
        Ui ui;
        FakeHistory &history = ui.fakes.history;
        fillWith(history, 70); // 210 entries, of which 200 are shown.
        QQuickItem *page = goTo(ui, 3, QSize(1270, 700));
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        QQuickItem *list = ui.inSettings("historyList"), *deeds = ui.inSettings("deeds");
        // Of the oldest only the two that came after its request are left.
        QCOMPARE(list->property("count").toInt(), 67);
        list->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_End);
        QTest::qWait(100);
        QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), QString("The rest of an earlier request"));
        QCOMPARE(deeds->property("count").toInt(), 2);
        QVERIFY(isInSight(list->property("currentItem").value<QQuickItem *>(), list));

        // Only what is in sight is made, and a bit more.
        int made = 0;
        walk(list, [&](const QQuickItem *one) { made += one->objectName() == "request"; });
        QVERIFY2(made > 5 && made < 30, qPrintable(QString::number(made)));

        for (int i = 0; i < 30; ++i)
            QTest::keyClick(window, Qt::Key_Up);
        QTest::qWait(100);
        const QString chosen = ui.inSettings("chosenRequest")->property("text").toString();
        QPointer<QQuickItem> line(list->property("currentItem").value<QQuickItem *>());
        const double where = line->mapToItem(list, QPointF()).y();
        // One at a time, as when a task goes on while somebody reads.
        happens(history, "request", "Write to the printer");
        emit history.changed();
        for (int i = 0; i < 12; ++i) {
            happens(history, "step", QString("Press %1").arg(i), "Mail");
            emit history.changed();
            QTest::qWait(20);
            QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), chosen);
            QVERIFY(line && line == list->property("currentItem").value<QQuickItem *>());
            QCOMPARE(line->mapToItem(list, QPointF()).y(), where);
        }
        QVERIFY(list->hasActiveFocus());

        // The one that is read grows at its end, and stays where it is.
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), QString("Write to the printer"));
        QCOMPARE(deeds->property("count").toInt(), 12);
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::qWait(50);
        const double read = deeds->property("contentY").toReal();
        happens(history, "problem", "The printer doesn't answer");
        emit history.changed();
        QTest::qWait(50);
        QCOMPARE(deeds->property("count").toInt(), 13);
        QVERIFY(qAbs(deeds->property("contentY").toReal() - read) < 1);
        QVERIFY(texts(list).contains("The printer doesn't answer"));

        // What is chosen may be the one that loses its request, and then goes.
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::keyClick(window, Qt::Key_End);
        for (int i = 0; i < 4; ++i) {
            happens(history, "step", QString("Press %1").arg(20 + i), "Mail");
            emit history.changed();
            QCOMPARE(list->property("currentIndex").toInt(), list->property("count").toInt() - 1);
        }
        // Emptied elsewhere it is simply empty.
        history.clear();
        QVERIFY(!list->isVisible() && !deeds->isVisible() && ui.inSettings("noHistory")->isVisible());
        happens(history, "request", "Once more");
        emit history.changed();
        QVERIFY(list->isVisible() && !ui.inSettings("noHistory")->isVisible());
        QCOMPARE(ui.inSettings("chosenRequest")->property("text").toString(), QString("Once more"));
    }

    void clearingHistoryTakesAnAnswer() {
        Ui ui;
        ui.fakes.history.fill();
        ui.fakes.learned.learn("the notes", "org.example.Notes.desktop");
        ui.fakes.debugLog.path = "~/debug/omargo-debug-1.log";
        QQuickItem *page = goTo(ui, 3, QSize(1270, 700));
        QVERIFY(page);
        QQuickWindow *window = ui.settingsWindow();
        QTest::mouseDClick(window, Qt::LeftButton, {}, Ui::middle(ui.inSettings("clearHistory")));
        QTRY_COMPARE(Ui::focus(window), QString("keepHistory"));
        QVERIFY(ui.inSettings("clearQuestion")->isVisible());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(Ui::focus(window), QString("clearHistory"));
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(Ui::focus(window), QString("keepHistory"));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(window->isVisible() && !ui.inSettings("clearQuestion")->isVisible());
        QCOMPARE(Ui::focus(window), QString("clearHistory"));
        QCOMPARE(ui.fakes.history.entries.size(), 10);

        const auto notice = [&] { return ui.inSettings("noHistory")->isVisible() ? ui.inSettings("noHistory")->property("text").toString() : QString(); };
        QCOMPARE(notice(), QString());
        ui.settings.setKeepLog(false);
        QVERIFY(notice().contains("nothing new comes here"));
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.fakes.history.entries.isEmpty());
        QVERIFY(ui.fakes.learned.any() && !ui.fakes.debugLog.path.isEmpty());
        QVERIFY(notice().contains("The history is off"));
        ui.settings.setKeepLog(true);
        QVERIFY(notice().startsWith("Nothing yet"));
    }
    // ---- up to here ----
    // — The window with the steps of a task —

private:
    static QQuickWindow *sidebar() { return Ui::windows("sidebar").value(0); }
    static QQuickItem *inSidebar(const QString &name) { return sidebar() ? item(sidebar()->contentItem(), name) : nullptr; }
    static bool sidebarShows(const QString &name) { return inSidebar(name) && inSidebar(name)->isVisible(); }
    static QString sidebarText(const QString &name) { return inSidebar(name) ? inSidebar(name)->property("text").toString() : QString("nothing called " + name); }
    // As the strip has it opened, or Settings with made-up steps.
    static bool openSidebar(Ui &ui, bool sample = false) {
        QMetaObject::invokeMethod(ui.engine.rootObjects().first(), "openSidebar", Q_ARG(bool, sample));
        const bool there = sidebar() && QTest::qWaitForWindowExposed(sidebar()) && QTest::qWaitForWindowActive(sidebar());
        QTest::qWait(30);
        return there;
    }
    // The panel comes up for a task and has the keyboard, until somebody goes here.
    static bool goToSidebar() {
        sidebar()->requestActivate();
        const bool there = QTest::qWaitForWindowActive(sidebar());
        QTest::qWait(30);
        return there;
    }
    static void someSteps(Ui &ui) {
        Progress &done = ui.assistant.progress;
        done.add("step", "Open Mail");
        done.add("step", "Click “New message”", "Mail");
        done.add("confirmed", "Send this message?", "Mail");
        done.add("declined", "Delete 14 files?", "Files");
        done.add("unanswered", "Pay this?", "browser");
        done.add("refused", "Omargo stays out of this window");
        done.add("stopped", "You used the mouse or keyboard");
        ui.set("request", "Mail the printer that the posters can be collected on Friday, and ask whether they can hold them until Monday");
        ui.set("step", "Type text");
        ui.set("stepCount", 4);
        ui.set("confirmation", QVariantMap{{"title", "Send this message?"}, {"detail", "To print@example.org"}, {"kind", "send"}, {"seconds", 30}});
        ui.set("problem", QVariantMap{{"message", "Ollama isn't running."}, {"action", "settings"}});
        ui.set("answer", "The posters are **ready** on Friday:\n\n- the shop is open until six\n- they hold them until Monday");
    }

private slots:
    void theSidebarShowsTheTask() {
        Ui ui;
        QVERIFY(openSidebar(ui));
        QCOMPARE(sidebar()->title(), QString("Omargo task"));
        QCOMPARE(sidebar()->width(), 380);
        sidebar()->resize(380, 1000);
        QVERIFY(sidebarShows("nothing") && !sidebarShows("steps") && !sidebarShows("foot"));
        QCOMPARE(sidebarText("heading"), QString("Task"));

        someSteps(ui);
        ui.assistant.expect({"Press Enter", "Wait a moment", "Click"});
        ui.assistant.become("acting");
        QTRY_VERIFY(sidebarShows("steps") && !sidebarShows("nothing"));
        // What was asked is only there for who wants that.
        QCOMPARE(sidebarText("heading"), QString("Task"));
        ui.settings.setShowsRequest(true);
        QCOMPARE(sidebarText("heading"), ui.assistant.request);
        QCOMPARE(sidebarText("ai"), QString("Ollama · Seer 8B"));
        ui.settings.setShowsModel(false);
        QVERIFY(!sidebarShows("ai"));

        // A check mark only for what was done.
        const QList<std::pair<QString, QString>> expected{{"check", "Open Mail"}, {"check", "Click “New message”"}, {"person", "You said yes to: Send this message?"},
            {"close", "You said no to: Delete 14 files?"}, {"question", "Not answered: Pay this?"}, {"shield", "Omargo stays out of this window"}, {"pause", "You used the mouse or keyboard"}};
        for (int i = 0; i < expected.size(); ++i) {
            QTRY_VERIFY(inSidebar(QString("step-%1").arg(i)));
            const QQuickItem *step = inSidebar(QString("step-%1").arg(i));
            QCOMPARE(step->property("sign").toString(), expected[i].first);
            QCOMPARE(step->property("text").toString(), expected[i].second);
        }
        QVERIFY(inSidebar("step-1")->property("about").toString().startsWith("Mail · "));
        // What was asked isn't told by the way it ended either.
        ui.settings.setShowsRequest(false);
        ui.assistant.progress.add("stopped", ui.assistant.request);
        QTRY_VERIFY(inSidebar("step-7"));
        QCOMPARE(sidebarText("step-7"), QString("Stopped"));

        QCOMPARE(sidebarText("now"), QString("Type text"));
        QCOMPARE(sidebarText("next-0"), QString("Press Enter"));
        QCOMPARE(sidebarText("next-1"), QString("Wait a moment"));
        QVERIFY(!inSidebar("next-2"));
        ui.settings.setShowsNext(false);
        QTRY_VERIFY(!inSidebar("next-0"));

        ui.assistant.become("thinking");
        QCOMPARE(sidebarText("now"), QString("Looking at the screen…"));
        ui.set("slow", true);
        QCOMPARE(sidebarText("now"), QString("Still looking at the screen…"));
        // All of the task, when the AI said what its parts are.
        ui.settings.setShowsNext(true);
        ui.assistant.follow({"Open the mail", "Write it", "Add the report", "Ask before sending"}, 1);
        QCOMPARE(sidebarText("now"), QString("Write it"));
        QCOMPARE(inSidebar("now")->property("about").toString(), QString("Still looking at the screen…"));
        QTRY_VERIFY(inSidebar("next-1"));
        QCOMPARE(sidebarText("next-0"), QString("Add the report"));
        QCOMPARE(sidebarText("next-1"), QString("Ask before sending"));
        ui.assistant.follow({}, 0);
        ui.assistant.become("confirming");
        QCOMPARE(sidebarText("now"), QString("Needs your answer"));
        QCOMPARE(inSidebar("now")->property("about").toString(), QString("Send this message?"));
        // The one real question is in the panel.
        for (const char *button : {"yes", "no"})
            QVERIFY(!inSidebar(button));
        ui.assistant.become("paused");
        QCOMPARE(sidebarText("now"), QString("You used the mouse or keyboard"));
        ui.assistant.toldToWait = true;
        ui.assistant.become("paused");
        QCOMPARE(sidebarText("now"), QString("Waiting for you"));
        ui.assistant.become("done");
        QTRY_VERIFY(sidebarShows("answerView"));
        QVERIFY(!sidebarShows("now") && !sidebarShows("pause") && !sidebarShows("stop"));
        ui.assistant.become("problem");
        QCOMPARE(sidebarText("now"), QString("Ollama isn't running."));
        ui.assistant.progress.clear();
        ui.assistant.become("hidden");
        QTRY_VERIFY(sidebarShows("nothing") && !sidebarShows("foot"));
        QCOMPARE(ui.taken(), QStringList());
    }

    // It stays where it is, and so does all that is in it. Only the panel makes way.
    void aLinkInTheSidebarLeavesItAlone() {
        Ui ui;
        QVERIFY(openSidebar(ui));
        sidebar()->resize(380, 1000);
        someSteps(ui);
        ui.set("answer", "[look](https://example.org/look)");
        ui.assistant.become("done");
        QTRY_VERIFY(sidebarShows("answerView"));
        QQuickItem *words = item(inSidebar("answerView"), "answer");
        QVERIFY(words);
        ui.taken();
        visited.clear();
        const auto link = [words]() -> QPoint {
            for (int y = 4; y < words->height(); y += 6)
                for (int x = 4; x < words->width(); x += 6) {
                    QString found;
                    QMetaObject::invokeMethod(words, "linkAt", Q_RETURN_ARG(QString, found), Q_ARG(double, x), Q_ARG(double, y));
                    if (!found.isEmpty())
                        return words->mapToScene(QPointF(x, y)).toPoint();
                }
            return {};
        };
        QTRY_VERIFY(!link().isNull());
        QTest::qWait(300);
        QVERIFY(link().y() < sidebar()->height());
        QTest::mouseClick(sidebar(), Qt::LeftButton, {}, link());
        QTRY_COMPARE(visited, QList<QUrl>{QUrl("https://example.org/look")});
        QTest::qWait(100);
        QCOMPARE(ui.taken(), QStringList());
        QVERIFY(sidebarShows("answerView"));
        visited.clear();
    }

    // The strip under the bar is over everything, so no label may be behind it.
    void labelsKeepClearOfTheStrip() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        const QString words = "Press this one and wait until it is done";
        const QVariantList marks{mark("circle", QRect(10, 60, 90, 30), words, 1), mark("box", QRect(700, 130, 90, 30), words, 2), mark("arrow", QRect(300, 150, 60, 30), words, 3),
                                 mark("arrow", QRect(1850, 240, 60, 30), words, 4), mark("note", QRect(1100, 20, 0, 0), words), mark("box", QRect(960, 1040, 90, 30), words, 5)};
        const auto plates = [&] {
            QList<QRectF> found;
            walk(left->contentItem(), [&](QQuickItem *one) {
                if (one->objectName() == "plate" && one->parentItem()->opacity() > 0)
                    found << QRectF(one->position(), one->size());
            });
            return found;
        };
        ui.set("marks", marks);
        QTRY_COMPARE(plates().size(), marks.size());
        const QList<QRectF> before = plates();
        // The one below it leaves the most room, and the note is where it was put.
        QCOMPARE(before[4].topLeft(), QPointF(1100, 20));

        ui.assistant.setDocked(true);
        QVERIFY(ui.open("listening"));
        const int strip = ui.panel()->property("taken").toInt();
        QVERIFY2(strip > 40 && strip < 400, qPrintable(QString::number(strip)));
        QTRY_VERIFY(plates()[4].top() >= strip);
        const QList<QRectF> after = plates();
        for (int i = 0; i < after.size(); ++i) {
            QVERIFY2(after[i].top() >= strip && after[i].bottom() <= 1080, qPrintable(QString("label %1").arg(i + 1)));
            for (int j = 0; j < i; ++j)
                QVERIFY2(!after[i].intersects(after[j]), qPrintable(QString("labels %1 and %2").arg(i + 1).arg(j + 1)));
        }
        // What wasn't in the way stays where it was, and all of them once it goes.
        QCOMPARE(after[5], before[5]);
        ui.assistant.hide();
        QTRY_COMPARE(ui.panel()->property("taken").toInt(), 0);
        QTest::qWait(50);
        QCOMPARE(plates(), after);
        // On another monitor there is nothing to stay clear of.
        QCOMPARE(ui.overlay("right")->property("taken").toInt(), 0);
        // The small panel gives way itself.
        ui.assistant.setDocked(false);
        QVERIFY(ui.open("listening"));
        QCOMPARE(ui.panel()->property("taken").toInt(), 0);
    }

    // Lines as with a pen, something in 3D, a color over a part, and the labels together.
    void whatIsDrawnOverTheScreen() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        const auto pen = [](const QList<QPoint> &points, const char *color, bool closed = false, bool arrow = false, const char *label = "") {
            QVariantList line;
            QRect box;
            for (const QPoint &at : points) {
                line << QVariant(at);
                box |= QRect(at, QSize(1, 1));
            }
            return QVariantMap{{"shape", "pen"}, {"color", color}, {"x", box.x()}, {"y", box.y()}, {"width", box.width()}, {"height", box.height()}, {"label", label}, {"line", line}, {"thick", 6},
                               {"closed", closed}, {"filled", closed}, {"arrow", arrow}, {"begins", 0}, {"takes", 120}};
        };
        QVariantMap one = mark("highlight", QRect(60, 60, 160, 30), "The total of this month", 1), two = mark("circle", QRect(300, 60, 90, 30), "What was paid", 2);
        one["listed"] = two["listed"] = true;
        two["color"] = "green";
        const QVariantMap engine = QJsonDocument::fromJson(R"({"title":"A wheel","parts":[{"shape":"tube","size":"0.6,2,1.5","along":"z","color":"black","label":"Tyre"},
            {"shape":"box","size":"0.1,3,0.2","color":"silver","copies":5,"around":"z","label":"Spoke"},{"shape":"cylinder","size":"0.9,0.3","along":"z","color":"gold","label":"Hub"}]})").object().toVariantMap();
        QVariantMap model = mark("model", QRect(470, 140, 460, 320), "");
        model["model"] = engine;
        ui.set("marks", QVariantList{one, two, model, pen({{60, 200}, {140, 160}, {220, 240}, {300, 180}}, "orange", false, true, "It goes up"), pen({{100, 320}, {200, 300}, {220, 400}, {90, 420}}, "blue", true)});
        QTRY_VERIFY(left->isVisible());
        const auto all = [&](const QString &name) {
            QList<QQuickItem *> found;
            walk(left->contentItem(), [&](QQuickItem *one) {
                if (one->objectName() == name && one->isVisible())
                    found << one;
            });
            return found;
        };
        QTRY_COMPARE(all("pen").size(), 2);
        QTRY_COMPARE(all("pen").first()->property("drawn").toReal(), 1.0);
        QCOMPARE(all("highlight").size(), 1);
        QCOMPARE(all("scene").size(), 1);
        // The labels are in the list, and only their numbers at the marks.
        QCOMPARE(all("markList").size(), 1);
        QTest::qWait(600); // The plates have come up by then.
        const QImage first = left->grabWindow();
        QTest::qWait(700);
        const QImage later = left->grabWindow();
        QVERIFY(!first.isNull());
        // It turns, and what is drawn with a pen stays as it is.
        QVERIFY(first.copy(480, 180, 440, 260) != later.copy(480, 180, 440, 260));
        QCOMPARE(first.copy(40, 150, 300, 300), later.copy(40, 150, 300, 300));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            QImage picture(later.size(), QImage::Format_RGB32);
            picture.fill(QColor("#e9ecef"));
            QPainter(&picture).drawImage(0, 0, later);
            picture.save(path + "/drawing.png");
        }
        ui.set("marks", QVariantList());
        QTRY_VERIFY(!left->isVisible());
    }

    // What is there isn't made anew when something comes with it, so nothing blinks.
    void aDrawingIsAddedToBeforeTheirEyes() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        const auto pen = [](int id, const QPoint &from, const QPoint &to) {
            return QVariantMap{{"shape", "pen"}, {"color", "red"}, {"x", from.x()}, {"y", from.y()}, {"width", to.x() - from.x() + 1}, {"height", to.y() - from.y() + 1}, {"label", ""},
                               {"line", QVariantList{from, to}}, {"thick", 6}, {"begins", 0}, {"takes", 150}, {"id", id}};
        };
        const auto model = [](const QByteArray &more) {
            QVariantMap one = mark("model", QRect(470, 140, 460, 320), "");
            one["id"] = 1;
            one["model"] = QJsonDocument::fromJson("{\"parts\":[{\"shape\":\"box\",\"size\":\"2,1,1\",\"label\":\"Body\"}" + more + "]}").object().toVariantMap();
            return one;
        };
        const auto all = [&](const QString &name) {
            QList<QQuickItem *> found;
            walk(left->contentItem(), [&](QQuickItem *one) {
                if (one->objectName() == name)
                    found << one;
            });
            return found;
        };
        ui.set("marks", QVariantList{model(""), pen(2, {60, 200}, {200, 260}), pen(3, {60, 300}, {200, 360})});
        QTRY_COMPARE(all("pen").size(), 2);
        QTRY_VERIFY(all("pen")[0]->property("drawn").toReal() == 1 && all("pen")[1]->property("drawn").toReal() == 1);
        const QList<QQuickItem *> lines = all("pen"), scenes = all("scene");
        QCOMPARE(scenes.size(), 1);
        QTest::qWait(300); // And the model is there.

        // Another line before the last, another part, and the first line away.
        QVariantMap again = pen(3, {60, 300}, {200, 360});
        again["takes"] = 0;
        ui.set("marks", QVariantList{model(",{\"shape\":\"ball\",\"size\":\"1\",\"at\":\"2,0,0\",\"label\":\"Head\"}"), pen(4, {60, 400}, {200, 460}), again});
        QCOMPARE(lines[1]->property("drawn").toReal(), 1.0);
        QCOMPARE(lines[1]->parentItem()->parentItem()->opacity(), 1.0);
        QVERIFY(!left->grabWindow().isNull());
        QTRY_COMPARE(all("pen").size(), 2);
        QVERIFY(all("pen").contains(lines[1]) && all("scene") == scenes);
        // Nor does it come up once more when everything gets its place again.
        for (int i = 0; i < 12; ++i) {
            QCOMPARE(lines[1]->parentItem()->parentItem()->opacity(), 1.0);
            QTest::qWait(10);
        }
        const QQuickItem *fresh = all("pen")[0] == lines[1] ? all("pen")[1] : all("pen")[0];
        QVERIFY(fresh->property("drawn").toReal() < 1);
        QTRY_COMPARE(fresh->property("drawn").toReal(), 1.0);
        QCOMPARE(lines[1]->property("drawn").toReal(), 1.0);
        QCOMPARE(scenes[0]->property("model").toMap().value("parts").toList().size(), 2);
        ui.set("marks", QVariantList());
        QTRY_VERIFY(!left->isVisible());
        QTRY_VERIFY(all("pen").isEmpty());
    }

    // From one monitor to the next, with each of them showing the part that is on it, and
    // then off the screen. It is drawn once, and nobody's desktop is drawn for nothing.
    void whatMovesGoesOverBothMonitors() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left"), *right = ui.overlay("right");
        const QRect one = left->screen()->geometry(), other = right->screen()->geometry();
        // Also what isn't on that monitor now.
        const std::function<QList<QQuickItem *>(QQuickItem *, const QString &)> within = [&within](QQuickItem *of, const QString &name) {
            QList<QQuickItem *> found;
            for (QQuickItem *child : of->childItems())
                found += (child->objectName() == name ? QList<QQuickItem *>{child} : QList<QQuickItem *>()) + within(child, name);
            return found;
        };
        const auto moving = [&within](QQuickWindow *window) { return within(window->contentItem(), "moving").value(0); };
        QVariantMap model = mark("model", QRect(300, 200, 300, 180), "");
        model["id"] = 1;
        model["model"] = QJsonDocument::fromJson(R"({"title":"Jet","parts":[{"shape":"cylinder","size":"4,0.45","color":"silver","label":"Body"},{"shape":"cone","size":"1,0.45,0.05","at":"2.5,0,0","color":"red"},
            {"shape":"box","size":"1,0.1,5","color":"blue","label":"Wing"},{"shape":"box","size":"0.6,1,0.1","at":"-1.8,0.6,0","color":"red"}]})").object().toVariantMap();
        QVariantMap tail{{"shape", "pen"}, {"color", "orange"}, {"x", 200}, {"y", 290}, {"width", 80}, {"height", 1}, {"label", "HELLO"}, {"line", QVariantList{QPoint(200, 290), QPoint(279, 290)}},
                         {"thick", 6}, {"begins", 0}, {"takes", 0}, {"id", 2}};
        Way::Asked asked;
        asked.points = {{one.left() - 100.0, 400}, {one.center().x() + 0.0, 300}, {other.center().x() + 0.0, 350}, {other.right() + 200.0, 200}};
        asked.front = "right";
        asked.takes = 2600;
        Way way(asked, QRectF(200, 200, 400, 180).center(), 220, {one, other});
        way.begin(7, QDateTime::currentMSecsSinceEpoch());
        model["way"] = tail["way"] = QVariant::fromValue(way);
        ui.set("marks", QVariantList{model, tail});
        QTRY_VERIFY(left->isVisible() && right->isVisible());
        QTRY_VERIFY(moving(left) && moving(right));
        QQuickItem *first = moving(left), *second = moving(right);
        // What it is made of is there on both, without a panel around it, and it stays the same.
        const QList<QQuickItem *> scenes = within(first, "scene") + within(second, "scene"), pens = within(first, "pen") + within(second, "pen");
        QCOMPARE(scenes.size(), 2);
        QCOMPARE(pens.size(), 2);
        QVERIFY(scenes[0]->property("bare").toBool() && pens[0]->property("drawn").toReal() == 1);
        QTRY_VERIFY(first->isVisible());
        QVERIFY(!second->isVisible());
        const QPointF still(second->x(), second->y());
        const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES");
        const auto keep = [&](const QString &name) {
            if (path.isEmpty())
                return;
            QImage picture(one.united(other).size(), QImage::Format_RGB32);
            picture.fill(QColor("#e9ecef"));
            QPainter painter(&picture);
            painter.drawImage(one.topLeft() - one.united(other).topLeft(), left->grabWindow());
            painter.drawImage(other.topLeft() - one.united(other).topLeft(), right->grabWindow());
            painter.end();
            picture.save(path + "/plane-" + name + ".png");
        };
        QTest::qWait(450);
        keep("1");
        QVERIFY(!second->isVisible() && still == QPointF(second->x(), second->y()));
        QTRY_VERIFY(first->isVisible() && second->isVisible());
        // At the same place for both.
        const Way::Place at = way.at(QDateTime::currentMSecsSinceEpoch(), one);
        QVERIFY2(std::abs(first->x() + one.left() - at.x) < 60 && std::abs(second->x() + other.left() - first->x() - one.left()) < 60, qPrintable(QString::number(first->x() + one.left() - at.x)));
        // Another thing drawn beside it changes nothing about it.
        QVariantMap tree = tail;
        tree.remove("way");
        tree["id"] = 3;
        ui.set("marks", QVariantList{model, tail, tree});
        QTest::qWait(60);
        QVERIFY(moving(left) == first && moving(right) == second);
        QCOMPARE(within(first, "scene") + within(second, "scene"), scenes);
        QCOMPARE(scenes[0]->parentItem()->parentItem()->opacity(), 1.0);
        keep("2");
        QTRY_VERIFY(!first->isVisible() && second->isVisible());
        const QPointF last(first->x(), first->y());
        QTest::qWait(150);
        keep("3");
        QCOMPARE(QPointF(first->x(), first->y()), last);
        QTRY_VERIFY(!second->isVisible() && second->property("over").toBool());
        ui.set("marks", QVariantList());
        QTRY_VERIFY(!left->isVisible() && !right->isVisible());
        QTRY_VERIFY(!moving(left) && !moving(right));
    }

    // What comes from the other monitor has its words where they belong, the monitor it left has
    // nothing over it any more, and a change to one of them leaves the others as they are.
    // What stands there sets off, or a part of what goes stops: nothing of it is gone for a
    // moment, and the overlay isn't taken away and put back.
    void whatSetsOffDoesNotBlink() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left"), *right = ui.overlay("right");
        const QRect one = left->screen()->geometry(), other = right->screen()->geometry();
        const std::function<QList<QQuickItem *>(QQuickItem *, const QString &)> within = [&within](QQuickItem *of, const QString &name) {
            QList<QQuickItem *> found;
            for (QQuickItem *child : of->childItems())
                found += (child->objectName() == name ? QList<QQuickItem *>{child} : QList<QQuickItem *>()) + within(child, name);
            return found;
        };
        QVariantMap model = mark("model", QRect(300, 200, 300, 180), "");
        model["id"] = 1;
        model["model"] = QJsonDocument::fromJson(R"({"parts":[{"shape":"cylinder","size":"4,0.45","color":"silver"}]})").object().toVariantMap();
        QVariantMap banner{{"shape", "pen"}, {"color", "orange"}, {"x", 400}, {"y", 400}, {"width", 100}, {"height", 1}, {"label", ""}, {"line", QVariantList{QPoint(400, 400), QPoint(499, 400)}},
                           {"thick", 6}, {"begins", 0}, {"takes", 0}, {"id", 2}};
        ui.set("marks", QVariantList{model, banner});
        QTRY_VERIFY(left->isVisible() && within(left->contentItem(), "scene").size() == 1);
        QTest::qWait(400);

        QSignalSpy seen(left, &QWindow::visibleChanged);
        // How much of each shows: of the item itself, and of all that it is in.
        const auto least = [&](const QString &name) {
            qreal most = 0;
            for (QQuickItem *item : within(left->contentItem(), name)) {
                qreal all = 1;
                for (QQuickItem *at = item; at; at = at->parentItem())
                    all *= at->isVisible() ? at->opacity() : 0;
                most = qMax(most, all);
            }
            return most;
        };
        const auto stays = [&] {
            for (int i = 0; i < 12; ++i) {
                if (least("scene") < 1 || least("pen") < 1)
                    return false;
                QTest::qWait(20);
            }
            return true;
        };
        Way::Asked asked;
        asked.points = {{one.center().x() - 100.0, 300}, {one.center().x() + 100.0, 300}};
        asked.times = 0;
        asked.back = true;
        asked.takes = 3000;
        Way way(asked, QRectF(300, 200, 300, 200).center(), 220, {one, other});
        way.begin(1, QDateTime::currentMSecsSinceEpoch());
        model["way"] = banner["way"] = QVariant::fromValue(way);
        ui.set("marks", QVariantList{model, banner});
        QVERIFY(stays());
        QVERIFY(within(left->contentItem(), "scene").last()->property("goesOn").toBool());
        // The banner stays behind.
        way.stop(QDateTime::currentMSecsSinceEpoch());
        way.setId(2);
        banner["way"] = QVariant::fromValue(way);
        banner["since"] = "2";
        ui.set("marks", QVariantList{model, banner});
        QVERIFY(stays());
        QCOMPARE(within(left->contentItem(), "moving").size(), 2);
        QCOMPARE(seen.size(), 0);
        // And when it is all taken away, so is the overlay.
        ui.set("marks", QVariantList());
        QTRY_VERIFY(!left->isVisible());
        QCOMPARE(seen.size(), 1);
    }

    void whatComesFromTheOtherMonitor() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left"), *right = ui.overlay("right");
        const QRect one = left->screen()->geometry(), other = right->screen()->geometry();
        const std::function<QList<QQuickItem *>(QQuickItem *, const QString &)> within = [&within](QQuickItem *of, const QString &name) {
            QList<QQuickItem *> found;
            for (QQuickItem *child : of->childItems())
                found += (child->objectName() == name ? QList<QQuickItem *>{child} : QList<QQuickItem *>()) + within(child, name);
            return found;
        };
        QVariantMap model = mark("model", QRect(300, 200, 300, 180), "");
        model["id"] = 1;
        model["model"] = QJsonDocument::fromJson(R"({"parts":[{"shape":"cylinder","size":"4,0.45","color":"silver"}]})").object().toVariantMap();
        QVariantMap banner{{"shape", "pen"}, {"color", "orange"}, {"x", 400}, {"y", 400}, {"width", 100}, {"height", 1}, {"label", "Happy birthday"}, {"line", QVariantList{QPoint(400, 400), QPoint(499, 400)}},
                           {"thick", 6}, {"begins", 0}, {"takes", 0}, {"id", 2}};
        Way::Asked asked;
        asked.points = {{one.center().x() + 0.0, 300}, {other.center().x() + 0.0, 300}};
        asked.front = "up";
        asked.takes = 700;
        Way way(asked, QRectF(300, 200, 300, 200).center(), 220, {one, other});
        way.begin(3, QDateTime::currentMSecsSinceEpoch());
        const auto put = [&] {
            model["way"] = banner["way"] = QVariant::fromValue(way);
            model["since"] = banner["since"] = QString::number(way.stopped()) + QString::number(way.id());
            ui.set("marks", QVariantList{model, banner});
        };
        put();
        QTRY_VERIFY(left->isVisible() && right->isVisible());
        QTRY_VERIFY(!left->isVisible());
        QVERIFY(right->isVisible());
        QQuickItem *moving = within(right->contentItem(), "moving").value(0), *scene = within(right->contentItem(), "scene").value(0);
        QVERIFY(moving && scene && moving->isVisible());
        QTRY_VERIFY(moving->property("over").toBool());
        // Under the middle of its stroke, and that is where the middle of all of it is.
        const auto words = [&] { return within(moving, "plate").last()->mapRectToItem(moving, QRectF({}, within(moving, "plate").last()->size())); };
        QVERIFY2(words().width() > 60 && std::abs(words().center().x()) < 12, qPrintable(QString("%1 wide, at %2").arg(words().width()).arg(words().center().x())));
        // Up is up: only what lies flat in the picture leans.
        QCOMPARE(scene->rotation(), 0.0);

        banner["color"] = "blue";
        banner["id"] = 3;
        put();
        QTest::qWait(300);
        QCOMPARE(within(right->contentItem(), "moving").value(0), moving);
        QCOMPARE(within(moving, "scene"), QList<QQuickItem *>{scene});
        QCOMPARE(within(moving, "pen").size(), 1);
        QVERIFY(std::abs(words().center().x()) < 12);

        // Back to the first, with a new number: then that one shows it again.
        asked.points = {{other.center().x() + 0.0, 300}, {one.center().x() + 0.0, 300}};
        asked.front = "right";
        way = Way(asked, QRectF(300, 200, 300, 200).center(), 220, {one, other});
        way.begin(4, QDateTime::currentMSecsSinceEpoch());
        put();
        QTRY_VERIFY(left->isVisible());
        QTRY_VERIFY(!right->isVisible());
        QVERIFY(left->isVisible());
        QVERIFY(within(left->contentItem(), "scene").value(0)->rotation() != 0);
        ui.set("marks", QVariantList());
        QTRY_VERIFY(!left->isVisible() && !right->isVisible());
    }

    // To the left it is as in a mirror, but what is written there is still to be read.
    void whatGoesBackTurnsRound() {
        Ui ui;
        QQuickWindow *left = ui.overlay("left");
        const QRect one = left->screen()->geometry();
        QVariantMap bird{{"shape", "pen"}, {"color", "red"}, {"x", 100}, {"y", 100}, {"width", 100}, {"height", 60}, {"label", "Tweet"}, {"line", QVariantList{QPoint(100, 130), QPoint(199, 100), QPoint(180, 159)}},
                         {"thick", 6}, {"closed", true}, {"begins", 0}, {"takes", 0}, {"id", 1}};
        Way::Asked asked;
        asked.points = {{one.left() + 700.0, one.top() + 200.0}, {one.left() + 300.0, one.top() + 200.0}};
        asked.front = "right";
        asked.takes = 400;
        Way way(asked, {150, 130}, 90, {one});
        way.begin(1, QDateTime::currentMSecsSinceEpoch());
        bird["way"] = QVariant::fromValue(way);
        ui.set("marks", QVariantList{bird});
        QQuickItem *moving = nullptr, *plate = nullptr;
        const auto look = [&] {
            walk(left->contentItem(), [&](QQuickItem *item) {
                moving = item->objectName() == "moving" ? item : moving;
                plate = item->objectName() == "plate" && item->isVisible() ? item : plate;
            });
            return moving && moving->property("over").toBool() && plate;
        };
        QTRY_VERIFY(look());
        QCOMPARE(moving->property("flip").toReal(), -1.0);
        QCOMPARE(QPointF(moving->x(), moving->y()), QPointF(300, 200));
        QTest::qWait(250);
        // Under its middle, and as wide as ever.
        const QRectF words = plate->mapRectToScene(QRectF(0, 0, plate->width(), plate->height()));
        QVERIFY2(words.width() > 0 && std::abs(words.center().x() - 300) < 12 && words.top() > 220, qPrintable(QString("%1,%2").arg(words.center().x()).arg(words.top())));
        // Its point is on the left now.
        const QImage picture = left->grabWindow();
        const qreal ratio = picture.devicePixelRatio();
        const auto red = [&](const QPoint &at) { const QColor c = picture.pixelColor(QPoint(qRound(at.x() * ratio), qRound(at.y() * ratio))); return c.red() > 150 && c.green() < 130; };
        const auto any = [&](const QRect &in) {
            for (int y = in.top(); y <= in.bottom(); ++y)
                for (int x = in.left(); x <= in.right(); ++x)
                    if (red({x, y}))
                        return true;
            return false;
        };
        QVERIFY(any(QRect(244, 160, 14, 24)) && !any(QRect(342, 160, 14, 24)));
    }

    void marksAreSeenOnEveryBackground() {
        const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES");
        for (const bool light : {false, true}) {
            Ui ui;
            QVERIFY(QDir(ui.home.path()).mkpath("theme"));
            QVERIFY(write(ui.home.filePath("theme/colors.toml"), light ? "accent = \"#1e66f5\"\nbackground = \"#eff1f5\"\nforeground = \"#4c4f69\"\n" : "accent = \"#7aa2f7\"\nbackground = \"#1a1b26\"\nforeground = \"#a9b1d6\"\n"));
            QMetaObject::invokeMethod(&ui.theme, "reload");
            QTRY_COMPARE(ui.theme.accent(), QColor(light ? "#1e66f5" : "#7aa2f7"));
            QVariantMap red = mark("box", QRect(120, 330, 90, 30), "Not this one", 5), plain = mark("circle", QRect(100, 60, 60, 24), "The clock"), numbered = mark("box", QRect(800, 180, 120, 30), "", 6);
            red["color"] = "red";
            ui.set("marks", QVariantList{plain, mark("box", QRect(420, 120, 120, 30), "First press this one, and wait until it is done", 1), mark("arrow", QRect(700, 330, 80, 30), "Then this", 2),
                                         mark("circle", QRect(420, 320, 90, 30), "And here", 3), mark("note", QRect(560, 40, 0, 0), "Only a note", 4), red, numbered});
            ui.set("pointer", QPointF(300, 220));
            ui.set("pointerVisible", true);
            QTest::qWait(500);
            QImage marks = ui.overlay("left")->grabWindow().copy(0, 0, 960, 440);
            for (const QColor &ground : {QColor("#101014"), QColor("#fafafa"), QColor("#7f8791")}) {
                QImage picture(marks.size(), QImage::Format_RGB32);
                picture.fill(ground);
                QPainter(&picture).drawImage(0, 0, marks);
                // A line through the left side of each ring.
                for (const QPoint &at : {QPoint(80, 72), QPoint(405, 135), QPoint(105, 345)}) {
                    double most = 0;
                    for (int x = 0; x < 30; ++x)
                        most = std::max(most, contrast(picture.pixelColor(at.x() + x, at.y()), ground));
                    QVERIFY2(most >= 2, qPrintable(QString("%1 on %2 at %3").arg(light ? "light" : "dark", ground.name()).arg(at.x()) + QString(": %1").arg(most)));
                }
                if (!path.isEmpty())
                    picture.save(QString("%1/marks-%2-on-%3.png").arg(path, light ? "light" : "dark", ground.name().mid(1)));
            }
        }
    }

    void theSidebarFitsWhereItIsPut_data() {
        QTest::addColumn<bool>("light");
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("dark") << false << false;
        QTest::newRow("light") << true << false;
        QTest::newRow("dark, right to left") << false << true;
        QTest::newRow("light, right to left") << true << true;
    }
    void theSidebarFitsWhereItIsPut() {
        QFETCH(bool, light);
        QFETCH(bool, mirrored);
        // What the user asked and the name of a model may be cut short; the rest may not.
        const QStringList cut{"heading", "ai"};
        Longer longer;
        if (mirrored)
            QCoreApplication::installTranslator(&longer);
        QGuiApplication::setLayoutDirection(mirrored ? Qt::RightToLeft : Qt::LeftToRight);
        const auto back = qScopeGuard([&] {
            QGuiApplication::setLayoutDirection(Qt::LeftToRight);
            QCoreApplication::removeTranslator(&longer);
        });
        QStringList wrong;
        {
            Ui ui;
            QVERIFY(QDir(ui.home.path()).mkpath("theme"));
            QVERIFY(write(ui.home.filePath("theme/colors.toml"), light ? "accent = \"#1e66f5\"\nbackground = \"#eff1f5\"\nforeground = \"#4c4f69\"\ngreen = \"#40a02b\"\nyellow = \"#df8e1d\"\n"
                                                                       : "accent = \"#7aa2f7\"\nbackground = \"#1a1b26\"\nforeground = \"#a9b1d6\"\n"));
            QMetaObject::invokeMethod(&ui.theme, "reload");
            QTRY_COMPARE(ui.theme.accent(), QColor(light ? "#1e66f5" : "#7aa2f7"));
            ui.settings.setShowsRequest(true);
            someSteps(ui);
            ui.assistant.expect({"Press Enter", "Click “Send”"});
            QVERIFY(openSidebar(ui));
            const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES");
            for (const QSize size : {QSize(320, 660), QSize(380, 660), QSize(440, 660), QSize(900, 660), QSize(320, 300), QSize(380, 300), QSize(900, 300)}) {
                sidebar()->resize(size);
                for (const QString state : {"hidden", "thinking", "acting", "confirming", "paused", "done", "problem"}) {
                    ui.assistant.become(state);
                    QTest::qWait(40);
                    const QString where = QString("%1 at %2x%3: ").arg(state).arg(size.width()).arg(size.height());
                    walk(sidebar()->contentItem(), [&](QQuickItem *one) {
                        const QRectF at = one->mapRectToScene(QRectF(0, 0, one->width(), one->height()));
                        const bool text = one->inherits("QQuickText"), button = one->inherits("QQuickAbstractButton");
                        if (text && !cut.contains(one->objectName()) && (one->property("truncated").toBool() || one->property("contentWidth").toReal() > one->width() + 1))
                            wrong << where + "cut off: " + one->property("text").toString();
                        if ((text || button) && (at.left() < 0 || at.right() > size.width() + 1))
                            wrong << where + "beside the window: " + one->property("text").toString();
                        // The list scrolls; the rest has to be there.
                        if (button && (at.top() < 0 || at.bottom() > size.height() + 1))
                            wrong << where + "below the window: " + one->property("text").toString();
                    });
                    if (inSidebar("steps")->isVisible() && inSidebar("steps")->height() < 60)
                        wrong << where + QString("only %1 for the steps").arg(inSidebar("steps")->height());
                    if (!path.isEmpty())
                        sidebar()->grabWindow().save(QString("%1/sidebar-%2x%3-%4%5-%6.png").arg(path).arg(size.width()).arg(size.height()).arg(light ? "light" : "dark", mirrored ? "-rtl" : "", state));
                }
            }
        }
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join('\n')));
    }

    // The last step says so already. Only when there is more to say it is said below it too.
    void beingStoppedIsSaidOnce() {
        Ui ui;
        QVERIFY(openSidebar(ui));
        ui.assistant.progress.add("step", "Open Mail");
        ui.assistant.become("acting");
        ui.assistant.progress.add("stopped", ui.assistant.request);
        ui.set("answer", "Stopped.");
        ui.assistant.become("done");
        QTRY_COMPARE(sidebarText("step-1"), QString("Stopped"));
        QTRY_VERIFY(sidebarShows("step-1") && !sidebarShows("answerView"));
        ui.set("answer", "Stopped.\n\nWhat you said meanwhile was lost.");
        QTRY_VERIFY(sidebarShows("answerView"));
        // An answer of the same word, to somebody who had something else stopped.
        ui.assistant.progress.add("step", "Press Pause");
        ui.set("answer", "Stopped.");
        QTRY_VERIFY(sidebarShows("answerView"));
    }

    // What the user saw happen looks the same when they look it up.
    void whatHappenedHasOneSign() {
        const QList<std::pair<const char *, const char *>> kinds{{"step", "check"}, {"confirmed", "person"}, {"declined", "close"}, {"unanswered", "question"},
                                                                 {"refused", "shield"}, {"problem", "warning"}, {"stopped", "pause"}};
        Ui ui;
        happens(ui.fakes.history, "request", "Tidy up");
        for (const auto &[kind, sign] : kinds) {
            happens(ui.fakes.history, kind, "This and that");
            ui.assistant.progress.add(kind, "This and that");
        }
        happens(ui.fakes.history, "stopped", "Tidy up");
        ui.set("request", "Tidy up");
        ui.assistant.progress.add("stopped", "Tidy up");
        QVERIFY(openSidebar(ui));
        sidebar()->resize(380, 1000);
        ui.assistant.become("acting");
        ui.assistant.expect({"Press Enter"});
        QStringList here, there, expected;
        for (const auto &[kind, sign] : kinds)
            expected << sign;
        expected << "stop";
        QTRY_VERIFY(inSidebar(QString("step-%1").arg(expected.size() - 1)) && inSidebar("next-0"));
        for (int i = 0; i < expected.size(); ++i)
            here << inSidebar(QString("step-%1").arg(i))->property("sign").toString();
        QCOMPARE(here, expected);
        // Nor does something that is still to come look like something that happened.
        QVERIFY(!expected.contains(inSidebar("next-0")->property("sign").toString()));

        QVERIFY(goTo(ui, 3, QSize(1270, 1000)));
        walk(ui.inSettings("deeds"), [&](QQuickItem *one) {
            if (one->property("kind").isValid() && one->property("sign").isValid())
                there << one->property("sign").toString();
        });
        QCOMPARE(there, expected);
    }

    void theSidebarFollowsTheNewest() {
        Ui ui;
        for (int i = 0; i < Progress::most; ++i)
            ui.assistant.progress.add("step", QString("Click “Button %1” in a list that is long enough to need more than one line").arg(i), "Mail");
        ui.set("step", "Type text");
        ui.set("stepCount", 100);
        QVERIFY(openSidebar(ui));
        ui.assistant.become("acting");
        QQuickItem *list = inSidebar("steps");
        const auto atEnd = [&] {
            const QQuickItem *now = inSidebar("now");
            return now && now->isVisible() && now->mapToItem(list, QPointF(0, now->height())).y() <= list->height() + 1 && now->mapToItem(list, QPointF()).y() > 0;
        };
        QTRY_VERIFY(atEnd());
        ui.assistant.progress.add("step", "One more");
        QTest::qWait(60);
        QTRY_VERIFY(atEnd());
        sidebar()->resize(320, 300);
        QTest::qWait(60);
        QTRY_VERIFY(atEnd());
        // Only a few of them are there to be drawn.
        QVERIFY(list->property("contentItem").value<QQuickItem *>()->childItems().size() < 40);

        // Whoever reads back is left alone.
        QVERIFY(goToSidebar());
        list->forceActiveFocus();
        QTest::keyClick(sidebar(), Qt::Key_PageUp);
        QTest::keyClick(sidebar(), Qt::Key_PageUp);
        QVERIFY(!atEnd());
        const auto reading = [&] { return inSidebar("step-99") ? inSidebar("step-99")->mapToItem(list, QPointF()).y() : -1; };
        const qreal before = reading();
        QVERIFY(before > 0);
        // The oldest goes for it, so that is one up.
        ui.assistant.progress.add("step", "And another");
        QTest::qWait(60);
        QVERIFY(!atEnd());
        QVERIFY(inSidebar("step-98"));
        QCOMPARE(inSidebar("step-98")->mapToItem(list, QPointF()).y(), before);
        QTest::keyClick(sidebar(), Qt::Key_End);
        QTRY_VERIFY(atEnd());
        ui.assistant.progress.add("step", "The last");
        QTest::qWait(60);
        QTRY_VERIFY(atEnd());
    }

    void theButtonsOfTheSidebar() {
        Ui ui;
        someSteps(ui);
        QVERIFY(openSidebar(ui));
        ui.assistant.become("acting");
        QTRY_VERIFY(sidebarShows("pause"));
        QCOMPARE(sidebarText("pause"), QString("Pause"));
        QTest::qWait(50);
        // The press is what counts: with the keyboard in the panel the compositor ends it
        // before the button is let go. It is taking over as well, so by then it says
        // "Continue" already. That isn't what was pressed.
        const QPoint at = Ui::middle(inSidebar("pause"));
        QTest::mousePress(sidebar(), Qt::LeftButton, {}, at);
        QCOMPARE(ui.taken(), QStringList{"pause"});
        ui.assistant.become("paused");
        QCOMPARE(sidebarText("pause"), QString("Go on"));
        QCOMPARE(inSidebar("pause")->property("sign").toString(), QString("play"));
        QTest::mouseRelease(sidebar(), Qt::LeftButton, {}, at);
        QVERIFY(!ui.taken().contains("resume"));
        // The compositor may even tell it before the press gets here.
        ui.assistant.become("acting");
        ui.assistant.become("paused");
        QTest::mouseClick(sidebar(), Qt::LeftButton, {}, at);
        QCOMPARE(ui.taken(), QStringList{"pause"});
        QTest::qWait(350);
        Ui::click(inSidebar("pause"));
        QCOMPARE(ui.taken(), QStringList{"resume"});
        const QPoint there = Ui::middle(inSidebar("stop"));
        QTest::mousePress(sidebar(), Qt::LeftButton, {}, there);
        QCOMPARE(ui.taken(), QStringList{"stop"});
        // And it is over then: another one would also end what Omargo looks out for.
        ui.assistant.become("done");
        QTest::mouseRelease(sidebar(), Qt::LeftButton, {}, there);
        QCOMPARE(ui.taken(), QStringList());
        QVERIFY(!sidebarShows("review"));
        // The same button as the one on the strip.
        QCOMPARE(inSidebar("stop")->property("ink"), onStrip(ui, "stop")->property("ink"));

        // It answers nothing itself: the question is in the panel, with "No" first.
        QVERIFY(ui.open("confirming"));
        QTRY_VERIFY(ui.find("no")->hasActiveFocus());
        QTest::keyClick(ui.panel(), Qt::Key_Tab);
        QVERIFY(ui.find("yes")->hasActiveFocus());
        QTRY_VERIFY(sidebarShows("review"));
        QVERIFY(!inSidebar("pause")->isEnabled() && !inSidebar("instruction")->isEnabled());
        Ui::click(inSidebar("review"));
        QCOMPARE(ui.taken(), QStringList{"show"});
        QTRY_COMPARE(Ui::focus(ui.panel()), QString("no"));
        ui.assistant.hide();
    }

    void anInstructionFromTheSidebar() {
        Ui ui;
        QVERIFY(openSidebar(ui));
        ui.assistant.become("thinking");
        QTRY_VERIFY(sidebarShows("instruction"));
        QVERIFY(!inSidebar("send")->isEnabled());
        // Nothing has the keyboard, so what Omargo types can't press a button here.
        QVERIFY(goToSidebar());
        QCOMPARE(sidebar()->activeFocusItem(), sidebar()->contentItem());
        QTest::keyClick(sidebar(), Qt::Key_Return);
        QTest::keyClick(sidebar(), Qt::Key_Space);
        QTest::keyClick(sidebar(), Qt::Key_Escape);
        QCOMPARE(ui.taken(), QStringList());
        QVERIFY(sidebar()->isVisible());

        // The task waits for who writes, and a letter that was on its way to the app
        // isn't theirs.
        Ui::click(inSidebar("instruction"));
        QCOMPARE(ui.taken(), QStringList{"pause"});
        ui.assistant.become("paused");
        QVERIFY(goToSidebar());
        Ui::type(sidebar(), "stray");
        QCOMPARE(sidebarText("instruction"), QString());
        QTest::qWait(150);
        Ui::type(sidebar(), "and hurry");
        sidebar()->resize(320, 300);
        QTest::qWait(60);
        sidebar()->resize(900, 700);
        QTest::qWait(60);
        QCOMPARE(sidebarText("instruction"), QString("and hurry"));
        QVERIFY(inSidebar("instruction")->hasActiveFocus());

        // Told to go on in another way: the draft stays, without the keyboard.
        ui.assistant.become("acting");
        QVERIFY(goToSidebar());
        QVERIFY(!inSidebar("instruction")->hasActiveFocus());
        Ui::type(sidebar(), "typed by Omargo");
        QCOMPARE(sidebarText("instruction"), QString("and hurry"));
        ui.assistant.become("confirming");
        ui.assistant.become("paused");
        QVERIFY(goToSidebar());
        ui.taken();
        Ui::click(inSidebar("instruction"));
        QTest::keyClick(sidebar(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"ask and hurry"});
        QCOMPARE(sidebarText("instruction"), QString());
        QVERIFY(!inSidebar("instruction")->hasActiveFocus());
        QTest::keyClick(sidebar(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList());
    }

    void pastesInTheSidebarWithTheMouse() {
        Ui ui;
        ui.assistant.become("acting");
        QVERIFY(openSidebar(ui));
        QQuickItem *field = inSidebar("instruction");
        QTRY_VERIFY(field->isVisible());
        QGuiApplication::clipboard()->setText("and hurry");
        QTest::mouseClick(sidebar(), Qt::RightButton, {}, Ui::middle(field));
        // Going there makes the task wait, and what is typed in the first moment isn't for here.
        QTRY_VERIFY(sidebarShows("menuPaste") && inSidebar("menuPaste")->isEnabled());
        QTest::qWait(200);
        Ui::click(inSidebar("menuPaste"));
        QTRY_COMPARE(sidebarText("instruction"), QString("and hurry"));
        QTRY_VERIFY(field->hasActiveFocus());
    }

    void theSidebarByKeyboard() {
        Ui ui;
        someSteps(ui);
        QVERIFY(openSidebar(ui));
        ui.assistant.become("paused");
        sidebar()->resize(380, 300);
        QVERIFY(goToSidebar());
        QTRY_VERIFY(sidebarShows("pause"));
        QStringList reached;
        for (int i = 0; i < 6; ++i) {
            QTest::keyClick(sidebar(), Qt::Key_Tab);
            reached << Ui::focus(sidebar());
        }
        QCOMPARE(reached, QStringList({"close", "steps", "pause", "stop", "instruction", "close"}));
        QTest::keyClick(sidebar(), Qt::Key_Backtab);
        QCOMPARE(Ui::focus(sidebar()), QString("instruction"));
        QTest::keyClick(sidebar(), Qt::Key_Escape);
        QCOMPARE(Ui::focus(sidebar()), QString());
        QTest::qWait(350);
        inSidebar("pause")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(sidebar(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList{"resume"});
        ui.assistant.become("acting");
        for (const char *button : {"pause", "stop"}) {
            inSidebar(button)->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(sidebar(), Qt::Key_Return);
            QCOMPARE(ui.taken().value(0), QString(button));
        }
        ui.assistant.become("paused");
        // Only the press: there is no window left to let go of the keys in.
        QTest::keyPress(sidebar(), Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!sidebar());
        // That is all that closing it does.
        QCOMPARE(ui.taken(), QStringList());
        QCOMPARE(ui.assistant.state, QString("paused"));
    }

    void thereIsOneSidebar() {
        Ui ui;
        QVERIFY(!sidebar());
        QMetaObject::invokeMethod(ui.panel(), "sidebarWanted");
        QTRY_VERIFY(sidebar() && sidebar()->isVisible());
        const QPointer<QQuickWindow> first = sidebar();
        QVERIFY(openSidebar(ui));
        QCOMPARE(Ui::windows("sidebar").size(), 1);
        QCOMPARE(sidebar(), first.data());
        // Asked for once more, it keeps the size that the desktop gave it.
        sidebar()->showMaximized();
        QVERIFY(openSidebar(ui));
        QCOMPARE(sidebar()->visibility(), QWindow::Maximized);
        Ui::click(inSidebar("close"));
        QTRY_VERIFY(!first && Ui::windows("sidebar").isEmpty());
        QVERIFY(openSidebar(ui));
        // Turned off, it goes, and it doesn't come any more.
        ui.settings.setSidebar(false);
        QTRY_VERIFY(!sidebar());
        QMetaObject::invokeMethod(ui.panel(), "sidebarWanted");
        QVERIFY(!sidebar());
        ui.settings.setSidebar(true);
        QVERIFY(!sidebar());
        QCOMPARE(ui.taken(), QStringList());
    }

    void aLookAtTheSidebar() {
        Ui ui;
        QVERIFY(openSidebar(ui, true));
        QVERIFY(sidebarShows("example") && sidebarShows("now") && sidebarShows("step-1") && sidebarShows("next-0"));
        QCOMPARE(sidebarText("heading"), QString("Task"));
        for (const char *button : {"pause", "stop"})
            Ui::click(inSidebar(button));
        Ui::click(inSidebar("instruction"));
        QTest::qWait(150);
        Ui::type(sidebar(), "abc");
        QTest::keyClick(sidebar(), Qt::Key_Return);
        QCOMPARE(ui.taken(), QStringList());
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            sidebar()->grabWindow().save(path + "/sidebar-sample.png");
        // Never over a task that is really going on, whose "Stop" has to work.
        ui.set("step", "Click “Save”");
        ui.assistant.become("acting");
        QVERIFY(!sidebarShows("example"));
        QCOMPARE(sidebarText("now"), QString("Click “Save”"));
        QVERIFY(openSidebar(ui, true));
        QVERIFY(!sidebarShows("example"));
        Ui::click(inSidebar("stop"));
        QVERIFY(ui.taken().contains("stop"));
    }

    // As at rest, it draws nothing by itself: no line that runs, and no clock.
    void theSidebarCostsNothingAtRest() {
        Ui ui;
        someSteps(ui);
        QVERIFY(openSidebar(ui));
        ui.assistant.setAway(true);
        ui.assistant.become("acting");
        QTest::qWait(400);
        QSignalSpy drawn(sidebar(), &QQuickWindow::frameSwapped);
        QTest::qWait(500);
        QCOMPARE(drawn.size(), 0);
    }

    // ---- The page with the AIs ----

private:
    static QVariantMap score(const char *name, int pointed, int chosen, int late, double seconds, int onCard = 78, int points = 6, int choices = 6) {
        return {{"name", name}, {"pointed", pointed}, {"points", points}, {"chosen", chosen}, {"choices", choices}, {"missed", points + choices - pointed - chosen - late},
                {"timedOut", late}, {"seconds", seconds}, {"onCard", onCard}};
    }
    // Of the user's own.
    static QVariantMap tuning(bool usual) {
        return {{"automatic", false}, {"from", "own"}, {"direct", !usual}, {"canBeDirect", true}, {"context", usual ? 16384 : 8192}, {"contexts", QVariantList{8192, 16384, 32768}},
                {"compact", !usual}, {"normalized", !usual}, {"steady", false}, {"usual", usual}, {"points", usual}, {"against", "best"}};
    }
    // On a server that can be asked less.
    static QVariantMap lessTuning() {
        return {{"automatic", false}, {"from", "own"}, {"compact", true}, {"normalized", false}, {"usual", false}, {"points", false}, {"against", "usual"}};
    }
    // Up to Omargo, and where it has that from.
    static QVariantMap automatic(const char *from, const QVariantMap &found = {}) {
        QVariantMap all = tuning(false);
        all.insert({{"automatic", true}, {"from", from}, {"against", "usual"}, {"points", false}});
        if (!found.isEmpty())
            all["found"] = found;
        return all;
    }
    static QVariantMap found(int right, int late = 0, double seconds = 11, bool old = false) {
        return {{"on", QDate::currentDate().toString(Qt::ISODate)}, {"right", right}, {"of", 12}, {"late", late}, {"seconds", seconds}, {"old", old}};
    }
    static QVariantMap searching(const char *stage, int way = 1, int ways = 4, const QVariantMap &best = {}) {
        QVariantMap all{{"running", true}, {"message", ""}, {"stage", stage}, {"way", way}, {"ways", ways}};
        if (!best.isEmpty())
            all["best"] = best;
        return all;
    }
    // Every one there is in the real list, so that the page has as much to find room for.
    static void addTheRest(FakeProviders &providers) {
        const QVariantMap server = providers.find("llamacpp"), company = providers.find("anthropic"), program = providers.find("codex");
        const auto add = [&](QVariantMap one, const QString &id, const QString &name, int at) {
            one["id"] = id;
            one["name"] = name;
            one["preview"] = one["preview"].toBool() || id == "omarchy";
            providers.list.insert(at, one);
        };
        add(server, "lmstudio", "LM Studio", 2);
        add(server, "omarchy", "Omarchy", 3);
        const auto through = [&](const QString &maker, const QString &command, bool keeps) {
            QVariantMap one = program;
            one.insert({{"maker", maker}, {"command", command}, {"keeps", keeps}, {"preview", false},
                        {"privacy", QString("Your screen goes to %1 while Omargo works on a request.").arg(maker)}});
            return one;
        };
        add(through("Anthropic", "claude auth login", false), "claudecode", "Claude Code", 7);
        add(through("Google", "agy", true), "antigravity", "Antigravity", 8);
        add(through("xAI", "grok login", true), "grok", "Grok", 9);
        add(company, "openai", "OpenAI", 10);
        add(company, "gemini", "Gemini", 12);
        add(company, "mistral", "Mistral", 13);
        emit providers.changed();
    }

    // What the page can look like.
    struct CardScene {
        QString name, ai;
        std::function<void(Ui &)> set;
        bool unfolded = false;
        QString shows; // What has to be there, by its name.
    };
    static QList<CardScene> cardScenes() {
        const auto change = [](const QString &ai, const QVariantMap &values) { return [ai, values](Ui &ui) { ui.providers.change(ai, values); }; };
        return {
            {"local", "ollama", {}, false, "test"},
            {"tuning", "ollama", [](Ui &ui) {
                 ui.providers.change("ollama", {{"tuning", tuning(false)}});
                 ui.providers.compareSays("ollama", {score("now", 5, 3, 0, 8.4), score("usual", 0, 2, 3, 41)}, true, "");
             }, true, "scores"},
            {"comparing", "ollama", [](Ui &ui) {
                 ui.providers.change("ollama", {{"tuning", tuning(true)}});
                 ui.providers.compareSays("ollama", {score("now", 5, 3, 0, 8.4), score("best", 0, 0, 0, 0, -1, 0, 0)}, false, "");
             }, true, "compare"},
            {"automatic", "ollama", [](Ui &ui) {
                 QVariantMap all = automatic("found", found(11));
                 all["tried"] = QVariantMap{{"hits", 6}, {"of", 6}, {"ok", true}};
                 ui.providers.change("ollama", {{"tuning", all}});
             }, false, "findBest"},
            {"searching", "ollama", [](Ui &ui) {
                 ui.providers.change("ollama", {{"tuning", automatic("shipped")}, {"search", searching("trying", 2, 4, {{"right", 8}, {"of", 12}, {"seconds", 10.4}})},
                                                {"leftOut", QStringList{"deepseek-r1:8b isn't in the list: it can't see pictures.", "And 1 more."}}});
             }, false, "searchLine"},
            {"missing", "llamacpp", change("llamacpp", {{"command", "llama-server -hf unsloth/Qwen3.5-4B-GGUF:UD-Q4_K_XL"}}), false, "copyCommand"},
            {"elsewhere", "custom", change("custom", {{"address", "http://192.168.1.2:8000/v1"}, {"state", "ready"}, {"proof", "unsure"}, {"status", "This server doesn't say which models it has."},
                                                      {"byName", true}, {"model", "some-vl"}, {"leavesPc", true},
                                                      {"privacy", "Pictures of your screen leave this PC, and go to 192.168.1.2 on your own network."}}), true, "modelName"},
            {"subscription", "chatgpt", {}, true, "signOut"},
            {"tested", "chatgpt", [](Ui &ui) { emit ui.providers.tested("chatgpt", false, "The model answered in 4 seconds, but it missed the button. It would miss on your screen as well: pick another one."); }, false, "outcome"},
            {"consent", "chatgpt", [](Ui &ui) { QMetaObject::invokeMethod(ui.inCard("chatgpt", "use"), "clicked"); }, false, "agree"},
            // It gets something before the first request.
            {"codex", "codex", [](Ui &ui) {
                 ui.providers.change("codex", {{"state", "ready"}, {"proof", "found"}, {"command", ""}, {"hears", true}, {"model", "quick"}});
                 QMetaObject::invokeMethod(ui.inCard("codex", "use"), "clicked");
             }, false, "early"},
            // The longest one, for this program keeps something as well.
            {"antigravity", "antigravity", [](Ui &ui) {
                 ui.providers.change("antigravity", {{"state", "ready"}, {"proof", "found"}, {"command", ""}, {"model", "quick"}});
                 QMetaObject::invokeMethod(ui.inCard("antigravity", "use"), "clicked");
             }, false, "terms"},
            {"grok", "grok", {}, false, "command"},
            {"signin", "codex", {}, false, "command"},
            {"key", "anthropic", {}, false, "key"},
            {"many", "openrouter", change("openrouter", {{"hasKey", true}, {"proof", "saved"}}), true, "removeKey"},
            {"limited", "mistral", change("mistral", {{"state", "ready"}, {"status", "Mistral gets too many requests with this key. Wait a moment."}, {"proof", "limited"}, {"hasKey", true}}), true, "proof"},
            {"proven", "gemini", change("gemini", {{"state", "ready"}, {"status", "Ready."}, {"proof", "tested"}, {"testedOn", "2025-12-28"}, {"hasKey", true}}), false, "proof"},
            // A server that can be asked less.
            {"less", "lmstudio", change("lmstudio", {{"state", "ready"}, {"status", "Ready."}, {"proof", "failed"}, {"failedOn", "2025-12-28"}, {"tuning", lessTuning()}}), true, "tuning"},
        };
    }

    // Everything it can look like at this size.
    static void theAiPageFitsAt(const QSize &size, const QString &suffix, bool byTab) {
        Ui ui;
        addTheRest(ui.providers);
        const QVariantList list = ui.providers.list;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        window->resize(size);
        for (const CardScene &scene : cardScenes()) {
            ui.providers.list = list;
            emit ui.providers.changed();
            // Back at the top, and nothing left of the one before.
            for (const QString &ai : {QString("openai"), scene.ai})
                QMetaObject::invokeMethod(ui.inSettings("header-" + ai), "clicked");
            if (scene.set)
                scene.set(ui);
            ui.look(scene.ai, scene.unfolded);
            QTest::qWait(100);
            const QString name = QString("ai-%1x%2-%3%4").arg(size.width()).arg(size.height()).arg(scene.name, suffix);
            picture(window, name);
            QVERIFY2(ui.inCard(scene.ai, scene.shows) && ui.inCard(scene.ai, scene.shows)->isVisible(), qPrintable(name + " doesn't show " + scene.shows));
            QCOMPARE(name + ": " + faults(window).join('\n'), name + ": ");
            // Where the screen goes is always said, before the yes as what it is about.
            const QString goes = ui.providers.find(scene.ai).value("privacy").toString();
            int said = 0;
            walk(ui.inSettings("card-" + scene.ai), [&](QQuickItem *one) { said += one->inherits("QQuickText") && one->property("text").toString() == goes; });
            QCOMPARE(said, 1);
            auto *page = ui.inSettings("page")->property("item").value<QQuickItem *>();
            if (scene.name == "tuning") {
                page->setProperty("contentY", std::max(0., page->property("contentHeight").toReal() - page->height()));
                picture(window, name + "-end");
            }

            // Tab goes past everything there is to use, and each of them is in sight then.
            if (!byTab)
                continue;
            QSet<QQuickItem *> wanted, reached;
            walk(page, [&](QQuickItem *one) {
                if (one->activeFocusOnTab() && one->isEnabled())
                    wanted << one;
            });
            ui.inSettings("section-ai")->forceActiveFocus(Qt::TabFocusReason);
            const auto *first = window->activeFocusItem();
            do {
                QQuickItem *here = window->activeFocusItem();
                for (QQuickItem *up = here; up; up = up->parentItem())
                    reached << up;
                QTRY_VERIFY2(isInSight(here, ui.inSettings("page")), qPrintable(name + ": " + here->objectName() + " is out of sight"));
                QTest::keyClick(window, Qt::Key_Tab);
            } while (window->activeFocusItem() != first && reached.size() < 100);
            QStringList missed;
            for (const QQuickItem *one : wanted - reached)
                missed << one->objectName() + " " + one->property("text").toString();
            QCOMPARE(name + ": " + missed.join('\n'), name + ": ");
        }
    }

private slots:
    void theAiPageFits_data() {
        QTest::addColumn<QSize>("size");
        for (const QSize &size : {QSize(2560, 1440), QSize(1270, 1440), QSize(1024, 575), QSize(700, 900), QSize(500, 950), QSize(420, 360)})
            QTest::newRow(qPrintable(QString("%1x%2").arg(size.width()).arg(size.height()))) << size;
    }
    void theAiPageFits() {
        QFETCH(QSize, size);
        theAiPageFitsAt(size, {}, true);
    }

    // In a language with long words, and from right to left.
    void theAiPageFitsLongWords_data() { theAiPageFits_data(); }
    void theAiPageFitsLongWords() {
        QFETCH(QSize, size);
        Longer longer;
        QCoreApplication::installTranslator(&longer);
        QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        const auto usual = qScopeGuard([&] {
            QGuiApplication::setLayoutDirection(Qt::LeftToRight);
            QCoreApplication::removeTranslator(&longer);
        });
        theAiPageFitsAt(size, "-long", false);
    }

    // Whoever has no AI yet reads which one to take, and anybody else when they ask for it.
    void theAiPageAdvises() {
        for (const char *ai : {"", "openrouter"}) {
            Ui ui(ai);
            QVERIFY(ui.openSettings());
            QCOMPARE(ui.inSettings("advice")->isVisible(), !*ai);
            if (!*ai)
                QVERIFY(ui.inSettings("choice-subscription")->property("checked").toBool());
            picture(ui.settingsWindow(), QString("advice-%1").arg(*ai ? "folded" : "open"));
            QMetaObject::invokeMethod(ui.inSettings("advised"), "click");
            QCOMPARE(ui.inSettings("advice")->isVisible(), !!*ai);
        }
        for (const QSize &size : {QSize(2560, 1440), QSize(1024, 575), QSize(700, 900), QSize(420, 360)}) {
            Ui ui("");
            QVERIFY(ui.openSettings());
            ui.settingsWindow()->resize(size);
            QTest::qWait(300);
            picture(ui.settingsWindow(), QString("advice-%1x%2").arg(size.width()).arg(size.height()));
            QCOMPARE(faults(ui.settingsWindow()).join('\n'), QString());
        }
    }

    // Looking around chooses nothing, and asks nobody anything.
    void lookingAtAnAiChoosesNothing() {
        Ui ui("openrouter");
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        const auto shown = [&](const QString &ai) { return ui.inSettings("card-" + ai)->isVisible() && ui.inSettings("header-" + ai)->isVisible(); };
        // It opens at the one in use.
        QVERIFY(shown("openrouter") && ui.inSettings("choice-key")->property("checked").toBool());
        QCOMPARE(ui.inSettings("current")->property("text").toString(), QString("OpenRouter needs your OK"));
        QCOMPARE(ui.providers.calls, QStringList{"refresh"});
        ui.providers.calls.clear();
        Ui::reach(ui.inSettings("choice-local"));
        QVERIFY(shown("ollama") && !shown("openrouter"));
        Ui::reach(ui.inSettings("header-custom"));
        QVERIFY(shown("custom") && !ui.inSettings("card-ollama")->isVisible());
        // By the keys as well, and back to what was looked at last.
        ui.inSettings("choice-local")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(shown("chatgpt") && ui.inSettings("choice-subscription")->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(shown("custom"));
        // News of the list makes nothing again, so the keyboard stays.
        ui.providers.change("ollama", {{"state", "missing"}});
        QVERIFY(ui.inSettings("choice-local")->hasActiveFocus());
        QCOMPARE(ui.standing("ollama"), QString("Not connected"));
        QCOMPARE(ui.providers.calls, QStringList());
        QCOMPARE(ui.settings.provider(), QString("openrouter"));

        // Without any it says so, and shows the ones for a plan that is there already.
        ui.settings.setProvider("");
        QCOMPARE(ui.inSettings("current")->property("text").toString(), QString("No AI chosen yet"));
        window->setProperty("section", 1);
        QTRY_VERIFY(ui.inSettings("speaks"));
        window->setProperty("section", 0);
        QTRY_VERIFY(ui.inSettings("card-chatgpt"));
        QVERIFY(ui.inSettings("choice-subscription")->property("checked").toBool());
    }

    // A few models are all in sight, and only a choice is a choice.
    void aModelIsChosenInItsRow() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        const auto row = [&](const char *id) { return ui.inCard("ollama", QString("model-") + id); };
        const auto about = [&](const char *id) { return row(id)->property("about").toString(); };
        const auto chosen = [&](const char *id) { return row(id)->property("checked").toBool(); };
        QVERIFY(row("seer:8b")->isVisible() && !ui.inCard("ollama", "model")->isVisible());
        QVERIFY(chosen("seer:8b") && !chosen("seer:30b"));
        QCOMPARE(about("seer:8b"), QString("In use · Installed · A good fit for this PC"));
        QCOMPARE(about("seer:30b"), QString("Needs 20 GB of video memory; this PC has 12 GB"));
        QCOMPARE(QAccessible::queryAccessibleInterface(row("seer:8b"))->text(QAccessible::Name), "Seer 8B, " + about("seer:8b"));
        ui.providers.calls.clear();
        Ui::reach(row("seer:8b"));
        row("seer:8b")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Down);
        QVERIFY(row("seer:30b")->hasActiveFocus());
        QCOMPARE(ui.providers.calls, QStringList());
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(ui.providers.calls, QStringList{"setModel ollama seer:30b"});
        QVERIFY(chosen("seer:30b") && !chosen("seer:8b"));
        QCOMPARE(about("seer:8b"), QString("Installed · A good fit for this PC"));
        // What is said to Omargo, or found out later, shows here too.
        ui.providers.change("ollama", {{"model", "seer:8b"}, {"state", "missing"}});
        QVERIFY(chosen("seer:8b") && !chosen("seer:30b"));
        QCOMPARE(about("seer:8b"), QString("Chosen · Installed · A good fit for this PC"));
        QVERIFY(row("seer:30b")->hasActiveFocus());

        // More than fit in sight are in a list to search in.
        const QVariantList few = ui.providers.find("chatgpt").value("models").toList(), many = ui.providers.find("openrouter").value("models").toList();
        ui.look("chatgpt");
        QVERIFY(ui.inCard("chatgpt", "model-large")->isVisible());
        ui.providers.change("chatgpt", {{"models", many.mid(0, 6)}, {"model", "house/model-2"}});
        QVERIFY(ui.inCard("chatgpt", "model-house/model-6")->isVisible() && !ui.inCard("chatgpt", "model")->isVisible());
        ui.providers.change("chatgpt", {{"models", many.mid(0, 7)}});
        QVERIFY(!ui.inCard("chatgpt", "model-house/model-6")->isVisible() && ui.inCard("chatgpt", "model")->isVisible());
        QCOMPARE(ui.inCard("chatgpt", "model")->property("text").toString(), QString("Model 2"));
        ui.providers.change("chatgpt", {{"models", few}, {"model", "small"}});
        QVERIFY(ui.inCard("chatgpt", "model-small")->property("checked").toBool());
    }

    // Testing, right, wrong and once more: all of it in the same place.
    void howATestWentHasItsPlace() {
        Ui ui;
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        const auto text = [&](const char *name) { return part(name)->property("text").toString(); };
        QTest::qWait(250);
        ui.providers.calls.clear();
        const double below = part("fold")->mapToScene(QPointF()).y();
        const auto stays = [&] {
            QTest::qWait(250);
            return qFuzzyCompare(part("fold")->mapToScene(QPointF()).y(), below);
        };
        QCOMPARE(text("test"), QString("Test model"));
        QVERIFY(part("untested")->isVisible() && !part("outcome")->isVisible());
        Ui::click(part("test"));
        QCOMPARE(ui.providers.calls, QStringList{"test ollama"});
        QVERIFY(!part("test")->isEnabled() && part("untested")->property("words").toString().contains("made-up picture"));
        QVERIFY(stays());
        emit ui.providers.tested("ollama", false, "It missed the button.");
        QVERIFY(part("outcome")->isVisible() && !part("untested")->isVisible());
        QCOMPARE(part("outcome")->property("sign").toString(), QString("warning"));
        QCOMPARE(text("test"), QString("Test again"));
        // It was, just now.
        const auto known = [&] { return part("proof")->property("words").toString(); };
        QCOMPARE(known(), QString("Model found"));
        QVERIFY(stays());
        Ui::click(part("test"));
        ui.providers.testSays("ollama", true, "It works.");
        QCOMPARE(part("outcome")->property("sign").toString(), QString("check"));
        QCOMPARE(known(), "Tested on " + QLocale().toString(QDate::currentDate(), "d MMMM"));
        QVERIFY(stays());
        // It was about that model, also when another is chosen by voice.
        ui.providers.change("ollama", {{"model", "seer:30b"}, {"proof", "found"}, {"testedOn", ""}});
        QVERIFY(!part("outcome")->isVisible() && !known().contains("Tested on"));
        QCOMPARE(text("test"), QString("Test model"));
    }

    // Who hasn't chosen a model still sees which one is tested, and can choose before that.
    void aPlanShowsItsModelsBeforeItIsUsed() {
        Ui ui;
        ui.providers.change("chatgpt", {{"models", QVariantList()}});
        QVERIFY(ui.openSettings());
        const auto words = [&](const char *id) { return ui.inCard(id, "untested")->property("words").toString(); };
        ui.providers.calls.clear();
        ui.look("chatgpt");
        QCOMPARE(ui.providers.calls.count("refreshOne chatgpt"), 1);
        QVERIFY2(words("chatgpt").contains("Tests Large with a request like yours"), qPrintable(words("chatgpt")));
        // Nothing came, and it doesn't go on asking.
        ui.providers.change("chatgpt", {{"models", QVariantList()}});
        QTest::qWait(30);
        QCOMPARE(ui.providers.calls.count("refreshOne chatgpt"), 1);
        Ui::click(ui.inCard("chatgpt", "test"));
        QVERIFY2(words("chatgpt").contains("Giving Large a request"), qPrintable(words("chatgpt")));
        ui.providers.testSays("chatgpt", true, "Large works.");
        // For a key that would open the keyring.
        ui.providers.change("openrouter", {{"models", QVariantList()}});
        ui.look("openrouter");
        QCOMPARE(ui.providers.calls.count("refreshOne openrouter"), 0);
        QVERIFY2(words("openrouter").contains("You pay for them"), qPrintable(words("openrouter")));
    }

    // Ticking what takes part, and then one line for each with what came of it.
    void theAisAreCompared() {
        Ui ui;
        auto &report = ui.fakes.speedReport;
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inSettings(name); };
        const auto text = [&](const char *name) { return part(name)->property("text").toString(); };
        QVERIFY(part("chooseModels") && !part("takePart")->isVisible() && !part("speeds")->isVisible());
        QTest::qWait(250);
        Ui::reach(part("chooseModels"));
        QVERIFY(part("takePart")->isVisible());
        QCOMPARE(report.calls, QStringList{"look"});
        QVERIFY(part("tick-chatgpt-large")->property("checked").toBool() && !part("tick-chatgpt-small")->property("checked").toBool());
        QCOMPARE(text("howLong"), QString("One model. That takes about 1 min."));
        QTest::qWait(250);
        Ui::reach(part("tick-chatgpt-small"));
        QCOMPARE(report.calls.last(), QString("pick chatgpt small on"));
        QVERIFY(part("tick-chatgpt-small")->property("checked").toBool());
        QCOMPARE(text("howLong"), QString("2 models. That takes about 2 min."));
        for (const char *model : {"large", "small"})
            report.pick(QString("chatgpt\n") + model, false);
        QVERIFY(!part("startComparing")->isEnabled() && text("howLong").contains("at least one"));
        report.pick("chatgpt\nlarge", true);
        Ui::reach(part("startComparing"));
        QCOMPARE(report.calls.last(), QString("start"));

        report.running = true;
        report.now = {{"name", "Large"}, {"through", "ChatGPT"}, {"request", 0}, {"requests", 8}, {"model", 1}, {"models", 2}};
        emit report.changed();
        QVERIFY(!part("takePart")->isVisible());
        QCOMPARE(text("comparing"), QString("Model 1 of 2: getting ChatGPT ready"));
        report.now["request"] = 3;
        emit report.changed();
        QCOMPARE(text("comparing"), QString("Model 1 of 2: Large through ChatGPT, request 3 of 8"));
        Ui::reach(part("stopComparing"));
        QCOMPARE(report.calls.last(), QString("stop"));

        report.running = false;
        report.now = {};
        report.advice = "Small through ChatGPT is the quickest of those that did everything right.";
        report.results = {FakeSpeedReport::result("chatgpt", "small", "Small", "ChatGPT", 1.2), FakeSpeedReport::result("grok", "swift", "Swift", "Grok", 2, 6, 2, {}, 5.8), FakeSpeedReport::result("ollama", "seer:8b", "Seer 8B", "Ollama", 6.4, 5, 0),
                          FakeSpeedReport::result("codex", "large", "Large", "Codex", 0, 0, 0, "Your plan is used up.")};
        emit report.changed();
        QVERIFY(part("speeds")->isVisible());
        QCOMPARE(text("speedAdvice"), report.advice);
        const auto in = [&](int row, const char *name) { return part(qPrintable(QString("speed-%1").arg(row)))->findChild<QQuickItem *>(name); };
        QCOMPARE(in(0, "speedName")->property("text").toString(), QString("Small · ChatGPT"));
        QCOMPARE(in(0, "speedFirst")->property("text").toString(), QLocale().toString(1.2, 'f', 1) + " s");
        QVERIFY2(in(0, "speedFacts")->property("text").toString().contains("6 of 6 right · found 2 of 2 places"), qPrintable(in(0, "speedFacts")->property("text").toString()));
        QVERIFY(!in(0, "speedFacts")->property("text").toString().contains("picture, after"));
        QVERIFY(in(1, "speedFacts")->property("text").toString().contains("found 2 of 2 places in the picture, after " + QLocale().toString(5.8, 'f', 1) + " s"));
        QVERIFY(!in(3, "speedFirst")->isVisible() && !in(3, "speedFacts")->isVisible() && in(3, "speedProblem")->isVisible());
        QCOMPARE(in(3, "speedProblem")->property("words").toString(), QString("Your plan is used up."));
        // The one in use says so, and another can be taken from here.
        QVERIFY(!in(2, "useThis")->isVisible() && in(0, "useThis")->isVisible());
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty()) {
            part("copySpeeds")->forceActiveFocus(Qt::TabFocusReason);
            QTest::qWait(700);
            ui.settingsWindow()->grabWindow().save(path + "/compared.png");
            part("chooseModels")->forceActiveFocus();
            QTest::qWait(500);
            ui.settingsWindow()->grabWindow().save(path + "/comparing.png");
            for (const int width : {720, 480}) {
                ui.settingsWindow()->resize(width, 900);
                QTest::qWait(300);
                part("copySpeeds")->forceActiveFocus(Qt::BacktabFocusReason);
                QTest::qWait(700);
                ui.settingsWindow()->grabWindow().save(path + QString("/compared-%1.png").arg(width));
            }
            ui.settingsWindow()->resize(1024, 720);
            QTest::qWait(300);
        }
        ui.providers.calls.clear();
        Ui::reach(in(0, "useThis"));
        QVERIFY(ui.providers.calls.contains("setModel chatgpt small"));
        // First where the screen goes, as always, and only then it is in use.
        QVERIFY(ui.inCard("chatgpt", "consent")->isVisible() && !ui.providers.calls.contains("choose chatgpt"));
        QTest::qWait(250);
        Ui::reach(part("copySpeeds"));
        Ui::reach(part("clearSpeeds"));
        QCOMPARE(report.calls.mid(report.calls.size() - 2), (QStringList{"copy", "clear"}));
    }

    // The program compares, and the page only shows it.
    void aComparisonOutlivesThePage() {
        Ui ui;
        ui.providers.change("ollama", {{"tuning", tuning(true)}});
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        const auto text = [&](const char *name) { return part(name)->property("text").toString(); };
        const auto away = [&] {
            ui.settingsWindow()->setProperty("section", 1);
            QTRY_VERIFY(ui.inSettings("speaks"));
        };
        const auto back = [&] {
            ui.settingsWindow()->setProperty("section", 0);
            QTRY_VERIFY(ui.inSettings("card-ollama"));
            QTest::qWait(150);
        };
        ui.look("ollama");
        Ui::reach(part("compare"));
        QVERIFY(!part("test")->isEnabled());
        away();
        ui.providers.compareSays("ollama", {score("now", 2, 0, 0, 8, -1, 3, 0), score("best", 0, 0, 0, 0, -1, 0, 0)}, false, "");
        back();
        QVERIFY(part("compare")->isVisible());
        QCOMPARE(text("compare"), QString("Cancel"));
        QVERIFY(part("scores")->isVisible() && !part("verdict")->isVisible());
        // Also after the whole window was gone.
        ui.settingsWindow()->close();
        QTRY_VERIFY(!ui.settingsWindow());
        QVERIFY(ui.openSettings());
        QTRY_COMPARE(text("compare"), QString("Cancel"));
        ui.providers.compareSays("ollama", {score("now", 2, 3, 1, 12), score("best", 5, 3, 0, 8)}, true, "");
        QCOMPARE(text("compare"), QString("Compare"));
        QCOMPARE(text("verdict"), QString("“What Omargo would choose” got more of these tasks right. Turn on “Choose the settings for me” to use it."));

        // Beside each other where there is room, otherwise under each other, and still the same ones.
        QList<QQuickItem *> setups;
        walk(part("scores"), [&](QQuickItem *one) {
            if (one->property("score").isValid())
                setups << one;
        });
        QCOMPARE(setups.size(), 2);
        const QPointer<QQuickItem> first = setups[0];
        for (const int width : {2000, 1024, 500, 420, 1270}) {
            ui.settingsWindow()->resize(width, 900);
            QTest::qWait(250);
            QVERIFY(first && first->isVisible() && setups[1]->isVisible());
            QCOMPARE(setups[0]->y() == setups[1]->y(), width > 600);
            QCOMPARE(setups[0]->x() == setups[1]->x(), width < 600);
        }
        ui.providers.compareSays("ollama", {score("now", 2, 3, 1, 12), score("usual", 5, 3, 0, 8)}, true, "");
        QCOMPARE(text("verdict"), QString("“Standard settings” got more of these tasks right. The button “Standard settings” above sets it that way."));
        // Right as often, the quicker one; and no word about which when it stopped halfway.
        ui.providers.compareSays("ollama", {score("now", 5, 3, 0, 8), score("best", 5, 3, 0, 20)}, true, "");
        QCOMPARE(text("verdict"), QString("Both got as many right, and “Your settings” was quicker. You can leave it as it is."));
        ui.providers.compareSays("ollama", {score("now", 5, 3, 0, 8), score("best", 5, 3, 0, 8.2)}, true, "");
        QVERIFY(text("verdict").startsWith("Both did equally well"));
        ui.providers.compareSays("ollama", {score("now", 5, 3, 0, 8), score("best", 1, 0, 0, 8, -1, 1, 0)}, true, "It stopped.");
        QVERIFY(!part("verdict")->isVisible() && part("comparison")->isVisible());
        QCOMPARE(text("comparison"), QString("It stopped."));
    }

    // What is in use, where that comes from, and what can be done about it.
    void omargoChoosesTheSettings_data() {
        QTest::addColumn<QVariantMap>("tuning");
        QTest::addColumn<QVariantMap>("search");
        QTest::addColumn<QString>("says");
        QTest::addColumn<QString>("button"); // Or nothing, without one.
        QTest::addColumn<QString>("line");
        const QVariantMap idle{{"running", false}, {"message", ""}}, best{{"right", 8}, {"of", 12}, {"seconds", 10.4}};
        const QString day = QLocale().toString(QDate::currentDate(), "d MMMM"), find = "Find the best settings", again = "Find them again";
        const QString takes = "This takes a few minutes, and on a slow PC half an hour or more. It only uses made-up tasks, nothing from your screen.";
        QTest::newRow("standard") << automatic("standard") << idle << "This model wasn't tried out yet, so it works with the standard settings. Omargo can find out what works best." << find << takes;
        QTest::newRow("shipped") << automatic("shipped") << idle
            << "These worked best for this model on a PC with a 6 GB graphics card. Omargo can find out what works best on yours." << find << takes;
        QTest::newRow("found") << automatic("found", found(12)) << idle << "Found on " + day + ": 12 of 12 made-up tasks right, about 11 seconds each." << again << takes;
        QTest::newRow("found, quick") << automatic("found", found(7, 0, 0.8)) << idle << "Found on " + day + ": 7 of 12 made-up tasks right, about a second each." << again << takes;
        QTest::newRow("found, poor") << automatic("found", found(6, 2)) << idle
            << "The best that Omargo found on " + day + ", but only 6 of 12 made-up tasks were right. Another model may do better." << again << takes;
        QTest::newRow("too slow") << automatic("found", found(0, 6)) << idle
            << "On " + day + " this model was too slow to answer most of the made-up tasks within a minute, so it works with the usual settings for it. A smaller model may do better." << again << takes;
        QTest::newRow("nothing right") << automatic("found", found(0, 5)) << idle
            << "On " + day + " this model got none of the made-up tasks right, so it works with the usual settings for it. Another model may do better." << again << takes;
        QTest::newRow("updated") << automatic("found", found(12, 0, 11, true)) << idle
            << "This model was updated after its settings were found on " + day + ". It keeps them, but find them again to be sure." << find << takes;
        QTest::newRow("loading") << automatic("standard") << searching("loading") << "This model wasn't tried out yet" << "Stop" << "Checking how much of the model fits on the graphics card…";
        QTest::newRow("the first way") << automatic("standard") << searching("trying") << "This model wasn't tried out yet" << "Stop" << "Trying way 1 of at most 4. You can close this window.";
        QTest::newRow("a later way") << automatic("standard") << searching("trying", 2, 2, best) << "This model wasn't tried out yet" << "Stop"
                                     << "Trying way 2 of at most 2. Best so far: 8 of 12 right, about 10 seconds each. You can close this window.";
        QTest::newRow("checking") << automatic("standard") << searching("checking", 2, 4, best) << "This model wasn't tried out yet" << "Stop" << "Checking the best one once more, with new pictures.";
        QTest::newRow("waiting") << automatic("standard") << searching("waiting", 2, 4, best) << "This model wasn't tried out yet" << "Stop" << "Waiting until Omargo is done with your request.";
        QTest::newRow("their own") << tuning(true) << idle << "You choose the settings. Turn this on to leave that to Omargo." << QString() << QString();
        QVariantMap own = tuning(false);
        QTest::newRow("their own, searching") << own << searching("trying")
            << "You choose the settings. Omargo is still looking for the best ones, and uses those once you turn this on." << "Stop" << "Trying way 1 of at most 4. You can close this window.";
        own["found"] = found(12);
        QTest::newRow("their own, and found") << own << idle << "You choose the settings. Turn this on to use what Omargo found on " + day + "." << QString() << QString();
    }
    void omargoChoosesTheSettings() {
        QFETCH(QVariantMap, tuning);
        QFETCH(QVariantMap, search);
        QFETCH(QString, says);
        QFETCH(QString, button);
        QFETCH(QString, line);
        const bool on = tuning["automatic"].toBool(), searches = search["running"].toBool();
        Ui ui;
        ui.providers.change("ollama", {{"tuning", tuning}, {"search", search}});
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        QTRY_VERIFY(part("tuning")->isVisible());
        QCOMPARE(part("automatic")->property("checked").toBool(), on);
        QString standing;
        walk(part("tuning"), [&](QQuickItem *one) {
            if (one->property("title").toString() == "Choose the settings for me")
                standing = one->property("about").toString();
        });
        QVERIFY2(standing.startsWith(says), qPrintable(standing));
        QCOMPARE(part("findBest")->isVisible(), !button.isEmpty());
        QCOMPARE(part("searchLine")->isVisible(), !button.isEmpty());
        if (!button.isEmpty()) {
            QCOMPARE(part("findBest")->property("text").toString(), button);
            QCOMPARE(part("searchLine")->property("text").toString(), line);
        }
        // Only who chooses gets to see what there is to choose.
        for (const char *own : {"ownSettings", "direct", "context", "compact", "normalized", "steady", "compare"})
            QVERIFY2(part(own)->isVisible() == !on, own);
        // The model does one thing at a time.
        QCOMPARE(part("test")->isEnabled(), !searches);
        if (!on)
            QCOMPARE(part("compare")->isEnabled(), !searches);
        for (const int width : {420, 1024, 1500, 2400}) {
            ui.settingsWindow()->resize(width, 900);
            QTest::qWait(150);
            QCOMPARE(QString::number(width) + ": " + faults(ui.settingsWindow()).join('\n'), QString::number(width) + ": ");
        }
    }

    // Turned on and off, begun and stopped, from the page and also when it was away.
    void aSearchOutlivesThePage() {
        Ui ui;
        ui.providers.change("ollama", {{"tuning", automatic("shipped")}});
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        const auto text = [&](const char *name) { return part(name)->property("text").toString(); };
        QTRY_VERIFY(part("tuning")->isVisible());
        // It says what finds that out, and that is there.
        QVERIFY(text("pressing").contains("“Find the best settings”") && !part("searchNote")->isVisible());
        ui.providers.calls.clear();
        Ui::reach(part("findBest"));
        QCOMPARE(ui.providers.calls, QStringList{"findBest ollama"});
        QCOMPARE(text("findBest"), QString("Stop"));
        Ui::reach(part("automatic"));
        QCOMPARE(ui.providers.calls.last(), QString("setAutomatic ollama false"));
        QVERIFY(part("ownSettings")->isVisible() && part("findBest")->isVisible());
        QVERIFY(text("pressing").contains("“Compare”"));
        ui.settingsWindow()->close();
        QTRY_VERIFY(!ui.settingsWindow());
        ui.providers.change("ollama", {{"search", searching("checking", 2, 4)}});
        QVERIFY(ui.openSettings());
        QTRY_VERIFY(part("tuning")->isVisible());
        QVERIFY(text("searchLine").startsWith("Checking"));
        Ui::reach(part("automatic"));
        Ui::reach(part("findBest"));
        QCOMPARE(ui.providers.calls.last(), QString("stopFinding ollama"));
        QCOMPARE(text("findBest"), QString("Find the best settings"));
        QVERIFY(part("searchNote")->isVisible());
        QCOMPARE(text("searchNote"), QString("You stopped this. Nothing was changed."));
        // What is known of pressing at a place, in either case.
        QVariantMap all = automatic("found", found(12));
        all["tried"] = QVariantMap{{"hits", 3}, {"of", 6}, {"ok", false}};
        ui.providers.change("ollama", {{"tuning", all}});
        QCOMPARE(text("pressing"), QString("It hit only 3 of 6 buttons in a picture, so it only presses controls that the app names."));
        all["tried"] = QVariantMap{{"hits", 6}, {"of", 6}, {"ok", true}};
        ui.providers.change("ollama", {{"tuning", all}});
        QCOMPARE(text("pressing"), QString("It hit 6 of 6 buttons in a picture, so it may also press at a place in one."));
        // With settings of their own it may press all the same.
        all["tried"] = QVariantMap{{"hits", 1}, {"of", 6}, {"ok", false}};
        all["points"] = true;
        ui.providers.change("ollama", {{"tuning", all}});
        QCOMPARE(text("pressing"), QString("It hit only 1 of 6 buttons in a picture. With the settings you chose it may still press at a place in one, and miss."));
        all.remove("tried");
        ui.providers.change("ollama", {{"tuning", all}});
        QVERIFY(!part("pressing")->isVisible());
    }

    // While the model is being tested there is nothing to begin, and what goes away
    // takes no keys with it.
    void nothingBeginsDuringATest() {
        Ui ui;
        ui.providers.change("ollama", {{"tuning", automatic("shipped")}});
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        QTRY_VERIFY(part("tuning")->isVisible());
        QVERIFY(part("findBest")->isEnabled());
        Ui::reach(part("test"));
        QVERIFY(!part("findBest")->isEnabled());
        emit ui.providers.tested("ollama", true, "");
        QVERIFY(part("findBest")->isEnabled());
        ui.providers.change("ollama", {{"tuning", tuning(true)}, {"search", searching("trying")}});
        QTRY_VERIFY(part("findBest")->isVisible());
        part("findBest")->forceActiveFocus(Qt::TabFocusReason);
        ui.providers.calls.clear();
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QCOMPARE(ui.providers.calls, QStringList{"stopFinding ollama"});
        QVERIFY(!part("findBest")->isVisible() && !part("findBest")->hasActiveFocus());
        QVERIFY(part("automatic")->hasActiveFocus());
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Return);
        QVERIFY(!ui.providers.calls.contains("findBest ollama"));
    }

    // Beside what there is to compare with, it says so; and without anything it can't.
    void thereHasToBeSomethingToCompareWith() {
        Ui ui;
        ui.providers.change("ollama", {{"tuning", tuning(true)}});
        QVERIFY(ui.openSettings());
        const auto part = [&](const char *name) { return ui.inCard("ollama", name); };
        QTRY_VERIFY(part("compare")->isVisible());
        const auto about = [&] {
            QString said;
            walk(part("tuning"), [&](QQuickItem *one) {
                if (one->property("title").toString() == "Compare")
                    said = one->property("about").toString();
            });
            return said;
        };
        QVERIFY(part("compare")->isEnabled() && about().contains("the ones Omargo would choose"));
        QVariantMap other = tuning(false);
        other["against"] = "usual";
        ui.providers.change("ollama", {{"tuning", other}});
        QVERIFY(part("compare")->isEnabled() && about().contains("with the standard settings"));
        other["against"] = "";
        ui.providers.change("ollama", {{"tuning", other}});
        QVERIFY(!part("compare")->isEnabled() && about().contains("nothing to compare them with yet"));
        ui.providers.compareSays("ollama", {score("now", 3, 0, 0, 8, -1, 3, 0), score("best", 0, 0, 0, 0, -1, 0, 0)}, false, "");
        QVERIFY(part("compare")->isEnabled() && about().contains("3 of 24 are done"));
    }

    // Under the models, also when there is none that can do it.
    void whatIsNotInTheListIsSaid() {
        Ui ui;
        ui.providers.change("ollama", {{"leftOut", QStringList{"deepseek-r1:8b isn't in the list: it can't see pictures.", "And 1 more."}}});
        QVERIFY(ui.openSettings());
        QTRY_VERIFY(ui.inCard("ollama", "leftOut")->isVisible());
        QCOMPARE(ui.inCard("ollama", "leftOut")->property("text").toString(), QString("deepseek-r1:8b isn't in the list: it can't see pictures.\nAnd 1 more."));
        ui.providers.change("ollama", {{"models", QVariantList()}, {"model", ""}, {"state", "model"}, {"tuning", QVariantMap()}});
        QVERIFY(ui.inCard("ollama", "leftOut")->isVisible());
        ui.providers.change("ollama", {{"leftOut", QStringList()}});
        QVERIFY(!ui.inCard("ollama", "leftOut")->isVisible());
    }

    // Being ready to be used is one thing, and what is known of it another: only that is said.
    void whatIsKnownIsWhatIsSaid() {
        Ui ui;
        QVERIFY(ui.openSettings());
        const auto known = [&](const char *ai) { return ui.inCard(ai, "proof")->property("words").toString(); };
        const auto sign = [&](const char *ai) { return ui.inCard(ai, "proof")->property("sign").toString(); };
        const auto shown = [&](const QString &text) {
            int count = 0;
            walk(ui.settingsWindow()->contentItem(), [&](QQuickItem *one) { count += one->isVisible() && one->inherits("QQuickText") && one->property("text").toString() == text; });
            return count;
        };
        struct {
            const char *proof, *on, *status, *word, *sign, *known;
        } const cases[] = {
            {"saved", "", "Your key is saved.", "Not checked yet", "", "Key saved, not checked yet"},
            {"found", "", "Ready.", "Model found", "dot", "Model found, not tested yet"},
            {"limited", "", "Ready.", "At its limit", "warning", "Too many requests right now, or the plan is used up"},
            {"unsure", "", "Ready.", "Couldn't check", "warning", "Couldn't be checked: no connection, or no useful answer"},
            {"tested", "2024-02-09", "Ready.", "Tested", "check", "Tested on 9 February 2024"},
            {"failed", "2024-02-09", "Ready.", "Didn't pass", "warning", "Didn't pass the test on 9 February 2024"},
            // Nothing said about it is nothing known.
            {"", "", "Ready.", "Not checked yet", "", "Key saved, not checked yet"},
        };
        ui.look("anthropic");
        QVERIFY(!ui.inCard("anthropic", "proof")->isVisible());
        for (const auto &one : cases) {
            ui.providers.change("anthropic", {{"state", "ready"}, {"proof", one.proof}, {"testedOn", one.on}, {"failedOn", one.on}, {"status", one.status}, {"hasKey", true}});
            ui.look("anthropic", true);
            QVERIFY(ui.inCard("anthropic", "proof")->isVisible());
            QCOMPARE(ui.standing("anthropic"), QString(one.word));
            QCOMPARE(known("anthropic"), QString(one.known));
            QCOMPARE(sign("anthropic"), QString(one.sign));
            QCOMPARE(shown("Ready") + shown("Ready."), 0);
        }
        // OpenAI answered, so nothing on the card says that it can't be reached.
        ui.look("chatgpt", true);
        QCOMPARE(shown("Using ChatGPT plan"), 1);
        ui.providers.change("chatgpt", {{"proof", "limited"}, {"status", "OpenAI can't be reached right now."}});
        QCOMPARE(shown("OpenAI can't be reached right now."), 0);
        QCOMPARE(shown("Too many requests right now, or the plan is used up"), 2);
        ui.providers.change("chatgpt", {{"proof", "found"}, {"status", "Using ChatGPT plan"}});

        // The one in use says it on top as well, and is no less in use for it.
        ui.look("ollama");
        const auto current = [&] { return ui.inSettings("current")->property("text").toString(); };
        QCOMPARE(current(), QString("Ollama connected"));
        QCOMPARE(ui.standing("ollama"), QString("In use"));
        ui.providers.change("ollama", {{"proof", "unsure"}, {"status", "Ready."}});
        QCOMPARE(current(), QString("Ollama couldn't be checked"));
        QCOMPARE(ui.standing("ollama"), QString("Couldn't check"));
        QVERIFY(ui.inCard("ollama", "model-seer:8b")->property("about").toString().startsWith("In use"));
        ui.providers.change("ollama", {{"proof", "limited"}});
        QCOMPARE(current(), QString("Ollama is at its limit"));
        ui.providers.change("ollama", {{"proof", "saved"}});
        QCOMPARE(current(), QString("Ollama in use"));
        QCOMPARE(known("ollama"), QString("Not checked yet"));

        ui.providers.change("custom", {{"state", "ready"}, {"proof", "unsure"}, {"status", "This server doesn't say which models it has."}, {"byName", true}, {"model", "some-vl"}});
        QCOMPARE(known("custom"), QString("Couldn't be checked: this server doesn't say which models it has"));

        // What nobody could try says so, and what a test costs is said beside it.
        const auto price = [&](const char *ai) { return ui.inCard(ai, "untested")->property("words").toString(); };
        QVERIFY(!ui.inCard("ollama", "preview")->isVisible() && !price("ollama").contains("count towards"));
        ui.look("chatgpt");
        QVERIFY(!ui.inCard("chatgpt", "preview")->isVisible() && price("chatgpt").endsWith("It can count towards your plan."));
        ui.look("openrouter");
        QVERIFY(ui.inCard("openrouter", "preview")->isVisible());
        QCOMPARE(shown("Nobody could try this with a real account yet, so something may not work."), 1);
        // The user did, then.
        ui.providers.testSays("openrouter", true, "It works.");
        QCOMPARE(shown("Nobody could try this with a real account yet, so something may not work."), 0);
        QVERIFY(ui.inCard("openrouter", "preview")->isVisible());
        ui.look("codex");
        QVERIFY(!ui.inCard("codex", "preview")->isVisible());
        ui.look("anthropic");
        QVERIFY(ui.inCard("anthropic", "preview")->isVisible() && price("anthropic").endsWith("You pay for them like any other."));
    }

    // Another server can be asked less than Ollama, and shows only that.
    void onlyWhatAServerCanBeAskedIsThere() {
        Ui ui;
        ui.providers.change("llamacpp", {{"state", "ready"}, {"proof", "found"}, {"model", "some-vl"}, {"tuning", QVariantMap()}});
        QVERIFY(ui.openSettings());
        const auto shows = [&](const char *name) { return ui.inCard("llamacpp", name)->isVisible(); };
        ui.look("llamacpp", true);
        QVERIFY(!shows("tuning") && shows("connection"));
        QCOMPARE(ui.inCard("llamacpp", "fold")->property("text").toString(), QString("Connection"));
        ui.providers.change("llamacpp", {{"tuning", lessTuning()}});
        QTest::qWait(100);
        for (const char *there : {"tuning", "automatic", "compact", "normalized", "resetTuning", "compare", "pressing"})
            QVERIFY2(shows(there), there);
        for (const char *missing : {"direct", "context", "steady"})
            QVERIFY2(!shows(missing), missing);
        ui.providers.calls.clear();
        Ui::reach(ui.inCard("llamacpp", "normalized"));
        QCOMPARE(ui.providers.calls, QStringList{"tune llamacpp normalized true"});
        ui.providers.change("llamacpp", {{"tuning", tuning(false)}});
        for (const char *there : {"direct", "context", "steady"})
            QVERIFY2(shows(there), there);
    }

    // What it takes to get an AI going is in sight, and goes away once it goes, but not
    // from under somebody's hands.
    void whatIsTypedInStaysInSight() {
        Ui ui;
        QVERIFY(ui.openSettings());
        ui.look("llamacpp");
        QQuickItem *address = ui.inCard("llamacpp", "address");
        QVERIFY(address->isVisible() && !ui.inCard("llamacpp", "fold")->isVisible());
        Ui::reach(address);
        // A new address is looked up first.
        for (const char *state : {"checking", "ready"}) {
            ui.providers.change("llamacpp", {{"state", state}});
            QVERIFY(address->isVisible() && address->hasActiveFocus());
        }
        QVERIFY(ui.inCard("llamacpp", "fold")->property("open").toBool());

        ui.look("anthropic");
        QVERIFY(ui.inCard("anthropic", "key")->isVisible());
        QCOMPARE(ui.inCard("anthropic", "status")->property("words").toString(), QString("Needs a key"));
        ui.providers.change("anthropic", {{"state", "ready"}, {"hasKey", true}});
        QVERIFY(!ui.inCard("anthropic", "key")->isVisible() && !ui.inCard("anthropic", "needs")->isVisible());
        ui.look("anthropic", true);
        QVERIFY(ui.inCard("anthropic", "key")->isVisible() && ui.inCard("anthropic", "removeKey")->isVisible());
        // With a key it counts as ready, also when nobody answers there.
        ui.providers.change("anthropic", {{"proof", "unsure"}});
        QVERIFY(ui.inCard("anthropic", "proof")->isVisible());
        QVERIFY(ui.inCard("anthropic", "proof")->property("words").toString().startsWith("Couldn't be checked"));
        ui.providers.calls.clear();
        Ui::reach(ui.inCard("anthropic", "refresh"));
        QCOMPARE(ui.providers.calls, QStringList{"refreshOne anthropic"});
    }

    // To a program such as Codex the user signs in in a terminal, which Omargo doesn't hear about.
    void looksAgainOnceTheUserIsBack() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        const QStringList again{"refreshOne codex"};
        ui.providers.change("codex", {{"state", "signin"}, {"command", "codex login"}});
        ui.providers.calls.clear();
        ui.look("codex");
        QCOMPARE(ui.providers.calls, again);
        ui.providers.change("codex", {});
        ui.providers.calls.clear();

        QQuickItem *button = ui.inCard("codex", "signedIn");
        QVERIFY(button->isVisible());
        QCOMPARE(button->property("text").toString(), QString("Look again"));
        Ui::reach(button);
        QCOMPARE(ui.providers.calls, again);
        QCOMPARE(button->property("text").toString(), QString("Looking…"));
        ui.providers.change("codex", {});
        QCOMPARE(button->property("text").toString(), QString("Look again"));

        QWindow terminal;
        terminal.show();
        const auto goAndComeBack = [&] {
            terminal.requestActivate();
            QTRY_VERIFY(terminal.isActive() && !window->isActive());
            ui.providers.calls.clear();
            window->requestActivate();
            QTRY_VERIFY(window->isActive());
        };
        goAndComeBack();
        QCOMPARE(ui.providers.calls, again);
        // Not while it is still looking, or it never gets to an answer.
        goAndComeBack();
        QCOMPARE(ui.providers.calls, QStringList());
        // Not for one that is there, nor for one that is signed in to from here.
        ui.providers.change("codex", {{"state", "ready"}});
        QVERIFY(!button->isVisible());
        goAndComeBack();
        QCOMPARE(ui.providers.calls, QStringList());
        ui.providers.change("chatgpt", {{"state", "signin"}});
        ui.look("chatgpt");
        goAndComeBack();
        QCOMPARE(ui.providers.calls, QStringList());
        QVERIFY(!ui.inCard("chatgpt", "signedIn")->isVisible());
    }

    // After the yes or the no the keyboard is somewhere that is still there.
    void theKeyboardSurvivesTheChoice() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        ui.look("chatgpt");
        for (const char *key : {"notNow", "agree"}) {
            ui.inCard("chatgpt", "use")->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(ui.inCard("chatgpt", "notNow")->hasActiveFocus());
            ui.inCard("chatgpt", key)->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Return);
            QVERIFY(window->activeFocusItem() && window->activeFocusItem()->isVisible());
            QCOMPARE(Ui::focus(window), QString(key == QByteArray("agree") ? "header-chatgpt" : "use"));
        }
        QCOMPARE(ui.inSettings("current")->property("text").toString(), QString("ChatGPT in use"));
        // In use already and nothing to test: then it is on its name.
        ui.settings.setConsented("anthropic", false);
        ui.settings.setProvider("anthropic");
        ui.look("anthropic");
        QVERIFY(!ui.inCard("anthropic", "notNow")->isVisible());
        ui.inCard("anthropic", "agree")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(ui.settings.consented("anthropic") && ui.inSettings("header-anthropic")->hasActiveFocus());
    }

    // A test can count towards the plan or the bill, so one that wasn't asked for doesn't start.
    void aSecondPressStartsNoTest_data() {
        QTest::addColumn<QString>("button");
        QTest::addColumn<QSize>("size");
        for (const char *button : {"use", "agree"})
            for (const QSize &size : {QSize(1024, 720), QSize(500, 950), QSize(420, 360)})
                QTest::addRow("%s %d", button, size.width()) << button << size;
    }
    void aSecondPressStartsNoTest() {
        QFETCH(QString, button);
        QFETCH(QSize, size);
        for (const bool mouse : {true, false}) {
            Ui ui;
            ui.settings.setConsented("chatgpt", button == "use");
            QVERIFY(ui.openSettings());
            QQuickWindow *window = ui.settingsWindow();
            window->resize(size);
            QTest::qWait(300);
            ui.look("chatgpt");
            if (button == "agree")
                QMetaObject::invokeMethod(ui.inCard("chatgpt", "use"), "clicked");
            QTest::qWait(300);
            QQuickItem *one = ui.inCard("chatgpt", button);
            one->forceActiveFocus(Qt::TabFocusReason);
            QTest::qWait(300);
            ui.providers.calls.clear();
            const QPoint at = one->mapToScene(QPointF(one->width() / 2, one->height() / 2)).toPoint();
            for (int time = 0; time < 2; ++time) {
                if (mouse)
                    QTest::mouseClick(window, Qt::LeftButton, {}, at);
                else
                    QTest::keyClick(window, Qt::Key_Return);
                QTest::qWait(120);
            }
            QCOMPARE(ui.providers.calls, QStringList{"choose chatgpt"});
            QCOMPARE(Ui::focus(window), QString("header-chatgpt"));
            // Asked for, it does.
            QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval());
            Ui::reach(ui.inCard("chatgpt", "test"));
            QCOMPARE(ui.providers.calls.last(), QString("test chatgpt"));
        }
    }

    // While another address is looked up most of the card is gone, and what comes back pushes the field down.
    void aNewAddressStaysInSight() {
        for (const QSize &size : {QSize(1024, 720), QSize(1024, 575), QSize(700, 900), QSize(500, 950)}) {
            Ui ui;
            ui.providers.change("ollama", {{"tuning", tuning(true)}});
            const QVariantMap found = ui.providers.find("ollama");
            QVERIFY(ui.openSettings());
            ui.settingsWindow()->resize(size);
            QTest::qWait(300);
            ui.look("ollama", true);
            QTest::qWait(300);
            QQuickItem *address = ui.inCard("ollama", "address");
            address->forceActiveFocus(Qt::TabFocusReason);
            QTest::qWait(300);
            ui.providers.change("ollama", {{"state", "checking"}, {"proof", ""}, {"model", ""}, {"models", QVariantList()}, {"tuning", QVariantMap()}});
            QTest::qWait(300);
            QVERIFY(address->hasActiveFocus() && isInSight(address, ui.inSettings("page")));
            ui.providers.change("ollama", {{"state", "ready"}, {"proof", "found"}, {"model", found["model"]}, {"models", found["models"]}, {"tuning", found["tuning"]}});
            QTRY_VERIFY(isInSight(address, ui.inSettings("page")));
            QTest::qWait(300);
            QVERIFY(address->hasActiveFocus() && isInSight(address, ui.inSettings("page")));
        }
    }

    // A button that goes away with what it was for doesn't take the keyboard with it.
    void theKeyboardSurvivesWhatIsTakenAway() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickWindow *window = ui.settingsWindow();
        const auto press = [&](const char *ai, const char *button) {
            ui.inCard(ai, button)->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Space);
        };
        ui.providers.change("openrouter", {{"hasKey", true}});
        ui.look("openrouter", true);
        press("openrouter", "removeKey");
        ui.providers.change("openrouter", {{"state", "signin"}, {"proof", ""}, {"hasKey", false}});
        QCOMPARE(Ui::focus(window), QString("header-openrouter"));
        ui.look("chatgpt", true);
        press("chatgpt", "signOut");
        ui.providers.change("chatgpt", {{"state", "signin"}, {"proof", ""}, {"account", ""}});
        QCOMPARE(Ui::focus(window), QString("header-chatgpt"));
        // A key that is no good is typed again.
        ui.look("anthropic");
        ui.inCard("anthropic", "key")->setProperty("text", "sk-1");
        press("anthropic", "saveKey");
        QCOMPARE(ui.providers.calls.last(), QString("setKey anthropic sk-1"));
        QCOMPARE(Ui::focus(window), QString("key"));
        ui.providers.change("anthropic", {{"state", "ready"}, {"proof", "found"}, {"hasKey", true}});
        QCOMPARE(Ui::focus(window), QString("key"));
        QVERIFY(ui.inCard("anthropic", "key")->isVisible());
    }
    // Beside the AI, and off until somebody picks one.
    void aSmallModelCanHelp() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickItem *key = ui.inSettings("decidesKey"), *status = ui.inSettings("decidesStatus");
        QCOMPARE(ui.inSettings("decides")->property("value").toString(), QString());
        QVERIFY(!key->isVisible() && !status->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("decides"), "picked", Q_ARG(QString, "jev"));
        QTRY_VERIFY(key->isVisible() && status->isVisible());
        QCOMPARE(ui.settings.decides(), QString("jev"));
        QVERIFY(status->property("text").toString().contains("nothing until"));
        // What came under it slides into view.
        const auto inView = [&](QQuickItem *one) { return QRectF({}, ui.settingsWindow()->size()).contains(one->mapRectToScene(one->boundingRect())); };
        QTRY_VERIFY(inView(key) && inView(status) && inView(ui.inSettings("decides")));
        Ui::standsStill(key);
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            ui.settingsWindow()->grabWindow().save(path + "/small-model.png");
        QVERIFY(!ui.inSettings("removeDecidesKey")->isVisible());
        // Nobody types a key by hand.
        QGuiApplication::clipboard()->setText("pasted");
        Ui::click(key);
        QCOMPARE(Ui::focus(ui.settingsWindow()), QString("decidesKey"));
        QTest::keyClick(ui.settingsWindow(), Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(key->property("text").toString(), QString("pasted"));
        key->setProperty("text", "");
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Insert, Qt::ShiftModifier);
        QCOMPARE(key->property("text").toString(), QString("pasted"));
        // And with the other button of the mouse.
        key->setProperty("text", "");
        const auto pick = [&](const char *entry) {
            QTest::mouseClick(ui.settingsWindow(), Qt::RightButton, {}, Ui::middle(key));
            QQuickItem *one = nullptr;
            QVERIFY(QTest::qWaitFor([&] { return (one = ui.inSettings(entry)) && one->isVisible(); }));
            if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
                ui.settingsWindow()->grabWindow().save(path + "/text-menu.png");
            Ui::click(one);
        };
        pick("menuPaste");
        QTRY_COMPARE(key->property("text").toString(), QString("pasted"));
        QTRY_COMPARE(Ui::focus(ui.settingsWindow()), QString("decidesKey"));
        // Dots can't be taken along.
        pick("menuAll");
        QTRY_COMPARE(key->property("selectedText").toString().size(), 6);
        QGuiApplication::clipboard()->setText("other");
        pick("menuCopy");
        QTest::qWait(50);
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("other"));
        QTest::keyClick(ui.settingsWindow(), Qt::Key_Escape);
        QTRY_VERIFY(!ui.inSettings("menuCopy") || !ui.inSettings("menuCopy")->isVisible());
        QVERIFY(ui.settingsWindow()->isVisible());
        key->setProperty("text", " made-up ");
        QMetaObject::invokeMethod(ui.inSettings("saveDecidesKey"), "clicked");
        QCOMPARE(ui.fakes.decider.given, QStringList{"made-up"});
        QCOMPARE(key->property("text").toString(), QString());
        QTRY_VERIFY(ui.inSettings("removeDecidesKey")->isVisible());
        // It is tried right away.
        QVERIFY(ui.fakes.decider.testing && !ui.inSettings("testDecides")->isEnabled());
        QVERIFY(status->property("text").toString().contains("made up"));
        ui.fakes.decider.testing = false;
        emit ui.fakes.decider.changed();
        QTRY_VERIFY(ui.inSettings("testDecides")->isEnabled());
        QVERIFY(status->property("text").toString().contains("keyring"));
        // The page glides to what has the keyboard.
        Ui::standsStill(ui.inSettings("testDecides"));
        Ui::click(ui.inSettings("testDecides"));
        QVERIFY(ui.fakes.decider.testing);
        ui.fakes.decider.testing = false;
        ui.fakes.decider.outcome = "It works.";
        emit ui.fakes.decider.changed();
        QTRY_COMPARE(status->property("text").toString(), QString("It works."));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            ui.settingsWindow()->grabWindow().save(path + "/small-model-works.png");
        ui.fakes.decider.trouble = "TypeSafe turned the key down.";
        emit ui.fakes.decider.changed();
        QTRY_COMPARE(status->property("text").toString(), QString("TypeSafe turned the key down."));
        QMetaObject::invokeMethod(ui.inSettings("removeDecidesKey"), "clicked");
        QVERIFY(!ui.fakes.decider.hasKey);
    }
    // The one on this PC: no key, but a download and room for it.
    void aSmallModelOnThisPc() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickItem *status = ui.inSettings("hereStatus");
        ui.fakes.decider.isHere("missing", "It takes one download of 5.8 GB.");
        QVERIFY(!status->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("decides"), "picked", Q_ARG(QString, "local"));
        QTRY_VERIFY(status->isVisible());
        QCOMPARE(ui.settings.decides(), QString("local"));
        QVERIFY(!ui.inSettings("decidesKey")->isVisible() && !ui.inSettings("decidesStatus")->isVisible() && !ui.inSettings("glances")->isVisible());
        QQuickItem *get = ui.inSettings("fetchHere"), *stop = ui.inSettings("stopFetchingHere"), *test = ui.inSettings("testHere");
        const auto inView = [&](QQuickItem *one) { return QRectF({}, ui.settingsWindow()->size()).contains(one->mapRectToScene(one->boundingRect())); };
        QTRY_VERIFY(inView(get) && inView(status));
        QVERIFY(!stop->isVisible() && !test->isVisible());
        const auto picture = [&](const char *name) {
            if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
                ui.settingsWindow()->grabWindow().save(QString("%1/small-model-%2.png").arg(path, name));
        };
        picture("missing");
        Ui::standsStill(get);
        Ui::click(get);
        QTRY_VERIFY(stop->isVisible() && !get->isVisible());
        QVERIFY(status->property("text").toString().startsWith("Downloading d3"));
        Ui::standsStill(stop);
        Ui::click(stop);
        QTRY_VERIFY(get->isVisible());
        ui.fakes.decider.isHere("no_room", "The graphics card has no room for it beside your AI.");
        QTRY_VERIFY(test->isVisible() && !get->isVisible());
        QCOMPARE(test->property("text").toString(), QString("Try again"));
        picture("no-room");
        ui.fakes.decider.isHere("works", "It works. It answered in 0.31 seconds.");
        QCOMPARE(test->property("text").toString(), QString("Test"));
        QMetaObject::invokeMethod(test, "clicked");
        QCOMPARE(ui.fakes.decider.tests, 1);
        // Without Ollama there is a command, or else the page where it is.
        ui.fakes.decider.isHere("no_ollama", "This needs Ollama.");
        QTRY_VERIFY(ui.inSettings("getOllama")->isVisible());
        ui.providers.change("ollama", {{"command", "sudo systemctl enable --now ollama"}});
        QTRY_VERIFY(ui.inSettings("hereCommand")->isVisible() && !ui.inSettings("getOllama")->isVisible());
        picture("no-ollama");
    }

    // Off until somebody turns it on, and it says where the pictures go.
    void aSmallModelMayLook() {
        Ui ui;
        QVERIFY(ui.openSettings());
        QQuickItem *glances = ui.inSettings("glances");
        QVERIFY(!glances->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("decides"), "picked", Q_ARG(QString, "jev"));
        QTRY_VERIFY(ui.inSettings("decidesKey")->isVisible());
        QVERIFY(!glances->isVisible());
        QMetaObject::invokeMethod(ui.inSettings("decides"), "picked", Q_ARG(QString, "gemini"));
        QTRY_VERIFY(glances->isVisible());
        QVERIFY(!glances->property("checked").toBool() && !ui.settings.glances());
        const std::function<bool(QQuickItem *, const QString &)> has = [&](QQuickItem *in, const QString &text) {
            const auto all = in->childItems();
            return (in->isVisible() && in->property("text").toString().contains(text)) || std::any_of(all.begin(), all.end(), [&](QQuickItem *one) { return has(one, text); });
        };
        const auto says = [&](const QString &text) { return has(ui.settingsWindow()->contentItem(), text); };
        QVERIFY(says("The titles of your windows and your screen don't."));
        QVERIFY(says("a picture of your screen goes to Google"));
        Ui::reach(glances);
        QTRY_VERIFY(ui.settings.glances() && glances->property("checked").toBool());
        QTRY_VERIFY(!says("The titles of your windows and your screen don't."));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            ui.settingsWindow()->grabWindow().save(path + "/quick-look.png");
        // Without a key nothing goes anywhere.
        QVERIFY(says("stays on this PC"));
        ui.fakes.decider.mayLook = true;
        emit ui.fakes.decider.changed();
        // And with one nothing says that the screen stays here.
        QVERIFY(says("For the quick look, pictures of your screen go to Google.") && !says("stays on this PC"));
        QVERIFY(ui.open());
        QCOMPARE(ui.text("ai"), QString("Ollama"));
        ui.settings.setProvider("chatgpt");
        QMetaObject::invokeMethod(ui.inSettings("section-privacy"), "clicked");
        QTRY_VERIFY(ui.inSettings("whereScreenGoes"));
        const auto privacy = [&] { return ui.inSettings("whereScreenGoes")->property("about").toString(); };
        QVERIFY2(privacy().startsWith("Your screen goes to OpenAI") && privacy().contains("Google gets it as well"), qPrintable(privacy()));
        ui.fakes.decider.mayLook = false;
        emit ui.fakes.decider.changed();
        QTRY_VERIFY(!privacy().contains("Google gets it as well"));
    }
    // ---- up to here ----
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
