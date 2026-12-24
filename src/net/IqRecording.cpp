#include "net/IqRecording.h"
#include <QDataStream>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStorageInfo>
#include <QtEndian>
#include <algorithm>

namespace {
const QByteArray kMagic = QByteArrayLiteral("SHK4IQ\n1"), kEnd = QByteArrayLiteral("SHK4END\n");
constexpr qint64 kMaxExtra = 64 << 20;

QByteArray toJson(const RadioState &s)
{
    QJsonObject o{{"cwPitch", s.cwPitchHz}, {"sub", s.subOn}, {"tx", s.transmitting}, {"pans", s.panadapters}};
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
    put("K4IN", QJsonDocument(QJsonObject{{"made", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}})
                    .toJson(QJsonDocument::Compact));
    emit progress(0, 0);
}

void IqRecorder::put(const char *tag, const QByteArray &data)
{
    char size[4];
    qToLittleEndian(quint32(data.size()), size);
    m_file.write(tag, 4);
    m_file.write(size, 4);
    m_file.write(data);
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
    QByteArray index;
    QDataStream s(&index, QIODevice::WriteOnly);
    s.setByteOrder(QDataStream::LittleEndian);
    s << m_clock.now() << quint32(m_index.size());
    for (const auto &[at, offset] : m_index) s << at << offset;
    char where[8];
    qToLittleEndian(m_file.pos(), where);
    put("K4IX", index);
    m_file.write(where, 8);
    m_file.write(kEnd);
    const bool flushed = m_file.flush();
    const QString late = flushed ? QString() : m_file.errorString();
    m_file.close();
    emit stopped(m_file.fileName(), problem.isEmpty() ? late : problem);
}

bool IqRecordingReader::open(const QString &path, QString *problem)
{
    m_file.close();
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::ReadOnly)) {
        *problem = m_file.errorString();
        return false;
    }
    if (m_file.read(kMagic.size()) != kMagic) {
        *problem = QObject::tr("This is not an shK4-IQ recording");
        return false;
    }
    m_made = {};
    m_firstNs.reset();
    m_end = m_file.size();
    m_first = m_file.pos();
    QByteArray tag, data;
    if (record(tag, data) && tag == "K4IN") {
        m_made = QDateTime::fromString(QJsonDocument::fromJson(data).object()["made"].toString(), Qt::ISODate);
        m_first = m_file.pos();
    }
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

bool IqRecordingReader::readIndex()
{
    const qint64 size = m_file.size();
    if (size < m_first + 16 || !m_file.seek(size - 16)) return false;
    const QByteArray tail = m_file.read(16);
    if (!tail.endsWith(kEnd)) return false;
    const qint64 at = qFromLittleEndian<qint64>(tail.constData());
    QByteArray tag, data;
    if (at < m_first || at > size - 16 || !m_file.seek(at) || !record(tag, data) || tag != "K4IX") return false;
    QDataStream s(data);
    s.setByteOrder(QDataStream::LittleEndian);
    quint32 n = 0;
    s >> m_duration >> n;
    if (qint64(n) * 16 != data.size() - 12) return false;
    m_index.resize(n);
    for (auto &[seconds, offset] : m_index) {
        s >> seconds >> offset;
        if (offset < m_first || offset >= at) return false;
    }
    m_end = at;
    return true;
}

void IqRecordingReader::scan()
{
    m_index.clear();
    m_clock.reset(0);
    m_end = m_file.size();
    m_file.seek(m_first);
    QByteArray tag, data;
    qint64 good = m_first;
    while (record(tag, data, true)) {
        if (tag == "K4IQ") m_clock.add(*IqProtocol::parseHeader(data.constData()));
        else if (tag == "K4ST" && (m_index.empty() || m_clock.now() - m_index.back().first >= 1))
            m_index.emplace_back(m_clock.now(), good);
        good = m_file.pos();
    }
    m_end = good;
    m_duration = m_clock.now();
}

bool IqRecordingReader::record(QByteArray &tag, QByteArray &data, bool skipBody)
{
    const qint64 at = m_file.pos();
    const QByteArray head = m_file.peek(IqProtocol::kHeaderSize);
    if (head.size() < 8) return false;
    tag = head.left(4);
    qint64 size = 0;
    if (tag == "K4IQ") {
        const auto h = head.size() == IqProtocol::kHeaderSize ? IqProtocol::parseHeader(head.constData()) : std::nullopt;
        if (!h) return false;
        size = IqProtocol::kHeaderSize + h->payloadBytes;
        if (at + size > m_end) return false;
        if (skipBody) data = head;
        else data = m_file.read(size);
    } else {
        if (!tag.startsWith("K4")) return false;
        const qint64 body = qFromLittleEndian<quint32>(head.constData() + 4);
        size = 8 + body;
        if (body > kMaxExtra || at + size > m_end) return false;
        if (!skipBody) {
            m_file.skip(8);
            data = m_file.read(body);
        }
    }
    return m_file.seek(at + size);
}

IqRecordingReader::Item IqRecordingReader::next()
{
    QByteArray tag, data;
    while (m_file.isOpen() && m_file.pos() < m_end && record(tag, data)) {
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
    m_file.seek(i->second);
    m_clock.reset(i->first);
    for (auto &s : m_lastSeq) s.reset();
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
    m_open = m_reader.open(path, &problem);
    if (!m_open) {
        m_reader.close();
        emit failed(problem);
        return;
    }
    m_ended = false;
    m_base = 0;
    emit opened(m_reader.duration(), m_reader.made());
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
    m_reader.seek(seconds);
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
            return pause();
        }
    }
    if (m_reader.now() - m_reported >= .1) {
        m_reported = m_reader.now();
        emit positionChanged(m_reported);
    }
}
