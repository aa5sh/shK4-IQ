#pragma once
#include <QList>
#include <QMetaType>
#include <QString>

enum class SkimMode { Cw, Rtty, Ft8, Ft4, Psk31 };

// One station heard by the skimmer.
struct SkimmerSpot {
    qint64 hz = 0;              // the signal's own frequency; for RTTY, its mark; for PSK31, its middle
    QString call, text;         // call is empty until one has been read
    bool cq = false, active = false;
    int wpm = 0, snrDb = 0;     // wpm 0 = unknown; SNR in 500 Hz, for FT8 and FT4 in 2500 Hz
    bool known = false;         // in Super Check Partial
    qint64 heardMs = 0;         // wall clock, ms since the epoch
    qint64 slotMs = 0;          // in FT8 and FT4: when the message began
    SkimMode mode = SkimMode::Cw;
    qint64 dialHz = 0;          // where the VFO goes for it, if not to hz
    quint64 id = 0;             // in CW: the same for as long as the signal is followed
    qint64 typed = 0;           // in CW: how long its text has become, of which `text` is the end

    bool slotted() const { return mode == SkimMode::Ft8 || mode == SkimMode::Ft4; }
    qint64 tuneHz() const { return dialHz ? dialHz : hz; }
    // The callsign can be trusted: FT8 and FT4 messages carry a checksum.
    bool sure() const { return known || slotted(); }
    QString modeName() const
    {
        static constexpr const char *kNames[] = {"CW", "RTTY", "FT8", "FT4", "PSK31"};
        return QString::fromLatin1(kNames[int(mode)]);
    }
};
Q_DECLARE_METATYPE(SkimmerSpot)
