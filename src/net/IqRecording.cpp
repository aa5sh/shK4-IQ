#include "net/IqRecording.h"
#include <QDataStream>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStorageInfo>
#include <QTimeZone>
#include <QtEndian>
#include <algorithm>

namespace {
const QByteArray kMagic = QByteArrayLiteral("SHK4IQ\n1"), kEnd = QByteArrayLiteral("SHK4END\n");
constexpr qint64 kMaxExtra = 64 << 20;

QByteArray toJson(const RadioState &s)
{
    QJsonObject o{{"cwPitch", s.cwPitchHz}, {"sub", s.subOn}, {"tx", s.transmitting}, {"pans", s.panadapters},
                  {"split", s.split}, {"xit", s.xit}, {"txTest", s.txTest}, {"keyerWpm", s.keyerWpm}};
    for (int i = 0; i < 2; ++i) {
        const VfoState &v = s.vfo[i];
        QJsonObject f{{"hz", v.hz}, {"mode", v.mode}, {"width", v.bandwidthHz}, {"pitch", v.pitchHz},
                      {"rit", v.rit}, {"ritHz", v.ritHz}, {"step", v.stepHz}};
        if (v.dbm) f["dbm"] = *v.dbm;
        o[i ? "b" : "a"] = f;
    }
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

RadioState fromJson(const QByteArray &json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    RadioState s;
    s.cwPitchHz = o["cwPitch"].toInt();
    s.subOn = o["sub"].toBool();
    s.transmitting = o["tx"].toBool();
    s.panadapters = o["pans"].toInt(-1);
    // Older recordings omitted these keys. Use RadioState defaults.
    s.split = o["split"].toBool();
    s.xit = o["xit"].toBool();
    s.txTest = o["txTest"].toBool();
    s.keyerWpm = o["keyerWpm"].toInt();
    for (int i = 0; i < 2; ++i) {
        const QJsonObject f = o[i ? "b" : "a"].toObject();
        VfoState &v = s.vfo[i];
        v.hz = f["hz"].toInteger();
        v.mode = f["mode"].toInt();
        v.bandwidthHz = f["width"].toInt();
        v.pitchHz = f["pitch"].toInt();
        v.rit = f["rit"].toBool();
        v.ritHz = f["ritHz"].toInt();
        v.stepHz = f["step"].toInt();
        if (f.contains("dbm")) v.dbm = f["dbm"].toInt();
    }
    return s;
}

QByteArray tagged(const char *tag, const QByteArray &data)
{
    char size[4];
    qToLittleEndian(quint32(data.size()), size);
    return QByteArray(tag, 4) + QByteArray(size, 4) + data;
}

QByteArray madeAt(const QDateTime &utc)
{
    return tagged("K4IN", QJsonDocument(QJsonObject{{"made", utc.toString(Qt::ISODateWithMs)}}).toJson(QJsonDocument::Compact));
}

// The index, and what follows it. `at` is where it goes in the file.
QByteArray ending(double seconds, const std::vector<std::pair<double, qint64>> &index, qint64 at)
{
    QByteArray data;
    QDataStream s(&data, QIODevice::WriteOnly);
    s.setByteOrder(QDataStream::LittleEndian);
    s << seconds << quint32(index.size());
    for (const auto &[t, offset] : index) s << t << offset;
    char where[8];
    qToLittleEndian(at, where);
    return tagged("K4IX", data) + QByteArray(where, 8) + kEnd;
}

// Reads the pieces as one file, without another copy of them.
class PieceDevice : public QIODevice {
public:
    explicit PieceDevice(const IqPieces &pieces) : m_pieces(pieces)
    {
        for (const QByteArray &p : *m_pieces) {
            m_starts.push_back(m_size);
            m_size += p.size();
        }
    }
    qint64 size() const override { return m_size; }
    bool seek(qint64 to) override
    {
        if (to < 0 || to > m_size) return false;
        m_at = to;
        return QIODevice::seek(to);
    }
protected:
    qint64 readData(char *out, qint64 most) override
    {
        qint64 done = 0;
        auto i = std::upper_bound(m_starts.begin(), m_starts.end(), m_at) - m_starts.begin() - 1;
        for (; done < most && m_at < m_size; ++i) {
            const QByteArray &p = (*m_pieces)[size_t(i)];
            const qint64 from = m_at - m_starts[size_t(i)], n = std::min(most - done, p.size() - from);
            std::copy_n(p.constData() + from, n, out + done);
            done += n;
            m_at += n;
        }
        return done;
    }
    qint64 writeData(const char *, qint64) override { return -1; }
private:
    IqPieces m_pieces;
    std::vector<qint64> m_starts;
    qint64 m_size = 0, m_at = 0;
};
}

void StreamClock::reset(double at)
{
    m_now = at;
    for (Channel &c : m_channel) c = {};
}

void StreamClock::add(const IqProtocol::Header &h)
{
    Channel &c = m_channel[h.channel];
    double pause = 0;
    if (c.seen && h.timestampNs > c.stampNs) {
        // Blocks arrive unevenly, so only a clear excess is a pause.
        const double extra = double(h.timestampNs - c.stampNs) * 1e-9 - c.length;
        if (extra > .25) pause = std::min(extra, 1.);
    }
    c.length = double(h.payloadBytes) / (2 * h.width) / h.rate;
    c.at = c.seen ? std::max(c.at + pause, m_now - .3) : m_now;
    c.at += c.length;
    c.seen = true;
    c.stampNs = h.timestampNs;
    m_now = std::max(m_now, c.at);
}

void IqRecorder::start(const QString &path, const RadioState &state)
{
    stop();
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        emit stopped(path, m_file.errorString());
        return;
    }
    m_clock.reset(0);
    m_index.clear();
    m_reported = 0;
    m_state = state;
    m_file.write(kMagic);
    m_file.write(madeAt(QDateTime::currentDateTimeUtc()));
    emit progress(0, 0);
}

