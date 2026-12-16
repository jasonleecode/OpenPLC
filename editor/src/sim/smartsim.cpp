#include "../app/DriverModes.h"
extern "C" {
#include "../../../runtime/include/tizi_resource.h"
}
#include "UcodeDebug.h"
#include <QInputDialog>
#include "../app/UiLanguage.h"
#include "smartsim.h"

#include "simdebugsession.h"

#include "../core/compiler/StGenerator.h"
#include "../core/compiler/XcodeIo.h"
#include "../core/compiler/DebugSymbols.h"
#include "../core/models/ProjectModel.h"

#include <chrono>
#include <QDateTime>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QElapsedTimer>
#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMap>
#include <QMouseEvent>
#include <QProgressBar>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSizePolicy>
#include <QTimer>
#include <QThread>
#include <QMutex>
#include <optional>
#include <QVBoxLayout>

#include <functional>

namespace {
constexpr int kDigitalCount = 16;
constexpr int kAnalogCount = 4;

QLabel* makeValueLabel(const QString& text)
{
    auto* label = new QLabel(text);
    label->setMinimumWidth(78);
    label->setAlignment(Qt::AlignCenter);
    label->setStyleSheet(
        "QLabel {"
        "  border: 1px solid #b9c0ca;"
        "  border-radius: 4px;"
        "  background: #f4f6f8;"
        "  color: #1f2933;"
        "  padding: 3px 6px;"
        "  font-weight: 600;"
        "}");
    return label;
}

QLabel* makeLed()
{
    auto* led = new QLabel;
    led->setFixedSize(14, 14);
    return led;
}

QString moduleStyle()
{
    return QStringLiteral(
        "QGroupBox {"
        "  border: 1px solid #aeb7c2;"
        "  border-radius: 6px;"
        "  margin-top: 14px;"
        "  background: #eef2f6;"
        "  font-weight: 700;"
        "}"
        "QGroupBox::title {"
        "  subcontrol-origin: margin;"
        "  left: 8px;"
        "  padding: 0 3px;"
        "  color: #25313f;"
        "}");
}
}

struct SmartSimWidget::UcodeSimulation {
    QByteArray image;
    QByteArray migrationRows, projectId;
    TzResource vm{};
    TzProfile profile{};
    TzDeviceIO io{}, panel{};
    TzDeviceIO display{}; // GUI thread only
    bool wordChannels = false;
    QStringList taskNames;
    TzExecution execution{};
    TzForces forces{};
    QSet<QString> panelForces;
    QStringList traceNames;
    QJsonArray history;
    QElapsedTimer lastRefresh;
    bool historyPending = false;

    uint8_t state[TZ_RESOURCE_MAX_STATE]{};
    uint8_t inputs = 0, outputs = 0;
    bool fault = false;
    UcodeDebug debug;
    uint8_t oldMemory = 0, oldOutputs = 0, sampledInputs = 0;
    quint64 tick = 0;
    int scanUs = 0;
    RunState status = RunState::Stopped;
    QByteArray retained;

    // Only the scan thread accesses the live VM after start(). The GUI reads
    // immutable snapshots. A slow paint never queues a backlog of old scans.
    struct Frame {
        QVector<SimDebugValue> values;
        QJsonArray history;
        RunState status;
        quint64 tick;
        int scanUs;
        QString timings;
        quint8 inputs, outputs;
        TzDeviceIO words;
        QString error;
        bool position = false, trace = false;
        int reason, pc;
        QList<int> points, conditional;
        quint32 acc;
        quint64 wide;
    };
    QMutex lock;
    std::optional<Frame> latest;
    QThread thread;
    QTimer* timer = nullptr;
    SmartSimWidget* receiver = nullptr;

    void start(SmartSimWidget* widget) {
        receiver = widget;
        timer = new QTimer;
        timer->setTimerType(Qt::PreciseTimer);
        timer->setInterval(vm.period_ms);
        QObject::connect(timer, &QTimer::timeout, timer, [this] { scan(); });
        QObject::connect(&thread, &QThread::finished, timer, &QObject::deleteLater);
        timer->moveToThread(&thread);
        thread.setObjectName("SmartSim UCODE");
        thread.start();
    }
    ~UcodeSimulation() {
        thread.quit();
        thread.wait();
    }
    // Manual commands are serialized at scan boundaries. The worker never
    // waits for the GUI, including during shutdown and a program replacement.
    template<class F> void command(F fn) {
        QMetaObject::invokeMethod(timer, fn, Qt::BlockingQueuedConnection);
    }
    template<class F> bool dispatch(bool queued, F operation) {
        if (queued) return QMetaObject::invokeMethod(timer, operation, Qt::QueuedConnection);
        bool accepted = false;
        command([&] { accepted = operation(); });
        receiver->consumeUcode();
        return accepted;
    }
    void reject(QString reason) {
        QMetaObject::invokeMethod(receiver, [widget = receiver, reason] {
            widget->appendLog(reason);
        }, Qt::QueuedConnection);
    }
    void stop() {
        timer->stop();
        status = RunState::Stopped;
        outputs = 0;
        memset(panel.output, 0, sizeof panel.output);
        execution = {};
        tz_resource_clear_forces(&vm);
        debug.setForces({});
        panelForces.clear();
    }
    bool scan();
    void snapshot(bool completed = false, bool position = false, QString error = {});
};

bool SmartSimWidget::loadUcode(const QByteArray& image, const QJsonObject& mapping)
{
    auto sim = std::make_unique<UcodeSimulation>();
    sim->image = image;
    const auto migration = mapping["migration"].toObject();
    sim->migrationRows = QByteArray::fromHex(migration["rows"].toString().toLatin1());
    sim->projectId = migration["project"].toString().toLatin1();
    if (!sim->debug.load(image, mapping) ||
        tz_resource_load(&sim->vm, reinterpret_cast<const uint8_t*>(sim->image.constData()), image.size(),
                         8, 8, sim->state, sizeof(sim->state)) != TZ_RES_OK) {
        appendLog(tr("Build the current UCODE project before downloading to SmartSim."));
        return false;
    }
    const auto path = QFileInfo(m_project->filePath).absoluteFilePath();
    if (path == m_retainProject && tz_resource_warm_start(&sim->vm,
            reinterpret_cast<const uint8_t*>(m_retainRecord.constData()), m_retainRecord.size())) {
        appendLog(tr("UCODE warm start. RETAIN values restored."));
    } else {
        m_retainRecord.clear();
        if (mapping["memory"]["retain"]["record_bytes"].toInt())
            appendLog(tr("UCODE cold start. Using declared initial values."));
    }
    m_retainProject = path;
    sim->vm.profile = &sim->profile;
    sim->vm.device_io = &sim->io;
    for (const auto& block : mapping["firmware"].toArray())
        sim->wordChannels |= block.toObject()["name"].toString() == "TZ_IO_WORD";
    for (const auto& entry : mapping["tasks"].toArray()) {
        const auto task = entry.toObject();
        if (task.contains("start")) sim->taskNames << task["resource"].toString() + "." + task["name"].toString();
    }
    sim->vm.rtc_ms = [](void*, uint64_t* value) {
        *value = QDateTime::currentMSecsSinceEpoch();
        return true;
    };
    sim->vm.forces = &sim->forces;
    m_symbols = sim->debug.manifest();
    m_cycleMs = sim->vm.period_ms;
    sim->retained = m_retainRecord;
    m_ucode = std::move(sim);
    m_ucode->start(this);
    return true;
}

