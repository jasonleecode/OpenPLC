// PlcOpenViewer.cpp — PLCopen XML 图形编辑/查看场景
// 继承 LadderScene，增加 PLCopen XML 导入/导出及 FBD/SFC 渲染

#include "PlcOpenViewer.h"
#include <QJsonObject>
#include "../../app/UiLanguage.h"
#include "WireGeometry.h"
#include "../../sim/DebugValue.h"
#include <QMenu>
#include <QToolTip>

#include "../items/ContactItem.h"
#include "../items/CoilItem.h"
#include "../items/FunctionBlockItem.h"
#include "../items/VarBoxItem.h"
#include "../items/ConnectorItem.h"
#include "../items/WireItem.h"
#include "../items/BaseItem.h"
#include "../items/SfcItem.h"
#include "../../core/models/SfcGraph.h"
#include "../../core/models/PouModel.h"
#include "../../core/compiler/GraphTypes.h"

#include <QGraphicsRectItem>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsTextItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsPolygonItem>
#include <QApplication>
#include <QDomDocument>
#include <QFont>
#include <QPainterPath>
#include <QPen>
#include <QBrush>
#include <QColor>
#include <QTimer>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QSignalBlocker>
#include <algorithm>
#include "../../utils/UndoStack.h"

// ─────────────────────────────────────────────────────────────
// PLCopen 坐标 → 场景坐标放大系数
// ─────────────────────────────────────────────────────────────
static constexpr qreal kScale = 2.0;

// ═══════════════════════════════════════════════════════════════
// 导线编辑 Undo 命令（仅在本文件内可见）
// ═══════════════════════════════════════════════════════════════

// AddWireCmd —— 添加一条绑定到端口的导线（含 m_connections 更新）
class AddWireCmd : public QUndoCommand {
    PlcOpenViewer*         m_scene;
    QGraphicsPathItem*     m_wire;
    PlcOpenViewer::FbdConn m_conn;
    bool                   m_ownWire = true;
public:
    AddWireCmd(PlcOpenViewer* scene, QGraphicsPathItem* wire,
               PlcOpenViewer::FbdConn conn, QUndoCommand* parent = nullptr)
        : QUndoCommand("Add Wire", parent)
        , m_scene(scene), m_wire(wire), m_conn(conn) {}
    ~AddWireCmd() override { if (m_ownWire) { m_scene->forgetEditorItem(m_wire); delete m_wire; } }
    void redo() override {
        m_conn.wire = m_wire;
        m_scene->addItem(m_wire);
        m_scene->m_connections << m_conn;
        m_scene->m_wireTimer->start();
        m_ownWire = false;
    }
    void undo() override {
        for (int i = m_scene->m_connections.size()-1; i >= 0; --i)
            if (m_scene->m_connections[i].wire == m_wire)
                m_scene->m_connections.removeAt(i);
        m_scene->removeItem(m_wire);
        m_ownWire = true;
    }
};

// ChangeWireCmd —— 重连导线端点（切换所连的端口）
class ChangeWireCmd : public QUndoCommand {
    PlcOpenViewer*         m_scene;
    QGraphicsPathItem*     m_wire;
    PlcOpenViewer::FbdConn m_before, m_after;
public:
    ChangeWireCmd(PlcOpenViewer* scene, QGraphicsPathItem* wire,
                        const PlcOpenViewer::FbdConn& before,
                        const PlcOpenViewer::FbdConn& after,
                        const QString& label = "Reconnect Wire", QUndoCommand* parent = nullptr)
        : QUndoCommand(label, parent)
        , m_scene(scene), m_wire(wire), m_before(before), m_after(after) {}
    void redo() override {
        for (auto& c : m_scene->m_connections)
            if (c.wire == m_wire) { auto* w = c.wire; c = m_after; c.wire = w; break; }
        m_scene->updateAllWires();
    }
    void undo() override {
        for (auto& c : m_scene->m_connections)
            if (c.wire == m_wire) { auto* w = c.wire; c = m_before; c.wire = w; break; }
        m_scene->updateAllWires();
    }
};

// ─────────────────────────────────────────────────────────────
// SFC 颜色（FBD/LD 用各 item 自身配色）
// ─────────────────────────────────────────────────────────────
static const QColor kColStep     { "#6A1B9A" };
static const QColor kColStepFill { "#F3E5F5" };
static const QColor kColTrans    { "#1A2E4A" };
static const QColor kColBlock    { "#1A2E4A" };
static const QColor kColWire     { "#1A2E4A" };

PlcOpenViewer::PlcOpenViewer(QObject* parent)
    : LadderScene(parent)   // 继承自 LadderScene（包含编辑状态、undo stack）
{
    setSceneRect(-80, -80, 2200, 2000);

    m_wireTimer = new QTimer(this);
    m_wireTimer->setSingleShot(true);
    m_wireTimer->setInterval(0);
    connect(m_wireTimer, &QTimer::timeout, this, [this] { updateAllWires(); });
    connect(m_undoStack, &QUndoStack::indexChanged, this, [this] {
        if (m_wireDrag.connection >= 0) cancelWireGesture();
    });

    connect(&UiLanguage::instance(), &UiLanguage::changed, this, [this] {
        for (const auto& c : m_connections) {
            if (c.wire && !c.wire->toolTip().isEmpty())
                c.wire->setToolTip(tr("Invalid source %1 %2. Reconnect or delete the wire.").arg(c.srcId).arg(c.srcParam));
        }
    });
}

PlcOpenViewer::~PlcOpenViewer()
{
    m_wireTimer->stop();
    const QSignalBlocker blocker(this);
    m_undoStack->clear();
}

void PlcOpenViewer::forgetEditorItem(QGraphicsItem* item)
{
    for (int i = m_connections.size() - 1; i >= 0; --i)
        if (m_connections[i].wire == item) m_connections.removeAt(i);
    LadderScene::forgetEditorItem(item);
}

QList<QGraphicsItem*> PlcOpenViewer::deletionItems(const QList<QGraphicsItem*>& items) const
{
    auto result = items;
    for (const auto& c : m_connections) {
        if (c.wire && c.wire->scene() == this &&
            (items.contains(m_items.value(c.srcId)) || items.contains(m_items.value(c.dstId))) &&
            !result.contains(c.wire)) result.append(c.wire);
    }
    return result;
}

void PlcOpenViewer::editorItemMoved()
{
    const auto* moved = qobject_cast<BaseItem*>(sender());
    updateAllWires(moved ? moved->data(0).toInt() : -1);
    LadderScene::editorContentChanged();
}

void PlcOpenViewer::editorContentChanged()
{
    updateAllWires();
    LadderScene::editorContentChanged();
}

// ─────────────────────────────────────────────────────────────
// 背景绘制：简单点阵（无 LD 电源母线），覆盖 LadderScene 默认
// ─────────────────────────────────────────────────────────────
void PlcOpenViewer::drawBackground(QPainter* painter, const QRectF& rect)
{
    const QColor bg      = QApplication::palette().base().color();
    const QColor dotColor = bg.lightnessF() > 0.5
                            ? QColor("#CCCCCC")
                            : QColor("#3A3A3A");
    painter->fillRect(rect, bg);

    painter->setPen(QPen(dotColor, 1.0));
    const auto pixels = qMax(.0001, qAbs(painter->worldTransform().m11()));
    qreal dot = GridSize;
    while (dot*pixels < 5) dot *= 2;
    const auto x0 = qFloor(rect.left()/dot)*dot, y0 = qFloor(rect.top()/dot)*dot;
    QList<QPointF> row;
    for (qreal x=x0; x<=rect.right(); x+=dot) row.append({x,y0});
    for (qreal y=y0; y<=rect.bottom(); y+=dot) {
        for (auto& point : row) point.setY(y);
        painter->drawPoints(row.constData(),row.size());
    }
}

