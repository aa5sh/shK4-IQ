#pragma once
#include "net/SpotCenter.h"
#include <QDialog>

class QCheckBox;
class QComboBox;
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
    QWidget *buildFilter();
    QWidget *buildAlerts();
    QWidget *buildNeeded();
    void chooseLog();
    void accepted();
    void addRow(const ClusterNode &n);
    void showStatus();
    SpotCenter *m_center;
    QCheckBox *m_serve, *m_listedOnly, *m_pota, *m_psk, *m_share, *m_onSpectrum;
    QSpinBox *m_port, *m_keep;
    QLineEdit *m_ask, *m_logFile;
    QCheckBox *m_confirmed, *m_newCountries, *m_newBands, *m_newModes, *m_neededOnly;
    QComboBox *m_tell;
    QLabel *m_logStatus;
    QLineEdit *m_login;
    QTableWidget *m_nodes;
    QLabel *m_serverStatus, *m_potaStatus, *m_pskStatus, *m_shareStatus, *m_problem;
    QList<QCheckBox *> m_bands, m_modes, m_continents;      // ticked = let through
    QLineEdit *m_calls, *m_spotters, *m_onlySpotters, *m_wanted;
    QCheckBox *m_sound, *m_notify;
    QLabel *m_counts;
};
