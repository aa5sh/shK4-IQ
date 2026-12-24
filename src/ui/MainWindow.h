#pragma once
#include "audio/AudioEngine.h"
#include "dsp/IqConditioner.h"
#include "dsp/SpectrumEngine.h"
#include "net/CatClient.h"
#include "net/IqClient.h"
#include "ui/PanadapterWidget.h"
#include "ui/SkimmerPanel.h"
#include "ui/SpotDialog.h"
#include "ui/Bands.h"
#include "ui/VfoPanel.h"
#include <QMainWindow>
#include <QMediaDevices>
#include <QSettings>
#include <QThread>

class QButtonGroup;
class QCheckBox;
class QDialog;
class QFrame;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QSplitter;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString &settingsFile = {});
    ~MainWindow() override;
    // For scripted runs: overrides the saved connection and connects.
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
    void applyAnalysis();
    void applyConditioning();
    void refreshPanels();
    bool followsRadio() const;
    void fillWidths();
    void fillDevices();
    void listenAt(int channel, qint64 hz);
    void applyAudio();
    int receiverFor(qint64 hz) const;   // whose span holds it; -1 if neither
    bool tune(int channel, qint64 hz);
    void showSpots();
    void labelSpots();
    QString certKey() const;
    void loadPassword();
    void passwordLoaded(const QString &password);
    void storePassword();

    std::unique_ptr<QSettings> m_settings;
    QThread m_worker;
    IqClient *m_iq;             // lives on m_worker
    IqConditioner *m_conditioner;   // lives on m_worker
    SpectrumEngine *m_engine;   // lives on m_worker
    AudioEngine *m_audio;       // lives on m_worker
    QMediaDevices m_devices;
    CatClient m_cat;
    qint64 m_listenHz[2] = {0, 0};      // used when not following the K4
    IqClient::State m_iqState = IqClient::State::Stopped;
    QString m_iqMessage;

    QSplitter *m_split;
    PanadapterWidget *m_pan[2];
    SkimmerPanel *m_skimmer;
    SpotCenter m_spots;
    SpotDialog *m_spotDialog = nullptr;
    QList<CwSpot> m_heard;              // by the skimmer
    QTimer m_labelTimer;
    qint64 m_spanCenter[2] = {0, 0};
    int m_spanRate[2] = {0, 0};
    QLineEdit *m_host, *m_password;
    QSpinBox *m_iqPort, *m_catPort;
    QCheckBox *m_remember = nullptr, *m_useCat, *m_autoFloor, *m_autoConnect;
    bool m_connectAtStart = false;
    QDialog *m_setup;
    QFrame *m_display;
    QPushButton *m_connect, *m_setupConnect, *m_displayButton, *m_skim, *m_sub;
    QButtonGroup *m_bands;
    VfoPanel *m_vfo[2];
    int m_activeVfo = 0;
    qint64 m_bandHz[2][kBandCount] = {};    // where each VFO last was on each band
    QComboBox *m_fftSize, *m_speed, *m_theme;
    // Full screen starts with the spectrum alone; each remembers its own choice.
    QAction *m_controls = nullptr;
    bool m_showControls[2] = {true, false};     // in a window, full screen
    QWidget *m_bandRow, *m_audioStrip;
    QSlider *m_floor, *m_range, *m_average, *m_strength, *m_volume, *m_nbLevel, *m_wnbLevel;
    QComboBox *m_listen, *m_mode, *m_width, *m_nr, *m_device;
    QPushButton *m_follow, *m_nb, *m_wnb, *m_mute;
    QLabel *m_dot, *m_status, *m_txLabel, *m_catLabel, *m_streamLabel, *m_audioLabel, *m_pulseLabel;
};
