#pragma once

// A pretend compositor, mouse and keyboard, for the tests of what touches the
// desktop.

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMutex>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>

#include "hyprland.h"
#include "input.h"
#include "types.h"

// Answers like Hyprland's own sockets, on a thread of its own, since the real
// one is another program too: callers here block until they have the answer.
class FakeHyprland : public QObject {
public:
    QTemporaryDir directory;
    QThread thread;
    QLocalServer *commands = nullptr, *events = nullptr;
    QList<QLocalSocket *> listeners;
    QMutex lock;
    QHash<QByteArray, QByteArray> answers;
    QList<QByteArray> asked;
    // Where the fake pointer is.
    std::atomic<int> x{0}, y{0};
    // As if the user moves the mouse once it was asked this many times.
    int userMovesAfter = -1;
    // As if the monitors changed: the pointer ends up this far off.
    std::atomic<int> shift{0};
    // Too busy to answer where the pointer is.
    std::atomic<bool> silent{false};
    // An /eval with this in it is refused, this many times.
    QByteArray refused;
    int refusals = 0;
    // The windows there are from when one was first to be left out of a picture.
    QByteArray afterwards;

    FakeHyprland() {
        answers["j/devices"] = R"({"mice":[{"name":"mouse"}],"keyboards":[{"name":"keyboard"}]})";
        answers["j/monitors"] = R"([{"id":0,"name":"A","width":2000,"height":1000,"x":0,"y":500,"scale":1,"transform":0,"focused":true,
            "activeWorkspace":{"name":"1"},"specialWorkspace":{"name":""}},
            {"id":1,"name":"B","width":2000,"height":1000,"x":2000,"y":0,"scale":2,"transform":3,"focused":false,
            "activeWorkspace":{"name":"5"},"specialWorkspace":{"name":"special:notes"}}])";
        answers["j/clients"] = R"([{"address":"0x1","stableId":"a","pid":11,"mapped":true,"hidden":false,"at":[10,510],"size":[900,900],
            "workspace":{"name":"1"},"monitor":0,"class":"editor","title":"Notes","fullscreen":0,"focusHistoryID":1,"visible":true},
            {"address":"0x2","stableId":"b","pid":12,"mapped":true,"hidden":false,"at":[1000,510],"size":[900,900],
            "workspace":{"name":"1"},"monitor":0,"class":"browser","title":"Page","fullscreen":0,"focusHistoryID":0,"visible":true},
            {"address":"0x3","stableId":"c","pid":13,"mapped":true,"hidden":false,"at":[0,0],"size":[10,10],
            "workspace":{"name":"special:other"},"monitor":0,"class":"music","title":"Song","fullscreen":0,"focusHistoryID":2,"visible":true}])";
        moveToThread(&thread);
        thread.start();
        QMetaObject::invokeMethod(this, [this] {
            commands = new QLocalServer(this);
            events = new QLocalServer(this);
            commands->listen(directory.path() + "/.socket.sock");
            events->listen(directory.path() + "/.socket2.sock");
            connect(commands, &QLocalServer::newConnection, this, [this] {
                QLocalSocket *socket = commands->nextPendingConnection();
                const auto answer = [this, socket] {
                    const QByteArray question = socket->readAll();
                    if (question.isEmpty())
                        return;
                    QMutexLocker locker(&lock);
                    asked << question;
                    if (!afterwards.isEmpty() && question.contains("no_screen_share"))
                        answers["j/clients"] = std::exchange(afterwards, {});
                    if (question == "j/cursorpos" && silent)
                        socket->write("");
                    else if (question == "j/cursorpos")
                        socket->write(QJsonDocument(QJsonObject{{"x", x.load()}, {"y", y.load()}}).toJson());
                    else if (question == "j/activewindow" && !answers.contains(question))
                        socket->write(QJsonDocument(front()).toJson());
                    else if (refusals > 0 && question.startsWith("/eval ") && question.contains(refused) && refusals--)
                        socket->write("error");
                    else
                        socket->write(answers.value(question, "ok"));
                    if (question == "j/cursorpos" && --userMovesAfter == 0)
                        x = x + 60;
                    socket->flush();
                    socket->disconnectFromServer();
                };
                connect(socket, &QLocalSocket::readyRead, socket, answer);
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                answer();
            });
            connect(events, &QLocalServer::newConnection, this, [this] { listeners << events->nextPendingConnection(); });
        }, Qt::BlockingQueuedConnection);
    }
    ~FakeHyprland() override {
        QMetaObject::invokeMethod(this, [this] {
            delete commands;
            delete events;
        }, Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
    }
    void answer(const QByteArray &question, const QByteArray &answer) {
        QMutexLocker locker(&lock);
        answers[question] = answer;
    }
    // Makes another window the one in front.
    void bringForward(const QByteArray &address) {
        QMutexLocker locker(&lock);
        QJsonArray windows = QJsonDocument::fromJson(answers["j/clients"]).array();
        for (QJsonValueRef value : windows) {
            QJsonObject window = value.toObject();
            window["focusHistoryID"] = window["address"].toString().toUtf8() == address ? 0 : window["focusHistoryID"].toInt() + 1;
            value = window;
        }
        answers["j/clients"] = QJsonDocument(windows).toJson();
    }
    void addWindow(const QByteArray &window) {
        QMutexLocker locker(&lock);
        answers["j/clients"].chop(1);
        answers["j/clients"] += "," + window + "]";
    }
    QJsonObject front() const {
        for (const QJsonValue &window : QJsonDocument::fromJson(answers["j/clients"]).array())
            if (window.toObject().value("focusHistoryID").toInt() == 0)
                return window.toObject();
        return {};
    }
    void tell(const QByteArray &line) {
        QMetaObject::invokeMethod(this, [this, line] {
            for (QLocalSocket *listener : std::as_const(listeners)) {
                listener->write(line + '\n');
                listener->flush();
            }
        }, Qt::BlockingQueuedConnection);
    }
    QList<QByteArray> received() {
        QMutexLocker locker(&lock);
        return asked;
    }
    QList<QByteArray> evaluated() {
        QList<QByteArray> found;
        for (const QByteArray &question : received())
            if (question.startsWith("/eval "))
                found << question;
        return found;
    }
};

