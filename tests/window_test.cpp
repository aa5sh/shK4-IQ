#include "ui/MainWindow.h"
#include <QAbstractButton>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>

// The whole window against tools/k4sim.py: what is clicked must reach the right VFO.
class WindowTest : public QObject {
    Q_OBJECT
    static QAbstractButton *button(QWidget &w, const QString &text)
    {
        for (auto *b : w.findChildren<QAbstractButton *>())
            if (b->text() == text) return b;
        return nullptr;
    }
private slots:
    void bandButtonsAndWheelTuneTheRadio()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0", "--rate", "48000"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        {
            MainWindow w(dir.filePath("t.ini"));
            w.show();
            const auto vfos = w.findChildren<VfoPanel *>();
            QCOMPARE(vfos.size(), 2);
            VfoPanel &a = *vfos[0], &b = *vfos[1];
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
            QTRY_COMPARE_WITH_TIMEOUT(a.shownHz(), 14074000, 10000);
            QTRY_COMPARE(b.shownHz(), 14030000);
            QTRY_VERIFY(button(w, "20")->isChecked());

            button(w, "40")->click();           // USB, never been there
            QTRY_COMPARE(a.shownHz(), 7200000);
            QTRY_VERIFY(button(w, "40")->isChecked());
            QVERIFY(!button(w, "20")->isChecked());
            button(w, "40")->click();           // already there: stays lit and put
            QVERIFY(button(w, "40")->isChecked());

            const QPointF p = a.digitRect(3).center();
            for (int i = 0; i < 5; ++i) {
                QWheelEvent e(p, a.mapToGlobal(p), {}, {0, 120}, {}, {}, Qt::NoScrollPhase, false);
                QApplication::sendEvent(&a, &e);
            }
            QCOMPARE(a.shownHz(), 7205000);
            QTest::qWait(1500);                 // now it is what the radio reports
            QCOMPARE(a.shownHz(), 7205000);

            button(w, "20")->click();           // back to where it was
            QTRY_COMPARE(a.shownHz(), 14074000);
            button(w, "40")->click();
            QTRY_COMPARE(a.shownHz(), 7205000);
            QCOMPARE(b.shownHz(), 14030000);

            QTest::mouseClick(&b, Qt::LeftButton);
            QVERIFY(button(w, "20")->isChecked());
            button(w, "15")->click();           // CW on B
            QTRY_COMPARE(b.shownHz(), 21030000);
            QCOMPARE(a.shownHz(), 7205000);

            // Over the spectrum: the radio's own step, 10 Hz
            auto &pan = *w.findChild<PanadapterWidget *>("MAIN");
            QTRY_VERIFY(pan.isLive());
            const QPointF q = QRectF(pan.rect()).center();
            for (int i = 0; i < 3; ++i) {
                QWheelEvent e(q, pan.mapToGlobal(q), {}, {0, -120}, {}, {}, Qt::NoScrollPhase, false);
                QApplication::sendEvent(&pan, &e);
            }
            QCOMPARE(a.shownHz(), 7204970);
            QTest::qWait(1500);
            QCOMPARE(a.shownHz(), 7204970);
            QCOMPARE(b.shownHz(), 21030000);

            auto *sub = button(w, "SUB");
            auto &second = *w.findChild<PanadapterWidget *>("SUB");
            QTRY_VERIFY(sub->isChecked() && second.isVisible());
            sub->click();
            QTRY_VERIFY(!sub->isChecked());
            QTRY_VERIFY(!second.isVisible());
            sub->click();
            QTRY_VERIFY(sub->isChecked() && second.isVisible());

            // Full screen starts with the spectrum alone, and each layout keeps its own choice.
            auto *strip = w.findChild<QWidget *>("strip"), *twenty = static_cast<QWidget *>(button(w, "20"));
            QVERIFY(strip->isVisible() && twenty->isVisible());
            w.showFullScreen();
            QTRY_VERIFY(!strip->isVisible() && !twenty->isVisible() && a.isVisible());
            button(w, "Controls")->click();
            QVERIFY(strip->isVisible() && twenty->isVisible());
            button(w, "Controls")->click();
            QVERIFY(!strip->isVisible());
            w.showNormal();
            QTRY_VERIFY(strip->isVisible() && twenty->isVisible() && button(w, "Controls")->isChecked());
            for (auto *c : w.findChildren<QAbstractButton *>())
                if (c->text() == "Connect when the app opens") c->setChecked(true);
            w.close();
        }
        const QSettings saved(dir.filePath("t.ini"), QSettings::IniFormat);
        QCOMPARE(saved.value("bands/A40").toLongLong(), 7204970);
        QCOMPARE(saved.value("bands/B15").toLongLong(), 21030000);
        {
            MainWindow again(dir.filePath("t.ini"));    // no password: waits to be told
            again.show();
            QTest::qWait(500);
            QCOMPARE(again.findChildren<VfoPanel *>()[0]->shownHz(), 0);
        }
        qputenv("K4IQ_PASSWORD", "test");
        MainWindow third(dir.filePath("t.ini"));        // connects by itself
        third.show();
        QTRY_COMPARE_WITH_TIMEOUT(third.findChildren<VfoPanel *>()[0]->shownHz(), 7204970, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(third.findChild<PanadapterWidget *>("MAIN")->isLive(), 10000);
        sim.closeWriteChannel();
        if (!sim.waitForFinished(3000)) sim.kill(), sim.waitForFinished();
    }
};
QTEST_MAIN(WindowTest)
#include "window_test.moc"
