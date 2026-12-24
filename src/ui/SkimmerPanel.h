#pragma once
#include "cw/CwModel.h"
#include "cw/CwSkimmer.h"
#include "cw/SuperCheckPartial.h"
#include <QDockWidget>
#include <QThread>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QSettings;
class QSpinBox;
class QTableWidget;

// The CW skimmer's list and controls. The skimmer runs while the panel is open.
class SkimmerPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit SkimmerPanel(QWidget *parent = nullptr);
    ~SkimmerPanel() override;
    CwSkimmer *skimmer() const { return m_skimmer; }    // lives on its own thread
    void load(const QSettings &s);
    void save(QSettings &s) const;
    void setOn(bool on);
    // What a call would add to the log, in short; empty for nothing.
    void setNeed(std::function<QString(const CwSpot &)> need) { m_need = std::move(need); }
    void showNeeds(bool on);
    static QColor color(const CwSpot &s);       // cyan: in Super Check Partial; amber: only looks like a call
signals:
    void spotsChanged(const QList<CwSpot> &spots);
    void listenRequested(qint64 hz);    // click
    void tuneRequested(qint64 hz);      // double-click
private:
    void apply();
    void show(QList<CwSpot> spots);
    QThread m_thread;
    CwSkimmer *m_skimmer;
    CwModel m_model;
    SuperCheckPartial m_calls;
    QString m_modelPath;
    bool m_on = false;
    std::function<QString(const CwSpot &)> m_need;
    QComboBox *m_decoder;
    QSpinBox *m_limit;
    QCheckBox *m_segments;
    QLabel *m_status;
    QTableWidget *m_table;
};
