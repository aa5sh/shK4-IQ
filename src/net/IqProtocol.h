#pragma once
#include <QByteArray>
#include <QMetaType>
#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>
#include <optional>
#include <vector>

// One block of receive I/Q; the length varies, in multiples of 8 samples. This is the hand-off point for every consumer:
// the spectrum today, demodulation and noise reduction later.
struct IqFrame {
    int channel = 0;              // 0 = MAIN, 1 = SUB
    int bits = 16;
    int rate = 0;                 // complex samples per second
    qint64 centerHz = 0;
    quint64 sequence = 0;
    quint64 timestampNs = 0;      // K4 monotonic clock
    qint64 utcMs = 0;             // about when it was received, ms since the epoch; 0 = unknown
    quint32 clips = 0;
    bool discontinuity = false;   // samples do not follow the previous frame
    std::vector<std::complex<float>> samples;
    QByteArray raw;               // header and payload as received, for recording
};

// Turns the K4's clock into the time of day. Blocks can only arrive late, so the least delay seen is the truest.
class StreamTime {
public:
    qint64 utcMs(quint64 stampNs, qint64 wallMs)
    {
        const double stamp = double(stampNs) * 1e-6, offset = double(wallMs) - stamp;
        const double drift = m_set ? std::max(0., stamp - m_last) * 2e-4 : 0;       // clocks run apart a little
        m_offset = m_set && std::abs(offset - m_offset) < 5000 ? std::min(offset, m_offset + drift) : offset;
        m_last = stamp;
        m_set = true;
        return qint64(stamp + m_offset);
    }
private:
    double m_offset = 0, m_last = 0;
    bool m_set = false;
};
using IqFramePtr = std::shared_ptr<const IqFrame>;
Q_DECLARE_METATYPE(IqFramePtr)

namespace IqProtocol {
constexpr int kHeaderSize = 44;
constexpr quint16 kDefaultPort = 10484;
inline const QByteArray kAlpn = QByteArrayLiteral("k4iq-scram-1");

struct Header {
    int channel, width;
    bool discontinuity;
    int rate;
    qint64 centerHz;
    quint64 sequence, timestampNs;
    int payloadBytes;
    quint32 clips;
};

// Returns nullopt if the bytes are not a valid K4-IQ header.
std::optional<Header> parseHeader(const char *p);
// Little-endian interleaved I,Q. Scaled so 1.0 is 16-bit full scale at the
// K4-IQ "Normal" gain, whatever the sample width, so levels stay comparable.
std::vector<std::complex<float>> decode(int width, const char *p, int bytes);
// raw is the header with its payload.
std::shared_ptr<IqFrame> makeFrame(const Header &h, const QByteArray &raw);
}
