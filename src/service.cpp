#include "service.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

#include <unistd.h>

#include <vector>

namespace {

QString systemctlUser(const QString &verb, const QString &unit) {
    QString output;
    runCommand("systemctl", { "--user", verb, unit }, nullptr, 10000, &output);
    return output.trimmed();
}

// The apps using a device: whoever has it open, except PipeWire (which opens
// it for the apps behind it, named separately), Lens's own relay, and this
// process.
void addUsers(const QString &devicePath, QStringList *users) {
    if (devicePath.isEmpty())
        return;
    const int self = int(getpid());
    for (const Holder &holder : holdersOf(devicePath)) {
        if (holder.relay || holder.pid == self || holder.name == "pipewire" || holder.name == "wireplumber")
            continue;
        if (!users->contains(holder.name))
            *users << holder.name;
    }
}

bool writeIfChanged(const QString &path, const QString &contents, bool *changed, QString *error) {
    QFile current(path);
    if (current.open(QIODevice::ReadOnly) && current.readAll() == contents.toUtf8()) {
        *changed = false;
        return true;
    }
    current.close();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents.toUtf8()) < 0 || !file.commit()) {
        *error = QString("Couldn't write %1: %2").arg(path, file.errorString());
        return false;
    }
    *changed = true;
    return true;
}

} // namespace

bool runCommand(const QString &program, const QStringList &arguments, QString *error, int timeoutMs, QString *output) {
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForStarted(5000)) {
        if (error)
            *error = QString("%1 isn't installed").arg(program);
        return false;
    }
    const bool finished = process.waitForFinished(timeoutMs);
    if (output)
        *output = QString::fromUtf8(process.readAllStandardOutput());
    if (!finished) {
        process.kill();
        process.waitForFinished(1000);
        if (error)
            *error = QString("%1 didn't finish").arg(program);
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error) {
            const QString stderrText = QString::fromUtf8(process.readAllStandardError()).trimmed();
            *error = stderrText.isEmpty() ? QString("%1 failed (exit %2)").arg(program).arg(process.exitCode()) : stderrText;
        }
        return false;
    }
    return true;
}

bool Status::anyInUse() const {
    for (const CameraStatus &camera : cameras)
        if (camera.inUse())
            return true;
    return false;
}

const CameraStatus *Status::find(const QString &which) const {
    bool numeric = false;
    const int position = which.toInt(&numeric);
    if (numeric && position >= 1 && position <= cameras.size())
        return &cameras[position - 1];
    for (const CameraStatus &camera : cameras) {
        if (camera.camera.serial == which || (!camera.camera.devicePath.isEmpty() && camera.camera.devicePath == which)
            || (camera.hasRelay && camera.relay.loopbackPath() == which))
            return &camera;
    }
    return nullptr;
}

Service::Service() : Service(Paths {}) {}

Service::Service(Paths paths) : m_paths(std::move(paths)) {
    const QString config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (m_paths.userUnits.isEmpty())
        m_paths.userUnits = config + "/systemd/user";
    if (m_paths.wireplumberDir.isEmpty())
        m_paths.wireplumberDir = config + "/wireplumber/wireplumber.conf.d";
    if (m_paths.lensBinary.isEmpty())
        // Run from an AppImage, the binary lives in a mount that goes away
        // when it exits; the relay unit has to run the AppImage itself.
        m_paths.lensBinary = qEnvironmentVariableIsSet("APPIMAGE") ? qEnvironmentVariable("APPIMAGE")
                                                                   : QCoreApplication::applicationFilePath();
}

Status Service::collect() {
    m_probe = probeCameras(m_paths.sys, m_paths.dev, m_paths.byId);
    return build(m_probe);
}

Status Service::collect(const QList<Camera> &cached) {
    return build(cached);
}

