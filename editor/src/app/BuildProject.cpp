#include "MainWindow.h"
#include "../core/models/BlockLibrary.h"
#include "ProjectManager.h"
#include "DriverModes.h"
#include "../comm/DeviceDebugSession.h"
#include "../comm/PlcProtocol.h"
#include "../core/compiler/DebugSymbols.h"
#include "../sim/smartsim.h"
#include <QAction>
#include <QDataStream>
#include <QCryptographicHash>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QTabWidget>

#include "UcodeDiagnostics.h"
#include "../core/compiler/BuildOutput.h"
#include "../core/compiler/XcodeIo.h"
#include "../core/compiler/StGenerator.h"
#include <QProcess>
#include "../core/compiler/UcodeBuild.h"
#include <QTemporaryDir>
#include <QtEndian>

// ============================================================
// 编译：将整个项目 PLCopen XML 转换为 ST 中间代码，显示到控制台
// ============================================================
static QStringList ucodeMemoryLines(const QJsonObject& memory)
{
    const auto image = memory["image"].toObject();
    const auto state = memory["state"].toObject();
    const auto bytes = state["allocated_bytes"].toObject();
    const auto bits = state["m_bits"].toObject();
    const auto banks = state["banks"].toObject();
    QStringList lines;
    if (image["partition_bytes"].isDouble()) {
        lines << MainWindow::tr("Program partition %1 B, reserved %2 B, usable image limit %3 B")
                 .arg(image["partition_bytes"].toInt()).arg(image["reserved_bytes"].toInt())
                 .arg(image["limit_bytes"].toInt());
    }
    lines << MainWindow::tr("Image — header %1 B, initial values %2 B, code %3 B (including %4 B of constants), CRC %5 B, free %6 B")
             .arg(image["header_bytes"].toInt()).arg(image["initial_bytes"].toInt())
             .arg(image["code_bytes"].toInt()).arg(image["inline_literal_bytes"].toInt())
             .arg(image["crc_bytes"].toInt()).arg(image["free_bytes"].toInt());
    lines << MainWindow::tr("State — fixed %1 B, variables %2 B, instances %3 B, graph %4 B, scratch %5 B, free %6 B")
             .arg(state["fixed_bytes"].toInt()).arg(bytes["variables"].toInt()).arg(bytes["instances"].toInt())
             .arg(bytes["graph"].toInt()).arg(bytes["scratch"].toInt()).arg(state["free_bytes"].toInt());
    lines << MainWindow::tr("M bits in fixed storage — variables %1, instances %2, graph %3, scratch %4")
             .arg(bits["variables"].toInt()).arg(bits["instances"].toInt())
             .arg(bits["graph"].toInt()).arg(bits["scratch"].toInt());
    const auto retain = memory["retain"].toObject();
    if (retain["record_bytes"].toInt())
        lines << MainWindow::tr("RETAIN — %1 B of values, %2 B per record, layout %3")
                 .arg(retain["data_bytes"].toInt()).arg(retain["record_bytes"].toInt())
                 .arg(retain["layout_id"].toString());
    QStringList counts;
    for (const auto& key : QStringList{"M", "T", "C", "E", "W", "D", "MS", "F", "B", "UW", "UD", "SI", "USI", "UI", "UDI"}) {
        const auto bank = banks[key].toObject();
        if (bank.isEmpty()) continue;
        counts << QString("%1 %2/%3").arg(key).arg(bank["used"].toInt()).arg(bank["capacity"].toInt());
    }
    lines << MainWindow::tr("Slots used — %1").arg(counts.join(", "));
    lines << MainWindow::tr("Operand stack %1 B. Native stack usage depends on the firmware.")
             .arg(memory["operand_stack_bytes"].toInt());
    return lines;
}

void MainWindow::invalidateBuild()
{
    m_lastBuildOutput.clear();
    m_lastBuildIdentity.clear();
    m_lastUcodeMap = {};
    m_graphTargets.clear();
    m_disabledPoints.clear();
    m_disabledCondition.clear();
    m_conditionName.clear();
    m_executionPc = -1;
    m_ucodeSourceHash.clear();
    m_ucodeBuildLines.clear();
}

bool MainWindow::clearBuildFiles(const QString& dir)
{
    if (BuildOutput::clean(dir)) return true;
    const auto error = tr("Cannot safely clean build output for %1.").arg(m_project->filePath);
    m_consoleEdit->appendPlainText(error);
    statusBar()->showMessage(error, 5000);
    return false;
}

