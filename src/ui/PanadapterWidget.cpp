#include "ui/PanadapterWidget.h"
#include "net/BandPlan.h"
#include "dsp/SnapToSignal.h"
#include <QMap>
#include <QTimeZone>
#include <QGuiApplication>
#include <array>
#include "net/CatClient.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr int kLeft = 46, kTop = 28, kAxis = 20, kPlan = 14, kRight = 8;
constexpr double kMinSpan = 2000;
constexpr size_t kMaxHistoryBins = 8192, kMaxHistoryRows = 1600;
const QColor kBackground(9, 14, 24), kPlot(5, 9, 17), kGrid(255, 255, 255, 24), kText(150, 168, 190);

// History bytes cover -180..-10 dB in 2/3 dB steps.
quint8 pack(float db) { return quint8(std::clamp((db + 180.f) * 1.5f, 0.f, 255.f)); }
double unpack(int v) { return v / 1.5 - 180.; }

using Table = std::array<QRgb, 256>;
struct Theme {
    const char *name;
    std::array<QRgb, 7> stops;          // from the noise floor up, evenly spaced
};
constexpr Theme kThemes[] = {
    {"Classic", {0x040814, 0x0c1c54, 0x1454aa, 0x1eaaa0, 0xc8d246, 0xfa8228, 0xfff5eb}},
    {"Fire", {0x060309, 0x2a0a45, 0x6b176e, 0xb5305a, 0xec6224, 0xfbb41a, 0xfcffc8}},
    {"Viridis", {0x070212, 0x25123f, 0x3a4a8a, 0x26758e, 0x24a184, 0x7ad151, 0xfde725}},
    {"Ice", {0x030812, 0x0a1f3c, 0x12406e, 0x1f6ea6, 0x4aa5d8, 0xa2dcf5, 0xffffff}},
    {"Grayscale", {0x060606, 0x1c1c1c, 0x3c3c3c, 0x656565, 0x969696, 0xcccccc, 0xffffff}},
    {"Night red", {0x060101, 0x200404, 0x480808, 0x7c0e0c, 0xb41a14, 0xe23a28, 0xff8a70}}};

const Table &colorTable(int theme)
{
    static const auto tables = [] {
        std::array<Table, std::size(kThemes)> all;
        for (size_t n = 0; n < all.size(); ++n)
            for (int i = 0; i < 256; ++i) {
                const auto &stops = kThemes[n].stops;
                const double p = i / 255. * (stops.size() - 1);
                const size_t k = std::min(size_t(p), stops.size() - 2);
                auto mix = [&](int shift) {
                    const int from = stops[k] >> shift & 255, to = stops[k + 1] >> shift & 255;
                    return int(from + (p - double(k)) * (to - from));
                };
                all[n][size_t(i)] = qRgb(mix(16), mix(8), mix(0));
            }
        return all;
    }();
    return tables[size_t(std::clamp(theme, 0, int(std::size(kThemes)) - 1))];
}

QString formatHz(double hz)
{
    const qint64 v = qRound64(hz);
    return QStringLiteral("%1.%2.%3").arg(v / 1000000)
        .arg(v / 1000 % 1000, 3, 10, QChar('0')).arg(v % 1000, 3, 10, QChar('0'));
}

double niceStep(double raw)
{
    const double p = std::pow(10, std::floor(std::log10(raw)));
    for (double m : {1., 2., 5.}) if (m * p >= raw) return m * p;
    return 10 * p;
}
}

QStringList PanadapterWidget::themes()
{
    QStringList names;
    for (const Theme &t : kThemes) names << t.name;
    return names;
}

QPixmap PanadapterWidget::themeSample(int theme, QSize size)
{
    QImage img(256, 1, QImage::Format_RGB32);
    for (int i = 0; i < 256; ++i) img.setPixel(i, 0, colorTable(theme)[size_t(i)]);
    return QPixmap::fromImage(img.scaled(size));
}

PanadapterWidget::PanadapterWidget(const QString &name, QColor color, QWidget *parent)
    : QWidget(parent), m_name(name), m_idleText(tr("Not connected")), m_color(color)
{
    setObjectName(name);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setCursor(Qt::CrossCursor);
}

int PanadapterWidget::axisHeight() const
{
    return kAxis + (m_display.bandPlan ? kPlan : 0);
}

QRect PanadapterWidget::traceRect() const
{
    const int body = height() - kTop - axisHeight();
    return {kLeft, kTop, std::max(1, width() - kLeft - kRight), std::max(1, body * std::clamp(m_display.spectrumPercent, 20, 80) / 100)};
}
QRect PanadapterWidget::waterfallRect() const
{
    const QRect t = traceRect();
    const int y = t.bottom() + 1 + axisHeight();
    return {t.left(), y, t.width(), std::max(1, height() - y - 4)};
}
double PanadapterWidget::hzAt(double x) const
{
    const QRect r = traceRect();
    return m_viewLow + (x - r.left()) / r.width() * m_viewSpan;
}
double PanadapterWidget::xAt(double hz) const
{
    const QRect r = traceRect();
    return r.left() + (hz - m_viewLow) / m_viewSpan * r.width();
}

void PanadapterWidget::setView(double low, double span)
{
    if (!m_row) return;
    const double bandLow = m_row->centerHz - m_row->rate / 2., band = m_row->rate;
    span = std::clamp(span, kMinSpan, band);
    m_fullSpan = span >= band * .999;
    if (m_fullSpan) {
        low = middle().value_or(bandLow + band / 2) - band / 2;
        span = band;
    }
    // Centered, the view may reach half its width past what is received. Nothing is drawn there.
    const double past = m_display.centered ? span / 2 : 0;
    low = std::clamp(low, bandLow - past, bandLow + band - span + past);
    if (low == m_viewLow && span == m_viewSpan) return;
    m_viewLow = low;
    m_viewSpan = span;
    // Less than half a pixel does not show: the fine steps of a tuning knob need no new waterfall.
    if (span != m_drawnSpan || std::abs(low - m_drawnLow) * m_waterfall.width() > span / 2) rebuildWaterfall();
    update();
}

