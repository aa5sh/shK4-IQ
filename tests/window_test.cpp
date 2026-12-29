#include "ui/MainWindow.h"
#include "ui/MessagePanel.h"
#include "ui/DspPanel.h"
#include "ui/DecodedLine.h"
#include "net/ReleaseInfo.h"
#include <QSplitter>
#include "ui/RecordingBrowser.h"
#include "ui/HistoryView.h"
#include <QTreeWidget>
#include <QTabWidget>
#include <QPointer>
#include "ui/PasswordOptions.h"
#include "dsp/BandActivity.h"
#include "net/Bands.h"
#include "net/CatClient.h"
#include "net/SpotCenter.h"
#include "ui/MapPanel.h"
#include "ui/VoicePanel.h"
#include <QInputDialog>
#include <QKeySequenceEdit>
#include <QDialogButtonBox>
#include "ui/WorldMap.h"
#include <QSignalSpy>
#include <random>
#include "ui/SkimmerPanel.h"
#include <QTableWidget>
#include <QCheckBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QAbstractButton>
#include <QComboBox>
#include <QClipboard>
#include <QDir>
#include <QDockWidget>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QProcess>
#include <QSettings>
#include <QSlider>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBrowser>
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
    void receiveFilterPresets()
    {
        QTemporaryDir dir;
        const auto ini = dir.filePath("filters.ini");
        QSettings(ini, QSettings::IniFormat).setValue("followRadio", false);
        for (bool first : {true, false}) {
            MainWindow w(ini);
            w.show();
            auto *filters = w.findChild<QPushButton *>("receiveFilters");
            auto *width = w.findChild<QComboBox *>("receiveWidth");
            auto *mode = w.findChild<QComboBox *>("receiveMode");
            auto *slot = w.findChild<QAction *>("receiveFilter1");
            auto *reset = w.findChild<QAction *>("receiveFilter0");
            QVERIFY(filters && filters->menu() && width && mode && slot && reset);
            auto *menu = filters->menu();
            const auto edit = [&](bool save) {
                emit menu->aboutToShow();
                QTimer::singleShot(0, [&] {
                    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                    QVERIFY(dialog);
                    QTimer::singleShot(3000, dialog, &QDialog::reject);
                    auto *name = dialog->findChild<QLineEdit *>("filterName1");
                    auto *bw = dialog->findChild<QSpinBox *>("filterWidth1");
                    auto *pitch = dialog->findChild<QSpinBox *>("filterPitch1");
                    if (!name || !bw || !pitch) {
                        dialog->reject();
                        QFAIL("Missing preset fields");
                    }
                    if (save && first) {
                        button(*dialog, "Use current")->click();
                        QCOMPARE(bw->value(), 2700);
                        name->setText("Weak DX");
                        bw->setValue(1823);
                        pitch->setValue(1250);
                        if (qEnvironmentVariableIsSet("GRAB_FILTERS"))
                            dialog->grab().save(qEnvironmentVariable("GRAB_FILTERS"));
                    } else {
                        QCOMPARE(name->text(), QString("Weak DX"));
                        button(*dialog, "Clear")->click();
                    }
                    dialog->findChild<QDialogButtonBox *>()->button(save ? QDialogButtonBox::Save : QDialogButtonBox::Cancel)->click();
                });
                menu->actions().last()->trigger();
            };
            if (first) {
                edit(true);
                QCOMPARE(width->currentData().toInt(), 2700);
                edit(false); // cancelled clear
            } else {
                QCOMPARE(width->currentData().toInt(), 1820);
                reset->trigger();
                QCOMPARE(width->currentData().toInt(), 2700);
            }
            emit menu->aboutToShow();
            auto *item = menu->actions().at(1);
            QVERIFY(item->text().contains("Weak DX"));
            item->trigger();
            QCOMPARE(width->currentData().toInt(), 1820);
            auto *shift = w.findChild<QSpinBox *>("receiveShift");
            QVERIFY(shift && !shift->isHidden());
            QCOMPARE(shift->value(), 1250);
            mode->setCurrentText("CW");
            slot->trigger();
            QCOMPARE(width->currentData().toInt(), 500);
            QVERIFY(shift->isHidden());
            mode->setCurrentText("LSB");
            slot->trigger();
            QCOMPARE(width->currentData().toInt(), 1820);
            if (!first) {
                edit(true);
                reset->trigger();
                slot->trigger();
                QCOMPARE(width->currentData().toInt(), 2700);
            }
            w.close();
        }
    }

    void dspProfiles()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("profiles.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            s.setValue("followRadio", false);
            s.setValue("dsp/releaseMs", 650);
        }
        for (bool first : {true, false}) {
            MainWindow w(path);
            w.show();
            auto *panel = w.findChild<DspPanel *>();
            panel->present();
            auto *release = panel->findChild<QSpinBox *>("releaseMs");
            auto *mode = w.findChild<QComboBox *>("receiveMode");
            auto *nr = w.findChild<QComboBox *>("noiseReduction");
            auto *names = panel->findChild<QComboBox *>("dspProfiles");
            auto *load = panel->findChild<QPushButton *>("dspLoad");
            auto *save = panel->findChild<QPushButton *>("dspSave");
            auto *remove = panel->findChild<QPushButton *>("dspDelete");
            QVERIFY(release && mode && nr && names && load && save && remove);
            const auto toggles = {button(w, "NB"), button(w, "WNB"), button(w, "EQ"), button(w, "SQL")};
            for (auto *b : toggles) QVERIFY(b);
            if (first) {
                QVERIFY(!load->isEnabled() && !remove->isEnabled());
                QCOMPARE(release->value(), 650);
                release->setValue(150);
                nr->setCurrentIndex(1);
                for (auto *b : toggles) b->setChecked(true);
                panel->findChild<QCheckBox *>("dspCompare")->click();
                QTimer::singleShot(0, [] {
                    auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                    QVERIFY(dialog);
                    dialog->setTextValue("  DX / quiet  ");
                    dialog->accept();
                });
                save->click();
                release->setValue(300);
                nr->setCurrentIndex(0);
                for (auto *b : toggles) b->setChecked(false);
            }
            QCOMPARE(names->currentText(), QString("DX / quiet"));
            mode->setCurrentIndex(mode->findData(3));
            QCOMPARE(names->count(), 0);
            QCOMPARE(release->value(), first ? 650 : 850);
            release->setValue(850);
            mode->setCurrentIndex(mode->findData(1));
            QCOMPARE(release->value(), 300);
            QCOMPARE(nr->currentIndex(), 0);
            for (auto *b : toggles) QVERIFY(!b->isChecked());
            if (!first) {
                auto *swap = panel->findChild<QPushButton *>("dspSwitch");
                QVERIFY(swap);
                swap->click();
                load->click();
                swap->click();
                QCOMPARE(release->value(), 300);
                QCOMPARE(nr->currentIndex(), 0);
                for (auto *b : toggles) QVERIFY(!b->isChecked());
                swap->click();
                QCOMPARE(release->value(), 150);
                QCOMPARE(nr->currentIndex(), 1);
                for (auto *b : toggles) QVERIFY(b->isChecked());
                QTimer::singleShot(0, [] {
                    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                    QVERIFY(box);
                    box->button(QMessageBox::Yes)->click();
                });
                remove->click();
                QCOMPARE(names->count(), 0);
                QCOMPARE(release->value(), 150);
            }
            w.close();
        }
    }

    void dspComparison()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("comparison.ini");
        QSettings(path, QSettings::IniFormat).setValue("followRadio", false);
        for (bool first : {true, false}) {
            MainWindow w(path);
            w.show();
            auto *panel = w.findChild<DspPanel *>();
            auto *open = w.findChild<QPushButton *>("openDsp");
            auto *mode = w.findChild<QComboBox *>("receiveMode");
            auto *swap = panel->findChild<QPushButton *>("dspSwitch");
            auto *keep = panel->findChild<QPushButton *>("dspKeep");
            auto *release = panel->findChild<QSpinBox *>("releaseMs");
            auto *defaults = panel->findChild<QCheckBox *>("dspCompare");
            QVERIFY(open && mode && swap && keep && release && defaults);
            open->click();
            QVERIFY(keep->isHidden());
            QCOMPARE(release->value(), first ? 500 : 375);
            if (first) {
                release->setValue(250);
                swap->click();
                QCOMPARE(release->value(), 250);
                QCOMPARE(open->text(), QString("DSP B…"));
                QVERIFY(keep->isVisible());
                release->setValue(750);
                if (qEnvironmentVariableIsSet("GRAB_AB")) QVERIFY(panel->grab().save(qEnvironmentVariable("GRAB_AB")));
                panel->close();
                mode->setCurrentIndex(mode->findData(3));
                open->click();
                QVERIFY(keep->isHidden());
                swap->click();
                release->setValue(900);
                mode->setCurrentIndex(mode->findData(2));
                QCOMPARE(release->value(), 750);
                defaults->click();
                swap->click();
                QVERIFY(!defaults->isChecked());
                QCOMPARE(release->value(), 250);
                QCOMPARE(open->text(), QString("DSP A…"));
                release->setValue(350);
                swap->click();
                QCOMPARE(release->value(), 750);
                swap->click();
                QCOMPARE(release->value(), 350);
                keep->click();
                QVERIFY(keep->isHidden());
                QCOMPARE(release->value(), 350);
                mode->setCurrentIndex(mode->findData(3));
                QCOMPARE(release->value(), 900);
                keep->click();
                QCOMPARE(release->value(), 900);
                mode->setCurrentIndex(mode->findData(2));
                swap->click();
                QCOMPARE(release->value(), 350);
                release->setValue(375); // only the active side survives restart
            }
            w.close();
        }
    }

    void advancedDsp()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("dsp.ini");
        QSettings(path, QSettings::IniFormat).setValue("dsp/releaseMs", -1);
        for (int run : {0, 1}) {
            MainWindow w(path);
            w.show();
            auto *panel = w.findChild<DspPanel *>();
            auto *open = w.findChild<QPushButton *>("openDsp");
            QVERIFY(panel && open && !panel->isVisible());
            open->click();
            QVERIFY(panel->isVisible() && !panel->isModal());
            auto *compare = panel->findChild<QCheckBox *>("dspCompare");
            auto *restore = panel->findChild<QPushButton *>("dspReset");
            auto *release = panel->findChild<QSpinBox *>("releaseMs");
            auto *range = panel->findChild<QSpinBox *>("searchHz");
            QVERIFY(compare && restore && range && release);
            QVERIFY(!compare->isChecked());
            QCOMPARE(release->value(), run ? 150 : 500);
            QCOMPARE(range->value(), run ? 75 : 250);
            QSignalSpy updates(panel, &DspPanel::changed);
            if (!run) {
                if (qEnvironmentVariableIsSet("GRAB_DSP")) QVERIFY(panel->grab().save(qEnvironmentVariable("GRAB_DSP")));
                release->setValue(150);
                range->setValue(75);
                QCOMPARE(updates.size(), 2);
                compare->click();
                AudioSettings::Receiver defaults;
                panel->apply(panel->values(), defaults, true);
                QCOMPARE(defaults.dynamics.releaseMs, 500);
                QCOMPARE(defaults.tones.searchHz, 250);
                AudioSettings::Receiver other;
                panel->apply(panel->values(), other, false);
                QCOMPARE(other.dynamics.releaseMs, 150);
                QVERIFY(!range->isEnabled());
                panel->close();
                QVERIFY(!compare->isChecked() && range->isEnabled());
                AudioSettings::Receiver custom;
                panel->apply(panel->values(), custom, true);
                QCOMPARE(custom.dynamics.releaseMs, 150);
                QCOMPARE(custom.tones.searchHz, 75);
            } else {
                restore->click();
                QCOMPARE(updates.size(), 1);
                QCOMPARE(release->value(), 500);
                QCOMPARE(range->value(), 250);
            }
            w.close();
        }
    }

    void cwMessageSlots()
    {
        QTemporaryDir dir;
        QSettings settings(dir.filePath("messages.ini"), QSettings::IniFormat);
        {
            MessagePanel panel;
            for (int n : {7, 8}) {
                auto *field = panel.findChild<QLineEdit *>(QString("textEdit%1").arg(n));
                QVERIFY(field && field->text().isEmpty());
                field->setText(QString("TEST %1").arg(n));
            }
            panel.save(settings);
        }
        MessagePanel panel;
        panel.load(settings);
        MessagePanel::State s;
        s.ready = true;
        s.radio.vfo[0].mode = 3;
        panel.setState(s);
        auto *allow = panel.findChild<QCheckBox *>("allowTransmit");
        auto *status = panel.findChild<QLabel *>("txConfirmation");
        QVERIFY(allow && status);
        allow->click();
        QSignalSpy sent(&panel, &MessagePanel::textRequested);
        for (int n : {7, 8}) {
            auto *button = panel.findChild<QPushButton *>(QString("text%1").arg(n));
            QVERIFY(button && button->isEnabled());
            s.pending = s.testPending = true;
            s.pendingKeys = "TS";
            panel.setState(s);
            QVERIFY(!button->isEnabled() && !status->isHidden());
            QVERIFY(!status->text().contains("CONFIRMED") && status->text().contains("TS"));
            auto *recheck = panel.findChild<QPushButton *>("recheckK4");
            QVERIFY(recheck && !recheck->isHidden());
            QSignalSpy requested(&panel, &MessagePanel::recheckRequested);
            recheck->click();
            QCOMPARE(requested.size(), 1);
            QVERIFY(!allow->isChecked());
            s.pending = s.testPending = false;
            s.radio.txTest = true;
            panel.setState(s);
            QVERIFY(status->text().contains("CONFIRMED") && recheck->isHidden());
            QVERIFY(!button->isEnabled());
            allow->click();
            button->click();
            QCOMPARE(sent.size(), 1);
            QCOMPARE(sent.takeFirst().first().toString(), QString("TEST %1").arg(n));
        }
    }

    void clearDecodedCw()
    {
        DecodedLine main("MAIN", Qt::green), sub("SUB", Qt::cyan);
        SkimmerSpot spot;
        spot.id = 42;
        spot.call = "N7QXB";
        spot.text = "CQ";
        spot.typed = 2;
        main.show(spot, Qt::white);
        sub.show(spot, Qt::white);
        auto *clear = main.findChild<QPushButton *>("clearDecodedMAIN");
        QVERIFY(clear && clear->isEnabled());
        clear->click();
        main.show(spot, Qt::white);
        QVERIFY(!clear->isEnabled() && main.spot()->text.isEmpty());
        QCOMPARE(main.spot()->call, spot.call);
        QCOMPARE(sub.spot()->text, spot.text);
        spot.text += " DE";
        spot.typed += 3;
        main.show(spot, Qt::white);
        QCOMPARE(main.spot()->text, QString(" DE"));
        ++spot.id;
        main.show(spot, Qt::white);
        QCOMPARE(main.spot()->text, spot.text);
        spot.mode = SkimMode::Ft8;
        main.show(spot, Qt::white);
        QVERIFY(clear->isHidden());
    }

    void dfnrSettings()
    {
        if (!NoiseReducer::available(NrMethod::DeepFilter)) QSKIP("DeepFilterNet unavailable");
        QTemporaryDir dir;
        const auto ini = dir.filePath("dfnr.ini");
        {
            QSettings s(ini, QSettings::IniFormat);
            s.setValue("followRadio", false);
            s.setValue("mode", 2);
            s.setValue("nr/voiceMethod", 4);  // DeepFilter saved by 0.23
            s.setValue("nr/voiceStrength", 50);
        }
        for (int run = 0; run < 2; ++run) {
            MainWindow w(ini);
            w.show();
            auto *nr = w.findChild<QComboBox *>("noiseReduction");
            auto *limit = w.findChild<QSpinBox *>("dfnrLimit");
            auto *beta = w.findChild<QDoubleSpinBox *>("dfnrBeta");
            QVERIFY(nr && limit && beta);
            QCOMPARE(nr->currentData().toInt(), int(NrMethod::DeepFilter));
            QVERIFY(!limit->isHidden() && !beta->isHidden());
            QCOMPARE(limit->value(), run ? 60 : 23);
            QCOMPARE(beta->value(), run ? .12 : 0.);
            limit->setValue(0);
            QVERIFY(!beta->isEnabled());
            limit->setValue(60);
            QVERIFY(beta->isEnabled());
            beta->setValue(.12);
            nr->setCurrentIndex(nr->findData(int(NrMethod::Spectral)));
            QVERIFY(limit->isHidden() && beta->isHidden());
            nr->setCurrentIndex(nr->findData(int(NrMethod::DeepFilter)));
            QCOMPARE(limit->value(), 60);
            QCOMPARE(beta->value(), .12);
            w.close();
        }
    }

    void forgetsOnlyTheSelectedPassword()
    {
        QCheckBox remember, automatic;
        QLineEdit host("  radio.local  ");
        QStringList deleted;
        bindPasswordOptions(&remember, &automatic, &host, [&](const QString &key) { deleted << key; });
        automatic.setChecked(true);
        QVERIFY(remember.isChecked());
        remember.setChecked(false);
        QVERIFY(!automatic.isChecked() && deleted.isEmpty());
        automatic.click();
        remember.click();
        QVERIFY(!automatic.isChecked());
        QCOMPARE(deleted, QStringList{"radio.local"});
        host.clear();
        remember.click();
        remember.click();
        QCOMPARE(deleted.size(), 1);
    }

    void namedConnections()
    {
        QTemporaryDir dir;
        const auto ini = dir.filePath("profiles.ini");
        QSettings(ini, QSettings::IniFormat).setValue("host", "home.local");
        for (bool first : {true, false}) {
            MainWindow w(ini);
            w.show();
            button(w, "Setup…")->click();
            auto *combo = w.findChild<QComboBox *>("connectionProfiles");
            auto *host = w.findChild<QLineEdit *>("radioHost");
            auto *password = w.findChild<QLineEdit *>("radioPassword");
            auto *iq = w.findChild<QSpinBox *>("radioIqPort");
            auto *cat = w.findChild<QSpinBox *>("radioCatPort");
            auto *useCat = button(w, "Read and tune the VFOs (CAT)");
            auto *automatic = button(w, "Connect when the app opens");
            QVERIFY(combo && host && password && iq && cat && useCat && automatic);
            auto save = [&](const QString &name) {
                QTimer::singleShot(0, [name] {
                    auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                    QVERIFY(dialog);
                    dialog->setTextValue(name);
                    dialog->accept();
                });
                button(w, "Save as…")->click();
            };
            if (first) {
                password->setText("never-write-this");
                save("Home");
                host->selectAll();
                QTest::keyClicks(host, "remote.local");
                QVERIFY(password->text().isEmpty());
                iq->setValue(11223);
                cat->setValue(12345);
                useCat->setChecked(false);
                save("Remote");
            }
            QCOMPARE(combo->count(), 3);
            for (const auto &name : {QString("Home"), QString("Remote")}) {
                const bool remote = name == "Remote";
                password->setText("never-write-this");
                automatic->setChecked(true);
                combo->setCurrentIndex(combo->findData(name));
                emit combo->activated(combo->currentIndex());
                QCOMPARE(host->text(), remote ? "remote.local" : "home.local");
                QCOMPARE(iq->value(), remote ? 11223 : int(IqProtocol::kDefaultPort));
                QCOMPARE(cat->value(), remote ? 12345 : int(CatClient::kDefaultPort));
                QCOMPARE(useCat->isChecked(), !remote);
                QVERIFY(!automatic->isChecked() && password->text().isEmpty());
            }
            w.close();
        }
        QFile file(ini);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("never-write-this"));
    }

    void keyboardPreferences()
    {
        QTemporaryDir dir;
        const auto ini = dir.filePath("keys.ini");
        const QKeySequence custom(Qt::Key_F8), normal(Qt::CTRL | Qt::SHIFT | Qt::Key_I);
        for (bool first : {true, false}) {
            MainWindow w(ini);
            auto *diagnostics = w.findChild<QAction *>("showDiagnostics");
            QCOMPARE(diagnostics->shortcut(), first ? normal : custom);
            QAction *open = nullptr;
            for (auto *a : w.findChildren<QAction *>()) if (a->text() == "Keyboard Shortcuts…") open = a;
            QVERIFY(open);
            QTimer::singleShot(0, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto *buttons = dialog->findChild<QDialogButtonBox *>();
                QKeySequenceEdit *edit = nullptr;
                for (auto *e : dialog->findChildren<QKeySequenceEdit *>())
                    if (e->accessibleName() == diagnostics->text()) edit = e;
                if (!edit || !buttons) {
                    dialog->reject();
                    QFAIL("Shortcut editor missing");
                }
                if (first) {
                    edit->setKeySequence(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
                    buttons->button(QDialogButtonBox::Ok)->click();
                    const bool conflict = dialog->isVisible();
                    edit->setKeySequence(QKeySequence(Qt::Key_Escape));
                    buttons->button(QDialogButtonBox::Ok)->click();
                    const bool reserved = dialog->isVisible();
                    edit->setKeySequence(custom);
                    buttons->button(QDialogButtonBox::Ok)->click();
                    QVERIFY(conflict && reserved);
                } else {
                    buttons->button(QDialogButtonBox::RestoreDefaults)->click();
                    buttons->button(QDialogButtonBox::Ok)->click();
                }
                if (dialog->isVisible()) dialog->reject();
            });
            open->trigger();
            QCOMPARE(diagnostics->shortcut(), first ? custom : normal);
        }
    }

    void fitsSmallScreens()
    {
        QTemporaryDir dir;
        {
            QSettings s(dir.filePath("small.ini"), QSettings::IniFormat);
            s.setValue("skimmerDecoder", "ggmorse");        // no download
            s.setValue("topButtons", QStringList{"list", "spots", "heardBy", "pileup", "findClear", "voice", "activity", "map", "beacons", "memories", "messages"});
        }
        MainWindow w(dir.filePath("small.ini"));
        w.show();
        w.findChild<QDockWidget *>("skimmer")->show();
        button(w, "List")->show();                      // as while the skimmer runs
        QTest::qWait(50);
        if (qEnvironmentVariableIsSet("GRAB_SMALL")) qInfo("needs %d", w.minimumSizeHint().width());
        QVERIFY2(w.minimumSizeHint().width() <= 1100, qPrintable(QString::number(w.minimumSizeHint().width())));
        auto &pan = *w.findChild<PanadapterWidget *>("MAIN");
        for (const int width : {2000, 1664, 1100}) {
            w.resize(width, 900);
            QTest::qWait(50);
            QCOMPARE(w.width(), width);
            // Every control is inside its row, and the rows are above the spectrum.
            for (auto *b : w.centralWidget()->findChildren<QAbstractButton *>()) {
                if (!b->isVisible()) continue;
                const QRect r(b->mapTo(&w, QPoint()), b->size()), row(b->parentWidget()->mapTo(&w, QPoint()), b->parentWidget()->size());
                QVERIFY2(row.contains(r) && r.width() >= b->minimumSizeHint().width(), qPrintable(b->text()));
                QVERIFY2(r.bottom() < pan.mapTo(&w, QPoint()).y(), qPrintable(b->text()));
            }
            if (qEnvironmentVariableIsSet("GRAB_SMALL")) QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_SMALL") + QString::number(width) + ".png"));
        }
    }
    void choosesTheButtonsAtTheTop()
    {
        QTemporaryDir dir;
        // The one in the submenu, as the menu has another of that name for the panel itself.
        const auto choice = [](QWidget &w, const QString &text) -> QAction * {
            for (auto *m : w.findChildren<QMenu *>())
                if (m->title() == "Buttons at the Top") for (auto *a : m->actions()) if (a->text() == text) return a;
            return nullptr;
        };
        const QStringList out{"List", "Spots…", "Heard by", "Find clear", "Voice text", "Activity", "Beacons", "Memories", "Messages"};
        {
            MainWindow w(dir.filePath("t.ini"));
            w.show();
            for (const QString &b : out) QVERIFY2(!button(w, b)->isVisible(), qPrintable(b));
            for (const char *b : {"Record", "Play…", "Replay", "Skimmer", "Pileup", "Display", "Setup…", "Controls"}) QVERIFY2(button(w, b)->isVisible(), b);
            if (qEnvironmentVariableIsSet("GRAB_TOP")) {
                w.resize(1310, 800);
                QTest::qWait(100);
                QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_TOP")));
            }
            // The menu opens the panel all the same.
            auto *panel = w.findChild<QDockWidget *>("clear");
            for (auto *a : w.findChildren<QAction *>()) if (a->text() == "Find Clear" && a != choice(w, "Find Clear")) a->trigger();
            QVERIFY(panel->isVisible() && !button(w, "Find clear")->isVisible());
            for (auto *a : w.findChildren<QAction *>()) if (a->text() == "Spots…") QCOMPARE(a->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
            choice(w, "Beacons")->trigger();
            choice(w, "Pileup")->trigger();
            QVERIFY(button(w, "Beacons")->isVisible() && !button(w, "Pileup")->isVisible());
            QVERIFY(!w.findChild<QDockWidget *>("beacons")->isVisible());
            choice(w, "Beacons")->trigger();                // none left
            QVERIFY(!button(w, "Beacons")->parentWidget()->isVisible());
            choice(w, "Memories")->trigger();
            w.close();
        }
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        QVERIFY(button(w, "Memories")->isVisible() && !button(w, "Pileup")->isVisible() && !button(w, "Beacons")->isVisible());
    }
    void writesDownWhatIsSaid()
    {
        VoicePanel panel;
        panel.setKnown([](const QString &c) { return c == "WA3UKC"; });
        auto *status = panel.findChild<QLabel *>("voiceStatus");
        auto *text = panel.findChild<QTextBrowser *>("voiceText");
        auto *download = panel.findChild<QPushButton *>("voiceDownload");
        QTemporaryDir dir;
        auto *size = panel.findChild<QComboBox *>("voiceModel");
        panel.setOn(true);
        size->setCurrentIndex(size->findText("Small model"));
        QVERIFY2(status->text().contains("190 MB"), qPrintable(status->text()));
        size->setCurrentIndex(size->findText("Large model"));
        QVERIFY2(status->text().contains("574 MB"), qPrintable(status->text()));
        panel.setOn(false);
        QTcpServer web;                                     // has no such file; a refused connection can take Qt 30 s to notice
        QVERIFY(web.listen(QHostAddress::LocalHost));
        connect(&web, &QTcpServer::newConnection, this, [&web] {
            auto *s = web.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, s, [s] {
                s->readAll();
                s->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
                s->disconnectFromHost();
            });
        });
        panel.model().setSource({QUrl(QString("http://127.0.0.1:%1/none").arg(web.serverPort())), "00", 1000, dir.filePath("model.bin")});
        panel.resize(520, 320);
        panel.show();
        panel.setOn(true);
        QVERIFY2(status->text().contains("no sound leaves it") && download->isVisible(), qPrintable(status->text()));
        download->click();
        QTRY_VERIFY2(status->text().contains("did not download"), qPrintable(status->text()));
        QVERIFY(!QFile::exists(dir.filePath("model.bin.part")));

        VoiceText t;
        t.text = "CQ CQ CQ, this is Whiskey Alpha 3, Uniform Kilo Charlie, calling <b>CQ</b>.";
        t.hz = 7200000, t.startMs = 1766698530000;
        panel.add(t);
        t.text = "Kilo Bravo 3, Bravo X-Ray Lima, WA3 UKC. Thanks for the call.";
        t.startMs += 9000;
        panel.add(t);
        t.text = "Something about the weather there.";
        t.doubtful = true;
        panel.add(t);
        t.text.clear();
        panel.add(t);
        const QString all = text->toPlainText();
        QVERIFY2(all.contains("CQ CQ CQ, this is WA3UKC, calling <b>CQ</b>.") && all.contains("KB3BXL, WA3UKC. Thanks") && all.contains("weather"), qPrintable(all));
        QCOMPARE(all.count("7200.0 kHz"), 1);
        QVERIFY(text->toHtml().contains("#4dd0e1") && text->toHtml().contains("#fac775"));
        if (qEnvironmentVariableIsSet("GRAB_VOICE")) QVERIFY(panel.grab().save(qEnvironmentVariable("GRAB_VOICE")));
        panel.findChild<QCheckBox *>("voiceDoubtful")->setChecked(false);
        QVERIFY(!text->toPlainText().contains("weather") && text->toPlainText().contains("KB3BXL"));
        button(panel, "Clear text")->click();
        QVERIFY(text->toPlainText().isEmpty());
    }
    // By hand: VOICE_MODEL=ggml-large-v3-turbo-q5_0.bin VOICE_RECORDING=x.k4iq VOICE_SECONDS=40 GRAB_VOICE=v.png
    void writesDownARecording()
    {
        if (!qEnvironmentVariableIsSet("VOICE_MODEL")) QSKIP("needs the speech model");
        QTemporaryDir dir;
        MainWindow w(dir.filePath("v.ini"));
        w.resize(1500, 1000);
        w.show();
        auto *panel = w.findChild<VoicePanel *>("voice");
        const QString model = qEnvironmentVariable("VOICE_MODEL");
        panel->model().setSource({QUrl(), "", QFileInfo(model).size(), model});
        w.playFile(qEnvironmentVariable("VOICE_RECORDING"));
        for (auto *a : w.findChildren<QAction *>()) if (a->text() == "Voice Text" && !a->shortcut().isEmpty()) a->trigger();
        QVERIFY(panel->isVisible());
        auto *status = panel->findChild<QLabel *>("voiceStatus");
        QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Listening"), 20000);
        QTest::qWait(qEnvironmentVariableIntValue("VOICE_SECONDS") * 1000);
        qInfo("%s\n%s", qPrintable(status->text()), qPrintable(panel->findChild<QTextBrowser *>("voiceText")->toPlainText()));
        QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_VOICE")));
    }
    void zoomsFromButtonsAndKeys()
    {
        QTemporaryDir dir;
        MainWindow w(dir.filePath("zoom.ini"));
        w.show();
        auto &pan = *w.findChild<PanadapterWidget *>("MAIN");
        auto r = std::make_shared<SpectrumRow>();
        r->bits = 24;
        r->rate = 192000;
        r->centerHz = 14080000;
        r->db.assign(4096, -100.f);
        pan.addRow(r);
        const int middle = 46 + (pan.width() - 54) / 2;
        const auto span = [&] {                         // between two places 200 pixels apart
            QList<qint64> hz;
            const auto c = connect(&pan, &PanadapterWidget::tuneRequested, &pan, [&hz](qint64 f) { hz += f; });
            for (const int x : {middle - 100, middle + 100}) QTest::mouseDClick(&pan, Qt::LeftButton, {}, {x, 100});
            disconnect(c);
            return hz.size() == 2 ? double(hz[1] - hz[0]) : 0.;
        };
        const double full = span();
        QVERIFY(full > 0);
        const auto zoomed = [&](double by) { return std::abs(span() * by - full) <= 40 * by; };
        button(w, "Zoom +")->click();
        QVERIFY(zoomed(2));
        w.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        QTest::keyClick(&w, Qt::Key_Equal, Qt::ControlModifier);
        QVERIFY(zoomed(4));
        QTest::keyClick(&w, Qt::Key_Minus, Qt::ControlModifier);
        QVERIFY(zoomed(2));
        button(w, "Zoom −")->click();
        QVERIFY(zoomed(1));
        QTest::keyClick(&w, Qt::Key_3, Qt::ControlModifier);
        QVERIFY(zoomed(192 / 25.));
        const auto spans = qobject_cast<QPushButton *>(button(w, "Span"))->menu()->actions();
        QCOMPARE(spans.size(), 5);
        spans[4]->trigger();
        QVERIFY(zoomed(1.92));
        QTest::keyClick(&w, Qt::Key_0, Qt::ControlModifier);
        QVERIFY(zoomed(1));
    }
    void decodedTextFollowsTheVfo()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0", "--rate", "48000", "--cw"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        {
            QSettings s(dir.filePath("t.ini"), QSettings::IniFormat);
            s.setValue("skimmerDecoder", "ggmorse");        // no download
            s.setValue("listen", 0);
            s.setValue("volumeLevel", 0);
        }
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        auto *main = w.findChild<DecodedLine *>("decodedMAIN"), *sub = w.findChild<DecodedLine *>("decodedSUB");
        auto *cat = w.findChild<CatClient *>();
        QVERIFY(main && sub && cat && !main->isVisible());
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].mode == 3, 10000);
        QVERIFY(!main->isVisible());                        // the skimmer is off
        button(w, "Skimmer")->click();
        QVERIFY(main->isVisible() && !sub->isVisible() && !main->spot());
        QVERIFY(cat->tune(0, 14044000));                    // the strongest station
        const auto reads = [](DecodedLine *l, const char *call) { return l->spot() && l->spot()->call == call; };
        QTRY_VERIFY_WITH_TIMEOUT(reads(main, "VE9XYZ"), 25000);
        QVERIFY(main->spot()->text.contains("VE9XYZ") && main->spot()->wpm > 0);
        QVERIFY(cat->tune(0, 14041000));                    // nobody there
        QTRY_VERIFY(!main->spot());
        QVERIFY(main->isVisible());
        for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("MAIN + SUB") >= 0) c->setCurrentText("MAIN + SUB");
        QVERIFY(cat->tune(1, 14044100));                    // near enough to be heard
        QTRY_VERIFY(sub->isVisible() && reads(sub, "VE9XYZ"));
        QVERIFY(!main->spot());
        for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("LSB") >= 0) c->setCurrentText("USB");
        QTRY_COMPARE(int(main->isVisible()) + int(sub->isVisible()), 1);        // one of them is not in CW now
        w.close();
    }
    void skimsDigitalModesWithoutTheList()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0", "--rate", "48000", "--digital"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        {
            QSettings s(dir.filePath("t.ini"), QSettings::IniFormat);
            s.setValue("skimmerCw", false);
            s.setValue("listen", 0);
            s.setValue("volumeLevel", 0);
            s.setValue("topButtons", QStringList{"list"});
        }
        {
            MainWindow w(dir.filePath("t.ini"));
            w.show();
            auto *panel = w.findChild<SkimmerPanel *>();
            QList<SkimmerSpot> heard;
            connect(panel, &SkimmerPanel::spotsChanged, &w, [&heard](const QList<SkimmerSpot> &l) { heard = l; });
            const auto list = [&w]() { return button(w, "List"); };
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
            QVERIFY(!panel->isVisible() && !list()->isVisible());
            button(w, "Skimmer")->click();
            QVERIFY(panel->isVisible() && list()->isVisible());
            panel->close();                             // the X on the panel
            QVERIFY(!panel->isVisible() && !list()->isChecked() && button(w, "Skimmer")->isChecked());
            const auto count = [&heard](SkimMode m) { return std::count_if(heard.begin(), heard.end(), [m](auto &s) { return s.mode == m && !s.call.isEmpty(); }); };
            QTRY_VERIFY_WITH_TIMEOUT(count(SkimMode::Ft8) == 6 && count(SkimMode::Rtty) == 2 && count(SkimMode::Psk31) == 2, 45000);
            QVERIFY(!panel->isVisible());
            list()->click();
            QVERIFY(panel->isVisible());
            auto *table = panel->findChild<QTableWidget *>();
            QVERIFY(table->rowCount() >= 10);            // filled at once
            // RTTY where the K4's DATA mode would have it: the second VFO is on its mark.
            for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("MAIN + SUB") >= 0) c->setCurrentText("MAIN + SUB");
            auto *sub = w.findChild<DecodedLine *>("decodedSUB");
            QTRY_VERIFY(sub->isVisible() && sub->spot() && sub->spot()->call == "AA5SH");
            for (auto *c : panel->findChildren<QCheckBox *>()) if (c->text() == "List only CQ") c->click();
            QTRY_COMPARE(table->rowCount(), int(std::count_if(heard.begin(), heard.end(), [](auto &s) { return s.cq; })));
            list()->click();
            w.close();
        }
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        QVERIFY(button(w, "Skimmer")->isChecked() && !w.findChild<SkimmerPanel *>()->isVisible());     // as it was left
        w.close();
    }
    void keepsAnEqualizerForEachKindOfMode()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        QSettings(dir.filePath("t.ini"), QSettings::IniFormat).setValue("volumeLevel", 0);
        EqSettings voice;
        {
            MainWindow w(dir.filePath("t.ini"));
            w.show();
            auto *cat = w.findChild<CatClient *>();
            auto *panel = w.findChild<EqualizerPanel *>();
            auto *graph = w.findChild<EqualizerGraph *>();
            auto *kind = w.findChild<QLabel *>("eqKind"), *told = w.findChild<QLabel *>("eqLevel");
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
            QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000, 10000);
            button(w, "Adjust")->click();
            QVERIFY(panel->isVisible());
            QTRY_VERIFY(told->text().contains("Audio is off"));
            for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("Audio off") >= 0) c->setCurrentText("MAIN");
            QTRY_VERIFY(graph->hasLevels() && told->text().contains("dB over the noise"));
            QCOMPARE(kind->text(), "for voice");
            QVERIFY(!button(w, "EQ")->isChecked());

            // Dragging the second handle up sets its gain and switches the equalizer on.
            const QPoint from = graph->handleAt(1).toPoint();
            QTest::mousePress(graph, Qt::LeftButton, {}, from);
            QTest::mouseMove(graph, from + QPoint(30, -100));
            QTest::mouseRelease(graph, Qt::LeftButton, {}, from + QPoint(30, -100));
            voice = panel->settings();
            QVERIFY(voice.on && voice.bands[1].gainDb > 3 && voice.bands[1].hz > 500 && button(w, "EQ")->isChecked());
            QVERIFY(QLineF(graph->handleAt(1), from + QPoint(30, -100)).length() < 4);
            const QPointF at = graph->handleAt(1);
            QWheelEvent e(at, graph->mapToGlobal(at), {}, {0, 120}, {}, {}, Qt::NoScrollPhase, false);
            QApplication::sendEvent(graph, &e);
            QVERIFY(panel->settings().bands[1].q > voice.bands[1].q);
            button(w, "SQL")->click();
            QTRY_VERIFY(told->text().contains("Squelch opens at 6 dB"));
            if (qEnvironmentVariableIsSet("GRAB_EQ")) {
                w.resize(1500, 850);
                emit panel->findChild<QMenu *>()->actions()[1]->triggered();
                QTest::qWait(1500);
                QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_EQ")));
                emit graph->changed(voice);
            }

            auto *release = w.findChild<DspPanel *>()->findChild<QSpinBox *>("releaseMs");
            release->setValue(350);
            button(w, "NB")->setChecked(true);
            // CW has its own, flat and without squelch so far.
            QVERIFY(cat->setMode(0, 3));
            QTRY_COMPARE(kind->text(), "for CW");
            QCOMPARE(release->value(), 500);
            QVERIFY(!button(w, "NB")->isChecked());
            QVERIFY(!button(w, "EQ")->isChecked() && !button(w, "SQL")->isChecked() && panel->settings() == EqSettings());
            QVERIFY(cat->setMode(0, 2));
            QTRY_COMPARE(kind->text(), "for voice");
            QCOMPARE(release->value(), 350);
            QVERIFY(button(w, "NB")->isChecked());
            QCOMPARE(panel->settings().bands[1].hz, voice.bands[1].hz);
            QVERIFY(button(w, "SQL")->isChecked());
            QTest::mouseDClick(graph, Qt::LeftButton, {}, graph->handleAt(1).toPoint());
            QCOMPARE(panel->settings().bands[1].gainDb, 0.);
            emit graph->changed(voice);
            panel->close();
            QVERIFY(!button(w, "Adjust")->isChecked());
            w.close();
        }
        MainWindow w(dir.filePath("t.ini"));                // kept between runs
        QVERIFY(w.findChild<EqualizerPanel *>()->settings() == voice && button(w, "SQL")->isChecked());
    }
    void showsTheAudioSpectrum()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        {
            QSettings s(dir.filePath("t.ini"), QSettings::IniFormat);
            s.setValue("volumeLevel", 0);
            s.setValue("notches", QStringList{"14075000:200", "14090000:100"});     // the second is not heard
        }
        {
            MainWindow w(dir.filePath("t.ini"));
            w.show();
            auto *cat = w.findChild<CatClient *>();
            auto *scope = w.findChild<AudioScope *>();
            auto *graph = w.findChild<AudioScopeGraph *>();
            auto *text = w.findChild<QLabel *>("audioScopeText");
            QVERIFY(scope && !scope->isVisible());
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
            QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000, 10000);
            button(w, "Audio spectrum")->click();
            QVERIFY(scope->isVisible());
            QTRY_VERIFY(text->text().contains("Audio is off"));
            for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("Audio off") >= 0) c->setCurrentText("MAIN");
            QTRY_VERIFY(graph->hasLevels());
            const auto pass = cat->state().passband(0);
            QVERIFY(pass && graph->filter());
            QCOMPARE(graph->filter()->first, double(pass->first));
            QCOMPARE(graph->filter()->second, double(pass->second));
            QCOMPARE(int(graph->marks().size()), 1);
            QCOMPARE(graph->marks()[0].lowHz, 900.);
            QCOMPARE(graph->marks()[0].highHz, 1100.);
            QVERIFY(text->text().startsWith("MAIN") && text->text().contains("Notch 1000 Hz"));
            if (qEnvironmentVariableIsSet("GRAB_SCOPE")) {
                w.resize(1300, 850);
                QTest::qWait(1500);
                QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_SCOPE")));
            }
            // The filter narrows, and its edges and the scale follow. In CW they lie around the pitch.
            QVERIFY(cat->setMode(0, 3));
            QTRY_VERIFY(cat->state().vfo[0].mode == 3 && graph->filter() && graph->filter()->second < 1500);
            QTRY_VERIFY(cat->state().passband(0) &&
                        std::abs(graph->filter()->first - cat->state().passband(0)->first - cat->state().cwPitchHz) < 1);
            button(w, "Peak")->setChecked(true);
            if (qEnvironmentVariableIsSet("GRAB_SCOPE")) {
                QTest::qWait(1500);
                QVERIFY(scope->grab().save(qEnvironmentVariable("GRAB_SCOPE") + "-cw.png"));
            }
            QVERIFY(cat->setMode(0, 4));                // no pitches in FM
            QTRY_VERIFY(!graph->filter() && graph->hasLevels() && text->text().contains("FM"));
            w.close();
        }
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        QVERIFY(button(w, "Audio spectrum")->isChecked() && w.findChild<AudioScope *>()->isVisible());
        w.findChild<AudioScope *>()->close();
        QVERIFY(!button(w, "Audio spectrum")->isChecked());
    }
    void drawsTwoHoursOfHistory()
    {
        using Kind = ConnectionHistory::Kind;
        ConnectionHistory h;
        std::minstd_rand random(1);
        const auto some = [&](double to) { return to * double(random()) / double(std::minstd_rand::max()); };
        const qint64 now = QDateTime::currentMSecsSinceEpoch(), start = now - 7100000;
        h.add({start, Kind::Connected});
        h.add({start + 500, Kind::CatConnected});
        for (int i = 1; i < 7100; ++i) {
            const qint64 at = start + i * 1000;
            if (i == 3000) h.add({at, Kind::Lost});
            if (i == 3100) h.add({at, Kind::Reconnected});
            const bool on = i < 3000 || i >= 3100, busy = i > 5000 && i < 5400, sends = i % 900 < 30;
            ConnectionHistory::Sample s;
            s.utcMs = at;
            s.streaming = on;
            s.cat = true;
            s.pingMs = float(8 + some(6) + (i % 1777 < 3 ? 180 : 0));
            s.jitterMs = float(1 + some(3) + (i % 1777 < 12 ? 30 : 0));
            if (on && !sends) {
                s.frames = 47;
                s.frameNs = quint64(47 * (200000 + some(50000) + (busy ? 900000 : 0)));
                s.longestNs = quint64(400000 + some(300000) + (busy ? 6000000 : 0));
                s.lost = i % 1777 == 2 ? 12 : 0;
            }
            s.underruns = busy && i % 60 == 0;
            s.pauses = i % 900 == 1;
            h.add(s);
        }
        HistoryView view(h);
        view.setStyleSheet("QWidget { background: #101823; color: #b2c1d4 }");
        view.resize(664, 540);
        view.show();
        auto *graph = view.findChild<HistoryGraph *>();
        for (const int minutes : {120, 30, 5}) {
            view.setMinutes(minutes);
            QCOMPARE(graph->toMs() - graph->fromMs(), minutes * 60000);
            QVERIFY(graph->toMs() > now && graph->fromMs() <= now);
            if (minutes == 120) QCOMPARE(view.findChild<QLabel *>("historyDry")->text(), "6 / 8");
            QTest::mouseMove(graph, QPoint(graph->width() * 71 / 100, 60));
            QTest::qWait(20);
            const auto image = view.grab();
            if (qEnvironmentVariableIsSet("GRAB_HISTORY"))
                QVERIFY(image.save(qEnvironmentVariable("GRAB_HISTORY") + QString::number(minutes) + ".png"));
        }
    }
    void recordsTheConnection()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        // A network between the two that can be cut.
        QTcpServer network;
        QList<QPointer<QTcpSocket>> links;
        QVERIFY(network.listen(QHostAddress::LocalHost));
        connect(&network, &QTcpServer::newConnection, &network, [&] {
            QTcpSocket *app = network.nextPendingConnection(), *radio = new QTcpSocket(app);
            links << app;
            radio->connectToHost(QHostAddress::LocalHost, ports[1].toUShort());
            connect(app, &QTcpSocket::readyRead, radio, [=] { radio->write(app->readAll()); });
            connect(radio, &QTcpSocket::readyRead, app, [=] { if (app->isOpen()) app->write(radio->readAll()); });
            connect(radio, &QTcpSocket::disconnected, app, &QTcpSocket::disconnectFromHost);
            connect(app, &QTcpSocket::disconnected, radio, &QTcpSocket::abort);
        });
        QTemporaryDir dir;
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        auto *panel = w.findChild<QDialog *>("diagnostics");
        const auto names = [&] {
            QStringList all;
            auto *list = panel->findChild<QTreeWidget *>("historyEvents");
            for (int i = 0; i < list->topLevelItemCount(); ++i) all.prepend(list->topLevelItem(i)->text(1));
            return all;
        };
        // The window is closed while all of this happens.
        w.connectTo("127.0.0.1", network.serverPort(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(button(w, "Record")->isEnabled() && w.findChild<PanadapterWidget *>("MAIN")->isLive(), 10000);
        QTRY_VERIFY(w.findChild<CatClient *>()->isOnline());
        QTest::qWait(3200);
        for (const auto &l : links) if (l) l->abort();
        links.clear();
        QTRY_VERIFY_WITH_TIMEOUT(!links.isEmpty(), 10000);
        QTest::qWait(2500);
        w.findChild<QAction *>("showDiagnostics")->trigger();
        panel->findChild<QTabWidget *>("diagnosticTabs")->setCurrentIndex(1);
        const QStringList events = names();
        QCOMPARE(events.count("Connected"), 1);
        QCOMPARE(events.count("CAT connected"), 1);
        QVERIFY2(events.indexOf("Connection lost") > 0 && events.last() == "Reconnected", qPrintable(events.join(", ")));
        QCOMPARE(events.size(), 4);
        const auto figure = [&](const char *id) { return panel->findChild<QLabel *>(id)->text(); };
        QVERIFY2(figure("historyPing").endsWith(" ms") && !figure("historyPing").contains("—"), qPrintable(figure("historyPing")));
        QVERIFY(!figure("historyWork").contains("—"));
        QCOMPARE(figure("historyLost"), "0");
        QCOMPARE(figure("historyDrops"), "I/Q 1 · CAT 0");
        auto *view = panel->findChild<HistoryView *>();
        const auto table = view->csv();
        QVERIFY(table.count('\n') > 8 && table.contains(",connection lost") && table.contains(",reconnected"));
        QVERIFY(!table.contains("127.0.0.1"));
        for (const int minutes : {30, 120, 5}) {
            panel->findChild<QPushButton *>(QStringLiteral("history%1").arg(minutes))->click();
            QCOMPARE(view->minutes(), minutes);
            QCOMPARE(names().size(), 4);
        }
        if (qEnvironmentVariableIsSet("GRAB_HISTORY")) QVERIFY(panel->grab().save(qEnvironmentVariable("GRAB_HISTORY")));
        panel->close();
        button(w, "Disconnect")->click();
        w.findChild<QAction *>("showDiagnostics")->trigger();
        QTRY_COMPARE(names().last(), "Disconnected");
        QCOMPARE(names().size(), 5);                    // CAT was ended, not lost
        panel->findChild<QPushButton *>("history30")->click();
        MainWindow again(dir.filePath("t.ini"));
        QCOMPARE(again.findChild<HistoryView *>()->minutes(), 30);
        sim.kill();
        sim.waitForFinished();
    }
    void followsRadioBandChanges()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        QSettings(dir.filePath("radio.ini"), QSettings::IniFormat).setValue("receiveFilters/SSB/1",
            QVariantMap{{"name", "Focus"}, {"width", 1850}, {"pitch", 1270}});
        MainWindow w(dir.filePath("radio.ini"));
        w.show();
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        auto *main = w.findChildren<VfoPanel *>().first();
        QTRY_COMPARE_WITH_TIMEOUT(main->shownHz(), 14074000, 10000);
        QComboBox *mode = nullptr, *width = nullptr;
        for (auto *c : w.findChildren<QComboBox *>()) {
            if (c->findText("LSB") >= 0) mode = c;
            if (c->toolTip().startsWith("Filter width")) width = c;
        }
        QSpinBox *shift = nullptr;
        for (auto *s : w.findChildren<QSpinBox *>()) if (s->prefix() == "Shift ") shift = s;
        QVERIFY(mode && width && shift && button(w, "Sync K4")->isChecked());

        // Another client stands in for the radio's front panel. Our subscription
        // must not change that connection's AI mode.
        QTcpSocket peer;
        peer.connectToHost("127.0.0.1", ports[2].toInt());
        QVERIFY(peer.waitForConnected(3000));
        peer.write("AI;FA00007030000;MD3;BW0035;IS0065;");
        QTRY_VERIFY(main->shownHz() == 7030000 && button(w, "40")->isChecked()
                    && mode->currentText() == "CW" && width->currentData().toInt() == 350 && shift->value() == 650);
        QTRY_VERIFY(peer.bytesAvailable() >= 4);
        QCOMPARE(peer.readAll(), QByteArray("AI0;"));
        peer.write("FA00014250000;MD2;BW0240;IS0140;");
        QTRY_VERIFY(main->shownHz() == 14250000 && button(w, "20")->isChecked()
                    && mode->currentText() == "USB" && width->currentData().toInt() == 2400 && shift->value() == 1400);
        auto *preset = w.findChild<QAction *>("receiveFilter1");
        QVERIFY(preset);
        preset->trigger();
        QTest::qWait(1300); // let the optimistic overlay expire
        peer.write("BW;IS;");
        QTRY_VERIFY(peer.bytesAvailable() >= 14);
        QCOMPARE(peer.readAll(), QByteArray("BW0185;IS0127;"));
        button(w, "Sync K4")->click();
        w.findChild<QAction *>("receiveFilter0")->trigger();
        QCOMPARE(width->currentData().toInt(), 2700);
        peer.write("BW;IS;");
        QTRY_VERIFY(peer.bytesAvailable() >= 14);
        QCOMPARE(peer.readAll(), QByteArray("BW0185;IS0127;"));
        sim.kill();
        sim.waitForFinished();
    }

    void browserDetectsInterruptedAudio()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("interrupted.wav");
        QFile audio(path);
        QVERIFY(audio.open(QIODevice::WriteOnly));
        audio.write(AudioRecorder::header(0));
        audio.write(QByteArray(192000, 'x'));
        audio.close();
        RecordingBrowser browser(nullptr);
        browser.browse(dir.path(), {});
        auto *recover = button(browser, "Save recovered copy…");
        QVERIFY(recover);
        QTRY_VERIFY(recover->isVisible());
        QVERIFY(button(browser, "Recover and play"));
        browser.writing(path, true);
        QTRY_VERIFY(!recover->isVisible());
        browser.writing(path, false);
        QTRY_VERIFY(recover->isVisible());
        QCOMPARE(QDir(dir.path()).entryList({"*.wav"}).size(), 1);
    }

    void recordingBrowser()
    {
        QTemporaryDir dir;
        const auto ini = dir.filePath("test.ini");
        QSettings(ini, QSettings::IniFormat).setValue("recordingFolder", dir.path());
        QSettings(ini, QSettings::IniFormat).setValue("receiveFilters/SSB/1",
            QVariantMap{{"name", "Playback"}, {"width", 1950}, {"pitch", 1450}});
        MainWindow w(ini);
        w.show();
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        auto *record = button(w, "Record");
        auto *pan = w.findChild<PanadapterWidget *>("MAIN");
        auto *cat = w.findChild<CatClient *>();
        QTRY_VERIFY_WITH_TIMEOUT(pan->isLive() && cat->isOnline(), 10000);
        QVERIFY(cat->setSplit(true) && cat->setXit(true) && cat->setOffset(1, 100));
        QTRY_VERIFY(!cat->awaitingConfirmation() && cat->state().txHz() == 14030100);
        record->click();
        QTRY_VERIFY(record->isChecked() && record->text() != "Record");
        QTest::qWait(2600);
        record->click();
        QTRY_COMPARE(record->text(), "Record");
        const auto files = QDir(dir.path()).entryList({"*.k4iq"});
        QCOMPARE(files.size(), 1);
        const auto path = dir.filePath(files.first());
        const auto size = QFileInfo(path).size();
        QVERIFY(QFile(dir.filePath("Audio.wav")).open(QIODevice::WriteOnly));
        button(w, "Play…")->click();
        auto *browser = w.findChild<RecordingBrowser *>();
        QVERIFY(browser && browser->isVisible());
        const auto tables = browser->findChildren<QTreeWidget *>();
        QCOMPARE(tables.size(), 2);
        auto *search = browser->findChild<QLineEdit *>();
        QTRY_COMPARE(tables.first()->topLevelItemCount(), 2);
        search->setText(".k4iq");
        QVERIFY(tables.first()->currentItem());
        QCOMPARE(tables.first()->currentItem()->text(0), files.first());
        button(*browser, "Play recording")->click();
        auto *bookmark = button(w, "Bookmark");
        QTRY_VERIFY(bookmark->isVisible() && bookmark->isEnabled());
        QTest::qWait(700);
        button(w, "Pause")->click();
        QTRY_VERIFY(button(w, "Play"));
        QVERIFY(!cat->isOnline());
        QVERIFY(button(w, "Split")->isChecked() && button(w, "XIT")->isChecked());
        QCOMPARE(pan->transmitHz(), 14030100);
        w.findChild<QAction *>("receiveFilter1")->trigger();
        QCOMPARE(w.findChild<QComboBox *>("receiveWidth")->currentData().toInt(), 1950);
        QCOMPARE(w.findChild<QSpinBox *>("receiveShift")->value(), 1450);
        QVERIFY(!button(w, "As recorded")->isChecked());
        emit pan->tuneRequested(14085000);
        QCOMPARE(pan->transmitHz(), 0);
        button(w, "As recorded")->click();
        QCOMPARE(pan->transmitHz(), 14030100);
        QCOMPARE(w.findChild<QComboBox *>("receiveWidth")->currentData().toInt(), 2700);
        auto name = [](const QString &text) {
            QTimer::singleShot(0, [text] {
                auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                dialog->setTextValue(text);
                dialog->accept();
            });
        };
        name("CQ test");
        bookmark->click();
        button(w, "Play…")->click();
        QTRY_COMPARE(tables.last()->topLevelItemCount(), 1);
        QCOMPARE(tables.last()->currentItem()->text(1), "CQ test");
        name("DX opening");
        button(*browser, "Rename…")->click();
        QTRY_COMPARE(tables.last()->topLevelItemCount(), 1);
        search->setText("dx opening");
        QVERIFY(tables.first()->currentItem() && tables.last()->currentItem());
        QCOMPARE(tables.first()->currentItem()->text(0), files.first());
        QCOMPARE(tables.last()->currentItem()->text(1), "DX opening");
        if (qEnvironmentVariableIsSet("GRAB_RECORDINGS"))
            QVERIFY(browser->grab().save(qEnvironmentVariable("GRAB_RECORDINGS")));
        QSignalSpy jump(browser, &RecordingBrowser::playRequested);
        button(*browser, "Play from here")->click();
        QCOMPARE(jump.size(), 1);
        QVERIFY(jump.first()[1].toInt() >= 400);
        QTRY_VERIFY(button(w, "Pause"));
        button(w, "Play…")->click();
        QTRY_COMPARE(tables.last()->topLevelItemCount(), 1);
        QTimer::singleShot(0, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            box->button(QMessageBox::Yes)->click();
        });
        button(*browser, "Remove")->click();
        QTRY_COMPARE(tables.first()->topLevelItemCount(), 2);
        QCOMPARE(tables.last()->topLevelItemCount(), 0);
        QCOMPARE(QFileInfo(path).size(), size);
        search->setText("unmatched");
        QVERIFY(!button(*browser, "Play recording")->isEnabled());
        search->clear();
        auto *kind = browser->findChild<QComboBox *>();
        kind->setCurrentText("WAV");
        QVERIFY(button(*browser, "Open in system player")->isEnabled());
        kind->setCurrentText("Bookmarked");
        QVERIFY(!tables.first()->currentItem());
        kind->setCurrentIndex(0);
        button(w, "Back to live")->click();
        QVERIFY(QFile::resize(path, size / 2));
        browser->refresh();
        search->setText(".k4iq");
        QTRY_VERIFY(button(*browser, "Save recovered copy…")->isVisible());
        QVERIFY(tables.first()->currentItem()->text(2).contains("Recovered"));
        sim.kill();
        sim.waitForFinished();
    }

    void releaseChecks()
    {
        using namespace ReleaseInfo;
        const auto latest = stableVersion(R"({"tag_name":"v0.22.10","draft":false,"prerelease":false})");
        QCOMPARE(latest, QVersionNumber(0, 22, 10));
        QVERIFY(latest > QVersionNumber(0, 22, 9));
        QVERIFY(stableVersion(R"({"tag_name":"v1.0.0","draft":true,"prerelease":false})").isNull());
        QVERIFY(stableVersion(R"({"tag_name":"v1.0.0","draft":false,"prerelease":true})").isNull());
        QVERIFY(stableVersion(R"({"tag_name":"v1.0.0-rc1","draft":false,"prerelease":false})").isNull());
        QVERIFY(stableVersion("invalid").isNull());
        QVERIFY(due(0, 100000));
        QVERIFY(!due(100000, 186399));
        QVERIFY(due(100000, 186400));
        QVERIFY(due(100000, 99999));
    }

    void displayPreferences()
    {
        QTemporaryDir dir;
        const auto ini = dir.filePath("test.ini");
        auto action = [](MainWindow &w, const QString &text) -> QAction * {
            for (auto *a : w.findChildren<QAction *>()) if (a->text() == text) return a;
            return nullptr;
        };
        for (bool first : {true, false}) {
            MainWindow w(ini);
            auto *ratio = action(w, "70% spectrum / 30% waterfall");
            auto *side = action(w, "MAIN and SUB side by side");
            auto *automatic = action(w, "Check for Updates Automatically");
            QVERIFY(ratio && side && automatic);
            QVERIFY(!automatic->isChecked());
            QCOMPARE(ratio->isChecked(), !first);
            QCOMPARE(side->isChecked(), !first);
            if (first) {
                ratio->trigger();
                side->trigger();
            }
            auto *split = qobject_cast<QSplitter *>(w.findChild<PanadapterWidget *>()->parentWidget());
            QVERIFY(split);
            QCOMPARE(split->orientation(), Qt::Horizontal);
        }
    }

    void showsDiagnostics()
    {
        QTemporaryDir dir;
        const QString ini = dir.filePath("private-settings.ini");
        QSettings(ini, QSettings::IniFormat).setValue("recordingFolder", dir.path());
        MainWindow w(ini);
        w.show();
        auto *action = w.findChild<QAction *>("showDiagnostics");
        QVERIFY(action);
        action->trigger();
        auto *panel = w.findChild<QDialog *>("diagnostics");
        QVERIFY(panel && panel->isVisible() && !panel->isModal());
        auto *source = panel->findChild<QLabel *>("diagnosticSource");
        auto *rate = panel->findChild<QLabel *>("iqThroughput");
        auto *time = panel->findChild<QLabel *>("dspFrameTime");
        QVERIFY(source && rate && time);
        QCOMPARE(source->text(), "Disconnected");
        QCOMPARE(rate->text(), "—");
        if (qEnvironmentVariableIsSet("GRAB_DIAGNOSTICS"))
            QVERIFY(panel->grab().save(qEnvironmentVariable("GRAB_DIAGNOSTICS") + "-idle.png"));

        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_COMPARE_WITH_TIMEOUT(source->text(), "Live I/Q", 10000);
        QTRY_VERIFY(rate->text().section(' ', 0, 0).toDouble() > 0);
        QTRY_VERIFY(time->text().section(' ', 0, 0).toDouble() > 0);
        auto *timing = panel->findChild<QLabel *>("catTiming");
        QVERIFY(timing);
        QTRY_VERIFY(timing->text().contains(" ms / ") && timing->text().endsWith(" ms"));
        auto *record = button(w, "Record");
        record->click();
        QTest::qWait(2300);
        if (qEnvironmentVariableIsSet("GRAB_WATERFALL"))
            QVERIFY(w.findChild<PanadapterWidget *>()->snapshot().save(qEnvironmentVariable("GRAB_WATERFALL")));
        if (qEnvironmentVariableIsSet("GRAB_DIAGNOSTICS"))
            QVERIFY(panel->grab().save(qEnvironmentVariable("GRAB_DIAGNOSTICS") + "-live.png"));
        if (QGuiApplication::platformName() == "offscreen") {
            button(*panel, "Copy report")->click();
            const auto report = QApplication::clipboard()->text();
            QVERIFY(report.contains("Operating system\t"));
            QVERIFY(report.contains("I/Q throughput\t") && report.contains("Recording\tI/Q"));
            QVERIFY(report.contains("CAT ping / jitter\t") && report.contains(" ms / "));
            QVERIFY(!report.contains("127.0.0.1") && !report.contains(dir.path()) && !report.contains("password"));
        }
        panel->close();
        QVERIFY(!panel->isVisible());
        button(w, "Disconnect")->click();
        QTRY_VERIFY(!w.findChild<CatClient *>()->isOnline());
        QTRY_COMPARE(record->text(), "Record");
        action->trigger();
        QTRY_COMPARE(source->text(), "Disconnected");
        QCOMPARE(rate->text(), "—");
        QTRY_COMPARE(timing->text(), "Offline");
        QCOMPARE(w.findChildren<QDialog *>("diagnostics").size(), 1);
        sim.kill();
        sim.waitForFinished();
    }

    void failureFinalizesBothRecordings()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        const auto ini = dir.filePath("test.ini");
        {
            QSettings s(ini, QSettings::IniFormat);
            s.setValue("recordingFolder", dir.path());
            s.setValue("listen", 0);
            s.setValue("volumeLevel", 0);
        }
        MainWindow w(ini);
        w.show();
        const auto connectRadio = [&](const QString &password) {
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), password);
        };
        connectRadio("test");
        QTRY_VERIFY_WITH_TIMEOUT(w.findChild<PanadapterWidget *>("MAIN")->isLive(), 10000);
        auto *iq = button(w, "Record"), *audio = button(w, "Record audio");
        iq->click();
        audio->click();
        QTRY_VERIFY(iq->text().startsWith("●") && audio->text().startsWith("●"));
        bool warned = false;
        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, &w, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warned = box->text().contains("password");
                box->accept();
            }
        });
        dismiss.start(10);
        connectRadio("");          // terminal I/Q failure, no manual Disconnect
        QTRY_VERIFY(warned);
        QTRY_VERIFY(iq->text() == "Record" && audio->text() == "Record audio");
        QVERIFY(!iq->isChecked() && !audio->isChecked());
        QVERIFY(iq->isEnabled() && audio->isEnabled());
        sim.kill();
        sim.waitForFinished();
    }

    void sendsMessagesOnlyWhenAllowed()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        {
            QSettings s(dir.filePath("m.ini"), QSettings::IniFormat);
            for (const char *mode : {"skimmerCw", "skimmerRtty", "skimmerPsk", "skimmerFt8", "skimmerList"}) s.setValue(mode, false);
            s.setValue("messagesShown", true);
            s.setValue("messages/text1", "CQ TEST {CALL} {CALL} {CALL} {CALL}");
            s.setValue("messages/text2", "TU {MYCAL}");
        }
        MainWindow w(dir.filePath("m.ini"));
        w.show();
        w.activateWindow();
        auto *cat = w.findChild<CatClient *>();
        auto *allow = w.findChild<QCheckBox *>("allowTransmit");
        auto *stop = w.findChild<QPushButton *>("stopSending"), *voice = w.findChild<QPushButton *>("voice1"), *text = w.findChild<QPushButton *>("text1");
        auto *call = w.findChild<QLineEdit *>("messageCall");
        QVERIFY(!allow->isEnabled() && !stop->isEnabled());
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].mode == 2, 10000);
        QVERIFY(voice->isVisible() && !text->isVisible() && stop->isEnabled());
        QVERIFY(!allow->isChecked() && !voice->isEnabled());
        allow->click();
        QVERIFY(voice->isEnabled());
        voice->click();
        QVERIFY(cat->sending() && !voice->isEnabled());
        QTRY_VERIFY(cat->state().transmitting);
        stop->click();
        QTRY_VERIFY(!cat->state().transmitting);

        QTRY_VERIFY(!cat->sending());
        QVERIFY(cat->setMode(0, 3) && cat->tune(0, 14023000));
        QTRY_VERIFY(text->isVisible() && !voice->isVisible() && cat->state().vfo[0].hz == 14023000);
        auto *keys = w.findChild<QLineEdit *>("cwKeyboard");
        auto *live = w.findChild<QCheckBox *>("cwLive");
        QVERIFY(keys && live && keys->isEnabled() && !live->isChecked());
        allow->click();
        QVERIFY(!keys->isEnabled() && !live->isEnabled());
        allow->click();
        keys->setFocus();
        QTest::keyClicks(keys, "cq;");
        QTest::keyClick(keys, Qt::Key_Return);
        QVERIFY(!cat->sending());
        QTest::keyClick(keys, Qt::Key_Backspace);
        QVERIFY(!cat->sending());
        QTest::keyClick(keys, Qt::Key_Return);
        QVERIFY(cat->sending() && keys->text().isEmpty());
        QTRY_VERIFY(cat->state().transmitting);
        stop->click();
        QTRY_VERIFY(!cat->sending());
        keys->setText("draft");
        live->click();
        QVERIFY(keys->isReadOnly() && keys->text().isEmpty() && !cat->sending());
        QTest::keyClick(keys, Qt::Key_V, Qt::ControlModifier);
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_C, Qt::NoModifier, "c", true);
        QApplication::sendEvent(keys, &repeat);
        QVERIFY(!cat->sending());
        QTest::keyClicks(keys, "cq");
        QVERIFY(cat->typingCw());
        QTRY_VERIFY(cat->state().transmitting);
        QTest::keyClicks(keys, " de");
        QCOMPARE(keys->text(), QString("CQ DE"));
        QVERIFY(QTest::qWaitForWindowActive(&w));
        QTest::keyClick(keys, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(!cat->state().transmitting, 1000);
        QTRY_VERIFY(!cat->sending());
        QVERIFY(!live->isChecked());
        QCOMPARE(keys->text(), QString("draft"));
        QVERIFY(!text->isEnabled());                    // to whom?
        QVERIFY(!w.findChild<QPushButton *>("text2")->isEnabled());     // no such name
        call->setText("w1aw");
        QVERIFY(text->isEnabled());
        button(w, "Edit")->click();
        QVERIFY(!text->isVisible());
        button(w, "Edit")->click();
        if (qEnvironmentVariableIsSet("GRAB_MESSAGES")) {
            w.resize(1500, 850);
            QTest::qWait(300);
            QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_MESSAGES")));
        }
        text->click();
        QTRY_VERIFY(cat->state().transmitting);
        QVERIFY(QTest::qWaitForWindowActive(&w));
        QTest::keyClick(&w, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(!cat->state().transmitting, 1000);     // on its own it takes longer
        QTRY_VERIFY(!cat->sending());

        QVERIFY(cat->tune(0, 14025000));                // another station
        QTRY_VERIFY(call->text().isEmpty());
        call->setText("W1AW");
        text->click();
        QTRY_VERIFY(cat->state().transmitting);
        w.findChild<QDockWidget *>("messages")->close();
        QTRY_VERIFY_WITH_TIMEOUT(!cat->state().transmitting, 1000);
        button(w, "Messages")->click();
        QVERIFY(!allow->isChecked());                   // asked again
        w.close();
    }
    void combinesBothAntennas()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--diversity", "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        QSettings(dir.filePath("d.ini"), QSettings::IniFormat).setValue("volumeLevel", 0);
        MainWindow w(dir.filePath("d.ini"));
        w.show();
        auto *cat = w.findChild<CatClient *>();
        const auto says = [&w](const QString &text) {
            for (auto *l : w.findChildren<QLabel *>()) if (l->text().contains(text)) return true;
            return false;
        };
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000, 10000);
        auto *null = button(w, "Null");
        QVERIFY(!null->isVisible());
        QComboBox *listen = nullptr;
        for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("Diversity") >= 0) listen = c;
        QVERIFY(listen);
        listen->setCurrentText("Diversity");
        QVERIFY(null->isVisible());
        QComboBox *mode = nullptr;
        for (auto *c : w.findChildren<QComboBox *>())
            if (c->findText("USB") >= 0 && c->findText("CW") >= 0) mode = c;
        QVERIFY(mode);
        QVERIFY(cat->setMode(1, 3));
        QTRY_VERIFY(!cat->awaitingConfirmation() && cat->state().vfo[1].mode == 3);
        w.findChildren<VfoPanel *>().at(1)->activated();
        QCOMPARE(mode->currentText(), QString("USB"));
        listen->setCurrentText("MAIN + SUB");
        QCOMPARE(mode->currentText(), QString("CW"));
        listen->setCurrentText("Diversity");
        QCOMPARE(mode->currentText(), QString("USB"));
        mode->setCurrentText("LSB");
        QTRY_COMPARE(cat->state().vfo[0].mode, 1);
        QCOMPARE(cat->state().vfo[1].mode, 3);
        mode->setCurrentText("USB");
        QTRY_COMPARE(cat->state().vfo[0].mode, 2);
        QVERIFY(cat->setMode(1, 2));
        QTRY_VERIFY_WITH_TIMEOUT(says("Diversity: MAIN") || says("No audio output") || says("Cannot open"), 8000);
        if (!says("Diversity")) QSKIP("No sound output here; dsp_test covers the combining");
        null->click();
        QTRY_VERIFY_WITH_TIMEOUT(says("Diversity: null"), 5000);
        QVERIFY(cat->tune(0, 14076000));                // where it would no longer fit
        QTRY_VERIFY(!null->isChecked());
        QTRY_VERIFY_WITH_TIMEOUT(says("Diversity: MAIN"), 5000);
        QVERIFY(cat->showSub(false));
        QTRY_VERIFY_WITH_TIMEOUT(says("turn on SUB"), 5000);
        listen->setCurrentText("MAIN");
        QVERIFY(!null->isVisible());
        w.close();
    }
    void replaysWithoutLeavingTheRadio()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        QSettings(dir.filePath("t.ini"), QSettings::IniFormat).setValue("recordingFolder", dir.path());
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        auto *cat = w.findChild<CatClient *>();
        auto &pan = *w.findChild<PanadapterWidget *>("MAIN");
        VfoPanel &a = *w.findChildren<VfoPanel *>()[0];
        auto *replay = button(w, "Replay"), *live = button(w, "Back to live"), *save = button(w, "Save");
        replay->click();                                // nothing yet
        QVERIFY(!live->isVisible());
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && a.shownHz() == 14074000 && pan.isLive(), 10000);
        QTest::qWait(3500);
        QVERIFY(cat->tune(0, 14060000));                // it moves on
        QTRY_COMPARE(a.shownHz(), 14060000);
        QTest::qWait(1500);

        replay->click();
        QVERIFY(live->isVisible() && save->isVisible());
        QTRY_COMPARE(a.shownHz(), 14074000);            // as it was then
        QVERIFY(cat->isOnline() && cat->state().vfo[0].hz == 14060000);     // the radio itself is where it was left
        QVERIFY(button(w, "Disconnect"));
        if (qEnvironmentVariableIsSet("GRAB_REPLAY")) {
            w.resize(1500, 850);
            QTest::qWait(700);
            QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_REPLAY")));
        }
        emit pan.tuneRequested(14090000);               // another station, in the replay only
        QCOMPARE(a.shownHz(), 14090000);
        save->click();
        QTRY_COMPARE(QDir(dir.path()).entryList({"*replay.k4iq"}).size(), 1);
        replay->click();                                // back to its start
        QVERIFY(live->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!live->isVisible(), 12000);        // over: live again by itself
        QCOMPARE(a.shownHz(), 14060000);
        QTRY_VERIFY(pan.isLive());
        QVERIFY(button(w, "Disconnect") && cat->state().vfo[0].hz == 14060000);

        // Answering a call brings back the present at once.
        QTest::qWait(1500);
        replay->click();
        QTRY_VERIFY(live->isVisible());
        QTcpSocket radio;
        radio.connectToHost("127.0.0.1", quint16(ports[2].toInt()));
        QVERIFY(radio.waitForConnected(3000));
        radio.write("TQ1;");
        QTRY_VERIFY(!live->isVisible() && cat->state().transmitting);
        radio.write("TQ0;");
        QTRY_VERIFY(!cat->state().transmitting);

        // A recording opened during a replay does disconnect.
        replay->click();
        QTRY_VERIFY(live->isVisible());
        w.playFile(dir.filePath(QDir(dir.path()).entryList({"*replay.k4iq"})[0]));
        QVERIFY(!save->isVisible());
        QTRY_VERIFY(button(w, "Connect") && !cat->isOnline());
        QTRY_COMPARE(a.shownHz(), 14074000);
        live->click();
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && a.shownHz() == 14060000 && pan.isLive(), 10000);
        w.close();
    }
    void comesBackToMemories()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        const QString ini = dir.filePath("t.ini");
        {
            MainWindow w(ini);
            w.show();
            auto *cat = w.findChild<CatClient *>();
            auto *panel = w.findChild<MemoryPanel *>();
            auto *table = w.findChild<QTableWidget *>("memoryTable");
            button(w, "Memories")->click();
            QVERIFY(panel->isVisible() && !button(*panel, "Recall")->isEnabled());
            button(*panel, "Store")->click();               // no radio yet
            QCOMPARE(table->rowCount(), 0);
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
            QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000 && cat->state().vfo[0].bandwidthHz, 10000);
            const auto at = [&](qint64 hz, int mode, int width) {
                const VfoState &v = cat->state().vfo[0];
                return v.hz == hz && v.mode == mode && v.bandwidthHz == width;
            };
            QVERIFY(cat->tune(0, 14044000) && cat->setMode(0, 3) && cat->setFilter(0, 250, 550));
            QTRY_VERIFY(at(14044000, 3, 250));
            QTest::qWait(1200);                             // confirmed by the radio, not just asked for
            QVERIFY(at(14044000, 3, 250) && cat->state().vfo[0].pitchHz == 550);
            button(*panel, "Store")->click();
            QCOMPARE(table->rowCount(), 1);
            auto *edit = table->findChild<QLineEdit *>();   // ready to be named
            QVERIFY(edit);
            QTest::keyClicks(edit, "CW net");
            QTest::keyClick(edit, Qt::Key_Return);
            QTRY_COMPARE(panel->memories()[0].name, "CW net");

            QVERIFY(cat->tune(0, 7204970) && cat->setMode(0, 1));
            QTRY_VERIFY(cat->state().vfo[0].hz == 7204970 && cat->state().vfo[0].mode == 1);
            QTest::qWait(1200);
            const int width = cat->state().vfo[0].bandwidthHz;
            button(*panel, "Store")->click();
            QCOMPARE(table->rowCount(), 2);                 // in order of frequency
            QVERIFY(panel->memories()[0].hz == 7204970 && panel->memories()[1].name == "CW net");
            QTest::keyClick(table->findChild<QLineEdit *>(), Qt::Key_Escape);
            button(*panel, "Store")->click();               // the same once more
            QCOMPARE(table->rowCount(), 2);

            emit table->cellDoubleClicked(1, 1);            // back, across bands
            QTRY_VERIFY(at(14044000, 3, 250));
            QTest::qWait(1200);
            QVERIFY(at(14044000, 3, 250) && cat->state().vfo[0].pitchHz == 550 && !cat->state().transmitting);
            QCOMPARE(cat->state().vfo[1].hz, 14030000);     // the other VFO is left alone
            if (qEnvironmentVariableIsSet("GRAB_MEMORIES")) {
                w.resize(1500, 850);
                QTest::qWait(300);
                QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_MEMORIES")));
            }
            table->setCurrentCell(0, 0);
            button(*panel, "Recall")->click();
            QTRY_VERIFY(at(7204970, 1, width));

            table->setCurrentCell(1, 0);
            button(*panel, "Remove")->click();
            QCOMPARE(table->rowCount(), 1);
            button(*panel, "Undo")->click();
            QVERIFY(table->rowCount() == 2 && panel->memories()[1].name == "CW net" && !button(*panel, "Undo")->isVisible());
            table->setCurrentCell(0, 0);
            button(*panel, "Remove")->click();
        }                                                   // not closed properly: they are saved already
        MainWindow again(ini);
        const auto &kept = again.findChild<MemoryPanel *>()->memories();
        QCOMPARE(kept.size(), 1);
        QVERIFY((kept[0] == Memory{14044000, 3, 250, 550, "CW net"}));
    }
    void setsThePreampAntennaAndPower()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        QSettings(dir.filePath("t.ini"), QSettings::IniFormat).setValue("volumeLevel", 0);
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        w.resize(1100, 800);
        using S = VfoPanel::Setting;
        const auto vfos = w.findChildren<VfoPanel *>();
        VfoPanel &a = *vfos[0], &b = *vfos[1];
        QVERIFY(a.settings().isEmpty());
        auto *cat = w.findChild<CatClient *>();
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && a.settings().size() == 6 && b.settings().size() == 4, 10000);
        const RadioState &s = cat->state();
        QVERIFY(s.frontEnd[0].preamp == 0 && s.frontEnd[0].agc == 1 && s.frontEnd[1].agc == 2 && s.frontEnd[1].antenna == 4 && s.watts() == 50);
        // Clicks the button and picks from its menu.
        const auto choose = [&](VfoPanel &v, S what, const QString &text) {
            v.grab();
            const QRectF r = v.settingRect(what);
            if (r.isEmpty()) return false;
            bool found = false;
            QTimer::singleShot(100, &w, [&] {
                auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!m) return;
                for (QAction *a : m->actions()) if (a->text() == text) { found = true; a->trigger(); }
                m->close();
            });
            QTest::mouseClick(&v, Qt::LeftButton, {}, r.center().toPoint());
            return found;
        };
        QVERIFY(choose(a, S::Preamp, "18 dB") && choose(b, S::Attenuator, "12 dB") && choose(a, S::Agc, "Off"));
        QVERIFY(choose(a, S::RxAntenna, "ANT2") && choose(a, S::TxAntenna, "ANT3") && choose(a, S::Power, "5 W"));
        QTRY_VERIFY(s.frontEnd[0].preamp == 2 && s.frontEnd[1].attenuator == 12 && s.frontEnd[0].agc == 0 && s.frontEnd[0].antenna == 6
                    && s.txAntenna == 3 && s.power == 50 && s.powerRange == 'L');
        QVERIFY(s.frontEnd[1].preamp == 0 && s.frontEnd[0].attenuator == 0 && s.frontEnd[1].agc == 2);
        QVERIFY(choose(a, S::TxAntenna, "BEAM (ANT1)"));
        QTRY_COMPARE(s.txAntenna, 1);
        // None covers the digits or the edge, and none covers another.
        QTest::qWait(100);
        const auto tidy = [&](VfoPanel &v) {
            v.grab();
            QList<QRectF> all;
            for (int i = 0; i <= int(S::All); ++i) if (const QRectF r = v.settingRect(S(i)); !r.isEmpty()) all << r;
            for (const QRectF &r : all) {
                if (r.left() < v.digitRect(0).right() || r.right() > v.width() - 8) return false;
                for (const QRectF &o : all) if (&o != &r && o.intersects(r)) return false;
            }
            return !all.isEmpty();
        };
        QVERIFY(tidy(a) && tidy(b));
        if (qEnvironmentVariableIsSet("GRAB_RADIO")) QVERIFY(w.grab(QRect(0, 0, w.width(), 240)).save(qEnvironmentVariable("GRAB_RADIO")));
        // In split the other one transmits, so the power is there.
        QVERIFY(cat->setSplit(true));
        QTRY_VERIFY(a.settings().size() == 4 && b.settings().contains(S::Power) && b.settings().contains(S::TxAntenna));
        QVERIFY(cat->setSplit(false));
        QTRY_COMPARE(a.settings().size(), 6);

        // Too narrow for all of them: one button with the same menus.
        VfoPanel small("A  MAIN", Qt::green);
        small.setFont(a.font());
        QFont chip = small.font();
        chip.setPixelSize(11);                              // as wide as that one needs, in whatever font there is
        small.resize(int(small.digitRect(0).right() + QFontMetricsF(chip).horizontalAdvance("Radio ▾")) + 40, 112);
        small.setState(s.vfo[0], true);
        small.setRadio(s, 0, true);
        const bool good = tidy(small);
        const QRectF one = small.settingRect(S::All);
        QVERIFY2(good && !one.isEmpty() && small.settingRect(S::Preamp).isEmpty(),
                 qPrintable(QString("%1 wide, digits to %2, button %3 to %4").arg(small.width()).arg(small.digitRect(0).right()).arg(one.left()).arg(one.right())));
        if (qEnvironmentVariableIsSet("GRAB_RADIO")) QVERIFY(small.grab().save(qEnvironmentVariable("GRAB_RADIO") + "2.png"));

        // Nothing changes while it transmits.
        QTcpSocket key;
        key.connectToHost("127.0.0.1", quint16(ports[2].toInt()));
        QVERIFY(key.waitForConnected(2000));
        key.write("TQ1;");
        QTRY_VERIFY(s.transmitting);
        QVERIFY(choose(a, S::Power, "100 W"));
        QTest::qWait(700);
        QVERIFY(s.watts() == 5 && !cat->setTxAntenna(1) && !cat->setPreamp(0, 1));
        key.write("TQ0;");
        QTRY_VERIFY(!s.transmitting);
        w.close();
    }
    void mapsTheSpots()
    {
        QTemporaryDir dir;
        SpotCenter center;
        SpotSettings settings;
        settings.login = "AA5SH";
        center.apply(settings);
        MapPanel panel(&center);
        auto *map = panel.findChild<WorldMap *>("worldMap");
        auto *info = panel.findChild<QLabel *>("mapInfo");
        auto *band = panel.findChild<QComboBox *>("mapBand");
        auto *locator = panel.findChild<QLineEdit *>("mapLocator");
        panel.resize(1000, 520);
        panel.show();
        QVERIFY2(info->text().contains("under Spots"), qPrintable(info->text()));
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto spot = [&](const char *call, const char *by, double khz, const char *comment, bool machine = false) {
            ClusterSpot s;
            s.call = call;
            s.spotter = by;
            s.hz = qRound64(khz * 1000);
            s.comment = comment;
            s.skimmer = machine;
            s.heardMs = now;
            center.receive(s);
        };
        for (const char *c : {"DL1ABC", "DL2ABC", "G4XYZ", "F5XYZ", "EA8ABC", "OH2BH", "ZS6DN", "5Z4XY", "VU2ABC", "PY2XYZ", "W6XYZ", "VE3ABC"})
            spot(c, "W3LPL", 14020 + c[1] % 20, "CW");
        for (const char *c : {"JA1XYZ", "VK3ABC", "ZL2ABC", "KH6RS", "HL1ABC"}) spot(c, "K9LA", 21030 + c[1] % 20, "CW");
        spot("AA5SH", "DL9GTB-#", 14030, "CW 18 dB 25 WPM CQ", true);
        spot("AA5SH", "VK4CT-#", 14030, "CW 7 dB 25 WPM CQ", true);
        band->setCurrentIndex(1);
        band->setCurrentIndex(0);                           // drawn anew at once
        QVERIFY2(info->text().contains("spots") && info->text().contains("2 stations hear you, the farthest VK4CT"), qPrintable(info->text()));
        // PSK Reporter says where its stations are: this German call is in Spain.
        OwnReport psk;
        psk.spotter = "DL5XYZ"; psk.locator = "IM76"; psk.mode = "FT8"; psk.hz = 14075000; psk.band = 5; psk.heardMs = now; psk.snrDb = -11;
        emit center.pskReporter().reported(psk);
        QVERIFY2(info->text().contains("3 stations hear you"), qPrintable(info->text()));
        const auto shown = map->marks();
        const auto at = std::find_if(shown.begin(), shown.end(), [](const MapMark &m) { return m.call == "DL5XYZ"; });
        QVERIFY(at != shown.end() && std::abs(at->at.lat - 36.5) < .1 && std::abs(at->at.lon + 5) < .1);
        QVERIFY(panel.home() && std::abs(panel.home()->lon + 95) < .1);     // from the callsign
        QSignalSpy moved(&panel, &MapPanel::locatorChanged);
        QTest::keyClicks(locator, "EM12");
        QVERIFY(moved.isEmpty());
        QTest::keyClick(locator, Qt::Key_Return);
        QCOMPARE(moved.value(0).value(0).toString(), "EM12");
        QVERIFY(std::abs(panel.home()->lat - 32.5) < .01 && std::abs(panel.home()->lon + 97) < .01);
        if (qEnvironmentVariableIsSet("GRAB_MAP")) QVERIFY(panel.grab().save(qEnvironmentVariable("GRAB_MAP")));

        // Land and sea are where they should be: home is in the middle, and the Pacific is to its left.
        const QImage picture = map->grab().toImage();
        const auto land = [&](GeoPoint p) {
            MapMark m;
            m.at = p;
            const QPointF at = map->place(m);
            int n = 0;                                      // of 25 around it: lines may run through
            for (int x = -2; x <= 2; ++x)
                for (int y = -2; y <= 2; ++y) n += picture.pixelColor(((at + QPointF(3 * x, 3 * y)) * picture.devicePixelRatio()).toPoint()).red() > 21;
            return n > 12;                                  // land is lighter, also by night
        };
        for (const GeoPoint &p : {GeoPoint{47, -105}, {-10, -60}, {22, 5}, {60, 100}, {-25, 125}, {48, 25}}) QVERIFY2(land(p), qPrintable(QString("%1 %2").arg(p.lat).arg(p.lon)));
        for (const GeoPoint &p : {GeoPoint{40, -145}, {-40, -20}, {45, -40}, {-25, 80}, {10, -172}}) QVERIFY2(!land(p), qPrintable(QString("%1 %2").arg(p.lat).arg(p.lon)));

        // A double-click on a spot tunes; stations in one country are apart, and stay where they are when zoomed.
        QSignalSpy tuned(&panel, &MapPanel::tuneRequested);
        const Countries countries;
        const auto mark = [&](const char *call, double khz) {
            MapMark m;
            m.call = call;
            m.hz = qRound64(khz * 1000);
            m.at = *countries.where(call);
            return map->place(m);
        };
        const QPointF one = mark("DL1ABC", 14020 + 'L' % 20), two = mark("DL2ABC", 14020 + 'L' % 20);
        QVERIFY(QLineF(one, two).length() > 5);
        QTest::mouseDClick(map, Qt::LeftButton, {}, mark("ZS6DN", 14020 + 'S' % 20).toPoint());
        QCOMPARE(tuned.size(), 1);
        QCOMPARE(tuned[0][0].toLongLong(), 14020000 + 'S' % 20 * 1000);
        const QPointF germany = one;
        for (int i = 0; i < 6; ++i) {
            QWheelEvent e(germany, map->mapToGlobal(germany), {}, {0, 120}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QApplication::sendEvent(map, &e);
        }
        QVERIFY2(QLineF(mark("DL1ABC", 14020 + 'L' % 20), germany).length() < 12, "zooms around the pointer");
        if (qEnvironmentVariableIsSet("GRAB_MAP")) QVERIFY(panel.grab().save(qEnvironmentVariable("GRAB_MAP") + "2.png"));
        QTest::mouseDClick(map, Qt::LeftButton, {}, {5, 5});    // on nothing: the whole world again
        QVERIFY(QLineF(mark("DL1ABC", 14020 + 'L' % 20), germany).length() < 1 && tuned.size() == 1);

        band->setCurrentIndex(band->findData(bandOf(21030000)));
        QVERIFY2(info->text().contains("0 stations hear you"), qPrintable(info->text()));
        band->setCurrentIndex(1);
        QVERIFY(info->text().contains("outside the amateur bands"));
        panel.setVfo(14030000);
        QVERIFY(info->text().contains("3 stations hear you"));
        {
            QSettings s(dir.filePath("t.ini"), QSettings::IniFormat);
            panel.save(s);
            MapPanel again(&center);
            again.load(s);
            QCOMPARE(again.findChild<QLineEdit *>("mapLocator")->text(), "EM12");
            QCOMPARE(again.findChild<QComboBox *>("mapBand")->currentIndex(), 1);
        }
        MainWindow w(dir.filePath("w.ini"));                // and it opens from the menu
        w.show();
        for (auto *a : w.findChildren<QAction *>()) if (a->text() == "Spot Map" && !a->shortcut().isEmpty()) a->trigger();
        QVERIFY(w.findChild<QDockWidget *>("map")->isVisible());
    }
    void stepsThroughTheBeacons()
    {
        if (qEnvironmentVariableIsSet("SKIP_SLOW")) QSKIP("CTest runs this one by itself");
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0", "--rate", "48000", "--beacons"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        const QString ini = dir.filePath("t.ini");
        QSettings(ini, QSettings::IniFormat).setValue("beaconSeconds", 3);
        MainWindow w(ini);
        w.show();
        auto *cat = w.findChild<CatClient *>();
        auto *panel = w.findChild<QDockWidget *>("beacons");
        auto *now = w.findChild<QLabel *>("beaconNow");
        auto *step = w.findChild<QCheckBox *>("beaconStep");
        auto *table = w.findChild<QTableWidget *>("beaconTable");
        button(w, "Beacons")->click();
        QVERIFY(panel->isVisible() && now->text().contains("No beacon frequency"));
        step->click();
        QVERIFY(!step->isChecked());                        // no radio
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        const auto hz = [&] { return cat->state().vfo[0].hz; };
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && hz() == 14074000 && w.findChild<PanadapterWidget *>("MAIN")->isLive(), 10000);
        QTest::qWait(500);
        const int mode = cat->state().vfo[0].mode, width = cat->state().vfo[0].bandwidthHz;
        QVERIFY(hz() == 14074000 && !step->isChecked());    // on its own it tunes nowhere

        button(w, "Messages")->click();
        auto *allow = w.findChild<QCheckBox *>("allowTransmit");
        allow->click();
        QVERIFY(allow->isChecked());
        step->click();
        QVERIFY(!allow->isChecked() && !allow->isEnabled());
        QVERIFY(w.findChild<QPushButton *>("stopSending")->isEnabled());
        QVERIFY(!cat->playVoice(1));
        for (const qint64 at : {14100000, 18110000, 21150000, 24930000, 28200000, 14100000})
            QTRY_VERIFY2_WITH_TIMEOUT(hz() == at, qPrintable(QString::number(hz())), 6000);
        QTRY_VERIFY2(now->text().contains("20 m"), qPrintable(now->text()));
        QCOMPARE(cat->state().vfo[1].hz, 14030000);
        step->click();                                      // and back, as it was
        QTRY_VERIFY(hz() == 14074000 && cat->state().vfo[0].mode == mode && cat->state().vfo[0].bandwidthHz == width);
        QTRY_VERIFY(allow->isEnabled() && !allow->isChecked());
        QTest::qWait(3500);
        QCOMPARE(hz(), 14074000);

        step->click();                                      // tuned by hand: it lets go and stays there
        QTRY_COMPARE(hz(), 14100000);
        QTest::qWait(300);
        QVERIFY(cat->tune(0, 7030000));
        QTRY_VERIFY_WITH_TIMEOUT(!step->isChecked(), 4000);
        QTest::qWait(3500);
        QCOMPARE(hz(), 7030000);

        emit table->cellDoubleClicked(0, 1);                // to the beacons of 20 m, and listen
        QTRY_COMPARE(hz(), 14100000);
        const auto heard = [&] {
            int n = 0;
            for (int r = 0; r < table->rowCount(); ++r) n += table->item(r, 1)->text().endsWith(" W");
            return n;
        };
        QTRY_VERIFY_WITH_TIMEOUT(heard() >= 1, 45000);      // one in three is not heard
        QVERIFY(w.findChild<QLabel *>("beaconSummary")->text().contains("20 m: "));
        if (qEnvironmentVariableIsSet("GRAB_BEACONS")) {
            QTest::qWait(qEnvironmentVariableIntValue("BEACON_WAIT") * 1000);
            w.resize(1500, 900);
            QTest::qWait(600);
            QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_BEACONS")));
        }
        // Closing while it steps takes the radio back first.
        QVERIFY(cat->tune(0, 14060000));
        QTRY_COMPARE(hz(), 14060000);
        step->click();
        QTRY_COMPARE(hz(), 14100000);
        w.close();
        QTcpSocket radio;
        radio.connectToHost("127.0.0.1", quint16(ports[2].toInt()));
        QVERIFY(radio.waitForConnected(3000));
        radio.write("FA;");
        QVERIFY(radio.waitForReadyRead(3000));
        QCOMPARE(radio.readAll(), QByteArray("FA00014060000;"));
    }
    void showsBandActivity()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        const QString ini = dir.filePath("t.ini");
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        {
            // Five hours before now: an opening that came and went.
            std::mt19937 rng(3);
            BandActivity a;
            std::vector<float> over(1800, 1.f);
            for (int m = 300; m > 5; --m) {
                if (m > 200 && m < 215) continue;           // not connected
                const double open = std::exp(-std::pow((m - 130) / 40., 2)) * .9 + .06;
                std::vector<bool> heard(1800);
                for (int s = 0; s < 60; ++s) {
                    std::mt19937 place(unsigned(s * 7919 + m / 12 * 31));
                    const size_t at = place() % 1790;
                    if (double(place() % 1000) / 1000 > open) continue;
                    for (size_t k = at; k < at + (s % 3 ? 2 : 10); ++k) heard[k] = true, over[k] = std::pow(10.f, float(8 + place() % 25) / 10);
                }
                for (int i = 0; i < 8; ++i) a.add(now - m * qint64(60000), 13990000, 100, over, heard);
            }
            QFile f(ini + ".activity");
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(a.save()) > 0);
        }
        {
            MainWindow w(ini);
            w.show();
            w.resize(1500, 900);
            auto *cat = w.findChild<CatClient *>();
            auto *panel = w.findChild<QDockWidget *>("activity");
            auto *info = w.findChild<QLabel *>("activityInfo");
            auto *map = w.findChild<QWidget *>("activityMap");
            button(w, "Activity")->click();
            QVERIFY(panel->isVisible() && info->text().contains("choose a band"));
            w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
            QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000, 10000);
            QTRY_VERIFY2_WITH_TIMEOUT(info->text().contains("20 m") && info->text().contains("in use now"), qPrintable(info->text()), 20000);
            QVERIFY2(info->text().contains("busiest at"), qPrintable(info->text()));
            if (qEnvironmentVariableIsSet("GRAB_ACTIVITY")) {
                QTest::qWait(3500);
                QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_ACTIVITY")));
            }
            // A double-click tunes, and the mode stays.
            const int mode = cat->state().vfo[0].mode;
            QTest::mouseDClick(map, Qt::LeftButton, {}, {map->width() / 2, map->height() / 2});
            QTRY_VERIFY(cat->state().vfo[0].hz != 14074000);
            QVERIFY(bandOf(cat->state().vfo[0].hz) == bandOf(14074000) && cat->state().vfo[0].hz % 500 == 0 && cat->state().vfo[0].mode == mode);
            w.findChild<QComboBox *>("activityBand")->setCurrentIndex(1);
            QVERIFY(info->text().contains("160 m was not listened to"));
            w.close();
        }
        BandActivity kept;                                  // with what was heard just now
        QFile f(ini + ".activity");
        QVERIFY(f.open(QIODevice::ReadOnly) && kept.load(f.readAll(), QDateTime::currentMSecsSinceEpoch()));
        const auto &all = kept.minutes(bandOf(14074000));
        QVERIFY(all.size() > 270 && all.rbegin()->first >= now / 60000);
    }
    void findsAClearFrequency()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        auto *cat = w.findChild<CatClient *>();
        auto *panel = w.findChild<QDockWidget *>("clear");
        auto *here = w.findChild<QLabel *>("clearHere");
        auto *table = w.findChild<QTableWidget *>("clearTable");
        auto *tune = button(w, "Tune to it");
        button(w, "Find clear")->click();
        QVERIFY(panel->isVisible() && here->text().contains("CAT") && !tune->isEnabled());
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000, 10000);
        QTRY_VERIFY2_WITH_TIMEOUT(here->text().contains("Listening"), qPrintable(here->text()), 5000);     // USB, from 14.150 on
        QVERIFY(cat->setMode(0, 3));
        QTRY_VERIFY_WITH_TIMEOUT(table->rowCount() > 2 && tune->isEnabled(), 20000);
        if (qEnvironmentVariableIsSet("GRAB_CENTER")) {
            w.resize(1500, 850);
            QVERIFY(cat->tune(0, 14045000));
            QTRY_COMPARE(cat->state().vfo[0].hz, 14045000);
            button(w, "Center")->click();
            QTest::qWait(500);
            QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_CENTER")));
            button(w, "Center")->click();
        }
        QTRY_VERIFY2(here->text().contains("not a place to call in CW"), qPrintable(here->text()));      // 14.074, where FT8 is
        const qint64 best = qRound64(table->item(0, 0)->text().toDouble() * 1000), second = qRound64(table->item(1, 0)->text().toDouble() * 1000);
        QVERIFY(best >= 14000250 && best <= 14069750 && second != best);
        if (qEnvironmentVariableIsSet("GRAB_CLEAR")) {
            w.resize(1500, 850);
            QTest::qWait(300);
            QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_CLEAR")));
        }
        tune->click();
        QTRY_COMPARE(cat->state().vfo[0].hz, best);
        QTRY_VERIFY_WITH_TIMEOUT(here->text().contains("has been quiet"), 3000);
        QTRY_VERIFY(!tune->isEnabled());                // it is there
        emit table->cellDoubleClicked(1, 0);
        QTRY_VERIFY(cat->state().vfo[0].hz != best);
        QVERIFY(!cat->state().transmitting && !cat->state().split);
        QVERIFY(cat->setMode(0, 4));                    // FM
        QTRY_VERIFY(table->rowCount() == 0 && here->text().contains("CW, SSB"));
        panel->close();
        QVERIFY(!button(w, "Find clear")->isChecked());
        w.close();
    }
    void putsTheTransmitterInThePileup()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        {
            QSettings s(dir.filePath("t.ini"), QSettings::IniFormat);
            for (const char *mode : {"skimmerCw", "skimmerRtty", "skimmerPsk", "skimmerFt8", "skimmerList"}) s.setValue(mode, false);     // what is heard comes from here
        }
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        auto *cat = w.findChild<CatClient *>();
        auto *skimmer = w.findChild<SkimmerPanel *>();
        auto *panel = w.findChild<QDockWidget *>("pileup");
        auto *about = w.findChild<QLabel *>("pileupAbout"), *advice = w.findChild<QLabel *>("pileupAdvice");
        auto *there = button(w, "Set VFO B there");
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(cat->isOnline() && cat->state().vfo[0].hz == 14074000, 10000);
        button(w, "Pileup")->click();
        QVERIFY(panel->isVisible() && about->text().contains("CW station") && !there->isEnabled());
        QVERIFY(cat->setMode(0, 3) && cat->setMode(1, 2) && cat->tune(0, 14023000));
        QTRY_VERIFY(about->text().contains("Skimmer") && cat->state().vfo[0].hz == 14023000 && cat->state().vfo[1].mode == 2);
        button(w, "Skimmer")->click();
        QTRY_VERIFY(about->text().contains("No Morse"));

        QList<SkimmerSpot> spots(4);
        const auto says = [&](int i, const QString &text) {
            spots[i].text += text + " X";               // so that its last word is complete
            spots[i].typed = spots[i].text.size();
            emit skimmer->spotsChanged(spots);
        };
        for (int i = 0; i < 4; ++i) {
            spots[i].hz = 14023000 + (i ? 1000 + 500 * i : 0);
            spots[i].id = quint64(i + 1);
            spots[i].active = i == 0;
            spots[i].text = "E ";
        }
        says(0, "");
        const char *calls[] = {"W1AW", "K4RUM", "DL1ABC"};
        for (int i = 0; i < 3; ++i) {
            says(i + 1, QString(" ") + calls[i]);
            says(0, QString(" %1 5NN TU 3Y0J UP").arg(calls[i]));
        }
        QVERIFY2(about->text().contains("3Y0J: it moves up about 500 Hz"), qPrintable(about->text()));
        QVERIFY2(advice->text().contains("14026.") && advice->text().contains("up 3.00"), qPrintable(advice->text()));
        QVERIFY(there->isEnabled() && !cat->state().split);
        if (qEnvironmentVariableIsSet("GRAB_PILEUP")) {
            w.resize(1500, 850);
            auto *pan = w.findChild<PanadapterWidget *>("MAIN");
            QTRY_VERIFY(pan->isLive());
            pan->showSpan(10000);
            QTest::qWait(300);
            QVERIFY(w.grab().save(qEnvironmentVariable("GRAB_PILEUP")));
        }
        there->click();
        QTRY_VERIFY(cat->state().split && cat->state().vfo[1].hz == 14026000 && cat->state().vfo[1].mode == 3);
        QCOMPARE(cat->state().vfo[0].hz, 14023000);     // still listening to the station
        QVERIFY(!cat->state().transmitting);
        QTRY_VERIFY(!there->isEnabled());               // it is there
        QVERIFY(cat->tune(0, 14040000));                // another station
        QTRY_VERIFY(about->text().contains("No Morse") && !advice->isVisible());
        panel->close();
        QVERIFY(!button(w, "Pileup")->isChecked());
        w.close();
    }
    void keepsTheSpanInsideTheBand()
    {
        QProcess sim;
        sim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        sim.start(PYTHON, {K4SIM, "--iq-port", "0", "--cat-port", "0", "--rate", "384000", "--bits", "32"});
        while (!sim.canReadLine() && sim.waitForReadyRead(30000)) {}
        const auto ports = sim.readLine().trimmed().split(' ');
        QCOMPARE(ports.size(), 3);
        QTemporaryDir dir;
        MainWindow w(dir.filePath("t.ini"));
        w.show();
        QTcpSocket cat;
        cat.connectToHost("127.0.0.1", quint16(ports[2].toInt()));
        QVERIFY(cat.waitForConnected(5000));
        const auto center = [&cat] {
            cat.write("FI;");
            QByteArray r;
            while (!r.contains(';') && cat.waitForReadyRead(1000)) r += cat.readAll();
            return r.mid(2, 11).toLongLong();
        };
        w.connectTo("127.0.0.1", ports[1].toInt(), ports[2].toInt(), "test");
        QTRY_VERIFY_WITH_TIMEOUT(w.findChild<PanadapterWidget *>("MAIN")->isLive(), 10000);
        QTest::qWait(1500);
        QCOMPARE(center(), 14080000);         // the radio's own business until asked for
        QCheckBox *keep = nullptr;
        for (auto *c : w.findChildren<QCheckBox *>()) if (c->text() == "Keep the span inside the band") keep = c;
        QVERIFY(keep);
        keep->setChecked(true);
        QTRY_COMPARE(center(), 14175000);
        QCOMPARE(w.findChildren<VfoPanel *>()[0]->shownHz(), 14074000);     // the VFO stays
        w.close();
        QVERIFY(QSettings(dir.filePath("t.ini"), QSettings::IniFormat).value("spanInBand").toBool());
        sim.kill();
        sim.waitForFinished();
    }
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
            {
                QSettings s(dir.filePath("t.ini"), QSettings::IniFormat);
                s.setValue("recordingFolder", dir.path());
                s.setValue("nrMethod", 2);          // RNNoise, as 0.15 saved it
                s.setValue("nrStrength", 40);
            }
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

            // A wanted station: the banner tunes the chosen VFO, B, and goes away.
            auto *go = button(w, "Tune there");
            QVERIFY(!go->isVisible());
            emit w.findChild<SpotCenter *>()->wantedHeard({"3Y0J", "up 2", 21025000});
            QVERIFY(go->isVisible());
            go->click();
            QTRY_COMPARE(b.shownHz(), 21025000);
            QVERIFY(!go->isVisible());
            QCOMPARE(a.shownHz(), 7205000);

            // Over the spectrum: the radio's own step, 10 Hz
            auto &pan = *w.findChild<PanadapterWidget *>("MAIN");
            QTRY_VERIFY(pan.isLive());
            const QPointF q = QRectF(pan.rect()).center();
            // Shift-click sets a notch, there again removes it, and it is kept between runs.
            QTest::mouseClick(&pan, Qt::LeftButton, Qt::ShiftModifier, q.toPoint());
            QTest::mouseClick(&pan, Qt::LeftButton, Qt::ShiftModifier, q.toPoint());
            QTest::mouseClick(&pan, Qt::LeftButton, Qt::ShiftModifier, q.toPoint() + QPoint(200, 0));
            w.close();
            QCOMPARE(QSettings(dir.filePath("t.ini"), QSettings::IniFormat).value("notches").toStringList().size(), 1);
            w.show();
            for (int i = 0; i < 3; ++i) {
                QWheelEvent e(q, pan.mapToGlobal(q), {}, {0, -120}, {}, {}, Qt::NoScrollPhase, false);
                QApplication::sendEvent(&pan, &e);
            }
            QCOMPARE(a.shownHz(), 7204970);
            QTest::qWait(1500);
            QCOMPARE(a.shownHz(), 7204970);
            QCOMPARE(b.shownHz(), 21025000);

            // Sync K4: the menus, the VFO and the filter's edges all set the radio's filter.
            QComboBox *mode = nullptr, *width = nullptr;
            for (auto *c : w.findChildren<QComboBox *>()) {
                if (c->findText("LSB") >= 0) mode = c;
                if (c->toolTip().startsWith("Filter width")) width = c;
            }
            QSpinBox *shift = nullptr;
            for (auto *s : w.findChildren<QSpinBox *>()) if (s->prefix() == "Shift ") shift = s;
            auto *cat = w.findChild<CatClient *>();
            QVERIFY(mode && width && shift && cat && button(w, "Sync K4")->isChecked());
            for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("Audio off") >= 0) c->setCurrentText("MAIN");
            const auto settled = [cat](int hz, int pitch) {      // what the radio says once asking is over
                QTest::qWait(1300);
                return cat->state().vfo[0].bandwidthHz == hz && cat->state().vfo[0].pitchHz == pitch;
            };
            width->setCurrentText("2400 Hz");
            shift->setValue(1400);
            QVERIFY(settled(2400, 1400));
            QCOMPARE(width->currentText(), "2400 Hz");
            emit pan.filterDragged(300, 2300);
            QVERIFY(settled(2000, 1300));
            QCOMPARE(width->currentText(), "2000 Hz");  // not one of the menu's own
            QCOMPARE(shift->value(), 1300);
            // Each kind of mode has its own noise reduction.
            QComboBox *nr = nullptr;
            QSlider *strength = nullptr;
            for (auto *c : w.findChildren<QComboBox *>()) if (c->toolTip().startsWith("Noise reduction")) nr = c;
            for (auto *s : w.findChildren<QSlider *>()) if (s->toolTip().startsWith("Noise reduction")) strength = s;
            QVERIFY(nr && strength);
            QCOMPARE(nr->currentData().toInt(), 2);
            QCOMPARE(strength->value(), 40);
            mode->setCurrentText("CW");
            QTRY_COMPARE(width->currentText(), "500 Hz");
            QTRY_COMPARE(nr->currentData().toInt(), 0);     // RNNoise is for voice only
            nr->setCurrentIndex(nr->findData(1));
            strength->setValue(70);
            QCOMPARE(cat->state().vfo[0].mode, 3);
            QCOMPARE(cat->state().vfo[1].mode, 3);
            mode->setCurrentText("AM");
            QTRY_COMPARE(width->currentText(), "6000 Hz");
            QCOMPARE(nr->currentData().toInt(), 2);
            QVERIFY(!shift->isEnabled());
            mode->setCurrentText("USB");
            QTRY_COMPARE(width->currentText(), "2000 Hz");
            // Both receivers: the menus are for the VFO clicked last, here A in USB and B in CW.
            QComboBox *listen = nullptr;
            for (auto *c : w.findChildren<QComboBox *>()) if (c->findText("MAIN + SUB") >= 0) listen = c;
            QVERIFY(listen);
            listen->setCurrentText("MAIN + SUB");
            QTest::mouseClick(&a, Qt::LeftButton, {}, {5, 60});
            QCOMPARE(mode->currentText(), "USB");
            QCOMPARE(nr->currentData().toInt(), 2);
            QTest::mouseClick(&b, Qt::LeftButton, {}, {5, 60});
            QCOMPARE(mode->currentText(), "CW");
            QCOMPARE(nr->currentData().toInt(), 1);
            QCOMPARE(strength->value(), 70);
            listen->setCurrentText("MAIN");
            QCOMPARE(mode->currentText(), "USB");
            QCOMPARE(nr->currentData().toInt(), 2);
            // Off: the menus are this app's alone.
            button(w, "Sync K4")->click();
            QVERIFY(!shift->isVisible());
            mode->setCurrentText("CW");
            QCOMPARE(nr->currentData().toInt(), 1);
            QCOMPARE(strength->value(), 70);
            mode->setCurrentText("LSB");
            QCOMPARE(nr->currentData().toInt(), 2);
            QCOMPARE(strength->value(), 40);
            QTest::qWait(400);
            QCOMPARE(cat->state().vfo[0].mode, 2);
            button(w, "Sync K4")->click();
            QCOMPARE(mode->currentText(), "USB");

            // Split, RIT and XIT: lit when the radio has them. A is at 7204970, B at 21025000.
            auto *offset = [&] { for (auto *s : w.findChildren<QSpinBox *>()) if (s->minimum() == -9999) return s; return (QSpinBox *)nullptr; }();
            QVERIFY(offset && offset->isEnabled());
            QTest::mouseClick(&a, Qt::LeftButton, {}, {5, 60});
            button(w, "Split")->click();
            QVERIFY(!button(w, "Split")->isChecked());
            QTRY_VERIFY(button(w, "Split")->isChecked());
            QCOMPARE(cat->state().txHz(), 21025000);
            offset->setValue(-250);
            button(w, "RIT")->click();
            QTRY_VERIFY(button(w, "RIT")->isChecked());
            QTRY_COMPARE(cat->state().vfo[0].rxHz(), 7204720);
            QTest::mouseClick(&b, Qt::LeftButton, {}, {5, 60});     // B has its own
            QCOMPARE(offset->value(), 0);
            QVERIFY(!button(w, "RIT")->isChecked());
            QTest::mouseClick(&a, Qt::LeftButton, {}, {5, 60});
            QCOMPARE(offset->value(), -250);
            button(w, "Clear")->click();
            QTest::qWait(1300);
            QCOMPARE(offset->value(), 0);
            button(w, "RIT")->click();
            button(w, "Split")->click();
            QTRY_VERIFY(!button(w, "Split")->isChecked() && !button(w, "RIT")->isChecked());
            button(w, "A/B")->click();
            QTRY_COMPARE(a.shownHz(), 21025000);
            QCOMPARE(b.shownHz(), 7204970);
            button(w, "A/B")->click();
            QTRY_COMPARE(a.shownHz(), 7204970);
            QTest::mouseClick(&b, Qt::LeftButton, {}, {5, 60});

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
        QCOMPARE(saved.value("bands/B15").toLongLong(), 21025000);
        QCOMPARE(saved.value("nr/voiceMethod").toInt(), 2);
        QCOMPARE(saved.value("nr/cwMethod").toInt(), 1);
        QCOMPARE(saved.value("nr/cwStrength").toInt(), 70);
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
        auto &pan = *third.findChild<PanadapterWidget *>("MAIN");
        QTRY_VERIFY_WITH_TIMEOUT(pan.isLive(), 10000);

        // Record, play it back, and return to the radio.
        VfoPanel &a = *third.findChildren<VfoPanel *>()[0];
        for (auto *c : third.findChildren<QAbstractButton *>())
            if (c->text() == "Record audio without noise reduction too") c->setChecked(true);
        QAbstractButton *sound = button(third, "Record audio");
        const auto sounds = [&dir] { return QDir(dir.path()).entryInfoList({"*.wav"}); };
        QVERIFY(sound);
        sound->click();
        QTRY_VERIFY_WITH_TIMEOUT(sound->text() == QString::fromUtf8("● 0:01"), 5000);
        sound->click();
        QVERIFY(!sound->isEnabled());
        sound->click();
        QTRY_COMPARE(sound->text(), "Record audio");
        QVERIFY(sound->isEnabled());
        QVERIFY(!sound->isChecked());
        QCOMPARE(sounds().size(), 2);
        QVERIFY(sounds()[0].fileName().contains("7.205 MHz USB"));
        QVERIFY(sounds()[0].size() > 44 + 48000 * 4 && sounds()[0].size() == sounds()[1].size());
        sound->click();                                 // disconnecting ends it
        QTRY_COMPARE(sound->text(), QString::fromUtf8("● 0:00"));
        auto *record = button(third, "Record");
        record->click();
        QVERIFY(record->isChecked());
        QTest::qWait(1800);
        record->click();
        QVERIFY(!record->isEnabled());
        record->click();                                // ignore restart until the file closes
        QTRY_COMPARE(record->text(), "Record");
        QVERIFY(record->isEnabled() && !record->isChecked());
        const auto files = QDir(dir.path()).entryList({"*.k4iq"});
        QCOMPARE(files.size(), 1);
        button(third, "30")->click();                   // the radio moves on
        QTRY_COMPARE(a.shownHz(), 10110000);
        third.playFile(dir.filePath(files[0]));
        QTRY_COMPARE(sound->text(), "Record audio");    // that disconnected
        QCOMPARE(sounds().size(), 4);
        QTRY_COMPARE(a.shownHz(), 7204970);             // where it was then
        QTRY_VERIFY(pan.isLive());
        QVERIFY(button(third, "40")->isChecked());
        button(third, "15")->click();                   // not in the recording
        record->click();
        QVERIFY(!record->isChecked());                  // neither tunes nor records
        QTRY_COMPARE_WITH_TIMEOUT(button(third, "Play") != nullptr, true, 4000);     // at its end
        QCOMPARE(a.shownHz(), 7204970);

        // Tuning and mode are the user's own from the first change on, until "As recorded".
        // The simulator's span stays at 14.080 MHz.
        button(third, "Play")->click();
        QTRY_VERIFY(pan.isLive());
        QComboBox *mode = nullptr;
        for (auto *c : third.findChildren<QComboBox *>()) if (c->findText("LSB") >= 0) mode = c;
        QVERIFY(mode && mode->isVisible());
        QCOMPARE(mode->currentText(), "USB");
        QVERIFY(button(third, "As recorded")->isChecked());
        emit pan.tuneRequested(14085000);
        QCOMPARE(a.shownHz(), 14085000);
        const QPointF q = QRectF(pan.rect()).center();
        QWheelEvent wheel(q, pan.mapToGlobal(q), {}, {0, 120}, {}, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&pan, &wheel);
        QCOMPARE(a.shownHz(), 14085010);
        QComboBox *nr = nullptr;                        // after a restart, and in playback
        for (auto *c : third.findChildren<QComboBox *>()) if (c->toolTip().startsWith("Noise reduction")) nr = c;
        QCOMPARE(nr->currentData().toInt(), 2);
        mode->setCurrentText("CW");
        QCOMPARE(nr->currentData().toInt(), 1);
        QTest::qWait(1200);                             // recorded states go by without undoing it
        QCOMPARE(a.shownHz(), 14085010);
        QCOMPARE(mode->currentText(), "CW");
        emit pan.tuneRequested(14200000);               // not in the recording
        QCOMPARE(a.shownHz(), 14085010);
        button(third, "As recorded")->click();
        QCOMPARE(a.shownHz(), 7204970);
        QCOMPARE(mode->currentText(), "USB");
        QCOMPARE(nr->currentData().toInt(), 2);
        mode->setCurrentText("LSB");
        button(third, "Back to live")->click();
        QCOMPARE(mode->currentText(), "USB");           // the live menu is untouched
        QTRY_COMPARE_WITH_TIMEOUT(a.shownHz(), 10110000, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(pan.isLive(), 10000);
        sim.closeWriteChannel();
        if (!sim.waitForFinished(3000)) sim.kill(), sim.waitForFinished();
    }
};
QTEST_MAIN(WindowTest)
#include "window_test.moc"
