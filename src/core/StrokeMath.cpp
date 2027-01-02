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

void simplifyFreehandStroke(Stroke& stroke, qreal posTolMm, qreal pressureTol) {
    if (stroke.shapeKind != StrokeShapeKind::Freehand || stroke.points.size() <= 4) {
        return;
    }
    const auto& pts = stroke.points;
    const size_t n = pts.size();
    std::vector<StrokePoint> out;
    out.reserve(n);
    out.push_back(pts.front());

    size_t anchor = 0;
    const qreal minStepSq = (posTolMm * 2.2) * (posTolMm * 2.2);

    for (size_t i = 1; i + 1 < n; ++i) {
        const StrokePoint& prev = out.back();
        const StrokePoint& curr = pts[i];
        const StrokePoint& next = pts[i + 1];

        const qreal dx = curr.pos.x() - prev.pos.x();
        const qreal dy = curr.pos.y() - prev.pos.y();
        const qreal distSq = dx * dx + dy * dy;

        const bool pressureChanged =
            (stroke.pressureSensitivity > 0.02) &&
            (std::abs(curr.pressure - prev.pressure) >= pressureTol);

        // Preserve audio timing checkpoints roughly every 50 ms so synchronized replay stays crisp.
        const bool audioCheckpoint =
            (curr.audioTimeMs >= 0 && prev.audioTimeMs >= 0 &&
             (curr.audioTimeMs - prev.audioTimeMs) >= 50);

        if (pressureChanged || audioCheckpoint) {
            out.push_back(curr);
            anchor = i;
            continue;
        }

        if (distSq < minStepSq) {
            // Very dense micro-sample: keep only if it deviates perceptibly from prev -> next.
            if (distancePointToSegment(curr.pos, prev.pos, next.pos) < posTolMm) {
                continue;
            }
        } else {
            // Check perpendicular deviation of all skipped points from prev -> next against posTolMm.
            bool flat = true;
            for (size_t k = anchor + 1; k <= i; ++k) {
                if (distancePointToSegment(pts[k].pos, prev.pos, next.pos) > posTolMm) {
                    flat = false;
                    break;
                }
            }
            if (flat && (std::hypot(next.pos.x() - prev.pos.x(), next.pos.y() - prev.pos.y()) < 4.5)) {
                continue;
            }
        }

        out.push_back(curr);
        anchor = i;
    }

    out.push_back(pts.back());
    if (out.size() < n) {
        out.shrink_to_fit();
        stroke.points = std::move(out);
    }
}

void smoothStrokeTaubin(Stroke& stroke, qreal strength, int iterations,
                        qreal chordMm, size_t startIdx, size_t endIdx) {
    if (stroke.shapeKind != StrokeShapeKind::Freehand) {
        return;
    }
    auto& pts = stroke.points;
    const size_t n = pts.size();
    if (n < 4 || strength <= 0.01 || iterations <= 0) {
        return;
    }

    const size_t lo = std::clamp<size_t>(startIdx, 1, n - 2);
    const size_t hi = std::min<size_t>(endIdx, n - 2);
    if (lo > hi) {
        return;
    }

    const size_t count = hi - lo + 1;
    std::vector<qreal> cornerWeight(count, 1.0);

    // Measure local turning angle over a ~3 px chord so micro-tremor is ignored while
    // intentional sharp corners / reversals ('h' stem cusp, 'M', 'W', 'z') are 100% preserved!
    const qreal minChordSq = chordMm * chordMm;
    for (size_t i = lo; i <= hi; ++i) {
        size_t b = i;
        while (b > 0) {
            const QPointF d = pts[i].pos - pts[b - 1].pos;
            --b;
            if (d.x() * d.x() + d.y() * d.y() >= minChordSq) break;
        }
        size_t f = i;
        while (f + 1 < n) {
            const QPointF d = pts[f + 1].pos - pts[i].pos;
            ++f;
            if (d.x() * d.x() + d.y() * d.y() >= minChordSq) break;
        }
        const QPointF vIn = pts[i].pos - pts[b].pos;
        const QPointF vOut = pts[f].pos - pts[i].pos;
        const qreal lenIn = std::hypot(vIn.x(), vIn.y());
        const qreal lenOut = std::hypot(vOut.x(), vOut.y());
        if (lenIn > 1e-6 && lenOut > 1e-6) {
            const qreal cosT = (vIn.x() * vOut.x() + vIn.y() * vOut.y()) / (lenIn * lenOut);
            // cosT <= 0.15 (>~81 deg turn) -> pinned sharp corner (0.0)
            // cosT >= 0.72 (<~44 deg turn) -> full curve smoothing (1.0)
            if (cosT <= 0.15) {
                cornerWeight[i - lo] = 0.0;
            } else if (cosT < 0.72) {
                const qreal t = (cosT - 0.15) / (0.72 - 0.15);
                cornerWeight[i - lo] = t * t * (3.0 - 2.0 * t);
            }
        }
    }

    // Taubin shrinkage-free smoothing alternates a +lambda pass with a -mu pass
    // (|mu| slightly > lambda), eliminating hand tremor without shrinking loops or arches!
    const qreal lambda = std::clamp(0.42 * strength, 0.05, 0.48);
    const qreal mu = -lambda * 1.04;
    std::vector<QPointF> tmp(count);

    auto applyPass = [&](qreal factor) {
        for (size_t i = lo; i <= hi; ++i) {
            const qreal w = cornerWeight[i - lo];
            if (w <= 1e-4) {
                tmp[i - lo] = pts[i].pos;
                continue;
            }
            // Distance-weighted neighbor midpoint handles non-uniform stylus sample spacing cleanly.
            const QPointF prev = pts[i - 1].pos;
            const QPointF curr = pts[i].pos;
            const QPointF next = pts[i + 1].pos;
            const qreal d1 = std::max<qreal>(1e-5, std::hypot(curr.x() - prev.x(), curr.y() - prev.y()));
            const qreal d2 = std::max<qreal>(1e-5, std::hypot(next.x() - curr.x(), next.y() - curr.y()));
            const QPointF avg = (prev * d2 + next * d1) / (d1 + d2);
            tmp[i - lo] = curr + (avg - curr) * (factor * w);
        }
        for (size_t i = lo; i <= hi; ++i) {
            pts[i].pos = tmp[i - lo];
        }
    };

    for (int iter = 0; iter < iterations; ++iter) {
        applyPass(lambda);
        applyPass(mu);
    }
    // One tiny final +lambda polish removes any high-frequency ripple left by -mu.
    applyPass(lambda * 0.35);
}

} // namespace StrokeMath
