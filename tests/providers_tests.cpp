#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

#include <memory>

#include "acpengine.h"
#include "anthropicengine.h"
#include "browserlogin.h"
#include "chatengine.h"
#include "claudeengine.h"
#include "codexengine.h"
#include "modellists.h"
#include "presstest.h"
#include "providers.h"
#include "responsesengine.h"

namespace {

QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

bool write(const QString &path, const QByteArray &contents) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

struct Request {
    QByteArray method;
    QUrl url;
    QHash<QByteArray, QByteArray> headers;
    QByteArray body;

    QUrlQuery form() const { return QUrlQuery(QString::fromUtf8(body)); }
    QString field(const QString &name) const { return form().queryItemValue(name, QUrl::FullyDecoded); }
};

struct Reply {
    int status = 200;
    QByteArray body = "{}";
};

// A server on this PC that answers as told, and remembers what it was asked.
class FakeServer {
public:
    explicit FakeServer(std::function<Reply(const Request &)> answer = {}) : m_answer(std::move(answer)) {
        m_server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this] {
            QTcpSocket *socket = m_server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, &m_server, [this, socket] { serve(socket); });
        });
    }

    QString address() const { return QString("http://127.0.0.1:%1").arg(m_server.serverPort()); }
    void close() { m_server.close(); }
    void answer(std::function<Reply(const Request &)> answer) { m_answer = std::move(answer); }
    int count(const QString &path) const {
        int n = 0;
        for (const Request &request : requests)
            n += request.url.path() == path;
        return n;
    }

    QList<Request> requests;

private:
    void serve(QTcpSocket *socket) {
        const QByteArray all = socket->property("read").toByteArray() + socket->readAll();
        socket->setProperty("read", all);
        const qsizetype end = all.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        const QByteArrayList lines = all.left(end).split('\n');
        Request request;
        request.method = lines[0].split(' ').value(0);
        request.url = QUrl::fromEncoded(lines[0].split(' ').value(1));
        for (int i = 1; i < lines.size(); ++i)
            request.headers.insert(lines[i].left(lines[i].indexOf(':')).trimmed().toLower(),
                                   lines[i].mid(lines[i].indexOf(':') + 1).trimmed());
        request.body = all.mid(end + 4);
        if (request.body.size() < request.headers.value("content-length").toInt())
            return;
        requests << request;
        const Reply reply = m_answer ? m_answer(request) : Reply{404, "{}"};
        socket->write("HTTP/1.1 " + QByteArray::number(reply.status) + " x\r\nContent-Type: application/json\r\nContent-Length: "
                      + QByteArray::number(reply.body.size()) + "\r\nConnection: close\r\n\r\n" + reply.body);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    std::function<Reply(const Request &)> m_answer;
};

// A keyring in memory, that counts how often it is asked.
class FakeSecrets : public Secrets {
public:
    void get(const QString &name, std::function<void(const QString &)> done) override {
        reads << name;
        QTimer::singleShot(0, this, [this, name, done] { done(locked ? QString() : values.value(name)); });
    }
    void set(const QString &name, const QString &value, std::function<void(bool, const QString &)> done) override {
        QTimer::singleShot(5, this, [this, name, value, done] {
            if (!locked)
                values[name] = value;
            if (meanwhile)
                std::exchange(meanwhile, {})();
            done(!locked, locked ? "locked" : "");
        });
    }
    void remove(const QString &name, std::function<void()> done) override {
        // One after the other, as the real one does.
        QTimer::singleShot(5, this, [this, name, done] {
            values.remove(name);
            if (done)
                done();
        });
    }

    QHash<QString, QString> values;
    QStringList reads;
    bool locked = false;
    std::function<void()> meanwhile; // Happens once, right before it says that something is stored.
};

// An engine that does what a test tells it to with each message.
class FakeEngine : public Engine {
public:
    using Act = std::function<void(FakeEngine *engine, const Message &message, int turn)>;
    explicit FakeEngine(Act act = {}, QObject *parent = nullptr) : Engine(parent), m_act(std::move(act)) {}

    void setUp(const QString &, const QJsonArray &tools) override { this->tools = tools; }
    void warmUp() override {}
    void send(const Message &message) override {
        const int turn = ++m_turns;
        QTimer::singleShot(0, this, [this, message, turn] {
            if (m_act)
                m_act(this, message, turn);
        });
    }
    void answerTool(const QString &, const Message &, bool) override {}
    void steer(const Message &) override {}
    void interrupt() override {}
    void reset() override {}
    bool busy() const override { return working; }
    bool goOnWith(const Choice &next) override {
        if (goesOn)
            wentOn << next.model + (next.fast ? " fast" : "") + (next.hears ? " hears" : "");
        return goesOn;
    }

    QJsonArray tools;
    bool working = false;
    bool goesOn = false; // With another model, in the same conversation.
    QStringList wentOn;

private:
    Act m_act;
    int m_turns = 0;
};

// The request a browser makes when a sign-in page sends it back here.
int visit(const QUrl &url) {
    QNetworkAccessManager network;
    QNetworkReply *reply = network.get(QNetworkRequest(url));
    QSignalSpy finished(reply, &QNetworkReply::finished);
    if (!finished.wait(3000))
        return -1;
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

QUrl withQuery(QUrl url, const QList<QPair<QString, QString>> &fields) {
    url.setQuery(QString::fromLatin1(JsonRequests::encoded(fields)));
    return url;
}

QByteArray idToken(const QJsonObject &claims) {
    const auto options = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;
    return json({{"alg", "RS256"}}).toBase64(options) + "." + json(claims).toBase64(options) + ".c2lnbmF0dXJl";
}

QJsonObject openAiModels() {
    auto model = [](const char *slug, const char *visibility) {
        return QJsonObject{{"slug", slug}, {"display_name", QString(slug).toUpper()}, {"visibility", visibility}};
    };
    return {{"models", QJsonArray{model("gpt-6.2-sol", "list"), model("gpt-6.3-astra", "list"), model("gpt-6.1-terra", "list"), model("gpt-secret", "hide")}}};
}

const QString kPlanScopes = "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct";

// OpenAI's side of Sign in with ChatGPT, as its documentation describes it.
class FakeOpenAi {
public:
    FakeOpenAi() {
        server.answer([this](const Request &request) { return answer(request); });
    }

    ChatGptLogin::Places places() {
        ChatGptLogin::Places places;
        places.authorize = server.address() + "/authorize";
        places.token = server.address() + "/token";
        places.revoke = server.address() + "/revoke";
        places.open = [this](const QUrl &url) {
            opened = url;
            return true;
        };
        return places;
    }
    QString asked(const QString &name) const { return QUrlQuery(opened).queryItemValue(name, QUrl::FullyDecoded); }
    // The user says yes, and the browser goes back to Omargo.
    int agree(const QList<QPair<QString, QString>> &more = {}) {
        QList<QPair<QString, QString>> fields{{"code", "code-1"}, {"state", asked("state")}};
        if (asked("client_id") == "dynamic_agent_client")
            fields << qMakePair(QString("client_id"), QString("oaiapp_1"));
        return visit(withQuery(QUrl(asked("redirect_uri")), fields + more));
    }

    FakeServer server;
    QUrl opened;
    QString account = "user-1";
    QString scopes = kPlanScopes;
    int lifetime = 3600;
    int refreshes = 0;
    int revoked = 0;
    Reply refuse; // For a refresh, when its status isn't 200.
    QByteArrayList withdrawn; // Tokens it no longer takes, however new they are.
    bool wrongNonce = false;

private:
    Reply answer(const Request &request) {
        const QString path = request.url.path();
        if (path == "/revoke") {
            ++revoked;
            return {200, ""};
        }
        if (path == "/v1/models")
            return request.headers.value("authorization").startsWith("Bearer access-")
                    && !withdrawn.contains(request.headers.value("authorization").mid(7))
                ? Reply{200, json(openAiModels())} : Reply{401, "{}"};
        // A 402 is no reason to try again, unlike what is wrong with a token.
        if (path == "/v1/responses")
            return withdrawn.contains(request.headers.value("authorization").mid(7)) ? Reply{401, "{}"} : Reply{402, "{}"};
        if (path != "/token")
            return {404, "{}"};
        if (request.field("grant_type") == "refresh_token") {
            if (refuse.status != 200)
                return refuse;
            if (request.field("refresh_token") != QString("refresh-%1").arg(refreshes))
                return {400, "{\"error\":{\"code\":\"refresh_token_reused\"}}"};
            ++refreshes;
            return {200, json({{"access_token", QString("access-%1").arg(refreshes)},
                               {"refresh_token", QString("refresh-%1").arg(refreshes)},
                               {"token_type", "Bearer"},
                               {"expires_in", lifetime},
                               {"scope", scopes}})};
        }
        const QByteArray challenge = QCryptographicHash::hash(request.field("code_verifier").toLatin1(), QCryptographicHash::Sha256)
                                         .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        if (request.field("code") != "code-1" || challenge != asked("code_challenge").toLatin1()
            || request.field("redirect_uri") != asked("redirect_uri") || request.field("resource") != "https://api.openai.com/v1"
            || request.field("client_id") == "dynamic_agent_client")
            return {400, "{\"error\":\"invalid_grant\"}"};
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        refreshes = 0;
        return {200, json({{"access_token", "access-0"},
                           {"refresh_token", "refresh-0"},
                           {"id_token", QString::fromLatin1(idToken({{"iss", "https://auth.openai.com"},
                                                                     {"aud", request.field("client_id")},
                                                                     {"sub", account},
                                                                     {"email", "sam@example.com"},
                                                                     {"nonce", wrongNonce ? "another" : asked("nonce")},
                                                                     {"iat", now},
                                                                     {"exp", now + 3600}}))},
                           {"token_type", "Bearer"},
                           {"expires_in", lifetime},
                           {"scope", scopes}})};
    }
};

// Everything Providers needs, none of it real.
struct Desk {
    QTemporaryDir dir;
    Settings settings{dir.path() + "/settings.json"};
    FakeSecrets secrets;
    ProviderPlaces places;
    QList<ProviderPlaces::Recipe> built;
    FakeEngine::Act act;

    Desk() {
        // A port nobody listens on.
        const QString nowhere = FakeServer().address();
        places.ollama = places.lmStudio = nowhere;
        places.llamaCpp = {nowhere, nowhere};
        places.openAi = places.anthropic = places.gemini = places.mistral = places.openRouter = nowhere;
        places.omarchyState = dir.path() + "/omarchy";
        places.omarchyKey = dir.path() + "/omarchy-key";
        places.graphicsCards = dir.path() + "/no-cards";
        places.chatGpt.authorize = places.chatGpt.token = places.chatGpt.revoke = nowhere + "/";
        places.chatGpt.open = [](const QUrl &) { return false; };
        places.openRouterLogin.authorize = places.openRouterLogin.exchange = nowhere + "/";
        places.openRouterLogin.open = [](const QUrl &) { return false; };
        places.codex = places.claudeCode = places.antigravity = places.grok = "/nonexistent/program";
        places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(false, false, {}); });
        };
        places.engine = [this](const ProviderPlaces::Recipe &recipe) {
            built << recipe;
            return new FakeEngine(act);
        };
    }
    // What this PC's graphics card has, in GiB, as Omarchy writes it down.
    void videoMemory(double size) {
        write(places.omarchyState + "/status.json", json({{"models", QJsonObject()}, {"vram_total_gib", size}}));
    }
    // As if the key was saved another day.
    void save(const QString &id, const QString &key) {
        secrets.values[id] = key;
        settings.setProviderOption(id, "key", "saved");
    }
};

QString state(const Providers &providers, const QString &id) { return providers.find(id).value("state").toString(); }

QStringList modelIds(const Providers &providers, const QString &id) {
    QStringList ids;
    for (const QVariant &model : providers.find(id).value("models").toList())
        ids << model.toMap().value("id").toString();
    return ids;
}

QString everythingShown(const Providers &providers) {
    return QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(providers.list())).toJson());
}

