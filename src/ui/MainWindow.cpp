#include "ui/MainWindow.h"
#include "ui/DspPanel.h"
#include "ui/RecordingBrowser.h"
#include "ui/FlowLayout.h"
#include <QApplication>
#include <QActionGroup>
#include <QFileDialog>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QVBoxLayout>
#include <map>
#include <tuple>
#ifdef HAVE_KEYCHAIN
#include "ui/PasswordOptions.h"
#include <qt6keychain/keychain.h>
#endif

namespace {
// Of RTTY's mark or PSK31's middle over the dial, as sound
int dataPitch(SkimMode m) { return m == SkimMode::Rtty ? 1585 : m == SkimMode::Psk31 ? 1500 : 0; }
const QColor kColors[2] = {QColor(84, 226, 200), QColor(255, 186, 96)};

QSlider *slider(int low, int high, int value, const QString &tip)
{
    auto *s = new QSlider(Qt::Horizontal);
    s->setRange(low, high);
    s->setValue(value);
    s->setFixedWidth(90);
    s->setToolTip(tip);
    return s;
}
QPushButton *toggle(const QString &text, const QString &tip)
{
    auto *b = new QPushButton(text);
    b->setCheckable(true);
    b->setToolTip(tip);
    return b;
}
const char *kStyle = R"(
#central { background: #0d1524; }
#strip, #playback { background: #131e32; border: 1px solid #26344d; border-radius: 8px; }
#alert { background: #5a4310; border: 1px solid #ffc94d; border-radius: 8px; }
#central QLabel { color: #e4ebf5; }
#central QLabel#dim { color: #93a5c1; }
#central QPushButton { background: #1f2d47; color: #c9d6ea; border: 1px solid #1f2d47; border-radius: 6px; padding: 4px 10px; }
#central QPushButton:hover { border-color: #46608f; }
#central QPushButton:focus { border-color: #5d7fbd; }
#central QPushButton:pressed { background: #2a3a58; }
#central QPushButton#record:checked { background: #7a1a26; color: #ffd9dc; border-color: #c62839; }
#central QPushButton:checked { background: #085041; color: #9fe1cb; border-color: #0f6e56; }
)";
}

namespace {
constexpr int kBoth = 2, kDiversity = 3;                // in the receiver menu, after MAIN and SUB
constexpr int kModes[] = {1, 2, 3, 7, 6, 9, 5, 4};      // K4 MD values, in menu order

// For each mode the widths to offer and the one to start with.
using Widths = std::pair<std::vector<int>, int>;
const std::map<int, Widths> &filterWidths()
{
    static const Widths voice{{1800, 2100, 2400, 2700, 3000, 3600}, 2700}, cw{{100, 250, 400, 500, 800, 1000}, 500},
        data{{250, 500, 1000, 2000, 3000, 4000}, 3000};
    static const std::map<int, Widths> all{{1, voice}, {2, voice}, {3, cw}, {7, cw}, {6, data}, {9, data},
        {4, {{9000, 12000, 15000}, 12000}}, {5, {{4000, 6000, 8000, 10000}, 6000}}};
    return all;
}
const Widths &filterWidths(int mode) { return filterWidths().at(mode); }

// Kinds of mode that each keep their own noise reduction, equalizer and squelch, as named in the settings.
constexpr const char *kNrKinds[] = {"voice", "cw", "data", "amfm"};
QString kindName(int kind)
{
    const QString names[] = {MainWindow::tr("voice"), MainWindow::tr("CW"), MainWindow::tr("data"), MainWindow::tr("AM and FM")};
    return names[kind];
}
int nrKind(int mode)        // -1 while the mode is not known
{
    switch (mode) {
    case 1: case 2: return 0;
    case 3: case 7: return 1;
    case 6: case 9: return 2;
    case 4: case 5: return 3;
    default: return -1;
    }
}
}

MainWindow::MainWindow(const QString &settingsFile)
    : m_settings(settingsFile.isEmpty() ? new QSettings : new QSettings(settingsFile, QSettings::IniFormat)),
      m_ownSettings(!settingsFile.isEmpty()), m_iq(new IqClient), m_conditioner(new IqConditioner), m_beacons(new BeaconMonitor), m_engine(new SpectrumEngine), m_audio(new AudioEngine),
      m_player(new IqPlayer), m_history(new IqHistory), m_recorder(new IqRecorder), m_audioRecorder(new AudioRecorder)
{
    setWindowTitle("shK4-IQ");
    m_skimmer = new SkimmerPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_skimmer);
    m_skimmer->hide();
    m_heardBy = new HeardByPanel(&m_spots, this);
    addDockWidget(Qt::RightDockWidgetArea, m_heardBy);
    m_heardBy->hide();
    m_pileup = new PileupPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_pileup);
    m_pileup->hide();
    m_memories = new MemoryPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_memories);
    m_memories->hide();
    m_activityPanel = new ActivityPanel(&m_activity, this);
    addDockWidget(Qt::BottomDockWidgetArea, m_activityPanel);
    m_activityPanel->hide();
    m_beaconPanel = new BeaconPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_beaconPanel);
    m_beaconPanel->hide();
    m_voice = new VoicePanel(this);
    addDockWidget(Qt::BottomDockWidgetArea, m_voice);
    m_voice->hide();
    connect(m_voice, &VoicePanel::closed, this, [this] { m_voiceButton->setChecked(false); });
    m_map = new MapPanel(&m_spots, this);
    addDockWidget(Qt::BottomDockWidgetArea, m_map);
    m_map->hide();
    m_clearPanel = new ClearPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_clearPanel);
    m_clearPanel->hide();
    m_messages = new MessagePanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_messages);
    m_messages->hide();
    m_stopSending = new QAction(this);
    m_stopSending->setShortcut(Qt::Key_Escape);
    m_stopSending->setShortcutContext(Qt::ApplicationShortcut);
    m_stopSending->setEnabled(false);
    addAction(m_stopSending);
    m_equalizer = new EqualizerPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_equalizer);
    m_equalizer->hide();
    m_scope = new AudioScope(this);
    addDockWidget(Qt::BottomDockWidgetArea, m_scope);
    m_scope->hide();
    auto *central = new QWidget;
    auto *column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    central->setObjectName("central");
    central->setAttribute(Qt::WA_StyledBackground);
    central->setStyleSheet(kStyle);
    buildSetup();
    buildDisplay();
    column->addWidget(buildHeader());
    m_alertBar = new QWidget;
    {
        auto *margin = new QVBoxLayout(m_alertBar);
        margin->setContentsMargins(10, 8, 10, 0);
        auto *frame = new QFrame;
        frame->setObjectName("alert");
        margin->addWidget(frame);
        auto *l = new QHBoxLayout(frame);
        l->setContentsMargins(12, 6, 10, 6);
        m_alertText = new QLabel;
        m_alertText->setTextFormat(Qt::PlainText);
        m_alertText->setWordWrap(true);
        auto *go = new QPushButton(tr("Tune there")), *close = new QPushButton(tr("Dismiss"));
        l->addWidget(m_alertText, 1);
        l->addWidget(go);
        l->addWidget(close);
        const auto next = [this] {
            if (!m_alerts.isEmpty()) m_alerts.removeFirst();
            showAlert();
        };
        connect(close, &QPushButton::clicked, this, next);
        connect(go, &QPushButton::clicked, this, [this, next] {
            if (!m_alerts.isEmpty() && tune(m_activeVfo, m_alerts.first().hz)) next();
        });
        m_alertTimer.setSingleShot(true);
        m_alertTimer.setInterval(3 * 60000);
        connect(&m_alertTimer, &QTimer::timeout, this, [this] { m_alerts.clear(); showAlert(); });
        connect(&m_spots, &SpotCenter::wantedHeard, this, [this](const WantedSpot &s) {
            m_alerts.prepend(s);
            if (m_alerts.size() > 10) m_alerts.removeLast();
            m_alertTimer.start();
            showAlert();
            const SpotSettings &v = m_spots.settings();
            const bool away = QApplication::applicationState() != Qt::ApplicationActive;
            if (v.alertSound) QApplication::beep();
            if (v.notify && away)
                m_notifier.show(QStringLiteral("%1 %2").arg(s.call).arg(bandOf(s.hz)),
                                tr("%1 on %2 kHz").arg(s.call, QString::number(double(s.hz) / 1000, 'f', 1)), s.detail, s.hz, false);
            QApplication::alert(this);
        });
        const auto comeForward = [this] {
            if (isMinimized()) showNormal();
            raise();
            activateWindow();
        };
        connect(&m_notifier, &Notifier::clicked, this, comeForward);
        connect(&m_notifier, &Notifier::tuneClicked, this, [this, comeForward](qint64 hz) {
            comeForward();
            if (!tune(m_activeVfo, hz)) return;
            erase_if(m_alerts, [hz](const WantedSpot &s) { return s.hz == hz; });
            showAlert();
        });
        m_alertBar->hide();
    }
    column->addWidget(m_alertBar);
    m_dsp = new DspPanel(this);
    connect(m_dsp, &DspPanel::switchSide, this, &MainWindow::switchDspSide);
    connect(m_dsp, &DspPanel::keepSide, this, [this] {
        m_alternate[size_t(m_nrKind)].reset();
        showDspComparison();
    });
    connect(m_dsp, &DspPanel::saveProfile, this, &MainWindow::saveDspProfile);
    connect(m_dsp, &DspPanel::deleteProfile, this, &MainWindow::deleteDspProfile);
    connect(m_dsp, &DspPanel::loadProfile, this, &MainWindow::loadDspProfile);
    connect(m_dsp, &DspPanel::changed, this, [this] {
        m_processing[size_t(m_nrKind)].advanced = m_dsp->values();
        applyAudio();
    });
    m_audioStrip = buildAudioStrip();
    column->addWidget(m_audioStrip);
    column->addWidget(buildPlaybackBar());
    m_split = new QSplitter(Qt::Vertical);
    m_split->setChildrenCollapsible(false);
    for (int i = 0; i < 2; ++i) {
        m_pan[i] = new PanadapterWidget(i ? "SUB" : "MAIN", kColors[i]);
        m_split->addWidget(m_pan[i]);
        connect(m_pan[i], &PanadapterWidget::notchClicked, this, &MainWindow::toggleNotch);
        connect(m_pan[i], &PanadapterWidget::menuRequested, this, &MainWindow::notchMenu);
        connect(m_pan[i], &PanadapterWidget::filterDragged, this, [this, i](int low, int high) {
            const auto [width, pitch] = radio().filterFor(i, low, high);
            changeFilter(i, width, pitch);
        });
        connect(m_pan[i], &PanadapterWidget::tuneRequested, this, [this, i](qint64 hz) { tune(i, hz); });
        connect(m_pan[i], &PanadapterWidget::stepRequested, this, [this, i](int steps) {
            const VfoState &v = radio().vfo[i];
            if (!v.hz) tune(i, 0);              // says why not
            else m_vfo[i]->nudge(qint64(steps) * (v.stepHz ? v.stepHz : 10));
        });
        connect(m_pan[i], &PanadapterWidget::clicked, this, [this, i](qint64 hz) {
            if (!m_playing) return listenAt(i, hz);
            if (tunePlayback(i, hz)) listenOnlyTo(i);
        });
    }
    m_pan[1]->hide();           // shown when SUB starts streaming
    column->addWidget(m_split, 1);
    for (int i = 0; i < 2; ++i) {
        m_decoded[i] = new DecodedLine(i ? "SUB" : "MAIN", kColors[i]);
        m_decoded[i]->hide();
        column->addWidget(m_decoded[i]);
    }
    setCentralWidget(central);

    buildMenu();
    connect(m_equalizer, &EqualizerPanel::closed, this, [this] { m_eqButton->setChecked(false); });
    connect(m_scope, &AudioScope::closed, this, [this] { m_scopeButton->setChecked(false); });
    connect(m_equalizer, &EqualizerPanel::changed, this, [this](const EqSettings &s) {
        m_soundFor[size_t(m_nrKind)].eq = s;
        showSound();
        applyAudio();
    });
    m_levelsGone.setSingleShot(true);
    m_levelsGone.setInterval(700);
    connect(&m_levelsGone, &QTimer::timeout, this, [this] {
        const QString why = audioOn() ? tr("No audio at the moment.") : tr("Audio is off: choose a receiver at the left of the audio strip.");
        m_equalizer->clearLevels(why);
        m_scope->clearLevels(why);
    });
    connect(m_messages, &MessagePanel::closed, this, [this] { m_messageButton->setChecked(false); });
    connect(m_messages, &MessagePanel::keyboardRequested, this, [this](const QString &text, bool live) {
        const bool accepted = !m_playing && (live ? m_cat.typeCw(text.at(0)) : m_cat.sendCw(text));
        m_messages->keyboardResult(accepted, text);
    });
    connect(m_messages, &MessagePanel::textRequested, this, [this](const QString &text) { if (!m_playing) tellRadio(m_cat.sendCw(text)); });
    connect(m_messages, &MessagePanel::voiceRequested, this, [this](int message) { if (!m_playing) tellRadio(m_cat.playVoice(message)); });
    connect(m_messages, &MessagePanel::testRequested, this, [this](bool on) { tellRadio(m_cat.setTxTest(on)); showMessages(); });
    connect(m_messages, &MessagePanel::recheckRequested, &m_cat, &CatClient::recheckSettings);
    connect(m_messages, &MessagePanel::stopRequested, this, &MainWindow::stopMessage);
    connect(m_stopSending, &QAction::triggered, this, &MainWindow::stopMessage);
    connect(&m_cat, &CatClient::confirmationChanged, this, &MainWindow::showMessages);
    connect(&m_cat, &CatClient::sendingChanged, this, [this](bool on, const QString &problem) {
        m_stopSending->setEnabled(on);
        if (!on && !problem.isEmpty()) m_messages->leaveLiveMode();
        m_messages->say(on ? tr("Sending. Esc or Stop ends it.") : problem);
        showMessages();
    });
    connect(m_memories, &MemoryPanel::closed, this, [this] { m_memoryButton->setChecked(false); });
    connect(m_memories, &MemoryPanel::storeRequested, this, &MainWindow::storeMemory);
    connect(m_memories, &MemoryPanel::recalled, this, &MainWindow::recall);
    connect(m_memories, &MemoryPanel::changed, this, [this] {
        m_memories->save(*m_settings);
        labelSpots();
    });
    connect(m_activityPanel, &ActivityPanel::closed, this, [this] { m_activityButton->setChecked(false); });
    connect(m_activityPanel, &ActivityPanel::tuneRequested, this, [this](qint64 hz) { tune(m_activeVfo, hz); });
    m_activityTimer.setInterval(3000);
    connect(&m_activityTimer, &QTimer::timeout, this, &MainWindow::showActivity);
    m_activitySaver.setInterval(5 * 60000);
    connect(&m_activitySaver, &QTimer::timeout, this, &MainWindow::saveActivity);
    m_activitySaver.start();
    connect(m_beaconPanel, &BeaconPanel::closed, this, [this] { m_beaconButton->setChecked(false); });
    connect(m_beaconPanel, &BeaconPanel::tuneRequested, this, [this](qint64 hz) {
        stopStepping(false);
        tune(m_activeVfo, hz);
    });
    connect(m_beaconPanel, &BeaconPanel::stepRequested, this, [this](bool on) {
        if (on) startStepping();
        else stopStepping(true);
    });
    connect(m_beacons, &BeaconMonitor::reported, this, [this](const BeaconReport &r) {
        if (m_playing) return;                              // it was still under way
        m_beaconPanel->add(r);
        followBeacons();
    });
    m_beaconTimer.setInterval(500);
    connect(&m_beaconTimer, &QTimer::timeout, this, &MainWindow::followBeacons);
    connect(m_map, &MapPanel::closed, this, [this] { m_mapButton->setChecked(false); });
    connect(m_map, &MapPanel::locatorChanged, &m_spots, &SpotCenter::setLocator);
    connect(m_map, &MapPanel::tuneRequested, this, [this](qint64 hz) { tune(m_activeVfo, hz); });
    connect(m_clearPanel, &ClearPanel::closed, this, [this] { m_clearButton->setChecked(false); });
    connect(m_clearPanel, &ClearPanel::tuneRequested, this, [this](qint64 hz) {
        const RadioState s = radio();
        if (!tune(m_activeVfo, hz) || m_playing) return;
        if (s.txVfo() != m_activeVfo) statusBar()->showMessage(s.split ? tr("Split is on: the K4 transmits on VFO B.") : tr("The K4 transmits on VFO A."), 6000);
        else if (s.xit && s.vfo[m_activeVfo].ritHz) statusBar()->showMessage(tr("XIT is on: the K4 transmits beside that frequency."), 6000);
    });
    m_clearTimer.setInterval(1000);
    connect(&m_clearTimer, &QTimer::timeout, this, &MainWindow::findClear);
    connect(m_pileup, &PileupPanel::closed, this, [this] { m_pileupButton->setChecked(false); });
    connect(m_pileup, &PileupPanel::callRequested, this, &MainWindow::callOn);
    connect(m_pileup, &PileupPanel::resetRequested, this, [this] {
        m_tracker.reset();
        followPileup();
    });
    connect(m_heardBy, &HeardByPanel::closed, this, [this] { m_heardButton->setChecked(false); });
    const auto count = [this] {
        const auto n = m_spots.ownReports().size();
        m_heardButton->setText(n ? tr("Heard by  %1").arg(n) : tr("Heard by"));
    };
    connect(&m_spots, &SpotCenter::reportsChanged, this, count);
    connect(m_heardBy, &HeardByPanel::aged, this, count);
    connect(m_skimmer, &SkimmerPanel::closed, this, [this] { m_skimList->setChecked(false); });
    // RTTY tuned by its mark, or PSK31 by its middle, is out of the passband of the app's own DATA mode, which is USB.
    const auto ownHz = [](const SkimmerSpot &s) { return s.tuneHz() - dataPitch(s.mode); };
    connect(m_skimmer, &SkimmerPanel::tuneRequested, this, [this](const SkimmerSpot &s) {
        if (m_playing) return;                              // the click before did it
        if (const int i = receiverFor(s.tuneHz()); i >= 0) tune(i, s.tuneHz());
    });
    connect(m_skimmer, &SkimmerPanel::listenRequested, this, [this, ownHz](const SkimmerSpot &s) {
        const qint64 hz = ownHz(s);
        const int i = receiverFor(hz), mode = s.mode == SkimMode::Cw ? 3 : 6;
        if (m_playing && i >= 0 && tunePlayback(i, hz)) {
            listenOnlyTo(i);
            if (i == playbackVfo() || listeningTo(i)) setPlaybackMode(i, mode, mode == 3 ? 500 : filterWidths(mode).second);
            return;
        }
        if (i < 0 || !audioOn() || followsRadio()) return;
        m_mode->setCurrentIndex(m_mode->findData(mode));
        listenAt(i, hz);
    });
    m_skimmer->setNeed([this](const SkimmerSpot &s) { return m_spots.need(s.call, s.hz, SpotFilter::modeOf(s)).what(s.hz, SpotFilter::modeOf(s)); });
    connect(&m_spots.log(), &LogBook::changed, this, [this] {
        m_skimmer->showNeeds(m_spots.log().isLoaded());
        labelSpots();
    });
    connect(m_skimmer, &SkimmerPanel::spotsChanged, this, [this](const QList<SkimmerSpot> &spots) {
        m_heard = spots;
        m_skim->setText(spots.isEmpty() ? tr("Skimmer") : tr("Skimmer  %1").arg(spots.size()));
        if (m_spotsLive) m_spots.offer(spots);
        followPileup();
        labelSpots();
        showDecoded();
    });
    m_labelTimer.setInterval(2000);     // cluster spots arrive in bursts
    connect(&m_labelTimer, &QTimer::timeout, this, &MainWindow::labelSpots);

    m_streamLabel = new QLabel;
    m_catLabel = new QLabel(tr("CAT off"));
    m_pulseLabel = new QLabel;
    statusBar()->addPermanentWidget(m_pulseLabel);
    m_audioLabel = new QLabel(tr("Audio off"));
    statusBar()->addPermanentWidget(m_audioLabel);
    statusBar()->addPermanentWidget(m_streamLabel);
    statusBar()->addPermanentWidget(m_catLabel);

    m_iq->moveToThread(&m_worker);
    m_conditioner->moveToThread(&m_worker);
    m_engine->moveToThread(&m_worker);
    m_beacons->moveToThread(&m_worker);
    m_voice->reader()->moveToThread(&m_worker);
    m_audio->moveToThread(&m_worker);
    m_player->moveToThread(&m_worker);
    m_history->moveToThread(&m_worker);
    m_recorder->moveToThread(&m_disk);
    m_audioRecorder->moveToThread(&m_disk);
    connect(&m_worker, &QThread::finished, m_player, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_history, &QObject::deleteLater);
    connect(m_player, &IqPlayer::streamReset, m_conditioner, &IqConditioner::discard);
    connect(m_player, &IqPlayer::streamReset, m_audio, &AudioEngine::stop);
    connect(m_player, &IqPlayer::ended, m_conditioner, &IqConditioner::drain);
    connect(m_player, &IqPlayer::ended, this, [this] { if (m_replaying) closePlayback(true); });
    connect(m_history, &IqHistory::kept, this, [this](double seconds) { m_kept = seconds; });
    connect(&m_cat, &CatClient::stateChanged, m_history, &IqHistory::setState);
    connect(m_recorder, &IqRecorder::saved, this, [this](const QString &path, const QString &problem) {
        m_browser->refresh();
        if (problem.isEmpty()) statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 8000);
        else QMessageBox::warning(this, tr("Replay"), tr("Not saved: %1").arg(problem));
    });
    connect(&m_disk, &QThread::finished, m_recorder, &QObject::deleteLater);
    connect(&m_disk, &QThread::finished, m_audioRecorder, &QObject::deleteLater);
    connect(m_player, &IqPlayer::frameReceived, m_conditioner, &IqConditioner::process);
    connect(m_player, &IqPlayer::stateChanged, this, [this](const RadioState &s) {
        if (!m_playing) return;
        m_recorded = s;
        updatePlayback();
    });
    connect(m_player, &IqPlayer::opened, this, [this](double duration, const QDateTime &made) {
        m_duration = duration;
        m_bookmark->setEnabled(!m_playPath.isEmpty());
        m_position->setMaximum(std::max(1, int(duration * 10)));
        if (made.isValid()) m_playedName->setText(m_playedName->text() + "    " + QLocale().toString(made.toLocalTime(), QLocale::ShortFormat));
    });
    connect(m_player, &IqPlayer::failed, this, [this](const QString &message) {
        closePlayback(true);
        QMessageBox::warning(this, tr("Playback"), message);
    });
    connect(m_player, &IqPlayer::positionChanged, this, [this](double at) {
        m_playedMs = int(at * 1000);
        m_bookmark->setEnabled(!m_playPath.isEmpty() && at < m_duration);
        const auto text = [](double s) { return QStringLiteral("%1:%2").arg(int(s) / 60).arg(int(s) % 60, 2, 10, QChar('0')); };
        m_time->setText(tr("%1 / %2").arg(text(at), text(m_duration)));
        if (m_position->isSliderDown()) return;
        const QSignalBlocker quiet(m_position);
        m_position->setValue(int(at * 10));
    });
    connect(m_player, &IqPlayer::playingChanged, this, [this](bool on) {
        m_paused = !on;
        m_playPause->setText(on ? tr("Pause") : tr("Play"));
        refreshPanels();
    });
    connect(m_iq, &IqClient::frameReceived, m_recorder, [this](const IqFramePtr &f) {
        m_iqQueue.post(m_recorder, &IqRecorder::process, f,
                       f->raw.capacity() + qint64(f->samples.capacity() * sizeof(std::complex<float>)));
    }, Qt::DirectConnection);
    connect(&m_cat, &CatClient::stateChanged, this, [this](const RadioState &s) {
        m_iqQueue.post(m_recorder, &IqRecorder::setState, s, sizeof(s));
    });
    connect(m_recorder, &IqRecorder::progress, this, [this](double seconds, qint64 bytes) {
        if (m_recording == Capture::Recording)
            m_record->setText(tr("● %1:%2  %3").arg(int(seconds) / 60).arg(int(seconds) % 60, 2, 10, QChar('0'))
                                  .arg(QLocale().formattedDataSize(bytes, 0, QLocale::DataSizeSIFormat)));
    });
    connect(m_recorder, &IqRecorder::stopped, this, [this](const QString &path, const QString &problem) {
        m_iqQueue.setActive(false);
        m_recording = Capture::Idle;
        m_record->setEnabled(true);
        m_record->setChecked(false);
        m_record->setText(tr("Record"));
        m_browser->writing(path, false);
        if (problem.isEmpty()) statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 8000);
        else QMessageBox::warning(this, tr("Recording"), tr("Recording stopped: %1").arg(problem));
    });
    connect(m_audio, &AudioEngine::audioReady, m_audioRecorder, [this](const AudioBlockPtr &block) {
        m_audioQueue.post(m_audioRecorder, &AudioRecorder::process, block,
                          qint64((block->heard.capacity() + block->plain.capacity()) * sizeof(Stereo)));
    }, Qt::DirectConnection);
    connect(m_audioRecorder, &AudioRecorder::progress, this, [this](double seconds, qint64) {
        if (m_recordingAudio == Capture::Recording)
            m_recordAudio->setText(tr("● %1:%2").arg(int(seconds) / 60).arg(int(seconds) % 60, 2, 10, QChar('0')));
    });
    connect(m_audioRecorder, &AudioRecorder::stopped, this, [this](const QString &path, const QString &problem) {
        m_audioQueue.setActive(false);
        m_recordingAudio = Capture::Idle;
        m_recordAudio->setEnabled(true);
        m_recordAudio->setChecked(false);
        m_recordAudio->setText(tr("Record audio"));
        QMetaObject::invokeMethod(m_audio, [e = m_audio] { e->setTapped(false); });
        m_browser->writing(path, false);
        m_browser->writing(AudioRecorder::plainName(path), false);
        if (problem.isEmpty()) statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 8000);
        else QMessageBox::warning(this, tr("Record audio"), tr("Recording stopped: %1").arg(problem));
    });
    connect(&m_worker, &QThread::finished, m_iq, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_engine, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_beacons, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_voice->reader(), &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_audio, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_conditioner, &QObject::deleteLater);
    connect(m_iq, &IqClient::frameReceived, m_history, &IqHistory::process);
    connect(m_history, &IqHistory::frameReceived, m_conditioner, &IqConditioner::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_engine, &SpectrumEngine::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_audio, &AudioEngine::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_beacons, &BeaconMonitor::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_voice->reader(), &VoiceReader::process);
    m_voice->setKnown([this](const QString &call) { return m_skimmer->callsigns().contains(call); });
    connect(m_conditioner, &IqConditioner::frameReady, m_skimmer->skimmer(), &CwSkimmer::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_skimmer->digital(), &DigitalSkimmer::process);
    connect(m_conditioner, &IqConditioner::pulseRate, this, [this](int n) {
        m_pulseLabel->setText((m_wnbLevels[0] >= 0 || m_wnbLevels[1] >= 0) ? tr("WNB %1 pulses/s").arg(n) : QString());
    });
    connect(m_audio, &AudioEngine::tonesChanged, this, [this](int channel, const QList<qint64> &carriers, qint64 peakHz) {
        m_pan[channel]->setTones(carriers, peakHz);
        m_tones[channel] = {carriers, peakHz};
    });
    connect(m_audio, &AudioEngine::levelsChanged, this, [this](int channel, const AudioLevels &l) {
        if (!audioOn() || (channel != playbackVfo() && listeningTo(playbackVfo()))) return;     // the one the menus are for
        const Sound &s = m_soundFor[size_t(m_nrKind)];
        m_equalizer->setLevels(l, s.squelch, s.squelchDb);
        m_scope->show(channel, l, tuningOf(channel), m_notches, m_tones[channel].carriers, m_tones[channel].peakHz);
        m_levelsGone.start();
    });
    connect(m_audio, &AudioEngine::nullEnded, this, [this] {
        if (!m_null->isChecked()) return;
        m_null->setChecked(false);
        statusBar()->showMessage(tr("The null no longer fits after tuning or a pause. Press Null again."), 4000);
    });
    connect(m_audio, &AudioEngine::statusChanged, m_audioLabel, &QLabel::setText);
    connect(&m_devices, &QMediaDevices::audioOutputsChanged, this, [this] {
        fillDevices();
        // Reopen, so a new system default or a replugged device takes over.
        QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);
        applyAudio();
    });
    connect(m_engine, &SpectrumEngine::rowReady, this, [this](const SpectrumRowPtr &row) {
        if (!streaming()) return;    // late rows after Disconnect
        if (m_pan[row->channel]->isHidden()) {
            m_pan[row->channel]->show();
            m_split->setSizes({10000, 10000});      // share the height equally
        }
        m_pan[row->channel]->addRow(row);
        // Not from a replay, nor the last rows of one: what is heard now is what counts.
        if (!m_replaying && (m_playing || std::abs(QDateTime::currentMSecsSinceEpoch() - row->utcMs) < 5000)) {
            ClearFrequency &c = m_clear[row->channel];
            if (c.add(*row) && !m_playing) m_activity.add(row->utcMs, c.firstHz(), ClearFrequency::kCell, c.over(), c.heard());
        }
        m_spanCenter[row->channel] = row->centerHz;
        m_spanRate[row->channel] = row->rate;
        keepInBand(row->channel);
        if (m_playing) {
            // Recorded without CAT: start in the middle. Not at once: a live row may still be under way.
            if (m_asRecorded && m_playedMs > 300 && !m_recorded.vfo[row->channel].hz) leaveRecordedTuning();
            return;
        }
        // Retuned to another band while listening on the PC: start at the center.
        qint64 &hz = m_listenHz[row->channel];
        if (std::abs(hz - row->centerHz) > row->rate / 2) {
            hz = row->centerHz;
            if (!followsRadio()) applyAudio();
        }
    });
    connect(m_iq, &IqClient::stateChanged, this, &MainWindow::onIqState);
    connect(m_iq, &IqClient::failed, this, &MainWindow::onIqFailed);
    connect(m_iq, &IqClient::authenticated, this, [this](const QByteArray &cert) {
        m_settings->setValue(certKey(), cert.toHex());
        storePassword();
    });
    connect(m_iq, &IqClient::statsUpdated, this, [this](double mbps, quint64 dropped, quint64 clipped) {
        m_streamLabel->setText(tr("%1 Mbps    Dropped %2    Clipped %3")
                                   .arg(mbps, 0, 'f', 2).arg(dropped).arg(clipped));
    });
    connect(&m_cat, &CatClient::onlineChanged, this,
            [this](bool, const QString &message) { m_catLabel->setText(message); showConnection(); applyAudio(); showMessages(); });
    connect(&m_cat, &CatClient::stateChanged, this, [this](const RadioState &s) {
        // Whoever answers a call wants to hear what comes back.
        const bool begins = s.transmitting && !m_wasSending;
        m_wasSending = s.transmitting;
        if (m_replaying && begins) {
            closePlayback(true);
            statusBar()->showMessage(tr("Back to live, as the K4 is transmitting"), 4000);
        } else if (!m_playing) {
            onRadioState(s);
        }
    });
    auto *tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, &MainWindow::refreshPanels);
    tick->start(500);

    m_worker.setObjectName("iq");
    m_worker.start();
    m_disk.setObjectName("recorder");
    m_disk.start();
    loadSettings();
    applyLayout();
    applyDisplay();
    applyAnalysis();
    onRadioState({});
    applyAudio();
}

