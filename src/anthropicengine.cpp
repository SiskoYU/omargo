#include "anthropicengine.h"

#include <QJsonDocument>
#include <QRegularExpression>

namespace {

// Before Claude 4.6 a model only thought with a budget, which costs more time
// than it is worth here, and none of them took an effort like the later ones.
bool thinksByItself(const QString &model) {
    static const QRegularExpression before("^claude-(3|instant|2|(opus|sonnet|haiku)-4(-[015])?(-\\d{8})?$)");
    return !before.match(model).hasMatch();
}

// These have a safety check that is now and then wrong about a harmless
// request, and take the word "default" for another model to have a go then.
bool hasFallback(const QString &model) {
    static const QRegularExpression ones("^claude-(fable-5-[12]|opus-5(-[56])?|sonnet-5-[56])$");
    return ones.match(model).hasMatch();
}

const QJsonObject cached{{"type", "ephemeral"}};

QJsonObject textBlock(const QString &text) {
    return {{"type", "text"}, {"text", text}};
}

} // namespace

AnthropicEngine::AnthropicEngine(const Options &options, QObject *parent)
    : HttpEngine(options.address, parent), m_options(options) {}

bool AnthropicEngine::goOnWith(const Choice &next) {
    passOn([](Entry *answer) {
        QJsonArray kept;
        for (const QJsonValue &block : std::as_const(answer->raw))
            if (!QStringList{"thinking", "redacted_thinking", "fallback"}.contains(block["type"].toString()))
                kept.append(block);
        answer->raw = kept;
    });
    m_options.model = next.model;
    return true;
}

void AnthropicEngine::dress(QNetworkRequest *request, const QString &secret) const {
    request->setRawHeader("x-api-key", secret.toUtf8());
    request->setRawHeader("anthropic-version", "2026-10-21");
    QByteArrayList betas;
    if (thinksByItself(m_options.model))
        betas.append("thinking-binding-controls-2026-08-01");
    if (hasFallback(m_options.model))
        betas.append("server-side-fallback-2026-07-01");
    if (!betas.isEmpty())
        request->setRawHeader("anthropic-beta", betas.join(','));
}

QJsonObject AnthropicEngine::body() const {
    QJsonObject body{{"model", m_options.model}, {"max_tokens", 32000}, {"stream", true}, {"messages", messages()}};
    if (!instructions().isEmpty()) {
        QJsonObject system = textBlock(instructions());
        // The tools come before this, so it covers them too.
        system["cache_control"] = cached;
        body["system"] = QJsonArray{system};
    }
    if (!tools().isEmpty()) {
        QJsonArray list;
        for (const QJsonValue &tool : tools())
            list.append(QJsonObject{{"name", tool["name"]}, {"description", tool["description"]},
                                    {"input_schema", tool["parameters"]}});
        body["tools"] = list;
    }
    if (thinksByItself(m_options.model)) {
        body["output_config"] = QJsonObject{{"effort", "low"}};
        // Leaving out an old picture changes what an earlier thought was based
        // on, and Claude refuses such a thought. This drops it instead.
        body["thinking"] = QJsonObject{{"type", "adaptive"},
                                       {"block_binding", QJsonObject{{"prefix_mismatch_behavior", "drop_block"}}}};
    }
    if (hasFallback(m_options.model))
        body["fallbacks"] = "default";
    return body;
}

