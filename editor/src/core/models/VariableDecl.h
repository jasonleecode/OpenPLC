#pragma once
#include <QString>
#include <QDomElement>
#include <QUuid>

// 单个变量声明（对应变量表中的一行）
struct VariableDecl {
    QString name;       // 变量名，如 "Reset"
    QString varClass;   // 类型：Input / Output / InOut / Local / External
    QString type;       // 数据类型：BOOL / INT / REAL / DINT / WORD …
    QString initValue;  // 初始值（可空）
    QString comment;    // 注释（可空）
    // Preserve PLCopen details not exposed by the variable table (arrays,
    // addresses, qualifiers, vendor extensions), including after a rename.
    QDomElement sourceElement;
    QDomElement sourceGroup;
    QString address;    // Optional IEC location, e.g. %IX0.0 or %MW2.
    QString qualifier;  // Empty / CONSTANT / RETAIN / NON_RETAIN.
    QUuid creationId; // Session-only identity for undoing an automatically declared FB.
};
