import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

SettingsPage {
    title: qsTr("General")

    PanelNotice {
        objectName: "setAside"
        Layout.fillWidth: true
        visible: settings.setAside !== ""
        sign: "warning"
        title: qsTr("Omargo started with new settings")
        detail: qsTr("There was a mistake in the settings file, so Omargo couldn't read it. The list of private apps is the standard one again. Your own file is still there: %1").arg(settings.setAside)
    }
    PanelNotice {
        objectName: "repair"
        Layout.fillWidth: true
        visible: assistant.needsRepair
        sign: "warning"
        title: qsTr("Omargo can't read the buttons in your apps")
        detail: qsTr("Your desktop's accessibility service isn't answering, so Omargo works from the picture alone. That is slower and less precise. Once it is restarted, apps that are open now may have to be opened again.")
        action: qsTr("Restart the service")
        onChosen: assistant.repair()
    }
    SettingRow {
        title: qsTr("Shortcut")
        about: settings.talking === "always" && voice.available
               ? qsTr("Press it and Omargo listens, until you press it again. Hold it down to say one thing.")
               : qsTr("Opens Omargo from anywhere. Hold it down to talk.")
        ShortcutField { Layout.fillWidth: true }
    }
    SettingRow {
        title: qsTr("How long it listens")
        about: settings.talking === "always"
               ? qsTr("Just talk, also while it works. “Stop” stops what it is doing, “wait” and “go on” do what they say, and “stop listening” turns the microphone off. To type, right-click the icon in the bar or open Omargo from the launcher.")
               : qsTr("Omargo hears you only while you hold the shortcut down.")
        visible: voice.available
        Choice {
            objectName: "talking"
            Layout.fillWidth: true
            label: qsTr("How long it listens")
            options: [{ value: "always", text: qsTr("Until you turn it off") }, { value: "held", text: qsTr("While you hold the shortcut") }]
            value: settings.talking
            onPicked: value => settings.talking = value
        }
    }
    SettingRow {
        title: qsTr("Answer aloud")
        about: speaker.available ? qsTr("When you talk to it, it talks back, with a voice on this PC. What is better read than heard still comes on the screen.")
                                 : qsTr("When you talk to it, it can talk back. For that it needs a voice on this PC: install Piper with a voice for your language, or eSpeak NG, which is small and sounds like a robot: %1").arg("sudo pacman -S espeak-ng")
        visible: voice.available
        end: OnOff {
            objectName: "speaks"
            text: qsTr("Answer aloud")
            enabled: speaker.available
            checked: settings.speaks && speaker.available
            onToggled: settings.speaks = checked
        }
    }
    SettingRow {
        title: qsTr("Icon in the bar")
        about: barIcon.problem !== "" ? barIcon.problem
             : qsTr("Moves while Omargo listens or works, so that nothing has to lie over your windows for that. Click it to have Omargo listen or not, and right-click it to type.")
        visible: barIcon.available
        end: OnOff {
            objectName: "barIcon"
            text: qsTr("Icon in the bar")
            enabled: !barIcon.busy
            checked: barIcon.shown
            onToggled: barIcon.set(checked)
        }
    }
    SettingRow {
        title: qsTr("What it sees")
        about: settings.view === "window" ? qsTr("Omargo looks only while it works on a request. The AI still gets the titles of your other open windows.")
                                          : qsTr("Omargo looks only while it works on a request.")
        Choice {
            objectName: "view"
            Layout.fillWidth: true
            label: qsTr("What it sees")
            options: [{ value: "screen", text: qsTr("The whole screen") }, { value: "window", text: qsTr("Only the window in front") }]
            value: settings.view
            onPicked: value => settings.view = value
        }
    }
    SettingRow {
        title: qsTr("When it asks you first")
        about: settings.confirm === "always" ? qsTr("Before every click, key and word.")
                                             : qsTr("Before it sends, deletes, buys or installs something, and other steps that are hard to take back.")
        Choice {
            objectName: "confirm"
            Layout.fillWidth: true
            label: qsTr("When it asks you first")
            options: [{ value: "risky", text: qsTr("Only for risky steps") }, { value: "always", text: qsTr("For every step") }]
            value: settings.confirm
            onPicked: value => settings.confirm = value
        }
    }
    SettingRow {
        title: qsTr("When a website asks about cookies")
        about: settings.cookies === "" ? qsTr("You haven't chosen yet. Omargo asks you the first time.") : ""
        Choice {
            objectName: "cookies"
            Layout.fillWidth: true
            label: qsTr("When a website asks about cookies")
            options: [{ value: "refuse", text: qsTr("Always refuse") }, { value: "accept", text: qsTr("Always accept") }, { value: "ask", text: qsTr("Ask me each time") }]
            value: settings.cookies
            onPicked: value => settings.cookies = value
        }
    }
    SettingRow {
        title: qsTr("How fast it moves")
        Choice {
            objectName: "speed"
            Layout.fillWidth: true
            label: qsTr("How fast it moves")
            options: [{ value: "calm", text: qsTr("Calm") }, { value: "balanced", text: qsTr("Balanced") }, { value: "fast", text: qsTr("Fast") }]
            value: settings.speed
            onPicked: value => settings.speed = value
        }
    }
    SettingRow {
        title: qsTr("The language you talk in")
        about: qsTr("Voxtype turns speech into text on this PC, and does that better when it doesn't have to guess the language.")
        visible: voice.available
        Picker {
            objectName: "speechLanguage"
            Layout.fillWidth: true
            choices: [{ id: "", name: qsTr("As set in Voxtype") }].concat(voice.languages())
            value: settings.speechLanguage
            Accessible.name: qsTr("The language you talk in") + ", " + text
            onPicked: id => settings.speechLanguage = id
        }
    }
    SettingRow {
        title: qsTr("Start when you log in")
        about: qsTr("So that the shortcut works right away.")
        end: OnOff {
            objectName: "startAtLogin"
            text: qsTr("Start when you log in")
            checked: settings.startAtLogin
            onToggled: settings.startAtLogin = checked
        }
    }
    SettingRow {
        title: qsTr("Your instructions")
        about: qsTr("What Omargo should keep in mind with every request, such as which browser you use or how you like your answers.")

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.max(88, words.contentHeight + 20)
            color: Look.surface
            radius: Look.smallRadius
            border.width: words.activeFocus ? 2 : 1
            border.color: words.activeFocus ? Look.accentText : Look.edge

            T.TextArea {
                id: words
                objectName: "instructions"
                anchors.fill: parent
                padding: 10
                wrapMode: TextEdit.Wrap
                horizontalAlignment: TextEdit.AlignLeft
                textFormat: TextEdit.PlainText
                selectByMouse: true
                color: Look.text
                selectionColor: Look.selected
                selectedTextColor: Look.readable(theme.foreground, Look.selected)
                font.pixelSize: Look.body
                Accessible.name: qsTr("Your instructions")
                cursorDelegate: Rectangle {
                    width: 2
                    color: Look.accentText
                    visible: words.activeFocus
                }
                Component.onCompleted: text = settings.instructions
                onTextChanged: if (activeFocus) settings.instructions = text
                KeyNavigation.priority: KeyNavigation.BeforeItem
                Keys.onTabPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
                Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
            }
        }
    }
}
