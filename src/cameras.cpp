#include "cameras.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>

#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>

namespace {

QString readLine(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readLine()).trimmed();
}

QString fourccName(quint32 code) {
    QString name;
    for (int i = 0; i < 4; ++i)
        name += QChar(char((code >> (8 * i)) & 0xff));
    return name.trimmed();
}

int ioctlRetry(int fd, unsigned long request, void *arg) {
    int result;
    do {
        result = ioctl(fd, request, arg);
    } while (result < 0 && errno == EINTR);
    return result;
}

// The discrete modes a single-plane capture node offers. Stepwise sizes and
// rates (rare on webcams) are left out: there's no list to pick from.
QList<CaptureMode> readModes(int fd) {
    QList<CaptureMode> modes;
    v4l2_fmtdesc format {};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    for (format.index = 0; ioctlRetry(fd, VIDIOC_ENUM_FMT, &format) == 0; ++format.index) {
        if (format.flags & V4L2_FMT_FLAG_EMULATED)
            continue;
        v4l2_frmsizeenum size {};
        size.pixel_format = format.pixelformat;
        for (size.index = 0; ioctlRetry(fd, VIDIOC_ENUM_FRAMESIZES, &size) == 0; ++size.index) {
            if (size.type != V4L2_FRMSIZE_TYPE_DISCRETE)
                break;
            v4l2_frmivalenum interval {};
            interval.pixel_format = format.pixelformat;
            interval.width = size.discrete.width;
            interval.height = size.discrete.height;
            for (interval.index = 0; ioctlRetry(fd, VIDIOC_ENUM_FRAMEINTERVALS, &interval) == 0; ++interval.index) {
                if (interval.type != V4L2_FRMIVAL_TYPE_DISCRETE)
                    break;
                CaptureMode mode;
                mode.fourcc = fourccName(format.pixelformat);
                mode.width = int(size.discrete.width);
                mode.height = int(size.discrete.height);
                // A rate is the inverse of the time per frame.
                mode.rate = { int(interval.discrete.denominator), int(interval.discrete.numerator) };
                if (mode.valid() && !captureCaps(mode).isEmpty() && !modes.contains(mode))
                    modes << mode;
            }
        }
    }
    std::stable_sort(modes.begin(), modes.end(), [](const CaptureMode &a, const CaptureMode &b) {
        if (a.width * a.height != b.width * b.height)
            return a.width * a.height > b.width * b.height;
        return a.rate.fps() > b.rate.fps();
    });
    return modes;
}

// What V4L2 says about one open node. False when it doesn't capture video.
bool query(int fd, Camera *camera) {
    v4l2_capability cap {};
    if (ioctlRetry(fd, VIDIOC_QUERYCAP, &cap) < 0)
        return false;
    const quint32 caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
    if (!(caps & (V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_VIDEO_CAPTURE_MPLANE)))
        return false;

    camera->name = tidyCardName(QString::fromUtf8(reinterpret_cast<const char *>(cap.card)));
    camera->driver = QString::fromUtf8(reinterpret_cast<const char *>(cap.driver));
    camera->busInfo = QString::fromUtf8(reinterpret_cast<const char *>(cap.bus_info));
    camera->loopback = camera->driver == "v4l2 loopback";

    const bool mplane = !(caps & V4L2_CAP_VIDEO_CAPTURE);
    v4l2_format format {};
    format.type = mplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctlRetry(fd, VIDIOC_G_FMT, &format) == 0) {
        if (mplane) {
            camera->fourcc = fourccName(format.fmt.pix_mp.pixelformat);
            camera->width = int(format.fmt.pix_mp.width);
            camera->height = int(format.fmt.pix_mp.height);
        } else {
            camera->fourcc = fourccName(format.fmt.pix.pixelformat);
            camera->width = int(format.fmt.pix.width);
            camera->height = int(format.fmt.pix.height);
        }
    }

    // The rate is the inverse of the time per frame.
    v4l2_streamparm parm {};
    parm.type = format.type;
    if (ioctlRetry(fd, VIDIOC_G_PARM, &parm) == 0 && (parm.parm.capture.capability & V4L2_CAP_TIMEPERFRAME)) {
        const v4l2_fract &tpf = parm.parm.capture.timeperframe;
        if (tpf.numerator > 0 && tpf.denominator > 0)
            camera->rate = { int(tpf.denominator), int(tpf.numerator) };
    }
    if (!camera->loopback && !mplane)
        camera->modes = readModes(fd);
    return true;
}

} // namespace

QString CaptureMode::key() const {
    return QString("%1:%2x%3@%4/%5").arg(fourcc).arg(width).arg(height).arg(rate.num).arg(rate.den);
}

bool parseCaptureMode(const QString &text, CaptureMode *mode) {
    static const QRegularExpression pattern("^([A-Za-z0-9]{2,4}):([0-9]+)x([0-9]+)@([0-9]+)(?:/([0-9]+))?$");
    const QRegularExpressionMatch match = pattern.match(text.trimmed());
    if (!match.hasMatch())
        return false;
    CaptureMode parsed;
    parsed.fourcc = match.captured(1).toUpper();
    parsed.width = match.captured(2).toInt();
    parsed.height = match.captured(3).toInt();
    parsed.rate = { match.captured(4).toInt(), match.captured(5).isEmpty() ? 1 : match.captured(5).toInt() };
    if (!parsed.valid())
        return false;
    *mode = parsed;
    return true;
}

