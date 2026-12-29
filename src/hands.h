#pragma once

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QThread>

#include <atomic>
#include <functional>
#include <memory>

#include "input.h"
#include "types.h"

class Hyprland;

// Does one step at a time with the real pointer and keyboard, on a thread of
// its own, so the panel keeps moving and a stop gets through at once. Whether a
// step may happen at all is the Gate's business, before it gets here.
class Hands : public QObject {
    Q_OBJECT

public:
    struct Step {
        Action action;
        // Where to press, already in the global layout. Unset for keys and typing.
        QPointF position;
        bool hasPosition = false;
        QPointF end;
        QRect layout;
        QString speed; // calm, balanced or fast
        // The window that is meant to have the keyboard; typing stops when
        // another one gets it.
        QString window;
    };
    // Unsure: Hyprland gave no answer, or the connection broke halfway. Nobody knows how
    // much of it was done, so it isn't to be done again just like that.
    enum Outcome { Done, Stopped, Taken, Failed, Unsure };

    // make is called on the new thread, since a Wayland connection stays on one.
    Hands(std::function<std::unique_ptr<Input>()> make, const QString &hyprlandDirectory = {}, QObject *parent = nullptr);
    ~Hands() override;

    // Makes the pointer and the keyboards, ahead of the first step. Which ones
    // they are to Hyprland comes in devices().
    void getReady();
    // Ends in finished(). One at a time: a second step while one runs is refused.
    bool perform(const Step &step);
    // Stops within a few milliseconds, letting go of whatever is held.
    void halt();
    // Has Hyprland look at once whether the pointer is to be seen, also halfway a step.
    void stir();
    bool busy() const { return m_busy; }
    // Where it last put the pointer, and whether it has yet: a pointer that is
    // somewhere else now was moved by the user.
    bool pointerKnown() const { return m_pointerKnown; }
    QPoint lastPosition() const { return m_last; }
    void forgetPointer() { m_pointerKnown = false; }

signals:
    void devices(const QStringList &keyboards, const QStringList &pointers);
    void moved(const QPointF &position);
    void pressed(const QPointF &position);
    // Taken: the user moved the mouse meanwhile.
    void finished(Hands::Outcome outcome, const QString &error);

private:
    struct Worker;
    QThread m_thread;
    Worker *m_worker = nullptr;
    std::atomic<bool> m_stop{false}, m_stir{false};
    bool m_busy = false;
    bool m_pointerKnown = false;
    QPoint m_last;
};
