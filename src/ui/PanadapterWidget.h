#pragma once
#include "dsp/SpectrumAnalyzer.h"
#include "dsp/ToneFilters.h"
#include <QElapsedTimer>
#include <QImage>
#include <QWidget>
#include <deque>
#include <optional>

struct SpotLabel {
    qint64 hz;
    QString text;               // empty: a mark without a name
    QColor color;
    qint64 tuneHz = 0;          // where a click goes, if not to hz
    QString group;              // labels crowded together: too close to read, they become one, such as "FT8  42"
    bool operator==(const SpotLabel &) const = default;
};

struct DisplaySettings {
    bool autoFloor = true;
    int floorDb = -110;         // used when autoFloor is off
    int rangeDb = 60;
    int averaging = 60;         // trace smoothing, 0..95 %
    int theme = 0;              // waterfall colors, see themes()
    bool bandPlan = false;      // a strip under the frequencies, see kBandPlan
    int peakSeconds = 0;        // how long the peak line stays before it falls; 0 = no line
    bool timeMarks = false;     // UTC beside the waterfall
    bool centered = false;      // the VFO stays in the middle and the band slides past it
    int spectrumPercent = 40;
    static constexpr int kForever = 1 << 30;
};

// Spectrum trace above a waterfall for one receiver.
// Wheel and double-click ask to tune, pinch or Cmd/Ctrl + wheel zooms, drag pans.
class PanadapterWidget : public QWidget {
    Q_OBJECT
public:
    PanadapterWidget(const QString &name, QColor color, QWidget *parent = nullptr);
    // Names to show and to save, in menu order.
    static QStringList themes();
    static QPixmap themeSample(int theme, QSize size);
    void addRow(const SpectrumRowPtr &row);
    void setDisplay(const DisplaySettings &s);
    void setVfo(qint64 hz, std::optional<std::pair<int, int>> passband);
    // Lets the VFO's filter be dragged by its edges, and by its top to shift it.
    // Symmetric: both edges move together and there is no shifting.
    void setFilterHandles(bool on, bool symmetric);
    // The modes in which a double-click and a click tune, for landing exactly on
    // the signal there. 0: where the pointer is.
    void setSnap(int tuneMode, int listenMode);
    // Where a click at x would go, if that is a signal.
    std::optional<qint64> snapAt(double x, int mode) const;
    // A second marker for what the PC is listening to, when that is not the VFO.
    void setListening(qint64 hz, std::optional<std::pair<int, int>> passband);
    // Where the radio would transmit, in split or with XIT, and the filter of the
    // VFO it does so with. 0: no mark.
    void setTransmit(qint64 hz, std::optional<std::pair<int, int>> passband);
    qint64 transmitHz() const { return m_tx.hz; }
    // Where to call a station that works split. 0: no mark.
    void setSuggestion(qint64 hz);
    // Where there is room to call CQ, best first, and what a transmission there takes up. A click goes to them exactly.
    void setClear(const QList<qint64> &hz, std::pair<int, int> width);
    // The user's notches, the automatic ones and the CW peak filter (0: off).
    void setNotches(const std::vector<Notch> &notches);
    void setTones(const QList<qint64> &carriers, qint64 peakHz);
    // Stations named above their signals. Clicking a name uses its exact frequency.
    void setSpots(const QList<SpotLabel> &spots);
    // Feeds one K4 S-meter reading. Comparing readings with the I/Q power inside
    // the K4's filter gives the offset from stream dB to dBm, whatever the
    // K4-IQ gain, preamp or attenuator. The scale then reads in S units.
    void calibrate(int dbm);
    // The level inside the VFO's filter, once the scale is calibrated.
    std::optional<int> filterDbm() const;
    std::optional<double> dbmOffset() const { return m_dbmOffset; }
    void setIdleText(const QString &text);
    void showFullSpan();
    // Around the frequency listened to, or the middle if that is out of view.
    void showSpan(double hz);
    void zoomBy(double factor) { showSpan(m_viewSpan * factor); }       // below 1 zooms in
    void clearPeaks();
    QImage snapshot(); // Includes the UTC of the newest row, even in playback.
    // When the waterfall row at y was received, ms since the epoch; 0 = not known.
    qint64 utcAt(double y) const;
    void clear();
    // The stream arrives clipped badly enough to put false signals on the spectrum.
    // A few clips, as from static crashes, are harmless.
    bool overloaded() const { return isLive() && m_clipped > .005f; }
    bool isLive() const { return m_sinceRow.isValid() && m_sinceRow.elapsed() < 1200; }
    QSize minimumSizeHint() const override { return {480, 180}; }

signals:
    void filterDragged(int lowHz, int highHz);  // relative to the VFO, like its passband
    void tuneRequested(qint64 hz);      // double-click
    void stepRequested(int steps);      // wheel
    void clicked(qint64 hz);            // press and release without dragging
    void notchClicked(qint64 hz);       // the same with Shift, on the strongest signal nearby
    void menuRequested(qint64 hz, double tolerance, QPoint global);     // likewise

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    bool event(QEvent *) override;      // pinch
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

private:
    // Waterfall history is kept in frequency terms, so zooming and retuning
    // redraw the past correctly. Levels are packed to a byte to save memory.
    struct History { double lowEdgeHz, binHz; std::vector<quint8> level; qint64 ms, utcMs; };

