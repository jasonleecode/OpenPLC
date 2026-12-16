#ifndef Q_MOC_RUN
extern "C" {
#include "../../runtime/include/tizi_resource.h"
}
#endif
#include <QCryptographicHash>
#include <QDataStream>
#include <QtTest>
#include "ucode_mux_scans.h"
#include <QTreeWidget>
#include <QTextBrowser>
#include <QMimeData>
#include <QTemporaryDir>
#include <QFile>
#include <QSaveFile>
#include <QMessageBox>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include "../src/app/UiLanguage.h"
#include <QAbstractButton>
#include <QFileDialog>
#include <QInputDialog>
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QLineEdit>
#include <QLabel>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QTableWidget>
#include <QListWidget>
#include <QComboBox>
#include <QCheckBox>
#ifndef Q_MOC_RUN
#include "../src/core/compiler/GraphTypes.h"
#include "legacy/CodeGenerator.h"
#endif
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QProcess>
#include <QCloseEvent>
#include <QTimer>
#include <QSettings>
#include <QStandardPaths>
#include "../src/app/MainWindow.h"
#include "../src/app/PlcConnection.h"
#include "../src/core/models/ProjectEdits.h"
#include "../src/editor/scene/WireRouter.h"
#include "../src/app/LibraryPanel.h"
#include "../src/app/ProjectManager.h"
#include "../src/app/ProjectScheduleDialog.h"
#include "../src/app/TypeEditor.h"
#include "../src/sim/DebugTraceView.h"
#include "../src/app/DriverModes.h"
#include "../src/app/UcodeDiagnostics.h"
#include "../src/editor/scene/PlcOpenViewer.h"
#include "../src/editor/scene/LadderView.h"
#include "../src/editor/scene/WireGeometry.h"
#include "../src/editor/items/ContactItem.h"
#include "../src/editor/items/CoilItem.h"
#include "../src/editor/items/ConnectorItem.h"
#include "../src/editor/items/FunctionBlockItem.h"
#include "../src/editor/items/VarBoxItem.h"
#include "../src/editor/items/SfcItem.h"
#include <QDialogButtonBox>
#include <QPushButton>
#include <QProgressBar>
#include <QSpinBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QTabBar>
#include <QtEndian>
#include "../src/comm/DownloadDialog.h"
#include "../src/comm/PlcProtocol.h"
#include "../src/comm/DeviceDebugSession.h"
#include "../src/utils/UndoStack.h"
#include "../src/core/compiler/StGenerator.h"
#include "../src/sim/smartsim.h"

namespace {
void write(const QString& path, const QByteArray& content)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(content) != content.size()) qFatal("Cannot write fixture");
}
QByteArray read(const QString& path)
{
    QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll();
}
QDomDocument body(PlcOpenViewer& scene)
{
    const auto xml = scene.toXmlString(); QDomDocument doc;
    if (!doc.setContent(xml.mid(xml.indexOf('\n') + 1))) qFatal("Invalid scene XML");
    return doc;
}
QDomElement element(const QDomDocument& doc, int id)
{
    for (auto e = doc.documentElement().firstChildElement(); !e.isNull(); e = e.nextSiblingElement())
        if (e.attribute("localId").toInt() == id) return e;
    return {};
}
template<class T> T* item(PlcOpenViewer& scene, int id = -1)
{
    for (auto* gi : scene.items())
        if (auto* result = dynamic_cast<T*>(gi); result && (id == -1 || gi->data(0).toInt() == id)) return result;
    return nullptr;
}
void mouse(PlcOpenViewer& scene, QEvent::Type type, QPointF point, Qt::MouseButton button = Qt::LeftButton)
{
    QGraphicsSceneMouseEvent ev(type);
    ev.setScenePos(point); ev.setLastScenePos(point); ev.setButton(button);
    ev.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : button);
    QApplication::sendEvent(&scene, &ev);
}
void chooseMessage(QMessageBox::StandardButton button, std::function<void()> next = {})
{
    QTimer::singleShot(0, [button, next] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || !box->button(button)) qFatal("Expected message box/button");
        box->button(button)->click();
        if (next) QTimer::singleShot(0, next);
    });
}
QString ldBody()
{
    return R"(LD
<LD><contact localId="1" negated="false" edge="rising" width="30" height="20"><position x="100" y="100"/><connectionPointIn><relPosition x="0" y="10"/></connectionPointIn><connectionPointOut><relPosition x="30" y="10"/></connectionPointOut><variable>X</variable></contact>
<coil localId="2" negated="true" width="30" height="20"><position x="200" y="100"/><connectionPointIn><relPosition x="0" y="10"/><connection refLocalId="1"><position x="200" y="110"/><position x="130" y="110"/></connection></connectionPointIn><connectionPointOut/><variable>Y</variable></coil>
<contact localId="3" negated="false" width="30" height="20"><position x="100" y="200"/><connectionPointIn/><connectionPointOut/><variable>Z</variable></contact>
<comment localId="90"><content><p>keep extension/comment</p></content></comment></LD>)";
}
}

class EditorPersistenceTest : public QObject {
    Q_OBJECT
private slots:
    void projectRoundtrip();
    void atomicFailureAndNativeMetadata();
    void importedSceneHistory();
    void newSceneWireAndReconnection();
    void namedFbdPortsAndUnexposedXml();
    void savedFixtureSemantics();
    void damagedGraphRoundTrip();
    void contactAndPinProperties();
    void inOutPinRoundTrip();
    void largeGraph();
    void coilProperties();
    void expressionTypes();
    void disconnectedRung_data();
    void disconnectedRung();
    void connectorEditing();
    void blockDeclarations();
    void switchLanguage();
    void libraryPanel();
    void firmwareLibrary();
    void libraryPlugins();
    void beremizRoundtrip();
    void libraryTemplates();
    void libraryBlockEditing();
    void savedProgramExecutes();
    void savedCoilChainExecutes_data();
    void savedCoilChainExecutes();
    void canvasSnapping();
    void wireObstacles();
    void textHighlighting();
    void wireRouteEditing();
    void wireDrawingGestures();
    void sfcEditing();
    void xcodeBuild();
    void runtimeBuild();
    void projectBuildModes();
    void cleanAndRebuild();
    void ucodeBuild();
    void ucodeModern();
    void smartSimMappings();
    void smartSimDeviceWords();
    void deployment();
    void diagramNetworks();
    void indexedRoutes();
    void projectExchange();
    void projectRefactoring();
    void projectSearchUi();
    void ucodeWideGraph();
    void driverPackage();
    void scheduleEditing();
    void graphBreakpoints();
    void sfcBreakpoints();
    void firmwareFbd();
    void firmwareIl();
    void projectSchedule();
    void ucodeDiagnostics();
    void ucodeDiagnosticLanguages();
    void ucodeBlocks();
    void ucodeBistable();
    void ucodeFunctions();
    void ucodeReal();
    void ucodeBits();
    void ucodeShifts();
    void ucodeMod();
    void ucodeLargeProject();
    void ucodeCompound();
    void ucodeValues();
    void ucodeLoops();
    void ucodeFirmware();
    void ucodeProjects();
    void elevatorExample();
    void ucodeIntegers();
    void ucodeRetain();
    void ucodeMath();
    void ucodeMux();
    void smartSimBackends();
    void smartSimConnection();
    void plcConnections();
    void plcRuntimeConnections();
    void smartSimRefresh();
    void debugReliability();
    void debugMultipleInstances();
    void sfcValidation();
    void sfcExecution_data();
    void sfcExecution();
    void unsavedChoices();
    void uiDirtyAndSaveFailure();
    void projectStatusPath();
    void uiTypeDeclarations();
    void uiClosableTabs();
};

void EditorPersistenceTest::projectRoundtrip()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("project.xml");
    write(path, R"(<project><fileHeader/><contentHeader name="Audit"/><types><dataTypes><dataType name="Custom"><baseType><INT/></baseType></dataType></dataTypes><pous>
<pou name="main" pouType="program"><interface><localVars retain="true"><variable name="X" address="%IX0.0"><type><BOOL/></type><initialValue><simpleValue value="TRUE"/></initialValue></variable><variable name="A"><type><array><dimension lower="0" upper="9"/><baseType><INT/></baseType></array></type></variable></localVars></interface><body><ST><p>X := TRUE;</p></ST></body><actions><action name="Keep"><body><ST><p>X := FALSE;</p></ST></body></action></actions><addData><vendor/></addData></pou>
<pou name="old" pouType="functionBlock"><interface/><body><ST><p/></ST></body></pou></pous></types><instances><configurations><configuration name="config"><resource name="resource1"><task name="t" interval="T#10ms"><pouInstance name="main_instance" typeName="main"/></task></resource></configuration></configurations></instances></project>)");
    ProjectModel p; QVERIFY(p.loadFromFile(path));
    auto* main = p.findPou("main"); QVERIFY(main);
    main->name = "renamed"; main->description = "描述 < & >"; main->code.clear();
    main->variables[0].name = "Changed"; main->variables[0].initValue.clear();
    main->variables[0].comment = "输入 <&>";
    main->variables.append({"NewVar", "Output", "INT", "7", "new"});
    p.removePou("old");
    auto* added = p.addPou("added", PouType::FunctionBlock, PouLanguage::ST);
    added->code = "(* 新增 *)";
    QVERIFY2(p.saveToFile(path), qPrintable(p.errorString()));
    QVERIFY(p.saveToFile(path)); // A second save must not reintroduce the original DOM.
    ProjectModel loaded; QVERIFY(loaded.loadFromFile(path));
    QVERIFY(!loaded.findPou("main")); QVERIFY(!loaded.findPou("old"));
    QVERIFY(loaded.findPou("added"));
    auto* reloaded = loaded.findPou("renamed"); QVERIFY(reloaded);
    QVERIFY(reloaded->code.isEmpty()); QCOMPARE(reloaded->description, main->description);
    QCOMPARE(reloaded->variables.size(), 3);
    QCOMPARE(reloaded->variables[0].name, QString("Changed"));
    QVERIFY(reloaded->variables[0].initValue.isEmpty());
    QCOMPARE(reloaded->variables[0].comment, QString("输入 <&>"));
    QDomDocument doc; QVERIFY(doc.setContent(read(path)));
    QCOMPARE(doc.elementsByTagName("dimension").count(), 1);
    QCOMPARE(doc.elementsByTagName("vendor").count(), 1);
    QCOMPARE(doc.elementsByTagName("action").count(), 1);
    QCOMPARE(doc.elementsByTagName("dataType").count(), 1);
    QCOMPARE(doc.elementsByTagName("localVars").at(0).toElement().attribute("retain"), QString("true"));
    QCOMPARE(doc.elementsByTagName("pouInstance").at(0).toElement().attribute("typeName"), QString("renamed"));
    QCOMPARE(reloaded->variables[0].sourceElement.attribute("address"), QString("%IX0.0"));
    reloaded->variables.removeAt(0);
    QVERIFY(loaded.saveToFile(path));
    ProjectModel again; QVERIFY(again.loadFromFile(path));
    QCOMPARE(again.findPou("renamed")->variables.size(), 2);
    QCOMPARE(again.findPou("renamed")->variables.first().name, QString("A"));
}

void EditorPersistenceTest::atomicFailureAndNativeMetadata()
{
    QTemporaryDir dir;
    ProjectModel p;
    auto* main = p.addPou("main", PouType::Program, PouLanguage::ST);
    main->code = "(* < & 中文 *)";
    p.author = "author"; p.description = "description"; p.cflags = "-O2";
    p.compiler = "custom-cc"; p.driver = "linux"; p.mode = "NCC";
    const auto path = dir.filePath("native.tizi");
    QVERIFY(p.saveToFile(path)); const auto original = read(path);
    ProjectModel reloaded; QVERIFY(reloaded.loadFromFile(path));
    QCOMPARE(reloaded.author, p.author); QCOMPARE(reloaded.description, p.description);
    QCOMPARE(reloaded.cflags, p.cflags); QCOMPARE(reloaded.compiler, p.compiler);
    QCOMPARE(reloaded.findPou("main")->code, main->code);
    main->graphicalXml = "LD\n<LD>";
    p.markDirty(); QVERIFY(!p.saveToFile(path));
    QCOMPARE(read(path), original); QVERIFY(p.isDirty());
    QVERIFY(!p.errorString().isEmpty());
    main->graphicalXml.clear();
    QVERIFY(!p.saveToFile(dir.path())); // Existing directory: deterministic failure even as root.
    QCOMPARE(p.filePath, path); QVERIFY(p.isDirty()); QCOMPARE(read(path), original);
}

void EditorPersistenceTest::importedSceneHistory()
{
    PlcOpenViewer scene; scene.loadFromXmlString(ldBody());
    auto* contact = item<ContactItem>(scene, 1); auto* coil = item<CoilItem>(scene, 2);
    auto* wire = item<WireItem>(scene);
    QVERIFY(contact); QVERIFY(coil); QVERIFY(wire);
    QCOMPARE(contact->contactType(), ContactItem::PositiveTransition);
    QCOMPARE(coil->coilType(), CoilItem::Negated);
    QSignalSpy dirty(&scene, &LadderScene::contentChanged);
    editItemText(contact, contact->tagName(), "Changed", [contact](const QString& v) { contact->setTagName(v); });
    QCOMPARE(element(body(scene), 1).firstChildElement("variable").text(), QString("Changed"));
    scene.undoStack()->undo(); QCOMPARE(element(body(scene), 1).firstChildElement("variable").text(), QString("X"));
    scene.undoStack()->redo(); QVERIFY(dirty.count() > 0);
    const auto before = contact->pos(); const auto pathBefore = wire->path();
    scene.undoStack()->push(new MoveItemsCmd({{contact, before, before + QPointF(40, 40)}}, "Move"));
    QVERIFY(wire->path() != pathBefore);
    QCOMPARE(wire->path().pointAtPercent(0), contact->rightPort());
    scene.undoStack()->undo(); QCOMPARE(contact->pos(), before);
    scene.undoStack()->push(new DeleteItemsCmd(&scene, {contact}, "Delete"));
    QVERIFY(element(body(scene), 1).isNull());
    QCOMPARE(body(scene).elementsByTagName("connection").count(), 0);
    scene.undoStack()->undo();
    QVERIFY(!element(body(scene), 1).isNull());
    QCOMPARE(body(scene).elementsByTagName("connection").count(), 1);
    scene.addFunctionBlock("TON", QPointF(400, 400));
    QCOMPARE(body(scene).elementsByTagName("block").count(), 1);
    scene.undoStack()->undo(); QCOMPARE(body(scene).elementsByTagName("block").count(), 0);
    // Branch history destroys the detached block; no stale item/connection pointers may remain.
    scene.addFunctionBlock("CTU", QPointF(400, 400));
    QCOMPARE(body(scene).elementsByTagName("block").count(), 1);
    QCOMPARE(body(scene).elementsByTagName("comment").count(), 1);
    PlcOpenViewer reloaded; reloaded.loadFromXmlString(scene.toXmlString());
    QCOMPARE(item<ContactItem>(reloaded, 1)->tagName(), QString("Changed"));
    QCOMPARE(body(reloaded).elementsByTagName("connection").count(), 1);
    // Reset with an undone command must not double-delete scene objects.
    scene.undoStack()->undo(); scene.loadFromXmlString(ldBody());
    QVERIFY(item<WireItem>(scene));
}

void EditorPersistenceTest::newSceneWireAndReconnection()
{
    PlcOpenViewer scene; scene.initEmpty("FBD");
    scene.addFunctionBlock("CTU", QPointF(300, 100));
    auto* fb = item<FunctionBlockItem>(scene); QVERIFY(fb);
    auto xml = body(scene); QVERIFY(xml.elementsByTagName("inputVariables").count() > 0);
    QCOMPARE(xml.elementsByTagName("outputVariables").at(0).toElement().elementsByTagName("variable").count(), fb->outputCount());
    scene.undoStack()->undo(); QCOMPARE(body(scene).elementsByTagName("block").count(), 0);
    scene.undoStack()->redo(); QCOMPARE(body(scene).elementsByTagName("block").count(), 1);

    scene.loadFromXmlString(ldBody());
    auto* c = item<ContactItem>(scene, 1); auto* z = item<ContactItem>(scene, 3);
    auto* w = item<WireItem>(scene); QVERIFY(c && z && w);
    // Reconnect using the production scene mouse-event path and undo it.
    w->setSelected(true); // End handles belong to the selected wire.
    mouse(scene, QEvent::GraphicsSceneMousePress, c->rightPort());
    mouse(scene, QEvent::GraphicsSceneMouseRelease, z->rightPort());
    QCOMPARE(body(scene).elementsByTagName("connection").at(0).toElement().attribute("refLocalId"), QString("3"));
    scene.undoStack()->undo();
    QCOMPARE(body(scene).elementsByTagName("connection").at(0).toElement().attribute("refLocalId"), QString("1"));
    scene.undoStack()->redo();
    PlcOpenViewer reloaded; reloaded.loadFromXmlString(scene.toXmlString());
    QCOMPARE(body(reloaded).elementsByTagName("connection").at(0).toElement().attribute("refLocalId"), QString("3"));

    scene.undoStack()->push(new DeleteItemsCmd(&scene, {w}, "Delete Wire"));
    QCOMPARE(body(scene).elementsByTagName("connection").count(), 0);
    scene.setMode(Mode_AddWire);
    mouse(scene, QEvent::GraphicsSceneMousePress, c->rightPort());
    mouse(scene, QEvent::GraphicsSceneMousePress, QPointF(330, 330));
    mouse(scene, QEvent::GraphicsSceneMousePress, item<CoilItem>(scene, 2)->leftPort());
    mouse(scene, QEvent::GraphicsSceneMousePress, QPointF(), Qt::RightButton);
    QCOMPARE(body(scene).elementsByTagName("connection").count(), 1);
    scene.undoStack()->undo(); QCOMPARE(body(scene).elementsByTagName("connection").count(), 0);
    scene.undoStack()->redo(); QCOMPARE(body(scene).elementsByTagName("connection").count(), 1);
}

void EditorPersistenceTest::namedFbdPortsAndUnexposedXml()
{
    PlcOpenViewer scene; scene.initEmpty("FBD");
    scene.addFunctionBlock("CTU", QPointF(200, 200));
    auto* fb = item<FunctionBlockItem>(scene); QVERIFY(fb);
    auto* output = new VarBoxItem("Count", VarBoxItem::OutVar);
    output->setData(0, 12000); output->setPos(600, 400);
    scene.undoStack()->push(new AddItemCmd(&scene, output, "Add Output"));
    scene.setMode(Mode_AddWire);
    const int cv = fb->outputPortIndex("CV"); QVERIFY(cv >= 0);
    // Drawing backwards must still preserve output→input orientation and CV (not first output ENO).
    mouse(scene, QEvent::GraphicsSceneMousePress, output->leftPort());
    mouse(scene, QEvent::GraphicsSceneMousePress, QPointF(450, 400));
    mouse(scene, QEvent::GraphicsSceneMousePress, fb->outputPortPos(cv));
    mouse(scene, QEvent::GraphicsSceneMousePress, {}, Qt::RightButton);
    auto doc = body(scene);
    QCOMPARE(doc.elementsByTagName("connection").count(), 1);
    QCOMPARE(doc.elementsByTagName("connection").at(0).toElement().attribute("formalParameter"), QString("CV"));
    PlcOpenViewer loaded; loaded.loadFromXmlString(scene.toXmlString());
    QCOMPARE(body(loaded).elementsByTagName("connection").at(0).toElement().attribute("formalParameter"), QString("CV"));
    loaded.undoStack()->push(new DeleteItemsCmd(&loaded, {item<FunctionBlockItem>(loaded)}, "Delete"));
    QCOMPARE(body(loaded).elementsByTagName("connection").count(), 0);
    loaded.undoStack()->undo();
    QCOMPARE(body(loaded).elementsByTagName("connection").at(0).toElement().attribute("formalParameter"), QString("CV"));

    // Editing the destination preserves connector topology and vendor metadata.
    loaded.loadFromXmlString(R"(FBD
<FBD><connector localId="7" name="bus"><position x="10" y="10"/></connector>
<outVariable localId="8"><position x="100" y="100"/><expression>Before</expression><connectionPointIn><connection refLocalId="7" vendor="kept"><position x="100" y="100"/><position x="10" y="10"/><addData><vendor/></addData></connection></connectionPointIn></outVariable></FBD>)");
    item<VarBoxItem>(loaded)->setExpression("After");
    doc = body(loaded);
    QCOMPARE(doc.elementsByTagName("connector").count(), 1);
    QCOMPARE(doc.elementsByTagName("connection").count(), 1);
    QCOMPARE(doc.elementsByTagName("connection").at(0).toElement().attribute("vendor"), QString("kept"));
    QCOMPARE(doc.elementsByTagName("vendor").count(), 1);
    QCOMPARE(doc.elementsByTagName("expression").at(0).toElement().text(), QString("After"));

    loaded.loadFromXmlString(R"(FBD
<FBD><connector localId="90000" name="bus"/><block localId="1" typeName="ADD" instanceName="ImportedName"><position x="10" y="10"/><inputVariables/><outputVariables/></block></FBD>)");
    QCOMPARE(item<FunctionBlockItem>(loaded, 1)->instanceName(), QString("ImportedName"));
    loaded.addFunctionBlock("ADD", QPointF(500, 300));
    doc = body(loaded);
    QCOMPARE(element(doc, 90000).tagName(), QString("connector"));
    QCOMPARE(element(doc, 90001).tagName(), QString("block"));
    QVERIFY(!element(doc, 90001).hasAttribute("instanceName"));
    QCOMPARE(element(doc, 1).attribute("instanceName"), QString("ImportedName"));

    auto combined = ldBody();
    combined.replace("negated=\"false\" edge=\"rising\"", "negated=\"true\" edge=\"rising\"");
    combined.replace("<coil localId=\"2\"", "<coil storage=\"set\" localId=\"2\"");
    loaded.loadFromXmlString(combined);
    doc = body(loaded);
    QCOMPARE(element(doc, 1).attribute("negated"), QString("true"));
    QCOMPARE(element(doc, 1).attribute("edge"), QString("rising"));
    QCOMPARE(element(doc, 2).attribute("negated"), QString("true"));
    QCOMPARE(element(doc, 2).attribute("storage"), QString("set"));

    const auto sfc = QString("SFC\n<SFC><step localId=\"1\" name=\"Start\" initialStep=\"true\"><position x=\"10\" y=\"20\"/></step></SFC>");
    loaded.loadFromXmlString(sfc); QVERIFY(!loaded.isReadOnly());
    auto* step=item<SfcItem>(loaded,1); QVERIFY(step);
    const auto oldPos=step->pos();
    loaded.undoStack()->push(new MoveItemsCmd({{step,oldPos,oldPos+QPointF(40,40)}},"Move step"));
    QCOMPARE(element(body(loaded),1).firstChildElement("position").attribute("x").toDouble(),30.);
    loaded.undoStack()->undo(); QCOMPARE(step->pos(),oldPos);
    loaded.setMode(Mode_AddWire); QCOMPARE(loaded.currentMode(),Mode_AddWire);
}

void EditorPersistenceTest::damagedGraphRoundTrip()
{
    QTemporaryDir dir;
    const auto path = dir.filePath("bad.tizi");
    const QByteArray broken = R"(<TiZiProject><pou name="main" language="FBD" type="program">
<graphical><![CDATA[FBD
<FBD><block localId="2">]]></graphical></pou></TiZiProject>)";
    write(path, broken);
    ProjectModel model;
    QVERIFY(model.loadFromFile(path));
    auto* pou = model.findPou("main");
    QVERIFY(pou);
    PlcOpenViewer scene;
    const auto original = pou->graphicalXml;
    scene.loadFromXmlString(original);
    QVERIFY(scene.isReadOnly());
    ProjectManager::syncScenesBeforeSave({{pou, &scene}});
    QCOMPARE(pou->graphicalXml, original);
    QVERIFY(!model.saveToFile(path));
    QCOMPARE(read(path), broken);

    const QString graph = R"(<FBD>
<inVariable localId="1"><position x="10" y="100"/><expression>TRUE</expression><connectionPointOut/></inVariable>
<outVariable localId="2"><position x="200" y="100"/><expression>Y</expression>
<connectionPointIn><connection refLocalId="10000" vendor="kept"/></connectionPointIn></outVariable></FBD>)";
    for (const auto& xml : {
        QString("<TiZiProject><pou name='main' type='program' language='FBD'><graphical><![CDATA[FBD\n%1]]></graphical></pou></TiZiProject>").arg(graph),
        QString("<project><types><pous><pou name='main' pouType='program'><interface/><body>%1</body></pou></pous></types></project>").arg(graph)}) {
        write(path, xml.toUtf8());
        ProjectModel project;
        QVERIFY(project.loadFromFile(path));
        auto* program = project.findPou("main");
        QVERIFY(program);
        PlcOpenViewer canvas;
        canvas.loadFromXmlString(program->graphicalXml);
        QVERIFY(!canvas.isReadOnly());
        auto* wire = item<WireItem>(canvas);
        QVERIFY(wire && !wire->path().isEmpty());
        QCOMPARE(wire->pen().color(), QColor(Qt::red));
        ProjectManager::syncScenesBeforeSave({{program, &canvas}});
        QVERIFY(project.saveToFile(path));
        QVERIFY(StGenerator::fromFile(path).isEmpty());
        QVERIFY(StGenerator::lastError().contains("source localId 10000"));
        wire->setSelected(true);
        mouse(canvas, QEvent::GraphicsSceneMousePress, wire->path().pointAtPercent(0));
        mouse(canvas, QEvent::GraphicsSceneMouseRelease, item<VarBoxItem>(canvas, 1)->rightPort());
        QVERIFY(canvas.toXmlString().contains("refLocalId=\"1\""));
        QVERIFY(canvas.toXmlString().contains("vendor=\"kept\""));
        canvas.undoStack()->undo();
        QVERIFY(canvas.toXmlString().contains("refLocalId=\"10000\""));
        canvas.addFunctionBlock("ADD", {600, 200});
        QVERIFY(!item<FunctionBlockItem>(canvas, 10000));
    }
}

void EditorPersistenceTest::contactAndPinProperties()
{
    PlcOpenViewer scene;
    scene.loadFromXmlString(ldBody());
    auto* contact = item<ContactItem>(scene, 1);
    const auto before = scene.toXmlString();
    QTimer::singleShot(0, [] {
        auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dlg) qFatal("Expected contact properties");
        dlg->findChild<QComboBox*>("contactEdge")->setCurrentIndex(2);
        dlg->findChild<QCheckBox*>()->setChecked(true);
        dlg->findChild<QLineEdit*>()->setText("B OR C");
        dlg->accept();
    });
    contact->editProperties();
    const auto changed = scene.toXmlString();
    QCOMPARE(contact->edge(), "falling");
    QCOMPARE(contact->tagName(), "B OR C");
    QVERIFY(contact->negated());
    scene.undoStack()->undo();
    QCOMPARE(scene.toXmlString(), before);
    scene.undoStack()->redo();
    QCOMPARE(scene.toXmlString(), changed);
    scene.loadFromXmlString(changed);
    contact = item<ContactItem>(scene, 1);
    QVERIFY(contact->negated() && contact->contactType() == ContactItem::NegativeTransition);

    scene.loadFromXmlString(R"(FBD
<FBD><inVariable localId="1" negated="1"><expression>X</expression></inVariable>
<block localId="2" typeName="NOT"><inputVariables><variable formalParameter="IN" negated="true"><connectionPointIn>
<connection refLocalId="1"/></connectionPointIn></variable></inputVariables>
<outputVariables><variable formalParameter="OUT"><connectionPointOut/></variable></outputVariables></block>
<inOutVariable localId="3" negatedIn="true"><expression>Y</expression><connectionPointIn>
<connection refLocalId="2" formalParameter="OUT"/></connectionPointIn></inOutVariable></FBD>)");
    auto* fb = item<FunctionBlockItem>(scene,2);
    auto* box = item<VarBoxItem>(scene,3);
    QVERIFY(item<VarBoxItem>(scene,1)->portNegated(false));
    QVERIFY(fb->portNegated(true,"in") && !fb->portNegated(false,"OUT"));
    QVERIFY(box->portNegated(true) && !box->portNegated(false));
    fb->setPortNegated(false, "OUT", true);
    box->setPortNegated(true, {}, false);
    box->setPortNegated(false, {}, true);
    scene.loadFromXmlString(scene.toXmlString());
    fb = item<FunctionBlockItem>(scene,2);
    box = item<VarBoxItem>(scene,3);
    QVERIFY(fb->portNegated(true,"IN") && fb->portNegated(false,"OUT"));
    QVERIFY(!box->portNegated(true) && box->portNegated(false));
}

void EditorPersistenceTest::inOutPinRoundTrip()
{
    PlcOpenViewer scene;
    scene.loadFromXmlString(R"(FBD
<FBD><inVariable localId="1"><position x="10" y="0"/><expression>A</expression></inVariable>
<block localId="2" typeName="Increment" instanceName="Change" width="80" height="50"><position x="110" y="0"/>
<inOutVariables><variable formalParameter="Value"><connectionPointIn><connection refLocalId="1"/></connectionPointIn>
<connectionPointOut/></variable></inOutVariables></block>
<outVariable localId="3"><position x="260" y="0"/><expression>Y</expression>
<connectionPointIn><connection refLocalId="2" formalParameter="Value"/></connectionPointIn></outVariable></FBD>)");
    for (int pass = 0; pass < 2; ++pass) {
        auto* fb = item<FunctionBlockItem>(scene,2);
        QVERIFY(fb && fb->isInOutPort("value"));
        QCOMPARE(fb->inputCount(), 1);
        QCOMPARE(fb->outputCount(), 1);
        const auto doc = body(scene);
        QCOMPARE(doc.elementsByTagName("connection").count(), 2);
        QCOMPARE(doc.elementsByTagName("variable").count(), 1);
        QCOMPARE(doc.elementsByTagName("inOutVariables").at(0).toElement().elementsByTagName("connection").count(), 1);
        scene.loadFromXmlString(scene.toXmlString());
    }
}

void EditorPersistenceTest::largeGraph()
{
    constexpr int rows = 800;
    QString graph = "FBD\n<FBD>";
    for (int i = 0; i < rows; ++i) {
        graph += QString(R"(<inVariable localId="%1"><position x="10" y="%4"/><expression>X</expression></inVariable>
<block localId="%2" typeName="NOT" width="80" height="40"><position x="100" y="%4"/>
<inputVariables><variable formalParameter="IN"><connectionPointIn><relPosition x="0" y="20"/><connection refLocalId="%1"/></connectionPointIn></variable></inputVariables>
<outputVariables><variable formalParameter="OUT"><connectionPointOut><relPosition x="80" y="20"/></connectionPointOut></variable></outputVariables></block>
<outVariable localId="%3"><position x="240" y="%4"/><expression>Y</expression>
<connectionPointIn><connection refLocalId="%2" formalParameter="OUT"/></connectionPointIn></outVariable>)")
            .arg(3*i+1).arg(3*i+2).arg(3*i+3).arg(i*70);
    }
    PlcOpenViewer scene;
    QElapsedTimer clock;
    clock.start();
    scene.loadFromXmlString(graph + "</FBD>");
    const auto load = clock.restart();
    QVERIFY(!scene.isReadOnly());
    QCOMPARE(scene.networks().size(),rows);
    auto* source = item<VarBoxItem>(scene,1);
    QVERIFY(source);
    for (int i=0; i<10; ++i) source->setPos(source->pos()+QPointF(5,0));
    const auto move = clock.restart();
    const auto xml = scene.toXmlString();
    const auto save = clock.restart();
    QCOMPARE(xml.count("<connection "), 2*rows);
    const auto project = QString(R"(<TiZiProject><pou name="main" type="program" language="FBD">
<variables><var class="Local" name="X" type="BOOL"/><var class="Local" name="Y" type="BOOL"/></variables>
<graphical><![CDATA[%1]]></graphical></pou></TiZiProject>)").arg(xml);
    const auto st = StGenerator::fromXml(project, true);
    QVERIFY2(!st.isEmpty(), qPrintable(StGenerator::lastError()));
    QCOMPARE(st.count("  Y := "), rows);
    qInfo() << "largeGraph ms (load, 10 moves, save, generate)" << load << move << save << clock.elapsed();
}

void EditorPersistenceTest::coilProperties()
{
    PlcOpenViewer scene;
    scene.loadFromXmlString(ldBody());
    auto* coil = item<CoilItem>(scene, 2);
    QVERIFY(coil);
    const auto original = scene.toXmlString();
    QTimer::singleShot(0, [] {
        auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dlg) qFatal("Expected coil dialog");
        dlg->findChild<QComboBox*>("coilEdge")->setCurrentIndex(1);
        dlg->findChild<QComboBox*>("coilStorage")->setCurrentIndex(2);
        dlg->findChild<QCheckBox*>()->setChecked(false);
        dlg->accept();
    });
    coil->editProperties();
    const auto changed = scene.toXmlString();
    QCOMPARE(element(body(scene), 2).attribute("edge"), QString("rising"));
    QCOMPARE(element(body(scene), 2).attribute("storage"), QString("reset"));
    QCOMPARE(element(body(scene), 2).attribute("negated"), QString("false"));
    scene.undoStack()->undo();
    QCOMPARE(scene.toXmlString(), original);
    scene.undoStack()->redo();
    QCOMPARE(scene.toXmlString(), changed);
    PlcOpenViewer reopened;
    reopened.loadFromXmlString(changed);
    const auto properties = item<CoilItem>(reopened, 2)->properties();
    QCOMPARE(properties.edge, QString("rising"));
    QCOMPARE(properties.storage, QString("reset"));
    QVERIFY(!properties.negated);
    QCOMPARE(reopened.toXmlString(), changed);
    QVERIFY(CodeGenerator::generate("main", &reopened).contains("#error Missing contact input"));
    reopened.startRung(1);
    reopened.startRung(3);
    const auto direct = CodeGenerator::generate("main", &reopened);
    QVERIFY(!direct.contains("#error"));
    QVERIFY(direct.contains("static bool"));
    QVERIFY(direct.contains("Y = false;"));
}

void EditorPersistenceTest::expressionTypes()
{
    GraphCompiler::Context context;
    context.variables = {{"A","INT"},{"ARR","ARRAY [0..9] OF INT"},{"B","BOOL"},{"TIMER","TON"}};
    QCOMPARE(context.expressionType("arr[a + 1] * (INT#2 - A)"), QString("INT"));
    QCOMPARE(context.expressionType("timer.Q OR (timer.ET > T#1s)"), QString("BOOL"));
    QCOMPARE(context.expressionType("SEL(G := B, IN0 := A, IN1 := INT#2)"), QString("INT"));
    QCOMPARE(context.expressionType("INT#2 < A AND NOT B"), QString("BOOL"));
    QCOMPARE(context.expressionType("WORD#16#FF00 AND WORD#16#0FFF"), QString("WORD"));
    QCOMPARE(context.expressionType("REAL#0.5 * (1.0E-2 + REAL#0.25)"), QString("REAL"));
    QCOMPARE(context.expressionType("INT#1 + (* gap *) A"), QString("INT"));
    QVERIFY(context.expressionType("INT#1 + missing").isEmpty());
    QVERIFY(context.expressionType("ARR[A] trailing").isEmpty());
    QVERIFY(context.expressionType("MAX(A, B)").isEmpty());
}

void EditorPersistenceTest::disconnectedRung_data()
{
    QTest::addColumn<bool>("rail");
    QTest::addColumn<bool>("native");
    QTest::newRow("native LD") << true << true;
    QTest::newRow("legacy native LD") << false << true;
    QTest::newRow("legacy PLCopen LD") << false << false;
}

