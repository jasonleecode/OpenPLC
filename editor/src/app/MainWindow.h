#pragma once
#include <QMainWindow>
#include <QMap>
#include <QIcon>
#include <QMetaObject>
#include <QStringList>

#include "../core/models/ProjectModel.h"
#include "../editor/scene/LadderScene.h"     // EditorMode 枚举
#include "../sim/simdebugsession.h"

class QActionGroup;
class ProjectManager;
class ProjectEdits;
struct PlcConnection;
class DeviceDebugSession;
class DebugTraceView;
class QComboBox;
class QMdiArea;
class QMdiSubWindow;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QPlainTextEdit;
class QLabel;
class PlcOpenViewer;
class LadderView;
class LibraryPanel;
class LibraryTextEdit;
class SmartSimWidget;
class QMenu;

// ─────────────────────────────────────────────────────────────
// PLC 连接状态
// ─────────────────────────────────────────────────────────────
enum class PlcConnState {
    Disconnected,   // 未连接（灰色）
    Connecting,     // 正在连接（黄色）
    Connected,      // 已连接（绿色）
};

// PLC 运行状态（仅 Connected 时有意义）
enum class PlcRunState {
    Unknown,        // 未知（灰色）
    Stopped,        // 已停止（橙色）
    Running,        // 运行中（绿色）
    Paused,         // 暂停（黄色）
    Error,          // 错误（红色）
};

// ─────────────────────────────────────────────────────────────
class MainWindow : public QMainWindow {
    Q_OBJECT
    friend class EditorPersistenceTest;

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    // 供外部（网络线程等）更新 PLC 状态
    void setPlcConnState(PlcConnState state);
    void setPlcRunState (PlcRunState  state);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    // ---- 初始化各区域 ----
    void setupMenuBar();
    void bindActionTranslations();
    void setupToolBar();
    void setupProjectPanel();
    void setupLibraryPanel();
    void setupConsolePanel();
    void setupCentralArea();
    void setupStatusBar();   // 状态栏 PLC 状态指示器

    // ---- 项目操作（委托给 ProjectManager）----
    void newProject();
    void openProject();
    void openRecentProject(const QString& path);
    void saveProject();
    void saveProjectAs();
    void invalidateBuild();
    void projectSearch();
    void renameSymbol(PouModel* selected=nullptr);
    void editNetwork();
    void exchangeFile(bool csv, bool importing);
    void applyProjectEdits(ProjectEdits& edits);
    Q_SIGNAL void declarationsRefreshed();
    bool cleanBuild();
    bool clearBuildFiles(const QString& dir);
    void buildProject();     // 编译当前模式的下载镜像
    void openDeployment();
    void downloadProject();  // 下载：打开下载对话框
    void installPlcDriver();
    void manageDrivers();
    bool checkConnectedTarget();
    bool uninstallDriver(const QString& id, const QString& installBase);
    bool editPlc(PlcConnection& profile);
    bool selectConnectionDriver(PlcConnection& draft,QWidget* parent);
    bool connectionSettings(PlcConnection& draft,QWidget* parent);
    QString managePlcs(bool selecting=false);
    void resourceProperties();
    void addPouDialog();
    Q_SIGNAL void resourceSettingsChanged();
    void choosePlc(const QString& selection = {});
    void setupPlcPreference(QComboBox* selection, QComboBox* driver, QComboBox* target);
    Q_SIGNAL void plcConnectionsChanged();
    Q_SIGNAL void plcDriverInstalled(const QString& id);
    void connectToPlc();     // 连接/断开 PLC

    // ---- 项目树 ----
    void rebuildProjectTree();
    void onTreeDoubleClicked(QTreeWidgetItem* item, int column);
    void onTreeContextMenu(const QPoint& pos);

