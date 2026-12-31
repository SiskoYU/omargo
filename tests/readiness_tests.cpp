// What Omargo knows about an AI before it is at work with it, and how it sets one
// up. Nothing here leaves this PC: every server is one of the test's own.
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

#include "coordinates.h"
#include "desk.h"
#include "fakeollama.h"
#include "modeltrial.h"
#include "presstest.h"

namespace {

struct Asked {
    QString path;
    QByteArray key; // As it was sent, so with "Bearer".
    QJsonObject body;
};
struct Reply {
    int status = 200;
    QByteArray body = "{}";
};

// Says what a test has it say, and keeps what it was asked.
class Server : public QTcpServer {
public:
    std::function<Reply(const Asked &)> says;
    QList<Asked> asked;

    explicit Server(std::function<Reply(const Asked &)> says = {}) : says(std::move(says)) {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        listen(QHostAddress::LocalHost);
    }
    QString address(const QString &path = {}) const { return QString("http://127.0.0.1:%1%2").arg(serverPort()).arg(path); }
    QStringList paths() const {
        QStringList all;
        for (const Asked &one : asked)
            all << one.path;
        return all;
    }
    // The bodies of the requests for an answer.
    QList<QJsonObject> chats() const {
        QList<QJsonObject> all;
        for (const Asked &one : asked)
            if (one.path.endsWith("/chat/completions") && one.body["max_tokens"].isUndefined())
                all << one.body;
        return all;
    }

private:
    void serve(QTcpSocket *socket) {
        const QByteArray all = socket->property("read").toByteArray() + socket->readAll();
        socket->setProperty("read", all);
        const qsizetype end = all.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        Asked one;
        qsizetype size = 0;
        const QByteArrayList lines = all.left(end).split('\n');
        one.path = QString::fromUtf8(lines.first().split(' ').value(1));
        for (const QByteArray &line : lines) {
            if (line.toLower().startsWith("content-length:"))
                size = line.mid(15).trimmed().toLongLong();
            if (line.toLower().startsWith("authorization:"))
                one.key = line.mid(14).trimmed();
        }
        if (all.size() < end + 4 + size)
            return;
        socket->setProperty("read", all.mid(end + 4 + size));
        one.body = QJsonDocument::fromJson(all.mid(end + 4, size)).object();
        asked << one;
        const Reply reply = says ? says(one) : Reply{404, "{}"};
        socket->write("HTTP/1.1 " + QByteArray::number(reply.status) + " x\r\nContent-Type: " + (reply.body.startsWith("data:") ? "text/event-stream" : "application/json")
                      + "\r\nContent-Length: " + QByteArray::number(reply.body.size()) + "\r\n\r\n" + reply.body);
    }
};

QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

// An answer as every server but Ollama streams it.
Reply streamed(const QJsonObject &delta, const QString &reason) {
    const auto chunk = [](const QJsonObject &delta, const QJsonValue &reason) {
        return "data: " + json({{"choices", QJsonArray{QJsonObject{{"index", 0}, {"delta", delta}, {"finish_reason", reason}}}}}) + "\n\n";
    };
    return {200, chunk(delta, {}) + chunk({}, reason) + "data: [DONE]\n\n"};
}
Reply calls(const QString &tool, const QJsonObject &arguments) {
    return streamed({{"tool_calls", QJsonArray{QJsonObject{{"index", 0}, {"id", "a"}, {"type", "function"},
                                                           {"function", QJsonObject{{"name", tool}, {"arguments", QString::fromUtf8(json(arguments))}}}}}}}, "tool_calls");
}

QByteArray listOf(const QStringList &ids, double size = 0) {
    QJsonArray all;
    for (const QString &id : ids)
        all << QJsonObject{{"id", id}, {"meta", QJsonObject{{"size", size}}}, {"capabilities", QJsonObject{{"vision", true}, {"function_calling", true}}}};
    return json({{"data", all}});
}
// What a llama.cpp with this model says about itself.
Reply llama(const Asked &one, const QString &model, double size = 0) {
    if (one.path == "/props")
        return {200, R"({"modalities":{"vision":true},"chat_template_caps":{"supports_tools":true}})"};
    return one.path == "/v1/models" ? Reply{200, listOf({model}, size)} : Reply{404, "{}"};
}

QString lastWords(const QJsonObject &body) {
    const QJsonValue content = body["messages"].toArray().last()["content"];
    return content.isArray() ? content[0]["text"].toString() : content.toString();
}
bool has(const QJsonObject &body, const QString &tool) {
    const QJsonArray tools = body["tools"].toArray();
    return std::any_of(tools.begin(), tools.end(), [&](const QJsonValue &one) { return one["function"]["name"] == tool; });
}

// Presses the right button of the picture it gets, in the units it is asked for,
// or a corner without any.
Reply press(const QJsonObject &body, bool right) {
    const QString asked = lastWords(body), picture = body["messages"].toArray().last()["content"][1]["image_url"]["url"].toString();
    // The ones that are the same every time, and those the best way is checked with.
    for (int number = 0; number < 2 * ModelTrial::points; ++number) {
        const PressTest::Scene scene = PressTest::draw(number < ModelTrial::points ? 4100 + number : 4200 + number - ModelTrial::points);
        QByteArray png;
        QBuffer buffer(&png);
        scene.picture.save(&buffer, "PNG");
        if (!picture.endsWith(QString::fromLatin1(png.toBase64())))
            continue;
        const QPoint middle = right ? scene.buttons[scene.wanted].center() : QPoint(1, 1);
        const QPoint at = asked.contains("0 to 1000") ? Coordinates::written(Units::Normalized, middle, scene.picture.size()) : middle;
        return calls("press", {{"x", at.x()}, {"y", at.y()}});
    }
    return streamed({{"content", "Which button?"}}, "stop");
}

// The settings, and an engine that does with a picture what a test has it do.
struct Setup {
    QTemporaryDir directory;
    Settings settings{directory.path() + "/settings.json"};
    // It has a key for everything that wants one.
    struct Keys : FakeSecrets {
        QHash<QString, QString> values;
        void get(const QString &name, std::function<void(const QString &)> done) override {
            QTimer::singleShot(0, this, [this, name, done] { done(values.value(name)); });
        }
        void set(const QString &name, const QString &value, std::function<void(bool, const QString &)> done) override {
            values[name] = value;
            QTimer::singleShot(0, this, [done] { done(true, {}); });
        }
    } keys;
    ProviderPlaces places = nowhere();
    enum Way { Right, Wrong, UsedUp } way = Right;
    QList<QPointer<FakeEngine>> engines;

