#include "chatengine.h"

#include <QJsonDocument>
#include <QLocale>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>

#include "loosejson.h"

namespace {

const QString thinkStart = QStringLiteral("<think>"), thinkEnd = QStringLiteral("</think>");
const QString callStart = QStringLiteral("<tool_call>");

// Ollama counts in nanoseconds, and only what there was to do.
Engine::Timing timingIn(const QJsonObject &last) {
    const auto milliseconds = [&](const char *name) { return last[QLatin1String(name)].isDouble() ? qint64(last[QLatin1String(name)].toDouble() / 1e6) : -1; };
    Engine::Timing timing;
    timing.total = milliseconds("total_duration");
    timing.load = milliseconds("load_duration");
    timing.prompt = milliseconds("prompt_eval_duration");
    timing.output = milliseconds("eval_duration");
    timing.promptTokens = last["prompt_eval_count"].toInt(-1);
    timing.cachedTokens = last["prompt_eval_cached_count"].toInt(-1);
    timing.outputTokens = last["eval_count"].toInt(-1);
    return timing;
}

} // namespace

ChatEngine::ChatEngine(const Options &options, QObject *parent)
    : HttpEngine(options.address, parent), m_options(options), m_native(options.provider == "ollama") {
    // Loading a model from disk can take a minute and more.
    if (options.local)
        setPatience(120000);
}

bool ChatEngine::goOnWith(const Choice &next) {
    passOn([](Entry *answer) {
        answer->extra = {};
        for (Call &call : answer->calls)
            call.extra = {};
    });
    m_options.model = next.model;
    m_options.profile = next.profile;
    m_options.points = next.points;
    return true;
}

QString ChatEngine::service() const {
    static const QHash<QString, QString> names{
        {"ollama", "Ollama"}, {"llamacpp", "llama.cpp"}, {"lmstudio", "LM Studio"},
        {"openrouter", "OpenRouter"}, {"mistral", "Mistral"}, {"gemini", "Gemini"},
    };
    return names.value(m_options.provider, m_options.address.host());
}

QUrl ChatEngine::endpoint() const {
    if (!m_native)
        return under("/chat/completions");
    QUrl url = under({});
    QString path = url.path();
    if (path.endsWith("/v1"))
        path.chop(3);
    url.setPath(path + "/api/chat");
    return url;
}

void ChatEngine::authorize(std::function<void(const QString &, const QString &)> done) {
    if (!m_options.check)
        return done(m_options.key, {});
    m_options.check(m_options.model, [this, guard = QPointer<ChatEngine>(this), done](const QString &problem) {
        if (guard)
            done(m_options.key, problem);
    });
}

void ChatEngine::dress(QNetworkRequest *request, const QString &secret) const {
    if (!secret.isEmpty())
        request->setRawHeader("Authorization", "Bearer " + secret.toUtf8());
}

Engine::Manner ChatEngine::manner() const {
    Manner manner;
    manner.units = m_options.profile.normalized ? Units::Normalized : Units::Pixels;
    manner.compact = m_options.profile.compact;
    manner.points = m_options.points;
    if (m_native)
        manner.context = m_options.profile.context;
    return manner;
}

QString ChatEngine::tooLong() const {
    const int larger = m_native && m_options.larger ? m_options.larger(m_options.model, m_options.profile.context) : 0;
    if (larger <= m_options.profile.context)
        return {};
    return tr("There is more on the screen, or in this conversation, than %1 has room for. Choose “%2 tokens” in Settings, or start over.").arg(m_options.model, QLocale(QLocale::English).toString(larger));
}

// Its last answer asks for exactly what one of the few before it did.
bool ChatEngine::isStuck() const {
    constexpr qsizetype farBack = 4;
    const auto wanted = [](const Entry &entry) {
        QJsonArray all;
        for (const Call &call : entry.calls)
            all << QJsonArray{call.name, call.arguments};
        return all;
    };
    if (history().isEmpty() || history().last().calls.isEmpty())
        return false;
    const QJsonArray last = wanted(history().last());
    for (qsizetype i = history().size() - 2, seen = 0; i >= 0 && !history().at(i).fromUser && seen < farBack; --i, ++seen)
        if (wanted(history().at(i)) == last)
            return true;
    return false;
}

