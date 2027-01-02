import QtQuick
import QtQuick.Layouts

SettingsPage {
    id: page
    title: qsTr("Privacy")
    property bool clearing: false
    property bool managing: false

    // The one that was chosen, or the one before it that is still busy with a task.
    readonly property bool aiHears: !!providers.current.hears || !!providers.hearsNow
    readonly property bool hasSound: voice.available || aiHears
    // Whether what is said can become text on this PC. Nobody tells when that changes,
    // so it is asked again with what goes with it.
    readonly property bool writes: {
        voice.available, settings.hearing;
        return voice.canWrite();
    }
    readonly property bool speaksHere: speaker.voices.length === 0 || settings.voice === "here"

    function add() {
        const app = name.text.trim();
        if (app === "")
            return;
        if (!settings.privateApps.some(one => one.toLowerCase() === app.toLowerCase()))
            settings.privateApps = settings.privateApps.concat(app);
        name.clear();
    }

    // What people call them: KeePassXC for org.keepassxc.KeePassXC, and only once
    // what has more names, such as Bitwarden and com.bitwarden.desktop, or
    // 1password and com.onepassword.OnePassword.
    function called(apps: var): var {
        const names = [], even = name => name.toLowerCase().replace("one", "1");
        for (const app of apps) {
            const parts = app.split(".");
            while (parts.length > 1 && /^(desktop|app|application|client|main)$/i.test(parts[parts.length - 1]))
                parts.pop();
            const name = parts[parts.length - 1];
            if (!names.some(one => even(one) === even(name)))
                names.push(name);
        }
        return names;
    }

    // — What it sees —

    SettingRow {
        objectName: "whereScreenGoes"
        sign: "monitor"
        title: qsTr("Where your screen goes")
        about: !providers.current.privacy ? qsTr("Nowhere yet: you haven't picked an AI. You can do that under AI.")
             : providers.current.privacy + " " + (page.model !== "" ? qsTr("You chose %1, with the model %2.").arg(providers.current.name).arg(page.model)
                                                                    : qsTr("You chose %1.").arg(providers.current.name))
               + (decider.mayLook ? " " + qsTr("Google gets it as well, for the quick look at the screen that you turned on under AI.") : "")
    }
    readonly property string model: {
        const id = providers.current.model || "";
        const one = (providers.current.models || []).find(one => one.id === id);
        return one ? one.name : id;
    }
    SettingRow {
        sign: "window"
        title: qsTr("What it sees")
        about: settings.view === "window"
               ? qsTr("Omargo looks only while it works on a request or checks the result. The AI still gets the titles of your other open windows.")
               : qsTr("Omargo looks only while it works on a request or checks the result. The AI also gets the titles of your open windows.")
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

    // — What it hears and says —

    SettingRow {
        sign: "microphone"
        title: qsTr("What understands your voice")
        about: settings.hearing === "ai" && providers.current.hears
               ? qsTr("%1 gets the sound of what you say, and understands it better than this PC does.").arg(providers.current.name)
             : settings.hearing === "ai" && page.aiHears
               ? qsTr("The AI that is still working gets the sound of what you say. The one you chose to go on with doesn't get it.")
             : !page.writes ? qsTr("This needs something on this PC that turns speech into text. In General, “Check my setup” says how to get it.")
             : qsTr("This PC turns what you say into text, and the AI gets only the text.")
        visible: page.hasSound
        end: Choice {
            objectName: "hearing"
            Layout.fillWidth: true
            visible: page.aiHears
            look: "joined"
            label: qsTr("What understands your voice")
            options: [{ value: "ai", text: qsTr("The AI") }, { value: "here", text: qsTr("This PC") }]
            value: settings.hearing
            onPicked: value => settings.hearing = value
        }
    }
    SettingRow {
        objectName: "overhears"
        sign: "person"
        title: qsTr("What it overhears")
        about: qsTr("While Omargo listens, anything that sounds like speech goes to the AI with a picture of the screen, also what you say to somebody else.") + " "
               + (page.writes ? qsTr("After a while of that Omargo only reacts when you say its name first, and the AI hears nothing of the rest.")
                                   : qsTr("After a while of that it stops listening by itself."))
        visible: page.hasSound
    }
    SettingRow {
        objectName: "whereWordsGo"
        sign: "speaker"
        title: qsTr("What it says aloud")
        about: qsTr("Omargo answers with a voice of ChatGPT, so the words it says go to OpenAI, where the AI's answers come from. For another voice, look under General.")
        visible: voice.available && settings.speaks && !page.speaksHere
    }
    SettingRow {
        objectName: "wordsStayHere"
        sign: "speaker"
        title: qsTr("What it says aloud")
        about: qsTr("Omargo answers with a voice on this PC, so nothing has to go anywhere for that.")
        visible: voice.available && settings.speaks && speaker.available && page.speaksHere
    }

    // — What it leaves alone and what it keeps —

    SettingRow {
        id: apps
        // It opens downwards, which may be out of sight.
        property bool opening: false
        onHeightChanged: {
            if (opening)
                opened.restart();
            opening = false;
        }
        // Goes with the page when that is closed, which Qt.callLater() doesn't.
        Timer {
            id: opened
            interval: 0
            onTriggered: page.reveal(apps)
        }
        sign: "shield"
        title: qsTr("Apps it never looks at")
        about: qsTr("Omargo doesn't see, read or touch these, whatever you or an AI ask.")
        end: RoomButton {
            objectName: "managePrivateApps"
            text: page.managing ? qsTr("Done") : qsTr("Manage apps")
            onClicked: {
                page.managing = !page.managing;
                apps.opening = page.managing;
            }
        }

        Words {
            objectName: "somePrivateApps"
            readonly property var names: page.called(settings.privateApps)
            readonly property int some: names.length > 4 ? 3 : 4
            Layout.fillWidth: true
            visible: !page.managing
            text: names.length === 0 ? qsTr("There are none on the list now.")
                : names.length > some ? qsTr("%1 and %2 more").arg(names.slice(0, some).join(", ")).arg(names.length - some)
                : names.join(", ")
            font.pixelSize: page.helpSize
        }
        Words {
            Layout.fillWidth: true
            visible: page.managing
            text: qsTr("Add an app by its window class.")
            color: Look.quiet
            font.pixelSize: page.helpSize
        }
        RowLayout {
            Layout.fillWidth: true
            visible: page.managing
            spacing: 8
            TextBox {
                id: name
                objectName: "privateApp"
                Layout.fillWidth: true
                implicitHeight: page.controlHeight
                font.pixelSize: page.controlSize
                placeholderText: qsTr("For example org.gnome.Secrets")
                Accessible.name: qsTr("Window class of the app to add")
                onAccepted: page.add()
            }
            RoomButton {
                objectName: "addPrivateApp"
                enabled: name.text.trim() !== ""
                text: qsTr("Add")
                onClicked: page.add()
            }
        }
        ItemList {
            objectName: "privateApps"
            visible: page.managing && settings.privateApps.length > 0
            model: settings.privateApps.map(app => ({ text: app, about: "" }))
            onRemoved: index => settings.privateApps = settings.privateApps.filter((_, at) => at !== index)
        }
    }
    SettingRow {
        sign: "tag"
        title: qsTr("Learn names")
        about: qsTr("When an AI has worked out what “open the notes” means, Omargo remembers it, and the next time needs no AI. Only what a name opens is kept, on this PC. A website or folder is used, and listed here, once it has come out the same twice.")
        end: OnOff {
            id: learns
            objectName: "learns"
            text: qsTr("Learn names")
            checked: settings.learns
            onToggled: settings.learns = checked
        }

        Words {
            objectName: "namesRest"
            Layout.fillWidth: true
            visible: !settings.learns && learned.any
            text: qsTr("It doesn't use the names it knows now, but it hasn't forgotten them.")
            color: Look.quiet
            font.pixelSize: page.helpSize
        }
        ItemList {
            objectName: "learnedNames"
            visible: learned.names.length > 0
            few: 5
            model: learned.names.map(one => ({ text: one.name, about: one.opens.replace(/\.desktop$/, "") }))
            onRemoved: index => learned.forget(learned.names[index].name)
        }
        RoomButton {
            objectName: "forgetNames"
            // Also for what isn't in the list yet.
            visible: learned.any
            text: qsTr("Forget all names")
            onClicked: {
                // It is about to go, and the keyboard shouldn't go with it.
                if (activeFocus)
                    learns.forceActiveFocus(focusReason);
                learned.clear();
            }
        }
    }
    SettingRow {
        sign: "history"
        title: qsTr("Keep a history")
        about: qsTr("What you asked, what Omargo did and what it answered, on this PC only. Never pictures, and never what it typed.") + " "
               + (settings.keepLog ? qsTr("You can read it back under History.")
                                   : qsTr("Nothing is written down now. What was there already stays, until you clear it under History."))
        end: OnOff {
            objectName: "keepLog"
            text: qsTr("Keep a history")
            checked: settings.keepLog
            onToggled: settings.keepLog = checked
        }
    }
    SettingRow {
        sign: "bug"
        title: qsTr("Debug log")
        about: qsTr("For when something goes wrong. Writes down step by step what you ask, what Omargo tries, and why something didn't work. Say “that's not right”, or press “Something went wrong” in the panel, and it is marked there.")
        end: OnOff {
            id: debug
            objectName: "debug"
            text: qsTr("Debug log")
            checked: settings.debug
            onToggled: settings.debug = checked
        }

        Words {
            Layout.fillWidth: true
            text: qsTr("Leaves out pictures, what is typed, what is in a field and what looks like a password, as far as Omargo can tell. It stays on this PC, so read it before you send it to anybody yourself.")
            color: Look.quiet
            font.pixelSize: page.helpSize
            lineHeight: 1.15
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            visible: place.text !== ""
            spacing: 10
            // The same sign as in the panel: it is being written now.
            Rectangle {
                objectName: "debugOn"
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 5
                visible: debugLog.on && debugLog.problem === ""
                implicitWidth: 8
                implicitHeight: 8
                radius: 4
                color: Look.inks.red
                Accessible.role: Accessible.Indicator
                Accessible.name: qsTr("The debug log is on")
            }
            Icon {
                Layout.alignment: Qt.AlignTop
                visible: debugLog.problem !== ""
                name: "warning"
            }
            Words {
                id: place
                objectName: "debugPlace"
                Layout.fillWidth: true
                text: debugLog.problem !== "" ? debugLog.problem : debugLog.place
                color: debugLog.problem !== "" ? Look.text : Look.quiet
                font.pixelSize: 13
            }
        }
        Flow {
            Layout.fillWidth: true
            visible: debugLog.path !== ""
            spacing: 8
            RoomButton {
                objectName: "readDebugLog"
                visible: !page.clearing
                text: qsTr("Read it")
                onClicked: Qt.openUrlExternally("file://" + debugLog.path)
            }
            RoomButton {
                objectName: "keepDebugLogs"
                id: keepLogs
                visible: page.clearing
                text: qsTr("Keep them")
                onClicked: {
                    clearLogs.forceActiveFocus(focusReason);
                    page.clearing = false;
                }
            }
            RoomButton {
                id: clearLogs
                objectName: "clearDebugLogs"
                text: page.clearing ? qsTr("Throw away every debug log") : qsTr("Throw away")
                onClicked: {
                    if (page.clearing) {
                        const reason = focusReason;
                        debugLog.clear();
                        // Without a log there is nothing here any more to have the keyboard.
                        if (debugLog.path === "")
                            debug.forceActiveFocus(reason);
                    } else {
                        keepLogs.forceActiveFocus(Qt.TabFocusReason);
                    }
                    page.clearing = !page.clearing;
                }
                // The second click of two is no answer to what the first one made it ask.
                onDoubleClicked: keepLogs.forceActiveFocus(Qt.TabFocusReason)
            }
        }
    }
}
