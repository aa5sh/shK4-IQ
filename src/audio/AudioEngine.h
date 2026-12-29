#pragma once
#include "dsp/AudioChain.h"
#include "dsp/Diversity.h"
#include <QAudioDevice>
#include <QAudioSink>
#include <QObject>
#include <QTimer>
#include <algorithm>
#include <array>
#include <memory>
#include <vector>

struct AudioSettings {
    struct Receiver {
        bool on = false;
        Tuning tuning;
        NrMethod nr = NrMethod::Off;
        float strength = .5f;
        EqSettings eq;
        bool squelch = false;
        float squelchDb = 6;
        float postFilterBeta = 0;
        bool blanker = false;
        float blankerLevel = .5f;
        ToneSettings tones{};
        AudioDynamics dynamics{};
    };
    std::array<Receiver, 2> rx;     // MAIN and SUB. With both on, one in each ear.
    bool diversity = false;         // MAIN, with SUB's antenna to help
    bool nullNoise = false;         // in diversity: hold what cancels the noise heard when this came on
    float volume = .5f;
    QAudioDevice device;        // null = system default
    bool both() const { return rx[0].on && rx[1].on; }
};
Q_DECLARE_METATYPE(AudioSettings)

struct Stereo {
    float left = 0, right = 0;
    Stereo operator+(Stereo o) const { return {left + o.left, right + o.right}; }
    Stereo operator-(Stereo o) const { return {left - o.left, right - o.right}; }
    friend Stereo operator*(float k, Stereo s) { return {k * s.left, k * s.right}; }
};

// Some of what is heard, before the volume control, and the same without noise reduction.
struct AudioBlock {
    std::vector<Stereo> heard, plain;       // equally long
};
using AudioBlockPtr = std::shared_ptr<const AudioBlock>;
Q_DECLARE_METATYPE(AudioBlockPtr)

// Smooths the gap between two clocks: the K4 decides how fast samples arrive,
// the sound card how fast they leave. Keeps a small reserve and stretches time
// by up to 0.5 % to hold it there. Sample is float or Stereo.
template <class Sample>
class DriftBuffer {
public:
    void push(const std::vector<Sample> &x, int target, int alreadyQueued)
    {
        if (size() > 4 * target) {                  // stalled output: skip ahead
            m_pos = m_data.size() - size_t(target);
            m_average = -1;
        }
        m_data.erase(m_data.begin(), m_data.begin() + std::ptrdiff_t(m_pos));
        m_pos = 0;

        const double fill = size() + alreadyQueued + double(x.size()) / 2;
        m_average = m_average < 0 ? fill : m_average + .02 * (fill - m_average);
        m_ratio = 1 + std::clamp(.02 * (m_average - target) / target, -.005, .005);

        for (Sample s : x) {
            m_h[0] = m_h[1]; m_h[1] = m_h[2]; m_h[2] = m_h[3]; m_h[3] = s;
            for (; m_phase < 1; m_phase += m_ratio) {   // cubic Hermite between h1 and h2
                const float t = float(m_phase);
                const Sample c1 = .5f * (m_h[2] - m_h[0]);
                const Sample c2 = m_h[0] - 2.5f * m_h[1] + 2.f * m_h[2] - .5f * m_h[3];
                const Sample c3 = .5f * (m_h[3] - m_h[0]) + 1.5f * (m_h[1] - m_h[2]);
                m_data.push_back(t * (t * (t * c3 + c2) + c1) + m_h[1]);
            }
            m_phase -= 1;
        }
    }
    int read(Sample *out, int n)
    {
        n = std::min(n, size());
        std::copy_n(m_data.begin() + std::ptrdiff_t(m_pos), n, out);
        m_pos += size_t(n);
        return n;
    }
    int size() const { return int(m_data.size()) - int(m_pos); }
    void clear()
    {
        m_data.clear();
        for (auto &s : m_h) s = {};
        m_pos = 0;
        m_phase = 0;
        m_average = -1;
        m_ratio = 1;
    }
    double ratio() const { return m_ratio; }
private:
    std::vector<Sample> m_data; // already resampled
    size_t m_pos = 0;
    Sample m_h[4]{};            // interpolator history
    double m_phase = 0, m_ratio = 1, m_average = -1;
};

// Puts MAIN in the left ear and SUB in the right, from blocks that arrive in
// turn. While only one of them is streaming, that one is in both ears.
class EarMixer {
public:
    // Appends to out what can be played now. startNs is the radio's clock at the
    // start of the block, and gap says that it does not follow the one before.
    void add(int channel, const std::vector<float> &x, quint64 startNs, bool gap, std::vector<Stereo> &out);
    void reset() { *this = {}; }
    bool missing(int channel) const { return m_missing[channel]; }
private:
    std::vector<float> m_waiting[2];
    qint64 m_endNs[2] = {0, 0};
    bool m_missing[2] = {false, false};
    bool m_align = true;
};

// Demodulates one receiver, or both, and plays them. Runs on the I/Q worker thread.
class AudioEngine : public QObject {
    Q_OBJECT
public:
    explicit AudioEngine(QObject *parent = nullptr);
    int bufferedMs() const { return m_sink ? (queued() + m_buffer.size()) * 1000 / Demodulator::kRate : -1; }
    QString reductionStatus() const;
    quint64 underruns() const { return m_underruns; }
public slots:
    void configure(const AudioSettings &s);
    void process(const IqFramePtr &frame);
    void stop();
    void setTapped(bool on) { m_tapped = on; }      // whether audioReady is wanted
    void setWatched(bool on);                       // whether levelsChanged is
signals:
    void levelsChanged(int channel, const AudioLevels &levels);
    void statusChanged(const QString &text);
    void nullEnded();               // by itself
    void audioReady(const AudioBlockPtr &block);
    // Carriers being notched automatically and the CW peak, 0 for none.
    void tonesChanged(int channel, const QList<qint64> &carriers, qint64 peakHz);
private:
    void openSink();
    void pump();
    int queued() const;         // samples waiting inside the sink
    void setStatus(const QString &text);
    void showStatus();
    QString diversityStatus() const;
    void reportTones(int channel, const QList<qint64> &carriers, qint64 peakHz);

    AudioSettings m_settings;
    AudioChain m_chain[2];
    EarMixer m_ears, m_plainEars;
    Diversity m_diversity;
    std::vector<std::complex<float>> m_base, m_combined;
    qint64 m_center[2] = {0, 0};
    DriftBuffer<Stereo> m_buffer;
    std::unique_ptr<QAudioSink> m_sink;
    QIODevice *m_io = nullptr;
    QTimer m_pump;
    std::vector<float> m_block, m_plain;
    std::vector<Stereo> m_mixed, m_plainMixed;
    bool m_tapped = false, m_watched = false;
    quint64 m_underruns = 0;
    int m_target = 0;
    bool m_primed = false, m_bypassed[2] = {}, m_outside[2] = {};
    float m_gain = 0;           // smoothed volume
    QString m_status;
    QList<qint64> m_carriers[2];
    qint64 m_peakHz[2] = {0, 0};
    int m_statusCountdown = 0;
};
