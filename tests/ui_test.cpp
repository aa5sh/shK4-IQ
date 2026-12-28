#include "ui/SpotDialog.h"
#include <QLabel>
#include <QTabWidget>
#include <QCheckBox>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include "net/BandPlan.h"
#include "net/Bands.h"
#include "ui/PanadapterWidget.h"
#include "ui/VfoPanel.h"
#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>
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
    static void wheel(PanadapterWidget &w, int x, int dy, Qt::KeyboardModifiers keys = Qt::ControlModifier,
                      Qt::ScrollPhase phase = Qt::NoScrollPhase)
    {
        QWheelEvent e({double(x), 100}, w.mapToGlobal(QPointF(x, 100)), {}, {0, dy}, {}, keys, phase, false);
        QApplication::sendEvent(&w, &e);
    }
private slots:
    void centeredVfoSlidesTheWaterfall()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 700);            // x = 46..1046, so 192 Hz per pixel; the middle is 546
        w.show();
        DisplaySettings d;
        d.autoFloor = false;
        w.setDisplay(d);
        // A carrier at 14.090 MHz, in a stream that may move.
        const auto carrier = [&](qint64 center, int rows) {
            for (int i = 0; i < rows; ++i) {
                auto r = std::make_shared<SpectrumRow>(*row(center));
                const int k = int((14090000 - r->lowEdgeHz()) / r->binHz());
                for (int j = k - 6; j <= k + 6; ++j) r->db[size_t(j)] = -50;
                w.addRow(r);
            }
        };
        // The middle of it in the waterfall at this height, or -1. The VFO line is darker.
        const auto stands = [&](int y) {
            const QImage img = w.grab().toImage();
            const double dpr = img.width() / double(w.width());
            int first = -1, last = -1;
            for (int x = 47; x < 1046; ++x)
                if (qGray(img.pixel(int(x * dpr), int(y * dpr))) > 180) first = first < 0 ? x : first, last = x;
            return first < 0 ? -1 : (first + last) / 2;
        };
        w.setVfo(14080000, {});
        carrier(14080000, 600);
        const int bottom = 640, top = 330;
        const auto near = [](int x, double want) { return std::abs(x - want) <= 3; };
        QVERIFY2(near(stands(bottom), 598), qPrintable(QString::number(stands(bottom))));

        d.centered = true;
        w.setDisplay(d);
        QCOMPARE(doubleClick(w, 546), 14080000);
        for (const qint64 vfo : {14085000, 14090000, 14120000, 14060010}) {
            w.setVfo(vfo, {});
            QCOMPARE(doubleClick(w, 546), vfo);                 // in the middle, over the whole span too
            const double x = 546 + (14090000 - vfo) / 192.;
            QVERIFY2(near(stands(top), x) && near(stands(bottom), x), qPrintable(QString("%1: %2 %3").arg(vfo).arg(stands(top)).arg(stands(bottom))));
        }
        // The stream moves along: old and new rows stay in line.
        carrier(14060010, 60);
        QCOMPARE(doubleClick(w, 546), 14060010);
        QVERIFY(near(stands(top), 546 + 29990 / 192.) && near(stands(bottom), 546 + 29990 / 192.));

        w.showSpan(20000);                                      // 20 Hz per pixel
        w.setVfo(14088000, {});
        QCOMPARE(doubleClick(w, 546), 14088000);
        QVERIFY(near(stands(top), 646) && near(stands(bottom), 646));
        for (int i = 0; i < 40; ++i) w.setVfo(14088000 + i, {});        // steps too fine to redraw add up
        w.setVfo(14088100, {});
        QVERIFY(near(stands(bottom), 641));
        wheel(w, 900, 120);                                     // zooming keeps it there
        QCOMPARE(doubleClick(w, 546), 14088100);
        w.showFullSpan();
        QCOMPARE(doubleClick(w, 546), 14088100);
        w.setVfo(14250000, {});                                 // not received yet: wait for the stream
        QCOMPARE(doubleClick(w, 546), 14088100);
        w.addRow(row(14250000));
        QCOMPARE(doubleClick(w, 546), 14250000);

        d.centered = false;                                     // back to the span as it is
        w.setVfo(14255000, {});
        w.setDisplay(d);
        QCOMPARE(doubleClick(w, 546), 14250000);
        w.setVfo(14260000, {});
        QCOMPARE(doubleClick(w, 546), 14250000);
    }
    void centeredTuningIsFast()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(2000, 1200);
        w.show();
        DisplaySettings d;
        d.centered = true;
        w.setDisplay(d);
        auto r = std::make_shared<SpectrumRow>(*row(14080000));
        r->db.assign(32768, -100.f);
        for (int i = 0; i < 1600; ++i) w.addRow(r);
        QElapsedTimer t;
        t.start();
        for (int i = 0; i < 20; ++i) w.setVfo(14080000 + 500 * i, {});
        const double ms = double(t.nsecsElapsed()) / 20e6;
        qInfo("%.1f ms a step", ms);
        QVERIFY2(ms < 40, qPrintable(QString::number(ms)));
    }
    void clearMarksTuneExactly()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);            // 192 Hz per pixel, 14.080 MHz at 546
        w.show();
        w.addRow(row(14080000));
        w.setClear({14099000}, {100, 2900});
        QCOMPARE(doubleClick(w, 653), 14099000);        // 14100.5, inside it
        QVERIFY(doubleClick(w, 640) != 14099000);       // 14098.0
        w.setClear({}, {});
        QVERIFY(doubleClick(w, 653) != 14099000);
    }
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
    void zoomButtonsKeepTheStationInView()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);            // 192 Hz per pixel, from x = 46
        w.show();
        w.zoomBy(.5);                   // nothing to zoom yet
        w.addRow(row(14080000));
        w.setVfo(14100000, std::nullopt);
        w.zoomBy(.5);
        QCOMPARE(doubleClick(w, 546), 14100000);
        QCOMPARE(doubleClick(w, 646), 14109600);        // 96 Hz per pixel
        w.setListening(14090000, std::nullopt);         // the PC's own frequency goes first
        w.zoomBy(.5);
        QCOMPARE(doubleClick(w, 546), 14090000);
        w.setListening(14000000, std::nullopt);         // out of view: around the middle
        w.zoomBy(.5);
        QCOMPARE(doubleClick(w, 546), 14090000);
        for (int i = 0; i < 20; ++i) w.zoomBy(.5);      // to 2 kHz and no further
        QCOMPARE(doubleClick(w, 946) - doubleClick(w, 546), 800);
        for (int i = 0; i < 20; ++i) w.zoomBy(2);
        QCOMPARE(doubleClick(w, 646), 14099200);        // the full span again
        w.showSpan(50000);
        QCOMPARE(doubleClick(w, 546), 14009000);        // in view again, but the band ends there
        w.setListening(0, std::nullopt);
        w.showFullSpan();
        w.showSpan(25000);
        QCOMPARE(doubleClick(w, 546), 14100000);
        QCOMPARE(doubleClick(w, 946), 14110000);        // 25 Hz per pixel
        w.showSpan(1e6);                                // more than there is
        QCOMPARE(doubleClick(w, 646), 14099200);
    }
    void bandPlanFitsTheBands()
    {
        qint64 last = 0;
        QList<qint64> covered(kBandCount);
        for (const PlanSegment &s : kBandPlan) {
            QVERIFY(s.low >= last && s.high > s.low);
            last = s.high;
            const int band = bandOf(s.low);
            QVERIFY(band >= 0 && bandOf(s.high) == band);
            covered[band] += s.high - s.low;
        }
        for (int i = 0; i < kBandCount; ++i)            // 60 m is channels
            QCOMPARE(covered[i], QLatin1String(kBands[i].name) == QLatin1String("60") ? 4 * 2800 + 15000 : kBands[i].high - kBands[i].low);
    }
    void showsTheBandPlan()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);            // 192 Hz per pixel, from x = 46
        w.show();
        w.addRow(row(14080000));
        const auto strip = [&w](qint64 center, qint64 hz) {     // the lower edge, clear of the names
            const int trace = (400 - 28 - 34) * 2 / 5;
            const QImage i = w.grab().toImage();
            const double k = i.width() / 1054.;
            return i.pixelColor(int((546 + double(hz - center) / 192) * k), int((28 + trace + 20 + 11) * k));
        };
        DisplaySettings d;
        d.bandPlan = true;
        w.setDisplay(d);
        const QColor cw = strip(14080000, 14040000), digital = strip(14080000, 14090000), phone = strip(14080000, 14165000);
        QVERIFY(cw != digital && digital != phone && phone != cw);
        QCOMPARE(strip(14080000, 14069000), cw);
        QCOMPARE(strip(14080000, 14071000), digital);
        QCOMPARE(strip(14080000, 14149000), cw);
        QCOMPARE(strip(14080000, 14151000), phone);
        QVERIFY(strip(14080000, 13995000) != cw);               // outside the band there is none
        QCOMPARE(strip(14080000, 13995000), strip(14080000, 13990000));
        QCOMPARE(doubleClick(w, 646), 14099200);                // tuning is as before
    }
    void holdsPeaks()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);            // 192 Hz per pixel, from x = 46; the trace is 137 high
        w.show();
        DisplaySettings d;
        d.averaging = 0;
        d.autoFloor = false;
        d.floorDb = -110;
        const auto feed = [&w](float level, qint64 center = 14080000) {
            auto r = std::make_shared<SpectrumRow>(*row(center));
            for (size_t i = 3000; i < 3040; ++i) r->db[i] = level;
            w.addRow(r);
        };
        // The highest point drawn over that signal, in dB. The scale's lines are fainter.
        const auto top = [&w] {
            const QImage i = w.grab().toImage();
            const double k = i.width() / 1054.;
            const int x = int((46 + 3020 * 1000 / 4096.) * k);
            for (int y = int(29 * k); y < int(164 * k); ++y)
                if (qGray(i.pixel(x, y)) > 48) return -50 - (y / k - 28) / 137 * 60;
            return -110.;
        };
        w.setDisplay(d);
        feed(-60);
        QVERIFY(std::abs(top() + 60) < 2);
        feed(-90);
        QVERIFY(std::abs(top() + 90) < 2);          // off: gone with the signal

        d.peakSeconds = 1;
        w.setDisplay(d);
        feed(-60);
        feed(-90);
        QVERIFY(std::abs(top() + 60) < 2);
        QTest::qWait(1100);
        for (int i = 0; i < 12; ++i) { feed(-90); QTest::qWait(30); }
        QVERIFY2(top() < -63 && top() > -89, qPrintable(QString::number(top())));     // falling
        for (int i = 0; i < 12; ++i) { feed(-90); QTest::qWait(150); }
        QVERIFY(std::abs(top() + 90) < 2);          // and no lower than the trace

        d.peakSeconds = DisplaySettings::kForever;
        w.setDisplay(d);
        feed(-60);
        feed(-90);
        QTest::qWait(300);
        feed(-90);
        QVERIFY(std::abs(top() + 60) < 2);
        w.clearPeaks();
        feed(-90);
        QVERIFY(std::abs(top() + 90) < 2);
        feed(-60);
        feed(-90, 14090000);                        // another place, other signals
        QVERIFY(std::abs(top() + 90) < 2);
    }
    void waterfallSnapshot()
    {
        PanadapterWidget w("SUB", Qt::yellow);
        w.resize(1054, 600);
        w.show();
        QVERIFY(w.snapshot().isNull());
        const QDateTime utc({2026, 12, 24}, {14, 5, 2, 345}, QTimeZone::utc());
        auto r = std::make_shared<SpectrumRow>(*row(14080000));
        r->utcMs = utc.toMSecsSinceEpoch();
        w.addRow(r);
        w.setVfo(14082000, {});
        w.showSpan(20000);
        QTemporaryDir dir;
        const auto path = dir.filePath("waterfall.png");
        for (int ratio : {20, 50, 80}) {
            DisplaySettings settings;
            settings.spectrumPercent = ratio;
            w.setDisplay(settings);
            const auto top = 48 + (600 - 48) * ratio / 100;
            QCOMPARE(w.utcAt(top + .1), r->utcMs);
            QCOMPARE(w.utcAt(top - 1), 0);
            QVERIFY(w.snapshot().save(path));
            QImage image(path);
            QVERIFY(image.height() > w.height() * w.devicePixelRatioF());
            QCOMPARE(image.text("Receiver"), "SUB");
            QCOMPARE(image.text("SignalUTC"), utc.toString(Qt::ISODateWithMs));
            QVERIFY(QDateTime::fromString(image.text("CapturedUTC"), Qt::ISODateWithMs).isValid());
            QCOMPARE(image.text("VFOHz"), "14082000");
            QCOMPARE(image.text("LowHz"), "14072000");
            QCOMPARE(image.text("HighHz"), "14092000");
        }
        w.clear();
        QVERIFY(w.snapshot().isNull());
        w.addRow(row(14080000));
        QVERIFY(w.snapshot().text("SignalUTC").isEmpty());
    }

    void marksTimes()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 600);
        w.show();
        DisplaySettings d;
        d.timeMarks = true;
        w.setDisplay(d);
        const qint64 end = QDateTime({2026, 12, 24}, {14, 5, 2}, QTimeZone::utc()).toMSecsSinceEpoch();
        for (int i = 599; i >= 0; --i) {                        // 20 seconds of 30 rows a second
            auto r = std::make_shared<SpectrumRow>(*row(14080000));
            r->utcMs = end - i * 1000 / 30;
            w.addRow(r);
        }
        const QImage image = w.grab().toImage();
        const double k = image.width() / 1054.;
        const int top = 28 + (600 - 48) * 2 / 5 + 20;
        QCOMPARE(w.utcAt(top + .1), end);
        QCOMPARE(w.utcAt(top - 3), 0);
        // One line at each 5, 15 or 30 seconds, where utcAt says that time is.
        QList<int> lines;
        const QRgb plain = image.pixel(int(700 * k), int(top * k) + 3);
        for (int y = int(top * k) + 3; y < std::min(image.height() - int(5 * k), int(top * k) + 598); ++y)
            if (image.pixel(int(700 * k), y) != plain) lines += y;
        QVERIFY(!lines.isEmpty());
        for (int y : lines) {
            const qint64 off = w.utcAt(y / k) % 5000;
            QVERIFY2(off < 120 || off > 4880, qPrintable(QString::number(off)));
        }
        w.clear();
        for (int i = 0; i < 100; ++i) w.addRow(row(14080000));  // the time is not known
        QCOMPARE(w.utcAt(top + .1), 0);
        w.grab();
    }
    void warnsOfOverload()
    {
        PanadapterWidget w("MAIN", Qt::green);
        const auto feed = [&w](float share, int rows) {
            auto r = std::make_shared<SpectrumRow>(*row(14080000));
            r->clipped = share;
            for (int i = 0; i < rows; ++i) w.addRow(r);
        };
        feed(.0004f, 90);               // static crashes
        QVERIFY(!w.overloaded());
        feed(.05f, 30);
        QVERIFY(w.overloaded());
        feed(0, 90);
        QVERIFY(!w.overloaded());
    }
    void clicksSnapToSignals()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);            // 192 Hz per pixel, from x = 46
        w.show();
        const auto show = [&w](int bin) {
            auto r = std::make_shared<SpectrumRow>(*row(14080000));
            for (int i = 0; i < 4096; ++i) r->db[size_t(i)] += float(i * 7919 % 13) / 4;
            r->db[size_t(bin)] = -60;
            r->db[size_t(bin - 1)] = r->db[size_t(bin + 1)] = -66;
            w.addRow(r);
        };
        show(2461);                     // 413 bins of 46.875 Hz above the center
        const qint64 carrier = 14080000 + qRound64(413 * 46.875 / 10) * 10;
        QVERIFY(doubleClick(w, 648) != carrier);
        w.setSnap(3, 3);
        QCOMPARE(doubleClick(w, 648), carrier);
        QCOMPARE(doubleClick(w, 643), carrier);
        QCOMPARE(doubleClick(w, 546), 14080000);                // nothing there
        QSignalSpy click(&w, &PanadapterWidget::clicked);
        QTest::mouseClick(&w, Qt::LeftButton, {}, {648, 100});
        QCOMPARE(click.last()[0].toLongLong(), carrier);
        QTest::mouseClick(&w, Qt::LeftButton, Qt::AltModifier, {648, 100});
        QVERIFY(click.last()[0].toLongLong() != carrier);
        w.setSnap(6, 0);                // no carrier to find in DATA
        QVERIFY(doubleClick(w, 648) != carrier);
    }
    void transmitFilterIsShaded()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);
        w.show();
        w.addRow(row(14080000));
        const auto redness = [&w](int x) {
            const QImage i = w.grab().toImage();
            const QColor c = i.pixelColor(QPoint(x, 100) * i.devicePixelRatio());
            return c.red() - c.blue();
        };
        w.setVfo(14080000, std::pair{0, 9600});
        const int plain = redness(671), own = redness(571);
        w.setTransmit(14099200, std::pair{0, 9600});            // x = 646 to 696
        QVERIFY(redness(671) > plain + 20);
        QCOMPARE(redness(571), own);
        QCOMPARE(redness(720), plain);
        w.setTransmit(14080000, std::pair{0, 9600});            // the same place: not shaded twice
        QCOMPARE(redness(571), own);
        QCOMPARE(redness(671), plain);
    }
    void filterEdgesDrag()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);
        w.show();
        w.addRow(row(14080000));
        w.setVfo(14080000, std::pair{0, 9600});                 // 50 pixels, from x = 546
        QSignalSpy filter(&w, &PanadapterWidget::filterDragged);
        const auto drag = [&](int from, int to, int y) {
            filter.clear();
            QTest::mousePress(&w, Qt::LeftButton, {}, {from, y});
            QTest::mouseMove(&w, {to, y});
            QTest::mouseRelease(&w, Qt::LeftButton, {}, {to, y});
            const auto got = filter.isEmpty() ? std::pair(0, 0) : std::pair(filter.last()[0].toInt(), filter.last()[1].toInt());
            w.showFullSpan();
            return got;
        };
        QCOMPARE(drag(596, 606, 100), std::pair(0, 0));         // not until it is allowed
        w.setFilterHandles(true, false);
        QCOMPARE(drag(596, 606, 100), std::pair(0, 11520));
        QCOMPARE(drag(546, 536, 100), std::pair(-1920, 9600));
        QCOMPARE(drag(546, 700, 100), std::pair(9550, 9600));   // the edges never cross
        QCOMPARE(drag(570, 580, 100), std::pair(0, 0));         // the middle still pans
        int top = 0;
        while (top < 100 && drag(570, 580, top) == std::pair(0, 0)) ++top;
        QCOMPARE(drag(570, 580, top), std::pair(1920, 11520));  // the top shifts
        w.setFilterHandles(true, true);
        w.setVfo(14080000, std::pair{-4800, 4800});
        QCOMPARE(drag(571, 581, 100), std::pair(-6720, 6720));
        w.setVfo(14080000, std::pair{-250, 250});               // too small to take hold of
        QCOMPARE(drag(547, 560, 100), std::pair(0, 0));
    }
    void clusterSetupNeedsACallsign()
    {
        SpotCenter center;
        SpotDialog d(&center);
        SpotSettings v;
        v.nodes = {{true, "Local", "127.0.0.1:1", {}}, {false, "Other", "example.invalid:7300", "AA5SH-2"}};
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
        for (auto *e : d.findChildren<QLineEdit *>()) {
            if (e->placeholderText() == "Your callsign") e->setText("aa5sh");
            if (e->placeholderText().contains("W1AW")) e->setText("w1aw, dl*");
            if (e->placeholderText().contains("3Y0J")) e->setText("vp8*");
        }
        for (auto *c : d.findChildren<QCheckBox *>()) if (c->text() == "160" || c->text() == "Digital" || c->text() == "Europe") c->click();
        button("Save and connect")->click();
        QCOMPARE(saved.size(), 1);
        QCOMPARE(center.settings().login, "AA5SH");
        QCOMPARE(center.settings().nodes, v.nodes);
        // Nothing is asked of or sent to PSK Reporter unless it is ticked.
        QVERIFY(!center.settings().pskReporter && !center.settings().shareHeard && !center.pskReporter().sharing());
        center.pskReporter().setServers(QUrl("http://127.0.0.1:1/"), "127.0.0.1", 9);
        for (auto *c : d.findChildren<QCheckBox *>()) if (c->text().contains("Publish")) c->click();
        button("Save and connect")->click();
        QVERIFY(center.settings().shareHeard && !center.pskReporter().sharing());       // no locator yet
        center.setLocator("EM12");
        QVERIFY(center.pskReporter().sharing());
        QTest::qWait(50);
        int whole = 0;
        for (auto *l : d.findChildren<QLabel *>()) whole += l->text().startsWith("On, sends") && l->width() >= l->sizeHint().width();
        QCOMPARE(whole, 1);                 // its status is not cut off
        if (qEnvironmentVariableIsSet("GRAB_SHARE")) QVERIFY(d.grab().save(qEnvironmentVariable("GRAB_SHARE")));
        // Windows takes some seconds to report a refused connection.
        QTRY_VERIFY_WITH_TIMEOUT(center.nodeStatus("Local").contains("trying again"), 20000);
        QCOMPARE(center.nodeStatus("Other"), QString());

        QTemporaryDir dir;
        QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
        SpotDialog::save(s, center.settings());
        QCOMPARE(SpotDialog::load(s).nodes, v.nodes);
        QCOMPARE(SpotDialog::load(s).login, "AA5SH");
        QCOMPARE(SpotDialog::load(s).ask, "sh/dx/100");
        QCOMPARE(SpotDialog::load(s).keepMinutes, 30);
        QCOMPARE(SpotDialog::load(s).tell, int(SpotSettings::Countries));
        SpotFilter want;
        want.bandsOff = 1;
        want.modesOff = 2;
        want.continentsOff = 4;
        want.calls = {"W1AW", "DL*"};
        QVERIFY(center.settings().filter == want);
        QVERIFY(SpotDialog::load(s).filter == want);
        QCOMPARE(SpotDialog::load(s).wanted, QStringList("VP8*"));
        d.fill(SpotDialog::load(s));
        button("Save and connect")->click();
        QVERIFY(center.settings().filter == want);
        if (qEnvironmentVariableIsSet("GRAB_SPOTS")) {
            SpotSettings first;
            first.nodes = SpotCenter::suggestedNodes();
            first.serve = first.pota = true;
            d.fill(first);
            for (int tab = 0; tab < 3; ++tab) {
                d.findChild<QTabWidget *>()->setCurrentIndex(tab);
                QVERIFY(d.grab().save(qEnvironmentVariable("GRAB_SPOTS") + QString::number(tab) + ".png"));
            }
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
    void plainWheelStepsAndTheViewFollows()
    {
        PanadapterWidget w("MAIN", Qt::green);
        w.resize(1054, 400);
        w.show();
        w.addRow(row(14080000));
        QSignalSpy s(&w, &PanadapterWidget::stepRequested);
        wheel(w, 646, 60, {});
        QCOMPARE(s.size(), 0);
        wheel(w, 646, 60, {});
        wheel(w, 646, -240, {});
        wheel(w, 646, 1200, {}, Qt::ScrollMomentum);
        QCOMPARE(s.size(), 2);
        QCOMPARE(s[0][0].toInt(), 1);
        QCOMPARE(s[1][0].toInt(), -2);
        QCOMPARE(doubleClick(w, 646), 14099200);        // and did not zoom
        for (int i = 0; i < 10; ++i) wheel(w, 546, 120);
        w.setVfo(14080000, {});
        QCOMPARE(doubleClick(w, 546), 14080000);
        w.setVfo(14100000, {});                         // turned out of view
        QCOMPARE(doubleClick(w, 546), 14100000);
    }
    void everyThemeGetsBrighterWithLevel()
    {
        const QStringList names = PanadapterWidget::themes();
        QVERIFY(names.size() > 1);
        for (int n = 0; n < names.size(); ++n) {
            const QImage img = PanadapterWidget::themeSample(n, {256, 1}).toImage();
            QVERIFY2(qGray(img.pixel(0, 0)) < 16, qPrintable(names[n]));
            for (int i = 32; i < 256; i += 16)
                QVERIFY2(qGray(img.pixel(i, 0)) >= qGray(img.pixel(i - 32, 0)) - (n ? 0 : 60), qPrintable(names[n]));
        }
    }
    static void turn(VfoPanel &w, int power, int dy, Qt::ScrollPhase phase = Qt::NoScrollPhase, bool inverted = false)
    {
        const QPointF p = w.digitRect(power).center();
        QWheelEvent e(p, w.mapToGlobal(p), {}, {0, dy}, {}, {}, phase, inverted);
        QApplication::sendEvent(&w, &e);
    }
    void roundsVfoDigits()
    {
        VfoPanel w("B", Qt::green);
        w.resize(400, 112);
        const auto point = w.digitRect(3).center();
        QSignalSpy sent(&w, &VfoPanel::tuneRequested);
        const auto round = [&] { QTest::mouseDClick(&w, Qt::LeftButton, {}, point.toPoint()); };
        round();
        QVERIFY(sent.isEmpty());
        VfoState v;
        v.hz = 7034499;
        w.setState(v, true);
        round();
        QCOMPARE(w.shownHz(), 7034000);
        QCOMPARE(sent.size(), 1);
        round();
        QCOMPARE(sent.size(), 1);
        turn(w, 2, 600);
        round(); // pending 7034500 rounds up
        QCOMPARE(w.shownHz(), 7035000);
        const auto snap = [&](int dy) {
            QWheelEvent e(point, w.mapToGlobal(point), {}, {0, dy}, {}, Qt::ShiftModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(&w, &e);
        };
        turn(w, 0, 120);
        snap(-120);
        QCOMPARE(w.shownHz(), 7035000);
        turn(w, 0, 120);
        snap(240);
        QCOMPARE(w.shownHz(), 7037000);
        QTRY_COMPARE(sent.last()[0].toLongLong(), 7037000);
    }
    void wheelTurnsTheDigitUnderIt()
    {
        VfoPanel w("A", Qt::green);
        w.resize(400, 112);
        QSignalSpy s(&w, &VfoPanel::tuneRequested);
        turn(w, 3, 120);
        QCOMPARE(s.size(), 0);                  // no radio
        VfoState v;
        v.hz = 7034500;
        w.setState(v, true);
        turn(w, 3, 120);
        QCOMPARE(s.takeFirst()[0].toLongLong(), 7035500);
        // Quick turns add up although the radio has not answered, in few commands.
        for (int i = 0; i < 10; ++i) turn(w, 2, 120);
        QCOMPARE(w.shownHz(), 7036500);
        w.setState(v, true);                    // a late report must not undo them
        QCOMPARE(w.shownHz(), 7036500);
        QTRY_COMPARE(s.size(), 1);
        QCOMPARE(s.takeFirst()[0].toLongLong(), 7036500);
        v.hz = 7036500;
        w.setState(v, true);
        // Carries, part steps, "natural" scrolling and coasting
        turn(w, 4, -120);
        QCOMPARE(w.shownHz(), 7026500);
        turn(w, 4, -60);
        QCOMPARE(w.shownHz(), 7026500);
        turn(w, 4, -60);
        QCOMPARE(w.shownHz(), 7016500);
        turn(w, 4, -120, Qt::NoScrollPhase, true);
        QCOMPARE(w.shownHz(), 7026500);
        turn(w, 4, 1200, Qt::ScrollMomentum);
        QCOMPARE(w.shownHz(), 7026500);
        turn(w, 7, 1200);                       // beyond the K4's range
        QCOMPARE(w.shownHz(), 7026500);
        // A radio that never goes there is believed in the end.
        QTRY_COMPARE_WITH_TIMEOUT(w.shownHz(), 7036500, 3000);
        turn(w, 0, 120);
        w.cancelTuning();
        QCOMPARE(w.shownHz(), 7036500);
    }
    void bandsHoldTheirStartingPoints()
    {
        for (int i = 0; i < kBandCount; ++i) {
            QCOMPARE(bandOf(kBands[i].cw), i);
            QCOMPARE(bandOf(kBands[i].voice), i);
        }
        QCOMPARE(bandOf(9000000), -1);
    }
    void spansStayInsideTheBand()
    {
        QCOMPARE(centerInBand(14083950, 14091133, 384000), 14175000);       // all of 20 m
        QCOMPARE(centerInBand(3510000, 3510000, 384000), 3684000);          // 80 m is wider: up to its edges
        QCOMPARE(centerInBand(3990000, 3990000, 384000), 3816000);
        QCOMPARE(centerInBand(3750000, 3750000, 384000), 3750000);
        QCOMPARE(centerInBand(14010000, 14010000, 192000), 14092000);
        QCOMPARE(centerInBand(9000000, 9010000, 384000), 9010000);          // no band
        for (const Band &b : kBands) for (const int rate : {48000, 96000, 192000, 384000})
            for (qint64 hz = b.low; hz <= b.high; hz += 5000) QVERIFY(std::abs(centerInBand(hz, hz, rate) - hz) < rate / 2);
    }
};
QTEST_MAIN(UiTest)
#include "ui_test.moc"
