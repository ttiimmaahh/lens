#include "relays.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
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
        // A hand-edited file mustn't point a relay at a device Lens doesn't own.
        if (relay.serial.isEmpty() || relay.source.isEmpty() || relay.device < firstLoopback
            || relay.device > lastLoopback || relay.fps < 1 || relay.fps > 120)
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

QStringList relayPipeline(const Relay &relay) {
    // videoconvert passes the camera's own NV12 through untouched when it has
    // it, and converts only when it doesn't.
    return {
        "-q",
        "v4l2src", "device=" + relay.source,
        "!", "videorate",
        "!", QString("video/x-raw,framerate=%1/1").arg(relay.fps),
        "!", "videoconvert",
        "!", "video/x-raw,format=NV12",
        "!", "queue",
        "!", "v4l2sink", "device=" + relay.loopbackPath(), "sync=false",
    };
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

QString loopbackScript() {
    return QStringLiteral(R"SH(set -eu
cmd=${1:-}
nr=${2:-}
case "$nr" in
  [6-9][0-9]) ;;
  *) echo "lens: the loopback number must be 60 to 99" >&2; exit 2 ;;
esac
virtual() { readlink -f "/sys/class/video4linux/video$nr" | grep -q '^/sys/devices/virtual/'; }
unit="lens-loopback@$nr.service"
case "$cmd" in
  add)
    label=${3:-}
    case "$label" in
      "" | *[!A-Za-z0-9\ ._\(\)-]*) echo "lens: the camera label has characters it can't use" >&2; exit 2 ;;
    esac
    [ ${#label} -le 31 ] || { echo "lens: the camera label is too long" >&2; exit 2; }
    command -v v4l2loopback-ctl >/dev/null || { echo "lens: v4l2loopback-ctl is missing; install v4l2loopback-utils" >&2; exit 3; }
    if [ -e "/dev/video$nr" ] && ! virtual; then
      echo "lens: /dev/video$nr is a real camera" >&2; exit 3
    fi
    install -d -m 0755 /etc/lens
    printf 'LABEL="%s"\n' "$label" > "/etc/lens/loopback-$nr.conf"
    cat > /etc/systemd/system/lens-loopback@.service <<'UNIT'
# Written by Lens. Makes the virtual camera /dev/video%i that a Lens
# compatibility relay writes into, again on every boot.
[Unit]
Description=Lens compatibility camera /dev/video%i
After=systemd-modules-load.service camera-init.service

[Service]
Type=oneshot
RemainAfterExit=yes
EnvironmentFile=/etc/lens/loopback-%i.conf
ExecStartPre=/usr/bin/modprobe v4l2loopback
ExecStart=/bin/sh -c 'test -e /dev/video%i || exec /usr/bin/v4l2loopback-ctl add -n "$$LABEL" -x 1 -b 4 /dev/video%i'
ExecStop=-/usr/bin/v4l2loopback-ctl delete /dev/video%i

[Install]
WantedBy=multi-user.target
UNIT
    systemctl daemon-reload
    systemctl enable --now "$unit"
    ;;
  remove)
    systemctl disable --now "$unit" 2>/dev/null || true
    rm -f "/etc/lens/loopback-$nr.conf"
    if [ -e "/dev/video$nr" ] && virtual && command -v v4l2loopback-ctl >/dev/null; then
      v4l2loopback-ctl delete "/dev/video$nr" || true
    fi
    ;;
  *) echo "lens: unknown loopback command" >&2; exit 2 ;;
esac
)SH");
}
