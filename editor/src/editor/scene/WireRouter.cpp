#include "WireRouter.h"
#include "WireGeometry.h"
#include "../items/BaseItem.h"
#include "../items/FunctionBlockItem.h"
#include <QSet>
#include <algorithm>
#include <cmath>
#include <queue>

namespace {
using Route = QList<QPointF>;
using Boxes = QList<QRectF>;
// Bound index construction for very long power rails and imported coordinates.
QRect cells(QRectF rect)
{
    auto cell=[](qreal v) { return int(qBound(-1.e8, std::floor(v/192.), 1.e8)); };
    return QRect(QPoint(cell(rect.left()),cell(rect.top())),QPoint(cell(rect.right()),cell(rect.bottom())));
}

constexpr qreal margin = 2 * CanvasGrid::step;

// Allow travel along the edge of a clearance rectangle.
bool crosses(QPointF a, QPointF b, const QRectF& r)
{
    if (qMax(a.x(),b.x()) <= r.left() || qMin(a.x(),b.x()) >= r.right() ||
        qMax(a.y(),b.y()) <= r.top() || qMin(a.y(),b.y()) >= r.bottom()) return false;
    if (a.x() == b.x() || a.y() == b.y()) return true;
    // Non-orthogonal segments are possible in imported drawings.
    const QLineF line(a,b);
    return r.contains(a) || r.contains(b) ||
        line.intersects({r.topLeft(),r.bottomRight()}) == QLineF::BoundedIntersection ||
        line.intersects({r.topRight(),r.bottomLeft()}) == QLineF::BoundedIntersection;
}

bool blocked(QPointF a, QPointF b, const Boxes& boxes)
{
    for (const auto& box : boxes) if (crosses(a,b,box)) return true;
    return false;
}

QRectF expanded(QRectF r, qreal gap)
{
    if (!gap || r.isNull()) return r;
    auto floorGrid = [](qreal v) { return std::floor(v / CanvasGrid::step) * CanvasGrid::step; };
    return QRectF(QPointF(floorGrid(r.left()-gap), floorGrid(r.top()-gap)),
                  QPointF(-floorGrid(-r.right()-gap), -floorGrid(-r.bottom()-gap)));
}

QPointF exitPoint(QPointF port, QPointF dir, QRectF box, qreal gap)
{
    if (dir.isNull() || box.isNull()) return port;
    auto p = port + dir * gap;
    if (dir.x() > 0) p.setX(qMax(p.x(),box.right()));
    if (dir.x() < 0) p.setX(qMin(p.x(),box.left()));
    if (dir.y() > 0) p.setY(qMax(p.y(),box.bottom()));
    if (dir.y() < 0) p.setY(qMin(p.y(),box.top()));
    return p;
}

// A* on obstacle edges and terminal axes. Coordinate compression keeps long
// empty spans cheap. Arrivals along X and Y have different future turn costs.
Route connectPoints(QPointF start, QPointF end, const Boxes& boxes)
{
    if ((start.x()==end.x() || start.y()==end.y()) && !blocked(start,end,boxes))
        return {start,end};
    QList<qreal> xs{start.x(),end.x()}, ys{start.y(),end.y()};
    for (const auto& b : boxes) {
        xs << b.left() << b.right();
        ys << b.top() << b.bottom();
    }
    auto sortUnique = [](auto& values) {
        std::sort(values.begin(),values.end());
        values.erase(std::unique(values.begin(),values.end()),values.end());
    };
    sortUnique(xs);
    sortUnique(ys);
    struct Node {
        qsizetype x, y;
        int axis;
        qreal cost, estimate;
        bool operator<(const Node& other) const { return estimate > other.estimate; }
    };
    struct Visit { qreal cost; qsizetype parent; };
    auto key = [&](Node n) { return (n.y*xs.size()+n.x)*2+n.axis; };
    std::priority_queue<Node> queue;
    QHash<qsizetype, Visit> seen;
    for (int axis : {0,1}) {
        Node n{xs.indexOf(start.x()),ys.indexOf(start.y()),axis,0,0};
        seen.insert(key(n),{0,-1});
        queue.push(n);
    }
    // Cache only the rows and columns A* actually visits.
    QHash<qsizetype,Boxes> rows, columns;
    auto obstructed = [&](QPointF a, QPointF b, int axis, qsizetype line) {
        if (boxes.size()<24) return blocked(a,b,boxes);
        auto& cache = axis ? columns : rows;
        auto it = cache.constFind(line);
        if (it==cache.cend()) {
            Boxes subset;
            for (const auto& box : boxes)
                if (axis ? a.x()>box.left() && a.x()<box.right()
                         : a.y()>box.top() && a.y()<box.bottom()) subset << box;
            it=cache.insert(line,subset);
        }
        return blocked(a,b,it.value());
    };
    while (!queue.empty()) {
        const Node n = queue.top();
        queue.pop();
        if (n.cost > seen.value(key(n)).cost) continue;
        const QPointF p(xs[n.x],ys[n.y]);
        if (p == end) {
            Route result;
            for (auto k = key(n); k >= 0; k = seen.value(k).parent)
                result.prepend({xs[(k/2)%xs.size()], ys[(k/2)/xs.size()]});
            return WireGeometry::simplified(result);
        }
        for (int axis : {0,1}) for (int sign : {-1,1}) {
            Node next = n;
            next.axis = axis;
            (axis == 0 ? next.x : next.y) += sign;
            if (next.x < 0 || next.y < 0 || next.x >= xs.size() || next.y >= ys.size()) continue;
            const QPointF q(xs[next.x],ys[next.y]);
            next.cost += (p-q).manhattanLength() + (axis == n.axis ? 0 : CanvasGrid::spacing);
            const auto id = key(next);
            if (seen.contains(id) && seen.value(id).cost <= next.cost) continue;
            if (obstructed(p,q,axis,axis ? n.x : n.y)) continue;
            next.estimate = next.cost + (q-end).manhattanLength();
            seen.insert(id,{next.cost,key(n)});
            queue.push(next);
        }
    }
    return {};
}

QRectF bounds(const Route& points)
{
    return WireGeometry::path(points).boundingRect().adjusted(-20,-20,20,20);
}
}

