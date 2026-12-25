#pragma once
#include "dsp/ClearFrequency.h"
#include <QDockWidget>

class QLabel;
class QPushButton;
class QTableWidget;

// Where there is room to call CQ.
class ClearPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit ClearPanel(QWidget *parent = nullptr);
    // `here`: about the frequency of the VFO, or what is missing before anything can be suggested.
    void show(const QString &here, const std::vector<ClearSpot> &spots, qint64 vfoHz);
    using QDockWidget::show;
    static QString duration(int seconds);
signals:
    void tuneRequested(qint64 hz);
    void closed();                      // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    std::vector<ClearSpot> m_spots;
    QLabel *m_here, *m_best;
    QPushButton *m_tune;
    QTableWidget *m_table;
};
