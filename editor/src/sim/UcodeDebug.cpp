#include "UcodeDebug.h"
#include "DebugValue.h"
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QtEndian>
#include <QDateTime>
#include <cstring>

namespace {
const QStringList editBanks{"W","D","MS","F","B","UW","UD","SI","USI","UI","UDI",
                            "LI","ULI","LW","LF","M","I","Q"};
const QStringList editTypes{"INT","DINT","TIME","REAL","BYTE","WORD","DWORD","SINT","USINT","UINT",
                            "UDINT","LINT","ULINT","LWORD","LREAL","BOOL","BOOL","BOOL"};
constexpr int editWidths[] = {2,4,4,4,1,2,4,1,1,2,4,8,8,8,8,1,1,1};
}

bool UcodeDebug::load(const QByteArray& image, const QJsonObject& mapping)
{
    *this = {};
    const auto digest = QCryptographicHash::hash(image, QCryptographicHash::Sha256);
    TzResource vm{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    if (digest.toHex() != mapping["sha256"].toString().toLatin1() ||
        tz_resource_load(&vm, reinterpret_cast<const uint8_t*>(image.constData()), image.size(),
                         8, 8, state, sizeof state) != TZ_RES_OK ||
        (vm.build_id && QByteArray(reinterpret_cast<const char*>(vm.build_id), 32).toHex() != mapping["build_id"].toString().toLatin1()) ||
        mapping["state_bytes"].toInt() != vm.state_size || mapping["instance"].toString().isEmpty())
        return false;
    m_digest = digest;
    m_mapping = mapping;
    QSet<QString> readOnly;
    for (auto item : mapping["read_only"].toArray()) readOnly.insert(item.toString());
    const auto prefix = mapping.contains("instances") ? QString() : mapping["instance"].toString() + ".";
    const auto symbols = mapping["symbols"].toObject();
    for (auto it = symbols.begin(); it != symbols.end(); ++it) {
        const auto key = it.key(), leaf = key.section('.', -1);
        if (readOnly.contains(key) || leaf.startsWith("TIZI_") || leaf.startsWith("_AUTOVAR") ||
            key.contains('$')) continue;
        const auto spec = it.value().toArray();
        if (spec.size() != 2) continue;
        const auto addr = spec[1].toString();
        int split = 0;
        while (split < addr.size() && addr[split].isLetter()) ++split;
        const int bank = editBanks.indexOf(addr.left(split));
        bool ok = false;
        const int index = addr.mid(split).toInt(&ok);
        if (!ok || bank < 0 || index < 0 || spec[0].toString() != editTypes[bank]) continue;
        const int count = bank == TZ_EDIT_I ? vm.inputs : bank == TZ_EDIT_Q ? vm.outputs :
                          bank == TZ_EDIT_M ? qMax(8, int(vm.memory_bits)) : vm.slot_counts[bank];
        if (index < count) m_editSlots.insert(prefix + key, QByteArray(1, char(bank)) + char(index));
    }
    m_size = vm.state_size;
    m_memoryBits = vm.memory_bits;
    m_counters = vm.counters;
    m_cvOffset = vm.offsets[0] - 2 * vm.counters;
    static_assert(sizeof m_offsets == sizeof vm.offsets && sizeof m_counts == TZ_RESOURCE_BANKS);
    for (unsigned i = 0; i < TZ_RESOURCE_BANKS; ++i) {
        m_offsets[i] = vm.offsets[i];
        m_counts[i] = vm.slot_counts[i];
    }
    return true;
}

QByteArray UcodeDebug::edit(const QString& name, int action, const QVariant& value) const
{
    const auto slot = m_editSlots.value(name);
    if (slot.isEmpty()) return {};
    const int bank = quint8(slot[0]);
    const auto type = editTypes[bank];
    if (action == TZ_WRITE_ONCE && (bank == TZ_EDIT_I ||
        m_forced.contains(editBanks[bank] + QString::number(quint8(slot[1]))))) return {};
    QByteArray request = QByteArray(1, char(action)) + slot;
    if (action == TZ_RELEASE) return request;
    bool ok = false;
    const auto parsed = DebugValue::parse(type, DebugValue::text(value), &ok);
    if (!ok) return {};
    quint64 bits;
    if (type == "TIME") {
        const qint64 ns = parsed.toLongLong(), ms = ns / 1000000;
        if (ns % 1000000 || ms < INT32_MIN || ms > INT32_MAX) return {};
        bits = quint64(ms);
    } else if (type == "REAL") {
        const float v = parsed.toFloat();
        quint32 raw;
        std::memcpy(&raw, &v, sizeof raw);
        bits = raw;
    } else if (type == "LREAL") {
        const double v = parsed.toDouble();
        std::memcpy(&bits, &v, sizeof bits);
    } else if (type == "BOOL") bits = parsed.toBool();
    else if (type == "LINT" || type == "INT" || type == "SINT" || type == "DINT")
        bits = quint64(parsed.toLongLong());
    else bits = parsed.toULongLong();
    for (int i = 0; i < editWidths[bank]; ++i) request.append(char(bits >> (8 * i)));
    return request;
}

QByteArray UcodeDebug::condition(const QString& name, const QString& op, const QVariant& value) const
{
    QByteArray request(1, TZ_EXEC_CONDITION);
    if (name.isEmpty()) return request;
    const int code = QStringList{"==", "!=", ">", ">=", "<", "<="}.indexOf(op);
    const auto slot = edit(name, TZ_FORCE, value);
    if (code < 0 || slot.isEmpty()) return {};
    return request + char(code) + slot.mid(1);
}

QByteArray UcodeDebug::conditionalBreakpoints(const QList<int>& points, const QString& name,
                                               const QString& op, const QVariant& value) const
{
    QByteArray request(1, TZ_EXEC_WHEN);
    if (points.isEmpty() && name.isEmpty()) return request;
    const auto addresses = breakpoints(points);
    const auto predicate = condition(name, op, value);
    if (addresses.size() <= 1 || predicate.size() <= 1) return {};
    return request + char(points.size()) + addresses.mid(1) + predicate.mid(1);
}

QByteArray UcodeDebug::breakpoints(const QList<int>& points)
{
    if (points.size() > TZ_POINT_MAX) return {};
    QByteArray request(1, TZ_EXEC_POINTS);
    int previous = -1;
    for (int pc : points) {
        if (pc <= previous || pc > UINT16_MAX) return {};
        request.append(char(pc)).append(char(pc >> 8));
        previous = pc;
    }
    return request;
}

bool UcodeDebug::setForces(QByteArrayView pairs)
{
    if (pairs.size() % 2 || pairs.size() > 2 * TZ_FORCE_MAX) return false;
    QSet<QString> active;
    for (int i = 0; i < pairs.size(); i += 2) {
        const int bank = quint8(pairs[i]);
        if (bank >= editBanks.size()) return false;
        active.insert(editBanks[bank] + QString::number(quint8(pairs[i+1])));
    }
    m_forced = active;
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
    const auto enums = m_mapping["enums"].toObject();
    const auto strings = m_mapping["strings"].toObject();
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
                    result.append({prefix + it.key(), type, memoryBit(index), m_forced.contains(addr)});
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
        } else if (bank == "LI" || bank == "ULI" || bank == "LW" || bank == "LF") {
            const int slot = bank == "LI" ? 11 : bank == "ULI" ? 12 : bank == "LW" ? 13 : 14;
            if (index >= m_counts[slot]) continue;
            const auto* src = scan.state.data() + m_offsets[slot] + 8*index;
            if (slot == 14) {
                const auto bits = qFromLittleEndian<quint64>(src);
                double number;
                std::memcpy(&number, &bits, sizeof number);
                value = number;
            } else {
                // Match the native debug interface without losing bits through JSON doubles.
                value = slot == 11 ? QString::number(qFromLittleEndian<qint64>(src))
                                   : QString::number(qFromLittleEndian<quint64>(src));
            }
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
        if ((type == "STRING" || type == "WSTRING") && bank == "USI") {
            const auto meta = strings[it.key()].toObject();
            const auto words = meta["words"].toArray();
            const int capacity = meta["capacity"].toInt(), length = value.toInt();
            const int width = type == "WSTRING" ? 2 : 1;
            if (capacity < 1 || capacity > 255 || length > capacity || words.size() != (capacity*width+3)/4) continue;
            QByteArray bytes;
            for (const auto word : words) {
                const QString key = word.toString();
                bool valid;
                const int slot = key.mid(3).toInt(&valid);
                if (!valid || !key.startsWith("UDI") || slot < 0 || slot >= m_counts[10]) break;
                const auto n = qFromLittleEndian<quint32>(scan.state.data() + m_offsets[10] + 4*slot);
                char chunk[4];
                qToBigEndian(n, chunk);
                bytes.append(chunk, 4);
            }
            if (bytes.size() != words.size()*4) continue;
            if (width == 2) {
                QString text;
                for (int i = 0; i < length; ++i) text.append(QChar(qFromBigEndian<quint16>(bytes.constData()+2*i)));
                value = text;
            } else value = QString::fromUtf8(bytes.constData(), length);
        } else if (enums.contains(type)) {
            const auto names = enums[type].toArray();
            const int ordinal = value.toInt();
            if (ordinal < 0 || ordinal >= names.size()) continue;
            value = names.at(ordinal).toString();
        } else if (type == "DATE") {
            value = QDate(1970, 1, 1).addDays(value.toLongLong()).toString("yyyy-MM-dd");
        } else if (type == "TOD") {
            value = QTime::fromMSecsSinceStartOfDay(value.toInt()).toString("HH:mm:ss.zzz");
        } else if (type == "DT") {
            value = QDateTime::fromMSecsSinceEpoch(value.toLongLong(), Qt::UTC).toString("yyyy-MM-dd HH:mm:ss.zzz");
        }
        result.append({prefix + it.key(), type, value, m_forced.contains(addr)});
    }
    const auto presets = m_mapping["presets"].toObject();
    for (auto it = presets.begin(); it != presets.end(); ++it) {
        const auto spec = it.value().toArray();
        if (spec.size() != 2) continue;
        const auto type = spec[0].toString();
        const qint64 scale = type == "TIME" ? 1000000 : 1;
        result.append({prefix + it.key(), type, spec[1].toInt() * scale, false});
    }
    if (scan.showProbes && !probes.isEmpty()) {
        QHash<QString, int> locations;
        for (int i = 0; i < result.size(); ++i) locations.insert(result[i].name, i);
        for (auto it = probes.begin(); it != probes.end(); ++it) {
            const auto probe = it.value().toObject();
            if (probe.contains("symbol")) {
                const int i = locations.value(prefix + probe["symbol"].toString(), -1);
                if (i >= 0) {
                    auto sample = result[i];
                    sample.name = prefix + it.key();
                    result.append(sample);
                }
                continue;
            }
            if (probe.contains("literal")) {
                result.append({prefix + it.key(), "CONSTANT", probe["literal"].toString(), false});
                continue;
            }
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
    for (auto& var : result) {
        const auto slot = m_editSlots.value(var.name);
        var.forceable = !slot.isEmpty();
        var.writable = var.forceable && !var.forced && quint8(slot[0]) != TZ_EDIT_I;
    }
    return result;
}

QString UcodeDebug::faultMessage(quint8 code, quint16 pc, qint32 index, quint8 count) const
{
    QString reason = QCoreApplication::translate("UcodeDebug", "UCODE execution fault");
    if (code == TZ_VM_DIV_ZERO) reason = QCoreApplication::translate("UcodeDebug", "Division by zero");
    if (code == TZ_VM_OVERFLOW) reason = QCoreApplication::translate("UcodeDebug", "Arithmetic overflow");
    if (code == TZ_VM_SQRT_DOMAIN) reason = QCoreApplication::translate("UcodeDebug", "SQRT input is negative");
    if (code == TZ_VM_BUDGET) reason = QCoreApplication::translate("UcodeDebug", "Scan instruction budget exhausted");
    if (code == TZ_VM_CLOCK) reason = QCoreApplication::translate("UcodeDebug", "Required clock is unavailable");
    if (code == TZ_VM_WATCHDOG) reason = QCoreApplication::translate("UcodeDebug", "Task watchdog expired");
    if (code == TZ_VM_TIMEOUT) reason = QCoreApplication::translate("UcodeDebug", "Scan timed out");
    if (code == TZ_VM_ZERO_STEP) reason = QCoreApplication::translate("UcodeDebug", "FOR step is zero");
    if (code == TZ_VM_SHIFT_RANGE)
        reason = QCoreApplication::translate("UcodeDebug", "Negative shift count N=%1 for %2-bit input").arg(index).arg(count);
    if (code == TZ_VM_MUX_RANGE) {
        const auto lower = m_mapping["array_bounds"].toObject().value(QString::number(pc));
        if (lower.isDouble()) {
            const qint64 low = lower.toInt();
            reason = QCoreApplication::translate("UcodeDebug", "Array index %1 outside %2..%3")
                         .arg(low + index).arg(low).arg(low + count - 1);
        } else {
            reason = QCoreApplication::translate("UcodeDebug", "MUX index K=%1 outside 0..%2").arg(index).arg(count - 1);
        }
    }
    QString message = QString("UCODE PC=%1  %2").arg(pc).arg(reason);
    // The final END has no ST statement. Attribute the publication check to
    // the last statement while retaining the actual fault PC in the log.
    const auto instructions = m_mapping["instructions"].toArray();
    const bool atEnd = (code == TZ_VM_BUDGET || code == TZ_VM_TIMEOUT) && !instructions.isEmpty()
                       && instructions.last().toObject()["end"].toInt() == pc;
    const int sourcePc = atEnd ? pc - 1 : pc;
    for (const auto& entry : instructions) {
        const auto span = entry.toObject();
        if (sourcePc < span["start"].toInt() || sourcePc >= span["end"].toInt()) continue;
        message += QString("  project.st:%1:%2").arg(span["line"].toInt()).arg(span["column"].toInt());
        if (span["node"].toInt(-1) >= 0) message += QString(" LD #%1").arg(span["node"].toInt());
        break;
    }
    return message;
}
