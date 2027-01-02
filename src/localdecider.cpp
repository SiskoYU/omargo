#include "localdecider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QNetworkProxy>
#include <QNetworkReply>

#include <algorithm>
#include <memory>

#include "settings.h"

namespace {

const int kAnswer = 15000;
// A large one from a slow disk takes minutes.
const int kLoad = 10 * 60 * 1000;
const char *const kKeep = "30m"; // As ChatEngine has it.
const int mostTries = 30, headStart = 5;
const QString kOption = QStringLiteral("local-decision");
const QString kNone = QStringLiteral("none");

QString inItsWords(const QString &problem) { return LocalDecider::tr("It didn't work. Ollama says: %1").arg(problem); }

QString puzzled() { return LocalDecider::tr("It answered, but didn't understand the test. Your AI goes on doing everything, as before."); }

QString inSeconds(int milliseconds) { return QLocale(QLocale::English).toString(milliseconds / 1000.0, 'f', milliseconds < 950 ? 2 : 1); }

} // namespace

const QString LocalDecider::model = QStringLiteral("d3:4b");

LocalDecider::LocalDecider(Settings *settings, int within, QObject *parent) : QObject(parent), m_settings(settings), m_within(within) {
    m_network.setProxy(QNetworkProxy::NoProxy);
    m_later.setSingleShot(true);
    connect(&m_later, &QTimer::timeout, this, [this] { look(); });
}

void LocalDecider::become(State state, const QString &problem) {
    if (m_state == state && m_problem == problem)
        return;
    m_state = state;
    m_problem = problem;
    emit changed();
    if (works() && std::exchange(m_isWanted, false))
        getReady();
}

void LocalDecider::drop() {
    ++m_round;
    if (m_web)
        std::exchange(m_web, nullptr)->deleteLater();
}

void LocalDecider::begin() {
    drop();
    m_web = new JsonRequests(this);
}

void LocalDecider::setOn(bool on) {
    if (std::exchange(m_on, on) == on)
        return;
    if (on) {
        look();
        return;
    }
    m_later.stop();
    stopFetching();
    drop();
    m_isWanted = false;
    // It takes a lot of room, and nobody needs it any more.
    if (m_state == Works || m_mayBeLoaded)
        unload();
    become(Unknown);
}

void LocalDecider::setPlace(const QString &address, const Ai &ai, double memory) {
    m_memory = memory;
    if (m_placed && address == m_address && ai == m_ai)
        return;
    m_placed = true;
    m_address = address;
    m_ai = ai;
    // It was about the one before, and would be kept as if it were about this one.
    drop();
    if (!m_on || m_state == Fetching)
        return;
    // Whoever picks another AI may pick another one right after that.
    m_later.start(1500);
}

// One without a version is the latest, and is listed as that.
bool LocalDecider::isIn(const JsonAnswer &answer, const QString &model, bool whole) {
    for (const QJsonValue &one : answer.body.value("models").toArray())
        if (const QString name = one["name"].toString(), other = one["model"].toString(); name == model || other == model || name == model + ":latest")
            return !whole || one["size_vram"].toDouble() >= 0.99 * one["size"].toDouble();
    return false;
}

void LocalDecider::request(const char *path, const QJsonObject &body, int patience, const JsonRequests::Done &then) {
    const auto heard = [this, round = m_round, then](const JsonAnswer &answer) {
        if (round == m_round)
            then(answer);
    };
    if (body.isEmpty())
        m_web->get(QUrl(m_address + path), {}, patience, heard);
    else
        m_web->postJson(QUrl(m_address + path), body, {}, patience, heard);
}

