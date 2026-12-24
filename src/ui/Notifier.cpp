// Notifications on systems other than macOS, from an icon in the system tray.
// It is there only once there has been something to say.
#include "ui/Notifier.h"
#include <QSystemTrayIcon>

struct Notifier::Private { QSystemTrayIcon tray{QIcon(":/shK4-IQ.png")}; };

Notifier::Notifier(QObject *parent) : QObject(parent) {}
Notifier::~Notifier() = default;
void Notifier::requestPermission() {}

void Notifier::show(const QString &, const QString &title, const QString &text, qint64, bool)
{
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    if (!d) {
        d = std::make_unique<Private>();
        d->tray.setToolTip("shK4-IQ");
        // There are no buttons here: a click brings the window up, with its own Tune.
        connect(&d->tray, &QSystemTrayIcon::messageClicked, this, &Notifier::clicked);
        connect(&d->tray, &QSystemTrayIcon::activated, this, &Notifier::clicked);
    }
    d->tray.show();
    d->tray.showMessage(title, text, QSystemTrayIcon::Information);
}
