#include "aside.h"

#include "hyprland.h"

Aside::Aside(Hyprland *hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland) {}

void Aside::happened(const QString &event, const QString &about) {
    // Hyprland leaves out the 0x here, and nowhere else.
    const QString address = "0x" + about.section(',', 0, 0);
    if (event == "openwindow" && about.section(',', 2) == "omargo,Omargo task")
        m_sidebar = address;
    else if (event == "closewindow" && address == m_sidebar)
        m_sidebar.clear();
    if (!m_sidebar.isEmpty() && (event == "openwindow" || event == "closewindow" || event == "movewindowv2"))
        m_hyprland->evaluate(place(m_sidebar, address));
}

QString Aside::place(const QString &sidebar, const QString &came) {
    // A window that went may have left its room to this one: then it gets small again.
    // "level" is right beside it, from top to bottom. The master layout has one width for
    // a whole column of windows, so there it stays as it is.
    // Moving a window takes the pointer along, and Omargo would take that for the user's
    // hand and stop. So it stays where it is, also when something in here goes wrong.
    static const QString lua = QString(R"(local warps = hl.get_config("cursor.no_warps") hl.config({ cursor = { no_warps = true } })
    local ok, why = pcall(function()
        local came, side = CAME, hl.get_window("address:" .. SIDE)
        if not side or not side.workspace or side.floating or side.workspace.has_fullscreen then return end
        local self, layout, others, new = "address:" .. side.address, side.workspace.tiled_layout, {}, nil
        for _, one in ipairs(side.workspace:get_windows()) do
            if one.mapped and not one.floating and not one.hidden and one.address ~= side.address then
                others[#others + 1] = one
                if one.address == came then new = one end
            end
        end
        if #others == 0 or (layout ~= "dwindle" and layout ~= "scrolling") then return end
        local function right(one) return one.at.x >= side.at.x + side.size.x end
        local function left(one) return one.at.x + one.size.x <= side.at.x end
        local function level(one) return one.at.y == side.at.y and one.size.y == side.size.y and (left(one) or right(one)) end
        local function first(is) for _, one in ipairs(others) do if is(one) then return one end end end
        local function move(window, where) hl.dispatch(hl.dsp.window.move({ direction = where, window = window })) end
        if new and #others > 1 then
            if layout == "dwindle" and not left(new) and not right(new) and new.size.x == side.size.x then
                if first(left) then move("address:" .. came, "l") elseif first(right) then move("address:" .. came, "r") end
            end
            return
        end
        if came ~= side.address and not new then
            local beside = first(level)
            if layout == "scrolling" or beside and side.size.x < beside.size.x * 0.8 then return end
        end
        local wide, more = WIDTH, nil
        if layout == "dwindle" then
            for _ = 1, 4 do if #others > 1 and first(right) then move(self, "r") end end
            if not first(level) then hl.dispatch(hl.dsp.layout("togglesplit " .. self)) end
            if #others == 1 and right(others[1]) then hl.dispatch(hl.dsp.layout("swapsplit " .. self)) end
            local beside = nil
            for _, one in ipairs(others) do
                if level(one) and left(one) and (not beside or one.at.x > beside.at.x) then beside = one end
            end
            beside = beside or first(level)
            if not beside then return end
            wide = math.max(LEAST, math.min(wide, math.floor((side.size.x + beside.size.x) * 0.4)))
            more = wide - side.size.x
            if left(beside) then more = -more end
        else
            more = wide - side.size.x
        end
        hl.dispatch(hl.dsp.window.resize({ x = more, y = 0, relative = true, window = self }))
    end)
    hl.config({ cursor = { no_warps = warps } }) if not ok then error(why) end)").simplified().replace("WIDTH", QString::number(width)).replace("LEAST", QString::number(least));
    return QString(lua).replace("CAME", Hyprland::quoted(came)).replace("SIDE", Hyprland::quoted(sidebar));
}
