#pragma once

#include <atomic>
#include <functional>

struct wl_display;

// Waiting for the compositor, but never for longer than makes sense. libwayland's
// own waiting has no end: one that hangs would take the thread that asked it along,
// and Omargo couldn't even be quit any more.
namespace WaylandWait {

// How long an answer may take in milliseconds. A compositor that is just busy is
// back by then.
constexpr int most = 1500;

// Sees to what comes in until done() says that it was there. False when that took
// too long, when the connection broke, or as soon as stop says that nobody waits for
// it any more.
bool until(wl_display *display, const std::function<bool()> &done, const std::atomic<bool> *stop = nullptr);

// The same until the compositor has seen to all it was asked.
bool roundTrip(wl_display *display, const std::atomic<bool> *stop = nullptr);

}
