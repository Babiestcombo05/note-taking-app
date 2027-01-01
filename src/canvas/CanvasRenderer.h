#pragma once

#include "core/Types.h"

#include <QPointF>
#include <QRectF>

class QPainter;

namespace CanvasRenderer {

// Applies the paper boundary clip for the given mode (respecting finite multi-page sheets & infinite locks).
void applyClipForPaperMode(QPainter& painter, PaperMode mode,
                           const QPointF& origin, qreal ppm,
                           qreal pageWidthMm, qreal pageHeightMm,
                           const InfiniteLock& infiniteLock = InfiniteLock{},
                           int pageCount = 1);

// Draws lined / grid / dotted / blank patterns (batched for high FPS).
void drawPattern(QPainter& painter, PaperMode mode, PaperPattern pattern,
                 const QPointF& origin, qreal ppm,
                 const QRectF& regionMm, qreal pageWidthMm, qreal pageHeightMm,
                 bool drawMarginLine, const QColor& patternColor);

// Draws desk, shadow, paper surface (multi-page for A4/Custom), pattern, and origin markers live.
void drawPaperBackground(QPainter& painter, const QRect& widgetRect,
                         PaperMode mode, PaperPattern pattern,
                         const QPointF& origin, qreal ppm, qreal zoom,
                         qreal pageWidthMm, qreal pageHeightMm,
                         const QPointF& homeWorldPt,
                         const QColor& bgColor, const QColor& patternColor,
                         int pageCount = 1,
                         const std::vector<PageStyleOverride>& pageStyles = {});

// Draws a single pressure-sensitive stroke using precomputed origin + ppm.
// Reuses a single QPen and batches similar-width segments with drawPolyline().
void drawStroke(QPainter& painter, const Stroke& stroke,
                const QPointF& origin, qreal ppm);

} // namespace CanvasRenderer
