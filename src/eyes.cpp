#include "eyes.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QHash>
#include <QImageWriter>
#include <QPainter>
#include <QSet>

#include <algorithm>
#include <cstring>
#include <memory>

#include "accessibility.h"
#include "capture.h"
#include "gate.h"
#include "hyprland.h"

namespace {

constexpr int tile = 32;

// How many squares of the screen look different, leaving out the ones in ignore.
// Comparing every other line in full takes a few milliseconds, and sees a
// checkbox that a scaled-down picture would lose.
int changedTiles(const QImage &one, const QImage &other, const QList<QRect> &ignore) {
    if (one.size() != other.size() || one.format() != other.format() || one.depth() != 32)
        return one.width() * one.height() / (tile * tile) + 1;
    int changed = 0;
    for (int top = 0; top < one.height(); top += tile) {
        for (int left = 0; left < one.width(); left += tile) {
            const QRect square = QRect(left, top, tile, tile) & one.rect();
            const auto touches = [&square](const QRect &box) { return box.intersects(square); };
            bool same = true;
            for (int y = square.top(); same && y <= square.bottom(); y += 2)
                same = memcmp(one.constScanLine(y) + left * 4, other.constScanLine(y) + left * 4, size_t(square.width()) * 4) == 0;
            if (!same && std::none_of(ignore.cbegin(), ignore.cend(), touches))
                ++changed;
        }
    }
    return changed;
}

QRect pixels(const QRect &box, const QRect &region, const QSize &picture) {
    const qreal sx = qreal(picture.width()) / region.width(), sy = qreal(picture.height()) / region.height();
    return QRectF((box.x() - region.x()) * sx, (box.y() - region.y()) * sy, box.width() * sx, box.height() * sy)
        .toAlignedRect()
        .intersected(QRect({}, picture));
}

QByteArray encode(const QImage &picture, bool lossless) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, lossless ? "png" : "jpeg");
    // Small text stays readable, at about a fifth of the size of a PNG.
    writer.setQuality(lossless ? 60 : 82);
    writer.write(picture);
    return bytes;
}

// Around a click: enough for the words on a button, and for telling whether
// the button is still there.
constexpr QSize cropSize(320, 90), patchSize(96, 48), dialogSize(1000, 400);

QRect around(const QPoint &point, const QSize &size) {
    return {point - QPoint(size.width() / 2, size.height() / 2), size};
}

} // namespace

qreal Eyes::difference(const QImage &one, const QImage &other) {
    if (one.size() != other.size() || one.isNull())
        return 255;
    const QImage a = one.convertToFormat(QImage::Format_Grayscale8), b = other.convertToFormat(QImage::Format_Grayscale8);
    qint64 sum = 0;
    for (int y = 0; y < a.height(); ++y) {
        const uchar *left = a.constScanLine(y), *right = b.constScanLine(y);
        for (int x = 0; x < a.width(); ++x)
            sum += qAbs(int(left[x]) - int(right[x]));
    }
    return qreal(sum) / (qint64(a.width()) * a.height());
}

void Eyes::mask(QImage *picture, const QRect &region, const QList<Window> &windows, const QStringList &privateApps) {
    QPainter painter(picture);
    for (const Window &window : windows)
        if (window.onScreen && Gate::isPrivate(window, privateApps))
            painter.fillRect(pixels(window.geometry, region, picture->size()), Qt::black);
}

