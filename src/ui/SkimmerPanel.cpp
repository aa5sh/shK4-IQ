#include "ui/SkimmerPanel.h"
#include "ui/FlowLayout.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <algorithm>

namespace {
enum Column { Frequency, Mode, Call, New, Cq, Speed, Snr, Heard, Text, Columns };
const QColor kNeeded(255, 120, 170);
}

SkimmerPanel::SkimmerPanel(QWidget *parent) : QDockWidget(tr("Skimmer"), parent), m_skimmer(new CwSkimmer), m_digital(new DigitalSkimmer)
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
    const auto check = [](const QString &text, bool on, const QString &tip) {
        auto *c = new QCheckBox(text);
        c->setChecked(on);
        c->setToolTip(tip);
        return c;
    };
    m_cw = check(tr("CW"), true, tr("Decode Morse"));
    m_rtty = check(tr("RTTY"), true, tr("Decode RTTY: 45.45 baud with 170 Hz shift, anywhere in the span"));
    m_ft8 = check(tr("FT8, FT4"), true, tr("Decode FT8 every 15 seconds and FT4 every 7.5. This computer's clock must be right within a second."));
    m_psk = check(tr("PSK31"), true, tr("Decode PSK31, also called BPSK31. With \"Usual places only\" around 14.070 and the like."));
    m_segments = check(tr("Usual places only"), true, tr("CW in the CW part of each band, and FT8, FT4 and PSK31 at their standard frequencies.\n"
                                                         "Without this the whole span is searched, which takes much more of the processor."));
    m_cqOnly = check(tr("List only CQ"), false, tr("Leave stations that are not calling CQ out of the list"));
    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_table = new QTableWidget(0, Columns);
    m_table->setHorizontalHeaderLabels({tr("kHz"), tr("Mode"), tr("Call"), tr("New"), tr("CQ"), tr("WPM"), tr("SNR"), tr("Heard"), tr("Text")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideLeft);           // the newest text is at the end
    m_table->setAlternatingRowColors(true);
    m_table->setToolTip(tr("Click to listen (when not following the K4), double-click to tune.\n"
                           "Cyan calls are in the Super Check Partial list, or came with a checksum as in FT8; amber ones only look like callsigns.\n"
                           "New: what a contact would add to your log, if you chose one under Spots…, Needed."));
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(20);
    m_table->horizontalHeader()->setStretchLastSection(true);
    const int widths[] = {78, 50, 84, 56, 36, 46, 42, 52};
    for (int i = 0; i < Text; ++i) m_table->setColumnWidth(i, widths[i]);

    m_table->setColumnHidden(New, true);

    // Narrow enough for a small screen, but wider when there is room.
    struct Body : QWidget { QSize sizeHint() const override { return {560, 400}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QWidget;
    auto *controls = new FlowLayout(row, 14);
    for (QWidget *w : std::initializer_list<QWidget *>{m_cw, m_rtty, m_ft8, m_psk, m_segments, m_cqOnly, m_decoder, m_limit}) controls->add(w);
    column->addWidget(row);
    column->addWidget(m_status);
    column->addWidget(m_table, 1);
    setWidget(body);
    body->setMinimumWidth(290);

    for (QObject *o : std::initializer_list<QObject *>{m_skimmer, m_digital}) {
        o->moveToThread(&m_thread);
        connect(&m_thread, &QThread::finished, o, &QObject::deleteLater);
    }
    m_thread.setObjectName("skimmer");
    m_thread.start();
    const auto heard = [this](int by) {
        return [this, by](const QList<SkimmerSpot> &spots) {
            if (!m_on || (spots.isEmpty() && m_heard[by].isEmpty())) return;
            m_heard[by] = spots;
            refresh();
        };
    };
    connect(m_skimmer, &CwSkimmer::spotsChanged, this, heard(0));
    connect(m_digital, &DigitalSkimmer::spotsChanged, this, heard(1));
    connect(m_skimmer, &CwSkimmer::statusChanged, this, [this](const QString &t) { m_state[0] = t; showStatus(); });
    connect(m_digital, &DigitalSkimmer::statusChanged, this, [this](const QString &t) { m_state[1] = t; showStatus(); });
    for (QCheckBox *c : {m_cw, m_rtty, m_ft8, m_psk}) connect(c, &QCheckBox::toggled, this, &SkimmerPanel::apply);
    connect(m_cqOnly, &QCheckBox::toggled, this, &SkimmerPanel::refresh);
    connect(m_decoder, &QComboBox::currentIndexChanged, this, &SkimmerPanel::apply);
    connect(m_limit, &QSpinBox::valueChanged, this, &SkimmerPanel::apply);
    connect(m_segments, &QCheckBox::toggled, this, &SkimmerPanel::apply);
    connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (row < m_listed.size()) emit listenRequested(m_listed[row]);
    });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (row < m_listed.size()) emit tuneRequested(m_listed[row]);
    });
    connect(&m_model, &CwModel::ready, this, [this](const QString &path) { m_modelPath = path; m_problem.clear(); showStatus(); apply(); });
    connect(&m_model, &CwModel::progress, this,
            [this](int percent) { m_problem = tr("Downloading the DeepCW model (15 MB): %1%").arg(percent); showStatus(); });
    connect(&m_model, &CwModel::failed, this,
            [this](const QString &why) { m_problem = tr("%1. ggmorse works without it.").arg(why); showStatus(); });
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
    m_cw->setChecked(s.value("skimmerCw", true).toBool());
    m_rtty->setChecked(s.value("skimmerRtty", true).toBool());
    m_psk->setChecked(s.value("skimmerPsk", true).toBool());
    m_ft8->setChecked(s.value("skimmerFt8", true).toBool());
    m_cqOnly->setChecked(s.value("skimmerCqOnly", false).toBool());
}

