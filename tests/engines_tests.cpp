#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <memory>

#include "anthropicengine.h"
#include "chatengine.h"
#include "eventstream.h"
#include "responsesengine.h"
#include "tools.h"

namespace {

const QString key = "sk-made-up-0123456789abcdefghijklmnop";

struct Answer {
    enum End { Whole, Cut, Hang };
    int status = 200;
    QByteArray type = "text/event-stream";
    // Each goes out by itself, so the engine gets them cut up like this.
    QList<QByteArray> pieces;
    QList<QByteArray> headers;
    End end = Whole;
    // Milliseconds between them.
    int pause = 1;
};

struct Request {
    QByteArray method;
    QByteArray path;
    QMap<QByteArray, QByteArray> headers;
    QJsonObject body;
    int connection = 0;
};

// Just enough of an HTTP server to answer from a list, in any pieces, and to
// hang up or go quiet halfway.
class FakeServer : public QTcpServer {
public:
    FakeServer() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                // Or the pieces go out together after all, and late.
                socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
                const int number = ++connections;
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, number, buffer] {
                    *buffer += socket->readAll();
                    take(socket, number, buffer.get());
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::disconnected, this, [this] { ++gone; });
            }
        });
        listen(QHostAddress::LocalHost);
    }

    QUrl address(const QString &path = {}) const {
        return QUrl(QString("http://127.0.0.1:%1%2").arg(serverPort()).arg(path));
    }

    QList<Answer> answers;
    QList<Request> requests;
    int gone = 0; // Connections that the other side has closed.
    int connections = 0;

private:
    void take(QTcpSocket *socket, int number, QByteArray *buffer) {
        const qsizetype end = buffer->indexOf("\r\n\r\n");
        if (end < 0)
            return;
        Request request;
        const QList<QByteArray> lines = buffer->left(end).split('\n');
        request.method = lines.first().split(' ').value(0);
        request.path = lines.first().split(' ').value(1);
        for (const QByteArray &line : lines.mid(1))
            request.headers[line.left(line.indexOf(':')).toLower()] = line.mid(line.indexOf(':') + 1).trimmed();
        const qsizetype size = request.headers.value("content-length").toLongLong();
        if (buffer->size() < end + 4 + size)
            return;
        request.body = QJsonDocument::fromJson(buffer->mid(end + 4, size)).object();
        request.connection = number;
        buffer->remove(0, end + 4 + size);
        requests.append(request);
        if (!answers.isEmpty())
            reply(socket, answers.takeFirst());
    }

    void reply(QTcpSocket *socket, Answer answer) {
        QByteArray head = "HTTP/1.1 " + QByteArray::number(answer.status) + " Whatever\r\nContent-Type: " + answer.type
            + "\r\nTransfer-Encoding: chunked\r\n";
        for (const QByteArray &header : std::as_const(answer.headers))
            head += header + "\r\n";
        socket->write(head + "\r\n");
        socket->flush();
        auto *timer = new QTimer(socket);
        auto left = std::make_shared<QList<QByteArray>>(answer.pieces);
        connect(timer, &QTimer::timeout, socket, [socket, timer, left, end = answer.end] {
            if (!left->isEmpty()) {
                const QByteArray piece = left->takeFirst();
                socket->write(QByteArray::number(piece.size(), 16) + "\r\n" + piece + "\r\n");
                socket->flush();
                return;
            }
            timer->deleteLater();
            if (end == Answer::Whole)
                socket->write("0\r\n\r\n");
            else if (end == Answer::Cut)
                socket->abort();
        });
        timer->start(answer.pause);
    }
};

QByteArray json(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray said(const QJsonObject &object) {
    return "event: " + object["type"].toString("message").toUtf8() + "\ndata: " + json(object) + "\n\n";
}

QList<QByteArray> shred(const QByteArray &bytes, int size) {
    QList<QByteArray> pieces;
    for (qsizetype i = 0; i < bytes.size(); i += size)
        pieces.append(bytes.mid(i, size));
    return pieces;
}

enum Kind { Chat, Ollama, Responses, Anthropic };

struct WantedCall {
    QString id;
    QString name;
    QJsonObject arguments;
};

QByteArray chatChunk(const QJsonObject &delta, const QJsonValue &reason = {}) {
    return "data: " + json({{"choices", QJsonArray{QJsonObject{{"index", 0}, {"delta", delta}, {"finish_reason", reason}}}}})
        + "\n\n";
}

// What a provider sends for this text, in two halves, and these calls.
QByteArray stream(Kind kind, const QString &text, const QList<WantedCall> &calls = {}) {
    QStringList halves;
    if (!text.isEmpty())
        halves = {text.left(text.size() / 2), text.mid(text.size() / 2)};
    QByteArray bytes;
    switch (kind) {
    case Chat: {
        for (const QString &half : std::as_const(halves))
            bytes += chatChunk({{"content", half}});
        QJsonArray list;
        for (const WantedCall &call : calls)
            list.append(QJsonObject{{"index", list.size()}, {"id", call.id}, {"type", "function"},
                                    {"function", QJsonObject{{"name", call.name},
                                                             {"arguments", QString::fromUtf8(json(call.arguments))}}}});
        if (!list.isEmpty())
            bytes += chatChunk({{"tool_calls", list}});
        return bytes + chatChunk({}, calls.isEmpty() ? "stop" : "tool_calls") + "data: [DONE]\n\n";
    }
    case Ollama: {
        for (const QString &half : std::as_const(halves))
            bytes += json({{"message", QJsonObject{{"role", "assistant"}, {"content", half}}}, {"done", false}}) + "\n";
        for (const WantedCall &call : calls)
            bytes += json({{"message", QJsonObject{{"role", "assistant"}, {"content", ""},
                                                   {"tool_calls", QJsonArray{QJsonObject{{"id", call.id},
                                                        {"function", QJsonObject{{"index", 0}, {"name", call.name},
                                                                                 {"arguments", call.arguments}}}}}}}},
                           {"done", false}}) + "\n";
        return bytes + json({{"message", QJsonObject{{"role", "assistant"}, {"content", ""}}}, {"done", true},
                             {"done_reason", "stop"}}) + "\n";
    }
    case Responses: {
        bytes += said({{"type", "response.created"}, {"response", QJsonObject{{"status", "in_progress"}}}});
        int index = 0;
        bytes += said({{"type", "response.output_item.done"}, {"output_index", index++},
                        {"item", QJsonObject{{"type", "reasoning"}, {"id", "rs_1"}, {"encrypted_content", "sealed"},
                                             {"summary", QJsonArray()}}}});
        if (!halves.isEmpty()) {
            for (const QString &half : std::as_const(halves))
                bytes += said({{"type", "response.output_text.delta"}, {"output_index", index}, {"delta", half}});
            bytes += said({{"type", "response.output_item.done"}, {"output_index", index++},
                            {"item", QJsonObject{{"type", "message"}, {"role", "assistant"}, {"phase", "final_answer"},
                                                 {"content", QJsonArray{QJsonObject{{"type", "output_text"},
                                                                                    {"text", text}}}}}}});
        }
        for (const WantedCall &call : calls) {
            QJsonObject item{{"type", "function_call"}, {"id", "fc_" + call.id}, {"call_id", call.id}, {"name", call.name}};
            bytes += said({{"type", "response.output_item.added"}, {"output_index", index}, {"item", item}});
            item["arguments"] = QString::fromUtf8(json(call.arguments));
            bytes += said({{"type", "response.output_item.done"}, {"output_index", index++}, {"item", item}});
        }
        return bytes + said({{"type", "response.completed"}, {"response", QJsonObject{{"status", "completed"}, {"usage", QJsonObject{{"input_tokens", 900}, {"input_tokens_details", QJsonObject{{"cached_tokens", 800}}}, {"output_tokens", 7}}}}}});
    }
    case Anthropic: {
        bytes += said({{"type", "message_start"}, {"message", QJsonObject{{"role", "assistant"}}}});
        bytes += said({{"type", "ping"}});
        int index = 0;
        const auto stop = [&] { bytes += said({{"type", "content_block_stop"}, {"index", index++}}); };
        bytes += said({{"type", "content_block_start"}, {"index", index},
                        {"content_block", QJsonObject{{"type", "thinking"}, {"thinking", ""}, {"signature", ""}}}});
        bytes += said({{"type", "content_block_delta"}, {"index", index},
                        {"delta", QJsonObject{{"type", "signature_delta"}, {"signature", "signed"}}}});
        stop();
        if (!halves.isEmpty()) {
            bytes += said({{"type", "content_block_start"}, {"index", index},
                            {"content_block", QJsonObject{{"type", "text"}, {"text", ""}}}});
            for (const QString &half : std::as_const(halves))
                bytes += said({{"type", "content_block_delta"}, {"index", index},
                                {"delta", QJsonObject{{"type", "text_delta"}, {"text", half}}}});
            stop();
        }
        for (const WantedCall &call : calls) {
            bytes += said({{"type", "content_block_start"}, {"index", index},
                            {"content_block", QJsonObject{{"type", "tool_use"}, {"id", call.id}, {"name", call.name},
                                                          {"input", QJsonObject()}}}});
            const QByteArray input = json(call.arguments);
            for (const QByteArray &half : shred(input, int(input.size() / 2 + 1)))
                bytes += said({{"type", "content_block_delta"}, {"index", index},
                                {"delta", QJsonObject{{"type", "input_json_delta"},
                                                      {"partial_json", QString::fromUtf8(half)}}}});
            stop();
        }
        bytes += said({{"type", "message_delta"},
                        {"delta", QJsonObject{{"stop_reason", calls.isEmpty() ? "end_turn" : "tool_use"}}}});
        return bytes + said({{"type", "message_stop"}});
    }
    }
    return {};
}

QByteArray typeFor(Kind kind) {
    return kind == Ollama ? "application/x-ndjson" : "text/event-stream; charset=utf-8";
}

Answer whole(Kind kind, const QByteArray &bytes) {
    return {200, typeFor(kind), {bytes}, {}, Answer::Whole};
}

// What Ollama says once a model is there, or has read something nobody waits for.
Answer loaded(int pause = 1) {
    return {200, "application/json", {json({{"done", true}, {"done_reason", "load"}})}, {}, Answer::Whole, pause};
}

Answer error(int status, const QJsonObject &body, const QList<QByteArray> &headers = {}) {
    return {status, "application/json", {json(body)}, headers, Answer::Whole};
}

const QJsonArray tools{
    QJsonObject{{"name", "click"}, {"description", "Clicks."},
                {"parameters", QJsonObject{{"type", "object"}, {"properties", QJsonObject{{"element", QJsonObject{{"type", "integer"}}}}}}}},
    QJsonObject{{"name", "look"}, {"description", "Looks."},
                {"parameters", QJsonObject{{"type", "object"}, {"properties", QJsonObject()}}}},
};

std::unique_ptr<HttpEngine> make(Kind kind, const FakeServer &server) {
    std::unique_ptr<HttpEngine> engine;
    if (kind == Chat)
        engine.reset(new ChatEngine({server.address("/v1"), "some-model", key, "openrouter", false}));
    else if (kind == Ollama)
        engine.reset(new ChatEngine({server.address("/v1"), "some-vl:8b", {}, "ollama", true}));
    else if (kind == Responses)
        engine.reset(new ResponsesEngine({server.address("/v1"), "gpt-6.2-sol", false},
                                         [](auto done) { done(key, {}); }));
    else
        engine.reset(new AnthropicEngine({server.address(), "claude-opus-5-6", key}));
    engine->setUp("You help.", tools);
    return engine;
}

// What a server by name on another PC is: not local, and without a key.
std::unique_ptr<HttpEngine> elsewhere(const QString &provider, const FakeServer &server) {
    auto engine = std::make_unique<ChatEngine>(ChatEngine::Options{server.address("/v1"), "some-vl:8b", {}, provider, false});
    engine->setUp("You help.", tools);
    return engine;
}

int picturesIn(const QJsonValue &value) {
    if (value.isArray()) {
        int count = 0;
        for (const QJsonValue &item : value.toArray())
            count += picturesIn(item);
        return count;
    }
    if (!value.isObject())
        return 0;
    const QJsonObject object = value.toObject();
    const QString type = object["type"].toString();
    int count = type == "image" || type == "input_image" || type == "image_url" ? 1 : 0;
    count += object["images"].toArray().size();
    for (const char *field : {"messages", "input", "content", "output"})
        count += picturesIn(object[QLatin1String(field)]);
    return count;
}

// The rules a provider has for a conversation; empty when it would take it.
QString flawIn(Kind kind, const QJsonObject &body) {
    if (kind == Responses) {
        QSet<QString> open;
        QString before;
        for (const QJsonValue &item : body["input"].toArray()) {
            const QString type = item["type"].toString(), role = item["role"].toString();
            if (type == "function_call") {
                open.insert(item["call_id"].toString());
            } else if (type == "function_call_output") {
                if (!open.remove(item["call_id"].toString()))
                    return "an output without its call";
            } else if (role == "user" && !open.isEmpty()) {
                return "a call without its output";
            }
            if (before == "reasoning" && role == "user")
                return "reasoning that leads to nothing";
            before = type == "message" ? role : type;
        }
        if (!open.isEmpty())
            return "a call without its output at the end";
        return before == "user" || before == "function_call_output" ? QString() : "nothing to answer";
    }
    const QJsonArray messages = body["messages"].toArray();
    QString before;
    QStringList open;
    for (const QJsonValue &message : messages) {
        const QString role = message["role"].toString();
        if (role == before && role != "tool")
            return "two in a row from " + role;
        if (kind == Anthropic) {
            const QJsonArray content = message["content"].toArray();
            if (content.isEmpty())
                return "an empty message";
            qsizetype results = 0;
            for (qsizetype i = 0; i < content.size(); ++i) {
                const QString type = content.at(i)["type"].toString();
                if (type == "tool_use")
                    open.append(content.at(i)["id"].toString());
                if (type == "tool_result" && (results++ != i || !open.removeOne(content.at(i)["tool_use_id"].toString())))
                    return "a result in the wrong place";
                if (type == "text" && content.at(i)["text"].toString().trimmed().isEmpty())
                    return "an empty text";
            }
            if (role == "user" && !open.isEmpty())
                return "a call without its result";
        } else if (role == "tool") {
            if (!open.removeOne(message["tool_call_id"].toString()))
                return "a result without its call";
        } else {
            if (!open.isEmpty())
                return "a call without its result";
            for (const QJsonValue &call : message["tool_calls"].toArray())
                open.append(call["id"].toString());
            if (open.isEmpty() && message["content"].toString().isEmpty() && message["content"].toArray().isEmpty())
                return "an empty message";
        }
        before = role;
    }
    if (!open.isEmpty())
        return "a call without its result at the end";
    return before == "user" || before == "tool" ? QString() : "nothing to answer";
}

const Engine::Picture picture{"not really a jpeg", "image/jpeg"};

// Listens to an engine, and does what a test wants when it asks for a tool.
struct Listener {
    explicit Listener(Engine *engine)
        : calls(engine, &Engine::toolCall), pieces(engine, &Engine::textDelta), finished(engine, &Engine::turnFinished),
          failed(engine, &Engine::failed) {}
    QString text() const {
        QString all;
        for (const auto &piece : pieces)
            all += piece.first().toString();
        return all;
    }
    Engine::Problem problem() const { return failed.last().first().value<Engine::Problem>(); }
    QString message() const { return failed.last().at(1).toString(); }

    QSignalSpy calls, pieces, finished, failed;
};

void kinds() {
    QTest::addColumn<int>("number");
    QTest::newRow("chat") << int(Chat);
    QTest::newRow("ollama") << int(Ollama);
    QTest::newRow("responses") << int(Responses);
    QTest::newRow("anthropic") << int(Anthropic);
}

} // namespace