std::optional<double> PanadapterWidget::middle() const
{
    const double hz = double(m_vfo.hz ? m_vfo.hz : m_listening.hz);
    if (!m_display.centered || !m_row || std::abs(hz - double(m_row->centerHz)) > m_row->rate / 2.) return {};
    return hz;
}

void PanadapterWidget::showFullSpan() { setView(0, 1e12); }

void PanadapterWidget::clear()
{
    m_row.reset();
    m_average.clear();
    clearPeaks();
    m_history.clear();
    m_haveFloor = false;
    m_offsets.clear();
    m_dbmOffset.reset();
    m_viewSpan = 0;
    m_fullSpan = true;
    m_sinceRow.invalidate();
    rebuildWaterfall();
    update();
}

void PanadapterWidget::setDisplay(const DisplaySettings &s)
{
    const bool centering = s.centered != m_display.centered;
    m_display = s;
    if (!s.peakSeconds) clearPeaks();
    if (centering && m_row) showAround(middle().value_or(m_viewLow + m_viewSpan / 2), m_fullSpan ? 1e12 : m_viewSpan);
    rebuildWaterfall();
    update();
}

void PanadapterWidget::clearPeaks()
{
    m_peak.clear();
    update();
}

// The peaks follow the trace up at once, stay for a while, and then fall back to it.
void PanadapterWidget::holdPeaks()
{
    if (!m_display.peakSeconds) return;
    const qint64 now = m_clock.elapsed();
    if (m_peak.size() != m_average.size()) {
        m_peak = m_average;
        m_peakAt.assign(m_average.size(), now);
    }
    const float fall = .02f * float(std::min<qint64>(now - m_peakMs, 200));     // 20 dB a second
    m_peakMs = now;
    const qint64 hold = m_display.peakSeconds * 1000LL;
    for (size_t i = 0; i < m_peak.size(); ++i) {
        if (now - m_peakAt[i] > hold) m_peak[i] -= fall;
        if (m_average[i] < m_peak[i]) continue;
        m_peak[i] = m_average[i];
        m_peakAt[i] = now;
    }
}

void PanadapterWidget::setVfo(qint64 hz, std::optional<std::pair<int, int>> passband)
{
    if (Marker m{hz, passband}; !(m == m_vfo)) {
        // Zoomed in, the view goes along when the VFO is turned out of it.
        auto inView = [this](qint64 f) { return f > m_viewLow && f < m_viewLow + m_viewSpan; };
        const bool left = !m_fullSpan && hz != m_vfo.hz && inView(m_vfo.hz) && !inView(hz);
        const bool tuned = hz != m_vfo.hz;
        m_vfo = m;
        if (const auto at = middle(); at && tuned) showAround(*at, m_viewSpan);
        else if (left) showAround(double(hz), m_viewSpan);
        update();
    }
}

void PanadapterWidget::setListening(qint64 hz, std::optional<std::pair<int, int>> passband)
{
    if (Marker m{hz, passband}; !(m == m_listening)) {
        m_listening = m;
        update();
    }
}

void PanadapterWidget::setSpots(const QList<SpotLabel> &spots)
{
    if (spots == m_spots) return;
    m_spots = spots;
    update();
}

std::optional<qint64> PanadapterWidget::spotAt(QPointF at) const
{
    for (const auto &[box, hz] : m_spotBoxes) if (box.contains(at)) return hz;
    return {};
}

void PanadapterWidget::drawSpots(QPainter &p)
{
    m_spotBoxes.clear();
    const QRect trace = traceRect();
    const QFontMetrics fm = p.fontMetrics();
    const int line = fm.height();
    std::vector<double> rowEnd(size_t(std::max(1, trace.height() / 2 / line)), -1e9);
    QList<SpotLabel> labels;
    QMap<std::pair<QString, qint64>, int> groups;
    const bool close = xAt(m_viewLow + 3000) - xAt(m_viewLow) < 400;
    for (const SpotLabel &s : m_spots) {
        if (!close || s.group.isEmpty()) labels += s;
        else ++groups[{s.group, s.tuneHz}];
    }
    for (auto g = groups.cbegin(); g != groups.cend(); ++g)
        labels += {g.key().second + 1500, QString("%1  %2").arg(g.key().first).arg(*g), QColor(150, 190, 235), g.key().second, {}};
    if (!groups.isEmpty()) std::stable_sort(labels.begin(), labels.end(), [](auto &a, auto &b) { return a.hz < b.hz; });
    for (const SpotLabel &s : std::as_const(labels)) {
        const double x = xAt(double(s.hz));
        if (x < trace.left() || x > trace.right()) continue;
        QColor faint = s.color;
        faint.setAlpha(110);
        if (s.text.isEmpty()) {
            p.fillRect(QRectF(x - 1, trace.bottom() - 4, 3, 4), faint);
            continue;
        }
        const double w = fm.horizontalAdvance(s.text) + 8;
        const double left = std::clamp(x - w / 2, double(trace.left()), trace.right() - w);
        // The first row with room; when all are full the mark still shows.
        const auto row = std::find_if(rowEnd.begin(), rowEnd.end(), [&](double end) { return left > end + 2; });
        if (row == rowEnd.end()) {
            p.fillRect(QRectF(x - 1, trace.bottom() - 4, 3, 4), faint);
            continue;
        }
        *row = left + w;
        const QRectF box(left, trace.top() + 2 + double(row - rowEnd.begin()) * line, w, line);
        p.setPen(faint);
        p.drawLine(QPointF(x, box.bottom()), QPointF(x, trace.bottom()));
        p.fillRect(box, QColor(12, 20, 34, 215));
        p.setPen(s.color);
        p.drawText(box, Qt::AlignCenter, s.text);
        m_spotBoxes.push_back({box, s.tuneHz ? s.tuneHz : s.hz});
    }
}

