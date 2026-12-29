#include "ui/MainWindow.h"
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <algorithm>

namespace {
constexpr int kSlots = 4;

struct Group {
    QString name;
    bool symmetric = false;
    QString key(int slot) const { return QStringLiteral("receiveFilters/%1/%2").arg(name).arg(slot); }
};

Group groupFor(int mode)
{
    switch (mode) {
    case 1: case 2: return {"SSB"};
    case 3: case 7: return {"CW"};
    case 6: case 9: return {"DATA"};
    case 4: return {"FM", true};
    case 5: return {"AM", true};
    default: return {};
    }
}

struct Preset {
    QString name;
    int width = 0, pitch = 0;
};

// CAT BW and IS use units of 10 Hz. Keep the same resolution in playback.
int rounded(int hz) { return (hz + 5) / 10 * 10; }

Preset readPreset(const QSettings &settings, const Group &group, int slot)
{
    const auto map = settings.value(group.key(slot)).toMap();
    const int width = map.value("width").toInt(), pitch = map.value("pitch").toInt();
    if (width < (group.symmetric ? 1000 : 50) || width > (group.symmetric ? 15000 : 5000)
        || pitch < 0 || pitch > 3000) return {};
    return {map.value("name").toString().trimmed(), rounded(width), group.symmetric ? 0 : rounded(pitch)};
}
}

QPushButton *MainWindow::buildFilterButton()
{
    auto *button = new QPushButton(tr("Filters"));
    button->setObjectName("receiveFilters");
    button->setToolTip(tr("Recall or edit receive filters for the current mode"));
    auto *menu = new QMenu(button);
    button->setMenu(menu);
    // Stable shortcut names even when a slot is renamed or changes with mode.
    for (int slot = 0; slot <= kSlots; ++slot) {
        auto *action = new QAction(slot ? tr("Receive filter %1").arg(slot) : tr("Reset receive filter"), this);
        action->setObjectName(QString("receiveFilter%1").arg(slot));
        addAction(action);
        m_filterActions << action;
        connect(action, &QAction::triggered, this, [this, slot] { recallFilter(slot); });
    }
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        const int mode = m_mode->currentData().toInt();
        const Group group = groupFor(mode);
        const int channel = playbackVfo();
        const bool playback = m_playing, follow = followsRadio();
        const QString target = !follow ? tr("Local audio") :
            (playback ? tr("Playback · %1") : tr("K4 · %1")).arg(channel ? "SUB" : "MAIN");
        menu->addSection(tr("%1 · %2").arg(target, group.name));
        const auto add = [&](int slot, QString title) {
            const auto shortcut = m_filterActions[slot]->shortcut();
            if (!shortcut.isEmpty()) title += '\t' + shortcut.toString(QKeySequence::NativeText);
            menu->addAction(title, this, [this, slot, channel, playback, follow, mode] {
                if (mode != m_mode->currentData().toInt() || playback != m_playing || follow != followsRadio()
                    || (follow && channel != playbackVfo())) {
                    statusBar()->showMessage(tr("Receiver or mode changed. Choose the filter again."), 4000);
                    return;
                }
                recallFilter(slot);
            });
        };
        for (int slot = 1; slot <= kSlots; ++slot) {
            const auto p = readPreset(*m_settings, group, slot);
            if (p.name.isEmpty()) continue;
            QString title = tr("%1   %2 · %3 Hz").arg(slot).arg(QString(p.name).replace('&', "&&")).arg(p.width);
            if (p.pitch) title += tr(" · Shift %1 Hz").arg(p.pitch);
            add(slot, title);
        }
        add(0, tr("Reset to %1 Hz").arg(defaultWidth(mode)));
        menu->addSeparator();
        menu->addAction(tr("Edit presets…"), this, &MainWindow::editFilters);
    });
    return button;
}

void MainWindow::recallFilter(int slot)
{
    const int mode = m_mode->currentData().toInt();
    const auto group = groupFor(mode);
    if (group.name.isEmpty()) return;
    const auto p = slot ? readPreset(*m_settings, group, slot) : Preset{tr("Reset"), defaultWidth(mode), 0};
    if (p.name.isEmpty()) {
        statusBar()->showMessage(tr("No %1 filter in slot %2. Choose Filters → Edit presets…").arg(group.name).arg(slot), 4000);
        return;
    }
    if (followsRadio()) {
        const int i = playbackVfo();
        if (radio().vfo[i].mode != mode) {
            statusBar()->showMessage(tr("Waiting for the receiver mode."), 4000);
            return;
        }
        changeFilter(i, p.width, group.symmetric ? 0 : p.pitch ? p.pitch : CatClient::kDefaultPitch);
    } else {
        fillWidths();
        selectWidth(p.width);
        m_localPitch = p.pitch;
        applyAudio();
    }
}

