#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

// The AI behind Omargo. Every kind (a subscription's own program, a local
// server, a hosted API) sits behind this one shape, so the rest of the app
// never knows which it talks to. An engine keeps the conversation; it never
// touches the desktop itself.
//
// One turn: send() starts it, toolCall() asks the app to do something and
// answerTool() replies, as often as the model likes, and turnFinished() or
// failed() ends it. Engines are asynchronous and never block the GUI thread.
class Engine : public QObject {
    Q_OBJECT

public:
    struct Picture {
        QByteArray data;
        QString mimeType; // image/jpeg or image/png
    };
    struct Message {
        QString text;
        QList<Picture> pictures;
        // What the user said, as WAV files. Only for an AI that hears().
        QList<QByteArray> sounds = {};
    };
    enum class Problem {
        NotSetUp, // The program or key is missing: the user has to do something in Settings.
        SignIn, // There, but not signed in, or the key is refused.
        Limit, // The plan's or key's allowance is used up, or too many requests.
        Unreachable, // Nothing answers: no network, or the local server is off.
        Unsupported, // The model takes no pictures or no tools.
        Refused, // The model or its provider declined the request.
        Failed, // Anything else.
    };
    Q_ENUM(Problem)

    using QObject::QObject;

    // What the model is told, and the tools it may call: an array of
    // {"name", "description", "parameters": JSON schema}. Set before the first
    // send(); a change starts a new conversation.
    virtual void setUp(const QString &instructions, const QJsonArray &tools) = 0;

    // Gets everything slow out of the way (a process, a connection, a model
    // load) before there is a request. Calling it again costs nothing.
    virtual void warmUp() = 0;

    virtual void send(const Message &message) = 0;
    virtual void answerTool(const QString &callId, const Message &result, bool ok) = 0;
    // More from the user while a turn runs. An engine that can't pass it on at
    // once adds it to the next tool answer, or the next request.
    virtual void steer(const Message &message) = 0;
    // Ends the turn; nothing more is emitted for it, not even failed().
    virtual void interrupt() = 0;
    // Forgets the conversation, and keeps what warmUp() did.
    virtual void reset() = 0;
    virtual bool busy() const = 0;
    // Whether it understands speech by itself, which beats what a small program
    // on this PC makes of it.
    virtual bool hears() const { return false; }

signals:
    void toolCall(const QString &callId, const QString &name, const QJsonObject &arguments);
    // The answer as it is written, in pieces.
    void textDelta(const QString &text);
    void turnFinished(const QString &text);
    void failed(Engine::Problem problem, const QString &message);
};