QJsonObject ChatEngine::native(const QJsonArray &messages) const {
    // The usual size has room for the instructions, the tools, a picture and a
    // good number of steps. More would take memory that the model itself needs.
    QJsonObject options{{"num_ctx", m_options.profile.context}};
    if (m_options.profile.steady) {
        // Always the likeliest word means the same words every time, so a model that
        // is stuck stays stuck. Then some chance is what gets it out.
        options["temperature"] = isStuck() ? 0.7 : 0;
        // Meant to keep a conversation lively. In a coordinate or a number of a
        // control it changes the digits that came by before.
        options["presence_penalty"] = 0;
        options["frequency_penalty"] = 0;
        options["repeat_penalty"] = 1;
    }
    QJsonObject body{{"model", m_options.model}, {"messages", messages}, {"keep_alive", "30m"}, {"options", options}};
    if (m_options.profile.direct)
        body["think"] = false;
    // Without room Ollama leaves out a part from the middle by itself, which may be
    // the rules. It says so instead now, except where nothing may change.
    if (!m_options.profile.isUsual())
        body["truncate"] = false;
    return body;
}

void ChatEngine::heat() {
    // Nothing was asked yet, so nothing of the user's goes to another machine: the
    // instructions have their own words in them.
    if (!isHere())
        return HttpEngine::heat();
    if (m_native) {
        // First only the model, for a request that comes now would break off the rest.
        const QNetworkReply *reply = postQuietly(endpoint(), native({}), m_options.key);
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            if (reply->error() == QNetworkReply::NoError)
                readAhead();
        });
        return;
    }
    // Halfway a conversation this would take the place of that in a server that remembers only
    // what came last, and then all of it has to be read again.
    constexpr qint64 stays = 30 * 60 * 1000;
    if (idle() >= 0 && idle() < stays)
        return HttpEngine::heat();
    // One word of an answer loads the model, and has it read the instructions
    // and tools, which it then remembers for the real request.
    QJsonArray messages;
    if (!instructions().isEmpty())
        messages.append(QJsonObject{{"role", "system"}, {"content", instructions()}});
    messages.append(QJsonObject{{"role", "user"}, {"content", "Hi"}});
    QJsonObject body{{"model", m_options.model}, {"messages", messages}, {"max_tokens", 1}};
    if (!tools().isEmpty())
        body["tools"] = toolList();
    postQuietly(endpoint(), body, m_options.key);
}

// Ollama can go back to a few places in what it has read, and one of those is right before the
// answer. So with an answer that is empty that is at the end of what the next request begins with.
QJsonObject ChatEngine::opening() const {
    if (!m_native || !isHere() || instructions().isEmpty())
        return {};
    QJsonArray begins = messages();
    // What they say next goes on in the same message, and some models read the last answer in
    // another way than those before it.
    if (!history().isEmpty() && (history().last().fromUser || history().last().calls.isEmpty()))
        begins.removeLast();
    begins.append(QJsonObject{{"role", "assistant"}, {"content", ""}});
    QJsonObject body = native(begins);
    QJsonObject options = body["options"].toObject();
    options["num_predict"] = 1;
    body["options"] = options;
    body["stream"] = false;
    if (!tools().isEmpty())
        body["tools"] = toolList();
    return body;
}

QJsonArray ChatEngine::toolList() const {
    QJsonArray list;
    for (const QJsonValue &tool : tools())
        list.append(QJsonObject{{"type", "function"}, {"function", tool}});
    return list;
}

