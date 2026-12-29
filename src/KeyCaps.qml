import QtQuick

// A shortcut as the keys on a keyboard. Keys keep their names in every
// language, and their order in every direction. Where they don't fit beside
// each other they go on below.
Item {
    id: caps

    // "SUPER + ALT + O", as the compositor writes it.
    property string keys

    implicitWidth: Array.from(row.children).reduce((sum, cap) => sum + (cap.modelData === undefined ? 0 : cap.width + row.spacing), -row.spacing)
    implicitHeight: row.implicitHeight
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true
    Accessible.role: Accessible.StaticText
    Accessible.name: keys

    Flow {
        id: row
        width: parent.width
        spacing: 5

        Repeater {
            model: caps.keys.split("+").map(key => key.trim()).filter(key => key !== "")

            Rectangle {
                id: cap
                required property string modelData
                readonly property string said: modelData.replace(/^KP_/i, "Num ")

                width: Math.max(height, name.implicitWidth + 14)
                height: 24
                radius: Look.smallRadius
                color: Look.raised
                border.width: 1
                border.color: Look.edge

                Text {
                    id: name
                    anchors.centerIn: parent
                    text: cap.said[0].toUpperCase() + cap.said.slice(1).toLowerCase()
                    color: Look.text
                    font.pixelSize: Look.small
                    font.weight: Font.Medium
                }
            }
        }
    }
}
