#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QLocalServer>
#include <QMap>
#include <QMutex>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <functional>
#include <memory>

#include <csignal>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "accessibility.h"

// A reference to an object, and one object of a cache, as they go over the bus.
struct Pointer {
    QString bus;
    QDBusObjectPath path;
};
struct CacheItem {
    Pointer self, app, parent;
    int index = 0, children = 0;
    QStringList interfaces;
    QString name;
    uint role = 0;
    QString description;
    QList<uint> states;
};
Q_DECLARE_METATYPE(Pointer)
Q_DECLARE_METATYPE(CacheItem)

QDBusArgument &operator<<(QDBusArgument &argument, const Pointer &pointer) {
    argument.beginStructure();
    argument << pointer.bus << pointer.path;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, Pointer &pointer) {
    argument.beginStructure();
    argument >> pointer.bus >> pointer.path;
    argument.endStructure();
    return argument;
}
QDBusArgument &operator<<(QDBusArgument &argument, const CacheItem &item) {
    argument.beginStructure();
    argument << item.self << item.app << item.parent << item.index << item.children << item.interfaces << item.name << item.role
             << item.description << item.states;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, CacheItem &item) {
    argument.beginStructure();
    argument >> item.self >> item.app >> item.parent >> item.index >> item.children >> item.interfaces >> item.name >> item.role
        >> item.description >> item.states;
    argument.endStructure();
    return argument;
}

namespace {

constexpr quint64 active = 1ull << 1, checked = 1ull << 4, editable = 1ull << 7, expandable = 1ull << 9, expanded = 1ull << 10,
                  focusable = 1ull << 11, focused = 1ull << 12, selected = 1ull << 23, sensitive = 1ull << 24,
                  showing = 1ull << 25, visible = 1ull << 30;
constexpr quint64 usual = sensitive | showing | visible;

enum { CheckBox = 7, ColumnHeader = 10, ComboBox = 11, Dialog = 16, Frame = 23, Label = 29, List = 31, ListItem = 32, Menu = 33, MenuItem = 35,
       PageTab = 37, Panel = 39, Password = 40, Button = 43, ScrollPane = 49, Slider = 51, Table = 55, TableCell = 56, Text = 61,
       Entry = 79, Heading = 83, Section = 85, Link = 88, TableRow = 90, DocumentWeb = 95, Static = 116 };

struct Object {
    int role = Panel;
    QString name;
    QRect box;
    quint64 states = usual;
    QStringList children = {};
    QString text = {};
    QString description = {};
    QMap<QString, QString> attributes = {};
    double value = 0;
    // A long list makes its rows up when they are asked for.
    int rows = 0;
    int scrolledTo = 0;
};

// Answers for one app on the accessibility bus, from a thread of its own like a
// real app would, since the reader blocks the one it is called on.
class FakeApp : public QDBusVirtualObject {
public:
    explicit FakeApp(const QString &address) : m_address(address) {
        static int count = 0;
        m_name = QString("fake-%1").arg(++count);
        moveToThread(&m_thread);
        m_thread.start();
        run([this] {
            QDBusConnection bus = QDBusConnection::connectToBus(m_address, m_name);
            bus.registerVirtualObject("/", this, QDBusConnection::SubPath);
            unique = bus.baseService();
        });
    }
    ~FakeApp() override {
        run([this] {
            // Leaving a bus goes on in a thread of Qt's own, which must not come across this object any more.
            QDBusConnection(m_name).unregisterObject("/", QDBusConnection::UnregisterTree);
            QDBusConnection::disconnectFromBus(m_name);
            // An object has to be let go of by its own thread.
            moveToThread(nullptr);
        });
        m_thread.quit();
        m_thread.wait();
    }

    void run(const std::function<void()> &work) { QMetaObject::invokeMethod(this, work, Qt::BlockingQueuedConnection); }
    bool own(const QString &service) {
        bool done = false;
        run([&] { done = QDBusConnection(m_name).registerService(service); });
        return done;
    }

    // Puts an object under another one, and gives back its path.
    QString add(const QString &parent, const Object &object) {
        const QString path = QString("/fake/%1").arg(m_next++);
        run([&] {
            objects[path] = object;
            objects[parent].children << path;
        });
        return path;
    }
    void change(const QString &path, const std::function<void(Object &)> &edit) {
        run([&] { edit(objects[path]); });
    }
    void forget(const QString &path) {
        run([&] { objects.remove(path); });
    }
    // How often something was asked, of one object or of all.
    int asked(const QString &what, const QString &path = {}) {
        int times = 0;
        run([&] {
            for (const auto &[object, question] : std::as_const(questions))
                times += question == what && (path.isEmpty() || object == path);
        });
        return times;
    }
    int questionsAbout(const QString &path) {
        int times = 0;
        run([&] {
            for (const auto &question : std::as_const(questions))
                times += question.first == path;
        });
        return times;
    }
    int total() {
        int times = 0;
        run([&] { times = int(questions.size()); });
        return times;
    }
    void forgetQuestions() {
        run([&] { questions.clear(); });
    }

    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &bus) override {
        const bool property = message.interface() == "org.freedesktop.DBus.Properties";
        const QString question = property ? message.member() + ' ' + message.arguments().value(1).toString() : message.member();
        questions << qMakePair(message.path(), question);
        if (answersLeft == 0)
            return true;
        if (answersLeft > 0)
            --answersLeft;
        if (delay)
            QThread::msleep(delay);
        const QVariant answer = this->answer(message, question);
        // Then QtDBus answers for it, as it does in a real Qt app.
        if (refused.contains(question) && refused[question].isEmpty())
            return false;
        if (refused.contains(question))
            bus.send(message.createErrorReply(refused[question], "Not today"));
        else if (answer.isValid())
            bus.send(message.createReply(answer));
        else
            bus.send(message.createErrorReply("org.freedesktop.DBus.Error.UnknownMethod", "No such thing here"));
        return true;
    }

    QString unique;
    QHash<QString, Object> objects;
    QList<QPair<QString, QString>> questions;
    QString toolkit = "Fake";
    bool hasCache = false;
    // From here on it says nothing more; -1 is never.
    int answersLeft = -1;
    int delay = 0;
    // Questions it answers with an error, and which one.
    QHash<QString, QString> refused;
    // What another program draws in an object of this one.
    QHash<QString, QList<Pointer>> embedded;
    // What GetAccessibleAtPoint says, in turn; the last one stays.
    QStringList hits;

private:
    static constexpr int rowHeight = 20;

    QVariant pointer(const QString &path) const {
        return QVariant::fromValue(Pointer{unique, QDBusObjectPath(path.isEmpty() ? "/org/a11y/atspi/null" : path)});
    }
    static QList<uint> words(quint64 states) { return {uint(states), uint(states >> 32)}; }
    static QVariant wrapped(const QVariant &value) { return QVariant::fromValue(QDBusVariant(value)); }
    QString parentOf(const QString &path) const {
        for (auto it = objects.cbegin(); it != objects.cend(); ++it)
            if (it->children.contains(path))
                return it.key();
        return {};
    }

