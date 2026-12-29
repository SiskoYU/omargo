#pragma once

#include <QCoreApplication>
#include <QList>
#include <QString>

#include <functional>
#include <memory>
#include <optional>

#include "types.h"

// What the accessibility tree says is in a window, over D-Bus. Never through
// libatspi: that aborts the whole program when its bus is unreachable.
//
// Every call blocks for at most its budget, so this belongs on a worker thread,
// and always the same one. An app that doesn't answer costs its budget once,
// not the task.
class Accessibility {
    Q_DECLARE_TR_FUNCTIONS(Accessibility)

public:
    struct Result {
        QList<Element> elements;
        // What a web page has out of view, nearest first in, and top to bottom.
        // The boxes are where these would be if the window went on.
        QList<Element> beyond;
        bool moreBeyond = false; // And that isn't all of it.
        // The app answered in time, and all there is fits in the list.
        bool complete = false;
        // Why it isn't: the app took too long, or there is more than fits.
        bool slow = false, many = false;
        // Why there is nothing, in words a user understands; empty when the
        // window just has no tree.
        QString note;
        // The accessibility bus itself is unreachable, which repair() may fix.
        bool broken = false;
    };

    // Tests pass their own bus address; the default asks the session bus.
    explicit Accessibility(const QString &busAddress = {});
    ~Accessibility();
    Accessibility(const Accessibility &) = delete;
    Accessibility &operator=(const Accessibility &) = delete;

    // The controls and texts on show in a window, top to bottom, with boxes in
    // the global layout, clipped to the window. At most limit of them, and at
    // most further of what a web page has out of view.
    Result read(const Window &window, int budget = 250, int limit = 160, int further = 0);

    // Only what things on show in a window are called, all of them, to see whether
    // something has come up. Asks for nothing that is in a field. Complete is
    // never true of a window that has no tree.
    Result names(const Window &window, int budget = 250);

    // The same element as it is now, right before it is used. Invalid when it
    // is gone, or has become something else.
    Element refresh(const Element &element, const Window &window, int budget = 120);

    // Scrolls to an element, and says where it is once that has come to rest.
    Element bring(const Element &element, const Window &window, int budget = 1500);

    // Gives an element the keyboard. Invalid when the app doesn't say that it has it.
    Element enter(const Element &element, const Window &window, int budget = 1200);
    // The name of what would get a click on this instead, if anything would. Only
    // web pages know.
    std::optional<QString> over(const Element &element, const Window &window, int budget = 120);

    // What these hold now, also where they aren't in view. One that is gone is invalid.
    QList<Element> again(const QList<Element> &elements, const Window &window, int budget = 250);

    // The element under a point of the global layout, or an invalid one.
    Element at(const QPoint &point, const Window &window, int budget = 120);

    // What an open menu of the app has at a point, also outside its window, where
    // no list of windows has it. Unset when there is none there, and an invalid
    // element when one is open and what it has there can't be told.
    std::optional<Element> menuAt(const QPoint &point, const Window &window, int budget = 200);

    // Tells apps that somebody wants to know what is in their windows. Chromium and
    // Chrome only ask when their first window opens, and never again until they are
    // closed for good, so this has to be said before that.
    static void announce();

    // Restarts the user's accessibility bus service. Only on the user's say-so.
    // That takes a moment, so done hears later how it went, with an empty text
    // when it worked, and not at all when asker is gone by then.
    static void repair(QObject *asker, std::function<void(const QString &error)> done);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
