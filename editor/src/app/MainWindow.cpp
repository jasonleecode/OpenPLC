#include <QDateTime>
#include "../sim/DebugValue.h"
#include "../sim/DebugTraceView.h"
#include "../comm/DeviceDebugSession.h"
#include "../comm/PlcProtocol.h"
#include <QToolButton>
#include <QCloseEvent>
#include "MainWindow.h"
#include "../core/compiler/DebugSymbols.h"
#include "../core/compiler/BuildOutput.h"
#include <QTemporaryDir>
#include <QTemporaryFile>
#include "ProjectManager.h"
#include "ProjectScheduleDialog.h"
#include "TypeEditor.h"
#include "DriverModes.h"
#include "PlcConnection.h"
#include "UcodeDiagnostics.h"
#include <QStandardItemModel>
#include "../core/compiler/XcodeIo.h"

#include <QApplication>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QActionGroup>
#include <QStatusBar>
#include <QDockWidget>
#include <QToolBar>
#include <QMessageBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QHeaderView>
#include <QAbstractItemView>
#include <QStyledItemDelegate>
#include <QLabel>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QMouseEvent>
#include <QTextBlock>
#include <QFont>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDataStream>
#include <QtEndian>
#include <QMenu>
#include <QTimer>
#include <QPointer>
#include <QCoreApplication>
#include <QUndoStack>
#include <QFrame>
#include <QEvent>
#include <QGroupBox>
#include <QApplication>
#include <QColor>
#include <QDrag>
#include <QMetaType>
#include <QMimeData>
#include <QSettings>
#include <QUrlQuery>

#include <utility>

#include "../editor/scene/LadderScene.h"
#include "../editor/scene/LadderView.h"
#include "../editor/scene/PlcOpenViewer.h"
#include "../utils/StHighlighter.h"
#include "../utils/TreeBranchStyle.h"
#include "../core/compiler/StGenerator.h"
#include "../sim/smartsim.h"
#include "LibraryPanel.h"
#include "UiLanguage.h"
#include "../editor/items/FunctionBlockItem.h"
#include "../comm/DownloadDialog.h"

// PlcOpenViewer 兼作所有图形语言（LD/FBD/SFC）的统一编辑器

// ============================================================
namespace {
struct UcodeLogLocation : QTextBlockUserData {
    QByteArray sourceHash;
};
constexpr int kMaxRecentProjects = 10;
constexpr const char* kRecentProjectsKey = "recentProjects";

template<class Widget>
Widget* caption(const char* source)
{
    auto* widget = new Widget;
    UiLanguage::bind(widget, [widget, source] { widget->setText(MainWindow::tr(source)); });
    return widget;
}

QString variableClassLabel(const QString& key)
{
    return MainWindow::tr(key.toUtf8().constData());
}

class ComboBoxDelegate final : public QStyledItemDelegate {
public:
    explicit ComboBoxDelegate(QStringList values, QObject* parent = nullptr, bool editable = false, bool classes = false)
        : QStyledItemDelegate(parent)
        , m_values(std::move(values)), m_editable(editable), m_classes(classes)
    {}

    QString displayText(const QVariant& value, const QLocale&) const override {
        return m_classes ? variableClassLabel(value.toString()) : value.toString();
    }

    QWidget* createEditor(QWidget* parent,
                          const QStyleOptionViewItem&,
                          const QModelIndex&) const override
    {
        auto* combo = new QComboBox(parent);
        for (const auto& key : m_values)
            combo->addItem(m_classes ? variableClassLabel(key) : key, key);
        combo->setEditable(m_editable);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(1);
        return combo;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        auto* combo = qobject_cast<QComboBox*>(editor);
        if (!combo)
            return;

        const QString current = index.data(Qt::EditRole).toString();
        if (m_classes && combo->findData(current) >= 0) {
            combo->setCurrentIndex(combo->findData(current));
            return;
        }
        if (!current.isEmpty() && combo->findText(current) < 0)
            combo->addItem(current);
        combo->setCurrentText(current);
    }

    void setModelData(QWidget* editor,
                      QAbstractItemModel* model,
                      const QModelIndex& index) const override
    {
        auto* combo = qobject_cast<QComboBox*>(editor);
        if (!combo)
            return;

        model->setData(index, m_classes && combo->currentData().isValid()
                       ? combo->currentData().toString() : combo->currentText(), Qt::EditRole);
    }

private:
    QStringList m_values;
    bool m_editable, m_classes;
};
}

// ============================================================
// ============================================================

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    UiLanguage::instance();
    menuBar()->setNativeMenuBar(false);
    m_simDiVars = QStringList(16);
    m_simDoVars = QStringList(16);
    m_simAiVars = QStringList(4);
    m_simAoVars = QStringList(4);

    // 初始化 UI 框架
    setupMenuBar();
    setupToolBar();
    bindActionTranslations();
    setupProjectPanel();
    setupLibraryPanel();
    setupConsolePanel();
    setupCentralArea();
    setupStatusBar();

    // 加载样式表
    applyTheme(":/light_theme.qss");   // 默认浅色主题

    // ── ProjectManager：负责项目的新建 / 打开 / 保存 ──────────────
    m_projectManager = new ProjectManager(this, this);
    m_projectManager->setSceneMap(&m_sceneMap);

    // ProjectManager 创建/替换项目时，MainWindow 负责 UI 切换
    connect(m_projectManager, &ProjectManager::projectCreated,
            this, [this](ProjectModel* newProj) {
        closeAllPouTabs();
        qDeleteAll(m_sceneMap);
        m_sceneMap.clear();
        if (m_projPropSubWin) m_projPropSubWin->close();

        delete m_project;
        m_project = newProj;
        findChild<QMenu*>("projectMenu")->setEnabled(true);
        findChild<QAction*>("resourcePropertiesAction")->setEnabled(true);
        m_watched.clear();
        updateWatch();
        m_project->setParent(this);
        updateProjectPath();
        m_libraryPanel->setProject(m_project);
        connect(m_project, &ProjectModel::changed,
                this, &MainWindow::updateWindowTitle);
        rebuildProjectTree();
    });
    connect(m_projectManager, &ProjectManager::firstPouReady,
            this, &MainWindow::openPouTab);
    connect(m_projectManager, &ProjectManager::titleUpdateNeeded,
            this, &MainWindow::updateWindowTitle);
    connect(m_projectManager, &ProjectManager::statusMessage,
            this, [this](const QString& msg, int ms){
        statusBar()->showMessage(msg, ms);
    });

    m_deviceDebug=new DeviceDebugSession(this);
    auto* deviceValidity=new QTimer(this);deviceValidity->setInterval(250);
    connect(deviceValidity,&QTimer::timeout,this,[this]{
        if(m_plcUri=="SIM://SmartSim" || !m_deviceDebug->isConnected())return;
        if(m_project && (m_project->isDirty() || DebugSymbols::fingerprint(m_project)!=m_deviceFingerprint)){
            if (m_deviceDebug->programMismatch()) return;
            if (m_project && m_project->mode == "UCODE") m_deviceDebug->detachProgram();
            else m_deviceDebug->disconnectDevice();
            appendPlcLog(tr("Program changed. Save, build and download before debugging."));
        }
    });deviceValidity->start();
    connect(m_deviceDebug,&DeviceDebugSession::connectionChanged,this,[this](bool online){
        if(m_plcUri=="SIM://SmartSim")return;
        if (online && !m_activePlc.isEmpty()) {
            PlcConnection::prefer(m_project,m_activePlc);
            emit plcConnectionsChanged();
        }
        if (!online) {
            m_plcUri.clear();
            m_activePlc.clear();
        }
        setPlcConnState(online?PlcConnState::Connected:PlcConnState::Disconnected);
        if (online && (m_deviceDebug->ucodeActive() || m_deviceDebug->programMismatch())) {
            refreshDebugInstances(m_deviceDebug->ucodeManifest());
            if (m_deviceDebug->programMismatch()) m_plcControls->setEnabled(false);
        } else if(online && m_project) {
            const QString dir = BuildOutput::directory(*m_project);
            QFile metadata(dir + "/plc_debug.c.json");
            QJsonObject manifest;
            if (!dir.isEmpty() && metadata.open(QIODevice::ReadOnly))
                manifest = QJsonDocument::fromJson(metadata.readAll()).object();
            if(QByteArray::fromHex(manifest["buildId"].toString().toLatin1())!=m_deviceFingerprint)manifest={};
            refreshDebugInstances(manifest);
        }
        if(!online){setPlcRunState(PlcRunState::Unknown);updateDebuggerValues({});}
    });
    connect(m_deviceDebug,&DeviceDebugSession::runStateChanged,this,[this](const QString& state){
        if(m_plcUri!="SIM://SmartSim")setPlcRunState(state=="Running"?PlcRunState::Running:state=="Paused"?PlcRunState::Paused:state=="Fault"?PlcRunState::Error:PlcRunState::Stopped);
    });
    connect(m_deviceDebug, &DeviceDebugSession::executionPosition, this,
            [this](int reason, int pc, const QList<int>& points,
                   const QList<int>& conditional, quint32 acc, quint64 wide) {
        if (m_plcUri != "SIM://SmartSim") showExecution(reason, pc, points, conditional, acc, wide);
    });
    connect(m_deviceDebug,&DeviceDebugSession::capabilitiesChanged,this,[this](bool symbols,bool step,bool reset){if(m_plcUri!="SIM://SmartSim")setDebugCapabilities(symbols,step,reset,m_deviceDebug->supportsCondition());});
    connect(m_deviceDebug,&DeviceDebugSession::valuesChanged,this,[this](const QVector<SimDebugValue>& values){if(m_plcUri!="SIM://SmartSim")updateDebuggerValues(values);});
    connect(m_deviceDebug,&DeviceDebugSession::logMessage,this,&MainWindow::appendPlcLog);
    connect(m_deviceDebug,&DeviceDebugSession::errorOccurred,this,[this](const QString& error){appendPlcLog(error);statusBar()->showMessage(error,5000);});

    // 创建启动示例项目（触发上面的信号链）
    m_projectManager->buildDefaultProject();
    connect(&UiLanguage::instance(), &UiLanguage::changed, this, [this] {
        updateWindowTitle();
        statusBar()->clearMessage();
        if (auto* root = m_projectTree->topLevelItem(0))
            for (int i = 0; i < root->childCount(); ++i)
                if (root->child(i)->data(0, Qt::UserRole).toString() == "fb-group")
                    root->child(i)->setText(0, tr("Function Blocks"));
        if (m_projPropSubWin && m_project)
            m_projPropSubWin->setWindowTitle(tr("Project — %1").arg(m_project->projectName));
        if (!m_lastDebugValues.isEmpty()) updateDebuggerValues(m_lastDebugValues);
    });

    resize(1400, 900);
    updateWindowTitle();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_projectManager && !m_projectManager->confirmSaveChanges()) {
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
}

MainWindow::~MainWindow()
{
    closeAllPouTabs();
    qDeleteAll(m_sceneMap);
    m_sceneMap.clear();
}

// ============================================================

// ============================================================
// 菜单栏
// ============================================================
// Only bind static menu and toolbar captions. File paths, language names
// and the PLC toggle have separate owners and must not become source keys.
void MainWindow::bindActionTranslations()
{
    QSet<QAction*> actions;
    for (auto* menu : findChildren<QMenu*>()) {
        const auto title = menu->title().toUtf8();
        UiLanguage::bind(menu, [menu, title] { menu->setTitle(tr(title.constData())); });
        if (menu != m_recentProjectsMenu && menu->objectName() != "languageMenu")
            for (auto* action : menu->actions())
                if (!action->menu()) actions.insert(action);
    }
    auto* toolbar = findChild<QToolBar*>("mainToolBar");
    UiLanguage::bind(toolbar, [toolbar] { toolbar->setWindowTitle(tr("Main")); });
    for (auto* action : toolbar->actions()) actions.insert(action);
    for (auto* action : actions) {
        if (action->isSeparator() || action == m_aConnect || action->text().isEmpty()) continue;
        const auto source = action->text().toUtf8();
        UiLanguage::bind(action, [action, source] { action->setText(tr(source.constData())); });
    }
    UiLanguage::bind(m_recentProjectsMenu, [this] { updateRecentProjectsMenu(); });
}

void MainWindow::setupMenuBar()
{
    QMenu* fileMenu = menuBar()->addMenu(QT_TR_NOOP("File(&F)"));
    fileMenu->addAction(QT_TR_NOOP("New Project"),    this, &MainWindow::newProject);
    fileMenu->addAction(QT_TR_NOOP("Open Project..."), this, &MainWindow::openProject);
    m_recentProjectsMenu = fileMenu->addMenu(QT_TR_NOOP("Open Recent"));
    fileMenu->addAction(QT_TR_NOOP("Save"),           this, &MainWindow::saveProject);
    fileMenu->addAction(QT_TR_NOOP("Save As..."),     this, &MainWindow::saveProjectAs);
    fileMenu->addSeparator();
    fileMenu->addAction(QT_TR_NOOP("Export PLCopen XML..."), this, [this]{ exchangeFile(false, false); });
    fileMenu->addAction(QT_TR_NOOP("Import variables from CSV..."), this, [this]{ exchangeFile(true, true); });
    fileMenu->addAction(QT_TR_NOOP("Export variables to CSV..."), this, [this]{ exchangeFile(true, false); });
    fileMenu->addSeparator();
    auto* projectSettings=fileMenu->addAction(QIcon(":/images/Properties.png"),
                        QT_TR_NOOP("Project Settings..."), this, &MainWindow::openProjectProperties);
    fileMenu->addSeparator();
    fileMenu->addAction(QT_TR_NOOP("Exit"), this, &QWidget::close);

    QMenu* editMenu = menuBar()->addMenu(QT_TR_NOOP("Edit(&E)"));
    // Register each shortcut once. Menu and toolbar share the active scene stack.
    editMenu->addAction(makeLdIcon("undo"), QT_TR_NOOP("Undo"), QKeySequence::Undo,
                        this, [this]{ m_aUndo->trigger(); });
    editMenu->addAction(makeLdIcon("redo"), QT_TR_NOOP("Redo"), QKeySequence::Redo,
                        this, [this]{ m_aRedo->trigger(); });
    editMenu->addSeparator();
    editMenu->addAction(makeLdIcon("cut"),   QT_TR_NOOP("Cut"),   this, []{
        if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget())) w->cut();
    }, QKeySequence::Cut);
    editMenu->addAction(makeLdIcon("copy"),  QT_TR_NOOP("Copy"),  this, []{
        if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget())) w->copy();
    }, QKeySequence::Copy);
    editMenu->addAction(makeLdIcon("paste"), QT_TR_NOOP("Paste"), this, []{
        if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget())) w->paste();
    }, QKeySequence::Paste);
    editMenu->addSeparator();
    editMenu->addAction(QT_TR_NOOP("Find and replace in project..."), QKeySequence("Ctrl+Shift+F"), this, &MainWindow::projectSearch);
    editMenu->addAction(QT_TR_NOOP("Rename symbol..."), QKeySequence(Qt::Key_F2), this, [this]{ renameSymbol(); });
    editMenu->addAction(QT_TR_NOOP("Networks..."), this, &MainWindow::editNetwork);

    QMenu* displayMenu = menuBar()->addMenu(QT_TR_NOOP("View(&V)"));
    displayMenu->addAction(makeLdIcon("zoom_in"),  QT_TR_NOOP("Zoom In"),
                           this, &MainWindow::zoomIn,  QKeySequence(Qt::CTRL | Qt::Key_Equal));
    displayMenu->addAction(makeLdIcon("zoom_out"), QT_TR_NOOP("Zoom Out"),
                           this, &MainWindow::zoomOut, QKeySequence(Qt::CTRL | Qt::Key_Minus));
    displayMenu->addAction(makeLdIcon("fit"),      QT_TR_NOOP("Fit to Window"),
                           this, &MainWindow::zoomFit, QKeySequence(Qt::CTRL | Qt::Key_0));

    displayMenu->addSeparator();

    // ── 主题切换 ──────────────────────────────────────────────
    QMenu* themeMenu = displayMenu->addMenu(QT_TR_NOOP("Theme"));

    auto* aLightTheme = themeMenu->addAction(QT_TR_NOOP("Light"));
    aLightTheme->setCheckable(true);
    aLightTheme->setChecked(true);

    auto* aDarkTheme = themeMenu->addAction(QT_TR_NOOP("Dark"));
    aDarkTheme->setCheckable(true);
    aDarkTheme->setChecked(false);

    // 互斥：切到浅色
    connect(aLightTheme, &QAction::triggered, this, [this, aLightTheme, aDarkTheme]() {
        applyTheme(":/light_theme.qss");
        aLightTheme->setChecked(true);
        aDarkTheme->setChecked(false);
    });

    // 互斥：切到深色
    connect(aDarkTheme, &QAction::triggered, this, [this, aLightTheme, aDarkTheme]() {
        applyTheme(":/dark_theme.qss");
        aDarkTheme->setChecked(true);
        aLightTheme->setChecked(false);
    });

    auto* languages = displayMenu->addMenu(QT_TR_NOOP("Language"));
    languages->setObjectName("languageMenu");
    auto* group = new QActionGroup(languages);
    for (const auto& code : {QStringLiteral("en"), QStringLiteral("zh_CN")}) {
        auto* action = languages->addAction(code == "en" ? "English" : "简体中文");
        action->setObjectName("language_" + code);
        action->setCheckable(true);
        group->addAction(action);
        UiLanguage::bind(action, [action, code] { action->setChecked(UiLanguage::instance().current() == code); });
        connect(action, &QAction::triggered, this, [this, action, code] {
            if (!UiLanguage::instance().select(code)) {
                action->setChecked(false);
                QMessageBox::warning(this, tr("Language"), tr("Could not load the translation file."));
            }
        });
    }

    auto* projectMenu=menuBar()->addMenu(QT_TR_NOOP("Project(&J)"));
    projectMenu->addAction(projectSettings);
    projectMenu->addAction(QT_TR_NOOP("Resources, tasks and global variables..."),this,[this] {
        if (m_project) ProjectScheduleDialog(m_project,this).exec();
    });
    projectMenu->addAction(QT_TR_NOOP("User-defined types…"),this,[this] {
        if (m_project) TypeEditor(m_project,this).exec();
    });
    projectMenu->setEnabled(false);
    projectMenu->setObjectName("projectMenu");

    // ── PLC 菜单 ─────────────────────────────────────────────
    QMenu* plcMenu = menuBar()->addMenu(QT_TR_NOOP("PLC(&P)"));

    plcMenu->setObjectName("plcMenu");
    m_aConnect = new QAction(makeLdIcon("connect"), QT_TR_NOOP("Connect to PLC"), this);
    connect(m_aConnect, &QAction::triggered, this, &MainWindow::connectToPlc);
    auto* aOnline = plcMenu->addAction(
        QIcon(":/images/Connect.png"), QT_TR_NOOP("Online"));
    aOnline->setCheckable(true);aOnline->setObjectName("plcOnlineAction");
    connect(aOnline,&QAction::triggered,this,[this,aOnline]{connectToPlc();aOnline->setChecked(m_connState==PlcConnState::Connected);});

    auto* aMonitor = plcMenu->addAction(
        QIcon(":/images/Debug.png"), QT_TR_NOOP("Monitor / Edit"));
    aMonitor->setCheckable(true);
    connect(aMonitor, &QAction::triggered, this, [this](bool checked){
        if (m_connState != PlcConnState::Connected) {
            QMessageBox::warning(this, tr("Not Connected"), tr("Please connect to a PLC first."));
            return;
        }
        m_monitorEnabled=checked;refreshGraphDebug();
        statusBar()->showMessage(checked?tr("Graph monitoring enabled."):tr("Graph monitoring disabled."),3000);
    });

    aMonitor->setObjectName("plcMonitor");
    aMonitor->setEnabled(false);
    plcMenu->addSeparator();

    // 编译组
    auto* aBuildActive = plcMenu->addAction(
        QIcon(":/images/Build.png"), QT_TR_NOOP("Build Active Resource"));
    aBuildActive->setShortcuts({QKeySequence(Qt::Key_F7),QKeySequence("Ctrl+B")});
    connect(aBuildActive, &QAction::triggered, this, &MainWindow::buildProject);

    auto* aRebuild = plcMenu->addAction(
        QIcon(":/images/Clean.png"), QT_TR_NOOP("Rebuild Active Resource"));
    aRebuild->setShortcut(QKeySequence("Ctrl+F7"));
    aRebuild->setObjectName("rebuildAction");
    connect(aRebuild, &QAction::triggered, this, [this]{
        if (cleanBuild()) buildProject();
    });

    plcMenu->addSeparator();

    m_aTransfer=plcMenu->addAction(makeLdIcon("download"), QT_TR_NOOP("PC → PLC (Download)"));
    connect(m_aTransfer,&QAction::triggered,this,&MainWindow::downloadProject);
    m_plcControls = new QActionGroup(this);
    m_plcControls->setExclusive(false);
    auto* deployment = plcMenu->addAction(QT_TR_NOOP("UCODE deployment and diagnostics…"));
    deployment->setObjectName("ucodeDeployment");
    connect(deployment, &QAction::triggered, this, &MainWindow::openDeployment);
    plcMenu->addSeparator();
    using Restart = SmartSimWidget::Restart;
    auto restartAction = [this, plcMenu](const char* label, Restart kind) {
        auto* action = plcMenu->addAction(label);
        m_plcControls->addAction(action);
        connect(action, &QAction::triggered, this, [this, kind] {
            if (m_connState != PlcConnState::Connected)
                return void(QMessageBox::warning(this, tr("Not Connected"), tr("Please connect to a PLC first.")));
            if (m_smartSimWindow && m_plcUri == "SIM://SmartSim")
                return m_smartSimWindow->restartProgram(kind);
            requestDeviceControl(kind == Restart::Cold ? "coldStart" : kind == Restart::Warm ? "warmStart" :
                                 (m_project && m_project->mode == "UCODE") ? "hotStart" : "start");
        });
    };
    restartAction(QT_TR_NOOP("Cold Start"), Restart::Cold);
    restartAction(QT_TR_NOOP("Warm Start"), Restart::Warm);
    restartAction(QT_TR_NOOP("Hot Start"), Restart::Hot);

    auto* aPlcStop = plcMenu->addAction(
        QIcon(":/images/Stop.png"), QT_TR_NOOP("Stop"));
    connect(aPlcStop, &QAction::triggered, this, [this]{
        if (m_connState != PlcConnState::Connected) {
            QMessageBox::warning(this, tr("Not Connected"), tr("Please connect to a PLC first."));
            return;
        }
        if(m_smartSimWindow && m_plcUri=="SIM://SmartSim")m_smartSimWindow->submit([&] { return m_smartSimWindow->stopProgram(); });
        else requestDeviceControl("stop");
    });

    plcMenu->addSeparator();

    m_plcControls->addAction(aPlcStop);

    auto* properties=plcMenu->addAction(QIcon(":/images/Properties.png"),QT_TR_NOOP("Resource Properties..."),
                                        this,&MainWindow::resourceProperties);
    properties->setShortcuts({QKeySequence("Alt+Return"),QKeySequence("Alt+Enter")});
    properties->setObjectName("resourcePropertiesAction");
    properties->setEnabled(false);
    auto* manage=plcMenu->addAction(QT_TR_NOOP("Connections..."),this,[this]{ managePlcs(); });
    manage->setObjectName("plcConnectionsAction");
    plcMenu->addAction(QIcon(":/images/Connect.png"),QT_TR_NOOP("SmartSim..."),this,&MainWindow::openSmartSim);
    plcMenu->addSeparator();

    auto* watch=plcMenu->addMenu(QT_TR_NOOP("Watch"));
    auto reveal=[this](int index) {
        auto* dock=findChild<QDockWidget*>("libraryDock");
        dock->show();
        dock->raise();
        m_libraryTabs->setCurrentIndex(index);
    };
    watch->addAction(QT_TR_NOOP("Watch list"),this,[reveal]{reveal(2);});
    watch->addAction(QT_TR_NOOP("Debugger"),this,[reveal]{reveal(1);});
    auto* aBrowser = watch->addAction(QIcon(":/images/IO_VARIABLE.png"), QT_TR_NOOP("Browser"));
    connect(aBrowser, &QAction::triggered, this, [this]{
        QDialog dlg(this);
        dlg.setWindowTitle(tr("Variable Browser"));
        dlg.resize(760, 420);

        auto* layout = new QVBoxLayout(&dlg);
        auto* table = new QTableWidget(&dlg);
        table->setColumnCount(7);
        table->setHorizontalHeaderLabels({
            "POU", tr("POU Type"), tr("Language"), tr("Class"), tr("Name"), tr("Type"), tr("Initial Value")
        });
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setAlternatingRowColors(true);

        int row = 0;
        if (m_project) {
            for (const PouModel* pou : m_project->pous)
                row += pou->variables.size();
        }
        table->setRowCount(row);

        row = 0;
        if (m_project) {
            for (const PouModel* pou : m_project->pous) {
                for (const VariableDecl& v : pou->variables) {
                    const QStringList values = {
                        pou->name,
                        pou->pouType == PouType::Program ? tr("Program") : pou->pouType == PouType::Function ? tr("Function") : tr("Function Block"),
                        PouModel::langToString(pou->language),
                        variableClassLabel(v.varClass),
                        v.name,
                        v.type,
                        v.initValue
                    };
                    for (int col = 0; col < values.size(); ++col)
                        table->setItem(row, col, new QTableWidgetItem(values[col]));
                    ++row;
                }
            }
        }

        table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        table->horizontalHeader()->setStretchLastSection(true);
        layout->addWidget(table);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout->addWidget(buttons);
        dlg.exec();
    });

    auto* points=plcMenu->addMenu(QT_TR_NOOP("Breakpoint"));
    auto debugAction=[points](const char* text, const char* id, const QKeySequence& key) {
        auto* action=points->addAction(text);
        action->setObjectName(id);
        action->setEnabled(false);
        action->setShortcut(key);
        action->setAutoRepeat(false);
    };
    debugAction(QT_TR_NOOP("Toggle breakpoint"),"togglePoint",Qt::Key_F9);
    debugAction(QT_TR_NOOP("Conditional breakpoint"),"conditionalPoint",QKeySequence("Shift+F9"));
    debugAction(QT_TR_NOOP("Single instruction"),"stepInstruction",Qt::Key_F10);
    auto* info=plcMenu->addMenu(QT_TR_NOOP("Info"));
    auto* aPlcInfo = info->addAction(
        QIcon(":/images/LOG_INFO.png"), QT_TR_NOOP("PLC Info..."));
    connect(aPlcInfo, &QAction::triggered, this, [this]{
        if (m_connState != PlcConnState::Connected) {
            QMessageBox::information(this, tr("PLC Info"),
                tr("Not connected to any PLC.\n"
                "Use Connect to PLC to establish a connection first."));
            return;
        }
        QMessageBox::information(this, tr("PLC Info"),
            tr("URI: %1\nStatus: Connected\nRuntime: OpenPLC Runtime")
                .arg(PlcConnection::displayUri(m_plcUri)));
    });

    // ── Extras 菜单 ──────────────────────────────────────────
    QMenu* extrasMenu = menuBar()->addMenu(QT_TR_NOOP("Extras(&X)"));

    // Tools 子菜单
    QMenu* toolsMenu = extrasMenu->addMenu(QT_TR_NOOP("Tools"));
    auto* aDriverInstall = toolsMenu->addAction(QT_TR_NOOP("Driver Install..."));
    connect(aDriverInstall, &QAction::triggered, this, &MainWindow::installPlcDriver);

    auto* aLicenseEditor = extrasMenu->addAction(QT_TR_NOOP("License Editor"));
    connect(aLicenseEditor, &QAction::triggered, this, [this]{
        QDialog dlg(this);
        dlg.setWindowTitle(tr("License Information"));
        dlg.resize(640, 420);

        auto* layout = new QVBoxLayout(&dlg);
        auto* text = new QPlainTextEdit(&dlg);
        text->setReadOnly(true);

        QString info;
        const QString licensePath = QDir::cleanPath(QCoreApplication::applicationDirPath()
                                                    + "/../LICENSE");
        const QString sourceLicensePath = QDir::cleanPath(QDir::currentPath() + "/LICENSE");
        QString resolvedLicensePath;
        if (QFileInfo::exists(licensePath))
            resolvedLicensePath = licensePath;
        else if (QFileInfo::exists(sourceLicensePath))
            resolvedLicensePath = sourceLicensePath;

        info += tr("Project: TiZi / OpenPLC Editor\n");
        if (m_project) {
            info += tr("PLC Project: ") + m_project->projectName + "\n";
            info += tr("Author: ") + m_project->author + "\n";
            info += tr("Company: ") + m_project->companyName + "\n";
            info += tr("Product Version: ") + m_project->productVersion + "\n";
        }
        info += "\n";
        if (resolvedLicensePath.isEmpty()) {
            info += tr("Repository license file was not found next to the application or in the current working directory.\n");
        } else {
            info += tr("License File: ") + resolvedLicensePath + "\n\n";
            QFile f(resolvedLicensePath);
            if (f.open(QFile::ReadOnly | QFile::Text))
                info += QString::fromUtf8(f.readAll());
            else
                info += tr("Unable to read license file.\n");
        }

        text->setPlainText(info);
        layout->addWidget(text);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout->addWidget(buttons);
        dlg.exec();
    });

    extrasMenu->addSeparator();

    auto* aOptions = extrasMenu->addAction(
        QIcon(":/images/CONFIGURATION.png"), QT_TR_NOOP("Options..."));
    connect(aOptions, &QAction::triggered, this, [this]{
        QDialog dlg(this);
        dlg.setWindowTitle(tr("Options"));
        dlg.setMinimumWidth(400);

        QFormLayout form(&dlg);
        form.setContentsMargins(12, 12, 12, 8);
        form.setSpacing(8);

        // 编译器路径
        auto* compEdit = new QLineEdit(
            m_project ? m_project->compiler : "gcc");
        form.addRow(tr("Compiler:"), compEdit);

        auto* linkerEdit = new QLineEdit(
            m_project ? m_project->linker : "gcc");
        form.addRow(tr("Linker:"), linkerEdit);

        // 编辑器字体
        auto* fontSizeSpin = new QSpinBox();
        fontSizeSpin->setRange(7, 24);
        fontSizeSpin->setValue(
            m_consoleEdit ? m_consoleEdit->font().pointSize() : 10);
        form.addRow(tr("Editor Font Size:"), fontSizeSpin);

        auto* btns = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
            Qt::Horizontal, &dlg);
        form.addRow(btns);
        connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

        if (dlg.exec() == QDialog::Accepted && m_project) {
            m_project->compiler = compEdit->text().trimmed();
            m_project->linker   = linkerEdit->text().trimmed();
            m_project->markDirty();
            // 应用字体到所有代码编辑器
            const int sz = fontSizeSpin->value();
            QFont f("Courier New", sz);
            if (m_consoleEdit) m_consoleEdit->setFont(f);
            statusBar()->showMessage(tr("Options saved."), 3000);
        }
    });

    // ── Display 菜单 ─────────────────────────────────────────
    auto* insertMenu=menuBar()->addMenu(QT_TR_NOOP("Insert(&I)"));
    insertMenu->setObjectName("insertMenu");
    insertMenu->addAction(QT_TR_NOOP("Add POU..."),this,&MainWindow::addPouDialog);
    auto* windowMenu=menuBar()->addMenu(QT_TR_NOOP("Window(&W)"));
    windowMenu->addAction(QT_TR_NOOP("Next window"),this,[this]{ m_mdiArea->activateNextSubWindow(); });
    windowMenu->addAction(QT_TR_NOOP("Previous window"),this,[this]{ m_mdiArea->activatePreviousSubWindow(); });
    windowMenu->addSeparator();
    windowMenu->addAction(QT_TR_NOOP("Close window"),this,[this]{ m_mdiArea->closeActiveSubWindow(); });
    windowMenu->addAction(QT_TR_NOOP("Close all windows"),this,[this]{ m_mdiArea->closeAllSubWindows(); });

    QMenu* helpMenu = menuBar()->addMenu(QT_TR_NOOP("Help(&H)"));
    helpMenu->addAction(QT_TR_NOOP("About"), this, [this](){
        QMessageBox::about(this, tr("TiZi PLC Editor"),
            tr("TiZi PLC Editor v0.1.0\n\nAn OpenPLC IDE inspired by Beremiz"));
    });
}

