#include "ui/SpotDialog.h"
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include "ui/PanadapterWidget.h"
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>

// A panadapter that lies about frequency would tune the radio to the wrong place.
class UiTest : public QObject {
    Q_OBJECT
    static constexpr int kPeakX = 700;
    static SpectrumRowPtr row(qint64 center)
    {
        auto r = std::make_shared<SpectrumRow>();
        r->bits = 16;
        r->rate = 192000;
        r->centerHz = center;
        r->db.assign(4096, -100.f);
        return r;
    }
    static qint64 doubleClick(PanadapterWidget &w, int x)
    {
        QSignalSpy s(&w, &PanadapterWidget::tuneRequested);
        QTest::mouseDClick(&w, Qt::LeftButton, {}, {x, 100});
        return s.isEmpty() ? -1 : s[0][0].toLongLong();
    }
    static void wheel(PanadapterWidget &w, int x, int dy)
    {
        QWheelEvent e({double(x), 100}, w.mapToGlobal(QPointF(x, 100)), {}, {0, dy}, {}, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&w, &e);
    }
private slots:
    void tuningFollowsZoomAndPan()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);            // plot is x = 46..1046, so 192 Hz per pixel
        w.show();
        QCOMPARE(doubleClick(w, 546), -1);      // no signal yet
        w.addRow(row(14080000));
        QCOMPARE(doubleClick(w, 546), 14080000);
        QCOMPARE(doubleClick(w, 646), 14099200);
        QCOMPARE(doubleClick(w, 446), 14060800);

        for (int i = 0; i < 5; ++i) wheel(w, 646, 120);         // cursor frequency stays put
        QVERIFY(std::abs(doubleClick(w, 646) - 14099200) <= 10);
        QVERIFY(doubleClick(w, 746) - 14099200 < 9000);         // and the scale is finer

        QTest::mousePress(&w, Qt::LeftButton, {}, {646, 100});
        QTest::mouseMove(&w, {746, 100});
        QTest::mouseRelease(&w, Qt::LeftButton, {}, {746, 100});
        QVERIFY(std::abs(doubleClick(w, 746) - 14099200) <= 10); // dragged with the mouse

        w.showFullSpan();
        QCOMPARE(doubleClick(w, 646), 14099200);
        w.addRow(row(7100000));                                  // band change
        QCOMPARE(doubleClick(w, 546), 7100000);
    }
    void clusterSetupNeedsACallsign()
    {
        SpotCenter center;
        SpotDialog d(&center);
        SpotSettings v;
        v.nodes = {{true, "Local", "localhost:1", {}}, {false, "Other", "example.invalid:7300", "AA5SH-2"}};
        d.fill(v);
        d.show();
        QSignalSpy saved(&d, &SpotDialog::saved);
        const auto button = [&d](const QString &text) {
            for (auto *b : d.findChildren<QPushButton *>()) if (b->text() == text) return b;
            return static_cast<QPushButton *>(nullptr);
        };
        button("Save and connect")->click();
        QCOMPARE(saved.size(), 0);
        QVERIFY(center.settings().nodes.isEmpty());
        for (auto *e : d.findChildren<QLineEdit *>()) if (e->placeholderText() == "Your callsign") e->setText("aa5sh");
        button("Save and connect")->click();
        QCOMPARE(saved.size(), 1);
        QCOMPARE(center.settings().login, "AA5SH");
        QCOMPARE(center.settings().nodes, v.nodes);
        QTRY_VERIFY(center.nodeStatus("Local").contains("trying again"));
        QCOMPARE(center.nodeStatus("Other"), QString());

        QTemporaryDir dir;
        QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
        SpotDialog::save(s, center.settings());
        QCOMPARE(SpotDialog::load(s).nodes, v.nodes);
        QCOMPARE(SpotDialog::load(s).login, "AA5SH");
        if (qEnvironmentVariableIsSet("GRAB_SPOTS")) {
            SpotSettings first;
            first.nodes = SpotCenter::suggestedNodes();
            first.serve = first.pota = true;
            d.fill(first);
            QVERIFY(d.grab().save(qEnvironmentVariable("GRAB_SPOTS")));
        }
    }
    void clickingACallsignUsesItsFrequency()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);
        w.show();
        w.addRow(row(14080000));
        // Two close stations: the second name moves to the next line.
        w.setSpots({{14080030, "AA5SH", Qt::white}, {14080230, "W1AW", Qt::white}, {14090000, "", Qt::white}});
        w.grab();
        const auto at = [&](int y) {
            QSignalSpy s(&w, &PanadapterWidget::tuneRequested);
            QTest::mouseDClick(&w, Qt::LeftButton, {}, {546, y});
            return s.isEmpty() ? -1 : s[0][0].toLongLong();
        };
        const int line = QFontMetrics(w.font()).height();
        QCOMPARE(at(28 + 2 + line / 3), 14080030);
        QCOMPARE(at(28 + 2 + line + line / 3), 14080230);
        QCOMPARE(at(200), 14080000);                    // beside the names: where the mouse is
        w.setSpots({});
        w.grab();
        QCOMPARE(at(28 + 2 + line / 3), 14080000);
    }
    void calibratesToTheSMeter()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);
        w.addRow(row(14080000));
        w.setVfo(14080000, std::pair{150, 2850});
        for (int i = 0; i < 9; ++i) w.calibrate(-90);
        QVERIFY(!w.dbmOffset());
        w.calibrate(-90);
        // 2700 Hz of noise at -100 dB per 46.9 Hz bin, less the window's 3 dB.
        const double inFilter = -100 + 10 * std::log10(2700 / 46.875 / 2);
        QVERIFY(w.dbmOffset() && std::abs(*w.dbmOffset() - (-90 - inFilter)) < .3);
        w.calibrate(-60);                       // one odd reading does not move the scale
        QVERIFY(std::abs(*w.dbmOffset() - (-90 - inFilter)) < .3);
        w.clear();
        QVERIFY(!w.dbmOffset());
    }
    void traceDrawsPeakAtItsFrequency()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);
        auto r = std::make_shared<SpectrumRow>(*row(14080000));
        const double hz = 14080000 + (kPeakX - 546) * 192.;
        r->db[size_t((hz - r->lowEdgeHz()) / r->binHz())] = -45;
        w.addRow(r);
        const QImage img = w.grab().toImage();
        const double dpr = img.devicePixelRatio();
        const int y = int(188 * dpr);            // top waterfall line, the newest row
        int best = 0, x = 0;
        for (int i = int(50 * dpr); i < int(1040 * dpr); ++i)
            if (qGray(img.pixel(i, y)) > best) best = qGray(img.pixel(i, y)), x = i;
        QVERIFY2(std::abs(x / dpr - kPeakX) <= 1.5, qPrintable(QString::number(x / dpr)));
    }
};
QTEST_MAIN(UiTest)
#include "ui_test.moc"