QString captureCaps(const CaptureMode &mode) {
    // V4L2's pixel formats by GStreamer's names: the ones UVC cameras and
    // capture cards deliver.
    static const QHash<QString, QString> raw {
        { "YUYV", "YUY2" }, { "UYVY", "UYVY" }, { "NV12", "NV12" }, { "YU12", "I420" }, { "YV12", "YV12" },
        { "RGB3", "RGB" }, { "BGR3", "BGR" },
    };
    QString caps;
    if (mode.fourcc == "MJPG")
        caps = "image/jpeg";
    else if (raw.contains(mode.fourcc))
        caps = "video/x-raw,format=" + raw.value(mode.fourcc);
    else
        return {};
    return caps + QString(",width=%1,height=%2,framerate=%3/%4").arg(mode.width).arg(mode.height).arg(mode.rate.num).arg(mode.rate.den);
}

QString tidyCardName(const QString &card) {
    const QString name = card.trimmed();
    const qsizetype colon = name.indexOf(": ");
    if (colon > 0 && name.mid(colon + 2).trimmed() == name.left(colon).trimmed())
        return name.left(colon).trimmed();
    return name;
}

QString safeSerial(const QString &raw) {
    QString safe;
    for (const QChar c : raw)
        safe += (c.isLetterOrNumber() && c.unicode() < 128) || c == '.' || c == '-' || c == '_' ? c : QChar('_');
    return safe.left(96);
}

QString serialFromById(const QString &byIdName) {
    static const QRegularExpression pattern("^[a-z0-9]+-(.+)-video-index[0-9]+$");
    const QRegularExpressionMatch match = pattern.match(byIdName);
    return match.hasMatch() ? match.captured(1) : QString();
}

QString byIdLinkFor(const QString &devicePath, const QString &byIdRoot) {
    const QString target = QFileInfo(devicePath).canonicalFilePath();
    if (target.isEmpty())
        return {};
    QDir dir(byIdRoot);
    for (const QFileInfo &link : dir.entryInfoList(QDir::System | QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
        if (link.canonicalFilePath() == target)
            return link.absoluteFilePath();
    }
    return {};
}

bool probeDevice(const QString &devicePath, Camera *camera) {
    const int fd = ::open(QFile::encodeName(devicePath).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;
    const bool captures = query(fd, camera);
    ::close(fd);
    camera->devicePath = devicePath;
    return captures;
}

QList<Camera> probeCameras(const QString &sysRoot, const QString &devRoot, const QString &byIdRoot) {
    QList<Camera> cameras;
    const QStringList nodes = QDir(sysRoot).entryList({"video*"}, QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot);
    for (const QString &node : nodes) {
        Camera camera;
        camera.node = node;
        camera.devicePath = devRoot + "/" + node;
        const int fd = ::open(QFile::encodeName(camera.devicePath).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        const bool captures = query(fd, &camera);
        ::close(fd);
        if (!captures)
            continue;
        if (camera.name.isEmpty())
            camera.name = tidyCardName(readLine(sysRoot + "/" + node + "/name"));
        camera.byIdPath = byIdLinkFor(camera.devicePath, byIdRoot);
        const QString serial = serialFromById(QFileInfo(camera.byIdPath).fileName());
        camera.serial = safeSerial(serial.isEmpty() ? node : serial);
        camera.holders = holdersOf(camera.devicePath);
        if (!camera.loopback)
            camera.controls = readControls(camera.devicePath);
        cameras << camera;
    }
    std::sort(cameras.begin(), cameras.end(), [](const Camera &a, const Camera &b) {
        return a.node.mid(5).toInt() < b.node.mid(5).toInt();
    });
    return cameras;
}

QList<Holder> holdersOf(const QString &devicePath, const QString &procRoot) {
    QList<Holder> holders;
    const QStringList pids = QDir(procRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pidName : pids) {
        bool numeric = false;
        const int pid = pidName.toInt(&numeric);
        if (!numeric)
            continue;
        const QString fdDir = procRoot + "/" + pidName + "/fd";
        // Another user's /proc/<pid>/fd can't be listed, and that's fine:
        // the camera's own ACL only lets this user's processes open it.
        const QStringList fds = QDir(fdDir).entryList(QDir::System | QDir::Files | QDir::NoDotAndDotDot);
        for (const QString &fd : fds) {
            if (QFile::symLinkTarget(fdDir + "/" + fd) != devicePath)
                continue;
            Holder holder;
            holder.pid = pid;
            holder.name = readLine(procRoot + "/" + pidName + "/comm");
            // Lens starts its relay with argv[0] set to "lens-relay", so it
            // can tell its own process from an app using the camera.
            QFile cmdline(procRoot + "/" + pidName + "/cmdline");
            if (cmdline.open(QIODevice::ReadOnly))
                holder.relay = cmdline.readAll().split('\0').value(0) == "lens-relay";
            holders << holder;
            break;
        }
    }
    return holders;
}

QString formatRate(const FrameRate &rate) {
    if (!rate.valid())
        return {};
    if (rate.whole())
        return QString::number(rate.num / rate.den);
    QString text = QString::number(rate.fps(), 'f', 2);
    while (text.endsWith('0'))
        text.chop(1);
    return text;
}
