#pragma once
#include <QDir>
#include <QCryptographicHash>
#include "StGenerator.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include "../models/ProjectModel.h"

namespace DebugSymbols {
inline QByteArray fingerprint(const ProjectModel* project)
{
    if (!project || project->filePath.isEmpty()) return {};
    QFile f(project->filePath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const auto source = f.readAll();
    const auto settings =
        ("\nDebugABI2-Runtime2\n" + project->targetType + "\n" + project->mode + "\n" + project->driver + "\n" +
         project->cflags + "\n" + project->ldflags).toUtf8();
    const auto key = QCryptographicHash::hash(source + settings, QCryptographicHash::Sha256);
    static QByteArray previousKey, previousHash;
    if (key == previousKey) return previousHash;
    const bool ucode = project->mode == "UCODE";
    const auto st = StGenerator::fromXml(QString::fromUtf8(source), !ucode, ucode);
    if (st.isEmpty()) return {};
    previousKey = key;
    previousHash = QCryptographicHash::hash(st.toUtf8() + settings, QCryptographicHash::Sha256);
    return previousHash;
}

inline QByteArray read(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) throw QString("Cannot read ") + path;
    return f.readAll();
}
inline void write(const QString& path, const QByteArray& data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(data) != data.size()) throw QString(
                  "Cannot write ") + path;
}
inline void cleanGenerated(const QString& dir)
{
    // This directory contains compiler output only. Remove obsolete resources on rebuild.
    for (const auto& f:QDir(dir).entryInfoList(QDir::Files)) if (!QFile::remove(f.absoluteFilePath())) throw QString(
                      "Cannot replace generated file ") + f.absoluteFilePath();
}
// Compile the POU definitions once, including projects with several resources.
inline QStringList prepareSources(const QString& dir)
{
    QStringList sources;
    QString configHeader;
    QSet<QString> globalPrototypes;
    for (const auto& f:QDir(dir).entryInfoList({"*.c"}, QDir::Files)) {
        if (f.fileName() == "POUS.c" || f.fileName().startsWith("tizi_")) continue;
        auto data = read(f.absoluteFilePath());
        if (data.contains("void config_init__(")) configHeader = f.completeBaseName() + ".h";
        const QString source = QString::fromUtf8(data);
        auto globals = QRegularExpression("__DECLARE_GLOBAL(?:_LOCATED)?\\(([^,]+),([^,]+),([^\\)]+)\\)").globalMatch(
            source);
        while (globals.hasNext()) {
            const auto m = globals.next();
            globalPrototypes.insert("__DECLARE_GLOBAL_PROTOTYPE(" + m.captured(1) + "," + m.captured(3) + ")");
        }
        data =
            QString::fromUtf8(data).replace(QRegularExpression("^BOOL ([A-Z_][A-Z_0-9]*);$",
                                                               QRegularExpression::MultilineOption),
                                            "static BOOL \\1;").toUtf8();
        data.replace("#include \"POUS.c\"", "");
        write(f.absoluteFilePath(), data);
        sources << f.absoluteFilePath();
    }
    if (configHeader.isEmpty()) throw QString("Missing generated configuration");
    if (configHeader != "config.h") write(dir + "/config.h", ("#include \"" + configHeader + "\"\n").toUtf8());
    write(dir + "/tizi_pous.c",
          ("#include \"POUS.h\"\n" + QStringList(globalPrototypes.values()).join(
               '\n') + "\n#include \"POUS.c\"\n").toUtf8());
    sources << dir + "/tizi_pous.c";
    return sources;
}
inline QJsonObject generate(const QString& dir, const QString& destination, const ProjectModel* project,
                            const QByteArray& buildId = {})
{
    const QStringList types =
    {"BOOL", "INT", "DINT", "REAL", "LREAL", "SINT", "USINT", "UINT", "UDINT", "LINT", "ULINT", "BYTE", "WORD",
     "DWORD", "LWORD", "TIME", "DATE", "TOD", "DT", "STRING"};
    QList<QStringList> programs, rows;
    bool inPrograms = false, inVars = false;
    for (const auto& line:QString::fromUtf8(read(dir + "/VARIABLES.csv")).split('\n')) {
        if (line.startsWith("//")) {
            inPrograms = line.contains("Programs");
            inVars = line.contains("Variables");
            continue;
        }
        const auto cols = line.split(';');
        if (inPrograms && cols.size() >= 3) programs << cols;
        if (inVars && cols.size() >= 5) rows << cols;
    }
    QSet<QString> declarations;
    QStringList entries, bindings, deviceCases;
    QJsonArray vars, instances;
    auto display = [&](QString path){
                       if (programs.size() == 1 &&
                           (path == programs[0][1] || path.startsWith(programs[0][1] + "."))) path.replace(0,
                                                                                                           programs[0][1].size(),
                                                                                                           "main");
                       return path;
                   };
    auto expression = [&](const QString& path) {
                          for (const auto& p:programs) if (path == p[1] || path.startsWith(p[1] + ".")) {
                                  const auto parts = p[1].split('.');
                                  QString root = parts[1] + "__" + parts[2];
                                  declarations.insert("extern " + p[2] + " " + root + ";");
                                  return root + path.mid(p[1].size());
                              }
                          const auto parts = path.split('.');
                          if (parts.size() == 2) return parts[0] + "__" + parts[1];
                          return parts[1] + "__" + parts.mid(2).join('.');
                      };
    for (const auto& r:rows) {
        const QString kind = r[1], path = r[2], cpath = r[3], type = r[4], name = display(path);
        if (kind == "FB") {
            instances.append(QJsonObject{{"path", name}, {"pou", type}});
            continue;
        }
        if (!types.contains(type)) throw QString("Unsupported debug type %1 at %2").arg(type, path);
        if (path.endsWith(".EN") || path.endsWith(".ENO")) continue;
        const bool pointer = kind == "EXT" || kind == "IN" || kind == "OUT" || kind == "MEM";
        const QString expr = expression(cpath);
        bool inProgram = false;
        for (const auto& p:programs) if (cpath.startsWith(p[1] + ".")) inProgram = true;
        if (!inProgram) declarations.insert("extern __IEC_" + type + (pointer ? "_p " : "_t ") + expr + ";");
        int io = 0;
        // Address metadata is used only for the simulated physical input bridge.
        for (const auto& parent:rows) if (parent[1] == "FB" && path.section('.', 0, -2) == parent[2])
                for (const auto* pou:project->pous) if (pou->name.compare(parent[4], Qt::CaseInsensitive) == 0)
                        for (const auto& v:
                             pou->variables) if (v.name.compare(path.section('.', -1), Qt::CaseInsensitive) == 0) {
                                const auto m = QRegularExpression("^%([IQ])X0\\.(\\d+)$",
                                                                  QRegularExpression::CaseInsensitiveOption).match(
                                    v.address);
                                if (m.hasMatch()) io =
                                        (m.captured(1).toUpper() == "I" ? 1 : 101) + m.captured(2).toInt();
                            }
        const int i = entries.size();
        entries << QString("{\"%1\",SIM_VAR_%2,NULL,0,0,0,%3,NULL,NULL}").arg(name, type).arg(io);
        bindings << QString(
            "sim_vars[%1].value=%2%3.value; sim_vars[%1].flags=&%3.flags; sim_vars[%1].forced_value=&%3.%4;").arg(i)
            .arg(pointer ? "" : "&", expr, pointer ? "fvalue" : "value");
        deviceCases << QString(
            "case %1: *out=(TiziDebugSymbol){\"%2\",%3%4.value,&%4.%5,&%4.flags,sizeof(%6%4.value),%7};return 1;")
            .arg(i).arg(name, pointer ? "" : "&", expr, pointer ? "fvalue" : "value", pointer ? "*" : "").arg(types.indexOf(
                                                                                                                  type));
        vars.append(QJsonObject{{"name", name}, {"iecPath", path}, {"type", type}, {"io", io}});
    }
    QStringList decls = declarations.values();
    decls.sort();
    QString code = "#include \"sim_api.h\"\n#include \"POUS.h\"\n" + decls.join('\n') + "\n";
    code += "SimVar sim_vars[] = {" + (entries.isEmpty() ? QString("{0}") : entries.join(",\n")) + "};\n";
    code += QString("const size_t sim_var_count=%1;\nvoid sim_bind_vars(void) {\n").arg(entries.size()) + bindings.join(
        '\n') + "\n}\n";
    if (!buildId.isEmpty()) {
        QStringList bytes;
        for (unsigned char b:buildId) bytes << QString::number(b);
        code = "#include \"POUS.h\"\n" + decls.join('\n') + "\n";
        code += QString("#define TIZI_DEBUG_COUNT %1\nstatic const unsigned char tizi_build_id[32]={%2};\n").arg(
            entries.size()).arg(bytes.join(','));
        code +=
            "#include \"device_debug.h\"\nstatic int tizi_debug_symbol(uint16_t index,TiziDebugSymbol* out){switch(index){\n"
            + deviceCases.join('\n') + "\ndefault:return 0;}}\n";
        code +=
            "int tizi_debug(uint8_t op,uint16_t index,uint8_t* b,uint16_t* len){return tizi_debug_dispatch(op,index,b,len); }\n";
        code +=
            "static uint8_t wasm_debug_buffer[264];\nunsigned int plc_debug_buffer(void){return (unsigned int)(uintptr_t)wasm_debug_buffer;}\nint plc_debug_request(unsigned int op,unsigned int index,unsigned int size){uint16_t n=size;if(size>264 || !tizi_debug(op,index,wasm_debug_buffer,&n))return -1;return n;}\n";
    }
    write(destination, code.toUtf8());
    QJsonObject manifest{{"buildId", QString::fromLatin1(buildId.toHex())}, {"variables", vars},
        {"instances", instances}};
    write(destination + ".json", QJsonDocument(manifest).toJson());
    return manifest;
}
}