void EditorPersistenceTest::disconnectedRung()
{
    QFETCH(bool, rail);
    QFETCH(bool, native);
    PlcOpenViewer scene;
    QString ld = R"(LD
<LD><leftPowerRail localId="1"><connectionPointOut/></leftPowerRail>
<contact localId="2"><position x="100" y="0"/><variable>A</variable><connectionPointIn><connection refLocalId="1"/></connectionPointIn></contact>
<contact localId="3"><position x="300" y="0"/><variable>B</variable><connectionPointIn><connection refLocalId="2"/></connectionPointIn></contact>
<coil localId="4"><position x="500" y="0"/><variable>Y</variable><connectionPointIn><connection refLocalId="3"/></connectionPointIn></coil></LD>)";
    if (!rail) {
        ld.remove(R"(<leftPowerRail localId="1"><connectionPointOut/></leftPowerRail>)");
        ld.remove(R"(<connection refLocalId="1"/>)");
    }
    scene.loadFromXmlString(ld);
    if (!rail) {
        const auto legacy = scene.toXmlString();
        QVERIFY(scene.canStartRung(2));
        scene.startRung(2);
        QVERIFY(!scene.canStartRung(2));
        auto* supply = item<VarBoxItem>(scene);
        QVERIFY(supply && scene.sceneRect().contains(supply->sceneBoundingRect()));
        QCOMPARE(body(scene).elementsByTagName("expression").at(0).toElement().text(), QString("TRUE"));
        scene.undoStack()->undo();
        QCOMPARE(scene.toXmlString(), legacy);
        scene.undoStack()->redo();
    }
    const auto original = scene.toXmlString();
    for (auto* gi : scene.items()) if (auto* wire = dynamic_cast<WireItem*>(gi))
        if (wire->path().pointAtPercent(0) == item<ContactItem>(scene, 2)->rightPort()) wire->setSelected(true);
    QCOMPARE(scene.selectedItems().size(), 1);
    QKeyEvent del(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
    QApplication::sendEvent(&scene, &del);
    QTemporaryDir dir;
    ProjectModel model;
    const auto path = dir.filePath("draft.tizi");
    if (native) model.addPou("main", PouType::Program, PouLanguage::LD);
    else {
        write(path, R"(<project><types><pous><pou name="main" pouType="program"><interface/><body><LD/></body></pou></pous></types></project>)");
        QVERIFY(model.loadFromFile(path));
    }
    auto* pou = model.findPou("main");
    QVERIFY(pou);
    pou->graphicalXml = scene.toXmlString();
    QVERIFY(model.saveToFile(path));
    QVERIFY(StGenerator::fromFile(path).isEmpty());
    QVERIFY(StGenerator::lastError().contains("Element 3 (contact): missing input"));
    ProjectModel reloaded;
    QVERIFY(reloaded.loadFromFile(path));
    PlcOpenViewer reopened;
    reopened.loadFromXmlString(reloaded.findPou("main")->graphicalXml);
    QVERIFY(!reopened.isReadOnly());
    reloaded.findPou("main")->graphicalXml = reopened.toXmlString();
    QVERIFY(reloaded.saveToFile(path));
    QVERIFY(StGenerator::fromFile(path).isEmpty());
    QVERIFY(StGenerator::lastError().contains("Element 3 (contact): missing input"));
    scene.undoStack()->undo();
    QCOMPARE(scene.toXmlString(), original);
    pou->graphicalXml = original;
    QVERIFY(model.saveToFile(path));
    QVERIFY2(!StGenerator::fromFile(path).isEmpty(), qPrintable(StGenerator::lastError()));
}

void EditorPersistenceTest::connectorEditing()
{
    PlcOpenViewer scene;
    scene.loadFromXmlString(R"(FBD
<FBD><inVariable localId="1"><position x="10" y="40"/><expression>A</expression></inVariable>
<outVariable localId="2"><position x="400" y="140"/><expression>Y</expression></outVariable></FBD>)");
    auto answer = [](const QString& text) {
        QTimer::singleShot(0, [text] {
            auto* dlg = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            if (!dlg) qFatal("Expected connector name dialog");
            dlg->setTextValue(text);
            dlg->accept();
        });
    };
    scene.setMode(Mode_AddConnector);
    answer("bus");
    mouse(scene, QEvent::GraphicsSceneMousePress, {300,100});
    scene.setMode(Mode_AddContinuation);
    answer("bus");
    mouse(scene, QEvent::GraphicsSceneMousePress, {520,300});
    auto* source = item<ConnectorItem>(scene, 10000);
    auto* target = item<ConnectorItem>(scene, 10001);
    QVERIFY(source && target && !source->isContinuation() && target->isContinuation());
    scene.setMode(Mode_AddWire);
    mouse(scene, QEvent::GraphicsSceneMousePress, item<VarBoxItem>(scene,1)->rightPort());
    mouse(scene, QEvent::GraphicsSceneMousePress, source->leftPort());
    mouse(scene, QEvent::GraphicsSceneMousePress, target->rightPort());
    mouse(scene, QEvent::GraphicsSceneMousePress, item<VarBoxItem>(scene,2)->leftPort());
    scene.setMode(Mode_Select);
    QCOMPARE(body(scene).elementsByTagName("connection").count(), 2);
    const auto before = scene.toXmlString();
    answer("Bus2");
    source->editProperties();
    QCOMPARE(target->name(), QString("Bus2"));
    scene.undoStack()->undo();
    QCOMPARE(scene.toXmlString(), before);
    scene.undoStack()->redo();
    PlcOpenViewer reopened;
    reopened.loadFromXmlString(scene.toXmlString());
    QCOMPARE(reopened.toXmlString(), scene.toXmlString());
    QTemporaryDir dir;
    ProjectModel model;
    auto* pou = model.addPou("main", PouType::Program, PouLanguage::FBD);
    pou->variables = {{"A","Local","INT","55",""}, {"Y","Local","INT","",""}};
    const auto path = dir.filePath("bus.tizi");
    pou->graphicalXml = reopened.toXmlString();
    QVERIFY(model.saveToFile(path));
    QVERIFY(StGenerator::fromFile(path).contains("Y := A;"));
    scene.undoStack()->push(new DeleteItemsCmd(&scene, {source}, "Delete"));
    pou->graphicalXml = scene.toXmlString();
    QVERIFY(model.saveToFile(path));
    QVERIFY(StGenerator::fromFile(path).isEmpty());
    QVERIFY(StGenerator::lastError().contains("connector Bus2 not found"));
    scene.undoStack()->undo();
    QCOMPARE(scene.toXmlString(), reopened.toXmlString());
}

void EditorPersistenceTest::blockDeclarations()
{
    MainWindow window;
    window.show();
    auto* pou = window.m_project->addPou("testBlocks", PouType::Program, PouLanguage::FBD);
    pou->variables = {{"ctu_1", "Local", "BOOL", "", ""}};
    pou->graphicalXml = "FBD\n<FBD><block localId='1' instanceName='CTU_0' typeName='CTU'/></FBD>";
    window.openPouTab(pou);
    auto* scene = window.m_sceneMap.value(pou);
    QVERIFY(scene);
    QVERIFY(window.m_mdiArea->activeSubWindow());
    auto* table = window.m_mdiArea->activeSubWindow()->findChild<QTableWidget*>();
    QVERIFY(table);
    scene->addFunctionBlock("CTU", {500, 300});
    QCOMPARE(pou->variables.size(), 2);
    QCOMPARE(pou->variables.last().name, QString("CTU_2"));
    QCOMPARE(pou->variables.last().type, QString("CTU"));
    auto* added = item<FunctionBlockItem>(*scene, 10000);
    auto* imported = item<FunctionBlockItem>(*scene, 1);
    QVERIFY(added && imported);
    added->setInstanceName("ctu_0");
    QVERIFY(imported->toolTip().contains("share this instance") && added->toolTip().contains("share this instance"));
    added->setInstanceName("CTU_2");
    QVERIFY(!imported->toolTip().contains("share this instance"));
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(1, 1)->text(), QString("CTU_2"));
    scene->undoStack()->undo();
    QCOMPARE(pou->variables.size(), 1);
    QCOMPARE(table->rowCount(), 1);
    scene->undoStack()->redo();
    QCOMPARE(pou->variables.size(), 2);
    scene->addFunctionBlock("ADD", {800, 300});
    QCOMPARE(pou->variables.size(), 2);
}

void EditorPersistenceTest::switchLanguage()
{
    auto& language = UiLanguage::instance();
    const auto restore = qScopeGuard([&] { language.select("en"); });
    MainWindow window;
    window.show();
    auto* chinese = window.findChild<QAction*>("language_zh_CN");
    auto* english = window.findChild<QAction*>("language_en");
    auto* menu = window.findChild<QMenu*>("languageMenu");
    auto* tree = window.findChild<QTreeWidget*>("libraryTree");
    auto* search = window.findChild<QLineEdit*>("librarySearch");
    auto* preview = window.findChild<QTextBrowser*>("libraryPreview");
    QVERIFY(chinese && english && menu && tree && search && preview);
    auto* ton = tree->findItems("TON", Qt::MatchRecursive | Qt::MatchExactly).value(0);
    QVERIFY(ton);
    auto* pou = window.m_project->addPou("LanguageTest", PouType::Program, PouLanguage::FBD);
    auto* user = window.m_project->addPou("UserFB", PouType::FunctionBlock, PouLanguage::ST);
    window.rebuildProjectTree();
    auto* projectTree=window.findChild<QTreeWidget*>("projectTree");
    auto* group=projectTree->findItems("Function Blocks",Qt::MatchRecursive|Qt::MatchExactly).value(0);
    QVERIFY(group);
    QAction* findAction=nullptr;
    for (auto* action : window.findChildren<QAction*>())
        if (action->shortcut()==QKeySequence("Ctrl+Shift+F")) findAction=action;
    QVERIFY(findAction);
    user->description = "Absolute value";
    window.m_project->markDirty();
    window.openPouTab(pou);
    auto* scene = window.m_sceneMap.value(pou);
    auto* table = window.m_mdiArea->activeSubWindow()->findChild<QTableWidget*>("varTable");
    QVERIFY(scene && table && scene->addFunctionBlock("TON", {300, 200}));
    auto* timer = item<FunctionBlockItem>(*scene);
    QVERIFY(timer);
    auto captions = [scene](QPointF pos) {
        QStringList result;
        QTimer::singleShot(0, [&result] {
            auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!popup) qFatal("Expected canvas menu");
            for (auto* action : popup->actions()) result << action->text();
            popup->close();
        });
        QGraphicsSceneContextMenuEvent event(QEvent::GraphicsSceneContextMenu);
        event.setScenePos(pos);
        event.setScreenPos({100,100});
        QApplication::sendEvent(scene, &event);
        return result;
    };
    tree->setCurrentItem(ton);
    search->setText("TON");
    window.m_project->clearDirty();
    const auto xml = scene->toXmlString();
    const int history = scene->undoStack()->index();
    window.setPlcConnState(PlcConnState::Connected);
    window.setPlcRunState(PlcRunState::Running);
    chinese->trigger();
    QCOMPARE(language.current(), QString("zh_CN"));
    QCOMPARE(QSettings().value("ui/language").toString(), QString("zh_CN"));
    QVERIFY(chinese->isChecked() && !english->isChecked());
    QCOMPARE(menu->title(), QString("语言"));
    QCOMPARE(group->text(0),QString("功能块"));
    QCOMPARE(findAction->text(),QString("项目查找与替换…"));
    QCOMPARE(window.menuBar()->actions().first()->text(), QString("文件(&F)"));
    QCOMPARE(window.m_libraryTabs->tabText(0), QString("元件库"));
    QCOMPARE(window.m_aConnect->toolTip(), QString("断开 PLC 连接"));
    QCOMPARE(window.m_stateLabel->text(), QString("运行中"));
    QCOMPARE(window.m_ldModeActions[Mode_AddContact_NO]->text(), QString("常开触点  -| |-"));
    QCOMPARE(window.m_ldModeActions[Mode_SfcStep]->text(), QString("步"));
    QCOMPARE(table->horizontalHeaderItem(2)->text(), QString("类别"));
    QCOMPARE(table->item(0,2)->text(), QString("Local"));
    QCOMPARE(ton->parent()->text(0), QString("定时器"));
    QCOMPARE(tree->currentItem(), ton);
    QCOMPARE(search->text(), QString("TON"));
    const QString hint = "搜索名称、分类、说明、端口或类型";
    QCOMPARE(search->toolTip(), hint);
    QCOMPARE(search->accessibleDescription(), hint);
    QCOMPARE(search->placeholderText(), hint);
    QVERIFY(preview->toPlainText().contains("接通延时定时器"));
    QVERIFY(timer->toolTip().contains("双击编辑"));
    QVERIFY(captions({10,10}).contains("添加常开触点（NO）"));
    QVERIFY(captions(timer->sceneBoundingRect().center()).contains("删除"));
    search->setText("接通延时");
    QVERIFY(!ton->isHidden());
    search->setText("定时器");
    QVERIFY(!ton->isHidden());
    search->clear();
    search->setFixedWidth(120);
    QTRY_COMPARE(search->placeholderText(), QString("搜索元件库…"));
    QCOMPARE(search->toolTip(), hint);
    QCOMPARE(tree->findItems("UserFB", Qt::MatchRecursive | Qt::MatchExactly).first()->toolTip(0),
             QString("Absolute value"));
    for (const auto& d : BlockLibrary::standard()) {
        QVERIFY2(UiLanguage::libraryText(d.comment) != d.comment, qPrintable(d.name));
        for (const auto& key : d.category) QVERIFY2(UiLanguage::libraryText(key) != key, qPrintable(key));
    }
    {
        MainWindow second;
        QCOMPARE(second.findChild<QMenu*>("languageMenu")->title(), QString("语言"));
        QCOMPARE(second.m_libraryTabs->tabText(0), QString("元件库"));
    }
    english->trigger();
    QCOMPARE(menu->title(), QString("Language"));
    QCOMPARE(group->text(0),QString("Function Blocks"));
    QCOMPARE(findAction->text(),QString("Find and replace in project..."));
    QCOMPARE(search->toolTip(), QString("Search names, categories, descriptions, pins or types"));
    QVERIFY(search->placeholderText().startsWith("Search"));
    QCOMPARE(window.m_libraryTabs->tabText(0), QString("Library"));
    QCOMPARE(ton->parent()->text(0), QString("Timers"));
    QCOMPARE(window.m_aConnect->toolTip(), QString("Disconnect from PLC"));
    QCOMPARE(window.m_stateLabel->text(), QString("Running"));
    QVERIFY(preview->toPlainText().contains("On-delay timer"));
    QVERIFY(captions({10,10}).contains("Add Contact (NO)"));
    QVERIFY(captions(timer->sceneBoundingRect().center()).contains("Edit Properties…"));
    QCOMPARE(scene->toXmlString(), xml);
    QCOMPARE(scene->undoStack()->index(), history);
    QVERIFY(!window.m_project->isDirty());
}

void EditorPersistenceTest::beremizRoundtrip()
{
    QTemporaryDir dir;
    for (const QString name : {"plcc", "traffic"}) {
        const auto original = QString(TIZI_TEST_SOURCE_DIR)+"/tests/first_steps/"+name+".tizi";
        const auto file = dir.filePath(name+".xml");
        QByteArray data = read(original);
        // Simulate a vendor export without editor settings, with opaque extension data.
        const auto start = data.indexOf("<TiZiBuild ");
        if (start >= 0) data.remove(start, data.indexOf("/>", start) + 2 - start);
        data.replace("</project>", R"(<addData><data name="urn:other" handleUnknown="implementation"><v:meta xmlns:v="urn:other" key="kept"/></data></addData></project>)");
        write(file, data);
        const auto before = StGenerator::fromFile(file);
        QVERIFY2(!before.isEmpty(), qPrintable(StGenerator::lastError()));
        for (int i=0; i<2; ++i) {
            ProjectModel p;
            QVERIFY2(p.loadFromFile(file), qPrintable(p.errorString()));
            QVERIFY(!p.pous.isEmpty());
            QVERIFY2(p.saveToFile(file), qPrintable(p.errorString()));
            const auto saved = read(file);
            QVERIFY(saved.contains("urn:other") && saved.contains("kept"));
            QVERIFY(saved.contains("Beremiz"));
            QCOMPARE(StGenerator::fromFile(file).simplified(), before.simplified());
        }
    }
}

void EditorPersistenceTest::libraryPlugins()
{
    QTemporaryDir dir;
    ProjectModel project;
    project.driver = "linux";
    project.mode = "UCODE";
    LibraryPanel panel(nullptr, dir.path());
    panel.setProject(&project);
    auto* tree = panel.findChild<QTreeWidget*>("libraryTree");
    auto catalog = [&] { return tree->findItems("Kit", Qt::MatchExactly | Qt::MatchRecursive).value(0); };
    const auto file = dir.filePath("test.json");
    write(file, R"({"api":1,"name":"Kit","blocks":["TON","ton","TZ_IO_WORD","unknown"]})");
    QTRY_VERIFY(catalog());
    QCOMPARE(catalog()->childCount(), 2);
    QSignalSpy inserted(&panel, &LibraryPanel::insertRequested);
    tree->itemDoubleClicked(catalog()->child(0), 0);
    QCOMPARE(inserted.takeFirst().first().toString(), QString("TON"));
    project.mode = "NCC";
    project.markDirty();
    QCOMPARE(catalog()->childCount(), 1);
    write(file, R"({"api":2,"name":"Kit","blocks":["TON"]})");
    QTRY_VERIFY(!catalog());
    write(file, R"({"api":1,"name":"Kit","blocks":["CTU"]})");
    QTRY_VERIFY(catalog());
    QCOMPARE(catalog()->child(0)->text(0), QString("CTU"));
    QVERIFY(QFile::remove(file));
    QTRY_VERIFY(!catalog());
}

void EditorPersistenceTest::firmwareLibrary()
{
    ProjectModel project;
    project.driver = "linux";
    auto* pou = project.addPou("Logic", PouType::Program, PouLanguage::FBD);
    LibraryPanel library;
    library.setProject(&project);
    auto* tree = library.findChild<QTreeWidget*>("libraryTree");
    auto find = [&] { return tree->findItems("TZ_DI_FILTER", Qt::MatchExactly | Qt::MatchRecursive).value(0); };
    QVERIFY(!find());
    project.mode = "UCODE";
    project.markDirty();
    QVERIFY(find());
    tree->setCurrentItem(find());
    QVERIFY(library.findChild<QTextBrowser*>("libraryPreview")->toPlainText().contains("ABI v1"));
    PlcOpenViewer scene;
    scene.initEmpty("FBD");
    scene.setPou(pou, &project);
    QVERIFY(scene.addFunctionBlock("TZ_DI_FILTER", {200,100}));
    QCOMPARE(pou->variables.last().type, QString("TZ_DI_FILTER"));
    QVERIFY(scene.toXmlString().contains("PT"));
    scene.undoStack()->undo();
    QVERIFY(pou->variables.isEmpty());
    auto* st = project.addPou("Test", PouType::Program, PouLanguage::ST);
    LibraryTextEdit text(&project, st);
    text.insertBlock("TZ_DI_FILTER");
    QCOMPARE(text.toPlainText(), QString("TZ_DI_FILTER_0(IN := arg1, PT := T#20ms);"));
    project.driver = "lpc824";
    project.markDirty();
    QVERIFY(!find());
    QVERIFY(!scene.addFunctionBlock("TZ_DI_FILTER", {200,100}));
    text.insertBlock("TZ_DI_FILTER");
    QCOMPARE(st->variables.size(), 1);
}

void EditorPersistenceTest::libraryPanel()
{
    MainWindow window;
    window.show();
    auto* tree = window.findChild<QTreeWidget*>("libraryTree");
    auto* search = window.findChild<QLineEdit*>("librarySearch");
    auto* preview = window.findChild<QTextBrowser*>("libraryPreview");
    QVERIFY(tree && search && preview);
    QVERIFY(QFile::exists(":/conf/library.xml"));
    QCOMPARE(BlockLibrary::standard().size(), 111);
    auto find = [tree](const QString& name) {
        return tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive).value(0);
    };
    auto* ton = find("TON");
    auto* add = find("ADD");
    auto* timers = find("Timers");
    QVERIFY(ton && add && timers);
    QVERIFY(!ton->icon(0).isNull() && !add->icon(0).isNull() && !timers->icon(0).isNull());
    timers->parent()->setExpanded(true);
    timers->setExpanded(false);
    search->setText("  tIMers ");
    QVERIFY(!ton->isHidden() && !find("TP")->isHidden() && add->isHidden());
    search->setText("on-delay");
    QVERIFY(!ton->isHidden() && timers->isExpanded());
    search->setText("ANY_REAL");
    QVERIFY(ton->isHidden() && !find("ATAN2")->isHidden());
    search->clear();
    QVERIFY(!timers->isExpanded() && timers->parent()->isExpanded());
    tree->setCurrentItem(ton);
    QVERIFY(preview->toPlainText().contains("IN : BOOL"));
    QVERIFY(preview->toPlainText().contains("PT : TIME"));
    auto* project = window.m_project;
    auto* graph = project->addPou("DrawHere", PouType::Program, PouLanguage::FBD);
    auto* fb = project->addPou("MyBlock", PouType::FunctionBlock, PouLanguage::ST);
    fb->variables = {{"A","Input","BOOL"}, {"State","InOut","INT"}, {"B","Output","TIME"}};
    auto* fn = project->addPou("MyFunc", PouType::Function, PouLanguage::ST);
    fn->returnType = "INT";
    fn->variables = {{"Source","Input","INT"}};
    project->markDirty();
    QVERIFY(!find("DrawHere") && find("MyBlock") && find("MyFunc"));
    tree->setCurrentItem(find("MyBlock"));
    QVERIFY(preview->toPlainText().contains("State : INT"));
    fb->variables[1].type = "DINT";
    project->markDirty();
    QVERIFY(preview->toPlainText().contains("State : DINT"));
    window.openPouTab(graph);
    auto* scene = window.m_sceneMap.value(graph);
    QVERIFY(scene);
    tree->itemDoubleClicked(find("MyBlock"),0);
    auto* custom = item<FunctionBlockItem>(*scene);
    QVERIFY(custom && custom->isInOutPort("State"));
    QCOMPARE(custom->instanceName(),QString("MyBlock_0"));
    QCOMPARE(graph->variables.last().type,QString("MyBlock"));
    QCOMPARE(body(*scene).elementsByTagName("inOutVariables").size(),1);
    tree->itemDoubleClicked(find("MyFunc"),0);
    auto* function = item<FunctionBlockItem>(*scene);
    QVERIFY(function && function->isFunction() && function->instanceName().isEmpty());
    QCOMPARE(function->inputPortName(0),QString("Source"));
    QVERIFY(!custom->sceneBoundingRect().intersects(function->sceneBoundingRect()));
    QCOMPARE(graph->variables.size(),1);
    QVERIFY(!scene->addFunctionBlock("unknown", {}));
    auto* text = project->addPou("TextHere", PouType::Program, PouLanguage::ST);
    text->variables = {{"Number","Local","REAL"}};
    text->code = "Number";
    window.openPouTab(text);
    auto* editor = window.m_mdiArea->activeSubWindow()->findChild<QPlainTextEdit*>("stEditor");
    QVERIFY(editor);
    editor->selectAll();
    tree->itemDoubleClicked(find("*_TO_INT"),0);
    QCOMPARE(text->code,QString("REAL_TO_INT(Number)"));
    editor->clear();
    QMimeData data;
    data.setData("application/x-tizi-blocktype","ADD");
    QDragEnterEvent enter({5,5},Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(editor->viewport(), &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop({5,5},Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(editor->viewport(), &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(text->code,QString("ADD(arg1, arg2)"));
    editor->clear();
    tree->itemDoubleClicked(ton,0);
    QCOMPARE(text->code,QString("TON_0(IN := arg1, PT := arg2);"));
    QCOMPARE(text->variables.last().name,QString("TON_0"));
    auto* il = project->addPou("ILHere", PouType::Program, PouLanguage::IL);
    window.openPouTab(il);
    tree->itemDoubleClicked(add,0);
    QCOMPARE(il->code,QString("ADD arg1"));
    window.m_mdiArea->activeSubWindow()->findChild<QPlainTextEdit*>("stEditor")->clear();
    tree->itemDoubleClicked(ton,0);
    QCOMPARE(il->code,QString("CAL TON_0(arg1, arg2)"));
}

void EditorPersistenceTest::libraryTemplates()
{
    // Fill the actual editor placeholders, then compile the resulting POU.
    for (const bool il : {false, true}) {
        ProjectModel project;
        auto* pou = project.addPou("Main", PouType::Program, il ? PouLanguage::IL : PouLanguage::ST);
        LibraryTextEdit editor(&project, pou);
        QStringList statements;
        int index = 0;
        for (const auto& d : BlockLibrary::standard()) {
            ++index;
            const auto concrete = [&](QString type) {
                if (type == "ANY_BIT") return QStringLiteral("WORD");
                if (type == "ANY_REAL" || d.name == "EXPT") return QStringLiteral("REAL");
                if (type.startsWith("ANY")) return QStringLiteral("INT");
                return type;
            };
            QStringList args;
            for (const auto& pin : d.inputs) {
                if (pin == "EN") continue;
                const auto name = QString("V%1_%2").arg(index).arg(args.size()+1);
                args << name;
                pou->variables.append({name, "Local", concrete(d.type(true,pin))});
            }
            editor.clear();
            if (d.name.startsWith("*_TO_")) {
                editor.setPlainText(args.first());
                editor.selectAll();
            }
            editor.insertBlock(d.name);
            auto call = editor.toPlainText();
            QVERIFY2(!call.isEmpty() && !call.contains("*_TO_"), qPrintable(d.name));
            if (il && d.function && args.size() == 2 && !call.contains('(')) {
                statements << "LD " + args.takeFirst();
            }
            for (int i = 0; i < args.size(); ++i)
                call.replace("arg"+QString::number(i+1), args[i]);
            if (d.function) {
                const auto name = QString("Result%1").arg(index);
                pou->variables.append({name, "Local", concrete(d.type(false,"OUT"))});
                if (il) statements << call << "ST " + name;
                else statements << name + " := " + call + ";";
            } else statements << call;
        }
        pou->code = statements.join("\n");
        QTemporaryDir dir;
        const auto path = dir.filePath("templates.tizi");
        QVERIFY(project.saveToFile(path));
        const auto st = StGenerator::fromFile(path);
        QVERIFY(!st.isEmpty());
        const auto file = dir.filePath("templates.st");
        write(file, st.toUtf8());
        const QString matiec = MATIEC_DIR;
        QProcess proc;
        proc.start(matiec+"/iec2c", {"-p","-i","-I",matiec+"/lib","-T",dir.path(),file});
        QVERIFY(proc.waitForFinished(30000));
        QVERIFY2(proc.exitCode() == 0, proc.readAllStandardError().constData());
    }
}

void EditorPersistenceTest::libraryBlockEditing()
{
    PouModel pou("Main", PouType::Program, PouLanguage::FBD);
    PlcOpenViewer scene;
    scene.setPou(&pou);
    scene.initEmpty("FBD");
    QVERIFY(scene.addFunctionBlock("ton", {300,100}));
    auto* timer = item<FunctionBlockItem>(scene);
    QVERIFY(timer);
    QTimer::singleShot(0, [] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || !dialog->findChild<QLineEdit*>()) qFatal("Missing property editor");
        QStringList labels;
        for (auto* label : dialog->findChildren<QLabel*>()) labels << label->text();
        dialog->findChild<QLineEdit*>()->setText("MyTimer");
        dialog->accept();
        QVERIFY(labels.join(" ").contains("<tt>IN</tt>: <i>BOOL</i>"));
        QVERIFY(labels.join(" ").contains("<tt>PT</tt>: <i>TIME</i>"));
    });
    timer->editProperties();
    QCOMPARE(timer->instanceName(), QString("MyTimer"));
    QCOMPARE(pou.variables.first().name, timer->instanceName());
    scene.undoStack()->undo();
    QCOMPARE(pou.variables.first().name, QString("TON_0"));
    scene.undoStack()->redo();
    QCOMPARE(pou.variables.first().name, QString("MyTimer"));
    QVERIFY(!scene.renameInstance(timer, "bad name").isEmpty());
    QVERIFY(scene.addFunctionBlock("RTC", {520,100}));
    QVERIFY(!scene.renameInstance(timer, "rtc_0").isEmpty());
    auto* rtc = item<FunctionBlockItem>(scene);
    QCOMPARE(rtc->inputCount(), 3);
    QCOMPARE(rtc->inputPortIndex("EN"), 0);
    QCOMPARE(rtc->inputPortIndex("IN"), 1);
    QCOMPARE(rtc->inputPortIndex("PDT"), 2);
    auto legacy = body(scene);
    auto inputs = element(legacy, rtc->data(0).toInt()).firstChildElement("inputVariables");
    inputs.removeChild(inputs.firstChildElement().nextSiblingElement());
    PlcOpenViewer restored;
    restored.loadFromXmlString("FBD\n" + legacy.toString());
    auto* oldClock = item<FunctionBlockItem>(restored, rtc->data(0).toInt());
    QVERIFY(oldClock && oldClock->inputPortName(1) == "IN");
    QVERIFY(oldClock->inputPortPos(0).y() < oldClock->inputPortPos(1).y());
    int count = 0;
    for (const auto& def : BlockLibrary::standard()) {
        if (!def.extensible) continue;
        ++count;
        QVERIFY(scene.addFunctionBlock(def.name, {300.,200.+count*150.}));
        auto* block = item<FunctionBlockItem>(scene);
        QVERIFY(!scene.changeInputCount(block, -1));
        QVERIFY(scene.changeInputCount(block, 1));
        const int index = def.inputs.size();
        const auto newPin = def.name == "MUX" ? "IN2" : "IN3";
        QCOMPARE(block->inputPortName(index), QString(newPin));
        scene.undoStack()->undo();
        QCOMPARE(block->inputCount(), index);
        scene.undoStack()->redo();
        QCOMPARE(block->inputCount(), index+1);
        QVERIFY(scene.changeInputCount(block,-1));
        QVERIFY(scene.changeInputCount(block,1));
    }
    QCOMPARE(count, 14);
    auto* last = item<FunctionBlockItem>(scene);
    const int id = last->data(0).toInt();
    PlcOpenViewer reload;
    reload.loadFromXmlString(scene.toXmlString());
    auto* saved = item<FunctionBlockItem>(reload,id);
    QVERIFY(saved);
    QCOMPARE(saved->inputCount(), 3);
    QVERIFY(reload.changeInputCount(saved,1));
    QVERIFY(saved->inputPortPos(3).y() > saved->inputPortPos(2).y());
    QCOMPARE(element(body(reload),id).firstChildElement("inputVariables").elementsByTagName("variable").size(),4);
    PlcOpenViewer wired;
    wired.loadFromXmlString("FBD\n<FBD><inVariable localId='1'><expression>A</expression><connectionPointOut/></inVariable>"
        "<block localId='2' typeName='ADD'><inputVariables><variable formalParameter='IN1'/><variable formalParameter='IN2'/>"
        "<variable formalParameter='IN3'><connectionPointIn><connection refLocalId='1'/></connectionPointIn></variable>"
        "</inputVariables></block></FBD>");
    QVERIFY(!wired.changeInputCount(item<FunctionBlockItem>(wired,2),-1));
}

void EditorPersistenceTest::savedFixtureSemantics()
{
    QTemporaryDir dir;
    const QString source = TIZI_TEST_SOURCE_DIR;
    QStringList fixtures;
    for (const auto& path : {source + "/tests/fixtures", source + "/tests/first_steps"})
        for (const auto& name : QDir(path).entryList({"*.tizi"}, QDir::Files)) fixtures << path + "/" + name;
    for (const auto& fixture : fixtures) {
        ProjectModel p; QVERIFY2(p.loadFromFile(fixture), qPrintable(fixture));
        const auto original = StGenerator::fromFile(fixture);
        QVERIFY2(!original.isEmpty(), qPrintable(fixture));
        for (auto* pou : p.pous) {
            if (pou->graphicalXml.isEmpty()) continue;
            PlcOpenViewer scene; scene.loadFromXmlString(pou->graphicalXml);
            pou->graphicalXml = scene.toXmlString();
        }
        const auto saved = dir.filePath(QFileInfo(fixture).fileName());
        QVERIFY2(p.saveToFile(saved), qPrintable(p.errorString()));
        const auto generated = StGenerator::fromFile(saved);
        QCOMPARE(generated, original);
        ProjectModel reload; QVERIFY(reload.loadFromFile(saved));
        QVERIFY(reload.saveToFile(saved));
        QCOMPARE(StGenerator::fromFile(saved), original);
    }
}

void EditorPersistenceTest::savedProgramExecutes()
{
    QTemporaryDir dir;
    ProjectModel p; auto* main = p.addPou("main", PouType::Program, PouLanguage::LD);
    main->variables = {{"X", "Local", "BOOL", "", ""}, {"Y", "Local", "BOOL", "", ""}, {"Z", "Local", "BOOL", "", ""}};
    PlcOpenViewer scene; scene.loadFromXmlString(ldBody());
    // Change the input that actually drives the output, save and run the new program.
    scene.startRung(1);
    scene.startRung(3);
    item<ContactItem>(scene, 1)->setTagName("Z");
    main->graphicalXml = scene.toXmlString();
    const auto saved = dir.filePath("program.tizi"); QVERIFY(p.saveToFile(saved));
    const auto st = StGenerator::fromFile(saved); QVERIFY(!st.isEmpty());
    const auto stFile = dir.filePath("program.st"); write(stFile, st.toUtf8());
    const QString matiec = MATIEC_DIR;
    auto run = [](const QString& program, const QStringList& args) {
        QProcess proc; proc.start(program, args);
        if (!proc.waitForStarted() || !proc.waitForFinished(30000)) return QByteArray("process timeout");
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode())
            return QByteArray("exit=") + QByteArray::number(proc.exitCode()) + proc.readAllStandardError() + proc.readAllStandardOutput();
        return QByteArray();
    };
    QCOMPARE(run(matiec + "/iec2c", {"-p", "-i", "-I", matiec + "/lib", "-T", dir.path(), stFile}), QByteArray());
    const auto testC = dir.filePath("test.c");
    write(testC, R"(#include "iec_std_lib.h"
#include "POUS.h"
TIME __CURRENT_TIME; BOOL __DEBUG = 0;
extern void config_init__(void); extern void config_run__(unsigned long);
extern MAIN RESOURCE1__MAIN_INSTANCE;
int main(void) {
 config_init__();
 RESOURCE1__MAIN_INSTANCE.X.value = 1;
 RESOURCE1__MAIN_INSTANCE.Z.value = 0;
 config_run__(0);
 if (!RESOURCE1__MAIN_INSTANCE.Y.value) return 1;
 RESOURCE1__MAIN_INSTANCE.Z.value = 1;
 config_run__(1);
 if (RESOURCE1__MAIN_INSTANCE.Y.value) return 2;
 config_run__(2);
 return RESOURCE1__MAIN_INSTANCE.Y.value ? 0 : 3;
})");
    const auto binary = dir.filePath("program");
    QCOMPARE(run("cc", {"-w", "-I", matiec + "/lib/C", "-I", dir.path(), testC,
        dir.filePath("config.c"), dir.filePath("resource1.c"), "-lm", "-o", binary}), QByteArray());
    QCOMPARE(run(binary, {}), QByteArray());

    // Also execute a newly drawn function graph, rather than only imported LD.
    ProjectModel fbd; auto* program = fbd.addPou("main", PouType::Program, PouLanguage::FBD);
    program->variables = {{"X", "Local", "INT", "1", ""}, {"Result", "Local", "INT", "", ""}};
    PlcOpenViewer graph; graph.initEmpty("FBD");
    graph.addFunctionBlock("ADD", QPointF(300, 100));
    auto* add = item<FunctionBlockItem>(graph); QVERIFY(add); QVERIFY(add->instanceName().isEmpty());
    graph.setPou(program);
    auto box = [&](const QString& expression, EditorMode mode, QPointF position) {
        graph.setMode(mode);
        QTimer::singleShot(0, [expression] {
            auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            if (!dialog) qFatal("Missing variable box dialog");
            dialog->setTextValue(expression);
            dialog->accept();
        });
        mouse(graph, QEvent::GraphicsSceneMousePress, position);
        for (auto* gi : graph.items())
            if (auto* v = dynamic_cast<VarBoxItem*>(gi); v && v->pos() == position) return v;
        return static_cast<VarBoxItem*>(nullptr);
    };
    auto* a = box("X", Mode_AddInputVar, {0, 100});
    auto* b = box("INT#1", Mode_AddInputVar, {0, 240});
    auto* alias = box("X", Mode_AddOutputVar, {600, 100});
    auto* result = box("Result", Mode_AddOutputVar, {600, 240});
    QVERIFY(a && b && alias && result);
    QCOMPARE(b->expression(), QString("INT#1"));
    auto connectPorts = [&](QPointF from, QPointF to) {
        graph.setMode(Mode_AddWire);
        mouse(graph, QEvent::GraphicsSceneMousePress, from);
        mouse(graph, QEvent::GraphicsSceneMousePress, to);
        mouse(graph, QEvent::GraphicsSceneMousePress, {}, Qt::RightButton);
    };
    connectPorts(a->rightPort(), add->inputPortPos(add->inputPortIndex("IN1")));
    const int history = graph.undoStack()->count();
    connectPorts(b->rightPort(), add->inputPortPos(add->inputPortIndex("IN1")));
    QCOMPARE(graph.undoStack()->count(), history);
    connectPorts(b->rightPort(), add->inputPortPos(add->inputPortIndex("IN2")));
    connectPorts(add->outputPortPos(add->outputPortIndex("OUT")), alias->leftPort());
    connectPorts(add->outputPortPos(add->outputPortIndex("OUT")), result->leftPort());
    graph.undoStack()->undo(); graph.undoStack()->redo();
    program->graphicalXml = graph.toXmlString();
    QCOMPARE(body(graph).elementsByTagName("connection").count(), 4);
    const auto fbdPath = dir.filePath("fbd.tizi"); QVERIFY(fbd.saveToFile(fbdPath));
    const auto fbdSt = StGenerator::fromFile(fbdPath); QVERIFY(!fbdSt.isEmpty());
    ProjectModel reloaded; QVERIFY(reloaded.loadFromFile(fbdPath));
    PlcOpenViewer reopened; reopened.loadFromXmlString(reloaded.findPou("main")->graphicalXml);
    reloaded.findPou("main")->graphicalXml = reopened.toXmlString();
    QVERIFY(reloaded.saveToFile(fbdPath));
    QCOMPARE(StGenerator::fromFile(fbdPath), fbdSt);
    write(stFile, fbdSt.toUtf8());
    QCOMPARE(run(matiec + "/iec2c", {"-p", "-i", "-I", matiec + "/lib", "-T", dir.path(), stFile}), QByteArray());
    write(testC, R"(#include "iec_std_lib.h"
#include "POUS.h"
TIME __CURRENT_TIME;
BOOL __DEBUG = 0;
extern void config_init__(void);
extern void config_run__(unsigned long tick);
extern MAIN RESOURCE1__MAIN_INSTANCE;
int main(void) {
 config_init__(); config_run__(0);
 if (RESOURCE1__MAIN_INSTANCE.X.value != 2 || RESOURCE1__MAIN_INSTANCE.RESULT.value != 2) return 1;
 config_run__(1);
 return RESOURCE1__MAIN_INSTANCE.X.value == 3 && RESOURCE1__MAIN_INSTANCE.RESULT.value == 3 ? 0 : 2;
}
)");
    QCOMPARE(run("cc", {"-w", "-I", matiec + "/lib/C", "-I", dir.path(), testC,
        dir.filePath("config.c"), dir.filePath("resource1.c"), "-lm", "-o", binary}), QByteArray());
    QCOMPARE(run(binary, {}), QByteArray());
}