void SkimmerPanel::save(QSettings &s) const
{
    s.setValue("skimmer", m_on);
    s.setValue("skimmerDecoder", m_decoder->currentData());
    s.setValue("skimmerLimit", m_limit->value());
    s.setValue("skimmerSegments", m_segments->isChecked());
    s.setValue("skimmerCw", m_cw->isChecked());
    s.setValue("skimmerRtty", m_rtty->isChecked());
    s.setValue("skimmerPsk", m_psk->isChecked());
    s.setValue("skimmerFt8", m_ft8->isChecked());
    s.setValue("skimmerCqOnly", m_cqOnly->isChecked());
}

void SkimmerPanel::setOn(bool on)
{
    if (on == m_on) return;
    m_on = on;
    if (!on) {
        for (auto &h : m_heard) h.clear();
        refresh();
    }
    apply();
}

void SkimmerPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void SkimmerPanel::showStatus()
{
    QStringList l;
    for (const QString &t : m_state) if (!t.isEmpty()) l += t;
    if (m_on && m_cw->isChecked() && !m_problem.isEmpty()) l += m_problem;
    m_status->setText(m_on ? l.join(" · ") : QString());
}

void SkimmerPanel::apply()
{
    const bool cw = m_on && m_cw->isChecked();
    m_decoder->setEnabled(m_cw->isChecked());
    m_limit->setEnabled(m_cw->isChecked());
    DigitalSettings d;
    d.ft8 = m_on && m_ft8->isChecked();
    d.rtty = m_on && m_rtty->isChecked();
    d.psk = m_on && m_psk->isChecked();
    d.everywhere = !m_segments->isChecked();
    QMetaObject::invokeMethod(m_digital, [k = m_digital, d] { k->configure(d); });
    if (m_on) m_calls.ensure();
    if (cw && m_decoder->currentData() == "deepcw" && m_modelPath.isEmpty()) {
        m_model.ensure();                       // calls back here when it is ready, perhaps at once
        if (!m_modelPath.isEmpty()) return;
    }
    SkimmerSettings s;
    s.on = cw;
    s.light = m_decoder->currentData() == "ggmorse";
    s.maxSignals = m_limit->value();
    s.cwSegmentsOnly = m_segments->isChecked();
    s.modelPath = m_modelPath;
    QMetaObject::invokeMethod(m_skimmer, [k = m_skimmer, s] { k->configure(s); });
}

void SkimmerPanel::showEvent(QShowEvent *e)
{
    QDockWidget::showEvent(e);
    refresh();
}

void SkimmerPanel::showNeeds(bool on)
{
    m_table->setColumnHidden(New, !on);
}

QColor SkimmerPanel::color(const SkimmerSpot &s)
{
    if (s.call.isEmpty()) return {225, 233, 243};
    const QColor c = s.sure() ? QColor(90, 225, 255) : QColor(255, 190, 90);
    return s.active ? c : c.darker(165);
}

void SkimmerPanel::refresh()
{
    QList<SkimmerSpot> all = m_heard[0] + m_heard[1];
    for (SkimmerSpot &s : all) s.known = m_calls.contains(s.call);
    std::stable_sort(all.begin(), all.end(), [](auto &a, auto &b) { return a.hz < b.hz; });
    emit spotsChanged(all);
    // The selection follows its station: by name, or for one without, by frequency.
    const int current = m_table->currentRow();
    const SkimmerSpot selected = current >= 0 && current < m_listed.size() ? m_listed[current] : SkimmerSpot();
    if (m_cqOnly->isChecked()) all.removeIf([](const SkimmerSpot &s) { return !s.cq; });
    m_listed = all;
    if (isHidden()) return;                     // brought up to date when it is shown
    const QList<SkimmerSpot> &spots = m_listed;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_table->setRowCount(int(spots.size()));
    int keep = -1;
    for (int row = 0; row < spots.size(); ++row) {
        const SkimmerSpot &p = spots[row];
        const qint64 age = (now - p.heardMs) / 1000;
        const QString cell[Columns] = {
            QString::number(double(p.hz) / 1000, 'f', 2), p.modeName(), p.call, m_need && !m_table->isColumnHidden(New) ? m_need(p) : QString(), p.cq ? tr("CQ") : QString(),
            p.wpm ? QString::number(p.wpm) : QString(), QString::number(p.snrDb),
            age < 5 ? tr("now") : age < 90 ? tr("%1 s").arg(age) : tr("%1 min").arg((age + 30) / 60),
            p.text.right(90)};
        for (int c = 0; c < Columns; ++c) {
            QTableWidgetItem *i = m_table->item(row, c);
            if (!i) {
                m_table->setItem(row, c, i = new QTableWidgetItem);
                i->setTextAlignment(Qt::AlignVCenter | (c == Mode || c == Call || c == New || c == Cq || c == Text ? Qt::AlignLeft : Qt::AlignRight));
            }
            i->setText(cell[c]);
            i->setForeground(c == Call ? color(p) : c == New ? kNeeded : p.active ? QColor(225, 233, 243) : QColor(120, 132, 148));
            if (c == Call) {
                QFont f = m_table->font();
                f.setBold(p.sure());
                i->setFont(f);
            }
        }
        if (selected.hz && p.mode == selected.mode && std::abs(p.hz - selected.hz) <= (p.slotted() ? 3500 : 30)
            && (!p.slotted() || p.call == selected.call)) keep = row;
    }
    if (keep >= 0) m_table->setCurrentCell(keep, Frequency);
    else m_table->setCurrentItem(nullptr);
}
