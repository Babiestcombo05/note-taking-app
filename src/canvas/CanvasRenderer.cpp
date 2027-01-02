#include "canvas/CanvasRenderer.h"

#include <QCoreApplication>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QRegion>
#include <QThread>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace {
// Cached 1-row crisp antialiased HiDPI dot strip so Dotted paper blits ~50 strips
// per frame instead of rasterizing 5,000+ antialiased circles on CPU every frame!
struct DotRowCache {
    QPixmap strip;
    qreal stepPx = 0.0;
    qreal radiusPx = 0.0;
    qreal dpr = 0.0;
    QColor color;
    int widthLogical = 0;
    qreal padLogical = 0.0;
    qreal centerYLogical = 0.0;
};

const DotRowCache& getDotRowStrip(int neededWidthLogical, qreal stepPx,
                                  qreal radiusPx, qreal dpr, const QColor& dotColor) {
    static DotRowCache cache;
    const bool valid =
        !cache.strip.isNull() &&
        cache.widthLogical >= neededWidthLogical &&
        cache.color == dotColor &&
        std::abs(cache.stepPx - stepPx) < 1e-4 &&
        std::abs(cache.radiusPx - radiusPx) < 1e-4 &&
        std::abs(cache.dpr - dpr) < 1e-4;
    if (valid) {
        return cache;
    }

    const int allocWidth = std::max(neededWidthLogical, static_cast<int>(std::ceil(neededWidthLogical * 1.15)));
    const qreal pad = std::ceil(radiusPx + 2.0);
    const qreal hLogical = std::ceil(2.0 * pad);
    const int wPhys = std::max(1, static_cast<int>(std::ceil((allocWidth + 2.0 * pad) * dpr)));
    const int hPhys = std::max(1, static_cast<int>(std::ceil(hLogical * dpr)));

    cache.strip = QPixmap(wPhys, hPhys);
    cache.strip.setDevicePixelRatio(dpr);
    cache.strip.fill(Qt::transparent);

    QPainter p(&cache.strip);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(dotColor);
    const qreal cy = hLogical * 0.5;
    for (qreal x = 0.0; x <= allocWidth + stepPx; x += stepPx) {
        p.drawEllipse(QPointF(pad + x, cy), radiusPx, radiusPx);
    }

    cache.stepPx = stepPx;
    cache.radiusPx = radiusPx;
    cache.dpr = dpr;
    cache.color = dotColor;
    cache.widthLogical = allocWidth;
    cache.padLogical = pad;
    cache.centerYLogical = cy;
    return cache;
}
} // namespace

