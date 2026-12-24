#pragma once
#include "dsp/SpectrumAnalyzer.h"
#include <QObject>

// Both receivers' analyzers. Runs on the I/Q worker thread.
class SpectrumEngine : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
public slots:
    void configure(int fftSize, int rowsPerSecond)
    {
        for (auto &a : m_analyzer) a.configure(fftSize, rowsPerSecond);
    }
    void process(const IqFramePtr &frame)
    {
        m_analyzer[frame->channel].process(*frame, [this](const SpectrumRowPtr &r) { emit rowReady(r); });
    }
signals:
    void rowReady(const SpectrumRowPtr &row);
private:
    SpectrumAnalyzer m_analyzer[2]{{4096, 30}, {4096, 30}};
};
