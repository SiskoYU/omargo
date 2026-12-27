#include "presstest.h"

#include <QBuffer>
#include <QJsonArray>
#include <QLocale>
#include <QPainter>
#include <QRandomGenerator>

namespace {

// Not square, and not a thousand pixels in any direction: a model that answers
// in thousandths of the picture instead of pixels has to miss here as well.
const QSize kPicture(1280, 800);
const QSize kButton(190, 64);

int pick(int from, int to) { return QRandomGenerator::global()->bounded(from, to); }

// Models give numbers as text now and then.
bool number(const QJsonValue &value, qreal *result) {
    bool ok = value.isDouble();
    *result = ok ? value.toDouble() : value.toString().toDouble(&ok);
    return ok;
}

QJsonArray tools() {
    const QJsonObject position{{"type", "number"}, {"description", "In pixels of the picture, from its top left corner."}};
    return {QJsonObject{{"name", "press"},
                        {"description", "Presses the mouse button at this point of the picture."},
                        {"parameters", QJsonObject{{"type", "object"},
                                                   {"properties", QJsonObject{{"x", position}, {"y", position}}},
                                                   {"required", QJsonArray{"x", "y"}},
                                                   {"additionalProperties", false}}}}};
}

} // namespace

PressTest::PressTest(Engine *engine, QObject *parent) : QObject(parent), m_engine(engine), m_scene(draw()) {
    engine->setParent(this);
    m_limit.setSingleShot(true);
    connect(&m_limit, &QTimer::timeout, this, [this] {
        end(false, tr("There was no answer within a minute. If the model runs on this PC it may still be loading: try again."));
    });
    connect(engine, &Engine::toolCall, this, &PressTest::pressed);
    connect(engine, &Engine::turnFinished, this, &PressTest::gaveUp);
    connect(engine, &Engine::failed, this, [this](Engine::Problem problem, const QString &message) {
        // Only this one says something about the model; the rest is about the way to it.
        if (problem == Engine::Problem::Unsupported)
            gaveUp();
        else
            end(false, message.isEmpty() ? tr("The model couldn't answer. Try again.") : message);
    });
}

PressTest::Scene PressTest::draw() {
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

void PressTest::start(int limit) {
    m_clock.start();
    m_limit.start(limit);
    Engine::Picture picture;
    picture.mimeType = "image/png";
    QBuffer buffer(&picture.data);
    m_scene.picture.save(&buffer, "PNG");

    m_engine->setUp("You press buttons in pictures of a screen, only by calling the tool \"press\". Never answer in words.",
                    tools());
    m_engine->send({QString("The picture is %1 pixels wide and %2 pixels high. Press the middle of the button \"%3\".")
                        .arg(kPicture.width()).arg(kPicture.height()).arg(m_scene.names[m_scene.wanted]),
                    {picture}});
}

void PressTest::pressed(const QString &callId, const QString &name, const QJsonObject &arguments) {
    qreal x = 0, y = 0;
    if (name != "press" || !number(arguments.value("x"), &x) || !number(arguments.value("y"), &y)) {
        m_engine->answerTool(callId, {"Call press with numbers for x and y.", {}}, false);
        return;
    }
    if (m_second) {
        end(false, tr("This model can use tools, but it can't see pictures. Pick one that can."));
        return;
    }
    const QString seconds = QLocale().toString(m_clock.elapsed() / 1000.0, 'f', 1);
    if (m_scene.buttons[m_scene.wanted].contains(QPoint(qRound(x), qRound(y))))
        end(true, tr("It works: the model pressed the right button in %1 seconds.").arg(seconds));
    else
        end(false, tr("The model answered in %1 seconds, but it missed the button. It would miss on your screen as well: "
                      "pick another one.").arg(seconds));
}

void PressTest::gaveUp() {
    if (m_done)
        return;
    if (m_second) {
        end(false, tr("This model can't use tools, so it can't press anything. Pick one that can."));
        return;
    }
    m_second = true;
    // Not from within the engine's own signal: it may not be done with the turn.
    QTimer::singleShot(0, this, [this] {
        if (m_done)
            return;
        m_engine->reset();
        m_engine->send({"Press the point x = 40, y = 30.", {}});
    });
}

void PressTest::end(bool ok, const QString &message) {
    if (m_done)
        return;
    m_done = true;
    m_limit.stop();
    m_engine->disconnect(this);
    m_engine->interrupt();
    emit finished(ok, message);
}
