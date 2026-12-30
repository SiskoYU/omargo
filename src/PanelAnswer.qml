import QtQuick
import QtQuick.Templates as T
import "Markdown.js" as Markdown

// The answer: to read, select and scroll. A link shows where it goes and opens
// only when it is clicked.
Item {
    id: view

    property string answer
    property real tallest: 400
    // For what a link opens. The window with the steps stays where it is.
    property bool makesWay: true
    readonly property string pointedAt: words.hoveredLink
    signal typed(string text)

    implicitHeight: Math.min(Math.ceil(words.implicitHeight), tallest)

    onAnswerChanged: {
        if (answer === "")
            scroller.contentY = 0;
        words.fill();
    }

    function scroll(by: real) {
        scroller.contentY = Math.max(0, Math.min(scroller.contentHeight - height, scroller.contentY + by));
    }

    function copy() {
        words.selectAll();
        words.copy();
        words.deselect();
    }

    Flickable {
        id: scroller
        anchors.fill: parent
        contentWidth: width
        contentHeight: words.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        // Dragging selects text; the wheel and the keys scroll.
        acceptedButtons: Qt.NoButton
        clip: true
        T.ScrollBar.vertical: ScrollLine {}

        TextEdit {
            id: words
            objectName: "answer"
            // Beside the scroll bar, whichever side that is on.
            x: Application.layoutDirection === Qt.RightToLeft ? 12 : 0
            width: view.width - 12
            readOnly: true
            selectByMouse: true
            activeFocusOnTab: view.visible || activeFocus
            textFormat: TextEdit.MarkdownText
            wrapMode: TextEdit.Wrap
            color: Look.text
            selectionColor: Look.selected
            selectedTextColor: Look.readable(theme.foreground, Look.selected)
            // In points, 14 pixels: Markdown takes the space between paragraphs
            // from the point size, and there is none in a size in pixels.
            font.pointSize: Look.body * 0.75
            Accessible.role: Accessible.StaticText
            Accessible.name: view.answer

            readonly property color linkColor: Look.accentText
            onLinkColorChanged: fill()
            Component.onCompleted: fill()

            function fill() {
                panelWindow.write(textDocument, view.answer, linkColor);
            }

            onLinkActivated: link => {
                if (!Markdown.canOpen(link))
                    return;
                if (view.makesWay)
                    panelWindow.open(link);
                else
                    Qt.openUrlExternally(link);
            }

            // Text doesn't say what gave it the keyboard, and only a key makes
            // the ring show. Coming back to the window changes nothing.
            property bool byKey: false
            onFocusChanged: byKey = focus && !pressing.active

            PointHandler {
                id: pressing
                acceptedButtons: Qt.AllButtons
            }
            HoverHandler { cursorShape: words.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor }

            // After selecting a piece of the answer, typing still goes where it
            // is meant to go.
            Keys.onPressed: event => {
                const by = { [Qt.Key_Up]: -48, [Qt.Key_Down]: 48, [Qt.Key_PageUp]: 40 - view.height,
                             [Qt.Key_PageDown]: view.height - 40 }[event.key];
                if (by !== undefined) {
                    view.scroll(by);
                    event.accepted = true;
                } else if (event.text > " " && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))) {
                    view.typed(event.text);
                    event.accepted = true;
                }
            }
        }
    }
    FocusRing {
        anchors.margins: -5
        visible: words.activeFocus && words.byKey
    }
}
