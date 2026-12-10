#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <functional>

// A camera's image controls (brightness, white balance, focus, ...), as the
// driver offers them through V4L2. Any app can change them while another is
// streaming, and no root is needed. UVC cameras forget them when unplugged,
// so Lens keeps what the user chose, per camera, and sets it again.

struct ControlChoice {
    qint64 value = 0;
    QString label;
};

struct Control {
    enum Type { Integer, Boolean, Menu };

    quint32 id = 0;  // V4L2_CID_…
    QString key;     // "white_balance_automatic": the driver's name, as v4l2-ctl writes it
    QString name;    // "White Balance, Automatic": the driver's own words
    Type type = Integer;
    qint64 minimum = 0;
    qint64 maximum = 0;
    qint64 step = 1;
    qint64 defaultValue = 0;
    qint64 value = 0;
    bool inactive = false; // e.g. exposure time while exposure is automatic
    QList<ControlChoice> choices; // a menu's entries, only those the driver offers

    // Whether a value is one this control takes.
    bool accepts(qint64 candidate) const;
};

// "White Balance, Automatic" gives "white_balance_automatic".
QString controlKey(const QString &name);

// The controls a device offers that a person would change: integers, switches
// and menus, without read-only ones and the class headings. Empty when the
// device can't be opened.
QList<Control> readControls(const QString &devicePath);

// Sets one control; false with the reason when the driver refuses.
bool writeControl(const QString &devicePath, quint32 id, qint64 value, QString *error = nullptr);

// What a person typed for a control: a number, on/off for a switch, a menu
// entry by number or by its label, or "default". False with the reason when
// it isn't a value the control takes.
bool parseControlValue(const Control &control, const QString &text, qint64 *value, QString *error);

// Sets the saved values a camera's controls take, through set, and returns
// the keys it set. Switches and menus go first, because they decide whether
// the numbers they govern (exposure time under automatic exposure) can be set.
// Keys the camera doesn't have and values it no longer takes are skipped.
QStringList applyControls(const QList<Control> &controls, const QMap<QString, qint64> &saved,
                          const std::function<bool(const Control &, qint64)> &set);

// ~/.config/lens/controls.json: per camera serial, the controls the user moved
// away from the camera's defaults.
class ControlStore {
public:
    explicit ControlStore(QString path = defaultPath());
    static QString defaultPath();

    QMap<QString, QMap<QString, qint64>> load(QString *error = nullptr) const;
    bool save(const QMap<QString, QMap<QString, qint64>> &cameras, QString *error = nullptr) const;
    const QString &path() const { return m_path; }

private:
    QString m_path;
};
