#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include "controls.h"

// What the kernel says about the cameras on this machine: every V4L2 node that
// captures video, its current format, and which processes have it open. The
// roots are parameters so the tests can hand in a fake /sys, /dev and /proc.

struct FrameRate {
    int num = 0; // frames per second is num / den
    int den = 1;

    double fps() const { return den ? double(num) / den : 0; }
    bool valid() const { return num > 0 && den > 0; }
    // A whole number of frames per second. Chrome's PipeWire camera can't
    // negotiate a broadcast rate such as 59.94 (60000/1001), and that is the
    // problem compatibility mode exists for.
    bool whole() const { return valid() && num % den == 0; }
    bool operator==(const FrameRate &other) const { return qint64(num) * other.den == qint64(other.num) * den; }
};

// One way a camera can deliver its picture: a pixel format, size and rate.
struct CaptureMode {
    QString fourcc; // "MJPG", "YUYV", "NV12"
    int width = 0;
    int height = 0;
    FrameRate rate;

    bool valid() const { return !fourcc.isEmpty() && width > 0 && height > 0 && rate.valid(); }
    // "MJPG:1280x720@30/1", what `lens relay set <camera> mode=` takes.
    QString key() const;
    bool operator==(const CaptureMode &other) const {
        return fourcc == other.fourcc && width == other.width && height == other.height && rate == other.rate;
    }
};

// "MJPG:1280x720@30" or "mjpg:1280x720@30000/1001"; false when it isn't one.
bool parseCaptureMode(const QString &text, CaptureMode *mode);

// The GStreamer caps that ask v4l2src for a mode, or empty when Lens can't
// take that pixel format (H.264, Bayer, and other rarities).
QString captureCaps(const CaptureMode &mode);

struct Holder {
    int pid = 0;
    QString name;    // the process's comm, e.g. "obs" or "pipewire"
    bool relay = false; // Lens's own relay, which isn't someone using the camera
};

struct Camera {
    QString node;       // "video32"
    QString devicePath; // "/dev/video32"
    QString name;       // the card name, without a repeated "Cam Link 4K: " prefix
    QString driver;     // "uvcvideo", "v4l2 loopback"
    QString busInfo;
    QString serial;     // a stable id: the USB serial when there is one, else the node
    QString byIdPath;   // "/dev/v4l/by-id/usb-…-video-index0", when udev made one
    bool loopback = false;

    QString fourcc; // current format: "NV12"
    int width = 0;
    int height = 0;
    FrameRate rate;
    // Every mode it offers that Lens can take, best first: biggest, then
    // fastest. Empty for a loopback, which offers what its writer writes.
    QList<CaptureMode> modes;

    QList<Holder> holders;
    QList<Control> controls; // image controls; none for a loopback, whose controls are the writer's
};

// The card name V4L2 reports, tidied: UVC devices often say "Cam Link 4K: Cam Link 4K".
QString tidyCardName(const QString &card);

// A serial that is safe in a file name, a systemd instance and a command line:
// letters, digits, dot, dash and underscore.
QString safeSerial(const QString &raw);

// Every node under sysRoot (normally /sys/class/video4linux) whose device file
// under devRoot this user can open and that captures video, sorted by node
// number. Nodes that only output (a loopback no one is writing into) or only
// carry metadata are left out, and so are nodes this user can't open (the
// image processor's internal nodes on Intel laptops are root's).
QList<Camera> probeCameras(const QString &sysRoot = "/sys/class/video4linux", const QString &devRoot = "/dev",
                           const QString &byIdRoot = "/dev/v4l/by-id");

// What one device says about itself (name, format, rate), without holders
// or by-id lookups; false when it can't be opened or doesn't capture.
bool probeDevice(const QString &devicePath, Camera *camera);

// The by-id link under byIdRoot that resolves to devicePath, or an empty string.
QString byIdLinkFor(const QString &devicePath, const QString &byIdRoot);

// The serial a by-id name carries: "usb-Elgato_Cam_Link_4K_0004D2F3D5000-video-index0"
// gives "Elgato_Cam_Link_4K_0004D2F3D5000".
QString serialFromById(const QString &byIdName);

// For each device path, the processes under procRoot that have it open.
QList<Holder> holdersOf(const QString &devicePath, const QString &procRoot = "/proc");

// "59.94", "30": a frame rate as people write it, two decimals at most.
QString formatRate(const FrameRate &rate);
