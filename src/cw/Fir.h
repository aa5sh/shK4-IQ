#pragma once
#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

// What the skimmers' channels are made of.
namespace fir {
constexpr double kTwoPi = 2 * std::numbers::pi;

inline std::vector<float> lowpass(int taps, double cutoff)      // cutoff as a fraction of the rate; Blackman
{
    std::vector<double> h(size_t(taps), 0.);
    double sum = 0;
    for (int i = 0; i < taps; ++i) {
        const double t = i - (taps - 1) / 2., w = .42 - .5 * std::cos(kTwoPi * i / (taps - 1)) + .08 * std::cos(2 * kTwoPi * i / (taps - 1));
        sum += h[size_t(i)] = w * (t == 0 ? 2 * cutoff : std::sin(kTwoPi * cutoff * t) / (std::numbers::pi * t));
    }
    std::vector<float> f;
    for (double v : h) f.push_back(float(v / sum));
    return f;
}

inline std::complex<float> dot(const std::complex<float> *x, const std::vector<float> &h)
{
    float re = 0, im = 0;
    for (size_t i = 0; i < h.size(); ++i) {
        re += x[i].real() * h[i];
        im += x[i].imag() * h[i];
    }
    return {re, im};
}

// Appends x to `out`, shifted down by `cycles` a sample.
inline void mix(const std::complex<float> *x, size_t n, double cycles, double &phase, std::vector<std::complex<float>> &out)
{
    const size_t at = out.size();
    out.resize(at + n);
    std::complex<double> z = std::polar(1., phase);
    const std::complex<double> turn = std::polar(1., -kTwoPi * cycles);
    for (size_t i = 0; i < n; ++i) {
        const float c = float(z.real()), s = float(z.imag());
        out[at + i] = {x[i].real() * c - x[i].imag() * s, x[i].real() * s + x[i].imag() * c};
        z = {z.real() * turn.real() - z.imag() * turn.imag(), z.real() * turn.imag() + z.imag() * turn.real()};
    }
    phase = std::arg(z);
}
}
