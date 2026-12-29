#pragma once

#include "input.h"

#include <memory>

// Drives the pointer and keyboard through the compositor's own protocols for
// it, wlr-virtual-pointer and virtual-keyboard, so it needs neither root nor a
// daemon. It has a connection of its own: Qt's is busy drawing.
class WaylandInput : public Input {
    Q_OBJECT

public:
    explicit WaylandInput(QObject *parent = nullptr);
    ~WaylandInput() override;

    bool ready() override;
    bool connected() override;
    QString error() const override;
    void moveTo(const QPointF &position, const QRect &layout) override;
    void button(Button button, bool pressed) override;
    void scroll(int horizontal, int vertical) override;
    bool combination(const QStringList &keys) override;
    bool type(const QString &text, const Going &going) override;
    void stir() override;
    void releaseAll() override;

private:
    struct Private;
    std::unique_ptr<Private> d;
};
