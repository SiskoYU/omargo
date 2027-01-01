#include "httpengine.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QSslConfiguration>

#include <algorithm>
#include <functional>

#include "jsonrequests.h"

namespace {

// An error is a few lines. More is a page of HTML, or somebody being funny.
constexpr qsizetype longestError = 64 * 1024;
// Longer than this and it's kinder to say so than to wait in silence.
constexpr int longestWait = 5000;
constexpr int shortWait = 600;
// After its last event a reply has a moment to end by itself, so that its
// connection can be used again.
constexpr int parting = 200;
// For the room there is: a picture of the size a local model gets, and the answer.
constexpr int tokensOfPicture = 1300;
constexpr int tokensToAnswer = 700;

int statusOf(const QNetworkReply *reply) {
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

// Providers name the same troubles in an event as they do with a status.
int statusFor(const QString &kind) {
    static const QHash<QString, int> statuses{
        {"invalid_request_error", 400}, {"authentication_error", 401}, {"billing_error", 402},
        {"insufficient_quota", 402}, {"permission_error", 403}, {"not_found_error", 404},
        {"model_not_found", 404}, {"request_too_large", 413}, {"rate_limit_error", 429},
        {"rate_limit_exceeded", 429}, {"slow_down", 429}, {"api_error", 500}, {"server_error", 500},
        {"service_unavailable_error", 503}, {"server_is_overloaded", 503}, {"timeout_error", 504},
        {"overloaded_error", 529},
    };
    return statuses.value(kind);
}

} // namespace

HttpEngine::HttpEngine(const QUrl &address, QObject *parent) : Engine(parent), m_address(address) {
    if (JsonRequests::isThisPc(address))
        m_network.setProxy(QNetworkProxy::NoProxy);
    m_silence.setSingleShot(true);
    connect(&m_silence, &QTimer::timeout, this, [this] {
        if (m_complete)
            return conclude();
        fail({Problem::Unreachable, tr("%1 stopped answering. Try again in a moment.").arg(service())});
    });
    m_next.setSingleShot(true);
    connect(&m_next, &QTimer::timeout, this, &HttpEngine::proceed);
    m_idle.setSingleShot(true);
    connect(&m_idle, &QTimer::timeout, this, &HttpEngine::readAhead);
}

HttpEngine::~HttpEngine() {
    letGo(true);
}

void HttpEngine::setUp(const QString &instructions, const QJsonArray &tools) {
    if (m_aside)
        interrupt();
    if (instructions == m_instructions && tools == m_tools)
        return;
    m_instructions = instructions;
    m_tools = tools;
    reset();
}

bool HttpEngine::knowsTool(const QString &name) const {
    for (const QJsonValue &tool : m_tools)
        if (tool["name"].toString() == name)
            return true;
    return false;
}

QUrl HttpEngine::under(const QString &path) const {
    QUrl url = m_address;
    QString base = url.path();
    while (base.endsWith('/'))
        base.chop(1);
    url.setPath(base + path);
    return url;
}

bool HttpEngine::isHere() const { return local() && JsonRequests::isThisPc(m_address); }

// A connection or a model stays ready for a while, so this only does something
// when that may be over. An idle connection is closed after a minute or two; a
// local model is kept for half an hour.
void HttpEngine::warmUp() {
    const int fresh = isHere() ? 5 * 60 * 1000 : 60 * 1000;
    if (m_busy || (m_warm.isValid() && m_warm.elapsed() < fresh))
        return;
    m_warm.start();
    // By now it may have been put away, and all that it knew with it.
    m_read = {};
    heat();
}

void HttpEngine::heat() {
    const QUrl url = endpoint();
    if (url.scheme() != "https") {
        m_network.connectToHost(url.host(), url.port(80));
        return;
    }
    // Without this the connection settles on HTTP/1.1, and the request opens another.
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setAllowedNextProtocols({QSslConfiguration::ALPNProtocolHTTP2, QSslConfiguration::NextProtocolHttp1_1});
    m_network.connectToHostEncrypted(url.host(), url.port(443), tls);
}

QNetworkReply *HttpEngine::postQuietly(const QUrl &url, const QJsonObject &body, const QString &secret) {
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, "Omargo");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    dress(&request, secret);
    QNetworkReply *reply = m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (reply->error() != QNetworkReply::NoError)
            m_warm.invalidate();
        reply->deleteLater();
    });
    return reply;
}

