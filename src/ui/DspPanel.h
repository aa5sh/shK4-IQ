#pragma once
#include "audio/AudioEngine.h"
#include <QDialog>
#include <QVariantMap>
#include <vector>

class QCheckBox;
class QSettings;
class QSpinBox;
class QComboBox;
class QGroupBox;

// Fine adjustments for the selected mode group, independent of radio CAT.
class DspPanel : public QDialog {
    Q_OBJECT
public:
    explicit DspPanel(QWidget *parent);
    void present() { show(); raise(); activateWindow(); }
    QVariantMap values() const;
    void setValues(const QVariantMap &values);
    void apply(const QVariantMap &values, AudioSettings::Receiver &rx, bool selected) const;
    void setProfiles(const QString &group, const QStringList &names, const QString &selected = {});
    void load(const QSettings &settings);
    void save(QSettings &settings) const;
signals:
    void changed();
    void saveProfile(const QString &name);
    void loadProfile(const QString &name);
    void deleteProfile(const QString &name);
protected:
    void hideEvent(QHideEvent *event) override;
private:
    QGroupBox *m_profiles;
    QComboBox *m_names;
    QCheckBox *m_compare;
    struct Field { QSpinBox *box; int initial; };
    std::vector<Field> m_fields;
};