QJsonObject ChatEngine::body() const {
    QJsonObject body = m_native ? native(messages()) : QJsonObject{{"model", m_options.model}, {"messages", messages()}};
    body["stream"] = true;
    if (!tools().isEmpty())
        body["tools"] = toolList();
    // Every Gemini model takes this one, and without it some think for half a minute.
    if (m_options.provider == "gemini")
        body["reasoning_effort"] = "low";
    if (m_options.provider == "openrouter") {
        if (about().thinks)
            body["reasoning"] = QJsonObject{{"effort", "low"}};
        // The others remember what they have read by themselves.
        if (m_options.model.startsWith("anthropic/"))
            body["cache_control"] = QJsonObject{{"type", "ephemeral"}};
    }
    return body;
}

QJsonArray ChatEngine::messages() const {
    // Mistral's models refuse a user's message right after a tool's.
    static const QRegularExpression strict("(mi|minis|magis|devs|pix|voxs)tral", QRegularExpression::CaseInsensitiveOption);
    const bool takesTurns = m_options.provider == "mistral" || strict.match(m_options.model).hasMatch();

    QJsonArray list;
    if (!instructions().isEmpty())
        list.append(QJsonObject{{"role", "system"}, {"content", instructions()}});

    // What the user said since the last answer, as one message: many chat
    // templates break on two in a row.
    QStringList words;
    QList<Picture> pictures;
    const auto flush = [&] {
        if (words.isEmpty() && pictures.isEmpty())
            return;
        if (takesTurns && list.last()["role"].toString() == "tool")
            list.append(QJsonObject{{"role", "assistant"}, {"content", "OK."}});
        list.append(userMessage(words.join("\n\n"), pictures));
        words.clear();
        pictures.clear();
    };

    for (const Entry &entry : history()) {
        if (entry.fromUser) {
            if (!entry.message.text.isEmpty())
                words.append(entry.message.text);
            pictures += entry.message.pictures;
            continue;
        }
        flush();
        list.append(answerMessage(entry));

        QList<Picture> shown;
        for (const Call &call : entry.calls) {
            QJsonObject message{{"role", "tool"}, {"tool_call_id", call.id}, {"content", resultText(call)}};
            message[m_native ? "tool_name" : "name"] = call.name;
            QJsonArray images;
            for (const Picture &picture : call.result.pictures) {
                if (isLeftOut(picture))
                    continue;
                if (m_native)
                    images.append(QString::fromLatin1(picture.data.toBase64()));
                else
                    shown.append(picture);
            }
            if (!images.isEmpty())
                message["images"] = images;
            list.append(message);
        }
        if (!entry.note.isEmpty())
            words.append(entry.note);
        // A tool's message holds only text here, so its picture comes after
        // all of them, as if the user showed it.
        if (!shown.isEmpty())
            words.append("The screen now:");
        pictures += shown;
    }
    flush();
    return list;
}

QJsonObject ChatEngine::userMessage(const QString &words, const QList<Picture> &pictures) const {
    const QString text = words + pictureNote(pictures);
    QJsonArray images;
    for (const Picture &picture : pictures) {
        if (isLeftOut(picture))
            continue;
        if (m_native)
            images.append(QString::fromLatin1(picture.data.toBase64()));
        else
            images.append(QJsonObject{{"type", "image_url"}, {"image_url", QJsonObject{{"url", dataUri(picture)}}}});
    }
    QJsonObject message{{"role", "user"}, {"content", text}};
    if (images.isEmpty())
        return message;
    if (m_native) {
        message["images"] = images;
        return message;
    }
    if (!text.isEmpty())
        images.prepend(QJsonObject{{"type", "text"}, {"text", text}});
    message["content"] = images;
    return message;
}