// An Ollama with one model that can do it all, one that can't see, and one in the cloud.
Reply ollama(const Request &request) {
    if (request.url.path() == "/api/tags") {
        auto model = [](const char *name, double size) {
            return QJsonObject{{"name", name}, {"model", name}, {"size", size}, {"digest", QString("digest ") + name}};
        };
        QJsonObject remote = model("big:latest", 1);
        remote["remote_host"] = "https://ollama.com";
        return {200, json({{"models", QJsonArray{model("words:7b", 4e9), model("eyes:9b", 6.6e9), model("eyes:4b", 3.4e9),
                                                 model("huge:cloud", 1), remote}}})};
    }
    if (request.url.path() == "/api/show") {
        const QString name = QJsonDocument::fromJson(request.body).object().value("model").toString();
        QJsonArray abilities{"completion", "tools"};
        if (name.startsWith("eyes"))
            abilities << "vision";
        return {200, json({{"capabilities", abilities}})};
    }
    return {404, "{}"};
}

} // namespace

class ProvidersTests : public QObject {
    Q_OBJECT

private slots:
    // Secrets

    void secretsGoOverStandardInputOnly() {
        QTemporaryDir dir;
        Secrets secrets(fakeSecretTool(dir.path()));
        QVERIFY(secrets.available());

        bool stored = false;
        secrets.set("openai", "sk-héél geheim", [&](bool ok, const QString &error) { stored = ok && error.isEmpty(); });
        QVERIFY(!stored); // Never before set() returns.
        QTRY_VERIFY(stored);
        QString value;
        secrets.get("openai", [&](const QString &found) { value = found; });
        QTRY_COMPARE(value, "sk-héél geheim");

        bool removed = false;
        secrets.remove("openai", [&] { removed = true; });
        QTRY_VERIFY(removed);
        value = "x";
        secrets.get("openai", [&](const QString &found) { value = found; });
        QTRY_VERIFY(value.isEmpty());

        const QByteArray arguments = read(dir.path() + "/arguments");
        QCOMPARE(arguments.count('\n'), 4);
        QVERIFY(arguments.contains("application omargo name openai"));
        QVERIFY(!arguments.contains("geheim"));
    }

    void secretsKeepTheirOrder() {
        QTemporaryDir dir;
        Secrets secrets(fakeSecretTool(dir.path()));
        QStringList told;
        for (const char *value : {"one", "two", "three"})
            secrets.set("name", value, [&told, value](bool, const QString &) { told << value; });
        secrets.get("name", [&told](const QString &value) { told << "found " + value; });
        QTRY_COMPARE(told.size(), 4);
        QCOMPARE(told, QStringList({"one", "two", "three", "found three"}));
    }

    void secretsSayWhatIsWrong() {
        QTemporaryDir dir;
        Secrets secrets(fakeSecretTool(dir.path()));
        // secret-tool would keep the first half of this without a word.
        QString problem;
        secrets.set("name", QString(9000, 'x'), [&](bool ok, const QString &error) { problem = ok ? "" : error; });
        QTRY_VERIFY(!problem.isEmpty());
        QVERIFY(!QFile::exists(dir.path() + "/arguments"));

        Secrets nowhere("/nonexistent/secret-tool");
        QVERIFY(!nowhere.available());
        problem.clear();
        nowhere.set("name", "value", [&](bool ok, const QString &error) { problem = ok ? "" : error; });
        QTRY_VERIFY(problem.contains("secret-tool"));
        QString value = "x";
        nowhere.get("name", [&](const QString &found) { value = found; });
        QTRY_VERIFY(value.isEmpty());
    }

    void secretsFinishStoringWhenOmargoCloses() {
        QTemporaryDir dir;
        {
            Secrets secrets(fakeSecretTool(dir.path()));
            secrets.set("first", "1", [](bool, const QString &) {});
            secrets.set("second", "2", [](bool, const QString &) {});
            QTRY_VERIFY(QFile::exists(dir.path() + "/arguments"));
        }
        QCOMPARE(read(dir.path() + "/secret-first"), "1");
        QCOMPARE(read(dir.path() + "/secret-second"), "2");
    }

    // The page the browser comes back to

    void browserLoginAnswersOnce() {
        BrowserLogin login("/back");
        QVERIFY(login.listen());
        QSignalSpy answered(&login, &BrowserLogin::answered), failed(&login, &BrowserLogin::failed);
        const QString base = QString("http://127.0.0.1:%1").arg(login.port());
        QCOMPARE(visit(QUrl(base + "/favicon.ico")), 404);
        QCOMPARE(visit(QUrl(base + "/back/more?state=" + login.state())), 404);
        QCOMPARE(answered.size() + failed.size(), 0);
        QCOMPARE(visit(QUrl(base + "/back?code=1&state=" + login.state())), 200);
        QCOMPARE(answered.size(), 1);
        QCOMPARE(answered[0][0].value<QUrlQuery>().queryItemValue("code"), "1");
        QCOMPARE(visit(QUrl(base + "/back?code=2&state=" + login.state())), 0);
        QCOMPARE(answered.size() + failed.size(), 1);
    }

    void browserLoginRefusesAWrongState() {
        for (const char *query : {"code=1&state=wrong", "code=1", "state=wrong&error=access_denied"}) {
            BrowserLogin login("/back");
            QVERIFY(login.listen());
            QSignalSpy answered(&login, &BrowserLogin::answered), failed(&login, &BrowserLogin::failed);
            QCOMPARE(visit(QUrl(QString("http://127.0.0.1:%1/back?%2").arg(login.port()).arg(query))), 400);
            QCOMPARE(answered.size(), 0);
            QCOMPARE(failed.size(), 1);
        }
    }

