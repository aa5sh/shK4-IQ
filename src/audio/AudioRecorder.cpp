#include "audio/AudioRecorder.h"
#include <QFileInfo>
#include <QStorageInfo>
#include <QtEndian>
#include <algorithm>
#include <cmath>

namespace {
constexpr int kRate = Demodulator::kRate, kHeader = 44, kBytes = 4;      // a sample of both ears
constexpr qint64 kKeepFree = 2'000'000'000;     // bytes left on the disk, as for I/Q
}

QString AudioRecorder::plainName(const QString &path)
{
    QString s = path;
    if (s.endsWith(".wav", Qt::CaseInsensitive)) s.chop(4);
    return s + " without NR.wav";
}

QByteArray AudioRecorder::header(quint32 data)
{
    char h[kHeader];
    const auto put = [&h](int at, auto v) { qToLittleEndian(v, h + at); };
    std::copy_n("RIFF", 4, h);
    put(4, quint32(data + kHeader - 8));
    std::copy_n("WAVEfmt ", 8, h + 8);
    put(16, quint32(16));
    put(20, quint16(1));                        // PCM
    put(22, quint16(2));
    put(24, quint32(kRate));
    put(28, quint32(kRate * kBytes));
    put(32, quint16(kBytes));
    put(34, quint16(16));
    std::copy_n("data", 4, h + 36);
    put(40, data);
    return QByteArray(h, kHeader);
}

bool AudioRecorder::writeHeader(QFile &f)
{
    const bool ok = f.seek(0) && f.write(header(quint32(m_samples * kBytes))) == kHeader && f.seek(kHeader + m_samples * kBytes);
    return f.flush() && ok;
}

void AudioRecorder::start(const QString &path, bool alsoPlain)
{
    stop();
    m_samples = m_reported = 0;
    m_heard.setFileName(path);
    m_plain.setFileName(plainName(path));
    for (QFile *f : {&m_heard, &m_plain}) {
        if (f == &m_plain && !alsoPlain) continue;
        if (f->open(QIODevice::WriteOnly | QIODevice::NewOnly) && writeHeader(*f)) continue;
        const QString why = f->errorString();
        m_heard.close();
        m_plain.close();
        emit stopped(path, why);
        return;
    }
    emit progress(0, 0);
}

void AudioRecorder::process(const AudioBlockPtr &block)
{
    if (!m_heard.isOpen()) return;
    const auto write = [this](QFile &f, const std::vector<Stereo> &x) {
        m_pcm.resize(qsizetype(x.size()) * kBytes);
        char *p = m_pcm.data();
        for (const Stereo &s : x)
            for (const float v : {s.left, s.right}) {
                qToLittleEndian(qint16(std::lround(std::clamp(v, -1.f, 1.f) * 32767)), p);
                p += 2;
            }
        return f.write(m_pcm) == m_pcm.size();
    };
    if (!write(m_heard, block->heard)) return finish(m_heard.errorString());
    if (m_plain.isOpen() && !write(m_plain, block->plain)) return finish(m_plain.errorString());
    m_samples += qint64(block->heard.size());
    if (m_samples - m_reported < kRate / 2) return;
    m_reported = m_samples;
    for (QFile *f : {&m_heard, &m_plain})
        if (f->isOpen() && !writeHeader(*f)) return finish(f->errorString());
    const qint64 bytes = kHeader + m_samples * kBytes;
    if (bytes > kLargest) return finish(tr("The file is as long as a WAV file can be"));
    if (QStorageInfo(QFileInfo(m_heard).absolutePath()).bytesAvailable() < kKeepFree) return finish(tr("The disk is nearly full"));
    emit progress(double(m_samples) / kRate, m_plain.isOpen() ? 2 * bytes : bytes);
}

void AudioRecorder::stop()
{
    if (m_heard.isOpen()) finish({});
}

void AudioRecorder::finish(const QString &problem)
{
    QString late;
    for (QFile *f : {&m_heard, &m_plain}) {
        if (!f->isOpen()) continue;
        if (!writeHeader(*f)) late = f->errorString();
        f->close();
    }
    emit stopped(m_heard.fileName(), problem.isEmpty() ? late : problem);
}
