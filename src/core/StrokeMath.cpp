#include "core/StrokeMath.h"

#include <algorithm>
#include <cmath>

namespace StrokeMath {

void expandBounds(QRectF& bounds, const QPointF& pt, bool isFirstPoint) {
    if (isFirstPoint) {
        bounds = QRectF(pt, pt);
        return;
    }
    const qreal left = std::min(bounds.left(), pt.x());
    const qreal right = std::max(bounds.right(), pt.x());
    const qreal top = std::min(bounds.top(), pt.y());
    const qreal bottom = std::max(bounds.bottom(), pt.y());
    bounds = QRectF(QPointF(left, top), QPointF(right, bottom));
}

void recomputeBounds(Stroke& stroke) {
    for (size_t i = 0; i < stroke.points.size(); ++i) {
        expandBounds(stroke.boundsMm, stroke.points[i].pos, i == 0);
    }
}

QRectF paddedBoundsMm(const Stroke& stroke) {
    const qreal mult = (stroke.penType == PenType::Highlighter) ? 0.65 : 1.05;
    const qreal pad = stroke.baseWidth * mult;
    return stroke.boundsMm.adjusted(-pad, -pad, pad, pad);
}

qreal distancePointToSegment(const QPointF& p, const QPointF& a, const QPointF& b) {
    const QPointF ab = b - a;
    const qreal lenSq = ab.x() * ab.x() + ab.y() * ab.y();
    if (lenSq <= 1e-9) {
        return std::hypot(p.x() - a.x(), p.y() - a.y());
    }
    const QPointF ap = p - a;
    const qreal t = std::clamp((ap.x() * ab.x() + ap.y() * ab.y()) / lenSq, 0.0, 1.0);
    const QPointF closest = a + ab * t;
    return std::hypot(p.x() - closest.x(), p.y() - closest.y());
}

StrokePoint lerpStrokePoint(const StrokePoint& a, const StrokePoint& b, qreal t) {
    return StrokePoint{a.pos + (b.pos - a.pos) * t,
                       a.pressure + (b.pressure - a.pressure) * t};
}

bool segmentCircleIntersections(const QPointF& a, const QPointF& b,
                                const QPointF& center, qreal radius,
                                qreal& t1, qreal& t2) {
    const QPointF d = b - a;
    const QPointF f = a - center;
    const qreal A = d.x() * d.x() + d.y() * d.y();
    if (A <= 1e-12) {
        return false;
    }
    const qreal B = 2.0 * (f.x() * d.x() + f.y() * d.y());
    const qreal C = f.x() * f.x() + f.y() * f.y() - radius * radius;
    const qreal disc = B * B - 4.0 * A * C;
    if (disc <= 0.0) {
        return false;
    }
    const qreal sqrtDisc = std::sqrt(disc);
    t1 = (-B - sqrtDisc) / (2.0 * A);
    t2 = (-B + sqrtDisc) / (2.0 * A);
    return true;
}

bool strokeHitsCircle(const Stroke& stroke, const QPointF& center, qreal radiusMm) {
    const auto& pts = stroke.points;
    if (pts.empty()) {
        return true;
    }
    if (pts.size() == 1) {
        return std::hypot(center.x() - pts[0].pos.x(), center.y() - pts[0].pos.y()) <= radiusMm;
    }
    for (size_t i = 1; i < pts.size(); ++i) {
        if (distancePointToSegment(center, pts[i - 1].pos, pts[i].pos) <= radiusMm) {
            return true;
        }
    }
    return false;
}

bool strokeSurroundedByLoop(const Stroke& stroke, const QPolygonF& loop) {
    const auto& pts = stroke.points;
    if (pts.empty()) {
        return true;
    }
    size_t insideCount = 0;
    for (const StrokePoint& pt : pts) {
        if (loop.containsPoint(pt.pos, Qt::OddEvenFill)) {
            ++insideCount;
        }
    }
    return (pts.size() == 1) ? (insideCount == 1) : (insideCount * 2 >= pts.size());
}

bool splitStrokeByCircle(const Stroke& stroke, const QPointF& center,
                         qreal radiusMm, std::vector<Stroke>& outFragments) {
    const auto& pts = stroke.points;
    if (pts.empty()) {
        return true;
    }

    const qreal rSq = radiusMm * radiusMm;
    auto isInside = [&](const QPointF& pt) {
        const qreal dx = pt.x() - center.x();
        const qreal dy = pt.y() - center.y();
        return (dx * dx + dy * dy) <= rSq;
    };

    if (pts.size() == 1) {
        if (isInside(pts[0].pos)) {
            return true;
        }
        return false;
    }

    bool modified = false;
    Stroke current;
    current.color = stroke.color;
    current.baseWidth = stroke.baseWidth;
    current.penType = stroke.penType;
    current.pressureSensitivity = stroke.pressureSensitivity;
    current.markerShape = stroke.markerShape;
    current.lineStyle = stroke.lineStyle;

    auto flushFragment = [&]() {
        if (!current.points.empty()) {
            recomputeBounds(current);
            outFragments.push_back(std::move(current));
            current = Stroke{};
            current.color = stroke.color;
            current.baseWidth = stroke.baseWidth;
            current.penType = stroke.penType;
            current.pressureSensitivity = stroke.pressureSensitivity;
            current.markerShape = stroke.markerShape;
            current.lineStyle = stroke.lineStyle;
        }
    };

    if (!isInside(pts[0].pos)) {
        current.points.push_back(pts[0]);
    } else {
        modified = true;
    }

    for (size_t i = 1; i < pts.size(); ++i) {
        const StrokePoint& a = pts[i - 1];
        const StrokePoint& b = pts[i];
        const bool aIn = isInside(a.pos);
        const bool bIn = isInside(b.pos);

        qreal t1 = 0.0;
        qreal t2 = 0.0;
        const bool hits = segmentCircleIntersections(a.pos, b.pos, center, radiusMm, t1, t2);

        if (!aIn && !bIn) {
            if (hits && t1 > 0.0 && t2 < 1.0 && t1 < t2) {
                current.points.push_back(lerpStrokePoint(a, b, t1));
                flushFragment();
                current.points.push_back(lerpStrokePoint(a, b, t2));
                current.points.push_back(b);
                modified = true;
            } else {
                current.points.push_back(b);
            }
        } else if (!aIn && bIn) {
            if (hits && t1 >= 0.0 && t1 <= 1.0) {
                current.points.push_back(lerpStrokePoint(a, b, t1));
            }
            flushFragment();
            modified = true;
        } else if (aIn && !bIn) {
            if (hits && t2 >= 0.0 && t2 <= 1.0) {
                current.points.push_back(lerpStrokePoint(a, b, t2));
            }
            current.points.push_back(b);
            modified = true;
        } else {
            modified = true;
        }
    }
    flushFragment();

    if (!modified) {
        outFragments.clear();
    }
    return modified;
}

} // namespace StrokeMath