    Setup() {
        places.omarchyState = directory.path() + "/omarchy";
        places.graphicsCards = directory.path() + "/no-cards";
        places.engine = [this](const ProviderPlaces::Recipe &recipe) {
            struct Presses : FakeEngine {
                Setup *setup = nullptr;
                void send(const Message &message) override {
                    FakeEngine::send(message);
                    QTimer::singleShot(0, this, [this] {
                        const PressTest *test = qobject_cast<PressTest *>(parent());
                        if (setup->way == UsedUp)
                            emit failed(Problem::Limit, "Your plan is used up.");
                        else if (test && test->shop().wanted && sent.last().startsWith("Click"))
                            call("act", {{"steps", QJsonArray{QJsonObject{{"do", "click"}, {"x", test->shop().circle.center().x()}, {"y", test->shop().circle.center().y()}}}}});
                        else if (test && test->shop().wanted)
                            call("act", {{"steps", QJsonArray{QJsonObject{{"do", "click"}, {"element", test->shop().wanted + (setup->way == Right ? 0 : 1)}}}}});
                        else if (test)
                            call("press", {{"x", setup->way == Right ? middle(*test).x() : 1}, {"y", setup->way == Right ? middle(*test).y() : 1}});
                    });
                }
                void answerTool(const QString &id, const Message &result, bool ok) override {
                    FakeEngine::answerTool(id, result, ok);
                    QTimer::singleShot(0, this, [this] { emit turnFinished("Done."); });
                }
                static QPoint middle(const PressTest &test) { return test.scene().buttons[test.scene().wanted].center(); }
            };
            auto *engine = new Presses;
            engine->setup = this;
            engine->ways.points = recipe.points;
            engines << engine;
            return engine;
        };
    }
    void has(const QString &id, const QString &key) {
        keys.values[id] = key;
        settings.setProviderOption(id, "key", "saved");
    }
    // As a test of the user's, until it is over.
    static void test(Providers &providers, const QString &id) {
        QSignalSpy tested(&providers, &Providers::tested);
        providers.test(id);
        QTRY_COMPARE(tested.size(), 1);
    }
};

QString of(const Providers &providers, const QString &id, const QString &what) { return providers.find(id).value(what).toString(); }

// Omargo whole, with its real Providers and engine, and only the server pretended.
struct LocalProviders : Providers {
    static inline QString address;
    LocalProviders(Settings *settings, Secrets *secrets) : Providers(settings, secrets, [] {
        ProviderPlaces places = nowhere();
        places.llamaCpp = {address};
        return places;
    }()) {}
};
struct WholeDesk : DeskWith<LocalProviders> {
    // The same server, as the one or as the other.
    explicit WholeDesk(const QString &id) {
        if (id == "custom")
            settings.setProviderOption("custom", "address", LocalProviders::address + "/v1");
        settings.setProvider(id);
        providers.refreshOne(id);
        assistant.letModelChoose(true);
    }
    bool ready() { return providers.current().value("state") == "ready"; }
    QVariantMap tuning() { return providers.current().value("tuning").toMap(); }
};

} // namespace

class ReadinessTests : public QObject {
    Q_OBJECT

