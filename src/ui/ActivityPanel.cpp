#include "ui/ActivityPanel.h"
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QTimeZone>
#include <QToolTip>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace {
constexpr int kLeft = 52, kRight = 8, kBars = 24, kGap = 4, kAxis = 18;
const QColor kBackground(9, 14, 24), kUnheard(5, 8, 15), kText(150, 168, 190), kBar(64, 196, 160);

QString clock(qint64 minute) { return QDateTime::fromMSecsSinceEpoch(minute * 60000, QTimeZone::UTC).toString("HH:mm"); }

QRgb color(int level)
{
    if (!level) return kUnheard.rgb();
    if (level == 1) return qRgb(12, 26, 62);
    static constexpr int stops[][3] = {{24, 92, 150}, {30, 170, 160}, {200, 210, 70}, {250, 130, 40}, {255, 245, 235}};
    const double p = std::clamp((level - 5) / 35., 0., 1.) * 4;
    const int k = std::min(int(p), 3);
    const auto mix = [&](int c) { return int(stops[k][c] + (p - k) * (stops[k + 1][c] - stops[k][c])); };
    return qRgb(mix(0), mix(1), mix(2));
}
}

// Time goes to the right and frequency up, with how busy the band was above.
class ActivityMap : public QWidget {
public:
    std::function<void(qint64)> tune;
    ActivityMap()
    {
        setObjectName("activityMap");
        setMouseTracking(true);
        setMinimumHeight(110);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }
    void set(const BandActivity::Minutes &all, qint64 now, int hours, qint64 vfoHz)
    {
        m_end = now + 1;
        m_start = m_end - hours * 60;
        m_vfoHz = vfoHz;
        m_minutes.clear();
        qint64 low = std::numeric_limits<qint64>::max(), high = 0;
        for (auto i = all.lower_bound(m_start); i != all.end() && i->first < m_end; ++i) {
            const auto &m = i->second;
            const auto known = [](char c) { return c != 0; };
            const auto a = std::find_if(m.level.begin(), m.level.end(), known);
            if (a == m.level.end()) continue;
            const auto b = std::find_if(m.level.rbegin(), m.level.rend(), known);
            low = std::min(low, m.first + qint64(a - m.level.begin()));
            high = std::max(high, m.first + qint64(m.level.rend() - b));
            m_minutes.emplace(i->first, m);
        }
        m_low = m_minutes.empty() ? 0 : low;
        m_high = m_minutes.empty() ? 0 : high;
        // Over five minutes, so that one long over does not make a peak.
        m_busy.clear();
        for (const auto &[at, m] : m_minutes) {
            double sum = 0;
            int n = 0;
            for (auto i = m_minutes.lower_bound(at - 2); i != m_minutes.end() && i->first <= at + 2; ++i, ++n) sum += i->second.busy();
            m_busy[at] = sum / n;
        }
        m_image = {};
        update();
    }
    const std::map<qint64, double> &busy() const { return m_busy; }
protected:
    QRect plot() const { return rect().adjusted(kLeft, kBars + 2 * kGap, -kRight, -kAxis); }
    double xAt(double minute) const { return plot().left() + (minute - double(m_start)) / double(m_end - m_start) * plot().width(); }
    qint64 minuteAt(double x) const { return m_start + qint64(std::floor((x - plot().left()) / plot().width() * double(m_end - m_start))); }
    double hzAt(double y) const { return (double(m_high) - (y - plot().top()) / plot().height() * double(m_high - m_low)) * BandActivity::kCell; }
    double yAt(double hz) const { return plot().top() + (double(m_high) - hz / BandActivity::kCell) / double(m_high - m_low) * plot().height(); }

