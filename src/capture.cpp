#include "capture.h"

#include <algorithm>
#include <QElapsedTimer>
#include <QHash>
#include <QSize>
#include <QTransform>

#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"

namespace {

// A frame normally takes one refresh of the monitor.
constexpr int frameTimeout = 1500;

// The formats Qt can read as they are, best first.
const QList<QPair<uint32_t, QImage::Format>> &formats() {
    static const QList<QPair<uint32_t, QImage::Format>> known{
        {WL_SHM_FORMAT_XRGB8888, QImage::Format_RGB32},     {WL_SHM_FORMAT_ARGB8888, QImage::Format_ARGB32_Premultiplied},
        {WL_SHM_FORMAT_XBGR8888, QImage::Format_RGBX8888},  {WL_SHM_FORMAT_ABGR8888, QImage::Format_RGBA8888_Premultiplied},
        {WL_SHM_FORMAT_XRGB2101010, QImage::Format_RGB30},  {WL_SHM_FORMAT_XBGR2101010, QImage::Format_BGR30},
        {WL_SHM_FORMAT_ARGB2101010, QImage::Format_A2RGB30_Premultiplied},
        {WL_SHM_FORMAT_ABGR2101010, QImage::Format_A2BGR30_Premultiplied}};
    return known;
}

} // namespace

QImage Capture::upright(const QImage &image, uint32_t transform) {
    if (transform == WL_OUTPUT_TRANSFORM_NORMAL)
        return image;
    QTransform turn;
    turn.rotate(90 * int(transform % 4));
    // It is mirrored first and turned after, so undoing it goes the other way.
    if (transform >= WL_OUTPUT_TRANSFORM_FLIPPED)
        turn = turn * QTransform::fromScale(-1, 1);
    return image.transformed(turn);
}

struct Capture::Private {
    struct Output {
        wl_output *output = nullptr;
        QString name;
    };
    struct Toplevel {
        ext_foreign_toplevel_handle_v1 *handle = nullptr;
        QString id;
        bool closed = false;
    };
    // One picture on its way.
    struct Shot {
        QSize size;
        QList<uint32_t> offered;
        uint32_t transform = WL_OUTPUT_TRANSFORM_NORMAL;
        bool described = false, ready = false, failed = false;
    };

    wl_display *display = nullptr;
    wl_registry *registry = nullptr;
    wl_shm *shm = nullptr;
    ext_image_copy_capture_manager_v1 *copier = nullptr;
    ext_output_image_capture_source_manager_v1 *monitors = nullptr;
    ext_foreign_toplevel_image_capture_source_manager_v1 *windows = nullptr;
    ext_foreign_toplevel_list_v1 *list = nullptr;
    QHash<uint32_t, Output *> outputs;
    QList<Toplevel *> toplevels;
    QString error;

    static Private *self(void *data) { return static_cast<Private *>(data); }

