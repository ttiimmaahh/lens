#include "camerafeed.h"

#include <QFile>
#include <QVideoFrame>
#include <QVideoFrameFormat>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <vector>

namespace {

int xioctl(int fd, unsigned long request, void *argument) {
    int result;
    do
        result = ::ioctl(fd, request, argument);
    while (result < 0 && errno == EINTR);
    return result;
}

QString lastError() { return QString::fromLocal8Bit(strerror(errno)); }

struct Plane {
    size_t offset = 0; // in the V4L2 buffer
    int stride = 0;    // bytes per row in the V4L2 buffer
    int rows = 0;
    int rowBytes = 0;  // bytes of picture per row
};

struct Planes {
    Plane plane[3];
    int count = 0;
};

// Where each plane of a frame lies in the device's buffer, for the formats
// cameras and the relay deliver; none when the preview can't draw it.
QVideoFrameFormat::PixelFormat planesFor(const v4l2_pix_format &format, Planes *planes) {
    const int w = int(format.width), h = int(format.height), stride = int(format.bytesperline);
    switch (format.pixelformat) {
    case V4L2_PIX_FMT_NV12:
        *planes = { { { 0, stride, h, w }, { size_t(stride) * h, stride, h / 2, w }, {} }, 2 };
        return QVideoFrameFormat::Format_NV12;
    case V4L2_PIX_FMT_YUV420: {
        const size_t luma = size_t(stride) * h;
        const size_t chroma = size_t(stride / 2) * (h / 2);
        *planes = { { { 0, stride, h, w }, { luma, stride / 2, h / 2, w / 2 }, { luma + chroma, stride / 2, h / 2, w / 2 } }, 3 };
        return QVideoFrameFormat::Format_YUV420P;
    }
    case V4L2_PIX_FMT_YUYV:
        *planes = { { { 0, stride, h, w * 2 }, {}, {} }, 1 };
        return QVideoFrameFormat::Format_YUYV;
    case V4L2_PIX_FMT_UYVY:
        *planes = { { { 0, stride, h, w * 2 }, {}, {} }, 1 };
        return QVideoFrameFormat::Format_UYVY;
    default:
        planes->count = 0;
        return QVideoFrameFormat::Format_Invalid;
    }
}

} // namespace

CameraFeed::CameraFeed(QObject *parent) : QObject(parent) {}

CameraFeed::~CameraFeed() { stop(); }

void CameraFeed::setDevice(const QString &device) {
    if (device == m_device)
        return;
    m_device = device;
    emit deviceChanged();
    restart();
}

void CameraFeed::setVideoSink(QVideoSink *sink) {
    if (sink == m_sink)
        return;
    m_sink = sink;
    emit videoSinkChanged();
    restart();
}

void CameraFeed::setActive(bool active) {
    if (active == m_active)
        return;
    m_active = active;
    emit activeChanged();
    restart();
}

void CameraFeed::stop() {
    m_stop = true;
    if (m_thread.joinable())
        m_thread.join();
    m_stop = false;
}

void CameraFeed::restart() {
    stop();
    if (m_streaming) {
        m_streaming = false;
        emit streamingChanged();
    }
    if (m_failures) {
        m_failures = 0;
        m_error.clear();
        emit failuresChanged();
    }
    if (!m_active || m_device.isEmpty() || !m_sink)
        return;
    m_thread = std::thread(&CameraFeed::run, this, m_device, m_sink);
}

void CameraFeed::report(bool streaming, const QString &error) {
    QMetaObject::invokeMethod(this, [this, streaming, error] {
        if (streaming != m_streaming) {
            m_streaming = streaming;
            emit streamingChanged();
        }
        if (streaming && m_failures) {
            m_failures = 0;
            m_error.clear();
            emit failuresChanged();
        } else if (!error.isEmpty()) {
            m_failures += 1;
            m_error = error;
            emit failuresChanged();
        }
    }, Qt::QueuedConnection);
}

