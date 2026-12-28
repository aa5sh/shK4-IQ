#pragma once
#include "audio/AudioEngine.h"
#include <QFile>
#include <QObject>

// Writes what is heard to a WAV file, 48 kHz stereo in 16 bits, and if wanted a second one, in step with it,
// of the same without noise reduction. The header is kept up to date, so a file cut short still plays.
class AudioRecorder : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~AudioRecorder() override { stop(); }
    static constexpr qint64 kLargest = 4'000'000'000;       // a WAV file counts in 32 bits
    static QByteArray header(quint32 dataBytes);
    static QString plainName(const QString &path);          // "x.wav" -> "x without NR.wav"
public slots:
    void start(const QString &path, bool alsoPlain);
    void stop();
    void diskTooSlow() { if (m_heard.isOpen()) finish(tr("The disk could not keep up with the recording")); }
    void process(const AudioBlockPtr &block);
signals:
    void progress(double seconds, qint64 bytes);            // of all files together
    void stopped(const QString &path, const QString &problem);      // problem is empty if all went well
private:
    void finish(const QString &problem);
    bool writeHeader(QFile &file);
    QFile m_heard, m_plain;
    qint64 m_samples = 0, m_reported = 0;
    QByteArray m_pcm;
};
