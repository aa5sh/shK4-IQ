#include "dsp/BandActivity.h"
#include <QDataStream>
#include <QIODevice>
#include <algorithm>
#include <cmath>

namespace {
constexpr quint32 kMagic = 0x4b344143;          // "K4AC"
constexpr int kListened = 6, kHeard = 2;        // stretches of half a second: less says nothing, or is a click
}

double BandActivity::Minute::busy() const
{
    int listened = 0, used = 0;
    for (const char c : level) {
        listened += c != 0;
        used += quint8(c) > 1;
    }
    return listened ? double(used) / listened : -1;
}

void BandActivity::add(qint64 utcMs, qint64 firstHz, int cellHz, const std::vector<float> &over, const std::vector<bool> &heard)
{
    const int band = bandOf(firstHz + qint64(over.size()) * cellHz / 2);
    if (band < 0 || utcMs <= 0) return;
    Now &now = m_now[band];
    if (const qint64 minute = utcMs / 60000; minute != now.minute) {
        settle(band);
        now = {minute, 0, {}};
    }
    // The cells of this stretch that lie in the band.
    const qint64 low = std::max(firstHz, kBands[band].low), high = std::min(firstHz + qint64(over.size()) * cellHz, kBands[band].high);
    const qint64 a = (low + kCell - 1) / kCell, b = high / kCell;
    if (a >= b) return;
    if (now.cells.empty()) now.first = a;
    if (a < now.first) {
        now.cells.insert(now.cells.begin(), size_t(now.first - a), Cell{});
        now.first = a;
    }
    if (const size_t need = size_t(b - now.first); now.cells.size() < need) now.cells.resize(need);
    for (qint64 c = a; c < b; ++c) {
        Cell &cell = now.cells[size_t(c - now.first)];
        float top = 0;
        for (qint64 hz = c * kCell; hz < (c + 1) * kCell; hz += cellHz)
            if (const size_t i = size_t((hz - firstHz) / cellHz); i < over.size() && heard[i]) top = std::max(top, over[i]);
        ++cell.listened;
        if (top <= 0) continue;
        ++cell.heard;
        cell.power += top;
    }
}

void BandActivity::settle(int band)
{
    const Now &now = m_now[band];
    if (now.cells.empty()) return;
    Minute m{qint32(now.first), QByteArray(qsizetype(now.cells.size()), 0)};
    for (size_t i = 0; i < now.cells.size(); ++i) {
        const Cell &c = now.cells[i];
        if (c.heard >= kHeard) m.level[qsizetype(i)] = char(1 + std::clamp(int(std::lround(10 * std::log10(c.power / float(c.heard)))), 1, 100));
        else if (c.listened >= kListened) m.level[qsizetype(i)] = 1;
    }
    put(band, now.minute, m);
}

// One minute can come in two parts, from before and after a restart.
void BandActivity::put(int band, qint64 minute, const Minute &m)
{
    Minutes &all = m_minutes[band];
    Minute &old = all[minute];
    if (old.level.isEmpty()) {
        old = m;
    } else {
        const qint32 first = std::min(old.first, m.first);
        const qint64 end = std::max(old.first + old.level.size(), m.first + m.level.size());
        Minute both{first, QByteArray(end - first, 0)};
        for (qint64 c = first; c < end; ++c) both.level[c - first] = char(std::max(old.at(c), m.at(c)));
        old = both;
    }
    all.erase(all.begin(), all.lower_bound(all.rbegin()->first - kKept + 1));
}

const BandActivity::Minutes &BandActivity::minutes(int band)
{
    settle(band);
    return m_minutes[band];
}

QByteArray BandActivity::save()
{
    QByteArray raw;
    QDataStream out(&raw, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << kMagic << qint32(kCell);
    for (int b = 0; b < kBandCount; ++b) {
        const Minutes &all = minutes(b);
        out << qint32(all.size());
        for (const auto &[minute, m] : all) out << minute << m.first << m.level;
    }
    return qCompress(raw);
}

bool BandActivity::load(const QByteArray &data, qint64 nowMs)
{
    if (data.isEmpty()) return false;
    const QByteArray raw = qUncompress(data);
    QDataStream in(raw);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    qint32 cell = 0;
    in >> magic >> cell;
    if (magic != kMagic || cell != kCell) return false;
    const qint64 now = nowMs / 60000;
    for (int b = 0; b < kBandCount; ++b) {
        qint32 count = 0;
        in >> count;
        for (qint32 i = 0; i < count; ++i) {
            qint64 minute = 0;
            Minute m;
            in >> minute >> m.first >> m.level;
            if (in.status() != QDataStream::Ok) return false;
            const bool inBand = m.first >= kBands[b].low / kCell && m.first + m.level.size() <= kBands[b].high / kCell + 1;
            if (minute > now - kKept && minute <= now && inBand && !m.level.isEmpty()) put(b, minute, m);
        }
    }
    return in.status() == QDataStream::Ok;
}
