#pragma once

#include "core/Types.h"

#include <QString>

#include <vector>

namespace ShapeRecognizer {

enum class Kind {
    None,
    Line,
    Circle,
    Ellipse,
    Triangle,
    Square,
    Rectangle,
    Diamond,
    Pentagon,
    Hexagon
};

struct Result {
    Kind kind = Kind::None;
    QString label;
    std::vector<StrokePoint> points;

    // Populated for Rectangle / Square so Canvas can interactively rescale & rotate them.
    QPointF centerMm;
    qreal halfW = 0.0;
    qreal halfH = 0.0;
    qreal angleRad = 0.0;
};

// Rebuilds crisp 4-corner stroke points for an oriented rectangle (center, halfW, halfH, angleRad).
std::vector<StrokePoint> buildRectStrokePoints(const QPointF& centerMm,
                                               qreal halfW, qreal halfH,
                                               qreal angleRad, qreal pressure);

// Returns the 4 world-space corner points [topLeft, topRight, bottomRight, bottomLeft]
// of an oriented rectangle.
std::vector<QPointF> rectCornersMm(const QPointF& centerMm,
                                   qreal halfW, qreal halfH, qreal angleRad);

// Rebuilds smooth 72-segment stroke points for an oriented circle or ellipse.
std::vector<StrokePoint> buildEllipseStrokePoints(const QPointF& centerMm,
                                                  qreal halfW, qreal halfH,
                                                  qreal angleRad, qreal pressure);

// Returns the 4 cardinal axis handles [top, right, bottom, left] of an oriented ellipse.
std::vector<QPointF> ellipseAxisHandlesMm(const QPointF& centerMm,
                                          qreal halfW, qreal halfH, qreal angleRad);

// Analyzes a hand-drawn stroke (in world mm) and snaps it to a clean geometric figure:
//   - Open straight strokes -> Kind::Line (2 endpoints)
//   - Closed shapes -> Circle vs Ellipse, Triangle, Square, Rectangle, Diamond, Pentagon, Hexagon
Result recognize(const std::vector<StrokePoint>& rawPoints, qreal avgPressure);

} // namespace ShapeRecognizer
