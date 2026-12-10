#include "relays.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

QString Relay::loopbackLabel() const {
    // "(Lens)" says where the camera comes from in a meeting app's list, and
    // the name is cut first so the suffix always fits v4l2loopback's 31.
    return safeLabel(safeLabel(name).left(31 - 7).trimmed() + " (Lens)");
}

RelayStore::RelayStore(QString path) : m_path(std::move(path)) {}

QString RelayStore::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/lens/relays.json";
}

QList<Relay> RelayStore::load(QString *error) const {
    QList<Relay> relays;
    QFile file(m_path);
    if (!file.exists())
        return relays;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return relays;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = parseError.errorString();
        return relays;
    }
    for (const QJsonValue &value : document.object().value("relays").toArray()) {
        const QJsonObject object = value.toObject();
        Relay relay;
        relay.serial = object.value("serial").toString();
        relay.source = object.value("source").toString();
        relay.name = object.value("name").toString();
        relay.device = object.value("device").toInt();
        relay.fps = object.value("fps").toInt(30);
        relay.height = object.value("height").toInt(0);
        relay.mirror = object.value("mirror").toBool(false);
        relay.flip = object.value("flip").toBool(false);
        relay.rotate = object.value("rotate").toInt(0);
        CaptureMode mode;
        if (parseCaptureMode(object.value("mode").toString(), &mode) && !captureCaps(mode).isEmpty())
            relay.mode = mode.key();
        // A hand-edited file mustn't point a relay at a device Lens doesn't own.
        if (relay.serial.isEmpty() || relay.source.isEmpty() || relay.device < firstLoopback
            || relay.device > lastLoopback || relay.fps < 1 || relay.fps > 120 || relay.height < 0
            || relay.height > 4320 || relay.rotate % 90 != 0)
            continue;
        relays << relay;
    }
    return relays;
}

bool RelayStore::save(const QList<Relay> &relays, QString *error) const {
    QJsonArray array;
    for (const Relay &relay : relays) {
        array.append(QJsonObject {
            { "serial", relay.serial },
            { "source", relay.source },
            { "name", relay.name },
            { "device", relay.device },
            { "fps", relay.fps },
            { "height", relay.height },
            { "mirror", relay.mirror },
            { "flip", relay.flip },
            { "rotate", ((relay.rotate % 360) + 360) % 360 },
            { "mode", relay.mode },
        });
    }
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(QJsonObject { { "relays", array } }).toJson()) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

const Relay *relayForSerial(const QList<Relay> &relays, const QString &serial) {
    for (const Relay &relay : relays)
        if (relay.serial == serial)
            return &relay;
    return nullptr;
}

const Relay *relayForDevice(const QList<Relay> &relays, int device) {
    for (const Relay &relay : relays)
        if (relay.device == device)
            return &relay;
    return nullptr;
}

int freeLoopback(const QList<Relay> &relays, const QString &devRoot) {
    for (int device = firstLoopback; device <= lastLoopback; ++device) {
        if (!relayForDevice(relays, device) && !QFileInfo::exists(QString("%1/video%2").arg(devRoot).arg(device)))
            return device;
    }
    return 0;
}

QString safeLabel(const QString &name) {
    QString label;
    for (const QChar c : name) {
        const bool plain = (c.isLetterOrNumber() && c.unicode() < 128) || QStringLiteral(" ._()-").contains(c);
        label += plain ? c : QChar(' ');
    }
    label = label.simplified().left(31).trimmed();
    return label.isEmpty() ? QStringLiteral("Camera") : label;
}

QSize relayOutputSize(const Relay &relay, int sourceWidth, int sourceHeight) {
    const bool sideways = relay.rotate == 90 || relay.rotate == 270;
    int width = sideways ? sourceHeight : sourceWidth;
    int height = sideways ? sourceWidth : sourceHeight;
    if (relay.height > 0 && width > 0 && height > 0 && relay.height != height) {
        // A multiple of 16: an odd row width gets misread by apps reading
        // the loopback, and the picture comes out sheared.
        width = qMax(16, int(qRound(double(width) * relay.height / height / 16.0)) * 16);
        height = relay.height;
    }
    return { width, height };
}

