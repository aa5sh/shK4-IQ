#pragma once
#include <QCheckBox>
#include <QLineEdit>
#include <functional>

// Only an explicit click can remove a credential. Restoring settings must never do so.
inline void bindPasswordOptions(QCheckBox *remember, QCheckBox *automatic, QLineEdit *host,
                                std::function<void(const QString &)> forget)
{
    QObject::connect(automatic, &QCheckBox::toggled, remember, [remember](bool on) {
        if (on) remember->setChecked(true);
    });
    QObject::connect(remember, &QCheckBox::toggled, automatic, [automatic](bool on) {
        if (!on) automatic->setChecked(false);
    });
    QObject::connect(remember, &QCheckBox::clicked, host, [host, forget](bool on) {
        const QString key = host->text().trimmed();
        if (!on && !key.isEmpty()) forget(key);
    });
}
