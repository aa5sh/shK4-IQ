#include "ui/DspPanel.h"
#include <QComboBox>
#include <QHBoxLayout>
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
    m_profiles = new QGroupBox;
    layout->addWidget(m_profiles, 0, 0, 1, 2);
    auto *row = new QHBoxLayout(m_profiles);
    m_names = new QComboBox;
    m_names->setObjectName("dspProfiles");
    m_names->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_names->setMinimumContentsLength(14);
    m_names->setPlaceholderText(tr("No saved profiles"));
    row->addWidget(m_names, 1);
    auto action = [&](const char *id, const QString &label, auto signal) {
        auto *button = new QPushButton(label);
        button->setObjectName(id);
        button->setAutoDefault(false);
        row->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, signal] { emit (this->*signal)(m_names->currentText()); });
        return button;
    };
    auto *load = action("dspLoad", tr("Load"), &DspPanel::loadProfile);
    action("dspSave", tr("Save as…"), &DspPanel::saveProfile);
    auto *remove = action("dspDelete", tr("Delete"), &DspPanel::deleteProfile);
    load->setEnabled(false);
    remove->setEnabled(false);
    connect(m_names, &QComboBox::currentIndexChanged, this, [load, remove](int index) {
        load->setEnabled(index >= 0);
        remove->setEnabled(index >= 0);
    });
    auto *comparison = new QHBoxLayout;
    layout->addLayout(comparison, 1, 0, 1, 2);
    m_side = new QLabel;
    m_side->setObjectName("dspSide");
    comparison->addWidget(m_side, 1);
    m_switch = new QPushButton;
    m_switch->setObjectName("dspSwitch");
    m_switch->setAutoDefault(false);
    comparison->addWidget(m_switch);
    connect(m_switch, &QPushButton::clicked, this, &DspPanel::switchSide);
    m_keep = new QPushButton;
    m_keep->setObjectName("dspKeep");
    m_keep->setAutoDefault(false);
    m_keep->setToolTip(tr("Finish the comparison and discard the other temporary setup. Saved profiles stay unchanged."));
    comparison->addWidget(m_keep);
    connect(m_keep, &QPushButton::clicked, this, &DspPanel::keepSide);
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
    };
    const AudioDynamics d;
    const ToneSettings t;
    auto *agc = section(2, 0, tr("Audio AGC"));
    field(agc, "hangMs", tr("Hang"), tr(" ms"), 0, 1000, 25, d.hangMs,
                   tr("How long gain stays down after a strong signal. Shorten to hear a weak station sooner."));
    field(agc, "releaseMs", tr("Release"), tr(" ms"), 50, 3000, 50, d.releaseMs,
                      tr("How gradually gain recovers after the hang. Increase to smooth out pumping."));
    auto *nb = section(2, 1, tr("Impulse blanker · NB"));
    field(nb, "blankerTailUs", tr("Tail"), tr(" µs"), 10, 500, 10, d.blankerTailUs,
                   tr("Mute this long after a pulse. Use the shortest time that removes the click."));
    nb->addRow(new QLabel(tr("WNB works independently.")));
    auto *notch = section(3, 0, tr("Auto Notch · SSB / AM"));
    field(notch, "notchWidthHz", tr("Width"), tr(" Hz"), 10, 100, 5, t.notchWidthHz,
                    tr("Width of each notch stage. Wider cuts drifting whistles but removes more nearby audio."));
    field(notch, "prominenceDb", tr("Threshold"), tr(" dB"), 4, 30, 1, t.prominenceDb,
                         tr("How far a steady tone must stand above its neighbors. Raise to reject fewer signals."));
    auto *cw = section(3, 1, tr("CW Peak"));
    field(cw, "peakWidthHz", tr("Width"), tr(" Hz"), 40, 400, 10, t.peakWidthHz,
                   tr("Width of each peak stage. Narrow for more selectivity, widen to reduce ringing."));
    field(cw, "searchHz", tr("Track ±"), tr(" Hz"), 25, 500, 25, t.searchHz,
                     tr("Maximum distance from the VFO to follow a CW signal within the passband."));
    field(cw, "backgroundPercent", tr("Background"), tr(" %"), 0, 100, 5, t.backgroundPercent,
                         tr("Amount of unfiltered audio mixed back in. At 100% the peak has no effect."));
    m_compare = new QCheckBox(tr("Listen with defaults"));
    m_compare->setObjectName("dspCompare");
    m_compare->setToolTip(tr("Temporarily use the original values. Close the panel or uncheck to hear your settings."));
    layout->addWidget(m_compare, 4, 0);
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
    layout->addWidget(buttons, 4, 1);
}

void DspPanel::showComparison(bool active, bool sideB)
{
    m_side->setText(!active ? tr("Compare two DSP setups") : sideB ? tr("Editing DSP B") : tr("Editing DSP A"));
    m_switch->setText(!active ? tr("Start A/B") : sideB ? tr("Switch to A") : tr("Switch to B"));
    m_switch->setToolTip(active ? tr("Keep edits on this side and listen to the other setup.")
                                : tr("Keep current settings as A. Edit a copy on B or load a profile into it."));
    m_keep->setText(sideB ? tr("Keep B") : tr("Keep A"));
    m_keep->setVisible(active);
}

void DspPanel::hideEvent(QHideEvent *event)
{
    m_compare->setChecked(false);
    QDialog::hideEvent(event);
}

void DspPanel::setProfiles(const QString &group, const QStringList &names, const QString &selected)
{
    m_profiles->setTitle(tr("DSP profiles · %1").arg(group));
    m_names->clear();
    m_names->addItems(names);
    if (!names.isEmpty()) m_names->setCurrentIndex(std::max(0, m_names->findText(selected)));
}

QVariantMap DspPanel::values() const
{
    QVariantMap result;
    for (auto &f : m_fields) result.insert(f.box->objectName(), f.box->value());
    return result;
}

void DspPanel::apply(const QVariantMap &v, AudioSettings::Receiver &rx, bool selected) const
{
    if (selected && m_compare->isChecked()) return;
    rx.dynamics = {v.value("hangMs").toInt(), v.value("releaseMs").toInt(), v.value("blankerTailUs").toInt()};
    rx.tones.notchWidthHz = v.value("notchWidthHz").toInt();
    rx.tones.prominenceDb = v.value("prominenceDb").toInt();
    rx.tones.peakWidthHz = v.value("peakWidthHz").toInt();
    rx.tones.searchHz = v.value("searchHz").toInt();
    rx.tones.backgroundPercent = v.value("backgroundPercent").toInt();
}

void DspPanel::load(const QSettings &settings)
{
    QVariantMap v;
    for (auto &f : m_fields) v.insert(f.box->objectName(), settings.value("dsp/" + f.box->objectName()));
    setValues(v);
}

void DspPanel::setValues(const QVariantMap &values)
{
    const QSignalBlocker quiet(this);
    m_compare->setChecked(false);
    for (auto &f : m_fields) {
        const QSignalBlocker guard(f.box);
        bool ok;
        const int v = values.value(f.box->objectName()).toInt(&ok);
        f.box->setValue(ok && v >= f.box->minimum() && v <= f.box->maximum() ? v : f.initial);
    }
}

void DspPanel::save(QSettings &settings) const
{
    for (auto &f : m_fields) settings.setValue("dsp/" + f.box->objectName(), f.box->value());
}