// Shortcuts as Omarchy has them: some by the place of a key, some to hold.
inline const QByteArray someBinds = R"json([
    {"modmask":64,"submap":"","key":"W","keycode":0,"description":"Close window","dispatcher":"HL.Dispatcher(close)"},
    {"modmask":64,"submap":"","key":"T","keycode":0,"description":"Toggle window floating/tiling","dispatcher":"HL.Dispatcher(float)"},
    {"modmask":65,"submap":"","key":"","keycode":10,"description":"Move window to workspace 1","dispatcher":"function: 0x1"},
    {"modmask":65,"submap":"","key":"","keycode":11,"description":"Move window to workspace 2","dispatcher":"function: 0x2"},
    {"modmask":65,"submap":"","key":"","keycode":12,"description":"Move window to workspace 3","dispatcher":"function: 0x3"},
    {"modmask":64,"submap":"","key":"SPACE","keycode":0,"description":"Omarchy menu","dispatcher":"HL.Dispatcher(global)"},
    {"modmask":65,"submap":"","key":"B","keycode":0,"description":"Browser","dispatcher":"HL.Dispatcher(exec_cmd)"},
    {"modmask":65,"submap":"","key":"RETURN","keycode":0,"description":"Browser","dispatcher":"HL.Dispatcher(exec_cmd)"},
    {"modmask":12,"submap":"","key":"DELETE","keycode":0,"description":"Close all windows","dispatcher":"HL.Dispatcher(exec_cmd)"},
    {"modmask":8,"submap":"","key":"TAB","keycode":0,"description":"Focus on next window","dispatcher":"HL.Dispatcher(cycle_next)"},
    {"modmask":0,"submap":"","key":"F9","keycode":0,"description":"Start dictation (push-to-talk)","dispatcher":"function: 0x4"},
    {"modmask":0,"submap":"","key":"F9","keycode":0,"description":"Stop dictation (push-to-talk)","dispatcher":"function: 0x5","release":true},
    {"modmask":64,"submap":"","key":"mouse:272","keycode":0,"description":"Move window","dispatcher":"HL.Dispatcher(drag)","mouse":true},
    {"modmask":64,"submap":"","key":"V","keycode":0,"description":"Universal paste","dispatcher":"function: 0x6"},
    {"modmask":64,"submap":"resize","key":"R","keycode":0,"description":"Leave resizing","dispatcher":"HL.Dispatcher(submap)"},
    {"modmask":0,"submap":"","key":"switch:on:Lid Switch","keycode":0,"description":"","dispatcher":"HL.Dispatcher(exec_cmd)"},
    {"modmask":72,"submap":"","key":"O","keycode":0,"description":"Omargo","dispatcher":"HL.Dispatcher(event)"}])json";