WireRouter::WireRouter(const QMap<int,QGraphicsItem*>& items)
{
    m_obstacles.reserve(items.size());
    for (auto it=items.cbegin(); it!=items.cend(); ++it) {
        auto* item = it.value();
        m_obstacles.append({it.key(),item->sceneBoundingRect(),dynamic_cast<FunctionBlockItem*>(item)!=nullptr});
        if (items.size()<32) continue;
        const int index=m_obstacles.size()-1;
        m_indices.insert(it.key(),index);
        const auto range=cells(m_obstacles.last().rect);
        if (qint64(range.width())*range.height()>64 || range.isEmpty()) {
            m_large << index;
            continue;
        }
        for (int x=range.left(); x<=range.right(); ++x)
            for (int y=range.top(); y<=range.bottom(); ++y)
                m_cells[{x,y}] << index;
    }
}

QList<int> WireRouter::candidates(QRectF area, int start, int end) const
{
    const auto range=cells(area);
    if (m_cells.isEmpty() || qint64(range.width())*range.height()>4096) {
        QList<int> all;
        all.reserve(m_obstacles.size());
        for (int i=0; i<m_obstacles.size(); ++i) all << i;
        return all;
    }
    QSet<int> found(m_large.cbegin(),m_large.cend());
    for (int id : {start,end}) if (m_indices.contains(id)) found.insert(m_indices.value(id));
    for (int x=range.left(); x<=range.right(); ++x)
        for (int y=range.top(); y<=range.bottom(); ++y) {
            auto it=m_cells.constFind({x,y});
            if (it!=m_cells.cend()) for (int index : it.value()) found.insert(index);
        }
    auto ordered=found.values();
    std::sort(ordered.begin(),ordered.end());
    return ordered;
}

QList<QPointF> WireRouter::avoid(const Route& preferred, Terminal start, Terminal end) const
{
    if (preferred.size() < 2) return preferred;
    auto area = bounds(preferred);
    for (;;) {
        Boxes obstacles;
        QRectF first, last;
        bool collision = false;
        for (int index : candidates(area,start.id,end.id)) {
            const auto& obstacle=m_obstacles.at(index);
            auto rect = obstacle.rect;
            const bool source = obstacle.id == start.id, target = obstacle.id == end.id;
            if (!source && !target && !area.intersects(rect)) continue;
            // Function block bounds include the pin stubs on either side.
            if ((source || target) && obstacle.block)
                rect.adjust(FunctionBlockItem::PortLineW,0,-FunctionBlockItem::PortLineW,0);
            if (source) first = rect;
            if (target) last = rect;
            obstacles << rect;
            const auto clearance = source || target ? rect : expanded(rect,CanvasGrid::step);
            for (int i=1; i<preferred.size() && !collision; ++i) {
                const auto a = preferred[i-1], b = preferred[i];
                if (source && i==1 && QPointF::dotProduct(b-a,start.outward)>0) continue;
                if (target && i==preferred.size()-1 && QPointF::dotProduct(a-b,end.outward)>0) continue;
                collision = crosses(a,b,clearance);
            }
        }
        if (!collision) return preferred;
        Route result;
        // Keep a visible gap where possible. Tight layouts can still use a
        // narrow channel. Never move a terminal to manufacture space.
        for (qreal gap : {margin, qreal(CanvasGrid::step), 0.}) {
            Boxes boxes;
            for (const auto& r : obstacles) boxes << expanded(r,gap);
            auto from = exitPoint(preferred.first(),start.outward,expanded(first,gap),gap);
            auto to = exitPoint(preferred.last(),end.outward,expanded(last,gap),gap);
            if (blocked(from,from,boxes) || blocked(to,to,boxes)) continue;
            bool leadBlocked = false;
            for (int i=0; i<boxes.size(); ++i) {
                if ((obstacles[i] != first && crosses(preferred.first(),from,boxes[i])) ||
                    (obstacles[i] != last && crosses(preferred.last(),to,boxes[i]))) {
                    leadBlocked = true;
                    break;
                }
            }
            if (leadBlocked) continue;
            Route stops{from};
            // Retain unobstructed manual bends. A simple dogleg can be replaced
            // as a whole instead of forcing a turn against the obstacle.
            if (preferred.size()>4) for (int i=1; i+1<preferred.size(); ++i)
                if (!blocked(preferred[i],preferred[i],boxes)) stops << preferred[i];
            stops << to;
            result = {preferred.first()};
            for (int i=1; i<stops.size(); ++i) {
                const auto leg = connectPoints(stops[i-1],stops[i],boxes);
                if (leg.isEmpty()) { result.clear(); break; }
                result << leg;
            }
            if (result.isEmpty()) {
                const auto direct = connectPoints(from,to,boxes);
                if (direct.isEmpty()) continue;
                result = Route{preferred.first()} + direct;
            }
            result << preferred.last();
            result = WireGeometry::simplified(result);
            break;
        }
        if (result.isEmpty()) return preferred; // Overlapping symbols may enclose a port.
        const auto needed = bounds(result);
        if (area.contains(needed)) return result;
        // A detour outside the original corridor can meet additional symbols.
        area = area.united(needed);
    }
}
