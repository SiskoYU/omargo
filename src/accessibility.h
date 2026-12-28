#pragma once

#include <QCoreApplication>
#include <QList>
#include <QString>

#include <functional>
#include <memory>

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
        // The app answered in time, and all there is fits in the list.
        bool complete = false;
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
    // the global layout, clipped to the window. At most limit of them.
    Result read(const Window &window, int budget = 250, int limit = 160);

    // The same element as it is now, right before it is used. Invalid when it
    // is gone, or has become something else.
    Element refresh(const Element &element, const Window &window, int budget = 120);

    // The element under a point of the global layout, or an invalid one.
    Element at(const QPoint &point, const Window &window, int budget = 120);

    // Restarts the user's accessibility bus service. Only on the user's say-so.
    // That takes a moment, so done hears later how it went, with an empty text
    // when it worked, and not at all when asker is gone by then.
    static void repair(QObject *asker, std::function<void(const QString &error)> done);
    static bool repair(QString *error = nullptr);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
