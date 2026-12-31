import QtQuick
import QtQuick.Layouts

// One AI, opened: what it still needs, its models, where the pictures go, and
// what is seldom touched folded away under them.
Item {
    id: card

    required property ProviderStanding stands
    property bool open: false
    // It shows more than it did: what is new.
    signal grown(newest: Item)
    // The button that had the keyboard is gone, and there is no other for it.
    signal letGo()
    property Item newest: null

    readonly property var info: stands.info
    readonly property string ai: stands.ai
    readonly property var models: info.models || []
    readonly property string model: info.model || ""
    readonly property string address: info.address || ""
    readonly property bool inUse: stands.inUse
    readonly property bool ready: stands.ready
    // Reading what is sent, before the first use.
    property bool consenting: false
    readonly property bool mustAgree: !stands.agreed && (consenting || inUse)
    // It can't be used as it is, so what mends that isn't folded away.
    readonly property bool lacking: ["missing", "signin", "key", "model"].includes(info.state)
    property bool signing: false
    property bool testing: false
    // Sent, and not in the list yet: leaving the field doesn't send it twice.
    property var sentAddress: null
    // Also what is no use anymore can be taken off this PC.
    readonly property bool canSignOut: ai === "chatgpt" && (ready || !!info.account)
    readonly property bool canRemoveKey: info.hasKey === true || (info.kind === "key" && ready)
    // Few servers of one's own want a key; those that do say so.
    readonly property bool takesKey: info.kind === "key" || ai === "custom" || (!!info.addressable && (info.state === "key" || info.hasKey === true))
    // {ok, text}: how the last sign-in or test went, and for a test of which model.
    property var outcome: null
    // A test that just went wrong says so itself, right under this.
    readonly property string known: stands.proof === "found" && outcome && outcome.model !== undefined ? stands.words.found : stands.known
    // How the chosen model on a server of one's own is asked to work; nothing for the others.
    readonly property var tuning: Object.keys(info.tuning || {}).length > 0 ? info.tuning : null
    // Up to so many models are all in sight. More go in a list to search in.
    readonly property int few: 6
    // Made when it is first looked at, and then as many as there can be, so that
    // no change of the list makes them again and loses the keyboard.
    property bool seen: open

    objectName: "card-" + ai
    implicitHeight: parts.implicitHeight
    visible: open

    onOpenChanged: {
        seen = true;
        consenting = false;
        outcome = null;
        newest = null;
        if (open && elsewhere)
            lookAgain();
        findModels();
    }
    // What was typed may come back tidied up.
    onAddressChanged: {
        sentAddress = null;
        addressBox.text = address;
    }
    onInfoChanged: {
        looking = false;
        showAddress();
    }
    // What was found out is about the model it was.
    onModelChanged: if (outcome && outcome.model !== undefined) outcome = null
    onOutcomeChanged: if (outcome) show(outcomeLine)
    // All of it is there again, and may have pushed what is typed in out of sight.
    onReadyChanged: {
        const typing = [addressBox, keyBox].find(box => box.activeFocus);
        if (ready && typing)
            show(typing);
        findModels();
    }
    onLackingChanged: {
        // What is being typed in stays there when it was right.
        if (!lacking && (addressBox.activeFocus || keyBox.activeFocus))
            fold.open = true;
    }

    // The user signs in to a program such as Codex in a terminal, and nothing tells Omargo
    // about that. So it looks again as soon as they are back here.
    readonly property bool elsewhere: !!info.maker && (info.state === "signin" || info.state === "missing")
    property bool looking: false

    function lookAgain() {
        looking = true;
        providers.refreshOne(ai);
    }

    Connections {
        target: card.Window.window
        function onActiveChanged() {
            // Looking anew throws away what the look before it is about to find.
            if (card.Window.active && card.open && card.elsewhere && !card.looking)
                card.lookAgain();
        }
    }

    // Of a plan that isn't in use Omargo doesn't ask which models it has until the user comes
    // to see, and then they can choose one before they test it. For a key that would open the
    // keyring, which only looking at a card shouldn't do.
    function findModels() {
        if (open && ready && info.kind === "subscription" && models.length === 0 && !info.byName && !looking)
            lookAgain();
    }

    // In sight, once everything has its place.
    function show(item: Item) {
        newest = item;
        placing.restart();
    }

    Timer {
        id: placing
        interval: 40
        onTriggered: if (card.newest && card.newest.visible) card.grown(card.newest)
    }

    // The button is gone, and "Test model" may be in its place. A test can cost something,
    // so neither a second Enter nor the second click of two should land on it.
    function choose() {
        justChosen.start();
        if (!inUse)
            providers.choose(ai);
        letGo();
    }

    Timer {
        id: justChosen
        interval: Application.styleHints.mouseDoubleClickInterval
    }
    MouseArea {
        anchors.fill: parent
        z: 1
        visible: justChosen.running
    }

    function use() {
        if (stands.agreed) {
            choose();
            return;
        }
        consenting = true;
        show(consent);
        consent.ask();
    }

    function agree() {
        consenting = false;
        settings.setConsented(ai, true);
        choose();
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

    function pick(id: string) {
        outcome = null;
        providers.setModel(ai, id);
    }

    // What there is to know about a model, in a few words.
    function about(model: var): string {
        if (!model)
            return "";
        const facts = [];
        if (model.id === card.model)
            facts.push(inUse && ready ? qsTr("In use") : qsTr("Chosen"));
        // Another server may pass requests on to a model somewhere else.
        if (info.kind === "local" && ai !== "custom" && !info.leavesPc && model.fits !== false)
            facts.push(qsTr("Installed"));
        if (model.note)
            facts.push(model.note);
        return facts.join(" · ");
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
            card.outcome = { ok: ok, text: message || (ok ? qsTr("It works.") : qsTr("It didn't work.")), model: card.model };
        }
    }

    // From the line that folds it open to the end, to bring all of it in sight.
    Item {
        id: unfolded
        y: fold.y
        width: parent.width
        height: parts.height - y
    }

    ColumnLayout {
        id: parts
        width: parent.width
        spacing: 0

        ProviderConsent {
            id: consent
            Layout.fillWidth: true
            Layout.topMargin: 4
            Layout.bottomMargin: Room.gap
            visible: card.mustAgree
            info: card.info
            inUse: card.inUse
            onAgreed: card.agree()
            onRefused: {
                card.consenting = false;
                if (useButton.visible)
                    useButton.forceActiveFocus(Qt.TabFocusReason);
                else
                    card.letGo();
            }
        }

        Words {
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line
            Layout.bottomMargin: preview.visible ? 8 : 12
            visible: !card.mustAgree && text !== ""
            text: card.info.about || ""
            color: Look.quiet
            font.pixelSize: Room.helpSize
        }
        RowLayout {
            id: preview
            objectName: "preview"
            Layout.fillWidth: true
            Layout.bottomMargin: 14
            visible: !card.mustAgree && card.info.preview === true
            spacing: 10
            Rectangle {
                Layout.alignment: Qt.AlignTop
                implicitWidth: previewName.implicitWidth + 12
                implicitHeight: previewName.implicitHeight + 4
                radius: Look.smallRadius
                color: "transparent"
                border.width: 1
                border.color: Look.line
                Words {
                    id: previewName
                    anchors.centerIn: parent
                    text: qsTr("Preview")
                    color: Look.quiet
                    font.pixelSize: Room.helpSize - 1
                }
            }
            Words {
                Layout.fillWidth: true
                Layout.maximumWidth: Room.line
                Layout.topMargin: 1
                text: card.stands.proof === "tested" ? qsTr("Apart from your own test nobody could try this for real yet, so something may not work.")
                    : card.info.kind === "local" ? qsTr("Nobody could try this with a real installation yet, so something may not work.")
                                                 : qsTr("Nobody could try this with a real account yet, so something may not work.")
                color: Look.quiet
                font.pixelSize: Room.helpSize
            }
        }

        // What it still needs, in words, and the way there.
        ColumnLayout {
            objectName: "needs"
            Layout.fillWidth: true
            Layout.bottomMargin: 14
            visible: card.info.state === "missing" || (card.lacking && !card.mustAgree)
            spacing: 12
            SignedLine {
                objectName: "status"
                sign: card.info.state === "key" ? "key" : card.info.state === "signin" ? "person" : "warning"
                words: card.info.status || ""
                size: Room.controlSize
                ink: Look.text
            }
            Flow {
                Layout.fillWidth: true
                visible: card.info.state === "missing" || card.info.state === "model"
                spacing: 8
                RoomButton {
                    objectName: "get"
                    look: "main"
                    visible: !!card.info.link
                    text: qsTr("How to get it")
                    onClicked: Qt.openUrlExternally(card.info.link)
                }
                RoomButton {
                    objectName: "lookAgain"
                    text: card.looking ? qsTr("Looking…") : qsTr("Look again")
                    onClicked: card.lookAgain()
                }
            }
        }

        ColumnLayout {
            objectName: "command"
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line * 1.15
            Layout.bottomMargin: 14
            visible: !card.mustAgree && !!card.info.command
            spacing: 6
            Words {
                Layout.fillWidth: true
                text: qsTr("Run this in a terminal:")
                color: Look.quiet
                font.pixelSize: Room.helpSize
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: Math.max(Room.controlHeight, commandText.implicitHeight + 16)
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
                        font.pixelSize: Room.helpSize
                        Accessible.name: text
                    }
                }
                RoomButton {
                    objectName: "copyCommand"
                    sign: "copy"
                    text: qsTr("Copy")
                    onClicked: {
                        commandText.selectAll();
                        commandText.copy();
                        commandText.deselect();
                    }
                }
            }
        }

        RoomButton {
            objectName: "signedIn"
            Layout.bottomMargin: 14
            visible: !card.mustAgree && card.info.state === "signin" && !!card.info.maker
            text: card.looking ? qsTr("Looking…") : qsTr("Look again")
            onClicked: card.lookAgain()
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.bottomMargin: 14
            // A program such as Codex signs in by itself, with the command above.
            visible: !card.mustAgree && card.info.state === "signin" && !card.info.maker
            spacing: 12
            RoomButton {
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
            Words {
                Layout.fillWidth: true
                visible: card.signing
                text: qsTr("Finish in your browser.")
                color: Look.quiet
                font.pixelSize: Room.helpSize
            }
        }

        // Its models: all of them where there are few, otherwise a list to search in,
        // or a name to type where the server doesn't say which it has.
        GridLayout {
            id: rows
            objectName: "models"
            readonly property bool shows: !card.mustAgree && card.models.length > 0 && card.models.length <= card.few
            Layout.fillWidth: true
            Layout.bottomMargin: 14
            visible: shows
            columns: Room.columns
            columnSpacing: 12
            rowSpacing: 8
            uniformCellWidths: true

            // From the one that has the keyboard to the one before it or after it.
            function step(from: int, by: int) {
                repeater.itemAt((from + by + card.models.length) % card.models.length).forceActiveFocus(Qt.TabFocusReason);
            }

            Repeater {
                id: repeater
                model: card.seen ? card.few : 0
                ModelRow {
                    required property int index
                    readonly property var one: card.models[index] || null
                    objectName: one ? "model-" + one.id : ""
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: one !== null
                    text: one ? one.name || one.id : ""
                    about: card.about(one)
                    chosen: one !== null && one.id === card.model
                    used: chosen && card.inUse && card.ready
                    // Tab goes to the chosen one, or to the first as long as there is none.
                    focusPolicy: chosen || (index === 0 && !card.models.some(model => model.id === card.model)) ? Qt.StrongFocus : Qt.ClickFocus
                    onPicked: if (!chosen) card.pick(one.id)
                    onStepped: by => rows.step(index, by)
                }
            }
        }
        SettingRow {
            whole: true
            line: false
            visible: !card.mustAgree && card.models.length > card.few
            title: qsTr("Model")
            about: card.about(card.models.find(model => model.id === card.model))
            end: Picker {
                objectName: "model"
                Layout.fillWidth: true
                choices: card.models
                value: card.model
                placeholder: qsTr("Pick a model")
                Accessible.name: qsTr("Model") + ", " + text
                onPicked: id => card.pick(id)
            }
        }
        SettingRow {
            whole: true
            line: false
            visible: !card.mustAgree && !!card.info.byName
            title: qsTr("Name of the model")
            about: card.about(card.model === "" ? null : { id: card.model, fits: false })
            end: TextBox {
                objectName: "modelName"
                readonly property string model: card.model
                Layout.fillWidth: true
                implicitWidth: 280
                implicitHeight: Room.controlHeight
                font.pixelSize: Room.controlSize
                placeholderText: qsTr("As the server knows it")
                Accessible.name: qsTr("Name of the model")
                inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                onModelChanged: text = model
                onAccepted: save()
                onActiveFocusChanged: if (!activeFocus) save()
                function save() {
                    const typed = text.trim();
                    if (typed !== model)
                        card.pick(typed);
                }
            }
        }

        // Who brought another one wants to know where that is.
        Words {
            objectName: "leftOut"
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line
            Layout.bottomMargin: 14
            visible: !card.mustAgree && text !== ""
            text: (card.info.leftOut || []).join("\n")
            color: Look.quiet
            font.pixelSize: Room.helpSize
            lineHeight: 1.15
        }

        // What is really known of that model, right under it.
        SignedLine {
            objectName: "proof"
            Layout.bottomMargin: 14
            visible: !card.mustAgree && card.ready
            sign: card.stands.proof === "tested" ? "check" : card.stands.proof === "saved" ? "" : card.stands.proofSign
            words: card.known
            ink: card.stands.proof === "tested" ? Look.good : Look.text
            tone: card.stands.proof === "saved" ? Look.quiet : Look.text
        }

        // What to do with it, and beside that where the pictures go.
        GridLayout {
            id: deeds
            readonly property bool beside: buttons.visible && width - buttons.wanted - columnSpacing >= Math.min(where.implicitWidth, 300)
            Layout.fillWidth: true
            visible: !card.mustAgree
            columns: 2
            columnSpacing: 24
            rowSpacing: 12

            SignedLine {
                id: where
                objectName: "where"
                Layout.row: 0
                Layout.column: deeds.beside ? 1 : 0
                Layout.columnSpan: deeds.beside ? 1 : 2
                Layout.maximumWidth: deeds.beside ? Math.ceil(implicitWidth) : -1
                Layout.alignment: deeds.beside ? Qt.AlignRight | Qt.AlignVCenter : Qt.AlignLeft
                readonly property bool away: card.info.leavesPc || decider.mayLook
                sign: away ? "away" : "safe"
                words: !decider.mayLook ? card.info.privacy || ""
                     : card.info.leavesPc ? card.info.privacy + " " + qsTr("For the quick look they go to Google as well.")
                                          : qsTr("For the quick look, pictures of your screen go to Google.")
                ink: away ? Look.text : Look.good
            }
            Flow {
                id: buttons
                readonly property real wanted: Array.from(children).reduce((sum, one) => one.visible ? sum + one.width + spacing : sum, -spacing)
                Layout.row: deeds.beside ? 0 : 1
                Layout.column: 0
                Layout.columnSpan: deeds.beside ? 1 : 2
                Layout.fillWidth: true
                Layout.minimumWidth: deeds.beside ? wanted : 0
                visible: card.ready
                spacing: 8
                RoomButton {
                    id: useButton
                    objectName: "use"
                    visible: card.ready && !card.inUse
                    look: "main"
                    text: qsTr("Use %1").arg(card.info.name)
                    onClicked: card.use()
                }
                RoomButton {
                    id: testButton
                    objectName: "test"
                    visible: card.ready
                    // The model does one thing at a time.
                    enabled: !card.testing && !local.searching && !local.running
                    look: card.inUse ? "main" : "plain"
                    sign: "play"
                    text: card.testing ? qsTr("Testing…") : card.outcome && card.outcome.model !== undefined ? qsTr("Test again") : qsTr("Test model")
                    onClicked: {
                        card.outcome = null;
                        card.testing = true;
                        providers.test(card.ai);
                    }
                }
            }
        }

        // How that went has a place of its own, so that nothing moves for it.
        Item {
            Layout.fillWidth: true
            Layout.topMargin: 10
            implicitHeight: Math.max(untested.visible ? untested.implicitHeight : 0, outcomeLine.visible ? outcomeLine.implicitHeight : 0)
            visible: !card.mustAgree && (card.ready || card.outcome !== null)
            SignedLine {
                id: untested
                objectName: "untested"
                width: parent.width
                visible: card.outcome === null
                sign: ""
                words: card.testing && card.info.tests ? qsTr("Giving %1 a request like yours, in a small made-up window. This can take a minute.").arg(card.info.tests)
                    : card.testing ? qsTr("Showing it a small made-up picture, with a button to press. This can take a minute.")
                    : card.info.kind === "subscription" ? qsTr("Tests %1 with a request like yours in a made-up window, and nothing of yours. It can count towards your plan.").arg(card.info.tests)
                    : card.info.kind === "key" ? qsTr("Tests %1 with two requests like yours in a made-up window, and nothing of yours. You pay for them like any other.").arg(card.info.tests)
                                               : qsTr("A test sends one made-up picture, and nothing of yours.")
                tone: Look.quiet
            }
            SignedLine {
                id: outcomeLine
                objectName: "outcome"
                width: parent.width
                visible: !card.mustAgree && card.outcome !== null
                sign: card.outcome && card.outcome.ok ? "check" : "warning"
                words: card.outcome ? card.outcome.text : ""
                ink: card.outcome && card.outcome.ok ? Look.good : Look.text
            }
        }

        SettingRow {
            Layout.topMargin: Room.gap
            whole: true
            line: true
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

        LocalPerformance {
            id: local
            readonly property bool wanted: card.ready && card.tuning !== null
            Layout.fillWidth: true
            Layout.topMargin: Room.gap
            visible: !card.mustAgree && wanted
            stands: card.stands
            testing: card.testing
            onTuned: card.outcome = null
            onGrown: newest => card.show(newest)
        }

        Fold {
            id: fold
            objectName: "fold"
            Layout.fillWidth: true
            Layout.topMargin: card.info.canBeFast || local.visible ? 0 : Room.gap
            // Also while it is looked up, for what is typed in there is what it is looked up with.
            visible: !card.mustAgree && !card.lacking
            sign: "sliders"
            line: true
            text: qsTr("Connection")
            onClicked: {
                open = !open;
                if (open)
                    card.show(unfolded);
            }
        }

        GridLayout {
            id: connection
            objectName: "connection"
            readonly property bool shows: card.lacking || (fold.visible && fold.open)
            Layout.fillWidth: true
            Layout.topMargin: card.lacking || card.mustAgree ? Room.gap : 0
            visible: shows || (card.mustAgree && !!card.info.addressable)
            // Beside each other in a wide window, unless there is only one.
            readonly property bool alone: [addressRow, keyRow, accountRow, statusRow].filter(row => row.visible).length < 2
            columns: Room.columns
            columnSpacing: Room.columnGap
            rowSpacing: 0
            uniformCellWidths: true

            // Before the yes, only what it takes to correct a slip in the address.
            SettingRow {
                id: addressRow
                whole: connection.alone
                line: true
                visible: !!card.info.addressable
                title: qsTr("Address of the server")
                about: card.mustAgree ? qsTr("If this isn't the right one, correct it before you say yes.") : ""
                end: TextBox {
                    id: addressBox
                    objectName: "address"
                    Layout.fillWidth: true
                    implicitWidth: Room.pick(420, 320, 280, 240)
                    implicitHeight: Room.controlHeight
                    font.pixelSize: Room.controlSize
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
            SettingRow {
                id: keyRow
                whole: connection.alone
                line: true
                visible: !card.mustAgree && card.takesKey
                title: qsTr("API key")
                about: card.info.addressable && !card.info.hasKey && card.info.state !== "key" ? qsTr("A key, if this server wants one. It is kept in this PC's keyring.")
                    : ["key", "signin"].includes(card.info.state) ? qsTr("Your key. It is kept in this PC's keyring.")
                                                                  : qsTr("Your key is in this PC's keyring. Type another one to replace it.")
                end: [
                    TextBox {
                        id: keyBox
                        objectName: "key"
                        Layout.fillWidth: true
                        implicitWidth: Room.pick(320, 240, 200, 160)
                        implicitHeight: Room.controlHeight
                        font.pixelSize: Room.controlSize
                        echoMode: TextInput.Password
                        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                        placeholderText: qsTr("API key")
                        onAccepted: card.saveKey()
                    },
                    RoomButton {
                        objectName: "saveKey"
                        look: card.info.state === "key" ? "main" : "plain"
                        enabled: keyBox.text.trim() !== ""
                        text: qsTr("Save")
                        onClicked: {
                            // It can't be pressed again until there is another key.
                            if (visualFocus)
                                keyBox.forceActiveFocus(Qt.TabFocusReason);
                            card.saveKey();
                        }
                    }
                ]
                RoomButton {
                    objectName: "removeKey"
                    visible: card.canRemoveKey
                    text: qsTr("Remove the key")
                    onClicked: {
                        card.outcome = null;
                        if (visualFocus)
                            card.letGo();
                        providers.removeKey(card.ai);
                    }
                }
            }
            SettingRow {
                id: accountRow
                objectName: "account"
                whole: connection.alone
                line: true
                visible: !card.mustAgree && (card.canSignOut || !!card.info.account)
                title: qsTr("Account")
                about: card.info.account ? qsTr("Signed in as %1.").arg(card.info.account) : ""
                end: RoomButton {
                    objectName: "signOut"
                    visible: card.canSignOut
                    text: qsTr("Sign out")
                    onClicked: {
                        card.outcome = null;
                        if (visualFocus)
                            card.letGo();
                        providers.signOut(card.ai);
                    }
                }
            }
            // With a plan, whose that is. Of the others the program only says that they are ready, so here is what that is worth.
            SettingRow {
                id: statusRow
                whole: connection.alone
                line: true
                visible: fold.visible
                title: qsTr("Status")
                about: (card.info.kind === "subscription" && card.stands.proof !== "limited") || !card.ready ? card.info.status || "" : card.known
                end: RoomButton {
                    objectName: "refresh"
                    sign: "refresh"
                    text: qsTr("Look again")
                    onClicked: providers.refreshOne(card.ai)
                }
            }
        }
    }
}
