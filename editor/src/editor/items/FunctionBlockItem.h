#pragma once
#include "BaseItem.h"
#include <QStringList>
#include <QVector>
#include <QPointF>

class FunctionBlockItem : public BaseItem {
    Q_OBJECT
public:
    explicit FunctionBlockItem(const QString& blockType,
                               const QString& instanceName,
                               QGraphicsItem *parent = nullptr);

    QRectF  boundingRect() const override;
    void    paint(QPainter *painter,
                  const QStyleOptionGraphicsItem *option,
                  QWidget *widget) override;

    QPointF leftPort()  const override;
    QPointF rightPort() const override;

    QPointF inputPortPos(int i)  const;
    QPointF outputPortPos(int i) const;

    int inputCount()  const { return m_inputs.size(); }
    int outputCount() const { return m_outputs.size(); }

    // 按端口名查索引（用于 PLCopen 导入连线），未找到返回 -1
    int inputPortIndex(const QString& name) const {
        for (int i = 0; i < m_inputs.size(); ++i)
            if (m_inputs[i].compare(name, Qt::CaseInsensitive) == 0) return i;
        return -1;
    }
    int outputPortIndex(const QString& name) const {
        for (int i = 0; i < m_outputs.size(); ++i)
            if (m_outputs[i].compare(name, Qt::CaseInsensitive) == 0) return i;
        return -1;
    }

    // 按索引查端口名（用于代码生成）
    QString inputPortName(int i) const {
        return (i >= 0 && i < m_inputs.size()) ? m_inputs[i] : QString();
    }
    QString outputPortName(int i) const {
        return (i >= 0 && i < m_outputs.size()) ? m_outputs[i] : QString();
    }

    // 类型名和实例名（用于代码生成）
    QString blockType()    const { return m_blockType;    }
    QString instanceName() const { return m_instanceName; }

    bool isFunction() const;
    void addInOutPort(const QString& name) { m_inOut.insert(name.toUpper()); }
    bool isInOutPort(const QString& name) const { return m_inOut.contains(name.toUpper()); }
    void setSharedInstance(bool shared);
    void setBlockType(const QString& t);
    void setInstanceName(const QString& n);

    // 覆盖默认端口（供 PLCopen 导入使用）
    void setCustomPorts(const QStringList& inputs, const QStringList& outputs);
    // 设置从 PLCopen XML 读取的实际几何（已乘 kScale，本地坐标）
    void setXmlGeometry(qreal w, qreal h,
                        const QVector<QPointF>& inPorts,
                        const QVector<QPointF>& outPorts);

    void editProperties() override;

    enum { Type = UserType + 3 };
    int type() const override { return Type; }

    static const int BoxWidth  = 130;
    static const int HeaderH   = 44;
    static const int PortRowH  = 22;
    static const int PortLineW = 20;

    // XML 覆盖几何（0 = 使用默认）
    bool              m_hasXmlGeom = false;
    qreal             m_xmlW = 0, m_xmlH = 0;
    QVector<QPointF>  m_xmlInPorts;   // 本地坐标（已 × kScale）
    QVector<QPointF>  m_xmlOutPorts;

protected:
    // FB 使用均匀网格吸附（X 和 Y 均为 GridSize），不参与梯级中心吸附
    int portYOffset() const override { return 0; }
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override;

private:
    void rebuildPorts();
    int  boxHeight() const;

    QSet<QString> m_inOut;
    bool m_sharedInstance = false;
    QString     m_blockType;
    QString     m_instanceName;
    QStringList m_inputs;
    QStringList m_outputs;
};