void PanadapterWidget::drawMarker(QPainter &p, const Marker &m, QColor line, QColor band) const
{
    if (!m.hz) return;
    const QRect area(traceRect().topLeft(), waterfallRect().bottomRight());
    p.save();
    p.setClipRect(area);
    if (m.passband) {
        const double a = xAt(double(m.hz + m.passband->first)), b = xAt(double(m.hz + m.passband->second));
        p.fillRect(QRectF(a, area.top(), std::max(1., b - a), area.height()), band);
    }
    p.setPen(line);
    p.drawLine(QPointF(xAt(double(m.hz)), area.top()), QPointF(xAt(double(m.hz)), area.bottom()));
    p.restore();
}

void PanadapterWidget::setTransmit(qint64 hz, std::optional<std::pair<int, int>> passband)
{
    const Marker m{hz, passband};
    if (m == m_tx) return;
    m_tx = m;
    update();
}

void PanadapterWidget::setIdleText(const QString &text)
{
    if (text == m_idleText) return;
    m_idleText = text;
    update();
}

void PanadapterWidget::addRow(const SpectrumRowPtr &row)
{
    const bool moved = !m_row || m_row->centerHz != row->centerHz || m_row->rate != row->rate
                    || m_row->db.size() != row->db.size();
    m_row = row;
    m_sinceRow.start();
    m_clipped += .04f * (row->clipped - m_clipped);
    if (!m_clock.isValid()) m_clock.start();

    // Noise floor: 40th percentile, which strong signals barely move.
    std::vector<float> sorted = row->db;
    const auto nth = sorted.begin() + std::ptrdiff_t(sorted.size() * 2 / 5);
    std::nth_element(sorted.begin(), nth, sorted.end());
    m_autoFloor = m_haveFloor ? .95 * m_autoFloor + .05 * *nth : *nth;
    m_haveFloor = true;

    if (moved) {
        m_average = row->db;
        m_peak.clear();
        const double span = m_fullSpan || m_viewSpan <= 0 ? 1e12 : m_viewSpan;
        if (const auto at = middle()) showAround(*at, span);
        else setView(m_viewLow, span);
    } else {
        const float keep = float(m_display.averaging) / 100.f;
        for (size_t i = 0; i < m_average.size(); ++i)
            m_average[i] = keep * m_average[i] + (1 - keep) * row->db[i];
    }

    holdPeaks();

    const size_t group = std::max<size_t>(1, row->db.size() / kMaxHistoryBins);
    History h{row->lowEdgeHz(), row->binHz() * double(group), std::vector<quint8>(row->db.size() / group), m_clock.elapsed(), row->utcMs};
    for (size_t i = 0; i < h.level.size(); ++i)
        h.level[i] = pack(*std::max_element(row->db.begin() + std::ptrdiff_t(i * group),
                                            row->db.begin() + std::ptrdiff_t((i + 1) * group)));
    m_history.push_front(std::move(h));
    if (m_history.size() > kMaxHistoryRows) m_history.pop_back();

    if (!m_waterfall.isNull()) {
        m_head = (m_head + m_waterfall.height() - 1) % m_waterfall.height();
        paintRow(m_head, m_history.front());
    }
    update();
}

std::optional<double> PanadapterWidget::filterPowerDb() const
{
    if (!m_row || !m_vfo.hz || !m_vfo.passband || !isLive()) return {};
    const double edge = m_row->lowEdgeHz(), bin = m_row->binHz();
    const int a = int(std::floor((double(m_vfo.hz + m_vfo.passband->first) - edge) / bin));
    const int b = int(std::floor((double(m_vfo.hz + m_vfo.passband->second) - edge) / bin));
    if (a < 0 || b >= int(m_average.size())) return {};
    double sum = 0;
    for (int k = a; k <= b; ++k) sum += std::pow(10., double(m_average[size_t(k)]) / 10);
    return 10 * std::log10(sum / 2.0);  // the FFT window spreads power over 2.0 bins
}

std::optional<int> PanadapterWidget::filterDbm() const
{
    const auto power = filterPowerDb();
    if (!power || !m_dbmOffset) return {};
    return qRound(*power + *m_dbmOffset);
}

void PanadapterWidget::calibrate(int dbm)
{
    const auto power = filterPowerDb();
    if (!power) return;
    m_offsets.push_back(dbm - *power);
    if (m_offsets.size() > 80) m_offsets.pop_front();
    if (m_offsets.size() < 10) return;
    // The median ignores moments when meter and spectrum catch different
    // syllables. Small wander is ignored so the scale stands still.
    std::vector<double> v(m_offsets.begin(), m_offsets.end());
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
    const double median = v[v.size() / 2];
    if (!m_dbmOffset || std::abs(median - *m_dbmOffset) > 2) {
        m_dbmOffset = median;
        update();
    }
}

QString PanadapterWidget::levelText(double db) const
{
    if (!m_dbmOffset) return tr("%1 dB").arg(db, 0, 'f', 1);
    return tr("%1  (%2 dBm)").arg(RadioState::sUnits(db + *m_dbmOffset)).arg(qRound(db + *m_dbmOffset));
}

void PanadapterWidget::paintRow(int y, const History &h)
{
    Table color;                       // level byte to pixel, at current levels
    const double low = floorDb(), scale = 255. / m_display.rangeDb;
    const Table &table = colorTable(m_display.theme);
    for (int v = 0; v < 256; ++v)
        color[size_t(v)] = table[size_t(std::clamp((unpack(v) - low) * scale, 0., 255.))];

    auto *out = reinterpret_cast<QRgb *>(m_waterfall.scanLine(y));
    const int w = m_waterfall.width(), n = int(h.level.size());
    const double step = m_viewSpan / w / h.binHz, first = (m_viewLow - h.lowEdgeHz) / h.binHz;
    for (int x = 0; x < w; ++x) {
        const int a = int(std::floor(first + x * step));
        const int b = std::max(a + 1, int(std::floor(first + (x + 1) * step)));
        if (b <= 0 || a >= n) { out[x] = kPlot.rgb(); continue; }
        quint8 peak = 0;
        for (int k = std::max(a, 0); k < std::min(b, n); ++k) peak = std::max(peak, h.level[size_t(k)]);
        out[x] = color[peak];
    }
}

