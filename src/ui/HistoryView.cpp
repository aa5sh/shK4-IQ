#include "ui/HistoryView.h"
#include <QButtonGroup>
#include <QDateTime>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {
using Summary = ConnectionHistory::Summary;
const QColor kGround("#101823"), kText("#b2c1d4"), kBright("#f0f5fb"), kGrid("#26344a");
const QColor kPing("#338ced"), kJitter("#e76624"), kLost("#eb6263"), kDry("#eb6263"), kPause("#6f8199");
const QColor kAverage("#9887ef"), kLongest("#d28e05"), kGood("#57d6b1"), kNeutral("#8a9bb1");
constexpr int kRanges[] = {5, 30, 120};

// 1, 2 or 5 times a power of ten, no less than v.
double roundUp(double v)
{
    const double unit = std::pow(10, std::floor(std::log10(v)));
    for (const double k : {1., 2., 5.}) if (v <= k * unit * 1.0001) return k * unit;
    return 10 * unit;
}

QString millis(double ms) { return ms < 0 ? QStringLiteral("—") : HistoryView::tr("%1 ms").arg(ms, 0, 'f', ms < 10 ? 1 : 0); }
QString micros(double us)
{
    return us < 0 ? QStringLiteral("—") : us < 1000 ? HistoryView::tr("%1 µs").arg(us, 0, 'f', 0) : millis(us / 1000);
}
QColor colorOf(ConnectionHistory::Kind kind)
{
    using K = ConnectionHistory::Kind;
    return ConnectionHistory::isTrouble(kind) ? kLost : kind == K::Disconnected ? kNeutral : kGood;
}
}

