import QtQuick
import QtQuick.Templates as T

// One of a few, all in sight. Tab reaches the chosen one and the arrows move on.
Flow {
    id: choice

    // {value, text}
    required property var options
    property string value
    property string label
    signal picked(string value)

    spacing: 6
    Accessible.role: Accessible.Grouping
    Accessible.name: label

    function pick(from: int, by: int) {
        const next = (from + by + options.length) % options.length;
        picked(options[next].value);
        repeater.itemAt(next).forceActiveFocus(Qt.TabFocusReason);
    }

    Repeater {
        id: repeater
        model: choice.options

        T.RadioButton {
            id: option
            required property var modelData
            required property int index
            readonly property int onward: choice.LayoutMirroring.enabled ? -1 : 1

            objectName: "choice-" + modelData.value
            text: modelData.text
            checked: modelData.value === choice.value
            autoExclusive: false
            focusPolicy: checked ? Qt.StrongFocus : Qt.ClickFocus
            hoverEnabled: true
            implicitWidth: Math.ceil(words.implicitWidth) + 28
            implicitHeight: 34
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
                radius: Look.smallRadius
                color: option.checked ? Look.pressed : option.hovered ? Look.hovered : Look.surface
                border.width: 1
                border.color: option.checked ? Look.text : Look.edge
                Behavior on color { ColorAnimation { duration: 120 } }
                FocusRing { visible: option.visualFocus }
            }
            contentItem: Item {
                Text {
                    id: words
                    anchors.centerIn: parent
                    text: option.text
                    font.pixelSize: Look.body
                    font.weight: option.checked ? Font.Medium : Font.Normal
                    color: option.checked ? Look.text : Look.quiet
                }
            }
        }
    }
}