// A model on a PC of the user's own reads for seconds what is the same for every task: the
// instructions and the tools. A server that keeps what it has read does so once for as long as
// the model is loaded, and asking it again then takes no time. So it does that while nobody waits.
// A conversation that goes on is best left as it is, for the server has just read that. Except
// where the next request has to leave out the older screens: that changes the conversation near
// its beginning, and then all of it has to be read again. Better now than while they wait.
void HttpEngine::readAhead() {
    m_idle.stop();
    if (m_busy || m_ahead || opening().isEmpty())
        return;
    const bool full = isNearlyFull();
    if (!m_history.isEmpty() && !m_shortened && !full)
        return;
    if (full) {
        // By then there is a newer one than any of these.
        for (Entry &entry : m_history) {
            leaveOut(&entry.message);
            for (Call &call : entry.calls)
                leaveOut(&call.result);
        }
    }
    const QJsonObject all = opening();
    if (all == m_read)
        return;
    // The name of a model can have come to stand for one that is somewhere else.
    authorize([this, guard = QPointer<HttpEngine>(this), all](const QString &secret, const QString &problem) {
        if (!guard || !problem.isEmpty() || m_busy || m_ahead || all != opening())
            return;
        QNetworkReply *reply = m_ahead = postQuietly(endpoint(), all, secret);
        m_reads = all;
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            if (m_ahead != reply)
                return;
            m_ahead = nullptr;
            if (reply->error() != QNetworkReply::NoError)
                return;
            m_read = m_reads;
            m_shortened = false;
            // They started over meanwhile.
            if (!m_busy && m_read != opening())
                readAheadSoon();
        });
    });
}

bool HttpEngine::isNearlyFull() const {
    const auto shows = [](const Message &message) {
        return listIn(message.text) >= 0 || !std::all_of(message.pictures.cbegin(), message.pictures.cend(), isLeftOut);
    };
    for (auto entry = m_history.crbegin(); entry != m_history.crend(); ++entry) {
        for (auto call = entry->calls.crbegin(); call != entry->calls.crend(); ++call)
            if (shows(call->result))
                return room() > 0 && size() + sizeOf(call->result) > room();
        if (shows(entry->message))
            return room() > 0 && size() + sizeOf(entry->message) > room();
    }
    return false;
}

void HttpEngine::readAheadSoon() {
    constexpr int quiet = 1000;
    m_idle.start(quiet);
}

// A request that begins with the same goes after it. It has to be read anyway, and only what was
// read to the end can be gone back to: broken off, the next conversation begins all over.
void HttpEngine::stopReadingAhead() {
    m_idle.stop();
    if (m_ahead && m_reads == opening())
        return;
    if (QNetworkReply *reply = std::exchange(m_ahead, nullptr))
        reply->abort();
}

void HttpEngine::send(const Message &message) {
    interrupt();
    stopReadingAhead();
    // What comes after it can push it out of what the server remembers.
    m_read = {};
    m_shortened = false;
    Entry entry;
    entry.fromUser = true;
    entry.message = message;
    if (!m_steered.isEmpty())
        entry.message.text = (m_steered << message.text).join("\n\n");
    m_steered.clear();
    m_turnStart = m_history.size();
    m_history.append(entry);
    m_shown.clear();
    m_stumbled = false;
    m_timing = {};
    m_busy = true;
    m_said.start();
    request();
}

void HttpEngine::sendApart(const QString &instructions, const QJsonArray &tools, const Message &message) {
    interrupt();
    m_steered.clear();
    m_aside = Aside{std::exchange(m_instructions, instructions), std::exchange(m_tools, tools), std::exchange(m_history, {})};
    send(message);
    m_timing.apart = true;
}

// From a turn apart to the conversation as it was.
void HttpEngine::comeBack() {
    if (!m_aside)
        return;
    m_instructions = m_aside->instructions;
    m_tools = m_aside->tools;
    m_history = m_aside->history;
    m_aside.reset();
    m_turnStart = m_history.size();
    m_steered.clear();
}

void HttpEngine::remember(const QString &asked, const QString &outcome) {
    if (m_busy)
        return;
    Entry question, answer;
    question.fromUser = true;
    question.message.text = asked;
    answer.message.text = outcome;
    m_history << question << answer;
    m_turnStart = m_history.size();
    m_said.start();
}

void HttpEngine::passOn(const std::function<void(Entry *answer)> &withoutSeals) {
    for (Entry &entry : m_history)
        if (!entry.fromUser)
            withoutSeals(&entry);
    // Whatever was made ready, it wasn't this model.
    m_warm.invalidate();
}

void HttpEngine::steer(const Message &message) {
    if (!message.text.trimmed().isEmpty())
        m_steered.append(message.text);
}

void HttpEngine::answerTool(const QString &callId, const Message &result, bool ok) {
    if (!m_acting)
        return;
    // Only a call that waits for one. An answer to anything else is one that
    // comes after the turn it was for.
    QList<Call> &calls = m_history.last().calls;
    const auto waits = [](const Call &call) { return !call.answered; };
    const auto call = std::find_if(calls.begin(), calls.end(), [&](const Call &one) { return waits(one) && one.id == callId; });
    if (call == calls.end())
        return;
    call->answered = true;
    call->ok = ok;
    call->result = result;
    if (std::none_of(calls.begin(), calls.end(), waits))
        m_next.start(0);
}

