#include "ui/WorldMap.h"
#include "net/Bands.h"
#include <QFile>
#include <QMap>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <algorithm>
#include <cmath>
#include <set>

namespace {
constexpr double kNorth = 85, kSouth = -60;     // what is shown at first
const QColor kSea(10, 17, 32), kLand(43, 57, 80), kBorder(78, 96, 124), kOutside(5, 8, 15);

const QList<QPolygonF> &outlines()
{
    static const QList<QPolygonF> all = [] {
        QList<QPolygonF> l;
        QFile f(":/natural-earth/world.txt");
        if (!f.open(QIODevice::ReadOnly)) return l;
        while (!f.atEnd()) {
            const QList<QByteArray> n = f.readLine().trimmed().split(' ');
            QPolygonF p;
            for (qsizetype i = 0; i + 1 < n.size(); i += 2) p << QPointF(n[i].toInt() / 100., n[i + 1].toInt() / 100.);
            if (p.size() > 2) l << p;
        }
        return l;
    }();
    return all;
}
double nearest(double lon, double to) { return lon - 360 * std::round((lon - to) / 360); }
}

WorldMap::WorldMap(QWidget *parent) : QWidget(parent)
{
    setObjectName("worldMap");
    setMouseTracking(true);
    setMinimumHeight(140);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

QColor WorldMap::bandColor(int band)
{
    static const QColor colors[kBandCount] = {{170, 120, 80}, {225, 95, 140}, {200, 120, 200}, {110, 140, 255}, {80, 200, 230}, {255, 208, 60},
                                              {180, 220, 70}, {255, 95, 45}, {120, 220, 160}, {255, 110, 190}, {235, 235, 235}};
    return band >= 0 && band < kBandCount ? colors[band] : QColor(160, 170, 185);
}

double WorldMap::scale() const { return std::min(width() / 360., height() / (kNorth - kSouth)) * m_zoom; }

QRectF WorldMap::world() const
{
    const double s = scale();
    return {width() / 2. - 180 * s, height() / 2. - (90 - m_middle.lat) * s, 360 * s, 180 * s};
}

QPointF WorldMap::at(GeoPoint p) const
{
    const double s = scale();
    return {width() / 2. + (nearest(p.lon, m_middle.lon) - m_middle.lon) * s, height() / 2. - (p.lat - m_middle.lat) * s};
}

void WorldMap::show(const QList<MapMark> &marks, std::optional<GeoPoint> home, qint64 utcMs)
{
    m_marks = marks;
    // The same station stays in the same place while others come and go around it.
    std::sort(m_marks.begin(), m_marks.end(), [](const MapMark &a, const MapMark &b) { return std::tie(a.call, a.hz) < std::tie(b.call, b.hz); });
    m_apart.clear();
    QMap<std::pair<int, int>, int> there;
    for (const MapMark &m : m_marks) {
        const int n = there[{qRound(m.at.lat * 2), qRound(m.at.lon * 2)}]++;
        const double r = 6.5 * std::sqrt(double(n)), turn = n * 2.399963;       // like the seeds of a sunflower
        m_apart << QPointF(r * std::cos(turn), r * std::sin(turn));
    }
    if (home != m_home) {
        m_home = home;
        if (!m_moved) showAll();
    }
    m_utcMs = utcMs;
    update();
}

QPointF WorldMap::place(const MapMark &mark) const
{
    for (qsizetype i = 0; i < m_marks.size(); ++i)
        if (m_marks[i].call == mark.call && m_marks[i].hz == mark.hz && m_marks[i].hears == mark.hears) return at(m_marks[i].at) + m_apart[i];
    return at(mark.at);
}

void WorldMap::showAll()
{
    m_zoom = 1;
    m_middle = {(kNorth + kSouth) / 2, m_home ? m_home->lon : 0};
    m_moved = false;
    m_land = {};
    update();
}

void WorldMap::move(QPointF by)
{
    const double s = scale(), high = height() / 2. / s;
    m_middle.lon = nearest(m_middle.lon - by.x() / s, 0);
    // No further than the poles, unless it all fits.
    const double top = 90 - high, bottom = -90 + high;
    m_middle.lat = top > bottom ? std::clamp(m_middle.lat + by.y() / s, bottom, top) : 0;
    m_moved = true;
    m_land = {};
    update();
}

void WorldMap::resizeEvent(QResizeEvent *) { m_land = {}; }

void WorldMap::drawLand()
{
    m_land = QPixmap(size() * devicePixelRatioF());
    m_land.setDevicePixelRatio(devicePixelRatioF());
    m_land.fill(kOutside);
    QPainter p(&m_land);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF w = world();
    const double s = scale();
    p.setClipRect(w);
    p.fillRect(w, kSea);
    p.setPen(QPen(QColor(255, 255, 255, 14), 1));
    for (int lon = -180; lon < 180; lon += 30) p.drawLine(QPointF(at({0, double(lon)}).x(), w.top()), QPointF(at({0, double(lon)}).x(), w.bottom()));
    for (int lat = -60; lat <= 60; lat += 30) p.drawLine(QPointF(w.left(), at({double(lat), m_middle.lon}).y()), QPointF(w.right(), at({double(lat), m_middle.lon}).y()));
    // The outlines run from -180 to 180, and the picture may begin anywhere.
    for (const int turn : {-360, 0, 360}) {
        QTransform t;
        t.translate(width() / 2., height() / 2.);
        t.scale(s, -s);
        t.translate(turn - m_middle.lon, -m_middle.lat);
        for (const QPolygonF &o : outlines()) {
            const QPolygonF shape = t.map(o);
            if (!shape.boundingRect().intersects(QRectF(rect()))) continue;
            p.setPen(Qt::NoPen);
            p.setBrush(kLand);
            p.drawPolygon(shape);
            // Not along the date line, which cuts through Russia, nor along the pole.
            p.setPen(QPen(kBorder, .8));
            for (qsizetype i = 1; i < o.size(); ++i)
                if (!(std::abs(o[i].x()) > 179.9 && std::abs(o[i - 1].x()) > 179.9) && o[i].y() > -89.9) p.drawLine(shape[i - 1], shape[i]);
        }
    }
}

void WorldMap::drawNight(QPainter &p) const
{
    const GeoPoint sun = geo::sunAt(m_utcMs);
    const double tilt = std::abs(sun.lat) < .1 ? std::copysign(.1, sun.lat) : sun.lat, rad = std::acos(-1.) / 180;
    const QRectF w = world();
    QPolygonF line;
    for (double x = w.left(); x <= w.right() + 1; x += 2) {
        const double lon = m_middle.lon + (x - width() / 2.) / scale();
        const double lat = std::atan(-std::cos((lon - sun.lon) * rad) / std::tan(tilt * rad)) / rad;
        line << QPointF(x, at({lat, m_middle.lon}).y());
    }
    QPolygonF night = line;
    const double dark = sun.lat < 0 ? w.top() : w.bottom();     // at the pole away from the sun
    night << QPointF(line.last().x(), dark) << QPointF(line.first().x(), dark);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 8, 125));
    p.drawPolygon(night);
    p.setPen(QPen(QColor(255, 214, 120, 130), 1.2));
    p.drawPolyline(line);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 214, 90, 60));
    p.drawEllipse(at(sun), 11, 11);
    p.setBrush(QColor(255, 224, 110));
    p.drawEllipse(at(sun), 5, 5);
}

