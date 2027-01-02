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

    // What there is to know about Ollama, also when it changes.
    readonly property var ollama: {
        void providers.list;
        return providers.find("ollama");
    }

    function showQuick() {
        quick.show();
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
                    about: qsTr("Set up what you have, and then use Compare your AIs, further down: it says how soon each of them begins and whether it does what was asked. How smart one is with harder things you find out with a few tasks of your own.")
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
        id: cards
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

    CompareAis {
        Layout.columnSpan: page.columns
        Layout.topMargin: page.gap
        all: page.all
        current: page.current
        onGrown: newest => page.reveal(newest)
        // The card asks for what it still needs, such as an OK for where the screen goes.
        onWanted: (ai, model) => {
            if (model !== "")
                providers.setModel(ai, model);
            page.look(ai);
            for (let i = 0; i < cards.count; ++i) {
                const card = cards.itemAt(i) as ProviderCard;
                if (card.ai === ai && !card.inUse)
                    card.use();
            }
            page.reveal(page.tab);
        }
    }

    // Beside the AI and not instead of it, so it is no card of its own.
    SettingRow {
        id: quick
        readonly property string who: settings.decides === "jev" ? "TypeSafe" : "Google"

        Layout.columnSpan: page.columns
        Layout.topMargin: page.gap
        whole: true
        line: true
        sign: "play"
        title: qsTr("Quick help with simple requests")
        about: settings.decides === "" ? qsTr("Omargo does “open the browser” at once, without an AI. A small, quick model can recognize more of those, however you say them, such as “I need something to draw with”. The rest goes to your AI, as always. That model can be on this PC, if its graphics card has room for it, or with a key of your own at Google or TypeSafe, where it costs next to nothing.")
                                       : settings.decides === "local" ? qsTr("Omargo first asks whether it is one simple thing to do with an app, a window or a workspace. If not, or if it isn't sure, your AI does it. All of this stays on this PC.")
                                       : qsTr("Omargo first asks whether it is one simple thing to do with an app, a window or a workspace. If not, or if it isn't sure, your AI does it. What you said, the names of your apps and which ones are open go to %1.").arg(who)
                                         + (settings.decides === "gemini" && settings.glances ? "" : " " + qsTr("The titles of your windows and your screen don't."))
        end: Choice {
            objectName: "decides"
            Layout.fillWidth: true
            look: "joined"
            label: qsTr("Quick help with simple requests")
            options: [{ value: "", text: qsTr("Off") }, { value: "gemini", text: "Gemini Decision" }, { value: "jev", text: "Jev" }, { value: "local", text: qsTr("On this PC") }]
            value: settings.decides
            onPicked: value => {
                settings.decides = value;
                justPicked.restart();
                // The key goes under it, and that may be below the window. It has its place
                // a moment later.
                if (value !== "")
                    unfolded.restart();
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: settings.decides !== "" && settings.decides !== "local"
            spacing: 10

            TextBox {
                id: quickKey
                objectName: "decidesKey"
                Layout.fillWidth: true
                Layout.maximumWidth: 360
                implicitHeight: Room.controlHeight
                font.pixelSize: Room.controlSize
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                placeholderText: decider.hasKey ? qsTr("Another key") : settings.decides === "jev" ? qsTr("Key from console.typesafe.ai") : qsTr("Key from Google AI Studio")
                onAccepted: quick.saveKey()
            }
            RoomButton {
                objectName: "saveDecidesKey"
                look: decider.hasKey ? "plain" : "main"
                enabled: quickKey.text.trim() !== ""
                text: qsTr("Save")
                onClicked: {
                    if (visualFocus)
                        quickKey.forceActiveFocus(Qt.TabFocusReason);
                    quick.saveKey();
                }
            }
            RoomButton {
                objectName: "testDecides"
                visible: decider.hasKey
                enabled: !decider.testing
                sign: "play"
                text: qsTr("Test")
                onClicked: decider.test()
            }
            RoomButton {
                objectName: "removeDecidesKey"
                visible: decider.hasKey
                text: qsTr("Remove the key")
                onClicked: {
                    if (visualFocus)
                        quickKey.forceActiveFocus(Qt.TabFocusReason);
                    decider.removeKey();
                }
            }
        }
        Words {
            objectName: "decidesStatus"
            Layout.fillWidth: true
            visible: settings.decides !== "" && settings.decides !== "local"
            text: decider.trouble !== "" ? decider.trouble : decider.testing ? qsTr("Asking %1 something made up…").arg(quick.who) : decider.outcome !== "" ? decider.outcome : decider.hasKey ? qsTr("Your key is in this PC's keyring.") : qsTr("It does nothing until you fill in a key. That is kept in this PC's keyring.")
            color: decider.trouble !== "" ? Look.stop : Look.quiet
            font.pixelSize: Room.helpSize
        }

        // The one on this PC takes no key, but a download and room on the graphics card.
        Words {
            objectName: "hereStatus"
            Layout.fillWidth: true
            visible: settings.decides === "local"
            text: decider.hereSays
            color: decider.hereState === "failed" ? Look.stop : Look.text
            font.pixelSize: Room.controlSize
        }
        CommandBox {
            id: hereCommand
            objectName: "hereCommand"
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line * 1.15
            visible: settings.decides === "local" && decider.hereState === "no_ollama" && command !== ""
            command: page.ollama.command || ""
        }
        RowLayout {
            visible: settings.decides === "local" && !["unknown", "trying"].includes(decider.hereState)
            spacing: 10

            RoomButton {
                objectName: "fetchHere"
                visible: decider.hereState === "missing"
                look: "main"
                text: qsTr("Download")
                onClicked: decider.fetchHere()
            }
            RoomButton {
                objectName: "stopFetchingHere"
                visible: decider.hereState === "fetching"
                text: qsTr("Stop")
                onClicked: decider.stopFetchingHere()
            }
            RoomButton {
                objectName: "getOllama"
                visible: decider.hereState === "no_ollama" && !hereCommand.visible
                text: qsTr("How to get it")
                onClicked: Qt.openUrlExternally(page.ollama.link)
            }
            RoomButton {
                objectName: "testHere"
                visible: !["missing", "fetching"].includes(decider.hereState)
                sign: decider.hereState === "works" ? "play" : "refresh"
                text: decider.hereState === "works" ? qsTr("Test") : decider.hereState === "no_ollama" ? qsTr("Look again") : qsTr("Try again")
                onClicked: decider.test()
            }
        }

        Timer {
            id: unfolded
            interval: 30
            onTriggered: page.reveal(quick)
        }
        // How it is with the one on this PC is known a moment after it is picked, and can take
        // more room than there was.
        Timer {
            id: justPicked
            interval: 3000
        }
        Connections {
            target: decider
            enabled: justPicked.running
            function onChanged() {
                unfolded.restart();
            }
        }

        function show() {
            unfolded.restart();
        }

        function saveKey() {
            const key = quickKey.text.trim();
            if (key === "")
                return;
            decider.setKey(key, true);
            quickKey.clear();
        }
    }
    // The only one of the two that can look at a picture.
    SettingRow {
        Layout.columnSpan: page.columns
        whole: true
        sign: "monitor"
        visible: settings.decides === "gemini"
        title: qsTr("Quick look at the screen")
        about: qsTr("Omargo also asks Gemini whether something is done, and whether what it waits for has come up. That often saves a second, and when it isn't sure your AI looks, as always. It also notices when a part of what you asked plainly went wrong. For this a picture of your screen goes to Google, with what you asked, also just before that, and what Omargo did for it. When a button isn't called what your AI says, it gets the names of what can be clicked there too. Private apps are left out. With a key without billing Google may use what it gets to improve its products.")
        end: OnOff {
            objectName: "glances"
            text: qsTr("Quick look at the screen")
            checked: settings.glances
            onToggled: settings.glances = checked
        }
    }
}