void HttpEngine::leaveAtDone(const QString &words) {
    // With a call in hand there is more to it than words.
    if (!m_busy || m_acting || m_aside)
        return interrupt();
    Entry last;
    last.message.text = words;
    m_history.append(last);
    m_said.start();
    if (m_reply)
        m_warm.invalidate();
    letGo(true);
    m_steered.clear();
    m_busy = false;
}

void HttpEngine::interrupt() {
    if (!m_busy)
        return;
    m_said.start();
    if (m_aside) {
        letGo(true);
        m_busy = m_acting = false;
        comeBack();
        return;
    }
    if (m_acting) {
        for (Call &call : m_history.last().calls) {
            if (call.answered)
                continue;
            call.answered = true;
            call.ok = false;
            call.result = {"The user stopped this before it was done.", {}};
        }
    } else if (!m_answer.message.text.trimmed().isEmpty()) {
        // Only its words: a call it was still writing never ran, and what else
        // belongs to half an answer is of no use to the provider.
        Entry partial;
        partial.message.text = m_answer.message.text;
        m_history.append(partial);
    }
    // Without this the next request reads as an addition, and the model picks
    // up what the user just stopped.
    Entry stopped;
    stopped.fromUser = true;
    stopped.message.text = "(The user stopped you here. Do not go on with that unless they ask for it.)";
    m_history.append(stopped);
    // What was on the screen may be why they stopped, and perhaps it hadn't
    // even left this PC yet. The words are enough to come back to it.
    for (qsizetype i = m_turnStart; i < m_history.size(); ++i) {
        leaveOut(&m_history[i].message);
        for (Call &call : m_history[i].calls)
            leaveOut(&call.result);
    }

    if (m_reply)
        m_warm.invalidate();
    letGo(true);
    m_steered.clear();
    m_busy = m_acting = false;
    m_shortened = true;
    readAheadSoon();
}

void HttpEngine::reset() {
    letGo(true);
    comeBack();
    m_busy = m_acting = false;
    m_history.clear();
    m_steered.clear();
    m_shown.clear();
    m_turnStart = 0;
    m_shortened = false;
    // Only for a model that is still in memory. To load one is for when somebody is about to ask.
    constexpr qint64 stays = 25 * 60 * 1000;
    if ((m_warm.isValid() && m_warm.elapsed() < stays) || (m_said.isValid() && m_said.elapsed() < stays))
        readAheadSoon();
}

// Pictures are by far the largest part of a request, and an old one shows a
// screen that is no longer there. A provider only has to read, and charge in
// full for, what comes after the first difference with the request before.
// Leaving out one each time would put that difference near the start of every
// request, so a few go at once, and the requests in between only grow.
bool HttpEngine::leaveOutOldScreens() {
    bool newer = false, any = false;
    const auto consider = [&](Message &old) {
        const bool screen = listIn(old.text) >= 0 || !std::all_of(old.pictures.cbegin(), old.pictures.cend(), isLeftOut);
        if (newer)
            leaveOut(&old);
        any = any || (newer && screen);
        newer = newer || screen;
    };
    for (auto entry = m_history.rbegin(); entry != m_history.rend(); ++entry) {
        for (auto call = entry->calls.rbegin(); call != entry->calls.rend(); ++call)
            consider(call->result);
        consider(entry->message);
    }
    return any;
}

void HttpEngine::trimPictures() {
    QList<Message *> messages;
    for (Entry &entry : m_history) {
        messages.append(&entry.message);
        for (Call &call : entry.calls)
            messages.append(&call.result);
    }
    // A model on this PC has little room, and a few long lists push out what the
    // user asked. Only the newest screen stays, whether that is a picture, a
    // list, or both: the numbers and positions of the others mean nothing now.
    if (local()) {
        // Not before that is needed, though. What a model has read it remembers for as
        // long as nothing before it changes, and some, such as Qwen 3.5, begin all over
        // at any change at all: that is most of the wait on a PC's own hardware.
        if (room() <= 0 || size() > room())
            leaveOutOldScreens();
        return;
    }
    qsizetype held = 0;
    for (const Message *message : std::as_const(messages))
        held += std::count_if(message->pictures.cbegin(), message->pictures.cend(), std::not_fn(isLeftOut));

    int left = held > mostPictures() ? keptPictures() : mostPictures();
    for (auto message = messages.rbegin(); message != messages.rend(); ++message) {
        for (auto picture = (*message)->pictures.rbegin(); picture != (*message)->pictures.rend(); ++picture) {
            if (left > 0 && !isLeftOut(*picture)) {
                --left;
                continue;
            }
            picture->data.clear();
        }
    }
}