void WorldMap::drawPath(QPainter &p, GeoPoint to) const
{
    QPainterPath path;
    QPointF last;
    for (const GeoPoint &g : geo::shortPath(*m_home, to, 64)) {
        const QPointF q = at(g);
        if (path.elementCount() && std::abs(q.x() - last.x()) < 180 * scale()) path.lineTo(q);
        else path.moveTo(q);                    // out at one side and in at the other
        last = q;
    }
    p.drawPath(path);
}

void WorldMap::paintEvent(QPaintEvent *)
{
    if (m_land.isNull()) drawLand();
    QPainter p(this);
    p.drawPixmap(0, 0, m_land);
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipRect(world());
    if (m_utcMs) drawNight(p);
    p.setBrush(Qt::NoBrush);
    if (m_home)
        for (const MapMark &m : m_marks)
            if (m.hears) {
                QColor c = bandColor(m.band);
                c.setAlpha(120);
                p.setPen(QPen(c, 1.3));
                drawPath(p, m.at);
            }
    for (qsizetype i = 0; i < m_marks.size(); ++i) {
        const MapMark &m = m_marks[i];
        const QPointF q = at(m.at) + m_apart[i];
        p.setPen(QPen(m.needed ? QColor(255, 70, 130) : QColor(8, 12, 22), m.needed ? 2 : 1));
        p.setBrush(bandColor(m.band));
        if (m.hears) p.drawPolygon(QPolygonF{q + QPointF(0, -5.5), q + QPointF(5.5, 0), q + QPointF(0, 5.5), q + QPointF(-5.5, 0)});
        else p.drawEllipse(q, m.needed ? 4.5 : 3.5, m.needed ? 4.5 : 3.5);
    }
    if (m_home) {
        const QPointF q = at(*m_home);
        p.setPen(QPen(Qt::white, 1.6));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(q, 6, 6);
        p.drawLine(q - QPointF(9, 0), q + QPointF(9, 0));
        p.drawLine(q - QPointF(0, 9), q + QPointF(0, 9));
    }
    // Which color is which band, of those shown
    p.setClipping(false);
    QFont f = font();
    f.setPixelSize(11);
    p.setFont(f);
    std::set<int> bands;
    for (const MapMark &m : m_marks) bands.insert(m.band);
    double x = 8;
    for (const int b : bands) {
        const QString name = b < 0 ? tr("other") : tr("%1 m").arg(kBands[b].name);
        const double wide = p.fontMetrics().horizontalAdvance(name) + 22;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(5, 8, 15, 170));
        p.drawRoundedRect(QRectF(x, height() - 22, wide, 17), 4, 4);
        p.setBrush(bandColor(b));
        p.drawEllipse(QPointF(x + 9, height() - 13.5), 3.5, 3.5);
        p.setPen(QColor(205, 216, 230));
        p.drawText(QRectF(x + 16, height() - 22, wide, 17), Qt::AlignVCenter | Qt::AlignLeft, name);
        x += wide + 4;
    }
}

