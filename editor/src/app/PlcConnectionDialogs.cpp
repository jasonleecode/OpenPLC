#include "../comm/DeviceDebugSession.h"
#include "MainWindow.h"
#include "DriverModes.h"
#include "PlcConnection.h"
#include "UiLanguage.h"
#include "../core/compiler/DebugSymbols.h"
#include "../sim/smartsim.h"
#include <QApplication>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QStyle>
#include <QIntValidator>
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
#include <QUrl>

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
    return p.driver.isEmpty() ? (p.transport=="tcp" ? "TCP" : "RS232") : p.config()["name"].toString(p.driver);
}

QString summary(const PlcConnection& p)
{
    return p.name+"  ·  "+driverName(p)+"  ·  "+p.uri();
}
}

namespace {
QString driverLabel(const QString& transport)
{
    if (transport=="tcp") return "TCP";
    if (transport=="serial") return "RS232";
    return {};
}

QString settingsLabel(const PlcConnection& p)
{
    if (p.transport=="serial")
        return QString("%1, %2, 8N1").arg(p.address).arg(p.baud);
    return QUrl(p.uri()).authority();
}

QDialogButtonBox* okCancel(QDialog& dialog)
{
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    return buttons;
}
}

bool MainWindow::selectConnectionDriver(PlcConnection& draft, QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Select Driver"));
    dialog.setObjectName("plcSelectDriver");
    auto* layout=new QVBoxLayout(&dialog);
    auto* box=new QGroupBox(tr("Available drivers"));
    auto* row=new QHBoxLayout(box);
    auto* list=new QListWidget;
    list->setObjectName("plcTransport");
    list->setViewMode(QListView::IconMode);
    list->setMovement(QListView::Static);
    list->setGridSize({88,72});
    list->setIconSize({32,32});
    list->setMinimumSize(200,128);
    list->setMaximumHeight(150);
    row->addWidget(list);
    auto* info=details("plcDriverInfo");
    info->setMinimumWidth(210);
    row->addWidget(info);
    layout->addWidget(box);
    auto* buttons=okCancel(dialog);
    layout->addWidget(buttons);
    connect(list,&QListWidget::currentItemChanged,&dialog,[=](QListWidgetItem* item) {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(item);
        if (!item) return;
        info->setText(item->data(Qt::UserRole)=="tcp"
            ? tr("TCP/IP\n\nConnect over a network using an IP address or host name and a TCP port.")
            : tr("RS232\n\nConnect using a serial port and baud rate. 8 data bits, no parity, 1 stop bit."));
    });
    for (const auto& key : PlcConnection::transports(draft.config())) {
        auto* item=new QListWidgetItem(style()->standardIcon(key=="tcp" ? QStyle::SP_DriveNetIcon : QStyle::SP_ComputerIcon),
                                       driverLabel(key),list);
        item->setData(Qt::UserRole,key);
        if (draft.transport==key) list->setCurrentItem(item);
    }
    if (list->currentRow()<0) list->setCurrentRow(0);
    buttons->button(QDialogButtonBox::Ok)->setEnabled(list->currentItem()!=nullptr);
    connect(list,&QListWidget::itemDoubleClicked,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    if (dialog.exec()!=QDialog::Accepted || !list->currentItem()) return false;
    const auto key=list->currentItem()->data(Qt::UserRole).toString();
    if (key!=draft.transport) {
        draft.transport=key;
        draft.address.clear();
    }
    return true;
}

bool MainWindow::connectionSettings(PlcConnection& draft, QWidget* parent)
{
    const bool tcp=draft.transport=="tcp";
    QDialog dialog(parent);
    dialog.setObjectName("plcSettings");
    dialog.setWindowTitle(tcp ? tr("TCP Settings") : tr("RS232 Settings"));
    dialog.setMinimumWidth(380);
    auto* form=new QFormLayout(&dialog);
    QLineEdit* address=nullptr;
    QSpinBox* port=nullptr;
    QComboBox* serial=nullptr;
    QComboBox* baud=nullptr;
    const auto config=draft.config();
    const auto comm=config["communication"].toObject();
    const bool fresh=draft.address.isEmpty();
    if (tcp) {
        address=new QLineEdit(draft.address);
        port=new QSpinBox;
        port->setObjectName("plcTcpPort");
        port->setRange(1,65535);
        port->setValue(fresh ? comm["tcp_port"].toInt(6699) : draft.port);
        address->setObjectName("plcHost");
        if (fresh) address->setText("127.0.0.1");
        form->addRow(tr("TCP port:"),port);
        form->addRow(tr("IP address or host:"),address);
        address->setFocus();
        address->selectAll();
    } else {
        serial=new QComboBox;
        baud=new QComboBox;
        serial->setObjectName("plcSerialPort");
        serial->setEditable(true);
        serial->setInsertPolicy(QComboBox::NoInsert);
        serial->lineEdit()->setPlaceholderText("COM3 / /dev/ttyUSB0");
        auto* refresh=new QPushButton(tr("Refresh ports"));
        refresh->setAutoDefault(false);
        auto* ports=new QHBoxLayout;
        ports->addWidget(serial,1);
        ports->addWidget(refresh);
        form->addRow(tr("Serial port:"),ports);
        auto refreshPorts=[serial] {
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
        if (!fresh) serial->setEditText(draft.address);
        connect(refresh,&QPushButton::clicked,&dialog,refreshPorts);
        baud->setObjectName("plcBaud");
        for (int rate : PlcConnection::baudRates(config)) baud->addItem(QString::number(rate),rate);
        const int rate=fresh ? comm["baud_rate"].toInt(115200) : draft.baud;
        if (draft.driver.isEmpty()) {
            // A generic connection can be created before installing the module.
            baud->setEditable(true);
            baud->setValidator(new QIntValidator(1,INT_MAX,baud));
            baud->setEditText(QString::number(rate));
        } else {
            const int index=baud->findData(rate);
            baud->setCurrentIndex(index<0 && fresh ? 0 : index);
        }
        form->addRow(tr("Baud rate:"),baud);
        form->addRow(tr("Data bits:"),new QLabel("8"));
        form->addRow(tr("Parity:"),new QLabel(tr("None")));
        form->addRow(tr("Stop bits:"),new QLabel("1"));
    }
    auto* protocol=new QComboBox;
    protocol->setObjectName("plcProtocol");
    protocol->addItem("TiZi Runtime v2",false);
    protocol->addItem(tr("Legacy protocol"),true);
    protocol->setCurrentIndex(draft.legacy ? 1 : 0);
    form->addRow(tr("Protocol:"),protocol);
    auto* error=details("plcSettingsError");
    form->addRow(error);
    auto* buttons=okCancel(dialog);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&] {
        auto p=draft;
        p.address=(tcp ? address->text() : serial->currentText()).trimmed();
        if (tcp) p.port=port->value();
        else p.baud=baud->currentText().toInt();
        p.legacy=protocol->currentData().toBool();
        if (const auto issue=p.validationError(); !issue.isEmpty()) {
            error->setText(issue);
            return;
        }
        draft=p;
        dialog.accept();
    });
    return dialog.exec()==QDialog::Accepted;
}