    QVariant answer(const QDBusMessage &message, const QString &question) {
        QString path = message.path();
        if (path == "/org/a11y/atspi/cache")
            return hasCache ? cache() : QVariant();
        Object object;
        if (path.contains("/row/")) {
            const QString list = path.section("/row/", 0, 0);
            const int row = path.section('/', -1).toInt();
            object.role = ListItem;
            object.name = QString("Row %1").arg(row + 1);
            object.box = QRect(objects[list].box.x(), objects[list].box.y() + (row - objects[list].scrolledTo) * rowHeight, 200, rowHeight);
        } else if (objects.contains(path)) {
            object = objects[path];
        } else {
            return {};
        }
        if (question == "GetRole")
            return uint(object.role);
        if (question == "GetState")
            return QVariant::fromValue(words(object.states));
        if (question == "GetExtents")
            return object.box;
        if (question == "GetAttributes")
            return QVariant::fromValue(object.attributes);
        if (question == "GetText")
            return object.text.isNull() ? QVariant() : object.text.mid(0, message.arguments().value(1).toInt());
        if (question == "GetChildAtIndex")
            return pointer(object.rows ? QString("%1/row/%2").arg(path).arg(message.arguments().value(0).toInt()) : QString());
        if (question == "GetAccessibleAtPoint")
            return hits.isEmpty() ? QVariant() : pointer(hits.size() > 1 ? hits.takeFirst() : hits.constFirst());
        if (question == "GetChildren") {
            QList<Pointer> children;
            for (const QString &child : std::as_const(object.children))
                children << Pointer{unique, QDBusObjectPath(child)};
            return QVariant::fromValue(children + embedded.value(path));
        }
        if (question == "Get Name")
            return wrapped(object.name);
        if (question == "Get Description")
            return wrapped(object.description);
        if (question == "Get ChildCount")
            return wrapped(object.rows ? object.rows : int(object.children.size()));
        if (question == "Get Parent")
            return wrapped(pointer(parentOf(path)));
        if (question == "Get CurrentValue")
            return wrapped(object.value);
        if (question == "Get ToolkitName")
            return wrapped(toolkit);
        return {};
    }

    QVariant cache() const {
        QList<CacheItem> items;
        for (auto it = objects.cbegin(); it != objects.cend(); ++it) {
            const QString parent = parentOf(it.key());
            items << CacheItem{{unique, QDBusObjectPath(it.key())}, {unique, QDBusObjectPath("/org/a11y/atspi/accessible/root")},
                               {unique, QDBusObjectPath(parent.isEmpty() ? "/org/a11y/atspi/null" : parent)},
                               parent.isEmpty() ? -1 : int(objects[parent].children.indexOf(it.key())), int(it->children.size() + embedded.value(it.key()).size()), {},
                               it->name, uint(it->role), it->description, words(it->states)};
        }
        return QVariant::fromValue(items);
    }

    QString m_address, m_name;
    int m_next = 1;
    QThread m_thread;
};

// org.a11y.Bus on the session bus: where the accessibility bus is, and whether it is switched on.
class FakeStatus : public QDBusVirtualObject {
public:
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &bus) override {
        const QMutexLocker locker(&mutex);
        if (message.member() == "GetAddress") {
            ++lookups;
            bus.send(message.createReply(address));
        } else if (message.member() == "Get") {
            bus.send(message.createReply(QVariant::fromValue(QDBusVariant(enabled))));
        } else if (message.member() == "Set") {
            ++switches;
            enabled = message.arguments().value(2).value<QDBusVariant>().variant().toBool();
            bus.send(message.createReply());
        }
        return true;
    }

    QMutex mutex;
    QString address;
    bool enabled = false;
    int switches = 0, lookups = 0;
};

const QString root = "/org/a11y/atspi/accessible/root";

// The only systemctl there is to find while this exists, so the real one never
// gets to restart anything.
class PretendRestart {
public:
    explicit PretendRestart(const QByteArray &script) {
        qputenv("PATH", m_directory.path().toUtf8());
        QFile file(m_directory.filePath("systemctl"));
        if (!file.open(QIODevice::WriteOnly))
            return;
        file.write("#!/bin/sh\n" + script + '\n');
        file.close();
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    ~PretendRestart() { qputenv("PATH", m_path); }

private:
    QTemporaryDir m_directory;
    QByteArray m_path = qgetenv("PATH");
};

} // namespace

class AccessibilityTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void readsWhatIsOnShow();
    void keepsPasswordsToItself();
    void knowsAPasswordInEveryLanguage();
    void readsNoFieldThatWontSayWhatItIs_data();
    void readsNoFieldThatWontSayWhatItIs();
    void readsWhatOnlyLooksLikeAPassword();
    void saysWhenItLeftSomethingOut();
    void skipsWhatIsHidden();
    void dropsRepeats();
    void namesRowsByTheirContents();
    void readsALongListByItsVisiblePart();
    void screensAContainerWithManyChildren();
    void usesACacheWhenThereIsOne();
    void asksAnotherProgramAboutItsOwnPart();
    void keepsWhatMattersWithinTheLimit();
    void cleansLabels();
    void anErrorIsNoValue();
    void stopsAtTheBudget_data();
    void stopsAtTheBudget();
    void findsTheRightWindow();
    void survivesAnAppStartingOver();
    void placesWindows_data();
    void placesWindows();
    void correctsPagesCountedTwice();
    void addsThePaddingGtk4LeavesOut();
    void goesByTheToolkitOfTheWindowItself();
    void refreshes();
    void looksAtAPoint();
    void looksAgainWhenTheAnswerWasAGuess();
    void looksUnderAPointWithoutAHitTest();
    void switchesAccessibilityOn_data();
    void switchesAccessibilityOn();
    void saysWhenTheBusIsBroken_data();
    void saysWhenTheBusIsBroken();
    void repairs();
    void forgetsPlacesAfterARepair();

private:
    Element named(const QList<Element> &elements, const QString &name) const {
        for (const Element &element : elements)
            if (element.name == name)
                return element;
        return {};
    }
    QStringList names(const QList<Element> &elements) const {
        QStringList found;
        for (const Element &element : elements)
            found << element.name;
        return found;
    }

    QTemporaryDir m_directory;
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<FakeApp> m_registry, m_app;
    std::unique_ptr<Accessibility> m_reader;
    QString m_frame;
    Window m_window;
};

void AccessibilityTests::initTestCase() {
    // Before anything asks for a session bus: whatever goes wrong below, it is never the real one.
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/omargo-test");
    qDBusRegisterMetaType<Pointer>();
    qDBusRegisterMetaType<QList<Pointer>>();
    qDBusRegisterMetaType<CacheItem>();
    qDBusRegisterMetaType<QList<CacheItem>>();
    qDBusRegisterMetaType<QList<uint>>();
    qDBusRegisterMetaType<QMap<QString, QString>>();

    // A bus of our own that knows no services, so nothing real can be started through it.
    QVERIFY(m_directory.isValid());
    QFile configuration(m_directory.filePath("bus.conf"));
    QVERIFY(configuration.open(QIODevice::WriteOnly));
    configuration.write("<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\" "
                        "\"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
                        "<busconfig><type>session</type><listen>unix:path=" + m_directory.filePath("bus").toUtf8()
                        + "</listen><policy context=\"default\"><allow send_destination=\"*\"/><allow own=\"*\"/>"
                          "<allow receive_sender=\"*\"/></policy></busconfig>\n");
    configuration.close();
    // It goes when the test does, also when that crashes.
    m_daemon.setChildProcessModifier([] { ::prctl(PR_SET_PDEATHSIG, SIGTERM); });
    m_daemon.start("dbus-daemon", {"--config-file=" + configuration.fileName(), "--nofork", "--print-address=1"});
    if (!m_daemon.waitForStarted())
        QSKIP("dbus-daemon is needed to play an accessibility bus");
    QVERIFY(m_daemon.waitForReadyRead());
    m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
    QVERIFY(m_address.startsWith("unix:path=" + m_directory.path()));
    qputenv("DBUS_SESSION_BUS_ADDRESS", m_address.toUtf8());
}

