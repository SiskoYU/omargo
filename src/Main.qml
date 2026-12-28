import QtQuick

// What Omargo has on screen. There is no main window: the panel comes and goes,
// each monitor has an overlay to draw on, and Settings is an ordinary window.
QtObject {
    id: main

    readonly property Panel panel: Panel {
        onSettingsWanted: main.openSettings()
    }

    readonly property Instantiator overlays: Instantiator {
        model: Application.screens
        Overlay {}
    }

    // Made when it is asked for, and gone again once it is closed.
    readonly property Loader settingsLoader: Loader {
        active: false
        source: "SettingsWindow.qml"
    }
    readonly property var settingsWindow: settingsLoader.item
    readonly property Connections closing: Connections {
        target: main.settingsWindow
        // By then it may have been asked for again.
        function onClosing() { Qt.callLater(() => main.settingsLoader.active = main.settingsWindow?.visible ?? false); }
    }

    readonly property Connections requests: Connections {
        target: assistant
        function onSettingsRequested() { main.openSettings(); }
    }

    function openSettings() {
        // Voices and the icon can come and go outside of Omargo.
        speaker.lookAgain();
        barIcon.refresh();
        settingsLoader.active = true;
        settingsWindow.come();
    }
}
