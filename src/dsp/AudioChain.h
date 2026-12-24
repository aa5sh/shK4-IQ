#pragma once
#include "dsp/Demodulator.h"
#include "dsp/NoiseReducer.h"
#include <deque>

// I/Q frames in, listening-level 48 kHz mono out.
//
// The AGC measures the signal before noise reduction and is applied after it,
// time-aligned. That way it neither feeds the reducer a moving noise floor nor
// turns the noise back up once it has been removed.
class AudioChain {
public:
    void setTuning(const Tuning &t) { m_demod.setTuning(t); }
    void setNoiseReduction(NrMethod method, float strength);
    bool process(const IqFrame &frame, std::vector<float> &out);
private:
    float agc(float x);
    Demodulator m_demod;
    NrMethod m_method = NrMethod::Off;
    std::unique_ptr<NoiseReducer> m_nr;
    std::vector<float> m_audio, m_scale;
    std::deque<float> m_gain;               // AGC gain delayed by the reducer's latency
    float m_envelope = 1e-3f, m_level = 0, m_fade = 0;
    int m_hang = 0;
};