    static void announce(void *data, wl_registry *registry, uint32_t id, const char *interface, uint32_t version) {
        const auto bind = [&](const wl_interface &wanted, uint32_t newest) {
            return wl_registry_bind(registry, id, &wanted, qMin(version, newest));
        };
        auto *d = self(data);
        if (!qstrcmp(interface, wl_shm_interface.name)) {
            d->shm = static_cast<wl_shm *>(bind(wl_shm_interface, 1));
        } else if (!qstrcmp(interface, wl_output_interface.name) && version >= 4) {
            static const wl_output_listener listener{
                [](void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t) {},
                [](void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) {},
                [](void *, wl_output *) {},
                [](void *, wl_output *, int32_t) {},
                [](void *data, wl_output *, const char *name) { static_cast<Output *>(data)->name = QString::fromUtf8(name); },
                [](void *, wl_output *, const char *) {}};
            auto *output = new Output{static_cast<wl_output *>(bind(wl_output_interface, 4)), {}};
            d->outputs.insert(id, output);
            wl_output_add_listener(output->output, &listener, output);
        } else if (!qstrcmp(interface, ext_image_copy_capture_manager_v1_interface.name)) {
            d->copier = static_cast<ext_image_copy_capture_manager_v1 *>(bind(ext_image_copy_capture_manager_v1_interface, 1));
        } else if (!qstrcmp(interface, ext_output_image_capture_source_manager_v1_interface.name)) {
            d->monitors = static_cast<ext_output_image_capture_source_manager_v1 *>(
                bind(ext_output_image_capture_source_manager_v1_interface, 1));
        } else if (!qstrcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name)) {
            d->windows = static_cast<ext_foreign_toplevel_image_capture_source_manager_v1 *>(
                bind(ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1));
        } else if (!qstrcmp(interface, ext_foreign_toplevel_list_v1_interface.name)) {
            static const ext_foreign_toplevel_list_v1_listener listener{addToplevel, [](void *, ext_foreign_toplevel_list_v1 *) {}};
            d->list = static_cast<ext_foreign_toplevel_list_v1 *>(bind(ext_foreign_toplevel_list_v1_interface, 1));
            ext_foreign_toplevel_list_v1_add_listener(d->list, &listener, d);
        }
    }

    static void withdraw(void *data, wl_registry *, uint32_t id) {
        if (Output *output = self(data)->outputs.take(id)) {
            wl_output_release(output->output);
            delete output;
        }
    }

    static void addToplevel(void *data, ext_foreign_toplevel_list_v1 *, ext_foreign_toplevel_handle_v1 *handle) {
        static const ext_foreign_toplevel_handle_v1_listener listener{
            [](void *data, ext_foreign_toplevel_handle_v1 *) { static_cast<Toplevel *>(data)->closed = true; },
            [](void *, ext_foreign_toplevel_handle_v1 *) {},
            [](void *, ext_foreign_toplevel_handle_v1 *, const char *) {},
            [](void *, ext_foreign_toplevel_handle_v1 *, const char *) {},
            [](void *data, ext_foreign_toplevel_handle_v1 *, const char *id) {
                static_cast<Toplevel *>(data)->id = QString::fromUtf8(id);
            }};
        auto *toplevel = new Toplevel{handle, {}, false};
        self(data)->toplevels << toplevel;
        ext_foreign_toplevel_handle_v1_add_listener(handle, &listener, toplevel);
    }

    void disconnect() {
        for (Toplevel *toplevel : std::as_const(toplevels)) {
            ext_foreign_toplevel_handle_v1_destroy(toplevel->handle);
            delete toplevel;
        }
        for (Output *output : std::as_const(outputs)) {
            wl_output_release(output->output);
            delete output;
        }
        toplevels.clear();
        outputs.clear();
        if (display)
            wl_display_disconnect(display);
        display = nullptr;
        registry = nullptr;
        shm = nullptr;
        copier = nullptr;
        monitors = nullptr;
        windows = nullptr;
        list = nullptr;
    }

    // Connected and up to date with the monitors and windows there are now. The
    // connection stays open, so all but the first time this is one round trip.
    bool ready() {
        error.clear();
        if (!display || wl_display_roundtrip(display) < 0) {
            disconnect();
            display = wl_display_connect(nullptr);
            if (!display) {
                error = Capture::tr("There is no Wayland desktop to look at.");
                return false;
            }
            static const wl_registry_listener listener{announce, withdraw};
            registry = wl_display_get_registry(display);
            wl_registry_add_listener(registry, &listener, this);
            wl_display_roundtrip(display);
        }
        // A new monitor says its name only after it was asked for.
        if (std::any_of(outputs.cbegin(), outputs.cend(), [](const Output *output) { return output->name.isEmpty(); }) || toplevels.isEmpty())
            wl_display_roundtrip(display);
        for (qsizetype i = toplevels.size() - 1; i >= 0; --i) {
            if (toplevels[i]->closed) {
                ext_foreign_toplevel_handle_v1_destroy(toplevels[i]->handle);
                delete toplevels.takeAt(i);
            }
        }
        if (shm && copier && monitors && windows && list)
            return true;
        error = Capture::tr("This desktop doesn't let apps look at the screen.");
        return false;
    }

    bool wait(const bool &done, const bool &failed) {
        QElapsedTimer clock;
        clock.start();
        while (!done && !failed) {
            while (wl_display_prepare_read(display) != 0)
                if (wl_display_dispatch_pending(display) < 0)
                    return false;
            wl_display_flush(display);
            pollfd waiting{wl_display_get_fd(display), POLLIN, 0};
            const int left = frameTimeout - int(clock.elapsed());
            if (left <= 0 || ::poll(&waiting, 1, left) <= 0) {
                wl_display_cancel_read(display);
                return false;
            }
            if (wl_display_read_events(display) < 0 || wl_display_dispatch_pending(display) < 0)
                return false;
        }
        return done && !failed;
    }

    QImage take(ext_image_capture_source_v1 *source) {
        static const ext_image_copy_capture_session_v1_listener sessionListener{
            [](void *data, ext_image_copy_capture_session_v1 *, uint32_t width, uint32_t height) {
                static_cast<Shot *>(data)->size = QSize(int(width), int(height));
            },
            [](void *data, ext_image_copy_capture_session_v1 *, uint32_t format) { static_cast<Shot *>(data)->offered << format; },
            [](void *, ext_image_copy_capture_session_v1 *, wl_array *) {},
            [](void *, ext_image_copy_capture_session_v1 *, uint32_t, wl_array *) {},
            [](void *data, ext_image_copy_capture_session_v1 *) { static_cast<Shot *>(data)->described = true; },
            [](void *data, ext_image_copy_capture_session_v1 *) { static_cast<Shot *>(data)->failed = true; }};
        static const ext_image_copy_capture_frame_v1_listener frameListener{
            [](void *data, ext_image_copy_capture_frame_v1 *, uint32_t transform) { static_cast<Shot *>(data)->transform = transform; },
            [](void *, ext_image_copy_capture_frame_v1 *, int32_t, int32_t, int32_t, int32_t) {},
            [](void *, ext_image_copy_capture_frame_v1 *, uint32_t, uint32_t, uint32_t) {},
            [](void *data, ext_image_copy_capture_frame_v1 *) { static_cast<Shot *>(data)->ready = true; },
            [](void *data, ext_image_copy_capture_frame_v1 *, uint32_t) { static_cast<Shot *>(data)->failed = true; }};

        // A session for each picture: one that stays open waits for something on
        // screen to change before it hands out the next.
        Shot shot;
        auto *session = ext_image_copy_capture_manager_v1_create_session(copier, source, 0);
        ext_image_copy_capture_session_v1_add_listener(session, &sessionListener, &shot);
        QImage picture;
        if (wait(shot.described, shot.failed) && !shot.size.isEmpty())
            picture = copy(session, &shot, &frameListener);
        ext_image_copy_capture_session_v1_destroy(session);
        wl_display_flush(display);
        if (picture.isNull() && error.isEmpty())
            error = Capture::tr("The desktop didn't give a picture of the screen.");
        return picture;
    }

    QImage copy(ext_image_copy_capture_session_v1 *session, Shot *shot, const ext_image_copy_capture_frame_v1_listener *listener) {
        QPair<uint32_t, QImage::Format> format{0, QImage::Format_Invalid};
        for (const auto &known : formats()) {
            if (shot->offered.contains(known.first)) {
                format = known;
                break;
            }
        }
        if (format.second == QImage::Format_Invalid)
            return {};
        // A window that grows meanwhile gets another size in the shot, and this
        // picture doesn't.
        const QSize size = shot->size;
        const int stride = size.width() * 4;
        const size_t length = size_t(stride) * size_t(size.height());
        const int file = memfd_create("omargo-picture", MFD_CLOEXEC);
        if (file < 0)
            return {};
        void *memory = ::ftruncate(file, off_t(length)) == 0 ? mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0) : MAP_FAILED;
        if (memory == MAP_FAILED) {
            ::close(file);
            return {};
        }
        wl_shm_pool *pool = wl_shm_create_pool(shm, file, int32_t(length));
        wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, size.width(), size.height(), stride, format.first);
        auto *frame = ext_image_copy_capture_session_v1_create_frame(session);
        ext_image_copy_capture_frame_v1_add_listener(frame, listener, shot);
        ext_image_copy_capture_frame_v1_attach_buffer(frame, buffer);
        ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0, size.width(), size.height());
        ext_image_copy_capture_frame_v1_capture(frame);

        QImage picture;
        if (wait(shot->ready, shot->failed)) {
            const QImage shared(static_cast<const uchar *>(memory), size.width(), size.height(), stride, format.second);
            picture = shot->transform == WL_OUTPUT_TRANSFORM_NORMAL ? shared.copy() : upright(shared, shot->transform);
        }
        ext_image_copy_capture_frame_v1_destroy(frame);
        wl_buffer_destroy(buffer);
        wl_shm_pool_destroy(pool);
        munmap(memory, length);
        ::close(file);
        return picture;
    }
};

Capture::Capture() : d(std::make_unique<Private>()) {}

Capture::~Capture() { d->disconnect(); }

QString Capture::error() const { return d->error; }

QImage Capture::monitor(const QString &name) {
    if (!d->ready())
        return {};
    for (const Private::Output *output : std::as_const(d->outputs)) {
        if (output->name == name) {
            auto *source = ext_output_image_capture_source_manager_v1_create_source(d->monitors, output->output);
            const QImage picture = d->take(source);
            ext_image_capture_source_v1_destroy(source);
            return picture;
        }
    }
    d->error = Capture::tr("That monitor is gone.");
    return {};
}

QImage Capture::window(const QString &stableId) {
    if (!d->ready())
        return {};
    for (const Private::Toplevel *toplevel : std::as_const(d->toplevels)) {
        if (toplevel->id == stableId) {
            auto *source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(d->windows, toplevel->handle);
            const QImage picture = d->take(source);
            ext_image_capture_source_v1_destroy(source);
            return picture;
        }
    }
    d->error = Capture::tr("That window is gone.");
    return {};
}