void EditorPersistenceTest::savedCoilChainExecutes_data()
{
    QTest::addColumn<QString>("storage");
    QTest::addColumn<bool>("negated");
    QTest::addColumn<int>("first");
    QTest::addColumn<int>("second");
    QTest::newRow("normal") << QString("none") << false << 1 << 0;
    QTest::newRow("negated") << QString("none") << true << 0 << 1;
    QTest::newRow("set") << QString("set") << false << 1 << 1;
    QTest::newRow("reset") << QString("reset") << false << 0 << 0;
}

void EditorPersistenceTest::savedCoilChainExecutes()
{
    QFETCH(QString, storage); QFETCH(bool, negated); QFETCH(int, first); QFETCH(int, second);
    QTemporaryDir dir; QVERIFY(dir.isValid());
    ProjectModel project; auto* main = project.addPou("main", PouType::Program, PouLanguage::LD);
    main->variables = {{"A", "Local", "BOOL", "TRUE", ""}, {"Y", "Local", "BOOL", "TRUE", ""},
        {"Z", "Local", "BOOL", "FALSE", ""}, {"W", "Local", "BOOL", "FALSE", ""}};
    PlcOpenViewer scene;
    scene.loadFromXmlString(QString(R"(LD
<LD><contact localId="1"><position x="100" y="100"/><variable>A</variable><connectionPointIn/><connectionPointOut/></contact>
<coil localId="2" storage="%1" negated="%2"><position x="200" y="100"/><variable>Y</variable><connectionPointIn><connection refLocalId="1"/></connectionPointIn><connectionPointOut/></coil>
<coil localId="3"><position x="300" y="100"/><variable>Z</variable><connectionPointIn><connection refLocalId="2"/></connectionPointIn><connectionPointOut/></coil>
<coil localId="4"><position x="300" y="200"/><variable>W</variable><connectionPointIn><connection refLocalId="2"/></connectionPointIn><connectionPointOut/></coil></LD>)").arg(storage, negated ? "true" : "false"));
    scene.startRung(1);
    QCOMPARE(body(scene).elementsByTagName("connection").count(), 4);
    main->graphicalXml = scene.toXmlString();
    const auto path = dir.filePath("coils.tizi"); QVERIFY(project.saveToFile(path));
    const auto st = StGenerator::fromFile(path); QVERIFY(!st.isEmpty());
    ProjectModel reloaded; QVERIFY(reloaded.loadFromFile(path));
    PlcOpenViewer reopened; reopened.loadFromXmlString(reloaded.findPou("main")->graphicalXml);
    QCOMPARE(body(reopened).elementsByTagName("connection").count(), 4);
    reloaded.findPou("main")->graphicalXml = reopened.toXmlString();
    QVERIFY(reloaded.saveToFile(path));
    QCOMPARE(StGenerator::fromFile(path), st);
    write(dir.filePath("program.st"), st.toUtf8());
    auto run = [](const QString& program, const QStringList& args) {
        QProcess proc; proc.start(program, args);
        if (!proc.waitForStarted() || !proc.waitForFinished(30000)) return QByteArray("process timeout");
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode())
            return QByteArray("exit=") + QByteArray::number(proc.exitCode()) + proc.readAllStandardError();
        return QByteArray();
    };
    const QString matiec = MATIEC_DIR;
    QCOMPARE(run(matiec + "/iec2c", {"-p", "-i", "-I", matiec + "/lib", "-T", dir.path(), dir.filePath("program.st")}), QByteArray());
    write(dir.filePath("test.c"), QString(R"(#include "iec_std_lib.h"
#include "POUS.h"
TIME __CURRENT_TIME; BOOL __DEBUG = 0;
extern MAIN RESOURCE1__MAIN_INSTANCE;
extern void config_init__(void); extern void config_run__(unsigned long);
#define V(n) RESOURCE1__MAIN_INSTANCE.n.value
int main(void) {
 config_init__(); config_run__(0);
 if (V(Y) != %1 || !V(Z) || !V(W)) return 1;
 V(A) = 0; config_run__(1);
 if (V(Y) != %2 || V(Z) || V(W)) return 2;
 config_run__(2);
 return V(Y) == %2 && !V(Z) && !V(W) ? 0 : 3;
})").arg(first).arg(second).toUtf8());
    const auto binary = dir.filePath("program");
    QCOMPARE(run("cc", {"-w", "-I", matiec + "/lib/C", "-I", dir.path(), dir.filePath("test.c"),
        dir.filePath("config.c"), dir.filePath("resource1.c"), "-lm", "-o", binary}), QByteArray());
    QCOMPARE(run(binary, {}), QByteArray());
}

void EditorPersistenceTest::canvasSnapping()
{
    PlcOpenViewer scene; scene.loadFromXmlString(ldBody());
    auto* source = item<ContactItem>(scene,1);
    auto* wire = item<WireItem>(scene);
    QVERIFY(source && wire);
    LadderView view; view.setScene(&scene); view.resize(900,650); view.show();
    auto drag = [&](QPointF at, QPointF by) {
        QTest::mousePress(view.viewport(),Qt::LeftButton,Qt::NoModifier,view.mapFromScene(at));
        QTest::mouseMove(view.viewport(),view.mapFromScene(at+by));
        QTest::mouseRelease(view.viewport(),Qt::LeftButton,Qt::NoModifier,view.mapFromScene(at+by));
    };
    const auto start = source->pos();
    for (qreal zoom : {.5,1.,2.}) {
        view.resetTransform(); view.scale(zoom,zoom); view.centerOn(330,220);
        QCoreApplication::processEvents();
        drag(start+QPointF(30,20),{0,4});
        QCOMPARE(source->pos(),start+QPointF(0,5));
        QCOMPARE(wire->path().pointAtPercent(0),source->rightPort());
        scene.undoStack()->undo();
        QCOMPARE(source->pos(),start);
        const auto mid = wire->path().pointAtPercent(.5);
        drag(mid,{0,4});
        const auto points = WireGeometry::points(wire->path());
        QCOMPARE(points.size(),4);
        QCOMPARE(points[1].y(),mid.y()+5);
        QCOMPARE(points[2].y(),mid.y()+5);
        scene.undoStack()->undo();
    }

    // The second block pin is not on a multiple of five. Snap to its real axis.
    scene.initEmpty("FBD");
    scene.addFunctionBlock("ADD",{400,100});
    auto* block = item<FunctionBlockItem>(scene); QVERIFY(block && block->inputCount() >= 2);
    const auto pin = block->inputPortPos(1);
    QVERIFY(qRound(pin.y()) % 5);
    auto* input = new VarBoxItem("X", VarBoxItem::InVar);
    input->setData(0,20001); input->setPos(180.25,100.75);
    scene.undoStack()->push(new AddItemCmd(&scene,input,"Input"));
    const auto old = input->pos();
    scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,input->rightPort());
    mouse(scene,QEvent::GraphicsSceneMousePress,pin);
    scene.setMode(Mode_Select);
    view.resetTransform(); view.centerOn(330,160); QCoreApplication::processEvents();
    drag(old+QPointF(40,15),{0,pin.y()-input->rightPort().y()+1});
    QCOMPARE(input->rightPort().y(),pin.y());
    QCOMPARE(input->pos().x(),old.x());
    QCOMPARE(item<WireItem>(scene)->path().elementCount(),2);
    scene.undoStack()->undo(); QCOMPARE(input->pos(),old);
    scene.clearSelection(); input->setSelected(true); block->setSelected(true);
    const auto spacing = block->pos()-input->pos();
    drag(old+QPointF(40,15),{10,15});
    QVERIFY(input->pos() != old);
    QCOMPARE(block->pos()-input->pos(),spacing);
    scene.undoStack()->undo(); QCOMPARE(input->pos(),old);
}

void EditorPersistenceTest::wireObstacles()
{
    PlcOpenViewer scene; scene.loadFromXmlString(ldBody());
    auto* wire = item<WireItem>(scene); QVERIFY(wire);
    auto* blocker = item<ContactItem>(scene,3); QVERIFY(blocker);
    const auto clear = wire->path();
    auto avoids = [](const QPainterPath& path, QRectF box) {
        const auto points = WireGeometry::points(path);
        for (int i=1; i<points.size(); ++i) {
            const auto a = points[i-1], b = points[i];
            if (a.x()!=b.x() && a.y()!=b.y()) return false;
            if (QRectF(a,b).normalized().adjusted(-1,-1,1,1).intersects(box)) return false;
        }
        return true;
    };
    const auto before = blocker->pos();
    scene.undoStack()->push(new MoveItemsCmd({{blocker,before,{300,200}}},"Obstruct"));
    const auto detour = wire->path();
    QVERIFY(detour.elementCount() >= 4);
    QVERIFY(avoids(detour,blocker->sceneBoundingRect()));
    QCOMPARE(detour.pointAtPercent(0),clear.pointAtPercent(0));
    QCOMPARE(detour.currentPosition(),clear.currentPosition());
    PlcOpenViewer loaded; loaded.loadFromXmlString(scene.toXmlString());
    QCOMPARE(item<WireItem>(loaded)->path(),detour);
    scene.undoStack()->undo(); QCOMPARE(wire->path(),clear);
    scene.undoStack()->redo(); QCOMPARE(wire->path(),detour);
    scene.undoStack()->push(new DeleteItemsCmd(&scene,{blocker},"Remove obstacle"));
    QCOMPARE(wire->path(),clear);
    scene.undoStack()->undo(); QCOMPARE(wire->path(),detour);

    // The preview, new connection, and persisted path must agree.
    scene.undoStack()->push(new DeleteItemsCmd(&scene,{wire},"Delete wire"));
    scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,clear.pointAtPercent(0));
    mouse(scene,QEvent::GraphicsSceneMouseMove,clear.currentPosition());
    QCOMPARE(item<WireItem>(scene)->path(),detour);
    mouse(scene,QEvent::GraphicsSceneMousePress,clear.currentPosition());
    wire = item<WireItem>(scene);
    QCOMPARE(wire->path(),detour);
    QCOMPARE(body(scene).elementsByTagName("connection").count(),1);
    // Move an additional obstacle into the first detour.
    auto* extra = new VarBoxItem("X",VarBoxItem::InVar);
    extra->setData(0,20002); extra->setPos(280,detour.boundingRect().bottom()-8);
    scene.undoStack()->push(new AddItemCmd(&scene,extra,"Obstacle"));
    QVERIFY(avoids(wire->path(),extra->sceneBoundingRect()));
    QVERIFY(avoids(wire->path(),blocker->sceneBoundingRect()));
    extra->setPos(280,500);
    QCOMPARE(wire->path(),detour);
    blocker->setPos(before);
    QCOMPARE(wire->path(),clear);

    // Vertical SFC connections leave the step below and enter the transition above.
    scene.initEmpty("SFC");
    scene.addSfcItem("step",{100,20});
    auto* step = item<SfcItem>(scene); QVERIFY(step);
    scene.addSfcItem("transition",{140,380});
    auto* transition = item<SfcItem>(scene);
    QVERIFY(transition && transition != step);
    const auto out = step->port("out:0",true), in = transition->port("in:0",false);
    QCOMPARE(out.x(),in.x());
    scene.addSfcItem("step",{100,175});
    auto* middle = item<SfcItem>(scene); QVERIFY(middle && middle != step);
    scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,out);
    mouse(scene,QEvent::GraphicsSceneMousePress,in);
    wire = item<WireItem>(scene); QVERIFY(wire);
    const auto vertical = WireGeometry::points(wire->path());
    QVERIFY(vertical.size() >= 4);
    QCOMPARE(vertical.first(),out); QCOMPARE(vertical.last(),in);
    QCOMPARE(vertical[1].x(),out.x()); QVERIFY(vertical[1].y()>out.y());
    QCOMPARE(vertical[vertical.size()-2].x(),in.x());
    QVERIFY(avoids(wire->path(),middle->sceneBoundingRect()));
    loaded.loadFromXmlString(scene.toXmlString());
    QCOMPARE(item<WireItem>(loaded)->path(),wire->path());
}

void EditorPersistenceTest::textHighlighting()
{
    MainWindow window; window.show();
    window.openPouTab(window.m_project->findPou("CounterST"));
    QVERIFY(window.m_mdiArea->activeSubWindow());
    auto* st = window.m_mdiArea->activeSubWindow()->findChild<QPlainTextEdit*>("stEditor");
    QVERIFY(st);
    st->setPlainText("IF start THEN value := Scale (Sensor_1, T#50ms); END_IF;\n"
                     "text := '(* // $\' ok'; // (* ignored\n"
                     "value := %IX0.1; (* Scale(\n"
                     "start *) value := 16#FF;");
    auto format = [](QPlainTextEdit* edit, int line, const QString& token) {
        const auto block = edit->document()->findBlockByNumber(line);
        const int pos = block.text().indexOf(token);
        for (const auto& range : block.layout()->formats())
            if (range.start <= pos && pos < range.start+range.length) return range.format;
        return QTextCharFormat{};
    };
    auto color = [&](QPlainTextEdit* edit, int line, const QString& token) {
        return format(edit,line,token).foreground().color();
    };
    const auto variable = color(st,0,"start"), function = color(st,0,"Scale"), keyword = color(st,0,"IF");
    QVERIFY(variable != function && function != keyword && variable != keyword);
    QCOMPARE(color(st,0,"Sensor_1"),variable);
    QCOMPARE(color(st,2,"%IX"),variable);
    QCOMPARE(color(st,3,"value"),variable);
    QCOMPARE(color(st,0,"50ms"),color(st,3,"FF"));
    QVERIFY(!format(st,1,"//").fontItalic());
    QVERIFY(format(st,1,"ignored").fontItalic());
    QVERIFY(format(st,3,"start").fontItalic());
    window.openPouTab(window.m_project->findPou("CounterIL"));
    QVERIFY(window.m_mdiArea->activeSubWindow());
    auto* il = window.m_mdiArea->activeSubWindow()->findChild<QPlainTextEdit*>("stEditor");
    QVERIFY(il && il != st);
    il->setPlainText("Loop: ld Sensor_1\nCALC RunPump(IN := Sensor_1)\nJMPCN Loop\nST Out\nABS value");
    QCOMPARE(color(il,0,"ld"),keyword);
    QCOMPARE(color(il,0,"Sensor_1"),variable);
    QCOMPARE(color(il,0,"Loop"),color(il,2,"Loop"));
    QCOMPARE(color(il,1,"RunPump"),function);
    QCOMPARE(color(il,3,"ST"),keyword);
    QCOMPARE(color(il,3,"Out"),variable);
    QCOMPARE(color(il,4,"ABS"),function);
    window.m_project->clearDirty();
    window.applyTheme(":/dark_theme.qss");
    QVERIFY(color(st,0,"start") != variable);
    QCOMPARE(color(st,0,"start"),color(il,3,"Out"));
    QVERIFY(color(il,1,"RunPump") != function);
    QVERIFY(!window.m_project->isDirty());
    window.applyTheme(":/light_theme.qss");
    QCOMPARE(color(st,0,"start"),variable);
}

void EditorPersistenceTest::wireRouteEditing()
{
    PlcOpenViewer scene; scene.initEmpty("FBD");
    scene.addFunctionBlock("ADD", QPointF(300,100));
    auto* source = item<FunctionBlockItem>(scene); QVERIFY(source);
    auto* target = new VarBoxItem("Result", VarBoxItem::OutVar);
    target->setData(0,20000); target->setPos(900,300);
    scene.undoStack()->push(new AddItemCmd(&scene,target,"Output"));
    const auto src = source->outputPortPos(source->outputPortIndex("OUT")), dst = target->leftPort();
    QVERIFY(qRound(src.y()) % LadderScene::GridSize != 0); // Exact hit off-grid.
    scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,src);
    mouse(scene,QEvent::GraphicsSceneMousePress,{600,500});
    mouse(scene,QEvent::GraphicsSceneMousePress,{760,420});
    mouse(scene,QEvent::GraphicsSceneMousePress,dst);
    QCOMPARE(body(scene).elementsByTagName("connection").count(),1); // No right-click required.
    auto* wire = item<WireItem>(scene); QVERIFY(wire);
    const auto original = wire->path();
    auto points = WireGeometry::points(original);
    QCOMPARE(points.first(),src); QCOMPARE(points.last(),dst);
    QVERIFY(points.contains(QPointF(600,500))); QVERIFY(points.contains(QPointF(760,420)));
    QCoreApplication::processEvents(); QCOMPARE(wire->path(),original);
    scene.setMode(Mode_Select); wire->setSelected(true);
    auto orthogonal = [](const QPainterPath& path) {
        auto pts = WireGeometry::points(path);
        for (int i=1; i<pts.size(); ++i)
            if (qAbs(pts[i].x()-pts[i-1].x())>.01 && qAbs(pts[i].y()-pts[i-1].y())>.01) return false;
        return true;
    };
    // Every segment, including terminal segments, is independently editable.
    for (int i=0; i+1<points.size(); ++i) {
        const auto midpoint = (points[i]+points[i+1])/2;
        const bool horizontal = qAbs(points[i].y()-points[i+1].y())<.01;
        const auto end = midpoint+(horizontal ? QPointF(0,40) : QPointF(40,0));
        const int count = scene.undoStack()->count();
        mouse(scene,QEvent::GraphicsSceneMousePress,midpoint);
        mouse(scene,QEvent::GraphicsSceneMouseRelease,midpoint);
        QCOMPARE(scene.undoStack()->count(),count); QCOMPARE(wire->path(),original);
        mouse(scene,QEvent::GraphicsSceneMousePress,midpoint);
        mouse(scene,QEvent::GraphicsSceneMouseMove,end);
        mouse(scene,QEvent::GraphicsSceneMouseRelease,end);
        QVERIFY(wire->path()!=original); QVERIFY(orthogonal(wire->path()));
        QCOMPARE(wire->path().pointAtPercent(0),src); QCOMPARE(wire->path().currentPosition(),dst);
        const auto edited = wire->path();
        PlcOpenViewer loaded; loaded.loadFromXmlString(scene.toXmlString());
        QCOMPARE(item<WireItem>(loaded)->path(),edited);
        scene.undoStack()->undo(); QCOMPARE(wire->path(),original);
        scene.undoStack()->redo(); QCOMPARE(wire->path(),edited);
        scene.undoStack()->undo();
    }
    // Drag each corner; neighboring legs remain orthogonal and ports stay fixed.
    for (int i=1; i+1<points.size(); ++i) {
        mouse(scene,QEvent::GraphicsSceneMousePress,points[i]);
        mouse(scene,QEvent::GraphicsSceneMouseRelease,points[i]+QPointF(40,40));
        QVERIFY(wire->path()!=original); QVERIFY(orthogonal(wire->path()));
        QCOMPARE(wire->path().pointAtPercent(0),src); QCOMPARE(wire->path().currentPosition(),dst);
        scene.undoStack()->undo(); QCOMPARE(wire->path(),original);
    }
    // Escape discards a preview without a dirty signal or an undo entry.
    QSignalSpy dirty(&scene,&LadderScene::contentChanged);
    const auto savedBeforeDrag = scene.toXmlString();
    const auto midpoint = (points[2]+points[3])/2;
    mouse(scene,QEvent::GraphicsSceneMousePress,midpoint);
    mouse(scene,QEvent::GraphicsSceneMouseMove,midpoint+QPointF(0,40));
    QVERIFY(wire->path()!=original);
    QCOMPARE(scene.toXmlString(),savedBeforeDrag); // Saving cannot commit a preview.
    QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);
    QApplication::sendEvent(&scene,&escape);
    QCOMPARE(wire->path(),original); QCOMPARE(dirty.count(),0);
    // Moving an item and undoing restores every original bend, not just endpoints.
    const auto oldPos = source->pos();
    scene.undoStack()->push(new MoveItemsCmd({{source,oldPos,oldPos+QPointF(40,40)}},"Move"));
    const auto moved = WireGeometry::points(wire->path());
    for (int i=2; i+2<points.size(); ++i) QCOMPARE(moved[i],points[i]);
    QVERIFY(orthogonal(wire->path()));
    scene.undoStack()->undo(); QCOMPARE(wire->path(),original);
    // Menus add a local detour and explicitly reset routing, both undoable.
    auto menuAction = [&](const QString& text, QPointF pos) {
        QTimer::singleShot(0,[text] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) qFatal("Expected wire context menu");
            for (auto* action : menu->actions()) if (action->text() == text) {
                QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionGeometry(action).center()); return;
            }
            qFatal("Expected wire context action");
        });
        QGraphicsSceneContextMenuEvent event(QEvent::GraphicsSceneContextMenu);
        event.setScenePos(pos); event.setScreenPos({100,100});
        QApplication::sendEvent(&scene,&event);
    };
    menuAction(QStringLiteral("Add Wire Detour"),midpoint);
    QVERIFY(wire->path().elementCount()>original.elementCount()); QVERIFY(orthogonal(wire->path()));
    scene.undoStack()->undo(); QCOMPARE(wire->path(),original);
    menuAction(QStringLiteral("Reset Wire Route"),midpoint);
    QVERIFY(wire->path()!=original);
    scene.undoStack()->undo(); QCOMPARE(wire->path(),original);
    // Multi-item moves translate the entire route; undo is exact.
    const auto targetPos = target->pos();
    scene.undoStack()->push(new MoveItemsCmd({{source,oldPos,oldPos+QPointF(40,40)},
        {target,targetPos,targetPos+QPointF(40,40)}},"Move both"));
    const auto translated = WireGeometry::points(wire->path());
    for (int i=0; i<points.size(); ++i) QCOMPARE(translated[i],points[i]+QPointF(40,40));
    scene.undoStack()->undo(); QCOMPARE(wire->path(),original);
}

void EditorPersistenceTest::wireDrawingGestures()
{
    PlcOpenViewer scene; scene.loadFromXmlString(ldBody());
    auto* wire = item<WireItem>(scene); QVERIFY(wire);
    scene.undoStack()->push(new DeleteItemsCmd(&scene,{wire},"Delete"));
    auto* source = item<ContactItem>(scene,1); auto* target = item<CoilItem>(scene,2);
    const auto src=source->rightPort(), dst=target->leftPort();
    LadderView view; view.setScene(&scene); view.resize(1000,700); view.show();
    connect(&scene,&LadderScene::modeChanged,&view,&LadderView::onModeChanged);
    auto key = [&](int k) { QKeyEvent event(QEvent::KeyPress,k,Qt::NoModifier); QApplication::sendEvent(&scene,&event); };
    scene.setMode(Mode_AddWire); view.centerOn((src+dst)/2); QCoreApplication::processEvents();
    QTest::mouseClick(view.viewport(),Qt::MiddleButton,Qt::NoModifier,view.mapFromScene(src));
    QTest::mouseClick(view.viewport(),Qt::LeftButton,Qt::NoModifier,view.mapFromScene(dst));
    QCOMPARE(body(scene).elementsByTagName("connection").count(),0); // Pan never starts a wire.
    key(Qt::Key_Escape);
    // Hit radius is in screen pixels, not scene units, at multiple zoom levels.
    for (qreal zoom : {.5,1.,2.}) {
        view.resetTransform(); view.scale(zoom,zoom); view.centerOn((src+dst)/2);
        scene.setMode(Mode_AddWire); QCoreApplication::processEvents();
        QTest::mouseClick(view.viewport(),Qt::LeftButton,Qt::NoModifier,view.mapFromScene(src)+QPoint(0,6));
        QTest::mouseClick(view.viewport(),Qt::LeftButton,Qt::NoModifier,view.mapFromScene(dst)+QPoint(0,6));
        QCOMPARE(body(scene).elementsByTagName("connection").count(),1);
        auto* current = item<WireItem>(scene); QVERIFY(current);
        QCOMPARE(current->path().pointAtPercent(0),src); QCOMPARE(current->path().currentPosition(),dst);
        scene.undoStack()->undo(); QCOMPARE(body(scene).elementsByTagName("connection").count(),0);
    }
    scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,src);
    mouse(scene,QEvent::GraphicsSceneMousePress,{600,500});
    key(Qt::Key_Backspace); key(Qt::Key_Space);
    mouse(scene,QEvent::GraphicsSceneMousePress,{600,400});
    mouse(scene,QEvent::GraphicsSceneMousePress,dst);
    auto* current = item<WireItem>(scene); QVERIFY(current);
    auto points = WireGeometry::points(current->path());
    QVERIFY(points.contains(QPointF(src.x()+20,400))); // Space chose vertical first after port stub.
    QVERIFY(!points.contains(QPointF(600,500))); // Backspace removed that waypoint.
    for (int i=1; i+1<points.size(); ++i) {
        const auto a = points[i]-points[i-1], b = points[i+1]-points[i];
        QVERIFY(QPointF::dotProduct(a,b) >= 0); // Finishing must not retrace the last segment.
    }
    const int count = scene.undoStack()->count();
    mouse(scene,QEvent::GraphicsSceneMousePress,src);
    mouse(scene,QEvent::GraphicsSceneMousePress,{800,600});
    key(Qt::Key_Escape);
    QCOMPARE(scene.undoStack()->count(),count);
    QCOMPARE(body(scene).elementsByTagName("connection").count(),1);
    // Mode switching also cancels the draft; beginning again never uses old bends.
    mouse(scene,QEvent::GraphicsSceneMousePress,src);
    scene.setMode(Mode_Select); scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,dst);
    key(Qt::Key_Escape);
    QCOMPARE(body(scene).elementsByTagName("connection").count(),1);
    scene.setMode(Mode_Select); current->setSelected(true);
    // Save an offscreen preview for human inspection of handles and route.
    view.resetTransform(); view.centerOn(450,350); QCoreApplication::processEvents();
    view.grab().save("/tmp/openplc-wire-editor.png");
}

void EditorPersistenceTest::xcodeBuild()
{
    const QString output=qEnvironmentVariable("TIZI_XCODE_OUTPUT");
    if(output.isEmpty()) QSKIP("XCODE build regression runs through verify_xcode_pipeline.sh");
    QDir().mkpath(output); QJsonObject artifacts;
    const QString source=TIZI_TEST_SOURCE_DIR;
    QStringList cases{"ST","LD","FBD","SFC","IO"};
    if(qEnvironmentVariableIsSet("TIZI_XCODE_PROJECT")) cases<<"Custom";
    for(const auto& name : cases) {
        ProjectModel project;
        if(name=="Custom") QVERIFY(project.loadFromFile(qEnvironmentVariable("TIZI_XCODE_PROJECT")));
        else if(name=="LD") QVERIFY(project.loadFromFile(source+"/tests/fixtures/native_ld_edge_scan.tizi"));
        else if(name=="FBD") QVERIFY(project.loadFromFile(source+"/tests/fixtures/native_fbd_fb_multi_output.tizi"));
        else if(name=="SFC") QVERIFY(project.loadFromFile(source+"/tests/first_steps/traffic.tizi"));
        else {
            auto* main=project.addPou("main",PouType::Program,PouLanguage::ST);
            main->variables={{"Count","Local","DINT","0",""}};
            main->code="Count := Count + 1;";
            if(name=="IO") {
                main->variables.append(VariableDecl{"Input","Local","BOOL","",""});
                main->variables.last().address="%IX0.0";
                main->variables.append(VariableDecl{"Output","Local","BOOL","",""});
                main->variables.last().address="%QX0.0";
                main->code+="\nOutput := Input AND (Count MOD 2 = 0);";
            }
        }
        project.projectName="XcodeRegression_"+name;project.mode="XCODE";project.driver="linux";project.targetType="Linux";
        const auto file=output+"/"+name+".tizi";QVERIFY(project.saveToFile(file));
        MainWindow window;QVERIFY(window.m_projectManager->openProject(file));window.buildProject();
        write(output+"/"+name+".log",window.m_consoleEdit->toPlainText().toUtf8());
        QVERIFY2(!window.m_lastBuildOutput.isEmpty(),qPrintable(window.m_consoleEdit->toPlainText()));
        const auto image=read(window.m_lastBuildOutput);
        QVERIFY(image.size()>16);QCOMPARE(image.mid(8,8),QByteArray::fromHex("0061736d01000000"));
        artifacts[name]=QFileInfo(window.m_lastBuildOutput).absolutePath();
        if(name=="IO") {
            // Unsupported addresses fail explicitly, never build an unbound I/O variable.
            auto* main=window.m_project->findPou("main");
            window.closeAllPouTabs();main->variables.last().address="%QX0.9";
            window.m_project->markDirty();window.buildProject();
            QVERIFY(window.m_lastBuildOutput.isEmpty());QVERIFY(window.m_consoleEdit->toPlainText().contains("out of target range"));
            main->variables.last().address="%QX0.0";window.m_project->markDirty();window.buildProject();
            QVERIFY2(!window.m_lastBuildOutput.isEmpty(),qPrintable(window.m_consoleEdit->toPlainText()));
        }
        if(name=="ST") {
            const auto previousImage = window.m_lastBuildOutput;
            window.m_project->driver="lpc824";window.m_project->targetType="Embedded";window.m_project->markDirty();window.buildProject();
            QVERIFY(window.m_lastBuildOutput.isEmpty());QVERIFY(window.m_consoleEdit->toPlainText().contains("does not support XCODE"));
            QVERIFY(!QFileInfo::exists(previousImage));
            // Export a fresh image for the external pipeline after the negative test.
            window.m_project->driver = "linux";
            window.m_project->targetType = "Linux";
            window.m_project->markDirty();
            window.buildProject();
            QCOMPARE(window.m_lastBuildOutput, previousImage);
        }
    }
    if(!QStandardPaths::findExecutable("arm-none-eabi-gcc").isEmpty()) {
        ProjectModel native;native.projectName="DebugNativeArm";native.driver="lpc824";native.targetType="Embedded";
        auto* main=native.addPou("main",PouType::Program,PouLanguage::ST);main->variables={{"Count","Local","DINT","0",""}};main->code="Count := Count + 1;";
        const QString path=output+"/native_arm.tizi";QVERIFY(native.saveToFile(path));
        MainWindow window;QVERIFY(window.m_projectManager->openProject(path));window.buildProject();
        write(output+"/native-arm.log",window.m_consoleEdit->toPlainText().toUtf8());
        QVERIFY2(!window.m_lastBuildOutput.isEmpty(),qPrintable(window.m_consoleEdit->toPlainText()));
        const auto image=read(window.m_lastBuildOutput);QCOMPARE(qFromLittleEndian<quint32>(image.constData()+4),quint32(2));QVERIFY(image.size()<=16384);
    }
    DownloadDialog download;
    QByteArray large(100001,'x');qToLittleEndian<quint32>(0x57415300,large.data());
    qToLittleEndian<quint32>(large.size()-8,large.data()+4);
    large.replace(8,8,QByteArray::fromHex("0061736d01000000"));
    download.setImageLimit(1048576);QVERIFY(download.validateBinary("test.xcode.bin",large));
    download.setAllowedModes(1);chooseMessage(QMessageBox::Ok);
    QVERIFY(!download.validateBinary("test.xcode.bin",large));
    download.setAllowedModes(3);download.setImageLimit(16384);chooseMessage(QMessageBox::Ok);
    QVERIFY(!download.validateBinary("test.xcode.bin",large));
    download.setImageLimit(1048576);large[8]='x';chooseMessage(QMessageBox::Ok);
    QVERIFY(!download.validateBinary("test.xcode.bin",large));
    write(output+"/artifacts.json",QJsonDocument(artifacts).toJson());
}

void EditorPersistenceTest::debugMultipleInstances()
{
    QTemporaryDir dir;QVERIFY(dir.isValid());
    const QByteArray xml=R"(<project><types><pous><pou name="counter" pouType="program"><interface><localVars><variable name="Count"><type><UINT/></type></variable></localVars><externalVars><variable name="Total"><type><DINT/></type></variable></externalVars></interface><body><ST><p>Count := Count + 1; Total := Total + 1;</p></ST></body></pou></pous></types><instances><configurations><configuration name="plant"><globalVars><variable name="Total"><type><DINT/></type></variable></globalVars><resource name="fast"><task name="cycle" interval="T#10ms"><pouInstance name="one" typeName="counter"/><pouInstance name="two" typeName="counter"/></task></resource><resource name="slow"><task name="cycle" interval="T#20ms"><pouInstance name="three" typeName="counter"/></task></resource></configuration></configurations></instances></project>)";
    for(const auto& mode:{QString("NCC"),QString("XCODE")}) {
        if(mode=="XCODE" && !QFile::exists(QString(TIZI_TEST_SOURCE_DIR)+"/tools/wasm/wasi-sdk/bin/clang"))continue;
        const auto path=dir.path()+"/"+mode+".xml";write(path,xml);ProjectModel project;QVERIFY(project.loadFromFile(path));project.projectName="multi";project.mode=mode;project.driver="linux";QVERIFY(project.saveToFile(path));
        QString logs;QMap<QString,SimDebugValue> values;SmartSimWidget sim(&project);
        connect(&sim,&SmartSimWidget::simulationEvent,&sim,[&](const auto& s){logs+=s+"\n";});
        connect(&sim,&SmartSimWidget::debugValuesChanged,&sim,[&](const auto& vars){values.clear();for(const auto& v:vars)values[v.name]=v;});
        QVERIFY2(sim.downloadProgram(),qPrintable(logs));QTRY_VERIFY2(values.contains("PLANT.TOTAL"),qPrintable(logs+values.keys().join(",")));
        sim.forceVariable("PLANT.FAST.ONE.COUNT",9);QVERIFY(sim.stepProgram());
        QTRY_COMPARE(values["PLANT.FAST.ONE.COUNT"].value.toInt(),9);
        QTRY_COMPARE(values["PLANT.FAST.TWO.COUNT"].value.toInt(),1);
        QTRY_COMPARE(values["PLANT.SLOW.THREE.COUNT"].value.toInt(),1);
        QTRY_COMPARE(values["PLANT.TOTAL"].value.toInt(),3);
        QVERIFY(sim.stepProgram());QTRY_COMPARE(values["PLANT.TOTAL"].value.toInt(),5);
        QCOMPARE(values["PLANT.SLOW.THREE.COUNT"].value.toInt(),1);
        sim.forceVariable("PLANT.TOTAL",10);QVERIFY(sim.stepProgram());QTRY_COMPARE(values["PLANT.TOTAL"].value.toInt(),10);
        QVERIFY(values["PLANT.TOTAL"].forced);
    }
}

