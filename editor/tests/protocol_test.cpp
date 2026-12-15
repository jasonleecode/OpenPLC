#include <QtTest>
#include "ucode_mux_scans.h"
#include <QtEndian>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QFile>
#include "../src/comm/DeviceDebugSession.h"
#include "../src/comm/PlcProtocol.h"
#include "../src/comm/IPlcTransport.h"
#include "../src/comm/TcpTransport.h"

static quint8 crc(const QByteArray& data) {
    quint8 c=0; for(auto b:data) {c^=quint8(b);for(int i=0;i<8;++i)c=c&128 ? (c<<1)^0x31 : c<<1;} return c;
}
static QByteArray frame(quint8 cmd,const QByteArray& data) {
    QByteArray b; b.append(char(0xaa)); b.append(char(cmd)); b.append(char(data.size())); b.append(char(data.size()>>8));b+=data;b.append(char(crc(data)));return b;
}
class Peer : public IPlcTransport {
public:
    int capacity=1024*1024, page=256, modes=7, legacy=0, erases=0, verifySize=0;
    bool malformed=false; QByteArray storage;
    bool open() override{return true;} void close() override{} bool isOpen()const override{return true;}
    QString displayName()const override{return "test";}
    bool write(const QByteArray& f) override {
        const auto cmd=quint8(f[1]); const auto data=f.mid(4,f.size()-5);
        QByteArray response(1,char(6));
        if(cmd==1) response=frame(1,"test peer");
        else if(cmd==0x13) {
            if(legacy==2) return true;
            if(legacy==1) response=QByteArray(1,char(0x15));
            else {QByteArray caps("TZCP");caps+=char(1);caps+=char(modes);caps+=QByteArray(10,0);
                qToLittleEndian<quint16>(page,caps.data()+6);qToLittleEndian<quint32>(0x4000,caps.data()+8);qToLittleEndian<quint32>(capacity,caps.data()+12);
                if(malformed) caps[4]=9; response=frame(cmd,caps);}
        } else if(cmd==2) {++erases;storage=QByteArray(capacity,char(0xff));}
        else if(cmd==3) {
            auto off=qFromLittleEndian<quint32>(data.constData())-0x4000;
            if(off+data.size()-4>quint64(storage.size())) return false;
            storage.replace(off,data.size()-4,data.mid(4));
        } else if(cmd==4 || cmd==6) {
            verifySize=cmd==6 ? qFromLittleEndian<quint32>(data.constData()+4) : qFromLittleEndian<quint16>(data.constData()+4);
            if(verifySize>storage.size() || crc(storage.left(verifySize))!=quint8(data.back())) response=QByteArray(1,char(0x15));
        }
        // Fragmented responses exercise the real parser, never synchronously recurse per page.
        QTimer::singleShot(0,this,[this,response]{emit dataReceived(response.left(2));emit dataReceived(response.mid(2));});
        return true;
    }
};

// A v2 peer with independently configurable storage, VM and I/O budgets.
// Record every transaction, including any premature DOWNLOAD_BEGIN.
class LimitsPeer : public IPlcTransport {
public:
    quint8 modes = TZ_MODE_UCODE, flags = TZ_MODE_UCODE | TZ_CAP_UCODE_LIMITS | 4;
    quint8 di = 1, dout = 1, status = TZ_OK;
    quint32 capacity = 4096;
    QByteArray firmware;
    QByteArray limits = QByteArray::fromHex("010101072a0000000a000000");
    QVector<int> commands;
    bool open() override { return true; }
    void close() override {}
    bool isOpen() const override { return true; }
    QString displayName() const override { return "UCODE test peer"; }
    bool write(const QByteArray& bytes) override {
        TzParser parser{};
        TzMessage req{}, reply{};
        for (unsigned char c : bytes) {
            if (tz_feed(&parser, c, 0, &req) != 1) continue;
            commands.append(req.command);
            reply.flags = TZ_REPLY;
            reply.command = req.command;
            reply.sequence = req.sequence;
            reply.session = 7;
            auto* data = reply.data;
            switch (req.command) {
            case TZ_CLOSE: return true;
            case TZ_HELLO:
                reply.length = 16;
                data[0] = modes;
                tz_p16(data + 1, TZ_PAYLOAD);
                tz_p32(data + 3, capacity);
                tz_p32(data + 7, 65536);
                data[11] = di;
                data[12] = dout;
                tz_p16(data + 13, 5000);
                data[15] = 1;
                break;
            case PlcProtocol::CMD_CAPABILITIES:
                reply.length = 16;
                memcpy(data, "TZCP", 4);
                data[4] = 1;
                data[5] = flags;
                tz_p16(data + 6, 256);
                tz_p32(data + 12, 4096);
                break;
            case TZ_UCODE_FIRMWARE:
                if (req.length) return false;
                reply.length = firmware.size();
                memcpy(data, firmware.constData(), reply.length);
                break;
            case TZ_UCODE_LIMITS:
                if (req.length) return false;
                reply.status = status;
                reply.length = status ? 0 : limits.size();
                memcpy(data, limits.constData(), reply.length);
                break;
            }
            quint8 encoded[TZ_ENCODED_MAX];
            const int n = tz_encode(&reply, encoded);
            const QByteArray response(reinterpret_cast<const char*>(encoded), n);
            QTimer::singleShot(0, this, [this, response] { emit dataReceived(response); });
            return true;
        }
        return false;
    }
};