// ─────────────────────────────────────────────────────────────
// Older TiZi RTCs used EN for both rows. The old serializer collapsed
// duplicate names into one pin. Keep any existing enable wire on EN and
// expose an unconnected IN rather than guessing which signal should load PDT.
static void restoreRtcInput(QDomElement block)
{
    auto inputs = block.firstChildElement("inputVariables");
    const auto outputs = block.firstChildElement("outputVariables");
    auto names = [](QDomElement group) {
        QStringList result;
        for (auto v = group.firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable"))
            result << v.attribute("formalParameter").toUpper();
        return result;
    };
    if (names(outputs) != QStringList{"ENO", "Q", "CDT"}) return;
    auto en = inputs.firstChildElement("variable");
    const auto pins = names(inputs);
    if (pins == QStringList{"EN", "EN", "PDT"}) {
        en.nextSiblingElement("variable").setAttribute("formalParameter", "IN");
    } else if (pins == QStringList{"EN", "PDT"}) {
        auto doc = block.ownerDocument();
        auto pin = doc.createElement("variable");
        pin.setAttribute("formalParameter", "IN");
        auto cp = pin.appendChild(doc.createElement("connectionPointIn")).toElement();
        auto rel = cp.appendChild(doc.createElement("relPosition")).toElement();
        auto enablePos = en.firstChildElement("connectionPointIn").firstChildElement("relPosition");
        auto row = outputs.firstChildElement("variable");
        const auto rowY = [](QDomElement v) {
            return v.firstChildElement("connectionPointOut").firstChildElement("relPosition").attribute("y");
        };
        rel.setAttribute("x", enablePos.attribute("x", "0"));
        rel.setAttribute("y", rowY(row.nextSiblingElement("variable")));
        if (!enablePos.isNull() && !rowY(row).isEmpty()) enablePos.setAttribute("y", rowY(row));
        inputs.insertAfter(pin, en);
    }
}

void PlcOpenViewer::loadFromXmlString(const QString& xmlBody)
{
    const QSignalBlocker blocker(this);
    // 先清理连接表（wire 指针即将因 clear() 失效）
    m_wireTimer->stop();
    m_connections.clear();
    m_networkNotes.clear();
    m_networksDirty = true;
    m_importedTags.clear();
    m_undoStack->clear();
    m_tempWire = nullptr;
    m_wirePoints.clear();
    m_dragStartPos.clear();
    m_wireDrag = {};
    m_wireHistory.clear();
    m_wireStart = {};
    clear();
    m_outPort.clear();
    m_namedOutPort.clear();
    m_items.clear();

    int nl = xmlBody.indexOf('\n');
    m_bodyLanguage = xmlBody.left(nl).trimmed().toUpper();
    m_readOnly = false;
    m_mode = Mode_Select;
    const QString xml  = xmlBody.mid(nl + 1);

    m_bodyDoc = QDomDocument();
    m_unparsedBody.clear();
    auto importError = [&](const QString& reason) {
        m_unparsedBody = xmlBody;
        m_readOnly = true;
        addText(tr("Diagram is read-only. Original content preserved. %1").arg(reason));
    };
    if (!m_bodyDoc.setContent(xml)) {
        importError(tr("Cannot parse diagram XML"));
        return;
    }

    QDomElement body = m_bodyDoc.documentElement();
    if (body.isNull()) {
        importError(tr("Empty diagram"));
        return;
    }

    readNetworkNotes(body);
    // Reserve IDs of unrendered nodes too: new items must not overwrite them.
    QSet<int> ids;
    for (auto e = body.firstChildElement(); !e.isNull(); e = e.nextSiblingElement()) {
        if (e.tagName() == "addData" || e.tagName() == "documentation") continue;
        bool ok = false;
        const int id = e.attribute("localId").toInt(&ok);
        if (!ok || id < 0 || id == INT_MAX || ids.contains(id)) {
            importError(tr("Invalid or duplicate localId %1").arg(e.attribute("localId")));
            return;
        }
        if (e.tagName() == "block" && !e.attribute("typeName").compare("RTC", Qt::CaseInsensitive))
            restoreRtcInput(e);
        ids.insert(id);
        m_importedTags.insert(id, e.tagName());
        m_nextLocalId = qMax(m_nextLocalId, id + 1);
    }
    // A new item must never silently become the source of a dangling wire.
    const auto refs = body.elementsByTagName("connection");
    for (int i = 0; i < refs.size(); ++i) {
        bool ok = false;
        const auto ref = refs.at(i).toElement().attribute("refLocalId");
        const int id = ref.toInt(&ok);
        if (!ok || id < 0 || id == INT_MAX) {
            importError(tr("Invalid refLocalId %1").arg(ref));
            return;
        }
        m_nextLocalId = qMax(m_nextLocalId, id + 1);
    }

    if (m_bodyLanguage == "SFC")
        buildSfc(body);
    else
        buildFbd(body);

    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        it.value()->setData(1, m_importedTags.value(it.key()));
        trackEditorItem(it.value());
    }
    updateAllWires();
    // 根据实际内容更新 sceneRect
    QRectF bounds = itemsBoundingRect();
    if (!bounds.isEmpty())
        setSceneRect(bounds.adjusted(-80, -80, 80, 80));
}

// ─────────────────────────────────────────────────────────────
// 辅助：elem 的 <position> 的场景坐标（× kScale）
// ─────────────────────────────────────────────────────────────
QPointF PlcOpenViewer::absPos(const QDomElement& elem) const
{
    QDomElement pos = elem.firstChildElement("position");
    return { pos.attribute("x","0").toDouble() * kScale,
             pos.attribute("y","0").toDouble() * kScale };
}

// ═══════════════════════════════════════════════════════════════
// FBD / LD 渲染
// ═══════════════════════════════════════════════════════════════
void PlcOpenViewer::buildFbd(const QDomElement& body)
{
    createFbdItems(body);
    drawFbdWires(body);
}

// ─────────────────────────────────────────────────────────────
// 辅助：从 connectionPointOut / connectionPointIn 的 relPosition 得到绝对场景坐标
// ─────────────────────────────────────────────────────────────
static QPointF cpRelScene(const QDomElement& cpElem, const QPointF& elemPos)
{
    QDomElement rel = cpElem.firstChildElement("relPosition");
    return elemPos + QPointF(rel.attribute("x","0").toDouble() * kScale,
                             rel.attribute("y","0").toDouble() * kScale);
}

void PlcOpenViewer::createFbdItems(const QDomElement& body)
{
    for (QDomElement e = body.firstChildElement();
         !e.isNull(); e = e.nextSiblingElement())
    {
        const QString tag = e.tagName();
        int    lid = e.attribute("localId", "-1").toInt();
        QPointF p  = absPos(e);
        qreal xw = e.attribute("width",  "80").toDouble() * kScale;
        qreal xh = e.attribute("height", "30").toDouble() * kScale;

        // ── 功能块（block）──────────────────────────────────────
        if (tag == "block") {
            const QString typeName = e.attribute("typeName");
            // Missing instanceName denotes a function, not an FB instance.
            QString instanceName = e.attribute("instanceName");

            QStringList      inNames, outNames;
            QVector<QPointF> inRelPts, outRelPts;

            QDomElement inVarsEl = e.firstChildElement("inputVariables");
            QDomNodeList inListEl = inVarsEl.elementsByTagName("variable");
            for (int k = 0; k < inListEl.count(); ++k) {
                QDomElement iv = inListEl.at(k).toElement();
                inNames << iv.attribute("formalParameter");
                QDomElement cpIn = iv.firstChildElement("connectionPointIn");
                QDomElement rel  = cpIn.firstChildElement("relPosition");
                inRelPts << QPointF(rel.attribute("x","0").toDouble() * kScale,
                                    rel.attribute("y","0").toDouble() * kScale);
            }

            QDomElement outVarsEl = e.firstChildElement("outputVariables");
            QDomNodeList outListEl = outVarsEl.elementsByTagName("variable");
            for (int k = 0; k < outListEl.count(); ++k) {
                QDomElement ov = outListEl.at(k).toElement();
                outNames << ov.attribute("formalParameter");
                QDomElement cpOut = ov.firstChildElement("connectionPointOut");
                QDomElement rel   = cpOut.firstChildElement("relPosition");
                outRelPts << QPointF(rel.attribute("x","0").toDouble() * kScale,
                                     rel.attribute("y","0").toDouble() * kScale);
            }

            auto* fb = new FunctionBlockItem(typeName, instanceName);
            const auto inOut = e.firstChildElement("inOutVariables");
            for (auto pin = inOut.firstChildElement("variable"); !pin.isNull(); pin = pin.nextSiblingElement("variable")) {
                const auto name = pin.attribute("formalParameter");
                fb->addInOutPort(name);
                inNames << name;
                outNames << name;
                auto offset = [&](const QString& tag, int index, qreal x) {
                    const auto rel = pin.firstChildElement(tag).firstChildElement("relPosition");
                    if (rel.isNull()) return QPointF(x, xh * index / (index+1));
                    return QPointF(rel.attribute("x").toDouble()*kScale, rel.attribute("y").toDouble()*kScale);
                };
                inRelPts << offset("connectionPointIn", inNames.size(), 0);
                outRelPts << offset("connectionPointOut", outNames.size(), xw);
            }
            fb->setCustomPorts(inNames, outNames);
            for (const auto& group : {inVarsEl, outVarsEl}) {
                for (auto pin = group.firstChildElement("variable"); !pin.isNull(); pin = pin.nextSiblingElement("variable")) {
                    const auto flag = pin.attribute("negated");
                    fb->setPortNegated(group == inVarsEl, pin.attribute("formalParameter"), flag == "true" || flag == "1");
                }
            }
            fb->setXmlGeometry(xw, xh, inRelPts, outRelPts);
            fb->setData(0, lid);
            fb->setPos(p);
            addItem(fb);
            m_items[lid] = fb;

            for (int k = 0; k < outNames.size(); ++k) {
                QPointF portScene = p + outRelPts[k];
                m_namedOutPort[lid][outNames[k]] = portScene;
                if (k == 0) m_outPort[lid] = portScene;
            }
        }

        // ── connector / continuation ────────────────────────
        else if (tag == "connector" || tag == "continuation") {
            auto* link = new ConnectorItem(e.attribute("name").trimmed(), tag == "continuation", {xw, xh});
            link->setData(0, lid);
            link->setPos(p);
            addItem(link);
            m_items[lid] = link;
        }
        else if (tag == "contact") {
            const QString varName = e.firstChildElement("variable").text();
            const bool negated = e.attribute("negated") == "true" || e.attribute("negated") == "1";

            auto* ct = new ContactItem(ContactItem::NormalOpen);
            ct->setModifiers(e.attribute("edge", "none"), negated);
            ct->setTagName(varName);
            ct->setExplicitSize(xw, xh);
            ct->setData(0, lid);
            ct->setPos(p);
            addItem(ct);
            m_items[lid] = ct;

            QDomElement cpOut = e.firstChildElement("connectionPointOut");
            m_outPort[lid] = cpRelScene(cpOut, p);
        }

        // ── inVariable (输入变量/常量)──────────────────────────
        else if (tag == "inVariable") {
            const QString expr = e.firstChildElement("expression").text();

            auto* vb = new VarBoxItem(expr, VarBoxItem::InVar);
            vb->setPortNegated(false, {}, e.attribute("negated") == "true" || e.attribute("negated") == "1");
            vb->setExplicitSize(xw, xh);
            vb->setData(0, lid);
            vb->setPos(p);
            addItem(vb);
            m_items[lid] = vb;

            QDomElement cpOut = e.firstChildElement("connectionPointOut");
            m_outPort[lid] = cpRelScene(cpOut, p);
        }

        // ── outVariable (输出变量) ─────────────────────────────
        else if (tag == "outVariable") {
            const QString expr = e.firstChildElement("expression").text();

            auto* vb = new VarBoxItem(expr, VarBoxItem::OutVar);
            vb->setPortNegated(true, {}, e.attribute("negated") == "true" || e.attribute("negated") == "1");
            vb->setExplicitSize(xw, xh);
            vb->setData(0, lid);
            vb->setPos(p);
            addItem(vb);
            m_items[lid] = vb;
        }

        // ── inOutVariable (双向变量) ───────────────────────────
        else if (tag == "inOutVariable") {
            const QString expr = e.firstChildElement("expression").text();

            auto* vb = new VarBoxItem(expr, VarBoxItem::InOutVar);
            vb->setPortNegated(true, {}, e.attribute("negatedIn") == "true" || e.attribute("negatedIn") == "1");
            vb->setPortNegated(false, {}, e.attribute("negatedOut") == "true" || e.attribute("negatedOut") == "1");
            vb->setExplicitSize(xw, xh);
            vb->setData(0, lid);
            vb->setPos(p);
            addItem(vb);
            m_items[lid] = vb;

            QDomElement cpOut = e.firstChildElement("connectionPointOut");
            m_outPort[lid] = cpRelScene(cpOut, p);
        }

        // ── coil（线圈）───────────────────────────────────────
        else if (tag == "coil") {
            const QString varName = e.firstChildElement("variable").text();
            auto* co = new CoilItem;
            co->setProperties({varName, e.attribute("edge", "none"), e.attribute("storage", "none"),
                               e.attribute("negated") == "true" || e.attribute("negated") == "1"});
            co->setData(0, lid);
            co->setPos(p);
            addItem(co);
            m_items[lid] = co;

            QDomElement cpOut = e.firstChildElement("connectionPointOut");
            m_outPort[lid] = cpRelScene(cpOut, p);
        }

        // ── rightPowerRail（右母线）───────────────────────────
        else if (tag == "rightPowerRail") {
            auto* r = new QGraphicsRectItem(0, 0, xw, xh);
            r->setPen(QPen(QColor("#1565C0"), 2));
            r->setBrush(QBrush(QColor("#1565C0")));
            r->setFlags(QGraphicsItem::ItemIsSelectable |
                        QGraphicsItem::ItemIsMovable     |
                        QGraphicsItem::ItemSendsGeometryChanges);
            r->setData(0, lid);
            r->setPos(p);
            addItem(r);
            m_items[lid] = r;
        }

        // ── leftPowerRail（左母线）────────────────────────────
        else if (tag == "leftPowerRail") {
            auto* r = new QGraphicsRectItem(0, 0, xw, xh);
            r->setPen(QPen(QColor("#1565C0"), 2));
            r->setBrush(QBrush(QColor("#1565C0")));
            r->setFlags(QGraphicsItem::ItemIsSelectable |
                        QGraphicsItem::ItemIsMovable     |
                        QGraphicsItem::ItemSendsGeometryChanges);
            r->setData(0, lid);
            r->setPos(p);
            addItem(r);
            m_items[lid] = r;

            QDomElement cpOut = e.firstChildElement("connectionPointOut");
            m_outPort[lid] = cpRelScene(cpOut, p);
        }

        // ── comment（注释框）──────────────────────────────────
        else if (tag == "comment") {
            QDomElement content = e.firstChildElement("content");
            QString txt;
            for (QDomElement ch = content.firstChildElement();
                 !ch.isNull(); ch = ch.nextSiblingElement()) {
                txt = ch.text().trimmed(); break;
            }
            auto* r = new QGraphicsRectItem(p.x(), p.y(), xw, xh);
            r->setPen(QPen(QColor("#BBBBBB"), 1, Qt::DashLine));
            r->setBrush(QBrush(QColor("#FFFDE7")));
            addItem(r);

            auto* t = new QGraphicsTextItem();
            QFont f("Arial");
            f.setPixelSize(qMax(18, (int)(xh * 0.05)));
            t->setFont(f);
            t->setTextWidth(xw - 8);
            t->setPlainText(txt);
            t->setDefaultTextColor(QColor("#555"));
            t->setPos(p.x() + 4, p.y() + 4);
            addItem(t);
        }
    }
}

