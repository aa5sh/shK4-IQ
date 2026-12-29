#pragma once
#include "dsp/WidebandBlanker.h"
#include <QElapsedTimer>
#include <QObject>
#include <algorithm>
#include <utility>

// Cleans the stream before anything else sees it. Runs on the I/Q worker thread.
class IqConditioner : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    // Includes synchronous consumers (FFT, demodulation, etc.) on this thread.
    quint64 processingNs() const { return m_processingNs; }
    quint64 frames() const { return m_frames; }
    quint64 takeLongestNs() { return std::exchange(m_longestNs, 0); }   // the slowest frame since it was last asked
public slots:
    void drain()
    {
        for (auto &b : m_blanker) b.flush([this](const IqFramePtr &f) { emit frameReady(f); });
    }
    void discard()
    {
        for (auto &b : m_blanker) b.discard();
        m_clock.invalidate();
        m_reported = m_blanker[0].pulses() + m_blanker[1].pulses();
    }
    void configure(bool blank, float level)
    {
        for (int i = 0; i < 2; ++i) configureChannel(i, blank, level);
    }
    void configureChannel(int i, bool blank, float level)
    {
        auto &b = m_blanker[i];
        if (m_on[i] && !blank) b.flush([this](const IqFramePtr &f) { emit frameReady(f); });
        if (!m_on[i] && blank) b.discard();
        b.setLevel(level);
        m_on[i] = blank;
        if (!m_on[0] && !m_on[1]) {
            m_clock.invalidate();
            m_reported = m_blanker[0].pulses() + m_blanker[1].pulses();
        }
    }
    void process(const IqFramePtr &frame)
    {
        QElapsedTimer timer;
        timer.start();
        if (m_on[frame->channel]) m_blanker[frame->channel].process(*frame, [this](const IqFramePtr &f) { emit frameReady(f); });
        else emit frameReady(frame);
        const auto ns = quint64(timer.nsecsElapsed());
        m_processingNs += ns;
        m_longestNs = std::max(m_longestNs, ns);
        ++m_frames;
        if (!m_on[frame->channel]) return;
        if (!m_clock.isValid()) m_clock.start();
        if (m_clock.elapsed() < 1000) return;
        const quint64 total = m_blanker[0].pulses() + m_blanker[1].pulses();
        emit pulseRate(int(double(total - m_reported) * 1000 / double(m_clock.restart())));
        m_reported = total;
    }
signals:
    void frameReady(const IqFramePtr &frame);
    void pulseRate(int perSecond);
private:
    bool m_on[2]{};
    WidebandBlanker m_blanker[2];
    QElapsedTimer m_clock;
    quint64 m_processingNs = 0, m_longestNs = 0, m_frames = 0;
    quint64 m_reported = 0;
};
