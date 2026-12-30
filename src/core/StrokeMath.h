#pragma once

#include "core/Types.h"

#include <QPolygonF>
#include <QRectF>

#include <vector>

namespace StrokeMath {

// Expands a bounding box by a single new point in O(1) time.
void expandBounds(QRectF& bounds, const QPointF& pt, bool isFirstPoint);

// Recomputes a stroke's bounding box from scratch (e.g. after partial splitting).
void recomputeBounds(Stroke& stroke);

// Bounding box padded by half the stroke's max rendered width so thick strokes
// touching the screen edge or eraser box are never missed.
QRectF paddedBoundsMm(const Stroke& stroke);

// Shortest distance from point 'p' to segment 'a'->'b'.
qreal distancePointToSegment(const QPointF& p, const QPointF& a, const QPointF& b);

// Linearly interpolates position AND pressure between two stroke points.
StrokePoint lerpStrokePoint(const StrokePoint& a, const StrokePoint& b, qreal t);

// Exact parameter(s) t where line segment a->b intersects circle (center, radius).
bool segmentCircleIntersections(const QPointF& a, const QPointF& b,
                                const QPointF& center, qreal radius,
                                qreal& t1, qreal& t2);

// True if any segment (or single dot) of stroke lies within radiusMm of center.
bool strokeHitsCircle(const Stroke& stroke, const QPointF& center, qreal radiusMm);

// True if >= 50% of stroke's points (or its dot) lie inside the closed loop.
bool strokeSurroundedByLoop(const Stroke& stroke, const QPolygonF& loop);

// Splits a stroke where segments cross circle (center, radiusMm).
// Returns true if the stroke was modified; surviving pieces are written to outFragments.
bool splitStrokeByCircle(const Stroke& stroke, const QPointF& center,
                         qreal radiusMm, std::vector<Stroke>& outFragments);

} // namespace StrokeMath
