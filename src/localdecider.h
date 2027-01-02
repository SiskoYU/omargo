#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

#include "jsonrequests.h"

class Settings;

// The small model that decides on this PC itself, in Ollama: d3, which anybody may use and
// which was the best of those that were tried, see docs/providers.md. Whether it is there,
// getting it, and finding out whether it is of any use here.
//
// It has to share the graphics card with the AI of the user when that runs here as well, and
// has to be quick. Which card can do that differs too much to go by its name or its memory, so
// it is tried: both are loaded, and the small one is asked something. What comes of that is
// kept for as long as both are the same.
//
// Ollama puts the one out of memory for the other when there is no room for both, and the AI
// takes long to load. So the small one is never asked anything while it isn't loaded, and is
// loaded by itself only where there was room for both.
class LocalDecider : public QObject {
    Q_OBJECT

public:
    enum State {
        Unknown, // Nobody looked yet.
        NoOllama, // It isn't running, or isn't here.
        Missing, // Only the model isn't here.
        Fetching,
        Trying,
        Works,
        Slow, // Too slow to be of help.
        NoRoom, // Not beside the AI.
        Failed, // With what Ollama says about it.
    };
    // The AI, when that is on this PC as well.
    struct Ai {
        QString model;
        int context = 0;
        bool isElsewhere = false; // Not in Ollama, but in another program on this PC.
        QString server = {}; // Where that one is, with its "/v1".
        bool operator==(const Ai &other) const { return model == other.model && context == other.context && isElsewhere == other.isElsewhere && server == other.server; }
    };
    // Asks it something made up the way it is always asked, and says whether it understood
    // that and how long it took, in milliseconds. A problem is for the user to read.
    using Trial = std::function<void(const std::function<void(bool right, int took, const QString &problem)> &done)>;

    static const QString model;
    // What it is to download, and what it takes of a graphics card, in GB.
    static constexpr double size = 5.8, inMemory = 7.3;
    // How many choices it is given at a time. More of them go in several questions.
    static constexpr int mostChoices = 50;

    // Within: what is quick enough, in milliseconds.
    LocalDecider(Settings *settings, int within, QObject *parent = nullptr);

    void setTrial(const Trial &trial) { m_trial = trial; }
    // Something else is going on that a trial would get in the way of.
    void setBusy(const std::function<bool()> &busy) { m_isBusy = busy; }
    // What the other program with the AI wants to be told first, if anything.
    using Key = std::function<void(const std::function<void(const QString &key)> &done)>;
    void setKey(const Key &key) { m_key = key; }
    // Whether the user wants it at all. Until then it asks nothing of anybody.
    void setOn(bool on);
    // Where Ollama is, and which AI of the user is in it, if any.
    // Memory: of the graphics card, in GB, or 0 when nobody knows.
    void setPlace(const QString &address, const Ai &ai, double memory = 0);

    State state() const { return m_state; }
    bool works() const { return m_state == Works; }
    // The same in words, for the user.
    QString sentence() const;

    // Anew: tries it out also when it is known what comes of that.
    void look(bool anew = false);
    void fetch();
    void stopFetching();
    // Somebody begins to talk. It is loaded when it isn't, but not before the AI is. When Ollama
    // wasn't there the last time, it may have come since.
    void getReady();
    // How long it waits before it looks again whether that one is there, and how long
    // before it looks again for Ollama.
    void setPause(int milliseconds, int forOllama = 15000) {
        m_pause = milliseconds;
        m_pauseForOllama = forOllama;
    }

    // Answers as one of the others does: {"answers": …}, or with status 0 when it takes too
    // long, or isn't loaded: {"unloaded": true}. Who deletes what this gives back stops it, and isn't answered.
    QObject *ask(const QString &state, const QJsonObject &questions, const QByteArray &picture, int within, const JsonRequests::Done &done);

    // A question with more choices than it is given at a time as several, and one answer out of
    // what came of those.
    static QJsonObject split(const QJsonObject &questions);
    static QJsonObject joined(const QJsonObject &answers);

signals:
    void changed();

private:
    QString verdict() const { return m_digest + '|' + m_ai.model + '|' + (m_ai.isElsewhere ? m_ai.server : QString::number(m_ai.context)); }
    // What was being found out is of no use any more, and what comes of it isn't heard.
    void drop();
    void begin();
    void tryOut();
    void wakeTheOther(const std::function<void()> &then);
    void become(State state, const QString &problem = {});
    void conclude(State state, int took);
    // Asks, unless something else began in the meantime.
    void request(const char *path, const QJsonObject &body, int patience, const JsonRequests::Done &then);
    void ifBoth(const std::function<void()> &then); // Are loaded.
    void onceGone(int tries, const std::function<void()> &then);
    void judge(int left, int quickest);
    void unload();
    void afterTheAi(JsonRequests *web, int tries);
    bool isBeside() const { return !m_ai.model.isEmpty() && !m_ai.isElsewhere; }
    static QJsonObject something();
    // Whole: with nothing of it left to the processor.
    static bool isIn(const JsonAnswer &answer, const QString &model, bool whole = false);

    Settings *m_settings;
    Trial m_trial;
    std::function<bool()> m_isBusy;
    Key m_key;
    int m_within;
    double m_memory = 0;
    bool m_on = false, m_placed = false;
    State m_state = Unknown;
    QString m_address, m_digest, m_problem;
    Ai m_ai;
    int m_took = 0, m_percent = 0, m_pause = 2000, m_pauseForOllama = 15000;
    // What is found out now goes with this one.
    JsonRequests *m_web = nullptr;
    int m_round = 0;
    QElapsedTimer m_looked;
    bool m_isWanted = false; // As soon as it is known to work.
    bool m_mayBeLoaded = false; // By Omargo.
    QTimer m_later;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_fetch;
    QByteArray m_heard;
    QHash<QString, QPair<double, double>> m_pieces;
    bool m_loading = false;
};
