// Pictures of the desktop, from a pretend compositor that can misbehave.

#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <thread>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "capture.h"
#include "eyes.h"
#include "fakes.h"
#include "hands.h"
#include "waylandinput.h"

namespace {

// Hands out pictures of its one monitor. It speaks Wayland by hand, which for
// this little takes less than the library does: a message is the number of an
// object, the number of the request or event with the length of the whole, and
// the arguments, all in words of four bytes.
class FakeCompositor {
public:
    // What is on the monitor "A".
    // Only to be changed while nobody looks.
    QImage screen;
    // The height it has from right after a picture on; 0 is no change.
    std::atomic<int> growsTo{0};
    // At this many times of being asked whether it is done, it breaks off the
    // connection with an error, right behind a window that came up.
    std::atomic<int> breaksAt{0};
    // A small square on it, at this many pixels from the left; below 0 is none.
    std::atomic<int> spot{-1};
    // The windows there are, by the name that Hyprland gives them. Each looks like the
    // monitor. Only to be changed while nobody is connected.
    QByteArrayList windows;
    // It still takes everything in, but says nothing any more.
    std::atomic<bool> silent{false};
    // It breaks off the connection as soon as a button goes down.
    std::atomic<bool> breaksAtPress{false};
    // What came of the buttons of a virtual pointer.
    QStringList buttons() {
        const QMutexLocker locker(&m_lock);
        return m_buttons;
    }

    explicit FakeCompositor(const QImage &screen) : screen(screen) {
        const QByteArray path = QFile::encodeName(m_directory.filePath("wayland"));
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        qstrncpy(address.sun_path, path.constData(), sizeof address.sun_path);
        m_door = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        ::bind(m_door, reinterpret_cast<sockaddr *>(&address), sizeof address);
        ::listen(m_door, 1);
        qputenv("WAYLAND_DISPLAY", path);
        m_thread = std::thread([this] {
            while ((m_client = ::accept4(m_door, nullptr, nullptr, SOCK_CLOEXEC)) >= 0) {
                serve();
                ::close(m_client);
            }
        });
    }
    // Whoever looked through it has to be gone by then.
    ~FakeCompositor() {
        ::shutdown(m_door, SHUT_RDWR);
        m_thread.join();
        ::close(m_door);
        ::close(m_pool);
        qunsetenv("WAYLAND_DISPLAY");
    }

private:
    static QByteArray number(quint32 value) { return {reinterpret_cast<const char *>(&value), 4}; }
    static QByteArray text(const QByteArray &value) {
        return number(quint32(value.size()) + 1) + value + QByteArray(4 - value.size() % 4, '\0');
    }
    void tell(quint32 object, int event, const QByteArray &arguments = {}) {
        m_answer += number(object) + number(quint32(8 + arguments.size()) << 16 | quint32(event)) + arguments;
    }

    // The memory for a picture comes along with the bytes.
    bool receive(char *into, size_t size) {
        while (size > 0) {
            alignas(cmsghdr) char beside[CMSG_SPACE(4 * sizeof(int))];
            iovec bytes{into, size};
            msghdr message{};
            message.msg_iov = &bytes;
            message.msg_iovlen = 1;
            message.msg_control = beside;
            message.msg_controllen = sizeof beside;
            const ssize_t count = ::recvmsg(m_client, &message, MSG_CMSG_CLOEXEC);
            if (count <= 0)
                return false;
            if (const cmsghdr *found = CMSG_FIRSTHDR(&message)) {
                ::close(m_pool);
                memcpy(&m_pool, CMSG_DATA(found), sizeof m_pool);
            }
            into += count;
            size -= size_t(count);
        }
        return true;
    }

    void serve() {
        m_objects = {{1, "wl_display"}};
        m_asked = 0;
        quint32 head[2];
        while (receive(reinterpret_cast<char *>(head), sizeof head)) {
            QList<quint32> arguments((head[1] >> 16) / 4 - 2);
            if (!receive(reinterpret_cast<char *>(arguments.data()), size_t(arguments.size()) * 4))
                return;
            answer(head[0], int(head[1] & 0xffff), arguments);
            // In one go, so that what belongs together is read together.
            if (!silent)
                ::send(m_client, m_answer.constData(), size_t(m_answer.size()), MSG_NOSIGNAL);
            m_answer.clear();
        }
    }

