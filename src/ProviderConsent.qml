import QtQuick
import QtQuick.Layouts

// What is sent, and to whom, before the first time. Nothing goes there until
// the user says yes to it here.
ColumnLayout {
    id: consent

    required property var info
    // It is the one in use already, so there is no way back to what was.
    property bool inUse: false
    signal agreed()
    signal refused()

    objectName: "consent"
    spacing: 8

    function ask() {
        notNow.forceActiveFocus(Qt.TabFocusReason);
    }

    Words {
        Layout.fillWidth: true
        text: qsTr("Before you use %1").arg(consent.info.name)
        font.pixelSize: Room.labelSize + 1
        font.weight: Font.DemiBold
    }
    SignedLine {
        sign: "away"
        words: (consent.info.privacy || "") + (decider.mayLook ? " " + qsTr("For the quick look they go to Google as well.") : "")
        size: Room.controlSize
    }
    Words {
        Layout.fillWidth: true
        Layout.topMargin: 6
        text: qsTr("With each request Omargo sends:")
        color: Look.quiet
        font.pixelSize: Room.helpSize
    }
    SignedLine {
        objectName: "saying"
        size: Room.controlSize
        // Which model of Codex gets the sound can change after the yes, so that isn't looked at.
        words: consent.info.id === "codex" && settings.hearing === "ai"
            ? qsTr("What you ask, and the sound of it when you say it. While Omargo listens, that is anything that sounds like speech, also what you say to somebody else.")
            : qsTr("What you ask. Speech is turned into text on this PC first. While Omargo listens, that is anything that sounds like speech, also what you say to somebody else.")
    }
    SignedLine {
        size: Room.controlSize
        words: settings.view === "window" ? qsTr("Pictures of the window in front, while it works on your request, and where your mouse was when you asked.")
                                          : qsTr("Pictures of the screen you are on, while it works on your request, and where your mouse was when you asked.")
    }
    SignedLine {
        size: Room.controlSize
        words: qsTr("The titles of your open windows, and the names of the buttons and fields in the one in front, with what is in those fields. Of a web page also what is just out of view. Never a password.")
    }
    // What a program such as Codex gets of these, and when, is said below.
    SignedLine {
        objectName: "own"
        visible: !consent.info.maker
        size: Room.controlSize
        words: consent.info.kind === "local" ? qsTr("Your own instructions, and the names of your desktop's shortcuts.")
                                             : qsTr("Your own instructions, and the names of your desktop's shortcuts and of your apps.")
    }
    SignedLine {
        sign: "shield"
        size: Room.controlSize
        words: consent.info.maker ? qsTr("Nothing from the apps on your private list, and nothing of what you type before you send it.")
                                  : qsTr("Nothing from the apps on your private list, and nothing of yours between requests: while you type, Omargo only opens the connection.")
    }
    // It opens the conversation then, and what such a program does with that is up to that program.
    SignedLine {
        objectName: "early"
        visible: !!consent.info.maker
        sign: "away"
        size: Room.controlSize
        words: qsTr("%1 is started as soon as you begin to type or speak. It gets Omargo's instructions then, with your own instructions, your shortcuts and the names of your apps in them, and may pass those on to %2 before you send anything.").arg(consent.info.name).arg(consent.info.maker)
    }
    SignedLine {
        objectName: "keeps"
        visible: !!consent.info.keeps
        size: Room.controlSize
        words: qsTr("%1 writes a conversation down on this PC, with its pictures. Omargo throws that away once the conversation is over.").arg(consent.info.name)
    }
    // Codex is made for use by other apps. Of the others the makers say more about it.
    SignedLine {
        objectName: "terms"
        visible: !!consent.info.maker && consent.info.id !== "codex"
        size: Room.controlSize
        words: qsTr("Omargo is no part of %1. It uses the program as you have it, signed in as you are, so it counts towards your plan and %2's terms for it apply to you.").arg(consent.info.name).arg(consent.info.maker)
    }

    Flow {
        Layout.fillWidth: true
        Layout.topMargin: 10
        spacing: 8
        RoomButton {
            objectName: "agree"
            look: "main"
            text: qsTr("I understand, use %1").arg(consent.info.name)
            onClicked: consent.agreed()
        }
        RoomButton {
            id: notNow
            objectName: "notNow"
            visible: !consent.inUse
            text: qsTr("Not now")
            onClicked: consent.refused()
        }
    }
}
