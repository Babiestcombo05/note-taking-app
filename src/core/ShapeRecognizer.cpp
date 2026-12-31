#include "core/ShapeRecognizer.h"
#include "core/StrokeMath.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr qreal kPi = 3.14159265358979323846;

qreal distPt(const QPointF& a, const QPointF& b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

qreal polylineLength(const std::vector<QPointF>& pts) {
    qreal total = 0.0;
    for (size_t i = 1; i < pts.size(); ++i) {
        total += distPt(pts[i - 1], pts[i]);
    }
    return total;
}

std::vector<QPointF> resamplePolyline(const std::vector<QPointF>& pts, int targetCount) {
    std::vector<QPointF> out;
    if (pts.size() < 2 || targetCount < 2) {
        return pts;
    }
    const qreal totalLen = polylineLength(pts);
    if (totalLen < 1e-6) {
        return pts;
    }

    const qreal step = totalLen / static_cast<qreal>(targetCount);
    out.reserve(targetCount);
    out.push_back(pts.front());

    qreal accum = 0.0;
    QPointF prev = pts.front();
    for (size_t i = 1; i < pts.size(); ++i) {
        QPointF curr = pts[i];
        qreal segLen = distPt(prev, curr);
        while (accum + segLen >= step && static_cast<int>(out.size()) < targetCount) {
            const qreal remain = step - accum;
            const qreal t = (segLen > 1e-9) ? (remain / segLen) : 0.0;
            const QPointF nextPt = prev + (curr - prev) * t;
            out.push_back(nextPt);
            prev = nextPt;
            segLen = distPt(prev, curr);
            accum = 0.0;
        }
        accum += segLen;
        prev = curr;
    }
    while (static_cast<int>(out.size()) < targetCount) {
        out.push_back(pts.back());
    }
    return out;
}

void rdpRecurse(const std::vector<QPointF>& pts, size_t start, size_t end,
                qreal eps, std::vector<bool>& keep) {
    if (end <= start + 1) {
        return;
    }
    qreal maxDist = -1.0;
    size_t maxIdx = start;
    for (size_t i = start + 1; i < end; ++i) {
        const qreal d = StrokeMath::distancePointToSegment(pts[i], pts[start], pts[end]);
        if (d > maxDist) {
            maxDist = d;
            maxIdx = i;
        }
    }
    if (maxDist > eps) {
        keep[maxIdx] = true;
        rdpRecurse(pts, start, maxIdx, eps, keep);
        rdpRecurse(pts, maxIdx, end, eps, keep);
    }
}

// Measures turning-angle peaks around a closed resampled loop (N = 96).
// On a smooth circle, turning angle is uniform everywhere (~30-38 deg).
// On a Triangle/Square/Pentagon/Hexagon, straight edges have low turn (< 20 deg)
// and corners form distinct sharp peaks (> 35 deg)!
struct CornerAnalysis {
    int peakCount = 0;
    qreal medianTurnDeg = 0.0;
    qreal meanPeakTurnDeg = 0.0;
};

CornerAnalysis analyzeLoopCorners(const std::vector<QPointF>& samples) {
    CornerAnalysis out;
    const int n = static_cast<int>(samples.size());
    if (n < 24) {
        return out;
    }
    constexpr int stride = 4;
    std::vector<qreal> turns(n, 0.0);
    for (int i = 0; i < n; ++i) {
        const QPointF prev = samples[(i - stride + n) % n];
        const QPointF curr = samples[i];
        const QPointF next = samples[(i + stride) % n];
        const QPointF v1 = curr - prev;
        const QPointF v2 = next - curr;
        const qreal l1 = std::hypot(v1.x(), v1.y());
        const qreal l2 = std::hypot(v2.x(), v2.y());
        if (l1 > 1e-6 && l2 > 1e-6) {
            const qreal cosA = std::clamp((v1.x() * v2.x() + v1.y() * v2.y()) / (l1 * l2), -1.0, 1.0);
            turns[i] = std::acos(cosA) * (180.0 / kPi);
        }
    }

    // Compute median turning angle (low on polygons because edges are straight!).
    std::vector<qreal> sorted = turns;
    std::sort(sorted.begin(), sorted.end());
    out.medianTurnDeg = sorted[n / 2];

    // Find local maxima separated by at least 7 samples (~7% of perimeter).
    const qreal peakThresh = std::max(30.0, out.medianTurnDeg * 1.65);
    std::vector<int> peaks;
    for (int i = 0; i < n; ++i) {
        if (turns[i] < peakThresh) {
            continue;
        }
        bool isLocalMax = true;
        for (int d = -4; d <= 4; ++d) {
            if (d == 0) continue;
            if (turns[(i + d + n) % n] > turns[i]) {
                isLocalMax = false;
                break;
            }
        }
        if (isLocalMax) {
            if (!peaks.empty() && (i - peaks.back()) < 7) {
                if (turns[i] > turns[peaks.back()]) {
                    peaks.back() = i;
                }
            } else {
                peaks.push_back(i);
            }
        }
    }
    // Check wrap-around distance between last and first peak.
    if (peaks.size() >= 2 && (peaks.front() + n - peaks.back()) < 7) {
        if (turns[peaks.front()] >= turns[peaks.back()]) {
            peaks.pop_back();
        } else {
            peaks.erase(peaks.begin());
        }
    }

    out.peakCount = static_cast<int>(peaks.size());
    if (!peaks.empty()) {
        qreal sum = 0.0;
        for (int idx : peaks) sum += turns[idx];
        out.meanPeakTurnDeg = sum / static_cast<qreal>(peaks.size());
    }
    return out;
}

std::vector<QPointF> extractClosedCorners(const std::vector<QPointF>& loopPts,
                                          const QPointF& centroid, qreal perimeter,
                                          qreal epsFactor = 0.020) {
    if (loopPts.size() < 6) {
        return {};
    }
    size_t bestIdx = 0;
    qreal bestDist = -1.0;
    for (size_t i = 0; i < loopPts.size(); ++i) {
        const qreal d = distPt(loopPts[i], centroid);
        if (d > bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }

    std::vector<QPointF> ordered;
    ordered.reserve(loopPts.size() + 1);
    for (size_t i = 0; i < loopPts.size(); ++i) {
        ordered.push_back(loopPts[(bestIdx + i) % loopPts.size()]);
    }
    ordered.push_back(ordered.front());

    std::vector<bool> keep(ordered.size(), false);
    keep.front() = true;
    keep.back() = true;
    rdpRecurse(ordered, 0, ordered.size() - 1, perimeter * epsFactor, keep);

    std::vector<QPointF> corners;
    for (size_t i = 0; i + 1 < ordered.size(); ++i) {
        if (keep[i]) {
            corners.push_back(ordered[i]);
        }
    }

    // Merge consecutive vertices closer than 6.5% of perimeter.
    bool changed = true;
    while (changed && corners.size() > 3) {
        changed = false;
        for (size_t i = 0; i < corners.size(); ++i) {
            const size_t next = (i + 1) % corners.size();
            if (distPt(corners[i], corners[next]) < perimeter * 0.065) {
                corners[i] = 0.5 * (corners[i] + corners[next]);
                corners.erase(corners.begin() + static_cast<ptrdiff_t>(next));
                changed = true;
                break;
            }
        }
    }

    // Prune near-collinear vertices (interior angle > 158 deg).
    changed = true;
    while (changed && corners.size() > 3) {
        changed = false;
        for (size_t i = 0; i < corners.size(); ++i) {
            const QPointF prev = corners[(i + corners.size() - 1) % corners.size()];
            const QPointF curr = corners[i];
            const QPointF next = corners[(i + 1) % corners.size()];
            const QPointF v1 = prev - curr;
            const QPointF v2 = next - curr;
            const qreal l1 = std::hypot(v1.x(), v1.y());
            const qreal l2 = std::hypot(v2.x(), v2.y());
            if (l1 < 1e-6 || l2 < 1e-6) {
                corners.erase(corners.begin() + static_cast<ptrdiff_t>(i));
                changed = true;
                break;
            }
            const qreal cosA = std::clamp((v1.x() * v2.x() + v1.y() * v2.y()) / (l1 * l2), -1.0, 1.0);
            const qreal angleDeg = std::acos(cosA) * (180.0 / kPi);
            if (angleDeg > 158.0) {
                corners.erase(corners.begin() + static_cast<ptrdiff_t>(i));
                changed = true;
                break;
            }
        }
    }
    return corners;
}

qreal polygonRmsError(const std::vector<QPointF>& samples, const std::vector<QPointF>& poly, qreal normScale) {
    if (samples.empty() || poly.size() < 3 || normScale < 1e-6) {
        return 1e9;
    }
    qreal sumSq = 0.0;
    for (const QPointF& s : samples) {
        qreal minD = std::numeric_limits<qreal>::max();
        for (size_t i = 0; i < poly.size(); ++i) {
            const QPointF& a = poly[i];
            const QPointF& b = poly[(i + 1) % poly.size()];
            minD = std::min(minD, StrokeMath::distancePointToSegment(s, a, b));
        }
        sumSq += minD * minD;
    }
    return std::sqrt(sumSq / static_cast<qreal>(samples.size())) / normScale;
}

// Builds a closed polygon stroke with sharp corners even under quadratic Bezier rendering.
std::vector<StrokePoint> buildCrispPolygonStroke(const std::vector<QPointF>& verts, qreal pressure) {
    std::vector<StrokePoint> out;
    if (verts.size() < 3) {
        return out;
    }
    out.reserve(verts.size() * 3 + 1);
    for (size_t i = 0; i < verts.size(); ++i) {
        const QPointF& a = verts[i];
        const QPointF& b = verts[(i + 1) % verts.size()];
        if (i == 0) {
            out.push_back(StrokePoint{a, pressure});
        }
        out.push_back(StrokePoint{a + (b - a) * 0.03, pressure});
        out.push_back(StrokePoint{a + (b - a) * 0.97, pressure});
        out.push_back(StrokePoint{b, pressure});
    }
    return out;
}

std::vector<QPointF> makeRegularPolygon(const QPointF& center, qreal radius, int sides, qreal startAngleRad) {
    std::vector<QPointF> verts;
    verts.reserve(sides);
    for (int i = 0; i < sides; ++i) {
        const qreal a = startAngleRad + (2.0 * kPi * i) / static_cast<qreal>(sides);
        verts.push_back(QPointF(center.x() + radius * std::cos(a),
                                center.y() + radius * std::sin(a)));
    }
    return verts;
}

std::vector<QPointF> bestFitRegularPolygon(const std::vector<QPointF>& samples,
                                           const QPointF& center, qreal meanR,
                                           int sides, qreal& outErr) {
    const qreal circumR = meanR / std::cos(kPi / static_cast<qreal>(sides) * 0.52);
    outErr = 1e9;
    std::vector<QPointF> bestVerts;
    const int angleSteps = 24;
    const qreal period = 2.0 * kPi / static_cast<qreal>(sides);
    for (int k = 0; k < angleSteps; ++k) {
        const qreal phi = (period * k) / static_cast<qreal>(angleSteps);
        const auto cand = makeRegularPolygon(center, circumR, sides, phi);
        const qreal err = polygonRmsError(samples, cand, meanR);
        if (err < outErr) {
            outErr = err;
            bestVerts = cand;
        }
    }
    return bestVerts;
}

qreal snapAngleToAxis(qreal rad, qreal toleranceDeg = 6.0) {
    const qreal deg = rad * (180.0 / kPi);
    const qreal nearest90 = std::round(deg / 90.0) * 90.0;
    if (std::abs(deg - nearest90) <= toleranceDeg) {
        return nearest90 * (kPi / 180.0);
    }
    return rad;
}

std::vector<StrokePoint> buildEllipseStroke(const QPointF& center, qreal a, qreal b,
                                            qreal angleRad, qreal pressure) {
    constexpr int segs = 72;
    const qreal cosA = std::cos(angleRad);
    const qreal sinA = std::sin(angleRad);
    std::vector<StrokePoint> pts;
    pts.reserve(segs + 1);
    for (int i = 0; i <= segs; ++i) {
        const qreal t = (2.0 * kPi * i) / static_cast<qreal>(segs);
        const qreal lx = a * std::cos(t);
        const qreal ly = b * std::sin(t);
        pts.push_back(StrokePoint{
            QPointF(center.x() + lx * cosA - ly * sinA,
                    center.y() + lx * sinA + ly * cosA),
            pressure
        });
    }
    return pts;
}
} // namespace

namespace ShapeRecognizer {

std::vector<QPointF> rectCornersMm(const QPointF& centerMm,
                                   qreal halfW, qreal halfH, qreal angleRad) {
    const qreal c = std::cos(angleRad);
    const qreal s = std::sin(angleRad);
    // [topLeft, topRight, bottomRight, bottomLeft] in rotated local frame.
    return {
        centerMm + QPointF(-halfW * c + halfH * s, -halfW * s - halfH * c),
        centerMm + QPointF( halfW * c + halfH * s,  halfW * s - halfH * c),
        centerMm + QPointF( halfW * c - halfH * s,  halfW * s + halfH * c),
        centerMm + QPointF(-halfW * c - halfH * s, -halfW * s + halfH * c),
    };
}

std::vector<StrokePoint> buildRectStrokePoints(const QPointF& centerMm,
                                               qreal halfW, qreal halfH,
                                               qreal angleRad, qreal pressure) {
    return buildCrispPolygonStroke(rectCornersMm(centerMm, halfW, halfH, angleRad), pressure);
}

std::vector<QPointF> ellipseAxisHandlesMm(const QPointF& centerMm,
                                          qreal halfW, qreal halfH, qreal angleRad) {
    const qreal c = std::cos(angleRad);
    const qreal s = std::sin(angleRad);
    // [top (0, -halfH), right (+halfW, 0), bottom (0, +halfH), left (-halfW, 0)]
    return {
        centerMm + QPointF( halfH * s, -halfH * c),
        centerMm + QPointF( halfW * c,  halfW * s),
        centerMm + QPointF(-halfH * s,  halfH * c),
        centerMm + QPointF(-halfW * c, -halfW * s),
    };
}

std::vector<StrokePoint> buildEllipseStrokePoints(const QPointF& centerMm,
                                                  qreal halfW, qreal halfH,
                                                  qreal angleRad, qreal pressure) {
    return buildEllipseStroke(centerMm, halfW, halfH, angleRad, pressure);
}

Result recognize(const std::vector<StrokePoint>& rawPoints, qreal avgPressure) {
    Result res;
    if (rawPoints.size() < 2) {
        return res;
    }

    std::vector<QPointF> pts;
    pts.reserve(rawPoints.size());
    qreal minX = rawPoints[0].pos.x(), maxX = minX;
    qreal minY = rawPoints[0].pos.y(), maxY = minY;
    for (const StrokePoint& sp : rawPoints) {
        pts.push_back(sp.pos);
        minX = std::min(minX, sp.pos.x());
        maxX = std::max(maxX, sp.pos.x());
        minY = std::min(minY, sp.pos.y());
        maxY = std::max(maxY, sp.pos.y());
    }

    const qreal diag = std::hypot(maxX - minX, maxY - minY);
    if (diag < 4.0) {
        return res;
    }

    const qreal totalLen = polylineLength(pts);
    const qreal gap = distPt(pts.front(), pts.back());

    // 1. Check if this is a CLOSED shape (start & end meet closely relative to perimeter).
    const bool isClosed = (diag >= 10.0) && (totalLen >= 24.0) &&
                          (gap <= std::max(12.0, totalLen * 0.24));

    if (isClosed) {
        std::vector<QPointF> closed = pts;
        closed.push_back(pts.front());
        const qreal perimeter = polylineLength(closed);
        const std::vector<QPointF> samples = resamplePolyline(closed, 96);

        // Compute centroid and PCA principal axes.
        QPointF centroid(0.0, 0.0);
        for (const QPointF& p : samples) {
            centroid += p;
        }
        centroid /= static_cast<qreal>(samples.size());

        qreal sxx = 0.0, syy = 0.0, sxy = 0.0;
        for (const QPointF& p : samples) {
            const qreal dx = p.x() - centroid.x();
            const qreal dy = p.y() - centroid.y();
            sxx += dx * dx;
            syy += dy * dy;
            sxy += dx * dy;
        }
        sxx /= static_cast<qreal>(samples.size());
        syy /= static_cast<qreal>(samples.size());
        sxy /= static_cast<qreal>(samples.size());

        const qreal theta = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
        const qreal cosT = std::cos(theta);
        const qreal sinT = std::sin(theta);

        qreal varU = 0.0, varV = 0.0;
        qreal minU = 1e9, maxU = -1e9, minV = 1e9, maxV = -1e9;
        qreal sumR = 0.0;
        for (const QPointF& p : samples) {
            const qreal dx = p.x() - centroid.x();
            const qreal dy = p.y() - centroid.y();
            const qreal u = dx * cosT + dy * sinT;
            const qreal v = -dx * sinT + dy * cosT;
            varU += u * u;
            varV += v * v;
            minU = std::min(minU, u);
            maxU = std::max(maxU, u);
            minV = std::min(minV, v);
            maxV = std::max(maxV, v);
            sumR += std::hypot(dx, dy);
        }
        varU /= static_cast<qreal>(samples.size());
        varV /= static_cast<qreal>(samples.size());
        const qreal meanR = sumR / static_cast<qreal>(samples.size());

        qreal semiA = std::max(1.0, std::sqrt(2.0 * std::max(varU, 1e-6)));
        qreal semiB = std::max(1.0, std::sqrt(2.0 * std::max(varV, 1e-6)));
        qreal ellipseAngle = theta;
        if (semiB > semiA) {
            std::swap(semiA, semiB);
            ellipseAngle += kPi * 0.5;
        }

        const qreal cosE = std::cos(ellipseAngle);
        const qreal sinE = std::sin(ellipseAngle);
        qreal ellipseErrSq = 0.0;
        for (const QPointF& p : samples) {
            const qreal dx = p.x() - centroid.x();
            const qreal dy = p.y() - centroid.y();
            const qreal u = (dx * cosE + dy * sinE) / semiA;
            const qreal v = (-dx * sinE + dy * cosE) / semiB;
            const qreal rNorm = std::hypot(u, v);
            ellipseErrSq += (rNorm - 1.0) * (rNorm - 1.0);
        }
        const qreal ellipseErr = std::sqrt(ellipseErrSq / static_cast<qreal>(samples.size()));

        // Dual corner analysis: turning-angle peaks + RDP corners.
        const CornerAnalysis cornerStats = analyzeLoopCorners(samples);
        const std::vector<QPointF> corners = extractClosedCorners(samples, centroid, perimeter, 0.020);
        const int rdpK = static_cast<int>(corners.size());

        // True polygons have sharp corners AND straight edges (low medianTurnDeg, high peak/median ratio).
        const qreal peakToMedian =
            cornerStats.meanPeakTurnDeg / std::max(6.0, cornerStats.medianTurnDeg);
        const bool hasPolygonalCorners =
            (cornerStats.peakCount >= 3 && cornerStats.peakCount <= 6 &&
             peakToMedian >= 1.85 && cornerStats.medianTurnDeg <= 24.0);

        // Determine effective vertex count (prefer turning-angle peaks for 5 & 6!).
        int k = rdpK;
        if (hasPolygonalCorners && (cornerStats.peakCount == 5 || cornerStats.peakCount == 6)) {
            k = cornerStats.peakCount;
        } else if (hasPolygonalCorners && cornerStats.peakCount == 3 && rdpK != 4) {
            k = 3;
        }

        Kind polyKind = Kind::None;
        QString polyLabel;
        std::vector<QPointF> polyVerts;
        qreal polyErr = 1e9;
        qreal rectHalfW = 0.0;
        qreal rectHalfH = 0.0;
        qreal rectAngle = 0.0;

        if (k == 3) {
            if (rdpK == 3) {
                const qreal s0 = distPt(corners[0], corners[1]);
                const qreal s1 = distPt(corners[1], corners[2]);
                const qreal s2 = distPt(corners[2], corners[0]);
                const qreal sAvg = (s0 + s1 + s2) / 3.0;
                const bool nearEquilateral =
                    std::abs(s0 - sAvg) < sAvg * 0.18 &&
                    std::abs(s1 - sAvg) < sAvg * 0.18 &&
                    std::abs(s2 - sAvg) < sAvg * 0.18;

                if (nearEquilateral) {
                    qreal regErr = 1e9;
                    const auto regTri = bestFitRegularPolygon(samples, centroid, meanR, 3, regErr);
                    const qreal rawErr = polygonRmsError(samples, corners, meanR);
                    if (regErr < rawErr * 1.35) {
                        polyVerts = regTri;
                        polyErr = regErr;
                    } else {
                        polyVerts = corners;
                        polyErr = rawErr;
                    }
                } else {
                    polyVerts = corners;
                    polyErr = polygonRmsError(samples, corners, meanR);
                }
            } else {
                polyVerts = bestFitRegularPolygon(samples, centroid, meanR, 3, polyErr);
            }
            polyKind = Kind::Triangle;
            polyLabel = "Triangle";
        } else if (k == 4) {
            const qreal rectW = maxU - minU;
            const qreal rectH = maxV - minV;
            const qreal snappedTheta = snapAngleToAxis(theta, 8.0);
            const qreal hw = rectW * 0.5;
            const qreal hh = rectH * 0.5;
            const qreal ratio = std::min(rectW, rectH) / std::max(1e-6, std::max(rectW, rectH));

            rectHalfW = (ratio >= 0.85) ? (0.5 * (hw + hh)) : hw;
            rectHalfH = (ratio >= 0.85) ? (0.5 * (hw + hh)) : hh;
            rectAngle = snappedTheta;

            const auto rectVerts = rectCornersMm(centroid, rectHalfW, rectHalfH, rectAngle);
            const qreal rectErr = polygonRmsError(samples, rectVerts, meanR);

            const qreal cS = std::cos(snappedTheta);
            const qreal sS = std::sin(snappedTheta);
            const std::vector<QPointF> diamondVerts = {
                centroid + QPointF( hw * cS,  hw * sS),
                centroid + QPointF(-hh * sS,  hh * cS),
                centroid + QPointF(-hw * cS, -hw * sS),
                centroid + QPointF( hh * sS, -hh * cS),
            };
            const qreal diamondErr = polygonRmsError(samples, diamondVerts, meanR);

            if (diamondErr < rectErr * 0.88 && diamondErr < 0.14) {
                polyVerts = diamondVerts;
                polyErr = diamondErr;
                polyKind = Kind::Diamond;
                polyLabel = "Diamond";
            } else if (rectErr < 0.16) {
                polyVerts = rectVerts;
                polyErr = rectErr;
                polyKind = (ratio >= 0.85) ? Kind::Square : Kind::Rectangle;
                polyLabel = (ratio >= 0.85) ? "Square" : "Rectangle";
            } else if (rdpK == 4) {
                polyVerts = corners;
                polyErr = polygonRmsError(samples, corners, meanR);
                polyKind = Kind::Rectangle;
                polyLabel = "Rectangle";
            }
        } else if (k == 5) {
            qreal regErr = 1e9;
            const auto reg5 = bestFitRegularPolygon(samples, centroid, meanR, 5, regErr);
            if (rdpK == 5) {
                const qreal rawErr = polygonRmsError(samples, corners, meanR);
                polyVerts = (regErr < rawErr * 1.45) ? reg5 : corners;
                polyErr = std::min(regErr, rawErr);
            } else {
                polyVerts = reg5;
                polyErr = regErr;
            }
            polyKind = Kind::Pentagon;
            polyLabel = "Pentagon";
        } else if (k == 6) {
            qreal regErr = 1e9;
            const auto reg6 = bestFitRegularPolygon(samples, centroid, meanR, 6, regErr);
            if (rdpK == 6) {
                const qreal rawErr = polygonRmsError(samples, corners, meanR);
                polyVerts = (regErr < rawErr * 1.45) ? reg6 : corners;
                polyErr = std::min(regErr, rawErr);
            } else {
                polyVerts = reg6;
                polyErr = regErr;
            }
            polyKind = Kind::Hexagon;
            polyLabel = "Hexagon";
        }

        // Compare Polygon vs Circle/Ellipse:
        // When sharp polygonal corners + straight edges are detected (hasPolygonalCorners),
        // Pentagon & Hexagon win decisively even though a 6-gon is geometrically close to a circle!
        bool preferPolygon = false;
        if (polyKind != Kind::None) {
            if (k <= 4) {
                preferPolygon = (polyErr < 0.16 && polyErr < ellipseErr * 1.45);
            } else if (k == 5) {
                preferPolygon = (hasPolygonalCorners && polyErr < 0.13) ||
                                (polyErr < 0.105 && polyErr < ellipseErr * 1.25);
            } else if (k == 6) {
                preferPolygon = (hasPolygonalCorners && polyErr < 0.12) ||
                                (polyErr < 0.095 && polyErr < ellipseErr * 1.15);
            }
        }

        if (preferPolygon) {
            res.kind = polyKind;
            res.label = polyLabel;
            res.points = buildCrispPolygonStroke(polyVerts, avgPressure);
            if (polyKind == Kind::Rectangle || polyKind == Kind::Square) {
                res.centerMm = centroid;
                res.halfW = rectHalfW;
                res.halfH = rectHalfH;
                res.angleRad = rectAngle;
            }
            return res;
        }

        if (ellipseErr < 0.17) {
            const qreal axisRatio = semiB / std::max(1e-6, semiA);
            res.centerMm = centroid;
            if (axisRatio >= 0.84) {
                const qreal r = 0.5 * (semiA + semiB);
                res.kind = Kind::Circle;
                res.label = "Circle";
                res.halfW = r;
                res.halfH = r;
                res.angleRad = 0.0;
                res.points = buildEllipseStroke(centroid, r, r, 0.0, avgPressure);
            } else {
                const qreal cleanAngle = snapAngleToAxis(ellipseAngle, 6.0);
                res.kind = Kind::Ellipse;
                res.label = "Ellipse";
                res.halfW = semiA;
                res.halfH = semiB;
                res.angleRad = cleanAngle;
                res.points = buildEllipseStroke(centroid, semiA, semiB, cleanAngle, avgPressure);
            }
            return res;
        }
    }

    // 2. Fallback for open strokes: snap to a crisp 2-point straight line!
    if (gap >= 4.0) {
        res.kind = Kind::Line;
        res.label = "Line";
        res.points = {
            StrokePoint{pts.front(), avgPressure},
            StrokePoint{pts.back(), avgPressure}
        };
    }
    return res;
}

} // namespace ShapeRecognizer