void LocalDecider::look(bool anew) {
    if (!m_on || !m_placed || m_state == Fetching)
        return;
    m_later.stop();
    m_looked.start();
    begin();
    request("/api/tags", {}, kAnswer, [this, anew](const JsonAnswer &answer) {
        if (!answer.ok() || !answer.body.contains("models"))
            return become(NoOllama);
        m_digest.clear();
        for (const QJsonValue &one : answer.body.value("models").toArray())
            if (one["name"].toString() == model)
                m_digest = one["digest"].toString();
        if (m_digest.isEmpty())
            return become(Missing);
        const QStringList kept = m_settings->providerOption(kOption, "verdict").split('|');
        if (!anew && kept.size() == 5 && kept.mid(2).join('|') == verdict()) {
            m_took = kept[1].toInt();
            // From a trial with another AI, that was broken off.
            if (kept[0] != "works" && m_mayBeLoaded)
                unload();
            return kept[0] == "puzzled" ? become(Failed, puzzled()) : become(kept[0] == "works" ? Works : kept[0] == "slow" ? Slow : NoRoom);
        }
        // Who begins to talk has something else for the graphics card to do in a moment.
        if (!anew && (std::exchange(m_isWanted, false) || (m_isBusy && m_isBusy()))) {
            m_later.start(10000);
            return become(Unknown);
        }
        tryOut();
    });
}