// Where the list begins that Tools::describe() ends a message with, or -1. The
// user's own words come before it, and may say <screen> as well.
qsizetype HttpEngine::listIn(const QString &text) {
    return text.endsWith("\n</screen>") ? ('\n' + text).lastIndexOf("\n<screen>\n") : -1;
}

void HttpEngine::leaveOut(Message *shown) {
    for (Picture &picture : shown->pictures)
        picture.data.clear();
    leaveOutList(&shown->text);
}

// Its numbers mean nothing once there is a newer one.
void HttpEngine::leaveOutList(QString *text) {
    if (const qsizetype start = listIn(*text); start >= 0)
        text->replace(start, text->size() - start, "(The list of windows and controls that was here is out of date and left out.)");
}

// On the safe side, and by what Qwen 3.5 and Bonsai 2 make of it. A number goes digit by
// digit, so a list with all its places takes far more than as many letters of a sentence.
static qsizetype tokensIn(const QString &text) {
    qsizetype eighths = 0;
    for (const QChar one : text)
        eighths += one.isDigit() || one == '\n' ? 8 : one.isSpace() ? 0 : !one.isLetter() ? 6 : one.unicode() < 0x2e80 ? 3 : 6;
    return eighths / 8;
}

qsizetype HttpEngine::sizeOf(const Message &message) {
    const auto shown = std::count_if(message.pictures.cbegin(), message.pictures.cend(), std::not_fn(isLeftOut));
    return tokensIn(message.text) + shown * tokensOfPicture + 8;
}

qsizetype HttpEngine::sizeOf(const Entry &entry) {
    qsizetype all = sizeOf(entry.message) + entry.note.size() / 3 + QJsonDocument(entry.extra).toJson(QJsonDocument::Compact).size() / 3;
    for (const Call &call : entry.calls)
        all += sizeOf(call.result) + QJsonDocument(call.arguments).toJson(QJsonDocument::Compact).size() / 3;
    return all;
}

qsizetype HttpEngine::size() const {
    qsizetype all = m_instructions.size() / 4 + QJsonDocument(m_tools).toJson(QJsonDocument::Compact).size() / 4 + tokensToAnswer;
    for (const Entry &entry : m_history)
        all += sizeOf(entry);
    return all;
}

// A server that runs out of room drops the start of the conversation by itself,
// in the middle of anything. So whole turns go first, the oldest before the
// others, and then whole steps of this one. What the user asks now stays, and so
// does a tool's result with the call it is for.
void HttpEngine::trimTurns() {
    if (room() <= 0)
        return;
    qsizetype all = size();
    // All that comes after what goes has to be read again, which takes a PC's own hardware many
    // seconds. So some more goes at once, or the next request would find it too long as well.
    const qsizetype enough = all > room() ? room() * 2 / 3 : room();
    while (all > enough && m_turnStart > 0) {
        do {
            all -= sizeOf(m_history.takeFirst());
            --m_turnStart;
        } while (m_turnStart > 0 && !m_history.first().fromUser);
    }
    // The last step is what the model is going to answer to.
    const qsizetype first = m_turnStart + 1;
    bool gone = false;
    while (all > room() && m_history.size() > first + 1 && !m_history.at(first).fromUser) {
        const Entry entry = m_history.takeAt(first);
        all -= sizeOf(entry);
        // The newest screen goes along with the last step: there is nothing to
        // choose from without it.
        for (const Call &call : entry.calls) {
            const auto shows = [](const Message &message) {
                return listIn(message.text) >= 0 || std::any_of(message.pictures.cbegin(), message.pictures.cend(), std::not_fn(isLeftOut));
            };
            const bool isNewest = std::none_of(m_history.cbegin() + first, m_history.cend(), [&](const Entry &later) {
                return shows(later.message) || std::any_of(later.calls.cbegin(), later.calls.cend(), [&](const Call &other) { return shows(other.result); });
            });
            if (!shows(call.result) || !isNewest)
                continue;
            Entry &end = m_history.last();
            Message &last = end.calls.isEmpty() ? end.message : end.calls.last().result;
            all -= sizeOf(last);
            if (const qsizetype list = listIn(call.result.text); list >= 0)
                last.text += "\n\nThe newest screen, from a step before this one:\n" + call.result.text.mid(list);
            last.pictures = call.result.pictures;
            all += sizeOf(last);
        }
        // What the user said during that step still counts, a no above all.
        QStringList kept;
        for (const Call &call : entry.calls)
            if (!call.ok && !call.result.text.isEmpty())
                kept << "(One of them: " + call.result.text.section('\n', 0, 0).left(300) + ')';
        if (!entry.note.isEmpty())
            kept << entry.note;
        if (!kept.isEmpty()) {
            // Before the list, which has to stay the end of it.
            QString &text = m_history[m_turnStart].message.text;
            const qsizetype list = listIn(text);
            const QString more = kept.join("\n\n");
            if (list < 0)
                text += "\n\n" + more;
            else
                text.insert(list, more + "\n\n");
            all += tokensIn(more) + 1;
        }
        gone = true;
    }
    static const QString note = QStringLiteral("(The first steps of this are left out here to save room. They are over.)\n\n");
    if (QString &asked = m_history[m_turnStart].message.text; gone && !asked.startsWith(note))
        asked.prepend(note);
}

