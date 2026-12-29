#pragma once
#include "net/CatClient.h"
#include <QDockWidget>
#include <array>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSettings;
class QStackedWidget;

// Sends CW texts, and the voice messages recorded in the K4. Nothing is sent until it is allowed,
// which is asked again at every start.
class MessagePanel : public QDockWidget {
    Q_OBJECT
public:
    static constexpr int kTexts = 8, kVoices = 8;
    struct State {
        RadioState radio;
        bool ready = false;             // connected, and not playing a recording
        bool sending = false;           // a message from here
        bool blocked = false;           // beacon protection
        bool typing = false, pending = false, testPending = false;
        QString pendingKeys;
        QString ownCall, heardCall;     // on VFO A, by the skimmer
    };
    explicit MessagePanel(QWidget *parent = nullptr);
    void setState(const State &s);
    void leaveLiveMode();
    void keyboardResult(bool accepted, const QString &text);
    void say(const QString &text);      // what became of a message
    void load(const QSettings &s);
    void save(QSettings &s) const;
    // The text as it goes out. `problem` says why it cannot, and is empty if it can.
    static QString expand(const QString &text, const QString &ownCall, const QString &call, QString &problem);
signals:
    void keyboardRequested(const QString &text, bool live);
    void textRequested(const QString &text);
    void voiceRequested(int message);   // 1 to 8
    void stopRequested();
    void testRequested(bool on);
    void recheckRequested();
    void closed();                      // by the user
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *e) override;
    void hideEvent(QHideEvent *e) override;
private:
    void refresh();
    struct Text { QPushButton *send; QLineEdit *name, *text; QLabel *preview; };
    struct Voice { QPushButton *send; QLineEdit *name; };
    std::array<Text, kTexts> m_texts;
    std::array<Voice, kVoices> m_voices;
    State m_state;
    qint64 m_callHz = 0;                // where VFO A was when the call was entered
    QCheckBox *m_allow, *m_test, *m_live;
    QLineEdit *m_keyboard;
    QString m_draft;
    QPushButton *m_stop, *m_edit, *m_heard, *m_recheck;
    QLineEdit *m_call;
    QStackedWidget *m_pages;
    QLabel *m_note, *m_hint, *m_confirmation;
};
