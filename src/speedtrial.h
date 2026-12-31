#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QVariantMap>

#include <functional>

#include "engine.h"
#include "compact.h"
#include "modeltrial.h"
#include "presstest.h"

// How soon a model begins with a request, how soon it is ready, and whether it did what was
// asked. It gets the same made-up requests as any other, the way the user's own go: with all
// that Omargo tells an AI, one after the other in one conversation, and the program behind
// it running already. A model on a server of the user's own gets them the way Assistant
// asks those. Nothing in it is the user's, and nothing it does happens anywhere.
class SpeedTrial : public QObject {
    Q_OBJECT

public:
    struct Setup {
        std::function<Engine *()> make;
        bool local = false;
        ModelTrial::Load load = {}; // Before the first request, where that can be asked.
    };
    struct Score {
        int asked = 0, right = 0;  // About controls it has a list of.
        int aimed = 0, hit = 0;    // At something that is only in the picture.
        int late = 0;
        QList<qint64> first, whole; // Of every request that got that far, in ms.
        QList<qint64> found;        // Of those in "first", the ones about something in the picture.
        qint64 started = -1;        // Or how long it took to load. -1: nothing had to start.

        // "first", "fastest", "slowest", "found" and "whole" in seconds, where "first",
        // "found" and "whole" are the middle one of all. 0 when there was none.
        QVariantMap map() const;
    };
    static constexpr int requests = 8;

    explicit SpeedTrial(const Setup &setup, QObject *parent = nullptr);

    void start(int limit = 60000);
    int at() const { return m_at; }
    const Score &score() const { return m_score; }
    // Of the request about a picture that is going on.
    const PressTest::Shop &shop() const { return m_shop; }

signals:
    void progress();
    // Once. A problem says why there is no more of it.
    void finished(const QString &problem);

private:
    enum Kind { Control, Colour, Place };
    struct Request {
        Kind kind;
        int number = 0; // Which one of ModelTrial's.
    };
    static QList<Request> all();

    void next();
    void ask();
    void called(const QString &callId, const QString &name, const QJsonObject &arguments);
    void change(const QJsonObject &call);
    void over(bool late = false);
    void end(const QString &problem);
    qint64 since() const { return m_clock.elapsed(); }

    Setup m_setup;
    Score m_score;
    Engine *m_engine = nullptr;
    int m_at = 0, m_limit = 60000;
    bool m_over = false;

    // Of the request that is going on.
    Request m_request{Control};
    ModelTrial::Choice m_wanted;
    PressTest::Shop m_shop;
    Observation m_seen;
    Compact::Task m_compact;
    QElapsedTimer m_clock;
    bool m_open = false, m_did = false;
    int m_calls = 0, m_serial = 0, m_lateInARow = 0, m_badInARow = 0;
};
