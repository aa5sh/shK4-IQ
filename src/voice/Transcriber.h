#pragma once
#include "voice/VoicePhrase.h"
#include <QObject>
#include <atomic>
#include <memory>

struct whisper_context;

// Turns phrases into text with Whisper, on this computer. Lives on a thread of its own.
class Transcriber : public QObject {
    Q_OBJECT
public:
    explicit Transcriber(QObject *parent = nullptr);
    ~Transcriber() override;
    static bool supported();            // the processor has what it was built for
    // From any thread. Phrases it cannot keep up with are left out.
    void offer(const VoicePhrasePtr &phrase);
    void quit() { m_quit = true; }      // stops in the middle
    static constexpr int kMostWaiting = 4;
public slots:
    void load(const QString &model);
    void unload();
signals:
    void loaded(const QString &problem, const QString &model);          // the problem is empty if all went well
    void heard(const VoiceText &text);
    void skipped();
private:
    void work(const VoicePhrasePtr &phrase);
    struct Free { void operator()(whisper_context *c) const; };
    std::unique_ptr<whisper_context, Free> m_context;
    std::atomic<int> m_waiting = 0;
    std::atomic<bool> m_quit = false;
};
