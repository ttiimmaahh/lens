#include "pipewire.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

const PipeWireCamera *PipeWireState::forDevice(const QString &devicePath) const {
    for (const PipeWireCamera &camera : cameras)
        if (camera.devicePath == devicePath)
            return &camera;
    return nullptr;
}

PipeWireState parsePipeWireDump(const QByteArray &json) {
    PipeWireState state;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isArray())
        return state;
    state.ok = true;

    // Who each node and client is, then which nodes feed which.
    QHash<int, QJsonObject> nodeProps;
    QHash<int, QJsonObject> clientProps;
    QList<QPair<int, int>> links;
    QString configuredDefault, currentDefault;

    for (const QJsonValue &value : document.array()) {
        const QJsonObject object = value.toObject();
        const QString type = object.value("type").toString();
        const int id = object.value("id").toInt();
        const QJsonObject info = object.value("info").toObject();
        const QJsonObject props = info.value("props").toObject();
        if (type.endsWith(":Node")) {
            nodeProps.insert(id, props);
        } else if (type.endsWith(":Client")) {
            clientProps.insert(id, props);
        } else if (type.endsWith(":Link")) {
            links.append({ info.value("output-node-id").toInt(), info.value("input-node-id").toInt() });
        } else if (type.endsWith(":Metadata") && object.value("props").toObject().value("metadata.name").toString() == "default") {
            for (const QJsonValue &entry : object.value("metadata").toArray()) {
                const QJsonObject item = entry.toObject();
                const QString name = item.value("value").toObject().value("name").toString();
                if (item.value("key").toString() == "default.configured.video.source")
                    configuredDefault = name;
                else if (item.value("key").toString() == "default.video.source")
                    currentDefault = name;
            }
        }
    }

    for (auto it = nodeProps.cbegin(); it != nodeProps.cend(); ++it) {
        const QJsonObject &props = it.value();
        if (props.value("media.class").toString() != "Video/Source")
            continue;
        const QString path = props.value("object.path").toString();
        if (!path.startsWith("v4l2:"))
            continue;
        PipeWireCamera camera;
        camera.nodeId = it.key();
        camera.nodeName = props.value("node.name").toString();
        camera.devicePath = path.mid(5);
        camera.description = props.value("node.description").toString();
        for (const auto &link : std::as_const(links)) {
            if (link.first != camera.nodeId || !nodeProps.contains(link.second))
                continue;
            const QJsonObject consumer = nodeProps.value(link.second);
            QString app = consumer.value("application.name").toString();
            if (app.isEmpty())
                app = clientProps.value(consumer.value("client.id").toInt()).value("application.name").toString();
            if (app.isEmpty())
                app = consumer.value("node.name").toString();
            if (!app.isEmpty() && !camera.consumers.contains(app))
                camera.consumers << app;
        }
        state.cameras << camera;
    }
    // The configured default may name a camera that's gone (unplugged, or a
    // relay turned off); then PipeWire is using another, and that's the one
    // apps get.
    bool configuredExists = false;
    for (const PipeWireCamera &camera : std::as_const(state.cameras))
        configuredExists = configuredExists || camera.nodeName == configuredDefault;
    state.defaultNodeName = configuredExists ? configuredDefault : currentDefault;
    return state;
}

PipeWireState readPipeWire() {
    QProcess dump;
    dump.start("pw-dump", { "--no-colors" });
    if (!dump.waitForFinished(5000) || dump.exitStatus() != QProcess::NormalExit || dump.exitCode() != 0)
        return {};
    return parsePipeWireDump(dump.readAllStandardOutput());
}