namespace CanvasRenderer {

void applyClipForPaperMode(QPainter& painter, PaperMode mode,
                           const QPointF& origin, qreal ppm,
                           qreal pageWidthMm, qreal pageHeightMm,
                           const InfiniteLock& infiniteLock,
                           int pageCount) {
    if (mode == PaperMode::A4 || mode == PaperMode::Custom) {
        const int count = std::max(1, pageCount);
        if (count == 1) {
            painter.setClipRect(QRectF(origin.x(), origin.y(),
                                       pageWidthMm * ppm, pageHeightMm * ppm));
        } else {
            const qreal stridePx = (pageHeightMm + kPageGapMm) * ppm;
            const qreal wPx = pageWidthMm * ppm;
            const qreal hPx = pageHeightMm * ppm;

            // Clip ONLY to pages overlapping the painter device bounds, and use fast QRectF /
            // QRegion clipping instead of slow multi-rect QPainterPath scanline clipping!
            const QPaintDevice* dev = painter.device();
            const qreal devH = dev ? (dev->height() / std::max<qreal>(1.0, dev->devicePixelRatioF())) : 1e6;
            const int firstVis = std::clamp(
                static_cast<int>(std::floor((-origin.y() - hPx) / std::max(1.0, stridePx))), 0, count - 1);
            const int lastVis = std::clamp(
                static_cast<int>(std::ceil((devH - origin.y()) / std::max(1.0, stridePx))), 0, count - 1);

            if (firstVis == lastVis) {
                painter.setClipRect(QRectF(origin.x(), origin.y() + firstVis * stridePx, wPx, hPx));
            } else {
                QRegion clipRegion;
                for (int i = firstVis; i <= lastVis; ++i) {
                    clipRegion += QRect(
                        static_cast<int>(std::floor(origin.x())),
                        static_cast<int>(std::floor(origin.y() + i * stridePx)),
                        static_cast<int>(std::ceil(wPx)) + 1,
                        static_cast<int>(std::ceil(hPx)) + 1);
                }
                painter.setClipRegion(clipRegion);
            }
        }
    } else if (mode == PaperMode::HalfInfinite || mode == PaperMode::Infinite) {
        const qreal kHeadroomMm = kInfiniteBlockHeadroomMm;
        const bool lockTop = (mode == PaperMode::HalfInfinite) || infiniteLock.blockTop;
        const bool lockBottom = (mode == PaperMode::Infinite) && infiniteLock.blockBottom;
        const bool lockLeft = (mode == PaperMode::Infinite) && infiniteLock.blockLeft;
        const bool lockRight = (mode == PaperMode::Infinite) && infiniteLock.blockRight;

        if (lockTop || lockBottom || lockLeft || lockRight) {
            const qreal left = lockLeft ? (origin.x() - kHeadroomMm * ppm) : -1e6;
            const qreal right = lockRight ? (origin.x() + (pageWidthMm + kHeadroomMm) * ppm) : 1e6;
            const qreal top = lockTop ? (origin.y() - kHeadroomMm * ppm) : -1e6;
            const qreal bottom = lockBottom ? (origin.y() + (pageHeightMm + kHeadroomMm) * ppm) : 1e6;
            painter.setClipRect(QRectF(QPointF(left, top), QPointF(right, bottom)));
        }
    }
}

void drawPattern(QPainter& painter, PaperMode mode, PaperPattern pattern,
                 const QPointF& origin, qreal ppm,
                 const QRectF& regionMm, qreal pageWidthMm, qreal pageHeightMm,
                 bool drawMarginLine, const QColor& patternColor) {
    (void)mode;
    if (pattern == PaperPattern::Blank || regionMm.isEmpty()) {
        return;
    }

    const qreal leftPx = origin.x() + regionMm.left() * ppm;
    const qreal rightPx = origin.x() + regionMm.right() * ppm;
    const qreal topPx = origin.y() + regionMm.top() * ppm;
    const qreal bottomPx = origin.y() + regionMm.bottom() * ppm;

    switch (pattern) {
    case PaperPattern::Lined: {
        constexpr qreal stepMm = 8.0;
        const qreal startY = std::floor(regionMm.top() / stepMm) * stepMm;
        const qreal minY = drawMarginLine ? std::max(24.0, startY) : startY;
        const qreal maxY = drawMarginLine ? std::min(pageHeightMm - 10.0, regionMm.bottom())
                                          : regionMm.bottom();

        thread_local QVector<QLineF> lines;
        lines.clear();
        lines.reserve(static_cast<int>(std::max(0.0, (maxY - minY) / stepMm)) + 2);
        for (qreal yMm = minY; yMm <= maxY; yMm += stepMm) {
            const qreal yPx = origin.y() + yMm * ppm;
            lines.append(QLineF(leftPx, yPx, rightPx, yPx));
        }

        const bool prevAA = painter.testRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(patternColor, std::max(0.8, 0.25 * ppm)));
        painter.drawLines(lines);

        if (drawMarginLine && pageWidthMm > 40.0) {
            const qreal marginX = origin.x() + 25.0 * ppm;
            if (marginX >= leftPx - 2.0 && marginX <= rightPx + 2.0) {
                painter.setPen(QPen(QColor("#EFA7A7"), std::max(1.0, 0.3 * ppm)));
                painter.drawLine(QPointF(marginX, topPx), QPointF(marginX, bottomPx));
            }
        }
        painter.setRenderHint(QPainter::Antialiasing, prevAA);
        break;
    }

    case PaperPattern::Grid: {
        constexpr qreal stepMm = 5.0;
        const qreal effectiveStep = (stepMm * ppm < 6.0) ? (stepMm * 2.0) : stepMm;
        const qreal adjStartX = std::floor(regionMm.left() / effectiveStep) * effectiveStep;
        const qreal adjStartY = std::floor(regionMm.top() / effectiveStep) * effectiveStep;

        const int estX = static_cast<int>(std::max(0.0, (regionMm.right() - adjStartX) / effectiveStep)) + 2;
        const int estY = static_cast<int>(std::max(0.0, (regionMm.bottom() - adjStartY) / effectiveStep)) + 2;
        thread_local QVector<QLineF> lines;
        lines.clear();
        lines.reserve(estX + estY);

        for (qreal xMm = adjStartX; xMm <= regionMm.right(); xMm += effectiveStep) {
            const qreal xPx = origin.x() + xMm * ppm;
            lines.append(QLineF(xPx, topPx, xPx, bottomPx));
        }
        for (qreal yMm = adjStartY; yMm <= regionMm.bottom(); yMm += effectiveStep) {
            const qreal yPx = origin.y() + yMm * ppm;
            lines.append(QLineF(leftPx, yPx, rightPx, yPx));
        }

        const bool prevAA = painter.testRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(patternColor, std::max(0.7, 0.2 * ppm)));
        painter.drawLines(lines);
        painter.setRenderHint(QPainter::Antialiasing, prevAA);
        break;
    }

