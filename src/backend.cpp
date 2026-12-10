#include "backend.h"

#include <QCoreApplication>
#include <QEventLoopLocker>
#include <QPointer>
#include <QThread>
#include <QVariantMap>

#include "devicewatcher.h"

namespace {

// Threads still running when the backend goes, so its destructor can wait
// for them rather than have them report to an object that's gone.
QList<QPointer<QThread>> &threads() {
    static QList<QPointer<QThread>> list;
    return list;
}

void startThread(QObject *owner, std::function<void()> work) {
    QThread *thread = QThread::create(std::move(work));
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    threads().removeIf([](const QPointer<QThread> &t) { return t.isNull(); });
    threads() << thread;
    Q_UNUSED(owner)
    thread->start();
}

} // namespace

Backend::Backend(Service::Paths paths, bool live, QObject *parent) : QObject(parent), m_paths(std::move(paths)) {
    m_saveControls.setSingleShot(true);
    m_saveControls.setInterval(400);
    connect(&m_saveControls, &QTimer::timeout, this, [this] {
        const auto pending = m_pendingControls;
        m_pendingControls.clear();
        act("control", [pending](Service &s) {
            for (auto camera = pending.begin(); camera != pending.end(); ++camera)
                for (auto control = camera.value().begin(); control != camera.value().end(); ++control)
                    if (const QString problem = s.setControl(camera.key(), control.key(), QString::number(control.value()));
                        !problem.isEmpty())
                        return problem;
            return QString();
        }, true);
    });
    if (!live)
        return;
    m_watcher = new DeviceWatcher("/dev", DeviceWatcher::defaultFiles(), this);
    connect(m_watcher, &DeviceWatcher::devicesChanged, this, [this] { look(true); });
    connect(m_watcher, &DeviceWatcher::usageChanged, this, [this] { look(false); });
    refresh();
}

Backend::~Backend() {
    for (const QPointer<QThread> &thread : std::as_const(threads()))
        if (thread)
            thread->wait();
}

void Backend::refresh() { look(true); }

void Backend::look(bool probe) {
    // One look at a time; events during it ask for one more afterwards.
    if (m_looking) {
        m_lookAgain = true;
        m_probeAgain = m_probeAgain || probe;
        return;
    }
    m_looking = true;
    const bool fullProbe = probe || m_probe.isEmpty();
    const QList<Camera> cached = m_probe;
    const QStringList present = m_present;
    const bool first = !m_loaded;
    const Service::Paths paths = m_paths;
    QPointer<Backend> self(this);
    startThread(this, [self, paths, cached, fullProbe, present, first] {
        Service service(paths);
        Status status = fullProbe ? service.collect() : service.collect(cached);
        if (fullProbe) {
            // A camera that was just plugged in has forgotten its image
            // controls; the bar's `lens watch` does the same when it runs.
            bool restored = false;
            for (const Camera &camera : service.lastProbe())
                if ((first || !present.contains(camera.serial)) && !service.applySavedControls(camera).isEmpty())
                    restored = true;
            if (restored)
                status = service.collect();
        }
        const QList<Camera> probe = fullProbe ? service.lastProbe() : cached;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, status, probe, fullProbe] {
            if (!self)
                return;
            if (fullProbe) {
                // A cached look hands back the probe it started with, which
                // may predate a control just set; only a fresh probe replaces it.
                self->m_probe = probe;
                self->m_present.clear();
                for (const Camera &camera : probe)
                    self->m_present << camera.serial;
            }
            self->m_looking = false;
            self->apply(status);
            if (self->m_lookAgain) {
                const bool again = self->m_probeAgain;
                self->m_lookAgain = self->m_probeAgain = false;
                self->look(again);
            }
        }, Qt::QueuedConnection);
    });
}

void Backend::act(const QString &action, std::function<QString(Service &)> work, bool quiet) {
    if (!quiet) {
        if (m_busy)
            return;
        m_busy = true;
        emit busyChanged();
    }
    clearProblem();
    const Service::Paths paths = m_paths;
    const QList<Camera> cached = m_probe;
    QPointer<Backend> self(this);
    // The app stays running, windowless, until the action is done: closing
    // the window mid-password-prompt mustn't leave a half-made relay.
    auto locker = std::make_shared<QEventLoopLocker>();
    startThread(this, [self, paths, work, action, locker, quiet] {
        Service service(paths);
        const QString problem = work(service);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, problem, action, locker, quiet] {
            if (!self)
                return;
            if (!quiet) {
                self->m_busy = false;
                emit self->busyChanged();
            }
            if (!problem.isEmpty()) {
                self->m_problem = problem;
                self->m_problemAction = action;
                emit self->problemChanged();
            }
            self->look(true);
        }, Qt::QueuedConnection);
    });
}

void Backend::enableRelay(const QString &id) {
    act("enable", [id](Service &s) { return s.enableRelay(id); });
}

