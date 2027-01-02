import QtQuick
import QtQuick.Layouts

// What Omargo can use and how it is with that on this PC: the last page of the introduction,
// and "Check my setup" in Settings. Each has at most one thing to do about it. Omargo installs
// nothing of its own accord: a program is a command for a terminal, and a model a button.
ColumnLayout {
    id: list

    readonly property var ai: providers.current
    readonly property bool hasAi: !!ai.id
    readonly property bool isHere: hasAi && !ai.leavesPc
    readonly property bool aiHears: hasAi && !!ai.hears && settings.hearing === "ai"
    readonly property bool writes: voice.recognizer !== ""
    readonly property bool isBroken: voice.modelTrouble !== "" && !model.hasVoxtype
    readonly property var advice: {
        void voice.recognizer, settings.speechLanguage;
        return voice.advice();
    }
    // Who gets what is said and the names of the apps, when that is somebody else.
    readonly property string helper: !decider.hasKey ? "" : settings.decides === "gemini" ? "Google" : settings.decides === "jev" ? "TypeSafe" : ""
    readonly property bool speaksElsewhere: settings.speaks && speaker.available && speaker.voices.some(one => one.id !== "here") && settings.voice !== "here"

    // At: the AI to choose, or "quick" for the quick help.
    signal settingsWanted(string at)

    function lookAgain() {
        voice.lookAgain(true);
        providers.refresh();
        if (settings.decides === "local" && !["fetching", "trying", "works"].includes(decider.hereState))
            decider.test();
    }

    spacing: 22
    Component.onCompleted: {
        voice.lookAgain();
        if (hasAi)
            providers.refreshOne(ai.id);
    }

    // One of them: whether it is all right, what it is, and what there is to do about it.
    component Step: RowLayout {
        id: step
        property string now: "good" // Or "needs", or "extra" for what may well stay as it is.
        property alias what: heading.text
        property alias about: meaning.text
        property string command
        property string action
        default property alias more: below.data
        signal acted()

        Layout.fillWidth: true
        spacing: 14

        Icon {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 2
            size: 18
            name: step.now === "good" ? "check" : step.now === "needs" ? "warning" : "plus"
            color: step.now === "needs" ? Look.text : Look.accentText
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Words {
                id: heading
                Layout.fillWidth: true
                font.pixelSize: Look.entry
                font.weight: Font.Medium
            }
            Words {
                id: meaning
                objectName: step.objectName + "Says"
                Layout.fillWidth: true
                visible: text !== ""
                color: Look.quiet
                lineHeight: 1.15
            }
            CommandBox {
                Layout.fillWidth: true
                Layout.topMargin: 8
                visible: step.command !== ""
                command: step.command
                size: 14
            }
            PushButton {
                objectName: step.objectName + "Does"
                Layout.topMargin: 8
                visible: step.action !== ""
                text: step.action
                onClicked: step.acted()
            }
            ColumnLayout {
                id: below
                Layout.fillWidth: true
                // Hidden itself it wouldn't hear of one that comes back.
                Layout.topMargin: visibleChildren.length > 0 ? 8 : 0
                spacing: 8
            }
        }
    }

    Step {
        objectName: "setUpAi"
        now: list.ai.state === "ready" ? "good" : "needs"
        what: qsTr("Your AI")
        about: !list.hasAi ? qsTr("You haven't chosen one yet. It can be a plan that you have already, such as ChatGPT or Claude, a key, or a model on this PC. That last one needs a graphics card, and keeps everything here.")
             : list.ai.state === "ready" ? qsTr("%1 is ready.").arg(list.ai.name) : list.ai.name + ": " + list.ai.status
        action: !list.hasAi ? qsTr("Choose your AI") : list.ai.state !== "ready" && list.ai.state !== "checking" ? qsTr("Open") : ""
        onActed: list.settingsWanted("ai")
    }

    Step {
        objectName: "setUpVoice"
        now: list.writes && !list.isBroken ? "good" : list.aiHears ? "extra" : "needs"
        what: qsTr("Talking to it")
        about: list.isBroken ? model.about
             : list.writes ? (list.aiHears ? qsTr("%1 hears what you say, and this PC writes it down as well, for “stop” and for what needs no AI.").arg(list.ai.name) : qsTr("What you say is turned into text on this PC.")) + " " + model.about
             : list.advice.problem ? list.advice.problem + " " + qsTr("Choose another language here, or install %1, which does.").arg(list.advice.name) + (list.advice.note ? " " + list.advice.note : "")
             : (list.aiHears ? qsTr("%1 hears what you say, so you can talk already. With something on this PC that turns speech into text, “stop” works at once too, and “open the browser” needs no AI. %2 does that.").arg(list.ai.name).arg(list.advice.name)
                             : qsTr("Nothing on this PC turns what you say into text yet, so for now you can only type. %1 does that, and the sound stays on this PC.").arg(list.advice.name))
               + (list.advice.note ? " " + list.advice.note : "") + " " + qsTr("A speech model comes with it.")
        command: list.writes ? "" : list.advice.command

        SpeechModel {
            id: model
            Layout.fillWidth: true
            visible: list.writes && hasVoxtype
        }
        RowLayout {
            Layout.fillWidth: true
            visible: voice.available || voice.hasRecognizer
            spacing: 12
            Words {
                Layout.fillWidth: true
                text: qsTr("The language you talk in")
            }
            Picker {
                objectName: "setUpLanguage"
                choices: [{ id: "", name: model.hasVoxtype ? qsTr("As set in Voxtype") : qsTr("Find out by itself") }].concat(voice.languages())
                value: settings.speechLanguage
                Accessible.name: qsTr("The language you talk in") + ", " + text
                onPicked: id => settings.speechLanguage = id
            }
        }
    }

    Step {
        objectName: "setUpQuick"
        now: settings.decides !== "" && decider.hasKey ? "good" : "extra"
        what: qsTr("Quick help with simple requests")
        about: settings.decides === "local" ? decider.hereSays
             : settings.decides !== "" ? (decider.hasKey ? qsTr("%1 does what is simple at once, and your AI the rest.").arg(settings.decides === "jev" ? "Jev" : "Gemini Decision") : qsTr("It does nothing until you fill in a key."))
             : qsTr("Your AI can do all of it, so this may stay off. With it, a small model does what is simple at once, such as “I need something to draw with”.") + " "
               + (list.isHere ? qsTr("Your AI runs on this PC, and this can as well, if the graphics card has room for both. Omargo finds that out for you.") : qsTr("It takes a key of Google or TypeSafe, or a graphics card with room for it."))
        action: settings.decides === "" ? qsTr("Set it up") : !decider.hasKey ? qsTr("Open") : ""
        onActed: list.settingsWanted("quick")
    }

    Step {
        objectName: "setUpLeaves"
        visible: list.hasAi
        now: "good"
        what: qsTr("What leaves this PC")
        about: {
            const all = [];
            if (!list.isHere) {
                // As the page that asks for a yes has it.
                const what = [qsTr("pictures of your screen"), qsTr("the titles of your open windows and what is in the one in front"), qsTr("your own instructions"), qsTr("what you ask")];
                if (list.ai.kind !== "local")
                    what.splice(2, 0, qsTr("the names of your apps"));
                if (list.aiHears)
                    what.push(qsTr("the sound of it"));
                const last = what.pop();
                all.push(qsTr("To %1: %2, and %3.").arg(list.ai.maker || list.ai.name).arg(what.join(", ")).arg(last));
            }
            if (list.helper !== "")
                all.push(decider.mayLook ? qsTr("To %1: what you say, the names of your apps, pictures of your screen, and the names of what can be clicked there.").arg(list.helper)
                                         : qsTr("To %1: what you say, and the names of your apps.").arg(list.helper));
            if (list.speaksElsewhere && list.ai.maker !== "OpenAI")
                all.push(qsTr("To OpenAI: the answers that Omargo says aloud with a voice of ChatGPT."));
            if (all.length > 0)
                all.push(qsTr("Private apps are left out."));
            if (list.isHere && list.ai.id === "lmstudio")
                all.unshift(qsTr("Your AI gets everything on this PC, unless LM Studio uses a model on another of your computers through LM Link."));
            return all.length > 0 ? all.join("\n") : qsTr("Nothing. Your AI is on this PC, and so is all that works with it.");
        }
    }

    PushButton {
        objectName: "setUpAgain"
        Layout.leftMargin: 32
        look: "quiet"
        sign: "refresh"
        text: qsTr("Look again")
        onClicked: list.lookAgain()
    }
}
