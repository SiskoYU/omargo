#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>
#include <memory>

#include "localdecider.h"

// As much of Ollama as the small model that decides needs: a graphics card with so much room, and
// models that go in and out of it the way Ollama has it. The one before goes when the next one
// takes more than 80% of what is left.
class SmallOllama : public QTcpServer {
public:
    SmallOllama() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    qsizetype size = 0;
                    for (const QByteArray &line : buffer->left(end).split('\n'))
                        if (line.toLower().startsWith("content-length:"))
                            size = line.mid(15).trimmed().toLongLong();
                    if (end < 0 || buffer->size() < end + 4 + size)
                        return;
                    const QString path = QString::fromLatin1(buffer->left(end).split(' ').value(1));
                    const QJsonObject body = QJsonDocument::fromJson(buffer->mid(end + 4, size)).object();
                    if (buffer->left(end).contains("Bearer secret"))
                        isOpen = true;
                    buffer->clear();
                    asked << path;
                    take(socket, path, body);
                });
                connect(socket, &QTcpSocket::disconnected, socket, [this, socket] {
                    if (socket == pulling)
                        pulling = nullptr;
                    socket->deleteLater();
                });
            }
        });
        listen(QHostAddress::LocalHost);
    }

    QString address() const { return QString("http://127.0.0.1:%1").arg(serverPort()); }
    int times(const QString &path) const { return int(asked.count(path)); }
    bool isLoaded(const QString &model) const { return loaded.contains(model); }

    // In GB, and how large each model is.
    double room = 24;
    bool isOpen = true; // To who has no key for that other program.
    double taken = 0; // By a model in another program, which loads that when it is asked something.
    QMap<QString, double> models{{"ai:9b", 8}};
    bool has = false, tooOld = false;
    int after = 5; // Milliseconds for one question.
    double whole = 0.9; // That what came out is all that they want.
    QString digest = "first";
    QStringList asked, loaded;
    QList<int> contexts; // That the AI was loaded with, or -1.
    QList<QJsonObject> questions; // What came with each request to decide.
    // What is picked of a question with these criteria, and how surely.
    std::function<QPair<QString, double>(const QString &id, const QJsonObject &question, const QString &state)> picks = [](const QString &id, const QJsonObject &question, const QString &state) {
        const QJsonObject criteria = question["criteria"].toObject();
        // It knows what it is tried out with.
        if (state.contains("Start the calculator for me"))
            return QPair<QString, double>(id.startsWith("kind") ? "open_app" : id.startsWith("order") ? "order" : criteria.contains("Calculator") ? "Calculator" : "none", 0.97);
        return QPair<QString, double>(criteria.contains("none") ? "none" : "something_else", 0.9);
    };

    // A download: what it says, one line at a time.
    void progress(const QJsonObject &line) {
        if (pulling)
            pulling->write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
    }
    void pulled() {
        has = true;
        progress({{"status", "success"}});
        if (pulling)
            pulling->disconnectFromHost();
    }
    QPointer<QTcpSocket> pulling;

private:
    void load(const QString &model) {
        if (loaded.contains(model))
            return;
        double all = taken;
        for (const QString &one : std::as_const(loaded))
            all += sizeOf(one);
        if (!loaded.isEmpty() && sizeOf(model) > 0.8 * (room - all))
            loaded.clear();
        loaded << model;
    }
    double sizeOf(const QString &model) const { return model == LocalDecider::model ? LocalDecider::inMemory : models.value(model); }

    void take(QTcpSocket *socket, const QString &path, const QJsonObject &body) {
        const QString model = body["model"].toString();
        if (path == "/api/tags") {
            QJsonArray all;
            for (auto one = models.begin(); one != models.end(); ++one)
                all << QJsonObject{{"name", one.key()}, {"digest", one.key()}};
            if (has)
                all << QJsonObject{{"name", LocalDecider::model}, {"digest", digest}};
            send(socket, 200, {{"models", all}});
        } else if (path == "/api/ps") {
            QJsonArray all;
            for (const QString &one : std::as_const(loaded))
                all << QJsonObject{{"name", one}, {"model", one}, {"size", sizeOf(one)}, {"size_vram", qMin(room - taken, sizeOf(one))}};
            send(socket, 200, {{"models", all}});
        } else if (path == "/api/generate") {
            if (body["keep_alive"].toInt(1) == 0)
                loaded.removeAll(model);
            send(socket, 200, {{"done", true}});
        } else if (path == "/v1/chat/completions" && !isOpen) {
            send(socket, 401, {});
        } else if (path == "/v1/chat/completions") {
            taken = sizeOf(model);
            send(socket, 200, {{"choices", QJsonArray()}});
        } else if (path == "/api/chat") {
            contexts << body["options"].toObject().value("num_ctx").toInt(-1);
            load(model);
            send(socket, 200, {{"done", true}});
        } else if (path == "/api/pull") {
            pulling = socket;
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\nConnection: close\r\n\r\n");
        } else if (path == "/v1/systemone" && !tooOld) {
            load(model);
            const QJsonObject all = body["questions"].toObject();
            questions << body;
            QJsonObject answers;
            for (auto one = all.begin(); one != all.end(); ++one) {
                const QJsonObject question = one.value().toObject();
                if (question["type"] == "noul") {
                    answers[one.key()] = QJsonObject{{"type", "noul"}, {"noul", whole}};
                    continue;
                }
                const auto [what, chance] = picks(one.key(), question, body["state"].toString());
                answers[one.key()] = QJsonObject{{"type", "choice"}, {"choice", what}, {"confidence", 0.5}, {"probabilities", QJsonObject{{what, chance}, {"none", what == "none" ? chance : 1 - chance}}}};
            }
            QTimer::singleShot(after * all.size(), socket, [socket, answers] { send(socket, 200, {{"answers", answers}}); });
        } else {
            socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 18\r\n\r\n404 page not found");
        }
    }
    static void send(QTcpSocket *socket, int status, const QJsonObject &body) {
        const QByteArray all = QJsonDocument(body).toJson(QJsonDocument::Compact);
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " Whatever\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(all.size()) + "\r\n\r\n" + all);
    }
};
