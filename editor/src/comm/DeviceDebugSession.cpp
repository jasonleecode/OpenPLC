extern "C" {
#include "../../../runtime/include/tizi_resource.h"
}
#include "DeviceDebugSession.h"
#include "PlcProtocol.h"
#include "SerialTransport.h"
#include "TcpTransport.h"
#include "../sim/DebugValue.h"
#include <QUrl>
#include <QUrlQuery>
#include <QtEndian>
#include <cstring>
namespace {
const QStringList types =
{"BOOL", "INT", "DINT", "REAL", "LREAL", "SINT", "USINT", "UINT", "UDINT", "LINT", "ULINT", "BYTE", "WORD", "DWORD",
 "LWORD", "TIME", "DATE", "TOD", "DT", "STRING"};
QByteArray indexBytes(int index)
{
    QByteArray b(2, 0);
    qToLittleEndian<quint16>(index, b.data());
    return b;
}
}
DeviceDebugSession::DeviceDebugSession(QObject* parent) : QObject(parent)
{
    m_poll.setInterval(250);
    connect(&m_poll, &QTimer::timeout, this, &DeviceDebugSession::poll);
}
DeviceDebugSession::~DeviceDebugSession()
{
    blockSignals(true);
    disconnectDevice();
}
void DeviceDebugSession::disconnectDevice()
{
    ++m_generation;
    m_detached = false;
    m_poll.stop();
    if (m_transport) m_transport->disconnect(this);
    delete m_protocol;
    m_protocol = nullptr;
    if (m_transport) m_transport->close();
    delete m_transport;
    m_transport = nullptr;
    m_uri.clear();
    m_connected = m_symbolic = false;
    m_ucodeActive = m_mismatch = m_discardCapture = false;
    m_ucode = {};
    m_capabilities = 0;
    m_startAfterReset = false;
    m_readIndex = -1;
    m_framePc = -1;
    m_lastState = -1;
    m_symbols.clear();
    m_snapshotSize = 0;
    m_snapshotData.clear();
    m_sampleIndices.clear();
    m_snapshotNs = m_snapshotTick = 0;
    m_values.clear();
    emit valuesChanged({});
    emit connectionChanged(false);
    emit capabilitiesChanged(false, false, false);
}
void DeviceDebugSession::fail(const QString& error)
{
    m_poll.stop();
    m_connected = false;
    emit errorOccurred(error);
    if (!m_protocol) {
        disconnectDevice();
        return;
    }
    auto* failed = m_protocol;
    QTimer::singleShot(0, this, [this, failed, generation=m_generation] {
        if (m_generation==generation && m_protocol == failed) disconnectDevice();
    });
}
bool DeviceDebugSession::connectTo(const QString& uri, const QByteArray& expectedBuild, const UcodeDebug& ucode)
{
    if (m_transport) disconnectDevice();
    m_uri = uri;
    m_expectedBuild = expectedBuild;
    m_ucode = ucode;
    const QUrl url(uri);
    const auto scheme = url.scheme().toLower();
    if (scheme == "tcp" && !url.host().isEmpty() && url.port(6699) > 0 && url.port(6699) <= 65535) {
        auto* tcp = new TcpTransport(this);
        tcp->setHost(url.host());
        tcp->setPort(url.port(6699));
        m_transport = tcp;
    }
    else if (scheme == "serial") {
        auto* serial = new SerialTransport(this);
        const auto path = url.path().isEmpty() ? url.host() : url.path(QUrl::FullyDecoded);
        if (path.isEmpty()) {
            delete serial;
            emit errorOccurred("Serial URI requires a port");
            return false;
        }
        serial->setPort(path);
        const auto query=QUrlQuery(url);
        const int baud=query.hasQueryItem("baud") ? query.queryItemValue("baud").toInt() : 115200;
        if (baud<=0) {
            delete serial;
            emit errorOccurred(tr("Invalid serial baud rate."));
            return false;
        }
        serial->setBaudRate(baud);
        m_transport = serial;
    }
    else {
        emit errorOccurred("Use tcp://host:port or serial:///dev/ttyUSB0?baud=115200");
        return false;
    }
    auto* tcp=qobject_cast<TcpTransport*>(m_transport);
    if (!tcp && !m_transport->open()) {
        fail(tr("Cannot open %1. Check the serial port and permissions.").arg(m_transport->displayName()));
        return false;
    }
    connect(m_transport, &IPlcTransport::errorOccurred, this, [this, generation=m_generation](const QString& e){
        QTimer::singleShot(0, this, [this, generation, e] {
            if(m_generation==generation)fail(e);
        });
    });
    m_protocol = new PlcProtocol(m_transport, this);
    if (QUrlQuery(url).queryItemValue("protocol") !=
        "legacy") m_protocol->enableV2(QUrlQuery(url).queryItemValue("token",QUrl::FullyDecoded).toUtf8());
    connect(m_protocol, &PlcProtocol::commandResponse, this, &DeviceDebugSession::response);
    connect(m_protocol, &PlcProtocol::commandFailed, this, [this](uint8_t cmd, const QString& error){
        if (cmd >= TZ_DEPLOY_INFO && cmd <= TZ_DEPLOY_HISTORY) {
            emit deploymentReply(cmd, {}, error);
            return;
        }
        if (m_detached && cmd != 0x10 && cmd != 0x20) return;
        if (cmd == TZ_UCODE_FAULT && (error.startsWith("Runtime error 1:") || error.startsWith("Runtime error 2:")))
            return; // Reset or a failed worker can leave no instruction record.
        if (error.startsWith("Runtime error 9:")) {
            m_readIndex = -1;
            m_ucode.setForces({});
            m_framePc = -1;
            m_symbolic = false;
            m_capabilities = (m_capabilities & TZ_DEBUG_UCODE_FAULT) | 2;
            m_values.clear();
            emit valuesChanged({});
            emit capabilitiesChanged(false, false, true);
            emit errorOccurred(error);
            if (!m_connected) {
                m_connected = true;
                emit connectionChanged(true);
                m_poll.start();
            }
            return;
        }
        if (cmd == 0x20 &&
            (error == "Command rejected by target" || error.startsWith("Runtime error 3:") ||
             error.startsWith("Runtime error 2:"))) {
            m_symbolic = false;
            m_connected = true;
            emit connectionChanged(true);
            m_capabilities = m_protocol->isV2() ? 2 : 0;
            emit capabilitiesChanged(false, false, m_capabilities & 2);
            emit logMessage(
                error.startsWith("Runtime error 3:") ? "Runtime is online with no program. Build and download before running." : "Symbolic debugging is unavailable; update the program/runtime or reset to recover.");
            m_poll.start();
            poll();
            return;
        }
        if(m_connected && (cmd==0x11 || cmd==0x25) && (error.startsWith("Runtime error 3:") || error.startsWith("Runtime error 2:"))){
            m_startAfterReset=false;emit errorOccurred(error);return;
        }
        if (cmd == TZ_UCODE_FRAME && (error.startsWith("Runtime error 1:") ||
                                      error.startsWith("Runtime error 4:"))) {
            // A resume or step can overtake a queued poll for the old PC.
            m_readIndex = m_framePc = -1;
            m_discardCapture = false;
            m_protocol->sendGetStatus();
            if (error.startsWith("Runtime error 1:")) queryExecution();
            return;
        }
        if (cmd == TZ_UCODE_DEBUG && (error.startsWith("Runtime error 1:") ||
                                      error.startsWith("Runtime error 4:"))) {
            emit errorOccurred(error);
            return;
        }
        if ((cmd == TZ_UCODE_EDIT || (cmd >= 0x22 && cmd <= 0x27)) &&
            (error == "Command rejected by target" || error.startsWith("Runtime error 1:") ||
             error.startsWith("Runtime error 9:"))) {
            m_startAfterReset = false;
            emit errorOccurred(error);
            return;
        }
        QTimer::singleShot(0, this, [this, error, generation=m_generation] {
            if(m_generation==generation)fail(error);
        });
    });
    if (tcp) {
        connect(tcp,&TcpTransport::connected,m_protocol,&PlcProtocol::sendPing);
        tcp->openAsync();
    } else m_protocol->sendPing();
    return true;
}
void DeviceDebugSession::deploymentRequest(quint8 cmd, const QByteArray& bytes)
{
    if (!m_connected || !m_protocol || !m_protocol->isV2() || cmd < TZ_DEPLOY_INFO || cmd > TZ_DEPLOY_HISTORY) {
        emit deploymentReply(cmd, {}, tr("Connect to a Runtime v2 device first."));
        return;
    }
    m_protocol->requestCommand(cmd, bytes);
}