void PanadapterWidget::rebuildWaterfall()
{
    const QSize size = waterfallRect().size() * devicePixelRatioF();
    if (m_waterfall.size() != size)
        m_waterfall = QImage(size, QImage::Format_RGB32);
    m_waterfall.fill(kPlot);
    m_head = 0;
    m_drawnLow = m_viewLow;
    m_drawnSpan = m_viewSpan;
    if (m_viewSpan <= 0) return;
    const int rows = std::min(m_waterfall.height(), int(m_history.size()));
    for (int y = 0; y < rows; ++y) paintRow(y, m_history[size_t(y)]);
}

QImage PanadapterWidget::snapshot()
{
    if (!m_row || m_viewSpan <= 0) return {};
    const auto plot = grab();
    const auto utc = m_row->utcMs ? QDateTime::fromMSecsSinceEpoch(m_row->utcMs, QTimeZone::utc()) : QDateTime();
    const auto low = qRound64(m_viewLow), high = qRound64(m_viewLow + m_viewSpan);
    const auto mhz = [](qint64 hz) { return QString::number(double(hz) / 1e6, 'f', 6); };
    const auto when = utc.isValid() ? utc.toString("yyyy-MM-dd HH:mm:ss 'UTC'") : tr("Signal UTC unknown");
    const auto range = tr("%1 – %2 MHz").arg(mhz(low), mhz(high));
    const auto station = m_vfo.hz ? tr("VFO %1 MHz").arg(mhz(m_vfo.hz)) : QString();
    const auto line = m_name + "   " + when;
    const auto detail = range + "   " + station;
    const auto dpr = plot.devicePixelRatio();
    const int lineHeight = fontMetrics().height() + 4;
    const bool wrap = fontMetrics().horizontalAdvance(line + detail) + 40 > width();
    const int footer = (wrap ? 2 : 1) * lineHeight + 10;
    QImage image(plot.width(), plot.height() + qCeil(footer * dpr), QImage::Format_RGB32);
    image.setDevicePixelRatio(dpr);
    image.fill(kBackground);
    QPainter p(&image);
    p.drawPixmap(0, 0, plot);
    p.setFont(font());
    p.setPen(m_color);
    QRect box(12, height() + 5, width() - 24, lineHeight);
    p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, line);
    p.setPen(QColor("#e4edf5"));
    if (wrap) box.translate(0, lineHeight);
    p.drawText(box, (wrap ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter, detail);
    p.end();
    image.setText("Receiver", m_name);
    image.setText("CapturedUTC", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (utc.isValid()) image.setText("SignalUTC", utc.toString(Qt::ISODateWithMs));
    image.setText("LowHz", QString::number(low));
    image.setText("HighHz", QString::number(high));
    if (m_vfo.hz) image.setText("VFOHz", QString::number(m_vfo.hz));
    return image;
}

void PanadapterWidget::resizeEvent(QResizeEvent *) { rebuildWaterfall(); }

void PanadapterWidget::paintEvent(QPaintEvent *)
{
    // Moving to a display with another scale factor does not send a resize.
    if (m_waterfall.size() != waterfallRect().size() * devicePixelRatioF()) rebuildWaterfall();

    QPainter p(this);
    p.fillRect(rect(), kBackground);
    const QRect trace = traceRect(), fall = waterfallRect();
    p.fillRect(trace, kPlot);

    const int rows = m_waterfall.height(), older = rows - m_head;
    const double dpr = double(rows) / fall.height();
    p.drawImage(QRectF(fall.left(), fall.top(), fall.width(), older / dpr), m_waterfall,
                QRectF(0, m_head, m_waterfall.width(), older));
    if (m_head)
        p.drawImage(QRectF(fall.left(), fall.top() + older / dpr, fall.width(), m_head / dpr), m_waterfall,
                    QRectF(0, 0, m_waterfall.width(), m_head));

    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * .85);
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(m_color);
    p.drawText(QRect(10, 0, 60, kTop), Qt::AlignVCenter, m_name);

    if (m_row && m_viewSpan > 0) {
        const double low = floorDb(), range = m_display.rangeDb;
        auto yAt = [&](double db) {
            return trace.bottom() - std::clamp((db - low) / range, 0., 1.) * trace.height();
        };
        p.setFont(small);
        auto levelLine = [&](double db, const QString &label) {
            const double y = yAt(db);
            p.setPen(kGrid);
            p.drawLine(QPointF(trace.left(), y), QPointF(trace.right(), y));
            p.setPen(kText);
            if (y > trace.top() + 6 && y < trace.bottom() - 4)
                p.drawText(QRectF(0, y - 8, kLeft - 5, 16), Qt::AlignRight | Qt::AlignVCenter, label);
        };
        if (m_dbmOffset) {
            // S1 to S9 in 6 dB steps, then S9+10, +20 and so on, thinned to fit.
            const double s9 = -73 - *m_dbmOffset, pxPerDb = trace.height() / range;
            const int unit = pxPerDb * 6 >= 15 ? 1 : pxPerDb * 12 >= 15 ? 2 : 4;
            for (int s = 9; s >= 1; s -= unit)
                if (const double db = s9 - 6 * (9 - s); db >= low && db <= low + range)
                    levelLine(db, QStringLiteral("S%1").arg(s));
            const int over = pxPerDb * 10 >= 15 ? 10 : 20;
            for (int d = over; s9 + d <= low + range; d += over)
                if (s9 + d >= low) levelLine(s9 + d, QStringLiteral("+%1").arg(d));
        } else {
            const double dbStep = niceStep(range / 5);
            for (double db = std::ceil(low / dbStep) * dbStep; db <= low + range; db += dbStep)
                levelLine(db, QString::number(db));
        }
        const double hzStep = niceStep(m_viewSpan / std::max(2, trace.width() / 100));
        const int decimals = hzStep >= 1000 ? 3 : hzStep >= 100 ? 4 : 5;
        for (double hz = std::ceil(m_viewLow / hzStep) * hzStep; hz <= m_viewLow + m_viewSpan; hz += hzStep) {
            const double x = xAt(hz);
            p.setPen(kGrid);
            p.drawLine(QPointF(x, trace.top()), QPointF(x, trace.bottom()));
            p.setPen(kText);
            if (x > trace.left() + 25 && x < trace.right() - 25)
                p.drawText(QRectF(x - 45, trace.bottom() + 1, 90, kAxis), Qt::AlignCenter,
                           QString::number(hz / 1e6, 'f', decimals));
        }

        if (m_display.bandPlan) drawBandPlan(p);
        if (m_display.timeMarks) drawTimes(p);

        // Peak of the bins under each device pixel; interpolated when zoomed in.
        const double edge = m_row->lowEdgeHz(), bin = m_row->binHz();
        const int n = int(m_average.size()), px = std::max(2, int(trace.width() * devicePixelRatioF()));
        const auto lineOf = [&](const std::vector<float> &level) {
            QPolygonF line;
            line.reserve(px + 2);
            for (int i = 0; i < px; ++i) {
                const double a = (m_viewLow + m_viewSpan * i / px - edge) / bin;
                const double b = (m_viewLow + m_viewSpan * (i + 1) / px - edge) / bin;
                if (b <= 0 || a >= n) continue;         // past what is received
                double db;
                if (b - a < 1) {
                    const double c = std::clamp((a + b) / 2 - .5, 0., n - 1.001);
                    const size_t k = size_t(c);
                    db = level[k] + (c - double(k)) * (level[k + 1] - level[k]);
                } else {
                    const int k0 = std::clamp(int(a), 0, n - 1), k1 = std::clamp(int(b), k0 + 1, n);
                    db = *std::max_element(level.begin() + k0, level.begin() + k1);
                }
                line << QPointF(trace.left() + (i + .5) * trace.width() / px, yAt(db));
            }
            return line;
        };
        const QPolygonF line = lineOf(m_average);
        QPolygonF fill = line;
        if (!line.isEmpty())
            fill << QPointF(line.last().x() + 1, trace.bottom() + 1) << QPointF(line.first().x() - 1, trace.bottom() + 1);
        QColor body = m_color;
        body.setAlpha(50);
        p.setPen(Qt::NoPen);
        p.setBrush(body);
        p.drawPolygon(fill);
        p.setBrush(Qt::NoBrush);
        p.setRenderHint(QPainter::Antialiasing);
        if (m_peak.size() == m_average.size()) {
            p.setPen(QPen(QColor(235, 241, 248, 130), 1));
            p.drawPolyline(lineOf(m_peak));
        }
        p.setPen(QPen(m_color, 1));
        p.drawPolyline(line);
        p.setRenderHint(QPainter::Antialiasing, false);

        drawClear(p);
        drawTones(p);
        // Where this receiver is tuned to it as well, its own shading is enough.
        if (m_tx.hz != m_vfo.hz) drawMarker(p, m_tx, Qt::transparent, QColor(255, 90, 110, 60));
        drawMarker(p, m_vfo, QColor(255, 90, 110), QColor(255, 255, 255, 40));
        if (m_handles && m_vfo.hz && m_vfo.passband) {
            const double a = xAt(double(m_vfo.hz + m_vfo.passband->first)), b = xAt(double(m_vfo.hz + m_vfo.passband->second));
            if (b - a >= 10) {
                p.save();
                p.setClipRect(trace);
                p.fillRect(QRectF(a, trace.top(), b - a, 3), QColor(255, 255, 255, 150));
                p.fillRect(QRectF(a - 1, trace.top(), 2, 14), QColor(255, 255, 255, 200));
                p.fillRect(QRectF(b - 1, trace.top(), 2, 14), QColor(255, 255, 255, 200));
                p.restore();
            }
        }
        drawMarker(p, m_listening, QColor(255, 226, 110), QColor(255, 226, 110, 45));
        p.setFont(small);
        drawSpots(p);
        if (const double x = xAt(double(m_suggestion)); m_suggestion && x > trace.left() && x < trace.right()) {
            const QColor green(110, 235, 160);
            p.setPen(QPen(green, 1.5, Qt::DashLine));
            p.drawLine(QPointF(x, trace.top()), QPointF(x, fall.bottom()));
            const QString text = tr("Call here");
            const double w = p.fontMetrics().horizontalAdvance(text) + 8;
            const QRectF tag(std::min(x + 2, trace.right() - w), trace.bottom() - 34, w, 15);       // above the TX tag
            p.fillRect(tag, green);
            p.setPen(QColor(9, 14, 24));
            p.drawText(tag, Qt::AlignCenter, text);
        }
        if (const double x = xAt(double(m_tx.hz)); m_tx.hz && x > trace.left() && x < trace.right()) {
            const QColor red(255, 90, 110);
            p.setPen(QPen(red, 1.5, Qt::DashLine));
            p.drawLine(QPointF(x, trace.top()), QPointF(x, fall.bottom()));
            const QRectF tag(std::min(x + 2, trace.right() - 24.), trace.bottom() - 17, 24, 15);
            p.fillRect(tag, red);
            p.setPen(Qt::white);
            p.drawText(tag, Qt::AlignCenter, tr("TX"));
        }

        p.setFont(font());
        p.setPen(QColor(225, 233, 243));
        const QString about = tr("%1 MHz    %2 kS/s    %3 bit    span %4 kHz")
                       .arg(formatHz(double(m_row->centerHz))).arg(m_row->rate / 1000).arg(m_row->bits)
                       .arg(m_viewSpan / 1000, 0, 'f', m_viewSpan < 20000 ? 1 : 0);
        p.drawText(QRect(72, 0, width() - 80, kTop), Qt::AlignVCenter, about);
        if (overloaded()) {
            const QString warning = m_row->bits == 16 ? tr("OVERLOAD: set K4-IQ to 24 bit") : tr("OVERLOAD");
            const int w = p.fontMetrics().horizontalAdvance(warning) + 14;
            const QRect box(72 + p.fontMetrics().horizontalAdvance(about) + 20, 3, w, kTop - 6);
            p.fillRect(box, QColor(190, 40, 50));
            p.setPen(Qt::white);
            p.drawText(box, Qt::AlignCenter, warning);
        }
        if (m_cursor && QRect(trace.topLeft(), fall.bottomRight()).contains(m_cursor->toPoint())) {
            const double hz = hzAt(m_cursor->x());
            const int k = std::clamp(int((hz - edge) / bin), 0, n - 1);
            p.setPen(QColor(255, 255, 255, 90));
            p.drawLine(QPointF(m_cursor->x(), trace.top()), QPointF(m_cursor->x(), fall.bottom()));
            QString text = tr("%1 MHz   %2").arg(formatHz(hz), levelText(double(m_average[size_t(k)])));
            if (const qint64 at = m_display.timeMarks ? utcAt(m_cursor->y()) : 0)
                text = QDateTime::fromMSecsSinceEpoch(at, QTimeZone::utc()).toString("HH:mm:ss") + "Z   " + text;
            const bool exact = QGuiApplication::keyboardModifiers() & Qt::AltModifier;
            if (const auto to = isLive() && !m_dragHz && !exact && !spotAt(*m_cursor) ? snapAt(m_cursor->x(), m_listenMode) : std::nullopt) {
                const double x = xAt(double(*to));
                p.setPen(QPen(QColor(140, 255, 170), 1, Qt::DotLine));
                p.drawLine(QPointF(x, trace.top()), QPointF(x, fall.bottom()));
                text = tr("signal at %1   |   ").arg(formatHz(double(*to))) + text;
            }
            p.setPen(kText);
            p.drawText(QRect(0, 0, width() - kRight, kTop), Qt::AlignVCenter | Qt::AlignRight, text);
        }
    }
    if (!isLive()) {
        p.setFont(bold);
        const QRect box = p.fontMetrics().boundingRect(trace, Qt::AlignCenter, m_idleText).adjusted(-14, -7, 14, 7);
        p.fillRect(box, QColor(20, 30, 48, 230));
        p.setPen(QColor(225, 233, 243));
        p.drawText(trace, Qt::AlignCenter, m_idleText);
    }
}