    void browserLoginIsForThisPcOnly() {
        BrowserLogin login("/back");
        QVERIFY(login.listen());
        QList<QHostAddress> others{QHostAddress(QHostAddress::LocalHostIPv6)};
        for (const QHostAddress &address : QNetworkInterface::allAddresses())
            if (!address.isLoopback() && !address.isLinkLocal())
                others << address;
        for (const QHostAddress &address : others) {
            QTcpSocket socket;
            socket.connectToHost(address, login.port());
            QVERIFY2(!socket.waitForConnected(500), qPrintable(address.toString()));
        }
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, login.port());
        QVERIFY(socket.waitForConnected(500));
    }

    void browserLoginGivesUp() {
        BrowserLogin login("/back");
        QVERIFY(login.listen(30));
        QSignalSpy failed(&login, &BrowserLogin::failed);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(visit(QUrl(QString("http://127.0.0.1:%1/back?code=1&state=%2").arg(login.port()).arg(login.state()))), 0);
    }

    // Model lists

    void listsKeepWhatCanSeeAndPress() {
        auto ids = [](const QList<AiModel> &models) {
            QStringList ids;
            for (const AiModel &model : models)
                ids << model.id;
            return ids;
        };
        auto data = [](const QStringList &names) {
            QJsonArray list;
            for (const QString &name : names)
                list << QJsonObject{{"id", name}};
            return QJsonObject{{"data", list}};
        };
        QCOMPARE(ids(ModelLists::openAi(data({"gpt-6.2-sol", "gpt-6.1-terra", "gpt-6.1-terra-2026-09-01", "gpt-6-luna", "gpt-4o",
                                              "gpt-image-2.6-flare", "gpt-6.2-cyber", "gpt-realtime-2.1", "gpt-live-1.2",
                                              "text-embedding-3-large", "whisper-1"}))),
                 QStringList({"gpt-6.2-sol", "gpt-6.1-terra", "gpt-6-luna"}));
        QCOMPARE(ids(ModelLists::gemini(data({"models/gemini-helium", "models/gemini-4-neon", "models/gemini-3.1-flash-image",
                                              "models/gemini-3.8-live", "models/gemini-embedding-2", "models/veo-4"}))),
                 QStringList({"gemini-helium", "gemini-4-neon"}));

        auto claude = [](const char *id, bool sees, const char *lifecycle) {
            return QJsonObject{{"id", id}, {"display_name", id}, {"lifecycle", lifecycle},
                               {"capabilities", QJsonObject{{"image_input", QJsonObject{{"supported", sees}}}}}};
        };
        QList<AiModel> claudes = ModelLists::anthropic({{"data", QJsonArray{claude("claude-opus-5-6", true, "active"),
                                                                           claude("claude-sonnet-5-5", true, "active"),
                                                                           claude("claude-sonnet-5-6", true, "active"),
                                                                           claude("claude-old", true, "deprecated"),
                                                                           claude("claude-blind", false, "active"),
                                                                           claude("claude-haiku-5-5", true, "active")}}});
        ModelLists::sortByTaste(claudes, {"^claude-sonnet-", "^claude-opus-"});
        QCOMPARE(ids(claudes), QStringList({"claude-sonnet-5-6", "claude-sonnet-5-5", "claude-opus-5-6", "claude-haiku-5-5"}));

        auto router = [](const char *id, const QJsonArray &sees, const QJsonArray &takes) {
            return QJsonObject{{"id", id}, {"architecture", QJsonObject{{"input_modalities", sees}}}, {"supported_parameters", takes}};
        };
        QCOMPARE(ids(ModelLists::openRouter({{"data", QJsonArray{router("a/good", {"text", "image"}, {"tools"}),
                                                                router("a/good:batch", {"text", "image"}, {"tools"}),
                                                                router("a/blind", {"text"}, {"tools"}),
                                                                router("a/idle", {"text", "image"}, {"top_p"})}}})),
                 QStringList({"a/good"}));

        auto mistral = [](const char *id, const char *name, bool sees, bool calls) {
            return QJsonObject{{"id", id}, {"name", name}, {"deprecation", QJsonValue::Null},
                               {"capabilities", QJsonObject{{"vision", sees}, {"function_calling", calls}}}};
        };
        QCOMPARE(ids(ModelLists::mistral({{"data", QJsonArray{mistral("mistral-5-flash", "mistral-5-flash", true, true),
                                                             mistral("mistral-flash-latest", "mistral-5-flash", true, true),
                                                             mistral("ocr", "ocr", true, false)}}})),
                 QStringList({"mistral-5-flash"}));
    }

    void llamaCppSaysWhatItsModelCan() {
        const QJsonObject one{{"data", QJsonArray{QJsonObject{{"id", "/models/some-model.gguf"}}}}};
        auto props = [](bool sees, bool calls) {
            return QJsonObject{{"modalities", QJsonObject{{"vision", sees}}}, {"chat_template_caps", QJsonObject{{"supports_tools", calls}}}};
        };
        QCOMPARE(ModelLists::llamaCpp(one, props(true, true)).value(0).name, "some-model");
        QVERIFY(ModelLists::llamaCpp(one, props(false, true)).isEmpty());
        QVERIFY(ModelLists::llamaCpp(one, props(true, false)).isEmpty());
        // Several to choose from: each says what it takes.
        auto routed = [](const char *id, const QJsonArray &sees, const char *status) {
            return QJsonObject{{"id", id}, {"architecture", QJsonObject{{"input_modalities", sees}}},
                               {"status", QJsonObject{{"value", status}}}};
        };
        const QList<AiModel> several = ModelLists::llamaCpp({{"data", QJsonArray{routed("org/blind:Q4", {"text"}, "loaded"),
                                                                                routed("org/eyes:Q4", {"text", "image"}, "unloaded")}}}, {});
        QCOMPARE(several.size(), 1);
        QCOMPARE(several[0].name, "eyes:Q4");
        QVERIFY(!several[0].loaded);
    }

    void localModelsThatFitComeFirst() {
        QList<AiModel> models{{"small", "", "", qint64(2e9), false, "", ""}, {"huge", "", "", qint64(20e9), false, "", ""},
                              {"large", "", "", qint64(6e9), false, "", ""}, {"over", "", "", qint64(9e9), false, "", ""}};
        ModelLists::sortLocal(models, qint64(8e9));
        QCOMPARE(QStringList({models[0].id, models[1].id, models[2].id, models[3].id}),
                 QStringList({"large", "small", "over", "huge"}));
        QVERIFY(models[2].note.contains("video memory"));
        QVERIFY(!models[0].note.contains("video memory"));
        ModelLists::sortLocal(models, 0);
        QCOMPARE(models[0].id, "small");
        models[3].loaded = true;
        ModelLists::sortLocal(models, qint64(8e9));
        QCOMPARE(models[0].id, "huge");
    }

    // Local servers

    void listIsStable() {
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        const QStringList order{"ollama", "llamacpp", "lmstudio", "omarchy", "custom", "chatgpt",
                                "codex", "claudecode", "antigravity", "grok", "openai", "anthropic", "gemini", "mistral", "openrouter"};
        auto ids = [&] {
            QStringList ids;
            for (const QVariant &entry : providers.list())
                ids << entry.toMap().value("id").toString();
            return ids;
        };
        QCOMPARE(ids(), order);
        for (const QString &id : order) {
            const QVariantMap entry = providers.find(id);
            QCOMPARE(entry.value("state").toString(), "checking");
            for (const char *text : {"name", "about", "privacy", "status"})
                QVERIFY2(!entry.value(text).toString().isEmpty(), qPrintable(id + " " + text));
            QVERIFY(QStringList({"local", "subscription", "key"}).contains(entry.value("kind").toString()));
        }
        providers.refresh();
        QTRY_VERIFY(!everythingShown(providers).contains("checking"));
        QCOMPARE(ids(), order);
        QVERIFY(providers.find("nonsense").isEmpty());
        QVERIFY(providers.current().isEmpty());
    }

    void aDeadPortIsKnownAtOnce() {
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QElapsedTimer clock;
        clock.start();
        providers.refresh();
        const qint64 blocked = clock.elapsed();
        while (clock.elapsed() < 2000 && (state(providers, "ollama") == "checking" || state(providers, "llamacpp") == "checking"
                                          || state(providers, "lmstudio") == "checking"))
            QTest::qWait(1);
        const qint64 known = clock.elapsed();
        QCOMPARE(state(providers, "ollama"), "missing");
        QCOMPARE(state(providers, "llamacpp"), "missing");
        QCOMPARE(state(providers, "lmstudio"), "missing");
        qInfo("refresh() returned after %lld ms, dead ports were known after %lld ms", blocked, known);
        QVERIFY2(known < 300, qPrintable(QString::number(known)));
        QVERIFY2(blocked < 50, qPrintable(QString::number(blocked)));
    }

    // Full, so it takes no more connections, as a firewall that swallows them would.
    void aSilentPortIsGivenUpInTime() {
        QTcpServer full;
        full.setListenBacklogSize(0);
        QVERIFY(full.listen(QHostAddress::LocalHost, 0));
        full.pauseAccepting();
        QList<QTcpSocket *> crowd;
        for (int i = 0; i < 8; ++i) {
            crowd << new QTcpSocket(&full);
            crowd.last()->connectToHost(QHostAddress::LocalHost, full.serverPort());
        }
        if (crowd.last()->waitForConnected(200))
            QSKIP("This system keeps accepting connections");

        Desk desk;
        desk.places.ollama = QString("http://127.0.0.1:%1").arg(full.serverPort());
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QElapsedTimer clock;
        clock.start();
        providers.refreshOne("ollama");
        while (clock.elapsed() < 2000 && state(providers, "ollama") == "checking")
            QTest::qWait(1);
        QCOMPARE(state(providers, "ollama"), "missing");
        QVERIFY2(clock.elapsed() < 300, qPrintable(QString::number(clock.elapsed())));
    }

    void ollamaOffersWhatRunsHereAndCanSee() {
        Desk desk;
        FakeServer server(ollama);
        desk.places.ollama = server.address();
        desk.videoMemory(6);
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("ollama");
        QTRY_COMPARE(state(providers, "ollama"), "ready");
        // The one that fits in 6 GiB first. Nothing from the cloud, and not even asked about.
        QCOMPARE(modelIds(providers, "ollama"), QStringList({"eyes:4b", "eyes:9b"}));
        QCOMPARE(providers.find("ollama").value("model").toString(), "eyes:4b");
        QCOMPARE(providers.find("ollama").value("leavesPc").toBool(), false);
        QCOMPARE(server.count("/api/show"), 3);
        // The same models again are no question.
        QSignalSpy changed(&providers, &Providers::changed);
        providers.refreshOne("ollama");
        QTRY_VERIFY(changed.size() > 0);
        QCOMPARE(server.count("/api/tags"), 2);
        QCOMPARE(server.count("/api/show"), 3);
    }

    void aModelThatFitsIsSuggested() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{200, "{\"models\": []}"}; });
        desk.places.ollama = server.address();
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        for (const auto &[memory, model] : {std::pair(6, "ollama pull qwen3.5:4b"), std::pair(16, "ollama pull qwen3.5:9b"),
                                            std::pair(0, "ollama pull qwen3.5:4b")}) {
            desk.videoMemory(memory);
            providers.refreshOne("ollama");
            QTRY_COMPARE(providers.find("ollama").value("command").toString(), model);
            QCOMPARE(state(providers, "ollama"), "model");
            // Without knowing the memory, it says what each of the two takes.
            const QString status = providers.find("ollama").value("status").toString();
            QCOMPARE(status.contains("Qwen3.5-4B") && status.contains("Qwen3.5-9B"), memory == 0);
            QCOMPARE(status.contains("6 GB or more") && status.contains("8 GB or more"), memory == 0);
        }
        QString why;
        providers.choose("ollama");
        QVERIFY(!providers.engine(&why));
        QVERIFY(!why.isEmpty());
    }

    void aSmallCardNextToASilentOneSaysNothing() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{200, "{\"models\": []}"}; });
        desk.places.ollama = server.address();
        desk.places.graphicsCards = desk.dir.path() + "/cards";
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        const auto suggests = [&](const char *name) { return providers.find("ollama").value("status").toString().contains(name); };
        const auto memory = [&](const char *bytes) { return write(desk.places.graphicsCards + "/card0/device/mem_info_vram_total", bytes); };
        QVERIFY(memory("6442450944") && QDir().mkpath(desk.places.graphicsCards + "/card0-DP-1"));
        providers.refreshOne("ollama");
        QTRY_VERIFY(suggests("Qwen3.5-4B") && !suggests("Qwen3.5-9B"));
        // A processor's own graphics, and an NVIDIA card that doesn't say.
        QVERIFY(memory("536870912") && QDir().mkpath(desk.places.graphicsCards + "/card1/device"));
        providers.refreshOne("ollama");
        QTRY_VERIFY(suggests("Qwen3.5-4B") && suggests("Qwen3.5-9B"));
        QVERIFY(memory("17179869184"));
        providers.refreshOne("ollama");
        QTRY_VERIFY(!suggests("Qwen3.5-4B") && suggests("Qwen3.5-9B"));
    }

    // There is one of it for each make of graphics card, and no use in it without one.
    void saysHowToGetOllama_data() {
        QTest::addColumn<QByteArrayList>("cards"); // The maker and the memory of each.
        QTest::addColumn<QStringList>("programs");
        QTest::addColumn<QString>("command");
        const QString cuda = "sudo pacman -S ollama-cuda && sudo systemctl enable --now ollama", rocm = "sudo pacman -S ollama-rocm && sudo systemctl enable --now ollama";
        const QByteArray nvidia = "0x10de", amd = "0x1002 17179869184", within = "0x1002 536870912", intel = "0x8086";
        const QStringList arch{"pacman"};
        QTest::newRow("NVIDIA") << QByteArrayList{nvidia} << arch << cuda;
        QTest::newRow("AMD") << QByteArrayList{amd} << arch << rocm;
        QTest::newRow("NVIDIA next to an AMD processor") << QByteArrayList{within, nvidia} << arch << cuda;
        QTest::newRow("only what is in an AMD processor") << QByteArrayList{within} << arch << "";
        QTest::newRow("Intel") << QByteArrayList{intel} << arch << "";
        QTest::newRow("no card") << QByteArrayList() << arch << "";
        QTest::newRow("another Linux") << QByteArrayList{nvidia} << QStringList() << "";
        QTest::newRow("here, and not running") << QByteArrayList{nvidia} << QStringList{"pacman", "ollama"} << "sudo systemctl enable --now ollama";
    }
    void saysHowToGetOllama() {
        QFETCH(QByteArrayList, cards);
        QFETCH(QStringList, programs);
        QFETCH(QString, command);
        Desk desk;
        desk.places.graphicsCards = desk.dir.path() + "/cards";
        for (qsizetype i = 0; i < cards.size(); ++i) {
            const QString card = desk.places.graphicsCards + QString("/card%1").arg(i);
            QVERIFY(write(card + "/device/vendor", cards[i].split(' ').value(0) + '\n') && QDir().mkpath(card + "-DP-1"));
            if (cards[i].contains(' '))
                QVERIFY(write(card + "/device/mem_info_vram_total", cards[i].split(' ').value(1)));
        }
        const QString bin = desk.dir.path() + "/bin";
        QVERIFY(QDir().mkpath(bin));
        for (const QString &program : programs)
            QVERIFY(write(bin + "/" + program, "#!/bin/sh\n") && QFile::setPermissions(bin + "/" + program, QFile::ReadOwner | QFile::ExeOwner));
        const QByteArray path = qgetenv("PATH");
        const auto back = qScopeGuard([&] { qputenv("PATH", path); });
        qputenv("PATH", bin.toUtf8());
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("ollama");
        QTRY_COMPARE(state(providers, "ollama"), QString("missing"));
        QCOMPARE(providers.find("ollama").value("command").toString(), command);
    }

    // For the small model that shares the graphics card with it.
    void saysWhatRunsHere() {
        Desk desk;
        FakeServer server(ollama), llama([](const Request &request) {
            if (request.url.path() == "/props")
                return Reply{200, "{\"modalities\":{\"vision\":true},\"chat_template_caps\":{\"supports_tools\":true}}"};
            return Reply{200, "{\"data\":[{\"id\":\"some.gguf\"}]}"};
        });
        desk.places.ollama = server.address();
        desk.places.llamaCpp = {llama.address(), llama.address()};
        desk.videoMemory(16);
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        desk.settings.setProvider("codex");
        QCOMPARE(providers.here().ollama, server.address());
        QVERIFY(providers.here().model.isEmpty() && qRound(providers.here().videoMemory) == 17);
        providers.choose("ollama");
        QTRY_COMPARE(state(providers, "ollama"), QString("ready"));
        Providers::Here here = providers.here();
        QVERIFY2(here.model.startsWith("eyes:") && here.isInOllama && here.context > 0, qPrintable(here.model));
        // Another program takes room too, and how much isn't up to Ollama.
        providers.choose("llamacpp");
        QTRY_COMPARE(state(providers, "llamacpp"), QString("ready"));
        here = providers.here();
        QVERIFY(here.model == "some.gguf" && !here.isInOllama && here.ollama == server.address());
        QCOMPARE(here.server, llama.address() + "/v1");
        // Ollama by its other door is still the same Ollama.
        desk.settings.setProviderOption("custom", "address", server.address() + "/v1");
        desk.settings.setProviderOption("custom", "model", "eyes:8b");
        desk.settings.setProvider("custom");
        here = providers.here();
        QVERIFY2(here.model == "eyes:8b" && here.isInOllama && here.context == 0, qPrintable(here.model));
        // One on another PC takes none, and isn't asked to decide either.
        desk.settings.setProviderOption("ollama", "address", "http://192.0.2.7:11434");
        desk.settings.setProvider("ollama");
        QCOMPARE(providers.here().ollama, server.address());
        QVERIFY(providers.here().model.isEmpty());
    }

    void llamaCppIsFoundOnItsOlderPort() {
        Desk desk;
        // Somebody's website on the first port isn't mistaken for it.
        FakeServer website([](const Request &) { return Reply{200, "{\"data\": [{\"id\": \"hello\"}]}"}; });
        FakeServer server([](const Request &request) {
            if (request.url.path() == "/props")
                return Reply{200, "{\"modalities\":{\"vision\":true},\"chat_template_caps\":{\"supports_tools\":true}}"};
            return Reply{200, "{\"data\":[{\"id\":\"some.gguf\"}]}"};
        });
        desk.places.llamaCpp = {website.address(), server.address()};
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("llamacpp");
        QTRY_COMPARE(state(providers, "llamacpp"), "ready");
        QCOMPARE(providers.find("llamacpp").value("address").toString(), server.address());
        QVERIFY(providers.engine());
        QCOMPARE(desk.built.last().address, server.address() + "/v1");
        QCOMPARE(desk.built.last().model, "some.gguf");
        QVERIFY(desk.built.last().local);
    }

    void aKeyGoesOnlyToTheLlamaCppThatAsked() {
        Desk desk;
        FakeServer website;
        FakeServer server([](const Request &request) {
            if (request.headers.value("authorization") != "Bearer my-key")
                return Reply{401, "{}"};
            if (request.url.path() == "/props")
                return Reply{200, "{\"modalities\":{\"vision\":true},\"chat_template_caps\":{\"supports_tools\":true}}"};
            return Reply{200, "{\"data\":[{\"id\":\"some.gguf\"}]}"};
        });
        desk.places.llamaCpp = {website.address(), server.address()};
        {
            Providers providers(&desk.settings, &desk.secrets, desk.places);
            providers.choose("llamacpp");
            QTRY_COMPARE(state(providers, "llamacpp"), "key");
            providers.setKey("llamacpp", "my-key");
            QTRY_COMPARE(state(providers, "llamacpp"), "ready");
        }
        // Another day it still knows which one.
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        QTRY_COMPARE(modelIds(providers, "llamacpp"), QStringList("some.gguf"));
        for (const Request &request : std::as_const(website.requests))
            QVERIFY(!request.headers.contains("authorization"));
    }

    void llamaCppStillLoadingSaysSo() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{503, "{\"error\":{\"message\":\"Loading model\"}}"}; });
        desk.places.llamaCpp = {server.address()};
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("llamacpp");
        QTRY_COMPARE(state(providers, "llamacpp"), "missing");
        QVERIFY(providers.find("llamacpp").value("status").toString().contains("loading"));
    }

    void openRouterSaysWhatThinks() {
        const auto one = [](const QJsonArray &takes) {
            return ModelLists::openAiCompatible({{"data", QJsonArray{QJsonObject{{"id", "some/model"}, {"supported_parameters", takes}}}}}).value(0).thinks;
        };
        QVERIFY(one({"tools", "reasoning"}));
        QVERIFY(!one({"tools", "temperature"}));
    }

    void lmStudioNewAndOld() {
        const QByteArray now = "{\"models\":[{\"type\":\"llm\",\"key\":\"a/eyes\",\"display_name\":\"Eyes\",\"size_bytes\":1,"
                               "\"loaded_instances\":[],\"capabilities\":{\"vision\":true,\"trained_for_tool_use\":true}},"
                               "{\"type\":\"llm\",\"key\":\"a/words\",\"capabilities\":{\"vision\":false,\"trained_for_tool_use\":true}},"
                               "{\"type\":\"embedding\",\"key\":\"a/numbers\"}]}";
        const QByteArray before = "{\"data\":[{\"id\":\"old-eyes\",\"type\":\"vlm\",\"capabilities\":[\"tool_use\"]},"
                                  "{\"id\":\"old-shy\",\"type\":\"vlm\",\"capabilities\":[]},{\"id\":\"old-words\",\"type\":\"llm\"}]}";
        bool old = false;
        FakeServer server([&](const Request &request) {
            if (!old)
                return Reply{200, now};
            // An old one answers "Unexpected endpoint" with status 200.
            return Reply{200, request.url.path() == "/api/v0/models" ? before : QByteArray("{\"error\":\"Unexpected endpoint\"}")};
        });
        Desk desk;
        desk.places.lmStudio = server.address();
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("lmstudio");
        QTRY_COMPARE(modelIds(providers, "lmstudio"), QStringList("a/eyes"));
        old = true;
        providers.refreshOne("lmstudio");
        QTRY_COMPARE(modelIds(providers, "lmstudio"), QStringList("old-eyes"));
    }

    void omarchysOwnModels() {
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        const QString folder = desk.places.omarchyState;
        providers.refreshOne("omarchy");
        QTRY_COMPARE(state(providers, "omarchy"), "missing");

        write(folder + "/status.json", "{\"models\": {}}");
        write(folder + "/list.json", "[{\"id\":\"eyes\",\"name\":\"Eyes 1\",\"kind\":\"text\",\"best\":true}]");
        providers.refreshOne("omarchy");
        QTRY_COMPARE(state(providers, "omarchy"), "model");
        QCOMPARE(providers.find("omarchy").value("command").toString(), "omarchy models use best text");

        auto status = [&](const char *unit) {
            write(folder + "/status.json", json({{"models", QJsonObject{
                {"eyes", QJsonObject{{"name", "Eyes 1"}, {"kind", "text"}, {"unit", unit}, {"endpoint", "http://127.0.0.1:11435/v1"}}},
                {"words", QJsonObject{{"name", "Words"}, {"kind", "text"}, {"unit", "active"}, {"endpoint", "http://127.0.0.1:11436/v1"}}},
                {"paint", QJsonObject{{"name", "Paint"}, {"kind", "image"}, {"unit", "active"}, {"endpoint", "http://127.0.0.1:11437/v1"}}}}}}));
        };
        write(folder + "/models/eyes.json", "{\"recipe\":{\"input\":[\"text\",\"image\"]}}");
        write(folder + "/models/words.json", "{\"recipe\":{}}");
        write(desk.places.omarchyKey, "local-key\n");
        status("inactive");
        providers.refreshOne("omarchy");
        QTRY_COMPARE(providers.find("omarchy").value("command").toString(), "omarchy models start eyes");
        status("active");
        providers.choose("omarchy");
        QTRY_COMPARE(state(providers, "omarchy"), "ready");
        QCOMPARE(modelIds(providers, "omarchy"), QStringList("eyes"));
        QVERIFY(!providers.current().value("leavesPc").toBool());
        QVERIFY(providers.engine());
        QCOMPARE(desk.built.last().address, "http://127.0.0.1:11435/v1");
        QCOMPARE(desk.built.last().key, "local-key");
        QVERIFY(!everythingShown(providers).contains("local-key"));
    }

    void privacyIsHonestAboutWhereItGoes_data() {
        QTest::addColumn<QString>("address");
        QTest::addColumn<bool>("leaves");
        QTest::addColumn<QString>("says");
        QTest::newRow("name") << "http://localhost:8000/v1" << false << "stay on this PC";
        QTest::newRow("loopback") << "http://127.0.0.1:8000/v1" << false << "stay on this PC";
        QTest::newRow("loopback 6") << "http://[::1]:8000/v1" << false << "stay on this PC";
        QTest::newRow("network") << "http://192.168.1.20:8000/v1" << true << "192.168.1.20 on your own network";
        QTest::newRow("network 6") << "http://[fd00::1]:8000/v1" << true << "on your own network";
        QTest::newRow("internet") << "https://ai.example.com/v1" << true << "go to ai.example.com.";
        QTest::newRow("in the open") << "http://ai.example.com/v1" << true << "without encryption";
        QTest::newRow("looks local") << "https://localhost.example.com/v1" << true << "go to localhost.example.com.";
        QTest::newRow("looks private") << "https://192.168.1.20.example.com/v1" << true << "example.com";
        QTest::newRow("tailnet") << "http://100.101.102.103/v1" << true << "100.101.102.103";
    }
    void privacyIsHonestAboutWhereItGoes() {
        QFETCH(QString, address);
        QFETCH(bool, leaves);
        QFETCH(QString, says);
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        desk.settings.setProviderOption("custom", "address", address);
        const QVariantMap custom = providers.find("custom");
        QCOMPARE(custom.value("leavesPc").toBool(), leaves);
        QVERIFY2(custom.value("privacy").toString().contains(says), qPrintable(custom.value("privacy").toString()));
    }

    // The sound goes along only when the AI is what hears.
    void privacySaysTheSoundOnlyWhenItGoes() {
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        const auto says = [&] { return providers.find("codex").value("privacy").toString(); };
        QVERIFY(says().contains("the sound"));
        QSignalSpy changed(&providers, &Providers::changed);
        desk.settings.setHearing("here");
        QVERIFY(says().contains("go to OpenAI") && !says().contains("sound"));
        QCOMPARE(changed.size(), 1);
        desk.settings.setView("window");
        QCOMPARE(changed.size(), 1);
    }

    void whatStaysOnThisPcNeedsNoProxy() {
        FakeServer proxy, server([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"any\"}]}"}; });
        QNetworkProxy::setApplicationProxy({QNetworkProxy::HttpProxy, "127.0.0.1", quint16(QUrl(proxy.address()).port())});
        const auto restore = qScopeGuard([] { QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy); });
        const QString address = server.address().replace("127.0.0.1", "0.0.0.0") + "/v1";
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.setAddress("custom", address);
        QTRY_COMPARE(state(providers, "custom"), "ready");
        QCOMPARE(providers.find("custom").value("leavesPc").toBool(), false);
        ChatEngine engine({address, "any", {}, "custom", true});
        engine.send({"hello", {}});
        QTRY_COMPARE(server.count("/v1/chat/completions"), 1);
        QCOMPARE(proxy.requests.size(), 0);
        for (const char *here : {"http://ai.localhost:8000", "http://[::]:8000", "http://localhost"})
            QVERIFY(JsonRequests::isThisPc(QUrl(here)));
        for (const char *elsewhere : {"http://localhost.example.com", "http://192.168.1.20:8000", "http://notlocalhost"})
            QVERIFY(!JsonRequests::isThisPc(QUrl(elsewhere)));
    }

    // It works, as long as the user knows what to ask for.
    void aServerWithoutAListGetsAName() {
        bool lists = false;
        FakeServer server([&](const Request &) { return lists ? Reply{200, "{\"data\":[{\"id\":\"other\"}]}"} : Reply{404, "{}"}; });
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("custom");
        providers.setAddress("custom", server.address());
        QTRY_COMPARE(state(providers, "custom"), "model");
        QVERIFY(providers.current().value("byName").toBool());
        QVERIFY(!providers.engine());
        providers.setModel("custom", "some-vl");
        QCOMPARE(state(providers, "custom"), "ready");
        // Still, for a slip in the name.
        QVERIFY(providers.current().value("byName").toBool());
        QVERIFY(providers.engine());
        QCOMPARE(desk.built.last().model, "some-vl");
        lists = true;
        providers.refreshOne("custom");
        QTRY_VERIFY(!providers.current().value("byName").toBool());
    }

    void anotherServerNeedsAnotherYes() {
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.setAddress("custom", "http://192.168.1.20:8000/v1");
        desk.settings.setConsented("custom", true);
        // Only where on the same server is no news.
        providers.setAddress("custom", "http://192.168.1.20:8000/v2");
        QVERIFY(desk.settings.consented("custom"));
        providers.setAddress("custom", "https://ai.example.com/v1");
        QVERIFY(!desk.settings.consented("custom"));
    }

    void fastModeIsForAPlanThatHasIt() {
        Desk desk;
        desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        desk.places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(0, context, [done] {
                done({{"quick", "Quick", true, true, "", true}, {"usual", "Usual", true, false, "", false}});
            });
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("codex");
        QTRY_VERIFY(providers.engine());
        QVERIFY(providers.current().value("canBeFast").toBool() && !providers.current().value("fast").toBool());
        QVERIFY(!desk.built.last().fast);
        providers.setFast("codex", true);
        QVERIFY(providers.current().value("fast").toBool());
        QVERIFY(providers.engine() && desk.built.last().fast);
        // Another model without it gets no fast mode, and the choice stays for later.
        providers.setModel("codex", "usual");
        QVERIFY(!providers.current().value("canBeFast").toBool() && providers.current().value("fast").toBool());
        QVERIFY(providers.engine() && !desk.built.last().fast);
        // A key pays by use, so it isn't offered there.
        QVERIFY(!providers.find("openai").value("canBeFast").toBool());
    }

    void anotherModelTakesOverTheConversation() {
        Desk desk;
        desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        desk.places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(0, context, [done] {
                done({{"quick", "Quick", true, true, "", true, true}, {"usual", "Usual", true, false, "", false}});
            });
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("codex");
        QTRY_VERIFY(providers.engine());
        const QPointer<FakeEngine> engine = static_cast<FakeEngine *>(providers.engine());
        engine->goesOn = true;
        QSignalSpy engineChanged(&providers, &Providers::engineChanged);

        providers.setFast("codex", true);
        QCOMPARE(engine->wentOn, QStringList({"quick fast hears"}));

        // A turn that is running ends as it began, also in what it can take.
        engine->working = true;
        providers.setModel("codex", "usual");
        QCOMPARE(providers.engine(), engine);
        QCOMPARE(engine->wentOn.size(), 1);
        QVERIFY(providers.hears() && !providers.current().value("hears").toBool());
        engine->working = false;
        QSignalSpy changed(&providers, &Providers::changed);
        emit engine->turnFinished("Done.");
        QTRY_COMPARE(engine->wentOn.value(1), "usual");
        QVERIFY(!changed.isEmpty() && !providers.hears());

        // And changed back again before it was done, there is nothing to take over.
        engine->working = true;
        providers.setModel("codex", "quick");
        providers.setModel("codex", "usual");
        engine->working = false;
        QCOMPARE(providers.engine(), engine);
        QCOMPARE(engine->wentOn.size(), 2);
        QCOMPARE(desk.built.size(), 1);
        QCOMPARE(engineChanged.size(), 0);

        // Another AI knows nothing of it.
        desk.save("openai", "key-openai");
        providers.choose("openai");
        QCOMPARE(engineChanged.size(), 1);
        QTRY_VERIFY(!engine);
    }

    void codexStartsWithTheSmartest() {
        for (const bool there : {true, false}) {
            Desk desk;
            desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
                QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
            };
            desk.places.codexModels = [there](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
                QTimer::singleShot(0, context, [there, done] {
                    done({{"gpt-6.1-terra", "Terra", true, true, {}}, {there ? "gpt-6.3-astra" : "gpt-6.3-other", "Another", true, false, {}},
                          {"gpt-6.2-sol", "Sol", true, false, {}}});
                });
            };
            Providers providers(&desk.settings, &desk.secrets, desk.places);
            providers.choose("codex");
            QTRY_COMPARE(modelIds(providers, "codex").size(), 3);
            QCOMPARE(providers.current().value("model").toString(), there ? "gpt-6.3-astra" : "gpt-6.2-sol");
        }
    }

    // One that is stopped ends without a word, and from then on the chosen one hears.
    void whoHearsNowIsTold() {
        Desk desk;
        desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        desk.places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(0, context, [done] { done({{"quick", "Quick", true, true, "", true, true}, {"usual", "Usual", true, false, "", false}}); });
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("codex");
        QTRY_VERIFY(providers.engine());
        QCOMPARE(providers.property("hearsNow"), QVariant(true));
        FakeEngine *engine = static_cast<FakeEngine *>(providers.engine());
        engine->goesOn = true;
        engine->working = true;
        providers.setModel("codex", "usual");
        QVERIFY(!providers.current().value("hears").toBool());
        QCOMPARE(providers.property("hearsNow"), QVariant(true));
        QSignalSpy changed(&providers, &Providers::changed);
        engine->working = false;
        QTRY_VERIFY(!changed.isEmpty());
        QCOMPARE(providers.property("hearsNow"), QVariant(false));
    }

    void onlyTheLastLookAsksCodexForItsModels() {
        Desk desk;
        int lists = 0;
        desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        desk.places.codexModels = [&](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            ++lists;
            QTimer::singleShot(0, context, [done] { done({}); });
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        for (int i = 0; i < 3; ++i)
            providers.refreshOne("codex");
        QTRY_COMPARE(state(providers, "codex"), "model");
        QCOMPARE(lists, 1);
    }

    void whatIsTypedBecomesAnAddress() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"any\"}]}"}; });
        const QString host = server.address();
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        for (const QString &typed : {host.mid(7), " " + host + "/ ", host + "/v1/", host + "/v1/chat/completions",
                                     "http://name:password@" + host.mid(7) + "/v1?key=1#x"}) {
            providers.setAddress("custom", "");
            providers.setAddress("custom", typed);
            QCOMPARE(providers.find("custom").value("address").toString(), host + "/v1");
        }
        QTRY_COMPARE(state(providers, "custom"), "ready");
        QCOMPARE(server.requests.last().url.path(), "/v1/models");
        providers.setAddress("ollama", host + "/v1");
        QCOMPARE(providers.find("ollama").value("address").toString(), host);
        // Nonsense changes nothing but what the user reads.
        for (const char *wrong : {"file:///etc/passwd", "http://", "not an address"}) {
            providers.setAddress("custom", wrong);
            QCOMPARE(state(providers, "custom"), "missing");
            QCOMPARE(desk.settings.providerOption("custom", "address"), host + "/v1");
        }
    }

    void aKeyStaysWithItsServer() {
        FakeServer first([](const Request &request) {
            return request.headers.value("authorization") == "Bearer first-key" ? Reply{200, "{\"data\":[{\"id\":\"any\"}]}"} : Reply{401, "{}"};
        });
        FakeServer second([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"other\"}]}"}; });
        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        // Filled in before the address, it is for the server that comes next.
        providers.setKey("custom", " first-key\n");
        QTRY_COMPARE(desk.secrets.values.value("custom"), "first-key");
        providers.setAddress("custom", first.address());
        QTRY_COMPARE(state(providers, "custom"), "ready");
        providers.setAddress("custom", second.address());
        QTRY_COMPARE(modelIds(providers, "custom"), QStringList("other"));
        for (const Request &request : std::as_const(second.requests))
            QVERIFY(!request.headers.contains("authorization"));
        QTRY_VERIFY(!desk.secrets.values.contains("custom"));
        providers.setAddress("custom", first.address());
        QTRY_COMPARE(state(providers, "custom"), "key");
        // Not even when the keyring is still busy with it.
        second.requests.clear();
        providers.setKey("custom", "first-key");
        providers.setAddress("custom", second.address());
        QTRY_COMPARE(modelIds(providers, "custom"), QStringList("other"));
        QTest::qWait(50);
        for (const Request &request : std::as_const(second.requests))
            QVERIFY(!request.headers.contains("authorization"));
        QVERIFY(!desk.secrets.values.contains("custom"));
    }

    // Keys

    void nothingIsAskedWithoutAKey() {
        Desk desk;
        FakeServer server;
        desk.places.openAi = desk.places.anthropic = desk.places.gemini = desk.places.mistral = desk.places.openRouter = server.address();
        desk.settings.setProvider("anthropic");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        for (const char *id : {"openai", "anthropic", "gemini", "mistral"})
            QTRY_COMPARE(state(providers, id), "key");
        QTRY_COMPARE(state(providers, "openrouter"), "signin");
        QTRY_COMPARE(state(providers, "chatgpt"), "signin");
        QString why;
        QVERIFY(!providers.engine(&why));
        QVERIFY(!why.isEmpty());
        QTest::qWait(50);
        QCOMPARE(server.requests.size(), 0);
        QCOMPARE(desk.secrets.reads, QStringList());
    }

    // A request can wait for it, rather than be asked again.
    void saysWhenItIsKnown() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"claude-sonnet-5-6\"},{\"id\":\"gpt-6.1-terra\"}]}"}; });
        desk.places.openAi = desk.places.anthropic = server.address();
        desk.save("openai", "key-openai");
        desk.save("anthropic", "key-anthropic");
        desk.settings.setProvider("anthropic");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        QVERIFY(providers.isLooking() && !providers.engine());
        int told = 0;
        providers.whenKnown([&] { told += providers.engine() ? 1 : 100; });
        QCOMPARE(told, 0);
        QTRY_COMPARE(told, 1);
        QVERIFY(!providers.isLooking());
        providers.whenKnown([&] { ++told; });
        QCOMPARE(told, 2);
        // One that has only a key so far: asking for it is what has it read.
        QTRY_COMPARE(state(providers, "openai"), "ready");
        desk.settings.setProvider("openai");
        QVERIFY(!providers.engine() && providers.isLooking());
        providers.whenKnown([&] { told += providers.engine() ? 1 : 100; });
        QTRY_COMPARE(told, 3);
    }

    void theKeyringIsReadOnlyWhenItMatters() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"claude-sonnet-5-6\"},{\"id\":\"gpt-6.1-terra\"}]}"}; });
        desk.places.openAi = desk.places.anthropic = server.address();
        desk.save("openai", "key-openai");
        desk.save("anthropic", "key-anthropic");
        desk.settings.setProvider("anthropic");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        providers.refresh();
        QTRY_COMPARE(modelIds(providers, "anthropic"), QStringList({"claude-sonnet-5-6", "gpt-6.1-terra"}));
        QTRY_COMPARE(state(providers, "openai"), "ready");
        QCOMPARE(desk.secrets.reads, QStringList("anthropic"));
        QCOMPARE(server.requests[0].headers.value("authorization"), "Bearer key-anthropic");
        QCOMPARE(server.requests[0].headers.value("anthropic-version"), "2026-10-21");
        // Shown in the settings: now it is needed.
        providers.refreshOne("openai");
        QTRY_COMPARE(modelIds(providers, "openai"), QStringList("gpt-6.1-terra"));
        QCOMPARE(server.requests.size(), 2); // Two refreshes at once were one question.
        providers.refresh();
        QTRY_COMPARE(server.requests.size(), 4);
        QCOMPARE(desk.secrets.reads, QStringList({"anthropic", "openai"}));
    }

    void aKeyIsSavedAndNeverShown() {
        const QString key = "sk-test-0123456789";
        Desk desk;
        bool refused = false;
        FakeServer server([&](const Request &request) {
            if (refused)
                return Reply{401, "{\"error\":\"bad key " + request.headers.value("authorization") + "\"}"};
            return Reply{200, "{\"data\":[{\"id\":\"gpt-6.1-terra\"},{\"id\":\"gpt-6.2-sol\"}]}"};
        });
        desk.places.openAi = server.address();
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("openai");
        QSignalSpy engineChanged(&providers, &Providers::engineChanged);
        providers.setKey("openai", key);
        // Looking again while it is being saved doesn't lose it.
        providers.refresh();
        QTRY_COMPARE(state(providers, "openai"), "ready");
        QCOMPARE(desk.secrets.values.value("openai"), key);
        QVERIFY(engineChanged.size() > 0);
        QVERIFY(providers.engine());
        QCOMPARE(desk.built.last().key, key);
        QCOMPARE(desk.built.last().model, "gpt-6.1-terra");

        refused = true;
        providers.refreshOne("openai");
        QTRY_COMPARE(state(providers, "openai"), "key");
        QVERIFY(!everythingShown(providers).contains(key));
        desk.settings.save();
        QVERIFY(!read(desk.dir.path() + "/settings.json").contains(key.toUtf8()));

        providers.removeKey("openai");
        QTRY_VERIFY(!desk.secrets.values.contains("openai"));
        QString why;
        QVERIFY(!providers.engine(&why));
        QVERIFY(!why.contains(key));

        providers.setKey("openai", "two words");
        QCOMPARE(state(providers, "openai"), "key");
        QVERIFY(!desk.secrets.values.contains("openai"));
    }

    void aLockedKeyringIsNoLostKey() {
        Desk desk;
        FakeServer server([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"mistral-5-flash\",\"capabilities\":"
                                                                  "{\"vision\":true,\"function_calling\":true}}]}"}; });
        desk.places.mistral = server.address();
        desk.save("mistral", "key-mistral");
        desk.settings.setProvider("mistral");
        desk.secrets.locked = true;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        QTRY_COMPARE(state(providers, "mistral"), "key");
        QCOMPARE(server.requests.size(), 0);
        desk.secrets.locked = false;
        // Asking for the engine tries again by itself.
        QSignalSpy engineChanged(&providers, &Providers::engineChanged);
        QVERIFY(!providers.engine());
        QTRY_COMPARE(engineChanged.size(), 1);
        QVERIFY(providers.engine());
        QCOMPARE(desk.built.last().key, "key-mistral");
    }

    void noNetworkIsNoReasonToAskForAKey() {
        Desk desk;
        desk.save("gemini", "key-gemini");
        desk.settings.setProvider("gemini");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        QTRY_VERIFY(providers.find("gemini").value("status").toString().contains("reached"));
        QCOMPARE(state(providers, "gemini"), "ready");
        QVERIFY(providers.engine());
        QCOMPARE(desk.built.last().model, "gemini-helium");
    }

    // The engine

    void theEngineStaysUntilSomethingChanges() {
        Desk desk;
        desk.videoMemory(6);
        auto server = std::make_unique<FakeServer>(ollama);
        desk.places.ollama = server->address();
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QString why;
        QVERIFY(!providers.engine(&why));
        QVERIFY(!why.isEmpty());

        QSignalSpy engineChanged(&providers, &Providers::engineChanged);
        providers.choose("ollama");
        QTRY_COMPARE(engineChanged.size(), 1);
        QCOMPARE(desk.built.size(), 0); // Only when it is asked for.
        QPointer<Engine> engine = providers.engine(&why);
        QVERIFY(engine);
        QVERIFY(why.isEmpty());
        QCOMPARE(desk.built.last().address, server->address() + "/v1");

        QSignalSpy changed(&providers, &Providers::changed);
        providers.refreshOne("ollama");
        QTRY_VERIFY(changed.size() > 0);
        desk.settings.setInstructions("Be brief.");
        QCOMPARE(providers.engine(), engine);

        // The server is off for a moment: the conversation survives that.
        const QString address = server->address();
        server->close();
        providers.refreshOne("ollama");
        QTRY_COMPARE(state(providers, "ollama"), "missing");
        QVERIFY(!providers.engine(&why));
        QVERIFY(!why.isEmpty());
        QVERIFY(engine);
        QCOMPARE(engineChanged.size(), 1);

        FakeServer other(ollama);
        providers.setAddress("ollama", other.address());
        QCOMPARE(engineChanged.size(), 2);
        QTRY_COMPARE(engineChanged.size(), 3);
        QTRY_VERIFY(!engine);
        engine = providers.engine();
        QVERIFY(engine);
        providers.setModel("ollama", "eyes:9b");
        QCOMPARE(engineChanged.size(), 4);
        QVERIFY(providers.engine() != engine);
        QCOMPARE(desk.built.last().model, "eyes:9b");
        QCOMPARE(desk.built.size(), 3);
        QTRY_VERIFY(!engine);
    }

    void aListThatComesLaterEndsNoConversation() {
        Desk desk;
        bool there = false;
        FakeServer server([&](const Request &) {
            return there ? Reply{200, "{\"data\":[{\"id\":\"gpt-6.1-terra\"},{\"id\":\"gpt-6.2-terra\"}]}"} : Reply{500, "{}"};
        });
        desk.places.openAi = server.address();
        desk.save("openai", "key-openai");
        desk.settings.setProvider("openai");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refresh();
        QTRY_COMPARE(state(providers, "openai"), "ready");
        QVERIFY(providers.engine());
        QSignalSpy engineChanged(&providers, &Providers::engineChanged);
        there = true;
        providers.refreshOne("openai");
        QTRY_COMPARE(modelIds(providers, "openai").size(), 2);
        QCOMPARE(providers.current().value("model").toString(), desk.built.last().model);
        QCOMPARE(engineChanged.size(), 0);
    }

    void aChoiceIsRemembered() {
        Desk desk;
        desk.videoMemory(6);
        bool gone = false;
        FakeServer server([&](const Request &request) {
            Reply reply = ollama(request);
            if (gone && request.url.path() == "/api/tags")
                reply.body.replace("eyes:9b", "eyes:8b");
            return reply;
        });
        desk.places.ollama = server.address();
        {
            Providers providers(&desk.settings, &desk.secrets, desk.places);
            providers.choose("ollama");
            providers.setModel("ollama", "eyes:9b");
            QTRY_COMPARE(state(providers, "ollama"), "ready");
        }
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        gone = true;
        providers.refresh();
        QTRY_COMPARE(state(providers, "ollama"), "model");
        QCOMPARE(providers.current().value("model").toString(), "eyes:9b");
        const QVariantMap first = providers.current().value("models").toList().value(0).toMap();
        QCOMPARE(first.value("id").toString(), "eyes:9b");
        QCOMPARE(first.value("fits").toBool(), false);
        QVERIFY(!providers.engine());
        gone = false;
        QTRY_COMPARE(state(providers, "ollama"), "ready");
        QCOMPARE(desk.settings.providerOption("ollama", "model"), "eyes:9b");
        // And given up again.
        providers.setModel("ollama", "");
        QCOMPARE(providers.current().value("model").toString(), "eyes:4b");
    }

    void everyProviderGetsItsOwnKindOfEngine() {
        FakeServer server([](const Request &request) {
            if (request.url.path().startsWith("/api/"))
                return ollama(request);
            return Reply{200, "{\"data\":[{\"id\":\"any\",\"capabilities\":{\"vision\":true,\"function_calling\":true}},"
                              "{\"id\":\"gpt-6.1-terra\"},{\"id\":\"models/gemini-helium\"}]}"};
        });
        Desk desk;
        desk.places.engine = nullptr;
        desk.places.ollama = desk.places.openAi = desk.places.anthropic = desk.places.gemini = desk.places.mistral
            = desk.places.openRouter = server.address();
        desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "plus"); });
        };
        desk.places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(0, context, [done] {
                done({{"blind", "Blind", false, false, ""}, {"slow", "Slow", true, false, ""}, {"usual", "", true, true, ""}});
            });
        };
        for (const char *id : {"openai", "anthropic", "gemini", "mistral", "openrouter"})
            desk.save(id, "key");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        auto engine = [&](const QString &id) {
            providers.choose(id);
            Engine *engine = nullptr;
            QString why;
            [&] { QTRY_VERIFY2((engine = providers.engine(&why)), qPrintable(id + ": " + why)); }();
            return engine;
        };
        QVERIFY(dynamic_cast<ChatEngine *>(engine("ollama")));
        QVERIFY(dynamic_cast<ResponsesEngine *>(engine("openai")));
        QVERIFY(dynamic_cast<AnthropicEngine *>(engine("anthropic")));
        QVERIFY(dynamic_cast<ChatEngine *>(engine("gemini")));
        QVERIFY(dynamic_cast<ChatEngine *>(engine("mistral")));
        QVERIFY(dynamic_cast<ChatEngine *>(engine("openrouter")));
        QVERIFY(dynamic_cast<CodexEngine *>(engine("codex")));
        QCOMPARE(modelIds(providers, "codex"), QStringList({"usual", "slow"}));
        QVERIFY(providers.find("codex").value("leavesPc").toBool());
    }

    // The ones that are used through a program of their maker, with a plan.
    void programsWithAPlan() {
        Desk desk;
        desk.places.engine = nullptr;
        ProgramEngine::Account account;
        QStringList asked;
        desk.places.programAccount = [&](const QString &id, ProgramEngine::Look far, QObject *context, const ProgramEngine::Told &told) {
            asked << id + (far == ProgramEngine::Look::Account ? " all" : " here");
            ProgramEngine::Account answer = account;
            // What takes a word with their makers isn't asked for a list.
            answer.unasked = answer.installed && id != "claudecode" && far == ProgramEngine::Look::Here;
            QTimer::singleShot(0, context, [told, answer] { told(answer); });
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        const QStringList ids{"claudecode", "antigravity", "grok"};
        const QHash<QString, QString> commands{{"claudecode", "claude auth login"}, {"antigravity", "agy"}, {"grok", "grok login"}};
        const QHash<QString, QString> makers{{"claudecode", "Anthropic"}, {"antigravity", "Google"}, {"grok", "xAI"}};

        providers.refresh();
        for (const QString &id : ids) {
            QTRY_COMPARE(state(providers, id), "missing");
            const QVariantMap entry = providers.find(id);
            QCOMPARE(entry.value("kind").toString(), "subscription");
            QCOMPARE(entry.value("maker").toString(), makers[id]);
            QCOMPARE(entry.value("keeps").toBool(), id != "claudecode");
            QVERIFY(entry.value("leavesPc").toBool() && !entry.value("canBeFast").toBool() && entry.value("privacy").toString().contains(makers[id]));
            QVERIFY(asked.contains(id + " here"));
        }

        account = {true};
        for (const QString &id : ids) {
            providers.refreshOne(id);
            QTRY_COMPARE(state(providers, id), "signin");
            QCOMPARE(providers.find(id).value("command").toString(), commands[id]);
            QVERIFY(asked.contains(id + " all"));
            QSignalSpy told(&providers, &Providers::signInFinished);
            providers.signIn(id);
            QVERIFY(!told[0][1].toBool() && told[0][2].toString().contains(commands[id]));
        }

        // Without an answer nobody knows whether they are signed in, and a request will show it.
        const auto says = [&](const QString &id) { return providers.find(id).value("status").toString(); };
        for (const QString &id : ids) {
            for (const auto &[trouble, proof, words] : {std::tuple(ProgramEngine::Trouble::Silent, "unsure", "doesn't get an answer right now"),
                                                        std::tuple(ProgramEngine::Trouble::Limit, "limited", "is used up for now")}) {
                account.trouble = trouble;
                providers.refreshOne(id);
                QTRY_COMPARE(state(providers, id), "ready");
                QTRY_COMPARE(providers.find(id).value("proof").toString(), proof);
                QVERIFY2(says(id).contains(words), qPrintable(says(id)));
            }
            account.trouble = ProgramEngine::Trouble::Unfit;
            providers.refreshOne(id);
            QTRY_COMPARE(state(providers, id), "missing");
            QVERIFY2(says(id).startsWith("This version of "), qPrintable(says(id)));
        }

        account = {true, true, false, "Max", {{"best", "Best", "Thinks"}, {"small", "Small", ""}}};
        providers.refresh();
        // Nobody said more than that it is there. The user can choose it all the same.
        QTRY_COMPARE(state(providers, "grok"), "ready");
        QCOMPARE(providers.find("grok").value("proof").toString(), "saved");
        QCOMPARE(providers.find("grok").value("model").toString(), "");
        QCOMPARE(providers.find("grok").value("status").toString(), "Grok is on this PC.");
        for (const QString &id : ids) {
            providers.choose(id);
            QTRY_COMPARE(modelIds(providers, id), QStringList({"best", "small"}));
            QCOMPARE(state(providers, id), "ready");
            QCOMPARE(providers.find(id).value("model").toString(), "best");
            QCOMPARE(providers.find(id).value("proof").toString(), "found");
            QVERIFY(providers.find(id).value("status").toString().contains("with your Max plan"));
            Engine *engine = providers.engine();
            QVERIFY(id == "claudecode" ? !!dynamic_cast<ClaudeEngine *>(engine)
                                       : id == "antigravity" ? !!dynamic_cast<AntigravityEngine *>(engine) : !!dynamic_cast<GrokEngine *>(engine));
        }

        // Without a list the program chooses.
        account.models.clear();
        Providers another(&desk.settings, &desk.secrets, desk.places);
        another.refreshOne("grok");
        QTRY_COMPARE(state(another, "grok"), "ready");
        QCOMPARE(modelIds(another, "grok"), QStringList());
        QVERIFY(another.engine());
    }

    // Not always what the program itself would take, and that one when it has no other.
    void aPlanStartsWithAGoodModel_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QStringList>("there");
        QTest::addColumn<QString>("first");
        QTest::newRow("claude") << "claudecode" << QStringList{"default", "opus", "sonnet[1m]", "sonnet", "haiku"} << "sonnet";
        QTest::newRow("google") << "antigravity" << QStringList{"gemini-4-neon", "gemini-4-carbon", "gemini-helium"} << "gemini-helium";
        QTest::newRow("google, by effort") << "antigravity" << QStringList{"gemini-4-neon-high", "gemini-helium-high", "gemini-helium-medium"} << "gemini-helium-medium";
        QTest::newRow("grok") << "grok" << QStringList{"grok-4.7", "grok-4.7-build-fast", "grok-4.6"} << "grok-4.7-build-fast";
        QTest::newRow("grok, a newer one") << "grok" << QStringList{"grok-4.8", "grok-4.7-build-fast", "grok-4.8-build-fast"} << "grok-4.8-build-fast";
        QTest::newRow("none of them") << "claudecode" << QStringList{"default", "haiku"} << "default";
    }
    void aPlanStartsWithAGoodModel() {
        QFETCH(QString, id);
        QFETCH(QStringList, there);
        QFETCH(QString, first);
        Desk desk;
        ProgramEngine::Account account{true, true, false, "Max", {}};
        for (const QString &model : there)
            account.models << ProgramEngine::Model{model, model, {}};
        desk.places.programAccount = [&](const QString &, ProgramEngine::Look, QObject *context, const ProgramEngine::Told &told) {
            QTimer::singleShot(0, context, [told, account] { told(account); });
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose(id);
        QTRY_COMPARE(modelIds(providers, id), there);
        QCOMPARE(providers.current().value("model").toString(), first);
        // What somebody chose stays.
        providers.setModel(id, there.last());
        providers.refreshOne(id);
        QTRY_COMPARE(state(providers, id), "ready");
        QCOMPARE(providers.current().value("model").toString(), there.last());
    }

    // ChatGPT

    void signsInWithChatGpt() {
        Desk desk;
        FakeOpenAi openAi;
        desk.places.chatGpt = openAi.places();
        desk.places.openAi = openAi.server.address() + "/v1";
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.choose("chatgpt");
        QTRY_COMPARE(state(providers, "chatgpt"), "signin");
        QSignalSpy finished(&providers, &Providers::signInFinished);
        providers.signIn("chatgpt");

        QCOMPARE(openAi.asked("client_id"), "dynamic_agent_client");
        QCOMPARE(openAi.asked("agent_name_hint"), "Omargo");
        QCOMPARE(openAi.asked("scope"), kPlanScopes);
        QCOMPARE(openAi.asked("resource"), "https://api.openai.com/v1");
        QCOMPARE(openAi.asked("response_type"), "code");
        QCOMPARE(openAi.asked("code_challenge_method"), "S256");
        QVERIFY(QRegularExpression("^http://127\\.0\\.0\\.1:\\d+/auth/callback$").match(openAi.asked("redirect_uri")).hasMatch());
        const QString host = openAi.asked("ext_agent_host_id");
        QVERIFY(QRegularExpression("^urn:uuid:[0-9a-f-]{36}$").match(host).hasMatch());

        QCOMPARE(openAi.agree(), 200);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY2(finished[0][1].toBool(), qPrintable(finished[0][2].toString()));
        QTRY_COMPARE(modelIds(providers, "chatgpt"), QStringList({"gpt-6.2-sol", "gpt-6.3-astra", "gpt-6.1-terra"}));
        const QVariantMap now = providers.current();
        QCOMPARE(now.value("state").toString(), "ready");
        QCOMPARE(now.value("status").toString(), "Using ChatGPT plan");
        QCOMPARE(now.value("model").toString(), "gpt-6.3-astra"); // The smartest, wherever it is in the list.
        QCOMPARE(now.value("account").toString(), "sam@example.com");
        QVERIFY(providers.engine());
        QVERIFY(desk.built.last().key.isEmpty());

        // Tokens are in the keyring and nowhere else.
        QVERIFY(desk.secrets.values.value("chatgpt").contains("refresh-0"));
        desk.settings.save();
        const QByteArray settings = read(desk.dir.path() + "/settings.json");
        for (const char *token : {"refresh-0", "access-0", "sam@"})
            QVERIFY(!settings.contains(token));
        QVERIFY(!everythingShown(providers).contains("access-0"));

        // Signed out here and there; the next sign-in is the same app on the same PC.
        QPointer<Engine> engine = providers.engine();
        providers.signOut("chatgpt");
        QTRY_COMPARE(state(providers, "chatgpt"), "signin");
        QTRY_VERIFY(!engine);
        QTRY_COMPARE(openAi.revoked, 1);
        QTRY_VERIFY(!desk.secrets.values.contains("chatgpt"));
        providers.signIn("chatgpt");
        QCOMPARE(openAi.asked("client_id"), "oaiapp_1");
        QCOMPARE(openAi.asked("agent_name_hint"), "");
        QCOMPARE(openAi.asked("ext_agent_host_id"), host);
        QCOMPARE(openAi.agree(), 200);
        QTRY_COMPARE(state(providers, "chatgpt"), "ready");
    }

    void chatGptRefusesWhatDoesNotBelong() {
        Desk desk;
        FakeOpenAi openAi;
        ChatGptLogin login(&desk.settings, &desk.secrets, openAi.places());
        QSignalSpy finished(&login, &ChatGptLogin::finished);

        login.signIn();
        QCOMPARE(visit(withQuery(QUrl(openAi.asked("redirect_uri")), {{"code", "code-1"}, {"state", "wrong"}, {"client_id", "oaiapp_1"}})), 400);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(openAi.server.count("/token"), 0);

        login.signIn();
        QCOMPARE(visit(withQuery(QUrl(openAi.asked("redirect_uri")), {{"error", "access_denied"}, {"state", openAi.asked("state")}})), 200);
        QCOMPARE(finished.size(), 2);

        login.signIn(); // No client ID came along.
        QCOMPARE(visit(withQuery(QUrl(openAi.asked("redirect_uri")), {{"code", "code-1"}, {"state", openAi.asked("state")}})), 200);
        QCOMPARE(finished.size(), 3);
        QCOMPARE(openAi.server.count("/token"), 0);

        openAi.wrongNonce = true;
        login.signIn();
        openAi.agree();
        QTRY_COMPARE(finished.size(), 4);

        login.signIn();
        login.cancel();
        QCOMPARE(finished.size(), 5);
        for (const auto &outcome : finished)
            QVERIFY(!outcome[0].toBool());
        QVERIFY(!login.signedIn());
        QVERIFY(desk.secrets.values.isEmpty());
    }

    void chatGptNeedsPermissionForThePlan() {
        Desk desk;
        FakeOpenAi openAi;
        ChatGptLogin login(&desk.settings, &desk.secrets, openAi.places());
        QSignalSpy finished(&login, &ChatGptLogin::finished);
        openAi.scopes = "openid profile email offline_access";
        login.signIn();
        QCOMPARE(openAi.asked("prompt"), "");
        openAi.agree();
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(!finished[0][0].toBool());
        QVERIFY(!login.signedIn());
        // The same registration, with the question put to the user again.
        openAi.scopes = kPlanScopes;
        login.signIn();
        QCOMPARE(openAi.asked("client_id"), "oaiapp_1");
        QCOMPARE(openAi.asked("prompt"), "consent");
        openAi.agree();
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(finished[1][0].toBool());
    }

    void chatGptNoticesAnotherAccount() {
        Desk desk;
        FakeOpenAi openAi;
        ChatGptLogin login(&desk.settings, &desk.secrets, openAi.places());
        QSignalSpy finished(&login, &ChatGptLogin::finished);
        login.signIn();
        openAi.agree();
        QTRY_VERIFY(login.signedIn());
        login.signOut();
        openAi.account = "user-2";
        login.signIn();
        openAi.agree();
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(!finished[1][0].toBool());
        // Once more, now as somebody new.
        login.signIn();
        QCOMPARE(openAi.asked("client_id"), "dynamic_agent_client");
        openAi.agree();
        QTRY_COMPARE(finished.size(), 3);
        QVERIFY(finished[2][0].toBool());
        QCOMPARE(desk.settings.providerOption("chatgpt", "account"), "user-2");
    }

    void chatGptRenewsOnceForEverybody() {
        Desk desk;
        FakeOpenAi openAi;
        openAi.lifetime = 60; // As good as over, so every question needs a new one.
        ChatGptLogin login(&desk.settings, &desk.secrets, openAi.places());
        login.signIn();
        openAi.agree();
        QTRY_VERIFY(login.signedIn());
        const int before = openAi.server.count("/token");

        QStringList tokens;
        bool saved = true;
        for (int i = 0; i < 5; ++i)
            login.token([&](const QString &token, const QString &) {
                tokens << token;
                // The new one is in the keyring before anybody uses this.
                saved = saved && desk.secrets.values.value("chatgpt").contains("refresh-1");
            });
        QTRY_COMPARE(tokens.size(), 5);
        QCOMPARE(openAi.server.count("/token") - before, 1);
        QCOMPARE(tokens.count("access-1"), 5);
        QVERIFY(saved);
        const Request &renewal = openAi.server.requests.last();
        QCOMPARE(renewal.field("client_id"), "oaiapp_1");
        QCOMPARE(renewal.field("resource"), "https://api.openai.com/v1");

        // And the next one is asked for with the renewed one. The server refuses any other.
        openAi.lifetime = 3600;
        login.token([&](const QString &token, const QString &) { tokens << token; });
        QTRY_COMPARE(tokens.size(), 6);
        QCOMPARE(tokens.last(), "access-2");
        login.token([&](const QString &token, const QString &) { tokens << token; });
        QCOMPARE(tokens.size(), 7); // Good for an hour: at once.
        QCOMPARE(openAi.server.count("/token") - before, 2);

        // After a restart it goes on from the keyring.
        ChatGptLogin later(&desk.settings, &desk.secrets, openAi.places());
        QVERIFY(later.signedIn());
        later.token([&](const QString &token, const QString &) { tokens << token; });
        later.token([&](const QString &token, const QString &) { tokens << token; });
        QTRY_COMPARE(tokens.size(), 9);
        QCOMPARE(tokens.last(), "access-3");
        QCOMPARE(desk.secrets.reads.count("chatgpt"), 1);
    }

    void chatGptRenewsATokenThatIsWithdrawn() {
        Desk desk;
        FakeOpenAi openAi;
        desk.places.chatGpt = openAi.places();
        desk.places.openAi = openAi.server.address() + "/v1";
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.signIn("chatgpt");
        openAi.agree();
        QTRY_COMPARE(modelIds(providers, "chatgpt").size(), 3);
        openAi.withdrawn << "access-0";
        providers.refreshOne("chatgpt");
        QTRY_COMPARE(openAi.server.count("/v1/models"), 3);
        QTRY_COMPARE(state(providers, "chatgpt"), "ready");
        QCOMPARE(openAi.refreshes, 1);
        // When a new one is no better, it is the sign-in. That is asked once.
        openAi.withdrawn << "access-1" << "access-2";
        providers.refreshOne("chatgpt");
        QTRY_COMPARE(state(providers, "chatgpt"), "signin");
        QCOMPARE(openAi.refreshes, 2);
    }

    void aRequestRenewsATokenThatIsWithdrawn() {
        Desk desk;
        FakeOpenAi openAi;
        desk.places.chatGpt = openAi.places();
        desk.places.openAi = openAi.server.address() + "/v1";
        desk.places.engine = {};
        desk.settings.setProvider("chatgpt");
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.signIn("chatgpt");
        openAi.agree();
        QTRY_COMPARE(state(providers, "chatgpt"), "ready");
        Engine *engine = providers.engine();
        QVERIFY(engine);
        QSignalSpy failed(engine, &Engine::failed);
        engine->setUp("Help.", {});
        openAi.withdrawn << "access-0";
        engine->send({"Hello", {}});
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(openAi.refreshes, 1);
        QCOMPARE(openAi.server.count("/v1/responses"), 2);
        QCOMPARE(openAi.server.requests.last().headers.value("authorization"), QByteArray("Bearer access-1"));
        // When a new one is no better, that is said, after one more try.
        openAi.withdrawn << "access-1" << "access-2";
        engine->send({"Hello", {}});
        QTRY_COMPARE(failed.size(), 2);
        QVERIFY(failed[1][1].toString().contains("sign-in"));
        QCOMPARE(openAi.server.count("/v1/responses"), 4);
    }

    void chatGptSignedOutWhileTheKeyringWrites() {
        Desk desk;
        FakeOpenAi openAi;
        ChatGptLogin login(&desk.settings, &desk.secrets, openAi.places());
        QSignalSpy finished(&login, &ChatGptLogin::finished);
        login.signIn();
        openAi.agree();
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(login.signedIn());
        login.signIn();
        desk.secrets.meanwhile = [&] { login.signOut(); };
        openAi.agree();
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(finished[1][0].toBool(), false);
        QVERIFY(!login.signedIn());
        QTRY_VERIFY(!desk.secrets.values.contains("chatgpt"));
        // The one before as well as the new one.
        QTRY_COMPARE(openAi.revoked, 2);
    }

    void chatGptKnowsAnEndFromAHiccup() {
        Desk desk;
        FakeOpenAi openAi;
        openAi.lifetime = 60;
        ChatGptLogin login(&desk.settings, &desk.secrets, openAi.places());
        login.signIn();
        openAi.agree();
        QTRY_VERIFY(login.signedIn());

        QString error;
        auto ask = [&] {
            error.clear();
            login.token([&](const QString &token, const QString &problem) { error = token.isEmpty() ? problem : "none"; });
        };
        openAi.refuse = {503, "{\"error\":\"temporarily_unavailable\"}"};
        ask();
        QTRY_VERIFY(!error.isEmpty());
        QVERIFY(error != "none");
        QVERIFY(login.signedIn());
        QVERIFY(desk.secrets.values.contains("chatgpt"));
        openAi.refuse = {};
        ask();
        QTRY_COMPARE(error, "none");

        openAi.refuse = {400, "{\"error\":{\"code\":\"refresh_token_expired\"}}"};
        ask();
        QTRY_VERIFY(!error.isEmpty());
        QVERIFY(!login.signedIn());
        QTRY_VERIFY(!desk.secrets.values.contains("chatgpt"));
        QVERIFY(!error.contains("refresh"));
    }

    // OpenRouter

    void signsInWithOpenRouter() {
        Desk desk;
        QUrl opened;
        auto asked = [&](const char *name) { return QUrlQuery(opened).queryItemValue(name, QUrl::FullyDecoded); };
        FakeServer server([&](const Request &request) {
            if (request.url.path() == "/auth/keys") {
                const QJsonObject body = QJsonDocument::fromJson(request.body).object();
                const QByteArray challenge = QCryptographicHash::hash(body["code_verifier"].toString().toLatin1(), QCryptographicHash::Sha256)
                                                 .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
                return body["code"].toString() == "code-1" && challenge == asked("code_challenge").toLatin1()
                        && body["code_challenge_method"].toString() == "S256"
                    ? Reply{200, "{\"key\":\"sk-or-1\"}"} : Reply{403, "{}"};
            }
            if (request.url.path() == "/models/user" && request.headers.value("authorization") == "Bearer sk-or-1")
                return Reply{200, "{\"data\":[{\"id\":\"b/other\",\"architecture\":{\"input_modalities\":[\"image\"]},"
                                  "\"supported_parameters\":[\"tools\"]},{\"id\":\"anthropic/claude-sonnet-5.6\",\"architecture\":"
                                  "{\"input_modalities\":[\"image\"]},\"supported_parameters\":[\"tools\"]}]}"};
            return Reply{401, "{}"};
        });
        desk.places.openRouter = server.address();
        desk.places.openRouterLogin.authorize = QUrl("https://openrouter.example/auth");
        desk.places.openRouterLogin.exchange = server.address() + "/auth/keys";
        desk.places.openRouterLogin.open = [&](const QUrl &url) {
            opened = url;
            return true;
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QSignalSpy finished(&providers, &Providers::signInFinished);

        // OpenRouter leaves the state out when the user says no.
        providers.signIn("openrouter");
        QUrl back(asked("callback_url"));
        QCOMPARE(back.host(), "localhost");
        QCOMPARE(visit(back), 200);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished[0][1].toBool(), false);

        // Started twice: the second one counts, and can still be cancelled.
        providers.signIn("openrouter");
        providers.signIn("openrouter");
        QCOMPARE(finished.size(), 2);
        providers.cancelSignIn();
        QCOMPARE(finished.size(), 3);

        // A key that can't be kept is no sign-in.
        desk.secrets.locked = true;
        providers.signIn("openrouter");
        back = QUrl(asked("callback_url"));
        QCOMPARE(visit(withQuery(back, {{"code", "code-1"}, {"state", asked("state")}})), 200);
        QTRY_COMPARE(finished.size(), 4);
        QCOMPARE(finished[3][1].toBool(), false);
        QCOMPARE(finished[3][2].toString(), "locked");
        // The button to try it again stays.
        QCOMPARE(state(providers, "openrouter"), "signin");
        providers.setKey("openrouter", "not a key");
        QCOMPARE(state(providers, "openrouter"), "signin");
        desk.secrets.locked = false;

        providers.signIn("openrouter");
        back = QUrl(asked("callback_url"));
        QCOMPARE(visit(withQuery(back, {{"code", "code-1"}, {"state", asked("state")}})), 200);
        QTRY_COMPARE(finished.size(), 5);
        QVERIFY2(finished[4][1].toBool(), qPrintable(finished[4][2].toString()));
        QTRY_COMPARE(modelIds(providers, "openrouter"), QStringList({"anthropic/claude-sonnet-5.6", "b/other"}));
        QCOMPARE(desk.secrets.values.value("openrouter"), "sk-or-1");
        QVERIFY(!everythingShown(providers).contains("sk-or-1"));
        providers.signOut("openrouter");
        QTRY_COMPARE(state(providers, "openrouter"), "signin");
        QTRY_VERIFY(!desk.secrets.values.contains("openrouter"));
    }

    void aSignInCancelledAsTheBrowserComesBack() {
        Desk desk;
        QUrl opened;
        desk.places.openRouterLogin.open = [&](const QUrl &url) {
            opened = url;
            return true;
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QSignalSpy finished(&providers, &Providers::signInFinished);
        providers.signIn("openrouter");
        const QUrlQuery asked(opened);
        const QUrl back(asked.queryItemValue("callback_url", QUrl::FullyDecoded));
        // Its answer has arrived, but nobody has looked at it yet.
        QTcpSocket browser;
        browser.connectToHost(QHostAddress::LocalHost, quint16(back.port()));
        QVERIFY(browser.waitForConnected());
        browser.write("GET /callback?code=code-1&state=" + asked.queryItemValue("state").toLatin1() + " HTTP/1.1\r\n\r\n");
        QVERIFY(browser.waitForBytesWritten());
        providers.cancelSignIn();
        // Unlike QTRY_VERIFY, this leaves what is to be deleted a while longer.
        for (QDeadlineTimer soon(2000); !browser.bytesAvailable() && !soon.hasExpired();)
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
        QVERIFY(browser.bytesAvailable());
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished[0][1].toBool(), false);
    }

    // The test of a model

    void theTestPictureIsFair() {
        QSet<QPoint> places;
        for (int i = 0; i < 50; ++i) {
            const PressTest::Scene scene = PressTest::draw();
            QCOMPARE(scene.names.size(), 3);
            QCOMPARE(QSet<QString>(scene.names.begin(), scene.names.end()).size(), 3);
            for (int a = 0; a < 3; ++a) {
                QVERIFY(scene.picture.rect().contains(scene.buttons[a]));
                for (int b = a + 1; b < 3; ++b)
                    QVERIFY(!scene.buttons[a].intersects(scene.buttons[b]));
                // Thousandths of the picture instead of pixels: a miss.
                const QPoint middle = scene.buttons[a].center();
                QVERIFY(!scene.buttons[a].contains(QPoint(middle.x() * 1000 / 1280, middle.y() * 1000 / 800)));
            }
            places << scene.buttons[scene.wanted].topLeft();
        }
        QVERIFY(places.size() > 40);
    }

    void testsAModel_data() {
        QTest::addColumn<QString>("model");
        QTest::addColumn<bool>("works");
        QTest::addColumn<QString>("says");
        QTest::newRow("good") << "good" << true << "It works";
        QTest::newRow("numbers as text") << "text" << true << "It works";
        QTest::newRow("misses") << "misses" << false << "missed";
        QTest::newRow("blind, says so") << "blind" << false << "can't see pictures";
        QTest::newRow("blind, refuses") << "blind refuses" << false << "can't see pictures";
        QTest::newRow("no tools") << "talks" << false << "can't use tools";
        QTest::newRow("refuses everything") << "refuses" << false << "can't use tools";
        QTest::newRow("no server") << "off" << false << "The server is off.";
    }
    void testsAModel() {
        QFETCH(QString, model);
        QFETCH(bool, works);
        QFETCH(QString, says);
        Desk desk;
        FakeServer server(ollama);
        desk.places.ollama = server.address();
        Providers *all = nullptr;
        desk.act = [&](FakeEngine *engine, const Engine::Message &message, int) {
            const bool picture = !message.pictures.isEmpty();
            auto press = [engine](const QJsonValue &x, const QJsonValue &y) {
                emit engine->toolCall("1", "press", {{"x", x}, {"y", y}});
            };
            if (picture && (model == "good" || model == "text" || model == "misses")) {
                const PressTest::Scene &scene = all->findChild<PressTest *>()->scene();
                QVERIFY(message.text.contains(scene.names[scene.wanted]));
                QVERIFY(QImage::fromData(message.pictures[0].data).size() == scene.picture.size());
                QCOMPARE(engine->tools[0].toObject()["name"].toString(), "press");
                const QPoint middle = scene.buttons[scene.wanted].center();
                if (model == "good")
                    press(middle.x(), middle.y());
                else if (model == "text")
                    press(QString::number(middle.x()), QString::number(middle.y()));
                else
                    press(3, 3);
            } else if (model == "off") {
                emit engine->failed(Engine::Problem::Unreachable, "The server is off.");
            } else if (model == "refuses" || (picture && model == "blind refuses")) {
                emit engine->failed(Engine::Problem::Unsupported, "No.");
            } else if (picture || model == "talks") {
                emit engine->turnFinished("I would press it, if I could.");
            } else {
                press(40, 30);
            }
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        all = &providers;
        QSignalSpy tested(&providers, &Providers::tested);
        providers.test("ollama"); // Looks for it first.
        providers.test("ollama");
        QTRY_COMPARE(tested.size(), 1);
        QCOMPARE(tested[0][0].toString(), "ollama");
        QCOMPARE(tested[0][1].toBool(), works);
        QVERIFY2(tested[0][2].toString().contains(says), qPrintable(tested[0][2].toString()));
        if (works)
            QVERIFY(QRegularExpression("\\d[.,]\\d seconds").match(tested[0][2].toString()).hasMatch());
        QTest::qWait(10);
        QCOMPARE(tested.size(), 1);
        QCOMPARE(desk.built.size(), 1);
    }

    // Which model that is, isn't left to guess, and a list that is just coming in doesn't
    // break the test off.
    void aTestSaysWhichModelItIsAbout() {
        Desk desk;
        desk.places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        desk.places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(30, context, [done] { done({{"quick-5", "Quick 5", true, true, "", true}}); });
        };
        desk.act = [](FakeEngine *engine, const Engine::Message &, int) { emit engine->failed(Engine::Problem::Limit, "Used up."); };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QSignalSpy tested(&providers, &Providers::tested);
        providers.refreshOne("codex");
        providers.test("codex");
        QTRY_COMPARE(tested.size(), 1);
        QCOMPARE(tested[0][2].toString(), QString("Used up."));
        QCOMPARE(desk.built.last().model, QString("quick-5"));
        QCOMPARE(providers.find("codex")["tests"].toString(), QString("Quick 5"));
        QCOMPARE(providers.find("ollama")["tests"].toString(), QString());
        QCOMPARE(providers.find("grok")["tests"].toString(), QString("The model that Grok picks itself"));
    }

    // The key of a provider that isn't in use is still in the keyring then.
    void aTestReadsTheKeyItNeeds() {
        Desk desk;
        desk.save("mistral", "key-mistral");
        FakeServer server([](const Request &) { return Reply{200, "{\"data\":[{\"id\":\"mistral-5-flash\",\"capabilities\":"
                                                                  "{\"vision\":true,\"function_calling\":true}}]}"}; });
        desk.places.mistral = server.address();
        desk.act = [](FakeEngine *engine, const Engine::Message &, int) {
            emit engine->failed(Engine::Problem::Unreachable, "Asked.");
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QSignalSpy tested(&providers, &Providers::tested);
        providers.refresh();
        providers.test("mistral");
        QTRY_COMPARE(tested.size(), 1);
        QVERIFY2(tested[0][2].toString().contains("Asked."), qPrintable(tested[0][2].toString()));
        QCOMPARE(desk.built.last().key, "key-mistral");
    }

    void aTestGivesUp() {
        PressTest test(new FakeEngine);
        QSignalSpy finished(&test, &PressTest::finished);
        test.start(30);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(!finished[0][0].toBool());
        QVERIFY(finished[0][1].toString().contains("minute"));

        Desk desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        QSignalSpy tested(&providers, &Providers::tested);
        providers.test("anthropic");
        QTRY_COMPARE(tested.size(), 1);
        QVERIFY(!tested[0][1].toBool());
        QVERIFY(tested[0][2].toString().contains("key"));
    }

private:
    // Keeps what it is given in a folder, and writes down how it was called.
    static QString fakeSecretTool(const QString &folder) {
        const QString path = folder + "/secret-tool";
        write(path, "#!/bin/bash\ncd '" + folder.toUtf8() + "'\necho \"$*\" >> arguments\nname=\"${@: -1}\"\n"
                    "case $1 in\n  store) cat > \"secret-$name\" ;;\n  lookup) cat \"secret-$name\" 2>/dev/null ;;\n"
                    "  clear) rm \"secret-$name\" 2>/dev/null ;;\nesac\n");
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        return path;
    }
};

QTEST_MAIN(ProvidersTests)
#include "providers_tests.moc"
