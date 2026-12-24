#pragma once
#include "dsp/Fft.h"
#include "net/IqProtocol.h"
#include <functional>

struct SpectrumRow {
    int channel = 0;
    int bits = 0;
    int rate = 0;
    qint64 centerHz = 0;
    qint64 utcMs = 0;           // when it was received, ms since the epoch; 0 = unknown
    float clipped = 0;          // share of the I and Q values the radio had to clip
    std::vector<float> db;      // low to high frequency; 0 dB = amplitude 1.0

    double binHz() const { return double(rate) / double(db.size()); }
    double lowEdgeHz() const { return double(centerHz) - rate / 2.0 - binHz() / 2; }
};
using SpectrumRowPtr = std::shared_ptr<const SpectrumRow>;
Q_DECLARE_METATYPE(SpectrumRowPtr)

// Turns one receiver's I/Q into power spectra at a steady row rate. All samples
// contribute: overlapped transforms are power-averaged into each row.
class SpectrumAnalyzer {
public:
    using Sink = std::function<void(const SpectrumRowPtr &)>;
    SpectrumAnalyzer(int fftSize, int rowsPerSecond) { configure(fftSize, rowsPerSecond); }
    void configure(int fftSize, int rowsPerSecond);
    void process(const IqFrame &frame, const Sink &sink);
    void reset();
private:
    Fft m_fft{2};
    int m_rows = 30;
    std::vector<float> m_window, m_power;
    double m_norm = 1;
    std::vector<std::complex<float>> m_input, m_work;
    int m_rate = 0, m_averaged = 0, m_sinceRow = 0;
    qint64 m_center = 0;
    quint32 m_clips = 0;
};
