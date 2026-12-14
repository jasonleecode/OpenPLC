#include <QtTest>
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
class ProtocolTest : public QObject {
    Q_OBJECT
private slots:
    void productionRuntime_data(){QTest::addColumn<QString>("mode");QTest::newRow("UCODE")<<QString("UCODE");QTest::newRow("NCC")<<QString("NCC");QTest::newRow("XCODE")<<QString("XCODE");}
    void productionRuntime(){
        QFETCH(QString,mode);
        const auto binary=qEnvironmentVariable("TIZI_RUNTIME_BIN"),image=qEnvironmentVariable(qPrintable("TIZI_RUNTIME_"+mode));
        if(binary.isEmpty() || image.isEmpty())QSKIP("Set TIZI_RUNTIME_BIN and TIZI_RUNTIME_UCODE/NCC/XCODE for real runtime integration");
        QTemporaryDir dir;QProcess server;server.start(binary,{"--port","0","--store",dir.path(),"--inputs","1"});
        QVERIFY(server.waitForStarted());QVERIFY(server.waitForReadyRead(5000));const auto line=QString::fromUtf8(server.readAllStandardOutput());
        auto match=QRegularExpression("127.0.0.1:(\\d+)").match(line);QVERIFY2(match.hasMatch(),qPrintable(line));const int port=match.captured(1).toInt();
        struct Stop {QProcess& p;~Stop(){p.terminate();if(!p.waitForFinished(3000)){p.kill();p.waitForFinished();}}} stop{server};
        TcpTransport transport;transport.setHost("127.0.0.1");transport.setPort(port);QVERIFY(transport.open());
        {
            PlcProtocol protocol(&transport);protocol.enableV2();QSignalSpy completed(&protocol,&PlcProtocol::downloadComplete),failed(&protocol,&PlcProtocol::downloadFailed);
            QFile f(image);QVERIFY(f.open(QFile::ReadOnly));protocol.downloadBinary(f.readAll());
            QTRY_VERIFY_WITH_TIMEOUT(completed.count()+failed.count()>0,15000);
            QVERIFY2(failed.isEmpty(),failed.isEmpty()?"":qPrintable(failed.first().first().toString()));QCOMPARE(completed.count(),1);
            if (mode == "UCODE") {
                QFile installed(dir.filePath("program.bin"));
                QVERIFY(installed.open(QIODevice::ReadOnly));
                QVERIFY(f.seek(0));
                QCOMPARE(installed.readAll(), f.readAll());
                QSignalSpy replies(&protocol, &PlcProtocol::commandResponse);
                for (int expected : {1, 1, 3}) {
                    replies.clear();
                    protocol.requestCommand(0x25, QByteArray(1, 1));
                    QTRY_COMPARE(replies.size(), 1);
                    replies.clear();
                    protocol.requestCommand(0x12);
                    QTRY_COMPARE(replies.size(), 1);
                    QCOMPARE(replies.first().at(1).toByteArray(), QByteArray(1, 1) + char(expected));
                }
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
