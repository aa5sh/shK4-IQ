#include "ui/SpotDialog.h"
#include "net/Bands.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>

namespace {
enum Column { Name, Address, Login, Status, Columns };
}

SpotDialog::SpotDialog(SpotCenter *center, QWidget *parent) : QDialog(parent), m_center(center)
{
    setWindowTitle(tr("Spots"));
    resize(760, 540);
    auto *all = new QVBoxLayout(this);
    auto *tabs = new QTabWidget;
    all->addWidget(tabs, 1);
    auto *sources = new QWidget;
    auto *column = new QVBoxLayout(sources);
    tabs->addTab(sources, tr("Sources"));
    tabs->addTab(buildFilter(), tr("Filter"));
    tabs->addTab(buildNeeded(), tr("Needed"));
    tabs->addTab(buildAlerts(), tr("Alerts"));

    auto *out = new QGroupBox(tr("To your logger"));
    m_serve = new QCheckBox(tr("Act as a DX cluster for a logger on this computer"));
    m_port = new QSpinBox;
    m_port->setRange(1024, 65535);
    m_serverStatus = new QLabel;
    m_listedOnly = new QCheckBox(tr("From the CW and RTTY skimmer, send only cyan calls (in Super Check Partial)"));
    m_listedOnly->setToolTip(tr("Keeps out most wrong copies. Turn it off to send every station calling CQ.\n"
                                "Stations that are not calling CQ are never sent."));
    auto *hint = new QLabel(tr("In QLog, connect the DX Cluster window to localhost and this port."));
    auto *row = new QHBoxLayout;
    row->addWidget(m_serve);
    row->addWidget(new QLabel(tr("Port")));
    row->addWidget(m_port);
    row->addStretch();
    row->addWidget(m_serverStatus);
    auto *o = new QVBoxLayout(out);
    o->addLayout(row);
    o->addWidget(m_listedOnly);
    o->addWidget(hint);
    column->addWidget(out);

    auto *in = new QGroupBox(tr("From clusters"));
    m_login = new QLineEdit;
    m_login->setPlaceholderText(tr("Your callsign"));
    m_login->setMaximumWidth(140);
    m_nodes = new QTableWidget(0, Columns);
    m_nodes->setHorizontalHeaderLabels({tr("Cluster"), tr("Host:port"), tr("Login"), tr("Status")});
    m_nodes->setToolTip(tr("Tick a cluster to use it; double-click to edit. An empty login uses your callsign.\n"
                           "If another program is logged in to the same cluster, give this one a different login, such as CALL-2.\n"
                           "Commands and spots you send from the logger go to the first connected cluster, not to the Reverse Beacon Network."));
    m_nodes->verticalHeader()->hide();
    m_nodes->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_nodes->setSelectionMode(QAbstractItemView::SingleSelection);
    m_nodes->horizontalHeader()->setStretchLastSection(true);
    m_nodes->setColumnWidth(Name, 160);
    m_nodes->setColumnWidth(Address, 220);
    m_nodes->setColumnWidth(Login, 90);
    auto *add = new QPushButton(tr("Add"));
    auto *remove = new QPushButton(tr("Remove"));
    m_pota = new QCheckBox(tr("Parks on the Air activators (pota.app)"));
    m_potaStatus = new QLabel;
    m_psk = new QCheckBox(tr("Who hears me, from PSK Reporter: FT8, FT4, PSK31 and more"));
    m_psk->setToolTip(tr("Asks pskreporter.info for reports of your callsign every 5 minutes, for the map and Heard by"));
    m_pskStatus = new QLabel;
    m_share = new QCheckBox(tr("Publish what my skimmer hears on PSK Reporter"));
    m_share->setToolTip(tr("Sends the stations the skimmer hears to pskreporter.info, where anyone can see them\n"
                           "with your callsign and the locator you entered on the Map. Nothing is sent from recordings."));
    m_shareStatus = new QLabel;
    m_onSpectrum = new QCheckBox(tr("Show these spots on the spectrum too"));
    m_ask = new QLineEdit;
    m_ask->setPlaceholderText(tr("nothing"));
    m_ask->setMaximumWidth(140);
    m_ask->setToolTip(tr("Sent to each cluster after logging in, for the spots from before. Try sh/dx/100 or sh/dx 100.\n"
                         "Those are for the spectrum and the alerts; they are not passed on to the logger."));
    m_keep = new QSpinBox;
    m_keep->setRange(5, 180);
    m_keep->setSuffix(tr(" minutes"));
    m_keep->setToolTip(tr("Counted from when a station was last spotted"));
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Log in as")));
    top->addWidget(m_login);
    top->addStretch();
    top->addWidget(add);
    top->addWidget(remove);
    auto *pota = new QHBoxLayout;
    pota->addWidget(m_pota);
    pota->addStretch();
    pota->addWidget(m_potaStatus);
    auto *i = new QVBoxLayout(in);
    i->addLayout(top);
    i->addWidget(m_nodes, 1);
    i->addLayout(pota);
    for (const auto &[box, status] : {std::pair(m_psk, m_pskStatus), std::pair(m_share, m_shareStatus)}) {
        auto *line = new QHBoxLayout;
        line->addWidget(box);
        line->addStretch();
        line->addWidget(status);
        i->addLayout(line);
    }
    i->addWidget(m_onSpectrum);
    auto *times = new QHBoxLayout;
    times->addWidget(new QLabel(tr("On connecting, ask for")));
    times->addWidget(m_ask);
    times->addStretch();
    times->addWidget(new QLabel(tr("Drop spots after")));
    times->addWidget(m_keep);
    i->addLayout(times);
    column->addWidget(in, 1);

    m_problem = new QLabel;
    auto *close = new QPushButton(tr("Close"));
    auto *apply = new QPushButton(tr("Save and connect"));
    apply->setDefault(true);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_problem, 1);
    bottom->addWidget(close);
    bottom->addWidget(apply);
    all->addLayout(bottom);

    connect(add, &QPushButton::clicked, this, [this] {
        addRow({true, tr("New cluster"), "host:7300", {}});
        m_nodes->setCurrentCell(m_nodes->rowCount() - 1, Address);
        m_nodes->editItem(m_nodes->currentItem());
    });
    connect(remove, &QPushButton::clicked, this, [this] { m_nodes->removeRow(m_nodes->currentRow()); });
    connect(close, &QPushButton::clicked, this, &QWidget::hide);
    connect(apply, &QPushButton::clicked, this, &SpotDialog::accepted);
    connect(center, &SpotCenter::statusChanged, this, &SpotDialog::showStatus);
}

