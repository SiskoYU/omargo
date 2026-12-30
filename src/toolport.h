#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QStringList>

#include <functional>

#include "engine.h"

class QLocalSocket;

// Omargo's tools for an AI that lives in a program of its own, such as Claude
// Code. Such a program takes tools from others over MCP: it starts a command and
// talks to that over its input and output. That command is Omargo's own program
// again, as nothing but a bridge to this port, so that every call ends up in the
// Omargo that is running, and goes past its gate like any other.
//
// The same bridge carries a program's question whether it may use a tool, for
// those that ask one.
class ToolPort : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // On a socket in a folder that only this user can open.
    bool open(const QString &socket, const QJsonArray &tools);

    // What the program has to start for the tools, or to ask whether it may.
    QStringList forTools() const { return {"bridge", m_server.fullServerName(), "tools"}; }
    QStringList forHooks() const { return {"bridge", m_server.fullServerName(), "hook"}; }
    // The bridge itself, for main(). Returns the exit code. A question that can't
    // be passed on is answered with no.
    static int bridge(const QStringList &arguments);

    // More to find a tool by, for a program with an AI that searches for them.
    void addWords(const QString &tool, const QString &words);
    // The program has asked which tools there are, so it knows them from now on.
    bool known() const { return m_known; }
    bool has(const QString &tool) const;
    void answer(const QString &callId, const Engine::Message &result, bool ok);
    // Whoever still waits for an answer hears that the user stopped it.
    void drop();
    // Nobody hears anything from here on, though this may live a little longer.
    void close() {
        m_closed = true;
        m_server.close();
    }

    using Decide = std::function<void(const QJsonObject &decision)>;
    std::function<void(const QJsonObject &question, const Decide &decide)> onHook;

signals:
    void toolsKnown();
    void called(const QString &callId, const QString &name, const QJsonObject &arguments);

private:
    struct Call {
        QPointer<QLocalSocket> client;
        QJsonValue id;
    };
    void welcome(QLocalSocket *client);
    void read(QLocalSocket *client);
    void receive(QLocalSocket *client, const QJsonObject &message);
    void call(QLocalSocket *client, const QJsonObject &message);
    static void send(QLocalSocket *client, const QJsonObject &message);

    QJsonArray m_tools;
    bool m_known = false, m_closed = false;
    QHash<QString, Call> m_calls;
    int m_lastCall = 0;
    // Goes first: its connections end with it.
    QLocalServer m_server;
};
