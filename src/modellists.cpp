#include "modellists.h"

#include <QJsonArray>
#include <QLocale>
#include <QRegularExpression>
#include <QVersionNumber>

#include <algorithm>

namespace {

bool has(const QJsonValue &list, const QString &word) { return list.toArray().contains(word); }

QString nameOr(const QJsonObject &model, const char *key, const QString &fallback) {
    const QString name = model.value(QLatin1String(key)).toString();
    return name.isEmpty() ? fallback : name;
}

// The first number in a name: 5.6 in "claude-sonnet-5-6" and "gpt-5.6-terra".
QVersionNumber version(const QString &id) {
    static const QRegularExpression number("(\\d+(?:[.-]\\d+)*)");
    return QVersionNumber::fromString(number.match(id).captured(1).replace('-', '.'));
}

QString missing(bool seesPictures, bool usesTools) { return seesPictures ? usesTools ? "" : "tools" : usesTools ? "pictures" : "both"; }

} // namespace

QList<AiModel> ModelLists::ollama(const QJsonObject &tags) {
    QList<AiModel> models;
    for (const QJsonValue &value : tags.value("models").toArray()) {
        const QJsonObject model = value.toObject();
        const QString id = nameOr(model, "model", model.value("name").toString());
        // Ollama lists models in its cloud among the ones on this PC. Those
        // would send the screen away, which "local" promises not to do.
        const QString tag = id.section(':', 1);
        if (id.isEmpty())
            continue;
        AiModel found{id, id, {}, qint64(model.value("size").toDouble()), false, model.value("digest").toString(), {}};
        if (!model.value("remote_host").toString().isEmpty() || !model.value("remote_model").toString().isEmpty() || tag == "cloud" || tag.endsWith("-cloud"))
            found.lacks = "cloud";
        models << found;
    }
    return models;
}

QString ModelLists::lacks(const QJsonObject &ollamaShow) {
    const QJsonValue abilities = ollamaShow.value("capabilities");
    return abilities.isArray() ? missing(has(abilities, "vision"), has(abilities, "tools")) : "unsaid";
}

bool ModelLists::isForSearch(const QJsonObject &ollamaShow) {
    const QJsonValue abilities = ollamaShow.value("capabilities");
    return abilities.isArray() && !has(abilities, "completion") && !lacks(ollamaShow).isEmpty();
}

int ModelLists::mostContext(const QJsonObject &ollamaShow) {
    const QJsonObject about = ollamaShow.value("model_info").toObject();
    return qMax(0, about.value(about.value("general.architecture").toString() + ".context_length").toInt());
}

bool ModelLists::canAnswerDirectly(const QJsonObject &ollamaShow) {
    if (!has(ollamaShow.value("capabilities"), "thinking"))
        return false;
    // Some have only degrees of it. An older Ollama doesn't say.
    const QJsonValue values = ollamaShow.value("thinking").toObject().value("values");
    return !values.isArray() || values.toArray().contains(QJsonValue(false));
}

QList<AiModel> ModelLists::lmStudio(const QJsonObject &answer) {
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("models").toArray()) {
        const QJsonObject model = value.toObject(), abilities = model.value("capabilities").toObject();
        const QString id = model.value("key").toString();
        if (id.isEmpty() || model.value("type").toString().startsWith("embedding"))
            continue;
        AiModel found{id, nameOr(model, "display_name", id), {}, qint64(model.value("size_bytes").toDouble()),
                      !model.value("loaded_instances").toArray().isEmpty(), {}, {}};
        found.lacks = model.value("capabilities").isObject() ? missing(abilities.value("vision").toBool(), abilities.value("trained_for_tool_use").toBool()) : "unsaid";
        models << found;
    }
    return models;
}

