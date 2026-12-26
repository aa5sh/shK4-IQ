#pragma once
#include "voice/VoicePhrase.h"
#include <functional>

namespace voice {
// The model writes something believable when it cannot make out the words. Empties what is most likely
// made up, and marks what may be.
void judge(VoiceText &t);
// "Whiskey Alpha 3, Uniform Kilo Charlie" becomes "WA3UKC". `known` says that a call is in use.
QString withCalls(const QString &text, QStringList *calls, const std::function<bool(const QString &)> &known = {});
}
