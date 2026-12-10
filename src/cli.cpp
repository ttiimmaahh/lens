#include "cli.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <cstdio>

#include "devicewatcher.h"
#include "service.h"

namespace {

const char *usage =
    "Usage: lens [open]                       open the window\n"
    "       lens status [--json]              list the cameras\n"
    "       lens watch                        print the status as a JSON line now and on every change\n"
    "       lens relay on|off <camera>        turn compatibility mode on or off\n"
    "       lens relay pause|resume <camera>  free the camera for another app, or take it back\n"
    "       lens relay set <camera> <setting>=<value>...\n"
    "                                         change what compatibility mode offers:\n"
    "                                         size=camera|1080|720|540|360 fps=<n> mirror=on|off\n"
    "                                         flip=on|off rotate=0|90|180|270 mode=camera|<mode>\n"
    "       lens modes <camera> [--json]      list the modes the camera offers, for mode=\n"
    "       lens controls <camera> [--json]   list the camera's image controls\n"
    "       lens controls <camera> <control>=<value>...\n"
    "                                         change them (a number, on|off, a menu entry, or default);\n"
    "                                         Lens sets them again whenever the camera is plugged in\n"
    "       lens controls <camera> reset      put them all back to the camera's defaults\n"
    "       lens default <camera>             make it the default camera\n"
    "       lens setup                        the one-time setup compatibility mode needs (asks for a password)\n"
    "       lens --help | --version\n"
    "\n"
    "A <camera> is its number in `lens status`, its id, or its /dev/video path.\n";

QTextStream &out() {
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &err() {
    static QTextStream stream(stderr);
    return stream;
}

QString describe(const CameraStatus &camera) {
    QStringList parts;
    if (!camera.connected) {
        parts << "not connected";
    } else if (camera.camera.width) {
        parts << QString("%1×%2 %3 %4 fps")
                     .arg(camera.camera.width)
                     .arg(camera.camera.height)
                     .arg(camera.camera.fourcc, formatRate(camera.camera.rate));
    }
    if (camera.hasRelay)
        parts << QString("compatibility %1 (%2 at %3 fps)").arg(camera.relayState, camera.relay.loopbackPath()).arg(camera.relay.fps);
    else if (camera.needsCompatibility())
        parts << "browsers can't use this frame rate: try `lens relay on`";
    if (camera.isDefault)
        parts << "default";
    if (camera.inUse())
        parts << "in use by " + camera.users.join(", ");
    return parts.join(" · ");
}

int status(bool json) {
    Service service;
    const Status status = service.collect();
    if (json) {
        out() << QJsonDocument(statusToJson(status)).toJson(QJsonDocument::Indented);
        out().flush();
        return 0;
    }
    if (status.cameras.isEmpty())
        out() << "No cameras found.\n";
    for (int i = 0; i < status.cameras.size(); ++i) {
        const CameraStatus &camera = status.cameras[i];
        out() << QString("%1  %2  [%3]\n   %4\n").arg(i + 1).arg(camera.camera.name, camera.camera.serial, describe(camera));
    }
    if (!status.pipewireOk)
        out() << "\nPipeWire didn't answer, so the default camera and apps using cameras through it aren't shown.\n";
    if (!status.error.isEmpty())
        err() << status.error << "\n";
    out().flush();
    return 0;
}

int watch() {
    // One JSON line now and one on every change, for the bar widget. The
    // same line twice in a row isn't printed twice.
    Service service;
    DeviceWatcher watcher;
    QByteArray last;
    bool probe = true;
    auto print = [&] {
        const Status status = probe || service.lastProbe().isEmpty() ? service.collect() : service.collect(service.lastProbe());
        probe = false;
        const QByteArray line = QJsonDocument(statusToJson(status)).toJson(QJsonDocument::Compact);
        if (line == last)
            return;
        last = line;
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    };
    // UVC cameras forget their image controls when unplugged, so each camera
    // that appears (or is here when the watch starts) gets its saved ones back.
    QStringList present;
    auto restoreControls = [&] {
        QStringList now;
        for (const Camera &camera : service.lastProbe()) {
            now << camera.serial;
            if (!present.contains(camera.serial) && !service.applySavedControls(camera).isEmpty())
                probe = true; // the values shown have changed
        }
        present = now;
    };
    QObject::connect(&watcher, &DeviceWatcher::devicesChanged, [&] {
        probe = true;
        print();
        restoreControls();
        if (probe)
            print();
    });
    QObject::connect(&watcher, &DeviceWatcher::usageChanged, print);
    print();
    restoreControls();
    if (probe)
        print();
    return QCoreApplication::exec();
}

QString describeControl(const Control &control) {
    QString range;
    switch (control.type) {
    case Control::Boolean:
        range = "on|off";
        break;
    case Control::Menu: {
        QStringList labels;
        for (const ControlChoice &choice : control.choices)
            labels << QString("%1=%2").arg(choice.value).arg(choice.label);
        range = labels.join(", ");
        break;
    }
    case Control::Integer:
        range = QString("%1…%2").arg(control.minimum).arg(control.maximum);
        if (control.step > 1)
            range += QString(" step %1").arg(control.step);
        break;
    }
    auto shown = [&](qint64 value) {
        if (control.type == Control::Boolean)
            return QString(value ? "on" : "off");
        for (const ControlChoice &choice : control.choices)
            if (choice.value == value)
                return choice.label;
        return QString::number(value);
    };
    QString line = QString("%1 = %2  (%3; default %4)").arg(control.key, shown(control.value), range, shown(control.defaultValue));
    if (control.inactive)
        line += "  inactive";
    return line;
}

int act(const QString &problem);

int modes(const QString &which, bool json) {
    Service service;
    const Status status = service.collect();
    const CameraStatus *entry = status.find(which);
    if (!entry || !entry->connected)
        return act(QString("No connected camera called %1").arg(which));
    if (json) {
        const QJsonObject object = statusToJson(Status { { *entry }, status.pipewireOk, status.setupNeeded, {} });
        out() << QJsonDocument(object.value("cameras").toArray().first().toObject().value("modes").toArray())
                     .toJson(QJsonDocument::Indented);
    } else if (entry->camera.modes.isEmpty()) {
        out() << entry->camera.name << " offers no modes Lens can choose between.\n";
    } else {
        for (const CaptureMode &mode : entry->camera.modes) {
            const bool current = mode.fourcc == entry->camera.fourcc && mode.width == entry->camera.width
                && mode.height == entry->camera.height && mode.rate == entry->camera.rate;
            out() << mode.key().leftJustified(28) << QString("%1×%2 %3 %4 fps").arg(mode.width).arg(mode.height).arg(mode.fourcc, formatRate(mode.rate))
                  << (current ? "  (current)" : "") << "\n";
        }
    }
    out().flush();
    return 0;
}

int controls(const QStringList &arguments) {
    // arguments: <camera> [--json | reset | key=value...]
    Service service;
    const QString which = arguments.value(0);
    const QStringList rest = arguments.mid(1);
    if (rest == QStringList { "reset" })
        return act(service.resetControls(which));
    if (rest.isEmpty() || rest == QStringList { "--json" }) {
        const Status status = service.collect();
        const CameraStatus *entry = status.find(which);
        if (!entry || !entry->connected)
            return act(QString("No connected camera called %1").arg(which));
        if (!rest.isEmpty()) {
            const QJsonObject json = statusToJson(Status { { *entry }, status.pipewireOk, status.setupNeeded, {} });
            out() << QJsonDocument(json.value("cameras").toArray().first().toObject().value("controls").toArray())
                         .toJson(QJsonDocument::Indented);
        } else if (entry->camera.controls.isEmpty()) {
            out() << entry->camera.name << " has no image controls.\n";
        } else {
            for (const Control &control : entry->camera.controls)
                out() << describeControl(control) << "\n";
        }
        out().flush();
        return 0;
    }
    for (const QString &argument : rest) {
        const qsizetype equals = argument.indexOf('=');
        if (equals <= 0) {
            err() << "lens: controls look like brightness=10, not " << argument << "\n";
            err().flush();
            return 2;
        }
        if (const QString problem = service.setControl(which, argument.left(equals), argument.mid(equals + 1)); !problem.isEmpty())
            return act(problem);
    }
    return 0;
}

int act(const QString &problem) {
    if (problem.isEmpty())
        return 0;
    err() << "lens: " << problem << "\n";
    err().flush();
    return 1;
}

} // namespace

bool isCliCommand(const QStringList &arguments) {
    static const QStringList commands { "status", "watch", "relay", "controls", "modes", "default", "setup", "help", "--help", "-h", "--version", "-v" };
    return !arguments.isEmpty() && commands.contains(arguments.first());
}

int runCli(const QStringList &arguments) {
    const QString command = arguments.value(0);
    if (command == "help" || command == "--help" || command == "-h") {
        out() << usage;
        out().flush();
        return 0;
    }
    if (command == "--version" || command == "-v") {
        out() << "lens " << QCoreApplication::applicationVersion() << "\n";
        out().flush();
        return 0;
    }
    if (command == "status")
        return status(arguments.contains("--json"));
    if (command == "watch")
        return watch();
    if (command == "setup" && arguments.size() == 1) {
        Service service;
        if (service.canMakeLoopbacks()) {
            out() << "Already set up: compatibility mode needs no password.\n";
            out().flush();
            return 0;
        }
        return act(service.setup());
    }
    if (command == "modes" && (arguments.size() == 2 || (arguments.size() == 3 && arguments[2] == "--json")))
        return modes(arguments[1], arguments.size() == 3);
    if (command == "controls" && arguments.size() >= 2)
        return controls(arguments.mid(1));
    if (command == "default" && arguments.size() == 2) {
        Service service;
        return act(service.setDefault(arguments[1]));
    }
    if (command == "relay" && arguments.size() >= 4 && arguments[1] == "set") {
        QList<QPair<QString, QString>> settings;
        for (const QString &argument : arguments.mid(3)) {
            const qsizetype equals = argument.indexOf('=');
            if (equals <= 0) {
                err() << "lens: settings look like size=720, not " << argument << "\n";
                err().flush();
                return 2;
            }
            settings.append({ argument.left(equals), argument.mid(equals + 1) });
        }
        Service service;
        return act(service.configureRelay(arguments[2], settings));
    }
    if (command == "relay" && arguments.size() == 3) {
        const QString verb = arguments[1];
        Service service;
        if (verb == "on")
            return act(service.enableRelay(arguments[2]));
        if (verb == "off")
            return act(service.disableRelay(arguments[2]));
        if (verb == "pause")
            return act(service.pauseRelay(arguments[2]));
        if (verb == "resume")
            return act(service.resumeRelay(arguments[2]));
        if (verb == "run") {
            // The relay unit's command; only returns when it can't start.
            bool numeric = false;
            const int device = arguments[2].toInt(&numeric);
            if (numeric)
                return act(service.runRelay(device));
        }
    }
    err() << usage;
    err().flush();
    return 2;
}
