// Talks to the real Codex through the engine, and says how long each part
// took. Every request costs some of the ChatGPT plan's allowance.
//
//   codex_probe                       who is signed in, and the models
//   codex_probe -p shot.png "Click New" "What did you do?"
//
// The model gets one made-up tool, and the picture again as its answer:
// nothing is pressed anywhere.
#include "codexengine.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QTimer>
#include <cstdio>

namespace {

QJsonObject property(const char *type, const char *description) {
    return {{"type", type}, {"description", description}};
}

QJsonArray tools() {
    const QJsonObject properties{{"say", property("string", "What you do now, in at most 8 words.")},
                                 {"action", property("string", "click, type, key or scroll")},
                                 {"x", property("number", "Pixels from the left of the picture.")},
                                 {"y", property("number", "Pixels from the top of the picture.")},
                                 {"text", property("string", "What to type, or the key to press.")}};
    return {QJsonObject{{"name", "act"},
                        {"description", "Does one thing on the desktop and gives a new picture of it."},
                        {"parameters", QJsonObject{{"type", "object"}, {"properties", properties},
                                                   {"required", QJsonArray{"say", "action"}}}}}};
}

void look(const QString &program) {
    auto *timer = new QElapsedTimer;
    timer->start();
    CodexEngine::account(program, qApp, [=](bool installed, bool signedIn, const QString &plan) {
        std::printf("%5lld ms  installed %d, signed in %d, plan %s\n", timer->restart(), installed, signedIn,
                    qPrintable(plan));
        CodexEngine::models(program, qApp, [=](const QList<CodexEngine::Model> &models) {
            std::printf("%5lld ms  %lld models\n", timer->elapsed(), models.size());
            for (const CodexEngine::Model &model : models)
                std::printf("          %s%s  %s%s  %s\n", qPrintable(model.id), model.isDefault ? " *" : "",
                            qPrintable(model.name), model.pictures ? "" : " (no pictures)", qPrintable(model.note));
            QCoreApplication::quit();
        });
    });
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addOptions({{{"c", "codex"}, "The program.", "program", "codex"},
                       {{"m", "model"}, "The model.", "model", "gpt-6-luna"},
                       {{"f", "fast"}, "Use fast mode, which takes more of the plan."},
                       {{"p", "picture"}, "A PNG to send along.", "file"},
                       {{"i", "interrupt"}, "Interrupt the first request after so long.", "ms"}});
    parser.addHelpOption();
    parser.process(app);
    QStringList requests = parser.positionalArguments();
    if (requests.isEmpty()) {
        look(parser.value("codex"));
        return app.exec();
    }

    QList<Engine::Picture> pictures;
    if (QFile file(parser.value("picture")); parser.isSet("picture") && file.open(QIODevice::ReadOnly))
        pictures.append({file.readAll(), "image/png"});

    CodexEngine engine({parser.value("codex"), parser.value("model"), parser.isSet("fast")});
    engine.setUp("You help with a desktop. You see a picture of it. Use the act tool to do what the user asks, and "
                 "answer in one short sentence when it is done.",
                 tools());
    QElapsedTimer timer;
    timer.start();
    bool first = true;
    const std::function<void()> next = [&] {
        if (requests.isEmpty())
            return app.quit();
        std::printf("\n> %s\n", qPrintable(requests.constFirst()));
        timer.restart();
        engine.send({requests.takeFirst(), pictures});
        if (std::exchange(first, false) && parser.isSet("interrupt"))
            QTimer::singleShot(parser.value("interrupt").toInt(), &engine, [&] {
                engine.interrupt();
                std::printf("%5lld ms  interrupted\n", timer.elapsed());
                next();
            });
    };
    QObject::connect(&engine, &CodexEngine::ready, &app, [&] {
        std::printf("%5lld ms  ready\n", timer.elapsed());
        next();
    });
    QObject::connect(&engine, &CodexEngine::tokensUsed, &app, [](int input, int cached, int output) {
        std::printf("          tokens: %d in (%d of them cached), %d out\n", input, cached, output);
    });
    QObject::connect(&engine, &Engine::toolCall, &app, [&](const QString &id, const QString &name,
                                                           const QJsonObject &arguments) {
        std::printf("%5lld ms  %s %s\n", timer.restart(), qPrintable(name),
                    QJsonDocument(arguments).toJson(QJsonDocument::Compact).constData());
        engine.answerTool(id, {"Done. This is how it looks now; the page doesn't show changes.", pictures}, true);
    });
    QObject::connect(&engine, &Engine::turnFinished, &app, [&](const QString &text) {
        std::printf("%5lld ms  answer: %s\n", timer.elapsed(), qPrintable(text));
        next();
    });
    QObject::connect(&engine, &Engine::failed, &app, [&](Engine::Problem problem, const QString &message) {
        std::printf("%5lld ms  problem %d: %s\n", timer.elapsed(), int(problem), qPrintable(message));
        next();
    });
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    engine.warmUp();
    return app.exec();
}
