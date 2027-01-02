// Omargo — ask your desktop. It sees the screen, points at things, and does
// them for you, with the AI you choose.

#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSocketNotifier>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include "apps.h"
#include "aside.h"
#include "accessibility.h"
#include "assistant.h"
#include "autostart.h"
#include "baricon.h"
#include "browsers.h"
#include "binds.h"
#include "cli.h"
#include "debuglog.h"
#include "decider.h"
#include "english.h"
#include "eyes.h"
#include "graphics.h"
#include "hands.h"
#include "hearing.h"
#include "history.h"
#include "hyprland.h"
#include "learned.h"
#include "localdecider.h"
#include "panelwindow.h"
#include "pipewiremicrophone.h"
#include "providers.h"
#include "reader.h"
#include "recorder.h"
#include "secrets.h"
#include "settings.h"
#include "shortcut.h"
#include "speaker.h"
#include "speedreport.h"
#include "takeover.h"
#include "theme.h"
#include "toolport.h"
#include "voice.h"
#include "waylandinput.h"

#include <csignal>
#include <fcntl.h>
#include <unistd.h>

namespace {

int ended[2] = {-1, -1};

// What Qt and QML complain about also goes into the debug log, when there is one.
DebugLog *debugging = nullptr;
QtMessageHandler usualHandler = nullptr;
void passOn(QtMsgType type, const QMessageLogContext &context, const QString &message) {
    if (usualHandler)
        usualHandler(type, context, message);
    // Qt says this whenever a screen reader or Omargo itself asks for the tree of its panel.
    if (message.startsWith(QLatin1String("AtSpiAdaptor::")) && message.contains(QLatin1String("does not implement")))
        return;
    if (debugging && debugging->isOn() && type != QtDebugMsg && type != QtInfoMsg)
        QMetaObject::invokeMethod(debugging, [message] {
            if (debugging)
                debugging->add(DebugLog::Omargo, QStringLiteral("a warning from inside: %1"), {message});
        }, Qt::QueuedConnection);
}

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

// What it ends with to be started again without the graphics card.
constexpr int again = 75;

int run(int argc, char *argv[]) {
    // --version is answered before there is an application.
    QCoreApplication::setApplicationName("omargo");
    QCoreApplication::setApplicationVersion(OMARGO_VERSION);
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);
    // A program with an AI in it starts this for Omargo's tools, see ToolPort.
    if (arguments.value(1) == "bridge")
        return ToolPort::bridge(arguments.mid(2));
    // And Omargo itself starts this when it quits, for what such a program keeps on this PC.
    if (arguments.value(1) == "clean-up")
        return ProgramRun::cleanUpAfter(arguments.value(2).toLatin1());
    // And this to have something written down by the speech recognition of Omarchy.
    if (arguments.value(1) == "hear")
        return Hearing::run(arguments.mid(2));
    QTextStream out(stdout), err(stderr);
    // A screenshot is taken next to the Omargo that is running, and leaves its
    // shortcut alone.
    const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
    // Most commands are a word to the Omargo that is running, and need none of
    // what follows.
    if (const std::optional<int> code = shot.isEmpty() ? Cli::run(arguments, out, err) : std::nullopt)
        return *code;

