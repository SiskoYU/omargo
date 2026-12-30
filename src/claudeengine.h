#pragma once

#include <QSet>

#include "programengine.h"

// Claude, through the Claude Code program on this PC, for whoever is signed in to
// that with a Claude plan.
class ClaudeEngine : public ProgramEngine {
    Q_OBJECT

public:
    explicit ClaudeEngine(const Options &options, QObject *parent = nullptr) : ProgramEngine(options, parent) {}

    // Starts it for just this question, and never calls back once the context is gone. It
    // knows all of this by itself, so that is also how far this goes.
    // Signed in means with a plan: a key is billed by use, which is not what this
    // engine promises.
    static void look(const QString &program, QObject *context, Told told);

protected:
    QString name() const override { return "Claude Code"; }
    QString signsInWith() const override { return "claude auth login"; }
    QString toolName(const QString &tool) const override { return prefix + tool; }
    void open() override;
    void receive(const QJsonObject &message) override;
    void begin(const Message &message) override;
    void cut() override;
    void change(const QString &model) override;
    void poke() override { control("poke", {{"subtype", "mcp_status"}}); }
    bool sure() const override { return m_sure; }

private:
    static const QString prefix;
    static QProcessEnvironment environment();
    static QList<Model> models(const QJsonObject &hello);
    QString kept() const;
    void control(const QString &id, const QJsonObject &request);
    void started(const QJsonObject &init);
    void event(const QJsonObject &event);
    void answered(const QJsonArray &results);
    void ended(const QJsonObject &result);
    void explain(const QString &kind, const QString &words);

    int m_lastControl = 0;
    bool m_sure = false; // It said what it has, for this request.
    QString m_error; // What the last answer said was wrong, in Claude Code's own word for it.
    qint64 m_resetsAt = 0;
    QSet<QString> m_strange; // Calls of tools that it doesn't have.
};
