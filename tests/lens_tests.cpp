#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "camerafeed.h"
#include "cameras.h"
#include "controls.h"
#include "pipewire.h"
#include "relays.h"
#include "service.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class LensTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qmlRegisterType<CameraFeed>("Lens", 1, 0, "CameraFeed");
    }

    void cardNamesAreTidied() {
        QCOMPARE(tidyCardName("Cam Link 4K: Cam Link 4K"), QString("Cam Link 4K"));
        QCOMPARE(tidyCardName("  Hardware ISP Camera "), QString("Hardware ISP Camera"));
        QCOMPARE(tidyCardName("HD Webcam: Integrated"), QString("HD Webcam: Integrated"));
    }

    void serialsComeFromByIdNames() {
        QCOMPARE(serialFromById("usb-Elgato_Cam_Link_4K_0004D2F3D5000-video-index0"),
                 QString("Elgato_Cam_Link_4K_0004D2F3D5000"));
        QCOMPARE(serialFromById("platform-foo"), QString());
        QCOMPARE(safeSerial("a b/c;d"), QString("a_b_c_d"));
    }

    void frameRatesKnowWhenTheyAreWhole() {
        QVERIFY(FrameRate({30, 1}).whole());
        QVERIFY(FrameRate({60000, 1000}).whole());
        QVERIFY(!FrameRate({7013, 117}).whole());
        QVERIFY(!FrameRate({0, 1}).whole());
        QCOMPARE(formatRate({7013, 117}), QString("59.94"));
        QCOMPARE(formatRate({30, 1}), QString("30"));
        QCOMPARE(formatRate({30000, 1001}), QString("29.97"));
    }

    void byIdLinksResolveToTheirDevice() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("by-id"));
        QVERIFY(write(dir.filePath("video7"), ""));
        QVERIFY(write(dir.filePath("video8"), ""));
        QVERIFY(QFile::link("../video7", dir.filePath("by-id/usb-Maker_Cam_123-video-index0")));
        QCOMPARE(byIdLinkFor(dir.filePath("video7"), dir.filePath("by-id")),
                 dir.filePath("by-id/usb-Maker_Cam_123-video-index0"));
        QCOMPARE(byIdLinkFor(dir.filePath("video8"), dir.filePath("by-id")), QString());
    }

    void holdersAreFoundInProc() {
        QTemporaryDir proc;
        auto process = [&](const QString &pid, const QByteArray &comm, const QByteArray &cmdline, const QString &target) {
            QVERIFY(QDir(proc.path()).mkpath(pid + "/fd"));
            QVERIFY(write(proc.filePath(pid + "/comm"), comm + "\n"));
            QVERIFY(write(proc.filePath(pid + "/cmdline"), cmdline));
            QVERIFY(QFile::link(target, proc.filePath(pid + "/fd/3")));
        };
        process("100", "obs", QByteArray("obs\0--startvirtualcam\0", 22), "/dev/video32");
        process("200", "gst-launch-1.0", QByteArray("lens-relay\0-q\0", 14), "/dev/video32");
        process("300", "bash", QByteArray("bash\0", 5), "/dev/null");
        QVERIFY(QDir(proc.path()).mkpath("self/fd"));

        const QList<Holder> holders = holdersOf("/dev/video32", proc.path());
        QCOMPARE(holders.size(), 2);
        QMap<int, Holder> byPid;
        for (const Holder &holder : holders)
            byPid.insert(holder.pid, holder);
        QCOMPARE(byPid.value(100).name, QString("obs"));
        QVERIFY(!byPid.value(100).relay);
        QVERIFY(byPid.value(200).relay);
    }

    void pipewireDumpNamesCamerasDefaultsAndApps() {
        const QByteArray dump = R"JSON([
            {"id": 51, "type": "PipeWire:Interface:Node", "info": {"props": {
                "media.class": "Video/Source", "object.path": "v4l2:/dev/video50",
                "node.name": "v4l2_input.laptop", "node.description": "Hardware ISP Camera (V4L2)"}}},
            {"id": 86, "type": "PipeWire:Interface:Node", "info": {"props": {
                "media.class": "Video/Source", "object.path": "v4l2:/dev/video60",
                "node.name": "v4l2_input.camlink", "node.description": "Cam Link 4K (Lens) (V4L2)"}}},
            {"id": 134, "type": "PipeWire:Interface:Node", "info": {"props": {
                "media.class": "Stream/Input/Video", "node.name": "chrome", "client.id": 90}}},
            {"id": 90, "type": "PipeWire:Interface:Client", "info": {"props": {"application.name": "Google Chrome"}}},
            {"id": 7, "type": "PipeWire:Interface:Link", "info": {"output-node-id": 86, "input-node-id": 134}},
            {"id": 123, "type": "PipeWire:Interface:Metadata", "props": {"metadata.name": "default"}, "metadata": [
                {"subject": 0, "key": "default.video.source", "value": {"name": "v4l2_input.laptop"}},
                {"subject": 0, "key": "default.configured.video.source", "value": {"name": "v4l2_input.camlink"}}]}
        ])JSON";
        const PipeWireState state = parsePipeWireDump(dump);
        QVERIFY(state.ok);
        QCOMPARE(state.cameras.size(), 2);
        QCOMPARE(state.defaultNodeName, QString("v4l2_input.camlink"));
        const PipeWireCamera *camlink = state.forDevice("/dev/video60");
        QVERIFY(camlink);
        QCOMPARE(camlink->nodeId, 86);
        QCOMPARE(camlink->consumers, QStringList { "Google Chrome" });
        QVERIFY(state.forDevice("/dev/video50")->consumers.isEmpty());
        QVERIFY(!parsePipeWireDump("not json").ok);

        // A configured default that's gone gives way to the one in use.
        QByteArray gone = dump;
        gone.replace("\"default.configured.video.source\", \"value\": {\"name\": \"v4l2_input.camlink\"}",
                     "\"default.configured.video.source\", \"value\": {\"name\": \"v4l2_input.unplugged\"}");
        QCOMPARE(parsePipeWireDump(gone).defaultNodeName, QString("v4l2_input.laptop"));
    }

    void relaysSurviveARoundTrip() {
        QTemporaryDir dir;
        const RelayStore store(dir.filePath("lens/relays.json"));
        QVERIFY(store.load().isEmpty());
        Relay relay;
        relay.serial = "Elgato_Cam_Link_4K_1";
        relay.source = "/dev/v4l/by-id/usb-Elgato_Cam_Link_4K_1-video-index0";
        relay.name = "Cam Link 4K";
        relay.device = 60;
        QVERIFY(store.save({ relay }));
        const QList<Relay> loaded = store.load();
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded[0].serial, relay.serial);
        QCOMPARE(loaded[0].source, relay.source);
        QCOMPARE(loaded[0].device, 60);
        QCOMPARE(loaded[0].fps, 30);
        QCOMPARE(loaded[0].loopbackLabel(), QString("Cam Link 4K (Lens)"));
        QCOMPARE(loaded[0].unitName(), QString("lens-relay@60.service"));
    }

    void relaysOutsideLensNumbersAreIgnored() {
        // A hand-edited file mustn't send a relay into the laptop camera's video50.
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("relays.json"),
                      R"({"relays": [{"serial": "a", "source": "/dev/video1", "name": "A", "device": 50},
                                     {"serial": "b", "source": "/dev/video2", "name": "B", "device": 61}]})"));
        const QList<Relay> relays = RelayStore(dir.filePath("relays.json")).load();
        QCOMPARE(relays.size(), 1);
        QCOMPARE(relays[0].serial, QString("b"));
    }

    void freeLoopbacksSkipTakenNumbers() {
        QTemporaryDir dev;
        QVERIFY(write(dev.filePath("video60"), ""));
        Relay taken;
        taken.device = 61;
        QCOMPARE(freeLoopback({ taken }, dev.path()), 62);
    }

    void labelsAreSafeAndFit() {
        QCOMPARE(safeLabel("Cam \"Link\"; rm -rf /"), QString("Cam Link rm -rf"));
        Relay relay;
        relay.name = "A Very Long Camera Name That Goes On And On";
        QVERIFY(relay.loopbackLabel().size() <= 31);
        QVERIFY(relay.loopbackLabel().endsWith(" (Lens)"));
    }

    void relayPipelineWritesNv12AtAWholeRate() {
        Relay relay;
        relay.source = "/dev/v4l/by-id/usb-X-video-index0";
        relay.device = 60;
        const QStringList pipeline = relayPipeline(relay);
        QVERIFY(pipeline.contains("device=/dev/v4l/by-id/usb-X-video-index0"));
        QVERIFY(pipeline.contains("video/x-raw,framerate=30/1"));
        QVERIFY(pipeline.contains("video/x-raw,format=NV12,colorimetry=2:4:7:1"));
        QVERIFY(pipeline.contains("device=/dev/video60"));
        QVERIFY(!pipeline.contains("videoflip"));
        QVERIFY(!pipeline.contains("videoscale"));
        QVERIFY(!pipeline.contains("video/x-raw,format=I420")); // nothing to turn: no extra conversion

        relay.mirror = true;
        relay.rotate = 90;
        relay.height = 720;
        const QStringList turned = relayPipeline(relay, 1920, 1080);
        QVERIFY(turned.contains("method=clockwise"));
        QVERIFY(turned.contains("method=horizontal-flip"));
        // Turned in I420, converted to NV12 only at the end.
        QVERIFY(turned.indexOf("video/x-raw,format=I420") < turned.indexOf("method=clockwise"));
        QVERIFY(turned.lastIndexOf("video/x-raw,format=NV12,colorimetry=2:4:7:1") > turned.indexOf("method=horizontal-flip"));
        QVERIFY(turned.contains("video/x-raw,width=400,height=720,pixel-aspect-ratio=1/1"));
    }

    void captureModesParseAndBecomeCaps() {
        CaptureMode mode;
        QVERIFY(parseCaptureMode("mjpg:1280x720@30", &mode));
        QCOMPARE(mode.key(), QString("MJPG:1280x720@30/1"));
        QCOMPARE(captureCaps(mode), QString("image/jpeg,width=1280,height=720,framerate=30/1"));
        QVERIFY(parseCaptureMode("YUYV:1920x1080@7013/117", &mode));
        QCOMPARE(captureCaps(mode), QString("video/x-raw,format=YUY2,width=1920,height=1080,framerate=7013/117"));
        QVERIFY(parseCaptureMode("YU12:640x480@15", &mode));
        QVERIFY(captureCaps(mode).contains("format=I420"));
        QVERIFY(parseCaptureMode("H264:1920x1080@30", &mode));
        QVERIFY(captureCaps(mode).isEmpty()); // not a format the relay decodes
        QVERIFY(!parseCaptureMode("MJPG:1280x720", &mode));
        QVERIFY(!parseCaptureMode("MJPG:0x720@30", &mode));
        QVERIFY(!parseCaptureMode("MJPG:1280x720@30/0", &mode));
        QVERIFY(!parseCaptureMode("MJPG 1280x720@30; rm -rf", &mode));
        // 60/1 and 60000/1000 are the same rate.
        CaptureMode a, b;
        QVERIFY(parseCaptureMode("MJPG:1280x720@60", &a) && parseCaptureMode("MJPG:1280x720@60000/1000", &b));
        QVERIFY(a == b);
    }

    void relayAsksForItsModeAndDecodesJpeg() {
        Relay relay;
        relay.source = "/dev/video0";
        relay.device = 60;
        relay.height = 360;
        QString error;
        QVERIFY(applyRelaySetting(&relay, "mode", "MJPG:1280x720@30", &error));
        QCOMPARE(relay.mode, QString("MJPG:1280x720@30/1"));
        const QStringList pipeline = relayPipeline(relay, 1280, 720);
        const qsizetype caps = pipeline.indexOf("image/jpeg,width=1280,height=720,framerate=30/1");
        QCOMPARE(caps, 4); // right after the source
        QCOMPARE(pipeline.value(caps + 2), QString("jpegdec"));
        QVERIFY(pipeline.contains("video/x-raw,width=640,height=360,pixel-aspect-ratio=1/1"));
        // The relay reads its mode's size, whatever the camera is set to now.
        QCOMPARE(relayInputSize(relay, 1920, 1080), QSize(1280, 720));

        QVERIFY(!applyRelaySetting(&relay, "mode", "H264:1920x1080@30", &error));
        QVERIFY(!applyRelaySetting(&relay, "mode", "big", &error));
        QCOMPARE(relay.mode, QString("MJPG:1280x720@30/1"));
        QVERIFY(applyRelaySetting(&relay, "mode", "camera", &error));
        QVERIFY(relay.mode.isEmpty());
        QVERIFY(!relayPipeline(relay).contains("jpegdec"));
        QCOMPARE(relayInputSize(relay, 1920, 1080), QSize(1920, 1080));
    }

    void relaySettingsAreCheckedAndApplied() {
        Relay relay;
        QString error;
        QVERIFY(applyRelaySetting(&relay, "size", "720p", &error));
        QCOMPARE(relay.height, 720);
        QVERIFY(applyRelaySetting(&relay, "size", "camera", &error));
        QCOMPARE(relay.height, 0);
        QVERIFY(applyRelaySetting(&relay, "fps", "24", &error));
        QCOMPARE(relay.fps, 24);
        QVERIFY(applyRelaySetting(&relay, "mirror", "on", &error));
        QVERIFY(relay.mirror);
        QVERIFY(applyRelaySetting(&relay, "rotate", "-90", &error));
        QCOMPARE(relay.rotate, 270);
        QVERIFY(!applyRelaySetting(&relay, "rotate", "45", &error));
        QVERIFY(!applyRelaySetting(&relay, "fps", "29.97", &error));
        QVERIFY(!applyRelaySetting(&relay, "size", "721", &error));
        QVERIFY(!applyRelaySetting(&relay, "mirror", "sideways", &error));
        QVERIFY(!applyRelaySetting(&relay, "zoom", "2", &error));
    }

    void relayOutputKeepsShapeAndAlignment() {
        Relay relay;
        QCOMPARE(relayOutputSize(relay, 1920, 1080), QSize(1920, 1080));
        relay.height = 720;
        QCOMPARE(relayOutputSize(relay, 1920, 1080), QSize(1280, 720));
        relay.height = 540;
        QCOMPARE(relayOutputSize(relay, 1920, 1080), QSize(960, 540));
        // Turned sideways, a 16:9 picture is tall, and its width stays a multiple of 16.
        relay.height = 720;
        relay.rotate = 90;
        QCOMPARE(relayOutputSize(relay, 1920, 1080), QSize(400, 720));
        relay.height = 0;
        QCOMPARE(relayOutputSize(relay, 1920, 1080), QSize(1080, 1920));
    }

    void relaySettingsSurviveARoundTrip() {
        QTemporaryDir dir;
        const RelayStore store(dir.filePath("relays.json"));
        Relay relay;
        relay.serial = "s";
        relay.source = "/dev/video1";
        relay.device = 60;
        relay.fps = 24;
        relay.height = 720;
        relay.mirror = true;
        relay.rotate = 180;
        relay.mode = "MJPG:1280x720@30/1";
        QVERIFY(store.save({ relay }));
        const Relay loaded = store.load().value(0);
        QCOMPARE(loaded.mode, QString("MJPG:1280x720@30/1"));
        QCOMPARE(loaded.fps, 24);
        QCOMPARE(loaded.height, 720);
        QVERIFY(loaded.mirror);
        QVERIFY(!loaded.flip);
        QCOMPARE(loaded.rotate, 180);
    }

    void controlKeysFollowV4l2Ctl() {
        QCOMPARE(controlKey("Brightness"), QString("brightness"));
        QCOMPARE(controlKey("White Balance, Automatic"), QString("white_balance_automatic"));
        QCOMPARE(controlKey("Exposure Time, Absolute"), QString("exposure_time_absolute"));
        QCOMPARE(controlKey("  Power Line Frequency  "), QString("power_line_frequency"));
    }

    void controlValuesAreChecked() {
        Control brightness;
        brightness.key = "brightness";
        brightness.minimum = -64;
        brightness.maximum = 64;
        brightness.defaultValue = 0;
        Control gain = brightness;
        gain.key = "gain";
        gain.minimum = 0;
        gain.maximum = 100;
        gain.step = 10;
        Control automatic;
        automatic.key = "white_balance_automatic";
        automatic.type = Control::Boolean;
        automatic.maximum = 1;
        automatic.defaultValue = 1;
        Control power;
        power.key = "power_line_frequency";
        power.type = Control::Menu;
        power.maximum = 2;
        power.defaultValue = 1;
        power.choices = { { 0, "Disabled" }, { 2, "60 Hz" } }; // 50 Hz left out by the driver

        qint64 value = 0;
        QString error;
        QVERIFY(parseControlValue(brightness, "-20", &value, &error));
        QCOMPARE(value, -20);
        QVERIFY(!parseControlValue(brightness, "65", &value, &error));
        QCOMPARE(error, QString("brightness is -64 to 64"));
        QVERIFY(!parseControlValue(brightness, "bright", &value, &error));
        QVERIFY(parseControlValue(brightness, "default", &value, &error));
        QCOMPARE(value, 0);

        QVERIFY(parseControlValue(gain, "30", &value, &error));
        QVERIFY(!parseControlValue(gain, "35", &value, &error));
        QVERIFY(error.contains("steps of 10"));

        QVERIFY(parseControlValue(automatic, "off", &value, &error));
        QCOMPARE(value, 0);
        QVERIFY(parseControlValue(automatic, "On", &value, &error));
        QCOMPARE(value, 1);
        QVERIFY(!parseControlValue(automatic, "2", &value, &error));

        QVERIFY(parseControlValue(power, "60 Hz", &value, &error));
        QCOMPARE(value, 2);
        QVERIFY(parseControlValue(power, "60_hz", &value, &error));
        QVERIFY(parseControlValue(power, "0", &value, &error));
        QCOMPARE(value, 0);
        QVERIFY(!parseControlValue(power, "1", &value, &error));
        QCOMPARE(error, QString("power_line_frequency is one of 0 (Disabled), 2 (60 Hz)"));
    }

    void savedControlsGoBackSwitchesFirst() {
        Control exposure;
        exposure.key = "exposure_time_absolute";
        exposure.maximum = 1000;
        Control automatic;
        automatic.key = "auto_exposure";
        automatic.type = Control::Menu;
        automatic.maximum = 3;
        automatic.choices = { { 1, "Manual Mode" }, { 3, "Aperture Priority Mode" } };
        Control focus;
        focus.key = "focus_absolute";
        focus.maximum = 10;

        QStringList order;
        const QStringList applied = applyControls(
            { exposure, automatic, focus },
            { { "exposure_time_absolute", 300 }, { "auto_exposure", 1 }, { "focus_absolute", 99 }, { "zoom_absolute", 2 } },
            [&](const Control &control, qint64 value) {
                order << QString("%1=%2").arg(control.key).arg(value);
                return true;
            });
        // The switch first, so the exposure time is allowed; the focus no
        // longer fits the camera and the zoom isn't one it has.
        QCOMPARE(order, QStringList({ "auto_exposure=1", "exposure_time_absolute=300" }));
        QCOMPARE(applied, QStringList({ "auto_exposure", "exposure_time_absolute" }));
    }

    void controlsSurviveARoundTrip() {
        QTemporaryDir dir;
        const ControlStore store(dir.filePath("lens/controls.json"));
        QString error;
        QVERIFY(store.load(&error).isEmpty());
        QVERIFY(error.isEmpty());
        QMap<QString, QMap<QString, qint64>> cameras;
        cameras["Elgato_Cam_Link_4K_0004D2F3D5000"] = { { "brightness", -20 }, { "contrast", 140 } };
        cameras["video0"] = {}; // nothing changed: not written
        QVERIFY(store.save(cameras, &error));
        const auto loaded = store.load(&error);
        QVERIFY(error.isEmpty());
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded.value("Elgato_Cam_Link_4K_0004D2F3D5000").value("brightness"), -20);
        QCOMPARE(loaded.value("Elgato_Cam_Link_4K_0004D2F3D5000").value("contrast"), 140);

        QVERIFY(write(store.path(), "{ not json"));
        QVERIFY(store.load(&error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void wireplumberRuleHidesRelayedCamerasBySerial() {
        QVERIFY(wireplumberRule({}).isEmpty());
        Relay usb;
        usb.serial = "Elgato_Cam_Link_4K_1";
        Relay noSerial;
        noSerial.serial = "video9";
        const QString rule = wireplumberRule({ usb, noSerial });
        QVERIFY(rule.contains("device.serial = \"Elgato_Cam_Link_4K_1\""));
        QVERIFY(!rule.contains("video9"));
        QVERIFY(rule.contains("device.disabled = true"));
        QVERIFY(relayUnitTemplate("/usr/bin/lens").contains("ExecStart=\"/usr/bin/lens\" relay run %i"));
    }

    void setupScriptIsValidShell() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("setup.sh"), setupScript().toUtf8()));
        QProcess syntax;
        syntax.start("/bin/sh", { "-n", dir.filePath("setup.sh") });
        syntax.waitForFinished();
        QCOMPARE(syntax.exitCode(), 0);
        // Only the person at the machine gets the control device, not a remote login.
        QVERIFY(setupScript().contains("TAG+=\"uaccess\""));
    }

    void statusFindsCamerasEveryWay() {
        Status status;
        CameraStatus a;
        a.camera.serial = "Elgato_1";
        a.camera.devicePath = "/dev/video32";
        a.hasRelay = true;
        a.relay.device = 60;
        CameraStatus b;
        b.camera.serial = "video50";
        b.camera.devicePath = "/dev/video50";
        status.cameras = { a, b };
        QCOMPARE(status.find("1")->camera.serial, QString("Elgato_1"));
        QCOMPARE(status.find("Elgato_1")->camera.serial, QString("Elgato_1"));
        QCOMPARE(status.find("/dev/video60")->camera.serial, QString("Elgato_1"));
        QCOMPARE(status.find("/dev/video50")->camera.serial, QString("video50"));
        QVERIFY(!status.find("3"));
        QVERIFY(!status.find("nope"));
    }

    void cliTalksWithoutADisplay() {
        // The bar widget and agents run these with no window.
        QProcess lens;
        lens.setProgram(QCoreApplication::applicationDirPath() + "/lens");
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.remove("WAYLAND_DISPLAY");
        environment.remove("DISPLAY");
        environment.remove("QT_QPA_PLATFORM");
        lens.setProcessEnvironment(environment);
        lens.setArguments({ "--version" });
        lens.start();
        QVERIFY(lens.waitForFinished());
        QCOMPARE(lens.exitCode(), 0);
        QCOMPARE(lens.readAllStandardOutput().trimmed(), QByteArray("lens " LENS_VERSION));
        lens.setArguments({ "relay", "explode", "1" });
        lens.start();
        QVERIFY(lens.waitForFinished());
        QCOMPARE(lens.exitCode(), 2);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's,
        // and a backend that shows made-up cameras instead of looking.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend({}, false);

        Status status;
        status.pipewireOk = true;
        CameraStatus capture;
        capture.camera.serial = "Elgato_1";
        capture.camera.name = "Cam Link 4K";
        capture.camera.devicePath = "/dev/video32";
        capture.camera.fourcc = "NV12";
        capture.camera.width = 1920;
        capture.camera.height = 1080;
        capture.camera.rate = { 7013, 117 };
        capture.relayState = "off";
        capture.useDevice = "/dev/video32";
        capture.nodeId = 12;
        Control brightness;
        brightness.key = "brightness";
        brightness.name = "Brightness";
        brightness.minimum = -128;
        brightness.maximum = 127;
        brightness.value = 20;
        Control power;
        power.key = "power_line_frequency";
        power.name = "Power Line Frequency";
        power.type = Control::Menu;
        power.maximum = 2;
        power.value = 2;
        power.choices = { { 0, "Disabled" }, { 1, "50 Hz" }, { 2, "60 Hz" } };
        capture.camera.controls = { brightness, power };
        CaptureMode yuyv, nv12;
        parseCaptureMode("YUYV:1920x1080@7013/117", &yuyv);
        parseCaptureMode("NV12:1920x1080@7013/117", &nv12);
        capture.camera.modes = { yuyv, nv12 };

        CameraStatus laptop;
        laptop.camera.serial = "video50";
        laptop.camera.name = "Hardware ISP Camera";
        laptop.camera.devicePath = "/dev/video50";
        laptop.camera.fourcc = "NV12";
        laptop.camera.width = 1920;
        laptop.camera.height = 1080;
        laptop.camera.rate = { 30, 1 };
        laptop.relayState = "off";
        laptop.isDefault = true;
        laptop.nodeId = 51;
        laptop.users = { "Google Chrome" };
        status.cameras = { capture, laptop };
        backend.setStatus(status);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        QCoreApplication::setApplicationVersion(LENS_VERSION);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *name = item(window->contentItem(), "cameraName");
        auto *format = item(window->contentItem(), "cameraFormat");
        auto *hint = item(window->contentItem(), "compatibilityHint");
        auto *users = item(window->contentItem(), "usersStatus");
        QVERIFY(name && format && hint && users);
        QCOMPARE(name->property("text").toString(), QString("Cam Link 4K"));
        // Which version is running, for bug reports.
        auto *version = item(window->contentItem(), "versionLabel");
        QVERIFY(version);
        QCOMPARE(version->property("text").toString(), QString("Lens " LENS_VERSION));
        QCOMPARE(format->property("text").toString(), QString("1,920 × 1,080 · NV12 · 59.94 fps"));
        // The capture card's broadcast rate gets the fix offered.
        QVERIFY(hint->isVisible());
        QCOMPARE(users->property("text").toString(), QString("No app is using this camera."));
        // The capture card's own controls, as it reports them, with a reset
        // because one is off its default.
        auto *image = item(window->contentItem(), "imageControls");
        auto *slider = item(window->contentItem(), "control_brightness");
        auto *menu = item(window->contentItem(), "control_power_line_frequency");
        auto *reset = item(window->contentItem(), "resetControlsButton");
        QVERIFY(image && slider && menu && reset);
        QVERIFY(image->isVisible());
        QCOMPARE(slider->property("value").toDouble(), 20.0);
        QCOMPARE(menu->property("currentText").toString(), QString("60 Hz"));
        QVERIFY(reset->property("enabled").toBool());
        // Compatibility mode reads the capture card the way it was asked to.
        status.cameras[0].hasRelay = true;
        status.cameras[0].relay.device = 60;
        status.cameras[0].relay.mode = nv12.key();
        status.cameras[0].relayState = "running";
        backend.setStatus(status);
        auto *captureBox = item(window->contentItem(), "captureBox");
        QVERIFY(captureBox && captureBox->isVisible());
        QCOMPARE(captureBox->property("currentText").toString(), QString("1,920 × 1,080 · NV12 · 59.94 fps"));

        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(name->property("text").toString(), QString("Hardware ISP Camera"));
        QVERIFY(!hint->isVisible());
        QVERIFY(!image->isVisible()); // a loopback's controls are its writer's
        QCOMPARE(users->property("text").toString(), QString("Google Chrome"));
        auto *defaultButton = item(window->contentItem(), "defaultButton");
        QVERIFY(defaultButton);
        QVERIFY(!defaultButton->isVisible());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(LensTests)
#include "lens_tests.moc"