Status Service::build(const QList<Camera> &probe) {
    Status status;
    QString relayError;
    const QList<Relay> relays = RelayStore(m_paths.relays).load(&relayError);
    if (!relayError.isEmpty())
        status.error = QString("Couldn't read %1: %2").arg(m_paths.relays, relayError);
    const PipeWireState pipewire = readPipeWire();
    status.pipewireOk = pipewire.ok;
    status.setupNeeded = !canMakeLoopbacks();

    QStringList loopbacks;
    for (const Relay &relay : relays)
        loopbacks << relay.loopbackPath();

    auto finish = [&](CameraStatus &entry) {
        if (entry.hasRelay) {
            const QString active = systemctlUser("is-active", entry.relay.unitName());
            // A relay being restarted (after a settings change, or retrying
            // for a busy camera) is starting, not paused: only a stopped unit
            // means the user freed the camera.
            entry.relayState = !entry.connected                                                     ? "waiting"
                : active == "active"                                                                  ? "running"
                : active == "activating" || active == "reloading" || active == "deactivating"         ? "starting"
                                                                                                      : "paused";
        } else {
            entry.relayState = "off";
        }
        entry.useDevice = entry.hasRelay ? entry.relay.loopbackPath() : entry.camera.devicePath;
        if (const PipeWireCamera *node = pipewire.forDevice(entry.useDevice)) {
            entry.nodeId = node->nodeId;
            entry.isDefault = !pipewire.defaultNodeName.isEmpty() && node->nodeName == pipewire.defaultNodeName;
            for (const QString &consumer : node->consumers)
                if (!entry.users.contains(consumer))
                    entry.users << consumer;
        }
        addUsers(entry.useDevice, &entry.users);
        // With the relay paused, an app such as OBS may have the original.
        if (entry.hasRelay && entry.connected)
            addUsers(entry.camera.devicePath, &entry.users);
        status.cameras << entry;
    };

    for (const Camera &camera : probe) {
        if (loopbacks.contains(camera.devicePath))
            continue; // shown with the camera it relays
        CameraStatus entry;
        entry.camera = camera;
        if (const Relay *relay = relayForSerial(relays, camera.serial)) {
            entry.hasRelay = true;
            entry.relay = *relay;
        }
        finish(entry);
    }
    // A relayed camera that's unplugged still has its relay to show.
    for (const Relay &relay : relays) {
        bool seen = false;
        for (const CameraStatus &entry : std::as_const(status.cameras))
            seen = seen || (entry.hasRelay && entry.relay.device == relay.device);
        if (seen)
            continue;
        CameraStatus entry;
        entry.connected = false;
        entry.camera.name = relay.name;
        entry.camera.serial = relay.serial;
        entry.hasRelay = true;
        entry.relay = relay;
        finish(entry);
    }
    return status;
}

QString Service::enableRelay(const QString &which) {
    const Status status = collect();
    const CameraStatus *entry = status.find(which);
    if (!entry)
        return QString("No camera called %1").arg(which);
    if (entry->hasRelay)
        return {}; // already on
    if (!entry->connected)
        return QString("%1 isn't connected").arg(entry->camera.name);

    const RelayStore store(m_paths.relays);
    QString error;
    QList<Relay> relays = store.load(&error);
    if (!error.isEmpty())
        return QString("Couldn't read %1: %2").arg(store.path(), error);

    Relay relay;
    relay.serial = entry->camera.serial;
    relay.source = entry->camera.byIdPath.isEmpty() ? entry->camera.devicePath : entry->camera.byIdPath;
    relay.name = entry->camera.name;
    relay.device = freeLoopback(relays, m_paths.dev);
    if (!relay.device)
        return QString("Every compatibility camera number (%1 to %2) is taken").arg(firstLoopback).arg(lastLoopback);

    // The one-time setup comes first, so cancelling its password prompt
    // changes nothing.
    if (!canMakeLoopbacks()) {
        if (const QString problem = setup(); !problem.isEmpty())
            return problem;
    }
    if (const QString problem = makeLoopback(relay); !problem.isEmpty())
        return problem;

    relays << relay;
    if (!store.save(relays, &error))
        return QString("Couldn't save %1: %2").arg(store.path(), error);
    if (const QString problem = writeUnitTemplate(); !problem.isEmpty())
        return problem;
    runCommand("systemctl", { "--user", "daemon-reload" });

    // Hide the original before starting the relay: while PipeWire has it
    // open for an app, the relay can't.
    bool changed = false;
    if (const QString problem = writeWireplumberRule(relays, &changed); !problem.isEmpty())
        return problem;
    if (changed)
        runCommand("systemctl", { "--user", "restart", "wireplumber.service" });
    if (!runCommand("systemctl", { "--user", "enable", "--now", relay.unitName() }, &error))
        return QString("Couldn't start the relay: %1").arg(error);

    // Return once apps can see the new camera (WirePlumber takes a moment
    // after a restart), and keep it the default if the original was.
    const bool wasDefault = entry->isDefault;
    for (int i = 0; i < 40; ++i) {
        const PipeWireState pipewire = readPipeWire();
        if (const PipeWireCamera *node = pipewire.forDevice(relay.loopbackPath())) {
            if (wasDefault)
                runCommand("wpctl", { "set-default", QString::number(node->nodeId) });
            break;
        }
        usleep(250 * 1000);
    }
    return {};
}