    // ---- 子窗口管理 ----
    void openPouTab(PouModel* pou);
    void closeAllPouTabs();
    void openProjectProperties();            // 打开项目属性面板（单例）
    void createSmartSimWindow();
    void openSmartSim();                     // 打开 PC 仿真面板（单例）
    void updateDebuggerValues(const QVector<SimDebugValue>& vars);
    void appendPlcLog(const QString& message);
    QString selectedDebuggerVariable() const;
    void updateEditButtons();
    bool m_debugWritable = false;
    void forceDebuggerVariable();
    void releaseDebuggerVariable();
    QString debuggerForceTarget(const QString& name) const;
    void showDebuggerContextMenu(const QPoint& pos);
    void addDebuggerVariableToSimIo(const QString& role, int index);
    void removeDebuggerVariableFromSimIo();
    void syncSimIoMappings();
    QString simIoRoleForVariable(const QString& name) const;

    // ---- POU 编辑器工厂 ----
    QWidget* createPouEditorWidget(PouModel* pou);
    QWidget* createVarDeclWidget(PouModel* pou, LibraryTextEdit* editor = nullptr);
    QWidget* createProjectPropertiesWidget();    // 项目属性面板

    // ---- Driver 安装 ----
    void installDriverCab(const QString& cabPath, const QString& installBase);

    // ---- 窗口标题 ----
    void updateWindowTitle();
    void updateProjectPath();
    void updateConnectionText();
    QStringList recentProjectPaths() const;
    void addRecentProject(const QString& path);
    void removeRecentProject(const QString& path);
    void updateRecentProjectsMenu();

    // ---- 主题 ----
    void applyTheme(const QString& qrcPath);  // 加载并应用 QSS

    // ---- 视图缩放 ----
    LadderView* activeView() const;   // 当前活跃的图形视图（可能为 nullptr）
    void zoomIn();
    void zoomOut();
    void zoomFit();

    // ---- 工具栏辅助 ----
    static QIcon makeLdIcon(const QString& type, int size = 24);
    void onLdModeChanged(EditorMode mode);
    static QString debugValueText(const QVariant& value);
    static QVariant parseDebugForceValue(const QString& type, const QString& text, bool* ok);

    // ---- 状态栏辅助 ----
    static QString ledStyle(const QString& color);  // 生成圆形 LED 样式

    // ---- 事件过滤（状态栏点击）────────────────────────────────
    bool eventFilter(QObject* obj, QEvent* ev) override;

    // ---- 成员变量 ----
    ProjectManager* m_projectManager = nullptr;
    ProjectModel*   m_project        = nullptr;
    PlcOpenViewer*  m_scene       = nullptr;   // 当前活跃图形场景
    QMdiArea*       m_mdiArea     = nullptr;
    QTreeWidget*    m_projectTree = nullptr;
    LibraryPanel*   m_libraryPanel = nullptr;
    QTabWidget*     m_libraryTabs = nullptr;
    QComboBox* m_debugInstance=nullptr;
    DebugTraceView* m_traceView=nullptr;
    QTableWidget* m_watchTable = nullptr;
    QTableWidget* m_pointTable = nullptr;
    QComboBox* m_watchPicker = nullptr;
    QStringList m_watched;
    QList<int> m_disabledPoints, m_disabledCondition;
    QString m_conditionName, m_conditionOp;
    QVariant m_conditionValue;
    void setupWatch();
    void updateWatch();
    void refreshTraces();
    void refreshPoints();
    void references(const QString& name);
    void applyBreakpoints(QList<int> points);
    QJsonObject m_debugManifest;
    bool connectDevice(const QString& uri);
    QByteArray m_deviceFingerprint;
    QJsonArray m_deviceHistory;
    bool m_monitorEnabled=false;
    void refreshGraphDebug();
    void setDebugCapabilities(bool symbolic,bool step,bool reset,bool condition);
    void refreshDebugInstances(const QJsonObject& manifest);
    void configurePauseCondition(bool atLine = false);
    QList<int> currentLinePoints();
    QString graphInstance(const PouModel* pou) const;
    QMap<int, QString> m_graphTargets;
    int m_executionPc = -1;
    void toggleUcodeBreakpoint();
    int ucodeBodyLine(const PouModel* pou) const;
    void showExecution(int reason, int pc, const QList<int>& points,
                       const QList<int>& conditional = {}, quint32 acc = 0, quint64 wide = 0);
    void showCallStack(int frame, int line, int column);
    void refreshExecutionMarks();
    QList<int> m_breakpoints, m_conditionalPoints;
    QComboBox* m_callStack = nullptr;
    QLabel* m_registerLabel = nullptr;
    int m_executionLine = -1;
    bool m_scanSuspended = false;
    QLabel* m_pcLabel = nullptr;
    QTableWidget*   m_debuggerTable = nullptr;
    QTabWidget*     m_consoleTabs = nullptr;
    QPlainTextEdit* m_consoleEdit = nullptr;
    QPlainTextEdit* m_plcLogEdit = nullptr;
    QMenu* m_recentProjectsMenu = nullptr;
    QStringList m_simDiVars;
    QStringList m_simDoVars;
    QStringList m_simAiVars;
    QStringList m_simAoVars;
    QVector<SimDebugValue> m_lastDebugValues;

