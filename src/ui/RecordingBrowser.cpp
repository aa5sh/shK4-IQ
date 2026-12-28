#include "ui/RecordingBrowser.h"
#include "net/RecordingRecovery.h"
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {
enum { Path = Qt::UserRole, Marks, Problem, Interrupted };
QString sidecar(const QString &path) { return path + ".bookmarks.json"; }

QString timestamp(qint64 ms)
{
    return QStringLiteral("%1:%2:%3").arg(ms / 3600000).arg(ms / 60000 % 60, 2, 10, QChar('0'))
        .arg(ms / 1000 % 60, 2, 10, QChar('0'));
}

QJsonArray readMarks(const QString &path, QString &error)
{
    QFile file(sidecar(path));
    if (!file.exists()) return {};
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return {};
    }
    const auto doc = QJsonDocument::fromJson(file.readAll()).object();
    const auto marks = doc["bookmarks"].toArray();
    bool valid = file.error() == QFile::NoError && doc["version"].toInt() == 1 && doc["bookmarks"].isArray();
    for (const QJsonValue mark : marks)
        valid &= mark["ms"].toInt(-1) >= 0 && !mark["name"].toString().trimmed().isEmpty();
    if (valid) return marks;
    error = QObject::tr("Cannot read this bookmark file. It was left unchanged.");
    return {};
}

struct Entry {
    QFileInfo file;
    RecordingRecovery info;
    QJsonArray marks;
    QString error;
    bool iq;
};
}