namespace {

// The windows nobody may see, wherever they are: one that slides away with its
// workspace is still in the picture.
QList<Window> privateOnes(const QList<Window> &windows, const QStringList &privateApps) {
    QList<Window> found;
    for (const Window &window : windows)
        if (Gate::isPrivate(window, privateApps))
            found << window;
    return found;
}

bool samePlaces(const QList<Window> &one, const QList<Window> &other) {
    return std::equal(one.cbegin(), one.cend(), other.cbegin(), other.cend(), [](const Window &a, const Window &b) {
        return a.isSame(b) && a.geometry == b.geometry && a.onScreen == b.onScreen;
    });
}

// Has Hyprland itself leave windows out of pictures while it exists. Unlike a
// black box drawn afterwards, that goes for their menus as well, and for a
// window that is on the move.
class Curtain {
public:
    Curtain(const Hyprland *hyprland, const QList<Window> &windows) : m_hyprland(hyprland) {
        QSet<QString> classes;
        for (const Window &window : windows)
            classes << window.appClass;
        if (classes.isEmpty())
            return;
        QString lua = "omargo_private = omargo_private or {} ";
        for (const QString &name : std::as_const(classes)) {
            QString pattern;
            for (const QChar character : name)
                pattern += character.unicode() > 0x7E ? QStringLiteral(".")
                    : character.isLetterOrNumber()    ? QString(character)
                                                      : '\\' + QString(character);
            const QString key = Hyprland::quoted('^' + pattern + '$');
            lua += "if omargo_private[" + key + "] then omargo_private[" + key + "]:set_enabled(true) else omargo_private[" + key
                + "] = hl.window_rule({ name = " + Hyprland::quoted("omargo-private-" + name) + ", match = { class = " + key
                + " }, no_screen_share = true }) end ";
        }
        m_drawn = hyprland->evaluate(lua) || hyprland->evaluate("omargo_private = nil " + lua);
    }
    ~Curtain() {
        if (m_drawn)
            m_hyprland->evaluate(open);
    }
    Curtain(const Curtain &) = delete;
    Curtain &operator=(const Curtain &) = delete;

    bool isDrawn() const { return m_drawn; }

    static constexpr char open[] = "if omargo_private then for _, rule in pairs(omargo_private) do rule:set_enabled(false) end end";

private:
    const Hyprland *m_hyprland;
    bool m_drawn = false;
};

} // namespace

struct Eyes::Camera : QObject {
    explicit Camera(const Hyprland *hyprland) : hyprland(hyprland) {}

    const Hyprland *hyprland;
    Capture capture;
    // The last picture of each monitor, as it came.
    QHash<QString, QImage> before;
    // Whose windows nobody may see, as the last request had it.
    QStringList privateApps;

    struct Shot {
        QImage full, image;
        QByteArray encoded;
        bool changed = true;
        QString error;
    };

    // Waits for the effect of a step: first for anything to change, and then
    // for it to stop changing, so that a menu that slides open is seen open.
    void settle(const Monitor &monitor, const QList<QRect> &cover, const std::function<bool()> &hurry) {
        const QList<QRect> ignore = inPicture(cover, monitor);
        QElapsedTimer clock;
        clock.start();
        QImage last = capture.monitor(monitor.name);
        bool moved = changedTiles(last, before.value(monitor.name), ignore) > 0;
        while (!last.isNull() && !hurry()) {
            QThread::msleep(40);
            const QImage next = capture.monitor(monitor.name);
            // A blinking caret or a clock is no reason to wait.
            const int changed = changedTiles(next, last, ignore);
            last = next;
            moved = moved || changed > 0;
            // Nor is something that keeps moving, such as a video.
            if ((changed <= 3 && (moved || clock.elapsed() > 350)) || clock.elapsed() > 1300)
                return;
        }
    }

    static QList<QRect> inPicture(const QList<QRect> &boxes, const Monitor &monitor) {
        QList<QRect> found;
        for (const QRect &box : boxes)
            if (box.intersects(monitor.geometry))
                found << pixels(box, monitor.geometry, monitor.geometry.size() * monitor.scale);
        return found;
    }

