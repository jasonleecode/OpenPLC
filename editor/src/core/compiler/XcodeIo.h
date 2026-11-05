#pragma once
#include <QString>
#include <QStringList>
#include <QRegularExpression>
#include <QSet>

// Generate located BOOL storage and scan-boundary host I/O bindings.
// Reject unsupported addresses instead of creating disconnected variables.
inline QString xcodeIoSource(const QString& locations, int inputs, int outputs, bool wasm = true) {
    QString result = "#include \"iec_std_lib.h\"\n"
        "__attribute__((import_module(\"tizi\"), import_name(\"get_di\"))) extern int tizi_get_di(int);\n"
        "__attribute__((import_module(\"tizi\"), import_name(\"set_do\"))) extern void tizi_set_do(int,int);\n";
    if (!wasm) result.replace(QRegularExpression("__attribute__\\(\\(import_module.*?\\)\\) "), "");
    QStringList read, write;
    QSet<QString> addresses;
    const QRegularExpression decl(R"(^__LOCATED_VAR\(\s*BOOL\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*,\s*([IQ])\s*,\s*X\s*,\s*0\s*,\s*(\d+)\s*\)\s*$)");
    for (const auto& raw : locations.split('\n')) {
        auto line=raw.trimmed(); if(line.isEmpty() || line.startsWith("//")) continue;
        const auto m=decl.match(line);
        if(!m.hasMatch()) throw QString("Runtime I/O supports only BOOL AT %%IX0.n / %%QX0.n: %1").arg(line);
        bool ok=false; const int index=m.captured(3).toInt(&ok);
        const bool input=m.captured(2)=="I";
        if(!ok || index<0 || index >= (input ? inputs : outputs)) throw QString("Runtime I/O index out of target range: %1").arg(line);
        const auto address=m.captured(2)+QString::number(index);
        if(addresses.contains(address)) throw QString("Duplicate Runtime I/O address: %1").arg(line);
        addresses.insert(address);
        const auto name=m.captured(1);
        result+=QString("static BOOL storage%1; BOOL *%1 = &storage%1;\n").arg(name);
        if(input) read<<QString("storage%1 = tizi_get_di(%2) != 0;").arg(name).arg(index);
        else write<<QString("tizi_set_do(%1, storage%2);").arg(index).arg(name);
    }
    result+="void plc_read_inputs(void) {\n"+read.join('\n')+"\n}\n";
    result+="void plc_write_outputs(void) {\n"+write.join('\n')+"\n}\n";
    return result;
}
