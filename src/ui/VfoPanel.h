#pragma once
#include "net/CatClient.h"
#include <QTimer>
#include <QWidget>

// One VFO: large digits that tune with the wheel, mode, filter and S-meter.
class VfoPanel : public QWidget {
    Q_OBJECT
public:
    VfoPanel(const QString &name, QColor color, QWidget *parent = nullptr);
    // metered: the receiver is on and not transmitting, so its S-meter means something.
    void setState(const VfoState &v, bool metered);
    // This VFO sets the transmit frequency although the other might be expected
    // to (split), or moved by its offset (XIT).
    void setTransmit(bool split, bool xit);
    void setActive(bool on);            // the one the band buttons act on
    void cancelTuning();                // the radio refused
    // Turns the VFO by this much, adding up faster than the radio can answer.
    void nudge(qint64 deltaHz);
    qint64 shownHz() const { return m_target ? m_target : m_v.hz; }
    QRectF digitRect(int power) const;  // of the 10^power Hz digit, 0..7
    QRectF modeRect() const { return m_modeChip; }      // as last drawn
    QRectF filterRect() const { return m_filterChip; }
    QSize sizeHint() const override { return {380, 112}; }
    QSize minimumSizeHint() const override { return {300, 112}; }

signals:
    void tuneRequested(qint64 hz);
    void activated();
    void modeMenuRequested(QPoint global);
    void filterMenuRequested(QPoint global);

protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    int digitAt(QPointF p) const;       // -1 if none
    void send();
    void moveNeedle();

    QString m_name;
    QColor m_color;
    VfoState m_v;
    // Where the wheel is heading. The radio reports only every 100 ms, so steps
    // add to this and not to the last report.
    qint64 m_target = 0;
    QTimer m_send, m_settle, m_needle;
    bool m_unsent = false, m_active = false, m_metered = false, m_split = false, m_xit = false;
    QRectF m_modeChip, m_filterChip;
    int m_hover = -1, m_wheel = 0;
    double m_meter = 0;                 // shown position, 0..1
};