MainWindow::~MainWindow()
{
    // The panel closes itself after the members here are gone.
    m_skimmer->disconnect(this);
    m_labelTimer.stop();
    m_recorder->disconnect(this);
    m_audioRecorder->disconnect(this);
    m_iqQueue.setActive(false);
    m_audioQueue.setActive(false);
    QMetaObject::invokeMethod(m_iq, &IqClient::stop, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(m_player, &IqPlayer::close, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(m_recorder, &IqRecorder::stop, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(m_audioRecorder, &AudioRecorder::stop, Qt::BlockingQueuedConnection);

    QMetaObject::invokeMethod(m_audio, &AudioEngine::stop, Qt::BlockingQueuedConnection);
    m_worker.quit();
    m_worker.wait();
    m_disk.quit();
    m_disk.wait();
}

void MainWindow::buildSetup()
{
    m_setup = new QDialog(this);
    m_setup->setWindowTitle(tr("Setup"));
    m_host = new QLineEdit;
    m_host->setObjectName("radioHost");
    m_host->setPlaceholderText(tr("K4 address"));
    m_host->setMinimumWidth(240);
    m_iqPort = new QSpinBox;
    m_iqPort->setObjectName("radioIqPort");
    m_catPort = new QSpinBox;
    m_catPort->setObjectName("radioCatPort");
    for (auto *p : {m_iqPort, m_catPort}) {
        p->setRange(1, 65535);
        p->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }
    m_password = new QLineEdit;
    m_password->setObjectName("radioPassword");
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setPlaceholderText(tr("IQ password"));
    m_password->setToolTip(tr("Set on the K4 under Fn → IQ → Setup → Access / Password"));
    m_useCat = new QCheckBox(tr("Read and tune the VFOs (CAT)"));
    m_device = new QComboBox;
    fillDevices();
    auto *form = new QFormLayout(m_setup);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->addRow(tr("Connection"), buildProfiles());
    form->addRow(tr("K4 address"), m_host);
    form->addRow(tr("Password"), m_password);
#ifdef HAVE_KEYCHAIN
    m_remember = new QCheckBox(tr("Remember the password"));
    m_remember->setToolTip(tr("Store the password after login. Uncheck to delete the saved password for this address."));
    form->addRow(QString(), m_remember);
#endif
    m_autoConnect = new QCheckBox(tr("Connect when the app opens"));
    form->addRow(QString(), m_autoConnect);
#ifdef HAVE_KEYCHAIN
    // It needs the password, which is otherwise stored only at login.
    bindPasswordOptions(m_remember, m_autoConnect, m_host, [this](const QString &key) {
        m_connectAtStart = false;
        auto *job = new QKeychain::DeletePasswordJob("com.aa5sh.shk4iq", this);
        job->setKey(key);
        connect(job, &QKeychain::Job::finished, this, [this, job] {
            if (job->error() && job->error() != QKeychain::EntryNotFound)
                QMessageBox::warning(m_setup, tr("Saved password"), tr("Could not remove the password for %1: %2").arg(job->key(), job->errorString()));
            else statusBar()->showMessage(tr("Removed saved password for %1").arg(job->key()), 6000);
        });
        job->start();
    });
    connect(m_remember, &QCheckBox::clicked, this, [this](bool on) {
        rememberProfile(on);
    });
    connect(m_autoConnect, &QCheckBox::clicked, this, [this](bool on) {
        if (on) rememberProfile(true);
    });
    connect(m_remember, &QCheckBox::toggled, this, [this](bool on) {
        if (on && m_iqState == IqClient::State::Streaming) storePassword();
    });
#endif
    form->addRow(tr("IQ port"), m_iqPort);
    form->addRow(QString(), m_useCat);
    form->addRow(tr("CAT port"), m_catPort);
    form->addRow(tr("Sound output"), m_device);
    m_alsoPlain = new QCheckBox(tr("Record audio without noise reduction too"));
    m_alsoPlain->setToolTip(tr("Record audio then writes a second file, in step with the first, to compare them"));
    form->addRow(QString(), m_alsoPlain);
    m_keep = new QComboBox;
    m_keep->addItem(tr("Nothing"), 0);
    for (const int minutes : {1, 3, 5, 10}) m_keep->addItem(minutes == 1 ? tr("The last minute") : tr("The last %1 minutes").arg(minutes), minutes);
    m_keep->setToolTip(tr("What Replay can go back over. It is kept in memory, not on the disk: about 90 MB a minute for\n"
                          "both receivers at 192 kS/s and 16 bits, 140 MB at 24 bits, and at most 1 GB. It can take twice that while a replay is open."));
    connect(m_keep, &QComboBox::currentIndexChanged, this, [this] {
        QMetaObject::invokeMethod(m_history, [h = m_history, s = m_keep->currentData().toInt() * 60.] { h->keep(s); });
    });
    form->addRow(tr("Keep for Replay"), m_keep);
    auto *buttons = new QDialogButtonBox;
    m_setupConnect = buttons->addButton(tr("Connect"), QDialogButtonBox::AcceptRole);
    m_setupConnect->setDefault(true);
    buttons->addButton(QDialogButtonBox::Close);
    form->addRow(buttons);
    connect(m_setupConnect, &QPushButton::clicked, this, &MainWindow::toggleConnection);
    connect(buttons, &QDialogButtonBox::rejected, m_setup, [this] { saveSettings(); m_setup->hide(); });
    connect(m_device, &QComboBox::currentIndexChanged, this, &MainWindow::applyAudio);
}

void MainWindow::showSetup()
{
    m_setup->show();
    m_setup->raise();
    m_setup->activateWindow();
    (m_host->text().trimmed().isEmpty() ? m_host : m_password)->setFocus();
}

void MainWindow::buildDisplay()
{
    m_display = new QFrame(this, Qt::Popup);
    m_display->setAttribute(Qt::WA_NoMouseReplay);      // so its button closes it too
    m_display->setFrameShape(QFrame::StyledPanel);
    m_fftSize = new QComboBox;
    for (int n = 1024; n <= 32768; n *= 2) m_fftSize->addItem(QString::number(n), n);
    m_speed = new QComboBox;
    for (int r : {10, 20, 30, 60}) m_speed->addItem(tr("%1 rows/s").arg(r), r);
    m_average = slider(0, 95, 60, tr("Trace averaging"));
    m_autoFloor = new QCheckBox(tr("Follow the noise floor"));
    m_floor = slider(-170, -20, -110, tr("Level at the bottom of the display, dB"));
    m_range = slider(20, 120, 60, tr("Displayed range, dB"));
    for (auto *s : {m_average, m_floor, m_range}) s->setFixedWidth(180);
    m_theme = new QComboBox;
    m_theme->setIconSize({56, 12});
    const QStringList themes = PanadapterWidget::themes();
    for (int i = 0; i < themes.size(); ++i)
        m_theme->addItem(QIcon(PanadapterWidget::themeSample(i, {112, 24})), themes[i], themes[i]);
    connect(m_theme, &QComboBox::currentIndexChanged, this, &MainWindow::applyDisplay);
    m_snap = new QCheckBox(tr("Snap clicks to signals"));
    m_snap->setToolTip(tr("Tune exactly to the CW, SSB or AM signal that is clicked. The dotted line shows where that is.\n"
                          "Hold Option (Alt) to tune where the pointer is instead."));
    connect(m_snap, &QCheckBox::toggled, this, &MainWindow::applyAudio);
    m_plan = new QCheckBox(tr("Band plan (US)"));
    m_plan->setToolTip(tr("A strip under the frequencies with the CW, digital and phone segments.\n"
                          "It shows how the bands are used, not what your license allows."));
    connect(m_plan, &QCheckBox::toggled, this, &MainWindow::applyDisplay);
    m_times = new QCheckBox(tr("Times on the waterfall (UTC)"));
    connect(m_times, &QCheckBox::toggled, this, &MainWindow::applyDisplay);
    m_inBand = new QCheckBox(tr("Keep the span inside the band"));
    m_inBand->setToolTip(tr("Moves the middle of the K4's own panadapter, over CAT. A band that fits in the span is shown whole.\n"
                            "Otherwise the span stops at the edge of the band. K4-IQ must be set to Pan center."));
    connect(m_inBand, &QCheckBox::toggled, this, [this] { for (Slide &s : m_slide) s = {}; });
    m_peaks = new QComboBox;
    m_peaks->setToolTip(tr("A second line at the highest level each frequency has reached"));
    m_peaks->addItem(tr("Off"), 0);
    for (int s : {5, 30}) m_peaks->addItem(tr("%1 seconds").arg(s), s);
    m_peaks->addItem(tr("Until cleared"), DisplaySettings::kForever);
    connect(m_peaks, &QComboBox::currentIndexChanged, this, &MainWindow::applyDisplay);
    auto *clearPeaks = new QPushButton(tr("Clear peaks"));
    clearPeaks->setToolTip(tr("Start the peak line again from the present trace"));
    connect(clearPeaks, &QPushButton::clicked, this, [this] { for (auto *p : m_pan) p->clearPeaks(); });
    auto *peaks = new QHBoxLayout;
    peaks->addWidget(m_peaks, 1);
    peaks->addWidget(clearPeaks);
    auto *form = new QFormLayout(m_display);
    form->addRow(QString(), m_snap);
    form->addRow(QString(), m_plan);
    form->addRow(QString(), m_times);
    form->addRow(QString(), m_inBand);
    form->addRow(tr("Peak hold"), peaks);
    form->addRow(tr("Waterfall colors"), m_theme);
    form->addRow(tr("FFT size"), m_fftSize);
    form->addRow(tr("Speed"), m_speed);
    form->addRow(tr("Averaging"), m_average);
    form->addRow(tr("Range"), m_range);
    form->addRow(tr("Floor"), m_autoFloor);
    form->addRow(QString(), m_floor);
    for (auto *c : {m_fftSize, m_speed}) connect(c, &QComboBox::currentIndexChanged, this, &MainWindow::applyAnalysis);
    for (auto *s : {m_average, m_floor, m_range}) connect(s, &QSlider::valueChanged, this, &MainWindow::applyDisplay);
    connect(m_autoFloor, &QCheckBox::toggled, this, &MainWindow::applyDisplay);
}

QWidget *MainWindow::buildHeader()
{
    auto *w = new QWidget;
    auto *column = new QVBoxLayout(w);
    column->setContentsMargins(10, 8, 10, 0);
    column->setSpacing(8);

    auto *topRow = new QWidget;
    auto *top = new FlowLayout(topRow, 8);
    m_dot = new QLabel;
    m_dot->setFixedSize(10, 10);
    m_status = new QLabel;
    m_status->setObjectName("dim");
    m_txLabel = new QLabel(tr("TX"));
    m_connect = new QPushButton(tr("Connect"));
    m_record = toggle(tr("Record"), tr("Save the I/Q from the radio, everything in both spans, to play again later"));
    m_record->setObjectName("record");
    auto *play = new QPushButton(tr("Play…"));
    play->setToolTip(tr("Browse I/Q recordings, bookmarks and WAV files"));
    m_replay = new QPushButton(tr("Replay"));
    m_replay->setToolTip(tr("Hear the last half minute again, in both spans. Press again to go 10 seconds further back.\n"
                            "It works without having recorded, and the radio stays connected."));
    connect(m_replay, &QPushButton::clicked, this, &MainWindow::replay);
    connect(m_record, &QPushButton::clicked, this, &MainWindow::setRecording);
    connect(play, &QPushButton::clicked, this, &MainWindow::choosePlayback);
    m_skim = toggle(tr("Skimmer"), tr("Find and decode the CW, RTTY, PSK31, FT8 and FT4 in the span"));
    m_skimList = toggle(tr("List"), tr("Show or hide the skimmer's list. The skimmer goes on without it."));
    m_skimList->setChecked(true);
    m_skimList->hide();
    auto *spots = new QPushButton(tr("Spots…"));
    spots->setToolTip(tr("Connect DX clusters, and send all spots to your logger"));
    m_heardButton = toggle(tr("Heard by"), tr("Who hears you: the Reverse Beacon stations and people that reported your callsign in the last hour"));
    m_pileupButton = toggle(tr("Pileup"), tr("For a CW station working split: whom it answers, where they were, and where to call next"));
    m_memoryButton = toggle(tr("Memories"), tr("Frequencies to come back to, with their mode and filter"));
    m_clearButton = toggle(tr("Find clear"), tr("Where there is room to call CQ, in the mode of the chosen VFO"));
    m_voiceButton = toggle(tr("Voice text"), tr("What is said in SSB, AM and FM, written down on this computer"));
    m_activityButton = toggle(tr("Activity"), tr("When signals came up on the band over the last hours"));
    m_mapButton = toggle(tr("Map"), tr("Spots and the stations that hear you on a map of the world"));
    m_beaconButton = toggle(tr("Beacons"), tr("Which parts of the world you hear, from the NCDXF beacons"));
    m_messageButton = toggle(tr("Messages"), tr("Send CW texts and the K4's voice messages. This transmits, once allowed there."));
    m_displayButton = new QPushButton(tr("Display"));
    m_displayButton->setToolTip(tr("Spectrum and waterfall settings"));
    auto *setup = new QPushButton(tr("Setup…"));
    setup->setToolTip(tr("The radio's address and password, and the sound output"));
    m_controls = new QAction(tr("Show Controls"), this);
    m_controls->setCheckable(true);
    m_controls->setShortcut(Qt::CTRL | Qt::SHIFT | Qt::Key_C);
    auto *controls = toggle(tr("Controls"), tr("Show or hide the band buttons, audio strip and status bar.\n"
                                              "The window and full screen each remember their own choice."));
    connect(controls, &QPushButton::clicked, m_controls, &QAction::setChecked);
    connect(m_controls, &QAction::toggled, controls, &QPushButton::setChecked);
    top->add(FlowLayout::group({m_dot, m_status, m_connect, m_txLabel}, 8));
    // In groups, so that a small screen can have them on several lines.
    top->add(FlowLayout::group({m_record, play, m_replay, m_skim, m_skimList}, 8), true);
    top->add(FlowLayout::group({spots, m_heardButton, m_pileupButton, m_clearButton, m_voiceButton}, 8), true);
    top->add(FlowLayout::group({m_activityButton, m_mapButton, m_beaconButton, m_memoryButton, m_messageButton}, 8), true);
    top->add(FlowLayout::group({m_displayButton, setup, controls}, 8), true);
    m_topButtons = {{"list", m_skimList}, {"spots", spots}, {"heardBy", m_heardButton}, {"pileup", m_pileupButton}, {"findClear", m_clearButton}, {"voice", m_voiceButton},
                    {"activity", m_activityButton}, {"map", m_mapButton}, {"beacons", m_beaconButton}, {"memories", m_memoryButton}, {"messages", m_messageButton}};
    topRow->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(topRow, &QWidget::customContextMenuRequested, this, [this, topRow](QPoint at) { m_topMenu->popup(topRow->mapToGlobal(at)); });
    column->addWidget(topRow);

    auto *vfos = new QHBoxLayout;
    vfos->setSpacing(8);
    for (int i = 0; i < 2; ++i) {
        m_vfo[i] = new VfoPanel(i ? tr("B  SUB") : tr("A  MAIN"), kColors[i]);
        vfos->addWidget(m_vfo[i], 1);
        connect(m_vfo[i], &VfoPanel::activated, this, [this, i] { selectVfo(i); applyAudio(); showOffsets(); });
        connect(m_vfo[i], &VfoPanel::modeMenuRequested, this, [this, i](QPoint at) { modeMenu(i, at); });
        connect(m_vfo[i], &VfoPanel::filterMenuRequested, this, [this, i](QPoint at) { filterMenu(i, at); });
        connect(m_vfo[i], &VfoPanel::settingMenuRequested, this, [this, i](VfoPanel::Setting what, QPoint at) { settingMenu(i, what, at); });
        connect(m_vfo[i], &VfoPanel::tuneRequested, this, [this, i](qint64 hz) {
            if (!tune(i, hz)) m_vfo[i]->cancelTuning();
        });
    }
    column->addLayout(vfos);

    m_bandRow = new QWidget;
    auto *bandRow = new FlowLayout(m_bandRow, 6);
    auto *bandGroup = FlowLayout::group({}, 6);
    m_bands = new QButtonGroup(this);
    m_bands->setExclusive(false);       // the radio decides which one is lit
    for (int i = 0; i < kBandCount; ++i) {
        auto *b = toggle(kBands[i].name, tr("%1 meters, where you last were on it").arg(kBands[i].name));
        m_bands->addButton(b, i);
        bandGroup->layout()->addWidget(b);
    }
    bandRow->add(bandGroup);
    m_vfoTools = new QWidget;
    {
        auto *l = new QHBoxLayout(m_vfoTools);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(6);
        auto *swap = new QPushButton(tr("A/B")), *copy = new QPushButton(tr("A→B"));
        swap->setToolTip(tr("Swap the VFOs, with their mode and filter"));
        copy->setToolTip(tr("Copy VFO A to B, with its mode and filter"));
        m_splitButton = toggle(tr("Split"), tr("Receive on A and transmit on B"));
        m_rit = toggle(tr("RIT"), tr("Move the chosen VFO's receiver by the offset, without moving the transmitter"));
        m_xit = toggle(tr("XIT"), tr("Move the transmitter by the offset, without moving the receiver.\n"
                                     "The K4 uses the offset of the VFO it transmits on: B in split, otherwise A."));
        m_offset = new QSpinBox;
        m_offset->setRange(-9999, 9999);
        m_offset->setSingleStep(10);
        m_offset->setSuffix(tr(" Hz"));
        m_offset->setKeyboardTracking(false);
        m_offset->setToolTip(tr("RIT and XIT offset of the chosen VFO"));
        m_clearOffset = new QPushButton(tr("Clear"));
        m_clearOffset->setToolTip(tr("Set the offset to zero"));
        for (QWidget *c : std::initializer_list<QWidget *>{swap, copy, m_splitButton}) l->addWidget(c);
        l->addSpacing(8);
        for (QWidget *c : std::initializer_list<QWidget *>{m_rit, m_xit, m_offset, m_clearOffset}) l->addWidget(c);
        l->addSpacing(8);
        // The buttons light when the radio has done it.
        connect(swap, &QPushButton::clicked, this, [this] { tellRadio(m_cat.swapVfos()); });
        connect(copy, &QPushButton::clicked, this, [this] { tellRadio(m_cat.copyAToB()); });
        connect(m_splitButton, &QPushButton::clicked, this, [this](bool on) { tellRadio(m_cat.setSplit(on)); showOffsets(); });
        connect(m_rit, &QPushButton::clicked, this, [this](bool on) { tellRadio(m_cat.setRit(m_activeVfo, on)); showOffsets(); });
        connect(m_xit, &QPushButton::clicked, this, [this](bool on) { tellRadio(m_cat.setXit(on)); showOffsets(); });
        connect(m_offset, &QSpinBox::valueChanged, this, [this](int hz) { tellRadio(m_cat.setOffset(m_activeVfo, hz)); showOffsets(); });
        connect(m_clearOffset, &QPushButton::clicked, this, [this] { tellRadio(m_cat.setOffset(m_activeVfo, 0)); });
    }
    bandRow->add(m_vfoTools, true);
    m_sub = toggle(tr("SUB"), tr("Turn the K4's sub receiver on or off, together with its panadapter"));
    connect(m_sub, &QPushButton::clicked, this, [this](bool on) {
        m_sub->setChecked(radio().subShown());    // changes when the radio has done it
        if (m_playing || !m_cat.showSub(on)) tune(1, 0);             // says why not
    });
    auto *full = new QPushButton(tr("Full span"));
    full->setToolTip(tr("Undo zooming and panning"));
#ifdef Q_OS_MACOS
    const QString pointer = tr("\nTo zoom around the pointer, pinch or hold ⌘ and turn the wheel.");
#else
    const QString pointer = tr("\nTo zoom around the pointer, pinch or hold Ctrl and turn the wheel.");
#endif
    auto *out = new QPushButton(tr("Zoom −")), *in = new QPushButton(tr("Zoom +"));
    out->setToolTip(tr("Show twice as much of the spectrum and waterfall") + pointer);
    in->setToolTip(tr("Show half as much of the spectrum and waterfall, around where you listen") + pointer);
    connect(out, &QPushButton::clicked, this, [this] { for (auto *p : m_pan) p->zoomBy(2); });
    connect(in, &QPushButton::clicked, this, [this] { for (auto *p : m_pan) p->zoomBy(.5); });
    auto *span = new QPushButton(tr("Span"));
    span->setToolTip(tr("Show this much of the spectrum and waterfall, around where you listen"));
    m_spans = new QMenu(span);
    int key = Qt::Key_1;
    for (const int khz : {5, 10, 25, 50, 100})
        m_spans->addAction(tr("%1 kHz").arg(khz), QKeySequence(Qt::CTRL | Qt::Key(key++)), this,
                           [this, khz] { for (auto *p : m_pan) p->showSpan(khz * 1000.); });
    span->setMenu(m_spans);
    m_center = toggle(tr("Center"), tr("Keep each VFO in the middle of its spectrum. The spectrum and the waterfall, with its\n"
                                       "history, slide past as you tune."));
    connect(m_center, &QPushButton::toggled, this, &MainWindow::applyDisplay);
    bandRow->add(FlowLayout::group({m_sub, out, in, span, full, m_center}, 6));
    column->addWidget(m_bandRow);

    connect(m_connect, &QPushButton::clicked, this, [this] {
        const bool ready = !m_host->text().trimmed().isEmpty() && !m_password->text().isEmpty();
        if (m_iqState == IqClient::State::Stopped && !ready) showSetup();
        else toggleConnection();
    });
    connect(setup, &QPushButton::clicked, this, &MainWindow::showSetup);
    connect(spots, &QPushButton::clicked, this, &MainWindow::showSpots);
    connect(m_displayButton, &QPushButton::clicked, this, [this] {
        m_display->adjustSize();
        const QPoint corner = m_displayButton->mapToGlobal(QPoint(m_displayButton->width(), m_displayButton->height() + 4));
        m_display->move(corner - QPoint(m_display->width(), 0));
        m_display->show();
    });
    connect(m_skim, &QPushButton::toggled, this, [this](bool on) {
        m_skimmer->setOn(on);
        showTopButtons();
        m_skimmer->setVisible(on && m_skimList->isChecked());
        showDecoded();
    });
    connect(m_skimList, &QPushButton::toggled, this, [this](bool on) { m_skimmer->setVisible(on && m_skim->isChecked()); });
    connect(m_heardButton, &QPushButton::toggled, m_heardBy, &QDockWidget::setVisible);
    connect(m_messageButton, &QPushButton::toggled, this, [this](bool on) { m_messages->setVisible(on); showMessages(); });
    connect(m_memoryButton, &QPushButton::toggled, m_memories, &QDockWidget::setVisible);
    connect(m_mapButton, &QPushButton::toggled, m_map, &QDockWidget::setVisible);
    connect(m_beaconButton, &QPushButton::toggled, this, [this](bool on) {
        m_beaconPanel->setVisible(on);
        if (!on) stopStepping(true);
        applyBeacons();
    });
    connect(m_activityButton, &QPushButton::toggled, this, [this](bool on) {
        m_activityPanel->setVisible(on);
        if (on) m_activityTimer.start();
        else m_activityTimer.stop();
        showActivity();
    });
    connect(m_voiceButton, &QPushButton::toggled, this, [this](bool on) {
        m_voice->setVisible(on);
        m_voice->setOn(on);
        if (on) m_skimmer->callsigns().ensure();
        followVoice();
    });
    connect(m_clearButton, &QPushButton::toggled, this, [this](bool on) {
        m_clearPanel->setVisible(on);
        m_clearShown.clear();
        if (on) m_clearTimer.start();
        else m_clearTimer.stop();
        findClear();
    });
    connect(m_pileupButton, &QPushButton::toggled, this, [this](bool on) {
        m_pileup->setVisible(on);
        m_tracker.reset();
        followPileup();
        labelSpots();
        showDecoded();
    });
    connect(m_bands, &QButtonGroup::idClicked, this, &MainWindow::goToBand);
    connect(full, &QPushButton::clicked, this, [this] { for (auto *p : m_pan) p->showFullSpan(); });
    selectVfo(0);
    return w;
}

QWidget *MainWindow::buildAudioStrip()
{
    auto *outer = new QWidget;
    auto *margin = new QVBoxLayout(outer);
    margin->setContentsMargins(10, 8, 10, 8);
    auto *w = new QFrame;
    w->setObjectName("strip");
    margin->addWidget(w);
    auto *l = new FlowLayout(w, 14);
    l->setContentsMargins(10, 6, 10, 6);
    m_listen = new QComboBox;
    m_listen->addItem(tr("Audio off"), -1);
    m_listen->addItem("MAIN", 0);
    m_listen->addItem("SUB", 1);
    m_listen->addItem("MAIN + SUB", kBoth);
    m_listen->addItem(tr("Diversity"), kDiversity);
    m_listen->setToolTip(tr("Receiver to listen to. MAIN + SUB plays MAIN in the left ear and SUB in the right,\n"
                            "and the mode, filter and NR menus are then for the VFO you clicked last.\n"
                            "Diversity makes one signal of both, for two antennas on the same frequency."));
    m_null = toggle(tr("Null"), tr("In diversity: cancel what is in the filter now. Press it while only the noise is heard.\n"
                                   "It holds until you press it again or tune."));
    m_mute = toggle(tr("Mute"), tr("Silence the app without losing the volume setting"));
    m_volume = slider(0, 100, 40, tr("Volume"));
    m_recordAudio = toggle(tr("Record audio"), tr("Save what you hear to a sound file (WAV). The volume and Mute do not change it."));
    m_recordAudio->setObjectName("record");
    connect(m_recordAudio, &QPushButton::clicked, this, &MainWindow::setAudioRecording);
    m_nb = toggle(tr("NB"), tr("Noise blanker: cuts out clicks and line noise before the filters.\n"
                               "Works on the audio, not the spectrum."));
    m_nbLevel = slider(0, 100, 50, tr("Noise blanker level. Turn it down if strong signals sound rough"));
    m_wnb = toggle(tr("WNB"), tr("Wideband noise blanker: finds pulses across the whole span, even under strong signals,\n"
                                 "and repairs them before both the spectrum and the audio."));
    m_wnbLevel = slider(0, 100, 50, tr("Wideband blanker level"));
    m_autoNotch = toggle(tr("Notch"), tr("Automatic notch: removes steady carriers and whistles in SSB and AM.\n"
                                         "To notch something yourself, right-click or Shift-click it on the spectrum."));
    m_peak = toggle(tr("Peak"), tr("CW peak filter: lifts the station you are tuned to out of the noise and follows its pitch."));
    m_nr = new QComboBox;
    m_nr->setObjectName("noiseReduction");
    m_nr->setToolTip(tr("Noise reduction method. This and the strength are remembered separately\nfor voice, CW, data, and AM and FM. NNR uses separate speech and CW models\nand is bypassed in data modes."));
    for (NrMethod m : allNrMethods)
        if (NoiseReducer::available(m)) m_nr->addItem(NoiseReducer::label(m), int(m));
    m_strength = slider(0, 100, 25, tr("Noise reduction strength"));
    m_dfLimit = new QSpinBox;
    m_dfLimit->setObjectName("dfnrLimit");
    m_dfLimit->setRange(0, 100);
    m_dfLimit->setSuffix(tr(" dB"));
    m_dfLimit->setAccessibleName(tr("DFNR attenuation limit"));
    m_dfLimit->setToolTip(tr("Maximum noise attenuation. Try 20–30 dB for weak voices or 40 dB to start. Zero bypasses DFNR."));
    m_dfBeta = new QDoubleSpinBox;
    m_dfBeta->setObjectName("dfnrBeta");
    m_dfBeta->setRange(0, .30);
    m_dfBeta->setSingleStep(.01);
    m_dfBeta->setPrefix(tr("β "));
    m_dfBeta->setAccessibleName(tr("DFNR post-filter beta"));
    m_dfBeta->setToolTip(tr("Post-filter beta. Zero turns off extra filtering. Try 0.05–0.15 for residual noise."));
    m_dfLimit->setKeyboardTracking(false);
    m_dfBeta->setKeyboardTracking(false);
    m_eq = toggle(tr("EQ"), tr("Equalizer on or off. Each kind of mode has its own."));
    m_eqButton = toggle(tr("Adjust"), tr("Show the equalizer, with the levels of what you hear"));
    m_scopeButton = toggle(tr("Audio spectrum"), tr("Show the spectrum of what you hear, with the filter's edges and the notches"));
    m_squelch = toggle(tr("SQL"), tr("Squelch: silent until something rises out of the noise beside the filter.\n"
                                    "Each kind of mode has its own."));
    m_squelchLevel = slider(1, 30, 6, tr("Squelch level: how many dB over the noise opens it"));
    for (auto *s : {m_nbLevel, m_wnbLevel, m_strength, m_squelchLevel}) s->setFixedWidth(60);
    m_volume->setFixedWidth(70);
    m_sync = toggle(tr("Sync K4"), tr("Mode and filter are the K4's: change them here or on the radio and both follow.\n"
                                          "Off: click the spectrum to listen anywhere in it without retuning the radio."));
    // Scrolling past must not change the radio's mode.
    struct Menu : QComboBox { void wheelEvent(QWheelEvent *e) override { e->ignore(); } };
    m_mode = new Menu;
    for (int mode : kModes) m_mode->addItem(RadioState::modeName(mode), mode);
    m_mode->setToolTip(tr("Mode"));
    m_width = new Menu;
    m_mode->setObjectName("receiveMode");
    m_width->setObjectName("receiveWidth");
    m_width->setToolTip(tr("Filter width. Or drag an edge of the filter on the spectrum."));
    m_shift = new QSpinBox;
    m_shift->setObjectName("receiveShift");
    m_shift->setRange(0, 3000);
    m_shift->setSingleStep(50);
    m_shift->setPrefix(tr("Shift "));
    m_shift->setKeyboardTracking(false);
    m_shift->setToolTip(tr("Shift: the audio pitch at the center of the filter, in Hz.\n"
                           "Or drag the top of the filter on the spectrum."));
    l->add(FlowLayout::group({m_listen, m_null, m_volume, m_mute, m_recordAudio}, 8));
    l->add(FlowLayout::group({m_nb, m_nbLevel, m_wnb, m_wnbLevel}, 8));
    m_openDsp = new QPushButton(tr("DSP…"));
    m_openDsp->setObjectName("openDsp");
    m_openDsp->setToolTip(tr("Advanced DSP settings and A/B comparison for local audio"));
    connect(m_openDsp, &QPushButton::clicked, m_dsp, &DspPanel::present);
    l->add(FlowLayout::group({m_autoNotch, m_peak, m_openDsp}, 8));
    l->add(FlowLayout::group({new QLabel(tr("NR")), m_nr, m_strength, m_dfLimit, m_dfBeta}, 8));
    l->add(FlowLayout::group({m_eq, m_eqButton, m_squelch, m_squelchLevel}, 8));
    l->add(FlowLayout::group({m_scopeButton}, 8));
    l->add(FlowLayout::group({m_mode, m_width, m_shift, buildFilterButton(), m_sync}, 8), true);
    connect(m_eq, &QPushButton::toggled, this, [this](bool on) { m_soundFor[size_t(m_nrKind)].eq.on = on; showSound(); applyAudio(); });
    connect(m_eqButton, &QPushButton::toggled, this, [this](bool on) { m_equalizer->setVisible(on); watchLevels(); });
    connect(m_scopeButton, &QPushButton::toggled, this, [this](bool on) { m_scope->setVisible(on); watchLevels(); });
    connect(m_squelch, &QPushButton::toggled, this, [this](bool on) { m_soundFor[size_t(m_nrKind)].squelch = on; showSound(); applyAudio(); });
    connect(m_squelchLevel, &QSlider::valueChanged, this, [this](int db) {
        m_soundFor[size_t(m_nrKind)].squelchDb = db;
        showSound();
        applyAudio();
    });
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] {
        fillWidths();
        if (!followsRadio()) m_localPitch = 0;
        if (followsRadio()) changeMode(playbackVfo(), m_mode->currentData().toInt());
        else applyAudio();
    });
    connect(m_width, &QComboBox::currentIndexChanged, this, [this] {
        if (followsRadio()) changeFilter(playbackVfo(), m_width->currentData().toInt(), 0);
        else {
            m_localPitch = 0;
            applyAudio();
        }
    });
    connect(m_shift, &QSpinBox::valueChanged, this, [this](int hz) {
        if (followsRadio()) changeFilter(playbackVfo(), 0, hz);
        else {
            m_localPitch = hz;
            applyAudio();
        }
    });
    connect(m_null, &QPushButton::toggled, this, &MainWindow::applyAudio);
    connect(m_dfLimit, &QSpinBox::valueChanged, this, &MainWindow::applyAudio);
    connect(m_dfBeta, &QDoubleSpinBox::valueChanged, this, &MainWindow::applyAudio);
    for (auto *c : {m_listen, m_nr}) connect(c, &QComboBox::currentIndexChanged, this, &MainWindow::applyAudio);
    for (auto *b : {m_nb, m_mute, m_autoNotch, m_peak}) connect(b, &QPushButton::toggled, this, &MainWindow::applyAudio);
    for (auto *s : {m_nbLevel, m_strength, m_volume}) connect(s, &QSlider::valueChanged, this, &MainWindow::applyAudio);
    connect(m_wnb, &QPushButton::toggled, this, &MainWindow::applyAudio);
    connect(m_wnbLevel, &QSlider::valueChanged, this, &MainWindow::applyAudio);
    connect(m_sync, &QPushButton::toggled, this, [this](bool on) {
        m_localPitch = 0;
        // Start from where the radio is, so unticking changes nothing audible.
        const RadioState &r = radio();
        for (int i = 0; i < 2 && !on; ++i)
            if (r.vfo[i].hz) m_listenHz[i] = r.vfo[i].rxHz();
        if (const int i = playbackVfo(); !on && audioOn() && r.vfo[i].hz) {
            if (const int k = m_mode->findData(r.vfo[i].mode); k >= 0) m_mode->setCurrentIndex(k);
        }
        applyAudio();
    });
    fillWidths();
    return outer;
}

void MainWindow::saveWaterfall(int channel)
{
    // Freeze the image before opening the file picker. The receiver keeps running.
    const auto image = m_pan[channel]->snapshot();
    if (image.isNull()) {
        statusBar()->showMessage(tr("No waterfall data for this receiver yet"), 5000);
        return;
    }
    const auto stamp = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss'Z'");
    const auto name = QStringLiteral("shK4-IQ-%1-%2.png").arg(image.text("Receiver"), stamp);
    const QDir dir(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    const auto path = QFileDialog::getSaveFileName(this, tr("Save waterfall"), dir.filePath(name), tr("PNG images (*.png)"));
    if (path.isEmpty()) return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit())
        QMessageBox::warning(this, tr("Save waterfall"), tr("Could not save %1. %2").arg(path, file.errorString()));
    else statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 5000);
}

