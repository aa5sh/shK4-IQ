#pragma once
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <memory>
#include <vector>

// Something said on one frequency, up to a pause.
struct VoicePhrase {
    static constexpr int kRate = 16000;
    std::vector<float> audio;
    qint64 hz = 0, startMs = 0;         // of the VFO; ms since the epoch
    int vfo = 0;
    float snrDb = 0;                    // at its strongest, over the noise in the channel
    double seconds() const { return double(audio.size()) / kRate; }
};
using VoicePhrasePtr = std::shared_ptr<const VoicePhrase>;
Q_DECLARE_METATYPE(VoicePhrasePtr)

struct VoiceText {
    QString text;                       // empty: nothing that could be read
    QStringList calls;                  // the callsigns in it
    qint64 hz = 0, startMs = 0;
    int vfo = 0;
    double seconds = 0;
    float snrDb = 0;
    float sure = 0, worst = 0, silence = 0;     // as the model sees it, 0 to 1: its words, the weakest part, nobody speaks
    bool doubtful = false;
};
Q_DECLARE_METATYPE(VoiceText)
