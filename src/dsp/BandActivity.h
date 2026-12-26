#pragma once
#include "net/Bands.h"
#include <QByteArray>
#include <map>
#include <vector>

// How strong the signals were on each band, minute by minute, over the last day.
// Fed with what ClearFrequency finds above the noise, from both receivers.
class BandActivity {
public:
    static constexpr int kCell = 500;           // Hz
    static constexpr int kKept = 24 * 60;       // minutes
    struct Minute {
        qint32 first = 0;                       // number of the first cell: it starts at first * kCell
        QByteArray level;                       // 0 = not listened to, 1 = nothing heard, else 1 + dB over the noise
        int at(qint64 cell) const { return cell < first || cell >= first + level.size() ? 0 : quint8(level[cell - first]); }
        double busy() const;                    // share in use of what was listened to, or -1
    };
    using Minutes = std::map<qint64, Minute>;   // by minutes since the epoch

    // One stretch of listening: power over the noise in cells of cellHz from firstHz, and which of them are signals.
    void add(qint64 utcMs, qint64 firstHz, int cellHz, const std::vector<float> &over, const std::vector<bool> &heard);
    // Brings the minute under way up to date, too.
    const Minutes &minutes(int band);
    QByteArray save();
    bool load(const QByteArray &data, qint64 nowMs);        // adds to what is there; false if it is not such data
private:
    struct Cell { float power = 0; int heard = 0, listened = 0; };
    struct Now { qint64 minute = -1, first = 0; std::vector<Cell> cells; };
    void settle(int band);
    void put(int band, qint64 minute, const Minute &m);
    Minutes m_minutes[kBandCount];
    Now m_now[kBandCount];
};
