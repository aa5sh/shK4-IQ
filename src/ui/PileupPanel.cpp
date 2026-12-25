#include "ui/PileupPanel.h"
#include <QCloseEvent>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>

namespace {
enum Column { Call, Offset, Frequency, Where, When, Columns };

QString offsetText(qint64 hz)
{
    const QString khz = QString::number(double(std::abs(hz)) / 1000, 'f', 2);
    return hz < 0 ? PileupPanel::tr("down %1").arg(khz) : PileupPanel::tr("up %1").arg(khz);
}
}

PileupPanel::PileupPanel(QWidget *parent) : QDockWidget(tr("Pileup"), parent)
{
    setObjectName("pileup");
    m_about = new QLabel;
    m_about->setObjectName("pileupAbout");
    m_about->setWordWrap(true);
    m_advice = new QLabel;
    m_advice->setObjectName("pileupAdvice");
    m_advice->setWordWrap(true);
    m_call = new QPushButton(tr("Set VFO B there"));
    m_call->setToolTip(tr("Tune VFO B to that frequency, in the mode of VFO A, and turn on split.\nIt does not transmit."));
    auto *over = new QPushButton(tr("Start over"));
    over->setToolTip(tr("Forget whom it has worked so far"));
    m_table = new QTableWidget(0, Columns);
    m_table->setHorizontalHeaderLabels({tr("Worked"), tr("Offset"), tr("kHz"), tr("Where"), tr("When")});
    m_table->setToolTip(tr("Whom the station gave a report, the latest first.\n"
                           "~ : the frequency is that of the only caller heard sending a report just then."));
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(20);
    const int widths[] = {90, 84, 78, 110, 54};
    for (int i = 0; i < Columns; ++i) m_table->setColumnWidth(i, widths[i]);
    m_table->horizontalHeader()->setSectionResizeMode(Where, QHeaderView::Stretch);

    struct Body : QWidget { QSize sizeHint() const override { return {560, 260}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    column->addWidget(m_about);
    column->addWidget(m_advice);
    auto *row = new QHBoxLayout;
    row->addWidget(m_call);
    row->addStretch();
    row->addWidget(over);
    column->addLayout(row);
    column->addWidget(m_table, 1);
    setWidget(body);
    body->setMinimumWidth(290);
    connect(over, &QPushButton::clicked, this, &PileupPanel::resetRequested);
    connect(m_call, &QPushButton::clicked, this, [this] { emit callRequested(m_hz); });
}

void PileupPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void PileupPanel::show(const PileupTracker &t, const QString &hint, const QString &ownCall, bool canTune, qint64 txHz,
                       const std::function<QString(const QString &)> &countryOf)
{
    const auto &worked = t.worked();
    const QString who = t.dxCall().isEmpty() ? tr("The station on VFO A") : t.dxCall();
    m_hz = t.suggestedHz();
    m_call->setEnabled(canTune && m_hz && std::abs(txHz - m_hz) > 5);
    if (!hint.isEmpty()) m_about->setText(hint);
    else if (!t.dxHz()) m_about->setText(tr("No Morse read on VFO A yet."));
    else if (worked.empty()) m_about->setText(tr("%1: waiting for it to give someone a report.").arg(who));
    else if (!ownCall.isEmpty() && worked.back().call == ownCall) m_about->setText(tr("%1 answered you!").arg(who));
    else {
        QString how;
        switch (t.pattern()) {
        case PileupTracker::Pattern::Unknown: how = tr("too few so far to see how it listens"); break;
        case PileupTracker::Pattern::Stays: how = tr("it stays on one frequency"); break;
        case PileupTracker::Pattern::Steps:
            how = t.stepHz() > 0 ? tr("it moves up about %1 Hz each time").arg(t.stepHz()) : tr("it moves down about %1 Hz each time").arg(-t.stepHz());
            break;
        case PileupTracker::Pattern::Around: how = tr("it listens here and there"); break;
        }
        m_about->setText(tr("%1: %2.").arg(who, how));
    }
    m_advice->setVisible(m_hz);
    if (m_hz) m_advice->setText(tr("Call on %1 kHz, %2").arg(double(m_hz) / 1000, 0, 'f', 2).arg(offsetText(m_hz - t.dxHz())));

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const int rows = int(std::min<size_t>(worked.size(), 50));
    m_table->setRowCount(rows);
    for (int row = 0; row < rows; ++row) {
        const PileupTracker::Worked &w = worked[worked.size() - 1 - size_t(row)];
        const bool own = !ownCall.isEmpty() && w.call == ownCall;
        const qint64 hz = own ? txHz : w.hz, age = std::max<qint64>(0, now - w.ms) / 1000;
        const QString cell[Columns] = {
            w.call.isEmpty() ? tr("?") : w.call, hz ? (w.guess ? "~ " : "") + offsetText(hz - t.dxHz()) : tr("not heard"),
            hz ? QString::number(double(hz) / 1000, 'f', 2) : QString(), w.call.isEmpty() ? QString() : countryOf(w.call),
            age < 5 ? tr("now") : age < 90 ? tr("%1 s").arg(age) : tr("%1 min").arg((age + 30) / 60)};
        for (int c = 0; c < Columns; ++c) {
            QTableWidgetItem *i = m_table->item(row, c);
            if (!i) {
                m_table->setItem(row, c, i = new QTableWidgetItem);
                i->setTextAlignment(Qt::AlignVCenter | (c == Call || c == Where ? Qt::AlignLeft : Qt::AlignRight));
            }
            i->setText(cell[c]);
            i->setForeground(own ? QColor(255, 201, 77) : hz ? QColor(225, 233, 243) : QColor(150, 162, 178));
        }
    }
}
