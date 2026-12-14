#include "../../app/UiLanguage.h"
#include "SfcItem.h"
#include "../../core/models/SfcGraph.h"
#include "../scene/PlcOpenViewer.h"
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QCheckBox>
#include <QComboBox>
#include <QSpinBox>
#include <QTableWidget>
#include <QHeaderView>
#include <QPushButton>
#include <QLabel>
#include <QMessageBox>

namespace {
QDomElement child(QDomDocument& doc, QDomElement parent, const QString& tag) {
    auto e=parent.firstChildElement(tag);
    if (e.isNull()) { e=doc.createElement(tag); parent.appendChild(e); }
    return e;
}
void setCode(QDomDocument& doc,QDomElement parent,const QString& code) {
    auto st=child(doc,child(doc,parent,"inline"),"ST");
    while (!st.firstChild().isNull()) st.removeChild(st.firstChild());
    auto p=doc.createElement("xhtml:p"); p.setAttribute("xmlns:xhtml","http://www.w3.org/1999/xhtml");
    p.appendChild(doc.createCDATASection(code)); st.appendChild(p);
}
void removeBody(QDomElement e) {
    for (const auto& name : {"inline","reference"}) {
        auto old=e.firstChildElement(name); if (!old.isNull()) e.removeChild(old);
    }
}
}

