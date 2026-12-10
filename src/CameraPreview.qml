import QtQuick
import QtMultimedia

// The live picture from one camera. It lives in a Loader that turns on only
// when the preview is shown: creating any Qt Multimedia object starts its
// FFmpeg backend, which would slow every launch.
Item {
    id: root

    // The /dev/video path to show.
    property string device: ""
    // Changes whenever compatibility mode's output does. The relay restarts
    // then, and a reader of the loopback has to open it again to get the new
    // picture, so the preview lets go and reconnects once the relay is back.
    property string output: ""
    // Qt names a camera by its device path; a device Qt doesn't list (it
    // isn't capturing, or this user can't open it) can't be shown.
    readonly property var match: find(device)
    readonly property bool failed: !match || (camera.error !== Camera.NoError && !retry.running)
    readonly property string errorText: camera.errorString

    MediaDevices { id: devices }

    function find(path) {
        const inputs = devices.videoInputs
        for (let i = 0; i < inputs.length; ++i)
            if (String(inputs[i].id) === path)
                return inputs[i]
        return undefined
    }

    // The format to ask for. NV12 first: it's what the relay writes and what
    // capture cards send natively, and Qt has drawn a capture card's YUYV
    // scrambled. Then the biggest picture, at no more than 60 fps.
    function bestFormat(device) {
        if (!device)
            return undefined
        const formats = device.videoFormats
        let best = undefined
        let bestScore = -1
        for (let i = 0; i < formats.length; ++i) {
            const f = formats[i]
            const nv12 = f.pixelFormat === VideoFrameFormat.Format_NV12 ? 1 : 0
            const area = f.resolution.width * f.resolution.height
            const score = nv12 * 1e12 + area * 100 + Math.min(f.maxFrameRate, 60)
            if (score > bestScore) {
                bestScore = score
                best = f
            }
        }
        return best
    }

    // Wanted on; `connected` drops for a moment to reconnect.
    property bool connected: true

    CaptureSession {
        camera: Camera {
            id: camera
            cameraDevice: root.match ? root.match : devices.defaultVideoInput
            cameraFormat: root.bestFormat(root.match)
            active: !!root.match && root.connected
            // A loopback whose relay is still starting has nothing to give
            // yet; try again rather than give up.
            onErrorOccurred: if (root.match && retries < 8) { retries += 1; root.reconnect(1500) }
            property int retries: 0
        }
        videoOutput: picture
    }

    function reconnect(delay) {
        connected = false
        retry.interval = delay
        retry.restart()
    }

    Timer {
        id: retry
        onTriggered: root.connected = true
    }

    onOutputChanged: { camera.retries = 0; reconnect(1500) }
    onDeviceChanged: camera.retries = 0

    VideoOutput {
        id: picture
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectFit
    }
}
