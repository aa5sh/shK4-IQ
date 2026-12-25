#include "dsp/Equalizer.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

Equalizer::Coefficients Equalizer::design(const EqBand &b)
{
    if (b.hasGain() && b.gainDb == 0) return {};
    const double w = 2 * std::numbers::pi * std::clamp(b.hz, EqSettings::kMinHz, EqSettings::kMaxHz) / kRate;
    const double c = std::cos(w), alpha = std::sin(w) / (2 * std::clamp(b.q, EqSettings::kMinQ, EqSettings::kMaxQ));
    const double a = std::pow(10, std::clamp(b.gainDb, -EqSettings::kMaxGain, EqSettings::kMaxGain) / 40);
    const double slope = 2 * std::sqrt(a) * alpha;
    double b0, b1, b2, a0, a1, a2;
    switch (b.type) {
    case EqBand::LowCut:
        b0 = b2 = (1 + c) / 2; b1 = -(1 + c);
        a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha;
        break;
    case EqBand::HighCut:
        b0 = b2 = (1 - c) / 2; b1 = 1 - c;
        a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha;
        break;
    case EqBand::LowShelf:
        b0 = a * (a + 1 - (a - 1) * c + slope); b1 = 2 * a * (a - 1 - (a + 1) * c); b2 = a * (a + 1 - (a - 1) * c - slope);
        a0 = a + 1 + (a - 1) * c + slope; a1 = -2 * (a - 1 + (a + 1) * c); a2 = a + 1 + (a - 1) * c - slope;
        break;
    case EqBand::HighShelf:
        b0 = a * (a + 1 + (a - 1) * c + slope); b1 = -2 * a * (a - 1 + (a + 1) * c); b2 = a * (a + 1 + (a - 1) * c - slope);
        a0 = a + 1 - (a - 1) * c + slope; a1 = 2 * (a - 1 - (a + 1) * c); a2 = a + 1 - (a - 1) * c - slope;
        break;
    default:
        b0 = 1 + alpha * a; b1 = -2 * c; b2 = 1 - alpha * a;
        a0 = 1 + alpha / a; a1 = -2 * c; a2 = 1 - alpha / a;
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

double EqSettings::responseDb(double hz) const
{
    const std::complex<double> z = std::polar(1., -2 * std::numbers::pi * hz / Equalizer::kRate);
    double db = 0;
    for (const EqBand &b : bands) {
        const auto c = Equalizer::design(b);
        db += 20 * std::log10(std::abs((c.b0 + z * (c.b1 + z * c.b2)) / (1. + z * (c.a1 + z * c.a2))) + 1e-9);
    }
    return db;
}

void Equalizer::set(const EqSettings &s)
{
    if (s == m_settings) return;
    m_settings = s;
    for (size_t i = 0; i < m_sections.size(); ++i) m_sections[i].c = design(s.bands[i]);
}

float Equalizer::process(float x)
{
    if (!m_settings.on && m_mix == 0) return x;
    if (m_mix == 0) for (Section &s : m_sections) s.z1 = s.z2 = 0;
    m_mix = std::clamp(m_mix + (m_settings.on ? 1.f : -1.f) / 960, 0.f, 1.f);           // 20 ms
    double y = x;
    for (Section &s : m_sections) {
        const double out = s.c.b0 * y + s.z1;
        s.z1 = s.c.b1 * y - s.c.a1 * out + s.z2;
        s.z2 = s.c.b2 * y - s.c.a2 * out;
        y = out;
    }
    constexpr float kLimit = .6f;
    m_peak = std::max(std::abs(float(y)), m_peak * (1 - 1.f / 9600));                   // lets go in 0.2 s
    const float wet = float(y) * (m_peak > kLimit ? kLimit / m_peak : 1);
    return x + m_mix * (wet - x);
}
