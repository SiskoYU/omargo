import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// A page of Settings: a title and what is under it, scrolling when it is more
// than fits, and following the keyboard to whatever it reaches.
Flickable {
    id: page

    property string title
    property string about
    default property alias parts: parts.data

    contentWidth: width
    contentHeight: column.implicitHeight + 56
    boundsBehavior: Flickable.StopAtBounds
    acceptedButtons: Qt.NoButton
    clip: true
    T.ScrollBar.vertical: ScrollLine {}

    // All of it, or its beginning when it is taller than the page.
    function reveal(item: Item) {
        for (let up = item; up; up = up.parent) {
            if (up !== contentItem)
                continue;
            const top = item.mapToItem(contentItem, 0, 0).y - 16, bottom = top + item.height + 32;
            const wanted = top < contentY || bottom - top > height ? top : Math.max(contentY, bottom - height);
            gliding.to = Math.max(0, Math.min(contentHeight - height, wanted));
            if (Math.abs(gliding.to - contentY) > 1)
                gliding.restart();
            return;
        }
    }

    NumberAnimation {
        id: gliding
        target: page
        property: "contentY"
        duration: Look.quick
        easing.type: Easing.OutCubic
    }

    Connections {
        target: page.Window.window
        function onActiveFocusItemChanged() {
            if (page.Window.activeFocusItem)
                page.reveal(page.Window.activeFocusItem);
        }
    }

    ColumnLayout {
        id: column
        x: Math.round((page.width - width) / 2)
        y: 28
        width: Math.min(page.width - 56, 620)
        spacing: 0

        Words {
            Layout.fillWidth: true
            text: page.title
            font.pixelSize: Look.title
            font.weight: Font.DemiBold
            Accessible.role: Accessible.Heading
        }
        Words {
            Layout.fillWidth: true
            Layout.topMargin: 6
            visible: text !== ""
            text: page.about
            color: Look.quiet
            lineHeight: 1.15
        }
        ColumnLayout {
            id: parts
            Layout.fillWidth: true
            Layout.topMargin: 24
            spacing: 28
        }
    }
}
