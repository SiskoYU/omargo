import QtQuick
import QtQuick.Layouts

SettingsPage {
    id: page

    // The card that is open: the one in use, to begin with.
    property string opened: providers.current.id || ""

    title: qsTr("AI")
    about: qsTr("Omargo works with the AI you pick here. You can change it whenever you like.")

    Component.onCompleted: {
        // From here on it is what the user opens.
        opened = opened;
        providers.refresh();
    }

    Repeater {
        model: [
            { kind: "local", title: qsTr("On this PC"), about: qsTr("Nothing leaves your PC, unless the server is elsewhere. It takes a good graphics card.") },
            { kind: "subscription", title: qsTr("Your subscription"), about: qsTr("Uses the plan you already pay for.") },
            { kind: "key", title: qsTr("Your own key"), about: qsTr("You pay the company for what you use.") }
        ]

        ColumnLayout {
            id: group
            required property var modelData
            // A string only changes when it differs, so the cards, and what is
            // being typed in them, outlive every change of the list.
            readonly property string members: providers.list.filter(ai => ai.kind === modelData.kind).map(ai => ai.id).join(" ")

            Layout.fillWidth: true
            visible: members !== ""
            spacing: 8

            Words {
                Layout.fillWidth: true
                text: group.modelData.title
                font.weight: Font.Medium
            }
            Words {
                Layout.fillWidth: true
                Layout.topMargin: -5
                Layout.bottomMargin: 4
                text: group.modelData.about
                color: Look.quiet
                font.pixelSize: 13
            }
            Repeater {
                model: group.members === "" ? [] : group.members.split(" ")
                ProviderCard {
                    required property string modelData
                    ai: modelData
                    Layout.fillWidth: true
                    open: page.opened === modelData
                    onToggled: page.opened = open ? "" : modelData
                    onGrown: page.reveal(this)
                }
            }
        }
    }
}
