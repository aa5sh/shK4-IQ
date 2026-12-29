#include "ui/MainWindow.h"
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
QVariantMap connection(QLineEdit *host, QSpinBox *iq, QSpinBox *cat, QCheckBox *useCat)
{
    return {{"host", host->text().trimmed()}, {"iqPort", iq->value()},
            {"catPort", cat->value()}, {"useCat", useCat->isChecked()}};
}
}

void MainWindow::matchProfile()
{
    const auto current = connection(m_host, m_iqPort, m_catPort, m_useCat);
    for (auto it = m_connections.cbegin(); it != m_connections.cend(); ++it) {
        auto fields = it.value().toMap();
        fields.remove("remember");
        if (fields == current) {
            m_profiles->setCurrentIndex(m_profiles->findData(it.key()));
            return;
        }
    }
    m_profiles->setCurrentIndex(0);
}

void MainWindow::rememberProfile(bool on)
{
    // The existing keychain entry belongs to the address, including profiles on different ports.
    for (auto it = m_connections.begin(); it != m_connections.end(); ++it) {
        auto fields = it.value().toMap();
        if (fields.value("host").toString() != m_host->text().trimmed()) continue;
        fields["remember"] = on;
        it.value() = fields;
    }
    m_settings->setValue("connections", m_connections);
}