void DeviceDebugSession::detachProgram()
{
    if (m_protocol && m_ucodeActive) {
        if (showingFrame()) m_protocol->sendSetRun(false);
        else {
            m_protocol->requestCommand(0x29, indexBytes(0));
            if (supportsExecution()) setBreakpoints({});
        }
    }
    m_detached = m_mismatch = true;
    m_ucodeActive = m_symbolic = false;
    m_ucode = {};
    m_capabilities = 0;
    m_framePc = m_readIndex = -1;
    m_snapshotData.clear();
    m_values.clear();
    emit valuesChanged({});
    emit executionPosition(0, 0, {}, {}, 0, 0);
    emit capabilitiesChanged(false, false, false);
}

void DeviceDebugSession::bindProgram(const UcodeDebug& debug)
{
    if (!m_connected || !m_protocol) return;
    m_ucodeActive = false; // The previous program is no longer installed.
    detachProgram();
    m_ucode = debug;
    m_lastState = -1;
    m_protocol->requestCommand(0x20);
}

void DeviceDebugSession::response(uint8_t cmd, const QByteArray& data)
{
    if (cmd >= TZ_DEPLOY_INFO && cmd <= TZ_DEPLOY_HISTORY) {
        emit deploymentReply(cmd, data, {});
        return;
    }
    if (m_detached && cmd != 0x10 && cmd != 0x20) return;
    if (cmd == 1) {
        if (data.isEmpty()) {
            fail("Invalid target handshake");
            return;
        }
        m_protocol->requestCommand(0x20);
        return;
    }
    if (cmd == 0x20) {
        m_detached = false;
        if (data.size() != 36 || quint8(data[0]) != 1) {
            fail("Unsupported debug metadata");
            return;
        }
        m_capabilities = quint8(data[1]);
        m_count = qFromLittleEndian<quint16>(data.constData() + 2);
        if (m_count > 10000) {
            fail("Invalid debug symbol count");
            return;
        }
        if ((m_capabilities & TZ_DEBUG_UCODE) || !m_ucode.digest().isEmpty()) {
            m_ucodeActive = m_protocol->isV2() && (m_capabilities & TZ_DEBUG_UCODE) &&
                            m_count == 0 && data.mid(4, 32) == m_ucode.digest();
            m_mismatch = !m_ucodeActive;
            m_symbolic = m_ucodeActive;
            if (!m_ucodeActive) m_capabilities = 0;
            else {
                m_capabilities &= TZ_DEBUG_UCODE_FAULT | TZ_DEBUG_UCODE_EDIT | TZ_DEBUG_UCODE_EXEC | TZ_DEBUG_UCODE_FRAME | 0x0b;
                if (!supportsExecution()) m_capabilities &= ~8;
            }
            m_connected = true;
            emit connectionChanged(true);
            emit capabilitiesChanged(!readOnly(), m_capabilities & 1, m_capabilities & 2);
            if (m_mismatch) {
                emit valuesChanged({});
                emit logMessage(tr("No matching UCODE build. Monitoring is disabled. Build and download the current project."));
            }
            m_poll.start();
            poll();
            return;
        }
        if (!m_expectedBuild.isEmpty() && data.mid(4, 32) != m_expectedBuild) {
            fail("Program identity mismatch. Build and download the current project.");
            return;
        }
        m_symbolic = true;
        m_index = 0;
        m_symbols.clear();
        nextSymbol();
        return;
    }
    if (cmd == TZ_UCODE_DEBUG) {
        if (!supportsExecution()) return;
        if (data.isEmpty()) {
            m_protocol->sendGetStatus();
            queryExecution();
            return;
        }
        const bool extended = supportsFrames();
        const int header = extended ? 48 : 35;
        const int total = (data.size() - header) / 2;
        const int count = extended && data.size() >= header ? quint8(data[35]) : total;
        if (data.size() < header || (data.size() - header) % 2 || count > TZ_POINT_MAX ||
            count > total || total - count > TZ_POINT_MAX ||
            data.left(32) != m_ucode.digest() || quint8(data[32]) > TZ_HALT_CONDITION) {
            fail(tr("UCODE snapshot does not match the current build."));
            return;
        }
        QList<int> points, conditional;
        const auto* raw = reinterpret_cast<const uint8_t*>(data.constData());
        for (int i = 0; i < total; ++i)
            (i < count ? points : conditional) << tz_u16(raw + header + 2*i);
        // The worker keeps its continuation until the next scheduled scan.
        // Never request a paused frame while the scheduler is running.
        const int reason = m_lastState == TZ_PAUSED ? raw[32] : int(TZ_HALT_NONE);
        const int pc = tz_u16(raw + 33);
        const bool wasFrame = showingFrame();
        m_framePc = extended && (reason == TZ_HALT_BREAK || reason == TZ_HALT_STEP) ? pc : -1;
        if (wasFrame || showingFrame()) m_discardCapture = m_readIndex >= 0;
        emit executionPosition(reason, pc, points, conditional,
                               extended ? tz_u32(raw + 36) : 0, extended ? tz_u64(raw + 40) : 0);
        if ((wasFrame || showingFrame()) && m_readIndex < 0) poll();
        return;
    }
    if (cmd == TZ_UCODE_EDIT) {
        if (!m_ucodeActive || !m_ucode.setForces(data)) {
            fail(tr("UCODE snapshot does not match the current build."));
            return;
        }
        // Finish any paged snapshot that started before this edit without
        // combining old values with the new force indicators.
        m_discardCapture = m_readIndex >= 0;
        poll();
        return;
    }
    if (cmd == TZ_UCODE_FAULT) {
        const bool detailed = data.size() >= 35 && tz_resource_fault_detail(quint8(data[32]));
        if (!m_ucodeActive || data.size() != (detailed ? 40 : 35) || data.left(32) != m_ucode.digest() ||
            (detailed && !data[39])) {
            fail(tr("UCODE snapshot does not match the current build."));
            return;
        }
        const auto pc = qFromLittleEndian<quint16>(data.constData() + 33);
        const auto index = detailed ? qFromLittleEndian<qint32>(data.constData() + 35) : 0;
        emit errorOccurred(m_ucode.faultMessage(quint8(data[32]), pc, index, detailed ? quint8(data[39]) : 0));
        return;
    }
    if (cmd == TZ_UCODE_CAPTURE || cmd == TZ_UCODE_FRAME) {
        if (!m_ucodeActive || !m_symbolic) return;
        if (data.size() != 4 || tz_u32(reinterpret_cast<const uint8_t*>(data.constData())) !=
                TZ_UCODE_HEADER + m_ucode.stateSize() ||
                TZ_UCODE_HEADER + m_ucode.stateSize() > m_protocol->snapshotCapacity()) {
            fail(tr("UCODE snapshot does not match the current build."));
            return;
        }
        m_snapshotSize = TZ_UCODE_HEADER + m_ucode.stateSize();
        m_snapshotData.clear();
        readSnapshot();
        return;
    }
    if (cmd == TZ_UCODE_SNAPSHOT) {
        m_readIndex = -1;
        if (m_discardCapture) {
            m_discardCapture = false;
            poll();
            return;
        }
        if (!m_ucodeActive || !m_symbolic) return;
        if (data.size() != int(TZ_UCODE_HEADER) + m_ucode.stateSize() ||
            data.mid(17, 32) != m_ucode.digest()) {
            m_values.clear();
            emit valuesChanged({});
            fail(tr("UCODE snapshot does not match the current build."));
            return;
        }
        const auto* bytes = reinterpret_cast<const uint8_t*>(data.constData());
        m_snapshotTick = tz_u64(bytes);
        m_snapshotNs = tz_u64(bytes + 8);
        m_values = m_ucode.values({QByteArrayView(data).sliced(TZ_UCODE_HEADER),
            bytes[49], showingFrame() ? bytes[TZ_UCODE_HEADER] : bytes[16],
            bytes[49], bytes[50], bytes[51], m_snapshotTick != 0 && !showingFrame()});
        emit valuesChanged(m_values);
        return;
    }
    if (cmd == 0x26) {
        if (data.size() < 4 || quint8(data[0]) >= types.size()) {
            fail("Invalid variable descriptor");
            return;
        }
        Symbol s{QString::fromUtf8(data.mid(3)), types[quint8(data[0])], quint8(data[0]), qFromLittleEndian<quint16>(
                     data.constData() + 1)};
        const int sizes[] = {1, 2, 4, 4, 8, 1, 1, 2, 4, 8, 8, 1, 2, 4, 8};
        if (s.name.isEmpty() || s.size < 1 || s.size > 128 || (s.code < 15 && s.size != sizes[s.code]) ||
            (s.code >= 15 && s.code <= 18 && s.size != 8 && s.size != 16)) {
            fail("Invalid variable descriptor");
            return;
        }
        for (const auto& previous:m_symbols) if (previous.name == s.name) {
                fail("Duplicate target variable path");
                return;
            }
        m_symbols << s;
        m_index++;
        nextSymbol();
        return;
    }
    if (cmd == 0x10) {
        if (data.size() != (m_protocol->isV2() ? 31 : 5)) {
            fail("Invalid status response");
            return;
        }
        if (m_protocol->isV2() && data[0] == TZ_ERROR && m_lastState != TZ_ERROR) {
            emit errorOccurred(QString("PLC execution fault %1; reset or download to recover")
                               .arg(qFromLittleEndian<quint16>(data.constData() + 29)));
            if (m_ucodeActive && (m_capabilities & TZ_DEBUG_UCODE_FAULT))
                m_protocol->requestCommand(TZ_UCODE_FAULT);
        }
        if (showingFrame() && data[0] != TZ_PAUSED) {
            m_framePc = -1;
            m_discardCapture = m_readIndex >= 0;
        }
        if (supportsExecution() && data[0] == TZ_PAUSED && m_lastState != TZ_PAUSED)
            queryExecution();
        m_lastState = quint8(data[0]);
        if (m_protocol->isV2()) {
            const auto *p = reinterpret_cast<const uint8_t*>(data.constData());
            emit scanStatus(p[0], tz_u64(p+5), tz_u32(p+25), tz_u32(p+1), tz_u32(p+21));
        }
        emit runStateChanged(
            data[0] == TZ_ERROR ? "Fault" : data[0] == TZ_EMPTY ? "Empty" : data[0] == 1 ? "Running" : data[0] ==
            2 ? "Paused" : "Stopped");
        return;
    }
    if (cmd == 0x12) {
        if (data.size() != 2) {
            fail("Invalid I/O response");
            return;
        }
        QVector<SimDebugValue> values;
        for (int i = 0; i < 4; i++) {
            values.append({QString("DI%1").arg(i), "BOOL", bool(quint8(data[0]) & (1 << i)), false});
            values.append({QString("DO%1").arg(i), "BOOL", bool(quint8(data[1]) & (1 << i)), false});
        }
        emit valuesChanged(values);
        return;
    }
    if (cmd == TZ_SNAPSHOT) {
        if (data.size() != 20) {
            fail("Invalid snapshot metadata");
            return;
        }
        m_snapshotSize = qFromLittleEndian<quint32>(data.constData());
        m_snapshotTick = qFromLittleEndian<quint64>(data.constData() + 4);
        m_snapshotNs = qFromLittleEndian<quint64>(data.constData() + 12);
        if (m_snapshotSize < 2 || m_snapshotSize > m_protocol->snapshotCapacity()) {
            fail("Invalid snapshot size");
            return;
        }
        m_snapshotData.clear();
        readSnapshot();
        return;
    }
    if (cmd == TZ_SNAPSHOT_READ) {
        if (data.isEmpty() || m_snapshotData.size() + data.size() > m_snapshotSize) {
            fail("Invalid snapshot chunk");
            return;
        }
        m_snapshotData += data;
        if (m_snapshotData.size() < m_snapshotSize) {
            readSnapshot();
            return;
        }
        if (m_ucodeActive) {
            response(TZ_UCODE_SNAPSHOT, m_snapshotData);
            return;
        }
        const auto* bytes = reinterpret_cast<const uint8_t*>(m_snapshotData.constData());
        if (tz_u16(bytes) != m_sampleIndices.size()) {
            fail("Invalid snapshot count");
            return;
        }
        int off = 2;
        QVector<SimDebugValue> values;
        for (const auto& symbol:m_symbols) values.append({symbol.name, symbol.type, QVariant(), false});
        for (int index:m_sampleIndices) {
            if (off + 4 > m_snapshotData.size()) {
                fail("Truncated snapshot");
                return;
            }
            const int id = tz_u16(bytes + off), len = tz_u16(bytes + off + 2);
            off += 4;
            if (id != index || len != m_symbols[id].size + 1 || off + len > m_snapshotData.size()) {
                fail("Invalid snapshot variable");
                return;
            }
            const auto value = decode(m_symbols[id], m_snapshotData.mid(off + 1, len - 1));
            if (!value.isValid()) {
                fail("Invalid snapshot value");
                return;
            }
            values[id].value = value;
            values[id].forced = bytes[off] != 0;
            off += len;
        }
        if (off != m_snapshotData.size()) {
            fail("Unexpected snapshot data");
            return;
        }
        m_values = values;
        m_readIndex = -1;
        emit valuesChanged(m_values);
        return;
    }
    if (cmd == 0x21) {
        if (m_readIndex < 0 || m_readIndex >= m_symbols.size()) return;
        const auto& s = m_symbols[m_readIndex];
        if (data.size() != s.size + 1) {
            fail("Invalid variable response");
            return;
        }
        const auto v = decode(s, data.mid(1));
        if (!v.isValid()) {
            fail("Invalid typed variable data");
            return;
        }
        m_values.append({s.name, s.type, v, data[0] != 0});
        m_readIndex++;
        if (m_readIndex < m_symbols.size()) m_protocol->requestCommand(0x21, indexBytes(m_readIndex));
        else {
            m_readIndex = -1;
            emit valuesChanged(m_values);
        }
        return;
    }
    if (cmd == 0x25 && !m_symbolic) {
        m_protocol->requestCommand(0x20);
    }
    if (cmd == 0x25 && m_startAfterReset) {
        m_startAfterReset = false;
        m_protocol->sendSetRun(true);
    }
    if (cmd == 0x11 || (cmd >= 0x22 && cmd <= 0x27)) {
        emit logMessage("Target command confirmed");
        m_protocol->sendGetStatus();
        if (supportsExecution() && (cmd == 0x11 || cmd == 0x25))
            queryExecution();
    }
}
void DeviceDebugSession::nextSymbol()
{
    if (m_index < m_count) {
        m_protocol->requestCommand(0x26, indexBytes(m_index));
        return;
    }
    m_connected = true;
    emit connectionChanged(true);
    emit capabilitiesChanged(true, m_capabilities & 1, m_capabilities & 2);
    m_poll.start();
    poll();
}
void DeviceDebugSession::poll()
{
    if (!m_connected || !m_protocol) return;
    m_protocol->sendGetStatus();
    if (!m_symbolic) {
        // A mismatched build may only show device status, even on later polls.
        if (!m_ucodeActive && !m_mismatch) m_protocol->sendReadIo();
        return;
    }
    if (m_readIndex >= 0) return;
    m_values.clear();
    if (m_ucodeActive) {
        m_readIndex = 0;
        if (showingFrame())
            m_protocol->requestCommand(TZ_UCODE_FRAME, m_ucode.digest() + indexBytes(m_framePc));
        else
            m_protocol->requestCommand(TZ_UCODE_HEADER + m_ucode.stateSize() > TZ_PAYLOAD
                                       ? TZ_UCODE_CAPTURE : TZ_UCODE_SNAPSHOT);
        return;
    }
    if (m_symbols.isEmpty()) {
        emit valuesChanged({});
        return;
    }
    m_readIndex = 0;
    if (m_protocol->isV2()) {
        m_sampleIndices.clear();
        int used = 2;
        QByteArray indexes;
        const auto append = [&](int i){
                                if (m_sampleIndices.contains(i) || indexes.size() + 2 > TZ_PAYLOAD ||
                                    used + 5 + m_symbols[i].size > int(m_protocol->snapshotCapacity())) return;
                                used += 5 + m_symbols[i].size;
                                m_sampleIndices << i;
                                indexes += indexBytes(i);
                            };
        for (int i = 0; i < m_symbols.size(); i++) if (m_watch.contains(m_symbols[i].name)) append(i);
        for (int i = 0; i < m_symbols.size(); i++) append(i);
        m_protocol->requestCommand(TZ_SNAPSHOT, indexes);
        return;
    }
    m_protocol->requestCommand(0x21, indexBytes(0));
}
void DeviceDebugSession::control(const QString& command)
{
    if (!m_connected || !m_protocol) {
        emit errorOccurred("Target is disconnected");
        return;
    }
    if (m_mismatch && command != "stop") {
        emit errorOccurred(tr("Program identity mismatch. Download the current build first."));
        return;
    }
    if (command == "start" || command == "stop" || command == "pause") {
        if (command == "pause") {
            if (!m_protocol->isV2()) {
                emit errorOccurred("Pause requires Runtime v2");
                return;
            }
            m_protocol->requestCommand(0x11, QByteArray(1, 2));
        }
        else {
            if (command == "stop" && m_ucodeActive) {
                m_ucode.setForces({});
                m_discardCapture = m_readIndex >= 0;
            }
            m_protocol->sendSetRun(command == "start");
        }
        return;
    }
    const bool restart = m_ucodeActive && (command == "warmStart" || command == "hotStart");
    if ((command == "reset" || command == "coldStart" || restart) && (m_capabilities & 2)) {
        if (m_ucodeActive) {
            m_ucode.setForces({});
            m_discardCapture = m_readIndex >= 0;
        }
        m_startAfterReset = command != "reset";
        m_protocol->requestCommand(0x25, QByteArray(1, command == "warmStart" ? 2 : command == "hotStart" ? 3 : 0));
        return;
    }
    if (command == "step" && (m_capabilities & 1)) {
        m_protocol->requestCommand(0x25, QByteArray(1, 1));
        return;
    }
    emit errorOccurred("Target does not support this operation");
}
QByteArray DeviceDebugSession::encode(const Symbol& s, const QVariant& value, bool* ok)const
{
    bool valid;
    const auto parsed = DebugValue::parse(s.type, DebugValue::text(value), &valid);
    *ok = false;
    if (!valid) return {};
    QByteArray b(s.size, 0);
    quint64 bits = 0;
    if (s.type == "STRING") {
        const auto text = parsed.toString().toUtf8();
        if (text.size() > s.size - 1 || text.size() > 126) return {};
        b[0] = char(text.size());
        b.replace(1, text.size(), text);
        *ok = true;
        return b;
    }
    if (s.code >= 15 && s.code <= 18) {
        if (s.size != 8 && s.size != 16) return {};
        const qint64 ns = parsed.toString().toLongLong(), sec = ns / 1000000000LL, part = ns % 1000000000LL;
        if (s.size == 8) {
            if (sec < INT32_MIN || sec > INT32_MAX) return {};
            qToLittleEndian<qint32>(sec, b.data());
            qToLittleEndian<qint32>(part, b.data() + 4);
        }
        else{
            qToLittleEndian<qint64>(sec, b.data());
            qToLittleEndian<qint64>(part, b.data() + 8);
        }
        *ok = true;
        return b;
    }
    if (s.type == "REAL") {
        if (s.size != 4) return {};
        float f = parsed.toFloat();
        quint32 u;
        std::memcpy(&u, &f, 4);
        bits = u;
    }
    else if (s.type == "LREAL") {
        if (s.size != 8) return {};
        double d = parsed.toDouble();
        std::memcpy(&bits, &d, 8);
    }
    else if (s.type == "BOOL") bits = parsed.toBool();
    else bits =
            parsed.toString().startsWith('-') ? quint64(parsed.toString().toLongLong()) : parsed.toString().toULongLong();
    if (s.size > 8) return {};
    for (int i = 0; i < s.size; i++) b[i] = char(bits >> (8 * i));
    *ok = true;
    return b;
}
QVariant DeviceDebugSession::decode(const Symbol& s, const QByteArray& b)const
{
    if (s.type == "STRING") {
        int n = quint8(b[0]);
        if (n > b.size() - 1) return {};
        return QString::fromUtf8(b.mid(1, n));
    }
    if (s.code >= 15 && s.code <= 18) {
        qint64 sec, ns;
        if (b.size() == 8) {
            sec = qFromLittleEndian<qint32>(b.constData());
            ns = qFromLittleEndian<qint32>(b.constData() + 4);
        }
        else if (b.size() == 16) {
            sec = qFromLittleEndian<qint64>(b.constData());
            ns = qFromLittleEndian<qint64>(b.constData() + 8);
        }
        else return {};
        if (sec > INT64_MAX / 1000000000LL || sec < INT64_MIN / 1000000000LL) return {};
        if (ns <= -1000000000LL || ns >= 1000000000LL) return {};
        const qint64 base = sec * 1000000000LL;
        if ((ns > 0 && base > INT64_MAX - ns) || (ns < 0 && base < INT64_MIN - ns)) return {};
        return QString::number(base + ns);
    }
    if (b.size() > 8) return {};
    quint64 bits = 0;
    for (int i = 0; i < b.size(); i++) bits |= quint64(quint8(b[i])) << (8 * i);
    if (s.type == "BOOL") return bits != 0;
    if (s.type == "REAL" && b.size() == 4) {
        quint32 u = bits;
        float f;
        std::memcpy(&f, &u, 4);
        return double(f);
    }
    if (s.type == "LREAL" && b.size() == 8) {
        double d;
        std::memcpy(&d, &bits, 8);
        return d;
    }
    const bool sign = s.type == "SINT" || s.type == "INT" || s.type == "DINT" || s.type == "LINT";
    if (sign) {
        if (b.size() < 8 && (quint8(b.back()) & 128)) bits |= (~quint64(0)) << (8 * b.size());
        if (s.type == "LINT") return QString::number(qint64(bits));
        return qint64(bits);
    }
    return b.size() == 8 ? QVariant(QString::number(bits)) : QVariant(bits);
}
bool DeviceDebugSession::readOnly() const
{
    return m_mismatch || showingFrame() || (m_ucodeActive && !(m_capabilities & TZ_DEBUG_UCODE_EDIT));
}