void IqRecorder::put(const char *tag, const QByteArray &data)
{
    m_file.write(tagged(tag, data));
}

void IqRecorder::setState(const RadioState &state)
{
    if (state == m_state) return;
    m_state = state;
    if (m_file.isOpen() && !m_index.empty()) put("K4ST", toJson(m_state));
}

void IqRecorder::process(const IqFramePtr &frame)
{
    if (!m_file.isOpen()) return;
    const auto header = frame->raw.size() > IqProtocol::kHeaderSize ? IqProtocol::parseHeader(frame->raw.constData())
                                                                    : std::nullopt;
    if (!header) return;
    if (m_index.empty() || m_clock.now() - m_index.back().first >= 1) {
        m_index.emplace_back(m_clock.now(), m_file.pos());
        put("K4ST", toJson(m_state));
        // Checked before the disk is full, while the end can still be written.
        if (QStorageInfo(QFileInfo(m_file).absolutePath()).bytesAvailable() < kKeepFree)
            return finish(tr("The disk is nearly full"));
    }
    m_file.write(frame->raw);
    m_clock.add(*header);
    if (m_file.error() != QFileDevice::NoError) return finish(m_file.errorString());
    if (m_clock.now() - m_reported >= .5) {
        m_reported = m_clock.now();
        emit progress(m_reported, m_file.pos());
    }
}

void IqRecorder::stop()
{
    if (m_file.isOpen()) finish({});
}

void IqRecorder::finish(const QString &problem)
{
    m_file.write(ending(m_clock.now(), m_index, m_file.pos()));
    const bool flushed = m_file.flush();
    const QString late = flushed ? QString() : m_file.errorString();
    m_file.close();
    emit stopped(m_file.fileName(), problem.isEmpty() ? late : problem);
}

void IqRecorder::save(const QString &path, const IqPieces &pieces)
{
    if (!pieces) return;
    qint64 size = 0;
    for (const QByteArray &p : *pieces) size += p.size();
    if (QStorageInfo(QFileInfo(path).absolutePath()).bytesAvailable() < kKeepFree + size) {
        emit saved(path, tr("The disk is nearly full"));
        return;
    }
    QFile f(path);
    bool good = f.open(QIODevice::WriteOnly | QIODevice::NewOnly);
    for (auto p = pieces->begin(); good && p != pieces->end(); ++p) good = f.write(*p) == p->size();
    good = good && f.flush();
    emit saved(path, good ? QString() : f.errorString());
}

