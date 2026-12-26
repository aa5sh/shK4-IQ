#pragma once
#include "dsp/BandActivity.h"
#include <QDockWidget>

class QComboBox;
class QLabel;
class ActivityMap;

// When signals came up on a band over the last hours.
class ActivityPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit ActivityPanel(BandActivity *activity, QWidget *parent = nullptr);
    void refresh(qint64 vfoHz, qint64 nowMs);
    int hours() const;
    void setHours(int hours);
signals:
    void tuneRequested(qint64 hz);
    void closed();                      // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    void draw();
    BandActivity *m_activity;
    QComboBox *m_band, *m_hours;
    QLabel *m_info;
    ActivityMap *m_map;
    qint64 m_vfoHz = 0, m_nowMs = 0;
};