void MainWindow::buildMenu()
{
    // Not "View": macOS adds a full-screen item of its own to a menu of that name.
    QMenu *menu = menuBar()->addMenu(tr("Display"));
    menu->addAction(m_controls);
    menu->addAction(tr("Advanced DSP…"), m_dsp, &DspPanel::present);
    buildDiagnostics(menu);
    buildUpdates();
    auto *capture = menu->addMenu(tr("Save Waterfall"));
    for (int i = 0; i < 2; ++i) {
        auto *save = capture->addAction(i ? tr("SUB…") : tr("MAIN…"), this, [this, i] { saveWaterfall(i); });
        connect(capture, &QMenu::aboutToShow, this, [this, i, save] { save->setEnabled(!m_pan[i]->isHidden()); });
    }

    auto *layout = menu->addMenu(tr("Spectrum and Waterfall"));
    auto *ratios = new QActionGroup(layout);
    const int saved = m_settings->value("spectrumPercent", 40).toInt();
    for (int percent : {20, 30, 40, 50, 60, 70, 80}) {
        auto *a = layout->addAction(tr("%1% spectrum / %2% waterfall").arg(percent).arg(100 - percent));
        ratios->addAction(a);
        a->setCheckable(true);
        if (percent == saved) m_spectrumPercent = saved;
        a->setChecked(percent == m_spectrumPercent);
        connect(a, &QAction::triggered, this, [this, percent] {
            m_spectrumPercent = percent;
            m_settings->setValue("spectrumPercent", percent);
            applyDisplay();
        });
    }
    layout->addSeparator();
    auto *side = layout->addAction(tr("MAIN and SUB side by side"));
    side->setCheckable(true);
    connect(side, &QAction::toggled, this, [this](bool on) {
        m_split->setOrientation(on ? Qt::Horizontal : Qt::Vertical);
        m_split->setSizes({10000, 10000});
        m_settings->setValue("sideBySide", on);
    });
    side->setChecked(m_settings->value("sideBySide", false).toBool());
    const auto mirror = [this, menu](const QString &text, QKeySequence keys, QPushButton *button) {
        QAction *a = menu->addAction(text, keys, button, &QPushButton::click);
        a->setCheckable(true);
        a->setChecked(button->isChecked());
        connect(button, &QPushButton::toggled, a, &QAction::setChecked);
        return a;
    };
    mirror(tr("Skimmer"), Qt::CTRL | Qt::SHIFT | Qt::Key_K, m_skim);
    QAction *list = mirror(tr("Skimmer List"), Qt::CTRL | Qt::SHIFT | Qt::Key_L, m_skimList);
    list->setEnabled(false);
    connect(m_skim, &QPushButton::toggled, list, &QAction::setEnabled);
    menu->addAction(tr("Spots…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), this, &MainWindow::showSpots);
    mirror(tr("Heard By"), Qt::CTRL | Qt::SHIFT | Qt::Key_H, m_heardButton);
    mirror(tr("Equalizer"), Qt::CTRL | Qt::SHIFT | Qt::Key_E, m_eqButton);
    mirror(tr("Audio Spectrum"), Qt::CTRL | Qt::SHIFT | Qt::Key_U, m_scopeButton);
    mirror(tr("Pileup"), Qt::CTRL | Qt::SHIFT | Qt::Key_P, m_pileupButton);
    mirror(tr("Find Clear"), Qt::CTRL | Qt::SHIFT | Qt::Key_F, m_clearButton);
    mirror(tr("Voice Text"), Qt::CTRL | Qt::SHIFT | Qt::Key_T, m_voiceButton);
    mirror(tr("Band Activity"), Qt::CTRL | Qt::SHIFT | Qt::Key_A, m_activityButton);
    mirror(tr("Spot Map"), Qt::CTRL | Qt::SHIFT | Qt::Key_G, m_mapButton);
    mirror(tr("Beacons"), Qt::CTRL | Qt::SHIFT | Qt::Key_B, m_beaconButton);
    mirror(tr("Memories"), Qt::CTRL | Qt::SHIFT | Qt::Key_Y, m_memoryButton);
    menu->addAction(tr("Store in Memories"), QKeySequence(Qt::CTRL | Qt::Key_D), this, &MainWindow::storeMemory);
    mirror(tr("Messages"), Qt::CTRL | Qt::SHIFT | Qt::Key_M, m_messageButton);
    menu->addAction(tr("Replay"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R), this, &MainWindow::replay);
    menu->addAction(tr("Zoom In"), this, [this] { for (auto *p : m_pan) p->zoomBy(.5); })
        ->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_Equal)});     // with or without Shift
    menu->addAction(tr("Zoom Out"), QKeySequence(Qt::CTRL | Qt::Key_Minus), this, [this] { for (auto *p : m_pan) p->zoomBy(2); });
    menu->addMenu(tr("Span"))->addActions(m_spans->actions());
    menu->addAction(tr("Full Span"), QKeySequence(Qt::CTRL | Qt::Key_0), this, [this] { for (auto *p : m_pan) p->showFullSpan(); });
    mirror(tr("Keep VFO Centered"), Qt::CTRL | Qt::SHIFT | Qt::Key_V, m_center);
    menu->addSeparator();
    m_topMenu = menu->addMenu(tr("Buttons at the Top"));
    const QString names[] = {tr("Skimmer List"), tr("Spots"), tr("Heard By"), tr("Pileup"), tr("Find Clear"), tr("Voice Text"), tr("Band Activity"), tr("Spot Map"), tr("Beacons"), tr("Memories"), tr("Messages")};
    for (int i = 0; i < m_topButtons.size(); ++i) {
        m_topButtons[i].shown = m_topMenu->addAction(names[i]);
        m_topButtons[i].shown->setCheckable(true);
        connect(m_topButtons[i].shown, &QAction::toggled, this, &MainWindow::showTopButtons);
    }
    menu->addAction(tr("Full Screen"), QKeySequence(QKeySequence::FullScreen), this,
                    [this] { setWindowState(windowState() ^ Qt::WindowFullScreen); });
    menu->addAction(tr("Browse Recordings…"), this, &MainWindow::choosePlayback)->setProperty("editableShortcut", true);
    menu->addAction(tr("Connection Setup…"), this, &MainWindow::showSetup)->setProperty("editableShortcut", true);
    buildShortcuts(menu);
    connect(m_controls, &QAction::toggled, this, [this](bool on) {
        m_showControls[isFullScreen()] = on;
        applyLayout();
    });
    // While hidden, the status bar still comes up for as long as it has something to say.
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString &text) {
        statusBar()->setVisible(m_showControls[isFullScreen()] || !text.isEmpty());
    });
}