int WorldMap::markAt(QPointF p) const
{
    int best = -1;
    double near = 9;
    for (qsizetype i = 0; i < m_marks.size(); ++i) {
        const QPointF d = at(m_marks[i].at) + m_apart[i] - p;
        if (const double r = std::hypot(d.x(), d.y()); r < near) near = r, best = int(i);
    }
    return best;
}

void WorldMap::wheelEvent(QWheelEvent *e)
{
    const double turn = e->angleDelta().y() / 120.;
    const double zoom = std::clamp(m_zoom * std::pow(1.25, turn), 1., 24.);
    e->accept();
    if (zoom == m_zoom) return;
    if (zoom == 1) return showAll();
    // What is under the pointer stays there.
    const QPointF from = e->position() - QPointF(width() / 2., height() / 2.);
    const double before = scale();
    m_zoom = zoom;
    move(from * (1 - scale() / before));
}

void WorldMap::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) m_drag = e->position();
}

void WorldMap::mouseMoveEvent(QMouseEvent *e)
{
    if (m_drag) {
        const QPointF by = e->position() - *m_drag;
        if (by.manhattanLength() < 3 && !m_moved) return;
        move(by);
        m_drag = e->position();
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    const int i = markAt(e->position());
    setCursor(i >= 0 && m_marks[i].hz ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (i < 0) QToolTip::hideText();
    else QToolTip::showText(e->globalPosition().toPoint(), m_marks[i].text, this);
}

void WorldMap::mouseReleaseEvent(QMouseEvent *)
{
    m_drag.reset();
    unsetCursor();
}

void WorldMap::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton) return;
    const int i = markAt(e->position());
    if (i < 0) showAll();
    else if (m_marks[i].hz) emit tuneRequested(m_marks[i].hz);
}
