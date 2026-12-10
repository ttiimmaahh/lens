import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// Lens in the bar: a camera that lights up while any camera is in use, and a
// card for the default camera and compatibility mode. It follows `lens watch`,
// which prints a line only when something changes, so an idle bar runs no
// timers and polls nothing. Anything bigger opens the Lens window.
BarWidget {
  id: root
  moduleName: "ttiimmaahh.lens"

  readonly property bool previewMode: moduleName === "preview"
  // The last line from `lens watch`, as text, or already parsed when
  // `omarchy agent look plugin --set statusJson=…` shows the widget in a
  // state without the cameras.
  property var statusJson: ""
  readonly property var status: {
    if (statusJson && typeof statusJson === "object") return statusJson
    try {
      return statusJson ? JSON.parse(statusJson) : null
    } catch (error) {
      return null
    }
  }
  // At most a handful of cameras; a status from elsewhere can't flood the card.
  readonly property var cameras: status && Array.isArray(status.cameras) ? status.cameras.slice(0, 8) : []
  readonly property bool anyInUse: !!status && status.anyInUse === true
  readonly property string version: status && typeof status.version === "string" ? status.version : ""
  readonly property var users: {
    var names = []
    for (var i = 0; i < cameras.length; i++) {
      var list = Array.isArray(cameras[i].users) ? cameras[i].users : []
      for (var j = 0; j < list.length; j++) {
        var name = String(list[j]).slice(0, 48)
        if (names.indexOf(name) < 0) names.push(name)
      }
    }
    return names
  }
  property bool lensMissing: false

  property bool popupOpen: false
  property bool working: false
  property string failure: ""

  function close() { popupOpen = false }

  // A camera's frame rate as people write it: "30", "59.94".
  function rate(fps) {
    var value = Number(fps) || 0
    return Commons.I18n.formatNumber(value, Math.abs(value - Math.round(value)) < 0.005 ? 0 : 2)
  }

  function cameraLine(cam) {
    if (!cam.connected) return strings.t("camera.notConnected")
    var parts = []
    if (cam.format && cam.format.width)
      parts.push(Commons.I18n.formatNumber(cam.format.height, 0) + "p · " + rate(cam.format.fps) + " fps")
    if (cam.inUse && Array.isArray(cam.users))
      parts.push(strings.t("camera.usedBy").arg(cam.users.slice(0, 4).join(", ")))
    return parts.join(" · ")
  }

  function compatLine(cam) {
    var relay = cam.relay || {}
    if (relay.state === "running" || relay.state === "starting")
      return strings.t("compat.running").arg(String(relay.name || "").slice(0, 40)).arg(rate(relay.fps))
    if (relay.state === "paused") return strings.t("compat.paused")
    if (relay.state === "waiting") return strings.t("compat.waiting")
    if (cam.needsCompatibility && cam.format) return strings.t("camera.needsCompatibility").arg(rate(cam.format.fps))
    return strings.t("compat.off")
  }

  // Runs a `lens` command; the watch reports the result. The arguments are
  // an array, never a shell line, since a camera id came from outside.
  function lens(args) {
    if (working || previewMode) return
    failure = ""
    working = true
    actionProc.command = ["lens"].concat(args)
    actionProc.running = true
  }

  function openApp() {
    close()
    if (!previewMode) Quickshell.execDetached(["lens", "open"])
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  Process {
    id: watchProc
    running: !root.previewMode
    command: ["lens", "watch"]
    stdout: SplitParser {
      onRead: function(line) {
        // A line is a whole status; one bigger than this isn't from Lens.
        var text = String(line || "")
        if (text.length > 0 && text.length < 65536) {
          root.statusJson = text
          root.lensMissing = false
        }
      }
    }
    onExited: function(code) {
      // Not installed, or it stopped: try again in a while, and say so meanwhile.
      if (code === 127) root.lensMissing = true
      if (!root.previewMode) retryTimer.restart()
    }
  }

  Timer {
    id: retryTimer
    interval: 10000
    onTriggered: watchProc.running = true
  }

  Process {
    id: actionProc
    stderr: StdioCollector { id: actionErrors }
    onExited: function(code) {
      root.working = false
      var message = String(actionErrors.text || "").trim().replace(/^lens: /, "").slice(0, 200)
      root.failure = code === 0 || message === "Cancelled" ? "" : (message || String(code))
    }
  }

  Connections {
    target: root.bar
    ignoreUnknownSignals: true
    function onActivePopoutChanged() {
      if (root.popupOpen && root.bar && root.bar.activePopout !== root) root.popupOpen = false
    }
  }

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.cameras.length === 0 && root.status ? "󱜷" : "󰖠"
    active: root.anyInUse
    tooltipText: root.lensMissing ? strings.t("tooltip.missing")
                 : root.anyInUse ? strings.t("tooltip.inUse").arg(root.users.join(", "))
                 : strings.t("tooltip.idle")
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton || mouseButton === Qt.MiddleButton) root.openApp()
      else root.popupOpen = !root.popupOpen
    }
  }

  PopupCard {
    id: card
    anchorItem: button
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: card.fittedContentWidth(Style.space(340))
    contentHeight: card.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(12)

      PanelHero {
        width: parent.width
        title: strings.t("title")
        meta: root.cameras.length === 0 ? strings.t("meta.none")
              : root.anyInUse ? strings.t("meta.inUse").arg(root.users.join(", "))
              : strings.t("meta.idle")
        foreground: Commons.Color.popups.text
        iconComponent: Component {
          Text {
            textFormat: Text.PlainText
            text: "󰖠"
            color: root.anyInUse ? Commons.Color.accent : Commons.Color.popups.text
            font.family: Style.font.family
            font.pixelSize: Style.font.display
          }
        }
        trailingControl: Component {
          PanelActionButton {
            iconText: "󰏌"
            tooltipText: root.version ? strings.t("openVersion").arg(root.version) : strings.t("open")
            foreground: Commons.Color.popups.text
            bordered: true
            onClicked: root.openApp()
          }
        }
      }

      Repeater {
        model: root.cameras

        Column {
          id: cameraBlock
          required property var modelData
          readonly property var relay: modelData.relay || {}
          readonly property bool showCompat: !!modelData.needsCompatibility || (relay.state && relay.state !== "off")
          width: column.width
          spacing: Style.space(6)

          PanelSeparator { foreground: Commons.Color.popups.text }

          // The camera: a dot when it's in use, its name, and whether it's the default.
          Item {
            width: parent.width
            height: Math.max(nameText.implicitHeight, defaultButton.implicitHeight)

            Rectangle {
              id: dot
              anchors.left: parent.left
              anchors.verticalCenter: parent.verticalCenter
              width: Style.space(8)
              height: width
              radius: width / 2
              color: cameraBlock.modelData.inUse ? Commons.Color.accent : "transparent"
              border.width: cameraBlock.modelData.inUse ? 0 : 1
              border.color: Qt.darker(Commons.Color.popups.text, 1.6)
            }

            Text {
              id: nameText
              anchors.left: dot.right
              anchors.leftMargin: Style.space(8)
              anchors.right: defaultButton.left
              anchors.rightMargin: Style.space(8)
              anchors.verticalCenter: parent.verticalCenter
              textFormat: Text.PlainText
              text: String(cameraBlock.modelData.name || "").slice(0, 64)
              color: Commons.Color.popups.text
              font.family: Style.font.family
              font.pixelSize: Style.font.subtitle
              font.bold: true
              elide: Text.ElideRight
            }

            Text {
              anchors.right: parent.right
              anchors.verticalCenter: parent.verticalCenter
              visible: !!cameraBlock.modelData.default
              textFormat: Text.PlainText
              text: strings.t("camera.default")
              color: Commons.Color.accent
              font.family: Style.font.family
              font.pixelSize: Style.font.caption
              font.bold: true
            }

            Button {
              id: defaultButton
              anchors.right: parent.right
              anchors.verticalCenter: parent.verticalCenter
              visible: !cameraBlock.modelData.default && !!cameraBlock.modelData.node
              text: strings.t("camera.makeDefault")
              bordered: true
              enabled: !root.working
              onClicked: root.lens(["default", String(cameraBlock.modelData.id)])
            }
          }

          Text {
            width: parent.width
            textFormat: Text.PlainText
            text: root.cameraLine(cameraBlock.modelData)
            color: Qt.darker(Commons.Color.popups.text, 1.4)
            font.family: Style.font.family
            font.pixelSize: Style.font.caption
            wrapMode: Text.Wrap
          }

          Toggle {
            width: parent.width
            visible: cameraBlock.showCompat
            label: strings.t("compat.label")
            description: root.compatLine(cameraBlock.modelData)
            checked: !!cameraBlock.relay.state && cameraBlock.relay.state !== "off"
            foreground: Commons.Color.popups.text
            enabled: !root.working && (cameraBlock.modelData.connected || checked)
            onClicked: root.lens(["relay", checked ? "off" : "on", String(cameraBlock.modelData.id)])
          }

          // The two output settings worth changing in a hurry; the rest are in the window.
          Dropdown {
            width: parent.width
            visible: cameraBlock.relay.state !== "off" && cameraBlock.relay.state !== "waiting"
            label: strings.t("output.size")
            value: String(cameraBlock.relay.height || 0)
            options: [
              { value: "0", label: strings.t("output.camera") },
              { value: "1080", label: "1080p" },
              { value: "720", label: "720p" },
              { value: "540", label: "540p" },
              { value: "360", label: "360p" }
            ]
            enabled: !root.working
            onChanged: function(v) { root.lens(["relay", "set", String(cameraBlock.modelData.id), "size=" + v]) }
          }

          Dropdown {
            width: parent.width
            visible: cameraBlock.relay.state !== "off" && cameraBlock.relay.state !== "waiting"
            label: strings.t("output.fps")
            value: String(cameraBlock.relay.fps || 30)
            options: [15, 24, 25, 30, 50, 60].map(function(fps) {
              return { value: String(fps), label: strings.t("output.fpsValue").arg(Commons.I18n.formatNumber(fps, 0)) }
            })
            enabled: !root.working
            onChanged: function(v) { root.lens(["relay", "set", String(cameraBlock.modelData.id), "fps=" + v]) }
          }

          Button {
            visible: cameraBlock.relay.state !== "off" && cameraBlock.relay.state !== "waiting"
            text: cameraBlock.relay.state === "paused" ? strings.t("compat.resume") : strings.t("compat.pause")
            bordered: true
            enabled: !root.working
            onClicked: root.lens(["relay", cameraBlock.relay.state === "paused" ? "resume" : "pause",
                                  String(cameraBlock.modelData.id)])
          }
        }
      }

      Text {
        width: parent.width
        visible: root.working || root.failure !== ""
        textFormat: Text.PlainText
        text: root.working ? strings.t("working") : strings.t("failed").arg(root.failure)
        color: root.failure !== "" ? Commons.Color.accent : Qt.darker(Commons.Color.popups.text, 1.4)
        font.family: Style.font.family
        font.pixelSize: Style.font.caption
        wrapMode: Text.Wrap
      }
    }
  }
}
