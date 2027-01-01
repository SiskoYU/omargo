#include "binds.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <utility>

#include "hyprland.h"

namespace {

QString keysIn(const QJsonObject &bind) {
    const int code = bind.value("keycode").toInt();
    const QString key = code > 0 ? "code:" + QString::number(code) : bind.value("key").toString();
    return key.startsWith("mouse") || key.startsWith("switch:") ? QString() : key;
}

QString pressed(const QJsonObject &bind) { return QString::number(bind.value("modmask").toInt()) + ' ' + keysIn(bind).toLower(); }

// A key to type or move around with, all by itself, is for one device only, such as a button
// on the side of a mouse that sends it. Otherwise nobody could type any more. Omargo isn't
// that device, so for Omargo it does nothing.
bool isOfOneDevice(const QJsonObject &bind) {
    static const QRegularExpression typed("^(.|space|return|enter|tab|backspace|delete|escape|left|right|up|down|home|end|prior|next|page_?up|page_?down|comma|period|minus|equal|slash|"
                                          "backslash|semicolon|apostrophe|grave|bracketleft|bracketright|kp_\\w+|mouse\\w*(:\\d+)?)$", QRegularExpression::CaseInsensitiveOption);
    if (bind.value("modmask").toInt() != 0)
        return false;
    const int code = bind.value("keycode").toInt();
    return code > 0 ? (code <= 66 || (code >= 79 && code <= 94) || code == 104 || (code >= 110 && code <= 119 && code != 118)) : typed.match(bind.value("key").toString()).hasMatch();
}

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

void Binds::add(const QList<Bind> &own) {
    m_own += own;
    m_known = false;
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
        if (does.isEmpty() || key.isEmpty() || !bind.value("submap").toString().isEmpty() || held.contains(pressed(bind)) || isOfOneDevice(bind) || skipped.match(does).hasMatch()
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
    for (const Bind &own : m_own)
        if (!there.contains(own.does.toCaseFolded()))
            m_all.append(own);
    return m_all;
}

const Binds::Bind *Binds::find(const QString &does) const {
    const QString wanted = does.simplified().toCaseFolded();
    const auto found = std::find_if(all().cbegin(), all().cend(), [&](const Bind &bind) { return bind.does.toCaseFolded() == wanted; });
    return wanted.isEmpty() || found == all().cend() ? nullptr : &*found;
}

Binds::Place Binds::place(const QString &called) const {
    static const QRegularExpression::PatternOption loose = QRegularExpression::CaseInsensitiveOption;
    static const QRegularExpression pad("^(.*?) ?\\bscratch[ -]?pad$", loose), console("^(.*?) ?\\bquake[ -]?(?:console|terminal)$", loose), toggles("^toggle (?:the )?(.+)$", loose);
    const bool isPad = pad.match(called.simplified()).hasMatch();
    const QRegularExpression &kind = isPad ? pad : console;
    const auto match = kind.match(called.simplified());
    if (!match.hasMatch())
        return {};
    const QStringList wanted = match.captured(1).toCaseFolded().split(' ', Qt::SkipEmptyParts);
    Place place;
    int found = 0;
    for (const Bind &bind : all()) {
        const auto its = kind.match(toggles.match(bind.does).captured(1));
        if (!its.hasMatch() || !bind.own.isEmpty())
            continue;
        const QStringList words = its.captured(1).toCaseFolded().split(' ', Qt::SkipEmptyParts);
        if (words == wanted) {
            place.key = &bind;
            found = 1;
            break;
        }
        if (std::all_of(wanted.begin(), wanted.end(), [&words](const QString &word) { return words.contains(word); })) {
            place.key = &bind;
            ++found;
        }
    }
    if (found != 1)
        return {};
    for (const Monitor &monitor : m_hyprland->monitors()) {
        if (monitor.specialWorkspace.isEmpty())
            continue;
        const QString name = monitor.specialWorkspace.section(':', 1).toLower();
        const bool isConsole = name.contains("quake") || name.contains("console");
        const bool isPadToo = name.contains("scratch") || name == "magic" || name == "special" || name.isEmpty();
        // By another name nobody knows what it is, and then the key may do the opposite.
        if (!isConsole && !isPadToo)
            return {};
        if (isConsole == isPad)
            continue;
        place.isOpen = true;
        place.isHere = monitor.focused;
        place.workspace = monitor.specialWorkspace;
    }
    return place;
}

const Binds::Bind *Binds::pressedBy(const QStringList &keys) const {
    const QSet<QString> wanted = together(keys);
    const auto found = std::find_if(all().cbegin(), all().cend(), [&](const Bind &bind) { return together(bind.keys) == wanted; });
    return keys.isEmpty() || found == all().cend() ? nullptr : &*found;
}

QVariantMap Binds::introduction() const {
    // Easy to say, easy to picture, and nothing is lost when somebody tries one.
    // A single word may as well be part of a conversation, so that isn't taken for one.
    static const QStringList known{"Full screen", "Next workspace", "Clipboard manager", "Color picker", "File manager"};
    static const QRegularExpression sayable("^(?=.* )[\\p{L} ]{3,24}$"), leaves("\\b(close|exit|quit|kill|lock|power|shut|restart|reboot|suspend|log ?out|delete|clear)", QRegularExpression::CaseInsensitiveOption);
    QStringList wanted = known;
    for (const Bind &bind : all())
        if (sayable.match(bind.does).hasMatch() && !leaves.match(bind.does).hasMatch())
            wanted << bind.does;
    QVariantList examples;
    QStringList taken;
    for (const QString &does : std::as_const(wanted)) {
        const Bind *bind = find(does);
        // A key by its number, or one that only some keyboards have, tells nobody anything.
        if (!bind || bind->keys.isEmpty() || taken.contains(bind->does) || bind->keys.constLast().startsWith("code:") || bind->keys.constLast().startsWith("XF86"))
            continue;
        taken << bind->does;
        examples << QVariantMap{{"does", bind->does}, {"keys", bind->keys.join(" + ")}};
        if (examples.size() == 3)
            break;
    }
    return {{"count", int(std::count_if(all().cbegin(), all().cend(), [](const Bind &bind) { return bind.own.isEmpty(); }))}, {"examples", examples}};
}

QString Binds::listed() const {
    // Those that differ only in the number at the end are one entry.
    static const QRegularExpression numbered("^(.* )(\\d+)$"), records("^screen ?record", QRegularExpression::CaseInsensitiveOption);
    const bool ownRecording = std::any_of(m_own.cbegin(), m_own.cend(), [](const Bind &bind) { return bind.own.startsWith("record"); });
    QStringList names;
    QHash<QString, std::pair<int, int>> ranges;
    for (const Bind &bind : all()) {
        // Omarchy's own key for it begins a recording, ends one, or opens a menu, and
        // which of the three doesn't show in its name.
        if (ownRecording && records.match(bind.does).hasMatch())
            continue;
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
