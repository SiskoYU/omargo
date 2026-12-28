#include "hands.h"

#include <QElapsedTimer>
#include <QEasingCurve>
#include <QLineF>

#include <cmath>

#include "hyprland.h"

namespace {

// A pixel or two of rounding isn't somebody moving the mouse, and while there
// is only typing to be done, bumping into the table isn't either.
constexpr int slack = 3, bump = 40;

int travelTime(qreal distance, const QString &speed) {
    if (distance < 2)
        return 0;
    if (speed == "fast")
        return qBound(30, int(40 + distance * 0.03), 110);
    if (speed == "calm")
        return qBound(250, int(300 + distance * 0.35), 1100);
    return qBound(80, int(110 + distance * 0.11), 380);
}

// Volume, playing and brightness are the desktop's to do, not the window's.
bool isDesktopKey(const QStringList &keys) {
    const QString key = keys.value(0);
    return keys.size() == 1 && (key.startsWith("XF86Audio") || key.startsWith("XF86MonBrightness") || key.startsWith("XF86KbdBrightness"));
}

} // namespace

// Lives on the thread; everything in it blocks, and looks at stop as it goes.
struct Hands::Worker : QObject {
    std::function<std::unique_ptr<Input>()> make;
    QString directory;
    const std::atomic<bool> &stop;
    Hands *hands;
    std::unique_ptr<Input> input;
    std::unique_ptr<Hyprland> hyprland;
    QStringList keyboards;
    std::atomic<bool> known{false};
    QPointF at;
    bool taken = false;
    // Why a step can't go on, when it isn't the user.
    QString lost;

    Worker(std::function<std::unique_ptr<Input>()> make, const QString &directory, const std::atomic<bool> &stop, Hands *hands)
        : make(std::move(make)), directory(directory), stop(stop), hands(hands) {}

    bool pause(int milliseconds) {
        QElapsedTimer clock;
        clock.start();
        while (!stop && clock.elapsed() < milliseconds)
            QThread::msleep(ulong(qMin<qint64>(4, milliseconds - clock.elapsed())));
        return !stop;
    }

    // Made, and barred from the user's shortcuts before the first key. Hyprland
    // names them its own way, so they are the ones that weren't there before.
    QString connect() {
        if (!input) {
            input = make();
            hyprland = std::make_unique<Hyprland>(directory);
        }
        if (input->connected())
            return {};
        const Hyprland::Devices before = hyprland->devices();
        if (!input->ready())
            return input->error();
        Hyprland::Devices own = hyprland->devices();
        for (const QString &name : before.keyboards)
            own.keyboards.removeOne(name);
        for (const QString &name : before.pointers)
            own.pointers.removeOne(name);
        // Three keyboards, two for text and one for shortcuts, and a pointer. With
        // anything else among them, or nothing known of before, one of them
        // may be the user's.
        if (before.keyboards.isEmpty() || own.keyboards.size() != 3 || own.pointers.size() != 1 || !hyprland->evaluate(Hyprland::ownShortcuts(false, own.keyboards))) {
            input.reset();
            return Hands::tr("Hyprland doesn't tell which keyboard is Omargo's, so what it types could set off your own shortcuts.");
        }
        keyboards = own.keyboards;
        known = false;
        QMetaObject::invokeMethod(hands, [this, own] {
            emit hands->devices(own.keyboards, own.pointers);
            known = true;
        });
        return {};
    }

    // Whether the pointer is still where it was put.
    bool untouched(int allowed = slack) {
        // No answer says nothing about the user.
        if (const std::optional<QPoint> now = hyprland->cursor())
            taken = taken || qAbs(now->x() - qFloor(at.x())) > allowed || qAbs(now->y() - qFloor(at.y())) > allowed;
        return !taken;
    }

    // Whether what is typed still ends up where it is meant to.
    bool reaches(const QString &window) {
        if (hyprland->locked()) {
            lost = Hands::tr("the screen was locked.");
            return false;
        }
        if (!untouched(bump))
            return false;
        // Null is no answer; empty is that nothing has it.
        const QString front = window.isEmpty() ? QString() : hyprland->front();
        if (front.isNull() || front == window)
            return true;
        // Where the pointer goes the keyboard often follows.
        if (untouched())
            lost = Hands::tr("another window got the keyboard halfway.");
        return false;
    }

    void put(const QPointF &position, const QRect &layout) {
        // The compositor keeps the pointer on a monitor, and between two of
        // different heights that isn't always where it was told to go. What it
        // made of it is what counts from here on.
        input->moveTo(position, layout);
        const std::optional<QPoint> now = hyprland->cursor();
        at = now ? QPointF(*now) : position;
        emit hands->moved(position);
    }

    bool glide(const QPointF &to, const QRect &layout, const QString &speed) {
        const QPointF from(hyprland->cursor().value_or(at.toPoint()));
        at = from;
        const int time = travelTime(QLineF(from, to).length(), speed);
        const QEasingCurve curve(QEasingCurve::InOutCubic);
        QElapsedTimer clock;
        clock.start();
        while (!stop && clock.elapsed() < time) {
            put(from + (to - from) * curve.valueForProgress(qreal(clock.elapsed()) / time), layout);
            QThread::msleep(7);
            if (!untouched())
                return false;
        }
        if (stop)
            return false;
        put(to, layout);
        // The monitors may have changed, and then it is somewhere else.
        if (qAbs(at.x() - to.x()) <= slack && qAbs(at.y() - to.y()) <= slack)
            return true;
        lost = Hands::tr("the pointer can't get to that spot.");
        return false;
    }

