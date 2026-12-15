extern "C" {
#include "../../../runtime/include/tizi_resource.h"
}
#include "UcodeDebug.h"
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QtEndian>
#include <cstring>

bool UcodeDebug::load(const QByteArray& image, const QJsonObject& mapping)
{
    *this = {};
    const auto digest = QCryptographicHash::hash(image, QCryptographicHash::Sha256);
    TzResource vm{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    if (digest.toHex() != mapping["sha256"].toString().toLatin1() ||
        tz_resource_load(&vm, reinterpret_cast<const uint8_t*>(image.constData()), image.size(),
                         8, 8, state, sizeof state) != TZ_RES_OK ||
        mapping["state_bytes"].toInt() != vm.state_size || mapping["instance"].toString().isEmpty())
        return false;
    m_digest = digest;
    m_mapping = mapping;
    m_size = vm.state_size;
    m_memoryBits = vm.memory_bits;
    m_counters = vm.counters;
    m_cvOffset = vm.offsets[0] - 2 * vm.counters;
    static_assert(sizeof m_offsets == TZ_RESOURCE_BANKS && sizeof m_counts == TZ_RESOURCE_BANKS);
    for (unsigned i = 0; i < TZ_RESOURCE_BANKS; ++i) {
        m_offsets[i] = vm.offsets[i];
        m_counts[i] = vm.slot_counts[i];
    }
    return true;
}

QJsonObject UcodeDebug::manifest() const
{
    if (m_digest.isEmpty()) return {};
    if (m_mapping.contains("instances"))
        return {{"instances", m_mapping["instances"]}, {"sha256", m_mapping["sha256"]}};
    return {{"instances", QJsonArray{QJsonObject{{"path", m_mapping["instance"]}, {"pou", m_mapping["program"]}}}},
            {"sha256", m_mapping["sha256"]}};
}

QVector<SimDebugValue> UcodeDebug::values(const UcodeSnapshot& scan) const
{
    if (m_digest.isEmpty() || scan.state.size() != m_size) return {};
    const auto memoryBit = [&](int index) {
        const int offset = m_size - (m_memoryBits - 1) / 8 + (index - 8) / 8;
        return bool(quint8(scan.state[offset]) & (1 << (index & 7)));
    };
    const QString prefix = m_mapping.contains("instances") ? QString() : m_mapping["instance"].toString() + ".";
    const auto symbols = m_mapping["symbols"].toObject();
    const auto probes = m_mapping["probes"].toObject();
    QVector<SimDebugValue> result;
    for (auto it = symbols.begin(); it != symbols.end(); ++it) {
        const auto spec = it.value().toArray();
        if (spec.size() != 2) continue;
        const auto type = spec.at(0).toString(), addr = spec.at(1).toString();
        if (addr.isEmpty()) continue;
        int split = 0;
        while (split < addr.size() && addr[split].isLetter()) ++split;
        bool ok = false;
        const int index = addr.mid(split).toInt(&ok);
        if (!ok || index < 0) continue;
        const auto bank = addr.left(split);
        QVariant value;
        if (bank == "I" || bank == "Q" || bank == "M") {
            if (type != "BOOL") continue; // SR/RS share their M slot with Q1.
            if (index >= 8) {
                if (bank == "M" && index < m_memoryBits)
                    result.append({prefix + it.key(), type, memoryBit(index), false});
                continue;
            }
            const auto bits = bank == "I" ? scan.inputs : bank == "Q" ? scan.outputs : quint8(scan.state[1]);
            value = bool(bits & (1 << index));
        } else if (bank == "CV" && index < m_counters) {
            value = int(qFromLittleEndian<qint16>(scan.state.data() + m_cvOffset + 2*index));
        } else if (bank == "SI" || bank == "USI" || bank == "UI" || bank == "UDI") {
            const int slot = bank == "SI" ? 7 : bank == "USI" ? 8 : bank == "UI" ? 9 : 10;
            if (index >= m_counts[slot]) continue;
            const auto* base = scan.state.data() + m_offsets[slot];
            if (bank == "SI") value = int(qint8(base[index]));
            else if (bank == "USI") value = uint(quint8(base[index]));
            else if (bank == "UI") value = uint(qFromLittleEndian<quint16>(base + 2*index));
            else value = qFromLittleEndian<quint32>(base + 4*index);
        } else if (bank == "B" || bank == "UW" || bank == "UD") {
            const int slot = bank == "B" ? 4 : bank == "UW" ? 5 : 6;
            if (index >= m_counts[slot]) continue;
            const auto* base = scan.state.data() + m_offsets[slot];
            value = slot == 4 ? quint8(base[index]) : slot == 5 ? qFromLittleEndian<quint16>(base + 2*index)
                                                               : qFromLittleEndian<quint32>(base + 4*index);
        } else if (bank == "F" && type == "REAL") {
            const int offset = m_offsets[3] + 4*index;
            if (index >= m_counts[3]) continue;
            const auto bits = qFromLittleEndian<quint32>(scan.state.data() + offset);
            float number;
            std::memcpy(&number, &bits, sizeof number);
            value = number;
        } else if (bank == "W" || bank == "D" || bank == "MS") {
            const int slot = bank == "W" ? 0 : bank == "D" ? 1 : 2;
            const int offset = m_offsets[slot];
            if (index >= m_counts[slot]) continue;
            const auto* base = scan.state.data() + offset;
            const auto number = slot == 0 ? qFromLittleEndian<qint16>(base + 2*index)
                                          : qFromLittleEndian<qint32>(base + 4*index);
            value = slot == 2 ? qint64(number) * 1000000 : qint64(number);
        } else continue; // Function blocks expose individual output ports.
        result.append({prefix + it.key(), type, value, false});
    }
    const auto presets = m_mapping["presets"].toObject();
    for (auto it = presets.begin(); it != presets.end(); ++it) {
        const auto spec = it.value().toArray();
        if (spec.size() != 2) continue;
        const auto type = spec[0].toString();
        const qint64 scale = type == "TIME" ? 1000000 : 1;
        result.append({prefix + it.key(), type, spec[1].toInt() * scale, false});
    }
    if (scan.showProbes) {
        for (auto it = probes.begin(); it != probes.end(); ++it) {
            const auto probe = it.value().toObject();
            bool value = probe["constant"].toBool();
            if (!probe.contains("constant")) {
                const auto addr = probe["address"].toString();
                if (addr.size() < 2 || !QStringLiteral("IQM").contains(addr[0])) continue;
                bool ok = false;
                const int index = addr.mid(1).toInt(&ok);
                if (!ok || index < 0) continue;
                if (index >= 8) {
                    // The legacy snapshot has only one byte of pre-scan M bits.
                    if (addr[0] == 'M' && index < m_memoryBits && !probe["before"].toBool())
                        result.append({prefix + it.key(), "BOOL", memoryBit(index) != probe["inverted"].toBool(), false});
                    continue;
                }
                // The logic Q image survives pause even when external Q is off.
                const bool before = probe["before"].toBool();
                const auto bits = addr[0] == 'I' ? scan.sampledInputs
                                : addr[0] == 'Q' ? (before ? scan.oldOutputs : quint8(scan.state[0]))
                                                 : (before ? scan.oldMemory : quint8(scan.state[1]));
                value = bool(bits & (1 << index)) != probe["inverted"].toBool();
            }
            result.append({prefix + it.key(), "BOOL", value, false});
        }
    }
    return result;
}

QString UcodeDebug::faultMessage(quint8 code, quint16 pc, qint32 index, quint8 count) const
{
    QString reason = QCoreApplication::translate("UcodeDebug", "UCODE execution fault");
    if (code == TZ_VM_DIV_ZERO) reason = QCoreApplication::translate("UcodeDebug", "Division by zero");
    if (code == TZ_VM_OVERFLOW) reason = QCoreApplication::translate("UcodeDebug", "Arithmetic overflow");
    if (code == TZ_VM_SQRT_DOMAIN) reason = QCoreApplication::translate("UcodeDebug", "SQRT input is negative");
    if (code == TZ_VM_SHIFT_RANGE)
        reason = QCoreApplication::translate("UcodeDebug", "Negative shift count N=%1 for %2-bit input").arg(index).arg(count);
    if (code == TZ_VM_MUX_RANGE)
        reason = QCoreApplication::translate("UcodeDebug", "MUX index K=%1 outside 0..%2").arg(index).arg(count - 1);
    QString message = QString("UCODE PC=%1  %2").arg(pc).arg(reason);
    for (const auto& entry : m_mapping["instructions"].toArray()) {
        const auto span = entry.toObject();
        if (pc < span["start"].toInt() || pc >= span["end"].toInt()) continue;
        message += QString("  project.st:%1:%2").arg(span["line"].toInt()).arg(span["column"].toInt());
        if (span["node"].toInt()) message += QString(" LD #%1").arg(span["node"].toInt());
        break;
    }
    return message;
}
