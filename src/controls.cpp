#include "controls.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

int openDevice(const QString &devicePath) {
    const QByteArray path = QFile::encodeName(devicePath);
    int fd = ::open(path.constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        fd = ::open(path.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    return fd;
}

int xioctl(int fd, unsigned long request, void *argument) {
    int result;
    do
        result = ::ioctl(fd, request, argument);
    while (result < 0 && errno == EINTR);
    return result;
}

bool isTrue(const QString &text) {
    static const QStringList words { "on", "true", "yes", "1" };
    return words.contains(text);
}

bool isFalse(const QString &text) {
    static const QStringList words { "off", "false", "no", "0" };
    return words.contains(text);
}

} // namespace

bool Control::accepts(qint64 candidate) const {
    if (candidate < minimum || candidate > maximum)
        return false;
    if (type == Menu) {
        for (const ControlChoice &choice : choices)
            if (choice.value == candidate)
                return true;
        return false;
    }
    return step <= 1 || (candidate - minimum) % step == 0;
}

QString controlKey(const QString &name) {
    QString key;
    for (const QChar c : name.toLower()) {
        if (c.isLetterOrNumber() && c.unicode() < 128)
            key += c;
        else if (!key.isEmpty() && !key.endsWith('_'))
            key += '_';
    }
    while (key.endsWith('_'))
        key.chop(1);
    return key;
}

QList<Control> readControls(const QString &devicePath) {
    QList<Control> controls;
    const int fd = openDevice(devicePath);
    if (fd < 0)
        return controls;

    v4l2_query_ext_ctrl query {};
    query.id = V4L2_CTRL_FLAG_NEXT_CTRL;
    while (xioctl(fd, VIDIOC_QUERY_EXT_CTRL, &query) == 0) {
        const quint32 id = query.id;
        query.id |= V4L2_CTRL_FLAG_NEXT_CTRL;
        if (query.flags & (V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_WRITE_ONLY))
            continue;

        Control control;
        switch (query.type) {
        case V4L2_CTRL_TYPE_INTEGER:
            control.type = Control::Integer;
            break;
        case V4L2_CTRL_TYPE_BOOLEAN:
            control.type = Control::Boolean;
            break;
        case V4L2_CTRL_TYPE_MENU:
        case V4L2_CTRL_TYPE_INTEGER_MENU:
            control.type = Control::Menu;
            break;
        default:
            continue; // buttons, strings, arrays: nothing to slide
        }
        control.id = id;
        control.name = QString::fromUtf8(reinterpret_cast<const char *>(query.name),
                                         int(strnlen(reinterpret_cast<const char *>(query.name), sizeof query.name)));
        control.key = controlKey(control.name);
        control.minimum = query.minimum;
        control.maximum = query.maximum;
        control.step = qMax<qint64>(1, qint64(query.step));
        control.defaultValue = query.default_value;
        control.inactive = query.flags & V4L2_CTRL_FLAG_INACTIVE;

        if (control.type == Control::Menu) {
            for (qint64 index = query.minimum; index <= query.maximum; ++index) {
                v4l2_querymenu item {};
                item.id = id;
                item.index = quint32(index);
                if (xioctl(fd, VIDIOC_QUERYMENU, &item) != 0)
                    continue; // drivers leave out entries they don't support
                const QString label = query.type == V4L2_CTRL_TYPE_INTEGER_MENU
                    ? QString::number(item.value)
                    : QString::fromUtf8(reinterpret_cast<const char *>(item.name),
                                        int(strnlen(reinterpret_cast<const char *>(item.name), sizeof item.name)));
                control.choices << ControlChoice { index, label };
            }
            if (control.choices.isEmpty())
                continue;
        }

        v4l2_control value {};
        value.id = id;
        if (xioctl(fd, VIDIOC_G_CTRL, &value) != 0)
            continue;
        control.value = value.value;
        controls << control;
    }
    ::close(fd);
    return controls;
}

bool writeControl(const QString &devicePath, quint32 id, qint64 value, QString *error) {
    const int fd = openDevice(devicePath);
    if (fd < 0) {
        if (error)
            *error = QString::fromLocal8Bit(strerror(errno));
        return false;
    }
    v4l2_control control {};
    control.id = id;
    control.value = qint32(value);
    const bool ok = xioctl(fd, VIDIOC_S_CTRL, &control) == 0;
    if (!ok && error)
        *error = QString::fromLocal8Bit(strerror(errno));
    ::close(fd);
    return ok;
}

bool parseControlValue(const Control &control, const QString &input, qint64 *value, QString *error) {
    const QString text = input.trimmed().toLower();
    qint64 candidate = 0;
    bool ok = false;
    if (text == "default") {
        candidate = control.defaultValue;
        ok = true;
    } else if (control.type == Control::Boolean) {
        ok = isTrue(text) || isFalse(text);
        candidate = isTrue(text) ? 1 : 0;
    } else {
        candidate = text.toLongLong(&ok);
        if (!ok && control.type == Control::Menu) {
            for (const ControlChoice &choice : control.choices) {
                if (choice.label.toLower() == text || controlKey(choice.label) == controlKey(text)) {
                    candidate = choice.value;
                    ok = true;
                    break;
                }
            }
        }
    }
    if (ok && control.accepts(candidate)) {
        *value = candidate;
        return true;
    }
    if (error) {
        if (control.type == Control::Boolean) {
            *error = QString("%1 is on or off").arg(control.key);
        } else if (control.type == Control::Menu) {
            QStringList labels;
            for (const ControlChoice &choice : control.choices)
                labels << QString("%1 (%2)").arg(choice.value).arg(choice.label);
            *error = QString("%1 is one of %2").arg(control.key, labels.join(", "));
        } else if (control.step > 1) {
            *error = QString("%1 is %2 to %3 in steps of %4").arg(control.key).arg(control.minimum).arg(control.maximum).arg(control.step);
        } else {
            *error = QString("%1 is %2 to %3").arg(control.key).arg(control.minimum).arg(control.maximum);
        }
    }
    return false;
}

QStringList applyControls(const QList<Control> &controls, const QMap<QString, qint64> &saved,
                          const std::function<bool(const Control &, qint64)> &set) {
    QStringList applied;
    for (const bool governing : { true, false }) {
        for (const Control &control : controls) {
            if ((control.type != Control::Integer) != governing)
                continue;
            const auto found = saved.constFind(control.key);
            if (found == saved.constEnd() || !control.accepts(found.value()))
                continue;
            if (set(control, found.value()))
                applied << control.key;
        }
    }
    return applied;
}

ControlStore::ControlStore(QString path) : m_path(std::move(path)) {}

QString ControlStore::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/lens/controls.json";
}

