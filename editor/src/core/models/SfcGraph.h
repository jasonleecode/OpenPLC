#pragma once
#include <QDomElement>
#include <QMap>
#include <QSet>
#include <QRegularExpression>

namespace SfcGraph {
inline bool initialStep(const QDomElement& step) {
    const auto value = step.attribute("initialStep");
    return value == "true" || value == "1";
}
inline bool branch(const QString& tag) { return tag.endsWith("Divergence") || tag.endsWith("Convergence"); }
inline bool node(const QString& tag) { return tag=="step" || tag=="transition" || tag=="jumpStep" || tag=="actionBlock" || branch(tag); }
inline bool allowed(const QString& source,const QString& target) {
    if(target=="actionBlock") return source=="step";
    if(source=="step") return QStringList{"transition","selectionDivergence","simultaneousConvergence"}.contains(target);
    if(source=="transition") return QStringList{"step","jumpStep","selectionConvergence","simultaneousDivergence"}.contains(target);
    if(source=="selectionDivergence") return target=="transition" || target==source;
    if(source=="selectionConvergence") return target=="step" || target=="jumpStep" || target==source;
    if(source=="simultaneousDivergence") return target=="step" || target==source;
    if(source=="simultaneousConvergence") return target=="transition" || target==source;
    return false;
}
inline void validate(const QDomElement& body) {
    QMap<int,QDomElement> nodes; QSet<QString> names; int initial=0;
    const QRegularExpression identifier("^[A-Za-z_][A-Za-z0-9_]*$");
    for(auto e=body.firstChildElement();!e.isNull();e=e.nextSiblingElement()) {
        if(!node(e.tagName())) continue;
        bool ok=false; const int id=e.attribute("localId").toInt(&ok);
        if(!ok || id<0 || nodes.contains(id)) throw QString("SFC: invalid/duplicate localId %1").arg(e.attribute("localId"));
        nodes[id]=e;
        if(e.tagName()=="transition") {
            bool valid=false; const int priority=e.attribute("priority","0").toInt(&valid);
            if(!valid || priority<0 || priority>65535) throw QString("SFC transition %1: invalid priority").arg(id);
        }
        if(e.tagName()=="step") {
            const auto name=e.attribute("name");
            if(!identifier.match(name).hasMatch() || names.contains(name.toUpper())) throw QString("SFC step %1: invalid/duplicate name %2").arg(id).arg(name);
            names.insert(name.toUpper()); if(initialStep(e)) ++initial;
        }
    }
    if(!initial) throw QString("SFC: at least one initial step is required");
    QMap<int,int> inputs,outputs;
    for(auto it=nodes.cbegin();it!=nodes.cend();++it) {
        const auto e=it.value(); const int id=it.key(); const auto tag=e.tagName();
        if(tag=="jumpStep" && !names.contains(e.attribute("targetName").toUpper())) throw QString("SFC jump %1: target step %2 not found").arg(id).arg(e.attribute("targetName"));
        for(auto cp=e.firstChildElement("connectionPointIn");!cp.isNull();cp=cp.nextSiblingElement("connectionPointIn")) {
            int atPort=0;
            for(auto c=cp.firstChildElement("connection");!c.isNull();c=c.nextSiblingElement("connection")) {
                bool ok=false; int src=c.attribute("refLocalId").toInt(&ok);
                if(!ok || !nodes.contains(src)) throw QString("SFC element %1: source %2 not found").arg(id).arg(c.attribute("refLocalId"));
                if(!allowed(nodes[src].tagName(),tag)) throw QString("SFC: invalid flow %1 (%2) -> %3 (%4)").arg(src).arg(nodes[src].tagName()).arg(id).arg(tag);
                ++atPort; ++inputs[id]; if(tag!="actionBlock") ++outputs[src];
            }
            if(atPort>1) throw QString("SFC element %1: use a convergence for multiple incoming flows").arg(id);
        }
    }
    for(auto it=nodes.cbegin();it!=nodes.cend();++it) {
        const auto tag=it.value().tagName(); const int id=it.key(); const bool start=tag=="step" && initialStep(it.value());
        if(inputs[id]==0 && !start) throw QString("SFC element %1: missing incoming connection").arg(id);
        if(!tag.endsWith("Convergence") && inputs[id]>1) throw QString("SFC element %1: multiple incoming connections require convergence").arg(id);
        if(tag.endsWith("Convergence") && inputs[id]<2) throw QString("SFC convergence %1: at least two connected branches required").arg(id);
        if(tag.endsWith("Divergence") && outputs[id]<2) throw QString("SFC divergence %1: at least two connected branches required").arg(id);
        if(tag!="step" && tag!="jumpStep" && tag!="actionBlock" && outputs[id]==0) throw QString("SFC element %1: missing outgoing connection").arg(id);
        if(!tag.endsWith("Divergence") && outputs[id]>1) throw QString("SFC element %1: multiple outgoing flows require divergence").arg(id);
    }
}
} // namespace SfcGraph