// LM Studio before 0.4, which Omarchy still packages.
QList<AiModel> ModelLists::lmStudioOlder(const QJsonObject &answer) {
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("data").toArray()) {
        const QJsonObject model = value.toObject();
        const QString id = model.value("id").toString(), type = model.value("type").toString();
        if (id.isEmpty() || type.startsWith("embedding"))
            continue;
        AiModel found{id, id, {}, 0, model.value("state").toString() == "loaded", {}, {}};
        found.lacks = missing(type == "vlm", !model.contains("capabilities") || has(model.value("capabilities"), "tool_use"));
        models << found;
    }
    return models;
}

QList<AiModel> ModelLists::llamaCpp(const QJsonObject &answer, const QJsonObject &props) {
    QList<AiModel> models;
    const QJsonArray list = answer.value("data").toArray();
    for (const QJsonValue &value : list) {
        const QJsonObject model = value.toObject(), status = model.value("status").toObject();
        const QString id = model.value("id").toString();
        // One that hands out several models says per model what it takes, and
        // can't say whether it calls tools without loading it first.
        const bool able = status.isEmpty()
            ? props.value("modalities").toObject().value("vision").toBool()
                && props.value("chat_template_caps").toObject().value("supports_tools").toBool(true)
            : has(model.value("architecture").toObject().value("input_modalities"), "image");
        if (id.isEmpty() || !able)
            continue;
        QString name = id.section('/', -1);
        if (name.endsWith(".gguf"))
            name.chop(5);
        models << AiModel{id, name, {}, qint64(model.value("meta").toObject().value("size").toDouble()), status.isEmpty() || status.value("value").toString() == "loaded", {}, {}};
    }
    return models;
}

QList<AiModel> ModelLists::openAiCompatible(const QJsonObject &answer) {
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("data").toArray()) {
        const QJsonObject model = value.toObject(), architecture = model.value("architecture").toObject();
        const QJsonObject abilities = model.value("capabilities").toObject();
        const QString id = model.value("id").toString();
        if (id.isEmpty() || id.contains("embed", Qt::CaseInsensitive)
            || (architecture.contains("input_modalities") && !has(architecture.value("input_modalities"), "image"))
            || (abilities.contains("vision") && !abilities.value("vision").toBool())
            || (abilities.contains("function_calling") && !abilities.value("function_calling").toBool())
            || (model.contains("supported_parameters") && !has(model.value("supported_parameters"), "tools")))
            continue;
        const bool said = architecture.contains("input_modalities") || abilities.contains("vision");
        models << AiModel{id, nameOr(model, "name", id),
                          said ? QString() : tr("Test it to find out whether it can see pictures"), 0, false, {}, {}};
        models.last().thinks = has(model.value("supported_parameters"), "reasoning");
    }
    return models;
}

// OpenAI asks to show these as they come, in its order.
QList<AiModel> ModelLists::chatGpt(const QJsonObject &answer) {
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("models").toArray()) {
        const QJsonObject model = value.toObject();
        const QString id = model.value("slug").toString();
        if (id.isEmpty() || model.value("visibility").toString() != "list"
            || (model.contains("input_modalities") && !has(model.value("input_modalities"), "image")))
            continue;
        // Where the list doesn't say, it can be tried: without it, the answer
        // just comes at the usual speed.
        const QJsonArray tiers = model.value("service_tiers").toArray();
        const bool fast = !model.contains("service_tiers")
            || std::any_of(tiers.cbegin(), tiers.cend(), [](const QJsonValue &tier) { return tier["id"].toString() == "priority"; });
        models << AiModel{id, nameOr(model, "display_name", id), {}, 0, false, {}, {}, fast};
    }
    return models;
}

// OpenAI's own list has names and nothing else, so the name has to do: GPT-5
// and later, without the ones for sound, pictures, search or special trades,
// and without the dated copies of each.
QList<AiModel> ModelLists::openAi(const QJsonObject &answer) {
    static const QRegularExpression general("^gpt-([5-9]|\\d\\d)(\\.\\d+)?(-[a-z]+)*$");
    static const QRegularExpression special(
        "-(audio|chat|codex|cyber|image|instruct|live|realtime|research|search|transcribe|translate|tts|whisper)\\b");
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("data").toArray()) {
        const QString id = value.toObject().value("id").toString();
        if (general.match(id).hasMatch() && !special.match(id).hasMatch())
            models << AiModel{id, id, {}, 0, false, {}, {}};
    }
    return models;
}

