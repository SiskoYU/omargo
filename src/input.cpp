#include "input.h"

#include <QHash>

#include <xkbcommon/xkbcommon.h>

namespace {

// The names people and models use, and the X keysym each stands for.
const QHash<QString, QString> &aliases() {
    static const QHash<QString, QString> names{
        {"control", "ctrl"}, {"ctl", "ctrl"}, {"option", "alt"}, {"meta", "super"},
        {"cmd", "super"}, {"command", "super"}, {"win", "super"}, {"windows", "super"}, {"logo", "super"},
        {"enter", "Return"}, {"return", "Return"}, {"esc", "Escape"}, {"escape", "Escape"},
        {"tab", "Tab"}, {"space", "space"}, {"backspace", "BackSpace"},
        {"delete", "Delete"}, {"del", "Delete"}, {"insert", "Insert"}, {"ins", "Insert"},
        {"home", "Home"}, {"end", "End"}, {"pageup", "Prior"}, {"page_up", "Prior"}, {"pgup", "Prior"},
        {"pagedown", "Next"}, {"page_down", "Next"}, {"pgdn", "Next"},
        {"up", "Up"}, {"down", "Down"}, {"left", "Left"}, {"right", "Right"},
        {"arrowup", "Up"}, {"arrowdown", "Down"}, {"arrowleft", "Left"}, {"arrowright", "Right"},
        {"menu", "Menu"}, {"plus", "plus"}, {"minus", "minus"}, {"equal", "equal"}, {"comma", "comma"},
        {"period", "period"}, {"dot", "period"}, {"slash", "slash"}, {"backslash", "backslash"},
        {"semicolon", "semicolon"}, {"apostrophe", "apostrophe"}, {"grave", "grave"},
        {"bracketleft", "bracketleft"}, {"bracketright", "bracketright"},
    };
    return names;
}

} // namespace

bool Input::isModifier(const QString &key) {
    return key == "ctrl" || key == "shift" || key == "alt" || key == "super";
}

QStringList Input::parseCombination(const QString &text) {
    QString rest = text.trimmed();
    QStringList parts;
    // "Ctrl++" ends in the plus key itself.
    bool plus = false;
    if (rest.size() > 1 && rest.endsWith("++")) {
        plus = true;
        rest.chop(2);
    } else if (rest == "+") {
        return {"plus"};
    }
    for (const QString &part : rest.split('+')) {
        QString key = part.trimmed();
        if (key.isEmpty())
            return {};
        const QString lower = key.toLower();
        key = aliases().value(lower, isModifier(lower) ? lower : key);
        if (!isModifier(key)) {
            if (key.size() == 1) {
                // "Ctrl+T" means the T key, not Ctrl+Shift+T.
                key = key.toLower();
                const xkb_keysym_t symbol = xkb_utf32_to_keysym(key.at(0).unicode());
                char name[64];
                if (symbol == XKB_KEY_NoSymbol || xkb_keysym_get_name(symbol, name, sizeof name) < 1)
                    return {};
                key = QString::fromLatin1(name);
            } else {
                // "f8" and "xf86audioplay" as the keyboard itself writes them.
                const xkb_keysym_t symbol = xkb_keysym_from_name(key.toUtf8().constData(), XKB_KEYSYM_CASE_INSENSITIVE);
                char name[64];
                if (symbol == XKB_KEY_NoSymbol || xkb_keysym_get_name(symbol, name, sizeof name) < 1)
                    return {};
                key = QString::fromLatin1(name);
            }
        }
        parts << key;
    }
    if (plus)
        parts << "plus";
    // Modifiers first, exactly one key last.
    for (qsizetype i = 0; i < parts.size() - 1; ++i)
        if (!isModifier(parts[i]))
            return {};
    return parts;
}
