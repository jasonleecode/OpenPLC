extern "C" {
#include "../../../runtime/include/tizi_resource.h"
}
#include "PlcProtocol.h"
#include "IPlcTransport.h"
#include <QTimer>
#include <QtEndian>
#include <QRandomGenerator>

PlcProtocol::PlcProtocol(IPlcTransport* transport, QObject* parent)
    : QObject(parent)
    , m_transport(transport)
    , m_timeoutTimer(new QTimer(this))
{
    m_clock.start();
    m_sequence = QRandomGenerator::global()->bounded(1u, 0x7fffffffu);
    m_timeoutTimer->setSingleShot(true);
    connect(m_timeoutTimer, &QTimer::timeout, this, &PlcProtocol::onTimeout);
    connect(m_transport,    &IPlcTransport::dataReceived,
            this, &PlcProtocol::onDataReceived);
}

PlcProtocol::~PlcProtocol()
{
    closeSession();
}
void PlcProtocol::closeSession()
{
    if (m_v2 && m_session && m_transport->isOpen()) {
        TzMessage q{};
        q.command = TZ_CLOSE;
        q.sequence = ++m_sequence;
        q.session = m_session;
        uint8_t bytes[TZ_ENCODED_MAX];
        const auto n = tz_encode(&q, bytes);
        m_transport->write(QByteArray(reinterpret_cast<char*>(bytes), int(n)));
    }
    m_session = 0;
}
void PlcProtocol::sendV2(uint8_t cmd, const QByteArray& data)
{
    if (data.size() > TZ_PAYLOAD) {
        fail("Protocol payload exceeds limit");
        return;
    }
    TzMessage q{};
    q.command = cmd;
    q.session = m_session;
    q.sequence = ++m_sequence;
    q.length = uint16_t(data.size());
    memcpy(q.data, data.constData(), size_t(data.size()));
    uint8_t b[TZ_ENCODED_MAX];
    const auto n = tz_encode(&q, b);
    m_wireCommand = cmd;
    m_wireRequest = QByteArray(reinterpret_cast<char*>(b), int(n));
    m_retries = 0;
    // A retry uses the same transaction and the runtime replays its cached response.
    armTimeout(cmd == TZ_DOWNLOAD_COMMIT ? 3500 : 1800);
    if (!m_transport->write(m_wireRequest)) fail("Transport write failed");
}
void PlcProtocol::receiveV2(const TzMessage& a)
{
    if (a.flags != TZ_REPLY || a.sequence != m_sequence || a.command != m_wireCommand ||
        m_wireRequest.isEmpty()) return;
    if (a.command != TZ_HELLO && a.session != m_session) return;
    m_timeoutTimer->stop();
    m_wireRequest.clear();
    if (a.status) {
        static const char* errors[] =
        {"OK", "Invalid request/value", "Unsupported command", "No program loaded", "Runtime is busy",
         "Session expired or owned by another connection", "Access denied", "Storage/I/O failure",
         "Invalid program image or CRC", "PLC execution fault", "Target capacity exceeded",
         "Transaction sequence mismatch", "Timeout"};
        m_rejection = QString("Runtime error %1: %2").arg(a.status).arg(
            a.status < 13 ? errors[a.status] : "Unknown error");
        if (a.command == TZ_HELLO || a.status == TZ_SESSION || a.status == TZ_SEQUENCE || a.status == TZ_DENIED) {
            m_session = 0;
            fail(m_rejection);
            return;
        }
        if (m_dlStep != DlStep::Idle) {
            const auto reason = m_rejection;
            closeSession();
            fail(reason);
            return;
        }
        onResponse(false, a.command, {});
        return;
    }
    if (a.command == TZ_HELLO) {
        if (a.length != 16 || !a.session || tz_u16(a.data + 1) != TZ_PAYLOAD || tz_u16(a.data + 13) < 4000) {
            fail("Incompatible Runtime v2 capabilities");
            return;
        }
        m_session = a.session;
        m_helloModes = a.data[0];
        m_helloImageLimit = tz_u32(a.data + 3);
        m_diCount=a.data[11];
        m_doCount=a.data[12];
        m_nativeFormat=a.data[15];
        m_snapshotCapacity = tz_u32(a.data + 7);
        if (m_snapshotCapacity < 2 || m_snapshotCapacity > 1024 * 1024) {
            fail("Invalid snapshot capacity");
            return;
        }
        sendV2(m_deferredCommand, m_deferredPayload);
        return;
    }
    const QByteArray data(reinterpret_cast<const char*>(a.data), a.length);
    // Legacy download state names are reused, but v2 always verifies framed command + transaction.
    onResponse(true, (m_dlStep != DlStep::Idle && a.command >= TZ_DOWNLOAD_BEGIN) ? 0 : a.command, data);
}

