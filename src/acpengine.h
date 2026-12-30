#pragma once

#include <QHash>
#include <QSet>

#include "programengine.h"

// A program that lets other apps use its AI over the Agent Client Protocol.
class AcpEngine : public ProgramEngine {
    Q_OBJECT

public:
    using Reply = std::function<void(const QJsonObject &result, const QJsonObject &error)>;

protected:
    using ProgramEngine::ProgramEngine;

    void open() override;
    void receive(const QJsonObject &message) override;
    void begin(const Message &message) override;
    void cut() override;
    void change(const QString &model) override;
    // That it doesn't know this one is an answer too.
    void poke() override { request("omargo/ping", {}); }

    void request(const QString &method, const QJsonObject &params, Reply reply = {});
    const QString &session() const { return m_session; }
    static QJsonArray blocks(const Message &message);
    static QJsonObject hello();

    // Writes what it needs in its folder, and starts it.
    virtual void launch() = 0;
    // What a conversation is opened with, next to the folder.
    virtual QJsonObject wishes() const = 0;
    // A conversation is there. Sees to it that it can do no more than it should, and
    // says opened().
    virtual void secure(const QJsonObject &session) = 0;
    // It has answered, and is about to open the conversation.
    virtual void greeted() {}
    // How it calls the setting for how long its AI thinks.
    virtual QString effort() const = 0;
    // Of what its AI is about to do: whether that is one of Omargo's tools.
    virtual bool isOurs(const QJsonObject &toolCall) const = 0;
    // It said that its AI uses a tool, or how that went.
    virtual void used(const QJsonObject &update) = 0;
    virtual void explain(const QJsonObject &error) = 0;

private:
    void sessionStarted(const QJsonObject &session, const QJsonObject &error);
    void turnEnded(const QJsonObject &result, const QJsonObject &error);
    void decide(const QJsonObject &message);
    void set(const QString &what, const QString &value, Reply reply = {});

    QString m_session;
    QHash<int, Reply> m_replies;
    int m_lastRequest = 0;
};

// Gemini, through the Antigravity program on this PC ("agy"), for whoever is signed
// in to that with a Google AI plan.
//
// Two locks keep it to Omargo's tools. An agent of Omargo's own has no others, and
// Antigravity asks Omargo before it uses any. It leaves out an agent that it can't
// read without a word about it, and then works as itself. But that one has no way to
// Omargo's tools, so whether it asks for those tells which of the two it is.
class AntigravityEngine : public AcpEngine {
    Q_OBJECT

public:
    explicit AntigravityEngine(const Options &options, QObject *parent = nullptr) : AcpEngine(options, parent) {}
    static void look(const QString &program, Look far, QObject *context, Told told);

protected:
    QString name() const override { return "Antigravity"; }
    QString signsInWith() const override { return "agy"; }
    QString toolName(const QString &tool) const override { return prefix + tool; }
    QString effort() const override { return "thought_level"; }
    void launch() override;
    QJsonObject wishes() const override { return {{"mcpServers", QJsonArray()}}; }
    void secure(const QJsonObject &session) override;
    bool isOurs(const QJsonObject &toolCall) const override { return toolCall["name"].toString().startsWith(prefix); }
    void used(const QJsonObject &update) override;
    void explain(const QJsonObject &error) override;

private:
    static const QString prefix;
    static QProcessEnvironment environment();
    void asked(const QJsonObject &question, const ToolPort::Decide &decide);
    void proven();

    ToolPort::Decide m_held; // The question it waits with while it gets ready.
    bool m_guarded = false, m_proving = false;
};

// Grok, through the Grok Build program on this PC, for whoever is signed in to that
// with their own plan.
class GrokEngine : public AcpEngine {
    Q_OBJECT

public:
    explicit GrokEngine(const Options &options, QObject *parent = nullptr) : AcpEngine(options, parent) {}
    static void look(const QString &program, Look far, QObject *context, Told told);

protected:
    QString name() const override { return "Grok"; }
    QString signsInWith() const override { return "grok login"; }
    QString toolName(const QString &tool) const override { return prefix + tool; }
    QString effort() const override { return "reasoning_effort"; }
    void launch() override;
    void greeted() override;
    QJsonObject wishes() const override;
    void secure(const QJsonObject &session) override;
    bool isOurs(const QJsonObject &toolCall) const override;
    void used(const QJsonObject &update) override;
    void passOn(const QString &callId, const Message &result, bool ok) override;
    void explain(const QJsonObject &error) override;

private:
    static const QString prefix;
    static QProcessEnvironment environment();
    static QString kept(const ProgramRun *run);
    QString manual() const;

    QSet<QString> m_strange; // Calls of tools that it shouldn't have.
};
