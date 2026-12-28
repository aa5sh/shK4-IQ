#pragma once
#include <QMutex>
#include <QObject>

// Reserve space before posting to the disk thread. Count the retained buffers plus
// a per-event allowance so even tiny frames and CAT updates have a finite limit.
class RecordingQueue {
public:
    explicit RecordingQueue(qint64 limit) : m_limit(limit) {}

    qint64 pendingBytes()
    {
        QMutexLocker lock(&m_mutex);
        return m_pending;
    }
    qint64 limit() const { return m_limit; }

    void setActive(bool active)
    {
        QMutexLocker lock(&m_mutex);
        m_active = active;
    }

    template<class Recorder, class Data>
    void post(Recorder *r, void (Recorder::*write)(const Data &), const Data &data, qint64 bytes)
    {
        QMutexLocker lock(&m_mutex);
        if (!m_active) return;
        const qint64 cost = bytes + 512;
        if (cost > m_limit - m_pending) {
            m_active = false;
            // All earlier blocks must reach the file before it is finalized.
            QMetaObject::invokeMethod(r, &Recorder::diskTooSlow, Qt::QueuedConnection);
            return;
        }
        m_pending += cost;
        QMetaObject::invokeMethod(r, [this, r, write, data, cost] {
            (r->*write)(data);
            QMutexLocker guard(&m_mutex);
            m_pending -= cost;
        }, Qt::QueuedConnection);
    }

private:
    QMutex m_mutex;
    const qint64 m_limit;
    qint64 m_pending = 0;
    bool m_active = false;
};