QWidget *SpotDialog::buildFilter()
{
    auto *w = new QWidget;
    auto *form = new QFormLayout(w);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(12);
    const auto boxes = [&](const QString &label, const QStringList &names, QList<QCheckBox *> &into) {
        auto *row = new QHBoxLayout;
        for (const QString &n : names) row->addWidget(into.emplaceBack(new QCheckBox(n)));
        row->addStretch();
        form->addRow(label, row);
    };
    QStringList bands;
    for (const Band &b : kBands) bands += b.name;
    boxes(tr("Bands"), bands + QStringList{tr("Other")}, m_bands);
    boxes(tr("Modes"), {tr("CW"), tr("Digital"), tr("Voice")}, m_modes);
    boxes(tr("Spotted from"), {tr("N America"), tr("S America"), tr("Europe"), tr("Africa"), tr("Asia"), tr("Oceania")}, m_continents);
    const auto list = [&](const QString &label, const QString &example, const QString &tip) {
        auto *e = new QLineEdit;
        e->setPlaceholderText(example);
        e->setToolTip(tip);
        e->setClearButtonEnabled(true);
        form->addRow(label, e);
        return e;
    };
    m_calls = list(tr("Leave out calls"), tr("such as W1AW, K2D, DL*"), tr("Stations you do not want to see, heard by anyone"));
    m_spotters = list(tr("Leave out spotters"), tr("such as DL8LAS, UA*"), tr("Whatever these stations or skimmers report"));
    m_onlySpotters = list(tr("Only from spotters"), tr("everyone, or such as W5*, K5*, N5*"),
                          tr("Leave empty for everyone. To see what can be heard near you, enter the prefixes of your area."));
    auto *hint = new QLabel(tr("* stands for any characters and ? for one. Separate entries with commas or spaces. A callsign also covers\n"
                               "its portable forms: W1AW matches W1AW/4 and W1AW/KH6. The filter applies to your logger, the spectrum\n"
                               "and the alerts. The spotter's location does not matter for park activators."));
    form->addRow(hint);
    form->addRow(m_counts = new QLabel);
    return w;
}

