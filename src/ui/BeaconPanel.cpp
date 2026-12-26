#include "ui/BeaconPanel.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QHeaderView>
#include <QLabel>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

namespace {
constexpr qint64 kFresh = 20 * 60000;           // a round of all five bands takes 16 minutes
}

BeaconPanel::BeaconPanel(QWidget *parent) : QDockWidget(tr("Beacons"), parent)
{
    using namespace beacons;
    setObjectName("beacons");
    m_now = new QLabel;
    m_now->setObjectName("beaconNow");
    m_now->setWordWrap(true);
    m_summary = new QLabel;
    m_summary->setObjectName("beaconSummary");
    m_summary->setWordWrap(true);
    m_step = new QCheckBox(tr("Step through the bands"));
    m_step->setObjectName("beaconStep");
    m_step->setToolTip(tr("Tunes the chosen VFO to each of the five beacon frequencies in turn, a little over three minutes each.\n"
                          "Turned off, it goes back to where the VFO was. It stops if you tune that VFO or transmit."));
    m_table = new QTableWidget(kCount, 1 + kBands);
    m_table->setObjectName("beaconTable");
    QStringList head{tr("Beacon")};
    for (const char *b : kBandNames) head << tr("%1 m").arg(b);
    m_table->setHorizontalHeaderLabels(head);
    m_table->setToolTip(tr("The least power heard. Each beacon sends its callsign and a dash with 100 W, then dashes with 10, 1 and 0.1 W.\n"
                           "– : listened to, but not heard. Double-click a band to tune to its beacons."));
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setShowGrid(false);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setMinimumSectionSize(18);
    m_table->verticalHeader()->setDefaultSectionSize(20);
    m_table->horizontalHeader()->setMinimumSectionSize(40);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int b = 0; b < kBands; ++b) m_table->setColumnWidth(1 + b, 52);
    for (int r = 0; r < kCount; ++r) {
        const Beacon &k = kBeacons[r];
        m_table->setItem(r, 0, new QTableWidgetItem(QStringLiteral("%1  %2").arg(k.call, tr(k.place))));
        for (int b = 0; b < kBands; ++b) {
            auto *i = new QTableWidgetItem;
            i->setTextAlignment(Qt::AlignCenter);
            m_table->setItem(r, 1 + b, i);
        }
    }
    auto *note = new QLabel(tr("Do not transmit on these frequencies. The computer's clock has to be right to a second. Some beacons are off "
                               "the air for a time: see <a href=\"https://www.ncdxf.org/beacon/\">ncdxf.org</a>."));
    note->setWordWrap(true);
    note->setOpenExternalLinks(true);
    note->setStyleSheet("color:#93a5c1");

    struct Body : QWidget { QSize sizeHint() const override { return {430, 520}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    column->addWidget(m_step);
    column->addWidget(m_now);
    column->addWidget(m_summary);
    column->addWidget(m_table, 1);
    column->addWidget(note);
    setWidget(body);
    body->setMinimumWidth(290);
    connect(m_step, &QCheckBox::clicked, this, &BeaconPanel::stepRequested);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int, int c) { if (c > 0) emit tuneRequested(kHz[c - 1]); });
}

void BeaconPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void BeaconPanel::setStepping(bool on) { m_step->setChecked(on); }

void BeaconPanel::add(const BeaconReport &r)
{
    Cell &c = m_cells[size_t(r.beacon)][size_t(r.band)];
    // Both receivers may have listened to the same one.
    if (c.last.utcMs != r.utcMs || (r.heard && (!c.last.heard || r.snr > c.last.snr))) c.last = r;
    if (c.last.heard) c.heard = c.last;
}

void BeaconPanel::refresh(const QList<int> &listening, qint64 nowMs)
{
    using namespace beacons;
    static const QString power[] = {tr("weak"), tr("100 W"), tr("10 W"), tr("1 W"), tr("0.1 W")};
    static const QColor strength[] = {{38, 74, 92}, {24, 92, 110}, {16, 118, 104}, {36, 142, 82}, {80, 168, 60}};
    QStringList now, heard;
    for (int b = 0; b < kBands; ++b) {
        const bool on = listening.contains(b);
        const int turn = sending(b, nowMs);
        if (on) now << tr("%1 m: %2, %3").arg(kBandNames[b], kBeacons[turn].call, tr(kBeacons[turn].place));
        QStringList regions;
        for (int r = 0; r < kCount; ++r) {
            const Cell &c = m_cells[size_t(r)][size_t(b)];
            const bool fresh = c.heard.utcMs && nowMs - c.heard.utcMs < kFresh, listened = c.last.utcMs && nowMs - c.last.utcMs < kFresh;
            QTableWidgetItem *i = m_table->item(r, 1 + b);
            i->setText(on && r == turn ? tr("now") : fresh ? power[c.heard.dashes] : listened ? tr("–") : QString());
            i->setBackground(fresh ? QBrush(strength[c.heard.dashes]) : QBrush());
            i->setForeground(fresh ? QBrush(Qt::white) : QBrush());
            QFont f = i->font();
            f.setBold(on && r == turn);
            i->setFont(f);
            i->setToolTip(c.heard.utcMs ? tr("Last heard at %1 UTC, %2 dB over the noise in 500 Hz")
                                              .arg(QDateTime::fromMSecsSinceEpoch(c.heard.utcMs, QTimeZone::UTC).toString("HH:mm:ss"))
                                              .arg(qRound(c.heard.snr)) : QString());
            if (fresh && !regions.contains(tr(kBeacons[r].region))) regions << tr(kBeacons[r].region);
        }
        if (!regions.isEmpty()) heard << tr("%1 m: %2").arg(kBandNames[b], regions.join(", "));
    }
    m_now->setText(now.isEmpty() ? tr("No beacon frequency is in the span. They are on 14.100, 18.110, 21.150, 24.930 and 28.200 MHz.")
                                 : tr("Sending now on ") + now.join("; "));
    m_summary->setText(heard.isEmpty() ? tr("None heard in the last 20 minutes.") : tr("Heard on ") + heard.join("; "));
}
