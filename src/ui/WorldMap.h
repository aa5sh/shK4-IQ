#pragma once
#include "log/Geo.h"
#include <QPixmap>
#include <QWidget>

struct MapMark {
    GeoPoint at;
    int band = -1;              // as in kBands
    qint64 hz = 0;              // to tune to; 0 for a station that hears this one
    bool hears = false;         // with the path to it
    bool needed = false;
    QString call, text;
};

// The world, with longitude to the right and latitude up. The wheel zooms, dragging moves it.
class WorldMap : public QWidget {
    Q_OBJECT
public:
    explicit WorldMap(QWidget *parent = nullptr);
    void show(const QList<MapMark> &marks, std::optional<GeoPoint> home, qint64 utcMs);
    const QList<MapMark> &marks() const { return m_marks; }
    using QWidget::show;
    static QColor bandColor(int band);
    QPointF place(const MapMark &m) const;      // of a mark shown, apart from others in the same spot
    void showAll();
signals:
    void tuneRequested(qint64 hz);
protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
private:
    double scale() const;                       // pixels per degree
    QRectF world() const;                       // where the whole world would be
    QPointF at(GeoPoint p) const;
    void move(QPointF by);
    void drawLand();
    void drawNight(QPainter &p) const;
    void drawPath(QPainter &p, GeoPoint to) const;
    int markAt(QPointF p) const;
    QList<MapMark> m_marks;
    QList<QPointF> m_apart;                     // pixels beside its place, for each mark
    std::optional<GeoPoint> m_home;
    qint64 m_utcMs = 0;
    double m_zoom = 1;
    GeoPoint m_middle{15, 0};
    bool m_moved = false;                       // by hand: no longer follows home
    std::optional<QPointF> m_drag;
    QPixmap m_land;
};