void IqHistory::keep(double seconds)
{
    if (seconds <= 0 && m_seconds > 0) clear();
    m_seconds = seconds;
    trim();
}

void IqHistory::clear()
{
    m_pieces.clear();
    m_bytes = 0;
    m_clock.reset(0);
    m_stated = -1;
    emit kept(0);
}

void IqHistory::setLive(bool on)
{
    if (on && !m_live) m_resumed[0] = m_resumed[1] = true;
    m_live = on;
}

void IqHistory::process(const IqFramePtr &frame)
{
    const auto header = m_seconds > 0 && frame->raw.size() > IqProtocol::kHeaderSize
        ? IqProtocol::parseHeader(frame->raw.constData()) : std::nullopt;
    if (header) {
        const double now = m_clock.now();
        const bool due = m_stated < 0 || now - m_stated >= 1;
        if (due || m_changed) {
            m_pieces.push_back({now, true, 0, tagged("K4ST", toJson(m_state))});
            m_bytes += m_pieces.back().data.size();
            m_changed = false;
        }
        m_pieces.push_back({now, false, frame->utcMs, frame->raw});
        m_bytes += frame->raw.size();
        m_clock.add(*header);
        if (due) {
            m_stated = now;
            trim();
            emit kept(length());
        }
    }
    if (!m_live) return;
    if (!m_resumed[frame->channel]) {
        emit frameReceived(frame);
        return;
    }
    // What is heard next does not follow what was played.
    m_resumed[frame->channel] = false;
    auto first = std::make_shared<IqFrame>(*frame);
    first->discontinuity = true;
    emit frameReceived(first);
}

void IqHistory::trim()
{
    while (!m_pieces.empty() && (length() > m_seconds || m_bytes > kMostBytes)) {
        m_bytes -= m_pieces.front().data.size();
        m_pieces.pop_front();
    }
}

IqPieces IqHistory::take()
{
    // It has to start with a state.
    const auto from = std::find_if(m_pieces.begin(), m_pieces.end(), [](const Piece &p) { return p.state; });
    const auto frame = std::find_if(from, m_pieces.end(), [](const Piece &p) { return !p.state; });
    if (frame == m_pieces.end()) return m_taken = nullptr;
    auto all = std::make_shared<std::vector<QByteArray>>();
    all->reserve(size_t(m_pieces.end() - from) + 2);
    all->push_back(kMagic + madeAt(QDateTime::fromMSecsSinceEpoch(frame->utcMs, QTimeZone::utc())));
    qint64 at = all->back().size();
    std::vector<std::pair<double, qint64>> index;
    for (auto p = from; p != m_pieces.end(); ++p) {
        const double t = p->at - from->at;
        if (p->state && (index.empty() || t - index.back().first >= 1)) index.emplace_back(t, at);
        all->push_back(p->data);
        at += p->data.size();
    }
    all->push_back(ending(m_clock.now() - from->at, index, at));
    return m_taken = all;
}

bool IqRecordingReader::open(const QString &path, QString *problem)
{
    m_file = std::make_unique<QFile>(path);
    return begin(problem);
}

bool IqRecordingReader::open(const IqPieces &pieces, QString *problem)
{
    m_file = std::make_unique<PieceDevice>(pieces);
    return begin(problem);
}

bool IqRecordingReader::readHeader(QString *problem)
{
    if (!m_file->open(QIODevice::ReadOnly)) {
        *problem = m_file->errorString();
        return false;
    }
    if (m_file->read(kMagic.size()) != kMagic) {
        *problem = QObject::tr("This is not an shK4-IQ recording");
        return false;
    }
    m_made = {};
    m_firstNs.reset();
    m_end = m_file->size();
    m_first = m_file->pos();
    QByteArray tag, data;
    if (record(tag, data) && tag == "K4IN") {
        m_made = QDateTime::fromString(QJsonDocument::fromJson(data).object()["made"].toString(), Qt::ISODate);
        m_first = m_file->pos();
    }
    return true;
}