void PlcOpenViewer::drawFbdWires(const QDomElement& body)
{
    for (QDomElement e = body.firstChildElement();
         !e.isNull(); e = e.nextSiblingElement())
    {
        const QString tag = e.tagName();
        int lid = e.attribute("localId","-1").toInt();

        auto processConn = [&](const QDomElement& cpIn, const QString& dstFp) {
            QDomNodeList conns = cpIn.elementsByTagName("connection");
            for (int k = 0; k < conns.count(); ++k) {
                QDomElement conn = conns.at(k).toElement();
                int     refId = conn.attribute("refLocalId","-1").toInt();
                QString fp    = conn.attribute("formalParameter","");

                // WireItem 提供宽点击区域（shape()）和选中高亮（paint()）
                auto* wire = new WireItem(QPointF(), QPointF());
                wire->setZValue(-1);
                addItem(wire);

                // 优先使用 XML 存储的折点路径（<position> 顺序 dst→src，绘制时反转）
                QDomNodeList posList = conn.elementsByTagName("position");
                if (posList.count() >= 2) {
                    QPainterPath path;
                    for (int j = posList.count() - 1; j >= 0; --j) {
                        QDomElement pos = posList.at(j).toElement();
                        QPointF pt(pos.attribute("x","0").toDouble() * kScale,
                                   pos.attribute("y","0").toDouble() * kScale);
                        if (j == posList.count() - 1)
                            path.moveTo(pt);
                        else
                            path.lineTo(pt);
                    }
                    wire->setPath(path);
                } else {
                    QPointF src = getOutputPortScene(refId, fp);
                    QPointF dst = getInputPortScene(lid, dstFp);
                    if (src.x() > -1e8 && dst.x() > -1e8)
                        wire->setPath(WireGeometry::path(WireGeometry::automatic(src, dst)));
                }

                FbdConn binding{refId, fp, lid, dstFp, wire, {}};
                binding.route = WireGeometry::points(wire->path());
                binding.sourceConnection = conn;
                m_connections << binding;
            }
        };

        if (tag == "block") {
            for (const auto& group : {"inputVariables", "inOutVariables"}) {
                const auto pins = e.firstChildElement(group);
                for (auto iv = pins.firstChildElement("variable"); !iv.isNull(); iv = iv.nextSiblingElement("variable"))
                    processConn(iv.firstChildElement("connectionPointIn"), iv.attribute("formalParameter"));
            }
        }
        else if (tag == "connector" || tag == "outVariable" || tag == "inOutVariable" || tag == "contact" || tag == "coil" || tag == "rightPowerRail") {
            processConn(e.firstChildElement("connectionPointIn"), "");
        }
    }
}

// ═══════════════════════════════════════════════════════════════
// SFC 渲染
// ═══════════════════════════════════════════════════════════════
void PlcOpenViewer::buildSfc(const QDomElement& body)
{
    createSfcItems(body);
    drawSfcWires(body);
}

QGraphicsTextItem* PlcOpenViewer::addLabel(const QString& text,
                                            const QRectF& rect,
                                            Qt::AlignmentFlag,
                                            int /*fontSize*/)
{
    auto* item = new QGraphicsTextItem(text);
    QFont f("Arial");
    f.setPixelSize(qMax(10, (int)(rect.height() * 0.18)));
    item->setFont(f);
    item->setDefaultTextColor(Qt::black);
    item->setPos(rect.x() + (rect.width()  - item->boundingRect().width())  / 2.0,
                 rect.y() + (rect.height() - item->boundingRect().height()) / 2.0);
    addItem(item);
    return item;
}

void PlcOpenViewer::createSfcItems(const QDomElement& body)
{
    // Graphical transition conditions may contain ordinary LD/FBD elements.
    createFbdItems(body);
    for(auto e=body.firstChildElement();!e.isNull();e=e.nextSiblingElement()) {
        if(!SfcItem::supports(e.tagName())) continue;
        auto* item=new SfcItem(e); const int id=e.attribute("localId").toInt();
        item->setData(0,id); item->setPos(absPos(e)); addItem(item); m_items[id]=item;
    }
}

void PlcOpenViewer::drawSfcWires(const QDomElement& body)
{
    drawFbdWires(body);
    for(auto* gi : m_items) {
        auto* target=dynamic_cast<SfcItem*>(gi); if(!target) continue;
        for(const auto& input : target->inputKeys()) {
            const auto cp=target->portElement(input,false);
            for(auto con=cp.firstChildElement("connection");!con.isNull();con=con.nextSiblingElement("connection")) {
                const int sourceId=con.attribute("refLocalId").toInt();
                QString sourcePort=con.attribute("formalParameter");
                QList<QPointF> route;
                for(auto p=con.firstChildElement("position");!p.isNull();p=p.nextSiblingElement("position"))
                    route.prepend(QPointF(p.attribute("x").toDouble()*kScale,p.attribute("y").toDouble()*kScale));
                if(auto* source=dynamic_cast<SfcItem*>(m_items.value(sourceId))) {
                    if(target->tag()=="actionBlock") sourcePort="action";
                    else {
                        qreal distance=1e100;
                        for(const auto& key : source->outputKeys()) {
                            if(key=="action") continue;
                            const auto declared=source->portElement(key,true).attribute("formalParameter");
                            if(!con.attribute("formalParameter").isEmpty() && declared==con.attribute("formalParameter")) { sourcePort=key; break; }
                            const auto d=QLineF(source->port(key,true),route.isEmpty() ? target->port(input,false) : route.first()).length();
                            if(d<distance) { distance=d; sourcePort=key; }
                        }
                    }
                }
                auto* wire=new WireItem({},{}); wire->setZValue(-1); addItem(wire);
                FbdConn binding{sourceId,sourcePort,target->data(0).toInt(),input,wire,route};
                if(route.size()<2) binding.route=automaticRoute(binding);
                binding.sourceConnection=con; wire->setPath(WireGeometry::path(binding.route)); m_connections<<binding;
            }
        }
    }
}

