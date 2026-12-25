#include "ui/MemoryPanel.h"
#include "net/CatClient.h"
#include <QCloseEvent>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTableWidget>
#include "ui/FlowLayout.h"

namespace {
enum Column { Name, Frequency, Mode, Filter, Columns };
}

MemoryPanel::MemoryPanel(QWidget *parent) : QDockWidget(tr("Memories"), parent)
{
    setObjectName("memories");
    m_table = new QTableWidget(0, Columns);
    m_table->setObjectName("memoryTable");
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("kHz"), tr("Mode"), tr("Filter")});
    m_table->setToolTip(tr("Double-click one to tune the chosen VFO to it, with its mode and filter."));
    m_table->setEditTriggers(QAbstractItemView::EditKeyPressed);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(22);
    const int widths[] = {120, 84, 58, 70};
    for (int i = 0; i < Columns; ++i) m_table->setColumnWidth(i, widths[i]);
    m_table->horizontalHeader()->setSectionResizeMode(Name, QHeaderView::Stretch);
    m_empty = new QLabel(tr("Tune to a frequency worth coming back to and press Store."));
    m_empty->setWordWrap(true);
    auto *store = new QPushButton(tr("Store"));
    store->setToolTip(tr("Remember the frequency, mode and filter of the chosen VFO"));
    m_tune = new QPushButton(tr("Recall"));
    m_tune->setToolTip(tr("Tune the chosen VFO to it, with its mode and filter. It does not transmit."));
    m_rename = new QPushButton(tr("Rename"));
    m_remove = new QPushButton(tr("Remove"));
    m_undo = new QPushButton(tr("Undo"));
    m_undo->setToolTip(tr("Put back the one just removed"));
    m_undo->hide();

    struct Body : QWidget { QSize sizeHint() const override { return {380, 300}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *buttons = new QWidget;
    auto *row = new FlowLayout(buttons, 6);
    for (QWidget *b : {store, m_tune, m_rename, m_remove, m_undo}) row->add(b);
    column->addWidget(buttons);
    column->addWidget(m_empty);
    column->addWidget(m_table, 1);
    setWidget(body);
    body->setMinimumWidth(290);

    connect(store, &QPushButton::clicked, this, &MemoryPanel::storeRequested);
    const auto recall = [this](int r) { if (r >= 0 && r < m_list.size()) emit recalled(m_list[r]); };
    connect(m_tune, &QPushButton::clicked, this, [this, recall] { recall(m_table->currentRow()); });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, recall);
    connect(m_rename, &QPushButton::clicked, this, [this] {
        if (auto *i = m_table->item(m_table->currentRow(), Name)) m_table->editItem(i);
    });
    connect(m_remove, &QPushButton::clicked, this, &MemoryPanel::remove);
    connect(m_undo, &QPushButton::clicked, this, &MemoryPanel::undo);
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *i) {
        if (i->column() != Name || i->row() >= m_list.size()) return;
        m_list[i->row()].name = i->text().trimmed();
        emit changed();
    });
    fill(-1);
}

void MemoryPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

int MemoryPanel::insert(const Memory &m)
{
    const auto at = std::upper_bound(m_list.begin(), m_list.end(), m, [](const Memory &a, const Memory &b) { return a.hz < b.hz; });
    const int row = int(at - m_list.begin());
    m_list.insert(at, m);
    return row;
}

bool MemoryPanel::store(const Memory &m, bool nameIt)
{
    int row = 0;
    while (row < m_list.size() && !(m_list[row].hz == m.hz && m_list[row].mode == m.mode)) ++row;
    const bool fresh = row == m_list.size();
    if (fresh) {
        row = insert(m);
    } else {
        m_list[row].widthHz = m.widthHz;
        m_list[row].pitchHz = m.pitchHz;
    }
    fill(row);
    emit changed();
    if (fresh && nameIt) m_table->editItem(m_table->item(row, Name));
    return fresh;
}

void MemoryPanel::remove()
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_list.size()) return;
    m_removed = m_list.takeAt(row);
    fill(std::min(row, int(m_list.size()) - 1));
    emit changed();
}

void MemoryPanel::undo()
{
    if (!m_removed) return;
    const Memory m = *m_removed;
    m_removed.reset();
    fill(insert(m));
    emit changed();
}

void MemoryPanel::fill(int row)
{
    const QSignalBlocker quiet(m_table);
    m_table->setRowCount(int(m_list.size()));
    for (int r = 0; r < m_list.size(); ++r) {
        const Memory &m = m_list[r];
        const QString cell[Columns] = {m.name, QString::number(double(m.hz) / 1000, 'f', 2), m.mode ? RadioState::modeName(m.mode) : QString(),
                                       m.widthHz ? tr("%1 Hz").arg(m.widthHz) : QString()};
        for (int c = 0; c < Columns; ++c) {
            auto *i = new QTableWidgetItem(cell[c]);
            i->setTextAlignment(Qt::AlignVCenter | (c == Name ? Qt::AlignLeft : Qt::AlignRight));
            if (c != Name) i->setFlags(i->flags() & ~Qt::ItemIsEditable);
            m_table->setItem(r, c, i);
        }
    }
    if (row >= 0) m_table->setCurrentCell(row, Name);
    m_empty->setVisible(m_list.isEmpty());
    for (auto *b : {m_tune, m_rename, m_remove}) b->setEnabled(!m_list.isEmpty());
    m_undo->setVisible(m_removed.has_value());
}

void MemoryPanel::load(QSettings &s)
{
    m_list.clear();
    const int n = s.beginReadArray("memories");
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        const Memory m{s.value("hz").toLongLong(), s.value("mode").toInt(), s.value("width").toInt(), s.value("pitch").toInt(), s.value("name").toString()};
        if (m.hz > 0) insert(m);
    }
    s.endArray();
    fill(m_list.isEmpty() ? -1 : 0);
}

void MemoryPanel::save(QSettings &s) const
{
    s.remove("memories");                       // or the ones no longer there would stay in the file
    s.beginWriteArray("memories", int(m_list.size()));
    for (int i = 0; i < m_list.size(); ++i) {
        const Memory &m = m_list[i];
        s.setArrayIndex(i);
        s.setValue("hz", m.hz);
        s.setValue("mode", m.mode);
        s.setValue("width", m.widthHz);
        s.setValue("pitch", m.pitchHz);
        s.setValue("name", m.name);
    }
    s.endArray();
}
