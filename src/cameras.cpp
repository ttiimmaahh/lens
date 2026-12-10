#include "cameras.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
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
    return true;
}

} // namespace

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