// ============================================================
// 工具栏图标：优先加载 QRC 图片，无对应图片则用 QPainter 绘制
// ============================================================
QIcon MainWindow::makeLdIcon(const QString& type, int sz)
{
    // 直接从资源文件加载的图标（Beremiz 原版图标）
    static const QMap<QString, QString> s_pngMap = {
        // 文件操作
        { "new",        ":/images/new.png"         },
        { "open",       ":/images/open.png"        },
        { "save",       ":/images/save.png"        },
        { "saveas",     ":/images/saveas.png"      },
        // 编辑
        { "undo",       ":/images/undo.png"        },
        { "redo",       ":/images/redo.png"        },
        { "cut",        ":/images/cut.png"         },
        { "copy",       ":/images/copy.png"        },
        { "paste",      ":/images/paste.png"       },
        // 编译
        { "build",      ":/images/Build.png"       },
        { "clean",      ":/images/Clean.png"       },
        // PLC 连接/控制
        { "connect",    ":/images/Connect.png"     },
        { "disconnect", ":/images/Disconnect.png"  },
        { "download",   ":/images/Transfer.png"    },
        { "run",        ":/images/Run.png"         },
        { "stop",       ":/images/Stop.png"        },
        // LD 编辑元件
        { "select",     ":/images/select.png"      },
        { "no",         ":/images/add_contact.png" },
        { "coil",       ":/images/add_coil.png"    },
        { "fb",         ":/images/add_block.png"   },
        { "wire",       ":/images/add_wire.png"    },
        // 缩放
        { "zoom_in",    ":/images/zoom_in.png"     },
        { "zoom_out",   ":/images/zoom_out.png"    },
        { "fit",        ":/images/zoom_fit.png"    },
    };
    if (s_pngMap.contains(type))
        return QIcon(s_pngMap[type]);

    // QPainter 绘制：NC / P / N 触点，Set / Reset 线圈
    QPixmap pm(sz, sz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);

    const int cy = sz / 2;
    const int bl = sz / 4;
    const int br = sz * 3 / 4;
    const int bt = cy - sz / 4;
    const int bb = cy + sz / 4;

    QPen pen(QColor("#2A2A2A"), 1.5f);
    p.setPen(pen);

    if (type == "nc") {
        p.drawLine(2, cy, bl, cy);
        p.drawLine(br, cy, sz-2, cy);
        p.drawLine(bl, bt, bl, bb);
        p.drawLine(br, bt, br, bb);
        p.drawLine(bl+1, bb-1, br-1, bt+1);

    } else if (type == "pe" || type == "ne") {
        p.drawLine(2, cy, bl, cy);
        p.drawLine(br, cy, sz-2, cy);
        p.drawLine(bl, bt, bl, bb);
        p.drawLine(br, bt, br, bb);
        QFont f; f.setPixelSize(sz/3); f.setBold(true); p.setFont(f);
        p.drawText(QRectF(bl+1, bt, br-bl-2, bb-bt),
                   Qt::AlignCenter, type == "pe" ? "P" : "N");

    } else if (type == "set" || type == "rst" || type == "coilP" || type == "coilN") {
        const int al = bl - 2, ar = br + 2;
        p.drawLine(2, cy, al, cy);
        p.drawLine(ar, cy, sz-2, cy);
        p.drawArc(al, bt, 8, bb-bt+1,  90*16,  180*16);
        p.drawArc(ar-8, bt, 8, bb-bt+1, 90*16, -180*16);
        QFont f; f.setPixelSize(sz/3); f.setBold(true); p.setFont(f);
        p.drawText(QRectF(al+4, bt, ar-al-8, bb-bt),
                   Qt::AlignCenter, type == "coilP" ? "P" : type == "coilN" ? "N" : type == "set" ? "S" : "R");

    } else if (type == "zoom_in" || type == "zoom_out") {
        // 放大镜圆圈
        const int r = sz * 5 / 14;
        const int ox = sz * 4 / 10, oy = sz * 4 / 10;
        p.setPen(QPen(QColor("#2A2A2A"), 1.8));
        p.drawEllipse(QPoint(ox, oy), r, r);
        // 手柄
        int hx1 = ox + r * 7/10, hy1 = oy + r * 7/10;
        p.drawLine(hx1, hy1, sz-3, sz-3);
        // + 或 -
        int cross = r * 5 / 8;
        p.drawLine(ox - cross, oy, ox + cross, oy);
        if (type == "zoom_in")
            p.drawLine(ox, oy - cross, ox, oy + cross);

    } else if (type == "fit") {
        // 四角箭头：表示 Fit to Window
        p.setPen(QPen(QColor("#2A2A2A"), 1.5));
        int m = 3, a = 5;
        // 左上角
        p.drawLine(m, m+a, m, m); p.drawLine(m, m, m+a, m);
        // 右上角
        p.drawLine(sz-m, m+a, sz-m, m); p.drawLine(sz-m, m, sz-m-a, m);
        // 左下角
        p.drawLine(m, sz-m-a, m, sz-m); p.drawLine(m, sz-m, m+a, sz-m);
        // 右下角
        p.drawLine(sz-m, sz-m-a, sz-m, sz-m); p.drawLine(sz-m, sz-m, sz-m-a, sz-m);
    }

    return QIcon(pm);
}

// ============================================================
// 工具栏
// ============================================================
void MainWindow::setupToolBar()
{
    QToolBar* tb = addToolBar("Main");
    tb->setObjectName("mainToolBar");
    tb->setMovable(false);
    tb->setIconSize(QSize(24, 24));
    tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

    // ══════════════════════════════════════════════════════════
    // 第1组：文件操作
    // ══════════════════════════════════════════════════════════
    auto* aNew    = tb->addAction(makeLdIcon("new"),    QT_TR_NOOP("New Project  [Ctrl+N]"));
    auto* aOpen   = tb->addAction(makeLdIcon("open"),   QT_TR_NOOP("Open Project  [Ctrl+O]"));
    auto* aSave   = tb->addAction(makeLdIcon("save"),   QT_TR_NOOP("Save  [Ctrl+S]"));
    auto* aSaveAs = tb->addAction(makeLdIcon("saveas"), QT_TR_NOOP("Save As…"));
    connect(aNew,    &QAction::triggered, this, &MainWindow::newProject);
    connect(aOpen,   &QAction::triggered, this, &MainWindow::openProject);
    connect(aSave,   &QAction::triggered, this, &MainWindow::saveProject);
    connect(aSaveAs, &QAction::triggered, this, &MainWindow::saveProjectAs);
    aNew->setShortcut(QKeySequence::New);
    aOpen->setShortcut(QKeySequence::Open);
    aSave->setShortcut(QKeySequence::Save);
    tb->addSeparator();

    // ══════════════════════════════════════════════════════════
    // 第2组：编辑（Undo / Redo）
    // ══════════════════════════════════════════════════════════
    m_aUndo = tb->addAction(makeLdIcon("undo"), QT_TR_NOOP("Undo  [Ctrl+Z]"));
    m_aRedo = tb->addAction(makeLdIcon("redo"), QT_TR_NOOP("Redo  [Ctrl+Y]"));
    m_aUndo->setEnabled(false);
    m_aRedo->setEnabled(false);
    // 优先委托图形场景 undo stack，无场景时转发给聚焦的文本控件
    connect(m_aUndo, &QAction::triggered, this, [this]{
        if (m_scene && m_scene->undoStack()->canUndo())
            m_scene->undoStack()->undo();
        else if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget()))
            w->undo();
    });
    connect(m_aRedo, &QAction::triggered, this, [this]{
        if (m_scene && m_scene->undoStack()->canRedo())
            m_scene->undoStack()->redo();
        else if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget()))
            w->redo();
    });
    tb->addSeparator();

    // ══════════════════════════════════════════════════════════
    // 第3组：剪贴板（Cut / Copy / Paste）
    // ══════════════════════════════════════════════════════════
    auto* aCut   = tb->addAction(makeLdIcon("cut"),   QT_TR_NOOP("Cut  [Ctrl+X]"));
    auto* aCopy  = tb->addAction(makeLdIcon("copy"),  QT_TR_NOOP("Copy  [Ctrl+C]"));
    auto* aPaste = tb->addAction(makeLdIcon("paste"), QT_TR_NOOP("Paste  [Ctrl+V]"));
    aCut->setShortcut(QKeySequence::Cut);
    aCopy->setShortcut(QKeySequence::Copy);
    aPaste->setShortcut(QKeySequence::Paste);
    connect(aCut, &QAction::triggered, this, []{
        if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget()))
            w->cut();
    });
    connect(aCopy, &QAction::triggered, this, []{
        if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget()))
            w->copy();
    });
    connect(aPaste, &QAction::triggered, this, []{
        if (auto* w = qobject_cast<QPlainTextEdit*>(QApplication::focusWidget()))
            w->paste();
    });
    tb->addSeparator();

    // ══════════════════════════════════════════════════════════
    // 第4组：编译（Build / Clean）
    // ══════════════════════════════════════════════════════════
    auto* aBuild = tb->addAction(makeLdIcon("build"), QT_TR_NOOP("Build / Compile  [Ctrl+B]"));
    auto* aClean = tb->addAction(makeLdIcon("clean"), QT_TR_NOOP("Clean Build"));
    connect(aBuild, &QAction::triggered, this, &MainWindow::buildProject);
    aClean->setObjectName("cleanBuildAction");
    connect(aClean, &QAction::triggered, this, &MainWindow::cleanBuild);
    tb->addSeparator();

    // ══════════════════════════════════════════════════════════
    // 第5组：PLC 连接与控制（Connect · Transfer · Run · Stop）
    // ══════════════════════════════════════════════════════════
    tb->addAction(m_aConnect);
    tb->addAction(m_aTransfer);
    UiLanguage::bind(m_aTransfer,[this]{ m_aTransfer->setToolTip(tr("Download Program to PLC")); });
    m_aRun  = tb->addAction(makeLdIcon("run"),  QT_TR_NOOP("Run PLC"));
    m_aStop = tb->addAction(makeLdIcon("stop"), QT_TR_NOOP("Stop PLC"));

    m_plcControls->addAction(m_aRun);
    m_plcControls->addAction(m_aStop);
    connect(m_aRun, &QAction::triggered, this, [this]{
        if (m_connState != PlcConnState::Connected) {
            statusBar()->showMessage(tr("Not connected to PLC."), 3000); return;
        }
        if (m_plcUri == "SIM://SmartSim") {
            if (!m_smartSimWindow) {
                statusBar()->showMessage(tr("SmartSim is not open."), 3000);
                return;
            }
            if (!m_smartSimWindow->submit([&] { return m_smartSimWindow->runProgram(); })) {
                statusBar()->showMessage(tr("SmartSim run failed. Download a program first."), 5000);
                return;
            }
            statusBar()->showMessage(tr("SmartSim start requested."), 2000);
            return;
        }
        requestDeviceControl("start");
    });
    connect(m_aStop, &QAction::triggered, this, [this]{
        if (m_connState != PlcConnState::Connected) {
            statusBar()->showMessage(tr("Not connected to PLC."), 3000); return;
        }
        if (m_plcUri == "SIM://SmartSim") {
            if (!m_smartSimWindow) {
                statusBar()->showMessage(tr("SmartSim is not open."), 3000);
                return;
            }
            m_smartSimWindow->submit([&] { return m_smartSimWindow->stopProgram(); });
            statusBar()->showMessage(tr("SmartSim stop requested."), 2000);
            return;
        }
        requestDeviceControl("stop");
    });

    findChild<QAction*>("plcOnlineAction")->setShortcut(QKeySequence("Ctrl+D"));
    // 初始状态：Run/Stop/Transfer 需要已连接
    m_plcControls->setEnabled(false);
    m_aTransfer->setEnabled(false);
    tb->addSeparator();

    // ══════════════════════════════════════════════════════════
    // 第6组：LD / FBD 编辑元件（互斥模式按钮）
    // 注意：这组工具只在激活图形视图（LD/FBD/SFC）时可见
    // ══════════════════════════════════════════════════════════

    // 前置分隔符也归入 m_ldToolActions，一起随视图类型显示/隐藏
    m_ldToolActions << tb->addSeparator();

    QActionGroup* modeGroup = new QActionGroup(this);
    modeGroup->setExclusive(true);

    struct ModeEntry {
        QString    iconType;
        QString    tooltip;
        EditorMode mode;
        bool       checked;
    };
    const QList<ModeEntry> ldTools = {
        { "select", QT_TR_NOOP("Select / Move  [Esc]"),            Mode_Select,        true  },
        { "no",     QT_TR_NOOP("Normal Open Contact  -| |-"),       Mode_AddContact_NO, false },
        { "nc",     QT_TR_NOOP("Normal Closed Contact  -|/|-"),     Mode_AddContact_NC, false },
        { "pe",     QT_TR_NOOP("Rising Edge Contact  -|P|-"),       Mode_AddContact_P,  false },
        { "ne",     QT_TR_NOOP("Falling Edge Contact  -|N|-"),      Mode_AddContact_N,  false },
        { "coil",   QT_TR_NOOP("Output Coil  -( )-"),               Mode_AddCoil,       false },
        { "set",    QT_TR_NOOP("Set Coil  -(S)-"),                  Mode_AddCoil_S,     false },
        { "rst",    QT_TR_NOOP("Reset Coil  -(R)-"),                Mode_AddCoil_R,     false },
        { "coilP",  QT_TR_NOOP("Rising Edge Coil  -(P)-"),                 Mode_AddCoil_P,     false },
        { "coilN",  QT_TR_NOOP("Falling Edge Coil  -(N)-"),                 Mode_AddCoil_N,     false },
        { "fb",     QT_TR_NOOP("Function Block"),                   Mode_AddFuncBlock,  false },
        { "wire",   QT_TR_NOOP("Wire: click a port, add bends on the canvas, then click the target port.\nSpace changes direction · Backspace removes a bend · Esc cancels"), Mode_AddWire, false },
    };

    for (const auto& e : ldTools) {
        // 各子组之间插入分隔符（分隔符也要归入隐藏列表）
        if (e.mode == Mode_AddContact_N || e.mode == Mode_AddCoil_R ||
            e.mode == Mode_AddFuncBlock)
            m_ldToolActions << tb->addSeparator();

        QAction* act = tb->addAction(makeLdIcon(e.iconType), e.tooltip);
        act->setCheckable(true);
        act->setChecked(e.checked);
        modeGroup->addAction(act);
        m_ldModeActions[e.mode] = act;
        m_ldToolActions << act;
        connect(act, &QAction::triggered, [this, e](){
            if (m_scene) m_scene->setMode(e.mode);
        });
    }

    auto* variableMenu = new QMenu(QT_TR_NOOP("Variable Boxes"), this);
    const QStringList roles{QT_TR_NOOP("Input Variable / Constant"), QT_TR_NOOP("Output Variable"), QT_TR_NOOP("In-Out Variable"), QT_TR_NOOP("Connector"), QT_TR_NOOP("Continuation")};
    for (int i = 0; i < roles.size(); ++i) {
        const auto mode = static_cast<EditorMode>(Mode_AddInputVar + i);
        auto* action = variableMenu->addAction(roles[i]);
        action->setCheckable(true);
        modeGroup->addAction(action);
        m_ldModeActions[mode] = action;
        connect(action, &QAction::triggered, this, [this, mode] { if (m_scene) m_scene->setMode(mode); });
    }
    m_variableInsertAction = tb->addAction(QT_TR_NOOP("Variables and Connectors"));
    m_variableInsertAction->setMenu(variableMenu);
    m_ldToolActions << m_variableInsertAction;
    if (auto* button = qobject_cast<QToolButton*>(tb->widgetForAction(m_variableInsertAction))) {
        button->setPopupMode(QToolButton::InstantPopup);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    }

    auto* sfcMenu=new QMenu(QT_TR_NOOP("SFC Elements"),this);
    const QStringList sfcNames{QT_TR_NOOP("Step"),QT_TR_NOOP("Transition"),QT_TR_NOOP("Action Block"),QT_TR_NOOP("Jump"),QT_TR_NOOP("Selection Divergence"),QT_TR_NOOP("Selection Convergence"),QT_TR_NOOP("Simultaneous Divergence"),QT_TR_NOOP("Simultaneous Convergence")};
    for(int i=0;i<sfcNames.size();++i) {
        const auto mode=static_cast<EditorMode>(Mode_SfcStep+i);
        auto* action=sfcMenu->addAction(sfcNames[i]); action->setCheckable(true);
        modeGroup->addAction(action); m_ldModeActions[mode]=action;
        connect(action,&QAction::triggered,this,[this,mode]{if(m_scene) m_scene->setMode(mode);});
    }
    m_sfcInsertAction=tb->addAction(QIcon(":/images/SFC.png"),QT_TR_NOOP("SFC Elements"));
    m_sfcInsertAction->setMenu(sfcMenu); m_ldToolActions<<m_sfcInsertAction;
    if(auto* button=qobject_cast<QToolButton*>(tb->widgetForAction(m_sfcInsertAction))) {
        button->setPopupMode(QToolButton::InstantPopup); button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }

    // 初始状态：没有任何视图激活，先隐藏全部 LD 工具
    findChild<QMenu*>("insertMenu")->addActions(m_ldToolActions);
    for (QAction* a : m_ldToolActions) a->setVisible(false);
}

// ──────────────────────────────────────────────────────────────
// 工具栏状态同步（Escape 等触发 modeChanged 时调用）
// ──────────────────────────────────────────────────────────────
void MainWindow::onLdModeChanged(EditorMode mode)
{
    for (auto it = m_ldModeActions.begin(); it != m_ldModeActions.end(); ++it)
        it.value()->setChecked(it.key() == mode);
    if (mode >= Mode_SfcStep)
        statusBar()->showMessage(tr("Click to place an SFC element, double-click to edit, or press Esc to select."));
    else if (mode == Mode_AddWire)
        statusBar()->showMessage(tr("Wire: port → bends → target. Space changes direction, Backspace removes a bend, Esc or right-click cancels."));
    else if (mode == Mode_Select)
        statusBar()->showMessage(tr("Drag wire segments or square bends. Reconnect at round endpoints. Hold Alt for fine adjustments or right-click to reroute."), 10000);
}

