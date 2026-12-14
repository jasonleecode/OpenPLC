#pragma once
#include <QPointF>
#include <QtMath>

namespace CanvasGrid {
constexpr int spacing = 20; // Background dots
constexpr int step = 5;     // Fine grid shared by symbols and wire handles

inline qreal snap(qreal v) { return qRound64(v / step) * qreal(step); }
inline QPointF snap(QPointF p) { return {snap(p.x()), snap(p.y())}; }

// A horizontal gesture must not move an imported, off-grid point vertically.
inline QPointF dragDelta(QPointF raw, QPointF snapped) {
    return {qAbs(raw.x()) < step / 2. ? 0 : snapped.x(),
            qAbs(raw.y()) < step / 2. ? 0 : snapped.y()};
}
}
