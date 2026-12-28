#include "ui/VoicePanel.h"
#include "ui/FlowLayout.h"
#include "voice/VoiceFilter.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTimeZone>
#include <QVBoxLayout>

VoicePanel::VoicePanel(QWidget *parent) : QDockWidget(tr("Voice text"), parent), m_transcriber(new Transcriber), m_reader(new VoiceReader)
{
    setObjectName("voice");
    m_status = new QLabel;
    m_status->setObjectName("voiceStatus");
    m_status->setWordWrap(true);
    m_download = new QPushButton;
    m_download->setObjectName("voiceDownload");
    m_size = new QComboBox;
    m_size->setObjectName("voiceModel");
    m_size->addItem(tr("Large model"), int(SpeechModel::Large));
    m_size->addItem(tr("Small model"), int(SpeechModel::Small));
    m_size->setCurrentIndex(m_size->findData(int(SpeechModel::kUsual)));
    m_size->setToolTip(tr("Large (574 MB) reads best, and needs a Mac or a fast computer.\n"
                          "Small (190 MB) takes much less of the processor, and gets more words and calls wrong."));
    m_doubtful = new QCheckBox(tr("Doubtful too"));
    m_doubtful->setObjectName("voiceDoubtful");
    m_doubtful->setChecked(true);
    m_doubtful->setToolTip(tr("Also show, in gray, what may not have been said. The speech model writes\n"
                              "something believable when it cannot make out the words."));
    auto *clear = new QPushButton(tr("Clear text"));
    m_text = new QTextBrowser;
    m_text->setObjectName("voiceText");
    m_text->setOpenLinks(false);
    m_text->setToolTip(tr("Callsigns in cyan are in Super Check Partial; those in amber only look like one."));

    struct Body : QWidget { QSize sizeHint() const override { return {460, 280}; } };
    auto *body = new Body;
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(8, 6, 8, 6);
    auto *row = new QWidget;
    auto *flow = new FlowLayout(row, 8);
    for (QWidget *w : std::initializer_list<QWidget *>{m_download, m_size, m_doubtful, clear}) flow->add(w);
    column->addWidget(m_status);
    column->addWidget(row);
    column->addWidget(m_text, 1);
    setWidget(body);
    body->setMinimumWidth(290);

    m_transcriber->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_transcriber, &QObject::deleteLater);
    connect(m_reader, &VoiceReader::phraseReady, m_transcriber, &Transcriber::offer, Qt::DirectConnection);      // made for any thread
    connect(m_transcriber, &Transcriber::heard, this, [this](const VoiceText &t) { m_behind = false; if (m_on) add(t); showStatus(); });
    connect(m_transcriber, &Transcriber::skipped, this, [this] { m_behind = true; showStatus(); });
    connect(m_transcriber, &Transcriber::loaded, this, [this](const QString &problem, const QString &model) {
        if (!m_loading || model != m_model.source().path) return;       // another was chosen meanwhile
        m_loading = false;
        m_loaded = problem.isEmpty() && m_on;
        m_problem = problem;
        showStatus();
    });
    m_thread.setObjectName("speech");
    m_thread.start(QThread::LowPriority);
    connect(&m_model, &SpeechModel::ready, this, [this] { m_percent = -1; m_problem.clear(); start(); });
    connect(&m_model, &SpeechModel::progress, this, [this](int percent) { if (percent != m_percent) { m_percent = percent; showStatus(); } });
    connect(&m_model, &SpeechModel::failed, this, [this](const QString &why) { m_percent = -1; m_problem = why; showStatus(); });
    connect(m_download, &QPushButton::clicked, this, [this] {
        m_problem.clear();
        if (m_model.isDownloading()) {
            m_model.cancel();
            m_percent = -1;
        } else {
            m_model.download();
        }
        showStatus();
    });
    connect(m_size, &QComboBox::currentIndexChanged, this, [this] {
        m_model.setSource(SpeechModel::standard(SpeechModel::Size(m_size->currentData().toInt())));
        m_percent = -1;
        m_problem.clear();
        stop();
        start();
    });
    connect(m_doubtful, &QCheckBox::toggled, this, &VoicePanel::redraw);
    connect(clear, &QPushButton::clicked, this, [this] { m_said.clear(); redraw(); });
    showStatus();
}

VoicePanel::~VoicePanel()
{
    m_transcriber->quit();
    m_thread.quit();
    m_thread.wait();
}

void VoicePanel::closeEvent(QCloseEvent *e)
{
    QDockWidget::closeEvent(e);
    emit closed();
}

QString VoicePanel::loadedModel() const
{
    if (!m_loaded) return m_loading ? tr("Loading…") : tr("Off");
    return m_size->currentData().toInt() == SpeechModel::Large ? "Whisper large-v3 turbo" : "Whisper small.en";
}

void VoicePanel::setOn(bool on)
{
    if (on == m_on) return;
    m_on = on;
    if (on) start();
    else stop();
    showStatus();
}

void VoicePanel::stop()                 // the model takes much memory
{
    m_loaded = m_loading = m_behind = false;
    QMetaObject::invokeMethod(m_transcriber, &Transcriber::unload);
}

