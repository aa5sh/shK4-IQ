#include "audio/AudioRecorder.h"
#include "RecordingQueue.h"
#include "net/IqRecording.h"
#include "dsp/IqConditioner.h"
#include "net/RecordingRecovery.h"
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <QtEndian>
#include <cstring>

// What is played back must be exactly what the radio sent.
class RecordingTest : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;
    quint64 m_seq = 0;
    static constexpr int kSamples = 1024, kRate = 48000;
    IqFramePtr frame(int channel, double at, int width = 2)
    {
        QByteArray raw(IqProtocol::kHeaderSize + kSamples * 2 * width, 0);
        char *p = raw.data();
        for (qsizetype i = IqProtocol::kHeaderSize; i < raw.size(); ++i) p[i] = char(QRandomGenerator::global()->bounded(256));
        std::memcpy(p, "K4IQ", 4);
        p[4] = char(channel);
        p[5] = char(width);
        qToLittleEndian(quint32(kRate), p + 8);
        qToLittleEndian(quint64(14035000), p + 12);
        qToLittleEndian(m_seq, p + 20);
        qToLittleEndian(quint64(at * 1e9) + 5000000000ull, p + 28);
        qToLittleEndian(quint32(raw.size() - IqProtocol::kHeaderSize), p + 36);
        return IqProtocol::makeFrame(*IqProtocol::parseHeader(raw.constData()), raw);
    }
    // Both receivers for this long, with the VFO moving 10 Hz a second.
    QList<IqFramePtr> record(const QString &path, double seconds, int width = 2)
    {
        QList<IqFramePtr> sent;
        IqRecorder r;
        QSignalSpy stopped(&r, &IqRecorder::stopped);
        RadioState s;
        s.vfo[0].hz = 14030000;
        s.vfo[0].dbm = -87;
        s.vfo[1].stepHz = 100;
        r.start(path, s);
        for (double t = 0; t < seconds; t += double(kSamples) / kRate) {
            ++m_seq;
            s.vfo[0].hz = 14030000 + 10 * int(t);
            r.setState(s);
            for (int c : {0, 1}) {
                sent << frame(c, t, width);
                r.process(sent.last());
            }
        }
        r.stop();
        [&] { QCOMPARE(stopped.size(), 1); QCOMPARE(stopped[0][1].toString(), QString()); }();
        return sent;
    }
    static QList<IqFramePtr> frames(IqRecordingReader &r)
    {
        QList<IqFramePtr> l;
        while (auto i = r.next()) if (i.frame) l << i.frame;
        return l;
    }