bool MainWindow::cleanBuild()
{
    invalidateBuild();
    m_consoleEdit->clear();
    m_consoleTabs->setCurrentWidget(m_consoleEdit);
    if (!m_project || m_project->filePath.isEmpty()) {
        m_consoleEdit->appendPlainText(tr("[ Clean ] No saved project loaded."));
        return false;
    }
    if (!clearBuildFiles(BuildOutput::directory(*m_project))) return false;
    if (!m_smartSimWindow && !m_deviceDebug->isConnected()) refreshDebugInstances({});
    m_consoleEdit->appendPlainText(tr("[ Clean ] Build output cleared."));
    statusBar()->showMessage(tr("Cleaned."), 2000);
    return true;
}

void MainWindow::buildProject()
{
    if (!m_project) {
        m_consoleEdit->appendPlainText(tr("[ Build ] No project loaded."));
        m_consoleTabs->setCurrentWidget(m_consoleEdit);
        return;
    }

    invalidateBuild();
    m_consoleEdit->clear();
    m_consoleTabs->setCurrentWidget(m_consoleEdit);

    // ── 若项目尚未保存，提示先保存 ─────────────────────────────────
    if (m_project->filePath.isEmpty()) {
        m_consoleEdit->appendPlainText(
            tr("[ Build ] Project not saved. Please save first (Ctrl+S)."));
        statusBar()->showMessage(tr("Build failed: unsaved project."), 4000);
        return;
    }

    m_consoleEdit->appendPlainText(
        tr("[ Build ] Building \"%1\" ...").arg(m_project->projectName));

    // ── 自动同步并保存 ──────────────────────────────────────────────
    if (!m_projectManager->saveProject()) {
        statusBar()->showMessage(tr("Save failed or cancelled; operation stopped."), 5000);
        return;
    }

    // ── Step 1/3: 生成 IEC 61131-3 ST ──────────────────────────────
    const bool ucode = m_project->mode == "UCODE";
    const QString outputDir = BuildOutput::directory(*m_project);
    if (!clearBuildFiles(outputDir)) return;
    m_consoleEdit->appendPlainText(ucode ? tr("[ 1/3 ] Generating IEC 61131-3 ST ...")
                                        : tr("[ 1/5 ] Generating IEC 61131-3 ST ..."));

    QString xmlContent;
    {
        QFile f(m_project->filePath);
        if (f.open(QFile::ReadOnly | QFile::Text))
            xmlContent = QString::fromUtf8(f.readAll());
    }
    if (xmlContent.isEmpty()) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot read project file."));
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }

    QString stCode = StGenerator::fromXml(xmlContent, !ucode, ucode);
    if (ucode) {
        m_ucodeSourceHash = QCryptographicHash::hash(xmlContent.toUtf8(), QCryptographicHash::Sha256);
        m_ucodeBuildLines = stCode.split('\n');
    }
    if (stCode.isEmpty()) {
        if (ucode) UcodeDiagnostics::append(m_consoleEdit, StGenerator::lastError(), QT_TR_NOOP("       Error: %1"));
        else m_consoleEdit->appendPlainText(tr("       Error: ") + StGenerator::lastError());
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }
    m_consoleEdit->appendPlainText(
        tr("       OK — %1 lines").arg(stCode.count('\n') + 1));

    // ── 查找 matiec 工具目录 ────────────────────────────────────────
    auto findMatiecDir = []() -> QString {
        QStringList candidates = {
            QString(MATIEC_DIR),    // CMake 注入的绝对路径（开发模式）
#if defined(Q_OS_MAC)
            // macOS .app bundle：Contents/MacOS → OpenPLC/tools/matiec_mac
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + "/../../../../../tools/matiec_mac"),
#else
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + "/../../tools/matiec_linux"),
#endif
            // Linux / non-bundle build 目录
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + "/../../tools/matiec_mac"),
        };
        for (const QString& p : candidates) {
#if !defined(Q_OS_MAC)
            if (p.endsWith("/matiec_mac"))
                continue;
#endif
            QFileInfo iec2c(p + "/iec2c");
            QFileInfo iec2iec(p + "/iec2iec");
            if (iec2c.exists() && iec2iec.exists()
                && iec2c.isExecutable() && iec2iec.isExecutable())
                return p;
        }
        return {};
    };

    const QString matiecDir = findMatiecDir();
    if (!ucode && matiecDir.isEmpty()) {
        m_consoleEdit->appendPlainText(
            tr("       Error: matiec tools not found.\n"
            "       Expected at: ") + QString(MATIEC_DIR));
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }
    const QString libDir = matiecDir + "/lib";

    // ── 准备临时构建目录 ────────────────────────────────────────────
    if (!QDir().mkpath(outputDir)) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
        return;
    }
    QTemporaryDir staging(outputDir + "/.build-XXXXXX");
    if (!staging.isValid()) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
        return;
    }
    const QString buildDir = staging.path();
    const QString outDir = buildDir + "/out_c";
    QJsonObject debugManifest;
    const auto publish = [&](const QString& path) {
        const auto name = QFileInfo(path).fileName();
        const auto identity = DebugSymbols::fingerprint(m_project);
        if (identity.isEmpty() || BuildOutput::directory(*m_project) != outputDir ||
            !BuildOutput::publish(outputDir, buildDir, name)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return false;
        }
        m_lastBuildOutput = outputDir + "/" + name;
        m_lastBuildIdentity = identity;
        if (!ucode) refreshDebugInstances(debugManifest);
        return true;
    };

    // 写入临时 ST 文件
    const QString stFile = buildDir + "/project.st";
    {
        QFile f(stFile);
        if (!f.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + stFile);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const auto bytes = (ucode ? stCode : StGenerator::forMatiec(stCode)).toUtf8();
        if (f.write(bytes) != bytes.size() || !f.flush()) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + stFile);
            return;
        }
    }

    // ── Step 2/3: iec2iec — 语法校验 ───────────────────────────────
    // matiec defines RTC as a function block and lacks WSTRING overloads.
    // The UCODE frontend checks the original, unmodified extensions.
    static const QRegularExpression extensions(
        R"(\b(?:WSTRING|STARTUP|WATCHDOG|SINGLE|DATE_AND_TIME|TOD|DT|DATE|TIME_OF_DAY)\b|\bRTC\s*\(|'[^'\n]*[^\x00-\x7f]|"[^"\n]*[^\x00-\x7f])",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression comments(R"re('(?:\$[\s\S]|[^'])*'(*SKIP)(*F)|"(?:\$[\s\S]|[^"])*"(*SKIP)(*F)|\(\*[\s\S]*?\*\)|//[^\n]*)re");
    if (ucode && (matiecDir.isEmpty() || extensions.match(QString(stCode).replace(comments, " ")).hasMatch())) {
        m_consoleEdit->appendPlainText(tr("[ 2/3 ] Using UCODE type checking."));
    } else {
        m_consoleEdit->appendPlainText(ucode ? tr("[ 2/3 ] Validating ST (iec2iec) ...")
                                            : tr("[ 2/5 ] Validating ST (iec2iec) ..."));
        QProcess proc;
        // -p: 允许前向引用  -i: 允许无参数 POU（PROGRAM 通常无 I/O 参数）
        QString validationFile = stFile;
        QTemporaryDir validationDir(buildDir + "/check-XXXXXX");
        if (ucode) {
            // Bundled matiec drops bounded STRING declarations. Let it check
            // the unbounded type, keeping positions and the original compiler input intact.
            static const QRegularExpression length(
                R"re(\(\*.*?\*\)|//[^\n]*|'(?:\$[^\n]|[^'$])*'|\bW?STRING[ \t]*(\[[ \t]*[0-9]+[ \t]*\]))re",
                QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
            QString check = stCode;
            auto matches = length.globalMatch(stCode);
            while (matches.hasNext()) {
                const auto m = matches.next();
                if (m.capturedStart(1) >= 0)
                    check.replace(m.capturedStart(1), m.capturedLength(1), QString(m.capturedLength(1), ' '));
            }
            // Validate the extension's IEC signature with matiec; only the
            // original source is compiled and mapped by the UCODE frontend.
            for (const auto& d : BlockLibrary::firmware()) {
                if (!stCode.contains(d.name, Qt::CaseInsensitive)) continue;
                check += "\nFUNCTION_BLOCK " + d.name + "\nVAR_INPUT\n";
                for (const auto& pin : d.inputs) check += pin + " : " + d.inputTypes[pin] + ";\n";
                check += "END_VAR\nVAR_OUTPUT\n";
                for (const auto& pin : d.outputs) check += pin + " : " + d.outputTypes[pin] + ";\n";
                const auto pin = d.outputs.first();
                check += "END_VAR\n" + pin + " := " + pin + ";\nEND_FUNCTION_BLOCK\n";
            }
            if (check != stCode) {
                validationFile = validationDir.filePath("project.st");
                QFile f(validationFile);
                const auto bytes = check.toUtf8();
                if (!validationDir.isValid() || !f.open(QFile::WriteOnly) || f.write(bytes) != bytes.size() || !f.flush()) {
                    m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + validationFile);
                    return;
                }
            }
        }
        QStringList args = {"-p", "-i", "-I", libDir, validationFile};
        proc.start(matiecDir + "/iec2iec", args);
        if (!proc.waitForFinished(30000)) {
            m_consoleEdit->appendPlainText(tr("       Error: iec2iec timed out."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const QString errOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!errOut.isEmpty()) {
            if (ucode) UcodeDiagnostics::append(m_consoleEdit, errOut);
            else m_consoleEdit->appendPlainText(errOut);
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            m_consoleEdit->appendPlainText(tr("       Validation FAILED."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        m_consoleEdit->appendPlainText(tr("       OK"));
    }

    const QString target = m_project->targetType;  // "Linux" / "Mac" / "Embedded"
    // 查找 WASI-SDK 目录（XCODE 模式使用）
    auto findWasiSdkDir = []() -> QString {
        QStringList candidates = {
            qEnvironmentVariable("WASI_SDK_DIR"),
            QCoreApplication::applicationDirPath() + "/tools/wasm/wasi-sdk",
            QString(WASI_SDK_DIR),
        };
        for (const QString& p : candidates) {
            if (!p.isEmpty() && QFileInfo(p + "/bin/clang").isExecutable() &&
                (QFileInfo(p + "/share/wasi-sysroot/include/stdio.h").exists() || QFileInfo(p + "/share/wasi-sysroot/include/wasm32-wasi/stdio.h").exists())) return p;
        }
        return {};
    };

    const QString driverDir = DriverModes::directory(m_project->driver, target);
    if (driverDir.isEmpty()) {
        m_consoleEdit->appendPlainText(
            tr("       Error: no driver found for target \"%1\".\n"
                    "       Expected in: %2").arg(target, DriverModes::roots().join(", ")));
        statusBar()->showMessage(tr("Build failed."), 4000);
        return;
    }

    // 加载 driver.json
    QJsonObject driver, compObj;
    {
        QFile driverFile(driverDir + "/driver.json");
        if (!driverFile.open(QFile::ReadOnly)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot read driver.json at ") + driverDir);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(driverFile.readAll(), &err);
        if (doc.isNull()) {
            m_consoleEdit->appendPlainText(tr("       Error: driver.json parse error: ") + err.errorString());
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        driver  = doc.object();
        const auto supported = driver["mode"];
        const bool supports = supported.isArray() ? supported.toArray().contains(m_project->mode) : supported.toString()==m_project->mode;
        if (!supports) {
            m_consoleEdit->appendPlainText(tr("Error: target %1 does not support %2").arg(driver["name"].toString(),m_project->mode));
            statusBar()->showMessage(tr("Build failed: unsupported target mode."),4000); return;
        }
        compObj = DriverModes::compiler(driver, m_project->mode);
    }

    if (ucode) {
        m_consoleEdit->appendPlainText(tr("[ 3/3 ] Compiling ST to UCODE ..."));
        UcodeBuild build;
        switch (build.run(*m_project, compObj, stFile, buildDir)) {
        case UcodeBuild::InvalidTarget:
            m_consoleEdit->appendPlainText(tr("Invalid UCODE driver limits."));
            return;
        case UcodeBuild::CompilationFailed:
            UcodeDiagnostics::append(m_consoleEdit, build.diagnostic, QT_TR_NOOP("UCODE compilation failed: %1"));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        case UcodeBuild::InvalidImage:
            m_consoleEdit->appendPlainText(tr("UCODE resource failed validation."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        case UcodeBuild::Success: break;
        }
        const auto& image = build.image;
        const auto& data = build.data;
        const auto& map = build.map;
        const auto memory = map["memory"].toObject();
        const auto limits = UcodeTarget::fromDriver(compObj);
        const int maxImage = limits.imageLimit(), maxState = limits.stateLimit();
        if (!publish(image)) return;
        m_lastUcodeMap = map;
        m_consoleEdit->appendPlainText(tr("UCODE v%1 image: %2/%3 bytes, state: %4/%5 bytes, cycle: %6 ms")
            .arg(quint8(data[5])).arg(data.size()).arg(maxImage).arg(qFromLittleEndian<quint16>(data.constData()+16))
            .arg(maxState).arg(qFromLittleEndian<quint16>(data.constData()+6)));
        m_consoleEdit->appendPlainText(ucodeMemoryLines(memory).join('\n'));
        m_consoleEdit->appendPlainText(tr("[ Build ] SUCCESS  -->  %1").arg(m_lastBuildOutput));
        statusBar()->showMessage(tr("Build complete -- %1 (%2 bytes)")
                                 .arg(QFileInfo(image).fileName()).arg(data.size()), 5000);
        return;
    }

    const QString outputName = compObj["output_name"].toString("plc_program");
    const QString outputSuffix = compObj["output_suffix"].toString(m_project->mode == "XCODE" ? ".wasm" : "");
    const auto postBuild = compObj.value("post_build").toObject(driver.value("post_build").toObject());
    const QString binSuffix = postBuild["output_suffix"].toString(".bin");
    if (!BuildOutput::localName(outputName) || !BuildOutput::localName(outputName + outputSuffix) ||
        !BuildOutput::localName(outputName + binSuffix) || !QDir().mkpath(outDir)) {
        m_consoleEdit->appendPlainText(tr("       Error: cannot write ") + outputDir);
        return;
    }
    m_consoleEdit->appendPlainText(tr("[ 3/5 ] Compiling to C (iec2c) ..."));
    {
        QProcess proc;
        QStringList args = {"-p", "-i", "-I", libDir, "-T", outDir, stFile};
        proc.start(matiecDir + "/iec2c", args);
        if (!proc.waitForFinished(30000)) {
            m_consoleEdit->appendPlainText(tr("       Error: iec2c timed out."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const QString errOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!errOut.isEmpty())
            m_consoleEdit->appendPlainText(errOut);
        if (proc.exitCode() != 0) {
            m_consoleEdit->appendPlainText(tr("       Compilation FAILED."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
    }

    m_consoleEdit->appendPlainText(tr("       OK"));

    quint64 scanNs=0;
    for(const auto& name:QDir(outDir).entryList({"*.c"},QDir::Files)){
        QFile source(outDir+"/"+name);if(!source.open(QFile::ReadOnly))continue;
        const auto match=QRegularExpression("common_ticktime__\\s*=\\s*(\\d+)").match(QString::fromUtf8(source.readAll()));
        if(match.hasMatch()){scanNs=match.captured(1).toULongLong();break;}
    }
    if(!scanNs || scanNs%1000000 || scanNs/1000000>65535){m_consoleEdit->appendPlainText(tr("Runtime requires an integral scan period from 1 to 65535 ms"));return;}


    QStringList iecSources;
    try {
        iecSources=DebugSymbols::prepareSources(outDir);
        const QString symbols=buildDir+"/plc_debug.c";
        debugManifest = DebugSymbols::generate(outDir, symbols, m_project, DebugSymbols::fingerprint(m_project));
        iecSources << symbols;
    }catch(const QString& error){m_consoleEdit->appendPlainText(error);return;}

    // ─────────────────────────────────────────────────────────────────
    // ══ XCODE 模式：wasi-clang → .wasm 字节码 ══
    // ─────────────────────────────────────────────────────────────────
    if (m_project->mode == "XCODE") {

        const QString wasiSdkDir = findWasiSdkDir();
        if (wasiSdkDir.isEmpty()) {
            m_consoleEdit->appendPlainText(
                tr("       Error: WASI-SDK not found.\n"
                "       Run python3 editor/tools/install_wasi_sdk.py, or set WASI_SDK_DIR.\n"
                "       Default installation:\n"
                "       ") + QString(WASI_SDK_DIR));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        m_consoleEdit->appendPlainText(QString("       WASI-SDK: %1").arg(wasiSdkDir));

        // Step 4/5: 读取 WASM wrapper 模板
        m_consoleEdit->appendPlainText(tr("[ 4/5 ] Generating WASM wrapper from driver template ..."));
        m_consoleEdit->appendPlainText(tr("       Driver: %1  [XCODE]").arg(driver["name"].toString()));

        const QString templatePath = driverDir + "/" + compObj["template"].toString();
        QString wrapperContent;
        {
            QFile tmpl(templatePath);
            if (!tmpl.open(QFile::ReadOnly | QFile::Text)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot read template: ") + templatePath);
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            wrapperContent = QString::fromUtf8(tmpl.readAll());
        wrapperContent.replace("TIZI_GENERATED_SCAN_MS",QString::number(scanNs/1000000));
        }

        const QString wrapperFile  = buildDir + "/" + outputName + "_main.c";
        const QString wasmFile     = buildDir + "/" + outputName + outputSuffix;
        {
            QFile f(wrapperFile);
            if (!f.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot write wrapper file."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            f.write(wrapperContent.toUtf8());
        }
        m_consoleEdit->appendPlainText(tr("       OK"));

        const QString ioFile = buildDir + "/plc_io.c";
        try {
            QFile locations(outDir+"/LOCATED_VARIABLES.h");
            if(!locations.open(QIODevice::ReadOnly)) throw QString("Cannot read located variable declarations");
            const auto code=xcodeIoSource(QString::fromUtf8(locations.readAll()),compObj["di_count"].toInt(0),compObj["do_count"].toInt(0));
            QFile io(ioFile);
            if(!io.open(QIODevice::WriteOnly|QIODevice::Truncate) || io.write(code.toUtf8())!=code.toUtf8().size()) throw QString("Cannot write XCODE I/O bindings");
        } catch(const QString& error) {
            m_consoleEdit->appendPlainText(tr("Error: ")+error); return;
        }

        // Step 5/5: wasi-clang → .wasm
        m_consoleEdit->appendPlainText(tr("[ 5/5 ] Compiling to WASM (wasi-clang) ..."));
        {
            const QString wasiClang   = wasiSdkDir + "/bin/clang";
            const QString wasiSysroot = wasiSdkDir + "/share/wasi-sysroot";

            QProcess proc;
            QStringList args;

            // sysroot + target
            args << "--sysroot=" + wasiSysroot;

            // driver cflags（含 --target=wasm32-wasi）
            for (const QJsonValue& v : compObj["cflags"].toArray())
                args << v.toString();

            // driver include_dirs（相对 driverDir，通常为空）
            for (const QJsonValue& v : compObj["include_dirs"].toArray())
                args << "-I" << (driverDir + "/" + v.toString());

            // matiec 头文件 + iec2c 生成的头文件
            args << "-I" << QString(SIM_RUNTIME_DIR) + "/../../../runtime/include" << "-I" << QString(SIM_RUNTIME_DIR) << "-I" << matiecDir + "/lib/C"
                 << "-I" << outDir;
            // 注意：WASI sysroot 自带 time.h，不需要 -include time.h

            // 源文件
            args << wrapperFile << ioFile << iecSources;

            // 输出
            args << "-o" << wasmFile;

            args<<"-Wl,--export=plc_period_ms"<<"-Wl,--export=plc_debug_buffer"<<"-Wl,--export=plc_debug_request";
            // driver ldflags（--no-entry / --export=...）
            for (const QJsonValue& v : compObj["ldflags"].toArray())
                args << v.toString();

            // 项目自定义标志
            if (!m_project->cflags.isEmpty())
                args << m_project->cflags.split(' ', Qt::SkipEmptyParts);
            if (!m_project->ldflags.isEmpty())
                args << m_project->ldflags.split(' ', Qt::SkipEmptyParts);

            proc.start(wasiClang, args);
            if (!proc.waitForFinished(60000)) {
                m_consoleEdit->appendPlainText(tr("       Error: wasi-clang timed out."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            const QString ccOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
            const QString ccErr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            if (!ccOut.isEmpty()) m_consoleEdit->appendPlainText(ccOut);
            if (!ccErr.isEmpty()) m_consoleEdit->appendPlainText(ccErr);
            if (proc.exitStatus()!=QProcess::NormalExit || proc.exitCode() != 0) {
                m_consoleEdit->appendPlainText(tr("       WASM compilation FAILED."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
        }

        const QString imageFile = buildDir + "/" + outputName + ".xcode.bin";
        {
            QFile wasmIn(wasmFile);
            if (!wasmIn.open(QFile::ReadOnly)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot read WASM output."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            const QByteArray wasmBytes = wasmIn.readAll();
            if(wasmBytes.left(8)!=QByteArray::fromHex("0061736d01000000")) {
                m_consoleEdit->appendPlainText(tr("Error: compiler did not produce valid WASM bytecode")); return;
            }

            QFile imageOut(imageFile);
            if (!imageOut.open(QFile::WriteOnly | QFile::Truncate)) {
                m_consoleEdit->appendPlainText(tr("       Error: cannot write XCODE download image."));
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            QDataStream ds(&imageOut);
            ds.setByteOrder(QDataStream::LittleEndian);
            ds << quint32(0x57415300u); // XCODE_WASM_MAGIC, "WAS\0"
            ds << quint32(wasmBytes.size());
            imageOut.write(wasmBytes);
        }

        qint64 wasmSize = QFileInfo(wasmFile).size();
        qint64 imageSize = QFileInfo(imageFile).size();
        const QJsonObject memMap = driver["memory_map"].toObject();
        const qint64 maxImageSize = compObj["max_image_bytes"].toInteger(qint64(memMap["user_flash_size_kb"].toInt(0))*1024);
        if (maxImageSize > 0 && imageSize > maxImageSize) {
            m_consoleEdit->appendPlainText(
                tr("       Error: XCODE image too large: %1 bytes / %2 max")
                    .arg(imageSize).arg(maxImageSize));
            statusBar()->showMessage(tr("Build failed: output too large."), 4000);
            return;
        }

        if (!publish(imageFile)) return;
        m_consoleEdit->appendPlainText("─────────────────────────────────────────");
        m_consoleEdit->appendPlainText(
            tr("[ Build ] SUCCESS  -->  %1  (%2 bytes, wasm %3 bytes)")
            .arg(m_lastBuildOutput).arg(imageSize).arg(wasmSize));
        statusBar()->showMessage(
            tr("Build complete -- %1 (%2 bytes)")
            .arg(QFileInfo(imageFile).fileName()).arg(imageSize), 5000);
        return;
    }

    // ─────────────────────────────────────────────────────────────────
    // ══ NCC 模式：原生编译（arm-gcc / gcc）══
    // ─────────────────────────────────────────────────────────────────

    // Step 4/5: 读取 wrapper 模板，写入构建目录
    m_consoleEdit->appendPlainText(tr("[ 4/5 ] Generating wrapper from driver template ..."));
    m_consoleEdit->appendPlainText(tr("       Driver: %1  [NCC]").arg(driver["name"].toString()));

    const QString templatePath = driverDir + "/" + compObj["template"].toString();
    QString wrapperContent;
    {
        QFile tmpl(templatePath);
        if (!tmpl.open(QFile::ReadOnly | QFile::Text)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot read template: ") + templatePath);
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        wrapperContent = QString::fromUtf8(tmpl.readAll());
        wrapperContent.replace("TIZI_GENERATED_SCAN_MS",QString::number(scanNs/1000000));
    }

    if (compObj["runtime_module"].toBool() || m_project->driver == "lpc824") {
        QFile locations(outDir + "/LOCATED_VARIABLES.h");
        if (!locations.open(QFile::ReadOnly)) { m_consoleEdit->appendPlainText(tr("Cannot read located variables")); return; }
        try {
            const auto io = xcodeIoSource(QString::fromUtf8(locations.readAll()), compObj["di_count"].toInt(4), compObj["do_count"].toInt(4), false);
            const auto ioPath = buildDir + "/plc_io.c";
            QFile file(ioPath);
            if (!file.open(QFile::WriteOnly|QFile::Truncate) || file.write(io.toUtf8())<0) throw QString("Cannot write runtime I/O bindings");
            iecSources << ioPath;
        } catch (const QString& e) { m_consoleEdit->appendPlainText(e); return; }
    }
    const QString wrapperFile  = buildDir + "/" + outputName + "_main.c";
    {
        QFile f(wrapperFile);
        if (!f.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
            m_consoleEdit->appendPlainText(tr("       Error: cannot write wrapper file."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        f.write(wrapperContent.toUtf8());
    }
    m_consoleEdit->appendPlainText(tr("       OK"));

    // Step 5/5: 编译
    const QString cc      = compObj["cc"].toString("gcc");
    const QString elfFile = buildDir + "/" + outputName + outputSuffix;
    m_consoleEdit->appendPlainText(
        tr("[ 5/5 ] Compiling for \"%1\" (%2) ...").arg(target, cc));
    {
        QProcess proc;
        QStringList args;

        // driver 定义的 cflags
        for (const QJsonValue& v : compObj["cflags"].toArray())
            args << v.toString();

        // driver 定义的 include_dirs（相对于 driverDir）
        for (const QJsonValue& v : compObj["include_dirs"].toArray())
            args << "-I" << (driverDir + "/" + v.toString());

        // matiec lib/C 头文件 + iec2c 生成的头文件
        args << "-I" << QString(SIM_RUNTIME_DIR) + "/../../../runtime/include" << "-I" << QString(SIM_RUNTIME_DIR) << "-I" << matiecDir + "/lib/C"
             << "-I" << outDir
             << "-include" << "time.h";

        // linker script（可选，Embedded 专用）
        const QString ldRel = compObj["linker_script"].toString();
        if (!ldRel.isEmpty())
            args << "-Wl,-T," + driverDir + "/" + ldRel;

        // 源文件：wrapper + matiec 生成的 C 文件
        args << wrapperFile << iecSources;

        // 输出
        args << "-o" << elfFile;

        // driver 定义的 ldflags
        for (const QJsonValue& v : compObj["ldflags"].toArray())
            args << v.toString();

        // 项目级别自定义标志（可覆盖 driver 默认值）
        if (!m_project->cflags.isEmpty())
            args << m_project->cflags.split(' ', Qt::SkipEmptyParts);
        if (!m_project->ldflags.isEmpty())
            args << m_project->ldflags.split(' ', Qt::SkipEmptyParts);

        proc.start(cc, args);
        if (!proc.waitForFinished(60000)) {
            m_consoleEdit->appendPlainText(tr("       Error: compiler timed out."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
        const QString ccOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        const QString ccErr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!ccOut.isEmpty()) m_consoleEdit->appendPlainText(ccOut);
        if (!ccErr.isEmpty()) m_consoleEdit->appendPlainText(ccErr);
        if (proc.exitCode() != 0) {
            m_consoleEdit->appendPlainText(tr("       Compilation FAILED."));
            statusBar()->showMessage(tr("Build failed."), 4000);
            return;
        }
    }

    // post_build（可选，如 Embedded 的 objcopy .elf -> .bin）
    // 在新的嵌套 compiler 结构中，post_build 在 compiler.ncc 内；
    // 旧扁平结构中在顶层 driver。两处都检查，优先 compObj。
    QString finalOutput = elfFile;
    if (!postBuild.isEmpty()) {
        const QString objcopy = postBuild["objcopy"].toString();
        const QString format = postBuild["format"].toString("binary");
        const QString binFile   = buildDir + "/" + outputName + binSuffix;

        m_consoleEdit->appendPlainText(
            tr("       Post-build: %1 -O %2 ...").arg(objcopy, format));
        {
            QProcess proc;
            proc.start(objcopy, {"-O", format, elfFile, binFile});
            if (!proc.waitForFinished(15000)) {
                m_consoleEdit->appendPlainText(tr("       Error: ") + objcopy + " timed out.");
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
            if (proc.exitCode() != 0) {
                const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
                m_consoleEdit->appendPlainText("       " + objcopy + " FAILED: " + err);
                statusBar()->showMessage(tr("Build failed."), 4000);
                return;
            }
        }
        finalOutput = binFile;

        // 显示 .bin 大小与容量限制
        qint64 sz    = QFileInfo(binFile).size();
        qint64 maxSz = postBuild["max_size_bytes"].toInteger(0);
        if (maxSz > 0 && sz > maxSz) {
            m_consoleEdit->appendPlainText(
                tr("       Error: output too large: %1 bytes / %2 max")
                    .arg(sz).arg(maxSz));
            statusBar()->showMessage(tr("Build failed: output too large."), 4000);
            return;
        }
        QString sizeStr = maxSz > 0
            ? QString("%1 bytes / %2 max").arg(sz).arg(maxSz)
            : QString("%1 bytes").arg(sz);
        m_consoleEdit->appendPlainText(
            QString("       %1%2  (%3)").arg(outputName, binSuffix, sizeStr));
    }

    m_consoleEdit->appendPlainText("─────────────────────────────────────────");
    if (!publish(finalOutput)) return;
    m_consoleEdit->appendPlainText(
        tr("[ Build ] SUCCESS  -->  %1").arg(m_lastBuildOutput));
    statusBar()->showMessage(
        tr("Build complete -- %1").arg(QFileInfo(finalOutput).fileName()), 5000);
}

// ============================================================
// 下载：打开 DownloadDialog
// ============================================================
QByteArray MainWindow::currentUcodeImage() const
{
    if (!m_project || m_project->mode != "UCODE" || m_project->isDirty() ||
        m_lastBuildIdentity.isEmpty() || m_lastBuildIdentity != DebugSymbols::fingerprint(m_project))
        return {};
    QFile file(m_lastBuildOutput);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto image = file.readAll();
    return QCryptographicHash::hash(image, QCryptographicHash::Sha256).toHex()
           == m_lastUcodeMap["sha256"].toString().toLatin1() ? image : QByteArray();
}