bool MainWindow::editPlc(PlcConnection& profile)
{
    auto draft=profile;
    QDialog dialog(QApplication::activeModalWidget() ? QApplication::activeModalWidget() : this);
    dialog.setObjectName("plcProfileEditor");
    dialog.setWindowTitle(tr("Edit Connection"));
    dialog.setMinimumWidth(440);
    auto* layout=new QVBoxLayout(&dialog);
    auto* box=new QGroupBox(tr("Connection"));
    layout->addWidget(box);
    auto* form=new QVBoxLayout(box);
    auto* name=new QLineEdit(draft.name);
    name->setObjectName("plcName");
    name->setMaxLength(100);
    form->addWidget(new QLabel(tr("Name")));
    form->addWidget(name);
    form->addWidget(new QLabel(tr("Driver")));
    auto* row=new QHBoxLayout;
    auto* transport=new QLineEdit;
    transport->setObjectName("plcDriver");
    transport->setReadOnly(true);
    auto* select=new QPushButton(tr("Select..."));
    select->setObjectName("plcSelect");
    select->setAutoDefault(false);
    auto* settings=new QPushButton(tr("Settings..."));
    settings->setAutoDefault(false);
    settings->setObjectName("plcSettingsButton");
    row->addWidget(transport,1);
    row->addWidget(select);
    row->addWidget(settings);
    form->addLayout(row);
    auto* summary=details("plcSummary");
    form->addWidget(summary);
    form->addWidget(new QLabel(tr("Comment")));
    auto* comment=new QPlainTextEdit(draft.comment);
    comment->setObjectName("plcComment");
    comment->setMaximumHeight(76);
    form->addWidget(comment);
    auto* model=new QComboBox;
    model->setObjectName("plcPinnedDriver");
    model->addItem(tr("Any compatible hardware module"),QString());
    DriverModes::addDrivers(*model);
    if (model->findData(draft.driver)<0) model->addItem(tr("%1 (unavailable)").arg(draft.driver),draft.driver);
    model->setCurrentIndex(model->findData(draft.driver));
    model->setToolTip(tr("Optional hardware restriction. Select the project hardware in Resource Properties."));
    form->addWidget(model);
    auto* error=details("plcProfileError");
    layout->addWidget(error);
    auto* buttons=okCancel(dialog);
    layout->addWidget(buttons);
    auto update=[&] {
        transport->setText(driverLabel(draft.transport));
        settings->setEnabled(!draft.transport.isEmpty());
        summary->setText(draft.address.isEmpty() ? QString() : settingsLabel(draft));
        error->clear();
    };
    connect(model,&QComboBox::currentIndexChanged,&dialog,[&] {
        draft.driver=model->currentData().toString();
        if (!PlcConnection::transports(draft.config()).contains(draft.transport)) {
            draft.transport.clear();
            draft.address.clear();
        }
        update();
    });
    connect(select,&QPushButton::clicked,&dialog,[&] {
        if (selectConnectionDriver(draft,&dialog)) update();
    });
    connect(settings,&QPushButton::clicked,&dialog,[&] {
        if (connectionSettings(draft,&dialog)) update();
    });
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&] {
        draft.name=name->text();
        draft.comment=comment->toPlainText().trimmed();
        if (draft.transport.isEmpty()) { error->setText(tr("Select a communication driver.")); return; }
        if (draft.address.isEmpty() && !connectionSettings(draft,&dialog)) return;
        update();
        if (const auto problem=draft.save(); !problem.isEmpty()) { error->setText(problem); return; }
        profile=draft;
        emit plcConnectionsChanged();
        dialog.accept();
    });
    update();
    name->setFocus();
    if (dialog.exec()!=QDialog::Accepted) return false;
    statusBar()->showMessage(tr("Saved PLC connection %1.").arg(profile.name),4000);
    return true;
}