// ============================================================
// 左侧停靠栏：项目树
// ============================================================
void MainWindow::setupProjectPanel()
{
    QDockWidget* dock = new QDockWidget(this);
    UiLanguage::bind(dock, [dock] { dock->setWindowTitle(tr("Project")); });
    dock->setObjectName("projectDock");
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);

    m_projectTree = new QTreeWidget();
    m_projectTree->setObjectName("projectTree");
    m_projectTree->setHeaderHidden(true);
    m_projectTree->setMinimumWidth(190);
    m_projectTree->setContextMenuPolicy(Qt::CustomContextMenu);

    connect(m_projectTree, &QTreeWidget::itemDoubleClicked,
            this, &MainWindow::onTreeDoubleClicked);
    connect(m_projectTree, &QTreeWidget::customContextMenuRequested,
            this, &MainWindow::onTreeContextMenu);

    m_projectTree->setStyle(new TreeBranchStyle());
    dock->setWidget(m_projectTree);
    addDockWidget(Qt::LeftDockWidgetArea, dock);
}

// ============================================================
// 右侧停靠栏：函数库 + 调试器
// ============================================================

void MainWindow::setupLibraryPanel()
{
    QDockWidget* dock = new QDockWidget(this);
    UiLanguage::bind(dock, [dock] { dock->setWindowTitle(tr("Library")); });
    dock->setObjectName("libraryDock");
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);

    m_libraryTabs = new QTabWidget();
    m_libraryTabs->setObjectName("libraryTabs");

    m_libraryPanel = new LibraryPanel;
    m_libraryTabs->addTab(m_libraryPanel, QString());
    connect(m_libraryPanel, &LibraryPanel::insertRequested, this, [this](const QString& name) {
        auto* sw = m_mdiArea->activeSubWindow();
        auto* pou = m_subWinPouMap.value(sw);
        if (!pou) {
            statusBar()->showMessage(tr("Open a POU first"), 3500);
            return;
        }
        if (auto* text = sw->findChild<LibraryTextEdit*>()) {
            text->insertBlock(name);
            return;
        }
        auto* scene = m_sceneMap.value(pou);
        auto* view = activeView();
        if (!scene || !view || scene->isReadOnly()) return;
        const auto def = BlockLibrary::lookup(name, m_project);
        const QSizeF size(FunctionBlockItem::BoxWidth + 2 * FunctionBlockItem::PortLineW,
                          FunctionBlockItem::HeaderH + 8 + FunctionBlockItem::PortRowH *
                          qMax(def.inputs.size(), def.outputs.size()));
        QRectF area(QPointF(), size);
        area.moveCenter(view->mapToScene(view->viewport()->rect().center()));
        // Make room for repeated inserts, including imported off-grid items.
        for (;;) {
            qreal bottom = area.top();
            for (auto* item : scene->items(area.adjusted(-6,-6,6,6)))
                if (dynamic_cast<BaseItem*>(item)) bottom = qMax(bottom, item->sceneBoundingRect().bottom()+16);
            if (bottom <= area.top()) break;
            area.moveTop(bottom);
        }
        if (scene->addFunctionBlock(name, area.topLeft()+QPointF(FunctionBlockItem::PortLineW, 0))) {
            scene->setSceneRect(scene->sceneRect().united(area.adjusted(-40,-40,40,40)));
            view->ensureVisible(area);
        } else statusBar()->showMessage(tr("Cannot insert this item into the current POU"), 3500);
    });

    auto* debuggerWidget = new QWidget;
    auto* debuggerLayout = new QVBoxLayout(debuggerWidget);
    debuggerLayout->setContentsMargins(6, 6, 6, 6);
    debuggerLayout->setSpacing(6);

    m_debugInstance=new QComboBox(debuggerWidget);
    connect(m_debugInstance,&QComboBox::currentIndexChanged,this,[this]{refreshGraphDebug(); refreshExecutionMarks();});
    debuggerLayout->addWidget(m_debugInstance);
    m_debuggerTable = new QTableWidget(0, 5, debuggerWidget);

    m_debuggerTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_debuggerTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_debuggerTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_debuggerTable->setContextMenuPolicy(Qt::CustomContextMenu);
    m_debuggerTable->setAlternatingRowColors(true);
    m_debuggerTable->verticalHeader()->setVisible(false);
    m_debuggerTable->verticalHeader()->setDefaultSectionSize(24);
    m_debuggerTable->horizontalHeader()->setStretchLastSection(false);
    // Size the other columns once per variable layout. ResizeToContents otherwise
    // measures the entire table repeatedly while a snapshot is being applied.
    m_debuggerTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    connect(m_debuggerTable, &QTableWidget::customContextMenuRequested,
            this, &MainWindow::showDebuggerContextMenu);

    auto* debuggerActions = new QHBoxLayout;
    auto* writeButton=caption<QPushButton>(QT_TR_NOOP("Write once"));
    connect(writeButton,&QPushButton::clicked,this,[this]{
        const auto name=selectedDebuggerVariable();if(name.isEmpty())return;
        for(const auto& v:m_lastDebugValues)if(v.name==name){
            bool ok;const auto text=QInputDialog::getText(this,tr("Write variable"),name+" ("+v.type+")",QLineEdit::Normal,DebugValue::text(v.value),&ok);if(!ok)return;
            const auto value=DebugValue::parse(v.type,text,&ok);if(!ok){statusBar()->showMessage(tr("Invalid or out-of-range value"),5000);return;}
            if(m_plcUri=="SIM://SmartSim" && m_smartSimWindow)m_smartSimWindow->submit([&] { return m_smartSimWindow->writeVariable(name,value); });
            else if(m_deviceDebug && m_project && !m_project->isDirty() && DebugSymbols::fingerprint(m_project)==m_deviceFingerprint)m_deviceDebug->writeVariable(name,value,false);
            return;
        }
    });debuggerActions->addWidget(writeButton);
    auto* forceButton = caption<QPushButton>(QT_TR_NOOP("Force"));
    auto* releaseButton = caption<QPushButton>(QT_TR_NOOP("Release"));
    for(auto* button:{writeButton,forceButton,releaseButton}){button->setProperty("debugCapability","symbolic");button->setEnabled(false);}
    writeButton->setObjectName("debugWrite");
    forceButton->setObjectName("debugForce");
    releaseButton->setObjectName("debugRelease");
    connect(forceButton, &QPushButton::clicked, this, &MainWindow::forceDebuggerVariable);
    connect(releaseButton, &QPushButton::clicked, this, &MainWindow::releaseDebuggerVariable);
    debuggerActions->addWidget(forceButton);
    debuggerActions->addWidget(releaseButton);
    debuggerActions->addStretch(1);

    debuggerLayout->addWidget(m_debuggerTable, 1);
    debuggerLayout->addLayout(debuggerActions);
    auto* controls=new QHBoxLayout;
    for(const auto& name:QStringList{QT_TR_NOOP("Pause"),QT_TR_NOOP("Step"),QT_TR_NOOP("Reset")}) {
        auto* button=new QPushButton;
        UiLanguage::bind(button, [button, name] {
            button->setText(name == "Step" ? tr("Single scan") : tr(name.toUtf8().constData()));
        });
        button->setProperty("debugCapability",name.toLower());button->setEnabled(false);controls->addWidget(button);
        connect(button,&QPushButton::clicked,this,[this,name]{
            if(m_plcUri=="SIM://SmartSim" && m_smartSimWindow){if(name=="Pause")m_smartSimWindow->submit([&] { return m_smartSimWindow->pauseProgram(); });else if(name=="Step")m_smartSimWindow->submit([&] { return m_smartSimWindow->stepProgram(); });else m_smartSimWindow->submit([&] { return m_smartSimWindow->resetProgram(); });}
            else requestDeviceControl(name.toLower());
        });
    }
    debuggerLayout->addLayout(controls);
    auto* execution = new QHBoxLayout;
    auto* breakpoint = caption<QPushButton>(QT_TR_NOOP("Breakpoint (F9)"));
    auto* instruction = caption<QPushButton>(QT_TR_NOOP("Instruction (F10)"));
    for (auto* button : {breakpoint, instruction}) {
        button->setProperty("debugCapability", "execution");
        button->setEnabled(false);
        execution->addWidget(button);
        auto* action = findChild<QAction*>(button==breakpoint ? "togglePoint" : "stepInstruction");
        connect(action, &QAction::triggered, button, &QPushButton::click);
    }
    m_pcLabel = new QLabel;
    execution->addWidget(m_pcLabel);
    debuggerLayout->addLayout(execution);
    connect(breakpoint, &QPushButton::clicked, this, &MainWindow::toggleUcodeBreakpoint);
    connect(instruction, &QPushButton::clicked, this, [this] {
        if (m_runState == PlcRunState::Running || currentUcodeImage().isEmpty()) {
            statusBar()->showMessage(tr("Pause the current UCODE program first."), 3000);
            return;
        }
        if (m_plcUri == "SIM://SmartSim" && m_smartSimWindow) m_smartSimWindow->submit([&] { return m_smartSimWindow->stepInstruction(); });
        else m_deviceDebug->stepInstruction();
    });
    auto* condition = caption<QPushButton>(QT_TR_NOOP("Pause when…"));
    condition->setProperty("debugCapability", "condition");
    condition->setEnabled(false);
    connect(condition, &QPushButton::clicked, this, [this] { configurePauseCondition(); });
    debuggerLayout->addWidget(condition);
    auto* conditional = caption<QPushButton>(QT_TR_NOOP("Conditional breakpoint (Shift+F9)"));
    conditional->setProperty("debugCapability", "frames");
    conditional->setEnabled(false);
    connect(conditional, &QPushButton::clicked, this, [this] { configurePauseCondition(true); });
    auto* shortcut = findChild<QAction*>("conditionalPoint");
    connect(shortcut, &QAction::triggered, conditional, &QPushButton::click);
    debuggerLayout->addWidget(conditional);
    m_registerLabel = new QLabel;
    m_registerLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    UiLanguage::bind(m_registerLabel, [this] {
        m_registerLabel->setText(tr("Suspended scan") + m_registerLabel->property("registers").toString());
    });
    m_registerLabel->hide();
    debuggerLayout->addWidget(m_registerLabel);
    m_callStack = new QComboBox;
    m_callStack->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_callStack->hide();
    UiLanguage::bind(m_callStack, [this] {
        m_callStack->setAccessibleName(tr("Call stack"));
        m_callStack->setToolTip(tr("Call stack"));
    });
    connect(m_callStack, &QComboBox::activated, this, [this](int row) {
        jumpToUcodeDiagnostic(m_callStack->itemData(row).toString());
    });
    debuggerLayout->addWidget(m_callStack);
    m_traceView=new DebugTraceView(debuggerWidget);debuggerLayout->addWidget(m_traceView);
    connect(m_debuggerTable,&QTableWidget::itemSelectionChanged,this,[this]{
        updateEditButtons();
        if (m_watched.isEmpty()) refreshTraces();
    });

    m_libraryTabs->addTab(debuggerWidget, {});
    setupWatch();
    UiLanguage::bind(m_libraryTabs, [this] {
        m_libraryTabs->setTabText(0, tr("Library"));
        m_libraryTabs->setTabText(1, tr("Debugger"));
        m_debugInstance->setToolTip(tr("Program / function block instance displayed on graphical editors"));
        m_debuggerTable->setHorizontalHeaderLabels({tr("Name"), tr("Type"), tr("Value"), tr("Forced"), tr("Sim I/O")});
        m_traceView->update();
    });
    m_libraryTabs->tabBar()->setExpanding(false);  // 让标签页左对齐
    m_libraryTabs->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

    dock->setWidget(m_libraryTabs);
    dock->setMinimumWidth(190);
    addDockWidget(Qt::RightDockWidgetArea, dock);
    resizeDocks({dock}, {320}, Qt::Horizontal);
}

// ============================================================
// 底部停靠栏：Search | Console | PLC Log
// ============================================================
void MainWindow::setupConsolePanel()
{
    QDockWidget* dock = new QDockWidget(this);
    UiLanguage::bind(dock, [dock] { dock->setWindowTitle(tr("Console")); });
    dock->setObjectName("consoleDock");
    dock->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);

    m_consoleTabs = new QTabWidget();
    m_consoleTabs->setObjectName("consoleTabs");
    m_consoleTabs->tabBar()->setExpanding(false);  // 标签页左对齐，不拉伸填满

    // Search
    QWidget* searchWidget = new QWidget();
    QHBoxLayout* searchLay = new QHBoxLayout(searchWidget);
    searchLay->addWidget(caption<QLabel>(QT_TR_NOOP("Find:")));
    searchLay->addWidget(new QLineEdit(), 1);
    searchLay->addWidget(caption<QPushButton>(QT_TR_NOOP("Find")));
    searchLay->addStretch();
    m_consoleTabs->addTab(searchWidget, {});

    // Console
    m_consoleEdit = new QPlainTextEdit();
    m_consoleEdit->setObjectName("consoleEdit");
    m_consoleEdit->setReadOnly(true);
    m_consoleEdit->viewport()->installEventFilter(this);
    UiLanguage::bind(m_consoleEdit, [this] {
        UcodeDiagnostics::retranslate(m_consoleEdit);
        m_consoleEdit->setToolTip(tr("Double-click a UCODE diagnostic to locate its source."));
    });
    m_consoleEdit->setFont(QFont("Courier New", 9));
    m_consoleTabs->addTab(m_consoleEdit, {});

    // PLC Log
    m_plcLogEdit = new QPlainTextEdit();
    m_plcLogEdit->setReadOnly(true);
    m_plcLogEdit->viewport()->installEventFilter(this);
    UiLanguage::bind(m_plcLogEdit, [this] {
        m_plcLogEdit->setToolTip(tr("Double-click a UCODE diagnostic to locate its source."));
    });
    m_plcLogEdit->setFont(QFont("Courier New", 9));
    m_plcLogEdit->setMaximumBlockCount(500);
    m_consoleTabs->addTab(m_plcLogEdit, {});
    UiLanguage::bind(m_consoleTabs, [this] {
        m_consoleTabs->setTabText(0, tr("Search"));
        m_consoleTabs->setTabText(1, tr("Console"));
        m_consoleTabs->setTabText(2, tr("PLC Log"));
    });

    dock->setWidget(m_consoleTabs);
    addDockWidget(Qt::BottomDockWidgetArea, dock);
    resizeDocks({dock}, {160}, Qt::Vertical);

    // 底部面板只占中央区域，不延伸到左/右停靠栏下方
    setCorner(Qt::BottomLeftCorner,  Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);
}

// ============================================================
// 中央区域：MDI 多子窗口编辑区（标签页视图）
// ============================================================
void MainWindow::setupCentralArea()
{
    m_mdiArea = new QMdiArea();
    m_mdiArea->setObjectName("mdiArea");
    m_mdiArea->setViewMode(QMdiArea::TabbedView);
    m_mdiArea->setTabsClosable(true);
    m_mdiArea->setTabsMovable(true);
    m_mdiArea->setDocumentMode(true);  // 去掉子窗口边框，纯标签外观

    // 激活不同子窗口时：同步 m_scene，并根据视图类型显示/隐藏 LD 工具栏
    connect(m_mdiArea, &QMdiArea::subWindowActivated,
            this, [this](QMdiSubWindow* sw) {
        if (sw && (!m_breakpoints.isEmpty() || !m_conditionalPoints.isEmpty())) refreshExecutionMarks();
        // 断开旧的 canUndo/canRedo 连接
        QObject::disconnect(m_undoConn);
        QObject::disconnect(m_redoConn);

        if (!sw) {
            m_scene = nullptr;
            for (QAction* a : m_ldToolActions) a->setVisible(false);
            m_aUndo->setEnabled(false);
            m_aRedo->setEnabled(false);
            return;
        }
        PouModel* pou = m_subWinPouMap.value(sw, nullptr);
        m_scene = pou ? m_sceneMap.value(pou, nullptr) : nullptr;

        // 图形语言（LD / FBD / SFC）显示 LD 工具栏，文本语言（ST / IL）隐藏
        const bool isGraphical = pou &&
            (pou->language == PouLanguage::LD  ||
             pou->language == PouLanguage::FBD ||
             pou->language == PouLanguage::SFC) && m_scene && !m_scene->isReadOnly();
        for (QAction* a : m_ldToolActions) a->setVisible(isGraphical);
        const bool sfc=isGraphical && m_scene->isSfc();
        for(auto it=m_ldModeActions.begin();it!=m_ldModeActions.end();++it)
            it.value()->setVisible(isGraphical && (it.key()==Mode_Select || it.key()==Mode_AddWire ||
                (sfc ? (it.key()<=Mode_AddContact_N || it.key()>=Mode_SfcStep) : it.key()<Mode_SfcStep)));
        m_variableInsertAction->setVisible(isGraphical && !sfc);
        if(m_sfcInsertAction) m_sfcInsertAction->setVisible(sfc);

        // 根据视图类型连接 Undo/Redo 使能信号
        if (isGraphical && m_scene) {
            QUndoStack* us = m_scene->undoStack();
            m_aUndo->setEnabled(us->canUndo());
            m_aRedo->setEnabled(us->canRedo());
            m_undoConn = connect(us, &QUndoStack::canUndoChanged, m_aUndo, &QAction::setEnabled);
            m_redoConn = connect(us, &QUndoStack::canRedoChanged, m_aRedo, &QAction::setEnabled);
        } else {
            // 文本编辑器：始终启用（QPlainTextEdit 内建 undo/redo）
            m_aUndo->setEnabled(true);
            m_aRedo->setEnabled(true);
        }
    });

    setCentralWidget(m_mdiArea);
}

// ============================================================
// 重建项目树
// ============================================================
void MainWindow::rebuildProjectTree()
{
    m_projectTree->clear();

    if (!m_project) return;

    auto* root = new QTreeWidgetItem(m_projectTree,
                                      QStringList{m_project->projectName});
    root->setIcon(0, QIcon(":/images/PROJECT.png"));
    root->setData(0, Qt::UserRole, QString("project-root"));  // 标记根节点
    root->setExpanded(true);

    // 语言图标映射
    static const QMap<PouLanguage, QString> s_langIcon = {
        { PouLanguage::LD,  ":/images/LD.png"  },
        { PouLanguage::ST,  ":/images/ST.png"  },
        { PouLanguage::IL,  ":/images/IL.png"  },
        { PouLanguage::FBD, ":/images/FBD.png" },
        { PouLanguage::SFC, ":/images/SFC.png" },
    };

    auto addPouItem = [&](QTreeWidgetItem* parent, PouModel* pou) {
        auto* item = new QTreeWidgetItem(parent, QStringList{pou->name});
        item->setIcon(0, QIcon(s_langIcon.value(pou->language, ":/images/Unknown.png")));
        item->setData(0, Qt::UserRole, QVariant::fromValue(static_cast<void*>(pou)));
    };

    // 三次遍历，按 Beremiz 惯例排列：Function → Function Blocks（分组）→ Program
    // Pass 1: Functions（直接挂根节点）
    for (PouModel* pou : m_project->pous)
        if (pou->pouType == PouType::Function)
            addPouItem(root, pou);

    // Pass 2: Function Blocks（放入可折叠子分组）
    QTreeWidgetItem* fbGroup = nullptr;
    for (PouModel* pou : m_project->pous) {
        if (pou->pouType != PouType::FunctionBlock) continue;
        if (!fbGroup) {
            fbGroup = new QTreeWidgetItem(root, QStringList{tr("Function Blocks")});
            fbGroup->setData(0, Qt::UserRole, "fb-group");
            fbGroup->setIcon(0, QIcon(":/images/FOLDER.png"));
            fbGroup->setExpanded(true);
        }
        addPouItem(fbGroup, pou);
    }

    // Pass 3: Programs（直接挂根节点）
    for (PouModel* pou : m_project->pous)
        if (pou->pouType == PouType::Program)
            addPouItem(root, pou);

    m_projectTree->expandAll();
}

// ============================================================
// 双击树节点 → 打开对应标签页
// ============================================================
void MainWindow::onTreeDoubleClicked(QTreeWidgetItem* item, int /*column*/)
{
    if (!item) return;

    // 项目根节点 → 打开项目属性面板
    if (item->data(0, Qt::UserRole).toString() == "project-root") {
        openProjectProperties();
        return;
    }

    void* ptr = item->data(0, Qt::UserRole).value<void*>();
    if (!ptr) return;
    openPouTab(static_cast<PouModel*>(ptr));
}

// ============================================================
// 右键菜单 → 添加 POU
// ============================================================
void MainWindow::onTreeContextMenu(const QPoint& pos)
{
    QMenu menu(this);
    QAction* addAct = menu.addAction(tr("Add POU..."));
    auto* item=m_projectTree->itemAt(pos);
    auto* selected=item ? static_cast<PouModel*>(item->data(0,Qt::UserRole).value<void*>()) : nullptr;
    auto* rename=selected ? menu.addAction(tr("Rename symbol...")) : nullptr;
    if (item && item->data(0,Qt::UserRole).toString()=="project-root") {
        menu.addSeparator();
        menu.addAction(findChild<QAction*>("resourcePropertiesAction"));
    }
    auto* action=menu.exec(m_projectTree->viewport()->mapToGlobal(pos));
    if (action && action==rename) renameSymbol(selected);
    if (action==addAct) addPouDialog();
}

void MainWindow::addPouDialog()
{
    if (!m_project) return;

    // 对话框：输入名称 / 选择类型 / 选择语言
    QDialog dlg(this);
    dlg.setWindowTitle(tr("New POU"));
    dlg.setFixedWidth(300);

    QFormLayout form(&dlg);

    QLineEdit nameEdit;
    nameEdit.setPlaceholderText(tr("e.g. MyCounter"));
    form.addRow(tr("Name:"), &nameEdit);

    QComboBox typeCombo;
    typeCombo.addItems({tr("Function Block"), tr("Program"), tr("Function")});
    form.addRow(tr("Type:"), &typeCombo);

    QComboBox langCombo;
    langCombo.addItems({"LD", "ST", "IL", "FBD", "SFC"});
    form.addRow(tr("Language:"), &langCombo);

    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                              Qt::Horizontal, &dlg);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return;

    const QString name = nameEdit.text().trimmed();
    if (name.isEmpty()) return;
    if (m_project->pouNameExists(name) || !BlockLibrary::lookup(name, m_project).name.isEmpty()) {
        QMessageBox::warning(this, tr("Error"),
            tr("A POU or library entry named \"%1\" already exists.").arg(name));
        return;
    }

    const QStringList typeStr = {"functionBlock", "program", "function"};
    PouType  type = PouModel::typeFromString(typeStr[typeCombo.currentIndex()]);
    PouLanguage lang = PouModel::langFromString(langCombo.currentText());

    PouModel* pou = m_project->addPou(name, type, lang);
    rebuildProjectTree();
    openPouTab(pou);
}

// ============================================================
// 打开 / 切换到某个 POU 的子窗口
// ============================================================
void MainWindow::openPouTab(PouModel* pou)
{
    if (!pou) return;

    // 如果已经打开，直接激活
    for (QMdiSubWindow* sw : m_mdiArea->subWindowList()) {
        if (m_subWinPouMap.value(sw) == pou) {
            m_mdiArea->setActiveSubWindow(sw);
            return;
        }
    }

    // 新建子窗口
    QWidget* editor = createPouEditorWidget(pou);

    QMdiSubWindow* sw = m_mdiArea->addSubWindow(editor);
    sw->setAttribute(Qt::WA_DeleteOnClose);
    sw->setWindowTitle(QString("[%1]  %2")
        .arg(PouModel::langToString(pou->language))
        .arg(pou->name));

    m_subWinPouMap[sw] = pou;

    // 子窗口销毁时清理映射
    connect(sw, &QObject::destroyed, this, [this, sw]() {
        m_subWinPouMap.remove(sw);
    });

    sw->show();
}

// ============================================================
// 关闭所有 POU 子窗口（新建 / 打开项目时调用）
// ============================================================
void MainWindow::closeAllPouTabs()
{
    if(m_deviceDebug)m_deviceDebug->disconnectDevice();
    m_debugManifest={};m_deviceHistory={};
    invalidateBuild();
    // 先断开 destroyed 信号，避免在 closeAllSubWindows 过程中迭代器失效
    for (QMdiSubWindow* sw : m_mdiArea->subWindowList())
        sw->disconnect(this);

    m_subWinPouMap.clear();
    m_projPropSubWin = nullptr;
    if (m_smartSimWindow) {
        delete m_smartSimWindow;
        m_smartSimWindow = nullptr;
    }
    m_plcUri.clear();
    m_activePlc.clear();
    m_scene = nullptr;
    m_mdiArea->closeAllSubWindows();
}

