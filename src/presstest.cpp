#include "presstest.h"

#include <QBuffer>
#include <QJsonArray>
#include <QLocale>
#include <QPainter>
#include <QRandomGenerator>
#include <QtMath>

#include "tools.h"

namespace {

// Not square, and not a thousand pixels in any direction: a model that answers
// in thousandths of the picture when it was asked for pixels has to miss here
// as well.
const QSize kPicture(1280, 800);
const QSize kButton(190, 64);

// Models give numbers as text now and then.
bool number(const QJsonValue &value, qreal *result) {
    bool ok = value.isDouble();
    *result = ok ? value.toDouble() : value.toString().toDouble(&ok);
    return ok;
}

QJsonArray tools(Units units) {
    const auto position = [units](const char *axis) {
        return QJsonObject{{"type", "number"},
                           {"description", units == Units::Normalized
                                ? QStringLiteral("Normalized %1 coordinate on a 0 to 1000 scale, measured from the top left.").arg(axis)
                                : QStringLiteral("In pixels of the picture, from its top left corner.")}};
    };
    return {QJsonObject{{"name", "press"},
                        {"description", "Presses the mouse button at this point of the picture."},
                        {"parameters", QJsonObject{{"type", "object"},
                                                   {"properties", QJsonObject{{"x", position("x")}, {"y", position("y")}}},
                                                   {"required", QJsonArray{"x", "y"}},
                                                   {"additionalProperties", false}}}}};
}

} // namespace

PressTest::PressTest(Engine *engine, QObject *parent) : PressTest(engine, draw(), parent) {}

PressTest::PressTest(Engine *engine, const Scene &scene, QObject *parent) : QObject(parent), m_engine(engine), m_scene(scene) {
    engine->setParent(this);
    m_limit.setSingleShot(true);
    connect(&m_limit, &QTimer::timeout, this, [this] {
        end(TimedOut, tr("There was no answer within a minute. Try again: a model that has to be loaded first takes long the first time."));
    });
    connect(engine, &Engine::toolCall, this, [this](const QString &callId, const QString &name, const QJsonObject &arguments) {
        m_asked ? acted(callId, name, arguments) : pressed(callId, name, arguments);
    });
    connect(engine, &Engine::sentOff, this, [this] {
        // Only the first time: after that it has started.
        if (m_first < 0 && m_started == 0)
            m_started = m_clock.elapsed();
    });
    connect(engine, &Engine::turnFinished, this, &PressTest::gaveUp);
    connect(engine, &Engine::failed, this, [this](Engine::Problem problem, const QString &message) {
        m_outOfReach = isOnTheWay(problem);
        m_brokeDown = m_engine->brokeDown();
        // It did what was asked. What came after that is an extra.
        if (m_first >= 0)
            return passed();
        // Only this one says something about the model; the rest is about the way to it.
        if (problem == Engine::Problem::Unsupported)
            gaveUp();
        else
            end(Trouble, message.isEmpty() ? tr("The model couldn't answer. Try again.") : message);
    });
}

PressTest::Scene PressTest::draw(std::optional<quint32> number) {
    QRandomGenerator random(number ? *number : QRandomGenerator::global()->generate());
    const auto pick = [&random](int from, int to) { return random.bounded(from, to); };
    Scene scene;
    scene.picture = QImage(kPicture, QImage::Format_RGB32);
    scene.picture.fill(QColor("#2e3440"));
    QPainter painter(&scene.picture);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRect window(pick(60, 180), pick(50, 130), 900, 560);
    painter.fillRect(window, QColor("#eceff4"));
    painter.fillRect(QRect(window.topLeft(), QSize(window.width(), 44)), QColor("#d8dee9"));
    QFont font = painter.font();
    font.setPixelSize(20);
    painter.setFont(font);
    painter.setPen(QColor("#2e3440"));
    painter.drawText(QRect(window.topLeft(), QSize(window.width(), 44)), Qt::AlignCenter, "Paint shop");

    QStringList names{"Apple", "Candle", "Garden", "Lemon", "Marble", "Planet", "River", "Violet"};
    font.setPixelSize(26);
    painter.setFont(font);
    // One in each third of the window, so they never touch.
    const int third = window.width() / 3;
    for (int i = 0; i < 3; ++i) {
        const QRect button(QPoint(window.x() + i * third + pick(20, third - kButton.width() - 20),
                                  window.y() + pick(80, window.height() - kButton.height() - 40)), kButton);
        scene.names << names.takeAt(pick(0, names.size()));
        scene.buttons << button;
        painter.setBrush(QColor("#5e81ac"));
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(button, 8, 8);
        painter.setPen(Qt::white);
        painter.drawText(button, Qt::AlignCenter, scene.names.last());
    }
    scene.wanted = pick(0, 3);
    return scene;
}