// Writes down what it is told, and moves the fake pointer.
class FakeInput : public Input {
public:
    FakeInput(FakeHyprland *desktop, QStringList *log) : desktop(desktop), log(log) {}
    FakeHyprland *desktop;
    QStringList *log;

    // As Hyprland does, a name nobody could have guessed.
    bool named = true, made = false;
    // The user connects one more keyboard at that very moment.
    bool another = false;
    bool connected() override { return made; }
    bool ready() override {
        made = true;
        const QByteArray more = another ? ",{\"name\":\"keychron-k2\"}" : "";
        desktop->answer("j/devices", named ? R"({"mice":[{"name":"mouse"},{"name":"unknown-device-1"}],
            "keyboards":[{"name":"keyboard"},{"name":"hl-virtual-keyboard-unknown"},{"name":"hl-virtual-keyboard-unknown-1"},{"name":"hl-virtual-keyboard-unknown-2"})" + more + "]}"
                                           : R"({"mice":[{"name":"mouse"}],"keyboards":[{"name":"keyboard"}]})");
        return true;
    }
    void moveTo(const QPointF &position, const QRect &) override {
        desktop->x = int(position.x()) + desktop->shift;
        desktop->y = int(position.y());
    }
    void button(Button button, bool pressed) override { *log << QString("%1 %2").arg(button == Left ? "left" : "right", pressed ? "down" : "up"); }
    void scroll(int horizontal, int vertical) override { *log << QString("scroll %1 %2").arg(horizontal).arg(vertical); }
    bool combination(const QStringList &keys) override {
        *log << "key " + keys.join('+');
        return keys != QStringList("nonsense");
    }
    bool type(const QString &text, const Going &going) override {
        bool whole = true;
        for (int i = 0; i < text.size() && whole; ++i) {
            QThread::msleep(1);
            whole = going(text[i].unicode());
        }
        *log << (whole ? "typed " + text : "typing stopped");
        return whole;
    }
    void releaseAll() override { *log << "released"; }
};

inline Observation twoWindows(const FakeHyprland &desktop) {
    Observation seen;
    const Hyprland hyprland(desktop.directory.path());
    seen.monitors = hyprland.monitors();
    seen.windows = hyprland.windows(seen.monitors);
    seen.window = seen.windows.first();
    seen.region = seen.monitors.first().geometry;
    seen.image = QImage(1000, 500, QImage::Format_RGB32);
    Element button;
    button.id = 1;
    button.role = "button";
    button.name = "Save";
    button.box = QRect(1100, 600, 80, 40);
    seen.elements << button;
    seen.complete = true;
    return seen;
}
