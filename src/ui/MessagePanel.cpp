#include "ui/MessagePanel.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>

namespace {
enum Page { Cw, Phone, Neither };
struct Preset { const char *name, *text; };
constexpr Preset kPresets[MessagePanel::kTexts] = {
    {QT_TRANSLATE_NOOP("MessagePanel", "CQ"), "CQ CQ DE {MYCALL} {MYCALL} K"},
    {QT_TRANSLATE_NOOP("MessagePanel", "My call"), "{MYCALL}"},
    {QT_TRANSLATE_NOOP("MessagePanel", "Report"), "{CALL} 5NN"},
    {QT_TRANSLATE_NOOP("MessagePanel", "Reply"), "R 5NN TU"},
    {QT_TRANSLATE_NOOP("MessagePanel", "Thanks"), "TU {MYCALL}"},
    {QT_TRANSLATE_NOOP("MessagePanel", "Again?"), "AGN?"},
    {QT_TRANSLATE_NOOP("MessagePanel", "CW 7"), ""},
    {QT_TRANSLATE_NOOP("MessagePanel", "CW 8"), ""},
};
}

MessagePanel::MessagePanel(QWidget *parent) : QDockWidget(tr("Messages"), parent)
{
    setObjectName("messages");
    m_allow = new QCheckBox(tr("Allow transmitting"));
    m_allow->setObjectName("allowTransmit");
    m_allow->setToolTip(tr("The buttons below put the K4 on the air. This is off again at the next start,\n"
                           "when the connection ends, and when this window is closed."));
    m_test = new QCheckBox(tr("TX test, no power"));
    m_test->setToolTip(tr("The K4's own test mode: it goes through the motions, but puts out no power"));
    m_edit = new QPushButton(tr("Edit"));
    m_edit->setCheckable(true);
    m_edit->setToolTip(tr("Change the names and texts. {MYCALL} is your callsign and {CALL} the station's.\n"
                          "( is KN, + is AR, = is BT, % is AS, * is SK and ! is VE. Nothing is sent while editing."));
    m_stop = new QPushButton(tr("Stop"));
    m_stop->setObjectName("stopSending");
    m_stop->setToolTip(tr("End any transmission at once. Esc does the same while a message is sent."));
    m_stop->setMinimumHeight(38);
    m_stop->setStyleSheet("QPushButton{background:#c62839;color:white;font-weight:bold;border-radius:6px}"
                          "QPushButton:pressed{background:#8f1c29} QPushButton:disabled{background:#4a2a33;color:#97808a}");
    m_call = new QLineEdit;
    m_call->setObjectName("messageCall");
    m_call->setMaxLength(15);
    m_call->setPlaceholderText(tr("Station's callsign"));
    m_call->setClearButtonEnabled(true);
    m_heard = new QPushButton;
    m_heard->setObjectName("heardCall");
    m_heard->setToolTip(tr("Fill in the callsign the skimmer read on VFO A"));
    m_note = new QLabel;
    m_note->setObjectName("messageNote");
    m_hint = new QLabel;
    m_hint->setAlignment(Qt::AlignTop);
    for (auto *l : {m_note, m_hint}) l->setWordWrap(true);

    auto *cw = new QWidget, *voice = new QWidget;
    auto *rows = new QGridLayout(cw), *grid = new QGridLayout(voice);
    rows->setContentsMargins(0, 0, 0, 0);
    grid->setContentsMargins(0, 0, 0, 0);
    auto *whom = new QHBoxLayout;
    whom->addWidget(m_call, 1);
    whom->addWidget(m_heard);
    rows->addLayout(whom, 0, 0, 1, 2);
    for (int i = 0; i < kTexts; ++i) {
        Text &t = m_texts[size_t(i)];
        t = {new QPushButton, new QLineEdit(tr(kPresets[i].name)), new QLineEdit(kPresets[i].text), new QLabel};
        t.send->setObjectName(QStringLiteral("text%1").arg(i + 1));
        t.text->setObjectName(QStringLiteral("textEdit%1").arg(i + 1));
        t.preview->setTextFormat(Qt::PlainText);
        t.preview->setWordWrap(true);
        rows->addWidget(t.send, i + 1, 0);
        rows->addWidget(t.name, i + 1, 0);
        rows->addWidget(t.preview, i + 1, 1);
        rows->addWidget(t.text, i + 1, 1);
        connect(t.name, &QLineEdit::textChanged, this, &MessagePanel::refresh);
        connect(t.text, &QLineEdit::textChanged, this, &MessagePanel::refresh);
        connect(t.send, &QPushButton::clicked, this, [this, i] {
            QString problem;
            const QString s = expand(m_texts[size_t(i)].text->text(), m_state.ownCall, m_call->text(), problem);
            if (problem.isEmpty()) emit textRequested(s);
        });
    }
    rows->setColumnMinimumWidth(0, 90);
    rows->setColumnStretch(1, 1);
    m_live = new QCheckBox(tr("Send as I type"));
    m_live->setObjectName("cwLive");
    m_live->setToolTip(tr("Send each key immediately from the CW field. Uncheck to edit a line and send with Enter."));
    m_keyboard = new QLineEdit;
    m_keyboard->setObjectName("cwKeyboard");
    m_keyboard->setAccessibleName(tr("CW keyboard"));
    m_keyboard->setPlaceholderText(tr("Type CW and press Enter"));
    m_keyboard->setToolTip(tr("Up to 60 characters. Esc stops transmission. Live mode ignores paste and held keys."));
    m_keyboard->installEventFilter(this);
    rows->addWidget(m_live, kTexts + 1, 0);
    rows->addWidget(m_keyboard, kTexts + 1, 1);
    rows->setRowStretch(kTexts + 2, 1);
    connect(m_live, &QCheckBox::toggled, this, [this](bool live) {
        if (live) m_draft = m_keyboard->text();
        m_keyboard->setText(live ? QString() : m_draft);
        m_keyboard->setReadOnly(live);
        m_keyboard->setPlaceholderText(live ? tr("Live CW — each key sends") : tr("Type CW and press Enter"));
        if (live && m_keyboard->isVisible()) m_keyboard->setFocus();
    });
    for (int i = 0; i < kVoices; ++i) {
        Voice &v = m_voices[size_t(i)];
        v = {new QPushButton, new QLineEdit(tr("Voice %1").arg(i + 1))};
        v.send->setObjectName(QStringLiteral("voice%1").arg(i + 1));
        v.send->setToolTip(tr("Transmit message %1 as recorded in the K4").arg(i + 1));
        grid->addWidget(v.send, i / 2, i % 2);
        grid->addWidget(v.name, i / 2, i % 2);
        connect(v.name, &QLineEdit::textChanged, this, &MessagePanel::refresh);
        connect(v.send, &QPushButton::clicked, this, [this, i] { emit voiceRequested(i + 1); });
    }
    grid->setRowStretch(kVoices / 2, 1);
    m_pages = new QStackedWidget;
    for (QWidget *w : {cw, voice, static_cast<QWidget *>(m_hint)}) m_pages->addWidget(w);

    struct Body : QWidget { QSize sizeHint() const override { return {450, 490}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *top = new QHBoxLayout;
    top->addWidget(m_allow);
    top->addWidget(m_test);
    top->addStretch();
    top->addWidget(m_edit);
    column->addLayout(top);
    column->addWidget(m_stop);
    m_confirmation = new QLabel;
    m_confirmation->setObjectName("txConfirmation");
    m_confirmation->setWordWrap(true);
    auto *confirmation = new QHBoxLayout;
    confirmation->addWidget(m_confirmation, 1);
    m_recheck = new QPushButton(tr("Recheck K4"));
    m_recheck->setObjectName("recheckK4");
    m_recheck->setToolTip(tr("Turn off Allow transmitting and read the actual settings from the K4."));
    confirmation->addWidget(m_recheck);
    column->addLayout(confirmation);
    connect(m_recheck, &QPushButton::clicked, this, [this] {
        m_allow->setChecked(false);
        leaveLiveMode();
        emit recheckRequested();
    });
    column->addWidget(m_note);
    column->addWidget(m_pages, 1);
    setWidget(body);
    body->setMinimumWidth(330);

    // A press of the space bar must not transmit because a button happened to have the focus.
    for (auto *b : body->findChildren<QPushButton *>()) b->setFocusPolicy(Qt::NoFocus);
    connect(m_allow, &QCheckBox::toggled, this, [this] { say({}); refresh(); });
    connect(m_edit, &QPushButton::toggled, this, &MessagePanel::refresh);
    connect(m_test, &QCheckBox::clicked, this, &MessagePanel::testRequested);
    connect(m_stop, &QPushButton::clicked, this, &MessagePanel::stopRequested);
    connect(m_heard, &QPushButton::clicked, this, [this] { m_call->setText(m_state.heardCall); });
    connect(m_call, &QLineEdit::textChanged, this, [this] { m_callHz = m_state.radio.vfo[0].hz; refresh(); });
    refresh();
}

QString MessagePanel::expand(const QString &text, const QString &ownCall, const QString &call, QString &problem)
{
    problem.clear();
    QString s = text.toUpper();
    if (s.contains("{MYCALL}") && ownCall.trimmed().isEmpty()) problem = tr("Enter your callsign under Spots… first");
    else if (s.contains("{CALL}") && call.trimmed().isEmpty()) problem = tr("Needs the station's callsign");
    s.replace("{MYCALL}", ownCall.trimmed()).replace("{CALL}", call.trimmed());
    if (problem.isEmpty() && (s.contains('{') || s.contains('}'))) problem = tr("Only {MYCALL} and {CALL} can be in braces");
    s = CatClient::cwText(s);
    if (problem.isEmpty() && s.isEmpty()) problem = tr("Empty");
    if (problem.isEmpty() && s.size() > CatClient::kMaxCwText) problem = tr("Too long: %1 of %2 characters").arg(s.size()).arg(CatClient::kMaxCwText);
    return s;
}

bool MessagePanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != m_keyboard || event->type() != QEvent::KeyPress)
        return QDockWidget::eventFilter(watched, event);
    auto *key = static_cast<QKeyEvent *>(event);
    const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
    const bool live = m_live->isChecked();
    if (!live && !enter) return false; // ordinary editing, including paste
    if (key->key() == Qt::Key_Escape) {
        if (live && !m_state.sending) leaveLiveMode();
        return false;
    }
    if (key->isAutoRepeat() || (key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)))
        return true;
    if (!m_keyboard->isEnabled() || !m_keyboard->isVisible() || !m_allow->isChecked() ||
        !m_state.ready || m_state.blocked || m_edit->isChecked()) return true;
    if (live && (enter || key->text().size() != 1 || !key->text().front().isPrint())) return true;
    const QString text = live ? key->text() : m_keyboard->text();
    for (QChar c : text) {
        if (c != ' ' && (c.unicode() > 127 || CatClient::cwText(QString(c)).isEmpty())) {
            say(tr("Not sent. Use CW letters, digits, spaces or supported punctuation."));
            return true;
        }
    }
    const QString send = live ? text.toUpper() : CatClient::cwText(text);
    if (send.isEmpty()) return true;
    if (send.size() > CatClient::kMaxCwText) {
        say(tr("Not sent. Shorten the line to 60 characters."));
        return true;
    }
    emit keyboardRequested(send, live);
    return true;
}