void HttpEngine::request() {
    if (!m_steered.isEmpty() && !m_history.last().fromUser) {
        m_history.last().note = "The user says, while you work: " + m_steered.join("\n\n");
        m_steered.clear();
        emit caughtUp();
    }
    trimPictures();
    trimTurns();
    m_acting = false;
    m_retried = false;
    m_answer = {};
    m_next.start(0);
}

void HttpEngine::proceed() {
    if (m_acting)
        request();
    else
        ask();
}

// All that are in one answer, right away: they were written for the screen as it
// is now, and that is how the app knows, once it gets to the second, that this
// one is about how things were.
void HttpEngine::handOver() {
    const QList<Call> calls = m_history.last().calls;
    if (std::all_of(calls.begin(), calls.end(), [](const Call &call) { return call.answered; }))
        return request();
    const QPointer<HttpEngine> self = this;
    const int attempt = m_attempt;
    for (const Call &call : calls) {
        if (call.answered)
            continue;
        emit toolCall(call.id, call.name, call.arguments);
        // Whoever heard of it may have had enough.
        if (!self || !m_acting || m_attempt != attempt)
            return;
    }
}

void HttpEngine::ask() {
    m_answer = {};
    m_begun = m_complete = m_cut = false;
    m_shownBefore = m_shown.size();
    m_errorBody.clear();
    m_stream = EventStream(format());
    begin();
    m_silence.start(m_patience);
    const int attempt = ++m_attempt;
    const QPointer<HttpEngine> self = this;
    authorize([self, attempt](const QString &secret, const QString &error) {
        if (!self || self->m_attempt != attempt)
            return;
        if (!error.isEmpty())
            return self->fail({Problem::SignIn, error});
        if (secret.isEmpty() && self->needsKey())
            return self->fail({Problem::NotSetUp, tr("There's no key for %1 yet. Add one in Settings.").arg(self->service())});
        ++self->m_attempt;
        self->post(secret);
    });
}

void HttpEngine::post(const QString &secret) {
    m_secret = secret;
    QNetworkRequest request(endpoint());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, "Omargo");
    // Compressed, an answer would arrive in lumps instead of as it is written.
    request.setRawHeader("Accept-Encoding", "identity");
    // Following one to another host would hand over the key.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    dress(&request, secret);
    m_silence.start(m_patience);
    m_reply = m_network.post(request, QJsonDocument(body()).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::uploadProgress, this, [this] {
        if (!m_complete)
            m_silence.start(m_patience);
    });
    connect(m_reply, &QNetworkReply::readyRead, this, &HttpEngine::receive);
    connect(m_reply, &QNetworkReply::finished, this, &HttpEngine::ended);
}

void HttpEngine::receive() {
    QNetworkReply *reply = m_reply;
    const QByteArray bytes = reply->readAll();
    if (bytes.isEmpty() || m_complete)
        return;
    m_silence.start(m_patience);
    const QByteArray type = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray().toLower();
    if (statusOf(reply) != 200 || type.startsWith("application/json") || type.startsWith("text/html")) {
        m_errorBody += bytes.left(longestError - m_errorBody.size());
        return;
    }
    for (const EventStream::Event &event : m_stream.feed(bytes)) {
        read(event);
        if (m_reply != reply || m_complete)
            return;
    }
}

void HttpEngine::ended() {
    QNetworkReply *reply = m_reply;
    receive();
    if (m_reply != reply)
        return;
    const bool fine = statusOf(reply) == 200 && reply->error() == QNetworkReply::NoError;
    if (!m_complete && fine && m_errorBody.isEmpty()) {
        for (const EventStream::Event &event : m_stream.finish()) {
            read(event);
            if (m_reply != reply)
                return;
            if (m_complete)
                break;
        }
        if (!m_complete)
            closed();
        if (m_reply != reply)
            return;
    }
    if (m_complete)
        return conclude();
    if (statusOf(reply) >= 400 || !m_errorBody.isEmpty()) {
        const QJsonDocument body = QJsonDocument::fromJson(m_errorBody);
        // Fine, says the server, and sends something for a browser: the
        // address is that of something else.
        const int status = body.isNull() && statusOf(reply) == 200 ? 404 : statusOf(reply);
        return stumble(errorIn(status, body.isArray() ? body.array().first() : body.object()));
    }
    handle(networkTrouble());
}