    QTemporaryDir m_runtime;

private slots:
    void initTestCase() { qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8()); }

    // — What is really known —

    void aKeyIsNoProof_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QString>("model");
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("proof");
        const QList<std::pair<QString, QString>> all{{"openai", "gpt-6.1-terra"}, {"anthropic", "claude-sonnet-5-6"}, {"gemini", "gemini-helium"},
                                                     {"mistral", "mistral-5-flash"}, {"openrouter", "anthropic/claude-sonnet-5.6"}};
        for (const auto &[id, model] : all) {
            const auto row = [id = id, model = model](const char *name, int status, const QByteArray &body, const QString &state, const QString &proof) {
                QTest::addRow("%s, %s", qPrintable(id), name) << id << model << status << body << state << proof;
            };
            row("has it", 200, listOf({model}), "ready", "found");
            row("says nothing", 200, "{}", "ready", "unsure");
            row("too many", 429, "{}", "ready", "limited");
            row("trouble", 500, "{}", "ready", "unsure");
            row("refused", 401, "{}", "key", "");
        }
    }
    void aKeyIsNoProof() {
        QFETCH(QString, id);
        QFETCH(QString, model);
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        QFETCH(QString, state);
        QFETCH(QString, proof);
        Server server([&](const Asked &) { return Reply{status, body}; });
        Setup setup;
        setup.places.openAi = setup.places.anthropic = setup.places.gemini = setup.places.mistral = setup.places.openRouter = server.address();
        setup.has(id, "a-key");
        setup.settings.setProviderOption(id, "model", model);
        Providers providers(&setup.settings, &setup.keys, setup.places);
        QCOMPARE(of(providers, id, "proof"), "saved");
        providers.refresh();
        QTRY_COMPARE(of(providers, id, "state"), "ready");
        QCOMPARE(of(providers, id, "proof"), "saved");
        QCOMPARE(server.asked.size(), 0);
        QSignalSpy changed(&providers, &Providers::changed);
        providers.refreshOne(id);
        QTRY_VERIFY(!server.asked.isEmpty() && !changed.isEmpty());
        QCOMPARE(of(providers, id, "state"), state);
        QCOMPARE(of(providers, id, "proof"), proof);
        QCOMPARE(of(providers, id, "testedOn"), "");
        QCOMPARE(of(providers, id, "model"), model);
        QVERIFY(providers.find(id).value("hasKey").toBool());
    }

    void whatNobodyTriedIsAPreview() {
        Setup setup;
        Providers providers(&setup.settings, &setup.keys, setup.places);
        QStringList previews;
        for (const QVariant &one : providers.list()) {
            if (one.toMap().value("preview").toBool())
                previews << one.toMap().value("id").toString();
            // Without anything of the user's there is nothing to say.
            QCOMPARE(one.toMap().value("proof").toString(), "");
        }
        QCOMPARE(previews, QStringList({"omarchy", "openai", "anthropic", "gemini", "mistral", "openrouter"}));
    }

    // It counts for this model, this version of it and how it was asked, and for nothing else.
    void aTestCountsForWhatWasTested() {
        double size = 3e9;
        int status = 200;
        Server server([&](const Asked &one) {
            if (status != 200)
                return Reply{status, "{}"};
            return one.path == "/v1/models" ? Reply{200, listOf({"eyes", "other"}, size)} : llama(one, "eyes", size);
        });
        Setup setup;
        setup.places.llamaCpp = {server.address()};
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        {
            Providers providers(&setup.settings, &setup.keys, setup.places);
            const auto proof = [&] { return of(providers, "llamacpp", "proof"); };
            providers.refreshOne("llamacpp");
            QTRY_COMPARE(proof(), "found");
            Setup::test(providers, "llamacpp");
            QCOMPARE(proof(), "tested");
            QCOMPARE(of(providers, "llamacpp", "testedOn"), today);
            providers.setModel("llamacpp", "other");
            QCOMPARE(proof(), "found");
            QCOMPARE(of(providers, "llamacpp", "testedOn"), "");
            providers.setModel("llamacpp", "eyes");
            QCOMPARE(proof(), "tested");
            providers.tune("llamacpp", "normalized", true);
            QCOMPARE(proof(), "found");
            providers.tune("llamacpp", "normalized", false);
            QCOMPARE(proof(), "tested");
            setup.settings.save();
        }
        // Another day it is still so. Without an answer it isn't sure whether it is there,
        // and what happened before did happen.
        Settings settings(setup.directory.path() + "/settings.json");
        Providers providers(&settings, &setup.keys, setup.places);
        const auto proof = [&] { return of(providers, "llamacpp", "proof"); };
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(proof(), "tested");
        status = 429;
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(proof(), "limited");
        QCOMPARE(of(providers, "llamacpp", "model"), "eyes");
        status = 200;
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(proof(), "tested");
        // Another file behind the same name.
        size = 5e9;
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(proof(), "found");
        QCOMPARE(of(providers, "llamacpp", "testedOn"), "");
    }

    // Ollama says which version it is, and Codex how fast it was asked to be.
    void aTestCountsForAVersionAndASpeed() {
        FakeOllama ollama;
        Setup setup;
        setup.places.ollama = ollama.address();
        setup.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        setup.places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(0, context, [done] { done({{"quick", "Quick", true, true, "", true}}); });
        };
        Providers providers(&setup.settings, &setup.keys, setup.places);
        for (const QString id : {"ollama", "codex"}) {
            providers.refreshOne(id);
            QTRY_COMPARE(of(providers, id, "proof"), "found");
            if (id == "ollama")
                providers.tune(id, "direct", true);
            Setup::test(providers, id);
            QCOMPARE(of(providers, id, "proof"), "tested");
            Providers later(&setup.settings, &setup.keys, setup.places);
            later.refreshOne(id);
            QTRY_COMPARE(of(later, id, "proof"), "tested");
        }
        providers.setFast("codex", true);
        QCOMPARE(of(providers, "codex", "proof"), "found");
        providers.setFast("codex", false);
        QCOMPARE(of(providers, "codex", "proof"), "tested");
        ollama.models[0].digest = "d9";
        providers.refreshOne("ollama");
        QTRY_COMPARE(of(providers, "ollama", "proof"), "found");
    }

    void aServerThatIsOffIsOnlyMissedByWhoSetItUp() {
        Setup setup;
        Providers providers(&setup.settings, &setup.keys, setup.places);
        setup.settings.setProviderOption("ollama", "model", "eyes:4b");
        providers.setAddress("custom", "http://127.0.0.1:1/v1");
        QCOMPARE(of(providers, "custom", "proof"), "saved");
        for (const char *id : {"ollama", "llamacpp", "custom"}) {
            providers.refreshOne(id);
            QTRY_COMPARE(of(providers, id, "state"), "missing");
            QCOMPARE(of(providers, id, "proof"), QString(id) == "llamacpp" ? "" : "unsure");
        }
    }

    void aLookThatFailsMakesNoSuccess() {
        int status = 200;
        Server server([&](const Asked &) { return Reply{status, status == 200 ? listOf({"gpt-6.1-terra"}) : "{}"}; });
        Setup setup;
        setup.places.openAi = server.address();
        setup.has("openai", "a-key");
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        Providers providers(&setup.settings, &setup.keys, setup.places);
        const auto proof = [&] { return of(providers, "openai", "proof"); };
        status = 500;
        providers.refreshOne("openai");
        QTRY_COMPARE(proof(), "unsure");
        // The list isn't all there is: this got an answer.
        Setup::test(providers, "openai");
        QCOMPARE(proof(), "tested");
        providers.refreshOne("openai");
        QTRY_COMPARE(proof(), "unsure");
        QCOMPARE(of(providers, "openai", "testedOn"), today);
        status = 200;
        providers.refreshOne("openai");
        QTRY_COMPARE(proof(), "tested");

        // One that says there is no more, says so to a request and not to a look.
        setup.way = Setup::UsedUp;
        Setup::test(providers, "openai");
        QCOMPARE(proof(), "limited");
        QCOMPARE(of(providers, "openai", "state"), "ready");
        QCOMPARE(of(providers, "openai", "testedOn"), today);
        // It missed, and that stays known, also another day.
        setup.way = Setup::Wrong;
        providers.refreshOne("openai");
        QTRY_COMPARE(proof(), "tested");
        QSignalSpy changed(&providers, &Providers::changed);
        Setup::test(providers, "openai");
        QCOMPARE(proof(), "failed");
        QVERIFY(!changed.isEmpty()); // Or the page goes on saying that it passed.
        QCOMPARE(of(providers, "openai", "testedOn"), "");
        QCOMPARE(of(providers, "openai", "failedOn"), today);
        {
            Providers later(&setup.settings, &setup.keys, setup.places);
            QCOMPARE(of(later, "openai", "proof"), "failed");
        }
        // About another model it says nothing.
        const QString model = of(providers, "openai", "model");
        providers.setModel("openai", "another");
        QCOMPARE(of(providers, "openai", "failedOn"), "");
        providers.setModel("openai", model);
        QCOMPARE(proof(), "failed");
        setup.way = Setup::Right;
        Setup::test(providers, "openai");
        QCOMPARE(proof(), "tested");
        // Another key can be somebody else's.
        providers.setKey("openai", "another-key");
        QTRY_COMPARE(proof(), "found");
        QCOMPARE(setup.keys.values.value("openai"), "another-key");
    }

    void whatATaskMeetsIsKnownToo() {
        Server server([](const Asked &) { return Reply{200, listOf({"gpt-6.1-terra"})}; });
        Setup setup;
        setup.places.openAi = server.address();
        setup.has("openai", "a-key");
        setup.settings.setProvider("openai");
        Providers providers(&setup.settings, &setup.keys, setup.places);
        providers.refreshOne("openai");
        QTRY_COMPARE(of(providers, "openai", "proof"), "found");
        Engine *engine = providers.engine();
        emit engine->failed(Engine::Problem::Limit, "Your plan is used up.");
        QTRY_COMPARE(of(providers, "openai", "proof"), "limited");
        QCOMPARE(providers.engine(), engine);
        emit engine->turnFinished("Done.");
        QTRY_COMPARE(of(providers, "openai", "proof"), "found");
        // What it made of the request is another matter.
        emit engine->failed(Engine::Problem::Refused, "No.");
        QTest::qWait(20);
        QCOMPARE(of(providers, "openai", "proof"), "found");
    }

    // — What a test says —

    void aMissIsNoVerdict() {
        auto *engine = new FakeEngine;
        PressTest test(engine);
        QSignalSpy finished(&test, &PressTest::finished);
        test.start();
        engine->call("press", {{"x", 1}, {"y", 1}});
        QCOMPARE(finished.size(), 1);
        const QString missed = finished[0][1].toString();
        QVERIFY2(missed.contains("missed") && missed.contains("name") && !missed.contains("another"), qPrintable(missed));

        PressTest slow(new FakeEngine);
        QSignalSpy late(&slow, &PressTest::finished);
        slow.start(20);
        QTRY_COMPARE(late.size(), 1);
        const QString said = late[0][1].toString();
        QVERIFY2(said.contains("Try again") && said.contains("loaded") && !said.contains("another"), qPrintable(said));
    }

    // One that is used elsewhere gets everything a request of the user has.
    void asksTheWayTheUserDoes_data() {
        QTest::addColumn<QString>("does");
        QTest::addColumn<int>("outcome");
        QTest::addColumn<QString>("says");
        QTest::addColumn<QString>("not_");
        const int hit = PressTest::Hit, miss = PressTest::Miss, none = PressTest::NoPress;
        QTest::newRow("right") << "right, spot" << hit << "Quick 5 works: it began after" << "missed";
        QTest::newRow("by its place") << "place, spot" << hit << "Quick 5 works" << "missed";
        QTest::newRow("looks first") << "look, right, spot" << hit << "Quick 5 works" << "missed";
        QTest::newRow("misses the spot") << "right, beside" << hit << "It missed a spot" << "Try again";
        QTest::newRow("says nothing about the spot") << "right, words" << hit << "Quick 5 works" << "missed";
        QTest::newRow("breaks down after it") << "right, broken" << hit << "Quick 5 works" << "missed";
        QTest::newRow("has to start") << "starts, right, spot" << hit << "Starting up took another 0" << "missed";
        QTest::newRow("another button") << "wrong" << miss << "didn't press the" << "works";
        QTest::newRow("words, but it can") << "words, press" << none << "can press a button, but it didn't" << "works:";
        QTest::newRow("no tools at all") << "words, words, words" << none << "can't use tools" << "works";
        QTest::newRow("only looks") << "look, look, look, look, press" << none << "can press a button, but it didn't" << "works:";
        QTest::newRow("out of reach") << "broken" << int(PressTest::Trouble) << "The line is dead." << "works";
    }
    void asksTheWayTheUserDoes() {
        QFETCH(QString, does);
        QFETCH(int, outcome);
        QFETCH(QString, says);
        QFETCH(QString, not_);
        QStringList left = does.split(", ");
        const PressTest *test = nullptr;
        struct Does : FakeEngine {
            std::function<void()> next;
            void send(const Message &message) override {
                FakeEngine::send(message);
                QTimer::singleShot(0, this, next);
            }
            void answerTool(const QString &id, const Message &result, bool ok) override {
                FakeEngine::answerTool(id, result, ok);
                // After its first step it says that it is ready, and gets the second question.
                QTimer::singleShot(0, this, [this, result] { result.text.startsWith("This is") ? next() : emit turnFinished("Done."); });
            }
        };
        auto *engine = new Does;
        const auto click = [&](const QJsonObject &where) {
            QJsonObject step{{"do", "click"}};
            for (auto it = where.begin(); it != where.end(); ++it)
                step[it.key()] = it.value();
            engine->call("act", {{"steps", QJsonArray{step}}});
        };
        engine->next = [&] {
            QVERIFY(!left.isEmpty());
            const QString now = left.takeFirst();
            const Element &wanted = *test->shop().window.element(test->shop().wanted);
            const QPoint spot = test->shop().circle.center();
            if (now == "starts") {
                QTimer::singleShot(400, engine, [&] {
                    emit engine->sentOff();
                    engine->next();
                });
            } else if (now == "right") {
                click({{"element", wanted.id}});
            } else if (now == "wrong") {
                click({{"element", test->shop().window.elements[test->shop().window.elements[0].id == wanted.id ? 1 : 0].id}});
            } else if (now == "place") {
                click({{"x", wanted.box.center().x()}, {"y", wanted.box.center().y()}});
            } else if (now == "spot") {
                click({{"x", spot.x()}, {"y", spot.y()}});
            } else if (now == "beside") {
                click({{"x", spot.x() + 150}, {"y", spot.y()}});
            } else if (now == "look") {
                engine->call("look", {});
            } else if (now == "press") {
                const QPoint middle = test->scene().buttons[test->scene().wanted].center();
                engine->call("press", {{"x", middle.x()}, {"y", middle.y()}});
            } else if (now == "broken") {
                emit engine->failed(Engine::Problem::Unreachable, "The line is dead.");
            } else {
                emit engine->turnFinished("I would, if I could.");
            }
        };
        PressTest asked(engine);
        test = &asked;
        QSignalSpy finished(&asked, &PressTest::finished);
        asked.ask("Quick 5");
        QTRY_COMPARE(finished.size(), 1);
        const QString said = finished[0][1].toString();
        QVERIFY2(said.contains(says) && !said.contains(not_), qPrintable(said));
        QCOMPARE(int(asked.outcome()), outcome);
        QCOMPARE(finished[0][0].toBool(), outcome == PressTest::Hit);
        QTest::qWait(10);
        QCOMPARE(finished.size(), 1);
        // The colour is for the eyes: the list doesn't tell which button has it.
        const QString first = engine->sent[0], colour = first.section(' ', 2, 2);
        QVERIFY2(first.startsWith("Press the ") && first.count(colour) == 1, qPrintable(first));
        // When that brings nothing, the shortest way finds out what it can't do.
        QCOMPARE(engine->instructions.size() > 500, outcome != PressTest::NoPress);
        // Starting isn't something the user waits for.
        if (does.startsWith("starts"))
            QVERIFY2(asked.started() >= 390 && asked.took() < 390, qPrintable(said));
        else
            QVERIFY(!said.contains("Starting up"));
    }

    void aTestTurnsNoPointingOn_data() {
        QTest::addColumn<int>("way");
        QTest::newRow("missed") << int(Setup::Wrong);
        QTest::newRow("passed") << int(Setup::Right);
    }
    void aTestTurnsNoPointingOn() {
        QFETCH(int, way);
        Server server([](const Asked &one) { return llama(one, "eyes"); });
        Setup setup;
        setup.way = Setup::Way(way);
        setup.places.llamaCpp = {server.address()};
        setup.settings.setProvider("llamacpp");
        Providers providers(&setup.settings, &setup.keys, setup.places);
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(of(providers, "llamacpp", "state"), "ready");
        providers.tune("llamacpp", "compact", true);
        Setup::test(providers, "llamacpp");
        QVERIFY(!providers.engine()->manner().points);
        const QVariantMap tuning = providers.current().value("tuning").toMap();
        QVERIFY(!tuning.contains("tried") && tuning.value("compact").toBool() && !tuning.value("normalized").toBool());
    }

    // — From 0 to 1000 on other servers —

    void otherServersCanPointInThousandths_data() {
        QTest::addColumn<QString>("id");
        QTest::newRow("llama.cpp") << "llamacpp";
        QTest::newRow("another server") << "custom";
    }
    void otherServersCanPointInThousandths() {
        QFETCH(QString, id);
        const QString qwen = "unsloth/Qwen3.5-4B-GGUF:UD-Q4_K_XL";
        Server server;
        server.says = [&](const Asked &one) {
            if (!one.path.endsWith("/chat/completions"))
                return llama(one, qwen, 3e9);
            // It points from 0 to 1000 and nothing else.
            if (has(one.body, "press"))
                return press(one.body, lastWords(one.body).contains("0 to 1000"));
            return streamed({{"content", "Fine."}}, "stop");
        };
        LocalProviders::address = server.address();
        WholeDesk desk(id);
        QTRY_VERIFY(desk.ready());
        const auto ask = [&](int number) {
            desk.assistant.ask("What do you see?");
            QTRY_COMPARE(server.chats().size(), number);
            QTRY_COMPARE(desk.assistant.state(), QString("done"));
        };
        ask(1);
        const QJsonObject usual = server.chats().last();
        QVERIFY(!json(usual).contains("0 to 1000") && !json(usual).contains("never click or drag at x and y"));
        QCOMPARE(QStringList(desk.tuning().keys()), QStringList({"against", "automatic", "compact", "from", "normalized", "points", "usual"}));

        // The same units in the rules, the tools and what goes with the picture. A place may
        // only be pressed by who has shown to be good at it.
        desk.providers.tune(id, "normalized", true);
        ask(2);
        const QJsonObject other = server.chats().last();
        QVERIFY(json(other["tools"].toArray()[0].toObject()).contains("0 to 1000") || json(other["tools"].toArray()[1].toObject()).contains("0 to 1000"));
        QVERIFY(lastWords(other).contains("0 to 1000"));
        QVERIFY(other["messages"][0]["content"].toString().contains("never click or drag at x and y"));
        // Nothing that only Ollama knows.
        for (const char *key : {"options", "think", "keep_alive", "truncate"})
            QVERIFY(!other.contains(key));

        QSignalSpy compared(&desk.providers, &Providers::compared);
        desk.providers.compare(id);
        QTRY_VERIFY_WITH_TIMEOUT(!compared.isEmpty() && compared.last()[2].toBool(), 20000);
        QCOMPARE(compared.last()[0].toString(), id);
        const QVariantList scores = compared.last()[1].toList();
        QCOMPARE(scores.value(0).toMap().value("pointed").toInt(), 6);
        QCOMPARE(scores.value(1).toMap().value("pointed").toInt(), 0);
        QCOMPARE(desk.providers.current().value("comparison").toMap().value("scores").toList(), scores);
        QVERIFY(desk.providers.engine()->manner().points);
        QVERIFY(desk.tuning().value("tried").toMap().value("ok").toBool());

        // And the way back: the middle of the picture is the middle of the screen.
        const qsizetype sofar = server.chats().size();
        server.says = [&](const Asked &one) {
            if (!one.path.endsWith("/chat/completions"))
                return llama(one, qwen, 3e9);
            return server.chats().size() > sofar + 1 ? streamed({{"content", "Pressed."}}, "stop")
                                                     : calls("act", {{"steps", QJsonArray{QJsonObject{{"do", "click"}, {"x", 590}, {"y", 608}, {"target", "Sunrise"}}}}});
        };
        desk.assistant.ask("Press what the sun does in the picture, please");
        QTRY_VERIFY(desk.pressed());
        QCOMPARE(QPoint(desk.desktop.x, desk.desktop.y), QPoint(1181, 1109));

        // It is for this server and this model, and another file under its name has to show it again.
        const QString kept = QString::fromUtf8(QJsonDocument(desk.settings.modelOption(id, LocalProfile::endpoint(server.address()), qwen, "profile")).toJson(QJsonDocument::Compact));
        QCOMPARE(kept, R"({"normalized":true})");
        server.says = [&](const Asked &one) { return llama(one, qwen, 9e9); };
        desk.assistant.stop();
        desk.providers.refreshOne(id);
        // Another server doesn't always say how large it is, and this one does.
        if (id == "llamacpp")
            QTRY_VERIFY(!desk.providers.engine()->manner().points);
        desk.providers.resetTuning(id);
        QVERIFY(desk.tuning().value("usual").toBool() && desk.providers.engine()->manner().points);
    }

    // And a plain request about one button goes the short way there as well.
    void aCompactRequestGoesTheShortWay() {
        Server server;
        server.says = [&](const Asked &one) {
            return one.path.endsWith("/chat/completions") ? calls("control", {{"action", "click"}, {"id", 1}}) : llama(one, "Qwen3.5-4B.gguf");
        };
        LocalProviders::address = server.address();
        WholeDesk desk("llamacpp");
        QTRY_VERIFY(desk.ready());
        desk.providers.tune("llamacpp", "compact", true);
        desk.eyes.elements = {WholeDesk::button("Albums")};
        desk.assistant.ask("I want to browse my albums. Click the Albums button once.");
        QTRY_VERIFY(desk.pressed());
        QCOMPARE(server.chats().size(), 1);
        const QJsonObject body = server.chats().first();
        QVERIFY(body["tools"].toArray().size() == 1 && has(body, "control") && !json(body).contains("image_url"));
        QTRY_COMPARE(desk.assistant.state(), QString("done"));
        QCOMPARE(desk.log.count("left down"), 1);
    }

    // What was measured was measured in Ollama. Anywhere else a model gets what any
    // model gets, until somebody looks for something better.
    void nothingIsShippedForOtherServers() {
        QStringList ids{"qwen3.5:4b", "gemma-4-12b"};
        Server server([&](const Asked &one) { return one.path == "/v1/models" ? Reply{200, listOf(ids)} : llama(one, {}); });
        LocalProviders::address = server.address();
        WholeDesk desk("llamacpp");
        QTRY_VERIFY(desk.ready());
        for (const QString &id : std::as_const(ids)) {
            desk.providers.setModel("llamacpp", id);
            QVERIFY(desk.tuning().value("usual").toBool() && desk.tuning().value("automatic").toBool() && desk.tuning().value("points").toBool());
            QCOMPARE(desk.tuning().value("from").toString(), QString("standard"));
        }
        // What only Ollama can do has no place here, and neither has any of it on the internet.
        desk.providers.tune("llamacpp", "direct", true);
        desk.providers.tune("llamacpp", "context", 8192);
        QVERIFY(desk.tuning().value("usual").toBool() && !desk.tuning().contains("direct") && !desk.tuning().contains("context"));
        for (const char *id : {"chatgpt", "codex", "claudecode", "antigravity", "grok", "openai", "anthropic", "gemini", "mistral", "openrouter"}) {
            desk.providers.setAutomatic(id, false);
            desk.providers.compare(id);
            desk.providers.findBest(id);
            for (const char *what : {"tuning", "comparison", "search"})
                QVERIFY(desk.providers.find(id).value(what).toMap().isEmpty());
        }
    }

    // Two ways at the most, and nothing that only Ollama understands.
    void otherServersCanBeSearchedToo_data() {
        QTest::addColumn<bool>("inPixels");
        QTest::newRow("from 0 to 1000") << false;
        QTest::newRow("in pixels") << true;
    }
    void otherServersCanBeSearchedToo() {
        QFETCH(bool, inPixels);
        const QString model = "gemma-4-12b";
        Server server;
        server.says = [&](const Asked &one) {
            if (!one.path.endsWith("/chat/completions"))
                return llama(one, model, 3e9);
            return has(one.body, "press") ? press(one.body, lastWords(one.body).contains("0 to 1000") != inPixels) : streamed({{"content", "Fine."}}, "stop");
        };
        LocalProviders::address = server.address();
        WholeDesk desk("llamacpp");
        QTRY_VERIFY(desk.ready());
        const auto search = [&] { return desk.providers.current().value("search").toMap(); };
        QVERIFY(!search()["running"].toBool());
        desk.providers.findBest("llamacpp");
        QVERIFY(search()["running"].toBool());
        QCOMPARE(search()["ways"].toInt(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(!search()["running"].toBool(), 30000);
        QCOMPARE(search()["message"].toString(), QString());
        QCOMPARE(server.chats().size(), inPixels ? 12 + 12 + 6 : 12 + 6);
        // One word, once, before anything else: loading it isn't the time of a task.
        const auto isWarm = [](const Asked &one) { return one.path.endsWith("/chat/completions") && one.body["max_tokens"].toInt() == 1; };
        QCOMPARE(std::count_if(server.asked.cbegin(), server.asked.cend(), isWarm), 1);
        QVERIFY(isWarm(*std::find_if(server.asked.cbegin(), server.asked.cend(), [](const Asked &one) { return one.path.endsWith("/chat/completions"); })));
        for (const QJsonObject &body : server.chats())
            for (const char *key : {"options", "think", "keep_alive", "truncate"})
                QVERIFY(!body.contains(key));
        const QVariantMap now = desk.tuning();
        QCOMPARE(now["from"].toString(), QString("found"));
        QVERIFY(now["compact"].toBool() && now["normalized"].toBool() != inPixels && now["points"].toBool());
        QCOMPARE(now["found"].toMap()["right"].toInt(), 6);
        QVERIFY(desk.providers.engine()->manner().points);
        QCOMPARE(desk.providers.current().value("proof").toString(), QString("tested"));
    }

    // They share the graphics card, so what one measures would be about both.
    void oneServerAtATime() {
        Server server;
        server.says = [&](const Asked &one) { return one.path.endsWith("/chat/completions") ? Reply{} : llama(one, "gemma-4-12b", 3e9); };
        LocalProviders::address = server.address();
        WholeDesk desk("llamacpp");
        QTRY_VERIFY(desk.ready());
        desk.providers.findBest("llamacpp");
        QVERIFY(desk.providers.current().value("search").toMap().value("running").toBool());
        QSignalSpy tested(&desk.providers, &Providers::tested);
        desk.providers.test("lmstudio");
        QCOMPARE(tested.size(), 1);
        QVERIFY(!tested[0][1].toBool());
        QCOMPARE(tested[0][2].toString(), QString("Omargo is trying out a model of llama.cpp now. Try this again when that is over."));
        desk.providers.findBest("lmstudio");
        QVERIFY(!desk.providers.find("lmstudio").value("search").toMap().value("running").toBool());
        // One on another PC shares nothing with it.
        desk.providers.setAddress("custom", "http://gpu.invalid:8000/v1");
        tested.clear();
        desk.providers.test("custom");
        QTRY_COMPARE(tested.size(), 1);
        QVERIFY2(!tested[0][2].toString().contains("trying out"), qPrintable(tested[0][2].toString()));
        desk.providers.stopFinding("llamacpp");
        QVERIFY(!desk.providers.current().value("search").toMap().value("running").toBool());
    }

    // — Setting one up —

    void lmStudioIsFoundFromAnyOfItsPages_data() {
        QTest::addColumn<QString>("prefix");
        QTest::addColumn<QString>("page");
        for (const char *prefix : {"", "/studio", "/api/v1/studio"})
            for (const char *page : {"", "/", "/v1", "/v1/models", "/v1/chat/completions", "/api/v1/models", "/api/v1/models/", "/api/v1", "/api/v1/chat", "/api/v0/models",
                                     "/api/v0/chat/completions"})
                QTest::addRow("%s then %s", prefix, page) << prefix << page;
    }
    void lmStudioIsFoundFromAnyOfItsPages() {
        QFETCH(QString, prefix);
        QFETCH(QString, page);
        Server server([&](const Asked &one) {
            return one.path == prefix + "/api/v1/models" ? Reply{200, R"({"models":[{"key":"eyes","capabilities":{"vision":true,"trained_for_tool_use":true}}]})"} : Reply{404, "{}"};
        });
        Setup setup;
        QString goesTo;
        setup.places.engine = [&](const ProviderPlaces::Recipe &recipe) {
            goesTo = recipe.address;
            return new FakeEngine;
        };
        setup.settings.setProvider("lmstudio");
        Providers providers(&setup.settings, &setup.keys, setup.places);
        providers.setAddress("lmstudio", server.address(prefix + page));
        QCOMPARE(of(providers, "lmstudio", "address"), server.address(prefix));
        QTRY_COMPARE(of(providers, "lmstudio", "state"), "ready");
        QCOMPARE(server.paths(), QStringList(prefix + "/api/v1/models"));
        QVERIFY(providers.engine());
        QCOMPARE(goesTo, server.address(prefix + "/v1"));
    }

    void aListThatIsGoneLeavesTheName() {
        int status = 200;
        QStringList ids{"eyes"};
        Server server([&](const Asked &) { return Reply{status, status == 200 ? listOf(ids) : "{}"}; });
        Setup setup;
        setup.settings.setProvider("custom");
        Providers providers(&setup.settings, &setup.keys, setup.places);
        const auto byName = [&] { return providers.current().value("byName").toBool(); };
        providers.setAddress("custom", server.address());
        QTRY_COMPARE(of(providers, "custom", "proof"), "found");
        QVERIFY(!byName());
        Engine *engine = providers.engine();
        for (const int gone : {404, 405}) {
            status = gone;
            providers.refreshOne("custom");
            QTRY_VERIFY(byName());
            QCOMPARE(of(providers, "custom", "state"), "ready");
            QCOMPARE(of(providers, "custom", "model"), "eyes");
            QCOMPARE(of(providers, "custom", "proof"), "unsure");
            // It is the same model, so the conversation goes on.
            QCOMPARE(providers.engine(), engine);
            status = 200;
            providers.refreshOne("custom");
            QTRY_VERIFY(!byName());
            QCOMPARE(of(providers, "custom", "model"), "eyes");
        }
        // Anything else is trouble, and no reason to write a name.
        for (const int trouble : {401, 500}) {
            status = trouble;
            providers.refreshOne("custom");
            QTRY_VERIFY(of(providers, "custom", "state") != "ready");
            QVERIFY(!byName());
            status = 200;
            providers.refreshOne("custom");
            QTRY_COMPARE(of(providers, "custom", "state"), "ready");
        }
        // A name the user writes is used, and counts as tested once it was.
        status = 404;
        providers.refreshOne("custom");
        QTRY_VERIFY(byName());
        providers.setModel("custom", "other");
        QCOMPARE(of(providers, "custom", "model"), "other");
        QCOMPARE(of(providers, "custom", "proof"), "unsure");
        Setup::test(providers, "custom");
        QCOMPARE(of(providers, "custom", "proof"), "tested");
        providers.refreshOne("custom");
        QTest::qWait(50);
        QCOMPARE(of(providers, "custom", "proof"), "tested");
    }

    void aBusyServerGivesWay() {
        bool busy = true;
        Server first([&](const Asked &one) { return busy ? Reply{503, "{}"} : llama(one, "first"); });
        Server second([](const Asked &one) { return llama(one, "second"); });
        Setup setup;
        setup.places.llamaCpp = {first.address(), second.address()};
        setup.settings.setProvider("llamacpp");
        Providers providers(&setup.settings, &setup.keys, setup.places);
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(of(providers, "llamacpp", "state"), "ready");
        QCOMPARE(of(providers, "llamacpp", "address"), second.address());
        QCOMPARE(of(providers, "llamacpp", "model"), "second");
        // Once the other is done, this one stays the one in use.
        Engine *engine = providers.engine();
        busy = false;
        first.asked.clear();
        QSignalSpy changed(&providers, &Providers::changed);
        providers.refreshOne("llamacpp");
        QTRY_VERIFY(!changed.isEmpty());
        QCOMPARE(of(providers, "llamacpp", "model"), "second");
        QCOMPARE(providers.engine(), engine);
    }

    // The user's own choice of a server or a model is no reason to go elsewhere, and
    // neither is one that is at work.
    void aBusyServerOfTheUsersIsWaitedFor_data() {
        QTest::addColumn<QString>("which");
        for (const char *which : {"address", "model", "in use"})
            QTest::newRow(which) << which;
    }
    void aBusyServerOfTheUsersIsWaitedFor() {
        QFETCH(QString, which);
        bool busy = which != "in use";
        Server first([&](const Asked &one) { return busy ? Reply{503, "{}"} : llama(one, "first"); });
        Server second([](const Asked &one) { return llama(one, "second"); });
        Setup setup;
        setup.places.llamaCpp = {first.address(), second.address()};
        setup.settings.setProvider("llamacpp");
        if (which == "address")
            setup.settings.setProviderOption("llamacpp", "address", first.address());
        if (which == "model")
            setup.settings.setProviderOption("llamacpp", "model", "first");
        Providers providers(&setup.settings, &setup.keys, setup.places);
        providers.refreshOne("llamacpp");
        if (which == "in use") {
            QTRY_COMPARE(of(providers, "llamacpp", "state"), "ready");
            busy = true;
            providers.refreshOne("llamacpp");
        }
        QTRY_COMPARE(of(providers, "llamacpp", "state"), "missing");
        QVERIFY(of(providers, "llamacpp", "status").contains("loading"));
        QCOMPARE(of(providers, "llamacpp", "address"), first.address());
        QCOMPARE(of(providers, "llamacpp", "proof"), "unsure");
        // A key that is filled in now is for this one.
        second.asked.clear();
        providers.setKey("llamacpp", "a-key");
        busy = false;
        QTRY_COMPARE(of(providers, "llamacpp", "state"), "ready");
        QCOMPARE(of(providers, "llamacpp", "model"), "first");
        QCOMPARE(first.asked.last().key, "Bearer a-key");
        QCOMPARE(second.asked.size(), 0);
    }
};

QTEST_MAIN(ReadinessTests)
#include "readiness_tests.moc"