void PlcOpenViewer::addSfcItem(const QString& tag,const QPointF& pos)
{
    if(m_readOnly || !isSfc() || !SfcItem::supports(tag)) return;
    QSet<QString> names; QString firstStep;
    for(auto* gi : m_items) if(auto* item=dynamic_cast<SfcItem*>(gi); item && item->tag()=="step") {
        names.insert(item->element().attribute("name").toUpper());
        if(firstStep.isEmpty()) firstStep=item->element().attribute("name");
    }
    QString name;
    if(tag=="step") { int n=1; do { name=QString("Step%1").arg(n++); } while(names.contains(name.toUpper())); }
    if(tag=="jumpStep") name=firstStep;
    auto element=SfcItem::create(tag,name);
    if(tag=="step" && names.isEmpty()) element.setAttribute("initialStep","true");
    element.setAttribute("localId",m_nextLocalId++);
    auto* item=new SfcItem(element); item->setData(0,element.attribute("localId").toInt()); item->setData(1,tag);
    item->setPos(snapItemPosition(item,pos));
    m_undoStack->push(new AddItemCmd(this,item,tr("Add SFC Element")));
    clearSelection(); item->setSelected(true);
}

QString PlcOpenViewer::changeSfcProperties(SfcItem* item,const QString& xml)
{
    QDomDocument doc; if(!doc.setContent(xml)) return tr("Invalid SFC properties");
    const auto next=doc.documentElement(); const auto tag=item->tag();
    const auto oldName=item->element().attribute("name"), newName=next.attribute("name");
    const QRegularExpression identifier("^[A-Za-z_][A-Za-z0-9_]*$");
    if(tag=="step") {
        if(!identifier.match(newName).hasMatch()) return tr("Use a valid IEC identifier for the step name");
        for(auto* gi : m_items) if(auto* other=dynamic_cast<SfcItem*>(gi); other && other!=item && other->tag()=="step" &&
            other->element().attribute("name").compare(newName,Qt::CaseInsensitive)==0) return tr("Step name already exists");
    }
    if(tag=="jumpStep") {
        bool found=false;
        for(auto* gi : m_items) if(auto* other=dynamic_cast<SfcItem*>(gi); other && other->tag()=="step" &&
            other->element().attribute("name").compare(next.attribute("targetName"),Qt::CaseInsensitive)==0) found=true;
        if(!found) return tr("Target step does not exist");
    }
    SfcItem candidate(next);
    for(const auto& c : m_connections) if(c.wire && c.wire->scene()==this) {
        if(c.srcId==item->data(0).toInt() && !candidate.outputKeys().contains(c.srcParam)) return tr("Disconnect the wires from the pins to be removed first");
        if(c.dstId==item->data(0).toInt() && !candidate.inputKeys().contains(c.dstParam)) return tr("Disconnect the wires from the pins to be removed first");
    }
    if(item->xml()==doc.toString()) return {};
    m_undoStack->beginMacro(tr("Edit SFC Properties"));
    editItemText(item,item->xml(),doc.toString(),[item](const QString& value){item->setXml(value);});
    if(tag=="step" && oldName!=newName) for(auto* gi : m_items) {
        auto* jump=dynamic_cast<SfcItem*>(gi);
        if(!jump || jump->tag()!="jumpStep" || jump->element().attribute("targetName").compare(oldName,Qt::CaseInsensitive)!=0) continue;
        QDomDocument updated; updated.setContent(jump->xml()); updated.documentElement().setAttribute("targetName",newName);
        editItemText(jump,jump->xml(),updated.toString(),[jump](const QString& value){jump->setXml(value);});
    }
    m_undoStack->endMacro(); return {};
}

// ═══════════════════════════════════════════════════════════════
// 动态导线路由 & 序列化
// ═══════════════════════════════════════════════════════════════

QPointF PlcOpenViewer::getOutputPortScene(int lid, const QString& param) const
{
    QGraphicsItem* gi = m_items.value(lid);
    if (!gi) return {-1e9, -1e9};

    if (auto* sfc = dynamic_cast<SfcItem*>(gi)) return sfc->port(param,true);
    if (auto* fb = qgraphicsitem_cast<FunctionBlockItem*>(gi)) {
        int idx = param.isEmpty() ? 0 : fb->outputPortIndex(param);
        if (idx < 0) return {-1e9, -1e9};
        return (idx < fb->outputCount()) ? fb->outputPortPos(idx) : QPointF(-1e9, -1e9);
    }
    if (auto* link = dynamic_cast<ConnectorItem*>(gi)) return link->rightPort();
    if (auto* vb = qgraphicsitem_cast<VarBoxItem*>(gi))   return vb->rightPort();
    if (auto* ct = qgraphicsitem_cast<ContactItem*>(gi))  return ct->rightPort();
    if (auto* coil = qgraphicsitem_cast<CoilItem*>(gi)) return coil->rightPort();

    QRectF r = gi->sceneBoundingRect();
    return { r.right(), r.center().y() };
}

QPointF PlcOpenViewer::getInputPortScene(int lid, const QString& param) const
{
    QGraphicsItem* gi = m_items.value(lid);
    if (!gi) return {-1e9, -1e9};

    if (auto* sfc = dynamic_cast<SfcItem*>(gi)) return sfc->port(param,false);
    if (auto* fb = qgraphicsitem_cast<FunctionBlockItem*>(gi)) {
        int idx = param.isEmpty() ? 0 : fb->inputPortIndex(param);
        if (idx < 0) return {-1e9, -1e9};
        return (idx < fb->inputCount()) ? fb->inputPortPos(idx) : QPointF(-1e9, -1e9);
    }
    if (auto* link = dynamic_cast<ConnectorItem*>(gi)) return link->leftPort();
    if (auto* vb = qgraphicsitem_cast<VarBoxItem*>(gi))  return vb->leftPort();
    if (auto* ct = qgraphicsitem_cast<ContactItem*>(gi)) return ct->leftPort();
    if (auto* coil = qgraphicsitem_cast<CoilItem*>(gi)) return coil->leftPort();
    if (auto* rail = dynamic_cast<QGraphicsRectItem*>(gi)) return rail->mapToScene(rail->rect().left(), rail->rect().center().y());

    return {-1e9, -1e9};
}

void PlcOpenViewer::updateAllWires(int movedId)
{
    if (m_updatingWires) return;
    m_updatingWires = true;
    // Labels live in the foreground outside item bounds. Invalidate them
    // together when a move, addition or removal can change network numbering.
    if (!m_networksDirty && !m_networks.isEmpty()) {
        for (auto* view : views()) view->viewport()->update();
    }
    m_networksDirty = true;
    if (movedId < 0) {
        QHash<QString, int> calls;
        QList<FunctionBlockItem*> blocks;
        for (auto* item : m_items) {
            if (auto* block = dynamic_cast<FunctionBlockItem*>(item)) {
                blocks << block;
                if (!block->instanceName().isEmpty()) ++calls[block->instanceName().toUpper()];
            }
        }
        for (auto* block : blocks) block->setSharedInstance(calls.value(block->instanceName().toUpper()) > 1);
    }
    m_connectedInputs.clear();
    const WireRouter router(m_items);
    auto* moved = m_items.value(movedId);
    const auto affected = moved ? moved->sceneBoundingRect().adjusted(-15,-15,15,15) : QRectF();
    for (auto& c : m_connections) {
        if (!c.wire || c.wire->scene() != this) continue;
        m_connectedInputs.insert(c.dstId);
        if (moved && c.srcId != movedId && c.dstId != movedId && !c.detoured &&
            !c.wire->sceneBoundingRect().intersects(affected)) continue;
        // A drag is only a preview until released (or cancelled).
        if (m_wireDrag.connection >= 0 && c.wire == m_wireDragBefore.wire) continue;
        const auto src = getOutputPortScene(c.srcId, c.srcParam);
        const auto dst = getInputPortScene(c.dstId, c.dstParam);
        if (dst.x() < -1e8) { c.wire->setPath({}); continue; }
        if (src.x() < -1e8) {
            // Unrendered extensions may still carry valid logic. Only flag missing
            // nodes or unknown ports on a rendered block as broken.
            if (!m_items.contains(c.srcId) && m_importedTags.contains(c.srcId))
                continue;
            c.wire->setToolTip(tr("Invalid source %1 %2. Reconnect or delete the wire.").arg(c.srcId).arg(c.srcParam));
            c.wire->setPen(QPen(Qt::red, 2, Qt::DashLine));
            c.wire->setPath(WireGeometry::path({dst - QPointF(40, 0), dst}));
            continue;
        }
        if (!c.wire->toolTip().isEmpty()) {
            c.wire->setToolTip({});
            c.wire->setPen(QPen(QColor("#1A2E4A"), 2));
        }
        const auto preferred = WireGeometry::anchored(c.route, src, dst);
        const auto routed = router.avoid(preferred, terminal({c.srcId,c.srcParam,true}), terminal({c.dstId,c.dstParam,false}));
        c.detoured = routed != preferred;
        c.resolved = WireGeometry::path(routed);
        c.wire->setPath(c.resolved);
    }
    m_updatingWires = false;
    if (movedId < 0) update();
}

// ═══════════════════════════════════════════════════════════════
// 端口反向查找 & 线段几何判断
// ═══════════════════════════════════════════════════════════════