bool SmartSimWidget::UcodeSimulation::scan()
{
    Q_ASSERT(QThread::currentThread() == &thread);
    if (fault) return false;
    QElapsedTimer elapsed;
    elapsed.start();
    auto& sim = *this;
    const auto oldMemory = tz_resource_debug_bits(&sim.vm, TZ_EDIT_M, sim.state[1]);
    const auto oldOutputs = tz_resource_debug_bits(&sim.vm, TZ_EDIT_Q, sim.state[0]);
    const bool pending = tz_execution_pending(&sim.execution);
    const auto inputs = pending ? sim.execution.inputs : sim.inputs;
    const bool wasPaused = sim.execution.reason != TZ_HALT_NONE;
    static const TzScanLimits limits{TZ_SCAN_BUDGET, TZ_SCAN_TIMEOUT_US, [](void *) -> uint64_t {
        using namespace std::chrono;
        return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
    }, nullptr};
    if (!pending) {
        sim.io = {};
        memcpy(sim.io.input, panel.input, sizeof panel.input);
    }
    if (!tz_resource_execute(&sim.vm, quint32((tick + 1) * vm.period_ms), inputs, &sim.outputs,
                             &limits, &sim.execution)) {
        stop();
        history = {};
        historyPending = true;
        fault = true;
        snapshot(false, true, debug.faultMessage(vm.fault, vm.fault_pc, vm.fault_index, vm.fault_count));
        return false;
    }
    if (execution.reason) {
        timer->stop();
        outputs = 0;
        memset(panel.output, 0, sizeof panel.output);
        status = RunState::Paused;
    }
    if (tz_execution_pending(&execution)) {
        snapshot(false, true);
        return true;
    }
    if (!execution.reason) memcpy(panel.output, io.output, sizeof panel.output);
    sim.oldMemory = oldMemory;
    sim.oldOutputs = oldOutputs;
    sim.sampledInputs = tz_resource_debug_bits(&sim.vm, TZ_EDIT_I, inputs);
    if (sim.vm.retain) {
        uint8_t record[TZ_RETAIN_MAX];
        const auto size = tz_resource_checkpoint(&sim.vm, record, sizeof record);
        retained = QByteArray(reinterpret_cast<const char*>(record), size);
    }
    ++tick;
    scanUs = int(elapsed.nsecsElapsed() / 1000);
    snapshot(true, wasPaused || execution.reason);
    return true;
}

void SmartSimWidget::UcodeSimulation::snapshot(bool completedScan, bool position, QString error)
{
    auto& sim = *this;
    const bool refresh = position || !completedScan || status != RunState::Running ||
                         !lastRefresh.isValid() || lastRefresh.elapsed() >= 50;
    if (!refresh && traceNames.isEmpty()) return;
    QByteArray state(sim.vm.state_size, Qt::Uninitialized);
    const bool suspended = tz_execution_pending(&sim.execution);
    TzResource view = sim.vm;
    if (suspended) view.state = sim.execution.working;
    tz_resource_debug_state(&view, 0, reinterpret_cast<uint8_t*>(state.data()), view.state_size);
    const auto inputs = tz_resource_debug_bits(&view, TZ_EDIT_I, suspended ? sim.execution.inputs : sim.inputs);
    const auto values = sim.debug.values({state, inputs, suspended ? quint8(state[0]) :
        tz_resource_debug_bits(&view, TZ_EDIT_Q, sim.outputs),
        sim.sampledInputs, sim.oldOutputs, sim.oldMemory, tick && !suspended});
    if (completedScan && !sim.traceNames.isEmpty()) {
        QJsonArray vars;
        for (const auto& v : values) {
            if (v.value.isValid() && sim.traceNames.contains(v.name))
                vars.append(QJsonObject{{"name", v.name}, {"value", QJsonValue::fromVariant(v.value)}});
        }
        sim.history.append(QJsonObject{{"timeNs", QString::number(tick * vm.period_ms * 1000000ULL)}, {"vars", vars}});
        historyPending = true;
        if (sim.history.size() > 256) sim.history.removeFirst();
    }
    if (!refresh) return;
    lastRefresh.start();
    Frame frame{};
    frame.values = fault ? QVector<SimDebugValue>{} : values;
    frame.history = history;
    frame.tick = tick;
    frame.scanUs = scanUs;
    const auto describe = [](const QString& name, const TzTiming& t) {
        return tr("%1 · %2 scans · min/avg/max %3/%4/%5 µs · jitter %6 µs · overruns %7")
            .arg(name).arg(t.count).arg(t.min_us).arg(t.count ? t.total_us / t.count : 0)
            .arg(t.max_us).arg(t.jitter_us).arg(t.overruns);
    };
    frame.timings = describe(tr("Scan"), profile.scan);
    for (int i = 0; i < vm.task_count && i < taskNames.size(); ++i)
        frame.timings += "\n" + describe(taskNames.at(i), profile.tasks[i]);
    frame.inputs = inputs;
    frame.outputs = outputs;
    frame.words = panel;
    frame.status = status;
    frame.error = error;
    frame.reason = execution.reason;
    frame.pc = execution.pc;
    frame.acc = quint32(execution.acc);
    frame.wide = execution.wide;
    for (unsigned i = 0; i < execution.count; ++i) frame.points << execution.points[i];
    for (unsigned i = 0; i < execution.conditional_count; ++i) frame.conditional << execution.conditional[i];
    QMutexLocker guard(&lock);
    if (latest && error.isEmpty() && fault) frame.error = latest->error;
    frame.trace = historyPending || (latest && latest->trace);
    historyPending = false;
    frame.position = position || (latest && latest->position);
    if (!latest)
        QMetaObject::invokeMethod(receiver, &SmartSimWidget::consumeUcode, Qt::QueuedConnection);
    latest = std::move(frame);
}

void SmartSimWidget::consumeUcode()
{
    if (!m_ucode || !m_debugValid) return;
    auto& sim = *m_ucode;
    QMutexLocker guard(&sim.lock);
    if (!sim.latest) return;
    const auto frame = std::move(*sim.latest);
    sim.latest.reset();
    guard.unlock();
    m_tick = frame.tick;
    m_scanTimeUs = frame.scanUs;
    m_scanText->setToolTip(frame.timings);
    m_inputBits = frame.inputs;
    m_outputBits = frame.outputs;
    sim.display = frame.words;
    if (m_state != frame.status) setRunState(frame.status);
    else updateStatusLabels();
    if (frame.position)
        emit executionPosition(frame.reason, frame.pc, frame.points, frame.conditional, frame.acc, frame.wide);
    if (!frame.error.isEmpty()) {
        appendLog(frame.error);
        appendLog(tr("UCODE scan failed. Outputs cleared. Reset before running again."));
    }
    if (frame.trace) emit traceUpdated(frame.history);
    handleRuntimeVariables(frame.values);
}

