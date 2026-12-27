import QtQuick
import QtQuick.Layouts

// Something to know, and the one button that helps.
RowLayout {
    id: notice

    property string sign
    property string title
    property string detail
    property string action
    signal chosen()

    spacing: 14

    Icon {
        Layout.alignment: Qt.AlignTop
        Layout.topMargin: 1
        name: notice.sign
        size: 18
        color: Look.text
    }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 4

        Words {
            Layout.fillWidth: true
            text: notice.title
            maximumLineCount: 8
            font.weight: notice.detail === "" ? Font.Normal : Font.DemiBold
            lineHeight: 1.15
        }
        Words {
            Layout.fillWidth: true
            visible: notice.detail !== ""
            text: notice.detail
            color: Look.quiet
            font.pixelSize: 13
            lineHeight: 1.15
        }
        PushButton {
            objectName: "noticeButton"
            Layout.topMargin: 10
            visible: notice.action !== ""
            look: "main"
            text: notice.action
            onClicked: notice.chosen()
        }
    }
}
