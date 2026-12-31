#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVariantList>

#include "providers.h"
#include "speedtrial.h"

// Compares the AIs the user has: the ones they tick get the same made-up requests one after
// the other, see SpeedTrial, and what came of it stays until the next time or until they
// throw it away. One at a time, as two at once would take each other's seconds. In the file
// are the names of the models and what was measured, and nothing else.
class SpeedReport : public QObject {
    Q_OBJECT
    // Each AI that is ready: id, name, kind and models, and of each of those key, name,
    // about and picked. To begin with that is the model it is set to, except on this PC,
    // where it takes minutes, and with Antigravity, unless that is the one in use.
    Q_PROPERTY(QVariantList candidates READ candidates NOTIFY changed)
    Q_PROPERTY(int picked READ picked NOTIFY changed)
    // About how long those take.
    Q_PROPERTY(int minutes READ minutes NOTIFY changed)
    Q_PROPERTY(bool running READ isRunning NOTIFY changed)
    // While it runs: name and through, request out of requests, model out of models.
    Q_PROPERTY(QVariantMap now READ now NOTIFY changed)
    // The quickest first, and those that came to nothing last. Each has key, id, model,
    // name, through (the name of the AI), day, problem, and what SpeedTrial's score has.
    Q_PROPERTY(QVariantList results READ results NOTIFY changed)
    // Which one stands out, in a sentence, or nothing.
    Q_PROPERTY(QString advice READ advice NOTIFY changed)

public:
    explicit SpeedReport(Providers *providers, const QString &file = {}, QObject *parent = nullptr);

    QVariantList candidates() const;
    int picked() const { return int(queue().size()); }
    int minutes() const;
    bool isRunning() const { return m_running; }
    QVariantMap now() const;
    QVariantList results() const;
    QString advice() const;

    // Which models each plan has is only looked up for the one in use, until this.
    Q_INVOKABLE void look();
    Q_INVOKABLE void pick(const QString &key, bool on);
    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void clear();
    // As a table that can be pasted anywhere.
    Q_INVOKABLE QString text() const;
    Q_INVOKABLE void copy() const;

signals:
    void changed();
    // One is through, with what is worth writing down of it.
    void measured(const QString &line);

private:
    struct Job {
        QString id, model, through;
        QString key() const { return id + '\n' + model; }
    };
    QList<Job> queue() const;
    void next();
    void begin(const Providers::Bench &bench);
    void keep(const QString &problem);
    void load();
    void save() const;
    static bool isBetter(const QVariantMap &one, const QVariantMap &other);
    static double share(const QVariantMap &result);

    Providers *m_providers;
    QString m_file;
    QHash<QString, bool> m_picks; // Only what the user said themselves.
    QList<Job> m_left;
    Job m_job;
    int m_models = 0, m_serial = 0;
    bool m_running = false;
    Providers::Bench m_bench;
    QPointer<SpeedTrial> m_trial;
    QHash<QString, QVariantMap> m_results;
};
