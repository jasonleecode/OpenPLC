#pragma once

#include <QDomDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

// Shared by the editor's type field, PLCopen persistence and ST generation.
// Unsupported imported forms are kept in their original DOM by ProjectModel;
// compilation uses the strict parser and reports them rather than degrading them.
namespace IecType {
inline QString tag(const QDomElement& e) {
    return e.localName().isEmpty() ? e.tagName().section(':', -1) : e.localName();
}
inline QDomElement child(const QDomElement& e, const QString& name) {
    for (auto c = e.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
        if (tag(c) == name) return c;
    return {};
}
inline const QSet<QString>& builtins() {
    static const QSet<QString> values = {"BOOL", "SINT", "INT", "DINT", "LINT",
        "USINT", "UINT", "UDINT", "ULINT", "REAL", "LREAL", "TIME", "DATE",
        "TIME_OF_DAY", "TOD", "DATE_AND_TIME", "DT", "STRING", "WSTRING",
        "BYTE", "WORD", "DWORD", "LWORD"};
    return values;
}
inline QString bound(const QString& text) {
    bool ok = false;
    const auto value = text.toLongLong(&ok);
    if (!ok) throw QString("Invalid array bound: %1 (integer bounds required)").arg(text);
    return QString::number(value);
}
inline QString range(const QString& lower, const QString& upper) {
    const auto lo = bound(lower), hi = bound(upper);
    if (lo.toLongLong() > hi.toLongLong())
        throw QString("Invalid array range: %1..%2").arg(lo, hi);
    return lo + ".." + hi;
}
inline QString fromXml(const QDomElement& container) {
    const auto e = container.firstChildElement();
    const auto name = tag(e);
    if (e.isNull()) throw QString("Missing IEC type");
    if (!e.nextSiblingElement().isNull()) throw QString("Multiple IEC types in one declaration");
    if (name == "array") {
        QStringList dimensions;
        for (auto d = e.firstChildElement(); !d.isNull(); d = d.nextSiblingElement()) {
            if (tag(d) == "dimension") dimensions << range(d.attribute("lower"), d.attribute("upper"));
            else if (tag(d) != "baseType") throw QString("Unsupported array element: %1").arg(tag(d));
        }
        if (dimensions.isEmpty()) throw QString("Array has no dimensions");
        return "ARRAY [" + dimensions.join(", ") + "] OF " + fromXml(child(e, "baseType"));
    }
    if (name == "derived") {
        const auto derived = e.attribute("name");
        if (derived.isEmpty()) throw QString("Missing derived type name");
        return derived;
    }
    const auto upper = name.toUpper();
    if (!builtins().contains(upper)) throw QString("Unsupported IEC type: %1").arg(name);
    if ((upper == "STRING" || upper == "WSTRING") && e.hasAttribute("length")) {
        bool ok = false; const auto length = e.attribute("length").toUInt(&ok);
        if (!ok || !length) throw QString("Invalid string length: %1").arg(e.attribute("length"));
        return upper + "[" + QString::number(length) + "]";
    }
    return upper;
}
inline QDomElement toXml(QDomDocument& doc, const QString& text) {
    const auto value = text.trimmed();
    static const QRegularExpression array("^ARRAY\\s*\\[([^\\]]+)\\]\\s+OF\\s+(.+)$", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression string("^(W?STRING)\\s*\\[([0-9]+)\\]$", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression identifier("^[A-Za-z_][A-Za-z0-9_]*$");
    auto match = array.match(value);
    if (match.hasMatch()) {
        auto e = doc.createElement("array");
        for (const auto& dimension : match.captured(1).split(',')) {
            const auto bounds = dimension.split("..");
            if (bounds.size() != 2) throw QString("Invalid array dimension: %1").arg(dimension);
            range(bounds[0].trimmed(), bounds[1].trimmed());
            auto d = doc.createElement("dimension");
            d.setAttribute("lower", bound(bounds[0].trimmed()));
            d.setAttribute("upper", bound(bounds[1].trimmed())); e.appendChild(d);
        }
        auto base = doc.createElement("baseType"); base.appendChild(toXml(doc, match.captured(2)));
        e.appendChild(base); return e;
    }
    match = string.match(value);
    if (match.hasMatch()) {
        bool ok = false; const auto length = match.captured(2).toUInt(&ok);
        if (!ok || !length) throw QString("Invalid string length: %1").arg(value);
        auto e = doc.createElement(match.captured(1).toLower());
        e.setAttribute("length", length); return e;
    }
    if (!identifier.match(value).hasMatch() || value.compare("ARRAY", Qt::CaseInsensitive) == 0)
        throw QString("Unsupported IEC type declaration: %1").arg(value);
    if (builtins().contains(value.toUpper()))
        return doc.createElement(value.toUpper() == "STRING" || value.toUpper() == "WSTRING" ? value.toLower() : value.toUpper());
    auto e = doc.createElement("derived"); e.setAttribute("name", value); return e;
}
inline QString normalized(const QString& text) {
    QDomDocument doc; auto type = doc.createElement("type");
    type.appendChild(toXml(doc, text)); return fromXml(type);
}
inline QString display(const QDomElement& container) {
    try { return fromXml(container); }
    catch (const QString&) { return tag(container.firstChildElement()); }
}
inline bool enabled(const QDomElement& e, const QString& attribute) {
    return e.attribute(attribute) == "true" || e.attribute(attribute) == "1";
}
inline QString qualifier(const QDomElement& group) {
    QStringList result;
    if (enabled(group, "constant")) result << "CONSTANT";
    if (enabled(group, "retain")) result << "RETAIN";
    if (enabled(group, "nonretain")) result << "NON_RETAIN";
    if (enabled(group, "persistent")) result << "PERSISTENT";
    return result.join(' ');
}
inline void setQualifier(QDomElement group, const QString& value) {
    const auto parts = value.toUpper().split(' ', Qt::SkipEmptyParts);
    for (const auto& part : parts)
        if (!QStringList{"CONSTANT", "RETAIN", "NON_RETAIN", "PERSISTENT"}.contains(part))
            throw QString("Unsupported qualifier: %1").arg(value);
    for (const auto& pair : {qMakePair(QString("constant"), QString("CONSTANT")),
            qMakePair(QString("retain"), QString("RETAIN")),
            qMakePair(QString("nonretain"), QString("NON_RETAIN")),
            qMakePair(QString("persistent"), QString("PERSISTENT"))}) {
        group.removeAttribute(pair.first);
        if (parts.contains(pair.second)) group.setAttribute(pair.first, "true");
    }
}
} // namespace IecType
