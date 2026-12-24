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
    // Times the keying after averaging over a set length. Short ones follow fast
    // sending, long ones find slow sending in noise.
    struct Keying {
        std::vector<float> recent;
        size_t at = 0;
        double sum = 0;
        float floor = 0, peak = 0, peakBefore = 0;      // key-up and key-down levels
        bool down = false;
        int run = 0;
        std::deque<int> marks, gaps;                    // lengths in audio samples
        void add(float level, int rate);
        // The share of what was heard that sending at `wpm` explains.
        double fit(int rate, int &wpm) const;
    };
    int m_iqRate, m_audioRate, m_decimate;
    double m_tone, m_phase = 0, m_tonePhase = 0;
    std::vector<float> m_coarse, m_fine;
    std::vector<C> m_mixed, m_slow;
    float m_level = 0;
    Keying m_keying[3];
};
