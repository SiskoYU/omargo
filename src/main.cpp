// Omargo — ask your desktop. It sees the screen, points at things, and does
// them for you, with the AI you choose.

#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include "apps.h"
#include "assistant.h"
#include "autostart.h"
#include "binds.h"
#include "cli.h"
#include "english.h"
#include "eyes.h"
#include "hands.h"
#include "history.h"
#include "hyprland.h"
#include "learned.h"
#include "panelwindow.h"
#include "providers.h"
#include "reader.h"
#include "secrets.h"
#include "settings.h"
#include "shortcut.h"
#include "takeover.h"
#include "theme.h"
#include "voice.h"
#include "waylandinput.h"

#include <csignal>
#include <fcntl.h>
#include <unistd.h>

namespace {

int ended[2] = {-1, -1};

// Ended from outside, Omargo still takes its shortcut out of Hyprland. In a
// signal handler that can't be done, so this only passes it on.
void quitOnSignals(QCoreApplication *app) {
    if (pipe2(ended, O_CLOEXEC | O_NONBLOCK) != 0)
        return;
    QObject::connect(new QSocketNotifier(ended[0], QSocketNotifier::Read, app), &QSocketNotifier::activated, app, &QCoreApplication::quit);
    struct sigaction action {};
    action.sa_handler = [](int) { [[maybe_unused]] const ssize_t written = write(ended[1], "", 1); };
    for (const int number : {SIGTERM, SIGINT, SIGHUP})
        sigaction(number, &action, nullptr);
}

} // namespace

int main(int argc, char *argv[]) {
    // --version is answered before there is an application.
    QCoreApplication::setApplicationName("omargo");
    QCoreApplication::setApplicationVersion(OMARGO_VERSION);
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);
    QTextStream out(stdout), err(stderr);
    // A screenshot is taken next to the Omargo that is running, and leaves its
    // shortcut alone.
    const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
    // Most commands are a word to the Omargo that is running, and need none of
    // what follows.
    if (const std::optional<int> code = shot.isEmpty() ? Cli::run(arguments, out, err) : std::nullopt)
        return *code;

    QGuiApplication app(argc, argv);
    app.setDesktopFileName("omargo");
    app.setWindowIcon(QIcon::fromTheme("omargo", QIcon(":/omargo.svg")));
    // It lives behind its shortcut, with or without a window.
    app.setQuitOnLastWindowClosed(false);
    quitOnSignals(&app);
    QQuickStyle::setStyle("Material");

    English english;
    app.installTranslator(&english);
    QLocale::setDefault(English::locale());
    Theme theme;
    Settings settings;

    Cli cli;
    QString error;
    if (shot.isEmpty() && !cli.listen(&error)) {
        err << error << Qt::endl;
        return 1;
    }

    Hyprland hyprland(shot.isEmpty() ? QString() : QStringLiteral("/nonexistent"));
    // Two of them renewing one sign-in would sign the user out.
    Secrets secrets(shot.isEmpty() ? QString() : QStringLiteral("/nonexistent"));
    Providers providers(&settings, &secrets);
    Apps apps;
    Reader reader;
    Voice voice;
    History history;
    history.setEnabled(settings.keepLog());
    Learned learned;
    learned.setEnabled(settings.learns());
    voice.setLanguage(settings.speechLanguage());
    Eyes eyes(&hyprland);
    Hands hands([] { return std::make_unique<WaylandInput>(); });
    Takeover takeover(&hyprland);
    Shortcut shortcut(&hyprland, &settings);
    Binds binds(&hyprland);
    Assistant assistant({&settings, &providers, &hyprland, &eyes, &hands, &takeover, &apps, &reader, &voice, &history, &learned, &binds});

    const Autostart autostart;
    settings.setStartAtLogin(autostart.enabled());
    QObject::connect(&settings, &Settings::changed, &app, [&] {
        history.setEnabled(settings.keepLog());
        learned.setEnabled(settings.learns());
        voice.setLanguage(settings.speechLanguage());
        if (QString problem; !autostart.set(settings.startAtLogin(), &problem))
            qWarning("omargo: %s", qPrintable(problem));
    });

    QObject::connect(&shortcut, &Shortcut::down, &assistant, [&assistant] { assistant.press(true); });
    QObject::connect(&shortcut, &Shortcut::up, &assistant, [&assistant] { assistant.press(false); });
    hyprland.follow();

    QQmlApplicationEngine engine;
    const QHash<QString, QObject *> shown{{"theme", &theme},         {"settings", &settings},
                                          {"providers", &providers},   {"voice", &voice},         {"history", &history},
                                          {"shortcut", &shortcut},     {"assistant", &assistant}, {"learned", &learned}};
    for (auto object = shown.cbegin(); object != shown.cend(); ++object)
        engine.rootContext()->setContextProperty(object.key(), object.value());
    PanelWindow::setUp(&engine);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    QObject::connect(&cli, &Cli::received, &assistant, [&](const Cli::Command &command) {
        if (command.name == "toggle")
            assistant.toggle();
        else if (command.name == "open")
            assistant.show();
        else if (command.name == "talk")
            assistant.startListening();
        else if (command.name == "talk-end")
            assistant.finishListening();
        else if (command.name == "ask")
            assistant.ask(command.text);
        else if (command.name == "stop")
            assistant.stop();
        else if (command.name == "settings")
            emit assistant.settingsRequested();
        else if (command.name == "quit")
            app.quit();
    });
    cli.setStatus([&] {
        return QJsonObject{{"state", assistant.state()}, {"busy", assistant.busy()}, {"provider", settings.provider()},
                           {"shortcut", settings.shortcut()}, {"shortcutProblem", shortcut.problem()}};
    });

    // `omarchy agent look app` sees an app by its window, and the one Omargo
    // has is for its settings.
    if (!shot.isEmpty()) {
        emit assistant.settingsRequested();
        QTimer::singleShot(2500, &app, [&shot] {
            for (QWindow *window : QGuiApplication::allWindows())
                if (auto *view = qobject_cast<QQuickWindow *>(window); view && view->isVisible() && view->objectName() == "settings")
                    view->grabWindow().save(shot);
            QCoreApplication::quit();
        });
        return app.exec();
    }

    if (arguments.value(1) == "settings")
        emit assistant.settingsRequested();
    else if (!Cli::startsHidden(arguments))
        assistant.show();
    else if (auto *panel = engine.rootObjects().constFirst()->property("panel").value<QObject *>())
        QMetaObject::invokeMethod(panel, "warmUp");
    providers.refresh();
    return app.exec();
}
