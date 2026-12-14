#pragma once
#include <QWidget>
#include <QPainter>
#include <QPainterPath>
#include <QJsonArray>
#include <QJsonObject>
#include "DebugValue.h"
class DebugTraceView : public QWidget {
    Q_OBJECT
public:
    explicit DebugTraceView(QWidget* parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(150);
    }
    void setVariable(const QString& name)
    {
        m_name = name;
        m_samples = {};
        update();
    }
    void setSamples(const QJsonArray& samples)
    {
        m_samples = samples;
        update();
    }
    QJsonArray samples() const
    {
        return m_samples;
    }
protected:
    void paintEvent(QPaintEvent*)override
    {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        p.setPen(palette().text().color());
        p.drawText(8, 16, m_name.isEmpty() ? tr("Select a variable to trace") : m_name);
        QVector<QPointF> points;
        QString latest;
        for (const auto& sample:m_samples) {
            const auto row = sample.toObject();
            for (const auto& value:row["vars"].toArray()) {
                const auto v = value.toObject();
                if (v["name"].toString() != m_name) continue;
                const auto data = v["value"].toVariant();
                latest = DebugValue::text(data);
                bool ok = false;
                const double y = data.toDouble(&ok);
                const double x = row["timeNs"].toVariant().toDouble() / 1000000.0;
                if (ok && std::isfinite(y)) points << QPointF(x, y);
            }
        }
        p.drawText(8, height() - 8, tr("Latest: %1").arg(latest));
        if (points.isEmpty()) return;
        double lo = points[0].y(), hi = lo;
        for (const auto& v:points) {
            lo = qMin(lo, v.y());
            hi = qMax(hi, v.y());
        }
        const double xmin = points.first().x(), span = qMax(1.0, points.last().x() - xmin),
                     range = qMax(1e-12, hi - lo);
        const QRectF area(52, 28, qMax(1, width() - 62), qMax(1, height() - 62));
        p.setPen(QColor("#9ca3af"));
        p.drawRect(area);
        p.drawText(2, 42, QString::number(hi, 'g', 5));
        p.drawText(2, area.bottom(), QString::number(lo, 'g', 5));
        p.drawText(area.bottomRight() - QPointF(100, -14), QString::number(span, 'g', 5) + " ms");
        QPainterPath path;
        bool first = true;
        for (const auto& v:points) {
            QPointF xy(area.left() + (v.x() - xmin) / span * area.width(),
                       area.bottom() - (v.y() - lo) / range * area.height());
            if (first) {
                path.moveTo(xy);
                first = false;
            }
            else path.lineTo(xy);
        }
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#0284c7"), 2));
        p.drawPath(path);
    }
private:
    QString m_name;
    QJsonArray m_samples;
};