bool IqRecordingReader::begin(QString *problem)
{
    if (!readHeader(problem)) return false;
    if (!readIndex()) scan();
    if (m_index.empty() || m_duration <= 0) {
        *problem = QObject::tr("The recording is empty");
        return false;
    }
    seek(0);
    while (const Item i = next())
        if (i.frame) {
            m_firstNs = i.frame->timestampNs;
            break;
        }
    seek(0);
    return true;
}

double IqRecordingReader::indexedDuration(const QString &path)
{
    IqRecordingReader reader;
    reader.m_file = std::make_unique<QFile>(path);
    QString problem;
    return reader.readHeader(&problem) && reader.readIndex() ? reader.duration() : 0.;
}

bool IqRecordingReader::readIndex()
{
    const qint64 size = m_file->size();
    if (size < m_first + 16 || !m_file->seek(size - 16)) return false;
    const QByteArray tail = m_file->read(16);
    if (tail.size() != 16 || !tail.endsWith(kEnd)) return false;
    const qint64 at = qFromLittleEndian<qint64>(tail.constData());
    QByteArray tag, data;
    if (at < m_first || at > size - 16 || !m_file->seek(at) || !record(tag, data) || tag != "K4IX") return false;
    if (m_file->pos() != size - 16) return false;
    QDataStream s(data);
    s.setByteOrder(QDataStream::LittleEndian);
    quint32 n = 0;
    s >> m_duration >> n;
    if (!n || qint64(n) * 16 != data.size() - 12 || !(m_duration > 0 && m_duration < 1e9)) return false;
    m_index.resize(n);
    double previousTime = -1;
    qint64 previousOffset = m_first - 1;
    for (auto &[seconds, offset] : m_index) {
        s >> seconds >> offset;
        if (s.status() != QDataStream::Ok || !(seconds > previousTime && seconds <= m_duration) ||
            (previousTime < 0 && seconds != 0) || offset <= previousOffset || offset > at - 8 ||
            !m_file->seek(offset) || m_file->read(4) != "K4ST") return false;
        previousTime = seconds;
        previousOffset = offset;
    }
    m_end = at;
    return true;
}

QByteArray IqRecordingReader::rebuiltIndex() const
{
    return ending(m_duration, m_index, m_end);
}

void IqRecordingReader::scan()
{
    m_index.clear();
    m_clock.reset(0);
    m_end = m_file->size();
    m_file->seek(m_first);
    QByteArray tag, data;
    qint64 good = m_first;
    while (record(tag, data, true)) {
        if (tag == "K4IX") break; // discard any unfinished index and trailer
        if (tag == "K4IQ") m_clock.add(*IqProtocol::parseHeader(data.constData()));
        else if (tag == "K4ST" && (m_index.empty() || m_clock.now() - m_index.back().first >= 1))
            m_index.emplace_back(m_clock.now(), good);
        good = m_file->pos();
    }
    m_end = good;
    m_duration = m_clock.now();
}

bool IqRecordingReader::record(QByteArray &tag, QByteArray &data, bool skipBody)
{
    const qint64 at = m_file->pos();
    const QByteArray head = m_file->peek(IqProtocol::kHeaderSize);
    if (head.size() < 8) return false;
    tag = head.left(4);
    qint64 size = 0;
    if (tag == "K4IQ") {
        const auto h = head.size() == IqProtocol::kHeaderSize ? IqProtocol::parseHeader(head.constData()) : std::nullopt;
        if (!h) return false;
        size = IqProtocol::kHeaderSize + h->payloadBytes;
        if (at + size > m_end) return false;
        if (skipBody) data = head;
        else data = m_file->read(size);
    } else {
        if (!tag.startsWith("K4")) return false;
        const qint64 body = qFromLittleEndian<quint32>(head.constData() + 4);
        size = 8 + body;
        if (body > kMaxExtra || at + size > m_end) return false;
        if (!skipBody) {
            m_file->skip(8);
            data = m_file->read(body);
        }
    }
    return m_file->seek(at + size);
}