void AccessibilityTests::init() {
    m_registry = std::make_unique<FakeApp>(m_address);
    QVERIFY(m_registry->own("org.a11y.atspi.Registry"));
    m_app = std::make_unique<FakeApp>(m_address);
    m_registry->change(root, [](Object &) {});
    // The registry points at the app, not at an object of its own.
    m_registry->run([this] { m_registry->unique = m_app->unique; });
    m_registry->change(root, [](Object &object) { object.children = QStringList{root}; });
    m_app->change(root, [](Object &object) { object.name = "Garden"; });
    m_frame = m_app->add(root, {Frame, "Garden Planner", QRect(0, 0, 800, 600), usual | active});

    m_window = {};
    m_window.address = "0x1";
    m_window.pid = getpid();
    m_window.title = "Garden Planner";
    m_window.geometry = QRect(100, 50, 800, 600);
    m_window.focused = true;
    m_reader = std::make_unique<Accessibility>(m_address);
}

void AccessibilityTests::cleanup() {
    m_reader.reset();
    m_app.reset();
    m_registry.reset();
}

void AccessibilityTests::cleanupTestCase() {
    m_daemon.terminate();
    m_daemon.waitForFinished();
}

void AccessibilityTests::readsWhatIsOnShow() {
    const QString box = m_app->add(m_frame, {Panel, {}, QRect(0, 0, 800, 600)});
    m_app->add(box, {Button, "Water", QRect(200, 100, 80, 30)});
    m_app->add(box, {Button, "Prune", QRect(100, 102, 80, 30), showing | visible});
    m_app->add(box, {CheckBox, "Sunny", QRect(10, 200, 80, 20), usual | checked});
    Object entry{Entry, "Search", QRect(10, 10, 300, 30), usual | editable | focusable | focused};
    entry.text = "tulip\n  bulbs";
    m_app->add(box, entry);
    Object slider{Slider, "Depth", QRect(10, 300, 200, 20)};
    slider.value = 12.5;
    m_app->add(box, slider);
    m_app->add(box, {Static, "Rain is expected on Friday", QRect(10, 400, 300, 20)});
    m_app->add(box, {Heading, "This week", QRect(10, 350, 300, 30)});
    m_app->add(box, {PageTab, "Beds", QRect(10, 50, 60, 30), usual | selected});
    // Half over the edge of the window.
    m_app->add(box, {Link, "All seeds", QRect(760, 500, 100, 20)});

    const auto result = m_reader->read(m_window);
    QCOMPARE(result.note, QString());
    QVERIFY(!result.broken);
    QCOMPARE(names(result.elements), QStringList({"Search", "Beds", "Prune", "Water", "Sunny", "Depth", "This week",
                                                  "Rain is expected on Friday", "All seeds"}));
    for (qsizetype i = 0; i < result.elements.size(); ++i)
        QCOMPARE(result.elements[i].id, int(i) + 1);

    const Element search = result.elements[0];
    QCOMPARE(search.role, QString("text field"));
    QCOMPARE(search.value, QString("tulip bulbs"));
    QCOMPARE(search.box, QRect(110, 60, 300, 30));
    QVERIFY(search.editable && search.focused && search.enabled && !search.password);
    QCOMPARE(search.bus, m_app->unique);
    QVERIFY(!search.path.isEmpty());

    QCOMPARE(result.elements[1].role, QString("tab"));
    QVERIFY(result.elements[1].checked);
    QCOMPARE(result.elements[2].role, QString("button"));
    QVERIFY(!result.elements[2].enabled);
    QVERIFY(result.elements[3].enabled);
    QCOMPARE(result.elements[4].role, QString("checkbox"));
    QVERIFY(result.elements[4].checked);
    QCOMPARE(result.elements[5].value, QString("12.5"));
    QCOMPARE(result.elements[6].role, QString("heading"));
    QCOMPARE(result.elements[7].role, QString("text"));
    QCOMPARE(result.elements[8].role, QString("link"));
    QCOMPARE(result.elements[8].box, QRect(860, 550, 40, 20));
}

void AccessibilityTests::keepsPasswordsToItself() {
    auto field = [&](int role, const QString &name, int y, const QMap<QString, QString> &attributes, const QString &text) {
        Object object{role, name, QRect(10, y, 300, 30), usual | editable | focusable};
        object.attributes = attributes;
        object.text = text;
        return m_app->add(m_frame, object);
    };
    const QString byRole = field(Password, "Door", 10, {}, "opensesame1");
    const QString byAttribute = field(Entry, "Gate", 50, {{"text-input-type", "password"}}, "opensesame2");
    const QString byName = field(Text, "Wi-Fi password", 90, {}, "opensesame3");
    const QString byCompletion = field(Entry, "Shed", 130, {{"autocomplete", "current-password"}}, "opensesame4");
    const QString masked = field(Text, "Cellar", 170, {}, QString(11, QChar(0x25cf)));
    const QString plain = field(Entry, "Street", 210, {{"text-input-type", "text"}}, "Elm Lane");
    // The words inside a password field are the password.
    m_app->add(byRole, {Static, "opensesame1", QRect(10, 10, 100, 20)});

    const auto result = m_reader->read(m_window);
    QCOMPARE(result.elements.size(), 6);
    for (const Element &element : result.elements) {
        const bool open = element.name == "Street";
        QCOMPARE(element.role, QString("text field"));
        QCOMPARE(element.password, !open);
        QCOMPARE(element.value, open ? QString("Elm Lane") : QString());
        QVERIFY(!element.name.contains("opensesame"));

        const Element now = m_reader->refresh(element, m_window);
        QVERIFY(now.isValid());
        QCOMPARE(now.password, element.password);
        QCOMPARE(now.value, element.value);
    }
    for (const QString &path : {byRole, byAttribute, byName, byCompletion})
        QCOMPARE(m_app->asked("GetText", path), 0);
    QCOMPARE(m_app->asked("GetChildren", byRole), 0);
    QVERIFY(m_app->asked("GetText", plain) > 0);
    QVERIFY(m_app->asked("GetText", masked) > 0);

    m_app->run([&] { m_app->hits = {byRole}; });
    const Element found = m_reader->at(QPoint(130, 70), m_window);
    QVERIFY(found.isValid());
    QVERIFY(found.password);
    QCOMPARE(found.value, QString());
    QCOMPARE(m_app->asked("GetText", byRole), 0);
}

void AccessibilityTests::knowsAPasswordInEveryLanguage() {
    int y = 10;
    for (const char *label : {"Hasło", "Heslo", "Passord", "Salasana", "Şifre", "비밀번호", "密碼", "كلمة المرور", "סיסמה", "Pincode", "Private key"}) {
        Object field{Entry, QString::fromUtf8(label), QRect(10, y += 40, 300, 30), usual | editable | focusable};
        field.text = "opensesame";
        m_app->add(m_frame, field);
    }
    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(elements.size(), 11);
    for (const Element &element : elements)
        QVERIFY2(element.password && element.value.isEmpty(), qPrintable(element.name));
    QCOMPARE(m_app->asked("GetText"), 0);
}

void AccessibilityTests::readsNoFieldThatWontSayWhatItIs_data() {
    QTest::addColumn<QString>("error");
    QTest::addColumn<QString>("value");
    QTest::newRow("won't say") << "org.freedesktop.DBus.Error.AccessDenied" << "";
    QTest::newRow("goes wrong") << "org.freedesktop.DBus.Error.Failed" << "";
    // Then none of its fields can say it, and most of them hold no secret.
    QTest::newRow("has no way to say it") << "org.freedesktop.DBus.Error.UnknownMethod" << "Elm Lane";
    QTest::newRow("is an older Qt app") << "" << "Elm Lane";
}