QList<PlcOpenViewer::Pin> PlcOpenViewer::pins(QGraphicsItem* gi) const
{
    QList<Pin> result;
    const int lid = gi->data(0).toInt();
    auto add = [&](const QString& name, bool out, QPointF p) {
        result.append({{lid, name, out}, p});
    };
    if (auto* sfc = dynamic_cast<SfcItem*>(gi)) {
        for(const auto& key : sfc->inputKeys()) add(key,false,sfc->port(key,false));
        for(const auto& key : sfc->outputKeys()) add(key,true,sfc->port(key,true));
    } else if (auto* fb = qgraphicsitem_cast<FunctionBlockItem*>(gi)) {
        for (int i = 0; i < fb->inputCount(); ++i)
            add(fb->inputPortName(i),  false, fb->inputPortPos(i));
        for (int i = 0; i < fb->outputCount(); ++i)
            add(fb->outputPortName(i), true,  fb->outputPortPos(i));
    } else if (auto* link = dynamic_cast<ConnectorItem*>(gi)) {
        add({}, link->isContinuation(), link->isContinuation() ? link->rightPort() : link->leftPort());
    } else if (auto* vb = qgraphicsitem_cast<VarBoxItem*>(gi)) {
        if (vb->role() != VarBoxItem::OutVar)
            add({}, true,  vb->rightPort());
        if (vb->role() != VarBoxItem::InVar)
            add({}, false, vb->leftPort());
    } else if (auto* ct = qgraphicsitem_cast<ContactItem*>(gi)) {
        add({}, false, ct->leftPort());
        add({}, true,  ct->rightPort());
    } else if (auto* coil = qgraphicsitem_cast<CoilItem*>(gi)) {
        add({}, false, coil->leftPort());
        add({}, true,  coil->rightPort());
    } else if (dynamic_cast<QGraphicsRectItem*>(gi)) {
        if (gi->data(1).toString() == "rightPowerRail") add({}, false, getInputPortScene(lid, {}));
        else add({}, true, getOutputPortScene(lid, {}));
    }
    return result;
}

PlcOpenViewer::PortRef PlcOpenViewer::findPortAt(const QPointF& pos, qreal radius) const
{
    PortRef best;
    qreal distance = radius;
    for (auto* item : m_items) {
        for (const auto& pin : pins(item)) {
            const auto d = QLineF(pos, pin.position).length();
            if (d < distance) { best = pin.ref; distance = d; }
        }
    }
    return best;
}

namespace {
// A port may have a fractional offset in a PLCopen drawing. Prefer its exact
// axis over the fine grid, but never pull a handle back by a whole step.
struct SnapAxis {
    qreal offset;
    qreal distance = CanvasGrid::step / 2.;
    void align(qreal difference) {
        if (qAbs(difference) < distance) {
            distance = qAbs(difference);
            offset = difference;
        }
    }
};
}

QPointF PlcOpenViewer::snapItemPosition(QGraphicsItem* item, QPointF pos) const
{
    const auto own = pins(item);
    if (own.isEmpty()) return CanvasGrid::snap(pos);
    const auto shift = pos - item->pos();
    const auto primary = own.first().position + shift;
    const auto grid = CanvasGrid::snap(primary) - primary;
    SnapAxis x{grid.x()}, y{grid.y()};
    const int id = item->data(0).toInt();
    QSet<QGraphicsItem*> attached;
    if (item->scene() == this) {
        for (const auto& c : m_connections) {
            if (!c.wire || c.wire->scene() != this || (c.srcId != id && c.dstId != id)) continue;
            attached.insert(c.wire);
            const bool output = c.srcId == id;
            if (m_dragStartPos.contains(m_items.value(output ? c.dstId : c.srcId))) continue;
            const PortRef src{c.srcId,c.srcParam,true}, dst{c.dstId,c.dstParam,false};
            const auto diff = portPosition(output ? dst : src) - portPosition(output ? src : dst) - shift;
            if (portDirection(output ? src : dst).x()) y.align(diff.y());
            else x.align(diff.x());
        }
    }
    const auto nearby = item->sceneBoundingRect().translated(shift).adjusted(-200,-200,200,200);
    for (auto* other : items(nearby, Qt::IntersectsItemBoundingRect)) {
        if (other == item || m_dragStartPos.contains(other) || attached.contains(other)) continue;
        if (auto* wire = dynamic_cast<WireItem*>(other)) {
            const auto route = WireGeometry::points(wire->path());
            for (int i = 1; i < route.size(); ++i) {
                const auto a = route[i-1], b = route[i];
                for (const auto& pin : own) {
                    const auto p = pin.position + shift;
                    if (WireGeometry::distanceToSegment(p,a,b) > 40) continue;
                    if (a.y() == b.y()) y.align(a.y()-p.y());
                    if (a.x() == b.x()) x.align(a.x()-p.x());
                }
            }
        } else if (dynamic_cast<BaseItem*>(other)) {
            for (const auto& target : pins(other)) for (const auto& pin : own) {
                if (target.ref.isOutput == pin.ref.isOutput) continue;
                const auto diff = target.position - pin.position - shift;
                if (portDirection(target.ref).x()) y.align(diff.y());
                else x.align(diff.x());
            }
        }
    }
    return pos + QPointF(x.offset, y.offset);
}

QPointF PlcOpenViewer::snapWirePoint(QPointF pos, const QList<QPointF>& route) const
{
    const auto grid = CanvasGrid::snap(pos) - pos;
    SnapAxis x{grid.x()}, y{grid.y()};
    auto align = [&](QPointF p) { x.align(p.x()-pos.x()); y.align(p.y()-pos.y()); };
    if (!route.isEmpty()) { align(route.first()); align(route.last()); }
    for (auto* item : items(QRectF(pos, QSizeF()).adjusted(-200,-200,200,200), Qt::IntersectsItemBoundingRect))
        if (dynamic_cast<BaseItem*>(item)) for (const auto& pin : pins(item)) align(pin.position);
    return pos + QPointF(x.offset, y.offset);
}

QPointF PlcOpenViewer::portPosition(const PortRef& port) const
{
    return port.isOutput ? getOutputPortScene(port.lid, port.param) : getInputPortScene(port.lid, port.param);
}

QPointF PlcOpenViewer::portDirection(const PortRef& port) const
{
    if(auto* sfc=dynamic_cast<SfcItem*>(m_items.value(port.lid))) return sfc->portDirection(port.param,port.isOutput);
    return {port.isOutput ? 1. : -1.,0};
}

bool PlcOpenViewer::compatiblePorts(const PortRef& a,const PortRef& b,int ignored) const
{
    if(!a.valid() || !b.valid() || a.lid==b.lid || a.isOutput==b.isOutput) return false;
    const auto src=a.isOutput ? a : b, dst=a.isOutput ? b : a;
    if (!isSfc()) {
        // Check the existing and proposed sources on both drawing and reconnect.
        auto allowsParallel = [&](const PortRef& port) {
            auto* item = m_items.value(port.lid);
            if (auto* block = dynamic_cast<FunctionBlockItem*>(item)) {
                if (block->isInOutPort(port.param)) return false;
                const auto def = BlockLibrary::lookup(block->blockType(), m_project);
                return GraphCompiler::acceptsParallel(def.type(!port.isOutput, port.param));
            }
            if (auto* box = dynamic_cast<VarBoxItem*>(item)) {
                GraphCompiler::Context context;
                if (m_pou) for (const auto& v : m_pou->variables)
                    context.variables.insert(v.name.toUpper(), v.type.toUpper());
                return GraphCompiler::acceptsParallel(context.expressionType(box->expression()));
            }
            return true;
        };
        for (int i = 0; i < m_connections.size(); ++i) {
            const auto& c = m_connections[i];
            if (i == ignored || !c.wire || c.wire->scene() != this || c.dstId != dst.lid ||
                c.dstParam.compare(dst.param, Qt::CaseInsensitive) != 0) continue;
            if (!allowsParallel(dst) || !allowsParallel(src) || !allowsParallel({c.srcId, c.srcParam, true}))
                return false;
        }
        return true;
    }
    auto* source=dynamic_cast<SfcItem*>(m_items.value(src.lid));
    auto* target=dynamic_cast<SfcItem*>(m_items.value(dst.lid));
    if(dst.param=="condition") { if(source) return false; }
    else if(source && target) {
        if((src.param=="action") != (target->tag()=="actionBlock")) return false;
        if(!SfcGraph::allowed(source->tag(),target->tag())) return false;
    } else if(source || target) return false;
    for(int i=0;i<m_connections.size();++i) {
        const auto& c=m_connections[i];
        if(i==ignored || !c.wire || c.wire->scene()!=this) continue;
        if(c.dstId==dst.lid && c.dstParam==dst.param) return false;
        if(source && src.param!="action" && c.srcId==src.lid && c.srcParam==src.param) return false;
    }
    return true;
}

WireRouter::Terminal PlcOpenViewer::terminal(const PortRef& port) const
{
    return {port.lid, port.valid() ? portDirection(port) : QPointF()};
}

QList<QPointF> PlcOpenViewer::finishRoute(const PortRef& end) const
{
    const auto direction=portDirection(end); const auto pos=portPosition(end);
    if(qAbs(direction.y())>.5) {
        QList<QPointF> rotated; for(const auto& p : m_wirePoints) rotated<<QPointF(p.y(),p.x());
        auto result=WireGeometry::finish(rotated,{pos.y(),pos.x()},direction.y()>0);
        for(auto& p : result) p={p.y(),p.x()};
        return result;
    }
    return WireGeometry::finish(m_wirePoints,pos,direction.x()>0);
}

QList<QPointF> PlcOpenViewer::automaticRoute(const FbdConn& c) const
{
    const auto src=getOutputPortScene(c.srcId,c.srcParam), dst=getInputPortScene(c.dstId,c.dstParam);
    const auto dir=portDirection({c.srcId,c.srcParam,true});
    if(qAbs(dir.y())>.5) {
        auto result=WireGeometry::automatic({src.y(),src.x()},{dst.y(),dst.x()});
        for(auto& p : result) p={p.y(),p.x()};
        return result;
    }
    return WireGeometry::automatic(src,dst);
}