class ProtocolTest : public QObject {
    Q_OBJECT
private slots:
    void ucodeFirmwarePreflight()
    {
        const auto image = QByteArray::fromHex(
            "545a525301110a0064000000010100000c0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001000000000000000001018001010201060001001e0014000000081001100808ffd9b76031");
        const auto catalog = QByteArray::fromHex("01800101020106");
        for (int mutation = -1; mutation <= 10; ++mutation) {
            LimitsPeer peer;
            peer.limits = QByteArray::fromHex("010101110010000000200000");
            peer.firmware = catalog;
            if (mutation == 10) peer.firmware += QByteArray::fromHex("01800101020107");
            else if (mutation == 9) peer.limits[3] = 16;
            else if (mutation == 8) peer.firmware.clear();
            else if (mutation == 7) peer.firmware += catalog;
            else if (mutation >= 0) peer.firmware[mutation] ^= 1;
            PlcProtocol protocol(&peer);
            protocol.enableV2();
            QSignalSpy completed(&protocol, &PlcProtocol::downloadComplete);
            QSignalSpy failed(&protocol, &PlcProtocol::downloadFailed);
            protocol.downloadBinary(image);
            QTRY_COMPARE(completed.size() + failed.size(), 1);
            QCOMPARE(peer.commands.count(TZ_UCODE_FIRMWARE), mutation == 9 ? 0 : 1);
            QCOMPARE(peer.commands.count(TZ_DOWNLOAD_BEGIN), mutation == -1 ? 1 : 0);
            if (mutation == -1) QCOMPARE(completed.size(), 1);
            else {
                QCOMPARE(failed.size(), 1);
                QVERIFY(failed.first().first().toString().contains("TZ_DI_FILTER (0x8001) ABI v1"));
            }
        }
    }

    void ucodePreflight_data()
    {
        QTest::addColumn<QString>("scenario");
        QTest::addColumn<QString>("error");
        auto row = [](const char* name, const char* error) {
            QTest::newRow(name) << QString(name) << QString(error);
        };
        row("exact limits", "");
        row("old v2", "");
        row("compact VM", "instruction version 7");
        row("newer VM", "versions 8");
        row("format", "format 2");
        row("image", "42 B");
        row("hello limit", "42 B");
        row("state", "10 B");
        row("DI", "1 DI");
        row("DO", "1 DO");
        row("missing mode", "support");
        row("schema", "Invalid UCODE");
        row("truncated", "Invalid UCODE");
        row("inverted range", "Invalid UCODE");
        row("zero RAM", "Invalid UCODE");
        row("query rejected", "Runtime error 2");
    }

    void ucodePreflight()
    {
        QFETCH(QString, scenario);
        QFETCH(QString, error);
        LimitsPeer peer;
        if (scenario == "old v2") peer.flags &= ~TZ_CAP_UCODE_LIMITS;
        if (scenario == "compact VM") peer.limits[3] = 6;
        if (scenario == "newer VM") peer.limits[2] = peer.limits[3] = 8;
        if (scenario == "format") peer.limits[1] = 2;
        if (scenario == "image") peer.limits[4] = 41;
        if (scenario == "hello limit") peer.capacity = 41;
        if (scenario == "state") peer.limits[8] = 9;
        if (scenario == "DI") peer.di = 0;
        if (scenario == "DO") peer.dout = 0;
        if (scenario == "missing mode") peer.modes = 1;
        if (scenario == "schema") peer.limits[0] = 2;
        if (scenario == "truncated") peer.limits.chop(1);
        if (scenario == "inverted range") peer.limits[2] = 8;
        if (scenario == "zero RAM") peer.limits[8] = 0;
        if (scenario == "query rejected") peer.status = TZ_UNSUPPORTED;
        PlcProtocol protocol(&peer);
        protocol.enableV2();
        QSignalSpy completed(&protocol, &PlcProtocol::downloadComplete);
        QSignalSpy failed(&protocol, &PlcProtocol::downloadFailed);
        QSignalSpy logs(&protocol, &PlcProtocol::logMessage);
        // LD I0, ST Q0, LD REAL:1, SQRT, ST F0, END (42 B, 10 B state).
        protocol.downloadBinary(QByteArray::fromHex(
            "545a525301070a002a000000010110000a000000000000000100080820a00000803f3d2120ff744d10b9"));
        QTRY_COMPARE(completed.size() + failed.size(), 1);
        QCOMPARE(peer.commands.count(TZ_DOWNLOAD_BEGIN), error.isEmpty() ? 1 : 0);
        QCOMPARE(peer.commands.count(TZ_DOWNLOAD_WRITE), error.isEmpty() ? 1 : 0);
        QCOMPARE(peer.commands.count(TZ_DOWNLOAD_COMMIT), error.isEmpty() ? 1 : 0);
        if (!error.isEmpty()) {
            QCOMPARE(failed.size(), 1);
            const auto message = failed.first().first().toString();
            QVERIFY2(message.contains(error), qPrintable(message));
        } else {
            QCOMPARE(completed.size(), 1);
            QStringList messages;
            for (const auto& entry : logs) messages << entry.first().toString();
            if (scenario == "old v2") {
                QVERIFY(!peer.commands.contains(TZ_UCODE_LIMITS));
                QVERIFY(messages.join(" ").contains("cannot be checked"));
            } else {
                QCOMPARE(peer.commands.count(TZ_UCODE_LIMITS), 1);
                QVERIFY(peer.commands.indexOf(TZ_UCODE_LIMITS) < peer.commands.indexOf(TZ_DOWNLOAD_BEGIN));
                QVERIFY(messages.join(" ").contains("42/42 B, state 10/10 B"));
            }
        }
    }

