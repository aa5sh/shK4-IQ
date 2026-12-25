#include "ui/EqualizerPanel.h"
#include "ui/FlowLayout.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {
constexpr double kLow = 80, kHigh = 8000;                   // Hz shown
constexpr double kTopDb = 0, kBottomDb = -70;               // of the bars
const QColor kCurve(255, 201, 77), kText(150, 168, 190);
}

EqualizerGraph::EqualizerGraph(QWidget *parent) : QWidget(parent)
{
    setObjectName("eqGraph");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setToolTip(tr("Drag a numbered handle to set its frequency and gain. The wheel over it sets its width, a double-click its gain to 0.\n"
                  "The bars are the levels you hear, in sixths of an octave; the gray outline is before the equalizer.\n"
                  "The volume does not change them."));
    m_clock.start();
}

QRectF EqualizerGraph::plot() const { return QRectF(rect()).adjusted(32, 8, -8, -20); }

double EqualizerGraph::xAt(double hz) const
{
    return plot().left() + plot().width() * std::log(hz / kLow) / std::log(kHigh / kLow);
}

double EqualizerGraph::yAt(double gain) const
{
    return plot().center().y() - gain / (EqSettings::kMaxGain + 2) * plot().height() / 2;
}

QPointF EqualizerGraph::handleAt(int band) const
{
    const EqBand &b = m_settings.bands[size_t(band)];
    return {std::clamp(xAt(b.hz), plot().left(), plot().right()), yAt(b.hasGain() ? b.gainDb : 0)};
}

int EqualizerGraph::bandNear(QPointF at) const
{
    int best = -1;
    double nearest = 16;
    for (int i = 0; i < int(m_settings.bands.size()); ++i) {
        const double d = QLineF(at, handleAt(i)).length() - (i == m_selected ? 2 : 0);
        if (d < nearest) {
            nearest = d;
            best = i;
        }
    }
    return best;
}

void EqualizerGraph::setSettings(const EqSettings &s)
{
    m_settings = s;
    update();
}

void EqualizerGraph::setSelected(int band)
{
    m_selected = band;
    update();
}

void EqualizerGraph::setLevels(const AudioLevels &l)
{
    const float fall = .015f * float(m_clock.restart());            // 15 dB a second
    if (!m_live) m_peaks = l.after;
    const float rise = .6f, sink = .25f;                            // quick up, calmer down
    AudioLevels now = l;
    for (size_t i = 0; i < m_peaks.size(); ++i) {
        for (const auto part : {&AudioLevels::before, &AudioLevels::after}) {
            const float old = m_live ? ((*m_live).*part)[i] : (l.*part)[i], d = (l.*part)[i] - old;
            (now.*part)[i] = old + (d > 0 ? rise : sink) * d;
        }
        m_peaks[i] = std::max(m_peaks[i] - fall, now.after[i]);
    }
    m_live = now;
    update();
}

void EqualizerGraph::clearLevels()
{
    if (!m_live) return;
    m_live.reset();
    update();
}

