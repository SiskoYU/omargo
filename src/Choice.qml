import QtQuick
import QtQuick.Templates as T

// One of a few, all in sight. Tab reaches the chosen one and the arrows move on.
//
//   look "words"    a row of words that goes on below when it is full
//   look "joined"   two or three (or four) as one control, equally wide; under
//                   each other when they don't fit beside each other
//   look "cards"    large ones with a drawing, a radio mark and the words.
//                   Where there is no room for those it is a joined one.
//
// The drawing of a card is `picture`, made once for each of them. In it,
// `parent.value` says for which one and `parent.chosen` whether that is the one:
//   Choice { look: "cards"; picture: Placement { kind: parent.value; lit: parent.chosen } }
// It gets the size of the place for it, which is about twice as wide as high.
Item {
    id: choice

    // {value, text}, and a sign if there is an icon for it.
    required property var options
    property string value
    property string label
    property string look: "words"
    property Component picture: null
    signal picked(string value)

    // How it looks now, with the room there is.
    readonly property string shown: look !== "cards" ? look : roomForCards ? "cards" : "joined"
    readonly property bool roomForCards: Room.named && !Room.low && width >= options.length * 190
        && widest + 52 <= (width - (options.length - 1) * 12) / options.length
    readonly property int textSize: look === "words" ? Look.body : Room.controlSize
    // The height is asked for to measure again when the text gets another size.
    readonly property var widths: metrics.height && options.map(option => Math.ceil(metrics.advanceWidth(option.text)) + (option.sign ? 24 : 0))
    readonly property real widest: Math.max(0, ...widths)
    readonly property int line: shown === "words" ? 34 : Room.controlHeight - 6
    // Where each of them goes, from the side a line starts on.
    readonly property var places: {
        const n = widths.length, places = [];
        if (shown === "words") {
            let x = 0, y = 0;
            for (const wide of widths) {
                const w = Math.min(wide + 28, Math.max(width, 60));
                if (x > 0 && x + w > width) {
                    x = 0;
                    y += line + 6;
                }
                places.push(Qt.rect(x, y, w, line));
                x += w + 6;
            }
            return places;
        }
        if (shown === "cards") {
            const w = (width - (n - 1) * 12) / n;
            for (let i = 0; i < n; ++i)
                places.push(Qt.rect(Math.round(i * (w + 12)), 0, Math.floor(w), pictureHeight + 60));
            return places;
        }
        const inside = width - 6, sum = widths.reduce((sum, wide) => sum + wide + 20, 0);
        let x = 3;
        for (let i = 0; i < n; ++i) {
            if (sum > inside) {
                places.push(Qt.rect(3, 3 + i * line, inside, line));
                continue;
            }
            // As wide as each other, or else each what it needs and a share of the rest.
            const w = (widest + 20) * n <= inside ? inside / n : widths[i] + 20 + (inside - sum) / n;
            places.push(Qt.rect(x, 3, w, line));
            x += w;
        }
        return places;
    }
    readonly property int pictureHeight: Math.round(Math.min(Room.height * 0.16, (width / Math.max(1, options.length) - 48) * 0.52))

    implicitWidth: look === "words" ? widths.reduce((sum, wide) => sum + wide + 34, -6)
                 : look === "joined" ? 6 + options.length * (widest + 32) : options.length * 260
    implicitHeight: places.reduce((lowest, place) => Math.max(lowest, place.y + place.height), 0) + (shown === "joined" ? 3 : 0)
    Accessible.role: Accessible.Grouping
    Accessible.name: label

    function pick(from: int, by: int) {
        const next = (from + by + options.length) % options.length;
        picked(options[next].value);
        repeater.itemAt(next).forceActiveFocus(Qt.TabFocusReason);
    }

    // The chosen one is a little bolder: there is room for that beforehand.
    FontMetrics {
        id: metrics
        font.pixelSize: choice.textSize
        font.weight: Font.Medium
    }

    Rectangle {
        anchors.fill: parent
        visible: choice.shown === "joined"
        radius: Look.smallRadius
        color: Look.surface
        border.width: 1
        border.color: Look.edge
    }

    Repeater {
        id: repeater
        model: choice.options

        T.RadioButton {
            id: option
            required property var modelData
            required property int index
            readonly property int onward: choice.LayoutMirroring.enabled ? -1 : 1
            readonly property rect place: choice.places[index] || Qt.rect(0, 0, 0, 0)
            readonly property bool card: choice.shown === "cards"
            readonly property color ink: card && checked ? Look.readable(theme.accent, Look.raised)
                                       : checked || (card || hovered) ? Look.text : Look.quiet

            objectName: "choice-" + modelData.value
            x: choice.LayoutMirroring.enabled ? choice.width - place.x - place.width : place.x
            y: place.y
            width: place.width
            height: place.height
            text: modelData.text
            checked: modelData.value === choice.value
            autoExclusive: false
            // The first, as long as nothing is chosen.
            focusPolicy: checked || activeFocus || (index === 0 && !choice.options.some(one => one.value === choice.value)) ? Qt.StrongFocus : Qt.ClickFocus
            hoverEnabled: true
            onClicked: choice.picked(modelData.value)
            // Clicking a radio button checks it by itself, which would cut it
            // loose from the setting it shows.
            onToggled: checked = Qt.binding(() => modelData.value === choice.value)

            Keys.onPressed: event => {
                const step = { [Qt.Key_Right]: onward, [Qt.Key_Left]: -onward, [Qt.Key_Down]: 1, [Qt.Key_Up]: -1 }[event.key];
                if (step === undefined)
                    return;
                event.accepted = true;
                choice.pick(index, step);
            }

            background: Rectangle {
                radius: choice.shown === "joined" ? Math.max(0, Look.smallRadius - 2) : Look.smallRadius
                color: option.card ? (option.checked || option.hovered ? Look.raised : Look.surface)
                     : option.checked ? Look.pressed : option.hovered ? Look.hovered : Look.surface
                border.width: choice.shown === "joined" ? 0 : 1
                border.color: !option.checked ? Look.edge : option.card ? Look.accentText : Look.text
                Behavior on color { ColorAnimation { duration: 120 } }
                FocusRing { visible: option.visualFocus }
            }
            contentItem: Item {
                Loader {
                    readonly property string value: option.modelData.value
                    readonly property bool chosen: option.checked
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 14
                    width: Math.min(parent.width - 32, Math.round(height / 0.52))
                    height: Math.max(0, choice.pictureHeight)
                    visible: option.card
                    sourceComponent: choice.picture
                }
                Icon {
                    id: sign
                    x: choice.LayoutMirroring.enabled ? words.x + words.width + 8 : words.x - width - 8
                    anchors.verticalCenter: words.verticalCenter
                    visible: name !== "" && !option.card
                    name: option.modelData.sign || ""
                    color: option.ink
                }
                Text {
                    id: words
                    readonly property real start: option.card ? 16 : (parent.width - width + (sign.visible ? 24 : 0)) / 2
                    x: choice.LayoutMirroring.enabled ? parent.width - start - width : start
                    y: option.card ? parent.height - 23 - height / 2 : (parent.height - height) / 2
                    text: option.text
                    textFormat: Text.PlainText
                    font.pixelSize: choice.textSize
                    font.weight: option.checked || option.card ? Font.Medium : Font.Normal
                    color: option.ink
                }
                Rectangle {
                    anchors.right: parent.right
                    anchors.rightMargin: 16
                    anchors.verticalCenter: words.verticalCenter
                    visible: option.card
                    width: 16
                    height: 16
                    radius: 8
                    color: "transparent"
                    border.width: 1.5
                    border.color: option.checked ? option.ink : Look.quiet
                    Rectangle {
                        anchors.centerIn: parent
                        visible: option.checked
                        width: 8
                        height: 8
                        radius: 4
                        color: option.ink
                    }
                }
            }
        }
    }
}
