#include "ui/MapPanel.h"
#include "net/Bands.h"
#include "net/SpotCenter.h"
#include "ui/FlowLayout.h"
#include "ui/WorldMap.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QSettings>
#include <QVBoxLayout>

namespace { enum { AllBands = -2, VfoBand = -1 }; }

MapPanel::MapPanel(SpotCenter *center, QWidget *parent) : QDockWidget(tr("Spot map"), parent), m_center(center)
{
    setObjectName("map");
    m_band = new QComboBox;
    m_band->setObjectName("mapBand");
    m_band->addItem(tr("All bands"), AllBands);
    m_band->addItem(tr("Band of the VFO"), VfoBand);
    for (int b = 0; b < kBandCount; ++b) m_band->addItem(tr("%1 m").arg(kBands[b].name), b);
    m_spots = new QCheckBox(tr("Spots"));
    m_spots->setToolTip(tr("Stations spotted by the sources under Spots…, as far as its filter lets them through"));
    m_heard = new QCheckBox(tr("Who hears me"));
    m_heard->setToolTip(tr("Stations that reported your callsign in the last hour, with the path to each"));
    for (auto *c : {m_spots, m_heard}) c->setChecked(true);
    m_locator = new QLineEdit;
    m_locator->setObjectName("mapLocator");
    m_locator->setMaxLength(6);
    m_locator->setFixedWidth(86);
    m_locator->setPlaceholderText(tr("Locator"));
    m_locator->setToolTip(tr("Your grid locator, such as FN31 or FN31pr, for paths, distances and beam headings.\n"
                             "Without it your place is guessed from your callsign."));
    m_info = new QLabel;
    m_info->setObjectName("mapInfo");
    m_info->setWordWrap(true);
    m_map = new WorldMap;

    struct Body : QWidget { QSize sizeHint() const override { return {720, 330}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QWidget;
    auto *flow = new FlowLayout(row, 12);
    for (QWidget *w : std::initializer_list<QWidget *>{m_band, m_spots, m_heard, m_locator}) flow->add(w);
    column->addWidget(row);
    column->addWidget(m_info);
    column->addWidget(m_map, 1);
    setWidget(body);
    body->setMinimumWidth(290);

    connect(m_band, &QComboBox::currentIndexChanged, this, &MapPanel::refresh);
    for (auto *c : {m_spots, m_heard}) connect(c, &QCheckBox::toggled, this, &MapPanel::refresh);
    connect(m_locator, &QLineEdit::textChanged, this, [this](const QString &t) {
        m_locator->setStyleSheet(t.isEmpty() || geo::fromLocator(t) ? QString() : "color:#ff6b6b");
        refresh();
    });
    connect(m_locator, &QLineEdit::editingFinished, this, [this] { emit locatorChanged(m_locator->text());
    });
    connect(m_map, &WorldMap::tuneRequested, this, &MapPanel::tuneRequested);
    connect(center, &SpotCenter::reportsChanged, this, &MapPanel::refresh);
    m_timer.setInterval(5000);
    connect(&m_timer, &QTimer::timeout, this, &MapPanel::refresh);
    m_timer.start();
}

void MapPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void MapPanel::showEvent(QShowEvent *e)
{
    QDockWidget::showEvent(e);
    m_places.clear();                       // the country file may be newer
    refresh();
}

void MapPanel::setVfo(qint64 hz)
{
    const bool other = bandOf(hz) != bandOf(m_vfoHz);
    m_vfoHz = hz;
    if (other && m_band->currentData().toInt() == VfoBand) refresh();
}

std::optional<GeoPoint> MapPanel::home() const
{
    if (const auto p = geo::fromLocator(m_locator->text())) return p;
    return m_center->log().whereIs(m_center->settings().login);
}

std::optional<GeoPoint> MapPanel::placeOf(const QString &call)
{
    if (m_places.size() > 5000) m_places.clear();
    const auto i = m_places.constFind(call);
    return i != m_places.constEnd() ? *i : *m_places.insert(call, m_center->log().whereIs(call));
}

void MapPanel::refresh()
{
    if (isHidden()) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const int chosen = m_band->currentData().toInt(), band = chosen == VfoBand ? bandOf(m_vfoHz) : chosen;
    const auto from = home();
    const QLocale plain(QLocale::English);
    const auto describe = [&](const QString &call, qint64 hz, GeoPoint at, const QString &rest, qint64 heardMs) {
        QString t = tr("%1, %2\n%3 kHz, %4").arg(call, m_center->log().countryOf(call.section('-', 0, 0)), QString::number(double(hz) / 1000, 'f', 1), rest);
        const qint64 age = std::max<qint64>(0, now - heardMs) / 60000;
        t += '\n' + (age < 1 ? tr("just now") : tr("%1 min ago").arg(age));
        if (from) {
            const double km = geo::distanceKm(*from, at);
            t += tr("\nabout %1 mi (%2 km), beam %3°").arg(plain.toString(qRound(km / 1.609344)), plain.toString(qRound(km))).arg(qRound(geo::bearing(*from, at)) % 360);
        }
        return t;
    };
    QList<MapMark> marks;
    int spots = 0, hear = 0, nowhere = 0;
    if (m_spots->isChecked())
        for (const ClusterSpot &s : m_center->recent()) {
            const int b = bandOf(s.hz);
            if (band != AllBands && b != band) continue;
            const auto at = placeOf(s.call);
            if (!at) { ++nowhere; continue; }
            const SpotMode mode = SpotFilter::modeOf(s);
            const Need need = m_center->need(s.call, s.hz, mode);
            QString rest = s.pota ? tr("on pota.app") : tr("spotted by %1").arg(s.spotter);
            if (!s.comment.isEmpty()) rest += '\n' + s.comment.trimmed();
            if (need) rest += '\n' + need.text(s.hz, mode);
            marks << MapMark{*at, b, s.hz, false, bool(need), s.call, describe(s.call, s.hz, *at, rest, s.heardMs)};
            ++spots;
        }
    QString farthest;
    double most = 0;
    if (m_heard->isChecked())
        for (const OwnReport &r : m_center->ownReports()) {
            if (band != AllBands && r.band != band) continue;
            const auto given = geo::fromLocator(r.locator);
            const auto at = given ? given : placeOf(r.spotter);
            if (!at) { ++nowhere; continue; }
            const QString rest = r.snrDb ? tr("hears you with %1 dB").arg(*r.snrDb) : tr("hears you");
            marks << MapMark{*at, r.band, 0, true, false, r.spotter, describe(r.spotter, r.hz, *at, rest, r.heardMs)};
            ++hear;
            if (const double km = from ? geo::distanceKm(*from, *at) : 0; km > most) most = km, farthest = r.spotter;
        }
    m_map->show(marks, from, now);

    const SpotSettings &s = m_center->settings();
    const bool sources = s.pota || s.pskReporter || std::any_of(s.nodes.begin(), s.nodes.end(), [](const ClusterNode &n) { return n.on; });
    QString text;
    if (band == VfoBand) text = tr("The VFO is outside the amateur bands.");
    else if (!sources && marks.isEmpty()) text = tr("Turn on a DX cluster, the Reverse Beacon Network, PSK Reporter or pota.app under Spots… to fill the map.");
    else {
        QStringList l;
        if (m_spots->isChecked()) l << (spots == 1 ? tr("1 spot") : tr("%1 spots").arg(spots));
        if (m_heard->isChecked()) l << (hear == 1 ? tr("1 station hears you") : tr("%1 stations hear you").arg(hear));
        text = l.join(", ");
        if (!farthest.isEmpty()) text += tr(", the farthest %1 at %2 mi (%3 km)").arg(farthest, plain.toString(qRound(most / 1.609344)), plain.toString(qRound(most)));
        if (nowhere) text += tr("; %1 not placed").arg(nowhere);
    }
    m_info->setText(text);
}

void MapPanel::load(QSettings &s)
{
    m_locator->setText(s.value("map/locator").toString());
    emit locatorChanged(m_locator->text());
    m_band->setCurrentIndex(std::max(0, m_band->findData(s.value("map/band", int(AllBands)))));
    m_spots->setChecked(s.value("map/spots", true).toBool());
    m_heard->setChecked(s.value("map/heard", true).toBool());
}

void MapPanel::save(QSettings &s) const
{
    s.setValue("map/locator", m_locator->text());
    s.setValue("map/band", m_band->currentData());
    s.setValue("map/spots", m_spots->isChecked());
    s.setValue("map/heard", m_heard->isChecked());
}
