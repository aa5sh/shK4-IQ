#include "ui/SkimmerPanel.h"
#include "ui/FlowLayout.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>

namespace {
enum Column { Frequency, Call, New, Cq, Speed, Snr, Heard, Text, Columns };
constexpr int kHz = Qt::UserRole;
const QColor kNeeded(255, 120, 170);
}

SkimmerPanel::SkimmerPanel(QWidget *parent) : QDockWidget(tr("CW skimmer"), parent), m_skimmer(new CwSkimmer)
{
    setObjectName("skimmer");
    m_decoder = new QComboBox;
    if (CwDecoderFactory::deepCwAvailable()) m_decoder->addItem(tr("DeepCW (neural)"), "deepcw");
    m_decoder->addItem(tr("ggmorse (light)"), "ggmorse");
    m_decoder->setToolTip(tr("DeepCW copies weak signals far better. ggmorse uses much less of the processor."));
    m_limit = new QSpinBox;
    m_limit->setRange(1, 80);
    m_limit->setValue(24);
    m_limit->setPrefix(tr("Up to "));
    m_limit->setSuffix(tr(" signals"));
    m_limit->setToolTip(tr("Signals decoded at once, strongest first. Lower it if the computer gets busy."));
    m_segments = new QCheckBox(tr("CW segments only"));
    m_segments->setChecked(true);
    m_segments->setToolTip(tr("Skip the digital and voice parts of each band"));
    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_table = new QTableWidget(0, Columns);
    m_table->setHorizontalHeaderLabels({tr("kHz"), tr("Call"), tr("New"), tr("CQ"), tr("WPM"), tr("SNR"), tr("Heard"), tr("Text")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(false);
    m_table->setTextElideMode(Qt::ElideLeft);           // the newest text is at the end
    m_table->setAlternatingRowColors(true);
    m_table->setToolTip(tr("Click to listen (when not following the K4), double-click to tune.\n"
                           "Cyan calls are in the Super Check Partial list; amber ones only look like callsigns.\n"
                           "New: what a contact would add to your log, if you chose one under Spots…, Needed."));
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(20);
    m_table->horizontalHeader()->setStretchLastSection(true);
    const int widths[] = {72, 84, 56, 30, 42, 42, 50};
    for (int i = 0; i < Text; ++i) m_table->setColumnWidth(i, widths[i]);

    m_table->setColumnHidden(New, true);

    // Narrow enough for a small screen, but wider when there is room.
    struct Body : QWidget { QSize sizeHint() const override { return {470, 400}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QWidget;
    auto *controls = new FlowLayout(row, 8);
    for (QWidget *w : std::initializer_list<QWidget *>{m_decoder, m_limit, m_segments}) controls->add(w);
    column->addWidget(row);
    column->addWidget(m_status);
    column->addWidget(m_table, 1);
    setWidget(body);
    body->setMinimumWidth(290);

    m_skimmer->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_skimmer, &QObject::deleteLater);
    m_thread.setObjectName("skimmer");
    m_thread.start();
    connect(m_skimmer, &CwSkimmer::spotsChanged, this, [this](const QList<CwSpot> &s) { show(m_on ? s : QList<CwSpot>()); });
    connect(m_skimmer, &CwSkimmer::statusChanged, this, [this](const QString &s) { if (m_on) m_status->setText(s); });
    connect(m_decoder, &QComboBox::currentIndexChanged, this, &SkimmerPanel::apply);
    connect(m_limit, &QSpinBox::valueChanged, this, &SkimmerPanel::apply);
    connect(m_segments, &QCheckBox::toggled, this, &SkimmerPanel::apply);
    connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int) {
        emit listenRequested(m_table->item(row, Frequency)->data(kHz).toLongLong());
    });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        emit tuneRequested(m_table->item(row, Frequency)->data(kHz).toLongLong());
    });
    connect(&m_model, &CwModel::ready, this, [this](const QString &path) { m_modelPath = path; m_status->clear(); apply(); });
    connect(&m_model, &CwModel::progress, this,
            [this](int percent) { m_status->setText(tr("Downloading the DeepCW model (15 MB): %1%").arg(percent)); });
    connect(&m_model, &CwModel::failed, this,
            [this](const QString &why) { m_status->setText(tr("%1. ggmorse works without it.").arg(why)); });
}

