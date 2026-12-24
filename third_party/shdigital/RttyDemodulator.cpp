// SPDX-License-Identifier: GPL-3.0-or-later
#include "shdigi/rtty/RttyDemodulator.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace shdigi::rtty {
namespace {

constexpr int kDecimation = 12;  // 12 kHz -> 1 kHz decision rate
constexpr double kDecisionRate = static_cast<double>(RttyDemodulator::kInputRate) / kDecimation;
constexpr std::size_t kHistorySamples = RttyDemodulator::kInputRate;  // one second
constexpr double kTwoPi = 2.0 * std::numbers::pi;
// Squelch on the ratio of tone energy to energy midway between the tones.
constexpr double kSquelchOpen = 4.0;
constexpr double kSquelchClose = 2.5;
constexpr double kEdgeThreshold = 0.1;

double decayAverage(const double average, const double input, const double weight) {
  return average + (input - average) / std::max(1.0, weight);
}

}  // namespace

RttyDemodulator::RttyDemodulator(const RttySettings& settings)
    : history_(kHistorySamples, 0.0f) {
  configure(settings);
}

void RttyDemodulator::configure(const RttySettings& settings) {
  settings_ = settings;
  settings_.shiftHz = std::clamp(settings_.shiftHz, 50.0, 1000.0);
  settings_.baud = std::clamp(settings_.baud, 20.0, 110.0);
  settings_.centerHz = std::clamp(settings_.centerHz, settings_.shiftHz / 2 + 100.0,
                                  3000.0 - settings_.shiftHz / 2);
  baudot_.unshiftOnSpace = settings_.unshiftOnSpace;
  samplesPerBit_ = kDecisionRate / settings_.baud;
  const auto window = static_cast<std::size_t>(std::max(2L, std::lround(samplesPerBit_)));
  for (Tone* tone : {&mark_, &space_, &center_}) {
    tone->window.assign(window, {});
    tone->windowIndex = 0;
    tone->windowSum = {};
    tone->accumulator = {};
    tone->peak = 0.0;
  }
  setupTones();
  reset();
}

void RttyDemodulator::setupTones() {
  const double half = settings_.shiftHz / 2.0;
  const double markHz = settings_.centerHz + (settings_.reverse ? -half : half);
  const double spaceHz = settings_.centerHz + (settings_.reverse ? half : -half);
  mark_.step = kTwoPi * markHz / kInputRate;
  space_.step = kTwoPi * spaceHz / kInputRate;
  center_.step = kTwoPi * settings_.centerHz / kInputRate;
}

void RttyDemodulator::reset() {
  baudot_.reset();
  state_ = State::idle;
  lineMark_ = false;
  bitClock_ = 0.0;
  decimationCount_ = 0;
  noiseFloor_ = 0.0;
  signalPower_ = noisePower_ = 0.0;
  squelchOpen_ = false;
  quality_ = 0.0f;
  samplesSinceAfc_ = 0;
  for (Tone* tone : {&mark_, &space_, &center_}) {
    std::fill(tone->window.begin(), tone->window.end(), std::complex<double>{});
    tone->windowSum = {};
    tone->accumulator = {};
    tone->peak = 0.0;
  }
}

double RttyDemodulator::envelope(Tone& tone, const std::complex<double> sample) {
  tone.windowSum += sample - tone.window[tone.windowIndex];
  tone.window[tone.windowIndex] = sample;
  tone.windowIndex = (tone.windowIndex + 1) % tone.window.size();
  return std::abs(tone.windowSum) / static_cast<double>(tone.window.size());
}

void RttyDemodulator::process(const std::span<const float> samples, std::vector<RttyText>& out) {
  for (const float raw : samples) {
    const double x = std::isfinite(raw) ? raw : 0.0;
    history_[historyIndex_] = static_cast<float>(x);
    historyIndex_ = (historyIndex_ + 1) % history_.size();
    if (historyIndex_ == 0) historyFull_ = true;

    for (Tone* tone : {&mark_, &space_, &center_}) {
      tone->accumulator += x * std::polar(1.0, -tone->phase);
      tone->phase += tone->step;
      if (tone->phase > kTwoPi) tone->phase -= kTwoPi;
    }
    if (++decimationCount_ < kDecimation) continue;
    decimationCount_ = 0;
    const double m = envelope(mark_, mark_.accumulator / double(kDecimation));
    const double s = envelope(space_, space_.accumulator / double(kDecimation));
    const double c = envelope(center_, center_.accumulator / double(kDecimation));
    mark_.accumulator = space_.accumulator = center_.accumulator = {};

    // Envelope peaks: fast attack, slow decay. Shared noise floor: fast
    // down, slow up. (Kok Chen W7AY's "optimal ATC", as used by fldigi.)
    const double attack = samplesPerBit_ / 4.0;
    const double decay = samplesPerBit_ * 16.0;
    mark_.peak = decayAverage(mark_.peak, m, m > mark_.peak ? attack : decay);
    space_.peak = decayAverage(space_.peak, s, s > space_.peak ? attack : decay);
    const double low = std::min(m, s);
    noiseFloor_ = decayAverage(noiseFloor_, low, low < noiseFloor_ ? attack : samplesPerBit_ * 48.0);
    const double nf = noiseFloor_;
    const double mc = std::clamp(m, nf, std::max(nf, mark_.peak));
    const double sc = std::clamp(s, nf, std::max(nf, space_.peak));
    const double mp = mark_.peak - nf;
    const double sp = space_.peak - nf;
    const double v = (mc - nf) * mp - (sc - nf) * sp - 0.25 * (mp * mp - sp * sp);
    const double scale = std::max({mp * mp, sp * sp, 1e-18});
    const double vn = std::clamp(v / scale, -1.0, 1.0);

    // Squelch: strongest tone against the quiet gap between the tones.
    signalPower_ = decayAverage(signalPower_, std::max(m, s) * std::max(m, s), samplesPerBit_ * 8.0);
    noisePower_ = decayAverage(noisePower_, c * c, samplesPerBit_ * 8.0);
    const double snr = signalPower_ / std::max(noisePower_, 1e-18);
    if (squelchOpen_ ? snr < kSquelchClose : snr > kSquelchOpen) squelchOpen_ = !squelchOpen_;

    decideSample(vn, out);

    if (settings_.afc && squelchOpen_ && (samplesSinceAfc_ += kDecimation) >= kInputRate / 2) {
      samplesSinceAfc_ = 0;
      runAfc();
    }
  }
}

