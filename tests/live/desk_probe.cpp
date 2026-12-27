// Tries the desktop side for real, in the nested compositor only: a look with
// timings, a click and some typing, and whether the user's own input is told
// apart from Omargo's.
// desk_probe look | act x,y text | key combination | watch seconds | shortcut seconds
// desk_probe private seconds [file]: keeps looking and counts what is still to
// be seen of a private window painted #ff00ff.

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#include <memory>

#include "eyes.h"
#include "hands.h"
#include "hyprland.h"
#include "settings.h"
#include "shortcut.h"
#include "takeover.h"
#include "waylandinput.h"

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QTextStream out(stdout);
    const QStringList arguments = app.arguments();
    const QString what = arguments.value(1);
    Hyprland hyprland;
    hyprland.follow();
    Eyes eyes(&hyprland);
    Hands hands([] { return std::make_unique<WaylandInput>(); });
    Takeover takeover(&hyprland);
    QTemporaryDir directory;
    Settings settings(directory.path() + "/settings.json");
    Shortcut shortcut(&hyprland, &settings);
    const auto say = [&out](const QString &text) { out << text << Qt::endl; };
    QObject::connect(&takeover, &Takeover::escape, [&] { say("user: escape"); });
    QObject::connect(&takeover, &Takeover::mouse, [&] { say("user: mouse"); });
    QObject::connect(&takeover, &Takeover::key, [&] { say("a key"); });
    QObject::connect(&shortcut, &Shortcut::down, [&] { say("shortcut down"); });
    QObject::connect(&shortcut, &Shortcut::up, [&] { say("shortcut up"); });

    int rounds = 5;
    std::function<void()> look = [&] {
        auto *clock = new QElapsedTimer;
        clock->start();
        Eyes::Request request;
        request.settle = rounds == 1;
        eyes.look(request, [&, clock](const Observation &seen, const QString &error) {
            say(QString("%1 ms, picture %2x%3 %4 KB, %5 elements, changed %6 %7")
                    .arg(clock->nsecsElapsed() / 1e6, 0, 'f', 1).arg(seen.image.width()).arg(seen.image.height())
                    .arg(seen.encoded.size() / 1024).arg(seen.elements.size()).arg(seen.changed).arg(error));
            delete clock;
            if (--rounds > 0)
                look();
            else
                app.quit();
        });
    };

    QTimer::singleShot(200, [&] {
        if (what == "look") {
            look();
        } else if (what == "private") {
            auto *clock = new QElapsedTimer;
            clock->start();
            auto again = std::make_shared<std::function<void()>>();
            *again = [&, clock, again] {
                Eyes::Request request;
                request.privateApps = settings.privateApps();
                request.lossless = true;
                eyes.look(request, [&, clock, again](const Observation &seen, const QString &error) {
                    qint64 count = 0;
                    for (int y = 0; y < seen.full.height(); ++y)
                        for (int x = 0; x < seen.full.width(); ++x) {
                            const QRgb pixel = seen.full.pixel(x, y);
                            count += qRed(pixel) > 200 && qBlue(pixel) > 200 && qGreen(pixel) < 60;
                        }
                    say(QString("%1 ms: %2 private pixels of %3x%4 %5").arg(clock->elapsed()).arg(count).arg(seen.full.width()).arg(seen.full.height()).arg(error));
                    if (!arguments.value(3).isEmpty())
                        seen.full.save(arguments.value(3));
                    if (clock->elapsed() > arguments.value(2).toInt() * 1000)
                        app.quit();
                    else
                        QTimer::singleShot(5, &app, *again);
                });
            };
            (*again)();
        } else if (what == "act") {
            const QStringList at = arguments.value(2).split(',');
            takeover.watch(Takeover::Everything);
            Hands::Step click;
            click.action.type = Action::Click;
            click.position = QPointF(at.value(0).toDouble(), at.value(1).toDouble());
            click.hasPosition = true;
            click.layout = Hyprland::layout(hyprland.monitors());
            click.speed = "balanced";
            Hands::Step type;
            type.action.type = Action::Type_;
            type.action.text = arguments.value(3);
            auto *clock = new QElapsedTimer;
            clock->start();
            QObject::connect(&hands, &Hands::finished, [&, clock, type, typed = false](Hands::Outcome outcome, const QString &error) mutable {
                say(QString("step ended %1 after %2 ms %3").arg(int(outcome)).arg(clock->restart()).arg(error));
                if (!typed)
                    hands.perform(type);
                else
                    QTimer::singleShot(200, &app, &QCoreApplication::quit);
                typed = true;
            });
            hands.perform(click);
        } else if (what == "key") {
            takeover.watch(Takeover::Everything);
            Hands::Step key;
            key.action.type = Action::Key;
            key.action.keys = Input::parseCombination(arguments.value(2));
            QObject::connect(&hands, &Hands::finished, [&](Hands::Outcome outcome, const QString &error) {
                say(QString("step ended %1 %2").arg(int(outcome)).arg(error));
                QTimer::singleShot(200, &app, &QCoreApplication::quit);
            });
            hands.perform(key);
        } else {
            if (what == "watch")
                takeover.watch(Takeover::Everything);
            say("problem: " + shortcut.problem());
            QTimer::singleShot(arguments.value(2).toInt() * 1000, &app, &QCoreApplication::quit);
        }
    });
    const int code = app.exec();
    takeover.watch(Takeover::Nothing);
    return code;
}