void EditorPersistenceTest::smartSimRefresh()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("refresh.tizi");
    auto source = read(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_loops.tizi");
    QByteArray variables;
    for (int i = 0; i < 64; ++i)
        variables += "<var name='Local" + QByteArray::number(i) + "' class='Local' type='INT'/>";
    source.replace("</variables>", variables + "</variables>");
    write(path, source);
    MainWindow w;
    w.show();
    QVERIFY(w.m_projectManager->openProject(path));
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    QVERIFY(sim->stepProgram());
    const auto values = w.m_lastDebugValues;
    QVERIFY(values.size() >= 64);
    auto* table = w.m_debuggerTable;
    table->selectRow(3);
    const auto selected = w.selectedDebuggerVariable();
    QSignalSpy changed(table->model(), &QAbstractItemModel::dataChanged);
    w.updateDebuggerValues(values);
    QVERIFY(changed.isEmpty());
    auto forced = values;
    forced[3].forced = true;
    w.updateDebuggerValues(forced);
    QVERIFY(!changed.isEmpty());
    QVERIFY(table->item(3, 2)->background().style() != Qt::NoBrush);
    w.updateDebuggerValues(values);
    QCOMPARE(table->item(3, 2)->background().style(), Qt::NoBrush);
    QCOMPARE(w.selectedDebuggerVariable(), selected);

    sim->setTraceVariables({"MAIN_INSTANCE.TOTAL"});
    QSignalSpy refreshes(sim, &SmartSimWidget::debugValuesChanged);
    QSignalSpy history(sim, &SmartSimWidget::traceUpdated);
    QVERIFY(sim->runProgram());
    // A blocked GUI event loop must not suspend the PLC scan clock.
    QThread::msleep(150);
    sim->pauseProgram();
    QVERIFY(!history.isEmpty());
    QVERIFY(history.last().first().toJsonArray().size() >= 5);
    QVERIFY(sim->runProgram());
    QTRY_VERIFY(history.size() >= 3);
    sim->pauseProgram();
    const auto trace = history.last().first().toJsonArray();
    QVERIFY(trace.size() > refreshes.size());
    for (int i = 0; i < trace.size(); ++i) {
        const auto sample = trace[i].toObject();
        QCOMPARE(sample["timeNs"].toString(), QString::number((i + 2) * 10000000LL));
        const auto variable = sample["vars"].toArray().first().toObject();
        QCOMPARE(variable["name"].toString(), QString("MAIN_INSTANCE.TOTAL"));
        QCOMPARE(variable["value"].toInt(), 10);
    }
    const int count = refreshes.size();
    QVERIFY(sim->stepProgram());
    QCOMPARE(refreshes.size(), count + 1);
    QCOMPARE(history.last().first().toJsonArray().size(), trace.size() + 1);
}

void EditorPersistenceTest::plcConnections()
{
    QTemporaryDir tmp;
    const auto file=tmp.filePath("plant.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR)+"/tests/fixtures/ucode_latch_st.tizi",file));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(file));
    const auto clean=qScopeGuard([] { for (const auto& p : PlcConnection::all()) p.remove(); });
    auto* manage=w.findChild<QAction*>("plcConnectionsAction");
    auto* props=w.findChild<QAction*>("resourcePropertiesAction");
    auto* menu=w.findChild<QMenu*>("plcMenu");
    QVERIFY(manage && props && menu);
    QCOMPARE(menu->actions().first()->objectName(),QString("plcOnlineAction"));
    QCOMPARE(menu->actions().indexOf(manage),menu->actions().indexOf(props)+1);
    QCOMPARE(props->shortcut(),QKeySequence("Alt+Return"));
    QVERIFY(!w.m_aTransfer->isEnabled());
    QVERIFY(UiLanguage::instance().select("zh_CN"));
    QCOMPARE(manage->text(),QString("连接…"));
    QCOMPARE(props->text(),QString("资源属性…"));
    QVERIFY(UiLanguage::instance().select("en"));
    auto modal=[]() {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) qFatal("Expected modal dialog");
        QTimer::singleShot(4000,dialog,&QDialog::reject);
        return dialog;
    };
    auto addConnection=[&](bool tcp) {
        QTimer::singleShot(0,[&] {
            auto* manager=modal();
            auto* table=manager->findChild<QTableWidget*>("plcList");
            QCOMPARE(table->item(table->rowCount()-1,0)->text(),QString("SmartSim"));
            QTimer::singleShot(0,[&] {
                auto* edit=modal();
                edit->findChild<QLineEdit*>("plcName")->setText(tcp ? "Line A" : "Line B");
                auto* settings=edit->findChild<QPushButton*>("plcSettingsButton");
                QVERIFY(!settings->isEnabled());
                QTimer::singleShot(0,[&] {
                    auto* dialog=modal();
                    auto* list=dialog->findChild<QListWidget*>("plcTransport");
                    QCOMPARE(list->count(),2);
                    list->setCurrentRow(tcp ? 0 : 1);
                    dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
                });
                edit->findChild<QPushButton*>("plcSelect")->click();
                QVERIFY(settings->isEnabled());
                QTimer::singleShot(0,[&] {
                    auto* dlg=modal();
                    auto* ok=dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
                    if (tcp) {
                        auto* host=dlg->findChild<QLineEdit*>("plcHost");
                        host->setText("192.168.9.999");
                        ok->click();
                        QVERIFY(!dlg->findChild<QLabel*>("plcSettingsError")->text().isEmpty());
                        host->setText("plc-a.local");
                        dlg->findChild<QSpinBox*>("plcTcpPort")->setValue(12345);
                    } else {
                        dlg->findChild<QComboBox*>("plcSerialPort")->setEditText("/dev/ttyCustom");
                        auto* baud=dlg->findChild<QComboBox*>("plcBaud");
                        baud->setCurrentIndex(baud->findData(38400));
                    }
                    ok->click();
                });
                settings->click();
                edit->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            });
            manager->findChild<QPushButton*>("plcAdd")->click();
            QCOMPARE(table->item(table->currentRow(),1)->text(),tcp ? "TCP" : "RS232");
            manager->reject();
        });
        manage->trigger();
    };
    addConnection(true);
    QCOMPARE(PlcConnection::all().size(),1);
    auto tcp=PlcConnection::all().first();
    QCOMPARE(tcp.uri(),QString("tcp://plc-a.local:12345"));
    QVERIFY(tcp.validationError(w.m_project).isEmpty());
    auto invalid=tcp;
    invalid.address="host:1234";
    QVERIFY(!invalid.validationError().isEmpty());
    invalid.address="[::1]";
    QCOMPARE(invalid.uri(),QString("tcp://[::1]:12345"));
    invalid.port=65536;
    QVERIFY(!invalid.validationError().isEmpty());
    invalid=tcp;
    invalid.driver="missing-driver";
    QVERIFY(!invalid.validationError().isEmpty());
    invalid=tcp;
    invalid.id.clear();
    invalid.name=" line a ";
    QVERIFY(!invalid.save().isEmpty());
    const QString token="test+&=?#% pass";
    QCOMPARE(PlcConnection::displayUri(tcp.uri(token)),tcp.uri());
    DownloadDialog download;
    download.setTargetUri(tcp.uri(token));
    QCOMPARE(download.m_token,token.toUtf8());
    QCOMPARE(download.m_hostEdit->text(),tcp.address);
    QCOMPARE(download.m_tcpPortSpin->value(),tcp.port);
    download.lockTarget();
    QVERIFY(!download.m_transportTabs->isEnabled());

    QVERIFY(tcp.driver.isEmpty());
    QTimer::singleShot(0,[&] {
        auto* dlg=modal();
        auto* driver=dlg->findChild<QComboBox*>("resourceHardware");
        auto* hardware=dlg->findChild<QLabel*>("plcHardware");
        auto* network=dlg->findChild<QComboBox*>("resourceConnection");
        auto* ok=dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        QCOMPARE(driver->currentData().toString(),QString("linux"));
        QVERIFY(hardware->text().contains("64 KiB"));
        QVERIFY(hardware->text().contains("8 KiB"));
        network->setCurrentIndex(network->findData(tcp.id));
        QVERIFY(ok->isEnabled());
        driver->setCurrentIndex(driver->findData("lpc824"));
        QVERIFY(!ok->isEnabled());
        for (auto text : {"Cortex-M0+","30 MHz","32 KiB","4 KiB","16128 B","arm-none-eabi-gcc"})
            QVERIFY2(hardware->text().contains(text),text);
        dlg->reject();
    });
    props->trigger();
    QVERIFY(!w.m_project->isDirty());
    QVERIFY(PlcConnection::preferred(w.m_project).isEmpty());
    addConnection(false);
    QCOMPARE(PlcConnection::all().size(),2);
    auto serial=PlcConnection::all().last();
    QCOMPARE(serial.uri(),QString("serial:///dev/ttyCustom?baud=38400"));
    download.setTargetUri(serial.uri());
    QCOMPARE(download.m_portCombo->currentText(),serial.address);
    QCOMPARE(download.m_baudCombo->currentData().toInt(),38400);
    serial.address="COM12";
    serial.legacy=true;
    download.setTargetUri(serial.uri());
    QCOMPARE(download.m_portCombo->currentText(),QString("COM12"));
    QVERIFY(download.m_legacy);
    serial.driver="lpc824";
    serial.baud=115200;
    QVERIFY(!serial.validationError(w.m_project).isEmpty());
    QVERIFY(serial.save().isEmpty());

    w.openProjectProperties();
    auto* selection=w.findChild<QComboBox*>("projectPlcConnection");
    QVERIFY(selection && selection->isEnabled());
    QTimer::singleShot(0,[&] {
        auto* dlg=modal();
        QTimer::singleShot(0,[&] {
            auto* manager=modal();
            manager->findChild<QTableWidget*>("plcList")->setCurrentCell(0,0);
            manager->findChild<QPushButton*>("plcConnect")->click();
        });
        dlg->findChild<QPushButton*>("resourceManage")->click();
        QCOMPARE(dlg->findChild<QComboBox*>("resourceConnection")->currentData().toString(),tcp.id);
        dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    });
    props->trigger();
    QCOMPARE(selection->currentData().toString(),tcp.id);
    QCOMPARE(PlcConnection::preferred(w.m_project),tcp.id);
    QVERIFY(!w.m_project->isDirty());
    QTimer::singleShot(0,[&] {
        auto* dlg=QApplication::activeModalWidget();
        auto* combo=dlg->findChild<QComboBox*>("plcTarget");
        QCOMPARE(combo->currentData().toString(),tcp.id);
        combo->setCurrentIndex(combo->findData(serial.id));
        auto* buttons=dlg->findChild<QDialogButtonBox*>();
        QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
        buttons->button(QDialogButtonBox::Cancel)->click();
    });
    w.m_aConnect->trigger();
    QCOMPARE(w.m_connState,PlcConnState::Disconnected);
    QTimer::singleShot(0,[] {
        auto* manager=QApplication::activeModalWidget();
        QTimer::singleShot(0,[] {
            auto* dlg=QApplication::activeModalWidget();
            dlg->findChild<QLineEdit*>("plcName")->setText("Line A renamed");
            QTimer::singleShot(0,[] {
                auto* settings=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                settings->findChild<QLineEdit*>("plcHost")->setText("wrong-host");
                settings->reject();
            });
            dlg->findChild<QPushButton*>("plcSettingsButton")->click();
            dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        });
        manager->findChild<QPushButton*>("plcEdit")->click();
        auto* table=manager->findChild<QTableWidget*>("plcList");
        QCOMPARE(table->item(table->currentRow(),0)->text(),QString("Line A renamed"));
        QCOMPARE(PlcConnection::all().first().address,QString("plc-a.local"));
        chooseMessage(QMessageBox::Yes);
        manager->findChild<QPushButton*>("plcRemove")->click();
        QCOMPARE(table->rowCount(),2);
        manager->close();
    });
    manage->trigger();
    QVERIFY(PlcConnection::preferred(w.m_project).isEmpty());
    QCOMPARE(selection->count(),3);
    selection->setCurrentIndex(selection->findData(serial.id));
    emit selection->activated(selection->currentIndex());
    QCOMPARE(selection->currentData().toString(),serial.id);
    QCOMPARE(PlcConnection::preferred(w.m_project),serial.id);
    QCOMPARE(w.m_project->driver,QString("lpc824"));
    QCOMPARE(w.m_project->targetType,QString("Embedded"));
    QCOMPARE(w.m_project->mode,QString("NCC"));
    QVERIFY(w.m_project->isDirty());
    QVERIFY(!read(file).contains("COM12"));
}

void EditorPersistenceTest::plcRuntimeConnections()
{
#ifndef Q_OS_LINUX
    QSKIP("Linux Runtime and pseudo-terminal integration");
#else
    const auto binary=qEnvironmentVariable("TIZI_RUNTIME_BIN");
    if (binary.isEmpty()) QSKIP("Set TIZI_RUNTIME_BIN for PLC connection integration");
    QTemporaryDir tmp;
    const auto file=tmp.filePath("station.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR)+"/tests/fixtures/ucode_latch_st.tizi",file));
    const auto clean=qScopeGuard([] { for (const auto& p : PlcConnection::all()) p.remove(); });
    QProcess bridge, runtime;
    const auto stop=qScopeGuard([&] {
        for (auto* process : {&runtime,&bridge}) {
            process->terminate();
            process->waitForFinished(3000);
        }
    });
    // Couple two actual serial endpoints without accessing any physical port.
    bridge.start("python3",{"-uc",R"PY(
import os, select, tty
a,b=os.openpty()
c,d=os.openpty()
tty.setraw(b)
tty.setraw(d)
print(os.ttyname(b),os.ttyname(d))
while True:
    for fd in select.select([a,c],[],[])[0]:
        os.write(c if fd==a else a,os.read(fd,4096))
)PY"});
    QVERIFY(bridge.waitForReadyRead(3000));
    const auto ports=QString::fromUtf8(bridge.readLine()).trimmed().split(' ');
    QCOMPARE(ports.size(),2);
    const QString token="LineA+&%23?=";
    auto env=QProcessEnvironment::systemEnvironment();
    env.insert("TIZI_ACCESS_TOKEN",token);
    runtime.setProcessEnvironment(env);
    runtime.start(binary,{"--port","0","--serial",ports.first(),"--baud","38400","--store",tmp.path()});
    QVERIFY2(runtime.waitForReadyRead(5000),runtime.readAllStandardError().constData());
    const auto addr=QRegularExpression("127.0.0.1:([0-9]+)").match(QString::fromUtf8(runtime.readAllStandardOutput()));
    QVERIFY(addr.hasMatch());
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(file));
    for (const auto& method : {QString("tcp"),QString("serial")}) {
        PlcConnection p;
        p.name=method+" test";
        p.driver="linux";
        p.transport=method;
        p.address=method=="tcp" ? "127.0.0.1" : ports.last();
        p.port=addr.captured(1).toInt();
        p.baud=38400;
        QVERIFY(p.save().isEmpty());
        QTimer::singleShot(0,[&] {
            auto* dlg=QApplication::activeModalWidget();
            auto* combo=dlg->findChild<QComboBox*>("plcTarget");
            combo->setCurrentIndex(combo->findData(p.id));
            dlg->findChild<QLineEdit*>("plcSessionToken")->setText(token);
            dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        });
        w.m_aConnect->trigger();
        QCOMPARE(w.m_connState,PlcConnState::Connecting);
        QVERIFY(!w.m_aConnect->isEnabled() && !w.m_aTransfer->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(w.m_deviceDebug->isConnected(),6000);
        QCOMPARE(w.m_connState,PlcConnState::Connected);
        QCOMPARE(w.m_uriLabel->text(),p.uri());
        QCOMPARE(PlcConnection::preferred(w.m_project),p.id);
        QVERIFY(!QSettings().value("plc/connections/"+p.id).toMap().contains("token"));
        QTimer::singleShot(0,[&] {
            auto* download=qobject_cast<DownloadDialog*>(QApplication::activeModalWidget());
            QVERIFY(download);
            QTimer::singleShot(2000,download,&QDialog::reject);
            QVERIFY(!download->m_transportTabs->isEnabled());
            QCOMPARE(download->m_token,token.toUtf8());
            if (method=="serial") {
                QCOMPARE(download->m_portCombo->currentText(),p.address);
                QCOMPARE(download->m_baudCombo->currentData().toInt(),p.baud);
            }
            download->reject();
        });
        w.downloadProject();
        QTRY_VERIFY_WITH_TIMEOUT(w.m_deviceDebug->isConnected(),6000);
        QCOMPARE(w.m_activePlc,p.id);
        chooseMessage(QMessageBox::Yes);
        w.m_aConnect->trigger();
        QCOMPARE(w.m_connState,PlcConnState::Disconnected);
        QVERIFY(w.m_plcUri.isEmpty());
    }
#endif
}

void EditorPersistenceTest::smartSimConnection()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    ProjectModel project;
    project.projectName="ConnectTest"; project.mode="NCC"; project.driver="linux";
    auto* main=project.addPou("main",PouType::Program,PouLanguage::ST);
    main->variables={{"Count","Local","DINT","0",""}};
    main->code="Count := Count + 1;";
    const auto path=dir.filePath("connect.tizi");
    QVERIFY(project.saveToFile(path));
    MainWindow window; window.show();
    QVERIFY(window.m_projectManager->openProject(path));
    auto* online=window.findChild<QAction*>("plcOnlineAction"); QVERIFY(online);
    auto* toolbar=window.findChild<QToolBar*>("mainToolBar"); QVERIFY(toolbar);
    auto* toggle=qobject_cast<QToolButton*>(toolbar->widgetForAction(window.m_aConnect)); QVERIFY(toggle);
    QCOMPARE(toggle->toolButtonStyle(),Qt::ToolButtonIconOnly);
    QCOMPARE(toggle->toolTip(),QString("Connect to PLC"));
    const auto connectIcon=toggle->icon().pixmap(toolbar->iconSize()).toImage();
    QVERIFY(!connectIcon.isNull());
    auto selectSim = [&](QDialogButtonBox::StandardButton button) {
        QTimer::singleShot(0,[button] {
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            auto* combo=dialog ? dialog->findChild<QComboBox*>() : nullptr;
            auto* buttons=dialog ? dialog->findChild<QDialogButtonBox*>() : nullptr;
            if (!combo || !buttons || combo->findData("sim")<0) qFatal("Expected Connect to PLC dialog");
            combo->setCurrentIndex(combo->findData("sim"));
            buttons->button(button)->click();
        });
        toggle->click();
    };
    selectSim(QDialogButtonBox::Cancel);
    QVERIFY(!window.m_smartSimWindow);
    QCOMPARE(window.m_connState,PlcConnState::Disconnected);
    selectSim(QDialogButtonBox::Ok);
    QVERIFY(window.m_smartSimWindow && window.m_smartSimWindow->isVisible());
    QCOMPARE(window.m_connState,PlcConnState::Connected);
    QCOMPARE(window.m_connLabel->text(),QString("Connected"));
    QCOMPARE(window.m_uriLabel->text(),QString("SIM://SmartSim"));
    QVERIFY(window.m_uriLabel->isVisible() && online->isChecked());
    QCOMPARE(window.m_runState,PlcRunState::Stopped);
    QCOMPARE(toggle->toolButtonStyle(),Qt::ToolButtonIconOnly);
    QCOMPARE(toggle->toolTip(),QString("Disconnect from PLC"));
    const auto disconnectIcon=toggle->icon().pixmap(toolbar->iconSize()).toImage();
    QVERIFY(!disconnectIcon.isNull() && disconnectIcon != connectIcon);
    QVERIFY(window.m_aTransfer->isEnabled());
    QVERIFY(!window.m_aRun->isEnabled() && !window.m_aStop->isEnabled());
    QVERIFY(!window.m_smartSimWindow->findChild<QProcess*>());

    auto* panel=window.m_smartSimWindow;
    chooseMessage(QMessageBox::No);
    window.m_aConnect->trigger();
    QCOMPARE(window.m_smartSimWindow,panel);
    QCOMPARE(window.m_connState,PlcConnState::Connected);
    window.m_aTransfer->trigger();
    QVERIFY2(window.m_aRun->isEnabled(),qPrintable(window.m_plcLogEdit->toPlainText()));
    window.m_aRun->trigger();
    QTRY_COMPARE(window.m_runState,PlcRunState::Running);
    window.openSmartSim();
    QCOMPARE(window.m_smartSimWindow,panel);
    QCOMPARE(window.m_runState,PlcRunState::Running);
    chooseMessage(QMessageBox::Yes);
    window.m_aConnect->trigger();
    QTRY_VERIFY(!window.m_smartSimWindow);
    QCOMPARE(window.m_connState,PlcConnState::Disconnected);
    QVERIFY(window.m_aConnect->text().startsWith("Connect to PLC"));
    QVERIFY(!online->isChecked() && !window.m_aTransfer->isEnabled());
    QVERIFY(!window.m_uriLabel->isVisible());

    selectSim(QDialogButtonBox::Ok);
    QCOMPARE(window.m_connState,PlcConnState::Connected);
    window.m_smartSimWindow->close();
    QTRY_VERIFY(!window.m_smartSimWindow);
    QCOMPARE(window.m_connState,PlcConnState::Disconnected);
    QCOMPARE(window.m_runState,PlcRunState::Unknown);
    QVERIFY(!online->isChecked() && window.m_plcUri.isEmpty());
    QCOMPARE(toggle->toolTip(),QString("Connect to PLC"));
    QCOMPARE(toggle->icon().pixmap(toolbar->iconSize()).toImage(),connectIcon);

    // The same button follows the device session's transport/handshake states.
    window.m_plcUri="tcp://localhost:6699";
    window.setPlcConnState(PlcConnState::Connecting);
    QVERIFY(!toggle->isEnabled() && !online->isEnabled());
    window.setPlcConnState(PlcConnState::Connected);
    QVERIFY(toggle->isEnabled() && online->isChecked());
    QCOMPARE(toggle->toolTip(),QString("Disconnect from PLC"));
    window.setPlcConnState(PlcConnState::Disconnected);
    QCOMPARE(toggle->toolTip(),QString("Connect to PLC"));
}

void EditorPersistenceTest::debugReliability()
{
    SimDebugSession silent;QSignalSpy fault(&silent,&SimDebugSession::runtimeFault);
    silent.requestCommand({{"cmd","status"}});QTRY_COMPARE_WITH_TIMEOUT(fault.size(),1,3000);
    DeviceDebugSession device;QSignalSpy connection(&device,&DeviceDebugSession::connectionChanged);
    QVERIFY(!device.connectTo("fake://anything"));QTest::qWait(850);QVERIFY(!device.isConnected());
    QTemporaryDir dir;QVERIFY(dir.isValid());
    for(const QString mode:{QString("NCC"),QString("XCODE")}) {
        if(mode=="XCODE" && !QFile::exists(QString(TIZI_TEST_SOURCE_DIR)+"/tools/wasm/wasi-sdk/bin/clang"))continue;
        ProjectModel p;p.projectName="Debug_"+mode;p.mode=mode;p.driver="linux";
        auto* fb=p.addPou("worker",PouType::FunctionBlock,PouLanguage::ST);
        fb->variables={{"Reset","Input","BOOL","FALSE",""},{"Result","Output","BOOL","FALSE",""}};
        fb->code="Result := Reset;";
        auto* main=p.addPou("main",PouType::Program,PouLanguage::ST);
        main->variables={{"X","Local","INT","0",""},{"Y","Local","INT","0",""},
            {"Count","Local","DINT","0",""},{"Big","Local","ULINT","0",""},
            {"SignedBig","Local","LINT","0",""},{"Unsigned","Local","UINT","0",""},
            {"Precise","Local","LREAL","0.0",""},{"Text","Local","STRING","",""},
            {"Reset","Local","BOOL","FALSE",""},{"Worker1","Local","worker","",""},
            {"Clock1","Local","TON","",""}};
        main->code="X := X + 1; Y := X; Count := Count + 1; Worker1(Reset := Reset); Clock1(IN := TRUE, PT := T#1s);";
        QVERIFY(p.saveToFile(dir.path()+"/"+mode+".tizi"));
        QString logs;QMap<QString,SimDebugValue> values;SmartSimWidget sim(&p);
        connect(&sim,&SmartSimWidget::simulationEvent,&sim,[&](const QString& s){logs+=s+"\n";});
        connect(&sim,&SmartSimWidget::debugValuesChanged,&sim,[&](const auto& vars){values.clear();for(const auto& v:vars)values[v.name]=v;});
        const bool built=sim.downloadProgram();if(!built)logs+=read(dir.path()+"/.tizi_sim/"+p.projectName+"/"+mode+"/project.st");QVERIFY2(built,qPrintable(logs));
        auto* session=sim.findChild<SimDebugSession*>();auto* process=sim.findChild<QProcess*>();
        QSignalSpy errors(session,&SimDebugSession::runtimeError),history(&sim,&SmartSimWidget::traceUpdated),validity(&sim,&SmartSimWidget::debugValidityChanged);
        QTRY_VERIFY(values.contains("main.CLOCK1.ET"));
        sim.forceVariable("main.WORKER1.RESET",true);QVERIFY(sim.stepProgram());
        QTRY_VERIFY(values["main.WORKER1.RESULT"].value.toBool());QVERIFY(!values["main.RESET"].value.toBool());
        sim.forceVariable("main.X",10);QVERIFY(sim.stepProgram());QTRY_COMPARE(values["main.Y"].value.toInt(),10);
        QVERIFY(values["main.X"].forced);
        sim.forceVariable("main.X",32768);QTRY_COMPARE(errors.size(),1);QCOMPARE(values["main.X"].value.toInt(),10);errors.clear();
        sim.releaseVariable("main.X");QVERIFY(sim.stepProgram());QTRY_COMPARE(values["main.Y"].value.toInt(),11);
        sim.writeVariable("main.BIG",QString("18446744073709551615"));
        sim.writeVariable("main.SIGNEDBIG",QString("-9223372036854775808"));
        sim.writeVariable("main.UNSIGNED",65535);sim.writeVariable("main.PRECISE",1.2345678901234567);
        sim.writeVariable("main.TEXT",QString("中文\n\"quoted\"\\test"));
        QTRY_COMPARE(values["main.BIG"].value.toString(),QString("18446744073709551615"));
        QTRY_COMPARE(values["main.SIGNEDBIG"].value.toString(),QString("-9223372036854775808"));
        QTRY_COMPARE(values["main.UNSIGNED"].value.toInt(),65535);
        QTRY_COMPARE(values["main.TEXT"].value.toString(),QString("中文\n\"quoted\"\\test"));
        QCOMPARE(values["main.PRECISE"].value.toDouble(),1.2345678901234567);
        sim.writeVariable("main.UNSIGNED",65536);QTRY_COMPARE(errors.size(),1);errors.clear();
        QVERIFY(sim.resetProgram());QTRY_COMPARE(values["main.COUNT"].value.toInt(),0);
        QVERIFY(sim.stepProgram());QTRY_COMPARE(values["main.COUNT"].value.toInt(),1);
        QTest::qWait(1200);QVERIFY(sim.stepProgram());QTRY_COMPARE(values["main.COUNT"].value.toInt(),2);
        QVERIFY(!values["main.CLOCK1.Q"].value.toBool());
        sim.setTraceVariables({"main.COUNT"});sim.setPauseCondition("main.COUNT",">=",5);QVERIFY(sim.runProgram());
        QTRY_COMPARE(values["main.COUNT"].value.toInt(),5);QTest::qWait(100);QCOMPARE(values["main.COUNT"].value.toInt(),5);
        QTRY_VERIFY(!history.isEmpty() && history.last()[0].toJsonArray().size()>=3);
        const auto samples=history.last()[0].toJsonArray();
        QCOMPARE(samples.last().toObject()["vars"].toArray()[0].toObject()["value"].toInt(),5);
        sim.setPauseCondition({}, {}, {});QVERIFY(sim.runProgram());QTRY_VERIFY(values["main.COUNT"].value.toInt()>5);
        sim.stopProgram();QTest::qWait(150);const int stopped=values["main.COUNT"].value.toInt();QTest::qWait(300);
        QCOMPARE(values["main.COUNT"].value.toInt(),stopped);QCOMPARE(process->state(),QProcess::Running);
        QVERIFY(sim.stepProgram());QTRY_COMPARE(values["main.COUNT"].value.toInt(),stopped+1);
        QVERIFY2(errors.isEmpty(),qPrintable(logs));
        main->code="Count := Count + 100;";QVERIFY(p.saveToFile(p.filePath));
        QVERIFY(!sim.stepProgram());QTRY_VERIFY(!validity.isEmpty());QVERIFY(!validity.last()[0].toBool());
        QVERIFY(sim.downloadProgram());QVERIFY(sim.stepProgram());QTRY_COMPARE(values["main.COUNT"].value.toInt(),100);
        process->kill();QTRY_COMPARE(process->state(),QProcess::NotRunning);QTRY_VERIFY(values.isEmpty());
    }
}

void EditorPersistenceTest::smartSimBackends()
{
    const QString output=qEnvironmentVariable("TIZI_SMARTSIM_OUTPUT");
    if(output.isEmpty()) QSKIP("Runs with the XCODE toolchain regression");
    QVERIFY(QDir().mkpath(output));
    for(const QString mode : {QString("NCC"),QString("XCODE")}) {
        ProjectModel project;
        auto* main=project.addPou("main",PouType::Program,PouLanguage::ST);
        main->variables={{"Count","Local","DINT","0",""},{"Small","Local","INT","-2",""},
                         {"Rate","Local","REAL","1.5",""},{"Precise","Local","LREAL","1.25",""},
                         {"Input","Local","BOOL","",""},{"Output","Local","BOOL","",""}};
        main->variables[4].address="%IX0.0";main->variables[5].address="%QX0.0";
        main->code="Count := Count + 1; Small := Small + 1; Rate := Rate + 0.5; Precise := Precise + 0.125; Output := Input AND (Count MOD 2 = 0);";
        project.projectName="SmartSim_"+mode;project.mode=mode;project.driver="linux";project.targetType="Linux";
        QVERIFY(project.saveToFile(output+"/"+mode+".tizi"));
        QString logs;QMap<QString,SimDebugValue> values;SmartSimWidget sim(&project);
        connect(&sim,&SmartSimWidget::simulationEvent,this,[&](const QString& message){logs+=message+"\n";});
        auto* session=sim.findChild<SimDebugSession*>();QVERIFY(session);
        QSignalSpy backend(session,&SimDebugSession::runtimeBackend);
        QSignalSpy errors(session,&SimDebugSession::runtimeError);
        connect(&sim,&SmartSimWidget::debugValuesChanged,this,[&](const QVector<SimDebugValue>& vars){values.clear();for(const auto& v:vars) values[v.name]=v;});
        const bool downloaded=sim.downloadProgram();write(output+"/"+mode+"-build.log",logs.toUtf8());
        QVERIFY2(downloaded,qPrintable(logs));
        QCOMPARE(backend.last().first().toString(),mode=="XCODE" ? QString("XCODE/WASM") : QString("NCC"));
        auto* process=sim.findChild<QProcess*>();QVERIFY(process);
        if(mode=="XCODE") {
            QCOMPARE(process->arguments().size(),1);
            QCOMPARE(read(process->arguments().first()).mid(8,8),QByteArray::fromHex("0061736d01000000"));
            QVERIFY(process->program().endsWith("smart_sim_wasm_host"));
        } else {QVERIFY(process->arguments().isEmpty());}
        auto command=[&](const QString& cmd){session->requestCommand({{"cmd",cmd}});session->requestStatusAndValues();};
        QTRY_VERIFY(values.contains("main.COUNT"));QCOMPARE(values["main.COUNT"].value.toInt(),0);
        command("step");QTRY_COMPARE(values["main.COUNT"].value.toInt(),1);
        QCOMPARE(values["main.SMALL"].value.toInt(),-1);QCOMPARE(values["main.RATE"].value.toDouble(),2.0);
        QCOMPARE(values["main.PRECISE"].value.toDouble(),1.375);
        sim.forceVariable("main.COUNT",41);command("step");QTRY_VERIFY(values["main.COUNT"].forced);
        QCOMPARE(values["main.COUNT"].value.toInt(),41);
        sim.releaseVariable("main.COUNT");sim.forceVariable("main.INPUT",true);
        command("step");QTRY_COMPARE(values["main.COUNT"].value.toInt(),42);
        QVERIFY(values["main.OUTPUT"].value.toBool());QVERIFY(!values["main.COUNT"].forced);
        sim.forceVariable("main.RATE",3.75);command("step");QTRY_COMPARE(values["main.RATE"].value.toDouble(),3.75);
        sim.releaseVariable("main.RATE");command("step");QTRY_COMPARE(values["main.RATE"].value.toDouble(),4.25);
        sim.releaseVariable("main.INPUT");command("reset");QTRY_COMPARE(values["main.COUNT"].value.toInt(),0);
        QCOMPARE(values["main.RATE"].value.toDouble(),1.5);
        session->setTraceVariables({"main.COUNT"});QTRY_COMPARE(values.size(),6);
        QVERIFY(values.contains("main.COUNT"));session->clearTraceVariables();QTRY_COMPARE(values.size(),6);
        QVERIFY(sim.runProgram());QTRY_VERIFY(values["main.COUNT"].value.toInt()>2);
        const int beforePolling=values["main.COUNT"].value.toInt();
        QTimer polling;connect(&polling,&QTimer::timeout,session,&SimDebugSession::requestStatusAndValues);
        polling.start(1);QTest::qWait(150);polling.stop();
        QTRY_VERIFY(values["main.COUNT"].value.toInt()>beforePolling+2);
        command("pause");QTest::qWait(100);session->requestStatusAndValues();QTest::qWait(100);
        const auto paused=values["main.COUNT"].value.toInt();QTest::qWait(300);
        QCOMPARE(values["main.COUNT"].value.toInt(),paused);
        command("step");QTRY_COMPARE(values["main.COUNT"].value.toInt(),paused+1);
        QVERIFY2(errors.isEmpty(),qPrintable(logs));
        sim.forceVariable("main.MISSING",1);QTRY_COMPARE(errors.size(),1);
        QVERIFY(sim.runProgram());command("pause");errors.clear();
        project.mode=mode=="NCC" ? "XCODE" : "NCC";QVERIFY(!sim.runProgram());project.mode=mode;
        sim.stopProgram();
        if(mode=="XCODE") {
            const auto image=process->arguments().first();const auto bytes=read(image);write(image,"corrupt image");
            QVERIFY(sim.runProgram()); /* Loaded module remains valid until the next download. */
            write(image,bytes);
            QVERIFY(sim.downloadProgram());
            const auto previous=qgetenv("WASI_SDK_DIR");qputenv("WASI_SDK_DIR","/missing-smartsim-sdk");
            const bool invalid=sim.downloadProgram();
            if(previous.isNull()) qunsetenv("WASI_SDK_DIR");else qputenv("WASI_SDK_DIR",previous);
            QVERIFY(!invalid);QVERIFY(process->state()==QProcess::NotRunning);
            QVERIFY(sim.downloadProgram());
            command("reset");QTRY_COMPARE(values["main.COUNT"].value.toInt(),0);
        }
        sim.stopProgram();write(output+"/"+mode+"-run.log",logs.toUtf8());
    }
    // Exercise the same real widget build/download path for graphical languages.
    for(const QString mode : {QString("NCC"),QString("XCODE")})
        for(const QString fixture : {QString("fixtures/native_ld_edge_scan.tizi"),QString("fixtures/native_fbd_fb_multi_output.tizi"),QString("first_steps/traffic.tizi")}) {
            ProjectModel project;QVERIFY(project.loadFromFile(QString(TIZI_TEST_SOURCE_DIR)+"/tests/"+fixture));
            project.mode=mode;project.driver="linux";project.targetType="Linux";
            const QString name=QFileInfo(fixture).baseName()+"_"+mode;
            QVERIFY(project.saveToFile(output+"/"+name+".tizi"));QString logs;QMap<QString,SimDebugValue> state;SmartSimWidget sim(&project);
            connect(&sim,&SmartSimWidget::simulationEvent,this,[&](const QString& message){logs+=message+"\n";});
            auto* session=sim.findChild<SimDebugSession*>();QSignalSpy errors(session,&SimDebugSession::runtimeError);
            QSignalSpy values(session,&SimDebugSession::valuesUpdated);QSignalSpy status(session,&SimDebugSession::statusUpdated);
            connect(&sim,&SmartSimWidget::debugValuesChanged,this,[&](const QVector<SimDebugValue>& vars){for(const auto& v:vars) state[v.name]=v;});
            const bool downloaded=sim.downloadProgram();write(output+"/"+name+".log",logs.toUtf8());QVERIFY2(downloaded,qPrintable(logs));
            QTRY_VERIFY(!values.isEmpty());auto* process=sim.findChild<QProcess*>();
            session->requestCommand({{"cmd","step"}});session->requestStatusAndValues();
            QTRY_VERIFY(!status.isEmpty() && status.last()[1].toULongLong()==1);
            auto step=[&]{session->requestCommand({{"cmd","step"}});session->requestStatusAndValues();};
            bool probe=false;for(const auto& v:state)if(v.name.contains(".TIZI_DEBUG_"))probe=true;QVERIFY(probe);
            if(fixture.contains("native_ld")) {
                sim.forceVariable("main.B",true);step();QTRY_VERIFY(state["main.YR"].value.toBool());
                step();QTRY_VERIFY(!state["main.YR"].value.toBool());
                sim.forceVariable("main.B",false);step();QTRY_VERIFY(state["main.YF"].value.toBool());
                step();QTRY_VERIFY(!state["main.YF"].value.toBool());
            } else if(fixture.contains("native_fbd")) {
                for(int pulse=1;pulse<=5;pulse++) {
                    sim.forceVariable("main.CU",true);step();QTRY_COMPARE(state["main.COUNT"].value.toInt(),pulse);
                    QCOMPARE(state["main.DONE"].value.toBool(),pulse==5);
                    QCOMPARE(state["main.DONEMIRROR"].value.toBool(),pulse==5);
                    sim.forceVariable("main.CU",false);step();
                }
                sim.forceVariable("main.R",true);step();QTRY_COMPARE(state["main.COUNT"].value.toInt(),0);
                QVERIFY(!state["main.DONE"].value.toBool());
            } else {
                QTRY_VERIFY(state.contains("main.TRAFIC_LIGHT_SEQUENCE0.GREEN.X"));
                sim.forceVariable("main.SWITCHBUTTON",true);QVERIFY(sim.runProgram());
                QTRY_VERIFY(state["main.TRAFIC_LIGHT_SEQUENCE0.ORANGE.X"].value.toBool());
                QTRY_VERIFY_WITH_TIMEOUT(state["main.TRAFIC_LIGHT_SEQUENCE0.RED.X"].value.toBool(),5000);
                QVERIFY(state["main.REDLIGHT"].value.toBool());
            }
            QVERIFY(errors.isEmpty());sim.stopProgram();
        }
}

void EditorPersistenceTest::sfcEditing()
{
    MainWindow window; window.show();
    auto* uiPou=window.m_project->addPou("EditableSfc",PouType::Program,PouLanguage::SFC);
    window.openPouTab(uiPou); QCoreApplication::processEvents();
    QVERIFY(window.m_sfcInsertAction->isVisible());
    QVERIFY(window.m_ldModeActions[Mode_AddWire]->isVisible());
    QVERIFY(!window.m_ldModeActions[Mode_AddCoil]->isVisible());
    QVERIFY(window.m_ldModeActions[Mode_AddContact_P]->isVisible());
    window.m_ldModeActions[Mode_SfcStep]->trigger();
    QCOMPARE(window.m_scene->currentMode(),Mode_SfcStep);
    window.openPouTab(window.m_project->findPou("CounterST")); QCoreApplication::processEvents();
    QVERIFY(!window.m_sfcInsertAction->isVisible());
    ProjectModel project; QVERIFY(project.loadFromFile(QString(TIZI_TEST_SOURCE_DIR)+"/tests/first_steps/traffic.tizi"));
    auto* pou=project.findPou("traffic_light_sequence"); QVERIFY(pou);
    PlcOpenViewer scene; scene.loadFromXmlString(pou->graphicalXml); QVERIFY(!scene.isReadOnly());
    auto* start=item<SfcItem>(scene,1); auto* transition=item<SfcItem>(scene,2); auto* jump=item<SfcItem>(scene,17);
    QVERIFY(start && transition && jump); QCOMPARE(start->tag(),QString("step"));
    const auto original=scene.toXmlString(); const auto position=start->pos();
    // Imported positions need not be on the editor grid. Undo restores them exactly.
    scene.undoStack()->push(new MoveItemsCmd({{start,position,position+QPointF(40,60)}},"Move SFC step"));
    QVERIFY(scene.toXmlString()!=original);
    scene.undoStack()->undo(); QCOMPARE(start->pos(),position); QCOMPARE(scene.toXmlString(),original);
    // Real property dialog, including jump target rename in the same undo step.
    QTimer::singleShot(0,[] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if(!dialog) qFatal("Expected SFC properties");
        dialog->findChild<QLineEdit*>("sfcName")->setText("Idle");
        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    });
    start->editProperties(); QCOMPARE(start->element().attribute("name"),QString("Idle"));
    QCOMPARE(jump->element().attribute("targetName"),QString("Idle"));
    scene.undoStack()->undo(); QCOMPARE(scene.toXmlString(),original);
    QTimer::singleShot(0,[] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if(!dialog) qFatal("Expected transition properties");
        dialog->findChild<QPlainTextEdit*>("sfcCondition")->setPlainText("NOT SWITCH_BUTTON");
        dialog->findChild<QSpinBox*>("sfcPriority")->setValue(3);
        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    });
    transition->editProperties();
    QVERIFY(transition->element().firstChildElement("condition").text().contains("NOT SWITCH_BUTTON"));
    QCOMPARE(transition->element().attribute("priority"),QString("3"));
    scene.undoStack()->undo(); QCOMPARE(scene.toXmlString(),original);
    auto* actions=item<SfcItem>(scene,8); QVERIFY(actions);
    QTimer::singleShot(0,[] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if(!dialog) qFatal("Expected action properties");
        auto* table=dialog->findChild<QTableWidget*>("sfcActions");
        if(!table || table->rowCount()!=6) qFatal("Expected all imported actions");
        table->item(0,3)->setText("ORANGE_LIGHT := 0;");
        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    });
    actions->editProperties(); QCOMPARE(actions->element().elementsByTagName("action").count(),6);
    QVERIFY(actions->xml().contains("ORANGE_LIGHT := 0;"));
    scene.undoStack()->undo(); QCOMPARE(scene.toXmlString(),original);
    scene.undoStack()->push(new DeleteItemsCmd(&scene,{transition},"Delete SFC transition"));
    QVERIFY(element(body(scene),2).isNull());
    for(const auto& id : {3}) QVERIFY(!element(body(scene),id).firstChildElement("connectionPointIn").hasChildNodes() ||
        element(body(scene),id).firstChildElement("connectionPointIn").elementsByTagName("connection").isEmpty());
    scene.undoStack()->undo(); QCOMPARE(scene.toXmlString(),original);
    // SFC gets its own tool menu, while LD insertion modes are rejected.
    scene.setMode(Mode_AddCoil); QCOMPARE(scene.currentMode(),Mode_Select);
    scene.setMode(Mode_SfcStep); mouse(scene,QEvent::GraphicsSceneMousePress,{100,100});
    QCOMPARE(body(scene).elementsByTagName("step").count(),7);
    scene.undoStack()->undo(); QCOMPARE(scene.toXmlString(),original);
    // Existing named actions/transitions stay at POU level when saved.
    QTemporaryDir dir; pou->graphicalXml=scene.toXmlString();
    QVERIFY(project.saveToFile(dir.filePath("traffic.tizi")));
    const auto st=StGenerator::fromFile(dir.filePath("traffic.tizi"));
    QVERIFY2(!st.isEmpty(),qPrintable(StGenerator::lastError()));
    QVERIFY(st.contains("BLINK_ORANGE_LIGHT"));
    LadderView view; view.setScene(&scene); view.resize(1100,800); view.show();
    view.fitInView(scene.itemsBoundingRect().adjusted(-30,-30,30,30),Qt::KeepAspectRatio);
    QCoreApplication::processEvents(); view.grab().save("/tmp/openplc-sfc-editor.png");
}

