// Draws everything Omargo has on screen, in every state, for looking at:
//
//   ui_gallery <src folder> <pictures folder> <colors.toml> [language] [catalogs folder] [name]
//
// Nothing opens on the desktop: it draws offscreen, unless UI_GALLERY_LIVE
// names a state, which it then shows on $WAYLAND_DISPLAY for UI_GALLERY_SECONDS.
// Only do that inside a nested compositor.
#include "../ui_fakes.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <functional>

#include "panelwindow.h"
#include "english.h"
#include "theme.h"

namespace {

void wait(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

QQuickWindow *window(const QString &name) {
    for (QWindow *one : QGuiApplication::allWindows())
        if (one->objectName() == name)
            return qobject_cast<QQuickWindow *>(one);
    return nullptr;
}

QVariantMap mark(const char *shape, const QRect &box, const QString &label, int number = 0) {
    return {{"shape", shape}, {"x", box.x()}, {"y", box.y()}, {"width", box.width()}, {"height", box.height()},
            {"label", label}, {"number", number}};
}

} // namespace

int main(int argc, char *argv[]) {
    const QString live = qEnvironmentVariable("UI_GALLERY_LIVE");
    if (live.isEmpty()) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        // Offscreen, Qt Quick would pick its software renderer.
        if (!qEnvironmentVariableIsSet("QT_QUICK_BACKEND"))
            qputenv("QT_QUICK_BACKEND", "rhi");
    }
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setDesktopFileName("omargo");
    QQuickStyle::setStyle("Material");
    // What Omarchy sets for its apps, which an offscreen run doesn't get.
    if (QFontDatabase::families().contains("Adwaita Sans"))
        app.setFont(QFont("Adwaita Sans", 11));

    const QStringList arguments = app.arguments();
    if (arguments.size() < 4) {
        std::fprintf(stderr, "ui_gallery <src folder> <pictures folder> <colors.toml> [language] [catalogs folder] [name]\n");
        return 2;
    }
    const QDir sources(QDir(arguments[1]).absolutePath()), pictures(arguments[2]);
    pictures.mkpath(".");
    const QString only = arguments.value(6);

    QTemporaryDir home;
    QDir(home.path()).mkpath("theme");
    QFile::copy(arguments[3], home.filePath("theme/colors.toml"));
    QFile language(home.filePath("language"));
    if (language.open(QIODevice::WriteOnly))
        language.write(arguments.value(4, "en").toUtf8() + "\n");
    language.close();
    QFile rounding(home.filePath("hyprctl"));
    if (rounding.open(QIODevice::WriteOnly))
        rounding.write("#!/bin/sh\necho '{\"int\":" + qgetenv("UI_GALLERY_RADIUS").append(qEnvironmentVariableIsSet("UI_GALLERY_RADIUS") ? "" : "0") + "}'\n");
    rounding.close();
    rounding.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    English english;
    app.installTranslator(&english);
    Theme theme(home.path(), nullptr, home.filePath("hyprctl"));
    Fakes fakes(home.filePath("settings.json"));
    fakes.settings.setProvider("ollama");
    fakes.learned.learn("the notes", "md.obsidian.Obsidian.desktop");
    fakes.learned.learn("de rekenmachine", "omacalc.desktop");
    for (int i = 0; i < 2; ++i)
        fakes.learned.learn("our wiki", "https://wiki.example.org/start");
    fakes.history.fill();