void LocalDecider::fetch() {
    if (!m_on || !m_placed || m_fetch)
        return;
    m_percent = 0;
    m_heard.clear();
    m_pieces.clear();
    QNetworkRequest request{QUrl(m_address + "/api/pull")};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    // It says how far it is all the time, except while it looks over what it got.
    request.setTransferTimeout(kLoad);
    QNetworkReply *reply = m_network.post(request, QJsonDocument(QJsonObject{{"model", model}, {"stream", true}}).toJson(QJsonDocument::Compact));
    m_fetch = reply;
    become(Fetching);
    const auto read = [this, reply] {
        m_heard += reply->readAll();
        for (qsizetype end; (end = m_heard.indexOf('\n')) >= 0;) {
            const QJsonObject line = QJsonDocument::fromJson(m_heard.left(end)).object();
            m_heard.remove(0, end + 1);
            if (line.contains("error"))
                m_problem = inItsWords(line["error"].toString());
            if (line.contains("digest"))
                m_pieces[line["digest"].toString()] = {line["completed"].toDouble(), line["total"].toDouble()};
        }
        double done = 0, all = 0;
        for (const auto &piece : std::as_const(m_pieces)) {
            done += piece.first;
            all += piece.second;
        }
        if (const int percent = all > 0 ? int(100 * done / all) : 0; percent != m_percent) {
            m_percent = percent;
            emit changed();
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, read);
    connect(reply, &QNetworkReply::finished, this, [this, reply, read] {
        reply->deleteLater();
        if (m_fetch != reply)
            return;
        m_heard += '\n';
        read();
        m_fetch = nullptr;
        const QString problem = m_problem;
        m_state = Unknown;
        if (!problem.isEmpty() || reply->error() != QNetworkReply::NoError)
            return become(Failed, !problem.isEmpty() ? problem : tr("The download broke off. What is there already isn't lost, so try it again."));
        look();
    });
}

void LocalDecider::stopFetching() {
    if (!m_fetch)
        return;
    QNetworkReply *reply = std::exchange(m_fetch, nullptr);
    reply->abort();
    m_state = Unknown;
    become(Missing);
}

// It is loaded for the first thing that it is asked, and there is no other way.
QJsonObject LocalDecider::something() {
    return {{"model", model}, {"state", "Hello"}, {"questions", QJsonObject{{"greeting", QJsonObject{{"type", "noul"}, {"instructions", "Is this a greeting?"}}}}}, {"keep_alive", kKeep}};
}

// First the AI and then the small one beside it, for that is how they come to be there: an AI
// that finds no room next to the small one has Ollama put that away, and it comes back after it.
void LocalDecider::tryOut() {
    if (!m_on || !m_placed || !m_trial || m_state == Fetching)
        return;
    begin();
    become(Trying);
    const bool beside = isBeside();
    const auto small = [this] {
        m_mayBeLoaded = true;
        request("/v1/systemone", something(), kLoad, [this](const JsonAnswer &answer) {
            if (!answer.ok()) {
                const QJsonValue error = answer.body.value("error");
                const QString said = error.isObject() ? error["message"].toString() : error.toString();
                return become(answer.status == 0 ? NoOllama : Failed, answer.status == 0 ? QString() : said.isEmpty() && answer.status != 404 ? inItsWords(tr("error %1").arg(answer.status)) : answer.status == 404 && said.isEmpty() ? tr("This version of Ollama is too old for it. Update Ollama, and try again.") : inItsWords(said));
            }
            if (!m_ai.model.isEmpty())
                ifBoth([this] { judge(2, 0); });
            else
                judge(2, 0);
        });
    };
    if (m_ai.model.isEmpty())
        return small();
    // Without the small one, which may be there still: then it isn't the one that was there first.
    request("/api/generate", {{"model", model}, {"keep_alive", 0}}, kAnswer, [this, small, beside](const JsonAnswer &) {
        onceGone(20, [this, small, beside] {
            // Another program loads its model by itself when it is asked something, if it isn't there.
            if (!beside)
                return wakeTheOther(small);
            QJsonObject body{{"model", m_ai.model}, {"messages", QJsonArray()}, {"stream", false}, {"keep_alive", kKeep}};
            if (m_ai.context > 0)
                body["options"] = QJsonObject{{"num_ctx", m_ai.context}};
            request("/api/chat", body, kLoad, [small](const JsonAnswer &) { small(); });
        });
    });
}

void LocalDecider::wakeTheOther(const std::function<void()> &then) {
    const auto ask = [this, then, round = m_round, self = QPointer<LocalDecider>(this)](const QString &key) {
        if (!self || round != m_round)
            return;
        m_web->postJson(QUrl(m_ai.server + "/chat/completions"), {{"model", m_ai.model}, {"messages", QJsonArray{QJsonObject{{"role", "user"}, {"content", "Hi"}}}}, {"max_tokens", 1}}, JsonRequests::bearer(key), kLoad,
                        [this, then, round](const JsonAnswer &answer) {
                            if (round != m_round)
                                return;
                            // Without it there is room for anything, and that says nothing.
                            if (!answer.ok())
                                return become(Failed, tr("Your AI gave no answer, so it isn't known yet whether there is room for both. Start the program that it runs in, and try again."));
                            then();
                        });
    };
    if (m_key)
        m_key(ask);
    else
        ask({});
}

void LocalDecider::ifBoth(const std::function<void()> &then) {
    request("/api/ps", {}, kAnswer, [this, then](const JsonAnswer &answer) {
        if (!answer.ok())
            return become(NoOllama);
        // And all of the AI on the graphics card, for what isn't makes it slow. Of an AI in
        // another program it only shows in what it left for this one.
        if (!isIn(answer, model, !isBeside()) || (isBeside() && !isIn(answer, m_ai.model, true)))
            return conclude(NoRoom, 0);
        then();
    });
}

// Ollama says that it is, and then still takes a moment.
void LocalDecider::onceGone(int tries, const std::function<void()> &then) {
    request("/api/ps", {}, kAnswer, [this, tries, then](const JsonAnswer &answer) {
        if (tries <= 0 || !isIn(answer, model))
            return then();
        QTimer::singleShot(200, m_web, [this, tries, then, round = m_round] {
            if (round == m_round)
                onceGone(tries - 1, then);
        });
    });
}

// The first answer of a graphics card can take longer, so it gets another chance.
void LocalDecider::judge(int left, int quickest) {
    m_trial([this, left, quickest, round = m_round](bool right, int took, const QString &problem) {
        if (round != m_round)
            return;
        if (!problem.isEmpty()) {
            unload();
            return become(Failed, problem);
        }
        const int best = quickest > 0 ? qMin(quickest, took) : took;
        if (right && best <= m_within)
            return conclude(Works, best);
        // One that takes this long doesn't get there the second time either.
        if (left > 1 && best < 20 * m_within)
            return judge(left - 1, best);
        if (right || best > m_within)
            return conclude(Slow, best);
        conclude(Failed, best);
    });
}

void LocalDecider::conclude(State state, int took) {
    m_took = took;
    m_settings->setProviderOption(kOption, "verdict", QStringList{state == Works ? "works" : state == Slow ? "slow" : state == Failed ? "puzzled" : "noroom", QString::number(took), verdict()}.join('|'));
    if (state != Works)
        unload();
    become(state, state == Failed ? puzzled() : QString());
}

void LocalDecider::unload() {
    m_mayBeLoaded = false;
    // Also when it isn't of interest to anybody here any more.
    auto *web = new JsonRequests(this);
    web->postJson(QUrl(m_address + "/api/generate"), {{"model", model}, {"keep_alive", 0}}, {}, kAnswer, [web](const JsonAnswer &) { web->deleteLater(); });
}

void LocalDecider::getReady() {
    if (m_state == NoOllama && m_on && (!m_looked.isValid() || m_looked.elapsed() >= m_pauseForOllama)) {
        m_isWanted = true;
        look();
        return;
    }
    if (!works() || m_loading)
        return;
    m_loading = true;
    afterTheAi(new JsonRequests(this), mostTries);
}

// The AI is loaded at the same time, and has to be there first. When nobody loads it after all,
// this one needn't wait for ever. One in another program can't be seen from here, so that only
// gets a head start.
void LocalDecider::afterTheAi(JsonRequests *web, int tries) {
    const auto over = [this, web] {
        m_loading = false;
        web->deleteLater();
    };
    web->get(QUrl(m_address + "/api/ps"), {}, kAnswer, [this, web, over, tries](const JsonAnswer &before) {
        if (before.status == 0 || isIn(before, model) || !works())
            return over();
        const bool isHere = !m_ai.model.isEmpty(), isThere = isBeside() && isIn(before, m_ai.model);
        if (isHere && !isThere && tries > (isBeside() ? 0 : mostTries - headStart)) {
            QTimer::singleShot(m_pause, web, [this, web, tries] { afterTheAi(web, tries - 1); });
            return;
        }
        m_mayBeLoaded = true;
        web->postJson(QUrl(m_address + "/v1/systemone"), something(), {}, kLoad, [this, web, over, isThere, beside = isBeside(), isHere, whole = isIn(before, m_ai.model, true)](const JsonAnswer &) {
            if (!isHere || (beside && !isThere))
                return over();
            web->get(QUrl(m_address + "/api/ps"), {}, kAnswer, [this, over, beside, whole](const JsonAnswer &after) {
                over();
                // Something else takes room now, such as a game. It isn't kept, for that
                // passes, but until the next start the AI goes first.
                if (after.ok() && !(beside ? isIn(after, m_ai.model, whole) : isIn(after, model, true)) && works()) {
                    unload();
                    become(NoRoom);
                }
            });
        });
    });
}

QObject *LocalDecider::ask(const QString &state, const QJsonObject &questions, const QByteArray &picture, int within, const JsonRequests::Done &done) {
    auto *web = new JsonRequests(this);
    const auto since = std::make_shared<QElapsedTimer>();
    since->start();
    web->get(QUrl(m_address + "/api/ps"), {}, within, [this, web, state, questions, picture, within, since, done](const JsonAnswer &answer) {
        const int left = within - int(since->elapsed());
        if (const bool isLoaded = isIn(answer, model); !isLoaded || left <= 0) {
            web->deleteLater();
            done({0, isLoaded || answer.status == 0 ? QJsonObject() : QJsonObject{{"unloaded", true}}});
            return;
        }
        QJsonObject body{{"model", model}, {"state", state}, {"questions", split(questions)}, {"keep_alive", kKeep}};
        if (!picture.isEmpty())
            body["images"] = QJsonArray{QString::fromLatin1(picture.toBase64())};
        web->postJson(QUrl(m_address + "/v1/systemone"), body, {}, left, [web, done](const JsonAnswer &reply) {
            web->deleteLater();
            JsonAnswer all = reply;
            if (all.ok())
                all.body["answers"] = joined(all.body.value("answers").toObject());
            done(all);
        });
    });
    return web;
}

QJsonObject LocalDecider::split(const QJsonObject &questions) {
    QJsonObject all;
    for (auto one = questions.begin(); one != questions.end(); ++one) {
        QJsonObject question = one.value().toObject();
        const QJsonObject criteria = question["criteria"].toObject();
        if (criteria.size() <= mostChoices || !criteria.contains(kNone)) {
            all[one.key()] = question;
            continue;
        }
        QJsonObject some;
        int part = 0;
        const auto add = [&] {
            some[kNone] = criteria[kNone];
            question["criteria"] = some;
            all[one.key() + '#' + QString::number(++part)] = question;
            some = {};
        };
        for (auto choice = criteria.begin(); choice != criteria.end(); ++choice) {
            if (choice.key() == kNone)
                continue;
            some[choice.key()] = choice.value();
            if (some.size() == mostChoices - 1)
                add();
        }
        if (!some.isEmpty())
            add();
    }
    return all;
}

QJsonObject LocalDecider::joined(const QJsonObject &answers) {
    struct Part {
        QString what;
        double chance = 0, none = 0;
    };
    QJsonObject all;
    QMap<QString, QList<Part>> questions;
    for (auto one = answers.begin(); one != answers.end(); ++one) {
        const qsizetype mark = one.key().lastIndexOf('#');
        if (mark < 0) {
            all[one.key()] = one.value();
            continue;
        }
        const QJsonObject chances = one.value().toObject()["probabilities"].toObject();
        Part part;
        part.none = chances[kNone].toDouble();
        for (auto choice = chances.begin(); choice != chances.end(); ++choice)
            if (choice.key() != kNone && choice.value().toDouble() > part.chance) {
                part.what = choice.key();
                part.chance = choice.value().toDouble();
            }
        questions[one.key().left(mark)] << part;
    }
    // One that stands out in its own part may do so in another one as well, and then it isn't
    // clear which of them is meant.
    for (auto one = questions.begin(); one != questions.end(); ++one) {
        QList<Part> &parts = *one;
        std::sort(parts.begin(), parts.end(), [](const Part &a, const Part &b) { return a.chance > b.chance; });
        const Part best = parts.first();
        const double next = parts.size() > 1 ? parts[1].chance : 0;
        const bool isOne = best.chance > best.none;
        const double none = std::min_element(parts.begin(), parts.end(), [](const Part &a, const Part &b) { return a.none < b.none; })->none;
        const QString what = isOne ? best.what : kNone;
        all[one.key()] = QJsonObject{{"type", "choice"}, {"choice", what}, {"probabilities", QJsonObject{{what, isOne ? best.chance * (1 - next) : none}}}};
    }
    return all;
}

QString LocalDecider::sentence() const {
    const bool beside = !m_ai.model.isEmpty();
    switch (m_state) {
    case Unknown:
        return tr("Looking at what is on this PC…");
    case NoOllama:
        return tr("This needs Ollama, which runs AI models on this PC. It isn't running, or isn't here yet.");
    case Missing: {
        // What is known to be too little is better said before they wait for 6 GB.
        const QString doubt = m_memory > 0 && m_memory < (beside ? inMemory + 4 : inMemory) ? ' ' + tr("Yours has %1 GB, so it most likely doesn't fit.").arg(QLocale(QLocale::English).toString(m_memory, 'f', m_memory < 10 ? 1 : 0)) : QString();
        return (beside ? tr("It takes one download of %1 GB: the model d3, which Ollama gets. Your AI runs on this PC as well, so think of a graphics card with 16 GB or more for the two of them.")
                      : tr("It takes one download of %1 GB: the model d3, which Ollama gets. It is for a graphics card with about 10 GB or more, and 8 GB may just do.")).arg(QLocale(QLocale::English).toString(size, 'f', 1)) + doubt;
    }
    case Fetching:
        return tr("Downloading d3: %1% of %2 GB.").arg(m_percent).arg(QLocale(QLocale::English).toString(size, 'f', 1));
    case Trying:
        return beside ? tr("Trying it out: whether it fits beside your AI, and is quick enough. That can take a minute.") : tr("Trying it out: whether it is quick enough here. That can take a minute.");
    case Works:
        return (beside ? tr("It works, and there is room for it beside your AI. It answered in %1 seconds.") : tr("It works. It answered in %1 seconds.")).arg(inSeconds(m_took));
    case Slow:
        return tr("It is too slow here: an answer took %1 seconds, and it only helps within %2. Most likely the graphics card has no room for all of it. So your AI goes on doing everything, as before.").arg(inSeconds(m_took), inSeconds(m_within));
    case NoRoom:
        return tr("The graphics card has no room for it beside your AI. So your AI goes on doing everything, as before. With a smaller AI, or one that isn't on this PC, there may be room.");
    case Failed:
        return m_problem;
    }
    return {};
}
