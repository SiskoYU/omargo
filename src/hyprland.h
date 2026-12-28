#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QObject>
#include <QPoint>
#include <QStringList>
#include <QTimer>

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

    // Each asks once and waits for the answer, for at most half a second. These
    // work from any thread.
    QByteArray request(const QByteArray &command) const;
    // The same for one that answers in JSON. Null when there is no answer.
    QJsonDocument read(const QByteArray &command) const;
    QList<Monitor> monitors() const;
    // Every mapped window, most recently used first.
    QList<Window> windows() const;
    // Not knowing which there are isn't the same as there being none.
    QList<Window> windows(const QList<Monitor> &monitors, bool *known = nullptr) const;
    // Unset when there is no answer, which isn't the same as a pointer at 0, 0.
    std::optional<QPoint> cursor() const;
    bool locked() const;
    // The address of the window that has the keyboard, if one has.
    QString front() const;
    // How far the user has zoomed in; 1 is not at all.
    double zoom() const;
    // The menu or launcher over the windows that gets the keys now, by the name
    // it gives itself: "omarchy-menu". Hyprland doesn't tell which of the things
    // over the windows wants them, so these are the known ones.
    QString overlay() const;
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
    // The dispatcher that takes a window to a workspace by number, or to a
    // monitor by name, and goes along.
    static QString moveWindow(const QString &address, const QString &where);
    // The box around every monitor: what an absolute pointer position is out of.
    static QRect layout(const QList<Monitor> &monitors);

    // Starts following the event socket, and keeps at it when it drops.
    void follow();

signals:
    // An event as Hyprland names it, such as "activewindowv2" or "custom".
    void happened(const QString &name, const QString &data);
    // The event socket is there (again): what was registered at run time in the
    // compositor may be gone.
    void connected();

private:
    void readEvents();

    QString m_directory;
    QLocalSocket m_events;
    QTimer m_reconnect;
};