// ============================================================
// PC 仿真面板（单例）
// ============================================================
void MainWindow::openSmartSim()
{
    if (!m_project) {
        QMessageBox::warning(this, "SmartSim", tr("Please create or open a project first."));
        return;
    }
    if (m_project->filePath.isEmpty()) {
        QMessageBox::warning(this, "SmartSim", tr("Please save the project before starting simulation."));
        return;
    }

    if (!m_projectManager->saveProject()) {
        statusBar()->showMessage(tr("Save failed or cancelled; operation stopped."), 5000);
        return;
    }

    if (!m_smartSimWindow) createSmartSimWindow();

    if (m_libraryTabs && m_debuggerTable)
        m_libraryTabs->setCurrentWidget(m_debuggerTable->parentWidget());
    if (m_consoleTabs && m_plcLogEdit)
        m_consoleTabs->setCurrentWidget(m_plcLogEdit);
    syncSimIoMappings();

    m_smartSimWindow->show();
    m_smartSimWindow->raise();
    m_smartSimWindow->activateWindow();

    // The local panel is available before a program has been downloaded.
    // Raising an existing panel must not reset a running session or take over a device.
    if (m_connState == PlcConnState::Disconnected) {
        m_plcUri = "SIM://SmartSim";
        setPlcConnState(PlcConnState::Connected);
        setPlcRunState(PlcRunState::Stopped);
        statusBar()->showMessage(tr("Connected to SmartSim. Download a program to run."), 3000);
    }
}

void MainWindow::createSmartSimWindow()
{
    m_smartSimWindow = new SmartSimWidget(m_project);
    m_smartSimWindow->setAttribute(Qt::WA_DeleteOnClose);
    m_smartSimWindow->setWindowFlag(Qt::WindowMaximizeButtonHint, false);
    UiLanguage::bind(m_smartSimWindow, [sim = m_smartSimWindow] { sim->setWindowTitle(tr("SmartSim - PC PLC Simulation")); });
    m_smartSimWindow->setFixedSize(820, 560);

    connect(m_smartSimWindow, &SmartSimWidget::executionPosition, this,
            [this](int reason, int pc, const QList<int>& points,
                   const QList<int>& conditional, quint32 acc, quint64 wide) {
        if (m_plcUri == "SIM://SmartSim") showExecution(reason, pc, points, conditional, acc, wide);
    });
    connect(m_smartSimWindow,&SmartSimWidget::debugValidityChanged,this,[this](bool valid,const QString& reason){
        if (m_plcUri != "SIM://SmartSim") return;
        m_plcControls->setEnabled(valid && m_connState == PlcConnState::Connected);
        setDebugCapabilities(valid, valid, valid, valid);
        if(!valid){updateDebuggerValues({});appendPlcLog(reason);}
    });
    connect(m_smartSimWindow, &SmartSimWidget::debugValuesChanged,
            this, &MainWindow::updateDebuggerValues);
    connect(m_smartSimWindow,&SmartSimWidget::traceUpdated,m_traceView,&DebugTraceView::setSamples);
    connect(m_smartSimWindow, &SmartSimWidget::simulationEvent,
            this, &MainWindow::appendPlcLog);
    connect(m_smartSimWindow, &SmartSimWidget::simulationConnectionChanged,
            this, [this](bool connected) {
        if (connected) {
            refreshDebugInstances(m_smartSimWindow->debugSymbols());
            m_plcUri = "SIM://SmartSim";
            setPlcConnState(PlcConnState::Connected);
            setPlcRunState(PlcRunState::Stopped);
            statusBar()->showMessage(tr("Connected to SmartSim."), 3000);
        } else if (m_plcUri == "SIM://SmartSim") {
            updateDebuggerValues({});
            setPlcConnState(PlcConnState::Disconnected);
            statusBar()->showMessage(tr("SmartSim disconnected. Download to reconnect."), 3000);
        }
    });
    connect(m_smartSimWindow, &SmartSimWidget::simulationRunStateChanged,
            this, [this](const QString& state) {
        if (m_plcUri != "SIM://SmartSim")
            return;
        if (state == "Running")
            setPlcRunState(PlcRunState::Running);
        else if (state == "Paused")
            setPlcRunState(PlcRunState::Paused);
        else if (state == "Stopped")
            setPlcRunState(PlcRunState::Stopped);
    });

    connect(m_smartSimWindow, &QObject::destroyed, this, [this] {
        if (m_plcUri == "SIM://SmartSim") {
            m_plcUri.clear();
            setPlcConnState(PlcConnState::Disconnected);
            updateDebuggerValues({});
            statusBar()->showMessage(tr("SmartSim disconnected."), 3000);
        }
        m_smartSimWindow = nullptr;
    });
}

void MainWindow::updateDebuggerValues(const QVector<SimDebugValue>& vars)
{
    if (!m_debuggerTable)
        return;

    const QSignalBlocker blocker(m_debuggerTable);
    m_lastDebugValues = vars;
    updateWatch();
    const QString selected = selectedDebuggerVariable();
    bool layoutChanged = m_debuggerTable->rowCount() != vars.size();
    if (layoutChanged) m_debuggerTable->setRowCount(vars.size());

    int selectedRow = -1;
    for (int row = 0; row < vars.size(); ++row) {
        const auto& var = vars[row];
        const auto background = var.forced ? QBrush(QColor("#fff4bf")) : QBrush();
        const auto setCell = [&](int column, const QString& text, Qt::Alignment alignment) {
            auto* item = m_debuggerTable->item(row, column);
            if (!item) {
                item = new QTableWidgetItem;
                item->setFlags(item->flags() & ~Qt::ItemIsEditable);
                item->setTextAlignment(alignment);
                m_debuggerTable->setItem(row, column, item);
            }
            if (item->text() != text) {
                if (column != 2) layoutChanged = true;
                item->setText(text);
                item->setToolTip(text);
            }
            if (item->background() != background) item->setBackground(background);
        };
        setCell(0, var.name, Qt::AlignLeft | Qt::AlignVCenter);
        setCell(1, var.type, Qt::AlignCenter);
        setCell(2, var.value.isValid() ? debugValueText(var.value) : tr("Not sampled — select to watch"),
                Qt::AlignRight | Qt::AlignVCenter);
        setCell(3, var.value.isValid() ? (var.forced ? tr("Yes") : tr("No")) : "—", Qt::AlignCenter);
        setCell(4, simIoRoleForVariable(var.name), Qt::AlignCenter);
        if (var.name == selected) selectedRow = row;
    }
    if (layoutChanged && !vars.isEmpty()) {
        for (int column = 1; column < 5; ++column) m_debuggerTable->resizeColumnToContents(column);
        m_debuggerTable->setColumnWidth(2, qBound(72, m_debuggerTable->columnWidth(2), 160));
    }

    if (selectedRow >= 0) {
        if (m_debuggerTable->currentRow() != selectedRow) m_debuggerTable->selectRow(selectedRow);
    }
    else if (m_debuggerTable->rowCount() > 0 && m_debuggerTable->currentRow() < 0) {
        m_debuggerTable->selectRow(0);
        refreshTraces();
    }
    updateEditButtons();
    if(vars.isEmpty()){if(m_traceView)m_traceView->setSamples({});m_deviceHistory={};}
    else if(m_plcUri!="SIM://SmartSim" && m_traceView && !m_deviceDebug->showingFrame()) {
        QJsonArray values;for(const auto& v:vars)if(v.value.isValid())values.append(QJsonObject{{"name",v.name},{"value",QJsonValue::fromVariant(v.value)}});
        if(m_deviceDebug && m_deviceDebug->coherentSnapshots() && !m_deviceHistory.isEmpty() && m_deviceHistory.last().toObject()["timeNs"].toString().toULongLong()>m_deviceDebug->snapshotTimeNs())m_deviceHistory={};
        const auto timestamp = QString::number(m_deviceDebug && m_deviceDebug->coherentSnapshots()
            ? m_deviceDebug->snapshotTimeNs() : quint64(QDateTime::currentMSecsSinceEpoch())*1000000);
        if (!m_deviceHistory.isEmpty() && m_deviceHistory.last().toObject()["timeNs"].toString() == timestamp)
            m_deviceHistory.removeLast();
        m_deviceHistory.append(QJsonObject{{"timeNs", timestamp}, {"vars", values}});
        if (m_deviceHistory.size() > 256) m_deviceHistory.removeFirst();
        m_traceView->setSamples(m_deviceHistory);
    }
    refreshGraphDebug();
}

void MainWindow::appendPlcLog(const QString& message)
{
    if (!m_plcLogEdit)
        return;

    m_plcLogEdit->appendPlainText(message);
    if (message.contains("UCODE PC=")) {
        auto* location = new UcodeLogLocation;
        location->sourceHash = m_ucodeSourceHash;
        m_plcLogEdit->document()->lastBlock().setUserData(location);
    }
    m_plcLogEdit->ensureCursorVisible();
}

QString MainWindow::selectedDebuggerVariable() const
{
    if (!m_debuggerTable)
        return QString();

    const int row = m_debuggerTable->currentRow();
    if (row < 0)
        return QString();

    QTableWidgetItem* item = m_debuggerTable->item(row, 0);
    return item ? item->text() : QString();
}

void MainWindow::forceDebuggerVariable()
{
    if ((!m_smartSimWindow && !m_deviceDebug) || !m_debuggerTable)
        return;

    const int row = m_debuggerTable->currentRow();
    if (row < 0)
        return;

    QTableWidgetItem* nameItem = m_debuggerTable->item(row, 0);
    QTableWidgetItem* typeItem = m_debuggerTable->item(row, 1);
    QTableWidgetItem* valueItem = m_debuggerTable->item(row, 2);
    if (!nameItem || !typeItem || !valueItem)
        return;

    const QString selectedName = nameItem->text();
    const QString selectedType = typeItem->text();
    const QString selectedValue = valueItem->text();

    bool accepted = false;
    const QString text = QInputDialog::getText(
        this,
        tr("Force Variable"),
        tr("Force %1 (%2)").arg(selectedName, selectedType),
        QLineEdit::Normal,
        selectedValue,
        &accepted);
    if (!accepted)
        return;

    bool parsed = false;
    const QVariant value = parseDebugForceValue(selectedType, text, &parsed);
    if (!parsed) {
        appendPlcLog(tr("Invalid force value for %1.").arg(selectedName));
        return;
    }

    const QString requestedName = selectedName;
    const QString targetName = debuggerForceTarget(requestedName);
    if (targetName != requestedName) {
        appendPlcLog(tr("Redirect force %1 -> %2.").arg(requestedName, targetName));
    }

    if(m_plcUri=="SIM://SmartSim" && m_smartSimWindow)m_smartSimWindow->submit([&] { return m_smartSimWindow->forceVariable(targetName,value); });
    else if(m_deviceDebug && m_project && !m_project->isDirty() && DebugSymbols::fingerprint(m_project)==m_deviceFingerprint)m_deviceDebug->writeVariable(targetName,value,true);
}

void MainWindow::releaseDebuggerVariable()
{

    const QString name = selectedDebuggerVariable();
    if (name.isEmpty())
        return;

    const QString targetName = debuggerForceTarget(name);
    if (targetName != name)
        appendPlcLog(tr("Redirect release %1 -> %2.").arg(name, targetName));

    if(m_plcUri=="SIM://SmartSim" && m_smartSimWindow)m_smartSimWindow->submit([&] { return m_smartSimWindow->releaseVariable(targetName); });
    else if(m_deviceDebug && m_project && !m_project->isDirty() && DebugSymbols::fingerprint(m_project)==m_deviceFingerprint)m_deviceDebug->releaseVariable(targetName);
}

QString MainWindow::debuggerForceTarget(const QString& name) const {return name;}

void MainWindow::showDebuggerContextMenu(const QPoint& pos)
{
    if (!m_debuggerTable)
        return;

    const QModelIndex index = m_debuggerTable->indexAt(pos);
    if (!index.isValid())
        return;

    m_debuggerTable->selectRow(index.row());
    const QString name = selectedDebuggerVariable();
    if (name.isEmpty())
        return;

    QMenu menu(this);
    const auto var = m_lastDebugValues.value(index.row());
    const bool digital = var.type == "BOOL";
    const bool analog = QStringList{"INT","DINT","SINT","LINT","UINT","UDINT","USINT","ULINT","REAL","LREAL"}.contains(var.type);
    auto addChannelMenu = [this, &menu, &var, digital, analog](const QString& role, int count) {
        QMenu* channelMenu = menu.addMenu(tr("Add to SmartSim %1").arg(role));
        channelMenu->setEnabled((role.startsWith('D') ? digital : analog) &&
                                (!role.endsWith('I') || var.forceable));
        for (int i = 0; i < count; ++i) {
            channelMenu->addAction(QString("%1%2").arg(role).arg(i), this, [this, role, i] {
                addDebuggerVariableToSimIo(role, i);
            });
        }
    };
    addChannelMenu("DI", 16);
    addChannelMenu("DO", 16);
    addChannelMenu("AI", 4);
    addChannelMenu("AO", 4);
    menu.addSeparator();
    menu.addAction(tr("Remove from SmartSim I/O"), this, &MainWindow::removeDebuggerVariableFromSimIo);
    menu.exec(m_debuggerTable->viewport()->mapToGlobal(pos));
}

void MainWindow::addDebuggerVariableToSimIo(const QString& role, int index)
{
    const QString name = selectedDebuggerVariable();
    if (name.isEmpty())
        return;

    auto removeFrom = [&name](QStringList& list) {
        for (QString& item : list) {
            if (item == name)
                item.clear();
        }
    };
    removeFrom(m_simDiVars);
    removeFrom(m_simDoVars);
    removeFrom(m_simAiVars);
    removeFrom(m_simAoVars);

    QStringList* target = nullptr;
    if (role == "DI")
        target = &m_simDiVars;
    else if (role == "DO")
        target = &m_simDoVars;
    else if (role == "AI")
        target = &m_simAiVars;
    else if (role == "AO")
        target = &m_simAoVars;

    if (!target || index < 0 || index >= target->size())
        return;

    (*target)[index] = name;

    appendPlcLog(tr("Mapped %1 to SmartSim %2%3.").arg(name, role).arg(index));
    syncSimIoMappings();
    updateDebuggerValues(m_lastDebugValues);
}

void MainWindow::removeDebuggerVariableFromSimIo()
{
    const QString name = selectedDebuggerVariable();
    if (name.isEmpty())
        return;

    auto removeFrom = [&name](QStringList& list) {
        for (QString& item : list) {
            if (item == name)
                item.clear();
        }
    };
    removeFrom(m_simDiVars);
    removeFrom(m_simDoVars);
    removeFrom(m_simAiVars);
    removeFrom(m_simAoVars);

    appendPlcLog(tr("Removed %1 from SmartSim I/O.").arg(name));
    syncSimIoMappings();
    updateDebuggerValues(m_lastDebugValues);
}

void MainWindow::syncSimIoMappings()
{
    if (!m_smartSimWindow)
        return;

    m_smartSimWindow->setIoMappings(m_simDiVars, m_simDoVars, m_simAiVars, m_simAoVars);
}

QString MainWindow::simIoRoleForVariable(const QString& name) const
{
    const int di = m_simDiVars.indexOf(name);
    if (di >= 0)
        return QString("DI%1").arg(di);
    const int dout = m_simDoVars.indexOf(name);
    if (dout >= 0)
        return QString("DO%1").arg(dout);
    const int ai = m_simAiVars.indexOf(name);
    if (ai >= 0)
        return QString("AI%1").arg(ai);
    const int ao = m_simAoVars.indexOf(name);
    if (ao >= 0)
        return QString("AO%1").arg(ao);
    return QString();
}

// ============================================================
// 项目属性面板（单例）
// ============================================================
void MainWindow::openProjectProperties()
{
    if (!m_project) return;

    // 若已打开则激活
    if (m_projPropSubWin) {
        m_mdiArea->setActiveSubWindow(m_projPropSubWin);
        return;
    }

    QWidget* w = createProjectPropertiesWidget();
    m_projPropSubWin = m_mdiArea->addSubWindow(w);
    m_projPropSubWin->setWindowTitle(
        tr("Project — %1").arg(m_project->projectName));
    m_projPropSubWin->setWindowIcon(QIcon(":/images/PROJECT.png"));
    m_projPropSubWin->setAttribute(Qt::WA_DeleteOnClose);
    m_projPropSubWin->resize(480, 560);
    m_projPropSubWin->show();

    // 关闭时清空指针
    connect(m_projPropSubWin, &QObject::destroyed, this,
            [this]{ m_projPropSubWin = nullptr; });
}

QWidget* MainWindow::createProjectPropertiesWidget()
{
    auto* w      = new QWidget();
    auto* topLay = new QVBoxLayout(w);
    topLay->setContentsMargins(12, 12, 12, 12);
    topLay->setSpacing(10);

    // ── Project Properties ────────────────────────────────────
    auto* projGroup = new QGroupBox;
    UiLanguage::bind(projGroup, [projGroup] { projGroup->setTitle(tr("Project Properties")); });
    auto* projForm  = new QFormLayout(projGroup);
    projForm->setContentsMargins(8, 10, 8, 10);
    projForm->setSpacing(6);

    auto* nameEdit    = new QLineEdit(m_project->projectName);
    auto* authorEdit  = new QLineEdit(m_project->author);
    auto* compEdit    = new QLineEdit(m_project->companyName);
    auto* verEdit     = new QLineEdit(m_project->productVersion);
    auto* descEdit    = new QPlainTextEdit(m_project->description);
    descEdit->setFixedHeight(68);
    auto* createdLbl  = new QLabel(m_project->creationDateTime);
    auto* modLbl      = new QLabel(m_project->modificationDateTime);
    for (auto* label : {createdLbl, modLbl})
        if (label->text().isEmpty()) UiLanguage::bind(label, [label] { label->setText(tr("Unknown")); });
    createdLbl->setStyleSheet("color:#666;");
    modLbl->setStyleSheet("color:#666;");

    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Project Name:")),  nameEdit);
    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Author:")),        authorEdit);
    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Company:")),       compEdit);
    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Version:")),       verEdit);
    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Description:")),   descEdit);
    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Created:")),       createdLbl);
    projForm->addRow(caption<QLabel>(QT_TR_NOOP("Last Modified:")), modLbl);

    // ── Build ────────────────────────────────────────────────
    auto* buildGroup = new QGroupBox;
    UiLanguage::bind(buildGroup, [buildGroup] { buildGroup->setTitle(tr("Build")); });
    auto* buildForm  = new QFormLayout(buildGroup);
    buildForm->setContentsMargins(8, 10, 8, 10);
    buildForm->setSpacing(6);

    // ── Driver 下拉列表（从 drivers 目录动态枚举）───────────────
    auto* driverCombo = new QComboBox();
    driverCombo->addItem(QString(), QString());
    UiLanguage::bind(driverCombo, [driverCombo] { driverCombo->setItemText(0, tr("(auto — by Target Type)")); });  // 空 = 自动
    driverCombo->setObjectName("projectDriver");
    DriverModes::addDrivers(*driverCombo);
    if (driverCombo->findData(m_project->driver) < 0)
        driverCombo->addItem(tr("%1 (unavailable)").arg(m_project->driver), m_project->driver);
    driverCombo->setCurrentIndex(driverCombo->findData(m_project->driver));

    auto* modeCombo = new QComboBox();
    modeCombo->setObjectName("projectBuildMode");
    auto refreshModeCombo = [this, modeCombo](const QString& driverName, bool changed = false) {
        const QSignalBlocker blocker(modeCombo);
        const auto driver = DriverModes::read(DriverModes::directory(driverName, m_project->targetType));
        const auto modes = DriverModes::supported(driver);
        modeCombo->clear();
        modeCombo->addItems(modes);
        if (changed && !modes.isEmpty() && !modes.contains(m_project->mode))
            m_project->mode = DriverModes::preferred(driver);
        if (modes.contains(m_project->mode)) {
            modeCombo->setCurrentText(m_project->mode);
            modeCombo->setEnabled(modes.size() > 1);
        } else {
            // Opening old settings must never silently replace an unavailable saved mode.
            modeCombo->addItem(tr("%1 (unavailable)").arg(m_project->mode));
            modeCombo->setCurrentIndex(modes.size());
            auto* model = qobject_cast<QStandardItemModel*>(modeCombo->model());
            if (model) model->item(modes.size())->setEnabled(false);
            modeCombo->setEnabled(!modes.isEmpty());
        }
    };
    refreshModeCombo(m_project->driver);

    auto* targetCombo  = new QComboBox();
    targetCombo->setObjectName("projectTarget");
    targetCombo->addItems({"Linux", "Mac", "Windows", "Embedded"});
    targetCombo->setCurrentText(m_project->targetType);
    auto* compilerEdit = new QLineEdit(m_project->compiler);
    auto* cflagsEdit   = new QLineEdit(m_project->cflags);
    auto* linkerEdit   = new QLineEdit(m_project->linker);
    auto* ldflagsEdit  = new QLineEdit(m_project->ldflags);

    auto* plcSelection = new QComboBox;
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("PLC connection:")), plcSelection);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("Driver:")), driverCombo);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("Mode:")),   modeCombo);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("Target Type:")), targetCombo);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("Compiler:")),    compilerEdit);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("CFLAGS:")),      cflagsEdit);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("Linker:")),      linkerEdit);
    buildForm->addRow(caption<QLabel>(QT_TR_NOOP("LDFLAGS:")),     ldflagsEdit);

    topLay->addWidget(projGroup);
    topLay->addWidget(buildGroup);
    auto* schedule = caption<QPushButton>(QT_TR_NOOP("Resources, tasks and global variables..."));
    schedule->setObjectName("projectSchedule");
    topLay->addWidget(schedule);
    auto* types = caption<QPushButton>(QT_TR_NOOP("User-defined types…"));
    types->setObjectName("projectDataTypes");
    topLay->addWidget(types);
    connect(types, &QPushButton::clicked, this, [this] { TypeEditor(m_project, this).exec(); });
    connect(schedule, &QPushButton::clicked, this, [this] {
        ProjectScheduleDialog dialog(m_project, this);
        dialog.exec();
    });
    topLay->addStretch();

    // ── 连接：字段变化 → 更新 ProjectModel ───────────────────
    connect(nameEdit, &QLineEdit::textChanged, this, [this](const QString& v) {
        m_project->projectName = v;
        m_project->markDirty();
        updateWindowTitle();
        if (m_projPropSubWin)
            m_projPropSubWin->setWindowTitle(tr("Project — %1").arg(v));
        // 同步项目树根节点文字
        if (m_projectTree->topLevelItemCount() > 0)
            m_projectTree->topLevelItem(0)->setText(0, v);
    });
    connect(authorEdit,  &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->author = v; m_project->markDirty(); });
    connect(compEdit,    &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->companyName = v; m_project->markDirty(); });
    connect(verEdit,     &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->productVersion = v; m_project->markDirty(); });
    connect(descEdit, &QPlainTextEdit::textChanged, this, [this, descEdit]{
        m_project->description = descEdit->toPlainText();
        m_project->markDirty();
    });
    connect(driverCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, driverCombo, refreshModeCombo](int idx){
                m_project->driver = driverCombo->itemData(idx).toString();
                refreshModeCombo(m_project->driver, true);
                m_project->markDirty();
            });
    connect(modeCombo, &QComboBox::currentTextChanged, this,
            [this](const QString& v){ m_project->mode = v; m_project->markDirty(); });
    connect(targetCombo, &QComboBox::currentTextChanged, this,
            [this, refreshModeCombo](const QString& v) {
                m_project->targetType = v;
                if (m_project->driver.isEmpty()) refreshModeCombo({}, true);
                m_project->markDirty();
            });
    connect(compilerEdit, &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->compiler = v; m_project->markDirty(); });
    connect(cflagsEdit,  &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->cflags = v; m_project->markDirty(); });
    connect(linkerEdit,  &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->linker = v; m_project->markDirty(); });
    connect(ldflagsEdit, &QLineEdit::textChanged, this,
            [this](const QString& v){ m_project->ldflags = v; m_project->markDirty(); });

    connect(this, &MainWindow::resourceSettingsChanged, driverCombo,
            [this, driverCombo, targetCombo, refreshModeCombo] {
        const QSignalBlocker driverBlock(driverCombo), targetBlock(targetCombo);
        driverCombo->setCurrentIndex(driverCombo->findData(m_project->driver));
        if (targetCombo->findText(m_project->targetType)<0) targetCombo->addItem(m_project->targetType);
        targetCombo->setCurrentText(m_project->targetType);
        refreshModeCombo(m_project->driver);
    });
    connect(this, &MainWindow::plcDriverInstalled, driverCombo, [this, driverCombo, refreshModeCombo] {
        const QSignalBlocker blocker(driverCombo);
        while (driverCombo->count()>1) driverCombo->removeItem(driverCombo->count()-1);
        DriverModes::addDrivers(*driverCombo);
        if (driverCombo->findData(m_project->driver)<0)
            driverCombo->addItem(tr("%1 (unavailable)").arg(m_project->driver),m_project->driver);
        driverCombo->setCurrentIndex(driverCombo->findData(m_project->driver));
        refreshModeCombo(m_project->driver);
    });
    setupPlcPreference(plcSelection, driverCombo, targetCombo);
    return w;
}

