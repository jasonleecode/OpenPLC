#include <QtTest>
#include <QtEndian>
#include <QProcess>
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
class ProtocolTest : public QObject {
    Q_OBJECT
private slots:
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
