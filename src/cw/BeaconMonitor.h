#pragma once
#include "net/IqProtocol.h"
#include <QObject>

// The NCDXF/IARU beacons: 18 of them take turns on five frequencies, 10 seconds each, by the clock.
// https://www.ncdxf.org/beacon/
namespace beacons {
struct Beacon { const char *call, *place, *region; };
inline constexpr Beacon kBeacons[] = {
    {"4U1UN", "New York", "North America"}, {"VE8AT", "Arctic Canada", "North America"}, {"W6WX", "California", "North America"},
    {"KH6RS", "Hawaii", "Pacific"},         {"ZL6B", "New Zealand", "Pacific"},          {"VK6RBP", "W Australia", "Pacific"},
    {"JA2IGY", "Japan", "Asia"},            {"RR9O", "Siberia", "Asia"},                 {"VR2B", "Hong Kong", "Asia"},
    {"4S7B", "Sri Lanka", "Asia"},          {"ZS6DN", "South Africa", "Africa"},         {"5Z4B", "Kenya", "Africa"},
    {"4X6TU", "Israel", "Middle East"},     {"OH2B", "Finland", "Europe"},               {"CS3B", "Madeira", "Atlantic"},
    {"LU4AA", "Argentina", "South America"}, {"OA4B", "Peru", "South America"},          {"YV5B", "Venezuela", "South America"}};
inline constexpr int kCount = 18, kBands = 5;
inline constexpr qint64 kHz[kBands] = {14100000, 18110000, 21150000, 24930000, 28200000};
inline constexpr const char *kBandNames[kBands] = {"20", "17", "15", "12", "10"};
inline constexpr int kSlotMs = 10000;

inline int sending(int band, qint64 utcMs) { return int(((utcMs / kSlotMs - band) % kCount + kCount) % kCount); }
// The beacon band in the middle part of a span, or -1.
inline int bandIn(qint64 centerHz, int rate)
{
    for (int b = 0; b < kBands; ++b)
        if (std::abs(kHz[b] - centerHz) < rate * .45) return b;
    return -1;
}
}

struct BeaconReport {
    int beacon = 0, band = 0;
    qint64 utcMs = 0;               // when its turn began
    bool heard = false;
    float snr = 0;                  // dB in 500 Hz, of the callsign
    int dashes = 0;                 // of the four, at 100, 10, 1 and 0.1 W, how many were heard in a row
    int lateMs = 0;                 // against this computer's clock
};
Q_DECLARE_METATYPE(BeaconReport)

// Listens for the beacon whose turn it is, on whatever beacon band each receiver has in its span.
// It looks for the keying of the very callsign that is due, so other signals there do not count.
class BeaconMonitor : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static constexpr int kRate = 500;                           // of the slices judged
    static constexpr int kEarlyMs = 800, kLateMs = 1600;        // the slice reaches this far beyond the turn
    // x: a slice around the beacon frequency, from kEarlyMs before its turn to kLateMs after it.
    static BeaconReport judge(const std::complex<float> *x, size_t n, int beacon);
    // When the callsign has its key down, in ms from the start.
    static std::vector<std::pair<double, double>> keying(int beacon);
public slots:
    void setOn(bool on);
    void process(const IqFramePtr &frame);
signals:
    void reported(const BeaconReport &report);
private:
    using C = std::complex<float>;
    struct Ear {
        int rate = 0, band = -1;
        qint64 center = 0, slot = 0;
        double phase = 0, startMs = 0;                          // when slice[0] was received
        size_t fed = 0;                                         // samples since then
        size_t dropped = 0;                                     // of the slice, already judged
        std::vector<float> coarse;
        std::vector<C> mixed, middle, slice;
    };
    bool m_on = false;
    Ear m_ear[2];
    std::vector<float> m_fine;
};