// ============================================================
// 创建 POU 编辑器控件
// ============================================================
QWidget* MainWindow::createPouEditorWidget(PouModel* pou)
{
    QWidget* w = new QWidget();
    QVBoxLayout* vlay = new QVBoxLayout(w);
    vlay->setContentsMargins(0, 0, 0, 0);
    vlay->setSpacing(0);

    QWidget* editorArea = nullptr;

    const bool isGraphical = (pou->language == PouLanguage::LD  ||
                               pou->language == PouLanguage::FBD ||
                               pou->language == PouLanguage::SFC ||
                               !pou->graphicalXml.isEmpty());

    if (isGraphical) {
        // ── 统一图形编辑器（LD / FBD / SFC，含 PLCopen 导入）──────
        PlcOpenViewer* scene = m_sceneMap.value(pou, nullptr);
        if (!scene) {
            scene = new PlcOpenViewer(this);
            scene->setPou(pou, m_project);
            if (!pou->graphicalXml.isEmpty())
                scene->loadFromXmlString(pou->graphicalXml);
            else {
                // 传入语言字符串，scene 据此初始化正确的 body DOM
                QString langStr = "LD";
                if (pou->language == PouLanguage::FBD) langStr = "FBD";
                else if (pou->language == PouLanguage::SFC) langStr = "SFC";
                scene->initEmpty(langStr);
            }
            m_sceneMap[pou] = scene;
            connect(scene, &LadderScene::contentChanged, m_project, &ProjectModel::markDirty);
        }

        auto* view = new LadderView();
        view->setScene(scene);
        UiLanguage::bind(view, [view, sfc = scene->isSfc()] {
            QStringList hints;
            if (sfc) hints << tr("SFC: add elements from the toolbar or context menu. Double-click to edit. Connect actions to the right of a step.");
            hints << tr("UCODE debugging: select an element or wire. F9 toggles a breakpoint. Shift+F9 sets a conditional breakpoint.");
            view->setToolTip(hints.join("\n"));
        });

        if (!m_scene) m_scene = scene;

        // 延迟 fitInView，等 MDI 子窗口完成布局后再缩放（0ms 有时不够）
        QTimer::singleShot(50, scene, [view = QPointer<LadderView>(view), scene](){
            if (!view) return;
            QRectF r = scene->itemsBoundingRect().adjusted(-40, -40, 40, 40);
            if (r.isEmpty())
                r = QRectF(0, 0, 800, 600);
            // 确保 sceneRect 覆盖全部内容（防止大型图形被裁剪）
            if (!scene->sceneRect().contains(r))
                scene->setSceneRect(r.adjusted(-40, -40, 40, 40));
            view->fitInView(r, Qt::KeepAspectRatio);
        });

        connect(scene, &PlcOpenViewer::modeChanged,
                this,  &MainWindow::onLdModeChanged);
        connect(scene, &PlcOpenViewer::modeChanged,
                view,  &LadderView::onModeChanged);

        editorArea = view;

    } else if (pou->language == PouLanguage::ST ||
               pou->language == PouLanguage::IL) {
        // ── ST / IL 文本编辑器 ───────────────────────────────────
        auto* editor = new LibraryTextEdit(m_project, pou);
        connect(editor, &LibraryTextEdit::message, this, [this](const QString& msg) {
            statusBar()->showMessage(msg, 3500);
        });
        editor->setObjectName("stEditor");
        editor->setPlainText(pou->code);
        editor->setFont(QFont("Courier New", 11));

        new StHighlighter(editor->document(), pou->language, m_currentTheme.contains("dark_theme"));

        connect(editor, &QPlainTextEdit::textChanged, m_project, [project = m_project, pou, editor](){
            const auto code = editor->toPlainText();
            if (pou->code == code) return; // Rehighlighting changes formats only.
            pou->code = code;
            project->markDirty();
        });
        editorArea = editor;

    } else {
        // ── 未知语言兜底 ──────────────────────────────────────────
        auto* fallback = new QLabel(
            QString("[ Unsupported POU language: %1 ]")
                .arg(PouModel::langToString(pou->language)));
        fallback->setAlignment(Qt::AlignCenter);
        editorArea = fallback;
    }

    QSplitter* splitter = new QSplitter(Qt::Vertical);
    splitter->addWidget(createVarDeclWidget(pou, qobject_cast<LibraryTextEdit*>(editorArea)));
    splitter->addWidget(editorArea);
    splitter->setSizes({160, 600});
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);

    vlay->addWidget(splitter);
    return w;
}

// ============================================================
// 变量声明表控件（由 PouModel 填充）
// ============================================================
QWidget* MainWindow::createVarDeclWidget(PouModel* pou, LibraryTextEdit* editor)
{
    QWidget* w = new QWidget();
    w->setObjectName("varDeclWidget");
    QVBoxLayout* vlay = new QVBoxLayout(w);
    vlay->setContentsMargins(6, 4, 6, 0);
    vlay->setSpacing(4);

    // — 第一行：Description + Class Filter + 按钮 —
    QHBoxLayout* hlay = new QHBoxLayout();
    hlay->setSpacing(6);
    hlay->addWidget(caption<QLabel>(QT_TR_NOOP("Description:")));
    auto* descEdit = new QLineEdit(pou->description);
    descEdit->setObjectName("pouDescription");
    connect(descEdit, &QLineEdit::textChanged, m_project, [project = m_project, pou](const QString& text) {
        pou->description = text;
        project->markDirty();
    });
    hlay->addWidget(descEdit, 1);
    if (pou->pouType == PouType::Program && m_project->mode == "UCODE" && !m_project->isPlcOpenSource()) {
        auto addTaskField = [&](const char* title, const char* key, int minimum, int* value) {
            hlay->addWidget(caption<QLabel>(title));
            auto* spin = new QSpinBox();
            spin->setObjectName(key);
            spin->setRange(minimum, 65535);
            spin->setEnabled(!m_project->hasSchedule());
            connect(m_project, &ProjectModel::changed, spin, [spin, project = m_project] {
                spin->setEnabled(!project->hasSchedule());
            });
            spin->setValue(*value);
            connect(spin, &QSpinBox::valueChanged, m_project, [project = m_project, value](int v) {
                *value = v;
                project->markDirty();
            });
            hlay->addWidget(spin);
        };
        addTaskField(QT_TR_NOOP("Period (ms)"), "taskPeriodMs", 1, &pou->taskPeriodMs);
        addTaskField(QT_TR_NOOP("Priority"), "taskPriority", 0, &pou->taskPriority);
    }
    if (pou->pouType == PouType::Function) {
        hlay->addWidget(caption<QLabel>(QT_TR_NOOP("Return Type:")));
        auto* resultType = new QLineEdit(pou->returnType);
        resultType->setObjectName("pouReturnType");
        resultType->setMaximumWidth(140);
        connect(resultType, &QLineEdit::textChanged, m_project, [project = m_project, pou](const QString& text) {
            pou->returnType = text.trimmed(); project->markDirty();
        });
        hlay->addWidget(resultType);
    }
    hlay->addSpacing(16);
    hlay->addWidget(caption<QLabel>(QT_TR_NOOP("Class Filter:")));
    auto* classFilter = new QComboBox();
    const QStringList filters{QT_TR_NOOP("All"), QT_TR_NOOP("Input"), QT_TR_NOOP("Output"),
                              QT_TR_NOOP("InOut"), QT_TR_NOOP("Local"), QT_TR_NOOP("External")};
    for (const auto& key : filters) classFilter->addItem(variableClassLabel(key), key);
    classFilter->setFixedWidth(80);
    hlay->addWidget(classFilter);
    auto* btnAdd = new QPushButton("+");
    btnAdd->setObjectName("btnVarAdd");
    btnAdd->setFixedSize(22, 22);
    auto* btnDel = new QPushButton("-");
    btnDel->setObjectName("btnVarDel");
    btnDel->setFixedSize(22, 22);
    hlay->addWidget(btnAdd);
    hlay->addWidget(btnDel);
    vlay->addLayout(hlay);

    // — 变量表格 —
    auto* table = new QTableWidget();
    table->setObjectName("varTable");
    table->setColumnCount(8);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    table->setColumnWidth(0, 32);
    table->setColumnWidth(1, 110);
    table->setColumnWidth(2, 88);
    table->setColumnWidth(3, 110);
    table->setColumnWidth(4, 100);

    const QStringList varClasses = {"Input", "Output", "InOut", "Local", "External", QT_TR_NOOP("Global"), QT_TR_NOOP("Temp")};
    const QStringList varTypes = {
        "BOOL", "SINT", "INT", "DINT", "LINT",
        "USINT", "UINT", "UDINT", "ULINT",
        "REAL", "LREAL",
        "TIME", "DATE", "TIME_OF_DAY", "TOD", "DATE_AND_TIME", "DT",
        "STRING", "BYTE", "WORD", "DWORD", "LWORD"
    };

    table->setItemDelegateForColumn(2, new ComboBoxDelegate(varClasses, table, false, true));
    table->setItemDelegateForColumn(3, new ComboBoxDelegate(varTypes, table, true));
    table->setItemDelegateForColumn(7, new ComboBoxDelegate({"", "CONSTANT", "RETAIN", "NON_RETAIN"}, table));
    UiLanguage::bind(table, [table, classFilter] {
        table->setHorizontalHeaderLabels({"#", tr("Name"), tr("Class"), tr("Type"), tr("Initial Value"),
                                          tr("Comment"), tr("AT Address"), tr("Qualifier")});
        for (int i = 0; i < classFilter->count(); ++i)
            classFilter->setItemText(i, variableClassLabel(classFilter->itemData(i).toString()));
        table->viewport()->update();
        table->horizontalHeaderItem(3)->setToolTip(tr("IEC type, e.g. INT or ARRAY [-2..2, 0..3] OF INT"));
        table->horizontalHeaderItem(6)->setToolTip(tr("IEC location, e.g. %IX0.0; the target runtime must provide I/O mapping."));
        table->horizontalHeaderItem(7)->setToolTip(tr("RETAIN requires target support to restore values after restart."));
    });

    // —— 辅助：将 pou->variables[row] 的数据写入 table 第 row 行 ——
    auto fillRow = [table](int row, const VariableDecl& v) {
        table->setItem(row, 0, new QTableWidgetItem(QString::number(row + 1)));
        table->setItem(row, 1, new QTableWidgetItem(v.name));
        table->setItem(row, 2, new QTableWidgetItem(v.varClass));
        table->setItem(row, 3, new QTableWidgetItem(v.type));
        table->setItem(row, 4, new QTableWidgetItem(v.initValue));
        table->setItem(row, 5, new QTableWidgetItem(v.comment));
        table->setItem(row, 6, new QTableWidgetItem(v.address));
        table->setItem(row, 7, new QTableWidgetItem(v.qualifier));
        table->setRowHeight(row, 24);
        // 第0列（序号）不可编辑
        if (auto* it = table->item(row, 0))
            it->setFlags(it->flags() & ~Qt::ItemIsEditable);
    };

    // —— 辅助：刷新整列序号 ——
    auto refreshNumbers = [table]() {
        for (int r = 0; r < table->rowCount(); ++r) {
            if (!table->item(r, 0))
                table->setItem(r, 0, new QTableWidgetItem());
            table->item(r, 0)->setText(QString::number(r + 1));
        }
    };

    // 从 PouModel 填充（阻塞 cellChanged，避免在初始化时触发同步）
    auto reload = [table, pou, fillRow] {
        const QSignalBlocker blocker(table);
        table->setRowCount(pou->variables.size());
        for (int i = 0; i < pou->variables.size(); ++i)
            fillRow(i, pou->variables[i]);
    };
    reload();
    connect(this, &MainWindow::declarationsRefreshed, table, reload);
    if (editor) connect(editor, &LibraryTextEdit::declarationsChanged, table, reload);
    if (auto* scene = m_sceneMap.value(pou))
        connect(scene, &LadderScene::declarationsChanged, table, reload);

    // —— + 按钮：追加一行空变量 ——
    connect(btnAdd, &QPushButton::clicked, table, [this, table, pou, fillRow, refreshNumbers]() {
        VariableDecl v;
        v.name     = QString("var%1").arg(pou->variables.size() + 1);
        v.varClass = "Local";
        v.type     = "BOOL";
        pou->variables.append(v);
        m_project->markDirty();

        table->blockSignals(true);
        int row = table->rowCount();
        table->insertRow(row);
        fillRow(row, v);
        refreshNumbers();
        table->blockSignals(false);

        table->scrollToBottom();
        table->selectRow(row);
    });

    // —— - 按钮：删除选中行 ——
    connect(btnDel, &QPushButton::clicked, table, [this, table, pou, refreshNumbers]() {
        QList<int> rows;
        for (auto* sel : table->selectedItems())
            if (!rows.contains(sel->row())) rows.append(sel->row());
        std::sort(rows.rbegin(), rows.rend());   // 从大到小删，避免索引漂移

        table->blockSignals(true);
        for (int r : rows) {
            if (r >= 0 && r < pou->variables.size()) {
                pou->variables.removeAt(r);
                m_project->markDirty();
                table->removeRow(r);
            }
        }
        refreshNumbers();
        table->blockSignals(false);
    });

    // —— cellChanged：将编辑同步回 PouModel ——
    connect(table, &QTableWidget::cellChanged, m_project, [project = m_project, table, pou](int row, int col) {
        if (row < 0 || row >= pou->variables.size()) return;
        auto* it = table->item(row, col);
        if (!it) return;
        VariableDecl& v = pou->variables[row];
        switch (col) {
        case 1: v.name      = it->text(); break;
        case 2: v.varClass  = it->text(); break;
        case 3: v.type      = it->text(); break;
        case 4: v.initValue = it->text(); break;
        case 5: v.comment   = it->text(); break;
        case 6: v.address   = it->text().trimmed(); break;
        case 7: v.qualifier = it->text().trimmed(); break;
        default: return;
        }
        project->markDirty();
    });

    vlay->addWidget(table);
    return w;
}

// ============================================================
// 项目操作（委托给 ProjectManager）
// ============================================================
void MainWindow::newProject()    { m_projectManager->newProject(); }
void MainWindow::openProject()
{
    const QString before = m_project ? m_project->filePath : QString();
    m_projectManager->openProject();
    if (m_project && !m_project->filePath.isEmpty() && m_project->filePath != before)
        addRecentProject(m_project->filePath);
}

void MainWindow::openRecentProject(const QString& path)
{
    const QFileInfo fi(path);
    if (!fi.exists()) {
        QMessageBox::warning(this, tr("Open Recent"),
                             tr("Project file no longer exists:\n%1").arg(path));
        removeRecentProject(path);
        return;
    }

    if (m_projectManager->openProject(fi.absoluteFilePath()))
        addRecentProject(fi.absoluteFilePath());
}

void MainWindow::saveProject()
{
    if (!m_projectManager->saveProject()) return;
    if (m_project && !m_project->filePath.isEmpty())
        addRecentProject(m_project->filePath);
}

void MainWindow::saveProjectAs()
{
    const QString before = m_project ? m_project->filePath : QString();
    if (!m_projectManager->saveProjectAs()) return;
    if (m_project && !m_project->filePath.isEmpty() && m_project->filePath != before)
        addRecentProject(m_project->filePath);
}

QStringList MainWindow::recentProjectPaths() const
{
    QSettings settings;
    return settings.value(kRecentProjectsKey).toStringList();
}

void MainWindow::addRecentProject(const QString& path)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return;

    const QString normalized = fi.absoluteFilePath();
    QStringList paths = recentProjectPaths();
    paths.removeAll(normalized);
    paths.prepend(normalized);
    while (paths.size() > kMaxRecentProjects)
        paths.removeLast();

    QSettings settings;
    settings.setValue(kRecentProjectsKey, paths);
    updateRecentProjectsMenu();
}

void MainWindow::removeRecentProject(const QString& path)
{
    QStringList paths = recentProjectPaths();
    paths.removeAll(QFileInfo(path).absoluteFilePath());
    paths.removeAll(path);

    QSettings settings;
    settings.setValue(kRecentProjectsKey, paths);
    updateRecentProjectsMenu();
}

void MainWindow::updateRecentProjectsMenu()
{
    if (!m_recentProjectsMenu)
        return;

    m_recentProjectsMenu->clear();
    const QStringList paths = recentProjectPaths();
    if (paths.isEmpty()) {
        QAction* emptyAction = m_recentProjectsMenu->addAction(tr("(No Recent Projects)"));
        emptyAction->setEnabled(false);
        return;
    }

    for (const QString& path : paths) {
        const QFileInfo fi(path);
        QAction* action = m_recentProjectsMenu->addAction(fi.fileName());
        action->setToolTip(path);
        action->setData(path);
        connect(action, &QAction::triggered, this, [this, path] {
            openRecentProject(path);
        });
    }

    m_recentProjectsMenu->addSeparator();
    m_recentProjectsMenu->addAction(tr("Clear Recent Projects"), this, [this] {
        QSettings settings;
        settings.remove(kRecentProjectsKey);
        updateRecentProjectsMenu();
    });
}

// ============================================================
// 编译：将整个项目 PLCopen XML 转换为 ST 中间代码，显示到控制台
// ============================================================
static QStringList ucodeMemoryLines(const QJsonObject& memory)
{
    const auto image = memory["image"].toObject();
    const auto state = memory["state"].toObject();
    const auto bytes = state["allocated_bytes"].toObject();
    const auto bits = state["m_bits"].toObject();
    const auto banks = state["banks"].toObject();
    QStringList lines;
    if (image["partition_bytes"].isDouble()) {
        lines << MainWindow::tr("Program partition %1 B, reserved %2 B, usable image limit %3 B")
                 .arg(image["partition_bytes"].toInt()).arg(image["reserved_bytes"].toInt())
                 .arg(image["limit_bytes"].toInt());
    }
    lines << MainWindow::tr("Image — header %1 B, initial values %2 B, code %3 B (including %4 B of constants), CRC %5 B, free %6 B")
             .arg(image["header_bytes"].toInt()).arg(image["initial_bytes"].toInt())
             .arg(image["code_bytes"].toInt()).arg(image["inline_literal_bytes"].toInt())
             .arg(image["crc_bytes"].toInt()).arg(image["free_bytes"].toInt());
    lines << MainWindow::tr("State — fixed %1 B, variables %2 B, instances %3 B, graph %4 B, scratch %5 B, free %6 B")
             .arg(state["fixed_bytes"].toInt()).arg(bytes["variables"].toInt()).arg(bytes["instances"].toInt())
             .arg(bytes["graph"].toInt()).arg(bytes["scratch"].toInt()).arg(state["free_bytes"].toInt());
    lines << MainWindow::tr("M bits in fixed storage — variables %1, instances %2, graph %3, scratch %4")
             .arg(bits["variables"].toInt()).arg(bits["instances"].toInt())
             .arg(bits["graph"].toInt()).arg(bits["scratch"].toInt());
    const auto retain = memory["retain"].toObject();
    if (retain["record_bytes"].toInt())
        lines << MainWindow::tr("RETAIN — %1 B of values, %2 B per record, layout %3")
                 .arg(retain["data_bytes"].toInt()).arg(retain["record_bytes"].toInt())
                 .arg(retain["layout_id"].toString());
    QStringList counts;
    for (const auto& key : QStringList{"M", "T", "C", "E", "W", "D", "MS", "F", "B", "UW", "UD", "SI", "USI", "UI", "UDI"}) {
        const auto bank = banks[key].toObject();
        if (bank.isEmpty()) continue;
        counts << QString("%1 %2/%3").arg(key).arg(bank["used"].toInt()).arg(bank["capacity"].toInt());
    }
    lines << MainWindow::tr("Slots used — %1").arg(counts.join(", "));
    lines << MainWindow::tr("Operand stack %1 B. Native stack usage depends on the firmware.")
             .arg(memory["operand_stack_bytes"].toInt());
    return lines;
}

void MainWindow::invalidateBuild()
{
    m_lastBuildOutput.clear();
    m_lastBuildIdentity.clear();
    m_lastUcodeMap = {};
    m_graphTargets.clear();
    m_disabledPoints.clear();
    m_disabledCondition.clear();
    m_conditionName.clear();
    m_executionPc = -1;
    m_ucodeSourceHash.clear();
    m_ucodeBuildLines.clear();
}

bool MainWindow::clearBuildFiles(const QString& dir)
{
    if (BuildOutput::clean(dir)) return true;
    const auto error = tr("Cannot safely clean build output for %1.").arg(m_project->filePath);
    m_consoleEdit->appendPlainText(error);
    statusBar()->showMessage(error, 5000);
    return false;
}

bool MainWindow::cleanBuild()
{
    invalidateBuild();
    m_consoleEdit->clear();
    m_consoleTabs->setCurrentWidget(m_consoleEdit);
    if (!m_project || m_project->filePath.isEmpty()) {
        m_consoleEdit->appendPlainText(tr("[ Clean ] No saved project loaded."));
        return false;
    }
    if (!clearBuildFiles(BuildOutput::directory(*m_project))) return false;
    if (!m_smartSimWindow && !m_deviceDebug->isConnected()) refreshDebugInstances({});
    m_consoleEdit->appendPlainText(tr("[ Clean ] Build output cleared."));
    statusBar()->showMessage(tr("Cleaned."), 2000);
    return true;
}