void PressTest::start(int limit, bool second) {
    m_maySecond = second;
    m_clock.start();
    m_limit.start(limit);
    Engine::Picture picture;
    picture.mimeType = "image/png";
    QBuffer buffer(&picture.data);
    m_scene.picture.save(&buffer, "PNG");

    m_engine->setUp("You press buttons in pictures of a screen, only by calling the tool \"press\". Never answer in words.",
                    tools(m_engine->manner().units));
    const QString about = m_engine->manner().units == Units::Normalized
        ? QStringLiteral("Use normalized coordinates from 0 to 1000 on each axis. The top left is (0,0) and the bottom right is (1000,1000).")
        : QStringLiteral("The picture is %1 pixels wide and %2 pixels high.").arg(m_scene.picture.width()).arg(m_scene.picture.height());
    m_engine->send({about + QStringLiteral(" Press the middle of the button \"%1\".").arg(m_scene.names[m_scene.wanted]), {picture}});
}

PressTest::Shop PressTest::shop(Units units) {
    Shop shop;
    Observation &window = shop.window;
    QRandomGenerator &random = *QRandomGenerator::global();
    // No name says anything about a colour, or the picture wouldn't be needed.
    QStringList names{"Basket", "Candle", "Hammer", "Letter", "Marble", "Planet", "Pocket", "Ticket"};
    QList<std::pair<QString, QColor>> colours{{"red", "#c62828"}, {"green", "#2e7d32"}, {"blue", "#1565c0"}, {"yellow", "#f9c80e"}, {"purple", "#7b1fa2"}, {"black", "#111111"}};
    window.region = QRect(QPoint(), kPicture);
    window.image = QImage(kPicture, QImage::Format_RGB32);
    window.image.fill(QColor("#f2f0ea"));
    window.window.address = "0x1";
    window.window.appClass = "paintshop";
    window.window.title = "Paint shop";
    window.window.geometry = window.region;
    window.window.focused = window.window.onScreen = true;
    window.windows << window.window;
    window.complete = true;
    window.units = units;

    QPainter painter(&window.image);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font = painter.font();
    font.setPixelSize(26);
    painter.setFont(font);
    const int wanted = random.bounded(int(colours.size()));
    for (int i = 0; !colours.isEmpty(); ++i) {
        const auto [colour, paint] = colours.takeAt(random.bounded(int(colours.size())));
        Element button;
        button.id = 4 + i * 3; // Not one after the other, so counting along isn't enough.
        button.role = "button";
        button.name = names.takeAt(random.bounded(int(names.size())));
        button.box = QRect(QPoint(110 + i % 3 * 370 + random.bounded(100), 110 + i / 3 * 190 + random.bounded(60)), kButton);
        window.elements << button;
        if (i == wanted) {
            shop.wanted = button.id;
            shop.colour = colour;
        }
        painter.setBrush(paint);
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(button.box, 8, 8);
        painter.setPen(colour == "yellow" ? Qt::black : Qt::white);
        painter.drawText(button.box, Qt::AlignCenter, button.name);
    }
    shop.circle = QRect(120 + random.bounded(900), 560 + random.bounded(90), 90, 90);
    painter.setBrush(Qt::white);
    painter.setPen(QPen(QColor("#5a3e36"), 5));
    painter.drawEllipse(shop.circle.adjusted(3, 3, -3, -3));
    painter.end();
    window.full = window.image;
    window.mimeType = "image/png";
    QBuffer buffer(&window.encoded);
    window.image.save(&buffer, "PNG");
    return shop;
}

void PressTest::ask(const QString &name, int limit) {
    m_asked = true;
    m_name = name;
    m_shop = shop(m_engine->manner().units);
    m_clock.start();
    m_limit.start(limit);
    // As Assistant has it for an AI elsewhere, without anything of the user's.
    m_engine->setUp(Tools::instructions({}, {}, {}, m_shop.window.units), Tools::definitions(m_shop.window.units));
    m_engine->send({m_shop.press() + "\n\n" + Tools::describe(m_shop.window, {}), {{m_shop.window.encoded, m_shop.window.mimeType}}});
}

void PressTest::acted(const QString &callId, const QString &name, const QJsonObject &arguments) {
    const auto answer = [this, &callId](const QString &words) {
        m_engine->answerTool(callId, {words + "\n\n" + Tools::describe(m_shop.window, {}), {{m_shop.window.encoded, m_shop.window.mimeType}}}, true);
    };
    if (name != "act") {
        // Another look is no mistake. One that goes on looking doesn't get to it.
        if (name == "look" && ++m_looks < 4)
            return answer("This is what there is.");
        return m_first < 0 ? gaveUp() : passed();
    }
    QString error;
    const QList<Action> steps = Tools::actions(arguments, m_shop.window, &error);
    const auto click = std::find_if(steps.cbegin(), steps.cend(), [](const Action &step) { return step.usesPointer() && step.type != Action::Hover; });
    if (m_first >= 0) {
        // More of the first request says nothing about the second.
        if (!m_askedSpot)
            return answer("Done.");
        m_answeredSpot = true;
        if (click != steps.cend() && click->type == Action::Click && !click->element && click->hasPosition)
            m_spot = click->position;
        return passed();
    }
    const qint64 first = m_clock.elapsed() - m_started;
    const Element &wanted = *m_shop.window.element(m_shop.wanted);
    if (click == steps.cend() || click->type != Action::Click || (click->element ? click->element != wanted.id : !wanted.box.contains(click->position.toPoint()))) {
        m_first = first;
        end(Miss, tr("%1 answered in %2 seconds, but didn't press the %3 button. It may not see pictures well. Try again, and if it goes wrong once more, another model is safer.")
                      .arg(m_name, QLocale().toString(first / 1000.0, 'f', 1), m_shop.colour));
        return;
    }
    m_first = first;
    // Seeing where something is comes up less, and says nothing about the seconds. That is
    // asked when it is ready with this: see gaveUp().
    QTimer::singleShot(20000, this, &PressTest::passed);
    answer("Done. The button is pressed, which changes nothing in this window.");
}

