#pragma once
#include "dsp/AudioChain.h"
#include <QAudioDevice>
#include <QAudioSink>
#include <QObject>
#include <QTimer>
#include <memory>

struct AudioSettings {
    int channel = -1;           // 0 MAIN, 1 SUB, -1 off
    Tuning tuning;
    NrMethod nr = NrMethod::Off;
    float strength = .5f;
    bool blanker = false;
    float blankerLevel = .5f;
    ToneSettings tones;
    float volume = .5f;
    QAudioDevice device;        // null = system default
};
Q_DECLARE_METATYPE(AudioSettings)

// Smooths the gap between two clocks: the K4 decides how fast samples arrive,
// the sound card how fast they leave. Keeps a small reserve and stretches time
// by up to 0.5 % to hold it there.
class DriftBuffer {
public:
    void push(const std::vector<float> &x, int targetFill, int alreadyQueued);
    int read(float *out, int n);
    int size() const { return int(m_data.size()) - int(m_pos); }
    void clear() { m_data.clear(); m_pos = 0; m_average = -1; m_ratio = 1; }
    double ratio() const { return m_ratio; }
private:
    std::vector<float> m_data;  // already resampled
    size_t m_pos = 0;
    float m_h[4]{};             // interpolator history
    double m_phase = 0, m_ratio = 1, m_average = -1;
};

// Demodulates one receiver and plays it. Runs on the I/Q worker thread.
class AudioEngine : public QObject {
    Q_OBJECT
public:
    explicit AudioEngine(QObject *parent = nullptr);
public slots:
    void configure(const AudioSettings &s);
    void process(const IqFramePtr &frame);
    void stop();
signals:
    void statusChanged(const QString &text);
    // Carriers being notched automatically and the CW peak, 0 for none.
    void tonesChanged(int channel, const QList<qint64> &carriers, qint64 peakHz);
private:
    void openSink();
    void pump();
    int queued() const;         // samples waiting inside the sink
    void setStatus(const QString &text);
    void reportTones(const QList<qint64> &carriers, qint64 peakHz);

    AudioSettings m_settings;
    AudioChain m_chain;
    DriftBuffer m_buffer;
    std::unique_ptr<QAudioSink> m_sink;
    QIODevice *m_io = nullptr;
    QTimer m_pump;
    std::vector<float> m_block;
    int m_target = 0;
    bool m_primed = false, m_bypassed = false;
    float m_gain = 0;           // smoothed volume
    QString m_status;
    QList<qint64> m_carriers;
    qint64 m_peakHz = 0;
    int m_statusCountdown = 0;
};
