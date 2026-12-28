#pragma once
#include <array>

// One band of the parametric equalizer. Cuts have no gain.
struct EqBand {
    enum Type { LowCut, LowShelf, Peak, HighShelf, HighCut };
    int type = Peak;
    double hz = 1000, gainDb = 0, q = 1;
    bool operator==(const EqBand &) const = default;
    bool hasGain() const { return type != LowCut && type != HighCut; }
};

struct EqSettings {
    static constexpr double kMinHz = 50, kMaxHz = 8000, kMaxGain = 18, kMinQ = .3, kMaxQ = 10;
    bool on = false;
    std::array<EqBand, 5> bands{EqBand{EqBand::LowShelf, 200, 0, .7}, EqBand{EqBand::Peak, 500, 0, 1},
                                EqBand{EqBand::Peak, 1200, 0, 1}, EqBand{EqBand::Peak, 2200, 0, 1},
                                EqBand{EqBand::HighShelf, 3000, 0, .7}};
    bool operator==(const EqSettings &) const = default;
    double responseDb(double hz) const;     // of all bands, whether on or not
};

// Second-order filters after Robert Bristow-Johnson's cookbook, and a limiter, so
// that lifting a band does not distort. Switches on and off without a click.
class Equalizer {
public:
    static constexpr int kRate = 48000;
    void reset()
    {
        for (auto &s : m_sections) s.z1 = s.z2 = 0;
        m_mix = m_peak = 0;
    }
    void set(const EqSettings &s);
    float process(float x);
    struct Coefficients { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    static Coefficients design(const EqBand &b);
private:
    struct Section { Coefficients c; double z1 = 0, z2 = 0; };
    EqSettings m_settings;
    std::array<Section, 5> m_sections;
    float m_mix = 0, m_peak = 0;
};
