import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// What Omargo does and how it works, in five short pages, and a sixth with what this PC
// has for it. It comes by itself the first time that Omargo is started, before there is an
// AI to choose, and after that only when somebody asks for it in Settings. The only things
// in it that do something are the switches with the shortcut and the last page: what looks
// like a window is a drawing.
Window {
    id: win

    property int page: 0
    readonly property bool atEnd: page === pages.length - 1
    readonly property bool lacksAi: !providers.current.id
    // Whether what is said is there as text as well: with only the sound of it, "stop" can't be known here.
    readonly property bool writes: {
        voice.available, voice.recognizer, settings.hearing;
        return voice.canWrite();
    }
    // What this desktop has: how many shortcuts say what they are for, and a few to show.
    property var known: ({ count: 0, examples: [] })
    readonly property bool roomy: height >= 520
    readonly property int margin: width < 480 ? 18 : 32
    // What the longest page takes, also in wide letters, so that the title of each is at the same height.
    readonly property int tallest: 540

    readonly property var pages: [
        { title: qsTr("Ask your desktop"), looks: whatItDoes,
          text: qsTr("Say what you want, or type it. Omargo looks at your screen and shows you where something is, or does it for you with the mouse and the keyboard.") },
        { title: qsTr("One shortcut"), looks: howToAsk, text: "" },
        { title: qsTr("It knows the shortcuts of your desktop"), looks: hotkeys,
          text: known.count > 0 ? qsTr("Omargo found %1 of them here, your own ones too. Say what one does, and it presses the keys for you. That takes no AI, so it is done at once.").arg(known.count.toLocaleString(Qt.locale(), "f", 0))
                                : qsTr("Give a shortcut a description in the configuration of Hyprland, and you can say that to have it pressed. That takes no AI, so it is done at once.") },
        { title: qsTr("It remembers what you mean"), looks: names,
          text: qsTr("The first time you say “open my notes”, the AI works out which app that is. Once Omargo is sure, it does it by itself: sooner, and without the AI.") },
        { title: qsTr("You stay in charge"), looks: safety, text: "" },
        { title: qsTr("Is everything here?"), looks: setUp, text: qsTr("What Omargo uses on this PC, and what you can add.") }
    ]

    // They have seen it, or had enough of it. Without an AI Omargo can do little, so that comes
    // next. At: "ai", or "quick" for the quick help.
    signal settingsWanted(string at)

    objectName: "welcome"
    title: qsTr("Welcome to Omargo")
    width: 720
    height: 620
    minimumWidth: 340
    minimumHeight: 320
    color: Look.surface

    // Checks: right away at the last page.
    function come(checks: bool) {
        page = checks ? pages.length - 1 : 0;
        known = binds.introduction();
        barIcon.refresh();
        settings.introduced = true;
        show();
        raise();
        requestActivate();
        onward.forceActiveFocus(Qt.OtherFocusReason);
    }

    // What has the keyboard comes into sight, on a page that is longer than the window. What is
    // clicked stays where it is, or the click misses it.
    onActiveFocusItemChanged: {
        if (!activeFocusItem || (activeFocusItem as T.Control)?.visualFocus === false)
            return;
        for (let up = activeFocusItem; up; up = up.parent) {
            if (up !== scroller.contentItem)
                continue;
            const top = activeFocusItem.mapToItem(scroller.contentItem, 0, 0).y - 16, bottom = top + activeFocusItem.height + 32;
            const wanted = top < scroller.contentY ? top : Math.max(scroller.contentY, bottom - scroller.height);
            scroller.contentY = Math.max(0, Math.min(scroller.contentHeight - scroller.height, wanted));
            return;
        }
    }

    function go(to: int) {
        page = Math.max(0, Math.min(pages.length - 1, to));
    }

    function finish() {
        const next = lacksAi;
        close();
        if (next)
            settingsWanted("ai");
    }

    function roll(by: real) {
        scroller.contentY = Math.max(0, Math.min(scroller.contentHeight - scroller.height, scroller.contentY + by));
    }

    onPageChanged: {
        scroller.contentY = 0;
        // What had the keyboard on the page before goes away with it.
        if (!back.activeFocus)
            onward.forceActiveFocus(Qt.OtherFocusReason);
    }

    Shortcut { sequences: ["Escape", "Ctrl+W"]; onActivated: win.finish() }
    Shortcut { sequence: "Down"; onActivated: win.roll(60) }
    Shortcut { sequence: "Up"; onActivated: win.roll(-60) }
    Shortcut { sequence: "PgDown"; onActivated: win.roll(scroller.height - 40) }
    Shortcut { sequence: "PgUp"; onActivated: win.roll(40 - scroller.height) }
    Shortcut { sequence: "Right"; onActivated: win.go(win.page + (content.LayoutMirroring.enabled ? -1 : 1)) }
    Shortcut { sequence: "Left"; onActivated: win.go(win.page + (content.LayoutMirroring.enabled ? 1 : -1)) }

    // A thing to know: a sign, what it is, and a sentence about it.
    component Fact: RowLayout {
        property alias sign: drawing.name
        property alias what: heading.text
        property alias about: meaning.text

        Layout.fillWidth: true
        spacing: 14

        Icon {
            id: drawing
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 2
            size: 18
            color: Look.accentText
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
                Layout.fillWidth: true
                visible: text !== ""
                color: Look.quiet
                lineHeight: 1.15
            }
        }
    }

    // What somebody says, and what comes of it at the end of the line, or below when it doesn't fit there.
    component Said: Rectangle {
        id: said
        property string words
        property string then
        property string keys
        readonly property real needed: quote.implicitWidth + (keys !== "" ? caps.implicitWidth : after.implicitWidth) + 24 + 28
        readonly property bool below: needed > width

        Layout.fillWidth: true
        implicitHeight: lines.implicitHeight + 20
        radius: Look.smallRadius
        color: Look.raised
        border.width: 1
        border.color: Look.line

        GridLayout {
            id: lines
            x: 14
            width: parent.width - 28
            anchors.verticalCenter: parent.verticalCenter
            columns: said.below ? 1 : 2
            columnSpacing: 24
            rowSpacing: 4

            Words {
                id: quote
                Layout.fillWidth: true
                text: qsTr("“%1”").arg(said.words)
                font.pixelSize: Look.entry
            }
            Words {
                id: after
                Layout.fillWidth: said.below
                visible: said.keys === ""
                text: said.then
                color: Look.quiet
            }
            KeyCaps {
                id: caps
                Layout.fillWidth: said.below
                visible: said.keys !== ""
                keys: said.keys
            }
        }
    }

    Component {
        id: whatItDoes
        ColumnLayout {
            spacing: 10

            // A window with the button that was asked for, circled as Omargo does it.
            Rectangle {
                objectName: "drawing"
                Layout.fillWidth: true
                Layout.bottomMargin: 8
                implicitHeight: 148
                visible: win.roomy
                radius: Look.radius
                color: Look.raised
                border.width: 1
                border.color: Look.line
                clip: true
                Accessible.role: Accessible.Graphic
                Accessible.name: qsTr("A window with a circle around the button that was asked for")

                Rectangle {
                    x: 1
                    y: 1
                    width: parent.width - 2
                    height: 46
                    color: Look.hovered
                }
                Column {
                    x: 22
                    y: 70
                    spacing: 12
                    Repeater {
                        model: [0.46, 0.38, 0.42]
                        Rectangle {
                            required property real modelData
                            width: (win.width < 480 ? 300 : 560) * modelData
                            height: 8
                            radius: 4
                            color: Look.line
                        }
                    }
                }
                Rectangle {
                    id: button
                    x: parent.width - width - 34
                    y: 10
                    width: label.implicitWidth + 28
                    height: 28
                    radius: Look.smallRadius
                    color: Look.pressed
                    Words {
                        id: label
                        anchors.centerIn: parent
                        text: qsTr("Dark mode")
                        wrapMode: Text.NoWrap
                        font.pixelSize: 13
                    }
                }
                Rectangle {
                    id: ring
                    x: button.x - 9
                    y: button.y - 7
                    width: button.width + 18
                    height: button.height + 14
                    radius: height / 2
                    color: "transparent"
                    border.width: 3
                    border.color: Look.accentText
                }
                Rectangle {
                    x: button.x + (button.width - width) / 2
                    y: ring.y + ring.height + 10
                    width: here.implicitWidth + 20
                    height: here.implicitHeight + 12
                    radius: Look.smallRadius
                    color: Look.surface
                    border.width: 1
                    border.color: Look.accentText
                    Words {
                        id: here
                        anchors.centerIn: parent
                        text: qsTr("It is here")
                        wrapMode: Text.NoWrap
                        font.pixelSize: 13
                    }
                }
            }
            Said { words: qsTr("Where do I turn on dark mode?"); then: qsTr("Draws a circle around it") }
            Said { words: qsTr("Turn on dark mode"); then: qsTr("Does it, while you watch") }
        }
    }

    Component {
        id: howToAsk
        ColumnLayout {
            spacing: 20

            KeyCaps {
                objectName: "shortcut"
                Layout.alignment: Qt.AlignHCenter
                Layout.maximumWidth: parent.width / scale
                Layout.topMargin: 8
                Layout.bottomMargin: 14
                scale: 1.5
                keys: settings.shortcut
            }
            Words {
                objectName: "taken"
                Layout.fillWidth: true
                visible: shortcut.problem !== ""
                horizontalAlignment: Text.AlignHCenter
                text: shortcut.problem + "\n" + qsTr("You can choose another one in Settings, General.")
                color: Look.text
            }
            Fact {
                objectName: "tap"
                readonly property bool listens: voice.available && settings.talking === "always"
                sign: listens ? "microphone" : "keyboard"
                what: listens ? qsTr("Tap it and just talk") : qsTr("Tap it and type")
                about: !listens ? qsTr("Enter sends it, and Escape closes it.")
                    : win.writes ? qsTr("Omargo goes on listening until you tap it again, or say “stop listening”.") : qsTr("Omargo goes on listening until you tap it again.")
            }
            Fact {
                objectName: "hold"
                visible: voice.available
                sign: "clock"
                what: settings.talking === "always" ? qsTr("Hold it to say one thing") : qsTr("Hold it and talk")
                about: qsTr("Let go when you have said it.")
            }
            Fact {
                objectName: "noVoice"
                visible: !voice.available
                sign: "microphone"
                what: qsTr("Rather talk?")
                about: win.lacksAi ? qsTr("An AI that can hear, such as Codex, needs nothing more. For any other, the last page says what to install.")
                                   : qsTr("The last page says what to install for that.")
            }
            Fact {
                sign: "stop"
                what: win.writes ? qsTr("Say “stop”, or press Escape") : qsTr("Press Escape to stop")
                about: qsTr("That ends what Omargo is doing.")
            }
            // The shortcut does nothing while Omargo isn't there, so this is asked here.
            RowLayout {
                Layout.fillWidth: true
                spacing: 24

                Fact {
                    sign: "play"
                    what: qsTr("Start when you log in")
                    about: qsTr("The shortcut only works while Omargo runs.")
                }
                OnOff {
                    objectName: "startsAtLogin"
                    text: qsTr("Start when you log in")
                    checked: settings.startAtLogin
                    onToggled: {
                        settings.startAtLogin = checked;
                        checked = Qt.binding(() => settings.startAtLogin);
                    }
                }
            }
            RowLayout {
                objectName: "iconRow"
                Layout.fillWidth: true
                visible: barIcon.available
                spacing: 24

                Fact {
                    sign: "monitor"
                    what: qsTr("Icon in the bar")
                    about: barIcon.problem !== "" ? barIcon.problem : qsTr("Shows whether Omargo listens or works. Click it to have it listen or not.")
                }
                OnOff {
                    objectName: "showsIcon"
                    text: qsTr("Icon in the bar")
                    // The bar takes a moment. Until then it says what was asked, and isn't
                    // disabled, or the keyboard would be taken from it.
                    property bool wanted: false
                    checked: barIcon.busy ? wanted : barIcon.shown
                    onToggled: {
                        if (!barIcon.busy) {
                            wanted = checked;
                            barIcon.set(checked);
                        }
                        checked = Qt.binding(() => barIcon.busy ? wanted : barIcon.shown);
                    }
                }
            }
        }
    }

    Component {
        id: hotkeys
        ColumnLayout {
            spacing: 10

            Repeater {
                model: win.known.examples
                Said {
                    required property var modelData
                    words: modelData.does
                    keys: modelData.keys
                }
            }
            Words {
                Layout.fillWidth: true
                Layout.topMargin: 10
                text: qsTr("Omargo does more without an AI. Try it with another window in front:")
                color: Look.quiet
            }
            Said { words: qsTr("Open the browser"); then: qsTr("Opens it at once") }
            Said { words: qsTr("Move this window to workspace 2"); then: qsTr("Done at once") }
        }
    }

    Component {
        id: names
        ColumnLayout {
            spacing: 10

            Said { words: qsTr("Open my notes"); then: qsTr("The first time: the AI works it out") }
            Icon {
                Layout.alignment: Qt.AlignHCenter
                name: "down"
                color: Look.quiet
            }
            Said { words: qsTr("Open my notes"); then: qsTr("After that: at once, without the AI") }
            Fact {
                Layout.topMargin: 16
                sign: "tag"
                what: qsTr("What it keeps")
                about: qsTr("Which app, folder or website a name stands for, and not what you click or type. Apart from that there is a history of what you asked and what Omargo did. Both stay on this PC, and you can read and erase them in Settings.")
            }
        }
    }

    Component {
        id: safety
        ColumnLayout {
            spacing: 18

            Fact { sign: "shield"; what: qsTr("It asks first"); about: qsTr("Before it sends, pays, deletes or installs something.") }
            Fact { sign: "pointer"; what: qsTr("Your own hands come first"); about: qsTr("Move the mouse or press a key, and Omargo waits until you tell it to go on.") }
            Fact { sign: "microphone"; what: qsTr("You see when it listens"); about: qsTr("The microphone is open only then, and Omargo never turns it on by itself.") }
            Fact { sign: "safe"; what: qsTr("Private apps stay private"); about: qsTr("Password managers are blacked out before the AI gets a picture. You can add apps to that list.") }
            Fact {
                sign: "chip"
                what: qsTr("You choose the AI")
                about: qsTr("With a model on this PC everything stays here. Any other AI gets pictures of your screen while it works for you.")
            }
        }
    }

    Component {
        id: setUp
        SetUp { onSettingsWanted: at => win.settingsWanted(at) }
    }

    Item {
        id: content
        anchors.fill: parent
        LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        Flickable {
            id: scroller
            objectName: "scroller"
            width: parent.width
            height: foot.y
            contentWidth: width
            contentHeight: Math.max(height, column.implicitHeight + 2 * win.margin)
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            T.ScrollBar.vertical: ScrollLine {}

            ColumnLayout {
                id: column
                width: Math.min(parent.width - 2 * win.margin, 560)
                anchors.horizontalCenter: parent.horizontalCenter
                // The title stays where it is from page to page, as long as all of the page fits under it.
                y: Math.max(win.margin, Math.min((scroller.height - win.tallest) / 2, scroller.height - implicitHeight - win.margin))
                spacing: 0

                Mark {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.bottomMargin: 14
                    visible: win.roomy
                    size: 40
                }
                Words {
                    objectName: "heading"
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: win.pages[win.page].title
                    font.pixelSize: win.width < 480 ? 22 : 26
                    font.weight: Font.DemiBold
                    Accessible.role: Accessible.Heading
                }
                Words {
                    objectName: "text"
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    visible: text !== ""
                    horizontalAlignment: Text.AlignHCenter
                    text: win.pages[win.page].text
                    color: Look.quiet
                    font.pixelSize: 15
                    lineHeight: 1.2
                }
                Loader {
                    id: looks
                    objectName: "looks"
                    Layout.fillWidth: true
                    Layout.topMargin: 24
                    sourceComponent: win.pages[win.page].looks
                    onLoaded: coming.restart()

                    NumberAnimation {
                        id: coming
                        target: looks
                        property: "opacity"
                        from: 0
                        to: 1
                        duration: Look.quick
                        easing.type: Easing.OutCubic
                    }
                }
            }
        }

        Rectangle {
            width: parent.width
            y: foot.y
            height: 1
            color: Look.line
        }
        Item {
            id: foot
            width: parent.width
            height: 64
            y: parent.height - height

            PushButton {
                id: back
                objectName: "back"
                anchors.left: parent.left
                anchors.leftMargin: win.margin
                anchors.verticalCenter: parent.verticalCenter
                look: "quiet"
                // On the first page there is nothing to go back to, but a way out.
                text: win.page > 0 ? qsTr("Back") : qsTr("Skip")
                onClicked: win.page > 0 ? win.go(win.page - 1) : win.finish()
            }
            Row {
                objectName: "dots"
                anchors.centerIn: parent
                // In the middle, or not at all: a long button of a narrow window needs the room.
                visible: width + 2 * (Math.max(back.width, onward.width) + win.margin + 12) <= foot.width
                spacing: 8
                Accessible.role: Accessible.StaticText
                Accessible.name: qsTr("Page %1 of %2").arg(win.page + 1).arg(win.pages.length)
                Repeater {
                    model: win.pages.length
                    Rectangle {
                        required property int index
                        width: 8
                        height: 8
                        radius: 4
                        color: index === win.page ? Look.accentText : Look.line
                    }
                }
            }
            PushButton {
                id: onward
                objectName: "onward"
                anchors.right: parent.right
                anchors.rightMargin: win.margin
                anchors.verticalCenter: parent.verticalCenter
                look: "main"
                text: !win.atEnd ? qsTr("Next") : win.lacksAi ? qsTr("Choose your AI") : qsTr("Done")
                onClicked: win.atEnd ? win.finish() : win.go(win.page + 1)
            }
        }
    }
}
