#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVideoSink>

#include <atomic>
#include <thread>

// The preview's picture, read straight from a /dev/video device with V4L2
// and handed to a VideoOutput's sink. Qt's own Camera was too blunt for the
// preview: it keeps the device open while inactive (which stops the relay
// from changing its format), remembers a device's formats from when it first
// appeared (so a loopback that changed size was drawn scrambled), and adds
// its backend's startup to every reconnect. This asks the device for its
// format each time it opens it, closes it the moment it's told to stop, and
// starts in milliseconds.
class CameraFeed : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString device READ device WRITE setDevice NOTIFY deviceChanged)
    Q_PROPERTY(QVideoSink *videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    // Reads only while true; false closes the device.
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    // Frames are arriving.
    Q_PROPERTY(bool streaming READ streaming NOTIFY streamingChanged)
    // Opens that failed in a row (busy, no writer yet); a frame resets it.
    Q_PROPERTY(int failures READ failures NOTIFY failuresChanged)
    Q_PROPERTY(QString error READ error NOTIFY failuresChanged)

public:
    explicit CameraFeed(QObject *parent = nullptr);
    ~CameraFeed() override;

    QString device() const { return m_device; }
    void setDevice(const QString &device);
    QVideoSink *videoSink() const { return m_sink; }
    void setVideoSink(QVideoSink *sink);
    bool active() const { return m_active; }
    void setActive(bool active);
    bool streaming() const { return m_streaming; }
    int failures() const { return m_failures; }
    QString error() const { return m_error; }

signals:
    void deviceChanged();
    void videoSinkChanged();
    void activeChanged();
    void streamingChanged();
    void failuresChanged();

private:
    void restart();
    void stop();
    void run(QString device, QPointer<QVideoSink> sink);
    void report(bool streaming, const QString &error);

    QString m_device;
    QPointer<QVideoSink> m_sink;
    bool m_active = true;
    bool m_streaming = false;
    int m_failures = 0;
    QString m_error;
    std::thread m_thread;
    std::atomic<bool> m_stop { false };
};
