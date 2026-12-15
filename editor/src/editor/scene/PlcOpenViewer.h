#pragma once
#include <QDomElement>
#include <QDomDocument>
#include <QMap>
#include <QSet>
#include <QList>
#include <QPointF>
#include <QString>
#include <QTimer>
#include <QtGlobal>
#include <QVariant>

// LadderScene 是基类，同时提供 EditorMode、编辑状态、undo stack
#include "LadderScene.h"
#include "WireRouter.h"

class QGraphicsPathItem;
class QGraphicsTextItem;
class SfcItem;

// ─────────────────────────────────────────────────────────────
// PlcOpenViewer — PLCopen XML 图形编辑 / 查看场景
//
//   继承 LadderScene，在其基础上增加：
//   • loadFromXmlString() — 从 PLCopen XML 导入 LD/FBD/SFC
//   • initEmpty()         — 新建空白画布（新 LD/FBD 程序）
//   • toXmlString()       — 场景 → 更新后的 PLCopen body XML
//
//   在 LadderScene 的编辑/撤销基础上处理正交连线、路径手柄与端点重连。
//   路径与逻辑端口独立保存，移动元件仅调整相邻段。
// ─────────────────────────────────────────────────────────────
class PlcOpenViewer : public LadderScene
{
    Q_OBJECT
public:
    explicit PlcOpenViewer(QObject* parent = nullptr);
    ~PlcOpenViewer() override;
    void forgetEditorItem(QGraphicsItem* item) override;
    QList<QGraphicsItem*> deletionItems(const QList<QGraphicsItem*>& items) const override;
    void editorContentChanged() override;
    void editorItemMoved() override;

    // 从 PLCopen XML 字符串加载（含 "LD\n"/"FBD\n"/"SFC\n" 前缀）
    void loadFromXmlString(const QString& xmlBody);
    // 初始化为空的可编辑画布（新建 LD / FBD 程序时使用）
    void initEmpty(const QString& lang = "LD");
    // 序列化场景 → "FBD\n<FBD>...</FBD>"（同步 item 位置后返回）
    QString toXmlString();

    struct Network {
        QList<int> members;
        QRectF bounds, label;
        QString comment;
    };
    const QList<Network>& networks() const;
    void setNetworkComment(int index, const QString& comment);
    void editNetworkComment(int index);
    bool selectElement(int localId);
    // A graph target is either a localId or a wire with both endpoint pins.
    static QString targetKey(const QJsonObject& location);
    QString selectedTarget() const;
    bool selectTarget(const QString& key);
    void setDebugMarks(const QMap<QString, QColor>& marks);
    void setOnlineValues(const QMap<QString,QVariant>& values);
    void setMode(EditorMode mode) override;
    bool isSfc() const { return m_bodyLanguage == "SFC"; }
    bool inputConnected(int id, const QString& pin) const override;
    bool canStartRung(int id) const override;
    void startRung(int id) override;
    void addSfcItem(const QString& tag, const QPointF& pos);
    QString changeSfcProperties(SfcItem* item, const QString& xml);

protected:
    // 覆盖背景绘制：简单点阵（无 LD 电源母线），Beremiz 风格
    void drawBackground(QPainter* painter, const QRectF& rect) override;

