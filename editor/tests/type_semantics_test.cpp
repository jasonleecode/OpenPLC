#include <QtTest>
#include <QTemporaryDir>
#include <QProcess>
#include <QFile>
#include "../src/core/models/ProjectModel.h"
#include "../src/core/compiler/StGenerator.h"

namespace {
void write(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) qFatal("Fixture write failed");
}
QByteArray read(const QString& path) {
    QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll();
}
QByteArray run(const QString& program, const QStringList& args) {
    QProcess p; p.start(program, args);
    if (!p.waitForStarted() || !p.waitForFinished(30000)) return "Process timeout: " + program.toUtf8();
    if (p.exitCode() || p.exitStatus() != QProcess::NormalExit)
        return "Exit " + QByteArray::number(p.exitCode()) + ": " + p.readAllStandardError() + p.readAllStandardOutput();
    return {};
}
QByteArray plcopen() {
    return R"(<project><types><pous>
<pou name="twice" pouType="function"><interface><returnType><INT/></returnType><inputVars><variable name="N"><type><INT/></type></variable></inputVars></interface><body><ST><p>twice := N * 2;</p></ST></body></pou>
<pou name="main" pouType="program"><interface>
<localVars retain="true"><variable name="Values"><type><array><dimension lower="-1" upper="1"/><dimension lower="2" upper="3"/><baseType><INT/></baseType></array></type></variable><variable name="Counter"><type><INT/></type><initialValue><simpleValue value="7"/></initialValue></variable></localVars>
<localVars nonretain="1"><variable name="Transient"><type><INT/></type><initialValue><simpleValue value="3"/></initialValue></variable></localVars>
<localVars constant="true"><variable name="CapValue"><type><INT/></type><initialValue><simpleValue value="10"/></initialValue></variable></localVars>
<localVars><variable name="InputBit" address="%IX0.0"><type><BOOL/></type></variable><variable name="OutputBit" address="%QX0.0"><type><BOOL/></type></variable><variable name="Memory" address="%MW1"><type><INT/></type></variable><variable name="Result"><type><INT/></type></variable></localVars>
</interface><body><ST><p>Values[-1,2] := 21;
Result := twice(Values[-1,2]);
Counter := Counter + 1;
OutputBit := InputBit;
Memory := Result;</p></ST></body></pou></pous></types></project>)";
}
VariableDecl& variable(PouModel* p, const QString& name) {
    for (auto& v : p->variables) if (v.name == name) return v;
    qFatal("Variable missing");
}
}

class TypeSemanticsTest : public QObject {
    Q_OBJECT
private slots:
    void roundtrip_data();
    void roundtrip();
    void executeDeclarations_data();
    void executeDeclarations();
    void rejectsUnsupported_data();
    void rejectsUnsupported();
    void namedTypes();
    void globalQualifiers();
};

