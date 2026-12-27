import QtQuick

// A shortcut as the keys on a keyboard. Keys keep their names in every
// language, and their order in every direction.
Row {
    id: caps

    // "SUPER + ALT + O", as the compositor writes it.
    property string keys

    spacing: 5
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true
    Accessible.role: Accessible.StaticText
    Accessible.name: keys

    Repeater {
        model: caps.keys.split("+").map(key => key.trim()).filter(key => key !== "")

        Rectangle {
            required property string modelData

            width: Math.max(height, name.implicitWidth + 14)
            height: 24
            radius: Look.smallRadius
            color: Look.raised
            border.width: 1
            border.color: Look.edge

            Text {
                id: name
                anchors.centerIn: parent
                text: parent.modelData.length > 1 ? parent.modelData[0].toUpperCase() + parent.modelData.slice(1).toLowerCase()
                                                  : parent.modelData.toUpperCase()
                color: Look.text
                font.pixelSize: Look.small
                font.weight: Font.Medium
            }
        }
    }
}
