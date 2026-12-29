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

// Gives a model the same made-up tasks under one or two ways to work, and counts:
// six buttons to press in a picture, and three requests about a control in a
// list. Every task is a conversation of its own, nothing in it is the user's, and
// nothing of what the model says is kept or done.
class ModelTrial : public QObject {
    Q_OBJECT

public:
    struct Setup {
        QString name;
        std::function<Engine *()> make;
    };
    struct Score {
        QString name;
        int pointed = 0, points = 0; // Right, and out of how many so far.
        int chosen = 0, choices = 0;
        int missed = 0, timedOut = 0;
        QList<qint64> times; // Of every task, waits that came to nothing as well.
        int onCard = -1; // How much of the model is on the graphics card, in percent.
        QVariantMap map() const;
    };
    // Asks how much of the model is on the graphics card, when that can be asked.
    using Placement = std::function<void(std::function<void(int percent)> done)>;

    ModelTrial(const QList<Setup> &setups, const Placement &placement, QObject *parent = nullptr);

    static constexpr int points = 6, choices = 3;

    void start(int limit = 60000);
    // Nothing comes after this.
    void cancel();
    const QList<Score> &scores() const { return m_scores; }

    struct Choice {
        QString request;
        QString tool;
        int element = 0;
        QString text;
    };
    // The window the requests are about, and the requests.
    static Observation window(Units units);
    static QList<Choice> requests();

signals:
    void progress();
    // Everything of the setup at this place in the list is in.
    void through(int setup);
    // Once. A message says why it stopped halfway.
    void finished(const QString &message);

private:
    void next();
    void point(int number);
    void choose(int number);
    void end(const QString &message);

    QList<Setup> m_setups;
    QList<Score> m_scores;
    Placement m_placement;
    int m_limit = 60000;
    int m_step = 0;
    bool m_over = false;
    // The one task that is going on.
    QObject *m_task = nullptr;
};