void HttpEngine::show(const QString &text) {
    QString piece = text;
    if (m_answer.message.text.isEmpty()) {
        qsizetype blank = 0;
        while (blank < piece.size() && piece.at(blank).isSpace())
            ++blank;
        piece.remove(0, blank);
    }
    if (piece.isEmpty())
        return;
    m_begun = true;
    // What it said before a step and what it says after are separate remarks.
    const QString gap = m_answer.message.text.isEmpty() && !m_shown.isEmpty() ? "\n\n" : "";
    m_answer.message.text += piece;
    m_shown += gap + piece;
    emit textDelta(gap + piece);
}

void HttpEngine::retract() {
    m_answer.message.text.clear();
    m_shown.truncate(m_shownBefore);
}

void HttpEngine::complete() {
    m_complete = true;
    m_silence.start(parting);
}

void HttpEngine::conclude() {
    letGo(false);
    m_warm.start();
    const auto noRoom = [this] {
        fail({Problem::Failed, tr("%1 ran out of room halfway its answer, so nothing in it was done. Ask for less at once, or start a new "
                                  "conversation.").arg(model())});
    };
    if (m_cut && m_answer.calls.isEmpty() && m_answer.message.text.trimmed().isEmpty()) {
        // It thought for as long as there was room, and older screens take a lot of that.
        if (local() && leaveOutOldScreens()) {
            m_next.start(0);
            return;
        }
        return noRoom();
    }
    if (m_answer.calls.isEmpty()) {
        // Nothing at all is not something every provider takes back.
        if (m_answer.message.text.trimmed().isEmpty() && m_answer.raw.isEmpty())
            m_answer.message.text = "(No answer.)";
        m_history.append(m_answer);
        if (m_steered.isEmpty())
            return finish();
        // The user added something while this was being written, so it isn't
        // the last word yet.
        Entry more;
        more.fromUser = true;
        more.message.text = m_steered.join("\n\n");
        m_steered.clear();
        m_history.append(more);
        emit caughtUp();
        return request();
    }

    bool broken = false;
    for (Call &call : m_answer.calls) {
        // Of an answer that was cut off also the calls that did arrive whole:
        // what was to come after them may have been the reason for them.
        if (!call.broken && !m_cut)
            continue;
        broken = call.answered = true;
        call.ok = false;
        call.result = {m_cut ? "Your answer was cut off, so nothing in it was done. Call the tool again, with fewer steps."
                             : "The arguments were not a complete JSON object, so nothing was done. Call the tool again with "
                               "valid JSON.", {}};
    }
    if (m_cut && m_stumbled)
        return noRoom();
    if (broken && m_stumbled)
        return fail({Problem::Failed, tr("%1 keeps getting its own steps wrong. Try again, or pick another model in "
                                         "Settings.").arg(model())});
    m_stumbled = broken;
    m_history.append(m_answer);
    m_acting = true;
    handOver();
}

void HttpEngine::finish() {
    m_said.start();
    m_busy = m_acting = false;
    comeBack();
    readAheadSoon();
    emit turnFinished(m_shown);
}

void HttpEngine::took(const Timing &timing) {
    const auto add = [](auto *sum, auto more) {
        if (more >= 0)
            *sum = qMax<std::decay_t<decltype(*sum)>>(*sum, 0) + more;
    };
    add(&m_timing.total, timing.total);
    add(&m_timing.load, timing.load);
    add(&m_timing.prompt, timing.prompt);
    add(&m_timing.output, timing.output);
    add(&m_timing.promptTokens, timing.promptTokens);
    add(&m_timing.cachedTokens, timing.cachedTokens);
    add(&m_timing.outputTokens, timing.outputTokens);
    ++m_timing.requests;
}

void HttpEngine::refuse(const QString &words) {
    // Sent along again, what was refused is refused again.
    m_history.resize(m_turnStart);
    QString message = tr("%1 declined this request.").arg(service());
    const QString said = quoted(words);
    if (!said.isEmpty())
        message += " " + said;
    fail({Problem::Refused, message});
}

void HttpEngine::stumble(const ServerError &error) {
    // What fits is only known for sure by the server. Without the older screens there may be
    // room enough, and nobody has to hear of it.
    if (local() && !m_begun && isTooLong(error) && leaveOutOldScreens()) {
        letGo(true);
        m_next.start(0);
        return;
    }
    handle(explain(error));
}