QWidget *SpotDialog::buildNeeded()
{
    auto *w = new QWidget;
    auto *form = new QFormLayout(w);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(12);
    m_logFile = new QLineEdit;
    m_logFile->setPlaceholderText(tr("QLog's qlog.db, or an exported .adi or .adx file"));
    m_logFile->setClearButtonEnabled(true);
    auto *browse = new QPushButton(tr("Choose…"));
    auto *row = new QHBoxLayout;
    row->addWidget(m_logFile, 1);
    row->addWidget(browse);
    form->addRow(tr("Your log"), row);
    form->addRow(QString(), m_logStatus = new QLabel);
    m_logStatus->setWordWrap(true);
    auto *marks = new QHBoxLayout;
    marks->addWidget(m_newCountries = new QCheckBox(tr("New countries")));
    marks->addWidget(m_newBands = new QCheckBox(tr("New bands")));
    marks->addWidget(m_newModes = new QCheckBox(tr("New modes")));
    marks->addStretch();
    form->addRow(tr("Mark"), marks);
    m_confirmed = new QCheckBox(tr("Count only contacts confirmed by QSL card or LoTW"));
    form->addRow(QString(), m_confirmed);
    m_neededOnly = new QCheckBox(tr("On the spectrum, show only the cluster and park spots that are needed or on your alert list"));
    form->addRow(QString(), m_neededOnly);
    m_tell = new QComboBox;
    m_tell->addItem(tr("Nothing"), SpotSettings::Nothing);
    m_tell->addItem(tr("New countries"), SpotSettings::Countries);
    m_tell->addItem(tr("Everything marked"), SpotSettings::Everything);
    auto *tell = new QHBoxLayout;
    tell->addWidget(m_tell);
    tell->addStretch();
    form->addRow(tr("Alert me to"), tell);
    form->addRow(new QLabel(tr("Needed spots are pink on the spectrum, with what is new: the country, the band for that country, or CW, voice\n"
                               "or digital for that country. The skimmer's list has a column for it. The log is only read, never changed, and\n"
                               "read again when it changes. For your skimmer's own calls, alerts need a call in Super Check Partial.")));
    connect(browse, &QPushButton::clicked, this, &SpotDialog::chooseLog);
    return w;
}

void SpotDialog::chooseLog()
{
    const QString now = m_logFile->text().trimmed();
    const QString path = QFileDialog::getOpenFileName(this, tr("Your log"), now.isEmpty() ? LogBook::suggestedFolder() : now,
                                                      tr("Logs (qlog.db *.adi *.adif *.adx);;All files (*)"));
    if (!path.isEmpty()) m_logFile->setText(QDir::toNativeSeparators(path));
}

QWidget *SpotDialog::buildAlerts()
{
    auto *w = new QWidget;
    auto *form = new QFormLayout(w);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(12);
    m_wanted = new QLineEdit;
    m_wanted->setPlaceholderText(tr("such as 3Y0J, VP8*, US-0346"));
    m_wanted->setClearButtonEnabled(true);
    m_sound = new QCheckBox(tr("Play the system alert sound"));
    form->addRow(tr("Tell me about"), m_wanted);
    m_notify = new QCheckBox(tr("Show a notification while the app is in the background"));
    form->addRow(QString(), m_sound);
    form->addRow(QString(), m_notify);
    form->addRow(new QLabel(tr("Callsigns, prefixes and parks, with * and ? as in the filter. When one is spotted, or heard by your skimmer,\n"
                               "a banner in the main window offers to tune there. Each station is announced once per band every half hour.\n"
                               "Your own callsign works too, and tells you who hears you.\n\n"
                               "What the filter leaves out is not announced.")));
    return w;
}

void SpotDialog::addRow(const ClusterNode &n)
{
    const int r = m_nodes->rowCount();
    m_nodes->insertRow(r);
    const QString text[Columns] = {n.name, n.address, n.login, {}};
    for (int c = 0; c < Columns; ++c) {
        auto *i = new QTableWidgetItem(text[c]);
        if (c == Name) i->setCheckState(n.on ? Qt::Checked : Qt::Unchecked);
        if (c == Status) i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_nodes->setItem(r, c, i);
    }
}