    case PaperPattern::Dotted: {
        constexpr qreal stepMm = 5.0;
        const qreal effectiveStep = (stepMm * ppm < 8.0) ? (stepMm * 2.0) : stepMm;
        const qreal stepPx = effectiveStep * ppm;
        const qreal startX = std::floor(regionMm.left() / effectiveStep) * effectiveStep;
        const qreal startY = std::floor(regionMm.top() / effectiveStep) * effectiveStep;
        const qreal radiusPx = std::clamp(0.32 * ppm, 1.0, 2.8);

        const bool onGuiThread =
            QCoreApplication::instance() &&
            (QThread::currentThread() == QCoreApplication::instance()->thread());

        if (!onGuiThread) {
            // Thread-safe fallback for background thumbnail / async save rendering (no QPixmap!).
            const bool prevAA = painter.testRenderHint(QPainter::Antialiasing);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(Qt::NoPen);
            painter.setBrush(patternColor);
            for (qreal yMm = startY; yMm <= regionMm.bottom(); yMm += effectiveStep) {
                const qreal yPx = origin.y() + yMm * ppm;
                for (qreal xMm = startX; xMm <= regionMm.right(); xMm += effectiveStep) {
                    painter.drawEllipse(QPointF(origin.x() + xMm * ppm, yPx), radiusPx, radiusPx);
                }
            }
            painter.setRenderHint(QPainter::Antialiasing, prevAA);
            break;
        }

        const qreal firstXPx = origin.x() + startX * ppm;
        const qreal spanPx = std::max(0.0, rightPx - firstXPx);
        const int neededW = static_cast<int>(std::ceil(spanPx)) + 2;
        const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;

        const DotRowCache& row = getDotRowStrip(neededW, stepPx, radiusPx, dpr, patternColor);
        const qreal drawWLogical = std::min<qreal>(spanPx + 2.0 * row.padLogical,
                                                   row.strip.width() / dpr);
        const QRectF srcRect(0.0, 0.0, drawWLogical * dpr, row.strip.height());

        const bool prevAA = painter.testRenderHint(QPainter::Antialiasing);
        const bool prevSmooth = painter.testRenderHint(QPainter::SmoothPixmapTransform);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);

        const qreal drawX = firstXPx - row.padLogical;
        for (qreal yMm = startY; yMm <= regionMm.bottom(); yMm += effectiveStep) {
            const qreal drawY = origin.y() + yMm * ppm - row.centerYLogical;
            painter.drawPixmap(QPointF(drawX, drawY), row.strip, srcRect);
        }

        painter.setRenderHint(QPainter::Antialiasing, prevAA);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, prevSmooth);
        break;
    }

    case PaperPattern::Blank:
        break;
    }
}

