#include "ui/MainWindow.h"
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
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
QPushButton *toggle(const QString &text, const QString &tip)
{
    auto *b = new QPushButton(text);
    b->setCheckable(true);
    b->setToolTip(tip);
    return b;
}
const char *kStyle = R"(
#central { background: #0d1524; }
#strip { background: #131e32; border: 1px solid #26344d; border-radius: 8px; }
#central QLabel { color: #e4ebf5; }
#central QLabel#dim { color: #93a5c1; }
#central QPushButton { background: #1f2d47; color: #c9d6ea; border: 1px solid #1f2d47; border-radius: 6px; padding: 4px 10px; }
#central QPushButton:hover { border-color: #46608f; }
#central QPushButton:focus { border-color: #5d7fbd; }
#central QPushButton:pressed { background: #2a3a58; }
#central QPushButton:checked { background: #085041; color: #9fe1cb; border-color: #0f6e56; }
)";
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
    central->setObjectName("central");
    central->setAttribute(Qt::WA_StyledBackground);
    central->setStyleSheet(kStyle);
    buildSetup();
    buildDisplay();
    column->addWidget(buildHeader());
    m_audioStrip = buildAudioStrip();
    column->addWidget(m_audioStrip);
    m_split = new QSplitter(Qt::Vertical);
    m_split->setChildrenCollapsible(false);
    for (int i = 0; i < 2; ++i) {
        m_pan[i] = new PanadapterWidget(i ? "SUB" : "MAIN", kColors[i]);
        m_split->addWidget(m_pan[i]);
        connect(m_pan[i], &PanadapterWidget::tuneRequested, this, [this, i](qint64 hz) { tune(i, hz); });
        connect(m_pan[i], &PanadapterWidget::stepRequested, this, [this, i](int steps) {
            const VfoState &v = m_cat.state().vfo[i];
            if (!v.hz) tune(i, 0);              // says why not
            else m_vfo[i]->nudge(qint64(steps) * (v.stepHz ? v.stepHz : 10));
        });
        connect(m_pan[i], &PanadapterWidget::clicked, this, [this, i](qint64 hz) { listenAt(i, hz); });
    }
    m_pan[1]->hide();           // shown when SUB starts streaming
    column->addWidget(m_split, 1);
    setCentralWidget(central);

    m_skimmer->toggleViewAction()->setText(tr("CW skimmer"));
    buildMenu();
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
        m_skim->setText(spots.isEmpty() ? tr("CW skimmer") : tr("CW skimmer  %1").arg(spots.size()));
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
            [this](bool, const QString &message) { m_catLabel->setText(message); showConnection(); applyAudio(); });
    connect(&m_cat, &CatClient::stateChanged, this, &MainWindow::onRadioState);
    auto *tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, &MainWindow::refreshPanels);
    tick->start(500);

    m_worker.setObjectName("iq");
    m_worker.start();
    loadSettings();
    applyLayout();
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

void MainWindow::buildSetup()
{
    m_setup = new QDialog(this);
    m_setup->setWindowTitle(tr("Setup"));
    m_host = new QLineEdit;
    m_host->setPlaceholderText(tr("K4 address"));
    m_host->setMinimumWidth(240);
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
    m_useCat = new QCheckBox(tr("Read and tune the VFOs (CAT)"));
    m_device = new QComboBox;
    fillDevices();
    auto *form = new QFormLayout(m_setup);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->addRow(tr("K4 address"), m_host);
    form->addRow(tr("Password"), m_password);
#ifdef HAVE_KEYCHAIN
    m_remember = new QCheckBox(tr("Remember the password"));
    m_remember->setToolTip(tr("Store the password in the system keychain after a successful login"));
    form->addRow(QString(), m_remember);
#endif
    m_autoConnect = new QCheckBox(tr("Connect when the app opens"));
    form->addRow(QString(), m_autoConnect);
#ifdef HAVE_KEYCHAIN
    // It needs the password, which is otherwise stored only at login.
    connect(m_autoConnect, &QCheckBox::toggled, this, [this](bool on) { if (on) m_remember->setChecked(true); });
    connect(m_remember, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) m_autoConnect->setChecked(false);
        else if (m_iqState == IqClient::State::Streaming) storePassword();
    });
