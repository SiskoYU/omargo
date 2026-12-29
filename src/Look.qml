pragma Singleton
import QtQuick

// The few colours and sizes everything on screen shares. Every colour is one
// of the theme's, or a mix of them, and what is read is made to read: a theme's
// own accent or grey is often too faint for text.
QtObject {
    readonly property color surface: theme.background
    readonly property color raised: mix(theme.background, theme.foreground, 0.06)
    readonly property color hovered: mix(theme.background, theme.foreground, 0.12)
    readonly property color pressed: mix(theme.background, theme.foreground, 0.2)
    readonly property color line: mix(theme.background, theme.foreground, 0.16)
    readonly property color edge: mix(theme.background, theme.foreground, 0.38)
    readonly property color selected: mix(theme.background, theme.accent, 0.35)

    readonly property color text: readable(theme.foreground, hovered)
    readonly property color quiet: readable(mix(theme.background, theme.foreground, 0.62), hovered)
    readonly property color accentText: readable(theme.accent, raised)
    // That something is connected or went well, the theme's own green. Next to a
    // word or a sign that says so, never alone.
    readonly property color good: readable(theme.colors.green || inks.green, hovered)
    // The button that ends a task, wherever it is.
    readonly property color stop: readable(theme.colors.red || inks.red, hovered)

    // The accent under words, pointed at and pressed: a step towards those
    // words, or away from them where they would get hard to read.
    readonly property color accentHovered: mix(theme.accent, accentGoal, 0.1)
    readonly property color accentPressed: mix(theme.accent, accentGoal, 0.2)
    readonly property color accentGoal: {
        const words = theme.accentForeground;
        return contrast(mix(theme.accent, words, 0.2), words) >= 4.5 ? words : Qt.rgba(1 - words.r, 1 - words.g, 1 - words.b, 1);
    }

    // What somebody means by "red" is red in every theme, so these don't follow
    // it. The names are those in Tools.
    readonly property var inks: ({ red: "#ef3b4a", orange: "#ff8a1f", yellow: "#ffd60a", green: "#22b455", blue: "#2f7df6",
                                   purple: "#9b5cf6", pink: "#f261b0", white: "#ffffff", black: "#16161a" })

    readonly property int radius: theme.radius
    readonly property int smallRadius: Math.min(6, theme.radius)

    readonly property int small: 12
    readonly property int body: 14
    readonly property int entry: 16
    readonly property int title: 20

    // How high the strip under the bar is: its place, that is.
    readonly property int strip: 56

    readonly property int quick: 140

    function mix(from: color, to: color, share: real): color {
        return Qt.rgba(from.r + (to.r - from.r) * share, from.g + (to.g - from.g) * share,
                       from.b + (to.b - from.b) * share, 1);
    }

    function luminance(of: color): real {
        const linear = v => v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
        return 0.2126 * linear(of.r) + 0.7152 * linear(of.g) + 0.0722 * linear(of.b);
    }

    function contrast(one: color, other: color): real {
        const a = luminance(one), b = luminance(other);
        return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
    }

    // Black or white, whichever is read best on it.
    function over(under: color): color {
        return luminance(under) > 0.3 ? Qt.rgba(0, 0, 0, 1) : Qt.rgba(1, 1, 1, 1);
    }

    // The colour itself when it can be read there; otherwise the nearest one
    // on the way to the foreground, and past it to black or white, that can.
    function readable(wanted: color, on: color): color {
        const extreme = luminance(on) > 0.179 ? Qt.rgba(0, 0, 0, 1) : Qt.rgba(1, 1, 1, 1);
        for (const goal of [theme.foreground, extreme])
            for (let share = 0; share <= 1; share += 0.1) {
                const tried = mix(wanted, goal, share);
                if (contrast(tried, on) >= 4.5)
                    return tried;
            }
        return extreme;
    }
}