QString Service::disableRelay(const QString &which) {
    const Status status = collect();
    const CameraStatus *entry = status.find(which);
    if (!entry)
        return QString("No camera called %1").arg(which);
    if (!entry->hasRelay)
        return {};
    const Relay relay = entry->relay;
    const bool wasRunning = entry->relayState == "running" || entry->relayState == "starting";

    // The relay lets go of the loopback before it is removed.
    runCommand("systemctl", { "--user", "disable", "--now", relay.unitName() });
    QString error = removeLoopback(relay);
    if (!error.isEmpty() && wasRunning) {
        runCommand("systemctl", { "--user", "enable", "--now", relay.unitName() });
        return error;
    }
    error.clear();

    const RelayStore store(m_paths.relays);
    QList<Relay> relays = store.load(&error);
    relays.removeIf([&](const Relay &r) { return r.device == relay.device; });
    if (!store.save(relays, &error))
        return QString("Couldn't save %1: %2").arg(store.path(), error);
    bool changed = false;
    if (const QString problem = writeWireplumberRule(relays, &changed); !problem.isEmpty())
        return problem;
    if (changed)
        runCommand("systemctl", { "--user", "restart", "wireplumber.service" });
    return {};
}

QString Service::pauseRelay(const QString &which) {
    const Status status = collect(m_probe);
    const CameraStatus *entry = status.find(which);
    if (!entry || !entry->hasRelay)
        return QString("%1 isn't in compatibility mode").arg(which);
    QString error;
    if (!runCommand("systemctl", { "--user", "stop", entry->relay.unitName() }, &error))
        return error;
    return {};
}

QString Service::resumeRelay(const QString &which) {
    const Status status = collect(m_probe);
    const CameraStatus *entry = status.find(which);
    if (!entry || !entry->hasRelay)
        return QString("%1 isn't in compatibility mode").arg(which);
    // The binary may have moved since the unit was written (installed, say).
    if (const QString problem = writeUnitTemplate(); !problem.isEmpty())
        return problem;
    runCommand("systemctl", { "--user", "daemon-reload" });
    QString error;
    if (!runCommand("systemctl", { "--user", "start", entry->relay.unitName() }, &error))
        return error;
    return {};
}

QString Service::configureRelay(const QString &which, const QList<QPair<QString, QString>> &settings) {
    const Status status = collect(m_probe.isEmpty() ? probeCameras(m_paths.sys, m_paths.dev, m_paths.byId) : m_probe);
    const CameraStatus *entry = status.find(which);
    if (!entry || !entry->hasRelay)
        return QString("%1 isn't in compatibility mode").arg(which);
    const RelayStore store(m_paths.relays);
    QString error;
    QList<Relay> relays = store.load(&error);
    if (!error.isEmpty())
        return QString("Couldn't read %1: %2").arg(store.path(), error);
    for (Relay &relay : relays) {
        if (relay.device != entry->relay.device)
            continue;
        // All or nothing: one bad value changes none of them.
        Relay changed = relay;
        for (const auto &setting : settings)
            if (!applyRelaySetting(&changed, setting.first, setting.second, &error))
                return error;
        if (!changed.mode.isEmpty() && changed.mode != relay.mode && entry->connected) {
            // Matched by value, so 60/1 finds the camera's 60000/1000.
            CaptureMode wanted;
            parseCaptureMode(changed.mode, &wanted);
            bool offered = false;
            for (const CaptureMode &mode : entry->camera.modes) {
                if (mode == wanted) {
                    changed.mode = mode.key();
                    offered = true;
                }
            }
            if (!offered)
                return QString("%1 doesn't offer %2; `lens modes %3` lists what it does")
                    .arg(entry->camera.name, changed.mode, which);
        }
        relay = changed;
    }
    if (!store.save(relays, &error))
        return QString("Couldn't save %1: %2").arg(store.path(), error);
    if ((entry->relayState == "running" || entry->relayState == "starting")
        && !runCommand("systemctl", { "--user", "restart", entry->relay.unitName() }, &error))
        return QString("Couldn't restart the relay: %1").arg(error);
    return {};
}