void MainWindow::showTopButtons()
{
    QHash<QWidget *, bool> any;
    for (const TopButton &b : m_topButtons) {
        const bool on = b.shown && b.shown->isChecked();
        b.button->setVisible(on && (b.button != m_skimList || m_skim->isChecked()));
        any[b.button->parentWidget()] |= on;
    }
    for (auto *b : {m_heardButton, m_activityButton}) b->parentWidget()->setVisible(any.value(b->parentWidget()));     // an empty group would leave a gap
}

QWidget *MainWindow::buildPlaybackBar()
{
    auto *outer = new QWidget;
    auto *margin = new QVBoxLayout(outer);
    margin->setContentsMargins(10, 0, 10, 0);
    m_playbackBar = new QFrame;
    m_playbackBar->setObjectName("playback");
    margin->addWidget(m_playbackBar);
    auto *l = new QHBoxLayout(m_playbackBar);
    l->setContentsMargins(10, 6, 10, 6);
    m_playPause = new QPushButton(tr("Pause"));
    m_position = new QSlider(Qt::Horizontal);
    m_position->setTracking(false);         // moves on release, not all the way there
    m_time = new QLabel;
    m_playedName = new QLabel;
    m_playedName->setObjectName("dim");
    m_playedName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_browser = new RecordingBrowser(this);
    connect(m_browser, &RecordingBrowser::playRequested, this, [this](const QString &path, int ms) {
        if (m_recording != Capture::Idle) {
            QMessageBox::information(m_browser, tr("Recording"), tr("Finish the I/Q recording before starting playback."));
            return;
        }
        m_browser->hide();
        playFrom(path, ms);
    });
    m_bookmark = new QPushButton(tr("Bookmark"));
    connect(m_bookmark, &QPushButton::clicked, this, [this] {
        const auto &v = m_played.vfo[playbackVfo()];
        const QString station = v.hz ? tr("%1 MHz %2").arg(double(v.rxHz()) / 1e6, 0, 'f', 6).arg(RadioState::modeName(v.mode)) : QString();
        m_browser->addBookmark(m_playPath, m_playedMs, station);
    });
    m_asRecordedButton = toggle(tr("As recorded"), tr("Tune where the radio was at the time. Off as soon as you tune or change mode."));
    connect(m_asRecordedButton, &QPushButton::clicked, this, [this](bool on) {
        if (!on) return leaveRecordedTuning();
        m_asRecorded = true;
        updatePlayback();
    });
    auto *close = new QPushButton(tr("Back to live"));
    m_saveReplay = new QPushButton(tr("Save"));
    m_saveReplay->setToolTip(tr("Keep all that Replay can go back over as a recording, to play again later"));
    connect(m_saveReplay, &QPushButton::clicked, this, &MainWindow::saveReplay);
    l->addWidget(m_playPause);
    l->addWidget(m_position, 1);
    l->addWidget(m_time);
    l->addSpacing(10);
    l->addWidget(m_playedName, 1);
    l->addWidget(m_bookmark);
    l->addWidget(m_asRecordedButton);
    l->addWidget(m_saveReplay);
    l->addWidget(close);
    connect(m_playPause, &QPushButton::clicked, this, [this] {
        QMetaObject::invokeMethod(m_player, m_paused ? &IqPlayer::play : &IqPlayer::pause);
    });
    connect(m_position, &QSlider::valueChanged, this, [this](int v) {
        restartSkimmer();
        QMetaObject::invokeMethod(m_player, [p = m_player, v] { p->seek(v / 10.); });
    });
    connect(close, &QPushButton::clicked, this, [this] { closePlayback(true); });
    m_playbackBar->hide();
    return outer;
}

QString MainWindow::recordingFolder() const
{
    const QString standard = QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/shK4-IQ";
    return m_settings->value("recordingFolder", standard).toString();
}

void MainWindow::setRecording(bool on)
{
    if (m_recording != (on ? Capture::Idle : Capture::Recording)) return;
    if (!on) {
        m_recording = Capture::Stopping;
        m_record->setEnabled(false);
        m_record->setText(tr("Stopping…"));
        m_iqQueue.setActive(false);
        QMetaObject::invokeMethod(m_recorder, &IqRecorder::stop);
        return;
    }
    if (m_playing || m_iqState != IqClient::State::Streaming) {
        m_record->setChecked(false);
        statusBar()->showMessage(m_replaying ? tr("Save keeps what is replayed. To record what comes in now, go back to live first.")
                                             : tr("Connect to the radio to record from it"), 4000);
        return;
    }
    const QDir folder(recordingFolder());
    folder.mkpath(".");
    const qint64 hz = m_spanCenter[0] ? m_spanCenter[0] : m_spanCenter[1];
    const QString name = QStringLiteral("%1 %2 MHz.k4iq").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HHmmss"))
                             .arg(double(hz) / 1e6, 0, 'f', 3);
    m_browser->writing(folder.filePath(name), true);
    m_recording = Capture::Recording;
    m_record->setChecked(true);
    QMetaObject::invokeMethod(m_recorder, [r = m_recorder, path = folder.filePath(name), s = m_cat.state()] { r->start(path, s); });
    m_iqQueue.setActive(true);
}

