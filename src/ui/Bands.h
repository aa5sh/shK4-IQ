#pragma once
#include <QtGlobal>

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