qreal PlcOpenViewer::sceneTolerance(qreal pixels) const
{
    if (views().isEmpty()) return pixels;
    const auto t = views().first()->viewportTransform();
    const auto scale = qSqrt(t.m11()*t.m11() + t.m12()*t.m12());
    return pixels / qMax(scale, .05);
}

PlcOpenViewer::WireHit PlcOpenViewer::hitWire(const QPointF& pos) const
{
    WireHit best;
    // Selected wire wins at shared endpoints/crossings. Handles only appear on
    // selected wires, so clicking a block port cannot silently detach a branch.
    for (bool selected : {true, false}) {
        qreal nearest = sceneTolerance(7);
        for (int i = 0; i < m_connections.size(); ++i) {
            auto* wire = m_connections[i].wire;
            if (!wire || wire->scene() != this || wire->isSelected() != selected) continue;
            if (!wire->sceneBoundingRect().adjusted(-nearest,-nearest,nearest,nearest).contains(pos)) continue;
            const auto points = WireGeometry::points(wire->path());
            if (selected) for (int j = 0; j < points.size(); ++j) {
                const auto d = QLineF(pos, points[j]).length();
                if (d < nearest) { nearest = d; best = {i, j, -1}; }
            }
            if (best.vertex >= 0) continue;
            for (int j = 0; j+1 < points.size(); ++j) {
                const auto d = WireGeometry::distanceToSegment(pos, points[j], points[j+1]);
                if (d < nearest) { nearest = d; best = {i, -1, j}; }
            }
        }
        if (best.connection >= 0) return best;
    }
    return best;
}

void PlcOpenViewer::cancelWireGesture()
{
    if (m_wireDrag.connection >= 0) {
        m_wireDrag = {};
        updateAllWires();
    }
    if (m_tempWire) { removeItem(m_tempWire); delete m_tempWire; m_tempWire = nullptr; }
    m_wirePoints.clear(); m_wireHistory.clear(); m_wireStart = {};
    m_showPortSnap = false;
    for (auto* view : views()) view->unsetCursor();
    update();
}

void PlcOpenViewer::setMode(EditorMode mode)
{
    cancelWireGesture();
    if(isSfc() && mode>Mode_AddContact_N && mode<Mode_AddWire) mode=Mode_Select;
    if(!isSfc() && mode>=Mode_SfcStep) mode=Mode_Select;
    LadderScene::setMode(mode);
}

void PlcOpenViewer::previewWire(const QPointF& pos)
{
    m_wirePointer = pos;
    const auto port = findPortAt(pos, sceneTolerance(12));
    const bool compatible = port.valid() && (!m_wireStart.valid() || compatiblePorts(m_wireStart,port));
    m_showPortSnap = compatible;
    m_portSnapPos = compatible ? portPosition(port) : pos;
    if (m_tempWire) {
        const QPointF end = compatible ? m_portSnapPos : snapWirePoint(pos,m_wirePoints);
        const auto draft = compatible ? finishRoute(port) : WireGeometry::extend(m_wirePoints,end,m_verticalFirst);
        m_tempWire->setPath(WireGeometry::path(WireRouter(m_items).avoid(
            draft, terminal(m_wireStart), terminal(compatible ? port : PortRef{}))));
    }
    update();
}

void PlcOpenViewer::commitRoute(int index, const QList<QPointF>& route, const QString& label)
{
    const auto before = m_connections[index];
    auto after = before; after.route = WireGeometry::simplified(route);
    if (WireGeometry::path(after.route) == before.wire->path()) return;
    m_undoStack->push(new ChangeWireCmd(this, before.wire, before, after, label));
}

void PlcOpenViewer::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    if (m_readOnly) { LadderScene::mousePressEvent(event); return; }
    const auto pos = event->scenePos();
    if(isSfc() && m_mode>=Mode_SfcStep && event->button()==Qt::LeftButton) {
        const QStringList tags{"step","transition","actionBlock","jumpStep","selectionDivergence","selectionConvergence","simultaneousDivergence","simultaneousConvergence"};
        addSfcItem(tags.value(m_mode-Mode_SfcStep),pos); event->accept(); return;
    }
    if (m_mode == Mode_AddWire) {
        if (event->button() == Qt::RightButton) {
            if (m_tempWire) cancelWireGesture(); else setMode(Mode_Select);
        } else if (event->button() == Qt::LeftButton) {
            const auto port = findPortAt(pos, sceneTolerance(12));
            if (!m_tempWire) {
                if (!port.valid()) { QToolTip::showText(event->screenPos(), tr("Start a wire at a component port")); event->accept(); return; }
                m_wireStart = port; m_verticalFirst = false;
                const auto start = portPosition(port);
                m_wirePoints = {start,start+portDirection(port)*20};
                m_tempWire = new WireItem(m_wirePoints.first(), m_wirePoints.first());
                m_tempWire->setFlag(QGraphicsItem::ItemIsSelectable, false);
                m_tempWire->setZValue(-.5); addItem(m_tempWire);
            } else if (port.valid()) {
                if (!compatiblePorts(m_wireStart,port)) {
                    QToolTip::showText(event->screenPos(), isSfc()
                        ? tr("Incompatible or occupied SFC ports. Use a branch element to split a path.")
                        : tr("Connect an output to another element's input. Only Boolean signals can be connected in parallel."));
                    event->accept(); return;
                }
                auto route = finishRoute(port);
                const auto src = m_wireStart.isOutput ? m_wireStart : port;
                const auto dst = m_wireStart.isOutput ? port : m_wireStart;
                if (!m_wireStart.isOutput) std::reverse(route.begin(), route.end());
                for (const auto& c : m_connections) if (c.wire && c.wire->scene() == this &&
                    c.srcId == src.lid && c.srcParam == src.param && c.dstId == dst.lid && c.dstParam == dst.param) {
                    QToolTip::showText(event->screenPos(), tr("These ports are already connected"));
                    event->accept(); return;
                }
                auto* wire = m_tempWire; m_tempWire = nullptr;
                removeItem(wire); wire->setPath(WireGeometry::path(route));
                wire->setFlag(QGraphicsItem::ItemIsSelectable, true); wire->setZValue(-1);
                FbdConn connection{src.lid, src.param, dst.lid, dst.param, wire, route};
                m_wirePoints.clear(); m_wireHistory.clear(); m_wireStart = {}; m_showPortSnap = false;
                m_undoStack->push(new AddWireCmd(this, wire, connection));
            } else {
                m_wireHistory << m_wirePoints;
                const auto end = snapWirePoint(pos,m_wirePoints);
                m_wirePoints = WireGeometry::extend(m_wirePoints, end, m_verticalFirst);
            }
            previewWire(pos);
        }
        event->accept(); return;
    }
    if (m_mode == Mode_Select && event->button() == Qt::LeftButton && !(event->modifiers() & Qt::ControlModifier)) {
        const auto hit = hitWire(pos);
        // Item interiors retain normal selection/move behavior.
        bool overItem = false;
        for (auto* gi : items(pos)) if (dynamic_cast<BaseItem*>(gi)) { overItem = true; break; }
        if (hit.connection >= 0 && (!overItem || hit.vertex >= 0)) {
            auto& c = m_connections[hit.connection];
            clearSelection(); c.wire->setSelected(true);
            m_wireDrag = hit; m_wireDragBefore = c;
            m_dragRoute = WireGeometry::points(c.wire->path());
            m_wireDragOrigin = pos; m_dragStartPos.clear();
            event->accept(); update(); return;
        }
    }
    LadderScene::mousePressEvent(event);
}

void PlcOpenViewer::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
    if (m_readOnly) { LadderScene::mouseMoveEvent(event); return; }
    const auto pos = event->scenePos();
    if (m_wireDrag.connection >= 0) {
        auto& c = m_connections[m_wireDrag.connection];
        QList<QPointF> route;
        PortRef start{c.srcId,c.srcParam,true}, end{c.dstId,c.dstParam,false};
        const auto vertex = m_wireDrag.vertex;
        if (vertex == 0 || vertex == m_dragRoute.size()-1) {
            const auto port = findPortAt(pos, sceneTolerance(12));
            const bool source = vertex == 0;
            const PortRef opposite=source ? PortRef{c.dstId,c.dstParam,false} : PortRef{c.srcId,c.srcParam,true};
            m_showPortSnap = compatiblePorts(port,opposite,m_wireDrag.connection);
            (source ? start : end) = m_showPortSnap ? port : PortRef{};
            m_portSnapPos = m_showPortSnap ? portPosition(port) : pos;
            route = WireGeometry::anchored(m_dragRoute, source ? m_portSnapPos : m_dragRoute.first(), source ? m_dragRoute.last() : m_portSnapPos);
        } else {
            auto delta = pos-m_wireDragOrigin;
            if (!(event->modifiers() & Qt::AltModifier)) {
                auto anchor = m_dragRoute[vertex >= 0 ? vertex : m_wireDrag.segment];
                if (vertex < 0) {
                    // Look for nearby pins at the grab point even on very long segments.
                    if (anchor.y() == m_dragRoute[m_wireDrag.segment+1].y()) anchor.setX(m_wireDragOrigin.x());
                    else anchor.setY(m_wireDragOrigin.y());
                }
                delta = CanvasGrid::dragDelta(delta, snapWirePoint(anchor + delta, m_dragRoute) - anchor);
            }
            route = qAbs(delta.x()) + qAbs(delta.y()) < .01 ? m_dragRoute
                : vertex >= 0 ? WireGeometry::moveVertex(m_dragRoute, vertex, delta)
                : WireGeometry::moveSegment(m_dragRoute, m_wireDrag.segment, delta);
        }
        c.wire->setPath(WireGeometry::path(WireRouter(m_items).avoid(route,terminal(start),terminal(end))));
        event->accept(); update(); return;
    }
    if (m_mode == Mode_AddWire) { previewWire(pos); event->accept(); return; }
    if (m_mode == Mode_Select && !mouseGrabberItem()) {
        const auto hit = hitWire(pos);
        auto cursor = Qt::ArrowCursor;
        if (hit.vertex >= 0) cursor = Qt::SizeAllCursor;
        else if (hit.segment >= 0) {
            auto points = WireGeometry::points(m_connections[hit.connection].wire->path());
            cursor = qAbs(points[hit.segment].x()-points[hit.segment+1].x()) < .01 ? Qt::SizeHorCursor : Qt::SizeVerCursor;
        }
        for (auto* view : views()) view->setCursor(cursor);
    }
    LadderScene::mouseMoveEvent(event);
}