// One open of the device after another until told to stop: a relay still
// starting, a camera another app has, or a writer that went away are all
// worth trying again in a moment.
void CameraFeed::run(QString device, QPointer<QVideoSink> sink) {
    using namespace std::chrono;
    auto pause = [this](milliseconds total) {
        for (milliseconds waited { 0 }; waited < total && !m_stop; waited += milliseconds(20))
            std::this_thread::sleep_for(milliseconds(20));
    };

    while (!m_stop) {
        QString problem;
        const int fd = ::open(QFile::encodeName(device).constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        struct Buffer {
            void *start = MAP_FAILED;
            size_t length = 0;
        };
        std::vector<Buffer> buffers;
        bool streamOn = false;

        [&] {
            if (fd < 0) {
                problem = lastError();
                return;
            }
            // The format as it is now, every time: a loopback's size follows
            // whatever its writer last chose.
            v4l2_format format {};
            format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            if (xioctl(fd, VIDIOC_G_FMT, &format) < 0) {
                problem = lastError();
                return;
            }
            Planes planes;
            const QVideoFrameFormat::PixelFormat pixel = planesFor(format.fmt.pix, &planes);
            if (pixel == QVideoFrameFormat::Format_Invalid || format.fmt.pix.width == 0) {
                problem = "unsupported format";
                return;
            }
            const QSize size(int(format.fmt.pix.width), int(format.fmt.pix.height));

            v4l2_requestbuffers request {};
            request.count = 4;
            request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            request.memory = V4L2_MEMORY_MMAP;
            if (xioctl(fd, VIDIOC_REQBUFS, &request) < 0 || request.count == 0) {
                problem = lastError();
                return;
            }
            buffers.resize(request.count);
            for (quint32 i = 0; i < request.count; ++i) {
                v4l2_buffer buffer {};
                buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                buffer.memory = V4L2_MEMORY_MMAP;
                buffer.index = i;
                if (xioctl(fd, VIDIOC_QUERYBUF, &buffer) < 0) {
                    problem = lastError();
                    return;
                }
                buffers[i].length = buffer.length;
                buffers[i].start = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buffer.m.offset);
                if (buffers[i].start == MAP_FAILED || xioctl(fd, VIDIOC_QBUF, &buffer) < 0) {
                    problem = lastError();
                    return;
                }
            }
            v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
                problem = lastError();
                return;
            }
            streamOn = true;

            auto lastFrame = steady_clock::now();
            bool reported = false;
            while (!m_stop) {
                pollfd ready { fd, POLLIN, 0 };
                const int polled = ::poll(&ready, 1, 100);
                if (polled < 0 && errno != EINTR) {
                    problem = lastError();
                    return;
                }
                if (polled <= 0 || !(ready.revents & POLLIN)) {
                    // A writer that stopped for good (the relay restarting
                    // into another format) needs a fresh open to be seen.
                    if (steady_clock::now() - lastFrame > milliseconds(1500))
                        return;
                    continue;
                }
                v4l2_buffer buffer {};
                buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                buffer.memory = V4L2_MEMORY_MMAP;
                if (xioctl(fd, VIDIOC_DQBUF, &buffer) < 0) {
                    if (errno == EAGAIN)
                        continue;
                    problem = lastError();
                    return;
                }
                const Buffer &mapped = buffers[buffer.index];
                QVideoFrame frame(QVideoFrameFormat(size, pixel));
                if (frame.map(QVideoFrame::WriteOnly)) {
                    const auto *source = static_cast<const uchar *>(mapped.start);
                    for (int p = 0; p < planes.count && p < frame.planeCount(); ++p) {
                        const Plane &plane = planes.plane[p];
                        uchar *target = frame.bits(p);
                        const int targetStride = frame.bytesPerLine(p);
                        const int bytes = qMin(plane.rowBytes, targetStride);
                        for (int row = 0; row < plane.rows; ++row) {
                            const size_t from = plane.offset + size_t(row) * plane.stride;
                            if (from + size_t(bytes) > mapped.length)
                                break;
                            std::memcpy(target + size_t(row) * targetStride, source + from, size_t(bytes));
                        }
                    }
                    frame.unmap();
                    QMetaObject::invokeMethod(sink.data(), [sink, frame] {
                        if (sink)
                            sink->setVideoFrame(frame);
                    }, Qt::QueuedConnection);
                }
                xioctl(fd, VIDIOC_QBUF, &buffer);
                lastFrame = steady_clock::now();
                if (!reported) {
                    report(true, {});
                    reported = true;
                }
            }
        }();

        if (streamOn) {
            v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            xioctl(fd, VIDIOC_STREAMOFF, &type);
        }
        for (const Buffer &buffer : buffers)
            if (buffer.start != MAP_FAILED)
                ::munmap(buffer.start, buffer.length);
        if (fd >= 0)
            ::close(fd);
        if (m_stop || !sink)
            break;
        report(false, problem);
        pause(problem.isEmpty() ? milliseconds(50) : milliseconds(300));
    }
}
