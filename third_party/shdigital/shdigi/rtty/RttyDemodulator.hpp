// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "shdigi/rtty/Baudot.hpp"

#include <array>
#include <complex>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace shdigi::rtty {

struct RttySettings {
  double centerHz{1500.0};  // audio frequency halfway between mark and space
  double shiftHz{170.0};
  double baud{45.45};
  // Normal: mark is the higher audio tone (USB / DATA modes). Reverse for LSB.
  bool reverse{false};
  bool afc{true};          // follow slow drift within +/-25 Hz
  bool unshiftOnSpace{true};
};

struct RttyText {
  std::string text;
  float cost{0.0f};  // lower is better, 0..1: 1 - mean bit-decision margin
};

// Asynchronous FSK (start bit, 5 data bits, stop bit) demodulator for 12 kHz
// mono receive audio. Each tone is mixed to baseband, decimated to 1 kHz and
// matched-filtered over one bit; automatic threshold correction normalises
// each tone's envelope between its tracked floor and peak, so selective
// fading of one tone does not bias the decisions.
class RttyDemodulator {
 public:
  static constexpr int kInputRate = 12'000;

  explicit RttyDemodulator(const RttySettings& settings = {});

  // Replaces the settings and restarts the demodulator (audio history stays).
  void configure(const RttySettings& settings);
  [[nodiscard]] const RttySettings& settings() const noexcept { return settings_; }

  void process(std::span<const float> samples, std::vector<RttyText>& out);
  void reset();

  // Best FSK pair centre within +/-rangeHz of approxHz in the last second of
  // audio; approxHz when the best pair is not minRatio times the median.
  [[nodiscard]] double locate(double approxHz, double rangeHz, double minRatio = 3.0) const;

  // Current centre (moves with AFC).
  [[nodiscard]] double centerHz() const noexcept { return settings_.centerHz; }
  // Recent decision margin 0..1 while a signal is present; 0 when squelched.
  [[nodiscard]] float quality() const noexcept { return squelchOpen_ ? quality_ : 0.0f; }
  [[nodiscard]] bool signalPresent() const noexcept { return squelchOpen_; }

 private:
  struct Tone {
    double phase{0.0};
    double step{0.0};
    std::complex<double> accumulator{};
    std::vector<std::complex<double>> window;  // matched filter delay line
    std::size_t windowIndex{0};
    std::complex<double> windowSum{};
    double peak{0.0};
  };

  void setupTones();
  [[nodiscard]] double envelope(Tone& tone, std::complex<double> sample);
  void decideSample(double v, std::vector<RttyText>& out);
  void finishCharacter(std::vector<RttyText>& out);
  [[nodiscard]] double goertzelPower(double hz) const;
  void runAfc();

  RttySettings settings_;
  BaudotDecoder baudot_;
  Tone mark_;
  Tone space_;
  Tone center_;  // midway between the tones: the squelch's noise reference
  int decimationCount_{0};
  double samplesPerBit_{22.0};  // at the 1 kHz decision rate
  double noiseFloor_{0.0};

  // Character framing.
  enum class State { idle, receiving } state_{State::idle};
  bool lineMark_{true};
  double bitClock_{0.0};          // decision samples since the start edge
  std::array<double, 7> bitSum_{};  // start, 5 data, stop
  std::array<int, 7> bitCount_{};

  // Squelch and quality.
  bool squelchOpen_{false};
  float quality_{0.0f};
  double signalPower_{0.0};
  double noisePower_{0.0};

  // Last second of input audio for locate() and AFC.
  std::vector<float> history_;
  std::size_t historyIndex_{0};
  bool historyFull_{false};
  std::uint64_t samplesSinceAfc_{0};
};

}  // namespace shdigi::rtty
