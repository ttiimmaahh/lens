#include "devicewatcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSocketNotifier>
#include <QStandardPaths>

#include "relays.h"

#include <sys/inotify.h>
#include <unistd.h>

DeviceWatcher::DeviceWatcher(QString devRoot, QStringList files, QObject *parent)
    : QObject(parent), m_devRoot(std::move(devRoot)), m_files(std::move(files)) {
    // A burst of events (an app probing every camera, udev settling) becomes one signal.
    m_devicesTimer.setSingleShot(true);
    m_devicesTimer.setInterval(250);
    m_usageTimer.setSingleShot(true);
    m_usageTimer.setInterval(150);
    connect(&m_devicesTimer, &QTimer::timeout, this, [this] {
        watchDevices();
        emit devicesChanged();
    });
    connect(&m_usageTimer, &QTimer::timeout, this, &DeviceWatcher::usageChanged);

    m_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_fd >= 0) {
        // IN_ATTRIB: udev sets the camera's ACL just after creating it, and
        // only then can this user open it.
        m_devWatch = inotify_add_watch(m_fd, QFile::encodeName(m_devRoot).constData(), IN_CREATE | IN_DELETE | IN_ATTRIB);
        m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
        connect(m_notifier, &QSocketNotifier::activated, this, &DeviceWatcher::readEvents);
        watchDevices();
    }

    connect(&m_fileWatcher, &QFileSystemWatcher::fileChanged, this, [this] {
        watchFiles();
        m_usageTimer.start();
    });
    connect(&m_fileWatcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        watchFiles();
        m_usageTimer.start();
    });
    watchFiles();
}

DeviceWatcher::~DeviceWatcher() {
    if (m_fd >= 0)
        ::close(m_fd);
}

QStringList DeviceWatcher::defaultFiles() {
    return {
        RelayStore::defaultPath(),
        // WirePlumber saves the chosen default camera here.
        QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/wireplumber/default-nodes",
    };
}

void DeviceWatcher::watchDevices() {
    if (m_fd < 0)
        return;
    for (auto it = m_deviceWatches.cbegin(); it != m_deviceWatches.cend(); ++it)
        inotify_rm_watch(m_fd, it.key());
    m_deviceWatches.clear();
    // A device this user can't read can't be watched, and isn't one of theirs.
    for (const QString &node : QDir(m_devRoot).entryList({ "video*" }, QDir::System | QDir::Files)) {
        const QString path = m_devRoot + "/" + node;
        const int watch = inotify_add_watch(m_fd, QFile::encodeName(path).constData(), IN_OPEN | IN_CLOSE);
        if (watch >= 0)
            m_deviceWatches.insert(watch, path);
    }
}

void DeviceWatcher::watchFiles() {
    // A file replaced by a rename stops being watched, and one that doesn't
    // exist yet can't be: watch it when it's there, and its folder until then.
    for (const QString &file : std::as_const(m_files)) {
        if (QFileInfo::exists(file)) {
            if (!m_fileWatcher.files().contains(file))
                m_fileWatcher.addPath(file);
        }
        const QString folder = QFileInfo(file).absolutePath();
        if (QFileInfo::exists(folder) && !m_fileWatcher.directories().contains(folder))
            m_fileWatcher.addPath(folder);
    }
}

void DeviceWatcher::readEvents() {
    alignas(inotify_event) char buffer[4096];
    for (;;) {
        const ssize_t length = ::read(m_fd, buffer, sizeof buffer);
        if (length <= 0)
            break;
        for (ssize_t offset = 0; offset < length;) {
            const auto *event = reinterpret_cast<const inotify_event *>(buffer + offset);
            offset += ssize_t(sizeof(inotify_event) + event->len);
            if (event->wd == m_devWatch) {
                if (event->len && QByteArray(event->name).startsWith("video"))
                    m_devicesTimer.start();
            } else if (event->mask & IN_IGNORED) {
                m_deviceWatches.remove(event->wd);
            } else if (event->mask & (IN_OPEN | IN_CLOSE)) {
                m_usageTimer.start();
            }
        }
    }
}