QStringList relayPipeline(const Relay &relay, int sourceWidth, int sourceHeight) {
    QStringList pipeline { "-q", "v4l2src", "device=" + relay.source };
    CaptureMode mode;
    if (parseCaptureMode(relay.mode, &mode) && !captureCaps(mode).isEmpty()) {
        pipeline << "!" << captureCaps(mode);
        if (mode.fourcc == "MJPG")
            pipeline << "!" << "jpegdec";
    }
    pipeline << "!" << "videorate" << "!" << QString("video/x-raw,framerate=%1/1").arg(relay.fps);
    static const QHash<int, QString> turns { { 90, "clockwise" }, { 180, "rotate-180" }, { 270, "counterclockwise" } };
    // Turning and scaling happen in I420, and the picture is converted to
    // NV12 only at the end: v4l2sink stops with "failed to acquire a buffer:
    // eos" (v4l2loopback 0.15) when videoflip hands it NV12 directly. An
    // untouched picture still goes through in the camera's own format.
    if (turns.contains(relay.rotate) || relay.mirror || relay.flip || relay.height > 0)
        pipeline << "!" << "videoconvert" << "!" << "video/x-raw,format=I420";
    if (turns.contains(relay.rotate))
        pipeline << "!" << "videoflip" << "method=" + turns.value(relay.rotate);
    if (relay.mirror)
        pipeline << "!" << "videoflip" << "method=horizontal-flip";
    if (relay.flip)
        pipeline << "!" << "videoflip" << "method=vertical-flip";
    if (relay.height > 0) {
        const QSize size = relayOutputSize(relay, sourceWidth, sourceHeight);
        // Without the camera's size, the height alone keeps its shape.
        const QString caps = sourceWidth > 0
            ? QString("video/x-raw,width=%1,height=%2,pixel-aspect-ratio=1/1").arg(size.width()).arg(size.height())
            : QString("video/x-raw,height=%1,pixel-aspect-ratio=1/1").arg(relay.height);
        pipeline << "!" << "videoscale" << "!" << caps;
    }
    // videoconvert passes the camera's own NV12 through untouched when it
    // has it, and converts only when it doesn't.
    // The colorimetry is fixed too (sRGB, 2:4:7:1, the one v4l2loopback
    // reports to readers): it won't change the format
    // while an app is reading, so a relay restarted for a mirror or a flip
    // must write exactly what it wrote before, or the app's camera stops.
    pipeline << "!" << "videoconvert" << "!" << "video/x-raw,format=NV12,colorimetry=2:4:7:1" << "!" << "queue"
             << "!" << "v4l2sink" << "device=" + relay.loopbackPath() << "sync=false";
    return pipeline;
}

const QList<int> &relayHeights() {
    static const QList<int> heights { 0, 1080, 720, 540, 360 };
    return heights;
}

const QList<int> &relayRates() {
    static const QList<int> rates { 15, 24, 25, 30, 50, 60 };
    return rates;
}

QSize relayInputSize(const Relay &relay, int cameraWidth, int cameraHeight) {
    CaptureMode mode;
    if (parseCaptureMode(relay.mode, &mode))
        return { mode.width, mode.height };
    return { cameraWidth, cameraHeight };
}