    QQmlApplicationEngine engine;
    PanelWindow::setUp(&engine);
    fakes.introduce(&engine);
    engine.rootContext()->setContextProperty("theme", &theme);
    QElapsedTimer clock;
    clock.start();
    engine.load(QUrl::fromLocalFile(sources.filePath("Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    std::printf("loaded in %lld ms\n", clock.elapsed());
    wait(150);

    FakeAssistant &assistant = fakes.assistant;
    const QString request = made("Write to the printer that the posters can be collected on Friday");
    auto set = [&](const char *name, const QVariant &value) { assistant.setProperty(name, value); };
    auto panelState = [&](const QString &name) {
        set("request", name == "ready" || name == "first-run" ? "" : request);
        set("answer", "");
        set("step", "");
        set("stepCount", 0);
        set("slow", false);
        set("pointerVisible", false);
        set("marks", QVariantList());
        fakes.settings.setProvider(name == "first-run" ? "" : name == "typed" ? "chatgpt" : "ollama");
        if (name == "ready" || name == "typed" || name == "first-run") {
            assistant.become("ready");
        } else if (name == "listening") {
            assistant.become("listening");
            for (qreal loud : {0., .01, .02, .1, .3, .5, .7, .4, .2, .5, .9, .8, .5, .3, .1, .02, .01, .05, .2, .4, .6, .5, .3, .15, .05, .02})
                fakes.voice.hear(loud);
        } else if (name == "transcribing") {
            assistant.become("transcribing");
        } else if (name == "thinking" || name == "answering") {
            if (name == "answering")
                set("answer", made("You turn on dark mode in the menu at the top right: open **Settings**, then"));
            assistant.become("thinking");
        } else if (name == "acting" || name == "slow" || name == "adding") {
            set("step", made("Click “New message”"));
            set("stepCount", 2);
            set("slow", name == "slow");
            set("pointerVisible", true);
            set("pointer", QPointF(400, 560));
            assistant.become("acting");
        } else if (name == "confirming") {
            set("confirmation", QVariantMap{{"title", made("Send this message?")}, {"kind", "send"}, {"seconds", 30},
                                            {"detail", made("To print@example.org: “The posters can be collected on Friday from ten o'clock.”")}});
            assistant.become("confirming");
            wait(700);
            set("confirmation", QVariantMap{{"title", made("Send this message?")}, {"kind", "send"}, {"seconds", 19},
                                            {"detail", made("To print@example.org: “The posters can be collected on Friday from ten o'clock.”")}});
            wait(700);
        } else if (name == "paused") {
            assistant.become("paused");
        } else if (name == "done" || name == "marked") {
            set("answer", made("Dark mode is under **Appearance**. I put a ring around it."));
            if (name == "marked")
                set("marks", QVariantList{mark("circle", QRect(120, 560, 90, 34), made("Appearance"))});
            assistant.become("done");
        } else if (name == "long") {
            set("answer", made("# Three ways to share a folder\n\nThe quickest is a link:\n\n1. Right-click the folder.\n2. Choose *Share* and copy the link.\n3. Paste it wherever you like.\n\nFrom a terminal it is one line:\n\n```\nrsync -av posters/ studio:posters/\n```\n\nMore about it is in [the manual](https://example.org/share). Whoever has the link can open the folder until you turn it off, so for something private it is better to invite people by name.\n\n- They get a message\n- You see who opened it\n- You can take it back at any time\n\nTell me which one you want and I will set it up. If the folder is large, start it before lunch: the first time takes a while, and after that only what changed is sent. You can also leave it running and close the lid later, once the line at the bottom says that it is ready."));
            assistant.become("done");
        } else if (name == "problem") {
            set("problem", QVariantMap{{"message", made("Ollama isn't running, so there is nobody to answer. Start it, or pick another AI.")}, {"action", "settings"}});
            assistant.become("problem");
        } else if (name == "problem-retry") {
            set("problem", QVariantMap{{"message", made("There is no connection to the internet.")}, {"action", "retry"}});
            assistant.become("problem");
        }
    };

    if (!live.isEmpty()) {
        // The time from asking for the panel to its first picture.
        QQuickWindow *panel = window("panel");
        QElapsedTimer shown;
        QObject::connect(panel, &QQuickWindow::frameSwapped, &app, [&] {
            if (shown.isValid())
                std::printf("first frame after %lld ms\n", shown.elapsed());
            shown.invalidate();
            std::fflush(stdout);
        }, Qt::DirectConnection);
        QObject::connect(&assistant, &FakeAssistant::stateChanged, &app, [&] { shown.start(); });
        int at = 0;
        for (const QString &name : live.split(',')) {
            QTimer::singleShot(at, &app, [&, name] {
                std::printf("state %s\n", qPrintable(name));
                set("clickThrough", name == "through");
                if (name == "hidden")
                    assistant.hide();
                else if (name == "settings")
                    emit assistant.settingsRequested();
                else if (name.startsWith("on:"))
                    set("screen", name.mid(3));
                else if (name == "marks")
                    set("marks", QVariantList{mark("circle", QRect(300, 500, 120, 40), "Appearance", 1), mark("arrow", QRect(1200, 700, 90, 30), "Press this next", 2)});
                else if (name != "through")
                    panelState(name);
                const QRect box = assistant.box;
                std::printf("box %d,%d %dx%d\n", box.x(), box.y(), box.width(), box.height());
                std::fflush(stdout);
            });
            at += qEnvironmentVariableIntValue("UI_GALLERY_SECONDS") * 1000;
        }
        QTimer::singleShot(at, &app, [&] { QCoreApplication::quit(); });
        return app.exec();
    }

    int drawn = 0;
    auto save = [&](QImage picture, const QString &name) {
        picture.save(pictures.filePath(name + ".png"));
        ++drawn;
    };
    auto wanted = [&](const QString &name) { return only.isEmpty() || name.startsWith(only); };

    // The panel, over a plain colour that is neither light nor dark.
    const QColor desk("#6f7680");
    auto shoot = [&](const QString &name) {
        QQuickWindow *panel = window("panel");
        const QImage drawing = panel->grabWindow();
        const QQuickItem *box = item(panel->contentItem(), "box");
        QImage picture(QSize(panel->width() + 40, int(box->height()) + 40), QImage::Format_RGB32);
        picture.fill(desk);
        QPainter painter(&picture);
        painter.drawImage(20, 20, drawing);
        painter.end();
        save(picture, name);
    };
    for (const char *state : {"first-run", "ready", "typed", "listening", "transcribing", "thinking", "answering", "acting", "slow",
                            "adding", "confirming", "paused", "done", "marked", "long", "problem", "problem-retry"}) {
        const QString name = state;
        if (!wanted("panel-" + name))
            continue;
        assistant.become("hidden");
        panelState(name);
        QQuickItem *content = window("panel")->contentItem();
        if (name == "adding") {
            QMetaObject::invokeMethod(item(content, "more"), "clicked");
            item(content, "field")->setProperty("text", made("And ask whether they can hold them until Monday"));
        } else if (name == "typed") {
            item(content, "field")->setProperty("text", made("Find the invoice from the paint shop, and put the amount in my spreadsheet for this quarter"));
        }
        wait(350);
        shoot("panel-" + name);
        item(content, "field")->setProperty("text", "");
    }
    assistant.become("hidden");

    if (wanted("overlay")) {
        QQuickWindow *overlay = window("overlay");
        set("marks", QVariantList{mark("circle", QRect(90, 120, 130, 36), made("Open this menu first"), 1),
                                  mark("box", QRect(500, 90, 240, 60), made("Then choose the paper size"), 2),
                                  mark("arrow", QRect(330, 420, 110, 34), made("And print"), 3),
                                  mark("box", QRect(560, 180, 160, 40), "", 4),
                                  mark("arrow", QRect(720, 560, 70, 30), made("Here you see how it is going")),
                                  mark("note", QRect(60, 640, 10, 10), made("The printer takes a minute to warm up, so nothing happens right away. That is normal."))});
        set("pointer", QPointF(385, 437));
        set("pointerVisible", true);
        wait(600);
        const QImage drawing = overlay->grabWindow();
        for (const auto &[name, colour] : {std::pair{"overlay-on-light", QColor("#f4f4f2")}, {"overlay-on-dark", QColor("#17181c")}}) {
            QImage picture(drawing.size(), QImage::Format_RGB32);
            picture.fill(colour);
            QPainter painter(&picture);
            // Something to point at.
            painter.setPen(QColor(128, 128, 128, 90));
            for (const QVariant &one : std::as_const(assistant.marks)) {
                const QVariantMap m = one.toMap();
                painter.drawRect(QRect(m["x"].toInt(), m["y"].toInt(), m["width"].toInt(), m["height"].toInt()));
            }
            painter.drawImage(0, 0, drawing);
            painter.end();
            save(picture, name);
        }
        set("marks", QVariantList());
        set("pointerVisible", false);
    }

    // Settings, each page, and the cards of the AI page as they open.
    emit assistant.settingsRequested();
    wait(300);
    QQuickWindow *settings = window("settings");
    auto page = [&](int section, const QString &name, const std::function<void()> &first = {}, QSize size = QSize(880, 700)) {
        if (!wanted("settings-" + name))
            return;
        settings->setProperty("section", section);
        settings->resize(size);
        wait(150);
        if (first)
            first();
        wait(400);
        save(settings->grabWindow(), "settings-" + name);
    };
    // Each card has the same buttons, so look inside the right one.
    auto click = [&](const QString &name, const QString &card = {}) {
        QQuickItem *within = card.isEmpty() ? settings->contentItem() : item(settings->contentItem(), "card-" + card);
        if (QQuickItem *button = item(within, name))
            QMetaObject::invokeMethod(button, "clicked");
        wait(250);
    };
    auto open = [&](const QString &ai) {
        QQuickItem *pageItem = item(settings->contentItem(), "page")->property("item").value<QQuickItem *>();
        pageItem->setProperty("opened", ai);
        wait(250);
        QMetaObject::invokeMethod(pageItem, "reveal", Q_ARG(QQuickItem *, item(settings->contentItem(), "card-" + ai)));
    };
    page(0, "ai", {}, QSize(880, 1000));
    page(0, "ai-missing", [&] { open("llamacpp"); });
    page(0, "ai-consent", [&] { open("chatgpt"); click("use", "chatgpt"); });
    page(0, "ai-signin", [&] { open("codex"); click("signIn", "codex"); });
    page(0, "ai-key", [&] { open("anthropic"); });
    page(0, "ai-fast", [&] {
        fakes.settings.setConsented("chatgpt", true);
        open("chatgpt");
    });
    page(0, "ai-tested", [&] {
        open("ollama");
        emit fakes.providers.tested("ollama", true, made("It saw the picture and pressed the right button, in 1.8 seconds."));
    });
    page(0, "ai-models", [&] {
        open("openrouter");
        QMetaObject::invokeMethod(item(item(settings->contentItem(), "card-openrouter"), "model"), "clicked");
    });
    if (auto *picks = item(settings->contentItem(), "picks"))
        QMetaObject::invokeMethod(picks, "close");
    page(1, "general", {}, QSize(880, 860));
    page(1, "general-repair", [&] { set("needsRepair", true); }, QSize(880, 860));
    set("needsRepair", false);
    page(1, "general-recording", [&] { click("changeShortcut"); });
    page(1, "general-narrow", {}, QSize(470, 760));
    page(2, "privacy");
    page(3, "history");
    page(3, "history-clear", [&] { click("clearHistory"); });
    page(3, "history-empty", [&] { fakes.history.clear(); });
    page(1, "help", [&] { QMetaObject::invokeMethod(settings->findChild<QObject *>("help"), "open"); });

    std::printf("%d pictures in %s\n", drawn, qPrintable(pictures.absolutePath()));
    return 0;
}
#include "../moc_ui_fakes.cpp"
