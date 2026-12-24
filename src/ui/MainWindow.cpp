#include "ui/MainWindow.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QVBoxLayout>
#include <map>
#include <tuple>
#ifdef HAVE_KEYCHAIN
#include <qt6keychain/keychain.h>
#endif

namespace {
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
QHBoxLayout *bar(QWidget *w)
{
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(10, 4, 10, 4);
    l->setSpacing(8);
    return l;
}
}

MainWindow::MainWindow(const QString &settingsFile)
    : m_settings(settingsFile.isEmpty() ? new QSettings : new QSettings(settingsFile, QSettings::IniFormat)),
      m_iq(new IqClient), m_conditioner(new IqConditioner), m_engine(new SpectrumEngine), m_audio(new AudioEngine)
{
    setWindowTitle("shK4-IQ");
    m_skimmer = new SkimmerPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, m_skimmer);
    m_skimmer->hide();
    auto *central = new QWidget;
    auto *column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(buildConnectionBar());
    column->addWidget(buildDisplayBar());
    column->addWidget(buildAudioBar());
    column->addWidget(buildRadioBar());
    m_split = new QSplitter(Qt::Vertical);
    m_split->setChildrenCollapsible(false);
    for (int i = 0; i < 2; ++i) {
        m_pan[i] = new PanadapterWidget(i ? "SUB" : "MAIN", kColors[i]);
        m_split->addWidget(m_pan[i]);
        connect(m_pan[i], &PanadapterWidget::tuneRequested, this, [this, i](qint64 hz) { tune(i, hz); });
        connect(m_pan[i], &PanadapterWidget::clicked, this, [this, i](qint64 hz) { listenAt(i, hz); });
    }
    m_pan[1]->hide();           // shown when SUB starts streaming
    column->addWidget(m_split, 1);
    setCentralWidget(central);

    m_skimmer->toggleViewAction()->setText(tr("CW skimmer"));
    connect(m_skimmer->toggleViewAction(), &QAction::toggled, m_skimmer, &SkimmerPanel::setOn);
    connect(m_skimmer, &SkimmerPanel::tuneRequested, this, [this](qint64 hz) {
        if (const int i = receiverFor(hz); i >= 0) tune(i, hz);
    });
    connect(m_skimmer, &SkimmerPanel::listenRequested, this, [this](qint64 hz) {
        const int i = receiverFor(hz);
        if (i < 0 || m_listen->currentData().toInt() < 0 || followsRadio()) return;
        m_mode->setCurrentIndex(m_mode->findData(3));       // CW
        listenAt(i, hz);
    });
    connect(m_skimmer, &SkimmerPanel::spotsChanged, this, [this](const QList<CwSpot> &spots) {
        m_heard = spots;
        m_spots.offer(spots);
        labelSpots();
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
    m_audio->moveToThread(&m_worker);
    connect(&m_worker, &QThread::finished, m_iq, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_engine, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_audio, &QObject::deleteLater);
    connect(&m_worker, &QThread::finished, m_conditioner, &QObject::deleteLater);
    connect(m_iq, &IqClient::frameReceived, m_conditioner, &IqConditioner::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_engine, &SpectrumEngine::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_audio, &AudioEngine::process);
    connect(m_conditioner, &IqConditioner::frameReady, m_skimmer->skimmer(), &CwSkimmer::process);
    connect(m_conditioner, &IqConditioner::pulseRate, this, [this](int n) {
        m_pulseLabel->setText(m_wnb->isChecked() ? tr("WNB %1 pulses/s").arg(n) : QString());
    });
    connect(m_audio, &AudioEngine::statusChanged, m_audioLabel, &QLabel::setText);
    connect(&m_devices, &QMediaDevices::audioOutputsChanged, this, [this] {
        fillDevices();
        // Reopen, so a new system default or a replugged device takes over.
        QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);
        applyAudio();
    });
    connect(m_engine, &SpectrumEngine::rowReady, this, [this](const SpectrumRowPtr &row) {
        if (m_iqState != IqClient::State::Streaming) return;    // late rows after Disconnect
        if (m_pan[row->channel]->isHidden()) {
            m_pan[row->channel]->show();
            m_split->setSizes({10000, 10000});      // share the height equally
        }
        m_pan[row->channel]->addRow(row);
        m_spanCenter[row->channel] = row->centerHz;
        m_spanRate[row->channel] = row->rate;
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
            [this](bool, const QString &message) { m_catLabel->setText(message); applyAudio(); });
    connect(&m_cat, &CatClient::stateChanged, this, &MainWindow::onRadioState);
    auto *tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, &MainWindow::refreshPanels);
    tick->start(500);

    m_worker.setObjectName("iq");
    m_worker.start();
    loadSettings();
    applyDisplay();
    applyAnalysis();
    applyConditioning();
    onRadioState({});
    applyAudio();
}