void TypeSemanticsTest::roundtrip_data() {
    QTest::addColumn<bool>("native"); QTest::newRow("PLCopen") << false; QTest::newRow("native") << true;
}
void TypeSemanticsTest::roundtrip() {
    QFETCH(bool, native);
    QTemporaryDir dir; const auto path = dir.filePath("project.tizi"); write(path, plcopen());
    ProjectModel imported; QVERIFY(imported.loadFromFile(path));
    ProjectModel fresh;
    if (native) {
        for (const auto* p : imported.pous) {
            auto* added = fresh.addPou(p->name, p->pouType, p->language);
            added->variables = p->variables; added->code = p->code; added->returnType = p->returnType;
        }
    }
    auto& project = native ? fresh : imported;
    auto* main = project.findPou("main");
    QCOMPARE(variable(main, "Values").type, QString("ARRAY [-1..1, 2..3] OF INT"));
    QCOMPARE(variable(main, "Counter").qualifier, QString("RETAIN"));
    QCOMPARE(variable(main, "Transient").qualifier, QString("NON_RETAIN"));
    QCOMPARE(variable(main, "InputBit").address, QString("%IX0.0"));
    QCOMPARE(project.findPou("twice")->returnType, QString("INT"));
    variable(main, "Values").type = "ARRAY [-2..2, 2..3] OF DINT";
    variable(main, "Counter").qualifier = "NON_RETAIN";
    variable(main, "InputBit").address = "%IX1.2";
    project.findPou("twice")->returnType = "DINT";
    QVERIFY2(project.saveToFile(path), qPrintable(project.errorString()));
    QVERIFY(project.saveToFile(path));
    ProjectModel reloaded; QVERIFY(reloaded.loadFromFile(path));
    QCOMPARE(variable(reloaded.findPou("main"), "Values").type, QString("ARRAY [-2..2, 2..3] OF DINT"));
    QCOMPARE(variable(reloaded.findPou("main"), "Counter").qualifier, QString("NON_RETAIN"));
    QCOMPARE(variable(reloaded.findPou("main"), "InputBit").address, QString("%IX1.2"));
    QCOMPARE(reloaded.findPou("twice")->returnType, QString("DINT"));
    const auto st = StGenerator::fromFile(path); QVERIFY2(!st.isEmpty(), qPrintable(StGenerator::lastError()));
    QVERIFY(st.contains("FUNCTION twice : DINT"));
    QVERIFY(st.contains("Values : ARRAY [-2..2, 2..3] OF DINT"));
    QVERIFY(st.contains("InputBit AT %IX1.2 : BOOL"));
    const auto good = read(path);
    variable(reloaded.findPou("main"), "Values").type = "ARRAY [4..0] OF INT";
    reloaded.markDirty(); QVERIFY(!reloaded.saveToFile(path));
    QCOMPARE(read(path), good); QVERIFY(reloaded.isDirty());
}

void TypeSemanticsTest::executeDeclarations_data() { roundtrip_data(); }
void TypeSemanticsTest::executeDeclarations() {
    QFETCH(bool, native);
    QTemporaryDir dir; const auto path = dir.filePath("project.tizi"); write(path, plcopen());
    ProjectModel imported; QVERIFY(imported.loadFromFile(path)); ProjectModel fresh;
    if (native) for (const auto* p : imported.pous) {
        auto* added = fresh.addPou(p->name, p->pouType, p->language);
        added->variables = p->variables; added->code = p->code; added->returnType = p->returnType;
    }
    QVERIFY((native ? fresh : imported).saveToFile(path));
    const auto st = StGenerator::fromFile(path); QVERIFY2(!st.isEmpty(), qPrintable(StGenerator::lastError()));
    const auto stFile = dir.filePath("program.st"); write(stFile, st.toUtf8());
    const QString matiec = MATIEC_DIR;
    const auto error = run(matiec + "/iec2c", {"-p", "-i", "-I", matiec + "/lib", "-T", dir.path(), stFile});
    QVERIFY2(error.isEmpty(), qPrintable(QString::fromUtf8(error) + "\n" + st));
    const auto harness = dir.filePath("test.c");
    write(harness, R"(#include "iec_std_lib.h"
#include "POUS.h"
#define __LOCATED_VAR(type, name, ...) type storage##name; type *name = &storage##name;
#include "LOCATED_VARIABLES.h"
#undef __LOCATED_VAR
TIME __CURRENT_TIME;
BOOL __DEBUG = 0;
extern MAIN RESOURCE1__MAIN_INSTANCE;
extern void config_init__(void);
extern void config_run__(unsigned long);
int main(void) {
  config_init__();
  if (!(RESOURCE1__MAIN_INSTANCE.COUNTER.flags & __IEC_RETAIN_FLAG)) return 1;
  if (RESOURCE1__MAIN_INSTANCE.TRANSIENT.flags & __IEC_RETAIN_FLAG) return 2;
  if (RESOURCE1__MAIN_INSTANCE.COUNTER.value != 7) return 3;
  *__IX0_0 = 1;
  config_run__(0);
  if (RESOURCE1__MAIN_INSTANCE.RESULT.value != 42 || *__MW1 != 42 || !*__QX0_0) return 4;
  if (RESOURCE1__MAIN_INSTANCE.COUNTER.value != 8) return 5;
  *__IX0_0 = 0;
  config_run__(1);
  if (*__QX0_0 || RESOURCE1__MAIN_INSTANCE.COUNTER.value != 9) return 6;
  return 0;
})");
    const auto binary = dir.filePath("program");
    QCOMPARE(run("cc", {"-w", "-I", matiec + "/lib/C", "-I", dir.path(), harness,
        dir.filePath("config.c"), dir.filePath("resource1.c"), "-lm", "-o", binary}), QByteArray());
    QCOMPARE(run(binary, {}), QByteArray());
}

