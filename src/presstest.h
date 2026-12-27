#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QStringList>
#include <QTimer>

#include "engine.h"

// Finds out in one small task whether a model can do Omargo's work: it gets a
// made-up picture of a window with three buttons, and has to press one of them.
// When it doesn't, it gets a second task without a picture, which tells whether
// the picture or the pressing is what it can't do.
class PressTest : public QObject {
    Q_OBJECT

public:
    struct Scene {
        QImage picture;
        QStringList names;
        QList<QRect> buttons;
        int wanted = 0;
    };

    // Takes the engine over. It should be one of its own, without a conversation.
    explicit PressTest(Engine *engine, QObject *parent = nullptr);

    void start(int limit = 60000);
    const Scene &scene() const { return m_scene; }
    static Scene draw();

signals:
    // Once.
    void finished(bool ok, const QString &message);

private:
    void pressed(const QString &callId, const QString &name, const QJsonObject &arguments);
    void gaveUp();
    void end(bool ok, const QString &message);

    Engine *m_engine;
    Scene m_scene;
    QElapsedTimer m_clock;
    QTimer m_limit;
    // The task without a picture has begun.
    bool m_second = false;
    bool m_done = false;
};