MainWindow::~MainWindow()
{
    // The panel closes itself after the members here are gone.
    m_skimmer->disconnect(this);
    m_skimmer->toggleViewAction()->disconnect(m_skimmer);
    m_labelTimer.stop();
    QMetaObject::invokeMethod(m_iq, &IqClient::stop, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(m_audio, &AudioEngine::stop, Qt::BlockingQueuedConnection);
    m_worker.quit();
    m_worker.wait();
}

QWidget *MainWindow::buildConnectionBar()
{
    auto *w = new QWidget;
    auto *l = bar(w);
    m_host = new QLineEdit;
    m_host->setPlaceholderText(tr("K4 address"));
    m_host->setMinimumWidth(150);
    m_iqPort = new QSpinBox;
    m_catPort = new QSpinBox;
    for (auto *p : {m_iqPort, m_catPort}) {
        p->setRange(1, 65535);
        p->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }
    m_password = new QLineEdit;
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setPlaceholderText(tr("IQ password"));
    m_password->setToolTip(tr("Set on the K4 under Fn → IQ → Setup → Access / Password"));
    m_useCat = new QCheckBox(tr("CAT"));
    m_useCat->setToolTip(tr("Read and tune the VFOs over the K4's CAT port"));
    m_connect = new QPushButton(tr("Connect"));
    l->addWidget(new QLabel(tr("Host")));
    l->addWidget(m_host, 1);
    l->addWidget(new QLabel(tr("IQ port")));
    l->addWidget(m_iqPort);
    l->addWidget(m_password, 1);
#ifdef HAVE_KEYCHAIN
    m_remember = new QCheckBox(tr("Remember"));
    m_remember->setToolTip(tr("Store the password in the system keychain after a successful login"));
    l->addWidget(m_remember);
#endif
    l->addWidget(m_useCat);
    l->addWidget(m_catPort);
    l->addWidget(m_connect);
    connect(m_connect, &QPushButton::clicked, this, &MainWindow::toggleConnection);
    connect(m_password, &QLineEdit::returnPressed, this, &MainWindow::toggleConnection);
    return w;
}

QWidget *MainWindow::buildDisplayBar()
{
    auto *w = new QWidget;
    auto *l = bar(w);
    m_fftSize = new QComboBox;
    for (int n = 1024; n <= 32768; n *= 2) m_fftSize->addItem(QString::number(n), n);
    m_speed = new QComboBox;
    for (int r : {10, 20, 30, 60}) m_speed->addItem(tr("%1 rows/s").arg(r), r);
    m_average = slider(0, 95, 60, tr("Trace averaging"));
    m_autoFloor = new QCheckBox(tr("Auto floor"));
    m_autoFloor->setToolTip(tr("Follow the noise floor"));
    m_floor = slider(-170, -20, -110, tr("Level at the bottom of the display, dB"));
    m_range = slider(20, 120, 60, tr("Displayed range, dB"));
    auto *full = new QPushButton(tr("Full span"));
    l->addWidget(new QLabel(tr("FFT")));
    l->addWidget(m_fftSize);
    l->addWidget(new QLabel(tr("Speed")));
    l->addWidget(m_speed);
    l->addWidget(new QLabel(tr("Average")));
    l->addWidget(m_average);
    l->addWidget(m_autoFloor);
    l->addWidget(m_floor);
    l->addWidget(new QLabel(tr("Range")));
    l->addWidget(m_range);
    m_wnb = new QCheckBox(tr("WNB"));
    m_wnb->setToolTip(tr("Wideband noise blanker: finds pulses across the whole span, even under strong signals,\n"
                         "and repairs them before both the spectrum and the audio."));
    m_wnbLevel = slider(0, 100, 50, tr("Wideband blanker level"));
    l->addSpacing(12);
    l->addWidget(m_wnb);
    l->addWidget(m_wnbLevel);
    l->addStretch();
    auto *skim = new QCheckBox(tr("CW skimmer"));
    skim->setToolTip(tr("Find and decode every CW signal in the span"));
    l->addWidget(skim);
    auto *spots = new QPushButton(tr("Spots…"));
    spots->setToolTip(tr("Connect DX clusters, and send all spots to your logger"));
    connect(spots, &QPushButton::clicked, this, &MainWindow::showSpots);
    l->addWidget(spots);
    connect(skim, &QCheckBox::toggled, this, [this](bool on) { m_skimmer->setVisible(on); });
    connect(m_skimmer->toggleViewAction(), &QAction::toggled, skim, &QCheckBox::setChecked);
    connect(m_wnb, &QCheckBox::toggled, this, &MainWindow::applyConditioning);
    connect(m_wnbLevel, &QSlider::valueChanged, this, &MainWindow::applyConditioning);
    l->addWidget(full);
    for (auto *c : {m_fftSize, m_speed}) connect(c, &QComboBox::currentIndexChanged, this, &MainWindow::applyAnalysis);
    for (auto *s : {m_average, m_floor, m_range}) connect(s, &QSlider::valueChanged, this, &MainWindow::applyDisplay);
    connect(m_autoFloor, &QCheckBox::toggled, this, &MainWindow::applyDisplay);
    connect(full, &QPushButton::clicked, this, [this] { for (auto *p : m_pan) p->showFullSpan(); });
    return w;
}

QWidget *MainWindow::buildRadioBar()
{
    auto *w = new QWidget;
    auto *l = bar(w);
    for (int i = 0; i < 2; ++i) {
        m_vfoLabel[i] = new QLabel;
        m_vfoLabel[i]->setTextFormat(Qt::RichText);
        l->addWidget(m_vfoLabel[i]);
        l->addSpacing(24);
    }
    l->addStretch();
    m_txLabel = new QLabel(tr(" TX "));
    m_txLabel->setStyleSheet("background:#c62839;color:white;font-weight:bold;border-radius:3px;padding:2px 8px");
    l->addWidget(m_txLabel);
    return w;
}

QWidget *MainWindow::buildAudioBar()
{
    auto *w = new QWidget;
    auto *l = bar(w);
    m_listen = new QComboBox;
    m_listen->addItem(tr("Off"), -1);
    m_listen->addItem("MAIN", 0);
    m_listen->addItem("SUB", 1);
    m_follow = new QCheckBox(tr("Follow K4"));
    m_follow->setToolTip(tr("Listen where the K4 is tuned, with its mode and filter.\n"
                            "Off: click the spectrum to listen anywhere in it without retuning the radio."));
    m_mode = new QComboBox;
    for (int mode : {1, 2, 3, 5, 4}) m_mode->addItem(RadioState::modeName(mode), mode);
    m_width = new QComboBox;
    m_nr = new QComboBox;
    for (NrMethod m : allNrMethods)
        if (NoiseReducer::available(m)) m_nr->addItem(NoiseReducer::label(m), int(m));
    m_nb = new QCheckBox(tr("NB"));
    m_nb->setToolTip(tr("Noise blanker: cuts out clicks and line noise before the filters.\n"
                        "Works on the audio, not the spectrum."));
    m_nbLevel = slider(0, 100, 50, tr("Noise blanker level. Turn it down if strong signals sound rough"));
    m_strength = slider(0, 100, 50, tr("Noise reduction strength"));
    m_volume = slider(0, 100, 40, tr("Volume"));
    m_device = new QComboBox;
    m_device->setToolTip(tr("Sound output"));
    m_device->setMaximumWidth(190);
    fillDevices();
    l->addWidget(new QLabel(tr("Listen")));
    l->addWidget(m_listen);
    l->addWidget(m_follow);
    l->addWidget(m_mode);
    l->addWidget(m_width);
    l->addWidget(m_nb);
    l->addWidget(m_nbLevel);
    l->addWidget(new QLabel(tr("NR")));
    l->addWidget(m_nr);
    l->addWidget(m_strength);
    l->addWidget(new QLabel(tr("Volume")));
    l->addWidget(m_volume);
    l->addStretch();
    l->addWidget(m_device);
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] { fillWidths(); applyAudio(); });
    for (auto *c : {m_listen, m_width, m_nr, m_device})
        connect(c, &QComboBox::currentIndexChanged, this, &MainWindow::applyAudio);
    connect(m_nb, &QCheckBox::toggled, this, &MainWindow::applyAudio);
    for (auto *s : {m_nbLevel, m_strength, m_volume}) connect(s, &QSlider::valueChanged, this, &MainWindow::applyAudio);
    connect(m_follow, &QCheckBox::toggled, this, [this](bool on) {
        // Start from where the radio is, so unticking changes nothing audible.
        const RadioState &r = m_cat.state();
        for (int i = 0; i < 2 && !on; ++i)
            if (r.vfo[i].hz) m_listenHz[i] = r.vfo[i].rxHz();
        if (const int i = m_listen->currentData().toInt(); !on && i >= 0 && r.vfo[i].hz) {
            const int mode = r.vfo[i].mode;
            const int local = mode == 6 ? 2 : mode == 9 ? 1 : mode == 7 ? 3 : mode;
            if (const int k = m_mode->findData(local); k >= 0) m_mode->setCurrentIndex(k);
        }
        applyAudio();
    });
    fillWidths();
    return w;
}