QJsonObject ChatEngine::answerMessage(const Entry &entry) const {
    QJsonObject message = entry.extra;
    message["role"] = "assistant";
    if (!entry.message.text.isEmpty() || entry.calls.isEmpty())
        message["content"] = entry.message.text;
    if (entry.calls.isEmpty())
        return message;
    QJsonArray calls;
    for (const Call &call : entry.calls) {
        QJsonObject function{{"name", call.name}};
        if (m_native)
            function["arguments"] = call.arguments;
        else
            function["arguments"] = QString::fromUtf8(QJsonDocument(call.arguments).toJson(QJsonDocument::Compact));
        QJsonObject item = call.extra;
        item["id"] = call.id;
        item["type"] = "function";
        item["function"] = function;
        calls.append(item);
    }
    message["tool_calls"] = calls;
    return message;
}

void ChatEngine::begin() {
    m_pieces.clear();
    m_thoughts.clear();
    m_tail.clear();
    m_held.clear();
    m_ended = m_thinking = false;
    m_holding = !tools().isEmpty();
}

void ChatEngine::read(const EventStream::Event &event) {
    if (event.data.trimmed() == "[DONE]")
        return wrapUp();
    const QJsonObject chunk = QJsonDocument::fromJson(event.data).object();
    if (!chunk["error"].isUndefined() && !chunk["error"].isNull())
        return stumble(errorIn(0, chunk));

    const QJsonValue choice = chunk["choices"][0];
    const QJsonObject message = (m_native ? chunk["message"] : choice["delta"]).toObject();
    const QString reason = (m_native ? chunk["done_reason"] : choice["finish_reason"]).toString();
    for (const QJsonValue &piece : message["tool_calls"].toArray())
        addPiece(piece.toObject());
    m_thoughts += message[thoughtsField()].toString();
    addReasoning(message["reasoning_details"].toArray());

    if (reason == "content_filter")
        return refuse();
    if (!reason.isEmpty())
        m_ended = true;
    if (reason == "length")
        cutShort();
    if (m_native && chunk["done"].toBool())
        took(timingIn(chunk));

    QString text = message["content"].toString();
    // Mistral's thinking models send a list, with their thoughts apart.
    for (const QJsonValue &part : message["content"].toArray())
        if (part["type"].toString() == "text")
            text += part["text"].toString();
    // Nothing of this object may be used after the app has had the text, unless
    // the answer still goes on.
    if (m_native && chunk["done"].toBool()) {
        m_tail += text;
        return wrapUp();
    }
    write(text);
}

void ChatEngine::closed() {
    if (m_ended)
        wrapUp();
}

void ChatEngine::addPiece(const QJsonObject &piece) {
    const QJsonObject function = piece["function"].toObject();
    const QString id = piece["id"].toString(), name = function["name"].toString();
    const QJsonValue arguments = function["arguments"];
    const QJsonValue number = piece.contains("index") ? piece["index"] : function["index"];
    const int index = number.isDouble() ? number.toInt() : -1;

    // Which call it belongs to: by index, or by id, or else the last one. A
    // name with another id is another call, whatever its index says, and one
    // with its arguments as an object is complete as it is.
    Piece *known = nullptr;
    for (Piece &candidate : m_pieces)
        if (index >= 0 ? candidate.index == index : !id.isEmpty() && candidate.id == id)
            known = &candidate;
    if (!known && index < 0 && id.isEmpty() && name.isEmpty() && !m_pieces.isEmpty())
        known = &m_pieces.last();
    if (known && !name.isEmpty()
        && (known->whole || arguments.isObject() || (!id.isEmpty() && !known->id.isEmpty() && id != known->id)))
        known = nullptr;
    if (!known) {
        m_pieces.append(Piece());
        known = &m_pieces.last();
        known->index = index;
    }

    begun();
    if (!id.isEmpty())
        known->id = id;
    if (!name.isEmpty())
        known->name = name;
    if (arguments.isObject()) {
        known->arguments = QString::fromUtf8(QJsonDocument(arguments.toObject()).toJson(QJsonDocument::Compact));
        known->whole = true;
    } else if (arguments.isString()) {
        known->arguments += arguments.toString();
    } else if (!arguments.isNull() && !arguments.isUndefined()) {
        // A list or a number. The model hears that it won't do, rather than
        // have the tool called without what it meant to say.
        known->arguments += QString::fromUtf8(QJsonDocument(QJsonArray{arguments}).toJson(QJsonDocument::Compact));
    }
    // Gemini signs its calls and refuses them back without the signature.
    for (auto field = piece.begin(); field != piece.end(); ++field)
        if (field.key() != "index" && field.key() != "id" && field.key() != "type" && field.key() != "function")
            known->extra[field.key()] = field.value();
}

