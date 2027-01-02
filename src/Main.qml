import QtQuick

// What Omargo has on screen. There is no main window: the panel comes and goes,
// each monitor has an overlay to draw on, and Settings is an ordinary window.
QtObject {
    id: main

    readonly property Panel panel: Panel {
        onSettingsWanted: main.openSettings()
        onSidebarWanted: main.openSidebar(false)
    }

    readonly property UnseenMark unseenMark: UnseenMark {}

    readonly property Instantiator overlays: Instantiator {
        model: Application.screens
        Overlay { taken: main.panel.shownOn === modelData.name ? main.panel.taken : 0 }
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

    // The same goes for the window with the steps of a task.
    readonly property Loader sidebarLoader: Loader {
        active: false
        source: "TaskSidebar.qml"
    }
    readonly property var sidebar: sidebarLoader.item
    readonly property Connections sidebarSays: Connections {
        target: main.sidebar
        function onClosing() { Qt.callLater(() => main.sidebarLoader.active = main.sidebar?.visible ?? false); }
        function onReviewWanted() {
            assistant.show();
            // Also when the keyboard was there all along, on the other button.
            main.panel.focusRight();
        }
    }
    readonly property Connections sidebarSwitch: Connections {
        target: settings
        function onChanged() {
            if (!settings.sidebar)
                main.sidebar?.close();
        }
    }
    readonly property Connections previews: Connections {
        target: main.settingsWindow
        ignoreUnknownSignals: true
        function onPreviewWanted() { main.openSidebar(true); }
        function onWelcomeWanted(checks) {
            if (checks)
                main.openCheck();
            else
                main.openWelcome();
        }
    }

    // And for the introduction.
    readonly property Loader welcomeLoader: Loader {
        active: false
        source: "Welcome.qml"
    }
    readonly property var welcome: welcomeLoader.item
    readonly property Connections welcomeSays: Connections {
        target: main.welcome
        function onClosing() { Qt.callLater(() => main.welcomeLoader.active = main.welcome?.visible ?? false); }
        function onSettingsWanted(at) {
            main.openSettings();
            // Open already it may be at another page than the one with the AIs.
            main.settingsWindow.section = 0;
            if (at === "quick")
                main.settingsWindow.showQuick();
        }
    }

    readonly property Connections requests: Connections {
        target: assistant
        function onSettingsRequested() { main.openSettings(); }
        function onOwnWindowDone(title) {
            for (const one of [main.settingsWindow, main.welcome])
                if (one?.title === title)
                    one.close();
        }
    }

    function openSettings() {
        // Voices and the icon can come and go outside of Omargo.
        speaker.lookAgain();
        barIcon.refresh();
        browsers.refresh();
        settingsLoader.active = true;
        settingsWindow.come();
    }

    // Also by its name from main.cpp, which takes it to have no arguments.
    function openWelcome() {
        welcomeLoader.active = true;
        welcome.come(false);
    }

    function openCheck() {
        welcomeLoader.active = true;
        welcome.come(true);
    }

    // With made-up steps for a look at it, or with those of the task.
    function openSidebar(sample: bool) {
        if (!settings.sidebar)
            return;
        sidebarLoader.active = true;
        sidebar.come(sample);
    }
}
