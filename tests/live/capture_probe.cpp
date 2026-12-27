// capture_probe out-directory: takes each monitor and the window in front, says
// how long that took, and saves them. For the nested compositor; on a real
// desktop give "-" as the directory, which saves nothing. With
// "compare <monitor>" it reads grim's picture of that monitor from standard
// input and says how much the two differ, for each way up.

#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QTextStream>
#include <QTransform>

#include "capture.h"
#include "hyprland.h"

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QTextStream out(stdout);
    const QString directory = app.arguments().value(1, "-");
    Hyprland hyprland;
    Capture capture;
    if (directory == "compare") {
        QFile in;
        if (!in.open(stdin, QIODevice::ReadOnly))
            return 1;
        const QImage theirs = QImage::fromData(in.readAll()).convertToFormat(QImage::Format_RGB32);
        const QImage ours = capture.monitor(app.arguments().value(2));
        for (int turn = 0; turn < 360; turn += 90) {
            const QImage turned = ours.transformed(QTransform().rotate(turn)).convertToFormat(QImage::Format_RGB32);
            qint64 sum = 0, count = 0;
            for (int y = 0; y < qMin(theirs.height(), turned.height()); y += 7)
                for (int x = 0; x < qMin(theirs.width(), turned.width()); x += 7, ++count)
                    sum += qAbs(qGray(theirs.pixel(x, y)) - qGray(turned.pixel(x, y)));
            out << "turned " << turn << ": " << turned.width() << 'x' << turned.height() << " against " << theirs.width() << 'x'
                << theirs.height() << ", mean difference " << qreal(sum) / qMax<qint64>(1, count) << '\n';
        }
        return 0;
    }
    QElapsedTimer clock;
    for (int round = 0; round < 3; ++round) {
        for (const Monitor &monitor : hyprland.monitors()) {
            clock.start();
            const QImage picture = capture.monitor(monitor.name);
            const qreal took = clock.nsecsElapsed() / 1e6;
            out << monitor.name << ' ' << monitor.geometry.width() << 'x' << monitor.geometry.height() << " picture "
                << picture.width() << 'x' << picture.height() << " format " << picture.format() << ' ' << took << " ms " << capture.error() << '\n';
            if (directory != "-")
                picture.save(directory + "/" + monitor.name + ".png");
        }
        const QList<Window> windows = hyprland.windows();
        if (!windows.isEmpty()) {
            clock.start();
            const QImage picture = capture.window(windows.first().stableId);
            out << "window " << windows.first().geometry.width() << 'x' << windows.first().geometry.height() << " picture "
                << picture.width() << 'x' << picture.height() << ' ' << clock.nsecsElapsed() / 1e6 << " ms " << capture.error() << '\n';
            if (directory != "-")
                picture.save(directory + "/window.png");
        }
    }
    return 0;
}