void HttpEngine::handle(const Trouble &trouble) {
    const int asked = retryAfter();
    if (trouble.passing && !m_begun && !m_retried && asked <= longestWait) {
        letGo(true);
        m_retried = true;
        m_next.start(asked < 0 ? shortWait : asked);
        return;
    }
    fail(trouble);
}

void HttpEngine::fail(const Trouble &trouble) {
    m_said.start();
    letGo(true);
    m_warm.invalidate();
    // Nothing came of it, so trying again shouldn't ask twice. What was done
    // in the steps before stays: the desktop has changed.
    if (m_history.size() == m_turnStart + 1)
        m_history.resize(m_turnStart);
    // What was added to this request says nothing about the next.
    m_steered.clear();
    m_busy = m_acting = false;
    m_down = trouble.down;
    comeBack();
    emit failed(trouble.problem, scrubbed(trouble.message));
}

void HttpEngine::letGo(bool abort) {
    ++m_attempt;
    m_silence.stop();
    m_next.stop();
    QNetworkReply *reply = std::exchange(m_reply, nullptr);
    if (!reply)
        return;
    reply->disconnect(this);
    if (abort || reply->isFinished()) {
        reply->abort();
        reply->deleteLater();
        return;
    }
    // Everything is in, only the end of the reply isn't. Cutting it off would
    // cost the connection.
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    QTimer::singleShot(longestWait, reply, &QNetworkReply::abort);
}

int HttpEngine::retryAfter() const {
    if (!m_reply)
        return -1;
    const QByteArray value = m_reply->rawHeader("Retry-After").trimmed();
    if (value.isEmpty())
        return -1;
    bool isNumber = false;
    double wait = value.toDouble(&isNumber) * 1000;
    if (!isNumber) {
        const QDateTime when = QDateTime::fromString(QString::fromLatin1(value), Qt::RFC2822Date);
        if (!when.isValid())
            return -1;
        wait = QDateTime::currentDateTimeUtc().msecsTo(when);
    }
    // Any longer than a day is all the same.
    return int(qBound(0.0, wait, 86400000.0));
}

HttpEngine::Trouble HttpEngine::networkTrouble() const {
    const int status = statusOf(m_reply);
    if ((status >= 300 && status < 400) || m_reply->error() == QNetworkReply::InsecureRedirectError)
        return {Problem::Failed, tr("%1 wants to send you on to another address, and Omargo doesn't take your key there. "
                                    "Check the address in Settings.").arg(service())};
    switch (m_reply->error()) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::TimeoutError:
        if (local())
            return {Problem::Unreachable, tr("%1 isn't running. Start it and try again.").arg(service())};
        return {Problem::Unreachable, tr("Can't reach %1. Check your internet connection and try again.").arg(service())};
    case QNetworkReply::SslHandshakeFailedError:
        return {Problem::Unreachable, tr("Can't make a secure connection to %1. Check the date and time of this PC, and "
                                         "the address in Settings.").arg(service())};
    default:
        return {Problem::Unreachable, tr("The connection to %1 was lost. Try again.").arg(service()), true};
    }
}

bool HttpEngine::ServerError::mentions(std::initializer_list<const char *> words) const {
    for (const char *word : words)
        if (message.contains(QLatin1String(word), Qt::CaseInsensitive) || code.contains(QLatin1String(word)))
            return true;
    return false;
}

// {"error": {"message", "type", "code"}}, {"error": "words"}, {"detail": "words"}
// or an event that is the error itself.
HttpEngine::ServerError HttpEngine::errorIn(int status, const QJsonValue &body) {
    const QJsonValue nested = body["error"];
    const QJsonValue details = nested.isObject() ? nested : body;
    ServerError error;
    error.status = status;
    error.message = nested.isString() ? nested.toString()
                                      : details["message"].toString(body["detail"].toString());
    error.type = details["type"].toString();
    error.code = details["code"].toString(details["details"]["error_code"].toString());
    const int number = details["code"].toInt();
    if (number >= 400 && number < 600)
        error.status = number;
    if (error.status < 400)
        error.status = statusFor(error.code) ? statusFor(error.code) : statusFor(error.type);
    return error;
}

bool HttpEngine::isTooLong(const ServerError &error) {
    return error.status == 413 || error.mentions({"context_length_exceeded", "context length", "context size", "context window", "prompt is too long", "too many tokens"});
}

