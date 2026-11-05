#pragma once
#include <QMap>
#include <QVariant>
#include <QSet>
#include <QRegularExpression>
#include <cmath>
#include <cfloat>
#include <limits>
namespace DebugValue {
inline QVariant parse(const QString& type, const QString& input, bool* ok)
{
    *ok = false;
    const QString t = type.toUpper(), s = input.trimmed();
    if (t == "STRING") {
        if (input.toUtf8().size() > 126 || input.contains(QChar(0))) return {};
        *ok = true;
        return input;
    }
    if (t == "BOOL") {
        if (s.compare("true", Qt::CaseInsensitive) == 0 || s == "1" || s.compare("on", Qt::CaseInsensitive) == 0) {
            *ok = true;
            return true;
        }
        if (s.compare("false", Qt::CaseInsensitive) == 0 || s == "0" || s.compare("off", Qt::CaseInsensitive) == 0) {
            *ok = true;
            return false;
        }
        return {};
    }
    if (QSet<QString>{"SINT", "INT", "DINT", "LINT", "TIME", "DATE", "TOD", "DT"}.contains(t)) {
        QString text = s;
        if (t == "TIME" && s.contains('#')) {
            auto m = QRegularExpression("^(?:T|TIME)#(-?[0-9]+)(ns|us|ms|s|m|h|d)$",
                                        QRegularExpression::CaseInsensitiveOption).match(s);
            if (!m.hasMatch()) return {};
            bool nOk;
            const qlonglong n = m.captured(1).toLongLong(&nOk);
            const QMap<QString, qlonglong> units{{"ns", 1}, {"us", 1000}, {"ms", 1000000}, {"s", 1000000000},
                {"m", 60000000000LL}, {"h", 3600000000000LL}, {"d", 86400000000000LL}};
            const qlonglong mul = units[m.captured(2).toLower()];
            if (!nOk || n > std::numeric_limits<qlonglong>::max() / mul ||
                n < std::numeric_limits<qlonglong>::min() / mul) return {};
            text = QString::number(n * mul);
        }
        bool valid;
        const qlonglong n = text.toLongLong(&valid);
        if (!valid) return {};
        const int bits = t == "SINT" ? 8 : t == "INT" ? 16 : t == "DINT" ? 32 : 64;
        if (bits < 64 && (n < -(1LL << (bits - 1)) || n > ((1LL << (bits - 1)) - 1))) return {};
        *ok = true;
        return bits == 64 ? QVariant(QString::number(n)) : QVariant(n);
    }
    if (QSet<QString>{"USINT", "UINT", "UDINT", "ULINT", "BYTE", "WORD", "DWORD", "LWORD"}.contains(t)) {
        bool valid;
        const qulonglong n = s.toULongLong(&valid);
        if (!valid || s.startsWith('-')) return {};
        const int bits =
            (t == "USINT" || t == "BYTE") ? 8 : (t == "UINT" || t == "WORD") ? 16 : (t == "UDINT" ||
                                                                                     t == "DWORD") ? 32 : 64;
        if (bits < 64 && n > ((1ULL << bits) - 1)) return {};
        *ok = true;
        return bits == 64 ? QVariant(QString::number(n)) : QVariant(n);
    }
    if (t == "REAL" || t == "LREAL") {
        bool valid;
        double n = s.toDouble(&valid);
        if (!valid || !std::isfinite(n) || (t == "REAL" && std::fabs(n) > FLT_MAX)) return {};
        *ok = true;
        return n;
    }
    return {};
}
inline QString text(const QVariant& value)
{
    if (!value.isValid() || value.isNull()) return "unavailable";
    if (value.metaType().id() == QMetaType::Bool) return value.toBool() ? "true" : "false";
    if (value.metaType().id() == QMetaType::Double || value.metaType().id() == QMetaType::Float) return QString::number(
            value.toDouble(), 'g', 17);
    return value.toString();
}
}