void AccessibilityTests::readsNoFieldThatWontSayWhatItIs() {
    QFETCH(QString, error);
    QFETCH(QString, value);
    Object field{Entry, "Gate", QRect(10, 10, 300, 30), usual | editable | focusable};
    field.text = "Elm Lane";
    m_app->add(m_frame, field);
    m_app->run([&] { m_app->refused["GetAttributes"] = error; });
    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(elements.size(), 1);
    QCOMPARE(elements[0].value, value);
}

void AccessibilityTests::readsWhatOnlyLooksLikeAPassword() {
    int y = 10;
    for (const char *label : {"Parola chiave", "암호화 방식", "암호화폐"}) {
        Object field{Entry, QString::fromUtf8(label), QRect(10, y += 40, 300, 30), usual | editable | focusable};
        field.text = "WPA2";
        m_app->add(m_frame, field);
    }
    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(elements.size(), 3);
    for (const Element &element : elements)
        QVERIFY2(!element.password && element.value == "WPA2", qPrintable(element.name));
}

void AccessibilityTests::saysWhenItLeftSomethingOut() {
    const QString page = m_app->add(m_frame, {Panel, {}, QRect(0, 0, 800, 600)});
    m_app->add(page, {Button, "Send", QRect(10, 10, 80, 30)});
    for (int i = 0; i < 1990; ++i)
        m_app->add(page, {Button, "Far away", QRect(10, 5000 + i * 30, 80, 24)});
    const auto all = m_reader->read(m_window, 2000);
    QCOMPARE(names(all.elements), QStringList{"Send"});
    QVERIFY(all.complete);
    for (int i = 0; i < 20; ++i)
        m_app->add(page, {Button, "Send", QRect(10, 100, 80, 30)});
    QVERIFY(!m_reader->read(m_window, 2000).complete);
}

void AccessibilityTests::skipsWhatIsHidden() {
    const QString hidden = m_app->add(m_frame, {Panel, {}, QRect(0, 0, 800, 600), sensitive | visible});
    const QString inside = m_app->add(hidden, {Button, "Hidden", QRect(10, 10, 80, 30)});
    const QString away = m_app->add(m_frame, {Panel, {}, QRect(0, 700, 800, 600)});
    const QString below = m_app->add(away, {Button, "Below", QRect(10, 710, 80, 30)});
    // GTK gives whatever was in memory for a page that was never shown.
    const QString strange = m_app->add(m_frame, {Panel, {}, QRect(QPoint(0, 0), QSize(-690395824, 32735))});
    // What scrolls shows only a part of what is in it.
    const QString pane = m_app->add(m_frame, {ScrollPane, {}, QRect(0, 100, 400, 100)});
    m_app->add(pane, {Button, "In sight", QRect(10, 110, 80, 30)});
    m_app->add(pane, {Button, "Halfway", QRect(10, 180, 80, 40)});
    m_app->add(pane, {Button, "Scrolled off", QRect(10, 300, 80, 30)});
    // A holder without a box of its own still holds something.
    const QString boxless = m_app->add(m_frame, {Section, {}, QRect()});
    m_app->add(boxless, {Button, "Afloat", QRect(500, 10, 80, 30)});

    const auto result = m_reader->read(m_window);
    QCOMPARE(names(result.elements), QStringList({"Afloat", "In sight", "Halfway"}));
    QCOMPARE(named(result.elements, "Halfway").box, QRect(110, 230, 80, 20));
    QCOMPARE(m_app->asked("GetChildren", hidden), 0);
    QCOMPARE(m_app->questionsAbout(inside), 0);
    QCOMPARE(m_app->questionsAbout(below), 0);
    QVERIFY(m_app->questionsAbout(strange) > 0);
}

void AccessibilityTests::dropsRepeats() {
    const QString button = m_app->add(m_frame, {Button, "Send", QRect(10, 10, 80, 30)});
    const QString label = m_app->add(button, {Label, "Send", QRect(20, 15, 40, 20)});
    // The label beside a field, and the same word somewhere else altogether.
    m_app->add(m_frame, {Label, "Town:", QRect(10, 60, 60, 20)});
    m_app->add(m_frame, {Entry, "Town", QRect(80, 60, 200, 20), usual | editable});
    m_app->add(m_frame, {Label, "Town", QRect(600, 500, 60, 20)});
    // A heading that is a link, and a cell with a link in it.
    const QString heading = m_app->add(m_frame, {Heading, "News", QRect(10, 100, 200, 30)});
    m_app->add(heading, {Link, "News", QRect(10, 100, 60, 30)});
    const QString table = m_app->add(m_frame, {Table, {}, QRect(10, 200, 400, 60)});
    const QString row = m_app->add(table, {TableRow, "Oak Tall", QRect(10, 200, 400, 30)});
    const QString cell = m_app->add(row, {TableCell, "Oak", QRect(10, 200, 200, 30)});
    m_app->add(cell, {Link, "Oak", QRect(10, 200, 60, 30)});
    m_app->add(row, {TableCell, "Tall", QRect(210, 200, 200, 30)});
    // Only lines and dots.
    m_app->add(m_frame, {Static, "—", QRect(300, 300, 20, 20)});

    const auto result = m_reader->read(m_window);
    QStringList found;
    for (const Element &element : result.elements)
        found << element.role + ' ' + element.name;
    QCOMPARE(found, QStringList({"button Send", "text field Town", "link News", "link Oak", "cell Tall", "text Town"}));
    // A button's label is its name, so there is no need to go and look.
    QCOMPARE(m_app->questionsAbout(label), 0);
}

void AccessibilityTests::namesRowsByTheirContents() {
    const QString list = m_app->add(m_frame, {List, {}, QRect(0, 0, 400, 200)});
    const QString row = m_app->add(list, {ListItem, {}, QRect(0, 0, 400, 40)});
    const QString inner = m_app->add(row, {Panel, {}, QRect(0, 0, 400, 40)});
    m_app->add(inner, {Label, "14 grams", QRect(200, 10, 60, 20)});
    m_app->add(inner, {Label, "Basil", QRect(10, 10, 60, 20)});
    m_app->add(inner, {Button, "Remove", QRect(300, 5, 80, 30)});
    Object icon{Button, {}, QRect(420, 5, 30, 30)};
    icon.description = "Throw everything away";
    m_app->add(m_frame, icon);
    Object entry{Entry, {}, QRect(10, 300, 200, 30), usual | editable};
    entry.attributes = {{"placeholder-text", "Find a plant"}};
    m_app->add(m_frame, entry);

    const auto result = m_reader->read(m_window);
    QCOMPARE(names(result.elements), QStringList({"Basil 14 grams", "Remove", "Throw everything away", "Find a plant"}));
    // What was worked out has to come out the same when it is asked for again.
    for (const Element &element : result.elements)
        QVERIFY2(m_reader->refresh(element, m_window).isValid(), qPrintable(element.name));
}

