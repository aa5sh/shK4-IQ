#pragma once
#include <QDockWidget>
#include <QList>
#include <optional>

class QLabel;
class QPushButton;
class QSettings;
class QTableWidget;

struct Memory {
    qint64 hz = 0;
    int mode = 0, widthHz = 0, pitchHz = 0;     // as in VfoState; 0 = not known
    QString name;
    bool operator==(const Memory &) const = default;
};

// Frequencies to come back to, with their mode and filter. In order of frequency.
class MemoryPanel : public QDockWidget {
    Q_OBJECT
public:
    explicit MemoryPanel(QWidget *parent = nullptr);
    const QList<Memory> &memories() const { return m_list; }
    // One already there in the same mode gets the new filter and keeps its name. False if it was there.
    bool store(const Memory &m, bool nameIt);
    void load(QSettings &s);
    void save(QSettings &s) const;
signals:
    void storeRequested();
    void recalled(const Memory &m);
    void changed();
    void closed();                      // by the user
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    void fill(int row);                 // and selects that one
    void remove();
    void undo();
    int insert(const Memory &m);
    QList<Memory> m_list;
    std::optional<Memory> m_removed;
    QTableWidget *m_table;
    QLabel *m_empty;
    QPushButton *m_tune, *m_rename, *m_remove, *m_undo;
};