void DeviceDebugSession::writeVariable(const QString& name, const QVariant& value, bool force)
{
    if (readOnly()) {
        emit errorOccurred(tr("UCODE variables are read-only."));
        return;
    }
    if (!m_symbolic || !m_connected) {
        emit errorOccurred("Symbolic debugging is unavailable");
        return;
    }
    if (m_ucodeActive) {
        const auto request = m_ucode.edit(name, force ? TZ_FORCE : TZ_WRITE_ONCE, value);
        if (request.isEmpty()) emit errorOccurred(tr("Cannot edit %1. Check the type, address and active forces.").arg(name));
        else m_protocol->requestCommand(TZ_UCODE_EDIT, m_ucode.digest() + request);
        return;
    }
    for (int i = 0; i < m_symbols.size(); i++) if (m_symbols[i].name == name) {
            bool ok;
            auto b = encode(m_symbols[i], value, &ok);
            if (!ok) {
                emit errorOccurred("Invalid or out-of-range variable value");
                return;
            }
            m_protocol->requestCommand(force ? 0x23 : 0x22, indexBytes(i) + b);
            return;
        }
    emit errorOccurred("Unknown variable path");
}
void DeviceDebugSession::releaseVariable(const QString& name)
{
    if (readOnly() || !m_symbolic || !m_connected) return;
    if (m_ucodeActive) {
        const auto request = m_ucode.edit(name, TZ_RELEASE);
        if (request.isEmpty()) emit errorOccurred(tr("UCODE variables are read-only."));
        else m_protocol->requestCommand(TZ_UCODE_EDIT, m_ucode.digest() + request);
        return;
    }
    for (int i = 0; i < m_symbols.size(); i++) if (m_symbols[i].name == name) {
            m_protocol->requestCommand(0x24, indexBytes(i));
            return;
        }
    emit errorOccurred("Unknown variable path");
}