void drawPaperBackground(QPainter& painter, const QRect& widgetRect,
                         PaperMode mode, PaperPattern pattern,
                         const QPointF& origin, qreal ppm, qreal zoom,
                         qreal pageWidthMm, qreal pageHeightMm,
                         const QPointF& homeWorldPt,
                         const QColor& bgColor, const QColor& patternColor,
                         int pageCount,
                         const std::vector<PageStyleOverride>& pageStyles) {
    const QRectF visWorld(
        (QPointF(widgetRect.left(), widgetRect.top()) - origin) / ppm,
        (QPointF(widgetRect.right() + 1, widgetRect.bottom() + 1) - origin) / ppm);

    const qreal patPadMm = 4.0 / std::max(1.0, ppm);
    const QRectF patWorld = visWorld.adjusted(-patPadMm, -patPadMm, patPadMm, patPadMm);

    if (mode == PaperMode::Infinite) {
        painter.fillRect(widgetRect, bgColor);
        drawPattern(painter, mode, pattern, origin, ppm, patWorld,
                    pageWidthMm, pageHeightMm, false, patternColor);

        // Subtle center anchor crosshair.
        const QPointF homePx = origin + homeWorldPt * ppm;
        if (widgetRect.adjusted(-20, -20, 20, 20).contains(homePx.toPoint())) {
            painter.setPen(QPen(QColor("#94A3B8"), 1.2));
            painter.drawLine(homePx + QPointF(-10, 0), homePx + QPointF(10, 0));
            painter.drawLine(homePx + QPointF(0, -10), homePx + QPointF(0, 10));
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#64748B"));
            painter.drawEllipse(homePx, 2.5, 2.5);
        }
        return;
    }

    if (mode == PaperMode::HalfInfinite) {
        // Seamless full-paper surface with NO grey top bar!
        painter.fillRect(widgetRect, bgColor);
        drawPattern(painter, mode, pattern, origin, ppm, patWorld,
                    pageWidthMm, pageHeightMm, false, patternColor);

        // Subtle faint center tick right at y = 0 so you always feel the top start point.
        const qreal topPx = origin.y();
        if (topPx >= widgetRect.top() - 8.0 && topPx <= widgetRect.bottom() + 8.0) {
            const qreal centerX = origin.x() + homeWorldPt.x() * ppm;
            painter.setPen(QPen(patternColor.darker(115), 1.2));
            painter.drawLine(QPointF(centerX - 10.0, topPx), QPointF(centerX + 10.0, topPx));
        }
        return;
    }

    // Finite multi-page mode (A4 or Custom): render only visible pages in O(visible)!
    painter.fillRect(widgetRect, QColor("#E8EAED"));

    const int count = std::max(1, pageCount);
    const qreal strideMm = pageHeightMm + kPageGapMm;
    const int firstVis = std::clamp(
        static_cast<int>(std::floor((visWorld.top() - kPageGapMm) / strideMm)), 0, count - 1);
    const int lastVis = std::clamp(
        static_cast<int>(std::floor((visWorld.bottom() + kPageGapMm) / strideMm)), 0, count - 1);

    for (int i = firstVis; i <= lastVis; ++i) {
        const qreal pageTopMm = i * strideMm;
        const QPointF pageOrigin(origin.x(), origin.y() + pageTopMm * ppm);
        const QRectF paper(pageOrigin.x(), pageOrigin.y(), pageWidthMm * ppm, pageHeightMm * ppm);

        const QRectF visPaperPx = paper.intersected(QRectF(widgetRect));
        if (visPaperPx.isEmpty()) {
            continue;
        }

        // Resolve per-page layout override (falls back cleanly to document defaults).
        QColor pageBg = bgColor;
        PaperPattern pagePat = pattern;
        QColor pagePatCol = patternColor;
        if (static_cast<size_t>(i) < pageStyles.size()) {
            const PageStyleOverride& ov = pageStyles[static_cast<size_t>(i)];
            if (ov.hasBgColor && ov.bgColor.isValid()) pageBg = ov.bgColor;
            if (ov.hasPattern) pagePat = ov.pattern;
            if (ov.hasPatternColor && ov.patternColor.isValid()) pagePatCol = ov.patternColor;
        }

        // Soft page shadow + crisp paper sheet
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 28));
        painter.drawRoundedRect(paper.translated(0.0, 4.0 * zoom), 4.0, 4.0);

        painter.setPen(QPen(QColor("#CBD5E1"), 1.0));
        painter.setBrush(pageBg);
        painter.drawRoundedRect(paper, 2.0, 2.0);

        const QRectF visLocalMm((visPaperPx.topLeft() - pageOrigin) / ppm,
                                (visPaperPx.bottomRight() - pageOrigin) / ppm);
        const QRectF clippedLocalMm = visLocalMm.intersected(
            QRectF(0.3, 0.3, pageWidthMm - 0.6, pageHeightMm - 0.6));

        painter.save();
        painter.setClipRect(paper);
        drawPattern(painter, mode, pagePat, pageOrigin, ppm, clippedLocalMm,
                    pageWidthMm, pageHeightMm, true, pagePatCol);
        painter.restore();

        // Subtle page number label in bottom-right corner when multi-page (or A4/Custom).
        if (count > 1 && paper.width() > 90.0) {
            painter.save();
            QFont f = painter.font();
            f.setPointSizeF(8.5);
            f.setWeight(QFont::DemiBold);
            painter.setFont(f);
            const QString lbl = QString("%1 / %2").arg(i + 1).arg(count);
            const QRectF badgeRect(paper.right() - 54.0, paper.bottom() - 24.0, 46.0, 18.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(15, 23, 42, 24));
            painter.drawRoundedRect(badgeRect, 9.0, 9.0);
            painter.setPen(QColor("#64748B"));
            painter.drawText(badgeRect, Qt::AlignCenter, lbl);
            painter.restore();
        }
    }
}

