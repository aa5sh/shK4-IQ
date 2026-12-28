#include "ui/MainWindow.h"
#include "net/ReleaseInfo.h"
#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QMenuBar>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QTimer>

void MainWindow::buildUpdates()
{
    auto *help = menuBar()->addMenu(tr("Help"));
    auto *manual = help->addAction(tr("Check for Updates…"));
    auto *automatic = help->addAction(tr("Check for Updates Automatically"));
    automatic->setCheckable(true);
    automatic->setChecked(m_settings->value("automaticUpdates", false).toBool());

    auto check = [this, manual, automatic](bool userRequested) {
        if (!manual->isEnabled()) return;
        const auto now = QDateTime::currentSecsSinceEpoch();
        if (!userRequested && (!automatic->isChecked() ||
            !ReleaseInfo::due(m_settings->value("lastUpdateCheck").toLongLong(), now))) return;

        const auto installed = QVersionNumber::fromString(qApp->applicationVersion());
        if (installed.isNull()) {
            if (userRequested) QMessageBox::information(this, tr("Updates"), tr("This build has no version number."));
            return;
        }
        manual->setEnabled(false);
        m_settings->setValue("lastUpdateCheck", now);
        auto *network = new QNetworkAccessManager(this);
        QNetworkRequest request(QUrl("https://api.github.com/repos/aa5sh/shK4-IQ/releases/latest"));
        request.setRawHeader("User-Agent", "shK4-IQ");
        request.setTransferTimeout(15000);
        auto *reply = network->get(request);
        connect(reply, &QNetworkReply::finished, this, [this, network, manual, automatic, reply, installed, userRequested] {
            network->deleteLater();
            manual->setEnabled(true);
            if (!userRequested && !automatic->isChecked()) return;
            const auto latest = reply->error() == QNetworkReply::NoError ?
                ReleaseInfo::stableVersion(reply->readAll()) : QVersionNumber();
            if (latest.isNull()) {
                if (userRequested) QMessageBox::warning(this, tr("Updates"), tr("Could not check GitHub for a stable release. Please try again later."));
                return;
            }
            if (latest <= installed) {
                if (userRequested) QMessageBox::information(this, tr("Updates"), tr("shK4-IQ %1 is up to date.").arg(installed.toString()));
                return;
            }
            if (!userRequested && m_settings->value("updateNotified").toString() == latest.toString()) return;
            m_settings->setValue("updateNotified", latest.toString());
            auto *box = new QMessageBox(QMessageBox::Information, tr("Update available"),
                tr("shK4-IQ %1 is available. You’re running %2.").arg(latest.toString(), installed.toString()),
                QMessageBox::Close, this);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->setWindowModality(Qt::NonModal);
            auto *view = box->addButton(tr("View release"), QMessageBox::ActionRole);
            connect(view, &QPushButton::clicked, this, [this, latest] {
                const QUrl url("https://github.com/aa5sh/shK4-IQ/releases/tag/v" + latest.toString());
                if (!QDesktopServices::openUrl(url))
                    QMessageBox::warning(this, tr("Updates"), tr("Could not open %1").arg(url.toString()));
            });
            box->show();
        });
    };
    connect(manual, &QAction::triggered, this, [check] { check(true); });
    connect(automatic, &QAction::toggled, this, [this, check](bool enabled) {
        m_settings->setValue("automaticUpdates", enabled);
        if (enabled) check(false);
    });
    auto *timer = new QTimer(this);
    timer->setInterval(60 * 60 * 1000);
    connect(timer, &QTimer::timeout, this, [check] { check(false); });
    connect(automatic, &QAction::toggled, timer, [timer](bool on) {
        if (on) timer->start();
        else timer->stop();
    });
    if (automatic->isChecked()) {
        timer->start();
        QTimer::singleShot(5000, this, [check] { check(false); });
    }
}
