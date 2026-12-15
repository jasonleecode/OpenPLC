#include "WireGeometry.h"
#include "PlcOpenViewer.h"
#include "../items/ContactItem.h"
#include "../items/CoilItem.h"
#include "../items/FunctionBlockItem.h"
#include "../items/VarBoxItem.h"
#include "../items/ConnectorItem.h"
#include "../items/SfcItem.h"
#include <QGraphicsRectItem>
#include <QSet>

namespace {
constexpr qreal scale = 2.0;
QDomElement child(QDomDocument& doc, QDomElement parent, const QString& tag)
{
    auto e = parent.firstChildElement(tag);
    if (e.isNull()) { e = doc.createElement(tag); parent.appendChild(e); }
    return e;
}
void text(QDomDocument& doc, QDomElement parent, const QString& tag, const QString& value)
{
    auto e = child(doc, parent, tag);
    while (!e.firstChild().isNull()) e.removeChild(e.firstChild());
    e.appendChild(doc.createTextNode(value));
}
void point(QDomDocument& doc, QDomElement parent, const QString& tag, QPointF p)
{
    auto e = child(doc, parent, tag);
    e.setAttribute("x", QString::number(p.x() / scale, 'g', 12));
    e.setAttribute("y", QString::number(p.y() / scale, 'g', 12));
}
void removeConnections(QDomElement cp)
{
    for (auto c = cp.firstChildElement("connection"); !c.isNull();) {
        auto next = c.nextSiblingElement("connection"); cp.removeChild(c); c = next;
    }
}
QDomElement port(QDomDocument& doc, QDomElement block, const QString& group, const QString& name)
{
    auto list = child(doc, block, group);
    for (auto v = list.firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable"))
        if (v.attribute("formalParameter") == name) return v;
    auto v = doc.createElement("variable"); v.setAttribute("formalParameter", name); list.appendChild(v);
    return v;
}
}

QString PlcOpenViewer::toXmlString()
{
    if (m_readOnly) return m_unparsedBody;
    if (m_bodyLanguage.isEmpty()) return {};
    // Never mutate the imported snapshot: undo can restore a previously deleted
    // item, including its unexposed PLCopen attributes and extension nodes.
    return m_bodyLanguage + "\n" + buildBodyFromScene().toString(2);
}

QDomDocument PlcOpenViewer::buildBodyFromScene() const
{
    auto doc = m_bodyDoc.cloneNode(true).toDocument();
    if (doc.documentElement().isNull()) doc.appendChild(doc.createElement(m_bodyLanguage));
    auto root = doc.documentElement();
    const QSet<QString> editable = {"block", "contact", "coil", "connector", "continuation", "inVariable", "outVariable",
        "inOutVariable", "leftPowerRail", "rightPowerRail", "step", "transition", "actionBlock", "jumpStep",
        "selectionDivergence", "selectionConvergence", "simultaneousDivergence", "simultaneousConvergence"};
    QHash<int, QDomElement> originals;
    QSet<int> removed;
    for (auto e = root.firstChildElement(); !e.isNull();) {
        auto next = e.nextSiblingElement();
        const int id = e.attribute("localId", "-1").toInt();
        if (editable.contains(e.tagName()) && !m_items.contains(id)) {
            removed.insert(id);
            root.removeChild(e);
        } else if (id >= 0) originals.insert(id, e);
        e = next;
    }
    QMap<int, QDomElement> elements;
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        auto* item = it.value();
        if (!item || item->scene() != this) continue;
        auto e = originals.value(it.key());
        QString tag;
        if (auto* sfc=dynamic_cast<SfcItem*>(item)) {
            tag=sfc->tag(); auto replacement=doc.importNode(sfc->element(),true).toElement();
            if(e.isNull()) root.appendChild(replacement); else root.replaceChild(replacement,e);
            e=replacement;
        } else if (dynamic_cast<ContactItem*>(item)) tag = "contact";
        else if (dynamic_cast<CoilItem*>(item)) tag = "coil";
        else if (dynamic_cast<FunctionBlockItem*>(item)) tag = "block";
        else if (auto* link = dynamic_cast<ConnectorItem*>(item))
            tag = link->isContinuation() ? "continuation" : "connector";
        else if (auto* v = dynamic_cast<VarBoxItem*>(item))
            tag = v->role() == VarBoxItem::InVar ? "inVariable" : v->role() == VarBoxItem::OutVar ? "outVariable" : "inOutVariable";
        else if (dynamic_cast<QGraphicsRectItem*>(item)) tag = e.isNull() ? "leftPowerRail" : e.tagName();
        else continue;
        if (e.isNull()) { e = doc.createElement(tag); root.appendChild(e); }
        e.setAttribute("localId", it.key());
        point(doc, e, "position", item->pos());
        if (!e.hasAttribute("width")) e.setAttribute("width",
            (dynamic_cast<FunctionBlockItem*>(item) ? FunctionBlockItem::BoxWidth : item->boundingRect().width()) / scale);
        if (!e.hasAttribute("height")) e.setAttribute("height", item->boundingRect().bottom() / scale);
        elements.insert(it.key(), e);

        auto setFlag = [](QDomElement node, const QString& key, bool value) {
            const auto before = node.attribute(key);
            if ((before == "true" || before == "1") != value) node.setAttribute(key, value ? "true" : "false");
        };
        auto simplePorts = [&](bool input, bool output) {
            if (input) {
                auto cp = child(doc, e, "connectionPointIn");
                removeConnections(cp);
                point(doc, cp, "relPosition", getInputPortScene(it.key(), {}) - item->pos());
            }
            if (output) point(doc, child(doc, e, "connectionPointOut"), "relPosition",
                              getOutputPortScene(it.key(), {}) - item->pos());
        };
        if (auto* sfc=dynamic_cast<SfcItem*>(item)) {
            for(auto cp=e.firstChildElement("connectionPointIn");!cp.isNull();cp=cp.nextSiblingElement("connectionPointIn")) removeConnections(cp);
            if(sfc->inputKeys().contains("condition")) removeConnections(e.firstChildElement("condition").firstChildElement("connectionPointIn"));
        } else if (auto* c = dynamic_cast<ContactItem*>(item)) {
            text(doc, e, "variable", c->tagName());
            e.setAttribute("negated", c->negated() ? "true" : "false");
            e.setAttribute("edge", c->edge());
            simplePorts(true, true);
        } else if (auto* c = dynamic_cast<CoilItem*>(item)) {
            text(doc, e, "variable", c->tagName());
            const auto& properties = c->properties();
            e.setAttribute("negated", properties.negated ? "true" : "false");
            if (properties.edge != "none" || e.hasAttribute("edge")) e.setAttribute("edge", properties.edge);
            e.setAttribute("storage", properties.storage);
            simplePorts(true, true);
        } else if (auto* link = dynamic_cast<ConnectorItem*>(item)) {
            e.setAttribute("name", link->name());
            simplePorts(!link->isContinuation(), link->isContinuation());
        } else if (auto* v = dynamic_cast<VarBoxItem*>(item)) {
            text(doc, e, "expression", v->expression());
            if (v->role() == VarBoxItem::InOutVar) {
                setFlag(e, "negatedIn", v->portNegated(true));
                setFlag(e, "negatedOut", v->portNegated(false));
            } else setFlag(e, "negated", v->portNegated(v->role() == VarBoxItem::OutVar));
            simplePorts(v->role() != VarBoxItem::InVar, v->role() != VarBoxItem::OutVar);
        } else if (auto* fb = dynamic_cast<FunctionBlockItem*>(item)) {
            e.setAttribute("typeName", fb->blockType());
            if (fb->m_hasXmlGeom && qAbs(e.attribute("height").toDouble()*scale-fb->m_xmlH)>.01)
                e.setAttribute("height",fb->m_xmlH/scale);
            if (fb->instanceName().isEmpty()) e.removeAttribute("instanceName");
            else e.setAttribute("instanceName", fb->instanceName());
            for (bool input : {true, false}) {
                const QString group = input ? "inputVariables" : "outputVariables";
                const QString cpTag = input ? "connectionPointIn" : "connectionPointOut";
                const int count = input ? fb->inputCount() : fb->outputCount();
                QSet<QString> names;
                for (int i = 0; i < count; ++i) {
                    const QString name = input ? fb->inputPortName(i) : fb->outputPortName(i);
                    const bool inOut = fb->isInOutPort(name);
                    if (!inOut) names.insert(name);
                    auto pin = port(doc, e, inOut ? "inOutVariables" : group, name);
                    if (!inOut) setFlag(pin, "negated", fb->portNegated(input, name));
                    auto cp = child(doc, pin, cpTag);
                    if (input) removeConnections(cp);
                    point(doc, cp, "relPosition", (input ? fb->inputPortPos(i) : fb->outputPortPos(i)) - item->pos());
                }
                auto list = child(doc, e, group);
                for (auto v = list.firstChildElement("variable"); !v.isNull();) {
                    auto next = v.nextSiblingElement("variable");
                    if (!names.contains(v.attribute("formalParameter"))) list.removeChild(v);
                    v = next;
                }
            }
        } else simplePorts(tag == "rightPowerRail", tag == "leftPowerRail");
    }