HttpEngine::Trouble HttpEngine::explain(const ServerError &error) const {
    const QString name = service();
    if (error.mentions({"does not support tools", "support tool use", "tool use is not supported",
                        "tools are not supported"}))
        return {Problem::Unsupported, tr("%1 can't use tools, and without them it can't point or click. Pick another "
                                         "model in Settings.").arg(model())};
    if (error.mentions({"does not support image", "support image input", "image input is not supported", "mmproj",
                        "does not support vision", "not a multimodal model", "missing data required for image input",
                        "image_url is only supported", "invalid content type. image_url"}))
        return {Problem::Unsupported, tr("%1 can't look at pictures, so it can't see your screen. Pick another model in "
                                         "Settings.").arg(model())};
    if (error.mentions({"country, region, or territory", "location is not supported",
                        "unsupported_country_region_territory"}))
        return {Problem::Refused, tr("%1 isn't available in your country or region. Pick another AI in Settings.").arg(name)};
    if (error.mentions({"content_policy_violation", "content_filter", "invalid_prompt", "was flagged",
                        "requires moderation"}))
        return {Problem::Refused, tr("%1 declined this request.").arg(name)};
    if (isTooLong(error)) {
        if (const QString why = tooLong(); !why.isEmpty())
            return {Problem::Failed, why};
        return {Problem::TooLong, tr("This conversation got too long for %1. Start afresh, and Omargo asks your last request again.").arg(model())};
    }
    if (error.status == 402 || error.type == "insufficient_quota"
        || error.mentions({"insufficient_quota", "credit_balance_exhausted", "credit balance", "insufficient credits",
                           "spend_limit"}))
        return {Problem::Limit, tr("Your credit with %1 is used up. Add some on their website, or pick another AI in "
                                   "Settings.").arg(name)};
    if (error.status == 401 || error.mentions({"api key not valid", "invalid api key"}))
        return {Problem::SignIn, tr("%1 doesn't accept your key. Check it in Settings.").arg(name)};
    if (error.status == 403)
        return {Problem::SignIn, tr("%1 doesn't let your key do this. Check the key and the model in Settings.").arg(name)};
    if (error.status == 404) {
        if (error.mentions({"model", "no endpoints found"}))
            return {Problem::NotSetUp, tr("The model %1 isn't available. Pick another one in Settings.").arg(model())};
        return {Problem::NotSetUp, tr("There's no AI at the address of %1. Check it in Settings.").arg(name)};
    }
    if (error.status == 429)
        return {Problem::Limit, tr("%1 gets too many requests right now. Wait a moment and try again.").arg(name), true};

    const bool passing = error.status >= 500 || error.status == 408;
    // Some also say this of a tool that the model called in a way they can't read.
    const bool down = passing && !error.mentions({"tool call", "parse", "parsing"});
    const QString said = quoted(error.message);
    // Somebody else's server is down; one on this PC says what is wrong with it.
    if ((passing && !local()) || said.isEmpty())
        return {Problem::Failed, tr("Something went wrong at %1. Try again in a moment.").arg(name), passing, down};
    return {Problem::Failed, tr("%1 couldn't do this: %2").arg(name, said), passing, down};
}

// The provider's own words, when they are short enough to help.
QString HttpEngine::quoted(const QString &message) const {
    const QString words = scrubbed(message).simplified();
    static const QRegularExpression secrets(
        "\\b(sk|pk|rk|gsk|key|AIza|eyJ)[-_A-Za-z0-9.*]{8,}|\\bBearer\\s+\\S+|[-_A-Za-z0-9*]{32,}");
    return words.size() > 200 ? QString() : QString(words).replace(secrets, "…");
}

QString HttpEngine::scrubbed(QString text) const {
    return m_secret.isEmpty() ? text : text.replace(m_secret, "…");
}

bool HttpEngine::parseArguments(const QString &text, QJsonObject *arguments) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty() || trimmed == "null")
        return true;
    // In a list, since a document can't be a bare string, and some models put
    // the object in one.
    const QJsonArray values = QJsonDocument::fromJson("[" + trimmed.toUtf8() + "]").array();
    if (values.size() != 1)
        return false;
    const QJsonValue value = values.first();
    if (value.isObject())
        *arguments = value.toObject();
    else if (value.isString())
        return !value.toString().trimmed().startsWith('"') && parseArguments(value.toString(), arguments);
    return value.isObject();
}

QString HttpEngine::dataUri(const Picture &picture) {
    return "data:" + picture.mimeType + ";base64," + QString::fromLatin1(picture.data.toBase64());
}

QString HttpEngine::resultText(const Call &call) {
    QString text = call.result.text.trimmed().isEmpty() ? QString(call.ok ? "Done." : "It didn't work.") : call.result.text;
    if (!call.ok)
        text.prepend("Error: ");
    return text + pictureNote(call.result.pictures);
}

QString HttpEngine::pictureNote(const QList<Picture> &pictures) {
    for (const Picture &picture : pictures)
        if (isLeftOut(picture))
            return "\n(The picture that was here is out of date and left out.)";
    return {};
}
