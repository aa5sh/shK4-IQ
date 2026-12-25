#pragma once
#include "dsp/AudioSpectrum.h"
#include "dsp/Equalizer.h"
#include <QDockWidget>
#include <QElapsedTimer>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;

// The equalizer's curve over the levels of what is heard. Each band has a handle:
// drag it, turn the wheel over it for its width, double-click to flatten it.
class EqualizerGraph : public QWidget {
    Q_OBJECT
public:
    explicit EqualizerGraph(QWidget *parent = nullptr);
    void setSettings(const EqSettings &s);
    void setSelected(int band);
    void setLevels(const AudioLevels &l);
    void clearLevels();
    bool hasLevels() const { return m_live.has_value(); }
    QPointF handleAt(int band) const;
    QSize sizeHint() const override { return {520, 260}; }
    QSize minimumSizeHint() const override { return {280, 170}; }
signals:
    void changed(const EqSettings &s);
    void selected(int band);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
private:
    QRectF plot() const;
    double xAt(double hz) const;
    double yAt(double gainDb) const;
    int bandNear(QPointF at) const;
    EqSettings m_settings;
    std::optional<AudioLevels> m_live;
    std::array<float, AudioLevels::kBands> m_peaks{};
    QElapsedTimer m_clock;
    int m_selected = 1, m_dragged = -1;
};

class EqualizerPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit EqualizerPanel(QWidget *parent = nullptr);
    // `kind` names the modes these are for. Not reported back.
    void show(const EqSettings &s, const QString &kind);
    using QDockWidget::show;
    const EqSettings &settings() const { return m_settings; }
    void setCwPitch(int hz) { m_pitch = hz; }
    void setLevels(const AudioLevels &l, bool squelch, int thresholdDb);
    void clearLevels(const QString &why);
signals:
    void changed(const EqSettings &s);
    void closed();              // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    void apply(const EqSettings &s);        // from any of the controls
    void showBand();
    void preset(int which);
    EqSettings m_settings;
    int m_band = 1, m_pitch = 600;
    QCheckBox *m_on;
    QLabel *m_kind, *m_level;
    EqualizerGraph *m_graph;
    QComboBox *m_number, *m_type;
    QSpinBox *m_hz;
    QDoubleSpinBox *m_gain, *m_q;
    QElapsedTimer m_told;
};