void MessagePanel::leaveLiveMode()
{
    m_live->setChecked(false);
    refresh();
}

void MessagePanel::keyboardResult(bool accepted, const QString &text)
{
    if (!accepted) {
        say(tr("Not sent. Check the mode or wait for the current message to end."));
        return;
    }
    if (m_live->isChecked()) {
        m_keyboard->setText((m_keyboard->text() + text).right(CatClient::kMaxCwText));
        say(m_keyboard->text().size() == CatClient::kMaxCwText
            ? tr("60 characters sent. Wait for the K4 to finish before typing more.")
            : tr("Live CW. Esc or Stop ends it."));
    } else {
        m_keyboard->clear();
    }
}

void MessagePanel::setState(const State &s)
{
    if (!s.ready || s.blocked || (m_state.radio.txTest && !s.radio.txTest))
        m_allow->setChecked(false);
    if (s.typing && !m_state.typing) m_keyboard->clear();
    m_state = s;
    // The next station is another one.
    if (const qint64 hz = s.radio.vfo[0].hz; !m_call->text().isEmpty() && hz && std::abs(hz - m_callHz) > 500) {
        if (m_callHz) m_call->clear();
        else m_callHz = hz;
    }
    refresh();
}

void MessagePanel::say(const QString &text) { m_note->setText(text); }