void MainWindow::setAudioRecording(bool on)
{
    if (m_recordingAudio != (on ? Capture::Idle : Capture::Recording)) return;
    if (!on) {
        m_recordingAudio = Capture::Stopping;
        m_recordAudio->setEnabled(false);
        m_recordAudio->setText(tr("Stopping…"));
        m_audioQueue.setActive(false);
        QMetaObject::invokeMethod(m_audioRecorder, &AudioRecorder::stop);
        return;
    }
    const auto refuse = [this](const QString &why) {
        m_recordAudio->setChecked(false);
        statusBar()->showMessage(why, 4000);
    };
    if (!audioOn()) return refuse(tr("Choose a receiver to listen to, to record it"));
    if (!m_playing && m_iqState != IqClient::State::Streaming) return refuse(tr("Connect to the radio to record its audio"));
    const QDir folder(recordingFolder());
    folder.mkpath(".");
    // Named after what is heard: with both receivers, the VFO clicked last.
    const int ch = listeningTo(m_activeVfo) ? m_activeVfo : 1 - m_activeVfo;
    const VfoState &v = radio().vfo[ch];
    const qint64 hz = followsRadio() ? v.rxHz() : m_listenHz[ch];
    const int mode = followsRadio() ? v.mode : m_mode->currentData().toInt();
    const QString name = QStringLiteral("%1 %2 MHz %3.wav").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HHmmss"))
                             .arg(double(hz) / 1e6, 0, 'f', 3).arg(RadioState::modeName(mode));
    m_browser->writing(folder.filePath(name), true);
    if (m_alsoPlain->isChecked()) m_browser->writing(AudioRecorder::plainName(folder.filePath(name)), true);
    m_recordingAudio = Capture::Recording;
    m_recordAudio->setChecked(true);
    QMetaObject::invokeMethod(m_audioRecorder, [r = m_audioRecorder, path = folder.filePath(name), both = m_alsoPlain->isChecked()] { r->start(path, both); });
    m_audioQueue.setActive(true);
    QMetaObject::invokeMethod(m_audio, [e = m_audio] { e->setTapped(true); });
}

void MainWindow::choosePlayback()
{
    m_browser->browse(recordingFolder(), m_playPath);
}

void MainWindow::playFile(const QString &path)
{
    playFrom(path, 0);
}

void MainWindow::playFrom(const QString &path, int ms)
{
    setAudioRecording(false);
    if (m_replaying) closePlayback(false);
    if (!m_playing) m_reconnect = m_iqState != IqClient::State::Stopped;
    if (m_reconnect && !m_playing) endConnection();
    m_connectAtStart = false;
    startPlayback(QFileInfo(path).completeBaseName());
    m_playPath = QFileInfo(path).absoluteFilePath();
    QMetaObject::invokeMethod(m_player, [p = m_player, path, ms] {
        p->open(path);
        if (ms > 0) p->seek(ms / 1000.);
    });
}

void MainWindow::replay()
{
    if (m_replaying) {
        const int to = std::max(0, m_playedMs / 100 - 100);
        restartSkimmer();
        QMetaObject::invokeMethod(m_player, [p = m_player, to] { p->seek(to / 10.); });
        return;
    }
    if (m_playing) {
        statusBar()->showMessage(tr("Go back to live first"), 4000);
        return;
    }
    if (m_kept < 2) {
        statusBar()->showMessage(m_keep->currentData().toInt() ? tr("Nothing to replay yet") : tr("Choose under Setup… how much to keep for Replay"), 4000);
        return;
    }
    setAudioRecording(false);
    m_reconnect = false;
    m_replaying = true;
    m_wasSending = m_cat.state().transmitting;
    QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);         // what is still to be heard of the present
    startPlayback(tr("Replay"));
    QMetaObject::invokeMethod(m_player, [p = m_player, h = m_history] {
        h->setLive(false);
        p->replay(h->take(), 30);
    });
}

void MainWindow::saveReplay()
{
    const QDir folder(recordingFolder());
    folder.mkpath(".");
    const qint64 hz = m_spanCenter[0] ? m_spanCenter[0] : m_spanCenter[1];
    const QString path = folder.filePath(QStringLiteral("%1 %2 MHz replay.k4iq").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HHmmss"))
                                             .arg(double(hz) / 1e6, 0, 'f', 3));
    statusBar()->showMessage(tr("Saving…"));
    QMetaObject::invokeMethod(m_history, [h = m_history, r = m_recorder, path] {
        QMetaObject::invokeMethod(r, [r, path, all = h->taken()] { r->save(path, all); });
    });
}

void MainWindow::startPlayback(const QString &name)
{
    if (!m_playing) {
        m_liveMode = m_mode->currentData();
        m_liveWidth = m_width->currentData();
    }
    if (m_cat.sending()) stopMessage();
    stopStepping(true);
    m_playing = true;
    applyBeacons();
    m_paused = false;
    m_asRecorded = true;
    m_recorded = m_played = {};
    m_playedMs = 0;
    restartSkimmer();
    if (!m_replaying) {                 // a replay goes on in the same picture, zoomed as it was
        for (int i = 0; i < 2; ++i) m_spanCenter[i] = m_spanRate[i] = 0;
        for (auto *p : m_pan) p->clear();
        for (auto &c : m_clear) c.reset();
        m_pan[1]->hide();
    }
    m_playedName->setText(name);
    m_playedName->setToolTip(name);
    m_bookmark->setVisible(!m_replaying);
    m_bookmark->setEnabled(false);
    m_saveReplay->setVisible(m_replaying);
    m_playbackBar->show();
    showConnection();
    onRadioState(m_played);
    applyAudio();
    labelSpots();
}

void MainWindow::closePlayback(bool reconnect)
{
    if (!m_playing) return;
    setAudioRecording(false);
    // Blocking, so that everything it sent is on its way before the skimmer restarts.
    QMetaObject::invokeMethod(m_player, &IqPlayer::close, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);
    QMetaObject::invokeMethod(m_history, [h = m_history] {
        h->release();
        h->setLive(true);
    });
    const bool replayed = m_replaying;
    m_playing = m_paused = m_replaying = false;
    applyBeacons();
    m_playPath.clear();
    m_playbackBar->hide();
    {
        const QSignalBlocker a(m_mode), b(m_width);
        m_mode->setCurrentIndex(std::max(0, m_mode->findData(m_liveMode)));
        fillWidths();
        selectWidth(m_liveWidth.toInt());
    }
    restartSkimmer();
    if (!replayed) {
        for (auto *p : m_pan) p->clear();
        for (auto &c : m_clear) c.reset();
    }
    onRadioState(m_cat.state());
    applyAudio();
    showConnection();
    if (reconnect && m_reconnect) beginConnection();
}

int MainWindow::playbackVfo() const
{
    const int listening = m_listen->currentData().toInt();
    // Diversity combines both antennas through MAIN's demodulator.
    if (listening == kDiversity) return 0;
    return listening == 0 || listening == 1 ? listening : m_activeVfo;
}

bool MainWindow::listeningTo(int i) const
{
    const int listening = m_listen->currentData().toInt();
    return listening == i || listening == kBoth || (listening == kDiversity && i == 0);
}

void MainWindow::listenOnlyTo(int i)
{
    if (audioOn() && !listeningTo(i)) m_listen->setCurrentIndex(m_listen->findData(i));
}

void MainWindow::updatePlayback()
{
    m_played = m_recorded;
    if (!m_played.cwPitchHz) m_played.cwPitchHz = 600;
    for (int i = 0; i < 2 && !m_asRecorded; ++i) {
        m_played.vfo[i] = m_ownTuning[i];
        m_played.vfo[i].stepHz = m_recorded.vfo[i].stepHz;
        m_played.vfo[i].dbm = m_pan[i]->filterDbm();        // the recorded meter was for elsewhere
    }
    m_asRecordedButton->setChecked(m_asRecorded);
    onRadioState(m_played);
}

void MainWindow::leaveRecordedTuning()
{
    if (!m_asRecorded) return;
    m_asRecorded = false;
    for (int i = 0; i < 2; ++i) {
        VfoState &v = m_ownTuning[i] = m_recorded.vfo[i];
        v.hz = v.hz ? v.rxHz() : m_spanCenter[i];
        v.rit = false;
        if (!v.mode) v.mode = 2;
        if (!v.bandwidthHz) v.bandwidthHz = 2700;
        if (!v.pitchHz) v.pitchHz = v.mode == 3 || v.mode == 7 ? 600 : 150 + v.bandwidthHz / 2;
    }
    updatePlayback();
}

bool MainWindow::tunePlayback(int channel, qint64 hz)
{
    if (!m_spanRate[channel] || std::abs(hz - m_spanCenter[channel]) >= m_spanRate[channel] / 2) {
        statusBar()->showMessage(hz ? tr("That is outside what was recorded") : tr("The radio itself does not change during playback"), 5000);
        return false;
    }
    leaveRecordedTuning();
    m_ownTuning[channel].hz = hz;
    updatePlayback();
    return true;
}

void MainWindow::setPlaybackMode(int channel, int mode, int width)
{
    leaveRecordedTuning();
    VfoState &v = m_ownTuning[channel];
    v.mode = mode;
    v.bandwidthHz = width;
    v.pitchHz = mode == 3 || mode == 7 ? m_played.cwPitchHz : 150 + width / 2;
    updatePlayback();
}

bool MainWindow::tellRadio(bool accepted)
{
    if (accepted) return true;
    statusBar()->showMessage(radio().transmitting ? tr("Not changing anything while the K4 is transmitting")
                                                  : tr("Changing the radio needs the CAT connection"), 4000);
    showMode();                         // the menus go back to what is so
    return false;
}

void MainWindow::changeMode(int i, int mode)
{
    if (m_playing) setPlaybackMode(i, mode, filterWidths(mode).second);
    else tellRadio(m_cat.setMode(i, mode));
}

void MainWindow::changeFilter(int i, int width, int pitch)
{
    if (!m_playing) {
        tellRadio(m_cat.setFilter(i, width, pitch));
        return;
    }
    leaveRecordedTuning();
    VfoState &v = m_ownTuning[i];
    if (width > 0) v.bandwidthHz = width;
    if (pitch == CatClient::kDefaultPitch) pitch = v.mode == 3 || v.mode == 7 ? m_played.cwPitchHz : 150 + v.bandwidthHz / 2;
    if (pitch) v.pitchHz = pitch;
    updatePlayback();
}

void MainWindow::modeMenu(int i, QPoint at)
{
    QMenu menu(this);
    for (int mode : kModes) {
        QAction *a = menu.addAction(RadioState::modeName(mode), this, [this, i, mode] { changeMode(i, mode); });
        a->setCheckable(true);
        a->setChecked(mode == radio().vfo[i].mode);
    }
    menu.exec(at);
}

void MainWindow::settingMenu(int i, VfoPanel::Setting what, QPoint at)
{
    using S = VfoPanel::Setting;
    const RadioState s = radio();
    QMenu menu(this);
    const auto fill = [&](QMenu *m, S one) {
        const FrontEnd &f = s.frontEnd[i];
        const auto add = [&](const QString &text, bool now, std::function<bool()> set) {
            QAction *a = m->addAction(text, this, [this, set] { tellRadio(set()); });
            a->setCheckable(true);
            a->setChecked(now);
        };
        switch (one) {
        case S::Preamp:
            for (int n = 0; n <= (s.vfo[i].hz >= 24000000 ? 3 : 2); ++n)
                add(n ? tr("%1 dB").arg(s.preampDb(i, n)) : tr("Off"), n == f.preamp, [this, i, n] { return m_cat.setPreamp(i, n); });
            break;
        case S::Attenuator:
            for (int db = 0; db <= 21; db += 3) add(db ? tr("%1 dB").arg(db) : tr("Off"), db == f.attenuator, [this, i, db] { return m_cat.setAttenuator(i, db); });
            break;
        case S::Agc: {
            const QString names[] = {tr("Off"), tr("Slow"), tr("Fast")};
            for (int n = 0; n < 3; ++n) add(names[n], n == f.agc, [this, i, n] { return m_cat.setAgc(i, n); });
            break;
        }
        case S::RxAntenna:
            add(tr("As Transmit"), f.antenna == 2, [this, i] { return m_cat.setRxAntenna(i, 2); });
            for (const int n : {5, 6, 7, 4, 1})
                if (n < 5 || s.atu.value_or(false)) add(s.rxAntennaName(n, true), n == f.antenna, [this, i, n] { return m_cat.setRxAntenna(i, n); });
            break;
        case S::TxAntenna:
            for (int n = 1; n <= (s.atu.value_or(false) ? 3 : 1); ++n) add(s.antennaName(n, true), n == s.txAntenna, [this, n] { return m_cat.setTxAntenna(n); });
            break;
        case S::Power:
            for (const int w : {5, 10, 25, 50, 75, 100, 110}) add(tr("%1 W").arg(w), s.watts() == w, [this, w] { return m_cat.setPower(w); });
            m->addSeparator();
            m->addAction(tr("Other…"), this, [this, now = s.watts()] {
                bool ok = false;
                const double w = QInputDialog::getDouble(this, tr("Power"), tr("Transmitter power, 0.1 to 110 W:"), now, .1, 110, 1, &ok);
                if (ok) tellRadio(m_cat.setPower(w));
            });
            break;
        case S::All: break;
        }
    };
    if (what != S::All) fill(&menu, what);
    else
        for (const S one : m_vfo[i]->settings()) fill(menu.addMenu(VfoPanel::settingName(one)), one);
    menu.exec(at);
}

void MainWindow::filterMenu(int i, QPoint at)
{
    const VfoState v = radio().vfo[i];
    if (!filterWidths().contains(v.mode)) return;
    QMenu menu(this);
    for (int width : filterWidths(v.mode).first) {
        QAction *a = menu.addAction(tr("%1 Hz").arg(width), this, [this, i, width] { changeFilter(i, width, 0); });
        a->setCheckable(true);
        a->setChecked(width == v.bandwidthHz);
    }
    if (v.mode != 4 && v.mode != 5) {
        menu.addSeparator();
        menu.addAction(tr("Center the Filter"), this, [this, i] { changeFilter(i, 0, CatClient::kDefaultPitch); });
    }
    menu.exec(at);
}

void MainWindow::showOffsets()
{
    const RadioState &s = radio();
    const VfoState &v = s.vfo[m_activeVfo];
    m_vfoTools->setEnabled(!m_playing && m_cat.isOnline());
    m_splitButton->setChecked(s.split);
    m_rit->setChecked(v.rit);
    m_xit->setChecked(s.xit);
    m_clearOffset->setEnabled(v.ritHz);
    const QSignalBlocker quiet(m_offset);
    if (m_offset->value() != v.ritHz) m_offset->setValue(v.ritHz);
}

void MainWindow::showMode()
{
    if (!followsRadio()) return;
    const VfoState &v = radio().vfo[playbackVfo()];
    {
        const QSignalBlocker quiet(m_shift);
        if (m_shift->value() != v.pitchHz) m_shift->setValue(v.pitchHz);    // leaves half-typed numbers alone
        m_shift->setEnabled(v.pitchHz && v.mode != 4 && v.mode != 5);
    }
    const int k = m_mode->findData(v.mode);
    if (k < 0 || (k == m_mode->currentIndex() && m_width->currentData().toInt() == v.bandwidthHz)) return;
    const QSignalBlocker a(m_mode), b(m_width);
    m_mode->setCurrentIndex(k);
    fillWidths();
    if (!v.bandwidthHz) return;         // not reported yet
    selectWidth(v.bandwidthHz);
}

void MainWindow::selectWidth(int hz)
{
    const QSignalBlocker quiet(m_width);
    int at = m_width->findData(hz);
    if (at < 0) {                       // a width of the radio's that the menu lacks
        at = 0;
        while (at < m_width->count() && m_width->itemData(at).toInt() < hz) ++at;
        m_width->insertItem(at, tr("%1 Hz").arg(hz), hz);
    }
    m_width->setCurrentIndex(at);
}

void MainWindow::restartSkimmer()
{
    // Its messages arrive in order: once this one comes back, none about the old signals can follow.
    m_spotsLive = false;
    m_tracker.reset();
    const int run = ++m_skimmerRun;
    QMetaObject::invokeMethod(m_skimmer->skimmer(), [this, k = m_skimmer->skimmer(), d = m_skimmer->digital(), run] {
        k->restart();
        d->restart();
        QMetaObject::invokeMethod(this, [this, run] { if (run == m_skimmerRun) m_spotsLive = !m_playing; });
    });
}

void MainWindow::applyLayout()
{
    const bool on = m_showControls[isFullScreen()];
    m_controls->setChecked(on);
    m_bandRow->setVisible(on);
    m_audioStrip->setVisible(on);
    statusBar()->setVisible(on || !statusBar()->currentMessage().isEmpty());
}

void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange && m_controls) applyLayout();
}

void MainWindow::selectVfo(int i)
{
    m_activeVfo = i;
    m_map->setVfo(radio().vfo[i].hz);
    for (int k = 0; k < 2; ++k) m_vfo[k]->setActive(k == i);
    const int band = bandOf(radio().vfo[i].hz);
    for (QAbstractButton *b : m_bands->buttons()) b->setChecked(m_bands->id(b) == band);
}

void MainWindow::goToBand(int band)
{
    const VfoState &v = radio().vfo[m_activeVfo];
    const bool here = bandOf(v.hz) == band;
    selectVfo(m_activeVfo);             // lit again when the radio gets there
    if (here) return;
    const bool voice = v.mode == 1 || v.mode == 2 || v.mode == 4 || v.mode == 5;
    const qint64 last = m_bandHz[m_activeVfo][band];
    tune(m_activeVfo, last ? last : voice ? kBands[band].voice : kBands[band].cw);
}

void MainWindow::showConnection()
{
    if (m_playing) {
        m_dot->setStyleSheet("background:#5aa9ff;border-radius:5px");
        m_status->setText(m_replaying ? tr("Replaying") : tr("Playing a recording"));
        return;
    }
    const bool up = m_iqState == IqClient::State::Streaming, idle = m_iqState == IqClient::State::Stopped;
    const char *color = up && (m_cat.isOnline() || !m_useCat->isChecked()) ? "#5dcaa5" : idle ? "#55647e" : "#ef9f27";
    m_dot->setStyleSheet(QStringLiteral("background:%1;border-radius:5px").arg(color));
    m_status->setText(idle ? tr("Not connected") : !up ? tr("Connecting…")
                      : m_cat.isOnline() || !m_useCat->isChecked() ? tr("K4 connected") : tr("K4 connected, no CAT"));
}

int MainWindow::defaultWidth(int mode) const { return filterWidths(mode).second; }

void MainWindow::fillWidths()
{
    const auto &[list, preferred] = filterWidths(m_mode->currentData().toInt());
    const QSignalBlocker quiet(m_width);
    m_width->clear();
    for (int hz : list) m_width->addItem(tr("%1 Hz").arg(hz), hz);
    m_width->setCurrentIndex(m_width->findData(preferred));
}

void MainWindow::fillDevices()
{
    const QSignalBlocker quiet(m_device);
    const QByteArray chosen = m_device->count() ? m_device->currentData().toByteArray()
                                                : m_settings->value("audioDevice").toByteArray();
    m_device->clear();
    m_device->addItem(tr("System output"), QByteArray());
    for (const QAudioDevice &d : QMediaDevices::audioOutputs()) m_device->addItem(d.description(), d.id());
    m_device->setCurrentIndex(std::max(0, m_device->findData(chosen)));
}

