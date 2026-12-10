import QtQuick
import QtMultimedia

// The live picture from one camera. It lives in a Loader that turns on only
// when the preview is shown: creating any Qt Multimedia object starts its
// FFmpeg backend, which would slow every launch.
Item {
    id: root

    // The /dev/video path to show.
    property string device: ""
    // Qt names a camera by its device path; a device Qt doesn't list (it
    // isn't capturing, or this user can't open it) can't be shown.
    readonly property var match: find(device)
    readonly property bool failed: !match || camera.error !== Camera.NoError
    readonly property string errorText: camera.errorString

    MediaDevices { id: devices }

    function find(path) {
        const inputs = devices.videoInputs
        for (let i = 0; i < inputs.length; ++i)
            if (String(inputs[i].id) === path)
                return inputs[i]
        return undefined
    }

    CaptureSession {
        camera: Camera {
            id: camera
            cameraDevice: root.match ? root.match : devices.defaultVideoInput
            active: !!root.match
        }
        videoOutput: output
    }

    VideoOutput {
        id: output
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectFit
    }
}