#endif
    form->addRow(tr("IQ port"), m_iqPort);
    form->addRow(QString(), m_useCat);
    form->addRow(tr("CAT port"), m_catPort);
    form->addRow(tr("Sound output"), m_device);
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
    auto *form = new QFormLayout(m_display);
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

    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    m_dot = new QLabel;
    m_dot->setFixedSize(10, 10);
    m_status = new QLabel;
    m_status->setObjectName("dim");
    m_txLabel = new QLabel(tr("TX"));
    m_connect = new QPushButton(tr("Connect"));
    m_skim = toggle(tr("CW skimmer"), tr("Find and decode every CW signal in the span"));
    auto *spots = new QPushButton(tr("Spots…"));
    spots->setToolTip(tr("Connect DX clusters, and send all spots to your logger"));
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
    top->addWidget(m_dot);
    top->addWidget(m_status);
    top->addWidget(m_connect);
    top->addSpacing(8);
    top->addWidget(m_txLabel);
    top->addStretch();
    for (QWidget *b : std::initializer_list<QWidget *>{m_skim, spots, m_displayButton, setup, controls}) top->addWidget(b);
    column->addLayout(top);

    auto *vfos = new QHBoxLayout;
    vfos->setSpacing(8);
    for (int i = 0; i < 2; ++i) {
        m_vfo[i] = new VfoPanel(i ? tr("B  SUB") : tr("A  MAIN"), kColors[i]);
        vfos->addWidget(m_vfo[i], 1);
        connect(m_vfo[i], &VfoPanel::activated, this, [this, i] { selectVfo(i); });
        connect(m_vfo[i], &VfoPanel::tuneRequested, this, [this, i](qint64 hz) {
            if (!tune(i, hz)) m_vfo[i]->cancelTuning();
        });
    }
    column->addLayout(vfos);

    m_bandRow = new QWidget;
    auto *bands = new QHBoxLayout(m_bandRow);
    bands->setContentsMargins(0, 0, 0, 0);
    bands->setSpacing(6);
    m_bands = new QButtonGroup(this);
    m_bands->setExclusive(false);       // the radio decides which one is lit
    for (int i = 0; i < kBandCount; ++i) {
        auto *b = toggle(kBands[i].name, tr("%1 meters, where you last were on it").arg(kBands[i].name));
        m_bands->addButton(b, i);
        bands->addWidget(b);
    }
    bands->addStretch();
    m_sub = toggle(tr("SUB"), tr("Turn the K4's sub receiver on or off, together with its panadapter"));
    bands->addWidget(m_sub);
    connect(m_sub, &QPushButton::clicked, this, [this](bool on) {
        m_sub->setChecked(m_cat.state().subShown());    // changes when the radio has done it
        if (!m_cat.showSub(on)) tune(1, 0);             // says why not
    });
    auto *full = new QPushButton(tr("Full span"));
    full->setToolTip(tr("Undo zooming and panning"));
    bands->addWidget(full);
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
    connect(m_skim, &QPushButton::toggled, this, [this](bool on) { m_skimmer->setVisible(on); });
    connect(m_skimmer->toggleViewAction(), &QAction::toggled, m_skim, &QPushButton::setChecked);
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
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(10, 6, 10, 6);
    l->setSpacing(8);
    m_listen = new QComboBox;
    m_listen->addItem(tr("Audio off"), -1);
    m_listen->addItem("MAIN", 0);
    m_listen->addItem("SUB", 1);
    m_listen->setToolTip(tr("Receiver to listen to"));
    m_mute = toggle(tr("Mute"), tr("Silence the app without losing the volume setting"));
    m_volume = slider(0, 100, 40, tr("Volume"));
    m_nb = toggle(tr("NB"), tr("Noise blanker: cuts out clicks and line noise before the filters.\n"
                               "Works on the audio, not the spectrum."));
    m_nbLevel = slider(0, 100, 50, tr("Noise blanker level. Turn it down if strong signals sound rough"));
    m_wnb = toggle(tr("WNB"), tr("Wideband noise blanker: finds pulses across the whole span, even under strong signals,\n"
                                 "and repairs them before both the spectrum and the audio."));
    m_wnbLevel = slider(0, 100, 50, tr("Wideband blanker level"));
    m_nr = new QComboBox;
    m_nr->setToolTip(tr("Noise reduction method"));
    for (NrMethod m : allNrMethods)
        if (NoiseReducer::available(m)) m_nr->addItem(NoiseReducer::label(m), int(m));
    m_strength = slider(0, 100, 50, tr("Noise reduction strength"));
    for (auto *s : {m_nbLevel, m_wnbLevel}) s->setFixedWidth(60);
    m_follow = toggle(tr("Follow K4"), tr("Listen where the K4 is tuned, with its mode and filter.\n"
                                          "Off: click the spectrum to listen anywhere in it without retuning the radio."));
    m_mode = new QComboBox;
    for (int mode : {1, 2, 3, 5, 4}) m_mode->addItem(RadioState::modeName(mode), mode);
    m_width = new QComboBox;
    for (QWidget *c : std::initializer_list<QWidget *>{m_listen, m_volume, m_mute}) l->addWidget(c);
    l->addSpacing(10);
    for (QWidget *c : std::initializer_list<QWidget *>{m_nb, m_nbLevel, m_wnb, m_wnbLevel}) l->addWidget(c);
    l->addSpacing(10);
    l->addWidget(new QLabel(tr("NR")));
    l->addWidget(m_nr);
    l->addWidget(m_strength);
    l->addStretch();
    for (QWidget *c : std::initializer_list<QWidget *>{m_mode, m_width, m_follow}) l->addWidget(c);
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] { fillWidths(); applyAudio(); });
    for (auto *c : {m_listen, m_width, m_nr}) connect(c, &QComboBox::currentIndexChanged, this, &MainWindow::applyAudio);
    for (auto *b : {m_nb, m_mute}) connect(b, &QPushButton::toggled, this, &MainWindow::applyAudio);
    for (auto *s : {m_nbLevel, m_strength, m_volume}) connect(s, &QSlider::valueChanged, this, &MainWindow::applyAudio);
    connect(m_wnb, &QPushButton::toggled, this, &MainWindow::applyConditioning);
    connect(m_wnbLevel, &QSlider::valueChanged, this, &MainWindow::applyConditioning);
    connect(m_follow, &QPushButton::toggled, this, [this](bool on) {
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
    return outer;
}

void MainWindow::buildMenu()
{
    // Not "View": macOS adds a full-screen item of its own to a menu of that name.
    QMenu *menu = menuBar()->addMenu(tr("Display"));
    menu->addAction(m_controls);
    menu->addAction(m_skimmer->toggleViewAction());
    menu->addAction(tr("Full Span"), QKeySequence(Qt::CTRL | Qt::Key_0), this, [this] { for (auto *p : m_pan) p->showFullSpan(); });
    menu->addSeparator();
    menu->addAction(tr("Full Screen"), QKeySequence(QKeySequence::FullScreen), this,
                    [this] { setWindowState(windowState() ^ Qt::WindowFullScreen); });
    connect(m_controls, &QAction::toggled, this, [this](bool on) {
        m_showControls[isFullScreen()] = on;
        applyLayout();
    });
    // While hidden, the status bar still comes up for as long as it has something to say.
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString &text) {
        statusBar()->setVisible(m_showControls[isFullScreen()] || !text.isEmpty());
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
    for (int k = 0; k < 2; ++k) m_vfo[k]->setActive(k == i);
    const int band = bandOf(m_cat.state().vfo[i].hz);
    for (QAbstractButton *b : m_bands->buttons()) b->setChecked(m_bands->id(b) == band);
}

void MainWindow::goToBand(int band)
{
    const VfoState &v = m_cat.state().vfo[m_activeVfo];
    const bool here = bandOf(v.hz) == band;
    selectVfo(m_activeVfo);             // lit again when the radio gets there
    if (here) return;
    const bool voice = v.mode == 1 || v.mode == 2 || v.mode == 4 || v.mode == 5;
    const qint64 last = m_bandHz[m_activeVfo][band];
    tune(m_activeVfo, last ? last : voice ? kBands[band].voice : kBands[band].cw);
}

void MainWindow::showConnection()
{
    const bool up = m_iqState == IqClient::State::Streaming, idle = m_iqState == IqClient::State::Stopped;
    const char *color = up && (m_cat.isOnline() || !m_useCat->isChecked()) ? "#5dcaa5" : idle ? "#55647e" : "#ef9f27";
    m_dot->setStyleSheet(QStringLiteral("background:%1;border-radius:5px").arg(color));
    m_status->setText(idle ? tr("Not connected") : !up ? tr("Connecting…")
                      : m_cat.isOnline() || !m_useCat->isChecked() ? tr("K4 connected") : tr("K4 connected, no CAT"));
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

bool MainWindow::tune(int channel, qint64 hz)
{
    if (m_cat.tune(channel, hz)) return true;
    statusBar()->showMessage(m_cat.state().transmitting ? tr("Not tuning while the K4 is transmitting")
                                                            : tr("Tuning needs the CAT connection"), 4000);
    return false;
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
    a.volume = m_mute->isChecked() ? 0 : float(m_volume->value()) / 100;
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        if (d.id() == m_device->currentData().toByteArray()) a.device = d;

    const bool follow = followsRadio();
    m_mode->setVisible(!follow);
    m_width->setVisible(!follow);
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
    m_theme->setCurrentIndex(std::max(0, m_theme->findData(s.value("theme"))));
    m_showControls[0] = s.value("showControls", true).toBool();
    m_showControls[1] = s.value("showControlsFullScreen", false).toBool();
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
    m_autoConnect->setChecked(s.value("autoConnect", false).toBool());
    m_connectAtStart = m_autoConnect->isChecked();
    for (int i = 0; i < 2; ++i)
        for (int b = 0; b < kBandCount; ++b) {
            const qint64 hz = s.value(QStringLiteral("bands/%1%2").arg(i ? "B" : "A").arg(kBands[b].name)).toLongLong();
            if (bandOf(hz) == b) m_bandHz[i][b] = hz;
        }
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
    s.setValue("autoConnect", m_autoConnect->isChecked());
    s.setValue("fftSize", m_fftSize->currentData());
    s.setValue("rowsPerSecond", m_speed->currentData());
    s.setValue("average", m_average->value());
    s.setValue("autoFloor", m_autoFloor->isChecked());
    s.setValue("floor", m_floor->value());
    s.setValue("range", m_range->value());
    s.setValue("theme", m_theme->currentData());
    s.setValue("showControls", m_showControls[0]);
    s.setValue("showControlsFullScreen", m_showControls[1]);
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
    for (int i = 0; i < 2; ++i)
        for (int b = 0; b < kBandCount; ++b)
            if (m_bandHz[i][b]) s.setValue(QStringLiteral("bands/%1%2").arg(i ? "B" : "A").arg(kBands[b].name), m_bandHz[i][b]);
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
        showSetup();
        statusBar()->showMessage(tr("Enter the K4's address"), 4000);
        return;
    }
    m_connectAtStart = false;
    m_setup->hide();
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
    for (auto *b : {m_connect, m_setupConnect}) b->setText(idle ? tr("Connect") : tr("Disconnect"));
    showConnection();
    for (QWidget *w : std::initializer_list<QWidget *>{m_host, m_iqPort, m_password, m_useCat, m_catPort})
        w->setEnabled(idle);
    if (state != IqClient::State::Streaming) m_streamLabel->clear();
    if (idle) QMetaObject::invokeMethod(m_audio, &AudioEngine::stop);
    statusBar()->showMessage(message, state == IqClient::State::Streaming ? 4000 : 0);
    refreshPanels();
}

void MainWindow::onIqFailed(IqClient::Failure why, const QString &message)
{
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
        m_vfo[i]->setToolTip(v.hz ? tr("Wheel over a digit tunes it. Click to choose the VFO for the band buttons.\n"
                                       "Filter pitch as sent by the K4: %1").arg(m_cat.rawFilterReplies()) : QString());
        if (const int band = bandOf(v.hz); band >= 0) m_bandHz[i][band] = v.hz;
        m_pan[i]->setVfo(v.rxHz(), s.passband(i));
        if (v.dbm && !s.transmitting && (i == 0 || s.subOn)) m_pan[i]->calibrate(*v.dbm);
    }
    selectVfo(m_activeVfo);
    m_sub->setChecked(s.subShown());
    // Always there, so that nothing moves when it lights.
    m_txLabel->setStyleSheet(s.transmitting ? "background:#c62839;color:white;font-weight:bold;border-radius:6px;padding:4px 10px"
                                            : "background:#131e32;color:#55647e;font-weight:bold;border-radius:6px;padding:4px 10px");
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
    const DisplaySettings d{m_autoFloor->isChecked(), m_floor->value(), m_range->value(), m_average->value(),
                            m_theme->currentIndex()};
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

void MainWindow::passwordLoaded(const QString &password)
{
    if (m_password->text().isEmpty()) m_password->setText(password);
    if (!m_connectAtStart || m_iqState != IqClient::State::Stopped) return;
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
    job->setKey(m_host->text());
    connect(job, &QKeychain::Job::finished, this, [this, job] {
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
    QTimer::singleShot(0, this, [this] { passwordLoaded(qEnvironmentVariable("K4IQ_PASSWORD")); });
}
void MainWindow::storePassword() {}
#endif