void PlcOpenViewer::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    if (m_wireDrag.connection >= 0 && event->button() == Qt::LeftButton) {
        // Release may arrive without a final move event.
        mouseMoveEvent(event);
        const auto hit = m_wireDrag;
        auto before = m_wireDragBefore, after = before;
        const bool endpoint = hit.vertex == 0 || hit.vertex == m_dragRoute.size()-1;
        bool valid = true;
        if (endpoint) {
            const auto port = findPortAt(event->scenePos(), sceneTolerance(12));
            const bool source = hit.vertex == 0;
            const PortRef opposite=source ? PortRef{before.dstId,before.dstParam,false} : PortRef{before.srcId,before.srcParam,true};
            valid = compatiblePorts(port,opposite,hit.connection);
            if (valid) {
                if (source) { after.srcId = port.lid; after.srcParam = port.param; }
                else { after.dstId = port.lid; after.dstParam = port.param; }
                for (int i=0; i<m_connections.size(); ++i) {
                    const auto& c = m_connections[i];
                    if (i != hit.connection && c.wire && c.wire->scene() == this &&
                        c.srcId == after.srcId && c.srcParam == after.srcParam &&
                        c.dstId == after.dstId && c.dstParam == after.dstParam) valid = false;
                }
            }
        }
        const bool geometryChanged = before.wire->path() != WireGeometry::path(m_dragRoute);
        after.route = WireGeometry::simplified(WireGeometry::points(before.wire->path()));
        const bool changed = after.srcId != before.srcId || after.dstId != before.dstId ||
            after.srcParam != before.srcParam || after.dstParam != before.dstParam ||
            geometryChanged;
        m_wireDrag = {}; m_showPortSnap = false;
        if (valid && changed) m_undoStack->push(new ChangeWireCmd(this, before.wire, before, after,
            endpoint ? tr("Reconnect Wire") : tr("Edit Wire Route")));
        else updateAllWires();
        for (auto* view : views()) view->unsetCursor();
        event->accept(); return;
    }
    LadderScene::mouseReleaseEvent(event);
}

void PlcOpenViewer::keyPressEvent(QKeyEvent* event)
{
    if (m_readOnly) { LadderScene::keyPressEvent(event); return; }
    if (event->key() == Qt::Key_Escape && (m_tempWire || m_wireDrag.connection >= 0)) {
        cancelWireGesture(); event->accept(); return;
    }
    if (m_tempWire) {
        if (event->key() == Qt::Key_Backspace) {
            if (!m_wireHistory.isEmpty()) m_wirePoints = m_wireHistory.takeLast();
            previewWire(m_wirePointer); event->accept(); return;
        }
        if (event->key() == Qt::Key_Space) {
            m_verticalFirst = !m_verticalFirst;
            previewWire(m_wirePointer); event->accept(); return;
        }
    }
    if (m_wireDrag.connection >= 0 && (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace)) cancelWireGesture();
    LadderScene::keyPressEvent(event);
}

bool PlcOpenViewer::inputConnected(int id, const QString& pin) const
{
    for (const auto& c : m_connections)
        if (c.dstId==id && c.wire && c.wire->scene()==this && !c.dstParam.compare(pin,Qt::CaseInsensitive))
            return true;
    return false;
}

bool PlcOpenViewer::canStartRung(int id) const
{
    if (m_readOnly || m_bodyLanguage != "LD" || !dynamic_cast<ContactItem*>(m_items.value(id))) return false;
    for (const auto& c : m_connections)
        if (c.dstId == id && c.wire && c.wire->scene() == this) return false;
    return true;
}

void PlcOpenViewer::startRung(int id)
{
    if (!canStartRung(id)) return;
    const auto dst = getInputPortScene(id, {});
    auto* source = new VarBoxItem("TRUE", VarBoxItem::InVar);
    const auto size = source->boundingRect().size();
    QPointF pos = dst - QPointF(size.width() + 40, size.height() / 2);
    while (!items(QRectF(pos, size).adjusted(-4,-4,4,4)).isEmpty())
        pos.ry() += size.height() + 20;
    source->setPos(pos);
    const int srcId = m_nextLocalId++;
    source->setData(0, srcId);
    m_undoStack->beginMacro(tr("Set as Rung Start"));
    m_undoStack->push(new AddItemCmd(this, source, tr("Add TRUE Input")));
    // Imported scenes can have less left margin than the new input's width.
    setSceneRect(sceneRect().united(source->sceneBoundingRect().adjusted(-40, -40, 40, 40)));
    auto* wire = new WireItem(source->rightPort(), dst);
    wire->setZValue(-1);
    FbdConn connection{srcId, {}, id, {}, wire, {}};
    connection.route = automaticRoute(connection);
    wire->setPath(WireGeometry::path(connection.route));
    m_undoStack->push(new AddWireCmd(this, wire, connection));
    m_undoStack->endMacro();
}

void PlcOpenViewer::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
    if (m_mode == Mode_AddWire || m_wireDrag.connection >= 0) { event->accept(); return; }
    if (!m_readOnly && !isSfc() && sceneTolerance(1) <= 1./.32) {
        const auto& list = networks();
        for (int i=0; i<list.size(); ++i) {
            if (!list[i].label.contains(event->scenePos())) continue;
            if (auto* top=itemAt(event->scenePos(),QTransform()); dynamic_cast<BaseItem*>(top)) break;
            QMenu menu;
            menu.addAction(tr("Edit network %1 comment…").arg(i+1));
            if (menu.exec(event->screenPos())) editNetworkComment(i);
            event->accept();
            return;
        }
    }
    const auto hit = hitWire(event->scenePos());
    if(isSfc() && hit.connection<0) {
        for(auto* gi : items(event->scenePos())) if(dynamic_cast<BaseItem*>(gi)) { LadderScene::contextMenuEvent(event); return; }
        QMenu menu;
        const QStringList tags{"step","transition","actionBlock","jumpStep","selectionDivergence","selectionConvergence","simultaneousDivergence","simultaneousConvergence"};
        const QStringList labels{tr("Add Step"),tr("Add Transition"),tr("Add Action Block"),tr("Add Jump"),tr("Add Selection Divergence"),tr("Add Selection Convergence"),tr("Add Simultaneous Divergence"),tr("Add Simultaneous Convergence")};
        for(int i=0;i<tags.size();++i) menu.addAction(labels[i])->setData(tags[i]);
        if(auto* chosen=menu.exec(event->screenPos())) addSfcItem(chosen->data().toString(),event->scenePos());
        event->accept(); return;
    }
    if (m_readOnly || hit.connection < 0) { LadderScene::contextMenuEvent(event); return; }
    auto& c = m_connections[hit.connection];
    clearSelection(); c.wire->setSelected(true);
    QMenu menu;
    auto* detour = menu.addAction(tr("Add Wire Detour")); detour->setEnabled(hit.segment >= 0);
    auto* reset = menu.addAction(tr("Reset Wire Route"));
    menu.addSeparator(); auto* remove = menu.addAction(tr("Delete Wire"));
    const auto chosen = menu.exec(event->screenPos());
    if (chosen == reset) commitRoute(hit.connection, automaticRoute(c), tr("Reset Wire Route"));
    else if (chosen == detour && hit.segment >= 0) {
        auto route = WireGeometry::points(c.wire->path());
        const auto a = route[hit.segment], b = route[hit.segment+1];
        const auto p = a+(b-a)/3, q = a+2*(b-a)/3;
        const QPointF shift = qAbs(a.y()-b.y()) < .01 ? QPointF(0,GridSize*2) : QPointF(GridSize*2,0);
        int at = hit.segment+1;
        for (const auto& v : {p,p+shift,q+shift,q}) route.insert(at++,v);
        commitRoute(hit.connection, route, tr("Add Wire Bends"));
    } else if (chosen == remove) m_undoStack->push(new DeleteItemsCmd(this, {c.wire}, tr("Delete Wire")));
    event->accept();
}