QString Service::setControl(const QString &which, const QString &key, const QString &text) {
    const Status status = collect();
    const CameraStatus *entry = status.find(which);
    if (!entry || !entry->connected)
        return QString("No connected camera called %1").arg(which);
    const Control *control = nullptr;
    for (const Control &candidate : entry->camera.controls)
        if (candidate.key == key)
            control = &candidate;
    if (!control) {
        QStringList keys;
        for (const Control &candidate : entry->camera.controls)
            keys << candidate.key;
        if (keys.isEmpty())
            return QString("%1 has no image controls").arg(entry->camera.name);
        return QString("%1 has no control called %2; it has %3").arg(entry->camera.name, key, keys.join(", "));
    }
    qint64 value = 0;
    QString error;
    if (!parseControlValue(*control, text, &value, &error))
        return error;
    if (!writeControl(entry->camera.devicePath, control->id, value, &error))
        return QString("%1 refused %2=%3: %4").arg(entry->camera.name, key).arg(value).arg(error);

    const ControlStore store(m_paths.controls);
    auto saved = store.load(&error);
    if (!error.isEmpty())
        return QString("Couldn't read %1: %2").arg(store.path(), error);
    if (value == control->defaultValue)
        saved[entry->camera.serial].remove(key);
    else
        saved[entry->camera.serial].insert(key, value);
    if (!store.save(saved, &error))
        return QString("Couldn't save %1: %2").arg(store.path(), error);
    return {};
}

QString Service::resetControls(const QString &which) {
    const Status status = collect();
    const CameraStatus *entry = status.find(which);
    if (!entry || !entry->connected)
        return QString("No connected camera called %1").arg(which);
    // Numbers first, while the switches that govern them still allow it.
    for (const bool governing : { false, true })
        for (const Control &control : entry->camera.controls)
            if ((control.type != Control::Integer) == governing && control.value != control.defaultValue)
                writeControl(entry->camera.devicePath, control.id, control.defaultValue);

    const ControlStore store(m_paths.controls);
    QString error;
    auto saved = store.load(&error);
    if (!error.isEmpty())
        return QString("Couldn't read %1: %2").arg(store.path(), error);
    if (saved.remove(entry->camera.serial) && !store.save(saved, &error))
        return QString("Couldn't save %1: %2").arg(store.path(), error);
    return {};
}

QStringList Service::applySavedControls(const Camera &camera) {
    if (camera.loopback || camera.devicePath.isEmpty())
        return {};
    const auto saved = ControlStore(m_paths.controls).load().value(camera.serial);
    if (saved.isEmpty())
        return {};
    const QList<Control> controls = camera.controls.isEmpty() ? readControls(camera.devicePath) : camera.controls;
    return applyControls(controls, saved, [&](const Control &control, qint64 value) {
        return control.value == value || writeControl(camera.devicePath, control.id, value);
    });
}

QString Service::setDefault(const QString &which) {
    const Status status = collect(m_probe.isEmpty() ? probeCameras(m_paths.sys, m_paths.dev, m_paths.byId) : m_probe);
    const CameraStatus *entry = status.find(which);
    if (!entry)
        return QString("No camera called %1").arg(which);
    if (!entry->nodeId)
        return QString("PipeWire doesn't offer %1 right now").arg(entry->camera.name);
    QString error;
    if (!runCommand("wpctl", { "set-default", QString::number(entry->nodeId) }, &error))
        return error;
    return {};
}

QString Service::runRelay(int device) {
    QString error;
    const QList<Relay> relays = RelayStore(m_paths.relays).load(&error);
    const Relay *relay = relayForDevice(relays, device);
    if (!relay)
        return QString("No relay into /dev/video%1 in %2").arg(device).arg(m_paths.relays);
    if (!QFileInfo::exists(relay->source))
        return QString("%1 isn't connected (%2)").arg(relay->name, relay->source);
    // After a reboot the relay makes its own virtual camera again.
    if (const QString problem = makeLoopback(*relay); !problem.isEmpty())
        return problem;

    // argv[0] is "lens-relay", so holdersOf() can tell this process from an
    // app using the camera.
    // The camera's size decides the width when the relay scales it.
    Camera source;
    probeDevice(relay->source, &source);
    const QSize input = relayInputSize(*relay, source.width, source.height);
    source.width = input.width();
    source.height = input.height();
    // A camera that was just plugged in has forgotten its image settings.
    source.serial = relay->serial;
    applySavedControls(source);

    std::vector<QByteArray> storage { "lens-relay" };
    for (const QString &argument : relayPipeline(*relay, source.width, source.height))
        storage.push_back(argument.toUtf8());
    std::vector<char *> argv;
    for (QByteArray &argument : storage)
        argv.push_back(argument.data());
    argv.push_back(nullptr);
    execvp("gst-launch-1.0", argv.data());
    return QString("Couldn't run gst-launch-1.0: %1").arg(QString::fromLocal8Bit(strerror(errno)));
}

