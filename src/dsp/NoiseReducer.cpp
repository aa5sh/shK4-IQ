#include "dsp/NoiseReducer.h"
#include "dsp/Fft.h"
#include <QCoreApplication>
#include <QFile>
#include <algorithm>
#include <array>
#include <cstring>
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

// Log-spectral amplitude estimator (Ephraim & Malah 1985) with speech-presence
// weighting (Cohen 2002). The noise spectrum is tracked continuously, also
// under speech, from the presence probability (Gerkmann & Hendriks 2012).
class SpectralReducer final : public NoiseReducer {
    static constexpr int N = 2048, kHop = N / 4, kBins = N / 2 + 1, kLearn = 12;
    using C = std::complex<float>;
public:
    SpectralReducer()
    {
        for (int i = 0; i < N; ++i)     // root-Hann in and out: overlaps sum to 2
            m_window[size_t(i)] = float(std::sin(std::numbers::pi * i / N));
        m_presence.fill(.5f);
        setStrength(.5f);
    }
    int latency() const override { return N; }
    void setStrength(float s) override
    {
        m_floor = fromDb(-6 - 28 * s);
        m_bias = 1 + s;
    }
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
        for (int i = 0; i < N; ++i) m_z[size_t(i)] = m_in[size_t(i)] * m_window[size_t(i)];
        std::copy(m_in.begin() + kHop, m_in.end(), m_in.begin());
        m_fft.forward(m_z.data());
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
        // Real output: rebuild the upper half, conjugated for the inverse.
        for (int k = 0; k < kBins; ++k) m_z[size_t(k)] = std::conj(m_z[size_t(k)]);
        for (int k = kBins; k < N; ++k) m_z[size_t(k)] = std::conj(m_z[size_t(N - k)]);
        m_fft.forward(m_z.data());
        for (int i = 0; i < N; ++i)
            m_sum[size_t(i)] += m_z[size_t(i)].real() * m_window[size_t(i)] * (.5f / N);
        std::copy_n(m_sum.begin(), kHop, m_out.begin());
        std::copy(m_sum.begin() + kHop, m_sum.end(), m_sum.begin());
        std::fill(m_sum.end() - kHop, m_sum.end(), 0.f);
    }
    Fft m_fft{N};
    std::array<float, N> m_window{}, m_in{}, m_sum{};
    std::array<float, kHop> m_out{};
    std::array<C, N> m_z{};
    std::array<float, kBins> m_noise{}, m_presence{}, m_clean{};
    float m_floor = .1f, m_bias = 1;
    int m_fill = 0, m_frames = 0;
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
        for (const QString &path : {app + "/../Resources/" + name, app + "/" + name, QString(DEEPFILTER_MODEL)}) {
            if (!QFile::exists(path)) continue;     // the library aborts on a missing file
            m_state = df_create(QFile::encodeName(path).constData(), 100, nullptr);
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
    void setStrength(float s) override { df_set_atten_lim(m_state, s >= .995f ? 100 : 6 + 34 * s); }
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

template <class T> std::unique_ptr<NoiseReducer> validOrNull()
{
    auto p = std::make_unique<T>();
    return p->valid() ? std::move(p) : nullptr;
}

// The neural methods sometimes take a real, off-air voice for noise and remove
// whole words. The spectral method runs alongside; where it clearly hears a
// signal that the network is erasing, its version is heard instead.
class GuardedReducer final : public NoiseReducer {
public:
    explicit GuardedReducer(std::unique_ptr<NoiseReducer> inner)
        : m_inner(std::move(inner)), m_check(NoiseReducer::create(NrMethod::Spectral)),
          m_latency(std::max(m_inner->latency(), m_check->latency())),
          m_dryLine(size_t(m_latency)), m_innerLine(size_t(m_latency - m_inner->latency())),
          m_checkLine(size_t(m_latency - m_check->latency())) {}
    int latency() const override { return m_latency; }
    void setStrength(float s) override { m_inner->setStrength(s); m_check->setStrength(s); }
    void process(float *x, int n) override
    {
        m_dry.assign(x, x + n);
        m_safe = m_dry;
        m_inner->process(x, n);
        m_check->process(m_safe.data(), n);
        for (int i = 0; i < n; ++i) {
            const float dry = m_dryLine.next(m_dry[size_t(i)]);
            const float net = m_innerLine.next(x[i]), safe = m_checkLine.next(m_safe[size_t(i)]);
            const auto follow = [](float &p, float v) { p += (v * v - p) / (.015f * 48000); };
            follow(m_pDry, dry);
            follow(m_pNet, net);
            follow(m_pSafe, safe);
            const bool erased = m_pSafe > .5f * m_pDry && m_pNet < .4f * m_pSafe;
            m_mix += erased ? (1 - m_mix) / (.005f * 48000) : -m_mix / (.1f * 48000);
            x[i] = net + m_mix * (safe - net);
        }
    }
private:
    struct Line {
        explicit Line(size_t n) : buffer(n) {}
        float next(float v)
        {
            if (buffer.empty()) return v;
            std::swap(v, buffer[at]);
            at = (at + 1) % buffer.size();
            return v;
        }
        std::vector<float> buffer;
        size_t at = 0;
    };
    std::unique_ptr<NoiseReducer> m_inner, m_check;
    int m_latency;
    Line m_dryLine, m_innerLine, m_checkLine;
    std::vector<float> m_dry, m_safe;
    float m_pDry = 0, m_pNet = 0, m_pSafe = 0, m_mix = 0;
};

std::unique_ptr<NoiseReducer> guarded(std::unique_ptr<NoiseReducer> nr)
{
    if (!nr) return nr;
    return std::make_unique<GuardedReducer>(std::move(nr));
}

}

std::unique_ptr<NoiseReducer> NoiseReducer::create(NrMethod m)
{
    switch (m) {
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
        return guarded(validOrNull<DeepFilterReducer>());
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
    return m >= NrMethod::Off && m <= NrMethod::DeepFilter;
}

const char *NoiseReducer::label(NrMethod m)
{
    switch (m) {
    case NrMethod::Off: return "Off";
    case NrMethod::Spectral: return "Spectral (LSA)";
    case NrMethod::RnNoise: return "RNNoise (neural)";
    case NrMethod::SpecBleach: return "SpecBleach";
    case NrMethod::DeepFilter: return "DeepFilter (neural)";
    }
    return "";
}
