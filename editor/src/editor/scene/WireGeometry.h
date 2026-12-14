#pragma once
#include <QPainterPath>
#include <QList>
#include <QLineF>
#include <QtMath>
#include "CanvasGrid.h"

// Paths are stored from output to input in scene coordinates. Logical binding
// never depends on an intersection or on a manually placed bend.
namespace WireGeometry {
inline QList<QPointF> points(const QPainterPath& path) {
    QList<QPointF> result;
    for (int i = 0; i < path.elementCount(); ++i) result << QPointF(path.elementAt(i));
    return result;
}
inline QPainterPath path(const QList<QPointF>& points) {
    QPainterPath result;
    if (!points.isEmpty()) {
        result.moveTo(points.first());
        for (int i = 1; i < points.size(); ++i) result.lineTo(points[i]);
    }
    return result;
}
inline QList<QPointF> simplified(const QList<QPointF>& points) {
    QList<QPointF> result;
    for (const auto& p : points) {
        if (!result.isEmpty() && QLineF(result.last(), p).length() < .01) continue;
        while (result.size() >= 2) {
            auto a = result[result.size()-2], b = result.last();
            auto u = b-a, v = p-b;
            if (qAbs(u.x()*v.y()-u.y()*v.x()) > .01 || QPointF::dotProduct(u, v) < 0) break;
            result.removeLast();
        }
        result << p;
    }
    return result;
}
inline QList<QPointF> extend(QList<QPointF> points, QPointF end, bool verticalFirst) {
    if (points.isEmpty()) return {end};
    auto start = points.last();
    if (start.x() != end.x() && start.y() != end.y())
        points << (verticalFirst ? QPointF(start.x(), end.y()) : QPointF(end.x(), start.y()));
    points << end;
    return simplified(points);
}
inline QList<QPointF> automatic(QPointF src, QPointF dst) {
    if (src.x() > dst.x()) {
        const auto y = qMin(src.y(),dst.y())-40;
        return simplified({src, src+QPointF(20,0), {src.x()+20,y},
            {dst.x()-20,y}, {dst.x()-20,dst.y()}, dst});
    }
    const auto x = qBound(src.x(), CanvasGrid::snap((src.x()+dst.x())/2), dst.x());
    return simplified({src, {x, src.y()}, {x, dst.y()}, dst});
}
inline QList<QPointF> finish(const QList<QPointF>& route, QPointF end, bool outputEnd) {
    // Approach inputs from their left and outputs from their right, avoiding
    // the symbol body even when the preceding waypoint is beyond the symbol.
    const auto lead = end+QPointF(outputEnd ? 20 : -20,0);
    auto result = route;
    if (route.size() >= 2) {
        const auto last = route.last(), incoming = last-route[route.size()-2];
        if (qAbs(incoming.y()) < .01 && incoming.x()*(lead.x()-last.x()) < 0) {
            // Keep the user's last waypoint instead of doubling back over the
            // preceding segment. A short perpendicular detour avoids the body.
            auto y = (last.y()+end.y())/2;
            if (qAbs(y-end.y()) < 40) y = end.y()+(last.y() >= end.y() ? 40 : -40);
            result << QPointF(last.x(),y) << QPointF(lead.x(),y);
        } else if (qAbs(last.x()-lead.x()) < .01 && incoming.y()*(lead.y()-last.y()) < 0) {
            const auto x = lead.x()+(outputEnd ? 40 : -40);
            result << QPointF(x,last.y()) << QPointF(x,lead.y());
        }
    }
    result = extend(result,lead,false);
    result << end;
    return simplified(result);
}
inline QList<QPointF> anchored(QList<QPointF> route, QPointF src, QPointF dst) {
    if (route.size() < 2) return automatic(src, dst);
    const auto ds = src-route.first(), dd = dst-route.last();
    if (QLineF(ds, dd).length() < .01) {
        for (auto& p : route) p += ds;
        return route;
    }
    if (route.size() == 2) {
        if(qAbs(route.first().x()-route.last().x())<.01) {
            auto result=automatic({src.y(),src.x()},{dst.y(),dst.x()});
            for(auto& p : result) p={p.y(),p.x()};
            return result;
        }
        return automatic(src,dst);
    }
    const bool firstHorizontal = qAbs(route[1].y()-route[0].y()) < .01;
    const bool lastHorizontal = qAbs(route.last().y()-route[route.size()-2].y()) < .01;
    if (route.size() == 3) {
        return extend({src}, dst, !firstHorizontal);
    }
    route.first() = src; route.last() = dst;
    if (firstHorizontal) route[1].setY(src.y()); else route[1].setX(src.x());
    if (lastHorizontal) route[route.size()-2].setY(dst.y()); else route[route.size()-2].setX(dst.x());
    return simplified(route);
}
inline QList<QPointF> moveSegment(QList<QPointF> route, int index, QPointF delta) {
    const auto src = route.first(), dst = route.last();
    const bool first = index == 0, last = index+1 == route.size()-1;
    const bool horizontal = qAbs(route[index].y()-route[index+1].y()) < .01;
    if (horizontal) delta.setX(0); else delta.setY(0);
    route[index] += delta; route[index+1] += delta;
    // Terminal segments get short return legs: ports themselves never move.
    if (first) route.prepend(src);
    if (last) route.append(dst);
    return simplified(route);
}
inline QList<QPointF> moveVertex(QList<QPointF> route, int index, QPointF delta) {
    const auto old = route;
    route[index] += delta;
    auto previous = route[index-1], next = route[index+1];
    if (qAbs(old[index-1].y()-old[index].y()) < .01) previous.setY(route[index].y());
    else previous.setX(route[index].x());
    if (qAbs(old[index+1].y()-old[index].y()) < .01) next.setY(route[index].y());
    else next.setX(route[index].x());
    route[index-1] = previous; route[index+1] = next;
    if (index == 1) route.prepend(old.first());
    if (index == old.size()-2) route.append(old.last());
    return simplified(route);
}
inline qreal distanceToSegment(QPointF p, QPointF a, QPointF b) {
    auto d = b-a;
    const auto length2 = QPointF::dotProduct(d,d);
    if (length2 < .01) return QLineF(p,a).length();
    const auto t = qBound(qreal(0), QPointF::dotProduct(p-a,d)/length2, qreal(1));
    return QLineF(p,a+t*d).length();
}
} // namespace WireGeometry