bool MainWindow::followsRadio() const
{
    return m_playing || (m_sync->isChecked() && m_cat.isOnline());
}

void MainWindow::showSpots()
{
    if (!m_spotDialog) {
        m_spotDialog = new SpotDialog(&m_spots, this);
        connect(m_spotDialog, &SpotDialog::saved, this, [this] {
            saveSettings();
            if (m_spots.settings().notify && m_spots.alertsOn()) m_notifier.requestPermission();
            m_spots.log().refreshCountries();
            if (m_spots.settings().onSpectrum) m_labelTimer.start();
            else m_labelTimer.stop();
            labelSpots();
        });
    }
    SpotSettings v = m_spots.settings();
    if (v.nodes.isEmpty() && v.login.isEmpty()) {       // the first time: nothing connects before it is saved
        v.nodes = SpotCenter::suggestedNodes();
        v.serve = v.pota = true;
    }
    if (!m_spotDialog->isVisible()) m_spotDialog->fill(v);
    m_spotDialog->show();
    m_spotDialog->raise();
    m_spotDialog->activateWindow();
}

void MainWindow::showAlert()
{
    m_alertBar->setVisible(!m_alerts.isEmpty());
    if (m_alerts.isEmpty()) return m_alertTimer.stop();
    const WantedSpot &s = m_alerts.first();
    QString text = tr("%1 on %2 kHz: %3").arg(s.call, QString::number(double(s.hz) / 1000, 'f', 1), s.detail);
    if (m_alerts.size() > 1) text += tr("   (%1 more)").arg(m_alerts.size() - 1);
    m_alertText->setText(text);
}

void MainWindow::followPileup()
{
    const RadioState &r = radio();
    const VfoState &a = r.vfo[0];
    const bool on = m_pileupButton->isChecked(), cw = a.mode == 3 || a.mode == 7, ready = on && m_skim->isChecked() && cw && a.hz;
    if (ready) {
        m_tracker.setOwnCall(m_spots.ownCall());
        m_tracker.update(m_heard, a.rxHz(), QDateTime::currentMSecsSinceEpoch());
    } else {
        m_tracker.reset();
    }
    for (auto *p : m_pan) p->setSuggestion(m_tracker.suggestedHz());
    if (!on) return;
    const QString hint = !a.hz ? tr("Connect to the K4 with CAT first.")
                       : !cw ? tr("Tune VFO A to a CW station that listens to callers on other frequencies.")
                       : !m_skim->isChecked() ? tr("Turn on the Skimmer, with CW: it reads the station and its callers.") : QString();
    m_pileup->show(m_tracker, hint, m_spots.ownCall(), !m_playing && m_cat.isOnline(), r.split ? r.txHz() : 0,
                   [this](const QString &call) { return m_spots.log().countryOf(call); });
}

void MainWindow::applyBeacons()
{
    const bool on = m_beaconButton->isChecked() && !m_playing;
    QMetaObject::invokeMethod(m_beacons, [b = m_beacons, on] { b->setOn(on); });
    if (m_beaconButton->isChecked()) m_beaconTimer.start();
    else m_beaconTimer.stop();
    followBeacons();
}

void MainWindow::followBeacons()
{
    if (!m_beaconButton->isChecked()) return;
    if (m_stepBand >= 0) {
        const RadioState &s = m_cat.state();
        if (!m_cat.isOnline()) stopStepping(false, tr("Stopped stepping: the CAT connection was lost."));
        else if (s.transmitting) stopStepping(false, tr("Stopped stepping through the beacons, because the K4 transmits."));
        else if (m_stepSince.elapsed() > 2000 && s.vfo[m_stepVfo].hz != beacons::kHz[m_stepBand])       // it takes a moment to get there
            stopStepping(false, tr("Stopped stepping through the beacons, because the VFO was tuned."));
        else if (m_stepSince.elapsed() > m_stepSeconds * 1000) stepTo((m_stepBand + 1) % beacons::kBands);
    }
    QList<int> listening;
    for (int i = 0; i < 2 && !m_playing; ++i)
        if (const int b = beacons::bandIn(m_spanCenter[i], m_spanRate[i]); m_pan[i]->isLive() && b >= 0 && !listening.contains(b)) listening << b;
    m_beaconPanel->refresh(listening, QDateTime::currentMSecsSinceEpoch());
}

void MainWindow::startStepping()
{
    const VfoState &v = m_cat.state().vfo[m_activeVfo];
    m_beaconPanel->setStepping(false);
    if (m_playing) {
        statusBar()->showMessage(tr("Go back to live first"), 4000);
    } else if (m_cat.sending()) {
        statusBar()->showMessage(tr("Wait for the message to finish before stepping"), 4000);
    } else if (!m_pan[m_activeVfo]->isLive()) {
        statusBar()->showMessage(tr("Waiting for the spectrum of the chosen VFO"), 4000);
    } else if (tellRadio(m_cat.isOnline() && !m_cat.state().transmitting && v.hz)) {
        m_stepVfo = m_activeVfo;
        m_stepHome = {v.hz, v.mode, v.bandwidthHz, v.pitchHz, {}};
        m_cat.setBeaconStepping(true);
        showMessages();
        m_beaconPanel->setStepping(true);
        stepTo(0);
    }
}

void MainWindow::stepTo(int band)
{
    m_stepBand = band;
    m_stepSince.start();
    if (!tune(m_stepVfo, beacons::kHz[band])) stopStepping(false);
}

void MainWindow::stopStepping(bool goBack, const QString &why)
{
    if (m_stepBand < 0) return;
    m_stepBand = -1;
    m_cat.setBeaconStepping(false);
    showMessages();
    m_beaconPanel->setStepping(false);
    if (!why.isEmpty()) statusBar()->showMessage(why, 8000);
    if (!goBack || !tune(m_stepVfo, m_stepHome.hz) || !m_stepHome.mode) return;
    m_cat.setMode(m_stepVfo, m_stepHome.mode);
    if (m_stepHome.widthHz) m_cat.setFilter(m_stepVfo, m_stepHome.widthHz, m_stepHome.pitchHz);
}

void MainWindow::showActivity()
{
    if (m_activityButton->isChecked()) m_activityPanel->refresh(radio().vfo[m_activeVfo].hz, QDateTime::currentMSecsSinceEpoch());
}

QString MainWindow::activityFile() const
{
    if (m_ownSettings) return m_settings->fileName() + ".activity";
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/activity";
}

void MainWindow::saveActivity()
{
    const QString name = activityFile();
    QDir().mkpath(QFileInfo(name).path());
    QSaveFile f(name);
    if (f.open(QIODevice::WriteOnly) && f.write(m_activity.save()) >= 0) f.commit();
}

void MainWindow::storeMemory()
{
    const VfoState &v = radio().vfo[m_activeVfo];
    if (!v.hz) {
        statusBar()->showMessage(tr("Storing a frequency needs the CAT connection"), 4000);
        return;
    }
    const bool fresh = m_memories->store({v.hz, v.mode, v.bandwidthHz, v.pitchHz, {}}, m_memories->isVisible());
    const QString khz = QString::number(double(v.hz) / 1000, 'f', 2);
    statusBar()->showMessage(fresh ? tr("Stored %1 kHz").arg(khz) : tr("%1 kHz was stored already. Its filter is renewed.").arg(khz), 4000);
}

void MainWindow::recall(const Memory &m)
{
    // The frequency first: on another band the K4 may bring back the mode last used there.
    if (!tune(m_activeVfo, m.hz) || !filterWidths().contains(m.mode)) return;
    changeMode(m_activeVfo, m.mode);
    if (m.widthHz) changeFilter(m_activeVfo, m.widthHz, m.pitchHz);
}

void MainWindow::findClear()
{
    if (!m_clearButton->isChecked()) {
        for (auto *p : m_pan) p->setClear({}, {});
        return;
    }
    const RadioState &r = radio();
    if (r.transmitting) return;
    const int i = m_activeVfo;
    const VfoState &v = r.vfo[i];
    ClearFrequency::Query q{v.mode, v.hz, {m_clearShown.begin(), m_clearShown.end()}, {}, r.passband(i)};
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!m_playing)
        for (const ClusterSpot &s : m_spots.recent())
            if (!s.history && now - s.heardMs < 10 * 60000 && s.call != m_spots.ownCall()) q.spotted.push_back(s.hz);
    const auto width = ClearFrequency::width(q);
    const ClearFrequency &heard = m_clear[i];
    const bool live = m_pan[i]->isLive();
    std::vector<ClearSpot> found;
    QString here;
    if (m_replaying) here = tr("Go back to live first: this is about what is heard now.");
    else if (!v.hz) here = tr("Connect to the K4 with CAT first.");
    else if (!live) here = tr("Waiting for the spectrum of the chosen VFO.");
    else if (!width) here = tr("It works in CW, SSB, AM and data modes.");
    else if (!heard.anyAllowed(q)) here = tr("%1 is not used in this part of the band. Tune to where it is.").arg(RadioState::modeName(v.mode));
    else {
        found = heard.find(q);
        const auto at = heard.check(v.hz, q);
        if (heard.listened() < ClearFrequency::kNeeded && found.empty()) here = tr("Listening for %1 seconds…").arg(int(ClearFrequency::kNeeded));
        else if (!at) here = tr("Not listened to your frequency for long enough yet.");
        else if (at->quietSeconds < ClearFrequency::kNeeded) here = at->quietSeconds < 2 ? tr("Your frequency is in use.") : tr("Your frequency was in use %1 seconds ago.").arg(at->quietSeconds);
        else if (!ClearFrequency::allowed(v.hz, q)) here = tr("Your frequency is quiet, but it is not a place to call in %1.").arg(RadioState::modeName(v.mode));
        else here = tr("Your frequency has been quiet for %1.").arg(ClearPanel::duration(at->quietSeconds));
        if (found.empty() && heard.listened() >= ClearFrequency::kNeeded) here += ' ' + tr("Nothing clear at the moment.");
    }
    m_clearShown.clear();
    for (const ClearSpot &s : found) m_clearShown << s.hz;
    for (int k = 0; k < 2; ++k) m_pan[k]->setClear(k == i ? m_clearShown : QList<qint64>(), width.value_or(std::pair{0, 0}));
    m_clearPanel->show(here, found, v.hz);
}

void MainWindow::showMessages()
{
    if (!m_messageButton->isChecked()) return;
    const auto pending = m_cat.pendingSettings();
    MessagePanel::State s{m_cat.state(), !m_playing && m_cat.isOnline(), m_cat.sending(), m_cat.beaconProtected(), m_cat.typingCw(),
                          !pending.isEmpty(), m_cat.testPending(), pending.join(", "), m_spots.ownCall(), {}};
    qint64 nearest = 100;
    for (const SkimmerSpot &spot : m_heard) {
        const qint64 off = std::abs(spot.tuneHz() - s.radio.vfo[0].rxHz());
        if (spot.call.isEmpty() || spot.call == s.ownCall || off >= nearest) continue;
        nearest = off;
        s.heardCall = spot.call;
    }
    m_messages->setState(s);
}

void MainWindow::stopMessage()
{
    m_messages->leaveLiveMode();
    m_messages->say(m_cat.stopSending() ? tr("Stopped.") : tr("No connection: the K4 stops by itself at the end of the message. Stop it at the radio."));
}

void MainWindow::callOn(qint64 hz)
{
    if (m_playing || !hz) return;
    const RadioState s = radio();
    const int offset = s.xit ? s.vfo[1].ritHz : 0;          // in split XIT goes by VFO B's
    if (tellRadio((s.vfo[1].mode == s.vfo[0].mode || m_cat.setMode(1, s.vfo[0].mode)) && m_cat.tune(1, hz - offset)
                  && (s.split || m_cat.setSplit(true))))
        statusBar()->showMessage(tr("VFO B is on %1 kHz, in split").arg(double(hz) / 1000, 0, 'f', 2), 4000);
}

void MainWindow::labelSpots()
{
    QList<SpotLabel> labels;
    std::vector<std::pair<QString, qint64>> named;
    // Whom the station with the pileup worked, the latest brightest.
    const auto &worked = m_tracker.worked();
    int nth = 0;
    for (auto w = worked.rbegin(); w != worked.rend() && nth < 6; ++w)
        if (w->hz) {
            labels.push_back({w->hz, "✓ " + (w->call.isEmpty() ? tr("worked") : w->call), QColor(110, 235, 160).darker(100 + 18 * nth++), 0, {}});
            named.push_back({w->call, w->hz});
        }
    const size_t marks = named.size();
    const auto needed = [](const Need &n) { return n.newCountry ? QColor(255, 70, 130) : QColor(255, 150, 195); };
    for (const SkimmerSpot &s : m_heard)
        if (s.active || !s.call.isEmpty()) {
            if (std::any_of(named.begin(), named.begin() + std::ptrdiff_t(marks), [&s](auto &l) { return l.first == s.call && std::abs(l.second - s.hz) < 100; })) continue;
            const SpotMode mode = SpotFilter::modeOf(s);
            const Need n = m_spots.need(s.call, s.hz, mode);
            labels.push_back({s.hz, n ? s.call + "  " + n.mark(s.hz, mode) : s.call, n ? needed(n) : SkimmerPanel::color(s), s.tuneHz(),
                              s.slotted() && !n ? s.modeName() : QString()});
            named.push_back({s.call, s.hz});
        }
    if (m_spots.settings().onSpectrum && !m_playing)        // the clusters report today's stations
        for (const ClusterSpot &s : m_spots.recent()) {
            if (receiverFor(s.hz) < 0) continue;
            // Not a second time what is already named there.
            if (std::any_of(named.begin(), named.end(), [&s](auto &l) { return l.first == s.call && std::abs(l.second - s.hz) < 1500; })) continue;
            const SpotMode mode = SpotFilter::modeOf(s);
            const Need n = m_spots.need(s.call, s.hz, mode);
            const bool wanted = m_spots.isWanted(s);
            if (m_spots.settings().neededOnly && m_spots.log().isLoaded() && !n && !wanted) continue;
            named.push_back({s.call, s.hz});
            labels.push_back({s.hz, n ? s.call + "  " + n.mark(s.hz, mode) : s.call,
                              n ? needed(n) : wanted ? QColor(255, 201, 77) : s.pota ? QColor(130, 220, 130) : QColor(200, 165, 255), 0, {}});
        }
    for (const Memory &m : m_memories->memories())
        labels.push_back({m.hz, "★ " + (m.name.isEmpty() ? RadioState::modeName(m.mode) : m.name), QColor(225, 233, 243), 0, {}});
    for (auto *p : m_pan) p->setSpots(labels);
}

int MainWindow::receiverFor(qint64 hz) const
{
    const int first = audioOn() ? playbackVfo() : 0;        // the one in use, if both could
    for (int i : {first, 1 - first})
        if (m_pan[i]->isLive() && std::abs(hz - m_spanCenter[i]) < m_spanRate[i] / 2) return i;
    return -1;
}

bool MainWindow::tune(int channel, qint64 hz)
{
    if (m_playing) return tunePlayback(channel, hz);
    if (m_cat.tune(channel, hz)) return true;
    statusBar()->showMessage(radio().transmitting ? tr("Not tuning while the K4 is transmitting")
                                                            : tr("Tuning needs the CAT connection"), 4000);
    return false;
}

void MainWindow::listenAt(int channel, qint64 hz)
{
    if (!audioOn() || followsRadio()) return;
    m_listenHz[channel] = hz;
    listenOnlyTo(channel);
    applyAudio();
}

void MainWindow::showDecoded()
{
    const bool own = audioOn() && !followsRadio();
    QList<qint64> at;
    for (int i = 0; i < 2; ++i) {
        const VfoState &v = radio().vfo[i];
        const int mode = own ? m_mode->currentData().toInt() : v.mode;
        const qint64 hz = own ? m_listenHz[i] : v.rxHz();
        const bool cw = mode == 3 || mode == 7, data = mode == 6 || mode == 9;
        const bool here = m_skim->isChecked() && hz > 0 && (cw || data) && (audioOn() ? listeningTo(i) : i == m_activeVfo);
        if (here && cw) at.push_back(hz);
        const int width = own ? m_width->currentData().toInt() : v.bandwidthHz;
        std::optional<SkimmerSpot> best;             // the nearest one that can be heard
        qint64 distance = std::clamp(width / 2, 50, 250) + 1;
        if (here && data) distance = 101;
        for (const SkimmerSpot &s : m_heard) {
            if (!here || s.text.isEmpty() || (s.mode == SkimMode::Cw) != cw || s.slotted()) continue;
            // The K4 shows the mark of RTTY and the middle of PSK31; as sound they are 1.5 kHz or so up.
            const qint64 off = std::min(std::abs(s.hz - hz), cw ? qint64(1000000) : std::abs(s.hz - dataPitch(s.mode) - hz));
            if (off >= distance) continue;
            distance = off;
            best = s;
        }
        // Most of what is on DATA is neither RTTY nor PSK31, so there the line waits for some.
        m_decoded[i]->setVisible(here && (cw || best));
        if (!here) continue;
        m_decoded[i]->show(best, best ? SkimmerPanel::color(*best) : QColor());
    }
    // A station with a pileup is followed even while only the other receiver is heard.
    if (const VfoState &a = radio().vfo[0]; m_pileupButton->isChecked() && m_skim->isChecked() && (a.mode == 3 || a.mode == 7)
        && a.hz && !at.contains(a.rxHz())) at.push_back(a.rxHz());
    if (at == m_preferred) return;
    m_preferred = at;
    QMetaObject::invokeMethod(m_skimmer->skimmer(), [k = m_skimmer->skimmer(), at] { k->prefer(at); });
}

static QStringList savedBands(const EqSettings &eq)
{
    QStringList bands;
    for (const EqBand &b : eq.bands) bands << QStringLiteral("%1:%2:%3:%4").arg(b.type).arg(b.hz).arg(b.gainDb).arg(b.q);
    return bands;
}

static void readBands(EqSettings &eq, const QStringList &bands)
{
    for (qsizetype b = 0; b < bands.size() && b < qsizetype(eq.bands.size()); ++b) {
        const QStringList f = bands[b].split(':');
        if (f.size() != 4) continue;
        eq.bands[size_t(b)] = {std::clamp(f[0].toInt(), 0, int(EqBand::HighCut)), std::clamp(f[1].toDouble(), EqSettings::kMinHz, EqSettings::kMaxHz),
                                 std::clamp(f[2].toDouble(), -EqSettings::kMaxGain, EqSettings::kMaxGain),
                                 std::clamp(f[3].toDouble(), EqSettings::kMinQ, EqSettings::kMaxQ)};
    }
}

QVariantMap MainWindow::Processing::toMap() const
{
    return {{"nb", nb}, {"wnb", wnb}, {"notch", notch}, {"peak", peak},
            {"nbLevel", nbLevel}, {"wnbLevel", wnbLevel}, {"advanced", advanced}};
}

void MainWindow::Processing::read(const QVariantMap &map, DspPanel &panel)
{
    nb = map.value("nb").toBool();
    wnb = map.value("wnb").toBool();
    notch = map.value("notch").toBool();
    peak = map.value("peak").toBool();
    nbLevel = std::clamp(map.value("nbLevel", 50).toInt(), 0, 100);
    wnbLevel = std::clamp(map.value("wnbLevel", 50).toInt(), 0, 100);
    panel.setValues(map.value("advanced").toMap());
    advanced = panel.values(); // validated against the editor ranges
}

