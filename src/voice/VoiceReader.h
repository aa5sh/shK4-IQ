#pragma once
#include "dsp/Demodulator.h"
#include "voice/VoicePhrase.h"
#include <QObject>
#include <optional>

// Listens to one VFO in SSB, AM or FM, whatever is played, and cuts what is said into phrases.
// Lives on the I/Q worker thread.
class VoiceReader : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static bool isVoice(int mode) { return mode == 1 || mode == 2 || mode == 4 || mode == 5; }
    static constexpr double kLongest = 14, kShortest = .6;      // seconds
public slots:
    void listenTo(int vfo, const std::optional<Tuning> &tuning);        // null: to nothing
    void process(const IqFramePtr &frame);
    void finish();                      // what is being said now
signals:
    void phraseReady(const VoicePhrasePtr &phrase);
private:
    void emitFirst(size_t n);
    int m_vfo = 0;
    std::optional<Tuning> m_tuning;
    Demodulator m_demodulator;
    std::vector<float> m_audio, m_open; // 48 kHz
    std::vector<float> m_phrase;        // 16 kHz; while nobody speaks, the last moment
    bool m_speaking = false;
    int m_phase = 0;
    float m_snr = 0;
    qint64 m_start = 0, m_now = 0;
};
