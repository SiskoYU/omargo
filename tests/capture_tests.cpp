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

namespace {

// Hands out pictures of its one monitor. It speaks Wayland by hand, which for
// this little takes less than the library does: a message is the number of an
// object, the number of the request or event with the length of the whole, and
// the arguments, all in words of four bytes.
class FakeCompositor {
public:
    // What is on the monitor "A".
    const QImage screen;
    // The height it has from right after a picture on; 0 is no change.
    std::atomic<int> growsTo{0};
    // At this many times of being asked whether it is done, it breaks off the
    // connection with an error, right behind a window that came up.
    std::atomic<int> breaksAt{0};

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
                                          "ext_foreign_toplevel_image_capture_source_manager_v1", "ext_foreign_toplevel_list_v1"})
                tell(first, 0, number(++name) + text(interface) + number(4));
        } else if (kind == "wl_registry") {
            // A number, the name of the interface with its length, the version.
            const quint32 id = with.constLast();
            m_objects[id] = reinterpret_cast<const char *>(with.constData() + 2);
            if (m_objects[id] == "wl_output")
                tell(id, 4, text("A"));
        } else if (kind == "ext_image_copy_capture_manager_v1" && request == 0) {
            m_objects[first] = "session";
            describe(first, screen.size());
        } else if (kind == "session" && request == 0) {
            m_objects[first] = "frame";
            m_session = object;
        } else if (kind == "frame" && request == 3) {
            [[maybe_unused]] const ssize_t written = ::pwrite(m_pool, screen.constBits(), size_t(screen.sizeInBytes()), 0);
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
};

QTEST_MAIN(CaptureTests)
#include "capture_tests.moc"
