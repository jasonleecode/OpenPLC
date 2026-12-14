#include "../scene/LadderScene.h"
#include "CoilItem.h"

#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QGraphicsSceneMouseEvent>

CoilItem::CoilItem(CoilType type, QGraphicsItem *parent)
    : BaseItem(parent)
{
    if (type == Rising) m_properties.edge = "rising";
    if (type == Falling) m_properties.edge = "falling";
    if (type == SetCoil) m_properties.storage = "set";
    if (type == ResetCoil) m_properties.storage = "reset";
    m_properties.negated = type == Negated;
    setToolTip(tr("双击编辑线圈变量、边沿、取反及保持方式"));
}

CoilItem::CoilType CoilItem::coilType() const
{
    if (m_properties.storage == "set") return SetCoil;
    if (m_properties.storage == "reset") return ResetCoil;
    if (m_properties.edge == "rising") return Rising;
    if (m_properties.edge == "falling") return Falling;
    return m_properties.negated ? Negated : Output;
}

QRectF CoilItem::boundingRect() const {
    return QRectF(0, -22, W, H + 22);
}

void CoilItem::paint(QPainter *painter,
                     const QStyleOptionGraphicsItem *option,
                     QWidget*)
{
    const bool selected = (option->state & QStyle::State_Selected);
    const QColor lineColor = selected ? QColor("#0078D7") : QColor("#1A1A1A");

    QPen pen(lineColor, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);

    // ── 1. 左右引线 ───────────────────────────────────────────
    painter->drawLine(0,  H/2, 14, H/2);  // 左引线到弧起点
    painter->drawLine(46, H/2, W,  H/2);  // 右引线到弧终点

    // ── 2. 线圈弧 ( ) ─────────────────────────────────────────
    // 左弧 (
    painter->drawArc(10, H/2 - 14, 12, 28, 90 * 16, 180 * 16);
    // 右弧 )
    painter->drawArc(38, H/2 - 14, 12, 28, 90 * 16, -180 * 16);

    // ── 3. 类型标记 ──────────────────────────────────────────
    QString mark;
    if (m_properties.edge == "rising") mark += "P";
    else if (m_properties.edge == "falling") mark += "N";
    else if (m_properties.edge != "none") mark += "?";
    if (m_properties.negated) mark += "/";
    if (m_properties.storage == "set") mark += "S";
    else if (m_properties.storage == "reset") mark += "R";
    else if (m_properties.storage != "none") mark += "?";
    QFont f; f.setPixelSize(mark.size() > 2 ? 10 : 12); f.setBold(true);
    painter->setFont(f);
    painter->drawText(QRectF(14, H/2 - 10, 32, 20), Qt::AlignCenter, mark);

    // ── 4. 变量标签（上方居中） ──────────────────────────────
    QFont labelFont;
    labelFont.setFamily("Consolas, Courier New");
    labelFont.setPixelSize(11);
    painter->setFont(labelFont);
    painter->setPen(selected ? QColor("#0057A8") : QColor("#333333"));
    painter->drawText(QRectF(0, -21, W, 18), Qt::AlignCenter, m_properties.name);
}

QPointF CoilItem::leftPort()  const { return mapToScene(0, H/2); }
QPointF CoilItem::rightPort() const { return mapToScene(W, H/2); }

void CoilItem::setTagName(const QString &name) {
    if (m_properties.name == name) return;
    m_properties.name = name;
    update();
    emit contentChanged();
}

void CoilItem::setProperties(const Properties& properties)
{
    m_properties = properties;
    update();
    emit contentChanged();
}

namespace {
class EditCoil final : public QUndoCommand {
    CoilItem* item;
    CoilItem::Properties before, after;
public:
    EditCoil(CoilItem* coil, const CoilItem::Properties& next)
        : QUndoCommand(CoilItem::tr("编辑线圈")), item(coil), before(coil->properties()), after(next) {}
    void redo() override { item->setProperties(after); }
    void undo() override { item->setProperties(before); }
};
}

void CoilItem::editProperties() {
    QDialog dialog;
    dialog.setWindowTitle(tr("线圈属性"));
    QFormLayout form(&dialog);
    QLineEdit name(m_properties.name);
    QComboBox edge, storage;
    edge.setObjectName("coilEdge");
    storage.setObjectName("coilStorage");
    edge.addItem(tr("无"), "none");
    edge.addItem(tr("上升沿 (P)"), "rising");
    edge.addItem(tr("下降沿 (N)"), "falling");
    storage.addItem(tr("普通输出"), "none");
    storage.addItem(tr("置位 (S)"), "set");
    storage.addItem(tr("复位 (R)"), "reset");
    auto restore = [](QComboBox& field, const QString& value) {
        if (field.findData(value) < 0) field.addItem(tr("未知值 %1").arg(value), value);
        field.setCurrentIndex(field.findData(value));
    };
    restore(edge, m_properties.edge);
    restore(storage, m_properties.storage);
    QCheckBox negated(tr("取反（在边沿检测后执行）"));
    negated.setChecked(m_properties.negated);
    form.addRow(tr("变量"), &name);
    form.addRow(tr("边沿检测"), &edge);
    form.addRow(&negated);
    form.addRow(tr("写入方式"), &storage);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || name.text().trimmed().isEmpty()) return;
    Properties next{name.text().trimmed(), edge.currentData().toString(), storage.currentData().toString(), negated.isChecked()};
    if (next.name == m_properties.name && next.edge == m_properties.edge &&
        next.storage == m_properties.storage && next.negated == m_properties.negated) return;
    if (auto* editor = qobject_cast<LadderScene*>(scene()))
        editor->undoStack()->push(new EditCoil(this, next));
    else setProperties(next);
}
