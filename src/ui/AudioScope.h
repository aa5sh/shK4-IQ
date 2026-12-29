#pragma once
#include "dsp/AudioSpectrum.h"
#include "dsp/Demodulator.h"
#include <QDockWidget>
#include <QElapsedTimer>
#include <optional>
#include <vector>

class QLabel;

// The spectrum of what is heard, by audio pitch, with the edges of the receive filter and what is notched.
class AudioScopeGraph : public QWidget {
    Q_OBJECT
public:
    struct Mark {
        enum Kind { Manual, Automatic, Peak } kind;
        double lowHz, highHz;           // as heard; the same for a carrier and the peak
        double hz() const { return (lowHz + highHz) / 2; }
    };
    explicit AudioScopeGraph(QWidget *parent = nullptr);
    void setLevels(const AudioLevels &l);
    void setMarks(const Tuning &t, const std::vector<Notch> &notches, const QList<qint64> &carriers, qint64 peakHz);
    void clear();
    bool hasLevels() const { return !m_db.empty(); }
    const std::vector<float> &levels() const { return m_db; }
    std::optional<std::pair<double, double>> filter() const { return m_filter; }
    const std::vector<Mark> &marks() const { return m_marks; }
    double topHz() const { return m_topHz; }
    double xAt(double hz) const;
    QSize sizeHint() const override { return {620, 190}; }
    QSize minimumSizeHint() const override { return {280, 120}; }
protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *) override;
private:
    QRectF plot() const;
    std::vector<float> m_db, m_peaks;   // one for each AudioLevels::kFineHz
    std::optional<std::pair<double, double>> m_filter;
    std::vector<Mark> m_marks;
    double m_topHz = 3500;
    bool m_open = true;
    std::optional<double> m_pointed;    // where the pointer is
    QElapsedTimer m_clock;
};

class AudioScope : public QDockWidget {
    Q_OBJECT
public:
    explicit AudioScope(QWidget *parent = nullptr);
    void show(int channel, const AudioLevels &l, const Tuning &t, const std::vector<Notch> &notches,
              const QList<qint64> &carriers, qint64 peakHz);
    using QDockWidget::show;
    void clearLevels(const QString &why);
signals:
    void closed();
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    AudioScopeGraph *m_graph;
    QLabel *m_text;
};