QWidget *MainWindow::buildProfiles()
{
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    m_profiles = new QComboBox;
    m_profiles->setObjectName("connectionProfiles");
    m_profiles->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_profiles->setMinimumWidth(120);
    m_profiles->addItem(tr("Custom"));
    m_connections = m_settings->value("connections").toMap();
    for (const auto &name : m_connections.keys()) m_profiles->addItem(name, name);
    auto *save = new QPushButton(tr("Save as…"));
    auto *remove = new QPushButton(tr("Delete…"));
    remove->setEnabled(false);
    layout->addWidget(m_profiles, 1);
    layout->addWidget(save);
    layout->addWidget(remove);
    for (auto *b : {save, remove}) b->setAutoDefault(false);
    connect(m_profiles, &QComboBox::currentIndexChanged, remove, [remove](int i) { remove->setEnabled(i > 0); });
    connect(m_host, &QLineEdit::textEdited, this, [this] {
        m_password->clear();
        m_connectAtStart = false;
        m_reconnect = false;
        m_autoConnect->setChecked(false);
        if (m_remember) m_remember->setChecked(false);
        matchProfile();
    });
    for (auto *port : {m_iqPort, m_catPort}) connect(port, &QSpinBox::valueChanged, this, &MainWindow::matchProfile);
    connect(m_useCat, &QCheckBox::toggled, this, &MainWindow::matchProfile);
    connect(m_profiles, &QComboBox::activated, this, [this](int i) {
        if (i == 0) {
            m_host->setFocus();
            m_host->selectAll();
            return;
        }
        const auto name = m_profiles->itemData(i).toString();
        const auto profile = m_connections.value(name).toMap();
        m_connectAtStart = false;
        m_reconnect = false;
        m_autoConnect->setChecked(false);
        m_password->clear();
        m_host->setText(profile.value("host").toString());
        m_iqPort->setValue(profile.value("iqPort").toInt());
        m_catPort->setValue(profile.value("catPort").toInt());
        m_useCat->setChecked(profile.value("useCat").toBool());
        m_profiles->setCurrentIndex(i);
        if (m_remember) {
            m_remember->setChecked(profile.value("remember").toBool());
            loadPassword();
        }
        m_password->setFocus();
    });
    connect(save, &QPushButton::clicked, this, [this] {
        if (m_host->text().trimmed().isEmpty()) {
            QMessageBox::information(m_setup, tr("Connection"), tr("Enter a K4 address first."));
            return;
        }
        const auto name = QInputDialog::getText(m_setup, tr("Save connection"), tr("Name"), QLineEdit::Normal,
                                                m_profiles->currentData().toString()).trimmed();
        if (name.isEmpty()) return;
        const int i = m_profiles->findData(name);
        if (i > 0 && QMessageBox::question(m_setup, tr("Save connection"), tr("Replace “%1”?").arg(name),
                                           QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        auto profile = connection(m_host, m_iqPort, m_catPort, m_useCat);
        if (m_remember && m_remember->isChecked()) profile["remember"] = true;
        m_connections.insert(name, profile);
        m_settings->setValue("connections", m_connections);
        if (i < 0) m_profiles->addItem(name, name);
        m_profiles->setCurrentIndex(m_profiles->findData(name));
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const auto name = m_profiles->currentData().toString();
        if (name.isEmpty() || QMessageBox::question(m_setup, tr("Delete connection"),
            tr("Delete “%1” from saved connections? The current fields and saved password will stay.").arg(name),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        m_connections.remove(name);
        m_settings->setValue("connections", m_connections);
        m_profiles->removeItem(m_profiles->currentIndex());
        m_profiles->setCurrentIndex(0);
    });
    return row;
}

void MainWindow::buildShortcuts(QMenu *menu)
{
    struct Binding {
        QAction *action;
        QString label;
        QList<QKeySequence> defaults;
    };
    QList<Binding> bindings;
    for (auto *action : menu->actions() + m_spans->actions()) {
        if (!action->shortcuts().isEmpty() || action->property("editableShortcut").toBool())
            bindings.append({action, action->text(), action->shortcuts()});
    }
    for (auto *action : m_filterActions) bindings.append({action, action->text(), {}});
    bindings.append({nullptr, tr("Bookmark"), {QKeySequence(Qt::CTRL | Qt::Key_B)}});
    const auto apply = [this, bindings](const QVariantMap &changes) {
        for (const auto &b : bindings) {
            auto keys = b.defaults;
            if (changes.contains(b.label)) {
                keys.clear();
                for (const auto &value : changes.value(b.label).toStringList()) {
                    const auto key = QKeySequence::fromString(value, QKeySequence::PortableText);
                    if (!key.isEmpty()) keys.append(key);
                }
            }
            if (b.action) b.action->setShortcuts(keys);
            else {
                m_bookmark->setShortcut(keys.value(0));
                const auto hint = keys.isEmpty() ? QString() : tr(" (%1)").arg(keys.first().toString(QKeySequence::NativeText));
                m_bookmark->setToolTip(tr("Name this moment in the recording") + hint);
            }
        }
    };
    apply(m_settings->value("shortcuts").toMap());
    menu->addSeparator();
    menu->addAction(tr("Keyboard Shortcuts…"), this, [this, bindings, apply] {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Keyboard shortcuts"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *hint = new QLabel(tr("Select a shortcut and press the new keys. Clear it to disable it. Escape always stops sending."));
        hint->setWordWrap(true);
        layout->addWidget(hint);
        auto *table = new QTableWidget(int(bindings.size()), 3);
        table->setHorizontalHeaderLabels({tr("Command"), tr("Shortcut"), tr("Alternate")});
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        layout->addWidget(table);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
        layout->addWidget(buttons);
        for (int i = 0; i < bindings.size(); ++i) {
            const auto &b = bindings.at(i);
            table->setItem(i, 0, new QTableWidgetItem(b.label));
            const auto keys = b.action ? b.action->shortcuts() : QList<QKeySequence>{m_bookmark->shortcut()};
            for (int j = 0; j < (b.action ? 2 : 1); ++j) {
                auto *edit = new QKeySequenceEdit(keys.value(j));
                edit->setMaximumSequenceLength(1);
                edit->setClearButtonEnabled(true);
                edit->setAccessibleName(j ? tr("%1 alternate").arg(b.label) : b.label);
                table->setCellWidget(i, j + 1, edit);
                connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, edit,
                        [edit, key = b.defaults.value(j)] { edit->setKeySequence(key); });
            }
        }
        table->resizeRowsToContents();
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            QHash<QKeySequence, QString> used;
            QVariantMap changes;
            for (int i = 0; i < bindings.size(); ++i) {
                const auto &b = bindings.at(i);
                QList<QKeySequence> keys;
                QStringList values;
                for (int j = 0; j < (b.action ? 2 : 1); ++j) {
                    auto *edit = qobject_cast<QKeySequenceEdit *>(table->cellWidget(i, j + 1));
                    const auto key = edit->keySequence();
                    if (key.isEmpty()) continue;
                    const auto k = key[0].key();
                    if (k == Qt::Key_Escape || (key[0].keyboardModifiers() == Qt::NoModifier &&
                                                (k < Qt::Key_F1 || k > Qt::Key_F35))) {
                        hint->setText(tr("Use a modifier or function key for %1. Escape is reserved.").arg(b.label));
                        edit->setFocus();
                        return;
                    }
                    if (used.contains(key)) {
                        hint->setText(tr("%1 and %2 use the same shortcut. Change or clear one.").arg(used.value(key), b.label));
                        edit->setFocus();
                        return;
                    }
                    used.insert(key, b.label);
                    keys.append(key);
                    values.append(key.toString(QKeySequence::PortableText));
                }
                if (keys != b.defaults) changes.insert(b.label, values);
            }
            apply(changes);
            m_settings->setValue("shortcuts", changes);
            dialog.accept();
        });
        dialog.resize(590, 540);
        dialog.exec();
    });
}