QList<AiModel> ModelLists::anthropic(const QJsonObject &answer) {
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("data").toArray()) {
        const QJsonObject model = value.toObject(), abilities = model.value("capabilities").toObject();
        const QString id = model.value("id").toString();
        if (id.isEmpty() || (model.contains("lifecycle") && model.value("lifecycle").toString() != "active")
            || (abilities.contains("image_input")
                && !abilities.value("image_input").toObject().value("supported").toBool()))
            continue;
        models << AiModel{id, nameOr(model, "display_name", id), {}, 0, false, {}, {}};
    }
    return models;
}

// Google's list says nothing about what each can do either.
QList<AiModel> ModelLists::gemini(const QJsonObject &answer) {
    static const QRegularExpression special(
        "-(audio|banana|computer|embedding|image|live|omni|robotics|transcribe|translate|tts)\\b");
    QList<AiModel> models;
    for (const QJsonValue &value : answer.value("data").toArray()) {
        const QJsonObject model = value.toObject();
        QString id = model.value("id").toString();
        if (id.startsWith("models/"))
            id.remove(0, 7);
        if (id.startsWith("gemini-") && !special.match(id).hasMatch())
            models << AiModel{id, nameOr(model, "display_name", id), {}, 0, false, {}, {}};
    }
    return models;
}

QList<AiModel> ModelLists::mistral(const QJsonObject &answer) {
    QList<AiModel> models;
    QStringList seen;
    for (const QJsonValue &value : answer.value("data").toArray()) {
        const QJsonObject model = value.toObject(), abilities = model.value("capabilities").toObject();
        const QString id = model.value("id").toString();
        // Every other name for a model is in the list as well.
        const QString name = nameOr(model, "name", id);
        if (id.isEmpty() || !abilities.value("vision").toBool() || !abilities.value("function_calling").toBool()
            || !model.value("deprecation").toString().isEmpty() || seen.contains(name))
            continue;
        seen << name;
        models << AiModel{id, name, {}, 0, false, {}, {}};
    }
    return models;
}

QList<AiModel> ModelLists::openRouter(const QJsonObject &answer) {
    QList<AiModel> models;
    for (const AiModel &model : openAiCompatible(answer))
        // These answer some time today, for less money.
        if (!model.id.endsWith(":batch"))
            models << model;
    return models;
}

void ModelLists::sortLocal(QList<AiModel> &models, qint64 videoMemory) {
    for (AiModel &model : models) {
        if (model.size <= 0)
            continue;
        const QString size = QLocale().toString(model.size / 1e9, 'f', 1);
        model.note = videoMemory > 0 && model.size > videoMemory
            ? tr("%1 GB, more than your video memory, so it may be slow").arg(size)
            : tr("%1 GB").arg(size);
    }
    std::stable_sort(models.begin(), models.end(), [videoMemory](const AiModel &a, const AiModel &b) {
        if (a.loaded != b.loaded)
            return a.loaded;
        const bool aFits = a.size <= videoMemory, bFits = b.size <= videoMemory;
        if (aFits != bFits)
            return aFits;
        return aFits ? a.size > b.size : a.size < b.size;
    });
}

void ModelLists::sortByTaste(QList<AiModel> &models, const QStringList &taste) {
    QList<QRegularExpression> patterns;
    for (const QString &pattern : taste)
        patterns << QRegularExpression(pattern);
    auto rank = [&patterns](const AiModel &model) {
        int i = 0;
        while (i < patterns.size() && !patterns[i].match(model.id).hasMatch())
            ++i;
        return i;
    };
    std::stable_sort(models.begin(), models.end(), [&](const AiModel &a, const AiModel &b) {
        const int first = rank(a), second = rank(b);
        if (first != second)
            return first < second;
        return first < patterns.size() && version(a.id) > version(b.id);
    });
}
