#pragma once
#include "simdebugsession.h"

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
    QString faultMessage(quint8 code, quint16 pc, qint32 index, quint8 count) const;

private:
    QByteArray m_digest;
    QJsonObject m_mapping;
    int m_memoryBits = 0, m_size = 0, m_cvOffset = 0, m_counters = 0;
    quint8 m_offsets[11]{}, m_counts[11]{};
};