void MainWindow::fillWidths()
{
    static const std::map<int, std::pair<std::vector<int>, int>> widths{
        {1, {{1800, 2100, 2400, 2700, 3000, 3600}, 2700}}, {2, {{1800, 2100, 2400, 2700, 3000, 3600}, 2700}},
        {3, {{100, 250, 400, 500, 800, 1000}, 500}}, {4, {{9000, 12000, 15000}, 12000}},
        {5, {{4000, 6000, 8000, 10000}, 6000}}};
    const auto &[list, preferred] = widths.at(m_mode->currentData().toInt());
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

bool MainWindow::followsRadio() const { return m_follow->isChecked() && m_cat.isOnline(); }

void MainWindow::showSpots()
{
    if (!m_spotDialog) {
        m_spotDialog = new SpotDialog(&m_spots, this);
        connect(m_spotDialog, &SpotDialog::saved, this, [this] {
            saveSettings();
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

void MainWindow::labelSpots()
{
    QList<SpotLabel> labels;
    for (const CwSpot &s : m_heard)
        if (s.active || !s.call.isEmpty()) labels.push_back({s.hz, s.call, SkimmerPanel::color(s)});
    if (m_spots.settings().onSpectrum)
        for (const ClusterSpot &s : m_spots.recent()) {
            if (receiverFor(s.hz) < 0) continue;
            // Not a second time what is already named there.
            if (std::any_of(labels.begin(), labels.end(), [&s](auto &l) { return l.text == s.call && std::abs(l.hz - s.hz) < 1500; })) continue;
            labels.push_back({s.hz, s.call, s.pota ? QColor(130, 220, 130) : QColor(200, 165, 255)});
        }
    for (auto *p : m_pan) p->setSpots(labels);
}

int MainWindow::receiverFor(qint64 hz) const
{
    const int first = std::max(0, m_listen->currentData().toInt());     // the one in use, if both could
    for (int i : {first, 1 - first})
        if (m_pan[i]->isLive() && std::abs(hz - m_spanCenter[i]) < m_spanRate[i] / 2) return i;
    return -1;
}

void MainWindow::tune(int channel, qint64 hz)
{
    if (!m_cat.tune(channel, hz))
        statusBar()->showMessage(m_cat.state().transmitting ? tr("Not tuning while the K4 is transmitting")
                                                            : tr("Tuning needs the CAT connection"), 4000);
}

void MainWindow::listenAt(int channel, qint64 hz)
{
    if (m_listen->currentData().toInt() < 0 || followsRadio()) return;
    m_listenHz[channel] = hz;
    m_listen->setCurrentIndex(m_listen->findData(channel));
    applyAudio();
}

void MainWindow::applyAudio()
{
    AudioSettings a;
    a.channel = m_listen->currentData().toInt();
    a.nr = NrMethod(m_nr->currentData().toInt());
    a.strength = float(m_strength->value()) / 100;
    a.blanker = m_nb->isChecked();
    a.blankerLevel = float(m_nbLevel->value()) / 100;
    a.volume = float(m_volume->value()) / 100;
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        if (d.id() == m_device->currentData().toByteArray()) a.device = d;

    const bool follow = followsRadio();
    m_mode->setEnabled(!follow);
    m_width->setEnabled(!follow);
    m_nbLevel->setEnabled(a.blanker);
    m_strength->setEnabled(a.nr != NrMethod::Off);
    if (a.channel >= 0) {
        const RadioState &r = m_cat.state();
        const VfoState &v = r.vfo[a.channel];
        Tuning &t = a.tuning;
        t.mode = follow ? v.mode : m_mode->currentData().toInt();
        t.tuneHz = follow ? v.rxHz() : m_listenHz[a.channel];
        if (r.cwPitchHz) t.cwPitchHz = r.cwPitchHz;
        const auto pass = follow ? r.passband(a.channel) : std::nullopt;
        if (pass) {
            std::tie(t.lowHz, t.highHz) = *pass;
        } else {
            const int w = follow && v.bandwidthHz ? v.bandwidthHz : follow ? 2700 : m_width->currentData().toInt();
            const bool upper = t.mode == 2 || t.mode == 6, lower = t.mode == 1 || t.mode == 9;
            t.lowHz = upper ? 150 : lower ? -150 - w : -w / 2;
            t.highHz = upper ? 150 + w : lower ? -150 : w / 2;
        }
    }
    for (int i = 0; i < 2; ++i) {
        const bool here = i == a.channel && !follow;
        m_pan[i]->setListening(here ? a.tuning.tuneHz : 0, std::pair{a.tuning.lowHz, a.tuning.highHz});
    }
    QMetaObject::invokeMethod(m_audio, [e = m_audio, a] { e->configure(a); });
}

void MainWindow::loadSettings()
{
    auto &s = *m_settings;
    m_host->setText(s.value("host").toString());
    m_iqPort->setValue(s.value("iqPort", IqProtocol::kDefaultPort).toInt());
    m_catPort->setValue(s.value("catPort", CatClient::kDefaultPort).toInt());
    m_useCat->setChecked(s.value("useCat", true).toBool());
    m_fftSize->setCurrentIndex(std::max(0, m_fftSize->findData(s.value("fftSize", 4096))));
    m_speed->setCurrentIndex(std::max(0, m_speed->findData(s.value("rowsPerSecond", 30))));
    m_average->setValue(s.value("average", 60).toInt());
    m_autoFloor->setChecked(s.value("autoFloor", true).toBool());
    m_floor->setValue(s.value("floor", -110).toInt());
    m_range->setValue(s.value("range", 60).toInt());
    m_wnb->setChecked(s.value("widebandBlanker", false).toBool());
    m_wnbLevel->setValue(s.value("widebandBlankerLevel", 50).toInt());
    // Signals would apply half-loaded settings.
    for (QObject *o : std::initializer_list<QObject *>{m_listen, m_follow, m_mode, m_width, m_nr, m_strength, m_volume, m_nb, m_nbLevel})
        o->blockSignals(true);
    m_follow->setChecked(s.value("followRadio", true).toBool());
    m_mode->setCurrentIndex(std::max(0, m_mode->findData(s.value("mode", 2))));
    fillWidths();
    m_width->blockSignals(true);
    if (const int k = m_width->findData(s.value("width")); k >= 0) m_width->setCurrentIndex(k);
    m_nr->setCurrentIndex(std::max(0, m_nr->findData(s.value("nrMethod", 0))));
    m_strength->setValue(s.value("nrStrength", 50).toInt());
    // 0.2 had less headroom: carry its setting over at the same loudness.
    m_volume->setValue(s.value("volumeLevel", qRound(s.value("volume", 40).toInt() * .632)).toInt());
    m_nb->setChecked(s.value("blanker", false).toBool());
    m_nbLevel->setValue(s.value("blankerLevel", 50).toInt());
    m_listen->setCurrentIndex(std::max(0, m_listen->findData(s.value("listen", -1))));
    for (QObject *o : std::initializer_list<QObject *>{m_listen, m_follow, m_mode, m_width, m_nr, m_strength, m_volume, m_nb, m_nbLevel})
        o->blockSignals(false);
    if (m_remember) m_remember->setChecked(s.value("remember", false).toBool());
    m_skimmer->load(s);
    m_spots.apply(SpotDialog::load(s));
    if (m_spots.settings().onSpectrum) m_labelTimer.start();
    m_skimmer->setVisible(s.value("skimmer", false).toBool());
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
    s.setValue("fftSize", m_fftSize->currentData());
    s.setValue("rowsPerSecond", m_speed->currentData());
    s.setValue("average", m_average->value());
    s.setValue("autoFloor", m_autoFloor->isChecked());
    s.setValue("floor", m_floor->value());
    s.setValue("range", m_range->value());
    s.setValue("widebandBlanker", m_wnb->isChecked());
    s.setValue("widebandBlankerLevel", m_wnbLevel->value());
    s.setValue("listen", m_listen->currentData());
    s.setValue("followRadio", m_follow->isChecked());
    s.setValue("mode", m_mode->currentData());
    s.setValue("width", m_width->currentData());
    s.setValue("nrMethod", m_nr->currentData());
    s.setValue("nrStrength", m_strength->value());
    s.setValue("volumeLevel", m_volume->value());
    s.setValue("blanker", m_nb->isChecked());
    s.setValue("blankerLevel", m_nbLevel->value());
    s.setValue("audioDevice", m_device->currentData());
    m_skimmer->save(s);
    SpotDialog::save(s, m_spots.settings());
    if (m_remember) s.setValue("remember", m_remember->isChecked());
    s.setValue("geometry", saveGeometry());
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    saveSettings();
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
        m_host->setFocus();
        statusBar()->showMessage(tr("Enter the K4's address"), 4000);
        return;
    }
    saveSettings();
    for (auto *p : m_pan) p->clear();
    m_pan[1]->hide();
    const QByteArray cert = QByteArray::fromHex(m_settings->value(certKey()).toByteArray());
    QMetaObject::invokeMethod(m_iq, [=, this, port = quint16(m_iqPort->value()), password = m_password->text()] {
        m_iq->start(host, port, password, cert);
    });
    if (m_useCat->isChecked()) m_cat.start(host, quint16(m_catPort->value()));
}

void MainWindow::endConnection()
{
    QMetaObject::invokeMethod(m_iq, &IqClient::stop);
    m_cat.stop();
}

void MainWindow::onIqState(IqClient::State state, const QString &message)
{
    m_iqState = state;
    m_iqMessage = message;
    const bool idle = state == IqClient::State::Stopped;
    m_connect->setText(idle ? tr("Connect") : tr("Disconnect"));
    for (QWidget *w : std::initializer_list<QWidget *>{m_host, m_iqPort, m_password, m_useCat, m_catPort})
        w->setEnabled(idle);
    if (state != IqClient::State::Streaming) m_streamLabel->clear();
    if (idle) QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);
    statusBar()->showMessage(message);
    refreshPanels();
}

void MainWindow::onIqFailed(IqClient::Failure why, const QString &message)
{
    m_cat.stop();
    if (why != IqClient::Failure::CertificateChanged) {
        QMessageBox::warning(this, tr("K4-IQ connection"), message);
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
        m_vfoLabel[i]->setVisible(v.hz > 0);
        QString text = QStringLiteral("<span style='color:%1'>VFO %2</span> &nbsp;<b style='font-size:18pt'>%3.%4.%5</b>"
                                      " &nbsp;%6").arg(kColors[i].name(), i ? "B" : "A").arg(v.hz / 1000000)
            .arg(v.hz / 1000 % 1000, 3, 10, QChar('0')).arg(v.hz % 1000, 3, 10, QChar('0'))
            .arg(RadioState::modeName(v.mode));
        if (v.rit) text += QStringLiteral(" &nbsp;RIT %1%2").arg(v.ritHz >= 0 ? "+" : "").arg(v.ritHz);
        if (v.bandwidthHz) text += QStringLiteral(" &nbsp;%1 Hz").arg(v.bandwidthHz);
        if (v.dbm && (i == 0 || s.subOn)) text += QStringLiteral(" &nbsp;<b>%1</b>").arg(RadioState::sUnits(*v.dbm));
        m_vfoLabel[i]->setText(text);
        m_vfoLabel[i]->setToolTip(tr("Filter pitch as sent by the K4: %1").arg(m_cat.rawFilterReplies()));
        m_pan[i]->setVfo(v.rxHz(), s.passband(i));
        if (v.dbm && !s.transmitting && (i == 0 || s.subOn)) m_pan[i]->calibrate(*v.dbm);
    }
    m_txLabel->setVisible(s.transmitting);
    for (int i = 0; i < 2; ++i)         // somewhere sensible to start without CAT
        if (!m_listenHz[i] && s.vfo[i].hz) m_listenHz[i] = s.vfo[i].rxHz();
    if (followsRadio()) applyAudio();
    refreshPanels();
}

void MainWindow::refreshPanels()
{
    const QString text = m_iqState != IqClient::State::Streaming ? m_iqMessage.isEmpty() ? tr("Not connected") : m_iqMessage
                       : m_cat.state().transmitting ? tr("Paused while transmitting")
                                                    : tr("Waiting for I/Q from the radio");
    for (auto *p : m_pan) {
        p->setIdleText(text);
        if (!p->isLive()) p->update();
    }
    if (m_pan[0]->isLive() && !m_pan[1]->isLive()) m_pan[1]->hide();
    if (m_pan[1]->isLive() && !m_pan[0]->isLive()) m_pan[0]->hide();
    if (m_pan[0]->isHidden() && m_pan[1]->isHidden()) m_pan[0]->show();
}

void MainWindow::applyDisplay()
{
    m_floor->setEnabled(!m_autoFloor->isChecked());
    const DisplaySettings d{m_autoFloor->isChecked(), m_floor->value(), m_range->value(), m_average->value()};
    for (auto *p : m_pan) p->setDisplay(d);
}

void MainWindow::applyConditioning()
{
    m_wnbLevel->setEnabled(m_wnb->isChecked());
    if (!m_wnb->isChecked()) m_pulseLabel->clear();
    QMetaObject::invokeMethod(m_conditioner, [c = m_conditioner, on = m_wnb->isChecked(),
                                              v = float(m_wnbLevel->value()) / 100] { c->configure(on, v); });
}

void MainWindow::applyAnalysis()
{
    QMetaObject::invokeMethod(m_engine, [e = m_engine, n = m_fftSize->currentData().toInt(),
                                         r = m_speed->currentData().toInt()] { e->configure(n, r); });
}

#ifdef HAVE_KEYCHAIN
void MainWindow::loadPassword()
{
    if (!m_remember->isChecked() || m_host->text().isEmpty()) return;
    auto *job = new QKeychain::ReadPasswordJob("com.aa5sh.shk4iq", this);
    job->setKey(m_host->text());
    connect(job, &QKeychain::Job::finished, this, [this, job] {
        if (!job->error() && m_password->text().isEmpty()) m_password->setText(job->textData());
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
void MainWindow::loadPassword() {}
void MainWindow::storePassword() {}
#endif
