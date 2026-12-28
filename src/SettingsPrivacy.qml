import QtQuick
import QtQuick.Layouts

SettingsPage {
    id: page
    title: qsTr("Privacy")

    function add() {
        const app = name.text.trim();
        if (app === "")
            return;
        if (!settings.privateApps.some(one => one.toLowerCase() === app.toLowerCase()))
            settings.privateApps = settings.privateApps.concat(app);
        name.clear();
    }

    SettingRow {
        title: qsTr("Where your screen goes")
        about: providers.current.privacy || qsTr("Nowhere yet: you haven't picked an AI.")
    }
    SettingRow {
        title: qsTr("What understands your voice")
        about: (settings.hearing === "ai" && providers.current.hears
                ? qsTr("%1 gets the sound of what you say, and understands it better than this PC does.").arg(providers.current.name)
                : !voice.canWrite() ? qsTr("This needs Voxtype, Omarchy's dictation, which isn't on this PC: omarchy install dictation voxtype")
                : qsTr("Voxtype turns what you say into text on this PC, and the AI gets only the text."))
               + " " + qsTr("While Omargo listens, anything that sounds like speech goes to the AI with a picture of the screen, also what you say to somebody else. After a while of that it stops listening by itself.")
        visible: voice.available || !!providers.current.hears
        Choice {
            objectName: "hearing"
            Layout.fillWidth: true
            visible: providers.current.hears || false
            label: qsTr("What understands your voice")
            options: [{ value: "ai", text: qsTr("The AI") }, { value: "here", text: qsTr("This PC") }]
            value: settings.hearing
            onPicked: value => settings.hearing = value
        }
    }
    SettingRow {
        title: qsTr("Apps it never looks at")
        about: qsTr("Omargo doesn't see, read or touch these, whatever you or an AI ask. Add an app by its window class.")

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextBox {
                id: name
                objectName: "privateApp"
                Layout.fillWidth: true
                placeholderText: qsTr("For example org.gnome.Secrets")
                Accessible.name: qsTr("Window class of the app to add")
                onAccepted: page.add()
            }
            PushButton {
                objectName: "addPrivateApp"
                enabled: name.text.trim() !== ""
                text: qsTr("Add")
                onClicked: page.add()
            }
        }

        ItemList {
            visible: settings.privateApps.length > 0
            model: settings.privateApps.map(app => ({ text: app, about: "" }))
            onRemoved: index => settings.privateApps = settings.privateApps.filter((_, at) => at !== index)
        }
    }
    SettingRow {
        title: qsTr("Learn names")
        about: qsTr("When an AI has worked out what “open the notes” means, Omargo remembers it, and the next time needs no AI. Only what a name opens is kept, on this PC. A website or folder is used, and listed here, once it has come out the same twice.")
        end: OnOff {
            objectName: "learns"
            text: qsTr("Learn names")
            checked: settings.learns
            onToggled: settings.learns = checked
        }

        ItemList {
            objectName: "learnedNames"
            visible: learned.names.length > 0
            model: learned.names.map(one => ({ text: one.name, about: one.opens.replace(/\.desktop$/, "") }))
            onRemoved: index => learned.forget(learned.names[index].name)
        }
        PushButton {
            objectName: "forgetNames"
            // Also for what isn't in the list yet.
            visible: learned.any
            text: qsTr("Forget all names")
            onClicked: learned.clear()
        }
    }
    SettingRow {
        title: qsTr("Keep a log")
        about: qsTr("What you asked and what Omargo did, on this PC only. Never pictures, and never what it typed.")
        end: OnOff {
            objectName: "keepLog"
            text: qsTr("Keep a log")
            checked: settings.keepLog
            onToggled: settings.keepLog = checked
        }
    }
}
