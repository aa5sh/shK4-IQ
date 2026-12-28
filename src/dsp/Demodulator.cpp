#include "dsp/Demodulator.h"
#include <algorithm>

namespace {
constexpr double kPi = std::numbers::pi;
double blackman(int i, int n)
{
    const double a = 2 * kPi * i / (n - 1);
    return .42 - .5 * std::cos(a) + .08 * std::cos(2 * a);
}
double sinc(double x) { return x == 0 ? 1 : std::sin(kPi * x) / (kPi * x); }
}

void Demodulator::resetStream()
{
    std::fill(m_input.begin(), m_input.end(), C{});
    std::fill(m_history.begin(), m_history.end(), C{});
    m_nco = m_pitch = {1, 0};
    m_previous = {};
    m_dc = m_deemphasis = 0;
    m_tones.resetDetection();
    m_squelch.reset();
}

void Demodulator::setTuning(const Tuning &t)
{
    if (t.lowHz != m_tuning.lowHz || t.highHz != m_tuning.highHz) m_filterStale = true;
    m_tuning = t;
    m_tones.setChannel(t.tuneHz, t.mode, t.lowHz, t.highHz);
    m_squelch.setChannel(t.tuneHz, t.mode, t.lowHz, t.highHz);
}

void Demodulator::buildDecimator(int step)
{
    // Flat past the widest AM/FM channel, stopped before it can alias back in.
    m_step = step;
    const int n = 16 * step + 1;
    m_decimator.assign(size_t(n), 1.f);
    if (step == 1) m_decimator.assign(1, 1.f);
    double sum = 0;
    for (int i = 0; i < int(m_decimator.size()) && step > 1; ++i) {
        const double h = sinc((i - n / 2) * 1.0 / step) * blackman(i, n);
        m_decimator[size_t(i)] = float(h);
        sum += h;
    }
    if (step > 1) for (float &h : m_decimator) h = float(h / sum);
    m_input.assign(m_decimator.size() - 1, C{});
}

void Demodulator::buildFilter()
{
    m_filterStale = false;
    const double width = std::max(20, m_tuning.highHz - m_tuning.lowHz);
    const double middle = (m_tuning.highHz + m_tuning.lowHz) / 2.;
    std::vector<double> h(kTaps);
    double sum = 0;
    for (int i = 0; i < kTaps; ++i)
        sum += h[size_t(i)] = sinc((i - kTaps / 2) * width / kRate) * blackman(i, kTaps);
    m_kernel.assign(kFft, C{});
    for (int i = 0; i < kTaps; ++i) {
        const double a = 2 * kPi * middle * (i - kTaps / 2) / kRate;
        m_kernel[size_t(i)] = C(std::complex<double>(std::cos(a), std::sin(a)) * h[size_t(i)] / sum);
    }
    m_fft.forward(m_kernel.data());
}

void Demodulator::filter(C *x, int n)       // overlap-save, no added latency
{
    std::copy(m_history.begin(), m_history.end(), m_work.begin());
    std::copy(x, x + n, m_work.begin() + kTaps - 1);
    std::fill(m_work.begin() + kTaps - 1 + n, m_work.end(), C{});
    std::copy(m_work.begin() + n, m_work.begin() + n + kTaps - 1, m_history.begin());
    m_fft.forward(m_work.data());
    // Inverse transform by conjugating around the forward one.
    for (int i = 0; i < kFft; ++i) {
        const C a = m_work[size_t(i)], b = m_kernel[size_t(i)];
        m_work[size_t(i)] = C(a.real() * b.real() - a.imag() * b.imag(),
                              -(a.real() * b.imag() + a.imag() * b.real()));
    }
    m_fft.forward(m_work.data());
    for (int i = 0; i < n; ++i)
        x[i] = std::conj(m_work[size_t(kTaps - 1 + i)]) * (1.f / kFft);
}

float Demodulator::detect(C z)
{
    switch (m_tuning.mode) {
    case 3: case 7: {           // carrier at the VFO, heard at the sidetone pitch
        const double a = 2 * kPi * m_tuning.cwPitchHz / kRate * (m_tuning.mode == 3 ? 1 : -1);
        m_pitch *= std::complex<double>(std::cos(a), std::sin(a));
        return 2 * (z * C(m_pitch)).real();
    }
    case 4: {
        const C d = z * std::conj(m_previous);
        m_previous = z;
        const float hz = std::norm(d) > 0 ? std::arg(d) * float(kRate / (2 * kPi)) : 0.f;
        m_deemphasis += .04f * (hz / 2500.f - m_deemphasis);        // -6 dB/octave above 300 Hz
        m_dc += .001f * (m_deemphasis - m_dc);                      // and removes mistuning
        return m_deemphasis - m_dc;
    }
    case 5: {
        const float a = std::abs(z);
        m_dc += .001f * (a - m_dc);
        return a - m_dc;
    }
    default:
        return 2 * z.real();
    }
}

bool Demodulator::process(const IqFrame &f, std::vector<float> &audio, std::vector<float> *open)
{
    m_base.clear();
    if (tune(f, m_base)) {
        hear(m_base, audio, open);
        return true;
    }
    audio.insert(audio.end(), m_base.size(), 0.f);
    if (open) open->insert(open->end(), m_base.size(), 0.f);
    return false;
}

bool Demodulator::tune(const IqFrame &f, std::vector<C> &base)
{
    if (f.discontinuity) resetStream();
    const int step = f.rate / kRate;
    const size_t count = f.samples.size() / size_t(step);
    const double offset = double(m_tuning.tuneHz - f.centerHz);
    if (std::abs(offset) >= f.rate / 2.) {
        base.insert(base.end(), count, C{});
        return false;
    }
    if (step != m_step) buildDecimator(step);

    const double a = -2 * kPi * offset / f.rate;
    const std::complex<double> turn(std::cos(a), std::sin(a));
    const size_t keep = m_decimator.size() - 1;
    m_input.resize(keep);
    m_input.reserve(keep + f.samples.size());
    for (const C &s : f.samples) {
        m_input.push_back(s * C(m_nco));
        m_nco *= turn;
    }
    m_nco /= std::abs(m_nco);

    for (size_t k = 0; k < count; ++k) {
        const C *x = m_input.data() + k * size_t(step);
        float re = 0, im = 0;
        for (size_t i = 0; i <= keep; ++i) {
            re += m_decimator[i] * x[i].real();
            im += m_decimator[i] * x[i].imag();
        }
        base.push_back({re, im});
    }
    std::copy(m_input.end() - std::ptrdiff_t(keep), m_input.end(), m_input.begin());
    return true;
}

void Demodulator::hear(std::vector<C> &base, std::vector<float> &audio, std::vector<float> *open)
{
    if (m_filterStale) buildFilter();
    m_pitch /= std::abs(m_pitch);
    const size_t count = base.size();
    m_tones.listen(base.data(), int(count));
    if (open) m_squelch.listen(base.data(), int(count));
    for (size_t at = 0; at < count; at += kChunk)
        filter(base.data() + at, int(std::min(count - at, size_t(kChunk))));
    m_tones.apply(base.data(), int(count));
    if (open) m_squelch.measure(base.data(), int(count), *open);
    for (const C &z : base) audio.push_back(detect(z));
}
