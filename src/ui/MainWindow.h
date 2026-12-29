#pragma once
#include "RecordingQueue.h"
#include "audio/AudioEngine.h"
#include "audio/AudioRecorder.h"
#include "dsp/IqConditioner.h"
#include "dsp/SpectrumEngine.h"
#include "net/CatClient.h"
#include "net/IqClient.h"
#include "net/IqRecording.h"
#include "ui/Notifier.h"
#include "ui/PanadapterWidget.h"
#include "ui/HeardByPanel.h"
#include "ui/ClearPanel.h"
#include "ui/ActivityPanel.h"
#include "ui/BeaconPanel.h"
#include "ui/MapPanel.h"
#include "ui/VoicePanel.h"
#include "ui/MemoryPanel.h"
#include "ui/PileupPanel.h"
#include "ui/MessagePanel.h"
#include "ui/EqualizerPanel.h"
#include "ui/AudioScope.h"
#include "ui/SkimmerPanel.h"
#include "ui/SpotDialog.h"
#include "net/Bands.h"
#include "ui/VfoPanel.h"
#include <QMainWindow>
#include <QMediaDevices>
#include <QSettings>
#include <QThread>
#include <array>
#include <optional>
#include "ui/DecodedLine.h"

class QButtonGroup;
class QCheckBox;
class QDialog;
class QFrame;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class DspPanel;
class RecordingBrowser;
class QSlider;
class QSpinBox;
class QDoubleSpinBox;
class QSplitter;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString &settingsFile = {});
    ~MainWindow() override;
    // For scripted runs: overrides the saved connection and connects.
    void playFile(const QString &path);
    void connectTo(const QString &host, int iqPort, int catPort, const QString &password);

protected:
    void closeEvent(QCloseEvent *) override;
    void changeEvent(QEvent *) override;