    void render()
    {
        // The strongest in each pixel, so that a lone signal does not get lost.
        const int w = plot().width(), h = plot().height();
        std::vector<quint8> top(size_t(w) * size_t(h));
        for (const auto &[at, m] : m_minutes) {
            const int x0 = std::clamp(int(xAt(double(at))) - plot().left(), 0, w - 1);
            const int x1 = std::clamp(int(std::ceil(xAt(double(at + 1)))) - plot().left(), x0 + 1, w);
            for (qint64 c = m_low; c < m_high; ++c) {
                const int level = m.at(c);
                if (!level) continue;
                const int y0 = std::clamp(int((m_high - c - 1) * h / (m_high - m_low)), 0, h - 1);
                const int y1 = std::clamp(int(((m_high - c) * h + m_high - m_low - 1) / (m_high - m_low)), y0 + 1, h);
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        quint8 &p = top[size_t(y) * size_t(w) + size_t(x)];
                        p = std::max(p, quint8(level));
                    }
            }
        }
        m_image = QImage(w, h, QImage::Format_RGB32);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) m_image.setPixel(x, y, color(top[size_t(y) * size_t(w) + size_t(x)]));
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), kBackground);
        const QRect r = plot();
        if (r.width() < 20 || r.height() < 20) return;
        QFont f = font();
        f.setPixelSize(10);
        p.setFont(f);
        p.fillRect(r, kUnheard);
        if (!m_minutes.empty()) {
            if (m_image.size() != r.size()) render();
            p.drawImage(r.topLeft(), m_image);
            double most = .1;
            for (const auto &[at, b] : m_busy) most = std::max(most, b);
            const int floor = r.top() - kGap;
            for (const auto &[at, b] : m_busy) {
                const double x = xAt(double(at));
                p.fillRect(QRectF(x, floor - b / most * kBars, std::max(1., xAt(double(at + 1)) - x), b / most * kBars), kBar);
            }
            p.setPen(kText);
            p.drawText(QRect(0, floor - kBars, kLeft - 6, kBars), Qt::AlignRight | Qt::AlignVCenter, tr("Busy"));
            const double span = double(m_high - m_low) * BandActivity::kCell;
            double step = 1000;
            for (int i = 0; span / step * 18 > r.height(); ++i) step *= i % 3 == 1 ? 2.5 : 2;
            for (double hz = std::ceil(double(m_low) * BandActivity::kCell / step) * step; hz <= double(m_high) * BandActivity::kCell; hz += step) {
                const double y = yAt(hz);
                p.fillRect(QRectF(r.left() - 4, y, 4, 1), kText);
                p.drawText(QRectF(0, y - 7, kLeft - 6, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(hz / 1e6, 'f', 3));
            }
            if (const double y = yAt(double(m_vfoHz)); y >= r.top() && y <= r.bottom()) p.fillRect(QRectF(r.right() + 1, y - 1, kRight, 2), QColor(255, 82, 82));
        }
        int step = 5;
        for (const int s : {10, 15, 30, 60, 120, 180, 360})
            if (double(step) / double(m_end - m_start) * r.width() < 60) step = s;
        for (qint64 at = (m_start + step - 1) / step * step; at < m_end; at += step) {
            const double x = xAt(double(at));
            p.fillRect(QRectF(x, r.top(), 1, r.height()), QColor(255, 255, 255, 28));
            if (x > r.left() + 14 && x < r.right() - 14) {
                p.setPen(kText);
                p.drawText(QRectF(x - 30, r.bottom() + 1, 60, kAxis), Qt::AlignCenter, clock(at));
            }
        }
    }
    void resizeEvent(QResizeEvent *) override { m_image = {}; }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const QPointF at = e->position();
        const auto m = m_minutes.find(minuteAt(at.x()));
        const qint64 cell = qint64(std::floor(hzAt(at.y()) / BandActivity::kCell));
        const int level = m != m_minutes.end() && plot().contains(at.toPoint()) ? m->second.at(cell) : 0;
        if (!level) return QToolTip::hideText();
        const QString khz = QString::number(double(cell * BandActivity::kCell) / 1000, 'f', 1);
        QToolTip::showText(e->globalPosition().toPoint(), level > 1 ? tr("%1 kHz at %2 UTC: %3 dB over the noise").arg(khz, clock(m->first)).arg(level - 1)
                                                                    : tr("%1 kHz at %2 UTC: nothing heard").arg(khz, clock(m->first)), this);
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && m_high > m_low && plot().contains(e->position().toPoint()) && tune)
            tune(qRound64(hzAt(e->position().y()) / BandActivity::kCell) * BandActivity::kCell);
    }