void AccessibilityTests::readsALongListByItsVisiblePart() {
    Object list{List, {}, QRect(0, 100, 400, 200)};
    list.rows = 200000;
    list.scrolledTo = 123456;
    const QString path = m_app->add(m_frame, list);

    const auto result = m_reader->read(m_window, 2000);
    QCOMPARE(result.elements.size(), 10);
    QCOMPARE(result.elements.first().name, QString("Row 123457"));
    QCOMPARE(result.elements.last().name, QString("Row 123466"));
    QCOMPARE(m_app->asked("GetChildren", path), 0);
    QVERIFY2(m_app->total() < 600, qPrintable(QString::number(m_app->total())));

    m_app->change(path, [](Object &object) { object.scrolledTo = 0; });
    QCOMPARE(m_reader->read(m_window, 2000).elements.first().name, QString("Row 1"));
    m_app->change(path, [](Object &object) { object.scrolledTo = 199995; });
    const auto end = m_reader->read(m_window, 2000).elements;
    QCOMPARE(end.size(), 5);
    QCOMPARE(end.last().name, QString("Row 200000"));
}

void AccessibilityTests::screensAContainerWithManyChildren() {
    const QString page = m_app->add(m_frame, {DocumentWeb, "Almanac", QRect(0, 0, 800, 600)});
    QString last;
    for (int i = 0; i < 300; ++i)
        last = m_app->add(page, {Button, QString("Day %1").arg(i + 1), QRect(10, i * 30, 80, 24)});
    const auto result = m_reader->read(m_window, 2000);
    QCOMPARE(result.elements.size(), 20);
    QCOMPARE(result.elements.last().name, QString("Day 20"));
    // Where it is was enough to know.
    QCOMPARE(m_app->questionsAbout(last), 1);
}

void AccessibilityTests::usesACacheWhenThereIsOne() {
    const QString box = m_app->add(m_frame, {Panel, {}, QRect(0, 0, 800, 600)});
    m_app->add(box, {Button, "Water", QRect(10, 10, 80, 30)});
    const QString row = m_app->add(box, {ListItem, {}, QRect(10, 50, 200, 30)});
    m_app->add(row, {Label, "Fern", QRect(10, 50, 60, 30)});
    const QString hidden = m_app->add(box, {Button, "Hidden", QRect(10, 90, 80, 30), visible});
    const auto without = m_reader->read(m_window);
    m_app->run([this] { m_app->hasCache = true; });
    m_app->forgetQuestions();

    const auto with = m_reader->read(m_window);
    QCOMPARE(names(with.elements), QStringList({"Water", "Fern"}));
    QCOMPARE(names(with.elements), names(without.elements));
    QCOMPARE(with.elements[1].box, without.elements[1].box);
    QCOMPARE(m_app->asked("GetRole"), 0);
    QCOMPARE(m_app->asked("GetChildren", box), 0);
    QCOMPARE(m_app->questionsAbout(hidden), 0);
}

void AccessibilityTests::asksAnotherProgramAboutItsOwnPart() {
    // Both programs number their objects alike, and only one of them has a cache.
    FakeApp page(m_address);
    page.change("/page", [](Object &object) { object = {DocumentWeb, "Shop", QRect(0, 100, 800, 500)}; });
    page.add("/page", {Button, "Buy", QRect(10, 110, 80, 30)});
    page.add("/page", {Button, "Pay", QRect(10, 150, 80, 30)});
    page.add("/page", {Button, "Sell", QRect(10, 190, 80, 30)});
    const QString place = m_app->add(m_frame, {Panel, {}, QRect(0, 100, 800, 500)});
    m_app->add(m_frame, {Button, "Back", QRect(10, 10, 80, 30)});
    m_app->run([&] {
        m_app->hasCache = true;
        m_app->embedded[place] = {Pointer{page.unique, QDBusObjectPath("/page")}};
    });
    QCOMPARE(names(m_reader->read(m_window).elements), QStringList({"Back", "Buy", "Pay", "Sell"}));
}

void AccessibilityTests::keepsWhatMattersWithinTheLimit() {
    for (int i = 0; i < 20; ++i)
        m_app->add(m_frame, {Static, QString("Note %1").arg(i + 1), QRect(10, 10 + i * 20, 80, 18)});
    for (int i = 0; i < 5; ++i)
        m_app->add(m_frame, {Button, QString("Bed %1").arg(i + 1), QRect(200, 10 + i * 40, 80, 30)});
    m_app->add(m_frame, {Entry, "Last", QRect(400, 500, 200, 30), usual | editable | focusable | focused});

    QCOMPARE(names(m_reader->read(m_window, 1000, 1).elements), QStringList({"Last"}));
    QCOMPARE(names(m_reader->read(m_window, 1000, 4).elements), QStringList({"Bed 1", "Bed 2", "Bed 3", "Last"}));
    const auto some = m_reader->read(m_window, 1000, 8).elements;
    QCOMPARE(some.size(), 8);
    QCOMPARE(names(some).filter("Note").size(), 2);
    QCOMPARE(some.last().id, 8);
}

void AccessibilityTests::cleansLabels() {
    const QString invisible = QString("S") + QChar(0x200b) + "end" + QChar(0x202e) + "\n  now " + QChar(0xe000);
    m_app->add(m_frame, {Button, invisible, QRect(10, 10, 80, 30)});
    m_app->add(m_frame, {Button, QString("ab ").repeated(60), QRect(10, 50, 80, 30)});
    Object entry{Entry, "Notes", QRect(10, 90, 300, 30), usual | editable};
    entry.text = QString("x").repeated(5000);
    m_app->add(m_frame, entry);

    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(elements.size(), 3);
    QCOMPARE(elements[0].name, QString("Send now"));
    QVERIFY(elements[1].name.size() <= 80);
    QVERIFY(elements[1].name.endsWith(QChar(0x2026)));
    QCOMPARE(elements[2].value.size(), 200);
    for (const Element &element : elements)
        QVERIFY(m_reader->refresh(element, m_window).isValid());
}

void AccessibilityTests::anErrorIsNoValue() {
    // A dropdown with no text to give answers with an error, which has words in it too.
    m_app->add(m_frame, {ComboBox, "Season", QRect(10, 10, 100, 30)});
    Object spring{ComboBox, "Month", QRect(10, 50, 100, 30)};
    spring.attributes = {{"valuetext", "April"}};
    m_app->add(m_frame, spring);
    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(elements.size(), 2);
    QCOMPARE(elements[0].value, QString());
    QCOMPARE(elements[1].value, QString("April"));
}

void AccessibilityTests::stopsAtTheBudget_data() {
    QTest::addColumn<int>("answers");
    QTest::addColumn<int>("delay");
    QTest::newRow("says nothing") << 0 << 0;
    QTest::newRow("falls silent halfway") << 60 << 0;
    QTest::newRow("takes its time") << -1 << 8;
}

void AccessibilityTests::stopsAtTheBudget() {
    QFETCH(int, answers);
    QFETCH(int, delay);
    for (int i = 0; i < 60; ++i)
        m_app->add(m_frame, {Button, QString("Bed %1").arg(i + 1), QRect(10 + i % 6 * 100, 10 + i / 6 * 40, 80, 30)});
    m_app->run([&] {
        m_app->answersLeft = answers;
        m_app->delay = delay;
    });
    QElapsedTimer timer;
    timer.start();
    const auto result = m_reader->read(m_window, 200);
    const qint64 taken = timer.elapsed();
    // With some room for a busy computer; without a budget it would be many seconds.
    QVERIFY2(taken < 400, qPrintable(QString::number(taken)));
    QVERIFY(!result.broken);
    if (answers == 0) {
        QVERIFY(taken >= 100);
        QVERIFY(result.elements.isEmpty());
        QVERIFY(!result.note.isEmpty());
    } else {
        QVERIFY(!result.elements.isEmpty());
        QVERIFY(result.elements.size() < 60);
        QCOMPARE(result.note, QString());
    }
    Element element;
    element.id = 1;
    element.role = "button";
    element.name = "Bed 1";
    element.bus = m_app->unique;
    element.path = "/fake/2";
    if (answers >= 0) {
        timer.restart();
        QVERIFY(!m_reader->refresh(element, m_window, 80).isValid());
        QVERIFY(!m_reader->at(QPoint(120, 70), m_window, 80).isValid());
        QVERIFY2(timer.elapsed() < 400, qPrintable(QString::number(timer.elapsed())));
    }
    // One that comes back to life is read in full, though it left many questions unanswered.
    for (int i = 0; i < 3; ++i)
        m_reader->read(m_window, 50);
    m_app->run([&] {
        m_app->answersLeft = -1;
        m_app->delay = 0;
    });
    QCOMPARE(m_reader->read(m_window, 2000).elements.size(), 60);
}

