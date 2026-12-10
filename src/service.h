#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include "cameras.h"
#include "pipewire.h"
#include "relays.h"

// Everything Lens knows and does, without a window: the window, the command
// line and the bar widget (through `lens watch`) all go through here. Each
// call blocks (on pw-dump, systemctl, a password prompt), so the window calls
// them on a worker thread.

struct CameraStatus {
    Camera camera;        // the original device; empty devicePath when it's unplugged
    bool connected = true;
    bool hasRelay = false;
    Relay relay;
    QString relayState;   // "off", "running", "starting", "paused", "waiting" (on, camera unplugged)
    bool isDefault = false;
    QStringList users;    // the apps using it, by name
    QString useDevice;    // what apps should open: the loopback when relayed, else the original
    int nodeId = 0;       // PipeWire's node for useDevice, 0 when it has none

    bool inUse() const { return !users.isEmpty(); }
    // Whether apps (Chrome) can take the camera as it is.
    bool needsCompatibility() const { return connected && camera.rate.valid() && !camera.rate.whole(); }
};

struct Status {
    QList<CameraStatus> cameras;
    bool pipewireOk = false;
    bool setupNeeded = false; // compatibility mode needs the one-time setup first
    QString error; // a problem worth showing, e.g. an unreadable relays.json

    bool anyInUse() const;
    // A camera by serial, device path, or 1-based position in the list.
    const CameraStatus *find(const QString &which) const;
};

class Service {
public:
    // The paths are parameters so tests can point everything somewhere safe.
    struct Paths {
        QString sys = "/sys/class/video4linux";
        QString dev = "/dev";
        QString byId = "/dev/v4l/by-id";
        QString relays = RelayStore::defaultPath();
        QString controls = ControlStore::defaultPath();
        QString userUnits;      // ~/.config/systemd/user
        QString wireplumberDir; // ~/.config/wireplumber/wireplumber.conf.d
        QString lensBinary;     // what the relay unit runs
    };

    Service();
    explicit Service(Paths paths);

    // A full look: probes every camera's format. `cached` skips the probe and
    // only re-reads who is using what, for open and close events, which the
    // probe itself causes and so mustn't trigger another probe.
    Status collect();
    Status collect(const QList<Camera> &cached);
    const QList<Camera> &lastProbe() const { return m_probe; }

    // Each returns an empty string on success, or what went wrong, in English
    // for the command line; the window shows its own translated sentence.
    QString enableRelay(const QString &which);
    QString disableRelay(const QString &which);
    QString pauseRelay(const QString &which);
    QString resumeRelay(const QString &which);
    QString setDefault(const QString &which);
    // Changes what a relay offers (size, fps, mirror, flip, rotate) and
    // restarts it if it's running, so apps get the new format.
    QString configureRelay(const QString &which, const QList<QPair<QString, QString>> &settings);

    // Sets an image control ("brightness", "120") and remembers it for the
    // camera, so it comes back when the camera is plugged in again.
    QString setControl(const QString &which, const QString &key, const QString &value);
    // Puts every control back to the camera's default and forgets the saved ones.
    QString resetControls(const QString &which);
    // Sets the controls saved for a camera; returns the keys it set.
    QStringList applySavedControls(const Camera &camera);

    // Whether this user can make virtual cameras, which the one-time setup
    // grants; until then, turning compatibility mode on runs it first.
    bool canMakeLoopbacks() const;
    // The one-time setup, through pkexec: asks for the password once.
    QString setup();

    // `lens relay run <n>`: replaces this process with the relay's pipeline.
    // Returns only when it can't, with the reason.
    QString runRelay(int device);

    const Paths &paths() const { return m_paths; }

private:
    Status build(const QList<Camera> &probe);
    QString writeWireplumberRule(const QList<Relay> &relays, bool *changed);
    QString writeUnitTemplate();
    QString runAsRoot(const QString &script, const QString &reason);
    QString makeLoopback(const Relay &relay);
    QString removeLoopback(const Relay &relay);

    Paths m_paths;
    QList<Camera> m_probe;
};

QJsonObject statusToJson(const Status &status);

// Runs a command and waits for it; false (with stderr in *error) when it fails.
bool runCommand(const QString &program, const QStringList &arguments, QString *error = nullptr,
                int timeoutMs = 30000, QString *output = nullptr);
