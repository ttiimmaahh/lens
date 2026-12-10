#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QTimer>

class QSocketNotifier;

// Tells Lens when something about the cameras changed, from events rather
// than a timer: inotify on /dev for cameras plugged in and out (and udev
// granting this user access a moment later), inotify IN_OPEN and IN_CLOSE on
// each /dev/video file for apps starting and stopping a camera, and file
// watches on the relay list and WirePlumber's saved default camera.
//
// Each signal comes once per burst: an app opening a camera opens it several
// times in a row.
class DeviceWatcher : public QObject {
    Q_OBJECT

public:
    explicit DeviceWatcher(QString devRoot = "/dev", QStringList files = defaultFiles(), QObject *parent = nullptr);
    ~DeviceWatcher() override;

    static QStringList defaultFiles();
    bool ok() const { return m_fd >= 0; }

signals:
    // A camera appeared or disappeared: worth probing formats again.
    void devicesChanged();
    // A camera was opened or closed, or a setting file changed: worth looking
    // again at who uses what, without probing (the probe opens devices, which
    // would bring this signal back).
    void usageChanged();

private:
    void readEvents();
    void watchDevices();
    void watchFiles();

    QString m_devRoot;
    QStringList m_files;
    int m_fd = -1;
    int m_devWatch = -1;
    QHash<int, QString> m_deviceWatches;
    QSocketNotifier *m_notifier = nullptr;
    QFileSystemWatcher m_fileWatcher;
    QTimer m_devicesTimer;
    QTimer m_usageTimer;
};