bool SfcItem::supports(const QString& tag) {
    return QStringList{"step","transition","actionBlock","jumpStep","selectionDivergence",
        "selectionConvergence","simultaneousDivergence","simultaneousConvergence"}.contains(tag);
}
QDomElement SfcItem::create(const QString& tag,const QString& name) {
    QDomDocument doc; auto e=doc.createElement(tag); doc.appendChild(e);
    e.setAttribute("width",tag=="actionBlock" ? 150 : tag=="transition" ? 30 : 70);
    e.setAttribute("height",tag=="transition" || tag.endsWith("gence") ? 6 : 30);
    if (tag=="step") { e.setAttribute("name",name); e.setAttribute("initialStep","false"); }
    if (tag=="jumpStep") e.setAttribute("targetName",name);
    if (tag=="transition") setCode(doc,child(doc,e,"condition"),"FALSE");
    if (tag=="actionBlock") {
        auto action=child(doc,e,"action"); action.setAttribute("localId",0); action.setAttribute("qualifier","N");
        setCode(doc,action,"(* action *)");
    }
    return e;
}
SfcItem::SfcItem(const QDomElement& e) {
    m_doc.appendChild(m_doc.importNode(e,true)); ensurePorts();
    setAcceptHoverEvents(true);
    UiLanguage::bind(this, [this] { setToolTip(label()); update(); });
}
void SfcItem::setXml(const QString& xml) {
    QDomDocument doc; if (!doc.setContent(xml)) return;
    prepareGeometryChange(); m_doc=doc; ensurePorts(); setToolTip(label()); update(); emit contentChanged();
}
QSizeF SfcItem::size() const {
    auto e=element(); return {qMax(12.,e.attribute("width","70").toDouble()*2),qMax(4.,e.attribute("height","30").toDouble()*2)};
}
void SfcItem::ensurePorts() {
    auto e=element(); const auto t=tag(); auto sz=size();
    for (bool output : {false,true}) {
        if (output && (t=="actionBlock" || t=="jumpStep")) continue;
        const QString name=output ? "connectionPointOut" : "connectionPointIn";
        auto cp=e.firstChildElement(name);
        if (cp.isNull()) {
            int count=(output ? t.endsWith("Divergence") : t.endsWith("Convergence")) ? 2 : 1;
            for (int i=0;i<count;++i) e.appendChild(m_doc.createElement(name));
        }
        int count=0; for (cp=e.firstChildElement(name);!cp.isNull();cp=cp.nextSiblingElement(name)) ++count;
        int i=0;
        for (cp=e.firstChildElement(name);!cp.isNull();cp=cp.nextSiblingElement(name),++i) {
            if (!cp.firstChildElement("relPosition").isNull()) continue;
            auto p=m_doc.createElement("relPosition");
            p.setAttribute("x",t=="actionBlock" ? 0 : sz.width()*(i+1)/(count+1)/2);
            p.setAttribute("y",t=="actionBlock" ? sz.height()/4 : output ? sz.height()/2 : 0);
            cp.insertBefore(p,cp.firstChild());
        }
    }
    if (t=="step") {
        auto cp=child(m_doc,e,"connectionPointOutAction");
        if (cp.firstChildElement("relPosition").isNull()) {
            auto p=m_doc.createElement("relPosition"); p.setAttribute("x",sz.width()/2); p.setAttribute("y",sz.height()/4); cp.appendChild(p);
        }
    }
}
QStringList SfcItem::inputKeys() const {
    QStringList keys; int i=0;
    for (auto cp=element().firstChildElement("connectionPointIn");!cp.isNull();cp=cp.nextSiblingElement("connectionPointIn")) keys << QString("in:%1").arg(i++);
    if (!element().firstChildElement("condition").firstChildElement("connectionPointIn").isNull()) keys << "condition";
    return keys;
}
QStringList SfcItem::outputKeys() const {
    QStringList keys; int i=0;
    for (auto cp=element().firstChildElement("connectionPointOut");!cp.isNull();cp=cp.nextSiblingElement("connectionPointOut")) keys << QString("out:%1").arg(i++);
    if (tag()=="step") keys << "action";
    return keys;
}
QDomElement SfcItem::portElement(const QString& key,bool output) const {
    if (key=="action") return element().firstChildElement("connectionPointOutAction");
    if (key=="condition") return element().firstChildElement("condition").firstChildElement("connectionPointIn");
    const QString name=output ? "connectionPointOut" : "connectionPointIn";
    auto cp=element().firstChildElement(name); int n=key.section(':',1).toInt();
    while (n-- > 0 && !cp.isNull()) cp=cp.nextSiblingElement(name);
    return cp;
}
QPointF SfcItem::port(const QString& key,bool output) const {
    auto cp=portElement(key,output);
    if (cp.isNull()) return {-1e9,-1e9};
    auto p=cp.firstChildElement("relPosition");
    if (key=="condition" && p.isNull()) return mapToScene(0,size().height()/2);
    return mapToScene(p.attribute("x").toDouble()*2,p.attribute("y").toDouble()*2);
}
QPointF SfcItem::portDirection(const QString& key,bool output) const {
    if (key=="action") return {1,0};
    if (tag()=="actionBlock" || key=="condition") return {-1,0};
    return output ? QPointF(0,1) : QPointF(0,-1);
}
QString SfcItem::label() const {
    auto e=element();
    if (tag()=="step") return e.attribute("name");
    if (tag()=="jumpStep") return e.attribute("targetName");
    if (tag()=="transition") {
        auto cond=e.firstChildElement("condition");
        auto ref=cond.firstChildElement("reference");
        if (!ref.isNull()) return ref.attribute("name");
        if (!cond.firstChildElement("connectionPointIn").isNull()) return tr("Graphical condition");
        return cond.firstChildElement("inline").text().trimmed();
    }
    if (tag()=="actionBlock") {
        QStringList lines;
        for (auto a=e.firstChildElement("action");!a.isNull();a=a.nextSiblingElement("action")) {
            auto ref=a.firstChildElement("reference");
            auto text=ref.isNull() ? a.firstChildElement("inline").text().trimmed() : ref.attribute("name");
            lines << a.attribute("qualifier","N")+" | "+text.replace('\n'," ")+" "+a.attribute("duration");
        }
        return lines.join('\n');
    }
    return {};
}
QRectF SfcItem::boundingRect() const {
    auto sz=size();
    if (tag()=="transition" || tag()=="jumpStep") {
        sz.setWidth(sz.width()+qMin(500,qMax(100,label().size()*8)));
        sz.setHeight(qMax(28.,sz.height()));
    }
    return QRectF(QPointF(0,0),sz).adjusted(-7,-12,7,12);
}
void SfcItem::paint(QPainter* p,const QStyleOptionGraphicsItem* option,QWidget*) {
    const auto sz=size(); const QRectF box(QPointF(0,0),sz); const auto t=tag();
    const QColor color=isSelected() ? QColor("#0078D7") : QColor("#435A78");
    p->setRenderHint(QPainter::Antialiasing); p->setPen(QPen(color,isSelected() ? 2 : 1.5));
    p->setBrush(t=="actionBlock" ? QColor("#FFF9DB") : QColor("#F1ECFA"));
    if (t=="step" || t=="actionBlock") {
        p->drawRect(box);
        if (t=="step" && SfcGraph::initialStep(element())) { p->setBrush(Qt::NoBrush); p->drawRect(box.adjusted(5,5,-5,-5)); }
    } else if (t=="transition") p->drawLine(QPointF(0,sz.height()/2),QPointF(sz.width(),sz.height()/2));
    else if (t.endsWith("gence")) {
        p->drawLine(QPointF(0,sz.height()/2),QPointF(sz.width(),sz.height()/2));
        if (t.startsWith("simultaneous")) p->drawLine(QPointF(0,sz.height()/2+4),QPointF(sz.width(),sz.height()/2+4));
    } else if (t=="jumpStep") p->drawPolyline(QPolygonF{QPointF(0,0),QPointF(sz.width()/2,sz.height()),QPointF(sz.width(),0)});
    p->setPen(QColor("#25354A")); QFont font("Sans Serif"); font.setPixelSize(13); p->setFont(font);
    if (t=="transition" || t=="jumpStep") p->drawText(QRectF(sz.width()+8,-8,boundingRect().width()-sz.width()-8,36),Qt::AlignLeft|Qt::AlignVCenter,label().simplified());
    else p->drawText(box.adjusted(8,4,-8,-4),t=="actionBlock" ? Qt::AlignLeft|Qt::AlignTop : Qt::AlignCenter,label());
    if (isSelected() || (option->state & QStyle::State_MouseOver)) {
        p->setBrush(Qt::white);
        for (bool out : {false,true}) for (const auto& key : out ? outputKeys() : inputKeys()) {
            p->setPen(QPen(key=="action" ? QColor("#B36B00") : QColor("#0078D7"),1.2));
            p->drawEllipse(mapFromScene(port(key,out)),3.5,3.5);
        }
    }
}