    const bool startedAgain = Graphics::startsWithout();
    // Set to quiet a warning, these hide the controls of every app that Omargo opens.
    qunsetenv("NO_AT_BRIDGE");
    if (qgetenv("GTK_A11Y") == "none")
        qunsetenv("GTK_A11Y");
    QGuiApplication app(argc, argv);
    app.setDesktopFileName("omargo");
    app.setWindowIcon(QIcon::fromTheme("omargo", QIcon(":/omargo.svg")));
    // It lives behind its shortcut, with or without a window.
    app.setQuitOnLastWindowClosed(false);
    quitOnSignals(&app);
    Graphics graphics;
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
    PipeWireMicrophone microphone;
    Voice voice(&microphone);
    Speaker speaker;
    History history;
    history.setEnabled(settings.keepLog());
    Learned learned;
    learned.setEnabled(settings.learns());
    voice.setLanguage(settings.speechLanguage());
    voice.setModel(settings.speechModel());
    speaker.follow(&settings);
    QObject::connect(&speaker, &Speaker::speakingChanged, &microphone, [&] { microphone.expectSound(speaker.speaking()); });
    Eyes eyes(&hyprland);
    Hands hands([] { return std::make_unique<WaylandInput>(); });
    Takeover takeover(&hyprland);
    Shortcut shortcut(&hyprland, &settings);
    Binds binds(&hyprland);
    Recorder recorder;
    binds.add(recorder.offers());
    DebugLog debugLog;
    Assistant::Parts parts{&settings, &providers, &hyprland, &eyes, &hands, &takeover, &apps, &reader, &voice, &history, &learned, &binds, &speaker};
    parts.debug = &debugLog;
    parts.recorder = &recorder;
    Decider decider(&settings, &secrets);
    parts.decider = &decider;
    Assistant assistant(parts);
    // The one that decides on this PC shares the graphics card with the AI, when that is here too.
    decider.here()->setBusy([&] { return assistant.busy() || providers.isTryingOut(); });
    decider.here()->setKey([&](const auto &done) {
        const QString id = settings.provider();
        if (settings.providerOption(id, "key") != "saved")
            return done({});
        secrets.get(id, done);
    });
    const auto shareCard = [&] {
        const Providers::Here here = providers.here();
        decider.here()->setPlace(here.ollama, {here.model, here.context, !here.isInOllama, here.server}, here.videoMemory);
    };
    QObject::connect(&providers, &Providers::changed, decider.here(), shareCard);
    QObject::connect(&settings, &Settings::changed, decider.here(), shareCard);
    if (shot.isEmpty())
        shareCard();

    BarIcon barIcon;
    Browsers browsers;
    // At login Omargo is there before the first browser, if it says so right away.
    if (browsers.telling())
        Accessibility::announce();
    Autostart().follow(&settings);
    QObject::connect(&settings, &Settings::changed, &app, [&] {
        history.setEnabled(settings.keepLog());
        learned.setEnabled(settings.learns());
        voice.setLanguage(settings.speechLanguage());
        voice.setModel(settings.speechModel());
    });

    // How Omargo is set up, for the top of a debug log. Nothing of the user's own:
    // how many apps are private, and not which.
    const auto setUp = [&] {
        const QVariantMap ai = providers.current();
        return QStringList{
            QStringLiteral("Omargo %1, Qt %2, %3").arg(QCoreApplication::applicationVersion(), qVersion(), QSysInfo::prettyProductName()),
            QStringLiteral("Hyprland %1").arg(hyprland.read("j/version").object().value("version").toString()),
            QStringLiteral("AI: %1, model %2, %3").arg(settings.provider().isEmpty() ? "none" : settings.provider(), ai.value("model").toString(), ai.value("leavesPc").toBool() ? "elsewhere" : "on this PC"),
            QStringLiteral("It sees: %1. It asks first: %2. Speed: %3. Cookies: %4").arg(settings.view(), settings.confirm(), settings.speed(), settings.cookies().isEmpty() ? "not said" : settings.cookies()),
            QStringLiteral("Listens: %1, with %2. Private apps: %3. Own instructions: %4 letters")
                .arg(settings.talking(), settings.hearing() == "ai" ? "the AI" : "this PC").arg(settings.privateApps().size()).arg(settings.instructions().size()),
        };
    };
    const auto keepDebugLog = [&] {
        if (shot.isEmpty() && (settings.debug() || debugLog.isOn()))
            debugLog.set(settings.debug(), setUp());
    };
    QObject::connect(&settings, &Settings::changed, &debugLog, keepDebugLog);
    QObject::connect(&providers, &Providers::changed, &debugLog, keepDebugLog);
    keepDebugLog();
    QObject::connect(&providers, &Providers::tested, &debugLog, [&debugLog](const QString &id, bool ok, const QString &message) {
        debugLog.add(DebugLog::Omargo, ok ? QStringLiteral("tested %1: %2") : QStringLiteral("tested %1, and it didn't go well: %2"), {id, message});
    });
    SpeedReport speedReport(&providers);
    QObject::connect(&speedReport, &SpeedReport::measured, &debugLog, [&debugLog](const QString &line) { debugLog.add(DebugLog::Omargo, QStringLiteral("compared %1"), {line}); });
    debugging = &debugLog;
    usualHandler = qInstallMessageHandler(passOn);
    const auto quiet = qScopeGuard([] { debugging = nullptr; });

    QObject::connect(&shortcut, &Shortcut::down, &assistant, [&assistant] { assistant.press(true); });
    QObject::connect(&shortcut, &Shortcut::up, &assistant, [&assistant] { assistant.press(false); });
    hyprland.follow();
    QObject::connect(&graphics, &Graphics::failed, &app, [&] {
        debugLog.add(DebugLog::Omargo, QStringLiteral("starts again: the graphics card can't draw a window, which is what happens when its memory is full"));
        assistant.stop();
        QCoreApplication::exit(startedAgain ? 1 : again);
    });