QMap<QString, QMap<QString, qint64>> ControlStore::load(QString *error) const {
    QMap<QString, QMap<QString, qint64>> cameras;
    QFile file(m_path);
    if (!file.exists())
        return cameras;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return cameras;
    }
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = parse.error != QJsonParseError::NoError ? parse.errorString() : QString("not a JSON object");
        return cameras;
    }
    const QJsonObject root = document.object().value("cameras").toObject();
    for (auto camera = root.begin(); camera != root.end(); ++camera) {
        QMap<QString, qint64> values;
        const QJsonObject object = camera.value().toObject();
        for (auto value = object.begin(); value != object.end(); ++value)
            if (value.value().isDouble())
                values.insert(value.key(), qint64(value.value().toDouble()));
        if (!values.isEmpty())
            cameras.insert(camera.key(), values);
    }
    return cameras;
}

bool ControlStore::save(const QMap<QString, QMap<QString, qint64>> &cameras, QString *error) const {
    QJsonObject root;
    for (auto camera = cameras.begin(); camera != cameras.end(); ++camera) {
        if (camera.value().isEmpty())
            continue;
        QJsonObject values;
        for (auto value = camera.value().begin(); value != camera.value().end(); ++value)
            values.insert(value.key(), double(value.value()));
        root.insert(camera.key(), values);
    }
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(QJsonObject { { "cameras", root } }).toJson()) < 0
        || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}
