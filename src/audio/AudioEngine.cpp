#include "audio/AudioEngine.h"
#include <QMediaDevices>
#include <algorithm>

namespace {
constexpr int kRate = Demodulator::kRate;
constexpr int kSinkSamples = kRate / 20;        // 50 ms inside the sink
constexpr int kFrameBytes = 2 * sizeof(float);
}

void DriftBuffer::push(const std::vector<float> &x, int target, int alreadyQueued)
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

    for (float s : x) {
        m_h[0] = m_h[1]; m_h[1] = m_h[2]; m_h[2] = m_h[3]; m_h[3] = s;
        for (; m_phase < 1; m_phase += m_ratio) {   // cubic Hermite between h1 and h2
            const float t = float(m_phase);
            const float c1 = .5f * (m_h[2] - m_h[0]);
            const float c2 = m_h[0] - 2.5f * m_h[1] + 2 * m_h[2] - .5f * m_h[3];
            const float c3 = .5f * (m_h[3] - m_h[0]) + 1.5f * (m_h[1] - m_h[2]);
            m_data.push_back(((c3 * t + c2) * t + c1) * t + m_h[1]);
        }
        m_phase -= 1;
    }
}

int DriftBuffer::read(float *out, int n)
{
    n = std::min(n, size());
    std::copy_n(m_data.begin() + std::ptrdiff_t(m_pos), n, out);
    m_pos += size_t(n);
    return n;
}

AudioEngine::AudioEngine(QObject *parent) : QObject(parent), m_pump(this)
{
    m_pump.setInterval(8);
    m_pump.setTimerType(Qt::PreciseTimer);
    connect(&m_pump, &QTimer::timeout, this, &AudioEngine::pump);
}

void AudioEngine::configure(const AudioSettings &s)
{
    const bool reopen = m_sink && s.device != m_settings.device;
    const bool switched = s.channel != m_settings.channel;
    m_settings = s;
    if (s.channel < 0) {
        stop();
        setStatus(tr("Audio off"));
        return;
    }
    if (switched) m_buffer.clear();
    if (reopen || switched) stop();
    m_chain.setTuning(s.tuning);
    m_chain.setTones(s.tones);
    m_chain.setNoiseBlanker(s.blanker, s.blankerLevel);
    m_statusCountdown = 0;
    const bool cw = s.tuning.mode == 3 || s.tuning.mode == 7;
    m_bypassed = cw && NoiseReducer::speechOnly(s.nr);
    m_chain.setNoiseReduction(m_bypassed ? NrMethod::Off : s.nr, s.strength);
}

void AudioEngine::stop()
{
    m_pump.stop();
    m_io = nullptr;
    if (m_sink) m_sink->stop();
    m_sink.reset();
    m_buffer.clear();
    m_primed = false;
    m_gain = 0;
    m_status.clear();
    reportTones({}, 0);
}

void AudioEngine::openSink()
{
    const QAudioDevice device =
        m_settings.device.isNull() ? QMediaDevices::defaultAudioOutput() : m_settings.device;
    QAudioFormat format;
    format.setSampleRate(kRate);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Float);
    if (device.isNull()) {
        setStatus(tr("No audio output"));
        return;
    }
    m_sink = std::make_unique<QAudioSink>(device, format);
    m_sink->setBufferSize(kSinkSamples * kFrameBytes);
    m_io = m_sink->start();
    if (!m_io || m_sink->error() == QAudio::OpenError || m_sink->error() == QAudio::FatalError) {
        setStatus(tr("Cannot open %1").arg(device.description()));
        m_io = nullptr;
        m_sink.reset();
        return;
    }
    m_pump.start();
}

int AudioEngine::queued() const
{
    return m_sink ? int(m_sink->bufferSize() - m_sink->bytesFree()) / kFrameBytes : 0;
}

void AudioEngine::process(const IqFramePtr &frame)
{
    if (frame->channel != m_settings.channel) return;
    if (!m_sink) {
        openSink();
        if (!m_sink) return;
    }
    m_block.clear();
    const bool inside = m_chain.process(*frame, m_block);
    const auto carriers = m_chain.tones().carriers();
    reportTones(QList<qint64>(carriers.begin(), carriers.end()), inside ? m_chain.tones().peakHz() : 0);
    if ((m_statusCountdown -= int(m_block.size())) <= 0) {      // once a second
        m_statusCountdown = kRate;
        QString text = !inside ? tr("Audio: tuned outside the received span")
                     : m_bypassed ? tr("Audio on (this NR is for voice, bypassed in CW)") : tr("Audio on");
        if (m_settings.blanker && inside)
            text += tr("    NB muting %1%").arg(100 * double(m_chain.blanked()), 0, 'f', 1);
        setStatus(text);
    }
    // Enough reserve for one network block plus jitter.
    m_target = int(m_block.size()) + kRate / 12;
    m_buffer.push(m_block, m_target, queued());
    pump();
}

void AudioEngine::pump()
{
    if (!m_io) return;
    if (!m_primed) {
        if (m_buffer.size() < m_target) return;
        m_primed = true;
    }
    float mono[1024], stereo[2048];
    const float volume = 2.5f * m_settings.volume * m_settings.volume;
    while (true) {
        const int room = std::min(int(m_sink->bytesFree()) / kFrameBytes, int(std::size(mono)));
        const int n = room > 0 ? m_buffer.read(mono, room) : 0;
        if (n == 0) break;
        for (int i = 0; i < n; ++i) {
            m_gain += .002f * (volume - m_gain);
            stereo[2 * i] = stereo[2 * i + 1] = std::tanh(mono[i] * m_gain);
        }
        m_io->write(reinterpret_cast<const char *>(stereo), n * kFrameBytes);
    }
    // Ran dry (transmitting, or a network stall): rebuild the reserve first.
    if (m_buffer.size() == 0 && queued() == 0) m_primed = false;
}

void AudioEngine::reportTones(const QList<qint64> &carriers, qint64 peakHz)
{
    bool same = carriers.size() == m_carriers.size() && !peakHz == !m_peakHz && std::abs(peakHz - m_peakHz) < 5;
    for (qsizetype i = 0; same && i < carriers.size(); ++i) same = std::abs(carriers[i] - m_carriers[i]) < 5;
    if (same) return;
    m_carriers = carriers;
    m_peakHz = peakHz;
    emit tonesChanged(m_settings.channel, carriers, peakHz);
}

void AudioEngine::setStatus(const QString &text)
{
    if (text == m_status) return;
    m_status = text;
    emit statusChanged(text);
}
