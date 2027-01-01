#include "eyes.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHash>
#include <QImageWriter>
#include <QPainter>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <memory>

#include "accessibility.h"
#include "capture.h"
#include "gate.h"
#include "hyprland.h"
#include "stillness.h"

namespace {

constexpr int tile = 32;

// What is kept of a picture to see later what is different: one number for each square
// of it. Every other line goes into that in full, which takes a millisecond or two and
// sees a checkbox that a scaled-down picture would lose. It is a five hundredth of the
// picture, and shows nobody anything.
struct Squares {
    QSize size;
    QImage::Format format = QImage::Format_Invalid;
    QList<quint64> sums;

    Squares() = default;
    explicit Squares(const QImage &picture) : size(picture.size()), format(picture.format()) {
        if (picture.depth() != 32)
            return;
        const int across = (size.width() + tile - 1) / tile;
        sums.fill(1, qsizetype(across) * ((size.height() + tile - 1) / tile));
        for (int y = 0; y < size.height(); y += 2) {
            const uchar *line = picture.constScanLine(y);
            quint64 *sum = sums.data() + qsizetype(across) * (y / tile);
            for (int left = 0; left < size.width(); left += tile, ++sum) {
                const int right = qMin(left + tile, size.width());
                // Neither step loses anything, so one pixel that is different always shows.
                const auto add = [sum](quint64 pixels) {
                    *sum = (*sum ^ pixels) * 0x9E3779B97F4A7C15u;
                    *sum ^= *sum >> 32;
                };
                for (int x = left; x + 1 < right; x += 2)
                    add(qFromUnaligned<quint64>(line + x * 4));
                if ((right - left) % 2)
                    add(qFromUnaligned<quint32>(line + right * 4 - 4));
            }
        }
    }
};

// How many squares of the screen look different, leaving out the ones in ignore
// and, when within is given, all outside it. Which ones they are goes into which.
int changedTiles(const Squares &one, const Squares &other, const QList<QRect> &ignore, const QRect &within = {}, QList<int> *which = nullptr) {
    if (one.size != other.size || one.format != other.format || one.sums.isEmpty()) {
        const int all = one.size.width() * one.size.height() / (tile * tile) + 1;
        for (int i = 0; which && i < all; ++i)
            which->append(i);
        return all;
    }
    int changed = 0;
    qsizetype next = 0;
    for (int top = 0; top < one.size.height(); top += tile) {
        for (int left = 0; left < one.size.width(); left += tile, ++next) {
            if (one.sums[next] == other.sums[next])
                continue;
            const QRect square = QRect(left, top, tile, tile) & QRect({}, one.size);
            if (!within.isEmpty() && !within.intersects(square))
                continue;
            if (std::any_of(ignore.cbegin(), ignore.cend(), [&square](const QRect &box) { return box.intersects(square); }))
                continue;
            ++changed;
            if (which)
                which->append(int(next));
        }
    }
    return changed;
}

// What is in ignore counts as if it weren't there.
QByteArray printOf(const Squares &squares, const QList<QRect> &ignore, const QRect &within) {
    if (squares.sums.isEmpty())
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qsizetype next = 0;
    for (int top = 0; top < squares.size.height(); top += tile)
        for (int left = 0; left < squares.size.width(); left += tile, ++next) {
            const QRect square = QRect(left, top, tile, tile) & QRect({}, squares.size);
            const bool counts = (within.isEmpty() || within.intersects(square))
                && std::none_of(ignore.cbegin(), ignore.cend(), [&square](const QRect &box) { return box.intersects(square); });
            const quint64 sum = counts ? squares.sums[next] : 0;
            hash.addData(QByteArrayView(reinterpret_cast<const char *>(&sum), sizeof sum));
        }
    return hash.result();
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

// The buttons of a dialog are at the bottom of it.
QRect Eyes::closeTo(const QPoint &point) { return {point - QPoint(dialogSize.width() / 2, dialogSize.height() - 60), dialogSize}; }

QByteArray Eyes::encoded(const QImage &picture) { return encode(picture, false); }

bool Eyes::mayBeSmaller(const Observation &seen, Request::Smaller when) {
    // Which row something is in only shows in the picture.
    if (std::any_of(seen.elements.cbegin(), seen.elements.cend(), [](const Element &element) { return element.isSheet(); }))
        return false;
    if (when != Request::Smaller::Listed)
        return when == Request::Smaller::Always;
    QRect over;
    for (const Element &element : seen.elements)
        over |= element.box & seen.window.geometry;
    return seen.complete && !over.isEmpty() && 2 * over.width() >= seen.window.geometry.width() && 2 * over.height() >= seen.window.geometry.height();
}

Eyes::Ringed Eyes::ringed(const Observation &seen, const QPoint &place) {
    constexpr int radius = 30;
    constexpr QSize around(400, 80);
    QImage whole = seen.image.convertToFormat(QImage::Format_RGB32);
    const qreal scale = qreal(whole.width()) / seen.region.width();
    QPainter painter(&whole);
    painter.setRenderHint(QPainter::Antialiasing);
    // On anything from white to black.
    for (const auto &[color, thick] : {std::pair(QColor(Qt::white), 7), std::pair(QColor("#e0218a"), 3)}) {
        painter.setPen(QPen(color, qMax(1.5, thick * scale)));
        painter.drawEllipse(QPointF(place - seen.region.topLeft()) * scale, radius * scale, radius * scale);
    }
    painter.end();
    QRect part(QPoint(), around.boundedTo(seen.region.size()));
    part.moveCenter(place);
    part.moveLeft(qBound(seen.region.left(), part.left(), seen.region.right() + 1 - part.width()));
    part.moveTop(qBound(seen.region.top(), part.top(), seen.region.bottom() + 1 - part.height()));
    const QImage &sharp = seen.full.isNull() ? seen.image : seen.full;
    return {encode(whole, false), encode(sharp.copy(pixels(part, seen.region, sharp.size())), false)};
}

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
    // Of the last picture of each monitor and window, as it came.
    QHash<QString, Squares> before;
    // What moves by itself on each monitor.
    QHash<QString, Stillness::Restless> restless;
    // And where Omargo's own pointer was in it.
    QHash<QString, QRect> ownBefore;
    // What may be seen, as the last request had it: whose windows nobody may, and
    // whether there was more than the window in front.
    QStringList privateApps;
    QString view;
    // Set from the other thread when Omargo quits. Whoever still wants a picture then
    // doesn't get it, however long Hyprland takes over its answers.
    std::atomic<bool> ending{false};

    struct Shot {
        QImage full, image, smaller;
        QByteArray encoded, smallerEncoded;
        bool changed = true;
        QByteArray print;
        QString error;
    };

    // Waits for the effect of a step: first for anything to change, and then
    // for it to stop changing, so that a menu that slides open is seen open.
    void settle(const Monitor &monitor, const Request &request, const std::function<bool()> &hurry) {
        const QList<QRect> ignore = inPicture(notNews(request, monitor), monitor);
        QElapsedTimer clock;
        clock.start();
        Squares last(capture.monitor(monitor.name));
        QList<int> already;
        changedTiles(last, before.value(monitor.name), ignore, {}, &already);
        Stillness stillness(&restless[monitor.name], request.moved, already);
        while (!last.sums.isEmpty() && !hurry()) {
            QThread::msleep(40);
            const Squares next(capture.monitor(monitor.name));
            QList<int> changed;
            changedTiles(next, last, ignore, {}, &changed);
            last = next;
            if (stillness.isStill(changed, int(clock.elapsed())))
                return;
        }
    }

    // What Omargo itself draws there, now and in the picture before.
    QList<QRect> notNews(const Request &request, const Monitor &monitor) const {
        return request.cover + QList<QRect>{request.own, ownBefore.value(monitor.name), request.steps};
    }

    static QList<QRect> inPicture(const QList<QRect> &boxes, const Monitor &monitor) {
        QList<QRect> found;
        for (const QRect &box : boxes)
            if (box.intersects(monitor.geometry))
                found << pixels(box, monitor.geometry, monitor.geometry.size() * monitor.scale);
        return found;
    }

    // Nothing stays of what is gone, of what nobody may see, and of what was seen when
    // something else was allowed.
    void forget(const Request &request, const QList<Monitor> &monitors, const QList<Window> &windows) {
        if (privateApps != request.privateApps || view != request.view)
            before.clear();
        privateApps = request.privateApps;
        view = request.view;
        QSet<QString> there;
        for (const Monitor &monitor : monitors)
            there << monitor.name;
        for (const Window &window : windows)
            if (!Gate::isPrivate(window, privateApps))
                there << window.stableId;
        before.removeIf([&there](QHash<QString, Squares>::iterator one) { return !there.contains(one.key()); });
    }

    Shot take(const Request &request, const Monitor &monitor, const Window &window, const QList<Window> &windows, const QRect &region) {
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
            if (attempt == 5 || ending) {
                shot.full = {};
                shot.error = covered ? Eyes::tr("A private window kept moving, so Omargo didn't look.")
                                     : Eyes::tr("Hyprland wouldn't leave a private window out of the picture, so Omargo didn't look.");
                return shot;
            }
        }
        const QRect within = only || !request.within.intersects(monitor.geometry) ? QRect() : pixels(request.within, monitor.geometry, shot.full.size());
        const Squares squares(shot.full);
        shot.changed = changedTiles(squares, before.value(only ? window.stableId : monitor.name), only ? QList<QRect>() : inPicture(notNews(request, monitor), monitor), within) > 0;
        if (window.isValid())
            shot.print = printOf(squares, only ? QList<QRect>() : inPicture(notNews(request, monitor), monitor), only ? QRect() : pixels(window.geometry & monitor.geometry, monitor.geometry, shot.full.size()));
        before.insert(only ? window.stableId : monitor.name, squares);
        if (!only)
            ownBefore.insert(monitor.name, request.own);
        shot.full = shot.full.convertToFormat(QImage::Format_RGB32);
        if (!only) {
            uncover(&shot.full, whole, request.cover, now);
            mask(&shot.full, whole, now + gone, request.privateApps);
        }
        if (region != whole)
            shot.full = shot.full.copy(pixels(region, whole, shot.full.size()));
        const auto sized = [&shot](int longest) {
            const QSize wanted = shot.full.size().scaled(longest, longest, Qt::KeepAspectRatio);
            return wanted.width() < shot.full.width() ? shot.full.scaled(wanted, Qt::KeepAspectRatio, Qt::SmoothTransformation) : shot.full;
        };
        constexpr int legible = 960;
        const int half = qMin(request.longest, qMax(legible, qMax(region.width(), region.height()) / 2));
        shot.image = sized(request.longest);
        shot.encoded = encode(shot.image, request.lossless);
        if (request.smaller != Request::Smaller::Never) {
            shot.smaller = sized(half);
            shot.smallerEncoded = encode(shot.smaller, request.lossless);
        }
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
        const QRect near = pixels(around(point, cropSize), monitor.geometry, now.size());
        inspection->crop = now.copy(near);
        inspection->at = pixels({point, QSize(1, 1)}, monitor.geometry, now.size()).center() - near.topLeft();
        QRect dialog = closeTo(point) & monitor.geometry;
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
        QImage then = seen.full.copy({old.topLeft() + QPoint(1, 1), size});
        // Generous: a button that lights up under the pointer is the same button.
        qreal most = 26;
        // Nor does it look different for having had Omargo's arrow over it then. That
        // part says nothing, and the rest has to be as alike as ever.
        if (const QRect arrow = pixels(seen.arrow, seen.region, seen.full.size()).translated(-old.topLeft() - QPoint(1, 1)) & then.rect(); !arrow.isEmpty()) {
            QPainter(&then).fillRect(arrow, Qt::black);
            QPainter(&now).fillRect(pixels(seen.arrow, monitor.geometry, now.size()), Qt::black);
            most *= 1 - qreal(arrow.width()) * arrow.height() / (qreal(size.width()) * size.height());
        }
        for (int shift = 0; shift < 9 && !inspection->same; ++shift)
            inspection->same = difference(then, now.copy({current.topLeft() + QPoint(shift % 3, shift / 3), size})) < most;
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
    QString silent; // The window that said nothing, however long it got.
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
    m_camera->ending = true;
    m_camera->capture.stop();
    for (QThread *thread : {&m_cameraThread, &m_treeThread}) {
        thread->quit();
        thread->wait();
    }
}

namespace {

Window inFront(const QList<Window> &windows) {
    const auto front = std::find_if(windows.cbegin(), windows.cend(), [](const Window &window) { return window.onScreen; });
    return front == windows.cend() ? Window() : *front;
}

// The one that was asked for, or else the one with the window in front.
Monitor chosenOf(const QList<Monitor> &monitors, const QString &name, const Window &front) {
    Monitor chosen;
    for (const Monitor &monitor : monitors)
        if (name.isEmpty() ? (front.isValid() ? monitor.id == front.monitor : monitor.focused) : monitor.name == name)
            chosen = monitor;
    return chosen;
}

} // namespace

void Eyes::look(const Request &request, std::function<void(const Observation &, const QString &)> done) {
    const int generation = ++m_generation;
    if (!request.settle) {
        lookNow(request, std::move(done));
        return;
    }
    const QList<Monitor> monitors = m_hyprland->monitors();
    // The same one that the picture is going to be of.
    const Monitor watched = chosenOf(monitors, request.monitor, request.monitor.isEmpty() ? inFront(m_hyprland->windows(monitors)) : Window());
    if (watched.name.isEmpty()) {
        lookNow(request, std::move(done));
        return;
    }
    QMetaObject::invokeMethod(m_camera, [this, request, generation, monitor = watched, done = std::move(done)] {
        m_camera->settle(monitor, request, [this, generation] { return m_generation != generation; });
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
    // Without an answer the picture still shows a menu that is there. The step that comes
    // after it asks again, and does nothing while it isn't known.
    seen->overlay = m_hyprland->overlay().value_or(QString());
    seen->arrow = request.arrow;
    seen->taken = QDateTime::currentDateTimeUtc();
    m_privateApps = request.privateApps;

    seen->window = inFront(seen->windows);
    const Monitor monitor = chosenOf(seen->monitors, request.monitor, seen->window);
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
        // To go by once it is known what the app names.
        QImage smaller;
        QByteArray smallerEncoded;
        Request::Smaller when = Request::Smaller::Never;
    };
    auto halves = std::make_shared<Halves>();
    const auto finish = [seen, halves, done = std::move(done)] {
        if (--halves->left > 0)
            return;
        if (!halves->smaller.isNull() && mayBeSmaller(*seen, halves->when)) {
            seen->larger = std::exchange(seen->encoded, halves->smallerEncoded);
            seen->image = halves->smaller;
        }
        done(halves->error.isEmpty() ? *seen : Observation(), halves->error);
    };

    QMetaObject::invokeMethod(m_camera, [this, request, monitor, seen, halves, finish, window = seen->window, windows = seen->windows,
                                         region = seen->region] {
        m_camera->forget(request, seen->monitors, windows);
        const Camera::Shot shot = m_camera->take(request, monitor, window, windows, region);
        QMetaObject::invokeMethod(this, [shot, request, seen, halves, finish] {
            seen->full = shot.full;
            seen->image = shot.image;
            seen->encoded = shot.encoded;
            seen->mimeType = request.lossless ? "image/png" : "image/jpeg";
            seen->changed = shot.changed;
            seen->print = shot.print;
            halves->error = shot.error;
            halves->smaller = shot.smaller;
            halves->smallerEncoded = shot.smallerEncoded;
            halves->when = request.smaller;
            finish();
        });
    });
    if (hidden || request.bare || !seen->window.isValid()) {
        finish();
        return;
    }
    QMetaObject::invokeMethod(m_tree, [this, seen, finish, window = seen->window, further = request.further] {
        Accessibility::Result result = m_tree->accessibility.read(window, 250, 160, further);
        // An app that has just started is slow the first time, and waiting for its
        // list is quicker than doing without. One that stays silent has had its chance.
        if (result.elements.isEmpty() && !result.note.isEmpty() && !result.broken && m_tree->silent != window.address) {
            result = m_tree->accessibility.read(window, 1000, 160, further);
            m_tree->silent = result.elements.isEmpty() ? window.address : QString();
        }
        QMetaObject::invokeMethod(this, [seen, finish, result] {
            seen->elements = result.elements;
            seen->beyond = result.beyond;
            seen->moreBeyond = result.moreBeyond;
            seen->complete = result.complete;
            seen->tooSlow = result.slow;
            seen->tooMany = result.many;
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
    // A menu of the desktop lies over those of the apps.
    const Window front = !element.isValid() && seen.overlay.isEmpty() && !Gate::isPrivate(seen.window, m_privateApps) ? seen.window : Window();
    if (!window.isValid() && !front.isValid()) {
        finish();
        return;
    }
    QMetaObject::invokeMethod(m_tree, [this, point, element, window, front, inspection, finish] {
        if (front.isValid())
            inspection->menu = m_tree->accessibility.menuAt(point, front);
        const Element found = element.isValid() ? m_tree->accessibility.refresh(element, window)
            : window.isValid()                  ? m_tree->accessibility.at(point, window)
                                                : Element();
        const std::optional<QString> over = element.isValid() && found.isValid() ? m_tree->accessibility.over(found, window) : std::nullopt;
        QMetaObject::invokeMethod(this, [inspection, found, over, finish] {
            inspection->element = found;
            inspection->over = over;
            finish();
        });
    });
}

void Eyes::focused(const Window &window, std::function<void(const Element &, bool)> done, bool patient) {
    QMetaObject::invokeMethod(m_tree, [this, window, patient, done = std::move(done)] {
        Element found;
        // The one with the keyboard comes first, so one is enough.
        const Accessibility::Result now = m_tree->accessibility.read(window, patient ? 1000 : 250, 1);
        for (const Element &element : now.elements)
            if (element.focused)
                found = element;
        QMetaObject::invokeMethod(this, [found, slow = now.slow, done] { done(found, slow); });
    });
}

void Eyes::bring(const Element &element, const Window &window, std::function<void(const Element &)> done) {
    QMetaObject::invokeMethod(m_tree, [this, element, window, done = std::move(done)] {
        const Element now = m_tree->accessibility.bring(element, window);
        QMetaObject::invokeMethod(this, [now, done] { done(now); });
    });
}

void Eyes::enter(const Element &element, const Window &window, std::function<void(const Element &)> done) {
    QMetaObject::invokeMethod(m_tree, [this, element, window, done = std::move(done)] {
        const Element now = m_tree->accessibility.enter(element, window);
        QMetaObject::invokeMethod(this, [now, done] { done(now); });
    });
}

void Eyes::again(const QList<Element> &elements, const Window &window, std::function<void(const QList<Element> &)> done) {
    QMetaObject::invokeMethod(m_tree, [this, elements, window, done = std::move(done)] {
        const QList<Element> now = m_tree->accessibility.again(elements, window);
        QMetaObject::invokeMethod(this, [now, done] { done(now); });
    });
}

void Eyes::names(const Window &window, std::function<void(const QList<Element> &, bool)> done) {
    QMetaObject::invokeMethod(m_tree, [this, window, done = std::move(done)] {
        const Accessibility::Result found = m_tree->accessibility.names(window);
        QMetaObject::invokeMethod(this, [found, done] { done(found.elements, found.complete); });
    });
}
