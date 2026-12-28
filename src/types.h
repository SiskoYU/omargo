#pragma once

#include <QDateTime>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QStringList>

// Every position in Omargo is in the compositor's global logical layout: a
// monitor's own position plus its size after rotation and scale. Pictures are
// the one exception, and Observation::toDesktop() is the one way out of them.

struct Monitor {
    int id = -1;
    QString name;
    QRect geometry;
    qreal scale = 1;
    bool focused = false;
    // The workspaces on show: the ordinary one, and a scratchpad over it.
    QString workspace;
    QString specialWorkspace;
};

struct Window {
    // What identifies it: an address can be reused, so all three must match.
    QString address;
    QString stableId;
    qint64 pid = 0;

    QString appClass;
    QString title;
    QRect geometry;
    QString workspace;
    int monitor = -1;
    qreal scale = 1; // Of that monitor.
    bool focused = false;
    bool floating = false;
    bool fullscreen = false;
    bool xwayland = false;
    // On a workspace that is on show right now, not merely mapped.
    bool onScreen = false;
    // Drawn over a fullscreen window all the same.
    bool overFullscreen = false;

    // Which of two windows on screen lies on top. What a fullscreen window
    // covers isn't on screen, so what is left there lies over it.
    int layer() const { return (workspace.startsWith("special") ? 4 : 0) + (floating && !fullscreen ? 1 : 0); }
    // 0 is the most recently used window.
    int focusOrder = 0;

    bool isValid() const { return !address.isEmpty(); }
    bool isSame(const Window &other) const {
        return address == other.address && stableId == other.stableId && pid == other.pid;
    }
};

// Something on screen a person could press, fill in or read, from the
// accessibility tree.
struct Element {
    int id = 0; // The number the model uses, 1 and up, new for each observation.
    QString role; // Short and plain: button, link, text field, checkbox, menu item, tab…
    QString name;
    QString value; // Never filled for a password field.
    QRect box;
    bool enabled = true;
    bool focused = false;
    bool editable = false;
    bool password = false;
    bool checked = false;
    // Where to ask about it again.
    QString bus;
    QString path;

    bool isValid() const { return id > 0; }
};

// One look at the desktop: a picture, the part of the desktop it shows, and
// what the accessibility tree says is in the window in front.
struct Observation {
    // As the model gets it, and the same picture at full size, for a closer look.
    QImage image;
    QByteArray encoded;
    QString mimeType;
    QImage full;
    QRect region;
    Window window;
    QList<Window> windows;
    QList<Monitor> monitors;
    QList<Element> elements;
    // Nothing was left out of that list for want of time or room.
    bool complete = false;
    // The accessibility bus is down, which the user can have repaired.
    bool accessibilityBroken = false;
    // Whether anything looks different from the time before.
    bool changed = true;
    QDateTime taken;

    bool isValid() const { return !image.isNull() && !region.isEmpty(); }
    QPointF toDesktop(const QPointF &pixel) const {
        if (!isValid())
            return {};
        return QPointF(region.x() + (pixel.x() + 0.5) * region.width() / image.width(),
                       region.y() + (pixel.y() + 0.5) * region.height() / image.height());
    }
    QRect toPicture(const QRect &desktop) const {
        if (!isValid())
            return {};
        const qreal sx = qreal(image.width()) / region.width(), sy = qreal(image.height()) / region.height();
        return QRectF((desktop.x() - region.x()) * sx, (desktop.y() - region.y()) * sy, desktop.width() * sx,
                      desktop.height() * sy).toAlignedRect();
    }
    const Element *element(int id) const {
        for (const Element &candidate : elements)
            if (candidate.id == id)
                return &candidate;
        return nullptr;
    }
};

// One thing to do, as the model or an instant command asked for it.
struct Action {
    enum Type { Invalid, Click, DoubleClick, RightClick, MiddleClick, Hover, Drag, Scroll, Type_, Key, Open, Focus, CloseWindow, MoveWindow, Shortcut, Wait };

    Type type = Invalid;
    int element = 0; // Preferred over a position when there is one.
    QPointF position; // In the global layout; only when hasPosition.
    bool hasPosition = false;
    QPointF end; // Where a drag lets go.
    QString target; // The model's own words for what is there: "Send button".
    QString text; // What to type, the app, file or address to open, or where a window goes.
    QStringList keys; // As Input::parseCombination() gives them, or those of a Binds::Bind.
    int amount = 0; // Wheel notches down (or right when horizontal), or milliseconds to wait.
    bool horizontal = false;
    QString window; // The address of the window to focus, close or move.
    // What the model says this does to the world: "", "send", "publish",
    // "delete", "pay", "install", "credentials", "settings", "other".
    QString risk;

    bool usesPointer() const {
        return type == Click || type == DoubleClick || type == RightClick || type == MiddleClick || type == Hover
            || type == Drag || type == Scroll;
    }
};

// Something drawn on the desktop to show the user where to look.
struct Mark {
    QString shape; // circle, box, arrow, or note.
    QString color; // red, green…; empty for the theme's own.
    QRect box;
    QString label;
    int number = 0; // For a sequence; 0 shows none.
};

Q_DECLARE_METATYPE(Window)
Q_DECLARE_METATYPE(Observation)
Q_DECLARE_METATYPE(Action)