void AccessibilityTests::findsTheRightWindow() {
    m_app->add(m_frame, {Button, "Plan", QRect(10, 10, 80, 30)});
    const QString other = m_app->add(root, {Frame, "Garden Shop", QRect(0, 0, 500, 400), usual});
    m_app->add(other, {Button, "Buy", QRect(10, 10, 80, 30)});

    QCOMPARE(names(m_reader->read(m_window).elements), QStringList({"Plan"}));
    Window shop = m_window;
    shop.address = "0x2";
    shop.title = "Garden Shop";
    shop.geometry = QRect(1000, 0, 500, 400);
    shop.focused = false;
    QCOMPARE(names(m_reader->read(shop).elements), QStringList({"Buy"}));
    // The title may be a moment behind, but then the size has to fit.
    shop.title = "Garden Shop (2)";
    QCOMPARE(names(m_reader->read(shop).elements), QStringList({"Buy"}));
    // Neither fits: boxes from another window would send a click astray.
    shop.geometry = QRect(1000, 0, 640, 480);
    const auto none = m_reader->read(shop);
    QVERIFY(none.elements.isEmpty());
    QCOMPARE(none.note, QString());
    // An app that isn't on the bus at all, like most terminals.
    shop.pid = 1;
    QVERIFY(m_reader->read(shop).elements.isEmpty());
    QVERIFY(!m_reader->read(shop).broken);
}

void AccessibilityTests::survivesAnAppStartingOver() {
    m_app->add(m_frame, {Button, "Water", QRect(10, 10, 80, 30)});
    QCOMPARE(m_reader->read(m_window).elements.size(), 1);
    const QString before = m_app->unique;
    m_app = std::make_unique<FakeApp>(m_address);
    QVERIFY(m_app->unique != before);
    m_registry->run([this] { m_registry->unique = m_app->unique; });
    m_app->change(root, [](Object &) {});
    m_frame = m_app->add(root, {Frame, "Garden Planner", QRect(0, 0, 800, 600), usual | active});
    m_app->add(m_frame, {Button, "Prune", QRect(10, 10, 80, 30)});
    QCOMPARE(names(m_reader->read(m_window).elements), QStringList({"Prune"}));
}

void AccessibilityTests::placesWindows_data() {
    QTest::addColumn<QRect>("frame");
    QTest::addColumn<QRect>("content");
    QTest::addColumn<QRect>("button");
    QTest::addColumn<qreal>("scale");
    QTest::newRow("exactly") << QRect(0, 0, 800, 600) << QRect(0, 0, 800, 600) << QRect(10, 20, 80, 30) << 1.0;
    QTest::newRow("starting elsewhere") << QRect(5, 7, 800, 600) << QRect(5, 7, 800, 600) << QRect(15, 27, 80, 30) << 2.0;
    // The shadow around a window that draws its own is seldom the same on all sides.
    QTest::newRow("with a shadow") << QRect(0, 0, 852, 655) << QRect(26, 23, 800, 600) << QRect(36, 43, 80, 30) << 1.5;
    // And what is in it doesn't always fill it.
    QTest::newRow("with a wide shadow") << QRect(0, 0, 1000, 750) << QRect(100, 75, 800, 40) << QRect(110, 95, 80, 30) << 1.0;
    QTest::newRow("in the monitor's pixels") << QRect(0, 0, 1600, 1200) << QRect(0, 0, 1600, 1100) << QRect(20, 40, 160, 60) << 2.0;
    QTest::newRow("in pixels a little smaller") << QRect(0, 0, 959, 719) << QRect(0, 0, 959, 600) << QRect(12, 24, 96, 36) << 1.2;
    QTest::newRow("in pixels hardly smaller") << QRect(0, 0, 853, 640) << QRect(0, 0, 853, 600) << QRect(11, 21, 85, 32) << 16 / 15.0;
    QTest::newRow("in whole pixels on a scale in between") << QRect(0, 0, 1600, 1200) << QRect(0, 0, 1600, 1100) << QRect(20, 40, 160, 60) << 1.5;
    // Too big to fit in its tile: it still starts in the corner.
    QTest::newRow("cut off") << QRect(0, 0, 1000, 600) << QRect(0, 0, 1000, 600) << QRect(10, 20, 80, 30) << 1.0;
}

void AccessibilityTests::placesWindows() {
    QFETCH(QRect, frame);
    QFETCH(QRect, content);
    QFETCH(QRect, button);
    QFETCH(qreal, scale);
    m_window.scale = scale;
    m_app->change(m_frame, [&](Object &object) { object.box = frame; });
    const QString box = m_app->add(m_frame, {Panel, {}, content});
    const QString path = m_app->add(box, {Button, "Water", button});
    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(elements.size(), 1);
    QCOMPARE(elements[0].box, QRect(110, 70, 80, 30));
    QCOMPARE(m_reader->refresh(elements[0], m_window).box, elements[0].box);
    m_app->run([&] { m_app->hits = {path}; });
    QCOMPARE(m_reader->at(QPoint(115, 75), m_window).name, QString("Water"));
}

void AccessibilityTests::correctsPagesCountedTwice() {
    m_app->run([this] { m_app->toolkit = "GTK"; });
    const QString stack = m_app->add(m_frame, {Panel, {}, QRect(0, 40, 800, 560)});
    const QString page = m_app->add(stack, {Panel, "Page 1", QRect(12, 52, 776, 500)});
    const QString content = m_app->add(page, {Panel, {}, QRect(24, 64, 776, 500)});
    m_app->add(content, {Button, "Water", QRect(24, 64, 80, 30)});
    // Beside a page that is right where it says.
    m_app->add(m_frame, {Button, "Back", QRect(5, 5, 60, 30)});
    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(named(elements, "Water").box, QRect(112, 102, 80, 30));
    QCOMPARE(named(elements, "Back").box, QRect(105, 55, 60, 30));
    QCOMPARE(m_reader->refresh(named(elements, "Water"), m_window).box, QRect(112, 102, 80, 30));
    QCOMPARE(m_reader->at(QPoint(114, 104), m_window).name, QString("Water"));
    QVERIFY(!m_reader->at(QPoint(196, 104), m_window).isValid());
    // Its own answer would have been off by as much.
    QCOMPARE(m_app->asked("GetAccessibleAtPoint"), 0);
}