private slots:
    void independentBlankers()
    {
        IqConditioner conditioner;
        QList<int> channels;
        connect(&conditioner, &IqConditioner::frameReady, this,
                [&](const IqFramePtr &f) { channels << f->channel; });
        conditioner.configure(true, .5f);
        for (int channel : {0, 1}) {
            auto shortFrame = std::make_shared<IqFrame>(*frame(channel, 0));
            shortFrame->samples.resize(64); // less than one WNB window
            conditioner.process(shortFrame);
        }
        QVERIFY(channels.isEmpty());
        conditioner.configureChannel(1, false, .5f);
        QCOMPARE(channels, QList<int>{1});
        conditioner.process(frame(1, .02));
        QCOMPARE(channels, (QList<int>{1, 1}));
        conditioner.drain();
        QCOMPARE(channels, (QList<int>{1, 1, 0}));
    }

    void slowDiskFinalizesOnlyAcceptedData()
    {
        // Withhold event processing to simulate a stalled disk without timing assumptions.
        RecordingQueue queue(16000);
        IqRecorder r;
        QSignalSpy stopped(&r, &IqRecorder::stopped);
        const auto path = m_dir.filePath("slow.k4iq");
        const auto f = frame(0, 0);
        r.start(path, {});
        queue.post(&r, &IqRecorder::process, f, 12000);  // idle, ignored
        queue.setActive(true);
        for (int i = 0; i < 100; ++i) queue.post(&r, &IqRecorder::process, f, 12000);
        QVERIFY(stopped.isEmpty());
        QCoreApplication::sendPostedEvents(&r);
        QCOMPARE(stopped.size(), 1);
        QVERIFY(stopped.first()[1].toString().contains("disk"));
        IqRecordingReader reader;
        QString problem;
        QVERIFY(reader.open(path, &problem));
        QCOMPARE(frames(reader).size(), 1);

        // A new recording can use the full budget again.
        r.start(m_dir.filePath("next.k4iq"), {});
        queue.setActive(true);
        queue.post(&r, &IqRecorder::process, f, 12000);
        QCoreApplication::sendPostedEvents(&r);
        r.stop();
        QCOMPARE(stopped.size(), 2);
        QVERIFY(stopped.last()[1].toString().isEmpty());

        AudioRecorder audio;
        QSignalSpy ended(&audio, &AudioRecorder::stopped);
        const auto wav = m_dir.filePath("slow.wav");
        audio.start(wav, false);
        auto samples = std::make_shared<AudioBlock>();
        samples->heard.resize(1000);
        const AudioBlockPtr block = samples;
        for (int i = 0; i < 3; ++i) queue.post(&audio, &AudioRecorder::process, block, 8000);
        QCoreApplication::sendPostedEvents(&audio);
        QCOMPARE(ended.size(), 1);
        QVERIFY(ended.first()[1].toString().contains("disk"));
        QCOMPARE(QFileInfo(wav).size(), 4044);
    }

    void writesSoundFiles()
    {
        AudioRecorder r;
        QSignalSpy stopped(&r, &AudioRecorder::stopped), progress(&r, &AudioRecorder::progress);
        const QString path = m_dir.filePath("a.wav"), plain = m_dir.filePath("a without NR.wav");
        QCOMPARE(AudioRecorder::plainName(path), plain);
        r.process(std::make_shared<AudioBlock>());              // not recording: ignored
        r.start(path, true);
        AudioBlock b;
        for (int i = 0; i < 4800; ++i) {
            b.heard.push_back({.5f, -.25f});
            b.plain.push_back({1.5f, -1.5f});                   // held at full scale
        }
        for (int i = 0; i < 10; ++i) r.process(std::make_shared<const AudioBlock>(b));
        QCOMPARE(progress.last()[0].toDouble(), 1.);
        const auto read = [](const QString &name) { QFile f(name); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
        const auto check = [&](const QByteArray &d, int samples) {
            const auto u32 = [&](int at) { return int(qFromLittleEndian<quint32>(d.constData() + at)); };
            return d.startsWith("RIFF") && d.mid(8, 8) == "WAVEfmt " && u32(24) == 48000 && u32(40) == samples * 4
                && u32(4) == d.size() - 8 && d.size() == 44 + samples * 4;
        };
        QVERIFY(check(read(path), 48000));                      // good at any time, not just at the end
        r.process(std::make_shared<const AudioBlock>(b));
        r.stop();
        QCOMPARE(stopped.size(), 1);
        QVERIFY(stopped[0][1].toString().isEmpty());
        const QByteArray d = read(path), p = read(plain);
        QVERIFY(check(d, 52800) && check(p, 52800));
        const auto s16 = [](const QByteArray &x, int at) { return int(qFromLittleEndian<qint16>(x.constData() + at)); };
        QCOMPARE(s16(d, 44), 16384);
        QCOMPARE(s16(d, 46), -8192);
        QCOMPARE(s16(p, 44), 32767);
        QCOMPARE(s16(p, 46), -32767);
        r.start(path, false);                                   // never over an old file
        QCOMPARE(stopped.size(), 2);
        QVERIFY(!stopped[1][1].toString().isEmpty());
        QCOMPARE(read(path), d);
        r.start(m_dir.filePath("b.wav"), false);
        r.stop();
        QVERIFY(QFile::exists(m_dir.filePath("b.wav")) && !QFile::exists(m_dir.filePath("b without NR.wav")));
    }
    void comesBackByteForByte()
    {
        for (int width : {2, 3, 4}) {
            const QString path = m_dir.filePath(QString("a%1.k4iq").arg(width));
            const auto sent = record(path, 3, width);
            IqRecordingReader r;
            QString problem;
            QVERIFY2(r.open(path, &problem), qPrintable(problem));
            QVERIFY(std::abs(r.duration() - 3) < .05);
            QVERIFY(std::abs(r.made().secsTo(QDateTime::currentDateTimeUtc())) < 60);
            const auto got = frames(r);
            QCOMPARE(got.size(), sent.size());
            for (int i = 0; i < got.size(); ++i) {
                QCOMPARE(got[i]->raw, sent[i]->raw);
                QVERIFY(got[i]->samples == sent[i]->samples);
                QCOMPARE(got[i]->discontinuity, i < 2);         // where playing starts
            }
        }
    }
    void recordedTransmitState()
    {
        RadioState s;
        s.vfo[0].hz = 14025000;
        s.vfo[1].hz = 14026000;
        s.vfo[1].ritHz = 100;
        s.split = s.xit = s.txTest = true;
        s.keyerWpm = 27;
        const auto path = m_dir.filePath("split.k4iq");
        IqRecorder recorder;
        recorder.start(path, s);
        recorder.process(frame(0, 0));
        s.split = s.xit = s.txTest = false;
        s.keyerWpm = 22;
        recorder.setState(s);
        recorder.process(frame(0, .022));
        recorder.stop();
        IqRecordingReader reader;
        QString problem;
        QVERIFY(reader.open(path, &problem));
        const auto start = reader.seekToFrame(0);
        QVERIFY(start && start->split && start->xit && start->txTest);
        QCOMPARE(start->keyerWpm, 27);
        QCOMPARE(start->txHz(), 14026100);
        const auto next = reader.seekToFrame(.01);
        QVERIFY(next && !next->split && !next->xit && !next->txTest);
        QCOMPARE(next->keyerWpm, 22);
        QCOMPARE(next->txHz(), 14025000);

        // Old state records have no transmit keys. Read one using the scan path.
        const auto old = m_dir.filePath("old.k4iq");
        QFile f(old);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QByteArray header("SHK4IQ\n1K4ST");
        const QByteArray state = R"({"a":{"hz":14025000},"b":{"hz":14026000}})";
        char length[4];
        qToLittleEndian(quint32(state.size()), length);
        f.write(header + QByteArray(length, 4) + state + frame(0, 0)->raw);
        f.close();
        QVERIFY(reader.open(old, &problem));
        const auto legacy = reader.seekToFrame(0);
        QVERIFY(legacy && !legacy->split && !legacy->xit && !legacy->txTest);
        QCOMPARE(legacy->keyerWpm, 0);
        QCOMPARE(legacy->txHz(), 14025000);
    }

    void bookmarkSeek()
    {
        const QString path = m_dir.filePath("marks.k4iq");
        record(path, 4);
        IqRecordingReader reader;
        QString problem;
        QVERIFY(reader.open(path, &problem));
        QCOMPARE(IqRecordingReader::indexedDuration(path), reader.duration());
        for (double at : {2.75, 0.39, 1.59}) {
            const auto state = reader.seekToFrame(at);
            QVERIFY(state);
            QCOMPARE(state->vfo[0].hz, 14030000 + 10 * int(at));
            QVERIFY(reader.now() >= at && reader.now() - at < double(kSamples) / kRate);
            const auto item = reader.next();
            QVERIFY(item.frame && item.frame->discontinuity);
        }
        reader.close();
        QVERIFY(QFile::resize(path, 200));
        QCOMPARE(IqRecordingReader::indexedDuration(path), 0.);
    }

    void seeksWithTheRadioState()
    {
        const QString path = m_dir.filePath("b.k4iq");
        record(path, 6);
        IqRecordingReader r;
        QString problem;
        QVERIFY(r.open(path, &problem));
        for (double to : {4.5, 0., 5.9, 2.2, 99., -3.}) {
            r.seek(to);
            const auto i = r.next();
            QVERIFY(i.state);
            const double want = std::clamp(to, 0., r.duration());
            QVERIFY2(r.now() <= want && r.now() > want - 1.1, qPrintable(QString("%1 for %2").arg(r.now()).arg(to)));
            QVERIFY(std::abs(i.state->vfo[0].hz - (14030000 + 10 * int(r.now()))) <= 10);
            QCOMPARE(*i.state->vfo[0].dbm, -87);
            QCOMPARE(i.state->vfo[1].stepHz, 100);
            QVERIFY(!i.state->vfo[1].dbm);
        }
    }
    void survivesBeingCutShort()
    {
        const QString path = m_dir.filePath("c.k4iq");
        const auto sent = record(path, 4);
        QFile f(path);
        QVERIFY(f.resize(f.size() * 6 / 10 + 17));              // as after a crash, inside a frame
        IqRecordingReader r;
        QString problem;
        QVERIFY2(r.open(path, &problem), qPrintable(problem));
        QVERIFY(std::abs(r.duration() - 2.4) < .1);
        const auto got = frames(r);
        QVERIFY(got.size() > sent.size() / 2);
        QCOMPARE(got.last()->raw, sent[got.size() - 1]->raw);
        r.seek(1.5);
        QVERIFY(r.next().state);
        QVERIFY(f.open(QIODevice::WriteOnly) && f.write("something else entirely") > 0);
        f.close();
        QVERIFY(!r.open(path, &problem) && !problem.isEmpty());
        QVERIFY(!r.open(m_dir.filePath("none.k4iq"), &problem));
    }
    void pausedRewindRestoresState()
    {
        const auto path = m_dir.filePath("rewind.k4iq");
        record(path, 3);
        IqPlayer player;
        qint64 hz = 0;
        int frames = 0;
        connect(&player, &IqPlayer::stateChanged, this, [&](const RadioState &s) { hz = s.vfo[0].hz; });
        connect(&player, &IqPlayer::frameReceived, this, [&](const IqFramePtr &) { ++frames; });
        player.open(path);
        player.pause();
        player.seek(2.4);
        QCOMPARE(hz, 14030020);
        player.seek(0);
        QCOMPARE(hz, 14030000);
        QCOMPARE(frames, 0);
    }

    void damagedIndexEntry()
    {
        const auto path = m_dir.filePath("bad-index.k4iq");
        const auto copy = m_dir.filePath("new-index.k4iq");
        const auto sent = record(path, 3);
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.seek(f.size() - 16));
        const auto index = qFromLittleEndian<qint64>(f.read(8).constData());
        QVERIFY(f.seek(index + 28)); // first state offset, intact duration and trailer
        QCOMPARE(f.write(QByteArray(8, 0)), 8);
        f.close();
        QCOMPARE(IqRecordingReader::indexedDuration(path), 0.);
        QVERIFY(RecordingRecovery::inspect(path).interrupted);
        QCOMPARE(RecordingRecovery::saveCopy(path, copy), QString());
        QVERIFY(!RecordingRecovery::inspect(copy).interrupted);
        IqRecordingReader r;
        QString problem;
        QVERIFY(r.open(copy, &problem));
        QCOMPARE(frames(r).size(), sent.size());
    }

    void interruptedCopies()
    {
        const auto source = m_dir.filePath("cut.k4iq");
        const auto copy = m_dir.filePath("recovered.k4iq");
        const auto sent = record(source, 3);
        QVERIFY(!RecordingRecovery::inspect(source).interrupted);
        QFile f(source);
        QVERIFY(f.resize(f.size() / 2 + 13));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const auto original = f.readAll();
        f.close();
        const auto info = RecordingRecovery::inspect(source);
        QVERIFY(info.interrupted && info.seconds > 1 && info.seconds < 2);
        QVERIFY(!RecordingRecovery::saveCopy(source, source).isEmpty());
        QCOMPARE(RecordingRecovery::saveCopy(source, copy), QString());
        QVERIFY(!RecordingRecovery::saveCopy(source, copy).isEmpty());
        QCOMPARE(IqRecordingReader::indexedDuration(copy), info.seconds);
        IqRecordingReader reader;
        QString error;
        QVERIFY(reader.open(copy, &error));
        const auto got = frames(reader);
        QVERIFY(!got.isEmpty() && got.size() < sent.size());
        for (int i = 0; i < got.size(); ++i) QCOMPARE(got[i]->raw, sent[i]->raw);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), original);

        const auto wav = m_dir.filePath("cut.wav"), fixed = m_dir.filePath("recovered.wav");
        QFile audio(wav);
        QVERIFY(audio.open(QIODevice::WriteOnly));
        const auto samples = QByteArray(48000 * 4, 'x');
        audio.write(AudioRecorder::header(0) + samples + "ab");
        audio.close();
        QVERIFY(RecordingRecovery::inspect(wav).interrupted);
        QCOMPARE(RecordingRecovery::saveCopy(wav, fixed), QString());
        QVERIFY(!RecordingRecovery::inspect(fixed).interrupted);
        QCOMPARE(RecordingRecovery::inspect(fixed).seconds, 1.);
        QFile result(fixed);
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), AudioRecorder::header(48000 * 4) + samples);
        QCOMPARE(audio.size(), 44 + samples.size() + 2);
    }

    void shortensTransmitPauses()
    {
        StreamClock c;
        double t = 0;
        for (int i = 0; i < 100; ++i) {
            if (i == 50) t += 20;
            for (int ch : {0, 1}) c.add(*IqProtocol::parseHeader(frame(ch, t)->raw.constData()));
            t += double(kSamples) / kRate;
        }
        QVERIFY2(std::abs(c.now() - (100. * kSamples / kRate + 1)) < .1, qPrintable(QString::number(c.now())));
    }
    void keepsTheLastMinutes()
    {
        IqHistory h;
        QSignalSpy passed(&h, &IqHistory::frameReceived);
        QVERIFY(!h.take());
        const qint64 start = QDateTime(QDate(2026, 12, 25), QTime(18, 0), QTimeZone::utc()).toMSecsSinceEpoch();
        QList<IqFramePtr> sent;
        double t = 0;
        const auto run = [&](double seconds) {
            RadioState s;
            for (const double end = t + seconds; t < end; t += double(kSamples) / kRate) {
                ++m_seq;
                s.vfo[0].hz = 14030000 + 10 * int(t);
                h.setState(s);
                for (int c : {0, 1}) {
                    const auto f = std::make_shared<IqFrame>(*frame(c, t));
                    f->utcMs = start + qint64(t * 1000);
                    sent << f;
                    h.process(f);
                }
            }
        };
        run(1);
        QVERIFY(!h.take());                                     // not asked to
        QCOMPARE(passed.size(), sent.size());
        h.keep(5);
        run(12);
        const IqPieces all = h.take();
        QVERIFY(all);
        IqRecordingReader r;
        QString problem;
        QVERIFY2(r.open(all, &problem), qPrintable(problem));
        QVERIFY2(r.duration() > 3.9 && r.duration() < 6.1, qPrintable(QString::number(r.duration())));
        auto got = frames(r);
        QVERIFY(got.size() > 300);
        for (qsizetype i = 0; i < got.size(); ++i) QCOMPARE(got[i]->raw, sent[sent.size() - got.size() + i]->raw);
        QVERIFY(std::abs(got.last()->utcMs - sent.last()->utcMs) < 5);     // the time of day is right
        r.seek(r.duration() - 1.5);
        const auto i = r.next();
        QVERIFY(i.state && std::abs(i.state->vfo[0].hz - (14030000 + 10 * int(t - 1.5))) <= 10);

        // The stream goes on meanwhile, unheard, and what is taken stays as it is.
        const auto before = passed.size();
        h.setLive(false);
        run(6);
        QCOMPARE(passed.size(), before);
        r.seek(0);
        QCOMPARE(frames(r).last()->raw, got.last()->raw);
        h.setLive(true);
        run(.1);
        QVERIFY(passed.size() > before + 4);
        for (int k = 0; k < 4; ++k) QCOMPARE(passed[before + k][0].value<IqFramePtr>()->discontinuity, k < 2);

        // Saved, it is a recording like any other.
        IqRecorder w;
        QSignalSpy saved(&w, &IqRecorder::saved);
        const QString path = m_dir.filePath("replay.k4iq");
        w.save(path, all);
        QVERIFY(saved.size() == 1 && saved[0][1].toString().isEmpty());
        IqRecordingReader f;
        QVERIFY2(f.open(path, &problem), qPrintable(problem));
        QCOMPARE(f.duration(), r.duration());
        QCOMPARE(frames(f).size(), got.size());
        w.save(path, all);                                      // never over another
        QVERIFY(!saved[1][1].toString().isEmpty());

        IqPlayer p;                                             // starts near the end, and says when it is over
        QSignalSpy played(&p, &IqPlayer::frameReceived), ended(&p, &IqPlayer::ended);
        p.replay(all, 1);
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 4000);
        QVERIFY(played.size() > 80 && played.size() < 200);
        h.keep(0);
        QVERIFY(!h.take());
    }
    void wnbPlaybackBoundaries()
    {
        const auto path = m_dir.filePath("wnb.k4iq");
        record(path, .4);
        IqPlayer player;
        IqConditioner conditioner;
        conditioner.configure(true, .5f);
        connect(&player, &IqPlayer::streamReset, &conditioner, &IqConditioner::discard);
        connect(&player, &IqPlayer::ended, &conditioner, &IqConditioner::drain);
        int in[2]{}, out[2]{};
        connect(&player, &IqPlayer::frameReceived, &conditioner, [&](const IqFramePtr &f) {
            in[f->channel] += int(f->samples.size());
            conditioner.process(f);
        });
        connect(&conditioner, &IqConditioner::frameReady, this, [&](const IqFramePtr &f) {
            out[f->channel] += int(f->samples.size());
        });
        QSignalSpy ended(&player, &IqPlayer::ended);
        player.open(path);
        QTRY_VERIFY(in[0] && in[1]);
        player.pause();
        QVERIFY(out[0] < in[0] && out[1] < in[1]);
        player.seek(0);
        const int before = out[0] + out[1];
        conditioner.drain();
        QCOMPARE(out[0] + out[1], before);
        in[0] = in[1] = out[0] = out[1] = 0;
        player.play();
        QTRY_COMPARE(ended.size(), 1);
        for (int i : {0, 1}) {
            QVERIFY(in[i] > 0);
            QCOMPARE(out[i], in[i]);
        }
        player.close();
    }

    void playsAtItsOwnSpeed()
    {
        const QString path = m_dir.filePath("d.k4iq");
        const auto sent = record(path, 2);
        IqPlayer p;
        QSignalSpy got(&p, &IqPlayer::frameReceived), playing(&p, &IqPlayer::playingChanged), failed(&p, &IqPlayer::failed);
        QElapsedTimer clock;
        clock.start();
        p.open(path);
        QTRY_COMPARE_WITH_TIMEOUT(playing.size(), 2, 5000);     // started, and ended by itself
        QVERIFY2(std::abs(clock.elapsed() - 2000) < 250, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(got.size(), sent.size());
        p.play();                                               // again from the top
        QTRY_VERIFY(got.size() > sent.size() + 4);
        p.pause();
        const auto n = got.size();
        QTest::qWait(100);
        QCOMPARE(got.size(), n);
        p.open(m_dir.filePath("none.k4iq"));
        QCOMPARE(failed.size(), 1);
    }
};
QTEST_MAIN(RecordingTest)
#include "recording_test.moc"
