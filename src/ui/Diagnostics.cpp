#include "ui/MainWindow.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSaveFile>
#include <QSysInfo>
#include <QVBoxLayout>

namespace {
const QString none = QStringLiteral("—");

QString duration(qint64 seconds)
{
    return QStringLiteral("%1:%2:%3").arg(seconds / 3600).arg(seconds / 60 % 60, 2, 10, QChar('0'))
        .arg(seconds % 60, 2, 10, QChar('0'));
}

// One point per refresh. A missing measurement leaves a gap.
class Trend : public QWidget {
public:
    explicit Trend(QColor color) : m_color(color) { setFixedHeight(44); }
    void append(double value)
    {
        if (m_values.size() == 60) m_values.removeFirst();
        m_values.append(value);
        update();
    }
    void reset() { m_values.clear(); update(); }
private:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor("#344356"));
        for (int y : {4, 22, 40}) p.drawLine(0, y, width(), y);
        double peak = 1;
        for (double v : m_values) peak = std::max(peak, v);
        p.setPen(QPen(m_color, 2, Qt::SolidLine, Qt::RoundCap));
        // Grow the time window to a minute as measurements arrive.
        const auto intervals = std::max<qsizetype>(1, m_values.size() - 1);
        QPointF last;
        bool joined = false;
        for (int i = 0; i < m_values.size(); ++i) {
            const double v = m_values[i];
            if (v < 0) { joined = false; continue; }
            QPointF pt(2 + i * (width() - 4.) / double(intervals), 40 - 36 * v / peak);
            if (joined) {
                QPainterPath shade;
                shade.moveTo(last.x(), 40);
                shade.lineTo(last);
                shade.lineTo(pt);
                shade.lineTo(pt.x(), 40);
                QColor fill = m_color;
                fill.setAlpha(24);
                p.fillPath(shade, fill);
                p.drawLine(last, pt);
            } else p.drawPoint(pt);
            last = pt;
            joined = true;
        }
        if (joined) { p.setBrush(m_color); p.drawEllipse(last, 2., 2.); }
    }
    QList<double> m_values;
    QColor m_color;
};

struct FileRate {
    qint64 bytes = 0;
    QElapsedTimer clock;
    double rate = 0;
    void progress(qint64 total)
    {
        if (total && clock.isValid() && clock.elapsed() > 0)
            rate = double(total - bytes) / (1000 * double(clock.elapsed()));
        else rate = 0;
        clock.start();
        bytes = total;
    }
    double current() const { return clock.isValid() && clock.elapsed() < 1500 ? rate : 0; }
};

