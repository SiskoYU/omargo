// Prints what Accessibility reads from one window, and how long it took, for
// trying it by hand on real apps. It only looks: nothing is pressed or typed.
//
//   a11y_probe <pid> <x,y,width,height> [title] [at:x,y] [times:n] [budget:ms] [limit:n]
#include "accessibility.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <algorithm>
#include <cstdio>

namespace {

void print(const Element &element) {
    const QRect &box = element.box;
    std::printf("%3d %-14s %-40s %d,%d %dx%d%s%s%s%s%s%s\n", element.id, qPrintable(element.role),
                qPrintable('"' + element.name + '"'), box.x(), box.y(), box.width(), box.height(),
                element.value.isEmpty() ? "" : qPrintable(" = \"" + element.value + '"'), element.enabled ? "" : " disabled",
                element.focused ? " focused" : "", element.editable ? " editable" : "", element.password ? " password" : "",
                element.checked ? " checked" : "");
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QStringList place = args.value(2).split(',');
    if (place.size() != 4) {
        std::fprintf(stderr, "a11y_probe <pid> <x,y,width,height> [title] [at:x,y] [times:n] [budget:ms] [limit:n]\n");
        return 2;
    }
    Window window;
    window.address = "0x1";
    window.pid = args.value(1).toLongLong();
    window.geometry = QRect(place[0].toInt(), place[1].toInt(), place[2].toInt(), place[3].toInt());
    int times = 1, budget = 250, limit = 160;
    QStringList points;
    for (const QString &arg : args.mid(3)) {
        const QString rest = arg.section(':', 1);
        if (arg.startsWith("at:"))
            points << rest;
        else if (arg.startsWith("times:"))
            times = rest.toInt();
        else if (arg.startsWith("budget:"))
            budget = rest.toInt();
        else if (arg.startsWith("limit:"))
            limit = rest.toInt();
        else
            window.title = arg;
    }

    Accessibility accessibility;
    QElapsedTimer timer;
    timer.start();
    Accessibility::Result result = accessibility.read(window, budget, limit);
    const double first = timer.nsecsElapsed() / 1e6;
    for (const Element &element : std::as_const(result.elements))
        print(element);
    std::printf("%lld elements, first read %.1f ms%s%s\n", qlonglong(result.elements.size()), first,
                result.broken ? ", bus broken" : "", result.note.isEmpty() ? "" : qPrintable(", note: " + result.note));

    QList<double> taken;
    for (int i = 0; i < times; ++i) {
        timer.restart();
        accessibility.read(window, budget, limit);
        taken << timer.nsecsElapsed() / 1e6;
    }
    std::sort(taken.begin(), taken.end());
    if (!taken.isEmpty())
        std::printf("%d more reads: median %.1f ms, slowest %.1f ms\n", times, taken[taken.size() / 2], taken.last());

    // Every element has to be found again, or a click on it would be refused.
    taken.clear();
    int lost = 0;
    for (const Element &element : std::as_const(result.elements)) {
        timer.restart();
        const Element now = accessibility.refresh(element, window);
        taken << timer.nsecsElapsed() / 1e6;
        if (!now.isValid() || now.box != element.box || now.password != element.password || now.value != element.value) {
            ++lost;
            std::printf("changed on refresh: ");
            print(element);
        }
    }
    std::sort(taken.begin(), taken.end());
    if (!taken.isEmpty())
        std::printf("refresh: median %.2f ms, slowest %.2f ms, %d of %lld changed\n", taken[taken.size() / 2], taken.last(), lost,
                    qlonglong(taken.size()));

    for (const QString &point : std::as_const(points)) {
        timer.restart();
        const Element element = accessibility.at(QPoint(point.section(',', 0, 0).toInt(), point.section(',', 1).toInt()), window);
        std::printf("at %s, %.2f ms: ", qPrintable(point), timer.nsecsElapsed() / 1e6);
        if (element.isValid())
            print(element);
        else
            std::printf("nothing\n");
    }
    return 0;
}