SmartSimWidget::SmartSimWidget(ProjectModel* project, QWidget* parent)
    : QWidget(parent)
    , m_project(project)
{
    setObjectName("smartSimWidget");
    setMinimumSize(760, 500);
    setStyleSheet(
        "#smartSimWidget { background: #dfe5ec; }"
        "QPushButton { padding: 5px 9px; min-width: 56px; }"
        "QProgressBar {"
        "  border: 1px solid #aeb7c2;"
        "  border-radius: 4px;"
        "  background: #f4f6f8;"
        "  text-align: center;"
        "}"
        "QProgressBar::chunk { background: #2f7dba; border-radius: 3px; }");

    if (m_project) connect(m_project, &ProjectModel::changed, this, [this] {
        if (m_ucode && m_debugValid && m_project->isDirty()) checkProgram();
    });

    connect(&m_sourceWatcher, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
        if (!m_ucode || !m_debugValid || !m_project || path != m_project->filePath) return;
        if (!m_sourceWatcher.files().contains(path)) m_sourceWatcher.addPath(path);
        checkProgram();
    });
    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(250);
    connect(m_pollTimer, &QTimer::timeout, this, &SmartSimWidget::requestVariables);

    m_debugSession = new SimDebugSession(this);
    connect(m_debugSession, &SimDebugSession::commandReady,
            this, &SmartSimWidget::sendCommand);
    connect(m_debugSession,&SimDebugSession::runtimeBackend,this,[this](const QString& backend){m_runtimeBackend=backend;});
    connect(m_debugSession, &SimDebugSession::runtimeHello, this,
            [this](const QString& name, int, int) {
        const QString expected=m_loadedMode=="XCODE" ? "XCODE/WASM" : "NCC";
        if(m_runtimeBackend!=expected) {appendLog(tr("Runtime backend mismatch; download again."));return;}
        m_runtimeReady=true;
        appendLog(tr("%1 connected (%2).").arg(name, m_loadedMode));
        emit simulationConnectionChanged(true);
    });
    connect(m_debugSession, &SimDebugSession::runtimeFault, this, [this] {
        m_runtimeReady=false;m_debugValid=false;m_debugSession->resetSession();
        handleRuntimeVariables({});emit traceUpdated({});
        emit debugValidityChanged(false, tr("Runtime unavailable"));
        if(m_process && m_process->state()!=QProcess::NotRunning)m_process->kill();
        m_pollTimer->stop(); setRunState(RunState::Stopped);
        emit simulationConnectionChanged(false);
    });
    connect(m_debugSession, &SimDebugSession::runtimeError, this,
            [this](const QString& message) {
        appendLog(tr("runtime error: ") + message);
    });
    connect(m_debugSession, &SimDebugSession::statusUpdated, this,
            [this](bool running, quint64 tick, int scanTimeUs, int intervalMs) {
        m_tick = tick;
        m_scanTimeUs = scanTimeUs;
        m_cycleMs = intervalMs;
        Q_UNUSED(running);
        updateStatusLabels();
    });
    connect(m_debugSession,&SimDebugSession::runStateUpdated,this,[this](const QString& state){
        setRunState(state=="Running"?RunState::Running:state=="Paused"?RunState::Paused:RunState::Stopped);
    });
    connect(m_debugSession,&SimDebugSession::commandFinished,this,[this](const QString& cmd,bool ok,const QString& error){
        if (cmd != "readVars" && cmd != "status" && cmd != "traceData")
            appendLog(ok ? tr("%1 confirmed.").arg(cmd) : tr("%1 failed: %2").arg(cmd, error));
    });
    connect(m_debugSession,&SimDebugSession::traceUpdated,this,&SmartSimWidget::traceUpdated);
    connect(m_debugSession, &SimDebugSession::valuesUpdated,
            this, &SmartSimWidget::handleRuntimeVariables);
    connect(m_debugSession, &SimDebugSession::stopped, this,
            [this] { setRunState(RunState::Stopped); });

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    root->addWidget(createStatusPanel());
    connect(this, &SmartSimWidget::debugValidityChanged, this, &SmartSimWidget::updateControls);

    auto* body = new QHBoxLayout;
    body->setSpacing(8);
    body->addWidget(createRackPanel(), 1);
    root->addLayout(body, 1);

    setRunState(RunState::Stopped);
    handleRuntimeVariables({});
    UiLanguage::bind(this, [this] {
        m_startButton->setText(tr("Run"));
        m_pauseButton->setText(tr("Pause"));
        m_stopButton->setText(tr("Stop"));
        m_stepButton->setText(tr("Step"));
        m_programText->setText(m_programName.isEmpty() ? tr("Program: <none>") : tr("Program: %1").arg(m_programName));
        if (!m_loadedMode.isEmpty())
            m_runtimeText->setText(m_ucode ? "UCODE" : m_loadedMode == "XCODE" ? "XCODE / WASM" : tr("NCC / Native"));
        updateStatusLabels();
    });
    appendLog(tr("SmartSim panel ready."));
}

SmartSimWidget::~SmartSimWidget()
{
    stopRuntime();
    emit simulationConnectionChanged(false);
}