    // ---- PLC 状态 ----
    DeviceDebugSession* m_deviceDebug=nullptr;
    void requestDeviceControl(const QString& command);
    PlcConnState    m_connState = PlcConnState::Disconnected;
    PlcRunState     m_runState  = PlcRunState::Unknown;
    QString         m_plcUri;
    QString         m_activePlc;
    QString         m_connectedDriver;

    // 状态栏永久控件
    QLabel* m_projectPath = nullptr;
    QLabel* m_connLed      = nullptr;       // 连接状态 LED
    QLabel* m_connLabel    = nullptr;       // 连接状态文字
    QLabel* m_stateLed     = nullptr;       // 运行状态 LED
    QLabel* m_stateLabel   = nullptr;       // 运行状态文字
    QLabel* m_uriLabel     = nullptr;       // PLC 地址

    // 项目属性面板（单例子窗口）
    QMdiSubWindow* m_projPropSubWin = nullptr;
    // PC 仿真面板（独立窗口，单例）
    SmartSimWidget* m_smartSimWindow = nullptr;

    // 每个 MDI 子窗口对应的 PouModel
    QMap<QMdiSubWindow*, PouModel*> m_subWinPouMap;
    // 每个 PouModel 对应的图形场景（LD / FBD / SFC，关闭后保留复用）
    QMap<PouModel*, PlcOpenViewer*> m_sceneMap;
    // LD 工具栏模式按钮映射（Escape / signal 时同步状态）
    QMap<EditorMode, QAction*> m_ldModeActions;
    // LD 专属工具栏动作（含前置分隔符），切换到文本视图时隐藏
    QList<QAction*> m_ldToolActions;
    QAction* m_variableInsertAction = nullptr;
    QAction* m_sfcInsertAction = nullptr;

    // 工具栏动作（需随状态动态 enable/disable）
    QAction* m_aUndo    = nullptr;
    QAction* m_aRedo    = nullptr;
    // 当前图形场景 undo stack 的 canUndo/canRedo 连接（切换窗口时断开重连）
    QMetaObject::Connection m_undoConn;
    QMetaObject::Connection m_redoConn;
    QString  m_currentTheme;         // 当前主题 QRC 路径
    bool jumpToUcodeDiagnostic(const QString& message);
    QByteArray m_ucodeSourceHash;
    QStringList m_ucodeBuildLines;
    QByteArray currentUcodeImage() const;
    QJsonObject m_lastUcodeMap;
    QByteArray m_lastBuildIdentity;
    QString  m_lastBuildOutput;      // 最近一次成功构建出的可下载产物
    QActionGroup* m_plcControls = nullptr;
    QAction* m_aConnect  = nullptr;  // 连接/断开（图标随状态切换）
    QAction* m_aTransfer = nullptr;  // 下载程序
    QAction* m_aRun      = nullptr;
    QAction* m_aStop     = nullptr;
};
