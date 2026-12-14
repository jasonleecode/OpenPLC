#pragma once
#include "../models/IecType.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <limits>

// Type information required for materializing graph results. Unknown types are
// diagnosed, never replaced with BOOL or a destination's potentially narrower type.
namespace GraphCompiler {
struct Signature {
    QMap<QString, QString> inputs, outputs;
    QSet<QString> inOut;
    void addInOut(const QString& name, const QString& type) {
        inOut.insert(name.toUpper());
        inputs[name.toUpper()] = outputs[name.toUpper()] = type;
    }
    QStringList inputOrder;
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
                        if (p.tagName() == "input") {
                            s.inputOrder << p.attribute("name").toUpper();
                            s.inputs[s.inputOrder.last()] = p.attribute("type").toUpper();
                        }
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
    QMap<QString, QString> variables, temporaries, underlyingTypes;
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
    QString expressionType(const QString& expression) const;
};
inline Context contextFor(const QDomElement& pou) {
    Context ctx;
    const auto root = pou.ownerDocument().documentElement();
    const bool native = IecType::tag(root) == "TiZiProject";
    const auto namedTypes = root.elementsByTagName("dataType");
    for (int i = 0; i < namedTypes.size(); ++i) {
        const auto def = namedTypes.at(i).toElement();
        const auto name = def.attribute("name").toUpper();
        const auto base = IecType::child(def, "baseType");
        const auto record = IecType::child(base, "struct");
        if (record.isNull()) ctx.underlyingTypes[name] = IecType::fromXml(base);
        else {
            auto& fields = ctx.signatures[name].outputs;
            for (auto v = record.firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable"))
                fields[v.attribute("name").toUpper()] = IecType::fromXml(IecType::child(v, "type"));
        }
        ctx.reserved.insert(name);
    }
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
                if (scope == "INOUT") s.addInOut(v.attribute("name"), type);
                if (scope == "INPUT") s.inputs[v.attribute("name").toUpper()] = type;
                if (scope == "OUTPUT") s.outputs[v.attribute("name").toUpper()] = type;
                if (p == pou) ctx.variables[v.attribute("name").toUpper()] = type;
            }
        } else {
            for (auto g = iface.firstChildElement(); !g.isNull(); g = g.nextSiblingElement())
                for (auto v = g.firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable")) {
                    const auto type = IecType::fromXml(IecType::child(v, "type"));
                    if (IecType::tag(g) == "inOutVars") s.addInOut(v.attribute("name"), type);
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
// Only BOOL branches have an implicit OR. Unknown and generic ports
// are checked again when the compiler resolves their concrete types.
inline bool acceptsParallel(const QString& type) {
    return type.isEmpty() || type == "BOOL" || type == "HMI_BOOL" ||
           type == "ANY" || type == "ANY_BIT" || type == "ANY_ELEMENTARY";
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

// An untyped IEC integer can exceed LINT. Choose a probe type without
// constraining the literal used by the downstream ST expression.
inline QString integerProbeType(QString value) {
    value = value.trimmed().remove('_');
    while (value.startsWith('(') && value.endsWith(')'))
        value = value.mid(1, value.size()-2).trimmed();
    int radix = 10;
    const int hash = value.indexOf('#');
    if (hash >= 0) {
        radix = value.left(hash).toInt();
        if (radix != 2 && radix != 8 && radix != 16) return {};
        value = value.mid(hash + 1);
    }
    bool ok = false;
    const auto magnitude = value.toULongLong(&ok, radix);
    if (ok) return magnitude > quint64(std::numeric_limits<qint64>::max()) ? "ULINT" : "LINT";
    value.toLongLong(&ok, radix);
    // Without a known width do not introduce a narrowing debug assignment.
    return ok ? "LINT" : QString();
}

// Infer the type of an ST value without evaluating it. A partial parse must
// never select a temporary type from just the first operand.
class ExpressionTypes {
    const Context& context;
    QStringList tokens;
    int at = 0;
    QString peek(int n = 0) const { return tokens.value(at + n); }
    bool take(const QString& token) {
        if (peek() != token) return false;
        ++at;
        return true;
    }
    static int precedence(const QString& op) {
        if (op == "OR") return 1;
        if (op == "XOR") return 2;
        if (op == "AND" || op == "&") return 3;
        if (op == "=" || op == "<>") return 4;
        if (op == ">" || op == "<" || op == ">=" || op == "<=") return 5;
        if (op == "+" || op == "-") return 6;
        if (op == "*" || op == "/" || op == "MOD") return 7;
        if (op == "**") return 8;
        return 0;
    }
    static QString common(QStringList types) {
        if (types.isEmpty() || types.contains(QString())) return {};
        types.removeDuplicates();
        if (types.size() == 1) return types.first();
        try { return unifiedType(types); }
        catch (const QString&) { return {}; }
    }
    QString call(const QString& name, int depth) {
        const auto def = context.signature(name);
        if (!def.function) return {};
        QStringList types;
        int index = 0;
        if (!take(")")) {
            do {
                auto port = def.inputOrder.value(index++);
                if (peek(1) == ":=") { port = peek(); at += 2; }
                const auto type = expression(1, depth + 1);
                if (type.isEmpty()) return {};
                const auto param = def.inputs.value(port);
                if (param == def.result || (def.extensible && param.isEmpty()))
                    types << type;
            } while (take(","));
            if (!take(")")) return {};
        }
        return def.result.startsWith("ANY") ? common(types) : def.result;
    }
    QString primary(int depth) {
        if (take("(")) {
            const auto value = expression(1, depth + 1);
            return take(")") ? value : QString();
        }
        const auto token = peek();
        if (token.isEmpty()) return {};
        ++at;
        if (token == "NOT" || token == "-" || token == "+") return expression(9, depth + 1);
        if (token == "TRUE" || token == "FALSE") return "BOOL";
        if (token.startsWith('\'')) return "STRING";
        if (token.startsWith('"')) return "WSTRING";
        if (token.front().isDigit()) return token.contains('.') ? "#REAL" : "#INTEGER";
        if (token.contains('#')) {
            auto type = token.section('#', 0, 0);
            if (type == "T") type = "TIME";
            if (type == "D") type = "DATE";
            return IecType::builtins().contains(type) ? type : QString();
        }
        if (take("(")) return call(token, depth);
        auto type = context.variables.value(token);
        while (!type.isEmpty()) {
            if (take("[")) {
                do {
                    if (expression(1, depth + 1).isEmpty()) return {};
                } while (take(","));
                if (!take("]")) return {};
                static const QRegularExpression element(R"(^ARRAY\s*\[[^\]]+\]\s+OF\s+(.+)$)",
                    QRegularExpression::CaseInsensitiveOption);
                type = element.match(context.underlyingTypes.value(type.toUpper(), type)).captured(1);
            } else if (take(".")) {
                const auto fb = context.signature(type);
                type = fb.outputs.value(peek(), fb.inputs.value(peek()));
                ++at;
            } else break;
        }
        return type;
    }
    QString expression(int minLevel, int depth) {
        if (depth > 96) return {};
        auto left = primary(depth);
        while (!left.isEmpty() && precedence(peek()) >= minLevel) {
            const auto op = peek();
            ++at;
            const int level = precedence(op);
            const auto right = expression(level + 1, depth + 1);
            if (right.isEmpty()) return {};
            if (level == 4 || level == 5) left = "BOOL";
            else if (op == "**" || (left == "TIME" && (op == "*" || op == "/"))) continue;
            else if (op == "-" && left == right && (left == "DATE" || left == "DT" ||
                     left == "DATE_AND_TIME" || left == "TOD" || left == "TIME_OF_DAY")) left = "TIME";
            else left = common({left, right});
        }
        return left;
    }
public:
    explicit ExpressionTypes(const Context& ctx) : context(ctx) {}
    QString parse(const QString& text) {
        static const QRegularExpression token(
            R"st(\s*(\(\*[\s\S]*?\*\)|(?:DATE_AND_TIME|DT)#\d+-\d+-\d+-[\d:.]+|(?:DATE|D)#\d+-\d+-\d+|(?:TIME_OF_DAY|TOD)#[\d:.]+|(?:TIME|T)#-?[\d._A-Z]+|(?:[A-Z_][A-Z_0-9]*#[+-]?)?(?:'(?:(?:\$.)|[^'$])*'|"(?:(?:\$.)|[^"$])*"|(?:2|8|16)#[A-F0-9_]+|\d[\d_]*\.[\d_]+(?:E[+-]?[\d_]+)?|\d[\d_]*|[A-Z_][A-Z_0-9]*)|:=|<>|<=|>=|\*\*|[()\[\],.+*/<>=&-]))st");
        const auto source = text.trimmed().toUpper();
        qsizetype offset = 0;
        while (offset < source.size()) {
            const auto match = token.match(source, offset, QRegularExpression::NormalMatch,
                                           QRegularExpression::AnchorAtOffsetMatchOption);
            if (!match.hasMatch()) return {};
            const auto part = match.captured(1);
            if (!part.startsWith("(*")) tokens << part;
            offset = match.capturedEnd();
        }
        const auto type = expression(1, 0);
        return at == tokens.size() ? type : QString();
    }
};

inline QString Context::expressionType(const QString& expression) const {
    return ExpressionTypes(*this).parse(expression);
}
} // namespace GraphCompiler
