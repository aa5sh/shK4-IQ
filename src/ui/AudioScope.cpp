#include "ui/AudioScope.h"
#include <QCloseEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

namespace {
constexpr double kTopDb = 0, kBottomDb = -90;
// Notches and the peak have the colors they have on the panadapter.
const QColor kText(150, 168, 190), kTrace(70, 200, 170), kNotch(255, 160, 60), kPeak(90, 230, 255), kEdge(226, 235, 248);
QString pitch(double hz) { return QString::number(qRound(hz)); }
}

AudioScopeGraph::AudioScopeGraph(QWidget *parent) : QWidget(parent)
{
    setObjectName("audioScopeGraph");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setToolTip(tr("What you hear, by pitch, after noise reduction and the equalizer. The volume does not change it.\n"
                  "White lines are the edges of the receive filter. Orange bands are your notches, dashed orange lines\n"
                  "automatic ones, and the blue triangle is the CW peak filter."));
    m_clock.start();
}

QRectF AudioScopeGraph::plot() const { return QRectF(rect()).adjusted(36, 20, -10, -20); }

double AudioScopeGraph::xAt(double hz) const { return plot().left() + plot().width() * hz / m_topHz; }

void AudioScopeGraph::setLevels(const AudioLevels &l)
{
    const float fall = .015f * float(m_clock.restart());            // 15 dB a second
    if (m_db.size() != l.fine.size()) {
        m_db = l.fine;
        m_peaks = l.fine;
    }
    for (size_t i = 0; i < m_db.size(); ++i) {
        const float d = l.fine[i] - m_db[i];
        m_db[i] += (d > 0 ? .6f : .25f) * d;                        // quick up, calmer down
        m_peaks[i] = std::max(m_peaks[i] - fall, m_db[i]);
    }
    m_open = l.open;
    update();
}

void AudioScopeGraph::setMarks(const Tuning &t, const std::vector<Notch> &notches, const QList<qint64> &carriers, qint64 peakHz)
{
    m_filter = t.heard(t.lowHz, t.highHz);
    // Room beside the filter, in steps, so that the scale stands still while the filter moves a little.
    m_topHz = std::clamp(std::ceil((m_filter ? m_filter->second : 4000.) * 1.15 / 500) * 500, 1500., 6000.);
    m_marks.clear();
    const auto add = [&](Mark::Kind kind, qint64 hz, int width) {
        const double low = double(hz - t.tuneHz) - width / 2., high = low + width;
        if (high < t.lowHz || low > t.highHz) return;               // not in what is heard
        if (const auto at = t.heard(low, high)) m_marks.push_back({kind, at->first, at->second});
    };
    for (const Notch &n : notches) add(Mark::Manual, n.hz, n.widthHz);
    for (const qint64 hz : carriers) add(Mark::Automatic, hz, 0);
    if (peakHz) add(Mark::Peak, peakHz, 0);
    update();
}

void AudioScopeGraph::clear()
{
    m_db.clear();
    m_peaks.clear();
    m_marks.clear();
    m_filter.reset();
    update();
}

