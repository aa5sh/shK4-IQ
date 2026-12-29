#pragma once
#include <QDialog>
#include <vector>

class QCheckBox;
class QSettings;
class QSpinBox;
struct AudioSettings;

// Fine adjustments shared by both local receivers, independent of radio CAT.
class DspPanel : public QDialog {
    Q_OBJECT
public:
    explicit DspPanel(QWidget *parent);
    void present() { show(); raise(); activateWindow(); }
    void apply(AudioSettings &audio) const;
    void load(const QSettings &settings);
    void save(QSettings &settings) const;
signals:
    void changed();
protected:
    void hideEvent(QHideEvent *event) override;
private:
    QCheckBox *m_compare;
    QSpinBox *m_hang, *m_release, *m_tail, *m_width, *m_prominence, *m_peak, *m_search, *m_background;
    struct Field { QSpinBox *box; int initial; };
    std::vector<Field> m_fields;
};