class Diagnostics : public QDialog {
public:
    explicit Diagnostics(QWidget *parent) : QDialog(parent)
    {
        setObjectName("diagnostics");
        setWindowTitle(tr("Diagnostics"));
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        setStyleSheet(R"(
            QDialog#diagnostics { background: #101823; }
            QLabel { color: #b2c1d4; background: transparent; }
            QFrame#card { background: #1a2635; border: 1px solid #304156; border-radius: 9px; }
            QLabel#section { color: #81baff; font-weight: bold; }
            QLabel[value="true"] { color: #f0f5fb; font-weight: bold; }
            QPushButton { border: 1px solid #455973; border-radius: 5px; background: #243346; color: #f0f5fb; padding: 6px 12px; }
            QPushButton:hover, QPushButton:focus { background: #364b64; }
            QPushButton:pressed { background: #162133; }
        )");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 14);
        layout->setSpacing(12);
        auto *top = new QHBoxLayout;
        auto *heading = new QLabel(tr("Diagnostics"));
        heading->setStyleSheet("font-size: 21px; font-weight: bold; color: #f0f5fb");
        top->addWidget(heading);
        top->addStretch();
        source = new QLabel;
        source->setObjectName("diagnosticSource");
        top->addWidget(source);
        layout->addLayout(top);
        auto *grid = new QGridLayout;
        grid->setSpacing(12);
        layout->addLayout(grid);
        QGridLayout *rows = nullptr;
        auto group = [&](int i, const QString &name) {
            auto *box = new QFrame;
            box->setObjectName("card");
            rows = new QGridLayout(box);
            rows->setContentsMargins(14, 12, 14, 12);
            rows->setHorizontalSpacing(20);
            rows->setVerticalSpacing(6);
            auto *title = new QLabel(name);
            title->setObjectName("section");
            rows->addWidget(title, 0, 0, 1, 2);
            grid->addWidget(box, i / 2, i % 2);
            entries.append({name, nullptr});
        };
        auto field = [&](const QString &name, const QString &tip = {}) {
            auto *label = new QLabel(name);
            auto *value = new QLabel(none);
            value->setProperty("value", true);
            value->setTextFormat(Qt::PlainText);
            value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            label->setToolTip(tip);
            value->setToolTip(tip);
            const int row = rows->rowCount();
            rows->addWidget(label, row, 0);
            rows->addWidget(value, row, 1);
            entries.append({name, value});
            return value;
        };
        group(0, tr("Radio connection"));
        throughput = field(tr("I/Q throughput"));
        throughput->setObjectName("iqThroughput");
        rows->addWidget(network = new Trend(QColor("#57d6b1")), 2, 0, 1, 2);
        loss = field(tr("Dropped frames"));
        clips = field(tr("Clipped samples"));
        cat = field(tr("CAT ping / jitter"), tr("Latest timing request and smoothed change between replies. Includes the radio’s response time."));
        cat->setObjectName("catTiming");
        uptime = field(tr("Stream uptime"));
        reconnects = field(tr("Reconnects"), tr("Successful automatic reconnections since Connect."));
        group(1, tr("Signal processing"));
        dsp = field(tr("DSP time / frame"), tr("Average synchronous processing time on the I/Q thread, including spectrum and audio."));
        dsp->setObjectName("dspFrameTime");
        rows->addWidget(processing = new Trend(QColor("#81baff")), 2, 0, 1, 2);
        buffer = field(tr("Audio reserve"));
        underruns = field(tr("Audio underruns"), tr("Times the output ran dry after starting, including transmit pauses, since launch."));
        cw = field(tr("CW signals / waiting"));
        cw->setText("0 / 0");
        jobs = field(tr("CW / FT jobs"), tr("Outstanding CW and FT8/FT4 decoder jobs at the last skimmer update."));
        spots = field(tr("Listed signals"));
        group(2, tr("Recording and replay"));
        files = field(tr("Recording"));
        speed = field(tr("File growth"), tr("Combined I/Q and audio file growth, including buffered writes."));
        iqQueue = field(tr("I/Q queue"));
        audioQueue = field(tr("Audio queue"));
        replay = field(tr("Replay history"), tr("Live history duration and payload size, excluding snapshots held for playback or saving."));
        group(3, tr("Software and models"));
        field(tr("shK4-IQ"))->setText(qApp->applicationVersion().isEmpty() ? tr("Test build") : qApp->applicationVersion());
        field(tr("Operating system"))->setText(QSysInfo::productType() + " " + QSysInfo::productVersion());
        field(tr("Qt / processor"))->setText(QString::fromLatin1(qVersion()) + " / " + QSysInfo::currentCpuArchitecture());
        decoder = field(tr("CW decoder"));
        decoder->setText(tr("Off"));
        speech = field(tr("Speech model"));
        reduction = field(tr("Noise reduction"), tr("Actual noise reduction status for each enabled receiver."));
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        auto *footer = new QHBoxLayout;
        footer->addWidget(new QLabel(tr("Up to 60 s · Auto scale · 1 s refresh")));
        footer->addStretch();
        auto *copy = new QPushButton(tr("Copy report"));
        auto *save = new QPushButton(tr("Export…"));
        for (auto *b : {copy, save}) {
            b->setAutoDefault(false);
            b->setToolTip(tr("Only the measurements shown here and the UTC time are included."));
            footer->addWidget(b);
        }
        layout->addLayout(footer);
        connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(report()); });
        connect(save, &QPushButton::clicked, this, [this] {
            const auto snapshot = report();
            const auto path = QFileDialog::getSaveFileName(this, tr("Export diagnostics"), "shK4-IQ-diagnostics.txt", tr("Text files (*.txt)"));
            if (path.isEmpty()) return;
            QSaveFile file(path);
            const auto bytes = snapshot.toUtf8();
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
                QMessageBox::warning(this, tr("Diagnostics"), file.errorString());
        });
        timer.setInterval(1000);
        resize(700, sizeHint().height());
    }

    // An allowlist of display fields. Never export settings, device names or raw error messages.
    QString report() const
    {
        QString out = "shK4-IQ diagnostics  " + QDateTime::currentDateTimeUtc().toString(Qt::ISODate)
            + "\n" + source->text() + "\n";
        for (const auto &[name, value] : entries)
            out += value ? name + "\t" + value->text() + "\n" : "\n" + name + "\n";
        return out;
    }

    void showEvent(QShowEvent *e) override
    {
        QDialog::showEvent(e);
        timer.start();
    }

    void hideEvent(QHideEvent *e) override
    {
        timer.stop();
        network->reset();
        processing->reset();
        dsp->setText(none);
        QDialog::hideEvent(e);
    }

    QList<std::pair<QString, QLabel *>> entries;
    QLabel *source, *throughput, *loss, *clips, *cat, *uptime, *reconnects;
    QLabel *dsp, *buffer, *underruns, *cw, *jobs, *spots;
    QLabel *files, *speed, *iqQueue, *audioQueue, *replay, *decoder, *speech, *reduction;
    Trend *network, *processing;
    QTimer timer;
    QElapsedTimer stream;
    int returns = 0, cwJobs = 0, ftJobs = 0;
    bool connectedBefore = false, pending = false;
    quint64 lastNs = 0, lastFrames = 0;
    double mbps = -1;
    FileRate iqRate, audioRate;
};
}

void MainWindow::buildDiagnostics(QMenu *menu)
{
    auto *d = new Diagnostics(this);
    connect(m_iq, &IqClient::stateChanged, d, [d](IqClient::State state, const QString &) {
        using State = IqClient::State;
        if (state == State::Stopped) {
            d->connectedBefore = false;
            d->returns = 0;
            d->loss->setText(none);
            d->clips->setText(none);
            d->network->reset();
            d->processing->reset();
        }
        if (state == State::Streaming) {
            if (d->connectedBefore) ++d->returns;
            d->connectedBefore = true;
            d->stream.start();
        } else {
            d->stream.invalidate();
            d->mbps = -1;
        }
    });
    connect(m_iq, &IqClient::statsUpdated, d, [d](double rate, quint64 lost, quint64 clipped) {
        d->mbps = rate;
        d->loss->setText(QString::number(lost));
        d->clips->setText(QString::number(clipped));
    });
    connect(m_recorder, &IqRecorder::progress, d, [d](double, qint64 bytes) { d->iqRate.progress(bytes); });
    connect(m_audioRecorder, &AudioRecorder::progress, d, [d](double, qint64 bytes) { d->audioRate.progress(bytes); });
    connect(m_skimmer->skimmer(), &CwSkimmer::workload, d, [d](int active, int waiting, int jobs, const QString &decoder) {
        d->cw->setText(QStringLiteral("%1 / %2").arg(active).arg(waiting));
        d->cwJobs = jobs;
        d->decoder->setText(decoder);
    });
    connect(m_skimmer->digital(), &DigitalSkimmer::workload, d, [d](int jobs) { d->ftJobs = jobs; });
    const auto refresh = [this, d] {
        using State = IqClient::State;
        QString source;
        if (m_replaying) source = tr("Instant replay");
        else if (m_playing) source = tr("File playback");
        else switch (m_iqState) {
            case State::Streaming: source = tr("Live I/Q"); break;
            case State::Stopped: source = tr("Disconnected"); break;
            case State::Retrying: source = tr("Reconnecting"); break;
            default: source = tr("Connecting"); break;
        }
        d->source->setText(source);
        const QString style = d->stream.isValid() ? "color: #57d6b1" : "color: #b2c1d4";
        if (d->source->styleSheet() != style) d->source->setStyleSheet(style);
        d->throughput->setText(d->mbps < 0 ? none : tr("%1 Mb/s").arg(d->mbps, 0, 'f', 2));
        d->network->append(d->mbps);
        d->uptime->setText(d->stream.isValid() ? duration(d->stream.elapsed() / 1000) : none);
        d->reconnects->setText(QString::number(d->returns));
        m_cat.requestTiming();
        const auto timing = m_cat.timing();
        const auto millis = [](double ms) { return ms < 0 ? none : tr("%1 ms").arg(ms, 0, 'f', 1); };
        d->cat->setText(m_cat.isOnline() ? millis(timing.pingMs) + " / " + millis(timing.jitterMs) : tr("Offline"));
        d->jobs->setText(QStringLiteral("%1 / %2").arg(d->cwJobs).arg(d->ftJobs));
        d->spots->setText(QString::number(m_heard.size()));
        d->speech->setText(m_voice->loadedModel());
        const bool iq = m_recording != Capture::Idle, audio = m_recordingAudio != Capture::Idle;
        d->files->setText(iq && audio ? tr("I/Q + audio") : iq ? tr("I/Q") : audio ? tr("Audio") : tr("Off"));
        const double rate = (iq ? d->iqRate.current() : 0) + (audio ? d->audioRate.current() : 0);
        d->speed->setText(iq || audio ? tr("%1 MB/s").arg(rate, 0, 'f', 2) : none);
        const auto depth = [](RecordingQueue &q) {
            return tr("%1 / %2 MiB").arg(double(q.pendingBytes()) / 1048576, 0, 'f', 2).arg(q.limit() / 1048576);
        };
        d->iqQueue->setText(depth(m_iqQueue));
        d->audioQueue->setText(depth(m_audioQueue));

        // One outstanding request at most. A busy worker must never block the window.
        if (d->pending) return;
        d->pending = true;
        const bool first = !d->timer.isActive();
        QMetaObject::invokeMethod(m_conditioner, [this, d, first] {
            const auto ns = m_conditioner->processingNs(), frames = m_conditioner->frames();
            const auto bytes = m_history->retainedBytes();
            const auto ms = m_audio->bufferedMs();
            const auto dry = m_audio->underruns();
            const auto reduction = m_audio->reductionStatus();
            QMetaObject::invokeMethod(d, [this, d, first, ns, frames, bytes, ms, dry, reduction] {
                d->reduction->setText(reduction);
                d->pending = false;
                const double time = first || frames == d->lastFrames ? -1 :
                    double(ns - d->lastNs) / double(frames - d->lastFrames) / 1000;
                d->lastNs = ns;
                d->lastFrames = frames;
                d->dsp->setText(time < 0 ? none : tr("%1 µs").arg(time, 0, 'f', 1));
                d->processing->append(time);
                d->buffer->setText(ms < 0 ? tr("Off") : tr("%1 ms").arg(ms));
                d->underruns->setText(QString::number(dry));
                d->replay->setText(tr("%1 s · %2 MiB").arg(int(m_kept)).arg(double(bytes) / 1048576, 0, 'f', 1));
            });
        });
    };
    connect(&d->timer, &QTimer::timeout, d, refresh);
    auto *action = menu->addAction(tr("Diagnostics…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), d, [d, refresh] {
        if (!d->timer.isActive()) refresh();
        d->show();
        d->raise();
        d->activateWindow();
    });
    action->setObjectName("showDiagnostics");
}