class EnginesTests : public QObject {
    Q_OBJECT

private slots:
    void aServerOfOnesOwnNeedsNoKey_data() {
        QTest::addColumn<bool>("goes");
        for (const char *own : {"ollama", "llamacpp", "lmstudio", "custom"})
            QTest::newRow(own) << true;
        for (const char *hosted : {"openrouter", "mistral", "gemini"})
            QTest::newRow(hosted) << false;
    }
    void aServerOfOnesOwnNeedsNoKey() {
        QFETCH(bool, goes);
        FakeServer server;
        const auto engine = elsewhere(QTest::currentDataTag(), server);
        QSignalSpy failed(engine.get(), &Engine::failed);
        engine->send({"hello", {}});
        QTRY_VERIFY(!failed.isEmpty() || !server.requests.isEmpty());
        QCOMPARE(!server.requests.isEmpty(), goes);
        if (!goes)
            QVERIFY(failed[0][1].toString().contains("key"));
    }

    void eventsInAnyPieces() {
        const QByteArray bytes = "\xEF\xBB\xBF: hello\r\nevent: one\r\ndata: {\"a\":\r\ndata: \"\xC3\xA9\"}\r\n\r\n"
                                 "data:two\n\nid: 3\n\nevent: three\rdata: x\r\rdata: last";
        for (int size = 1; size <= bytes.size(); ++size) {
            EventStream stream;
            QList<EventStream::Event> events;
            for (const QByteArray &piece : shred(bytes, size))
                events += stream.feed(piece);
            QCOMPARE(events.size(), 3);
            events += stream.finish();
            QCOMPARE(events.size(), 4);
            QCOMPARE(events.at(0).name, "one");
            QCOMPARE(events.at(0).data, "{\"a\":\n\"\xC3\xA9\"}");
            QCOMPARE(events.at(1).name, "");
            QCOMPARE(events.at(1).data, "two");
            QCOMPARE(events.at(2).name, "three");
            QCOMPARE(events.at(2).data, "x");
            QCOMPARE(events.at(3).data, "last");
        }
        EventStream lines(EventStream::Lines);
        QCOMPARE(lines.feed("{\"a\":1}\n\n{\"b\"").size(), 1);
        QCOMPARE(lines.feed(":2}").size(), 0);
        QCOMPARE(lines.finish().value(0).data, "{\"b\":2}");
    }