void PlcOpenViewer::drawForeground(QPainter* painter, const QRectF& rect)
{
    paintNetworks(painter, rect);
    paintOnline(painter);
    paintDebugMarks(painter);
    if (m_readOnly) return;
    painter->save();
    const qreal scale = qMax(qSqrt(qPow(painter->worldTransform().m11(),2)+qPow(painter->worldTransform().m12(),2)), .05);
    QPen pen(QColor("#0078D7"), 1.3); pen.setCosmetic(true);
    painter->setPen(pen); painter->setBrush(Qt::white);
    if (!isSfc()) {
        const auto visible=rect.adjusted(-5/scale,-5/scale,5/scale,5/scale);
        painter->save();
        QPen missing(QColor("#C43528"), 2);
        missing.setCosmetic(true);
        painter->setPen(missing);
        for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
            if (m_connectedInputs.contains(it.key()) || !visible.intersects(it.value()->sceneBoundingRect())) continue;
            auto* item = it.value();
            const auto* box = dynamic_cast<VarBoxItem*>(item);
            const auto* link = dynamic_cast<ConnectorItem*>(item);
            if ((m_bodyLanguage == "LD" && dynamic_cast<ContactItem*>(item)) ||
                dynamic_cast<CoilItem*>(item) || (box && box->role() != VarBoxItem::InVar) ||
                (link && !link->isContinuation()))
                painter->drawEllipse(getInputPortScene(it.key(), {}), 4/scale, 4/scale);
        }
        painter->restore();
    }
    if (m_mode == Mode_Select) for (const auto& c : m_connections) {
        if (!c.wire || c.wire->scene() != this || !c.wire->isSelected()) continue;
        const auto points = WireGeometry::points(c.wire->path());
        const qreal r = 4/scale;
        for (int i = 0; i < points.size(); ++i) {
            if (i == 0 || i == points.size()-1) painter->drawEllipse(points[i],r,r);
            else painter->drawRect(QRectF(points[i]-QPointF(r,r),QSizeF(2*r,2*r)));
        }
    }
    if (m_showPortSnap) {
        pen.setColor(QColor("#00AA44")); painter->setPen(pen); painter->setBrush(QColor(0,170,68,60));
        painter->drawEllipse(m_portSnapPos,7/scale,7/scale);
    }
    painter->restore();
    Q_UNUSED(rect);
}

// ── 空白画布初始化 ─────────────────────────────────────────────
void PlcOpenViewer::initEmpty(const QString& lang)
{
    const QSignalBlocker blocker(this);
    m_wireTimer->stop();
    m_connections.clear();
    m_networkNotes.clear();
    m_networksDirty = true;
    m_importedTags.clear();
    m_undoStack->clear();
    m_tempWire = nullptr;
    m_wirePoints.clear();
    m_dragStartPos.clear();
    m_wireDrag = {};
    m_wireHistory.clear();
    m_wireStart = {};
    clear();
    m_outPort.clear();
    m_namedOutPort.clear();
    m_items.clear();

    m_bodyLanguage = lang.toUpper().isEmpty() ? "LD" : lang.toUpper();
    m_readOnly = false;
    m_mode = Mode_Select;
    m_unparsedBody.clear();
    m_bodyDoc      = QDomDocument();
    m_bodyDoc.appendChild(m_bodyDoc.createElement(m_bodyLanguage));

    if (m_readOnly || m_bodyLanguage != "LD") return;

    // 左电源母线（放在左上角，用户可自由移动）
    auto* rail = new QGraphicsRectItem(0, 0, 8, 240);
    rail->setPen(QPen(QColor("#1565C0"), 2));
    rail->setBrush(QBrush(QColor("#1565C0")));
    rail->setFlag(QGraphicsItem::ItemIsSelectable, true);
    rail->setFlag(QGraphicsItem::ItemIsMovable, true);
    rail->setPos(40, 40);
    int lid = m_nextLocalId++;
    rail->setData(0, lid);
    rail->setData(1, "leftPowerRail");
    m_items[lid] = rail;
    addItem(rail);
    trackEditorItem(rail);
}

bool PlcOpenViewer::selectElement(int localId)
{
    auto* item = m_items.value(localId);
    if (!item || item->scene() != this) return false;
    clearSelection();
    item->setSelected(true);
    item->ensureVisible();
    return true;
}

static QString wireKey(int src, const QString& output, int dst, const QString& input)
{
    // SFC fan-out indices are visual. PLCopen identifies each flow by the
    // predecessor step and its destination input. Action ports are distinct.
    const auto pin = output.startsWith("out:", Qt::CaseInsensitive) ? QString() : output.toUpper();
    return QString("%1:%2>%3:%4").arg(src).arg(pin).arg(dst).arg(input.toUpper());
}

QString PlcOpenViewer::targetKey(const QJsonObject& location)
{
    if (location.contains("node")) return QString::number(location["node"].toInt());
    return wireKey(location["src"].toInt(), location["output"].toString(),
                   location["dst"].toInt(), location["input"].toString());
}

QString PlcOpenViewer::selectedTarget() const
{
    const auto selected = selectedItems();
    if (selected.size() != 1) return {};
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it)
        if (it.value() == selected.first()) return QString::number(it.key());
    for (const auto& c : m_connections)
        if (c.wire == selected.first()) return wireKey(c.srcId, c.srcParam, c.dstId, c.dstParam);
    return {};
}

QGraphicsItem* PlcOpenViewer::targetItem(const QString& key) const
{
    bool node;
    const int id = key.toInt(&node);
    if (node) return m_items.value(id);
    for (const auto& c : m_connections)
        if (c.wire && c.wire->scene() == this && key == wireKey(c.srcId, c.srcParam, c.dstId, c.dstParam))
            return c.wire;
    return nullptr;
}

bool PlcOpenViewer::selectTarget(const QString& key)
{
    auto* item = targetItem(key);
    if (!item || item->scene() != this) return false;
    clearSelection();
    item->setSelected(true);
    item->ensureVisible();
    return true;
}

void PlcOpenViewer::setDebugMarks(const QMap<QString, QColor>& marks)
{
    if (m_debugMarks == marks) return;
    m_debugMarks = marks;
    update();
}

void PlcOpenViewer::paintDebugMarks(QPainter* painter) const
{
    if (m_debugMarks.isEmpty()) return;
    painter->save();
    for (auto it = m_debugMarks.cbegin(); it != m_debugMarks.cend(); ++it) {
        auto* item = targetItem(it.key());
        if (!item || item->scene() != this) continue;
        QPen pen(it.value(), 3);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        QPointF dot;
        if (auto* wire = dynamic_cast<QGraphicsPathItem*>(item); wire && it.key().contains('>')) {
            const auto path = wire->sceneTransform().map(wire->path());
            painter->drawPath(path);
            dot = path.pointAtPercent(0.5);
        } else {
            const auto box = item->sceneBoundingRect().adjusted(-5, -5, 5, 5);
            painter->drawRoundedRect(box, 3, 3);
            dot = box.topLeft();
        }
        painter->setPen(Qt::white);
        painter->setBrush(it.value());
        painter->drawEllipse(dot, 5, 5);
    }
    painter->restore();
}

void PlcOpenViewer::setOnlineValues(const QMap<QString,QVariant>& values)
{
    if (m_onlineValues == values) return;
    m_onlineValues = values;
    update();
}
void PlcOpenViewer::paintOnline(QPainter* painter) const {
    if(m_onlineValues.isEmpty())return;
    painter->save();QPen pen(QColor("#16a34a"),3);pen.setCosmetic(true);
    for(auto it=m_items.cbegin();it!=m_items.cend();++it) {
        auto* item=it.value();if(!item || item->scene()!=this)continue;
        QStringList labels;QVariant active;
        if(auto* sfc=dynamic_cast<SfcItem*>(item);sfc && sfc->tag()=="step") {
            const auto key=sfc->element().attribute("name").toUpper()+".X";
            if(m_onlineValues.contains(key)){active=m_onlineValues[key];labels<<DebugValue::text(active);}
        } else {
            const QString key=QString("TIZI_DEBUG_%1").arg(it.key());
            for(auto v=m_onlineValues.cbegin();v!=m_onlineValues.cend();++v)if(v.key()==key || v.key().startsWith(key+"_")) {
                labels<<(v.key()==key?QString():v.key().mid(key.size()+1)+"=")+DebugValue::text(v.value());
                if(v.value().metaType().id()==QMetaType::Bool)active=v.value();
            }
        }
        if(labels.isEmpty())continue;
        const auto bounds=item->sceneBoundingRect().adjusted(-3,-3,3,3);
        pen.setColor(active.isValid()?(active.toBool()?QColor("#16a34a"):QColor("#6b7280")):QColor("#0284c7"));
        painter->setPen(pen);painter->setBrush(Qt::NoBrush);painter->drawRoundedRect(bounds,3,3);
        painter->setPen(QColor("#0369a1"));painter->drawText(bounds.bottomLeft()+QPointF(0,14),labels.join("  "));
    }
    QList<QRectF> occupied;
    QSet<QString> labelled;
    for(const auto& c:m_connections) {
        if(!c.wire || c.wire->scene()!=this)continue;
        QString key=QString("TIZI_DEBUG_%1").arg(c.srcId);
        if(!c.srcParam.isEmpty())key+="_"+c.srcParam.toUpper();
        if (c.srcParam.isEmpty() && !m_onlineValues.contains(key) && m_onlineValues.contains(key + "_OUT"))
            key += "_OUT";
        if(!m_onlineValues.contains(key))continue;
        const auto value = m_onlineValues[key];
        const auto path = c.wire->sceneTransform().map(c.wire->path());
        const bool logic = value.metaType().id() == QMetaType::Bool;
        pen.setColor(logic ? (value.toBool() ? QColor("#16a34a") : QColor("#6b7280")) : QColor("#0284c7"));
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(path);
        if (logic || labelled.contains(key)) continue;
        const auto label = DebugValue::text(value);
        const QFontMetricsF metrics(painter->font());
        QRectF box(0, 0, metrics.horizontalAdvance(label) + 8, metrics.height() + 2);
        if (path.length() < box.width() + 6) continue;
        for (double part : {0.5, 0.32, 0.68}) {
            box.moveCenter(path.pointAtPercent(part));
            if (std::any_of(occupied.begin(), occupied.end(), [&](const auto& rect){return rect.intersects(box);}))
                continue;
            bool overlaps = false;
            for (auto* item : m_items) {
                if (item && item->scene() == this && item->sceneBoundingRect().intersects(box)) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) continue;
            painter->setPen(QColor("#7dd3fc"));
            painter->setBrush(QColor("#f0f9ff"));
            painter->drawRoundedRect(box, 3, 3);
            painter->setPen(QColor("#075985"));
            painter->drawText(box, Qt::AlignCenter, label);
            occupied.append(box);
            labelled.insert(key);
            break;
        }
    }
    painter->restore();
}
