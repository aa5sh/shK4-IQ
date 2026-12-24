#pragma once
#include "net/SpotCenter.h"
#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QSettings;
class QSpinBox;
class QTableWidget;

// Where spots come from and where they go. Changes take effect with Save and connect.
class SpotDialog : public QDialog {
    Q_OBJECT
public:
    explicit SpotDialog(SpotCenter *center, QWidget *parent = nullptr);
    static SpotSettings load(const QSettings &s);
    static void save(QSettings &s, const SpotSettings &v);
    void fill(const SpotSettings &v);
signals:
    void saved();
private:
    void accepted();
    void addRow(const ClusterNode &n);
    void showStatus();
    SpotCenter *m_center;
    QCheckBox *m_serve, *m_listedOnly, *m_pota, *m_onSpectrum;
    QSpinBox *m_port;
    QLineEdit *m_login;
    QTableWidget *m_nodes;
    QLabel *m_serverStatus, *m_potaStatus, *m_problem;
};
