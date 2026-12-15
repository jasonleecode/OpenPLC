#include "StGenerator.h"
#include "GraphTypes.h"
#include "../models/SfcGraph.h"
#include "../models/IecType.h"
#include <QDomDocument>
#include <QFile>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <functional>
#include <set>

// ═══════════════════════════════════════════════════════════════════════════
// 模块内部实现（匿名命名空间）
// ═══════════════════════════════════════════════════════════════════════════
namespace {

static QString g_lastError;
static bool g_debug=false;
static bool g_graphLocations=false;

// ───────────────────────────────────────────────────────────────────────────
// DOM 辅助
// ───────────────────────────────────────────────────────────────────────────

// 按本地名查找第一个子元素（忽略命名空间前缀）
static QString elemName(const QDomElement& e)
{
    const QString local = e.localName();
    return local.isEmpty() ? e.tagName().section(':', -1) : local;
}

static QDomElement fc(const QDomElement& p, const QString& localName)
{
    for (QDomElement c = p.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
        if (elemName(c) == localName) return c;
    return {};
}

// 按本地名收集所有直接子元素
static QList<QDomElement> ch(const QDomElement& p, const QString& localName)
{
    QList<QDomElement> r;
    for (QDomElement c = p.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
        if (elemName(c) == localName) r << c;
    return r;
}

// 从 <ST>/<IL> 等语言元素内的 <xhtml:p> 提取 CDATA 文本
static QString cdata(const QDomElement& langEl)
{
    for (QDomElement c = langEl.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
        if (elemName(c) == "p") return c.text();
    return {};
}

// 从 <type> 元素提取 IEC 类型字符串
static QString itype(const QDomElement& typeEl)
{
    const auto type = IecType::fromXml(typeEl);
    return type == "HMI_BOOL" ? "BOOL" : type;
}

// ───────────────────────────────────────────────────────────────────────────
// 生成变量声明块
// ───────────────────────────────────────────────────────────────────────────
static QString declarationQualifier(const QString& raw, const QString& keyword)
{
    const auto value = raw.trimmed().toUpper();
    if (value.isEmpty()) return {};
    if (value != "CONSTANT" && value != "RETAIN" && value != "NON_RETAIN")
        throw QString("Unsupported or conflicting variable qualifiers: %1").arg(raw);
    if (keyword == "VAR_GLOBAL" && value == "NON_RETAIN")
        throw QString("VAR_GLOBAL NON_RETAIN is not supported by the bundled matiec compiler");
    if (keyword == "VAR_TEMP" || (keyword == "VAR_EXTERNAL" && value != "CONSTANT") ||
        (value == "CONSTANT" && keyword != "VAR" && keyword != "VAR_GLOBAL" && keyword != "VAR_EXTERNAL"))
        throw QString("%1 does not support %2").arg(keyword, value);
    return " " + value;
}

static QString locatedName(const QString& name, const QString& address, const QString& keyword)
{
    if (address.trimmed().isEmpty()) return name;
    static const QRegularExpression location("^%[IQM](?:[XBWDL])?[0-9]+(?:\\.[0-9]+)*$",
                                             QRegularExpression::CaseInsensitiveOption);
    if (!location.match(address.trimmed()).hasMatch())
        throw QString("Unsupported or invalid AT address for %1: %2 (concrete location required)").arg(name, address);
    if (keyword != "VAR" && keyword != "VAR_GLOBAL")
        throw QString("AT address is not supported in %1 (%2)").arg(keyword, name);
    return name + " AT " + address.trimmed().toUpper();
}

static void emitVarBlock(const QDomElement& varsEl,
                          const QString& keyword,
                          QStringList& out,
                          const QString& indent = "")
{
    if (varsEl.isNull()) return;
    auto vars = ch(varsEl, "variable");
    if (vars.isEmpty()) return;
    for (const auto& attr : {"constant", "retain", "nonretain", "persistent"}) {
        if (varsEl.hasAttribute(attr) && !QStringList{"true", "false", "1", "0"}.contains(varsEl.attribute(attr)))
            throw QString("Invalid %1 qualifier: %2").arg(attr, varsEl.attribute(attr));
    }
    const auto qualifier = declarationQualifier(IecType::qualifier(varsEl), keyword);
    const bool isFunction = varsEl.parentNode().parentNode().toElement().attribute("pouType") == "function";
    if (isFunction && qualifier.contains("RETAIN"))
        throw QString("FUNCTION declarations cannot retain state or use AT locations");
    bool opened = false, located = false;
    for (const QDomElement& v : vars) {
        try {
            const bool nextLocated = !v.attribute("address").trimmed().isEmpty();
            if (!opened || located != nextLocated) {
                if (opened) out << indent + "END_VAR";
                out << indent + keyword + qualifier;
                opened = true; located = nextLocated;
            }
            if (isFunction && !v.attribute("address").isEmpty())
                throw QString("FUNCTION declarations cannot use AT locations");
            const QString name = locatedName(v.attribute("name"), v.attribute("address"), keyword);
            const QString type = itype(fc(v, "type"));
            QString init;
            const auto iv = fc(v, "initialValue");
            if (!iv.isNull()) {
                const auto sv = iv.firstChildElement();
                if (elemName(sv) != "simpleValue" || !sv.nextSiblingElement().isNull())
                    throw QString("Unsupported compound initial value; only simpleValue is supported");
                init = " := " + sv.attribute("value");
            }
            out << indent + QString("  %1 : %2%3;").arg(name, type, init);
        } catch (const QString& error) {
            throw QString("Variable %1: %2").arg(v.attribute("name"), error);
        }
    }
    out << indent + "END_VAR";
}

static QString generatedVar(const QString& name, const QString& type)
{
    // Mark generated declarations explicitly. User identifiers may also begin with TIZI_.
    return QString("  %1%2 : %3;").arg(g_graphLocations ? "(* TIZI_TEMP *) " : "", name, type);
}

static void emitBoolTemps(const QStringList& names, QStringList& out)
{
    if (names.isEmpty()) return;
    out << "VAR";
    for (const QString& name : names)
        out << generatedVar(name, "BOOL");
    out << "END_VAR";
}

// ───────────────────────────────────────────────────────────────────────────
// FBD/LD 图元连接结构
// ───────────────────────────────────────────────────────────────────────────
struct Conn {
    int     refId  = -1;    // 来源图元 localId（-1 = 未连接）
    QString refPort;         // 来源图元的输出端口名（空 = 首端口）
    QString param;           // 本输入的形式参数名
};

struct Elem {
    enum Kind { InVar, OutVar, InOutVar,
                Block, Contact, Coil, PowerRail, Alias, Sink, Skip };
    Kind    kind      = Skip;
    int     localId   = 0;
    int     execOrder = 0;

    QString typeName;       // Block: 类型名
    QString instanceName;   // Block: 实例名（空 = 函数调用）
    QString expression;     // InVar/OutVar/InOutVar/Contact/Coil
    bool    negated = false;
    bool    negatedIn = false;
    bool    negatedOut = false;
    QString edge;           // Contact or coil: none/rising/falling
    QString storage;        // Coil: none/set/reset

    QString connectorName;
    bool continuation = false;
    QSet<QString> negatedInputs, negatedOutputs, inOutPorts;
    QStringList inputPorts;
    QList<Conn>    inputs;
    QList<QString> outputPorts;

    // 代码生成期间填充：输出端口名 → 已解析的 ST 信号表达式
    QMap<QString, QString> outSig;
};

static QList<Conn> inputConnections(const QDomElement& owner)
{
    QList<Conn> inputs;
    const QDomElement cpi = fc(owner, "connectionPointIn");
    for (const QDomElement& con : ch(cpi, "connection")) {
        bool ok = false;
        const int refId = con.attribute("refLocalId").toInt(&ok);
        if (!ok || refId < 0) throw QString("Invalid refLocalId: %1").arg(con.attribute("refLocalId"));
        inputs << Conn{refId, con.attribute("formalParameter").toUpper(), {}};
    }
    return inputs;
}

static QList<Conn> blockInputConnections(const QDomElement& inputVar)
{
    QList<Conn> inputs;
    const QString param = inputVar.attribute("formalParameter").toUpper();
    const QDomElement cpi = fc(inputVar, "connectionPointIn");
    for (const QDomElement& con : ch(cpi, "connection")) {
        bool ok = false;
        const int refId = con.attribute("refLocalId").toInt(&ok);
        if (!ok || refId < 0) throw QString("Invalid refLocalId: %1").arg(con.attribute("refLocalId"));
        inputs << Conn{refId, con.attribute("formalParameter").toUpper(), param};
    }
    return inputs;
}

// ───────────────────────────────────────────────────────────────────────────
// 解析 FBD/LD 体内的所有图元
// ───────────────────────────────────────────────────────────────────────────
static QMap<int, Elem> parseFbd(const QDomElement& bodyEl)
{
    QMap<int, Elem> map;
    QSet<int> identifiers;
    const bool sfc = elemName(bodyEl) == "SFC";
    auto flag = [](const QDomElement& element, const QString& key) {
        const auto value = element.attribute(key);
        return value == "true" || value == "1";
    };
    const bool ladder = elemName(bodyEl) == "LD";
    for (QDomElement e = bodyEl.firstChildElement();
         !e.isNull(); e = e.nextSiblingElement())
    {
        const QString tag = elemName(e);
        Elem el;
        if (tag == "addData" || tag == "documentation") continue;
        bool validId = false, validOrder = false;
        el.localId = e.attribute("localId").toInt(&validId);
        el.execOrder = e.attribute("executionOrderId", "0").toInt(&validOrder);
        if (!validId || el.localId < 0 || identifiers.contains(el.localId))
            throw QString("Invalid or duplicate localId '%1' (%2)").arg(e.attribute("localId"), tag);
        identifiers.insert(el.localId);
        if (!validOrder || el.execOrder < 0) throw QString("Element %1: invalid executionOrderId").arg(el.localId);

        if (tag == "inVariable") {
            el.kind       = Elem::InVar;
            el.expression = fc(e, "expression").text().trimmed();
            el.negated    = flag(e, "negated");
        }
        else if (tag == "outVariable") {
            el.kind       = Elem::OutVar;
            el.expression = fc(e, "expression").text().trimmed();
            el.negated    = flag(e, "negated");
            el.inputs     = inputConnections(e);
        }
        else if (tag == "inOutVariable") {
            el.kind       = Elem::InOutVar;
            el.expression = fc(e, "expression").text().trimmed();
            el.negatedIn  = flag(e, "negatedIn");
            el.negatedOut = flag(e, "negatedOut");
            el.inputs     = inputConnections(e);
        }
        else if (tag == "block") {
            el.kind         = Elem::Block;
            el.typeName     = e.attribute("typeName");
            el.instanceName = e.attribute("instanceName");

            auto checkModifier = [&](const QDomElement& v, const QString& port, QSet<QString>& negations) {
                const bool negated = flag(v, "negated");
                if (v.attribute("edge", "none") != "none" || v.attribute("storage", "none") != "none")
                    throw QString("Block %1: unsupported port modifier on %2").arg(el.localId).arg(port);
                if (negated) negations.insert(port);
            };
            QDomElement inVars = fc(e, "inputVariables");
            for (const QDomElement& v : ch(inVars, "variable")) {
                const auto port = v.attribute("formalParameter").toUpper();
                if (port.isEmpty() || el.inputPorts.contains(port, Qt::CaseInsensitive))
                    throw QString("Block %1: missing or duplicate input port %2").arg(el.localId).arg(port);
                checkModifier(v, port, el.negatedInputs);
                el.inputPorts << port;
                el.inputs << blockInputConnections(v);
            }
            QDomElement outVars = fc(e, "outputVariables");
            for (const QDomElement& v : ch(outVars, "variable")) {
                const auto port = v.attribute("formalParameter").toUpper();
                if (port.isEmpty() || el.outputPorts.contains(port))
                    throw QString("Block %1: missing or duplicate output port %2").arg(el.localId).arg(port);
                checkModifier(v, port, el.negatedOutputs);
                el.outputPorts << port;
            }
            for (const auto& v : ch(fc(e, "inOutVariables"), "variable")) {
                const auto name = v.attribute("formalParameter").toUpper();
                const auto connections = blockInputConnections(v);
                if (sfc || name.isEmpty() || el.inputPorts.contains(name) ||
                    el.outputPorts.contains(name) || connections.size() != 1 || flag(v, "negated") ||
                    flag(v, "negatedIn") || flag(v, "negatedOut") || v.attribute("edge","none") != "none" ||
                    v.attribute("storage","none") != "none")
                    throw QString("Block %1: invalid or unsupported VAR_IN_OUT port %2").arg(el.localId).arg(name);
                el.inOutPorts.insert(name);
                el.inputPorts << name;
                el.outputPorts << name;
                el.inputs << connections;
            }
        }
        else if (tag == "contact") {
            el.kind       = Elem::Contact;
            el.expression = fc(e, "variable").text().trimmed();
            el.negated    = flag(e, "negated");
            el.edge       = e.attribute("edge", "none");
            if (el.edge != "none" && el.edge != "rising" && el.edge != "falling")
                throw QString("Contact %1: unsupported edge %2 in %3").arg(el.localId).arg(el.edge, elemName(bodyEl));
            el.inputs     = inputConnections(e);
        }
        else if (tag == "coil") {
            el.kind       = Elem::Coil;
            el.expression = fc(e, "variable").text().trimmed();
            el.negated    = flag(e, "negated");
            el.storage    = e.attribute("storage", "none");
            el.edge = e.attribute("edge", "none");
            if (el.edge != "none" && (sfc ||
                                      (el.edge != "rising" && el.edge != "falling")))
                throw QString("Coil %1: unsupported edge: %2").arg(el.localId).arg(el.edge);
            if (el.storage != "none" && el.storage != "set" && el.storage != "reset")
                throw QString("Coil %1: unsupported storage %2").arg(el.localId).arg(el.storage);
            el.inputs     = inputConnections(e);
        }
        else if (tag == "leftPowerRail") {
            el.kind = Elem::PowerRail;
        }
        else if (tag == "connector" || tag == "continuation") {
            el.kind = Elem::Alias;
            el.connectorName = e.attribute("name").trimmed();
            el.continuation = tag == "continuation";
            if (el.connectorName.isEmpty()) throw QString("Element %1: connector name is empty").arg(el.localId);
            if (!el.continuation) el.inputs = inputConnections(e);
        } else if (tag == "rightPowerRail") {
            el.kind = Elem::Sink;
            for (const auto& cp : ch(e, "connectionPointIn"))
                for (const auto& c : ch(cp, "connection")) {
                    bool ok = false; int id = c.attribute("refLocalId").toInt(&ok);
                    if (!ok || id < 0) throw QString("Rail %1: invalid refLocalId").arg(el.localId);
                    el.inputs << Conn{id, c.attribute("formalParameter").toUpper(), {}};
                }
        } else {
            const QSet<QString> sfcNodes{"step", "transition", "actionBlock", "selectionDivergence", "selectionConvergence",
                "simultaneousDivergence", "simultaneousConvergence", "jumpStep"};
            if (tag != "comment" && !(sfc && sfcNodes.contains(tag)))
                throw QString("Unsupported graphical element %1 (localId %2)").arg(tag).arg(el.localId);
            el.kind = Elem::Skip;
        }

        // A disconnected legacy LD contact cannot be distinguished from a cut wire.
        if (ladder && el.kind == Elem::Contact && el.inputs.isEmpty())
            throw QString("Element %1 (contact): missing input connection. Connect the contact or mark it as a rung start.").arg(el.localId);
        if (el.inputs.isEmpty() && (el.kind == Elem::Coil || el.kind == Elem::OutVar ||
            el.kind == Elem::InOutVar))
            throw QString("Element %1 (%2): missing input connection").arg(el.localId).arg(tag);
        if ((el.kind == Elem::InVar || el.kind == Elem::OutVar || el.kind == Elem::InOutVar ||
             el.kind == Elem::Contact || el.kind == Elem::Coil) && el.expression.isEmpty())
            throw QString("Element %1 (%2): empty variable expression").arg(el.localId).arg(tag);
        if (el.kind != Elem::Skip)
            map[el.localId] = el;
    }
    QMap<QString, int> connectors;
    for (const auto& e : map) if (e.kind == Elem::Alias && !e.continuation) {
        const auto name = e.connectorName.toUpper();
        if (connectors.contains(name)) throw QString("Duplicate connector name %1").arg(e.connectorName);
        if (e.inputs.isEmpty()) throw QString("Connector %1 has no input").arg(e.localId);
        connectors[name] = e.localId;
    }
    for (auto& e : map) if (e.kind == Elem::Alias && e.continuation) {
        if (!connectors.contains(e.connectorName.toUpper())) throw QString("Continuation %1: connector %2 not found").arg(e.localId).arg(e.connectorName);
        e.inputs << Conn{connectors.value(e.connectorName.toUpper()), {}, {}};
    }
    for (const auto& e : map) for (const auto& c : e.inputs) {
        if (!map.contains(c.refId)) throw QString("Element %1: source localId %2 not found or unsupported").arg(e.localId).arg(c.refId);
        const auto& src = map[c.refId];
        if (src.kind == Elem::OutVar || src.kind == Elem::Sink)
            throw QString("Element %1: source %2 has no output").arg(e.localId).arg(c.refId);
        if (src.kind == Elem::Block && (src.outputPorts.isEmpty() || (!c.refPort.isEmpty() && !src.outputPorts.contains(c.refPort))))
            throw QString("Element %1: unknown output port '%2' on block %3").arg(e.localId).arg(c.refPort).arg(c.refId);
    }
    return map;
}

// ───────────────────────────────────────────────────────────────────────────
// 对数据依赖去重，仅打断真正闭环的 InOutVar 反馈边，保留其余新值依赖。
// 合并显式执行顺序后做 Kahn 排序；尚未解决的环路/顺序冲突必须报错。
// ───────────────────────────────────────────────────────────────────────────
struct GraphOrder {
    QList<int> nodes;
    QSet<QPair<int, int>> feedback;
};
static GraphOrder topoSort(const QMap<int, Elem>& elems)
{
    GraphOrder result;
    QMap<int, QSet<int>> dataEdges, edges;
    for (const auto& e : elems)
        for (const auto& c : e.inputs) dataEdges[c.refId].insert(e.localId);
    // Only an inOutVariable edge that really closes a data cycle is a feedback
    // edge. Nodes merely downstream of a cycle must retain their dependencies.
    auto reaches = [&](int from, int target) {
        QList<int> pending{from}; QSet<int> seen;
        while (!pending.isEmpty()) {
            const int id = pending.takeLast();
            if (id == target) return true;
            if (seen.contains(id)) continue;
            seen.insert(id);
            for (int next : dataEdges.value(id)) pending << next;
        }
        return false;
    };
    edges = dataEdges;
    for (const auto& e : elems) for (const auto& c : e.inputs)
        if (elems[c.refId].kind == Elem::InOutVar && e.kind != Elem::OutVar && reaches(e.localId, c.refId)) {
            edges[c.refId].remove(e.localId);
            result.feedback.insert({c.refId, e.localId});
        }
    QMap<int, int> explicitOrder;
    for (const auto& e : elems) if (e.execOrder > 0) {
        if (explicitOrder.contains(e.execOrder)) throw QString("Duplicate executionOrderId %1").arg(e.execOrder);
        explicitOrder[e.execOrder] = e.localId;
    }
    const auto specified = explicitOrder.values();
    for (int i = 1; i < specified.size(); ++i) edges[specified[i-1]].insert(specified[i]);
    QMap<int, int> indegree;
    for (int id : elems.keys()) indegree[id] = 0;
    for (const auto& successors : edges) for (int id : successors) ++indegree[id];
    std::set<int> ready;
    for (auto it = indegree.cbegin(); it != indegree.cend(); ++it) if (!it.value()) ready.insert(it.key());
    while (!ready.empty()) {
        const int id = *ready.begin();
        ready.erase(ready.begin());
        result.nodes << id;
        for (int next : edges.value(id)) if (--indegree[next] == 0) ready.insert(next);
    }
    if (result.nodes.size() != elems.size()) {
        QStringList blocked;
        for (auto it = indegree.cbegin(); it != indegree.cend(); ++it) if (it.value()) blocked << QString::number(it.key());
        throw QString("Unresolved graph cycle or conflicting executionOrderId at localId(s) %1; explicit inOutVariable feedback is required").arg(blocked.join(", "));
    }
    return result;
}

// ───────────────────────────────────────────────────────────────────────────
// FBD/LD → ST 代码生成
// ───────────────────────────────────────────────────────────────────────────
struct FbdStResult {
    QStringList lines;
    QStringList boolTemps;
    QStringList edgeTemps;
};

static QString edgePulse(const Elem& element, const QString& input, const QString& previous)
{
    return element.edge == "rising"
        ? QString("((%1) AND NOT %2)").arg(input, previous)
        : QString("((NOT (%1)) AND %2)").arg(input, previous);
}

static void validateInstance(const Elem& block, const GraphCompiler::Context& context)
{
    if (block.instanceName.isEmpty()) return;
    const auto declared = context.variables.value(block.instanceName.toUpper());
    if (declared.isEmpty())
        throw QString("Block %1: undeclared instance %2").arg(block.localId).arg(block.instanceName);
    if (declared.compare(block.typeName, Qt::CaseInsensitive) != 0)
        throw QString("Block %1: instance %2 declared as %3, expected %4")
            .arg(block.localId).arg(block.instanceName, declared, block.typeName);
}

// The library presents a family such as *_TO_INT. Resolve the source from
// the connected value, including when the graph was imported without types.
static QString conversionCall(const Elem& block, QString source, const QString& value,
                              const GraphCompiler::Context& context)
{
    source=source.toUpper();
    if (source=="#INTEGER") source=g_graphLocations ? QStringLiteral("DINT") : GraphCompiler::integerProbeType(value);
    if (source=="#REAL") source=g_graphLocations ? "REAL" : "LREAL";
    source=context.underlyingTypes.value(source,source);
    if (source=="TIME_OF_DAY") source="TOD";
    if (source=="DATE_AND_TIME") source="DT";
    const auto target=block.typeName.mid(5).toUpper();
    if (source=="STRING" && target==source) return value;
    if (!BlockLibrary::conversionSources(target).contains(source))
        throw QString("Block %1: unsupported or unknown conversion %2 to %3; specify an input type")
            .arg(block.localId).arg(source,target);
    return QString("%1_TO_%2(IN := %3)").arg(source,target,value);
}

static FbdStResult fbdToSt(QMap<int, Elem>& elems, GraphCompiler::Context& context, bool expressionOnly = false)
{
    FbdStResult result;
    int tmpN = 0;

    // Named transition bodies are expressions. Never discard stateful calls or
    // assignments while extracting their single result expression.
    if (expressionOnly) {
        int outputs = 0;
        for (const auto& e : elems) {
            if (e.kind == Elem::OutVar) ++outputs;
            if (e.kind == Elem::Coil || e.kind == Elem::InOutVar
                || (e.kind == Elem::Block && (!e.instanceName.isEmpty() || !e.inOutPorts.isEmpty())))
                throw QString("Element %1: stateful named transition graph is not supported").arg(e.localId);
        }
        if (outputs != 1) throw QString("Named transition graph requires exactly one output variable");
    }

    auto newBoolTemp = [&]() -> QString {
        QString name = context.allocate(QString("TIZI_TMP%1").arg(++tmpN), "BOOL", false);
        result.boolTemps << name;
        return name;
    };

    auto edgeTemp = [&](int localId) -> QString {
        QString name = context.allocate(QString("TIZI_EDGE%1").arg(localId), "BOOL", false);
        if (!result.edgeTemps.contains(name))
            result.edgeTemps << name;
        return name;
    };

    const auto execution = topoSort(elems);
    QMap<int, int> consumers;
    QMap<int, QSet<QString>> truncTargets;
    QHash<int, QSet<QString>> usedPorts;
    QMap<QString, int> instanceCalls;
    for (const auto& e : elems) {
        for (const auto& c : e.inputs) {
            ++consumers[c.refId];
            const auto source = elems.constFind(c.refId);
            if (source != elems.cend() && !source->typeName.compare("TRUNC", Qt::CaseInsensitive)) {
                const auto target = e.kind==Elem::Block ? context.signature(e.typeName).inputs.value(c.param)
                                                       : context.expressionType(e.expression);
                static const QSet<QString> integers{"SINT","INT","DINT","LINT","USINT","UINT","UDINT","ULINT"};
                if (integers.contains(target)) truncTargets[c.refId].insert(target);
            }
            if (!c.refPort.isEmpty()) usedPorts[c.refId].insert(c.refPort);
        }
        if (!e.instanceName.isEmpty()) ++instanceCalls[e.instanceName.toUpper()];
    }
    // A single consumer may run after another node has written to the
    // source variable. Track intervening writes in one traversal.
    QSet<int> snapshot;
    QMap<int, int> producedAt;
    int writes = 0;
    for (int id : execution.nodes) {
        const auto& e = elems[id];
        for (const auto& c : e.inputs)
            if (!execution.feedback.contains({c.refId, id}) &&
                (consumers.value(c.refId) > 1 || producedAt.value(c.refId) != writes))
                snapshot.insert(c.refId);
        if (e.kind == Elem::OutVar || e.kind == Elem::InOutVar || e.kind == Elem::Coil ||
            (e.kind == Elem::Block && (!e.instanceName.isEmpty() || !e.inOutPorts.isEmpty()))) ++writes;
        producedAt[id] = writes;
    }
    auto returnPort = [](const Elem& e) {
        if (e.outputPorts.contains("OUT")) return QStringLiteral("OUT");
        QStringList outputs;
        for (const auto& p : e.outputPorts) if (p.toUpper() != "ENO") outputs << p;
        if (outputs.size() != 1) throw QString("Block %1: ambiguous or unsupported function result ports").arg(e.localId);
        return outputs.first();
    };
    // Check declared ports against known signatures, including unconnected ports.
    for (const auto& e : elems) if (e.kind == Elem::Block) {
        const auto definition = context.signature(e.typeName);
        if (definition.inputs.isEmpty() && definition.outputs.isEmpty())
            throw QString("Block %1: unknown function/FB type %2").arg(e.localId).arg(e.typeName);
        if (definition.function != e.instanceName.isEmpty())
            throw QString("Block %1: %2 has an invalid function/FB instance declaration").arg(e.localId).arg(e.typeName);
        validateInstance(e, context);
        if (e.inOutPorts != definition.inOut)
            throw QString("Block %1: VAR_IN_OUT pins do not match the declaration").arg(e.localId);
        for (const auto& p : e.inputPorts) {
            const auto key = p.toUpper();
            const bool extra = definition.extensible && QRegularExpression("^IN[0-9]+$").match(key).hasMatch();
            if (key != "EN" && !definition.inputs.contains(key) && !extra)
                throw QString("Block %1: unknown input port %2").arg(e.localId).arg(p);
        }
        for (const auto& p : e.outputPorts)
            if (p.toUpper() != "ENO" && !definition.outputs.contains(p.toUpper()))
                throw QString("Block %1: unknown output port %2").arg(e.localId).arg(p);
    }
    QMap<QPair<int, QString>, QString> typeCache;
    QSet<QPair<int, QString>> resolving;
    std::function<QString(int, QString)> signalType;
    signalType = [&](int id, QString port) -> QString {
        const auto key = qMakePair(id, port);
        if (typeCache.contains(key)) return typeCache.value(key);
        if (resolving.contains(key)) throw QString("Element %1: cannot infer cyclic result type").arg(id);
        resolving.insert(key);
        const auto& e = elems[id]; QString type;
        if (e.kind == Elem::InVar || e.kind == Elem::InOutVar) type = context.expressionType(e.expression);
        else if (e.kind == Elem::Contact || e.kind == Elem::Coil || e.kind == Elem::PowerRail) type = "BOOL";
        else if (e.kind == Elem::Alias) {
            QStringList types; for (const auto& c : e.inputs) types << signalType(c.refId, c.refPort);
            // A connector is a wire, not an arithmetic operation. Preserve
            // polymorphic constants until the consuming pin resolves them.
            type = types.size() == 1 ? types.first() : GraphCompiler::unifiedType(types);
        } else if (e.kind == Elem::Block) {
            const auto def = context.signature(e.typeName);
            if (port.isEmpty()) port = e.instanceName.isEmpty() ? returnPort(e) : e.outputPorts.first();
            if (port.toUpper() == "ENO") {
                if (e.instanceName.isEmpty()) throw QString("Block %1: function ENO output is not supported").arg(id);
                type = "BOOL";
            } else type = e.instanceName.isEmpty() && port == returnPort(e) ? def.result : def.outputs.value(port.toUpper());
            if (type=="ANY_INT" && !e.typeName.compare("TRUNC",Qt::CaseInsensitive)) {
                const auto targets=truncTargets.value(id);
                if (targets.size()>1)
                    throw QString("Block %1: conflicting TRUNC destinations; add explicit conversions").arg(id);
                type=targets.isEmpty() ? QStringLiteral("DINT") : *targets.cbegin();
            }
            if (type.startsWith("ANY")) {
                const auto generic = type; QStringList types;
                for (const auto& c : e.inputs) {
                    auto inputType = def.inputs.value(c.param.toUpper());
                    if (inputType.isEmpty() && def.extensible && c.param.startsWith("IN", Qt::CaseInsensitive))
                        inputType = def.inputs.value("IN1", def.inputs.value("IN0"));
                    if (inputType == generic) types << signalType(c.refId, c.refPort);
                }
                // UCODE uses single precision for untyped real constants.
                if (g_graphLocations) types.replaceInStrings(QRegularExpression("^#REAL$"), "REAL");
                type = GraphCompiler::unifiedType(types);
                if (type.isEmpty()) throw QString("Block %1: cannot infer %2 result type").arg(id).arg(generic);
            }
        }
        resolving.remove(key); typeCache[key] = type; return type;
    };
    // Group by destination pin. Multiple wires into a right rail are
    // independent terminations, not an expression.
    for (const auto& e : elems) {
        if (e.inputs.size() < 2 || e.kind == Elem::Sink) continue;
        QMap<QString, int> counts;
        for (const auto& c : e.inputs) ++counts[c.param];
        for (const auto& c : e.inputs) {
            if (counts.value(c.param) < 2) continue;
            QString target;
            if (e.kind == Elem::Block) target = context.signature(e.typeName).inputs.value(c.param);
            else if (e.kind == Elem::OutVar || e.kind == Elem::InOutVar) target = context.expressionType(e.expression);
            const auto source = signalType(c.refId, c.refPort);
            if (source.isEmpty() || !GraphCompiler::acceptsParallel(target) || !GraphCompiler::acceptsParallel(source))
                throw QString("Element %1: multiple sources require BOOL at input %2 (source %3, target %4)")
                    .arg(e.localId).arg(c.param, source, target);
        }
    }
    QMap<int, QString> feedbackValues;
    for (const auto& edge : execution.feedback) if (!feedbackValues.contains(edge.first)) {
        const auto& e = elems[edge.first];
        const auto type = signalType(edge.first, {});
        if (type.isEmpty() || type.startsWith('#')) throw QString("Feedback %1: explicit variable type required").arg(edge.first);
        const auto name = context.allocate(QString("TIZI_FEEDBACK%1").arg(edge.first), type);
        feedbackValues[edge.first] = name;
        const auto value = e.negatedOut ? "NOT (" + e.expression + ")" : e.expression;
        result.lines << QString("  %1 := %2;").arg(name, value);
    }
    auto variableSignal = [](const Elem& src) {
        return src.negated || src.negatedOut ? "NOT (" + src.expression + ")" : src.expression;
    };
    int consumer = -1;
    // 查询信号表达式
    auto sig = [&](int refId, const QString& refPort) -> QString {
        if (refId < 0 || !elems.contains(refId)) throw QString("Element %1: missing source %2").arg(consumer).arg(refId);
        if (execution.feedback.contains({refId, consumer})) return feedbackValues.value(refId);
        Elem& src = elems[refId];
        switch (src.kind) {
        case Elem::InVar:
        case Elem::InOutVar:
            return src.outSig.value({}, variableSignal(src));
        case Elem::PowerRail:
            return "TRUE";
        case Elem::Block: {
            QString p = refPort.isEmpty()
                ? (src.instanceName.isEmpty() ? returnPort(src) : src.outputPorts.first()) : refPort;
            if (!src.outSig.contains(p)) throw QString("Element %1: output %2.%3 is unavailable").arg(consumer).arg(refId).arg(p);
            return src.outSig.value(p);
        }
        case Elem::Contact:
        case Elem::Coil:
        case Elem::Alias:
            if (!src.outSig.contains({})) throw QString("Element %1: source %2 has not been evaluated").arg(consumer).arg(refId);
            return src.outSig.value({});
        default:
            throw QString("Element %1: source %2 has no supported output").arg(consumer).arg(refId);
        }
    };

    auto inputSignal = [&](const Elem& el, const QString& defaultValue) -> QString {
        QStringList parts;
        for (const Conn& c : el.inputs) {
            QString s = sig(c.refId, c.refPort);
            if (!s.isEmpty()) parts << s;
        }
        if (parts.isEmpty()) return defaultValue;
        if (parts.size() == 1) return parts.first();

        for (QString& part : parts)
            part = QString("(%1)").arg(part);
        return parts.join(" OR ");
    };

    auto connSignal = [&](const Conn& c) -> QString {
        return sig(c.refId, c.refPort);
    };

    auto mergeSignals = [&](const QStringList& values,
                            const QString& defaultValue) -> QString {
        QStringList parts;
        for (const QString& s : values) {
            if (!s.isEmpty()) parts << s;
        }
        if (parts.isEmpty()) return defaultValue;
        if (parts.size() == 1) return parts.first();

        for (QString& part : parts)
            part = QString("(%1)").arg(part);
        return parts.join(" OR ");
    };

    for (int id : execution.nodes) {
        if (g_graphLocations && !expressionOnly) {
            // Identify a logical connection by its endpoints, never by routing bends.
            for (const auto& c : elems[id].inputs) {
                const auto pin = [](const QString& name) { return name.isEmpty() ? QString("-") : name; };
                result.lines << QString("  (* TIZI_WIRE %1 %2 %3 %4 *)")
                                    .arg(c.refId).arg(pin(c.refPort)).arg(id).arg(pin(c.param));
            }
            result.lines << QString("  (* TIZI_LD %1 *)").arg(id);
        }
        consumer = id;
        Elem& el = elems[id];
        switch (el.kind) {
        case Elem::InVar:
        case Elem::PowerRail:
            break;

        case Elem::Alias:
            el.outSig[{}] = inputSignal(el, {});
            break;
        case Elem::Sink:
            inputSignal(el, {}); // Validate all incoming signals even without an assignment.
            break;
        case Elem::InOutVar: {
            QString s = inputSignal(el, {});
            if (!s.isEmpty() && el.negatedIn)
                s = QString("NOT (%1)").arg(s);
            if (!s.isEmpty() && s != el.expression)
                result.lines << QString("  %1 := %2;").arg(el.expression, s);
            break;
        }

        case Elem::Contact: {
            QString in = inputSignal(el, "TRUE");
            QString varExpr;
            if (el.edge == "rising" || el.edge == "falling") {
                const QString prev = edgeTemp(el.localId);
                const QString rawPulse = edgePulse(el, el.expression, prev);
                QString pulse = rawPulse;
                if (el.negated)
                    pulse = QString("NOT %1").arg(rawPulse);
                QString tmp = newBoolTemp();
                result.lines << QString("  %1 := %2;").arg(tmp, pulse);
                result.lines << QString("  %1 := %2;").arg(prev, el.expression);
                varExpr = tmp;
            } else {
                varExpr = el.negated
                            ? QString("NOT (%1)").arg(el.expression)
                            : el.expression;
            }
            if (in == "TRUE") {
                // Keep the contact value across intervening writes.
                if (snapshot.contains(id) && el.edge == "none" && !expressionOnly) {
                    const auto power = newBoolTemp();
                    result.lines << QString("  %1 := %2;").arg(power, varExpr);
                    varExpr = power;
                }
                el.outSig[{}] = varExpr;
            } else {
                // 串联逻辑：需要 AND 表达式
                QString tmp = newBoolTemp();
                el.outSig[{}] = tmp;
                result.lines << QString("  %1 := (%2) AND (%3);").arg(tmp, in, varExpr);
            }
            break;
        }

        case Elem::Coil: {
            QString in = inputSignal(el, "FALSE");
            // Preserve incoming rung power before this coil writes its variable.
            // Negation/storage affects the assignment, not the downstream wire.
            if (g_graphLocations) el.outSig[{}] = in;
            if (consumers.contains(id) || g_debug || el.edge != "none") {
                const auto power = newBoolTemp();
                result.lines << QString("  %1 := %2;").arg(power, in);
                in = power; el.outSig[{}] = power;
            }
            // The detector samples unmodified power. Negation and storage
            // operate on its pulse, just as they do on a plain coil input.
            QString val = in;
            if (el.edge != "none") {
                const auto previous = edgeTemp(id);
                val = newBoolTemp();
                result.lines << QString("  %1 := %2;").arg(val, edgePulse(el, in, previous));
                result.lines << QString("  %1 := %2;").arg(previous, in);
            }
            if (el.negated) val = QString("NOT (%1)").arg(val);
            if (el.storage == "set") {
                result.lines << QString("  IF %1 THEN").arg(val);
                result.lines << QString("    %1 := TRUE;").arg(el.expression);
                result.lines << "  END_IF;";
            } else if (el.storage == "reset") {
                result.lines << QString("  IF %1 THEN").arg(val);
                result.lines << QString("    %1 := FALSE;").arg(el.expression);
                result.lines << "  END_IF;";
            } else {
                result.lines << QString("  %1 := %2;").arg(el.expression, val);
            }
            break;
        }

        case Elem::Block: {
            QMap<QString, QStringList> namedInputs;
            QStringList positionalArgs;
            QStringList writeBack;
            for (const Conn& c : el.inputs) {
                QString s = connSignal(c);
                if (el.inOutPorts.contains(c.param)) {
                    const auto& source = elems[c.refId];
                    const auto type = context.signature(el.typeName).inputs.value(c.param);
                    const auto name = source.expression;
                    if ((source.kind != Elem::InVar && source.kind != Elem::InOutVar) ||
                        source.negated || source.negatedOut || !context.variables.contains(name.toUpper()) ||
                        context.expressionType(name).compare(type, Qt::CaseInsensitive) != 0)
                        throw QString("Block %1: VAR_IN_OUT %2 requires a writable %3 variable")
                            .arg(id).arg(c.param, type);
                    // A shared wire must keep its old value. Pass a private copy
                    // by reference and write the result to the actual variable.
                    if (s != name) {
                        const auto local = context.allocate(QString("TIZI_IO%1_%2").arg(id).arg(c.param), type);
                        result.lines << QString("  %1 := %2;").arg(local, s);
                        writeBack << QString("  %1 := %2;").arg(name, local);
                        s = local;
                    }
                }
                if (!c.param.isEmpty())
                    namedInputs[c.param] << s;
                else
                    positionalArgs << s;
            }

            for (const auto& port : el.negatedInputs) {
                if (!namedInputs.contains(port))
                    throw QString("Block %1: missing input on negated port %2").arg(id).arg(port);
                namedInputs[port] = {"NOT (" + mergeSignals(namedInputs.value(port), "FALSE") + ")"};
            }
            QStringList args;
            for (const auto& [param, values] : namedInputs.asKeyValueRange()) {
                QString s = mergeSignals(values, "FALSE");
                args << QString("%1 := %2").arg(param, s);
            }
            args << positionalArgs;

            if (el.instanceName.isEmpty()) {
                const QString port = returnPort(el);
                // Materialize all results of a user function in one call. An
                // IN_OUT pin is already passed by reference as a named input.
                const auto signature = context.signature(el.typeName);
                for (const auto& ref : usedPorts.value(id))
                    if (ref != port && (ref == "ENO" || expressionOnly || !el.outputPorts.contains(ref)))
                        throw QString("Block %1: auxiliary function output %2 is not supported").arg(id).arg(ref);
                for (const auto& pin : el.outputPorts) {
                    if (pin == port || pin == "ENO" || expressionOnly) continue;
                    const auto temp = context.allocate(QString("TIZI_VALUE%1_%2").arg(id).arg(pin), signature.outputs.value(pin));
                    if (el.inOutPorts.contains(pin))
                        writeBack << QString("  %1 := %2;").arg(temp, namedInputs.value(pin).first());
                    else
                        args << QString("%1 => %2").arg(pin, temp);
                    el.outSig[pin] = temp;
                }
                QString callExpr;
                if (el.typeName.startsWith("*_TO_", Qt::CaseInsensitive)) {
                    if (el.inputs.size()!=1) throw QString("Block %1: conversion requires one input").arg(id);
                    const auto& c=el.inputs.first();
                    const auto value=c.param.isEmpty() ? positionalArgs.first() : namedInputs.value(c.param).first();
                    callExpr=conversionCall(el,signalType(c.refId,c.refPort),value,context);
                } else if (el.typeName == "NOT"
                    && namedInputs.contains("IN")
                    && namedInputs.size() == 1
                    && positionalArgs.isEmpty()) {
                    callExpr = QString("NOT (%1)").arg(mergeSignals(namedInputs.value("IN"), "FALSE"));
                } else {
                    callExpr = QString("%1(%2)").arg(el.typeName, args.join(", "));
                }
                if (expressionOnly) el.outSig[port] = callExpr;
                else {
                    const auto type = signalType(id, port);
                    if (type.isEmpty() || type.startsWith('#') || type.startsWith("ANY"))
                        throw QString("Block %1: explicit result type required for %2").arg(id).arg(el.typeName);
                    const auto name = context.allocate(QString("TIZI_VALUE%1").arg(id), type);
                    result.lines << QString("  %1 := %2;").arg(name, callExpr);
                    result.lines << writeBack;
                    el.outSig[port] = name;
                }
            } else {
                // 功能块调用（有状态，必须显式调用）
                result.lines << QString("  %1(%2);")
                         .arg(el.instanceName, args.join(", "));
                result.lines << writeBack;
                for (const QString& p : el.outputPorts) {
                    QString value = el.instanceName + "." + p;
                    if (instanceCalls.value(el.instanceName.toUpper()) > 1) {
                        const auto temp = context.allocate(QString("TIZI_FB%1_%2").arg(id).arg(p), signalType(id, p));
                        result.lines << QString("  %1 := %2;").arg(temp, value);
                        value = temp;
                    }
                    el.outSig[p] = value;
                }
            }
            for (const auto& port : el.negatedOutputs)
                if (el.outSig.contains(port)) el.outSig[port] = "NOT (" + el.outSig.value(port) + ")";
            break;
        }

        case Elem::OutVar: {
            QString s = inputSignal(el, "FALSE");
            if (!s.isEmpty() && el.negated)
                s = QString("NOT (%1)").arg(s);
            if (!s.isEmpty())
                result.lines << QString("  %1 := %2;").arg(el.expression, s);
            break;
        }

        default: break;
        }
        // Capture shared variable and connector signals at their execution point.
        if (!expressionOnly && snapshot.contains(id) &&
            (el.kind == Elem::InVar || el.kind == Elem::InOutVar || el.kind == Elem::Alias)) {
            const auto type = signalType(id, {});
            if (type.isEmpty())
                throw QString("Element %1: cannot infer shared signal type for %2; use an explicit conversion")
                    .arg(id).arg(el.expression);
            if (!type.startsWith('#')) {
                const auto value = el.kind == Elem::Alias ? el.outSig.value({}) : variableSignal(el);
                const auto temp = context.allocate(QString("TIZI_SIGNAL%1").arg(id), type);
                result.lines << QString("  %1 := %2;").arg(temp, value);
                el.outSig[{}] = temp;
            }
        }
        if((g_debug || g_graphLocations) && !expressionOnly) {
            auto capture=[&](QString port,QString value,QString type) {
                if(value.isEmpty() || type.isEmpty() || type.startsWith("ANY"))return;
                if(type=="HMI_BOOL")type="BOOL";
                if(type=="#INTEGER")type=GraphCompiler::integerProbeType(value);
                if(type.isEmpty())return;
                if(type=="#REAL")type="LREAL";
                const QString hint=QString("TIZI_DEBUG_%1").arg(id)+(port.isEmpty()?QString():"_"+port.toUpper());
                if(context.variables.contains(hint))throw QString("Reserved debug variable name: ")+hint;
                if (g_graphLocations) {
                    // Reuse the signal's existing slot. Never allocate PLC RAM for a PC label.
                    if (!value.contains("*)") && !value.contains('\n') &&
                        (type == "BOOL" || !value.contains('\'')))
                        result.lines << QString("  (* TIZI_PROBE %1 %2 *)").arg(hint, value);
                    return;
                }
                const auto name=context.allocate(hint,type);result.lines<<QString("  %1 := %2;").arg(name,value);
            };
            if(el.kind==Elem::Block)for(const auto& p:el.outSig.keys())capture(p,el.outSig[p],signalType(id,p));
            else if(el.kind==Elem::Contact || el.kind==Elem::Coil)capture({},el.outSig.value({}),"BOOL");
            else if(el.kind==Elem::Alias)capture({},el.outSig.value({}),signalType(id,{}));
            else if(el.kind==Elem::PowerRail)capture({},"TRUE","BOOL");
            else if(el.kind==Elem::OutVar)capture({},el.expression,context.expressionType(el.expression));
            else if(el.kind==Elem::InVar || el.kind==Elem::InOutVar)
                capture({},el.outSig.value({}, variableSignal(el)),context.expressionType(el.expression));
        }
    }

    return result;
}
// ───────────────────────────────────────────────────────────────────────────
// SFC → matiec 原生 SFC 文本
// ───────────────────────────────────────────────────────────────────────────
static QStringList sfcToText(const QDomElement& sfcEl, GraphCompiler::Context& context,
                             const QMap<QString, QString>& namedTransitions = QMap<QString, QString>(),
                             QStringList *boolTemps = nullptr)
{
    QStringList out;
    QMap<int, Elem> conditionElems = parseFbd(sfcEl);
    SfcGraph::validate(sfcEl);
    for (const auto& e : conditionElems) validateInstance(e, context);

    struct StepInfo {
        QString name;
        bool    initial = false;
    };
    QMap<int, StepInfo>      steps;
    QMap<int, QString>       transCond;  // localId → ST 条件
    QMap<int, QList<QString>> stepActCalls; // stepLocalId → action calls
    QList<QPair<QString, QStringList>> inlineActionDefs;
    QMap<int, QString> generatedConditionActions;
    QMap<int, int> inlineActionIndex;
    QMap<QString, int> actionNodes;
    const auto marker = [](int id) { return QString("(* TIZI_LD %1 *)").arg(id); };

    auto actionCall = [](const QString& name,
                         const QString& qualifier,
                         const QString& duration) -> QString {
        const QString q = qualifier.trimmed().isEmpty() ? "N" : qualifier.trimmed();
        if (!duration.trimmed().isEmpty())
            return QString("%1(%2, %3);").arg(name, q, duration.trimmed());
        return QString("%1(%2);").arg(name, q);
    };

    // Reserve user symbols before allocating history variables or helper actions.
    for (const auto& step : ch(sfcEl, "step")) context.reserved.insert(step.attribute("name").toUpper());
    for (const auto& action : ch(fc(sfcEl.parentNode().parentNode().toElement(), "actions"), "action"))
        context.reserved.insert(action.attribute("name").toUpper());

    // Evaluate edges directly in the transition. A shared N action records
    // inputs after all transition tests and before the user action bodies.
    QMap<int, QString> previousInputs, actionPulses;
    auto contactSignal = [&](const Elem& src, bool inAction = false) {
        QString value = src.expression;
        if (src.edge != "none") {
            if (!previousInputs.contains(src.localId))
                previousInputs[src.localId] = context.allocate(QString("TIZI_EDGE%1").arg(src.localId), "BOOL");
            if (inAction) {
                if (!actionPulses.contains(src.localId))
                    actionPulses[src.localId] = context.allocate(QString("TIZI_PULSE%1").arg(src.localId), "BOOL");
                value = actionPulses.value(src.localId);
            } else {
                value = edgePulse(src, value, previousInputs.value(src.localId));
            }
        }
        return src.negated ? QString("NOT (%1)").arg(value) : value;
    };

    // Separate transition actions can be active together. Count distinct
    // condition graphs using each FB, even when the fan-out is indirect.
    QMap<int, int> conditionUsers;
    QSet<int> delayedConditions;
    QMap<int, QString> calledThisScan;
    QMap<int, QMap<QString, QString>> savedOutputs;
    for (const auto& transition : ch(sfcEl, "transition")) {
        QSet<int> seen;
        QList<int> pending;
        for (const auto& c : inputConnections(fc(transition, "condition"))) pending << c.refId;
        while (!pending.isEmpty()) {
            const int id = pending.takeLast();
            if (seen.contains(id) || !conditionElems.contains(id)) continue;
            seen.insert(id);
            const auto& node = conditionElems[id];
            if (!node.instanceName.isEmpty()) {
                ++conditionUsers[id];
                delayedConditions.insert(transition.attribute("localId").toInt());
            }
            for (const auto& c : node.inputs) pending << c.refId;
        }
    }

    // One emitter for direct transitions and FB actions keeps pin modifiers
    // and function semantics identical. Only edge sampling depends on timing.
    bool inConditionAction = false;
    std::function<QString(int, const QString&, QStringList&, QSet<int>&, QSet<int>&)> conditionSignal;
    auto conditionInputSignal = [&](const Elem& el,
                                   const QString& defaultValue,
                                   QStringList& lines,
                                   QSet<int>& visiting,
                                   QSet<int>& called) -> QString {
        QStringList parts;
        for (const Conn& c : el.inputs) {
            QString s = conditionSignal(c.refId, c.refPort, lines, visiting, called);
            if (s.isEmpty()) return QString();
            parts << s;
        }
        if (parts.isEmpty()) return defaultValue;
        if (parts.size() == 1) return parts.first();

        for (QString& part : parts)
            part = QString("(%1)").arg(part);
        return parts.join(" OR ");
    };

    conditionSignal = [&](int refId,
                         const QString& refPort,
                         QStringList& lines,
                         QSet<int>& visiting,
                         QSet<int>& called) -> QString {
        if (refId < 0 || !conditionElems.contains(refId))
            return QString();

        const Elem& src = conditionElems[refId];
        if (src.kind == Elem::Block && !refPort.isEmpty() && !src.outputPorts.contains(refPort.toUpper()))
            throw QString("SFC condition: unknown output port %1 on block %2").arg(refPort).arg(refId);
        if (visiting.contains(refId)) {
            if (src.kind == Elem::Block && !src.instanceName.isEmpty()) {
                QString p = refPort.isEmpty()
                    ? (src.outputPorts.isEmpty() ? "OUT" : src.outputPorts.first())
                    : refPort;
                return src.instanceName + "." + p;
            }
            return QString();
        }

        visiting.insert(refId);
        QString signal;
        switch (src.kind) {
        case Elem::InVar:
            signal = src.negated ? QString("NOT (%1)").arg(src.expression) : src.expression;
            break;
        case Elem::PowerRail:
            signal = "TRUE";
            break;
        case Elem::Alias:
            signal = conditionInputSignal(src, {}, lines, visiting, called);
            break;
        case Elem::Contact: {
            QString in = conditionInputSignal(src, "TRUE", lines, visiting, called);
            if (!in.isEmpty()) {
                const QString varExpr = contactSignal(src, inConditionAction);
                signal = (in == "TRUE")
                    ? varExpr
                    : QString("(%1) AND (%2)").arg(in, varExpr);
            }
            break;
        }
        case Elem::Block: {
            QMap<QString, QStringList> namedInputs;
            QStringList positionalArgs;
            for (const Conn& c : src.inputs) {
                QString s = conditionSignal(c.refId, c.refPort, lines, visiting, called);
                if (s.isEmpty()) {
                    signal.clear();
                    visiting.remove(refId);
                    return signal;
                }
                if (!c.param.isEmpty())
                    namedInputs[c.param] << s;
                else
                    positionalArgs << s;
            }

            auto mergeLocal = [](QStringList values, const QString& defaultValue) -> QString {
                if (values.isEmpty()) return defaultValue;
                if (values.size() == 1) return values.first();
                for (QString& part : values)
                    part = QString("(%1)").arg(part);
                return values.join(" OR ");
            };

            for (const auto& port : src.negatedInputs) {
                if (!namedInputs.contains(port))
                    throw QString("SFC block %1: missing input on negated port %2").arg(refId).arg(port);
                namedInputs[port] = {"NOT (" + mergeLocal(namedInputs.value(port), "FALSE") + ")"};
            }
            const auto kind = src.typeName.toUpper();
            const auto output = refPort.isEmpty() ? src.outputPorts.value(0, "OUT") : refPort.toUpper();
            QStringList args;
            const bool logical = kind == "AND" || kind == "OR" || kind == "XOR" || kind == "NOT";
            for (const auto& [param, values] : namedInputs.asKeyValueRange()) {
                const auto value = mergeLocal(values, "FALSE");
                args << (logical ? "(" + value + ")" : param + " := " + value);
            }
            args << positionalArgs;
            if (src.instanceName.isEmpty()) {
                const auto def = context.signature(kind);
                if (!def.function || output == "ENO" || !def.outputs.contains(output))
                    throw QString("SFC block %1: unsupported function output %2.%3").arg(refId).arg(kind, output);
                if (kind.startsWith("*_TO_")) {
                    if (src.inputs.size()!=1) throw QString("SFC block %1: conversion requires one input").arg(refId);
                    const auto& c=src.inputs.first();
                    const auto value=c.param.isEmpty() ? positionalArgs.first() : namedInputs.value(c.param).first();
                    signal=conversionCall(src,context.expressionType(value),value,context);
                } else if (kind == "NOT") {
                    if (args.size() == 1) signal = "NOT " + args.first();
                } else if (logical) {
                    signal = args.join(" " + kind + " ");
                } else {
                    signal = QString("%1(%2)").arg(src.typeName, args.join(", "));
                }
            } else {
                if (!called.contains(refId)) {
                    const auto call = QString("%1(%2);").arg(src.instanceName, args.join(", "));
                    if (conditionUsers.value(refId) > 1) {
                        if (!calledThisScan.contains(refId)) {
                            calledThisScan[refId] = context.allocate(QString("TIZI_CALLED%1").arg(refId), "BOOL");
                            const auto def = context.signature(src.typeName);
                            for (const auto& port : src.outputPorts) {
                                const auto type = port == "ENO" ? QString("BOOL") : def.outputs.value(port);
                                if (type.isEmpty()) throw QString("SFC block %1: unknown output %2").arg(refId).arg(port);
                                savedOutputs[refId][port] = context.allocate(QString("TIZI_FB%1_%2").arg(refId).arg(port), type);
                            }
                        }
                        const auto flag = calledThisScan.value(refId);
                        lines << "IF NOT " + flag + " THEN" << "  " + call;
                        for (const auto& [port, value] : savedOutputs[refId].asKeyValueRange())
                            lines << QString("  %1 := %2.%3;").arg(value, src.instanceName, port);
                        lines << "  " + flag + " := TRUE;" << "END_IF;";
                    } else lines << call;
                    called.insert(refId);
                }
                signal = savedOutputs.value(refId).value(output, src.instanceName + "." + output);
            }
            if (!signal.isEmpty() && src.negatedOutputs.contains(output))
                signal = "NOT (" + signal + ")";
            break;
        }
        default:
            break;
        }

        visiting.remove(refId);
        return signal;
    };

    // Collect steps first: action blocks may precede their owning step in XML.
    for(const auto& e : ch(sfcEl,"step"))
        steps[e.attribute("localId").toInt()]={e.attribute("name"),SfcGraph::initialStep(e)};

    // 解析所有节点
    for (QDomElement e = sfcEl.firstChildElement();
         !e.isNull(); e = e.nextSiblingElement())
    {
        QString tag = elemName(e);
        int id = e.attribute("localId").toInt();

        if (tag == "step" && !fc(fc(e, "body"), "SFC").isNull()) {
            const auto nested = fc(fc(e, "body"), "SFC");
            const auto name = context.allocate(QString("TIZI_MACRO%1").arg(id), "BOOL", false);
            stepActCalls[id] << actionCall(name, "N", {});
            actionNodes[name] = id;
            inlineActionDefs << qMakePair(name, sfcToText(nested, context, {}, boolTemps));
        } else if (tag == "transition") {
            QDomElement cond = fc(e, "condition");
            const auto graphical = fc(cond, "connectionPointIn");
            if (ch(graphical, "connection").size() > 1 || ch(cond, "connectionPointIn").size() > 1 ||
                (!graphical.isNull() && (!fc(cond, "inline").isNull() || !fc(cond, "reference").isNull())))
                throw QString("SFC transition %1: ambiguous graphical condition").arg(id);
            QDomElement inl  = fc(cond, "inline");
            QDomElement stEl = fc(inl, "ST");
            QString conditionText = cdata(stEl).trimmed();
            if (conditionText.isEmpty()) {
                QDomElement ref = fc(cond, "reference");
                const QString refName = ref.attribute("name").trimmed();
                if (!refName.isEmpty())
                    conditionText = namedTransitions.value(refName, refName);
            }
            if (conditionText.isEmpty()) {
                QDomElement cpi = fc(cond, "connectionPointIn");
                QDomElement con = fc(cpi, "connection");
                if (!con.isNull()) {
                    bool ok = false;
                    int refId = con.attribute("refLocalId").toInt(&ok);
                    if (ok) {
                        inConditionAction = delayedConditions.contains(id);
                        QStringList conditionLines;
                        QSet<int> visiting, calledBlocks;
                        conditionText = conditionSignal(refId, con.attribute("formalParameter"),
                                                        conditionLines, visiting, calledBlocks);
                        if (!conditionText.isEmpty() && !conditionLines.isEmpty()) {
                            const auto temp = context.allocate(QString("TIZI_SFC_TRANS%1").arg(id), "BOOL", false);
                            if (boolTemps) *boolTemps << temp;
                            conditionLines << QString("%1 := %2;").arg(temp, conditionText);
                            const auto actionName = context.allocate(QString("TIZI_TRANS%1_COND").arg(id), "BOOL", false);
                            inlineActionDefs << qMakePair(actionName, conditionLines);
                            generatedConditionActions[id] = actionName;
                            conditionText = temp;
                        }
                    }
                }
            }
            if (conditionText.isEmpty())
                throw QString("SFC transition %1: missing, invalid or unsupported condition").arg(id);
            transCond[id] = conditionText;
        }
        else if (tag == "actionBlock") {
            QDomElement cpi = fc(e, "connectionPointIn");
            QDomElement con = fc(cpi, "connection");
            int stepId = con.isNull() ? -1 : con.attribute("refLocalId").toInt();
            QList<QString> acts;
            if (g_graphLocations) acts << marker(id);
            for (const QDomElement& act : ch(e, "action")) {
                const QString qualifier = act.attribute("qualifier", "N");
                const QString duration = act.attribute("duration");
                QDomElement inl  = fc(act, "inline");
                QDomElement stEl = fc(inl, "ST");
                QString code = cdata(stEl).trimmed();
                auto diagram = fc(inl, "FBD");
                if (diagram.isNull()) diagram = fc(inl, "LD");
                if (!diagram.isNull()) {
                    auto nodes = parseFbd(diagram);
                    auto graph = fbdToSt(nodes, context);
                    if (boolTemps) *boolTemps << graph.boolTemps << graph.edgeTemps;
                    code = graph.lines.join('\n');
                } else if (!fc(inl, "SFC").isNull()) {
                    code = sfcToText(fc(inl, "SFC"), context, {}, boolTemps).join('\n');
                }
                if (!code.isEmpty()) {
                    const QString stepName = steps.value(stepId).name;
                    const int actionIndex = inlineActionIndex[stepId]++;
                    const QString actionName = QString("%1_act%2").arg(stepName).arg(actionIndex);
                    acts << actionCall(actionName, qualifier, duration);
                    actionNodes[actionName] = id;
                    inlineActionDefs << qMakePair(actionName, code.split('\n'));
                    continue;
                }

                QDomElement ref = fc(act, "reference");
                const QString refName = ref.attribute("name").trimmed();
                if (!refName.isEmpty())
                    acts << actionCall(refName, qualifier, duration);
                else
                    throw QString("SFC actionBlock %1: missing or unsupported action body").arg(id);
            }
            if (stepId >= 0) stepActCalls[stepId] << acts;
        }
    }

    QMap<int,QList<int>> nodeOut,nodeIn;
    QMap<int,QDomElement> controlNodes;
    for(auto e=sfcEl.firstChildElement();!e.isNull();e=e.nextSiblingElement()) {
        if(!SfcGraph::node(elemName(e))) continue;
        const int id=e.attribute("localId").toInt(); controlNodes[id]=e;
        int input = 0;
        for (const auto& cp : ch(e, "connectionPointIn")) {
            for (const auto& c : ch(cp, "connection")) {
                const int source = c.attribute("refLocalId").toInt();
                const bool action = elemName(e) == "actionBlock";
                if (!action) { nodeOut[source] << id; nodeIn[id] << source; }
                if (g_graphLocations)
                    out << QString("(* TIZI_WIRE %1 %2 %3 IN:%4 *)").arg(source).arg(action ? "ACTION" : "-").arg(id).arg(input);
            }
            ++input;
        }
        if (g_graphLocations) {
            for (const auto& c : inputConnections(fc(e, "condition")))
                out << QString("(* TIZI_WIRE %1 %2 %3 CONDITION *)").arg(c.refId)
                           .arg(c.refPort.isEmpty() ? "-" : c.refPort).arg(id);
        }
    }
    auto collectSteps = [&](int transition,bool forward) {
        QStringList names;
        std::function<void(int,QSet<int>)> visit = [&](int id,QSet<int> active) {
            if(active.contains(id)) throw QString("SFC: branch cycle at localId %1").arg(id);
            if(steps.contains(id)) { names<<steps[id].name; return; }
            const auto e=controlNodes.value(id);
            if(forward && elemName(e)=="jumpStep") { names<<e.attribute("targetName"); return; }
            if(!SfcGraph::branch(elemName(e))) throw QString("SFC transition %1: invalid flow through %2").arg(transition).arg(id);
            active.insert(id);
            for(int next : (forward ? nodeOut : nodeIn).value(id)) visit(next,active);
        };
        for(int next : (forward ? nodeOut : nodeIn).value(transition)) visit(next,{});
        names.removeDuplicates(); return names;
    };

    QMap<int, QList<QString>> generatedStepActions;
    for (auto it = generatedConditionActions.cbegin(); it != generatedConditionActions.cend(); ++it) {
        const int transitionId = it.key();
        for(const auto& sourceName : collectSteps(transitionId,false))
            for(auto step=steps.cbegin();step!=steps.cend();++step)
                if(step.value().name==sourceName) generatedStepActions[step.key()]<<actionCall(it.value(),"N",{});
    }

    QString samplingStep, samplingAction;
    if (!previousInputs.isEmpty() || !calledThisScan.isEmpty()) {
        for (const auto& def : inlineActionDefs) context.reserved.insert(def.first.toUpper());
        samplingStep = context.allocate("TIZI_EDGE_CLOCK", "BOOL", false);
        samplingAction = context.allocate("TIZI_SAMPLE_EDGES", "BOOL", false);
        QStringList assignments;
        for (const auto& flag : calledThisScan) assignments << flag + " := FALSE;";
        for (const auto& [id, previous] : previousInputs.asKeyValueRange()) {
            // Actions run after transition tests. Latch the same pulse for
            // all FB calls before advancing history, even on step re-entry.
            const auto& contact = conditionElems[id];
            if (actionPulses.contains(id))
                assignments << QString("%1 := %2;").arg(actionPulses.value(id), edgePulse(contact, contact.expression, previous));
            assignments << QString("%1 := %2;").arg(previous, contact.expression);
        }
        inlineActionDefs.prepend(qMakePair(samplingAction, assignments));
    }

    // ── 生成步骤定义 ──────────────────────────────────────────
    if (g_graphLocations) {
        for (const auto& e : conditionElems) {
            if (controlNodes.contains(e.localId)) continue;
            for (const auto& c : e.inputs)
                out << QString("(* TIZI_WIRE %1 %2 %3 %4 *)").arg(c.refId)
                           .arg(c.refPort.isEmpty() ? "-" : c.refPort).arg(e.localId)
                           .arg(c.param.isEmpty() ? "-" : c.param);
        }
    }
    for (const auto& [id, s] : steps.asKeyValueRange()) {
        if (g_graphLocations) out << marker(id);
        if (s.initial)
            out << QString("INITIAL_STEP %1:").arg(s.name);
        else
            out << QString("STEP %1:").arg(s.name);

        // 内联动作引用（生成唯一名称）
        auto acts = stepActCalls.value(id);
        for (const QString& act : acts)
            out << "  " + act;
        for (const QString& act : generatedStepActions.value(id))
            out << "  " + act;

        out << "END_STEP";
        out << "";
    }

    // Keep the sampling action active independently of step deactivations.
    // Append the internal step to preserve the user steps' debug indices.
    if (!samplingStep.isEmpty()) {
        out << "INITIAL_STEP " + samplingStep + ":" << "  " + actionCall(samplingAction, "N", {})
            << "END_STEP" << "";
    }

    // ── 生成转换定义 ──────────────────────────────────────────
    for (const auto& [tid, cond] : transCond.asKeyValueRange()) {
        const auto fromNames=collectSteps(tid,false), toNames=collectSteps(tid,true);
        if(fromNames.isEmpty() || toNames.isEmpty())
            throw QString("SFC transition %1: unresolved source or target step").arg(tid);

        QString from = fromNames.size() == 1 ? fromNames.first()
                     : "(" + fromNames.join(", ") + ")";
        QString to   = toNames.size()   == 1 ? toNames.first()
                     : "(" + toNames.join(", ") + ")";

        // Explicit priority makes matiec consume source steps while resolving
        // alternatives. Without it, multiple true alternatives can all fire.
        const auto priority=controlNodes.value(tid).attribute("priority","0");
        if (g_graphLocations) out << marker(tid);
        out << QString("TRANSITION (PRIORITY := %1) FROM %2 TO %3").arg(priority,from,to);
        out << QString("  := %1;").arg(cond.isEmpty() ? "TRUE" : cond);
        out << "END_TRANSITION";
        out << "";
    }

    // ── 生成内联动作定义 ──────────────────────────────────────
    for (const auto& actionDef : inlineActionDefs) {
        if (g_graphLocations) out << marker(actionNodes.value(actionDef.first, -1));
        out << QString("ACTION %1:").arg(actionDef.first);
        for (const QString& line : actionDef.second)
            out << "  " + line;
        out << "END_ACTION";
        out << "";
    }

    return out;
}

struct ActionStResult {
    QStringList lines;
    QStringList boolTemps;
    QStringList edgeTemps;
};

static ActionStResult convertPouActions(const QDomElement& pouEl, GraphCompiler::Context& context)
{
    ActionStResult result;
    QDomElement actionsEl = fc(pouEl, "actions");
    if (actionsEl.isNull()) return result;

    for (const QDomElement& actionEl : ch(actionsEl, "action")) {
        const QString actionName = actionEl.attribute("name").trimmed();
        if (actionName.isEmpty()) continue;

        QDomElement body = fc(actionEl, "body");
        if (body.isNull()) continue;

        result.lines << QString("  ACTION %1:").arg(actionName);

        QDomElement fbdEl = fc(body, "FBD");
        if (fbdEl.isNull()) fbdEl = fc(body, "LD");
        if (!fbdEl.isNull()) {
            auto elems = parseFbd(fbdEl);
            FbdStResult fbdResult = fbdToSt(elems, context);
            result.boolTemps << fbdResult.boolTemps;
            result.edgeTemps << fbdResult.edgeTemps;
            for (const QString& ln : fbdResult.lines)
                result.lines << "  " + ln;
        } else {
            QDomElement stEl = fc(body, "ST");
            QDomElement ilEl = fc(body, "IL");
            QDomElement sfcEl = fc(body, "SFC");
            if (!stEl.isNull()) {
                for (const QString& ln : cdata(stEl).split('\n'))
                    result.lines << "    " + ln;
            } else if (!ilEl.isNull()) {
                for (const QString& ln : cdata(ilEl).split('\n'))
                    result.lines << "    " + ln;
            } else if (!sfcEl.isNull()) {
                for (const QString& ln : sfcToText(sfcEl, context, {}, &result.boolTemps))
                    result.lines << "  " + ln;
            }
        }

        result.lines << "  END_ACTION";
        result.lines << "";
    }

    return result;
}

static QString firstAssignmentExpression(const QStringList& lines, const QString& preferredTarget)
{
    QString fallback;
    for (QString line : lines) {
        line = line.trimmed();
        if (!line.endsWith(';')) continue;
        line.chop(1);
        const int assignPos = line.indexOf(":=");
        if (assignPos < 0) continue;

        const QString target = line.left(assignPos).trimmed();
        const QString expr = line.mid(assignPos + 2).trimmed();
        if (expr.isEmpty()) continue;
        if (!preferredTarget.isEmpty() && target == preferredTarget)
            return expr;
        if (fallback.isEmpty())
            fallback = expr;
    }
    return fallback;
}

static QMap<QString, QString> namedTransitionExpressions(const QDomElement& pouEl, GraphCompiler::Context& context)
{
    QMap<QString, QString> result;
    QDomElement transitionsEl = fc(pouEl, "transitions");
    if (transitionsEl.isNull()) return result;

    for (const QDomElement& transitionEl : ch(transitionsEl, "transition")) {
        const QString name = transitionEl.attribute("name").trimmed();
        if (name.isEmpty()) continue;

        QDomElement body = fc(transitionEl, "body");
        if (body.isNull()) continue;

        QDomElement stEl = fc(body, "ST");
        if (!stEl.isNull()) {
            const QString expr = cdata(stEl).trimmed();
            if (!expr.isEmpty())
                result[name] = expr;
            continue;
        }

        QDomElement fbdEl = fc(body, "FBD");
        if (fbdEl.isNull()) fbdEl = fc(body, "LD");
        if (!fbdEl.isNull()) {
            auto elems = parseFbd(fbdEl);
            FbdStResult fbdResult = fbdToSt(elems, context, true);
            if (!fbdResult.boolTemps.isEmpty() || !fbdResult.edgeTemps.isEmpty())
                throw QString("Transition %1: stateful graphical expression is not supported").arg(name);
            const QString expr = firstAssignmentExpression(fbdResult.lines, name);
            if (!expr.isEmpty())
                result[name] = expr;
        }
    }

    return result;
}

// ───────────────────────────────────────────────────────────────────────────
// 生成单个 POU 的 ST 文本
// ───────────────────────────────────────────────────────────────────────────
static QStringList convertPou(const QDomElement& pouEl)
{
    QStringList out;
    const QString name    = pouEl.attribute("name");
    const QString pouType = pouEl.attribute("pouType");
    auto context = GraphCompiler::contextFor(pouEl);

    QDomElement iface = fc(pouEl, "interface");
    QDomElement body = fc(pouEl, "body");

    QDomElement fbdEl = fc(body, "FBD");
    if (fbdEl.isNull()) fbdEl = fc(body, "LD");
    FbdStResult fbdResult;
    bool hasFbdBody = !fbdEl.isNull();
    if (hasFbdBody) {
        auto elems = parseFbd(fbdEl);
        fbdResult = fbdToSt(elems, context);
    }
    ActionStResult actionResult = convertPouActions(pouEl, context);
    QMap<QString, QString> transitionExprs = namedTransitionExpressions(pouEl, context);
    QDomElement sfcEl = fc(body, "SFC");
    QStringList sfcLines;
    QStringList sfcBoolTemps;
    if (!sfcEl.isNull())
        sfcLines = sfcToText(sfcEl, context, transitionExprs, &sfcBoolTemps);

    // ── 头部关键字 ────────────────────────────────────────
    QString keyword, endKeyword;
    if (pouType == "function") {
        QDomElement ret = fc(iface, "returnType");
        QString retType = itype(ret);
        keyword    = QString("FUNCTION %1 : %2").arg(name, retType);
        endKeyword = "END_FUNCTION";
    } else if (pouType == "functionBlock") {
        keyword    = QString("FUNCTION_BLOCK %1").arg(name);
        endKeyword = "END_FUNCTION_BLOCK";
    } else {
        keyword    = QString("PROGRAM %1").arg(name);
        endKeyword = "END_PROGRAM";
    }

    out << keyword;

    // ── 变量声明 ──────────────────────────────────────────
    for (const auto& pair : {qMakePair(QString("inputVars"), QString("VAR_INPUT")),
            qMakePair(QString("outputVars"), QString("VAR_OUTPUT")),
            qMakePair(QString("inOutVars"), QString("VAR_IN_OUT")),
            qMakePair(QString("localVars"), QString("VAR")),
            qMakePair(QString("tempVars"), QString("VAR_TEMP"))})
        for (const auto& group : ch(iface, pair.first)) emitVarBlock(group, pair.second, out);
    if (!ch(iface, "globalVars").isEmpty())
        throw QString("POU-level globalVars are unsupported; declare globals in a configuration/resource");
    QStringList tempNames = fbdResult.boolTemps;
    for (const QString& tempName : actionResult.boolTemps)
        if (!tempNames.contains(tempName))
            tempNames << tempName;
    for (const QString& tempName : sfcBoolTemps)
        if (!tempNames.contains(tempName))
            tempNames << tempName;
    for (const QString& edgeName : fbdResult.edgeTemps)
        if (!tempNames.contains(edgeName))
            tempNames << edgeName;
    for (const QString& edgeName : actionResult.edgeTemps)
        if (!tempNames.contains(edgeName))
            tempNames << edgeName;
    emitBoolTemps(tempNames, out);
    if (!context.temporaries.isEmpty()) {
        out << "VAR";
        for (auto it = context.temporaries.cbegin(); it != context.temporaries.cend(); ++it)
            out << generatedVar(it.key(), it.value());
        out << "END_VAR";
    }
    for (const auto& group : ch(iface, "externalVars")) emitVarBlock(group, "VAR_EXTERNAL", out);

    // ── 程序体 ────────────────────────────────────────────
    // ST
    QDomElement stEl = fc(body, "ST");
    if (!stEl.isNull()) {
        QString code = cdata(stEl);
        if (g_graphLocations) out << "  (* TIZI_ST_BODY *)";
        for (const QString& ln : code.split('\n'))
            out << "  " + ln;
        for (const QString& ln : actionResult.lines)
            out << ln;
        out << endKeyword;
        out << "";
        return out;
    }

    // IL
    QDomElement ilEl = fc(body, "IL");
    if (!ilEl.isNull()) {
        QString code = cdata(ilEl);
        if (g_graphLocations) out << "  (* TIZI_ST_BODY *)";
        for (const QString& ln : code.split('\n'))
            out << "  " + ln;
        for (const QString& ln : actionResult.lines)
            out << ln;
        out << endKeyword;
        out << "";
        return out;
    }

    // SFC
    if (!sfcEl.isNull()) {
        for (const QString& ln : sfcLines)
            out << "  " + ln;
        for (const QString& ln : actionResult.lines)
            out << ln;
        out << endKeyword;
        out << "";
        return out;
    }

    // FBD / LD（统一处理）
    if (hasFbdBody) {
        for (const QString& ln : fbdResult.lines)
            out << ln;
        for (const QString& ln : actionResult.lines)
            out << ln;
        out << endKeyword;
        out << "";
        return out;
    }

    out << "  (* Unsupported body language *)";
    for (const QString& ln : actionResult.lines)
        out << ln;
    out << endKeyword;
    out << "";
    return out;
}

static void emitNativeVarBlock(const QList<QDomElement>& vars,
                               const QString& keyword,
                               QStringList& out)
{
    QString activeQualifier;
    bool opened = false, located = false;
    for (const QDomElement& v : vars) {
        try {
            const auto qualifier = declarationQualifier(v.attribute("qualifier"), keyword);
            const bool nextLocated = !v.attribute("address").trimmed().isEmpty();
            if (!opened || qualifier != activeQualifier || located != nextLocated) {
                if (opened) out << "END_VAR";
                out << keyword + qualifier; activeQualifier = qualifier; opened = true;
                located = nextLocated;
            }
            QString init;
            if (!v.attribute("init").trimmed().isEmpty()) init = " := " + v.attribute("init").trimmed();
            out << QString("  %1 : %2%3;").arg(
                locatedName(v.attribute("name"), v.attribute("address"), keyword),
                IecType::normalized(v.attribute("type", "BOOL")), init);
        } catch (const QString& error) {
            throw QString("Variable %1: %2").arg(v.attribute("name"), error);
        }
    }
    if (opened) out << "END_VAR";
}

static QString nativePouType(const QString& value)
{
    const QString t = value.trimmed();
    if (t.compare("function", Qt::CaseInsensitive) == 0) return "function";
    if (t.compare("program", Qt::CaseInsensitive) == 0) return "program";
    return "functionBlock";
}

static QStringList convertNativePou(const QDomElement& pouEl)
{
    QStringList out;
    const QString name = pouEl.attribute("name");
    const QString pouType = nativePouType(pouEl.attribute("type"));
    auto context = GraphCompiler::contextFor(pouEl);

    QString keyword, endKeyword;
    if (pouType == "function") {
        const auto ret = IecType::normalized(pouEl.attribute("returnType", "BOOL"));
        keyword = QString("FUNCTION %1 : %2").arg(name, ret);
        endKeyword = "END_FUNCTION";
    } else if (pouType == "program") {
        keyword = QString("PROGRAM %1").arg(name);
        endKeyword = "END_PROGRAM";
    } else {
        keyword = QString("FUNCTION_BLOCK %1").arg(name);
        endKeyword = "END_FUNCTION_BLOCK";
    }
    out << keyword;

    QList<QDomElement> inputVars, outputVars, inOutVars, localVars, externalVars, tempVars;
    QDomElement varsEl = pouEl.firstChildElement("variables");
    for (QDomElement v = varsEl.firstChildElement("var");
         !v.isNull(); v = v.nextSiblingElement("var"))
    {
        if (pouType == "function" && (v.attribute("qualifier").contains("RETAIN", Qt::CaseInsensitive) || !v.attribute("address").isEmpty()))
            throw QString("FUNCTION declarations cannot retain state or use AT locations");
        const QString cls = v.attribute("class").trimmed();
        if (cls.compare("Input", Qt::CaseInsensitive) == 0) inputVars << v;
        else if (cls.compare("Output", Qt::CaseInsensitive) == 0) outputVars << v;
        else if (cls.compare("InOut", Qt::CaseInsensitive) == 0) inOutVars << v;
        else if (cls.compare("External", Qt::CaseInsensitive) == 0) externalVars << v;
        else if (cls.compare("Temp", Qt::CaseInsensitive) == 0) tempVars << v;
        else if (cls.compare("Local", Qt::CaseInsensitive) == 0 || cls.isEmpty()) localVars << v;
        else throw QString("Unsupported native variable class: %1").arg(cls);
    }

    QDomElement graphEl = pouEl.firstChildElement("graphical");
    FbdStResult fbdResult;
    bool hasGraphBody = false;
    if (!graphEl.isNull()) {
        QString graph = graphEl.text();
        int nl = graph.indexOf('\n');
        QString bodyXml = (nl >= 0) ? graph.mid(nl + 1) : graph;
        QDomDocument bodyDoc;
        if (!bodyDoc.setContent(bodyXml)) throw QString("Invalid graphical XML");
        {
            QDomElement body = bodyDoc.documentElement();
            if (elemName(body) == "FBD" || elemName(body) == "LD") {
                auto elems = parseFbd(body);
                fbdResult = fbdToSt(elems, context);
                hasGraphBody = true;
            } else if (elemName(body) == "SFC") {
                hasGraphBody = true;
                fbdResult.lines = sfcToText(body, context, {}, &fbdResult.boolTemps);
            } else throw QString("Unsupported graphical language %1").arg(elemName(body));
        }
    }

    emitNativeVarBlock(inputVars, "VAR_INPUT", out);
    emitNativeVarBlock(outputVars, "VAR_OUTPUT", out);
    emitNativeVarBlock(inOutVars, "VAR_IN_OUT", out);
    emitNativeVarBlock(localVars, "VAR", out);
    emitNativeVarBlock(tempVars, "VAR_TEMP", out);
    QStringList tempNames = fbdResult.boolTemps;
    for (const QString& edgeName : fbdResult.edgeTemps)
        if (!tempNames.contains(edgeName))
            tempNames << edgeName;
    emitBoolTemps(tempNames, out);
    if (!context.temporaries.isEmpty()) {
        out << "VAR";
        for (auto it = context.temporaries.cbegin(); it != context.temporaries.cend(); ++it)
            out << generatedVar(it.key(), it.value());
        out << "END_VAR";
    }
    emitNativeVarBlock(externalVars, "VAR_EXTERNAL", out);

    if (hasGraphBody) {
        for (const QString& ln : fbdResult.lines)
            out << ln;
    } else {
        const QString code = pouEl.firstChildElement("code").text();
        if (g_graphLocations) out << "  (* TIZI_ST_BODY *)";
        for (const QString& ln : code.split('\n'))
            out << "  " + ln;
    }

    out << endKeyword;
    out << "";
    return out;
}

// matiec requires a named function return type. Intern each inline return
// array once and reuse its name for matching declarations in this private
// compilation DOM. The project XML saved by the editor remains unchanged.
static QStringList prepareTypes(QDomElement root, bool native)
{
    auto doc = root.ownerDocument();
    auto types = native ? root : fc(root, "types");
    auto declarations = fc(types, "dataTypes");
    QSet<QString> reserved;
    QMap<QString, QString> arrays;
    const auto pous = root.elementsByTagName("pou");
    for (int i = 0; i < pous.size(); ++i) {
        auto pou = pous.at(i).toElement();
        reserved.insert(pou.attribute("name").toUpper());
        if (pou.attribute(native ? "type" : "pouType").compare("function", Qt::CaseInsensitive)) continue;
        const auto ret = fc(fc(pou,"interface"),"returnType");
        if (native ? !pou.attribute("returnType").trimmed().startsWith("ARRAY", Qt::CaseInsensitive)
                   : elemName(ret.firstChildElement()) != "array") continue;
        const auto type = native ? IecType::normalized(pou.attribute("returnType")) : itype(ret);
        if (type.startsWith("ARRAY [")) arrays.insert(type.toUpper(), {});
    }
    if (!arrays.isEmpty()) {
        if (declarations.isNull()) {
            declarations = doc.createElement("dataTypes");
            types.appendChild(declarations);
        }
        for (const auto& tag : {"variable", "var", "dataType"}) {
            const auto nodes = root.elementsByTagName(tag);
            for (int i = 0; i < nodes.size(); ++i)
                reserved.insert(nodes.at(i).toElement().attribute("name").toUpper());
        }
        int n = 0;
        for (auto it = arrays.begin(); it != arrays.end(); ++it) {
            do { it.value() = QString("TIZI_ARRAY%1").arg(++n); } while (reserved.contains(it.value()));
            auto definition = doc.createElement("dataType");
            definition.setAttribute("name", it.value());
            auto base = doc.createElement("baseType");
            base.appendChild(IecType::toXml(doc, it.key()));
            definition.appendChild(base);
            declarations.appendChild(definition);
        }
        if (native) {
            for (const auto& tag : {QString("var"), QString("pou")}) {
                const auto key = tag == "var" ? "type" : "returnType";
                const auto nodes = root.elementsByTagName(tag);
                for (int i = 0; i < nodes.size(); ++i) {
                    auto node = nodes.at(i).toElement();
                    const auto raw = node.attribute(key).trimmed();
                    if (!raw.startsWith("ARRAY", Qt::CaseInsensitive)) continue;
                    const auto alias = arrays.value(IecType::normalized(raw).toUpper());
                    if (!alias.isEmpty()) node.setAttribute(key, alias);
                }
            }
        } else {
            for (const auto& tag : {"returnType", "type"}) {
                const auto nodes = root.elementsByTagName(tag);
                QList<QDomElement> refs;
                for (int i = 0; i < nodes.size(); ++i) refs << nodes.at(i).toElement();
                for (auto node : refs) {
                    if (elemName(node.firstChildElement()) != "array") continue;
                    const auto alias = arrays.value(itype(node).toUpper());
                    if (!alias.isEmpty()) node.replaceChild(IecType::toXml(doc, alias), node.firstChildElement());
                }
            }
        }
    }

    QMap<QString, QDomElement> definitions;
    for (const auto& def : ch(declarations, "dataType")) {
        const auto key = def.attribute("name").toUpper();
        if (key.isEmpty() || definitions.contains(key)) throw QString("Missing or duplicate data type %1").arg(key);
        definitions[key] = def;
    }
    if (definitions.isEmpty()) return {};
    QStringList result{"TYPE"};
    QSet<QString> active, done;
    auto initializer = [](const QDomElement& e) -> QString {
        const auto initial = fc(e, "initialValue");
        if (initial.isNull()) return {};
        const auto simple = initial.firstChildElement();
        if (elemName(simple) != "simpleValue" || !simple.nextSiblingElement().isNull())
            throw QString("Unsupported compound initial value on %1").arg(e.attribute("name"));
        return " := " + simple.attribute("value");
    };
    std::function<void(const QString&)> declare = [&](const QString& key) {
        if (done.contains(key)) return;
        if (active.contains(key)) throw QString("Recursive data type %1").arg(key);
        active.insert(key);
        const auto def = definitions.value(key);
        const auto base = fc(def, "baseType");
        const auto dependencies = base.elementsByTagName("derived");
        for (int i = 0; i < dependencies.size(); ++i) {
            const auto dep = dependencies.at(i).toElement().attribute("name").toUpper();
            if (definitions.contains(dep)) declare(dep);
        }
        auto type = QString("  %1 : ").arg(def.attribute("name"));
        const auto record = fc(base, "struct");
        const auto enumeration = fc(base, "enum");
        if (!enumeration.isNull()) {
            QStringList names;
            QSet<QString> seen;
            for (const auto& item : ch(fc(enumeration, "values"), "value")) {
                const auto member = item.attribute("name").trimmed();
                if (member.isEmpty() || seen.contains(member.toUpper()) || item.hasAttribute("value"))
                    throw QString("Invalid enum member %1 in %2").arg(member, key);
                names << member;
                seen.insert(member.toUpper());
            }
            if (names.isEmpty()) throw QString("Empty enum %1").arg(key);
            type += "(" + names.join(", ") + ")";
        } else if (!record.isNull()) {
            type += "STRUCT\n";
            for (const auto& field : ch(record, "variable"))
                type += QString("    %1 : %2%3;\n").arg(field.attribute("name"), itype(fc(field, "type")), initializer(field));
            type += "  END_STRUCT";
        } else type += itype(base);
        result << type + initializer(def) + ";";
        active.remove(key);
        done.insert(key);
    };
    for (const auto& key : definitions.keys()) declare(key);
    result << "END_TYPE" << "";
    return result;
}

// Native projects have no PLCopen resource. In UCODE each PROGRAM has
// its own cyclic binding. Preserve the historical first binding and names.
static QStringList defaultConfiguration(const QList<QDomElement>& programs)
{
    if (programs.isEmpty()) return {};
    QStringList tasks, bindings;
    for (int i = 0; i < programs.size(); ++i) {
        const auto& program = programs[i];
        const auto suffix = i ? QString::number(i + 1) : QString();
        const int period = g_graphLocations ? program.attribute("taskPeriodMs", "10").toInt() : 10;
        const int priority = g_graphLocations ? program.attribute("taskPriority", "0").toInt() : 0;
        if (period < 1 || period > 65535 || priority < 0 || priority > 65535)
            throw QString("POU %1: invalid task period or priority").arg(program.attribute("name"));
        tasks << QString("    TASK main_task%1(INTERVAL := T#%2ms, PRIORITY := %3);")
                     .arg(suffix).arg(period).arg(priority);
        bindings << QString("    PROGRAM main_instance%1 WITH main_task%1 : %2;")
                        .arg(suffix, program.attribute("name"));
        if (!g_graphLocations) break;
    }
    return QStringList{"CONFIGURATION config", "  RESOURCE resource1 ON PLC"}
        << tasks << bindings << "  END_RESOURCE" << "END_CONFIGURATION" << "";
}

static QStringList explicitConfigurations(const QDomElement& configs)
{
    QStringList out;
    // ── CONFIGURATION 块 ──────────────────────────────────────────────────
    // VAR_GLOBAL 必须在 CONFIGURATION 内，不能出现在顶层
    for (const QDomElement& cfg : ch(configs, "configuration")) {
        out << QString("CONFIGURATION %1").arg(cfg.attribute("name", "config"));

        // 配置层全局变量
        for (const QDomElement& gv : ch(cfg, "globalVars")) {
            emitVarBlock(gv, "VAR_GLOBAL", out, "  ");
        }

        // RESOURCE 块
        for (const QDomElement& res : ch(cfg, "resource")) {
            out << QString("  RESOURCE %1 ON PLC").arg(res.attribute("name", "resource1"));

            // resource 层全局变量
            for (const QDomElement& gv : ch(res, "globalVars")) {
                emitVarBlock(gv, "VAR_GLOBAL", out, "    ");
            }

            QStringList taskBindings;
            // TASK 声明 + 关联的 PROGRAM 实例
            for (const QDomElement& task : ch(res, "task")) {

                const QString taskName = task.attribute("name");
                const QString interval = task.attribute("interval", "T#10ms");
                const QString priority = task.attribute("priority", "0");
                QString trigger = "INTERVAL := " + interval;
                if (task.hasAttribute("single")) trigger = "SINGLE := " + task.attribute("single");
                if (task.attribute("startup") == "true") trigger = "STARTUP := TRUE";
                const auto watchdog = task.hasAttribute("watchdog") ? ", WATCHDOG := " + task.attribute("watchdog") : QString();
                if (!g_graphLocations && (task.hasAttribute("startup") || !watchdog.isEmpty()))
                    throw QString("STARTUP and WATCHDOG require UCODE");
                out << QString("    TASK %1(%2, PRIORITY := %3%4);").arg(taskName, trigger, priority, watchdog);
                for (const QDomElement& pi : ch(task, "pouInstance")) {
                    taskBindings << QString("    PROGRAM %1 WITH %2 : %3;")
                           .arg(pi.attribute("name"), taskName,
                                pi.attribute("typeName"));
                }
            }

            out << taskBindings;
            // 直接挂在 resource 下的 pouInstance（无 task）
            for (const QDomElement& pi : ch(res, "pouInstance")) {
                out << QString("    PROGRAM %1 : %2;")
                       .arg(pi.attribute("name"), pi.attribute("typeName"));
            }

            out << "  END_RESOURCE";
        }

        out << "END_CONFIGURATION";
        out << "";
    }

    return out;
}

static QString doConvertNative(const QDomElement& root)
{
    QStringList out;
    out << "(* Generated by TiZi StGenerator - IEC 61131-3 Structured Text *)";
    out << "";

    out << prepareTypes(root, true);
    QDomNodeList pouNodes = root.elementsByTagName("pou");
    QList<QDomElement> programs;
    for (int i = 0; i < pouNodes.count(); ++i) {
        QDomElement pou = pouNodes.at(i).toElement();
        if (pou.isNull()) continue;
        const QString pouType = nativePouType(pou.attribute("type"));
        if (pouType == "program") programs << pou;
        out << QString("(* %1 : %2 *)")
               .arg(pou.attribute("name"), pouType);
        try { out << convertNativePou(pou); }
        catch (const QString& error) { throw QString("POU %1: %2").arg(pou.attribute("name"), error); }
    }

    const auto configs = fc(root, "configurations");
    out << (ch(configs, "configuration").isEmpty() ? defaultConfiguration(programs)
                                                   : explicitConfigurations(configs));

    g_lastError.clear();
    return out.join('\n');
}

// ───────────────────────────────────────────────────────────────────────────
// 主转换函数
// ───────────────────────────────────────────────────────────────────────────
static QString doConvert(const QString& xmlContent)
{
    QDomDocument doc;
    QString errMsg; int errLine = 0, errCol = 0;
    if (!doc.setContent(xmlContent, true, &errMsg, &errLine, &errCol)) {
        g_lastError = QString("XML parse error at line %1, col %2: %3")
                      .arg(errLine).arg(errCol).arg(errMsg);
        return {};
    }

    QDomElement root = doc.documentElement();
    if (elemName(root) == "TiZiProject") {
        return doConvertNative(root);
    }
    if (elemName(root) != "project") {
        g_lastError = "Root element is not <project>";
        return {};
    }

    QStringList out;
    out << "(* Generated by TiZi StGenerator - IEC 61131-3 Structured Text *)";
    out << "";

    QDomElement insts   = fc(root, "instances");
    QDomElement configs = fc(insts, "configurations");

    // ── POU 定义（必须在 CONFIGURATION 块之前）────────────────────────────
    QDomElement types = fc(root, "types");
    out << prepareTypes(root, false);
    QDomElement pous  = fc(types, "pous");
    for (const QDomElement& pou : ch(pous, "pou")) {
        out << QString("(* %1 : %2 *)")
               .arg(pou.attribute("name"), pou.attribute("pouType"));
        try { out << convertPou(pou); }
        catch (const QString& error) { throw QString("POU %1: %2").arg(pou.attribute("name"), error); }
    }

    out << explicitConfigurations(configs);

    // ── 没有 CONFIGURATION 但有 PROGRAM POU：生成最小默认配置 ────────────
    if (ch(configs, "configuration").isEmpty()) {
        QList<QDomElement> programs;
        for (const auto& pou : ch(pous, "pou"))
            if (pou.attribute("pouType") == "program") programs << pou;
        out << defaultConfiguration(programs);
    }

    g_lastError.clear();
    return out.join('\n');
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════════
// Public API
// ═══════════════════════════════════════════════════════════════════════════

QString StGenerator::fromFile(const QString& filePath)
{
    QFile f(filePath);
    if (!f.open(QFile::ReadOnly | QFile::Text)) {
        g_lastError = "Cannot open file: " + filePath;
        return {};
    }
    return fromXml(QString::fromUtf8(f.readAll()));
}

QString StGenerator::fromXml(const QString& xml, bool debug, bool graphLocations)
{
    g_debug=debug;
    g_graphLocations=graphLocations;
    g_lastError.clear();
    try { return doConvert(xml); }
    catch (const QString& error) { g_lastError = error; return {}; }
}

QString StGenerator::lastError()
{
    return g_lastError;
}

QString StGenerator::forMatiec(const QString& source)
{
    // The bundled iec2c emits do {...} while (condition) for REPEAT UNTIL.
    // Use a post-body EXIT so true terminates the loop on all toolchains.
    if (!source.contains("REPEAT", Qt::CaseInsensitive)) return source;
    QString result;
    QList<bool> seenUntil;
    qsizetype copied = 0;
    const QStringView text(source);
    for (qsizetype i = 0; i < text.size();) {
        const QChar c = text[i];
        if (c == '\'' || c == '"') {
            ++i;
            while (i < text.size()) {
                const auto ch = text[i++];
                if (ch == c) break;
                if (ch == '$' && i < text.size()) ++i;
            }
        } else if (text.mid(i, 2) == u"//") {
            while (i < text.size() && text[i] != '\n') ++i;
        } else if (text.mid(i, 2) == u"(*") {
            i += 2;
            int depth = 1;
            while (i < text.size() && depth) {
                if (text.mid(i, 2) == u"(*") { ++depth; i += 2; }
                else if (text.mid(i, 2) == u"*)") { --depth; i += 2; }
                else ++i;
            }
        } else if (c == '{') {
            while (i < text.size() && text[i] != '}') ++i;
            if (i < text.size()) ++i;
        } else if (c.isLetterOrNumber() || c == '_') {
            const auto start = i++;
            while (i < text.size() && (text[i].isLetterOrNumber() || text[i] == '_')) ++i;
            const auto word = text.mid(start, i - start);
            QStringView replacement;
            if (!word.compare(u"REPEAT", Qt::CaseInsensitive)) {
                seenUntil.append(false);
                replacement = u"WHILE TRUE DO";
            } else if (!word.compare(u"UNTIL", Qt::CaseInsensitive)) {
                if (seenUntil.isEmpty() || seenUntil.last()) return source;
                seenUntil.last() = true;
                replacement = u"IF";
            } else if (!word.compare(u"END_REPEAT", Qt::CaseInsensitive)) {
                if (seenUntil.isEmpty() || !seenUntil.takeLast()) return source;
                replacement = u"THEN EXIT; END_IF; END_WHILE";
            } else continue;
            result += text.mid(copied, start - copied);
            result += replacement;
            copied = i;
        } else ++i;
    }
    if (!seenUntil.isEmpty() || !copied) return source;
    result += text.mid(copied);
    return result;
}