void MessagePanel::refresh()
{
    const RadioState &r = m_state.radio;
    const int mode = r.vfo[r.txVfo()].mode;
    const bool cw = mode == 3 || mode == 7, voice = mode == 1 || mode == 2 || mode == 4 || mode == 5, edit = m_edit->isChecked();
    m_pages->setCurrentIndex(cw ? Cw : voice ? Phone : Neither);
    m_hint->setText(!m_state.ready ? tr("Connect to the K4 with CAT first.") : tr("Messages are for CW and voice modes."));
    const bool allowed = m_state.ready && !m_state.blocked && !m_state.pending;
    m_allow->setEnabled(allowed);
    m_allow->setToolTip(m_state.pending ? tr("Waiting for the radio to confirm settings.") :
                        m_state.blocked ? tr("Sending is disabled while stepping or on a beacon frequency.") : QString());
    m_confirmation->setVisible(m_state.ready && (m_state.pending || r.txTest));
    m_recheck->setVisible(m_state.ready && m_state.pending);
    m_recheck->setEnabled(!r.transmitting && !m_state.sending);
    m_confirmation->setText(m_state.testPending ? tr("Waiting for TX test (%1). Sending disabled.").arg(m_state.pendingKeys) :
                            m_state.pending ? tr("Waiting for K4 (%1). Sending disabled.").arg(m_state.pendingKeys) : tr("TX TEST CONFIRMED"));
    m_test->setEnabled(m_state.ready && !r.transmitting && !m_state.sending);
    m_test->setChecked(r.txTest);
    m_stop->setEnabled(m_state.ready);
    m_edit->setEnabled(cw || voice);
    m_heard->setVisible(!m_state.heardCall.isEmpty() && m_state.heardCall != m_call->text());
    m_heard->setText(m_state.heardCall);
    const bool may = allowed && m_allow->isChecked() && !edit && !r.transmitting && !m_state.sending;
    const bool armed = cw && allowed && m_allow->isChecked() && !edit;
    if (!armed) m_live->setChecked(false);
    m_live->setVisible(!edit);
    m_keyboard->setVisible(!edit);
    m_live->setEnabled(may);
    m_keyboard->setEnabled(armed && (may || (m_live->isChecked() && m_state.typing)));
    for (Text &t : m_texts) {
        QString problem;
        const QString s = expand(t.text->text(), m_state.ownCall, m_call->text(), problem);
        for (QWidget *w : {static_cast<QWidget *>(t.name), static_cast<QWidget *>(t.text)}) w->setVisible(edit);
        for (QWidget *w : {static_cast<QWidget *>(t.send), static_cast<QWidget *>(t.preview)}) w->setVisible(!edit);
        t.send->setText(QString(t.name->text()).replace('&', "&&"));
        t.send->setEnabled(may && cw && problem.isEmpty());
        t.preview->setText(problem.isEmpty() ? s : problem);
        t.preview->setEnabled(problem.isEmpty());
    }
    for (Voice &v : m_voices) {
        v.name->setVisible(edit);
        v.send->setVisible(!edit);
        v.send->setText(QString(v.name->text()).replace('&', "&&"));
        v.send->setEnabled(may && voice);
    }
}

