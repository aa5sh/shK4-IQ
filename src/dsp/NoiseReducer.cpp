#include "dsp/NoiseReducer.h"
#include "dsp/Fft.h"
#include <QCoreApplication>
#include <QFile>
#include <algorithm>
#include <array>
#include <cstring>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
extern "C" {
#include "rnnoise.h"
#ifdef HAVE_SPECBLEACH
#include "specbleach_denoiser.h"
#endif
#ifdef HAVE_DEEPFILTER
// From DeepFilterNet's libDF/src/capi.rs.
struct DFState;
DFState *df_create(const char *modelPath, float attenuationLimitDb, const char *logLevel);
uintptr_t df_get_frame_length(DFState *);
void df_set_atten_lim(DFState *, float db);
void df_set_post_filter_beta(DFState *, float beta);
float df_process_frame(DFState *, float *in, float *out);
void df_free(DFState *);
#endif
}

namespace {
float fromDb(float db) { return std::pow(10.f, db / 20.f); }

// Exponential integral E1, Abramowitz & Stegun 5.1.53 and 5.1.56.
float expint1(float x)
{
    if (x < 1)
        return -std::log(x) - .57721566f
            + x * (.99999193f + x * (-.24991055f + x * (.05519968f + x * (-.00976004f + x * .00107857f))));
    const float n = x * (x * (x * (x + 8.5733287f) + 18.0590170f) + 8.6347609f) + .2677737f;
    const float d = x * (x * (x * (x + 9.5733223f) + 25.6329561f) + 21.0996531f) + 3.9584969f;
    return std::exp(-x) / x * n / d;
}

// Shared overlap-add for spectral methods. Both use a square-root Hann
// window on analysis and synthesis, with the scale set by the overlap.
template<int N, int kHop>
class SpectralFrames : public NoiseReducer {
protected:
    static constexpr int kBins = N / 2 + 1;
    std::array<Fft::C, N> m_z{};
    SpectralFrames()
    {
        for (int i = 0; i < N; ++i) m_window[size_t(i)] = float(std::sin(std::numbers::pi * i / N));
    }
    virtual void filter(float meanPower) = 0;
public:
    int latency() const override { return N; }
    void process(float *x, int n) override
    {
        for (int i = 0; i < n; ++i) {
            m_in[size_t(N - kHop + m_fill)] = x[i];
            x[i] = m_out[size_t(m_fill)];
            if (++m_fill == kHop) {
                m_fill = 0;
                frame();
            }
        }
    }
private:
    void frame()
    {
        float power = 0;
        for (int i = 0; i < N; ++i) {
            const float x = m_in[size_t(i)];
            power += x * x;
            m_z[size_t(i)] = x * m_window[size_t(i)];
        }
        std::copy(m_in.begin() + kHop, m_in.end(), m_in.begin());
        m_fft.forward(m_z.data());
        filter(power / N);
        // Real output: rebuild the upper half, conjugated for the inverse.
        for (int k = 0; k < kBins; ++k) m_z[size_t(k)] = std::conj(m_z[size_t(k)]);
        for (int k = kBins; k < N; ++k) m_z[size_t(k)] = std::conj(m_z[size_t(N - k)]);
        m_fft.forward(m_z.data());
        for (int i = 0; i < N; ++i)
            m_sum[size_t(i)] += m_z[size_t(i)].real() * m_window[size_t(i)] * (2.f * kHop / (N * N));
        std::copy_n(m_sum.begin(), kHop, m_out.begin());
        std::copy(m_sum.begin() + kHop, m_sum.end(), m_sum.begin());
        std::fill(m_sum.end() - kHop, m_sum.end(), 0.f);
    }
    Fft m_fft{N};
    std::array<float, N> m_window{}, m_in{}, m_sum{};
    std::array<float, kHop> m_out{};
    int m_fill = 0;
};

// Log-spectral amplitude estimator (Ephraim & Malah 1985) with speech-presence
// weighting (Cohen 2002). The noise spectrum is tracked continuously, also
// under speech, from the presence probability (Gerkmann & Hendriks 2012).
class SpectralReducer final : public SpectralFrames<2048, 512> {
    static constexpr int kLearn = 12;
public:
    SpectralReducer()
    {
        m_presence.fill(.5f);
        setStrength(.5f);
    }
    void setStrength(float s) override
    {
        m_floor = fromDb(-6 - 28 * s);
        m_bias = 1 + s;
    }
private:
    void filter(float) override
    {
        const bool learning = m_frames < kLearn;
        for (int k = 0; k < kBins; ++k) {
            const size_t i = size_t(k);
            const float p = std::norm(m_z[i]) + 1e-9f;
            float &noise = m_noise[i];
            if (learning) {
                noise += (p - noise) / float(m_frames + 1);
            } else {
                constexpr float xi1 = 31.6f;            // 15 dB assumed for speech
                float h = 1 / (1 + (1 + xi1) * std::exp(-std::min(p / noise, 80.f) * xi1 / (1 + xi1)));
                m_presence[i] += .1f * (h - m_presence[i]);
                if (m_presence[i] > .99f) h = std::min(h, .99f);    // never stops adapting
                noise = .8f * noise + .2f * (h * noise + (1 - h) * p);
            }
            const float n = noise * m_bias;
            const float post = std::min(p / n, 1000.f);
            const float prior = std::max(.97f * m_clean[i] / n + .03f * std::max(post - 1, 0.f), .003f);
            const float v = std::max(prior / (1 + prior) * post, 1e-6f);
            const float lsa = std::min(1.f, prior / (1 + prior) * std::exp(.5f * expint1(v)));
            const float present = 1 / (1 + (1 + prior) * std::exp(-std::min(v, 80.f)));
            const float g = std::max(m_floor, std::pow(lsa, present) * std::pow(m_floor, 1 - present));
            m_clean[i] = lsa * lsa * p;
            m_z[i] *= g;
        }
        ++m_frames;
    }
    std::array<float, kBins> m_noise{}, m_presence{}, m_clean{};
    float m_floor = .1f, m_bias = 1;
    int m_frames = 0;
};

// MNR follows the minimum-statistics Wiener estimator in AetherSDR's
// MacNRFilter (see ACKNOWLEDGMENTS.md). Each receiver has its own history.
class MnrReducer final : public SpectralFrames<1024, 512> {
    static constexpr int kHistory = 25;   // 267 ms at 48 kHz
    struct Bin {
        std::array<float, kHistory> history{};
        float smooth = 0, noise = 0, post = 1, gain = 1;
    };
public:
    MnrReducer() { setStrength(.5f); }
    void setStrength(float s) override
    {
        // Even steps in maximum attenuation (0 to 26 dB). Keep the
        // estimator running at zero so increasing strength is immediate.
        m_mix = (1 - std::pow(.05f, std::clamp(s, 0.f, 1.f))) / .95f;
    }
private:
    void filter(float meanPower) override
    {
        const bool learn = meanPower >= 1e-8f;  // freeze during mute and TX gaps
        for (int i = 0; i < kBins; ++i) {
            auto &b = m_bins[i];
            if (learn) {
                const float power = std::norm(m_z[i]);
                if (!m_ready) {
                    b.smooth = power;
                    b.history.fill(power);
                    b.noise = std::max(1e-10f, .25f * power);
                } else {
                    b.smooth += .2f * (power - b.smooth);
                    b.history[m_next] = b.smooth;
                    // Debias the minimum. Follow falling noise immediately,
                    // but let it rise slowly to avoid chasing syllables.
                    const float minimum = *std::min_element(b.history.begin(), b.history.end());
                    const float target = std::max(1e-10f, 1.85f * minimum);
                    b.noise = target < b.noise ? target : std::lerp(b.noise, target, .1f);
                }
                const float post = power / b.noise;
                const float prior = .92f * b.gain * b.gain * b.post + .08f * std::max(0.f, post - 1);
                const float wiener = std::max(.05f, prior / (prior + 2));
                b.gain += .3f * (wiener - b.gain);
                b.post = post;
            }
            m_z[i] *= std::lerp(1.f, b.gain, m_mix);
        }
        if (learn) {
            m_ready = true;
            m_next = (m_next + 1) % kHistory;
        }
    }
    std::array<Bin, kBins> m_bins{};
    int m_next = 0;
    bool m_ready = false;
    float m_mix = 0;
};

// Xiph RNNoise: a small recurrent network trained to keep speech.
class RnNoiseReducer final : public NoiseReducer {
    static constexpr int kFrame = 480;
public:
    RnNoiseReducer()
    {
        static RNNModel *const model = [] {
            // The network reads its weights in place, so they stay loaded and aligned.
            QFile f(":/rnnoise/weights.bin");
            if (!f.open(QIODevice::ReadOnly)) return static_cast<RNNModel *>(nullptr);
            const QByteArray raw = f.readAll();
            void *p = ::operator new(size_t(raw.size()), std::align_val_t(64));
            std::memcpy(p, raw.constData(), size_t(raw.size()));
            return rnnoise_model_from_buffer(p, int(raw.size()));
        }();
        if (model) m_state = rnnoise_create(model);
    }
    ~RnNoiseReducer() override { if (m_state) rnnoise_destroy(m_state); }
    bool valid() const { return m_state; }
    int latency() const override { return 3 * kFrame; }    // buffering + look-ahead + overlap
    void setStrength(float s) override { m_dry = s >= .995f ? 0.f : fromDb(-6 - 30 * s); }
    void process(float *x, int n) override
    {
        for (int i = 0; i < n; ++i) {
            m_in[m_fill] = x[i] * 32768.f;
            x[i] = m_out[m_fill] / 32768.f;
            if (++m_fill == kFrame) {
                m_fill = 0;
                rnnoise_process_frame_with_dry_mix(m_state, m_out, m_in, m_dry);
            }
        }
    }
private:
    DenoiseState *m_state = nullptr;
    float m_in[kFrame]{}, m_out[kFrame]{}, m_dry = 0;
    int m_fill = 0;
};

#ifdef HAVE_SPECBLEACH
// libspecbleach: spectral subtraction with psychoacoustic masking.
class SpecBleachReducer final : public NoiseReducer {
public:
    SpecBleachReducer() : m_handle(specbleach_initialize(48000, 40.f)) { if (m_handle) setStrength(.5f); }
    ~SpecBleachReducer() override { if (m_handle) specbleach_free(m_handle); }
    bool valid() const { return m_handle; }
    int latency() const override { return int(specbleach_get_latency(m_handle)); }
    void setStrength(float s) override
    {
        SpectralBleachDenoiserParameters p{};
        p.adaptive_noise = 1;
        p.noise_estimation_method = 0;
        p.reduction_amount = 6 + 28 * s;
        p.smoothing_factor = 50;
        p.masking_depth = .5f;
        p.suppression_strength = .2f + .8f * s;
        specbleach_load_parameters(m_handle, p);
    }
    void process(float *x, int n) override
    {
        m_buffer.resize(size_t(n));
        specbleach_process(m_handle, uint32_t(n), x, m_buffer.data());
        std::copy(m_buffer.begin(), m_buffer.end(), x);
    }
private:
    SpectralBleachHandle m_handle;
    std::vector<float> m_buffer;
};
#endif

#ifdef HAVE_DEEPFILTER
// DeepFilterNet 3: a larger network that also restores the fine structure of
// voiced speech between the noise.
class DeepFilterReducer final : public NoiseReducer {
    static constexpr int kFrame = 480;
public:
    DeepFilterReducer()
    {
        const QString name = "DeepFilterNet3_onnx.tar.gz";
        const QString app = QCoreApplication::applicationDirPath();
        for (const QString &path : {app + "/../Resources/" + name, app + "/" + name}) {
            if (!QFile::exists(path)) continue;     // the library aborts on a missing file
            m_state = df_create(path.toUtf8().constData(), 100, nullptr);
            break;
        }
        if (m_state && df_get_frame_length(m_state) != kFrame) {
            df_free(m_state);
            m_state = nullptr;
        }
    }
    ~DeepFilterReducer() override { if (m_state) df_free(m_state); }
    bool valid() const { return m_state; }
    int latency() const override { return 4 * kFrame; }     // buffering + overlap + two frames ahead
    void setStrength(float s) override { df_set_atten_lim(m_state, 100 * std::clamp(s, 0.f, 1.f)); }
    void setPostFilterBeta(float beta) override { df_set_post_filter_beta(m_state, std::clamp(beta, 0.f, .30f)); }
    void process(float *x, int n) override
    {
        for (int i = 0; i < n; ++i) {
            m_in[m_fill] = x[i];
            x[i] = m_out[m_fill];
            if (++m_fill == kFrame) {
                m_fill = 0;
                df_process_frame(m_state, m_in, m_out);
            }
        }
    }
private:
    DFState *m_state = nullptr;
    float m_in[kFrame]{}, m_out[kFrame]{};
    int m_fill = 0;
};
#endif

// On a Mac, DeepFilterNet's math library uses the matrix unit of Apple's
// processors without asking whether there is one. A virtual machine has none,
// and the app would crash. K4IQ_NO_DEEPFILTER=1 is for other such cases.
bool canRunDeepFilter()
{
    if (qEnvironmentVariableIntValue("K4IQ_NO_DEEPFILTER")) return false;
#ifdef __APPLE__
    int virtualMachine = 0;
    size_t size = sizeof virtualMachine;
    if (!sysctlbyname("kern.hv_vmm_present", &virtualMachine, &size, nullptr, 0) && virtualMachine) return false;
#endif
    return true;
}

template <class T> std::unique_ptr<NoiseReducer> validOrNull()
{
    auto p = std::make_unique<T>();
    return p->valid() ? std::move(p) : nullptr;
}

// The neural methods sometimes take a real, off-air voice for noise and remove
// words, or parts of them. This compares what went in and what came out in
// narrow bands. Where the input stands clear of the noise but the network has
// erased it, the input is heard instead, less the noise expected in it.
class GuardedReducer final : public NoiseReducer {
    static constexpr int N = 1024, kHop = N / 4, kBins = N / 2 + 1, kLearn = 24;
    using C = std::complex<float>;
public:
    explicit GuardedReducer(std::unique_ptr<NoiseReducer> inner)
        : m_inner(std::move(inner)), m_line(size_t(m_inner->latency()))
    {
        for (int i = 0; i < N; ++i) m_window[size_t(i)] = float(std::sin(std::numbers::pi * i / N));
        m_presence.fill(.5f);
        // 140 Hz wide at first, a sixth of the frequency further up.
        for (int k = 1; k < kBins; k += std::max(3, k / 6)) m_edges.push_back(k);
        m_edges.push_back(kBins);
        m_bands.resize(m_edges.size() - 1);
    }
    int latency() const override { return m_inner->latency() + N; }
    void setStrength(float s) override { m_inner->setStrength(s); }
    void setPostFilterBeta(float beta) override { m_inner->setPostFilterBeta(beta); }
    void process(float *x, int n) override
    {
        m_dry.assign(x, x + n);
        m_inner->process(x, n);
        for (int i = 0; i < n; ++i) {
            float dry = m_dry[size_t(i)];
            std::swap(dry, m_line[m_at]);
            m_at = (m_at + 1) % m_line.size();
            // Dry and reduced share one transform, as real and imaginary part.
            m_in[size_t(N - kHop + m_fill)] = {dry, x[i]};
            x[i] = m_out[size_t(m_fill)];
            if (++m_fill == kHop) {
                m_fill = 0;
                frame();
            }
        }
    }
private:
    struct Band { float dry = 0, net = 0, noise = 0, mix = 0, low = 1e9f, lowNext = 1e9f; };
    // Tuned on off-air recordings: voice kept against noise let through.
    static constexpr float kSpeechClear = 2.5f, kNoiseClear = 5;    // over the noise, in power
    static constexpr float kErased = .4f;       // of the voice's power left
    static constexpr float kSmooth = .4f;       // 5 ms frames
    static constexpr float kRise = .1f;         // per frame
    static constexpr float kLowest = 4;         // mean noise over its quietest moment

