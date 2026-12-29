#pragma once

#include <QObject>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QStringList>

#include <functional>

// What the runner may do to the desktop's pointer and keyboard. The real one
// is WaylandInput; tests record the calls instead.
class Input : public QObject {
    Q_OBJECT

public:
    enum Button { Left = 0x110, Right = 0x111, Middle = 0x112 };

    using QObject::QObject;

    // False when the compositor offers no way to do this; error() says why.
    virtual bool ready() = 0;
    // Also when something since then didn't get through, or nobody knows whether it did.
    virtual QString error() const { return {}; }
    // Whether it has been ready before and still is. If not, ready() makes a
    // new pointer and new keyboards.
    virtual bool connected() { return ready(); }

    // Positions are in the compositor's global layout, across every monitor.
    virtual void moveTo(const QPointF &position, const QRect &layout) = 0;
    virtual void button(Button button, bool pressed) = 0;
    // Wheel notches; positive is down and right.
    virtual void scroll(int horizontal, int vertical) = 0;
    // One combination such as {"ctrl", "shift", "t"}: modifiers go down in
    // order, the last key is pressed and released, and everything goes up. A
    // key can also be a place on the keyboard: "code:10" is the 1.
    virtual bool combination(const QStringList &keys) = 0;
    // Asks before each character whether to go on, and says false when not.
    using Going = std::function<bool(uint character)>;
    virtual bool type(const QString &text, const Going &going) = 0;
    // A key that no keyboard has and nothing answers to. Hyprland looks at each one
    // whether the pointer is to be seen, and by itself only twice a second.
    virtual void stir() = 0;
    // Lets go of anything still held, so a stop never leaves a stuck button. What was held
    // when the connection broke, ready() lets go of.
    virtual void releaseAll() = 0;

    // "Ctrl+Shift+T" as {"ctrl", "shift", "t"}, or empty when it isn't one
    // combination of known keys.
    static QStringList parseCombination(const QString &text);
    static bool isModifier(const QString &key);
};