QString Service::writeWireplumberRule(const QList<Relay> &relays, bool *changed) {
    const QString path = m_paths.wireplumberDir + "/60-lens-relays.conf";
    const QString rule = wireplumberRule(relays);
    if (rule.isEmpty()) {
        *changed = QFile::exists(path);
        if (*changed && !QFile::remove(path))
            return QString("Couldn't remove %1").arg(path);
        return {};
    }
    QString error;
    if (!writeIfChanged(path, rule, changed, &error))
        return error;
    return {};
}

QString Service::writeUnitTemplate() {
    bool changed = false;
    QString error;
    if (!writeIfChanged(m_paths.userUnits + "/lens-relay@.service", relayUnitTemplate(m_paths.lensBinary), &changed, &error))
        return error;
    return {};
}

bool Service::canMakeLoopbacks() const {
    return access(loopbackControl, R_OK | W_OK) == 0;
}

QString Service::setup() {
    return runAsRoot(setupScript(), "Lens needs a one-time setup to make virtual cameras without a password");
}

QString Service::makeLoopback(const Relay &relay) {
    const QString path = relay.loopbackPath();
    if (QFileInfo::exists(path)) {
        // Only ever reuse a virtual device; a real camera at that number is a mistake.
        if (!QFileInfo(QString("/sys/class/video4linux/video%1").arg(relay.device)).canonicalFilePath().startsWith("/sys/devices/virtual/"))
            return QString("%1 is a real camera, not one Lens made").arg(path);
        return {};
    }
    if (!canMakeLoopbacks())
        return QString("Lens can't make virtual cameras until its one-time setup has run (`lens setup`)");
    // Not exclusive_caps: a device that says it captures only once the relay
    // writes looks output-only when it's made, at login, and PipeWire never
    // looks again, so apps would never see it.
    QString error;
    if (!runCommand("v4l2loopback-ctl", { "add", "-n", relay.loopbackLabel(), "-x", "0", "-b", "4", path }, &error))
        return QString("Couldn't make the virtual camera: %1").arg(error);
    // udev gives this user the new device a moment after the kernel makes it.
    for (int i = 0; i < 40 && access(QFile::encodeName(path).constData(), R_OK | W_OK) != 0; ++i)
        usleep(50 * 1000);
    if (access(QFile::encodeName(path).constData(), R_OK | W_OK) != 0)
        return QString("%1 was made, but this user can't open it").arg(path);
    return {};
}

QString Service::removeLoopback(const Relay &relay) {
    const QString path = relay.loopbackPath();
    if (!QFileInfo::exists(path))
        return {};
    if (!QFileInfo(QString("/sys/class/video4linux/video%1").arg(relay.device)).canonicalFilePath().startsWith("/sys/devices/virtual/"))
        return {};
    if (!canMakeLoopbacks()) {
        if (const QString problem = setup(); !problem.isEmpty())
            return problem;
    }
    QString error;
    // An app still reading it keeps it busy; it goes when they let go, or at the next boot.
    if (!runCommand("v4l2loopback-ctl", { "delete", path }, &error))
        return QString("Couldn't remove %1 (an app may still have it open): %2").arg(path, error);
    return {};
}

