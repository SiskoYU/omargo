import QtQuick
import QtQuick.Templates as T
import "Markdown.js" as Markdown

// The answer: to read, select and scroll. A link shows where it goes and opens
// only when it is clicked.
Flickable {
    id: view

    property string answer
    property real tallest: 400
    readonly property string pointedAt: words.hoveredLink
    signal typed(string text)
    signal opened()

    implicitHeight: Math.min(Math.ceil(words.implicitHeight), tallest)
    contentWidth: width
    contentHeight: words.implicitHeight
    boundsBehavior: Flickable.StopAtBounds
    // Dragging selects text; the wheel and the keys scroll.
    acceptedButtons: Qt.NoButton
    clip: true
    T.ScrollBar.vertical: ScrollLine {}

    onAnswerChanged: if (answer === "") contentY = 0

    function scroll(by: real) {
        contentY = Math.max(0, Math.min(contentHeight - height, contentY + by));
    }

    function copy() {
        words.selectAll();
        words.copy();
        words.deselect();
    }

    TextEdit {
        id: words
        objectName: "answer"
        // Beside the scroll bar, whichever side that is on.
        x: Application.layoutDirection === Qt.RightToLeft ? 12 : 0
        width: view.width - 12
        readOnly: true
        selectByMouse: true
        activeFocusOnTab: view.visible
        textFormat: TextEdit.MarkdownText
        wrapMode: TextEdit.Wrap
        text: Markdown.light(view.answer)
        color: Look.text
        selectionColor: Look.selected
        selectedTextColor: Look.readable(theme.foreground, Look.selected)
        // In points, 14 pixels: Markdown takes the space between paragraphs
        // from the point size, and there is none in a size in pixels.
        font.pointSize: Look.body * 0.75
        Accessible.role: Accessible.StaticText
        Accessible.name: view.answer

        readonly property color linkColor: Look.accentText
        onTextChanged: panelWindow.dress(textDocument, linkColor)
        onLinkColorChanged: panelWindow.dress(textDocument, linkColor)
        Component.onCompleted: panelWindow.dress(textDocument, linkColor)

        onLinkActivated: link => {
            if (!Markdown.canOpen(link))
                return;
            Qt.openUrlExternally(link);
            view.opened();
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