void EditorPersistenceTest::sfcValidation()
{
    const QString valid=R"(<SFC>
<step localId="1" name="Start" initialStep="true"><connectionPointOut/></step>
<transition localId="2"><connectionPointIn><connection refLocalId="1"/></connectionPointIn><connectionPointOut/><condition><inline><ST><p>TRUE</p></ST></inline></condition></transition>
<step localId="3" name="Finish"><connectionPointIn><connection refLocalId="2"/></connectionPointIn></step></SFC>)";
    QTemporaryDir dir; ProjectModel project;
    auto* pou=project.addPou("main",PouType::Program,PouLanguage::SFC);
    auto compile=[&](const QString& xml) {
        pou->graphicalXml="SFC\n"+xml;
        if(!project.saveToFile(dir.filePath("test.tizi"))) qFatal("Cannot save SFC fixture");
        return StGenerator::fromFile(dir.filePath("test.tizi"));
    };
    QVERIFY2(!compile(valid).isEmpty(),qPrintable(StGenerator::lastError()));
    const QList<QPair<QString,QString>> invalid{
        {QString(valid).replace("<inline><ST><p>TRUE</p></ST></inline>", "<connectionPointIn><connection refLocalId='4'/></connectionPointIn>")
             .replace("</SFC>", "<contact localId='4' edge='invalid'><variable>A</variable></contact></SFC>"), "unsupported edge"},
        {QString(valid).replace("initialStep=\"true\"","initialStep=\"false\""),"initial step"},
        {QString(valid).replace("name=\"Finish\"","name=\"start\""),"duplicate name"},
        {QString(valid).replace("refLocalId=\"2\"","refLocalId=\"99\""),"not found"},
        {QString(valid).replace("refLocalId=\"2\"","refLocalId=\"1\""),"invalid flow"},
        {QString(valid).replace("<transition localId=\"2\">","<transition localId=\"2\" priority=\"-1\">"),"priority"},
        {QString(valid).replace("<connection refLocalId=\"2\"/>",""),"missing outgoing"},
        {QString(valid).replace("<connection refLocalId=\"1\"/>",""),"missing incoming"},
        {QString(valid).replace("<p>TRUE</p>","<p/>"),"unsupported condition"},
        {QString(valid).replace("</SFC>","<jumpStep localId=\"4\" targetName=\"Missing\"/></SFC>"),"target step"},
        {QString(valid).replace("</SFC>","<actionBlock localId=\"4\"><connectionPointIn><connection refLocalId=\"1\"/></connectionPointIn><action><inline><LD/></inline></action></actionBlock></SFC>"),"unsupported action body"}
    };
    for(const auto& test : invalid) {
        QVERIFY2(compile(test.first).isEmpty(),qPrintable(test.first));
        QVERIFY2(StGenerator::lastError().contains(test.second),qPrintable(StGenerator::lastError()));
    }
    // Rejected wiring must neither create a connection nor modify undo history.
    PlcOpenViewer scene; scene.loadFromXmlString("SFC\n"+valid);
    auto* start=item<SfcItem>(scene,1); auto* end=item<SfcItem>(scene,3);
    start->setPos(100,0); item<SfcItem>(scene,2)->setPos(120,150); end->setPos(100,300);
    const auto original=scene.toXmlString(); const int count=scene.undoStack()->count();
    scene.setMode(Mode_AddWire);
    mouse(scene,QEvent::GraphicsSceneMousePress,start->port("out:0",true));
    mouse(scene,QEvent::GraphicsSceneMousePress,end->port("in:0",false));
    QCOMPARE(scene.toXmlString(),original); QCOMPARE(scene.undoStack()->count(),count);
    scene.setMode(Mode_Select);
}

void EditorPersistenceTest::sfcExecution_data()
{
    QTest::addColumn<QString>("kind"); QTest::addColumn<bool>("native");
    for(const auto& kind : {QString("sequence"),QString("graphicalEdge"),QString("selection"),QString("parallel")})
        for(bool native : {true,false}) QTest::newRow(qPrintable(kind+(native ? " native" : " PLCopen")))<<kind<<native;
}

void EditorPersistenceTest::sfcExecution()
{
    QFETCH(QString,kind); QFETCH(bool,native);
    PlcOpenViewer scene; scene.initEmpty("SFC");
    QMap<QString,SfcItem*> steps;
    auto add=[&](EditorMode mode,QPointF pos,const QString& text=QString()) -> SfcItem* {
        scene.setMode(mode); mouse(scene,QEvent::GraphicsSceneMousePress,pos);
        SfcItem* result=nullptr;
        for(auto* gi : scene.items()) if(auto* sfc=dynamic_cast<SfcItem*>(gi); sfc && (!result || sfc->data(0).toInt()>result->data(0).toInt())) result=sfc;
        if(!result) qFatal("SFC insertion failed");
        QDomDocument doc; doc.setContent(result->xml()); auto e=doc.documentElement();
        if(mode==Mode_SfcStep) { e.setAttribute("name",text); steps[text]=result; }
        else if(mode==Mode_SfcTransition) {
            auto p=e.firstChildElement("condition").firstChildElement("inline").firstChildElement("ST").firstChildElement();
            while(!p.firstChild().isNull()) p.removeChild(p.firstChild()); p.appendChild(doc.createCDATASection(text));
        } else if(mode==Mode_SfcJump) e.setAttribute("targetName",text);
        else if(mode==Mode_SfcAction) {
            auto p=e.firstChildElement("action").firstChildElement("inline").firstChildElement("ST").firstChildElement();
            while(!p.firstChild().isNull()) p.removeChild(p.firstChild()); p.appendChild(doc.createCDATASection(text));
        }
        const auto error=scene.changeSfcProperties(result,doc.toString()); if(!error.isEmpty()) qFatal("Property update: %s",qPrintable(error));
        return result;
    };
    auto wire=[&](SfcItem* a,SfcItem* b,QString out="out:0",QString in="in:0") {
        const int before=body(scene).elementsByTagName("connection").count();
        scene.setMode(Mode_AddWire);
        mouse(scene,QEvent::GraphicsSceneMousePress,a->port(out,true));
        mouse(scene,QEvent::GraphicsSceneMousePress,b->port(in,false));
        if(body(scene).elementsByTagName("connection").count()!=before+1) qFatal("SFC connection failed: %s -> %s",qPrintable(a->tag()),qPrintable(b->tag()));
    };
    auto* start=add(Mode_SfcStep,{400,80},"Start");
    QString checks;
    if(kind=="graphicalEdge") {
        auto* go = add(Mode_SfcTransition, {440,200}, "FALSE");
        auto* active = add(Mode_SfcStep, {400,300}, "Active");
        wire(start, go);
        wire(go, active);
        QTimer::singleShot(0, [] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) qFatal("Expected transition properties");
            dialog->findChild<QComboBox*>("sfcConditionMode")->setCurrentIndex(2);
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        });
        go->editProperties();
        QVERIFY(go->inputKeys().contains("condition"));
        scene.undoStack()->undo();
        QVERIFY(!go->inputKeys().contains("condition"));
        scene.undoStack()->redo();
        scene.setMode(Mode_AddContact_P);
        mouse(scene, QEvent::GraphicsSceneMousePress, {120,200});
        auto* edge = item<ContactItem>(scene);
        QVERIFY(edge);
        edge->setTagName("Go");
        scene.setMode(Mode_AddWire);
        mouse(scene, QEvent::GraphicsSceneMousePress, edge->rightPort());
        mouse(scene, QEvent::GraphicsSceneMousePress, go->port("condition",false));
        QCOMPARE(body(scene).elementsByTagName("connection").count(), 3);
        checks="CHECK(S(START)); V(GO)=1; config_run__(1); CHECK(S(ACTIVE) && !S(START));";
    } else if(kind=="sequence") {
        auto* go=add(Mode_SfcTransition,{440,200},"Go");
        auto* active=add(Mode_SfcStep,{400,300},"Active");
        auto* back=add(Mode_SfcTransition,{440,440},"Done");
        auto* jump=add(Mode_SfcJump,{400,550},"Start");
        auto* action=add(Mode_SfcAction,{650,300},"Count := Count + 1;");
        wire(start,go); wire(go,active); wire(active,back); wire(back,jump); wire(active,action,"action");
        checks="CHECK(S(START)); V(GO)=1; config_run__(1); CHECK(S(ACTIVE) && !S(START)); config_run__(2); CHECK(V(COUNT)>0); V(GO)=0; V(DONE)=1; config_run__(3); CHECK(S(START) && !S(ACTIVE));";
    } else if(kind=="selection") {
        auto* split=add(Mode_SfcSelectionDivergence,{400,190}); wire(start,split);
        auto* leftGo=add(Mode_SfcTransition,{250,280},"Go");
        auto* rightGo=add(Mode_SfcTransition,{650,280},"Go");
        QDomDocument d; d.setContent(leftGo->xml()); d.documentElement().setAttribute("priority",2); QVERIFY(scene.changeSfcProperties(leftGo,d.toString()).isEmpty());
        d.setContent(rightGo->xml()); d.documentElement().setAttribute("priority",1); QVERIFY(scene.changeSfcProperties(rightGo,d.toString()).isEmpty());
        auto* left=add(Mode_SfcStep,{200,380},"Left"); auto* right=add(Mode_SfcStep,{600,380},"Right");
        auto* leftEnd=add(Mode_SfcTransition,{240,500},"Done"); auto* rightEnd=add(Mode_SfcTransition,{640,500},"Done");
        auto* merge=add(Mode_SfcSelectionConvergence,{400,600}); auto* end=add(Mode_SfcStep,{400,700},"Finished");
        wire(split,leftGo,"out:0"); wire(split,rightGo,"out:1"); wire(leftGo,left); wire(rightGo,right);
        wire(left,leftEnd); wire(right,rightEnd); wire(leftEnd,merge,"out:0","in:0"); wire(rightEnd,merge,"out:0","in:1"); wire(merge,end);
        checks="CHECK(S(START)); V(GO)=1; config_run__(1); CHECK(!S(LEFT) && S(RIGHT) && !S(START)); config_run__(2); CHECK(!S(LEFT) && S(RIGHT)); V(DONE)=1; config_run__(3); CHECK(S(FINISHED) && !S(RIGHT));";
    } else {
        auto* go=add(Mode_SfcTransition,{440,180},"Go"); auto* split=add(Mode_SfcSimultaneousDivergence,{400,260});
        auto* left=add(Mode_SfcStep,{180,340},"Left"); auto* right=add(Mode_SfcStep,{620,340},"Right");
        auto* leftEnd=add(Mode_SfcTransition,{220,440},"Done"); auto* rightEnd=add(Mode_SfcTransition,{660,440},"Release");
        auto* leftDone=add(Mode_SfcStep,{180,520},"LeftDone"); auto* rightDone=add(Mode_SfcStep,{620,520},"RightDone");
        auto* merge=add(Mode_SfcSimultaneousConvergence,{400,640}); auto* joined=add(Mode_SfcTransition,{440,730},"TRUE");
        auto* finished=add(Mode_SfcStep,{400,810},"Finished");
        wire(start,go); wire(go,split); wire(split,left,"out:0"); wire(split,right,"out:1");
        wire(left,leftEnd); wire(right,rightEnd); wire(leftEnd,leftDone); wire(rightEnd,rightDone);
        wire(leftDone,merge,"out:0","in:0"); wire(rightDone,merge,"out:0","in:1"); wire(merge,joined); wire(joined,finished);
        checks="CHECK(S(START)); V(GO)=1; config_run__(1); CHECK(S(LEFT) && S(RIGHT)); V(DONE)=1; config_run__(2); CHECK(S(LEFTDONE) && S(RIGHT) && !S(FINISHED)); V(RELEASE)=1; config_run__(3); CHECK(S(LEFTDONE) && S(RIGHTDONE) && !S(FINISHED)); config_run__(4); CHECK(S(FINISHED) && !S(LEFTDONE) && !S(RIGHTDONE));";
    }
    scene.setMode(Mode_Select);
    // Editing geometry does not change control flow or compilation.
    auto* wireItem=item<WireItem>(scene); QVERIFY(wireItem); wireItem->setSelected(true);
    const auto route=WireGeometry::points(wireItem->path()); QVERIFY(route.size()>=2);
    const auto middle=(route[0]+route[1])/2;
    mouse(scene,QEvent::GraphicsSceneMousePress,middle); mouse(scene,QEvent::GraphicsSceneMouseRelease,middle+QPointF(40,0));
    const auto graph=scene.toXmlString();
    PlcOpenViewer reopened; reopened.loadFromXmlString(graph); QCOMPARE(reopened.toXmlString(),graph);
    QTemporaryDir dir; const auto path=dir.filePath("sfc.tizi"); ProjectModel project;
    if(!native) {
        write(path,R"(<project><types><pous><pou name="main" pouType="program"><interface/><body><SFC/></body></pou></pous></types></project>)");
        QVERIFY(project.loadFromFile(path));
    } else project.addPou("main",PouType::Program,PouLanguage::SFC);
    auto* main=project.findPou("main"); main->graphicalXml=graph;
    main->variables={{"Go","Local","BOOL","FALSE",""},{"Done","Local","BOOL","FALSE",""},{"Release","Local","BOOL","FALSE",""},{"Count","Local","INT","0",""}};
    QVERIFY(project.saveToFile(path));
    const auto st=StGenerator::fromFile(path); QVERIFY2(!st.isEmpty(),qPrintable(StGenerator::lastError()));
    ProjectModel reloaded; QVERIFY(reloaded.loadFromFile(path)); QVERIFY(reloaded.saveToFile(path)); QCOMPARE(StGenerator::fromFile(path),st);
    auto run=[](const QString& program,const QStringList& args) {
        QProcess p; p.start(program,args);
        if(!p.waitForStarted() || !p.waitForFinished(30000)) return QByteArray("process timeout");
        if(p.exitStatus()!=QProcess::NormalExit || p.exitCode()) return QByteArray::number(p.exitCode())+p.readAllStandardError()+p.readAllStandardOutput();
        return QByteArray();
    };
    write(dir.filePath("program.st"),st.toUtf8()); const QString matiec=MATIEC_DIR;
    const auto error=run(matiec+"/iec2c",{"-p","-i","-I",matiec+"/lib","-T",dir.path(),dir.filePath("program.st")});
    QVERIFY2(error.isEmpty(),qPrintable(QString::fromUtf8(error)+"\n"+st));
    QString indexes; QMap<int,QString> ordered;
    for(auto it=steps.cbegin();it!=steps.cend();++it) ordered[it.value()->data(0).toInt()]=it.key().toUpper();
    int index=0; for(const auto& name : ordered) indexes+=QString("#define INDEX_%1 %2\n").arg(name).arg(index++);
    const QString harness=QString(R"(#include "iec_std_lib.h"
#include "POUS.h"
TIME __CURRENT_TIME; BOOL __DEBUG=0;
extern MAIN RESOURCE1__MAIN_INSTANCE;
extern void config_init__(void); extern void config_run__(unsigned long);
#define V(n) RESOURCE1__MAIN_INSTANCE.n.value
#define S(n) RESOURCE1__MAIN_INSTANCE.__step_list[INDEX_##n].X.value
#define CHECK(c) do {if(!(c)) return __LINE__;} while(0)
%1
int main(void) { config_init__(); config_run__(0); %2 return 0; }
)").arg(indexes,checks);
    write(dir.filePath("test.c"),harness.toUtf8()); const auto binary=dir.filePath("test");
    QCOMPARE(run("cc",{"-w","-I",matiec+"/lib/C","-I",dir.path(),dir.filePath("test.c"),dir.filePath("config.c"),dir.filePath("resource1.c"),"-lm","-o",binary}),QByteArray());
    QCOMPARE(run(binary,{}),QByteArray());
}

void EditorPersistenceTest::unsavedChoices()
{
    QTemporaryDir dir;
    ProjectModel fixture; fixture.addPou("target", PouType::Program, PouLanguage::ST);
    const auto target = dir.filePath("target.tizi"); QVERIFY(fixture.saveToFile(target));
    ProjectManager manager(nullptr); ProjectModel* current = nullptr;
    connect(&manager, &ProjectManager::projectCreated, &manager, [&](ProjectModel* p) { p->setParent(&manager); current = p; });
    manager.buildDefaultProject(); QVERIFY(current); auto* original = current;
    current->filePath = dir.filePath("original.tizi"); current->markDirty();
    chooseMessage(QMessageBox::Cancel); QVERIFY(!manager.openProject(target)); QCOMPARE(current, original);
    current->filePath = dir.path();
    chooseMessage(QMessageBox::Save, [] { chooseMessage(QMessageBox::Ok); });
    QVERIFY(!manager.openProject(target)); QCOMPARE(current, original); QVERIFY(current->isDirty());
    current->filePath.clear();
    chooseMessage(QMessageBox::Save, [] {
        QTimer::singleShot(0, [] {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!dialog) qFatal("Expected Save As dialog"); dialog->reject();
        });
    });
    QVERIFY(!manager.confirmSaveChanges()); QVERIFY(current->isDirty());
    current->filePath = dir.filePath("original.tizi");
    chooseMessage(QMessageBox::Save); QVERIFY(manager.openProject(target)); QVERIFY(current != original);
    QVERIFY(QFileInfo::exists(dir.filePath("original.tizi")));
    current->markDirty(); auto* beforeDiscard = current;
    chooseMessage(QMessageBox::Discard); QVERIFY(manager.openProject(target)); QVERIFY(current != beforeDiscard);
    current->markDirty();
    chooseMessage(QMessageBox::Cancel); manager.newProject(); QVERIFY(current->isDirty());
    current->findPou("target")->code = "(* latest edit *)";
    chooseMessage(QMessageBox::Save); QVERIFY(manager.openProject(target));
    QCOMPARE(current->findPou("target")->code, QString("(* latest edit *)"));
}

void EditorPersistenceTest::projectStatusPath()
{
    QTemporaryDir tmp;
    MainWindow w;
    w.show();
    QVERIFY(w.m_projectPath->text().isEmpty());
    const auto source = tmp.filePath("测试项目.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_loops.tizi", source));
    QVERIFY(w.m_projectManager->openProject(source));
    w.statusBar()->clearMessage();
    QTRY_VERIFY(w.m_projectPath->isVisible());
    QTRY_COMPARE(w.m_projectPath->text(), QDir::toNativeSeparators(source));
    w.m_projectPath->setMaximumWidth(300);
    const auto folder = tmp.filePath(QString(180, 'a'));
    QVERIFY(QDir().mkpath(folder));
    const auto target = folder + "/copy.tizi";
    QTimer::singleShot(0, [target] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!dialog) qFatal("Expected Save As dialog");
        dialog->selectFile(target);
        static_cast<QDialog*>(dialog)->accept();
    });
    QVERIFY(w.m_projectManager->saveProjectAs());
    w.statusBar()->clearMessage();
    QTRY_COMPARE(w.m_projectPath->toolTip(), QDir::toNativeSeparators(target));
    QVERIFY(w.m_projectPath->text().endsWith("copy.tizi"));
    QVERIFY(w.m_projectPath->text().contains(QChar(0x2026)));
    w.statusBar()->showMessage("temporary", 20);
    QTRY_VERIFY(w.statusBar()->currentMessage().isEmpty() && w.m_projectPath->isVisible());
    QCOMPARE(w.m_projectPath->toolTip(), QDir::toNativeSeparators(target));
    w.m_projectManager->buildDefaultProject();
    QVERIFY(w.m_projectPath->text().isEmpty());
    QVERIFY(w.m_projectPath->toolTip().isEmpty());
}

void EditorPersistenceTest::uiDirtyAndSaveFailure()
{
    QTemporaryDir dir;
    MainWindow window;
    auto* project = window.m_project; QVERIFY(project);
    auto* st = project->findPou("CounterST"); QVERIFY(st);
    window.openPouTab(st);
    auto* editor = window.findChild<QPlainTextEdit*>("stEditor"); QVERIFY(editor);
    project->clearDirty(); editor->setPlainText("Out := 17;"); QVERIFY(project->isDirty());
    auto* table = editor->parentWidget()->findChild<QTableWidget*>("varTable");
    if (!table) table = window.findChild<QTableWidget*>("varTable");
    QVERIFY(table); project->clearDirty(); table->item(0, 1)->setText("Changed"); QVERIFY(project->isDirty());
    project->clearDirty();
    auto* scene = window.m_sceneMap.first(); QVERIFY(scene);
    scene->addFunctionBlock("TON", QPointF(200, 200)); QVERIFY(project->isDirty());
    project->clearDirty(); scene->undoStack()->undo(); QVERIFY(project->isDirty());
    // All executable entry points must stop if the attempted save fails.
    project->filePath = dir.path();
    chooseMessage(QMessageBox::Ok); window.buildProject();
    QVERIFY(window.m_lastBuildOutput.isEmpty());
    QVERIFY(!window.m_consoleEdit->toPlainText().contains("Generating IEC"));
    chooseMessage(QMessageBox::Ok); window.openSmartSim(); QVERIFY(!window.m_smartSimWindow);
    window.m_connState = PlcConnState::Connected; window.m_plcUri = "SIM://SmartSim";
    chooseMessage(QMessageBox::Ok); window.downloadProject(); QVERIFY(!window.m_smartSimWindow);
    QCloseEvent cancelled;
    chooseMessage(QMessageBox::Cancel); QApplication::sendEvent(&window, &cancelled); QVERIFY(!cancelled.isAccepted());
    QCloseEvent discarded;
    chooseMessage(QMessageBox::Discard); QApplication::sendEvent(&window, &discarded); QVERIFY(discarded.isAccepted());
    // Replace a project while the deferred fit-to-view callback is pending.
    project->clearDirty();
    ProjectModel replacement; replacement.addPou("fresh", PouType::Program, PouLanguage::LD);
    const auto path = dir.filePath("replacement.tizi"); QVERIFY(replacement.saveToFile(path));
    QVERIFY(window.m_projectManager->openProject(path));
    QTest::qWait(70);
    QVERIFY(window.m_project->findPou("fresh"));
}

void EditorPersistenceTest::uiClosableTabs()
{
    for(const auto& theme : {QString("light"),QString("dark")}) {
        MainWindow window;window.applyTheme(":/"+theme+"_theme.qss");window.show();
        QVERIFY(!window.m_sceneMap.isEmpty());
        auto* graphical=window.m_sceneMap.firstKey();auto* scene=window.m_sceneMap.value(graphical);
        scene->addFunctionBlock("TON",{200,200});const auto graph=scene->toXmlString();
        auto* text=window.m_project->findPou("CounterST");QVERIFY(text);
        window.openPouTab(text);
        auto* editor=window.m_mdiArea->activeSubWindow()->findChild<QPlainTextEdit*>("stEditor");QVERIFY(editor);
        editor->setPlainText("Out := 42;");QVERIFY(window.m_project->isDirty());
        auto* tabs=window.m_mdiArea->findChild<QTabBar*>();QVERIFY(tabs);
        QCoreApplication::processEvents();
        auto closeTab=[&](PouModel* pou) {
            int index=-1;
            for(int i=0;i<tabs->count();++i) if(tabs->tabText(i).endsWith(pou->name)) index=i;
            if(index<0) qFatal("Missing POU tab");
            tabs->moveTab(index,0); // Closing must still target the right document after reordering.
            auto* button=tabs->tabButton(0,QTabBar::RightSide);
            if(!button) button=tabs->tabButton(0,QTabBar::LeftSide);
            if(!button || !button->isVisible()) qFatal("Missing visible tab close button");
            QTest::mouseClick(button,Qt::LeftButton);
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            QCoreApplication::processEvents();
        };
        tabs->grab().save("/tmp/openplc-tabs-"+theme+".png");
        const int count=tabs->count();
        window.openPouTab(graphical); // Close the inactive text tab.
        closeTab(text);QCOMPARE(tabs->count(),count-1);
        QVERIFY(!window.m_subWinPouMap.values().contains(text));
        QCOMPARE(text->code,QString("Out := 42;"));QVERIFY(window.m_project->isDirty());
        window.openPouTab(text);
        QCOMPARE(window.m_mdiArea->activeSubWindow()->findChild<QPlainTextEdit*>("stEditor")->toPlainText(),text->code);
        closeTab(graphical);
        QCOMPARE(window.m_sceneMap.value(graphical),scene);QCOMPARE(scene->toXmlString(),graph);
        window.openPouTab(graphical);QCOMPARE(window.m_scene,scene);QVERIFY(scene->undoStack()->canUndo());
        // Saving a project still includes changes from closed editor tabs.
        closeTab(text);closeTab(graphical);
        QTemporaryDir dir;window.m_project->filePath=dir.filePath("closed.tizi");
        QVERIFY(window.m_projectManager->saveProject());
        ProjectModel reloaded;QVERIFY(reloaded.loadFromFile(window.m_project->filePath));
        QCOMPARE(reloaded.findPou(text->name)->code,QString("Out := 42;"));
        QCOMPARE(reloaded.findPou(graphical->name)->graphicalXml,graph);
    }
}

void EditorPersistenceTest::uiTypeDeclarations()
{
    QTemporaryDir dir;
    MainWindow window;
    auto* p = window.m_project;
    auto* f = p->addPou("typed", PouType::Function, PouLanguage::ST);
    f->variables = {{"N", "Input", "INT", "", ""}};
    f->code = "typed := N;";
    window.openPouTab(f);
    auto* ret = window.findChild<QLineEdit*>("pouReturnType"); QVERIFY(ret);
    p->clearDirty(); ret->setText("DINT"); QVERIFY(p->isDirty());
    auto* table = ret->parentWidget()->findChild<QTableWidget*>("varTable"); QVERIFY(table);
    auto* delegate = table->itemDelegateForColumn(3);
    auto* editor = delegate->createEditor(table, QStyleOptionViewItem(), table->model()->index(0, 3));
    auto* combo = qobject_cast<QComboBox*>(editor); QVERIFY(combo); QVERIFY(combo->isEditable());
    combo->setEditText("ARRAY [-2..2] OF INT");
    delegate->setModelData(combo, table->model(), table->model()->index(0, 3));
    delete editor;
    QCOMPARE(f->variables[0].type, QString("ARRAY [-2..2] OF INT"));
    auto* st = p->findPou("CounterST"); window.openPouTab(st);
    auto* textEditor = window.findChild<QPlainTextEdit*>("stEditor"); QVERIFY(textEditor);
    // Locate the declaration table associated with CounterST, not the function tab.
    QTableWidget* variables = nullptr;
    for (auto* candidate : window.findChildren<QTableWidget*>("varTable"))
        if (candidate->rowCount() == st->variables.size()) variables = candidate;
    QVERIFY(variables);
    p->clearDirty(); variables->item(2, 6)->setText("%MW4"); QVERIFY(p->isDirty());
    p->clearDirty(); variables->item(2, 7)->setText("RETAIN"); QVERIFY(p->isDirty());
    p->filePath = dir.filePath("ui.tizi"); QVERIFY(window.m_projectManager->saveProject());
    ProjectModel reload; QVERIFY(reload.loadFromFile(p->filePath));
    QCOMPARE(reload.findPou("typed")->returnType, QString("DINT"));
    QCOMPARE(reload.findPou("typed")->variables[0].type, QString("ARRAY [-2..2] OF INT"));
    QCOMPARE(reload.findPou("CounterST")->variables[2].address, QString("%MW4"));
    QCOMPARE(reload.findPou("CounterST")->variables[2].qualifier, QString("RETAIN"));
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    app.setOrganizationName("TiZiTests"); app.setApplicationName("Persistence");
    UiLanguage::instance().select("en");
    EditorPersistenceTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "editor_persistence_test.moc"

void EditorPersistenceTest::runtimeBuild(){
    const auto dir=qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
    if(dir.isEmpty())QSKIP("Set TIZI_RUNTIME_OUTPUT to generate production runtime integration images");
    QDir().mkpath(dir);QJsonObject artifacts;
    for(const QString mode:{QString("NCC"),QString("XCODE")}){
        ProjectModel p;p.projectName="RuntimeRegression_"+mode;p.driver="linux";p.targetType="Linux";p.mode=mode;
        auto* main=p.addPou("main",PouType::Program,PouLanguage::ST);
        main->variables={{"Count","Local","DINT","0",""},{"Input","Local","BOOL","",""},{"Output","Local","BOOL","",""},{"Message","Local","STRING","'hello'",""}};
        main->variables[1].address="%IX0.0";main->variables[2].address="%QX0.0";
        main->code="Count := Count + 1;\nOutput := Input AND (Count MOD 2 = 0);";
        const auto path=dir+"/"+mode+".tizi";QVERIFY(p.saveToFile(path));
        MainWindow w;QVERIFY(w.m_projectManager->openProject(path));w.buildProject();
        write(dir+"/"+mode+".log",w.m_consoleEdit->toPlainText().toUtf8());
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(),qPrintable(w.m_consoleEdit->toPlainText()));
        artifacts[mode]=w.m_lastBuildOutput;
    }
    write(dir+"/artifacts.json",QJsonDocument(artifacts).toJson());
}

static void toggleUcodeInput(SmartSimWidget* sim, int index)
{
    for (auto* label : sim->findChildren<QLabel*>()) {
        const auto bit = label->property("simDiIndex");
        if (bit.isValid() && bit.toInt() == index) {
            QSignalSpy refresh(sim, &SmartSimWidget::debugValuesChanged);
            QTest::mouseClick(label, Qt::LeftButton);
            QTRY_VERIFY(!refresh.isEmpty());
            return;
        }
    }
    QFAIL("missing input LED");
}

