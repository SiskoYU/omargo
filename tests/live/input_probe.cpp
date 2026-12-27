// Moves, clicks, types and scrolls once, for trying the input module by hand
// inside a nested compositor. Never run it on a desktop in use.
#include "waylandinput.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <cstdio>

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    WaylandInput input;
    QElapsedTimer timer;
    timer.start();
    if (!input.ready()) {
        std::fprintf(stderr, "%s\n", qPrintable(input.error()));
        return 1;
    }
    std::printf("ready %lldms\n", timer.restart());
    const QStringList args = app.arguments();
    const QStringList size = args.value(1).split('x');
    const QRect layout(0, 0, size.value(0).toInt(), size.value(1).toInt());
    for (int i = 2; i < args.size(); ++i) {
        const QString verb = args[i].section(':', 0, 0), rest = args[i].section(':', 1);
        timer.restart();
        bool ok = true;
        if (verb == "move")
            input.moveTo(QPointF(rest.section(',', 0, 0).toDouble(), rest.section(',', 1).toDouble()), layout);
        else if (verb == "click") {
            input.button(Input::Left, true);
            input.button(Input::Left, false);
        } else if (verb == "type")
            ok = input.type(rest, [](uint) { return true; });
        else if (verb == "key")
            ok = input.combination(Input::parseCombination(rest));
        else if (verb == "scroll")
            input.scroll(0, rest.toInt());
        else if (verb == "sleep")
            QThread::msleep(rest.toULong());
        std::printf("%s %s %lldus\n", qPrintable(args[i]), ok ? "ok" : "FAILED", timer.nsecsElapsed() / 1000);
    }
    return 0;
}