void TypeSemanticsTest::rejectsUnsupported_data() {
    QTest::addColumn<QByteArray>("source"); QTest::addColumn<QString>("message");
    auto row = [](const char* label, QByteArray xml, const QString& text) { QTest::newRow(label) << xml << text; };
    row("missing dimensions", QByteArray(plcopen()).replace("<dimension lower=\"-1\" upper=\"1\"/><dimension lower=\"2\" upper=\"3\"/>", ""), "no dimensions");
    row("reversed bounds", QByteArray(plcopen()).replace("lower=\"-1\"", "lower=\"9\""), "Invalid array range");
    row("symbolic bounds", QByteArray(plcopen()).replace("lower=\"-1\"", "lower=\"MIN\""), "integer bounds required");
    row("conflicting qualifiers", QByteArray(plcopen()).replace("retain=\"true\"", "retain=\"true\" constant=\"true\""), "conflicting");
    row("unsupported persistence", QByteArray(plcopen()).replace("retain=\"true\"", "persistent=\"true\""), "PERSISTENT");
    row("invalid boolean qualifier", QByteArray(plcopen()).replace("retain=\"true\"", "retain=\"yes\""), "Invalid retain");
    row("aggregate initializer", QByteArray(plcopen()).replace("<simpleValue value=\"7\"/>", "<arrayValue><value><simpleValue value=\"7\"/></value></arrayValue>"), "compound initial");
    row("inline struct", QByteArray(plcopen()).replace("<INT/>", "<struct/>"), "Unsupported IEC type");
    row("struct members preserved", QByteArray(plcopen()).replace("<type><BOOL/></type>", "<type><struct><variable name=\"Member\"><type><INT/></type></variable></struct></type>"), "Unsupported IEC type");
    row("wildcard address", QByteArray(plcopen()).replace("%IX0.0", "%IX*"), "concrete location");
    row("missing return", QByteArray(plcopen()).replace("<returnType><INT/></returnType>", ""), "Missing IEC type");
    row("native invalid type", R"(<TiZiProject><pou name="main" type="program"><variables><var name="A" class="Local" type="ARRAY OF INT"/></variables><code/></pou></TiZiProject>)", "Unsupported IEC type");
    row("native global", R"(<TiZiProject><pou name="main" type="program"><variables><var name="A" class="Global" type="INT"/></variables><code/></pou></TiZiProject>)", "variable class");
}
void TypeSemanticsTest::rejectsUnsupported() {
    QFETCH(QByteArray, source); QFETCH(QString, message);
    QVERIFY(StGenerator::fromXml(source).isEmpty());
    QVERIFY2(StGenerator::lastError().contains(message), qPrintable(StGenerator::lastError()));
    if (source.startsWith("<project>")) {
        QTemporaryDir dir; const auto path = dir.filePath("unsupported.xml"); write(path, source);
        ProjectModel p; QVERIFY(p.loadFromFile(path));
        // Unexposed invalid/unsupported XML must not become silently valid on save.
        if (p.saveToFile(path)) {
            QVERIFY(StGenerator::fromFile(path).isEmpty());
            QVERIFY2(StGenerator::lastError().contains(message), qPrintable(StGenerator::lastError()));
        }
    }
    QVERIFY(!StGenerator::fromXml(plcopen()).isEmpty());
    QVERIFY(StGenerator::lastError().isEmpty());
}
void TypeSemanticsTest::namedTypes()
{
    const QByteArray xml = R"(<project><types><dataTypes>
<dataType name="Payload"><baseType><struct><variable name="Val"><type><derived name="Reading"/></type></variable></struct></baseType></dataType>
<dataType name="Reading"><baseType><INT/></baseType></dataType>
<dataType name="Samples"><baseType><array><dimension lower="0" upper="1"/><baseType><derived name="Reading"/></baseType></array></baseType></dataType>
</dataTypes><pous><pou name="main" pouType="program"><interface><localVars>
<variable name="Data"><type><derived name="Payload"/></type></variable>
<variable name="Items"><type><derived name="Samples"/></type></variable></localVars></interface>
<body><ST><p>Items[0] := 7; Data.Val := Items[0];</p></ST></body></pou></pous></types></project>)";
    QTemporaryDir dir;
    const auto st = StGenerator::fromXml(xml);
    QVERIFY2(!st.isEmpty(), qPrintable(StGenerator::lastError()));
    QVERIFY(st.indexOf("Reading : INT") < st.indexOf("Payload : STRUCT"));
    const auto program = dir.filePath("types.st");
    write(program, st.toUtf8());
    const QString matiec = MATIEC_DIR;
    QCOMPARE(run(matiec + "/iec2c", {"-p","-i","-I",matiec+"/lib","-T",dir.path(),program}), QByteArray());
    QCOMPARE(run("cc", {"-w","-I",matiec+"/lib/C","-c",dir.filePath("resource1.c"),"-o",dir.filePath("test.o")}), QByteArray());
    auto cycle = xml;
    cycle.replace("<INT/>", "<derived name=\"Payload\"/>");
    QVERIFY(StGenerator::fromXml(cycle).isEmpty());
    QVERIFY(StGenerator::lastError().contains("Recursive data type"));
}

