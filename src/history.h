#pragma once

#include <QObject>
#include <QVariantList>

// What Omargo did, for the user to read back: ~/.local/state/omargo/history.jsonl,
// one line for each request, step, question and answer. What was typed is kept
// only as its length, and pictures never.
class History : public QObject {
    Q_OBJECT

public:
    explicit History(const QString &file = {}, QObject *parent = nullptr);

    void setEnabled(bool enabled) { m_enabled = enabled; }
    // kind: request, step, confirmed, declined, unanswered, refused, answer, stopped, problem.
    void add(const QString &kind, const QString &text, const QString &app = {}, const QString &outcome = {});
    // The most recent first: {time, kind, text, app, outcome}.
    Q_INVOKABLE QVariantList recent(int count = 200) const;
    Q_INVOKABLE void clear();
    Q_INVOKABLE QString path() const { return m_file; }

signals:
    void changed();

private:
    QString m_file;
    bool m_enabled = true;
};