static void checkUcodeMemory(const QByteArray& image, const QJsonObject& map)
{
    // Cross-check host metadata with the production C loader, including zero-length banks.
    TzResource vm{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    const auto* bytes = reinterpret_cast<const uint8_t*>(image.constData());
    QCOMPARE(tz_resource_load(&vm, bytes, image.size(), 8, 8, state, sizeof state), TZ_RES_OK);
    const auto memory = map["memory"].toObject();
    const auto rom = memory["image"].toObject();
    const auto ram = memory["state"].toObject();
    QCOMPARE(rom["used_bytes"].toInt(), image.size());
    QCOMPARE(rom["code_bytes"].toInt(), int(vm.code_size));
    QCOMPARE(rom["header_bytes"].toInt() + rom["initial_bytes"].toInt(), int(vm.code - bytes) + (vm.build_id ? 4 : 0));
    QCOMPARE(rom["free_bytes"].toInt(), int(TZ_RESOURCE_MAX_IMAGE - image.size()));
    QCOMPARE(ram["used_bytes"].toInt(), int(vm.state_size));
    QCOMPARE(ram["free_bytes"].toInt(), int(TZ_RESOURCE_MAX_STATE - vm.state_size));
    const auto layout = ram["layout"].toObject();
    const QStringList banks{"W", "D", "MS", "F", "B", "UW", "UD", "SI", "USI", "UI", "UDI", "LI", "ULI", "LW", "LF"};
    for (int i = 0; i < banks.size(); ++i) {
        if ((bytes[5] < 12 && i >= 7) || (bytes[5] < 15 && i >= 11)) {
            QVERIFY(!layout.contains(banks[i]));
            continue;
        }
        QCOMPARE(layout[banks[i]]["offset"].toInt(-1), int(vm.offsets[i]));
    }
    QCOMPARE(layout["C"]["offset"].toInt(-1), int(vm.offsets[0]) - 2 * vm.counters);
    QCOMPARE(layout["T"]["bytes"].toInt(-1), 4 * vm.timers);
}

void EditorPersistenceTest::projectBuildModes()
{
    auto driver = DriverModes::read(DriverModes::directory({}, "Linux"));
    driver["mode"] = QJsonArray{"NCC", "UCODE", "XCODE", "UCODE"};
    QCOMPARE(DriverModes::supported(driver), QStringList({"UCODE", "NCC", "XCODE"}));
    QCOMPARE(DriverModes::preferred(driver), QString("UCODE"));
    auto config = DriverModes::compiler(driver, "UCODE");
    config["max_instruction_version"] = 6;
    driver["compiler"] = QJsonObject{{"ucode", config}};
    QCOMPARE(DriverModes::supported(driver).first(), QString("UCODE"));
    QCOMPARE(DriverModes::preferred(driver), QString("NCC"));
    config["max_image_bytes"] = 0;
    driver["compiler"] = QJsonObject{{"ucode", config}};
    QVERIFY(!DriverModes::supported(driver).contains("UCODE"));

    MainWindow w;
    QTimer::singleShot(0, [] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) qFatal("Expected new project dialog");
        auto guard = qScopeGuard([&] { dialog->reject(); });
        auto* drivers = dialog->findChild<QComboBox*>("newProjectDriver");
        auto* modes = dialog->findChild<QComboBox*>("newProjectMode");
        QVERIFY(drivers && modes);
        QCOMPARE(drivers->currentData().toString(), QString("linux"));
        QCOMPARE(modes->currentText(), QString("UCODE"));
        drivers->setCurrentIndex(drivers->findData("lpc824"));
        QCOMPARE(modes->count(), 1);
        QCOMPARE(modes->currentText(), QString("NCC"));
        QVERIFY(!modes->isEnabled());
        drivers->setCurrentIndex(drivers->findData("macos"));
        QCOMPARE(modes->findText("UCODE"), -1);
        drivers->setCurrentIndex(drivers->findData("linux"));
        QCOMPARE(modes->currentText(), QString("UCODE"));
        guard.dismiss();
        dialog->accept();
    });
    w.newProject();
    QCOMPARE(w.m_project->mode, QString("UCODE"));
    QCOMPARE(w.m_project->targetType, QString("Linux"));
    QCOMPARE(w.m_project->pous.size(), 1);

    QTemporaryDir tmp;
    const auto fixture = read(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_st.tizi");
    for (const QString& saved : QStringList{"NCC", "XCODE", ""}) {
        MainWindow old;
        const auto path = tmp.filePath("old" + saved + ".tizi");
        auto xml = fixture;
        if (saved.isEmpty()) xml.replace(" mode=\"UCODE\"", "");
        else xml.replace("mode=\"UCODE\"", "mode=\"" + saved.toUtf8() + "\"");
        write(path, xml);
        QVERIFY(old.m_projectManager->openProject(path));
        QScopedPointer<QWidget> props(old.createProjectPropertiesWidget());
        auto* modes = props->findChild<QComboBox*>("projectBuildMode");
        auto* drivers = props->findChild<QComboBox*>("projectDriver");
        QVERIFY(modes && drivers);
        QCOMPARE(modes->itemText(0), QString("UCODE"));
        QCOMPARE(modes->currentText(), saved.isEmpty() ? QString("NCC") : saved);
        QCOMPARE(modes->currentText(), old.m_project->mode);
        QVERIFY(!old.m_project->isDirty());
        QCOMPARE(read(path), xml);
        modes->setCurrentText("UCODE");
        drivers->setCurrentIndex(drivers->findData("lpc824"));
        QCOMPARE(modes->currentText(), QString("NCC"));
        QCOMPARE(old.m_project->mode, QString("NCC"));
    }
}

void EditorPersistenceTest::cleanAndRebuild()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto path = tmp.filePath("latch.tizi");
    const auto fixture = QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_st.tizi";
    QVERIFY(QFile::copy(fixture, path));
    MainWindow w;
    auto* clean = w.findChild<QAction*>("cleanBuildAction");
    auto* rebuild = w.findChild<QAction*>("rebuildAction");
    QVERIFY(clean && rebuild);
    QVERIFY(w.m_projectManager->openProject(path));
    w.buildProject();
    const auto image = w.m_lastBuildOutput;
    const auto data = w.currentUcodeImage();
    QVERIFY2(!data.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto dir = QFileInfo(image).absolutePath();
    const auto map = dir + "/plc_program.map.json";
    const auto st = dir + "/project.st";
    const auto note = dir + "/notes.txt";
    const auto source = read(path);
    write(note, "keep");
    QVERIFY(QFileInfo::exists(map) && QFileInfo::exists(st));

    // Same display name and filename in another folder must be independent.
    QTemporaryDir other;
    const auto second = other.filePath("latch.tizi");
    QVERIFY(QFile::copy(path, second));
    MainWindow peer;
    QVERIFY(peer.m_projectManager->openProject(second));
    peer.buildProject();
    QVERIFY2(!peer.m_lastBuildOutput.isEmpty(), qPrintable(peer.m_consoleEdit->toPlainText()));
    QVERIFY(peer.m_lastBuildOutput != image);
    w.openSmartSim();
    w.downloadProject();
    QVERIFY(w.m_smartSimWindow && w.m_smartSimWindow->programReady());
    clean->trigger();
    QVERIFY(w.m_lastBuildOutput.isEmpty() && w.m_lastBuildIdentity.isEmpty());
    QVERIFY(w.m_lastUcodeMap.isEmpty() && w.currentUcodeImage().isEmpty());
    QVERIFY(w.m_ucodeSourceHash.isEmpty() && w.m_ucodeBuildLines.isEmpty());
    QVERIFY(!QFileInfo::exists(image) && !QFileInfo::exists(map) && !QFileInfo::exists(st));
    QCOMPARE(read(note), QByteArray("keep"));
    QCOMPARE(read(path), source);
    QCOMPARE(peer.currentUcodeImage(), data);
    w.downloadProject();
    QVERIFY(w.m_smartSimWindow->programReady());
    QVERIFY(w.m_smartSimWindow->stepProgram());
    QVERIFY(w.cleanBuild());
    rebuild->trigger();
    QCOMPARE(w.currentUcodeImage(), data);
    write(image, "damaged");
    QVERIFY(w.currentUcodeImage().isEmpty());
    rebuild->trigger();
    QCOMPARE(read(image), data);

    // An unsafe output must stop Rebuild before it saves edits or invokes tools.
    QVERIFY(QFile::remove(map));
    QVERIFY(QDir().mkdir(map));
    w.closeAllPouTabs();
    w.m_project->pous.first()->code = "Motor := ;";
    w.m_project->markDirty();
    rebuild->trigger();
    QVERIFY(w.m_consoleEdit->toPlainText().contains("Cannot safely clean"));
    QVERIFY(w.m_lastBuildOutput.isEmpty() && w.m_project->isDirty());
    QCOMPARE(read(path), source);
    QVERIFY(QDir().rmdir(map));
#ifdef Q_OS_UNIX
    QVERIFY(QFile::link(path, map));
    QVERIFY(!w.cleanBuild());
    QCOMPARE(read(path), source);
    QVERIFY(QFile::remove(map));
#endif
    rebuild->trigger();
    QVERIFY(w.m_lastBuildOutput.isEmpty() && w.currentUcodeImage().isEmpty());
    QVERIFY(!QFileInfo::exists(image) && !QFileInfo::exists(map));
    QVERIFY2(w.m_consoleEdit->toPlainText().contains("project.st:"), qPrintable(w.m_consoleEdit->toPlainText()));
    QVERIFY(!w.m_ucodeBuildLines.isEmpty());
    QCOMPARE(read(note), QByteArray("keep"));
    QVERIFY(QFile::remove(note));

    // The inventory survives closing an editor, and a mode change isolates native artifacts.
    const auto peerImage = peer.m_lastBuildOutput;
    peer.closeAllPouTabs();
    peer.m_project->mode = "NCC";
    peer.m_project->markDirty();
    peer.buildProject();
    QVERIFY2(!peer.m_lastBuildOutput.isEmpty(), qPrintable(peer.m_consoleEdit->toPlainText()));
    const auto nativeDir = QFileInfo(peer.m_lastBuildOutput).absolutePath();
    const auto nativeImage = peer.m_lastBuildOutput;
    QVERIFY(QFileInfo::exists(nativeDir + "/plc_debug.c.json"));
    QVERIFY(QFileInfo::exists(peerImage));
    MainWindow reopened;
    QVERIFY(reopened.m_projectManager->openProject(second));
    QVERIFY(reopened.cleanBuild());
    QVERIFY(!QFileInfo::exists(nativeImage) && !QFileInfo::exists(nativeDir + "/out_c"));
    QVERIFY(!QFileInfo::exists(nativeDir + "/plc_debug.c.json"));
    QVERIFY(QFileInfo::exists(peerImage));
    reopened.m_project->mode = "UCODE";
    QVERIFY(reopened.cleanBuild());
    QVERIFY(!QFileInfo::exists(peerImage));
}

void EditorPersistenceTest::projectSchedule()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("schedule.tizi");
    write(path, R"(<TiZiProject name="Sched" driver="linux" targetType="Linux" mode="UCODE">
      <pou name="Logic" type="program" language="ST"><variables>
      <var name="Total" class="External" type="INT"/></variables>
      <code>Total := Total + 1;</code></pou></TiZiProject>)");
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    auto* project = w.m_project;
    ProjectScheduleDialog dialog(project);
    auto* tree = dialog.findChild<QTreeWidget*>("scheduleTree");
    auto* cfg = tree->topLevelItem(0);
    auto* resource = cfg->child(0);
    auto* task = resource->child(0);
    auto set = [&](QTreeWidgetItem* item, int column, const QString& text) {
        auto* edit = qobject_cast<QLineEdit*>(tree->itemWidget(item, column));
        QVERIFY(edit);
        edit->setText(text);
    };
    auto add = [&](const QString& tag, QTreeWidgetItem* parent) {
        tree->setCurrentItem(parent);
        dialog.findChild<QPushButton*>("add_" + tag)->click();
        return tree->currentItem();
    };
    set(resource, 1, "cpu1");
    set(task, 2, "T#0ms");
    dialog.accept();
    QVERIFY(!project->hasSchedule());
    QVERIFY(!dialog.findChild<QLabel*>("scheduleError")->text().isEmpty());
    set(task, 2, "T#20ms");
    set(task, 3, "3");
    auto* fast = add("task", resource);
    set(fast, 1, "fast_task");
    set(add("pouInstance", fast), 1, "fast_instance");
    auto* shared = add("variable", cfg);
    set(shared, 1, "Total");
    set(shared, 2, "INT");
    set(shared, 3, "7");
    auto* duplicate = add("variable", resource);
    set(duplicate, 1, "total");
    dialog.accept();
    QVERIFY(!project->hasSchedule());
    tree->setCurrentItem(duplicate);
    dialog.findChild<QPushButton*>("removeScheduleItem")->click();
    dialog.accept();
    QVERIFY2(dialog.result() == QDialog::Accepted, qPrintable(dialog.findChild<QLabel*>("scheduleError")->text()));
    QVERIFY(project->isDirty());
    QVERIFY(w.m_projectManager->saveProject());
    ProjectModel saved;
    QVERIFY(saved.loadFromFile(path));
    QVERIFY(saved.hasSchedule());
    const auto st = StGenerator::fromXml(QString::fromUtf8(read(path)), false, true);
    QVERIFY(st.contains("RESOURCE cpu1 ON PLC"));
    QVERIFY(st.contains("Total : INT := 7;"));
    QVERIFY(st.contains("PROGRAM fast_instance WITH fast_task : Logic;"));
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    QCOMPARE(w.m_lastUcodeMap["tasks"].toArray().size(), 2);
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    for (int expected : {9, 10, 12}) {
        QVERIFY(sim->stepProgram());
        bool matched = false;
        for (const auto& v : w.m_lastDebugValues)
            if (v.name == "GLOBAL.TOTAL") matched = v.value.toInt() == expected;
        QVERIFY(matched);
    }

    const auto xml = tmp.filePath("import.xml");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_values.tizi", xml));
    ProjectModel imported;
    QVERIFY(imported.loadFromFile(xml));
    QVERIFY(imported.hasSchedule());
    ProjectScheduleDialog edit(&imported);
    tree = edit.findChild<QTreeWidget*>("scheduleTree");
    auto* original = tree->topLevelItem(0);
    set(original, 1, "edited_config");
    edit.accept();
    QVERIFY2(edit.result() == QDialog::Accepted, qPrintable(edit.findChild<QLabel*>("scheduleError")->text()));
    QVERIFY(imported.saveToFile(xml));
    QVERIFY(imported.loadFromFile(xml));
    QCOMPARE(imported.configurations.documentElement().firstChildElement().attribute("name"), QString("edited_config"));
    ProjectScheduleDialog cancel(&imported);
    tree = cancel.findChild<QTreeWidget*>("scheduleTree");
    set(tree->topLevelItem(0), 1, "cancelled");
    cancel.reject();
    QCOMPARE(imported.configurations.documentElement().firstChildElement().attribute("name"), QString("edited_config"));
}

void EditorPersistenceTest::firmwareIl()
{
    QTemporaryDir tmp;
    const auto file = tmp.filePath("filter-il.tizi");
    ProjectModel project;
    project.mode = "UCODE";
    project.driver = "linux";
    project.projectName = "FilterIL";
    auto* pou = project.addPou("Logic", PouType::Program, PouLanguage::IL);
    VariableDecl input;
    input.name = "SignalIn"; input.type = "BOOL"; input.varClass = "Local";
    pou->variables << input;
    LibraryTextEdit editor(&project, pou);
    editor.setPlainText("SignalIn");
    editor.selectAll();
    editor.insertBlock("TZ_DI_FILTER");
    pou->code = editor.toPlainText() + "\nLD TZ_DI_FILTER_0.Q\nST SignalIn";
    QVERIFY(project.saveToFile(file));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(file));
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    QCOMPARE(w.m_lastUcodeMap["firmware"].toArray().size(), 1);
}

void EditorPersistenceTest::firmwareFbd()
{
    QTemporaryDir tmp;
    const auto file = tmp.filePath("filter-fbd.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_filter_fbd.tizi", file));
    MainWindow w;
    w.show();
    QVERIFY(w.m_projectManager->openProject(file));
    auto* pou = w.m_project->pous.first();
    w.openPouTab(pou);
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    QCOMPARE(w.m_lastUcodeMap["firmware"].toArray().size(), 1);
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto* scene = w.m_sceneMap.value(pou);
    QVERIFY(scene && scene->selectTarget("3:Q>4:"));
    const auto points = w.currentLinePoints();
    QVERIFY(!points.isEmpty());
    sim->setConditionalBreakpoints(points, "MAIN_INSTANCE.RAWINPUT", "==", true);
    QTRY_COMPARE(w.m_conditionalPoints, points);
    QVERIFY(sim->stepProgram());
    QVERIFY(!w.m_scanSuspended);
    toggleUcodeInput(sim, 0);
    QVERIFY(sim->stepProgram());
    QVERIFY(w.m_scanSuspended);
    QCOMPARE(scene->selectedTarget(), QString("3:Q>4:"));
    w.toggleUcodeBreakpoint();
    QTRY_VERIFY(w.m_conditionalPoints.isEmpty());
    for (int i = 0; i < 3; ++i) QVERIFY(sim->stepProgram());
    for (const auto& var : w.m_lastDebugValues)
        if (var.name == "MAIN_INSTANCE.FILTERED") { QVERIFY(var.value.toBool()); return; }
    QFAIL("missing output");
}

void EditorPersistenceTest::sfcBreakpoints()
{
    QTemporaryDir tmp;
    const auto file = tmp.filePath("steps.tizi");
    ProjectModel imported;
    QVERIFY(imported.loadFromFile(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/plcopen_sfc_multi_actionblock.tizi"));
    imported.mode = "UCODE";
    imported.driver = "linux";
    QVERIFY(imported.saveToFile(file));
    MainWindow w;
    w.show();
    QVERIFY(w.m_projectManager->openProject(file));
    auto* pou = w.m_project->pous.first();
    w.openPouTab(pou);
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto* scene = w.m_sceneMap.value(pou);
    QVERIFY(scene && scene->selectElement(1));
    QVERIFY(!w.currentLinePoints().isEmpty());
    const QString wire = "1:ACTION>2:IN:0";
    QVERIFY(scene->selectTarget(wire));
    w.toggleUcodeBreakpoint();
    QTRY_VERIFY(!w.m_breakpoints.isEmpty());
    QVERIFY(sim->stepProgram());
    QVERIFY(w.m_scanSuspended);
    QCOMPARE(scene->selectedTarget(), wire);
}

void EditorPersistenceTest::graphBreakpoints()
{
    QTemporaryDir tmp;
    const auto file = tmp.filePath("graph.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_ld.tizi", file));
    MainWindow w;
    w.show();
    QVERIFY(w.m_projectManager->openProject(file));
    auto* pou = w.m_project->pous.first();
    w.openPouTab(pou);
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto graph = w.m_lastUcodeMap["graph"].toArray();
    QVERIFY(!graph.isEmpty());
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto* scene = w.m_sceneMap.value(pou);
    QVERIFY(scene);
    QVERIFY(scene->selectElement(8));
    const auto block = w.currentLinePoints();
    QVERIFY(!block.isEmpty());
    w.toggleUcodeBreakpoint();
    QTRY_COMPARE(w.m_breakpoints, block);
    w.toggleUcodeBreakpoint();
    QTRY_VERIFY(w.m_breakpoints.isEmpty());
    const QString wire = "7:>8:PT";
    QVERIFY(scene->selectTarget(wire));
    QCOMPARE(scene->selectedTarget(), wire);
    w.toggleUcodeBreakpoint();
    QTRY_COMPARE(w.m_breakpoints, block);
    QVERIFY(sim->stepProgram());
    QVERIFY(w.m_scanSuspended);
    QCOMPARE(w.m_executionPc, block.first());
    QCOMPARE(scene->selectedTarget(), wire);
    w.toggleUcodeBreakpoint();
    QTRY_VERIFY(w.m_breakpoints.isEmpty());
    QVERIFY(sim->stepProgram());
    QVERIFY(!w.m_scanSuspended);
    QVERIFY(scene->selectTarget("8:Q>9:"));
    QVERIFY(!w.currentLinePoints().isEmpty());
    w.m_project->markDirty();
    QVERIFY(w.currentLinePoints().isEmpty());
}

void EditorPersistenceTest::diagramNetworks()
{
    PlcOpenViewer scene;
    auto graph=ldBody().replace("localId=\"3\"","localId=\"0\"");
    scene.loadFromXmlString(graph);
    QCOMPARE(scene.networks().size(),2);
    QCOMPARE(scene.networks()[0].members,QList<int>({1,2}));
    QCOMPARE(scene.networks()[1].members,QList<int>({0}));
    QSignalSpy changed(&scene,&LadderScene::contentChanged);
    const QString note="电机 <启动> &\n停止";
    scene.setNetworkComment(0,note);
    QVERIFY(!changed.isEmpty());
    QCOMPARE(scene.networks()[0].comment,note);
    scene.undoStack()->undo();
    QVERIFY(scene.networks()[0].comment.isEmpty());
    scene.undoStack()->redo();
    const auto xml=scene.toXmlString();
    QVERIFY(xml.contains("keep extension/comment"));
    scene.loadFromXmlString(xml);
    QCOMPARE(scene.networks()[0].comment,note);
    auto* moved=item<ContactItem>(scene,0);
    QVERIFY(moved);
    moved->setY(-40);
    QTRY_COMPARE(scene.networks()[1].comment,note);
    scene.setNetworkComment(1,{});
    QVERIFY(!scene.toXmlString().contains("urn:tizi:network-note"));
    scene.loadFromXmlString(R"(FBD
<FBD><connector localId="1" name="Route"><position x="10" y="10"/></connector>
<continuation localId="2" name="route"><position x="200" y="70"/></continuation></FBD>)");
    QCOMPARE(scene.networks().size(),1);
    scene.setNetworkComment(0,"FBD note");
    scene.loadFromXmlString(scene.toXmlString());
    QCOMPARE(scene.networks()[0].comment,QString("FBD note"));
}

void EditorPersistenceTest::indexedRoutes()
{
    QGraphicsScene scene;
    QMap<int,QGraphicsItem*> items;
    for (int i=0; i<26; ++i) items[i]=scene.addRect(-540+i*42,-10,24,20);
    const QList<QPointF> straight{{-600,0},{600,0}};
    const WireRouter::Terminal a{-1,{1,0}}, b{-2,{-1,0}};
    const auto route=WireRouter(items).avoid(straight,a,b);
    QVERIFY(route.size()>2);
    for (int i=0; i<1500; ++i) items[i+100]=scene.addRect(100*i,1300,20,20);
    items[2000]=scene.addRect(-20000,500,40000,12);
    WireRouter router(items);
    QCOMPARE(router.avoid(straight,a,b),route);
    const auto stroke=QPainterPathStroker().createStroke(WireGeometry::path(route));
    for (int i=0; i<26; ++i)
        QVERIFY(!stroke.intersects(items[i]->sceneBoundingRect()));
}

void EditorPersistenceTest::projectExchange()
{
    QTemporaryDir dir;
    ProjectModel project;
    project.projectName="Exchange";
    project.mode="UCODE";
    auto* main=project.addPou("Motor",PouType::Program,PouLanguage::ST);
    main->taskPeriodMs=25;
    main->variables.append(VariableDecl{"InputBit","Local","BOOL","","信号,\"a\"\n中文"});
    main->variables.first().address="%IX0.1";
    main->variables.append(VariableDecl{"Buffer","Local","ARRAY [1..2] OF INT"});
    main->variables.last().qualifier="RETAIN PERSISTENT";
    main->code="(* test <&> *)";
    auto* other=project.addPou("Second",PouType::Program,PouLanguage::IL);
    other->code="LD TRUE";
    const auto source=dir.filePath("test.tizi"), output=dir.filePath("test.xml");
    QVERIFY(project.saveToFile(source));
    const auto original=read(source);
    main->code+="\n(* pending changes *)";
    project.markDirty();
    QVERIFY(!project.exportPlcOpen(source));
    QVERIFY2(project.exportPlcOpen(output),qPrintable(project.errorString()));
    QCOMPARE(project.filePath,source);
    QVERIFY(project.isDirty());
    QCOMPARE(read(source),original);
    auto xml=read(output);
    QVERIFY(xml.contains("urn:tizi:build"));
    QVERIFY(xml.contains("T#25ms"));
    QCOMPARE(xml.count("<pouInstance "),2);
    ProjectModel imported;
    QVERIFY2(imported.loadFromFile(output),qPrintable(imported.errorString()));
    QCOMPARE(imported.mode,project.mode);
    auto* motor=imported.findPou("Motor");
    QVERIFY(motor);
    QCOMPARE(motor->code,main->code);
    QCOMPARE(motor->variables.first().address,QString("%IX0.1"));
    QCOMPARE(motor->variables.first().comment,main->variables.first().comment);
    auto csv=ProjectEdits(project).csv();
    main->variables.clear();
    ProjectEdits edit(project);
    QCOMPARE(edit.importCsv(csv),2);
    QVERIFY(main->variables.isEmpty());
    edit.apply();
    QCOMPARE(main->variables.first().comment,motor->variables.first().comment);
    QCOMPARE(main->variables.first().address,QString("%IX0.1"));
    QCOMPARE(main->variables.last().qualifier,QString("RETAIN PERSISTENT"));
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).importCsv(csv+"Motor,Flag,Local,BOOL,,,,RETAIN NON_RETAIN"),QString);
    auto bad=csv;
    bad.replace("信号","覆盖");
    bad+="Motor,inputbit,Local,BOOL,,,,\r\n";
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).importCsv(bad),QString);
    QCOMPARE(main->variables.first().comment,motor->variables.first().comment);
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).importCsv(csv+"\"unclosed"),QString);
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).importCsv(csv+"Unknown,X,Local,BOOL,,,,"),QString);
    ProjectEdits binding(imported);
    binding.rename(motor,{},"Drive");
    binding.apply();
    QVERIFY(imported.configurations.toString().contains("typeName=\"Drive\""));
    QVERIFY(imported.exportPlcOpen(dir.filePath("again.xml")));
    QCOMPARE(read(dir.filePath("again.xml")).count("<TiZiBuild "),1);

    // Export a real diagram with a network note and compile it from the XML.
    ProjectModel drawing;
    drawing.mode="UCODE";
    auto* circuit=drawing.addPou("Circuit",PouType::Program,PouLanguage::FBD);
    circuit->variables={{"X","Local","BOOL"},{"Y","Local","BOOL"}};
    PlcOpenViewer scene;
    scene.loadFromXmlString(R"(FBD
<FBD><inVariable localId="0"><position x="10" y="30"/><expression>X</expression></inVariable>
<outVariable localId="1"><position x="150" y="30"/><connectionPointIn><connection refLocalId="0"/></connectionPointIn>
<expression>Y</expression></outVariable></FBD>)");
    scene.setNetworkComment(0,"documentation only");
    circuit->graphicalXml=scene.toXmlString();
    QVERIFY(drawing.exportPlcOpen(output));
    const auto exported=read(output);
    QVERIFY(exported.contains("documentation only"));
    const auto st=StGenerator::fromXml(QString::fromUtf8(exported),false,true);
    QVERIFY2(st.contains("Y := X;"),qPrintable(StGenerator::lastError()+st));
    QVERIFY(!st.contains("documentation only"));
    circuit->graphicalXml="LD\n<LD/>";
    QVERIFY(!drawing.exportPlcOpen(output));
    QCOMPARE(read(output),exported);
}

void EditorPersistenceTest::projectRefactoring()
{
    ProjectModel project;
    auto* block=project.addPou("Gate",PouType::FunctionBlock,PouLanguage::ST);
    block->variables.append(VariableDecl{"Permit","Input","BOOL"});
    block->code="IF permit THEN (* Permit *) END_IF;";
    auto* main=project.addPou("Logic",PouType::Program,PouLanguage::ST);
    main->variables.append(VariableDecl{"g","Local","Gate"});
    main->variables.append(VariableDecl{"Permit","Local","BOOL"});
    main->code="g(Permit := Permit); Permit := g.Permit AND other.Permit; // Permit\ns := 'Permit';";
    auto* graph=project.addPou("Graph",PouType::Program,PouLanguage::FBD);
    graph->graphicalXml=R"(FBD
<FBD><block localId="1" typeName="Gate"><inputVariables><variable formalParameter="Permit"/></inputVariables></block>
<block localId="2" typeName="Other"><inputVariables><variable formalParameter="Permit"/></inputVariables></block></FBD>)";
    ProjectEdits edits(project);
    edits.rename(block,"Permit","Enabled");
    QCOMPARE(block->variables[0].name,QString("Permit"));
    edits.apply();
    QCOMPARE(block->code,QString("IF Enabled THEN (* Permit *) END_IF;"));
    QCOMPARE(main->code,QString("g(Enabled := Permit); Permit := g.Enabled AND other.Permit; // Permit\ns := 'Permit';"));
    QCOMPARE(graph->graphicalXml.count("formalParameter=\"Enabled\""),1);
    QCOMPARE(graph->graphicalXml.count("formalParameter=\"Permit\""),1);
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).rename(block,{},"TON"),QString);
    ProjectEdits type(project);
    type.rename(block,{},"interlock");
    type.apply();
    QCOMPARE(main->variables[0].type,QString("interlock"));
    QVERIFY(graph->graphicalXml.contains("typeName=\"interlock\""));
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).rename(main,"Permit","G"),QString);
    QVERIFY_EXCEPTION_THROWN(ProjectEdits(project).rename(main,"Permit","END_IF"),QString);
    auto* ld=project.addPou("Ladder",PouType::Program,PouLanguage::LD);
    ld->variables.append(VariableDecl{"X","Local","BOOL"});
    ld->graphicalXml=ldBody();
    ProjectEdits local(project);
    local.rename(ld,"X","Power");
    local.apply();
    QVERIFY(ld->graphicalXml.contains("<variable>Power</variable>"));
    QCOMPARE(ProjectEdits(project).find("power",false,true).size(),2);
    QVERIFY(ProjectEdits(project).find("power",true,true).isEmpty());
    const QString value="Updated";
    ProjectEdits replace(project);
    QCOMPARE(replace.find("extension",true,true,&value).size(),1);
    replace.apply();
    QVERIFY(ld->graphicalXml.contains("Updated/comment"));
}

void EditorPersistenceTest::projectSearchUi()
{
    MainWindow window;
    window.show();
    auto* pou=window.m_project->addPou("SearchDemo",PouType::Program,PouLanguage::ST);
    pou->variables.append(VariableDecl{"Light","Local","BOOL"});
    pou->code="Light := TRUE;";
    window.openPouTab(pou);
    QTimer::singleShot(0,&window,[&] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        dialog->findChild<QLineEdit*>("projectQuery")->setText("Light");
        QTimer::singleShot(380,dialog,[dialog] { dialog->accept(); });
    });
    window.projectSearch();
    auto* tab=window.m_subWinPouMap.key(pou);
    auto* editor=tab->findChild<QPlainTextEdit*>("stEditor");
    QCOMPARE(editor->textCursor().selectedText(),QString("Light"));
    ProjectEdits edit(*window.m_project);
    edit.rename(pou,"Light","Lamp");
    window.applyProjectEdits(edit);
    QCOMPARE(editor->toPlainText(),QString("Lamp := TRUE;"));
    QCOMPARE(tab->findChild<QTableWidget*>("varTable")->item(0,1)->text(),QString("Lamp"));
    QVERIFY(window.m_project->isDirty());

    auto* rungs=window.m_project->addPou("Rungs",PouType::Program,PouLanguage::LD);
    rungs->graphicalXml=ldBody();
    window.openPouTab(rungs);
    auto* scene=window.m_sceneMap.value(rungs);
    scene->setNetworkComment(0,"undo check");
    QCOMPARE(window.m_scene,scene);
    QVERIFY(window.m_aUndo->isEnabled());
    auto* view=scene->views().first();
    window.activateWindow();
    view->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow() && view->hasFocus(),1500);
    QTest::keyClick(view,Qt::Key_Z,Qt::ControlModifier);
    QVERIFY(scene->networks().first().comment.isEmpty());
    window.m_aRedo->trigger();
    QCOMPARE(scene->networks().first().comment,QString("undo check"));
    ProjectManager::syncScenesBeforeSave(window.m_sceneMap);
    ProjectEdits replace(*window.m_project);
    const QString newValue="updated";
    QCOMPARE(replace.find("undo check",true,false,&newValue).size(),1);
    window.applyProjectEdits(replace);
    QCOMPARE(scene->networks().first().comment,newValue);
    QVERIFY(!scene->undoStack()->canUndo());
}

