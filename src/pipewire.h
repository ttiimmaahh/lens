#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

// The cameras as PipeWire sees them, read from `pw-dump`: which node stands
// for which /dev/video device, which node is the default camera, and which
// apps are streaming from each one. Browsers reach cameras through PipeWire,
// so this is the only way to name Chrome as the app using a camera.

struct PipeWireCamera {
    int nodeId = 0;
    QString nodeName;   // "v4l2_input.pci-0000_00_0d.0-usb-0_2.2_1.0"
    QString devicePath; // "/dev/video32"
    QString description;
    QStringList consumers; // the apps whose streams are linked to it, e.g. "Google Chrome"
};

struct PipeWireState {
    bool ok = false; // false when pw-dump couldn't be run or read
    QList<PipeWireCamera> cameras;
    QString defaultNodeName; // the configured default camera, or the current one

    const PipeWireCamera *forDevice(const QString &devicePath) const;
};

PipeWireState parsePipeWireDump(const QByteArray &json);

// Runs pw-dump and parses it; blocks, so call it off the GUI thread.
PipeWireState readPipeWire();
