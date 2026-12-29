pragma Singleton
import QtQuick

// How much room the window of Settings has, and what follows from it: where
// things are and how big its text is. The window says how big it is, and
// everything in it looks here. The sizes of the panel are in Look and stay
// what they are. All of it is logical pixels, so scaling is done already.
QtObject {
    property real width: 1024
    property real height: 720

    // Four layouts: a group in the middle with two columns (wide), a list with
    // names beside one column (named, which wide is as well), a list of icons
    // beside it (neither), and tabs on top (narrow).
    readonly property bool wide: width >= 1500
    readonly property bool named: width >= 960
    readonly property bool narrow: width < 640
    // Too low for what is only nice to have.
    readonly property bool low: height < 600
    readonly property int columns: wide ? 2 : 1

    readonly property int titleSize: pick(32, 28, 24, 22)
    readonly property int labelSize: pick(18, 16, 15, 14)
    readonly property int helpSize: pick(15, 14, 13, 13)
    readonly property int controlSize: pick(15, 14, 14, 13)
    readonly property int controlHeight: pick(40, 38, 36, 36)
    readonly property int signSize: pick(20, 20, 18, 18)

    // Around things. In a low window this goes first.
    readonly property int gap: pick(space(14, 28), space(12, 22), space(12, 18), space(10, 16))
    readonly property int margin: pick(space(36, 52), space(24, 34), space(16, 22), space(12, 16))
    readonly property int top: pick(space(20, 72), space(16, 34), space(14, 26), space(10, 18))
    readonly property int columnGap: 48

    // Where the list of pages and the page itself are.
    readonly property int group: wide ? Math.min(1650, width - 96) : width
    readonly property int start: Math.round((width - group) / 2)
    readonly property int rail: pick(250, Math.round(Math.max(190, Math.min(240, width * 0.1875))), 60, 0)
    readonly property int tabs: narrow ? space(46, 62) : 0
    readonly property int across: wide ? group - rail - margin : width - rail - 2 * margin
    // The longest line that is still pleasant to read.
    readonly property int line: helpSize * 46

    function pick(wideOne: int, namedOne: int, iconsOne: int, narrowOne: int): int {
        return wide ? wideOne : named ? namedOne : narrow ? narrowOne : iconsOne;
    }

    function space(least: int, most: int): int {
        return Math.round(least + (most - least) * Math.max(0, Math.min(1, (height - 360) / 640)));
    }
}
