#pragma once
#include <QtGlobal>
#include <algorithm>

// The K4's amateur bands, and where to go the first time a band is chosen.
struct Band {
    const char *name;
    qint64 low, high, cw, voice;
};
inline constexpr Band kBands[] = {
    {"160", 1800000, 2000000, 1820000, 1900000},     {"80", 3500000, 4000000, 3530000, 3800000},
    {"60", 5250000, 5450000, 5354000, 5354000},      {"40", 7000000, 7300000, 7030000, 7200000},
    {"30", 10100000, 10150000, 10110000, 10110000},  {"20", 14000000, 14350000, 14030000, 14250000},
    {"17", 18068000, 18168000, 18080000, 18140000},  {"15", 21000000, 21450000, 21030000, 21300000},
    {"12", 24890000, 24990000, 24900000, 24950000},  {"10", 28000000, 29700000, 28030000, 28400000},
    {"6", 50000000, 54000000, 50090000, 50125000}};
inline constexpr int kBandCount = int(sizeof kBands / sizeof *kBands);

inline int bandOf(qint64 hz)
{
    for (int i = 0; i < kBandCount; ++i)
        if (hz >= kBands[i].low && hz <= kBands[i].high) return i;
    return -1;
}

// Where the middle of a received span should be so that as little of it as possible is outside the VFO's band: in
// the middle of a band that fits, otherwise no further out than puts the edge of the span on the edge of the band.
inline qint64 centerInBand(qint64 vfoHz, qint64 centerHz, int rate)
{
    const int band = bandOf(vfoHz);
    if (band < 0) return centerHz;
    const Band &b = kBands[band];
    const qint64 half = qint64(rate) * 23 / 48;        // the K4's filter takes the outermost 2 % on each side
    if (2 * half >= b.high - b.low) return (b.low + b.high) / 2;
    return std::clamp(centerHz, b.low + half, b.high - half);
}