    void describe(quint32 session, const QSize &size) {
        tell(session, 0, number(quint32(size.width())) + number(quint32(size.height())));
        tell(session, 1, number(1)); // XRGB8888.
        tell(session, 4);
    }

    void answer(quint32 object, int request, const QList<quint32> &with) {
        const quint32 first = with.value(0);
        const QByteArray kind = m_objects.value(object);
        if (kind == "wl_display" && request == 0) {
            if (++m_asked == breaksAt) {
                tell(m_objects.key("ext_foreign_toplevel_list_v1"), 0, number(0xff000000));
                tell(1, 0, number(1) + number(0) + text("Not today"));
                return;
            }
            tell(first, 0, number(0));
            tell(1, 1, number(first));
        } else if (kind == "wl_display") {
            m_objects[first] = "wl_registry";
            quint32 name = 0;
            for (const char *interface : {"wl_shm", "wl_output", "ext_image_copy_capture_manager_v1", "ext_output_image_capture_source_manager_v1",
                                          "ext_foreign_toplevel_image_capture_source_manager_v1", "ext_foreign_toplevel_list_v1", "wl_output",
                                          "wl_seat", "zwlr_virtual_pointer_manager_v1", "zwp_virtual_keyboard_manager_v1"})
                tell(first, 0, number(++name) + text(interface) + number(4));
        } else if (kind == "wl_registry") {
            // A number, the name of the interface with its length, the version.
            const quint32 id = with.constLast();
            m_objects[id] = reinterpret_cast<const char *>(with.constData() + 2);
            if (m_objects[id] == "wl_output")
                tell(id, 4, text(first == 2 ? "A" : "B"));
            else if (m_objects[id] == "ext_foreign_toplevel_list_v1")
                for (quint32 i = 0; i < quint32(windows.size()); ++i) {
                    tell(id, 0, number(0xff000000 + i));
                    tell(0xff000000 + i, 4, text(windows[i]));
                }
        } else if (kind == "zwlr_virtual_pointer_manager_v1" && request == 0) {
            m_objects[with.value(1)] = "pointer";
        } else if (kind == "pointer" && request == 2) {
            const QMutexLocker locker(&m_lock);
            m_buttons << QString("%1 %2").arg(with.value(1) == 0x110 ? "left" : "other", with.value(2) ? "down" : "up");
            if (with.value(2) && breaksAtPress)
                ::shutdown(m_client, SHUT_RDWR);
        } else if (kind == "ext_image_copy_capture_manager_v1" && request == 0) {
            m_objects[first] = "session";
            describe(first, screen.size());
        } else if (kind == "session" && request == 0) {
            m_objects[first] = "frame";
            m_session = object;
        } else if (kind == "frame" && request == 3) {
            QImage now = screen;
            if (spot >= 0)
                QPainter(&now).fillRect(spot, 200, 20, 20, Qt::red);
            [[maybe_unused]] const ssize_t written = ::pwrite(m_pool, now.constBits(), size_t(now.sizeInBytes()), 0);
            tell(object, 3);
            if (growsTo)
                describe(m_session, {screen.width(), growsTo});
        }
    }

    QTemporaryDir m_directory;
    int m_door = -1, m_client = -1, m_pool = -1;
    int m_asked = 0;
    quint32 m_session = 0;
    QHash<quint32, QByteArray> m_objects;
    QByteArray m_answer;
    QMutex m_lock;
    QStringList m_buttons;
    std::thread m_thread;
};

QImage plain(const QSize &size, const QColor &colour) {
    QImage picture(size, QImage::Format_RGB32);
    picture.fill(colour);
    return picture;
}

// One answer of the eyes, or what they say is wrong.
Observation lookNow(Eyes &eyes, const Eyes::Request &request, QString *error = nullptr) {
    Observation seen;
    bool answered = false;
    eyes.look(request, [&](const Observation &observation, const QString &why) {
        seen = observation;
        if (error)
            *error = why;
        answered = true;
    });
    return QTest::qWaitFor([&] { return answered; }) ? seen : Observation();
}

Eyes::Inspection inspectNow(Eyes &eyes, const Observation &seen, const QPoint &point) {
    Eyes::Inspection found;
    bool answered = false;
    eyes.inspect(seen, point, {}, {}, {}, [&](const Eyes::Inspection &inspection) {
        found = inspection;
        answered = true;
    });
    return QTest::qWaitFor([&] { return answered; }) ? found : Eyes::Inspection();
}

} // namespace

class CaptureTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        // Whatever is looked at, it is never the real desktop.
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/omargo-test");
    }

    void aWindowThatGrowsKeepsItsPicture() {
        const QImage screen = plain({10, 10}, Qt::darkCyan);
        FakeCompositor compositor(screen);
        compositor.growsTo = 20;
        Capture capture;
        for (int time = 0; time < 2; ++time) {
            const QImage picture = capture.monitor("A");
            QVERIFY2(!picture.isNull(), qPrintable(capture.error()));
            QCOMPARE(picture.size(), screen.size());
            QCOMPARE(picture.convertToFormat(QImage::Format_RGB32), screen);
        }
    }

    void aBrokenConnectionIsMadeAgain() {
        const QImage screen = plain({10, 10}, Qt::white);
        FakeCompositor compositor(screen);
        // The second time is the last before the picture itself.
        compositor.breaksAt = 2;
        Capture capture;
        // Going round for ever ends the whole program.
        ::alarm(20);
        QVERIFY(capture.monitor("A").isNull());
        ::alarm(0);
        QVERIFY(!capture.error().isEmpty());
        compositor.breaksAt = 0;
        QCOMPARE(capture.monitor("A").size(), screen.size());
    }

    void aPrivateWindowThatCameUpSinceIsLeftOut() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        request.privateApps = QStringList{"vault"};
        const Observation seen = lookNow(eyes, request);
        QVERIFY(seen.isValid());
        const QPoint point(1200, 700);
        const Eyes::Inspection before = inspectNow(eyes, seen, point);
        QVERIFY(before.same);
        QCOMPARE(before.crop.pixelColor(before.crop.rect().center()), QColor(Qt::white));

        desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[1210,690],"size":[100,60],
            "workspace":{"name":"1"},"monitor":0,"class":"vault","title":"Keys","floating":true,"fullscreen":0,"focusHistoryID":3})");
        const Eyes::Inspection after = inspectNow(eyes, seen, point);
        QCOMPARE(after.crop.pixelColor(after.crop.rect().center() + QPoint(50, 10)), QColor(Qt::black));
        // Nor without knowing which windows there are.
        desktop.answer("j/clients", "");
        QVERIFY(inspectNow(eyes, seen, point).crop.isNull());
    }

    // Half of it, and no smaller than text can be read at.
    void aSmallerPictureToReadOnly() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        request.longest = 1280;
        QCOMPARE(lookNow(eyes, request).image.width(), 1280);
        // This app names nothing, so there all has to be found by sight.
        request.smaller = Eyes::Request::Smaller::Listed;
        QCOMPARE(lookNow(eyes, request).image.width(), 1280);
        request.smaller = Eyes::Request::Smaller::Always;
        const Observation seen = lookNow(eyes, request);
        QCOMPARE(seen.image.width(), qMax(960, seen.region.width() / 2));
        QVERIFY(seen.image.width() < 1280);
        QCOMPARE(QImage::fromData(seen.encoded).width(), seen.image.width());
        QCOMPARE(QImage::fromData(seen.forOthers()).width(), 1280);
        // A closer look stays as sharp as it is.
        request.area = QRect(seen.region.topLeft() + QPoint(100, 100), QSize(400, 200));
        const Observation closer = lookNow(eyes, request);
        QCOMPARE(closer.image.size(), closer.full.size());
        // Never more than was asked for.
        request.area = {};
        request.longest = 700;
        QCOMPARE(lookNow(eyes, request).image.width(), 700);
    }

    void knowsWhetherAllIsListed() {
        constexpr auto Listed = Eyes::Request::Smaller::Listed, Always = Eyes::Request::Smaller::Always;
        Observation seen;
        seen.window.geometry = QRect(100, 100, 1000, 800);
        seen.complete = true;
        QVERIFY(!Eyes::mayBeSmaller(seen, Listed));
        Element close, save;
        close.box = QRect(1060, 105, 30, 30);
        save.box = QRect(120, 105, 60, 30);
        seen.elements = {close, save};
        QVERIFY(!Eyes::mayBeSmaller(seen, Listed)); // Only the bar at the top.
        Element name;
        name.box = QRect(200, 600, 300, 40);
        seen.elements << name;
        QVERIFY(Eyes::mayBeSmaller(seen, Listed));
        Element sheet;
        sheet.role = "spreadsheet";
        sheet.box = QRect(100, 200, 1000, 600);
        seen.elements << sheet;
        QVERIFY(!Eyes::mayBeSmaller(seen, Listed) && !Eyes::mayBeSmaller(seen, Always));
        seen.elements.removeLast();
        seen.complete = false;
        QVERIFY(!Eyes::mayBeSmaller(seen, Listed) && Eyes::mayBeSmaller(seen, Always));
    }

    void aRingAroundOnePlace() {
        Observation seen;
        seen.region = QRect(100, 50, 2000, 1000);
        seen.full = plain({2000, 1000}, Qt::white);
        QPainter(&seen.full).fillRect(895, 445, 10, 10, Qt::black);
        seen.image = seen.full.scaled(1000, 500);
        const Eyes::Ringed ringed = Eyes::ringed(seen, {1000, 500});
        const QImage whole = QImage::fromData(ringed.whole), close = QImage::fromData(ringed.close);
        QCOMPARE(whole.size(), seen.image.size());
        QVERIFY(whole.pixelColor(450 + 15, 225).green() < 120 && whole.pixelColor(450 + 15, 225).red() > 170);
        QVERIFY(whole.pixelColor(450 + 40, 225).green() > 240);
        // What it is about, from close by and with nothing over it.
        QCOMPARE(close.size(), QSize(400, 80));
        QVERIFY(close.pixelColor(200, 40).lightness() < 60 && close.pixelColor(230, 40).lightness() > 240);
        // In a corner as well.
        QCOMPARE(QImage::fromData(Eyes::ringed(seen, seen.region.bottomRight()).close).size(), QSize(400, 80));
    }

    // A window that closes fades out, and is on no list by then.
    void aPrivateWindowThatHasJustClosedIsLeftOut() {
        QImage screen = plain({2000, 1000}, Qt::white);
        QPainter(&screen).fillRect(1210, 190, 100, 60, Qt::red);
        FakeCompositor compositor(screen);
        FakeHyprland desktop;
        const QByteArray without = desktop.answers["j/clients"];
        const auto open = [&] {
            desktop.addWindow(R"({"address":"0x4","stableId":"d","pid":14,"mapped":true,"hidden":false,"at":[1210,690],"size":[100,60],
                "workspace":{"name":"1"},"monitor":0,"class":"vault","title":"Keys","floating":true,"fullscreen":0,"focusHistoryID":3})");
        };
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        request.privateApps = QStringList{"vault"};
        open();
        {
            const QMutexLocker locker(&desktop.lock);
            desktop.afterwards = without;
        }
        const Observation seen = lookNow(eyes, request);
        QVERIFY(seen.isValid());
        QVERIFY(desktop.afterwards.isEmpty());
        QCOMPARE(seen.full.pixelColor(1250, 220), QColor(Qt::black));
        // Before a click as well.
        desktop.answer("j/clients", without);
        open();
        const Observation again = lookNow(eyes, request);
        QCOMPARE(again.windows.size(), 4);
        desktop.answer("j/clients", without);
        const QImage crop = inspectNow(eyes, again, QPoint(1200, 700)).crop;
        QCOMPARE(crop.pixelColor(crop.rect().center() + QPoint(50, 10)), QColor(Qt::black));
    }

    void withoutACurtainThereIsNoPicture() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        request.privateApps = QStringList{"music"};
        QVERIFY(lookNow(eyes, request).isValid());
        // From now on Hyprland refuses to leave it out, however it is asked.
        for (const QByteArray &asked : desktop.evaluated()) {
            if (!asked.contains("no_screen_share"))
                continue;
            desktop.answer(asked, "no such rule");
            desktop.answer("/eval omargo_private = nil " + asked.mid(6), "no such rule");
        }
        QString error;
        QVERIFY(!lookNow(eyes, request, &error).isValid());
        QVERIFY2(error.contains("private window"), qPrintable(error));
        // Which only matters when there is one.
        request.privateApps.clear();
        QVERIFY(lookNow(eyes, request).isValid());
    }

    // The window in front is on A, and the user is on B.
    void itWaitsForTheMonitorThatItLooksAt() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        QByteArray monitors = desktop.answers["j/monitors"];
        monitors.replace("\"focused\":true", "\"focused\":never").replace("\"focused\":false", "\"focused\":true").replace("never", "false");
        desktop.answer("j/monitors", monitors);
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        QVERIFY(lookNow(eyes, request).isValid());
        // Nothing changes there, so it takes a while before that is certain.
        request.settle = true;
        QElapsedTimer clock;
        clock.start();
        const Observation seen = lookNow(eyes, request);
        QCOMPARE(seen.region, QRect(0, 500, 2000, 1000));
        QVERIFY2(clock.elapsed() >= 300, qPrintable(QString::number(clock.elapsed())));
        // Unless it is known that something did, and then it only has to be still.
        request.moved = true;
        clock.restart();
        QVERIFY(lookNow(eyes, request).isValid());
        QVERIFY2(clock.elapsed() < 300, qPrintable(QString::number(clock.elapsed())));
    }

    // To see what is different there has to be something to compare with, and that isn't
    // to be a picture of every window and monitor there is.
    void whatItComparesWithIsSmall() {
        const QSize size(2560, 1440);
        FakeCompositor compositor(plain(size, Qt::white));
        for (int i = 0; i < 10; ++i)
            compositor.windows << "w" + QByteArray::number(i);
        FakeHyprland desktop;
        desktop.answer("j/monitors", R"([{"id":0,"name":"A","width":2560,"height":1440,"x":0,"y":0,"scale":1,"focused":true,"activeWorkspace":{"name":"1"},"specialWorkspace":{"name":""}},
            {"id":1,"name":"B","width":2560,"height":1440,"x":2560,"y":0,"scale":1,"focused":false,"activeWorkspace":{"name":"5"},"specialWorkspace":{"name":""}}])");
        const auto inFront = [&](int front) {
            QByteArrayList windows;
            for (int i = 0; i < 10; ++i)
                windows << QString(R"({"address":"0x%1","stableId":"w%1","pid":%2,"mapped":true,"hidden":false,"at":[0,0],"size":[2560,1440],"workspace":{"name":"1"},"monitor":0,
                    "class":"editor","title":"Notes","fullscreen":0,"focusHistoryID":%3,"visible":%4})").arg(i).arg(i + 20).arg((i - front + 10) % 10).arg(i == front ? "true" : "false").toUtf8();
            desktop.answer("j/clients", "[" + windows.join(',') + "]");
        };
        // In megabytes.
        const auto inUse = [] {
            QFile file("/proc/self/statm");
            return file.open(QIODevice::ReadOnly) ? file.readAll().split(' ').value(1).toLongLong() * ::sysconf(_SC_PAGESIZE) / 1e6 : 0;
        };
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        const auto look = [&](const QString &monitor, int window) {
            Eyes::Request request;
            request.view = window < 0 ? "screen" : "window";
            request.monitor = monitor;
            inFront(qMax(0, window));
            QString error;
            const Observation seen = lookNow(eyes, request, &error);
            QVERIFY2(seen.isValid() && seen.full.size() == size, qPrintable(error));
        };
        // What it takes to look at all is there after the first few times.
        for (int i = 0; i < 3; ++i)
            look("A", -1);
        const double first = inUse();
        double most = 0;
        const auto measure = [&](const QString &monitor, int window) {
            look(monitor, window);
            most = qMax(most, inUse() - first);
        };
        measure("B", -1);
        for (int i = 0; i < 10; ++i)
            measure({}, i);
        qInfo("Kept for two monitors and ten windows: %.1f MB at most", most);
        // One picture is 15.
        QVERIFY2(most < 40, qPrintable(QString::number(most)));
    }

    // And nothing at all stays of what is gone, private, or seen when something else was
    // allowed. There is nothing to compare with then, so it counts as different.
    void whatItMayNotKeepIsForgotten() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        compositor.windows = {"a", "b"};
        FakeHyprland desktop;
        const QByteArray windows = desktop.answers["j/clients"];
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        const auto changes = [&] {
            QString error;
            const Observation seen = lookNow(eyes, request, &error);
            [&] { QVERIFY2(seen.isValid(), qPrintable(error)); }();
            return seen.changed;
        };
        QVERIFY(changes());
        QVERIFY(!changes());
        // Another app is private now, and then not any more.
        request.privateApps = QStringList{"vault"};
        QVERIFY(changes());
        QVERIFY(!changes());
        // Only the window in front from now on, which is the browser.
        request.view = "window";
        QVERIFY(changes());
        QVERIFY(!changes());
        // The one behind it, and back.
        desktop.bringForward("0x1");
        QVERIFY(changes());
        desktop.bringForward("0x2");
        QVERIFY(!changes());
        // It closes, and another gets its name.
        QJsonArray without = QJsonDocument::fromJson(windows).array();
        without.removeAt(1);
        desktop.answer("j/clients", QJsonDocument(without).toJson());
        desktop.bringForward("0x1");
        changes();
        desktop.answer("j/clients", windows);
        QVERIFY(changes());
    }

    // A compositor that hangs takes everything in and never answers. Omargo can still be
    // quit then, also in the middle of a look.
    void itCanBeStoppedWhileNothingAnswers() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        QElapsedTimer clock;
        // Going on for ever ends the whole program.
        ::alarm(30);
        for (const int after : {0, 100}) {
            compositor.silent = false;
            auto eyes = std::make_unique<Eyes>(&hyprland);
            QVERIFY(lookNow(*eyes, {}).isValid());
            compositor.silent = true;
            eyes->look({}, [](const Observation &, const QString &) {});
            QTest::qWait(after);
            clock.start();
            eyes.reset();
            QVERIFY2(clock.elapsed() < 1000, qPrintable(QString::number(clock.elapsed())));
        }
        ::alarm(0);
        // Whoever does wait for it hears that there is no picture.
        Capture capture;
        clock.start();
        ::alarm(30);
        QVERIFY(capture.monitor("A").isNull());
        ::alarm(0);
        QVERIFY(!capture.error().isEmpty());
        QVERIFY2(clock.elapsed() < 5000, qPrintable(QString::number(clock.elapsed())));
        compositor.silent = false;
        QCOMPARE(capture.monitor("A").size(), QSize(2000, 1000));
    }

    void theHandsCanBeStoppedWhileNothingAnswers() {
        FakeCompositor compositor(plain({10, 10}, Qt::white));
        FakeHyprland desktop;
        {
            WaylandInput input;
            QVERIFY2(input.ready(), qPrintable(input.error()));
            compositor.silent = true;
            // Going on for ever ends the whole program.
            ::alarm(30);
            input.button(Input::Left, true);
            QCOMPARE(input.error(), QString("The compositor doesn't answer."));
        }
        auto hands = std::make_unique<Hands>([] { return std::make_unique<WaylandInput>(); }, desktop.directory.path());
        Hands::Step step;
        step.action.type = Action::Click;
        hands->perform(step);
        QTest::qWait(100);
        QElapsedTimer clock;
        clock.start();
        hands.reset();
        ::alarm(0);
        QVERIFY2(clock.elapsed() < 4000, qPrintable(QString::number(clock.elapsed())));
    }

    // An app that got a button down would keep dragging for ever: nobody else lets go of
    // it when the connection that it came through is gone.
    void aButtonIsLetGoOfAfterABreak() {
        FakeCompositor compositor(plain({10, 10}, Qt::white));
        WaylandInput input;
        QVERIFY2(input.ready(), qPrintable(input.error()));
        compositor.breaksAtPress = true;
        input.button(Input::Left, true);
        QVERIFY(!input.error().isEmpty());
        // Nothing gets through any more, and nothing is done again by itself.
        input.button(Input::Left, false);
        input.moveTo({5, 5}, {0, 0, 10, 10});
        QCOMPARE(compositor.buttons(), QStringList({"left down"}));
        QVERIFY2(input.ready(), qPrintable(input.error()));
        QVERIFY(input.error().isEmpty());
        QCOMPARE(compositor.buttons(), QStringList({"left down", "left up"}));
        input.releaseAll();
        QVERIFY(input.connected());
        QCOMPARE(compositor.buttons().size(), 2);
    }

    void itsOwnPointerIsNoChange() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        const auto changes = [&](int spot, const QRect &own, const QRect &within = {}) {
            compositor.spot = spot;
            request.own = own;
            request.within = within;
            return lookNow(eyes, request).changed;
        };
        const auto around = [](int spot) { return QRect(spot - 5, 695, 30, 30); };
        QVERIFY(changes(300, around(300)));
        QVERIFY(!changes(300, around(300)));
        // Neither where it is now nor where it was.
        QVERIFY(!changes(900, around(900)));
        QVERIFY(!changes(-1, {}));
        // Something else is one, unless it is outside what this is about.
        QVERIFY(changes(300, around(900)));
        QVERIFY(!changes(900, {}, QRect(1500, 500, 500, 1000)));
        QVERIFY(changes(300, {}, QRect(0, 500, 800, 1000)));
    }

    void itsOwnArrowIsNoOtherButton() {
        const auto with = [](const QRect &something) {
            QImage picture = plain({2000, 1000}, Qt::white);
            QPainter(&picture).fillRect(something, Qt::black);
            return picture;
        };
        // On a monitor that is 500 down in the layout.
        FakeCompositor compositor(with(QRect(900, 200, 34, 35)));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        const QPoint point(905, 705);
        const Observation unknown = lookNow(eyes, request);
        request.arrow = QRect(896, 696, 44, 44);
        const Observation seen = lookNow(eyes, request);
        QVERIFY(seen.isValid());
        // It has gone from there since then.
        compositor.screen = with({});
        QVERIFY(!inspectNow(eyes, unknown, point).same);
        QVERIFY(inspectNow(eyes, seen, point).same);
        // What is next to it counts as much as ever.
        compositor.screen = with(QRect(857, 181, 16, 48));
        QVERIFY(!inspectNow(eyes, seen, point).same);
    }

    void aDialogKnowsHowSharpItIs() {
        FakeCompositor compositor(plain({1800, 900}, Qt::white));
        FakeHyprland desktop;
        desktop.answer("j/monitors", R"([{"id":0,"name":"A","width":1800,"height":900,"x":0,"y":0,"scale":1.5,"focused":true}])");
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        const Observation seen = lookNow(eyes, {});
        QVERIFY(seen.isValid());
        const QImage dialog = inspectNow(eyes, seen, QPoint(600, 450)).dialog;
        QCOMPARE(dialog.size(), QSize(1500, 600));
        QCOMPARE(dialog.deviceIndependentSize(), QSizeF(1000, 400));
    }

    // Nor is what changes in Omargo's own window with the steps, which it does after
    // each of them.
    void itsOwnStepsAreNoChange() {
        FakeCompositor compositor(plain({2000, 1000}, Qt::white));
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Eyes eyes(&hyprland);
        Eyes::Request request;
        request.steps = QRect(1400, 500, 600, 1000);
        QVERIFY(lookNow(eyes, request).changed);
        compositor.spot = 1500;
        QVERIFY(!lookNow(eyes, request).changed);
        compositor.spot = 300;
        QVERIFY(lookNow(eyes, request).changed);
    }
};

QTEST_MAIN(CaptureTests)
#include "capture_tests.moc"
