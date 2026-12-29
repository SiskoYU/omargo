#include "takeover.h"

#include "hyprland.h"

namespace {

// Everything the compositor keeps for it is in one table, so that it can be
// taken away again, also when an earlier Omargo crashed and left it.
const char removeAll[] =
    "if omargo_watch then for _, bind in ipairs(omargo_watch) do bind:remove() end omargo_watch = nil end ";

} // namespace

Takeover::Takeover(Hyprland *hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland) {
    m_again.setSingleShot(true);
    m_again.setInterval(1000);
    connect(&m_again, &QTimer::timeout, this, [this] {
        if (m_watching)
            apply();
    });
    connect(hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
        // A reload clears what was registered at run time.
        if (name == "configreloaded" && m_watching)
            renew();
        if (name != "custom" || !m_watching)
            return;
        // One that was on its way while that changed was for what is over by now.
        if (data == "omargo:escape") {
            if (m_watching == ClicksAndEscape || m_watching == Everything)
                emit escape();
        }
        else if (data == "omargo:mouse")
            emit mouse();
        else if (data == "omargo:key")
            emit key();
        else if (data == "omargo:modifier")
            emit modifier();
    });
    connect(hyprland, &Hyprland::connected, this, [this] {
        if (m_watching)
            renew();
        else
            m_hyprland->evaluate(removeAll);
    });
}

Takeover::~Takeover() { watch(Nothing); }

void Takeover::setOwn(const QStringList &keyboards, const QStringList &pointers) {
    m_keyboards = keyboards;
    m_pointers = pointers;
    if (m_watching)
        renew();
}

bool Takeover::works() {
    if (m_watching == Everything && !m_agreed)
        apply();
    return m_watching == Everything && m_agreed && m_hyprland->isFollowing();
}

void Takeover::renew() {
    apply();
    if (m_watching == Everything && !m_agreed)
        emit failed();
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

void Takeover::apply() {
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
           "if bind then omargo_watch[#omargo_watch + 1] = bind elseif what == \"mouse\" or what == \"escape\" then error(\"no \" .. key) end end "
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
    m_agreed = m_hyprland->evaluate(lua) || m_hyprland->evaluate(lua);
    if (m_agreed)
        m_again.stop();
    else
        m_again.start();
}
