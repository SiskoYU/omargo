#pragma once

#include <QList>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QTransform>

#include <memory>
#include <tuple>

// Where something is on its way, at one moment.
struct Whereabouts {
    Q_GADGET
    Q_PROPERTY(qreal x MEMBER x)
    Q_PROPERTY(qreal y MEMBER y)
    Q_PROPERTY(qreal turned MEMBER turned)
    Q_PROPERTY(qreal flip MEMBER flip)
    Q_PROPERTY(qreal size MEMBER size)
    Q_PROPERTY(bool here MEMBER here)
    Q_PROPERTY(bool over MEMBER over)

public:
    qreal x = 0, y = 0;
    qreal turned = 0; // In degrees, as the hands of a clock.
    qreal flip = 1; // Its width: -1 is as in a mirror, and between those it turns round.
    qreal size = 1;
    bool here = false; // Some of it is in the area that was asked about.
    bool over = false; // It stays as it is from now on.
};

// The way that something which is drawn goes over the screens: to another place, round, or
// from one monitor to the next and off it. Each monitor asks here where it is now, so it is
// in the same place for all of them. It is only put somewhere else for that and never drawn
// anew, which the graphics card does by itself.
class Way {
    Q_GADGET
    Q_PROPERTY(int id READ id)
    Q_PROPERTY(QPointF middle READ middle)
    Q_PROPERTY(bool sideways READ sideways)

public:
    // What the AI asked for, with its places on the desktop.
    struct Asked {
        QList<QPointF> points; // Where its middle goes, flowing from one to the next.
        QString front; // right, left, up or down, as it is drawn: it turns with where it goes. Empty: it doesn't.
        QList<double> sizes; // How large it is along the way; 1 is as it was drawn.
        int takes = 0; // Milliseconds, one way. 0: as long as suits how far that is.
        int waits = 0; // Before it sets off.
        int times = 1; // 0: until it is taken away.
        bool back = false; // And back again, each time.
        bool operator==(const Asked &other) const {
            return std::tie(points, front, sizes, takes, waits, times, back) == std::tie(other.points, other.front, other.sizes, other.takes, other.waits, other.times, other.back);
        }
    };
    using Place = Whereabouts;

    Way() = default;
    // The middle is that of what takes this way, where it was drawn, and all of it is within
    // the reach of that. What ends outside of every screen goes on until nothing of it is left
    // on them, and what begins there comes from there.
    Way(const Asked &asked, const QPointF &middle, double reach, const QList<QRect> &screens);

    bool isValid() const { return m_laid != nullptr; }
    bool operator==(const Way &other) const;
    // Still one thing: on the same way, and stopped at the same moment if it was.
    bool isTogether(const Way &other) const { return m_laid == other.m_laid && m_stopped == other.m_stopped; }

    // As long as the same things are on the same way, it has the same number.
    int id() const { return m_id; }
    qint64 began() const { return m_began; }
    void begin(int id, qint64 now);
    void setId(int id) { m_id = id; }
    // Where it is then, it stays.
    void stop(qint64 now);
    bool isStopped() const { return m_stopped > 0; }
    qint64 stopped() const { return m_stopped; }

    QPointF middle() const;
    double reach() const;
    // The same way, now that what takes it is larger. It goes on from where it is.
    Way reaching(double reach, const QList<QRect> &screens, qint64 now) const;
    // From where something was drawn that takes it to where that is on the desktop by then. And
    // the other way round, for what is drawn at it later.
    QTransform puts(qint64 now) const;
    QPointF shown(const QPointF &drawn, qint64 now) const { return puts(now).map(drawn); }
    QPointF drawn(const QPointF &shown, qint64 now) const { return puts(now).inverted().map(shown); }
    double sizeAt(qint64 now) const { return at(now, {}).size; }
    // Its front is on the left or on the right, and that points where it goes.
    bool sideways() const;
    Q_INVOKABLE Whereabouts at(qint64 now, const QRectF &area) const;
    // Whether it ever comes there.
    Q_INVOKABLE bool reaches(const QRectF &area) const;
    // It is off every screen at the end.
    bool leaves() const;
    bool isEndless() const;
    // When it is at the end. Nothing for one that is endless.
    qint64 ends() const;
    // One way, in milliseconds.
    int takes() const;

private:
    struct Laid;
    // Along the same line as one that was laid before, when there is one.
    Way(const Asked &asked, const QPointF &middle, double reach, const QList<QRect> &screens, const Laid *before);
    // How often it has been all the way, and how far it is now.
    struct Stage {
        qint64 rounds = 0;
        bool returning = false;
        double part = 0;
    };
    Stage stageAt(qint64 now) const;
    std::shared_ptr<const Laid> m_laid;
    int m_id = 0;
    qint64 m_began = 0, m_stopped = 0;
};