    Shot take(const Request &request, const Monitor &monitor, const Window &window, const QList<Window> &windows, const QRect &region) {
        privateApps = request.privateApps;
        const bool only = request.view == "window" && window.isValid();
        const QRect whole = only ? window.geometry : monitor.geometry;
        Shot shot;
        // Zoomed in, nothing is where Hyprland says it is, the windows that
        // have to be blacked out included.
        if (!only && hyprland->zoom() != 1) {
            shot.error = Eyes::tr("The screen is zoomed in, so Omargo can't tell what is where. Zoom out first.");
            return shot;
        }
        QList<Window> now = windows, gone;
        for (int attempt = 0;; ++attempt) {
            // One that has just closed can still be fading out.
            const QList<Window> there = only ? QList<Window>() : privateOnes(now, request.privateApps), hidden = there + gone;
            bool covered = true;
            {
                const Curtain curtain(hyprland, hidden);
                covered = hidden.isEmpty() || curtain.isDrawn();
                if (covered)
                    shot.full = only ? capture.window(window.stableId) : capture.monitor(monitor.name);
            }
            if (covered && shot.full.isNull()) {
                shot.error = capture.error();
                return shot;
            }
            // One that came up or moved in the meantime isn't covered.
            bool known = true;
            if (only || (samePlaces(there, privateOnes(now = hyprland->windows(hyprland->monitors(), &known), request.privateApps)) && known && covered))
                break;
            gone = hidden;
            if (attempt == 5) {
                shot.full = {};
                shot.error = covered ? Eyes::tr("A private window kept moving, so Omargo didn't look.")
                                     : Eyes::tr("Hyprland wouldn't leave a private window out of the picture, so Omargo didn't look.");
                return shot;
            }
        }
        shot.changed = changedTiles(shot.full, before.value(only ? window.stableId : monitor.name), only ? QList<QRect>() : inPicture(request.cover, monitor)) > 0;
        if (before.size() > 8)
            before.clear();
        before.insert(only ? window.stableId : monitor.name, shot.full);
        shot.full = shot.full.convertToFormat(QImage::Format_RGB32);
        if (!only) {
            uncover(&shot.full, whole, request.cover, now);
            mask(&shot.full, whole, now + gone, request.privateApps);
        }
        if (region != whole)
            shot.full = shot.full.copy(pixels(region, whole, shot.full.size()));
        const QSize wanted = shot.full.size().scaled(request.longest, request.longest, Qt::KeepAspectRatio);
        shot.image = wanted.width() < shot.full.width() ? shot.full.scaled(wanted, Qt::KeepAspectRatio, Qt::SmoothTransformation) : shot.full;
        shot.encoded = encode(shot.image, request.lossless);
        return shot;
    }

    void inspect(const Observation &seen, const Monitor &monitor, const QPoint &point, const QRect &window, const QList<QRect> &cover, Inspection *inspection) {
        // Not having looked is no reason to think that all is well.
        inspection->same = false;
        QImage now = hyprland->zoom() == 1 ? capture.monitor(monitor.name).convertToFormat(QImage::Format_RGB32) : QImage();
        // A private window may have come up since the last look, or have closed
        // a moment ago and still be fading out.
        bool known = false;
        const QList<Window> windows = hyprland->windows(hyprland->monitors(), &known);
        if (now.isNull() || !known)
            return;
        uncover(&now, monitor.geometry, cover, windows);
        mask(&now, monitor.geometry, seen.windows, privateApps);
        inspection->crop = now.copy(pixels(around(point, cropSize), monitor.geometry, now.size()));
        // The buttons of a dialog are at the bottom of it.
        QRect dialog = QRect(point - QPoint(dialogSize.width() / 2, dialogSize.height() - 60), dialogSize) & monitor.geometry;
        if (!window.isEmpty())
            dialog &= window;
        inspection->dialog = now.copy(pixels(dialog, monitor.geometry, now.size()));
        inspection->dialog.setDevicePixelRatio(monitor.scale);
        const QRect patch = around(point, patchSize) & monitor.geometry & seen.region;
        if (patch.isEmpty()) {
            inspection->same = true;
            return;
        }
        // The two start in different places, so on a fractional scale rounding
        // can put them a pixel apart. In small text that is all it takes to
        // look different, so the best of the places around it counts.
        const QRect old = pixels(patch, seen.region, seen.full.size()), current = pixels(patch, monitor.geometry, now.size());
        const QSize size = old.size().boundedTo(current.size()) - QSize(2, 2);
        const QImage then = seen.full.copy({old.topLeft() + QPoint(1, 1), size});
        // Generous: a button that lights up under the pointer is the same button.
        for (int shift = 0; shift < 9 && !inspection->same; ++shift)
            inspection->same = difference(then, now.copy({current.topLeft() + QPoint(shift % 3, shift / 3), size})) < 26;
    }

