#pragma once
#include <QObject>
#include <memory>

// Notifications from the system, for while the app is in the background. macOS
// shows them only for a signed app and with the user's permission, and in programs
// without a bundle all of this does nothing. Other systems use the tray, without
// the Tune button.
class Notifier : public QObject {
    Q_OBJECT
public:
    explicit Notifier(QObject *parent = nullptr);
    ~Notifier() override;
    // Lets macOS ask the user, the first time only.
    void requestPermission();
    // A later one with the same id takes the place of the earlier one.
    void show(const QString &id, const QString &title, const QString &text, qint64 hz, bool sound);

signals:
    void clicked();
    void tuneClicked(qint64 hz);        // the button in the notification

private:
    struct Private;
    std::unique_ptr<Private> d;
};
