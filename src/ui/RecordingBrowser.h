#pragma once
#include <QDialog>
#include <QJsonArray>
#include <QSet>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

class RecordingBrowser : public QDialog {
    Q_OBJECT
public:
    explicit RecordingBrowser(QWidget *parent);
    void browse(const QString &folder, const QString &playing);
    void refresh();
    void writing(const QString &path, bool active);
    void addBookmark(const QString &path, int ms, const QString &station);

signals:
    void playRequested(const QString &path, int ms);

private:
    void saveRecovered(bool playAudio = false);
    QSet<QString> m_writing;
    void scan(const QString &select);
    void filter();
    void showBookmarks();
    void openSelected(bool fromBookmark);
    void editBookmark(bool remove);
    void save(const QString &path, const QJsonArray &before, QJsonArray after);

    QString m_folder;
    int m_generation = 0;
    QLineEdit *m_search;
    QComboBox *m_kind;
    QTreeWidget *m_files, *m_marks;
    QLabel *m_location, *m_count, *m_hint;
    QPushButton *m_recover, *m_open, *m_jump, *m_rename, *m_remove;
};