void AccessibilityTests::addsThePaddingGtk4LeavesOut() {
    m_app->run([this] { m_app->toolkit = "GTK"; });
    const QString all = m_app->add(m_frame, {Panel, {}, QRect(0, 0, 800, 600)});
    // A toolbar with a padding of 10 by 14: what is in it says it is that much
    // more to the left and higher up than it is.
    const QString bar = m_app->add(all, {Panel, {}, QRect(0, 0, 800, 58)});
    m_app->add(bar, {Button, "New", QRect(0, 0, 60, 38)});
    m_app->add(bar, {Button, "Share", QRect(712, 0, 60, 38)});
    // A list with 6 around its rows, which don't reach the bottom.
    const QString side = m_app->add(all, {Panel, {}, QRect(0, 58, 200, 542)});
    const QString list = m_app->add(side, {List, {}, QRect(0, 58, 200, 542)});
    for (int i = 0; i < 3; ++i)
        m_app->add(m_app->add(list, {ListItem, {}, QRect(0, 58 + 34 * i, 188, 34)}), {Label, QString("Row %1").arg(i), QRect(0, 58 + 34 * i, 60, 34)});
    // Something small in the middle of a lot of room: nothing to add.
    const QString page = m_app->add(all, {Panel, {}, QRect(200, 58, 600, 542)});
    m_app->add(page, {Button, "Start", QRect(460, 310, 80, 38)});

    const auto elements = m_reader->read(m_window).elements;
    QCOMPARE(named(elements, "New").box, QRect(114, 60, 60, 38));
    QCOMPARE(named(elements, "Share").box, QRect(826, 60, 60, 38));
    QCOMPARE(named(elements, "Row 0").box, QRect(106, 114, 188, 34));
    QCOMPARE(named(elements, "Row 2").box, QRect(106, 182, 188, 34));
    QCOMPARE(named(elements, "Start").box, QRect(560, 360, 80, 38));
    // It is the same right before a click, and for what is under a point.
    QCOMPARE(m_reader->refresh(named(elements, "Share"), m_window).box, QRect(826, 60, 60, 38));
    QCOMPARE(m_reader->at(QPoint(880, 95), m_window).name, QString("Share"));
    QVERIFY(m_reader->at(QPoint(820, 80), m_window).name != QString("Share"));
    // Other toolkits count it themselves.
    m_app->run([this] { m_app->toolkit = "Qt"; });
    Accessibility other(m_address);
    QCOMPARE(named(other.read(m_window).elements, "New").box, QRect(100, 50, 60, 38));
}

void AccessibilityTests::goesByTheToolkitOfTheWindowItself() {
    // The same process is on the bus a second time, with a toolkit that leaves nothing out.
    FakeApp second(m_address);
    second.change(root, [](Object &object) { object.name = "Garden"; });
    second.run([&] { second.toolkit = "Qt"; });
    m_registry->run([&] { m_registry->embedded[root] = {Pointer{second.unique, QDBusObjectPath(root)}}; });
    m_app->run([this] { m_app->toolkit = "GTK"; });
    const QString all = m_app->add(m_frame, {Panel, {}, QRect(0, 0, 800, 600)});
    const QString bar = m_app->add(all, {Panel, {}, QRect(0, 0, 800, 58)});
    m_app->add(bar, {Button, "New", QRect(0, 0, 60, 38)});
    m_app->add(bar, {Button, "Share", QRect(712, 0, 60, 38)});
    QCOMPARE(named(m_reader->read(m_window).elements, "Share").box, QRect(826, 60, 60, 38));
}

void AccessibilityTests::refreshes() {
    const QString path = m_app->add(m_frame, {Button, "Water", QRect(10, 10, 80, 30)});
    m_app->add(m_frame, {Button, "Prune", QRect(10, 50, 80, 30)});
    const Element water = named(m_reader->read(m_window).elements, "Water");
    QVERIFY(water.isValid());
    auto now = [&] { return m_reader->refresh(water, m_window); };

    Element same = now();
    QVERIFY(same.isValid());
    QCOMPARE(same.id, water.id);
    QCOMPARE(same.box, water.box);

    // It may move, with the window or in it.
    m_app->change(path, [](Object &object) { object.box.translate(0, 200); });
    QCOMPARE(now().box, water.box.translated(0, 200));
    m_window.geometry.translate(300, 0);
    QCOMPARE(now().box, water.box.translated(300, 200));
    m_app->change(path, [](Object &object) { object.states = showing | visible; });
    QVERIFY(now().isValid());
    QVERIFY(!now().enabled);

    m_app->change(path, [](Object &object) { object.name = "Uproot"; });
    QVERIFY(!now().isValid());
    m_app->change(path, [](Object &object) { object.name = "Water"; object.role = Link; });
    QVERIFY(!now().isValid());
    m_app->change(path, [](Object &object) { object.role = Button; object.states = sensitive; });
    QVERIFY(!now().isValid());
    m_app->change(path, [](Object &object) { object.states = usual; });
    QVERIFY(now().isValid());
    m_app->change(path, [](Object &object) { object.box.moveTop(900); });
    QVERIFY(!now().isValid());
    m_app->forget(path);
    QVERIFY(!now().isValid());
    QVERIFY(!m_reader->refresh({}, m_window).isValid());
}

void AccessibilityTests::looksAtAPoint() {
    const QString button = m_app->add(m_frame, {Button, "Send", QRect(10, 10, 80, 30)});
    const QString box = m_app->add(button, {Panel, {}, QRect(12, 12, 60, 20)});
    const QString label = m_app->add(box, {Label, "Send", QRect(20, 15, 40, 20)});
    const QString panel = m_app->add(m_frame, {Panel, {}, QRect(0, 100, 800, 500)});
    const QString words = m_app->add(panel, {Static, "Nothing to press", QRect(10, 120, 200, 20)});
    auto at = [&](const QString &hit, const QPoint &point) {
        m_app->run([&] { m_app->hits = {hit}; });
        return m_reader->at(point, m_window);
    };
    const Element send = at(label, {130, 70});
    QVERIFY(send.isValid());
    QCOMPARE(send.role, QString("button"));
    QCOMPARE(send.name, QString("Send"));
    QCOMPARE(send.path, button);
    QCOMPARE(at(words, {120, 180}).role, QString("text"));
    QVERIFY(!at(panel, {600, 500}).isValid());
    // Never something the point isn't on, nor something in another window.
    QVERIFY(!at(label, {600, 500}).isValid());
    QVERIFY(!at(label, {20, 20}).isValid());

    // Some tables don't know their own header.
    const QString table = m_app->add(m_frame, {Table, {}, QRect(300, 0, 400, 90)});
    m_app->add(table, {ColumnHeader, "Flower", QRect(300, 0, 200, 30)});
    m_app->add(table, {TableCell, "Tulip", QRect(300, 30, 200, 30)});
    QCOMPARE(at(table, {420, 60}).name, QString("Flower"));
    QCOMPARE(at(table, {420, 60}).role, QString("column header"));
    QVERIFY(!at(table, {780, 130}).isValid());
}

void AccessibilityTests::looksAgainWhenTheAnswerWasAGuess() {
    m_app->run([this] { m_app->toolkit = "Chromium"; });
    const QString page = m_app->add(m_frame, {DocumentWeb, "Market", QRect(0, 0, 800, 600)});
    const QString card = m_app->add(page, {Link, "Whole card", QRect(0, 0, 400, 200)});
    m_app->add(card, {Static, "Whole card", QRect(0, 0, 100, 20)});
    const QString order = m_app->add(page, {Button, "Order", QRect(300, 150, 80, 30)});
    // First what the point before this one was on, as Chromium does, at every step down.
    m_app->run([&] { m_app->hits = {card, card, order, order}; });
    QCOMPARE(m_reader->at(QPoint(420, 210), m_window).name, QString("Order"));
}