    void frame()
    {
        for (int i = 0; i < N; ++i) m_z[size_t(i)] = m_in[size_t(i)] * m_window[size_t(i)];
        std::copy(m_in.begin() + kHop, m_in.end(), m_in.begin());
        // Digital silence, at the start or outside the span, says nothing about the noise.
        const bool silent = std::all_of(m_in.begin(), m_in.end() - kHop, [](C v) { return v.real() == 0; });
        if (silent) {
            m_frames = 0;
            m_evidence = 0;
            for (Band &v : m_bands) v = {};
        }
        m_fft.forward(m_z.data());
        for (int k = 0; k < kBins; ++k) {
            const size_t i = size_t(k);
            const C a = m_z[i], b = std::conj(m_z[size_t((N - k) % N)]);
            m_d[i] = .5f * (a + b);
            m_n[i] = C(0, -.5f) * (a - b);
            track(i, std::norm(m_d[i]) + 1e-9f);
        }
        const bool learning = m_frames < kLearn;
        ++m_frames;
        float evidence = 0;
        for (size_t b = 0; b < m_bands.size(); ++b) {
            Band &v = m_bands[b];
            float dry = 0, net = 0, noise = 0;
            for (size_t k = size_t(m_edges[b]); k < size_t(m_edges[b + 1]); ++k) {
                dry += std::norm(m_d[k]);
                net += std::norm(m_n[k]);
                noise += m_noise[k];
            }
            v.dry += kSmooth * (dry - v.dry);
            v.net += kSmooth * (net - v.net);
            // The quietest moment of the last 1 to 2 s bounds the estimate, which
            // creeps up under continuous speech.
            if (learning) v.low = v.lowNext = 1e9f;
            else if (m_frames % 188 == 0) {
                v.low = v.lowNext;
                v.lowNext = v.dry;
            }
            v.lowNext = std::min(v.lowNext, v.dry);
            v.low = std::min(v.low, v.dry);
            v.noise = std::min(noise, kLowest * v.low);
            evidence += std::clamp(std::log(v.dry / (v.noise + 1e-9f)), 0.f, 2.f);
        }
        // Speech stands out in several bands at once; a chance peak of the noise in one.
        m_evidence += .15f * (evidence / float(m_bands.size()) - m_evidence);
        const float speech = std::clamp((m_evidence - .7f) / .6f, 0.f, 1.f);
        const float threshold = kNoiseClear + speech * (kSpeechClear - kNoiseClear);
        for (size_t b = 0; b < m_bands.size(); ++b) {
            Band &v = m_bands[b];
            const float voice = std::max(v.dry - v.noise, 0.f);
            const float clear = std::clamp(v.dry / (threshold * v.noise + 1e-9f) - 1, 0.f, 1.f);
            const float erased = std::clamp(2 - 2 * v.net / (kErased * voice + 1e-9f), 0.f, 1.f);
            const float want = learning ? 0 : clear * erased;
            // Rising over 50 ms leaves static crashes to the network.
            v.mix = want > v.mix ? std::min(want, v.mix + kRise) : std::max(want, v.mix * .8f);
            const float wiener = std::sqrt(voice / (v.dry + 1e-9f));
            for (size_t k = size_t(m_edges[b]); k < size_t(m_edges[b + 1]); ++k)
                m_n[k] += v.mix * (wiener * m_d[k] - m_n[k]);
        }
        // Real output: rebuild the upper half, conjugated for the inverse.
        for (int k = 0; k < kBins; ++k) m_z[size_t(k)] = std::conj(m_n[size_t(k)]);
        for (int k = kBins; k < N; ++k) m_z[size_t(k)] = m_n[size_t(N - k)];
        m_fft.forward(m_z.data());
        for (int i = 0; i < N; ++i) m_sum[size_t(i)] += m_z[size_t(i)].real() * m_window[size_t(i)] * (.5f / N);
        std::copy_n(m_sum.begin(), kHop, m_out.begin());
        std::copy(m_sum.begin() + kHop, m_sum.end(), m_sum.begin());
        std::fill(m_sum.end() - kHop, m_sum.end(), 0.f);
    }
    // The noise under the signal, as in SpectralReducer.
    void track(size_t i, float p)
    {
        float &noise = m_noise[i];
        if (m_frames < kLearn) {
            noise += (p - noise) / float(m_frames + 1);
            return;
        }
        constexpr float xi1 = 31.6f;
        float h = 1 / (1 + (1 + xi1) * std::exp(-std::min(p / noise, 80.f) * xi1 / (1 + xi1)));
        m_presence[i] += .05f * (h - m_presence[i]);
        if (m_presence[i] > .99f) h = std::min(h, .99f);
        noise += .1f * (1 - h) * (p - noise);
    }
    std::unique_ptr<NoiseReducer> m_inner;
    std::vector<float> m_line, m_dry;
    std::vector<int> m_edges;
    std::vector<Band> m_bands;
    size_t m_at = 0;
    Fft m_fft{N};
    std::array<float, N> m_window{}, m_sum{};
    std::array<C, N> m_in{}, m_z{};
    std::array<C, kBins> m_d{}, m_n{};
    std::array<float, kHop> m_out{};
    std::array<float, kBins> m_noise{}, m_presence{};
    float m_evidence = 0;
    int m_fill = 0, m_frames = 0;
};

std::unique_ptr<NoiseReducer> guarded(std::unique_ptr<NoiseReducer> nr)
{
    if (!nr) return nr;
    return std::make_unique<GuardedReducer>(std::move(nr));
}

}