void EditorPersistenceTest::smartSimDeviceWords()
{
    QTemporaryDir dir;
    const auto path = dir.filePath("device.tizi");
    write(path, R"XML(<TiZiProject name="Words" targetType="Linux" driver="linux" mode="UCODE">
    <pou name="Main" type="program" language="ST"><variables>
    <var name="wordIo" class="Local" type="TZ_IO_WORD"/>
    <var name="raw" class="Local" type="DINT"/>
    </variables><code><![CDATA[wordIo(CHANNEL := 0, VALUE := raw);
raw := wordIo.OUT;
]]></code></pou></TiZiProject>)XML");
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.buildProject();
    QVERIFY2(!w.currentUcodeImage().isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto* ai = sim->findChild<QProgressBar*>("simAI0");
    auto* ao = sim->findChild<QProgressBar*>("simAO0");
    QVERIFY(ai && ao);
    QTimer::singleShot(0, [] {
        auto* dlg = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        QVERIFY(dlg);
        dlg->setIntValue(2312);
        dlg->accept();
    });
    QTest::mouseClick(ai, Qt::LeftButton);
    QTRY_COMPARE(ai->value(), 2312);
    QVERIFY(sim->stepProgram());
    QVERIFY(sim->stepProgram());
    QCOMPARE(ao->value(), 2312);
    QVERIFY(sim->resetProgram());
    QCOMPARE(ao->value(), 0);
}

void EditorPersistenceTest::smartSimMappings()
{
    QTemporaryDir dir;
    const auto path = dir.filePath("mapped.tizi");
    write(path, R"XML(<TiZiProject name="Mapped" targetType="Linux" driver="linux" mode="UCODE">
    <pou name="Main" type="program" language="ST"><variables>
    <var name="button1" class="Local" type="BOOL"/>
    <var name="lamp1" class="Local" type="BOOL"/>
    <var name="volts1" class="Local" type="REAL"/>
    <var name="volts2" class="Local" type="REAL"/>
    <var name="mv1" class="Local" type="INT"/>
    <var name="mv2" class="Local" type="INT"/>
    <var name="count1" class="Local" type="INT"/>
    </variables><code><![CDATA[lamp1 := button1;
volts2 := volts1;
mv2 := mv1;
count1 := count1 + 1;
]]></code></pou></TiZiProject>)XML");
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.buildProject();
    QVERIFY2(!w.currentUcodeImage().isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto select = [&](const QString& name) {
        for (int i=0; i<w.m_lastDebugValues.size(); ++i) {
            if (w.m_lastDebugValues[i].name.section('.', -1) == name) {
                w.m_debuggerTable->selectRow(i);
                return;
            }
        }
        QFAIL(qPrintable("No variable " + name));
    };
    auto assign = [&](const QString& name, const QString& role, int index) {
        select(name);
        w.addDebuggerVariableToSimIo(role, index);
        QCOMPARE(w.m_debuggerTable->item(w.m_debuggerTable->currentRow(), 4)->text(), role+QString::number(index));
    };
    assign("BUTTON1","DI",13);
    assign("LAMP1","DO",15);
    auto* di = sim->findChild<QLabel*>("simDI13");
    auto* dout = sim->findChild<QLabel*>("simDO15");
    QVERIFY(di && dout);
    toggleUcodeInput(sim,13);
    QTRY_VERIFY(di->styleSheet().contains("#22c55e"));
    QVERIFY(sim->stepProgram());
    QVERIFY(dout->styleSheet().contains("#38bdf8"));
    assign("LAMP1","DO",8);
    QVERIFY(!dout->styleSheet().contains("#38bdf8"));
    auto* moved = sim->findChild<QLabel*>("simDO8");
    QVERIFY(moved->styleSheet().contains("#38bdf8"));
    toggleUcodeInput(sim,13);
    QVERIFY(sim->stepProgram());
    QVERIFY(!moved->styleSheet().contains("#38bdf8"));
    toggleUcodeInput(sim,13);
    select("BUTTON1");
    w.removeDebuggerVariableFromSimIo();
    QTRY_VERIFY(!w.m_lastDebugValues.at(w.m_debuggerTable->currentRow()).forced);
    QVERIFY(!di->styleSheet().contains("#22c55e"));

    auto analog = [&](QString input, QString output, double value, int mv) {
        assign(input,"AI",2);
        assign(output,"AO",3);
        auto* ai = sim->findChild<QProgressBar*>("simAI2");
        auto* ao = sim->findChild<QProgressBar*>("simAO3");
        QVERIFY(ai && ao);
        QTimer::singleShot(0, [value] {
            auto* dlg = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            QVERIFY(dlg);
            dlg->setDoubleValue(value);
            dlg->accept();
        });
        QTest::mouseClick(ai,Qt::LeftButton);
        QTRY_COMPARE(ai->value(),mv);
        QVERIFY(sim->stepProgram());
        QCOMPARE(ao->value(),mv);
        w.removeDebuggerVariableFromSimIo();
        QCOMPARE(ao->value(),0);
    };
    analog("VOLTS1","VOLTS2",3.125,3125);
    analog("MV1","MV2",7,7);
    select("COUNT1");
    int count = w.m_lastDebugValues.at(w.m_debuggerTable->currentRow()).value.toInt();
    QVERIFY(count>0);
    QVERIFY(sim->onlineChange(w.currentUcodeImage(), w.m_lastUcodeMap));
    QVERIFY(sim->stepProgram());
    select("COUNT1");
    QCOMPARE(w.m_lastDebugValues.at(w.m_debuggerTable->currentRow()).value.toInt(),count+1);
}

void EditorPersistenceTest::deployment()
{
    const auto binary = qEnvironmentVariable("TIZI_RUNTIME_BIN");
    if (binary.isEmpty()) QSKIP("Requires Linux Runtime");
    QTemporaryDir dir;
    const auto file = dir.filePath("deploy.tizi");
    write(file, read(QString(TIZI_TEST_SOURCE_DIR)+"/tests/fixtures/ucode_latch_st.tizi"));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(file));
    w.buildProject();
    QVERIFY(!w.currentUcodeImage().isEmpty());
    QProcess server;
    server.start(binary, {"--port","0","--store",dir.path()});
    QVERIFY(server.waitForStarted());
    QVERIFY(server.waitForReadyRead(5000));
    const auto addr = QRegularExpression("127.0.0.1:([0-9]+)").match(QString::fromUtf8(server.readAllStandardOutput()));
    QVERIFY(addr.hasMatch());
    w.m_plcUri = "tcp://" + addr.captured(0);
    QVERIFY(w.connectDevice(w.m_plcUri));
    QTRY_VERIFY(w.m_deviceDebug->isConnected());
    auto deploy = [&](int action) {
        QTimer timer;
        int elapsed = 0;
        bool clicked = false;
        connect(&timer, &QTimer::timeout, &w, [&] {
            auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dlg) return;
            if (++elapsed > 300) { dlg->reject(); return; }
            if (auto* box = qobject_cast<QMessageBox*>(dlg)) {
                if (box->button(QMessageBox::Yes)) box->button(QMessageBox::Yes)->click();
                else box->reject();
                return;
            }
            auto* button = dlg->findChild<QPushButton*>("deploy"+QString::number(action));
            if (!button || !button->isEnabled()) return;
            if (clicked) { dlg->reject(); return; }
            dlg->findChild<QCheckBox*>()->setChecked(true);
            clicked = true;
            QTimer::singleShot(0, button, &QPushButton::click);
        });
        timer.start(20);
        w.openDeployment();
        timer.stop();
        QVERIFY(clicked);
        QTRY_VERIFY(w.m_deviceDebug->ucodeActive());
    };
    deploy(5);
    const auto first = read(dir.filePath("program.bin"));
    QVERIFY(first.startsWith("TZDP"));
    QVERIFY(first.contains(read(file)));
    w.m_deviceDebug->control("start");
    QTRY_VERIFY(w.m_runState == PlcRunState::Running);
    deploy(6);
    QCOMPARE(read(dir.filePath("previous.bin")),first);
    QTRY_VERIFY(w.m_runState == PlcRunState::Running);
    w.m_deviceDebug->disconnectDevice();
    server.terminate();
    QVERIFY(server.waitForFinished());
}

void EditorPersistenceTest::ucodeModern()
{
    QTemporaryDir tmp;
    const auto file = tmp.filePath("modern.tizi");
    write(file, R"XML(<TiZiProject name="Modern" targetType="Linux" driver="linux" mode="UCODE">
    <dataTypes><dataType name="Packet"><baseType><struct>
        <variable name="reading"><type><DINT/></type></variable>
    </struct></baseType></dataType></dataTypes>
    <pou name="Main" type="program" language="ST"><variables>
    <var name="Sample1" class="Local" type="Packet"/>
    <var name="stamp" class="Local" type="DT"/>
    <var name="label1" class="Local" type="WSTRING[8]"/>
    <var name="range1" class="Local" type="TZ_RANGE"/>
    <var name="ok1" class="Local" type="BOOL"/>
    </variables><code><![CDATA[stamp := RTC();
label1 := LEFT("你好PLC", 3); (* Sample1.reading *)
range1(VALUE := DINT#20, LOW := DINT#2, HIGH := DINT#9);
Sample1.reading := range1.OUT;
ok1 := Sample1.reading = 9 AND NOT range1.VALID;
]]></code></pou>
    <configurations><configuration name="config"><resource name="res">
    <task name="first" startup="true" watchdog="T#10ms"><pouInstance name="primary" typeName="Main"/></task>
    </resource></configuration></configurations></TiZiProject>)XML");
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(file));
    TypeEditor types(w.m_project, &w);
    auto* table = types.findChild<QTableWidget*>("typeTable");
    QCOMPARE(table->rowCount(), 1);
    table->item(0,1)->setText("STRUCT reading:DINT; history:ARRAY [1..2] OF LINT; END_STRUCT");
    types.accept();
    QCOMPARE(types.result(), int(QDialog::Accepted));
    QVERIFY(w.m_project->saveToFile(file));
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto map = w.m_lastUcodeMap;
    QCOMPARE(map["format"].toInt(), 2);
    QCOMPARE(map["instruction_version"].toInt(), 18);
    QVERIFY(QFileInfo::exists(QFileInfo(w.m_lastBuildOutput).absolutePath()+"/"+map["build_id"].toString()+".tzsym"));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto* add = w.findChild<QPushButton*>("watchAdd");
    auto* remove = w.findChild<QPushButton*>("watchRemove");
    QVERIFY(add && remove);
    for (auto name : {"PRIMARY.OK1","PRIMARY.SAMPLE1.READING"}) {
        w.m_watchPicker->setCurrentText(name);
        add->click();
    }
    QCOMPARE(w.m_watchTable->rowCount(),2);
    QVERIFY(sim->stepProgram());
    bool ok = false, unicode = false;
    for (const auto& v : w.m_lastDebugValues) {
        if (v.name == "PRIMARY.OK1") ok = v.value.toBool();
        if (v.name == "PRIMARY.LABEL1") unicode = v.value.toString() == "你好P";
    }
    QVERIFY(ok && unicode);
    QTimer::singleShot(0, [] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        auto* list = dialog->findChild<QListWidget*>();
        QVERIFY(list);
        list->setCurrentRow(0);
        dialog->accept();
        QCOMPARE(list->count(), 3);
    });
    w.references("PRIMARY.SAMPLE1.READING");
    auto* tab = w.m_subWinPouMap.key(w.m_project->pous.first());
    QVERIFY(tab);
    auto* definitionTable = tab->findChild<QTableWidget*>("varTable");
    QVERIFY(definitionTable);
    QCOMPARE(definitionTable->currentRow(), 0);
    QVERIFY(w.m_traceView->csv().contains("PRIMARY.SAMPLE1.READING"));
    QVERIFY(w.m_traceView->csv().contains("\"9\""));
    remove->click();
    QCOMPARE(w.m_watchTable->rowCount(),1);
    QSaveFile replacement(file);
    QVERIFY(replacement.open(QFile::WriteOnly));
    QVERIFY(replacement.write(read(file).replace("DINT#20", "DINT#12")) > 0);
    QVERIFY(replacement.commit());
    QTRY_VERIFY(!sim->programReady());
}

void EditorPersistenceTest::ucodeWideGraph()
{
    QTemporaryDir tmp;
    for (const auto language : {QByteArray("FBD"),QByteArray("LD")}) {
        MainWindow w;
        const auto file = tmp.filePath(QString::fromLatin1(language)+".tizi");
        auto xml = QByteArray(R"XML(<TiZiProject name="WideGraph" targetType="Linux" driver="linux" mode="UCODE">
<pou name="Main" type="program" language="FBD"><variables>
<var name="lhs" class="Local" type="LINT" init="4294967296"/>
<var name="rhs" class="Local" type="LINT" init="3"/>
<var name="sum1" class="Local" type="LINT"/>
</variables><graphical><![CDATA[FBD
<FBD>
<inVariable localId="1"><position x="10" y="20"/><connectionPointOut/><expression>lhs</expression></inVariable>
<inVariable localId="2"><position x="10" y="60"/><connectionPointOut/><expression>rhs</expression></inVariable>
<block localId="3" typeName="ADD"><position x="150" y="10"/><inputVariables>
<variable formalParameter="IN1"><connectionPointIn><connection refLocalId="1"/></connectionPointIn></variable>
<variable formalParameter="IN2"><connectionPointIn><connection refLocalId="2"/></connectionPointIn></variable>
</inputVariables><outputVariables><variable formalParameter="OUT"><connectionPointOut/></variable></outputVariables></block>
<outVariable localId="0"><position x="310" y="20"/><connectionPointIn><connection refLocalId="3" formalParameter="OUT"/></connectionPointIn><expression>sum1</expression></outVariable>
</FBD>]]></graphical></pou></TiZiProject>)XML");
        write(file, xml.replace("FBD", language));
        QVERIFY(w.m_projectManager->openProject(file));
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        QVERIFY(w.m_lastUcodeMap["ir"].toObject()["direct_graph"].toBool());
        w.openSmartSim();
        w.downloadProject();
        QVERIFY(w.m_smartSimWindow->stepProgram());
        qint64 result = 0;
        for (const auto& v : w.m_lastDebugValues) if (v.name.endsWith(".SUM1")) result = v.value.toLongLong();
        QCOMPARE(result, qint64(4294967299));
    }
}

void EditorPersistenceTest::driverPackage()
{
    MainWindow w;
    QTemporaryDir tmp;
    QTemporaryDir target(tmp.filePath("test-package-XXXXXX"));
    QVERIFY(target.isValid());
    const auto path = target.filePath("driver.json");
    const auto package = tmp.filePath("test.cab");
    const QByteArray file = R"({"name":"updated","version":"1.1.0","mode":"NCC"})";
    const auto digest = QCryptographicHash::hash(file, QCryptographicHash::Sha256).toHex();
    const auto json = QJsonDocument(QJsonObject{
        {"dir_name", QFileInfo(target.path()).fileName()}, {"name","test"},
        {"sha256", QJsonObject{{"driver.json", QString::fromLatin1(digest)}}}
    }).toJson();
    QByteArray bytes("TZDR");
    QDataStream stream(&bytes, QIODevice::Append);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint8(1) << quint32(json.size());
    stream.writeRawData(json.constData(), json.size());
    stream << quint32(1) << quint16(11);
    stream.writeRawData("driver.json", 11);
    stream << quint32(file.size());
    stream.writeRawData(file.constData(), file.size());
    write(target.filePath(".tizi-installed"), QFileInfo(target.path()).fileName().toUtf8());
    const auto newer = QByteArray(R"({"name":"installed","version":"2.0.0","mode":"NCC"})");
    write(path, newer);
    write(package, bytes);
    chooseMessage(QMessageBox::Yes, [] { chooseMessage(QMessageBox::Ok); });
    w.installDriverCab(package, tmp.path());
    QCOMPARE(read(path), newer);
    write(path, "original");
    for (const auto& data : {bytes.left(bytes.size()-1), QByteArray(bytes).replace("updated", "damaged"), bytes}) {
        write(package, data);
        chooseMessage(QMessageBox::Yes, [] { chooseMessage(QMessageBox::Ok); });
        w.installDriverCab(package, tmp.path());
        QCOMPARE(read(path), data == bytes ? file : QByteArray("original"));
    }
    QVERIFY(!w.uninstallDriver("linux", tmp.path()));
    QVERIFY(!w.uninstallDriver("../linux", tmp.path()));
    chooseMessage(QMessageBox::Yes);
    QVERIFY(w.uninstallDriver(QFileInfo(target.path()).fileName(), tmp.path()));
    QVERIFY(!QFileInfo::exists(path));
}

void EditorPersistenceTest::scheduleEditing()
{
    ProjectModel project;
    project.mode = "UCODE";
    project.addPou("Alpha", PouType::Program, PouLanguage::ST);
    project.addPou("Beta", PouType::Program, PouLanguage::ST);
    ProjectScheduleDialog dialog(&project);
    auto* tree = dialog.findChild<QTreeWidget*>("scheduleTree");
    auto* res = tree->topLevelItem(0)->child(0);
    QCOMPARE(res->childCount(),2);
    for (int i=0; i<2; ++i) qobject_cast<QLineEdit*>(tree->itemWidget(res->child(i),2))->setText("T#70s");
    dialog.accept();
    QCOMPARE(dialog.result(), int(QDialog::Rejected));
    qobject_cast<QLineEdit*>(tree->itemWidget(res->child(0),2))->setText("T#20ms");
    tree->setCurrentItem(res->child(1));
    dialog.findChild<QPushButton*>("scheduleUp")->click();
    dialog.accept();
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
    auto tasks = project.configurations.elementsByTagName("task");
    QCOMPARE(tasks.at(0).firstChildElement("pouInstance").attribute("typeName"),QString("Beta"));
    project.removePou("Beta");
    QCOMPARE(tasks.size(), 1);
    QCOMPARE(tasks.at(0).firstChildElement("pouInstance").attribute("typeName"),QString("Alpha"));
}

void EditorPersistenceTest::ucodeBuild()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    for (const QString lang : QStringList{"st", "ld"}) {
        const QString path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_" + lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        QScopedPointer<QWidget> props(w.createProjectPropertiesWidget());
        auto *mode = props->findChild<QComboBox*>("projectBuildMode");
        QVERIFY(mode);
        QCOMPARE(mode->itemText(0), QString("UCODE"));
        QCOMPARE(mode->currentText(), QString("UCODE"));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        ProjectModel saved;
        QVERIFY(saved.loadFromFile(path));
        QCOMPARE(saved.mode, QString("UCODE"));
        QCOMPARE(saved.pous.first()->graphicalXml, w.m_project->pous.first()->graphicalXml);
        const auto data = read(w.m_lastBuildOutput);
        const auto map = QJsonDocument::fromJson(read(QFileInfo(w.m_lastBuildOutput).absolutePath()
                                                       + "/plc_program.map.json")).object();
        QCOMPARE(map["sha256"].toString().toLatin1(), QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        QCOMPARE(map["period_ms"].toInt(), 10);
        checkUcodeMemory(data, map);
        bool timerNode = false;
        for (auto position : map["instructions"].toArray()) {
            QVERIFY(position.toObject()["line"].toInt() > 0);
            timerNode |= position.toObject()["node"].toInt() == 8;
        }
        QCOMPARE(timerNode, lang == "ld");
        DownloadDialog dialog;
        QVERIFY(dialog.validateBinary(w.m_lastBuildOutput, data));
        auto corrupt = data;
        corrupt[20] = char(corrupt.at(20) ^ 1);
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(w.m_lastBuildOutput, corrupt));
        dialog.setBinaryPath(w.m_lastBuildOutput, QByteArray(64, '0'));
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(w.m_lastBuildOutput, data));
        dialog.setBinaryPath(w.m_lastBuildOutput, map["sha256"].toString().toLatin1());
        dialog.setTargetUri("tcp://127.0.0.1:6699?protocol=legacy");
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(w.m_lastBuildOutput, data));
        dialog.setTargetUri("tcp://127.0.0.1:6699");
        dialog.setAllowedModes(3);
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(w.m_lastBuildOutput, data));
        QVERIFY(!PlcProtocol::validUcode(data, 1, 4));

        TzResource vm{};
        uint8_t state[TZ_RESOURCE_MAX_STATE], out = 0;
        QCOMPARE(tz_resource_load(&vm, reinterpret_cast<const uint8_t*>(data.constData()), data.size(),
                                  4, 4, state, sizeof(state)), TZ_RES_OK);
        QCOMPARE(int(vm.state_size), map["state_bytes"].toInt());
        const uint8_t inputs[] = {1, 0, 0, 3, 0}, expected[] = {1, 1, 3, 0, 0};
        for (int i = 0; i < 5; ++i) {
            QVERIFY(tz_resource_scan(&vm, (i+1)*vm.period_ms, inputs[i], &out));
            QCOMPARE(out, expected[i]);
        }
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            write(dir + "/" + lang + ".tzr", data);
            write(dir + "/" + lang + ".map.json", QJsonDocument(map).toJson());
        }

        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY2(sim && sim->programReady(), qPrintable(w.m_plcLogEdit->toPlainText()));
        QCOMPARE(sim->debugSymbols()["sha256"], map["sha256"]);
        auto variable = [&w](const QString& name) -> int {
            for (const auto& value : w.m_lastDebugValues)
                if (value.name.endsWith("." + name)) return value.value.toBool();
            return -1;
        };
        auto toggle = [sim](int index) { toggleUcodeInput(sim, index); };
        int previous = 0;
        for (int i = 0; i < 5; ++i) {
            for (int bit = 0; bit < 2; ++bit)
                if ((previous ^ inputs[i]) & (1 << bit)) toggle(bit);
            previous = inputs[i];
            QCOMPARE(variable("START"), inputs[i] & 1);
            QVERIFY(sim->stepProgram());
            QCOMPARE(variable("HOLD"), expected[i] & 1);
            QCOMPARE(variable("MOTOR"), expected[i] & 1);
            QCOMPARE(variable("DELAYED"), expected[i] >> 1);
            if (lang == "ld") {
                QCOMPARE(variable("TIZI_DEBUG_2"), inputs[i] & 1);
                QCOMPARE(variable("TIZI_DEBUG_3"), i ? expected[i-1] & 1 : 0);
                QCOMPARE(variable("TIZI_DEBUG_4"), expected[i] & 1);
                QCOMPARE(variable("TIZI_DEBUG_8_Q"), expected[i] >> 1);
                QCOMPARE(variable("TIZI_DEBUG_9"), expected[i] >> 1);
                auto* scene = w.m_sceneMap.value(w.m_project->pous.first());
                QVERIFY(scene);
                const auto area = scene->itemsBoundingRect().adjusted(-20, -20, 20, 25).toAlignedRect();
                QImage frame(area.size(), QImage::Format_RGB32);
                frame.fill(Qt::white);
                QPainter painter(&frame);
                scene->render(&painter, QRectF(frame.rect()), QRectF(area));
                painter.end();
                if (!dir.isEmpty()) QVERIFY(frame.save(dir + QString("/ld-scan-%1.png").arg(i+1)));
                // The Q1 coil outline follows the delayed output.
                auto* coil = item<CoilItem>(*scene, 9);
                QVERIFY(coil);
                const auto bounds = coil->sceneBoundingRect().adjusted(-5, -5, 5, 5).toAlignedRect()
                                    .translated(-area.topLeft()).intersected(frame.rect());
                int green = 0;
                for (int y = bounds.top(); y <= bounds.bottom(); ++y)
                    for (int x = bounds.left(); x <= bounds.right(); ++x)
                        if (frame.pixelColor(x,y) == QColor("#16a34a")) ++green;
                QCOMPARE(green > 20, bool(expected[i] & 2));
            }
        }
        toggle(0);
        QVERIFY(sim->runProgram());
        QTRY_COMPARE(variable("DELAYED"), 1);
        sim->pauseProgram();
        toggle(1);
        QTest::qWait(40);
        QCOMPARE(variable("MOTOR"), 0);
        QCOMPARE(variable("HOLD"), 1);
        QVERIFY(sim->resetProgram());
        QCOMPARE(variable("MOTOR"), 0);
        w.downloadProject();
        QVERIFY(sim->programReady());
        QCOMPARE(variable("START"), 0);
        QCOMPARE(variable("DELAYED"), 0);
        w.m_project->pous.first()->variables[0].address = "%IX0.4";
        w.m_project->markDirty();
        QVERIFY(!sim->stepProgram());
        QVERIFY(w.m_lastDebugValues.isEmpty());
        w.buildProject();
        QVERIFY(w.m_lastBuildOutput.isEmpty());
        QVERIFY2(w.m_consoleEdit->toPlainText().contains("DI:"), qPrintable(w.m_consoleEdit->toPlainText()));
        QVERIFY(w.jumpToUcodeDiagnostic(w.m_consoleEdit->toPlainText()));
        auto* table = w.findChild<QTableWidget*>("varTable");
        QVERIFY(table);
        QCOMPARE(table->currentRow(), 0);
        QCOMPARE(table->currentColumn(), 6);
        w.downloadProject();
        QVERIFY(!sim->programReady());
    }
}