HistoryGraph::HistoryGraph(const ConnectionHistory &history, QWidget *parent) : QWidget(parent), m_history(history)
{
    setObjectName("historyGraph");
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void HistoryGraph::setMinutes(int minutes) { m_minutes = minutes; }

void HistoryGraph::refresh(qint64 now)
{
    // Steps begin at multiples of their length, so that the bars do not change as they move along.
    m_step = m_minutes <= 5 ? 2000 : m_minutes <= 30 ? 6000 : 20000;
    const int count = int(m_minutes * 60000 / m_step);
    m_from = (now / m_step + 1 - count) * m_step;
    m_steps = m_history.steps(m_from, m_step, count);
    m_events = m_history.events(m_from, m_from + count * m_step);
    update();
}

QRectF HistoryGraph::plot() const { return QRectF(rect()).adjusted(58, 6, -10, -20); }

void HistoryGraph::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), kGround);
    const QRectF area = plot();
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * .85);
    p.setFont(small);
    const QFontMetricsF metrics(small);
    const double title = metrics.height() + 4;
    const size_t n = m_steps.size();
    const auto x = [&](double step) { return area.left() + area.width() * step / double(std::max<size_t>(n, 1)); };
    const auto xOf = [&](qint64 ms) { return x(double(ms - m_from) / double(m_step)); };

    // Four rows, each with its own scale: 34, 18, 14 and 34 % of the height.
    double top = area.top();
    const auto row = [&](double share, const QString &name, std::initializer_list<std::pair<QString, QColor>> keys) {
        const double height = area.height() * share;
        const QRectF r(area.left(), top + title, area.width(), height - title - 5);
        top += height;
        p.setPen(kBright);
        double at = area.left();
        p.drawText(QPointF(at, r.top() - 5), name);
        at += metrics.horizontalAdvance(name) + 16;
        for (const auto &[text, color] : keys) {
            p.fillRect(QRectF(at, r.top() - metrics.ascent() / 2 - 5, 10, 3), color);
            p.setPen(kText);
            p.drawText(QPointF(at + 14, r.top() - 5), text);
            at += metrics.horizontalAdvance(text) + 30;
        }
        p.setPen(kGrid);
        p.drawLine(r.bottomLeft(), r.bottomRight());
        return r;
    };
    const auto scale = [&](const QRectF &r, double peak, const QString &text) {
        p.setPen(kGrid);
        p.drawLine(r.topLeft(), r.topRight());
        p.setPen(kText);
        p.drawText(QRectF(0, r.top() - 8, area.left() - 6, 16), Qt::AlignRight | Qt::AlignVCenter, text);
        p.drawText(QRectF(0, r.bottom() - 8, area.left() - 6, 16), Qt::AlignRight | Qt::AlignVCenter, "0");
        return [r, peak](double v) { return r.bottom() - r.height() * std::min(1., v / peak); };
    };
    // `value` is below zero where there is none. `joins` says whether the line goes on across that.
    const auto line = [&](auto y, auto value, auto joins, const QColor &color) {
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        bool open = false;
        QPointF alone;
        int points = 0;
        p.setBrush(Qt::NoBrush);
        const auto dot = [&] {
            if (points != 1) return;
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(alone, 1.5, 1.5);
            p.setBrush(Qt::NoBrush);
        };
        for (size_t i = 0; i < n; ++i) {
            const double v = value(m_steps[i]);
            if (v < 0) {
                if (open && !joins(m_steps[i])) { dot(); open = false; }
                continue;
            }
            const QPointF at(x(double(i) + .5), y(v));
            if (open) path.lineTo(at);
            else { path.moveTo(at); points = 0; }
            open = true;
            ++points;
            alone = at;
        }
        dot();
        p.setPen(QPen(color, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        p.setRenderHint(QPainter::Antialiasing, false);
    };

    double ping = 10, lost = 5, longest = 100;
    for (const Summary &s : m_steps) {
        ping = std::max({ping, double(s.pingMs), double(s.jitterMs)});
        lost = std::max(lost, double(s.lost));
        longest = std::max(longest, s.longestUs());
    }
    ping = roundUp(ping), lost = roundUp(lost), longest = roundUp(longest);

    const QRectF pings = row(.34, tr("CAT, worst in each step"), {{tr("Ping"), kPing}, {tr("Jitter"), kJitter}});
    const auto pingY = scale(pings, ping, millis(ping));
    // A reply on its way leaves a gap only once CAT is gone.
    const auto online = [](const Summary &s) { return s.samples && s.cat; };
    line(pingY, [](const Summary &s) { return double(s.jitterMs); }, online, kJitter);
    line(pingY, [](const Summary &s) { return double(s.pingMs); }, online, kPing);

    const QRectF drops = row(.18, tr("Lost I/Q frames"), {});
    const auto dropY = scale(drops, lost, QString::number(lost));
    const double wide = std::max(2., area.width() / double(std::max<size_t>(n, 1)) - 1);
    for (size_t i = 0; i < n; ++i)
        if (m_steps[i].lost) p.fillRect(QRectF(QPointF(x(double(i)), std::min(dropY(double(m_steps[i].lost)), drops.bottom() - 2)),
                                               QPointF(x(double(i)) + wide, drops.bottom())), kLost);

    const QRectF dry = row(.14, tr("Audio"), {{tr("Underrun"), kDry}, {tr("Pause: transmitting, paused or no I/Q"), kPause}});
    p.setRenderHint(QPainter::Antialiasing);
    for (const bool underruns : {false, true})          // these on top
        for (size_t i = 0; i < n; ++i) {
            if (!(underruns ? m_steps[i].underruns : m_steps[i].pauses)) continue;
            const double at = x(double(i) + .5), y = dry.bottom() - 1, h = underruns ? 10 : 6;
            p.setPen(Qt::NoPen);
            p.setBrush(underruns ? kDry : kPause);
            p.drawPolygon(QPolygonF{{at, y - h}, {at - h / 2, y}, {at + h / 2, y}});
        }
    p.setRenderHint(QPainter::Antialiasing, false);

    const QRectF work = row(.34, tr("Processing for each frame"), {{tr("Average"), kAverage}, {tr("Slowest"), kLongest}});
    const auto workY = scale(work, longest, micros(longest));
    const auto never = [](const Summary &) { return false; };
    line(workY, [](const Summary &s) { return s.longestUs(); }, never, kLongest);
    line(workY, [](const Summary &s) { return s.averageUs(); }, never, kAverage);

    for (const auto &e : m_events) {
        p.setPen(QPen(colorOf(e.kind), 1, ConnectionHistory::isTrouble(e.kind) ? Qt::SolidLine : Qt::DashLine));
        p.drawLine(QPointF(xOf(e.utcMs), area.top() + title), QPointF(xOf(e.utcMs), area.bottom() - 5));
    }
    if (std::none_of(m_steps.begin(), m_steps.end(), [](const Summary &s) { return s.samples > 0; }) && m_events.empty()) {
        p.setPen(kText);
        p.drawText(pings, Qt::AlignCenter, tr("Nothing measured in this time. Connect to the K4 to begin."));
    }

    // Local time, at whole minutes.
    const qint64 every = m_minutes <= 5 ? 60000 : m_minutes <= 30 ? 300000 : 1200000;
    p.setPen(kText);
    for (qint64 t = (m_from / every + 1) * every; t <= toMs(); t += every) {
        const QString text = QDateTime::fromMSecsSinceEpoch(t).toString("HH:mm");
        const double w = metrics.horizontalAdvance(text) + 4;
        p.drawText(QRectF(std::min(xOf(t) - w / 2, width() - w), area.bottom() + 2, w, 16), Qt::AlignCenter, text);
        p.fillRect(QRectF(xOf(t), area.bottom() - 4, 1, 4), kText);
    }

    if (!m_pointed || !n) return;
    const size_t i = std::min(size_t(*m_pointed * double(n)), n - 1);
    const Summary &s = m_steps[i];
    const qint64 start = m_from + qint64(i) * m_step;
    QStringList text{QDateTime::fromMSecsSinceEpoch(start).toString("HH:mm:ss")};
    if (s.samples) {
        text << tr("Ping %1, jitter %2").arg(millis(double(s.pingMs)), millis(double(s.jitterMs)))
             << tr("Lost %1 of %2 frames").arg(s.lost).arg(s.lost + s.frames)
             << tr("Underruns %1, pauses %2").arg(s.underruns).arg(s.pauses)
             << tr("Processing %1, slowest %2").arg(micros(s.averageUs()), micros(s.longestUs()));
    } else {
        text << tr("Not measured");
    }
    // Lines are thin: name what is near one.
    for (const auto &e : m_events)
        if (std::abs(xOf(e.utcMs) - x(double(i) + .5)) < 5)
            text << QDateTime::fromMSecsSinceEpoch(e.utcMs).toString("HH:mm:ss ") + ConnectionHistory::name(e.kind);
    double w = 0;
    for (const QString &t : text) w = std::max(w, metrics.horizontalAdvance(t));
    const double at = x(double(i) + .5);
    p.setPen(QColor(255, 255, 255, 110));
    p.drawLine(QPointF(at, area.top()), QPointF(at, area.bottom()));
    const QRectF box(at + 24 + w > width() ? at - 26 - w : at + 10, area.top() + title + 2, w + 16, double(text.size()) * metrics.height() + 10);
    p.setPen(QColor("#455973"));
    p.setBrush(QColor(26, 38, 53, 240));
    p.drawRoundedRect(box, 5, 5);
    p.setPen(kBright);
    p.drawText(box.adjusted(8, 5, -4, -5), Qt::AlignLeft | Qt::AlignTop, text.join('\n'));
}

void HistoryGraph::mouseMoveEvent(QMouseEvent *e)
{
    const double at = (e->position().x() - plot().left()) / plot().width();
    if (at >= 0 && at <= 1) m_pointed = at;
    else m_pointed.reset();
    update();
}

void HistoryGraph::leaveEvent(QEvent *)
{
    m_pointed.reset();
    update();
}

HistoryView::HistoryView(const ConnectionHistory &history, QWidget *parent) : QWidget(parent), m_history(history)
{
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(10);
    auto *row = new QHBoxLayout;
    m_ranges = new QButtonGroup(this);
    const QString names[] = {tr("5 min"), tr("30 min"), tr("2 h")};
    for (int i = 0; i < int(std::size(kRanges)); ++i) {
        auto *b = new QPushButton(names[i]);
        b->setObjectName(QStringLiteral("history%1").arg(kRanges[i]));
        b->setCheckable(true);
        b->setAutoDefault(false);
        m_ranges->addButton(b, kRanges[i]);
        row->addWidget(b);
    }
    connect(m_ranges, &QButtonGroup::idClicked, this, [this](int minutes) { setMinutes(minutes); emit minutesChanged(minutes); });
    row->addStretch();
    row->addWidget(new QLabel(tr("Point at the graph for the figures of a moment")));
    column->addLayout(row);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(24);
    grid->setVerticalSpacing(2);
    const auto figure = [&](const QString &name, const QString &id, const QString &tip) {
        const int k = int(m_figures.size());
        auto *label = new QLabel(name), *value = new QLabel;
        value->setObjectName(id);
        value->setProperty("value", true);
        label->setToolTip(tip);
        value->setToolTip(tip);
        grid->addWidget(label, k / 3 * 2, k % 3);
        grid->addWidget(value, k / 3 * 2 + 1, k % 3);
        grid->setColumnStretch(k % 3, 1);
        m_figures.append({name, value});
    };
    figure(tr("CAT ping, average / worst"), "historyPing", tr("Includes the radio’s response time, and any time this app was busy."));
    figure(tr("Worst jitter"), "historyJitter", tr("Smoothed change between replies."));
    figure(tr("Lost I/Q frames"), "historyLost", tr("Frames missing from the stream without the K4 announcing it."));
    figure(tr("Audio underruns / pauses"), "historyDry",
           tr("Underruns: the sound ran dry while I/Q was due. Pauses: it did because of transmitting, paused playback or no connection."));
    figure(tr("Processing, average / slowest"), "historyWork", tr("Of one frame on the I/Q thread, with spectrum and audio."));
    figure(tr("Connections lost"), "historyDrops", tr("I/Q stream / CAT"));
    column->addLayout(grid);

    m_graph = new HistoryGraph(history);
    column->addWidget(m_graph, 1);
    m_events = new QTreeWidget;
    m_events->setObjectName("historyEvents");
    m_events->setHeaderHidden(true);
    m_events->setColumnCount(2);
    m_events->setRootIsDecorated(false);
    m_events->setSelectionMode(QAbstractItemView::NoSelection);
    m_events->setFocusPolicy(Qt::NoFocus);
    m_events->setFixedHeight(84);
    m_events->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    column->addWidget(m_events);
    setMinutes(m_minutes);
}

void HistoryView::setMinutes(int minutes)
{
    m_minutes = std::find(std::begin(kRanges), std::end(kRanges), minutes) == std::end(kRanges) ? kRanges[0] : minutes;
    m_ranges->button(m_minutes)->setChecked(true);
    m_graph->setMinutes(m_minutes);
    refresh();
}

void HistoryView::refresh()
{
    m_graph->refresh(QDateTime::currentMSecsSinceEpoch());
    const Summary s = m_history.summary(m_graph->fromMs(), m_graph->toMs());
    const auto events = m_history.events(m_graph->fromMs(), m_graph->toMs());
    int lost = 0, catLost = 0;
    for (const auto &e : events) {
        lost += e.kind == ConnectionHistory::Kind::Lost;
        catLost += e.kind == ConnectionHistory::Kind::CatLost;
    }
    const QString text[] = {
        millis(s.averagePingMs()) + " / " + millis(double(s.pingMs)), millis(double(s.jitterMs)),
        s.lost ? tr("%1 (%2%)").arg(s.lost).arg(s.lostPercent(), 0, 'g', 2) : QStringLiteral("0"),
        QStringLiteral("%1 / %2").arg(s.underruns).arg(s.pauses), micros(s.averageUs()) + " / " + micros(s.longestUs()),
        tr("I/Q %1 · CAT %2").arg(lost).arg(catLost)};
    for (int i = 0; i < int(std::size(text)); ++i) m_figures[i].second->setText(text[i]);

    // Rebuilt only when it changed, as it may be scrolled.
    const qint64 newest = events.empty() ? 0 : events.back().utcMs, oldest = events.empty() ? 0 : events.front().utcMs;
    if (newest == m_newestEvent && oldest == m_oldestEvent && m_events->topLevelItemCount() == std::max(1, int(events.size()))) return;
    m_newestEvent = newest;
    m_oldestEvent = oldest;
    m_events->clear();
    for (auto e = events.rbegin(); e != events.rend(); ++e) {
        auto *item = new QTreeWidgetItem({QDateTime::fromMSecsSinceEpoch(e->utcMs).toString("HH:mm:ss"), ConnectionHistory::name(e->kind)});
        item->setForeground(1, colorOf(e->kind));
        m_events->addTopLevelItem(item);
    }
    if (events.empty()) m_events->addTopLevelItem(new QTreeWidgetItem({QString(), tr("No connects or disconnects in this time")}));
}

QString HistoryView::report() const
{
    QString out = "\n" + tr("History, last %1 minutes").arg(m_minutes) + "\n";
    for (const auto &[name, value] : m_figures) out += name + "\t" + value->text() + "\n";
    for (const auto &e : m_history.events(m_graph->fromMs(), m_graph->toMs()))
        out += QDateTime::fromMSecsSinceEpoch(e.utcMs).toUTC().toString(Qt::ISODate) + "\t" + ConnectionHistory::name(e.kind) + "\n";
    return out;
}

QByteArray HistoryView::csv() const { return m_history.csv(m_graph->fromMs(), m_graph->toMs()); }