QJsonArray AnthropicEngine::messages() const {
    struct Turn {
        QString role;
        QJsonArray content;
        bool showsScreen = false;
    };
    QList<Turn> turns;
    const auto add = [&turns](const QString &role, const QJsonObject &block) {
        if (turns.isEmpty() || turns.last().role != role)
            turns.append({role, {}, false});
        turns.last().content.append(block);
    };
    const auto picturesOf = [&turns](const QList<Picture> &pictures) {
        QJsonArray blocks;
        for (const Picture &picture : pictures)
            if (!isLeftOut(picture))
                blocks.append(QJsonObject{{"type", "image"},
                                          {"source", QJsonObject{{"type", "base64"}, {"media_type", picture.mimeType},
                                                                 {"data", QString::fromLatin1(picture.data.toBase64())}}}});
        return blocks;
    };

    for (const Entry &entry : history()) {
        if (entry.fromUser) {
            const QString text = entry.message.text + pictureNote(entry.message.pictures);
            if (!text.trimmed().isEmpty())
                add("user", textBlock(text));
            for (const QJsonValue &block : picturesOf(entry.message.pictures)) {
                add("user", block.toObject());
                turns.last().showsScreen = true;
            }
            continue;
        }
        for (const QJsonValue &block : entry.raw)
            add("assistant", block.toObject());
        if (entry.raw.isEmpty())
            add("assistant", textBlock(entry.message.text));
        for (const Call &call : entry.calls) {
            const QJsonArray pictures = picturesOf(call.result.pictures);
            QJsonArray content{textBlock(resultText(call))};
            for (const QJsonValue &block : pictures)
                content.append(block);
            QJsonObject result{{"type", "tool_result"}, {"tool_use_id", call.id}, {"content", content}};
            // An error may only hold text; with a picture, its words have to say it.
            if (!call.ok && pictures.isEmpty())
                result["is_error"] = true;
            add("user", result);
            if (!pictures.isEmpty())
                turns.last().showsScreen = true;
        }
        if (!entry.note.isEmpty())
            add("user", textBlock(entry.note));
    }

    // Two places to go on reading from next time: the end, and the last point
    // before the pictures. The end no longer matches once a picture before it
    // is left out; what comes before the pictures stays as it is.
    const auto mark = [](Turn *turn) {
        QJsonObject last = turn->content.last().toObject();
        last["cache_control"] = cached;
        turn->content.replace(turn->content.size() - 1, last);
    };
    if (!turns.isEmpty())
        mark(&turns.last());
    qsizetype first = 0;
    while (first < turns.size() && !turns.at(first).showsScreen)
        ++first;
    for (qsizetype i = first - 1; i >= 0 && first < turns.size(); --i) {
        if (turns.at(i).role != "user")
            continue;
        mark(&turns[i]);
        break;
    }

    QJsonArray list;
    for (const Turn &turn : std::as_const(turns))
        list.append(QJsonObject{{"role", turn.role}, {"content", turn.content}});
    return list;
}

void AnthropicEngine::begin() {
    m_blocks.clear();
    m_inputs.clear();
    m_stopReason.clear();
    m_explanation.clear();
}

void AnthropicEngine::read(const EventStream::Event &event) {
    const QJsonObject message = QJsonDocument::fromJson(event.data).object();
    const QString type = message["type"].toString();
    const int index = message["index"].toInt();
    if (type == "content_block_start") {
        const QJsonObject block = message["content_block"].toObject();
        const QString kind = block["type"].toString();
        if (kind == "tool_use")
            begun();
        // Another model takes over from here. It can't use the thoughts and
        // calls of the one that stopped; the words stay.
        if (kind == "fallback") {
            m_inputs.clear();
            m_blocks.removeIf([](const auto &earlier) {
                const QString type = earlier.value()["type"].toString();
                return type != "text" && type != "fallback";
            });
        }
        m_blocks[index] = block;
    } else if (type == "content_block_delta") {
        const QJsonObject delta = message["delta"].toObject();
        if (delta["type"].toString() == "input_json_delta") {
            m_inputs[index] += delta["partial_json"].toString();
            return;
        }
        addTo(&m_blocks[index], delta);
        if (delta["type"].toString() == "text_delta")
            show(delta["text"].toString());
    } else if (type == "message_delta") {
        const QJsonObject delta = message["delta"].toObject();
        m_stopReason = delta["stop_reason"].toString();
        m_explanation = delta["stop_details"]["explanation"].toString();
    } else if (type == "message_stop") {
        wrapUp();
    } else if (type == "error") {
        stumble(errorIn(0, message));
    }
}

void AnthropicEngine::addTo(QJsonObject *block, const QJsonObject &delta) {
    const QString kind = delta["type"].toString();
    for (const char *field : {"text", "thinking", "signature"})
        if (kind == QString(field) + "_delta")
            (*block)[QLatin1String(field)] = (*block)[QLatin1String(field)].toString() + delta[QLatin1String(field)].toString();
}

void AnthropicEngine::wrapUp() {
    if (m_stopReason == "refusal")
        return refuse(m_explanation);
    if (m_stopReason == "model_context_window_exceeded")
        return stumble({413, {}, {}, {}});
    if (m_stopReason == "max_tokens")
        cutShort();
    for (auto block = m_blocks.begin(); block != m_blocks.end(); ++block) {
        const QString kind = (*block)["type"].toString();
        // An empty text is what Claude sends and doesn't take back.
        if (kind == "text" && (*block)["text"].toString().trimmed().isEmpty())
            continue;
        if (kind == "tool_use") {
            Call call;
            call.id = (*block)["id"].toString();
            call.name = (*block)["name"].toString();
            call.arguments = (*block)["input"].toObject();
            // Cut off by another reason to stop, the last call may be half of one.
            call.broken = !parseArguments(m_inputs.value(block.key()), &call.arguments) || m_stopReason != "tool_use";
            (*block)["input"] = call.arguments;
            answer().calls.append(call);
        }
        answer().raw.append(*block);
    }
    // Only a thought is no message.
    if (answer().calls.isEmpty() && answer().message.text.trimmed().isEmpty())
        answer().raw.append(textBlock("(No answer.)"));
    complete();
}
