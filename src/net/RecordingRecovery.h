#pragma once
#include <QString>

// Inspection and copying run on a background thread. No writes to the source.
struct RecordingRecovery {
    double seconds = 0;
    bool interrupted = false;
    static RecordingRecovery inspect(const QString &path);
    static QString saveCopy(const QString &source, const QString &destination); // error, empty on success
};