QString MainWindow::managePlcs(bool selecting)
{
    QDialog dialog(QApplication::activeModalWidget() ? QApplication::activeModalWidget() : this);
    dialog.setWindowTitle(tr("Connection Setup"));
    dialog.setObjectName("plcManager");
    dialog.resize(740,350);
    auto* layout=new QVBoxLayout(&dialog);
    auto* box=new QGroupBox(tr("Available connections"));
    layout->addWidget(box);
    auto* row=new QHBoxLayout(box);
    auto* table=new QTableWidget(0,4);
    table->setObjectName("plcList");
    table->setHorizontalHeaderLabels({tr("Name"),tr("Driver"),tr("Settings"),tr("Comment")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    row->addWidget(table,1);
    auto* buttons=new QVBoxLayout;
    row->addLayout(buttons);
    auto action=[buttons](const QString& text,const char* id) {
        auto* button=new QPushButton(text);
        button->setObjectName(id);
        buttons->addWidget(button);
        return button;
    };
    auto* add=action(tr("New..."),"plcAdd");
    auto* edit=action(tr("Edit..."),"plcEdit");
    auto* remove=action(tr("Remove"),"plcRemove");
    buttons->addStretch();
    auto* start=action(selecting ? tr("Select") : tr("Connect to PLC"),"plcConnect");
    auto* close=action(tr("Close"),"plcClose");
    auto* info=details("plcDetails");
    layout->addWidget(info);
    QList<PlcConnection> entries;
    auto select=[&] {
        const int index=table->currentRow();
        const auto p=entries.value(index);
        const bool sim=p.id=="sim";
        const bool active=m_connState!=PlcConnState::Disconnected && m_activePlc==p.id;
        edit->setEnabled(index>=0 && !sim && !active);
        remove->setEnabled(edit->isEnabled());
        start->setEnabled(index>=0 && (selecting || m_connState==PlcConnState::Disconnected));
        QString text;
        if (active) text=tr("Disconnect this PLC before editing or removing it.");
        else if (!sim && index>=0) {
            if (!p.driver.isEmpty()) text=driverName(p);
            const auto problem=p.validationError(selecting ? nullptr : m_project);
            if (!problem.isEmpty()) text=problem;
        }
        info->setText(text);
        info->setVisible(!text.isEmpty());
    };
    auto reload=[&](const QString& id) {
        const QSignalBlocker block(table);
        entries=PlcConnection::all();
        PlcConnection sim;
        sim.id="sim";
        sim.name="SmartSim";
        entries.append(sim);
        table->setRowCount(entries.size());
        int current=0;
        for (int i=0; i<entries.size(); ++i) {
            const auto& p=entries.at(i);
            if (p.id==id) current=i;
            const QStringList cells=p.id=="sim" ? QStringList{p.name,"IPC",tr("PC simulation"),{}}
                : QStringList{p.name,driverLabel(p.transport),settingsLabel(p),p.comment.simplified()};
            for (int j=0; j<cells.size(); ++j) {
                auto* item=new QTableWidgetItem(cells.at(j));
                item->setToolTip(j==3 ? p.comment : cells.at(j));
                table->setItem(i,j,item);
            }
        }
        table->resizeColumnsToContents();
        for (int i=0;i<3;++i) table->setColumnWidth(i,qBound(i==1 ? 72 : 132,table->columnWidth(i)+12,245));
        table->setCurrentCell(current,0);
        select();
    };
    reload(PlcConnection::preferred(m_project));
    connect(table,&QTableWidget::currentCellChanged,&dialog,select);
    connect(add,&QPushButton::clicked,&dialog,[&] { PlcConnection p; if (editPlc(p)) reload(p.id); });
    connect(edit,&QPushButton::clicked,&dialog,[&] {
        auto p=entries.value(table->currentRow());
        if (!p.id.isEmpty() && editPlc(p)) reload(p.id);
    });
    connect(table,&QTableWidget::cellDoubleClicked,selecting ? start : edit,&QPushButton::click);
    connect(remove,&QPushButton::clicked,&dialog,[&] {
        const auto p=entries.value(table->currentRow());
        if (p.id.isEmpty() || QMessageBox::question(&dialog,tr("Remove PLC"),
            tr("Remove the saved connection %1?").arg(p.name),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        if (!p.remove()) QMessageBox::warning(&dialog,tr("Connection Setup"),tr("Cannot save PLC connections."));
        emit plcConnectionsChanged();
        reload({});
    });
    connect(close,&QPushButton::clicked,&dialog,&QDialog::reject);
    connect(start,&QPushButton::clicked,&dialog,&QDialog::accept);
    if (dialog.exec()!=QDialog::Accepted) return {};
    const auto id=entries.value(table->currentRow()).id;
    if (!selecting && !id.isEmpty()) choosePlc(id);
    return id;
}

void MainWindow::resourceProperties()
{
    if (!m_project) return;
    QDialog dialog(this);
    dialog.setObjectName("resourceProperties");
    dialog.setWindowTitle(tr("Edit Resource Specifications"));
    dialog.setMinimumWidth(560);
    auto* layout=new QVBoxLayout(&dialog);
    auto* form=new QFormLayout;
    layout->addLayout(form);
    const auto resources=m_project->configurations.elementsByTagName("resource");
    QStringList names;
    for (int i=0;i<resources.size();++i) names << resources.at(i).toElement().attribute("name");
    auto* name=new QLineEdit(names.isEmpty() ? m_project->projectName : names.join(", "));
    name->setReadOnly(true);
    form->addRow(tr("Name:"),name);
    auto* driver=new QComboBox;
    driver->setObjectName("resourceHardware");
    auto* drivers=new QHBoxLayout;
    drivers->addWidget(driver,1);
    auto* install=new QPushButton(tr("Install driver..."));
    drivers->addWidget(install);
    form->addRow(tr("Hardware module:"),drivers);
    auto* mode=new QComboBox;
    mode->setObjectName("resourceMode");
    form->addRow(tr("Mode:"),mode);
    auto* network=new QComboBox;
    network->setObjectName("resourceConnection");
    network->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto* connections=new QHBoxLayout;
    connections->addWidget(network,1);
    auto* manage=new QPushButton(tr("Connections..."));
    manage->setObjectName("resourceManage");
    connections->addWidget(manage);
    form->addRow(tr("Network connection:"),connections);
    auto* spec=new QGroupBox(tr("Hardware specifications"));
    auto* specs=new QVBoxLayout(spec);
    auto* hardware=details("plcHardware");
    specs->addWidget(hardware);
    layout->addWidget(spec);
    auto* error=details("resourceError");
    layout->addWidget(error);
    auto* buttons=okCancel(dialog);
    layout->addWidget(buttons);
    QMap<QString,PlcConnection> entries;
    auto refresh=[&] {
        const auto id=network->currentData().toString();
        ProjectModel target;
        target.driver=driver->currentData().toString();
        target.mode=mode->currentText();
        QString issue;
        if (target.mode.isEmpty()) issue=tr("Install a compatible TiZi driver to add this PLC.");
        else if (entries.contains(id)) issue=entries.value(id).validationError(&target);
        if (issue.isEmpty() && m_project->filePath.isEmpty() && !id.isEmpty())
            issue=tr("Save the project to remember a connection on this computer.");
        error->setText(issue);
        error->setVisible(!issue.isEmpty());
        buttons->button(QDialogButtonBox::Ok)->setEnabled(issue.isEmpty());
    };
    auto loadConnections=[&](const QString& id) {
        const QSignalBlocker block(network);
        network->clear();
        entries.clear();
        network->addItem(tr("Choose when connecting"),QString());
        network->addItem(tr("SmartSim (PC Simulation)"),"sim");
        for (const auto& p : PlcConnection::all()) {
            network->addItem(p.name+"  ·  "+driverLabel(p.transport)+"  ·  "+settingsLabel(p),p.id);
            entries.insert(p.id,p);
        }
        network->setCurrentIndex(qMax(0,network->findData(id)));
        refresh();
    };
    auto updateHardware=[&] {
        const auto id=driver->currentData().toString();
        const auto config=DriverModes::read(DriverModes::directory(id,{}));
        const auto previous=mode->currentText().isEmpty() ? m_project->mode : mode->currentText();
        const QSignalBlocker block(mode);
        mode->clear();
        mode->addItems(DriverModes::supported(config));
        mode->setCurrentText(mode->findText(previous)>=0 ? previous : DriverModes::preferred(config));
        hardware->setText(PlcConnection::hardware(config));
        refresh();
    };
    auto loadDrivers=[&](const QString& id) {
        const QSignalBlocker block(driver);
        driver->clear();
        DriverModes::addDrivers(*driver);
        if (driver->findData(id)<0 && !id.isEmpty())
            driver->addItem(tr("%1 (unavailable)").arg(id),id);
        driver->setCurrentIndex(driver->findData(id));
        updateHardware();
    };
    loadDrivers(PlcConnection::projectDriver(m_project));
    loadConnections(PlcConnection::preferred(m_project));
    connect(this,&MainWindow::plcDriverInstalled,&dialog,loadDrivers);
    connect(install,&QPushButton::clicked,this,&MainWindow::installPlcDriver);
    connect(driver,&QComboBox::currentIndexChanged,&dialog,updateHardware);
    connect(network,&QComboBox::currentIndexChanged,&dialog,refresh);
    connect(mode,&QComboBox::currentIndexChanged,&dialog,refresh);
    connect(manage,&QPushButton::clicked,&dialog,[&] {
        const auto id=managePlcs(true);
        loadConnections(id.isEmpty() ? network->currentData().toString() : id);
    });
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    if (dialog.exec()!=QDialog::Accepted) return;
    const auto id=driver->currentData().toString();
    const auto config=DriverModes::read(DriverModes::directory(id,{}));
    const auto type=config["target_type"].toString(m_project->targetType);
    if (id!=PlcConnection::projectDriver(m_project) || type!=m_project->targetType || mode->currentText()!=m_project->mode) {
        m_project->driver=id;
        m_project->targetType=type;
        m_project->mode=mode->currentText();
        m_project->markDirty();
    }
    PlcConnection::prefer(m_project,network->currentData().toString());
    emit resourceSettingsChanged();
    emit plcConnectionsChanged();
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
                if (const auto reason=profile.validationError(profile.driver.isEmpty() ? m_project : nullptr); !reason.isEmpty()) {
                    QMessageBox::warning(this,tr("Connection Setup"),reason);
                    reload();
                    return;
                }
                if (profile.driver.isEmpty()) break;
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
            if (id==p.id && !p.validationError(m_project).isEmpty()) {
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
    auto* add=new QPushButton(tr("Connections..."));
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
        const auto selected=managePlcs(true);
        fill(selected.isEmpty() ? target->currentData().toString() : selected);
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

void MainWindow::requestDeviceControl(const QString& command) {
    if(m_deviceDebug && (command=="stop" || command=="pause" || (m_project && !m_project->isDirty() && DebugSymbols::fingerprint(m_project)==m_deviceFingerprint)))m_deviceDebug->control(command);
}

void MainWindow::connectToPlc()
{
    if (m_connState == PlcConnState::Connecting) return;
    if (m_connState == PlcConnState::Connected) {
        // 已连接 → 断开
        int ret = QMessageBox::question(
            this, tr("Disconnect"),
            tr("Disconnect from %1?").arg(
                m_plcUri.isEmpty() ? "PLC" : PlcConnection::displayUri(m_plcUri)),
            QMessageBox::Yes | QMessageBox::No);
        if (ret == QMessageBox::Yes) {
            const bool disconnectingSim = (m_plcUri == "SIM://SmartSim");
            if (disconnectingSim && m_smartSimWindow)
                m_smartSimWindow->close();
            if(m_deviceDebug)m_deviceDebug->disconnectDevice();
            m_activePlc.clear();
            m_plcUri.clear();updateDebuggerValues({});
            setPlcConnState(PlcConnState::Disconnected);
            setPlcRunState(PlcRunState::Unknown);
            statusBar()->showMessage(tr("Disconnected from PLC."),3000);
        }
        return;
    }

    choosePlc();
}

bool MainWindow::connectDevice(const QString& uri)
{
    m_connectedDriver=PlcConnection::projectDriver(m_project);
    m_deviceFingerprint = DebugSymbols::fingerprint(m_project);
    UcodeDebug debug;
    if (m_project && m_project->mode == "UCODE")
        debug.load(currentUcodeImage(), m_lastUcodeMap);
    const bool started=m_deviceDebug->connectTo(uri, m_deviceFingerprint, debug);
    if (started && !m_deviceDebug->isConnected()) setPlcConnState(PlcConnState::Connecting);
    if (!started) {
        m_plcUri.clear();
        m_activePlc.clear();
        setPlcConnState(PlcConnState::Disconnected);
    }
    return started;
}

bool MainWindow::checkConnectedTarget()
{
    if (m_activePlc.isEmpty()) return true;
    for (const auto& p : PlcConnection::all()) {
        if (p.id == m_activePlc && p.validationError(m_project).isEmpty() &&
            QUrl(p.uri()) == QUrl(PlcConnection::displayUri(m_plcUri)) &&
            m_connectedDriver == PlcConnection::projectDriver(m_project)) return true;
    }
    QMessageBox::warning(this, tr("Download"), tr("PLC settings changed. Reconnect to the target before downloading."));
    return false;
}