IqRecordingReader::Item IqRecordingReader::next()
{
    QByteArray tag, data;
    while (m_file && m_file->pos() < m_end && record(tag, data)) {
        if (tag == "K4ST") return {nullptr, fromJson(data)};
        if (tag != "K4IQ") continue;
        const auto h = *IqProtocol::parseHeader(data.constData());
        m_clock.add(h);
        auto frame = IqProtocol::makeFrame(h, data);
        if (m_firstNs && m_made.isValid()) frame->utcMs = m_made.toMSecsSinceEpoch() + (qint64(h.timestampNs) - qint64(*m_firstNs)) / 1000000;
        auto &last = m_lastSeq[h.channel];
        if (!last || h.sequence != *last + 1) frame->discontinuity = true;
        last = h.sequence;
        return {frame, {}};
    }
    return {};
}

void IqRecordingReader::seek(double seconds)
{
    auto i = std::upper_bound(m_index.begin(), m_index.end(), seconds, [](double t, const auto &e) { return t < e.first; });
    if (i != m_index.begin()) --i;
    if (i == m_index.end()) return;
    m_file->seek(i->second);
    m_clock.reset(i->first);
    for (auto &s : m_lastSeq) s.reset();
}

std::optional<RadioState> IqRecordingReader::seekToFrame(double seconds)
{
    seek(seconds);
    // Walk forward from the preceding index entry. Keep the last tuning change
    // and leave the first audible frame on each channel marked discontinuous.
    std::optional<RadioState> state;
    QByteArray tag, data;
    // State records at the boundary belong to the next frame. Apply them
    // even on a paused rewind, without consuming the first audible sample.
    while (m_file->pos() < m_end && (now() < seconds || m_file->peek(4) == "K4ST")) {
        if (!record(tag, data, m_file->peek(4) != "K4ST")) break;
        if (tag == "K4ST") state = fromJson(data);
        if (tag == "K4IQ") m_clock.add(*IqProtocol::parseHeader(data.constData()));
    }
    return state;
}

IqPlayer::IqPlayer(QObject *parent) : QObject(parent), m_timer(this)
{
    m_timer.setInterval(10);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &IqPlayer::tick);
}

void IqPlayer::open(const QString &path)
{
    m_timer.stop();
    QString problem;
    const bool good = m_reader.open(path, &problem);
    begin(good, problem, 0);
}

void IqPlayer::replay(const IqPieces &pieces, double back)
{
    m_timer.stop();
    QString problem = tr("Nothing has been kept yet");
    const bool good = pieces && m_reader.open(pieces, &problem);
    begin(good, problem, back);
}

void IqPlayer::begin(bool good, const QString &problem, double back)
{
    emit streamReset();
    m_open = good;
    if (!m_open) {
        m_reader.close();
        emit failed(problem);
        return;
    }
    m_ended = false;
    m_base = 0;
    emit opened(m_reader.duration(), m_reader.made());
    if (back > 0) seek(std::max(0., m_reader.duration() - back));
    play();
}

void IqPlayer::play()
{
    if (!m_open) return;
    if (m_ended) seek(0);
    m_base = m_reader.now();
    m_reported = -1;
    m_clock.start();
    m_timer.start();
    emit playingChanged(true);
}

void IqPlayer::pause()
{
    m_timer.stop();
    emit playingChanged(false);
}

void IqPlayer::seek(double seconds)
{
    if (!m_open) return;
    emit streamReset();
    if (const auto state = m_reader.seekToFrame(seconds)) emit stateChanged(*state);
    m_ended = false;
    m_base = m_reader.now();
    m_reported = -1;
    m_clock.start();
    emit positionChanged(m_base);
}

void IqPlayer::close()
{
    m_timer.stop();
    m_reader.close();
    emit streamReset();
    m_open = false;
}

void IqPlayer::tick()
{
    double due = m_base + double(m_clock.elapsed()) / 1000;
    if (due - m_reader.now() > 1) {         // the computer slept, or could not keep up
        m_base = due = m_reader.now();
        m_clock.start();
    }
    while (m_reader.now() <= due) {
        const auto item = m_reader.next();
        if (item.frame) emit frameReceived(item.frame);
        else if (item.state) emit stateChanged(*item.state);
        else {
            m_ended = true;
            emit positionChanged(m_reader.duration());
            pause();
            emit ended();
            return;
        }
    }
    if (m_reader.now() - m_reported >= .1) {
        m_reported = m_reader.now();
        emit positionChanged(m_reported);
    }
}
