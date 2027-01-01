#pragma once

#include <QHash>
#include <QList>
#include <QtGlobal>

// Says when a screen has come to rest after a step. It looks at the screen in squares, again
// and again, and is told which of them look different since the time before.
//
// A video, an animation or a program that keeps writing never comes to rest, and every step
// would wait for that as long as it may. So what moved all along is remembered for the next
// time, until it is seen to lie still: then only the rest of the screen counts.
class Stillness {
public:
    // Squares that move by themselves, and for how many milliseconds each was seen lying still.
    using Restless = QHash<int, int>;

    // moved: something has changed already since the step. What had at the first look, and
    // moves by itself anyway, says nothing about that.
    Stillness(Restless *restless, bool moved, const QList<int> &already = {});

    // Takes the squares that changed, and how long it is since the step. True once it is still,
    // or when it has lasted long enough.
    bool isStill(const QList<int> &changed, int milliseconds);

private:
    void learn();

    Restless *m_restless;
    bool m_moved;
    int m_before = 0;
    // When each square was seen moving.
    QHash<int, QList<int>> m_times;
    QList<int> m_looks;
};
