import QtQuick

// Where the keyboard is. A control shows it only when a key put it there.
Rectangle {
    anchors.fill: parent
    anchors.margins: -3
    color: "transparent"
    radius: Look.smallRadius > 0 ? Look.smallRadius + 3 : 0
    border.width: 2
    border.color: Look.accentText
}