void SpotDialog::fill(const SpotSettings &v)
{
    m_serve->setChecked(v.serve);
    m_port->setValue(v.port);
    m_listedOnly->setChecked(v.listedOnly);
    m_login->setText(v.login);
    m_pota->setChecked(v.pota);
    m_psk->setChecked(v.pskReporter);
    m_share->setChecked(v.shareHeard);
    m_onSpectrum->setChecked(v.onSpectrum);
    const auto tick = [](const QList<QCheckBox *> &boxes, int off) {
        for (int i = 0; i < boxes.size(); ++i) boxes[i]->setChecked(!(off >> i & 1));
    };
    tick(m_bands, v.filter.bandsOff);
    tick(m_modes, v.filter.modesOff);
    tick(m_continents, v.filter.continentsOff);
    m_calls->setText(v.filter.calls.join(", "));
    m_spotters->setText(v.filter.spotters.join(", "));
    m_onlySpotters->setText(v.filter.onlySpotters.join(", "));
    m_wanted->setText(v.wanted.join(", "));
    m_ask->setText(v.ask);
    m_keep->setValue(v.keepMinutes);
    m_logFile->setText(QDir::toNativeSeparators(v.logFile));
    m_confirmed->setChecked(v.confirmedOnly);
    m_newCountries->setChecked(v.newCountries);
    m_newBands->setChecked(v.newBands);
    m_newModes->setChecked(v.newModes);
    m_neededOnly->setChecked(v.neededOnly);
    m_tell->setCurrentIndex(std::max(0, m_tell->findData(v.tell)));
    m_sound->setChecked(v.alertSound);
    m_notify->setChecked(v.notify);
    m_nodes->setRowCount(0);
    for (const ClusterNode &n : v.nodes) addRow(n);
    m_problem->clear();
    showStatus();
}

void SpotDialog::accepted()
{
    SpotSettings v;
    v.serve = m_serve->isChecked();
    v.port = m_port->value();
    v.listedOnly = m_listedOnly->isChecked();
    v.login = m_login->text().trimmed().toUpper();
    v.pota = m_pota->isChecked();
    v.pskReporter = m_psk->isChecked();
    v.shareHeard = m_share->isChecked();
    v.onSpectrum = m_onSpectrum->isChecked();
    const auto off = [](const QList<QCheckBox *> &boxes) {
        int bits = 0;
        for (int i = 0; i < boxes.size(); ++i) if (!boxes[i]->isChecked()) bits |= 1 << i;
        return bits;
    };
    v.filter.bandsOff = off(m_bands);
    v.filter.modesOff = off(m_modes);
    v.filter.continentsOff = off(m_continents);
    v.filter.calls = SpotFilter::readList(m_calls->text());
    v.filter.spotters = SpotFilter::readList(m_spotters->text());
    v.filter.onlySpotters = SpotFilter::readList(m_onlySpotters->text());
    v.wanted = SpotFilter::readList(m_wanted->text());
    v.ask = m_ask->text().simplified();
    v.keepMinutes = m_keep->value();
    v.logFile = QDir::fromNativeSeparators(m_logFile->text().trimmed());
    v.confirmedOnly = m_confirmed->isChecked();
    v.newCountries = m_newCountries->isChecked();
    v.newBands = m_newBands->isChecked();
    v.newModes = m_newModes->isChecked();
    v.neededOnly = m_neededOnly->isChecked();
    v.tell = m_tell->currentData().toInt();
    v.alertSound = m_sound->isChecked();
    v.notify = m_notify->isChecked();
    QString problem;
    if ((v.pskReporter || v.shareHeard) && !CallTracker::looksLikeCall(v.login.section('-', 0, 0))) problem = tr("PSK Reporter needs your callsign");
    if (!v.logFile.isEmpty() && !QFileInfo::exists(v.logFile)) problem = tr("There is no log file %1").arg(QFileInfo(v.logFile).fileName());
    for (int r = 0; r < m_nodes->rowCount(); ++r) {
        const auto text = [&](int c) { return m_nodes->item(r, c)->text().trimmed(); };
        const ClusterNode n{m_nodes->item(r, Name)->checkState() == Qt::Checked, text(Name), text(Address), text(Login).toUpper()};
        v.nodes.push_back(n);
        if (!n.on) continue;
        if (!ClusterClient::validAddress(n.address)) problem = tr("%1 needs an address like host:7300").arg(n.name);
        else if (!CallTracker::looksLikeCall((n.login.isEmpty() ? v.login : n.login).section('-', 0, 0)))
            problem = tr("Enter your callsign to log in to the clusters");
    }
    m_problem->setText(problem);
    if (!problem.isEmpty()) return;
    m_center->apply(v);
    emit saved();
}