qint64 PanadapterWidget::utcAt(double y) const
{
    const QRect fall = waterfallRect();
    const double row = (y - fall.top()) * m_waterfall.height() / fall.height();
    return row >= 0 && row < double(m_history.size()) ? m_history[size_t(row)].utcMs : 0;
}

void PanadapterWidget::drawTimes(QPainter &p) const
{
    const QRect fall = waterfallRect();
    const int rows = std::min(m_waterfall.height(), int(m_history.size())), some = std::min(rows, 200);
    if (some < 10) return;
    const double perPixel = double(m_waterfall.height()) / fall.height();
    const double rowMs = double(m_history.front().utcMs - m_history[size_t(some - 1)].utcMs) / (some - 1);
    if (rowMs <= 0) return;
    // The closest marks that leave room to read them; 15 s is a period of FT8.
    qint64 step = 0;
    for (const int s : {5, 15, 30, 60, 120, 300, 600}) {
        step = s * 1000LL;
        if (double(step) / rowMs / perPixel >= 30) break;
    }
    p.save();
    for (int i = 0; i + 1 < rows; ++i) {
        const qint64 newer = m_history[size_t(i)].utcMs, older = m_history[size_t(i + 1)].utcMs;
        // Not where a recording was wound or the stream was off.
        if (!older || newer <= older || newer - older > 2000 || newer / step == older / step) continue;
        const double y = fall.top() + (i + 1) / perPixel;
        p.setPen(QColor(255, 255, 255, 45));
        p.drawLine(QPointF(fall.left(), y), QPointF(fall.right(), y));
        if (y < fall.top() + 7 || y > fall.bottom() - 6) continue;
        const QTime t = QDateTime::fromMSecsSinceEpoch(newer - newer % step, QTimeZone::utc()).time();
        p.setPen(kText);
        p.drawText(QRectF(0, y - 8, kLeft - 5, 16), Qt::AlignRight | Qt::AlignVCenter, t.toString(t.second() ? ":ss" : "HH:mm"));
    }
    p.restore();
}

