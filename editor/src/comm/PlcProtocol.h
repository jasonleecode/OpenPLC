#pragma once
#include <QObject>
#include <QByteArray>
#include <QString>
#include <QQueue>
#include <cstdint>
#include <QElapsedTimer>
#include "../../../runtime/include/tizi_wire.h"

class IPlcTransport;
class QTimer;

// Runtime v2 uses the shared escaped/CRC32 codec, sessions and transaction IDs.
// Production connections call enableV2(); legacy frames remain only for explicit
// ?protocol=legacy connections and regression coverage of older firmware.
class PlcProtocol : public QObject {
    Q_OBJECT
public:
    // 与 runtime/shared_interface.h 保持一致
    static constexpr uint32_t USER_FLASH_BASE = 0x00004000u;
    static constexpr uint32_t USER_FLASH_SIZE = 16u * 1024u;
    static constexpr uint32_t FLASH_PAGE_SIZE = 256u;
    static constexpr uint32_t USER_LOGIC_MAGIC = 0xDEADBEEFu;
    static constexpr uint32_t XCODE_WASM_MAGIC = 0x57415300u;

    // 命令码
    static constexpr uint8_t CMD_PING        = 0x01;
    static constexpr uint8_t CMD_ERASE       = 0x02;
    static constexpr uint8_t CMD_WRITE_PAGE  = 0x03;
    static constexpr uint8_t CMD_VERIFY      = 0x04;
    static constexpr uint8_t CMD_RESET       = 0x05;
    static constexpr uint8_t CMD_VERIFY32    = 0x06;
    static constexpr uint8_t CMD_CAPABILITIES = 0x13;
    static constexpr uint8_t CMD_GET_STATUS  = 0x10;
    static constexpr uint8_t CMD_SET_RUN     = 0x11;
    static constexpr uint8_t CMD_READ_IO     = 0x12;

    explicit PlcProtocol(IPlcTransport* transport, QObject* parent = nullptr);

    ~PlcProtocol() override;
    void enableV2(const QByteArray& token = {})
    {
        m_v2 = true;
        m_token = token;
    }
    bool isV2() const
    {
        return m_v2;
    }
    uint32_t snapshotCapacity() const
    {
        return m_snapshotCapacity;
    }
    void closeSession();

    // ── 高层操作 ──────────────────────────────────────────────
    // 下载二进制到 Flash B 区，自动完成 PING/ERASE/WRITE/VERIFY/RESET
    static bool validUcode(const QByteArray& data, quint8 di=8, quint8 dout=8);
    void downloadBinary(const QByteArray& bin);
    void abort();

    // ── 单独命令（下载之外的运行时控制）──────────────────────
    void requestCommand(uint8_t cmd, const QByteArray& payload = {});
    void sendPing();
    void sendGetStatus();
    void sendSetRun(bool run);
    void sendReadIo();

signals:
    void commandResponse(uint8_t cmd, const QByteArray& data);
    void commandFailed(uint8_t cmd, const QString& error);
    void pingResponse(const QString& version);
    void statusResponse(bool running, uint32_t scanTimeUs);
    void ioResponse(uint8_t diBits, uint8_t doBits);

    // 下载进度
    void downloadProgress(int page, int totalPages);
    void downloadComplete();
    void downloadFailed(const QString& reason);

    // 日志（供 DownloadDialog 显示）
    void logMessage(const QString& msg);

private:
    bool m_v2 = false;
    uint8_t m_nativeFormat=0;
    uint8_t m_helloModes = 0;
    uint32_t m_helloImageLimit = 0;
    uint8_t m_diCount=0, m_doCount=0;
    QByteArray m_token, m_wireRequest, m_deferredPayload;
    uint8_t m_wireCommand = 0, m_deferredCommand = 0;
    uint32_t m_session = 0, m_sequence = 0, m_snapshotCapacity = 0;
    int m_retries = 0;
    TzParser m_v2Parser{};
    QElapsedTimer m_clock;
    void receiveV2(const TzMessage& message);
    void sendV2(uint8_t cmd, const QByteArray& data);
    QString m_rejection;
    // ── 响应帧解析状态机 ──────────────────────────────────────
    enum class ParseState {
        WaitFirst,   // 等待 ACK / NAK / SOF
        FrameCmd,
        FrameLenLo,
        FrameLenHi,
        FrameData,
        FrameCrc,
    };

    // ── 下载流程步骤 ──────────────────────────────────────────
    enum class DlStep {
        Idle, Ping, Capabilities, UcodeLimits, UcodeFirmware, Erase, Write, Verify, Reset
    };

    QQueue<QPair<uint8_t, QByteArray> > m_commands;
    int m_pendingCommand = -1;
    void sendNextCommand();
    IPlcTransport* m_transport;
    QTimer*        m_timeoutTimer;

    // 解析状态
    ParseState m_parseState = ParseState::WaitFirst;
    uint8_t m_frameCmd   = 0;
    uint16_t m_frameLen   = 0;
    uint16_t m_frameIdx   = 0;
    QByteArray m_frameData;

    // 下载状态
    DlStep m_dlStep   = DlStep::Idle;
    QByteArray m_binData;
    int m_dlPage   = 0;
    int m_dlTotal  = 0;
    bool m_aborting = false;
    uint32_t m_flashBase = USER_FLASH_BASE;
    uint32_t m_flashSize = USER_FLASH_SIZE;
    uint32_t m_pageSize = FLASH_PAGE_SIZE;
    uint8_t m_capFlags = 1; // legacy firmware: NCC only, 16 KiB
    void beginErase();
    void checkUcodeLimits(const QByteArray& data);
    bool checkUcodeFirmware(const QByteArray& data);
    void startV2Download(quint8 mode);

    static constexpr uint8_t SOF = 0xAA;
    static constexpr uint8_t ACK = 0x06;
    static constexpr uint8_t NAK = 0x15;

    static uint8_t    crc8(const QByteArray& data);
    QByteArray        buildFrame(uint8_t cmd, const QByteArray& payload = {});
    void              sendFrame(uint8_t cmd, const QByteArray& payload = {});
    void              armTimeout(int ms);

    void onDataReceived(const QByteArray& data);
    void onResponse(bool isAck, uint8_t cmd, const QByteArray& data);
    void onTimeout();
    void startNextPage();
    void fail(const QString& reason);
};