void EditorPersistenceTest::ucodeDiagnostics()
{
    QTemporaryDir tmp;
    MainWindow w;
    auto fixture = [&](QString lang) {
        return read(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_" + lang + ".tizi");
    };
    const auto path = tmp.filePath("st.tizi");
    write(path, fixture("st").replace("Motor := Hold;", "Motor := ;"));
    QVERIFY(w.m_projectManager->openProject(path));
    w.show();
    w.buildProject();
    QVERIFY(w.m_lastBuildOutput.isEmpty());
    auto* console = w.m_consoleEdit;
    auto error = console->document()->find("project.st:");
    QVERIFY2(!error.isNull(), qPrintable(console->toPlainText()));
    QCoreApplication::processEvents();
    console->setTextCursor(error);
    console->ensureCursorVisible();
    QTest::mouseDClick(console->viewport(), Qt::LeftButton, {}, console->cursorRect().center());
    auto* editor = w.findChild<QPlainTextEdit*>("stEditor");
    QVERIFY2(editor, qPrintable(console->toPlainText()));
    QCOMPARE(editor->textCursor().blockNumber(), 1);
    QCOMPARE(editor->textCursor().selectedText(), QString("Motor := ;"));
    editor->setPlainText("Hold := Start;\n  RETURN;");
    w.buildProject();
    QVERIFY(w.m_lastBuildOutput.isEmpty());
    QVERIFY2(w.jumpToUcodeDiagnostic(console->toPlainText()), qPrintable(console->toPlainText()));
    QCOMPARE(editor->textCursor().selectedText(), QString("RETURN"));
    editor->setPlainText("Hold := Start;");
    QVERIFY(w.jumpToUcodeDiagnostic(console->toPlainText()));
    QVERIFY(editor->textCursor().selectedText().isEmpty());
    QVERIFY(w.m_projectManager->saveProject());

    const auto ld = tmp.filePath("ld.tizi");
    write(ld, fixture("ld").replace("T#20ms", "T#20ms + T#1ms"));
    QVERIFY(w.m_projectManager->openProject(ld));
    w.buildProject();
    QVERIFY(w.m_lastBuildOutput.isEmpty());
    QVERIFY2(w.jumpToUcodeDiagnostic(console->toPlainText()), qPrintable(console->toPlainText()));
    auto* scene = w.m_sceneMap.value(w.m_project->pous.first());
    QVERIFY(scene);
    QCOMPARE(scene->selectedItems().size(), 1);
    QCOMPARE(scene->selectedItems().first()->data(0).toInt(), 8);
}

void EditorPersistenceTest::ucodeDiagnosticLanguages()
{
    auto& language = UiLanguage::instance();
    const auto restore = qScopeGuard([&] { language.select("en"); });
    QTemporaryDir tmp;
    const auto path = tmp.filePath("diagnostics.tizi");
    auto original = read(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_st.tizi");
    write(path, original.replace("Motor := Hold;", "(* 中文 😀 *) Motor := Missing;"));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.show();
    w.buildProject();
    auto* console = w.m_consoleEdit;
    const auto output = [&] { return console->toPlainText(); };
    QVERIFY2(output().contains("not declared in this scope"), qPrintable(output()));
    QVERIFY(language.select("zh_CN"));
    QVERIFY2(output().contains("当前作用域内未声明此变量"), qPrintable(output()));
    QVERIFY(output().contains("发现 1 个错误"));
    QVERIFY(w.jumpToUcodeDiagnostic(output()));
    auto* editor = w.findChild<QPlainTextEdit*>("stEditor");
    QVERIFY(editor);
    QCOMPARE(editor->textCursor().selectedText(), QString("Missing"));
    QVERIFY(language.select("en"));
    QVERIFY2(output().contains("not declared in this scope"), qPrintable(output()));

    editor->setPlainText("(* 😀 *) RETURN;");
    w.buildProject();
    QVERIFY2(output().contains("unsupported ST statement RETURN"), qPrintable(output()));
    QVERIFY(language.select("zh_CN"));
    QVERIFY2(output().contains("UCODE 编译失败") && output().contains("尚不支持 ST 语句 RETURN"), qPrintable(output()));
    QVERIFY(w.jumpToUcodeDiagnostic(output()));
    QCOMPARE(editor->textCursor().selectedText(), QString("RETURN"));
    editor->setPlainText("Motor := ;");
    w.buildProject();
    QVERIFY2(output().contains("赋值符号 := 后缺少表达式"), qPrintable(output()));
    QVERIFY(w.jumpToUcodeDiagnostic(output()));
    QCOMPARE(editor->textCursor().selectedText(), QString("Motor := ;"));

    const auto diagnostic = UcodeDiagnostics::format("POU main: Variable Start: Unsupported or invalid AT address for Start: %IX4 (concrete location required)");
    QVERIFY(diagnostic.contains("VAR Start:") && diagnostic.contains("AT 地址 %IX4"));
    QVERIFY(!w.m_project->isDirty());
    QVERIFY(w.jumpToUcodeDiagnostic(diagnostic));
    auto* window = w.m_subWinPouMap.key(w.m_project->pous.first());
    QVERIFY(window);
    auto* table = window->findChild<QTableWidget*>("varTable");
    QVERIFY(table);
    QCOMPARE(table->currentColumn(), 6);
    QCOMPARE(table->currentRow(), 0);
    editor->setPlainText("Motor := Start;");
    auto* pou = w.m_project->pous.first();
    auto* add = window->findChild<QPushButton*>("btnVarAdd");
    QVERIFY(add);
    add->click();
    const auto last = table->rowCount() - 1;
    table->item(last, 3)->setText("INT");
    table->item(last, 4)->setText("32768");
    w.buildProject();
    QVERIFY2(output().contains("初值与变量的数据类型不兼容"), qPrintable(output()));
    QVERIFY(w.jumpToUcodeDiagnostic(output()));
    QCOMPARE(table->currentColumn(), 4);
    QCOMPARE(table->currentRow(), pou->variables.size() - 1);
    QVERIFY(!w.jumpToUcodeDiagnostic("state bytes: 4 required, target limit 3"));
    QCOMPARE(UcodeDiagnostics::format("unknown diagnostic X42"), QString("unknown diagnostic X42"));
    QVERIFY(UcodeDiagnostics::format("project.st:1:3: STRING capacity exceeded").contains("字符串超出声明长度"));
    QVERIFY(UcodeDebug().faultMessage(TZ_VM_TIMEOUT, 0, 0, 0).contains("单次扫描超时"));
    QVERIFY(UcodeDebug().faultMessage(TZ_VM_BUDGET, 0, 0, 0).contains("指令预算已耗尽"));
    QVERIFY(UcodeDebug().faultMessage(TZ_VM_ZERO_STEP, 0, 0, 0).contains("步长为零"));
    QVERIFY(UcodeDiagnostics::format("project.st:2:4: EXIT outside loop").contains("只能在循环内"));
    QVERIFY(UcodeDiagnostics::format("project.st:2:4: FOR step must not be zero").contains("步长不能为零"));
    const auto image = UcodeDiagnostics::format("project.st:11:3 LD #8: image bytes: 38 required, target limit 29 (code 14, initial 0, header + CRC 24, reserved 3)");
    QVERIFY2(image.startsWith("project.st:11:3 LD #8: 镜像需要 38 字节") && image.contains("预留 3"), qPrintable(image));
    const auto slotError = UcodeDiagnostics::format("M slot capacity exceeded (8), need graph slot (instances 2, variables 6)");
    QVERIFY2(slotError.contains("图形临时变量") && slotError.contains("实例 2, 变量 6"), qPrintable(slotError));
    const auto address = UcodeDiagnostics::format("duplicate address %QX0.0 for RUN conflicts with OUT AT %QX0.0 on line 5");
    QVERIFY2(address.contains("RUN 的地址 %QX0.0 与第 5 行 OUT 的地址 %QX0.0 重复"), qPrintable(address));

    const auto ld = tmp.filePath("diagnostics-ld.tizi");
    auto xml = read(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_latch_ld.tizi");
    write(ld, xml.replace("T#20ms", "T#20ms + T#1ms"));
    QVERIFY(w.m_projectManager->openProject(ld));
    w.buildProject();
    QVERIFY2(output().contains("LD #8") && output().contains("时间字面量"), qPrintable(output()));
    QVERIFY(w.jumpToUcodeDiagnostic(output()));
    auto* scene = w.m_sceneMap.value(w.m_project->pous.first());
    QVERIFY(scene);
    QCOMPARE(scene->selectedItems().size(), 1);
    QCOMPARE(scene->selectedItems().first()->data(0).toInt(), 8);
    const auto graph = UcodeDiagnostics::format("POU main: Element 2 (contact): missing input connection. Connect the contact or mark it as a rung start.");
    QVERIFY2(graph.contains("LD #2") && graph.contains("触点缺少输入连接"), qPrintable(graph));
    QVERIFY(w.jumpToUcodeDiagnostic(graph));
    QCOMPARE(scene->selectedItems().first()->data(0).toInt(), 2);
}

void EditorPersistenceTest::ucodeBlocks()
{
    QTemporaryDir tmp;
    const auto base = QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/";
    const auto path = tmp.filePath("blocks.tizi");
    QVERIFY(QFile::copy(base + "ucode_blocks_st.tizi", path));
    {
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        QCOMPARE(read(w.m_lastBuildOutput).at(5), char(3));
        checkUcodeMemory(read(w.m_lastBuildOutput), w.m_lastUcodeMap);
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        struct Scan { int inputs, both, up, down, ms; };
        const Scan scans[] = {{0,0,0,0,0}, {1,1,1,0,0}, {1,1,1,0,10}, {1,1,1,0,20},
                              {0,1,1,0,0}, {3,1,2,0,0}, {8,2,2,2,0}, {2,1,2,1,0},
                              {2,1,2,1,0}, {12,0,0,2,0}, {1,1,1,2,0}, {0,1,1,2,0}, {1,2,2,2,0}};
        int previous = 0;
        for (const auto& scan : scans) {
            for (int bit = 0; bit < 4; ++bit)
                if ((previous ^ scan.inputs) & (1 << bit)) toggleUcodeInput(sim, bit);
            previous = scan.inputs;
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QCOMPARE(values.value("BOTHCOUNTER.CV"), QVariant(scan.both));
            QCOMPARE(values.value("BOTHCOUNTER.PV"), QVariant(2));
            QCOMPARE(values.value("UPCOUNTER.CV"), QVariant(scan.up));
            QCOMPARE(values.value("DOWNCOUNTER.CV"), QVariant(scan.down));
            QCOMPARE(values.value("FULL"), QVariant(scan.both == 2));
            QCOMPARE(values.value("EMPTYOUT"), QVariant(scan.both == 0));
            QCOMPARE(values.value("PRESENT").toInt(), scan.both);
            QCOMPARE(values.value("DELAY.ET").toLongLong(), scan.ms * 1000000);
            QCOMPARE(values.value("DELAY.PT").toLongLong(), 20000000);
            QCOMPARE(values.value("ELAPSED").toLongLong(), scan.ms * 1000000);
        }
    }
    {
        auto graph = read(base + "ucode_latch_ld.tizi");
        graph.replace("TON", "CTU").replace("T#20ms", "2")
             .replace("formalParameter=\"IN\"", "formalParameter=\"CU\"")
             .replace("  <block", R"(  <inVariable localId="10" width="90" height="30"><position x="350" y="170"/><connectionPointOut><relPosition x="90" y="15"/></connectionPointOut><expression>Stop</expression></inVariable>
  <block)")
             .replace("<variable formalParameter=\"PT\">", R"(<variable formalParameter="R"><connectionPointIn><relPosition x="0" y="55"/><connection refLocalId="10"/></connectionPointIn></variable>
      <variable formalParameter="PV">)");
        write(path, graph);
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        QVERIFY(w.m_lastUcodeMap["symbols"].toObject().contains("DELAY.CV"));
    }
    ProjectModel p;
    p.projectName = "UCODE_Fault";
    p.driver = "linux";
    p.mode = "UCODE";
    auto* pou = p.addPou("main", PouType::Program, PouLanguage::ST);
    pou->variables = {{"Divisor","Local","INT","",""}, {"Result","Local","INT","",""}};
    pou->code = "Divisor := Divisor + 1;\nResult := 10 / (2 - Divisor);";
    QVERIFY(p.saveToFile(path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.show();
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
    if (!dir.isEmpty()) {
        write(dir + "/fault.tzr", read(w.m_lastBuildOutput));
        write(dir + "/fault.map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
    }
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    QVERIFY(sim->stepProgram());
    QVERIFY(!w.m_lastDebugValues.isEmpty());
    QVERIFY(!sim->stepProgram());
    QVERIFY(w.m_lastDebugValues.isEmpty());
    auto* log = w.m_plcLogEdit;
    auto error = log->document()->find("UCODE PC=");
    QVERIFY2(!error.isNull(), qPrintable(log->toPlainText()));
    QVERIFY(error.block().text().contains("project.st:"));
    QCoreApplication::processEvents();
    log->setTextCursor(error);
    log->ensureCursorVisible();
    QTest::mouseDClick(log->viewport(), Qt::LeftButton, {}, log->cursorRect().center());
    auto* editor = w.findChild<QPlainTextEdit*>("stEditor");
    QVERIFY2(editor, qPrintable(log->toPlainText()));
    QCOMPARE(editor->textCursor().blockNumber(), 1);
    QCOMPARE(editor->textCursor().selectedText(), QString("Result"));
    QVERIFY(sim->resetProgram());
    QVERIFY(sim->stepProgram());
}

void EditorPersistenceTest::ucodeBistable()
{
    QTemporaryDir tmp;
    const QStringList ports{"SETWINS.Q1", "RESETWINS.Q1", "RISING.Q", "FALLING.Q"};
    const QStringList outputs{"SETHELD", "RESETHELD", "RISEPULSE", "FALLPULSE"};
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_bistable_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/bistable_" + lang;
            write(base + ".tzr", read(w.m_lastBuildOutput));
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        const int inputs[]   = {0, 0, 1, 1, 0, 0, 3, 3, 0, 2, 0};
        const int expected[] = {8, 0, 7, 3,11, 3, 5, 1, 9, 0, 0};
        int previous = 0;
        for (int i = 0; i < int(std::size(inputs)); ++i) {
            for (int bit = 0; bit < 2; ++bit)
                if ((previous ^ inputs[i]) & (1 << bit)) toggleUcodeInput(sim, bit);
            previous = inputs[i];
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QVERIFY(!values.contains("SETWINS") && !values.contains("RESETWINS"));
            for (int bit = 0; bit < 4; ++bit) {
                const QVariant value(bool(expected[i] & (1 << bit)));
                QCOMPARE(values.value(ports[bit]), value);
                QCOMPARE(values.value(outputs[bit]), value);
                if (lang == "ld") {
                    const QString pin = bit < 2 ? "Q1" : "Q";
                    QCOMPARE(values.value(QString("TIZI_DEBUG_%1_%2").arg(10 + bit).arg(pin)), value);
                    QCOMPARE(values.value(QString("TIZI_DEBUG_%1").arg(20 + bit)), value);
                }
            }
        }
        QVERIFY(sim->resetProgram());
        QVERIFY(sim->stepProgram());
        bool sawPulse = false;
        for (const auto& v : w.m_lastDebugValues)
            if (v.name.endsWith(".FALLING.Q")) sawPulse = v.value.toBool();
        QVERIFY(sawPulse);
    }
}

void EditorPersistenceTest::ucodeRetain()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("retain.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_retain_st.tizi", path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.openPouTab(w.m_project->pous.first());
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto image = read(w.m_lastBuildOutput);
    QCOMPARE(image.at(5), char(9));
    checkUcodeMemory(image, w.m_lastUcodeMap);
    QVERIFY(w.m_consoleEdit->toPlainText().contains("35 B per record"));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    const auto check = [&](int total, bool latched, int local, bool motor) {
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
        QCOMPARE(values.value("TOTAL").toInt(), total);
        QCOMPARE(values.value("LATCHED").toBool(), latched);
        QCOMPARE(values.value("LOCALCOUNT").toInt(), local);
        QCOMPARE(values.value("MOTOR").toBool(), motor);
    };
    check(7, false, -3, false);
    QVERIFY(sim->stepProgram());
    check(8, true, -2, true);
    sim->stopProgram();
    check(8, true, -2, false);
    w.downloadProject();
    check(8, true, -3, false);
    QVERIFY(sim->stepProgram());
    check(9, false, -2, false);
    QVERIFY(sim->resetProgram());
    check(7, false, -3, false);
    w.downloadProject();
    check(7, false, -3, false);
}

void EditorPersistenceTest::ucodeFirmware()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("filter.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_filter.tizi", path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.openPouTab(w.m_project->pous.first());
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto image = read(w.m_lastBuildOutput);
    QCOMPARE(quint8(image[5]), 17);
    QCOMPARE(w.m_lastUcodeMap["firmware"].toArray().size(), 2);
    checkUcodeMemory(image, w.m_lastUcodeMap);
    const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
    if (!dir.isEmpty()) {
        write(dir + "/filter.tzr", image);
        write(dir + "/filter.map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
    }
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    toggleUcodeInput(sim, 0);
    for (int i = 0; i < 6; ++i) {
        if (i == 3) toggleUcodeInput(sim, 0);
        QVERIFY(sim->stepProgram());
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
        QVERIFY(values.contains("FILTERED") && values.contains("DIRECT"));
        QCOMPARE(values["FILTERED"].toBool(), i >= 2 && i < 5);
        QCOMPARE(values["DIRECT"].toBool(), i < 3);
    }
    QVERIFY(sim->resetProgram());
}

void EditorPersistenceTest::ucodeLoops()
{
    QTemporaryDir tmp;
    const QString literals = R"ST((* REPEAT (* UNTIL *) END_REPEAT *) // REPEAT
msg := 'REPEAT $' UNTIL END_REPEAT'; name_repeat := "UNTIL"; {REPEAT}
)ST";
    const QString nested = "repeat REPEAT n := n + 1; UNTIL n > 2 END_REPEAT; until ok end_repeat;";
    QCOMPARE(StGenerator::forMatiec(literals + nested), literals +
             "WHILE TRUE DO WHILE TRUE DO n := n + 1; IF n > 2 THEN EXIT; END_IF; END_WHILE; "
             "IF ok THEN EXIT; END_IF; END_WHILE;");
    const auto path = tmp.filePath("loops.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_loops.tizi", path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto image = read(w.m_lastBuildOutput);
    checkUcodeMemory(image, w.m_lastUcodeMap);
    const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
    if (!dir.isEmpty()) {
        write(dir + "/loops.tzr", image);
        write(dir + "/loops.map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        const auto st = QString::fromUtf8(read(QFileInfo(w.m_lastBuildOutput).dir().filePath("project.st")));
        QVERIFY(st.contains("END_REPEAT"));
        write(dir + "/loops.st", st.toUtf8());
        write(dir + "/loops.matiec.st", StGenerator::forMatiec(st).toUtf8());
    }
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    auto sample = [&](const QString& key) {
        for (const auto& v : w.m_lastDebugValues)
            if (v.name == "MAIN_INSTANCE." + key) return v;
        return SimDebugValue{};
    };
    w.show();
    w.openPouTab(w.m_project->pous.first());
    QVERIFY(w.m_mdiArea->currentSubWindow());
    auto* editor = w.m_mdiArea->currentSubWindow()->findChild<QPlainTextEdit*>("stEditor");
    QVERIFY(editor);
    editor->moveCursor(QTextCursor::Start);
    w.toggleUcodeBreakpoint();
    QTRY_COMPARE(w.m_breakpoints, QList<int>{0});
    QCOMPARE(editor->extraSelections().size(), 1);
    QSignalSpy position(sim, &SmartSimWidget::executionPosition);
    QVERIFY(sim->stepProgram());
    QCOMPARE(position.last().first().toInt(), int(TZ_HALT_BREAK));
    QCOMPARE(w.m_pcLabel->text(), QString("PC 0"));
    QCOMPARE(editor->extraSelections().size(), 2);
    sim->stepInstruction();
    QCOMPARE(position.last().first().toInt(), int(TZ_HALT_STEP));
    QVERIFY(position.last()[1].toInt() > 0);
    sim->writeVariable("MAIN_INSTANCE.TOTAL", -7);
    QCOMPARE(sample("TOTAL").value.toInt(), 0);
    sim->setPauseCondition("MAIN_INSTANCE.TOTAL", "==", 10);
    QVERIFY(sim->stepProgram());
    QCOMPARE(position.last().first().toInt(), int(TZ_HALT_CONDITION));
    QCOMPARE(sample("TOTAL").value.toInt(), 10);
    QVERIFY(sim->resetProgram());
    QTRY_VERIFY(w.m_breakpoints.isEmpty() && editor->extraSelections().isEmpty());
    editor->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(3)));
    const auto loopPoints = w.currentLinePoints();
    QCOMPARE(loopPoints.size(), 1);
    w.toggleUcodeBreakpoint();
    QTRY_COMPARE(w.m_breakpoints, loopPoints);
    sim->setConditionalBreakpoints(loopPoints, "MAIN_INSTANCE.TOTAL", "==", 5);
    QTRY_VERIFY(w.m_breakpoints.isEmpty());
    QTRY_COMPARE(w.m_conditionalPoints, loopPoints);
    QSignalSpy partialTrace(sim, &SmartSimWidget::traceUpdated);
    sim->setTraceVariables({"MAIN_INSTANCE.TOTAL"});
    partialTrace.clear();
    QVERIFY(sim->stepProgram());
    QCOMPARE(position.last().first().toInt(), int(TZ_HALT_BREAK));
    QCOMPARE(sample("TOTAL").value.toInt(), 5);
    QCOMPARE(sample("IDX").value.toInt(), 3);
    QVERIFY(w.m_scanSuspended && !w.m_registerLabel->isHidden());
    QCOMPARE(w.m_callStack->count(), 1);
    QVERIFY(partialTrace.isEmpty());
    sim->stepInstruction();
    QVERIFY(w.m_registerLabel->text().contains("0x00000005"));
    QVERIFY(partialTrace.isEmpty());
    w.toggleUcodeBreakpoint();
    QTRY_VERIFY(w.m_conditionalPoints.isEmpty());
    QVERIFY(sim->stepProgram());
    QCOMPARE(sample("TOTAL").value.toInt(), 10);
    QVERIFY(!w.m_scanSuspended && w.m_registerLabel->isHidden());
    QCOMPARE(partialTrace.size(), 1);
    QVERIFY(sim->resetProgram());
    QSignalSpy history(sim, &SmartSimWidget::traceUpdated);
    sim->setTraceVariables({"MAIN_INSTANCE.TOTAL"});
    QVERIFY(!sample("HOLD").writable && sample("HOLD").forceable);
    QVERIFY(sample("TOTAL").writable);
    sim->writeVariable("MAIN_INSTANCE.TOTAL", -7);
    QCOMPARE(sample("TOTAL").value.toInt(), -7);
    sim->forceVariable("MAIN_INSTANCE.TOTAL", 42);
    QVERIFY(sample("TOTAL").forced && !sample("TOTAL").writable);
    sim->writeVariable("MAIN_INSTANCE.TOTAL", 17);
    QCOMPARE(sample("TOTAL").value.toInt(), 42);
    QVERIFY(sim->stepProgram());
    QCOMPARE(sample("TOTAL").value.toInt(), 42);
    QVERIFY(!sample("VALID").value.toBool());
    QVERIFY(!history.isEmpty());
    const auto trace = history.last().first().toJsonArray();
    QCOMPARE(trace.size(), 1);
    QCOMPARE(trace[0].toObject()["timeNs"].toString(), QString("10000000"));
    QCOMPARE(trace[0].toObject()["vars"].toArray()[0].toObject()["value"].toInt(), 42);
    sim->releaseVariable("MAIN_INSTANCE.TOTAL");
    QVERIFY(!sample("TOTAL").forced);
    QCOMPARE(sample("TOTAL").value.toInt(), 43);
    sim->forceVariable("MAIN_INSTANCE.HOLD", true);
    QVERIFY(sample("HOLD").forced);
    QVERIFY(sim->resetProgram());
    QVERIFY(!sample("HOLD").forced);
    QCOMPARE(int(quint8(image[5])), 16);
    UcodeDebug debug;
    QVERIFY(debug.load(image, w.m_lastUcodeMap));
    const auto last = w.m_lastUcodeMap["instructions"].toArray().last().toObject();
    const int endPc = last["end"].toInt();
    const auto timeout = debug.faultMessage(TZ_VM_TIMEOUT, endPc, 0, 0);
    QVERIFY(timeout.contains(QString("PC=%1").arg(endPc)));
    QVERIFY(timeout.contains(QString("project.st:%1:").arg(last["line"].toInt())));
    QVERIFY(sim->stepProgram());
    QMap<QString, QVariant> values;
    for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
    QCOMPARE(values.value("TOTAL").toInt(), 10);
    QCOMPARE(values.value("IDX").toInt(), -1);
    QVERIFY(values.value("VALID").toBool());
    toggleUcodeInput(sim, 0);
    QVERIFY(!sim->stepProgram());
    QVERIFY(w.m_lastDebugValues.isEmpty());
    const auto log = w.m_plcLogEdit->toPlainText();
    QVERIFY2(log.contains("Scan instruction budget exhausted") && log.contains("project.st:"), qPrintable(log));
    QVERIFY(w.jumpToUcodeDiagnostic(log));
    toggleUcodeInput(sim, 0);
    QVERIFY(sim->resetProgram());
    QVERIFY(sim->stepProgram());
}

void EditorPersistenceTest::ucodeValues()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("values.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_values.tizi", path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto image = read(w.m_lastBuildOutput);
    checkUcodeMemory(image, w.m_lastUcodeMap);
    const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
    if (!dir.isEmpty()) {
        write(dir + "/values.tzr", image);
        write(dir + "/values.map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        write(dir + "/values.st", read(QFileInfo(w.m_lastBuildOutput).dir().filePath("project.st")));
    }
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    const QStringList phases{"BUSY", "DONE", "IDLE"}, labels{"Run", "Done", "Idle"};
    for (int i = 0; i < 6; ++i) {
        QVERIFY(sim->stepProgram());
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name] = v.value;
        QCOMPARE(values.value("INST.PHASE").toString(), phases[i%3]);
        QCOMPARE(values.value("INST.LABELTEXT").toString(), labels[i%3]);
        QCOMPARE(values.value("INST.CURRENTDATE").toString(), QString("2024-02-29"));
        QCOMPARE(values.value("INST.CURRENTTIME").toString(), QString("12:34:56.789"));
        QCOMPARE(values.value("INST.STARTED").toString(), QString("2024-02-29 12:34:56.789"));
        QCOMPARE(values.value("INST.TOTAL").toInt(), 12);
        QCOMPARE(values.value("INST.IDX").toInt(), 4);
        QVERIFY(values.value("INST.VALID").toBool());
    }
}

void EditorPersistenceTest::ucodeCompound()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("compound.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_compound.tizi", path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto image = read(w.m_lastBuildOutput);
    checkUcodeMemory(image, w.m_lastUcodeMap);
    const auto bounds = w.m_lastUcodeMap["array_bounds"].toObject();
    QVERIFY(!bounds.isEmpty());
    UcodeDebug debug;
    QVERIFY(debug.load(image, w.m_lastUcodeMap));
    const auto pc = bounds.keys().first().toUShort();
    QVERIFY(debug.faultMessage(TZ_VM_MUX_RANGE, pc, 3, 3).contains("2 outside -1..1"));
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    for (int i = 0; i < 6; ++i) {
        QVERIFY(sim->stepProgram());
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name] = v.value;
        QCOMPARE(values.value("INST.LATEST").toLongLong(), 4294967297LL + i/3);
        for (int j = 0; j < 3; ++j) {
            const auto field = QString("INST.BUFFER[%1].").arg(j-1);
            QCOMPARE(values.value(field + "COUNT").toLongLong(), 4294967296LL + (i+3-j)/3);
            QCOMPARE(values.value(field + "VALID").toBool(), i >= j);
        }
    }
}

void EditorPersistenceTest::ucodeLargeProject()
{
    QTemporaryDir tmp;
    const auto path = tmp.filePath("large.tizi");
    QByteArray xml = R"(<TiZiProject name="Large" targetType="Linux" driver="linux" mode="UCODE">
<pou name="Main" type="program" language="ST"><variables>)";
    for (int i = 0; i < 180; ++i)
        xml += "<var name=\"n" + QByteArray::number(i) + "\" class=\"Local\" type=\"DINT\"/>\n";
    xml += R"(<var name="Result" class="Local" type="REAL"/>
<var name="Buffer" class="Local" type="ARRAY [-1..1] OF LINT"/>
<var name="Peak" class="Local" type="ULINT"/>
<var name="Mask" class="Local" type="LWORD"/>
<var name="Precise" class="Local" type="LREAL"/>
</variables><code><![CDATA[n179 := n179 + 1;
Buffer[-1] := LINT#-4294967296 - DINT_TO_LINT(n179);
Peak := ULINT#18446744073709551615;
Mask := SHL(LWORD#1, 63);
Precise := LREAL#4294967296.5;

)";
    xml += QByteArray("n0 := n179;\n").repeated(850);
    xml += "Result := DINT_TO_REAL(n0);]]></code></pou></TiZiProject>";
    write(path, xml);
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    w.m_monitorEnabled = true;
    w.buildProject();
    QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
    const auto image = read(w.m_lastBuildOutput);
    QVERIFY(image.size() > 4096);
    QCOMPARE(image.at(5), char(15));
    checkUcodeMemory(image, w.m_lastUcodeMap);
    const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
    if (!dir.isEmpty()) {
        write(dir + "/large.tzr", image);
        write(dir + "/large.map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
    }
    w.openSmartSim();
    w.downloadProject();
    auto* sim = w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());
    for (int i = 1; i <= 3; ++i) {
        QVERIFY(sim->stepProgram());
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
        QCOMPARE(values.value("N179").toInt(), i);
        QCOMPARE(values.value("BUFFER[-1]").toLongLong(), -4294967296LL - i);
        QCOMPARE(values.value("PEAK").toString(), QString("18446744073709551615"));
        QCOMPARE(values.value("MASK").toString(), QString("9223372036854775808"));
        QCOMPARE(values.value("PRECISE").toDouble(), 4294967296.5);
        QCOMPARE(values.value("RESULT").toFloat(), float(i));
    }
}

void EditorPersistenceTest::elevatorExample()
{
    QTemporaryDir tmp;
    const auto path=tmp.filePath("elevator.tizi");
    QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR)+"/tests/first_steps/elevator.tizi",path));
    MainWindow w;
    QVERIFY(w.m_projectManager->openProject(path));
    QSet<QString> languages;
    for (auto* pou : w.m_project->pous) {
        languages.insert(PouModel::langToString(pou->language));
        w.openPouTab(pou);
        if (auto* scene=w.m_sceneMap.value(pou)) QVERIFY(!scene->isReadOnly());
    }
    QCOMPARE(languages,QSet<QString>({"ST","IL","FBD","LD","SFC"}));
    w.m_monitorEnabled=true;
    w.buildProject();
    QVERIFY2(!w.currentUcodeImage().isEmpty(),qPrintable(w.m_consoleEdit->toPlainText()));
    QCOMPARE(w.m_lastUcodeMap["period_ms"].toInt(),100);
    w.openSmartSim();
    w.downloadProject();
    auto* sim=w.m_smartSimWindow;
    QVERIFY(sim && sim->programReady());

    // Route the sample's optional inputs and analog channels through Debugger.
    auto bind=[&](QString signal) {
        for (int i=0; i<w.m_lastDebugValues.size(); ++i) {
            if (w.m_lastDebugValues.at(i).name!="MAIN_INSTANCE."+signal) continue;
            w.m_debuggerTable->selectRow(i);
            w.addDebuggerVariableToSimIo(signal.left(2),signal.mid(2,1).toInt());
            return;
        }
        QFAIL(qPrintable(signal));
    };
    for (auto name : {"DI4_HOLD","DI5_PAUSE","AI0_LOADMV","AI1_DWELLMV",
                      "AO0_POSITIONMV","AO1_SPEEDMV","AO2_DOORMV"}) bind(name);
    auto analog=[&](int channel,int mv) {
        auto* bar=sim->findChild<QProgressBar*>("simAI"+QString::number(channel));
        QVERIFY(bar);
        QTimer::singleShot(0,[mv] {
            auto* dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->setDoubleValue(mv);
            dialog->accept();
        });
        QTest::mouseClick(bar,Qt::LeftButton);
        QTRY_COMPARE(bar->value(),mv);
    };
    auto* position=sim->findChild<QProgressBar*>("simAO0");
    auto* speed=sim->findChild<QProgressBar*>("simAO1");
    auto* door=sim->findChild<QProgressBar*>("simAO2");
    QVERIFY(position && speed && door);
    QList<QLabel*> lamps;
    for (int i=0; i<4; ++i) {
        auto* lamp=sim->findChild<QLabel*>("simDO"+QString::number(i));
        QVERIFY(lamp);
        lamps.append(lamp);
    }
    auto lit=[&](int channel) { return lamps.at(channel)->styleSheet().contains("#38bdf8"); };
    auto scan=[&](int count) {
        for (int i=0; i<count; ++i) {
            QVERIFY(sim->stepProgram());
            QVERIFY(!(lit(0) && lit(1)));
            QCOMPARE(lit(2),door->value()>0);
            QCOMPARE(lit(0) || lit(1),speed->value()>0);
            if (lit(2) || lit(3)) QCOMPARE(speed->value(),0);
            if (lit(2)) QCOMPARE(position->value()%5000,0);
        }
    };
    scan(1);
    QCOMPARE(position->value(),0);
    toggleUcodeInput(sim,2); // Third floor, keep the button held to test edge capture.
    scan(5);
    QVERIFY(lit(0));
    QCOMPARE(position->value(),1000);
    toggleUcodeInput(sim,5);
    toggleUcodeInput(sim,1); // Queue a passing stop during the pause.
    scan(3);
    QCOMPARE(position->value(),1000);
    QCOMPARE(speed->value(),0);
    toggleUcodeInput(sim,1);
    toggleUcodeInput(sim,5);
    analog(0,8000);
    scan(1);
    QVERIFY(lit(3));
    QCOMPARE(position->value(),1000);
    analog(0,7999);
    analog(1,2000); // 30 scans at full opening.
    scan(17);
    QCOMPARE(position->value(),5000);
    QCOMPARE(door->value(),1000);
    scan(9);
    QCOMPARE(door->value(),10000);
    scan(30);
    QCOMPARE(door->value(),10000);
    scan(1);
    QCOMPARE(door->value(),9000);
    toggleUcodeInput(sim,4); // Re-open during closing.
    scan(3);
    QCOMPARE(door->value(),10000);
    toggleUcodeInput(sim,4);
    analog(1,0);
    scan(31);
    QVERIFY(lit(0)); // Resume trip to floor 3.
    scan(16);
    QCOMPARE(speed->value(),5000);
    scan(8);
    QCOMPARE(position->value(),10000);
    QVERIFY(lit(2));
    scan(45);
    QCOMPARE(door->value(),0); // A held call does not keep reopening the door.
    toggleUcodeInput(sim,3);
    scan(1);
    QVERIFY(lit(1));
    scan(44);
    QCOMPARE(position->value(),0);
    QVERIFY(lit(2));
    scan(40);
    QVERIFY(lit(0)); // Automatic return from floor 1.
    toggleUcodeInput(sim,3); // Finish this trip, then stop shuttling.
    scan(85);
    QCOMPARE(position->value(),10000);
    QCOMPARE(speed->value(),0);
    toggleUcodeInput(sim,0);
    scan(1);
    QVERIFY(lit(1)); // A new manual call still works after leaving auto mode.
}

void EditorPersistenceTest::ucodeProjects()
{
    QTemporaryDir tmp;
    for (const QString name : {"plcc", "traffic", "ucode_tasks", "traffic_cycle"}) {
        const bool tasks = name == "ucode_tasks";
        const bool cycle = name == "traffic_cycle";
        const auto path = tmp.filePath(name + ".tizi");
        const QString files = QString(TIZI_TEST_SOURCE_DIR) + (tasks ? "/tests/fixtures/" : "/tests/first_steps/");
        auto xml = read(files + (cycle ? QString("traffic") : name) + ".tizi");
        QVERIFY(!xml.isEmpty());
        xml.replace("mode=\"XCODE\"", "mode=\"UCODE\"");
        xml.replace("mode=\"NCC\"", "mode=\"UCODE\"");
        if (cycle) xml.replace("<variable name=\"SwitchButton\">", "<variable name=\"SwitchButton\" address=\"%IX0.0\">");
        write(path, xml);
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        if (name == "plcc") {
            for (auto* pou : w.m_project->pous)
                if (pou->name.compare("plc_prg", Qt::CaseInsensitive) == 0) w.openPouTab(pou);
        }
        if (tasks) {
            auto* spin = w.findChild<QSpinBox*>("taskPeriodMs");
            QVERIFY(spin);
            QCOMPARE(spin->value(), 30);
            spin->setValue(40);
            QVERIFY(w.m_project->isDirty());
            QVERIFY(w.m_project->saveToFile(path));
            ProjectModel saved;
            QVERIFY(saved.loadFromFile(path));
            QCOMPARE(saved.pous.first()->taskPeriodMs, 40);
            QCOMPARE(saved.pous.first()->taskPriority, 2);
            spin->setValue(30);
            QVERIFY(w.m_project->saveToFile(path));
        }
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        checkUcodeMemory(image, w.m_lastUcodeMap);
        if (!tasks) QCOMPARE(image.at(5), char(13));
        QCOMPARE(w.m_lastUcodeMap["tasks"].toArray().size(), tasks ? 2 : 1);
        QCOMPARE(w.m_lastUcodeMap["period_ms"].toInt(), tasks ? 10 : 100);
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            write(dir + "/" + name + ".st", read(QFileInfo(w.m_lastBuildOutput).dir().filePath("project.st")));
            write(dir + "/" + name + ".tzr", image);
            write(dir + "/" + name + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        QVERIFY(sim->debugSymbols()["instances"].toArray().size() >= 2);
        if (name == "plcc") {
            const auto frames = w.m_lastUcodeMap["frames"].toArray();
            int pc = -1;
            for (const QJsonValue span : w.m_lastUcodeMap["instructions"].toArray()) {
                const int frame = span["frame"].toInt(-1);
                if (frame >= 0 && frames.at(frame)["parent"].isDouble()) {
                    pc = span["start"].toInt();
                    break;
                }
            }
            QVERIFY(pc >= 0);
            sim->setBreakpoints({pc});
            QVERIFY(sim->stepProgram());
            QVERIFY(w.m_callStack->count() >= 2);
            QVERIFY(w.m_callStack->itemText(w.m_callStack->count()-1).contains("PLC_TASK_INSTANCE"));
            QVERIFY(sim->resetProgram());
            QCOMPARE(w.m_callStack->count(), 0);
        }
        if (cycle) toggleUcodeInput(sim, 0);
        for (int i = 0; i < (cycle ? 180 : 12); ++i) {
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name] = v.value;
            if (name == "plcc") {
                for (int n = 1; n <= 5; ++n)
                    QCOMPARE(values.value(QString("PLC_TASK_INSTANCE.CNT%1").arg(n)).toInt(), i+1);
                QCOMPARE(values.value("PLC_TASK_INSTANCE.AVCNT").toFloat(), float(i+1));
                for (int id : {1, 4, 7, 9, 14})
                    QCOMPARE(values.value(QString("PLC_TASK_INSTANCE.TIZI_DEBUG_%1_OUT").arg(id)).toInt(), i+1);
                QCOMPARE(values.value("PLC_TASK_INSTANCE.TIZI_DEBUG_3").toInt(), i+1);
                QCOMPARE(values.value("PLC_TASK_INSTANCE.TIZI_DEBUG_17_OUT").toFloat(), float(i+1));
                if (!i) {
                    PlcOpenViewer* scene = nullptr;
                    for (auto* pou : w.m_project->pous)
                        if (pou->name.compare("plc_prg", Qt::CaseInsensitive) == 0) scene = w.m_sceneMap.value(pou);
                    QVERIFY(scene);
                    const auto area = scene->itemsBoundingRect().adjusted(-20,-20,20,25).toAlignedRect();
                    QImage frame(area.size(), QImage::Format_RGB32);
                    frame.fill(Qt::white);
                    QPainter painter(&frame);
                    scene->render(&painter, QRectF(frame.rect()), QRectF(area));
                    painter.end();
                    if (!dir.isEmpty()) QVERIFY(frame.save(dir + "/fbd-scan.png"));
                    int label = 0;
                    for (int y = 0; y < frame.height(); ++y)
                        for (int x = 0; x < frame.width(); ++x)
                            if (frame.pixelColor(x,y) == QColor("#f0f9ff")) ++label;
                    QVERIFY(label > 30);
                }
                QCOMPARE(values.value("PLC_TASK_INSTANCE.COUNTERIL0.CNT").toInt(), i+1);
            } else if (tasks) {
                const int fast = i / 2 + 1;
                QCOMPARE(values.value("MAIN_INSTANCE.COUNTSLOW").toInt(), i / 3 + 1);
                QCOMPARE(values.value("MAIN_INSTANCE2.LEFTCOUNTER.TOTAL").toInt(), fast);
                QCOMPARE(values.value("MAIN_INSTANCE2.RIGHTCOUNTER.TOTAL").toInt(), 3*fast);
                QCOMPARE(values.value("MAIN_INSTANCE2.SUMVALUE").toInt(), 4*fast);
            } else if (cycle) {
                if (i == 1) QVERIFY(values.value("MAIN_INSTANCE.ORANGELIGHT").toBool());
                if (i == 25) QVERIFY(values.value("MAIN_INSTANCE.REDLIGHT").toBool());
                if (i == 50) QVERIFY(values.value("MAIN_INSTANCE.PEDESTRIANGREENLIGHT").toBool());
                if (i == 175) QVERIFY(values.value("MAIN_INSTANCE.GREENLIGHT").toBool());
            } else {
                QCOMPARE(values.value("MAIN_INSTANCE.ORANGELIGHT").toBool(), i >= 5 && i < 10);
            }
        }
    }
}

void EditorPersistenceTest::ucodeIntegers()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_integers_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(12));
        checkUcodeMemory(image, w.m_lastUcodeMap);
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/integers_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        for (uint expected : {0xffffffffu, 0xffffff00u, 0xffffffffu}) {
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QCOMPARE(values.value("SIGNEDVALUE").toInt(), -128);
            QCOMPARE(values.value("SMALLVALUE").toUInt(), 255u);
            QCOMPARE(values.value("WIDEVALUE").toLongLong(), 4294967295LL);
            QCOMPARE(values.value("RESULT").toLongLong(), qint64(expected));
            QCOMPARE(values.value("LOWPART").toUInt(), expected & 0xffffu);
            QCOMPARE(values.value("SIGNEDWIDE").toInt(), -128);
            toggleUcodeInput(sim, 0);
        }
    }
}

void EditorPersistenceTest::ucodeMod()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_mod_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(11));
        checkUcodeMemory(image, w.m_lastUcodeMap);
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/mod_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        for (int expected : {-2, 0, -2}) {
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QVERIFY(values.contains("REMAINDER"));
            QCOMPARE(values.value("REMAINDER").toInt(), expected);
            QCOMPARE(values.value("WIDERESULT").toInt(), 1);
            toggleUcodeInput(sim, 0);
        }
    }
}

void EditorPersistenceTest::ucodeShifts()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_shifts_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(10));
        checkUcodeMemory(image, w.m_lastUcodeMap);
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/shifts_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        QVERIFY(sim->stepProgram());
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
        QCOMPARE(values.value("LEFTBYTE").toUInt(), 2u);
        QCOMPARE(values.value("RIGHTWORD").toUInt(), 0x4000u);
        QCOMPARE(values.value("ROTATEDLEFT").toUInt(), 3u);
        QCOMPARE(values.value("ROTATEDRIGHT").toUInt(), 0x80000000u);
        toggleUcodeInput(sim, 0);
        QVERIFY(!sim->stepProgram());
        QVERIFY(w.m_lastDebugValues.isEmpty());
        const auto log = w.m_plcLogEdit->toPlainText();
        QVERIFY2(log.contains("N=-1") && log.contains("32-bit") && log.contains("project.st:"), qPrintable(log));
        if (lang == "ld") QVERIFY(log.contains("LD #14"));
        QVERIFY(w.jumpToUcodeDiagnostic(log));
        toggleUcodeInput(sim, 0);
        QVERIFY(sim->resetProgram());
        QVERIFY(sim->stepProgram());
    }
}

void EditorPersistenceTest::ucodeBits()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_bits_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(8));
        checkUcodeMemory(image, w.m_lastUcodeMap);
        QCOMPARE(w.m_lastUcodeMap.value("locations")["FLAGS"].toString(), QString("%MD3"));
        QVERIFY(w.m_consoleEdit->toPlainText().contains("UW 1/8"));
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/bits_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        for (quint32 expected : {0x800000ffu, 0xffu}) {
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QCOMPARE(values.value("MASKBYTE").toUInt(), 0xa5u);
            QCOMPARE(values.value("MASKWORD").toUInt(), 0xfaceu);
            QCOMPARE(values.value("FLAGS").toULongLong(), quint64(expected));
            toggleUcodeInput(sim, 0);
        }
    }
}

void EditorPersistenceTest::ucodeMath()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_math_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(7));
        checkUcodeMemory(image, w.m_lastUcodeMap);
        const auto allocation = w.m_lastUcodeMap.value("memory")["state"]["allocated_bytes"].toObject();
        QCOMPARE(allocation["variables"].toInt(), 12);
        QCOMPARE(allocation["graph"].toInt(), lang == "ld" ? 20 : 0);
        QVERIFY(w.m_consoleEdit->toPlainText().contains("Slots used"));
        QVERIFY(w.m_consoleEdit->toPlainText().contains(lang == "ld" ? "F 8/8" : "F 3/8"));
        QCOMPARE(w.m_lastUcodeMap["instruction_version"].toInt(), 7);
        QVERIFY(w.m_consoleEdit->toPlainText().contains("UCODE v7"));
        DownloadDialog dialog;
        QJsonObject config{{"di_count", 1}, {"do_count", 0}, {"max_image_bytes", image.size()},
                           {"max_state_bytes", int(quint8(image[16]))}};
        dialog.setUcodeTarget(UcodeTarget::fromDriver(config));
        QVERIFY(dialog.validateBinary(path + ".tzr", image)); // older driver with no instruction limit
        config["partition_bytes"] = image.size() + 256;
        config["reserved_bytes"] = 256;
        dialog.setUcodeTarget(UcodeTarget::fromDriver(config));
        QVERIFY(dialog.validateBinary(path + ".tzr", image));
        config["reserved_bytes"] = 257;
        dialog.setUcodeTarget(UcodeTarget::fromDriver(config));
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(path + ".tzr", image));
        config["reserved_bytes"] = 256;
        config["max_instruction_version"] = 6;
        dialog.setUcodeTarget(UcodeTarget::fromDriver(config));
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(path + ".tzr", image));
        config["max_instruction_version"] = 7;
        config["max_state_bytes"] = int(quint8(image[16])) - 1;
        dialog.setUcodeTarget(UcodeTarget::fromDriver(config));
        chooseMessage(QMessageBox::Ok);
        QVERIFY(!dialog.validateBinary(path + ".tzr", image));
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/math_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        QVERIFY(sim->stepProgram());
        QMap<QString, QVariant> values;
        for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
        QCOMPARE(values.value("SAMPLEROOT").toFloat(), 0.5f);
        QCOMPARE(values.value("WAVE").toFloat(), 0.47942555f);
        QCOMPARE(values.value("GROWTH").toFloat(), 2.4284666f);
        toggleUcodeInput(sim, 0);
        QVERIFY(!sim->stepProgram());
        QVERIFY(w.m_lastDebugValues.isEmpty());
        const auto log = w.m_plcLogEdit->toPlainText();
        QVERIFY2(log.contains("SQRT") && log.contains("project.st:"), qPrintable(log));
        if (lang == "ld") QVERIFY(log.contains("LD #11"));
        QVERIFY(w.jumpToUcodeDiagnostic(log));
        toggleUcodeInput(sim, 0);
        QVERIFY(sim->resetProgram());
        QVERIFY(sim->stepProgram());
    }
}

void EditorPersistenceTest::ucodeReal()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_real_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(6));
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/real_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        for (int expected : {4, 2, 4}) {
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QCOMPARE(values.value("RESULT").toInt(), expected);
            QCOMPARE(values.value("SCALED").toFloat(), expected == 4 ? 3.5f : 2.5f);
            if (lang == "ld")
                QCOMPARE(values.value("TIZI_VALUE10").toFloat(), expected == 4 ? -3.5f : 2.5f);
            toggleUcodeInput(sim, 0);
        }
    }
}

void EditorPersistenceTest::ucodeFunctions()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_functions_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(4));
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/functions_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        for (int expected : {10, 7, 10}) {
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            QCOMPARE(values.value("RESULT").toInt(), expected);
            if (lang == "ld") {
                QCOMPARE(values.value("TIZI_VALUE10").toInt(), expected == 10 ? -13 : 5);
                QCOMPARE(values.value("TIZI_VALUE11").toInt(), expected == 10 ? 13 : 5);
                QCOMPARE(values.value("TIZI_VALUE12").toInt(), expected == 10 ? 13 : 6);
                QCOMPARE(values.value("TIZI_VALUE13").toInt(), expected == 10 ? 11 : 6);
            }
            toggleUcodeInput(sim, 0);
        }
    }
}

void EditorPersistenceTest::ucodeMux()
{
    QTemporaryDir tmp;
    for (const auto& lang : QStringList{"st", "ld"}) {
        const auto path = tmp.filePath(lang + ".tizi");
        QVERIFY(QFile::copy(QString(TIZI_TEST_SOURCE_DIR) + "/tests/fixtures/ucode_mux_" +
                            lang + ".tizi", path));
        MainWindow w;
        QVERIFY(w.m_projectManager->openProject(path));
        w.openPouTab(w.m_project->pous.first());
        w.m_monitorEnabled = true;
        w.buildProject();
        QVERIFY2(!w.m_lastBuildOutput.isEmpty(), qPrintable(w.m_consoleEdit->toPlainText()));
        const auto image = read(w.m_lastBuildOutput);
        QCOMPARE(image.at(5), char(5));
        const auto dir = qEnvironmentVariable("TIZI_RUNTIME_OUTPUT");
        if (!dir.isEmpty()) {
            const QString base = dir + "/mux_" + lang;
            write(base + ".tzr", image);
            write(base + ".map.json", QJsonDocument(w.m_lastUcodeMap).toJson());
        }
        w.openSmartSim();
        w.downloadProject();
        auto* sim = w.m_smartSimWindow;
        QVERIFY(sim && sim->programReady());
        int previous = 0;
        for (const auto& scan : MuxTest::scans) {
            for (int bit = 0; bit < (lang == "ld" ? 1 : 4); ++bit)
                if ((previous ^ scan.inputs) & (1 << bit)) toggleUcodeInput(sim, bit);
            previous = scan.inputs;
            QVERIFY(sim->stepProgram());
            QMap<QString, QVariant> values;
            for (const auto& v : w.m_lastDebugValues) values[v.name.section('.', 1)] = v.value;
            MuxTest::check(values, scan, lang == "ld");
        }
        if (lang == "st") {
            toggleUcodeInput(sim, 3);
            QVERIFY(!sim->stepProgram());
            QVERIFY(w.m_lastDebugValues.isEmpty());
            const auto log = w.m_plcLogEdit->toPlainText();
            QVERIFY2(log.contains("K=-1") && log.contains("0..3"), qPrintable(log));
            QVERIFY(w.jumpToUcodeDiagnostic(log));
            auto* editor = w.findChild<QPlainTextEdit*>("stEditor");
            QVERIFY(editor);
            QCOMPARE(editor->textCursor().selectedText(), QString("Result"));
            toggleUcodeInput(sim, 3);
            QVERIFY(sim->resetProgram());
            QVERIFY(sim->stepProgram());
        }
    }
}