    // ── 导线编辑事件 ──────────────────────────────────────────
    void mousePressEvent  (QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent   (QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void keyPressEvent    (QKeyEvent* event) override;
    void drawForeground   (QPainter* painter, const QRectF& rect) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

private:
    QMap<int,QString> m_networkNotes;
    QSet<int> m_connectedInputs;
    mutable QList<Network> m_networks;
    mutable bool m_networksDirty = true;
    void paintNetworks(QPainter*, const QRectF&) const;
    void readNetworkNotes(const QDomElement&);
    void writeNetworkNotes(QDomDocument&, const QMap<int,QDomElement>&) const;
    QMap<QString,QColor> m_debugMarks;
    QGraphicsItem* targetItem(const QString& key) const;
    void paintDebugMarks(QPainter* painter) const;
    QMap<QString,QVariant> m_onlineValues;
    void paintOnline(QPainter* painter) const;
    // ── PLCopen XML 渲染 ──────────────────────────────────────
    void buildFbd(const QDomElement& body);
    void buildSfc(const QDomElement& body);
    void createFbdItems(const QDomElement& body);
    void drawFbdWires  (const QDomElement& body);
    void createSfcItems(const QDomElement& body);
    void drawSfcWires  (const QDomElement& body);

    // ── 辅助 ──────────────────────────────────────────────────
    QPointF            absPos(const QDomElement& elem) const;
    QGraphicsTextItem* addLabel(const QString& text, const QRectF& rect,
                                Qt::AlignmentFlag align = Qt::AlignCenter,
                                int fontSize = 9);

    // ── 动态导线（FBD/LD 连线路由）───────────────────────────
    struct FbdConn {
        int    srcId;    QString srcParam;  // 源输出端口 localId + 参数名
        int    dstId;    QString dstParam;  // 目标输入端口 localId + 参数名
        QGraphicsPathItem* wire = nullptr;  // 可视导线（由 scene 管理生命周期）
        QList<QPointF> route; // Preferred bends, independent of temporary obstacles.
        QDomElement sourceConnection {};   // Preserve unexposed connection metadata.
        QPainterPath resolved{}; // Committed display path, never the drag preview.
        bool detoured = false;
    };

    // 端口反向查找结果（场景坐标 → 最近的 item 端口）
    struct PortRef {
        int     lid      = -1;
        QString param;
        bool    isOutput = false;
        bool    valid()  const { return lid >= 0; }
    };

    void    updateAllWires(int movedId = -1);
    QDomDocument buildBodyFromScene() const;       // 从场景 item 重建 m_bodyDoc（新建画布用）

    QPointF getOutputPortScene(int lid, const QString& param) const;
    QPointF getInputPortScene (int lid, const QString& param) const;
    QHash<int, QString> m_importedTags;

    // 端口反向查找
    struct Pin { PortRef ref; QPointF position; };
    QList<Pin> pins(QGraphicsItem* item) const;
    QPointF snapItemPosition(QGraphicsItem* item, QPointF pos) const override;
    QPointF snapWirePoint(QPointF pos, const QList<QPointF>& route) const;
    PortRef findPortAt(const QPointF& pos, qreal radius = 20.0) const;
    QPointF portPosition(const PortRef& port) const;
    QPointF portDirection(const PortRef& port) const;
    bool compatiblePorts(const PortRef& a, const PortRef& b, int ignoredConnection = -1) const;
    WireRouter::Terminal terminal(const PortRef& port) const;
    QList<QPointF> finishRoute(const PortRef& end) const;
    QList<QPointF> automaticRoute(const FbdConn& connection) const;
    qreal sceneTolerance(qreal pixels) const;
    struct WireHit { int connection = -1; int vertex = -1; int segment = -1; };
    WireHit hitWire(const QPointF& pos) const;
    void cancelWireGesture();
    void previewWire(const QPointF& pos);
    void commitRoute(int index, const QList<QPointF>& route, const QString& label);

    // localId → output port 场景坐标（PLCopen 加载时快照，SFC/兼容用）
    QMap<int, QPointF>               m_outPort;
    QMap<int, QMap<QString,QPointF>> m_namedOutPort;

    // m_items (localId → scene item) 继承自 LadderScene::m_items

    // FBD/LD 导线连接表
    QList<FbdConn> m_connections;
    bool           m_updatingWires = false;
    QTimer*        m_wireTimer     = nullptr;

    WireHit m_wireDrag;
    FbdConn m_wireDragBefore;
    QList<QPointF> m_dragRoute;
    QPointF m_wireDragOrigin;

    // m_nextLocalId 继承自 LadderScene::m_nextLocalId

    // 可修改的 body DOM（用于序列化）
    QString      m_bodyLanguage;       // "FBD" / "LD" / "SFC"
    QDomDocument m_bodyDoc;
    QString m_unparsedBody; // Preserve failed imports verbatim across save/build.

    // ── 折线画线模式折点积累 ──────────────────────────────────
    QList<QPointF> m_wirePoints;
    QList<QList<QPointF>> m_wireHistory;
    PortRef m_wireStart;
    QPointF m_wirePointer;
    bool m_verticalFirst = false;

    // m_mode / m_tempWire / m_portSnapPos / m_showPortSnap / counters 继承自 LadderScene
    // m_undoStack / m_dragStartPos 继承自 LadderScene
    // GridSize 继承自 LadderScene

    // file-local undo commands 的友元声明
    friend class AddWireCmd;
    friend class ChangeWireCmd;
};
