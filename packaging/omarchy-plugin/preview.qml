import QtQuick
import QtQuick.Shapes
import Quickshell
import qs.Commons as Commons
import qs.Ui

ShellRoot {
  id: demo
  property int frame: 0
  property var widget
  property var button
  readonly property real t: frame / 20
  readonly property bool mute: t >= 3.2 && t < 5.55
  readonly property bool listen: t >= 1.25 && t < 7.25
  readonly property real click: t < 5 ? t - 1.25 : t - 7.25
  function smooth(u) {
    u = Math.max(0, Math.min(1, u));
    return u * u * (3 - 2 * u);
  }
  readonly property real approach: smooth((t - .35) / .8) - smooth((t - 1.4) / .65) + smooth((t - 6.2) / .94) - smooth((t - 7.41) / .70)
  readonly property string caption: !listen ? "Click to talk" : t < 2.05 ? "Listening…" : t < 4.12 ? "“Mute audio”" : t < 6.18 ? "“Unmute audio”" : "Click to stop listening"

  PluginBarApi {
    id: hostBar
    pluginId: "omargo.status"
    moduleName: "omargo.status"
    barSize: 26
    fontFamily: "JetBrainsMono Nerd Font"
    foreground: "#c0caf5"
    barForeground: "#eff2ff"
    background: "#161925"
    urgent: "#f7768e"
    _registerClickTarget: function (b) {
      demo.button = b;
    }
  }
  FloatingWindow {
    implicitWidth: 960
    implicitHeight: 540
    color: "#161926"
    Rectangle {
      id: art
      anchors.centerIn: parent
      width: 960
      height: 540
      color: "#101222"
      Canvas {
        anchors.fill: parent
        onPaint: {
          const c = getContext("2d");
          let v = 92;
          function rand() {
            v = (v * 16807) % 2147483647;
            return v / 2147483647;
          }
          const sky = c.createLinearGradient(0, 0, 0, 480);
          const colors = ["#0d1122", "#151937", "#232755", "#373579", "#695396", "#d08baa", "#f5b88b"];
          const offsets = [0, .23, .5, .72, .84, .945, 1];
          for (let i = 0; i < colors.length; i++)
            sky.addColorStop(offsets[i], colors[i]);
          c.fillStyle = sky;
          c.fillRect(0, 0, width, height);
          for (let i = 0; i < 195; i++) {
            const x = Math.floor(rand() * width), y = Math.floor(rand() * 375);
            let s = rand() > .88 ? 2 : 1;
            c.globalAlpha = rand() * .63 + .18;
            c.fillStyle = rand() < .77 ? "#dceaff" : "#c3abfa";
            c.fillRect(x, y, s, s);
            if (i % 24 === 0) {
              c.fillRect(x - 2, y, 6, 1);
              c.fillRect(x, y - 2, 1, 6);
            }
          }
          c.globalAlpha = 1;
          // A waning moon above the pines.
          c.fillStyle = "#ffdab8";
          c.beginPath();
          c.arc(770, 105, 24, 0, Math.PI * 2);
          c.fill();
          c.fillStyle = sky;
          c.beginPath();
          c.arc(778, 97, 23.5, 0, Math.PI * 2);
          c.fill();
          // Distance haze, crags and pines. Anchor the skyline on whole pixels.
          function ridge(line, col, rough, pines) {
            const heights = [];
            const step = width / (line.length - 1);
            for (let x = 0; x < width; x += 2) {
              const i = Math.floor(x / step);
              let terrain = line[i] + (line[i + 1] - line[i]) * (x / step - i);
              for (let j = 1; j <= 6; j++)
                terrain += Math.sin(x * .035 * j * j + .006 * line[i] * j) * rough / j;
              heights.push(Math.floor(terrain + (rand() - .5) * rough * .5));
            }
            c.fillStyle = col;
            for (let i = 0; i < heights.length; i++) {
              const x = i * 2, y = heights[i];
              c.fillRect(x, y, 2, 540 - y);
              if (pines && rand() < .34) {
                let h = Math.floor((.2 + .8 * rand()) * pines) * (Math.abs(x - 480) / 520 + .19);
                c.fillRect(x - 1, y - h, 2, h + 5);
                for (let j = 2; j < h; j += 2) {
                  const half = Math.floor(j * .20 * (.5 + rand() * .55));
                  c.fillRect(x - half, y - h + j, half * 2, 2);
                }
              }
            }
          }
          ridge([338, 378, 353, 404, 379, 424, 415, 440, 428, 451, 416, 390, 406, 363, 372, 349, 302], "#6c589b", 6, 0);
          ridge([320, 381, 372, 390, 417, 459, 469, 482, 449, 419, 439, 396, 364], "#474280", 7, 0);
          ridge([370, 406, 422, 451, 477, 493, 474, 455, 443, 407, 370], "#302f64", 5, 15);
          ridge([389, 440, 463, 485, 509, 515, 507, 490, 470, 455, 407], "#20204a", 4, 35);
          ridge([415, 459, 500, 518, 545, 570, 529, 506, 472, 429], "#12162f", 3, 74);
          ridge([461, 516, 561, 575, 560, 524, 468], "#0b1021", 3, 100);
        }
      }
      Row {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 74
        height: 74
        spacing: 15
        Image {
          anchors.verticalCenter: parent.verticalCenter
          source: Quickshell.env("LOGO")
          sourceSize: Qt.size(76, 76)
          width: 76
          height: 76
        }
        Text {
          anchors.verticalCenter: parent.verticalCenter
          text: "Omargo"
          font.family: "Adwaita Sans"
          font.weight: 700
          font.pixelSize: 64
          font.letterSpacing: -2.2
          color: "#f2f4ff"
        }
      }
      Rectangle {
        x: 60
        y: 194
        width: 840
        height: 106
        radius: 15
        color: "#5c0b0921"
      }
      Rectangle {
        id: strip
        x: 60
        y: 185
        width: 840
        height: 106
        radius: 15
        color: "#141726"
        border.width: 2
        border.color: "#646998"
        Row {
          x: 36
          anchors.verticalCenter: parent.verticalCenter
          spacing: 31
          Repeater {
            model: ["1", "2", "3"]
            Text {
              required property int index
              required property string modelData
              font.family: "JetBrainsMono Nerd Font"
              font.pixelSize: 33
              font.bold: index === 0
              text: modelData
              color: index === 0 ? "#95bcff" : "#8892bb"
              Rectangle {
                visible: index === 0
                height: 4
                width: 23
                radius: 2
                y: parent.height + 1
                color: "#95bcff"
                anchors.horizontalCenter: parent.horizontalCenter
              }
            }
          }
        }
        Rectangle {
          x: 194
          y: 31
          width: 2
          height: 44
          color: "#333956"
        }
        Text {
          x: 226
          anchors.verticalCenter: parent.verticalCenter
          text: "10:42"
          color: "#d0d5f3"
          font.family: "JetBrainsMono Nerd Font"
          font.pixelSize: 35
        }
        Item {
          id: slot
          anchors.centerIn: parent
          width: 21
          height: 26
          scale: 4.5
        }
        Row {
          anchors.verticalCenter: parent.verticalCenter
          x: 504
          spacing: 16
          Repeater {
            model: ["\u{F05A9}", "\u{F057E}", "\u{F0082}", "\u{F0425}"]
            Text {
              required property int index
              required property string modelData
              width: 63
              height: 66
              verticalAlignment: Text.AlignVCenter
              horizontalAlignment: Text.AlignHCenter
              font.family: "JetBrainsMono Nerd Font"
              font.pixelSize: 41
              text: index === 1 && demo.mute ? "\u{F0581}" : modelData
              color: index === 1 && demo.mute ? "#f7768e" : "#c0cae8"
            }
          }
        }
        Rectangle {
          anchors.centerIn: parent
          visible: demo.click >= 0 && demo.click < .5
          width: 62 + 78 * demo.smooth(demo.click / .5)
          height: width
          radius: width / 2
          border.width: 3
          border.color: "#a3ccff"
          color: "transparent"
          opacity: 1 - demo.smooth(demo.click / .5)
        }
      }
      Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 323
        text: demo.caption
        font.family: "Adwaita Sans"
        font.pixelSize: 38
        font.weight: 600
        color: "#f8f6ff"
        style: Text.Raised
        styleColor: "#4c356e"
      }
      // Small desktop pointer follows an arc into and out of the selected slot.
      Shape {
        x: 488 + (1 - demo.approach) * 105
        y: 250 + 91 * (1 - demo.approach) - 18 * Math.sin(Math.PI * demo.approach)
        width: 42
        height: 55
        opacity: Math.min(1, demo.approach * 2.7)
        ShapePath {
          strokeColor: "#0b0c18"
          strokeWidth: 3
          joinStyle: ShapePath.RoundJoin
          fillColor: "#f8fbff"
          PathSvg {
            path: "M 1 1 L 7 46 L 17 35 L 26 52 L 34 48 L 25 31 L 40 30 Z"
          }
        }
      }
    }
  }
  function render() {
    let f = demo.frame;
    let t = f / 20;
    let speaking = (t > 2 && t < 3.12) || (t > 4.18 && t < 5.45);
    let level = .55 + .23 * Math.sin(t * 23) + .22 * Math.cos(t * 10);
    demo.widget.take(JSON.stringify({
      state: demo.listen ? "listening" : "hidden",
      listening: demo.listen,
      speaking: speaking,
      level: level
    }));
    demo.button.heldButtons = demo.click >= -.05 && demo.click <= .10 ? Qt.LeftButton : Qt.NoButton;
    wait.start();
  }
  Timer {
    id: wait
    interval: 40
    onTriggered: art.grabToImage(function (result) {
      let path = Quickshell.env("FRAMES") + "/" + ("000" + demo.frame).slice(-3) + ".png";
      if (!result.saveToFile(path)) {
        console.error("Could not save frame " + path);
        Qt.quit();
        return;
      }
      demo.frame++;
      if (demo.frame >= 170)
        Qt.quit();
      else
        demo.render();
    })
  }
  Timer {
    interval: 250
    running: true
    onTriggered: {
      Commons.Color.accent = "#83bdff";
      const c = Qt.createComponent(Quickshell.env("WIDGET"));
      if (c.status !== Component.Ready) {
        console.error(c.errorString());
        Qt.quit();
        return;
      }
      demo.widget = c.createObject(slot, {
        bar: hostBar,
        height: 26,
        width: 21,
        moduleName: "omargo.status"
      });
      initDelay.start();
    }
  }
  Timer {
    id: initDelay
    interval: 200
    onTriggered: demo.render()
  }
}
