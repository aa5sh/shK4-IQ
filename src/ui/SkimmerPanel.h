#pragma once
#include "cw/CwModel.h"
#include "cw/CwSkimmer.h"
#include "cw/DigitalSkimmer.h"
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

// The skimmers' list and controls. They run while switched on, with the list showing or not.
class SkimmerPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit SkimmerPanel(QWidget *parent = nullptr);
    ~SkimmerPanel() override;
    CwSkimmer *skimmer() const { return m_skimmer; }    // both live on a thread of their own
    DigitalSkimmer *digital() const { return m_digital; }
    void load(const QSettings &s);
    void save(QSettings &s) const;
    void setOn(bool on);
    bool isOn() const { return m_on; }
    SuperCheckPartial &callsigns() { return m_calls; }
    // What a call would add to the log, in short; empty for nothing.
    void setNeed(std::function<QString(const SkimmerSpot &)> need) { m_need = std::move(need); }
    void showNeeds(bool on);
    static QColor color(const SkimmerSpot &s);       // cyan: in Super Check Partial or checked by FT8; amber: only looks like a call
signals:
    void spotsChanged(const QList<SkimmerSpot> &spots);
    void listenRequested(const SkimmerSpot &spot);      // click
    void tuneRequested(const SkimmerSpot &spot);        // double-click
    void closed();                                      // by the user; the skimmers go on
protected:
    void closeEvent(QCloseEvent *e) override;
    void showEvent(QShowEvent *e) override;
private:
    void apply();
    void refresh();
    void showStatus();
    QThread m_thread;
    CwSkimmer *m_skimmer;
    DigitalSkimmer *m_digital;
    QList<SkimmerSpot> m_heard[2], m_listed;    // by each skimmer; in the table
    QString m_state[2], m_problem;
    CwModel m_model;
    SuperCheckPartial m_calls;
    QString m_modelPath;
    bool m_on = false;
    std::function<QString(const SkimmerSpot &)> m_need;
    QComboBox *m_decoder;
    QSpinBox *m_limit;
    QCheckBox *m_cw, *m_rtty, *m_ft8, *m_psk, *m_segments, *m_cqOnly;
    QLabel *m_status;
    QTableWidget *m_table;
};
