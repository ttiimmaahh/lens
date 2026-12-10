import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 960
    height: 680
    minimumWidth: 720
    minimumHeight: 500
    visible: true
    title: "Lens"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color muted: theme.colors.dark_foreground || theme.colors.muted || theme.foreground
    readonly property color warning: theme.colors.yellow || theme.accent
    readonly property color live: theme.colors.red || theme.accent

    property int selected: 0
    readonly property var camera: backend.cameras.length > 0
                                  ? backend.cameras[Math.min(selected, backend.cameras.length - 1)] : null
    // The preview is off until asked for: it opens the camera, which an app
    // in a meeting may need.
    property bool previewing: false
    // The preview lets go of the camera while an action that needs it (the
    // relay taking it, or changing its format) runs, and picks it up again
    // the moment the action is done.
    property bool previewHold: false
    // Released by the first look after the action, which says which camera
    // to show now (the relay's, once it has the camera).
    property bool releaseHoldOnLook: false
    Connections {
        target: backend
        function onBusyChanged() {
            if (!backend.busy && win.previewHold)
                win.releaseHoldOnLook = true
        }
        function onCamerasChanged() {
            if (win.releaseHoldOnLook && !backend.busy) {
                win.releaseHoldOnLook = false
                win.previewHold = false
            }
        }
    }
    // What the last action was, to say what Lens is waiting on.
    property string pending: ""

    // A camera's frame rate as people write it: "30", "59.94".
    function rateText(fps, whole) {
        // Reading the language makes a binding re-format when it changes.
        if (!translator.language)
            return ""
        return whole ? Math.round(fps).toLocaleString(Qt.locale(), 'f', 0)
                     : fps.toLocaleString(Qt.locale(), 'f', 2)
    }

    function formatText(cam) {
        if (!cam || !cam.connected)
            return qsTr("Not connected")
        if (!cam.width)
            return ""
        return qsTr("%1 × %2 · %3 · %4 fps")
            .arg(cam.width.toLocaleString(Qt.locale(), 'f', 0))
            .arg(cam.height.toLocaleString(Qt.locale(), 'f', 0))
            .arg(cam.fourcc)
            .arg(rateText(cam.fps, cam.wholeRate))
    }

    function statusLine(cam) {
        if (!cam.connected)
            return qsTr("Not connected")
        if (cam.inUse)
            return qsTr("In use by %1").arg(cam.users.join(", "))
        if (cam.relay === "running" || cam.relay === "starting")
            return qsTr("Compatibility mode on")
        if (cam.relay === "paused")
            return qsTr("Compatibility mode paused")
        if (cam.needsCompatibility)
            return qsTr("Browsers can't use this camera")
        return qsTr("Ready")
    }

    function act(kind) {
        if (!camera || backend.busy)
            return
        pending = kind
        // The preview holds the camera; let go before the relay needs it,
        // and come back on the relay's camera once it has it.
        if (kind === "enable" || kind === "resume")
            previewHold = true
        if (kind === "enable")
            backend.enableRelay(camera.id)
        else if (kind === "disable")
            backend.disableRelay(camera.id)
        else if (kind === "pause")
            backend.pauseRelay(camera.id)
        else if (kind === "resume")
            backend.resumeRelay(camera.id)
        else if (kind === "default")
            backend.makeDefault(camera.id)
    }

    function toggleCompatibility() {
        if (!camera)
            return
        act(camera.relay === "off" ? "enable" : "disable")
    }

    function togglePause() {
        if (!camera || camera.relay === "off" || camera.relay === "waiting")
            return
        act(camera.relay === "paused" ? "resume" : "pause")
    }

    readonly property bool helpOpen: help.opened
    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Up"; enabled: !win.helpOpen; onActivated: win.selected = Math.max(0, win.selected - 1) }
    Shortcut {
        sequence: "Down"
        enabled: !win.helpOpen
        onActivated: win.selected = Math.min(backend.cameras.length - 1, win.selected + 1)
    }
    Shortcut {
        sequence: "Space"
        enabled: !win.helpOpen && !!win.camera && win.camera.connected
        onActivated: win.previewing = !win.previewing
    }
    Shortcut { sequence: "C"; enabled: !win.helpOpen && !backend.busy; onActivated: win.toggleCompatibility() }
    Shortcut { sequence: "P"; enabled: !win.helpOpen && !backend.busy; onActivated: win.togglePause() }
    Shortcut {
        sequence: "D"
        enabled: !win.helpOpen && !backend.busy && !!win.camera && win.camera.canBeDefault
        onActivated: win.act("default")
    }
    Shortcut { sequence: "R"; enabled: !win.helpOpen; onActivated: backend.refresh() }

    onSelectedChanged: previewing = false

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // The cameras.
            Rectangle {
                Layout.preferredWidth: 280
                Layout.fillHeight: true
                color: theme.colors.lighter_background || theme.background

                ListView {
                    id: list
                    objectName: "list"
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: versionLabel.top
                    anchors.margins: 8
                    clip: true
                    model: backend.cameras
                    currentIndex: win.selected
                    spacing: 2
                    delegate: Rectangle {
                        id: row
                        required property int index
                        required property var modelData
                        width: ListView.view.width
                        height: 60
                        radius: Math.min(4, theme.radius)
                        color: ListView.isCurrentItem ? theme.colors.selection : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 10

                            // In use: the color a camera light would be.
                            Rectangle {
                                Layout.preferredWidth: 8
                                Layout.preferredHeight: 8
                                radius: 4
                                color: row.modelData.inUse ? win.live : "transparent"
                                border.color: row.modelData.connected ? win.muted : "transparent"
                                border.width: row.modelData.inUse ? 0 : 1
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    text: row.modelData.name
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    text: win.statusLine(row.modelData)
                                    color: row.modelData.needsCompatibility && row.modelData.relay === "off"
                                           ? win.warning : win.muted
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                            }

                            Label {
                                visible: row.modelData.isDefault
                                text: qsTr("Default")
                                color: theme.accent
                                font.pixelSize: 11
                                font.bold: true
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: win.selected = row.index
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    visible: backend.loaded && list.count === 0
                    text: qsTr("No cameras found. Plug one in and it shows up here.")
                    color: win.muted
                }

                // Which Lens this is, so a bug report can say.
                Label {
                    id: versionLabel
                    objectName: "versionLabel"
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 16
                    horizontalAlignment: Text.AlignLeft
                    text: Qt.application.version ? qsTr("Lens %1").arg(Qt.application.version) : "Lens"
                    color: win.muted
                    font.pixelSize: 12
                }
            }

            // The selected camera.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Label {
                    anchors.centerIn: parent
                    visible: !win.camera
                    text: backend.loaded ? qsTr("Select a camera") : qsTr("Looking for cameras…")
                    color: win.muted
                }

                Flickable {
                    anchors.fill: parent
                    visible: !!win.camera
                    contentHeight: details.implicitHeight + 64
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    ColumnLayout {
                        id: details
                        x: 32
                        y: 32
                        width: parent.width - 64
                        spacing: 16

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                objectName: "cameraName"
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                text: win.camera ? win.camera.name : ""
                                font.pixelSize: 26
                                elide: Text.ElideRight
                            }
                            Label {
                                objectName: "cameraFormat"
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                text: win.formatText(win.camera)
                                color: win.muted
                                elide: Text.ElideRight
                            }
                        }

                        // The preview, 16:9.
                        Rectangle {
                            id: previewFrame
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.min(width * 9 / 16, 300)
                            radius: theme.radius
                            color: theme.colors.darker_background || "black"
                            clip: true

                            Loader {
                                id: preview
                                anchors.fill: parent
                                active: win.previewing && !!win.camera && win.camera.connected
                                // The relay's camera while it runs; the camera itself otherwise.
                                readonly property string device: win.camera
                                    ? (win.camera.relay === "running" || win.camera.relay === "starting" ? win.camera.relayDevice : win.camera.device) : ""
                                property bool failed: false
                                onActiveChanged: if (!active) failed = false
                                sourceComponent: Component {
                                    CameraPreview {
                                        device: preview.device
                                        // Also while the relay is starting: there's nothing to see
                                        // yet, and a reader holding the old format (after a size
                                        // change from the bar, say) would keep it from starting.
                                        hold: win.previewHold || (!!win.camera && win.camera.relay === "starting")
                                        onFailedChanged: preview.failed = failed
                                        Component.onCompleted: preview.failed = failed
                                    }
                                }
                            }

                            Label {
                                anchors.centerIn: parent
                                width: parent.width - 48
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                visible: !preview.active || preview.failed
                                color: win.muted
                                text: !win.camera || !win.camera.connected ? qsTr("Not connected")
                                      : !preview.active ? qsTr("Press Space to preview")
                                      : win.camera.inUse ? qsTr("%1 has the camera, so it can't be previewed here.").arg(win.camera.users.join(", "))
                                      : qsTr("The camera can't be previewed right now.")
                            }
                        }

                        // A camera browsers can't use says so, with the fix.
                        Rectangle {
                            objectName: "compatibilityHint"
                            Layout.fillWidth: true
                            visible: !!win.camera && win.camera.needsCompatibility && win.camera.relay === "off"
                            implicitHeight: hint.implicitHeight + 32
                            radius: theme.radius
                            color: "transparent"
                            border.color: win.warning

                            ColumnLayout {
                                id: hint
                                anchors.fill: parent
                                anchors.margins: 16
                                spacing: 8
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.Wrap
                                    font.bold: true
                                    text: win.camera ? qsTr("Browsers can't use %1 fps").arg(win.rateText(win.camera.fps, win.camera.wholeRate)) : ""
                                }
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.Wrap
                                    color: win.muted
                                    text: qsTr("Chrome and other browsers reject this camera's frame rate. Compatibility mode offers it again at 30 fps as a separate camera that works everywhere.")
                                }
                            }
                        }

                        // Compatibility mode, for a camera that needs it or has it.
                        RowLayout {
                            Layout.fillWidth: true
                            visible: !!win.camera && (win.camera.needsCompatibility || win.camera.relay !== "off")
                            spacing: 16

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    text: qsTr("Compatibility mode")
                                    font.bold: true
                                }
                                Label {
                                    objectName: "relayStatus"
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.Wrap
                                    color: win.muted
                                    text: {
                                        const cam = win.camera
                                        if (!cam)
                                            return ""
                                        if (cam.relay === "starting")
                                            return qsTr("Starting: apps will see it as “%1” at %2 fps.").arg(cam.relayName).arg(cam.relayFps.toLocaleString(Qt.locale(), 'f', 0))
                                        if (cam.relay === "running")
                                            return qsTr("On: apps see it as “%1” at %2 fps.").arg(cam.relayName).arg(cam.relayFps.toLocaleString(Qt.locale(), 'f', 0))
                                        if (cam.relay === "paused")
                                            return qsTr("Paused: the camera is free for other apps, such as OBS.")
                                        if (cam.relay === "waiting")
                                            return qsTr("On, waiting for the camera to be connected.")
                                        return backend.setupNeeded
                                            ? qsTr("Offers the camera again at 30 fps, for apps that can't take its own format. The first time, Lens asks for your password once to set up virtual cameras.")
                                            : qsTr("Offers the camera again at 30 fps, for apps that can't take its own format.")
                                    }
                                }
                            }

                            Button {
                                id: pauseButton
                                objectName: "pauseButton"
                                visible: !!win.camera && ["running", "starting", "paused"].includes(win.camera.relay)
                                enabled: !backend.busy
                                text: win.camera && win.camera.relay === "paused" ? qsTr("Resume") : qsTr("Pause")
                                flat: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: win.togglePause()
                            }

                            Switch {
                                id: relaySwitch
                                objectName: "relaySwitch"
                                checked: !!win.camera && win.camera.relay !== "off"
                                enabled: !backend.busy && !!win.camera && (win.camera.connected || win.camera.relay !== "off")
                                focusPolicy: Qt.NoFocus
                                // The switch shows the camera's state; a click
                                // asks for the change instead of flipping it.
                                onToggled: {
                                    checked = Qt.binding(() => !!win.camera && win.camera.relay !== "off")
                                    win.toggleCompatibility()
                                }
                            }
                        }

                        // What compatibility mode offers apps.
                        ColumnLayout {
                            id: output
                            objectName: "outputSettings"
                            Layout.fillWidth: true
                            visible: !!win.camera && win.camera.relay !== "off"
                            spacing: 2

                            readonly property string cameraId: win.camera ? win.camera.id : ""
                            function set(key, value) {
                                // A new size, mode or quarter turn changes the relay's
                                // format, which v4l2loopback refuses while anyone reads
                                // it, so the preview lets go until the change is done.
                                // A mirror, flip or half turn keeps the format, and the
                                // preview just carries on with the new frames.
                                const turnsSideways = key === "rotate" && (value % 180) !== (win.camera.relayRotate % 180)
                                if (key === "size" || key === "mode" || turnsSideways)
                                    win.previewHold = true
                                backend.configureRelay(cameraId, key, String(value))
                            }

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                text: qsTr("Output")
                                font.bold: true
                            }
                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                wrapMode: Text.Wrap
                                color: win.muted
                                text: win.camera && win.camera.relayWidth
                                      ? qsTr("Apps get %1 × %2 at %3 fps. An app already using the camera may need to choose it again after a change.")
                                            .arg(win.camera.relayWidth.toLocaleString(Qt.locale(), 'f', 0))
                                            .arg(win.camera.relayOutputHeight.toLocaleString(Qt.locale(), 'f', 0))
                                            .arg(win.camera.relayFps.toLocaleString(Qt.locale(), 'f', 0))
                                      : ""
                            }

                            GridLayout {
                                Layout.topMargin: 6
                                columns: 2
                                columnSpacing: 16
                                rowSpacing: 4

                                // What to ask the camera for, when it offers a choice.
                                Label {
                                    visible: captureBox.visible
                                    text: qsTr("Capture")
                                }
                                ComboBox {
                                    id: captureBox
                                    objectName: "captureBox"
                                    Layout.preferredWidth: 320
                                    visible: !!win.camera && !!win.camera.modes && win.camera.modes.length > 1
                                    Material.roundedScale: theme.radius
                                    enabled: !backend.busy
                                    focusPolicy: Qt.NoFocus
                                    textRole: "label"
                                    valueRole: "value"
                                    model: [{ value: "", label: qsTr("As the camera is set") }].concat(
                                        (win.camera && win.camera.modes ? win.camera.modes : []).map(m => ({
                                            value: m.key,
                                            label: qsTr("%1 × %2 · %3 · %4 fps")
                                                .arg(m.width.toLocaleString(Qt.locale(), 'f', 0))
                                                .arg(m.height.toLocaleString(Qt.locale(), 'f', 0))
                                                .arg(m.fourcc)
                                                .arg(m.fps.toLocaleString(Qt.locale(), 'f', Math.abs(m.fps - Math.round(m.fps)) < 0.005 ? 0 : 2))
                                        })))
                                    currentIndex: count > 0 ? indexOfValue(win.camera ? win.camera.relayMode : "") : -1
                                    onActivated: {
                                        output.set("mode", currentValue === "" ? "camera" : currentValue)
                                        currentIndex = Qt.binding(() => count > 0 ? indexOfValue(win.camera ? win.camera.relayMode : "") : -1)
                                    }
                                }

                                Label { text: qsTr("Size") }
                                ComboBox {
                                    objectName: "sizeBox"
                                    Layout.preferredWidth: 320
                                    Material.roundedScale: theme.radius
                                    enabled: !backend.busy
                                    focusPolicy: Qt.NoFocus
                                    textRole: "label"
                                    valueRole: "value"
                                    model: [
                                        { value: 0, label: qsTr("Same as the camera") },
                                        { value: 1080, label: "1080p" },
                                        { value: 720, label: "720p" },
                                        { value: 540, label: "540p" },
                                        { value: 360, label: "360p" }
                                    ]
                                    currentIndex: indexOfValue(win.camera ? win.camera.relayHeight : 0)
                                    onActivated: {
                                        output.set("size", currentValue)
                                        currentIndex = Qt.binding(() => indexOfValue(win.camera ? win.camera.relayHeight : 0))
                                    }
                                }

                                Label { text: qsTr("Frame rate") }
                                ComboBox {
                                    objectName: "rateBox"
                                    Layout.preferredWidth: 320
                                    Material.roundedScale: theme.radius
                                    enabled: !backend.busy
                                    focusPolicy: Qt.NoFocus
                                    textRole: "label"
                                    valueRole: "value"
                                    model: [15, 24, 25, 30, 50, 60].map(fps => ({
                                        value: fps,
                                        label: qsTr("%1 fps").arg(fps.toLocaleString(Qt.locale(), 'f', 0))
                                    }))
                                    currentIndex: indexOfValue(win.camera ? win.camera.relayFps : 30)
                                    onActivated: {
                                        output.set("fps", currentValue)
                                        currentIndex = Qt.binding(() => indexOfValue(win.camera ? win.camera.relayFps : 30))
                                    }
                                }

                                Label { text: qsTr("Rotate") }
                                ComboBox {
                                    objectName: "rotateBox"
                                    Layout.preferredWidth: 320
                                    Material.roundedScale: theme.radius
                                    enabled: !backend.busy
                                    focusPolicy: Qt.NoFocus
                                    textRole: "label"
                                    valueRole: "value"
                                    model: [
                                        { value: 0, label: qsTr("Upright") },
                                        { value: 90, label: qsTr("90° clockwise") },
                                        { value: 180, label: qsTr("180°") },
                                        { value: 270, label: qsTr("90° counterclockwise") }
                                    ]
                                    currentIndex: indexOfValue(win.camera ? win.camera.relayRotate : 0)
                                    onActivated: {
                                        output.set("rotate", currentValue)
                                        currentIndex = Qt.binding(() => indexOfValue(win.camera ? win.camera.relayRotate : 0))
                                    }
                                }

                                Label { text: qsTr("Mirror") }
                                Switch {
                                    objectName: "mirrorSwitch"
                                    checked: !!win.camera && win.camera.relayMirror
                                    enabled: !backend.busy
                                    focusPolicy: Qt.NoFocus
                                    onToggled: {
                                        output.set("mirror", checked ? "on" : "off")
                                        checked = Qt.binding(() => !!win.camera && win.camera.relayMirror)
                                    }
                                }

                                Label { text: qsTr("Flip vertically") }
                                Switch {
                                    objectName: "flipSwitch"
                                    checked: !!win.camera && win.camera.relayFlip
                                    enabled: !backend.busy
                                    focusPolicy: Qt.NoFocus
                                    onToggled: {
                                        output.set("flip", checked ? "on" : "off")
                                        checked = Qt.binding(() => !!win.camera && win.camera.relayFlip)
                                    }
                                }
                            }
                        }

                        // Image controls: what the camera itself offers, set
                        // live and remembered for the camera.
                        ColumnLayout {
                            id: image
                            objectName: "imageControls"
                            Layout.fillWidth: true
                            visible: !!win.camera && win.camera.connected && controlCount > 0
                            spacing: 2

                            readonly property string cameraId: win.camera ? win.camera.id : ""
                            // The delegates are made per control count, not per
                            // status, so a look arriving mid-drag doesn't
                            // replace the slider under the pointer.
                            readonly property int controlCount: win.camera && win.camera.controls ? win.camera.controls.length : 0
                            function control(index) { return win.camera && win.camera.controls ? win.camera.controls[index] : null }

                            // Names for the controls most cameras have; any
                            // other keeps the driver's own English name.
                            function controlName(control) {
                                const names = {
                                    "brightness": qsTr("Brightness"),
                                    "contrast": qsTr("Contrast"),
                                    "saturation": qsTr("Saturation"),
                                    "hue": qsTr("Hue"),
                                    "gamma": qsTr("Gamma"),
                                    "gain": qsTr("Gain"),
                                    "sharpness": qsTr("Sharpness"),
                                    "backlight_compensation": qsTr("Backlight compensation"),
                                    "white_balance_automatic": qsTr("Automatic white balance"),
                                    "white_balance_temperature_auto": qsTr("Automatic white balance"),
                                    "white_balance_temperature": qsTr("White balance"),
                                    "power_line_frequency": qsTr("Power line frequency"),
                                    "auto_exposure": qsTr("Exposure"),
                                    "exposure_auto": qsTr("Exposure"),
                                    "exposure_time_absolute": qsTr("Exposure time"),
                                    "exposure_absolute": qsTr("Exposure time"),
                                    "exposure_dynamic_framerate": qsTr("Lower the frame rate in low light"),
                                    "exposure_auto_priority": qsTr("Lower the frame rate in low light"),
                                    "focus_absolute": qsTr("Focus"),
                                    "focus_automatic_continuous": qsTr("Automatic focus"),
                                    "focus_auto": qsTr("Automatic focus"),
                                    "zoom_absolute": qsTr("Zoom"),
                                    "pan_absolute": qsTr("Pan"),
                                    "tilt_absolute": qsTr("Tilt")
                                }
                                return names[control.key] || control.name
                            }
                            function choiceName(label) {
                                const names = {
                                    "Disabled": qsTr("Off"),
                                    "Auto": qsTr("Automatic"),
                                    "Manual Mode": qsTr("Manual"),
                                    "Aperture Priority Mode": qsTr("Automatic"),
                                    "Shutter Priority Mode": qsTr("Shutter priority"),
                                    "Auto Mode": qsTr("Automatic")
                                }
                                return names[label] || label
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 16
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignLeft
                                        text: qsTr("Image")
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignLeft
                                        wrapMode: Text.Wrap
                                        color: win.muted
                                        text: qsTr("Set on the camera itself, for every app, and set again whenever it's plugged in.")
                                    }
                                }
                                Button {
                                    objectName: "resetControlsButton"
                                    text: qsTr("Reset")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    enabled: !backend.busy && !!win.camera && win.camera.controlsChanged
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.resetControls(image.cameraId)
                                }
                            }

                            GridLayout {
                                Layout.topMargin: 6
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 16
                                rowSpacing: 4

                                Repeater {
                                    model: image.controlCount
                                    delegate: Label {
                                        required property int index
                                        Layout.row: index
                                        Layout.column: 0
                                        readonly property var control: image.control(index)
                                        text: control ? image.controlName(control) : ""
                                        opacity: control && control.inactive ? 0.5 : 1
                                    }
                                }
                                Repeater {
                                    model: image.controlCount
                                    delegate: Item {
                                        id: cell
                                        required property int index
                                        readonly property var control: image.control(index)
                                        readonly property string type: control ? control.type : ""
                                        Layout.row: index
                                        Layout.column: 1
                                        Layout.fillWidth: true
                                        Layout.maximumWidth: 360
                                        implicitHeight: Math.max(slider.visible ? slider.implicitHeight : 0,
                                                                 toggle.visible ? toggle.implicitHeight : 0,
                                                                 menu.visible ? menu.implicitHeight : 0)

                                        RowLayout {
                                            anchors.fill: parent
                                            visible: cell.type === "int"
                                            spacing: 8
                                            Slider {
                                                id: slider
                                                objectName: cell.type === "int" ? "control_" + cell.control.key : ""
                                                Layout.fillWidth: true
                                                visible: cell.type === "int"
                                                enabled: !!cell.control && !cell.control.inactive
                                                focusPolicy: Qt.NoFocus
                                                from: cell.control ? cell.control.min : 0
                                                to: cell.control ? cell.control.max : 1
                                                stepSize: cell.control ? cell.control.step : 1
                                                snapMode: Slider.SnapAlways
                                                value: cell.control ? cell.control.value : 0
                                                onMoved: backend.setControl(image.cameraId, cell.control.key, Math.round(value))
                                            }
                                            Label {
                                                Layout.preferredWidth: 48
                                                horizontalAlignment: Text.AlignRight
                                                color: win.muted
                                                text: Math.round(slider.value).toLocaleString(Qt.locale(), 'f', 0)
                                            }
                                        }
                                        Switch {
                                            id: toggle
                                            objectName: cell.type === "bool" ? "control_" + cell.control.key : ""
                                            anchors.verticalCenter: parent.verticalCenter
                                            visible: cell.type === "bool"
                                            enabled: !!cell.control && !cell.control.inactive
                                            focusPolicy: Qt.NoFocus
                                            checked: !!cell.control && cell.control.value !== 0
                                            onToggled: {
                                                backend.setControl(image.cameraId, cell.control.key, checked ? 1 : 0)
                                                checked = Qt.binding(() => !!cell.control && cell.control.value !== 0)
                                            }
                                        }
                                        ComboBox {
                                            id: menu
                                            objectName: cell.type === "menu" ? "control_" + cell.control.key : ""
                                            width: Math.min(parent.width, 240)
                                            visible: cell.type === "menu"
                                            enabled: !!cell.control && !cell.control.inactive
                                            Material.roundedScale: theme.radius
                                            focusPolicy: Qt.NoFocus
                                            textRole: "label"
                                            valueRole: "value"
                                            model: cell.control && cell.type === "menu"
                                                   ? cell.control.choices.map(c => ({ value: c.value, label: image.choiceName(c.label) }))
                                                   : []
                                            currentIndex: count > 0 && cell.control ? indexOfValue(cell.control.value) : -1
                                            onActivated: {
                                                backend.setControl(image.cameraId, cell.control.key, currentValue)
                                                currentIndex = Qt.binding(() => count > 0 && cell.control ? indexOfValue(cell.control.value) : -1)
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Default camera.
                        RowLayout {
                            Layout.fillWidth: true
                            visible: !!win.camera
                            spacing: 16

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    text: qsTr("Default camera")
                                    font.bold: true
                                }
                                Label {
                                    objectName: "defaultStatus"
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.Wrap
                                    color: win.muted
                                    text: !win.camera ? ""
                                          : win.camera.isDefault ? qsTr("Apps that follow the system choice start with this camera.")
                                          : win.camera.canBeDefault ? qsTr("Another camera is the default.")
                                          : qsTr("This camera can't be the default right now.")
                                }
                            }

                            Button {
                                id: defaultButton
                                objectName: "defaultButton"
                                visible: !!win.camera && !win.camera.isDefault
                                enabled: !backend.busy && !!win.camera && win.camera.canBeDefault
                                text: qsTr("Make default")
                                flat: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: win.act("default")
                            }
                        }

                        // Who has it.
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: !!win.camera
                            spacing: 2
                            Label {
                                text: qsTr("In use")
                                font.bold: true
                            }
                            Label {
                                objectName: "usersStatus"
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                wrapMode: Text.Wrap
                                color: win.camera && win.camera.inUse ? theme.foreground : win.muted
                                text: !win.camera ? ""
                                      : win.camera.inUse ? win.camera.users.join(", ")
                                      : qsTr("No app is using this camera.")
                            }
                        }
                    }
                }
            }
        }

        // What Lens is waiting on, or what went wrong.
        Rectangle {
            objectName: "statusBar"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: visible ? statusLabel.implicitHeight + 20 : 0
            visible: backend.busy || backend.problem !== "" || !backend.pipewireOk
            color: backend.problem !== "" ? win.live : theme.colors.selection

            Label {
                id: statusLabel
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                wrapMode: Text.Wrap
                color: backend.problem !== "" ? theme.accentForeground : theme.foreground
                text: {
                    if (backend.busy)
                        return backend.setupNeeded && (win.pending === "enable" || win.pending === "disable")
                            ? qsTr("Waiting for your password for the one-time setup…") : qsTr("Working…")
                    if (backend.problem === "Cancelled")
                        return qsTr("Cancelled: nothing changed.")
                    if (backend.problem !== "") {
                        const what = backend.problemAction === "enable" ? qsTr("Couldn't turn compatibility mode on: %1")
                                   : backend.problemAction === "disable" ? qsTr("Couldn't turn compatibility mode off: %1")
                                   : backend.problemAction === "default" ? qsTr("Couldn't make it the default: %1")
                                   : backend.problemAction === "configure" ? qsTr("Couldn't change the output: %1")
                                   : backend.problemAction === "control" ? qsTr("Couldn't change the image: %1")
                                   : backend.problemAction === "reset" ? qsTr("Couldn't reset the image: %1")
                                   : qsTr("Couldn't change the relay: %1")
                        return what.arg(backend.problem)
                    }
                    return qsTr("PipeWire isn't answering, so the default camera and browsers using cameras can't be shown.")
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                objectName: "helpTitle"
                text: Qt.application.version ? qsTr("Lens %1").arg(Qt.application.version) : "Lens"
                font.bold: true
            }
            Label {
                Layout.bottomMargin: 8
                text: qsTr("Cameras, and compatibility mode for the ones browsers refuse.")
                color: win.muted
            }

            Repeater {
                model: [
                    { keys: "↑ ↓", action: qsTr("Choose a camera") },
                    { keys: "Space", action: qsTr("Show or hide the preview") },
                    { keys: "C", action: qsTr("Turn compatibility mode on or off") },
                    { keys: "P", action: qsTr("Pause or resume compatibility mode") },
                    { keys: "D", action: qsTr("Make it the default camera") },
                    { keys: "R", action: qsTr("Look again") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