void PanadapterWidget::drawBandPlan(QPainter &p) const
{
    static const QColor colors[] = {{38, 104, 168}, {132, 78, 168}, {44, 122, 84}, {150, 108, 36}, {74, 88, 110}};
    const QString names[] = {tr("CW"), tr("Digital"), tr("Phone"), tr("Beacons"), tr("All modes")};
    const QRectF strip(traceRect().left(), traceRect().bottom() + 1 + kAxis, traceRect().width(), kPlan - 2);
    p.save();
    QFont tiny = font();
    tiny.setPointSizeF(font().pointSizeF() * .75);
    p.setFont(tiny);
    for (const PlanSegment &s : kBandPlan) {
        const double a = std::max(strip.left(), xAt(double(s.low))), b = std::min(strip.right(), xAt(double(s.high)));
        if (b <= a) continue;
        const QRectF part(a, strip.top(), std::max(1., b - a - 1), strip.height());     // a gap between neighbors
        p.fillRect(part, colors[int(s.use)]);
        p.setPen(QColor(235, 241, 248));
        if (p.fontMetrics().horizontalAdvance(names[int(s.use)]) + 8 <= part.width())
            p.drawText(part, Qt::AlignCenter, names[int(s.use)]);
    }
    p.restore();
}

void PanadapterWidget::setSuggestion(qint64 hz)
{
    if (hz == m_suggestion) return;
    m_suggestion = hz;
    update();
}

