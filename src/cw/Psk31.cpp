#include "cw/Psk31.h"
#include "cw/AudioChannel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {
constexpr double kPi = std::numbers::pi;
constexpr const char *kCodes[128] = {
    "1010101011", "1011011011", "1011101101", "1101110111", "1011101011", "1101011111", "1011101111", "1011111101",
    "1011111111", "11101111", "11101", "1101101111", "1011011101", "11111", "1101110101", "1110101011",
    "1011110111", "1011110101", "1110101101", "1110101111", "1101011011", "1101101011", "1101101101", "1101010111",
    "1101111011", "1101111101", "1110110111", "1101010101", "1101011101", "1110111011", "1011111011", "1101111111",
    "1", "111111111", "101011111", "111110101", "111011011", "1011010101", "1010111011", "101111111",       // space
    "11111011", "11110111", "101101111", "111011111", "1110101", "110101", "1010111", "110101111",
    "10110111", "10111101", "11101101", "11111111", "101110111", "101011011", "101101011", "110101101",     // 0
    "110101011", "110110111", "11110101", "110111101", "111101101", "1010101", "111010111", "1010101111",
    "1010111101", "1111101", "11101011", "10101101", "10110101", "1110111", "11011011", "11111101",         // @
    "101010101", "1111111", "111111101", "101111101", "11010111", "10111011", "11011101", "10101011",
    "11010101", "111011101", "10101111", "1101111", "1101101", "101010111", "110110101", "101011101",
    "101110101", "101111011", "1010101101", "111110111", "111101111", "111111011", "1010111111", "101101101",
    "1011011111", "1011", "1011111", "101111", "101101", "11", "111101", "1011011",                         // `
    "101011", "1101", "111101011", "10111111", "11011", "111011", "1111", "111",
    "111111", "110111111", "10101", "10111", "101", "110111", "1111011", "1101011",
    "11011111", "1011101", "111010101", "1010110111", "110111011", "1010110101", "1011010111", "1110110101"};
}

const char *varicode::of(int ascii) { return ascii >= 0 && ascii < 128 ? kCodes[ascii] : ""; }

int varicode::character(unsigned bits)
{
    static const auto table = [] {
        std::array<signed char, 1024> t;
        t.fill(-1);
        for (int c = 0; c < 128; ++c) {
            unsigned v = 0;
            for (const char *b = kCodes[c]; *b; ++b) v = v * 2 + unsigned(*b == '1');
            t[v] = static_cast<signed char>(c);
        }
        return t;
    }();
    return bits < table.size() ? table[bits] : -1;
}

Psk31Demodulator::Psk31Demodulator(double toneHz) : m_tone(toneHz)
{
    // Together with the sender's pulse, one period of a raised cosine two symbols long, a raised cosine spectrum:
    // no symbol reaches into the next, and a neighbor 40 Hz away is out.
    constexpr int kHalf = 3 * kPerSymbol * kSlow;           // three symbols to each side
    constexpr double kRoll = .5;
    m_filter.resize(2 * kHalf + 1);
    double sum = 0;
    for (int i = -kHalf; i <= kHalf; ++i) {
        const double t = double(i) / (kPerSymbol * kSlow);
        double v = 0;
        constexpr int kSteps = 150;
        for (int s = 0; s < kSteps; ++s) {
            const double f = (s + .5) / kSteps * (1 + kRoll) / 2;       // in symbol rates
            const double wanted = f < (1 - kRoll) / 2 ? 1 : .5 + .5 * std::cos(kPi / kRoll * (f - (1 - kRoll) / 2));
            const double x = 2 * f, sinc = std::sin(kPi * x) / (kPi * x);
            const double pulse = std::abs(x - 1) < 1e-6 ? .5 : sinc / (1 - x * x);
            v += wanted / pulse * std::cos(2 * kPi * f * t);
        }
        v *= .5 + .5 * std::cos(kPi * i / (kHalf + 1));
        m_filter[size_t(i + kHalf)] = float(v);
        sum += v;
    }
    for (float &v : m_filter) v /= float(sum);
}

void Psk31Demodulator::process(std::span<const float> audio, std::vector<Char> &out)
{
    m_in.reserve(m_in.size() + audio.size());
    const double step = 2 * kPi * m_tone / AudioChannel::kRate;
    for (const float v : audio) {
        m_in.push_back(v * std::polar(1.f, float(-m_phase)));
        m_phase = std::remainder(m_phase + step, 2 * kPi);
    }
    size_t at = 0;
    for (; at + m_filter.size() <= m_in.size(); at += kSlow) {
        float re = 0, im = 0;
        for (size_t i = 0; i < m_filter.size(); ++i) {
            re += m_filter[i] * m_in[at + i].real();
            im += m_filter[i] * m_in[at + i].imag();
        }
        const C y(re, im);
        m_y.push_back(y);
        // The strength dips between symbols, at each reversal: that shows where they are.
        m_timing = m_timing * (1 - 1. / (40 * kPerSymbol)) + double(std::norm(y)) * std::polar(1., -2 * kPi * double(m_count++ % kPerSymbol) / kPerSymbol);
        while (m_next + kAhead * kPerSymbol < double(m_y.size())) {
            const size_t i = size_t(m_next);
            const float f = float(m_next - double(i));
            symbol(m_y[i] * (1 - f) + m_y[i + 1] * f);
            if (m_turns.size() == 2 * kAround + 1) {
                C square = 0;
                float all = 1e-20f;
                for (const C &t : m_turns) {
                    square += t * t / (std::abs(t) + 1e-20f);
                    all += std::abs(t);
                }
                // Noise beside the beginning or end of a signal is not part of it.
                float here = 0;
                for (int k = -2; k <= 2; ++k) here += std::abs(m_turns[size_t(kAround + k)]);
                const float quality = here / 5 < .15f * all / float(m_turns.size()) ? 0 : std::abs(square) / all, off = std::arg(square) / 2;
                bit((m_turns[kAround] * std::polar(1.f, -off)).real() > 0, quality, out);
                if (quality > .5f) m_tone += .004 * double(off) * kBaud / (2 * kPi);
            }
            // Where the strength is greatest, near the next symbol
            const double now = double(m_count) - double(m_y.size()) + m_next;
            const double best = -std::arg(m_timing) / (2 * kPi) * kPerSymbol;
            const double off = std::remainder(best - now, double(kPerSymbol));
            m_next += kPerSymbol + std::clamp(off * .2, -1., 1.);
        }
        if (const int spent = int(m_next) - 2 * kPerSymbol; spent > 0) {
            m_y.erase(m_y.begin(), m_y.begin() + spent);
            m_next -= spent;
        }
    }
    m_in.erase(m_in.begin(), m_in.begin() + std::ptrdiff_t(at));
}

void Psk31Demodulator::symbol(C y)
{
    m_turns.push_back(y * std::conj(m_last));
    if (m_turns.size() > 2 * kAround + 1) m_turns.pop_front();
    m_last = y;
}

void Psk31Demodulator::bit(bool one, float quality, std::vector<Char> &out)
{
    if (!one && !m_length) return;              // idle: reversals only
    m_bits = (m_bits << 1 | unsigned(one)) & 0xffff;
    ++m_length;
    m_quality += quality;
    if (m_bits & 3) return;
    const int c = m_length > 12 ? -1 : varicode::character(m_bits >> 2);
    out.push_back({c < 0 ? '\0' : char(c), m_quality / float(m_length)});
    m_bits = 0;
    m_length = 0;
    m_quality = 0;
}
