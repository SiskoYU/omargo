#pragma once

#include <QByteArray>
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QObject>
#include <QPoint>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <optional>

#include "types.h"

// The compositor, over its own sockets rather than hyprctl: a question takes a
// fraction of a millisecond instead of a new process.
class Hyprland : public QObject {
    Q_OBJECT

public:
    // Tests pass a directory with their own sockets in it.
    explicit Hyprland(const QString &directory = {}, QObject *parent = nullptr);

    bool available() const;

    // How long that is waited for, in milliseconds. Tests take longer: when the computer
    // is busy, the one that answers there may not get its turn in time.
    inline static int answersWithin = 500;
    // Each asks once and waits for the answer, for at most that long. These work from
    // any thread.
    QByteArray request(const QByteArray &command) const;
    // The same for one that answers in JSON. Null when there is no answer.
    QJsonDocument read(const QByteArray &command) const;
    // With the workspaces that Omarchy has for each, from the file that its bar
    // goes by. Tests have theirs in the directory.
    QList<Monitor> monitors() const;
    // Every mapped window, most recently used first.
    QList<Window> windows() const;
    // Not knowing which there are isn't the same as there being none.
    QList<Window> windows(const QList<Monitor> &monitors, bool *known = nullptr) const;
    // For who does something because a window is there or isn't: unset when Hyprland doesn't
    // say, also when it is asked again for a short while.
    std::optional<QList<Window>> knownWindows() const;
    // Unset when there is no answer, which isn't the same as a pointer at 0, 0.
    std::optional<QPoint> cursor() const;
    // Whether nothing may happen on the screen because it is locked. Hyprland is asked
    // again for a short while when it is too busy to say, and a screen that nobody can
    // tell about after that counts as locked as well: known says which of the two it is.
    bool locked(bool *known = nullptr) const;
    // The same without standing still for it, for the seconds that Hyprland is busy with
    // something heavy. Tells it once, unless who asked is gone by then.
    void askLocked(QObject *who, const std::function<void(bool locked, bool known)> &then, QDeadlineTimer most = QDeadlineTimer(5000)) const;
    // The address of the window that has the keyboard, if one has.
    QString front() const;
    // How far the user has zoomed in; 1 is not at all.
    double zoom() const;
    // The menu or launcher over the windows, by the name it gives itself:
    // "omarchy-menu". These are the known ones. Empty when there is none, and unset when
    // Hyprland doesn't say, also when it is asked again for a short while.
    std::optional<QString> overlay() const;
    // The one of those that gets the keys now, if one does. Most hold on to them for as
    // long as they are there, whatever monitor the user is on. One that only takes them
    // when it is chosen, such as a panel of Omarchy's bar, can be there on one monitor
    // while the keys go to a window on another. Unset when Hyprland doesn't answer, also
    // when it is asked again. For the thread that follow() runs on.
    std::optional<QString> keysOverlay() const;
    struct Devices {
        QStringList keyboards, pointers;
    };
    Devices devices() const;

    // A dispatcher such as hl.dsp.focus({ window = "address:0x1" }), and any
    // Lua. False, with the compositor's words in error, unless it answers ok.
    bool dispatch(const QString &lua, QString *error = nullptr) const;
    bool evaluate(const QString &lua, QString *error = nullptr) const;
    // Gives a window the keyboard and leaves the pointer where the user has it;
    // the dispatcher alone takes it to the middle of the window.
    bool focusInPlace(const QString &address) const;
    // Goes to a workspace as Hyprland names it, on that monitor. This leaves the
    // pointer alone as well.
    bool goTo(const QString &monitor, const QString &workspace) const;

    // Lua that lets the keys Omargo presses itself, on these keyboards, set off
    // the user's shortcuts, or not. Not is how it has to be while a model types.
    static QString ownShortcuts(bool allowed, const QStringList &keyboards);

    // Text as a Lua string. Whatever goes into evaluate() runs inside the
    // compositor, so nothing gets there without this.
    static QString quoted(const QString &text);
    // The dispatcher for a workspace by number, or "+1" and "-1" from here.
    static QString toWorkspace(const QString &which);
    // To a window by its address, or to "workspace:3" as an Action has it.
    static QString focus(const QString &where);
    // The dispatcher that takes a window to a workspace by number, or to a
    // monitor by name, and goes along.
    static QString moveWindow(const QString &address, const QString &where);
    // The box around every monitor: what an absolute pointer position is out of.
    static QRect layout(const QList<Monitor> &monitors);

    // Starts following the event socket, and keeps at it when it drops.
    void follow();
    // Whether happened() comes for what happens now.
    bool isFollowing() const { return m_events.state() == QLocalSocket::ConnectedState; }

signals:
    // An event as Hyprland names it, such as "activewindowv2" or "custom".
    void happened(const QString &name, const QString &data);
    // The event socket is there (again): what was registered at run time in the
    // compositor may be gone.
    void connected();

private:
    void readEvents();
    // Asks again for a short while when there is no answer.
    QJsonDocument readAgain(const QByteArray &command) const;
    QList<Monitor> monitorsIn(const QJsonDocument &answer) const;
    static QList<Window> windowsIn(const QJsonDocument &answer, const QList<Monitor> &monitors);

    QString m_directory, m_blocks;
    // Whether a window got the keyboard after the last menu or panel opened.
    bool m_windowCameLast = false;
    QLocalSocket m_events;
    QTimer m_reconnect;
};
