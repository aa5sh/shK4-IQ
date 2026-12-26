#pragma once
#include "dsp/Fft.h"
#include "net/IqProtocol.h"
#include <memory>
#include <utility>
#include <vector>

struct PskCandidate {
    double hz;
    float snrDb;                // in 500 Hz
};

// Finds BPSK31 in a receiver's span. Squared, its reversals are gone and a steady line is left, with one
// at the symbol rate to each side.
class PskFinder {
public:
    // Appends to the analysis. True about once a second, with `found` renewed, strongest first.
    bool process(const IqFrame &frame, bool everywhere, std::vector<PskCandidate> &found);
    void reset();
    static const std::vector<std::pair<int, int>> &usual();     // where PSK31 gathers, in kHz
private:
    using C = std::complex<float>;
    static constexpr int kHistory = 512;        // rows; 5.5 s
    void evaluate(std::vector<PskCandidate> &found);
    std::unique_ptr<Fft> m_fft;
    Fft m_across{kHistory};
    std::vector<float> m_window, m_average;     // the last: power, by bin
    std::vector<C> m_in, m_work, m_history;     // the last by bin searched, then by row
    std::vector<int> m_bins;                    // those searched, lowest first
    int m_n = 0, m_rate = 0, m_rows = 0;
    qint64 m_center = 0;
    bool m_everywhere = false;
};