bool SmartSimWidget::onlineChange(const QByteArray& image, const QJsonObject& mapping)
{
    if (!m_ucode || !m_project || m_project->isDirty() || m_project->mode != "UCODE") return false;
    const auto migration = mapping["migration"].toObject();
    const auto id = migration["project"].toString().toLatin1();
    const auto rows = QByteArray::fromHex(migration["rows"].toString().toLatin1());
    if (id.isEmpty() || id != m_ucode->projectId || rows.size()%18 || m_ucode->migrationRows.size()%18) return false;
    UcodeDebug checked;
    if (!checked.load(image, mapping)) return false;
    auto& live = *m_ucode;
    TzResource next{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    if (tz_resource_load(&next, reinterpret_cast<const uint8_t*>(image.constData()), image.size(),
                         8, 8, state, sizeof state) != TZ_RES_OK) return false;
    bool ok = false, running = false;
    uint16_t copied = 0;
    live.command([&] {
        if (live.fault || tz_execution_pending(&live.execution)) return;
        if (!tz_migrate_slots(&next, reinterpret_cast<const uint8_t*>(rows.constData()), rows.size()/18,
                              &live.vm, reinterpret_cast<const uint8_t*>(live.migrationRows.constData()),
                              live.migrationRows.size()/18, &copied)) return;
        running = live.timer->isActive();
        live.timer->stop();
        ok = true;
    });
    if (!ok) return false;
    const auto tick = live.tick;
    const auto inputs = live.inputs;
    if (!downloadProgram(image, mapping)) return false;
    m_ucode->command([&] {
        memcpy(m_ucode->state, state, next.state_size);
        m_ucode->tick = tick;
        m_ucode->inputs = inputs;
        m_ucode->snapshot(false, true);
    });
    consumeUcode();
    if (running) runProgram();
    appendLog(tr("Online change completed. Migrated %1 slots.").arg(copied));
    return true;
}

bool SmartSimWidget::downloadProgram(const QByteArray& image, const QJsonObject& mapping)
{
    if (!m_project || m_project->filePath.isEmpty()) {
        appendLog(tr("project must be saved before downloading to SmartSim."));
        return false;
    }

    stopRuntime();
    m_programLoaded = m_debugValid = m_runtimeReady = false;
    m_ucode.reset();
    m_symbols = {};
    m_cycleMs = 10;
    handleRuntimeVariables({});
    emit debugValidityChanged(false, {});
    m_simBinary.clear();
    m_programName.clear();
    if (m_programText)
        m_programText->setText(tr("Program: <none>"));
    setRunState(RunState::Stopped);
    m_tick = 0;
    m_scanTimeUs = 0;
    updateStatusLabels();

    appendLog(tr("downloading project to SmartSim..."));
    const bool loaded = m_project->mode == "UCODE" ? loadUcode(image, mapping) : buildSimulator();
    if (!loaded)
        return false;

    if (!m_ucode) m_retainRecord.clear();
    m_loadedMode=m_project->mode;
    m_runtimeText->setText(m_ucode ? "UCODE" : m_loadedMode=="XCODE" ? "XCODE / WASM" : tr("NCC / Native"));
    m_programLoaded = true;m_loadedFingerprint=fingerprint();
    if (m_programText) {
        QString programName = m_project->projectName.trimmed();
        if (programName.isEmpty())
            programName = QFileInfo(m_project->filePath).completeBaseName();
        m_programName = programName;
        m_programText->setText(tr("Program: %1").arg(programName));
    }
    appendLog(tr("program downloaded to SmartSim."));
    if (m_ucode) {
        m_runtimeReady = m_debugValid = true;
        emit simulationConnectionChanged(true);
        emit debugValidityChanged(true, {});
        if (!m_sourceWatcher.files().isEmpty()) m_sourceWatcher.removePaths(m_sourceWatcher.files());
        if (!m_sourceWatcher.addPath(m_project->filePath)) m_pollTimer->start();
        else m_pollTimer->stop();
        m_ucode->command([&] { m_ucode->snapshot(false, true); });
        consumeUcode();
    } else if (!startRuntimeProcess()) {m_programLoaded=false;return false;}

    setRunState(RunState::Stopped);
    requestVariables();
    return true;
}

bool SmartSimWidget::runProgram()
{
    if (!ensureSimulator())
        return false;

    if (m_ucode) {
        auto& sim = *m_ucode;
        return sim.dispatch(m_queued, [&sim] {
            if (sim.fault) return false;
            sim.status = RunState::Running;
            sim.timer->start();
            sim.snapshot();
            return true;
        });
    }
    m_debugSession->requestCommand(QJsonObject{{"cmd", "start"}, {"intervalMs", m_cycleMs}});
    m_pollTimer->start();
    appendLog(tr("Start requested."));
    return true;
}

void SmartSimWidget::stopProgram() {
    if(!m_runtimeReady)return;
    if (m_ucode) {
        auto& sim = *m_ucode;
        sim.dispatch(m_queued, [&sim] { sim.stop(); sim.snapshot(false, true); return true; });
        return;
    }
    m_debugSession->requestCommand({{"cmd","stop"}});requestVariables();
}
void SmartSimWidget::pauseProgram() {
    if(!m_runtimeReady)return;
    if (m_ucode) {
        auto& sim = *m_ucode;
        sim.dispatch(m_queued, [&sim] {
            sim.timer->stop();
            sim.outputs = 0;
            memset(sim.panel.output, 0, sizeof sim.panel.output);
            if (!sim.fault) sim.status = RunState::Paused;
            sim.snapshot();
            return true;
        });
        return;
    }
    m_debugSession->requestCommand({{"cmd","pause"}});requestVariables();
}
void SmartSimWidget::restartProgram(Restart kind)
{
    if (!ensureSimulator()) return;
    if (!m_ucode) {
        if (kind == Restart::Warm) return appendLog(tr("Warm restart requires UCODE."));
        if (kind == Restart::Hot || resetProgram()) runProgram();
        return;
    }
    auto& sim = *m_ucode;
    const auto mode = kind == Restart::Cold ? TZ_COLD_START : kind == Restart::Warm ? TZ_WARM_START : TZ_HOT_START;
    sim.dispatch(true, [&sim, mode] {
        if (!tz_resource_restart(&sim.vm, &sim.execution, mode,
                reinterpret_cast<const uint8_t*>(sim.retained.constData()), sim.retained.size())) {
            sim.reject(tr("Restart rejected. Check retained state or use a cold restart."));
            return false;
        }
        sim.stop();
        if (mode == TZ_COLD_START) sim.retained.clear();
        if (mode != TZ_HOT_START) sim.tick = 0;
        sim.scanUs = 0;
        sim.history = {};
        sim.historyPending = true;
        sim.fault = false;
        sim.status = RunState::Running;
        sim.timer->start();
        sim.snapshot(false, true);
        return true;
    });
}

bool SmartSimWidget::resetProgram() {
    if(!ensureSimulator())return false;
    if (m_ucode) {
        auto& sim = *m_ucode;
        return sim.dispatch(m_queued, [&sim] {
            sim.stop();
            sim.retained.clear();
            tz_resource_reset(&sim.vm);
            sim.fault = false;
            sim.tick = sim.scanUs = 0;
            sim.history = {};
            sim.historyPending = true;
            sim.snapshot(false, true);
            return true;
        });
    }
    m_debugSession->requestCommand({{"cmd","reset"}});requestVariables();return true;
}
bool SmartSimWidget::stepProgram() {
    if(!ensureSimulator())return false;
    if (m_ucode) return stepUcode(false);
    m_debugSession->requestCommand({{"cmd","step"}});requestVariables();return true;
}

bool SmartSimWidget::stepUcode(bool instruction)
{
    if (m_state == RunState::Running) return false;
    auto& sim = *m_ucode;
    return sim.dispatch(m_queued, [&sim, instruction] {
        if (sim.fault || sim.status == RunState::Running) return false;
        sim.execution.single = instruction;
        sim.status = RunState::Paused;
        return sim.scan();
    });
}

void SmartSimWidget::editUcode(int action, const QString& name, const QVariant& value, bool panel)
{
    if (!ensureSimulator()) return;
    auto& sim = *m_ucode;
    sim.dispatch(m_queued || panel, [&sim, name, value, action, panel] {
        if (sim.fault) return false;
        if (panel && action == TZ_RELEASE && !sim.panelForces.contains(name)) return true;
        if (tz_execution_pending(&sim.execution)) {
            sim.reject(tr("Finish or stop the suspended scan before editing variables."));
            return false;
        }
        QVariant next = value;
        if (panel && action == TZ_FORCE && !value.isValid()) {
            // Resolve each click on the scan thread, even when two clicks
            // arrive before the GUI has painted the first snapshot.
            QByteArray state(sim.vm.state_size, Qt::Uninitialized);
            tz_resource_debug_state(&sim.vm, 0, reinterpret_cast<uint8_t*>(state.data()), sim.vm.state_size);
            const auto vars = sim.debug.values({state, tz_resource_debug_bits(&sim.vm, TZ_EDIT_I, sim.inputs),
                tz_resource_debug_bits(&sim.vm, TZ_EDIT_Q, sim.outputs), 0, 0, 0, false});
            for (const auto& v : vars)
                if (v.name == name && v.type == "BOOL" && v.forceable) next = !v.value.toBool();
            if (!next.isValid()) {
                sim.reject(tr("DI requires a forceable BOOL variable."));
                return false;
            }
        }
        const auto request = sim.debug.edit(name, action, next);
        uint8_t reply[2 * TZ_FORCE_MAX];
        uint16_t length = 0;
        if (!tz_resource_edit(&sim.vm, reinterpret_cast<const uint8_t*>(request.constData()), request.size(),
                              reply, &length)) {
            sim.reject(tr("Cannot edit %1. Check the type, address and active forces.").arg(name));
            return false;
        }
        sim.debug.setForces(QByteArrayView(reply, length));
        if (panel && action == TZ_FORCE) sim.panelForces.insert(name);
        else sim.panelForces.remove(name);
        sim.snapshot();
        return true;
    });
}

void SmartSimWidget::writeVariable(const QString& name,const QVariant& value) {
    if (m_ucode) return editUcode(TZ_WRITE_ONCE, name, value);
    if (!ensureSimulator()) return;
    m_debugSession->writeVariable(name,value);requestVariables();
}
void SmartSimWidget::setTraceVariables(const QStringList& names) {
    if (m_ucode) {
        auto& sim = *m_ucode;
        sim.dispatch(m_queued, [&sim, names] {
            if (sim.traceNames == names) return true;
            sim.traceNames = names;
            sim.historyPending = true;
            sim.history = {};
            sim.snapshot();
            return true;
        });
    } else if (ensureSimulator()) m_debugSession->setTraceVariables(names);
}
void SmartSimWidget::setPauseCondition(const QString& name,const QString& op,const QVariant& value) {
    if (m_ucode) return configureExecution(m_ucode->debug.condition(name, op, value));
    if(ensureSimulator())m_debugSession->requestCommand({{"cmd","setCondition"},{"name",name},{"op",op},{"value",QJsonValue::fromVariant(value)}});
}

void SmartSimWidget::configureExecution(const QByteArray& request)
{
    if (!m_ucode || !ensureSimulator()) return;
    auto& sim = *m_ucode;
    sim.dispatch(m_queued, [&sim, request] {
        const bool ok = tz_execution_configure(&sim.vm, &sim.execution,
                                    reinterpret_cast<const uint8_t*>(request.constData()), request.size());
        if (ok) sim.snapshot(false, true);
        else sim.reject(tr("Invalid UCODE breakpoint or pause condition."));
        return ok;
    });
}

void SmartSimWidget::setConditionalBreakpoints(const QList<int>& points, const QString& name,
                                               const QString& op, const QVariant& value)
{
    if (m_ucode)
        configureExecution(m_ucode->debug.conditionalBreakpoints(points, name, op, value));
}

void SmartSimWidget::setBreakpoints(const QList<int>& points)
{
    configureExecution(UcodeDebug::breakpoints(points));
}

void SmartSimWidget::stepInstruction()
{
    if (m_ucode && ensureSimulator()) stepUcode(true);
}

void SmartSimWidget::forceVariable(const QString& name, const QVariant& value)
{
    if (m_ucode) return editUcode(TZ_FORCE, name, value);
    if (!m_debugSession || name.isEmpty() || !ensureSimulator())
        return;

    m_debugSession->forceVariable(name, value);

    requestVariables();
}

void SmartSimWidget::releaseVariable(const QString& name)
{
    if (m_ucode) return editUcode(TZ_RELEASE, name);
    if (!m_debugSession || name.isEmpty() || !ensureSimulator())
        return;

    m_debugSession->releaseVariable(name);

    requestVariables();
}

void SmartSimWidget::setIoMappings(const QStringList& diVars,
                                   const QStringList& doVars,
                                   const QStringList& aiVars,
                                   const QStringList& aoVars)
{
    auto normalized = [](QStringList vars, int size) {
        while (vars.size() < size)
            vars.append(QString());
        while (vars.size() > size)
            vars.removeLast();
        return vars;
    };

    if (m_ucode && m_debugValid) {
        for (const auto& name : m_diVars + m_aiVars)
            if (!name.isEmpty() && !diVars.contains(name) && !aiVars.contains(name))
                editUcode(TZ_RELEASE, name, {}, true);
    }
    m_diVars = normalized(diVars, m_diLeds.size());
    m_doVars = normalized(doVars, m_doLeds.size());
    m_aiVars = normalized(aiVars, m_aiBars.size());
    m_aoVars = normalized(aoVars, m_aoBars.size());
    refreshIoPanel();
}

QWidget* SmartSimWidget::createStatusPanel()
{
    auto* frame = new QFrame;
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setStyleSheet(
        "QFrame {"
        "  background: #f7f9fb;"
        "  border: 1px solid #b9c0ca;"
        "  border-radius: 6px;"
        "}");

    auto* layout = new QHBoxLayout(frame);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(7);

    m_stateLed = makeLed();
    m_stateText = makeValueLabel("STOPPED");
    m_tickText = makeValueLabel("Tick 0");
    m_scanText = makeValueLabel("Scan 0 us");
    m_cycleText = makeValueLabel(tr("Cycle %1 ms").arg(m_cycleMs));
    m_runtimeText = makeValueLabel("PC SmartSim");

    layout->addWidget(new QLabel("PLC"));
    layout->addWidget(m_stateLed);
    layout->addWidget(m_stateText);
    layout->addSpacing(4);
    layout->addWidget(m_tickText);
    layout->addWidget(m_scanText);
    layout->addWidget(m_cycleText);
    layout->addWidget(m_runtimeText);
    layout->addStretch();

    m_startButton = new QPushButton;
    m_pauseButton = new QPushButton;
    m_stopButton = new QPushButton;
    m_stepButton = new QPushButton;
    for (QPushButton* button : {m_startButton, m_pauseButton, m_stopButton, m_stepButton}) {
        button->setMinimumWidth(46);
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    layout->addWidget(m_startButton);
    layout->addWidget(m_pauseButton);
    layout->addWidget(m_stopButton);
    layout->addWidget(m_stepButton);

    connect(m_startButton, &QPushButton::clicked, this, [this] { submit([this] { runProgram(); }); });
    connect(m_pauseButton,&QPushButton::clicked,this,[this] { submit([this] { pauseProgram(); }); });
    connect(m_stopButton,&QPushButton::clicked,this,[this] { submit([this] { stopProgram(); }); });
    connect(m_stepButton,&QPushButton::clicked,this,[this] { submit([this] { stepProgram(); }); });

    return frame;
}

QWidget* SmartSimWidget::createRackPanel()
{
    auto* frame = new QFrame;
    frame->setStyleSheet(
        "QFrame {"
        "  background: #c8d0da;"
        "  border: 1px solid #98a4b1;"
        "  border-radius: 6px;"
        "}");

    auto* layout = new QGridLayout(frame);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setHorizontalSpacing(8);
    layout->setVerticalSpacing(8);

    auto* cpu = new QGroupBox("CPU");
    cpu->setStyleSheet(moduleStyle());
    auto* cpuLayout = new QVBoxLayout(cpu);
    cpuLayout->setContentsMargins(8, 12, 8, 8);
    cpuLayout->setSpacing(6);

    auto* cpuTitle = new QLabel("TiZi PLC");
    cpuTitle->setAlignment(Qt::AlignCenter);
    cpuTitle->setStyleSheet(
        "QLabel {"
        "  background: #25313f;"
        "  color: white;"
        "  border-radius: 4px;"
        "  padding: 7px;"
        "  font-size: 15px;"
        "  font-weight: 700;"
        "}");
    cpuLayout->addWidget(cpuTitle);
    auto* mode = new QLabel;
    UiLanguage::bind(mode, [mode] { mode->setText(tr("Mode: PC simulation")); });
    cpuLayout->addWidget(mode);
    auto* runtime = new QLabel;
    UiLanguage::bind(runtime, [runtime] { runtime->setText(tr("Runtime: SmartSim MVP")); });
    cpuLayout->addWidget(runtime);
    m_programText = new QLabel;
    m_programText->setWordWrap(true);
    cpuLayout->addWidget(m_programText);
    auto* backplane = new QLabel;
    UiLanguage::bind(backplane, [backplane] { backplane->setText(tr("Backplane: local process")); });
    cpuLayout->addWidget(backplane);
    cpuLayout->addStretch();

    layout->addWidget(cpu, 0, 0, 2, 1);
    layout->addWidget(createDigitalPanel("DI 16x24VDC", false), 0, 1);
    layout->addWidget(createDigitalPanel("DO 16xRelay", true), 0, 2);
    layout->addWidget(createAnalogPanel("AI 4x0-10V", false), 1, 1);
    layout->addWidget(createAnalogPanel("AO 4x0-10V", true), 1, 2);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 2);
    layout->setColumnStretch(2, 2);
    layout->setRowStretch(0, 1);
    layout->setRowStretch(1, 1);

    return frame;
}

QWidget* SmartSimWidget::createDigitalPanel(const QString& title, bool output)
{
    auto* group = new QGroupBox(title);
    group->setStyleSheet(moduleStyle());
    auto* grid = new QGridLayout(group);
    grid->setContentsMargins(8, 12, 8, 8);
    grid->setHorizontalSpacing(5);
    grid->setVerticalSpacing(5);

    QList<QLabel*>& leds = output ? m_doLeds : m_diLeds;
    for (int i = 0; i < kDigitalCount; ++i) {
        auto* name = new QLabel(QString("%1%2").arg(output ? "Q" : "I").arg(i));
        name->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        name->setMinimumWidth(16);
        auto* led = makeLed();
        led->setObjectName(QString(output ? "simDO%1" : "simDI%1").arg(i));
        if (!output) {
            name->setCursor(Qt::PointingHandCursor);
            led->setCursor(Qt::PointingHandCursor);
            UiLanguage::bind(name, [name, led, i] {
                const auto tip = tr("Click to toggle DI%1 force value").arg(i);
                name->setToolTip(tip);
                led->setToolTip(tip);
            });
            name->setProperty("simDiIndex", i);
            led->setProperty("simDiIndex", i);
            name->installEventFilter(this);
            led->installEventFilter(this);
        }
        leds.append(led);

        const int row = i % 8;
        const int col = (i / 8) * 2;
        grid->addWidget(name, row, col);
        grid->addWidget(led, row, col + 1);
    }
    return group;
}

QWidget* SmartSimWidget::createAnalogPanel(const QString& title, bool output)
{
    auto* group = new QGroupBox(title);
    group->setStyleSheet(moduleStyle());
    auto* layout = new QGridLayout(group);
    layout->setContentsMargins(8, 12, 8, 8);
    layout->setHorizontalSpacing(5);
    layout->setVerticalSpacing(5);

    QList<QProgressBar*>& bars = output ? m_aoBars : m_aiBars;
    for (int i = 0; i < kAnalogCount; ++i) {
        auto* name = new QLabel(QString("%1%2").arg(output ? "AQ" : "AI").arg(i));
        auto* bar = new QProgressBar;
        bar->setObjectName(QString(output ? "simAO%1" : "simAI%1").arg(i));
        if (!output) {
            for (auto* widget : {static_cast<QWidget*>(name), static_cast<QWidget*>(bar)}) {
                widget->setCursor(Qt::PointingHandCursor);
                widget->setProperty("simAiIndex", i);
                widget->installEventFilter(this);
                UiLanguage::bind(widget, [widget] { widget->setToolTip(tr("Click to set analog input")); });
            }
        }
        bar->setRange(0, 10000);
        bar->setFormat("%v mV");
        bar->setMinimumWidth(120);
        bars.append(bar);
        layout->addWidget(name, i, 0);
        layout->addWidget(bar, i, 1);
    }
    return group;
}

QByteArray SmartSimWidget::fingerprint() const {
    return DebugSymbols::fingerprint(m_project);
}
bool SmartSimWidget::checkProgram() {
    const bool valid=m_programLoaded && m_project && !m_project->isDirty() && !m_loadedFingerprint.isEmpty() && fingerprint()==m_loadedFingerprint;
    if(!valid && m_debugValid) {
        m_debugValid=false;handleRuntimeVariables({});emit traceUpdated({});
        if (m_ucode) {
            auto& sim = *m_ucode;
            QMetaObject::invokeMethod(sim.timer, [&sim] { sim.stop(); }, Qt::QueuedConnection);
            emit executionPosition(0, 0, {}, {}, 0, 0);
            setRunState(RunState::Stopped);
        }
        else m_debugSession->requestCommand({{"cmd","stop"}});
        emit debugValidityChanged(false, tr("Program changed. Save and download before debugging."));
        appendLog(tr("Program changed. Save and download before debugging."));
    }
    return valid;
}

bool SmartSimWidget::ensureSimulator()
{
    if (m_ucode) return m_debugValid && (m_queued && m_project && !m_project->isDirty() ? true : checkProgram());
    if(m_project && !m_loadedMode.isEmpty() && m_loadedMode!=m_project->mode) {
        appendLog(tr("Project mode changed. Download again to switch simulation backend.")); return false;
    }
    if (!m_programLoaded || m_simBinary.isEmpty()) {
        appendLog(tr("no program downloaded to SmartSim. Connect, then use Download first."));
        return false;
    }
    if (!QFileInfo::exists(m_simBinary)) {
        appendLog(tr("downloaded SmartSim program is missing. Download again."));
        m_programLoaded = false;
        return false;
    }

    if(!checkProgram())return false;
    return startRuntimeProcess();
}

bool SmartSimWidget::startRuntimeProcess()
{
    if (!m_process) {
        m_process = new QProcess(this);
        connect(m_process, &QProcess::readyReadStandardOutput, this, [this] {
            while (m_process->canReadLine())
                handleRuntimeLine(m_process->readLine().trimmed());
        });
        connect(m_process, &QProcess::readyReadStandardError, this, [this] {
            const QString err = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
            if (!err.isEmpty())
                appendLog(tr("runtime stderr: ") + err);
        });
        connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            appendLog(tr("runtime process error: ") + m_process->errorString());
        });
        connect(m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus) {
            m_runtimeReady=false;m_debugValid=false;m_debugSession->resetSession();
            handleRuntimeVariables({});emit traceUpdated({});
            emit debugValidityChanged(false, tr("Disconnected"));
            appendLog(tr("runtime exited with code %1.").arg(exitCode));
            m_pollTimer->stop();
            setRunState(RunState::Stopped);
            emit simulationConnectionChanged(false);
        });
    }

    if (m_process->state() == QProcess::Running) return m_runtimeReady;
    m_debugSession->resetSession();m_runtimeReady=false;m_runtimeBackend.clear();
    m_process->start(m_simBinary,m_simArguments);
    if (!m_process->waitForStarted(5000)) {
        appendLog(tr("cannot start simulator: ") + m_process->errorString());
        return false;
    }

    appendLog(tr("runtime process launched: ")+m_loadedMode);
    m_debugSession->requestCommand(QJsonObject{{"cmd", "hello"}});
    QElapsedTimer timer;timer.start();
    while(!m_runtimeReady && m_process->state()!=QProcess::NotRunning && timer.elapsed()<5000)
        m_process->waitForReadyRead(100);
    if(!m_runtimeReady) {appendLog(tr("Runtime initialization failed; no valid handshake."));stopRuntime();return false;}
    m_debugValid=true;emit debugValidityChanged(true,{});m_pollTimer->start();
    requestVariables();
    return true;
}

