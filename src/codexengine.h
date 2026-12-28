#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonValue>
#include <QStringList>
#include <functional>
#include <optional>

#include "engine.h"

class CodexServer;

// The user's own Codex program, for whoever is signed in to it with a ChatGPT
// plan. Omargo talks to "codex app-server" and never sees the sign-in itself.
//
// Codex can do a lot by itself: run commands, drive a browser, use whatever
// the user connected to it. None of that passes Omargo's gate, so every
// conversation asks Codex for Omargo's tools and nothing else, and a Codex that
// doesn't confirm it is not used.
class CodexEngine : public Engine {
    Q_OBJECT

public:
    struct Options {
        QString program = "codex";
        QString model; // Empty for the one chosen in Codex itself.
        // OpenAI's fast mode: sooner done, and it uses up the plan 2 to 2.5
        // times as quickly. A model without it just answers at its usual speed.
        bool fast = false;
        bool hears = false; // The model takes sound as well.
    };
    struct Model {
        QString id;
        QString name;
        bool pictures = false;
        bool isDefault = false;
        QString note; // What OpenAI says about it, in English.
        bool fast = false; // Has a fast mode with this plan.
        bool hears = false; // Takes sound.
    };

    explicit CodexEngine(const Options &options, QObject *parent = nullptr);
    ~CodexEngine() override;

    // Both start Codex for just this question, and never call back once the
    // context is gone. Signed in means with a ChatGPT plan: a key is billed by
    // use, which is not what this engine promises. The plan is named the way
    // ChatGPT does ("Plus"), or empty.
    static void account(const QString &program, QObject *context,
                        std::function<void(bool installed, bool signedIn, const QString &plan)> done);
    static void models(const QString &program, QObject *context, std::function<void(const QList<Model> &)> done);

    void setUp(const QString &instructions, const QJsonArray &tools) override;
    void warmUp() override;
    void send(const Message &message) override;
    void answerTool(const QString &callId, const Message &result, bool ok) override;
    void steer(const Message &message) override;
    void interrupt() override;
    void reset() override;
    bool busy() const override { return m_busy; }
    bool hears() const override { return m_options.hears; }

signals:
    // A conversation is open and the next request goes out at once.
    void ready();
    // What the last answer took, for measuring.
    void tokensUsed(int input, int cached, int output);

private:
    void startServer();
    void closeServer();
    void serverGone(bool missing);
    void startThread();
    void threadStarted(int serial, const QJsonObject &result, const QJsonObject &error);
    void startTurn();
    void turnStarted(int serial, const QString &thread, const QString &turn, const QJsonObject &error);
    void adoptTurn(const QString &id);
    void endTurn();
    void interruptTurn(const QString &thread, const QString &turn, int serial);
    void settle(int serial);
    void receive(const QJsonObject &message);
    void answerRequest(const QJsonObject &message);
    void itemStarted(const QString &type);
    void turnCompleted(const QJsonObject &turn);
    void retrying(const QJsonObject &error);
    void finish();
    void fail(Problem problem, const QString &message);
    void fail(const QJsonObject &error);
    void write(const QString &text);

    Options m_options;
    QString m_instructions;
    QJsonArray m_tools;
    bool m_isSetUp = false;

    CodexServer *m_server = nullptr;
    bool m_restarted = false; // Once, until a turn works again.

    QString m_thread; // Empty until Codex has opened it.
    int m_threadSerial = 0;
    bool m_threadUsed = false;

    bool m_busy = false;
    std::optional<Message> m_waiting; // Not handed to Codex yet.
    int m_serial = 0; // Of the turn last handed over.
    int m_settling = 0; // The turn that was cut off and that Codex is still ending.
    QString m_turn; // Empty until Codex has named it.
    QHash<QString, QJsonValue> m_calls; // Tool calls without an answer, and the request each came in.
    QList<Message> m_later; // What the user added and Codex didn't take yet.

    QString m_answer;
    bool m_wrote = false, m_newMessage = false;
    QElapsedTimer m_retryingSince;
    QJsonObject m_lastError;
    qint64 m_resetsAt = 0; // When the allowance that ran out starts again.
};