void SpotDialog::showStatus()
{
    m_serverStatus->setText(m_center->serverStatus());
    m_potaStatus->setText(m_center->potaStatus());
    m_pskStatus->setText(m_center->pskReporter().askStatus());
    m_shareStatus->setText(m_center->pskReporter().shareStatus());
    m_logStatus->setText(m_center->log().status());
    m_counts->setText(tr("Since the app opened: %1 reports let through, %2 left out").arg(m_center->passed()).arg(m_center->heldBack()));
    for (int r = 0; r < m_nodes->rowCount(); ++r)
        m_nodes->item(r, Status)->setText(m_center->nodeStatus(m_nodes->item(r, Name)->text().trimmed()));
}

SpotSettings SpotDialog::load(const QSettings &s)
{
    SpotSettings v;
    v.serve = s.value("spotServer", false).toBool();
    v.port = s.value("spotPort", SpotServer::kDefaultPort).toInt();
    v.listedOnly = s.value("spotListedOnly", true).toBool();
    v.login = s.value("spotLogin").toString();
    v.pota = s.value("spotPota", false).toBool();
    v.pskReporter = s.value("spotPskReporter", false).toBool();
    v.shareHeard = s.value("spotShareHeard", false).toBool();
    v.onSpectrum = s.value("spotOnSpectrum", false).toBool();
    v.filter.bandsOff = s.value("spotBandsOff").toInt();
    v.filter.modesOff = s.value("spotModesOff").toInt();
    v.filter.continentsOff = s.value("spotContinentsOff").toInt();
    v.filter.calls = SpotFilter::readList(s.value("spotExcludeCalls").toString());
    v.filter.spotters = SpotFilter::readList(s.value("spotExcludeSpotters").toString());
    v.filter.onlySpotters = SpotFilter::readList(s.value("spotOnlySpotters").toString());
    v.wanted = SpotFilter::readList(s.value("spotWanted").toString());
    v.ask = s.value("spotAsk", v.ask).toString();
    v.keepMinutes = s.value("spotKeepMinutes", v.keepMinutes).toInt();
    v.logFile = s.value("logFile").toString();
    v.confirmedOnly = s.value("logConfirmedOnly", false).toBool();
    v.newCountries = s.value("markNewCountries", true).toBool();
    v.newBands = s.value("markNewBands", true).toBool();
    v.newModes = s.value("markNewModes", true).toBool();
    v.neededOnly = s.value("spotNeededOnly", false).toBool();
    v.tell = s.value("spotTellNeeded", v.tell).toInt();
    v.alertSound = s.value("spotAlertSound", true).toBool();
    v.notify = s.value("spotNotify", true).toBool();
    for (const QString &line : s.value("spotNodes").toStringList()) {
        const QStringList f = line.split('|');
        if (f.size() == 4) v.nodes.push_back({f[0] == "1", f[1], f[2], f[3]});
    }
    return v;
}

void SpotDialog::save(QSettings &s, const SpotSettings &v)
{
    s.setValue("spotServer", v.serve);
    s.setValue("spotPort", v.port);
    s.setValue("spotListedOnly", v.listedOnly);
    s.setValue("spotLogin", v.login);
    s.setValue("spotPota", v.pota);
    s.setValue("spotPskReporter", v.pskReporter);
    s.setValue("spotShareHeard", v.shareHeard);
    s.setValue("spotOnSpectrum", v.onSpectrum);
    s.setValue("spotBandsOff", v.filter.bandsOff);
    s.setValue("spotModesOff", v.filter.modesOff);
    s.setValue("spotContinentsOff", v.filter.continentsOff);
    s.setValue("spotExcludeCalls", v.filter.calls.join(' '));
    s.setValue("spotExcludeSpotters", v.filter.spotters.join(' '));
    s.setValue("spotOnlySpotters", v.filter.onlySpotters.join(' '));
    s.setValue("spotWanted", v.wanted.join(' '));
    s.setValue("spotAsk", v.ask);
    s.setValue("spotKeepMinutes", v.keepMinutes);
    s.setValue("logFile", v.logFile);
    s.setValue("logConfirmedOnly", v.confirmedOnly);
    s.setValue("markNewCountries", v.newCountries);
    s.setValue("markNewBands", v.newBands);
    s.setValue("markNewModes", v.newModes);
    s.setValue("spotNeededOnly", v.neededOnly);
    s.setValue("spotTellNeeded", v.tell);
    s.setValue("spotAlertSound", v.alertSound);
    s.setValue("spotNotify", v.notify);
    QStringList nodes;
    for (const ClusterNode &n : v.nodes)
        nodes += QStringList{n.on ? "1" : "0", QString(n.name).remove('|'), QString(n.address).remove('|'), QString(n.login).remove('|')}.join('|');
    s.setValue("spotNodes", nodes);
}