void EqualizerGraph::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(9, 14, 24));
    const QRectF area = plot();
    p.fillRect(area, QColor(5, 9, 17));
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * .85);
    p.setFont(small);
    for (const double hz : {100., 200., 500., 1000., 2000., 5000.}) {
        const double x = xAt(hz);
        p.setPen(QColor(255, 255, 255, 24));
        p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        p.setPen(kText);
        p.drawText(QRectF(x - 25, area.bottom() + 2, 50, 16), Qt::AlignCenter, hz < 1000 ? QString::number(hz) : tr("%1k").arg(hz / 1000));
    }
    for (const int db : {-18, -12, -6, 0, 6, 12, 18}) {
        p.setPen(QColor(255, 255, 255, db ? 18 : 60));
        p.drawLine(QPointF(area.left(), yAt(db)), QPointF(area.right(), yAt(db)));
        p.setPen(kText);
        p.drawText(QRectF(0, yAt(db) - 8, area.left() - 5, 16), Qt::AlignRight | Qt::AlignVCenter, db > 0 ? QStringLiteral("+%1").arg(db) : QString::number(db));
    }

    p.setClipRect(area);
    if (m_live) {
        const auto y = [&](float db) { return area.bottom() - std::clamp((double(db) - kBottomDb) / (kTopDb - kBottomDb), 0., 1.) * area.height(); };
        const QColor bar = m_live->open ? QColor(45, 150, 125) : QColor(70, 82, 100);       // gray while squelched
        QPainterPath outline;
        for (int i = 0; i < AudioLevels::kBands; ++i) {
            const double a = xAt(AudioLevels::edgeHz(i)) + .5, b = xAt(AudioLevels::edgeHz(i + 1)) - .5;
            const size_t k = size_t(i);
            p.fillRect(QRectF(QPointF(a, y(m_live->after[k])), QPointF(b, area.bottom())), bar);
            if (m_peaks[k] > kBottomDb) p.fillRect(QRectF(a, y(m_peaks[k]) - 1, b - a, 2), bar.lighter(150));
            const QPointF from(a - .5, y(m_live->before[k])), to(b + .5, y(m_live->before[k]));
            if (i) outline.lineTo(from);
            else outline.moveTo(from);
            outline.lineTo(to);
        }
        if (m_settings.on) p.strokePath(outline, QPen(QColor(200, 210, 225, 110), 1));
    }

    p.setRenderHint(QPainter::Antialiasing);
    const QColor color = m_settings.on ? kCurve : QColor(120, 128, 140);
    QPolygonF curve;
    for (double x = area.left(); x <= area.right(); x += 2)
        curve << QPointF(x, yAt(m_settings.responseDb(kLow * std::pow(kHigh / kLow, (x - area.left()) / area.width()))));
    p.setPen(QPen(color, 2));
    p.drawPolyline(curve);
    p.setClipping(false);
    for (int i = 0; i < int(m_settings.bands.size()); ++i) {
        const QPointF at = handleAt(i);
        p.setPen(QPen(i == m_selected ? Qt::white : color, i == m_selected ? 2 : 1.5));
        p.setBrush(QColor(20, 30, 48));
        p.drawEllipse(at, 9, 9);
        p.drawText(QRectF(at.x() - 9, at.y() - 9, 18, 18), Qt::AlignCenter, QString::number(i + 1));
    }
}

void EqualizerGraph::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton) return;
    m_dragged = bandNear(e->position());
    if (m_dragged < 0) return;
    setSelected(m_dragged);
    emit selected(m_dragged);
}

