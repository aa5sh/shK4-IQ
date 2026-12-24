// SPDX-License-Identifier: GPL-3.0-or-later
#include "shdigi/rtty/Baudot.hpp"

#include <cctype>

namespace shdigi::rtty {
namespace {

// '\0' marks a code with no printable meaning in that case.
constexpr char kLetterTable[32] = {
    '\0', 'E', '\n', 'A', ' ', 'S', 'I', 'U', '\r', 'D', 'R', 'J', 'N', 'F', 'C', 'K',
    'T',  'Z', 'L',  'W', 'H', 'Y', 'P', 'Q', 'O',  'B', 'G', '\0', 'M', 'X', 'V', '\0'};
constexpr char kFigureTable[32] = {
    '\0', '3', '\n', '-', ' ', '\a', '8', '7', '\r', '$', '4', '\'', ',', '!', ':', '(',
    '5',  '"', ')',  '2', '#', '6',  '0', '1', '9',  '?', '&', '\0', '.', '/', ';', '\0'};

}  // namespace

std::string BaudotDecoder::decode(const std::uint8_t value) {
  const std::uint8_t code = value & 0x1F;
  if (code == kLetters) { figures_ = false; return {}; }
  if (code == kFigures) { figures_ = true; return {}; }
  const char c = figures_ ? kFigureTable[code] : kLetterTable[code];
  if (c == ' ' && unshiftOnSpace) figures_ = false;
  if (c == '\0' || c == '\r' || c == '\a') return {};
  return std::string(1, c);
}

std::vector<std::uint8_t> encodeBaudot(const std::string_view text, const bool unshiftOnSpace) {
  std::vector<std::uint8_t> codes;
  bool figures = false;
  for (const char raw : text) {
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    int letter = -1, figure = -1;
    for (int i = 0; i < 32; ++i) {
      if (kLetterTable[i] == c && c != '\0') letter = i;
      if (kFigureTable[i] == c && c != '\0') figure = i;
    }
    if (c == ' ' || c == '\n' || c == '\r') {
      // Shared by both cases; a space unshifts the receiver when USOS is on.
      codes.push_back(static_cast<std::uint8_t>(letter));
      if (c == ' ' && unshiftOnSpace) figures = false;
      continue;
    }
    if (letter >= 0) {
      if (figures) { codes.push_back(kLetters); figures = false; }
      codes.push_back(static_cast<std::uint8_t>(letter));
    } else if (figure >= 0) {
      if (!figures) { codes.push_back(kFigures); figures = true; }
      codes.push_back(static_cast<std::uint8_t>(figure));
    }
  }
  return codes;
}

}  // namespace shdigi::rtty
