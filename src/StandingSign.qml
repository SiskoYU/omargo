import QtQuick

// The small sign before words on how an AI stands: a green dot for what
// answers, or an icon. Never without those words.
Item {
    property string name
    property real size: 14
    property color ink: name === "check" ? Look.accentText : Look.text

    implicitWidth: name === "" ? 0 : size
    implicitHeight: size

    Rectangle {
        anchors.centerIn: parent
        visible: parent.name === "dot"
        width: 8
        height: 8
        radius: 4
        color: Look.good
    }
    Icon {
        visible: parent.name !== "" && parent.name !== "dot"
        name: visible ? parent.name : ""
        size: parent.size
        color: parent.ink
    }
}