void MainWindow::switchDspSide()
{
    rememberReduction();
    const size_t i = size_t(m_nrKind);
    auto &other = m_alternate[i];
    if (!other) {
        other = DspAlternate{m_processing[i], m_nrFor[i], m_soundFor[i]};
    } else {
        std::swap(other->processing, m_processing[i]);
        std::swap(other->nr, m_nrFor[i]);
        std::swap(other->sound, m_soundFor[i]);
        other->editingB = !other->editingB;
    }
    showReduction();
    showSound();
    applyAudio();
}

void MainWindow::showDspComparison()
{
    const auto &other = m_alternate[size_t(m_nrKind)];
    const bool sideB = other && other->editingB;
    m_dsp->showComparison(other.has_value(), sideB);
    m_openDsp->setText(!other ? tr("DSP…") : sideB ? tr("DSP B…") : tr("DSP A…"));
}

void MainWindow::saveDspProfile(const QString &selected)
{
    // The K4 can change mode while the name or overwrite dialog is open.
    rememberReduction();
    const int kind = m_nrKind;
    const size_t i = size_t(kind);
    const auto &nr = m_nrFor[i];
    const Sound &sound = m_soundFor[i];
    QVariantMap copy = m_processing[i].toMap();
    copy.insert("nr", nr.method);
    copy.insert("strength", nr.strength);
    copy.insert("limit", nr.limitDb);
    copy.insert("beta", nr.beta);
    copy.insert("eq", sound.eq.on);
    copy.insert("bands", savedBands(sound.eq));
    copy.insert("sql", sound.squelch);
    copy.insert("db", sound.squelchDb);
    const QString name = QInputDialog::getText(m_dsp, tr("Save DSP profile"),
        tr("Profile name for %1").arg(kindName(kind)), QLineEdit::Normal, selected).trimmed();
    if (name.isEmpty()) return;
    if (m_dspProfiles[i].contains(name) && QMessageBox::question(m_dsp, tr("Replace DSP profile"),
        tr("Replace “%1” for %2?").arg(name, kindName(kind)), QMessageBox::Yes | QMessageBox::Cancel,
        QMessageBox::Cancel) != QMessageBox::Yes) return;
    m_dspProfiles[i].insert(name, copy);
    m_settings->setValue(QStringLiteral("dspProfiles/%1").arg(kNrKinds[i]), m_dspProfiles[i]);
    if (kind == m_nrKind) m_dsp->setProfiles(kindName(kind), m_dspProfiles[i].keys(), name);
}

void MainWindow::deleteDspProfile(const QString &name)
{
    const int kind = m_nrKind;
    const size_t i = size_t(kind);
    if (!m_dspProfiles[i].contains(name) || QMessageBox::question(m_dsp, tr("Delete DSP profile"),
        tr("Delete “%1” for %2?").arg(name, kindName(kind)), QMessageBox::Yes | QMessageBox::Cancel,
        QMessageBox::Cancel) != QMessageBox::Yes) return;
    m_dspProfiles[i].remove(name);
    m_settings->setValue(QStringLiteral("dspProfiles/%1").arg(kNrKinds[i]), m_dspProfiles[i]);
    if (kind == m_nrKind) m_dsp->setProfiles(kindName(kind), m_dspProfiles[i].keys());
}

void MainWindow::loadDspProfile(const QString &name)
{
    const size_t i = size_t(m_nrKind);
    const auto map = m_dspProfiles[i].value(name).toMap();
    if (map.isEmpty()) return;
    m_processing[i].read(map, *m_dsp);
    m_nrFor[i] = {map.value("nr").toInt(), map.value("strength", 25).toInt(),
                  map.value("limit", 40).toInt(), map.value("beta").toDouble()};
    Sound &sound = m_soundFor[i];
    sound = {};
    sound.eq.on = map.value("eq").toBool();
    readBands(sound.eq, map.value("bands").toStringList());
    sound.squelch = map.value("sql").toBool();
    sound.squelchDb = std::clamp(map.value("db", 6).toInt(), 1, 30);
    showReduction();
    m_dsp->setProfiles(kindName(m_nrKind), m_dspProfiles[i].keys(), name);
    showSound();
    applyAudio();
}

void MainWindow::rememberReduction()
{
    Processing &p = m_processing[size_t(m_nrKind)];
    p.nb = m_nb->isChecked();
    p.wnb = m_wnb->isChecked();
    p.notch = m_autoNotch->isChecked();
    p.peak = m_peak->isChecked();
    p.nbLevel = m_nbLevel->value();
    p.wnbLevel = m_wnbLevel->value();
    m_nrFor[size_t(m_nrKind)] = {m_nr->currentData().toInt(), m_strength->value(), m_dfLimit->value(), m_dfBeta->value()};
}

void MainWindow::showReduction()
{
    const Processing &p = m_processing[size_t(m_nrKind)];
    const QSignalBlocker nb(m_nb), wide(m_wnb), notch(m_autoNotch), peak(m_peak), level(m_nbLevel), wlevel(m_wnbLevel);
    m_nb->setChecked(p.nb);
    m_wnb->setChecked(p.wnb);
    m_autoNotch->setChecked(p.notch);
    m_peak->setChecked(p.peak);
    m_nbLevel->setValue(p.nbLevel);
    m_wnbLevel->setValue(p.wnbLevel);
    m_dsp->setValues(p.advanced);
    showDspComparison();
    const auto &nr = m_nrFor[size_t(m_nrKind)];
    const QSignalBlocker a(m_nr), b(m_strength), c(m_dfLimit), d(m_dfBeta);
    m_nr->setCurrentIndex(std::max(0, m_nr->findData(nr.method)));
    m_strength->setValue(nr.strength);
    m_dfLimit->setValue(nr.limitDb);
    m_dfBeta->setValue(nr.beta);
}

void MainWindow::switchNoiseReduction()
{
    rememberReduction();
    const int kind = nrKind(followsRadio() ? radio().vfo[playbackVfo()].mode : m_mode->currentData().toInt());
    if (kind < 0 || kind == m_nrKind) return;
    m_nrKind = kind;
    m_dsp->setProfiles(kindName(kind), m_dspProfiles[size_t(kind)].keys());
    showReduction();
    showSound();
}

void MainWindow::showSound()
{
    const Sound &s = m_soundFor[size_t(m_nrKind)];
    const QSignalBlocker a(m_eq), b(m_squelch), c(m_squelchLevel);
    m_eq->setChecked(s.eq.on);
    m_squelch->setChecked(s.squelch);
    m_squelchLevel->setValue(s.squelchDb);
    m_squelchLevel->setEnabled(s.squelch);
    m_squelchLevel->setToolTip(tr("Squelch level: opens at %1 dB over the noise").arg(s.squelchDb));
    m_equalizer->setCwPitch(radio().cwPitchHz ? radio().cwPitchHz : 600);
    m_equalizer->show(s.eq, kindName(m_nrKind));
}

void MainWindow::watchLevels()
{
    const bool on = m_eqButton->isChecked() || m_scopeButton->isChecked();
    QMetaObject::invokeMethod(m_audio, [e = m_audio, on] { e->setWatched(on); });
    if (on) m_levelsGone.start();
}

Tuning MainWindow::tuningOf(int i) const
{
    const bool follow = followsRadio();
    const RadioState &r = radio();
    const VfoState &v = r.vfo[i];
    const int own = m_mode->currentData().toInt();
    Tuning t;
    t.mode = follow ? v.mode : own;
    t.tuneHz = follow ? v.rxHz() : m_listenHz[i];
    if (r.cwPitchHz) t.cwPitchHz = r.cwPitchHz;
    auto pass = follow ? r.passband(i) : std::nullopt;
    if (!follow && m_localPitch) {
        // Use the same sideband and CW pitch conventions as the K4.
        RadioState local;
        local.cwPitchHz = t.cwPitchHz;
        auto &filter = local.vfo[i];
        filter.hz = t.tuneHz;
        filter.mode = own;
        filter.bandwidthHz = m_width->currentData().toInt();
        filter.pitchHz = m_localPitch;
        pass = local.passband(i);
    }
    if (pass) {
        std::tie(t.lowHz, t.highHz) = *pass;
    } else {
        const int w = follow && v.bandwidthHz ? v.bandwidthHz : follow ? 2700 : m_width->currentData().toInt();
        const bool upper = t.mode == 2 || t.mode == 6, lower = t.mode == 1 || t.mode == 9;
        t.lowHz = upper ? 150 : lower ? -150 - w : -w / 2;
        t.highHz = upper ? 150 + w : lower ? -150 : w / 2;
    }
    return t;
}

void MainWindow::followVoice()
{
    const int i = audioOn() && !listeningTo(m_activeVfo) ? int(listeningTo(1)) : m_activeVfo;
    std::optional<Tuning> t;
    QString why;
    if (m_iqState != IqClient::State::Streaming && !m_playing) why = tr("Not connected");
    else if (radio().transmitting && !m_playing) why = tr("Paused while transmitting");
    else t = tuningOf(i);
    m_voice->listenTo(i, t, why);
}

void MainWindow::applyAudio()
{
    switchNoiseReduction();
    AudioSettings a;
    a.diversity = m_listen->currentData().toInt() == kDiversity;
    m_null->setVisible(a.diversity);
    if (!a.diversity) m_null->setChecked(false);
    a.nullNoise = m_null->isChecked();
    a.volume = m_mute->isChecked() ? 0 : float(m_volume->value()) / 100;
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        if (d.id() == m_device->currentData().toByteArray()) a.device = d;

    const bool follow = followsRadio();
    if (follow && !m_playing) m_localPitch = 0;
    m_shift->setVisible(follow || m_localPitch);
    if (!follow && m_localPitch) {
        const QSignalBlocker quiet(m_shift);
        m_shift->setValue(m_localPitch);
        m_shift->setEnabled(true);
    }
    m_sync->setVisible(!m_playing);
    showMode();
    m_nbLevel->setEnabled(m_nb->isChecked());
    m_wnbLevel->setEnabled(m_wnb->isChecked());
    const bool dfnr = m_nr->currentData().toInt() == int(NrMethod::DeepFilter);
    m_strength->setVisible(!dfnr);
    m_dfLimit->setVisible(dfnr);
    m_dfBeta->setVisible(dfnr);
    m_dfBeta->setEnabled(m_dfLimit->value() > 0);
    m_strength->setEnabled(m_nr->currentData().toInt() != int(NrMethod::Off));
    bool voice = !audioOn(), cw = !audioOn();
    for (int i = 0; i < 2; ++i) {
        const RadioState &r = radio();
        const VfoState &v = r.vfo[i];
        const int own = m_mode->currentData().toInt();
        m_pan[i]->setSnap(!m_snap->isChecked() ? 0 : v.mode, !m_snap->isChecked() ? 0 : follow ? v.mode : own);
        if (!listeningTo(i) || follow) m_pan[i]->setListening(0, std::nullopt);
        // WNB also processes the spectrum when local audio is off.
        const int group = nrKind(follow ? r.vfo[a.diversity ? 0 : i].mode : own);
        const size_t index = size_t(group < 0 ? m_nrKind : group);
        const Processing &p = m_processing[index];
        const int level = p.wnb ? p.wnbLevel : -1;
        if (m_wnbLevels[i] != level) {
            m_wnbLevels[i] = level;
            QMetaObject::invokeMethod(m_conditioner, [c = m_conditioner, i, level] {
                c->configureChannel(i, level >= 0, float(std::max(0, level)) / 100);
            });
        }
        if (!listeningTo(i)) continue;
        auto &rx = a.rx[size_t(i)];
        rx.blanker = p.nb;
        rx.blankerLevel = float(p.nbLevel) / 100;
        rx.tones = {m_notches, p.notch, p.peak};
        m_dsp->apply(p.advanced, rx, index == size_t(m_nrKind));
        const Tuning t = rx.tuning = tuningOf(i);
        rx.on = true;
        const NrChoice &nr = m_nrFor[index];
        rx.nr = NrMethod(nr.method);
        rx.strength = float(rx.nr == NrMethod::DeepFilter ? nr.limitDb : nr.strength) / 100;
        rx.postFilterBeta = float(nr.beta);
        const Sound &sound = m_soundFor[index];
        rx.eq = sound.eq;
        rx.squelch = sound.squelch;
        rx.squelchDb = float(sound.squelchDb);
        if (index == size_t(m_nrKind)) {
            voice |= t.mode == 1 || t.mode == 2 || t.mode == 5;
            cw |= t.mode == 3 || t.mode == 7;
        }
        if (!follow) m_pan[i]->setListening(t.tuneHz, std::pair{t.lowHz, t.highHz});
    }
    if (m_wnbLevels[0] < 0 && m_wnbLevels[1] < 0) m_pulseLabel->clear();
    m_autoNotch->setEnabled(voice);
    m_peak->setEnabled(cw);
    showDecoded();
    QMetaObject::invokeMethod(m_audio, [e = m_audio, a] { e->configure(a); });
    followVoice();
}

std::vector<Notch>::iterator MainWindow::notchNear(qint64 hz, double tolerance)
{
    return std::find_if(m_notches.begin(), m_notches.end(), [&](const Notch &n) {
        return double(std::abs(n.hz - hz)) <= std::max(tolerance, n.widthHz / 2.); });
}

void MainWindow::toggleNotch(qint64 hz)
{
    if (const auto n = notchNear(hz, 60); n != m_notches.end()) m_notches.erase(n);
    else m_notches.push_back({hz});
    notchesChanged();
}

void MainWindow::notchMenu(qint64 hz, double tolerance, QPoint at)
{
    QMenu menu(this);
    const auto here = notchNear(hz, tolerance);
    const auto mhz = [](qint64 v) { return QString::number(double(v) / 1e6, 'f', 5); };
    if (here == m_notches.end()) {
        menu.addAction(tr("Notch %1 MHz").arg(mhz(hz)), this, [this, hz] { m_notches.push_back({hz}); notchesChanged(); });
    } else {
        const Notch n = *here;
        menu.addSection(tr("Notch at %1 MHz").arg(mhz(n.hz)));
        for (int width : {50, 100, 200, 400}) {
            QAction *a = menu.addAction(tr("%1 Hz wide").arg(width), this, [this, n, width] {
                std::replace(m_notches.begin(), m_notches.end(), n, Notch{n.hz, width});
                notchesChanged();
            });
            a->setCheckable(true);
            a->setChecked(width == n.widthHz);
        }
        menu.addAction(tr("Remove"), this, [this, n] { std::erase(m_notches, n); notchesChanged(); });
    }
    if (!m_notches.empty()) {
        menu.addSeparator();
        menu.addAction(tr("Remove All Notches"), this, [this] { m_notches.clear(); notchesChanged(); });
    }
    menu.exec(at);
}

void MainWindow::notchesChanged()
{
    for (auto *p : m_pan) p->setNotches(m_notches);
    applyAudio();
}

void MainWindow::loadSettings()
{
    auto &s = *m_settings;
    m_dsp->load(s);
    for (const QString &n : s.value("notches").toStringList())
        if (const qint64 hz = n.section(':', 0, 0).toLongLong(); hz > 0)
            m_notches.push_back({hz, std::clamp(n.section(':', 1).toInt(), 20, 1000)});
    for (auto *p : m_pan) p->setNotches(m_notches);
    m_host->setText(s.value("host").toString());
    m_iqPort->setValue(s.value("iqPort", IqProtocol::kDefaultPort).toInt());
    m_catPort->setValue(s.value("catPort", CatClient::kDefaultPort).toInt());
    m_useCat->setChecked(s.value("useCat", true).toBool());
    matchProfile();
    m_fftSize->setCurrentIndex(std::max(0, m_fftSize->findData(s.value("fftSize", 4096))));
    m_speed->setCurrentIndex(std::max(0, m_speed->findData(s.value("rowsPerSecond", 30))));
    m_average->setValue(s.value("average", 60).toInt());
    m_autoFloor->setChecked(s.value("autoFloor", true).toBool());
    m_floor->setValue(s.value("floor", -110).toInt());
    m_range->setValue(s.value("range", 60).toInt());
    m_theme->setCurrentIndex(std::max(0, m_theme->findData(s.value("theme"))));
    m_plan->setChecked(s.value("bandPlan", true).toBool());
    m_center->setChecked(s.value("centerVfo", false).toBool());
    m_times->setChecked(s.value("timeMarks", true).toBool());
    m_inBand->setChecked(s.value("spanInBand", false).toBool());
    m_peaks->setCurrentIndex(std::max(0, m_peaks->findData(s.value("peakHold", 0).toInt())));
    m_snap->setChecked(s.value("snap", true).toBool());
    m_showControls[0] = s.value("showControls", true).toBool();
    m_showControls[1] = s.value("showControlsFullScreen", false).toBool();
    // Signals would apply half-loaded settings.
    for (QObject *o : std::initializer_list<QObject *>{m_listen, m_sync, m_mode, m_width, m_nr, m_strength, m_volume, m_nb, m_nbLevel, m_autoNotch, m_peak})
        o->blockSignals(true);
    m_sync->setChecked(s.value("followRadio", true).toBool());
    m_mode->setCurrentIndex(std::max(0, m_mode->findData(s.value("mode", 2))));
    fillWidths();
    m_width->blockSignals(true);
    const int savedWidth = s.value("width").toInt();
    const bool symmetric = m_mode->currentData().toInt() == 4 || m_mode->currentData().toInt() == 5;
    if (savedWidth >= (symmetric ? 1000 : 50) && savedWidth <= (symmetric ? 15000 : 5000)) {
        selectWidth(savedWidth);
        if (!symmetric) m_localPitch = std::clamp(s.value("localFilterPitch").toInt(), 0, 3000);
    }
    for (size_t i = 0; i < m_nrFor.size(); ++i) {
        // Up to 0.15 there was one for all modes. The methods for voice only start with voice, AM and FM.
        int before = s.value("nrMethod", 0).toInt();
        if ((i == 1 || i == 2) && NoiseReducer::speechOnly(NrMethod(before))) before = 0;
        const QString key = QStringLiteral("nr/%1").arg(kNrKinds[i]);
        auto &nr = m_nrFor[i];
        nr.method = s.value(key + "Method", before).toInt();
        nr.strength = std::clamp(s.value(key + "Strength", s.value("nrStrength", 25)).toInt(), 0, 100);
        // Through 0.23 the DeepFilter slider mapped to 6–40 dB, then 100 at maximum.
        const int legacy = nr.strength == 100 ? 100 : qRound(6 + .34 * nr.strength);
        const int limit = nr.method == int(NrMethod::DeepFilter) ? legacy : 40;
        nr.limitDb = std::clamp(s.value(key + "DfnrLimitDb", limit).toInt(), 0, 100);
        nr.beta = std::clamp(s.value(key + "DfnrBeta", 0).toDouble(), 0., .30);
    }
    m_nrKind = std::max(0, nrKind(m_mode->currentData().toInt()));
    for (size_t i = 0; i < m_soundFor.size(); ++i) {
        const QString key = QStringLiteral("sound/%1").arg(kNrKinds[i]);
        Sound &v = m_soundFor[i];
        v.eq.on = s.value(key + "Eq", false).toBool();
        v.squelch = s.value(key + "Squelch", false).toBool();
        v.squelchDb = std::clamp(s.value(key + "SquelchDb", 6).toInt(), 1, 30);
        const QStringList bands = s.value(key + "Bands").toStringList();        // type:Hz:dB:Q
        readBands(v.eq, bands);
    }
    showSound();
    // 0.2 had less headroom: carry its setting over at the same loudness.
    m_volume->setValue(s.value("volumeLevel", qRound(s.value("volume", 40).toInt() * .632)).toInt());
    // Seed every group from the shared settings used through 0.25.
    const Processing legacy{s.value("blanker").toBool(), s.value("widebandBlanker").toBool(),
                            s.value("autoNotch").toBool(), s.value("cwPeak").toBool(),
                            std::clamp(s.value("blankerLevel", 50).toInt(), 0, 100),
                            std::clamp(s.value("widebandBlankerLevel", 50).toInt(), 0, 100), m_dsp->values()};
    for (size_t i = 0; i < m_processing.size(); ++i) {
        m_processing[i] = legacy;
        const QString key = QStringLiteral("processing/%1").arg(kNrKinds[i]);
        if (s.contains(key)) m_processing[i].read(s.value(key).toMap(), *m_dsp);
        m_dspProfiles[i] = s.value(QStringLiteral("dspProfiles/%1").arg(kNrKinds[i])).toMap();
    }
    m_dsp->setProfiles(kindName(m_nrKind), m_dspProfiles[size_t(m_nrKind)].keys());
    showReduction();
    m_listen->setCurrentIndex(std::max(0, m_listen->findData(s.value("listen", -1))));
    for (QObject *o : std::initializer_list<QObject *>{m_listen, m_sync, m_mode, m_width, m_nr, m_strength, m_volume, m_nb, m_nbLevel, m_autoNotch, m_peak})
        o->blockSignals(false);
    if (m_remember) m_remember->setChecked(s.value("remember", false).toBool());
    m_autoConnect->setChecked(s.value("autoConnect", false).toBool());
    m_connectAtStart = m_autoConnect->isChecked();
    for (int i = 0; i < 2; ++i)
        for (int b = 0; b < kBandCount; ++b) {
            const qint64 hz = s.value(QStringLiteral("bands/%1%2").arg(i ? "B" : "A").arg(kBands[b].name)).toLongLong();
            if (bandOf(hz) == b) m_bandHz[i][b] = hz;
        }
    m_skimmer->load(s);
    m_spots.apply(SpotDialog::load(s));
    if (m_spots.settings().notify && m_spots.alertsOn()) m_notifier.requestPermission();
    m_spots.log().refreshCountries();
    if (m_spots.settings().onSpectrum) m_labelTimer.start();
    const QStringList top = s.value("topButtons", QStringList{"pileup"}).toStringList();
    for (const TopButton &b : m_topButtons) b.shown->setChecked(top.contains(b.key));
    showTopButtons();
    m_skimList->setChecked(s.value("skimmerList", true).toBool());
    m_alsoPlain->setChecked(s.value("recordPlainAudio", false).toBool());
    m_keep->setCurrentIndex(std::max(0, m_keep->findData(s.value("keepMinutes", 3).toInt())));
    m_heardButton->setChecked(s.value("heardBy", false).toBool());
    m_eqButton->setChecked(s.value("equalizer", false).toBool());
    m_scopeButton->setChecked(s.value("audioSpectrum", false).toBool());
    m_skim->setChecked(s.value("skimmer", false).toBool());
    m_pileupButton->setChecked(s.value("pileup", false).toBool());
    m_clearButton->setChecked(s.value("findClear", false).toBool());
    if (QFile f(activityFile()); f.open(QIODevice::ReadOnly)) m_activity.load(f.readAll(), QDateTime::currentMSecsSinceEpoch());
    m_activityPanel->setHours(s.value("activityHours", 6).toInt());
    m_activityButton->setChecked(s.value("activity", false).toBool());
    m_stepSeconds = s.value("beaconSeconds", 195).toInt();      // only the tests set it
    m_beaconButton->setChecked(s.value("beacons", false).toBool());
    m_voice->load(s);
    m_voiceButton->setChecked(s.value("voice/shown", false).toBool());
    m_map->load(s);
    m_mapButton->setChecked(s.value("map/shown", false).toBool());
    m_memories->load(s);
    m_memoryButton->setChecked(s.value("memoriesShown", false).toBool());
    labelSpots();
    m_messages->load(s);
    m_messageButton->setChecked(s.value("messagesShown", false).toBool());
    if (!restoreGeometry(s.value("geometry").toByteArray())) resize(1180, 760);
    loadPassword();
}