void SfcItem::editProperties() {
    auto* viewer=qobject_cast<PlcOpenViewer*>(scene()); if (!viewer || viewer->isReadOnly()) return;
    if(tag()=="actionBlock") for(auto a=element().firstChildElement("action");!a.isNull();a=a.nextSiblingElement("action")) {
        const auto body=a.firstChildElement("inline").firstChildElement();
        if(!body.isNull() && body.tagName()!="ST") {
            QMessageBox::information(nullptr,tr("Graphical Action"),tr("This block contains graphical actions. Only ST actions and references can be edited. The original content will be preserved.")); return;
        }
    }
    QDialog dialog; dialog.setWindowTitle(tr("SFC Properties")); dialog.setMinimumWidth(460);
    auto* form=new QFormLayout(&dialog);
    QDomDocument edited=m_doc.cloneNode(true).toDocument(); auto e=edited.documentElement();
    QLineEdit *name=nullptr; QCheckBox* initial=nullptr; QPlainTextEdit* condition=nullptr; QComboBox* conditionMode=nullptr;
    QSpinBox* branches=nullptr; QSpinBox* priority=nullptr; QTableWidget* actions=nullptr;
    const auto t=tag();
    if (t=="step" || t=="jumpStep") {
        name=new QLineEdit(e.attribute(t=="step" ? "name" : "targetName")); name->setObjectName("sfcName");
        form->addRow(t=="step" ? tr("Step name") : tr("Target step"),name);
        if (t=="step") { initial=new QCheckBox(tr("Initial step")); initial->setChecked(SfcGraph::initialStep(e)); form->addRow(initial); }
    } else if (t=="transition") {
        priority=new QSpinBox; priority->setRange(0,65535); priority->setValue(e.attribute("priority","0").toInt()); priority->setObjectName("sfcPriority");
        form->addRow(tr("Transition priority (lower first)"),priority);
        form->addRow(new QLabel(tr("Equal priorities use element IDs. Moving elements does not change execution order.")));
        auto cond=e.firstChildElement("condition");
        const bool graphical = !cond.firstChildElement("connectionPointIn").isNull();
        conditionMode = new QComboBox;
        conditionMode->setObjectName("sfcConditionMode");
        conditionMode->addItems({tr("ST Boolean expression"), tr("Named transition / BOOL reference"), tr("Graphical condition")});
        conditionMode->setCurrentIndex(graphical ? 2 : cond.firstChildElement("reference").isNull() ? 0 : 1);
        form->addRow(tr("Condition type"), conditionMode);
        condition = new QPlainTextEdit(graphical ? QString() : label());
        condition->setObjectName("sfcCondition");
        condition->setMaximumHeight(130);
        condition->setEnabled(!graphical);
        connect(conditionMode, &QComboBox::currentIndexChanged, condition, [condition](int mode) {
            condition->setEnabled(mode != 2);
        });
        form->addRow(tr("Transition condition"), condition);
        form->addRow(new QLabel(tr("For graphical conditions, connect a contact to the left port of the transition.")));
    } else if (t.endsWith("gence")) {
        branches=new QSpinBox; branches->setRange(2,16);
        branches->setValue(t.endsWith("Divergence") ? outputKeys().size() : inputKeys().size()); branches->setObjectName("sfcBranchCount");
        form->addRow(tr("Branch ports"),branches);
    } else if (t=="actionBlock") {
        actions=new QTableWidget(0,4); actions->setObjectName("sfcActions");
        actions->setHorizontalHeaderLabels({tr("Qualifier"),tr("Duration"),tr("Type"),tr("Action name / ST code")});
        actions->horizontalHeader()->setSectionResizeMode(3,QHeaderView::Stretch); dialog.resize(760,360);
        auto addRow=[&,actions](QDomElement a) {
            const int row=actions->rowCount(); actions->insertRow(row);
            auto* qualifier=new QComboBox; qualifier->addItems({"N","S","R","P","P0","P1","L","D","SD","DS","SL"}); qualifier->setEditable(true); qualifier->setCurrentText(a.attribute("qualifier","N")); actions->setCellWidget(row,0,qualifier);
            actions->setItem(row,1,new QTableWidgetItem(a.attribute("duration")));
            auto* kind=new QComboBox; kind->addItems({"ST",tr("Reference")}); kind->setCurrentIndex(a.firstChildElement("reference").isNull() ? 0 : 1); actions->setCellWidget(row,2,kind);
            auto* text=new QTableWidgetItem(kind->currentIndex() ? a.firstChildElement("reference").attribute("name") : a.firstChildElement("inline").text().trimmed());
            QDomDocument original; if (!a.isNull()) original.appendChild(original.importNode(a,true)); text->setData(Qt::UserRole,original.toString()); actions->setItem(row,3,text);
        };
        for (auto a=e.firstChildElement("action");!a.isNull();a=a.nextSiblingElement("action")) addRow(a);
        form->addRow(actions);
        auto* buttons=new QWidget; auto* row=new QHBoxLayout(buttons); auto* add=new QPushButton(tr("Add Action")); auto* remove=new QPushButton(tr("Remove Selected Action")); row->addWidget(add); row->addWidget(remove); form->addRow(buttons);
        connect(add,&QPushButton::clicked,&dialog,[addRow]{addRow({});});
        connect(remove,&QPushButton::clicked,&dialog,[actions]{ if(actions->currentRow()>=0) actions->removeRow(actions->currentRow()); });
    }
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel); form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&] {
        if (name) e.setAttribute(t=="step" ? "name" : "targetName",name->text().trimmed());
        if (initial) e.setAttribute("initialStep",initial->isChecked() ? "true" : "false");
        if(priority) e.setAttribute("priority",priority->value());
        if (condition) {
            const int mode = conditionMode->currentIndex();
            const auto text = condition->toPlainText().trimmed();
            if (mode != 2 && text.isEmpty()) { QMessageBox::warning(&dialog,tr("Missing Condition"),tr("Enter a Boolean expression or reference name.")); return; }
            auto cond = child(edited,e,"condition");
            removeBody(cond);
            if (mode == 2) child(edited, cond, "connectionPointIn");
            else {
                const auto cp = cond.firstChildElement("connectionPointIn");
                if (!cp.isNull()) cond.removeChild(cp);
                if (mode == 1) child(edited,cond,"reference").setAttribute("name", text);
                else setCode(edited,cond,text);
            }
        }
        if (branches) {
            const QString cpTag=t.endsWith("Divergence") ? "connectionPointOut" : "connectionPointIn";
            QList<QDomElement> ports; for (auto cp=e.firstChildElement(cpTag);!cp.isNull();cp=cp.nextSiblingElement(cpTag)) ports<<cp;
            while (ports.size()>branches->value()) e.removeChild(ports.takeLast());
            while (ports.size()<branches->value()) { auto cp=edited.createElement(cpTag); e.appendChild(cp); ports<<cp; }
            for (int i=0;i<ports.size();++i) {
                auto rel=child(edited,ports[i],"relPosition"); rel.setAttribute("x",size().width()*(i+1)/(ports.size()+1)/2); rel.setAttribute("y",t.endsWith("Divergence") ? size().height()/2 : 0);
            }
        }
        if (actions) {
            for (auto a=e.firstChildElement("action");!a.isNull();) { auto next=a.nextSiblingElement("action"); e.removeChild(a); a=next; }
            for (int i=0;i<actions->rowCount();++i) {
                QDomDocument original; original.setContent(actions->item(i,3)->data(Qt::UserRole).toString());
                auto a=original.documentElement().isNull() ? edited.createElement("action") : edited.importNode(original.documentElement(),true).toElement();
                a.setAttribute("localId",i); a.setAttribute("qualifier",qobject_cast<QComboBox*>(actions->cellWidget(i,0))->currentText());
                auto duration=actions->item(i,1)->text().trimmed(); if(duration.isEmpty()) a.removeAttribute("duration"); else a.setAttribute("duration",duration);
                removeBody(a); const auto code=actions->item(i,3)->text().trimmed();
                if(code.isEmpty()) { QMessageBox::warning(&dialog,tr("Missing Action"),tr("Enter an action name or code.")); return; }
                if(qobject_cast<QComboBox*>(actions->cellWidget(i,2))->currentIndex()) child(edited,a,"reference").setAttribute("name",code);
                else setCode(edited,a,code);
                e.appendChild(a);
            }
        }
        const auto error=viewer->changeSfcProperties(this,edited.toString());
        if(!error.isEmpty()) { QMessageBox::warning(&dialog,tr("Cannot Apply Changes"),error); return; }
        dialog.accept();
    });
    dialog.exec();
}
