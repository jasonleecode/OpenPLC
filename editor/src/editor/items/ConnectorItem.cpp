#include "ConnectorItem.h"
#include "../scene/LadderScene.h"
#include "../../utils/UndoStack.h"
#include <QInputDialog>
#include <QMessageBox>
#include <QPainter>

ConnectorItem::ConnectorItem(QString name, bool continuation, QSizeF size)
    : m_continuation(continuation), m_size(size.expandedTo({44, 22}))
{
    setName(name);
}

void ConnectorItem::setName(const QString& name)
{
    m_name = name;
    setToolTip((m_continuation ? tr("延续点 · %1") : tr("连接器 · %1")).arg(name));
    update();
    emit contentChanged();
}

void ConnectorItem::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*)
{
    const qreal w = m_size.width(), h = m_size.height(), tip = qMin(12., w/5);
    const auto color = isSelected() ? QColor("#0078D7") : QColor("#614594");
    p->setPen(QPen(color, 1.5));
    p->setBrush(isSelected() ? QColor("#DAEEFF") : QColor("#F3EEFF"));
    // Left stem indicates the receiving end; a right stem is a source.
    const qreal x = m_continuation ? 1 : tip, end = m_continuation ? w-tip : w-1;
    p->drawPolygon(QPolygonF{{x,1},{end-tip,1},{end,h/2},{end-tip,h-1},{x,h-1}});
    if (m_continuation) p->drawLine(QPointF(end,h/2), QPointF(w,h/2));
    else p->drawLine(QPointF(0,h/2), QPointF(x,h/2));
    auto font = p->font();
    font.setPixelSize(qBound(10, int(h*.42), 16));
    p->setFont(font);
    const QRectF label(x+3, 0, end-tip-x-6, h);
    p->drawText(label, Qt::AlignCenter, p->fontMetrics().elidedText(m_name, Qt::ElideRight, int(label.width())));
}

QString ConnectorItem::askName(QGraphicsScene* scene, bool continuation, ConnectorItem* current)
{
    QStringList names;
    for (auto* gi : scene->items())
        if (auto* c = dynamic_cast<ConnectorItem*>(gi); c && !c->isContinuation() && c != current)
            names << c->name();
    names.sort(Qt::CaseInsensitive);
    bool ok = false;
    QString value = current ? current->name() : QString();
    if (continuation) {
        if (names.isEmpty()) {
            QMessageBox::information(nullptr, tr("延续点"), tr("请先在当前图中放置连接器。"));
            return {};
        }
        int index = 0;
        for (int i = 0; i < names.size(); ++i)
            if (!names[i].compare(value, Qt::CaseInsensitive)) index = i;
        value = QInputDialog::getItem(nullptr, tr("延续点"), tr("信号来源"), names, index, false, &ok);
    } else {
        value = QInputDialog::getText(nullptr, tr("连接器"), tr("名称（同名延续点将同步更新）"),
                                      QLineEdit::Normal, value, &ok).trimmed();
        if (ok && names.contains(value, Qt::CaseInsensitive)) {
            QMessageBox::warning(nullptr, tr("连接器"), tr("当前图中已经存在同名连接器。"));
            return {};
        }
    }
    return ok ? value : QString();
}

void ConnectorItem::editProperties()
{
    auto* graph = qobject_cast<LadderScene*>(scene());
    if (!graph || graph->isReadOnly()) return;
    const auto value = askName(graph, m_continuation, this);
    if (value.isEmpty() || value == m_name) return;
    const auto old = m_name;
    graph->undoStack()->beginMacro(tr("修改连接器"));
    for (auto* gi : graph->items()) {
        auto* item = dynamic_cast<ConnectorItem*>(gi);
        if (!item || (item != this && (m_continuation || !item->isContinuation() ||
                                        item->name().compare(old, Qt::CaseInsensitive)))) continue;
        editItemText(item, item->name(), value, [item](const QString& n){ item->setName(n); });
    }
    graph->undoStack()->endMacro();
}