void MessagePanel::load(const QSettings &s)
{
    for (int i = 0; i < kTexts; ++i) {
        Text &t = m_texts[size_t(i)];
        t.name->setText(s.value(QStringLiteral("messages/name%1").arg(i + 1), t.name->text()).toString());
        t.text->setText(s.value(QStringLiteral("messages/text%1").arg(i + 1), t.text->text()).toString());
    }
    for (int i = 0; i < kVoices; ++i) {
        QLineEdit *name = m_voices[size_t(i)].name;
        name->setText(s.value(QStringLiteral("messages/voice%1").arg(i + 1), name->text()).toString());
    }
}

void MessagePanel::save(QSettings &s) const
{
    for (int i = 0; i < kTexts; ++i) {
        s.setValue(QStringLiteral("messages/name%1").arg(i + 1), m_texts[size_t(i)].name->text());
        s.setValue(QStringLiteral("messages/text%1").arg(i + 1), m_texts[size_t(i)].text->text());
    }
    for (int i = 0; i < kVoices; ++i) s.setValue(QStringLiteral("messages/voice%1").arg(i + 1), m_voices[size_t(i)].name->text());
}

void MessagePanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

void MessagePanel::hideEvent(QHideEvent *e)
{
    // Not when the whole window is minimized, or another panel's tab is in front.
    if (isHidden()) {
        m_allow->setChecked(false);
        if (m_state.sending) emit stopRequested();
    }
    QDockWidget::hideEvent(e);
}
