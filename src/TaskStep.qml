import QtQuick

// One line in the window with a task's steps: a sign, what it was and where, and
// a thin line that goes on to the next.
Item {
    id: step

    property string sign
    // Of the sign and the ground it is on. The words have their own.
    property color ink: Look.quiet
    property color wordsInk: Look.text
    property string text
    property string about
    // The step in hand.
    property bool current: false
    property bool leads: true
    readonly property int indent: 36
    // Beside the words, for the bar of the list.
    readonly property int room: 12
    readonly property color ground: Look.mix(Look.surface, ink, 0.16)

    implicitHeight: Math.max(disc.height, words.y + words.implicitHeight + (aside.visible ? aside.implicitHeight + 2 : 0)) + 14
    Accessible.role: Accessible.ListItem
    Accessible.name: about !== "" ? text + ", " + about : text

    Rectangle {
        id: disc
        anchors.left: parent.left
        width: 24
        height: 24
        radius: theme.radius > 0 ? 12 : 0
        color: step.ground

        Icon {
            anchors.centerIn: parent
            name: step.sign
            size: 14
            color: Look.readable(step.ink, step.ground)
        }
    }
    Rectangle {
        visible: step.leads
        anchors.horizontalCenter: disc.horizontalCenter
        y: disc.height + 3
        width: 1
        height: step.height - disc.height - 6
        color: Look.line
    }
    Words {
        id: words
        objectName: "what"
        anchors.left: parent.left
        anchors.leftMargin: step.indent
        anchors.right: parent.right
        anchors.rightMargin: step.room
        y: Math.max(0, Math.round((disc.height - Look.body * 1.36) / 2))
        text: step.text
        color: step.wordsInk
        font.weight: step.current ? Font.Medium : Font.Normal
    }
    Words {
        id: aside
        objectName: "about"
        anchors.left: words.left
        anchors.right: words.right
        anchors.top: words.bottom
        anchors.topMargin: 2
        visible: text !== ""
        text: step.about
        color: Look.quiet
        font.pixelSize: Look.small
    }
}