// ─────────────────────────────────────────────────────────────────────────────
// CRC-8/MAXIM (poly 0x31, init 0x00) — 与 runtime 保持一致
// ─────────────────────────────────────────────────────────────────────────────
uint8_t PlcProtocol::crc8(const QByteArray& data)
{
    uint8_t crc = 0;
    for (uint8_t b : data) {
        crc ^= b;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x80u) ? static_cast<uint8_t>((crc << 1u) ^ 0x31u)
                  : static_cast<uint8_t>(crc << 1u);
    }
    return crc;
}

// ─────────────────────────────────────────────────────────────────────────────
// 帧构建
// ─────────────────────────────────────────────────────────────────────────────
QByteArray PlcProtocol::buildFrame(uint8_t cmd, const QByteArray& payload)
{
    QByteArray frame;
    frame.reserve(4 + payload.size() + 1);
    frame.append(static_cast<char>(SOF));
    frame.append(static_cast<char>(cmd));
    auto len = static_cast<uint16_t>(payload.size());
    frame.append(static_cast<char>(len & 0xFFu));
    frame.append(static_cast<char>(len >> 8u));
    frame.append(payload);
    frame.append(static_cast<char>(crc8(payload)));
    return frame;
}

void PlcProtocol::sendFrame(uint8_t cmd, const QByteArray& payload)
{
    if (m_v2) {
        if (!m_session) {
            m_deferredCommand = cmd;
            m_deferredPayload = payload;
            sendV2(TZ_HELLO, m_token);
        }
        else sendV2(cmd, payload);
        return;
    }
    if (!m_transport->write(buildFrame(cmd, payload))) fail("Transport write failed");
}

void PlcProtocol::armTimeout(int ms)
{
    m_timeoutTimer->start(ms);
}