// OpenRouter passes on a model's own thinking in pieces, and that model may
// only go on with it when it comes back whole.
void ChatEngine::addReasoning(const QJsonArray &details) {
    if (details.isEmpty())
        return;
    QJsonArray whole = answer().extra["reasoning_details"].toArray();
    for (const QJsonValue &detail : details) {
        QJsonObject piece = detail.toObject();
        const QJsonObject last = whole.isEmpty() ? QJsonObject() : whole.last().toObject();
        if (whole.isEmpty() || last["type"] != piece["type"] || last["index"] != piece["index"]) {
            whole.append(piece);
            continue;
        }
        QJsonObject joined = last;
        for (auto field = piece.begin(); field != piece.end(); ++field) {
            const QString key = field.key();
            if (key == "text" || key == "summary" || key == "data")
                joined[key] = last[key].toString() + field.value().toString();
            else if (!field.value().isNull())
                joined[key] = field.value();
        }
        whole.replace(whole.size() - 1, joined);
    }
    answer().extra["reasoning_details"] = whole;
}

void ChatEngine::write(const QString &text) {
    if (text.isEmpty())
        return;
    const QString words = withoutThoughts(text);
    if (!m_holding)
        return show(words);
    m_held += words;
    if (!mayBeCall(m_held)) {
        m_holding = false;
        show(std::exchange(m_held, {}));
    }
}

// Takes out what is between <think> and </think>, also when a tag comes in pieces.
QString ChatEngine::withoutThoughts(const QString &text) {
    m_tail += text;
    QString words;
    for (;;) {
        const qsizetype start = m_thinking ? -1 : m_tail.indexOf(thinkStart), end = m_tail.indexOf(thinkEnd);
        if (start >= 0 && (end < 0 || start < end)) {
            words += m_tail.left(start);
            m_tail.remove(0, start + thinkStart.size());
            m_thinking = true;
        } else if (end >= 0) {
            // An end without a start: the template began the thinking, so all
            // before this was a thought.
            if (!m_thinking) {
                words.clear();
                m_held.clear();
                m_holding = !tools().isEmpty();
                retract();
            }
            m_tail.remove(0, end + thinkEnd.size());
            m_thinking = false;
        } else {
            break;
        }
    }
    qsizetype keep = qMin(m_tail.size(), thinkEnd.size() - 1);
    while (keep > 0 && !thinkStart.startsWith(m_tail.right(keep)) && !thinkEnd.startsWith(m_tail.right(keep)))
        --keep;
    if (!m_thinking)
        words += m_tail.chopped(keep);
    m_tail = m_tail.right(keep);
    return words;
}

bool ChatEngine::mayBeCall(const QString &text) const {
    const QString start = text.trimmed();
    const auto matches = [&start](const QString &sign) { return start.startsWith(sign) || sign.startsWith(start); };
    return matches(callStart) || matches("{") || matches("```");
}

