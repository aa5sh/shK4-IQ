#pragma once
#include <cmath>
#include <complex>
#include <numbers>
#include <utility>
#include <vector>

// In-place radix-2 complex FFT with precomputed tables. Size must be a power of 2.
class Fft {
public:
    using C = std::complex<float>;
    explicit Fft(int size) : m_twiddle(size_t(size / 2)), m_reverse(size_t(size))
    {
        for (int i = 0; i < size / 2; ++i) {
            const double a = -2 * std::numbers::pi * i / size;
            m_twiddle[size_t(i)] = C(float(std::cos(a)), float(std::sin(a)));
        }
        for (int i = 1, j = 0; i < size; ++i) {
            int bit = size >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            m_reverse[size_t(i)] = j;
        }
    }
    int size() const { return int(m_reverse.size()); }
    void forward(C *x) const
    {
        const int n = size();
        for (int i = 0; i < n; ++i)
            if (i < m_reverse[size_t(i)]) std::swap(x[i], x[m_reverse[size_t(i)]]);
        for (int len = 2; len <= n; len <<= 1) {
            const int half = len / 2, stride = n / len;
            for (int base = 0; base < n; base += len) {
                for (int k = 0; k < half; ++k) {
                    // Written out: std::complex operator* carries NaN checks.
                    const C w = m_twiddle[size_t(k * stride)], b = x[base + k + half], a = x[base + k];
                    const C t(b.real() * w.real() - b.imag() * w.imag(),
                              b.real() * w.imag() + b.imag() * w.real());
                    x[base + k] = a + t;
                    x[base + k + half] = a - t;
                }
            }
        }
    }
private:
    std::vector<C> m_twiddle;
    std::vector<int> m_reverse;
};
