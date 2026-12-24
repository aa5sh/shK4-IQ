#pragma once
#include "dsp/Fft.h"
#include "net/IqProtocol.h"
#include <memory>
#include <vector>

struct RttyCandidate {
    double hz;                  // halfway between mark and space
    float snrDb;                // in 500 Hz
};

// Finds RTTY anywhere in a receiver's span: two tones 170 Hz apart that take turns.
class RttyFinder {
public:
    static constexpr double kShift = 170;
    // Appends to the analysis. True about once a second, with `found` renewed, strongest first.
    bool process(const IqFrame &frame, std::vector<RttyCandidate> &found);
    void reset();
private:
    static constexpr int kHistory = 320;        // rows; 3 to 4 s
    void evaluate(std::vector<RttyCandidate> &found);
    std::unique_ptr<Fft> m_fft;
    std::vector<float> m_window;
    std::vector<std::complex<float>> m_in, m_work;
    std::vector<float> m_history, m_average;    // power; by bin, then by row
    int m_n = 0, m_rate = 0, m_rows = 0;
    qint64 m_center = 0;
};