RecordingBrowser::RecordingBrowser(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Recordings"));
    setObjectName("recordings");
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setStyleSheet(R"(
        QDialog#recordings { background: #101823; }
        QLabel { color: #b2c1d4; background: transparent; }
        QLabel#title { color: #f0f5fb; font-size: 21px; font-weight: bold; }
        QPushButton, QLineEdit { border: 1px solid #455973; border-radius: 5px; background: #243346; color: #f0f5fb; padding: 6px 10px; }
        QPushButton:default { background: #205561; border-color: #439a98; }
        QPushButton:hover, QPushButton:focus { background: #364b64; }
        QPushButton:pressed { background: #162133; }
        QPushButton:disabled { color: #77879b; border-color: #304156; }
        QLineEdit:focus { border-color: #81baff; }
    )");
    resize(840, 560);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(10);
    auto *folders = new QHBoxLayout;
    auto *title = new QLabel(tr("Recordings"));
    title->setObjectName("title");
    folders->addWidget(title);
    folders->addSpacing(10);
    m_location = new QLabel;
    m_location->setTextFormat(Qt::PlainText);
    m_location->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    folders->addWidget(m_location, 1);
    auto button = [this](QHBoxLayout *row, const QString &name, auto fn) {
        auto *b = new QPushButton(name);
        b->setAutoDefault(false);
        row->addWidget(b);
        connect(b, &QPushButton::clicked, this, fn);
        return b;
    };
    button(folders, tr("Change folder…"), [this] {
        const auto dir = QFileDialog::getExistingDirectory(this, tr("Browse recordings"), m_folder);
        if (!dir.isEmpty()) {
            m_folder = dir;
            m_search->clear();
            m_kind->setCurrentIndex(0);
            scan({});
        }
    });
    button(folders, tr("Refresh"), &RecordingBrowser::refresh);
    layout->addLayout(folders);
    auto *search = new QHBoxLayout;
    m_search = new QLineEdit;
    m_search->setClearButtonEnabled(true);
    m_search->setPlaceholderText(tr("Search filenames, frequencies and bookmarks"));
    m_kind = new QComboBox;
    m_kind->addItems({tr("All recordings"), tr("I/Q"), tr("WAV"), tr("Bookmarked")});
    search->addWidget(m_search, 1);
    search->addWidget(m_kind);
    layout->addLayout(search);
    auto table = [layout](const QStringList &headers, int stretch, int weight) {
        auto *tree = new QTreeWidget;
        tree->setHeaderLabels(headers);
        tree->setRootIsDecorated(false);
        tree->setUniformRowHeights(true);
        tree->setMinimumHeight(90);
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(stretch, QHeaderView::Stretch);
        tree->setStyleSheet("QTreeWidget {background:#101923; color:#e4edf5; border:1px solid #334356; border-radius:5px}"
                            "QTreeWidget::item {padding:5px 8px} QTreeWidget::item:selected {background:#205561; color:white}"
                            "QHeaderView::section {background:#213043; color:#b8cadb; border:none; padding:6px 8px}");
        layout->addWidget(tree, weight);
        return tree;
    };
    m_files = table({tr("Recording"), tr("Type"), tr("Duration"), tr("Size"), tr("Marks")}, 0, 3);
    auto *actions = new QHBoxLayout;
    m_count = new QLabel;
    actions->addWidget(m_count, 1);
    m_recover = button(actions, tr("Save recovered copy…"), [this] { saveRecovered(); });
    button(actions, tr("Open file…"), [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Play a recording"), m_folder, tr("I/Q recordings (*.k4iq)"));
        if (!path.isEmpty()) emit playRequested(path, 0);
    });
    m_open = button(actions, tr("Play recording"), [this] { openSelected(false); });
    m_open->setDefault(true);
    layout->addLayout(actions);
    layout->addWidget(new QLabel(tr("<b>Bookmarks</b>")));
    m_marks = table({tr("Time"), tr("Name"), tr("Station")}, 1, 2);
    auto *edit = new QHBoxLayout;
    m_hint = new QLabel;
    m_hint->setWordWrap(true);
    edit->addWidget(m_hint, 1);
    m_rename = button(edit, tr("Rename…"), [this] { editBookmark(false); });
    m_remove = button(edit, tr("Remove"), [this] { editBookmark(true); });
    m_jump = button(edit, tr("Play from here"), [this] { openSelected(true); });
    layout->addLayout(edit);
    connect(m_search, &QLineEdit::textChanged, this, &RecordingBrowser::filter);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &RecordingBrowser::filter);
    connect(m_files, &QTreeWidget::currentItemChanged, this, &RecordingBrowser::showBookmarks);
    connect(m_files, &QTreeWidget::itemActivated, this, [this] { openSelected(false); });
    connect(m_marks, &QTreeWidget::itemActivated, this, [this] { openSelected(true); });
    showBookmarks();
}

void RecordingBrowser::browse(const QString &folder, const QString &playing)
{
    m_folder = playing.isEmpty() ? folder : QFileInfo(playing).absolutePath();
    m_search->clear();
    m_kind->setCurrentIndex(0);
    scan(playing);
    show();
    raise();
    activateWindow();
    m_search->setFocus();
}

void RecordingBrowser::writing(const QString &path, bool active)
{
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (active) m_writing.insert(absolute);
    else m_writing.remove(absolute);
    refresh();
}

void RecordingBrowser::saveRecovered(bool playAudio)
{
    auto *item = m_files->currentItem();
    if (!m_recover->isEnabled() || !item || !item->data(0, Interrupted).toBool()) return;
    const auto source = item->data(0, Path).toString();
    const QFileInfo file(source);
    const auto suggestion = file.dir().filePath(file.completeBaseName() + tr(" recovered.") + file.suffix());
    QString target = suggestion;
    if (!playAudio || QFileInfo::exists(target))
        target = QFileDialog::getSaveFileName(this, tr("Save recovered copy"), suggestion,
                                               tr("Recording (*.%1)").arg(file.suffix()), nullptr,
                                               QFileDialog::DontConfirmOverwrite);
    if (target.isEmpty()) return;
    if (!target.endsWith("." + file.suffix(), Qt::CaseInsensitive)) target += "." + file.suffix();
    m_recover->setEnabled(false);
    m_recover->setText(tr("Recovering…"));
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, target, playAudio] {
        watcher->deleteLater();
        m_recover->setEnabled(true);
        m_recover->setText(tr("Save recovered copy…"));
        const auto error = watcher->result();
        if (!error.isEmpty()) QMessageBox::warning(this, tr("Recording recovery"), error);
        else {
            if (isVisible() && QFileInfo(target).absolutePath() == QDir(m_folder).absolutePath()) {
                m_search->clear();
                scan(target);
            }
            if (playAudio && !QDesktopServices::openUrl(QUrl::fromLocalFile(target)))
                QMessageBox::warning(this, tr("Recordings"), tr("Could not open the default audio player."));
        }
    });
    watcher->setFuture(QtConcurrent::run([source, target] { return RecordingRecovery::saveCopy(source, target); }));
}

void RecordingBrowser::refresh()
{
    if (!isVisible()) return;
    auto *item = m_files->currentItem();
    scan(item ? item->data(0, Path).toString() : QString());
}

void RecordingBrowser::scan(const QString &select)
{
    m_location->setText(QDir::toNativeSeparators(m_folder));
    m_location->setToolTip(m_location->text());
    m_files->clear();
    m_count->setText(tr("Loading recordings…"));
    auto *watcher = new QFutureWatcher<QList<Entry>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation = ++m_generation, select] {
        watcher->deleteLater();
        if (generation != m_generation) return;
        for (const auto &e : watcher->result()) {
            QString length = e.info.seconds > 0 ? timestamp(qRound64(e.info.seconds * 1000)) : QStringLiteral("—");
            if (e.info.interrupted) length += e.iq ? tr(" · Recovered") : tr(" · Interrupted");
            auto *item = new QTreeWidgetItem(m_files, {e.file.fileName(), e.iq ? "I/Q" : "WAV", length,
                QLocale().formattedDataSize(e.file.size(), 1, QLocale::DataSizeSIFormat),
                e.error.isEmpty() ? QString::number(e.marks.size()) : "!"});
            item->setToolTip(0, e.file.absoluteFilePath());
            item->setData(0, Path, e.file.absoluteFilePath());
            item->setData(0, Marks, e.marks);
            item->setData(0, Problem, e.error);
            item->setData(0, Interrupted, e.info.interrupted);
            item->setForeground(1, e.iq ? QColor("#54e2c8") : QColor("#ffba60"));
            if (e.file.absoluteFilePath() == select) m_files->setCurrentItem(item);
        }
        filter();
        if (m_files->currentItem()) m_files->scrollToItem(m_files->currentItem());
    });
    watcher->setFuture(QtConcurrent::run([folder = m_folder, writing = m_writing] {
        QList<Entry> entries;
        const auto files = QDir(folder).entryInfoList({"*.k4iq", "*.wav"}, QDir::Files, QDir::Time);
        for (const auto &file : files) {
            const QString path = file.absoluteFilePath();
            const bool iq = file.suffix().compare("k4iq", Qt::CaseInsensitive) == 0;
            if (writing.contains(path)) continue;
            Entry e{file, RecordingRecovery::inspect(path), {}, {}, iq};
            if (iq) e.marks = readMarks(path, e.error);
            entries.append(e);
        }
        return entries;
    }));
}

void RecordingBrowser::filter()
{
    const auto query = m_search->text().trimmed();
    const int kind = m_kind->currentIndex();
    int count = 0;
    QTreeWidgetItem *first = nullptr;
    for (int i = 0; i < m_files->topLevelItemCount(); ++i) {
        auto *item = m_files->topLevelItem(i);
        const auto marks = item->data(0, Marks).toJsonArray();
        bool match = item->text(0).contains(query, Qt::CaseInsensitive);
        for (const QJsonValue mark : marks)
            match |= mark["name"].toString().contains(query, Qt::CaseInsensitive)
                  || mark["station"].toString().contains(query, Qt::CaseInsensitive);
        const bool iq = item->text(1) == "I/Q";
        const bool visible = match && (!kind || (kind == 1 && iq) || (kind == 2 && !iq) || (kind == 3 && !marks.isEmpty()));
        item->setHidden(!visible);
        if (visible) {
            if (!first) first = item;
            ++count;
        }
    }
    if (!m_files->currentItem() || m_files->currentItem()->isHidden()) m_files->setCurrentItem(first);
    m_count->setText(count ? tr("%1 of %2 recordings").arg(count).arg(m_files->topLevelItemCount())
                          : m_files->topLevelItemCount() ? tr("No matches") : tr("No recordings in this folder"));
}

void RecordingBrowser::showBookmarks()
{
    m_marks->clear();
    auto *file = m_files->currentItem();
    const bool iq = file && file->text(1) == "I/Q";
    m_recover->setVisible(file && file->data(0, Interrupted).toBool());
    m_open->setEnabled(file);
    const bool damagedAudio = file && !iq && file->data(0, Interrupted).toBool();
    m_open->setText(damagedAudio ? tr("Recover and play") : file && !iq ? tr("Open in system player") : tr("Play recording"));
    if (iq) {
        const auto marks = file->data(0, Marks).toJsonArray();
        for (const QJsonValue mark : marks) {
            const int ms = mark["ms"].toInt();
            new QTreeWidgetItem(m_marks, {timestamp(ms) + QStringLiteral(".%1").arg(ms % 1000 / 100),
                                        mark["name"].toString(), mark["station"].toString()});
        }
    }
    const bool any = m_marks->topLevelItemCount() > 0;
    if (any) m_marks->setCurrentItem(m_marks->topLevelItem(0));
    for (auto *b : {m_rename, m_remove, m_jump}) b->setEnabled(any);
    QString hint = file ? file->data(0, Problem).toString() : QString();
    if (damagedAudio) hint = tr("Recover and play saves a new WAV beside the original.");
    if (file && hint.isEmpty() && !any) hint = iq ? tr("Use Bookmark during I/Q playback to mark a moment.")
                                                 : tr("Bookmarks are available for I/Q recordings.");
    m_hint->setText(hint);
}

void RecordingBrowser::openSelected(bool fromBookmark)
{
    auto *file = m_files->currentItem();
    if (!file || file->isHidden()) return;
    const auto path = file->data(0, Path).toString();
    if (file->text(1) == "WAV") {
        if (file->data(0, Interrupted).toBool()) return saveRecovered(true);
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            QMessageBox::warning(this, tr("Recordings"), tr("Could not open the default audio player."));
        return;
    }
    const int index = m_marks->indexOfTopLevelItem(m_marks->currentItem());
    if (fromBookmark && index < 0) return;
    emit playRequested(path, fromBookmark ? file->data(0, Marks).toJsonArray().at(index)["ms"].toInt() : 0);
}

void RecordingBrowser::addBookmark(const QString &path, int ms, const QString &station)
{
    QString error;
    const auto before = readMarks(path, error);
    if (!error.isEmpty()) {
        QMessageBox::warning(parentWidget(), tr("Bookmark"), error);
        return;
    }
    const auto name = QInputDialog::getText(parentWidget(), tr("Add bookmark"), tr("Name at %1").arg(timestamp(ms)),
                                            QLineEdit::Normal, station).trimmed();
    if (name.isEmpty()) return;
    auto after = before;
    int i = 0;
    while (i < after.size() && after.at(i)["ms"].toInt() <= ms) ++i;
    after.insert(i, QJsonObject{{"name", name}, {"ms", ms}, {"station", station}});
    save(path, before, after);
}

void RecordingBrowser::editBookmark(bool remove)
{
    auto *file = m_files->currentItem();
    const int i = m_marks->indexOfTopLevelItem(m_marks->currentItem());
    if (!file || i < 0) return;
    const auto path = file->data(0, Path).toString();
    const auto before = file->data(0, Marks).toJsonArray();
    auto after = before;
    auto mark = before.at(i).toObject();
    const auto old = mark["name"].toString();
    if (remove) {
        if (QMessageBox::question(this, tr("Remove bookmark"), tr("Remove “%1”?").arg(old),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        after.removeAt(i);
    } else {
        const auto name = QInputDialog::getText(this, tr("Rename bookmark"), tr("Name"), QLineEdit::Normal, old).trimmed();
        if (name.isEmpty() || name == old) return;
        mark["name"] = name;
        after.replace(i, mark);
    }
    save(path, before, after);
}

void RecordingBrowser::save(const QString &path, const QJsonArray &before, QJsonArray after)
{
    QWidget *owner = isVisible() ? this : parentWidget();
    QString error;
    if (!QFileInfo(path).isFile() || readMarks(path, error) != before || !error.isEmpty()) {
        QMessageBox::warning(owner, tr("Bookmarks"), tr("The recording or bookmarks changed. Please try again."));
        refresh();
        return;
    }
    QSaveFile file(sidecar(path));
    const auto bytes = QJsonDocument(QJsonObject{{"version", 1}, {"bookmarks", after}}).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        QMessageBox::warning(owner, tr("Cannot save bookmarks"), file.errorString());
        return;
    }
    if (isVisible()) scan(path);
}
