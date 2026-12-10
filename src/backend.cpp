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
    const Service::Paths paths = m_paths;
    QPointer<Backend> self(this);
    startThread(this, [self, paths, cached, fullProbe] {
        Service service(paths);
        Status status = fullProbe ? service.collect() : service.collect(cached);
        const QList<Camera> probe = fullProbe ? service.lastProbe() : cached;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, status, probe] {
            if (!self)
                return;
            self->m_probe = probe;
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

void Backend::act(const QString &action, std::function<QString(Service &)> work) {
    if (m_busy)
        return;
    m_busy = true;
    emit busyChanged();
    clearProblem();
    const Service::Paths paths = m_paths;
    const QList<Camera> cached = m_probe;
    QPointer<Backend> self(this);
    // The app stays running, windowless, until the action is done: closing
    // the window mid-password-prompt mustn't leave a half-made relay.
    auto locker = std::make_shared<QEventLoopLocker>();
    startThread(this, [self, paths, work, action, locker] {
        Service service(paths);
        const QString problem = work(service);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, problem, action, locker] {
            if (!self)
                return;
            self->m_busy = false;
            emit self->busyChanged();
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
        { "relayWidth", camera.hasRelay ? relayOutputSize(camera.relay, camera.camera.width, camera.camera.height).width() : 0 },
        { "relayOutputHeight", camera.hasRelay ? relayOutputSize(camera.relay, camera.camera.width, camera.camera.height).height() : 0 },
        { "useDevice", camera.useDevice },
        { "isDefault", camera.isDefault },
        { "canBeDefault", camera.nodeId != 0 },
        { "users", camera.users },
        { "inUse", camera.inUse() },
    };
}