void drawStroke(QPainter& painter, const Stroke& stroke,
                const QPointF& origin, qreal ppm) {
    const auto& pts = stroke.points;
    if (pts.empty()) {
        return;
    }

    const qreal sens = std::clamp(stroke.pressureSensitivity, 0.0, 1.0);
    const size_t n = pts.size();

    // Screen-space LOD early-out for microscopic strokes when zoomed far out.
    if (n > 1 && !stroke.boundsMm.isNull()) {
        const qreal maxSpanPx = std::max(stroke.boundsMm.width(), stroke.boundsMm.height()) * ppm;
        if (maxSpanPx < 0.35 && stroke.baseWidth * ppm < 0.45) {
            return;
        }
    }

    // Compute per-point width (px) based on PenType + Pressure Sensitivity.
    auto widthForPoint = [&](size_t idx, qreal pressure) -> qreal {
        const qreal basePx = stroke.baseWidth * ppm;
        switch (stroke.penType) {
        case PenType::Highlighter:
            return std::max(2.0, basePx);
        case PenType::Ballpoint: {
            // Crisp, nearly uniform ballpoint ink with subtle pressure response.
            const qreal mult = 1.0 + (pressure - 0.5) * 0.45 * sens;
            return std::max(0.55, basePx * std::clamp(mult, 0.72, 1.28));
        }
        case PenType::Fountain: {
            // Expressive calligraphic thick/thin contrast + graceful entry/exit taper.
            const qreal curvedP = std::pow(std::clamp(pressure, 0.0, 1.0), 1.15);
            const qreal effSens = std::max(0.30, sens);
            qreal mult = 1.0 + (curvedP - 0.45) * 2.1 * effSens;
            if (n >= 4) {
                const size_t edgeDist = std::min(idx, n - 1 - idx);
                if (edgeDist == 0) mult *= 0.58;
                else if (edgeDist == 1) mult *= 0.80;
            }
            return std::max(0.45, basePx * std::clamp(mult, 0.16, 2.25));
        }
        case PenType::Stylus:
        default: {
            const qreal mult = 1.0 + (pressure - 0.5) * 1.45 * sens;
            return std::max(0.55, basePx * std::clamp(mult, 0.25, 1.85));
        }
        }
    };

    const bool isHighlighter = (stroke.penType == PenType::Highlighter);
    QColor inkColor = stroke.color;
    if (isHighlighter) {
        inkColor.setAlpha(92);
    }

    const QPointF p0 = origin + pts[0].pos * ppm;
    if (n == 1) {
        const qreal r = widthForPoint(0, pts[0].pressure) * 0.5;
        painter.setPen(Qt::NoPen);
        painter.setBrush(inkColor);
        if (isHighlighter && stroke.markerShape == MarkerShape::Square) {
            painter.drawRect(QRectF(p0.x() - r, p0.y() - r, r * 2.0, r * 2.0));
        } else if (isHighlighter && stroke.markerShape == MarkerShape::Chisel) {
            painter.drawRect(QRectF(p0.x() - r, p0.y() - r * 0.55, r * 2.0, r * 1.1));
        } else {
            painter.drawEllipse(p0, r, r);
        }
        return;
    }

    // Fast single-path smooth quadratic curve for uniform-width pens, Marker,
    // and Dashed / Dotted pens (single path guarantees uniform dash/dot spacing!).
    const bool isStyledDash = (!isHighlighter && stroke.lineStyle != LineStyle::Solid);
    const bool uniformWidth =
        isHighlighter || isStyledDash || (sens < 0.02 && stroke.penType != PenType::Fountain);
    if (uniformWidth) {
        QPainterPath path(p0);
        if (n == 2) {
            path.lineTo(origin + pts[1].pos * ppm);
        } else {
            QPointF prev = p0;
            for (size_t i = 1; i < n - 1; ++i) {
                const QPointF curr = origin + pts[i].pos * ppm;
                const QPointF next = origin + pts[i + 1].pos * ppm;
                const QPointF mid = 0.5 * (curr + next);
                if (i == 1) {
                    path.lineTo(0.5 * (prev + curr));
                }
                path.quadTo(curr, mid);
                prev = curr;
            }
            path.lineTo(origin + pts[n - 1].pos * ppm);
        }
        Qt::PenCapStyle cap = Qt::RoundCap;
        Qt::PenJoinStyle join = Qt::RoundJoin;
        if (isHighlighter) {
            switch (stroke.markerShape) {
            case MarkerShape::Round:  cap = Qt::RoundCap;  join = Qt::RoundJoin;  break;
            case MarkerShape::Square: cap = Qt::SquareCap; join = Qt::MiterJoin;  break;
            case MarkerShape::Chisel:
            default:                  cap = Qt::FlatCap;   join = Qt::BevelJoin;  break;
            }
        }
        QPen pen(inkColor, widthForPoint(0, 0.5), Qt::SolidLine, cap, join);
        if (isStyledDash) {
            pen.setStyle(Qt::CustomDashLine);
            if (stroke.lineStyle == LineStyle::Dashed) {
                pen.setDashPattern({3.4, 2.5});
            } else {
                // Dotted: crisp circular dots with RoundCap.
                pen.setDashPattern({0.05, 2.5});
            }
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(pen);
        painter.drawPath(path);
        return;
    }

    // Smooth variable-width quadratic midpoint Bezier rendering with width-run batching.
    painter.setBrush(Qt::NoBrush);
    QPen pen(inkColor, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    qreal currentWidth = -1.0;

    QPointF prevPt = p0;
    QPointF prevMid = p0;
    QPainterPath runPath(p0);
    bool runHasSegments = false;

    auto flushRun = [&](qreal nextWidth, const QPointF& restartAt) {
        if (runHasSegments) {
            painter.drawPath(runPath);
        }
        runPath = QPainterPath(restartAt);
        runHasSegments = false;
        currentWidth = nextWidth;
        pen.setWidthF(currentWidth);
        painter.setPen(pen);
    };

    for (size_t i = 1; i < n; ++i) {
        const QPointF currPt = origin + pts[i].pos * ppm;
        const QPointF midPt = (i + 1 < n) ? (0.5 * (prevPt + currPt)) : currPt;
        const qreal segWidth = widthForPoint(i, 0.5 * (pts[i - 1].pressure + pts[i].pressure));

        if (currentWidth < 0.0) {
            currentWidth = segWidth;
            pen.setWidthF(currentWidth);
            painter.setPen(pen);
        } else if (std::abs(segWidth - currentWidth) > 0.14) {
            flushRun(segWidth, prevMid);
        }

        if (i == 1) {
            runPath.lineTo(midPt);
        } else {
            runPath.quadTo(prevPt, midPt);
        }
        runHasSegments = true;
        prevPt = currPt;
        prevMid = midPt;
    }
    if (runHasSegments) {
        painter.drawPath(runPath);
    }
}

} // namespace CanvasRenderer