QString Service::runAsRoot(const QString &script, const QString &reason) {
    // pkexec runs a file, so the password dialog shows a short command
    // instead of the whole script.
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = QDir::tempPath();
    const QString path = runtime + "/lens-setup.sh";
    {
        QSaveFile file(path);
        file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly) || file.write(script.toUtf8()) < 0 || !file.commit())
            return QString("Couldn't write %1: %2").arg(path, file.errorString());
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    const QStringList command { "/bin/sh", path };

    // On Omarchy, the dialog can say why it's asking; without it, it still works.
    if (!QStandardPaths::findExecutable("omarchy-shell").isEmpty())
        runCommand("omarchy-shell", { "-q", "omarchy.polkit", "expect", command.join(' '), reason }, nullptr, 5000);

    QProcess pkexec;
    pkexec.start("pkexec", command);
    if (!pkexec.waitForStarted(5000))
        return "pkexec isn't installed";
    // The person may take a while to type the password.
    pkexec.waitForFinished(10 * 60 * 1000);
    QFile::remove(path);
    if (pkexec.state() != QProcess::NotRunning) {
        pkexec.kill();
        pkexec.waitForFinished(1000);
        return "The password prompt timed out";
    }
    // pkexec exits 126 when the dialog is dismissed and 127 when it isn't authorized.
    if (pkexec.exitCode() == 126 || pkexec.exitCode() == 127)
        return "Cancelled";
    if (pkexec.exitCode() != 0) {
        const QString stderrText = QString::fromUtf8(pkexec.readAllStandardError()).trimmed();
        return stderrText.isEmpty() ? QString("The setup failed (exit %1)").arg(pkexec.exitCode()) : stderrText;
    }
    return {};
}

QJsonObject statusToJson(const Status &status) {
    QJsonArray cameras;
    for (const CameraStatus &entry : status.cameras) {
        QJsonObject camera {
            { "id", entry.camera.serial },
            { "name", entry.camera.name },
            { "device", entry.camera.devicePath },
            { "connected", entry.connected },
            { "loopback", entry.camera.loopback },
            { "default", entry.isDefault },
            { "inUse", entry.inUse() },
            { "users", QJsonArray::fromStringList(entry.users) },
            { "needsCompatibility", entry.needsCompatibility() },
            { "useDevice", entry.useDevice },
            { "node", entry.nodeId },
        };
        if (entry.connected) {
            camera.insert("format", QJsonObject {
                                        { "fourcc", entry.camera.fourcc },
                                        { "width", entry.camera.width },
                                        { "height", entry.camera.height },
                                        { "fps", entry.camera.rate.fps() },
                                        { "fpsText", formatRate(entry.camera.rate) },
                                    });
        }
        QJsonObject relay { { "state", entry.relayState } };
        if (entry.hasRelay) {
            relay.insert("device", entry.relay.loopbackPath());
            relay.insert("name", entry.relay.loopbackLabel());
            relay.insert("fps", entry.relay.fps);
            relay.insert("height", entry.relay.height);
            relay.insert("mirror", entry.relay.mirror);
            relay.insert("flip", entry.relay.flip);
            relay.insert("rotate", entry.relay.rotate);
            const QSize input = relayInputSize(entry.relay, entry.camera.width, entry.camera.height);
            const QSize size = relayOutputSize(entry.relay, input.width(), input.height());
            relay.insert("mode", entry.relay.mode);
            relay.insert("width", size.width());
            relay.insert("outputHeight", size.height());
        }
        camera.insert("relay", relay);
        QJsonArray controls;
        for (const Control &control : entry.camera.controls) {
            QJsonObject object {
                { "key", control.key },
                { "name", control.name },
                { "id", double(control.id) },
                { "type", control.type == Control::Boolean ? "bool" : control.type == Control::Menu ? "menu" : "int" },
                { "min", double(control.minimum) },
                { "max", double(control.maximum) },
                { "step", double(control.step) },
                { "default", double(control.defaultValue) },
                { "value", double(control.value) },
                { "inactive", control.inactive },
            };
            if (control.type == Control::Menu) {
                QJsonArray choices;
                for (const ControlChoice &choice : control.choices)
                    choices.append(QJsonObject { { "value", double(choice.value) }, { "label", choice.label } });
                object.insert("choices", choices);
            }
            controls.append(object);
        }
        camera.insert("controls", controls);
        QJsonArray modes;
        for (const CaptureMode &mode : entry.camera.modes)
            modes.append(QJsonObject {
                { "key", mode.key() },
                { "fourcc", mode.fourcc },
                { "width", mode.width },
                { "height", mode.height },
                { "fps", mode.rate.fps() },
                { "fpsText", formatRate(mode.rate) },
            });
        camera.insert("modes", modes);
        cameras.append(camera);
    }
    QJsonObject json {
        { "cameras", cameras },
        { "anyInUse", status.anyInUse() },
        { "pipewire", status.pipewireOk },
        { "setupNeeded", status.setupNeeded },
        { "version", QCoreApplication::applicationVersion() },
    };
    if (!status.error.isEmpty())
        json.insert("error", status.error);
    return json;
}