void Backend::disableRelay(const QString &id) {
    act("disable", [id](Service &s) { return s.disableRelay(id); });
}

void Backend::pauseRelay(const QString &id) {
    act("pause", [id](Service &s) { return s.pauseRelay(id); });
}

void Backend::resumeRelay(const QString &id) {
    act("resume", [id](Service &s) { return s.resumeRelay(id); });
}

void Backend::makeDefault(const QString &id) {
    act("default", [id](Service &s) { return s.setDefault(id); });
}

void Backend::configureRelay(const QString &id, const QString &key, const QString &value) {
    act("configure", [id, key, value](Service &s) { return s.configureRelay(id, { { key, value } }); });
}

void Backend::setControl(const QString &id, const QString &key, int value) {
    for (Camera &camera : m_probe) {
        if (camera.serial != id)
            continue;
        for (Control &control : camera.controls) {
            if (control.key != key || !control.accepts(value))
                continue;
            // An ioctl, quick enough for the GUI thread, so the picture
            // follows the slider. The probe kept for cached looks learns the
            // value too, or the next one would put the slider back.
            if (control.value != value && writeControl(camera.devicePath, control.id, value))
                control.value = value;
            m_pendingControls[id][key] = value;
            m_saveControls.start();
            return;
        }
    }
}

void Backend::resetControls(const QString &id) {
    m_pendingControls.remove(id);
    act("reset", [id](Service &s) { return s.resetControls(id); });
}

void Backend::clearProblem() {
    if (m_problem.isEmpty() && m_problemAction.isEmpty())
        return;
    m_problem.clear();
    m_problemAction.clear();
    emit problemChanged();
}

void Backend::setStatus(const Status &status) { apply(status); }

void Backend::apply(const Status &status) {
    QVariantList cameras;
    for (const CameraStatus &camera : status.cameras)
        cameras << cameraToVariant(camera);
    m_cameras = cameras;
    m_pipewireOk = status.pipewireOk;
    m_setupNeeded = status.setupNeeded;
    m_loaded = true;
    emit camerasChanged();
}

QVariantMap Backend::cameraToVariant(const CameraStatus &camera) {
    const QSize input = relayInputSize(camera.relay, camera.camera.width, camera.camera.height);
    const QSize output = camera.hasRelay ? relayOutputSize(camera.relay, input.width(), input.height()) : QSize(0, 0);
    QVariantList modes;
    for (const CaptureMode &mode : camera.camera.modes)
        modes << QVariantMap {
            { "key", mode.key() },
            { "fourcc", mode.fourcc },
            { "width", mode.width },
            { "height", mode.height },
            { "fps", mode.rate.fps() },
        };
    QVariantList controls;
    bool changed = false;
    for (const Control &control : camera.camera.controls) {
        QVariantList choices;
        for (const ControlChoice &choice : control.choices)
            choices << QVariantMap { { "value", int(choice.value) }, { "label", choice.label } };
        controls << QVariantMap {
            { "key", control.key },
            { "name", control.name },
            { "type", control.type == Control::Boolean ? "bool" : control.type == Control::Menu ? "menu" : "int" },
            { "min", int(control.minimum) },
            { "max", int(control.maximum) },
            { "step", int(control.step) },
            { "defaultValue", int(control.defaultValue) },
            { "value", int(control.value) },
            { "inactive", control.inactive },
            { "choices", choices },
        };
        changed = changed || control.value != control.defaultValue;
    }
    return {
        { "id", camera.camera.serial },
        { "name", camera.camera.name },
        { "device", camera.camera.devicePath },
        { "connected", camera.connected },
        { "loopback", camera.camera.loopback },
        { "fourcc", camera.camera.fourcc },
        { "width", camera.camera.width },
        { "height", camera.camera.height },
        { "fps", camera.camera.rate.fps() },
        { "wholeRate", camera.camera.rate.whole() },
        { "needsCompatibility", camera.needsCompatibility() },
        { "relay", camera.relayState },
        { "relayName", camera.hasRelay ? camera.relay.loopbackLabel() : QString() },
        { "relayDevice", camera.hasRelay ? camera.relay.loopbackPath() : QString() },
        { "relayFps", camera.hasRelay ? camera.relay.fps : 0 },
        { "relayHeight", camera.hasRelay ? camera.relay.height : 0 },
        { "relayMirror", camera.hasRelay && camera.relay.mirror },
        { "relayFlip", camera.hasRelay && camera.relay.flip },
        { "relayRotate", camera.hasRelay ? camera.relay.rotate : 0 },
        { "relayWidth", output.width() },
        { "relayOutputHeight", output.height() },
        { "relayMode", camera.hasRelay ? camera.relay.mode : QString() },
        { "modes", modes },
        { "useDevice", camera.useDevice },
        { "isDefault", camera.isDefault },
        { "canBeDefault", camera.nodeId != 0 },
        { "users", camera.users },
        { "inUse", camera.inUse() },
        { "controls", controls },
        { "controlsChanged", changed },
    };
}
