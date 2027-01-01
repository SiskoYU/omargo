import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

SettingsPage {
    id: page
    title: qsTr("General")
    about: narrow || low ? "" : qsTr("How Omargo fits in with your desktop, and with you.")

    // In a small window what is seldom changed waits under "More settings".
    readonly property bool folds: !Room.named
    readonly property bool more: !folds || !!(Window.window && Window.window.moreSettings)

    // What somebody is busy with doesn't go away because the window gets smaller.
    onFoldsChanged: if (folds && (isUnderMore(Window.activeFocusItem) || isUnderMore(kept))) Window.window.moreSettings = true

    function isUnderMore(item: Item): bool {
        for (let up = item; up && up !== page; up = up.parent)
            if (up.parent === moreSettings.parent) {
                const rows = Array.from(up.parent.children);
                return rows.indexOf(up) > rows.indexOf(moreSettings);
            }
        return false;
    }

    // What opened has its place a moment later.
    function show(item: Item) {
        unfolding.item = item;
        unfolding.restart();
    }
    Timer {
        id: unfolding
        property Item item
        interval: 30
        onTriggered: page.reveal(item)
    }

    // What the strip and the window with the steps of a task show.
    component Detail: RowLayout {
        id: detail
        required property string setting
        property string title
        property string about
        Layout.fillWidth: true
        Layout.alignment: Qt.AlignTop
        Layout.topMargin: Math.round(Room.gap / 2)
        Layout.bottomMargin: Math.round(Room.gap / 2)
        spacing: 24

        ColumnLayout {
            spacing: 2
            Words {
                Layout.fillWidth: true
                text: detail.title
                font.pixelSize: Room.controlSize
            }
            Words {
                Layout.fillWidth: true
                text: detail.about
                color: Look.quiet
                font.pixelSize: Room.helpSize
                lineHeight: 1.15
            }
        }
        OnOff {
            objectName: detail.setting
            text: detail.title
            checked: settings[detail.setting]
            onToggled: settings[detail.setting] = checked
        }
    }

    SettingRow {
        objectName: "setAside"
        whole: true
        visible: settings.setAside !== ""
        sign: "warning"
        title: qsTr("Omargo started with new settings")
        about: qsTr("There was a mistake in the settings file, so Omargo couldn't read it. The list of private apps is the standard one again. Your own file is still there: %1").arg(settings.setAside)
    }
    SettingRow {
        objectName: "repair"
        whole: true
        visible: assistant.needsRepair
        sign: "warning"
        title: qsTr("Omargo can't read the buttons in your apps")
        about: qsTr("Your desktop's accessibility service isn't answering, so Omargo works from the picture alone. That is slower and less precise. Once it is restarted, apps that are open now may have to be opened again.")
        end: PushButton {
            objectName: "noticeButton"
            implicitHeight: page.controlHeight
            font.pixelSize: page.controlSize
            look: "main"
            text: qsTr("Restart the service")
            onClicked: assistant.repair()
        }
    }

    SettingRow {
        whole: true
        sign: "keyboard"
        title: qsTr("Command Bar")
        about: settings.presentation === "bar" ? qsTr("A strip under the desktop's bar. Your windows move down to make room for it, for as long as Omargo listens, works or has something to say.")
             : settings.presentation === "compact" ? qsTr("A small panel that lies over your windows. With the icon in the bar it stays away while Omargo listens, until there is something to read or to answer.")
             : qsTr("Nothing comes up while Omargo listens or works. The small panel still comes when you open it, for a question, a problem or something to read, and when Omargo waits for you. That the microphone is on always shows.")
        end: PushButton {
            objectName: "tryTyping"
            implicitHeight: page.controlHeight
            font.pixelSize: page.controlSize
            // The one thing to do on this page, unless something is broken.
            look: assistant.needsRepair ? "plain" : "main"
            text: qsTr("Try typing")
            onClicked: assistant.show()
        }
    }
    Choice {
        objectName: "presentation"
        Layout.fillWidth: true
        Layout.columnSpan: page.columns
        look: "cards"
        label: qsTr("Command Bar")
        options: [{ value: "compact", text: qsTr("Compact") }, { value: "bar", text: qsTr("Below the bar") }, { value: "off", text: qsTr("Off") }]
        value: settings.presentation
        picture: Placement { kind: parent.value }
        onPicked: value => settings.presentation = value
    }
    Fold {
        id: barDetails
        objectName: "barDetails"
        Layout.columnSpan: page.columns
        font.pixelSize: page.controlSize
        text: qsTr("Bar details")
        onClicked: {
            open = !open;
            if (open)
                page.show(details);
        }
    }
    GridLayout {
        id: details
        Layout.fillWidth: true
        Layout.columnSpan: page.columns
        Layout.bottomMargin: Math.round(page.gap / 2)
        visible: barDetails.open
        columns: page.columns
        columnSpacing: Room.columnGap
        rowSpacing: 0
        uniformCellWidths: true

        Words {
            Layout.fillWidth: true
            Layout.columnSpan: page.columns
            text: qsTr("What the strip and the Task Sidebar show besides what is being done. The small panel only follows “What comes next”.")
            color: Look.quiet
            font.pixelSize: page.helpSize
            lineHeight: 1.15
        }
        Detail {
            setting: "showsLevels"
            title: qsTr("Microphone level")
            about: qsTr("How loud it hears you. That the microphone is on shows either way.")
        }
        Detail {
            setting: "showsModel"
            title: qsTr("Name of the model")
            about: qsTr("Which AI is at work.")
        }
        Detail {
            setting: "showsNext"
            title: qsTr("What comes next")
            about: qsTr("The parts of the whole task as the AI sees them: done, in hand and still to come. Whoever looks along at your screen can read them too.")
        }
        Detail {
            setting: "showsRequest"
            title: qsTr("What you asked")
            about: qsTr("Whoever looks along at your screen can read it too.")
        }
    }

    SettingRow {
        sign: "monitor"
        title: qsTr("Icon in the bar")
        about: barIcon.problem !== "" ? barIcon.problem
             : qsTr("Moves while Omargo listens or works. Click it to have Omargo listen or not, right-click it to type, and middle-click it to stop.")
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
        sign: "sidebar"
        title: qsTr("Task Sidebar")
        about: qsTr("A window beside your work with the steps of a task. It is there only when you open it.")
        end: [
            PushButton {
                objectName: "previewSidebar"
                implicitHeight: page.controlHeight
                font.pixelSize: page.controlSize
                enabled: settings.sidebar
                text: qsTr("Preview sidebar")
                onClicked: page.Window.window.previewWanted()
            },
            OnOff {
                objectName: "sidebar"
                text: qsTr("Task Sidebar")
                checked: settings.sidebar
                onToggled: settings.sidebar = checked
            }
        ]
    }
    SettingRow {
        sign: "keycap"
        title: qsTr("Shortcut")
        about: settings.talking === "always" && voice.available
               ? qsTr("Press it and Omargo listens, until you press it again. Hold it down to say one thing.")
               : qsTr("Opens Omargo from anywhere. Hold it down to talk.")
        end: ShortcutField { Layout.fillWidth: true }
    }
    SettingRow {
        sign: "microphone"
        title: qsTr("How long it listens")
        about: settings.talking === "always"
               ? qsTr("Just talk, also while it works. “Stop”, “wait”, “go on” and “stop listening” do what they say. To type, right-click the icon in the bar or open Omargo from the launcher.")
               : qsTr("Omargo hears you only while you hold the shortcut down, or for one thing to say after a click on a microphone.")
        visible: voice.available
        end: Choice {
            objectName: "talking"
            Layout.fillWidth: true
            look: "joined"
            label: qsTr("How long it listens")
            options: [{ value: "always", text: qsTr("Until you turn it off") }, { value: "held", text: qsTr("While you hold the shortcut") }]
            value: settings.talking
            onPicked: value => settings.talking = value
        }
    }
    SettingRow {
        sign: "speaker"
        title: qsTr("Answer aloud")
        about: speaker.voices.length > 0 && settings.voice !== "here"
               ? qsTr("Only when you talked to it and it has something to explain or to ask. The words it says go to OpenAI, for a voice of ChatGPT, and count towards your plan. What is better read comes on the screen.")
             : speaker.available ? qsTr("Only when you talked to it and it has something to explain or to ask, with a voice on this PC. What is better read comes on the screen.")
                                 : qsTr("When you talked to it and it has something to explain or to ask. That needs a voice on this PC: install Piper with a voice for your language, or eSpeak NG, which is small and sounds like a robot: %1").arg("sudo pacman -S espeak-ng")
        visible: voice.available
        end: OnOff {
            objectName: "speaks"
            text: qsTr("Answer aloud")
            enabled: speaker.available
            checked: settings.speaks && speaker.available
            onToggled: settings.speaks = checked
        }
        Picker {
            objectName: "voice"
            Layout.fillWidth: page.narrow
            visible: settings.speaks && speaker.voices.length > 0
            choices: speaker.voices
            value: settings.voice
            Accessible.name: qsTr("The voice it answers with") + ", " + text
            onPicked: id => settings.voice = id
        }
    }

    Fold {
        id: moreSettings
        objectName: "moreSettings"
        Layout.fillWidth: true
        Layout.columnSpan: page.columns
        visible: page.folds
        line: true
        sign: "sliders"
        text: qsTr("More settings")
        open: page.more
        onClicked: {
            page.Window.window.moreSettings = !open;
            if (open)
                page.show(seeing);
        }
    }

    // Everything from here on is under it, in a small window.
    SettingRow {
        id: seeing
        sign: "window"
        title: qsTr("What it sees")
        about: settings.view === "window" ? qsTr("Omargo looks only while it works on a request or checks the result. The AI still gets the titles of your other open windows.")
                                          : qsTr("Omargo looks only while it works on a request or checks the result. The AI also gets the titles of your open windows.")
        visible: page.more
        end: Choice {
            objectName: "view"
            Layout.fillWidth: true
            look: "joined"
            label: qsTr("What it sees")
            options: [{ value: "screen", text: qsTr("Whole screen") }, { value: "window", text: qsTr("Window in front") }]
            value: settings.view
            onPicked: value => settings.view = value
        }
    }
    SettingRow {
        sign: "safe"
        title: qsTr("When it asks you first")
        about: settings.confirm === "always" ? qsTr("Before every click, key and word.")
                                             : qsTr("Before it sends, deletes, buys or installs something, and other steps that are hard to take back.")
        visible: page.more
        end: Choice {
            objectName: "confirm"
            Layout.fillWidth: true
            look: "joined"
            label: qsTr("When it asks you first")
            options: [{ value: "risky", text: qsTr("Risky steps") }, { value: "always", text: qsTr("Every step") }]
            value: settings.confirm
            onPicked: value => settings.confirm = value
        }
    }
    SettingRow {
        sign: "window"
        title: qsTr("Ask before it closes a window")
        about: settings.confirm === "always" ? qsTr("Omargo asks before every step now, so before this too.")
             : settings.asksToClose ? qsTr("Not when you asked for it yourself, as in “close the browser”.")
                                    : qsTr("Omargo closes it at once. Most apps ask about what isn't saved, but not all of them do. It still asks about a terminal, and before it closes all windows.")
        visible: page.more
        end: OnOff {
            objectName: "asksToClose"
            text: qsTr("Ask before it closes a window")
            checked: settings.asksToClose
            onToggled: settings.asksToClose = checked
        }
    }
    SettingRow {
        sign: "cookie"
        title: qsTr("When a website asks about cookies")
        about: settings.cookies === "" ? qsTr("You haven't chosen yet. Omargo asks you the first time.") : ""
        visible: page.more
        end: Choice {
            objectName: "cookies"
            Layout.fillWidth: true
            look: "joined"
            label: qsTr("When a website asks about cookies")
            options: [{ value: "refuse", text: qsTr("Refuse") }, { value: "accept", text: qsTr("Accept") }, { value: "ask", text: qsTr("Ask me") }]
            value: settings.cookies
            onPicked: value => settings.cookies = value
        }
    }
    SettingRow {
        sign: "check"
        title: qsTr("Look over its own work")
        about: qsTr("After a drawing, a text or a form Omargo checks the result and puts right what is off, while you already have your answer. It takes an extra question or more to the AI. Not with a model on this PC.")
        visible: page.more
        end: OnOff {
            objectName: "checks"
            text: qsTr("Look over its own work")
            checked: settings.checks
            onToggled: settings.checks = checked
        }
    }
    SettingRow {
        sign: "clock"
        title: qsTr("Begin while you still talk")
        about: qsTr("The AI gets the first part of a long request before you have said it all, and begins with that. Sending, deleting, paying and closing wait until you are done. It can take a little more of your plan. Not with a model on this PC.")
        visible: page.more && voice.available
        end: OnOff {
            objectName: "startsEarly"
            text: qsTr("Begin while you still talk")
            checked: settings.startsEarly
            onToggled: settings.startsEarly = checked
        }
    }
    SettingRow {
        sign: "pointer"
        title: qsTr("How fast it moves")
        about: qsTr("The pointer, on its way to what it clicks.")
        visible: page.more
        end: Choice {
            objectName: "speed"
            Layout.fillWidth: true
            look: "joined"
            label: qsTr("How fast it moves")
            options: [{ value: "calm", text: qsTr("Calm") }, { value: "balanced", text: qsTr("Balanced") }, { value: "fast", text: qsTr("Fast") }]
            value: settings.speed
            onPicked: value => settings.speed = value
        }
    }
    SettingRow {
        sign: "person"
        title: qsTr("The language you talk in")
        about: qsTr("Voxtype turns speech into text on this PC, and does that better when it needn't guess.")
        visible: page.more && voice.available
        end: Picker {
            objectName: "speechLanguage"
            Layout.fillWidth: true
            choices: [{ id: "", name: qsTr("As set in Voxtype") }].concat(voice.languages())
            value: settings.speechLanguage
            Accessible.name: qsTr("The language you talk in") + ", " + text
            onPicked: id => settings.speechLanguage = id
        }
    }
    SettingRow {
        readonly property var chosen: voice.models().find(one => one.id === settings.speechModel)
        readonly property bool writes: {
            void voice.available;
            return voice.canWrite();
        }
        sign: "microphone"
        title: qsTr("How well it understands you")
        about: voice.modelTrouble !== "" ? voice.modelTrouble
             : voice.modelState === "fetching" ? qsTr("Downloading %1. You can go on talking: until it is there, Voxtype's own model does it.").arg(chosen ? chosen.size : "")
             : voice.modelState === "missing" ? qsTr("This one isn't on this PC yet. Voxtype gets it from Hugging Face: %1.").arg(chosen ? chosen.size : "")
             : settings.speechModel === "small" ? qsTr("Fewer mistakes than Voxtype's usual model. With a graphics card it still keeps up with you. Without one it takes some seconds more, unless Parakeet is on this PC as well: that one steps in then. Only for Omargo: your dictation keeps its own.")
             : settings.speechModel.startsWith("parakeet") ? qsTr("Nearly as good as Whisper Small, and quick on any PC: it needs no graphics card, and leaves that to an AI on this PC. It knows 25 European languages, and for another one Voxtype's own model does it. Only for Omargo: your dictation keeps its own.")
             : settings.speechModel !== "" ? qsTr("For a fast graphics card. Without one Omargo answers later, and only begins once you have said it all. Only for Omargo: your dictation keeps its own.")
             : qsTr("With the model that your dictation uses. Whisper Small and Parakeet make fewer mistakes than the usual one.")
        visible: page.more && voice.available && writes
        end: [
            PushButton {
                objectName: "fetchModel"
                visible: voice.modelState === "missing"
                text: voice.modelTrouble !== "" ? qsTr("Try again") : qsTr("Download")
                onClicked: voice.fetchModel()
            },
            Picker {
                objectName: "speechModel"
                Layout.fillWidth: true
                choices: [{ id: "", name: qsTr("As set in Voxtype") }].concat(voice.models())
                value: settings.speechModel
                Accessible.name: qsTr("How well it understands you") + ", " + text
                onPicked: id => settings.speechModel = id
            }
        ]
    }
    SettingRow {
        sign: "globe"
        title: qsTr("Buttons and fields on web pages")
        about: browsers.problem !== "" ? browsers.problem
             : qsTr("Your browser tells Omargo what is on a page, so that it needn't go by the picture alone. Faster, and it misses less. Counts for %1 once you have closed it completely and opened it again, with Omargo running. Very large pages may get a little slower.").arg(browsers.names)
        // What went wrong is there to see, also when the rest is folded away.
        visible: browsers.available && (page.more || browsers.problem !== "")
        end: OnOff {
            objectName: "browsers"
            text: qsTr("Buttons and fields on web pages")
            checked: browsers.telling
            onToggled: {
                browsers.set(checked);
                checked = Qt.binding(() => browsers.telling);
            }
        }
    }
    SettingRow {
        sign: "play"
        title: qsTr("Start when you log in")
        about: qsTr("So that the shortcut works right away.")
        visible: page.more
        end: OnOff {
            objectName: "startAtLogin"
            text: qsTr("Start when you log in")
            checked: settings.startAtLogin
            onToggled: settings.startAtLogin = checked
        }
    }
    SettingRow {
        sign: "history"
        title: qsTr("Task history")
        about: qsTr("What you asked and what Omargo did, for the page History, on this PC only. Never pictures, and never what it typed.")
        visible: page.more
        end: OnOff {
            objectName: "keepLog"
            text: qsTr("Task history")
            checked: settings.keepLog
            onToggled: settings.keepLog = checked
        }
    }
    SettingRow {
        // Beside the one before it when that would be alone on its line.
        whole: !page.wide || (voice.available + barIcon.available + browsers.available) % 2 === 0
        sign: "pen"
        title: qsTr("Your instructions")
        about: qsTr("What the AI gets with every request from now on, such as which browser you use or how you like your answers.")
        visible: page.more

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
                font.pixelSize: page.controlSize
                Accessible.name: qsTr("Your instructions")
                cursorDelegate: Rectangle {
                    width: 2
                    color: Look.accentText
                    visible: words.activeFocus
                }
                TextMenu {
                    anchors.fill: parent
                    field: words
                }
                Component.onCompleted: text = settings.instructions
                onTextChanged: if (activeFocus) settings.instructions = text
                KeyNavigation.priority: KeyNavigation.BeforeItem
                Keys.onTabPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
                Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
            }
        }
    }
    SettingRow {
        whole: true
        sign: "question"
        title: qsTr("Introduction")
        about: qsTr("What Omargo does and how it works, in five short pages.")
        end: PushButton {
            objectName: "introduction"
            implicitHeight: page.controlHeight
            font.pixelSize: page.controlSize
            text: qsTr("Show it")
            onClicked: page.Window.window.welcomeWanted()
        }
    }
}
