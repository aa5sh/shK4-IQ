#pragma once
#include <complex>
#include <vector>

// Impulse noise blanker for raw I/Q. It has to run before any narrow filter:
// at the full stream rate a spark or line-noise pulse lasts tens of
// microseconds and can be cut out, but a voice filter smears it into
// milliseconds. Detects on the envelope of the whole span and mutes each pulse
// with short raised-cosine edges.
class NoiseBlanker {
public:
    using C = std::complex<float>;
    // 0 = only the strongest pulses, 1 = most eager.
    void setLevel(float zeroToOne);
    void setTail(int us);
    void reset() { m_rate = 0; }
    // In place. The output is delayed by a fraction of a millisecond.
    void process(C *x, size_t n, int rate);
    // Fraction of recent samples muted.
    float activity() const { return m_activity; }
private:
    void configure(int rate);
    float m_threshold = 6;
    int m_rate = 0, m_tailUs = 50;
    std::vector<C> m_delay;
    std::vector<float> m_edge;      // gain while ramping, 1 down to 0
    size_t m_at = 0;
    float m_average = 0, m_track = 0, m_activity = 0;
    int m_hold = 0, m_holdSamples = 0, m_over = 0, m_maxOver = 0, m_ramp = 0, m_settle = 0;
};