void DeviceDebugSession::queryExecution()
{
    requestExecution(QByteArray(1, supportsFrames() ? TZ_EXEC_DETAILS : TZ_EXEC_QUERY));
}

void DeviceDebugSession::setConditionalBreakpoints(const QList<int>& points, const QString& name,
                                                  const QString& op, const QVariant& value)
{
    if (supportsFrames()) requestExecution(m_ucode.conditionalBreakpoints(points, name, op, value));
}

void DeviceDebugSession::requestExecution(const QByteArray& request)
{
    if (!m_connected || !m_protocol || !supportsExecution()) return;
    if (request.isEmpty()) emit errorOccurred(tr("Invalid UCODE breakpoint or pause condition."));
    else m_protocol->requestCommand(TZ_UCODE_DEBUG, m_ucode.digest() + request);
}

void DeviceDebugSession::setBreakpoints(const QList<int>& points)
{
    requestExecution(UcodeDebug::breakpoints(points));
}

void DeviceDebugSession::stepInstruction()
{
    requestExecution(QByteArray(1, TZ_EXEC_STEP));
}

void DeviceDebugSession::setPauseCondition(const QString& name, const QString& op, const QVariant& value)
{
    if (!m_symbolic || !(m_capabilities & 8)) {
        emit errorOccurred("Target does not support scan-boundary conditions");
        return;
    }
    if (m_ucodeActive) return requestExecution(m_ucode.condition(name, op, value));
    if (name.isEmpty()) {
        m_protocol->requestCommand(0x27, indexBytes(65535));
        return;
    }
    const QStringList ops{"==", "!=", ">", ">=", "<", "<="};
    const int code = ops.indexOf(op);
    if (code < 0) return;
    for (int i = 0; i < m_symbols.size(); i++) if (m_symbols[i].name == name) {
            bool ok;
            const auto bytes = encode(m_symbols[i], value, &ok);
            if (!ok) {
                emit errorOccurred("Invalid condition value");
                return;
            }
            m_protocol->requestCommand(0x27, indexBytes(i) + char(code) + bytes);
            return;
        }
}

bool DeviceDebugSession::coherentSnapshots() const
{
    return m_protocol && m_protocol->isV2();
}
void DeviceDebugSession::readSnapshot()
{
    QByteArray offset(4, 0);
    qToLittleEndian<quint32>(m_snapshotData.size(), offset.data());
    m_protocol->requestCommand(TZ_SNAPSHOT_READ, offset);
}
