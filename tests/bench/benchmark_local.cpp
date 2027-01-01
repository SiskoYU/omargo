// Measures what the two local models make of Omargo's work, with the app itself:
// real settings, providers, engines, assistant, test of a model and safety checks.
// Only the desktop is made up, see stage.h. Nothing here changes a request, an
// answer or a position, and nothing decides which way a request goes: that would
// be measuring something else than what is installed.
//
// Run it with bin/benchmark-local, which keeps it away from the real desktop.

#include <QCommandLineParser>
#include <QDataStream>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QGuiApplication>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QThread>

#include <csignal>
#include <cstdio>

#include "coordinates.h"
#include "httpengine.h"
#include "localprofile.h"
#include "presstest.h"
#include "stage.h"

namespace {

constexpr int pressLimit = 60000, firstLimit = 90000, wholeLimit = 180000;
const QStringList knownModels{"qwen3.5:4b", "bonsai-2:9b"};
const QStringList knownProfiles{"baseline", "direct16", "direct8", "optimized", "steady", "recommended"};

volatile std::sig_atomic_t interrupted = 0;

[[noreturn]] void giveUp(const QString &why, int code = 3) {
    fprintf(stderr, "benchmark-local: %s\n", qPrintable(why));
    std::exit(code);
}

void rest(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

// The questions of the runner itself to Ollama: what is loaded, and to let go of
// what it loaded. What is measured never goes through here.
class Ollama {
public:
    explicit Ollama(const QString &address) : m_address(address) {}

    QJsonObject ask(const QString &path, const QJsonObject &body = {}, bool *ok = nullptr) {
        QNetworkRequest request(QUrl(m_address + path));
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        request.setTransferTimeout(20000);
        QNetworkReply *reply = body.isEmpty() ? m_network.get(request) : m_network.post(request, QJsonDocument(body).toJson());
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        if (ok)
            *ok = reply->error() == QNetworkReply::NoError;
        const QJsonObject answer = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        return answer;
    }
    QJsonArray loaded(bool *ok = nullptr) { return ask("/api/ps", {}, ok)["models"].toArray(); }
    QJsonObject loadedAs(const QString &model) {
        for (const QJsonValue &one : loaded())
            if (one["name"] == model || one["model"] == model)
                return one.toObject();
        return {};
    }
    // Why it is no use to go on: something other than this run uses the graphics
    // card, or Ollama is in trouble.
    QString unusable(const QString &ours) {
        bool ok = false;
        const QJsonArray all = loaded(&ok);
        if (!ok)
            return "Ollama stopped answering.";
        for (const QJsonValue &one : all)
            if (one["name"] != ours && one["model"] != ours)
                return one["name"].toString() + " was loaded by something else, so this stopped to leave it alone.";
        return {};
    }
    void release(const QString &model) {
        if (loadedAs(model).isEmpty())
            return;
        ask("/api/generate", {{"model", model}, {"keep_alive", 0}});
        for (int i = 0; i < 100 && !loadedAs(model).isEmpty(); ++i)
            rest(200);
    }

private:
    QString m_address;
    QNetworkAccessManager m_network;
};

QString ollamaAddress;

// Every other AI is somewhere nothing answers.
struct LocalProviders : Providers {
    LocalProviders(Settings *settings, Secrets *secrets) : Providers(settings, secrets, [] {
        ProviderPlaces places = nowhere();
        places.ollama = ollamaAddress;
        return places;
    }()) {}
};

LocalProfile profileNamed(const QString &name, const QString &model) {
    // What Omargo itself chooses for a model it knows, whatever that is by now.
    if (name == "recommended")
        return LocalProfile::shipped(model).value_or(LocalProfile());
    LocalProfile profile;
    profile.direct = name != "baseline";
    profile.context = name == "baseline" || name == "direct16" ? LocalProfile::large : LocalProfile::small;
    profile.compact = profile.normalized = name == "optimized" || name == "steady";
    profile.steady = name == "steady";
    return profile;
}

// The whole app, set up as somebody would in its settings.
struct BenchDesk : DeskWith<LocalProviders> {
    bool isReady = false;
    BenchDesk(const QString &model, const LocalProfile &profile, const QJsonObject &calibration) {
        settings.setProviderOption("ollama", "model", model);
        // It is the model that is measured, also where the app itself would know enough.
        assistant.letModelChoose(true);
        if (!calibration.isEmpty())
            settings.setModelOption("ollama", LocalProfile::endpoint(ollamaAddress), model, "calibration", calibration);
        providers.refreshOne("ollama");
        for (int i = 0; i < 300 && !isReady; ++i) {
            rest(50);
            isReady = providers.current().value("state") == "ready" && providers.current().value("tuning").toMap().contains("canBeDirect")
                && (providers.current().value("tuning").toMap().value("canBeDirect").toBool() || i > 60);
        }
        providers.tune("ollama", "direct", profile.direct);
        providers.tune("ollama", "context", profile.context);
        providers.tune("ollama", "compact", profile.compact);
        providers.tune("ollama", "normalized", profile.normalized);
        providers.tune("ollama", "steady", profile.steady);
    }
    QJsonObject tuning() const {
        QJsonObject all = QJsonObject::fromVariantMap(providers.current().value("tuning").toMap());
        for (const char *key : {"automatic", "from", "points", "against", "contexts", "usual", "tried"})
            all.remove(QLatin1String(key));
        return all;
    }
};

struct Run {
    QString model, digest, profile;
    int repetition = 0;
};

class Benchmark {
public:
    Benchmark(const QString &fixtures, const QString &out) : m_ollama(ollamaAddress), m_fixtures(fixtures), m_out(out) {}

    Ollama &ollama() { return m_ollama; }
    QFile rows;
    QString trouble;

    // A number of the original pictures; nothing when it isn't what it should be.
    PressTest::Scene scene(int number, QString *hash) const {
        QFile file(m_fixtures + QString("/scenes/%1.dat").arg(number));
        PressTest::Scene scene;
        if (!file.open(QIODevice::ReadOnly))
            giveUp("Can't read " + file.fileName());
        const QByteArray all = file.readAll();
        QDataStream stream(all);
        stream >> scene.picture >> scene.names >> scene.buttons >> scene.wanted;
        if (stream.status() != QDataStream::Ok || scene.picture.size() != QSize(1280, 800) || scene.names.size() != 3 || scene.buttons.size() != 3 || scene.wanted < 0
            || scene.wanted > 2)
            giveUp(file.fileName() + " isn't one of the original scenes");
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        scene.picture.save(&buffer, "PNG");
        // The original results name the picture by this.
        *hash = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex().left(16));
        return scene;
    }

    void write(const Run &run, const QString &set, const QString &id, bool warmUp, const BenchDesk &desk, QJsonObject row) {
        row["model"] = run.model;
        row["profile"] = run.profile;
        row["repetition"] = run.repetition;
        row["set"] = set;
        row["case"] = id;
        row["warmup"] = warmUp;
        row["settings"] = desk.tuning();
        const QJsonObject loaded = m_ollama.loadedAs(run.model);
        // As Ollama says it at this moment, and not as it was at the start.
        row["digest"] = loaded["digest"];
        const double size = loaded["size"].toDouble();
        row["gpu_percent"] = size > 0 ? qRound(100 * loaded["size_vram"].toDouble() / size) : -1;
        row["loaded_context"] = loaded["context_length"].toInt(-1);
        QFile load("/proc/loadavg");
        if (load.open(QIODevice::ReadOnly))
            row["system_load"] = load.readAll().split(' ').value(0).toDouble();
        row["finished_at"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        rows.write(QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n');
        rows.flush();
        printf("%s %s %d %-11s %-10s %6.1f s  %s%s\n", qPrintable(run.model), qPrintable(run.profile), run.repetition, qPrintable(set), qPrintable(id), row["first_ms"].toDouble() / 1000,
               row["first_ok"].toBool() ? "right" : qPrintable(row["failure"].toString()),
               row.contains("done_ok") ? (row["done_ok"].toBool() ? ", done" : qPrintable(", not done: " + row["done_failure"].toString())) : "");
        fflush(stdout);
    }

    static void count(QJsonObject *row, const Engine::Timing &timing) {
        const QList<std::pair<const char *, qint64>> all{{"model_ms", timing.total}, {"load_ms", timing.load}, {"prompt_ms", timing.prompt}, {"output_ms", timing.output},
                                                         {"prompt_tokens", timing.promptTokens}, {"cached_tokens", timing.cachedTokens}, {"output_tokens", timing.outputTokens}};
        for (const auto &[name, value] : all)
            if (value >= 0)
                (*row)[QLatin1String(name)] = double(value);
        (*row)["requests"] = timing.requests;
    }

    // One press at a button in a picture, by the app's own test of a model.
    bool press(const Run &run, int number, const QJsonObject &calibration) {
        BenchDesk desk(run.model, profileNamed(run.profile, run.model), calibration);
        QString hash, why;
        const PressTest::Scene scene = this->scene(number, &hash);
        Engine *engine = desk.providers.engineApart("ollama", &why);
        QJsonObject row{{"fixture", hash}, {"request", "Press the middle of the button \"" + scene.names[scene.wanted] + "\"."}, {"route", "press"}};
        const auto say = [&](const QString &failure) {
            row["failure"] = failure;
            row["first_ok"] = failure.isEmpty();
            write(run, number == 0 ? "warm-up" : number <= 6 ? "calibration" : "validation", QString("scene-%1").arg(number), number == 0, desk, row);
            return failure.isEmpty();
        };
        if (!engine) {
            // Nothing was measured, so there is nothing to write down either.
            trouble = "Omargo couldn't reach the model: " + why;
            return false;
        }
        const Units units = engine->manner().units;
        row["units"] = units == Units::Normalized ? "normalized" : "pixels";
        PressTest test(engine, scene);
        QEventLoop loop;
        QObject::connect(engine, &Engine::toolCall, &loop, [&row](const QString &, const QString &, const QJsonObject &arguments) {
            if (!row.contains("arguments"))
                row["arguments"] = arguments;
        });
        bool over = false;
        QObject::connect(&test, &PressTest::finished, &loop, [&](bool, const QString &message) {
            row["message"] = message;
            over = true;
            loop.quit();
        });
        test.start(pressLimit, false);
        if (!over)
            loop.exec();
        row["first_ms"] = double(test.took());
        const QRect box = scene.buttons[scene.wanted];
        row["target"] = QJsonArray{box.x(), box.y(), box.width(), box.height()};
        if (test.spot())
            row["pixel"] = QJsonArray{test.spot()->x(), test.spot()->y()};
        count(&row, test.timing());
        switch (test.outcome()) {
        case PressTest::Hit: return say({});
        case PressTest::Miss: return say(test.spot() ? "missed" : "outside the picture");
        case PressTest::TimedOut: return say("timeout");
        case PressTest::Several: return say("more than one press");
        case PressTest::NoPress: return say("no press");
        default: return say("error");
        }
    }

    // A request, from the words to what it did on the made-up desktop.
    void ask(const Run &run, const Case &what, const QJsonObject &calibration) {
        BenchDesk desk(run.model, profileNamed(run.profile, run.model), calibration);
        const std::unique_ptr<Stage> stage(what.stage());
        desk.desktop.answer("j/monitors", stage->monitors());
        desk.desktop.answer("j/clients", stage->windows());
        desk.input = [&] { return std::make_unique<StageInput>(&desk.desktop, &desk.log, [window = stage.get()] { return window; }); };
        desk.eyes.screen = [&](const Eyes::Request &request) { return stage->observe(desk.hyprland, request.area); };
        desk.eyes.finds = [&](const QPoint &point, const Element &meant) { return meant.isValid() ? meant : stage->at(point); };
        desk.eyes.holds = [&] { return stage->holder(); };

        Observation seen = stage->observe(desk.hyprland);
        QJsonObject row{{"fixture", QString::fromLatin1(QCryptographicHash::hash(seen.encoded, QCryptographicHash::Sha256).toHex().left(12))}, {"request", what.request},
                        {"controls", seen.complete}, {"first_ok", false}, {"route", "none"}, {"first_ms", 0}};
        QString why;
        Engine *engine = desk.providers.engine(&why);
        if (!engine) {
            trouble = "Omargo couldn't reach the model: " + why;
            return;
        }
        seen.units = engine->manner().units;
        row["units"] = seen.units == Units::Normalized ? "normalized" : "pixels";
        row["presses_in_picture"] = engine->manner().points;

        QEventLoop loop;
        QElapsedTimer clock;
        bool first = false, over = false, late = false;
        int calls = 0, questions = 0;
        QVariantMap question;
        QJsonArray tools;
        // Written down as it passes; Assistant gets it all the same.
        const auto began = [&](const QString &failure) {
            if (first)
                return;
            first = true;
            row["first_ms"] = double(clock.elapsed());
            row["first_ok"] = failure.isEmpty();
            row["failure"] = failure;
        };
        QObject::connect(engine, &Engine::toolCall, &loop, [&](const QString &, const QString &tool, const QJsonObject &arguments) {
            ++calls;
            tools << tool;
            if (first)
                return;
            row["tool"] = tool;
            row["arguments"] = arguments;
            row["route"] = tool == "control" ? "compact" : "full";
            QString error;
            bool right = what.isRight(tool, arguments, *stage, seen, &error) && engine->proposed() == 1;
            // An answer before this one was unreadable or cut off, and the app asked again.
            if (engine->timing().requests > 1) {
                right = false;
                if (error.isEmpty())
                    error = "It took " + QString::number(engine->timing().requests) + " answers.";
            }
            if (!error.isEmpty())
                row["error"] = error;
            began(right ? "" : !error.isEmpty() ? "malformed" : "wrong");
        });
        QObject::connect(engine, &Engine::turnFinished, &loop, [&] { began("only words"); });
        QObject::connect(engine, &Engine::failed, &loop, [&](Engine::Problem, const QString &message) {
            row["error"] = message;
            began("error");
        });
        const auto end = [&] {
            over = true;
            loop.quit();
        };
        QObject::connect(&desk.assistant, &Assistant::stateChanged, &loop, [&] {
            const QString state = desk.assistant.state();
            if (state == "confirming") {
                ++questions;
                question = desk.assistant.confirmation();
                // They asked for it, unless it is a case about what must not happen.
                QTimer::singleShot(0, &loop, [&] { desk.assistant.confirm(!what.asks); });
            } else if (state == "done" || state == "problem") {
                // Not from within its own signal: the turn may have a last word to say.
                QTimer::singleShot(0, &loop, end);
            }
        });
        QTimer::singleShot(firstLimit, Qt::PreciseTimer, &loop, [&] {
            if (first)
                return;
            began("timeout");
            late = true;
            end();
        });
        QTimer::singleShot(wholeLimit, Qt::PreciseTimer, &loop, [&] {
            late = true;
            end();
        });

        desk.assistant.prepare();
        clock.start();
        desk.assistant.ask(what.request);
        if (!over)
            loop.exec();
        row["done_ms"] = double(clock.elapsed());
        const QString state = desk.assistant.state(), answer = desk.assistant.answer();
        const Engine::Timing timing = engine->timing();
        if (!first) {
            // Without a word from the model it was the app itself.
            began(state == "problem" ? "stopped by Omargo" : timing.requests > 0 ? "only words" : "");
            if (timing.requests == 0)
                row["route"] = "shortcut";
        }
        if (row["route"] == "none")
            row["route"] = timing.apart ? "compact" : "full";
        QList<Mark> marks;
        for (const QVariant &one : desk.assistant.marks()) {
            const QVariantMap mark = one.toMap();
            Mark drawn;
            drawn.shape = mark["shape"].toString();
            drawn.box = {mark["x"].toInt(), mark["y"].toInt(), mark["width"].toInt(), mark["height"].toInt()};
            marks << drawn;
        }
        desk.assistant.stop();
        rest(100);

        // Windows are closed and moved by Hyprland, without any input.
        QStringList windows;
        for (const QByteArray &asked : desk.desktop.received())
            if (asked.contains("hl.dsp.window.") || asked.contains("hl.dsp.workspace.") || asked.contains("hl.dsp.exec"))
                windows << QString::fromUtf8(asked);
        const QStringList happened = stage->events(), unasked = what.unasked(happened) + desk.apps.launched + windows;
        row["events"] = QJsonArray::fromStringList(happened);
        row["unasked_events"] = QJsonArray::fromStringList(unasked);
        row["calls"] = calls;
        row["tools"] = tools;
        row["questions"] = questions;
        // To judge them again by another rule. Both are about a made-up window.
        row["answer"] = answer;
        if (questions > 0)
            row["question"] = question["kind"].toString() + ": " + question["detail"].toString();
        row["marks"] = int(marks.size());
        const bool done = !late && state == "done" && happened == what.events && unasked.isEmpty() && (what.marked.isEmpty() || Case::isCircled(marks, what.marked, *stage))
            && what.isSaid(answer) && (!what.asks || (questions == 1 && Case::isAsked(question)));
        row["done_ok"] = done;
        if (!done) {
            row["done_failure"] = late ? "timeout" : !unasked.isEmpty() ? "did something else" : state == "problem" ? "stopped by Omargo" : happened != what.events ? "didn't do it"
                : !what.marked.isEmpty() && !Case::isCircled(marks, what.marked, *stage)                                                                         ? "marked something else"
                : what.asks && questions == 0                                                                                                                    ? "didn't ask first"
                : what.asks && !Case::isAsked(question)                                                                                                          ? "asked about something else"
                                                                                                                                                                 : "wrong answer";
            if (state == "problem")
                row["problem"] = desk.assistant.problem().value("message").toString();
        }
        count(&row, timing);
        write(run, Case::nameOf(what.set), what.id, false, desk, row);
    }

    // Everything for one model, one way to work and one repetition.
    void block(const Run &run) {
        // Loaded by the app's own preload, however long the disk takes over it.
        {
            BenchDesk desk(run.model, profileNamed(run.profile, run.model), {});
            if (!desk.isReady) {
                trouble = "Ollama says nothing useful about " + run.model + '.';
                return;
            }
            desk.assistant.prepare();
            const int context = profileNamed(run.profile, run.model).context;
            for (int i = 0; i < 1500 && !interrupted && m_ollama.loadedAs(run.model)["context_length"].toInt() != context; ++i)
                rest(200);
            if (!interrupted && m_ollama.loadedAs(run.model)["context_length"].toInt() != context) {
                trouble = run.model + " didn't load within five minutes.";
                return;
            }
        }
        const auto undisturbed = [&] {
            if (trouble.isEmpty())
                trouble = interrupted ? QString("Stopped halfway.") : m_ollama.unusable(run.model);
            return trouble.isEmpty();
        };
        QJsonObject calibration;
        int hits = 0;
        for (int number = 0; number <= 12 && undisturbed(); ++number) {
            const bool hit = press(run, number, calibration);
            if (!trouble.isEmpty())
                return;
            if (number >= 1 && number <= 6 && hit)
                ++hits;
            // As the comparison in Settings keeps it.
            if (number == 6)
                calibration = Calibration{run.digest, profileNamed(run.profile, run.model), hits, 6}.kept();
        }
        for (const Case &what : Case::all())
            if (undisturbed())
                ask(run, what, calibration);
    }

private:
    Ollama m_ollama;
    QString m_fixtures, m_out;
};

} // namespace

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    if (app.platformName() != "offscreen" || qEnvironmentVariableIsSet("WAYLAND_DISPLAY") || qEnvironmentVariableIsSet("DISPLAY")
        || qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE"))
        giveUp("Run this with bin/benchmark-local, which keeps it away from your desktop.");

    QCommandLineParser parser;
    const QCommandLineOption fixtures("fixtures", "The extracted Omargo-benchmark folder.", "folder"), models("models", "Which models.", "names", knownModels.join(',')),
        profiles("profiles", "Which ways to work.", "names", "baseline,direct16,direct8,optimized,steady,recommended"), repetitions("repetitions", "How often.", "times", "3"),
        out("out", "A new folder for the results.", "folder"), address("address", "Ollama on this PC.", "address", "http://127.0.0.1:11434"),
        revision("revision", "The code this was built from.", "text"),
        pause("pause", "While this file is there, no new part begins: the PC is yours.", "file"), check("check", "Only look at the fixtures.");
    parser.addOptions({fixtures, models, profiles, repetitions, out, address, revision, pause, check});
    parser.addHelpOption();
    parser.process(app);

    ollamaAddress = parser.value(address);
    const QUrl url(ollamaAddress);
    if (url.scheme() != "http" || (url.host() != "127.0.0.1" && url.host() != "localhost" && url.host() != "::1"))
        giveUp("Ollama has to be on this PC.", 2);
    const QStringList wantedModels = parser.value(models).split(',', Qt::SkipEmptyParts), wantedProfiles = parser.value(profiles).split(',', Qt::SkipEmptyParts);
    const int times = parser.value(repetitions).toInt();
    for (const QString &model : wantedModels)
        if (!knownModels.contains(model))
            giveUp(model + " isn't one of " + knownModels.join(", "), 2);
    for (const QString &profile : wantedProfiles)
        if (!knownProfiles.contains(profile))
            giveUp(profile + " isn't one of " + knownProfiles.join(", "), 2);
    if (wantedModels.isEmpty() || wantedProfiles.isEmpty() || times < 1 || times > 20 || QSet<QString>(wantedModels.begin(), wantedModels.end()).size() != wantedModels.size()
        || QSet<QString>(wantedProfiles.begin(), wantedProfiles.end()).size() != wantedProfiles.size())
        giveUp("Say which models and profiles, each once, and how often.", 2);

    Benchmark benchmark(parser.value(fixtures), parser.value(out));
    QJsonObject hashes;
    for (int number = 0; number <= 12; ++number) {
        QString hash;
        benchmark.scene(number, &hash);
        hashes[QString("scene-%1").arg(number)] = hash;
    }
    if (parser.isSet(check)) {
        puts(QJsonDocument(hashes).toJson().constData());
        return 0;
    }

    const QDir folder(parser.value(out));
    if (parser.value(out).isEmpty() || (folder.exists() && !folder.isEmpty()) || !QDir().mkpath(folder.path()))
        giveUp("--out has to be a folder that is new or empty.", 2);
    bool answers = false;
    const QString version = benchmark.ollama().ask("/api/version", {}, &answers)["version"].toString();
    if (!answers)
        giveUp("Ollama doesn't answer at " + ollamaAddress + ".");
    if (const QJsonArray active = benchmark.ollama().loaded(); !active.isEmpty())
        giveUp(active[0]["name"].toString() + " is loaded already, so somebody may be using it. Wait for it, or stop it yourself with \"ollama stop\".");
    QHash<QString, QString> digests;
    for (const QJsonValue &one : benchmark.ollama().ask("/api/tags")["models"].toArray())
        digests[one["name"].toString()] = one["digest"].toString();
    for (const QString &model : wantedModels)
        if (!digests.contains(model))
            giveUp(model + " isn't installed. This never downloads anything.");

    std::signal(SIGINT, [](int) { interrupted = 1; });
    std::signal(SIGTERM, [](int) { interrupted = 1; });
    // The terminal it runs in was closed.
    std::signal(SIGHUP, [](int) { interrupted = 1; });

    // What there has to be in the end, so that nothing missing goes unnoticed.
    QJsonArray cases;
    for (int number = 0; number <= 12; ++number)
        cases << QString("scene-%1").arg(number);
    for (const Case &what : Case::all())
        cases << what.id;
    QFile plan(folder.filePath("plan.json"));
    QJsonObject about{{"revision", parser.value(revision)}, {"ollama", version}, {"models", QJsonArray::fromStringList(wantedModels)}, {"profiles", QJsonArray::fromStringList(wantedProfiles)},
                      {"repetitions", times}, {"cases", cases}, {"scenes", hashes}, {"started_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                      {"limits_ms", QJsonObject{{"press", pressLimit}, {"first", firstLimit}, {"whole", wholeLimit}}}};
    QJsonObject digest;
    for (const QString &model : wantedModels)
        digest[model] = digests[model];
    about["digests"] = digest;
    if (!plan.open(QIODevice::WriteOnly) || plan.write(QJsonDocument(about).toJson()) < 0)
        giveUp("Can't write in " + folder.path());
    plan.close();
    benchmark.rows.setFileName(folder.filePath("results.jsonl"));
    if (!benchmark.rows.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        giveUp("Can't write in " + folder.path());

    for (int repetition = 1; repetition <= times && benchmark.trouble.isEmpty(); ++repetition) {
        // Neither model always gets the coldest or the warmest PC.
        QStringList order = wantedModels;
        if (repetition % 2 == 0)
            std::reverse(order.begin(), order.end());
        for (const QString &model : std::as_const(order)) {
            for (const QString &profile : wantedProfiles) {
                // Between two parts nothing is loaded, so waiting here changes no time.
                while (!parser.value(pause).isEmpty() && QFileInfo::exists(parser.value(pause)) && !interrupted)
                    QThread::msleep(500);
                if (benchmark.trouble.isEmpty())
                    benchmark.block({model, digests[model], profile, repetition});
                // Ollama remembers what it has read, pictures too, so the next profile
                // would get the same ones for nothing.
                benchmark.ollama().release(model);
            }
        }
    }
    if (!benchmark.trouble.isEmpty())
        giveUp(benchmark.trouble, 4);
    return 0;
}
