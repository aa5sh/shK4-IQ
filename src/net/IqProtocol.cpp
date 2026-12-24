#include "net/IqProtocol.h"
#include <QtEndian>
#include <cstring>

namespace IqProtocol {

std::optional<Header> parseHeader(const char *p)
{
    if (std::memcmp(p, "K4IQ", 4) != 0)
        return {};
    Header h;
    h.channel = quint8(p[4]);
    h.width = quint8(p[5]);
    h.discontinuity = qFromLittleEndian<quint16>(p + 6) & 1;
    h.rate = int(qFromLittleEndian<quint32>(p + 8));
    h.centerHz = qint64(qFromLittleEndian<quint64>(p + 12));
    h.sequence = qFromLittleEndian<quint64>(p + 20);
    h.timestampNs = qFromLittleEndian<quint64>(p + 28);
    const quint32 n = qFromLittleEndian<quint32>(p + 36);
    h.clips = qFromLittleEndian<quint32>(p + 40);

    if (h.channel > 1 || h.width < 2 || h.width > 4)
        return {};
    if (h.rate != 48000 && h.rate != 96000 && h.rate != 192000 && h.rate != 384000)
        return {};
    const quint32 w = quint32(h.width);
    if (n != 2048 * w && n != 4096 * w && n != 8192 * w)
        return {};
    h.payloadBytes = int(n);
    return h;
}

std::vector<std::complex<float>> decode(int width, const char *p, int bytes)
{
    const float scale = width == 2 ? 1.f / 32768.f : 1.f / 1048576.f;
    auto value = [&](const char *q) -> float {
        switch (width) {
        case 2: return scale * float(qFromLittleEndian<qint16>(q));
        case 3: {
            const quint32 u = quint32(quint8(q[0])) << 8 | quint32(quint8(q[1])) << 16
                            | quint32(quint8(q[2])) << 24;
            return scale * float(qint32(u) >> 8);
        }
        default: return scale * float(qFromLittleEndian<qint32>(q));
        }
    };
    std::vector<std::complex<float>> out(size_t(bytes / (2 * width)));
    for (auto &z : out) {
        z = {value(p), value(p + width)};
        p += 2 * width;
    }
    return out;
}

std::shared_ptr<IqFrame> makeFrame(const Header &h, const QByteArray &raw)
{
    auto frame = std::make_shared<IqFrame>();
    frame->channel = h.channel;
    frame->bits = 8 * h.width;
    frame->rate = h.rate;
    frame->centerHz = h.centerHz;
    frame->sequence = h.sequence;
    frame->timestampNs = h.timestampNs;
    frame->clips = h.clips;
    frame->discontinuity = h.discontinuity;
    frame->samples = decode(h.width, raw.constData() + kHeaderSize, h.payloadBytes);
    frame->raw = raw;
    return frame;
}
}
