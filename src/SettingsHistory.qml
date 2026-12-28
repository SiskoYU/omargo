import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// What Omargo did, by day: the newest request first, and under each what came
// of it, in the order it happened.
Item {
    id: page

    property bool clearing: false
    property var entries: history.recent(200)
    readonly property var lines: {
        const lines = [];
        let day = "", after = [];
        const put = group => {
            const when = new Date(group[0].time);
            if (when.toDateString() !== day) {
                day = when.toDateString();
                lines.push({ day: dayName(when) });
            }
            for (const entry of group)
                lines.push({ entry: entry, when: when });
        };
        for (const entry of entries) {
            after.unshift(entry);
            if (entry.kind !== "request")
                continue;
            put(after);
            after = [];
        }
        // The oldest may have lost its request.
        if (after.length > 0)
            put(after);
        return lines;
    }

    function dayName(when: date): string {
        const today = new Date(), yesterday = new Date(today.getFullYear(), today.getMonth(), today.getDate() - 1);
        return when.toDateString() === today.toDateString() ? qsTr("Today")
             : when.toDateString() === yesterday.toDateString() ? qsTr("Yesterday")
             : when.toLocaleDateString(Qt.locale(), Locale.LongFormat);
    }

    function words(entry: var): string {
        switch (entry.kind) {
        case "confirmed": return qsTr("You said yes: %1").arg(entry.text);
        case "declined": return qsTr("You said no: %1").arg(entry.text);
        case "refused": return qsTr("Omargo wouldn't: %1").arg(entry.text);
        case "stopped": return entry.text || qsTr("Stopped");
        }
        return entry.text;
    }

    Connections {
        target: history
        function onChanged() { page.entries = history.recent(200); }
    }

    // Around the list, which fills the rest of the column: inside, it would be
    // cut off.
    FocusRing {
        anchors.fill: column
        anchors.margins: -8
        anchors.topMargin: list.y - 4
        anchors.bottomMargin: 4
        visible: list.activeFocus
    }

    ColumnLayout {
        id: column
        x: Math.round((page.width - width) / 2)
        y: 28
        width: Math.min(page.width - 56, 620)
        height: page.height - 28
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: 32
            spacing: 8

            Words {
                Layout.fillWidth: true
                text: page.clearing ? qsTr("Clear everything?") : qsTr("History")
                font.pixelSize: Look.title
                font.weight: Font.DemiBold
                Accessible.role: Accessible.Heading
            }
            PushButton {
                id: keep
                objectName: "keepHistory"
                visible: page.clearing
                text: qsTr("Keep it")
                onClicked: page.clearing = false
            }
            PushButton {
                objectName: "clearHistory"
                visible: page.entries.length > 0
                text: qsTr("Clear")
                onClicked: {
                    if (page.clearing) {
                        history.clear();
                        // There is nothing here any more to have the keyboard.
                        nextItemInFocusChain().forceActiveFocus(focusReason);
                    } else {
                        keep.forceActiveFocus(Qt.TabFocusReason);
                    }
                    page.clearing = !page.clearing;
                }
            }
        }

        Words {
            objectName: "noHistory"
            Layout.fillWidth: true
            Layout.topMargin: 12
            visible: page.entries.length === 0
            text: settings.keepLog ? qsTr("Nothing yet. What you ask, and what Omargo does with it, will be here.")
                                   : qsTr("The log is off. You can turn it on under Privacy.")
            color: Look.quiet
            lineHeight: 1.15
        }

        ListView {
            id: list
            objectName: "historyList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: 8
            visible: page.entries.length > 0
            activeFocusOnTab: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            acceptedButtons: Qt.NoButton
            model: page.lines
            bottomMargin: 24
            T.ScrollBar.vertical: ScrollLine {}
            Keys.onUpPressed: contentY = Math.max(originY, contentY - 60)
            Keys.onDownPressed: contentY = Math.max(originY, Math.min(originY + contentHeight + bottomMargin - height, contentY + 60))

            delegate: Item {
                id: line
                required property var modelData
                readonly property var entry: modelData.entry || null
                readonly property bool asked: entry !== null && entry.kind === "request"

                width: ListView.view.width
                height: entry === null ? 40 : what.implicitHeight + (asked ? 24 : 8)

                Words {
                    visible: line.entry === null
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 4
                    text: line.modelData.day || ""
                    color: Look.quiet
                    font.pixelSize: 13
                    font.weight: Font.Medium
                }
                Rectangle {
                    visible: line.asked
                    width: parent.width
                    height: 1
                    y: 8
                    color: Look.line
                }
                Words {
                    visible: line.asked
                    anchors.left: parent.left
                    y: what.y + 1
                    text: line.asked ? line.modelData.when.toLocaleTimeString(Qt.locale(), Locale.ShortFormat) : ""
                    color: Look.quiet
                    font.pixelSize: Look.small
                    font.features: { "tnum": 1 }
                }
                Icon {
                    visible: line.entry !== null && ["problem", "refused", "declined", "stopped"].includes(line.entry.kind)
                    anchors.left: parent.left
                    anchors.leftMargin: 44
                    y: what.y + 2
                    name: line.entry !== null && line.entry.kind === "stopped" ? "stop"
                        : line.entry !== null && line.entry.kind === "declined" ? "close" : "warning"
                    size: 13
                    color: Look.quiet
                }
                Words {
                    id: what
                    visible: line.entry !== null
                    anchors.left: parent.left
                    anchors.leftMargin: 66
                    anchors.right: where.left
                    anchors.rightMargin: where.text !== "" ? 16 : 0
                    y: line.asked ? 18 : 3
                    text: line.entry === null ? "" : page.words(line.entry)
                    maximumLineCount: 4
                    color: line.asked ? Look.text : Look.quiet
                    font.pixelSize: line.asked ? Look.body : 13
                    font.weight: line.asked ? Font.Medium : Font.Normal
                    lineHeight: 1.1
                }
                Words {
                    id: where
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    y: what.y + 1
                    width: Math.min(Math.ceil(implicitWidth), 150)
                    text: line.entry === null ? ""
                        : line.entry.kind === "step" && line.entry.outcome && line.entry.outcome !== "ok" ? line.entry.outcome
                        : line.entry.app || ""
                    color: Look.quiet
                    font.pixelSize: Look.small
                }
            }
        }
    }
}
