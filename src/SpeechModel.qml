import QtQuick
import QtQuick.Layouts

// Which model turns speech into text, and getting it when it isn't on this PC yet.
RowLayout {
    id: picker

    readonly property var chosen: voice.models().find(one => one.id === settings.speechModel)
    readonly property bool hasVoxtype: {
        void voice.recognizer;
        return voice.hasVoxtype();
    }
    // What the chosen one is like, or how it is with it now.
    readonly property string about: voice.modelTrouble !== "" ? voice.modelTrouble
        : !hasVoxtype && voice.recognizer !== "" ? qsTr("Omarchy's own speech recognition does it. That is quick on any PC, needs no graphics card, and knows 14 languages. There is nothing to choose or to download.")
        : voice.modelState === "fetching" ? qsTr("Downloading %1. You can go on talking: until it is there, Voxtype's own model does it.").arg(chosen ? chosen.size : "")
        : voice.modelState === "missing" ? qsTr("This one isn't on this PC yet. Voxtype gets it from Hugging Face: %1.").arg(chosen ? chosen.size : "")
        : settings.speechModel === "omarchy" ? qsTr("What Omarchy has of its own. Quick on any PC: it needs no graphics card, and leaves that to an AI on this PC. It knows 14 languages, and for another one Voxtype does it. Only for Omargo: your dictation keeps its own.")
        : settings.speechModel === "small" ? qsTr("Fewer mistakes than Voxtype's usual model. With a graphics card it still keeps up with you. Without one it takes some seconds more, unless Parakeet is on this PC as well: that one steps in then. Only for Omargo: your dictation keeps its own.")
        : settings.speechModel.startsWith("parakeet") ? qsTr("Nearly as good as Whisper Small, and quick on any PC: it needs no graphics card, and leaves that to an AI on this PC. It knows 25 European languages, and for another one Voxtype's own model does it. Only for Omargo: your dictation keeps its own.")
        : settings.speechModel !== "" ? qsTr("For a fast graphics card. Without one Omargo answers later, and only begins once you have said it all. Only for Omargo: your dictation keeps its own.")
        : qsTr("With the model that your dictation uses. Whisper Small and Parakeet make fewer mistakes than the usual one.")

    spacing: 8

    PushButton {
        objectName: "fetchModel"
        visible: voice.modelState === "missing"
        text: voice.modelTrouble !== "" ? qsTr("Try again") : qsTr("Download")
        onClicked: voice.fetchModel()
    }
    Picker {
        objectName: "speechModel"
        Layout.fillWidth: true
        visible: picker.hasVoxtype
        choices: {
            void voice.recognizer; // Omarchy's may have come.
            return [{ id: "", name: qsTr("As set in Voxtype") }].concat(voice.models());
        }
        value: settings.speechModel
        Accessible.name: qsTr("How well it understands you") + ", " + text
        onPicked: id => settings.speechModel = id
    }
}
