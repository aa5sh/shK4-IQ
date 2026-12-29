#include "audio/AudioEngine.h"
#include <QMediaDevices>
#include <algorithm>

namespace {
constexpr int kRate = Demodulator::kRate;
constexpr int kSinkSamples = kRate / 20;        // 50 ms inside the sink
constexpr int kFrameBytes = sizeof(Stereo);
constexpr int kMissing = kRate * 3 / 10;        // so much of one receiver without the other
}

void EarMixer::add(int ch, const std::vector<float> &x, quint64 startNs, bool gap, std::vector<Stereo> &out)
{
    const int other = 1 - ch;
    if (gap || m_missing[ch]) {
        m_waiting[ch].clear();
        m_align = true;
    }
    m_missing[ch] = false;
    m_waiting[ch].insert(m_waiting[ch].end(), x.begin(), x.end());
    m_endNs[ch] = qint64(startNs) + qint64(x.size()) * 1000000000 / kRate;

    if (m_align && !m_waiting[0].empty() && !m_waiting[1].empty()) {
        // One of them began earlier: drop what the other has no match for.
        const auto start = [this](int i) { return m_endNs[i] - qint64(m_waiting[i].size()) * 1000000000 / kRate; };
        const int early = start(0) < start(1) ? 0 : 1;
        qint64 extra = (start(1 - early) - start(early)) * kRate / 1000000000;
        if (extra > kMissing) extra = 0;        // not the same clock: go by arrival
        auto &w = m_waiting[early];
        w.erase(w.begin(), w.begin() + std::ptrdiff_t(std::min(extra, qint64(w.size()))));
        m_align = w.empty();
    }
    if (m_waiting[ch].size() > size_t(kMissing)) m_missing[other] = true;
    if (m_missing[other]) {
        for (float v : m_waiting[ch]) out.push_back({v, v});
        m_waiting[0].clear();
        m_waiting[1].clear();
        return;
    }
    const size_t n = std::min(m_waiting[0].size(), m_waiting[1].size());
    for (size_t i = 0; i < n; ++i) out.push_back({m_waiting[0][i], m_waiting[1][i]});
    for (auto &w : m_waiting) w.erase(w.begin(), w.begin() + std::ptrdiff_t(n));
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
    const bool switched = s.rx[0].on != m_settings.rx[0].on || s.rx[1].on != m_settings.rx[1].on || s.diversity != m_settings.diversity;
    const bool null = s.diversity && s.nullNoise && !m_settings.nullNoise;
    m_settings = s;
    if (!s.rx[0].on && !s.rx[1].on) {
        stop();
        setStatus(tr("Audio off"));
        return;
    }
    if (reopen || switched) stop();
    m_statusCountdown = 0;
    for (int i = 0; i < 2; ++i) {
        const auto &r = s.rx[size_t(i)];
        const bool cw = r.tuning.mode == 3 || r.tuning.mode == 7;
        const bool data = r.tuning.mode == 6 || r.tuning.mode == 9;
        m_bypassed[i] = r.on && ((cw && NoiseReducer::speechOnly(r.nr)) || (data && NoiseReducer::nnr(r.nr)));
        m_chain[i].setNoiseReduction(!r.on || m_bypassed[i] ? NrMethod::Off : r.nr, r.strength, cw, r.postFilterBeta);
        if (!r.on) continue;
        m_chain[i].setTuning(r.tuning);
        m_chain[i].setDynamics(r.dynamics);
        m_chain[i].setTones(r.tones);
        m_chain[i].setNoiseBlanker(r.blanker, r.blankerLevel);
        m_chain[i].setEqualizer(r.eq);
        m_chain[i].setSquelch(r.squelch, r.squelchDb);
    }
    if (!s.diversity) return;
    const Tuning &t = s.rx[0].tuning;
    m_chain[1].setTuning(t);
    m_chain[1].setDynamics(s.rx[0].dynamics);
    m_chain[1].setNoiseBlanker(s.rx[0].blanker, s.rx[0].blankerLevel);
    const bool nulling = m_diversity.nulling();
    m_diversity.setChannel(t.tuneHz, t.lowHz, t.highHz);
    if (null) m_diversity.setNull(true);
    else if (!s.nullNoise) m_diversity.setNull(false);
    else if (nulling && !m_diversity.nulling()) emit nullEnded();
}

