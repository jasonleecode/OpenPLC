#pragma once
#include "DebugValue.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QWidget>
#include <cmath>

class DebugTraceView : public QWidget {
    Q_OBJECT
public:
    explicit DebugTraceView(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(170);
        setMouseTracking(true);
    }
    void setVariable(const QString& name) { setVariables(name.isEmpty() ? QStringList() : QStringList{name}); }
    void setVariables(QStringList names) {
        names.removeDuplicates();
        if (names == m_names) return;
        m_names = names;
        m_samples = {};
        m_zoom = 1;
        update();
    }
    void setSamples(const QJsonArray& samples) { m_samples = samples; update(); }
    QJsonArray samples() const { return m_samples; }
    QByteArray csv() const {
        auto quote = [](QString text) {
            return '"' + text.replace('"', "\"\"").toUtf8() + '"';
        };
        QByteArray data("time_ns");
        for (const auto& name : m_names) data += ',' + quote(name);
        for (const auto& sample : m_samples) {
            auto row = sample.toObject();
            data += '\n' + row["timeNs"].toString().toUtf8();
            auto values = unpack(row);
            for (const auto& name : m_names) {
                auto text = DebugValue::text(values.value(name));
                if (values.value(name).typeId() == QMetaType::QString && !text.isEmpty() &&
                    QString("=+-@\t\r").contains(text.front())) text.prepend('\'');
                data += ',' + quote(values.contains(name) ? text : QString());
            }
        }
        return data + '\n';
    }

protected:
    void wheelEvent(QWheelEvent* e) override {
        m_zoom = qBound(1, e->angleDelta().y() > 0 ? m_zoom*2 : m_zoom/2, 128);
        e->accept();
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override { m_cursor = e->position().x(); update(); }
    void leaveEvent(QEvent*) override { m_cursor = -1; update(); }
    void paintEvent(QPaintEvent*) override {
        static const QColor colors[] = {QColor("#0284c7"), QColor("#d97706"), QColor("#16a34a"),
                                         QColor("#9333ea"), QColor("#dc2626"), QColor("#0d9488")};
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        p.setPen(palette().text().color());
        if (m_names.isEmpty()) { p.drawText(8, 16, tr("Select a variable to trace")); return; }
        const int n = qMin<int>(m_samples.size(), qMax(2, int(m_samples.size()) / m_zoom));
        if (!n) return;
        const int begin = m_samples.size() - n;
        const QRectF area(48, 22, qMax(1, width()-58), qMax(1, height()-50));
        const auto time = [this](int i) { return m_samples.at(i).toObject()["timeNs"].toString().toULongLong(); };
        const auto origin = time(begin);
        const auto span = qMax(1.0, double(time(begin+n-1) - origin));
        double lo = 0, hi = 1;
        QList<QList<QPointF>> series(m_names.size());
        bool first = true;
        int nearest = n-1;
        double distance = width()+1;
        for (int i = 0; i < n; ++i) {
            const double x = area.left() + double(time(begin+i)-origin) * area.width() / span;
            if (m_cursor >= 0 && std::abs(x-m_cursor) < distance) {
                distance = std::abs(x-m_cursor);
                nearest = i;
            }
            const auto values = unpack(m_samples.at(begin+i).toObject());
            for (int k = 0; k < m_names.size(); ++k) {
                bool ok = false;
                double y = values.value(m_names[k]).toDouble(&ok);
                if (!ok || !std::isfinite(y)) continue;
                lo = first ? y : qMin(lo, y);
                hi = first ? y : qMax(hi, y);
                first = false;
                series[k].append({x, y});
            }
        }
        if (lo == hi) { hi += 1; lo -= 1; }
        p.drawText(2, 37, QString::number(hi, 'g', 4));
        p.drawText(2, area.bottom(), QString::number(lo, 'g', 4));
        p.drawText(8, height()-6, QString("%1 ms   ×%2").arg(span/1e6, 0, 'g', 5).arg(m_zoom));
        p.setPen(QColor("#9ca3af"));
        p.drawRect(area);
        if (n && m_cursor >= 0) {
            double x = area.left() + (time(begin+nearest)-origin)*area.width()/span;
            p.drawLine(QPointF(x,area.top()), QPointF(x,area.bottom()));
            p.drawText(width()/2, height()-6, QString::number(time(begin+nearest)/1e6, 'f', 2)+" ms");
        }
        p.setRenderHint(QPainter::Antialiasing);
        auto selected = unpack(m_samples.at(begin+nearest).toObject());
        QStringList legend;
        int left = 6;
        for (int k = 0; k < series.size(); ++k) {
            p.setPen(QPen(colors[k%6], 2));
            const QString label = m_names[k] + " " + DebugValue::text(selected.value(m_names[k]));
            legend << label;
            p.drawText(left, 16, label);
            left += p.fontMetrics().horizontalAdvance(label)+12;
            QPainterPath path;
            bool start = true;
            for (const auto& point : series[k]) {
                QPointF xy(point.x(), area.bottom()-(point.y()-lo)*area.height()/(hi-lo));
                if (start) path.moveTo(xy);
                else path.lineTo(xy);
                start = false;
            }
            p.drawPath(path);
        }
        const auto hint = legend.join('\n');
        if (toolTip() != hint) setToolTip(hint);
    }
private:
    static QHash<QString,QVariant> unpack(const QJsonObject& row) {
        QHash<QString,QVariant> values;
        for (const auto& item : row["vars"].toArray()) {
            auto v = item.toObject();
            values.insert(v["name"].toString(), v["value"].toVariant());
        }
        return values;
    }
    QStringList m_names;
    QJsonArray m_samples;
    int m_zoom = 1;
    double m_cursor = -1;
};
