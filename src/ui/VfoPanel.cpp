#include "ui/VfoPanel.h"
#include <QFontDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {
constexpr double kDigit = 21, kDot = 10, kLeft = 12, kDigitTop = 32, kDigitHeight = 38;
const QColor kDim(147, 165, 193), kChip(31, 45, 71), kText(228, 235, 245);

// S1 to S9 take the first 60% of the scale, and 60 dB above S9 the rest.
double meterPosition(int dbm)
{
    const double over = dbm + 73;
    return std::clamp(over <= 0 ? .6 * (1 + over / 54) : .6 + .4 * over / 60, 0., 1.);
}
}

VfoPanel::VfoPanel(const QString &name, QColor color, QWidget *parent) : QWidget(parent), m_name(name), m_color(color)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_send.setSingleShot(true);
    m_send.setInterval(60);
    connect(&m_send, &QTimer::timeout, this, [this] { if (m_unsent) send(); });
    m_settle.setSingleShot(true);
    m_settle.setInterval(1000);         // then believe the radio, whatever it says
    connect(&m_settle, &QTimer::timeout, this, &VfoPanel::cancelTuning);
    m_needle.setInterval(33);
    connect(&m_needle, &QTimer::timeout, this, &VfoPanel::moveNeedle);
}

void VfoPanel::setState(const VfoState &v, bool metered)
{
    if (!v.hz) cancelTuning();
    if (v.hz == m_target && !m_unsent) m_target = 0;
    m_v = v;
    m_metered = metered && v.dbm;
    if (!m_needle.isActive()) m_needle.start();
    update();
}

void VfoPanel::setTransmit(bool split, bool xit)
{
    if (split == m_split && xit == m_xit) return;
    m_split = split;
    m_xit = xit;
    update();
}

void VfoPanel::setRadio(const RadioState &s, int index, bool shown)
{
    m_radio = s;
    m_index = index;
    m_shown = shown;
    update();
}

QList<VfoPanel::Setting> VfoPanel::settings() const
{
    QList<Setting> l;
    if (!m_shown || !m_v.hz) return l;
    const FrontEnd &f = m_radio.frontEnd[m_index];
    if (m_index == 0 || m_radio.subOn) {
        if (f.preamp >= 0) l << Setting::Preamp;
        if (f.attenuator >= 0) l << Setting::Attenuator;
        if (f.agc >= 0) l << Setting::Agc;
        if (f.antenna >= 0) l << Setting::RxAntenna;
    }
    if (m_index == m_radio.txVfo()) {
        if (m_radio.txAntenna > 0) l << Setting::TxAntenna;
        if (m_radio.powerRange == 'L' || m_radio.powerRange == 'H') l << Setting::Power;     // not a transverter's
    }
    return l;
}

QString VfoPanel::settingName(Setting s)
{
    switch (s) {
    case Setting::Preamp: return tr("Preamp");
    case Setting::Attenuator: return tr("Attenuator");
    case Setting::Agc: return tr("AGC");
    case Setting::RxAntenna: return tr("Receive Antenna");
    case Setting::TxAntenna: return tr("Transmit Antenna");
    case Setting::Power: return tr("Power");
    case Setting::All: return tr("Radio");
    }
    return {};
}

QString VfoPanel::settingText(Setting s) const
{
    const FrontEnd &f = m_radio.frontEnd[m_index];
    switch (s) {
    case Setting::Preamp: return f.preamp ? tr("Pre %1").arg(m_radio.preampDb(m_index, f.preamp)) : tr("Pre off");
    case Setting::Attenuator: return f.attenuator ? tr("Att %1").arg(f.attenuator) : tr("Att off");
    case Setting::Agc: return f.agc == 0 ? tr("AGC off") : f.agc == 1 ? tr("AGC slow") : tr("AGC fast");
    case Setting::RxAntenna: {
        const QString name = m_radio.rxAntennaName(f.antenna);
        return name.startsWith("RX") ? name : tr("RX %1").arg(name);
    }
    case Setting::TxAntenna: return tr("TX %1").arg(m_radio.antennaName(m_radio.txAntenna));
    case Setting::Power: return tr("%1 W").arg(m_radio.watts());
    case Setting::All: return tr("Radio");
    }
    return {};
}