    // Where the panel is, what is behind it is painted over it: a plain colour
    // for the desktop, and the windows from the lowest to the highest.
    //
    // With a private window in view the whole picture is made that way, out of
    // the windows that may be seen. The menus of a private window are on no
    // list, and Hyprland leaves them in a picture of the screen even when the
    // window itself is left out.
    void uncover(QImage *picture, const QRect &region, QList<QRect> cover, QList<Window> windows) {
        for (const Window &window : privateOnes(windows, privateApps))
            if (window.onScreen && window.geometry.intersects(region))
                cover = {region};
        std::sort(windows.begin(), windows.end(), [](const Window &a, const Window &b) {
            return a.layer() != b.layer() ? a.layer() < b.layer() : a.focusOrder > b.focusOrder;
        });
        QHash<QString, QImage> pictures;
        QPainter painter(picture);
        for (const QRect &panel : cover) {
            if (!panel.intersects(region))
                continue;
            painter.fillRect(pixels(panel, region, picture->size()), QColor(0x60, 0x60, 0x60));
            for (const Window &window : std::as_const(windows)) {
                const QRect part = panel & window.geometry & region;
                if (part.isEmpty() || !window.onScreen)
                    continue;
                if (Gate::isPrivate(window, privateApps)) {
                    painter.fillRect(pixels(part, region, picture->size()), Qt::black);
                    continue;
                }
                if (!pictures.contains(window.stableId))
                    pictures.insert(window.stableId, capture.window(window.stableId));
                if (const QImage &behind = pictures[window.stableId]; !behind.isNull())
                    painter.drawImage(pixels(part, region, picture->size()), behind, pixels(part, window.geometry, behind.size()));
            }
        }
    }
};

struct Eyes::Tree : QObject {
    Accessibility accessibility;
};

Eyes::Eyes(Hyprland *hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland), m_camera(new Camera(hyprland)), m_tree(new Tree) {
    // One that crashed may have left its curtain closed.
    connect(hyprland, &Hyprland::connected, this, [hyprland] { hyprland->evaluate(Curtain::open); });
    m_cameraThread.setObjectName("camera");
    m_treeThread.setObjectName("tree");
    m_camera->moveToThread(&m_cameraThread);
    m_tree->moveToThread(&m_treeThread);
    // Their connections are closed on the threads that opened them.
    connect(&m_cameraThread, &QThread::finished, m_camera, &QObject::deleteLater);
    connect(&m_treeThread, &QThread::finished, m_tree, &QObject::deleteLater);
    m_cameraThread.start();
    m_treeThread.start();
}

Eyes::~Eyes() {
    cancel();
    for (QThread *thread : {&m_cameraThread, &m_treeThread}) {
        thread->quit();
        thread->wait();
    }
}

void Eyes::look(const Request &request, std::function<void(const Observation &, const QString &)> done) {
    const int generation = ++m_generation;
    if (!request.settle) {
        lookNow(request, std::move(done));
        return;
    }
    const QList<Monitor> monitors = m_hyprland->monitors();
    const auto watched = std::find_if(monitors.cbegin(), monitors.cend(), [&](const Monitor &monitor) {
        return request.monitor.isEmpty() ? monitor.focused : monitor.name == request.monitor;
    });
    if (watched == monitors.cend()) {
        lookNow(request, std::move(done));
        return;
    }
    QMetaObject::invokeMethod(m_camera, [this, request, generation, monitor = *watched, done = std::move(done)] {
        m_camera->settle(monitor, request.cover, [this, generation] { return m_generation != generation; });
        // The step may have opened a window, so which ones there are is asked
        // only now.
        QMetaObject::invokeMethod(this, [this, request, done] { lookNow(request, done); });
    });
}

