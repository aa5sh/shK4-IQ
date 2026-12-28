#pragma once
#include "voice/SpeechModel.h"
#include "voice/Transcriber.h"
#include "voice/VoiceReader.h"
#include <QDockWidget>
#include <QThread>
#include <deque>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSettings;
class QTextBrowser;

// What is said on the VFO that is listened to, as text. Works while it is open.
class VoicePanel : public QDockWidget {
    Q_OBJECT
public:
    explicit VoicePanel(QWidget *parent = nullptr);
    ~VoicePanel() override;
    VoiceReader *reader() const { return m_reader; }        // to be moved to the I/Q's thread
    SpeechModel &model() { return m_model; }
    QString loadedModel() const;
    void setOn(bool on);
    // The VFO to listen to; null if there is nothing, for the reason given.
    void listenTo(int vfo, const std::optional<Tuning> &tuning, const QString &why);
    void setKnown(std::function<bool(const QString &)> known) { m_known = std::move(known); }
    void add(const VoiceText &text);
    void load(const QSettings &s);
    void save(QSettings &s) const;
signals:
    void closed();                      // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    void start();
    void stop();
    void redraw();
    QString line(size_t i) const;
    void showStatus();
    static constexpr size_t kMost = 500;
    SpeechModel m_model;
    QThread m_thread;
    Transcriber *m_transcriber;         // lives there
    VoiceReader *m_reader;
    std::function<bool(const QString &)> m_known;
    std::deque<VoiceText> m_said;
    int m_vfo = -1;
    std::optional<Tuning> m_tuning;
    QString m_why, m_problem;
    bool m_on = false, m_loaded = false, m_loading = false, m_behind = false;
    int m_percent = -1;
    QLabel *m_status;
    QPushButton *m_download;
    QComboBox *m_size;
    QCheckBox *m_doubtful;
    QTextBrowser *m_text;
};