std::unique_ptr<NoiseReducer> makeWdspNnr(bool premium, bool cw);

std::unique_ptr<NoiseReducer> NoiseReducer::create(NrMethod m, bool cw)
{
    switch (m) {
    case NrMethod::NnrStandard:
    case NrMethod::NnrPremium: {
        auto nr = makeWdspNnr(m == NrMethod::NnrPremium, cw);
        if (cw) return nr;
        return guarded(std::move(nr));
    }
    case NrMethod::Mnr: return std::make_unique<MnrReducer>();
    case NrMethod::Off: break;
    case NrMethod::Spectral: return std::make_unique<SpectralReducer>();
    case NrMethod::RnNoise: return guarded(validOrNull<RnNoiseReducer>());
    case NrMethod::SpecBleach:
#ifdef HAVE_SPECBLEACH
        return validOrNull<SpecBleachReducer>();
#endif
        break;
    case NrMethod::DeepFilter:
#ifdef HAVE_DEEPFILTER
        if (canRunDeepFilter()) return guarded(validOrNull<DeepFilterReducer>());
#endif
        break;
    }
    return nullptr;
}

bool NoiseReducer::available(NrMethod m)
{
#ifndef HAVE_SPECBLEACH
    if (m == NrMethod::SpecBleach) return false;
#endif
#ifndef HAVE_DEEPFILTER
    if (m == NrMethod::DeepFilter) return false;
#endif
    if (m == NrMethod::DeepFilter && !canRunDeepFilter()) return false;
    return m >= NrMethod::Off && m <= NrMethod::Mnr;
}

const char *NoiseReducer::label(NrMethod m)
{
    switch (m) {
    case NrMethod::NnrStandard: return "NNR Standard";
    case NrMethod::NnrPremium: return "NNR Premium";
    case NrMethod::Mnr: return "MNR (Wiener)";
    case NrMethod::Off: return "Off";
    case NrMethod::Spectral: return "Spectral (LSA)";
    case NrMethod::RnNoise: return "RNNoise (neural)";
    case NrMethod::SpecBleach: return "SpecBleach";
    case NrMethod::DeepFilter: return "DFNR (DeepFilterNet3)";
    }
    return "";
}
