#pragma once
#include "dsp/Fft.h"
#include "net/IqProtocol.h"
#include <memory>
#include <vector>

struct CwCandidate {
    double hz;
    float snrDb;        // key-down power against the noise in 500 Hz
};

// Finds narrow signals that switch on and off like Morse, across a receiver's
// whole span. Steady carriers, voice and FT8 are passed over.
class SignalFinder {
public:
    // Appends to the analysis. True about once a second, with `found` renewed,
    // strongest first.
    bool process(const IqFrame &frame, std::vector<CwCandidate> &found);
    void setCwSegmentsOnly(bool on) { m_segmentsOnly = on; }
    void reset();
    static bool inCwSegment(double hz);
private:
    static constexpr int kRowsPerSecond = 47, kHistory = 256;   // 5.5 s
    void evaluate(std::vector<CwCandidate> &found);
    std::unique_ptr<Fft> m_fft;
    std::vector<float> m_window;
    std::vector<std::complex<float>> m_in, m_work;
    std::vector<float> m_average, m_history;    // power by bin; history is kHistory rows
    int m_n = 0, m_rate = 0, m_rows = 0;
    qint64 m_center = 0;
    bool m_segmentsOnly = true;
};