void AccessibilityTests::looksUnderAPointWithoutAHitTest() {
    m_app->run([this] { m_app->toolkit = "GTK"; });
    const QString button = m_app->add(m_frame, {Button, "Options Options", QRect(10, 10, 100, 30), usual | expandable | expanded});
    const QString menu = m_app->add(button, {Menu, {}, QRect(10, 45, 120, 80)});
    m_app->add(menu, {MenuItem, "Discard", QRect(15, 50, 110, 25)});
    m_app->add(menu, {Label, "More below", QRect(15, 80, 110, 20)});
    m_app->add(m_frame, {Button, "Send", QRect(10, 50, 300, 60)});
    // The menu lies over the button, though the button comes later.
    QCOMPARE(m_reader->at(QPoint(130, 110), m_window).name, QString("Discard"));
    QCOMPARE(m_reader->at(QPoint(130, 140), m_window).name, QString("More below"));
    QCOMPARE(m_reader->at(QPoint(350, 110), m_window).name, QString("Send"));
    QCOMPARE(m_reader->at(QPoint(120, 70), m_window).name, QString("Options"));
    QVERIFY(!m_reader->at(QPoint(700, 500), m_window).isValid());
    // A row is one to press all along, not only where its label is.
    const QString list = m_app->add(m_frame, {List, {}, QRect(0, 200, 800, 100)});
    const QString row = m_app->add(list, {ListItem, {}, QRect(0, 200, 800, 40)});
    m_app->add(row, {Label, "Mint", QRect(10, 210, 60, 20)});
    m_app->add(list, {ListItem, {}, QRect(0, 240, 800, 40)});
    m_app->change(button, [](Object &object) { object.states = usual | expandable; object.children.clear(); });
    QCOMPARE(m_reader->at(QPoint(600, 270), m_window).name, QString("Mint"));
    QCOMPARE(m_reader->at(QPoint(130, 270), m_window).path, row);
    QVERIFY(!m_reader->at(QPoint(600, 310), m_window).isValid());
    m_app->change(button, [&](Object &object) { object.states = usual | expandable | expanded; object.children = QStringList{menu}; });
    // And reading names it the same.
    QVERIFY(named(m_reader->read(m_window).elements, "Options").isValid());
    QVERIFY(named(m_reader->read(m_window).elements, "Discard").isValid());
}

void AccessibilityTests::switchesAccessibilityOn_data() {
    QTest::addColumn<bool>("enabled");
    QTest::newRow("off") << false;
    QTest::newRow("on already") << true;
}

void AccessibilityTests::switchesAccessibilityOn() {
    QFETCH(bool, enabled);
    m_app->add(m_frame, {Button, "Water", QRect(10, 10, 80, 30)});
    FakeStatus status;
    status.address = m_address;
    status.enabled = enabled;
    QThread thread;
    status.moveToThread(&thread);
    thread.start();
    QMetaObject::invokeMethod(&status, [&] {
        QDBusConnection bus = QDBusConnection::connectToBus(m_address, "fake-status");
        bus.registerVirtualObject("/org/a11y/bus", &status);
        bus.registerService("org.a11y.Bus");
    }, Qt::BlockingQueuedConnection);

    {
        // Without an address of its own it asks the session bus, which is ours.
        Accessibility reader;
        QCOMPARE(names(reader.read(m_window).elements), QStringList({"Water"}));
        QCOMPARE(names(reader.read(m_window).elements), QStringList({"Water"}));
    }
    QMetaObject::invokeMethod(&status, [] {
        QDBusConnection("fake-status").unregisterObject("/org/a11y/bus");
        QDBusConnection::disconnectFromBus("fake-status");
    }, Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
    QVERIFY(status.enabled);
    QCOMPARE(status.switches, enabled ? 0 : 1);
    QCOMPARE(status.lookups, 1);
}

void AccessibilityTests::saysWhenTheBusIsBroken_data() {
    QTest::addColumn<QString>("kind");
    QTest::newRow("nobody listens") << "refused";
    QTest::newRow("nothing there") << "missing";
    QTest::newRow("no answer") << "silent";
    QTest::newRow("no address") << "empty";
}

void AccessibilityTests::saysWhenTheBusIsBroken() {
    QFETCH(QString, kind);
    const QString path = m_directory.filePath("broken-" + kind);
    QLocalServer silent;
    if (kind == "refused") {
        // What a service leaves behind when it is gone: the socket's file.
        const int descriptor = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        qstrncpy(address.sun_path, QFile::encodeName(path).constData(), sizeof address.sun_path);
        QCOMPARE(::bind(descriptor, reinterpret_cast<sockaddr *>(&address), sizeof address), 0);
        ::close(descriptor);
    } else if (kind == "silent") {
        QVERIFY(silent.listen(path));
    }
    Accessibility reader(kind == "empty" ? QString("unix:") : "unix:path=" + path + ",guid=0123456789abcdef0123456789abcdef");
    QElapsedTimer timer;
    timer.start();
    const auto first = reader.read(m_window, 200);
    const qint64 taken = timer.restart();
    QVERIFY(first.broken);
    QVERIFY(!first.note.isEmpty());
    QVERIFY(first.elements.isEmpty());
    QVERIFY2(taken < (kind == "silent" ? 400 : 150), qPrintable(QString::number(taken)));

    // It isn't tried again on every call.
    for (int i = 0; i < 100; ++i) {
        const auto again = reader.read(m_window, 200);
        QVERIFY(again.broken);
        QCOMPARE(again.note, first.note);
    }
    Element element;
    element.id = 1;
    QVERIFY(!reader.refresh(element, m_window).isValid());
    QVERIFY(!reader.at(QPoint(110, 60), m_window).isValid());
    QVERIFY2(timer.elapsed() < 150, qPrintable(QString::number(timer.elapsed())));
}

void AccessibilityTests::repairs() {
    const PretendRestart systemctl("/bin/sleep 0.2");
    int answers = 0;
    QString trouble = "none yet";
    const auto done = [&](const QString &error) {
        trouble = error;
        ++answers;
    };
    Accessibility::repair(this, done);
    // The screen goes on meanwhile.
    QCOMPARE(answers, 0);
    QTRY_COMPARE(answers, 1);
    QCOMPARE(trouble, QString());

    const PretendRestart broken("echo no such unit >&2; exit 5");
    Accessibility::repair(this, done);
    QTRY_COMPARE(answers, 2);
    QVERIFY2(trouble.contains("no such unit"), qPrintable(trouble));

    qputenv("PATH", "/nonexistent");
    Accessibility::repair(this, done);
    QTRY_COMPARE(answers, 3);
    QVERIFY(!trouble.isEmpty() && !trouble.contains("no such unit"));
}

void AccessibilityTests::forgetsPlacesAfterARepair() {
    const QString button = m_app->add(m_frame, {Button, "Water", QRect(10, 10, 80, 30)});
    m_app->run([&] { m_app->hits = {button}; });
    QCOMPARE(names(m_reader->read(m_window).elements), QStringList({"Water"}));
    // It falls silent, for which the reader hangs up, and the user has that repaired.
    m_app->run([&] { m_app->answersLeft = 0; });
    m_reader->read(m_window, 80);
    m_app->run([&] { m_app->answersLeft = -1; });
    const PretendRestart systemctl("exit 0");
    bool repaired = false;
    Accessibility::repair(this, [&](const QString &error) { repaired = error.isEmpty(); });
    QTRY_VERIFY(repaired);
    // On a new bus the same name is soon another app's, and this window has none there yet.
    m_registry->change(root, [](Object &object) { object.children.clear(); });
    QVERIFY(!m_reader->at(QPoint(115, 65), m_window).isValid());
}

QTEST_GUILESS_MAIN(AccessibilityTests)
#include "accessibility_tests.moc"