void EqualizerGraph::mouseMoveEvent(QMouseEvent *e)
{
    if (m_dragged < 0) {
        setCursor(bandNear(e->position()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        return;
    }
    const QRectF area = plot();
    EqSettings s = m_settings;
    EqBand &b = s.bands[size_t(m_dragged)];
    const double x = std::clamp((e->position().x() - area.left()) / area.width(), 0., 1.);
    b.hz = std::round(kLow * std::pow(kHigh / kLow, x) / 5) * 5;
    if (b.hasGain()) {
        const double gain = (area.center().y() - e->position().y()) / (area.height() / 2) * (EqSettings::kMaxGain + 2);
        b.gainDb = std::round(std::clamp(gain, -EqSettings::kMaxGain, EqSettings::kMaxGain) * 2) / 2;
    }
    s.on = true;                                    // whoever drags wants to hear it
    emit changed(s);
}

void EqualizerGraph::mouseReleaseEvent(QMouseEvent *) { m_dragged = -1; }

void EqualizerGraph::mouseDoubleClickEvent(QMouseEvent *e)
{
    const int i = bandNear(e->position());
    if (i < 0) return;
    EqSettings s = m_settings;
    s.bands[size_t(i)].gainDb = 0;
    emit changed(s);
}

void EqualizerGraph::wheelEvent(QWheelEvent *e)
{
    e->accept();
    const int i = bandNear(e->position());
    if (i < 0 || !e->angleDelta().y()) return;
    EqSettings s = m_settings;
    double &q = s.bands[size_t(i)].q;
    q = std::clamp(q * std::pow(1.15, e->angleDelta().y() / 120.), EqSettings::kMinQ, EqSettings::kMaxQ);
    setSelected(i);
    emit selected(i);
    emit changed(s);
}

EqualizerPanel::EqualizerPanel(QWidget *parent) : QDockWidget(tr("Equalizer"), parent)
{
    setObjectName("equalizer");
    m_on = new QCheckBox(tr("On"));
    m_on->setToolTip(tr("Switch the equalizer off to compare"));
    m_kind = new QLabel;
    m_kind->setObjectName("eqKind");
    m_kind->setToolTip(tr("Voice, CW, data, and AM and FM each keep their own equalizer and squelch"));
    auto *presets = new QPushButton(tr("Presets"));
    auto *menu = new QMenu(presets);
    const QString names[] = {tr("Flat"), tr("Clearer voice"), tr("Less bass"), tr("Less hiss"), tr("Warmer"), tr("CW pitch")};
    for (int i = 0; i < int(std::size(names)); ++i) menu->addAction(names[i], this, [this, i] { preset(i); });
    presets->setMenu(menu);
    m_level = new QLabel;
    m_level->setObjectName("eqLevel");
    m_level->setWordWrap(true);
    m_graph = new EqualizerGraph;

    m_number = new QComboBox;
    for (int i = 0; i < int(m_settings.bands.size()); ++i) m_number->addItem(tr("Band %1").arg(i + 1));
    m_type = new QComboBox;
    m_type->addItems({tr("Low cut"), tr("Low shelf"), tr("Peak"), tr("High shelf"), tr("High cut")});        // as EqBand::Type
    m_type->setToolTip(tr("Peak lifts or lowers around its frequency, a shelf everything below or above it. A cut removes that."));
    m_hz = new QSpinBox;
    m_hz->setRange(int(EqSettings::kMinHz), int(EqSettings::kMaxHz));
    m_hz->setSingleStep(10);
    m_hz->setSuffix(tr(" Hz"));
    m_gain = new QDoubleSpinBox;
    m_gain->setRange(-EqSettings::kMaxGain, EqSettings::kMaxGain);
    m_gain->setDecimals(1);
    m_gain->setSingleStep(.5);
    m_gain->setSuffix(tr(" dB"));
    m_q = new QDoubleSpinBox;
    m_q->setRange(EqSettings::kMinQ, EqSettings::kMaxQ);
    m_q->setSingleStep(.1);
    m_q->setPrefix(tr("Q "));
    m_q->setToolTip(tr("The higher, the narrower"));
    for (QAbstractSpinBox *b : std::initializer_list<QAbstractSpinBox *>{m_hz, m_gain, m_q}) b->setKeyboardTracking(false);

    auto *body = new QWidget;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QHBoxLayout;
    row->addWidget(m_on);
    row->addWidget(m_kind);
    row->addStretch();
    row->addWidget(presets);
    column->addLayout(row);
    column->addWidget(m_graph, 1);
    auto *bandRow = new QWidget;
    auto *flow = new FlowLayout(bandRow, 6);
    for (QWidget *w : std::initializer_list<QWidget *>{m_number, m_type, m_hz, m_gain, m_q}) flow->add(w);
    column->addWidget(bandRow);
    column->addWidget(m_level);
    setWidget(body);
    body->setMinimumWidth(290);

    connect(m_graph, &EqualizerGraph::changed, this, &EqualizerPanel::apply);
    connect(m_graph, &EqualizerGraph::selected, this, [this](int i) { m_band = i; showBand(); });
    connect(m_number, &QComboBox::currentIndexChanged, this, [this](int i) { m_band = i; m_graph->setSelected(i); showBand(); });
    connect(m_on, &QCheckBox::toggled, this, [this](bool on) { EqSettings s = m_settings; s.on = on; apply(s); });
    connect(m_type, &QComboBox::currentIndexChanged, this, [this](int type) {
        EqSettings s = m_settings;
        EqBand &b = s.bands[size_t(m_band)];
        b.type = type;
        b.q = type == EqBand::Peak ? 1 : .7;        // what suits that kind
        apply(s);
    });
    const auto edited = [this] {
        EqSettings s = m_settings;
        EqBand &b = s.bands[size_t(m_band)];
        b.hz = m_hz->value();
        b.gainDb = m_gain->value();
        b.q = m_q->value();
        apply(s);
    };
    connect(m_hz, &QSpinBox::valueChanged, this, edited);
    connect(m_gain, &QDoubleSpinBox::valueChanged, this, edited);
    connect(m_q, &QDoubleSpinBox::valueChanged, this, edited);
    m_graph->setSelected(m_band);
    showBand();
}

void EqualizerPanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void EqualizerPanel::show(const EqSettings &s, const QString &kind)
{
    m_kind->setText(tr("for %1").arg(kind));
    if (s == m_settings) return;
    m_settings = s;
    showBand();
}

void EqualizerPanel::apply(const EqSettings &s)
{
    if (s == m_settings) return;
    m_settings = s;
    showBand();
    emit changed(s);
}

void EqualizerPanel::showBand()
{
    const QSignalBlocker quiet[] = {QSignalBlocker(m_on), QSignalBlocker(m_number), QSignalBlocker(m_type),
                                    QSignalBlocker(m_hz), QSignalBlocker(m_gain), QSignalBlocker(m_q)};
    const EqBand &b = m_settings.bands[size_t(m_band)];
    m_on->setChecked(m_settings.on);
    m_number->setCurrentIndex(m_band);
    m_type->setCurrentIndex(b.type);
    m_hz->setValue(int(std::lround(b.hz)));
    m_gain->setValue(b.gainDb);
    m_gain->setEnabled(b.hasGain());
    m_q->setValue(b.q);
    m_graph->setSettings(m_settings);
}

void EqualizerPanel::preset(int which)
{
    EqSettings s;
    auto &b = s.bands;
    s.on = true;
    switch (which) {
    case 1: b[0] = {EqBand::LowShelf, 300, -6, .7}; b[3] = {EqBand::Peak, 1900, 5, .8}; b[4].gainDb = 2; break;
    case 2: b[0] = {EqBand::LowShelf, 350, -9, .7}; break;
    case 3: b[4] = {EqBand::HighShelf, 2100, -9, .7}; break;
    case 4: b[0] = {EqBand::LowShelf, 350, 5, .7}; b[4] = {EqBand::HighShelf, 2300, -4, .7}; break;
    case 5: b[2] = {EqBand::Peak, double(m_pitch), 9, 2.5}; break;
    default: s.on = m_settings.on;
    }
    apply(s);
}

void EqualizerPanel::setLevels(const AudioLevels &l, bool squelch, int threshold)
{
    if (isHidden()) return;
    m_graph->setLevels(l);
    if (m_told.isValid() && m_told.elapsed() < 250) return;         // readable
    m_told.start();
    const QString signal = tr("Signal %1 dB over the noise").arg(std::max(0, qRound(l.signalDb)));
    m_level->setText(!squelch ? tr("%1. Squelch off.").arg(signal)
                     : tr("%1. Squelch opens at %2 dB: %3.").arg(signal).arg(threshold).arg(l.open ? tr("open") : tr("closed")));
}

void EqualizerPanel::clearLevels(const QString &why)
{
    m_graph->clearLevels();
    m_level->setText(why);
    m_told.invalidate();
}