    void drawSpots(QPainter &p);
    void drawTones(QPainter &p) const;
    qint64 signalAt(double x) const;
    bool onSpectrum(QPointF at) const;
    qint64 target(const QMouseEvent *e, int mode) const;
    enum class Grip { None, Low, High, Whole };
    Grip gripAt(QPointF at) const;
    std::optional<qint64> spotAt(QPointF at) const;
    QRect traceRect() const;
    QRect waterfallRect() const;
    int axisHeight() const;             // between them: the frequencies, and the band plan
    void drawBandPlan(QPainter &p) const;
    void drawTimes(QPainter &p) const;
    void holdPeaks();
    double hzAt(double x) const;
    double xAt(double hz) const;
    void setView(double low, double span);
    // What stays in the middle, if anything does and it is received.
    std::optional<double> middle() const;
    void showAround(double hz, double span) { setView(hz - span / 2, span); }
    void zoom(double x, double factor); // keeps the frequency at x in place
    void rebuildWaterfall();
    void paintRow(int y, const History &h);
    double floorDb() const { return m_display.autoFloor ? m_autoFloor - 6 : m_display.floorDb; }

    std::optional<double> filterPowerDb() const;
    QString levelText(double db) const;

    std::deque<double> m_offsets;       // recent dBm - stream dB
    std::optional<double> m_dbmOffset;
    QString m_name, m_idleText;
    QColor m_color;
    DisplaySettings m_display;
    SpectrumRowPtr m_row;
    std::vector<float> m_average;
    std::vector<float> m_peak;          // the highest the trace has been, empty when not wanted
    std::vector<qint64> m_peakAt;       // and when, by m_clock
    qint64 m_peakMs = 0;
    std::deque<History> m_history;      // newest first
    QImage m_waterfall;                 // ring buffer of device-pixel rows
    int m_head = 0;
    double m_autoFloor = -110;
    bool m_haveFloor = false;
    double m_viewLow = 0, m_viewSpan = 0;
    double m_drawnLow = 0, m_drawnSpan = 0;     // the view the waterfall was last drawn for
    bool m_fullSpan = true;
    struct Marker {
        qint64 hz = 0;
        std::optional<std::pair<int, int>> passband;
        bool operator==(const Marker &) const = default;
    };
    void drawMarker(QPainter &p, const Marker &m, QColor line, QColor band) const;
    Marker m_vfo, m_listening, m_tx;
    std::vector<Notch> m_notches;
    QList<qint64> m_carriers;
    qint64 m_peakHz = 0, m_suggestion = 0;
    QList<qint64> m_clear;
    std::pair<int, int> m_clearWidth;
    void drawClear(QPainter &p) const;
    QList<SpotLabel> m_spots;
    std::vector<std::pair<QRectF, qint64>> m_spotBoxes;     // as last drawn
    QElapsedTimer m_sinceRow, m_clock;
    float m_clipped = 0;                // over about the last second
    int m_tuneMode = 0, m_listenMode = 0;
    std::optional<QPointF> m_cursor;
    std::optional<double> m_dragHz;
    QPointF m_pressed;
    bool m_dragged = false, m_handles = false, m_symmetric = false;
    Grip m_grip = Grip::None;
    std::pair<int, int> m_gripped;      // the filter as it was when taken hold of
    int m_wheel = 0;                    // part of a step
};
