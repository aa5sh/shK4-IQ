#pragma once
#include "net/ConnectionHistory.h"
#include <QWidget>
#include <optional>

class QLabel;
class QTreeWidget;
class QButtonGroup;

// Ping, lost frames, audio underruns and processing time over one time axis, with what the connection did.
class HistoryGraph : public QWidget {
    Q_OBJECT
public:
    explicit HistoryGraph(const ConnectionHistory &history, QWidget *parent = nullptr);
    void setMinutes(int minutes);
    void refresh(qint64 nowMs);
    qint64 fromMs() const { return m_from; }
    qint64 toMs() const { return m_from + m_step * qint64(m_steps.size()); }
    QSize sizeHint() const override { return {660, 330}; }
    QSize minimumSizeHint() const override { return {420, 270}; }
protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *) override;
private:
    QRectF plot() const;
    const ConnectionHistory &m_history;
    qint64 m_from = 0, m_step = 2000;
    int m_minutes = 5;
    std::vector<ConnectionHistory::Summary> m_steps;
    std::vector<ConnectionHistory::Event> m_events;
    std::optional<double> m_pointed;    // 0 to 1 along the time axis
};

class HistoryView : public QWidget {
    Q_OBJECT
public:
    explicit HistoryView(const ConnectionHistory &history, QWidget *parent = nullptr);
    void setMinutes(int minutes);
    int minutes() const { return m_minutes; }
    void refresh();
    QString report() const;             // the figures above the graph, as text
    QByteArray csv() const;             // of the time shown
signals:
    void minutesChanged(int minutes);
private:
    const ConnectionHistory &m_history;
    int m_minutes = 5;
    QButtonGroup *m_ranges;
    HistoryGraph *m_graph;
    QList<std::pair<QString, QLabel *>> m_figures;
    QTreeWidget *m_events;
    qint64 m_newestEvent = -1, m_oldestEvent = -1;
};