bool SmartSimWidget::buildSimulator()
{
    m_simArguments.clear();
    if(m_project && m_project->mode!="NCC" && m_project->mode!="XCODE") {appendLog(tr("Unsupported simulation mode"));return false;}
    if (!m_project || m_project->filePath.isEmpty()) {
        appendLog(tr("project must be saved before simulation."));
        return false;
    }

    QFile xmlFile(m_project->filePath);
    if (!xmlFile.open(QFile::ReadOnly | QFile::Text)) {
        appendLog(tr("cannot read project file."));
        return false;
    }

    const QString stCode = StGenerator::fromXml(QString::fromUtf8(xmlFile.readAll()),true);
    if (stCode.isEmpty()) {
        appendLog(tr("ST generation failed: ") + StGenerator::lastError());
        return false;
    }

    QString safeName;
    for (QChar c : m_project->projectName)
        safeName += c.isLetterOrNumber() ? c : QChar('_');
    if (safeName.isEmpty())
        safeName = "project";

    const QString buildDir = QFileInfo(m_project->filePath).absolutePath() + "/.tizi_sim/" + safeName + "/" + m_project->mode;
    const QString outDir = buildDir + "/iec2c";
    QDir().mkpath(outDir);
    try {DebugSymbols::cleanGenerated(outDir);}catch(const QString& error){appendLog(error);return false;}

    const QString stFile = buildDir + "/project.st";
    QFile stOut(stFile);
    if (!stOut.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
        appendLog(tr("cannot write simulation ST file."));
        return false;
    }
    stOut.write(StGenerator::forMatiec(stCode).toUtf8());
    stOut.close();

    const QString matiecDir = QString(MATIEC_DIR);
    const QString simRuntimeDir = QString(SIM_RUNTIME_DIR);
    if (!QFileInfo(matiecDir + "/iec2c").isExecutable()) {
        appendLog(tr("matiec iec2c not found: ") + matiecDir);
        return false;
    }
    if (!QFileInfo(simRuntimeDir + "/sim_main.c").exists()) {
        appendLog(tr("sim runtime not found: ") + simRuntimeDir);
        return false;
    }

    appendLog(tr("building simulation runtime..."));

    QString error;
    if (!runProcessSync(matiecDir + "/iec2c",
                        {"-p", "-i", "-I", matiecDir + "/lib", "-T", outDir, stFile},
                        30000,
                        &error)) {
        appendLog(tr("iec2c failed: ") + error);
        return false;
    }

    const QString simVarsFile = buildDir + "/sim_vars.c";
    if (!generateSimVars(outDir, simVarsFile, &error)) {
        appendLog(tr("sim var generation failed: ") + error);
        return false;
    }

    m_symbols=QJsonDocument::fromJson(DebugSymbols::read(simVarsFile+".json")).object();
    QStringList iecSources;
    try {iecSources=DebugSymbols::prepareSources(outDir);}catch(const QString& error){appendLog(error);return false;}

    if(m_project->mode=="XCODE") return buildWasmSimulator(buildDir,outDir,simVarsFile,iecSources);

    const QString locationsFile=buildDir+"/sim_locations.c";
    QFile locations(locationsFile);
    if(!locations.open(QIODevice::WriteOnly|QIODevice::Truncate)) return false;
    locations.write("#include \"iec_std_lib.h\"\n#define __LOCATED_VAR(type,name,...) type storage##name; type *name=&storage##name;\n#include \"LOCATED_VARIABLES.h\"\n");
    locations.close();
    m_simBinary = buildDir + "/smart_sim_program";
    QStringList ccArgs = {
        "-w",
        "-I", simRuntimeDir,
        "-I", matiecDir + "/lib/C",
        "-I", outDir,
        simRuntimeDir + "/sim_main.c",
        simVarsFile,
    };
    ccArgs << iecSources << locationsFile;
    ccArgs << "-o" << m_simBinary << "-lm";

    if (!runProcessSync("gcc", ccArgs, 60000, &error)) {
        appendLog(tr("gcc failed: ") + error);
        return false;
    }

    appendLog(tr("simulation binary ready."));
    return true;
}

