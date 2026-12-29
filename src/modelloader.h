#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>

class JsonRequests;
struct JsonAnswer;

// Has Ollama load a model afresh, so that it remembers nothing of what it read
// before, and finds out how much of it went on the graphics card. Any other server
// is only asked for one word, which has the model there as well. Nothing of the
// user's goes with that.
class ModelLoader : public QObject {
    Q_OBJECT

public:
    struct Loaded {
        // Nobody means that the server itself gave no answer, and Gone that the
        // model isn't on that server anymore.
        enum How { Yes, No, Nobody, Gone } how = Nobody;
        int onCard = -1; // In percent, or -1 when that isn't known.
        QString problem; // In Ollama's own words.
    };
    enum Api { Ollama, Other };
    // Says what is wrong when nothing may be sent to that model, or nothing.
    using Check = std::function<void(std::function<void(const QString &problem)> done)>;
    // The address is the one of Ollama's own API, or of the other one with its "/v1".
    ModelLoader(const QString &address, const QString &key, const QString &model, Api api = Ollama, const Check &check = {}, QObject *parent = nullptr);
    ~ModelLoader() override;

    // Says so once, however it goes, unless it is stopped or asked again first.
    void load(int context, const std::function<void(const Loaded &)> &done);
    void stop();

    // For when it is over: in memory with this much room, or out of it.
    static void leave(JsonRequests *web, const QString &address, const QString &key, const QString &model, int context);

private:
    using Then = std::function<void(const JsonAnswer &)>;
    void ask(const char *path, const QJsonObject &body, int patience, const Then &then);
    void waitUntilGone(int tries, const std::function<void()> &then);
    void loadNow(int context, const std::function<void(const Loaded &)> &done);

    QString m_address, m_key, m_model;
    Api m_api;
    Check m_check;
    // What is stopped goes with this one, also in Ollama.
    JsonRequests *m_web = nullptr;
};
