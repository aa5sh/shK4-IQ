#pragma once
#include <complex>
#include <deque>
#include <vector>

// Cuts one signal out of the I/Q: mixes it down, filters it to +-100 Hz and
// returns it as audio at a set tone and level. Also times the keying.
class SkimChannel {
public:
    SkimChannel(int iqRate, int audioRate, double toneHz);
    // `offsetHz` is the signal's distance from the center of the I/Q.
    void process(const std::complex<float> *x, size_t n, double offsetHz, std::vector<float> &audio);
    int wpm() const;                    // 0 until enough has been heard
private:
    using C = std::complex<float>;
    void key(float level);
    int m_iqRate, m_audioRate, m_decimate;
    double m_tone, m_phase = 0, m_tonePhase = 0;
    std::vector<float> m_coarse, m_fine;
    std::vector<C> m_mixed, m_slow;
    float m_level = 0, m_smooth = 0;
    float m_peak = 0, m_peakBefore = 0; // the key-down level that timing goes by
    bool m_down = false;
    int m_run = 0;
    std::deque<int> m_marks, m_gaps;    // lengths in audio samples
};
