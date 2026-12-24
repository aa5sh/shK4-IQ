#include "ui/SpotDialog.h"
#include <QCheckBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>

namespace {
enum Column { Name, Address, Login, Status, Columns };
}

SpotDialog::SpotDialog(SpotCenter *center, QWidget *parent) : QDialog(parent), m_center(center)
{
    setWindowTitle(tr("Spots"));
    resize(720, 480);
    auto *column = new QVBoxLayout(this);

    auto *out = new QGroupBox(tr("To your logger"));
    m_serve = new QCheckBox(tr("Act as a DX cluster for a logger on this computer"));
    m_port = new QSpinBox;
    m_port->setRange(1024, 65535);
    m_serverStatus = new QLabel;
    m_listedOnly = new QCheckBox(tr("From the CW skimmer, send only cyan calls (in Super Check Partial)"));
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
    m_onSpectrum = new QCheckBox(tr("Show these spots on the spectrum too"));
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
    i->addWidget(m_onSpectrum);
    column->addWidget(in, 1);

    m_problem = new QLabel;
    auto *close = new QPushButton(tr("Close"));
    auto *apply = new QPushButton(tr("Save and connect"));
    apply->setDefault(true);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_problem, 1);
    bottom->addWidget(close);
    bottom->addWidget(apply);
    column->addLayout(bottom);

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
    m_onSpectrum->setChecked(v.onSpectrum);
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
    v.onSpectrum = m_onSpectrum->isChecked();
    QString problem;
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
    v.onSpectrum = s.value("spotOnSpectrum", false).toBool();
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
    s.setValue("spotOnSpectrum", v.onSpectrum);
    QStringList nodes;
    for (const ClusterNode &n : v.nodes)
        nodes += QStringList{n.on ? "1" : "0", QString(n.name).remove('|'), QString(n.address).remove('|'), QString(n.login).remove('|')}.join('|');
    s.setValue("spotNodes", nodes);
}
