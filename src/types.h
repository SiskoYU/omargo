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
#include <QTransform>

#include <tuple>

#include "coordinates.h"
#include "way.h"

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
    // On Omarchy every monitor has workspaces 1 to 10 of its own, and Hyprland
    // numbers them on: those of block 1 are its 11 to 20. Below 0 is not known.
    int block = -1;
};

struct Window {
    // What identifies it: an address can be reused, so all three must match.
    QString address;
    QString stableId;
    qint64 pid = 0;

    QString appClass;
    // Of the app it belongs to, for a window that only carries the name of what runs that
    // app: Pinta asks "Save changes?" in one that calls itself dotnet.
    QString ownerClass = {};
    QString title;
    // What the launcher calls the app, once somebody looked that up.
    QString appName = {};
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
    const QString &itsApp() const { return ownerClass.isEmpty() ? appClass : ownerClass; }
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
    bool namedByValue = false; // It is called what is in it, as a dropdown of Qt is.
    QStringList choices; // What a dropdown has to pick from, when it says so.
    bool lastOnShow = false; // Of a list that has more rows below this one.
    bool ofMoreLines = false; // What is in it, also when the app doesn't say that it has room for them. The value has them as one.
    // Where to ask about it again.
    QString bus;
    QString path;

    bool isValid() const { return id > 0; }
    // What is written or picked in it. A value that is the name as well is only kept as that,
    // unless it was read to its end.
    QString contents() const { return namedByValue && value.isEmpty() ? name : value; }
    // All cells of a spreadsheet together: the keyboard stays in it.
    bool isSheet() const { return role == "spreadsheet"; }
    bool canBePressed() const {
        return role == "button" || role == "toggle button" || role == "link" || role == "checkbox" || role == "radio button" || role == "switch"
            || role == "tab" || role == "menu item";
    }
};

// One look at the desktop: a picture, the part of the desktop it shows, and
// what the accessibility tree says is in the window in front.
struct Observation {
    // As the model gets it, and the same picture at full size, for a closer look.
    QImage image;
    QByteArray encoded;
    QString mimeType;
    // For who can take more than the model in use, when that gets a smaller one.
    QByteArray larger;
    QByteArray forOthers() const { return larger.isEmpty() ? encoded : larger; }
    QImage full;
    QRect region;
    Window window;
    QList<Window> windows;
    QList<Monitor> monitors;
    QList<Element> elements;
    // Nothing was left out of that list for want of time or room.
    bool complete = false;
    // Which of the two it was, when something was.
    bool tooSlow = false, tooMany = false;
    // The menu or panel of the desktop that lay over the windows, by the name it
    // gives itself. The elements are of the window under it.
    QString overlay;
    // What a web page has above and below the part that shows. Their numbers go
    // on from those of the elements, and their boxes are where they would be,
    // outside the window: nothing can be pressed there before it is brought into view.
    QList<Element> beyond;
    bool moreBeyond = false; // And that isn't all of it.
    // The accessibility bus is down, which the user can have repaired.
    bool accessibilityBroken = false;
    // Whether anything looks different from the time before.
    bool changed = true;
    // The same for the same pixels of the window in front, to know it by when it is back.
    // Empty when that isn't known.
    QByteArray print;
    // Omargo's own arrow, which is in the picture.
    QRect arrow;
    QDateTime taken;
    // How the model is told about places in this picture, and answers with them.
    Units units = Units::Pixels;

