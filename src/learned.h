#pragma once

#include <QHash>
#include <QObject>
#include <QVariantList>

// What the user's own names mean: "the notes" is Obsidian. An AI worked it out
// once, and the next time it takes milliseconds and nothing leaves the PC.
//
// Only what a name opens is kept: an app, a web address or a folder. Never
// clicks, typed text or commands, which would do something else on a screen
// that looks different; and the Gate judges it again every time.
// ~/.local/state/omargo/learned.json
class Learned : public QObject {
    Q_OBJECT
    // {name, opens}, by name; what isn't sure enough yet isn't among them.
    Q_PROPERTY(QVariantList names READ names NOTIFY changed)
    // Whether anything is kept at all, sure enough or not.
    Q_PROPERTY(bool any READ any NOTIFY changed)

public:
    explicit Learned(const QString &file = {}, QObject *parent = nullptr);

    // Off, it neither learns nor uses what it knows, and forgets nothing.
    void setEnabled(bool enabled) { m_enabled = enabled; }

    // What this name opens, or nothing.
    QString find(const QString &name) const;
    // opens: the id of an app, a web address or a folder. True when it will be
    // used from now on.
    bool learn(const QString &name, const QString &opens);
    // Whether a name says the same thing every time. "The latest invoice" and
    // "this page" don't.
    static bool lasts(const QString &name);

    QVariantList names() const;
    bool any() const { return !m_meanings.isEmpty(); }
    Q_INVOKABLE void forget(const QString &name);
    Q_INVOKABLE void clear();

signals:
    void changed();

private:
    struct Meaning {
        QString name; // As the user says it.
        QString opens;
        int times = 0;
        bool sure() const;
    };
    void save();

    QString m_file;
    QHash<QString, Meaning> m_meanings;
    bool m_enabled = true;
};
