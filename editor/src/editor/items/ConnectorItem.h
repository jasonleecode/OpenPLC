#pragma once
#include "BaseItem.h"

// A connector receives the signal; each continuation exposes it by name.
class ConnectorItem final : public BaseItem {
    Q_OBJECT
public:
    ConnectorItem(QString name, bool continuation, QSizeF size = {120, 36});
    enum { Type = UserType + 6 };
    int type() const override { return Type; }
    QRectF boundingRect() const override { return QRectF({}, m_size); }
    QPointF leftPort() const override { return mapToScene(0, m_size.height()/2); }
    QPointF rightPort() const override { return mapToScene(m_size.width(), m_size.height()/2); }
    bool isContinuation() const { return m_continuation; }
    QString name() const { return m_name; }
    void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override;
    void editProperties() override;
    static QString askName(QGraphicsScene* scene, bool continuation, ConnectorItem* current = nullptr);
private:
    void setName(const QString& name);
    QString m_name;
    bool m_continuation;
    QSizeF m_size;
};