// The user asks what a call looks like. Then one that is written out is the answer,
// and nothing to do.
bool ChatEngine::wantsToSeeOne() const {
    static const QRegularExpression asks("\\b(show|give|write|print|explain|describe|what|how|which|toon|laat|geef|schrijf|leg|wat|hoe|welke|zeig|gib|schreib|erklär|wie|was|welche"
                                         "|montre|donne|écris|explique|comment|quel|muestra|dame|escribe|explica|cómo|qué)\\w*\\b[^.!?\\n]*"
                                         "(?<![.\\w])(json|syntax|snippet|code ?blo(ck|k)|block of code|(tool|function)[ -]?calls?)\\b",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    for (auto entry = history().crbegin(); entry != history().crend(); ++entry)
        if (entry->fromUser)
            // Their own words, and not what is on the screen.
            return asks.match(entry->message.text.section("\n<screen>\n", 0, 0)).hasMatch();
    return false;
}

// Small models often write a call as text instead of making it. That counts
// when it is all they wrote, and names a tool that exists.
QList<HttpEngine::Call> ChatEngine::callsIn(const QString &text) const {
    static const QRegularExpression tagged("^\\s*<tool_call>(.*?)(</tool_call>|$)",
                                           QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression fenced("^\\s*```\\w*\\s(.*)```\\s*$", QRegularExpression::DotMatchesEverythingOption);
    QStringList candidates;
    QString rest = text;
    for (auto match = tagged.match(rest); match.hasMatch(); match = tagged.match(rest)) {
        candidates.append(match.captured(1));
        rest.remove(0, match.capturedEnd());
    }
    if (candidates.isEmpty()) {
        if (wantsToSeeOne())
            return {};
        const auto fence = fenced.match(text);
        candidates.append(fence.hasMatch() ? fence.captured(1) : text);
        rest.clear();
    }
    if (!rest.trimmed().isEmpty())
        return {};

    QList<Call> calls;
    for (const QString &candidate : std::as_const(candidates)) {
        QJsonObject written = QJsonDocument::fromJson(candidate.trimmed().toUtf8()).object();
        if (written["function"].isObject())
            written = written["function"].toObject();
        const QJsonValue arguments = written.contains("arguments") ? written["arguments"] : written["parameters"];
        Call call;
        call.name = written["name"].toString();
        if (!knowsTool(call.name) || arguments.isUndefined())
            return {};
        if (arguments.isObject())
            call.arguments = arguments.toObject();
        else
            call.broken = !(arguments.isString() || arguments.isNull())
                || !parseArguments(arguments.toString(), &call.arguments);
        calls.append(call);
    }
    return calls;
}

// Some servers leave the id out, or give every call the same one. Mistral
// takes nine letters and digits and nothing else.
QString ChatEngine::freshId(const QString &id) {
    bool taken = id.isEmpty();
    for (const Entry &entry : history())
        for (const Call &call : entry.calls)
            taken = taken || call.id == id;
    for (const Call &call : std::as_const(answer().calls))
        taken = taken || call.id == id;
    return taken ? QString("call%1").arg(++m_ids, 5, 10, QChar('0')) : id;
}

void ChatEngine::wrapUp() {
    const QString last = withoutThoughts({});
    m_held += last;
    if (!m_thinking)
        m_held += m_tail;
    m_tail.clear();

    for (const Piece &piece : std::as_const(m_pieces)) {
        if (piece.name.isEmpty())
            continue;
        Call call;
        call.name = piece.name;
        call.extra = piece.extra;
        call.id = freshId(piece.id);
        call.broken = !parseArguments(piece.arguments, &call.arguments);
        answer().calls.append(call);
    }
    if (answer().calls.isEmpty() && m_holding && !wasCutShort()) {
        for (Call call : callsIn(m_held)) {
            call.id = freshId({});
            answer().calls.append(call);
        }
        if (!answer().calls.isEmpty())
            m_held.clear();
    }
    // Half a call written as text is no answer either.
    if (wasCutShort() && m_holding)
        m_held.clear();
    // Not for the user, but a model in the middle of its work goes on from
    // what it thought, and some servers insist on having it back.
    if (!m_thoughts.isEmpty() && !answer().calls.isEmpty())
        answer().extra[thoughtsField()] = m_thoughts;
    for (Call &call : answer().calls)
        for (const QJsonValue &tool : tools())
            if (tool["name"].toString() == call.name)
                call.arguments = LooseJson::asMeant(call.arguments, tool["parameters"].toObject());
    complete();
    show(m_held);
}
