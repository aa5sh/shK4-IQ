#pragma once
#include <complex>
#include <vector>

// Cuts a slice out of the I/Q and returns it as 12 kHz audio, as a receiver on USB would.
class AudioChannel {
public:
    static constexpr int kRate = 12000;
    // The slice is halfWidthHz to each side of `toneHz` in the audio.
    AudioChannel(int iqRate, double toneHz, double halfWidthHz);
    // `offsetHz` is the slice's middle, from the center of the I/Q.
    void process(const std::complex<float> *x, size_t n, double offsetHz, std::vector<float> &audio);
private:
    using C = std::complex<float>;
    int m_iqRate, m_decimate;
    double m_phase = 0;
    C m_tone{1, 0}, m_turn;
    std::vector<float> m_coarse, m_fine;
    std::vector<C> m_mixed, m_slow;
};
