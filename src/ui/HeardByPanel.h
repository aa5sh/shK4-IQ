#pragma once
#include <QDockWidget>
#include <QTimer>

class QComboBox;
class QLabel;
class QTableWidget;
class SpotCenter;

// The stations that reported hearing this one, and the best report from each continent.
class HeardByPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit HeardByPanel(SpotCenter *center, QWidget *parent = nullptr);
    void refresh();
signals:
    void closed();              // by the user
    void aged();                // every few seconds: reports may have run out
protected:
    void closeEvent(QCloseEvent *e) override;
    void showEvent(QShowEvent *e) override;
private:
    QString hint() const;
    SpotCenter *m_center;
    QComboBox *m_band;
    QLabel *m_best;
    QTableWidget *m_table;
    QTimer m_timer;
};
