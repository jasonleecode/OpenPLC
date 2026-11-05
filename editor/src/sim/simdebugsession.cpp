#include "simdebugsession.h"
SimDebugSession::SimDebugSession(QObject* parent) : QObject(parent)
{
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(2000);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        const auto cmd = m_pending.value("cmd").toString();
        resetSession();
        const QString error = "Runtime response timed out: " + cmd;
        emit commandFinished(cmd, false, error);
        emit runtimeError(error);
        emit runtimeFault();
    });
}
void SimDebugSession::resetSession()
{
    m_deadline.stop();
    m_pending = {};
    m_queue.clear();
    m_tick = 0;
    m_running = false;
}
void SimDebugSession::requestCommand(const QJsonObject& command)
{
    const QString cmd = command["cmd"].toString();
    if (cmd == "status" || cmd == "readVars" || cmd == "traceData") {
        if (m_pending.value("cmd").toString() == cmd) return;
        for (const auto& queued:m_queue) if (queued["cmd"].toString() == cmd) return;
    }
    if (m_queue.size() >= 64) {
        emit runtimeError("Too many pending debug commands");
        return;
    }
    m_queue.enqueue(command);
    sendNext();
}
void SimDebugSession::sendNext()
{
    if (!m_pending.isEmpty() || m_queue.isEmpty()) return;
    m_pending = m_queue.dequeue();
    m_pending["id"] = qint64(++m_sequence);
    m_deadline.start();
    emit commandReady(m_pending);
}
void SimDebugSession::setTraceVariables(const QStringList& names)
{
    m_traceVariables = QSet<QString>(names.cbegin(), names.cend());
    requestCommand({{"cmd", "setTraceVariables"}, {"names", QJsonArray::fromStringList(names)}});
    requestCommand({{"cmd", "traceData"}});
}
void SimDebugSession::clearTraceVariables()
{
    setTraceVariables({});
}
QStringList SimDebugSession::traceVariables()const
{
    auto names = m_traceVariables.values();
    names.sort();
    return names;
}
void SimDebugSession::handleRuntimeReply(const QJsonObject& reply)
{
    const quint64 id = reply["id"].toInteger();
    if (id && (m_pending.isEmpty() || id != quint64(m_pending["id"].toInteger()))) return;
    const QString command = id ? m_pending.value("cmd").toString() : QString();
    if (id) {
        m_deadline.stop();
        m_pending = {};
    }
    const bool ok = reply["ok"].toBool();
    if (!ok) {
        const QString error = reply["error"].toString("Unknown runtime error");
        emit runtimeError(error);
        if (!command.isEmpty()) emit commandFinished(command, false, error);
        if (reply["fatal"].toBool()) {
            resetSession();
            emit runtimeFault();
            return;
        }
        sendNext();
        return;
    }
    if (reply.contains("backend")) emit runtimeBackend(reply["backend"].toString());
    if (reply.contains("name")) emit runtimeHello(reply["name"].toString(),
                                                  reply["version"].toInt(), reply["varCount"].toInt());
    if (reply.contains("tick")) m_tick = reply["tick"].toInteger();
    if (reply.contains("scanTimeUs")) m_scanTimeUs = reply["scanTimeUs"].toInt();
    if (reply.contains("intervalMs")) m_intervalMs = reply["intervalMs"].toInt();
    if (reply.contains("running")) m_running = reply["running"].toBool();
    if (reply.contains("tick") || reply.contains("running")) emit statusUpdated(m_running, m_tick, m_scanTimeUs,
                                                                                m_intervalMs);
    if (reply.contains("state")) emit runStateUpdated(reply["state"].toString());
    if (reply.contains("vars") && !reply.contains("history")) emit valuesUpdated(parseVariables(
                                                                                     reply["vars"].toArray()));
    if (reply.contains("history")) emit traceUpdated(reply["history"].toArray());
    if (reply["closed"].toBool()) emit stopped();
    if (!command.isEmpty()) emit commandFinished(command, true, {});
    sendNext();
}
void SimDebugSession::requestStatusAndValues()
{
    requestCommand({{"cmd", "status"}});
    requestCommand({{"cmd", "readVars"}});
    if (!m_traceVariables.isEmpty()) requestCommand({{"cmd", "traceData"}});
}
void SimDebugSession::forceVariable(const QString& name, const QVariant& value)
{
    requestCommand({{"cmd", "forceVar"}, {"name", name}, {"value", QJsonValue::fromVariant(value)}});
}
void SimDebugSession::writeVariable(const QString& name, const QVariant& value)
{
    requestCommand({{"cmd", "writeVar"}, {"name", name}, {"value", QJsonValue::fromVariant(value)}});
}
void SimDebugSession::releaseVariable(const QString& name)
{
    requestCommand({{"cmd", "releaseForce"}, {"name", name}});
}
QVector<SimDebugValue> SimDebugSession::parseVariables(const QJsonArray& vars)const
{
    QVector<SimDebugValue> result;
    result.reserve(vars.size());
    for (const auto& value:vars) {
        const auto var = value.toObject();
        result.append({var["name"].toString(), var["type"].toString(), var["value"].toVariant(),
                       var["forced"].toBool()});
    }
    return result;
}
