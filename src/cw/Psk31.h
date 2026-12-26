#pragma once
#include <complex>
#include <deque>
#include <span>
#include <vector>

// PSK31's alphabet: the shorter the more often it is used, and never with two zeros in a row.
namespace varicode {
const char *of(int ascii);                      // as "1011"
int character(unsigned bits);                   // -1 if there is none
}

// Reads one BPSK31 signal from 12 kHz audio.
class Psk31Demodulator {
public:
    static constexpr double kBaud = 31.25;
    struct Char { char c; float quality; };     // 0 to 1; c is 0 for a code that does not exist
    explicit Psk31Demodulator(double toneHz);
    void process(std::span<const float> audio, std::vector<Char> &out);
    double toneHz() const { return m_tone; }    // follows the signal
private:
    using C = std::complex<float>;
    static constexpr int kSlow = 24, kPerSymbol = 16;       // decimation from 12 kHz, and what it leaves
    static constexpr int kAhead = 32, kAround = 16;         // symbols
    void symbol(C y);
    void bit(bool one, float quality, std::vector<Char> &out);
    double m_tone, m_phase = 0;
    std::vector<float> m_filter;
    std::vector<C> m_in;                        // mixed to 0 Hz
    std::deque<C> m_y;                          // filtered, kPerSymbol to the symbol
    double m_next = 0;                          // in m_y, of the next symbol
    long long m_count = 0;                      // samples of m_y so far, and the timing they show
    std::complex<double> m_timing;
    C m_last;
    std::deque<C> m_turns;                      // from symbol to symbol
    unsigned m_bits = 0;
    float m_quality = 0;
    int m_length = 0;
};