SkimmerPanel::~SkimmerPanel()
{
    m_thread.quit();
    m_thread.wait();
}

void SkimmerPanel::load(const QSettings &s)
{
    m_decoder->setCurrentIndex(std::max(0, m_decoder->findData(s.value("skimmerDecoder"))));
    m_limit->setValue(s.value("skimmerLimit", 24).toInt());
    m_segments->setChecked(s.value("skimmerSegments", true).toBool());
}

void SkimmerPanel::save(QSettings &s) const
{
    s.setValue("skimmer", m_on);
    s.setValue("skimmerDecoder", m_decoder->currentData());
    s.setValue("skimmerLimit", m_limit->value());
    s.setValue("skimmerSegments", m_segments->isChecked());
}

void SkimmerPanel::setOn(bool on)
{
    if (on == m_on) return;
    m_on = on;
    if (!on) show({});
    apply();
}

void SkimmerPanel::apply()
{
    if (m_on && m_decoder->currentData() == "deepcw" && m_modelPath.isEmpty()) {
        m_model.ensure();                       // calls back here when it is ready, perhaps at once
        if (!m_modelPath.isEmpty()) return;
    }
    SkimmerSettings s;
    s.on = m_on;
    s.light = m_decoder->currentData() == "ggmorse";
    s.maxSignals = m_limit->value();
    s.cwSegmentsOnly = m_segments->isChecked();
    s.modelPath = m_modelPath;
    if (s.on) m_calls.ensure();
    QMetaObject::invokeMethod(m_skimmer, [k = m_skimmer, s] { k->configure(s); });
}

void SkimmerPanel::showNeeds(bool on)
{
    m_table->setColumnHidden(New, !on);
}

QColor SkimmerPanel::color(const CwSpot &s)
{
    if (s.call.isEmpty()) return {225, 233, 243};
    const QColor c = s.known ? QColor(90, 225, 255) : QColor(255, 190, 90);
    return s.active ? c : c.darker(165);
}

void SkimmerPanel::show(QList<CwSpot> spots)
{
    for (CwSpot &s : spots) s.known = m_calls.contains(s.call);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto *current = m_table->currentRow() >= 0 ? m_table->item(m_table->currentRow(), Frequency) : nullptr;
    const qint64 selected = current ? current->data(kHz).toLongLong() : 0;
    m_table->setRowCount(int(spots.size()));
    int keep = -1;
    for (int row = 0; row < spots.size(); ++row) {
        const CwSpot &p = spots[row];
        const qint64 age = (now - p.heardMs) / 1000;
        const QString cell[Columns] = {
            QString::number(double(p.hz) / 1000, 'f', 2), p.call, m_need && !m_table->isColumnHidden(New) ? m_need(p) : QString(), p.cq ? tr("CQ") : QString(),
            p.wpm ? QString::number(p.wpm) : QString(), QString::number(p.snrDb),
            age < 5 ? tr("now") : age < 90 ? tr("%1 s").arg(age) : tr("%1 min").arg((age + 30) / 60),
            p.text.right(90)};
        for (int c = 0; c < Columns; ++c) {
            QTableWidgetItem *i = m_table->item(row, c);
            if (!i) {
                m_table->setItem(row, c, i = new QTableWidgetItem);
                i->setTextAlignment(Qt::AlignVCenter | (c == Call || c == New || c == Cq || c == Text ? Qt::AlignLeft : Qt::AlignRight));
            }
            i->setText(cell[c]);
            i->setForeground(c == Call ? color(p) : c == New ? kNeeded : p.active ? QColor(225, 233, 243) : QColor(120, 132, 148));
            if (c == Call) {
                QFont f = m_table->font();
                f.setBold(p.known);
                i->setFont(f);
            }
        }
        m_table->item(row, Frequency)->setData(kHz, p.hz);
        if (selected && std::abs(p.hz - selected) <= 30) keep = row;
    }
    if (keep >= 0) m_table->setCurrentCell(keep, Frequency);
    else m_table->setCurrentItem(nullptr);
    emit spotsChanged(spots);
}
