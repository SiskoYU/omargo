#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QStringList>
#include <QTimer>

#include <optional>

#include "engine.h"
#include "types.h"

// Finds out in one small task whether a model can do Omargo's work: it gets a
// made-up picture of a window with three buttons, and has to press one of them.
// When it doesn't, it gets a second task without a picture, which tells whether
// the picture or the pressing is what it can't do.
// asked() is the same question the way a request of the user goes: with everything Omargo
// tells an AI, all of its tools and a list of the controls. Only so do the seconds say
// something about using it, for finding a place in a picture takes some of them far longer.
class PressTest : public QObject {
    Q_OBJECT

public:
    enum Outcome { Open, Hit, Miss, Several, NoPress, TimedOut, Trouble };
    struct Scene {
        QImage picture;
        QStringList names;
        QList<QRect> buttons;
        int wanted = 0;
    };

    // Takes the engine over. It should be one of its own, without a conversation.
    // Positions go in the units the engine works in.
    explicit PressTest(Engine *engine, QObject *parent = nullptr);
    PressTest(Engine *engine, const Scene &scene, QObject *parent = nullptr);

    // A made-up window of a paint shop. One button has the colour that is asked for, which
    // is only in the picture, and one thing in it isn't in the list at all.
    struct Shop {
        Observation window;
        QString colour;
        int wanted = 0; // The number of that button.
        QRect circle;   // What isn't in the list.

        QString press() const { return QStringLiteral("Press the %1 button.").arg(colour); }
        static QString click() { return QStringLiteral("Click the white circle. It isn't in the list, so use its place in the picture."); }
        // A bit beside it still hits something of this size.
        bool isInCircle(QPointF place) const { return circle.adjusted(-8, -8, 8, 8).contains(place.toPoint()); }
    };
    static Shop shop(Units units);
    // Presses the button of a colour in that shop, and then the circle. Name is what the
    // user calls the model.
    void ask(const QString &name, int limit = 60000);
    const Shop &shop() const { return m_shop; }
    // How long the program behind the AI took to start, which it has done already when the
    // user asks something. It isn't in took().
    qint64 started() const { return m_started; }

    // Without a second task, what it can't do stays unsaid.
    void start(int limit = 60000, bool second = true);
    const Scene &scene() const { return m_scene; }
    // The same picture for the same number, and any without one.
    static Scene draw(std::optional<quint32> number = {});

    Outcome outcome() const { return m_outcome; }
    // The trouble is the way to the model, and not what the model made of it.
    bool isOutOfReach() const { return m_outOfReach; }
    // The server was there, and in trouble itself. Once can be by chance.
    bool brokeDown() const { return m_brokeDown; }
    // A server that wants a pause, or money, doesn't say anything about it either.
    static bool isOnTheWay(Engine::Problem problem) {
        return problem == Engine::Problem::Unreachable || problem == Engine::Problem::SignIn || problem == Engine::Problem::NotSetUp || problem == Engine::Problem::Limit;
    }
    qint64 took() const { return m_took; }
    // Where in the picture it pressed, once it did.
    std::optional<QPointF> spot() const { return m_spot; }
    Engine::Timing timing() const { return m_timing; }

signals:
    // Once.
    void finished(bool ok, const QString &message);

private:
    void pressed(const QString &callId, const QString &name, const QJsonObject &arguments);
    void gaveUp();
    void acted(const QString &callId, const QString &name, const QJsonObject &arguments);
    void passed();
    void end(Outcome outcome, const QString &message);

    Engine *m_engine;
    Scene m_scene;
    QElapsedTimer m_clock;
    QTimer m_limit;
    // The task without a picture has begun.
    bool m_second = false, m_maySecond = true;
    Outcome m_outcome = Open;
    bool m_outOfReach = false, m_brokeDown = false;
    qint64 m_took = 0;
    std::optional<QPointF> m_spot;
    Engine::Timing m_timing;

    // Of ask().
    bool m_asked = false, m_failedAsked = false, m_askedSpot = false, m_answeredSpot = false;
    QString m_name;
    Shop m_shop;
    int m_looks = 0;
    qint64 m_started = 0, m_first = -1;
};