    QQmlApplicationEngine engine;
    const QHash<QString, QObject *> shown{{"theme", &theme},         {"settings", &settings},
                                          {"providers", &providers},   {"voice", &voice},         {"history", &history},     {"speaker", &speaker},     {"barIcon", &barIcon},     {"browsers", &browsers},   {"debugLog", &debugLog},
                                          {"shortcut", &shortcut},     {"assistant", &assistant}, {"learned", &learned},     {"decider", &decider},
                                          {"binds", &binds},           {"speedReport", &speedReport}};
    for (auto object = shown.cbegin(); object != shown.cend(); ++object)
        engine.rootContext()->setContextProperty(object.key(), object.value());
    QObject::connect(&hyprland, &Hyprland::happened, PanelWindow::setUp(&engine), &PanelWindow::happened);
    Aside aside(&hyprland);
    QObject::connect(&hyprland, &Hyprland::happened, &aside, &Aside::happened);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    QObject::connect(&cli, &Cli::received, &assistant, [&](const Cli::Command &command) {
        if (command.name == "toggle")
            assistant.toggle();
        else if (command.name == "open")
            assistant.show();
        else if (command.name == "listen")
            assistant.listen(!assistant.listening());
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
                           {"shortcut", settings.shortcut()}, {"shortcutProblem", shortcut.problem()}, {"awaited", assistant.awaited()},
                           {"debugLog", debugLog.isOn() ? debugLog.place() : QString()}};
    });
    cli.setDebug([&](const QString &wish) {
        if (wish == "on" || wish == "off")
            settings.setDebug(wish == "on");
        if (wish == "mark")
            debugLog.mark();
        return QJsonObject{{"on", debugLog.isOn()}, {"path", debugLog.path()}, {"problem", debugLog.problem()}};
    });

    // The icon in the bar. How loud it is changes 25 times a second, which is
    // more than an icon can show.
    cli.setWatched([&] {
        return QJsonObject{{"state", assistant.state()}, {"listening", assistant.listening()}, {"speaking", voice.speaking()},
                           {"talking", speaker.speaking()}, {"obstacle", voice.obstacle()}, {"nameFirst", assistant.nameFirst()}, {"debug", debugLog.isOn()}, {"level", qRound(voice.level() * 8) / 8.0}};
    });
    QObject::connect(&assistant, &Assistant::stateChanged, &cli, &Cli::tellWatchers);
    QObject::connect(&assistant, &Assistant::listeningChanged, &cli, &Cli::tellWatchers);
    QObject::connect(&voice, &Voice::speakingChanged, &cli, &Cli::tellWatchers);
    QObject::connect(&voice, &Voice::levelChanged, &cli, &Cli::tellWatchers);
    QObject::connect(&voice, &Voice::obstacleChanged, &cli, &Cli::tellWatchers);
    QObject::connect(&speaker, &Speaker::speakingChanged, &cli, &Cli::tellWatchers);
    QObject::connect(&debugLog, &DebugLog::changed, &cli, &Cli::tellWatchers);
    QObject::connect(&cli, &Cli::watchersChanged, &assistant, [&] { assistant.setIndicated(cli.watchers() > 0); });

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

    // Whoever wants to be listened to right away may have to wait for this.
    providers.refresh();
    if (arguments.value(1) == "settings")
        emit assistant.settingsRequested();
    else if (arguments.value(1) == "listen")
        assistant.listen(true);
    // Whoever has an AI already knows what this is.
    else if (!Cli::startsHidden(arguments) && (settings.introduced() || !settings.provider().isEmpty()))
        assistant.show();
    else {
        QObject *main = engine.rootObjects().constFirst();
        if (!Cli::startsHidden(arguments))
            QMetaObject::invokeMethod(main, "openWelcome"); // As UiTests does it.
        if (auto *panel = main->property("panel").value<QObject *>())
            QMetaObject::invokeMethod(panel, "warmUp");
        if (startedAgain)
            assistant.saysItStartedAgain();
    }
    return app.exec();
}

} // namespace

int main(int argc, char *argv[]) {
    const int code = run(argc, argv);
    if (code == again)
        Graphics::startAgain(argv[0]);
    return code;
}