bool SmartSimWidget::buildWasmSimulator(const QString& buildDir,const QString& outDir,
                                      const QString& simVarsFile,const QStringList& iecSources)
{
    const QString runtimeDir=SIM_RUNTIME_DIR;
    QString sdk=qEnvironmentVariable("WASI_SDK_DIR");
    if(sdk.isEmpty()) sdk=QString(WASI_SDK_DIR);
    QString wamr=qEnvironmentVariable("WAMR_DIR",qEnvironmentVariable("WAMR_LINUX_DIR",QString(WAMR_DIR)));
    if(!QFileInfo(sdk+"/bin/clang").isExecutable() || !QDir(sdk+"/share/wasi-sysroot").exists()) {
        appendLog(tr("XCODE requires WASI-SDK. Run python3 editor/tools/install_wasi_sdk.py or set WASI_SDK_DIR."));return false;
    }
    if(!QFileInfo(wamr+"/lib/libiwasm.a").isFile() || !QFileInfo(wamr+"/include/wasm_export.h").isFile()) {
        appendLog(tr("XCODE requires a native WAMR library and headers; set WAMR_DIR."));return false;
    }
    const auto driverDir = DriverModes::directory(m_project->driver, m_project->targetType);
    const auto driver = DriverModes::read(driverDir);
    const auto modes=driver["mode"];
    if(!(modes.isArray() ? modes.toArray().contains("XCODE") : modes.toString()=="XCODE")) {
        appendLog(tr("Selected driver does not support XCODE."));return false;
    }
    const auto compiler=driver["compiler"].toObject()["xcode"].toObject();
    const QString wrapper=buildDir+"/plc_wasm_main.c",ioFile=buildDir+"/plc_io.c";
    QFile input(driverDir+"/"+compiler["template"].toString());
    if(!input.open(QIODevice::ReadOnly)) {appendLog(tr("Cannot read WASM wrapper"));return false;}
    auto writeFile=[&](const QString& path,const QByteArray& bytes) {
        QFile file(path);return file.open(QIODevice::WriteOnly|QIODevice::Truncate) && file.write(bytes)==bytes.size();
    };
    if(!writeFile(wrapper,input.readAll())) return false;
    try {
        QFile locations(outDir+"/LOCATED_VARIABLES.h");
        if(!locations.open(QIODevice::ReadOnly)) throw QString("Cannot read located variables");
        const auto io=xcodeIoSource(QString::fromUtf8(locations.readAll()),qMin(4,compiler["di_count"].toInt()),qMin(4,compiler["do_count"].toInt()));
        if(!writeFile(ioFile,io.toUtf8())) throw QString("Cannot write I/O bindings");
    } catch(const QString& error) {appendLog(error);return false;}
    const QString wasm=buildDir+"/smart_sim_program.wasm";
    QStringList args{"--sysroot="+sdk+"/share/wasi-sysroot"};
    for(const auto& flag:compiler["cflags"].toArray()) args<<flag.toString();
    for(const auto& include:compiler["include_dirs"].toArray()) args<<"-I"<<driverDir+"/"+include.toString();
    args<<"-I"<<QString(MATIEC_DIR)+"/lib/C"<<"-I"<<outDir<<"-I"<<runtimeDir;
    args<<wrapper<<ioFile<<simVarsFile<<runtimeDir+"/sim_wasm_debug.c"<<iecSources<<"-o"<<wasm;
    for(const auto& flag:compiler["ldflags"].toArray()) args<<flag.toString();
    for(const auto& name : {"count","interval","name","type","io","read","write","buffer","read_text","write_text","release"}) args<<QString("-Wl,--export=tizi_debug_%1").arg(name);
    args<<m_project->cflags.split(' ',Qt::SkipEmptyParts)<<m_project->ldflags.split(' ',Qt::SkipEmptyParts);
    QString error;appendLog(tr("Building XCODE bytecode with WASI-SDK..."));
    if(!runProcessSync(sdk+"/bin/clang",args,60000,&error)) {appendLog(tr("WASM compile failed: ")+error);return false;}
    QFile wasmFile(wasm);if(!wasmFile.open(QIODevice::ReadOnly)) return false;
    const auto bytes=wasmFile.readAll();
    const qint64 limit=compiler["max_image_bytes"].toInteger(1024*1024);
    if(bytes.left(8)!=QByteArray::fromHex("0061736d01000000") || bytes.size()+8>qMin<qint64>(limit,1024*1024)) {
        appendLog(tr("Invalid WASM module or debug image exceeds target/SmartSim limit"));return false;
    }
    const QString image=buildDir+"/smart_sim_program.xcode.bin";
    QFile imageFile(image);if(!imageFile.open(QIODevice::WriteOnly|QIODevice::Truncate)) return false;
    QDataStream stream(&imageFile);stream.setByteOrder(QDataStream::LittleEndian);
    stream<<quint32(0x57415300)<<quint32(bytes.size());
    if(imageFile.write(bytes)!=bytes.size()) return false;
    imageFile.close();
    // Compile only the host transport and production engine as native code.
    // Generated PLC C and sim_vars.c are exclusively in the WASM module above.
    m_simBinary=buildDir+"/smart_sim_wasm_host";
    QStringList host{"-std=c11","-D_POSIX_C_SOURCE=200809L","-O2","-DSIM_WASM_BACKEND","-DXCODE_MODE","-I",runtimeDir,
        "-I",QString(MATIEC_DIR)+"/lib/C","-I",QString(XCODE_RUNTIME_DIR),"-I",wamr+"/include",
        runtimeDir+"/sim_main.c",runtimeDir+"/sim_wasm_host.c",QString(XCODE_RUNTIME_DIR)+"/app/xcode_runner.c",
        wamr+"/lib/libiwasm.a","-lm","-lpthread"};
#ifdef Q_OS_LINUX
    host<<"-ldl";
#endif
    host<<"-o"<<m_simBinary;
    if(!runProcessSync("cc",host,60000,&error)) {appendLog(tr("WAMR host compile failed: ")+error);return false;}
    m_simArguments={image};appendLog(tr("XCODE/WASM simulator ready: ")+wasm);return true;
}

