#include "PlcOpenViewer.h"
#include "../items/BaseItem.h"
#include "../items/ConnectorItem.h"
#include <QApplication>
#include <QGraphicsPathItem>
#include <QInputDialog>
#include <QPainter>
#include <QUndoStack>
#include <algorithm>
#include <functional>

namespace {
constexpr auto noteId = "urn:tizi:network-note";

struct NoteCommand final : QUndoCommand {
    std::function<void(bool)> change;
    void redo() override { change(true); }
    void undo() override { change(false); }
};
}

const QList<PlcOpenViewer::Network>& PlcOpenViewer::networks() const
{
    if (!m_networksDirty) return m_networks;
    m_networksDirty=false;
    m_networks.clear();
    if (m_readOnly || (m_bodyLanguage!="LD" && m_bodyLanguage!="FBD")) return m_networks;

    // Power rails distribute power across independent rungs. Only logical
    // edges and matching connector names join the other components.
    QHash<int,int> parent;
    QHash<QString,int> links;
    auto root = [&](int id) {
        while (parent.value(id)!=id) {
            parent[id]=parent.value(parent.value(id));
            id=parent.value(id);
        }
        return id;
    };
    auto join = [&](int a, int b) {
        if (!parent.contains(a) || !parent.contains(b)) return;
        int x=root(a), y=root(b);
        if (x!=y) parent[qMax(x,y)]=qMin(x,y);
    };
    for (auto it=m_items.cbegin(); it!=m_items.cend(); ++it) {
        if (!dynamic_cast<BaseItem*>(it.value())) continue;
        const int id=it.key();
        parent.insert(id,id);
        if (auto* link=dynamic_cast<ConnectorItem*>(it.value())) {
            const auto key=link->name().trimmed().toUpper();
            if (key.isEmpty()) continue;
            if (links.contains(key)) join(id,links.value(key));
            else links.insert(key,id);
        }
    }
    for (const auto& c : m_connections)
        if (c.wire && c.wire->scene()==this) join(c.srcId,c.dstId);
    QHash<int,int> indices;
    for (auto it=m_items.cbegin(); it!=m_items.cend(); ++it) {
        if (!parent.contains(it.key())) continue;
        const auto group=root(it.key());
        if (!indices.contains(group)) {
            indices.insert(group,m_networks.size());
            m_networks.append(Network{});
        }
        auto& net=m_networks[indices.value(group)];
        net.members.append(it.key());
        net.bounds=net.bounds.united(it.value()->sceneBoundingRect());
        if (m_networkNotes.contains(it.key())) {
            if (!net.comment.isEmpty()) net.comment+='\n';
            net.comment+=m_networkNotes.value(it.key());
        }
    }
    std::sort(m_networks.begin(),m_networks.end(),[](const Network& a,const Network& b){
        if (a.bounds.top()!=b.bounds.top()) return a.bounds.top()<b.bounds.top();
        if (a.bounds.left()!=b.bounds.left()) return a.bounds.left()<b.bounds.left();
        return a.members.first()<b.members.first();
    });
    for (auto& net : m_networks) {
        const auto width = net.comment.isEmpty() ? 52. : qBound(100.,net.bounds.width(),340.);
        net.label=QRectF(net.bounds.left(),net.bounds.top()-26,width,21);
    }
    return m_networks;
}

void PlcOpenViewer::setNetworkComment(int index, const QString& comment)
{
    const auto& list=networks();
    if (index<0 || index>=list.size() || list[index].comment==comment) return;
    const auto ids=list[index].members;
    QMap<int,QString> before;
    for (int id : ids) if (m_networkNotes.contains(id)) before.insert(id,m_networkNotes[id]);
    auto* command=new NoteCommand;
    command->setText(tr("Edit network comment"));
    command->change=[this,ids,before,comment](bool forward) {
        for (int id : ids) m_networkNotes.remove(id);
        if (!forward) m_networkNotes.insert(before);
        else if (!comment.isEmpty()) m_networkNotes.insert(ids.first(),comment);
        m_networksDirty=true;
        update();
    };
    m_undoStack->push(command);
}

void PlcOpenViewer::editNetworkComment(int index)
{
    if (index<0 || index>=networks().size()) return;
    bool accepted=false;
    const auto text=QInputDialog::getMultiLineText(nullptr,tr("Network %1").arg(index+1),
        tr("Network comment"),networks()[index].comment,&accepted);
    if (accepted) setNetworkComment(index,text);
}

void PlcOpenViewer::paintNetworks(QPainter* painter, const QRectF& rect) const
{
    if (qAbs(painter->worldTransform().m11())<.32) return;
    painter->save();
    const auto& list=networks();
    QFont font=QApplication::font();
    font.setPixelSize(12);
    font.setBold(true);
    painter->setFont(font);
    auto tint=QApplication::palette().highlight().color();
    tint.setAlpha(36);
    for (int i=0; i<list.size(); ++i) {
        const auto& net=list[i];
        if (!rect.intersects(net.label)) continue;
        const auto label=QString("N%1  ").arg(i+1)+net.comment.simplified();
        painter->setPen(Qt::NoPen);
        painter->setBrush(tint);
        painter->drawRoundedRect(net.label,4,4);
        painter->setPen(QApplication::palette().text().color());
        painter->drawText(net.label.adjusted(6,0,-4,0),Qt::AlignVCenter|Qt::AlignLeft,
                          painter->fontMetrics().elidedText(label,Qt::ElideRight,int(net.label.width()-10)));
    }
    painter->restore();
}

void PlcOpenViewer::readNetworkNotes(const QDomElement& body)
{
    if (isSfc()) return;
    for (auto item=body.firstChildElement(); !item.isNull(); item=item.nextSiblingElement()) {
        auto ext=item.firstChildElement("addData");
        for (auto d=ext.firstChildElement("data"); !d.isNull(); d=d.nextSiblingElement("data"))
            if (d.attribute("name")==noteId && item.hasAttribute("localId"))
                m_networkNotes.insert(item.attribute("localId").toInt(),d.firstChildElement("networkNote").text());
    }
}

void PlcOpenViewer::writeNetworkNotes(QDomDocument& doc,const QMap<int,QDomElement>& elements) const
{
    if (isSfc()) return;
    for (auto it=elements.cbegin(); it!=elements.cend(); ++it) {
        auto item=it.value();
        auto ext=item.firstChildElement("addData");
        for (auto d=ext.firstChildElement("data"); !d.isNull();) {
            auto next=d.nextSiblingElement("data");
            if (d.attribute("name")==noteId) ext.removeChild(d);
            d=next;
        }
        if (!m_networkNotes.contains(it.key())) continue;
        if (ext.isNull()) {
            ext=doc.createElement("addData");
            auto documentation=item.firstChildElement("documentation");
            if (documentation.isNull()) item.appendChild(ext);
            else item.insertBefore(ext,documentation);
        }
        auto data=doc.createElement("data");
        data.setAttribute("name",noteId);
        data.setAttribute("handleUnknown","preserve");
        auto note=doc.createElement("networkNote");
        note.setAttribute("xmlns",noteId);
        note.appendChild(doc.createTextNode(m_networkNotes.value(it.key())));
        data.appendChild(note);
        ext.appendChild(data);
    }
}
