#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <functional>

class QProcess;

// One running "codex app-server" and the JSON lines to and from it.
class CodexServer : public QObject {
public:
    using Reply = std::function<void(const QJsonObject &result, const QJsonObject &error)>;

    CodexServer(const QString &program, QObject *parent) : QObject(parent), m_program(program) {}
    ~CodexServer() override { letGo(); }

    // It answers from here on; it sent a request or a notification; it ended,
    // or there was no such program. Set these before start().
    std::function<void()> onReady;
    std::function<void(const QJsonObject &message)> onMessage;
    std::function<void(bool missing)> onGone;

    void start();
    // Ends it without waiting, and calls nothing any more.
    void close() {
        letGo();
        deleteLater();
    }
    bool ready() const { return m_ready; }
    void send(const QJsonObject &message);
    void request(const QString &method, const QJsonObject &params, Reply reply = {}) {
        m_replies.insert(++m_lastRequest, std::move(reply));
        send({{"id", m_lastRequest}, {"method", method}, {"params", params}});
    }

    // Of what account/read answers: with a plan, and not with a key.
    static bool signedInWithPlan(const QJsonObject &result) {
        return !result["requiresOpenaiAuth"].toBool() || result["account"]["type"].toString() == "chatgpt";
    }
    // The settings of a thread that keep Codex from doing anything by itself.
    static QJsonObject everythingOff();

private:
    void read();
    void checkAddress();
    void letGo();
    void gone(bool missing) {
        if (m_process)
            onGone(missing);
    }

    QString m_program;
    QStringList m_redirected; // The settings that had another address.
    QProcess *m_process = nullptr;
    QHash<int, Reply> m_replies;
    int m_lastRequest = 0;
    bool m_ready = false;
};
