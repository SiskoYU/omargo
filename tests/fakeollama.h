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
    };
    QList<Model> models{{"qwen3.5:4b", "d1"}, {"bonsai-2:9b", "d2"}};
    // The body of every request for an answer, and of those that only load a model.
    QList<QJsonObject> chats, loads;
    // Each answer is a list of lines. Without one it stays quiet.
    QList<QByteArray> answers;
    // How long it takes to say which models it has.
    int slowly = 0;
    std::function<QByteArray(const QJsonObject &body)> says;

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
        QByteArray answer = "{}";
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
                    answer = line({{"capabilities", model.abilities}, {"thinking", model.thinking}});
        } else if (path == "/api/ps") {
            answer = line({{"models", QJsonArray{QJsonObject{{"name", "qwen3.5:4b"}, {"model", "qwen3.5:4b"}, {"size", 4e9}, {"size_vram", 3e9}}}}});
        } else if (path == "/api/chat") {
            if (body["messages"].toArray().isEmpty()) {
                loads << body;
            } else {
                chats << body;
                if (!says && answers.isEmpty())
                    return;
                answer = says ? says(body) : answers.takeFirst();
            }
        }
        const QByteArray reply = "HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\nContent-Length: " + QByteArray::number(answer.size()) + "\r\n\r\n" + answer;
        if (path == "/api/tags" && slowly > 0)
            QTimer::singleShot(slowly, socket, [socket, reply] { socket->write(reply); });
        else
            socket->write(reply);
    }
};