void PanadapterWidget::setClear(const QList<qint64> &hz, std::pair<int, int> width)
{
    if (hz == m_clear && width == m_clearWidth) return;
    m_clear = hz;
    m_clearWidth = width;
    update();
}

void PanadapterWidget::drawClear(QPainter &p) const
{
    const QRect trace = traceRect();
    p.save();
    p.setClipRect(QRect(trace.topLeft(), waterfallRect().bottomRight()));
    for (int i = 0; i < m_clear.size(); ++i) {
        const double a = xAt(double(m_clear[i] + m_clearWidth.first)), b = std::max(a + 3, xAt(double(m_clear[i] + m_clearWidth.second)));
        p.fillRect(QRectF(a, trace.top(), b - a, waterfallRect().bottom() - trace.top()), QColor(110, 235, 160, i ? 28 : 55));
        p.fillRect(QRectF(a, trace.bottom() - 3, b - a, 4), QColor(110, 235, 160, i ? 150 : 255));
    }
    p.restore();
}

void PanadapterWidget::setNotches(const std::vector<Notch> &notches)
{
    m_notches = notches;
    update();
}

void PanadapterWidget::setTones(const QList<qint64> &carriers, qint64 peakHz)
{
    m_carriers = carriers;
    m_peakHz = peakHz;
    update();
}

void PanadapterWidget::drawTones(QPainter &p) const
{
    const QRect trace = traceRect();
    const QColor orange(255, 160, 60);
    p.save();
    p.setClipRect(QRect(trace.topLeft(), waterfallRect().bottomRight()));
    for (const Notch &n : m_notches) {
        const double x = xAt(double(n.hz)), half = std::max(1.5, (xAt(double(n.hz + n.widthHz)) - x) / 2);
        QColor band = orange;
        band.setAlpha(110);
        p.fillRect(QRectF(x - half, trace.top(), 2 * half, waterfallRect().bottom() - trace.top()), band);
        p.fillRect(QRectF(x - std::max(half, 4.), trace.top(), 2 * std::max(half, 4.), 4), orange);
    }
    p.setPen(QPen(orange, 1, Qt::DashLine));
    for (qint64 hz : m_carriers) p.drawLine(QPointF(xAt(double(hz)), trace.top()), QPointF(xAt(double(hz)), trace.bottom()));
    if (m_peakHz) {
        const double x = xAt(double(m_peakHz)), y = trace.bottom();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(90, 230, 255));
        p.drawPolygon(QPolygonF{{x, y - 9}, {x - 6, y}, {x + 6, y}});
    }
    p.restore();
}

bool PanadapterWidget::onSpectrum(QPointF at) const
{
    return QRect(traceRect().topLeft(), waterfallRect().bottomRight()).contains(at.toPoint());
}

// The top of the strongest signal within a few pixels.
qint64 PanadapterWidget::signalAt(double x) const
{
    const double edge = m_row->lowEdgeHz(), bin = m_row->binHz();
    const int n = int(m_average.size());
    if (n < 3) return qRound64(hzAt(x));
    const int lo = std::clamp(int((hzAt(x - 5) - edge) / bin), 1, n - 2), hi = std::clamp(int((hzAt(x + 5) - edge) / bin), lo, n - 2);
    const auto top = std::max_element(m_average.begin() + lo, m_average.begin() + hi + 1);
    if (*top < *std::min_element(m_average.begin() + lo, m_average.begin() + hi + 1) + 6) return qRound64(hzAt(x));
    const float a = top[-1], b = top[0], c = top[1], bend = a - 2 * b + c;
    const double shift = bend < 0 ? std::clamp(.5f * (a - c) / bend, -.5f, .5f) : 0;
    return qRound64(edge + (double(top - m_average.begin()) + .5 + shift) * bin);
}

void PanadapterWidget::setSnap(int tuneMode, int listenMode)
{
    m_tuneMode = tuneMode;
    m_listenMode = listenMode;
}

std::optional<qint64> PanadapterWidget::snapAt(double x, int mode) const
{
    if (!mode || m_history.empty()) return {};
    const History &now = m_history.front();
    const double at = hzAt(x), reach = std::clamp(hzAt(x + 8) - at, 50., 1500.), margin = snapMargin(mode, reach);
    const int n = int(now.level.size());
    const int lo = std::clamp(int((at - margin - now.lowEdgeHz) / now.binHz), 0, n);
    const int hi = std::clamp(int((at + margin - now.lowEdgeHz) / now.binHz), lo, n);
    // Speech and keying come and go: average the power of the last seconds.
    static const auto power = [] {
        std::array<float, 256> t;
        for (int i = 0; i < 256; ++i) t[size_t(i)] = std::pow(10.f, (float(i) / 1.5f - 180) / 10);
        return t;
    }();
    std::vector<float> sum(size_t(hi - lo));
    int rows = 0;
    for (const History &h : m_history) {
        if (now.ms - h.ms > 6000 || h.lowEdgeHz != now.lowEdgeHz || h.level.size() != now.level.size()) break;
        for (int k = lo; k < hi; ++k) sum[size_t(k - lo)] += power[h.level[size_t(k)]];
        ++rows;
    }
    for (float &v : sum) v = 10 * std::log10(v / float(rows));
    return snapToSignal({now.lowEdgeHz + (lo + .5) * now.binHz, now.binHz, std::move(sum)}, at, mode, reach);
}

qint64 PanadapterWidget::target(const QMouseEvent *e, int mode) const
{
    const double x = e->position().x();
    if (const auto spot = spotAt(e->position())) return *spot;
    if (!(e->modifiers() & Qt::AltModifier)) {
        for (const qint64 hz : m_clear)
            if (hzAt(x) >= double(hz + m_clearWidth.first) && hzAt(x) <= double(hz + m_clearWidth.second)) return hz;
        if (const auto hz = snapAt(x, mode)) return *hz;
    }
    return qRound64(hzAt(x) / 10) * 10;
}