private:
    void buildSetup();                  // a window
    void buildDisplay();                // drops down from its button
    QWidget *buildHeader();
    QWidget *buildAudioStrip();
    void showSetup();
    void buildMenu();
    void saveWaterfall(int channel);
    void buildUpdates();
    void buildShortcuts(QMenu *menu);
    QWidget *buildProfiles();
    void matchProfile();
    void rememberProfile(bool on);
    void buildDiagnostics(QMenu *menu);
    QWidget *buildPlaybackBar();
    void choosePlayback();
    void playFrom(const QString &path, int ms);
    void replay();                      // the last half minute; again: 10 s further back
    void saveReplay();
    void startPlayback(const QString &name);
    void closePlayback(bool reconnect);
    void leaveRecordedTuning();
    bool tunePlayback(int channel, qint64 hz);
    void setPlaybackMode(int channel, int mode, int width);
    // Of the radio's VFO, or of the recording's. They say why when it is refused.
    void changeMode(int channel, int mode);
    void changeFilter(int channel, int width, int pitch);       // as CatClient::setFilter
    void modeMenu(int channel, QPoint at);
    void settingMenu(int vfoIndex, VfoPanel::Setting what, QPoint at);
    void filterMenu(int channel, QPoint at);
    bool tellRadio(bool accepted);
    void updatePlayback();
    void showOffsets();                 // split, RIT and XIT
    void showMode();                    // of the VFO the menus act on
    std::vector<Notch>::iterator notchNear(qint64 hz, double tolerance);
    void toggleNotch(qint64 hz);
    void notchMenu(qint64 hz, double tolerance, QPoint at);
    void notchesChanged();
    int playbackVfo() const;            // the one the mode menu is about
    bool listeningTo(int channel) const;
    Tuning tuningOf(int channel) const;     // what is heard of it, or would be
    void followVoice();
    bool audioOn() const { return listeningTo(0) || listeningTo(1); }
    void listenOnlyTo(int channel);     // unless both are playing, or none
    void setRecording(bool on);
    void setAudioRecording(bool on);
    void restartSkimmer();
    QString recordingFolder() const;
    // The radio's state: live, or as it was recorded.
    const RadioState &radio() const { return m_playing ? m_played : m_cat.state(); }
    bool streaming() const { return m_playing || m_iqState == IqClient::State::Streaming; }
    void applyLayout();
    void selectVfo(int i);
    void goToBand(int band);
    void showConnection();
    void loadSettings();
    void saveSettings();
    void toggleConnection();
    void beginConnection();
    void endConnection();
    void onIqState(IqClient::State state, const QString &message);
    void onIqFailed(IqClient::Failure why, const QString &message);
    void onRadioState(const RadioState &s);
    void applyDisplay();
    void keepInBand(int channel);
    void applyAnalysis();
    std::array<int, 2> m_wnbLevels{-2, -2};
    void refreshPanels();
    bool followsRadio() const;
    void fillWidths();
    void selectWidth(int hz);
    int defaultWidth(int mode) const;
    QPushButton *buildFilterButton();
    void editFilters();
    void recallFilter(int slot);
    QList<QAction *> m_filterActions;
    int m_localPitch = 0;       // zero uses the normal local passband
    void fillDevices();
    void listenAt(int channel, qint64 hz);
    void applyAudio();
    void showDecoded();                 // the text of the station being listened to
    void switchNoiseReduction();        // to what was last used in this kind of mode
    int receiverFor(qint64 hz) const;   // whose span holds it; -1 if neither
    bool tune(int channel, qint64 hz);
    void showSpots();
    void showAlert();
    void labelSpots();
    void followPileup();
    void callOn(qint64 hz);             // puts the transmitter there, in split; does not transmit
    QString certKey() const;
    void loadPassword();
    void passwordLoaded(const QString &password);
    void storePassword();

    std::unique_ptr<QSettings> m_settings;
    bool m_ownSettings;         // in a file of their own, as the tests have
    QThread m_worker;
    IqClient *m_iq;             // lives on m_worker
    IqConditioner *m_conditioner;   // lives on m_worker
    SpectrumEngine *m_engine;   // lives on m_worker
    AudioEngine *m_audio;       // lives on m_worker
    QMediaDevices m_devices;
    CatClient m_cat{this};
    IqPlayer *m_player;         // lives on m_worker
    QThread m_disk;
    RecordingQueue m_iqQueue{32 * 1024 * 1024}, m_audioQueue{4 * 1024 * 1024};
    IqHistory *m_history;       // lives on m_worker
    double m_kept = 0;          // seconds in it
    bool m_replaying = false;   // what is played comes from there; the radio stays connected
    bool m_wasSending = false;  // the radio, during a replay
    QComboBox *m_keep;
    QPushButton *m_replay, *m_saveReplay;
    IqRecorder *m_recorder;     // lives on m_disk
    AudioRecorder *m_audioRecorder;     // likewise
    // In playback: what the radio did, the user's own tuning, and the one in use.
    RadioState m_recorded, m_played;
    VfoState m_ownTuning[2];
    bool m_asRecorded = true;
    int m_playedMs = 0;
    std::vector<Notch> m_notches;
    // Noise reduction for voice, CW, data, and AM and FM, and which of them the menu shows.
    struct NrChoice {
        int method = 0, strength = 25, limitDb = 40;
        double beta = 0;
    };
    struct Processing {
        bool nb = false, wnb = false, notch = false, peak = false;
        int nbLevel = 50, wnbLevel = 50;
        QVariantMap advanced;
        QVariantMap toMap() const;
        void read(const QVariantMap &map, DspPanel &panel);
    };
    std::array<Processing, 4> m_processing;
    std::array<QVariantMap, 4> m_dspProfiles;
    void saveDspProfile(const QString &selected);
    void deleteDspProfile(const QString &name);
    void loadDspProfile(const QString &name);
    void rememberReduction();
    void showReduction();
    std::array<NrChoice, 4> m_nrFor;
    int m_nrKind = 0;
    // The equalizer and squelch, likewise.
    struct Sound { EqSettings eq; bool squelch = false; int squelchDb = 6; };
    std::array<Sound, 4> m_soundFor;
    // The active side lives in the usual mode settings. Only the alternate is temporary.
    struct DspAlternate {
        Processing processing;
        NrChoice nr;
        Sound sound;
        bool editingB = true;
    };
    std::array<std::optional<DspAlternate>, 4> m_alternate;
    void switchDspSide();
    void showDspComparison();
    QPushButton *m_openDsp;
    DspPanel *m_dsp;
    EqualizerPanel *m_equalizer;
    AudioScope *m_scope;
    QPushButton *m_scopeButton;
    struct { QList<qint64> carriers; qint64 peakHz = 0; } m_tones[2];     // being filtered now
    QPushButton *m_eq, *m_eqButton, *m_squelch;
    QSlider *m_squelchLevel;
    QTimer m_levelsGone;                // no audio for a while
    void showSound();                   // of the kind of mode in use
    void watchLevels();
    QPushButton *m_autoNotch, *m_peak;
    QPushButton *m_null;                // in diversity
    QVariant m_liveMode, m_liveWidth;   // of the menus, to go back to
    QPushButton *m_asRecordedButton;
    bool m_playing = false;     // a recording is open, even if paused
    bool m_paused = false, m_reconnect = false;
    enum class Capture { Idle, Recording, Stopping };
    Capture m_recording = Capture::Idle, m_recordingAudio = Capture::Idle;
    // Spots go to the logger only while the skimmer has heard nothing but the radio.
    bool m_spotsLive = true;
    int m_skimmerRun = 0;
    QFrame *m_playbackBar;
    QPushButton *m_record, *m_recordAudio, *m_playPause;
    QCheckBox *m_alsoPlain;
    QSlider *m_position;
    QLabel *m_playedName, *m_time;
    double m_duration = 0;
    QString m_playPath;
    RecordingBrowser *m_browser;
    QPushButton *m_bookmark;
    qint64 m_listenHz[2] = {0, 0};      // used when not following the K4
    IqClient::State m_iqState = IqClient::State::Stopped;
    QString m_iqMessage;

    QSplitter *m_split;
    int m_spectrumPercent = 40;
    PanadapterWidget *m_pan[2];
    QMenu *m_spans;                     // widths to zoom to
    SkimmerPanel *m_skimmer;
    HeardByPanel *m_heardBy;
    PileupPanel *m_pileup;
    PileupTracker m_tracker;
    MapPanel *m_map;
    VoicePanel *m_voice;
    QPushButton *m_voiceButton;
    QPushButton *m_mapButton;
    BeaconMonitor *m_beacons;       // lives on m_worker
    BeaconPanel *m_beaconPanel;
    QPushButton *m_beaconButton;
    QTimer m_beaconTimer;
    // Stepping through the beacon bands: which VFO, where it was, and which band it is on (-1: not stepping).
    int m_stepVfo = 0, m_stepBand = -1;
    qint64 m_stepSeconds = 195;     // all 18 beacons, and the one cut short by tuning
    Memory m_stepHome;
    QElapsedTimer m_stepSince;
    void applyBeacons();
    void followBeacons();
    void startStepping();
    void stepTo(int band);
    void stopStepping(bool goBack, const QString &why = {});
    BandActivity m_activity;            // of both receivers, live only
    ActivityPanel *m_activityPanel;
    QPushButton *m_activityButton;
    QTimer m_activityTimer, m_activitySaver;
    void showActivity();
    QString activityFile() const;
    void saveActivity();
    MemoryPanel *m_memories;
    QPushButton *m_memoryButton;
    void storeMemory();
    void recall(const Memory &m);
    ClearPanel *m_clearPanel;
    ClearFrequency m_clear[2];          // what each receiver heard where
    QList<qint64> m_clearShown;
    QTimer m_clearTimer;
    void findClear();
    MessagePanel *m_messages;
    QPushButton *m_messageButton;
    QAction *m_stopSending;             // Esc, while a message is sent
    void showMessages();                // whether they can be sent now
    void stopMessage();
    SpotCenter m_spots{this};
    QList<WantedSpot> m_alerts;        // newest first, until seen
    QWidget *m_alertBar;
    Notifier m_notifier;
    QLabel *m_alertText;
    QTimer m_alertTimer;
    SpotDialog *m_spotDialog = nullptr;
    QList<SkimmerSpot> m_heard;              // by the skimmer
    QTimer m_labelTimer;
    qint64 m_spanCenter[2] = {0, 0};
    int m_spanRate[2] = {0, 0};
    struct Slide {                      // of the radio's span into the band
        qint64 vfoHz = 0, centerHz = 0;
        int rate = 0, tries = 0;
        QElapsedTimer still;            // since any of them changed, or it was asked for
    } m_slide[2];
    QLineEdit *m_host, *m_password;
    QComboBox *m_profiles;
    QVariantMap m_connections;
    QSpinBox *m_iqPort, *m_catPort;
    QCheckBox *m_remember = nullptr, *m_useCat, *m_autoFloor, *m_autoConnect;
    bool m_connectAtStart = false;
    QDialog *m_setup;
    QFrame *m_display;
    // Buttons of the top row that can be left out, as the Display menu has them too.
    struct TopButton { const char *key; QPushButton *button; QAction *shown = nullptr; };
    QList<TopButton> m_topButtons;
    QMenu *m_topMenu = nullptr;
    void showTopButtons();
    QPushButton *m_connect, *m_setupConnect, *m_displayButton, *m_skim, *m_skimList, *m_heardButton, *m_pileupButton, *m_clearButton, *m_sub, *m_center;
    QButtonGroup *m_bands;
    VfoPanel *m_vfo[2];
    int m_activeVfo = 0;
    qint64 m_bandHz[2][kBandCount] = {};    // where each VFO last was on each band
    QCheckBox *m_snap, *m_plan, *m_times, *m_inBand;
    QComboBox *m_peaks;
    QComboBox *m_fftSize, *m_speed, *m_theme;
    // Full screen starts with the spectrum alone; each remembers its own choice.
    QAction *m_controls = nullptr;
    bool m_showControls[2] = {true, false};     // in a window, full screen
    QWidget *m_bandRow, *m_audioStrip;
    QSpinBox *m_dfLimit;
    QDoubleSpinBox *m_dfBeta;
    QSlider *m_floor, *m_range, *m_average, *m_strength, *m_volume, *m_nbLevel, *m_wnbLevel;
    QComboBox *m_listen, *m_mode, *m_width, *m_nr, *m_device;
    QSpinBox *m_shift, *m_offset;
    QWidget *m_vfoTools;
    DecodedLine *m_decoded[2];
    QList<qint64> m_preferred;          // what the skimmer was last told is listened to
    QPushButton *m_splitButton, *m_rit, *m_xit, *m_clearOffset;
    QPushButton *m_sync, *m_nb, *m_wnb, *m_mute;
    QLabel *m_dot, *m_status, *m_txLabel, *m_catLabel, *m_streamLabel, *m_audioLabel, *m_pulseLabel;
};
