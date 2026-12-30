// What a local model makes of requests of your own, with the app itself on a made-up
// desktop: every call it makes as it wrote it, what it was told, and what happened.
// Nothing is judged or kept. Run it with bin/try-local.

#include <QCommandLineParser>
#include <QEventLoop>
#include <QGuiApplication>
#include <QNetworkProxy>

#include <atomic>
#include <cstdio>
#include <utility>

#include "localprofile.h"
#include "stage.h"

namespace {

QString address;

struct LocalProviders : Providers {
    LocalProviders(Settings *settings, Secrets *secrets) : Providers(settings, secrets, [] {
        ProviderPlaces places = nowhere();
        places.ollama = address;
        return places;
    }()) {}
};

// What opens, whatever was asked for.
Stage::Look videos() {
    return {"youtube", "YouTube", "Videos for you", {"Home", "Shorts", "Subscriptions", "Search", "Cat plays the piano", "Lo-fi music mix", "How to bake bread"}, 3,
            {"#d8a8b0", "#a8b8d8", "#d8c8a0"},
            {{"Home", "Videos for you"}, {"Shorts", "Short videos"}, {"Subscriptions", "Nothing new"}, {"Cat plays the piano", "Playing: Cat plays the piano"},
             {"Lo-fi music mix", "Playing: Lo-fi music mix"}, {"How to bake bread", "Playing: How to bake bread"}}};
}

void rest(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

void say(const QString &text) {
    puts(qPrintable(text));
    fflush(stdout);
}

} // namespace

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    if (app.platformName() != "offscreen" || qEnvironmentVariableIsSet("WAYLAND_DISPLAY") || qEnvironmentVariableIsSet("DISPLAY") || qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE")) {
        fputs("Run this with bin/try-local, which keeps it away from your desktop.\n", stderr);
        return 2;
    }
    QCommandLineParser parser;
    const QCommandLineOption model("model", "Which model.", "name", "qwen3.5:4b"), where("address", "Ollama on this PC.", "address", "http://127.0.0.1:11434"), empty("empty", "Without a window."),
        usual("usual", "With the settings any model gets."), asUsed("as-used", "Without the model where the app does without it. Otherwise it is asked every time."), context("context", "Room for so many tokens.", "tokens"),
        desktop("desktop", "What Hyprland says to a question, from a file: j/binds=binds.json. A shortcut in it is never pressed.", "question=file");
    parser.addOptions({model, where, empty, usual, asUsed, context, desktop});
    parser.addPositionalArgument("requests", "What to ask, one after the other.");
    parser.addHelpOption();
    parser.process(app);
    address = parser.value(where);
    const QUrl url(address);
    if (url.scheme() != "http" || (url.host() != "127.0.0.1" && url.host() != "localhost" && url.host() != "::1")) {
        fputs("Ollama has to be on this PC.\n", stderr);
        return 2;
    }

