#pragma once
#include "dsp/AudioSpectrum.h"
#include "dsp/Demodulator.h"
#include "dsp/Equalizer.h"
#include "dsp/LoudnessMatch.h"
#include "dsp/NoiseBlanker.h"
#include "dsp/NoiseReducer.h"
#include <deque>
#include <future>
#include <optional>
#include <utility>

struct AudioDynamics {
    int hangMs = 250, releaseMs = 500, blankerTailUs = 50;
};

// I/Q frames in, listening-level 48 kHz mono out.
//
// The AGC measures the signal before noise reduction and is applied after it,
// time-aligned. That way it neither feeds the reducer a moving noise floor nor
// turns the noise back up once it has been removed.
class AudioChain {
public:
    void setTuning(const Tuning &t) { m_demod.setTuning(t); }
    void setTones(const ToneSettings &s) { m_demod.tones().set(s); }
    const ToneFilters &tones() { return m_demod.tones(); }
    // A method that is slow to load takes over once it is ready. Until then the
    // previous one carries on.
    void setNoiseReduction(NrMethod method, float strength, bool cw = false, float postFilterBeta = 0);
    bool reductionFailed() const { return m_failed; }
    bool reductionLoading() const { return !m_failed && m_current != m_wanted; }
    void resetOnNextFrame() { m_resetPending = true; }
    NrMethod activeMethod() const { return m_current.method; }
    void setDynamics(const AudioDynamics &settings);
    void setNoiseBlanker(bool on, float level);
    void setEqualizer(const EqSettings &s) { m_equalizer.set(s); }
    // Holds the audio back by 30 ms, so that the start of a signal is not lost.
    void setSquelch(bool on, float thresholdDb);
    // For the equalizer and the audio spectrum. Measured only while wanted.
    void setWatched(bool on) { m_watched = on; }
    std::optional<AudioLevels> takeLevels() { return std::exchange(m_levels, {}); }
    // Fraction of the I/Q being muted; 0 when the blanker is off.
    float blanked() const { return m_blank ? m_blanker.activity() : 0; }
    // plain gets the same without noise reduction, equalizer and squelch, sample for sample in step with out.
    bool process(const IqFrame &frame, std::vector<float> &out, std::vector<float> *plain = nullptr);
    // Its two halves, with diversity in between: up to the tuned I/Q at 48 kHz, and on from there.
    bool tune(const IqFrame &frame, std::vector<std::complex<float>> &base);
    void hear(std::vector<std::complex<float>> &base, std::vector<float> &out, std::vector<float> *plain = nullptr);
private:
    float agc(float x);
    void finish(std::vector<float> &out, std::vector<float> *plain);
    std::vector<float> *opening() { return m_demod.squelch().on() || m_watched ? &m_opening : nullptr; }
    const IqFrame &blank(const IqFrame &input);
    struct Request {
        NrMethod method = NrMethod::Off;
        bool cw = false;
        bool operator==(const Request &) const = default;
    };
    void updateReduction();
    void install(Request method, std::unique_ptr<NoiseReducer> nr);
    NoiseBlanker m_blanker;
    bool m_blank = false;
    IqFrame m_work;
    Demodulator m_demod;
    Request m_current, m_wanted, m_pending;
    void resetStream();
    bool m_resetPending = false;
    bool m_failed = false;
    float m_strength = .5f, m_postFilterBeta = 0;
    std::future<std::unique_ptr<NoiseReducer>> m_loading;
    std::unique_ptr<NoiseReducer> m_nr;
    LoudnessMatch m_match;
    std::vector<float> m_audio, m_dry, m_scale, m_opening;
    std::deque<float> m_gain, m_late, m_open;   // AGC gain, audio and squelch, delayed by the reducer's latency
    static constexpr int kLookAhead = Demodulator::kRate * 3 / 100;
    std::deque<std::pair<float, float>> m_held; // out and plain, while the squelch is on
    Equalizer m_equalizer;
    float m_gate = 1;
    bool m_watched = false;
    AudioSpectrum m_before, m_after;
    std::optional<AudioLevels> m_levels;
    float m_envelope = 1e-3f, m_level = 0, m_fade = 0;
    int m_hang = 0, m_holdSamples = Demodulator::kRate / 4;
    float m_releaseSamples = .5f * Demodulator::kRate;
};
