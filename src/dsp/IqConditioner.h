#pragma once
#include "dsp/WidebandBlanker.h"
#include <QElapsedTimer>
#include <QObject>

// Cleans the stream before anything else sees it. Runs on the I/Q worker thread.
class IqConditioner : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
public slots:
    void configure(bool blank, float level)
    {
        for (auto &b : m_blanker) {
            if (m_on && !blank) b.flush([this](const IqFramePtr &f) { emit frameReady(f); });
            b.setLevel(level);
        }
        m_on = blank;
    }
    void process(const IqFramePtr &frame)
    {
        if (!m_on) {
            emit frameReady(frame);
            return;
        }
        m_blanker[frame->channel].process(*frame, [this](const IqFramePtr &f) { emit frameReady(f); });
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
    bool m_on = false;
    WidebandBlanker m_blanker[2];
    QElapsedTimer m_clock;
    quint64 m_reported = 0;
};
