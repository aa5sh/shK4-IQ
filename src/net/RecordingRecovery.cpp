#include "net/RecordingRecovery.h"
#include "net/IqRecording.h"
#include "audio/AudioRecorder.h"
#include <QDir>
#include <QFileInfo>
#include <QStorageInfo>
#include <QTemporaryFile>
#include <QtEndian>

namespace {
struct Repair {
    QByteArray header, index;
    qint64 bytes = 0;
};

RecordingRecovery inspectFile(const QString &path, Repair *repair)
{
    if (path.endsWith(".k4iq", Qt::CaseInsensitive)) {
        const auto length = IqRecordingReader::indexedDuration(path);
        if (length > 0) return {length, false};
        IqRecordingReader reader;
        QString error;
        if (!reader.open(path, &error)) return {};
        if (repair) {
            repair->bytes = reader.validBytes();
            repair->index = reader.rebuiltIndex();
        }
        return {reader.duration(), true};
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    auto h = f.read(44);
    if (h.size() != 44 || !h.startsWith("RIFF") || h.mid(8, 8) != "WAVEfmt " || h.mid(36, 4) != "data") return {};
    const auto rate = qFromLittleEndian<quint32>(h.constData() + 28);
    const auto declared = qFromLittleEndian<quint32>(h.constData() + 40);
    const auto actual = f.size() - 44;
    // Recover only the recorder's canonical stereo PCM layout. In particular,
    // a WAV with trailing metadata inside its RIFF chunk is not an interrupted file.
    if (actual == declared || actual < 4 || actual > AudioRecorder::kLargest ||
        h != AudioRecorder::header(declared))
        return {rate ? double(declared) / rate : 0., false};
    const auto complete = actual - actual % 4;
    if (repair) {
        repair->header = AudioRecorder::header(quint32(complete));
        repair->bytes = complete;
    }
    return {double(complete) / rate, true};
}
}

RecordingRecovery RecordingRecovery::inspect(const QString &path)
{
    return inspectFile(path, nullptr);
}

QString RecordingRecovery::saveCopy(const QString &source, const QString &destination)
{
    const QFileInfo original(source), target(destination);
    if (target.exists()) return QObject::tr("Choose a new filename. No existing file will be replaced.");
    const auto size = original.size();
    const auto modified = original.lastModified();
    Repair repair;
    if (!inspectFile(source, &repair).interrupted) return QObject::tr("No interrupted recording to recover.");
    if (QStorageInfo(target.absolutePath()).bytesAvailable() < repair.bytes + IqRecorder::kKeepFree)
        return QObject::tr("There is not enough free space for a recovered copy.");
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly) || !input.seek(repair.header.size())) return input.errorString();
    QTemporaryFile output(target.dir().filePath(".shK4-recovery-XXXXXX"));
    if (!output.open() || output.write(repair.header) != repair.header.size()) return output.errorString();
    qint64 left = repair.bytes;
    while (left > 0) {
        const auto block = input.read(std::min<qint64>(left, 1024 * 1024));
        if (block.isEmpty()) return QObject::tr("Could not read all the recorded data.");
        if (output.write(block) != block.size()) return output.errorString();
        left -= block.size();
    }
    if (output.write(repair.index) != repair.index.size() || !output.flush()) return output.errorString();
    const QFileInfo current(source);
    if (current.size() != size || current.lastModified() != modified)
        return QObject::tr("Recording changed during recovery. Try again after it stops.");
    if (!output.rename(destination)) return output.errorString();
    output.setAutoRemove(false);
    return {};
}
