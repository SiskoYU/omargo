#include "waylandwait.h"

#include <QDeadlineTimer>

#include <cerrno>
#include <poll.h>

#include <wayland-client.h>

namespace WaylandWait {

bool until(wl_display *display, const std::function<bool()> &done, const std::atomic<bool> *stop) {
    const QDeadlineTimer deadline(most);
    while (!done()) {
        while (wl_display_prepare_read(display) != 0)
            if (wl_display_dispatch_pending(display) < 0)
                return false;
        // It can have been among what had come in already.
        if (done()) {
            wl_display_cancel_read(display);
            return true;
        }
        wl_display_flush(display);
        pollfd waiting{wl_display_get_fd(display), POLLIN, 0};
        int found = 0;
        // A little at a time, or a stop would only be noticed at the end.
        while (found <= 0 && !deadline.hasExpired() && !(stop && *stop)) {
            found = ::poll(&waiting, 1, int(qBound(qint64(1), deadline.remainingTime(), qint64(50))));
            if (found < 0 && errno != EINTR)
                break;
        }
        if (found <= 0) {
            wl_display_cancel_read(display);
            return false;
        }
        if (wl_display_read_events(display) < 0 || wl_display_dispatch_pending(display) < 0)
            return false;
    }
    return true;
}

bool roundTrip(wl_display *display, const std::atomic<bool> *stop) {
    bool answered = false;
    static const wl_callback_listener listener{[](void *data, wl_callback *, uint32_t) { *static_cast<bool *>(data) = true; }};
    wl_callback *callback = wl_display_sync(display);
    if (!callback)
        return false;
    wl_callback_add_listener(callback, &listener, &answered);
    const bool there = until(display, [&answered] { return answered; }, stop);
    // Also when no answer came: one that comes later has nowhere to go then.
    wl_callback_destroy(callback);
    return there;
}

}
