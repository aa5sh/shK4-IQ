#pragma once
#include "dsp/Fft.h"
#include "net/IqProtocol.h"
#include <functional>
#include <deque>

// Wideband impulse blanker. Runs ahead of both the spectrum and the audio.
//
// Finding pulses: each short block is divided, bin by bin, by the recent
// average spectrum. Every steady signal, however strong, shrinks to the level
// of the noise. Each bin is also capped, so a signal that suddenly appears in a
// few bins cannot look like a pulse; only something that lifts the whole span
// at one instant can. Back in the time domain such pulses stand far above the
// rest.
//
// Repairing them: the few damaged samples are replaced by the values that best
// fit an autoregressive model of the span (Janssen et al., 1986). Signals
// carry on through the gap, where muting would splatter the strong ones.
class WidebandBlanker {
public:
    using Sink = std::function<void(const IqFramePtr &)>;
    void setLevel(float zeroToOne);         // 0 = only strong pulses, 1 = most eager
    // Emits the repaired stream a few milliseconds late, in frames of varying
    // length. No samples are lost or added.
    void process(const IqFrame &frame, const Sink &sink);
    void discard();                         // seek or switch source
    void flush(const Sink &sink);           // emits what is held back, and resets
    quint64 pulses() const { return m_pulses; }

private:
    using C = std::complex<float>;
    using D = std::complex<double>;
    void configure(const IqFrame &frame);
    void whiten();
    void detect();
    void repair(int first, int last);       // inclusive
    bool widen(int &first, int &last) const;
    void learnSpectrum();
    void fitModel();
    void emitUpTo(int end, const Sink &sink);
    void compact();

    float m_threshold = 36;                 // power ratio
    int m_rate = 0, m_n = 0, m_hop = 0, m_order = 0, m_guard = 0, m_back = 0, m_maxLength = 0;
    Fft m_fft{2};
    std::vector<float> m_window, m_psd, m_sorted;
    std::vector<C> m_work;
    // Positions below index these two, which cover the same samples.
    std::vector<C> m_x, m_residual;
    int m_fftAt = 0, m_scanAt = 0, m_learnAt = 0, m_emitAt = 0;
    int m_learned = 0;
    float m_floor = 0, m_variance = 0;
    bool m_modelStale = true, m_first = true;
    std::vector<D> m_a, m_b;                // model coefficients and their autocorrelation
    double m_error = 0;                     // the model's usual prediction error, as power
    IqFrame m_meta;
    struct Stamp { quint64 ns, sequence; qint64 utc; int samples, used; };
    std::deque<Stamp> m_stamps;
    quint64 m_pulses = 0;
};