void AudioEngine::stop()
{
    m_pump.stop();
    m_io = nullptr;
    if (m_sink) m_sink->reset();
    m_sink.reset();
    m_buffer.clear();
    m_ears.reset();
    m_plainEars.reset();
    if (m_diversity.nulling()) emit nullEnded();
    m_diversity.reset();
    m_primed = false;
    m_gain = 0;
    m_status.clear();
    for (int i = 0; i < 2; ++i) {
        m_chain[i].resetOnNextFrame();
        m_outside[i] = false;
        reportTones(i, {}, 0);
    }
}

void AudioEngine::setWatched(bool on)
{
    m_watched = on;
    for (AudioChain &c : m_chain) c.setWatched(on);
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
    int ch = frame->channel;
    if (ch < 0 || ch > 1 || !(m_settings.rx[size_t(ch)].on || m_settings.diversity)) return;
    if (!m_sink) {
        openSink();
        if (!m_sink && !m_tapped && !m_watched) return;     // recording and the equalizer's levels go on without a sound output
    }
    m_block.clear();
    m_plain.clear();
    bool inside;
    if (m_settings.diversity) {
        m_base.clear();
        m_combined.clear();
        inside = m_chain[ch].tune(*frame, m_base);
        m_outside[ch] = !inside;
        const bool moved = frame->centerHz != m_center[ch], nulling = m_diversity.nulling();
        m_center[ch] = frame->centerHz;
        // One that is tuned elsewhere counts as not streaming, but MAIN keeps the time.
        if (inside || ch == 0) m_diversity.add(ch, m_base, frame->timestampNs, frame->discontinuity, moved, m_combined);
        if (nulling && !m_diversity.nulling()) emit nullEnded();
        if (m_combined.empty()) return;
        m_chain[0].hear(m_combined, m_block, &m_plain);
        ch = 0;                             // the rest is as for MAIN alone
        inside = !m_outside[0];
    } else {
        inside = m_chain[ch].process(*frame, m_block, &m_plain);
        m_outside[ch] = !inside;
    }
    if (const auto levels = m_chain[ch].takeLevels()) emit levelsChanged(ch, *levels);
    const auto carriers = m_chain[ch].tones().carriers();
    reportTones(ch, QList<qint64>(carriers.begin(), carriers.end()), inside ? m_chain[ch].tones().peakHz() : 0);
    // Both mixers see the same lengths and times, so they stay in step.
    const auto mix = [&](EarMixer &ears, const std::vector<float> &x, std::vector<Stereo> &out) {
        out.clear();
        if (m_settings.both()) ears.add(ch, x, frame->timestampNs, frame->discontinuity, out);
        else for (float v : x) out.push_back({v, v});
    };
    mix(m_ears, m_block, m_mixed);
    mix(m_plainEars, m_plain, m_plainMixed);
    if (m_mixed.empty()) return;            // until its partner arrives
    if (m_tapped) emit audioReady(std::make_shared<const AudioBlock>(AudioBlock{m_mixed, m_plainMixed}));
    if (!m_sink) return;
    if ((m_statusCountdown -= int(m_mixed.size())) <= 0) {      // once a second
        m_statusCountdown = kRate;
        showStatus();
    }
    // Enough reserve for one network block plus jitter.
    m_target = int(m_block.size()) + kRate / 12;
    m_buffer.push(m_mixed, m_target, queued());
    pump();
}

QString AudioEngine::reductionStatus() const
{
    QStringList lines;
    for (int i = 0; i < 2; ++i) {
        const auto &rx = m_settings.rx[i];
        if (!rx.on) continue;
        const auto &chain = m_chain[i];
        QString method = QString::fromLatin1(NoiseReducer::label(rx.nr));
        if (NoiseReducer::nnr(rx.nr))
            method += rx.tuning.mode == 3 || rx.tuning.mode == 7 ? tr(" CW") : tr(" speech");
        if (m_bypassed[i] || (rx.nr == NrMethod::DeepFilter && rx.strength <= 0))
            method += tr(" (bypassed)");
        else if (chain.reductionFailed()) method += tr(" (failed, NR off)");
        else if (chain.reductionLoading())
            method += tr(" (loading, current: %1)").arg(NoiseReducer::label(chain.activeMethod()));
        else if (chain.activeMethod() != NrMethod::Off) method += tr(" (active)");
        else method = tr("Off");
        lines << (i ? tr("SUB: %1") : tr("MAIN: %1")).arg(method);
    }
    return lines.isEmpty() ? tr("Audio off") : lines.join('\n');
}