    for (const auto& c : m_connections) {
        if (!c.wire || c.wire->scene() != this || !elements.contains(c.dstId)) continue;
        auto destination = elements.value(c.dstId);
        if (auto* fb = dynamic_cast<FunctionBlockItem*>(m_items.value(c.dstId)))
            destination = port(doc, destination, fb->isInOutPort(c.dstParam) ? "inOutVariables" : "inputVariables", c.dstParam);
        QDomElement cp;
        if(dynamic_cast<SfcItem*>(m_items.value(c.dstId))) {
            if(c.dstParam=="condition") cp=child(doc,child(doc,destination,"condition"),"connectionPointIn");
            else {
                cp=destination.firstChildElement("connectionPointIn"); int n=c.dstParam.section(':',1).toInt();
                while(n-- > 0 && !cp.isNull()) cp=cp.nextSiblingElement("connectionPointIn");
            }
        } else cp=child(doc,destination,"connectionPointIn");
        if(cp.isNull()) continue;
        auto connection = c.sourceConnection.isNull() ? doc.createElement("connection")
            : doc.importNode(c.sourceConnection, true).toElement();
        connection.setAttribute("refLocalId", c.srcId);
        auto parameter=c.srcParam;
        if(auto* source=dynamic_cast<SfcItem*>(m_items.value(c.srcId))) parameter=source->portElement(c.srcParam,true).attribute("formalParameter");
        if(!parameter.isEmpty()) connection.setAttribute("formalParameter",parameter);
        else connection.removeAttribute("formalParameter");
        // Some imported nodes are not editable/rendered yet. Keep their original
        // connection and route rather than losing it when an unrelated item changes.
        if (!elements.contains(c.srcId) || getOutputPortScene(c.srcId, c.srcParam).x() < -1e8) {
            cp.appendChild(connection);
            continue;
        }
        for (auto p = connection.firstChildElement("position"); !p.isNull();) {
            auto next = p.nextSiblingElement("position"); connection.removeChild(p); p = next;
        }
        // PLCopen stores points destination to source; QPainterPath is source to destination.
        const auto& path = c.resolved;
        for (int i = path.elementCount() - 1; i >= 0; --i) {
            auto p = doc.createElement("position");
            p.setAttribute("x", QString::number(path.elementAt(i).x / scale, 'g', 12));
            p.setAttribute("y", QString::number(path.elementAt(i).y / scale, 'g', 12));
            connection.appendChild(p);
        }
        cp.appendChild(connection);
    }
    writeNetworkNotes(doc,elements);
    // Unrendered targets are retained, but must not reference a deleted editable item.
    if (removed.isEmpty()) return doc;
    const auto connections = root.elementsByTagName("connection");
    for (int i = connections.count() - 1; i >= 0; --i) {
        auto c = connections.at(i).toElement();
        const int source = c.attribute("refLocalId").toInt();
        if (removed.contains(source)) c.parentNode().removeChild(c);
    }
    return doc;
}
