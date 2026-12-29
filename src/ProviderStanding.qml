import QtQuick

// How one AI stands: what is known of it, and what of that is worth a word and
// a sign wherever it is named.
QtObject {
    id: standing

    // Its id, or nothing when there is none. The list and the one in use are
    // asked for once, by the page: each time they are put together anew.
    property string ai
    required property var all
    required property string current

    readonly property var info: all.find(one => one.id === ai) || ({ models: [] })
    readonly property bool inUse: ai !== "" && current === ai
    readonly property bool ready: info.state === "ready"
    // settings.consented() is a question, not a property, so ask it again
    // whenever the settings change.
    property int asked: 0
    readonly property bool agreed: !info.leavesPc || asked >= 0 && settings.consented(ai)
    readonly property Connections watching: Connections {
        target: settings
        function onChanged() { ++standing.asked; }
    }

    // Ready only says that it can be used. What is really known of the chosen model
    // there is this: "saved", "found", "limited", "unsure", "tested" or "failed", as in providers.h.
    readonly property string proof: ready ? info.proof || "saved" : ""
    readonly property bool troubled: proof === "limited" || proof === "unsure"
    // It answered just now, or not long ago. A company may have been tested long before.
    readonly property bool connected: info.kind === "local" && ["found", "tested", "failed"].includes(proof)

    readonly property string word: inUse && !agreed ? words.agree
        : troubled ? words[proof]
        : inUse && ready ? words.used
        : info.state === "checking" ? words.checking
        : ready ? words[proof]
        : info.state === "signin" ? words.signin
        : info.state === "key" ? words.key
        : info.state === "model" ? words.model : words.missing
    readonly property var words: ({
        agree: qsTr("Needs your OK"),
        used: qsTr("In use"),
        checking: qsTr("Looking…"),
        saved: qsTr("Not checked yet"),
        found: qsTr("Model found"),
        tested: qsTr("Tested"),
        failed: qsTr("Didn't pass"),
        limited: qsTr("At its limit"),
        unsure: qsTr("Couldn't check"),
        signin: qsTr("Not signed in"),
        key: qsTr("Needs a key"),
        model: qsTr("Needs a model"),
        missing: qsTr("Not connected")
    })

    // The same in a line of its own, with the day it was tested, or what went wrong. The
    // program's own words are about how it was reached, and may still say it is ready.
    readonly property string known: proof === "tested" ? info.testedOn ? qsTr("Tested on %1").arg(day(info.testedOn)) : qsTr("Tested")
        : proof === "failed" ? info.failedOn ? qsTr("Didn't pass the test on %1").arg(day(info.failedOn)) : qsTr("Didn't pass the test")
        : proof === "found" ? qsTr("Model found, not tested yet")
        : proof === "saved" ? info.kind === "key" ? qsTr("Key saved, not checked yet") : qsTr("Not checked yet")
        : proof === "limited" ? qsTr("Too many requests right now, or the plan is used up")
        : proof !== "unsure" ? ""
        : info.byName ? qsTr("Couldn't be checked: this server doesn't say which models it has")
                      : qsTr("Couldn't be checked: no connection, or no useful answer")

    // The year only when it is another one.
    function day(iso: string): string {
        const [year, month, date] = iso.split("-").map(Number);
        return new Date(year, month - 1, date).toLocaleDateString(Qt.locale(), year === new Date().getFullYear() ? "d MMMM" : "d MMMM yyyy");
    }

    // For the one in use, in a line of its own.
    readonly property string sentence: ai === "" ? qsTr("No AI chosen yet")
        : !agreed ? qsTr("%1 needs your OK").arg(info.name)
        : info.state === "checking" ? qsTr("Looking for %1…").arg(info.name)
        : proof === "limited" ? qsTr("%1 is at its limit").arg(info.name)
        : proof === "unsure" ? qsTr("%1 couldn't be checked").arg(info.name)
        : connected ? qsTr("%1 connected").arg(info.name)
        : ready ? qsTr("%1 in use").arg(info.name) : qsTr("%1 isn't ready").arg(info.name)

    // Drawn before those words: an icon, or a dot for what has an answer.
    readonly property string sign: ai === "" || info.state === "checking" ? ""
        : troubled || (inUse && (!agreed || !ready)) ? "warning" : inUse ? "check" : proofSign
    readonly property string proofSign: troubled || proof === "failed" ? "warning" : proof === "found" || proof === "tested" ? "dot" : ""
}
