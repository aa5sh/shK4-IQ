#pragma once
#include <QMetaType>
#include <memory>

enum class NrMethod { Off, Spectral, RnNoise, SpecBleach, DeepFilter, NnrStandard, NnrPremium, Mnr };
Q_DECLARE_METATYPE(NrMethod)

// One noise reduction method on mono 48 kHz audio. To add another, implement
// this interface and extend create(), label() and allNrMethods.
class NoiseReducer {
public:
    virtual ~NoiseReducer() = default;
    // In place. Output is the input delayed by latency() samples.
    // Expects speech at an RMS level around 0.05.
    virtual void process(float *x, int n) = 0;
    virtual int latency() const = 0;
    virtual void setStrength(float zeroToOne) = 0;
    virtual void setPostFilterBeta(float) {}   // DeepFilterNet3 only

    // Can take a while (DeepFilter loads its model), so not for time-critical
    // threads. Null for Off and for methods this build does not include.
    static std::unique_ptr<NoiseReducer> create(NrMethod m, bool cw = false);
    static bool nnr(NrMethod m) { return m == NrMethod::NnrStandard || m == NrMethod::NnrPremium; }
    static bool available(NrMethod m);
    static const char *label(NrMethod m);
    // Trained on speech alone. Measured: these remove a CW tone with the noise.
    static bool speechOnly(NrMethod m) { return m == NrMethod::RnNoise || m == NrMethod::DeepFilter; }
};
inline constexpr NrMethod allNrMethods[] = {NrMethod::Off, NrMethod::Spectral, NrMethod::RnNoise,
                                            NrMethod::SpecBleach, NrMethod::DeepFilter,
                                            NrMethod::NnrStandard, NrMethod::NnrPremium, NrMethod::Mnr};
