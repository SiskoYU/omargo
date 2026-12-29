#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QStringList>
#include <QTimer>

#include <optional>

#include "engine.h"

// Finds out in one small task whether a model can do Omargo's work: it gets a
// made-up picture of a window with three buttons, and has to press one of them.
// When it doesn't, it gets a second task without a picture, which tells whether
// the picture or the pressing is what it can't do.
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
};