void AudioEngine::showStatus()
{
    static const char *names[] = {"MAIN", "SUB"};
    const bool both = m_settings.both();
    const int one = m_settings.rx[0].on ? 0 : 1;
    QString text = tr("Audio on");
    if (both && (m_ears.missing(0) || m_ears.missing(1)))
        text = tr("Audio on: only %1 is streaming").arg(names[m_ears.missing(0)]);
    else if (both && m_outside[0] != m_outside[1])
        text = tr("Audio: %1 is tuned outside the received span").arg(names[m_outside[1]]);
    else if (m_settings.diversity && !m_outside[0]) text = diversityStatus();
    else if (m_outside[one]) text = tr("Audio: tuned outside the received span");
    else if (m_bypassed[0] || m_bypassed[1]) text = tr("Audio on (NR bypassed for this mode)");
    for (int i = 0; i < 2; ++i)
        if (m_settings.rx[i].on && m_chain[i].reductionFailed())
            text += tr("    %1 NR failed to load. Select again to retry.").arg(names[i]);
    if ((m_settings.rx[one].blanker || (both && m_settings.rx[1].blanker)) && !m_outside[one])
        text += tr("    NB muting %1%").arg(100 * double(std::max(m_settings.rx[0].on ? m_chain[0].blanked() : 0,
                                                                  m_settings.rx[1].on ? m_chain[1].blanked() : 0)), 0, 'f', 1);
    setStatus(text);
}

QString AudioEngine::diversityStatus() const
{
    if (m_diversity.missing(1))
        return m_outside[1] ? tr("Diversity: SUB does not cover this frequency. Press A→B.") : tr("Diversity: turn on SUB, on the same frequency");
    if (m_diversity.missing(0)) return tr("Diversity: only SUB is streaming");
    if (!m_diversity.inStep()) return tr("Diversity: lining up MAIN and SUB…");
    if (m_diversity.nulled()) return tr("Diversity: null, %1 dB").arg(double(m_diversity.nullDb()), 0, 'f', 0);
    if (m_diversity.nulling()) return tr("Diversity: listening to the noise…");
    const int sub = qRound(100 * m_diversity.subShare());
    return tr("Diversity: MAIN %1%, SUB %2%").arg(100 - sub).arg(sub);
}

void AudioEngine::pump()
{
    if (!m_io) return;
    if (!m_primed) {
        if (m_buffer.size() < m_target) return;
        m_primed = true;
    }
    Stereo block[1024];
    const float volume = 2.5f * m_settings.volume * m_settings.volume;
    while (true) {
        const int room = std::min(int(m_sink->bytesFree()) / kFrameBytes, int(std::size(block)));
        const int n = room > 0 ? m_buffer.read(block, room) : 0;
        if (n == 0) break;
        for (int i = 0; i < n; ++i) {
            m_gain += .002f * (volume - m_gain);
            block[i] = {std::tanh(block[i].left * m_gain), std::tanh(block[i].right * m_gain)};
        }
        m_io->write(reinterpret_cast<const char *>(block), n * kFrameBytes);
    }
    // Ran dry (transmitting, or a network stall): rebuild the reserve first.
    if (m_buffer.size() == 0 && queued() == 0) {
        ++m_underruns;
        m_primed = false;
    }
}

void AudioEngine::reportTones(int ch, const QList<qint64> &carriers, qint64 peakHz)
{
    QList<qint64> &known = m_carriers[ch];
    bool same = carriers.size() == known.size() && !peakHz == !m_peakHz[ch] && std::abs(peakHz - m_peakHz[ch]) < 5;
    for (qsizetype i = 0; same && i < carriers.size(); ++i) same = std::abs(carriers[i] - known[i]) < 5;
    if (same) return;
    known = carriers;
    m_peakHz[ch] = peakHz;
    emit tonesChanged(ch, carriers, peakHz);
}

void AudioEngine::setStatus(const QString &text)
{
    if (text == m_status) return;
    m_status = text;
    emit statusChanged(text);
}