    void ucodeSession_data()
    {
        QTest::addColumn<QString>("fixture");
        QTest::newRow("firmware") << QString("filter");
        QTest::newRow("fault") << QString("fault");
        QTest::newRow("bistable ST") << QString("bistable_st");
        QTest::newRow("bistable LD") << QString("bistable_ld");
        QTest::newRow("ST loops") << QString("loops");
        QTest::newRow("IEC values") << QString("values");
        QTest::newRow("large snapshot") << QString("large");
        QTest::newRow("multi-language") << QString("plcc");
        QTest::newRow("traffic") << QString("traffic");
        QTest::newRow("tasks") << QString("ucode_tasks");
        QTest::newRow("integers ST") << QString("integers_st");
        QTest::newRow("integers LD") << QString("integers_ld");
        QTest::newRow("mod ST") << QString("mod_st");
        QTest::newRow("mod LD") << QString("mod_ld");
        QTest::newRow("shifts ST") << QString("shifts_st");
        QTest::newRow("shifts LD") << QString("shifts_ld");
        QTest::newRow("bits ST") << QString("bits_st");
        QTest::newRow("bits LD") << QString("bits_ld");
        QTest::newRow("math ST") << QString("math_st");
        QTest::newRow("math LD") << QString("math_ld");
        QTest::newRow("REAL ST") << QString("real_st");
        QTest::newRow("REAL LD") << QString("real_ld");
        QTest::newRow("functions ST") << QString("functions_st");
        QTest::newRow("functions LD") << QString("functions_ld");
        QTest::newRow("mux ST") << QString("mux_st");
        QTest::newRow("mux LD") << QString("mux_ld");
    }

