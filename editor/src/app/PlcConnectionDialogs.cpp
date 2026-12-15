#include "MainWindow.h"
#include "DriverModes.h"
#include "PlcConnection.h"
#include "UiLanguage.h"
#include "../core/compiler/DebugSymbols.h"
#include "../sim/smartsim.h"
#include "../comm/SerialTransport.h"
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSerialPortInfo>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QUrlQuery>

namespace {
QLabel* details(const QString& objectName)
{
    auto* label=new QLabel;
    label->setObjectName(objectName);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QString driverName(const PlcConnection& p)
{
    return p.config()["name"].toString(p.driver);
}

QString summary(const PlcConnection& p)
{
    return p.name+"  ·  "+driverName(p)+"  ·  "+p.uri();
}
}

void MainWindow::installPlcDriver()
{
    const auto path=QFileDialog::getOpenFileName(this,tr("Select Driver Package"),{},
        tr("TiZi Driver Packages (*.cab);;All Files (*)"));
    if (!path.isEmpty()) installDriverCab(path,QCoreApplication::applicationDirPath()+"/drivers");
}

bool MainWindow::editPlc(PlcConnection& profile)
{
    QDialog dialog(this);
    dialog.setObjectName("plcProfileEditor");
    dialog.setWindowTitle(profile.id.isEmpty() ? tr("Add PLC") : tr("Edit PLC"));
    dialog.setMinimumWidth(550);
    auto* form=new QFormLayout(&dialog);
    auto* name=new QLineEdit(profile.name);
    name->setObjectName("plcName");
    name->setMaxLength(100);
    form->addRow(tr("Connection name:"),name);
    auto* row=new QHBoxLayout;
    auto* driver=new QComboBox;
    driver->setObjectName("plcDriver");
    auto* install=new QPushButton(tr("Install driver..."));
    install->setAutoDefault(false);
    row->addWidget(driver,1);
    row->addWidget(install);
    form->addRow(tr("PLC model / driver:"),row);
    auto* hardware=details("plcHardware");
    form->addRow(hardware);
    auto* transport=new QComboBox;
    transport->setObjectName("plcTransport");
    form->addRow(tr("Communication:"),transport);
    auto* host=new QLineEdit;
    host->setObjectName("plcHost");
    host->setPlaceholderText("192.168.1.100");
    host->setText(profile.transport=="tcp" ? profile.address : "127.0.0.1");
    form->addRow(tr("IP address or host:"),host);
    auto* port=new QSpinBox;
    port->setObjectName("plcTcpPort");
    port->setRange(1,65535);
    form->addRow(tr("TCP port:"),port);
    auto* ports=new QHBoxLayout;
    auto* serial=new QComboBox;
    serial->setEditable(true);
    serial->setInsertPolicy(QComboBox::NoInsert);
    serial->setObjectName("plcSerialPort");
    serial->lineEdit()->setPlaceholderText("COM3 / /dev/ttyUSB0");
    auto* refresh=new QPushButton(tr("Refresh ports"));
    refresh->setAutoDefault(false);
    ports->addWidget(serial,1);
    ports->addWidget(refresh);
    form->addRow(tr("Serial port:"),ports);
    auto* baud=new QComboBox;
    baud->setObjectName("plcBaud");
    form->addRow(tr("Baud rate (8N1):"),baud);
    auto* protocol=new QComboBox;
    protocol->setObjectName("plcProtocol");
    protocol->addItem("TiZi Runtime v2",false);
    protocol->addItem(tr("Legacy protocol"),true);
    protocol->setCurrentIndex(profile.legacy ? 1 : 0);
    form->addRow(tr("Protocol:"),protocol);
    auto* comment=new QLineEdit(profile.comment);
    comment->setObjectName("plcComment");
    form->addRow(tr("Comment:"),comment);
    auto* error=details("plcProfileError");
    form->addRow(error);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    form->addRow(buttons);

    auto refreshPorts=[&] {
        const auto previous=serial->currentText();
        serial->clear();
        for (const auto& info : QSerialPortInfo::availablePorts()) {
#ifdef Q_OS_WIN
            serial->addItem(info.portName());
#else
            serial->addItem(info.systemLocation());
#endif
            serial->setItemData(serial->count()-1,info.description(),Qt::ToolTipRole);
        }
        if (!previous.isEmpty()) serial->setEditText(previous);
    };
    refreshPorts();
    if (profile.transport=="serial") serial->setEditText(profile.address);
    connect(refresh,&QPushButton::clicked,&dialog,refreshPorts);
    auto fields=[&] {
        const auto key=transport->currentData().toString();
        form->setRowVisible(host,key=="tcp");
        form->setRowVisible(port,key=="tcp");
        form->setRowVisible(ports,key=="serial");
        form->setRowVisible(baud,key=="serial");
        buttons->button(QDialogButtonBox::Save)->setEnabled(!key.isEmpty());
    };
    auto updateDriver=[&] {
        PlcConnection current;
        current.driver=driver->currentData().toString();
        const auto info=current.config();
        const auto comm=info["communication"].toObject();
        const bool original=!profile.id.isEmpty() && current.driver==profile.driver;
        hardware->setText(PlcConnection::hardware(info));
        const QSignalBlocker block(transport);
        transport->clear();
        if (!DriverModes::supported(info).isEmpty()) {
            for (const auto& key : PlcConnection::transports(info))
                transport->addItem(key=="tcp" ? tr("Network (TCP/IP)") : tr("Serial (RS-232)"),key);
        }
        if (original) transport->setCurrentIndex(transport->findData(profile.transport));
        port->setValue(original ? profile.port : comm["tcp_port"].toInt(6699));
        baud->clear();
        for (int rate : PlcConnection::baudRates(info)) baud->addItem(QString::number(rate),rate);
        const int speed=original ? profile.baud : comm["baud_rate"].toInt(115200);
        const int index=baud->findData(speed);
        baud->setCurrentIndex(index<0 && !original ? 0 : index);
        fields();
        error->setText(transport->count()==0 ? tr("Install a compatible TiZi driver to add this PLC.") : QString());
    };
    auto drivers=[&](const QString& id) {
        const QSignalBlocker block(driver);
        driver->clear();
        DriverModes::addDrivers(*driver);
        if (driver->findData(id)<0 && !profile.id.isEmpty() && id==profile.driver)
            driver->addItem(tr("%1 (unavailable)").arg(id),id);
        if (driver->findData(id)>=0) driver->setCurrentIndex(driver->findData(id));
        updateDriver();
    };
    drivers(profile.id.isEmpty() ? PlcConnection::projectDriver(m_project) : profile.driver);
    connect(driver,&QComboBox::currentIndexChanged,&dialog,updateDriver);
    connect(transport,&QComboBox::currentIndexChanged,&dialog,fields);
    connect(this,&MainWindow::plcDriverInstalled,&dialog,drivers);
    connect(install,&QPushButton::clicked,this,&MainWindow::installPlcDriver);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&] {
        PlcConnection p=profile;
        p.name=name->text();
        p.driver=driver->currentData().toString();
        p.transport=transport->currentData().toString();
        p.address=p.transport=="tcp" ? host->text() : serial->currentText();
        p.port=port->value();
        p.baud=baud->currentData().toInt();
        p.legacy=protocol->currentData().toBool();
        p.comment=comment->text().trimmed();
        const auto problem=p.save();
        if (!problem.isEmpty()) { error->setText(problem); return; }
        profile=p;
        emit plcConnectionsChanged();
        dialog.accept();
    });
    name->setFocus();
    if (dialog.exec()!=QDialog::Accepted) return false;
    statusBar()->showMessage(tr("Saved PLC connection %1.").arg(profile.name),4000);
    return true;
}

