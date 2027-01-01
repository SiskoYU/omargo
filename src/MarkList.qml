import QtQuick

// The labels of the marks together, each with its number, so that they cover nothing of
// what they are about.
Rectangle {
    id: list

    property var entries: []

    visible: entries.length > 0
    width: rows.width + 24
    height: rows.height + 20
    color: Look.surface
    radius: theme.radius
    border.width: 1
    border.color: Look.line

    Column {
        id: rows
        x: 12
        y: 10
        spacing: 7

        Repeater {
            model: list.entries
            Row {
                required property var modelData
                readonly property color ink: Look.inks[modelData.color] || theme.accent
                spacing: 9
                LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft

                Rectangle {
                    width: Math.max(22, number.implicitWidth + 10)
                    height: 22
                    radius: Math.max(0, Math.min(theme.radius, 11))
                    color: parent.ink

                    Text {
                        id: number
                        anchors.centerIn: parent
                        text: Number(modelData.number || 0).toLocaleString(Qt.locale(), "f", 0)
                        color: Look.inks[modelData.color] ? Look.over(parent.color) : theme.accentForeground
                        font.pixelSize: Look.small
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    width: Math.min(implicitWidth, 300)
                    topPadding: 2
                    text: modelData.label
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    maximumLineCount: 4
                    elide: Text.ElideRight
                    color: Look.text
                    font.pixelSize: Look.body
                }
            }
        }
    }
}
