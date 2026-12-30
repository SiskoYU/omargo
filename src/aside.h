#pragma once

#include <QObject>

class Hyprland;

// Keeps the window with the steps of a task small, at the side of the screen. It is
// a window like any other, and Hyprland gives a new one half of the room there is,
// whatever size it asks for. The other windows keep their order, and have their own
// places back once it closes.
//
// Only when it comes somewhere, or another window comes that would share its room, or
// goes and leaves it all of its own.
// After that it is as wide as the user makes it.
class Aside : public QObject {
    Q_OBJECT

public:
    // Wide enough for some fifty letters on a line, and for the buttons under it. The
    // same as in TaskSidebar.qml. Where that leaves too little for the window beside it,
    // it gets two fifths of the room, and never less than it needs.
    static constexpr int width = 380, least = 280;

    explicit Aside(Hyprland *hyprland, QObject *parent = nullptr);

    // What Omargo asks of Hyprland when the window at came opens or closes, or gets to another workspace.
    static QString place(const QString &sidebar, const QString &came);

public slots:
    void happened(const QString &event, const QString &about);

private:
    Hyprland *m_hyprland;
    QString m_sidebar; // Its address, while it is there.
};
