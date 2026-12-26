#pragma once
#include "cw/BeaconMonitor.h"
#include <QDockWidget>
#include <QList>
#include <array>

class QCheckBox;
class QLabel;
class QTableWidget;

// Which of the NCDXF beacons are heard, on each band.
class BeaconPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit BeaconPanel(QWidget *parent = nullptr);
    void add(const BeaconReport &r);
    // `listening`: the beacon bands in the spans now, as numbers in beacons::kHz.
    void refresh(const QList<int> &listening, qint64 nowMs);
    void setStepping(bool on);
signals:
    void stepRequested(bool on);
    void tuneRequested(qint64 hz);
    void closed();                      // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    struct Cell { BeaconReport last, heard; };          // utcMs 0: none yet
    std::array<std::array<Cell, beacons::kBands>, beacons::kCount> m_cells;
    QLabel *m_now, *m_summary;
    QCheckBox *m_step;
    QTableWidget *m_table;
};
