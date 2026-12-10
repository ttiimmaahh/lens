#pragma once

#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariantList>

#include <functional>

#include "service.h"

class DeviceWatcher;

// The window's view of the cameras. Every look and every action runs on a
// worker thread, since each waits on other programs (pw-dump, systemctl, a
// password prompt), and the result comes back as a property change.
class Backend : public QObject {
    Q_OBJECT
    // One map per camera; see cameraToVariant() for the keys.
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY camerasChanged)
    // True while an action (not a refresh) is running.
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // The last action's problem, in English from the service; empty after a success.
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    // Which action the problem came from: "enable", "disable", "pause", "resume", "default".
    Q_PROPERTY(QString problemAction READ problemAction NOTIFY problemChanged)
    Q_PROPERTY(bool pipewireOk READ pipewireOk NOTIFY camerasChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY camerasChanged)
    // Compatibility mode needs the one-time setup (one password prompt) first.
    Q_PROPERTY(bool setupNeeded READ setupNeeded NOTIFY camerasChanged)

public:
    // Each job gets its own Service built from these paths, so jobs on
    // different threads share nothing. A backend that isn't live neither
    // looks nor watches until asked, which is what the window tests want.
    explicit Backend(Service::Paths paths = {}, bool live = true, QObject *parent = nullptr);
    ~Backend() override;

    QVariantList cameras() const { return m_cameras; }
    bool busy() const { return m_busy; }
    QString problem() const { return m_problem; }
    QString problemAction() const { return m_problemAction; }
    bool pipewireOk() const { return m_pipewireOk; }
    bool loaded() const { return m_loaded; }
    bool setupNeeded() const { return m_setupNeeded; }

    // A full look, probing formats again.
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void enableRelay(const QString &id);
    Q_INVOKABLE void disableRelay(const QString &id);
    Q_INVOKABLE void pauseRelay(const QString &id);
    Q_INVOKABLE void resumeRelay(const QString &id);
    Q_INVOKABLE void makeDefault(const QString &id);
    // One output setting: "size", "fps", "mirror", "flip" or "rotate".
    Q_INVOKABLE void configureRelay(const QString &id, const QString &key, const QString &value);
    // An image control, set on the camera at once (a slider being dragged)
    // and saved for the camera once it has settled.
    Q_INVOKABLE void setControl(const QString &id, const QString &key, int value);
    Q_INVOKABLE void resetControls(const QString &id);
    Q_INVOKABLE void clearProblem();

    // For tests: show this status as if a look had returned it.
    void setStatus(const Status &status);

    static QVariantMap cameraToVariant(const CameraStatus &camera);

signals:
    void camerasChanged();
    void busyChanged();
    void problemChanged();

private:
    void look(bool probe);
    // A quiet action (saving a control) doesn't mark the window busy, which
    // would disable the slider being dragged, and runs even while another is.
    void act(const QString &action, std::function<QString(Service &)> work, bool quiet = false);
    void apply(const Status &status);

    Service::Paths m_paths;
    DeviceWatcher *m_watcher = nullptr;
    QVariantList m_cameras;
    QList<Camera> m_probe;
    bool m_busy = false;
    bool m_looking = false;
    bool m_lookAgain = false;
    bool m_probeAgain = false;
    bool m_pipewireOk = true;
    bool m_loaded = false;
    bool m_setupNeeded = false;
    QString m_problem;
    QString m_problemAction;
    // Controls moved but not yet saved: camera id to key to value.
    QHash<QString, QHash<QString, int>> m_pendingControls;
    QTimer m_saveControls;
    // The cameras seen so far, so one that appears gets its saved controls back.
    QStringList m_present;
};
