import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// A page of Settings: a title and what is under it, scrolling when it is more
// than fits, and following the keyboard to whatever it reaches.
//
// How a page is built:
// - Its children go in a grid of `columns` columns, from the start of the line
//   to its end and then down, which is also the order Tab goes in. A SettingRow
//   takes one column, or all of them with `whole: true`; anything else says
//   `Layout.columnSpan: page.columns` and `Layout.fillWidth: true`.
// - SettingRow has the space and the line around it in itself, so there is none
//   between the parts. Anything else brings its own, in steps of `gap`.
// - Nothing here may be made again when the window changes its size: bind to the
//   properties below, but don't let a Loader or the model of a Repeater depend
//   on them, or what is typed and the focus are lost.
//
// What the page may look at (the same is in Room, for parts in files of their own):
//   wide         two columns, in a group in the middle of a big window
//   narrow       the tabs are on top, and there is little room beside anything
//   low          the window is low: leave out what is only nice to have
//   columns      2 in a wide window, 1 in any other
//   across       how wide the page is between its margins
//   line         the longest line that is still pleasant to read
//   titleSize, labelSize, helpSize   the text of a title, of the name of a
//                setting and of what explains it; controlSize for what is on a control
//   controlHeight                    of a picker, a field or a joined Choice
//   signSize     of the icon before the name of a setting
//   gap          above and below a row, smaller in a low window
//   settled      false for a moment after the window changed its size: what gets
//                taller then didn't open, so it needn't be revealed
Flickable {
    id: page

    property string title
    property string about
    // At the end of the line with the title, for something small.
    property alias end: atEnd.data
    default property alias parts: parts.data

    readonly property bool wide: Room.wide
    readonly property bool narrow: Room.narrow
    readonly property bool low: Room.low
    readonly property int columns: Room.columns
    readonly property int across: Room.across
    readonly property int line: Room.line
    readonly property int titleSize: Room.titleSize
    readonly property int labelSize: Room.labelSize
    readonly property int helpSize: Room.helpSize
    readonly property int controlSize: Room.controlSize
    readonly property int controlHeight: Room.controlHeight
    readonly property int signSize: Room.signSize
    readonly property int gap: Room.gap
    readonly property bool settled: !settling.running

    contentWidth: width
    contentHeight: column.y + column.implicitHeight + Room.top
    boundsBehavior: Flickable.StopAtBounds
    acceptedButtons: Qt.NoButton
    clip: true
    T.ScrollBar.vertical: ScrollLine {}

    function within(y: real): real {
        return Math.max(0, Math.min(contentHeight - height, y));
    }

    // All of it, or its beginning when it is taller than the page.
    function reveal(item: Item) {
        for (let up = item; up; up = up.parent) {
            if (up !== contentItem)
                continue;
            const top = item.mapToItem(contentItem, 0, 0).y - 16, bottom = top + item.height + 32;
            const wanted = top < contentY || bottom - top > height ? top : Math.max(contentY, bottom - height);
            gliding.to = within(wanted);
            if (Math.abs(gliding.to - contentY) > 1)
                gliding.restart();
            else // It may still be on its way to what had the keyboard before.
                gliding.stop();
            return;
        }
    }

    NumberAnimation {
        id: gliding
        target: page
        property: "contentY"
        duration: Look.quick
        easing.type: Easing.OutCubic
    }

    Connections {
        target: page.Window.window
        function onActiveFocusItemChanged() {
            if (page.Window.activeFocusItem)
                page.reveal(page.Window.activeFocusItem);
            // Somebody who goes on already isn't taken back to where they were.
            if (settling.running) {
                settling.stop();
                page.keptFor = Qt.size(page.width, page.height);
            }
            page.keep();
        }
    }

    // Another size of the window moves everything on a long page. What has the
    // keyboard, or else the first words in sight, stays where it was, until
    // somebody scrolls or the keyboard goes elsewhere.
    property Item kept: null
    property real keptAt: 0
    property size keptFor

    function keep() {
        // Only what was seen at the size the page has now.
        if (settling.running || keptFor.width !== width || keptFor.height !== height)
            return;
        kept = inSight(Window.activeFocusItem) || firstInSight();
        keptAt = kept && contentY > 0 ? kept.mapToItem(contentItem, 0, 0).y - contentY : Infinity;
    }

    function inSight(item: Item): Item {
        for (let up = item; up; up = up.parent) {
            if (up !== contentItem)
                continue;
            const y = item.mapToItem(contentItem, 0, 0).y - contentY;
            return y > -item.height && y < height ? item : null;
        }
        return null;
    }

    function firstInSight(): Item {
        for (let y = contentY + 4; y < contentY + height; y += 12)
            for (const x of [column.x + 40, column.x + column.width / 2]) {
                let item = contentItem, at = Qt.point(x, y);
                for (let next = item.childAt(at.x, at.y); next; next = item.childAt(at.x, at.y)) {
                    at = item.mapToItem(next, at);
                    item = next;
                }
                if (item instanceof Text)
                    return item;
            }
        return null;
    }

    function putBack() {
        if (!kept)
            return;
        const y = kept.mapToItem(contentItem, 0, 0).y;
        // Infinitely far down is the top of the page.
        const wanted = y - keptAt;
        contentY = within(kept !== Window.activeFocusItem ? wanted : Math.min(y - 16, Math.max(wanted, y + kept.height + 16 - height)));
    }

    onContentYChanged: keep()
    onWidthChanged: settling.restart()
    onHeightChanged: settling.restart()
    onContentHeightChanged: if (settling.running) putBack()

    // The parts take their new places in more than one step, and what opens and
    // closes gets its new height a little later.
    Timer {
        id: settling
        interval: Look.quick + 40
        onTriggered: {
            page.putBack();
            page.keptFor = Qt.size(page.width, page.height);
        }
    }

    ColumnLayout {
        id: column
        x: LayoutMirroring.enabled ? page.width - width - Room.margin : Room.margin
        y: Room.top
        width: Room.across
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            spacing: 16

            Words {
                Layout.fillWidth: true
                text: page.title
                font.pixelSize: Room.titleSize
                font.weight: Font.DemiBold
                Accessible.role: Accessible.Heading
            }
            RowLayout {
                id: atEnd
                spacing: 8
            }
        }
        Words {
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line
            Layout.topMargin: 4
            visible: text !== ""
            text: page.about
            color: Look.quiet
            font.pixelSize: Room.helpSize + (Room.named ? 1 : 0)
            lineHeight: 1.15
        }
        GridLayout {
            id: parts
            Layout.fillWidth: true
            Layout.topMargin: 4
            columns: Room.columns
            columnSpacing: Room.columnGap
            rowSpacing: 0
            uniformCellWidths: true
        }
    }
}