void TypeSemanticsTest::globalQualifiers() {
    auto source = plcopen();
    source.replace("</project>", R"(<instances><configurations><configuration name="config"><globalVars retain="true"><variable name="Saved"><type><INT/></type></variable></globalVars><resource name="resource1"><globalVars retain="true"><variable name="Scratch" address="%MW2"><type><INT/></type></variable></globalVars><task name="tick" interval="T#10ms"><pouInstance name="main_instance" typeName="main"/></task></resource></configuration></configurations></instances></project>)");
    const auto st = StGenerator::fromXml(source);
    QVERIFY2(!st.isEmpty(), qPrintable(StGenerator::lastError()));
    QCOMPARE(st.count("VAR_GLOBAL RETAIN"), 2);
    QVERIFY(st.contains("Scratch AT %MW2 : INT"));
    QTemporaryDir dir; const auto path = dir.filePath("globals.st"); write(path, st.toUtf8());
    const QString matiec = MATIEC_DIR;
    const auto error = run(matiec + "/iec2c", {"-p", "-i", "-I", matiec + "/lib", "-T", dir.path(), path});
    QVERIFY2(error.isEmpty(), error.constData());
    auto unsupported = source;
    unsupported.replace("<globalVars retain=\"true\">", "<globalVars nonretain=\"true\">");
    QVERIFY(StGenerator::fromXml(unsupported).isEmpty());
    QVERIFY(StGenerator::lastError().contains("VAR_GLOBAL NON_RETAIN"));
    // Legacy native functions remain BOOL only when returnType was absent.
    QVERIFY(StGenerator::fromXml("<TiZiProject><pou name=\"F\" type=\"function\"><code>F := TRUE;</code></pou></TiZiProject>").contains("FUNCTION F : BOOL"));
}

QTEST_GUILESS_MAIN(TypeSemanticsTest)
#include "type_semantics_test.moc"