    for (const QString &request : parser.positionalArguments()) {
        say("\n=== " + request);
        Stage before(Stage::gallery(), true, false), after(videos(), true, false);
        // The mouse is moved in a thread of its own.
        std::atomic<Stage *> stage = &before;
        QByteArray last;
        DeskWith<LocalProviders> desk;
        desk.settings.setProviderOption("ollama", "model", parser.value(model));
        desk.assistant.letModelChoose(!parser.isSet(asUsed));
        for (const char *app : {"YouTube", "Firefox", "Pinta", "Files"})
            desk.install(app);
        desk.records();
        desk.desktop.answer("j/binds", someBinds);
        desk.desktop.answer("j/monitors", stage.load()->monitors());
        desk.desktop.answer("j/clients", parser.isSet(empty) ? QByteArray("[]") : stage.load()->windows());
        for (const QString &one : parser.values(desktop)) {
            QFile file(one.section('=', 1));
            if (!file.open(QIODevice::ReadOnly)) {
                say("Can't read " + file.fileName());
                return 2;
            }
            desk.desktop.answer(one.section('=', 0, 0).toLatin1(), file.readAll());
        }
        desk.input = [&] { return std::make_unique<StageInput>(&desk.desktop, &desk.log, [&] { return stage.load(); }); };
        desk.eyes.screen = [&](const Eyes::Request &asked) {
            Observation seen = stage.load()->observe(desk.hyprland, asked.area);
            if (parser.isSet(empty) && stage == &before)
                seen.elements.clear();
            seen.changed = std::exchange(last, seen.encoded) != seen.encoded;
            return seen;
        };
        desk.eyes.finds = [&](const QPoint &point, const Element &meant) { return meant.isValid() ? meant : stage.load()->at(point); };
        desk.eyes.holds = [&] { return stage.load()->holder(); };
        LocalProfile profile = parser.isSet(usual) ? LocalProfile() : LocalProfile::shipped(parser.value(model)).value_or(LocalProfile());
        if (parser.isSet(context))
            profile.context = parser.value(context).toInt();
        desk.providers.refreshOne("ollama");
        for (int i = 0; i < 100 && desk.providers.current().value("state") != "ready"; ++i)
            rest(50);
        rest(500);
        desk.providers.tune("ollama", "direct", profile.direct);
        desk.providers.tune("ollama", "context", profile.context);
        desk.providers.tune("ollama", "compact", profile.compact);
        desk.providers.tune("ollama", "normalized", profile.normalized);
        desk.providers.tune("ollama", "steady", profile.steady);
        QString why;
        Engine *engine = desk.providers.engine(&why);
        if (!engine) {
            say("No model: " + why);
            return 1;
        }
        QEventLoop loop;
        QElapsedTimer clock;
        int calls = 0;
        const auto at = [&] { return QString("%1 s  ").arg(clock.elapsed() / 1000.0, 5, 'f', 1); };
        QObject::connect(engine, &Engine::toolCall, &loop, [&](const QString &, const QString &tool, const QJsonObject &arguments) {
            say(at() + tool + ' ' + QJsonDocument(arguments).toJson(QJsonDocument::Compact));
            if (++calls > 12)
                QTimer::singleShot(0, &loop, &QEventLoop::quit);
        });
        QObject::connect(engine, &Engine::failed, &loop, [&](Engine::Problem, const QString &message) { say(at() + "failed: " + message); });
        QObject::connect(&desk.assistant, &Assistant::stateChanged, &loop, [&] {
            const QString state = desk.assistant.state();
            if (state == "confirming") {
                say(at() + "asks: " + desk.assistant.confirmation().value("title").toString() + ' ' + desk.assistant.confirmation().value("detail").toString());
                QTimer::singleShot(0, &loop, [&] { desk.assistant.confirm(true); });
            } else if (state == "done" || state == "problem") {
                QTimer::singleShot(0, &loop, &QEventLoop::quit);
            }
        });
        // What is opened is there a moment later, in front.
        QTimer opens;
        QObject::connect(&opens, &QTimer::timeout, &loop, [&] {
            if (stage != &before || desk.apps.launched.isEmpty())
                return;
            stage = &after;
            desk.desktop.answer("j/clients", stage.load()->windows());
            desk.desktop.tell("openwindow>>2,1,youtube,YouTube");
        });
        opens.start(300);
        QTimer::singleShot(180000, &loop, &QEventLoop::quit);
        desk.assistant.prepare();
        clock.start();
        desk.assistant.ask(request);
        if (desk.assistant.state() != "done")
            loop.exec();
        say(at() + desk.assistant.state() + ": " + desk.assistant.answer() + desk.assistant.problem().value("message").toString());
        say("        happened: " + (before.events() + after.events() + desk.apps.launched + desk.log).join(" | ") + "; listens: " + desk.settings.talking());
        desk.assistant.stop();
        rest(100);
    }
    return 0;
}
