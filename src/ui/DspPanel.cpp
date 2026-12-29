#include "ui/DspPanel.h"
#include "audio/AudioEngine.h"
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>

DspPanel::DspPanel(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Advanced DSP"));
    setObjectName("advancedDsp");
    auto *layout = new QGridLayout(this);
    auto *intro = new QLabel(tr("Local audio · MAIN and SUB\nUse the audio strip to turn NB, Notch and Peak on or off."));
    intro->setWordWrap(true);
    layout->addWidget(intro, 0, 0, 1, 2);
    const auto section = [&](int row, int col, const QString &title) {
        auto *group = new QGroupBox(title);
        layout->addWidget(group, row, col);
        auto *form = new QFormLayout(group);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return form;
    };
    const auto field = [this](QFormLayout *form, const char *id, const QString &label, const QString &unit,
                              int low, int high, int step, int initial, const QString &help) {
        auto *box = new QSpinBox;
        box->setObjectName(id);
        box->setRange(low, high);
        box->setSingleStep(step);
        box->setSuffix(unit);
        box->setValue(initial);
        box->setKeyboardTracking(false);
        box->setToolTip(help);
        form->addRow(label, box);
        form->labelForField(box)->setToolTip(help);
        m_fields.push_back({box, initial});
        connect(box, &QSpinBox::valueChanged, this, &DspPanel::changed);
        return box;
    };
    const AudioDynamics d;
    const ToneSettings t;
    auto *agc = section(1, 0, tr("Audio AGC"));
    m_hang = field(agc, "hangMs", tr("Hang"), tr(" ms"), 0, 1000, 25, d.hangMs,
                   tr("How long gain stays down after a strong signal. Shorten to hear a weak station sooner."));
    m_release = field(agc, "releaseMs", tr("Release"), tr(" ms"), 50, 3000, 50, d.releaseMs,
                      tr("How gradually gain recovers after the hang. Increase to smooth out pumping."));
    auto *nb = section(1, 1, tr("Impulse blanker · NB"));
    m_tail = field(nb, "blankerTailUs", tr("Tail"), tr(" µs"), 10, 500, 10, d.blankerTailUs,
                   tr("Mute this long after a pulse. Use the shortest time that removes the click."));
    nb->addRow(new QLabel(tr("WNB works independently.")));
    auto *notch = section(2, 0, tr("Auto Notch · SSB / AM"));
    m_width = field(notch, "notchWidthHz", tr("Width"), tr(" Hz"), 10, 100, 5, t.notchWidthHz,
                    tr("Width of each notch stage. Wider cuts drifting whistles but removes more nearby audio."));
    m_prominence = field(notch, "prominenceDb", tr("Threshold"), tr(" dB"), 4, 30, 1, t.prominenceDb,
                         tr("How far a steady tone must stand above its neighbors. Raise to reject fewer signals."));
    auto *cw = section(2, 1, tr("CW Peak"));
    m_peak = field(cw, "peakWidthHz", tr("Width"), tr(" Hz"), 40, 400, 10, t.peakWidthHz,
                   tr("Width of each peak stage. Narrow for more selectivity, widen to reduce ringing."));
    m_search = field(cw, "searchHz", tr("Track ±"), tr(" Hz"), 25, 500, 25, t.searchHz,
                     tr("Maximum distance from the VFO to follow a CW signal within the passband."));
    m_background = field(cw, "backgroundPercent", tr("Background"), tr(" %"), 0, 100, 5, t.backgroundPercent,
                         tr("Amount of unfiltered audio mixed back in. At 100% the peak has no effect."));
    m_compare = new QCheckBox(tr("Listen with defaults"));
    m_compare->setObjectName("dspCompare");
    m_compare->setToolTip(tr("Temporarily use the original values. Close the panel or uncheck to hear your settings."));
    layout->addWidget(m_compare, 3, 0);
    connect(m_compare, &QCheckBox::toggled, this, [this](bool on) {
        for (auto &f : m_fields) f.box->setEnabled(!on);
        emit changed();
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::RestoreDefaults | QDialogButtonBox::Close);
    auto *reset = buttons->button(QDialogButtonBox::RestoreDefaults);
    reset->setObjectName("dspReset");
    reset->setAutoDefault(false);
    connect(reset, &QPushButton::clicked, this, [this] {
        for (auto &f : m_fields) {
            const QSignalBlocker guard(f.box);
            f.box->setValue(f.initial);
        }
        if (m_compare->isChecked()) m_compare->setChecked(false);
        else emit changed();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    layout->addWidget(buttons, 3, 1);
}

void DspPanel::hideEvent(QHideEvent *event)
{
    m_compare->setChecked(false);
    QDialog::hideEvent(event);
}

void DspPanel::apply(AudioSettings &audio) const
{
    if (m_compare->isChecked()) return; // applyAudio starts with a fresh AudioSettings
    audio.dynamics = {m_hang->value(), m_release->value(), m_tail->value()};
    audio.tones.notchWidthHz = m_width->value();
    audio.tones.prominenceDb = m_prominence->value();
    audio.tones.peakWidthHz = m_peak->value();
    audio.tones.searchHz = m_search->value();
    audio.tones.backgroundPercent = m_background->value();
}

void DspPanel::load(const QSettings &settings)
{
    for (auto &f : m_fields) {
        const QSignalBlocker guard(f.box);
        bool ok;
        const int v = settings.value("dsp/" + f.box->objectName()).toInt(&ok);
        f.box->setValue(ok && v >= f.box->minimum() && v <= f.box->maximum() ? v : f.initial);
    }
}

void DspPanel::save(QSettings &settings) const
{
    for (auto &f : m_fields) settings.setValue("dsp/" + f.box->objectName(), f.box->value());
}
