#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QVariant>
#include <QVector>
#include <QWidget>
#include <memory>
#include <QScopedValueRollback>
#include <QFileSystemWatcher>

#include "simdebugsession.h"

class QLabel;
class ProjectModel;
class QProcess;
class QPushButton;
class QProgressBar;
class QTimer;

class SmartSimWidget : public QWidget {
    Q_OBJECT

public:
    explicit SmartSimWidget(ProjectModel* project, QWidget* parent = nullptr);
    ~SmartSimWidget() override;
    // UI handlers submit commands without waiting for a scan boundary.
    template<typename F> auto submit(F fn) {
        QScopedValueRollback<bool> scope(m_queued, true);
        return fn();
    }
    enum class Restart { Cold, Warm, Hot };
    void restartProgram(Restart kind);
    bool programReady() const { return m_programLoaded && m_runtimeReady && m_debugValid; }

public slots:
    bool onlineChange(const QByteArray& image, const QJsonObject& mapping);
    bool downloadProgram(const QByteArray& image = {}, const QJsonObject& mapping = {});
    bool runProgram();
    void stopProgram();
    bool resetProgram();
    bool stepProgram();
    void pauseProgram();
    void writeVariable(const QString& name,const QVariant& value);
    void setTraceVariables(const QStringList& names);
    void setConditionalBreakpoints(const QList<int>& points, const QString& name,
                                   const QString& op, const QVariant& value);
    void setBreakpoints(const QList<int>& points);
    void stepInstruction();
    void setPauseCondition(const QString& name,const QString& op,const QVariant& value);
    QJsonObject debugSymbols() const {return m_symbols;}
    void forceVariable(const QString& name, const QVariant& value);
    void releaseVariable(const QString& name);
    void setIoMappings(const QStringList& diVars,
                       const QStringList& doVars,
                       const QStringList& aiVars,
                       const QStringList& aoVars);

signals:
    void executionPosition(int reason, int pc, const QList<int>& points,
                           const QList<int>& conditional, quint32 acc, quint64 wide);
    void debugValuesChanged(const QVector<SimDebugValue>& vars);
    void debugValidityChanged(bool valid,const QString& reason);
    void traceUpdated(const QJsonArray& samples);
    void simulationEvent(const QString& message);
    void simulationConnectionChanged(bool connected);
    void simulationRunStateChanged(const QString& state);

private:
    enum class RunState {
        Stopped,
        Running,
        Paused
    };

    QWidget* createStatusPanel();
    QWidget* createRackPanel();
    QWidget* createDigitalPanel(const QString& title, bool output);
    QWidget* createAnalogPanel(const QString& title, bool output);

    bool m_queued = false;
    QFileSystemWatcher m_sourceWatcher;
    struct UcodeSimulation;
    std::unique_ptr<UcodeSimulation> m_ucode;
    QByteArray m_retainRecord;
    QString m_retainProject;
    bool loadUcode(const QByteArray& image, const QJsonObject& mapping);
    bool stepUcode(bool instruction);
    void configureExecution(const QByteArray& request);
    void consumeUcode();
    void editUcode(int action, const QString& name, const QVariant& value = {}, bool panel = false);
    void refreshIoPanel();
    void setAnalogInput(int index);
    quint8 m_inputBits = 0, m_outputBits = 0;
    bool ensureSimulator();
    QByteArray fingerprint() const;
    bool checkProgram();
    bool startRuntimeProcess();
    bool buildSimulator();
    bool buildWasmSimulator(const QString& buildDir,const QString& outDir,const QString& simVarsFile,const QStringList& iecSources);
    bool generateSimVars(const QString& outDir, const QString& simVarsFile, QString* error) const;
    bool runProcessSync(const QString& program, const QStringList& args, int timeoutMs, QString* error) const;
    void sendCommand(const QJsonObject& command);
    void requestVariables();
    void handleRuntimeLine(const QByteArray& line);
    void handleRuntimeVariables(const QVector<SimDebugValue>& vars);
    void stopRuntime();
    void setRunState(RunState state);
    void updateControls();
    void updateStatusLabels();
    void appendLog(const QString& message);
    bool eventFilter(QObject* watched, QEvent* event) override;
    void toggleDigitalInput(int index);
    static QString ledStyle(bool on, const QString& onColor);
    static QString stateText(RunState state);

    QLabel* m_stateLed = nullptr;
    QLabel* m_stateText = nullptr;
    QLabel* m_tickText = nullptr;
    QLabel* m_scanText = nullptr;
    QLabel* m_cycleText = nullptr;
    QLabel* m_runtimeText = nullptr;
    QLabel* m_programText = nullptr;
    QPushButton* m_startButton = nullptr;
    QPushButton* m_pauseButton = nullptr;
    QPushButton* m_stopButton = nullptr;
    QPushButton* m_stepButton = nullptr;

    QList<QLabel*> m_diLeds;
    QList<QLabel*> m_doLeds;
    QList<QProgressBar*> m_aiBars;
    QList<QProgressBar*> m_aoBars;
    QStringList m_diVars;
    QStringList m_doVars;
    QStringList m_aiVars;
    QStringList m_aoVars;
    QMap<QString, SimDebugValue> m_lastValues;

    QTimer* m_pollTimer = nullptr;
    QProcess* m_process = nullptr;
    SimDebugSession* m_debugSession = nullptr;
    ProjectModel* m_project = nullptr;
    QString m_simBinary;
    QStringList m_simArguments;
    QString m_loadedMode;
    QString m_programName;
    QString m_runtimeBackend;
    bool m_runtimeReady = false;
    bool m_programLoaded = false;
    QByteArray m_loadedFingerprint;
    QJsonObject m_symbols;
    bool m_debugValid=false;
    RunState m_state = RunState::Stopped;
    quint64 m_tick = 0;
    int m_scanTimeUs = 0;
    int m_cycleMs = 10;
};