void RttyDemodulator::decideSample(const double v, std::vector<RttyText>& out) {
  if (state_ == State::idle) {
    if (v > kEdgeThreshold) {
      lineMark_ = true;
    } else if (v < -kEdgeThreshold && lineMark_) {
      // Mark-to-space: the start bit's leading edge. The matched filter's
      // zero crossing trails the edge by half a bit, so each bit's best
      // sampling point is (k + 0.5) bits after this moment.
      state_ = State::receiving;
      bitClock_ = 0.0;
      bitSum_.fill(0.0);
      bitCount_.fill(0);
    }
    return;
  }
  bitClock_ += 1.0;
  const double position = bitClock_ / samplesPerBit_;
  const auto bit = static_cast<std::size_t>(position);
  const double fraction = position - static_cast<double>(bit);
  if (bit < bitSum_.size() && fraction >= 0.25 && fraction <= 0.75) {
    bitSum_[bit] += v;
    ++bitCount_[bit];
  }
  if (bit == 0 && fraction > 0.75 && bitSum_[0] >= 0.0) {
    // The "start bit" was mark at its centre: noise, not a character.
    state_ = State::idle;
    lineMark_ = v > 0;
    return;
  }
  if (position >= 6.75) {
    finishCharacter(out);
    state_ = State::idle;
    lineMark_ = v > 0;
  }
}

void RttyDemodulator::finishCharacter(std::vector<RttyText>& out) {
  double margin = 0.0;
  std::array<double, 7> average{};
  for (std::size_t i = 0; i < average.size(); ++i) {
    average[i] = bitCount_[i] ? bitSum_[i] / bitCount_[i] : 0.0;
    margin += std::abs(average[i]);
  }
  margin /= static_cast<double>(average.size());
  const bool framed = average[0] < 0.0 && average[6] > 0.0;
  if (!framed) return;
  std::uint8_t code = 0;
  for (int i = 0; i < 5; ++i)
    if (average[static_cast<std::size_t>(i + 1)] > 0.0) code |= static_cast<std::uint8_t>(1u << i);
  quality_ = static_cast<float>(0.8 * quality_ + 0.2 * margin);
  if (!squelchOpen_) return;
  auto text = baudot_.decode(code);
  if (!text.empty()) out.push_back({std::move(text), static_cast<float>(1.0 - margin)});
}

double RttyDemodulator::goertzelPower(const double hz) const {
  const std::size_t count = historyFull_ ? history_.size() : historyIndex_;
  const std::size_t start = historyFull_ ? historyIndex_ : 0;
  const double coefficient = 2.0 * std::cos(kTwoPi * hz / kInputRate);
  double s1 = 0.0, s2 = 0.0;
  for (std::size_t n = 0; n < count; ++n) {
    const double window = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(n) / static_cast<double>(count));
    const double s0 = history_[(start + n) % history_.size()] * window + coefficient * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  return s1 * s1 + s2 * s2 - coefficient * s1 * s2;
}

double RttyDemodulator::locate(const double approxHz, const double rangeHz,
                               const double minRatio) const {
  const std::size_t count = historyFull_ ? history_.size() : historyIndex_;
  if (count < kHistorySamples / 2) return approxHz;
  const double step = rangeHz > 30.0 ? 2.0 : 1.0;
  const double half = settings_.shiftHz / 2.0;
  std::vector<double> scores;
  double bestHz = approxHz, bestScore = -1.0;
  for (double hz = approxHz - rangeHz; hz <= approxHz + rangeHz + 1e-9; hz += step) {
    if (hz - half < 100.0 || hz + half > 3000.0) continue;
    // Geometric mean: both tones of a pair must be present.
    const double score = std::sqrt(goertzelPower(hz - half) * goertzelPower(hz + half));
    scores.push_back(score);
    if (score > bestScore) { bestScore = score; bestHz = hz; }
  }
  if (scores.size() < 3) return approxHz;
  std::nth_element(scores.begin(), scores.begin() + static_cast<std::ptrdiff_t>(scores.size() / 2), scores.end());
  const double median = scores[scores.size() / 2];
  return bestScore > minRatio * median ? bestHz : approxHz;
}

void RttyDemodulator::runAfc() {
  // Small, gradual corrections: AFC follows drift, it does not jump signals.
  const double best = locate(settings_.centerHz, 25.0, 1.2);
  const double delta = best - settings_.centerHz;
  if (std::abs(delta) < 1.5) return;
  settings_.centerHz += std::clamp(delta * 0.5, -5.0, 5.0);
  setupTones();
}

}  // namespace shdigi::rtty
