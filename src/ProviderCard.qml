import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// One AI: a line that says what it is and how it stands, and opened, whatever
// it still needs and where the pictures go.
Rectangle {
    id: card

    required property string ai
    property bool open: false
    signal toggled()
    // It opened, or shows more than it did.
    signal grown()

    readonly property var info: providers.list.find(one => one.id === ai) || ({ models: [] })
    readonly property var models: info.models || []
    readonly property bool inUse: providers.current.id === ai
    readonly property bool ready: info.state === "ready"
    // settings.consented() is a question, not a property, so ask it again
    // whenever the settings change.
    property int asked: 0
    readonly property bool agreed: !info.leavesPc || asked >= 0 && settings.consented(ai)
    // Reading what is sent, before the first use.
    property bool consenting: false
    readonly property bool mustAgree: !agreed && (consenting || inUse)
    property bool signing: false
    property bool testing: false
    readonly property string address: info.address || ""
    // Sent, and not in the list yet: leaving the field doesn't send it twice.
    property var sentAddress: null
    // Also what is no use anymore can be taken off this PC.
    readonly property bool canSignOut: ai === "chatgpt" && (ready || !!info.account)
    readonly property bool canRemoveKey: info.hasKey === true || (info.kind === "key" && ready)
    // {ok, text}: how the last sign-in or test went.
    property var outcome: null

    objectName: "card-" + ai
    implicitHeight: header.height + (open ? details.implicitHeight + 32 : 0)
    color: Look.surface
    radius: theme.radius
    border.width: 1
    border.color: open ? Look.edge : Look.line
    clip: true
    Behavior on implicitHeight {
        NumberAnimation {
            duration: Look.quick
            easing.type: Easing.OutCubic
            onRunningChanged: if (!running && card.open) card.grown()
        }
    }

    // What was typed may come back tidied up.
    onAddressChanged: {
        sentAddress = null;
        addressBox.text = address;
    }
    onInfoChanged: showAddress()
    onOpenChanged: {
        consenting = false;
        outcome = null;
    }

    function use() {
        if (agreed)
            providers.choose(ai);
        else
            consenting = true;
        // The button that had the keyboard is gone.
        (consenting ? notNow : header).forceActiveFocus(Qt.TabFocusReason);
    }

    function agree() {
        consenting = false;
        settings.setConsented(ai, true);
        if (!inUse)
            providers.choose(ai);
        header.forceActiveFocus(Qt.TabFocusReason);
    }

    function saveKey() {
        const key = keyBox.text.trim();
        if (key === "")
            return;
        outcome = null;
        providers.setKey(ai, key);
        keyBox.clear();
    }

    function saveAddress() {
        const typed = addressBox.text.trim();
        if (typed === (sentAddress === null ? address : sentAddress))
            return;
        sentAddress = typed;
        outcome = null;
        providers.setAddress(ai, typed);
    }

    // What was typed may be no address at all, or another way to write the one
    // there was. Once there is a server to use, the field says which.
    function showAddress() {
        if (info.state !== "ready" || sentAddress === null || addressBox.activeFocus)
            return;
        sentAddress = null;
        addressBox.text = info.address || "";
    }

    Connections {
        target: settings
        function onChanged() { ++card.asked; }
    }
    Connections {
        target: providers
        function onSignInFinished(id, ok, message) {
            if (id !== card.ai)
                return;
            card.signing = false;
            card.outcome = { ok: ok, text: message || (ok ? qsTr("You are signed in.") : qsTr("Signing in didn't work.")) };
        }
        function onTested(id, ok, message) {
            if (id !== card.ai)
                return;
            card.testing = false;
            card.outcome = { ok: ok, text: message || (ok ? qsTr("It works.") : qsTr("It didn't work.")) };
        }
    }

    T.Button {
        id: header
        objectName: "header-" + card.ai
        width: parent.width
        height: Math.max(56, Math.max(names.implicitHeight, standing.implicitHeight) + 22)
        hoverEnabled: true
        Accessible.name: card.info.name + ", " + standing.text
        onClicked: card.toggled()
        Keys.onPressed: event => {
            if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
                return;
            event.accepted = true;
            if (!event.isAutoRepeat)
                click();
        }

        background: Rectangle {
            radius: theme.radius
            color: header.down ? Look.pressed : header.hovered ? Look.raised : Qt.alpha(Look.raised, 0)
            FocusRing {
                anchors.margins: 0
                visible: header.visualFocus
            }
        }

        Column {
            id: names
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: standing.left
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2

            Words {
                width: parent.width
                text: card.info.name || ""
                font.weight: Font.DemiBold
            }
            Words {
                width: parent.width
                visible: text !== ""
                text: card.info.about || ""
                color: Look.quiet
                font.pixelSize: 13
            }
        }
        Words {
            id: standing
            objectName: "standing"
            anchors.right: inUseTick.visible ? inUseTick.left : chevron.left
            anchors.rightMargin: inUseTick.visible ? 6 : 14
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(Math.ceil(implicitWidth), Math.round(parent.width * 0.36))
            text: card.inUse && !card.agreed ? qsTr("Needs your OK")
                : card.inUse && card.ready ? qsTr("In use")
                : card.info.state === "checking" ? qsTr("Looking…")
                : card.ready ? qsTr("Ready") : card.info.status || ""
            maximumLineCount: 2
            horizontalAlignment: Text.AlignRight
            color: card.inUse ? Look.accentText : Look.quiet
            font.pixelSize: 13
            font.weight: card.inUse ? Font.Medium : Font.Normal
        }
        Icon {
            id: inUseTick
            visible: card.inUse && card.agreed && card.ready
            anchors.right: chevron.left
            anchors.rightMargin: 14
            anchors.verticalCenter: parent.verticalCenter
            name: "check"
            size: 14
            color: Look.accentText
        }
        Icon {
            id: chevron
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            name: "down"
            size: 14
            color: Look.quiet
            rotation: card.open ? 180 : 0
            Behavior on rotation { NumberAnimation { duration: Look.quick } }
        }
    }

    // What is sent, and to whom, before the first time.
    component Sent: RowLayout {
        property string sign: "check"
        property string words
        Layout.fillWidth: true
        spacing: 10
        Icon {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 2
            name: parent.sign
            size: 14
            color: Look.quiet
        }
        Words {
            Layout.fillWidth: true
            text: parent.words
            lineHeight: 1.15
        }
    }
    component Caption: Words {
        Layout.fillWidth: true
        color: Look.quiet
        font.pixelSize: 13
    }

    ColumnLayout {
        id: details
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.margins: 16
        anchors.topMargin: 12
        visible: card.open
        spacing: 16

        ColumnLayout {
            objectName: "consent"
            Layout.fillWidth: true
            visible: card.mustAgree
            spacing: 8

            Words {
                Layout.fillWidth: true
                text: qsTr("Before you use %1").arg(card.info.name)
                font.pixelSize: Look.entry
                font.weight: Font.DemiBold
            }
            Sent { sign: "away"; words: card.info.privacy || "" }
            Caption {
                Layout.topMargin: 6
                text: qsTr("With each request Omargo sends:")
            }
            Sent {
                objectName: "saying"
                words: card.ai === "codex" ? qsTr("What you ask, and the sound of it when you say it. While Omargo listens, that is anything that sounds like speech, also what you say to somebody else.")
                                           : qsTr("What you ask. Speech is turned into text on this PC first. While Omargo listens, that is anything that sounds like speech, also what you say to somebody else.")
            }
            Sent {
                words: settings.view === "window" ? qsTr("Pictures of the window in front, while it works on your request.")
                                                  : qsTr("Pictures of the screen you are on, while it works on your request.")
            }
            Sent { words: qsTr("The titles of your open windows, and the names of the buttons and fields in the one in front.") }
            Sent { sign: "shield"; words: qsTr("Nothing from the apps on your private list, and nothing at all between requests.") }

            Flow {
                Layout.fillWidth: true
                Layout.topMargin: 8
                spacing: 8
                PushButton {
                    objectName: "agree"
                    look: "main"
                    text: qsTr("I understand, use %1").arg(card.info.name)
                    onClicked: card.agree()
                }
                PushButton {
                    id: notNow
                    objectName: "notNow"
                    visible: !card.inUse
                    text: qsTr("Not now")
                    onClicked: {
                        card.consenting = false;
                        header.forceActiveFocus(Qt.TabFocusReason);
                    }
                }
            }
        }

        // Before the yes, only what it takes to correct a slip in the address.
        ColumnLayout {
            Layout.fillWidth: true
            visible: !card.mustAgree || !!card.info.addressable
            spacing: 16

            Sent {
                visible: !card.mustAgree
                sign: card.info.leavesPc ? "away" : "here"
                words: card.info.privacy || ""
            }

            ColumnLayout {
                objectName: "needs"
                Layout.fillWidth: true
                // The line at the top says the others.
                visible: card.info.state === "missing" || (card.info.state === "model" && !card.mustAgree)
                spacing: 10
                Sent { sign: "warning"; words: card.info.status || "" }
                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    PushButton {
                        objectName: "get"
                        look: "main"
                        visible: !!card.info.link
                        text: qsTr("How to get it")
                        onClicked: Qt.openUrlExternally(card.info.link)
                    }
                    PushButton {
                        objectName: "lookAgain"
                        text: qsTr("Look again")
                        onClicked: providers.refreshOne(card.ai)
                    }
                }
            }

            ColumnLayout {
                objectName: "command"
                Layout.fillWidth: true
                visible: !card.mustAgree && !!card.info.command
                spacing: 6
                Caption { text: qsTr("Run this in a terminal:") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: commandText.implicitHeight + 16
                        color: Look.raised
                        radius: Look.smallRadius
                        TextEdit {
                            id: commandText
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.margins: 10
                            text: card.info.command || ""
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.WrapAnywhere
                            color: Look.text
                            selectionColor: Look.selected
                            selectedTextColor: Look.readable(theme.foreground, Look.selected)
                            font.family: "monospace"
                            font.pixelSize: 13
                            Accessible.name: text
                        }
                    }
                    PushButton {
                        objectName: "copyCommand"
                        text: qsTr("Copy")
                        onClicked: {
                            commandText.selectAll();
                            commandText.copy();
                            commandText.deselect();
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                // Codex signs in by itself, with the command above.
                visible: !card.mustAgree && card.info.state === "signin" && card.ai !== "codex"
                spacing: 12
                PushButton {
                    objectName: "signIn"
                    look: card.signing ? "plain" : "main"
                    text: card.signing ? qsTr("Cancel") : card.ai === "chatgpt" ? qsTr("Continue with ChatGPT") : qsTr("Sign in")
                    onClicked: {
                        card.outcome = null;
                        card.signing = !card.signing;
                        if (card.signing)
                            providers.signIn(card.ai);
                        else
                            providers.cancelSignIn();
                    }
                }
                Caption {
                    visible: card.signing
                    text: qsTr("Finish in your browser.")
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                // Few servers of one's own want a key; those that do say so.
                visible: !card.mustAgree && (card.info.kind === "key" || card.ai === "custom" || (card.info.addressable && (card.info.state === "key" || card.info.hasKey === true)))
                spacing: 6
                Caption {
                    text: card.info.addressable && !card.info.hasKey && card.info.state !== "key" ? qsTr("A key, if this server wants one. It is kept in this PC's keyring.")
                        : ["key", "signin"].includes(card.info.state) ? qsTr("Your key. It is kept in this PC's keyring.")
                                                                      : qsTr("Your key is in this PC's keyring. Type another one to replace it.")
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    TextBox {
                        id: keyBox
                        objectName: "key"
                        Layout.fillWidth: true
                        echoMode: TextInput.Password
                        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                        placeholderText: qsTr("API key")
                        onAccepted: card.saveKey()
                    }
                    PushButton {
                        objectName: "saveKey"
                        look: card.info.state === "key" ? "main" : "plain"
                        enabled: keyBox.text.trim() !== ""
                        text: qsTr("Save")
                        onClicked: card.saveKey()
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: !!card.info.addressable
                spacing: 6
                Caption { text: qsTr("Address of the server") }
                TextBox {
                    id: addressBox
                    objectName: "address"
                    Layout.fillWidth: true
                    placeholderText: "http://localhost:8080/v1"
                    Accessible.name: qsTr("Address of the server")
                    inputMethodHints: Qt.ImhUrlCharactersOnly
                    onAccepted: card.saveAddress()
                    onActiveFocusChanged: {
                        if (activeFocus)
                            return;
                        card.saveAddress();
                        card.showAddress();
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: !card.mustAgree && !!card.info.byName
                spacing: 6
                Caption { text: qsTr("Name of the model") }
                TextBox {
                    objectName: "modelName"
                    readonly property string model: card.info.model || ""
                    Layout.fillWidth: true
                    placeholderText: qsTr("As the server knows it")
                    Accessible.name: qsTr("Name of the model")
                    inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                    onModelChanged: text = model
                    onAccepted: save()
                    onActiveFocusChanged: if (!activeFocus) save()
                    function save() {
                        const typed = text.trim();
                        if (typed === model)
                            return;
                        card.outcome = null;
                        providers.setModel(card.ai, typed);
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: !card.mustAgree && card.models.length > 0
                spacing: 6
                Caption { text: qsTr("Model") }
                Picker {
                    objectName: "model"
                    Layout.fillWidth: true
                    choices: card.models
                    value: card.info.model || ""
                    placeholder: qsTr("Pick a model")
                    Accessible.name: qsTr("Model") + ", " + text
                    onPicked: id => {
                        card.outcome = null;
                        providers.setModel(card.ai, id);
                    }
                }
                Caption {
                    readonly property var picked: card.models.find(model => model.id === card.info.model)
                    visible: text !== ""
                    text: picked && picked.note || ""
                }
            }

            SettingRow {
                visible: !card.mustAgree && !!card.info.canBeFast
                title: qsTr("Fast mode")
                about: qsTr("Answers come sooner, and your plan is used up 2 to 2.5 times as fast.")
                end: OnOff {
                    objectName: "fast"
                    text: qsTr("Fast mode")
                    checked: !!card.info.fast
                    onToggled: providers.setFast(card.ai, checked)
                }
            }

            Caption {
                objectName: "account"
                visible: !card.mustAgree && !!card.info.account
                text: qsTr("Signed in as %1.").arg(card.info.account || "")
            }

            Sent {
                objectName: "outcome"
                visible: !card.mustAgree && card.outcome !== null
                sign: card.outcome && card.outcome.ok ? "check" : "warning"
                words: card.outcome ? card.outcome.text : ""
            }

            Flow {
                Layout.fillWidth: true
                visible: !card.mustAgree && (card.ready || card.canSignOut || card.canRemoveKey)
                spacing: 8
                PushButton {
                    objectName: "use"
                    visible: card.ready && !card.inUse
                    look: "main"
                    text: qsTr("Use %1").arg(card.info.name)
                    onClicked: card.use()
                }
                PushButton {
                    objectName: "test"
                    visible: card.ready
                    enabled: !card.testing
                    text: card.testing ? qsTr("Testing…") : qsTr("Test it")
                    onClicked: {
                        card.outcome = null;
                        card.testing = true;
                        providers.test(card.ai);
                    }
                }
                PushButton {
                    objectName: "signOut"
                    visible: card.canSignOut
                    look: "quiet"
                    text: qsTr("Sign out")
                    onClicked: {
                        card.outcome = null;
                        providers.signOut(card.ai);
                    }
                }
                PushButton {
                    objectName: "removeKey"
                    visible: card.canRemoveKey
                    look: "quiet"
                    text: qsTr("Remove the key")
                    onClicked: {
                        card.outcome = null;
                        providers.removeKey(card.ai);
                    }
                }
            }
        }
    }
}
