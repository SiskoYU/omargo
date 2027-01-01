#include "responsesengine.h"

#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QUuid>

namespace {

// The models from before reasoning refuse to be asked for it, and there will
// be no new ones like that.
bool reasons(const QString &model) {
    static const QRegularExpression without("^(gpt-3|gpt-4|chatgpt-4)|-chat");
    return !without.match(model).hasMatch();
}

} // namespace

ResponsesEngine::ResponsesEngine(const Options &options, Token token, QObject *parent, Refused refused)
    : HttpEngine(options.address, parent), m_options(options), m_token(std::move(token)), m_refused(std::move(refused)),
      m_conversation(QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

void ResponsesEngine::reset() {
    HttpEngine::reset();
    m_conversation = QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool ResponsesEngine::goOnWith(const Choice &next) {
    if (next.model != m_options.model)
        passOn([](Entry *answer) {
            QJsonArray kept;
            for (const QJsonValue &item : std::as_const(answer->raw)) {
                QJsonObject plain = item.toObject();
                if (plain["type"].toString() == "reasoning")
                    continue;
                // By this name OpenAI knows that there was reasoning before it, and asks where it is.
                plain.remove("id");
                kept.append(plain);
            }
            answer->raw = kept;
        });
    m_options.model = next.model;
    m_options.fast = next.fast;
    m_noFast = false;
    return true;
}

void ResponsesEngine::authorize(std::function<void(const QString &, const QString &)> done) {
    const QString missing = m_options.plan ? tr("You're not signed in to ChatGPT. Sign in again in Settings.") : QString();
    if (!m_token)
        return done({}, missing);
    m_token([this, guard = QPointer<ResponsesEngine>(this), done, missing](const QString &token, const QString &error) {
        if (!guard)
            return;
        m_given = token;
        done(token, token.isEmpty() && error.isEmpty() ? missing : error);
    });
}

void ResponsesEngine::heat() {
    HttpEngine::heat();
    if (m_options.plan && m_token)
        m_token([](const QString &, const QString &) {});
}

void ResponsesEngine::dress(QNetworkRequest *request, const QString &secret) const {
    request->setRawHeader("Authorization", "Bearer " + secret.toUtf8());
}

QJsonObject ResponsesEngine::body() const {
    QJsonObject body{{"model", m_options.model}, {"input", input()}, {"store", false}, {"stream", true},
                     {"prompt_cache_key", m_conversation}};
    if (m_options.fast && !m_noFast)
        body["service_tier"] = "priority";
    if (!instructions().isEmpty())
        body["instructions"] = instructions();
    if (!tools().isEmpty()) {
        QJsonArray list;
        for (const QJsonValue &tool : tools()) {
            QJsonObject function = tool.toObject();
            function["type"] = "function";
            // Left to itself OpenAI makes every parameter required.
            function["strict"] = false;
            list.append(function);
        }
        body["tools"] = list;
    }
    if (reasons(m_options.model)) {
        body["include"] = QJsonArray{"reasoning.encrypted_content"};
        // The pro models think long or not at all.
        if (!m_options.model.contains("-pro"))
            body["reasoning"] = QJsonObject{{"effort", "low"}};
    }
    return body;
}

QJsonArray ResponsesEngine::input() const {
    const auto parts = [](const QString &text, const QList<Picture> &pictures) {
        QJsonArray content;
        if (!text.isEmpty())
            content.append(QJsonObject{{"type", "input_text"}, {"text", text}});
        // Text on a screen is small, and without this a model may get a shrunken copy.
        for (const Picture &picture : pictures)
            if (!isLeftOut(picture))
                content.append(QJsonObject{{"type", "input_image"}, {"image_url", dataUri(picture)}, {"detail", "high"}});
        return content;
    };
    const auto say = [&parts](QJsonArray *list, const QString &text, const QList<Picture> &pictures) {
        const QJsonArray content = parts(text + pictureNote(pictures), pictures);
        if (!content.isEmpty())
            list->append(QJsonObject{{"type", "message"}, {"role", "user"}, {"content", content}});
    };

    QJsonArray list;
    for (const Entry &entry : history()) {
        if (entry.fromUser) {
            say(&list, entry.message.text, entry.message.pictures);
            continue;
        }
        for (const QJsonValue &item : entry.raw)
            list.append(item);
        if (entry.raw.isEmpty())
            list.append(QJsonObject{{"type", "message"}, {"role", "assistant"},
                                    {"content", QJsonArray{QJsonObject{{"type", "output_text"},
                                                                       {"text", entry.message.text}}}}});
        for (const Call &call : entry.calls) {
            QJsonObject output{{"type", "function_call_output"}, {"call_id", call.id}};
            const QJsonArray content = parts(resultText(call), call.result.pictures);
            if (content.size() > 1)
                output["output"] = content;
            else
                output["output"] = resultText(call);
            list.append(output);
        }
        say(&list, entry.note, {});
    }
    return list;
}

void ResponsesEngine::begin() {
    m_items.clear();
    m_refusal.clear();
}

void ResponsesEngine::read(const EventStream::Event &event) {
    const QJsonObject message = QJsonDocument::fromJson(event.data).object();
    const QString type = message["type"].toString();
    const QJsonObject response = message["response"].toObject();
    if (type == "response.output_text.delta") {
        show(message["delta"].toString());
    } else if (type == "response.refusal.delta") {
        m_refusal += message["delta"].toString();
    } else if (type == "response.output_item.added") {
        if (message["item"]["type"].toString() == "function_call")
            begun();
    } else if (type == "response.output_item.done") {
        m_items[message["output_index"].toInt()] = message["item"].toObject();
    } else if (type == "response.completed") {
        wrapUp(response);
    } else if (type == "response.incomplete") {
        if (response["incomplete_details"]["reason"].toString() == "content_filter")
            return refuse();
        cutShort();
        wrapUp(response);
    } else if (type == "response.failed") {
        stumble(errorIn(0, response));
    } else if (type == "error") {
        stumble(errorIn(0, message));
    }
}

void ResponsesEngine::wrapUp(const QJsonObject &response) {
    if (const QJsonObject usage = response["usage"].toObject(); !usage.isEmpty())
        emit tokensUsed(usage["input_tokens"].toInt(), usage["input_tokens_details"]["cached_tokens"].toInt(), usage["output_tokens"].toInt());
    if (!m_refusal.isEmpty())
        return refuse(m_refusal);
    if (m_items.isEmpty()) {
        const QJsonArray output = response["output"].toArray();
        for (qsizetype i = 0; i < output.size(); ++i)
            m_items[int(i)] = output.at(i).toObject();
    }
    for (const QJsonObject &item : std::as_const(m_items)) {
        const QString type = item["type"].toString();
        // OpenAI doesn't keep them for us, so one that isn't sealed inside can't be looked up either.
        if (type == "reasoning" && item["encrypted_content"].toString().isEmpty())
            continue;
        if (type == "function_call") {
            Call call;
            call.id = item["call_id"].toString();
            call.name = item["name"].toString();
            call.broken = !parseArguments(item["arguments"].toString(), &call.arguments);
            answer().calls.append(call);
        }
        answer().raw.append(item);
    }
    // Reasoning has to be followed by what it led to, or the next request is refused.
    while (!answer().raw.isEmpty() && answer().raw.last()["type"].toString() == "reasoning")
        answer().raw.removeLast();
    complete();
}

HttpEngine::Trouble ResponsesEngine::explain(const ServerError &error) const {
    if (error.code == "subscription_sharing_user_not_eligible")
        return {Problem::Refused, tr("This ChatGPT plan can't be used in other apps. Pick another AI in Settings.")};
    if (error.code == "subscription_sharing_usage_limit_exceeded")
        return {Problem::Limit, tr("Your ChatGPT plan has no room left for Omargo right now. See Usage in ChatGPT's "
                                   "settings, or pick another AI in Settings.")};
    if (error.code == "subscription_sharing_usage_unavailable" || error.code == "subscription_sharing_user_unavailable")
        return {Problem::Failed, tr("ChatGPT can't look up your plan right now. Try again in a moment."), true};
    if (error.code == "subscription_sharing_unsupported_capability" && m_options.fast && !m_noFast) {
        m_noFast = true;
        return {Problem::Unsupported, tr("%1 has no fast mode with a ChatGPT plan. Turn it off in Settings.").arg(model()), true};
    }
    if (error.code == "subscription_sharing_unsupported_capability")
        return {Problem::Unsupported, tr("%1 can't do this with a ChatGPT plan. Pick another model in Settings.").arg(model())};
    if (m_options.plan && (error.status == 401 || error.code.startsWith("chatpass_"))) {
        // A new token may do where this one doesn't, without a new sign-in.
        const bool again = error.status == 401 && m_refused && m_turnedDown != m_given;
        if (again) {
            m_turnedDown = m_given;
            m_refused(m_given);
        }
        return {Problem::SignIn, tr("ChatGPT doesn't accept your sign-in any more. Sign in again in Settings."), again};
    }
    // Without a code this is a policy, of which the region is the usual one.
    if (m_options.plan && error.status == 403)
        return {Problem::Refused, tr("ChatGPT doesn't allow this from your account or your country. Pick another AI in "
                                     "Settings.")};
    return HttpEngine::explain(error);
}
