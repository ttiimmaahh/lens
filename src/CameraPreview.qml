import QtQuick
import QtMultimedia
import Lens // qmllint disable import
// CameraFeed is registered from C++ (main.cpp), which qmllint can't see.

// The live picture from one camera. It lives in a Loader that turns on only
// when the preview is shown: the VideoOutput starts Qt Multimedia's backend,
// which would slow every launch.
Item {
    id: root

    // The /dev/video path to show.
    property string device: ""
    // Lets go of the camera while true: compatibility mode is changing its
    // picture's format, which v4l2loopback refuses while anyone reads it.
    property bool hold: false
    // Opens fail while a relay starts or another app has the camera, and
    // are retried every 300 ms; after about six seconds of that, say so.
    readonly property bool failed: device === "" || (!feed.streaming && feed.failures >= 20)
    readonly property string errorText: feed.error

    CameraFeed { // qmllint disable import
        id: feed
        device: root.device
        videoSink: picture.videoSink
        active: !root.hold
    }

    VideoOutput {
        id: picture
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectFit
    }
}