// ─────────────────────────────────────────────────────────────────────────────
// 公开接口
// ─────────────────────────────────────────────────────────────────────────────
bool PlcProtocol::validUcode(const QByteArray& data, quint8 di, quint8 dout)
{
    TzResource vm{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    return tz_resource_load(&vm, reinterpret_cast<const uint8_t*>(data.constData()),
                            size_t(data.size()), di, dout, state, sizeof state) == TZ_RES_OK;
}

void PlcProtocol::downloadBinary(const QByteArray& bin)
{
    if (m_dlStep != DlStep::Idle || m_pendingCommand >= 0) {
        emit downloadFailed("Protocol is busy");
        return;
    }

    if (bin.isEmpty() || bin.size() > 64 * 1024 * 1024) {
        fail("Invalid image size (maximum 64 MiB)");
        return;
    }
    m_binData = bin;
    m_flashBase = USER_FLASH_BASE;
    m_flashSize = USER_FLASH_SIZE;
    m_pageSize = FLASH_PAGE_SIZE;
    m_capFlags = 1;

    m_dlPage   = 0;
    m_dlTotal  = m_binData.size() / static_cast<int>(m_pageSize);
    m_aborting = false;
    m_dlStep   = DlStep::Ping;

    emit logMessage(QString("Starting download: %1 bytes → %2 pages")
                    .arg(bin.size()).arg(m_dlTotal));

    armTimeout(3000);
    sendFrame(CMD_PING);
}

void PlcProtocol::beginErase()
{
    const bool xcode = m_binData.size() >= 4 && qFromLittleEndian<quint32>(m_binData.constData()) == XCODE_WASM_MAGIC;
    const bool ucode = m_binData.startsWith(TZ_RESOURCE_MAGIC);
    const quint8 mode = ucode ? TZ_MODE_UCODE : xcode ? 2 : 1;
    if (ucode) {
        if (!m_v2 || !validUcode(m_binData)) {
            fail(tr("UCODE requires Runtime v2 and a valid .tzr file."));
            return;
        }
        if (!(m_helloModes & m_capFlags & TZ_MODE_UCODE)) {
            fail(tr("The PLC does not advertise UCODE support."));
            return;
        }
        const auto* header = reinterpret_cast<const quint8*>(m_binData.constData());
        if (header[12] > m_diCount || header[13] > m_doCount) {
            fail(tr("UCODE requires %1 DI and %2 DO. The PLC provides %3 DI and %4 DO.")
                 .arg(header[12]).arg(header[13]).arg(m_diCount).arg(m_doCount));
            return;
        }
        if (m_capFlags & TZ_CAP_UCODE_LIMITS) {
            m_dlStep = DlStep::UcodeLimits;
            sendFrame(TZ_UCODE_LIMITS);
            return;
        }
        if (quint8(m_binData[5]) >= 17) {
            checkUcodeFirmware({});
            return;
        }
        emit logMessage(tr("This PLC does not report UCODE limits. Instruction version and state size cannot be checked before download."));
        startV2Download(mode);
        return;
    }
    if (!(m_capFlags & mode)) {
        fail("Target does not support this image mode");
        return;
    }
    if (m_v2) {
        if(!xcode && !ucode && ((m_nativeFormat==1 && !m_binData.startsWith("\177ELF")) ||
                      (m_nativeFormat==2 && (m_binData.size()<24 || qFromLittleEndian<quint32>(m_binData.constData())!=USER_LOGIC_MAGIC || qFromLittleEndian<quint32>(m_binData.constData()+4)!=2)) ||
                      (m_nativeFormat!=1 && m_nativeFormat!=2))){fail("NCC image format does not match this runtime platform; no erase performed");return;}
        startV2Download(mode);
        return;
    }
    if (m_binData.startsWith("\177ELF")) {
        fail("Native host modules require Runtime v2");
        return;
    }
    const quint64 padded = (quint64(m_binData.size()) + m_pageSize - 1) / m_pageSize * m_pageSize;
    if (padded > m_flashSize || (!(m_capFlags & 4) && padded > 65535)) {
        fail(QString("Image exceeds target download capacity: %1 padded bytes / %2 bytes")
             .arg(padded).arg(m_flashSize));
        return;
    }
    m_binData.append(QByteArray(int(padded) - m_binData.size(), '\xff'));
    m_dlTotal = m_binData.size() / m_pageSize;
    m_dlStep = DlStep::Erase;
    emit logMessage(QString("Target partition: 0x%1, %2 bytes; erasing...").arg(m_flashBase, 8, 16, QChar('0')).arg(
                        m_flashSize));
    armTimeout(8000);
    sendFrame(CMD_ERASE);
}

void PlcProtocol::checkUcodeLimits(const QByteArray& data)
{
    const auto* limits = reinterpret_cast<const quint8*>(data.constData());
    if (data.size() != TZ_UCODE_LIMITS_SIZE || limits[0] != TZ_UCODE_LIMITS_SCHEMA ||
        !limits[1] || !limits[2] || limits[2] > limits[3] || !tz_u32(limits + 4) || !tz_u32(limits + 8)) {
        fail(tr("Invalid UCODE limits response from the PLC."));
        return;
    }
    const auto* header = reinterpret_cast<const quint8*>(m_binData.constData());
    const auto state = tz_u16(header + 16);
    const auto stateLimit = tz_u32(limits + 8);
    m_flashSize = qMin(m_flashSize, tz_u32(limits + 4));
    emit logMessage(tr("UCODE v%1 (PLC v%2–v%3), image %4/%5 B, state %6/%7 B")
                    .arg(header[5]).arg(limits[2]).arg(limits[3]).arg(m_binData.size())
                    .arg(m_flashSize).arg(state).arg(stateLimit));
    if (header[4] != limits[1] && !(header[4] == 2 && limits[1] == 1 && limits[3] >= 18)) {
        fail(tr("UCODE format %1 is incompatible with PLC format %2.").arg(header[4]).arg(limits[1]));
    } else if (header[5] == 17 && limits[3] < 17) {
        checkUcodeFirmware({});
    } else if (header[5] < limits[2] || header[5] > limits[3]) {
        fail(tr("UCODE requires instruction version %1. The PLC supports versions %2–%3.")
             .arg(header[5]).arg(limits[2]).arg(limits[3]));
    } else if (state > stateLimit) {
        fail(tr("UCODE state requires %1 B. The PLC allows %2 B.").arg(state).arg(stateLimit));
    } else if (header[5] >= 17) {
        m_dlStep = DlStep::UcodeFirmware;
        sendFrame(TZ_UCODE_FIRMWARE);
    } else {
        startV2Download(TZ_MODE_UCODE);
    }
}

bool PlcProtocol::checkUcodeFirmware(const QByteArray& data)
{
    TzResource vm{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    if (data.size() % 7 || tz_resource_load(&vm, reinterpret_cast<const uint8_t*>(m_binData.constData()),
            m_binData.size(), 8, 8, state, sizeof state) != TZ_RES_OK || !vm.firmware) {
        fail(tr("Invalid UCODE firmware block registry."));
        return false;
    }
    QStringList missing;
    for (unsigned i = 0; i < vm.firmware[0]; ++i) {
        const auto* d = vm.firmware + 1 + TZ_FW_DESCRIPTOR * i;
        int bindings = 0;
        bool compatible = false;
        for (int j = 0; j < data.size(); j += 7) {
            if (memcmp(data.constData() + j, d, 3)) continue; // ID and ABI version
            ++bindings;
            compatible = !memcmp(data.constData() + j, d, 7);
        }
        if (bindings == 1 && compatible) continue;
        for (size_t j = 0; j < vm.registry->count; ++j) {
            const auto& block = vm.registry->blocks[j];
            if (block.id == tz_u16(d) && block.version == d[2])
                missing << QString("%1 (0x%2) ABI v%3").arg(QString::fromLatin1(block.name))
                               .arg(block.id, 4, 16, QChar('0')).arg(block.version);
        }
    }
    missing.removeDuplicates();
    if (missing.isEmpty()) return true;
    fail(tr("Missing or incompatible firmware blocks: %1").arg(missing.join(", ")));
    return false;
}

void PlcProtocol::startV2Download(quint8 mode)
{
    if (quint64(m_binData.size()) > m_flashSize) {
        fail(tr("Image requires %1 B. The PLC allows %2 B.").arg(m_binData.size()).arg(m_flashSize));
        return;
    }
    QByteArray begin(9, 0);
    begin[0] = mode;
    qToLittleEndian<quint32>(m_binData.size(), begin.data() + 1);
    qToLittleEndian<quint32>(tz_crc(reinterpret_cast<const uint8_t*>(m_binData.constData()),
                                    m_binData.size()), begin.data() + 5);
    m_dlTotal = (m_binData.size() + 255) / 256;
    m_dlStep = DlStep::Erase;
    sendFrame(TZ_DOWNLOAD_BEGIN, begin);
}

void PlcProtocol::abort()
{
    closeSession();
    m_wireRequest.clear();
    m_aborting = true;
    m_pendingCommand = -1;
    m_commands.clear();
    m_timeoutTimer->stop();
    m_dlStep = DlStep::Idle;
    emit logMessage("Download aborted by user.");
}

void PlcProtocol::requestCommand(uint8_t cmd, const QByteArray& payload)
{
    if (m_dlStep != DlStep::Idle) {
        emit commandFailed(cmd, "Download in progress");
        return;
    }
    if (cmd == CMD_GET_STATUS || cmd == CMD_READ_IO) {
        if (m_pendingCommand == cmd) return;
        for (const auto& item:m_commands) if (item.first == cmd) return;
    }
    if (m_commands.size() >= 256) {
        emit commandFailed(cmd, "Command queue is full");
        return;
    }
    m_commands.enqueue({cmd, payload});
    sendNextCommand();
}
void PlcProtocol::sendNextCommand()
{
    if (m_pendingCommand >= 0 || m_commands.isEmpty()) return;
    const auto command = m_commands.dequeue();
    m_pendingCommand = command.first;
    armTimeout(2000);
    sendFrame(command.first, command.second);
}
void PlcProtocol::sendPing()
{
    requestCommand(CMD_PING);
}
void PlcProtocol::sendGetStatus()
{
    requestCommand(CMD_GET_STATUS);
}
void PlcProtocol::sendSetRun(bool run)
{
    requestCommand(CMD_SET_RUN, QByteArray(1, run ? 1 : 0));
}
void PlcProtocol::sendReadIo()
{
    requestCommand(CMD_READ_IO);
}

// ─────────────────────────────────────────────────────────────────────────────
// 响应帧解析状态机
// 接收到的字节流可能被拆分，逐字节处理
// ─────────────────────────────────────────────────────────────────────────────
void PlcProtocol::onDataReceived(const QByteArray& data)
{
    if (m_v2) {
        for (unsigned char byte:data) {
            TzMessage a{};
            if (tz_feed(&m_v2Parser, byte, uint32_t(m_clock.elapsed()), &a) == 1) receiveV2(a);
        }
        return;
    }
    for (char ch : data) {
        auto byte = static_cast<uint8_t>(ch);

        switch (m_parseState) {

        case ParseState::WaitFirst:
            if (byte == ACK) {
                onResponse(true, 0, {});
            }
            else if (byte == NAK) {
                onResponse(false, 0, {});
            }
            else if (byte == SOF) {
                m_frameData.clear();
                m_parseState = ParseState::FrameCmd;
            }
            // 其他字节忽略（噪声）
            break;

        case ParseState::FrameCmd:
            m_frameCmd   = byte;
            m_parseState = ParseState::FrameLenLo;
            break;

        case ParseState::FrameLenLo:
            m_frameLen   = byte;
            m_parseState = ParseState::FrameLenHi;
            break;

        case ParseState::FrameLenHi:
            m_frameLen |= static_cast<uint16_t>(static_cast<uint16_t>(byte) << 8u);
            m_frameIdx  = 0;
            m_frameData.clear();
            m_parseState = (m_frameLen > 0) ? ParseState::FrameData
                           : ParseState::FrameCrc;
            break;

        case ParseState::FrameData:
            m_frameData.append(static_cast<char>(byte));
            if (++m_frameIdx >= m_frameLen)
                m_parseState = ParseState::FrameCrc;
            break;

        case ParseState::FrameCrc: {
            m_parseState = ParseState::WaitFirst;
            if (byte == crc8(m_frameData)) {
                const auto payload = m_frameData;
                const auto command = m_frameCmd;
                onResponse(true, command, payload);
            }
            else
                emit logMessage("[WARN] CRC mismatch in response frame");
            break;
        }
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 响应处理 — 驱动下载状态机
// ─────────────────────────────────────────────────────────────────────────────
void PlcProtocol::onResponse(bool isAck, uint8_t cmd, const QByteArray& data)
{
    // Unrelated frames must not acknowledge a pending destructive command.
    if (m_dlStep != DlStep::Idle && cmd != 0 &&
        !((m_dlStep == DlStep::Ping && cmd == CMD_PING) ||
          (m_dlStep == DlStep::Capabilities && cmd == CMD_CAPABILITIES) ||
          (m_dlStep == DlStep::UcodeLimits && cmd == TZ_UCODE_LIMITS) ||
          (m_dlStep == DlStep::UcodeFirmware && cmd == TZ_UCODE_FIRMWARE))) return;
    if (m_dlStep == DlStep::Idle) {
        if (m_pendingCommand < 0) return;
        const int pending = m_pendingCommand;
        const bool ackOnly = pending == CMD_SET_RUN || (pending >= 0x22 && pending <= 0x27 && pending != 0x26);
        if (isAck && cmd != pending && !(cmd == 0 && ackOnly)) return;
        m_timeoutTimer->stop();
        m_pendingCommand = -1;
        if (!isAck) {
            emit commandFailed(uint8_t(pending), m_v2 ? m_rejection : QString("Command rejected by target"));
            sendNextCommand();
            return;
        }
        emit commandResponse(uint8_t(pending), data);
    }
    if (m_dlStep != DlStep::Idle) m_timeoutTimer->stop();
    if (m_dlStep == DlStep::Capabilities) {
        if (!isAck) {
            beginErase();
            return;
        }                                     // old firmware: unknown command -> NAK
        if (cmd != CMD_CAPABILITIES || data.size() != 16 || data.left(4) != "TZCP" || quint8(data[4]) != 1) {
            fail("Invalid target capabilities response");
            return;
        }
        m_capFlags = quint8(data[5]);
        m_pageSize = qFromLittleEndian<quint16>(data.constData() + 6);
        m_flashBase = qFromLittleEndian<quint32>(data.constData() + 8);
        m_flashSize = qFromLittleEndian<quint32>(data.constData() + 12);
        if (!m_pageSize || m_pageSize > 4096 || (m_pageSize & (m_pageSize - 1)) ||
            !m_flashSize || m_flashSize > 64 * 1024 * 1024 || m_flashSize % m_pageSize ||
            m_flashBase % m_pageSize || quint64(m_flashBase) + m_flashSize > 0x100000000ULL) {
            fail("Invalid target partition/page geometry");
            return;
        }
        if (m_v2) m_flashSize = qMin(m_flashSize, m_helloImageLimit);
        beginErase();
        return;
    }
    if (m_dlStep == DlStep::UcodeLimits) {
        checkUcodeLimits(data);
        return;
    }
    if (m_dlStep == DlStep::UcodeFirmware) {
        if (checkUcodeFirmware(data)) startV2Download(TZ_MODE_UCODE);
        return;
    }

    // ── 非下载状态：处理运行时控制命令的响应 ──────────────────
    if (m_dlStep == DlStep::Idle) {
        if (cmd == CMD_GET_STATUS && isAck && data.size() >= 5) {
            bool running = static_cast<uint8_t>(data[0]) == 1;
            uint32_t t = static_cast<uint8_t>(data[1])
                         | (static_cast<uint32_t>(static_cast<uint8_t>(data[2])) << 8u)
                         | (static_cast<uint32_t>(static_cast<uint8_t>(data[3])) << 16u)
                         | (static_cast<uint32_t>(static_cast<uint8_t>(data[4])) << 24u);
            emit statusResponse(running, t);
        }
        else if (cmd == CMD_PING && isAck) {
            emit pingResponse(QString::fromLatin1(data));
        }
        else if (cmd == CMD_READ_IO && isAck && data.size() >= 2) {
            emit ioResponse(static_cast<uint8_t>(data[0]),
                            static_cast<uint8_t>(data[1]));
        }
        sendNextCommand();
        return;
    }

    // ── 下载状态机 ───────────────────────────────────────────
    if (!isAck) {
        fail("NAK received from device");
        return;
    }
    if (m_aborting) {
        fail("Aborted");
        return;
    }

    switch (m_dlStep) {

    case DlStep::Ping: {
        QString ver = (cmd == CMD_PING && !data.isEmpty())
                      ? QString::fromLatin1(data)
                      : "PLC";
        emit logMessage(QString("Connected: %1").arg(ver));
        emit pingResponse(ver);

        m_dlStep = DlStep::Capabilities;
        armTimeout(2000);
        sendFrame(CMD_CAPABILITIES);
        break;
    }

    case DlStep::Erase:
        emit logMessage("Erase OK.");
        m_dlStep = DlStep::Write;
        m_dlPage = 0;
        startNextPage();
        break;

    case DlStep::Write: {
        emit downloadProgress(m_dlPage + 1, m_dlTotal);
        m_dlPage++;

        if (m_dlPage >= m_dlTotal) {
            // 全部页写完，发校验命令
            m_dlStep = DlStep::Verify;

            if (m_v2) {
                sendFrame(TZ_DOWNLOAD_COMMIT);
                break;
            }
            const bool wide = m_capFlags & 4;
            QByteArray vp(wide ? 9 : 7, '\0');
            uint32_t addr = m_flashBase;
            uint32_t len  = static_cast<uint32_t>(m_binData.size());
            vp[0] = static_cast<char>(addr & 0xFFu);
            vp[1] = static_cast<char>((addr >> 8u) & 0xFFu);
            vp[2] = static_cast<char>((addr >> 16u) & 0xFFu);
            vp[3] = static_cast<char>((addr >> 24u) & 0xFFu);
            vp[4] = static_cast<char>(len & 0xFFu);
            vp[5] = static_cast<char>((len >> 8u) & 0xFFu);
            if (wide) {
                vp[6] = char(len >> 16);
                vp[7] = char(len >> 24);
            }
            vp[wide ? 8 : 6] = static_cast<char>(crc8(m_binData));

            emit logMessage("Verifying...");
            armTimeout(4000);
            sendFrame(wide ? CMD_VERIFY32 : CMD_VERIFY, vp);
        }
        else{
            startNextPage();
        }
        break;
    }

    case DlStep::Verify:
        if (m_v2) {
            m_dlStep = DlStep::Idle;
            emit logMessage("Program verified and installed; runtime is stopped.");
            emit downloadComplete();
            return;
        }
        emit logMessage("Verify OK. Resetting PLC...");
        m_dlStep = DlStep::Reset;
        armTimeout(2000);
        sendFrame(CMD_RESET);
        break;

    case DlStep::Reset:
        m_dlStep = DlStep::Idle;
        emit logMessage("Download complete! PLC restarted.");
        emit downloadComplete();
        break;

    default:
        break;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 写入下一页
// ─────────────────────────────────────────────────────────────────────────────
void PlcProtocol::startNextPage()
{
    if (m_aborting) {
        fail("Aborted");
        return;
    }

    if (m_v2) {
        QByteArray p(4, 0);
        qToLittleEndian<quint32>(m_dlPage * 256, p.data());
        p += m_binData.mid(m_dlPage * 256, 256);
        sendFrame(TZ_DOWNLOAD_WRITE, p);
        return;
    }
    uint32_t addr = m_flashBase + static_cast<uint32_t>(m_dlPage) * m_pageSize;
    QByteArray page = m_binData.mid(m_dlPage * static_cast<int>(m_pageSize),
                                    static_cast<int>(m_pageSize));

    // 构造载荷：[addr:4LE][data:256]
    QByteArray payload(4 + static_cast<int>(m_pageSize), '\0');
    payload[0] = static_cast<char>(addr & 0xFFu);
    payload[1] = static_cast<char>((addr >> 8u)  & 0xFFu);
    payload[2] = static_cast<char>((addr >> 16u) & 0xFFu);
    payload[3] = static_cast<char>((addr >> 24u) & 0xFFu);
    payload.replace(4, static_cast<int>(m_pageSize), page);

    emit logMessage(QString("  Page %1/%2 → 0x%3")
                    .arg(m_dlPage + 1).arg(m_dlTotal)
                    .arg(addr, 8, 16, QChar('0')));

    armTimeout(3000);
    sendFrame(CMD_WRITE_PAGE, payload);
}

void PlcProtocol::onTimeout()
{
    if (m_v2) {
        if (!m_wireRequest.isEmpty() && m_retries++ == 0) {
            armTimeout(1800);
            if (!m_transport->write(m_wireRequest)) fail("Transport retry failed");
            return;
        }
        m_wireRequest.clear();
        m_session = 0;
        fail("Runtime v2 response timed out; reconnect required");
        return;
    }
    if (m_pendingCommand >= 0) {
        const auto cmd = m_pendingCommand;
        m_pendingCommand = -1;
        m_commands.clear();
        emit commandFailed(uint8_t(cmd), "Target response timed out");
        return;
    }
    if (m_dlStep == DlStep::Capabilities) {
        beginErase();
        return;
    }
    fail(QString("Timeout waiting for response (step %1)")
         .arg(static_cast<int>(m_dlStep)));
}

void PlcProtocol::fail(const QString& reason)
{
    if (m_pendingCommand >= 0) {
        const auto cmd = m_pendingCommand;
        m_pendingCommand = -1;
        m_commands.clear();
        m_timeoutTimer->stop();
        emit commandFailed(uint8_t(cmd), reason);
        return;
    }
    m_dlStep = DlStep::Idle;
    m_timeoutTimer->stop();
    emit logMessage(QString("[ERROR] %1").arg(reason));
    emit downloadFailed(reason);
}