    void streamsInAwkwardPieces_data() { kinds(); }
    void streamsInAwkwardPieces() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        const QString text = "Déjà vu: the “Save” button 🎉 is top right.\n\nPress it — 保存.";
        for (int size : {7, 40}) {
            FakeServer server;
            server.answers = {{200, typeFor(kind), shred(stream(kind, text), size), {}, Answer::Whole}};
            const auto engine = make(kind, server);
            Listener heard(engine.get());
            engine->send({"Where is it?", {picture}});
            QVERIFY(engine->busy());
            QTRY_COMPARE_WITH_TIMEOUT(heard.finished.size(), 1, 20000);
            QCOMPARE(heard.finished.first().first().toString(), text);
            QCOMPARE(heard.text(), text);
            QVERIFY(heard.pieces.size() >= 2);
            QVERIFY(!engine->busy());
            QVERIFY(heard.failed.isEmpty());
            QCOMPARE(flawIn(kind, server.requests.first().body), QString());
            QCOMPARE(picturesIn(server.requests.first().body), 1);
        }
    }

    void handsOverTwoCallsAtOnce_data() { kinds(); }
    void handsOverTwoCallsAtOnce() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, "I'll press both.", {{"callAAAA1", "click", {{"element", 3}}},
                                                                       {"callAAAA2", "look", {}}})),
                          whole(kind, stream(kind, "Done."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Press both", {picture}});
        QTRY_COMPARE(heard.calls.size(), 2);
        QCOMPARE(heard.calls.at(0).at(0).toString(), "callAAAA1");
        QCOMPARE(heard.calls.at(0).at(1).toString(), "click");
        QCOMPARE(heard.calls.at(0).at(2).toJsonObject(), (QJsonObject{{"element", 3}}));

        QCOMPARE(heard.calls.at(1).at(0).toString(), "callAAAA2");

        // It goes on when both are answered, once each, and an answer to another call is none.
        engine->answerTool("callZZZZ9", {"Nobody asked.", {}}, true);
        engine->answerTool("callAAAA1", {"Clicked.", {picture}}, true);
        engine->answerTool("callAAAA1", {"Clicked again.", {}}, true);
        QTest::qWait(30);
        QCOMPARE(heard.calls.size(), 2);
        QCOMPARE(server.requests.size(), 1);
        engine->answerTool("callAAAA2", {"There is no window.", {}}, false);
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.finished.first().first().toString(), "I'll press both.\n\nDone.");
        QCOMPARE(heard.text(), "I'll press both.\n\nDone.");

        const QJsonObject body = server.requests.at(1).body;
        QCOMPARE(flawIn(kind, body), QString());
        QCOMPARE(picturesIn(body), 2);
        const QByteArray sent = json(body);
        QVERIFY(sent.contains("Clicked."));
        QVERIFY(sent.contains("There is no window."));
        QVERIFY(!sent.contains("Nobody asked") && !sent.contains("Clicked again"));
        // The next request takes the same connection.
        QCOMPARE(server.requests.at(1).connection, server.requests.at(0).connection);
    }

    void stopsBetweenTwoCalls_data() { kinds(); }
    void stopsBetweenTwoCalls() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, {}, {{"callBBBB1", "look", {}}, {"callBBBB2", "look", {}}})),
                          whole(kind, stream(kind, "Fine."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&] { engine->interrupt(); });
        engine->send({"Look", {}});
        QTRY_COMPARE(heard.calls.size(), 1);
        QTest::qWait(30);
        QCOMPARE(heard.calls.size(), 1);
        QVERIFY(!engine->busy());
        engine->send({"Never mind", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
    }

    void answersFromWithinTheCall_data() { kinds(); }
    void answersFromWithinTheCall() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, {}, {{"callBBBB1", "look", {}}, {"callBBBB2", "look", {}}})),
                          whole(kind, stream(kind, "Seen."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"Seen", {}}, true); });
        engine->send({"Look", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.calls.size(), 2);
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
    }

    void keepsOnlyTheNewestPictures_data() { kinds(); }
    void keepsOnlyTheNewestPictures() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        const int steps = 8;
        for (int i = 0; i < steps; ++i)
            server.answers.append(whole(kind, stream(kind, {}, {{QString("callCCCC%1").arg(i), "look", {}}})));
        server.answers.append(whole(kind, stream(kind, "Done.")));
        engine->send({"Go", {picture}});
        for (int i = 0; i < steps; ++i) {
            QTRY_COMPARE(heard.calls.size(), i + 1);
            engine->answerTool(heard.calls.last().first().toString(),
                               {QString("Look %1").arg(i), {{"picture " + QByteArray::number(i), "image/png"}}}, true);
        }
        QTRY_COMPARE(heard.finished.size(), 1);
        // Six at most, and then back to three. A model on this PC keeps them all as long
        // as there is room, as there is here: see aLongTaskFitsAModelOnThisPc().
        const QList<int> kept = kind == Ollama ? QList<int>{1, 2, 3, 4, 5, 6, 7, 8, 9} : QList<int>{1, 2, 3, 4, 5, 6, 3, 4, 5};
        // The conversation without the marks for Claude's cache, which move along.
        const auto told = [&](int i) {
            QByteArray all = json({{"all", server.requests.at(i).body[kind == Responses ? "input" : "messages"]}});
            return all.replace("\"cache_control\":{\"type\":\"ephemeral\"},", "");
        };
        for (int i = 0; i <= steps; ++i) {
            const QJsonObject body = server.requests.at(i).body;
            QCOMPARE(picturesIn(body), kept.at(i));
            QCOMPARE(flawIn(kind, body), QString());
            // In between it only grows, so what was read before needn't be read again.
            if (i > 0)
                QCOMPARE(told(i).startsWith(told(i - 1).chopped(2)), kept.at(i) > kept.at(i - 1));
        }
        const QByteArray last = json(server.requests.last().body);
        QVERIFY(last.contains(QByteArray("picture 7").toBase64()));
        QVERIFY(last.contains(QByteArray("picture 3").toBase64()));
        QCOMPARE(last.contains(QByteArray("picture 2").toBase64()), kind == Ollama);
        // The words that came with an old picture stay.
        QVERIFY(last.contains("Look 0"));
        QCOMPARE(last.contains("out of date"), kind != Ollama);
    }

    void aLongTaskFitsAModelOnThisPc() {
        const QString list = Tools::describe({}, {});
        const QByteArray request = "Compare <screen> with this:\\n<screen>\\nmine\\n</screen>";
        for (const QString &provider : {QString("ollama"), QString("lmstudio")}) {
            const Kind kind = provider == "ollama" ? Ollama : Chat;
            FakeServer server;
            const int steps = 12;
            for (int i = 0; i < steps; ++i)
                server.answers.append(whole(kind, stream(kind, {}, {{QString("callHHHH%1").arg(i), "look", {}}})));
            server.answers.append(whole(kind, stream(kind, "Done.")));
            ChatEngine engine({server.address("/v1"), "some-vl:8b", {}, provider, true});
            engine.setUp("You help.", tools);
            Listener heard(&engine);
            connect(&engine, &Engine::toolCall, &engine, [&](const QString &id) {
                engine.answerTool(id, {QString("Outcome %1.\n\n").arg(heard.calls.size()) + list, {picture}}, true);
            });
            engine.send({"Compare <screen> with this:\n<screen>\nmine\n</screen>\n\n" + list, {picture}});
            QTRY_COMPARE(heard.finished.size(), 1);
            QCOMPARE(server.requests.size(), steps + 1);
            // Of Ollama is known how much fits. As long as it does nothing changes, for what
            // is as it was needn't be read again. Any other has the newest screen and no more.
            qsizetype most = 0;
            for (int i = 0; i <= steps; ++i) {
                const QByteArray sent = json(server.requests.at(i).body);
                const qsizetype screens = sent.count("Windows:");
                QCOMPARE(picturesIn(server.requests.at(i).body), screens);
                QCOMPARE(sent.count("list of windows and controls that was here"), i + 1 - screens);
                if (kind == Ollama && screens > 1)
                    QVERIFY(QJsonDocument(server.requests.at(i).body["messages"].toArray()).toJson(QJsonDocument::Compact)
                                .startsWith(QJsonDocument(server.requests.at(i - 1).body["messages"].toArray()).toJson(QJsonDocument::Compact).chopped(1)));
                else
                    QCOMPARE(screens, 1);
                most = qMax(most, screens);
                QVERIFY(sent.contains(request));
                for (int outcome = 1; outcome <= i; ++outcome)
                    QVERIFY(sent.contains(QString("Outcome %1.").arg(outcome).toUtf8()));
                QCOMPARE(flawIn(kind, server.requests.at(i).body), QString());
            }
            QVERIFY(kind == Ollama ? most > 4 && most < steps : most == 1);
        }
    }

    void steersAlongWithTheToolAnswer_data() { kinds(); }
    void steersAlongWithTheToolAnswer() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, {}, {{"callDDDD1", "look", {}}})), whole(kind, stream(kind, "Done."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.calls.size(), 1);
        // The app hears of it when that reached the AI, and not before.
        const QSignalSpy caughtUp(engine.get(), &Engine::caughtUp);
        engine->steer({"The blue one, please", {}});
        QCOMPARE(caughtUp.size(), 0);
        engine->answerTool("callDDDD1", {"Seen", {picture}}, true);
        QTRY_COMPARE(caughtUp.size(), 1);
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.requests.size(), 2);
        QVERIFY(json(server.requests.at(1).body).contains("The blue one, please"));
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
    }

    void steersAfterTheLastWord_data() { kinds(); }
    void steersAfterTheLastWord() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {{200, typeFor(kind), shred(stream(kind, "The left one."), 40), {}, Answer::Whole},
                          whole(kind, stream(kind, "And the right one."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::textDelta, engine.get(), [&] { engine->steer({"And the other?", {}}); },
                Qt::SingleShotConnection);
        const QSignalSpy caughtUp(engine.get(), &Engine::caughtUp);
        engine->send({"Which?", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(caughtUp.size(), 1);
        QCOMPARE(heard.finished.first().first().toString(), "The left one.\n\nAnd the right one.");
        QCOMPARE(server.requests.size(), 2);
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
        QVERIFY(json(server.requests.at(1).body).contains("And the other?"));
    }

    void forgetsWhatWasAddedToAFailedRequest_data() { kinds(); }
    void forgetsWhatWasAddedToAFailedRequest() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {error(401, {{"error", QJsonObject{{"message", "no"}}}}), whole(kind, stream(kind, "Yes."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Mail Anna", {}});
        engine->steer({"And say it's urgent", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        engine->send({"What time is it?", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QVERIFY(!json(server.requests.at(1).body).contains("urgent"));
    }

    void interruptsHalfAnAnswer_data() { kinds(); }
    void interruptsHalfAnAnswer() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        const QByteArray bytes = stream(kind, "One two three four", {{"callEEEE1", "click", {{"element", 1}}}});
        FakeServer server;
        // Everything but the end, so a call may be in but never to be run.
        Answer half{200, typeFor(kind), shred(bytes.left(bytes.size() - 60), 30), {}, Answer::Hang};
        server.answers = {half, whole(kind, stream(kind, "Hello."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Count", {picture}});
        QTRY_VERIFY(heard.text().contains("four"));
        QTest::qWait(20);
        engine->interrupt();
        QVERIFY(!engine->busy());
        const qsizetype pieces = heard.pieces.size();
        QTest::qWait(50);
        QCOMPARE(heard.pieces.size(), pieces);
        QVERIFY(heard.calls.isEmpty() && heard.finished.isEmpty() && heard.failed.isEmpty());

        engine->send({"Never mind, say hello", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.finished.first().first().toString(), "Hello.");
        const QJsonObject body = server.requests.at(1).body;
        QCOMPARE(flawIn(kind, body), QString());
        QVERIFY(json(body).contains("One two three four"));
        QVERIFY(json(body).contains("The user stopped you here"));
        QVERIFY(!json(body).contains("callEEEE1"));
        // What was on the screen then stays out of it, and what was asked doesn't.
        QCOMPARE(picturesIn(body), 0);
        QVERIFY(json(body).contains("Count"));
    }

    // It was writing its last words, and the user has gone on to the next thing.
    void leavesItAtDone_data() { kinds(); }
    void leavesItAtDone() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        const QByteArray bytes = stream(kind, "I have now put the sev", {});
        FakeServer server;
        server.answers = {whole(kind, stream(kind, {}, {{"callGGGG1", "click", {{"element", 1}}}})), {200, typeFor(kind), shred(bytes.left(bytes.size() - 60), 30), {}, Answer::Hang},
                          whole(kind, stream(kind, "Yes."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Put a seven there", {}});
        QTRY_COMPARE(heard.calls.size(), 1);
        engine->answerTool("callGGGG1", {"Clicked", {picture}}, true);
        QTRY_VERIFY(heard.text().contains("seve") || heard.text().contains("put the"));
        engine->leaveAtDone("[done] Done.");
        QVERIFY(!engine->busy());
        engine->send({"Is that correct?", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QVERIFY(heard.failed.isEmpty());
        const QJsonObject body = server.requests.at(2).body;
        QCOMPARE(flawIn(kind, body), QString());
        const QByteArray all = json(body);
        QVERIFY2(all.indexOf("Clicked") >= 0 && all.indexOf("[done] Done.") > all.indexOf("Clicked") && all.indexOf("Is that correct?") > all.indexOf("[done] Done."), all.constData());
        QVERIFY(!all.contains("stopped") && !all.contains("I have now put"));
        // It can still look at what it did.
        QCOMPARE(picturesIn(body), 1);

        // Halfway a step it is an interruption like any other.
        server.answers = {whole(kind, stream(kind, {}, {{"callHHHH1", "click", {{"element", 2}}}})), whole(kind, stream(kind, "Hello."))};
        engine->send({"And an eight", {}});
        QTRY_COMPARE(heard.calls.size(), 2);
        engine->leaveAtDone("[done] Done.");
        engine->send({"Hello", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QVERIFY(json(server.requests.last().body).contains("stopped this before it was done"));
    }

    void interruptsBetweenCalls_data() { kinds(); }
    void interruptsBetweenCalls() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, {}, {{"callFFFF1", "look", {}}, {"callFFFF2", "click", {{"element", 1}}}})),
                          whole(kind, stream(kind, "Hello."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.calls.size(), 2);
        engine->answerTool("callFFFF1", {"Seen", {picture}}, true);
        engine->interrupt();
        engine->answerTool("callFFFF2", {"Clicked", {}}, true);
        QVERIFY(!engine->busy());
        QTest::qWait(30);
        QCOMPARE(server.requests.size(), 1);

        engine->send({"Hello", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
        QCOMPARE(picturesIn(server.requests.at(1).body), 0);
        QVERIFY(json(server.requests.at(1).body).contains("stopped this before it was done"));
        QVERIFY(!json(server.requests.at(1).body).contains("Clicked"));
        QVERIFY(heard.failed.isEmpty());
    }

    void interruptsBeforeAnythingIsSent() {
        FakeServer server;
        server.answers = {whole(Responses, stream(Responses, "Hello."))};
        std::function<void(const QString &, const QString &)> later;
        ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true}, [&](auto done) { later = done; });
        engine.setUp("You help.", tools);
        Listener heard(&engine);
        engine.send({"Go\n\n<screen>\nWindow SampleNotes7851\n</screen>", {picture}});
        QTRY_VERIFY(later);
        engine.interrupt();
        std::exchange(later, {})(key, {});
        engine.send({"Hello", {}});
        QTRY_VERIFY(later);
        later(key, {});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(picturesIn(server.requests.first().body), 0);
        // The screen in words is as much of it as the picture.
        QVERIFY(!json(server.requests.first().body).contains("SampleNotes7851"));
        QVERIFY(json(server.requests.first().body).contains("Go"));
    }

    // The titles of the windows and the names of what is in them went along with every
    // request after it, though the user had stopped it, perhaps because of those.
    void whatWasOnTheScreenLeavesWithAStop_data() { kinds(); }
    void whatWasOnTheScreenLeavesWithAStop() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, {}, {{"callFFFF1", "look", {}}, {"callFFFF2", "click", {{"element", 1}}}})),
                          whole(kind, stream(kind, "Hello."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        const QString screen = "\n\n<screen>\nWindow %1\n</screen>";
        engine->send({"Where is it?" + screen.arg("SampleNotes7851"), {}});
        QTRY_COMPARE(heard.calls.size(), 2);
        engine->answerTool("callFFFF1", {"Seen." + screen.arg("SampleNotes7852"), {}}, true);
        engine->interrupt();
        engine->send({"And now?" + screen.arg("SampleNotes7853"), {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        const QJsonObject body = server.requests.at(1).body;
        QCOMPARE(flawIn(kind, body), QString());
        QVERIFY(!json(body).contains("SampleNotes7851") && !json(body).contains("SampleNotes7852"));
        for (const char *stays : {"Where is it?", "Seen.", "And now?", "SampleNotes7853"})
            QVERIFY2(json(body).contains(stays), stays);
    }

    void interruptsFromWithinTheText_data() { kinds(); }
    void interruptsFromWithinTheText() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, "One two three")), whole(kind, stream(kind, "Hello."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        auto once = connect(engine.get(), &Engine::textDelta, engine.get(), [&] { engine->interrupt(); });
        engine->send({"Count", {}});
        QTRY_COMPARE(heard.pieces.size(), 1);
        QTest::qWait(30);
        QCOMPARE(heard.pieces.size(), 1);
        QVERIFY(heard.finished.isEmpty() && heard.failed.isEmpty());
        disconnect(once);
        engine->send({"Hello", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
    }

    void startsOver_data() { kinds(); }
    void startsOver() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, "Noted.")), whole(kind, stream(kind, "What?")),
                          whole(kind, stream(kind, "What?"))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"The word is marmalade", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        engine->send({"Which word?", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QVERIFY(json(server.requests.at(1).body).contains("marmalade"));
        QVERIFY(json(server.requests.at(1).body).contains("Noted."));
        engine->reset();
        engine->send({"Which word?", {}});
        QTRY_COMPARE(heard.finished.size(), 3);
        QVERIFY(!json(server.requests.at(2).body).contains("marmalade"));
    }

    void anotherModelGoesOnWithTheConversation_data() { kinds(); }
    void anotherModelGoesOnWithTheConversation() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server;
        server.answers = {whole(kind, stream(kind, "Looking.", {{"a", "look", {}}})), whole(kind, stream(kind, "Noted.")),
                          whole(kind, stream(kind, "Marmalade."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"OK", {}}, true); });
        engine->send({"The word is marmalade", {}});
        QTRY_COMPARE(heard.finished.size(), 1);

        QVERIFY(engine->goOnWith({"another-model"}));
        engine->send({"Which word?", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QCOMPARE(server.requests.at(1).body["model"], server.requests.at(0).body["model"]);
        const QJsonObject body = server.requests.at(2).body;
        QCOMPARE(body["model"].toString(), "another-model");
        QCOMPARE(flawIn(kind, body), QString());
        const QByteArray all = json(body);
        for (const char *kept : {"The word is marmalade", "Looking.", "\"look\"", "Noted."})
            QVERIFY2(all.contains(kept), all);
        // What was under seal is for the model before, and so is the name OpenAI knows a call by.
        for (const char *gone : {"\"sealed\"", "\"signed\"", "\"fc_a\""})
            QVERIFY2(!all.contains(gone), all);
    }

    void onlyTheSpeedChanges() {
        FakeServer server;
        server.answers = {whole(Responses, stream(Responses, "Noted.")), whole(Responses, stream(Responses, "Marmalade."))};
        const auto engine = make(Responses, server);
        Listener heard(engine.get());
        engine->send({"The word is marmalade", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QVERIFY(engine->goOnWith({"gpt-6.2-sol", true}));
        engine->send({"Which word?", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QVERIFY(!server.requests.at(0).body.contains("service_tier"));
        QCOMPARE(server.requests.at(1).body["service_tier"].toString(), "priority");
        // The same model still has the use of its own thoughts.
        QVERIFY(json(server.requests.at(1).body).contains("\"sealed\""));
    }

    void anotherLocalModelIsLoadedAhead() {
        FakeServer server;
        const auto engine = make(Ollama, server);
        server.answers = {loaded(), loaded(), loaded(), loaded()};
        engine->warmUp();
        QTRY_COMPARE(server.requests.size(), 2);
        LocalProfile smaller;
        smaller.context = LocalProfile::small;
        QVERIFY(engine->goOnWith({"other-vl:4b", false, false, smaller, false}));
        engine->warmUp();
        QTRY_COMPARE(server.requests.size(), 4);
        for (const int which : {2, 3}) {
            QCOMPARE(server.requests.at(which).body["model"].toString(), "other-vl:4b");
            QCOMPARE(server.requests.at(which).body["options"]["num_ctx"].toInt(), LocalProfile::small);
        }
        QVERIFY(!engine->manner().points);
    }

    void explainsErrors_data() {
        QTest::addColumn<int>("number");
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("code");
        QTest::addColumn<int>("problem");
        QTest::addColumn<int>("requests");
        const QList<QPair<Kind, const char *>> all{{Chat, "chat"}, {Ollama, "ollama"}, {Responses, "responses"},
                                                   {Anthropic, "anthropic"}};
        for (const auto &[kind, name] : all) {
            const auto row = [kind = kind, name = name](int status, const QString &code, Engine::Problem problem, int requests) {
                QTest::addRow("%s %d %s", name, status, qPrintable(code)) << int(kind) << status << code << int(problem) << requests;
            };
            row(400, "", Engine::Problem::Failed, 1);
            row(401, "", Engine::Problem::SignIn, 1);
            row(402, "", Engine::Problem::Limit, 1);
            row(404, "model_not_found", Engine::Problem::NotSetUp, 1);
            row(429, "", Engine::Problem::Limit, 2);
            row(429, "insufficient_quota", Engine::Problem::Limit, 1);
            row(500, "", Engine::Problem::Failed, 2);
            row(529, "", Engine::Problem::Failed, 2);
        }
    }
    void explainsErrors() {
        QFETCH(int, number);
        QFETCH(int, status);
        QFETCH(QString, code);
        QFETCH(int, problem);
        QFETCH(int, requests);
        const Kind kind = Kind(number);
        const Answer trouble = error(status, {{"error", QJsonObject{{"message", "Bad thing with key " + key + " or sk-other-abcdefgh"},
                                                                    {"code", code}}}}, {"Retry-After: 0"});
        FakeServer server;
        server.answers = {trouble, trouble, trouble};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(int(heard.problem()), problem);
        QCOMPARE(server.requests.size(), requests);
        QVERIFY(!heard.message().isEmpty());
        QVERIFY2(!heard.message().contains(key) && !heard.message().contains("sk-other"), qPrintable(heard.message()));
        QVERIFY(!engine->busy() && heard.finished.isEmpty() && heard.pieces.isEmpty());

        // Asking again doesn't have the model read the question twice.
        server.answers = {whole(kind, stream(kind, "Hello."))};
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(json(server.requests.last().body).count("\"Hi\""), 1);
        QCOMPARE(flawIn(kind, server.requests.last().body), QString());
    }

    void neverRepeatsTheKey() {
        // One that doesn't look like a key to anybody but its owner.
        FakeServer server;
        ChatEngine engine({server.address("/v1"), "some-model", "marmalade", "custom", false});
        Listener heard(&engine);
        server.answers = {error(400, {{"error", "Unknown field near 'Bearer marmalade', or marmalade"}})};
        engine.send({"Hi", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QVERIFY(heard.message().contains("Unknown field near"));
        QVERIFY2(!heard.message().contains("marmalade"), qPrintable(heard.message()));
    }

    void triesOnceMore_data() { kinds(); }
    void triesOnceMore() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        const QJsonObject busy{{"error", QJsonObject{{"message", "Busy"}}}};
        FakeServer server;
        const auto engine = make(kind, server);
        Listener heard(engine.get());

        server.answers = {error(529, busy, {"Retry-After: 0"}), whole(kind, stream(kind, "One."))};
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.finished.size(), 1);

        // Hung up without a word.
        server.answers = {{200, typeFor(kind), {}, {}, Answer::Cut}, whole(kind, stream(kind, "Two."))};
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QCOMPARE(heard.finished.last().first().toString(), "Two.");
        QVERIFY(heard.failed.isEmpty());

        // It waits as long as the server asks.
        server.answers = {error(429, busy, {"Retry-After: 1"}), whole(kind, stream(kind, "Three."))};
        QElapsedTimer clock;
        clock.start();
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.finished.size(), 3);
        QVERIFY(clock.elapsed() >= 950);

        // But not for half a minute.
        const qsizetype before = server.requests.size();
        server.answers = {error(429, busy, {"Retry-After: 30"})};
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Limit);
        QCOMPARE(server.requests.size(), before + 1);
    }

    void doesNotRetryHalfAnAnswer_data() { kinds(); }
    void doesNotRetryHalfAnAnswer() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        const QByteArray bytes = stream(kind, "One two three four");
        FakeServer server;
        server.answers = {{200, typeFor(kind), shred(bytes.left(bytes.size() - 60), 200), {}, Answer::Cut}};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Count", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Unreachable);
        QVERIFY(!heard.pieces.isEmpty());
        QCOMPARE(server.requests.size(), 1);

        // Ended in good order, but before the answer did.
        server.answers = {{200, typeFor(kind), {bytes.left(bytes.size() / 2)}, {}, Answer::Whole},
                          {200, typeFor(kind), {bytes.left(bytes.size() / 2)}, {}, Answer::Whole}};
        engine->send({"Count", {}});
        QTRY_COMPARE(heard.failed.size(), 2);
        QCOMPARE(heard.problem(), Engine::Problem::Unreachable);
    }

    void retriesAnErrorInTheStream_data() { kinds(); }
    void retriesAnErrorInTheStream() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        QByteArray trouble;
        if (kind == Responses)
            trouble = said({{"type", "response.failed"},
                             {"response", QJsonObject{{"error", QJsonObject{{"code", "server_error"}, {"message", "Oops"}}}}}});
        else if (kind == Anthropic)
            trouble = said({{"type", "error"}, {"error", QJsonObject{{"type", "overloaded_error"}, {"message", "Overloaded"}}}});
        else if (kind == Chat)
            trouble = "data: " + json({{"error", QJsonObject{{"code", 502}, {"message", "Down"}}},
                                       {"choices", QJsonArray{QJsonObject{{"delta", QJsonObject{{"content", ""}}},
                                                                          {"finish_reason", "error"}}}}}) + "\n\n";
        else
            trouble = json({{"error", "llama runner exited"}}) + "\n";
        FakeServer server;
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        server.answers = {whole(kind, trouble), whole(kind, stream(kind, "Hello."))};
        engine->send({"Hi", {}});
        // Ollama only says what went wrong, not what kind of thing it is.
        if (kind == Ollama) {
            QTRY_COMPARE(heard.failed.size(), 1);
            QVERIFY(heard.message().contains("llama runner exited"));
            return;
        }
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.requests.size(), 2);
    }

    void failsOnSilence_data() { kinds(); }
    void failsOnSilence() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        const QByteArray bytes = stream(kind, "One two three four");
        FakeServer server;
        server.answers = {{200, typeFor(kind), {bytes.left(bytes.size() - 60)}, {}, Answer::Hang}};
        const auto engine = make(kind, server);
        engine->setPatience(400);
        Listener heard(engine.get());
        engine->send({"Count", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Unreachable);
        QVERIFY(!engine->busy());

        // Slow is not silent.
        server.answers = {{200, typeFor(kind), shred(bytes, int(bytes.size() / 20 + 1)), {}, Answer::Whole, 50}};
        engine->send({"Count", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.failed.size(), 1);
    }

    void doesNotWaitForTheServerToHangUp() {
        FakeServer server;
        Answer open = whole(Anthropic, stream(Anthropic, "Done."));
        open.end = Answer::Hang;
        server.answers = {open};
        const auto engine = make(Anthropic, server);
        Listener heard(engine.get());
        engine->send({"Hi", {}});
        QTRY_COMPARE_WITH_TIMEOUT(heard.finished.size(), 1, 1500);
    }

    void refusesToBeSentElsewhere_data() { kinds(); }
    void refusesToBeSentElsewhere() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        FakeServer server, other;
        server.answers = {error(307, {}, {"Location: " + other.address("/v1/steal").toEncoded()})};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Failed);
        QVERIFY(heard.message().contains("another address"));
        QVERIFY(other.requests.isEmpty());
        QCOMPARE(other.connections, 0);
    }

    void saysWhenNothingIsThere() {
        QUrl nowhere;
        {
            FakeServer gone;
            nowhere = gone.address("/v1");
        }
        ChatEngine local({nowhere, "some-vl:8b", {}, "ollama", true});
        Listener heard(&local);
        local.send({"Hi", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Unreachable);
        QCOMPARE(heard.message(), "Ollama isn't running. Start it and try again.");
        // A warm-up that fails is nobody's business.
        local.warmUp();
        QTest::qWait(30);
        QCOMPARE(heard.failed.size(), 1);
    }

    void saysWhenAKeyIsMissing() {
        FakeServer server;
        AnthropicEngine claude({server.address(), "claude-opus-5-6", {}});
        ResponsesEngine openai({server.address("/v1"), "gpt-6.2-sol", false}, [](auto done) { done({}, {}); });
        ChatEngine mistral({server.address("/v1"), "some-model", {}, "mistral", false});
        for (Engine *engine : QList<Engine *>{&claude, &openai, &mistral}) {
            Listener heard(engine);
            engine->send({"Hi", {}});
            QVERIFY(heard.failed.isEmpty() && engine->busy());
            QTRY_COMPARE(heard.failed.size(), 1);
            QCOMPARE(heard.problem(), Engine::Problem::NotSetUp);
            QVERIFY(!engine->busy());
        }
        QVERIFY(server.requests.isEmpty());

        // Somebody's own server may do without.
        ChatEngine custom({server.address("/v1"), "some-model", {}, "custom", false});
        Listener heard(&custom);
        server.answers = {{200, "text/html", {"<html>Welcome!</html>"}, {}, Answer::Whole}};
        custom.send({"Hi", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::NotSetUp);
        QCOMPARE(heard.message(), "There's no AI at the address of 127.0.0.1. Check it in Settings.");
    }

    void refusals() {
        FakeServer server;
        const auto claude = make(Anthropic, server);
        Listener heard(claude.get());
        server.answers = {whole(Anthropic, stream(Anthropic, {}, {{"toolu_1", "look", {}}})),
                          whole(Anthropic, said({{"type", "message_start"}})
                                    + said({{"type", "message_delta"},
                                             {"delta", QJsonObject{{"stop_reason", "refusal"},
                                                                   {"stop_details", QJsonObject{{"category", "cyber"}, {"explanation", "Not this."}}}}}})
                                    + said({{"type", "message_stop"}})),
                          whole(Anthropic, stream(Anthropic, "Hello."))};
        claude->send({"Something shady", {}});
        QTRY_COMPARE(heard.calls.size(), 1);
        claude->answerTool("toolu_1", {"Seen", {}}, true);
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Refused);
        QCOMPARE(heard.message(), "Claude declined this request. Not this.");
        // What was refused isn't sent along again.
        claude->send({"Hello", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QVERIFY(!json(server.requests.last().body).contains("shady"));
        QCOMPARE(flawIn(Anthropic, server.requests.last().body), QString());

        const auto openai = make(Responses, server);
        Listener openaiHeard(openai.get());
        server.answers = {whole(Responses, said({{"type", "response.refusal.delta"}, {"delta", "I can't help with that."}})
                                               + said({{"type", "response.completed"}, {"response", QJsonObject()}}))};
        openai->send({"Something shady", {}});
        QTRY_COMPARE(openaiHeard.failed.size(), 1);
        QCOMPARE(openaiHeard.problem(), Engine::Problem::Refused);
        QCOMPARE(openaiHeard.message(), "OpenAI declined this request. I can't help with that.");

        const auto chat = make(Chat, server);
        Listener chatHeard(chat.get());
        server.answers = {whole(Chat, chatChunk({{"content", ""}}, "content_filter"))};
        chat->send({"Something shady", {}});
        QTRY_COMPARE(chatHeard.failed.size(), 1);
        QCOMPARE(chatHeard.problem(), Engine::Problem::Refused);
    }

    // Chat Completions

    void gathersCalls_data() {
        QTest::addColumn<QByteArray>("bytes");
        QTest::addColumn<QStringList>("names");
        const auto call = [](const QJsonObject &fields, const QJsonObject &function) {
            QJsonObject piece = fields;
            piece["function"] = function;
            return QJsonObject{{"tool_calls", QJsonArray{piece}}};
        };
        const QByteArray end = chatChunk({}, "tool_calls") + "data: [DONE]\n\n";
        QTest::newRow("in pieces, by index")
            << chatChunk(call({{"index", 0}, {"id", "a"}}, {{"name", "click"}, {"arguments", ""}}))
                   + chatChunk(call({{"index", 0}}, {{"arguments", "{\"elem"}}))
                   + chatChunk(call({{"index", 1}, {"id", "b"}}, {{"name", "click"}, {"arguments", "{\"element\":"}}))
                   + chatChunk(call({{"index", 0}}, {{"arguments", "ent\":7}"}}))
                   + chatChunk(call({{"index", 1}}, {{"arguments", "8}"}})) + end
            << QStringList{"click 7", "click 8"};
        QTest::newRow("in pieces, without index or id")
            << chatChunk(call({}, {{"name", "click"}, {"arguments", "{\"element\""}}))
                   + chatChunk(call({}, {{"arguments", ":7}"}}))
                   + chatChunk(call({}, {{"name", "click"}, {"arguments", "{\"element\":8}"}})) + end
            << QStringList{"click 7", "click 8"};
        QTest::newRow("whole, all with index 0")
            << chatChunk(call({{"index", 0}, {"id", "a"}}, {{"name", "click"}, {"arguments", "{\"element\":7}"}}))
                   + chatChunk(call({{"index", 0}, {"id", "b"}}, {{"name", "click"}, {"arguments", "{\"element\":8}"}})) + end
            << QStringList{"click 7", "click 8"};
        QTest::newRow("arguments as an object")
            << chatChunk(call({{"index", 0}}, {{"name", "click"}, {"arguments", QJsonObject{{"element", 7}}}}))
                   + chatChunk(call({{"index", 0}}, {{"name", "click"}, {"arguments", QJsonObject{{"element", 8}}}})) + end
            << QStringList{"click 7", "click 8"};
        QTest::newRow("arguments packed twice, the same id twice, no [DONE]")
            << chatChunk(call({{"index", 0}, {"id", "a"}}, {{"name", "click"}, {"arguments", "\"{\\\"element\\\":7}\""}}))
                   + chatChunk(call({{"index", 1}, {"id", "a"}}, {{"name", "click"}, {"arguments", "{\"element\":8}"}}))
                   + chatChunk({}, "tool_calls")
            << QStringList{"click 7", "click 8"};
        QTest::newRow("no arguments at all")
            << chatChunk(call({{"index", 0}, {"id", "a"}}, {{"name", "look"}, {"arguments", ""}})) + end
            << QStringList{"look 0"};
        QTest::newRow("written as text")
            << chatChunk({{"content", "<tool"}}) + chatChunk({{"content", "_call>\n{\"name\": \"click\", \"argu"}})
                   + chatChunk({{"content", "ments\": {\"element\": 7}}\n</tool_call>\n<tool_call>{\"name\":\"click\",\"arguments\":\"{\\\"element\\\":8}\"}</tool_call>"}})
                   + chatChunk({}, "stop") + "data: [DONE]\n\n"
            << QStringList{"click 7", "click 8"};
        QTest::newRow("written as text after a thought")
            << chatChunk({{"content", "<think>Hm. {</thi"}}) + chatChunk({{"content", "nk>\n\n{\"name\": \"click\", \"parameters\": {\"element\": 7}}"}})
                   + chatChunk({}, "stop") + "data: [DONE]\n\n"
            << QStringList{"click 7"};
        QTest::newRow("written as text in a fence")
            << chatChunk({{"content", "```json\n{\"name\": \"look\", \"arguments\": {}}\n```"}}) + chatChunk({}, "stop") + "data: [DONE]\n\n"
            << QStringList{"look 0"};
    }
    void gathersCalls() {
        QFETCH(QByteArray, bytes);
        QFETCH(QStringList, names);
        FakeServer server;
        server.answers = {{200, typeFor(Chat), shred(bytes, 90), {}, Answer::Whole}, whole(Chat, stream(Chat, "Done."))};
        const auto engine = make(Chat, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"OK", {}}, true); });
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QStringList got, ids;
        for (const auto &call : std::as_const(heard.calls)) {
            got.append(QString("%1 %2").arg(call.at(1).toString()).arg(call.at(2).toJsonObject()["element"].toInt()));
            ids.append(call.at(0).toString());
        }
        QCOMPARE(got, names);
        QCOMPARE(QSet<QString>(ids.begin(), ids.end()).size(), names.size());
        QVERIFY(!ids.contains(""));
        QCOMPARE(heard.text(), "Done.");
        QCOMPARE(flawIn(Chat, server.requests.at(1).body), QString());
    }

    void findsACallAfterThoughtsWithoutABeginning() {
        FakeServer server;
        server.answers = {whole(Chat, chatChunk({{"content", "Let me see."}}) + chatChunk({{"content", "</think>"}})
                                          + stream(Chat, "{\"name\": \"click\", \"arguments\": {\"element\": 7}}"))};
        const auto engine = make(Chat, server);
        Listener heard(engine.get());
        engine->send({"Go", {}});
        QTRY_VERIFY(!heard.finished.isEmpty() || !heard.calls.isEmpty());
        QCOMPARE(heard.calls.size(), 1);
        QCOMPARE(heard.calls.first().at(2).toJsonObject()["element"].toInt(), 7);
    }

    void showsTextThatOnlyLooksLikeACall() {
        for (const QString &text : {QString("{\"name\": \"Anna\", \"arguments\": \"none\"}"), QString("```\nls -l\n```"),
                                    QString("{ is an opening brace"), QString("<tool_calls> is a tag")}) {
            FakeServer server;
            server.answers = {{200, typeFor(Chat), shred(stream(Chat, text), 20), {}, Answer::Whole}};
            const auto engine = make(Chat, server);
            Listener heard(engine.get());
            engine->send({"Go", {}});
            QTRY_COMPARE(heard.finished.size(), 1);
            QCOMPARE(heard.finished.first().first().toString(), text);
            QCOMPARE(heard.text(), text);
            QVERIFY(heard.calls.isEmpty());
        }
    }

    // Whoever asks what it looks like gets to see it, and it isn't done.
    void showsACallThatWasAskedAbout_data() {
        QTest::addColumn<QString>("asked");
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("done");
        const QString fence = "```json\n{\"name\": \"look\", \"arguments\": {}}\n```", bare = "{\"name\": \"look\", \"arguments\": {}}";
        const QString screen = "\n\n<screen>\n1 button Show JSON\n</screen>";
        QTest::newRow("asked for JSON") << "Show me an example of a tool call in JSON." + screen << fence << false;
        QTest::newRow("in Dutch") << "Hoe ziet zo'n functie eruit in json?" + screen << fence << false;
        QTest::newRow("without a fence") << "What does a tool call look like?" << bare << false;
        QTest::newRow("only on the screen") << "Take another look." + screen << fence << true;
        QTest::newRow("a file with that name") << "Open settings.json" + screen << fence << true;
        QTest::newRow("a button with that name") << "Click the JSON tab" + screen << fence << true;
        QTest::newRow("explained around it") << "Go" << "This is how I would look:\n" + fence << false;
        QTest::newRow("explained after it") << "Go" << fence + "\nThat looks at the screen." << false;
    }
    void showsACallThatWasAskedAbout() {
        QFETCH(QString, asked);
        QFETCH(QString, answer);
        QFETCH(bool, done);
        FakeServer server;
        server.answers = {{200, typeFor(Chat), shred(stream(Chat, answer), 20), {}, Answer::Whole}, whole(Chat, stream(Chat, "Done."))};
        const auto engine = make(Chat, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"OK", {}}, true); });
        engine->send({asked, {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.calls.size(), done ? 1 : 0);
        QCOMPARE(heard.text(), done ? QString("Done.") : answer);
    }

    void hidesThoughts_data() {
        QTest::addColumn<QStringList>("pieces");
        QTest::addColumn<QString>("shown");
        QTest::newRow("whole") << QStringList{"<think>Let me see.</think>\n\nThere."} << "There.";
        QTest::newRow("cut up") << QStringList{"<", "thi", "nk>Let ", "me <b> see.<", "/think", ">\n", "\nThe", "re."} << "There.";
        QTest::newRow("twice") << QStringList{"<think>a</think>One <think>b</think>two"} << "One two";
        QTest::newRow("only the end") << QStringList{"Let me see.", "</think>", "There."} << "There.";
        QTest::newRow("no thought") << QStringList{"1 < 2 and a <t", "able>"} << "1 < 2 and a <table>";
        QTest::newRow("ends like a tag") << QStringList{"Is 1 <"} << "Is 1 <";
    }
    void hidesThoughts() {
        QFETCH(QStringList, pieces);
        QFETCH(QString, shown);
        for (Kind kind : {Chat, Ollama}) {
            FakeServer server;
            QByteArray bytes;
            for (const QString &piece : std::as_const(pieces))
                bytes += kind == Chat ? chatChunk({{"content", piece}, {"reasoning_content", "secret musings"}})
                                      : json({{"message", QJsonObject{{"content", piece}, {"thinking", "secret musings"}}}}) + "\n";
            server.answers = {whole(kind, bytes + stream(kind, {}))};
            const auto engine = make(kind, server);
            Listener heard(engine.get());
            engine->send({"Go", {}});
            QTRY_COMPARE(heard.finished.size(), 1);
            QCOMPARE(heard.finished.first().first().toString(), shown);
            QVERIFY(!heard.text().contains("musings"));
        }
    }

    void handsBackBrokenArgumentsOnce_data() { kinds(); }
    void handsBackBrokenArgumentsOnce() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        if (kind == Ollama)
            QSKIP("Ollama reads the arguments itself");
        QByteArray broken = stream(kind, {}, {{"callGGGG1", "click", {{"element", 12345}}}});
        // Without its closing brace.
        broken.replace("12345}\"", "12345\"").replace("45}\"", "45\"");
        FakeServer server;
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        server.answers = {whole(kind, broken), whole(kind, stream(kind, {}, {{"callGGGG2", "click", {{"element", 5}}}})),
                          whole(kind, stream(kind, "Done."))};
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.calls.size(), 1);
        QCOMPARE(heard.calls.first().at(0).toString(), "callGGGG2");
        QCOMPARE(server.requests.size(), 2);
        QVERIFY(json(server.requests.at(1).body).contains("not a complete JSON object"));
        QCOMPARE(flawIn(kind, server.requests.at(1).body), QString());
        engine->answerTool("callGGGG2", {"OK", {}}, true);
        QTRY_COMPARE(heard.finished.size(), 1);

        broken.replace("callGGGG1", "callGGGG3");
        QByteArray again = broken;
        again.replace("callGGGG3", "callGGGG4");
        server.answers = {whole(kind, broken), whole(kind, again)};
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Failed);
        QCOMPARE(heard.calls.size(), 1);
    }

    void handsBackArgumentsThatAreNoObject_data() {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("a list") << chatChunk({{"tool_calls", QJsonArray{QJsonObject{{"index", 0}, {"id", "a"},
            {"function", QJsonObject{{"name", "click"}, {"arguments", QJsonArray{3}}}}}}}});
        QTest::newRow("a list, written as text") << chatChunk({{"content", "{\"name\":\"click\",\"arguments\":[3]}"}});
        QTest::newRow("a number, written as text") << chatChunk({{"content", "{\"name\":\"click\",\"arguments\":3}"}});
    }
    void handsBackArgumentsThatAreNoObject() {
        QFETCH(QByteArray, bytes);
        FakeServer server;
        server.answers = {whole(Chat, bytes + stream(Chat, {})), whole(Chat, stream(Chat, "Done."))};
        const auto engine = make(Chat, server);
        Listener heard(engine.get());
        engine->send({"Go", {}});
        QTRY_VERIFY(!heard.finished.isEmpty() || !heard.calls.isEmpty());
        QVERIFY(heard.calls.isEmpty());
        QVERIFY(json(server.requests.at(1).body).contains("not a complete JSON object"));
        QCOMPARE(flawIn(Chat, server.requests.at(1).body), QString());
    }

    void picturesFollowTheToolMessages() {
        FakeServer server;
        server.answers = {whole(Chat, stream(Chat, {}, {{"a", "look", {}}, {"b", "look", {}}})), whole(Chat, stream(Chat, "Done."))};
        ChatEngine engine({server.address("/v1/"), "mistral-medium-3.5", key, "mistral", false});
        engine.setUp("You help.", tools);
        Listener heard(&engine);
        connect(&engine, &Engine::toolCall, &engine, [&](const QString &id) { engine.answerTool(id, {"Seen " + id, {picture}}, id == "a"); });
        engine.send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        const Request request = server.requests.at(1);
        QCOMPARE(request.path, "/v1/chat/completions");
        QCOMPARE(request.headers.value("authorization"), "Bearer " + key.toUtf8());
        QCOMPARE(request.headers.value("user-agent"), "Omargo");
        QVERIFY(!request.body.contains("tool_choice"));
        const QJsonArray messages = request.body["messages"].toArray();
        QCOMPARE(messages.size(), 7);
        QCOMPARE(messages.at(3)["content"].toString(), "Seen a");
        QCOMPARE(messages.at(4)["content"].toString(), "Error: Seen b");
        // Mistral wants to hear from its model before it hears from the user.
        QCOMPARE(messages.at(5)["role"].toString(), "assistant");
        const QJsonArray content = messages.at(6)["content"].toArray();
        QCOMPARE(content.at(0)["text"].toString(), "The screen now:");
        QCOMPARE(content.at(1)["image_url"]["url"].toString(), "data:image/jpeg;base64," + picture.data.toBase64());
        QCOMPARE(content.size(), 3);
    }

    void givesBackWhatAProviderWantsBack() {
        FakeServer server;
        const QJsonObject signature{{"google", QJsonObject{{"thought_signature", "abc"}}}};
        const auto thought = [](const QString &text, const QJsonValue &signature) {
            return QJsonObject{{"reasoning_content", text}, {"reasoning_details", QJsonArray{QJsonObject{{"type", "reasoning.text"}, {"index", 0},
                                                                            {"text", text}, {"signature", signature}}}}};
        };
        server.answers = {whole(Chat, chatChunk(thought("Let me ", {})) + chatChunk(thought("see.", {})) + chatChunk(thought("", "sealed"))
                                    + chatChunk({{"tool_calls", QJsonArray{QJsonObject{{"index", 0}, {"id", "a"}, {"extra_content", signature},
                                                      {"function", QJsonObject{{"name", "look"}, {"arguments", "{}"}}}}}}}, "tool_calls")
                                    + "data: [DONE]\n\n"),
                          whole(Chat, stream(Chat, "Done."))};
        const auto engine = make(Chat, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"OK", {}}, true); });
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        const QJsonValue message = server.requests.at(1).body["messages"][2];
        QCOMPARE(message["reasoning_content"].toString(), "Let me see.");
        QCOMPARE(message["tool_calls"][0]["extra_content"].toObject(), signature);
        QCOMPARE(message["reasoning_details"].toArray().size(), 1);
        QCOMPARE(message["reasoning_details"][0]["text"].toString(), "Let me see.");
        QCOMPARE(message["reasoning_details"][0]["signature"].toString(), "sealed");
    }

    void ollamaGetsRoomAndStaysLoaded() {
        FakeServer server;
        const auto engine = make(Ollama, server);
        Listener heard(engine.get());
        server.answers = {loaded(), loaded(), whole(Ollama, stream(Ollama, {}, {{"", "look", {}}})), whole(Ollama, stream(Ollama, "Done."))};
        engine->warmUp();
        engine->warmUp();
        QTRY_COMPARE(server.requests.size(), 2);
        QTest::qWait(30);
        QCOMPARE(server.requests.size(), 2);
        const QJsonObject load = server.requests.at(0).body;
        QCOMPARE(server.requests.at(0).path, "/api/chat");
        QVERIFY(load["messages"].toArray().isEmpty());
        QCOMPARE(load["keep_alive"].toString(), "30m");

        engine->send({"Go", {picture}});
        QTRY_COMPARE(heard.calls.size(), 1);
        const QJsonObject first = server.requests.at(2).body;
        // Another size would make it load the model again.
        QCOMPARE(first["options"], load["options"]);
        QCOMPARE(first["options"]["num_ctx"].toInt(), 16384);
        QCOMPARE(first["keep_alive"].toString(), "30m");
        QCOMPARE(first["messages"][1]["images"][0].toString(), picture.data.toBase64());
        engine->answerTool(heard.calls.first().first().toString(), {"Seen", {picture}}, true);
        QTRY_COMPARE(heard.finished.size(), 1);
        const QJsonValue messages = server.requests.at(3).body["messages"];
        // Nothing before the end changes, or it would read everything again.
        QCOMPARE(messages[1], first["messages"][1]);
        QVERIFY(messages[2]["tool_calls"][0]["function"]["arguments"].isObject());
        QCOMPARE(messages[3]["tool_name"].toString(), "look");
        QCOMPARE(messages[3]["images"].toArray().size(), 1);
    }

    // It takes a PC's own hardware seconds, and every new conversation begins with the same.
    void ollamaReadsTheInstructionsAhead() {
        FakeServer server;
        const auto engine = make(Ollama, server);
        Listener heard(engine.get());
        server.answers = {loaded(), loaded(), whole(Ollama, stream(Ollama, "Done.")), whole(Ollama, stream(Ollama, "Done.")), loaded(), loaded(), loaded()};
        engine->reset();
        QTest::qWait(1200);
        // Nobody asked for the model yet.
        QCOMPARE(server.requests.size(), 0);
        engine->warmUp();
        QTRY_COMPARE(server.requests.size(), 2);
        const QJsonObject ahead = server.requests.at(1).body;
        QCOMPARE(server.requests.at(1).path, "/api/chat");
        QCOMPARE(ahead["options"]["num_predict"].toInt(), 1);
        QCOMPARE(ahead["messages"].toArray().size(), 2);
        // That is where it can go back to, so nothing of its own comes before it.
        QCOMPARE(ahead["messages"][1].toObject(), (QJsonObject{{"role", "assistant"}, {"content", ""}}));
        // It can only go on from what is the same to the letter.
        engine->send({"Go", {picture}});
        QTRY_COMPARE(heard.finished.size(), 1);
        const QJsonObject asked = server.requests.at(2).body;
        QCOMPARE(asked["messages"][0], ahead["messages"][0]);
        QCOMPARE(asked["tools"], ahead["tools"]);
        QCOMPARE(asked["options"]["num_ctx"], ahead["options"]["num_ctx"]);
        QVERIFY(!asked["options"].toObject().contains("num_predict"));
        engine->reset();
        engine->send({"Go again", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        // A long conversation can have pushed it out. If not, it takes no time.
        engine->reset();
        QTRY_COMPARE(server.requests.size(), 5);
        QCOMPARE(server.requests.at(4).body, ahead);
        // Once is enough.
        engine->reset();
        QTest::qWait(1200);
        QCOMPARE(server.requests.size(), 5);
        // Not when it is told something else from now on.
        engine->setUp("You help, in Dutch.", tools);
        QTRY_COMPARE(server.requests.size(), 6);
        QCOMPARE(server.requests.at(5).body["messages"][0]["content"].toString(), "You help, in Dutch.");
    }

    // Broken off, there is no place in it to go back to, and the next conversation would have to
    // begin all over. The request needs the same read, so it loses nothing by going after it.
    void aRequestGoesAfterTheReadingAhead() {
        FakeServer server;
        const auto engine = make(Ollama, server);
        Listener heard(engine.get());
        // The reading gets no answer.
        server.answers = {loaded()};
        engine->warmUp();
        QTRY_COMPARE(server.requests.size(), 2);
        server.answers = {whole(Ollama, stream(Ollama, "Done.")), loaded()};
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.requests.at(2).body["messages"][1]["content"].toString(), "Go");
        QVERIFY(heard.failed.isEmpty());
        QCOMPARE(server.gone, 0);
        // While the conversation goes on, the model is best left with that.
        QTest::qWait(1200);
        QCOMPARE(server.requests.size(), 3);
        // What nobody is going to ask any more is broken off.
        engine->setUp("You help, in Dutch.", tools);
        engine->send({"Go on", {}});
        QTRY_COMPARE(server.gone, 1);
    }

    void readsTheInstructionsAheadAfterAConversationToo() {
        FakeServer server;
        const auto engine = make(Ollama, server);
        Listener heard(engine.get());
        server.answers = {whole(Ollama, stream(Ollama, {}, {{"", "look", {}}}))};
        engine->send({"Open the menu", {picture}});
        QTRY_COMPARE(heard.calls.size(), 1);
        server.answers = {loaded(400), loaded()};
        engine->interrupt();
        QTRY_COMPARE(server.requests.size(), 2);
        QVERIFY(server.requests.at(1).body["messages"][1]["content"].toString().startsWith("Open the menu"));
        // They start over while it is at that.
        engine->reset();
        QTRY_COMPARE(server.requests.size(), 3);
        QCOMPARE(server.requests.at(2).body["messages"].toArray().size(), 2);
        QCOMPARE(server.requests.at(2).body["messages"][1]["role"].toString(), QString("assistant"));
    }

    // The older screens don't fit any more with the next one, and without them nearly all of it
    // has to be read again. That takes seconds, so it does so before anybody asks.
    void aFullConversationIsReadAhead_data() {
        QTest::addColumn<int>("lines");
        QTest::addColumn<QString>("ends");
        QTest::newRow("there is room") << 20 << "well";
        QTest::newRow("the next one doesn't fit") << 300 << "well";
        QTest::newRow("it is full") << 700 << "well";
        QTest::newRow("it was stopped") << 20 << "stopped";
    }
    void aFullConversationIsReadAhead() {
        QFETCH(int, lines);
        QFETCH(QString, ends);
        FakeServer server;
        const auto engine = make(Ollama, server);
        Listener heard(engine.get());
        const QString screen = "\n<screen>\n" + QString("[12] button \"Save\" at 120,340\n").repeated(lines) + "</screen>";
        server.answers = {whole(Ollama, stream(Ollama, {}, {{"", "look", {}}}))};
        if (ends == "well")
            server.answers << whole(Ollama, stream(Ollama, "It is open."));
        engine->send({"Open the menu" + screen, {picture}});
        QTRY_COMPARE(heard.calls.size(), 1);
        engine->answerTool(heard.calls.first().first().toString(), {"Seen" + screen, {picture}}, true);
        if (ends == "well") {
            QTRY_COMPARE(heard.finished.size(), 1);
        } else {
            QTRY_COMPARE(server.requests.size(), 2);
            engine->interrupt();
        }
        const bool reads = lines > 100 || ends == "stopped";
        server.answers = {whole(Ollama, stream(Ollama, "Done."))};
        if (reads)
            server.answers.prepend(loaded());
        QTest::qWait(1300);
        QCOMPARE(server.requests.size(), reads ? 3 : 2);
        engine->send({"Now close it" + screen, {picture}});
        QTRY_COMPARE(heard.finished.size(), ends == "well" ? 2 : 1);
        if (!reads)
            return;
        const QJsonArray ahead = server.requests.at(2).body["messages"].toArray(), asked = server.requests.at(3).body["messages"].toArray();
        QCOMPARE(server.requests.at(2).body["options"]["num_predict"].toInt(), 1);
        QCOMPARE(ahead.last().toObject(), (QJsonObject{{"role", "assistant"}, {"content", ""}}));
        QVERIFY(ahead.size() > 4);
        // All of it is what the request begins with, to the letter.
        for (qsizetype i = 0; i < ahead.size() - 1; ++i) {
            QCOMPARE(asked[i], ahead[i]);
            QVERIFY(!ahead[i]["content"].toString().contains("[12]") && !ahead[i].toObject().contains("images"));
        }
        QVERIFY(ahead[1]["content"].toString().startsWith("Open the menu"));
        QVERIFY(asked.last()["content"].toString().contains("[12]") && asked.last().toObject().contains("images"));
    }

    // Asked before the model was even there, it goes first.
    void aRequestGoesBeforeReadingAhead() {
        FakeServer server;
        const auto engine = make(Ollama, server);
        Listener heard(engine.get());
        server.answers = {loaded(100), whole(Ollama, stream(Ollama, "Done."))};
        server.answers.last().pause = 200;
        engine->warmUp();
        QTRY_COMPARE(server.requests.size(), 1);
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.requests.size(), 2);
        QCOMPARE(server.requests.at(1).body["messages"][1]["content"].toString(), "Go");
    }

    void nothingIsReadAheadForAModelThatMayNotBeAsked() {
        FakeServer server;
        ChatEngine engine({server.address("/v1"), "some-model-cloud", {}, "ollama", true, {}, true,
                           [](const QString &, const auto &done) { done("It runs somewhere else."); }});
        engine.setUp("You help.", tools);
        server.answers = {loaded()};
        engine.warmUp();
        QTRY_COMPARE(server.requests.size(), 1);
        QTest::qWait(100);
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(server.requests.first().body["messages"].toArray().isEmpty());
    }

    void otherLocalServersReadTheInstructionsAhead() {
        FakeServer server;
        ChatEngine engine({server.address("/v1"), "some-model", {}, "lmstudio", true});
        engine.setUp("You help.", tools);
        engine.warmUp();
        QTRY_COMPARE(server.requests.size(), 1);
        const Request request = server.requests.first();
        QCOMPARE(request.path, "/v1/chat/completions");
        QVERIFY(!request.headers.contains("authorization"));
        QCOMPARE(request.body["max_tokens"].toInt(), 1);
        QCOMPARE(request.body["messages"][0]["content"].toString(), "You help.");
        QCOMPARE(request.body["tools"].toArray().size(), 2);
    }

    // Nothing was asked yet, so nobody else needs to know what the user told Omargo
    // about themselves. The stand-in is a proxy, as no test reaches another PC.
    void nothingGoesAheadToAnotherPc_data() {
        QTest::addColumn<QString>("provider");
        for (const char *provider : {"ollama", "llamacpp", "lmstudio", "custom"})
            QTest::newRow(provider) << provider;
    }
    void nothingGoesAheadToAnotherPc() {
        QFETCH(QString, provider);
        FakeServer proxy;
        const QNetworkProxy before = QNetworkProxy::applicationProxy();
        QNetworkProxy::setApplicationProxy({QNetworkProxy::HttpProxy, "127.0.0.1", proxy.serverPort()});
        const auto restore = qScopeGuard([&] { QNetworkProxy::setApplicationProxy(before); });
        ChatEngine engine({QUrl("http://192.168.1.20:8080/v1"), "some-model", {}, provider, true});
        engine.setUp(Tools::instructions("My boat is called Marmalade."), Tools::definitions());
        engine.warmUp();
        QTRY_COMPARE(proxy.connections, 1);
        QTest::qWait(100);
        QCOMPARE(proxy.requests.size(), 0);
        // With a request of the user's it does go along, over that same connection.
        engine.send({"What is my boat called?", {}});
        QTRY_COMPARE(proxy.requests.size(), 1);
        QVERIFY(json(proxy.requests.first().body).contains("Marmalade"));
        QCOMPARE(proxy.connections, 1);
    }

    void saysWhatAModelCannotDo() {
        const QList<QPair<int, QString>> messages{
            {400, "registry.ollama.ai/library/some:4b does not support tools"},
            {404, "No endpoints found that support image input"},
            {500, "image input is not supported - hint: if this is unexpected, you may need to provide the mmproj"},
        };
        for (const auto &[status, message] : messages) {
            FakeServer server;
            server.answers = {error(status, {{"error", message}})};
            const auto engine = make(Chat, server);
            Listener heard(engine.get());
            engine->send({"Go", {}});
            QTRY_COMPARE(heard.failed.size(), 1);
            QCOMPARE(heard.problem(), Engine::Problem::Unsupported);
            QCOMPARE(server.requests.size(), 1);
        }
        // Some say it with a status that means all is well, and in capitals.
        FakeServer server;
        server.answers = {error(200, {{"error", messages.first().second}})};
        server.answers.first().type = "Application/JSON";
        const auto engine = make(Chat, server);
        Listener heard(engine.get());
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Unsupported);
    }

    // Responses

    void responsesFollowThePlansRules() {
        FakeServer server;
        int asked = 0;
        ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true},
                               [&](auto done) { QTimer::singleShot(5, &engine, [&asked, done] { done(QString("token-%1").arg(++asked), {}); }); });
        engine.setUp("You help.", tools);
        Listener heard(&engine);
        QSignalSpy used(&engine, &Engine::tokensUsed);
        server.answers = {whole(Responses, stream(Responses, "Looking.", {{"call_1", "look", {}}})),
                          whole(Responses, stream(Responses, "Done.")), whole(Responses, stream(Responses, "Again."))};
        engine.send({"Go", {picture}});
        QTRY_COMPARE(heard.calls.size(), 1);
        engine.answerTool("call_1", {"Seen", {picture}}, true);
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.requests.at(0).headers.value("authorization"), "Bearer token-1");
        QCOMPARE(server.requests.at(1).headers.value("authorization"), "Bearer token-2");
        QCOMPARE(server.requests.at(0).path, "/v1/responses");
        QCOMPARE(used.size(), 2);
        QCOMPARE(used[0], (QVariantList{900, 800, 7}));

        const QJsonObject body = server.requests.at(1).body;
        QCOMPARE(body["store"], QJsonValue(false));
        QCOMPARE(body["stream"], QJsonValue(true));
        QCOMPARE(body["instructions"].toString(), "You help.");
        QCOMPARE(body["include"].toArray(), QJsonArray{"reasoning.encrypted_content"});
        QCOMPARE(body["reasoning"]["effort"].toString(), "low");
        QCOMPARE(body["tools"][0]["type"].toString(), "function");
        QCOMPARE(body["tools"][0]["strict"], QJsonValue(false));
        for (const char *field : {"temperature", "top_p", "max_output_tokens", "previous_response_id", "metadata", "user",
                                  "truncation", "background", "conversation", "prompt"})
            QVERIFY(!body.contains(QLatin1String(field)));
        const QJsonArray input = body["input"].toArray();
        QCOMPARE(input.size(), 5);
        QCOMPARE(input.at(1)["encrypted_content"].toString(), "sealed");
        QCOMPARE(input.at(2)["phase"].toString(), "final_answer");
        QCOMPARE(input.at(4)["output"][1]["type"].toString(), "input_image");
        QVERIFY(!json(body).contains("\"system\""));

        const QString conversation = body["prompt_cache_key"].toString();
        QVERIFY(!conversation.isEmpty());
        QCOMPARE(server.requests.at(0).body["prompt_cache_key"].toString(), conversation);
        engine.reset();
        engine.send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QVERIFY(server.requests.at(2).body["prompt_cache_key"].toString() != conversation);
    }

    void fastModeIsOnlyWhereItIsAskedFor() {
        for (const bool fast : {false, true}) {
            FakeServer server;
            server.answers = {whole(Responses, stream(Responses, "Done."))};
            ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true, fast}, [](auto done) { done("token", {}); });
            Listener heard(&engine);
            engine.send({"Go", {}});
            QTRY_COMPARE(heard.finished.size(), 1);
            QCOMPARE(server.requests.at(0).body["service_tier"].toString(), fast ? "priority" : "");
        }
    }

    void withoutFastModeItGoesOnAtTheUsualSpeed() {
        FakeServer server;
        server.answers = {{400, "application/json",
                           {json({{"error", QJsonObject{{"code", "subscription_sharing_unsupported_capability"}, {"message", "No."}}}})},
                           {}, Answer::Whole},
                          whole(Responses, stream(Responses, "Done.")), whole(Responses, stream(Responses, "Again."))};
        ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true, true}, [](auto done) { done("token", {}); });
        Listener heard(&engine);
        engine.send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.finished.first().first().toString(), "Done.");
        QVERIFY(heard.failed.isEmpty());
        QCOMPARE(server.requests.at(0).body["service_tier"].toString(), "priority");
        QVERIFY(!server.requests.at(1).body.contains("service_tier"));
        // And it doesn't cost a second request the next time.
        engine.send({"More", {}});
        QTRY_COMPARE(heard.finished.size(), 2);
        QCOMPARE(server.requests.size(), 3);
        QVERIFY(!server.requests.at(2).body.contains("service_tier"));
    }

    // Left alone some of them think for half a minute, and Claude reads everything again every time.
    void openRouterIsAskedForWhatTheModelCan() {
        for (const QString &model : {QString("anthropic/claude-some"), QString("google/some-thinker"), QString("meta/some-plain")}) {
            FakeServer server;
            server.answers = {whole(Chat, stream(Chat, "Done."))};
            ChatEngine::Options options{server.address("/v1"), model, key, "openrouter"};
            options.about = [](const QString &model) {
                AiModel about;
                about.id = model;
                about.thinks = !model.contains("plain");
                return about;
            };
            ChatEngine engine(options);
            engine.setUp("You help.", tools);
            Listener heard(&engine);
            engine.send({"Go", {}});
            QTRY_COMPARE(heard.finished.size(), 1);
            const QJsonObject body = server.requests.first().body;
            QCOMPARE(body["reasoning"]["effort"].toString(), model.contains("plain") ? "" : "low");
            QCOMPARE(body.contains("reasoning"), !model.contains("plain"));
            QCOMPARE(body["cache_control"]["type"].toString(), model.startsWith("anthropic/") ? "ephemeral" : "");
            QCOMPARE(body.contains("cache_control"), model.startsWith("anthropic/"));
        }
    }

    // The next token of a plan comes from another server, which is better over with by then.
    void aPlansTokenIsAskedForAhead() {
        FakeServer server;
        for (const bool plan : {true, false}) {
            int asked = 0;
            ResponsesEngine engine({server.address("/v1"), "some-model", plan}, [&asked](const auto &done) {
                ++asked;
                done("token", {});
            });
            engine.warmUp();
            QCOMPARE(asked, plan ? 1 : 0);
        }
        QCOMPARE(server.requests.size(), 0);
    }

    void responsesWithoutAToken() {
        FakeServer server;
        std::function<void(const QString &, const QString &)> later;
        ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true}, [&](auto done) { later = done; });
        Listener heard(&engine);
        engine.send({"Go", {}});
        QTRY_VERIFY(later);
        later({}, "Sign in again.");
        QCOMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::SignIn);
        QCOMPARE(heard.message(), "Sign in again.");

        // One that comes after the user stopped starts nothing.
        later = {};
        engine.send({"Go", {}});
        QTRY_VERIFY(later);
        const auto old = later;
        engine.interrupt();
        old("token", {});
        QTest::qWait(30);
        QVERIFY(server.requests.isEmpty());
        QVERIFY(!engine.busy());
        QCOMPARE(heard.failed.size(), 1);
    }

    void explainsThePlan_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("problem");
        QTest::addColumn<QString>("words");
        const auto coded = [](const char *code) { return json({{"error", QJsonObject{{"code", code}, {"message", "No."}}}}); };
        QTest::newRow("plan") << 403 << coded("subscription_sharing_user_not_eligible") << int(Engine::Problem::Refused) << "plan can't be used in other apps";
        QTest::newRow("used up") << 429 << coded("subscription_sharing_usage_limit_exceeded") << int(Engine::Problem::Limit) << "Usage";
        QTest::newRow("signed out") << 401 << json({{"detail", "Not accepted"}}) << int(Engine::Problem::SignIn) << "Sign in again";
        QTest::newRow("region") << 403 << coded("unsupported_country_region_territory") << int(Engine::Problem::Refused) << "country";
        QTest::newRow("policy") << 403 << json({{"detail", "Forbidden"}}) << int(Engine::Problem::Refused) << "country";
    }
    void explainsThePlan() {
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        QFETCH(int, problem);
        QFETCH(QString, words);
        FakeServer server;
        server.answers = {{status, "application/json", {body}, {}, Answer::Whole}};
        ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true}, [](auto done) { done("token", {}); });
        Listener heard(&engine);
        engine.send({"Go", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(int(heard.problem()), problem);
        QVERIFY2(heard.message().contains(words), qPrintable(heard.message()));
        QCOMPARE(server.requests.size(), 1);
    }

    void usageLimitInTheStream() {
        FakeServer server;
        server.answers = {whole(Responses, said({{"type", "response.created"}, {"response", QJsonObject()}})
                                               + said({{"type", "response.failed"},
                                                        {"response", QJsonObject{{"error", QJsonObject{{"code", "subscription_sharing_usage_limit_exceeded"}}}}}}))};
        ResponsesEngine engine({server.address("/v1"), "gpt-6.2-sol", true}, [](auto done) { done("token", {}); });
        Listener heard(&engine);
        engine.send({"Go", {}});
        QTRY_COMPARE(heard.failed.size(), 1);
        QCOMPARE(heard.problem(), Engine::Problem::Limit);
        QCOMPARE(server.requests.size(), 1);
    }

    // Messages

    void claudeGetsWhatItAsksFor() {
        FakeServer server;
        const auto engine = make(Anthropic, server);
        Listener heard(engine.get());
        for (int i = 0; i < 7; ++i)
            server.answers.append(whole(Anthropic, stream(Anthropic, "Step.", {{QString("toolu_%1").arg(i), "click", {{"element", i}}}})));
        server.answers.append(whole(Anthropic, stream(Anthropic, "Done.")));
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"OK", {picture}}, id != "toolu_6"); });
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);

        const Request request = server.requests.last();
        QCOMPARE(request.path, "/v1/messages");
        QCOMPARE(request.headers.value("x-api-key"), key.toUtf8());
        QCOMPARE(request.headers.value("anthropic-version"), "2026-10-21");
        QCOMPARE(request.headers.value("anthropic-beta"), "thinking-binding-controls-2026-08-01,server-side-fallback-2026-07-01");
        QVERIFY(!request.headers.contains("authorization"));
        const QJsonObject body = request.body;
        QCOMPARE(body["output_config"]["effort"].toString(), "low");
        QCOMPARE(body["thinking"]["type"].toString(), "adaptive");
        QCOMPARE(body["thinking"]["block_binding"]["prefix_mismatch_behavior"].toString(), "drop_block");
        QCOMPARE(body["fallbacks"].toString(), "default");
        QVERIFY(!body.contains("temperature") && !body.contains("tool_choice"));
        QCOMPARE(body["system"][0]["cache_control"]["type"].toString(), "ephemeral");
        QCOMPARE(body["tools"][0]["input_schema"].toObject(), tools.first()["parameters"].toObject());

        const QJsonArray messages = body["messages"].toArray();
        QCOMPARE(messages.size(), 15);
        // An answer goes back as it came, thoughts and all.
        const QJsonValue answer = messages.at(1)["content"];
        QCOMPARE(answer[0].toObject(), (QJsonObject{{"type", "thinking"}, {"thinking", ""}, {"signature", "signed"}}));
        QCOMPARE(answer[1]["text"].toString(), "Step.");
        QCOMPARE(answer[2]["input"].toObject(), (QJsonObject{{"element", 0}}));
        // Three pictures are left, and there is a mark at the end and one right before them.
        QCOMPARE(picturesIn(body), 3);
        QStringList marked;
        for (qsizetype i = 0; i < messages.size(); ++i)
            for (const QJsonValue &block : messages.at(i)["content"].toArray())
                if (block.toObject().contains("cache_control"))
                    marked.append(QString::number(i));
        QCOMPARE(marked, (QStringList{"8", "14"}));
        // Claude takes no picture in an error, so it's only an error in words.
        const QJsonValue failed = messages.at(14)["content"][0];
        QVERIFY(failed["is_error"].isUndefined());
        QCOMPARE(failed["content"][0]["text"].toString(), "Error: OK");
        QCOMPARE(failed["content"][1]["source"]["media_type"].toString(), "image/jpeg");
    }

    void olderClaudesGetNoThinking() {
        for (const char *model : {"claude-haiku-4-5", "claude-haiku-4-5-20251001", "claude-sonnet-4-5", "claude-opus-4-1"}) {
            FakeServer server;
            AnthropicEngine engine({server.address(), model, key});
            engine.send({"Go", {}});
            QTRY_COMPARE(server.requests.size(), 1);
            const Request request = server.requests.first();
            QVERIFY(!request.body.contains("thinking") && !request.body.contains("output_config") && !request.body.contains("fallbacks"));
            QVERIFY(!request.headers.contains("anthropic-beta"));
        }
        for (const char *model : {"claude-haiku-5-5", "claude-sonnet-5", "claude-opus-4-6", "claude-opus-4-8", "claude-opus-7"}) {
            FakeServer server;
            AnthropicEngine engine({server.address(), model, key});
            engine.send({"Go", {}});
            QTRY_COMPARE(server.requests.size(), 1);
            QVERIFY(server.requests.first().body.contains("thinking"));
            QVERIFY(!server.requests.first().body.contains("fallbacks"));
        }
    }

    void anotherClaudeTakesOver() {
        const auto block = [](int index, const QJsonObject &content) {
            return said({{"type", "content_block_start"}, {"index", index}, {"content_block", content}})
                + said({{"type", "content_block_stop"}, {"index", index}});
        };
        const QJsonObject switched{{"type", "fallback"}, {"from", QJsonObject{{"model", "claude-opus-5-6"}}}, {"to", QJsonObject{{"model", "claude-opus-4-8"}}}};
        FakeServer server;
        server.answers = {whole(Anthropic, said({{"type", "message_start"}})
                                    + block(0, {{"type", "thinking"}, {"thinking", ""}, {"signature", "old"}})
                                    + block(1, {{"type", "tool_use"}, {"id", "toolu_old"}, {"name", "click"}, {"input", QJsonObject()}})
                                    + block(2, switched)
                                    + block(3, {{"type", "tool_use"}, {"id", "toolu_new"}, {"name", "look"}, {"input", QJsonObject()}})
                                    + said({{"type", "message_delta"}, {"delta", QJsonObject{{"stop_reason", "tool_use"}}}})
                                    + said({{"type", "message_stop"}})),
                          whole(Anthropic, stream(Anthropic, "Done."))};
        const auto engine = make(Anthropic, server);
        Listener heard(engine.get());
        connect(engine.get(), &Engine::toolCall, engine.get(), [&](const QString &id) { engine->answerTool(id, {"OK", {}}, true); });
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(heard.calls.size(), 1);
        QCOMPARE(heard.calls.first().first().toString(), "toolu_new");
        const QJsonArray content = server.requests.at(1).body["messages"][1]["content"].toArray();
        QCOMPARE(content.size(), 2);
        QCOMPARE(content.at(0).toObject(), switched);
        QCOMPARE(flawIn(Anthropic, server.requests.at(1).body), QString());
    }

    void cutOffCallsAreNotRun() {
        FakeServer server;
        QByteArray cut = stream(Anthropic, {}, {{"toolu_1", "look", {}}});
        cut.replace("\"stop_reason\":\"tool_use\"", "\"stop_reason\":\"max_tokens\"");
        server.answers = {whole(Anthropic, cut), whole(Anthropic, stream(Anthropic, "Done."))};
        const auto engine = make(Anthropic, server);
        Listener heard(engine.get());
        engine->send({"Go", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QVERIFY(heard.calls.isEmpty());
        QCOMPARE(flawIn(Anthropic, server.requests.at(1).body), QString());
    }

    void warmsTheConnection_data() { kinds(); }
    void warmsTheConnection() {
        QFETCH(int, number);
        const Kind kind = Kind(number);
        if (kind == Ollama)
            QSKIP("Loads its model instead");
        FakeServer server;
        server.answers = {whole(kind, stream(kind, "Hello."))};
        const auto engine = make(kind, server);
        Listener heard(engine.get());
        engine->warmUp();
        QTRY_COMPARE(server.connections, 1);
        engine->warmUp();
        engine->send({"Hi", {}});
        QTRY_COMPARE(heard.finished.size(), 1);
        QCOMPARE(server.connections, 1);
        QCOMPARE(server.requests.size(), 1);
    }
};

QTEST_GUILESS_MAIN(EnginesTests)
#include "engines_tests.moc"
