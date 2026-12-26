#pragma once
#include "log/Geo.h"
#include <QDockWidget>
#include <QHash>
#include <QTimer>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSettings;
class SpotCenter;
class WorldMap;

// Spots, and the stations that hear this one, on a map of the world with day and night.
class MapPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit MapPanel(SpotCenter *center, QWidget *parent = nullptr);
    void setVfo(qint64 hz);
    void load(QSettings &s);
    void save(QSettings &s) const;
    std::optional<GeoPoint> home() const;       // from the locator, or else about where the callsign says
signals:
    void tuneRequested(qint64 hz);
    void locatorChanged(const QString &locator);
    void closed();                              // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
    void showEvent(QShowEvent *e) override;
private:
    void refresh();
    std::optional<GeoPoint> placeOf(const QString &call);
    SpotCenter *m_center;
    QComboBox *m_band;
    QCheckBox *m_spots, *m_heard;
    QLineEdit *m_locator;
    QLabel *m_info;
    WorldMap *m_map;
    QTimer m_timer;
    QHash<QString, std::optional<GeoPoint>> m_places;
    qint64 m_vfoHz = 0;
};