// Two lines beside the digits: what the receiver has, then the antennas and the power.
void VfoPanel::drawSettings(QPainter &p)
{
    m_settingChips.clear();
    const QList<Setting> all = settings();
    if (all.isEmpty()) return;
    QFont f = font();
    f.setPixelSize(11);
    p.setFont(f);
    const QFontMetricsF size(f);
    const double left = digitRect(0).right() + 12, room = width() - kLeft - left;
    QList<Setting> lines[2];
    for (const Setting s : all) lines[s >= Setting::RxAntenna] << s;
    const auto wide = [&](const QList<Setting> &l, bool arrows) {
        double w = -5;
        for (const Setting s : l) w += size.horizontalAdvance(settingText(s) + (arrows ? " ▾" : "")) + 12 + 5;
        return w;
    };
    const auto fits = [&](bool arrows) { return std::max(wide(lines[0], arrows), wide(lines[1], arrows)) <= room; };
    const bool arrows = fits(true);
    if (!arrows && !fits(false)) {
        lines[0] = {Setting::All};
        lines[1].clear();
    }
    const FrontEnd &front = m_radio.frontEnd[m_index];
    for (int row = 0; row < 2; ++row) {
        const bool pointed = arrows || lines[0].contains(Setting::All);
        double x = width() - kLeft - wide(lines[row], pointed);
        for (const Setting s : lines[row]) {
            const QString text = settingText(s) + (pointed ? " ▾" : "");
            const QRectF r(x, kDigitTop + 1 + 20 * row, size.horizontalAdvance(text) + 12, 17);
            const bool off = (s == Setting::Preamp && !front.preamp) || (s == Setting::Attenuator && !front.attenuator);
            p.setPen(Qt::NoPen);
            p.setBrush(kChip);
            p.drawRoundedRect(r, 5, 5);
            p.setPen(s == Setting::Agc && !front.agc ? QColor(250, 199, 117) : off || m_radio.transmitting ? kDim : kText);
            p.drawText(r, Qt::AlignCenter, text);
            m_settingChips[int(s)] = r;
            x += r.width() + 5;
        }
    }
}

void VfoPanel::setActive(bool on)
{
    m_active = on;
    update();
}

void VfoPanel::cancelTuning()
{
    m_target = 0;
    m_unsent = false;
    m_send.stop();
    m_settle.stop();
    update();
}

void VfoPanel::moveNeedle()
{
    // Up at once and down slowly, as on a radio.
    const double to = m_metered ? meterPosition(*m_v.dbm) : 0;
    m_meter += (to - m_meter) * (to > m_meter ? .6 : .15);
    if (std::abs(to - m_meter) < .002) {
        m_meter = to;
        m_needle.stop();
    }
    update();
}

QRectF VfoPanel::digitRect(int power) const
{
    const int k = 7 - power;            // from the left
    return {kLeft + k * kDigit + ((k > 1) + (k > 4)) * kDot, kDigitTop, kDigit, kDigitHeight};
}

int VfoPanel::digitAt(QPointF p) const
{
    for (int i = 0; i < 8; ++i)
        if (digitRect(i).contains(p)) return i;
    return -1;
}

void VfoPanel::wheelEvent(QWheelEvent *e)
{
    const int digit = digitAt(e->position());
    // Coasting after a trackpad flick must not go on turning the radio.
    if (digit < 0 || !m_v.hz || e->phase() == Qt::ScrollMomentum) return e->accept();
    if (digit != m_hover) m_wheel = 0;
    m_hover = digit;
    m_wheel += e->inverted() ? -e->angleDelta().y() : e->angleDelta().y();
    const int steps = m_wheel / 120;
    m_wheel -= steps * 120;
    e->accept();
    if (!steps) return;
    qint64 size = 1;
    for (int i = 0; i < digit; ++i) size *= 10;
    qint64 delta = steps * size;
    if (e->modifiers().testFlag(Qt::ShiftModifier)) {
        // The first detent reaches the next boundary in the direction of travel.
        const qint64 remainder = shownHz() % size;
        if (remainder) delta += (steps < 0 ? size : 0) - remainder;
    }
    nudge(delta);
}

void VfoPanel::nudge(qint64 deltaHz)
{
    const qint64 hz = shownHz() + deltaHz;
    if (!m_v.hz || hz < 100000 || hz > 54000000) return;
    m_target = hz;
    m_unsent = true;
    m_settle.start();
    update();
    if (!m_send.isActive()) send();
}

void VfoPanel::send()
{
    m_unsent = false;
    m_send.start();
    m_settle.start();
    emit tuneRequested(m_target);       // may call cancelTuning()
}

void VfoPanel::mouseMoveEvent(QMouseEvent *e)
{
    const int digit = m_v.hz ? digitAt(e->position()) : -1;
    if (digit == m_hover) return;
    m_hover = digit;
    m_wheel = 0;
    update();
}

void VfoPanel::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || !m_v.hz || digitAt(e->position()) < 0)
        return QWidget::mouseDoubleClickEvent(e);
    const qint64 hz = shownHz();
    const qint64 rounded = (hz + 500) / 1000 * 1000;
    if (rounded != hz) nudge(rounded - hz);
    e->accept();
}

void VfoPanel::mousePressEvent(QMouseEvent *e)
{
    emit activated();
    if (e->button() != Qt::LeftButton) return;
    const auto below = [this](const QRectF &r) { return mapToGlobal(r.bottomLeft().toPoint() + QPoint(0, 2)); };
    if (m_modeChip.contains(e->position())) emit modeMenuRequested(below(m_modeChip));
    else if (m_filterChip.contains(e->position())) emit filterMenuRequested(below(m_filterChip));
    for (auto i = m_settingChips.cbegin(); i != m_settingChips.cend(); ++i)
        if (i->contains(e->position())) return emit settingMenuRequested(Setting(i.key()), below(*i));
}