bool SmartSimWidget::generateSimVars(const QString& outDir,const QString& simVarsFile,QString* error) const
{
    try {DebugSymbols::generate(outDir,simVarsFile,m_project);return true;}
    catch(const QString& message){if(error)*error=message;return false;}
}

bool SmartSimWidget::runProcessSync(const QString& program,
                                    const QStringList& args,
                                    int timeoutMs,
                                    QString* error) const
{
    QProcess proc;
    proc.start(program, args);
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(1000);
        if (error) *error = "process timed out";
        return false;
    }

    const QString out = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    if (proc.exitStatus()!=QProcess::NormalExit || proc.exitCode() != 0) {
        if (error) *error = err.isEmpty() ? out : err;
        return false;
    }
    if (error) *error = err;
    return true;
}

void SmartSimWidget::sendCommand(const QJsonObject& command)
{
    if (!m_process || m_process->state() != QProcess::Running)
        return;

    const QByteArray line = QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n';
    m_process->write(line);
}

void SmartSimWidget::requestVariables()
{
    if (m_ucode) { checkProgram(); return; }
    if (!m_process || m_process->state() != QProcess::Running)
        return;
    if(checkProgram())m_debugSession->requestStatusAndValues();
}

void SmartSimWidget::handleRuntimeLine(const QByteArray& line)
{
    if (line.isEmpty())
        return;

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (doc.isNull() || !doc.isObject()) {
        appendLog(tr("invalid runtime reply."));
        return;
    }

    m_debugSession->handleRuntimeReply(doc.object());
}

void SmartSimWidget::handleRuntimeVariables(const QVector<SimDebugValue>& vars)
{
    if (!m_debugValid && !vars.isEmpty()) return;
    m_lastValues.clear();
    for (const auto& var : vars) m_lastValues.insert(var.name, var);

    refreshIoPanel();
    emit debugValuesChanged(vars);
}

