#pragma once
#include "../models/IecType.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>

// Type information required for materializing graph results. Unknown types are
// diagnosed, never replaced with BOOL or a destination's potentially narrower type.
namespace GraphCompiler {
struct Signature {
    QMap<QString, QString> inputs, outputs;
    QString result;
    bool function = false, extensible = false;
};
inline QMap<QString, Signature> standardSignatures() {
    static const auto catalog = [] {
        QMap<QString, Signature> values;
        QStringList paths{":/conf/library.xml", QCoreApplication::applicationDirPath() + "/conf/library.xml",
            QCoreApplication::applicationDirPath() + "/../Resources/conf/library.xml"};
#ifdef LIBRARY_XML_PATH
        paths << QString(LIBRARY_XML_PATH);
#endif
        // Standalone stgen_cli builds compile this source by absolute path.
        paths << QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath("../../conf/library.xml");
        for (const auto& path : paths) {
            QFile file(path); if (!file.open(QIODevice::ReadOnly)) continue;
            QDomDocument doc; if (!doc.setContent(&file)) continue;
            for (const auto& kind : {QString("function"), QString("functionBlock")}) {
                const auto definitions = doc.elementsByTagName(kind);
                for (int i = 0; i < definitions.size(); ++i) {
                    auto e = definitions.at(i).toElement(); Signature s;
                    s.function = kind == "function"; s.extensible = e.attribute("extensible") == "yes";
                    for (auto p = e.firstChildElement(); !p.isNull(); p = p.nextSiblingElement()) {
                        if (p.tagName() == "input") s.inputs[p.attribute("name").toUpper()] = p.attribute("type").toUpper();
                        if (p.tagName() == "output") s.outputs[p.attribute("name").toUpper()] = p.attribute("type").toUpper();
                    }
                    s.result = s.outputs.value("OUT");
                    values[e.attribute("name").toUpper()] = s;
                }
            }
            break;
        }
        return values;
    }();
    return catalog;
}
struct Context {
    QMap<QString, QString> variables, temporaries;
    QMap<QString, Signature> signatures = standardSignatures();
    QSet<QString> reserved;

    Signature signature(const QString& name) const {
        const auto key = name.toUpper();
        if (signatures.contains(key)) return signatures.value(key);
        // Library conversion families use *_TO_INT etc., while blocks use INT_TO_INT.
        const auto pos = key.indexOf("_TO_");
        if (pos > 0 && IecType::builtins().contains(key.mid(pos + 4))) {
            auto s = signatures.value("*" + key.mid(pos));
            if (!s.inputs.isEmpty()) { s.result = key.mid(pos + 4); s.outputs["OUT"] = s.result; return s; }
        }
        return {};
    }
    QString allocate(const QString& hint, const QString& type, bool declare = true) {
        QString name = hint; int suffix = 0;
        while (reserved.contains(name.toUpper())) name = hint + "_" + QString::number(++suffix);
        reserved.insert(name.toUpper());
        if (declare) temporaries[name] = type;
        return name;
    }
    QString expressionType(const QString& expression) const {
        auto e = expression.trimmed().toUpper();
        if (variables.contains(e)) return variables.value(e);
        if (e == "TRUE" || e == "FALSE") return "BOOL";
        const int hash = e.indexOf('#');
        if (hash > 0) {
            auto type = e.left(hash);
            if (type == "T") type = "TIME";
            if (type == "D") type = "DATE";
            if (IecType::builtins().contains(type)) return type;
        }
        static const QRegularExpression integer("^[+-]?(?:[0-9][0-9_]*|(?:2|8|16)#[0-9A-F_]+)$");
        static const QRegularExpression real("^[+-]?[0-9][0-9_]*\\.[0-9_]+(?:E[+-]?[0-9]+)?$");
        if (integer.match(e).hasMatch()) return "#INTEGER";
        if (real.match(e).hasMatch()) return "#REAL";
        if (e.startsWith('\'') && e.endsWith('\'')) return "STRING";
        const int bracket = e.indexOf('[');
        if (bracket > 0) {
            auto type = variables.value(e.left(bracket));
            const int of = type.indexOf("] OF ");
            if (of >= 0) return type.mid(of + 5);
        }
        const int dot = e.indexOf('.');
        if (dot > 0) return signature(variables.value(e.left(dot))).outputs.value(e.mid(dot + 1));
        if (e.startsWith("NOT ")) return expressionType(e.mid(4));
        return {};
    }
};
inline Context contextFor(const QDomElement& pou) {
    Context ctx;
    const auto root = pou.ownerDocument().documentElement();
    const bool native = IecType::tag(root) == "TiZiProject";
    const auto definitions = root.elementsByTagName("pou");
    for (int i = 0; i < definitions.size(); ++i) {
        const auto p = definitions.at(i).toElement(); Signature s;
        s.function = p.attribute(native ? "type" : "pouType").compare("function", Qt::CaseInsensitive) == 0;
        const auto iface = IecType::child(p, "interface");
        if (s.function) s.result = native ? p.attribute("returnType", "BOOL") : IecType::fromXml(IecType::child(iface, "returnType"));
        if (s.function) s.outputs["OUT"] = s.result;
        if (native) {
            const auto vars = IecType::child(p, "variables");
            for (auto v = vars.firstChildElement("var"); !v.isNull(); v = v.nextSiblingElement("var")) {
                const auto scope = v.attribute("class").toUpper(), type = v.attribute("type", "BOOL").toUpper();
                if (scope == "INPUT") s.inputs[v.attribute("name").toUpper()] = type;
                if (scope == "OUTPUT") s.outputs[v.attribute("name").toUpper()] = type;
                if (p == pou) ctx.variables[v.attribute("name").toUpper()] = type;
            }
        } else {
            for (auto g = iface.firstChildElement(); !g.isNull(); g = g.nextSiblingElement())
                for (auto v = g.firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable")) {
                    const auto type = IecType::fromXml(IecType::child(v, "type"));
                    if (IecType::tag(g) == "inputVars") s.inputs[v.attribute("name").toUpper()] = type;
                    if (IecType::tag(g) == "outputVars") s.outputs[v.attribute("name").toUpper()] = type;
                    if (p == pou) ctx.variables[v.attribute("name").toUpper()] = type;
                }
        }
        ctx.signatures[p.attribute("name").toUpper()] = s;
    }
    if (!native) {
        const auto groups = root.elementsByTagName("globalVars");
        for (int i = 0; i < groups.size(); ++i)
            for (auto v = groups.at(i).firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable")) {
                const auto name = v.attribute("name").toUpper(), type = IecType::fromXml(IecType::child(v, "type"));
                if (!ctx.variables.contains(name)) ctx.variables[name] = type;
            }
    }
    for (const auto& name : ctx.variables.keys()) ctx.reserved.insert(name.toUpper());
    ctx.reserved.insert(pou.attribute("name").toUpper());
    return ctx;
}
inline QString unifiedType(QStringList types) {
    types.removeAll({}); types.removeDuplicates();
    const bool integers = types.removeAll("#INTEGER") > 0;
    const bool reals = types.removeAll("#REAL") > 0;
    if (types.isEmpty()) return reals ? "LREAL" : integers ? "DINT" : QString();
    if (types.size() != 1) throw QString("Ambiguous graph result types (%1); use explicit conversions").arg(types.join(", "));
    if (reals && types.first() != "REAL" && types.first() != "LREAL")
        throw QString("Real literal combined with %1; use an explicit conversion").arg(types.first());
    return types.first();
}
} // namespace GraphCompiler