void VoicePanel::start()
{
    if (m_on && !m_loaded && !m_loading && m_model.isThere() && Transcriber::supported()) {
        m_loading = true;
        QMetaObject::invokeMethod(m_transcriber, [t = m_transcriber, path = m_model.source().path] { t->load(path); });
    }
    showStatus();
}

void VoicePanel::listenTo(int vfo, const std::optional<Tuning> &tuning, const QString &why)
{
    const std::optional<Tuning> t = m_on && tuning && VoiceReader::isVoice(tuning->mode) ? tuning : std::nullopt;
    const QString reason = tuning && !t ? tr("Voice text needs LSB, USB, AM or FM.") : why;
    if (vfo == m_vfo && t == m_tuning && reason == m_why) return;
    m_vfo = vfo;
    m_tuning = t;
    m_why = reason;
    QMetaObject::invokeMethod(m_reader, [r = m_reader, vfo, t] { r->listenTo(vfo, t); });
    showStatus();
}

void VoicePanel::showStatus()
{
    const bool there = m_model.isThere(), able = Transcriber::supported();
    m_download->setVisible(able && !there);
    m_download->setText(m_model.isDownloading() ? tr("Stop") : tr("Download the speech model"));
    QString s;
    if (!able) s = tr("This computer's processor is too old for the speech model.");
    else if (m_model.isDownloading()) s = tr("Downloading the speech model: %1%").arg(std::max(0, m_percent));
    else if (!m_problem.isEmpty()) s = m_problem + '.';
    else if (!there) s = tr("Writes down what is said, on this computer: no sound leaves it. For that it needs a speech model, %1 MB from huggingface.co, once.")
                             .arg(m_model.source().bytes / 1000000);
    else if (m_loading) s = tr("Opening the speech model");
    else if (!m_tuning) s = m_why;
    else if (m_behind) s = m_size->currentData().toInt() == SpeechModel::Large ? tr("This computer cannot keep up, so some is left out. The small model is faster.")
                                                                               : tr("This computer cannot keep up, so some is left out.");
    else s = tr("Listening to VFO %1, %2 kHz").arg(m_vfo ? "B" : "A").arg(double(m_tuning->tuneHz) / 1000, 0, 'f', 1);
    m_status->setText(s);
    m_status->setVisible(!s.isEmpty());
}

void VoicePanel::add(const VoiceText &said)
{
    if (said.text.isEmpty()) return;
    VoiceText t = said;
    t.text = voice::withCalls(t.text, &t.calls, m_known);
    m_said.push_back(t);
    if (m_said.size() > kMost) {
        m_said.pop_front();
        redraw();
        return;
    }
    if (t.doubtful && !m_doubtful->isChecked()) return;
    // Follows along, unless the reader has scrolled back.
    QScrollBar *bar = m_text->verticalScrollBar();
    const bool follow = bar->value() >= bar->maximum() - 4;
    const int at = bar->value();
    m_text->append(line(m_said.size() - 1));
    bar->setValue(follow ? bar->maximum() : at);
}

QString VoicePanel::line(size_t i) const
{
    const VoiceText &t = m_said[i];
    QString text = t.text.toHtmlEscaped();
    for (const QString &call : t.calls) {
        const bool known = m_known && m_known(call);
        text.replace(QRegularExpression("(?<![A-Z0-9/])" + QRegularExpression::escape(call) + "(?![A-Z0-9/])"),
                     QString("<b><span style='color:%1'>%2</span></b>").arg(known ? "#4dd0e1" : "#fac775", call));
    }
    if (t.doubtful) text = "<i><span style='color:#76869f'>" + text + "</span></i>";
    // The frequency where it changes.
    QString head;
    const VoiceText *before = nullptr;
    for (size_t k = i; k-- > 0 && !before;) if (!m_said[k].doubtful || m_doubtful->isChecked()) before = &m_said[k];
    if (!before || before->vfo != t.vfo || std::abs(before->hz - t.hz) > 300)
        head = QString("<b>%1 kHz</b><br>").arg(double(t.hz) / 1000, 0, 'f', 1);
    const QString time = t.startMs ? QDateTime::fromMSecsSinceEpoch(t.startMs, QTimeZone::utc()).toString("HH:mm:ss") : QString();
    return head + "<span style='color:#76869f'>" + time + "</span>&nbsp; " + text;
}

void VoicePanel::redraw()
{
    QStringList l;
    for (size_t i = 0; i < m_said.size(); ++i) if (!m_said[i].doubtful || m_doubtful->isChecked()) l << line(i);
    m_text->clear();
    for (const QString &s : l) m_text->append(s);
    m_text->verticalScrollBar()->setValue(m_text->verticalScrollBar()->maximum());
}

void VoicePanel::load(const QSettings &s)
{
    m_doubtful->setChecked(s.value("voice/doubtful", true).toBool());
    const int size = m_size->findData(s.value("voice/model", int(SpeechModel::kUsual)));
    if (size >= 0) m_size->setCurrentIndex(size);
}

void VoicePanel::save(QSettings &s) const
{
    s.setValue("voice/doubtful", m_doubtful->isChecked());
    s.setValue("voice/model", m_size->currentData());
}
