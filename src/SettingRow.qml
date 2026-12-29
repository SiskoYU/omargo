import QtQuick
import QtQuick.Layouts

// One setting: its name, what it means, and its control.
//
//   sign     an icon before the name, or none
//   end      what goes at the end of the line: a switch, a picker, a joined
//            Choice, a button, or a few of those. As soon as the words and it
//            would get in each other's way it goes below them. There it gets the
//            whole width if it says `Layout.fillWidth: true`.
//   (inside) what always goes below: a field, a list, large cards
//   whole    takes the full width: all columns, and what is below isn't kept
//            to the width of a line of text
//   line     a thin line above it; by itself, unless it is the first
Item {
    id: row

    property string sign
    property string title
    property string about
    property bool whole: false
    property bool line: y > 0
    property alias end: atEnd.data
    default property alias controls: below.data

    // Under an icon there is no room to give away in a narrow window.
    readonly property int indent: sign === "" ? 0 : Room.signSize + (Room.narrow ? 8 : 12)
    readonly property int inset: Room.narrow ? 0 : indent
    readonly property bool ends: atEnd.implicitWidth > 0
    // A switch is small enough for any line. The rest goes below when the name
    // would have to wrap for it, or the explanation would become a narrow strip.
    readonly property bool under: ends && atEnd.implicitWidth > 64
        && width - atEnd.implicitWidth - 24 < Math.max(indent + heading.implicitWidth, inset + Math.min(meaning.implicitWidth, 240))
    readonly property real words: heading.height + (meaning.visible ? 4 + meaning.height : 0)
    readonly property real head: under || !ends ? words : Math.max(words, atEnd.implicitHeight)
    readonly property real free: ends && !under ? width - atEnd.implicitWidth - 24 : width

    implicitWidth: 320
    implicitHeight: 2 * Room.gap + head + (under ? 12 + atEnd.implicitHeight : 0) + (below.implicitHeight > 0 ? 12 + below.implicitHeight : 0)
    Layout.fillWidth: true
    Layout.alignment: Qt.AlignTop
    Layout.columnSpan: whole ? Room.columns : 1

    // No wider than what reads well, unless that would leave only a sliver.
    function readable(wide: real): real {
        return Math.max(0, wide < Room.line * 1.15 ? wide : Room.line);
    }

    // From the side a line starts on.
    function at(x: real, wide: real): real {
        return LayoutMirroring.enabled ? width - x - wide : x;
    }

    Rectangle {
        width: parent.width
        height: 1
        visible: row.line
        color: Look.line
    }
    Icon {
        x: row.at(0, width)
        y: heading.y + Math.round((metrics.height - height) / 2)
        visible: row.sign !== ""
        name: row.sign
        size: Room.signSize
        color: Look.accentText
    }
    FontMetrics {
        id: metrics
        font: heading.font
    }
    Words {
        id: heading
        x: row.at(row.indent, width)
        y: Room.gap + Math.round((row.head - row.words) / 2)
        width: Math.max(0, row.free - row.indent)
        text: row.title
        font.pixelSize: Room.labelSize
        font.weight: Font.Medium
    }
    Words {
        id: meaning
        x: row.at(row.inset, width)
        y: heading.y + heading.height + 4
        width: row.readable(row.free - row.inset)
        visible: text !== ""
        text: row.about
        color: Look.quiet
        font.pixelSize: Room.helpSize
        lineHeight: 1.15
    }
    RowLayout {
        id: atEnd
        readonly property bool fills: Array.from(children).some(child => child.visible && child.Layout.fillWidth)
        x: row.under ? row.at(row.inset, width) : row.at(row.width - width, width)
        y: row.under ? heading.y + row.words + 12 : Room.gap + Math.round((row.head - height) / 2)
        width: row.under ? Math.min(row.readable(row.width - row.inset), fills ? Infinity : implicitWidth) : implicitWidth
        spacing: 16
    }
    ColumnLayout {
        id: below
        x: row.at(row.inset, width)
        y: row.implicitHeight - Room.gap - implicitHeight
        width: row.whole ? row.width - row.inset : row.readable(row.width - row.inset)
        spacing: 8
    }
}
