#pragma once
#include "BaseItem.h"
#include <QDomDocument>

// One movable object owns its symbol, label, ports and preserved PLCopen XML.
class SfcItem : public BaseItem {
    Q_OBJECT
public:
    explicit SfcItem(const QDomElement& element);
    static bool supports(const QString& tag);
    static QDomElement create(const QString& tag, const QString& name = {});
    QString tag() const { return m_doc.documentElement().tagName(); }
    QDomElement element() const { return m_doc.documentElement(); }
    QString xml() const { return m_doc.toString(); }
    void setXml(const QString& xml);
    QStringList inputKeys() const;
    QStringList outputKeys() const;
    QDomElement portElement(const QString& key, bool output) const;
    QPointF port(const QString& key, bool output) const;
    QPointF portDirection(const QString& key, bool output) const;
    QPointF leftPort() const override { return port("in:0",false); }
    QPointF rightPort() const override { return port("out:0",true); }
    QRectF boundingRect() const override;
    void paint(QPainter*,const QStyleOptionGraphicsItem*,QWidget*) override;
    void editProperties() override;
    enum { Type = UserType + 20 };
    int type() const override { return Type; }
private:
    void ensurePorts();
    QSizeF size() const;
    QString label() const;
    QDomDocument m_doc;
};
