#include "canvas/CanvasRenderer.h"

#include <QLineF>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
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
    int widthLogical = 0;
    qreal padLogical = 0.0;
    qreal centerYLogical = 0.0;
};

const DotRowCache& getDotRowStrip(int neededWidthLogical, qreal stepPx,
                                  qreal radiusPx, qreal dpr) {
    static DotRowCache cache;
    const bool valid =
        !cache.strip.isNull() &&
        cache.widthLogical >= neededWidthLogical &&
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
    p.setBrush(QColor("#B8C4D4"));
    const qreal cy = hLogical * 0.5;
    for (qreal x = 0.0; x <= allocWidth + stepPx; x += stepPx) {
        p.drawEllipse(QPointF(pad + x, cy), radiusPx, radiusPx);
    }

    cache.stepPx = stepPx;
    cache.radiusPx = radiusPx;
    cache.dpr = dpr;
    cache.widthLogical = allocWidth;
    cache.padLogical = pad;
    cache.centerYLogical = cy;
    return cache;
}
} // namespace

namespace CanvasRenderer {

void applyClipForPaperMode(QPainter& painter, PaperMode mode,
                           const QPointF& origin, qreal ppm,
                           qreal pageWidthMm, qreal pageHeightMm) {
    if (mode == PaperMode::A4 || mode == PaperMode::Custom) {
        painter.setClipRect(QRectF(origin.x(), origin.y(),
                                   pageWidthMm * ppm, pageHeightMm * ppm));
    } else if (mode == PaperMode::HalfInfinite) {
        // Allow writing across the entire open top margin too (3 lines above y = 0).
        painter.setClipRect(QRectF(-1e6, origin.y() - 24.0 * ppm, 2e6, 2e6));
    }
}

void drawPattern(QPainter& painter, PaperMode mode, PaperPattern pattern,
                 const QPointF& origin, qreal ppm,
                 const QRectF& regionMm, qreal pageWidthMm, qreal pageHeightMm,
                 bool drawMarginLine) {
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

        static QVector<QLineF> lines;
        lines.clear();
        lines.reserve(static_cast<int>(std::max(0.0, (maxY - minY) / stepMm)) + 2);
        for (qreal yMm = minY; yMm <= maxY; yMm += stepMm) {
            const qreal yPx = origin.y() + yMm * ppm;
            lines.append(QLineF(leftPx, yPx, rightPx, yPx));
        }

        const bool prevAA = painter.testRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(QColor("#CFE0F5"), std::max(0.8, 0.25 * ppm)));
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
        static QVector<QLineF> lines;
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
        painter.setPen(QPen(QColor("#DCE5F0"), std::max(0.7, 0.2 * ppm)));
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

        const qreal firstXPx = origin.x() + startX * ppm;
        const qreal spanPx = std::max(0.0, rightPx - firstXPx);
        const int neededW = static_cast<int>(std::ceil(spanPx)) + 2;
        const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;

        const DotRowCache& row = getDotRowStrip(neededW, stepPx, radiusPx, dpr);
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
                         const QPointF& homeWorldPt) {
    const QRectF visWorld((QPointF(0.0, 0.0) - origin) / ppm,
                          (QPointF(widgetRect.width(), widgetRect.height()) - origin) / ppm);

    if (mode == PaperMode::Infinite) {
        painter.fillRect(widgetRect, Qt::white);
        drawPattern(painter, mode, pattern, origin, ppm, visWorld, pageWidthMm, pageHeightMm, false);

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
        // Seamless full-white paper with NO grey top bar!
        // Pattern extends cleanly into the extra 3 lines/grid rows above y = 0.
        painter.fillRect(widgetRect, Qt::white);
        drawPattern(painter, mode, pattern, origin, ppm, visWorld,
                    pageWidthMm, pageHeightMm, false);

        // Subtle faint center tick right at y = 0 so you always feel the top start point.
        const qreal topPx = origin.y();
        if (topPx >= -8.0 && topPx <= widgetRect.height() + 8.0) {
            const qreal centerX = origin.x() + homeWorldPt.x() * ppm;
            painter.setPen(QPen(QColor("#CBD5E1"), 1.2));
            painter.drawLine(QPointF(centerX - 10.0, topPx), QPointF(centerX + 10.0, topPx));
        }
        return;
    }

    // Finite page mode (A4 or Custom).
    painter.fillRect(widgetRect, QColor("#E8EAED"));

    const QRectF paper(origin.x(), origin.y(), pageWidthMm * ppm, pageHeightMm * ppm);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 28));
    painter.drawRoundedRect(paper.translated(0.0, 4.0 * zoom), 4.0, 4.0);

    painter.setPen(QPen(QColor("#D0D5DD"), 1.0));
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(paper, 2.0, 2.0);

    const QRectF visPaperPx = paper.intersected(QRectF(widgetRect));
    if (visPaperPx.isEmpty()) {
        return;
    }

    const QRectF visPaperMm((visPaperPx.topLeft() - origin) / ppm,
                            (visPaperPx.bottomRight() - origin) / ppm);
    const QRectF clippedMm = visPaperMm.intersected(
        QRectF(0.3, 0.3, pageWidthMm - 0.6, pageHeightMm - 0.6));

    painter.save();
    painter.setClipRect(paper);
    drawPattern(painter, mode, pattern, origin, ppm, clippedMm, pageWidthMm, pageHeightMm, true);
    painter.restore();
}

void drawStroke(QPainter& painter, const Stroke& stroke,
                const QPointF& origin, qreal ppm) {
    const auto& pts = stroke.points;
    if (pts.empty()) {
        return;
    }

    auto pressureWidthPx = [&](qreal pressure) -> qreal {
        return std::max(0.6, stroke.baseWidth * ppm * (0.35 + 1.15 * pressure));
    };

    QPointF prevScreen = origin + pts[0].pos * ppm;

    if (pts.size() == 1) {
        const qreal r = pressureWidthPx(pts[0].pressure) / 2.0;
        painter.setPen(Qt::NoPen);
        painter.setBrush(stroke.color);
        painter.drawEllipse(prevScreen, r, r);
        return;
    }

    painter.setBrush(Qt::NoBrush);
    QPen pen(stroke.color, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    qreal currentWidth = -1.0;

    QPolygonF run;
    run.reserve(static_cast<int>(pts.size()));
    run.append(prevScreen);

    for (size_t i = 1; i < pts.size(); ++i) {
        const QPointF currScreen = origin + pts[i].pos * ppm;
        const qreal segWidth = pressureWidthPx(0.5 * (pts[i - 1].pressure + pts[i].pressure));

        if (currentWidth < 0.0) {
            currentWidth = segWidth;
            pen.setWidthF(currentWidth);
            painter.setPen(pen);
            run.append(currScreen);
        } else if (std::abs(segWidth - currentWidth) <= 0.15) {
            run.append(currScreen);
        } else {
            painter.drawPolyline(run);
            run.clear();
            run.append(prevScreen);
            run.append(currScreen);
            currentWidth = segWidth;
            pen.setWidthF(currentWidth);
            painter.setPen(pen);
        }
        prevScreen = currScreen;
    }
    if (run.size() >= 2) {
        painter.drawPolyline(run);
    }
}

} // namespace CanvasRenderer