bool applyRelaySetting(Relay *relay, const QString &key, const QString &rawValue, QString *error) {
    const QString value = rawValue.trimmed().toLower();
    auto onOff = [&](bool *target) {
        static const QStringList on { "on", "true", "yes", "1" }, off { "off", "false", "no", "0" };
        if (on.contains(value))
            *target = true;
        else if (off.contains(value))
            *target = false;
        else {
            *error = QString("%1 takes on or off, not %2").arg(key, rawValue);
            return false;
        }
        return true;
    };
    bool number = false;
    if (key == "fps") {
        const int fps = value.toInt(&number);
        if (!number || fps < 1 || fps > 120) {
            *error = QString("fps takes a whole number from 1 to 120, not %1").arg(rawValue);
            return false;
        }
        relay->fps = fps;
        return true;
    }
    if (key == "size" || key == "height") {
        QString text = value;
        if (text.endsWith('p'))
            text.chop(1);
        const int height = text == "camera" || text == "native" || text == "same" ? 0 : text.toInt(&number);
        if ((!number && height != 0) || height < 0 || height > 4320 || height % 2) {
            *error = QString("size takes camera or an even height such as 720, not %1").arg(rawValue);
            return false;
        }
        relay->height = height;
        return true;
    }
    if (key == "mirror")
        return onOff(&relay->mirror);
    if (key == "flip")
        return onOff(&relay->flip);
    if (key == "rotate") {
        const int degrees = value.toInt(&number);
        if (!number || degrees % 90 != 0) {
            *error = QString("rotate takes 0, 90, 180 or 270, not %1").arg(rawValue);
            return false;
        }
        relay->rotate = ((degrees % 360) + 360) % 360;
        return true;
    }
    if (key == "mode") {
        if (value == "camera" || value == "current" || value.isEmpty()) {
            relay->mode.clear();
            return true;
        }
        CaptureMode mode;
        if (!parseCaptureMode(rawValue, &mode) || captureCaps(mode).isEmpty()) {
            *error = QString("mode takes camera or one from `lens modes`, such as MJPG:1280x720@30, not %1").arg(rawValue);
            return false;
        }
        relay->mode = mode.key();
        return true;
    }
    *error = QString("Unknown setting %1: use size, fps, mirror, flip, rotate or mode").arg(key);
    return false;
}

QString relayUnitTemplate(const QString &lensBinary) {
    return QString(
               "# Written by Lens. Feeds a camera into its compatibility-mode loopback,\n"
               "# /dev/video%i, at a frame rate apps accept.\n"
               "[Unit]\n"
               "Description=Lens compatibility relay into /dev/video%i\n"
               "After=pipewire.service\n"
               "StartLimitIntervalSec=0\n"
               "\n"
               "[Service]\n"
               "ExecStart=\"%1\" relay run %i\n"
               "# Retries until the camera is plugged in, so it comes back by itself.\n"
               "Restart=always\n"
               "RestartSec=10\n"
               "\n"
               "[Install]\n"
               "WantedBy=graphical-session.target\n")
        .arg(lensBinary);
}

QString wireplumberRule(const QList<Relay> &relays) {
    QStringList matches;
    for (const Relay &relay : relays) {
        // A camera without a USB serial has nothing stable to match.
        if (relay.serial.startsWith("video"))
            continue;
        matches << QString("      { device.serial = \"%1\" }").arg(relay.serial);
    }
    if (matches.isEmpty())
        return {};
    return "# Written by Lens. Hides the cameras Lens relays in compatibility mode, so\n"
           "# apps pick the relayed camera instead and the relay can open the original.\n"
           "monitor.v4l2.rules = [\n"
           "  {\n"
           "    matches = [\n"
        + matches.join(",\n")
        + "\n    ]\n"
          "    actions = { update-props = { device.disabled = true } }\n"
          "  }\n"
          "]\n";
}

QString setupScript() {
    return QStringLiteral(R"SH(set -eu
command -v v4l2loopback-ctl >/dev/null || { echo "lens: v4l2loopback-ctl is missing; install v4l2loopback-utils" >&2; exit 3; }

cat > /etc/udev/rules.d/70-lens-v4l2loopback.rules <<'RULE'
# Written by Lens. Lets the person at the machine (not a remote login) make and
# remove virtual cameras with v4l2loopback, so compatibility mode needs no password.
KERNEL=="v4l2loopback", SUBSYSTEM=="misc", TAG+="uaccess"
RULE
cat > /etc/modules-load.d/lens.conf <<'CONF'
# Written by Lens: compatibility mode makes its virtual cameras with v4l2loopback.
v4l2loopback
CONF
modprobe v4l2loopback
udevadm control --reload
udevadm trigger --action=change /dev/v4l2loopback
udevadm settle

# Lens used to make each virtual camera with a system unit. The relay makes it
# itself now; the unit is disabled without stopping it, so a camera in use
# stays until the next boot.
for conf in /etc/lens/loopback-*.conf; do
  [ -e "$conf" ] || continue
  nr=${conf##*-}
  nr=${nr%.conf}
  systemctl disable "lens-loopback@$nr.service" 2>/dev/null || true
  rm -f "$conf"
done
rm -f /etc/systemd/system/lens-loopback@.service
rmdir /etc/lens 2>/dev/null || true
systemctl daemon-reload
)SH");
}
