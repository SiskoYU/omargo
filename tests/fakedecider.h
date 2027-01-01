#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <memory>

#include "decider.h"

// What Gemini Decision and Jev answer, for as far as anybody told it.
class FakeDecider : public QTcpServer {
public:
    FakeDecider() {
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
                    heads << buffer->left(end);
                    bodies << QJsonDocument::fromJson(buffer->mid(end + 4, size)).object();
                    buffer->clear();
                    // As strict as Google.
                    for (const QJsonValue &question : bodies.last().value("questions").toObject())
                        if (const qsizetype choices = question["criteria"].toObject().size(); choices < 2 || choices > 255) {
                            ++refused;
                            send(socket, 400, "{\"error\":{\"message\":\"must have between 2 and 255 options\"}}");
                            return;
                        }
                    if (drips)
                        drip(socket);
                    else if (after >= 0)
                        QTimer::singleShot(after, socket, [this, socket] { reply(socket); });
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        listen(QHostAddress::LocalHost);
    }
    Decider::Places places() const {
        const QString here = QString("http://127.0.0.1:%1").arg(serverPort());
        return {QUrl(here + "/gemini"), QUrl(here + "/jev"), 400};
    }
    // As it is with both of them. The rest it isn't sure of.
    void picks(const QMap<QString, QString> &what, double chance = 0.98) {
        answers = {};
        // One plain thing to do is for the assistant, unless it is told otherwise.
        const bool isPlain = what.value("kind", "something_else") != "something_else";
        for (const char *question : {"kind", "app", "window", "workspace", "order"}) {
            const bool isOrder = isPlain && QString(question) == "order" && !what.contains("order");
            const QString one = what.value(question, isOrder ? "order" : "none");
            answers[question] = QJsonObject{{"type", "choice"}, {"choice", one}, {"confidence", 0.5}, {"probabilities", QJsonObject{{one, isOrder ? 0.98 : what.contains(question) ? chance : 0.4}}}};
        }
    }

    // What it makes of something that is said during a task, see Decider::Meant.
    void means(const QString &what, double chance = 0.98) {
        answers = {{"meant", QJsonObject{{"type", "choice"}, {"choice", what}, {"confidence", 0.5}, {"probabilities", QJsonObject{{what, chance}}}}}};
    }

    // What it makes of a picture, each from 0 to 1.
    void sees(double done, double there = 1, double tells = 0) {
        answers = {};
        for (const auto &[question, chance] : {std::pair("done", done), std::pair("there", there), std::pair("tells", tells)})
            answers[question] = QJsonObject{{"type", "noul"}, {"noul", chance}};
    }

    // And of each part of what was asked: "right", "wrong", "missing" or "unseen".
    void judges(const QStringList &parts, double chance = 0.97) {
        for (qsizetype i = 0; i < parts.size(); ++i)
            answers["part" + QString::number(i + 1)] = QJsonObject{{"type", "choice"}, {"choice", parts[i]}, {"probabilities", QJsonObject{{parts[i], chance}}}};
    }

    QJsonObject answers;
    int status = 200, after = 10; // Milliseconds; below zero it never answers.
    // A slow line: it answers over all of that time, little by little.
    bool drips = false;
    QByteArray trouble = "{}";
    QByteArrayList heads;
    QList<QJsonObject> bodies;
    int refused = 0;

private:
    void reply(QTcpSocket *socket) const {
        send(socket, status, status == 200 ? QJsonDocument(QJsonObject{{"answers", answers}}).toJson(QJsonDocument::Compact) : trouble);
    }
    void drip(QTcpSocket *socket) const {
        const int pieces = after / 200;
        const QByteArray body = QJsonDocument(QJsonObject{{"answers", answers}}).toJson(QJsonDocument::Compact);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(pieces + body.size()) + "\r\n\r\n");
        for (int i = 1; i <= pieces; ++i)
            QTimer::singleShot(i * 200, socket, [socket, last = i == pieces, body] { socket->write(last ? ' ' + body : " "); });
    }
    static void send(QTcpSocket *socket, int status, const QByteArray &body) {
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " Whatever\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    }
};
