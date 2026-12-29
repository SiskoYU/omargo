import QtQuick
import QtQuick.Layouts

// A line of explanation with a sign before it, in the text size of the window.
// A dot is a sign too, always green.
RowLayout {
    property string sign: "check"
    property string words
    property color ink: Look.quiet
    property color tone: Look.text
    property int size: Room.helpSize

    Layout.fillWidth: true
    spacing: 10

    StandingSign {
        Layout.alignment: Qt.AlignTop
        Layout.topMargin: Math.max(0, Math.round((metrics.height - height) / 2))
        visible: parent.sign !== ""
        name: parent.sign
        size: Room.pick(18, 16, 16, 16)
        ink: parent.ink
    }
    Words {
        id: text
        Layout.fillWidth: true
        Layout.maximumWidth: Math.max(Room.line, implicitWidth < Room.line * 1.2 ? Math.ceil(implicitWidth) : 0)
        text: parent.words
        color: parent.tone
        font.pixelSize: parent.size
        lineHeight: 1.15
    }
    FontMetrics {
        id: metrics
        font: text.font
    }
}