void VfoPanel::leaveEvent(QEvent *)
{
    m_hover = -1;
    update();
}

void VfoPanel::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(m_active ? m_color : QColor(38, 52, 77), m_active ? 1.5 : 1));
    p.setBrush(QColor(19, 30, 50));
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);

    // Name, then mode, filter and RIT
    QFont small = font();
    small.setPixelSize(12);
    QFont bold = small;
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(m_color);
    p.drawText(QRectF(kLeft, 8, 80, 20), Qt::AlignVCenter, m_name);
    double x = kLeft + QFontMetricsF(bold).horizontalAdvance(m_name) + 10;
    auto chip = [&](const QString &text, QColor color) -> QRectF {
        const double w = QFontMetricsF(small).horizontalAdvance(text) + 14;
        if (x + w > width() - 60) return {};
        p.setPen(Qt::NoPen);
        p.setBrush(kChip);
        p.drawRoundedRect(QRectF(x, 8, w, 20), 5, 5);
        p.setPen(color);
        p.drawText(QRectF(x, 8, w, 20), Qt::AlignCenter, text);
        x += w + 6;
        return {x - w - 6, 8, w, 20};
    };
    m_modeChip = m_filterChip = {};
    p.setFont(small);
    if (m_v.hz) {
        m_modeChip = chip(RadioState::modeName(m_v.mode) + QStringLiteral(" ▾"), kText);
        if (m_v.bandwidthHz) m_filterChip = chip(tr("%1 Hz").arg(m_v.bandwidthHz) + QStringLiteral(" ▾"), kText);
        if (m_split) chip(tr("TX"), QColor(255, 120, 130));
        if (m_xit) chip(tr("XIT %1%2").arg(m_v.ritHz >= 0 ? "+" : "").arg(m_v.ritHz), QColor(255, 120, 130));
        if (m_v.rit) chip(tr("RIT %1%2").arg(m_v.ritHz >= 0 ? "+" : "").arg(m_v.ritHz), QColor(250, 199, 117));
        if (m_v.stepHz) chip(m_v.stepHz < 1000 ? tr("Step %1 Hz").arg(m_v.stepHz) : tr("Step %1 kHz").arg(m_v.stepHz / 1000), kDim);
    }
    if (m_metered) {
        p.setFont(bold);
        p.setPen(kText);
        p.drawText(QRectF(width() - 72, 8, 60, 20), Qt::AlignVCenter | Qt::AlignRight, RadioState::sUnits(*m_v.dbm));
    }

    drawSettings(p);

    // Digits
    QFont big = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    big.setFamily("Consolas");          // instead of the thin Courier New
#endif
    big.setPixelSize(34);
    p.setFont(big);
    const qint64 hz = shownHz();
    qint64 size = 1;
    for (int i = 0; i < 8; ++i, size *= 10) {
        const QRectF r = digitRect(i);
        const bool leading = hz < size && i > 5;
        if (i == m_hover && hz) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(44, 64, 98));
            p.drawRoundedRect(r.adjusted(0, 1, 0, -1), 4, 4);
        }
        p.setPen(!hz ? QColor(70, 86, 112) : i < 3 ? kDim : kText);
        if (!hz) p.drawText(r, Qt::AlignCenter, i == 7 ? "" : "-");
        else if (!leading) p.drawText(r, Qt::AlignCenter, QString::number(hz / size % 10));
    }
    p.setPen(hz ? kDim : QColor(70, 86, 112));
    for (int i : {5, 2}) {
        const QRectF r = digitRect(i);
        p.drawText(QRectF(r.left() - kDot, r.top(), kDot, r.height()), Qt::AlignCenter, ".");
    }

    // S-meter
    const QRectF bar(kLeft, 76, width() - 2 * kLeft, 8);
    p.setPen(Qt::NoPen);
    p.setBrush(kChip);
    p.drawRoundedRect(bar, 4, 4);
    if (m_meter > 0) {
        p.save();
        QPainterPath shape;
        shape.addRoundedRect(bar, 4, 4);
        p.setClipPath(shape);
        const double nine = bar.width() * .6, w = bar.width() * m_meter;
        p.fillRect(QRectF(bar.left(), bar.top(), std::min(w, nine), bar.height()), m_color);
        if (w > nine) p.fillRect(QRectF(bar.left() + nine, bar.top(), w - nine, bar.height()), QColor(226, 75, 74));
        p.restore();
    }
    small.setPixelSize(11);
    p.setFont(small);
    p.setPen(kDim);
    auto mark = [&](double at, const QString &text) {
        const double c = std::clamp(bar.left() + bar.width() * at, bar.left() + 12, bar.right() - 12);
        p.drawText(QRectF(c - 20, 87, 40, 16), Qt::AlignCenter, text);
    };
    for (int s = 1; s <= 9; s += 2) mark(.6 * s / 9, s == 1 ? "S1" : QString::number(s));
    for (int over : {20, 40, 60}) mark(.6 + .4 * over / 60, QStringLiteral("+%1").arg(over));
}
