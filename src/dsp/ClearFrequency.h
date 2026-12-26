#pragma once
#include "dsp/SpectrumAnalyzer.h"
#include <optional>
#include <utility>
#include <vector>

struct ClearSpot {
    qint64 hz = 0;              // where the VFO goes
    int quietSeconds = 0;       // nothing was heard there for this long
    int roomHz = 0;             // to the nearest signal beside what a transmission would take up
    bool operator==(const ClearSpot &) const = default;
};

// Remembers when each part of one receiver's span was last heard in use, and from
// that finds room to call CQ. It knows only what the antenna hears: a station too
// weak here, or one that listens just then, is missed.
class ClearFrequency {
public:
    static constexpr int kNeeded = 10;          // seconds to listen before anything is suggested
    // True each half second, when `over` and `heard` are new.
    bool add(const SpectrumRow &row);
    static constexpr int kCell = 100;           // Hz
    qint64 firstHz() const { return m_first * kCell; }
    const std::vector<float> &over() const { return m_over; }       // power over the noise in each cell
    const std::vector<bool> &heard() const { return m_heard; }      // whether that is a signal
    void reset();

    struct Query {
        int mode = 0;                           // K4 MD value
        qint64 nearHz = 0;                      // of two alike, the closer one
        std::vector<qint64> shown;              // preferred to others hardly better, so that they stay
        std::vector<qint64> spotted;            // stations others hear, if this receiver does not
        std::optional<std::pair<int, int>> passband;    // of the VFO, for the data modes
    };
    // Best first, no two closer than stations should be.
    std::vector<ClearSpot> find(const Query &q, size_t most = 6) const;
    // Of one frequency; nullopt if it is outside the span or not listened to for long enough.
    std::optional<ClearSpot> check(qint64 hz, const Query &q) const;
    // Seconds listened to the whole span so far, up to kNeeded.
    int listened() const;
    // What a transmission takes up, relative to the VFO; nullopt for FM and unknown modes.
    static std::optional<std::pair<int, int>> width(const Query &q);
    // Whether that lies where the band plan has this kind of mode, and clear of the
    // frequencies that are kept for something else.
    static bool allowed(qint64 hz, const Query &q);
    // Whether any of the span is.
    bool anyAllowed(const Query &q) const;
private:
    struct Cell {
        float power = 0;                        // sum over the stretch under way
        float excess = 0;                       // over the noise, averaged over about 10 s
        float seconds = 0;                      // listened to
        float quiet = 0;                        // since something was heard, or listening began
    };
    void place(double center, int rate);
    void finish();
    std::optional<ClearSpot> judge(qint64 hz, std::pair<int, int> width, float &faint) const;
    std::vector<Cell> m_cells;
    std::vector<float> m_over;
    std::vector<bool> m_heard;
    qint64 m_first = 0;                         // number of the first cell: it starts at m_first * kCell
    double m_center = 0;
    int m_rate = 0;
    qint64 m_utcMs = 0;
    double m_stretch = 0;                       // seconds
};
