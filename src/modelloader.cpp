#include "modelloader.h"

#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include "jsonrequests.h"

namespace {

const int kAnswer = 15000;
// A large one from a slow disk takes minutes.
const int kLoad = 10 * 60 * 1000;
const int kGoneEvery = 250, kGoneTries = 80;
const char *const kKeep = "30m"; // As ChatEngine has it.

QJsonObject loadedIn(const JsonAnswer &answer, const QString &model) {
    for (const QJsonValue &value : answer.body.value("models").toArray())
        if (value["name"].toString() == model || value["model"].toString() == model)
            return value.toObject();
    return {};
}

QJsonObject emptyChat(const QString &model, int context) {
    return {{"model", model}, {"messages", QJsonArray()}, {"stream", false}, {"keep_alive", kKeep}, {"options", QJsonObject{{"num_ctx", context}}}};
}

} // namespace

ModelLoader::ModelLoader(const QString &address, const QString &key, const QString &model, Api api, const Check &check, QObject *parent)
    : QObject(parent), m_address(address), m_key(key), m_model(model), m_api(api), m_check(check) {}

ModelLoader::~ModelLoader() = default;

// This may be in the middle of an answer, so it goes right after that.
void ModelLoader::stop() {
    if (m_web)
        std::exchange(m_web, nullptr)->deleteLater();
}

// Without a body it is only a question. What comes after a stop isn't heard anymore.
void ModelLoader::ask(const char *path, const QJsonObject &body, int patience, const Then &then) {
    const auto heard = [this, web = m_web, then](const JsonAnswer &answer) {
        if (web == m_web)
            then(answer);
    };
    if (body.isEmpty())
        m_web->get(m_address + path, JsonRequests::bearer(m_key), patience, heard);
    else
        m_web->postJson(m_address + path, body, JsonRequests::bearer(m_key), patience, heard);
}

void ModelLoader::load(int context, const std::function<void(const Loaded &)> &done) {
    stop();
    m_web = new JsonRequests(this);
    if (!m_check)
        return loadNow(context, done);
    m_check([this, guard = QPointer<ModelLoader>(this), web = QPointer<JsonRequests>(m_web), context, done](const QString &problem) {
        if (!guard || !web || web != m_web)
            return;
        if (problem.isEmpty())
            loadNow(context, done);
        else
            done({Loaded::Gone, -1, problem});
    });
}

void ModelLoader::loadNow(int context, const std::function<void(const Loaded &)> &done) {
    if (m_api == Other) {
        // What is wrong with it the first task finds out, and says better.
        ask("/chat/completions", {{"model", m_model}, {"messages", QJsonArray{QJsonObject{{"role", "user"}, {"content", "Hi"}}}}, {"max_tokens", 1}}, kLoad,
            [done](const JsonAnswer &answer) { done({answer.status == 0 ? Loaded::Nobody : Loaded::Yes, -1, {}}); });
        return;
    }
    // Ollama may only get to this once it is done loading that model for somebody else.
    ask("/api/generate", {{"model", m_model}, {"keep_alive", 0}}, kLoad, [this, context, done](const JsonAnswer &answer) {
        if (answer.status == 0)
            return done({});
        waitUntilGone(kGoneTries, [this, context, done] {
            ask("/api/chat", emptyChat(m_model, context), kLoad, [this, context, done](const JsonAnswer &answer) {
                if (!answer.ok())
                    return done({answer.status == 0 ? Loaded::Nobody : Loaded::No, -1, answer.body.value("error").toString()});
                ask("/api/ps", {}, kAnswer, [this, context, done](const JsonAnswer &answer) {
                    const QJsonObject now = loadedIn(answer, m_model);
                    const double size = now.value("size").toDouble();
                    // Somebody else may have asked for it in the meantime, with other room. An
                    // older Ollama doesn't say how much room it has.
                    const bool same = now.value("context_length").toInt(context) == context;
                    done({Loaded::Yes, size > 0 && same ? qRound(100 * now.value("size_vram").toDouble() / size) : -1, {}});
                });
            });
        });
    });
}

void ModelLoader::waitUntilGone(int tries, const std::function<void()> &then) {
    ask("/api/ps", {}, kAnswer, [this, tries, then](const JsonAnswer &answer) {
        // One that stays anyway is only quicker with what it still remembers.
        if (tries <= 0 || loadedIn(answer, m_model).isEmpty())
            return then();
        QTimer::singleShot(kGoneEvery, m_web, [this, tries, then, web = m_web] {
            if (web == m_web)
                waitUntilGone(tries - 1, then);
        });
    });
}

void ModelLoader::leave(JsonRequests *web, const QString &address, const QString &key, const QString &model, int context) {
    if (context > 0)
        web->postJson(address + "/api/chat", emptyChat(model, context), JsonRequests::bearer(key), kLoad, [](const JsonAnswer &) {});
    else
        web->postJson(address + "/api/generate", {{"model", model}, {"keep_alive", 0}}, JsonRequests::bearer(key), kAnswer, [](const JsonAnswer &) {});
}