private:
    static QString tr(const char *s) { return ActivityPanel::tr(s); }
    BandActivity::Minutes m_minutes;            // those shown
    std::map<qint64, double> m_busy;
    qint64 m_start = 0, m_end = 60, m_low = 0, m_high = 0, m_vfoHz = 0;
    QImage m_image;
};

ActivityPanel::ActivityPanel(BandActivity *activity, QWidget *parent) : QDockWidget(tr("Band activity"), parent), m_activity(activity)
{
    setObjectName("activity");
    m_band = new QComboBox;
    m_band->setObjectName("activityBand");
    m_band->addItem(tr("Band of the VFO"), -1);
    for (int b = 0; b < kBandCount; ++b) m_band->addItem(tr("%1 m").arg(kBands[b].name), b);
    m_hours = new QComboBox;
    m_hours->setObjectName("activityHours");
    for (const int h : {1, 3, 6, 12, 24}) m_hours->addItem(h == 1 ? tr("Last hour") : tr("Last %1 hours").arg(h), h);
    m_hours->setCurrentIndex(2);
    m_info = new QLabel;
    m_info->setObjectName("activityInfo");
    m_info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_map = new ActivityMap;
    m_map->tune = [this](qint64 hz) { emit tuneRequested(hz); };

    struct Body : QWidget { QSize sizeHint() const override { return {700, 210}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QHBoxLayout;
    row->addWidget(m_band);
    row->addWidget(m_hours);
    row->addWidget(m_info, 1);
    column->addLayout(row);
    column->addWidget(m_map, 1);
    setWidget(body);
    body->setMinimumWidth(290);
    for (auto *c : {m_band, m_hours}) connect(c, &QComboBox::currentIndexChanged, this, &ActivityPanel::draw);
}

void ActivityPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

int ActivityPanel::hours() const { return m_hours->currentData().toInt(); }
void ActivityPanel::setHours(int hours) { m_hours->setCurrentIndex(std::max(0, m_hours->findData(hours))); }

void ActivityPanel::refresh(qint64 vfoHz, qint64 nowMs)
{
    m_vfoHz = vfoHz;
    m_nowMs = nowMs;
    draw();
}

void ActivityPanel::draw()
{
    const int chosen = m_band->currentData().toInt(), band = chosen < 0 ? bandOf(m_vfoHz) : chosen;
    const qint64 now = m_nowMs / 60000;
    static const BandActivity::Minutes none;
    m_map->set(band < 0 ? none : m_activity->minutes(band), now, hours(), m_vfoHz);
    const auto &busy = m_map->busy();
    QString text;
    if (band < 0) {
        text = m_vfoHz ? tr("The VFO is outside the amateur bands.") : tr("Connect to the K4, or choose a band.");
    } else if (busy.empty()) {
        text = tr("%1 m was not listened to in this time.").arg(kBands[band].name);
    } else {
        const auto most = std::max_element(busy.begin(), busy.end(), [](auto &a, auto &b) { return a.second < b.second; });
        const auto percent = [](double b) { return QString::number(100 * b, 'f', b < .1 ? 1 : 0) + '%'; };
        text = tr("%1 m: ").arg(kBands[band].name);
        if (busy.rbegin()->first >= now - 1) text += tr("%1 in use now, ").arg(percent(busy.rbegin()->second));
        text += tr("busiest at %1 UTC with %2").arg(clock(most->first), percent(most->second));
    }
    m_info->setText(text);
    m_info->setToolTip(text + '\n' + tr("Of what the K4 sent of the band, how much had a signal on it."));
}
