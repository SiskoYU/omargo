#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>

// Notices an AI that goes round in circles while the screen does change all the time: it opens
// a page, goes back, and opens it again. Each step by itself seems to get somewhere.
//
// To do the same thing many times over is no circle, as long as something else comes of it each
// time. So what counts is whether it was at exactly this point before, and did exactly this.
class Circles {
public:
    // What it did, as what it comes down to, and the screen on which it did that. Without the
    // latter it isn't known whether it was there before. Says how often it has done this there.
    int add(const QByteArray &screen, const QByteArray &step);
    // How many steps it has now gone through three times in a row, or 0. Something else may come
    // of those, so that is for the AI to say, and it is asked only once in so many rounds.
    int round();
    void clear();

private:
    QHash<QByteArray, int> m_times;
    QList<QByteArray> m_steps;
};
