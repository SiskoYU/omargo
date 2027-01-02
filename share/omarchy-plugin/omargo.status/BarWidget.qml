import QtQuick
import QtQuick.Shapes
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// Omargo in the bar. It stays connected to the Omargo that runs, which sends a
// line for every change, so nothing here has to ask how things are.
//   bars in a ring     it doesn't listen: Omargo's own logo
//   five bars          it listens; they move along with a voice, unless it only
//                      reacts to its name
//   bars in a wave     it is thinking or talking
//   the ring in color  it is at work with the keyboard and the mouse
// With a dot under it at the side, it listens while it shows something else than bars.
// Click: listen or not. Right-click: type something. Middle-click: stop.
BarWidget {
  id: root
  moduleName: "omargo.status"

  property string socket: (Quickshell.env("XDG_RUNTIME_DIR") || "/nonexistent") + "/omargo.sock"
  property bool running: false
  property bool missing: false
  property bool listening: false
  property bool speaking: false
  property bool talking: false
  property real level: 0
  property string mood: "hidden"
  property string obstacle: ""
  // It goes only by what begins with its name.
  property bool nameFirst: false
  // Omargo keeps a log of everything, which the user should be able to see.
  property bool debugging: false

  // Whether anybody can see it. When not, Omargo shows itself that it listens.
  // Older Omarchy bars do not provide these properties on BarWidget.
  property bool inTraySection: false
  property bool underFullscreen: false
  readonly property bool acceptsUnderFullscreen: true
  readonly property bool inSight: !inTraySection && !underFullscreen && !(bar && bar.barHidden === true)
  onInSightChanged: tellInSight()
  function tellInSight() {
    if (!link.connected) return
    link.write(inSight ? "{\"command\":\"seen\"}\n" : "{\"command\":\"unseen\"}\n")
    link.flush()
  }

  readonly property bool working: mood === "thinking" || mood === "acting"
  readonly property bool wantsYou: mood === "confirming" || mood === "problem" || mood === "paused"
  readonly property bool deaf: listening && obstacle !== ""
  readonly property bool aloof: listening && nameFirst && !deaf
  // Which of these is drawn, and what it is about. The ring keeps the logo from
  // looking like the bars of a microphone that is open.
  readonly property bool bars: running && !wantsYou && mood !== "acting" && (listening || talking || mood === "thinking" || mood === "listening")
  readonly property bool ring: !bars && !wantsYou
  readonly property string about: !running ? (missing ? "missing" : "absent")
    : mood === "paused" ? (listening ? "pausedHearing" : "paused")
    : mood === "confirming" || mood === "problem" ? mood
    : talking ? "talking"
    : working ? mood
    : deaf ? (obstacle === "taken" || obstacle === "gone" ? obstacle : "muted")
    : aloof ? "named"
    : speaking ? "speaking"
    : listening || mood === "listening" ? "hearing" : "off"
  // What its three buttons do now.
  readonly property string buttons: !running ? (missing ? "buttonsMissing" : "buttonsAbsent")
    : listening ? "buttonsHearing" : "buttons"

  function take(line) {
    if (line.length > link.maxLine) return
    var now = null
    try { now = JSON.parse(line) } catch (e) { return }
    if (!now || typeof now.state !== "string") return
    root.mood = now.state
    root.listening = now.listening === true
    root.speaking = now.speaking === true
    root.talking = now.talking === true
    root.obstacle = typeof now.obstacle === "string" ? now.obstacle : ""
    root.nameFirst = now.nameFirst === true
    root.debugging = now.debug === true
    root.level = typeof now.level === "number" ? Math.max(0, Math.min(1, now.level)) : 0
    root.missing = false
    root.running = true
  }
  function gone() {
    root.running = root.listening = root.speaking = root.talking = root.nameFirst = root.debugging = false
    root.mood = "hidden"
    root.obstacle = ""
    root.level = 0
  }
  function tell(command) {
    // A newer click, including Stop, supersedes an unfinished lookup.
    locate.pending = ""
    if (link.connected && root.running) {
      link.write(JSON.stringify({ command: command }) + "\n")
      link.flush()
    } else if (command !== "stop") {
      locate.pending = command
      locate.running = true
    }
  }

  // An app installed after the widget should work on the very next click.
  // The check itself never launches the app or opens the browser.
  Process {
    id: locate
    property string pending: ""
    command: ["sh", "-c", "PATH=\"$PATH:$HOME/.local/bin\"; command -v omargo >/dev/null"]
    Component.onCompleted: running = true
    onExited: function(code) {
      const wasMissing = root.missing
      root.missing = !root.running && code !== 0
      // Check occasionally for an app started outside the widget, even if it
      // was installed after the bar loaded. A click always checks right away.
      if (root.missing) retry.interval = 60000
      else if (wasMissing) retry.interval = 1000
      const action = pending
      pending = ""
      if (!action) return
      if (root.running && link.connected) {
        root.tell(action)
      } else if (root.missing) {
        Qt.openUrlExternally("https://github.com/SiskoYU/omargo#install")
      } else if (root.bar) {
        root.bar.run(action === "listen"
          ? "PATH=\"$PATH:$HOME/.local/bin\"; exec omargo listen"
          : "PATH=\"$PATH:$HOME/.local/bin\"; exec omargo")
        retry.interval = 1000
      }
    }
  }

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  // Only run these while receiving data. A trickle of bytes must not keep
  // an unfinished status alive indefinitely.
  Timer { id: windowTimer; interval: 1000 }
  Timer { id: lineTimer; interval: 2000; onTriggered: link.dropStream() }
  Socket {
    id: link
    path: root.socket
    connected: true
    // The usual newline parser buffers until LF, before QML sees anything.
    // An empty marker gives us each read immediately, including partial lines.
    parser: SplitParser {
      splitMarker: ""
      onRead: chunk => link.receive(chunk)
    }
    readonly property int maxLine: 1024
    property string partial: ""
    property int linesLeft: 0
    property int readsLeft: 0
    property int charsLeft: 0
    property bool rejected: false

    function dropStream() {
      rejected = true
      partial = ""
      lineTimer.stop()
      root.gone()
      connected = false
    }

    function receive(chunk) {
      if (rejected || !connected || !chunk.length) return
      // Voice levels normally change at most 25 times/s, about 140 ASCII
      // characters each. Charge malformed and empty lines to the same budget.
      if (!windowTimer.running) {
        linesLeft = 100
        readsLeft = 512
        charsLeft = 32768
        windowTimer.start()
      }
      if (--readsLeft < 0 || chunk.length > charsLeft) return dropStream()
      charsLeft -= chunk.length
      let start = 0
      while (start < chunk.length) {
        const lf = chunk.indexOf("\n", start)
        const end = lf < 0 ? chunk.length : lf
        if (partial.length + end - start > maxLine) return dropStream()
        if (lf < 0) {
          if (!partial.length) lineTimer.start()
          partial += chunk.slice(start)
          return
        }
        if (--linesLeft < 0) return dropStream()
        lineTimer.stop()
        root.take(partial + chunk.slice(start, lf))
        partial = ""
        start = lf + 1
      }
    }
    onConnectionStateChanged: {
      partial = ""
      lineTimer.stop()
      windowTimer.stop()
      if (connected) {
        rejected = false
        write("{\"command\":\"watch\"}\n")
        flush()
        retry.interval = 3000
        if (!root.inSight) root.tellInSight()
      } else {
        root.gone()
      }
    }
  }
  // Omargo may be started later. Nothing tells of that, so it tries, soon at
  // first and in the end once a minute.
  Timer {
    id: retry
    interval: 3000
    running: !link.connected
    repeat: true
    onTriggered: {
      link.connected = true
      interval = Math.min(60000, interval * 1.5)
    }
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight
  // Keep the dots with the glyph even on a wide vertical bar.
  readonly property real dotInset: Math.max(0, Math.round(((root.vertical ? root.barSize : width) - Style.bar.iconSize) / 2) - 3)

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    // The ring and the bars are drawn below.
    text: !root.wantsYou ? " " : root.mood === "paused" ? "\u{F03E4}" : root.mood === "problem" ? "\u{F0028}" : "\u{F02D7}"
    slotSize: Style.bar.statusSlot
    keepSpace: true
    active: root.wantsYou
    activeColor: root.mood === "paused" ? Commons.Color.accent : (root.bar ? root.bar.urgent : Commons.Color.urgent)
    tooltipText: strings.t(root.about) + "\n" + strings.t(root.buttons) + (root.debugging ? "\n" + strings.t("debugging") : "")
    onTooltipHoveredChanged: if (tooltipHovered && !root.running) locate.running = true
    onPressed: function(which) {
      if (which === Qt.RightButton) root.tell("toggle")
      else if (which === Qt.MiddleButton) root.tell("stop")
      else root.tell("listen")
    }
  }

  Rectangle {
    z: 1
    visible: root.debugging || (!root.running && root.missing)
    anchors.right: parent.right
    anchors.top: parent.verticalCenter
    anchors.topMargin: -Math.round(Style.bar.iconSize / 2) - 1
    anchors.rightMargin: root.dotInset
    width: Math.max(4, Math.round(Style.bar.iconSize / 3))
    height: width
    radius: width / 2
    color: root.debugging ? (root.bar ? root.bar.urgent : Commons.Color.urgent) : Commons.Color.accent
  }

  // The microphone is open, which has to be seen also while there are no bars to tell it.
  Rectangle {
    z: 1
    visible: root.running && root.listening && !root.bars
    anchors.right: parent.right
    anchors.bottom: parent.verticalCenter
    anchors.bottomMargin: -Math.round(Style.bar.iconSize / 2) - 1
    anchors.rightMargin: root.dotInset
    width: Math.max(4, Math.round(Style.bar.iconSize / 3))
    height: width
    radius: width / 2
    opacity: root.deaf ? 0.45 : root.aloof ? 0.7 : 1
    color: Commons.Color.accent
  }

  // Omargo's logo, as simple as it is in share/omargo-small.svg.
  Item {
    id: logo
    anchors.centerIn: parent
    // As wide as the five bars are together, so nothing jumps.
    width: wave.width
    height: width
    visible: root.ring
    opacity: root.running ? breath : 0.45
    scale: button.pressScale

    readonly property color ink: root.mood === "acting" ? Commons.Color.accent : root.bar ? root.bar.barForeground : Commons.Color.foreground
    readonly property real line: Math.max(1.5, width / 9)

    // At work, it breathes.
    property real breath: 1
    SequentialAnimation {
      running: root.mood === "acting" && Style.duration(1) > 0
      loops: Animation.Infinite
      onStopped: logo.breath = 1
      NumberAnimation { target: logo; property: "breath"; to: 0.45; duration: Style.duration(600); easing.type: Easing.InOutSine }
      NumberAnimation { target: logo; property: "breath"; to: 1; duration: Style.duration(600); easing.type: Easing.InOutSine }
    }

    Shape {
      anchors.fill: parent
      preferredRendererType: Shape.CurveRenderer
      ShapePath {
        strokeColor: logo.ink
        strokeWidth: logo.line
        fillColor: "transparent"
        capStyle: ShapePath.FlatCap
        PathAngleArc {
          centerX: logo.width / 2; centerY: centerX
          radiusX: (logo.width - logo.line) / 2; radiusY: radiusX
          // Further open for the dot of the microphone, which has the same color.
          startAngle: 90; sweepAngle: root.listening ? 270 : 314
        }
      }
    }
    Row {
      anchors.centerIn: parent
      height: parent.height
      spacing: wave.spacing
      Repeater {
        model: [0.25, 0.5, 0.25]
        Rectangle {
          required property real modelData
          anchors.verticalCenter: parent.verticalCenter
          width: Math.max(2, Math.round(Style.bar.iconSize / 7))
          height: Math.max(width, Math.round(logo.height * modelData / 2) * 2)
          radius: width / 2
          color: logo.ink
        }
      }
    }
  }

  Row {
    id: wave
    anchors.centerIn: parent
    height: Style.bar.iconSize
    spacing: Math.max(1, Math.round(Style.bar.iconSize / 12))
    visible: root.bars
    opacity: root.deaf ? 0.45 : root.aloof ? 0.7 : 1
    scale: button.pressScale

    // Goes from 0 to 1 for one wave from the first bar to the last.
    property real phase: 0
    readonly property bool busy: root.mood === "thinking" || root.talking
    readonly property bool moves: root.bars && !root.deaf && !(root.aloof && !busy) && Style.duration(1) > 0
    // Without animations, being at work is all bars as high as each other.
    readonly property bool still: busy && Style.duration(1) === 0

    // Thinking or talking, one wave follows the other. Listening to a quiet
    // room, there is one every few seconds: enough to see that it is awake,
    // and nothing to draw in between.
    SequentialAnimation {
      running: wave.moves && !root.speaking
      loops: Animation.Infinite
      onStopped: wave.phase = 0
      NumberAnimation { target: wave; property: "phase"; from: 0; to: 1; duration: Style.duration(wave.busy ? 1000 : 1400) }
      PauseAnimation { duration: Style.duration(wave.busy ? 0 : 2200) }
    }

    Repeater {
      model: 5

      Rectangle {
        required property int index
        // How far this bar is from where the wave is now.
        readonly property real distance: Math.abs(wave.phase * 8 - 2 - index)
        readonly property real swell: wave.phase > 0 && distance < 2 ? (1 + Math.cos(Math.PI * distance / 2)) / 2 : 0
        // At rest it is a voice drawn small: the middle is the highest.
        readonly property real rest: wave.still ? 0.7 : [0.22, 0.4, 0.55, 0.4, 0.22][index]
        readonly property real heard: [0.5, 0.8, 1, 0.75, 0.45][index] * (0.35 + root.level * 0.65)

        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(2, Math.round(Style.bar.iconSize / 7))
        height: Math.max(width, Style.bar.iconSize * (root.speaking && !root.aloof ? heard : Math.min(1, rest + swell * (wave.busy ? 0.6 : 0.4))))
        radius: width / 2
        color: root.deaf ? (root.bar ? root.bar.barForeground : Commons.Color.foreground) : Commons.Color.accent

        Behavior on height {
          enabled: root.speaking && !root.aloof
          NumberAnimation { duration: Style.duration(90); easing.type: Easing.OutCubic }
        }
      }
    }
  }
}
