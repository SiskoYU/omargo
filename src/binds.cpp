#include "binds.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

#include "hyprland.h"

namespace {

QString keysIn(const QJsonObject &bind) {
    const int code = bind.value("keycode").toInt();
    const QString key = code > 0 ? "code:" + QString::number(code) : bind.value("key").toString();
    return key.startsWith("mouse") || key.startsWith("switch:") ? QString() : key;
}

QString pressed(const QJsonObject &bind) { return QString::number(bind.value("modmask").toInt()) + ' ' + keysIn(bind).toLower(); }

// The row of digits, which Omarchy binds by where they are.
QString placeOf(const QString &key) {
    static const QStringList row{"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "minus", "equal"};
    const qsizetype at = row.indexOf(key);
    return at < 0 ? key.toLower() : "code:" + QString::number(at + 10);
}

QSet<QString> together(const QStringList &keys) {
    QSet<QString> all;
    for (const QString &key : keys)
        all << placeOf(key);
    return all;
}

} // namespace

Binds::Binds(Hyprland *hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland) {
    const auto forget = [this] { m_known = false; };
    connect(hyprland, &Hyprland::connected, this, forget);
    connect(hyprland, &Hyprland::happened, this, [forget](const QString &name) {
        if (name == "configreloaded")
            forget();
    });
}

const QList<Binds::Bind> &Binds::all() const {
    if (m_known)
        return m_all;
    const QJsonArray binds = m_hyprland->read("j/binds").array();
    // No answer this time says nothing about the next.
    m_known = !binds.isEmpty();
    m_all.clear();
    // A key that also counts when it is let go is one to hold, for talking.
    QSet<QString> held;
    for (const QJsonValue &value : binds)
        if (const QJsonObject bind = value.toObject(); bind.value("release").toBool() || bind.value("longPress").toBool())
            held << pressed(bind);
    // Copying and typing Omargo does in the window itself, knowing which it is.
    static const QRegularExpression skipped("^(Omargo|Universal .*|Select all|Direct input .*)$");
    QSet<QString> there;
    for (const QJsonValue &value : binds) {
        const QJsonObject bind = value.toObject();
        const QString does = bind.value("description").toString().simplified().left(80), key = keysIn(bind);
        if (does.isEmpty() || key.isEmpty() || !bind.value("submap").toString().isEmpty() || held.contains(pressed(bind)) || skipped.match(does).hasMatch()
            || there.contains(does.toCaseFolded()))
            continue;
        there << does.toCaseFolded();
        QStringList keys;
        const int modifiers = bind.value("modmask").toInt();
        for (const auto &[mask, name] : {std::pair(64, "super"), std::pair(4, "ctrl"), std::pair(8, "alt"), std::pair(1, "shift")})
            if (modifiers & mask)
                keys << name;
        m_all.append({does, keys << key, bind.value("dispatcher").toString().contains("exec")});
    }
    return m_all;
}

const Binds::Bind *Binds::find(const QString &does) const {
    const QString wanted = does.simplified().toCaseFolded();
    const auto found = std::find_if(all().cbegin(), all().cend(), [&](const Bind &bind) { return bind.does.toCaseFolded() == wanted; });
    return wanted.isEmpty() || found == all().cend() ? nullptr : &*found;
}

const Binds::Bind *Binds::pressedBy(const QStringList &keys) const {
    const QSet<QString> wanted = together(keys);
    const auto found = std::find_if(all().cbegin(), all().cend(), [&](const Bind &bind) { return together(bind.keys) == wanted; });
    return keys.isEmpty() || found == all().cend() ? nullptr : &*found;
}

QString Binds::listed() const {
    // Those that differ only in the number at the end are one entry.
    static const QRegularExpression numbered("^(.* )(\\d+)$");
    QStringList names;
    QHash<QString, std::pair<int, int>> ranges;
    for (const Bind &bind : all()) {
        const auto match = numbered.match(bind.does);
        const QString name = match.hasMatch() ? match.captured(1) : bind.does;
        const int number = match.captured(2).toInt();
        if (!match.hasMatch() || !ranges.contains(name))
            names << name;
        if (match.hasMatch()) {
            const auto there = ranges.value(name, {number, number});
            ranges.insert(name, {std::min(there.first, number), std::max(there.second, number)});
        }
    }
    for (QString &name : names)
        if (const auto range = ranges.constFind(name); range != ranges.constEnd())
            name += range->first == range->second ? QString::number(range->first) : QString("%1-%2").arg(range->first).arg(range->second);
    return names.join("; ");
}
