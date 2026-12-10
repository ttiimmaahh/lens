#pragma once

#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

#include "cameras.h"

// Compatibility mode: Lens re-publishes a camera whose format apps can't use
// (a capture card's 59.94 fps, say) on a virtual camera at 30 fps. Three
// pieces make one relay:
//
//  - a v4l2loopback device, /dev/video60 and up, that the relay makes
//    itself when it starts, so it is there again after a reboot. Making one
//    takes /dev/v4l2loopback, which is root's until a one-time setup (one
//    password prompt, through pkexec) adds a udev rule giving it to the
//    person at the machine. After that nothing needs a password.
//  - a user unit, lens-relay@60.service, that runs `lens relay run 60`: the
//    GStreamer pipeline from the camera into the loopback. Pausing it (to
//    let OBS have the camera at full rate) frees the camera.
//  - a WirePlumber rule hiding the original camera from apps, so nothing
//    picks the feed that fails, and the relay can open it.
//
// ~/.config/lens/relays.json lists the relays, and is the one place the
// pieces are read back from.

struct Relay {
    QString serial;  // the camera's serial, as in Camera::serial
    QString source;  // the device to read: its /dev/v4l/by-id path when it has one
    QString name;    // the camera's name; the loopback is called "<name> (Lens)"
    int device = 0;  // the loopback's number: /dev/video<device>

    // What the relay offers, which apps see as the camera's format.
    int fps = 30;     // a whole rate, so browsers take it
    int height = 0;   // the picture's height after rotating; 0 keeps the camera's
    bool mirror = false; // left and right swapped, as in a mirror
    bool flip = false;   // upside down
    int rotate = 0;      // clockwise: 0, 90, 180 or 270
    // The mode to ask the camera for, as CaptureMode::key() writes it; empty
    // takes the camera as it is set.
    QString mode;

    QString loopbackPath() const { return QString("/dev/video%1").arg(device); }
    QString loopbackLabel() const;
    QString unitName() const { return QString("lens-relay@%1.service").arg(device); }
};

// Loopbacks Lens makes stay in 60..99, well away from the numbers the system
// hands out and from the ones other loopbacks (the laptop camera's video50)
// are configured with.
constexpr int firstLoopback = 60;
constexpr int lastLoopback = 99;

class RelayStore {
public:
    explicit RelayStore(QString path);

    // ~/.config/lens/relays.json, following XDG_CONFIG_HOME.
    static QString defaultPath();

    QList<Relay> load(QString *error = nullptr) const;
    bool save(const QList<Relay> &relays, QString *error = nullptr) const;

    QString path() const { return m_path; }

private:
    QString m_path;
};

const Relay *relayForSerial(const QList<Relay> &relays, const QString &serial);
const Relay *relayForDevice(const QList<Relay> &relays, int device);

// The lowest loopback number no relay has and no /dev/video file under devRoot takes.
int freeLoopback(const QList<Relay> &relays, const QString &devRoot = "/dev");

// A label v4l2loopback and a shell accept as they are: letters, digits,
// space and ._()- only, at most 31 characters.
QString safeLabel(const QString &name);

// The GStreamer pipeline for gst-launch-1.0: take the camera's picture, drop
// to a whole frame rate, turn and scale it as the relay asks, and write NV12
// into the loopback, the format Chrome reads from the laptop camera's
// loopback too. The camera's size, when known, decides the scaled width.
QStringList relayPipeline(const Relay &relay, int sourceWidth = 0, int sourceHeight = 0);

// The size the relay writes, from the camera's: rotated, then scaled to
// relay.height with the width a multiple of 16, which every reader handles.
QSize relayOutputSize(const Relay &relay, int sourceWidth, int sourceHeight);

// The size the relay reads: its mode's when it asks for one, else the camera's.
QSize relayInputSize(const Relay &relay, int cameraWidth, int cameraHeight);

// Applies one setting from the command line or the window ("fps", "size",
// "mirror", "flip", "rotate", "mode") to a relay. A mode is only checked for
// its shape here; whether the camera offers it is the service's to check. False, with the reason, when the
// value isn't one Lens takes.
bool applyRelaySetting(Relay *relay, const QString &key, const QString &value, QString *error);

// The sizes and rates offered in the window and the bar.
const QList<int> &relayHeights(); // 0 (the camera's own), 1080, 720, 540, 360
const QList<int> &relayRates();

// The user unit template, ~/.config/systemd/user/lens-relay@.service.
QString relayUnitTemplate(const QString &lensBinary);

// The WirePlumber rule that hides each relayed camera's original device,
// matched by USB serial so it follows the camera to another port. Empty when
// there are no relays, and then the file is removed.
QString wireplumberRule(const QList<Relay> &relays);

// The one-time setup pkexec runs as root: the udev rule that gives
// /dev/v4l2loopback to the person at the machine, v4l2loopback loaded at
// boot, and the system units earlier versions of Lens made each loopback
// with removed. It takes no arguments.
QString setupScript();

// The control device whose access the setup grants.
constexpr const char *loopbackControl = "/dev/v4l2loopback";
