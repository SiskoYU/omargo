#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <functional>

#include "engine.h"
#include "types.h"

class PressTest;

// Gives a model the same made-up tasks under one way to work or more, and counts:
// six buttons to press in a picture, and six requests about a control in a window.
// Every task is a conversation of its own, nothing in it is the user's, and
// nothing of what the model says is kept or done.
class ModelTrial : public QObject {
    Q_OBJECT

public:
    struct Score {
        QString name;
        int pointed = 0, points = 0; // Right, and out of how many so far.
        int chosen = 0, choices = 0;
        int missed = 0, timedOut = 0;
        // It was too slow for the pictures, so it didn't get all of them.
        bool slow = false;
        QList<qint64> times; // Of every task, waits that came to nothing as well.
        int onCard = -1; // How much of the model is on the graphics card, in percent.

        int right() const { return pointed + chosen; }
        int tasks() const { return points + choices; }
        // The median, with this many more that took no time at all.
        double seconds(int more = 0) const;
        QVariantMap map() const;
    };
    // Has the model in memory without anything it remembers from before, and says how
    // much of it is on the graphics card, or why it isn't there.
    using Load = std::function<void(std::function<void(int onCard, const QString &problem)> done)>;

    static constexpr int points = 6, choices = 6, each = points + choices;

    struct Setup {
        QString name;
        // For each task another, as it is by then.
        std::function<Engine *(const Score &soFar)> make;
        // Before its first task, where that can be asked.
        Load load = {};
        // The numbers of its pictures begin here.
        quint32 first = 4100;
        int requests = choices;
        // Asked after every task whether there is any use in going on with this one.
        std::function<bool(const Score &soFar)> worth = {};
    };

    explicit ModelTrial(const QList<Setup> &setups, QObject *parent = nullptr);

    void start(int limit = 60000);
    // Nothing comes after this.
    void cancel();
    // Leaves the model to somebody else for a while. The task that was going on
    // doesn't count, and comes again.
    void hold();
    void goOn();
    const QList<Score> &scores() const { return m_scores; }

    struct Choice {
        QString request;
        QString tool;
        int element = 0;
        QString text;
        // Plain enough for the short way: see Compact.
        bool plain = true;
    };
    // The window the requests are about, and the requests: first the plain ones,
    // and then those that take a look at the window and all of the tools.
    static Observation window(Units units);
    static QList<Choice> requests();
    // Whether this call does what was asked, and nothing else. Points: it may press at a
    // place. A mark is judged by where it is.
    static bool isRight(const Choice &wanted, const Observation &seen, const QString &tool, const QJsonObject &call, bool points);

signals:
    void progress();
    // All there will be of the setup at this place in the list is in.
    void through(int setup);
    // Once. A message says why it stopped halfway.
    void finished(const QString &message);

private:
    enum End { Right, Wrong, TooLate };
    void next();
    void load();
    void point(int number);
    void choose(int number);
    // With what the server said when it broke down over it.
    void count(End how, qint64 took, const QString &down = {});
    void end(const QString &message);

    QList<Setup> m_setups;
    QList<Score> m_scores;
    int m_limit = 60000;
    int m_setup = 0;
    // The model is there for the setup it is at.
    bool m_loaded = false;
    // Which load is the last one; what comes of the ones before it is too late.
    int m_loads = 0;
    int m_lateInARow = 0, m_downInARow = 0;
    bool m_over = false, m_held = false;
    // The one task that is going on.
    QObject *m_task = nullptr;
};