    bool isValid() const { return !image.isNull() && !region.isEmpty(); }
    // The middle of a pixel of the picture.
    QPointF toDesktop(const QPointF &pixel) const {
        if (!isValid())
            return {};
        return QPointF(region.x() + (pixel.x() + 0.5) * region.width() / image.width(),
                       region.y() + (pixel.y() + 0.5) * region.height() / image.height());
    }
    // An area of the picture, from edge to edge.
    QRectF toDesktop(const QRectF &pixels) const {
        if (!isValid())
            return {};
        const qreal sx = qreal(region.width()) / image.width(), sy = qreal(region.height()) / image.height();
        return {region.x() + pixels.x() * sx, region.y() + pixels.y() * sy, pixels.width() * sx, pixels.height() * sy};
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
    const Element *elementOutOfView(int id) const {
        for (const Element &candidate : beyond)
            if (candidate.id == id)
                return &candidate;
        return nullptr;
    }
    // Either of them.
    const Element *known(int id) const {
        const Element *here = element(id);
        return here ? here : elementOutOfView(id);
    }
};

// One thing to do, as the model or an instant command asked for it.
struct Action {
    enum Type { Invalid, Click, DoubleClick, RightClick, MiddleClick, Hover, Drag, Scroll, Type_, Key, Open, Focus, CloseWindow, MoveWindow, Shortcut, Wait,
                // What a form is filled in with: the keyboard to a field, a choice from a
                // dropdown by its name, and reading back what all the fields hold.
                Enter, Choose, Verify };

    Type type = Invalid;
    int element = 0; // Preferred over a position when there is one.
    QPointF position; // In the global layout; only when hasPosition.
    bool hasPosition = false;
    QPointF end; // Where a drag lets go.
    QString target; // The model's own words for what is there: "Send button".
    int field = 0; // The control that a text is for, also when a click before it has already gone there.
    QString text; // What to type, the app, file or address to open, or where a window goes.
    QStringList keys; // As Input::parseCombination() gives them, or those of a Binds::Bind.
    QString own; // Shortcut: no keys, but something Omargo has the desktop do. See Binds::Bind.
    int amount = 0; // Wheel notches down (or right when horizontal), or milliseconds to wait.
    bool horizontal = false;
    QString window; // The address of the window to focus, close or move.
    // What the model says this does to the world: "", "send", "publish",
    // "delete", "pay", "install", "credentials", "settings", "other".
    QString risk;
    // Type_: new lines in the middle go in with Shift, which sends nothing.
    bool softLines = false;
    // One of the things a step that fills in a form is made of. The model wrote
    // one step, so it hears of one.
    bool filling = false;
    // Verify: what each field has to hold by then, by its number.
    QList<QPair<int, QString>> expected;
    QStringList words; // Wait: goes on at the first of these that comes up,
    QStringList gone; // or when none of these is there any more.
    // Click: on what the wait before it was for, which has no number yet.
    bool awaited = false;
    // Wait, and the click after it: the model wrote only the click, with no more than a name.
    bool byName = false;

    bool usesPointer() const {
        return type == Click || type == DoubleClick || type == RightClick || type == MiddleClick || type == Hover
            || type == Drag || type == Scroll;
    }
};

// Something drawn on the desktop to show the user where to look.
struct Mark {
    QString shape; // circle, box, arrow, note or highlight; pen and model are drawn, and point at nothing.
    QString color; // red, green…; empty for the theme's own.
    QRect box;
    QString label;
    int number = 0; // For a sequence; 0 shows none.
    bool listed = false; // Its label goes in a list at the side, and only its number is there.
    // pen: where it goes, and how.
    QList<QPoint> line;
    int thick = 5;
    bool closed = false, filled = false, straight = false, arrow = false;
    QJsonObject model; // model: as Scene reads it.
    // What is drawn can be gone on with: by what the AI calls it, and it is the same one on
    // the screen for as long as it has the same number.
    QString name;
    int id = 0;
    bool about = false; // It belongs to what is on the screen there, and goes with that.
    Way way; // For what moves. All that goes together has the same one.
    // The way it was on before, and until when: what the AI says can be about a picture of then.
    // And how its places were told anew at that moment.
    Way was;
    qint64 until = 0;
    QTransform anew;

    // Whatever it is called, and wherever it goes.
    bool looksLike(const Mark &other) const {
        const auto all = [](const Mark &mark) {
            return std::tie(mark.shape, mark.color, mark.box, mark.label, mark.number, mark.listed, mark.line, mark.thick, mark.closed, mark.filled, mark.straight, mark.arrow, mark.model, mark.about);
        };
        return all(*this) == all(other);
    }
};

Q_DECLARE_METATYPE(Window)
Q_DECLARE_METATYPE(Observation)
Q_DECLARE_METATYPE(Action)
