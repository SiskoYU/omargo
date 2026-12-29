#include "loosejson.h"

#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace {

// The field that says which kind of object it is: required, and one of a few words.
QString kindOf(const QJsonObject &schema) {
    for (const QJsonValue &name : schema["required"].toArray())
        if (!schema["properties"][name.toString()]["enum"].toArray().isEmpty())
            return name.toString();
    return {};
}

} // namespace

std::optional<QJsonArray> LooseJson::objects(const QString &text, const QJsonObject &schema) {
    const QJsonDocument exact = QJsonDocument::fromJson(text.toUtf8());
    if (const QJsonArray list = exact.isObject() ? QJsonArray{exact.object()} : exact.array(); !list.isEmpty() && std::all_of(list.begin(), list.end(), [](const QJsonValue &one) { return one.isObject(); }))
        return list;

    static const QRegularExpression piece(R"re(\G\s*("(?:[^"\\]|\\.)*"|-?\d+(?:\.\d+)?|true|false|null|[\[\]{}:,]))re");
    const QString all = text.trimmed(), kind = kindOf(schema);
    const QJsonObject fields = schema["properties"].toObject();
    const QJsonArray kinds = fields[kind]["enum"].toArray();
    if (!all.startsWith('[') && !all.startsWith('{'))
        return {};
    QStringList pieces;
    qsizetype at = 0;
    for (auto match = piece.match(all, at); match.hasMatch(); match = piece.match(all, at)) {
        pieces << match.captured(1);
        at = match.capturedEnd();
    }
    if (at != all.size())
        return {};

    QJsonArray found;
    QJsonObject one;
    int depth = 0;
    const auto next = [&] {
        const QJsonObject done = std::exchange(one, {});
        if (done.isEmpty())
            return true;
        if (done.contains(kind)) {
            found.append(done);
            return true;
        }
        // The rest of one of which there is only the kind so far.
        QJsonObject last = found.isEmpty() ? QJsonObject() : found.last().toObject();
        if (last.size() != 1)
            return false;
        for (auto field = done.begin(); field != done.end(); ++field)
            last[field.key()] = field.value();
        found.replace(found.size() - 1, last);
        return true;
    };
    for (qsizetype i = 0; i < pieces.size(); ++i) {
        const QString &now = pieces.at(i), after = pieces.value(i + 1);
        if (now == ",")
            continue;
        if (now == "[" || now == "{" || now == "]" || now == "}") {
            depth += now == "[" || now == "{" ? 1 : -1;
            if (depth < 0 || !next())
                return {};
            continue;
        }
        const QJsonValue value = QJsonDocument::fromJson('[' + now.toUtf8() + ']').array().at(0);
        const QString name = value.toString(), its = pieces.value(i + 2);
        if (after != ":" && !(after == "," && fields.contains(name))) {
            if (!value.isString() || !kinds.contains(value) || !next())
                return {};
            one[kind] = value;
            continue;
        }
        if (!fields.contains(name) || its.isEmpty() || QString("[]{}:,").contains(its))
            return {};
        if (one.contains(name) && (name != kind || !next()))
            return {};
        // A number such as 07 is none.
        const QJsonArray read = QJsonDocument::fromJson('[' + its.toUtf8() + ']').array();
        if (read.size() != 1)
            return {};
        one[name] = read.at(0);
        i += 2;
    }
    if (depth != 0 || !next() || found.isEmpty())
        return {};
    return found;
}

QJsonObject LooseJson::asMeant(QJsonObject arguments, const QJsonObject &parameters) {
    const QJsonObject fields = parameters["properties"].toObject();
    for (const QString &name : arguments.keys()) {
        const QJsonObject schema = fields[name].toObject(), item = schema["items"].toObject();
        if (schema["type"].toString() != "array" || item["type"].toString() != "object")
            continue;
        const QJsonValue written = arguments.value(name);
        const QString text = written.isArray() ? QJsonDocument(written.toArray()).toJson(QJsonDocument::Compact)
            : written.isObject()               ? QJsonDocument(written.toObject()).toJson(QJsonDocument::Compact)
                                               : written.toString();
        if (const auto list = objects(text, item))
            arguments[name] = *list;
    }
    return arguments;
}