void Eyes::lookNow(const Request &request, std::function<void(const Observation &, const QString &)> done) {
    auto seen = std::make_shared<Observation>();
    seen->monitors = m_hyprland->monitors();
    bool known = false;
    seen->windows = m_hyprland->windows(seen->monitors, &known);
    seen->taken = QDateTime::currentDateTimeUtc();

    Monitor monitor;
    for (const Window &window : std::as_const(seen->windows)) {
        if (window.onScreen) {
            seen->window = window;
            break;
        }
    }
    for (const Monitor &candidate : std::as_const(seen->monitors)) {
        const bool wanted = request.monitor.isEmpty()
            ? (seen->window.isValid() ? candidate.id == seen->window.monitor : candidate.focused)
            : candidate.name == request.monitor;
        if (wanted)
            monitor = candidate;
    }
    // Another monitor than the one with the window in front: what is in front there.
    if (seen->window.isValid() && seen->window.monitor != monitor.id) {
        seen->window = {};
        for (const Window &window : std::as_const(seen->windows)) {
            if (window.onScreen && window.monitor == monitor.id) {
                seen->window = window;
                break;
            }
        }
    }
    if (monitor.geometry.isEmpty()) {
        done({}, m_hyprland->available() ? tr("There is no monitor to look at.") : tr("Omargo works on Hyprland, and can't reach it here."));
        return;
    }
    if (!known) {
        done({}, tr("Hyprland didn't say which windows are open, so Omargo can't tell which of them are private, and didn't look."));
        return;
    }
    if (request.view == "window" && !seen->window.isValid()) {
        done({}, tr("There is no window in front, and Omargo may only look at that."));
        return;
    }
    const bool hidden = seen->window.isValid() && Gate::isPrivate(seen->window, request.privateApps);
    if (hidden && request.view == "window") {
        done({}, tr("This app is on your private list, so Omargo doesn't look at it."));
        return;
    }
    const QRect whole = request.view == "window" && seen->window.isValid() ? seen->window.geometry : monitor.geometry;
    seen->region = request.area.isEmpty() ? whole : request.area & whole;
    if (seen->region.isEmpty())
        seen->region = whole;

    struct Halves {
        int left = 2;
        QString error;
    };
    auto halves = std::make_shared<Halves>();
    const auto finish = [seen, halves, done = std::move(done)] {
        if (--halves->left > 0)
            return;
        done(halves->error.isEmpty() ? *seen : Observation(), halves->error);
    };

    QMetaObject::invokeMethod(m_camera, [this, request, monitor, seen, halves, finish, window = seen->window, windows = seen->windows,
                                         region = seen->region] {
        const Camera::Shot shot = m_camera->take(request, monitor, window, windows, region);
        QMetaObject::invokeMethod(this, [shot, request, seen, halves, finish] {
            seen->full = shot.full;
            seen->image = shot.image;
            seen->encoded = shot.encoded;
            seen->mimeType = request.lossless ? "image/png" : "image/jpeg";
            seen->changed = shot.changed;
            halves->error = shot.error;
            finish();
        });
    });
    if (hidden || !seen->window.isValid()) {
        finish();
        return;
    }
    QMetaObject::invokeMethod(m_tree, [this, seen, finish, window = seen->window] {
        const Accessibility::Result result = m_tree->accessibility.read(window);
        QMetaObject::invokeMethod(this, [seen, finish, result] {
            seen->elements = result.elements;
            seen->complete = result.complete;
            seen->accessibilityBroken = result.broken;
            finish();
        });
    });
}

void Eyes::inspect(const Observation &seen, const QPoint &point, const Element &element, const Window &window,
                   const QList<QRect> &cover, std::function<void(const Inspection &)> done) {
    Monitor monitor;
    for (const Monitor &candidate : seen.monitors)
        if (candidate.geometry.contains(point))
            monitor = candidate;
    auto inspection = std::make_shared<Inspection>();
    auto left = std::make_shared<int>(2);
    const auto finish = [inspection, left, done = std::move(done)] {
        if (--*left == 0)
            done(*inspection);
    };
    QMetaObject::invokeMethod(m_camera, [this, seen, monitor, point, around = window.geometry, cover, inspection, finish] {
        if (!monitor.geometry.isEmpty())
            m_camera->inspect(seen, monitor, point, around, cover, inspection.get());
        else
            inspection->same = false;
        QMetaObject::invokeMethod(this, finish);
    });
    if (!window.isValid()) {
        finish();
        return;
    }
    QMetaObject::invokeMethod(m_tree, [this, point, element, window, inspection, finish] {
        const Element found = element.isValid() ? m_tree->accessibility.refresh(element, window) : m_tree->accessibility.at(point, window);
        QMetaObject::invokeMethod(this, [inspection, found, finish] {
            inspection->element = found;
            finish();
        });
    });
}

void Eyes::focused(const Window &window, std::function<void(const Element &)> done) {
    QMetaObject::invokeMethod(m_tree, [this, window, done = std::move(done)] {
        Element found;
        // The one with the keyboard comes first, so one is enough.
        for (const Element &element : m_tree->accessibility.read(window, 250, 1).elements)
            if (element.focused)
                found = element;
        QMetaObject::invokeMethod(this, [found, done] { done(found); });
    });
}
