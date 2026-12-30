import QtQuick
import QtQuick.Layouts

// The AIs in three groups, by who runs them and who gets paid. One of them is
// shown, the one in use to begin with, and looking at another chooses nothing.
SettingsPage {
    id: page

    // What the program knows, asked for once and not by every part of the page.
    readonly property var all: providers.list
    readonly property string current: providers.current.id || ""
    // The one that is shown.
    property string opened: current || firstOf("subscription")

    readonly property var groups: [
        { value: "local", sign: "monitor", text: qsTr("On this PC"), about: qsTr("Nothing leaves your PC, unless the server is elsewhere. It takes a good graphics card.") },
        { value: "subscription", sign: "person", text: qsTr("Subscription"), about: qsTr("Uses the plan you already pay for.") },
        { value: "key", sign: "key", text: qsTr("API key"), about: qsTr("Uses a key of your own. You pay the company for what you use.") }
    ]
    readonly property string group: kindOf(opened)
    // Strings only change when they differ, so the parts made for them, and what
    // is being typed in those, outlive every change of the list.
    readonly property string kinds: groups.map(one => one.value).filter(kind => all.some(ai => ai.kind === kind)).join(" ")
    readonly property string everybody: all.map(ai => ai.id).join(" ")
    // Which one was looked at last in each group, and the tab of the one shown.
    property var last: ({})
    property Item tab: null

    title: qsTr("AI model")
    about: low ? "" : qsTr("Omargo works with the AI you pick here. You can change it whenever you like.")

    end: [
        StandingSign {
            name: inUse.connected && inUse.agreed ? "dot" : inUse.sign
        },
        Words {
            objectName: "current"
            Layout.maximumWidth: page.across * 0.55
            text: inUse.sentence
            color: Look.quiet
            font.pixelSize: page.helpSize
        }
    ]

    // What to look at when choosing: a sign, for whom it is, and why.
    component Advice: RowLayout {
        id: advice
        property string sign
        property string title
        property string about
        Layout.fillWidth: true
        Layout.alignment: Qt.AlignTop
        spacing: Room.narrow ? 8 : 12

        Icon {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 2
            name: advice.sign
            size: Room.signSize
            color: Look.accentText
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Words {
                Layout.fillWidth: true
                text: advice.title
                font.pixelSize: Room.controlSize
                font.weight: Font.Medium
            }
            Words {
                Layout.fillWidth: true
                Layout.maximumWidth: Room.line
                text: advice.about
                color: Look.quiet
                font.pixelSize: Room.helpSize
                lineHeight: 1.15
            }
        }
    }

    function kindOf(ai: string): string {
        const found = all.find(one => one.id === ai);
        return found ? found.kind : "local";
    }

    function firstOf(kind: string): string {
        const those = all.filter(ai => ai.kind === kind);
        const found = those.find(ai => ai.id === current) || those.find(ai => ai.state === "ready") || those[0];
        return found ? found.id : "";
    }

    function look(ai: string) {
        last[kindOf(ai)] = ai;
        opened = ai;
    }

    Component.onCompleted: {
        // From here on it is what the user opens.
        opened = opened;
        providers.refresh();
    }

    ProviderStanding {
        id: inUse
        all: page.all
        current: page.current
        ai: page.current
    }

    // Open for whoever has to choose, and there to look at again for anybody else.
    // In an Item, as a Fold right on the page makes a page of two columns too wide.
    Item {
        Layout.fillWidth: true
        Layout.columnSpan: page.columns
        implicitHeight: advising.implicitHeight

        ColumnLayout {
            id: advising
            width: parent.width
            spacing: 0

            Fold {
                id: advised
                objectName: "advised"
                font.pixelSize: page.controlSize
                text: qsTr("Which one suits you?")
                Component.onCompleted: open = page.current === ""
                onClicked: open = !open
            }
            GridLayout {
                objectName: "advice"
                Layout.fillWidth: true
                Layout.bottomMargin: Math.round(page.gap / 2)
                visible: advised.open
                columns: page.across >= 840 ? 3 : 1
                columnSpacing: Room.columnGap
                rowSpacing: page.low ? 8 : 12
                uniformCellWidths: true

                Advice {
                    sign: "person"
                    title: qsTr("You pay for a plan already")
                    about: qsTr("Start with that one, under Subscription. We find Claude Sonnet both quick and smart. GPT Sol, GPT Astra and Claude Opus are very good too.")
                }
                Advice {
                    sign: "safe"
                    title: qsTr("Privacy comes first")
                    about: qsTr("Take a model on this PC: your screen stays here. It needs a good graphics card, and small models make more mistakes.")
                }
                Advice {
                    sign: "play"
                    title: qsTr("You want to compare")
                    about: qsTr("Set up every plan you have and press Test model for each: that says how many seconds it took. How smart it is you find out with a few tasks of your own.")
                }
            }
        }
    }

    Choice {
        objectName: "groups"
        Layout.fillWidth: true
        Layout.columnSpan: page.columns
        Layout.topMargin: page.low ? 8 : page.gap - 4
        look: "joined"
        label: qsTr("Where the AI comes from")
        options: page.groups.filter(one => page.kinds.split(" ").includes(one.value))
        value: page.group
        onPicked: kind => page.look(page.last[kind] || page.firstOf(kind))
    }

    Repeater {
        model: page.groups

        ColumnLayout {
            id: group
            required property var modelData
            readonly property string members: page.all.filter(ai => ai.kind === modelData.value).map(ai => ai.id).join(" ")

            objectName: "group-" + modelData.value
            Layout.fillWidth: true
            Layout.columnSpan: page.columns
            visible: page.group === modelData.value
            spacing: 0

            Words {
                Layout.fillWidth: true
                Layout.maximumWidth: page.line
                Layout.topMargin: page.low ? 8 : 12
                text: group.modelData.about
                color: Look.quiet
                font.pixelSize: page.helpSize
            }
            // As many beside each other as fit, and no single one left over.
            GridLayout {
                id: tabs
                readonly property int count: names.count
                readonly property real widest: Array.from(children).reduce((most, one) => Math.max(most, one.needed || 0), 0)
                readonly property int fit: Math.max(1, Math.min(count, Math.floor(page.across / Math.max(1, widest))))

                Layout.fillWidth: true
                Layout.maximumWidth: columns * 270
                Layout.topMargin: page.low ? 8 : 14
                columns: Math.max(1, Math.ceil(count / Math.max(1, Math.ceil(count / fit))))
                columnSpacing: 0
                rowSpacing: 0
                uniformCellWidths: true

                Repeater {
                    id: names
                    model: group.members === "" ? [] : group.members.split(" ")

                    ProviderTab {
                        required property string modelData
                        objectName: "header-" + modelData
                        Layout.fillWidth: true
                        stands: ProviderStanding { all: page.all; current: page.current; ai: modelData }
                        open: page.opened === modelData
                        onOpenChanged: if (open) page.tab = this
                        Component.onCompleted: if (open) page.tab = this
                        onClicked: page.look(modelData)
                    }
                }
            }
            // On under the rest of the width.
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: -1
                Layout.preferredHeight: 1
                color: Look.line
                z: -1
            }
        }
    }

    Repeater {
        model: page.everybody === "" ? [] : page.everybody.split(" ")

        ProviderCard {
            required property string modelData
            Layout.fillWidth: true
            Layout.columnSpan: page.columns
            Layout.topMargin: page.low ? 10 : 14
            stands: ProviderStanding { all: page.all; current: page.current; ai: modelData }
            open: page.opened === modelData
            onLetGo: page.tab.forceActiveFocus(Qt.TabFocusReason)
            onGrown: newest => page.reveal(newest)
        }
    }
}
