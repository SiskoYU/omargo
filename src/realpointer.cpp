#include "realpointer.h"

#include <utility>

#include "hyprland.h"

namespace {

// How it was is kept inside Hyprland, together with the timer. So the Omargo that
// comes after one that crashed goes on with that, and doesn't take a pointer that
// Omargo hid for one that the user wants hidden. A reload of the settings clears
// both, and puts the pointer back to what those say.
const char borrow[] =
    "if omargo_pointer then omargo_pointer.timer:set_timeout(2000) else "
    "local before = hl.get_config(\"cursor.invisible\") == true "
    "local function back() omargo_pointer = nil hl.config({ cursor = { invisible = before } }) end "
    "omargo_pointer = { back = back, timer = hl.timer(back, { timeout = 2000, type = \"oneshot\" }) } "
    "hl.config({ cursor = { invisible = true } }) end";
const char giveBack[] = "if omargo_pointer then omargo_pointer.timer:set_enabled(false) omargo_pointer.back() end";

} // namespace

RealPointer::RealPointer(Hyprland *hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland) {
    // A few times before Hyprland shows it again.
    m_renewal.setInterval(600);
    connect(&m_renewal, &QTimer::timeout, this, &RealPointer::renew);
    connect(hyprland, &Hyprland::connected, this, &RealPointer::standOut);
    connect(hyprland, &Hyprland::happened, this, [this](const QString &name) {
        if (name != "configreloaded")
            return;
        standOut();
        if (m_renewal.isActive())
            take();
    });
}

RealPointer::~RealPointer() { show(); }

void RealPointer::hide() {
    if (!std::exchange(m_borrowed, true))
        take();
}

void RealPointer::take() {
    renew();
    if (m_renewal.isActive())
        emit changed();
}

void RealPointer::show() {
    m_renewal.stop();
    if (!std::exchange(m_borrowed, false))
        return;
    m_hyprland->evaluate(giveBack);
    emit changed();
}

void RealPointer::renew() {
    if (m_hyprland->evaluate(borrow))
        m_renewal.start();
    else
        m_renewal.stop();
}

// A pointer is over everything, a menu that opens later too, and it is there or
// it isn't: Hyprland would have the arrow fade in and out.
void RealPointer::standOut() {
    m_hyprland->evaluate("hl.layer_rule({ name = \"omargo-overlay\", match = { namespace = \"^omargo-overlay$\" }, no_anim = true, order = -1 })");
}