void MainWindow::editFilters()
{
    const int mode = m_mode->currentData().toInt();
    const auto group = groupFor(mode);
    const int width = m_width->currentData().toInt();
    const int pitch = followsRadio() ? radio().vfo[playbackVfo()].pitchHz : m_localPitch;
    QDialog dialog(this);
    dialog.setObjectName("filterEditor");
    dialog.setWindowTitle(tr("%1 receive filters").arg(group.name));
    auto *grid = new QGridLayout(&dialog);
    auto *hint = new QLabel(tr("Name each filter you want to keep. “Use current” copies the width and pitch you opened this window with."));
    hint->setWordWrap(true);
    grid->addWidget(hint, 0, 0, 1, 6);
    grid->addWidget(new QLabel(tr("Slot")), 1, 0);
    grid->addWidget(new QLabel(tr("Name")), 1, 1);
    grid->addWidget(new QLabel(tr("Width")), 1, 2);
    if (!group.symmetric) grid->addWidget(new QLabel(tr("Center pitch")), 1, 3);
    struct Row { QLineEdit *name; QSpinBox *width, *pitch; };
    std::array<Row, kSlots> rows;
    for (int i = 0; i < kSlots; ++i) {
        const int slot = i + 1, row = i + 2;
        const auto p = readPreset(*m_settings, group, slot);
        auto *name = new QLineEdit(p.name);
        name->setMaxLength(32);
        name->setPlaceholderText(tr("Empty"));
        name->setObjectName(QString("filterName%1").arg(slot));
        const auto field = [&](int col, const QString &id, int min, int max, int value) {
            auto *box = new QSpinBox;
            box->setObjectName(id + QString::number(slot));
            box->setRange(min, max);
            box->setSingleStep(10);
            box->setSuffix(tr(" Hz"));
            box->setValue(value);
            grid->addWidget(box, row, col);
            return box;
        };
        auto *bw = field(2, "filterWidth", group.symmetric ? 1000 : 50, group.symmetric ? 15000 : 5000,
                         p.width ? p.width : defaultWidth(mode));
        auto *center = group.symmetric ? nullptr : field(3, "filterPitch", 0, 3000, p.pitch);
        if (center) center->setSpecialValueText(tr("Auto"));
        rows[i] = {name, bw, center};
        grid->addWidget(new QLabel(QString::number(slot)), row, 0);
        grid->addWidget(name, row, 1);
        auto *use = new QPushButton(tr("Use current"));
        auto *clear = new QPushButton(tr("Clear"));
        for (auto *button : {use, clear}) button->setAutoDefault(false);
        grid->addWidget(use, row, 4);
        grid->addWidget(clear, row, 5);
        connect(use, &QPushButton::clicked, &dialog, [=] {
            bw->setValue(width);
            if (center) center->setValue(pitch);
            if (name->text().trimmed().isEmpty()) name->setText(tr("Filter %1").arg(slot));
            name->setFocus();
            name->selectAll();
        });
        connect(clear, &QPushButton::clicked, &dialog, [this, name, bw, center, mode] {
            name->clear();
            bw->setValue(defaultWidth(mode));
            if (center) center->setValue(0);
        });
    }
    auto *help = new QLabel(group.symmetric ? tr("The filter stays centered on the carrier.") :
        tr("Auto uses the normal pitch for the mode. Enter 0 for Auto."));
    help->setTextFormat(Qt::PlainText);
    help->setText(help->text() + " " + tr("Values round to 10 Hz. Save your presets, then choose one from Filters to apply it."));
    help->setWordWrap(true);
    grid->addWidget(help, 6, 0, 1, 6);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    grid->addWidget(buttons, 7, 0, 1, 6);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        for (const auto &r : rows) {
            if (!r.pitch || r.name->text().trimmed().isEmpty()) continue;
            const int hz = rounded(r.pitch->value());
            const int minimum = mode == 3 || mode == 7 ? 50 : std::max(50, (rounded(r.width->value()) + 19) / 20 * 10);
            if (hz && hz < minimum) {
                help->setText(tr("For %1, use Auto or a center pitch of at least %2 Hz.").arg(r.name->text()).arg(minimum));
                r.pitch->setFocus();
                r.pitch->selectAll();
                return;
            }
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    for (int i = 0; i < kSlots; ++i) {
        const auto &r = rows[i];
        const auto key = group.key(i + 1);
        const auto name = r.name->text().trimmed();
        if (name.isEmpty()) m_settings->remove(key);
        else m_settings->setValue(key, QVariantMap{{"name", name}, {"width", rounded(r.width->value())},
                                                  {"pitch", r.pitch ? rounded(r.pitch->value()) : 0}});
    }
}
