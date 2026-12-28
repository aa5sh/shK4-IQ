// Streaming adapter based on WDSP 2.2.0 nnr.c by Warren Pratt, NR0V.
// Copyright (C) 2026 Warren Pratt. GPL-2.0-or-later, see third_party/wdsp/LICENSE.
// Adapted 2026-12-28 for shK4-IQ's 48 kHz audio, FFT and embedded models.
#include "dsp/NoiseReducer.h"
#include "dsp/Fft.h"
#include <QFile>
#include <algorithm>
#include <array>
#include <numeric>
extern "C" {
#include "nnio.h"
#include "nnet.h"
}

namespace {
constexpr int N = 512, bins = N / 2 + 1, ratio = 3, taps = 51 * ratio;

// Kaiser-windowed low pass shared by the downsampler and polyphase interpolator.
double i0(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; term > 1e-15; ++k) {
        term *= x * x / (4. * k * k);
        sum += term;
    }
    return sum;
}

class WdspNnr final : public NoiseReducer {
public:
    WdspNnr(NNIO model, bool premium, bool cw)
        : m_hop(cw && premium ? 128 : 256),
          m_net(create_nnet(model, bins, 1, -24, 16000. / m_hop, cw ? 200 : 0, cw ? 3000 : 0))
    {
        constexpr double pi = std::numbers::pi, center = (taps - 1) / 2;
        for (int i = 0; i < taps; ++i) {
            const double x = i - center;
            const double sinc = x == 0 ? .3 : std::sin(.3 * pi * x) / (pi * x);
            m_filter[i] = sinc * i0(7.857 * std::sqrt(1 - x * x / (center * center)));
        }
        const double sum = std::accumulate(m_filter.begin(), m_filter.end(), 0.);
        for (auto &v : m_filter) v /= sum;
        for (int i = 0; i < N; ++i) m_window[i] = float(std::sin(pi * i / N));
    }

    ~WdspNnr() override { if (m_net) destroy_nnet(m_net); }
    bool valid() const { return m_net && ok_nnet(m_net); }
    // Analysis/overlap and block buffering, one hop of lookahead, two FIR delays.
    int latency() const override { return ratio * (N + m_hop) + taps - 1; }
    void setStrength(float s) override { setFloor_nnet(m_net, -6 - 36 * std::clamp(s, 0.f, 1.f)); }

    void process(float *x, int n) override
    {
        for (int i = 0; i < n; ++i) {
            m_input[taps - 1 + m_pos] = x[i];
            x[i] = m_output[m_pos];
            if (++m_pos == ratio * m_hop) {
                m_pos = 0;
                frame();
            }
        }
    }

private:
    void frame()
    {
        std::copy(m_time.begin() + m_hop, m_time.end(), m_time.begin());
        for (int i = 0; i < m_hop; ++i)
            m_time[N - m_hop + i] = float(std::inner_product(m_filter.begin(), m_filter.end(),
                                                             m_input.begin() + ratio * i, 0.));
        std::copy_n(m_input.begin() + ratio * m_hop, taps - 1, m_input.begin());
        for (int i = 0; i < N; ++i) m_z[i] = m_time[i] * m_window[i];
        m_fft.forward(m_z.data());
        for (int i = 0; i < bins; ++i) {
            m_re[i] = m_z[i].real();
            m_im[i] = m_z[i].imag();
        }
        run_nnet(m_net, m_re.data(), m_im.data(), m_yre.data(), m_yim.data());

        // Conjugate the spectrum to use the forward FFT for real synthesis.
        m_z[0] = float(m_yre[0]);
        m_z[N / 2] = float(m_yre[N / 2]);
        for (int i = 1; i < N / 2; ++i) {
            m_z[i] = Fft::C(float(m_yre[i]), -float(m_yim[i]));
            m_z[N - i] = std::conj(m_z[i]);
        }
        m_fft.forward(m_z.data());
        const float scale = 2.f * m_hop / (N * N);
        for (int i = 0; i < N; ++i) m_sum[i] += m_z[i].real() * m_window[i] * scale;
        for (int i = 0; i < m_hop; ++i) {
            std::copy_backward(m_history.begin(), m_history.end() - 1, m_history.end());
            m_history[0] = m_sum[i];
            for (int p = 0; p < ratio; ++p) {
                double y = 0;
                for (int j = 0; j < taps / ratio; ++j) y += m_history[j] * m_filter[ratio * j + p];
                m_output[ratio * i + p] = float(ratio * y);
            }
        }
        std::copy(m_sum.begin() + m_hop, m_sum.end(), m_sum.begin());
        std::fill(m_sum.end() - m_hop, m_sum.end(), 0.f);
    }

    const int m_hop;
    NNET m_net;
    Fft m_fft{N};
    int m_pos = 0;
    std::array<double, taps> m_filter{};
    std::array<float, ratio * N / 2 + taps - 1> m_input{};
    std::array<float, ratio * N / 2> m_output{};
    std::array<float, taps / ratio> m_history{};
    std::array<float, N> m_window{}, m_time{}, m_sum{};
    std::array<Fft::C, N> m_z{};
    std::array<double, bins> m_re{}, m_im{}, m_yre{}, m_yim{};
};
}

std::unique_ptr<NoiseReducer> makeWdspNnr(bool premium, bool cw)
{
    QFile file(QStringLiteral(":/wdsp/model%1.bin").arg((cw ? 2 : 0) + int(premium)));
    if (!file.open(QIODevice::ReadOnly)) return nullptr;
    const QByteArray data = file.readAll();
    NNIO model = nnio_open_mem(reinterpret_cast<const unsigned char *>(data.constData()), size_t(data.size()), "WDSP");
    if (!model) return nullptr;
    auto nr = std::make_unique<WdspNnr>(model, premium, cw);
    if (!nr->valid()) return nullptr;
    return nr;
}
