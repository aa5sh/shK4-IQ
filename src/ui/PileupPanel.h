#pragma once
#include "cw/PileupTracker.h"
#include <QDockWidget>
#include <functional>

class QLabel;
class QPushButton;
class QTableWidget;

// Whom a station working split answers, and where to call it.
class PileupPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit PileupPanel(QWidget *parent = nullptr);
    // `hint`: what is missing before anything can be followed, or empty. `txHz`: where the
    // radio transmits in split, else 0.
    void show(const PileupTracker &t, const QString &hint, const QString &ownCall, bool canTune, qint64 txHz,
              const std::function<QString(const QString &)> &countryOf);
    using QDockWidget::show;
signals:
    void callRequested(qint64 hz);      // put the transmitter there
    void resetRequested();
    void closed();                      // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    qint64 m_hz = 0;
    QLabel *m_about, *m_advice;
    QPushButton *m_call;
    QTableWidget *m_table;
};