    bool click(Input::Button button, int times) {
        for (int i = 0; i < times; ++i) {
            if ((i > 0 && !pause(60)) || !untouched())
                return false;
            input->button(button, true);
            if (i == 0)
                emit hands->pressed(at);
            // Let go even when stopped halfway: a button is never left down.
            const bool going = pause(18);
            input->button(button, false);
            if (!going)
                return false;
        }
        return true;
    }

    QString act(const Step &step) {
        const Action &action = step.action;
        if (step.hasPosition && step.layout.isEmpty())
            return Hands::tr("There is no monitor to point at.");
        if (step.hasPosition && !glide(step.position, step.layout, step.speed))
            return lost;
        // An app shows what is under the pointer, or opens it, before it takes a click.
        if (step.hasPosition && !pause(12))
            return {};
        switch (action.type) {
        case Action::Click: click(Input::Left, 1); break;
        case Action::DoubleClick: click(Input::Left, 2); break;
        case Action::RightClick: click(Input::Right, 1); break;
        case Action::MiddleClick: click(Input::Middle, 1); break;
        case Action::Hover: break;
        case Action::Drag:
            input->button(Input::Left, true);
            emit hands->pressed(at);
            if (pause(70))
                glide(step.end, step.layout, step.speed == "calm" ? "calm" : "balanced") && pause(70);
            input->button(Input::Left, false);
            return lost;
        case Action::Scroll:
            for (int i = 0; i < qMin(qAbs(action.amount), 60) && !stop && untouched(bump); ++i) {
                const int direction = action.amount > 0 ? 1 : -1;
                input->scroll(action.horizontal ? direction : 0, action.horizontal ? 0 : direction);
                pause(9);
            }
            break;
        case Action::Type_:
            if (!input->type(action.text, [this, &step, count = 0](uint character) mutable {
                    // Every so often, and always before Enter.
                    return !stop && ((count++ % 8 && character != '\n') || reaches(step.window));
                }) && !stop && !taken)
                return lost.isEmpty() ? Hands::tr("The text couldn't be typed.") : lost;
            break;
        case Action::Shortcut:
        case Action::Key: {
            // For these the user's own shortcuts do the work, with whatever
            // they show on screen, and only while the key is pressed. Which
            // window has the keyboard makes no difference to them.
            const bool desktops = (action.type == Action::Shortcut || isDesktopKey(action.keys)) && hyprland->available();
            if (desktops)
                hyprland->evaluate(Hyprland::ownShortcuts(true, keyboards));
            bool known = true;
            for (int i = 0; i < qBound(1, action.amount, 50) && known && !stop; ++i) {
                if ((i > 0 && !pause(25)) || !reaches(desktops ? QString() : step.window))
                    break;
                known = input->combination(action.keys);
            }
            if (desktops)
                hyprland->evaluate(Hyprland::ownShortcuts(false, keyboards));
            if (!known)
                return Hands::tr("There is no key “%1” on this keyboard.").arg(action.keys.join('+'));
            return lost;
        }
        default:
            break;
        }
        return {};
    }

    void run(const Step &step) {
        taken = false;
        lost.clear();
        QString error = connect();
        if (error.isEmpty()) {
            // Until everybody knows whose they are, Omargo's own keys pass for
            // the user's.
            for (int i = 0; i < 500 && !known && !stop; ++i)
                QThread::msleep(1);
            // Without a place to go to, where the pointer is now is where it stays.
            if (!step.hasPosition)
                at = hyprland->cursor().value_or(at.toPoint());
            error = act(step);
            input->releaseAll();
        }
        const Outcome outcome = !error.isEmpty() ? Failed : taken ? Taken : stop ? Stopped : Done;
        const bool pointed = step.hasPosition;
        const QPoint last(qFloor(at.x()), qFloor(at.y()));
        QMetaObject::invokeMethod(hands, [hands = hands, outcome, error, pointed, last] {
            hands->m_busy = false;
            if (pointed) {
                hands->m_pointerKnown = true;
                hands->m_last = last;
            }
            emit hands->finished(outcome, error);
        });
    }
};

Hands::Hands(std::function<std::unique_ptr<Input>()> make, const QString &hyprlandDirectory, QObject *parent)
    : QObject(parent), m_worker(new Worker(std::move(make), hyprlandDirectory, m_stop, this)) {
    m_thread.setObjectName("hands");
    m_worker->moveToThread(&m_thread);
    // The connection is closed on the thread that opened it.
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
}

Hands::~Hands() {
    halt();
    m_thread.quit();
    m_thread.wait();
}

void Hands::getReady() {
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->connect(); });
}

bool Hands::perform(const Step &step) {
    if (m_busy)
        return false;
    m_busy = true;
    m_stop = false;
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, step] { worker->run(step); });
    return true;
}

void Hands::halt() { m_stop = true; }
