#include "takeover.h"

#include <QTimer>

#include "hyprland.h"

namespace {

// Everything the compositor keeps for it is in one table, so that it can be
// taken away again, also when an earlier Omargo crashed and left it.
const char removeAll[] =
    "if omargo_watch then for _, bind in ipairs(omargo_watch) do bind:remove() end omargo_watch = nil end ";

} // namespace

Takeover::Takeover(Hyprland *hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland) {
    connect(hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
        // A reload clears what was registered at run time.
        if (name == "configreloaded" && m_watching)
            apply();
        if (name != "custom" || !m_watching)
            return;
        if (data == "omargo:escape")
            emit escape();
        else if (data == "omargo:mouse")
            emit mouse();
        else if (data == "omargo:key")
            emit key();
        else if (data == "omargo:modifier")
            emit modifier();
    });
    connect(hyprland, &Hyprland::connected, this, [this] {
        if (m_watching)
            apply();
        else
            m_hyprland->evaluate(removeAll);
    });
}

Takeover::~Takeover() { watch(Nothing); }

void Takeover::setOwn(const QStringList &keyboards, const QStringList &pointers) {
    m_keyboards = keyboards;
    m_pointers = pointers;
    if (m_watching)
        apply();
}

void Takeover::watch(Watch what) {
    if (what == m_watching)
        return;
    m_watching = what;
    if (what)
        apply();
    else
        m_hyprland->evaluate(removeAll);
}

void Takeover::apply(bool again) {
    QStringList own;
    for (const QString &name : m_keyboards + m_pointers)
        own << Hyprland::quoted(name);
    QString lua = removeAll;
    if (m_watching == Everything)
        lua += Hyprland::ownShortcuts(false, m_keyboards);
    lua += "omargo_watch = {} "
           "local others = { inclusive = false, list = { " + own.join(", ") + " } } "
           "local function tell(what) return function() hl.dispatch(hl.dsp.event(\"omargo:\" .. what)) end end "
           "local function watch(key, what) "
           "local bind = hl.bind(key, tell(what), { non_consuming = true, ignore_mods = true, device = others, description = \"Omargo\" }) "
           "if bind then omargo_watch[#omargo_watch + 1] = bind end end "
           "for _, key in ipairs({ \"mouse:272\", \"mouse:273\", \"mouse:274\" }) do watch(key, \"mouse\") end ";
    // The Super key, which the desktop's own shortcuts begin with.
    if (m_watching != Everything)
        lua += "for _, code in ipairs({ 133, 134 }) do watch(\"code:\" .. code, \"modifier\") end ";
    if (m_watching != Clicks)
        lua += "watch(\"ESCAPE\", \"escape\") ";
    if (m_watching == Everything)
        lua += "for _, key in ipairs({ \"mouse_up\", \"mouse_down\" }) do watch(key, \"mouse\") end "
               // Says that a key went down, not which: that stays in the compositor.
               // Escape is above, and the volume (121 to 123) isn't about the task.
               "local modifiers = { [37] = true, [50] = true, [62] = true, [64] = true, [66] = true, [105] = true, [108] = true, [133] = true, [134] = true } "
               "for code = 10, 135 do if code < 121 or code > 123 then watch(\"code:\" .. code, modifiers[code] and \"modifier\" or \"key\") end end ";
    // Too busy for a moment, maybe. Without it Escape stops nothing.
    if (!m_hyprland->evaluate(lua) && !again)
        QTimer::singleShot(1000, this, [this] {
            if (m_watching)
                apply(true);
        });
}
