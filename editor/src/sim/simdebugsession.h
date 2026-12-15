#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QTimer>
#include <QVariant>
#include <QVector>
struct SimDebugValue {
    QString name;
    QString type;
    QVariant value;
    bool forced = false;
    bool writable = true, forceable = true;
};
class SimDebugSession : public QObject {
    Q_OBJECT
public:
    explicit SimDebugSession(QObject* parent = nullptr);
    void requestCommand(const QJsonObject& command);
    void resetSession();
    void setTraceVariables(const QStringList& names);
    void clearTraceVariables();
    QStringList traceVariables() const;
    void handleRuntimeReply(const QJsonObject& reply);
    void requestStatusAndValues();
    void forceVariable(const QString& name, const QVariant& value);
    void writeVariable(const QString& name, const QVariant& value);
    void releaseVariable(const QString& name);
    bool hasPendingCommand() const
    {
        return !m_pending.isEmpty();
    }
signals:
    void commandReady(const QJsonObject& command);
    void commandFinished(const QString& command, bool success, const QString& error);
    void runtimeBackend(const QString& backend);
    void runtimeHello(const QString& name, int version, int variableCount);
    void runtimeError(const QString& message);
    void runtimeFault();
    void runStateUpdated(const QString& state);
    void statusUpdated(bool running, quint64 tick, int scanTimeUs, int intervalMs);
    void valuesUpdated(const QVector<SimDebugValue>& values);
    void traceUpdated(const QJsonArray& samples);
    void stopped();
private:
    QVector<SimDebugValue> parseVariables(const QJsonArray& vars) const;
    void sendNext();
    QQueue<QJsonObject> m_queue;
    QJsonObject m_pending;
    QTimer m_deadline;
    quint64 m_sequence = 0;
    QSet<QString> m_traceVariables;
    quint64 m_tick = 0;
    int m_scanTimeUs = 0, m_intervalMs = 10;
    bool m_running = false;
};
