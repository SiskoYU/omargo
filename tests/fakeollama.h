#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>

// An Ollama with the two models of docs/local-models.md that says what a test has
// it say, and keeps every request, to see what Omargo really sends.
class FakeOllama : public QTcpServer {
public:
    struct Model {
        QString name, digest;
        QJsonArray abilities{"completion", "vision", "tools", "thinking"};
        QJsonValue thinking = QJsonObject{{"values", QJsonArray{false, true}}, {"default", true}};
        // Where it really runs, when that is somewhere else.
        QString remote = {};
        int most = 262144;
    };
    QList<Model> models{{"qwen3.5:4b", "d1"}, {"bonsai-2:9b", "d2"}};
    // The body of every request for an answer, of those that only load a model, and of those that
    // have it read what every conversation begins with while nobody waits.
    QList<QJsonObject> chats, loads, aheads;
    // Each answer is a list of lines. Without one it stays quiet.
    QList<QByteArray> answers;
    // How long it takes to say which models it has.
    int slowly = 0;
    std::function<QByteArray(const QJsonObject &body)> says;
    // What it did, in order: "load <tokens>", "unload", and "chat".
    QStringList did;
    // How much of a model is on the card with so much room, in percent, what goes
    // wrong with that much, and whether it never finishes loading.
    std::function<int(int context)> onCard = [](int) { return 75; };
    std::function<QString(int context)> trouble;
    bool hangs = false;
    // The status of an answer, where that isn't that all is well.
    std::function<QByteArray(const QJsonObject &body)> refuses;
    // What it says about the models that are loaded, and about one of them, where
    // that is something else than what is true. An empty one is an error.
    std::function<QByteArray()> loaded;
    std::function<QByteArray(const QString &model)> shows;

    FakeOllama() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        listen(QHostAddress::LocalHost);
    }
    QString address() const { return QString("http://127.0.0.1:%1").arg(serverPort()); }

    static QByteArray line(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + "\n"; }
    static QByteArray last(const QString &reason = "stop") {
        return line({{"message", QJsonObject{{"role", "assistant"}, {"content", ""}}}, {"done", true}, {"done_reason", reason}, {"total_duration", 3.5e9},
                     {"load_duration", 1e8}, {"prompt_eval_count", 700}, {"prompt_eval_cached_count", 200}, {"prompt_eval_duration", 1.5e9}, {"eval_count", 24}, {"eval_duration", 1.9e9}});
    }
    static QByteArray text(const QString &words, const QString &reason = "stop") {
        return line({{"message", QJsonObject{{"role", "assistant"}, {"content", words}}}, {"done", false}}) + last(reason);
    }
    static QByteArray call(const QString &tool, const QByteArray &arguments, const QString &reason = "stop") { return calls({{tool, arguments}}, reason); }
    static QByteArray calls(const QList<std::pair<QString, QByteArray>> &all, const QString &reason = "stop") {
        QByteArray bytes;
        for (const auto &[tool, arguments] : all)
            bytes += line({{"message", QJsonObject{{"role", "assistant"}, {"content", ""},
                                                   {"tool_calls", QJsonArray{QJsonObject{{"function", QJsonObject{{"name", tool}, {"arguments", QJsonDocument::fromJson(arguments).object()}}}}}}}},
                           {"done", false}});
        return bytes + last(reason);
    }

private:
    QString m_loaded;
    int m_context = 0;

    void serve(QTcpSocket *socket) {
        const QByteArray all = socket->property("read").toByteArray() + socket->readAll();
        socket->setProperty("read", all);
        const qsizetype end = all.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        qsizetype size = 0;
        const QByteArrayList lines = all.left(end).split('\n');
        for (const QByteArray &line : lines)
            if (line.toLower().startsWith("content-length:"))
                size = line.mid(15).trimmed().toLongLong();
        if (all.size() < end + 4 + size)
            return;
        socket->setProperty("read", all.mid(end + 4 + size));
        const QByteArray path = lines.first().split(' ').value(1);
        const QJsonObject body = QJsonDocument::fromJson(all.mid(end + 4, size)).object();
        QByteArray answer = "{}", status = "200 OK";
        if (path == "/api/tags") {
            QJsonArray list;
            for (const Model &model : std::as_const(models)) {
                QJsonObject one{{"name", model.name}, {"model", model.name}, {"size", 3.4e9}, {"digest", model.digest}};
                if (!model.remote.isEmpty())
                    one["remote_host"] = model.remote;
                list << one;
            }
            answer = line({{"models", list}});
        } else if (path == "/api/show") {
            for (const Model &model : std::as_const(models))
                if (body["model"] == model.name)
                    answer = line({{"capabilities", model.abilities}, {"thinking", model.thinking},
                                   {"model_info", QJsonObject{{"general.architecture", "made"}, {"made.context_length", model.most}}}});
            if (shows)
                answer = shows(body["model"].toString());
        } else if (path == "/api/ps") {
            QJsonArray list;
            if (!m_loaded.isEmpty())
                list << QJsonObject{{"name", m_loaded}, {"model", m_loaded}, {"size", 4e9}, {"size_vram", 4e7 * onCard(m_context)}, {"context_length", m_context}};
            answer = loaded ? loaded() : line({{"models", list}});
        } else if (path == "/api/generate") {
            did << "unload";
            m_loaded.clear();
        } else if (path == "/api/chat") {
            const int context = body["options"]["num_ctx"].toInt();
            const bool loads = body["messages"].toArray().isEmpty();
            // With an answer that is empty it goes on from there.
            if (const QJsonValue last = body["messages"].toArray().last(); last["role"] == "assistant" && last["content"] == "" && body["options"]["num_predict"] == 1) {
                aheads << body;
                return reply(socket, this->last("length"));
            }
            did << (loads ? "load " + QString::number(context) : "chat");
            if (loads) {
                this->loads << body;
                if (hangs)
                    return;
            }
            if (const QString wrong = loads && trouble ? trouble(context) : QString(); !wrong.isEmpty()) {
                status = "500 Internal Server Error";
                answer = line({{"error", wrong}});
            } else {
                m_loaded = body["model"].toString();
                m_context = context;
            }
            if (!loads) {
                chats << body;
                if (!says && answers.isEmpty())
                    return;
                answer = says ? says(body) : answers.takeFirst();
                if (const QByteArray no = refuses ? refuses(body) : QByteArray(); !no.isEmpty()) {
                    status = no;
                    answer = line({{"error", "Too many requests."}});
                }
                // Still thinking about it.
                if (answer.isNull())
                    return;
            }
        }
        if (answer.isEmpty())
            status = "500 Internal Server Error";
        if (path == "/api/tags" && slowly > 0)
            QTimer::singleShot(slowly, socket, [socket, answer, status] { reply(socket, answer, status); });
        else
            reply(socket, answer, status);
    }

    static void reply(QTcpSocket *socket, const QByteArray &answer, const QByteArray &status = "200 OK") {
        socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/x-ndjson\r\nContent-Length: " + QByteArray::number(answer.size()) + "\r\n\r\n" + answer);
    }
};
