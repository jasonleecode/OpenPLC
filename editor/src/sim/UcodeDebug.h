#pragma once
#include "simdebugsession.h"
#include <QSet>
extern "C" {
#include "../../../runtime/include/tizi_resource.h"
}

// One completed scan, plus the input switches and output LEDs visible now.
struct UcodeSnapshot {
    QByteArrayView state;
    quint8 inputs, outputs, sampledInputs, oldOutputs, oldMemory;
    bool showProbes;
};

class UcodeDebug {
public:
    bool load(const QByteArray& image, const QJsonObject& mapping);
    QVector<SimDebugValue> values(const UcodeSnapshot& scan) const;
    const QByteArray& digest() const { return m_digest; }
    int stateSize() const { return m_size; }
    QJsonObject manifest() const;
    QByteArray edit(const QString& name, int action, const QVariant& value = {}) const;
    QByteArray condition(const QString& name, const QString& op, const QVariant& value) const;
    QByteArray conditionalBreakpoints(const QList<int>& points, const QString& name,
                                      const QString& op, const QVariant& value) const;
    static QByteArray breakpoints(const QList<int>& points);
    bool setForces(QByteArrayView pairs);
    QString faultMessage(quint8 code, quint16 pc, qint32 index, quint8 count) const;

private:
    QByteArray m_digest;
    QSet<QString> m_forced;
    QHash<QString, QByteArray> m_editSlots;
    QJsonObject m_mapping;
    int m_memoryBits = 0, m_size = 0, m_cvOffset = 0, m_counters = 0;
    quint16 m_offsets[TZ_RESOURCE_BANKS]{};
    quint8 m_counts[TZ_RESOURCE_BANKS]{};
};