void AudioScopeGraph::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(9, 14, 24));
    const QRectF area = plot();
    p.fillRect(area, QColor(5, 9, 17));
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * .85);
    p.setFont(small);
    const QFontMetricsF metrics(small);
    const auto y = [&](double db) { return area.bottom() - std::clamp((db - kBottomDb) / (kTopDb - kBottomDb), 0., 1.) * area.height(); };
    for (int db = -80; db <= 0; db += 20) {
        p.setPen(QColor(255, 255, 255, 20));
        p.drawLine(QPointF(area.left(), y(db)), QPointF(area.right(), y(db)));
        p.setPen(kText);
        p.drawText(QRectF(0, y(db) - 8, area.left() - 5, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(db));
    }
    const int step = m_topHz > 2000 ? 500 : 250;
    for (int hz = 0; hz <= m_topHz; hz += step) {
        const double x = xAt(hz);
        p.setPen(QColor(255, 255, 255, 20));
        p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        p.setPen(kText);
        const double half = metrics.horizontalAdvance("0000") / 2 + 2;
        p.drawText(QRectF(std::min(x, width() - half - 1) - half, area.bottom() + 2, 2 * half, 16), Qt::AlignCenter, QString::number(hz));
    }

    p.setClipRect(area);
    if (m_filter) {
        // What the filter removes lies in the shade.
        const QColor shade(120, 140, 170, 34);
        p.fillRect(QRectF(area.topLeft(), QPointF(xAt(m_filter->first), area.bottom())), shade);
        p.fillRect(QRectF(QPointF(xAt(m_filter->second), area.top()), area.bottomRight()), shade);
    }
    p.setRenderHint(QPainter::Antialiasing);
    if (!m_db.empty()) {
        const QColor color = m_open ? kTrace : QColor(120, 132, 150);       // gray while squelched
        const auto line = [&](const std::vector<float> &db) {
            QPolygonF out;
            // The highest of the steps that share a pixel.
            double x = -1, best = 0;
            for (size_t i = 0; i < db.size(); ++i) {
                const double at = std::floor(xAt(double(i) * AudioLevels::kFineHz));
                const double level = y(double(db[i]));
                if (at == x) { best = std::min(best, level); continue; }
                if (x >= 0) out << QPointF(x, best);
                x = at;
                best = level;
            }
            return out << QPointF(x, best);
        };
        const QPolygonF trace = line(m_db);
        QPainterPath fill;
        fill.moveTo(trace.first().x(), area.bottom());
        for (const QPointF &at : trace) fill.lineTo(at);
        fill.lineTo(trace.last().x(), area.bottom());
        QColor under = color;
        under.setAlpha(60);
        p.fillPath(fill, under);
        p.setPen(QPen(QColor(200, 214, 232, 90), 1));
        p.drawPolyline(line(m_peaks));
        p.setPen(QPen(color, 1.5));
        p.drawPolyline(trace);
    }
    for (const Mark &m : m_marks) {
        const double x = xAt(m.hz());
        if (m.kind == Mark::Manual) {
            const double half = std::max(1.5, (xAt(m.highHz) - xAt(m.lowHz)) / 2);
            QColor band = kNotch;
            band.setAlpha(90);
            p.fillRect(QRectF(x - half, area.top(), 2 * half, area.height()), band);
            p.fillRect(QRectF(x - std::max(half, 4.), area.top(), 2 * std::max(half, 4.), 4), kNotch);
        } else if (m.kind == Mark::Automatic) {
            p.setPen(QPen(kNotch, 1.5, Qt::DashLine));
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(kPeak);
            p.drawPolygon(QPolygonF{{x, area.bottom() - 10}, {x - 7, area.bottom()}, {x + 7, area.bottom()}});
        }
    }
    if (m_filter) {
        p.setPen(QPen(kEdge, 1.5));
        for (const double hz : {m_filter->first, m_filter->second}) p.drawLine(QPointF(xAt(hz), area.top()), QPointF(xAt(hz), area.bottom()));
    }
    p.setClipping(false);

    // Pitches over the marks, the filter's first; one that would touch another is left to the line below.
    std::vector<QRectF> taken;
    const auto label = [&](double hz, const QColor &color) {
        const QString text = pitch(hz);
        const double w = metrics.horizontalAdvance(text) + 8;
        const QRectF at(std::clamp(xAt(hz) - w / 2, 0., width() - w), 1, w, area.top() - 3);
        for (const QRectF &r : taken) if (r.intersects(at)) return;
        taken.push_back(at);
        p.setPen(color);
        p.drawText(at, Qt::AlignCenter, text);
    };
    if (m_filter) for (const double hz : {m_filter->first, m_filter->second}) label(hz, kEdge);
    for (const Mark &m : m_marks) label(m.hz(), m.kind == Mark::Peak ? kPeak : kNotch);

    if (m_pointed && !m_db.empty()) {
        const double x = xAt(*m_pointed);
        p.setPen(QColor(255, 255, 255, 90));
        p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        const size_t i = std::min(size_t(std::lround(*m_pointed / AudioLevels::kFineHz)), m_db.size() - 1);
        const QString text = tr("%1 Hz   %2 dB").arg(qRound(*m_pointed)).arg(qRound(double(m_db[i])));
        const double w = metrics.horizontalAdvance(text) + 12;
        const QRectF box(x + 8 + w > area.right() ? x - 8 - w : x + 8, area.top() + 8, w, metrics.height() + 6);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(20, 30, 48, 230));
        p.drawRoundedRect(box, 4, 4);
        p.setPen(kEdge);
        p.drawText(box, Qt::AlignCenter, text);
    }
}

void AudioScopeGraph::mouseMoveEvent(QMouseEvent *e)
{
    const QRectF area = plot();
    const double at = (e->position().x() - area.left()) / area.width();
    if (at >= 0 && at <= 1) m_pointed = at * m_topHz;
    else m_pointed.reset();
    update();
}

void AudioScopeGraph::leaveEvent(QEvent *)
{
    m_pointed.reset();
    update();
}

AudioScope::AudioScope(QWidget *parent) : QDockWidget(tr("Audio spectrum"), parent)
{
    setObjectName("audioScope");
    auto *body = new QWidget;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    m_graph = new AudioScopeGraph;
    column->addWidget(m_graph, 1);
    m_text = new QLabel;
    m_text->setObjectName("audioScopeText");
    m_text->setTextFormat(Qt::PlainText);
    m_text->setWordWrap(true);
    column->addWidget(m_text);
    setWidget(body);
}

void AudioScope::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void AudioScope::show(int channel, const AudioLevels &l, const Tuning &t, const std::vector<Notch> &notches,
                      const QList<qint64> &carriers, qint64 peakHz)
{
    if (isHidden()) return;
    m_graph->setMarks(t, notches, carriers, peakHz);
    m_graph->setLevels(l);
    QStringList text{channel ? "SUB" : "MAIN"};
    if (const auto f = m_graph->filter()) text << tr("Filter %1–%2 Hz").arg(pitch(f->first), pitch(f->second));
    else text << tr("FM: the filter and notches act before the detector, so they have no pitch");
    const auto list = [&](AudioScopeGraph::Mark::Kind kind, const QString &what) {
        QStringList at;
        for (const auto &m : m_graph->marks()) if (m.kind == kind) at << pitch(m.hz());
        if (!at.isEmpty()) text << what.arg(at.join(", "));
    };
    list(AudioScopeGraph::Mark::Manual, tr("Notch %1 Hz"));
    list(AudioScopeGraph::Mark::Automatic, tr("Auto notch %1 Hz"));
    list(AudioScopeGraph::Mark::Peak, tr("Peak %1 Hz"));
    if (!l.open) text << tr("Squelched");
    m_text->setText(text.join("  ·  "));
}

void AudioScope::clearLevels(const QString &why)
{
    m_graph->clear();
    m_text->setText(why);
}