void SmartSimWidget::refreshIoPanel()
{
    const auto setDigital = [this](const QStringList& names, const QList<QLabel*>& leds,
                                   const QString& color, quint8 bits) {
        for (int i = 0; i < leds.size(); ++i) {
            const auto name = names.value(i);
            const bool on = name.isEmpty() ? (m_ucode && m_debugValid && i < 8 && (bits & (1 << i)))
                                           : m_lastValues.value(name).value.toBool();
            const auto style = ledStyle(on, color);
            if (leds[i]->styleSheet() != style) leds[i]->setStyleSheet(style);
        }
    };
    const auto setAnalog = [this](const QStringList& names, const QList<QProgressBar*>& bars, bool output) {
        for (int i = 0; i < bars.size(); ++i) {
            if (names.value(i).isEmpty() && m_ucode && m_debugValid && m_ucode->wordChannels && i < int(TZ_IO_WORDS)) {
                const auto& words = m_ucode->display;
                bars[i]->setValue(qMin(10000, int(output ? words.output[i] : words.input[i])));
                continue;
            }
            const auto var = m_lastValues.value(names.value(i));
            const bool volts = var.type == "REAL" || var.type == "LREAL";
            const double scaled = var.value.toDouble() * (volts ? 1000.0 : 1.0);
            bars[i]->setValue(qRound(qBound(0.0, scaled, 10000.0)));
        }
    };
    setDigital(m_diVars, m_diLeds, "#22c55e", m_inputBits);
    setDigital(m_doVars, m_doLeds, "#38bdf8", m_outputBits);
    setAnalog(m_aiVars, m_aiBars, false);
    setAnalog(m_aoVars, m_aoBars, true);
}

void SmartSimWidget::stopRuntime()
{
    if (m_ucode) {
        auto& sim = *m_ucode;
        sim.command([&] { sim.timer->stop(); m_retainRecord = sim.retained; });
        m_ucode.reset();
    }
    m_pollTimer->stop();
    if (!m_process || m_process->state() == QProcess::NotRunning)
        return;

    m_debugSession->resetSession();sendCommand(QJsonObject{{"cmd", "quit"}});
    if (!m_process->waitForFinished(1000)) {
        m_process->terminate();
        if (!m_process->waitForFinished(1000))
            m_process->kill();
    }
}

void SmartSimWidget::setRunState(RunState state)
{
    m_state = state;

    updateControls();
    updateStatusLabels();
    emit simulationRunStateChanged(stateText(m_state));
}

void SmartSimWidget::updateControls()
{
    const bool ready = programReady();
    m_startButton->setEnabled(ready && m_state != RunState::Running);
    m_pauseButton->setEnabled(ready && m_state == RunState::Running);
    m_stopButton->setEnabled(ready && m_state != RunState::Stopped);
    m_stepButton->setEnabled(ready && m_state != RunState::Running);
}

void SmartSimWidget::updateStatusLabels()
{
    const QString color = m_state == RunState::Running ? "#22c55e"
        : m_state == RunState::Paused ? "#f59e0b"
        : "#6b7280";
    const auto style = ledStyle(m_state != RunState::Stopped, color);
    if (m_stateLed->styleSheet() != style) m_stateLed->setStyleSheet(style);
    // The debug session consumes stateText() as a protocol token.
    m_stateText->setText((m_state == RunState::Running ? tr("Running") :
                          m_state == RunState::Paused ? tr("Paused") : tr("Stopped")).toUpper());
    m_tickText->setText(tr("Tick %1").arg(m_tick));
    m_scanText->setText(tr("Scan %1 us").arg(m_scanTimeUs));
    m_cycleText->setText(tr("Cycle %1 ms").arg(m_cycleMs));
}

void SmartSimWidget::appendLog(const QString& message)
{
    const QString line = QString("[%1] %2")
        .arg(QDateTime::currentDateTime().toString("HH:mm:ss"))
        .arg(message);
    emit simulationEvent(line);
}

bool SmartSimWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonRelease) {
        const auto ai = watched->property("simAiIndex");
        if (ai.isValid() && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            setAnalogInput(ai.toInt());
            return true;
        }
        const QVariant indexValue = watched->property("simDiIndex");
        if (indexValue.isValid()) {
            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            if (mouseEvent->button() == Qt::LeftButton) {
                toggleDigitalInput(indexValue.toInt());
                return true;
            }
        }
    }

    return QWidget::eventFilter(watched, event);
}

void SmartSimWidget::setAnalogInput(int index)
{
    const auto name = m_aiVars.value(index);
    if (name.isEmpty() && m_ucode && m_debugValid && m_ucode->wordChannels && index >= 0 && index < int(TZ_IO_WORDS)) {
        bool ok = false;
        auto* sim = m_ucode.get();
        const auto value = QInputDialog::getInt(this, QString("AI%1").arg(index), tr("Voltage (mV)"),
                                                sim->display.input[index], 0, 10000, 1, &ok);
        if (!ok || !m_debugValid || m_ucode.get() != sim || !m_aiVars.value(index).isEmpty()) return;
        sim->dispatch(true, [sim, index, value] {
            sim->panel.input[index] = quint16(value);
            sim->snapshot();
            return true;
        });
        return;
    }
    const auto var = m_lastValues.value(name);
    if (name.isEmpty() || !var.forceable || !var.value.isValid())
        return appendLog(tr("AI requires a forceable numeric variable."));
    const bool volts = var.type == "REAL" || var.type == "LREAL";
    bool ok = false;
    const auto value = QInputDialog::getDouble(this, QString("AI%1 · %2").arg(index).arg(name),
        volts ? tr("Voltage (V)") : tr("Voltage (mV)"), var.value.toDouble(), 0, volts ? 10 : 10000, volts ? 3 : 0, &ok);
    if (!ok || m_aiVars.value(index) != name || !m_debugValid) return;
    const QVariant input = volts ? QVariant(value) : QVariant(qRound(value));
    if (m_ucode) editUcode(TZ_FORCE, name, input, true);
    else forceVariable(name, input);
}

void SmartSimWidget::toggleDigitalInput(int index)
{
    if (m_ucode && !m_diVars.value(index).isEmpty()) {
        editUcode(TZ_FORCE, m_diVars.at(index), {}, true);
        return;
    }
    if (m_ucode) {
        if (index >= 0 && ensureSimulator()) {
            auto& sim = *m_ucode;
            sim.dispatch(true, [&sim, index] {
                if (index >= sim.vm.inputs) return false;
                sim.inputs ^= uint8_t(1 << index);
                sim.snapshot();
                return true;
            });
        }
        return;
    }
    if (index < 0 || index >= m_diVars.size())
        return;

    const QString name = m_diVars.at(index);
    if (name.isEmpty()) {
        appendLog(tr("DI%1 is not mapped to a variable.").arg(index));
        return;
    }
    if (!m_debugSession) {
        appendLog(tr("SmartSim debug session is not ready."));
        return;
    }
    if (!m_process || m_process->state() != QProcess::Running) {
        appendLog(tr("SmartSim program is not loaded. Download first."));
        return;
    }

    const SimDebugValue var = m_lastValues.value(name);
    const bool nextValue = !var.value.toBool();
    forceVariable(name,nextValue);
}

QString SmartSimWidget::ledStyle(bool on, const QString& onColor)
{
    const QString fill = on ? onColor : QStringLiteral("#4b5563");
    const QString border = on ? QStringLiteral("#f8fafc") : QStringLiteral("#1f2937");
    return QString(
        "QLabel {"
        "  border: 2px solid %1;"
        "  border-radius: 9px;"
        "  background: %2;"
        "}").arg(border, fill);
}

QString SmartSimWidget::stateText(RunState state)
{
    switch (state) {
    case RunState::Stopped: return "Stopped";
    case RunState::Running: return "Running";
    case RunState::Paused: return "Paused";
    }
    return "Unknown";
}