void PressTest::passed() {
    if (m_outcome != Open)
        return;
    const auto seconds = [](qint64 took) { return QLocale().toString(took / 1000.0, 'f', 1); };
    QStringList said{tr("%1 works: it began after %2 seconds, with a made-up request that goes the way yours do.").arg(m_name, seconds(m_first))};
    // Less than this isn't worth a sentence.
    if (m_started >= 300)
        said << tr("Starting up took another %1 seconds, which Omargo normally does before you ask something.").arg(seconds(m_started));
    // Without an answer to it, that stays unsaid.
    if (m_answeredSpot && (!m_spot || !m_shop.isInCircle(*m_spot)))
        said << tr("It missed a spot without a name in the picture, so drawing and buttons without a name may go wrong.");
    end(Hit, said.join(' '));
}

void PressTest::pressed(const QString &callId, const QString &name, const QJsonObject &arguments) {
    qreal x = 0, y = 0;
    if (name != "press" || !number(arguments.value("x"), &x) || !number(arguments.value("y"), &y)) {
        m_engine->answerTool(callId, {"Call press with numbers for x and y.", {}}, false);
        return;
    }
    if (m_second) {
        end(NoPress, tr("This model can use tools, but it can't see pictures. Pick one that can."));
        return;
    }
    if (m_engine->proposed() > 1) {
        end(Several, tr("The model pressed more than once when it was asked for one button. Try again: if it keeps doing that, "
                        "another model is safer."));
        return;
    }
    if (m_failedAsked) {
        end(NoPress, tr("%1 can press a button, but it didn't with a request that goes the way yours do. Try again, and if it goes wrong once more, another model is safer.").arg(m_name));
        return;
    }
    const QString seconds = QLocale().toString(m_clock.elapsed() / 1000.0, 'f', 1);
    m_spot = Coordinates::point(m_engine->manner().units, {x, y}, m_scene.picture.size());
    if (m_spot && m_scene.buttons[m_scene.wanted].contains(QPoint(qFloor(m_spot->x()), qFloor(m_spot->y()))))
        end(Hit, tr("It works: the model pressed the right button in %1 seconds.").arg(seconds));
    else
        end(Miss, tr("The model answered in %1 seconds, but missed this button in a picture. It may still do well with buttons that "
                      "have a name, and those are what Omargo uses nearly always.").arg(seconds));
}

void PressTest::gaveUp() {
    if (m_outcome != Open)
        return;
    if (m_first >= 0) {
        if (std::exchange(m_askedSpot, true))
            return passed();
        // The engine is still busy with telling that it is ready.
        QTimer::singleShot(0, this, [this] {
            if (m_outcome == Open)
                m_engine->send({Shop::click() + "\n\n" + Tools::describe(m_shop.window, {}), {{m_shop.window.encoded, m_shop.window.mimeType}}});
        });
        return;
    }
    if (std::exchange(m_asked, false)) {
        // What it can't do shows when that is asked in the shortest way.
        m_failedAsked = true;
        QTimer::singleShot(0, this, [this] {
            if (m_outcome != Open)
                return;
            m_engine->reset();
            start(m_limit.remainingTime());
        });
        return;
    }
    if (m_second || !m_maySecond) {
        end(NoPress, tr("This model can't use tools, so it can't press anything. Pick one that can."));
        return;
    }
    m_second = true;
    // Not from within the engine's own signal: it may not be done with the turn.
    QTimer::singleShot(0, this, [this] {
        if (m_outcome != Open)
            return;
        m_engine->reset();
        m_engine->send({"Press the point x = 40, y = 30.", {}});
    });
}

void PressTest::end(Outcome outcome, const QString &message) {
    if (m_outcome != Open)
        return;
    m_outcome = outcome;
    m_took = m_first >= 0 ? m_first : m_clock.elapsed();
    m_timing = m_engine->timing();
    m_limit.stop();
    m_engine->disconnect(this);
    m_engine->interrupt();
    emit finished(outcome == Hit, message);
}
