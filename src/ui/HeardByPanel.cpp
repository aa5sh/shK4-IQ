#include "ui/HeardByPanel.h"
#include "net/Bands.h"
#include "net/SpotCenter.h"
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <set>

namespace {
enum Column { Spotter, Where, Frequency, Mode, Level, Speed, Heard, Columns };
QString bandName(int band) { return band < 0 ? HeardByPanel::tr("other") : HeardByPanel::tr("%1 m").arg(kBands[band].name); }
}

HeardByPanel::HeardByPanel(SpotCenter *center, QWidget *parent) : QDockWidget(tr("Heard by"), parent), m_center(center)
{
    setObjectName("heardBy");
    m_band = new QComboBox;
    m_band->addItem(tr("All bands"), -2);
    m_band->setToolTip(tr("Compare reports from one band"));
    auto *over = new QPushButton(tr("Start over"));
    over->setToolTip(tr("Empty the list, for example after changing antennas, to compare what comes in from now on"));
    m_best = new QLabel;
    m_best->setObjectName("bestReports");
    m_best->setWordWrap(true);
    m_best->setTextFormat(Qt::RichText);
    m_table = new QTableWidget(0, Columns);
    m_table->setHorizontalHeaderLabels({tr("Station"), tr("Where"), tr("kHz"), tr("Mode"), tr("dB"), tr("WPM"), tr("Heard")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(20);
    const int widths[] = {84, 130, 72, 48, 42, 46, 54};
    for (int i = 0; i < Columns; ++i) m_table->setColumnWidth(i, widths[i]);
    m_table->horizontalHeader()->setSectionResizeMode(Where, QHeaderView::Stretch);

    struct Body : QWidget { QSize sizeHint() const override { return {560, 260}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QHBoxLayout;
    row->addWidget(m_band);
    row->addStretch();
    row->addWidget(over);
    column->addLayout(row);
    column->addWidget(m_best);
    column->addWidget(m_table, 1);
    setWidget(body);
    body->setMinimumWidth(290);

    connect(over, &QPushButton::clicked, center, &SpotCenter::clearReports);
    connect(m_band, &QComboBox::activated, this, &HeardByPanel::refresh);
    connect(center, &SpotCenter::reportsChanged, this, &HeardByPanel::refresh);
    connect(center, &SpotCenter::statusChanged, this, &HeardByPanel::refresh);
    m_timer.setInterval(5000);              // for the ages
    connect(&m_timer, &QTimer::timeout, this, &HeardByPanel::refresh);
    connect(&m_timer, &QTimer::timeout, this, &HeardByPanel::aged);
    m_timer.start();
}

void HeardByPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void HeardByPanel::showEvent(QShowEvent *e)
{
    QDockWidget::showEvent(e);
    refresh();
}

QString HeardByPanel::hint() const
{
    const SpotSettings &s = m_center->settings();
    if (s.login.isEmpty()) return tr("Enter your callsign under Spots… and tick PSK Reporter or a Reverse Beacon source there.");
    for (const ClusterNode &n : s.nodes)
        if (n.on && n.address.contains("reversebeacon"))
            return tr("Nobody has reported %1 in the last hour. Call CQ and send your callsign twice; reports take a few seconds. %2: %3.")
                .arg(m_center->ownCall().toHtmlEscaped(), n.name.toHtmlEscaped(), m_center->nodeStatus(n.name).toHtmlEscaped());
    if (s.pskReporter)
        return tr("Nobody has reported %1 in the last hour. PSK Reporter has FT8, FT4, PSK31 and more, and is asked every 5 minutes. %2.")
            .arg(m_center->ownCall().toHtmlEscaped(), m_center->pskReporter().askStatus().toHtmlEscaped());
    return tr("Tick PSK Reporter or a Reverse Beacon source under Spots… to see who hears you.");
}

void HeardByPanel::refresh()
{
    if (isHidden()) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<OwnReport> reports = m_center->ownReports();
    std::set<int> bands;
    for (const OwnReport &r : reports) bands.insert(r.band);
    const int band = m_band->currentData().toInt();
    if (band != -2) bands.insert(band);     // stays chosen while nobody reports it
    std::set<int> listed;
    for (int i = 1; i < m_band->count(); ++i) listed.insert(m_band->itemData(i).toInt());
    if (listed != bands) {                  // else left alone: it may be open
        m_band->clear();
        m_band->addItem(tr("All bands"), -2);
        for (int b : bands) m_band->addItem(bandName(b), b);
        m_band->setCurrentIndex(std::max(0, m_band->findData(band)));
    }
    if (band != -2) reports.removeIf([band](const OwnReport &r) { return r.band != band; });

    if (reports.isEmpty()) {
        m_best->setText(hint());
    } else {
        QStringList l;
        for (const OwnReport &r : OwnReports::best(reports))
            l += tr("<b>%1</b> %2 dB %3").arg(SpotFilter::kContinents[r.continent]).arg(*r.snrDb).arg(r.spotter.toHtmlEscaped());
        m_best->setText(l.isEmpty() ? QString() : tr("Best: %1").arg(l.join(" &nbsp;·&nbsp; ")));
    }
    m_table->setRowCount(int(reports.size()));
    for (int row = 0; row < reports.size(); ++row) {
        const OwnReport &r = reports[row];
        const qint64 age = std::max<qint64>(0, now - r.heardMs) / 1000;
        const QString cell[Columns] = {
            r.spotter, m_center->log().countryOf(r.spotter.section('-', 0, 0)), QString::number(double(r.hz) / 1000, 'f', 1), r.mode,
            r.snrDb ? QString::number(*r.snrDb) : QString(), r.wpm ? QString::number(r.wpm) : QString(),
            age < 5 ? tr("now") : age < 90 ? tr("%1 s").arg(age) : tr("%1 min").arg((age + 30) / 60)};
        for (int c = 0; c < Columns; ++c) {
            QTableWidgetItem *i = m_table->item(row, c);
            if (!i) {
                m_table->setItem(row, c, i = new QTableWidgetItem);
                i->setTextAlignment(Qt::AlignVCenter | (c == Spotter || c == Where || c == Mode ? Qt::AlignLeft : Qt::AlignRight));
            }
            i->setText(cell[c]);
            i->setToolTip(r.comment);
            i->setForeground(age < 120 ? QColor(225, 233, 243) : QColor(150, 162, 178));
        }
    }
}
