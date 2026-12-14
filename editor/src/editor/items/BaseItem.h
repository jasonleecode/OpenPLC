// 所有图元的基类

#pragma once
#include <QGraphicsObject>
#include <QGraphicsScene>
#include <QPen>
#include <QPainter>
#include <QSet>
#include <QBrush>
#include <QGraphicsSceneMouseEvent>

class BaseItem : public QGraphicsObject {
    Q_OBJECT
public:
    explicit BaseItem(QGraphicsItem *parent = nullptr) : QGraphicsObject(parent) {
        setFlags(ItemIsSelectable | ItemIsMovable | ItemSendsGeometryChanges | ItemIsFocusable);
    }

    virtual QPointF leftPort()  const = 0;
    virtual QPointF rightPort() const = 0;

    // 右键菜单 / 双击编辑：弹出属性对话框（子类重写）
    virtual void editProperties() {}

    // Empty port names identify the two ends of a variable box.
    bool portNegated(bool input, const QString& name = {}) const {
        return (input ? m_negatedInputs : m_negatedOutputs).contains(name.toUpper());
    }
    void setPortNegated(bool input, const QString& name, bool enabled) {
        if (portNegated(input, name) == enabled) return;
        auto& ports = input ? m_negatedInputs : m_negatedOutputs;
        if (enabled) ports.insert(name.toUpper());
        else ports.remove(name.toUpper());
        update();
        emit contentChanged();
    }

private:
    QSet<QString> m_negatedInputs, m_negatedOutputs;

signals:
    void contentChanged();

protected:
    static void drawInversion(QPainter* painter, const QPointF& point) {
        painter->save();
        painter->setPen(QPen(QColor("#67286A"), 1.6));
        painter->setBrush(Qt::white);
        painter->drawEllipse(point, 3.5, 3.5);
        painter->restore();
    }

    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override {
        Q_UNUSED(event);
        editProperties();
    }
};