    void ucodeSession()
    {
        QFETCH(QString, fixture);
        const auto binary = qEnvironmentVariable("TIZI_RUNTIME_BIN");
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (binary.isEmpty() || dir.isEmpty()) QSKIP("Requires Runtime and editor UCODE fixtures");
        const QString base = dir + "/" + fixture;
        QFile image(base + ".tzr"), map(base + ".map.json");
        QVERIFY(image.open(QIODevice::ReadOnly));
        QVERIFY(map.open(QIODevice::ReadOnly));
        UcodeDebug debug;
        const auto mapping = QJsonDocument::fromJson(map.readAll()).object();
        QVERIFY(debug.load(image.readAll(), mapping));
        QTemporaryDir store;
        QStringList muxInputs;
        for (const auto& scan : MuxTest::scans) muxInputs << QString::number(scan.inputs);
        muxInputs << "8";
        QProcess server;
        server.start(binary, {"--port", "0", "--store", store.path(),
                              "--image", image.fileName(), "--mode", "UCODE",
                              "--inputs", fixture == "filter" ? QString("1,1,1,0,0,0") : fixture.startsWith("mux_") ? muxInputs.join(",")
                                                                      : QString("0,0,1,1,0,0,3,3,0,2,0")});
        QVERIFY(server.waitForStarted());
        QVERIFY(server.waitForReadyRead(5000));
        const auto line = QString::fromUtf8(server.readAllStandardOutput());
        const auto address = QRegularExpression("127.0.0.1:(\\d+)").match(line);
        QVERIFY2(address.hasMatch(), qPrintable(line));
        QStringList errors;
        QMap<QString, QVariant> values;
        DeviceDebugSession session;
        connect(&session, &DeviceDebugSession::errorOccurred, this, [&](const QString& text) { errors << text; });
        connect(&session, &DeviceDebugSession::valuesChanged, this, [&](const auto& vars) {
            values.clear();
            for (const auto& v : vars) values[v.name.section('.', 1)] = v.value;
        });
        QVERIFY(session.connectTo("tcp://" + address.captured(), {}, debug));
        QTRY_VERIFY(session.symbolsAvailable());
        if (fixture == "filter") {
            for (int i = 0; i < 6; ++i) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), quint64(i+1));
                QCOMPARE(values.value("FILTERED").toBool(), i >= 2 && i < 5);
                QCOMPARE(values.value("DIRECT").toBool(), i < 3);
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture == "fault") {
            session.control("step");
            QTRY_COMPARE(session.snapshotTick(), 1u);
            session.control("step");
            QTRY_VERIFY(errors.join("\n").contains("UCODE PC="));
            QVERIFY(errors.join("\n").contains("project.st:"));
            QVERIFY(!session.symbolsAvailable());
            QVERIFY(values.isEmpty());
        } else if (fixture == "loops") {
            QVERIFY(session.supportsExecution() && session.supportsCondition());
            QSignalSpy position(&session, &DeviceDebugSession::executionPosition);
            session.setBreakpoints({0});
            QTRY_VERIFY(!position.isEmpty());
            QCOMPARE(position.last()[2].value<QList<int>>(), QList<int>{0});
            session.control("step");
            QTRY_COMPARE(position.last()[0].toInt(), int(TZ_HALT_BREAK));
            session.stepInstruction();
            QTRY_COMPARE(position.last()[0].toInt(), int(TZ_HALT_STEP));
            QVERIFY(position.last()[1].toInt() > 0);
            QCOMPARE(session.snapshotTick(), 0u);
            session.setBreakpoints({});
            QVERIFY(session.supportsFrames());
            int loopPc = -1;
            const auto spans = mapping["instructions"].toArray();
            for (const QJsonValue span : spans)
                if (span["line"].toInt() == spans.at(0)["line"].toInt() + 3) {
                    loopPc = span["start"].toInt();
                    break;
                }
            QVERIFY(loopPc > 0);
            session.setConditionalBreakpoints({loopPc}, "MAIN_INSTANCE.TOTAL", "==", 5);
            QTRY_COMPARE(position.last()[3].value<QList<int>>(), QList<int>{loopPc});
            session.control("step");
            QTRY_COMPARE(position.last()[1].toInt(), loopPc);
            QTRY_COMPARE(values.value("TOTAL").toInt(), 5);
            QCOMPARE(values.value("IDX").toInt(), 3);
            QCOMPARE(session.snapshotTick(), 0u);
            QVERIFY(session.showingFrame());
            session.setConditionalBreakpoints({}, {}, {}, {});
            session.setPauseCondition("MAIN_INSTANCE.TOTAL", "==", 10);
            for (quint64 tick = 1; tick <= 2; ++tick) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), tick);
                QTRY_COMPARE(position.last()[0].toInt(), tick == 1 ? int(TZ_HALT_CONDITION) : int(TZ_HALT_NONE));
                QCOMPARE(values.value("TOTAL").toInt(), 10);
                QCOMPARE(values.value("VALID").toBool(), tick == 2);
                if (tick == 1) session.setPauseCondition({}, {}, {});
            }
            session.control("step");
            QTRY_VERIFY(errors.join("\n").contains("Scan instruction budget exhausted"));
            QVERIFY(errors.join("\n").contains("project.st:"));
            QVERIFY(values.isEmpty());
            QVERIFY(!session.symbolsAvailable());
        } else if (fixture.startsWith("mux_")) {
            quint64 tick = 0;
            for (const auto& scan : MuxTest::scans) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                MuxTest::check(values, scan, fixture == "mux_ld");
            }
            QVERIFY(errors.isEmpty());
            if (fixture == "mux_st") {
                session.control("step");
                QTRY_VERIFY(errors.join("\n").contains("K=-1"));
                QVERIFY(errors.join("\n").contains("0..3"));
                QVERIFY(errors.join("\n").contains("project.st:"));
                QVERIFY(values.isEmpty());
            }
        } else if (fixture.startsWith("math_")) {
            for (quint64 tick = 1; tick <= 2; ++tick) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), tick);
                QCOMPARE(values.value("SAMPLEROOT").toFloat(), 0.5f);
                QCOMPARE(values.value("WAVE").toFloat(), 0.47942555f);
                QCOMPARE(values.value("GROWTH").toFloat(), 2.4284666f);
            }
            QVERIFY(errors.isEmpty());
            session.control("step");
            QTRY_VERIFY(errors.join("\n").contains("SQRT"));
            QVERIFY(errors.join("\n").contains("project.st:"));
            if (fixture == "math_ld") QVERIFY(errors.join("\n").contains("LD #11"));
            QVERIFY(values.isEmpty());
        } else if (fixture == "values") {
            const QStringList phases{"BUSY", "DONE", "IDLE"}, labels{"Run", "Done", "Idle"};
            for (int i = 0; i < 3; ++i) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), quint64(i+1));
                QCOMPARE(values.value("PHASE").toString(), phases[i]);
                QCOMPARE(values.value("LABELTEXT").toString(), labels[i]);
                QCOMPARE(values.value("STARTED").toString(), QString("2024-02-29 12:34:56.789"));
                QCOMPARE(values.value("TOTAL").toInt(), 12);
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture == "large") {
            for (int i = 1; i <= 3; ++i) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), quint64(i));
                QCOMPARE(values.value("N0").toInt(), i);
                QCOMPARE(values.value("N179").toInt(), i);
                QCOMPARE(values.value("BUFFER[-1]").toLongLong(), -4294967296LL - i);
                QCOMPARE(values.value("PEAK").toString(), QString("18446744073709551615"));
                QCOMPARE(values.value("MASK").toString(), QString("9223372036854775808"));
                QCOMPARE(values.value("PRECISE").toDouble(), 4294967296.5);
                QCOMPARE(values.value("RESULT").toFloat(), float(i));
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture == "plcc" || fixture == "traffic" || fixture == "ucode_tasks") {
            for (int i = 0; i < 7; ++i) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), quint64(i+1));
                if (fixture == "plcc") {
                    for (int n = 1; n <= 5; ++n)
                        QCOMPARE(values.value(QString("CNT%1").arg(n)).toInt(), i+1);
                    QCOMPARE(values.value("AVCNT").toFloat(), float(i+1));
                } else if (fixture == "traffic") {
                    QCOMPARE(values.value("ORANGELIGHT").toBool(), i >= 5);
                } else {
                    QCOMPARE(values.value("SUMVALUE").toInt(), 4*(i/2+1));
                    QCOMPARE(values.value("COUNTSLOW").toInt(), i/3+1);
                }
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture.startsWith("integers_")) {
            quint64 tick = 0;
            for (uint expected : {0xffffffffu, 0xffffffffu, 0xffffff00u, 0xffffff00u, 0xffffffffu}) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                QCOMPARE(values.value("SIGNEDVALUE").toInt(), -128);
                QCOMPARE(values.value("SMALLVALUE").toUInt(), 255u);
                QCOMPARE(values.value("WIDEVALUE").toLongLong(), 4294967295LL);
                QCOMPARE(values.value("RESULT").toLongLong(), qint64(expected));
                QCOMPARE(values.value("LOWPART").toUInt(), expected & 0xffffu);
                QCOMPARE(values.value("SIGNEDWIDE").toInt(), -128);
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture.startsWith("mod_")) {
            quint64 tick = 0;
            for (int expected : {-2, -2, 0, 0, -2}) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                QVERIFY(values.contains("REMAINDER"));
                QCOMPARE(values.value("REMAINDER").toInt(), expected);
                QCOMPARE(values.value("WIDERESULT").toInt(), 1);
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture.startsWith("shifts_")) {
            for (quint64 tick = 1; tick <= 2; ++tick) {
                session.control("step");
                QTRY_COMPARE(session.snapshotTick(), tick);
                QCOMPARE(values.value("LEFTBYTE").toUInt(), 2u);
                QCOMPARE(values.value("RIGHTWORD").toUInt(), 0x4000u);
                QCOMPARE(values.value("ROTATEDLEFT").toUInt(), 3u);
                QCOMPARE(values.value("ROTATEDRIGHT").toUInt(), 0x80000000u);
            }
            QVERIFY(errors.isEmpty());
            session.control("step");
            QTRY_VERIFY(errors.join("\n").contains("N=-1"));
            QVERIFY(errors.join("\n").contains("32-bit"));
            QVERIFY(errors.join("\n").contains("project.st:"));
            if (fixture == "shifts_ld") QVERIFY(errors.join("\n").contains("LD #14"));
            QVERIFY(values.isEmpty());
        } else if (fixture.startsWith("bits_")) {
            quint64 tick = 0;
            for (quint32 expected : {0x800000ffu, 0x800000ffu, 0xffu, 0xffu, 0x800000ffu}) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                QCOMPARE(values.value("MASKBYTE").toUInt(), 0xa5u);
                QCOMPARE(values.value("MASKWORD").toUInt(), 0xfaceu);
                QCOMPARE(values.value("FLAGS").toULongLong(), quint64(expected));
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture.startsWith("real_")) {
            quint64 tick = 0;
            for (int expected : {4, 4, 2, 2, 4}) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                QCOMPARE(values.value("RESULT").toInt(), expected);
                QCOMPARE(values.value("SCALED").toFloat(), expected == 4 ? 3.5f : 2.5f);
            }
            QVERIFY(errors.isEmpty());
        } else if (fixture.startsWith("functions_")) {
            quint64 tick = 0;
            for (int expected : {10, 10, 7, 7, 10}) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                QCOMPARE(values.value("RESULT").toInt(), expected);
            }
            QVERIFY(errors.isEmpty());
        } else {
            const QStringList ports{"SETWINS.Q1", "RESETWINS.Q1", "RISING.Q", "FALLING.Q"};
            const int expected[] = {8, 0, 7, 3, 11, 3, 5, 1, 9, 0, 0};
            quint64 tick = 0;
            for (int mask : expected) {
                session.control("step");
                ++tick;
                QTRY_COMPARE(session.snapshotTick(), tick);
                for (int bit = 0; bit < 4; ++bit) {
                    const QVariant value(bool(mask & (1 << bit)));
                    QCOMPARE(values.value(ports[bit]), value);
                    if (fixture == "bistable_ld")
                        QCOMPARE(values.value(QString("TIZI_DEBUG_%1").arg(20 + bit)), value);
                }
            }
            QVERIFY(errors.isEmpty());
        }
        session.control("reset");
        QTRY_VERIFY(session.symbolsAvailable());
        QTRY_COMPARE(session.snapshotTick(), 0u);
        session.control("step");
        QTRY_COMPARE(session.snapshotTick(), 1u);
        if (fixture.startsWith("mux_")) MuxTest::check(values, MuxTest::scans[0], fixture == "mux_ld");
        if (fixture.startsWith("bistable_")) QCOMPARE(values.value("FALLING.Q"), QVariant(true));
        if (fixture.startsWith("math_")) QCOMPARE(values.value("GROWTH").toFloat(), 2.4284666f);
        if (fixture.startsWith("real_")) QCOMPARE(values.value("SCALED").toFloat(), 3.5f);
        if (fixture.startsWith("functions_")) QCOMPARE(values.value("RESULT").toInt(), 10);
        session.disconnectDevice();
        server.terminate();
        QVERIFY(server.waitForFinished(3000));
    }
    void productionRuntime_data(){QTest::addColumn<QString>("mode");QTest::newRow("UCODE")<<QString("UCODE");QTest::newRow("NCC")<<QString("NCC");QTest::newRow("XCODE")<<QString("XCODE");}
    void productionRuntime(){
        QFETCH(QString,mode);
        const auto binary=qEnvironmentVariable("TIZI_RUNTIME_BIN"),image=qEnvironmentVariable(qPrintable("TIZI_RUNTIME_"+mode));
        if(binary.isEmpty() || image.isEmpty())QSKIP("Set TIZI_RUNTIME_BIN and TIZI_RUNTIME_UCODE/NCC/XCODE for real runtime integration");
        QTemporaryDir dir;QProcess server;server.start(binary,{"--port","0","--store",dir.path(),"--inputs",mode == "UCODE" ? "1,0,0,3,0" : "1"});
        QVERIFY(server.waitForStarted());QVERIFY(server.waitForReadyRead(5000));const auto line=QString::fromUtf8(server.readAllStandardOutput());
        auto match=QRegularExpression("127.0.0.1:(\\d+)").match(line);QVERIFY2(match.hasMatch(),qPrintable(line));const int port=match.captured(1).toInt();
        struct Stop {QProcess& p;~Stop(){p.terminate();if(!p.waitForFinished(3000)){p.kill();p.waitForFinished();}}} stop{server};
        TcpTransport transport;transport.setHost("127.0.0.1");transport.setPort(port);QVERIFY(transport.open());
        {
            PlcProtocol protocol(&transport);protocol.enableV2();QSignalSpy completed(&protocol,&PlcProtocol::downloadComplete),failed(&protocol,&PlcProtocol::downloadFailed);
            QSignalSpy logs(&protocol, &PlcProtocol::logMessage);
            QFile f(image);QVERIFY(f.open(QFile::ReadOnly));protocol.downloadBinary(f.readAll());
            QTRY_VERIFY_WITH_TIMEOUT(completed.count()+failed.count()>0,15000);
            QVERIFY2(failed.isEmpty(),failed.isEmpty()?"":qPrintable(failed.first().first().toString()));QCOMPARE(completed.count(),1);
            if (mode == "UCODE") {
                QStringList messages;
                for (const auto& entry : logs) messages << entry.first().toString();
                QVERIFY(messages.join(" ").contains("/65536 B, state "));
                QVERIFY(messages.join(" ").contains("/8192 B"));
                QFile installed(dir.filePath("program.bin"));
                QVERIFY(installed.open(QIODevice::ReadOnly));
                QVERIFY(f.seek(0));
                QCOMPARE(installed.readAll(), f.readAll());
                QSignalSpy replies(&protocol, &PlcProtocol::commandResponse);
                const int inputs[] = {1, 0, 0, 3, 0};
                const int expected[] = {1, 1, 3, 0, 0};
                for (int i = 0; i < 3; ++i) {
                    replies.clear();
                    protocol.requestCommand(0x25, QByteArray(1, 1));
                    QTRY_COMPARE(replies.size(), 1);
                    replies.clear();
                    protocol.requestCommand(0x12);
                    QTRY_COMPARE(replies.size(), 1);
                    QCOMPARE(replies.first().at(1).toByteArray(), QByteArray(1, char(inputs[i])) + char(expected[i]));
                }
                protocol.closeSession();
                transport.close();
                QTest::qWait(30);
                QFile mapFile(image.chopped(4) + ".map.json");
                QVERIFY(mapFile.open(QIODevice::ReadOnly));
                const auto mapping = QJsonDocument::fromJson(mapFile.readAll()).object();
                UcodeDebug debug;
                QVERIFY(f.seek(0));
                QVERIFY(debug.load(f.readAll(), mapping));
                const auto uri = QString("tcp://127.0.0.1:%1").arg(port);
                DeviceDebugSession session;
                QSignalSpy errors(&session, &DeviceDebugSession::errorOccurred);
                QMap<QString, QVariant> values;
                connect(&session, &DeviceDebugSession::valuesChanged, this, [&](const auto& vars) {
                    values.clear();
                    for (const auto& v : vars) values[v.name.section('.', 1)] = v.value;
                });
                // A different, valid resource must not supply symbols for this device.
                const QString other = QFileInfo(image).dir().filePath(image.endsWith("/ld.tzr") ? "st" : "ld");
                QFile otherImage(other + ".tzr"), otherMap(other + ".map.json");
                QVERIFY(otherImage.open(QIODevice::ReadOnly));
                QVERIFY(otherMap.open(QIODevice::ReadOnly));
                UcodeDebug wrongBuild;
                QVERIFY(wrongBuild.load(otherImage.readAll(), QJsonDocument::fromJson(otherMap.readAll()).object()));
                QSignalSpy states(&session, &DeviceDebugSession::runStateChanged);
                QVERIFY(session.connectTo(uri, {}, wrongBuild));
                QTRY_VERIFY(session.isConnected());
                QVERIFY(session.programMismatch());
                QTRY_VERIFY(states.size() >= 2);
                QVERIFY(values.isEmpty());
                session.control("start");
                QCOMPARE(errors.size(), 1);
                errors.clear();
                session.disconnectDevice();
                QTest::qWait(30);
                QVERIFY(session.connectTo(uri, {}, debug));
                QTRY_VERIFY(session.symbolsAvailable());
                QVERIFY(!session.readOnly());
                QTRY_COMPARE(session.snapshotTick(), 3u);
                QCOMPARE(session.snapshotTimeNs(), 30000000u);
                QCOMPARE(values.value("HOLD"), QVariant(true));
                session.control("reset");
                QTRY_COMPARE(session.snapshotTick(), 0u);
                QCOMPARE(values.value("HOLD"), QVariant(false));
                for (int tick = 1; tick <= 5; ++tick) {
                    session.control("step");
                    QTRY_COMPARE(session.snapshotTick(), quint64(tick));
                    QCOMPARE(session.snapshotTimeNs(), quint64(tick) * 10000000);
                    QCOMPARE(values.value("START"), QVariant(bool(inputs[tick - 1] & 1)));
                    QCOMPARE(values.value("STOP"), QVariant(bool(inputs[tick - 1] & 2)));
                    QCOMPARE(values.value("MOTOR"), QVariant(bool(expected[tick - 1] & 1)));
                    QCOMPARE(values.value("HOLD"), QVariant(tick <= 3));
                    QCOMPARE(values.value("DELAYED"), QVariant(tick == 3));
                    QCOMPARE(values.value("DELAY.Q"), QVariant(tick == 3));
                    QCOMPARE(values.value("DELAY.ET").toLongLong(), tick <= 3 ? (tick - 1) * 10000000 : 0);
                    QCOMPARE(values.value("DELAY.PT").toLongLong(), 20000000);
                    if (!mapping["probes"].toObject().isEmpty()) {
                        QCOMPARE(values.value("TIZI_DEBUG_3"), QVariant(tick > 1 && tick <= 4));
                        QCOMPARE(values.value("TIZI_DEBUG_9"), QVariant(tick == 3));
                    }
                }
                QVERIFY(errors.isEmpty());
                session.writeVariable("MAIN_INSTANCE.HOLD", true, false);
                QTRY_COMPARE(values.value("HOLD"), QVariant(true));
                session.writeVariable("MAIN_INSTANCE.HOLD", false, true);
                QTRY_COMPARE(values.value("HOLD"), QVariant(false));
                session.releaseVariable("MAIN_INSTANCE.HOLD");
                QTRY_COMPARE(values.value("HOLD"), QVariant(true));
                session.writeVariable("MAIN_INSTANCE.START", false, false);
                QCOMPARE(errors.size(), 1);
                session.disconnectDevice();
                QVERIFY(values.isEmpty());
                return;
            }
            QByteArray wrong(32,0);qToLittleEndian<quint32>(0xdeadbeef,wrong.data());qToLittleEndian<quint32>(2,wrong.data()+4);
            protocol.downloadBinary(wrong);QTRY_COMPARE(failed.count(),1);QVERIFY(failed.first().first().toString().contains("no erase performed"));

        }
        transport.close();QTest::qWait(30);
        DeviceDebugSession session;QStringList errors;QVector<SimDebugValue> values;QString state;
        connect(&session,&DeviceDebugSession::errorOccurred,this,[&](const QString&e){errors<<e;});
        connect(&session,&DeviceDebugSession::valuesChanged,this,[&](const auto&v){values=v;});
        connect(&session,&DeviceDebugSession::runStateChanged,this,[&](const auto&s){state=s;});
        QVERIFY(session.connectTo(QString("tcp://127.0.0.1:%1").arg(port)));QTRY_VERIFY_WITH_TIMEOUT(session.isConnected(),5000);QTRY_VERIFY(values.size()>=4);QVERIFY(session.coherentSnapshots());
        QString name;for(const auto&v:values)if(v.name.endsWith(".COUNT"))name=v.name;QVERIFY(!name.isEmpty());session.watchVariable(name);
        auto value=[&](){for(const auto&v:values)if(v.name==name)return v.value.toInt();return -1;};
        session.control("step");QTRY_COMPARE(value(),1);QTRY_COMPARE(state,QString("Paused"));QVERIFY(session.snapshotTick()>0);
        session.writeVariable(name,42,true);QTRY_COMPARE(value(),42);session.control("start");QTRY_COMPARE(state,QString("Running"));QTest::qWait(300);QCOMPARE(value(),42);
        session.control("pause");QTRY_COMPARE(state,QString("Paused"));session.releaseVariable(name);session.control("step");QTRY_COMPARE(value(),43);
        session.control("reset");QTRY_COMPARE(value(),0);session.setPauseCondition(name,">=",3);session.control("start");QTRY_COMPARE(value(),3);QTRY_COMPARE(state,QString("Paused"));
        QVERIFY2(errors.isEmpty(),qPrintable(errors.join("; ")));session.disconnectDevice();
        QVERIFY(session.connectTo(QString("tcp://127.0.0.1:%1").arg(port)));QTRY_VERIFY(session.isConnected());session.disconnectDevice();
    }
    void deviceDebug() {
        QTcpServer server;QVERIFY2(server.listen(QHostAddress::LocalHost),qPrintable(server.errorString()));
        bool drop=false,legacy=false,running=false,forced=false;QByteArray value(4,0),buildId(32,'B');
        connect(&server,&QTcpServer::newConnection,this,[&]{
            auto* socket=server.nextPendingConnection();auto pending=QSharedPointer<QByteArray>::create();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket,pending]{
                *pending+=socket->readAll();
                while(pending->size()>=5) {
                    const int n=quint8((*pending)[2])+(quint8((*pending)[3])<<8);if(pending->size()<n+5)return;
                    const int cmd=quint8((*pending)[1]);const auto data=pending->mid(4,n);pending->remove(0,n+5);if(drop)continue;
                    QByteArray response(1,char(6));
                    if(cmd==1)response=frame(1,"debug target");
                    else if(cmd==0x20){QByteArray info(4,0);info[0]=1;info[1]=11;info[2]=1;info+=buildId;response=legacy?QByteArray(1,char(21)):frame(cmd,info);}
                    else if(cmd==0x26){QByteArray symbol(3,0);symbol[0]=2;symbol[1]=4;symbol+="main.FB.RESET";response=frame(cmd,symbol);}
                    else if(cmd==0x10){QByteArray status(5,0);status[0]=running;response=frame(cmd,status);}
                    else if(cmd==0x12)response=frame(cmd,QByteArray(2,0));
                    else if(cmd==0x21)response=frame(cmd,QByteArray(1,char(forced))+value);
                    else if(cmd==0x22 || cmd==0x23){if(data.size()!=6)response=QByteArray(1,char(21));else{value=data.mid(2);forced=cmd==0x23;}}
                    else if(cmd==0x24)forced=false;
                    else if(cmd==0x11)running=data[0]!=0;
                    else if(cmd==0x25){if(data[0]==0){value.fill(0);forced=false;}else if(!forced)qToLittleEndian<quint32>(qFromLittleEndian<quint32>(value.constData())+1,value.data());}
                    socket->write(response.left(2));socket->write(response.mid(2));
                }
            });
        });
        DeviceDebugSession session;QVector<SimDebugValue> values;QString state;
        connect(&session,&DeviceDebugSession::valuesChanged,this,[&](const auto& v){values=v;});
        connect(&session,&DeviceDebugSession::runStateChanged,this,[&](const auto& s){state=s;});
        QSignalSpy errors(&session,&DeviceDebugSession::errorOccurred);
        const auto uri=QString("tcp://127.0.0.1:%1?protocol=legacy").arg(server.serverPort());
        QVERIFY(session.connectTo(uri,buildId));QTRY_VERIFY(session.isConnected());QTRY_COMPARE(values.size(),1);
        QCOMPARE(values[0].name,QString("main.FB.RESET"));
        session.writeVariable("main.FB.RESET",17,true);QTRY_VERIFY(forced);QTRY_VERIFY(values[0].forced);QCOMPARE(values[0].value.toInt(),17);
        session.control("step");QTest::qWait(100);QCOMPARE(qFromLittleEndian<quint32>(value.constData()),quint32(17));
        session.releaseVariable("main.FB.RESET");session.control("step");QTRY_COMPARE(values[0].value.toInt(),18);
        session.control("start");QTRY_COMPARE(state,QString("Running"));session.control("stop");QTRY_COMPARE(state,QString("Stopped"));
        session.control("reset");QTRY_COMPARE(values[0].value.toInt(),0);
        session.control("coldStart");QTRY_COMPARE(state,QString("Running"));session.control("stop");QTRY_COMPARE(state,QString("Stopped"));
        QVERIFY(errors.isEmpty());drop=true;QTRY_VERIFY_WITH_TIMEOUT(!session.isConnected(),3500);QTRY_VERIFY(values.isEmpty());
        drop=false;errors.clear();QVERIFY(session.connectTo(uri,QByteArray(32,'X')));QTRY_VERIFY(!errors.isEmpty());QVERIFY(!session.isConnected());
        session.disconnectDevice();legacy=true;QVERIFY(session.connectTo(uri,buildId));QTRY_VERIFY(session.isConnected());QVERIFY(!session.symbolsAvailable());
        session.control("step");QTRY_VERIFY(errors.last()[0].toString().contains("does not support"));
        session.disconnectDevice();
    }
    void download_data() {
        QTest::addColumn<int>("size");QTest::addColumn<int>("capacity");QTest::addColumn<int>("modes");QTest::addColumn<int>("legacy");QTest::addColumn<bool>("malformed");QTest::addColumn<bool>("success");
        QTest::newRow("large wasm")<<100001<<1048576<<7<<0<<false<<true;
        QTest::newRow("ncc-only target")<<1024<<16384<<1<<0<<false<<false;
        QTest::newRow("target capacity")<<20000<<16384<<7<<0<<false<<false;
        QTest::newRow("legacy small")<<1024<<16384<<3<<1<<false<<true;
        QTest::newRow("legacy large")<<70000<<16384<<3<<1<<false<<false;
        QTest::newRow("legacy silent")<<1024<<16384<<3<<2<<false<<true;
        QTest::newRow("bad capabilities")<<1024<<16384<<7<<0<<true<<false;
        QTest::newRow("no verify32")<<70000<<1048576<<3<<0<<false<<false;
    }
    void download() {
        QFETCH(int,size);QFETCH(int,capacity);QFETCH(int,modes);QFETCH(int,legacy);QFETCH(bool,malformed);QFETCH(bool,success);
        Peer peer;peer.capacity=capacity;peer.modes=modes;peer.legacy=legacy;peer.malformed=malformed;
        PlcProtocol protocol(&peer);QSignalSpy done(&protocol,&PlcProtocol::downloadComplete),fail(&protocol,&PlcProtocol::downloadFailed);
        QByteArray bin(size,'x');qToLittleEndian<quint32>(legacy ? PlcProtocol::USER_LOGIC_MAGIC : PlcProtocol::XCODE_WASM_MAGIC,bin.data());
        protocol.downloadBinary(bin);QTRY_VERIFY_WITH_TIMEOUT(done.count()+fail.count()==1,10000);
        QCOMPARE(done.count(),success ? 1 : 0); QCOMPARE(peer.erases,success ? 1 : 0);
        if(success) {QCOMPARE(peer.storage.left(bin.size()),bin);QCOMPARE(peer.verifySize,(size+255)/256*256);}
    }
    void rejectedBeforeErase() {
        for(int page : {0,3,8192}) {
            Peer peer;peer.page=page;PlcProtocol protocol(&peer);QSignalSpy fail(&protocol,&PlcProtocol::downloadFailed);
            protocol.downloadBinary(QByteArray(512,'x'));QTRY_COMPARE(fail.count(),1);QCOMPARE(peer.erases,0);
        }
        Peer peer;peer.legacy=1;PlcProtocol protocol(&peer);QSignalSpy fail(&protocol,&PlcProtocol::downloadFailed);
        QByteArray wasm(512,'x');qToLittleEndian<quint32>(PlcProtocol::XCODE_WASM_MAGIC,wasm.data());
        protocol.downloadBinary(wasm);QTRY_COMPARE(fail.count(),1);QCOMPARE(peer.erases,0);
        protocol.downloadBinary({});QCOMPARE(fail.count(),2);QCOMPARE(peer.erases,0);
    }
    void tcp() {
        if(!qEnvironmentVariableIsSet("TIZI_TCP_TEST")) QSKIP("TCP integration runs in verify_tcp_runtime_server.sh");
        QProcess server; server.start("python3",{QString(TIZI_TEST_SOURCE_DIR)+"/tests/tools/tizi_tcp_runtime_server.py","--port","0","--flash-size","1048576"});
        QVERIFY(server.waitForStarted());QVERIFY(server.waitForReadyRead());
        const auto line=server.readAllStandardOutput().trimmed(); const int port=line.mid(line.lastIndexOf(':')+1).toInt();QVERIFY(port>0);
        TcpTransport transport;transport.setHost("127.0.0.1");transport.setPort(port);QVERIFY(transport.open());
        PlcProtocol protocol(&transport);QSignalSpy done(&protocol,&PlcProtocol::downloadComplete),fail(&protocol,&PlcProtocol::downloadFailed);
        QByteArray bin(100001,'z');qToLittleEndian<quint32>(PlcProtocol::XCODE_WASM_MAGIC,bin.data());
        protocol.downloadBinary(bin);QTRY_VERIFY_WITH_TIMEOUT(done.count()+fail.count()==1,30000);
        server.terminate();server.waitForFinished();QCOMPARE(fail.count(),0);QCOMPARE(done.count(),1);
    }
};
QTEST_GUILESS_MAIN(ProtocolTest)
#include "protocol_test.moc"
