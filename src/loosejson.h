#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <optional>

// What a small model writes where JSON is asked for: nearly right. It hands over a
// list as text, or closes a brace with a bracket. For {"do": "open", "text": "Firefox"}
// it writes ["open", "text": "Firefox"], ["open", "text", "Firefox"] or
// "open", {"text": "Firefox"}.
namespace LooseJson {

// The objects in a text that should have been a list of them, by the schema of one:
// a word that stands alone is the value of the field that takes it. Nothing at all
// when any of it is in doubt, or when it ends halfway: half a text isn't what was meant.
std::optional<QJsonArray> objects(const QString &text, const QJsonObject &schema);

// The arguments of a call, with every list of objects in the schema of its
// parameters made into one. What can't be read stays as it was written.
QJsonObject asMeant(QJsonObject arguments, const QJsonObject &parameters);

} // namespace LooseJson
