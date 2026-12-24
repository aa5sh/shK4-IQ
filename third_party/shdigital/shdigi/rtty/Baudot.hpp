// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace shdigi::rtty {

// ITA2 with the US-TTY figures case, as used by amateur RTTY software.
// Codes are 5-bit values sent least-significant bit first.
inline constexpr std::uint8_t kLetters = 0x1F;
inline constexpr std::uint8_t kFigures = 0x1B;

class BaudotDecoder {
 public:
  // Returns the decoded text for one code: empty for shifts and non-printing
  // codes, "\n" for line feed. CR is dropped; LF ends the line.
  std::string decode(std::uint8_t code);
  void reset() { figures_ = false; }
  // Unshift-on-space: a space returns to letters, as most stations expect.
  bool unshiftOnSpace{true};

 private:
  bool figures_{false};
};

// Encodes upper-cased text to Baudot codes, inserting shifts as needed.
// Characters without a Baudot code are skipped. Starts from letters case.
std::vector<std::uint8_t> encodeBaudot(std::string_view text, bool unshiftOnSpace = true);

}  // namespace shdigi::rtty
