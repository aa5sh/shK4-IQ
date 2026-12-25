#include "ui/ClearPanel.h"
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>

namespace {
enum Column { Frequency, Quiet, Room, Columns };
}

ClearPanel::ClearPanel(QWidget *parent) : QDockWidget(tr("Find clear"), parent)
{
    setObjectName("clear");
    m_here = new QLabel;
    m_here->setObjectName("clearHere");
    m_here->setWordWrap(true);
    m_best = new QLabel;
    m_best->setObjectName("clearBest");
    m_best->setWordWrap(true);
    m_tune = new QPushButton(tr("Tune to it"));
    m_tune->setToolTip(tr("Put the chosen VFO on the first frequency of the list. It does not transmit."));
    m_table = new QTableWidget(0, Columns);
    m_table->setObjectName("clearTable");
    m_table->setHorizontalHeaderLabels({tr("kHz"), tr("Quiet for"), tr("Room beside it")});
    m_table->setToolTip(tr("The best first. Double-click one to tune to it.\n"
                           "Room: how far it is to the nearest signal beside yours."));
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setShowGrid(false);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(22);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    auto *note = new QLabel(tr("It knows only what your antenna hears. Listen, and ask whether the frequency is in use before you call. "
                               "The phone and CW limits are those of the US Extra class."));
    note->setWordWrap(true);
    note->setStyleSheet("color:#93a5c1");

    struct Body : QWidget { QSize sizeHint() const override { return {340, 300}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    column->addWidget(m_here);
    auto *row = new QHBoxLayout;
    row->addWidget(m_best, 1);
    row->addWidget(m_tune);
    column->addLayout(row);
    column->addWidget(m_table, 1);
    column->addWidget(note);
    setWidget(body);
    body->setMinimumWidth(290);
    connect(m_tune, &QPushButton::clicked, this, [this] { if (!m_spots.empty()) emit tuneRequested(m_spots.front().hz); });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int r) {
        if (r >= 0 && r < int(m_spots.size())) emit tuneRequested(m_spots[size_t(r)].hz);
    });
}

void ClearPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

QString ClearPanel::duration(int s) { return s < 90 ? tr("%1 s").arg(s) : tr("%1 min").arg(s / 60); }

void ClearPanel::show(const QString &here, const std::vector<ClearSpot> &spots, qint64 vfoHz)
{
    m_spots = spots;
    m_here->setText(here);
    const auto khz = [](qint64 hz) { return QString::number(double(hz) / 1000, 'f', 1); };
    m_best->setText(spots.empty() ? QString() : tr("Best: %1 kHz, quiet for %2").arg(khz(spots.front().hz), duration(spots.front().quietSeconds)));
    m_tune->setEnabled(!spots.empty() && spots.front().hz != vfoHz);
    m_table->setRowCount(int(spots.size()));
    for (int r = 0; r < int(spots.size()); ++r) {
        const ClearSpot &s = spots[size_t(r)];
        const QString room = s.roomHz >= 5000 ? tr("over 5 kHz") : s.roomHz >= 1000 ? tr("%1 kHz").arg(double(s.roomHz) / 1000, 0, 'f', 1)
                                                                                   : tr("%1 Hz").arg(s.roomHz);
        const QString cell[Columns] = {khz(s.hz), duration(s.quietSeconds), room};
        for (int c = 0; c < Columns; ++c) {
            QTableWidgetItem *i = m_table->item(r, c);
            if (!i) {
                m_table->setItem(r, c, i = new QTableWidgetItem);
                i->setTextAlignment(Qt::AlignCenter);
            }
            i->setText(cell[c]);
        }
    }
}