void PanadapterWidget::contextMenuEvent(QContextMenuEvent *e)
{
    m_dragHz.reset();
    if (m_row && isLive() && onSpectrum(e->pos()))
        emit menuRequested(signalAt(e->pos().x()), 6 * m_viewSpan / std::max(1, traceRect().width()), e->globalPos());
}

void PanadapterWidget::zoom(double x, double factor)
{
    if (!m_row) return;
    const double at = hzAt(x), span = std::clamp(m_viewSpan * factor, kMinSpan, double(m_row->rate));
    if (const auto c = middle()) showAround(*c, span);
    else setView(at - (at - m_viewLow) * span / m_viewSpan, span);
}

void PanadapterWidget::showSpan(double hz)
{
    if (!m_row) return;
    const double span = std::clamp(hz, kMinSpan, double(m_row->rate));
    if (const auto c = middle()) return showAround(*c, span);
    const double at = double(m_listening.hz ? m_listening.hz : m_vfo.hz);
    const bool inView = at >= m_viewLow && at <= m_viewLow + m_viewSpan;
    setView((inView ? at : m_viewLow + m_viewSpan / 2) - span / 2, span);
}

bool PanadapterWidget::event(QEvent *e)
{
    if (e->type() == QEvent::NativeGesture) {
        const auto *g = static_cast<QNativeGestureEvent *>(e);
        if (g->gestureType() == Qt::ZoomNativeGesture) {
            zoom(g->position().x(), 1 / std::clamp(1 + g->value(), .5, 2.));
            return true;
        }
    }
    return QWidget::event(e);
}

void PanadapterWidget::wheelEvent(QWheelEvent *e)
{
    e->accept();
    if (!m_row) return;
    const QPoint d = e->angleDelta();
    if (e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
        zoom(e->position().x(), std::pow(.85, d.y() / 120.));
    } else if (std::abs(d.x()) > std::abs(d.y())) {
        setView(m_viewLow - m_viewSpan * d.x() / 1200., m_viewSpan);
    } else if (e->phase() != Qt::ScrollMomentum) {      // coasting must not turn the radio
        if (e->phase() == Qt::ScrollBegin) m_wheel = 0;
        m_wheel += e->inverted() ? -d.y() : d.y();
        const int steps = m_wheel / 120;
        m_wheel -= steps * 120;
        if (steps) emit stepRequested(steps);
    }
}

void PanadapterWidget::setFilterHandles(bool on, bool symmetric)
{
    m_handles = on;
    m_symmetric = symmetric;
}

PanadapterWidget::Grip PanadapterWidget::gripAt(QPointF at) const
{
    if (!m_handles || !m_vfo.hz || !m_vfo.passband || !m_row || !isLive() || !onSpectrum(at)) return Grip::None;
    const double a = xAt(double(m_vfo.hz + m_vfo.passband->first)), b = xAt(double(m_vfo.hz + m_vfo.passband->second));
    if (b - a < 10) return Grip::None;          // zoomed too far out to do it with any care
    const double inside = std::min(4., (b - a) / 4);
    if (at.x() >= a - 5 && at.x() <= a + inside) return Grip::Low;
    if (at.x() >= b - inside && at.x() <= b + 5) return Grip::High;
    if (!m_symmetric && at.x() > a && at.x() < b && at.y() < traceRect().top() + 12) return Grip::Whole;
    return Grip::None;
}

void PanadapterWidget::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || !m_row) return;
    m_dragHz = hzAt(e->position().x());
    m_pressed = e->position();
    m_dragged = false;
    m_grip = e->modifiers() & Qt::ShiftModifier ? Grip::None : gripAt(e->position());
    if (m_grip != Grip::None) m_gripped = *m_vfo.passband;
}

void PanadapterWidget::mouseMoveEvent(QMouseEvent *e)
{
    m_cursor = e->position();
    if (!m_dragHz) {
        const Grip g = gripAt(e->position());
        if (g == Grip::None) unsetCursor();
        else setCursor(g == Grip::Whole ? Qt::OpenHandCursor : Qt::SizeHorCursor);
    }
    if (m_dragHz && std::abs(e->position().x() - m_pressed.x()) > 3) m_dragged = true;
    if (m_dragHz && m_dragged && m_grip != Grip::None) {
        const int by = qRound(hzAt(e->position().x()) - *m_dragHz);
        auto [low, high] = m_gripped;
        if (m_grip != Grip::High) low += by;
        if (m_grip != Grip::Low) high += by;
        if (m_grip == Grip::Low) low = std::min(low, m_symmetric ? -50 : high - 50);
        if (m_grip == Grip::High) high = std::max(high, m_symmetric ? 50 : low + 50);
        if (m_symmetric) (m_grip == Grip::Low ? high : low) = m_grip == Grip::Low ? -low : -high;
        emit filterDragged(low, high);
    } else if (m_dragHz && m_dragged) setView(m_viewLow + *m_dragHz - hzAt(e->position().x()), m_viewSpan);
    update();
}

void PanadapterWidget::mouseReleaseEvent(QMouseEvent *e)
{
    const bool click = m_dragHz && !m_dragged && isLive()
        && onSpectrum(e->position());
    m_dragHz.reset();
    if (click && e->modifiers() & Qt::ShiftModifier) emit notchClicked(signalAt(e->position().x()));
    else if (click) emit clicked(target(e, m_listenMode));
}

void PanadapterWidget::mouseDoubleClickEvent(QMouseEvent *e)
{
    m_dragHz.reset();
    if (e->button() == Qt::LeftButton && m_row && isLive() && !(e->modifiers() & Qt::ShiftModifier)
        && onSpectrum(e->position()))
        emit tuneRequested(target(e, m_tuneMode));
}

void PanadapterWidget::leaveEvent(QEvent *)
{
    m_cursor.reset();
    update();
}
