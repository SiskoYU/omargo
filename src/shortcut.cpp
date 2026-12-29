#include "shortcut.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <memory>

#include "hyprland.h"
#include "input.h"
#include "settings.h"

#include <xkbcommon/xkbcommon.h>

namespace {

const char removeAll[] = "if omargo_shortcut then for _, bind in ipairs(omargo_shortcut) do bind:remove() end omargo_shortcut = nil end ";

const QHash<QString, int> &masks() {
    static const QHash<QString, int> known{{"SHIFT", 1}, {"CTRL", 4}, {"ALT", 8}, {"SUPER", 64}};
    return known;
}

// What the keys say in the user's own layout, without modifiers. Omarchy binds
// the digits by where they are, so that they work on a French keyboard too.
class Layout {
public:
    explicit Layout(const QJsonObject &keyboard) : m_group(keyboard.value("active_layout_index").toInt()) {
        xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        const QByteArray rules = keyboard.value("rules").toString().toUtf8(), model = keyboard.value("model").toString().toUtf8(),
                         layout = keyboard.value("layout").toString().toUtf8(), variant = keyboard.value("variant").toString().toUtf8(),
                         options = keyboard.value("options").toString().toUtf8();
        const xkb_rule_names names{rules.constData(), model.constData(), layout.constData(), variant.constData(), options.constData()};
        m_keymap = context ? xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS) : nullptr;
        xkb_context_unref(context);
    }
    ~Layout() { xkb_keymap_unref(m_keymap); }
    Layout(const Layout &) = delete;
    Layout &operator=(const Layout &) = delete;

    QString keyAt(int code) const {
        const xkb_keysym_t *symbols = nullptr;
        char text[64];
        if (m_keymap && xkb_keymap_key_get_syms_by_level(m_keymap, xkb_keycode_t(code), xkb_layout_index_t(m_group), 0, &symbols) == 1
            && xkb_keysym_get_name(symbols[0], text, sizeof text) > 0)
            return QString::fromLatin1(text);
        return {};
    }

private:
    int m_group;
    xkb_keymap *m_keymap = nullptr;
};

} // namespace

Shortcut::Shortcut(Hyprland *hyprland, Settings *settings, QObject *parent) : QObject(parent), m_hyprland(hyprland), m_settings(settings) {
    connect(hyprland, &Hyprland::connected, this, &Shortcut::apply);
    connect(hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
        // A reload clears what was registered at run time.
        if (name == "configreloaded")
            apply();
        else if (name == "custom" && data == "omargo:down")
            emit down();
        else if (name == "custom" && data == "omargo:up")
            emit up();
    });
    apply();
}

Shortcut::~Shortcut() { m_hyprland->evaluate(removeAll); }

QString Shortcut::normalized(const QString &keys) {
    const QStringList parts = Input::parseCombination(keys);
    if (parts.isEmpty() || Input::isModifier(parts.last()))
        return {};
    QStringList written;
    for (const QString modifier : {"super", "ctrl", "alt", "shift"})
        if (parts.contains(modifier))
            written << modifier.toUpper();
    // One key by itself would take it away from every app; function keys aside.
    const QString key = parts.last();
    const bool function = key.size() > 1 && key.startsWith('F') && key.mid(1).toInt() > 0;
    if ((written.isEmpty() || written == QStringList("SHIFT")) && !function)
        return {};
    return (written << (key.size() == 1 ? key.toUpper() : key)).join(" + ");
}

bool Shortcut::set(const QString &keys) {
    const QString wanted = normalized(keys);
    if (wanted.isEmpty()) {
        setProblem(tr("Use Super, Ctrl or Alt together with another key."));
        return false;
    }
    if (wanted == m_settings->shortcut() && m_problem.isEmpty())
        return true;
    if (const QString other = taken(wanted); !other.isEmpty()) {
        setProblem(tr("%1 is taken: %2").arg(wanted, other));
        return false;
    }
    // Without Hyprland there is nobody to refuse it. It is registered later.
    if (m_hyprland->available()) {
        if (const QString problem = bind(wanted); !problem.isEmpty()) {
            // The one that worked until now goes on doing so.
            bind(normalized(m_settings->shortcut()));
            setProblem(problem);
            return false;
        }
    }
    m_settings->setShortcut(wanted);
    setProblem({});
    return true;
}

QString Shortcut::taken(const QString &keys) const {
    const QStringList parts = keys.split(" + ");
    int mask = 0;
    for (const QString &part : parts)
        mask |= masks().value(part);
    // Working out a layout takes milliseconds, and there may be a bind for every digit.
    std::unique_ptr<Layout> layout;
    for (const QJsonValue &value : m_hyprland->read("j/binds").array()) {
        const QJsonObject bind = value.toObject();
        if (bind.value("modmask").toInt() != mask || !bind.value("submap").toString().isEmpty() || bind.value("description").toString() == "Omargo")
            continue;
        QString key = bind.value("key").toString();
        if (const int code = bind.value("keycode").toInt(); key.isEmpty() && code > 0) {
            if (!layout) {
                QJsonObject keyboard;
                for (const QJsonValue &device : m_hyprland->read("j/devices").object().value("keyboards").toArray())
                    if (keyboard.isEmpty() || device.toObject().value("main").toBool())
                        keyboard = device.toObject();
                layout = std::make_unique<Layout>(keyboard);
            }
            key = layout->keyAt(code);
        }
        if (key.compare(parts.last(), Qt::CaseInsensitive) == 0)
            return bind.value("description").toString().isEmpty() ? tr("something else") : bind.value("description").toString();
    }
    return {};
}

void Shortcut::apply() {
    const QString keys = normalized(m_settings->shortcut());
    if (!keys.isEmpty() && m_hyprland->available())
        setProblem(bind(keys));
}

QString Shortcut::bind(const QString &keys) {
    if (keys.isEmpty())
        return {};
    m_hyprland->evaluate(removeAll);
    if (const QString other = taken(keys); !other.isEmpty())
        return tr("%1 is taken: %2").arg(keys, other);
    QString error;
    // Transparent, or letting go of Super before the letter would lose the "up".
    const QString bind = "hl.bind(" + Hyprland::quoted(keys) + ", hl.dsp.event(\"omargo:%1\"), { description = \"Omargo\"%2 })";
    const bool done = m_hyprland->evaluate("omargo_shortcut = { " + bind.arg("down", "") + ", " + bind.arg("up", ", release = true, transparent = true") + " }", &error);
    return done ? QString() : tr("Hyprland doesn't accept %1: %2").arg(keys, error);
}

void Shortcut::setProblem(const QString &problem) {
    if (problem == m_problem)
        return;
    m_problem = problem;
    emit problemChanged();
}
