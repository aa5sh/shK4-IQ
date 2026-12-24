#include "net/IqRecording.h"
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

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