void MainWindow::buildProject()
{
    if (!m_project) {
        m_consoleEdit->appendPlainText(tr("[ Build ] No project loaded."));
        m_consoleTabs->setCurrentWidget(m_consoleEdit);
        return;
    }

    invalidateBuild();
    m_consoleEdit->clear();
    m_consoleTabs->setCurrentWidget(m_consoleEdit);

    // ── 若项目尚未保存，提示先保存 ─────────────────────────────────
    if (m_project->filePath.isEmpty()) {
        m_consoleEdit->appendPlainText(
            tr("[ Build ] Project not saved. Please save first (Ctrl+S)."));
        statusBar()->showMessage(tr("Build failed: unsaved project."), 4000);
        return;
    }

    m_consoleEdit->appendPlainText(
        tr("[ Build ] Building \"%1\" ...").arg(m_project->projectName));

    // ── 自动同步并保存 ──────────────────────────────────────────────
    if (!m_projectManager->saveProject()) {
        statusBar()->showMessage(tr("Save failed or cancelled; operation stopped."), 5000);
        return;
    }

    // ── Step 1/3: 生成 IEC 61131-3 ST ──────────────────────────────
    const bool ucode = m_project->mode == "UCODE";
    const QString outputDir = BuildOutput::directory(*m_project);
    if (!clearBuildFiles(outputDir)) return;
    m_consoleEdit->appendPlainText(ucode ? tr("[ 1/3 ] Generating IEC 61131-3 ST ...")
                                        : tr("[ 1/5 ] Generating IEC 61131-3 ST ..."));

    QString xmlContent;
    {
        QFile f(m_project->filePath);
        if (f.open(QFile::ReadOnly | QFile::Text))
            xmlContent = QString::fromUtf8(f.readAll());
    }
    if (xmlContent.isEmpty()) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot read project file."));
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }

    QString stCode = StGenerator::fromXml(xmlContent, !ucode, ucode);
    if (ucode) {
        m_ucodeSourceHash = QCryptographicHash::hash(xmlContent.toUtf8(), QCryptographicHash::Sha256);
        m_ucodeBuildLines = stCode.split('\n');
    }
    if (stCode.isEmpty()) {
        if (ucode) UcodeDiagnostics::append(m_consoleEdit, StGenerator::lastError(), QT_TR_NOOP("       Error: %1"));
        else m_consoleEdit->appendPlainText(tr("       Error: ") + StGenerator::lastError());
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }
    m_consoleEdit->appendPlainText(
        tr("       OK — %1 lines").arg(stCode.count('\n') + 1));

    // ── 查找 matiec 工具目录 ────────────────────────────────────────
    auto findMatiecDir = []() -> QString {
        QStringList candidates = {
            QString(MATIEC_DIR),    // CMake 注入的绝对路径（开发模式）
#if defined(Q_OS_MAC)
            // macOS .app bundle：Contents/MacOS → OpenPLC/tools/matiec_mac
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + "/../../../../../tools/matiec_mac"),
#else
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + "/../../tools/matiec_linux"),
#endif
            // Linux / non-bundle build 目录
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + "/../../tools/matiec_mac"),
        };
        for (const QString& p : candidates) {
#if !defined(Q_OS_MAC)
            if (p.endsWith("/matiec_mac"))
                continue;
#endif
            QFileInfo iec2c(p + "/iec2c");
            QFileInfo iec2iec(p + "/iec2iec");
            if (iec2c.exists() && iec2iec.exists()
                && iec2c.isExecutable() && iec2iec.isExecutable())
                return p;
        }
        return {};
    };

    const QString matiecDir = findMatiecDir();
    if (!ucode && matiecDir.isEmpty()) {
        m_consoleEdit->appendPlainText(
            tr("       Error: matiec tools not found.\n"
            "       Expected at: ") + QString(MATIEC_DIR));
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }
    const QString libDir = matiecDir + "/lib";

    // ── 准备临时构建目录 ────────────────────────────────────────────
    if (!QDir().mkpath(outputDir)) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
        return;
    }
    QTemporaryDir staging(outputDir + "/.build-XXXXXX");
    if (!staging.isValid()) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
        return;
    }
    const QString buildDir = staging.path();
    const QString outDir = buildDir + "/out_c";
    QJsonObject debugManifest;
    const auto publish = [&](const QString& path) {
        const auto name = QFileInfo(path).fileName();
        const auto identity = DebugSymbols::fingerprint(m_project);
        if (identity.isEmpty() || BuildOutput::directory(*m_project) != outputDir ||
            !BuildOutput::publish(outputDir, buildDir, name)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return false;
        }
        m_lastBuildOutput = outputDir + "/" + name;
        m_lastBuildIdentity = identity;
        if (!ucode) refreshDebugInstances(debugManifest);
        return true;
    };

    // 写入临时 ST 文件
    const QString stFile = buildDir + "/project.st";
    {
        QFile f(stFile);
        if (!f.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + stFile);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const auto bytes = (ucode ? stCode : StGenerator::forMatiec(stCode)).toUtf8();
        if (f.write(bytes) != bytes.size() || !f.flush()) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + stFile);
            return;
        }
    }

    // ── Step 2/3: iec2iec — 语法校验 ───────────────────────────────
    // matiec defines RTC as a function block and lacks WSTRING overloads.
    // The UCODE frontend checks the original, unmodified extensions.
    static const QRegularExpression extensions(
        R"(\b(?:WSTRING|STARTUP|WATCHDOG|SINGLE|DATE_AND_TIME|TOD|DT|DATE|TIME_OF_DAY)\b|\bRTC\s*\(|'[^'\n]*[^\x00-\x7f]|"[^"\n]*[^\x00-\x7f])",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression comments(R"re('(?:\$[\s\S]|[^'])*'(*SKIP)(*F)|"(?:\$[\s\S]|[^"])*"(*SKIP)(*F)|\(\*[\s\S]*?\*\)|//[^\n]*)re");
    if (ucode && (matiecDir.isEmpty() || extensions.match(QString(stCode).replace(comments, " ")).hasMatch())) {
        m_consoleEdit->appendPlainText(tr("[ 2/3 ] Using UCODE type checking."));
    } else {
        m_consoleEdit->appendPlainText(ucode ? tr("[ 2/3 ] Validating ST (iec2iec) ...")
                                            : tr("[ 2/5 ] Validating ST (iec2iec) ..."));
        QProcess proc;
        // -p: 允许前向引用  -i: 允许无参数 POU（PROGRAM 通常无 I/O 参数）
        QString validationFile = stFile;
        QTemporaryDir validationDir(buildDir + "/check-XXXXXX");
        if (ucode) {
            // Bundled matiec drops bounded STRING declarations. Let it check
            // the unbounded type, keeping positions and the original compiler input intact.
            static const QRegularExpression length(
                R"re(\(\*.*?\*\)|//[^\n]*|'(?:\$[^\n]|[^'$])*'|\bW?STRING[ \t]*(\[[ \t]*[0-9]+[ \t]*\]))re",
                QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
            QString check = stCode;
            auto matches = length.globalMatch(stCode);
            while (matches.hasNext()) {
                const auto m = matches.next();
                if (m.capturedStart(1) >= 0)
                    check.replace(m.capturedStart(1), m.capturedLength(1), QString(m.capturedLength(1), ' '));
            }
            // Validate the extension's IEC signature with matiec; only the
            // original source is compiled and mapped by the UCODE frontend.
            for (const auto& d : BlockLibrary::firmware()) {
                if (!stCode.contains(d.name, Qt::CaseInsensitive)) continue;
                check += "\nFUNCTION_BLOCK " + d.name + "\nVAR_INPUT\n";
                for (const auto& pin : d.inputs) check += pin + " : " + d.inputTypes[pin] + ";\n";
                check += "END_VAR\nVAR_OUTPUT\n";
                for (const auto& pin : d.outputs) check += pin + " : " + d.outputTypes[pin] + ";\n";
                const auto pin = d.outputs.first();
                check += "END_VAR\n" + pin + " := " + pin + ";\nEND_FUNCTION_BLOCK\n";
            }
            if (check != stCode) {
                validationFile = validationDir.filePath("project.st");
                QFile f(validationFile);
                const auto bytes = check.toUtf8();
                if (!validationDir.isValid() || !f.open(QFile::WriteOnly) || f.write(bytes) != bytes.size() || !f.flush()) {
                    m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + validationFile);
                    return;
                }
            }
        }
        QStringList args = {"-p", "-i", "-I", libDir, validationFile};
        proc.start(matiecDir + "/iec2iec", args);
        if (!proc.waitForFinished(30000)) {
            m_consoleEdit->appendPlainText(tr("       Error: iec2iec timed out."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const QString errOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!errOut.isEmpty()) {
            if (ucode) UcodeDiagnostics::append(m_consoleEdit, errOut);
            else m_consoleEdit->appendPlainText(errOut);
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            m_consoleEdit->appendPlainText(tr("       Validation FAILED."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        m_consoleEdit->appendPlainText(tr("       OK"));
    }

    const QString target = m_project->targetType;  // "Linux" / "Mac" / "Embedded"
    // 查找 WASI-SDK 目录（XCODE 模式使用）
    auto findWasiSdkDir = []() -> QString {
        QStringList candidates = {
            qEnvironmentVariable("WASI_SDK_DIR"),
            QCoreApplication::applicationDirPath() + "/tools/wasm/wasi-sdk",
            QString(WASI_SDK_DIR),
        };
        for (const QString& p : candidates) {
            if (!p.isEmpty() && QFileInfo(p + "/bin/clang").isExecutable() &&
                (QFileInfo(p + "/share/wasi-sysroot/include/stdio.h").exists() || QFileInfo(p + "/share/wasi-sysroot/include/wasm32-wasi/stdio.h").exists())) return p;
        }
        return {};
    };

    const QString driverDir = DriverModes::directory(m_project->driver, target);
    if (driverDir.isEmpty()) {
        m_consoleEdit->appendPlainText(
            tr("       Error: no driver found for target \"%1\".\n"
                    "       Expected in: %2").arg(target, QString(DRIVERS_DIR)));
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }

    // 加载 driver.json
    QJsonObject driver, compObj;
    {
        QFile driverFile(driverDir + "/driver.json");
        if (!driverFile.open(QFile::ReadOnly)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot read driver.json at ") + driverDir);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(driverFile.readAll(), &err);
        if (doc.isNull()) {
            m_consoleEdit->appendPlainText(tr("       Error: driver.json parse error: ") + err.errorString());
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        driver  = doc.object();
        const auto supported = driver["mode"];
        const bool supports = supported.isArray() ? supported.toArray().contains(m_project->mode) : supported.toString()==m_project->mode;
        if (!supports) {
            m_consoleEdit->appendPlainText(tr("Error: target %1 does not support %2").arg(driver["name"].toString(),m_project->mode));
            statusBar()->showMessage(tr("Build failed: unsupported target mode."),4000); return;
        }
        compObj = DriverModes::compiler(driver, m_project->mode);
    }

    if (ucode) {
        const QString image = buildDir + "/plc_program.tzr";
        QString script = QCoreApplication::applicationDirPath() + "/ucode/tizi_ucode.py";
        if (!QFileInfo::exists(script)) script = QString(UCODE_TOOLS_DIR) + "/tizi_ucode.py";
        const auto limits = UcodeTarget::fromDriver(compObj);
        const int di = limits.di, dout = limits.dout;
        if (!limits.valid()) {
            m_consoleEdit->appendPlainText(tr("Invalid UCODE driver limits."));
            return;
        }
        m_consoleEdit->appendPlainText(tr("[ 3/3 ] Compiling ST to UCODE ..."));
        QProcess compiler;
        QStringList arguments{"-B", script, stFile, "-o", image,
                              "--project=" + m_project->projectName,
                              "--firmware", QString::fromUtf8(QJsonDocument(compObj["firmware_blocks"].toObject())
                                                                 .toJson(QJsonDocument::Compact)),
                              "--instruction-limit", QString::number(limits.instructionVersion),
                              "--di", QString::number(di), "--do", QString::number(dout),
                              "--image-limit", QString::number(limits.imageBytes),
                              "--state-limit", QString::number(limits.stateBytes)};
        if (compObj["optimize"].toBool()) arguments << "--optimize";
        QTemporaryFile graphFile;
        if (m_project->pous.size() == 1) {
            const auto* pou = m_project->pous.first();
            if ((pou->language == PouLanguage::LD || pou->language == PouLanguage::FBD) && graphFile.open()) {
                const auto xml = pou->graphicalXml.section('\n', 1).toUtf8();
                if (graphFile.write(xml) == xml.size() && graphFile.flush()) {
                    graphFile.close();
                    arguments << "--graph" << graphFile.fileName();
                }
            }
        }
        if (compObj["resource_format"].toInt(1) == 2) arguments << "--resource-format" << "2";
        if (limits.partitionBytes)
            arguments << "--partition-bytes" << QString::number(limits.partitionBytes)
                      << "--reserved-bytes" << QString::number(limits.reservedBytes);
        compiler.start("python3", arguments);
        if (!compiler.waitForStarted() || !compiler.waitForFinished(30000) ||
            compiler.exitStatus() != QProcess::NormalExit || compiler.exitCode() != 0) {
            const auto detail = QString::fromUtf8(compiler.readAllStandardError()).trimmed();
            UcodeDiagnostics::append(m_consoleEdit, detail.isEmpty() ? compiler.errorString() : detail,
                                     QT_TR_NOOP("UCODE compilation failed: %1"));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        QFile file(image);
        const auto data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        QFile mapping(buildDir + "/plc_program.map.json");
        const auto map = mapping.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(mapping.readAll()).object() : QJsonObject();
        const auto memory = map["memory"].toObject();
        const int maxImage = limits.imageLimit(), maxState = limits.stateLimit();
        if (map["sha256"].toString().toLatin1() != QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() ||
            data.size() > maxImage || !PlcProtocol::validUcode(data, di, dout) ||
            quint8(data[5]) > limits.instructionVersion || qFromLittleEndian<quint16>(data.constData() + 16) > maxState ||
            memory["image"]["used_bytes"].toInt() != data.size() || memory["image"]["limit_bytes"].toInt() != maxImage ||
            memory["state"]["used_bytes"].toInt() != qFromLittleEndian<quint16>(data.constData() + 16) ||
            memory["state"]["limit_bytes"].toInt() != maxState) {
            m_consoleEdit->appendPlainText(tr("UCODE resource failed validation."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        file.close();
        mapping.close();
        if (!publish(image)) return;
        m_lastUcodeMap = map;
        m_consoleEdit->appendPlainText(tr("UCODE v%1 image: %2/%3 bytes, state: %4/%5 bytes, cycle: %6 ms")
            .arg(quint8(data[5])).arg(data.size()).arg(maxImage).arg(qFromLittleEndian<quint16>(data.constData()+16))
            .arg(maxState).arg(qFromLittleEndian<quint16>(data.constData()+6)));
        m_consoleEdit->appendPlainText(ucodeMemoryLines(memory).join('\n'));
        m_consoleEdit->appendPlainText(tr("[ Build ] SUCCESS  -->  %1").arg(m_lastBuildOutput));
        statusBar()->showMessage(tr("Build complete -- %1 (%2 bytes)")
                                 .arg(QFileInfo(image).fileName()).arg(data.size()), 5000);
        return;
    }

    const QString outputName = compObj["output_name"].toString("plc_program");
    const QString outputSuffix = compObj["output_suffix"].toString(m_project->mode == "XCODE" ? ".wasm" : "");
    const auto postBuild = compObj.value("post_build").toObject(driver.value("post_build").toObject());
    const QString binSuffix = postBuild["output_suffix"].toString(".bin");
    if (!BuildOutput::localName(outputName) || !BuildOutput::localName(outputName + outputSuffix) ||
        !BuildOutput::localName(outputName + binSuffix) || !QDir().mkpath(outDir)) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
        return;
    }
    m_consoleEdit->appendPlainText(tr("[ 3/5 ] Compiling to C (iec2c) ..."));
    {
        QProcess proc;
        QStringList args = {"-p", "-i", "-I", libDir, "-T", outDir, stFile};
        proc.start(matiecDir + "/iec2c", args);
        if (!proc.waitForFinished(30000)) {
            m_consoleEdit->appendPlainText(tr("       Error: iec2c timed out."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const QString errOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!errOut.isEmpty())
            m_consoleEdit->appendPlainText(errOut);
        if (proc.exitCode() != 0) {
            m_consoleEdit->appendPlainText(tr("       Compilation FAILED."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
    }

    m_consoleEdit->appendPlainText(tr("       OK"));

    quint64 scanNs=0;
    for(const auto& name:QDir(outDir).entryList({"*.c"},QDir::Files)){
        QFile source(outDir+"/"+name);if(!source.open(QFile::ReadOnly))continue;
        const auto match=QRegularExpression("common_ticktime__\\s*=\\s*(\\d+)").match(QString::fromUtf8(source.readAll()));
        if(match.hasMatch()){scanNs=match.captured(1).toULongLong();break;}
    }
    if(!scanNs || scanNs%1000000 || scanNs/1000000>65535){m_consoleEdit->appendPlainText(tr("Runtime requires an integral scan period from 1 to 65535 ms"));return;}


    QStringList iecSources;
    try {
        iecSources=DebugSymbols::prepareSources(outDir);
        const QString symbols=buildDir+"/plc_debug.c";
        debugManifest = DebugSymbols::generate(outDir, symbols, m_project, DebugSymbols::fingerprint(m_project));
        iecSources << symbols;
    }catch(const QString& error){m_consoleEdit->appendPlainText(error);return;}

    // ─────────────────────────────────────────────────────────────────
    // ══ XCODE 模式：wasi-clang → .wasm 字节码 ══
    // ─────────────────────────────────────────────────────────────────
    if (m_project->mode == "XCODE") {

        const QString wasiSdkDir = findWasiSdkDir();
        if (wasiSdkDir.isEmpty()) {
            m_consoleEdit->appendPlainText(
                tr("       Error: WASI-SDK not found.\n"
                "       Run python3 editor/tools/install_wasi_sdk.py, or set WASI_SDK_DIR.\n"
                "       Default installation:\n"
                "       ") + QString(WASI_SDK_DIR));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        m_consoleEdit->appendPlainText(QString("       WASI-SDK: %1").arg(wasiSdkDir));

        // Step 4/5: 读取 WASM wrapper 模板
        m_consoleEdit->appendPlainText(tr("[ 4/5 ] Generating WASM wrapper from driver template ..."));
        m_consoleEdit->appendPlainText(tr("       Driver: %1  [XCODE]").arg(driver["name"].toString()));

        const QString templatePath = driverDir + "/" + compObj["template"].toString();
        QString wrapperContent;
        {
            QFile tmpl(templatePath);
            if (!tmpl.open(QFile::ReadOnly | QFile::Text)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot read template: ") + templatePath);
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            wrapperContent = QString::fromUtf8(tmpl.readAll());
        wrapperContent.replace("TIZI_GENERATED_SCAN_MS",QString::number(scanNs/1000000));
        }

        const QString wrapperFile  = buildDir + "/" + outputName + "_main.c";
        const QString wasmFile     = buildDir + "/" + outputName + outputSuffix;
        {
            QFile f(wrapperFile);
            if (!f.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot write wrapper file."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            f.write(wrapperContent.toUtf8());
        }
        m_consoleEdit->appendPlainText(tr("       OK"));

        const QString ioFile = buildDir + "/plc_io.c";
        try {
            QFile locations(outDir+"/LOCATED_VARIABLES.h");
            if(!locations.open(QIODevice::ReadOnly)) throw QString("Cannot read located variable declarations");
            const auto code=xcodeIoSource(QString::fromUtf8(locations.readAll()),compObj["di_count"].toInt(0),compObj["do_count"].toInt(0));
            QFile io(ioFile);
            if(!io.open(QIODevice::WriteOnly|QIODevice::Truncate) || io.write(code.toUtf8())!=code.toUtf8().size()) throw QString("Cannot write XCODE I/O bindings");
        } catch(const QString& error) {
            m_consoleEdit->appendPlainText(tr("Error: ")+error); return;
        }

        // Step 5/5: wasi-clang → .wasm
        m_consoleEdit->appendPlainText(tr("[ 5/5 ] Compiling to WASM (wasi-clang) ..."));
        {
            const QString wasiClang   = wasiSdkDir + "/bin/clang";
            const QString wasiSysroot = wasiSdkDir + "/share/wasi-sysroot";

            QProcess proc;
            QStringList args;

            // sysroot + target
            args << "--sysroot=" + wasiSysroot;

            // driver cflags（含 --target=wasm32-wasi）
            for (const QJsonValue& v : compObj["cflags"].toArray())
                args << v.toString();

            // driver include_dirs（相对 driverDir，通常为空）
            for (const QJsonValue& v : compObj["include_dirs"].toArray())
                args << "-I" << (driverDir + "/" + v.toString());

            // matiec 头文件 + iec2c 生成的头文件
            args << "-I" << QString(SIM_RUNTIME_DIR) + "/../../../runtime/include" << "-I" << QString(SIM_RUNTIME_DIR) << "-I" << matiecDir + "/lib/C"
                 << "-I" << outDir;
            // 注意：WASI sysroot 自带 time.h，不需要 -include time.h

            // 源文件
            args << wrapperFile << ioFile << iecSources;

            // 输出
            args << "-o" << wasmFile;

            args<<"-Wl,--export=plc_period_ms"<<"-Wl,--export=plc_debug_buffer"<<"-Wl,--export=plc_debug_request";
            // driver ldflags（--no-entry / --export=...）
            for (const QJsonValue& v : compObj["ldflags"].toArray())
                args << v.toString();

            // 项目自定义标志
            if (!m_project->cflags.isEmpty())
                args << m_project->cflags.split(' ', Qt::SkipEmptyParts);
            if (!m_project->ldflags.isEmpty())
                args << m_project->ldflags.split(' ', Qt::SkipEmptyParts);

            proc.start(wasiClang, args);
            if (!proc.waitForFinished(60000)) {
                m_consoleEdit->appendPlainText(tr("       Error: wasi-clang timed out."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            const QString ccOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
            const QString ccErr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            if (!ccOut.isEmpty()) m_consoleEdit->appendPlainText(ccOut);
            if (!ccErr.isEmpty()) m_consoleEdit->appendPlainText(ccErr);
            if (proc.exitStatus()!=QProcess::NormalExit || proc.exitCode() != 0) {
                m_consoleEdit->appendPlainText(tr("       WASM compilation FAILED."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
        }

        const QString imageFile = buildDir + "/" + outputName + ".xcode.bin";
        {
            QFile wasmIn(wasmFile);
            if (!wasmIn.open(QFile::ReadOnly)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot read WASM output."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            const QByteArray wasmBytes = wasmIn.readAll();
            if(wasmBytes.left(8)!=QByteArray::fromHex("0061736d01000000")) {
                m_consoleEdit->appendPlainText(tr("Error: compiler did not produce valid WASM bytecode")); return;
            }

            QFile imageOut(imageFile);
            if (!imageOut.open(QFile::WriteOnly | QFile::Truncate)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot write XCODE download image."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            QDataStream ds(&imageOut);
            ds.setByteOrder(QDataStream::LittleEndian);
            ds << quint32(0x57415300u); // XCODE_WASM_MAGIC, "WAS\0"
            ds << quint32(wasmBytes.size());
            imageOut.write(wasmBytes);
        }

        qint64 wasmSize = QFileInfo(wasmFile).size();
        qint64 imageSize = QFileInfo(imageFile).size();
        const QJsonObject memMap = driver["memory_map"].toObject();
        const qint64 maxImageSize = compObj["max_image_bytes"].toInteger(qint64(memMap["user_flash_size_kb"].toInt(0))*1024);
        if (maxImageSize > 0 && imageSize > maxImageSize) {
            m_consoleEdit->appendPlainText(
                tr("       Error: XCODE image too large: %1 bytes / %2 max")
                    .arg(imageSize).arg(maxImageSize));
            statusBar()->showMessage(tr("Build failed: output too large."), 4000);
            return;
        }

        if (!publish(imageFile)) return;
        m_consoleEdit->appendPlainText("─────────────────────────────────────────");
        m_consoleEdit->appendPlainText(
            tr("[ Build ] SUCCESS  -->  %1  (%2 bytes, wasm %3 bytes)")
            .arg(m_lastBuildOutput).arg(imageSize).arg(wasmSize));
        statusBar()->showMessage(
            tr("Build complete -- %1 (%2 bytes)")
            .arg(QFileInfo(imageFile).fileName()).arg(imageSize), 5000);
        return;
    }

    // ─────────────────────────────────────────────────────────────────
    // ══ NCC 模式：原生编译（arm-gcc / gcc）══
    // ─────────────────────────────────────────────────────────────────

    // Step 4/5: 读取 wrapper 模板，写入构建目录
    m_consoleEdit->appendPlainText(tr("[ 4/5 ] Generating wrapper from driver template ..."));
    m_consoleEdit->appendPlainText(tr("       Driver: %1  [NCC]").arg(driver["name"].toString()));

    const QString templatePath = driverDir + "/" + compObj["template"].toString();
    QString wrapperContent;
    {
        QFile tmpl(templatePath);
        if (!tmpl.open(QFile::ReadOnly | QFile::Text)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot read template: ") + templatePath);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        wrapperContent = QString::fromUtf8(tmpl.readAll());
        wrapperContent.replace("TIZI_GENERATED_SCAN_MS",QString::number(scanNs/1000000));
    }

    if (compObj["runtime_module"].toBool() || m_project->driver == "lpc824") {
        QFile locations(outDir + "/LOCATED_VARIABLES.h");
        if (!locations.open(QFile::ReadOnly)) { m_consoleEdit->appendPlainText(tr("Cannot read located variables")); return; }
        try {
            const auto io = xcodeIoSource(QString::fromUtf8(locations.readAll()), compObj["di_count"].toInt(4), compObj["do_count"].toInt(4), false);
            const auto ioPath = buildDir + "/plc_io.c";
            QFile file(ioPath);
            if (!file.open(QFile::WriteOnly|QFile::Truncate) || file.write(io.toUtf8())<0) throw QString("Cannot write runtime I/O bindings");
            iecSources << ioPath;
        } catch (const QString& e) { m_consoleEdit->appendPlainText(e); return; }
    }
    const QString wrapperFile  = buildDir + "/" + outputName + "_main.c";
    {
        QFile f(wrapperFile);
        if (!f.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write wrapper file."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        f.write(wrapperContent.toUtf8());
    }
    m_consoleEdit->appendPlainText(tr("       OK"));

    // Step 5/5: 编译
    const QString cc      = compObj["cc"].toString("gcc");
    const QString elfFile = buildDir + "/" + outputName + outputSuffix;
    m_consoleEdit->appendPlainText(
        tr("[ 5/5 ] Compiling for \"%1\" (%2) ...").arg(target, cc));
    {
        QProcess proc;
        QStringList args;

        // driver 定义的 cflags
        for (const QJsonValue& v : compObj["cflags"].toArray())
            args << v.toString();

        // driver 定义的 include_dirs（相对于 driverDir）
        for (const QJsonValue& v : compObj["include_dirs"].toArray())
            args << "-I" << (driverDir + "/" + v.toString());

        // matiec lib/C 头文件 + iec2c 生成的头文件
        args << "-I" << QString(SIM_RUNTIME_DIR) + "/../../../runtime/include" << "-I" << QString(SIM_RUNTIME_DIR) << "-I" << matiecDir + "/lib/C"
             << "-I" << outDir
             << "-include" << "time.h";

        // linker script（可选，Embedded 专用）
        const QString ldRel = compObj["linker_script"].toString();
        if (!ldRel.isEmpty())
            args << "-Wl,-T," + driverDir + "/" + ldRel;

        // 源文件：wrapper + matiec 生成的 C 文件
        args << wrapperFile << iecSources;

        // 输出
        args << "-o" << elfFile;

        // driver 定义的 ldflags
        for (const QJsonValue& v : compObj["ldflags"].toArray())
            args << v.toString();

        // 项目级别自定义标志（可覆盖 driver 默认值）
        if (!m_project->cflags.isEmpty())
            args << m_project->cflags.split(' ', Qt::SkipEmptyParts);
        if (!m_project->ldflags.isEmpty())
            args << m_project->ldflags.split(' ', Qt::SkipEmptyParts);

        proc.start(cc, args);
        if (!proc.waitForFinished(60000)) {
            m_consoleEdit->appendPlainText(tr("       Error: compiler timed out."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const QString ccOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        const QString ccErr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!ccOut.isEmpty()) m_consoleEdit->appendPlainText(ccOut);
        if (!ccErr.isEmpty()) m_consoleEdit->appendPlainText(ccErr);
        if (proc.exitCode() != 0) {
            m_consoleEdit->appendPlainText(tr("       Compilation FAILED."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
    }

    // post_build（可选，如 Embedded 的 objcopy .elf -> .bin）
    // 在新的嵌套 compiler 结构中，post_build 在 compiler.ncc 内；
    // 旧扁平结构中在顶层 driver。两处都检查，优先 compObj。
    QString finalOutput = elfFile;
    if (!postBuild.isEmpty()) {
        const QString objcopy = postBuild["objcopy"].toString();
        const QString format = postBuild["format"].toString("binary");
        const QString binFile   = buildDir + "/" + outputName + binSuffix;

        m_consoleEdit->appendPlainText(
            tr("       Post-build: %1 -O %2 ...").arg(objcopy, format));
        {
            QProcess proc;
            proc.start(objcopy, {"-O", format, elfFile, binFile});
            if (!proc.waitForFinished(15000)) {
                m_consoleEdit->appendPlainText(tr("       Error: ") + objcopy + " timed out.");
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            if (proc.exitCode() != 0) {
                const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
                m_consoleEdit->appendPlainText("       " + objcopy + " FAILED: " + err);
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
        }
        finalOutput = binFile;

        // 显示 .bin 大小与容量限制
        qint64 sz    = QFileInfo(binFile).size();
        qint64 maxSz = postBuild["max_size_bytes"].toInteger(0);
        if (maxSz > 0 && sz > maxSz) {
            m_consoleEdit->appendPlainText(
                tr("       Error: output too large: %1 bytes / %2 max")
                    .arg(sz).arg(maxSz));
            statusBar()->showMessage(tr("Build failed: output too large."), 4000);
            return;
        }
        QString sizeStr = maxSz > 0
            ? QString("%1 bytes / %2 max").arg(sz).arg(maxSz)
            : QString("%1 bytes").arg(sz);
        m_consoleEdit->appendPlainText(
            QString("       %1%2  (%3)").arg(outputName, binSuffix, sizeStr));
    }

    m_consoleEdit->appendPlainText("─────────────────────────────────────────");
    if (!publish(finalOutput)) return;
    m_consoleEdit->appendPlainText(
        tr("[ Build ] SUCCESS  -->  %1").arg(m_lastBuildOutput));
    statusBar()->showMessage(
        tr("Build complete -- %1").arg(QFileInfo(finalOutput).fileName()), 5000);
}

// ============================================================
// 下载：打开 DownloadDialog
// ============================================================
QByteArray MainWindow::currentUcodeImage() const
{
    if (!m_project || m_project->mode != "UCODE" || m_project->isDirty() ||
        m_lastBuildIdentity.isEmpty() || m_lastBuildIdentity != DebugSymbols::fingerprint(m_project))
        return {};
    QFile file(m_lastBuildOutput);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto image = file.readAll();
    return QCryptographicHash::hash(image, QCryptographicHash::Sha256).toHex()
           == m_lastUcodeMap["sha256"].toString().toLatin1() ? image : QByteArray();
}

void MainWindow::downloadProject()
{
    if (m_connState != PlcConnState::Connected || m_plcUri.isEmpty()) {
        QMessageBox::information(this, tr("Download"), tr("Please connect to a PLC before downloading."));
        statusBar()->showMessage(tr("Not connected to PLC."), 3000);
        return;
    }

    if (m_plcUri == "SIM://SmartSim") {
        if (!m_project) {
            QMessageBox::warning(this, "SmartSim", tr("Please create or open a project first."));
            return;
        }
        if (m_project->filePath.isEmpty()) {
            QMessageBox::warning(this, "SmartSim", tr("Please save the project before downloading to simulation."));
            return;
        }

        if (!m_projectManager->saveProject()) {
            statusBar()->showMessage(tr("Save failed or cancelled; download stopped."), 5000);
            return;
        }

        const auto image = currentUcodeImage();
        if (m_project->mode == "UCODE" && image.isEmpty()) {
            const auto message = tr("Build the current UCODE project before downloading to SmartSim.");
            appendPlcLog(message);
            statusBar()->showMessage(message, 5000);
            return;
        }
        if (!m_smartSimWindow)
            openSmartSim();
        if (!m_smartSimWindow)
            return;

        statusBar()->showMessage(tr("Downloading program to SmartSim..."), 3000);
        if (m_smartSimWindow->downloadProgram(image, m_lastUcodeMap)) {
            setPlcConnState(PlcConnState::Connected);
            setPlcRunState(PlcRunState::Stopped);
            statusBar()->showMessage(tr("Program downloaded to SmartSim."), 3000);
        } else {
            setPlcRunState(PlcRunState::Error);
            statusBar()->showMessage(tr("SmartSim download failed."), 5000);
        }
        return;
    }

    const QString targetUri=m_plcUri;
    const QString active=m_activePlc;
    if (!active.isEmpty()) {
        bool matched=false;
        for (const auto& p : PlcConnection::all())
            if (p.id==active && p.validationError(m_project).isEmpty() &&
                QUrl(p.uri())==QUrl(PlcConnection::displayUri(targetUri))) matched=true;
        if (!matched || m_connectedDriver!=PlcConnection::projectDriver(m_project)) {
            QMessageBox::warning(this,tr("Download"),tr("PLC settings changed. Reconnect to the target before downloading."));
            return;
        }
    }
    if(m_deviceDebug)m_deviceDebug->disconnectDevice();
    { DownloadDialog dlg(this);dlg.setTargetUri(targetUri);
    if (!active.isEmpty() || QUrlQuery(QUrl(targetUri)).hasQueryItem("token")) dlg.lockTarget();
    if(m_project) {
        const auto driver = DriverModes::read(DriverModes::directory(m_project->driver, m_project->targetType));
        const auto modes = DriverModes::supported(driver);
        dlg.setAllowedModes((modes.contains("UCODE") ? TZ_MODE_UCODE : 0)
                            | (modes.contains("NCC") ? 1 : 0) | (modes.contains("XCODE") ? 2 : 0));
        if (modes.contains("UCODE"))
            dlg.setUcodeTarget(UcodeTarget::fromDriver(DriverModes::compiler(driver, "UCODE")));
        const auto compiler = DriverModes::compiler(driver, m_project->mode);
        const auto limit = compiler["max_image_bytes"].toInteger(driver["memory_map"].toObject()["user_flash_size_kb"].toInteger()*1024);
        if (limit > 0) dlg.setImageLimit(limit);
    }
    if (m_project && !m_project->isDirty() && m_lastBuildIdentity==DebugSymbols::fingerprint(m_project) && !m_lastBuildOutput.isEmpty() && QFileInfo::exists(m_lastBuildOutput)
        && (m_project->mode != "UCODE" || !currentUcodeImage().isEmpty())) {
        dlg.setBinaryPath(m_lastBuildOutput, m_lastUcodeMap["sha256"].toString().toLatin1());
    } else {
        statusBar()->showMessage(tr("No matching build output. Build the current project or select a matching binary."), 5000);
    }
    dlg.exec(); }
    m_plcUri=targetUri;
    m_activePlc=active;
    connectDevice(targetUri);
}

// ============================================================
// Driver 安装：解析 TiZi .cab 包并解压到 <appDir>/drivers/
// ============================================================
//
// .cab 二进制格式（由 tools/pack_driver.py 生成）：
//   [4B]  Magic  b'TZDR'
//   [1B]  Version (== 1)
//   [4B]  Manifest JSON 长度 (uint32 LE)
//   [N]   Manifest JSON (UTF-8)
//   [4B]  文件数量 (uint32 LE)
//   对每个文件：
//     [2B]  相对路径长度 (uint16 LE)
//     [N]   相对路径 (UTF-8, '/' 分隔)
//     [4B]  数据长度 (uint32 LE)
//     [N]   文件内容
//
void MainWindow::installDriverCab(const QString& cabPath, const QString& installBase)
{
    // ── 打开文件 ──────────────────────────────────────────────
    QFile f(cabPath);
    if (!f.open(QFile::ReadOnly)) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Cannot open file:\n") + cabPath);
        return;
    }

    QDataStream ds(&f);
    ds.setByteOrder(QDataStream::LittleEndian);

    // ── 校验 Magic ────────────────────────────────────────────
    char magic[4] = {};
    if (ds.readRawData(magic, 4) != 4 || QByteArray(magic, 4) != "TZDR") {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Not a valid TiZi driver package.\n(Bad magic bytes)"));
        return;
    }

    // ── 校验版本 ──────────────────────────────────────────────
    quint8 version = 0;
    ds >> version;
    if (version != 1) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Unsupported package version: %1\n"
                    "Please update TiZi to install this driver.").arg(version));
        return;
    }

    // ── 读取 Manifest JSON ────────────────────────────────────
    quint32 manifestLen = 0;
    ds >> manifestLen;
    auto invalid = [this] { QMessageBox::critical(this, tr("Driver Install"), tr("Invalid or incomplete driver package.")); };
    if (!manifestLen || manifestLen > 4 * 1024 * 1024 || f.size() > 512 * 1024 * 1024) return invalid();
    QByteArray manifestBytes(static_cast<int>(manifestLen), '\0');
    if (ds.readRawData(manifestBytes.data(), static_cast<int>(manifestLen))
            != static_cast<int>(manifestLen)) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Corrupted package (manifest read error)."));
        return;
    }
    QJsonParseError jerr;
    QJsonDocument manifestDoc = QJsonDocument::fromJson(manifestBytes, &jerr);
    if (manifestDoc.isNull()) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Corrupted package (bad manifest JSON):\n") + jerr.errorString());
        return;
    }
    const QJsonObject manifest  = manifestDoc.object();
    const QString dirName       = manifest["dir_name"].toString();
    const QString driverName    = manifest["name"].toString();
    const QString description   = manifest["description"].toString();

    // mode 可能是字符串或数组，统一转为可读字符串
    QString modeStr;
    if (manifest["mode"].isArray())
        modeStr = QString::fromUtf8(
            QJsonDocument(manifest["mode"].toArray())
            .toJson(QJsonDocument::Compact));
    else
        modeStr = manifest["mode"].toString();

    if (!QRegularExpression("^[A-Za-z0-9_-][A-Za-z0-9_.-]*$").match(dirName).hasMatch() || dirName.endsWith('.')) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Corrupted package (missing dir_name in manifest)."));
        return;
    }

    // ── 读取文件数量 ──────────────────────────────────────────
    quint32 fileCount = 0;
    ds >> fileCount;
    const auto hashes = manifest["sha256"].toObject();
    if (!fileCount || fileCount > 32768 || (manifest.contains("sha256") && hashes.size() != fileCount))
        return invalid();

    // ── 确认安装路径 ──────────────────────────────────────────
    const QString installDir  = installBase + "/" + dirName;

    QString confirmMsg =
        tr("Install driver:\n\n"
                "  Name:  %1\n"
                "  Mode:  %2\n"
                "  Files: %3\n\n"
                "Install to:\n  %4\n\n"
                "Continue?")
        .arg(driverName, modeStr)
        .arg(fileCount)
        .arg(installDir);

    if (!description.isEmpty())
        confirmMsg.prepend(description + "\n\n");

    const auto btn = QMessageBox::question(this, tr("Install Driver"), confirmMsg);
    if (btn != QMessageBox::Yes)
        return;

    // ── 解压文件 ──────────────────────────────────────────────
    if (!QDir().mkpath(installBase) || QFileInfo(installDir).isSymLink()) return invalid();
    QTemporaryDir staging(installBase + "/.install-XXXXXX");
    if (!staging.isValid()) return invalid();
    const auto incoming = staging.filePath("incoming");
    const auto backup = staging.filePath("backup");
    QSet<QString> names;
    int extracted = 0;
    for (quint32 i = 0; i < fileCount; ++i) {
        quint16 pathLen = 0;
        ds >> pathLen;
        if (!pathLen || pathLen > 4096) return invalid();
        auto raw = f.read(pathLen);
        const auto path = QString::fromUtf8(raw);
        if (raw.size() != pathLen || path.toUtf8() != raw || path.contains(QChar::Null) ||
            path.contains('\\') || path.contains(':') || path.startsWith('/') ||
            names.contains(path.toCaseFolded())) return invalid();
        for (const auto& part : path.split('/'))
            if (part.isEmpty() || part.startsWith('.') || part.endsWith('.') || part.endsWith(' ')) return invalid();
        names.insert(path.toCaseFolded());
        quint32 size = 0;
        ds >> size;
        if (ds.status() != QDataStream::Ok || size > f.bytesAvailable() || size > 128 * 1024 * 1024) return invalid();
        auto data = f.read(size);
        if (data.size() != size || (!hashes.isEmpty() &&
            QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != hashes[path].toString().toLatin1()))
            return invalid();
        if (path == "driver.json" && QJsonDocument::fromJson(data).object().isEmpty()) return invalid();
        QFile out(incoming + "/" + path);
        if (!QDir().mkpath(QFileInfo(out).absolutePath()) || !out.open(QFile::NewOnly | QFile::WriteOnly) ||
            out.write(data) != size || !out.flush()) return invalid();
        ++extracted;
    }
    if (!f.atEnd() || !QFileInfo(incoming + "/driver.json").isFile()) return invalid();
    QDir dir;
    const bool existed = dir.exists(installDir);
    if (existed && !dir.rename(installDir, backup)) return invalid();
    if (!dir.rename(incoming, installDir)) {
        if (existed && !dir.rename(backup, installDir)) {
            staging.setAutoRemove(false);
            QMessageBox::critical(this, tr("Driver Install"), tr("Restore the previous driver from %1.").arg(backup));
            return;
        }
        return invalid();
    }
    m_libraryPanel->setProject(m_project);

    emit plcDriverInstalled(dirName);
    emit plcConnectionsChanged();
    // ── 安装成功 ──────────────────────────────────────────────
    m_consoleEdit->appendPlainText(
        tr("[ Driver ] Installed \"%1\"  →  %2  (%3 files)")
        .arg(driverName, installDir).arg(extracted));
    m_consoleTabs->setCurrentWidget(m_consoleEdit);
    statusBar()->showMessage(
        tr("Driver \"%1\" installed.").arg(driverName), 4000);

    QMessageBox::information(this, tr("Driver Install"),
        tr("Driver \"%1\" installed successfully.\n\n"
                "Location: %2\n"
                "Files: %3")
        .arg(driverName, installDir).arg(extracted));
}

// ============================================================
// 状态栏：PLC 连接状态指示器
// ============================================================

// 生成圆形 LED 的 QLabel stylesheet
QString MainWindow::ledStyle(const QString& color)
{
    return QString(
        "background-color: %1;"
        "border-radius: 6px;"
        "border: 1px solid rgba(0,0,0,0.25);"
    ).arg(color);
}

QString MainWindow::debugValueText(const QVariant& value) {return DebugValue::text(value);}
QVariant MainWindow::parseDebugForceValue(const QString& type,const QString& text,bool* ok) {
    bool valid=false;auto value=DebugValue::parse(type,text,&valid);if(ok)*ok=valid;return value;
}

void MainWindow::setupStatusBar()
{
    m_projectPath = new QLabel;
    m_projectPath->setTextFormat(Qt::PlainText);
    m_projectPath->setStyleSheet("color: white;");
    m_projectPath->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_projectPath->installEventFilter(this);
    statusBar()->addWidget(m_projectPath, 1);

    // ── 连接状态区（左侧组）──────────────────────────────────
    auto* connFrame = new QFrame();
    connFrame->setFrameShape(QFrame::StyledPanel);
    connFrame->setContentsMargins(0, 0, 0, 0);
    auto* connLay = new QHBoxLayout(connFrame);
    connLay->setContentsMargins(6, 1, 6, 1);
    connLay->setSpacing(5);

    // 小图标（插头）
    auto* connIcon = new QLabel();
    connIcon->setPixmap(QPixmap(":/images/Connect.png")
                            .scaled(14, 14, Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation));
    connLay->addWidget(connIcon);

    // LED
    m_connLed = new QLabel();
    m_connLed->setFixedSize(12, 12);
    m_connLed->setStyleSheet(ledStyle("#888888"));
    connLay->addWidget(m_connLed);

    // 文字
    m_connLabel = new QLabel;
    m_connLabel->setMinimumWidth(100);
    connLay->addWidget(m_connLabel);

    // PLC URI（连接后显示）
    m_uriLabel = new QLabel();
    m_uriLabel->setStyleSheet("color: #666666; font-size: 10px;");
    m_uriLabel->hide();
    connLay->addWidget(m_uriLabel);

    // 点击整个区域 → 连接/断开对话框
    connFrame->setCursor(Qt::PointingHandCursor);
    connFrame->installEventFilter(this);
    connFrame->setProperty("plcConnFrame", true);

    // ── 分隔线 ──────────────────────────────────────────────
    auto* sep = new QFrame();
    sep->setFrameShape(QFrame::VLine);
    sep->setFrameShadow(QFrame::Sunken);

    // ── 运行状态区 ──────────────────────────────────────────
    auto* stateFrame = new QFrame();
    stateFrame->setFrameShape(QFrame::StyledPanel);
    auto* stateLay = new QHBoxLayout(stateFrame);
    stateLay->setContentsMargins(6, 1, 6, 1);
    stateLay->setSpacing(5);

    auto* stateIcon = new QLabel("PLC:");
    stateIcon->setStyleSheet("font-weight: bold; font-size: 10px;");
    stateLay->addWidget(stateIcon);

    m_stateLed = new QLabel();
    m_stateLed->setFixedSize(12, 12);
    m_stateLed->setStyleSheet(ledStyle("#888888"));
    stateLay->addWidget(m_stateLed);

    m_stateLabel = new QLabel;
    m_stateLabel->setMinimumWidth(70);
    stateLay->addWidget(m_stateLabel);

    // ── 添加到状态栏（永久控件显示在右侧）──────────────────
    statusBar()->addPermanentWidget(connFrame);
    statusBar()->addPermanentWidget(sep);
    statusBar()->addPermanentWidget(stateFrame);

    // 初始状态
    setPlcConnState(PlcConnState::Disconnected);
    setPlcRunState(PlcRunState::Unknown);
    connect(&UiLanguage::instance(), &UiLanguage::changed, this, [this] {
        if (auto* root = m_projectTree->topLevelItem(0)) {
            for (int i=0; i<root->childCount(); ++i)
                if (root->child(i)->data(0,Qt::UserRole).toString()=="fb-group")
                    root->child(i)->setText(0,tr("Function Blocks"));
        }
        if (m_projPropSubWin && m_project)
            m_projPropSubWin->setWindowTitle(tr("Project — %1").arg(m_project->projectName));
        updateConnectionText();
        setPlcRunState(m_runState);
        for (auto* button : findChildren<QPushButton*>())
            if (button->property("debugCapability").isValid() && !button->toolTip().isEmpty())
                button->setToolTip(tr("Unavailable for the current connection or program"));
    });
}

// A language switch must not reconnect the PLC or reset debug controls.
void MainWindow::updateConnectionText()
{
    const bool connected = m_connState == PlcConnState::Connected;
    const bool connecting = m_connState == PlcConnState::Connecting;
    m_connLabel->setText(connected ? tr("Connected") : connecting ? tr("Connecting…") : tr("Disconnected"));
    const auto label = connected ? tr("Disconnect from PLC") : connecting ? tr("Connecting…") : tr("Connect to PLC");
    m_aConnect->setText(label);
    m_aConnect->setToolTip(label);
}

// ── 更新连接状态 LED + 文字 ───────────────────────────────────
void MainWindow::setPlcConnState(PlcConnState state)
{
    m_connState = state;
    updateConnectionText();
    const char* color = state == PlcConnState::Connected ? "#4CAF50" :
                        state == PlcConnState::Connecting ? "#FFC107" : "#888888";
    m_connLed->setStyleSheet(ledStyle(color));

    // URI 仅在已连接时显示
    if (state == PlcConnState::Connected && !m_plcUri.isEmpty()) {
        m_uriLabel->setText(PlcConnection::displayUri(m_plcUri));
        m_uriLabel->show();
    } else {
        m_uriLabel->hide();
    }

    const bool connected = state == PlcConnState::Connected;
    const bool connecting = state == PlcConnState::Connecting;
    if (auto* online = findChild<QAction*>("plcOnlineAction")) {
        const QSignalBlocker blocker(online);
        online->setChecked(connected);
        online->setEnabled(!connecting);
    }
    findChild<QAction*>("plcMonitor")->setEnabled(connected);
    m_aConnect->setIcon(makeLdIcon(connected ? "disconnect" : "connect"));
    m_aConnect->setEnabled(!connecting);
    const bool sim = m_plcUri == "SIM://SmartSim";
    m_plcControls->setEnabled(connected && (!sim || (m_smartSimWindow && m_smartSimWindow->programReady())));
    if (m_aTransfer) m_aTransfer->setEnabled(connected);

    // 未连接时重置运行状态
    if (state == PlcConnState::Disconnected) {
        setPlcRunState(PlcRunState::Unknown);
        setDebugCapabilities(false, false, false, false);
    }
}

// ── 更新运行状态 LED + 文字 ───────────────────────────────────
void MainWindow::setPlcRunState(PlcRunState state)
{
    m_runState = state;
    if (m_pcLabel && state != PlcRunState::Paused && !m_pcLabel->text().isEmpty())
        showExecution(TZ_HALT_NONE, 0, m_breakpoints, m_conditionalPoints);
    struct { const char* color; QString text; } cfg[] = {
        { "#888888", tr("Unknown") },   // Unknown
        { "#FF7043", tr("Stopped") },   // Stopped
        { "#4CAF50", tr("Running") },   // Running
        { "#FFC107", tr("Paused")  },   // Paused
        { "#F44336", tr("Error")   },   // Error
    };
    int i = static_cast<int>(state);
    m_stateLed->setStyleSheet(ledStyle(cfg[i].color));
    m_stateLabel->setText(cfg[i].text);
}

// ── 过滤事件：点击连接区域 → 打开连接对话框 ──────────────────
bool MainWindow::jumpToUcodeDiagnostic(const QString& message)
{
    if (!m_project || m_project->mode != "UCODE" || m_project->pous.isEmpty() ||
        m_ucodeSourceHash.isEmpty()) return false;
    static const QRegularExpression position(R"(project\.st:(\d+)(?::(\d+)|-(\d+)\.\.(\d+)-(\d+))?)");
    const auto location = position.match(message);
    const auto element = QRegularExpression(R"(\b(?:Element |localId |LD #)(\d+)\b)").match(message);
    const auto variable = QRegularExpression(R"(\bVAR (\w+): )").match(message);
    if (!location.hasMatch() && !element.hasMatch() && !variable.hasMatch()) return false;

    QFile original(m_project->filePath);
    if (m_project->isDirty() || !original.open(QIODevice::ReadOnly | QIODevice::Text) ||
        QCryptographicHash::hash(original.readAll(), QCryptographicHash::Sha256) != m_ucodeSourceHash) {
        statusBar()->showMessage(tr("Source changed. Rebuild to refresh diagnostics."), 4000);
        return true;
    }
    auto* pou = m_project->pous.first();
    const int line = location.captured(1).toInt() - 1;
    const bool inFile = line >= 0 && line < m_ucodeBuildLines.size();
    int unitStart = 0;
    if (m_project->pous.size() > 1) {
        static const QRegularExpression header(R"(^(?:PROGRAM|FUNCTION_BLOCK|FUNCTION)\s+(\w+))");
        QString name;
        for (int i = inFile ? line : -1; i >= 0; --i) {
            const auto match = header.match(m_ucodeBuildLines[i]);
            if (!match.hasMatch()) continue;
            unitStart = i;
            name = match.captured(1);
            break;
        }
        if (name.isEmpty()) name = QRegularExpression(R"(POU (\w+):)").match(message).captured(1);
        pou = m_project->findPou(name);
        if (!pou) return false;
    }
    if (pou->language == PouLanguage::LD || pou->language == PouLanguage::FBD || pou->language == PouLanguage::SFC) {
        int id = element.hasMatch() ? element.captured(1).toInt() : -1;
        // A generated temporary has no row in the user's variable table.
        // Follow its assignment to the node instead of guessing from its name.
        int generatedLine = inFile ? line : -1;
        if (inFile && id < 0) {
            static const QRegularExpression temp(R"(^\s*\(\* TIZI_TEMP \*\)\s+(\w+)\s*:)");
            const auto match = temp.match(m_ucodeBuildLines[line]);
            if (match.hasMatch()) {
                const QRegularExpression assignment("^\\s*" + match.captured(1) + "\\s*:=");
                generatedLine = -1;
                for (int i = line + 1; i < m_ucodeBuildLines.size(); ++i) {
                    if (m_ucodeBuildLines[i].startsWith("END_") && m_ucodeBuildLines[i] != "END_VAR") break;
                    if (!assignment.match(m_ucodeBuildLines[i]).hasMatch()) continue;
                    if (generatedLine >= 0) return false; // Multiple writers are ambiguous.
                    generatedLine = i;
                }
            }
        }
        static const QRegularExpression marker(R"(^\s*\(\* TIZI_LD (\d+) \*\)$)");
        for (int i = generatedLine; id < 0 && i >= unitStart; --i) {
            if (m_ucodeBuildLines[i] == "END_PROGRAM") break;
            const auto match = marker.match(m_ucodeBuildLines[i]);
            if (match.hasMatch()) id = match.captured(1).toInt();
        }
        if (id >= 0) {
            openPouTab(pou);
            auto* scene = m_sceneMap.value(pou);
            return scene && scene->selectElement(id);
        }
    }
    if (!inFile && !variable.hasMatch()) return false;
    const int marker = m_ucodeBuildLines.indexOf("  (* TIZI_ST_BODY *)", unitStart);
    if ((pou->language == PouLanguage::ST || pou->language == PouLanguage::IL) && marker >= 0 && line > marker) {
        const int row = line - marker - 1;
        if (row > pou->code.count('\n')) return false;
        openPouTab(pou);
        auto* window = m_subWinPouMap.key(pou);
        if (!window) return false;
        auto* editor = window->findChild<QPlainTextEdit*>("stEditor");
        if (!editor) return false;
        const auto block = editor->document()->findBlockByNumber(row);
        if (!block.isValid()) return false;
        QTextCursor cursor(block);
        // ST generation adds two leading spaces. Python counts Unicode
        // code points, matiec uses inclusive UTF-8 byte ranges, Qt uses UTF-16.
        const auto text = block.text();
        if (!location.captured(2).isEmpty()) {
            const auto points = text.toUcs4();
            const auto offset = qBound(0, location.captured(2).toInt() - 3, int(points.size()));
            const auto column = QString::fromUcs4(points.constData(), offset).size();
            cursor.setPosition(block.position() + column);
            cursor.select(QTextCursor::WordUnderCursor);
        } else if (!location.captured(3).isEmpty() && location.captured(4).toInt() == line + 1) {
            const auto bytes = text.toUtf8();
            int start = location.captured(3).toInt() - 3;
            int end = location.captured(5).toInt() - 2;
            // matiec can count the first token of a program twice. Only
            // correct a shifted span when both identifier boundaries agree.
            const auto identifier = [&](int i) {
                if (i < 0 || i >= bytes.size()) return false;
                const char c = bytes[i];
                return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            };
            if (start > 0 && !identifier(start-2) && identifier(start-1) &&
                identifier(end-2) && !identifier(end-1)) {
                --start;
                --end;
            }
            if (start >= 0 && start < end && end <= bytes.size()) {
                cursor.setPosition(block.position() + QString::fromUtf8(bytes.first(start)).size());
                cursor.setPosition(block.position() + QString::fromUtf8(bytes.first(end)).size(), QTextCursor::KeepAnchor);
            } else cursor.select(QTextCursor::LineUnderCursor);
        } else cursor.select(QTextCursor::LineUnderCursor);
        editor->setTextCursor(cursor);
        editor->centerCursor();
        editor->setFocus();
        return true;
    }
    const auto decl = m_ucodeBuildLines.value(line);
    const auto declaration = QRegularExpression(R"(^\s*(\w+)\s+(?:AT\s+\S+\s+)?:)").match(decl);
    const auto name = inFile ? declaration.captured(1) : variable.captured(1);
    if (name.isEmpty()) return false;
    for (int i = 0; i < pou->variables.size(); ++i) {
        if (pou->variables[i].name.compare(name, Qt::CaseInsensitive)) continue;
        openPouTab(pou);
        auto* window = m_subWinPouMap.key(pou);
        if (!window) return false;
        auto* table = window->findChild<QTableWidget*>("varTable");
        if (!table) return false;
        const int initial = decl.indexOf(":=");
        const int column = location.captured(location.captured(3).isEmpty() ? 2 : 3).toInt() - 1;
        int field = (decl.contains(" AT ") || (!inFile && message.contains("AT "))) ? 6 : 3;
        if (initial >= 0 && column > initial) field = 4;
        if (message.contains("RETAIN") && !pou->variables[i].qualifier.isEmpty()) field = 7;
        table->setCurrentCell(i, field);
        table->scrollToItem(table->currentItem());
        table->setFocus();
        return true;
    }
    return false;
}

bool MainWindow::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == m_projectPath && (ev->type() == QEvent::Resize || ev->type() == QEvent::FontChange))
        updateProjectPath();
    if (ev->type() == QEvent::MouseButtonDblClick) {
        auto* event = static_cast<QMouseEvent*>(ev);
        if (event->button() == Qt::LeftButton) {
            if (m_consoleEdit && obj == m_consoleEdit->viewport() &&
                jumpToUcodeDiagnostic(m_consoleEdit->cursorForPosition(event->pos()).block().text())) return true;
            if (m_plcLogEdit && obj == m_plcLogEdit->viewport()) {
                const auto block = m_plcLogEdit->cursorForPosition(event->pos()).block();
                const auto* location = dynamic_cast<UcodeLogLocation*>(block.userData());
                if (location && location->sourceHash == m_ucodeSourceHash &&
                    jumpToUcodeDiagnostic(block.text())) return true;
            }
        }
    }
    if (obj->property("plcConnFrame").toBool() &&
        ev->type() == QEvent::MouseButtonRelease)
    {
        connectToPlc();
        return true;
    }
    return QMainWindow::eventFilter(obj, ev);
}

// ── 连接 / 断开 PLC 对话框─────────────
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

// ============================================================
// 视图缩放
// ============================================================

// 从当前活跃的 MDI 子窗口中找到 LadderView
LadderView* MainWindow::activeView() const
{
    QMdiSubWindow* sw = m_mdiArea ? m_mdiArea->activeSubWindow() : nullptr;
    if (!sw) return nullptr;
    return sw->findChild<LadderView*>();
}

void MainWindow::zoomIn()
{
    if (LadderView* v = activeView()) {
        // 限制最大缩放 5×
        if (v->transform().m11() < 5.0)
            v->scale(1.25, 1.25);
    }
}

void MainWindow::zoomOut()
{
    if (LadderView* v = activeView()) {
        // 限制最小缩放 0.05×
        if (v->transform().m11() > 0.05)
            v->scale(1.0 / 1.25, 1.0 / 1.25);
    }
}

void MainWindow::zoomFit()
{
    LadderView* v = activeView();
    if (!v || !v->scene()) return;

    QRectF r = v->scene()->itemsBoundingRect().adjusted(-40, -40, 40, 40);
    if (r.isEmpty()) r = QRectF(0, 0, 800, 600);
    v->fitInView(r, Qt::KeepAspectRatio);
}

// ============================================================
// 窗口标题：项目名 [*] — TiZi
// ============================================================
void MainWindow::updateProjectPath()
{
    const QString path = m_project && !m_project->filePath.isEmpty()
        ? QDir::toNativeSeparators(QFileInfo(m_project->filePath).absoluteFilePath()) : QString();
    if (m_projectPath->toolTip() != path) m_projectPath->setToolTip(path);
    m_projectPath->setText(m_projectPath->fontMetrics().elidedText(
        path, Qt::ElideMiddle, m_projectPath->contentsRect().width()));
}

void MainWindow::updateWindowTitle()
{
    updateProjectPath();
    if (!m_project) {
        setWindowTitle(tr("TiZi PLC Editor"));
        return;
    }
    const QString dirty = m_project->isDirty() ? " *" : "";
    setWindowTitle(tr("%1%2 — TiZi PLC Editor")
                       .arg(m_project->projectName)
                       .arg(dirty));
}

// ============================================================
// 主题切换
// ============================================================
void MainWindow::applyTheme(const QString& qrcPath)
{
    QFile f(qrcPath);
    if (!f.open(QFile::ReadOnly)) return;

    qApp->setStyleSheet(QString::fromUtf8(f.readAll()));
    m_currentTheme = qrcPath;
    for (auto* highlighter : findChildren<StHighlighter*>())
        highlighter->setDarkTheme(qrcPath.contains("dark_theme"));

    // 同步 QPalette —— macOS 上 QTreeWidget viewport 直接读 palette，不读 QSS
    const bool dark = qrcPath.contains("dark_theme");
    QPalette pal = qApp->palette();
    if (dark) {
        pal.setColor(QPalette::Window,          QColor("#1E1E1E"));
        pal.setColor(QPalette::WindowText,      QColor("#D4D4D4"));
        pal.setColor(QPalette::Base,            QColor("#252526"));
        pal.setColor(QPalette::AlternateBase,   QColor("#1E1E1E"));
        pal.setColor(QPalette::Text,            QColor("#D4D4D4"));
        pal.setColor(QPalette::Button,          QColor("#3C3C3C"));
        pal.setColor(QPalette::ButtonText,      QColor("#D4D4D4"));
        pal.setColor(QPalette::Highlight,       QColor("#094771"));
        pal.setColor(QPalette::HighlightedText, QColor("#FFFFFF"));
        pal.setColor(QPalette::ToolTipBase,     QColor("#252526"));
        pal.setColor(QPalette::ToolTipText,     QColor("#D4D4D4"));
        pal.setColor(QPalette::PlaceholderText, QColor("#6E6E6E"));
    } else {
        pal.setColor(QPalette::Window,          QColor("#F0F0F0"));
        pal.setColor(QPalette::WindowText,      QColor("#1A1A1A"));
        pal.setColor(QPalette::Base,            QColor("#FFFFFF"));
        pal.setColor(QPalette::AlternateBase,   QColor("#F7F9FC"));
        pal.setColor(QPalette::Text,            QColor("#1A1A1A"));
        pal.setColor(QPalette::Button,          QColor("#E8E8E8"));
        pal.setColor(QPalette::ButtonText,      QColor("#1A1A1A"));
        pal.setColor(QPalette::Highlight,       QColor("#0078D7"));
        pal.setColor(QPalette::HighlightedText, QColor("#FFFFFF"));
        pal.setColor(QPalette::ToolTipBase,     QColor("#FFFFFF"));
        pal.setColor(QPalette::ToolTipText,     QColor("#1A1A1A"));
        pal.setColor(QPalette::PlaceholderText, QColor("#999999"));
    }
    qApp->setPalette(pal);

    // 强制所有顶层及子控件刷新 palette（macOS 有时需要显式通知）
    for (QWidget* w : qApp->allWidgets())
        w->setPalette(pal);

    // 通知所有已打开的图形场景重绘背景
    for (PlcOpenViewer* scene : m_sceneMap)
        scene->update();
}

void MainWindow::updateEditButtons()
{
    if (!m_debuggerTable) return;
    const int row = m_debuggerTable->currentRow();
    const auto* v = m_debugWritable && !m_scanSuspended && row >= 0 && row < m_lastDebugValues.size() ? &m_lastDebugValues[row] : nullptr;
    if (auto* button = findChild<QPushButton*>("debugWrite")) button->setEnabled(v && v->writable);
    if (auto* button = findChild<QPushButton*>("debugForce")) button->setEnabled(v && v->forceable);
    if (auto* button = findChild<QPushButton*>("debugRelease")) button->setEnabled(v && v->forceable && v->forced);
}

void MainWindow::setDebugCapabilities(bool symbolic,bool step,bool reset,bool condition) {
    m_debugWritable = symbolic;
    const bool execution = step && m_project && m_project->mode == "UCODE" &&
        (m_plcUri == "SIM://SmartSim" || (m_deviceDebug && m_deviceDebug->supportsExecution()));
    const bool frames = execution && (m_plcUri == "SIM://SmartSim" || m_deviceDebug->supportsFrames());
    findChild<QAction*>("togglePoint")->setEnabled(execution);
    findChild<QAction*>("stepInstruction")->setEnabled(execution);
    findChild<QAction*>("conditionalPoint")->setEnabled(frames);
    if (!execution && m_pcLabel) showExecution(TZ_HALT_NONE, 0, {});
    for(auto* button:findChildren<QPushButton*>()) {
        const auto capability=button->property("debugCapability").toString();if(capability.isEmpty())continue;
        const bool enabled = capability == "symbolic" ? symbolic :
            capability == "step" ? step : capability == "reset" ? reset :
            capability == "condition" ? condition : capability == "execution" ? execution :
            capability == "frames" ? frames :
            m_plcControls->isEnabled();
        button->setEnabled(enabled);button->setToolTip(enabled?QString():tr("Unavailable for the current connection or program"));
    }
    updateEditButtons();
}

void MainWindow::refreshDebugInstances(const QJsonObject& manifest) {
    m_debugManifest=manifest;const auto selected=m_debugInstance->currentData().toString();const QSignalBlocker blocker(m_debugInstance);m_debugInstance->clear();
    for(const auto& value:manifest["instances"].toArray()){const auto instance=value.toObject();const QString path=instance["path"].toString();m_debugInstance->addItem(path+" ("+instance["pou"].toString()+")",path);}
    const int previous=m_debugInstance->findData(selected);if(previous>=0)m_debugInstance->setCurrentIndex(previous);refreshGraphDebug();
}
QString MainWindow::graphInstance(const PouModel* pou) const
{
    QStringList candidates;
    for (const auto& value : m_debugManifest["instances"].toArray()) {
        const auto instance = value.toObject();
        if (!instance["pou"].toString().compare(pou->name, Qt::CaseInsensitive))
            candidates << instance["path"].toString();
    }
    const auto current = m_debugInstance->currentData().toString();
    if (candidates.contains(current)) return current;
    return candidates.size() == 1 ? candidates.first() : QString();
}

void MainWindow::refreshGraphDebug() {
    for(auto it=m_sceneMap.cbegin();it!=m_sceneMap.cend();++it) {
        QMap<QString,QVariant> local;
        const auto prefix = graphInstance(it.key());
        if(m_monitorEnabled && !prefix.isEmpty())for(const auto& v:m_lastDebugValues)if(v.value.isValid() && v.name.startsWith(prefix+"."))local[v.name.mid(prefix.size()+1).toUpper()]=v.value;
        it.value()->setOnlineValues(local);
    }
}
// Body and map lines are one-based. The editor uses zero-based block numbers.
int MainWindow::ucodeBodyLine(const PouModel* pou) const
{
    if (!pou || (pou->language != PouLanguage::ST && pou->language != PouLanguage::IL)) return -1;
    static const QRegularExpression header(R"(^(?:PROGRAM|FUNCTION_BLOCK|FUNCTION)\s+(\w+))");
    bool inside = false;
    for (int i = 0; i < m_ucodeBuildLines.size(); ++i) {
        const auto match = header.match(m_ucodeBuildLines[i]);
        if (match.hasMatch()) inside = !match.captured(1).compare(pou->name, Qt::CaseInsensitive);
        if (inside && m_ucodeBuildLines[i] == "  (* TIZI_ST_BODY *)") return i + 2;
    }
    return -1;
}

QList<int> MainWindow::currentLinePoints()
{
    auto* window = m_mdiArea->currentSubWindow();
    if (!window) {
        const auto recent = m_mdiArea->subWindowList(QMdiArea::ActivationHistoryOrder);
        if (!recent.isEmpty()) window = recent.last();
    }
    auto* editor = window ? window->findChild<QPlainTextEdit*>("stEditor") : nullptr;
    const int first = ucodeBodyLine(m_subWinPouMap.value(window));
    QList<int> matches;
    if (currentUcodeImage().isEmpty()) return {};
    auto* pou = m_subWinPouMap.value(window);
    if (auto* scene = m_sceneMap.value(pou)) {
        const auto key = scene->selectedTarget();
        const auto instance = graphInstance(pou);
        if (key.isEmpty() || instance.isEmpty()) return {};
        const auto frames = m_lastUcodeMap["frames"].toArray();
        for (const auto& value : m_lastUcodeMap["graph"].toArray()) {
            const auto loc = value.toObject();
            const auto frame = frames.at(loc["frame"].toInt(-1)).toObject();
            if (frame["path"].toString() != instance || PlcOpenViewer::targetKey(loc) != key) continue;
            const int pc = loc["start"].toInt(-1);
            if (pc >= 0 && !matches.contains(pc)) {
                matches << pc;
                int shared = 0;
                for (const auto& candidate : m_lastUcodeMap["graph"].toArray())
                    if (candidate.toObject()["start"].toInt(-1) == pc) ++shared;
                if (shared > 1)
                    statusBar()->showMessage(tr("%1 elements share this breakpoint at PC %2.").arg(shared).arg(pc), 6000);
                m_graphTargets[pc] = key;
            }
        }
        return matches;
    }
    if (editor && first > 0) {
        const int line = first + editor->textCursor().blockNumber();
        int previous = -1;
        for (const QJsonValue span : m_lastUcodeMap["instructions"].toArray()) {
            const int start = span["start"].toInt();
            if (span["line"].toInt() != line || span["end"].toInt() <= start) continue;
            if (previous != start) matches << start;
            previous = span["end"].toInt();
        }
    }
    return matches;
}

void MainWindow::toggleUcodeBreakpoint()
{
    const auto matches = currentLinePoints();
    if (matches.isEmpty()) {
        statusBar()->showMessage(tr("Select an executable line, graphical element or wire in the current build."), 4000);
        return;
    }
    if (matches == m_conditionalPoints) {
        if (m_plcUri == "SIM://SmartSim" && m_smartSimWindow)
            m_smartSimWindow->submit([&] { return m_smartSimWindow->setConditionalBreakpoints({}, {}, {}, {}); });
        else m_deviceDebug->setConditionalBreakpoints({}, {}, {}, {});
        return;
    }
    auto points = m_breakpoints;
    if (points.contains(matches.first())) {
        for (int pc : matches) points.removeAll(pc);
    } else {
        points.append(matches);
        std::sort(points.begin(), points.end());
    }
    applyBreakpoints(points);
}

void MainWindow::applyBreakpoints(QList<int> points)
{
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() > TZ_POINT_MAX) {
        statusBar()->showMessage(tr("A maximum of %1 instruction breakpoints is supported.").arg(TZ_POINT_MAX), 4000);
        return;
    }
    if (m_plcUri == "SIM://SmartSim" && m_smartSimWindow) m_smartSimWindow->submit([&] { return m_smartSimWindow->setBreakpoints(points); });
    else m_deviceDebug->setBreakpoints(points);
}

void MainWindow::showCallStack(int frame, int line, int column)
{
    const auto frames = m_lastUcodeMap["frames"].toArray();
    while (frame >= 0 && frame < frames.size()) {
        const auto entry = frames.at(frame).toObject();
        const auto label = QString("%1 · %2 · project.st:%3")
            .arg(entry["path"].toString(), entry["pou"].toString()).arg(line);
        m_callStack->addItem(label, QString("project.st:%1:%2").arg(line).arg(column));
        // The linker creates parents before expanding their children.
        const int parent = entry["parent"].toInt(-1);
        if (parent >= frame) break;
        frame = parent;
        line = entry["line"].toInt();
        column = entry["column"].toInt();
    }
    m_callStack->setVisible(m_callStack->count() > 0);
}

void MainWindow::showExecution(int reason, int pc, const QList<int>& points,
                               const QList<int>& conditional, quint32 acc, quint64 wide)
{
    m_breakpoints = points;
    m_conditionalPoints = conditional;
    for (int point : points) m_disabledPoints.removeAll(point);
    if (!conditional.isEmpty()) m_disabledCondition.clear();
    refreshPoints();
    m_graphTargets.removeIf([&](auto it) { return !points.contains(it.key()) && !conditional.contains(it.key()); });
    m_callStack->clear();
    m_callStack->hide();
    m_registerLabel->hide();
    m_scanSuspended = reason == TZ_HALT_BREAK || reason == TZ_HALT_STEP;
    updateEditButtons();
    m_executionLine = -1;
    m_executionPc = -1;
    m_pcLabel->clear();
    if (reason && !currentUcodeImage().isEmpty()) {
        m_pcLabel->setText(QString("PC %1").arg(pc));
        if (m_scanSuspended && (m_plcUri == "SIM://SmartSim" || m_deviceDebug->supportsFrames())) {
            const auto registers = QString("\nACC  0x%1\nWIDE 0x%2")
                .arg(acc, 8, 16, QChar('0')).arg(wide, 16, 16, QChar('0'));
            m_registerLabel->setProperty("registers", registers);
            m_registerLabel->setText(tr("Suspended scan") + registers);
            m_registerLabel->show();
        }
        statusBar()->showMessage(reason == TZ_HALT_CONDITION ? tr("Pause condition met.") :
            reason == TZ_HALT_BREAK ? tr("Breakpoint reached.") : tr("Instruction completed."), 3000);
        for (const QJsonValue span : m_lastUcodeMap["instructions"].toArray()) {
            if (pc < span["start"].toInt() || pc >= span["end"].toInt()) continue;
            m_executionLine = span["line"].toInt();
            m_executionPc = span["start"].toInt();
            const auto frame = m_lastUcodeMap["frames"].toArray().at(span["frame"].toInt(-1)).toObject();
            const int instance = m_debugInstance->findData(frame["path"].toString());
            if (instance >= 0 && span["node"].toInt(-1) >= 0) m_debugInstance->setCurrentIndex(instance);
            showCallStack(span["frame"].toInt(-1), m_executionLine, span["column"].toInt());
            if (jumpToUcodeDiagnostic(QString("project.st:%1:%2").arg(m_executionLine).arg(span["column"].toInt()))
                && m_graphTargets.contains(m_executionPc)) {
                auto* pou = m_subWinPouMap.value(m_mdiArea->currentSubWindow());
                if (auto* scene = m_sceneMap.value(pou)) scene->selectTarget(m_graphTargets.value(m_executionPc));
            }
            break;
        }
    }
    refreshExecutionMarks();
}

void MainWindow::refreshExecutionMarks()
{
    QSet<int> lines, conditional;
    QMap<QString, QMap<QString, QColor>> graph;
    if (!m_breakpoints.isEmpty() || !m_conditionalPoints.isEmpty() || m_executionPc >= 0) {
        const auto frames = m_lastUcodeMap["frames"].toArray();
        for (const QJsonValue span : m_lastUcodeMap["instructions"].toArray()) {
            const int pc = span["start"].toInt();
            const bool normal = m_breakpoints.contains(pc);
            const bool condition = m_conditionalPoints.contains(pc);
            if (normal) lines.insert(span["line"].toInt());
            if (condition) conditional.insert(span["line"].toInt());
            if ((!normal && !condition && pc != m_executionPc) || span["node"].toInt(-1) < 0) continue;
            const auto path = frames.at(span["frame"].toInt(-1)).toObject()["path"].toString();
            const auto key = m_graphTargets.value(pc, QString::number(span["node"].toInt()));
            graph[path][key] = QColor(pc == m_executionPc ? "#e59300" : condition ? "#9333ea" : "#dc2626");
        }
        for (const auto& entry : m_lastUcodeMap["graph"].toArray()) {
            const auto loc = entry.toObject();
            const int pc = loc["start"].toInt(-1);
            if (pc < 0 || (pc != m_executionPc && !m_breakpoints.contains(pc) && !m_conditionalPoints.contains(pc))) continue;
            const auto path = frames.at(loc["frame"].toInt(-1)).toObject()["path"].toString();
            graph[path][PlcOpenViewer::targetKey(loc)] = QColor(pc == m_executionPc ? "#e59300"
                : m_conditionalPoints.contains(pc) ? "#9333ea" : "#dc2626");
        }
    }
    for (auto it = m_sceneMap.cbegin(); it != m_sceneMap.cend(); ++it)
        it.value()->setDebugMarks(graph.value(graphInstance(it.key())));
    for (auto it = m_subWinPouMap.cbegin(); it != m_subWinPouMap.cend(); ++it) {
        auto* editor = it.key()->findChild<QPlainTextEdit*>("stEditor");
        if (!editor) continue;
        const int first = ucodeBodyLine(it.value());
        QList<QTextEdit::ExtraSelection> marks;
        auto mark = [&](int line, QColor color) {
            if (first < 0 || line < first) return;
            const auto block = editor->document()->findBlockByNumber(line - first);
            if (!block.isValid()) return;
            QTextEdit::ExtraSelection row;
            row.cursor = QTextCursor(block);
            row.format.setBackground(color);
            row.format.setProperty(QTextFormat::FullWidthSelection, true);
            marks << row;
        };
        for (int line : conditional) mark(line, QColor(146, 77, 214, 80));
        for (int line : lines) mark(line, QColor(230, 57, 70, 65));
        mark(m_executionLine, QColor(255, 193, 7, 110));
        editor->setExtraSelections(marks);
    }
}

void MainWindow::configurePauseCondition(bool atLine)
{
    const auto title = atLine ? tr("Conditional breakpoint") : tr("Pause condition");
    const auto points = atLine ? currentLinePoints() : QList<int>{};
    const auto name = selectedDebuggerVariable();
    const auto clear = tr("Clear condition");
    bool accepted;
    const auto op = QInputDialog::getItem(this, title, tr("Operator"),
        {"==", "!=", ">", ">=", "<", "<=", clear}, 0, false, &accepted);
    if (!accepted) return;
    const bool remove = op == clear;
    QVariant value;
    if (!remove) {
        if (atLine && (points.isEmpty() || points.size() > TZ_POINT_MAX)) {
            statusBar()->showMessage(points.isEmpty() ? tr("Select an executable line, graphical element or wire in the current build.") :
                tr("A maximum of %1 instruction breakpoints is supported.").arg(TZ_POINT_MAX), 4000);
            return;
        }
        if (name.isEmpty()) {
            statusBar()->showMessage(tr("Select a debugger variable first."), 4000);
            return;
        }
        const auto text = QInputDialog::getText(this, title,
            name + tr(" (TIME/DATE/TOD/DT: nanoseconds or T#... for TIME)"), QLineEdit::Normal, {}, &accepted);
        if (!accepted) return;
        QString type;
        for (const auto& v : m_lastDebugValues) if (v.name == name) type = v.type;
        bool valid;
        value = parseDebugForceValue(type, text, &valid);
        if (!valid) {
            appendPlcLog(tr("Invalid condition value"));
            return;
        }
    }
    if (atLine) {
        m_conditionName = remove ? QString() : name;
        m_conditionOp = op;
        m_conditionValue = value;
        m_disabledCondition.clear();
    }
    auto apply = [&](auto* target) {
        const auto variable = remove ? QString() : name;
        if (atLine) target->setConditionalBreakpoints(remove ? QList<int>{} : points, variable, op, value);
        else target->setPauseCondition(variable, op, value);
    };
    if (m_smartSimWindow && m_plcUri == "SIM://SmartSim") m_smartSimWindow->submit([&] { apply(m_smartSimWindow); });
    else if (m_deviceDebug) apply(m_deviceDebug);
}