void MainWindow::saveSettings()
{
    auto &s = *m_settings;
    s.setValue("host", m_host->text().trimmed());
    s.setValue("iqPort", m_iqPort->value());
    s.setValue("catPort", m_catPort->value());
    s.setValue("useCat", m_useCat->isChecked());
    s.setValue("autoConnect", m_autoConnect->isChecked());
    s.setValue("fftSize", m_fftSize->currentData());
    s.setValue("rowsPerSecond", m_speed->currentData());
    s.setValue("average", m_average->value());
    s.setValue("autoFloor", m_autoFloor->isChecked());
    s.setValue("floor", m_floor->value());
    s.setValue("range", m_range->value());
    s.setValue("theme", m_theme->currentData());
    s.setValue("bandPlan", m_plan->isChecked());
    s.setValue("centerVfo", m_center->isChecked());
    s.setValue("timeMarks", m_times->isChecked());
    s.setValue("spanInBand", m_inBand->isChecked());
    s.setValue("peakHold", m_peaks->currentData());
    s.setValue("snap", m_snap->isChecked());
    s.setValue("showControls", m_showControls[0]);
    s.setValue("showControlsFullScreen", m_showControls[1]);
    s.setValue("widebandBlanker", m_wnb->isChecked());
    s.setValue("widebandBlankerLevel", m_wnbLevel->value());
    s.setValue("listen", m_listen->currentData());
    s.setValue("followRadio", m_sync->isChecked());
    s.setValue("mode", m_playing ? m_liveMode : m_mode->currentData());
    s.setValue("width", m_playing ? m_liveWidth : m_width->currentData());
    s.setValue("localFilterPitch", m_localPitch);
    rememberReduction();
    for (size_t i = 0; i < m_nrFor.size(); ++i) {
        const QString key = QStringLiteral("nr/%1").arg(kNrKinds[i]);
        s.setValue(QStringLiteral("processing/%1").arg(kNrKinds[i]), m_processing[i].toMap());
        s.setValue(key + "Method", m_nrFor[i].method);
        s.setValue(key + "Strength", m_nrFor[i].strength);
        s.setValue(key + "DfnrLimitDb", m_nrFor[i].limitDb);
        s.setValue(key + "DfnrBeta", m_nrFor[i].beta);
    }
    for (size_t i = 0; i < m_soundFor.size(); ++i) {
        const QString key = QStringLiteral("sound/%1").arg(kNrKinds[i]);
        const Sound &v = m_soundFor[i];
        s.setValue(key + "Eq", v.eq.on);
        s.setValue(key + "Squelch", v.squelch);
        s.setValue(key + "SquelchDb", v.squelchDb);
        s.setValue(key + "Bands", savedBands(v.eq));
    }
    s.setValue("equalizer", m_eqButton->isChecked());
    s.setValue("audioSpectrum", m_scopeButton->isChecked());
    s.setValue("volumeLevel", m_volume->value());
    s.setValue("blanker", m_nb->isChecked());
    m_dsp->save(s);
    s.setValue("autoNotch", m_autoNotch->isChecked());
    s.setValue("cwPeak", m_peak->isChecked());
    QStringList notches;
    for (const Notch &n : m_notches) notches << QStringLiteral("%1:%2").arg(n.hz).arg(n.widthHz);
    s.setValue("notches", notches);
    s.setValue("blankerLevel", m_nbLevel->value());
    s.setValue("audioDevice", m_device->currentData());
    s.setValue("recordPlainAudio", m_alsoPlain->isChecked());
    s.setValue("keepMinutes", m_keep->currentData());
    for (int i = 0; i < 2; ++i)
        for (int b = 0; b < kBandCount; ++b)
            if (m_bandHz[i][b]) s.setValue(QStringLiteral("bands/%1%2").arg(i ? "B" : "A").arg(kBands[b].name), m_bandHz[i][b]);
    m_skimmer->save(s);
    QStringList top;
    for (const TopButton &b : m_topButtons) if (b.shown->isChecked()) top << b.key;
    s.setValue("topButtons", top);
    s.setValue("skimmerList", m_skimList->isChecked());
    s.setValue("heardBy", m_heardButton->isChecked());
    s.setValue("pileup", m_pileupButton->isChecked());
    s.setValue("findClear", m_clearButton->isChecked());
    s.setValue("activity", m_activityButton->isChecked());
    s.setValue("beacons", m_beaconButton->isChecked());
    m_voice->save(s);
    s.setValue("voice/shown", m_voiceButton->isChecked());
    m_map->save(s);
    s.setValue("map/shown", m_mapButton->isChecked());
    s.setValue("activityHours", m_activityPanel->hours());
    s.setValue("memoriesShown", m_memoryButton->isChecked());
    m_messages->save(s);
    s.setValue("messagesShown", m_messageButton->isChecked());
    SpotDialog::save(s, m_spots.settings());
    if (m_remember) s.setValue("remember", m_remember->isChecked());
    s.setValue("geometry", saveGeometry());
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (m_stepBand >= 0) {
        stopStepping(true);
        m_cat.settle();
    }
    saveSettings();
    saveActivity();
    if (m_cat.sending()) m_cat.stop();
    e->accept();
}

QString MainWindow::certKey() const
{
    return QStringLiteral("certificates/%1_%2").arg(m_host->text().trimmed().toLower()).arg(m_iqPort->value());
}

void MainWindow::connectTo(const QString &host, int iqPort, int catPort, const QString &password)
{
    m_host->setText(host);
    m_iqPort->setValue(iqPort);
    m_catPort->setValue(catPort);
    m_password->setText(password);
    beginConnection();
}

void MainWindow::toggleConnection()
{
    if (m_iqState == IqClient::State::Stopped) beginConnection();
    else endConnection();
}

void MainWindow::beginConnection()
{
    const QString host = m_host->text().trimmed();
    if (host.isEmpty()) {
        showSetup();
        statusBar()->showMessage(tr("Enter the K4's address"), 4000);
        return;
    }
    m_connectAtStart = false;
    closePlayback(false);
    QMetaObject::invokeMethod(m_conditioner, &IqConditioner::discard);
    QMetaObject::invokeMethod(m_history, &IqHistory::clear);
    m_setup->hide();
    m_profiles->setEnabled(false);
    saveSettings();
    for (auto *p : m_pan) p->clear();
    for (auto &c : m_clear) c.reset();
    m_pan[1]->hide();
    const QByteArray cert = QByteArray::fromHex(m_settings->value(certKey()).toByteArray());
    QMetaObject::invokeMethod(m_iq, [=, this, port = quint16(m_iqPort->value()), password = m_password->text()] {
        m_iq->start(host, port, password, cert);
    });
    if (m_useCat->isChecked()) m_cat.start(host, quint16(m_catPort->value()));
}

void MainWindow::endConnection()
{
    if (m_stepBand >= 0) {
        stopStepping(true);
        m_cat.settle();
    }
    setRecording(false);
    setAudioRecording(false);
    QMetaObject::invokeMethod(m_iq, &IqClient::stop);
    m_cat.stop();
}

void MainWindow::onIqState(IqClient::State state, const QString &message)
{
    m_iqState = state;
    m_iqMessage = message;
    const bool idle = state == IqClient::State::Stopped;
    for (auto *b : {m_connect, m_setupConnect}) b->setText(idle ? tr("Connect") : tr("Disconnect"));
    showConnection();
    for (QWidget *w : std::initializer_list<QWidget *>{m_host, m_iqPort, m_password, m_useCat, m_catPort, m_profiles})
        w->setEnabled(idle);
    if (state != IqClient::State::Streaming) m_streamLabel->clear();
    if (idle && !m_playing) QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);
    if (!m_playing) statusBar()->showMessage(message, state == IqClient::State::Streaming ? 4000 : 0);
    refreshPanels();
}

void MainWindow::onIqFailed(IqClient::Failure why, const QString &message)
{
    setRecording(false);
    setAudioRecording(false);
    m_cat.stop();
    if (why != IqClient::Failure::CertificateChanged) {
        QMessageBox::warning(this, tr("K4-IQ connection"), message);
        showSetup();
        return;
    }
    const auto answer = QMessageBox::warning(
        this, tr("Radio certificate changed"),
        tr("%1 presented a different certificate from the last login. This is expected if K4-IQ was "
           "reinstalled on the radio. Otherwise another device may be answering at this address.\n\n"
           "Trust the new certificate and connect?").arg(m_host->text()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer == QMessageBox::Yes) {
        m_settings->remove(certKey());
        beginConnection();
    }
}

void MainWindow::onRadioState(const RadioState &s)
{
    for (int i = 0; i < 2; ++i) {
        const VfoState &v = s.vfo[i];
        m_vfo[i]->setState(v, !s.transmitting && (i == 0 || s.subOn));
        m_vfo[i]->setRadio(s, i, !m_playing && m_cat.isOnline());
        m_vfo[i]->setToolTip(v.hz ? tr("Wheel over a digit to tune. Shift-wheel snaps to that digit. Double-click a digit to round to the nearest kHz.\n"
                                       "Click to choose the VFO for the band buttons.\n"
                                       "Click the mode or the filter width to change it.\n"
                                       "Filter pitch as sent by the K4: %1").arg(m_cat.rawFilterReplies()) : QString());
        if (const int band = bandOf(v.hz); band >= 0 && !m_playing && std::find(std::begin(beacons::kHz), std::end(beacons::kHz), v.hz) == std::end(beacons::kHz))
            m_bandHz[i][band] = v.hz;                   // the beacons' own frequencies are not for coming back to
        m_pan[i]->setVfo(v.rxHz(), s.passband(i));
        m_pan[i]->setFilterHandles((m_playing || m_cat.isOnline()) && !s.transmitting, v.mode == 4 || v.mode == 5);
        if (v.dbm && !s.transmitting && (i == 0 || s.subOn) && (!m_playing || m_asRecorded)) m_pan[i]->calibrate(*v.dbm);
    }
    // Only show the recorded TX markers while the VFOs still represent the
    // recorded frequencies. Playback controls never send these settings to CAT.
    const bool showTx = !m_playing || m_asRecorded;
    for (int i = 0; i < 2; ++i) {
        const bool here = showTx && i == s.txVfo();
        m_vfo[i]->setTransmit(here && s.split, here && s.xit);
        m_pan[i]->setTransmit(showTx && (s.split || s.xit) ? s.txHz() : 0, s.passband(s.txVfo()));
    }
    selectVfo(m_activeVfo);
    showOffsets();
    m_sub->setChecked(s.subShown());
    // Always there, so that nothing moves when it lights.
    m_txLabel->setStyleSheet(s.transmitting ? "background:#c62839;color:white;font-weight:bold;border-radius:6px;padding:4px 10px"
                                            : "background:#131e32;color:#55647e;font-weight:bold;border-radius:6px;padding:4px 10px");
    for (int i = 0; i < 2 && !m_playing; ++i)       // somewhere sensible to start without CAT
        if (!m_listenHz[i] && s.vfo[i].hz) m_listenHz[i] = s.vfo[i].rxHz();
    if (followsRadio()) applyAudio();
    followPileup();
    showMessages();
    followVoice();
    refreshPanels();
}

void MainWindow::refreshPanels()
{
    const QString text = m_playing ? m_paused ? tr("Paused") : tr("Playing")
                       : m_iqState != IqClient::State::Streaming ? m_iqMessage.isEmpty() ? tr("Not connected") : m_iqMessage
                       : radio().transmitting ? tr("Paused while transmitting")
                                                    : tr("Waiting for I/Q from the radio");
    for (auto *p : m_pan) {
        p->setIdleText(text);
        if (!p->isLive()) p->update();
    }
    if (m_pan[0]->isLive() && !m_pan[1]->isLive()) m_pan[1]->hide();
    if (m_pan[1]->isLive() && !m_pan[0]->isLive()) m_pan[0]->hide();
    if (m_pan[0]->isHidden() && m_pan[1]->isHidden()) m_pan[0]->show();
}

void MainWindow::keepInBand(int i)
{
    Slide &s = m_slide[i];
    if (!m_inBand->isChecked() || m_playing || !m_cat.isOnline() || radio().transmitting) {
        s = {};
        return;
    }
    const qint64 vfo = radio().vfo[i].hz, center = m_spanCenter[i];
    if (vfo != s.vfoHz || center != s.centerHz || m_spanRate[i] != s.rate) {
        if (bandOf(vfo) != bandOf(s.vfoHz) || m_spanRate[i] != s.rate) s.tries = 0;
        s.vfoHz = vfo;
        s.centerHz = center;
        s.rate = m_spanRate[i];
        s.still.start();
        return;
    }
    // Not while the knob turns, nor again before the last request can have taken effect.
    if (s.still.elapsed() < (s.tries ? 2000 : 500)) return;
    const qint64 wanted = centerInBand(vfo, center, s.rate);
    if (std::abs(wanted - center) <= 2000) {
        s.tries = 0;
        return;
    }
    // K4-IQ may be following the VFO instead of the panadapter: do not insist.
    if (s.tries >= 3 || !m_cat.setCenter(i, wanted)) return;
    ++s.tries;
    s.still.start();
}

void MainWindow::applyDisplay()
{
    m_floor->setEnabled(!m_autoFloor->isChecked());
    const DisplaySettings d{m_autoFloor->isChecked(), m_floor->value(), m_range->value(), m_average->value(),
                            m_theme->currentIndex(), m_plan->isChecked(), m_peaks->currentData().toInt(), m_times->isChecked(), m_center->isChecked(), m_spectrumPercent};
    for (auto *p : m_pan) p->setDisplay(d);
}


void MainWindow::applyAnalysis()
{
    QMetaObject::invokeMethod(m_engine, [e = m_engine, n = m_fftSize->currentData().toInt(),
                                         r = m_speed->currentData().toInt()] { e->configure(n, r); });
}

void MainWindow::passwordLoaded(const QString &password)
{
    if (m_password->text().isEmpty()) m_password->setText(password);
    if (!m_connectAtStart || m_playing || m_iqState != IqClient::State::Stopped) return;
    m_connectAtStart = false;
    if (m_password->text().isEmpty())
        statusBar()->showMessage(tr("Not connected at start: the password is not saved. Connect once to save it."), 8000);
    else
        beginConnection();
}

#ifdef HAVE_KEYCHAIN
void MainWindow::loadPassword()
{
    if (!m_remember->isChecked() || m_host->text().isEmpty()) return;
    auto *job = new QKeychain::ReadPasswordJob("com.aa5sh.shk4iq", this);
    job->setKey(m_host->text().trimmed());
    connect(job, &QKeychain::Job::finished, this, [this, job] {
        if (!m_remember->isChecked() || m_host->text().trimmed() != job->key()) return;
        passwordLoaded(job->error() ? QString() : job->textData());
    });
    job->start();
}

void MainWindow::storePassword()
{
    if (!m_remember->isChecked()) return;
    auto *job = new QKeychain::WritePasswordJob("com.aa5sh.shk4iq", this);
    job->setKey(m_host->text().trimmed());
    job->setTextData(m_password->text());
    connect(job, &QKeychain::Job::finished, this, [this, job] {
        if (job->error()) statusBar()->showMessage(tr("Could not save the password: %1").arg(job->errorString()), 6000);
    });
    job->start();
}
#else
// Without a keychain the password can come from the environment.
void MainWindow::loadPassword()
{
    QTimer::singleShot(0, this, [this, host = m_host->text()] {
        if (m_host->text() == host) passwordLoaded(qEnvironmentVariable("K4IQ_PASSWORD"));
    });
}
void MainWindow::storePassword() {}
#endif
