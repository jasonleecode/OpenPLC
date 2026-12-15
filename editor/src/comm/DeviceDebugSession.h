#pragma once
#include <QObject>
#include <QTimer>
#include <QQueue>
#include "../sim/UcodeDebug.h"
class IPlcTransport;
class PlcProtocol;
class DeviceDebugSession : public QObject {
    Q_OBJECT
public:
    explicit DeviceDebugSession(QObject* parent = nullptr);
    ~DeviceDebugSession() override;
    bool connectTo(const QString& uri, const QByteArray& expectedBuild = {}, const UcodeDebug& ucode = {});
    void disconnectDevice();
    void detachProgram();
    void bindProgram(const UcodeDebug& debug);
    void deploymentRequest(quint8 command, const QByteArray& bytes = {});
    void watchVariables(const QStringList& names) { m_watch = names; }
    void watchVariable(const QString& name)
    {
        m_watch = QStringList{name};
    }
    quint64 snapshotTimeNs() const
    {
        return m_snapshotNs;
    }
    quint64 snapshotTick() const
    {
        return m_snapshotTick;
    }
    bool coherentSnapshots() const;
    void control(const QString& command);
    void writeVariable(const QString& name, const QVariant& value, bool force);
    void setConditionalBreakpoints(const QList<int>& points, const QString& name,
                                   const QString& op, const QVariant& value);
    void setBreakpoints(const QList<int>& points);
    void stepInstruction();
    void setPauseCondition(const QString& name, const QString& op, const QVariant& value);
    void releaseVariable(const QString& name);
    bool isConnected()const
    {
        return m_connected;
    }
    bool supportsExecution() const { return m_ucodeActive && (m_capabilities & 0x80); }
    bool supportsFrames() const { return supportsExecution() && (m_capabilities & 0x04); }
    bool showingFrame() const { return m_framePc >= 0; }
    bool supportsCondition()const
    {
        return m_capabilities & 8;
    }
    bool symbolsAvailable()const
    {
        return m_symbolic;
    }
    bool programMismatch() const { return m_mismatch; }
    bool ucodeActive() const { return m_ucodeActive; }
    bool readOnly() const;
    QJsonObject ucodeManifest() const { return m_ucodeActive ? m_ucode.manifest() : QJsonObject(); }
    QString uri()const
    {
        return m_uri;
    }
signals:
    void deploymentReply(quint8 command, const QByteArray& bytes, const QString& error);
    void scanStatus(quint8 state, quint64 tick, quint32 period, quint32 scan, quint32 overruns);
    void executionPosition(int reason, int pc, const QList<int>& points,
                           const QList<int>& conditional, quint32 acc, quint64 wide);
    void connectionChanged(bool connected);
    void runStateChanged(const QString& state);
    void valuesChanged(const QVector<SimDebugValue>& values);
    void errorOccurred(const QString& error);
    void logMessage(const QString& message);
    void capabilitiesChanged(bool symbolic, bool step, bool reset);
private:
    struct Symbol {
        QString name, type;
        int code = 0, size = 0;
    };
    void fail(const QString& error);
    void response(uint8_t cmd, const QByteArray& data);
    void poll();
    void nextSymbol();
    QByteArray encode(const Symbol& symbol, const QVariant& value, bool* ok)const;
    QVariant decode(const Symbol& symbol, const QByteArray& data)const;
    IPlcTransport* m_transport = nullptr;
    PlcProtocol* m_protocol = nullptr;
    QTimer m_poll;
    QString m_uri;
    QByteArray m_expectedBuild;
    void queryExecution();
    int m_framePc = -1;
    void requestExecution(const QByteArray& request);
    UcodeDebug m_ucode;
    bool m_ucodeActive = false, m_mismatch = false, m_discardCapture = false;
    QVector<Symbol> m_symbols;
    QVector<SimDebugValue> m_values;
    int m_count = 0, m_index = 0, m_readIndex = -1;
    bool m_connected = false, m_symbolic = false;
    bool m_startAfterReset = false;
    quint8 m_capabilities = 0;
    QStringList m_watch;
    bool m_detached = false;
    int m_lastState = -1;
    quint64 m_generation = 0;
    QVector<int> m_sampleIndices;
    QByteArray m_snapshotData;
    quint32 m_snapshotSize = 0;
    quint64 m_snapshotNs = 0, m_snapshotTick = 0;
    void readSnapshot();

};
