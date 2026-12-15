#pragma once
#include <QList>
#include <QMap>
#include <QHash>
#include <QRectF>

class QGraphicsItem;

// Take one snapshot per scene update. Changing a path invalidates the Qt
// scene index, so querying the scene afresh for each wire is expensive.
class WireRouter {
public:
    explicit WireRouter(const QMap<int,QGraphicsItem*>& items);
    struct Terminal {
        int id;
        QPointF outward;
    };
    QList<QPointF> avoid(const QList<QPointF>& preferred, Terminal start, Terminal end) const;

private:
    struct Obstacle {
        int id;
        QRectF rect;
        bool block;
    };
    QList<Obstacle> m_obstacles;
    QHash<QPair<int,int>,QList<int>> m_cells;
    QHash<int,int> m_indices;
    QList<int> m_large;
    QList<int> candidates(QRectF area, int start, int end) const;
};