void MainWindow::managePlcs()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("PLC Connections"));
    dialog.setObjectName("plcManager");
    dialog.resize(780,445);
    auto* layout=new QVBoxLayout(&dialog);
    auto* table=new QTableWidget(0,4);
    table->setObjectName("plcList");
    table->setHorizontalHeaderLabels({tr("Name"),tr("PLC model / driver"),tr("Communication"),tr("Settings")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setAlternatingRowColors(true);
    layout->addWidget(table,1);
    auto* info=details("plcDetails");
    layout->addWidget(info);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    auto* add=buttons->addButton(tr("Add PLC..."),QDialogButtonBox::ActionRole);
    auto* edit=buttons->addButton(tr("Edit..."),QDialogButtonBox::ActionRole);
    auto* remove=buttons->addButton(tr("Remove"),QDialogButtonBox::ActionRole);
    auto* start=buttons->addButton(tr("Connect to PLC"),QDialogButtonBox::AcceptRole);
    add->setObjectName("plcAdd");
    edit->setObjectName("plcEdit");
    remove->setObjectName("plcRemove");
    start->setObjectName("plcConnect");
    layout->addWidget(buttons);
    QList<PlcConnection> entries;
    auto select=[&] {
        const int index=table->currentRow();
        const auto p=entries.value(index);
        const bool active=m_connState!=PlcConnState::Disconnected && m_activePlc==p.id;
        edit->setEnabled(index>=0 && !active);
        remove->setEnabled(edit->isEnabled());
        start->setEnabled(index>=0 && m_connState==PlcConnState::Disconnected);
        if (index<0) info->setText(tr("Add a PLC to save its driver and communication settings."));
        else {
            QStringList lines{PlcConnection::hardware(p.config())};
            if (!p.comment.isEmpty()) lines << p.comment;
            if (active) lines << tr("Disconnect this PLC before editing or removing it.");
            else if (const auto reason=p.validationError(m_project); !reason.isEmpty()) lines << reason;
            info->setText(lines.join('\n'));
        }
    };
    auto reload=[&](const QString& id) {
        const QSignalBlocker block(table);
        entries=PlcConnection::all();
        table->setRowCount(entries.size());
        int current=0;
        for (int i=0; i<entries.size(); ++i) {
            const auto& p=entries.at(i);
            if (p.id==id) current=i;
            const QStringList cells{p.name,driverName(p),p.transport=="tcp" ? "TCP/IP" : tr("Serial"),p.uri()};
            for (int j=0; j<cells.size(); ++j) {
                auto* item=new QTableWidgetItem(cells.at(j));
                item->setToolTip(cells.at(j));
                table->setItem(i,j,item);
            }
        }
        table->resizeColumnsToContents();
        if (!entries.isEmpty()) table->setCurrentCell(current,0);
        select();
    };
    reload(PlcConnection::preferred(m_project));
    connect(table,&QTableWidget::itemSelectionChanged,&dialog,select);
    connect(add,&QPushButton::clicked,&dialog,[&] { PlcConnection p; if (editPlc(p)) reload(p.id); });
    connect(edit,&QPushButton::clicked,&dialog,[&] {
        auto p=entries.value(table->currentRow());
        if (!p.id.isEmpty() && editPlc(p)) reload(p.id);
    });
    connect(table,&QTableWidget::cellDoubleClicked,edit,&QPushButton::click);
    connect(remove,&QPushButton::clicked,&dialog,[&] {
        const auto p=entries.value(table->currentRow());
        if (p.id.isEmpty() || QMessageBox::question(&dialog,tr("Remove PLC"),
            tr("Remove the saved connection %1?").arg(p.name),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        if (!p.remove()) QMessageBox::warning(&dialog,tr("Remove PLC"),tr("Cannot save PLC connections."));
        emit plcConnectionsChanged();
        reload({});
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(start,&QPushButton::clicked,&dialog,&QDialog::accept);
    if (dialog.exec()==QDialog::Accepted && table->currentRow()>=0)
        choosePlc(entries.at(table->currentRow()).id);
}

// A project builds one device image, even if the image contains multiple
// resources. Keep the workstation-specific target outside the project XML.
void MainWindow::setupPlcPreference(QComboBox* selection,QComboBox* driver,QComboBox* target)
{
    selection->setObjectName("projectPlcConnection");
    selection->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    selection->setMinimumContentsLength(24);
    auto reload=[this,selection] {
        const QSignalBlocker blocker(selection);
        selection->clear();
        selection->addItem(tr("Choose when connecting"),QString());
        selection->addItem(tr("SmartSim (PC Simulation)"),"sim");
        for (const auto& profile : PlcConnection::all())
            selection->addItem(summary(profile),profile.id);
        selection->setEnabled(m_project && !m_project->filePath.isEmpty());
        selection->setToolTip(tr("Save the project to remember a connection on this computer."));
        const auto index=selection->findData(PlcConnection::preferred(m_project));
        selection->setCurrentIndex(qMax(0,index));
    };
    UiLanguage::bind(selection,reload);
    connect(this,&MainWindow::plcConnectionsChanged,selection,reload);
    connect(m_project,&ProjectModel::changed,selection,[this,selection] {
        selection->setEnabled(m_project && !m_project->filePath.isEmpty());
    });
    connect(selection,&QComboBox::activated,selection,[this,selection,driver,target,reload] {
        const auto id=selection->currentData().toString();
        if (!id.isEmpty() && id!="sim") {
            for (const auto& profile : PlcConnection::all()) {
                if (profile.id!=id) continue;
                if (const auto reason=profile.validationError(); !reason.isEmpty()) {
                    QMessageBox::warning(this,tr("PLC Connections"),reason);
                    reload();
                    return;
                }
                const auto config=profile.config();
                if (driver->findData(profile.driver)<0)
                    driver->addItem(driverName(profile),profile.driver);
                driver->setCurrentIndex(driver->findData(profile.driver));
                const auto type=config["target_type"].toString();
                if (!type.isEmpty()) {
                    if (target->findText(type)<0) target->addItem(type);
                    target->setCurrentText(type);
                }
                break;
            }
        }
        PlcConnection::prefer(m_project,id);
    });
    connect(driver,&QComboBox::currentIndexChanged,selection,[this,selection] {
        const auto id=selection->currentData().toString();
        for (const auto& p : PlcConnection::all())
            if (id==p.id && p.driver!=PlcConnection::projectDriver(m_project)) {
                PlcConnection::prefer(m_project,{});
                selection->setCurrentIndex(0);
            }
    });
}

void MainWindow::choosePlc(const QString& selection)
{
    if (m_connState!=PlcConnState::Disconnected) return;
    QDialog dialog(this);
    dialog.setObjectName("plcChooser");
    dialog.setWindowTitle(tr("Connect to PLC"));
    dialog.setMinimumWidth(500);
    auto* form=new QFormLayout(&dialog);
    auto* row=new QHBoxLayout;
    auto* target=new QComboBox;
    target->setObjectName("plcTarget");
    auto* add=new QPushButton(tr("Add PLC..."));
    add->setAutoDefault(false);
    row->addWidget(target,1);
    row->addWidget(add);
    form->addRow("PLC:",row);
    auto* uri=new QLineEdit("tcp://localhost:6699");
    uri->setObjectName("plcCustomUri");
    form->addRow("PLC URI:",uri);
    auto* info=details("plcTargetInfo");
    form->addRow(info);
    auto* token=new QLineEdit;
    token->setObjectName("plcSessionToken");
    token->setEchoMode(QLineEdit::Password);
    token->setPlaceholderText(tr("Optional, not saved"));
    form->addRow(tr("Session token:"),token);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    form->addRow(buttons);
    QMap<QString,PlcConnection> entries;
    auto refresh=[&] {
        const auto id=target->currentData().toString();
        const bool saved=entries.contains(id);
        const auto p=entries.value(id);
        form->setRowVisible(uri,id=="uri");
        form->setRowVisible(token,saved && !p.legacy);
        token->clear();
        const auto problem=saved ? p.validationError(m_project) : QString();
        info->setText(saved ? driverName(p)+"\n"+p.uri()+"\n"+(problem.isEmpty() ? p.comment : problem) : QString());
        info->setVisible(saved);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(problem.isEmpty());
    };
    auto fill=[&](const QString& key) {
        const QSignalBlocker block(target);
        target->clear();
        entries.clear();
        target->addItem(tr("SmartSim (PC Simulation)"),"sim");
        for (const auto& p : PlcConnection::all()) {
            entries.insert(p.id,p);
            target->addItem(p.name,p.id);
        }
        target->addItem(tr("Custom PLC URI"),"uri");
        int index=target->findData(key);
        if (index<0) {
            index=target->findData("uri");
            for (int i=1; i<target->count()-1; ++i) {
                if (entries.value(target->itemData(i).toString()).validationError(m_project).isEmpty()) {
                    index=i;
                    break;
                }
            }
        }
        target->setCurrentIndex(index);
        refresh();
    };
    fill(selection.isEmpty() ? PlcConnection::preferred(m_project) : selection);
    connect(target,&QComboBox::currentIndexChanged,&dialog,refresh);
    connect(add,&QPushButton::clicked,&dialog,[&] {
        PlcConnection p;
        if (editPlc(p)) fill(p.id);
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    if (dialog.exec()!=QDialog::Accepted) return;
    const auto id=target->currentData().toString();
    if (id=="sim") {
        openSmartSim();
        if (m_connState==PlcConnState::Connected && m_plcUri=="SIM://SmartSim") {
            m_activePlc.clear();
            PlcConnection::prefer(m_project,id);
            emit plcConnectionsChanged();
        }
        return;
    }
    if (!m_project || m_project->isDirty() || DebugSymbols::fingerprint(m_project).isEmpty()) {
        statusBar()->showMessage(tr("Save the current project before connecting"),5000);
        return;
    }
    QString address=uri->text().trimmed();
    if (entries.contains(id)) {
        const auto p=entries.value(id);
        if (const auto problem=p.validationError(m_project); !problem.isEmpty()) {
            QMessageBox::warning(this,tr("Connect to PLC"),problem);
            return;
        }
        address=p.uri(token->text());
    }
    if (address.isEmpty()) return;
    if (m_smartSimWindow) m_smartSimWindow->close();
    m_activePlc=entries.contains(id) ? id : QString();
    m_plcUri=address;
    setPlcConnState(PlcConnState::Connecting);
    connectDevice(address);
}
