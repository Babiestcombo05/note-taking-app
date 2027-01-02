#include "canvas/Canvas.h"
#include "canvas/CanvasRenderer.h"
#include "core/PdfRenderUtil.h"
#include "core/ShapeRecognizer.h"
#include "core/StrokeMath.h"

#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPen>
#include <QPointingDevice>
#include <QRegion>
#include <QResizeEvent>
#include <QScreen>
#include <QTabletEvent>
#include <QTouchEvent>
#include <QUuid>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace {
constexpr qreal kMinZoom = 0.25;
constexpr qreal kMaxZoom = 8.0;
constexpr qint64 kPenPalmCooldownMs = 450;
constexpr qreal kMaxFingerDiameterPx = 38.0;
constexpr qreal kMaxCacheDimPx = 3200.0;
constexpr qreal kCacheOverscanFraction = 0.24;
constexpr size_t kMaxUndoSteps = 30;
constexpr size_t kMaxUndoHeavyBytes = 48ull * 1024ull * 1024ull; // 48 MB RAM cap for heavy undo snapshots
constexpr int kPdfOverviewMaxDimPx = 1050;
constexpr int kPdfEagerLoadPages = 6;
constexpr int kMaxResidentPdfBasePages = 16;

void stripTransientImageCaches(CanvasImage& ci) {
    ci.displayCache = QPixmap();
    ci.displayCachePx = QSize();
    ci.hiResTile = QImage();
    ci.hiResLocalRectMm = QRectF();
    ci.hiResPpmDpr = 0.0;
}

size_t estimateStrokeBytes(const Stroke& s) {
    return sizeof(Stroke) + s.points.capacity() * sizeof(StrokePoint);
}

size_t estimateStrokesBytes(const std::vector<Stroke>& strokes) {
    size_t total = strokes.capacity() * sizeof(Stroke);
    for (const Stroke& s : strokes) {
        total += s.points.capacity() * sizeof(StrokePoint);
    }
    return total;
}

size_t estimateImagesBytes(const std::vector<CanvasImage>& images) {
    size_t total = images.capacity() * sizeof(CanvasImage);
    for (const CanvasImage& ci : images) {
        if (!ci.image.isNull()) {
            total += static_cast<size_t>(ci.image.sizeInBytes());
        }
    }
    return total;
}
constexpr qint64 kTap2MaxDurationMs = 360;
constexpr qreal kTap2MaxMovePx = 32.0;
constexpr qint64 kTap3MaxDurationMs = 520;
constexpr qreal kTap3MaxMovePx = 56.0;
constexpr qint64 kTapDebounceMs = 180;

constexpr qreal kMinFlickSpeedPxPerSec = 90.0;
constexpr qreal kStopSpeedPxPerSec = 18.0;
constexpr qreal kInertiaFriction = 5.0;

const QEventPoint* findTouchPoint(const QList<QEventPoint>& pts, int id) {
    for (const auto& pt : pts) {
        if (pt.id() == id) {
            return &pt;
        }
    }
    return nullptr;
}

bool looksLikePalm(const QEventPoint& pt) {
    const QSizeF diam = pt.ellipseDiameters();
    return (diam.width() > kMaxFingerDiameterPx) || (diam.height() > kMaxFingerDiameterPx);
}
} // namespace

Canvas::Canvas(QWidget* parent)
    : QWidget(parent) {
    setMinimumSize(400, 300);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
    setTabletTracking(true);

    m_sharpTimer.setSingleShot(true);
    m_sharpTimer.setInterval(100);
    connect(&m_sharpTimer, &QTimer::timeout, this, [this]() {
        m_isNavigating = false;
        update();
    });

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(650);
    connect(&m_toastTimer, &QTimer::timeout, this, [this]() {
        m_toastText.clear();
        update();
    });

    m_holdSnapTimer.setSingleShot(true);
    connect(&m_holdSnapTimer, &QTimer::timeout, this, &Canvas::triggerHoldLineSnap);

    // Laser fade animation timer: runs ONLY while laser trails exist (0% idle CPU!).
    m_laserFadeTimer.setTimerType(Qt::PreciseTimer);
    m_laserFadeTimer.setInterval(16);
    connect(&m_laserFadeTimer, &QTimer::timeout, this, &Canvas::tickLaserFade);

    m_inertiaTimer.setTimerType(Qt::PreciseTimer);
    m_inertiaTimer.setInterval(16);
    connect(&m_inertiaTimer, &QTimer::timeout, this, [this]() {
        const qreal dtSec = std::clamp(m_inertiaClock.restart() / 1000.0, 0.001, 0.05);

        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF stepMm = -(m_panVelocityPxPerSec * dtSec) / ppm;
        m_panMm += stepMm;
        m_lastPanDeltaMm = stepMm;

        const qreal beforeY = m_panMm.y();
        clampPan();
        if (m_paperMode == PaperMode::HalfInfinite && m_panMm.y() != beforeY) {
            m_panVelocityPxPerSec.setY(0.0);
        }

        m_panVelocityPxPerSec *= std::exp(-kInertiaFriction * dtSec);
        if (std::hypot(m_panVelocityPxPerSec.x(), m_panVelocityPxPerSec.y()) < kStopSpeedPxPerSec) {
            stopInertia(true);
            return;
        }
        update();
    });
}

// --- Public slots ---

void Canvas::setToolMode(ToolMode mode) {
    if (m_toolMode == mode) {
        return;
    }
    if (m_isDraggingSelection) {
        endSelectionDrag();
    }
    if (m_isRotatingSelection) {
        endSelectionRotate();
    }
    if (m_scalingSelectionCorner >= 0) {
        endSelectionScale();
    }
    if (m_editingLineEndpoint >= 0) {
        endLineEndpointEdit();
    }
    if (m_editingRectCorner >= 0) {
        endRectCornerResize();
    }
    if (m_isRotatingRect) {
        endRectRotate();
    }
    if (m_isDraggingImage) endImageDrag();
    if (m_editingImageCorner >= 0) endImageResize();
    if (m_isRotatingImage) endImageRotate();
    m_toolMode = mode;
    m_showPasteBarAtAnchor = false;
    if (mode != ToolMode::Eraser && m_isErasing) {
        m_isErasing = false;
        m_lassoWorldPoints.clear();
    }
    if (mode != ToolMode::Lasso) {
        m_isSelectingLasso = false;
        m_lassoWorldPoints.clear();
        clearSelection();
    }
    update();
}

void Canvas::setEraserMode(EraserMode mode) {
    m_eraserMode = mode;
    if (m_isErasing) {
        m_isErasing = false;
        m_lassoWorldPoints.clear();
    }
    update();
}

void Canvas::setEraserRadiusMm(qreal radiusMm) {
    m_eraserRadiusMm = std::clamp(radiusMm, 0.8, 12.0);
    update();
}

void Canvas::setPenColor(const QColor& color) {
    if (color.isValid()) {
        m_penColor = color;
    }
}

void Canvas::setPenWidthMm(qreal widthMm) {
    m_penWidthMm = std::clamp(widthMm, 0.15, 6.0);
}

void Canvas::setPenType(PenType type) {
    m_penType = type;
}

void Canvas::setPressureSensitivity(qreal sensitivity) {
    m_pressureSensitivity = std::clamp(sensitivity, 0.0, 1.0);
}

void Canvas::setStabilization(qreal stabilization) {
    m_stabilization = std::clamp(stabilization, 0.0, 1.0);
}

void Canvas::setPenLineStyle(LineStyle style) {
    m_penLineStyle = style;
}

void Canvas::setPaperBgColor(const QColor& color, bool recordUndo) {
    if (!color.isValid() || color == m_paperBgColor) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    m_paperBgColor = color;
    update();
}

void Canvas::setPatternColor(const QColor& color, bool recordUndo) {
    if (!color.isValid() || color == m_patternColor) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    m_patternColor = color;
    update();
}

void Canvas::setPaperColors(const QColor& bgColor, const QColor& patternColor, bool recordUndo) {
    if ((!bgColor.isValid() || bgColor == m_paperBgColor) &&
        (!patternColor.isValid() || patternColor == m_patternColor)) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    if (bgColor.isValid()) {
        m_paperBgColor = bgColor;
    }
    if (patternColor.isValid()) {
        m_patternColor = patternColor;
    }
    update();
}

void Canvas::setMarkerColor(const QColor& color) {
    if (color.isValid()) {
        m_markerColor = color;
    }
}

void Canvas::setMarkerWidthMm(qreal widthMm) {
    m_markerWidthMm = std::clamp(widthMm, 1.2, 12.0);
}

void Canvas::setMarkerShape(MarkerShape shape) {
    m_markerShape = shape;
}

void Canvas::setMarkerMode(MarkerMode mode) {
    m_markerMode = mode;
}

void Canvas::setLaserColor(const QColor& color) {
    if (color.isValid()) {
        m_laserColor = color;
    }
}

void Canvas::setLaserHoldMs(int ms) {
    m_laserHoldMs = std::clamp(ms, 300, 2500);
}

QColor Canvas::selectionSampleColor() const {
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            return m_strokes[idx].color;
        }
    }
    return m_penColor;
}

qreal Canvas::selectionSampleWidthMm() const {
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            return m_strokes[idx].baseWidth;
        }
    }
    return m_penWidthMm;
}

std::vector<Stroke> Canvas::selectedStrokesCopy() const {
    std::vector<Stroke> out;
    out.reserve(m_selectedIndices.size());
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            out.push_back(m_strokes[idx]);
        }
    }
    return out;
}

void Canvas::insertSticker(const Sticker& sticker) {
    if (sticker.strokes.empty()) {
        return;
    }
    pushUndoSnapshot(m_strokes);

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QPointF centerMm = visibleWorldRect(origin, ppm).center();

    std::vector<size_t> newSelection;
    newSelection.reserve(sticker.strokes.size());
    for (const Stroke& src : sticker.strokes) {
        Stroke copy = src;
        for (StrokePoint& pt : copy.points) {
            pt.pos += centerMm;
        }
        copy.boundsMm.translate(centerMm);
        if (copy.shapeKind == StrokeShapeKind::Rectangle ||
            copy.shapeKind == StrokeShapeKind::Ellipse) {
            copy.shapeCenterMm += centerMm;
        }
        stampStrokeToCache(copy);
        newSelection.push_back(m_strokes.size());
        m_strokes.push_back(std::move(copy));
    }

    m_selectedImageIndex = -1;
    m_selectedIndices = std::move(newSelection);
    recomputeSelectionBounds();
    m_toolMode = ToolMode::Lasso;
    emit toolModeChanged(ToolMode::Lasso);
    showToast("Sticker added");
    update();
}

void Canvas::insertGeometricShape(GeometricShapeKind kind, int customSides) {
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QRectF visWorld = visibleWorldRect(origin, ppm);
    const QPointF centerMm = visWorld.center();

    // Scale comfortably to the current viewport so shapes look great at any zoom level.
    const qreal r = std::clamp(std::min(visWorld.width(), visWorld.height()) * 0.16, 10.0, 38.0);
    constexpr qreal kPi = 3.14159265358979323846;
    constexpr qreal kP = 0.55;

    auto makeBaseStroke = [&]() -> Stroke {
        Stroke s;
        s.color = m_penColor;
        s.baseWidth = std::max(0.35, m_penWidthMm);
        s.penType = (m_penType == PenType::Highlighter) ? PenType::Stylus : m_penType;
        s.pressureSensitivity = 0.0; // Crisp uniform geometric line weight
        s.lineStyle = m_penLineStyle;
        return s;
    };

    // Builds a closed or open polyline with razor-sharp corners under quadratic Bezier rendering.
    auto buildCrispPolyline = [&](const std::vector<QPointF>& verts, bool closed) -> std::vector<StrokePoint> {
        std::vector<StrokePoint> pts;
        if (verts.size() < 2) {
            return pts;
        }
        const size_t segCount = closed ? verts.size() : (verts.size() - 1);
        pts.reserve(segCount * 3 + 1);
        for (size_t i = 0; i < segCount; ++i) {
            const QPointF& a = verts[i];
            const QPointF& b = verts[(i + 1) % verts.size()];
            if (i == 0) {
                pts.push_back(StrokePoint{a, kP});
            }
            pts.push_back(StrokePoint{a + (b - a) * 0.02, kP});
            pts.push_back(StrokePoint{a + (b - a) * 0.98, kP});
            pts.push_back(StrokePoint{b, kP});
        }
        return pts;
    };

    auto buildPolygonPoints = [&](int sides, qreal radius, qreal startAngleRad) -> std::vector<StrokePoint> {
        std::vector<QPointF> verts;
        const int n = std::clamp(sides, 3, 24);
        verts.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            const qreal a = startAngleRad + (2.0 * kPi * i) / n;
            verts.push_back(QPointF(centerMm.x() + radius * std::cos(a),
                                    centerMm.y() + radius * std::sin(a)));
        }
        return buildCrispPolyline(verts, true);
    };

    std::vector<Stroke> created;
    QString label = "Shape";

    switch (kind) {
    case GeometricShapeKind::Square: {
        Stroke s = makeBaseStroke();
        const qreal h = r * 0.88;
        s.shapeKind = StrokeShapeKind::Rectangle;
        s.shapeCenterMm = centerMm;
        s.shapeHalfW = h;
        s.shapeHalfH = h;
        s.shapeAngleRad = 0.0;
        s.points = ShapeRecognizer::buildRectStrokePoints(centerMm, h, h, 0.0, kP);
        created.push_back(std::move(s));
        label = "Square";
        break;
    }
    case GeometricShapeKind::Rectangle: {
        Stroke s = makeBaseStroke();
        const qreal hw = r * 1.25;
        const qreal hh = r * 0.78;
        s.shapeKind = StrokeShapeKind::Rectangle;
        s.shapeCenterMm = centerMm;
        s.shapeHalfW = hw;
        s.shapeHalfH = hh;
        s.shapeAngleRad = 0.0;
        s.points = ShapeRecognizer::buildRectStrokePoints(centerMm, hw, hh, 0.0, kP);
        created.push_back(std::move(s));
        label = "Rectangle";
        break;
    }
    case GeometricShapeKind::Circle: {
        Stroke s = makeBaseStroke();
        s.shapeKind = StrokeShapeKind::Ellipse;
        s.shapeCenterMm = centerMm;
        s.shapeHalfW = r;
        s.shapeHalfH = r;
        s.shapeAngleRad = 0.0;
        s.points = ShapeRecognizer::buildEllipseStrokePoints(centerMm, r, r, 0.0, kP);
        created.push_back(std::move(s));
        label = "Circle";
        break;
    }
    case GeometricShapeKind::Ellipse: {
        Stroke s = makeBaseStroke();
        const qreal hw = r * 1.32;
        const qreal hh = r * 0.76;
        s.shapeKind = StrokeShapeKind::Ellipse;
        s.shapeCenterMm = centerMm;
        s.shapeHalfW = hw;
        s.shapeHalfH = hh;
        s.shapeAngleRad = 0.0;
        s.points = ShapeRecognizer::buildEllipseStrokePoints(centerMm, hw, hh, 0.0, kP);
        created.push_back(std::move(s));
        label = "Ellipse";
        break;
    }
    case GeometricShapeKind::Triangle: {
        Stroke s = makeBaseStroke();
        s.points = buildPolygonPoints(3, r * 1.06, -kPi * 0.5);
        created.push_back(std::move(s));
        label = "Triangle";
        break;
    }
    case GeometricShapeKind::RightTriangle: {
        Stroke s = makeBaseStroke();
        const qreal hw = r * 0.95;
        const qreal hh = r * 0.85;
        const QPointF bl(centerMm.x() - hw, centerMm.y() + hh);
        const QPointF br(centerMm.x() + hw, centerMm.y() + hh);
        const QPointF tl(centerMm.x() - hw, centerMm.y() - hh);
        s.points = buildCrispPolyline({bl, br, tl}, true);
        created.push_back(std::move(s));
        label = "Right Triangle";
        break;
    }
    case GeometricShapeKind::Diamond: {
        Stroke s = makeBaseStroke();
        const qreal hw = r * 0.82;
        const qreal hh = r * 1.12;
        const QPointF t(centerMm.x(), centerMm.y() - hh);
        const QPointF ri(centerMm.x() + hw, centerMm.y());
        const QPointF b(centerMm.x(), centerMm.y() + hh);
        const QPointF l(centerMm.x() - hw, centerMm.y());
        s.points = buildCrispPolyline({t, ri, b, l}, true);
        created.push_back(std::move(s));
        label = "Diamond";
        break;
    }
    case GeometricShapeKind::Pentagon: {
        Stroke s = makeBaseStroke();
        s.points = buildPolygonPoints(5, r, -kPi * 0.5);
        created.push_back(std::move(s));
        label = "Pentagon";
        break;
    }
    case GeometricShapeKind::Hexagon: {
        Stroke s = makeBaseStroke();
        s.points = buildPolygonPoints(6, r, 0.0);
        created.push_back(std::move(s));
        label = "Hexagon";
        break;
    }
    case GeometricShapeKind::Octagon: {
        Stroke s = makeBaseStroke();
        s.points = buildPolygonPoints(8, r, kPi / 8.0);
        created.push_back(std::move(s));
        label = "Octagon";
        break;
    }
    case GeometricShapeKind::Star: {
        Stroke s = makeBaseStroke();
        const qreal rOut = r * 1.06;
        const qreal rIn = rOut * 0.42;
        std::vector<QPointF> verts;
        verts.reserve(10);
        for (int i = 0; i < 10; ++i) {
            const qreal rad = (i % 2 == 0) ? rOut : rIn;
            const qreal a = -kPi * 0.5 + (kPi * i) / 5.0;
            verts.push_back(QPointF(centerMm.x() + rad * std::cos(a),
                                    centerMm.y() + rad * std::sin(a)));
        }
        s.points = buildCrispPolyline(verts, true);
        created.push_back(std::move(s));
        label = "Star";
        break;
    }
    case GeometricShapeKind::Line: {
        Stroke s = makeBaseStroke();
        s.shapeKind = StrokeShapeKind::Line;
        const qreal hw = r * 1.35;
        s.points = {{QPointF(centerMm.x() - hw, centerMm.y()), kP},
                    {QPointF(centerMm.x() + hw, centerMm.y()), kP}};
        created.push_back(std::move(s));
        label = "Straight Line";
        break;
    }
    case GeometricShapeKind::Arrow:
    case GeometricShapeKind::DoubleArrow: {
        const qreal hw = r * 1.35;
        const qreal head = r * 0.34;
        const QPointF p0(centerMm.x() - hw, centerMm.y());
        const QPointF p1(centerMm.x() + hw, centerMm.y());
        Stroke shaft = makeBaseStroke();
        shaft.points = {{p0, kP}, {p1, kP}};
        created.push_back(std::move(shaft));

        Stroke rHead = makeBaseStroke();
        rHead.points = buildCrispPolyline({
            QPointF(p1.x() - head, p1.y() - head * 0.62),
            p1,
            QPointF(p1.x() - head, p1.y() + head * 0.62)
        }, false);
        created.push_back(std::move(rHead));

        if (kind == GeometricShapeKind::DoubleArrow) {
            Stroke lHead = makeBaseStroke();
            lHead.points = buildCrispPolyline({
                QPointF(p0.x() + head, p0.y() - head * 0.62),
                p0,
                QPointF(p0.x() + head, p0.y() + head * 0.62)
            }, false);
            created.push_back(std::move(lHead));
            label = "Double Arrow";
        } else {
            label = "Arrow";
        }
        break;
    }
    case GeometricShapeKind::Axes2D: {
        const qreal arm = r * 1.25;
        const qreal head = r * 0.24;
        // X-axis + crisp arrowhead
        Stroke xAxis = makeBaseStroke();
        xAxis.points = {{QPointF(centerMm.x() - arm, centerMm.y()), kP},
                        {QPointF(centerMm.x() + arm, centerMm.y()), kP}};
        created.push_back(std::move(xAxis));
        Stroke xHead = makeBaseStroke();
        xHead.points = buildCrispPolyline({
            QPointF(centerMm.x() + arm - head, centerMm.y() - head * 0.58),
            QPointF(centerMm.x() + arm, centerMm.y()),
            QPointF(centerMm.x() + arm - head, centerMm.y() + head * 0.58)
        }, false);
        created.push_back(std::move(xHead));

        // Y-axis + crisp arrowhead
        Stroke yAxis = makeBaseStroke();
        yAxis.points = {{QPointF(centerMm.x(), centerMm.y() + arm), kP},
                        {QPointF(centerMm.x(), centerMm.y() - arm), kP}};
        created.push_back(std::move(yAxis));
        Stroke yHead = makeBaseStroke();
        yHead.points = buildCrispPolyline({
            QPointF(centerMm.x() - head * 0.58, centerMm.y() - arm + head),
            QPointF(centerMm.x(), centerMm.y() - arm),
            QPointF(centerMm.x() + head * 0.58, centerMm.y() - arm + head)
        }, false);
        created.push_back(std::move(yHead));
        label = "XY Axes";
        break;
    }
    case GeometricShapeKind::RegularNGon: {
        const int n = std::clamp(customSides, 3, 20);
        Stroke s = makeBaseStroke();
        s.points = buildPolygonPoints(n, r, -kPi * 0.5);
        created.push_back(std::move(s));
        label = QString("%1-gon").arg(n);
        break;
    }
    }

    if (created.empty()) {
        return;
    }

    pushUndoSnapshot(m_strokes);
    std::vector<size_t> newSelection;
    newSelection.reserve(created.size());
    QRectF touchedBounds;
    for (Stroke& s : created) {
        StrokeMath::recomputeBounds(s);
        touchedBounds = touchedBounds.isEmpty() ? s.boundsMm : touchedBounds.united(s.boundsMm);
        stampStrokeToCache(s);
        newSelection.push_back(m_strokes.size());
        m_strokes.push_back(std::move(s));
    }
    maybeAutoAppendPage(touchedBounds);

    m_selectedImageIndex = -1;
    m_lassoRegionMm = QRectF();
    m_selectedIndices = std::move(newSelection);
    recomputeSelectionBounds();
    m_toolMode = ToolMode::Lasso;
    emit toolModeChanged(ToolMode::Lasso);
    showToast(label + " inserted");
    update();
}

void Canvas::showToastMessage(const QString& text) {
    showToast(text);
}

NoteDocument Canvas::exportDocument(const QString& title) const {
    NoteDocument doc;
    doc.title = title;
    doc.paperMode = m_paperMode;
    doc.paperPattern = m_paperPattern;
    doc.pageWidthMm = m_pageWidthMm;
    doc.pageHeightMm = m_pageHeightMm;
    doc.pageCount = m_pageCount;
    doc.pageStyles = m_pageStyles;
    doc.infiniteLock = m_infiniteLock;
    doc.paperBgColor = m_paperBgColor;
    doc.patternColor = m_patternColor;
    doc.zoom = m_zoom;
    doc.panMm = m_panMm;
    doc.coverImage = m_noteCoverImage;
    doc.strokes = m_strokes;
    doc.images = m_images;
    doc.audioClips = m_audioClips;
    doc.audioPins = m_audioPins;
    for (CanvasImage& ci : doc.images) {
        stripTransientImageCaches(ci);
    }
    return doc;
}

void Canvas::loadDocument(const NoteDocument& doc) {
    stopInertia(false);
    m_sharpTimer.stop();
    m_holdSnapTimer.stop();
    m_laserFadeTimer.stop();
    m_isNavigating = false;
    m_isDrawing = false;
    m_isLaserDrawing = false;
    m_isErasing = false;
    m_isSelectingLasso = false;
    m_isDraggingSelection = false;
    m_isRotatingSelection = false;
    m_scalingSelectionCorner = -1;
    m_editingLineEndpoint = -1;
    m_editingRectCorner = -1;
    m_isRotatingRect = false;
    m_isDraggingImage = false;
    m_editingImageCorner = -1;
    m_isRotatingImage = false;
    m_laserStrokes.clear();
    m_draggingStrokes.clear();
    m_rotateOriginalStrokes.clear();
    m_scaleOriginalStrokes.clear();
    m_selectedIndices.clear();
    m_selectedImageIndex = -1;
    m_selectionBoundsMm = QRectF();
    m_lassoRegionMm = QRectF();
    m_showPasteBarAtAnchor = false;
    m_undoStack.clear();
    m_redoStack.clear();

    m_paperMode = doc.paperMode;
    m_paperPattern = doc.paperPattern;
    m_pageWidthMm = doc.pageWidthMm;
    m_pageHeightMm = doc.pageHeightMm;
    m_pageCount = std::max(1, doc.pageCount);
    m_pageStyles = doc.pageStyles;
    m_infiniteLock = doc.infiniteLock;
    m_paperBgColor = doc.paperBgColor;
    m_patternColor = doc.patternColor;
    m_zoom = std::clamp(doc.zoom, kMinZoom, kMaxZoom);
    m_panMm = doc.panMm;
    m_noteCoverImage = doc.coverImage;
    m_strokes = doc.strokes;
    m_images = doc.images;
    m_audioClips = doc.audioClips;
    m_audioPins = doc.audioPins;
    m_audioReplayActive = false;
    m_audioReplayPlaying = false;
    m_audioReplayClipId.clear();
    m_audioReplayPosMs = 0;
    m_draggingAudioPinIndex = -1;
    m_audioPinTouchId = -1;
    m_audioPinMoved = false;
    clearReplayCaches();

    clampPan();
    resetInkCache();
    emit zoomChanged(m_zoom);
    emit paperStyleChanged();
    emit pageCountChanged(m_pageCount);
    emitUndoRedoState();
    update();
}

void Canvas::clearDocument() {
    // Release all strokes, images, undo/redo snapshots, caches, and QPdfDocument file handles
    // so RAM drops immediately on return to Library and folders/files can be moved/deleted cleanly!
    loadDocument(NoteDocument{});
    m_strokes.shrink_to_fit();
    m_images.shrink_to_fit();
    m_undoStack.shrink_to_fit();
    m_redoStack.shrink_to_fit();
    m_laserStrokes.shrink_to_fit();
    m_draggingStrokes.shrink_to_fit();
    m_rotateOriginalStrokes.shrink_to_fit();
    m_scaleOriginalStrokes.shrink_to_fit();
    m_clipboardImage = QImage{};
}

bool Canvas::isInteracting() const {
    return m_isDrawing || m_isLaserDrawing || m_isErasing || m_isNavigating ||
           m_isPanningTouch || m_isPinching || m_inertiaTimer.isActive() ||
           m_isSelectingLasso || m_isDraggingSelection || m_isRotatingSelection ||
           m_scalingSelectionCorner >= 0 || m_editingLineEndpoint >= 0 ||
           m_editingRectCorner >= 0 || m_isRotatingRect ||
           m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage ||
           m_draggingAudioPinIndex >= 0;
}

void Canvas::addAudioClip(const AudioClip& clip) {
    m_audioClips.push_back(clip);
    emit documentModified();
}

void Canvas::removeAudioClip(const QString& clipId) {
    const auto oldSize = m_audioClips.size();
    m_audioClips.erase(
        std::remove_if(m_audioClips.begin(), m_audioClips.end(),
                       [&](const AudioClip& c) { return c.id == clipId; }),
        m_audioClips.end());
    const auto oldPins = m_audioPins.size();
    m_audioPins.erase(
        std::remove_if(m_audioPins.begin(), m_audioPins.end(),
                       [&](const AudioPin& p) { return p.clipId == clipId; }),
        m_audioPins.end());
    if (m_audioPins.size() != oldPins) {
        m_draggingAudioPinIndex = -1;
        m_audioPinTouchId = -1;
    }
    if (m_audioClips.size() != oldSize || m_audioPins.size() != oldPins) {
        if (m_audioReplayActive && m_audioReplayClipId == clipId) {
            m_audioReplayActive = false;
            m_audioReplayPlaying = false;
            m_audioReplayClipId.clear();
            clearReplayCaches();
        }
        update();
        emit documentModified();
    }
}

void Canvas::addAudioPinForClip(const AudioClip& clip) {
    if (clip.id.isEmpty()) {
        return;
    }
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QRectF visWorld = visibleWorldRect(origin, ppm);
    const QRectF paddedVis = visWorld.adjusted(-20.0, -20.0, 20.0, 20.0);

    // Smart placement: if the earliest synced stroke for this recording is visible on screen,
    // place the sticker right next to it; otherwise place it at the center of the current view!
    bool foundStroke = false;
    qint64 earliestMs = std::numeric_limits<qint64>::max();
    QRectF earliestBounds;
    for (const Stroke& s : m_strokes) {
        if (s.audioRecordingId != clip.id) {
            continue;
        }
        const QRectF b = StrokeMath::paddedBoundsMm(s);
        if (!paddedVis.intersects(b)) {
            continue;
        }
        const qint64 t = (s.audioStartMs >= 0) ? s.audioStartMs : 0;
        if (!foundStroke || t < earliestMs) {
            foundStroke = true;
            earliestMs = t;
            earliestBounds = b;
        }
    }

    QPointF targetMm = visWorld.center();
    if (foundStroke) {
        const qreal insetX = std::min(22.0, visWorld.width() * 0.25);
        const qreal insetY = std::min(14.0, visWorld.height() * 0.25);
        const qreal px = std::clamp(earliestBounds.left() + 18.0,
                                    visWorld.left() + insetX, visWorld.right() - insetX);
        const qreal py = std::clamp(earliestBounds.top() - 9.0,
                                    visWorld.top() + insetY, visWorld.bottom() - insetY);
        targetMm = QPointF(px, py);
    }

    // Gently stagger if another sticker is already right at that spot.
    for (int tries = 0; tries < 10; ++tries) {
        bool clash = false;
        for (const AudioPin& existing : m_audioPins) {
            if (std::hypot(existing.posMm.x() - targetMm.x(),
                           existing.posMm.y() - targetMm.y()) < 10.0) {
                clash = true;
                break;
            }
        }
        if (!clash) break;
        targetMm += QPointF(5.0, 9.0);
    }

    AudioPin pin;
    pin.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    pin.clipId = clip.id;
    pin.label = clip.title.isEmpty() ? QString("Audio") : clip.title;
    pin.durationMs = clip.durationMs;
    pin.posMm = targetMm;
    m_audioPins.push_back(std::move(pin));

    emit documentModified();
    showToast("Audio sticker placed — drag next to your notes!");
    update();
}

void Canvas::removeAudioPin(const QString& pinId) {
    const auto oldSize = m_audioPins.size();
    m_audioPins.erase(
        std::remove_if(m_audioPins.begin(), m_audioPins.end(),
                       [&](const AudioPin& p) { return p.id == pinId; }),
        m_audioPins.end());
    if (m_audioPins.size() != oldSize) {
        m_draggingAudioPinIndex = -1;
        m_audioPinTouchId = -1;
        m_audioPinMoved = false;
        emit documentModified();
        showToast("Audio sticker removed");
        update();
    }
}

void Canvas::setAudioRecordingContext(const QString& recId, std::function<qint64()> clockFn) {
    m_activeAudioRecId = recId;
    m_audioRecClockFn = std::move(clockFn);
}

void Canvas::setAudioReplayState(bool active, const QString& clipId, qint64 posMs, bool playing) {
    const QString normClip = active ? clipId : QString();
    const qint64 normPos = std::max<qint64>(0, posMs);
    const bool normPlaying = active && playing;
    const bool changed = (m_audioReplayActive != active) ||
                         (m_audioReplayPlaying != normPlaying) ||
                         (m_audioReplayClipId != normClip) ||
                         (m_audioReplayPosMs != normPos);
    m_audioReplayActive = active;
    m_audioReplayPlaying = normPlaying;
    m_audioReplayClipId = normClip;
    m_audioReplayPosMs = normPos;
    if (!active) {
        clearReplayCaches();
    }
    if (changed) {
        update();
    }
}

void Canvas::setLineSnapEnabled(bool enabled) {
    m_lineSnapEnabled = enabled;
    if (!enabled) {
        m_holdSnapTimer.stop();
    }
}

void Canvas::setLineSnapHoldMs(int ms) {
    m_lineSnapHoldMs = std::clamp(ms, 200, 1200);
}

void Canvas::setPaperMode(PaperMode mode, bool recordUndo) {
    if (m_paperMode == mode) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    m_paperMode = mode;
    if (mode == PaperMode::A4 || mode == PaperMode::HalfInfinite || mode == PaperMode::Infinite) {
        m_pageWidthMm = 210.0;
        m_pageHeightMm = 297.0;
    }
    if (mode == PaperMode::HalfInfinite) {
        m_infiniteLock = InfiniteLock{true, false, false, false};
    } else if (mode == PaperMode::Infinite) {
        m_infiniteLock = InfiniteLock{false, false, false, false};
    }
    resetInkCache();
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;
    if (isInfiniteMode() && m_infiniteLock.blockTop && !m_infiniteLock.blockBottom) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        m_panMm = QPointF(0.0, halfInfiniteMinPanY(ppm));
    } else {
        m_panMm = QPointF(0.0, 0.0);
    }
    clampPan();
    emit paperStyleChanged();
    update();
}

void Canvas::setInfiniteLock(const InfiniteLock& lock, bool recordUndo) {
    if (isInfiniteMode() && m_infiniteLock == lock) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    m_infiniteLock = lock;
    // Keep HalfInfinite alias when strictly Top-only is blocked; otherwise use Infinite with locks.
    if (lock.blockTop && !lock.blockBottom && !lock.blockLeft && !lock.blockRight) {
        m_paperMode = PaperMode::HalfInfinite;
    } else {
        m_paperMode = PaperMode::Infinite;
    }
    resetInkCache();
    stopInertia(false);
    clampPan();
    emit paperStyleChanged();
    update();
}

void Canvas::setCustomPageSizeMm(qreal widthMm, qreal heightMm, bool recordUndo) {
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    m_pageWidthMm = std::clamp(widthMm, 50.0, 1000.0);
    m_pageHeightMm = std::clamp(heightMm, 50.0, 1000.0);
    m_paperMode = PaperMode::Custom;
    resetInkCache();
    goToCenter();
}

void Canvas::setPaperPattern(PaperPattern pattern, bool recordUndo) {
    if (m_paperPattern == pattern) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    m_paperPattern = pattern;
    update();
}

void Canvas::setZoom(qreal zoom) {
    const qreal clamped = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (std::abs(clamped - m_zoom) < 1e-6) {
        return;
    }
    const qreal oldZoom = m_zoom;
    m_zoom = clamped;
    if (clamped < oldZoom) {
        applyBlockedZoomOutAlignment(oldZoom, clamped);
    }
    clampPan();
    m_inkCacheDirty = true;
    emit zoomChanged(m_zoom);
    update();
}

void Canvas::setZoomLocked(bool locked) {
    m_zoomLocked = locked;
}

void Canvas::setZoomOutAlignEnabled(bool enabled) {
    m_zoomOutAlignEnabled = enabled;
}

void Canvas::setZoomOutAlignMode(ZoomOutAlignMode mode) {
    m_zoomOutAlignMode = mode;
}

void Canvas::setZoomOutAlignStrength(qreal strength) {
    m_zoomOutAlignStrength = std::clamp(strength, 0.2, 1.0);
}

void Canvas::setPenButtonBinding(int slot, int bindCode, PenButtonAction action) {
    if (slot < 0 || slot >= 3) {
        return;
    }
    m_buttonBindings[slot] = PenButtonBinding{bindCode, action};
}

void Canvas::setPenButtonToggleMode(bool toggle) {
    m_buttonToggleMode = toggle;
}

void Canvas::startDetectPenButton(int slot) {
    m_detectingSlot = (slot == 1 || slot == 2) ? slot : 0;
}

void Canvas::goToCenter() {
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;

    if (isInfiniteMode()) {
        const bool lockTop = (m_paperMode == PaperMode::HalfInfinite) || m_infiniteLock.blockTop;
        const bool lockBottom = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockBottom;
        const bool lockLeft = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockLeft;
        const bool lockRight = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockRight;

        if (lockTop && !lockBottom && !lockLeft && !lockRight) {
            m_panMm.setX(0.0); // Top-only HalfInfinite: horizontal recenter only, keeps vertical scroll!
        } else {
            QPointF origin;
            qreal ppm = 1.0;
            computeView(origin, ppm);
            const qreal kHeadroomMm = kInfiniteBlockHeadroomMm;
            const qreal halfW = (width() * 0.5) / ppm;
            const qreal halfH = (height() * 0.5) / ppm;

            if (lockLeft && !lockRight) {
                m_panMm.setX(halfW - (m_pageWidthMm * 0.5 + kHeadroomMm));
            } else if (lockRight && !lockLeft) {
                m_panMm.setX((m_pageWidthMm * 0.5 + kHeadroomMm) - halfW);
            } else {
                m_panMm.setX(0.0);
            }

            if (lockTop && !lockBottom) {
                m_panMm.setY(halfH - (m_pageHeightMm * 0.5 + kHeadroomMm));
            } else if (lockBottom && !lockTop) {
                m_panMm.setY((m_pageHeightMm * 0.5 + kHeadroomMm) - halfH);
            } else {
                m_panMm.setY(0.0);
            }
        }
    } else {
        m_panMm = QPointF(0.0, 0.0);
    }
    clampPan();
    m_inkCacheDirty = true;
    update();
}

void Canvas::resetView() {
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;

    if (!m_zoomLocked) {
        const qreal oldZoom = m_zoom;
        m_zoom = 1.0;
        if (std::abs(oldZoom - m_zoom) > 1e-6) {
            emit zoomChanged(m_zoom);
        }
    }
    goToCenter();
}

// --- Undo / Redo ---

void Canvas::emitUndoRedoState() {
    emit undoRedoStateChanged(!m_undoStack.empty(), !m_redoStack.empty());
}

void Canvas::trimUndoStack() {
    while (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    // Enforce a 48 MB RAM budget for heavy Snapshot/Images/PageEdit entries while
    // always keeping at least the 3 most recent undo actions available.
    auto entryBytes = [](const UndoEntry& e) -> size_t {
        switch (e.kind) {
        case UndoEntry::Kind::AddStroke: return estimateStrokeBytes(e.stroke);
        case UndoEntry::Kind::Snapshot:  return estimateStrokesBytes(e.snapshot);
        case UndoEntry::Kind::Images:    return estimateImagesBytes(e.images);
        case UndoEntry::Kind::PageEdit:  return estimateStrokesBytes(e.snapshot) + estimateImagesBytes(e.images);
        case UndoEntry::Kind::PaperStyle:
        default:                         return sizeof(UndoEntry);
        }
    };
    size_t totalBytes = 0;
    for (const UndoEntry& e : m_undoStack) {
        totalBytes += entryBytes(e);
    }
    while (m_undoStack.size() > 3 && totalBytes > kMaxUndoHeavyBytes) {
        totalBytes -= entryBytes(m_undoStack.front());
        m_undoStack.erase(m_undoStack.begin());
    }
}

void Canvas::pushAddStrokeUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::AddStroke;
    m_undoStack.push_back(std::move(e));
    trimUndoStack();
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
}
void Canvas::pushUndoSnapshot(std::vector<Stroke> snapshot) {
    UndoEntry e;
    e.kind = UndoEntry::Kind::Snapshot;
    e.snapshot = std::move(snapshot);
    m_undoStack.push_back(std::move(e));
    trimUndoStack();
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
}
void Canvas::pushPaperStyleUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::PaperStyle;
    e.bgColor = m_paperBgColor;
    e.patternColor = m_patternColor;
    e.paperMode = m_paperMode;
    e.paperPattern = m_paperPattern;
    e.pageWidthMm = m_pageWidthMm;
    e.pageHeightMm = m_pageHeightMm;
    e.pageCount = m_pageCount;
    e.pageStyles = m_pageStyles;
    e.infiniteLock = m_infiniteLock;
    m_undoStack.push_back(std::move(e));
    trimUndoStack();
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
}

void Canvas::pushImagesUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::Images;
    e.images = m_images;
    for (CanvasImage& ci : e.images) {
        stripTransientImageCaches(ci);
    }
    m_undoStack.push_back(std::move(e));
    trimUndoStack();
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
}

void Canvas::pushPageEditUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::PageEdit;
    e.snapshot = m_strokes;
    e.images = m_images;
    for (CanvasImage& ci : e.images) {
        stripTransientImageCaches(ci);
    }
    e.pageCount = m_pageCount;
    e.pageStyles = m_pageStyles;
    m_undoStack.push_back(std::move(e));
    trimUndoStack();
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
}

int Canvas::pageIndexForY(qreal yMm) const {
    const qreal stride = std::max(1.0, pageStrideMm());
    const int idx = static_cast<int>(std::floor((yMm + kPageGapMm * 0.5) / stride));
    return std::clamp(idx, 0, std::max(0, m_pageCount - 1));
}

int Canvas::currentVisiblePageIndex() const {
    if (!isFinitePageMode()) {
        return 0;
    }
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QRectF vis = visibleWorldRect(origin, ppm);
    return pageIndexForY(vis.center().y());
}

PaperPattern Canvas::pagePatternFor(int pageIndex) const {
    if (isFinitePageMode() && pageIndex >= 0 &&
        static_cast<size_t>(pageIndex) < m_pageStyles.size() &&
        m_pageStyles[static_cast<size_t>(pageIndex)].hasPattern) {
        return m_pageStyles[static_cast<size_t>(pageIndex)].pattern;
    }
    return m_paperPattern;
}

QColor Canvas::pageBgColorFor(int pageIndex) const {
    if (isFinitePageMode() && pageIndex >= 0 &&
        static_cast<size_t>(pageIndex) < m_pageStyles.size() &&
        m_pageStyles[static_cast<size_t>(pageIndex)].hasBgColor &&
        m_pageStyles[static_cast<size_t>(pageIndex)].bgColor.isValid()) {
        return m_pageStyles[static_cast<size_t>(pageIndex)].bgColor;
    }
    return m_paperBgColor;
}

QColor Canvas::pagePatternColorFor(int pageIndex) const {
    if (isFinitePageMode() && pageIndex >= 0 &&
        static_cast<size_t>(pageIndex) < m_pageStyles.size() &&
        m_pageStyles[static_cast<size_t>(pageIndex)].hasPatternColor &&
        m_pageStyles[static_cast<size_t>(pageIndex)].patternColor.isValid()) {
        return m_pageStyles[static_cast<size_t>(pageIndex)].patternColor;
    }
    return m_patternColor;
}

PageStyleOverride Canvas::pageStyleOverride(int pageIndex) const {
    if (pageIndex >= 0 && static_cast<size_t>(pageIndex) < m_pageStyles.size()) {
        return m_pageStyles[static_cast<size_t>(pageIndex)];
    }
    return PageStyleOverride{};
}

void Canvas::setPagePattern(int pageIndex, PaperPattern pattern, bool recordUndo) {
    if (!isFinitePageMode() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return;
    }
    PageStyleOverride ov = pageStyleOverride(pageIndex);
    if (ov.hasPattern && ov.pattern == pattern) {
        return;
    }
    ov.hasPattern = true;
    ov.pattern = pattern;
    setPageStyle(pageIndex, ov, recordUndo);
}

void Canvas::setPageBgColor(int pageIndex, const QColor& color, bool recordUndo) {
    if (!isFinitePageMode() || pageIndex < 0 || pageIndex >= m_pageCount || !color.isValid()) {
        return;
    }
    PageStyleOverride ov = pageStyleOverride(pageIndex);
    if (ov.hasBgColor && ov.bgColor == color) {
        return;
    }
    ov.hasBgColor = true;
    ov.bgColor = color;
    setPageStyle(pageIndex, ov, recordUndo);
}

void Canvas::setPageStyle(int pageIndex, const PageStyleOverride& style, bool recordUndo) {
    if (!isFinitePageMode() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return;
    }
    if (pageStyleOverride(pageIndex) == style) {
        return;
    }
    if (recordUndo) {
        pushPaperStyleUndo();
    }
    if (static_cast<int>(m_pageStyles.size()) <= pageIndex) {
        m_pageStyles.resize(static_cast<size_t>(pageIndex) + 1);
    }
    m_pageStyles[static_cast<size_t>(pageIndex)] = style;
    emit paperStyleChanged();
    if (!recordUndo) {
        emit documentModified();
    }
    update();
}

void Canvas::resetPageStyleToDefault(int pageIndex, bool recordUndo) {
    setPageStyle(pageIndex, PageStyleOverride{}, recordUndo);
}

void Canvas::maybeAutoAppendPage(const QRectF& touchedWorldMm) {
    if (!isFinitePageMode() || m_pageCount >= 500 || touchedWorldMm.isEmpty()) {
        return;
    }
    const qreal lastPageTop = (m_pageCount - 1) * pageStrideMm();
    const qreal lastPageBottom = lastPageTop + m_pageHeightMm;
    if (touchedWorldMm.bottom() >= lastPageTop && touchedWorldMm.top() <= lastPageBottom) {
        ++m_pageCount;
        emit pageCountChanged(m_pageCount);
        emit documentModified();
        showToast(QString("Page %1 added").arg(m_pageCount));
    }
}

void Canvas::jumpToPage(int pageIndex) {
    if (!isFinitePageMode()) {
        return;
    }
    const int idx = std::clamp(pageIndex, 0, std::max(0, m_pageCount - 1));
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;
    m_panMm = QPointF(0.0, idx * pageStrideMm());
    clampPan();
    m_inkCacheDirty = true;
    update();
}

void Canvas::addPage() {
    if (!isFinitePageMode() || m_pageCount >= 500) {
        return;
    }
    pushPageEditUndo();
    ++m_pageCount;
    emit pageCountChanged(m_pageCount);
    showToast(QString("Page %1 added").arg(m_pageCount));
    update();
}

namespace {
void shiftStrokeY(Stroke& s, qreal dy) {
    for (StrokePoint& pt : s.points) {
        pt.pos.ry() += dy;
    }
    s.boundsMm.translate(0.0, dy);
    if (s.shapeKind == StrokeShapeKind::Rectangle || s.shapeKind == StrokeShapeKind::Ellipse) {
        s.shapeCenterMm.ry() += dy;
    }
}
} // namespace

void Canvas::insertPageAfter(int pageIndex) {
    if (!isFinitePageMode() || m_pageCount >= 500) {
        return;
    }
    const int afterIdx = std::clamp(pageIndex, 0, std::max(0, m_pageCount - 1));
    pushPageEditUndo();
    clearSelection();

    const qreal stride = pageStrideMm();
    for (Stroke& s : m_strokes) {
        if (pageIndexForY(s.boundsMm.center().y()) > afterIdx) {
            shiftStrokeY(s, stride);
        }
    }
    for (CanvasImage& ci : m_images) {
        if (pageIndexForY(ci.centerMm.y()) > afterIdx) {
            ci.centerMm.ry() += stride;
        }
    }
    for (AudioPin& pin : m_audioPins) {
        if (pageIndexForY(pin.posMm.y()) > afterIdx) {
            pin.posMm.ry() += stride;
        }
    }
    if (static_cast<int>(m_pageStyles.size()) < m_pageCount) {
        m_pageStyles.resize(static_cast<size_t>(m_pageCount));
    }
    m_pageStyles.insert(m_pageStyles.begin() + (afterIdx + 1), PageStyleOverride{});
    ++m_pageCount;
    resetInkCache();
    emit pageCountChanged(m_pageCount);
    emit paperStyleChanged();
    showToast(QString("Inserted Page %1").arg(afterIdx + 2));
    update();
}

void Canvas::insertBlankWhitePageAfter(int pageIndex) {
    if (!isFinitePageMode() || m_pageCount >= 500) {
        return;
    }
    const int afterIdx = std::clamp(pageIndex, 0, std::max(0, m_pageCount - 1));
    insertPageAfter(afterIdx);
    PageStyleOverride blankWhite;
    blankWhite.hasPattern = true;
    blankWhite.pattern = PaperPattern::Blank;
    blankWhite.hasBgColor = true;
    blankWhite.bgColor = QColor("#FFFFFF");
    setPageStyle(afterIdx + 1, blankWhite, false);
    showToast(QString("Inserted Blank White Page %1").arg(afterIdx + 2));
}

void Canvas::duplicatePage(int pageIndex) {
    if (!isFinitePageMode() || m_pageCount >= 500) {
        return;
    }
    const int idx = std::clamp(pageIndex, 0, std::max(0, m_pageCount - 1));
    pushPageEditUndo();
    clearSelection();

    const qreal stride = pageStrideMm();
    std::vector<Stroke> clonedStrokes;
    for (Stroke& s : m_strokes) {
        const int p = pageIndexForY(s.boundsMm.center().y());
        if (p > idx) {
            shiftStrokeY(s, stride);
        } else if (p == idx) {
            Stroke copy = s;
            shiftStrokeY(copy, stride);
            clonedStrokes.push_back(std::move(copy));
        }
    }
    for (Stroke& cs : clonedStrokes) {
        m_strokes.push_back(std::move(cs));
    }

    std::vector<CanvasImage> clonedImages;
    for (CanvasImage& ci : m_images) {
        const int p = pageIndexForY(ci.centerMm.y());
        if (p > idx) {
            ci.centerMm.ry() += stride;
        } else if (p == idx) {
            CanvasImage copy = ci;
            copy.centerMm.ry() += stride;
            copy.hiResTile = QImage();
            copy.hiResLocalRectMm = QRectF();
            copy.hiResPpmDpr = 0.0;
            clonedImages.push_back(std::move(copy));
        }
    }
    for (CanvasImage& ci : clonedImages) {
        m_images.push_back(std::move(ci));
    }
    for (AudioPin& pin : m_audioPins) {
        if (pageIndexForY(pin.posMm.y()) > idx) {
            pin.posMm.ry() += stride;
        }
    }
    if (static_cast<int>(m_pageStyles.size()) < m_pageCount) {
        m_pageStyles.resize(static_cast<size_t>(m_pageCount));
    }
    const PageStyleOverride dupStyle = m_pageStyles[static_cast<size_t>(idx)];
    m_pageStyles.insert(m_pageStyles.begin() + (idx + 1), dupStyle);

    ++m_pageCount;
    resetInkCache();
    emit pageCountChanged(m_pageCount);
    emit paperStyleChanged();
    showToast(QString("Duplicated Page %1").arg(idx + 1));
    update();
}

void Canvas::movePage(int fromIndex, int toIndex) {
    if (!isFinitePageMode() || m_pageCount <= 1) {
        return;
    }
    const int from = std::clamp(fromIndex, 0, m_pageCount - 1);
    const int to = std::clamp(toIndex, 0, m_pageCount - 1);
    if (from == to) {
        return;
    }

    pushPageEditUndo();
    clearSelection();

    // Compute exact destination slot for each original page index.
    std::vector<int> order(static_cast<size_t>(m_pageCount));
    for (int i = 0; i < m_pageCount; ++i) order[static_cast<size_t>(i)] = i;
    const int moved = order[static_cast<size_t>(from)];
    order.erase(order.begin() + from);
    order.insert(order.begin() + to, moved);

    std::vector<int> newSlot(static_cast<size_t>(m_pageCount), 0);
    for (int slot = 0; slot < m_pageCount; ++slot) {
        newSlot[static_cast<size_t>(order[static_cast<size_t>(slot)])] = slot;
    }

    const qreal stride = pageStrideMm();
    for (Stroke& s : m_strokes) {
        const int oldP = pageIndexForY(s.boundsMm.center().y());
        const qreal dy = (newSlot[static_cast<size_t>(oldP)] - oldP) * stride;
        if (std::abs(dy) > 1e-4) {
            shiftStrokeY(s, dy);
        }
    }
    for (CanvasImage& ci : m_images) {
        const int oldP = pageIndexForY(ci.centerMm.y());
        const qreal dy = (newSlot[static_cast<size_t>(oldP)] - oldP) * stride;
        if (std::abs(dy) > 1e-4) {
            ci.centerMm.ry() += dy;
        }
    }
    for (AudioPin& pin : m_audioPins) {
        const int oldP = pageIndexForY(pin.posMm.y());
        const qreal dy = (newSlot[static_cast<size_t>(oldP)] - oldP) * stride;
        if (std::abs(dy) > 1e-4) {
            pin.posMm.ry() += dy;
        }
    }
    if (!m_pageStyles.empty()) {
        if (static_cast<int>(m_pageStyles.size()) < m_pageCount) {
            m_pageStyles.resize(static_cast<size_t>(m_pageCount));
        }
        std::vector<PageStyleOverride> reordered(static_cast<size_t>(m_pageCount));
        for (int oldP = 0; oldP < m_pageCount; ++oldP) {
            reordered[static_cast<size_t>(newSlot[static_cast<size_t>(oldP)])] =
                m_pageStyles[static_cast<size_t>(oldP)];
        }
        m_pageStyles = std::move(reordered);
    }

    resetInkCache();
    emit paperStyleChanged();
    showToast(QString("Moved Page %1").arg(from + 1) + QString::fromUtf8(" → ") + QString::number(to + 1));
    update();
}

void Canvas::deletePage(int pageIndex) {
    if (!isFinitePageMode()) {
        return;
    }
    const int idx = std::clamp(pageIndex, 0, std::max(0, m_pageCount - 1));
    pushPageEditUndo();
    clearSelection();

    const qreal stride = pageStrideMm();
    // Remove strokes on idx; shift strokes after idx upward if deleting the page itself.
    const bool keepSingleBlank = (m_pageCount <= 1);
    std::vector<Stroke> keptStrokes;
    keptStrokes.reserve(m_strokes.size());
    for (Stroke& s : m_strokes) {
        const int p = pageIndexForY(s.boundsMm.center().y());
        if (p == idx) {
            continue;
        }
        if (!keepSingleBlank && p > idx) {
            shiftStrokeY(s, -stride);
        }
        keptStrokes.push_back(std::move(s));
    }
    m_strokes = std::move(keptStrokes);

    std::vector<CanvasImage> keptImages;
    keptImages.reserve(m_images.size());
    for (CanvasImage& ci : m_images) {
        const int p = pageIndexForY(ci.centerMm.y());
        if (p == idx) {
            continue;
        }
        if (!keepSingleBlank && p > idx) {
            ci.centerMm.ry() -= stride;
        }
        keptImages.push_back(std::move(ci));
    }
    m_images = std::move(keptImages);

    std::vector<AudioPin> keptPins;
    keptPins.reserve(m_audioPins.size());
    for (AudioPin& pin : m_audioPins) {
        const int p = pageIndexForY(pin.posMm.y());
        if (p == idx) {
            continue;
        }
        if (!keepSingleBlank && p > idx) {
            pin.posMm.ry() -= stride;
        }
        keptPins.push_back(std::move(pin));
    }
    m_audioPins = std::move(keptPins);

    if (!keepSingleBlank) {
        if (idx < static_cast<int>(m_pageStyles.size())) {
            m_pageStyles.erase(m_pageStyles.begin() + idx);
        }
        --m_pageCount;
        emit pageCountChanged(m_pageCount);
        emit paperStyleChanged();
        showToast(QString("Deleted Page %1").arg(idx + 1));
    } else {
        showToast("Cleared Page 1");
    }
    clampPan();
    resetInkCache();
    update();
}

QPixmap Canvas::renderPageThumbnail(int pageIndex, const QSize& logicalSize) const {
    const int idx = std::clamp(pageIndex, 0, std::max(0, m_pageCount - 1));
    constexpr qreal dpr = 2.0;
    const int w = std::max(24, logicalSize.width());
    const int h = std::max(24, logicalSize.height());

    const QColor pageBg = pageBgColorFor(idx);
    const PaperPattern pagePat = pagePatternFor(idx);
    const QColor pagePatCol = pagePatternColorFor(idx);

    QPixmap pm(qRound(w * dpr), qRound(h * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(pageBg);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal ppm = std::min(w / std::max(1.0, m_pageWidthMm), h / std::max(1.0, m_pageHeightMm));
    const qreal pageTopMm = idx * pageStrideMm();
    const QRectF pageMm(0.0, pageTopMm, m_pageWidthMm, m_pageHeightMm);

    // Draw pattern aligned cleanly to local page coordinates.
    CanvasRenderer::drawPattern(p, m_paperMode, pagePat, QPointF(0.0, 0.0), ppm,
                                QRectF(0.3, 0.3, m_pageWidthMm - 0.6, m_pageHeightMm - 0.6),
                                m_pageWidthMm, m_pageHeightMm, true, pagePatCol);

    const QPointF origin(0.0, -pageTopMm * ppm);

    // Bottom layer: images/PDFs on this page.
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (const CanvasImage& ci : m_images) {
        if (ci.image.isNull() && !ci.pdfDoc) continue;
        const qreal d = std::hypot(ci.halfW, ci.halfH);
        const QRectF aabb(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
        if (!pageMm.intersects(aabb)) continue;
        QImage drawImg = ci.image;
        if (drawImg.isNull() && ci.pdfDoc && ci.pdfPage >= 0 && ci.pdfPage < ci.pdfDoc->pageCount()) {
            const QSize px(std::max(1, qRound(ci.halfW * 2.0 * ppm * dpr)),
                           std::max(1, qRound(ci.halfH * 2.0 * ppm * dpr)));
            QPdfDocumentRenderOptions opts;
            opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
            drawImg = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, px, opts);
        }
        if (drawImg.isNull()) continue;
        p.save();
        p.translate(origin + ci.centerMm * ppm);
        p.rotate(ci.angleRad * (180.0 / 3.14159265358979323846));
        const QRectF dst(-ci.halfW * ppm, -ci.halfH * ppm, ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm);
        p.drawImage(dst, drawImg);
        p.restore();
    }

    // Middle layer: Highlighters.
    for (const Stroke& s : m_strokes) {
        if (s.penType == PenType::Highlighter && pageMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    // Top layer: Pen ink.
    for (const Stroke& s : m_strokes) {
        if (s.penType != PenType::Highlighter && pageMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    return pm;
}

QImage Canvas::captureCurrentViewSnapshot(int maxDimPx) {
    if (isFinitePageMode()) {
        const int pageIdx = currentVisiblePageIndex();
        const qreal aspect = m_pageWidthMm / std::max(1.0, m_pageHeightMm);
        int h = std::max(256, maxDimPx);
        int w = std::max(256, qRound(h * aspect));
        if (w > maxDimPx) {
            w = maxDimPx;
            h = std::max(256, qRound(w / std::max(0.1, aspect)));
        }
        // Render at 1x logical into QImage directly for crisp AI vision input.
        QImage img(w, h, QImage::Format_RGB32);
        img.fill(pageBgColorFor(pageIdx));
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal ppm = std::min(w / std::max(1.0, m_pageWidthMm), h / std::max(1.0, m_pageHeightMm));
        const qreal pageTopMm = pageIdx * pageStrideMm();
        const QRectF pageMm(0.0, pageTopMm, m_pageWidthMm, m_pageHeightMm);
        CanvasRenderer::drawPattern(p, m_paperMode, pagePatternFor(pageIdx), QPointF(0.0, 0.0), ppm,
                                    QRectF(0.3, 0.3, m_pageWidthMm - 0.6, m_pageHeightMm - 0.6),
                                    m_pageWidthMm, m_pageHeightMm, true, pagePatternColorFor(pageIdx));
        const QPointF origin(0.0, -pageTopMm * ppm);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (const CanvasImage& ci : m_images) {
            if (ci.image.isNull() && !ci.pdfDoc) continue;
            const qreal d = std::hypot(ci.halfW, ci.halfH);
            const QRectF aabb(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
            if (!pageMm.intersects(aabb)) continue;
            QImage drawImg = ci.image;
            if (ci.pdfDoc && ci.pdfPage >= 0 && ci.pdfPage < ci.pdfDoc->pageCount()) {
                const QSize targetPx(std::max(1, qRound(ci.halfW * 2.0 * ppm)),
                                     std::max(1, qRound(ci.halfH * 2.0 * ppm)));
                QPdfDocumentRenderOptions opts;
                opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
                QImage sharp = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, targetPx, opts);
                if (!sharp.isNull()) drawImg = std::move(sharp);
            }
            if (drawImg.isNull()) continue;
            p.save();
            p.translate(origin + ci.centerMm * ppm);
            p.rotate(ci.angleRad * (180.0 / 3.14159265358979323846));
            p.drawImage(QRectF(-ci.halfW * ppm, -ci.halfH * ppm, ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm), drawImg);
            p.restore();
        }
        for (const Stroke& s : m_strokes) {
            if (s.penType == PenType::Highlighter && pageMm.intersects(StrokeMath::paddedBoundsMm(s))) {
                CanvasRenderer::drawStroke(p, s, origin, ppm);
            }
        }
        for (const Stroke& s : m_strokes) {
            if (s.penType != PenType::Highlighter && pageMm.intersects(StrokeMath::paddedBoundsMm(s))) {
                CanvasRenderer::drawStroke(p, s, origin, ppm);
            }
        }
        return img;
    }

    QImage img = grab().toImage().convertToFormat(QImage::Format_RGB32);
    if (std::max(img.width(), img.height()) > maxDimPx) {
        img = img.scaled(maxDimPx, maxDimPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return img;
}

QImage Canvas::captureRegionSnapshot(const QRectF& worldRectMm, int maxDimPx) const {
    if (worldRectMm.isEmpty() || worldRectMm.width() < 0.5 || worldRectMm.height() < 0.5) {
        return {};
    }

    const qreal maxMm = std::max(worldRectMm.width(), worldRectMm.height());
    // Render tiny selections (e.g. a single 25mm equation) at crisp high density,
    // while keeping large selections bounded by maxDimPx!
    const qreal desiredPx = std::clamp(maxMm * 14.0, 560.0, static_cast<qreal>(maxDimPx));
    const qreal ppm = std::clamp(desiredPx / maxMm, 3.0, 26.0);

    const int wPx = std::clamp(qRound(worldRectMm.width() * ppm), 32, maxDimPx);
    const int hPx = std::clamp(qRound(worldRectMm.height() * ppm), 32, maxDimPx);

    QImage img(wPx, hPx, QImage::Format_RGB32);
    const QColor bg = isFinitePageMode()
                          ? pageBgColorFor(pageIndexForY(worldRectMm.center().y()))
                          : m_paperBgColor;
    img.fill(bg);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const QPointF origin = -worldRectMm.topLeft() * ppm;

    // 1) Bottom layer: razor-sharp PDF crop tiles & pasted images intersecting the lasso!
    for (const CanvasImage& ci : m_images) {
        if (ci.image.isNull() && !ci.pdfDoc) continue;
        const qreal d = std::hypot(ci.halfW, ci.halfH);
        const QRectF aabb(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
        if (!worldRectMm.intersects(aabb)) continue;

        if (ci.pdfDoc && ci.pdfPage >= 0 && ci.pdfPage < ci.pdfDoc->pageCount() &&
            std::abs(ci.angleRad) < 1e-3) {
            // Render ONLY the exact clipped PDF sub-rectangle at full target resolution!
            const QRectF pageWorld(ci.centerMm.x() - ci.halfW, ci.centerMm.y() - ci.halfH,
                                   ci.halfW * 2.0, ci.halfH * 2.0);
            const QRectF interWorld = pageWorld.intersected(worldRectMm);
            if (!interWorld.isEmpty()) {
                qreal renderPpm = ppm;
                const qreal fullMax = std::max(ci.halfW, ci.halfH) * 2.0 * renderPpm;
                if (fullMax > 22000.0) {
                    renderPpm *= (22000.0 / fullMax);
                }
                const int fullW = std::max(1, qRound(ci.halfW * 2.0 * renderPpm));
                const int fullH = std::max(1, qRound(ci.halfH * 2.0 * renderPpm));
                const int rx0 = std::clamp(static_cast<int>(std::floor((interWorld.left() - pageWorld.left()) * renderPpm)), 0, fullW - 1);
                const int ry0 = std::clamp(static_cast<int>(std::floor((interWorld.top() - pageWorld.top()) * renderPpm)), 0, fullH - 1);
                const int rx1 = std::clamp(static_cast<int>(std::ceil((interWorld.right() - pageWorld.left()) * renderPpm)), rx0 + 1, fullW);
                const int ry1 = std::clamp(static_cast<int>(std::ceil((interWorld.bottom() - pageWorld.top()) * renderPpm)), ry0 + 1, fullH);
                const QRect clipPx(rx0, ry0, rx1 - rx0, ry1 - ry0);

                QPdfDocumentRenderOptions opts;
                opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
                opts.setScaledSize(QSize(fullW, fullH));
                opts.setScaledClipRect(clipPx);
                QImage tile = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, clipPx.size(), opts);
                if (!tile.isNull()) {
                    const QRectF dst(origin.x() + (pageWorld.left() + rx0 / renderPpm) * ppm,
                                     origin.y() + (pageWorld.top() + ry0 / renderPpm) * ppm,
                                     (clipPx.width() / renderPpm) * ppm,
                                     (clipPx.height() / renderPpm) * ppm);
                    p.drawImage(dst, tile);
                    continue;
                }
            }
        }

        // Standard raster image or rotated PDF page
        QImage drawImg = ci.image;
        if (ci.pdfDoc && ci.pdfPage >= 0 && ci.pdfPage < ci.pdfDoc->pageCount()) {
            const qreal maxPage = std::max(ci.halfW, ci.halfH) * 2.0 * ppm;
            const qreal scale = (maxPage > 3200.0) ? (3200.0 / maxPage) : 1.0;
            const QSize px(std::max(1, qRound(ci.halfW * 2.0 * ppm * scale)),
                           std::max(1, qRound(ci.halfH * 2.0 * ppm * scale)));
            QPdfDocumentRenderOptions opts;
            opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
            QImage sharp = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, px, opts);
            if (!sharp.isNull()) drawImg = std::move(sharp);
        }
        p.save();
        p.translate(origin + ci.centerMm * ppm);
        p.rotate(ci.angleRad * (180.0 / 3.14159265358979323846));
        p.drawImage(QRectF(-ci.halfW * ppm, -ci.halfH * ppm,
                           ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm), drawImg);
        p.restore();
    }

    // 2) Middle layer: Highlighters / Markers intersecting the region.
    for (const Stroke& s : m_strokes) {
        if (s.penType == PenType::Highlighter && worldRectMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    // 3) Top layer: Pen ink intersecting the region.
    for (const Stroke& s : m_strokes) {
        if (s.penType != PenType::Highlighter && worldRectMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    return img;
}

QImage Canvas::captureSelectionSnapshot(int maxDimPx) const {
    QRectF targetMm;
    if (!m_selectedIndices.empty() && !m_selectionBoundsMm.isEmpty()) {
        targetMm = m_selectionBoundsMm;
        if (!m_lassoRegionMm.isEmpty()) {
            targetMm = targetMm.united(m_lassoRegionMm);
        }
        targetMm = targetMm.adjusted(-4.0, -4.0, 4.0, 4.0);
    } else if (!m_lassoRegionMm.isEmpty()) {
        targetMm = m_lassoRegionMm.adjusted(-2.5, -2.5, 2.5, 2.5);
    } else if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        const CanvasImage& ci = m_images[static_cast<size_t>(m_selectedImageIndex)];
        const auto corners = ShapeRecognizer::rectCornersMm(ci.centerMm, ci.halfW, ci.halfH, ci.angleRad);
        QPolygonF poly;
        for (const QPointF& c : corners) poly.append(c);
        targetMm = poly.boundingRect().adjusted(-2.0, -2.0, 2.0, 2.0);
    }
    if (targetMm.isEmpty()) {
        return {};
    }
    return captureRegionSnapshot(targetMm, maxDimPx);
}

void Canvas::insertImage(const QImage& image, const QString& toastLabel) {
    if (image.isNull()) {
        return;
    }
    pushImagesUndo();

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QRectF visWorld = visibleWorldRect(origin, ppm);

    const qreal aspect = static_cast<qreal>(image.width()) / std::max(1, image.height());
    qreal wMm = std::clamp(visWorld.width() * 0.56, 40.0, 180.0);
    qreal hMm = wMm / std::max(0.05, aspect);
    const qreal maxHMm = std::max(40.0, visWorld.height() * 0.72);
    if (hMm > maxHMm) {
        hMm = maxHMm;
        wMm = hMm * aspect;
    }

    CanvasImage ci;
    ci.image = PdfRenderUtil::optimizeRasterImage(image, 2600);
    ci.centerMm = visWorld.center();
    ci.halfW = wMm * 0.5;
    ci.halfH = hMm * 0.5;
    ci.angleRad = 0.0;
    m_images.push_back(std::move(ci));

    m_selectedIndices.clear();
    m_selectionBoundsMm = QRectF();
    m_lassoRegionMm = QRectF();
    m_selectedImageIndex = static_cast<int>(m_images.size()) - 1;
    m_toolMode = ToolMode::Lasso;
    emit toolModeChanged(ToolMode::Lasso);
    showToast(toastLabel);
    update();
}

void Canvas::insertPdfPages(std::shared_ptr<QPdfDocument> pdfDoc, int startPage, int endPage,
                            const QString& pdfSourcePath) {
    if (!pdfDoc || startPage > endPage || startPage < 0 || endPage >= pdfDoc->pageCount()) {
        return;
    }
    pushImagesUndo();

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QRectF visWorld = visibleWorldRect(origin, ppm);

    const bool singlePage = (startPage == endPage);
    const qreal targetW = std::clamp(visWorld.width() * 0.62, 60.0, 190.0);
    qreal curTopMm = visWorld.top() + std::min(18.0, visWorld.height() * 0.08);
    const qreal centerX = visWorld.center().x();
    const int firstNewIdx = static_cast<int>(m_images.size());

    int renderedCount = 0;
    for (int p = startPage; p <= endPage; ++p) {
        const QSizeF ptSize = pdfDoc->pagePointSize(p);
        if (ptSize.isEmpty()) {
            continue;
        }
        const qreal aspect = ptSize.width() / std::max(1.0, ptSize.height());
        qreal wMm = targetW;
        qreal hMm = wMm / std::max(0.05, aspect);
        if (singlePage) {
            const qreal maxHMm = std::max(60.0, visWorld.height() * 0.78);
            if (hMm > maxHMm) {
                hMm = maxHMm;
                wMm = hMm * aspect;
            }
        }

        CanvasImage ci;
        ci.centerMm = singlePage ? visWorld.center() : QPointF(centerX, curTopMm + hMm * 0.5);
        ci.halfW = wMm * 0.5;
        ci.halfH = hMm * 0.5;
        ci.angleRad = 0.0;
        ci.pdfDoc = pdfDoc;
        ci.pdfSourcePath = pdfSourcePath;
        ci.pdfPage = p;
        // Eagerly render only the first few pages; remaining pages render lazily on demand!
        if (renderedCount < kPdfEagerLoadPages) {
            ensurePdfBaseImage(ci);
        }
        m_images.push_back(std::move(ci));
        curTopMm += hMm + 6.0;
        ++renderedCount;
    }

    const int count = static_cast<int>(m_images.size()) - firstNewIdx;
    if (count > 0) {
        m_selectedIndices.clear();
        m_selectionBoundsMm = QRectF();
        m_lassoRegionMm = QRectF();
        m_selectedImageIndex = firstNewIdx;
        m_toolMode = ToolMode::Lasso;
        emit toolModeChanged(ToolMode::Lasso);
        showToast(count == 1 ? QString("PDF page pasted")
                             : QString("%1 PDF pages pasted").arg(count));
        update();
    }
}

void Canvas::importPdfAsDocument(std::shared_ptr<QPdfDocument> pdfDoc, int startPage, int endPage,
                                 const QString& pdfSourcePath, PdfImportLayout layout,
                                 PaperPattern pattern) {
    if (!pdfDoc || startPage > endPage || startPage < 0 || endPage >= pdfDoc->pageCount()) {
        return;
    }

    const QSizeF firstPt = pdfDoc->pagePointSize(startPage);
    if (firstPt.isEmpty()) {
        return;
    }

    // Physical page dimensions in mm (1 pt = 25.4 / 72 mm), clamped to comfortable authoring range.
    const qreal firstAspect = firstPt.width() / std::max(1.0, firstPt.height());
    const qreal refPdfW = std::clamp(firstPt.width() * (25.4 / 72.0), 110.0, 320.0);
    const qreal refPdfH = refPdfW / std::max(0.1, firstAspect);

    const bool singlePage = (startPage == endPage);
    qreal marginLeftMm = 0.0;
    qreal marginRightMm = 0.0;

    if (layout == PdfImportLayout::SideMarginRight) {
        marginRightMm = std::clamp(refPdfW * 0.65, 90.0, 170.0);
    } else if (layout == PdfImportLayout::SideMarginLeft) {
        marginLeftMm = std::clamp(refPdfW * 0.65, 90.0, 170.0);
    } else if (layout == PdfImportLayout::SideMarginBoth) {
        const qreal each = std::clamp(refPdfW * 0.45, 65.0, 120.0);
        marginLeftMm = each;
        marginRightMm = each;
    }

    m_pageWidthMm = refPdfW + marginLeftMm + marginRightMm;
    m_pageHeightMm = refPdfH;
    m_paperPattern = (layout == PdfImportLayout::ExactPdf) ? PaperPattern::Blank : pattern;
    m_pageStyles.clear();

    const bool useFinitePages = (layout != PdfImportLayout::InfiniteCanvas);
    if (!useFinitePages) {
        m_paperMode = PaperMode::Infinite;
        m_infiniteLock = InfiniteLock{false, false, false, false};
        m_pageCount = 1;
    } else {
        // Exact PDF & Side Margin layouts use finite stacked sheets (just like A4):
        // tight desk boundaries (no endless roaming), Page Manager support, and clean export!
        m_paperMode = PaperMode::Custom;
        m_infiniteLock = InfiniteLock{true, true, true, true};
    }

    m_images.clear();
    const qreal pdfCenterX = marginLeftMm + refPdfW * 0.5;
    const qreal strideMm = m_pageHeightMm + kPageGapMm;
    qreal curTopMm = 0.0;
    int pageSlot = 0;

    for (int p = startPage; p <= endPage; ++p) {
        const QSizeF ptSize = pdfDoc->pagePointSize(p);
        if (ptSize.isEmpty()) {
            continue;
        }

        const qreal aspect = ptSize.width() / std::max(1.0, ptSize.height());
        qreal wMm = refPdfW;
        qreal hMm = wMm / std::max(0.1, aspect);
        if (useFinitePages && hMm > m_pageHeightMm) {
            hMm = m_pageHeightMm;
            wMm = hMm * aspect;
        }

        CanvasImage ci;
        if (useFinitePages) {
            ci.centerMm = QPointF(pdfCenterX, pageSlot * strideMm + m_pageHeightMm * 0.5);
        } else {
            ci.centerMm = QPointF(pdfCenterX, curTopMm + hMm * 0.5);
            curTopMm += hMm + 6.0;
        }
        ci.halfW = wMm * 0.5;
        ci.halfH = hMm * 0.5;
        ci.angleRad = 0.0;
        ci.pdfDoc = pdfDoc;
        ci.pdfSourcePath = pdfSourcePath;
        ci.pdfPage = p;
        // Eagerly render only the first few pages so 100-page PDFs import instantly & stay light in RAM!
        if (pageSlot < kPdfEagerLoadPages) {
            ensurePdfBaseImage(ci);
        }
        m_images.push_back(std::move(ci));
        ++pageSlot;
    }

    if (useFinitePages) {
        m_pageCount = std::max(1, pageSlot);
    }
    (void)singlePage;

    m_selectedIndices.clear();
    m_selectedImageIndex = -1;
    m_selectionBoundsMm = QRectF();
    m_toolMode = ToolMode::Pen;
    emit toolModeChanged(ToolMode::Pen);

    m_zoom = 1.0;
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    if (isInfiniteMode() && m_infiniteLock.blockTop && !m_infiniteLock.blockBottom) {
        m_panMm = QPointF(0.0, halfInfiniteMinPanY(ppm));
    } else {
        m_panMm = QPointF(0.0, 0.0);
    }
    clampPan();
    resetInkCache();
    emit zoomChanged(m_zoom);
    emit pageCountChanged(m_pageCount);
    emit paperStyleChanged();
    emit documentModified();
    showToast(QString("Imported %1 PDF page%2")
                  .arg(m_images.size())
                  .arg(m_images.size() == 1 ? "" : "s"));
    update();
}

void Canvas::ensurePdfBaseImage(CanvasImage& ci) {
    if (!ci.image.isNull() || !ci.pdfDoc || ci.pdfPage < 0 ||
        ci.pdfPage >= ci.pdfDoc->pageCount()) {
        return;
    }
    const QSizeF ptSize = ci.pdfDoc->pagePointSize(ci.pdfPage);
    if (ptSize.isEmpty()) {
        return;
    }
    const qreal maxPt = std::max(ptSize.width(), ptSize.height());
    const qreal baseScale = std::min(1.8, static_cast<qreal>(kPdfOverviewMaxDimPx) / std::max(1.0, maxPt));
    const QSize basePx(std::max(1, qRound(ptSize.width() * baseScale)),
                       std::max(1, qRound(ptSize.height() * baseScale)));
    QPdfDocumentRenderOptions baseOpts;
    baseOpts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    ci.image = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, basePx, baseOpts);
}

void Canvas::evictFarPdfBaseImages(const QRectF& visWorld) {
    int resident = 0;
    for (const CanvasImage& ci : m_images) {
        if (ci.pdfDoc && !ci.image.isNull()) {
            ++resident;
        }
    }
    if (resident <= kMaxResidentPdfBasePages) {
        return;
    }
    const QPointF visCenter = visWorld.center();
    std::vector<std::pair<qreal, size_t>> candidates;
    candidates.reserve(static_cast<size_t>(resident));
    for (size_t i = 0; i < m_images.size(); ++i) {
        const CanvasImage& ci = m_images[i];
        if (!ci.pdfDoc || ci.image.isNull()) continue;
        const qreal diag = std::hypot(ci.halfW, ci.halfH);
        const QRectF aabb(ci.centerMm.x() - diag, ci.centerMm.y() - diag, diag * 2.0, diag * 2.0);
        if (visWorld.intersects(aabb)) continue;
        const qreal distSq = QPointF::dotProduct(ci.centerMm - visCenter, ci.centerMm - visCenter);
        candidates.emplace_back(distSq, i);
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& kv : candidates) {
        if (resident <= kMaxResidentPdfBasePages) break;
        CanvasImage& ci = m_images[kv.second];
        ci.image = QImage();
        stripTransientImageCaches(ci);
        --resident;
    }
}

void Canvas::refreshSharpPdfTile(CanvasImage& ci, const QRectF& visWorld, qreal ppm, qreal dpr) {
    if (!ci.pdfDoc || ci.pdfPage < 0) {
        return;
    }
    const qreal targetScale = ppm * dpr;
    const qreal fullW = ci.halfW * 2.0 * targetScale;
    const qreal fullH = ci.halfH * 2.0 * targetScale;

    // If base overview bitmap already has >= 92% of needed resolution, no extra tile needed.
    if (!ci.image.isNull() && ci.image.width() >= fullW * 0.92 && ci.image.height() >= fullH * 0.92) {
        ci.hiResTile = QImage();
        ci.hiResLocalRectMm = QRectF();
        ci.hiResPpmDpr = 0.0;
        return;
    }

    // Transform visible world corners into page-local mm [-halfW..+halfW, -halfH..+halfH].
    const qreal c = std::cos(ci.angleRad);
    const qreal sn = std::sin(ci.angleRad);
    const QPointF worldCorners[4] = {
        visWorld.topLeft(), visWorld.topRight(), visWorld.bottomRight(), visWorld.bottomLeft()
    };
    qreal minLX = 1e9, maxLX = -1e9, minLY = 1e9, maxLY = -1e9;
    for (const QPointF& wc : worldCorners) {
        const QPointF rel = wc - ci.centerMm;
        const qreal lx = rel.x() * c + rel.y() * sn;
        const qreal ly = -rel.x() * sn + rel.y() * c;
        minLX = std::min(minLX, lx);
        maxLX = std::max(maxLX, lx);
        minLY = std::min(minLY, ly);
        maxLY = std::max(maxLY, ly);
    }

    const QRectF pageLocal(-ci.halfW, -ci.halfH, ci.halfW * 2.0, ci.halfH * 2.0);
    const QRectF visLocal = QRectF(QPointF(minLX, minLY), QPointF(maxLX, maxLY)).intersected(pageLocal);
    if (visLocal.isEmpty()) {
        return;
    }

    // Add 12% overscan padding around visible slice so small pans stay crisp.
    const qreal padX = visLocal.width() * 0.12;
    const qreal padY = visLocal.height() * 0.12;
    const QRectF reqLocal = visLocal.adjusted(-padX, -padY, padX, padY).intersected(pageLocal);

    // Cap single tile dimension tightly to viewport HiDPI size + overscan (max 3200 px instead of
    // 4400 px -> cuts peak PDF tile RAM from 77 MB down to ~20-35 MB while staying razor-sharp!).
    const qreal maxTilePx = std::clamp(std::max(width(), height()) * dpr * 1.35, 1600.0, 3200.0);
    qreal renderScale = targetScale;
    const qreal reqMaxPx = std::max(reqLocal.width(), reqLocal.height()) * renderScale;
    if (reqMaxPx > maxTilePx) {
        renderScale *= (maxTilePx / reqMaxPx);
    }
    const qreal fullMaxPx = std::max(ci.halfW, ci.halfH) * 2.0 * renderScale;
    if (fullMaxPx > 24000.0) {
        renderScale *= (24000.0 / fullMaxPx);
    }

    // Reuse existing sharp tile if it already covers the visible slice at matching resolution.
    if (!ci.hiResTile.isNull() &&
        ci.hiResLocalRectMm.contains(visLocal.adjusted(0.15, 0.15, -0.15, -0.15)) &&
        std::abs(ci.hiResPpmDpr - renderScale) / std::max(1e-6, renderScale) < 0.08) {
        return;
    }

    const int rFullW = std::max(1, qRound(ci.halfW * 2.0 * renderScale));
    const int rFullH = std::max(1, qRound(ci.halfH * 2.0 * renderScale));
    const int rx0 = std::clamp(static_cast<int>(std::floor((reqLocal.left() + ci.halfW) * renderScale)), 0, rFullW - 1);
    const int ry0 = std::clamp(static_cast<int>(std::floor((reqLocal.top() + ci.halfH) * renderScale)), 0, rFullH - 1);
    const int rx1 = std::clamp(static_cast<int>(std::ceil((reqLocal.right() + ci.halfW) * renderScale)), rx0 + 1, rFullW);
    const int ry1 = std::clamp(static_cast<int>(std::ceil((reqLocal.bottom() + ci.halfH) * renderScale)), ry0 + 1, rFullH);

    const QRect clipPx(rx0, ry0, rx1 - rx0, ry1 - ry0);
    QPdfDocumentRenderOptions opts;
    opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    opts.setScaledSize(QSize(rFullW, rFullH));
    opts.setScaledClipRect(clipPx);

    // Crucial: opaque white fill so the sharp tile never lets
    // the blurry overview bitmap bleed through behind text or grid lines!
    QImage tile = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, clipPx.size(), opts);
    if (!tile.isNull()) {
        ci.hiResTile = std::move(tile);
        ci.hiResLocalRectMm = QRectF(
            -ci.halfW + rx0 / renderScale,
            -ci.halfH + ry0 / renderScale,
            clipPx.width() / renderScale,
            clipPx.height() / renderScale);
        ci.hiResPpmDpr = renderScale;
    }
}

void Canvas::applyPaperStyleEntry(const UndoEntry& entry) {
    const bool modeChanged = (m_paperMode != entry.paperMode ||
                              m_infiniteLock != entry.infiniteLock ||
                              std::abs(m_pageWidthMm - entry.pageWidthMm) > 0.1 ||
                              std::abs(m_pageHeightMm - entry.pageHeightMm) > 0.1);
    m_paperBgColor = entry.bgColor;
    m_patternColor = entry.patternColor;
    m_paperMode = entry.paperMode;
    m_paperPattern = entry.paperPattern;
    m_pageWidthMm = entry.pageWidthMm;
    m_pageHeightMm = entry.pageHeightMm;
    m_pageCount = std::max(1, entry.pageCount);
    m_pageStyles = entry.pageStyles;
    m_infiniteLock = entry.infiniteLock;
    if (modeChanged) {
        resetInkCache();
        clampPan();
    }
    emit paperStyleChanged();
    emit pageCountChanged(m_pageCount);
    update();
}

void Canvas::showToast(const QString& text) {
    m_toastText = text;
    m_toastTimer.start();
    update();
}

void Canvas::undo() {
    if (m_undoStack.empty()) {
        return;
    }
    if (m_isDraggingSelection) endSelectionDrag();
    if (m_isRotatingSelection) endSelectionRotate();
    if (m_scalingSelectionCorner >= 0) endSelectionScale();
    if (m_editingLineEndpoint >= 0) endLineEndpointEdit();
    if (m_editingRectCorner >= 0) endRectCornerResize();
    if (m_isRotatingRect) endRectRotate();
    if (m_isDraggingImage) endImageDrag();
    if (m_editingImageCorner >= 0) endImageResize();
    if (m_isRotatingImage) endImageRotate();
    clearSelection();

    UndoEntry entry = std::move(m_undoStack.back());
    m_undoStack.pop_back();

    if (entry.kind == UndoEntry::Kind::AddStroke && !m_strokes.empty()) {
        Stroke removed = std::move(m_strokes.back());
        m_strokes.pop_back();
        const QRectF box = StrokeMath::paddedBoundsMm(removed).adjusted(-1.5, -1.5, 1.5, 1.5);
        if (m_strokes.empty()) {
            resetInkCache();
            m_inkCacheDirty = false;
        } else {
            eraseRegionFromCache(box);
        }
        UndoEntry redoEntry;
        redoEntry.kind = UndoEntry::Kind::AddStroke;
        redoEntry.stroke = std::move(removed);
        m_redoStack.push_back(std::move(redoEntry));
    } else if (entry.kind == UndoEntry::Kind::Snapshot) {
        UndoEntry redoEntry;
        redoEntry.kind = UndoEntry::Kind::Snapshot;
        redoEntry.snapshot = std::move(m_strokes);
        m_redoStack.push_back(std::move(redoEntry));
        m_strokes = std::move(entry.snapshot);
        resetInkCache();
    } else if (entry.kind == UndoEntry::Kind::PaperStyle) {
        UndoEntry redoEntry;
        redoEntry.kind = UndoEntry::Kind::PaperStyle;
        redoEntry.bgColor = m_paperBgColor;
        redoEntry.patternColor = m_patternColor;
        redoEntry.paperMode = m_paperMode;
        redoEntry.paperPattern = m_paperPattern;
        redoEntry.pageWidthMm = m_pageWidthMm;
        redoEntry.pageHeightMm = m_pageHeightMm;
        redoEntry.pageCount = m_pageCount;
        redoEntry.pageStyles = m_pageStyles;
        redoEntry.infiniteLock = m_infiniteLock;
        m_redoStack.push_back(std::move(redoEntry));
        applyPaperStyleEntry(entry);
    } else if (entry.kind == UndoEntry::Kind::PageEdit) {
        UndoEntry redoEntry;
        redoEntry.kind = UndoEntry::Kind::PageEdit;
        redoEntry.snapshot = std::move(m_strokes);
        redoEntry.images = std::move(m_images);
        for (CanvasImage& ci : redoEntry.images) {
            stripTransientImageCaches(ci);
        }
        redoEntry.pageCount = m_pageCount;
        redoEntry.pageStyles = m_pageStyles;
        m_redoStack.push_back(std::move(redoEntry));
        m_strokes = std::move(entry.snapshot);
        m_images = std::move(entry.images);
        m_pageCount = std::max(1, entry.pageCount);
        m_pageStyles = std::move(entry.pageStyles);
        clampPan();
        resetInkCache();
        emit pageCountChanged(m_pageCount);
        emit paperStyleChanged();
        update();
    } else if (entry.kind == UndoEntry::Kind::Images) {
        UndoEntry redoEntry;
        redoEntry.kind = UndoEntry::Kind::Images;
        redoEntry.images = std::move(m_images);
        for (CanvasImage& ci : redoEntry.images) {
            stripTransientImageCaches(ci);
        }
        m_redoStack.push_back(std::move(redoEntry));
        m_images = std::move(entry.images);
        update();
    }
    emitUndoRedoState();
    emit documentModified();
    showToast("Undo");
}

void Canvas::redo() {
    if (m_redoStack.empty()) {
        return;
    }
    if (m_isDraggingSelection) endSelectionDrag();
    if (m_isRotatingSelection) endSelectionRotate();
    if (m_scalingSelectionCorner >= 0) endSelectionScale();
    if (m_editingLineEndpoint >= 0) endLineEndpointEdit();
    if (m_editingRectCorner >= 0) endRectCornerResize();
    if (m_isRotatingRect) endRectRotate();
    if (m_isDraggingImage) endImageDrag();
    if (m_editingImageCorner >= 0) endImageResize();
    if (m_isRotatingImage) endImageRotate();
    clearSelection();

    UndoEntry entry = std::move(m_redoStack.back());
    m_redoStack.pop_back();

    if (entry.kind == UndoEntry::Kind::AddStroke) {
        stampStrokeToCache(entry.stroke);
        m_strokes.push_back(std::move(entry.stroke));
        UndoEntry undoEntry;
        undoEntry.kind = UndoEntry::Kind::AddStroke;
        m_undoStack.push_back(std::move(undoEntry));
    } else if (entry.kind == UndoEntry::Kind::Snapshot) {
        UndoEntry undoEntry;
        undoEntry.kind = UndoEntry::Kind::Snapshot;
        undoEntry.snapshot = std::move(m_strokes);
        m_undoStack.push_back(std::move(undoEntry));
        m_strokes = std::move(entry.snapshot);
        resetInkCache();
    } else if (entry.kind == UndoEntry::Kind::PaperStyle) {
        UndoEntry undoEntry;
        undoEntry.kind = UndoEntry::Kind::PaperStyle;
        undoEntry.bgColor = m_paperBgColor;
        undoEntry.patternColor = m_patternColor;
        undoEntry.paperMode = m_paperMode;
        undoEntry.paperPattern = m_paperPattern;
        undoEntry.pageWidthMm = m_pageWidthMm;
        undoEntry.pageHeightMm = m_pageHeightMm;
        undoEntry.pageCount = m_pageCount;
        undoEntry.pageStyles = m_pageStyles;
        undoEntry.infiniteLock = m_infiniteLock;
        m_undoStack.push_back(std::move(undoEntry));
        applyPaperStyleEntry(entry);
    } else if (entry.kind == UndoEntry::Kind::PageEdit) {
        UndoEntry undoEntry;
        undoEntry.kind = UndoEntry::Kind::PageEdit;
        undoEntry.snapshot = std::move(m_strokes);
        undoEntry.images = std::move(m_images);
        for (CanvasImage& ci : undoEntry.images) {
            stripTransientImageCaches(ci);
        }
        undoEntry.pageCount = m_pageCount;
        undoEntry.pageStyles = m_pageStyles;
        m_undoStack.push_back(std::move(undoEntry));
        m_strokes = std::move(entry.snapshot);
        m_images = std::move(entry.images);
        m_pageCount = std::max(1, entry.pageCount);
        m_pageStyles = std::move(entry.pageStyles);
        clampPan();
        resetInkCache();
        emit pageCountChanged(m_pageCount);
        emit paperStyleChanged();
        update();
    } else if (entry.kind == UndoEntry::Kind::Images) {
        UndoEntry undoEntry;
        undoEntry.kind = UndoEntry::Kind::Images;
        undoEntry.images = std::move(m_images);
        for (CanvasImage& ci : undoEntry.images) {
            stripTransientImageCaches(ci);
        }
        m_undoStack.push_back(std::move(undoEntry));
        m_images = std::move(entry.images);
        update();
    }
    emitUndoRedoState();
    emit documentModified();
    showToast("Redo");
}

// --- Camera & coordinates ---

void Canvas::computeView(QPointF& origin, qreal& ppm) const {
    constexpr qreal margin = 28.0;
    const qreal availW = std::max(1.0, width() - 2.0 * margin);
    const qreal availH = std::max(1.0, height() - 2.0 * margin);
    const qreal fitPpm = std::min(availW / m_pageWidthMm, availH / m_pageHeightMm);

    ppm = fitPpm * m_zoom;

    const QPointF screenCenter(width() * 0.5, height() * 0.5);
    const QPointF worldCenter(m_pageWidthMm * 0.5 + m_panMm.x(),
                              m_pageHeightMm * 0.5 + m_panMm.y());
    origin = screenCenter - worldCenter * ppm;
}

QRectF Canvas::visibleWorldRect(const QPointF& origin, qreal ppm) const {
    return QRectF((QPointF(0.0, 0.0) - origin) / ppm,
                  (QPointF(width(), height()) - origin) / ppm);
}

QPointF Canvas::homeWorldPoint() const {
    return (m_paperMode == PaperMode::HalfInfinite)
               ? QPointF(m_pageWidthMm * 0.5, 0.0)
               : QPointF(m_pageWidthMm * 0.5, m_pageHeightMm * 0.5);
}

qreal Canvas::halfInfiniteMinPanY(qreal ppm) const {
    // Tight 5 mm (1 grid square) breathing room so strokes align crisply with the top edge!
    return (height() * 0.5) / ppm - (m_pageHeightMm * 0.5 + kInfiniteBlockHeadroomMm);
}

void Canvas::clampPan() {
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    if (isFinitePageMode()) {
        // Tight, comfortable desk margin around A4 / Custom pages so you can zoom & inspect edges
        // without ever drifting off into endless grey void!
        constexpr qreal kFiniteDeskMarginMm = 26.0;
        const qreal halfW = (width() * 0.5) / ppm;
        const qreal halfH = (height() * 0.5) / ppm;
        const qreal totalH = m_pageCount * m_pageHeightMm + std::max(0, m_pageCount - 1) * kPageGapMm;

        const qreal minPanX = halfW - (m_pageWidthMm * 0.5 + kFiniteDeskMarginMm);
        const qreal maxPanX = (m_pageWidthMm * 0.5 + kFiniteDeskMarginMm) - halfW;
        m_panMm.setX(minPanX <= maxPanX ? std::clamp(m_panMm.x(), minPanX, maxPanX) : 0.0);

        const qreal minPanY = halfH - (m_pageHeightMm * 0.5 + kFiniteDeskMarginMm);
        const qreal maxPanY = (totalH + kFiniteDeskMarginMm) - m_pageHeightMm * 0.5 - halfH;
        if (minPanY <= maxPanY) {
            m_panMm.setY(std::clamp(m_panMm.y(), minPanY, maxPanY));
        } else {
            m_panMm.setY((totalH - m_pageHeightMm) * 0.5);
        }
        return;
    }

    if (!isInfiniteMode()) {
        return;
    }
    const bool lockTop = (m_paperMode == PaperMode::HalfInfinite) || m_infiniteLock.blockTop;
    const bool lockBottom = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockBottom;
    const bool lockLeft = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockLeft;
    const bool lockRight = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockRight;

    if (!lockTop && !lockBottom && !lockLeft && !lockRight) {
        return;
    }

    const qreal kHeadroomMm = kInfiniteBlockHeadroomMm;

    // Vertical clamping (Top / Bottom)
    const qreal minPanY = (height() * 0.5) / ppm - (m_pageHeightMm * 0.5 + kHeadroomMm);
    const qreal maxPanY = (m_pageHeightMm * 0.5 + kHeadroomMm) - (height() * 0.5) / ppm;
    if (lockTop && lockBottom) {
        m_panMm.setY(minPanY <= maxPanY ? std::clamp(m_panMm.y(), minPanY, maxPanY) : 0.0);
    } else if (lockTop) {
        if (m_panMm.y() < minPanY) {
            m_panMm.setY(minPanY);
        }
    } else if (lockBottom) {
        if (m_panMm.y() > maxPanY) {
            m_panMm.setY(maxPanY);
        }
    }

    // Horizontal clamping (Left / Right)
    const qreal minPanX = (width() * 0.5) / ppm - (m_pageWidthMm * 0.5 + kHeadroomMm);
    const qreal maxPanX = (m_pageWidthMm * 0.5 + kHeadroomMm) - (width() * 0.5) / ppm;
    if (lockLeft && lockRight) {
        m_panMm.setX(minPanX <= maxPanX ? std::clamp(m_panMm.x(), minPanX, maxPanX) : 0.0);
    } else if (lockLeft) {
        if (m_panMm.x() < minPanX) {
            m_panMm.setX(minPanX);
        }
    } else if (lockRight) {
        if (m_panMm.x() > maxPanX) {
            m_panMm.setX(maxPanX);
        }
    }
}

QPointF Canvas::screenToWorld(const QPointF& screenPos) const {
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    return (screenPos - origin) / ppm;
}

void Canvas::applyBlockedZoomOutAlignment(qreal oldZoom, qreal newZoom) {
    if (!m_zoomOutAlignEnabled || newZoom >= oldZoom || !isInfiniteMode()) {
        return;
    }
    const bool lockTop = (m_paperMode == PaperMode::HalfInfinite) || m_infiniteLock.blockTop;
    const bool lockBottom = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockBottom;
    const bool lockLeft = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockLeft;
    const bool lockRight = (m_paperMode == PaperMode::Infinite) && m_infiniteLock.blockRight;

    if (!lockTop && !lockBottom && !lockLeft && !lockRight) {
        return;
    }

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    const qreal kHeadroomMm = kInfiniteBlockHeadroomMm;
    const qreal zoomRatio = newZoom / std::max(1e-6, oldZoom);
    const qreal power = 0.7 + std::clamp(m_zoomOutAlignStrength, 0.0, 1.0) * 2.8;
    const qreal decay = std::pow(zoomRatio, power);
    const qreal halfW = (width() * 0.5) / ppm;
    const qreal halfH = (height() * 0.5) / ppm;

    const bool doHoriz = (m_zoomOutAlignMode == ZoomOutAlignMode::HorizontalOnly ||
                          m_zoomOutAlignMode == ZoomOutAlignMode::SmartNearEdge ||
                          m_zoomOutAlignMode == ZoomOutAlignMode::BothAxes);
    const bool doVert = (m_zoomOutAlignMode == ZoomOutAlignMode::VerticalOnly ||
                         m_zoomOutAlignMode == ZoomOutAlignMode::SmartNearEdge ||
                         m_zoomOutAlignMode == ZoomOutAlignMode::BothAxes);

    // Horizontal alignment: snaps toward Left/Right blocked wall, or smoothly centers L/R when
    // both walls are free or both walls are blocked (never dragging you back to the top!).
    if (doHoriz) {
        if (lockLeft && !lockRight) {
            const qreal curLeft = (m_pageWidthMm * 0.5 + m_panMm.x()) - halfW;
            const qreal gap = std::max(0.0, curLeft - (-kHeadroomMm));
            const qreal newLeft = -kHeadroomMm + gap * decay;
            m_panMm.setX((newLeft + halfW) - m_pageWidthMm * 0.5);
        } else if (lockRight && !lockLeft) {
            const qreal curRight = (m_pageWidthMm * 0.5 + m_panMm.x()) + halfW;
            const qreal gap = std::max(0.0, (m_pageWidthMm + kHeadroomMm) - curRight);
            const qreal newRight = (m_pageWidthMm + kHeadroomMm) - gap * decay;
            m_panMm.setX((newRight - halfW) - m_pageWidthMm * 0.5);
        } else {
            m_panMm.setX(m_panMm.x() * decay);
        }
    }

    // Vertical alignment: disabled in HorizontalOnly (default), edge-proximity gated in SmartNearEdge,
    // or full pull in BothAxes / VerticalOnly.
    if (doVert) {
        const bool smart = (m_zoomOutAlignMode == ZoomOutAlignMode::SmartNearEdge);
        const qreal nearThresholdMm = halfH * 1.4;
        if (lockTop && !lockBottom) {
            const qreal curTop = (m_pageHeightMm * 0.5 + m_panMm.y()) - halfH;
            const qreal gap = std::max(0.0, curTop - (-kHeadroomMm));
            if (!smart || gap <= nearThresholdMm) {
                const qreal newTop = -kHeadroomMm + gap * decay;
                m_panMm.setY((newTop + halfH) - m_pageHeightMm * 0.5);
            }
        } else if (lockBottom && !lockTop) {
            const qreal curBottom = (m_pageHeightMm * 0.5 + m_panMm.y()) + halfH;
            const qreal gap = std::max(0.0, (m_pageHeightMm + kHeadroomMm) - curBottom);
            if (!smart || gap <= nearThresholdMm) {
                const qreal newBottom = (m_pageHeightMm + kHeadroomMm) - gap * decay;
                m_panMm.setY((newBottom - halfH) - m_pageHeightMm * 0.5);
            }
        } else if (lockTop && lockBottom) {
            m_panMm.setY(m_panMm.y() * decay);
        }
    }
}

void Canvas::zoomAround(const QPointF& anchorScreen, qreal factor) {
    if (m_zoomLocked) {
        return;
    }
    const qreal oldZoom = m_zoom;
    const qreal newZoom = std::clamp(m_zoom * factor, kMinZoom, kMaxZoom);
    if (std::abs(newZoom - oldZoom) < 1e-6) {
        return;
    }

    QPointF oldOrigin;
    qreal oldPpm = 1.0;
    computeView(oldOrigin, oldPpm);
    const QPointF anchorWorld = (anchorScreen - oldOrigin) / oldPpm;

    m_zoom = newZoom;

    QPointF newOrigin;
    qreal newPpm = 1.0;
    computeView(newOrigin, newPpm);
    const QPointF screenCenter(width() * 0.5, height() * 0.5);
    const QPointF newWorldCenter = anchorWorld + (screenCenter - anchorScreen) / newPpm;
    m_panMm = newWorldCenter - QPointF(m_pageWidthMm * 0.5, m_pageHeightMm * 0.5);

    if (newZoom < oldZoom) {
        applyBlockedZoomOutAlignment(oldZoom, newZoom);
    }

    clampPan();
    emit zoomChanged(m_zoom);
}

void Canvas::scheduleSharpRebuild() {
    m_isNavigating = true;
    m_sharpTimer.start();
    update();
}

void Canvas::syncInertiaInterval() {
    qreal hz = 60.0;
    if (QScreen* scr = screen()) {
        if (scr->refreshRate() >= 45.0) {
            hz = std::clamp(scr->refreshRate(), 60.0, 120.0);
        }
    }
    const int intervalMs = std::clamp(static_cast<int>(std::round(1000.0 / hz)), 8, 16);
    if (m_inertiaTimer.interval() != intervalMs) {
        m_inertiaTimer.setInterval(intervalMs);
    }
}

void Canvas::stopInertia(bool rebuildIfNeeded) {
    const bool wasActive = m_inertiaTimer.isActive();
    m_inertiaTimer.stop();
    m_panVelocityPxPerSec = QPointF(0.0, 0.0);

    if (wasActive && rebuildIfNeeded) {
        m_sharpTimer.stop();
        m_isNavigating = false;
        update();
    }
}

// --- Offscreen pixel-locked ink cache ---

void Canvas::resetInkCache() {
    m_inkCache = QPixmap();
    m_inkCacheWorldMm = QRectF();
    m_inkCacheContentMm = QRectF();
    m_inkCacheDirty = true;
    m_replayCacheDirty = true;
}

void Canvas::clearReplayCaches() {
    m_replayBaseCache = QPixmap();
    m_replayRevealCache = QPixmap();
    m_replayCacheClipId.clear();
    m_replayCacheSize = QSize();
    m_replayCacheDpr = 0.0;
    m_replayCachePpm = 0.0;
    m_replayCacheDirty = true;
    m_replayClipStrokeIndices.clear();
    m_replayStampedCursor = 0;
    m_replayRevealWatermarkMs = -1;
}

void Canvas::ensureReplayCaches(const QPointF& origin, qreal ppm, qreal dpr, const QRectF& visWorld) {
    const bool needFullRebuild =
        m_replayCacheDirty ||
        m_replayBaseCache.isNull() ||
        m_replayRevealCache.isNull() ||
        m_replayCacheClipId != m_audioReplayClipId ||
        m_replayCacheSize != size() ||
        std::abs(m_replayCacheDpr - dpr) > 1e-4 ||
        std::abs(m_replayCachePpm - ppm) > 1e-4 ||
        std::hypot(m_replayCacheOrigin.x() - origin.x(), m_replayCacheOrigin.y() - origin.y()) > 0.05;

    auto strokeEndMs = [](const Stroke& s) -> qint64 {
        const qint64 sStart = (s.audioStartMs >= 0) ? s.audioStartMs : 0;
        return (s.audioEndMs >= sStart) ? s.audioEndMs : sStart;
    };

    if (needFullRebuild) {
        const int wPx = std::max(1, qRound(width() * dpr));
        const int hPx = std::max(1, qRound(height() * dpr));

        if (m_replayBaseCache.size() != QSize(wPx, hPx) ||
            std::abs(m_replayBaseCache.devicePixelRatio() - dpr) > 1e-4) {
            m_replayBaseCache = QPixmap(wPx, hPx);
            m_replayBaseCache.setDevicePixelRatio(dpr);
        }
        if (m_replayRevealCache.size() != QSize(wPx, hPx) ||
            std::abs(m_replayRevealCache.devicePixelRatio() - dpr) > 1e-4) {
            m_replayRevealCache = QPixmap(wPx, hPx);
            m_replayRevealCache.setDevicePixelRatio(dpr);
        }

        m_replayBaseCache.fill(Qt::transparent);
        m_replayRevealCache.fill(Qt::transparent);

        m_replayClipStrokeIndices.clear();
        m_replayClipStrokeIndices.reserve(m_strokes.size());

        {
            QPainter p(&m_replayBaseCache);
            p.setRenderHint(QPainter::Antialiasing, true);
            CanvasRenderer::applyClipForPaperMode(p, m_paperMode, origin, ppm,
                                                  m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);

            // Two-pass base layer: ALL Markers underneath, ALL Pen ink on top.
            // Strokes belonging to the active audio clip render as 16% faint ghosts here,
            // while non-clip strokes render at 100% opacity once and stay cached!
            for (int pass = 0; pass < 2; ++pass) {
                const bool wantHighlighter = (pass == 0);
                for (size_t i = 0; i < m_strokes.size(); ++i) {
                    const Stroke& s = m_strokes[i];
                    const bool isHL = (s.penType == PenType::Highlighter);
                    if (isHL != wantHighlighter) continue;
                    if (!visWorld.intersects(StrokeMath::paddedBoundsMm(s))) continue;

                    if (s.audioRecordingId == m_audioReplayClipId) {
                        m_replayClipStrokeIndices.push_back(i);
                        p.setOpacity(0.16);
                        CanvasRenderer::drawStroke(p, s, origin, ppm);
                        p.setOpacity(1.0);
                    } else {
                        CanvasRenderer::drawStroke(p, s, origin, ppm);
                    }
                }
            }
        }

        // Sort visible clip strokes by completion timestamp so forward playback stamps O(1)!
        std::sort(m_replayClipStrokeIndices.begin(), m_replayClipStrokeIndices.end(),
                  [&](size_t a, size_t b) {
                      const qint64 ea = strokeEndMs(m_strokes[a]);
                      const qint64 eb = strokeEndMs(m_strokes[b]);
                      if (ea != eb) return ea < eb;
                      const bool ha = (m_strokes[a].penType == PenType::Highlighter);
                      const bool hb = (m_strokes[b].penType == PenType::Highlighter);
                      if (ha != hb) return ha;
                      return a < b;
                  });

        m_replayCacheClipId = m_audioReplayClipId;
        m_replayCacheSize = size();
        m_replayCacheDpr = dpr;
        m_replayCacheOrigin = origin;
        m_replayCachePpm = ppm;
        m_replayCacheDirty = false;
        m_replayStampedCursor = 0;
        m_replayRevealWatermarkMs = -1;
    }

    // If the user scrubbed backward, reset the incremental reveal layer cleanly.
    if (m_audioReplayPosMs < m_replayRevealWatermarkMs) {
        m_replayRevealCache.fill(Qt::transparent);
        m_replayStampedCursor = 0;
    }

    // Incrementally stamp only newly completed strokes into m_replayRevealCache (O(1) per frame!).
    size_t newlyCompleteEnd = m_replayStampedCursor;
    while (newlyCompleteEnd < m_replayClipStrokeIndices.size()) {
        const Stroke& s = m_strokes[m_replayClipStrokeIndices[newlyCompleteEnd]];
        if (strokeEndMs(s) <= m_audioReplayPosMs) {
            ++newlyCompleteEnd;
        } else {
            break;
        }
    }

    if (newlyCompleteEnd > m_replayStampedCursor) {
        QPainter p(&m_replayRevealCache);
        p.setRenderHint(QPainter::Antialiasing, true);
        CanvasRenderer::applyClipForPaperMode(p, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
        for (size_t k = m_replayStampedCursor; k < newlyCompleteEnd; ++k) {
            const Stroke& s = m_strokes[m_replayClipStrokeIndices[k]];
            if (s.penType == PenType::Highlighter) {
                p.setCompositionMode(QPainter::CompositionMode_DestinationOver);
            } else {
                p.setCompositionMode(QPainter::CompositionMode_SourceOver);
            }
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
        m_replayStampedCursor = newlyCompleteEnd;
    }
    m_replayRevealWatermarkMs = m_audioReplayPosMs;
}

QRectF Canvas::audioPinScreenRect(const AudioPin& pin, const QPointF& origin, qreal ppm,
                                  QRectF* outRemoveBtn) const {
    const qreal scale = std::clamp(ppm / 3.5, 0.85, 1.25);
    const qreal h = 30.0 * scale;
    const QString lbl = pin.label.isEmpty() ? QString("Audio") : pin.label;
    const qreal w = std::clamp((116.0 + std::min<int>(lbl.size(), 14) * 5.2) * scale,
                               136.0 * scale, 194.0 * scale);
    const QPointF centerPx = origin + pin.posMm * ppm;
    const QRectF pill(centerPx.x() - w * 0.5, centerPx.y() - h * 0.5, w, h);
    if (outRemoveBtn) {
        const qreal rmD = 18.0 * scale;
        *outRemoveBtn = QRectF(pill.right() - rmD - 5.0 * scale,
                               pill.center().y() - rmD * 0.5, rmD, rmD);
    }
    return pill;
}

int Canvas::hitTestAudioPin(const QPointF& screenPos, bool& hitRemoveBtn) const {
    hitRemoveBtn = false;
    if (m_audioPins.empty()) {
        return -1;
    }
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    for (int i = static_cast<int>(m_audioPins.size()) - 1; i >= 0; --i) {
        QRectF rmRect;
        const QRectF pill = audioPinScreenRect(m_audioPins[static_cast<size_t>(i)], origin, ppm, &rmRect);
        if (rmRect.adjusted(-4.0, -4.0, 4.0, 4.0).contains(screenPos)) {
            hitRemoveBtn = true;
            return i;
        }
        if (pill.adjusted(-4.0, -4.0, 4.0, 4.0).contains(screenPos)) {
            return i;
        }
    }
    return -1;
}

void Canvas::drawAudioPins(QPainter& painter, const QPointF& origin, qreal ppm) const {
    if (m_audioPins.empty()) {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal scale = std::clamp(ppm / 3.5, 0.85, 1.25);
    const QRectF viewRect(-40.0, -40.0, width() + 80.0, height() + 80.0);

    for (int i = 0; i < static_cast<int>(m_audioPins.size()); ++i) {
        const AudioPin& pin = m_audioPins[static_cast<size_t>(i)];
        QRectF rmRect;
        const QRectF pill = audioPinScreenRect(pin, origin, ppm, &rmRect);
        if (!viewRect.intersects(pill)) {
            continue;
        }

        const bool isActive = m_audioReplayActive && (m_audioReplayClipId == pin.clipId);
        const bool isPlaying = isActive && m_audioReplayPlaying;
        const bool isDragging = (m_draggingAudioPinIndex == i && m_audioPinMoved);
        const qreal radius = pill.height() * 0.5;

        // Soft floating drop shadow.
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(15, 23, 42, isDragging ? 42 : 24));
        painter.drawRoundedRect(pill.translated(0.0, isDragging ? 3.5 : 2.0), radius, radius);

        // Main frosted sticker capsule.
        painter.setBrush(isActive ? QColor(239, 246, 255, 248) : QColor(255, 255, 255, 244));
        painter.setPen(QPen(isActive ? QColor("#2563EB") : QColor("#CBD5E1"),
                            isActive ? 1.8 : 1.15));
        painter.drawRoundedRect(pill, radius, radius);

        // Circular Play / Pause button on the left.
        const qreal btnD = 22.0 * scale;
        const QRectF playCircle(pill.left() + 4.0 * scale,
                                pill.center().y() - btnD * 0.5, btnD, btnD);
        painter.setPen(Qt::NoPen);
        painter.setBrush(isPlaying ? QColor("#1D4ED8") : QColor("#2563EB"));
        painter.drawEllipse(playCircle);

        const QPointF pc = playCircle.center();
        painter.setBrush(Qt::white);
        if (isPlaying) {
            const qreal bw = 2.2 * scale;
            const qreal bh = 7.6 * scale;
            const qreal gap = 1.6 * scale;
            painter.drawRoundedRect(QRectF(pc.x() - gap - bw, pc.y() - bh * 0.5, bw, bh), 1.0, 1.0);
            painter.drawRoundedRect(QRectF(pc.x() + gap, pc.y() - bh * 0.5, bw, bh), 1.0, 1.0);
        } else {
            QPolygonF tri;
            tri << QPointF(pc.x() - 2.6 * scale, pc.y() - 4.4 * scale)
                << QPointF(pc.x() - 2.6 * scale, pc.y() + 4.4 * scale)
                << QPointF(pc.x() + 4.4 * scale, pc.y());
            painter.drawPolygon(tri);
        }

        // Crisp 4-bar mini waveform icon.
        const qreal wfX = playCircle.right() + 6.0 * scale;
        const qreal wfHeights[4] = {4.5, 9.5, 6.5, 11.0};
        painter.setPen(QPen(isActive ? QColor("#3B82F6") : QColor("#94A3B8"),
                            1.6 * scale, Qt::SolidLine, Qt::RoundCap));
        for (int b = 0; b < 4; ++b) {
            const qreal bx = wfX + b * 3.1 * scale;
            const qreal hh = wfHeights[b] * 0.5 * scale;
            painter.drawLine(QPointF(bx, pill.center().y() - hh),
                             QPointF(bx, pill.center().y() + hh));
        }

        // Sticker title + formatted duration.
        const qreal textLeft = wfX + 14.0 * scale;
        const qreal textRight = rmRect.left() - 4.0 * scale;
        if (textRight > textLeft + 14.0) {
            QFont titleFont = painter.font();
            titleFont.setPixelSize(std::max(9, qRound(10.5 * scale)));
            titleFont.setBold(true);
            painter.setFont(titleFont);
            const QFontMetricsF fm(titleFont);

            const qint64 secs = std::max<qint64>(0, pin.durationMs / 1000);
            const QString durText = QString("%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QChar('0'));
            const qreal durW = (pin.durationMs > 0) ? (fm.horizontalAdvance(durText) + 4.0 * scale) : 0.0;

            const qreal lblW = std::max(10.0, textRight - textLeft - durW);
            const QString elided = fm.elidedText(pin.label.isEmpty() ? QString("Audio") : pin.label,
                                                 Qt::ElideRight, lblW);
            painter.setPen(isActive ? QColor("#1E3A8A") : QColor("#0F172A"));
            painter.drawText(QRectF(textLeft, pill.top(), lblW, pill.height()),
                             Qt::AlignVCenter | Qt::AlignLeft, elided);

            if (pin.durationMs > 0 && durW > 0.0) {
                QFont durFont = titleFont;
                durFont.setBold(false);
                durFont.setPixelSize(std::max(8, qRound(9.5 * scale)));
                painter.setFont(durFont);
                painter.setPen(QColor("#64748B"));
                painter.drawText(QRectF(textRight - durW, pill.top(), durW, pill.height()),
                                 Qt::AlignVCenter | Qt::AlignRight, durText);
            }
        }

        // Subtle circular '×' button to unstick from page (audio recording itself stays intact!).
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(226, 232, 240, 175));
        painter.drawEllipse(rmRect);
        const QPointF rc = rmRect.center();
        const qreal cr = 3.1 * scale;
        painter.setPen(QPen(QColor("#64748B"), 1.35 * scale, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(rc.x() - cr, rc.y() - cr), QPointF(rc.x() + cr, rc.y() + cr));
        painter.drawLine(QPointF(rc.x() + cr, rc.y() - cr), QPointF(rc.x() - cr, rc.y() + cr));
    }

    painter.restore();
}

void Canvas::rebuildInkCache(const QPointF& origin, qreal ppm) {
    const qreal dpr = devicePixelRatioF();
    const QRectF visWorld = visibleWorldRect(origin, ppm);

    qreal padX = visWorld.width() * kCacheOverscanFraction;
    qreal padY = visWorld.height() * kCacheOverscanFraction;

    const qreal maxLogicalW = kMaxCacheDimPx / dpr;
    const qreal maxLogicalH = kMaxCacheDimPx / dpr;
    padX = std::min(padX, std::max(0.0, (maxLogicalW / ppm - visWorld.width()) * 0.5));
    padY = std::min(padY, std::max(0.0, (maxLogicalH / ppm - visWorld.height()) * 0.5));

    // Bias overscan 70% ahead in the active pan direction so continuous scrolling
    // travels much farther before needing another cache step.
    qreal padLeft = padX;
    qreal padRight = padX;
    if (std::abs(m_lastPanDeltaMm.x()) > 1e-3) {
        if (m_lastPanDeltaMm.x() > 0.0) {
            padLeft = padX * 0.55;
            padRight = padX * 1.45;
        } else {
            padLeft = padX * 1.45;
            padRight = padX * 0.55;
        }
    }
    qreal padTop = padY;
    qreal padBottom = padY;
    if (std::abs(m_lastPanDeltaMm.y()) > 1e-3) {
        if (m_lastPanDeltaMm.y() > 0.0) {
            padTop = padY * 0.55;
            padBottom = padY * 1.45;
        } else {
            padTop = padY * 1.45;
            padBottom = padY * 0.55;
        }
    }

    const QRectF rawCacheWorld = visWorld.adjusted(-padLeft, -padTop, padRight, padBottom);

    // Snap cache origin to exact physical pixels -> ZERO sub-pixel shift on pen-up!
    const qreal cacheLeftLogical = std::floor((origin.x() + rawCacheWorld.left() * ppm) * dpr) / dpr;
    const qreal cacheTopLogical = std::floor((origin.y() + rawCacheWorld.top() * ppm) * dpr) / dpr;
    qreal alignedWorldLeft = (cacheLeftLogical - origin.x()) / ppm;
    qreal alignedWorldTop = (cacheTopLogical - origin.y()) / ppm;

    int wPx = std::max(1, static_cast<int>(std::ceil((rawCacheWorld.right() - alignedWorldLeft) * ppm * dpr)));
    int hPx = std::max(1, static_cast<int>(std::ceil((rawCacheWorld.bottom() - alignedWorldTop) * ppm * dpr)));
    wPx = std::min(wPx, static_cast<int>(kMaxCacheDimPx));
    hPx = std::min(hPx, static_cast<int>(kMaxCacheDimPx));

    // FAST IN-PLACE INCREMENTAL SCROLL PATH:
    // When panning past the cache edge at the same zoom & DPR, shift the already-rendered
    // ink pixmap IN-PLACE via QPixmap::scroll (zero RAM spike, < 1 ms memmove!) and ONLY
    // rasterize strokes intersecting the newly exposed thin strip(s)!
    const bool sameScaleAndDpr =
        !m_inkCacheDirty && !m_inkCache.isNull() &&
        std::abs(ppm - m_inkCachePpm) / std::max(1e-6, m_inkCachePpm) < 1e-4 &&
        std::abs(m_inkCache.devicePixelRatio() - dpr) < 1e-4;

    if (sameScaleAndDpr &&
        std::abs(m_inkCache.width() - wPx) <= 4 &&
        std::abs(m_inkCache.height() - hPx) <= 4) {
        const int cw = m_inkCache.width();
        const int ch = m_inkCache.height();
        const qreal scale = ppm * dpr;
        const int shiftXPx = qRound((m_inkCacheWorldMm.left() - alignedWorldLeft) * scale);
        const int shiftYPx = qRound((m_inkCacheWorldMm.top() - alignedWorldTop) * scale);
        const qreal overlapW = static_cast<qreal>(cw - std::abs(shiftXPx));
        const qreal overlapH = static_cast<qreal>(ch - std::abs(shiftYPx));

        if ((shiftXPx != 0 || shiftYPx != 0) && overlapW > 0.0 && overlapH > 0.0 &&
            (overlapW * overlapH) >= 0.35 * static_cast<qreal>(cw) * static_cast<qreal>(ch)) {
            // Preserve exact physical pixel grid from previous cache -> zero drift forever!
            const qreal snappedLeft = m_inkCacheWorldMm.left() - shiftXPx / scale;
            const qreal snappedTop = m_inkCacheWorldMm.top() - shiftYPx / scale;
            const QRectF cacheWorld(snappedLeft, snappedTop, cw / scale, ch / scale);

            if (cacheWorld.contains(visWorld)) {
                QRegion exposedPhys;
                m_inkCache.scroll(shiftXPx, shiftYPx, m_inkCache.rect(), &exposedPhys);

                // Single pass over m_strokes: compute contentBounds AND collect ONLY exposed strokes!
                std::vector<QRectF> stripWorlds;
                std::vector<QRectF> stripLogicals;
                for (const QRect& rPhys : exposedPhys) {
                    if (rPhys.isEmpty()) continue;
                    stripLogicals.emplace_back(rPhys.x() / dpr, rPhys.y() / dpr,
                                               rPhys.width() / dpr, rPhys.height() / dpr);
                    stripWorlds.emplace_back(
                        cacheWorld.left() + (rPhys.x() - 1) / scale,
                        cacheWorld.top() + (rPhys.y() - 1) / scale,
                        (rPhys.width() + 2) / scale,
                        (rPhys.height() + 2) / scale);
                }

                QRectF contentBounds;
                std::vector<size_t> expMarkers;
                std::vector<size_t> expPens;
                for (size_t i = 0; i < m_strokes.size(); ++i) {
                    const QRectF b = StrokeMath::paddedBoundsMm(m_strokes[i]);
                    if (!cacheWorld.intersects(b)) continue;
                    contentBounds = contentBounds.isEmpty() ? b : contentBounds.united(b);
                    bool hitsStrip = false;
                    for (const QRectF& sw : stripWorlds) {
                        if (sw.intersects(b)) {
                            hitsStrip = true;
                            break;
                        }
                    }
                    if (hitsStrip) {
                        if (m_strokes[i].penType == PenType::Highlighter) {
                            expMarkers.push_back(i);
                        } else {
                            expPens.push_back(i);
                        }
                    }
                }

                if (contentBounds.isEmpty()) {
                    m_inkCache = QPixmap();
                    m_inkCacheWorldMm = cacheWorld;
                    m_inkCacheContentMm = QRectF();
                    m_inkCachePpm = ppm;
                    m_inkCacheDirty = false;
                    return;
                }

                const QPointF cacheOrigin = -cacheWorld.topLeft() * ppm;
                QPainter painter(&m_inkCache);
                painter.setRenderHint(QPainter::Antialiasing, true);

                // Clear ONLY the thin exposed edge strip(s)
                painter.setCompositionMode(QPainter::CompositionMode_Clear);
                for (const QRectF& rLog : stripLogicals) {
                    painter.fillRect(rLog, Qt::transparent);
                }
                painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

                if (!expMarkers.empty() || !expPens.empty()) {
                    QRegion logicalClip;
                    for (const QRectF& rLog : stripLogicals) {
                        logicalClip += QRect(
                            static_cast<int>(std::floor(rLog.left())),
                            static_cast<int>(std::floor(rLog.top())),
                            static_cast<int>(std::ceil(rLog.right())) - static_cast<int>(std::floor(rLog.left())) + 1,
                            static_cast<int>(std::ceil(rLog.bottom())) - static_cast<int>(std::floor(rLog.top())) + 1);
                    }
                    CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, cacheOrigin, ppm,
                                                          m_pageWidthMm, m_pageHeightMm,
                                                          m_infiniteLock, m_pageCount);
                    painter.setClipRegion(logicalClip, Qt::IntersectClip);

                    for (size_t idx : expMarkers) {
                        CanvasRenderer::drawStroke(painter, m_strokes[idx], cacheOrigin, ppm);
                    }
                    for (size_t idx : expPens) {
                        CanvasRenderer::drawStroke(painter, m_strokes[idx], cacheOrigin, ppm);
                    }
                }

                m_inkCacheWorldMm = cacheWorld;
                m_inkCacheContentMm = contentBounds.intersected(cacheWorld);
                m_inkCachePpm = ppm;
                m_inkCacheDirty = false;
                return;
            }
        }
    }

    const QRectF cacheWorld(alignedWorldLeft, alignedWorldTop,
                            wPx / (ppm * dpr), hPx / (ppm * dpr));

    // Single pass over m_strokes to compute contentBounds AND collect visible Markers & Pens!
    QRectF contentBounds;
    std::vector<size_t> visMarkers;
    std::vector<size_t> visPens;
    for (size_t i = 0; i < m_strokes.size(); ++i) {
        const QRectF b = StrokeMath::paddedBoundsMm(m_strokes[i]);
        if (cacheWorld.intersects(b)) {
            contentBounds = contentBounds.isEmpty() ? b : contentBounds.united(b);
            if (m_strokes[i].penType == PenType::Highlighter) {
                visMarkers.push_back(i);
            } else {
                visPens.push_back(i);
            }
        }
    }

    if (contentBounds.isEmpty()) {
        m_inkCache = QPixmap();
        m_inkCacheWorldMm = cacheWorld;
        m_inkCacheContentMm = QRectF();
        m_inkCachePpm = ppm;
        m_inkCacheDirty = false;
        return;
    }

    if (m_inkCache.size() != QSize(wPx, hPx) ||
        std::abs(m_inkCache.devicePixelRatio() - dpr) > 1e-4) {
        m_inkCache = QPixmap(wPx, hPx);
        m_inkCache.setDevicePixelRatio(dpr);
    }

    m_inkCache.fill(Qt::transparent);

    const QPointF cacheOrigin = -cacheWorld.topLeft() * ppm;
    QPainter painter(&m_inkCache);
    painter.setRenderHint(QPainter::Antialiasing, true);
    CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, cacheOrigin, ppm,
                                          m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);

    // Two-pass layering: ALL Markers strictly on the bottom layer, ALL Pen ink crisp on top!
    for (size_t idx : visMarkers) {
        CanvasRenderer::drawStroke(painter, m_strokes[idx], cacheOrigin, ppm);
    }
    for (size_t idx : visPens) {
        CanvasRenderer::drawStroke(painter, m_strokes[idx], cacheOrigin, ppm);
    }

    m_inkCacheWorldMm = cacheWorld;
    m_inkCacheContentMm = contentBounds.intersected(cacheWorld);
    m_inkCachePpm = ppm;
    m_inkCacheDirty = false;
}

void Canvas::stampStrokeToCache(const Stroke& stroke) {
    m_replayCacheDirty = true;
    const QRectF bounds = StrokeMath::paddedBoundsMm(stroke);
    if (m_inkCacheDirty || m_isNavigating || m_inkCache.isNull() ||
        !m_inkCacheWorldMm.contains(bounds)) {
        m_inkCacheDirty = true;
        return;
    }

    const QPointF cacheOrigin = -m_inkCacheWorldMm.topLeft() * m_inkCachePpm;
    QPainter painter(&m_inkCache);
    painter.setRenderHint(QPainter::Antialiasing, true);
    CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, cacheOrigin, m_inkCachePpm,
                                          m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
    // Markers paint BEHIND existing opaque pen ink via DestinationOver -> 100% O(1),
    // leaving pen saturation & opacity completely untouched!
    if (stroke.penType == PenType::Highlighter) {
        painter.setCompositionMode(QPainter::CompositionMode_DestinationOver);
    }
    CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
    m_inkCacheContentMm = m_inkCacheContentMm.isEmpty()
                              ? bounds.intersected(m_inkCacheWorldMm)
                              : m_inkCacheContentMm.united(bounds).intersected(m_inkCacheWorldMm);
}

void Canvas::eraseRegionFromCache(const QRectF& erasedWorldMm) {
    m_replayCacheDirty = true;
    if (m_inkCacheDirty || m_isNavigating || m_inkCache.isNull() ||
        !m_inkCacheWorldMm.contains(erasedWorldMm)) {
        m_inkCacheDirty = true;
        return;
    }

    const QPointF cacheOrigin = -m_inkCacheWorldMm.topLeft() * m_inkCachePpm;
    const QRectF clipPx(cacheOrigin + erasedWorldMm.topLeft() * m_inkCachePpm,
                        QSizeF(erasedWorldMm.width() * m_inkCachePpm,
                               erasedWorldMm.height() * m_inkCachePpm));

    QPainter painter(&m_inkCache);
    painter.setRenderHint(QPainter::Antialiasing, true);
    CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, cacheOrigin, m_inkCachePpm,
                                          m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
    painter.setClipRect(clipPx, Qt::IntersectClip);

    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.fillRect(clipPx, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    // Two-pass redraw: Markers underneath, Pen ink on top.
    for (const Stroke& stroke : m_strokes) {
        if (stroke.penType != PenType::Highlighter ||
            !erasedWorldMm.intersects(StrokeMath::paddedBoundsMm(stroke))) {
            continue;
        }
        CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
    }
    for (const Stroke& stroke : m_strokes) {
        if (stroke.penType == PenType::Highlighter ||
            !erasedWorldMm.intersects(StrokeMath::paddedBoundsMm(stroke))) {
            continue;
        }
        CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
    }
}

// --- Paint & Resize ---

void Canvas::paintEvent(QPaintEvent* event) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    const QRect paintRect =
        (event && !event->rect().isEmpty()) ? event->rect().intersected(rect()) : rect();
    const QRectF visWorld = visibleWorldRect(origin, ppm);
    const QRectF paintWorld(
        (QPointF(paintRect.left(), paintRect.top()) - origin) / ppm,
        (QPointF(paintRect.right() + 1, paintRect.bottom() + 1) - origin) / ppm);

    CanvasRenderer::drawPaperBackground(painter, paintRect, m_paperMode, m_paperPattern,
                                        origin, ppm, m_zoom, m_pageWidthMm, m_pageHeightMm,
                                        homeWorldPoint(), m_paperBgColor, m_patternColor,
                                        m_pageCount, m_pageStyles);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal dpr = devicePixelRatioF();
    const bool dprChanged =
        !m_inkCache.isNull() && std::abs(m_inkCache.devicePixelRatio() - dpr) > 1e-4;
    const bool escapedCache = !m_inkCacheWorldMm.contains(visWorld);
    const qreal zoomRatio = (m_inkCachePpm > 1e-6) ? (ppm / m_inkCachePpm) : 1.0;
    const bool extremeZoomChange = (zoomRatio > 2.0 || zoomRatio < 0.5);
    const bool sharpZoomMismatch = std::abs(zoomRatio - 1.0) > 0.01;

    const bool needRebuild =
        m_inkCacheDirty || (m_inkCache.isNull() && !m_inkCacheContentMm.isEmpty()) ||
        dprChanged || escapedCache || extremeZoomChange || (!m_isNavigating && sharpZoomMismatch);

    const bool replayMode = !m_strokes.empty() && m_audioReplayActive && !m_audioReplayClipId.isEmpty();
    if (!replayMode) {
        if (needRebuild && !m_strokes.empty()) {
            rebuildInkCache(origin, ppm);
        } else if (m_inkCacheDirty && m_strokes.empty()) {
            resetInkCache();
            m_inkCacheDirty = false;
        }
    }

    // Bottom-most layer: pasted images & PDF pages (always underneath Marker & Pen ink!).
    if (!m_images.empty()) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);

        bool loadedAnyPdfPage = false;
        const bool fastFling = m_inertiaTimer.isActive() &&
            std::hypot(m_panVelocityPxPerSec.x(), m_panVelocityPxPerSec.y()) > 950.0;

        for (CanvasImage& ci : m_images) {
            const qreal diag = std::hypot(ci.halfW, ci.halfH);
            const QRectF aabb(ci.centerMm.x() - diag, ci.centerMm.y() - diag,
                              diag * 2.0, diag * 2.0);
            if (!visWorld.intersects(aabb)) {
                // Evict off-screen HiDPI PDF tiles & screen display caches immediately!
                if (!ci.hiResTile.isNull() || !ci.displayCache.isNull()) {
                    stripTransientImageCaches(ci);
                }
                continue;
            }
            // During partial dirty-rect drawing repaints, skip drawing images outside the dirty tile!
            if (!paintWorld.intersects(aabb)) {
                continue;
            }
            if (ci.image.isNull() && ci.pdfDoc && !fastFling) {
                ensurePdfBaseImage(ci);
                loadedAnyPdfPage = true;
            }
            if (!m_isNavigating && ci.pdfDoc) {
                refreshSharpPdfTile(ci, visWorld, ppm, dpr);
            }

            const bool unrotated = (std::abs(ci.angleRad) < 1e-4);
            if (unrotated) {
                const QRectF dstScreen(origin.x() + (ci.centerMm.x() - ci.halfW) * ppm,
                                       origin.y() + (ci.centerMm.y() - ci.halfH) * ppm,
                                       ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm);

                // Check if sharp HiDPI PDF tile already covers the entire visible slice
                // so we skip drawing the overview bitmap underneath (cuts pixel overdraw in half!).
                bool tileCoversVisible = false;
                if (!ci.hiResTile.isNull() && !ci.hiResLocalRectMm.isEmpty()) {
                    const QRectF visLocal = visWorld.translated(-ci.centerMm).intersected(
                        QRectF(-ci.halfW, -ci.halfH, ci.halfW * 2.0, ci.halfH * 2.0));
                    tileCoversVisible = ci.hiResLocalRectMm.contains(
                        visLocal.adjusted(0.25, 0.25, -0.25, -0.25));
                }

                if (!tileCoversVisible) {
                    if (ci.image.isNull()) {
                        painter.fillRect(dstScreen, Qt::white);
                    } else {
                        const int targetW = std::max(1, qRound(dstScreen.width() * dpr));
                        const int targetH = std::max(1, qRound(dstScreen.height() * dpr));
                        const bool cacheMatches =
                            !ci.displayCache.isNull() &&
                            std::abs(ci.displayCachePx.width() - targetW) <= 1 &&
                            std::abs(ci.displayCachePx.height() - targetH) <= 1;

                        // Build a screen-resolution QPixmap once when settled so panning becomes
                        // an exact 1:1 memcpy blit with ZERO per-frame software bilinear scaling!
                        if (!cacheMatches && !m_isNavigating) {
                            if (ci.hiResTile.isNull() &&
                                targetW <= 2400 && targetH <= 2400 &&
                                (ci.image.width() > targetW * 1.08 || ci.image.width() < targetW * 0.92)) {
                                QImage scaled = ci.image.scaled(targetW, targetH,
                                                                Qt::IgnoreAspectRatio,
                                                                Qt::SmoothTransformation);
                                if (scaled.format() != ci.image.format()) {
                                    scaled = scaled.convertToFormat(ci.image.format());
                                }
                                ci.displayCache = QPixmap::fromImage(scaled, Qt::NoOpaqueDetection);
                                ci.displayCache.setDevicePixelRatio(dpr);
                                ci.displayCachePx = QSize(targetW, targetH);
                            } else if (!ci.displayCache.isNull()) {
                                ci.displayCache = QPixmap();
                                ci.displayCachePx = QSize();
                            }
                        }

                        if (!ci.displayCache.isNull() &&
                            std::abs(ci.displayCachePx.width() - targetW) <= 1 &&
                            std::abs(ci.displayCachePx.height() - targetH) <= 1) {
                            painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                            const QPointF snappedTopLeft(
                                std::round(dstScreen.left() * dpr) / dpr,
                                std::round(dstScreen.top() * dpr) / dpr);
                            painter.drawPixmap(snappedTopLeft, ci.displayCache);
                        } else {
                            // Fast nearest-neighbor blit while fingers are actively zooming/panning;
                            // crisp smooth scaling as soon as motion settles!
                            painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_isNavigating);
                            painter.drawImage(dstScreen, ci.image);
                        }
                    }
                }

                if (!ci.hiResTile.isNull() && !ci.hiResLocalRectMm.isEmpty()) {
                    const QRectF tileDst(
                        origin.x() + (ci.centerMm.x() + ci.hiResLocalRectMm.left()) * ppm,
                        origin.y() + (ci.centerMm.y() + ci.hiResLocalRectMm.top()) * ppm,
                        ci.hiResLocalRectMm.width() * ppm,
                        ci.hiResLocalRectMm.height() * ppm);
                    const bool exactScale =
                        std::abs(ci.hiResPpmDpr - ppm * dpr) / std::max(1e-6, ppm * dpr) < 0.02;
                    painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_isNavigating && !exactScale);
                    painter.drawImage(tileDst, ci.hiResTile);
                }

                painter.setPen(QPen(QColor(148, 163, 184, 140), 1.0));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(dstScreen);
            } else {
                painter.save();
                painter.translate(origin + ci.centerMm * ppm);
                painter.rotate(ci.angleRad * (180.0 / 3.14159265358979323846));
                const QRectF dst(-ci.halfW * ppm, -ci.halfH * ppm,
                                 ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_isNavigating);
                if (ci.image.isNull()) {
                    painter.fillRect(dst, Qt::white);
                } else {
                    painter.drawImage(dst, ci.image);
                }
                if (!ci.hiResTile.isNull() && !ci.hiResLocalRectMm.isEmpty()) {
                    const QRectF tileDst(ci.hiResLocalRectMm.left() * ppm,
                                         ci.hiResLocalRectMm.top() * ppm,
                                         ci.hiResLocalRectMm.width() * ppm,
                                         ci.hiResLocalRectMm.height() * ppm);
                    const bool exactScale =
                        std::abs(ci.hiResPpmDpr - ppm * dpr) / std::max(1e-6, ppm * dpr) < 0.02;
                    painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_isNavigating && !exactScale);
                    painter.drawImage(tileDst, ci.hiResTile);
                }
                painter.setPen(QPen(QColor(148, 163, 184, 140), 1.0));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(dst);
                painter.restore();
            }
        }
        if (loadedAnyPdfPage) {
            evictFarPdfBaseImages(visWorld);
        }
        painter.restore();
    }

    // Live active Marker draws UNDERNEATH m_inkCache so pen ink stays 100% vivid even while highlighting!
    if (m_isDrawing && m_activeStroke.penType == PenType::Highlighter) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
        CanvasRenderer::drawStroke(painter, m_activeStroke, origin, ppm);
        painter.restore();
    }

    if (replayMode) {
        // 60 FPS Cached Synchronized Audio Ink Replay:
        //   1. m_replayBaseCache holds non-clip strokes (100%) + clip ghost strokes (16%).
        //   2. m_replayRevealCache incrementally stamps completed clip strokes at 100% in O(1).
        //   3. Only the single stroke currently being written is rendered live with tip interpolation!
        ensureReplayCaches(origin, ppm, dpr, visWorld);

        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawPixmap(QPointF(0.0, 0.0), m_replayBaseCache);
        painter.drawPixmap(QPointF(0.0, 0.0), m_replayRevealCache);
        painter.restore();

        // Draw only the currently active stroke(s) spanning m_audioReplayPosMs.
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);

        for (size_t k = m_replayStampedCursor; k < m_replayClipStrokeIndices.size(); ++k) {
            const Stroke& s = m_strokes[m_replayClipStrokeIndices[k]];
            const qint64 sStart = (s.audioStartMs >= 0) ? s.audioStartMs : 0;
            const qint64 sEnd = (s.audioEndMs >= sStart) ? s.audioEndMs : sStart;
            if (m_audioReplayPosMs < sStart || s.points.empty()) {
                continue;
            }

            Stroke partial = s;
            partial.points.clear();
            const size_t nPts = s.points.size();
            partial.points.reserve(nPts);
            for (size_t i = 0; i < nPts; ++i) {
                const qint64 t = (s.points[i].audioTimeMs >= 0)
                                     ? s.points[i].audioTimeMs
                                     : (nPts > 1 ? sStart + ((sEnd - sStart) * static_cast<qint64>(i)) /
                                                                static_cast<qint64>(nPts - 1)
                                                 : sStart);
                if (t <= m_audioReplayPosMs) {
                    partial.points.push_back(s.points[i]);
                } else {
                    if (i > 0) {
                        const qint64 tPrev = (s.points[i - 1].audioTimeMs >= 0)
                                                 ? s.points[i - 1].audioTimeMs
                                                 : (nPts > 1 ? sStart + ((sEnd - sStart) * static_cast<qint64>(i - 1)) /
                                                                            static_cast<qint64>(nPts - 1)
                                                             : sStart);
                        const qreal span = static_cast<qreal>(std::max<qint64>(1, t - tPrev));
                        const qreal frac = std::clamp((m_audioReplayPosMs - tPrev) / span, 0.0, 1.0);
                        StrokePoint tip;
                        tip.pos = s.points[i - 1].pos + (s.points[i].pos - s.points[i - 1].pos) * frac;
                        tip.pressure = s.points[i - 1].pressure +
                                       (s.points[i].pressure - s.points[i - 1].pressure) * frac;
                        tip.audioTimeMs = m_audioReplayPosMs;
                        partial.points.push_back(tip);
                    }
                    break;
                }
            }
            if (!partial.points.empty()) {
                CanvasRenderer::drawStroke(painter, partial, origin, ppm);
            }
        }
        painter.restore();
    } else if (!m_strokes.empty() && !m_inkCache.isNull() && !m_inkCacheContentMm.isEmpty()) {
        const QRectF blitWorld = m_inkCacheContentMm.intersected(paintWorld).intersected(m_inkCacheWorldMm);
        if (!blitWorld.isEmpty()) {
            painter.save();
            CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                                  m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
            const bool isUnscaled = std::abs(ppm - m_inkCachePpm) / std::max(1e-6, m_inkCachePpm) < 1e-4;
            painter.setRenderHint(QPainter::Antialiasing, false);
            if (isUnscaled) {
                const QPointF cacheDstLogical(
                    std::round((origin.x() + m_inkCacheWorldMm.left() * ppm) * dpr) / dpr,
                    std::round((origin.y() + m_inkCacheWorldMm.top() * ppm) * dpr) / dpr);
                const int sx0 = std::clamp(
                    static_cast<int>(std::floor((blitWorld.left() - m_inkCacheWorldMm.left()) * ppm * dpr)) - 1,
                    0, m_inkCache.width());
                const int sy0 = std::clamp(
                    static_cast<int>(std::floor((blitWorld.top() - m_inkCacheWorldMm.top()) * ppm * dpr)) - 1,
                    0, m_inkCache.height());
                const int sx1 = std::clamp(
                    static_cast<int>(std::ceil((blitWorld.right() - m_inkCacheWorldMm.left()) * ppm * dpr)) + 1,
                    sx0, m_inkCache.width());
                const int sy1 = std::clamp(
                    static_cast<int>(std::ceil((blitWorld.bottom() - m_inkCacheWorldMm.top()) * ppm * dpr)) + 1,
                    sy0, m_inkCache.height());
                if (sx1 > sx0 && sy1 > sy0) {
                    const QPointF dstLogical(cacheDstLogical.x() + sx0 / dpr,
                                             cacheDstLogical.y() + sy0 / dpr);
                    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                    painter.drawPixmap(dstLogical, m_inkCache, QRectF(sx0, sy0, sx1 - sx0, sy1 - sy0));
                }
            } else {
                const qreal cacheScale = m_inkCachePpm * dpr;
                const QRectF srcRect(
                    (blitWorld.left() - m_inkCacheWorldMm.left()) * cacheScale,
                    (blitWorld.top() - m_inkCacheWorldMm.top()) * cacheScale,
                    blitWorld.width() * cacheScale,
                    blitWorld.height() * cacheScale);
                const QRectF dstRect(
                    origin + blitWorld.topLeft() * ppm,
                    QSizeF(blitWorld.width() * ppm, blitWorld.height() * ppm));
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawPixmap(dstRect, m_inkCache, srcRect);
            }
            painter.restore();
        }
    }

    if (m_isDrawing && m_activeStroke.penType != PenType::Highlighter) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
        CanvasRenderer::drawStroke(painter, m_activeStroke, origin, ppm);
        painter.restore();
    }

    // Movable Audio Stickers stuck onto the canvas next to handwritten sections.
    drawAudioPins(painter, origin, ppm);

    // Live angle badge & pivot dot while adjusting a hold-snapped straight line or rectangle.
    if (m_isDrawing && (m_isLineSnapped || m_isRectSnapped) && m_activeStroke.points.size() >= 2) {
        const QPointF pivotPx = m_isRectSnapped
                                    ? (origin + m_snapRectCenterMm * ppm)
                                    : (origin + m_activeStroke.points.front().pos * ppm);
        const QPointF endPx = m_isRectSnapped
                                  ? (origin + m_lastRawStrokePos * ppm)
                                  : (origin + m_activeStroke.points.back().pos * ppm);

        // Crisp pivot dot at start point / rectangle center.
        painter.setPen(QPen(Qt::white, 1.5));
        painter.setBrush(QColor("#2563EB"));
        painter.drawEllipse(pivotPx, 4.0, 4.0);

        if (m_isRectSnapped) {
            const auto handles = (m_activeStroke.shapeKind == StrokeShapeKind::Ellipse)
                                     ? ShapeRecognizer::ellipseAxisHandlesMm(
                                           m_activeStroke.shapeCenterMm, m_activeStroke.shapeHalfW,
                                           m_activeStroke.shapeHalfH, m_activeStroke.shapeAngleRad)
                                     : ShapeRecognizer::rectCornersMm(
                                           m_activeStroke.shapeCenterMm, m_activeStroke.shapeHalfW,
                                           m_activeStroke.shapeHalfH, m_activeStroke.shapeAngleRad);
            painter.setPen(QPen(QColor("#2563EB"), 1.8));
            painter.setBrush(Qt::white);
            for (const QPointF& cMm : handles) {
                painter.drawEllipse(origin + cMm * ppm, 5.5, 5.5);
            }
        }

        // Live angle pill next to the moving tip.
        const QString angleText = m_snapLineAxisLocked
                                      ? QString("%1Â°").arg(qRound(m_snapLineAngleDeg))
                                      : QString("%1Â°").arg(m_snapLineAngleDeg, 0, 'f', 1);
        constexpr qreal bw = 62.0;
        constexpr qreal bh = 26.0;
        qreal bx = endPx.x() + 14.0;
        qreal by = endPx.y() - bh - 14.0;
        if (bx + bw > width() - 12.0) bx = endPx.x() - bw - 14.0;
        if (by < 12.0) by = endPx.y() + 14.0;
        bx = std::clamp(bx, 12.0, std::max(12.0, width() - bw - 12.0));
        by = std::clamp(by, 12.0, std::max(12.0, height() - bh - 12.0));

        const QRectF badge(bx, by, bw, bh);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_snapLineAxisLocked ? QColor(37, 99, 235, 225) : QColor(15, 23, 42, 215));
        painter.drawRoundedRect(badge, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(badge, Qt::AlignCenter, angleText);
    }

    if (!m_draggingStrokes.empty()) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock, m_pageCount);
        for (const Stroke& stroke : m_draggingStrokes) {
            if (stroke.penType == PenType::Highlighter) {
                CanvasRenderer::drawStroke(painter, stroke, origin, ppm);
            }
        }
        for (const Stroke& stroke : m_draggingStrokes) {
            if (stroke.penType != PenType::Highlighter) {
                CanvasRenderer::drawStroke(painter, stroke, origin, ppm);
            }
        }
        painter.restore();
    }

    if (m_isSelectingLasso && m_lassoWorldPoints.size() >= 2) {
        QPolygonF screenLoop;
        screenLoop.reserve(m_lassoWorldPoints.size());
        for (const QPointF& pt : m_lassoWorldPoints) {
            screenLoop.append(origin + pt * ppm);
        }
        painter.setPen(QPen(QColor("#2563EB"), 1.6, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(QColor(37, 99, 235, 24));
        painter.drawPolygon(screenLoop);
    }

    if (const Stroke* selLine = singleSelectedLine()) {
        // Straight-line selection: NO dashed box â€” show two crisp draggable endpoint handles!
        const QPointF p0 = origin + selLine->points[0].pos * ppm;
        const QPointF p1 = origin + selLine->points[1].pos * ppm;

        painter.setPen(QPen(QColor(37, 99, 235, 165), 1.4, Qt::DashLine));
        painter.drawLine(p0, p1);

        const QPointF ptsScreen[2] = {p0, p1};
        for (int idx = 0; idx < 2; ++idx) {
            const bool active = (m_editingLineEndpoint == idx);
            painter.setPen(QPen(QColor("#2563EB"), 2.0));
            painter.setBrush(active ? QColor("#2563EB") : QColor("#FFFFFF"));
            painter.drawEllipse(ptsScreen[idx], active ? 9.5 : 8.5, active ? 9.5 : 8.5);
        }

        if (m_editingLineEndpoint >= 0) {
            const QPointF endPx = ptsScreen[m_editingLineEndpoint];
            const QString angleText = m_snapLineAxisLocked
                                          ? QString("%1Â°").arg(qRound(m_snapLineAngleDeg))
                                          : QString("%1Â°").arg(m_snapLineAngleDeg, 0, 'f', 1);
            constexpr qreal bw = 62.0;
            constexpr qreal bh = 26.0;
            qreal bx = endPx.x() + 16.0;
            qreal by = endPx.y() - bh - 16.0;
            if (bx + bw > width() - 12.0) bx = endPx.x() - bw - 16.0;
            if (by < 12.0) by = endPx.y() + 16.0;
            bx = std::clamp(bx, 12.0, std::max(12.0, width() - bw - 12.0));
            by = std::clamp(by, 12.0, std::max(12.0, height() - bh - 12.0));

            const QRectF badge(bx, by, bw, bh);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_snapLineAxisLocked ? QColor(37, 99, 235, 225) : QColor(15, 23, 42, 215));
            painter.drawRoundedRect(badge, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(badge, Qt::AlignCenter, angleText);
        } else {
            const QRectF tag(16.0, 62.0, 154.0, 26.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(37, 99, 235, 210));
            painter.drawRoundedRect(tag, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, "DRAG ENDPOINTS");
        }
    } else if (const Stroke* selShape = singleSelectedRect()) {
        // Parametric Rectangle / Circle / Ellipse selection:
        // 4 resize/reshape handles + top rotation handle!
        const bool isEll = (selShape->shapeKind == StrokeShapeKind::Ellipse);
        const auto handlesMm = isEll
                                   ? ShapeRecognizer::ellipseAxisHandlesMm(
                                         selShape->shapeCenterMm, selShape->shapeHalfW,
                                         selShape->shapeHalfH, selShape->shapeAngleRad)
                                   : ShapeRecognizer::rectCornersMm(
                                         selShape->shapeCenterMm, selShape->shapeHalfW,
                                         selShape->shapeHalfH, selShape->shapeAngleRad);
        QPolygonF handlesScreen;
        for (const QPointF& hMm : handlesMm) {
            handlesScreen.append(origin + hMm * ppm);
        }

        if (isEll) {
            painter.save();
            const QPointF cPx = origin + selShape->shapeCenterMm * ppm;
            painter.translate(cPx);
            painter.rotate(selShape->shapeAngleRad * (180.0 / 3.14159265358979323846));
            painter.setPen(QPen(QColor(37, 99, 235, 165), 1.4, Qt::DashLine));
            painter.setBrush(QColor(37, 99, 235, 14));
            painter.drawEllipse(QPointF(0.0, 0.0), selShape->shapeHalfW * ppm, selShape->shapeHalfH * ppm);
            painter.restore();
        } else {
            painter.setPen(QPen(QColor(37, 99, 235, 165), 1.4, Qt::DashLine));
            painter.setBrush(QColor(37, 99, 235, 14));
            painter.drawPolygon(handlesScreen);
        }

        // Rotation handle sticking out from top-edge midpoint (Rect) or top pole (Ellipse).
        const QPointF stemStartPx = isEll ? handlesScreen[0]
                                          : (0.5 * (handlesScreen[0] + handlesScreen[1]));
        const QPointF handlePos = rectRotateHandleScreenPos(*selShape, origin, ppm);
        painter.setPen(QPen(QColor("#2563EB"), 1.5));
        painter.drawLine(stemStartPx, handlePos);
        painter.setPen(QPen(QColor("#2563EB"), 1.8));
        painter.setBrush(m_isRotatingRect ? QColor("#2563EB") : QColor("#FFFFFF"));
        painter.drawEllipse(handlePos, 11.0, 11.0);

        const QColor arrowCol = m_isRotatingRect ? Qt::white : QColor("#2563EB");
        painter.setPen(QPen(arrowCol, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(handlePos.x() - 5.2, handlePos.y() - 5.2, 10.4, 10.4),
                        40 * 16, 265 * 16);
        painter.drawPolyline(QPolygonF{
            handlePos + QPointF(2.2, -5.8),
            handlePos + QPointF(4.6, -3.2),
            handlePos + QPointF(1.2, -2.5),
        });

        // 4 crisp corner/axis resize handles.
        for (int idx = 0; idx < 4; ++idx) {
            const bool active = (m_editingRectCorner == idx);
            painter.setPen(QPen(QColor("#2563EB"), 2.0));
            painter.setBrush(active ? QColor("#2563EB") : QColor("#FFFFFF"));
            painter.drawEllipse(handlesScreen[idx], active ? 9.0 : 7.5, active ? 9.0 : 7.5);
        }

        const QString tagText =
            m_isRotatingRect
                ? QString("ROTATE %1Â°").arg(qRound(m_snapLineAngleDeg))
                : (isEll && m_editingRectCorner >= 0 &&
                           std::abs(selShape->shapeHalfW - selShape->shapeHalfH) < 0.05
                       ? QString("CIRCLE")
                       : QString("RESIZE OR ROTATE"));
        const QRectF tag(16.0, 62.0, 152.0, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(37, 99, 235, 210));
        painter.drawRoundedRect(tag, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, tagText);
    } else if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        // Selected image / PDF page: 4 corner resize handles + top-edge rotation handle!
        const CanvasImage& ci = m_images[m_selectedImageIndex];
        const auto cornersMm = ShapeRecognizer::rectCornersMm(
            ci.centerMm, ci.halfW, ci.halfH, ci.angleRad);
        QPolygonF polyScreen;
        for (const QPointF& cMm : cornersMm) {
            polyScreen.append(origin + cMm * ppm);
        }
        painter.setPen(QPen(QColor("#2563EB"), 1.8, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(polyScreen);

        const QPointF topMidPx = 0.5 * (polyScreen[0] + polyScreen[1]);
        const QPointF handlePos = imageRotateHandleScreenPos(ci, origin, ppm);
        painter.setPen(QPen(QColor("#2563EB"), 1.5));
        painter.drawLine(topMidPx, handlePos);
        painter.setPen(QPen(QColor("#2563EB"), 1.8));
        painter.setBrush(m_isRotatingImage ? QColor("#2563EB") : QColor("#FFFFFF"));
        painter.drawEllipse(handlePos, 11.0, 11.0);

        const QColor arrowCol = m_isRotatingImage ? Qt::white : QColor("#2563EB");
        painter.setPen(QPen(arrowCol, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(handlePos.x() - 5.2, handlePos.y() - 5.2, 10.4, 10.4),
                        40 * 16, 265 * 16);
        painter.drawPolyline(QPolygonF{
            handlePos + QPointF(2.2, -5.8),
            handlePos + QPointF(4.6, -3.2),
            handlePos + QPointF(1.2, -2.5),
        });

        for (int idx = 0; idx < 4; ++idx) {
            const bool active = (m_editingImageCorner == idx);
            painter.setPen(QPen(QColor("#2563EB"), 2.0));
            painter.setBrush(active ? QColor("#2563EB") : QColor("#FFFFFF"));
            painter.drawEllipse(polyScreen[idx], active ? 9.0 : 7.5, active ? 9.0 : 7.5);
        }

        // Crisp magnetic alignment guides while snapping pages together!
        if (m_isDraggingImage && (m_hasSnapGuideX || m_hasSnapGuideY)) {
            painter.setPen(QPen(QColor("#0EA5E9"), 1.5, Qt::DashLine));
            if (m_hasSnapGuideX) {
                const qreal gx = origin.x() + m_snapGuideXMm * ppm;
                painter.drawLine(QPointF(gx, 0.0), QPointF(gx, height()));
            }
            if (m_hasSnapGuideY) {
                const qreal gy = origin.y() + m_snapGuideYMm * ppm;
                painter.drawLine(QPointF(0.0, gy), QPointF(width(), gy));
            }
        }

        const QString tagText =
            m_isRotatingImage
                ? QString("ROTATE %1Â°").arg(qRound(m_snapLineAngleDeg))
                : QString("MOVE / RESIZE");
        const QRectF tag(16.0, 62.0, 140.0, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(37, 99, 235, 210));
        painter.drawRoundedRect(tag, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, tagText);
    } else if ((!m_selectedIndices.empty() || !m_draggingStrokes.empty()) && !m_selectionBoundsMm.isEmpty()) {
        const QRectF boxScreen(origin + m_selectionBoundsMm.topLeft() * ppm,
                               QSizeF(m_selectionBoundsMm.width() * ppm,
                                      m_selectionBoundsMm.height() * ppm));
        const QRectF paddedBox = boxScreen.adjusted(-6.0, -6.0, 6.0, 6.0);
        painter.setPen(QPen(QColor("#2563EB"), 1.5, Qt::DashLine));
        painter.setBrush(QColor(37, 99, 235, 16));
        painter.drawRoundedRect(paddedBox, 6.0, 6.0);

        // Rotation handle above top-center of the selection box.
        const QPointF handlePos = rotationHandleScreenPos(origin, ppm);
        painter.setPen(QPen(QColor("#2563EB"), 1.5));
        painter.drawLine(QPointF(paddedBox.center().x(), paddedBox.top()),
                         QPointF(handlePos.x(), handlePos.y() + 11.0));
        painter.setPen(QPen(QColor("#2563EB"), 1.8));
        painter.setBrush(m_isRotatingSelection ? QColor("#2563EB") : QColor("#FFFFFF"));
        painter.drawEllipse(handlePos, 11.0, 11.0);

        // Crisp curved rotate arrow inside the handle.
        const QColor arrowCol = m_isRotatingSelection ? Qt::white : QColor("#2563EB");
        painter.setPen(QPen(arrowCol, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(handlePos.x() - 5.2, handlePos.y() - 5.2, 10.4, 10.4),
                        40 * 16, 265 * 16);
        painter.drawPolyline(QPolygonF{
            handlePos + QPointF(2.2, -5.8),
            handlePos + QPointF(4.6, -3.2),
            handlePos + QPointF(1.2, -2.5),
        });

        // 4 crisp corner handles for proportional scaling (keeps exact aspect ratio!).
        const QPointF boxCorners[4] = {
            paddedBox.topLeft(),
            paddedBox.topRight(),
            paddedBox.bottomRight(),
            paddedBox.bottomLeft()
        };
        for (int idx = 0; idx < 4; ++idx) {
            const bool active = (m_scalingSelectionCorner == idx);
            painter.setPen(QPen(QColor("#2563EB"), 2.0));
            painter.setBrush(active ? QColor("#2563EB") : QColor("#FFFFFF"));
            painter.drawEllipse(boxCorners[idx], active ? 9.0 : 7.5, active ? 9.0 : 7.5);
        }

        const QString tagText =
            m_isRotatingSelection
                ? QString("ROTATE %1°").arg(qRound(m_rotateCurrentAngleDeg))
                : (m_scalingSelectionCorner >= 0
                       ? QString("RESIZE %1%").arg(qRound(m_scaleCurrentFactor * 100.0))
                       : QString("DRAG / RESIZE / ROTATE"));
        const QRectF tag(16.0, 62.0, 168.0, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(37, 99, 235, 210));
        painter.drawRoundedRect(tag, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, tagText);
    } else if (!m_lassoRegionMm.isEmpty()) {
        const QRectF boxScreen(origin + m_lassoRegionMm.topLeft() * ppm,
                               QSizeF(m_lassoRegionMm.width() * ppm,
                                      m_lassoRegionMm.height() * ppm));
        painter.setPen(QPen(QColor("#7C3AED"), 1.8, Qt::DashLine));
        painter.setBrush(QColor(124, 58, 237, 22));
        painter.drawRoundedRect(boxScreen, 6.0, 6.0);

        const QRectF tag(16.0, 62.0, 128.0, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(124, 58, 237, 215));
        painter.drawRoundedRect(tag, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, "REGION SELECTED");
    }
    notifySelectionUi(origin, ppm);

    if (m_isErasing) {
        if (m_eraserMode == EraserMode::Lasso) {
            if (m_lassoWorldPoints.size() >= 2) {
                QPolygonF screenLoop;
                screenLoop.reserve(m_lassoWorldPoints.size());
                for (const QPointF& pt : m_lassoWorldPoints) {
                    screenLoop.append(origin + pt * ppm);
                }
                painter.setPen(QPen(QColor("#DC2626"), 1.6, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(QColor(239, 68, 68, 28));
                painter.drawPolygon(screenLoop);
            }
            const QRectF tag(16.0, 62.0, 108.0, 26.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(220, 38, 38, 210));
            painter.drawRoundedRect(tag, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, "LASSO ERASE");
        } else {
            const bool isPartial = (m_eraserMode == EraserMode::Partial);
            const QPointF eraserScreen = origin + m_eraserWorldPos * ppm;
            const qreal rPx = std::max(4.0, m_eraserRadiusMm * ppm);
            painter.setPen(QPen(isPartial ? QColor("#D97706") : QColor("#EF4444"), 1.5));
            painter.setBrush(isPartial ? QColor(245, 158, 11, 38) : QColor(239, 68, 68, 35));
            painter.drawEllipse(eraserScreen, rPx, rPx);

            const QRectF tag(16.0, 62.0, isPartial ? 116.0 : 80.0, 26.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(isPartial ? QColor(217, 119, 6, 215) : QColor(220, 38, 38, 210));
            painter.drawRoundedRect(tag, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, isPartial ? "PARTIAL ERASE" : "ERASER");
        }
    }

    // Temporary Laser Pointer glowing trails (drawn on top, smoothly fades out!).
    if (!m_laserStrokes.empty() && m_laserOpacity > 0.005) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setBrush(Qt::NoBrush);
        const qreal op = std::clamp(m_laserOpacity, 0.0, 1.0);
        const qreal wScale = 0.55 + 0.45 * op;

        for (const LaserStroke& ls : m_laserStrokes) {
            if (ls.pointsMm.empty()) {
                continue;
            }
            const QPointF p0 = origin + ls.pointsMm[0] * ppm;
            if (ls.pointsMm.size() == 1) {
                QColor outer = ls.color;
                outer.setAlpha(qRound(70 * op));
                painter.setPen(Qt::NoPen);
                painter.setBrush(outer);
                painter.drawEllipse(p0, 7.0 * wScale, 7.0 * wScale);
                painter.setBrush(QColor(255, 255, 255, qRound(240 * op)));
                painter.drawEllipse(p0, 2.5 * wScale, 2.5 * wScale);
                painter.setBrush(Qt::NoBrush);
                continue;
            }

            QPainterPath path(p0);
            if (ls.pointsMm.size() == 2) {
                path.lineTo(origin + ls.pointsMm[1] * ppm);
            } else {
                QPointF prev = p0;
                for (size_t i = 1; i + 1 < ls.pointsMm.size(); ++i) {
                    const QPointF curr = origin + ls.pointsMm[i] * ppm;
                    const QPointF next = origin + ls.pointsMm[i + 1] * ppm;
                    if (i == 1) {
                        path.lineTo(0.5 * (prev + curr));
                    }
                    path.quadTo(curr, 0.5 * (curr + next));
                    prev = curr;
                }
                path.lineTo(origin + ls.pointsMm.back() * ppm);
            }

            // 3-layer liquid-smooth neon laser glow: outer halo -> vivid body -> white core.
            QColor halo = ls.color;
            halo.setAlpha(qRound(44 * op));
            painter.setPen(QPen(halo, 12.0 * wScale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);

            QColor mid = ls.color;
            mid.setAlpha(qRound(175 * op));
            painter.setPen(QPen(mid, 5.6 * wScale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);

            QColor core(255, 255, 255, qRound(245 * op));
            painter.setPen(QPen(core, 2.1 * wScale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);
        }

        // Subtle bright tip dot while actively pointing with the laser.
        if (m_isLaserDrawing) {
            const QPointF tipPx = origin + m_laserTipWorldMm * ppm;
            QColor tipGlow = m_laserColor;
            tipGlow.setAlpha(110);
            painter.setPen(Qt::NoPen);
            painter.setBrush(tipGlow);
            painter.drawEllipse(tipPx, 7.5, 7.5);
            painter.setBrush(Qt::white);
            painter.drawEllipse(tipPx, 2.8, 2.8);
        }
        painter.restore();
    }

    if (std::abs(m_zoom - 1.0) > 0.01 || m_zoomLocked) {
        const QString label = m_zoomLocked
                                  ? QString("%1% (Locked)").arg(qRound(m_zoom * 100.0))
                                  : QString("%1%").arg(qRound(m_zoom * 100.0));
        const qreal w = m_zoomLocked ? 104.0 : 62.0;
        const QRectF badge(width() - w - 16.0, height() - 40.0, w, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_zoomLocked ? QColor(37, 99, 235, 200) : QColor(31, 41, 55, 190));
        painter.drawRoundedRect(badge, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(badge, Qt::AlignCenter, label);
    }

    if (!m_toastText.isEmpty()) {
        const qreal tw = std::max(72.0, m_toastText.size() * 8.5 + 24.0);
        const QRectF toast((width() - tw) * 0.5, height() - 84.0, tw, 30.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(15, 23, 42, 210));
        painter.drawRoundedRect(toast, 15.0, 15.0);
        painter.setPen(Qt::white);
        painter.drawText(toast, Qt::AlignCenter, m_toastText);
    }
}

void Canvas::resizeEvent(QResizeEvent* event) {
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;
    clampPan();

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    const QRectF visWorld = visibleWorldRect(origin, ppm);
    const qreal zoomRatio = (m_inkCachePpm > 1e-6) ? (ppm / m_inkCachePpm) : 1.0;
    if (m_inkCache.isNull() || !m_inkCacheWorldMm.contains(visWorld) ||
        std::abs(zoomRatio - 1.0) > 0.01) {
        m_inkCacheDirty = true;
    }

    QWidget::resizeEvent(event);
}

// --- Stroke & Eraser ---

void Canvas::beginStroke(const QPointF& worldPos, qreal pressure) {
    stopInertia(false);
    if (m_isNavigating) {
        m_sharpTimer.stop();
        m_isNavigating = false;
    }

    const qreal clampedP = std::clamp(pressure, 0.0, 1.0);
    m_filteredStrokePos = worldPos;
    m_lastRawStrokePos = worldPos;
    m_filteredPressure = clampedP;
    m_isLineSnapped = false;
    m_isRectSnapped = false;
    m_isShapeSnapped = false;
    m_holdAnchorWorldMm = worldPos;
    m_holdSnapTimer.stop();

    m_activeStroke = Stroke{};
    qint64 recTimeMs = -1;
    if (!m_activeAudioRecId.isEmpty() && m_audioRecClockFn) {
        recTimeMs = std::max<qint64>(0, m_audioRecClockFn());
        m_activeStroke.audioRecordingId = m_activeAudioRecId;
        m_activeStroke.audioStartMs = recTimeMs;
        m_activeStroke.audioEndMs = recTimeMs;
    }

    if (m_toolMode == ToolMode::Marker) {
        m_activeStroke.color = m_markerColor;
        m_activeStroke.baseWidth = m_markerWidthMm;
        m_activeStroke.penType = PenType::Highlighter;
        m_activeStroke.pressureSensitivity = 0.0;
        m_activeStroke.markerShape = m_markerShape;
        m_activeStroke.lineStyle = LineStyle::Solid;
        m_activeStroke.points.push_back(StrokePoint{worldPos, 0.5, recTimeMs});
        if (m_markerMode == MarkerMode::Vectorial) {
            m_activeStroke.points.push_back(StrokePoint{worldPos, 0.5, recTimeMs});
        }
    } else {
        m_activeStroke.color = m_penColor;
        m_activeStroke.baseWidth = m_penWidthMm;
        m_activeStroke.penType = m_penType;
        m_activeStroke.pressureSensitivity = m_pressureSensitivity;
        m_activeStroke.lineStyle = m_penLineStyle;
        m_activeStroke.points.push_back(StrokePoint{worldPos, clampedP, recTimeMs});
    }
    StrokeMath::expandBounds(m_activeStroke.boundsMm, worldPos, true);
    m_isDrawing = true;
    if (m_lineSnapEnabled && !(m_toolMode == ToolMode::Marker && m_markerMode == MarkerMode::Vectorial)) {
        m_holdSnapTimer.start(m_lineSnapHoldMs);
    }
    update();
}

void Canvas::triggerHoldLineSnap() {
    if (!m_isDrawing || m_isLineSnapped || m_isRectSnapped || m_isShapeSnapped ||
        m_activeStroke.points.size() < 2) {
        return;
    }

    qreal avgP = 0.0;
    for (const StrokePoint& pt : m_activeStroke.points) {
        avgP += pt.pressure;
    }
    avgP = std::clamp(avgP / static_cast<qreal>(m_activeStroke.points.size()), 0.35, 0.85);

    ShapeRecognizer::Result recognized = ShapeRecognizer::recognize(m_activeStroke.points, avgP);
    if (recognized.kind == ShapeRecognizer::Kind::None || recognized.points.size() < 2) {
        return;
    }

    if (recognized.kind == ShapeRecognizer::Kind::Line) {
        m_isLineSnapped = true;
        m_snapLineStartMm = recognized.points.front().pos;
        m_snapLinePressure = avgP;
        m_activeStroke.shapeKind = StrokeShapeKind::Line;
        m_activeStroke.points = std::move(recognized.points);
        updateSnappedLineEnd(m_lastRawStrokePos);
    } else if (recognized.kind == ShapeRecognizer::Kind::Rectangle ||
               recognized.kind == ShapeRecognizer::Kind::Square ||
               recognized.kind == ShapeRecognizer::Kind::Circle ||
               recognized.kind == ShapeRecognizer::Kind::Ellipse) {
        const bool isEll = (recognized.kind == ShapeRecognizer::Kind::Circle ||
                            recognized.kind == ShapeRecognizer::Kind::Ellipse);
        m_isRectSnapped = true;
        m_snapLinePressure = avgP;
        m_snapRectCenterMm = recognized.centerMm;
        m_snapRectInitHalfW = recognized.halfW;
        m_snapRectInitHalfH = recognized.halfH;
        m_snapRectInitAngleRad = recognized.angleRad;
        m_snapRectHoldStartDist = std::max(
            2.0, std::hypot(m_lastRawStrokePos.x() - m_snapRectCenterMm.x(),
                            m_lastRawStrokePos.y() - m_snapRectCenterMm.y()));
        m_snapRectHoldStartAngle = std::atan2(m_lastRawStrokePos.y() - m_snapRectCenterMm.y(),
                                              m_lastRawStrokePos.x() - m_snapRectCenterMm.x());
        m_activeStroke.shapeKind = isEll ? StrokeShapeKind::Ellipse : StrokeShapeKind::Rectangle;
        m_activeStroke.shapeCenterMm = recognized.centerMm;
        m_activeStroke.shapeHalfW = recognized.halfW;
        m_activeStroke.shapeHalfH = recognized.halfH;
        m_activeStroke.shapeAngleRad = recognized.angleRad;
        m_activeStroke.points = std::move(recognized.points);
        updateSnappedRect(m_lastRawStrokePos);
        showToast(recognized.label);
    } else {
        m_isShapeSnapped = true;
        m_activeStroke.points = std::move(recognized.points);
        StrokeMath::recomputeBounds(m_activeStroke);
        showToast(recognized.label);
        update();
    }
}

void Canvas::updateSnappedRect(const QPointF& rawWorldPos) {
    if (!m_isRectSnapped) {
        return;
    }
    constexpr qreal kRadToDeg = 180.0 / 3.14159265358979323846;
    constexpr qreal kDegToRad = 3.14159265358979323846 / 180.0;

    const qreal dx = rawWorldPos.x() - m_snapRectCenterMm.x();
    const qreal dy = rawWorldPos.y() - m_snapRectCenterMm.y();
    const qreal curDist = std::max(2.0, std::hypot(dx, dy));
    const qreal scale = std::clamp(curDist / std::max(1.0, m_snapRectHoldStartDist), 0.15, 6.0);

    const qreal curAngle = std::atan2(dy, dx);
    qreal rawAngleRad = m_snapRectInitAngleRad + (curAngle - m_snapRectHoldStartAngle);
    qreal angleDeg = -rawAngleRad * kRadToDeg;
    while (angleDeg > 180.0) angleDeg -= 360.0;
    while (angleDeg < -180.0) angleDeg += 360.0;

    const qreal nearest45 = std::round(angleDeg / 45.0) * 45.0;
    m_snapLineAxisLocked = (std::abs(angleDeg - nearest45) <= 2.5);
    if (m_snapLineAxisLocked) {
        angleDeg = nearest45;
        if (std::abs(angleDeg + 180.0) < 0.01) angleDeg = 180.0;
        rawAngleRad = -angleDeg * kDegToRad;
    }
    m_snapLineAngleDeg = angleDeg;

    m_activeStroke.shapeCenterMm = m_snapRectCenterMm;
    m_activeStroke.shapeHalfW = std::max(2.0, m_snapRectInitHalfW * scale);
    m_activeStroke.shapeHalfH = std::max(2.0, m_snapRectInitHalfH * scale);
    m_activeStroke.shapeAngleRad = rawAngleRad;
    m_activeStroke.points =
        (m_activeStroke.shapeKind == StrokeShapeKind::Ellipse)
            ? ShapeRecognizer::buildEllipseStrokePoints(
                  m_activeStroke.shapeCenterMm, m_activeStroke.shapeHalfW,
                  m_activeStroke.shapeHalfH, m_activeStroke.shapeAngleRad, m_snapLinePressure)
            : ShapeRecognizer::buildRectStrokePoints(
                  m_activeStroke.shapeCenterMm, m_activeStroke.shapeHalfW,
                  m_activeStroke.shapeHalfH, m_activeStroke.shapeAngleRad, m_snapLinePressure);
    StrokeMath::recomputeBounds(m_activeStroke);
    update();
}

QPointF Canvas::snapEndpointRelativeToPivot(const QPointF& pivotMm, const QPointF& rawEndMm,
                                            qreal& outAngleDeg, bool& outAxisLocked) const {
    constexpr qreal kRadToDeg = 180.0 / 3.14159265358979323846;
    constexpr qreal kDegToRad = 3.14159265358979323846 / 180.0;

    const qreal dx = rawEndMm.x() - pivotMm.x();
    const qreal dy = rawEndMm.y() - pivotMm.y();
    const qreal len = std::hypot(dx, dy);

    // Flip Y so mathematical angle reads +90 deg straight up, 0 deg right, -90 deg down.
    qreal angleDeg = (len > 1e-4) ? (std::atan2(-dy, dx) * kRadToDeg) : 0.0;
    const qreal nearest45 = std::round(angleDeg / 45.0) * 45.0;
    outAxisLocked = (len > 1e-4 && std::abs(angleDeg - nearest45) <= 2.5);

    QPointF finalEnd = rawEndMm;
    if (outAxisLocked) {
        angleDeg = nearest45;
        if (std::abs(angleDeg + 180.0) < 0.01) {
            angleDeg = 180.0;
        }
        const qreal rad = angleDeg * kDegToRad;
        finalEnd = QPointF(pivotMm.x() + len * std::cos(rad),
                           pivotMm.y() - len * std::sin(rad));
    }
    outAngleDeg = angleDeg;
    return finalEnd;
}

void Canvas::updateSnappedLineEnd(const QPointF& rawWorldPos) {
    if (!m_isLineSnapped || m_activeStroke.points.size() < 2) {
        return;
    }
    m_activeStroke.points[1].pos =
        snapEndpointRelativeToPivot(m_snapLineStartMm, rawWorldPos,
                                    m_snapLineAngleDeg, m_snapLineAxisLocked);
    StrokeMath::recomputeBounds(m_activeStroke);
    update();
}

void Canvas::continueStroke(const QPointF& worldPos, qreal pressure) {
    if (!m_isDrawing) {
        return;
    }

    // Already snapped to a Rectangle -> live rescale & rotate while holding!
    if (m_isRectSnapped) {
        m_lastRawStrokePos = worldPos;
        updateSnappedRect(worldPos);
        return;
    }

    // Already snapped to a closed geometric figure -> hold crisp until pen-up.
    if (m_isShapeSnapped) {
        return;
    }

    // Already snapped to a straight line -> smoothly adjust length & angle while holding!
    if (m_isLineSnapped) {
        m_lastRawStrokePos = worldPos;
        updateSnappedLineEnd(worldPos);
        return;
    }

    // Vectorial Marker: crisp straight line from start point to current tip
    // (auto-snaps gently to horizontal or vertical within ~6 deg for clean text highlights).
    if (m_toolMode == ToolMode::Marker && m_markerMode == MarkerMode::Vectorial &&
        m_activeStroke.points.size() >= 2) {
        const QPointF start = m_activeStroke.points.front().pos;
        QPointF end = worldPos;
        const qreal dx = end.x() - start.x();
        const qreal dy = end.y() - start.y();
        if (std::abs(dy) < std::abs(dx) * 0.11) {
            end.setY(start.y());
        } else if (std::abs(dx) < std::abs(dy) * 0.11) {
            end.setX(start.x());
        }
        m_activeStroke.points[1].pos = end;
        StrokeMath::recomputeBounds(m_activeStroke);
        update();
        return;
    }

    const qreal clampedP = std::clamp(pressure, 0.0, 1.0);
    m_lastRawStrokePos = worldPos;

    QPointF viewOrigin;
    qreal ppm = 1.0;
    computeView(viewOrigin, ppm);

    // Reset hold-to-straighten timer whenever the pen moves beyond a 1.3 mm jitter zone.
    if (m_lineSnapEnabled &&
        std::hypot(worldPos.x() - m_holdAnchorWorldMm.x(),
                   worldPos.y() - m_holdAnchorWorldMm.y()) > 1.3) {
        m_holdAnchorWorldMm = worldPos;
        m_holdSnapTimer.start(m_lineSnapHoldMs);
    }

    // Exact lossless live stabilization from 7b3ac80 (never alters committed points!):
    //   0.0 -> alpha = 1.00 (100% raw stylus input)
    //   0.5 -> alpha = 0.61 (smooth handwriting, negligible lag)
    //   1.0 -> alpha = 0.22 (strong calligraphy / diagram smoothing)
    const qreal stab = (m_toolMode == ToolMode::Marker) ? 0.30 : m_stabilization;
    const qreal posAlpha = 1.0 - 0.78 * stab;
    m_filteredStrokePos = m_filteredStrokePos + (worldPos - m_filteredStrokePos) * posAlpha;
    m_filteredPressure = m_filteredPressure + (clampedP - m_filteredPressure) * 0.45;

    // Zoom-aware minimum capture spacing (<= 0.08 mm; finer when zoomed in for smooth tiny letters).
    const qreal minStepMm = std::min(0.08, 0.65 / std::max(1.0, ppm));
    if (!m_activeStroke.points.empty()) {
        const QPointF prev = m_activeStroke.points.back().pos;
        if (std::hypot(m_filteredStrokePos.x() - prev.x(),
                       m_filteredStrokePos.y() - prev.y()) < minStepMm) {
            return;
        }
    }
    qint64 recTimeMs = -1;
    if (!m_activeStroke.audioRecordingId.isEmpty() && m_audioRecClockFn) {
        recTimeMs = std::max<qint64>(m_activeStroke.audioStartMs, m_audioRecClockFn());
        m_activeStroke.audioEndMs = recTimeMs;
    }
    m_activeStroke.points.push_back(StrokePoint{m_filteredStrokePos, m_filteredPressure, recTimeMs});
    StrokeMath::expandBounds(m_activeStroke.boundsMm, m_filteredStrokePos, false);

    // Partial dirty-rect repaint around ONLY the newly drawn stroke tail (~40x40 px),
    // cutting writing CPU by 100x+ with zero visual change!
    const size_t nPts = m_activeStroke.points.size();
    const size_t dirtyStartIdx = (nPts >= 4) ? (nPts - 4) : 0;
    qreal minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (size_t i = dirtyStartIdx; i < nPts; ++i) {
        const QPointF pPx = viewOrigin + m_activeStroke.points[i].pos * ppm;
        minX = std::min(minX, pPx.x());
        maxX = std::max(maxX, pPx.x());
        minY = std::min(minY, pPx.y());
        maxY = std::max(maxY, pPx.y());
    }
    const int padPx = static_cast<int>(std::ceil(m_activeStroke.baseWidth * ppm * 2.5)) + 16;
    const QRect dirtyScreen = QRect(
        static_cast<int>(std::floor(minX)) - padPx,
        static_cast<int>(std::floor(minY)) - padPx,
        static_cast<int>(std::ceil(maxX - minX)) + 2 * padPx + 2,
        static_cast<int>(std::ceil(maxY - minY)) + 2 * padPx + 2).intersected(rect());
    if (!dirtyScreen.isEmpty()) {
        update(dirtyScreen);
    }
}

void Canvas::endStroke() {
    if (!m_isDrawing) {
        return;
    }
    m_holdSnapTimer.stop();
    const bool wasSnapped = m_isLineSnapped || m_isRectSnapped || m_isShapeSnapped;
    m_isLineSnapped = false;
    m_isRectSnapped = false;
    m_isShapeSnapped = false;

    const bool isVectorMarker = (m_toolMode == ToolMode::Marker && m_markerMode == MarkerMode::Vectorial);
    if (!wasSnapped && !isVectorMarker && m_activeStroke.points.size() >= 2 && m_stabilization > 0.01) {
        const QPointF lastPos = m_activeStroke.points.back().pos;
        const QPointF catchUp = lastPos + (m_lastRawStrokePos - lastPos) * 0.55;
        if (std::hypot(catchUp.x() - lastPos.x(), catchUp.y() - lastPos.y()) >= 0.12) {
            m_activeStroke.points.push_back(StrokePoint{catchUp, m_filteredPressure});
            StrokeMath::expandBounds(m_activeStroke.boundsMm, catchUp, false);
        }
    }
    if (!m_activeStroke.points.empty()) {
        // Finalize audio timestamps cleanly (including hold-snapped shapes & vectorial markers!).
        if (!m_activeStroke.audioRecordingId.isEmpty()) {
            const qint64 endMs = m_audioRecClockFn
                                     ? std::max<qint64>(m_activeStroke.audioStartMs, m_audioRecClockFn())
                                     : std::max<qint64>(m_activeStroke.audioStartMs, m_activeStroke.audioEndMs);
            m_activeStroke.audioEndMs = std::max(m_activeStroke.audioStartMs, endMs);
            bool anyMissing = false;
            for (const StrokePoint& pt : m_activeStroke.points) {
                if (pt.audioTimeMs < 0) {
                    anyMissing = true;
                    break;
                }
            }
            if (anyMissing) {
                const size_t n = m_activeStroke.points.size();
                for (size_t i = 0; i < n; ++i) {
                    m_activeStroke.points[i].audioTimeMs =
                        (n > 1)
                            ? m_activeStroke.audioStartMs +
                                  ((m_activeStroke.audioEndMs - m_activeStroke.audioStartMs) *
                                   static_cast<qint64>(i)) /
                                      static_cast<qint64>(n - 1)
                            : m_activeStroke.audioStartMs;
                }
            }
        }
        const QRectF touchedMm = StrokeMath::paddedBoundsMm(m_activeStroke);
        pushAddStrokeUndo();
        stampStrokeToCache(m_activeStroke);
        m_strokes.push_back(std::move(m_activeStroke));
        maybeAutoAppendPage(touchedMm);
    }
    m_activeStroke = Stroke{};
    m_isDrawing = false;
    update();
}

void Canvas::beginLaser(const QPointF& worldPos) {
    stopInertia(false);
    m_isLaserDrawing = true;
    m_laserOpacity = 1.0;
    m_laserTipWorldMm = worldPos;
    m_laserActivityTimer.restart();

    LaserStroke ls;
    ls.color = m_laserColor;
    ls.pointsMm.push_back(worldPos);
    m_laserStrokes.push_back(std::move(ls));
    if (!m_laserFadeTimer.isActive()) {
        m_laserFadeTimer.start();
    }
    update();
}

void Canvas::continueLaser(const QPointF& worldPos) {
    if (!m_isLaserDrawing || m_laserStrokes.empty()) {
        return;
    }
    m_laserTipWorldMm = worldPos;
    m_laserOpacity = 1.0;
    m_laserActivityTimer.restart();

    auto& pts = m_laserStrokes.back().pointsMm;
    if (pts.empty() || std::hypot(worldPos.x() - pts.back().x(),
                                  worldPos.y() - pts.back().y()) >= 0.25) {
        pts.push_back(worldPos);
    }
    update();
}

void Canvas::endLaser() {
    if (!m_isLaserDrawing) {
        return;
    }
    m_isLaserDrawing = false;
    m_laserActivityTimer.restart();
    if (!m_laserFadeTimer.isActive() && !m_laserStrokes.empty()) {
        m_laserFadeTimer.start();
    }
    update();
}

void Canvas::tickLaserFade() {
    if (m_laserStrokes.empty()) {
        m_laserFadeTimer.stop();
        return;
    }
    if (m_isLaserDrawing) {
        // Stay at full brightness while the user continues writing/pointing.
        m_laserOpacity = 1.0;
        return;
    }
    const qint64 idleMs = m_laserActivityTimer.elapsed();
    if (idleMs <= m_laserHoldMs) {
        if (m_laserOpacity < 1.0) {
            m_laserOpacity = 1.0;
            update();
        }
        return;
    }
    constexpr qreal kFadeDurationMs = 560.0;
    const qreal u = static_cast<qreal>(idleMs - m_laserHoldMs) / kFadeDurationMs;
    if (u >= 1.0) {
        m_laserStrokes.clear();
        m_laserOpacity = 1.0;
        m_laserFadeTimer.stop();
        update();
        return;
    }
    // Smooth cubic ease-out fade (zero abrupt pop!).
    const qreal inv = 1.0 - u;
    m_laserOpacity = inv * inv * inv;
    update();
}

void Canvas::beginErase(const QPointF& worldPos) {
    m_isErasing = true;
    m_eraserWorldPos = worldPos;
    m_pendingUndoSnapshot = m_strokes;
    m_eraseDidModify = false;
    if (m_eraserMode == EraserMode::Lasso) {
        m_lassoWorldPoints.clear();
        m_lassoWorldPoints.append(worldPos);
    } else if (m_eraserMode == EraserMode::Partial) {
        erasePartialAt(worldPos, m_eraserRadiusMm);
    } else {
        eraseAt(worldPos, m_eraserRadiusMm);
    }
    update();
}

void Canvas::continueErase(const QPointF& worldPos) {
    m_eraserWorldPos = worldPos;
    if (m_eraserMode == EraserMode::Lasso) {
        if (m_lassoWorldPoints.isEmpty() ||
            std::hypot(worldPos.x() - m_lassoWorldPoints.back().x(),
                       worldPos.y() - m_lassoWorldPoints.back().y()) >= 0.4) {
            m_lassoWorldPoints.append(worldPos);
        }
    } else if (m_eraserMode == EraserMode::Partial) {
        erasePartialAt(worldPos, m_eraserRadiusMm);
    } else {
        eraseAt(worldPos, m_eraserRadiusMm);
    }
    update();
}

void Canvas::endErase() {
    if (!m_isErasing) {
        return;
    }
    if (m_eraserMode == EraserMode::Lasso) {
        applyLassoErase();
        m_lassoWorldPoints.clear();
    }
    if (m_eraseDidModify) {
        pushUndoSnapshot(std::move(m_pendingUndoSnapshot));
        m_eraseDidModify = false;
    }
    m_pendingUndoSnapshot.clear();
    m_isErasing = false;
    update();
}

void Canvas::eraseAt(const QPointF& worldPos, qreal radiusMm) {
    const size_t before = m_strokes.size();
    const QRectF eraserBox(worldPos.x() - radiusMm, worldPos.y() - radiusMm,
                           radiusMm * 2.0, radiusMm * 2.0);
    QRectF erasedWorldMm;
    bool hasErasedRect = false;

    m_strokes.erase(
        std::remove_if(m_strokes.begin(), m_strokes.end(),
                       [&](const Stroke& stroke) {
                           if (!eraserBox.intersects(StrokeMath::paddedBoundsMm(stroke))) {
                               return false;
                           }
                           if (!StrokeMath::strokeHitsCircle(stroke, worldPos, radiusMm)) {
                               return false;
                           }
                           const QRectF box = StrokeMath::paddedBoundsMm(stroke).adjusted(-1.5, -1.5, 1.5, 1.5);
                           erasedWorldMm = hasErasedRect ? erasedWorldMm.united(box) : box;
                           hasErasedRect = true;
                           return true;
                       }),
        m_strokes.end());

    if (m_strokes.size() != before) {
        m_eraseDidModify = true;
        if (m_strokes.empty()) {
            resetInkCache();
            m_inkCacheDirty = false;
        } else if (hasErasedRect) {
            eraseRegionFromCache(erasedWorldMm);
        } else {
            m_inkCacheDirty = true;
        }
    }
}

void Canvas::erasePartialAt(const QPointF& worldPos, qreal radiusMm) {
    const QRectF eraserBox(worldPos.x() - radiusMm, worldPos.y() - radiusMm,
                           radiusMm * 2.0, radiusMm * 2.0);
    bool anyChanged = false;
    QRectF dirtyWorldMm;
    bool hasDirtyRect = false;

    std::vector<Stroke> nextStrokes;
    nextStrokes.reserve(m_strokes.size() + 4);

    for (Stroke& stroke : m_strokes) {
        if (!eraserBox.intersects(StrokeMath::paddedBoundsMm(stroke))) {
            nextStrokes.push_back(std::move(stroke));
            continue;
        }
        std::vector<Stroke> fragments;
        if (StrokeMath::splitStrokeByCircle(stroke, worldPos, radiusMm, fragments)) {
            const QRectF box = StrokeMath::paddedBoundsMm(stroke).adjusted(-1.5, -1.5, 1.5, 1.5);
            dirtyWorldMm = hasDirtyRect ? dirtyWorldMm.united(box) : box;
            hasDirtyRect = true;
            anyChanged = true;
            for (Stroke& frag : fragments) {
                nextStrokes.push_back(std::move(frag));
            }
        } else {
            nextStrokes.push_back(std::move(stroke));
        }
    }

    if (anyChanged) {
        m_eraseDidModify = true;
        m_strokes = std::move(nextStrokes);
        if (m_strokes.empty()) {
            resetInkCache();
            m_inkCacheDirty = false;
        } else if (hasDirtyRect) {
            const QRectF localDirty = eraserBox.adjusted(-2.0, -2.0, 2.0, 2.0).intersected(dirtyWorldMm);
            eraseRegionFromCache(localDirty.isEmpty() ? dirtyWorldMm : localDirty);
        } else {
            m_inkCacheDirty = true;
        }
    }
}

void Canvas::applyLassoErase() {
    if (m_lassoWorldPoints.size() < 3) {
        return;
    }
    const QRectF lassoBounds = m_lassoWorldPoints.boundingRect();
    const size_t before = m_strokes.size();
    QRectF erasedWorldMm;
    bool hasErasedRect = false;

    m_strokes.erase(
        std::remove_if(m_strokes.begin(), m_strokes.end(),
                       [&](const Stroke& stroke) {
                           if (!lassoBounds.intersects(StrokeMath::paddedBoundsMm(stroke))) {
                               return false;
                           }
                           if (!StrokeMath::strokeSurroundedByLoop(stroke, m_lassoWorldPoints)) {
                               return false;
                           }
                           const QRectF box = StrokeMath::paddedBoundsMm(stroke).adjusted(-1.5, -1.5, 1.5, 1.5);
                           erasedWorldMm = hasErasedRect ? erasedWorldMm.united(box) : box;
                           hasErasedRect = true;
                           return true;
                       }),
        m_strokes.end());

    if (m_strokes.size() != before) {
        m_eraseDidModify = true;
        if (m_strokes.empty()) {
            resetInkCache();
            m_inkCacheDirty = false;
        } else if (hasErasedRect) {
            eraseRegionFromCache(erasedWorldMm);
        } else {
            m_inkCacheDirty = true;
        }
    }
}

// --- Lasso Select & Move ---

void Canvas::recomputeSelectionBounds() {
    m_selectionBoundsMm = QRectF();
    bool first = true;
    auto include = [&](const Stroke& s) {
        const QRectF b = StrokeMath::paddedBoundsMm(s);
        m_selectionBoundsMm = first ? b : m_selectionBoundsMm.united(b);
        first = false;
    };
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            include(m_strokes[idx]);
        }
    }
    for (const Stroke& s : m_draggingStrokes) {
        include(s);
    }
}

void Canvas::clearSelection() {
    m_selectedIndices.clear();
    m_selectionBoundsMm = QRectF();
    m_lassoRegionMm = QRectF();
    m_selectedImageIndex = -1;
    m_showPasteBarAtAnchor = false;
    update();
}

void Canvas::deleteSelection() {
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        pushImagesUndo();
        m_images.erase(m_images.begin() + m_selectedImageIndex);
        clearSelection();
        return;
    }
    if (m_selectedIndices.empty() && m_draggingStrokes.empty()) {
        if (!m_lassoRegionMm.isEmpty()) {
            clearSelection();
        }
        return;
    }
    if (!m_draggingStrokes.empty()) {
        m_draggingStrokes.clear();
        m_isDraggingSelection = false;
    }
    if (!m_selectedIndices.empty()) {
        pushUndoSnapshot(m_strokes);
        std::vector<bool> toRemove(m_strokes.size(), false);
        QRectF dirtyWorldMm;
        bool hasDirty = false;
        for (size_t idx : m_selectedIndices) {
            if (idx < m_strokes.size()) {
                toRemove[idx] = true;
                const QRectF box = StrokeMath::paddedBoundsMm(m_strokes[idx]).adjusted(-1.5, -1.5, 1.5, 1.5);
                dirtyWorldMm = hasDirty ? dirtyWorldMm.united(box) : box;
                hasDirty = true;
            }
        }
        std::vector<Stroke> kept;
        kept.reserve(m_strokes.size());
        for (size_t i = 0; i < m_strokes.size(); ++i) {
            if (!toRemove[i]) {
                kept.push_back(std::move(m_strokes[i]));
            }
        }
        m_strokes = std::move(kept);
        m_selectedIndices.clear();

        if (m_strokes.empty()) {
            resetInkCache();
            m_inkCacheDirty = false;
        } else if (hasDirty) {
            eraseRegionFromCache(dirtyWorldMm);
        } else {
            m_inkCacheDirty = true;
        }
    }
    clearSelection();
}

void Canvas::setSelectionStyle(const QColor& color, qreal widthMm, bool applyColor, bool applyWidth) {
    if (m_selectedIndices.empty() || (!applyColor && !applyWidth)) {
        return;
    }
    if (applyColor && !color.isValid()) {
        applyColor = false;
    }
    if (!applyColor && !applyWidth) {
        return;
    }

    pushUndoSnapshot(m_strokes);
    const qreal clampedW = std::clamp(widthMm, 0.15, 12.0);
    for (size_t idx : m_selectedIndices) {
        if (idx >= m_strokes.size()) continue;
        Stroke& s = m_strokes[idx];
        if (applyColor) {
            s.color = color;
        }
        if (applyWidth) {
            s.baseWidth = clampedW;
            StrokeMath::recomputeBounds(s);
        }
    }
    resetInkCache();
    showToast(applyColor && applyWidth ? "Color & size updated"
                                       : (applyColor ? "Color updated" : "Size updated"));
    clearSelection();
}

QPointF Canvas::rotationHandleScreenPos(const QPointF& origin, qreal ppm) const {
    const QRectF boxScreen(origin + m_selectionBoundsMm.topLeft() * ppm,
                           QSizeF(m_selectionBoundsMm.width() * ppm,
                                  m_selectionBoundsMm.height() * ppm));
    return QPointF(boxScreen.center().x(), boxScreen.top() - 32.0);
}

void Canvas::notifySelectionUi(const QPointF& origin, qreal ppm) {
    const bool hasStrokeSel = !m_selectedIndices.empty() && !m_selectionBoundsMm.isEmpty();
    const bool hasImgSel = (m_selectedImageIndex >= 0 &&
                            m_selectedImageIndex < static_cast<int>(m_images.size()));
    const bool hasRegionSel = !hasStrokeSel && !hasImgSel && !m_lassoRegionMm.isEmpty();
    const bool activeTransform = m_isDraggingSelection || m_isRotatingSelection ||
                                 m_scalingSelectionCorner >= 0 ||
                                 m_editingLineEndpoint >= 0 || m_editingRectCorner >= 0 ||
                                 m_isRotatingRect || m_isDraggingImage ||
                                 m_editingImageCorner >= 0 || m_isRotatingImage;
    const bool hasSelection = (hasStrokeSel || hasImgSel) && !activeTransform;
    const bool canAskAi = (hasStrokeSel || hasImgSel || hasRegionSel) && !activeTransform && !m_isSelectingLasso;
    const bool hasClip = !m_clipboardStrokes.empty() || !m_clipboardImage.isNull();
    const bool showPasteOnly = !hasSelection && !hasRegionSel && m_showPasteBarAtAnchor && hasClip &&
                               !m_isSelectingLasso && !activeTransform;
    const bool showBar = hasSelection || canAskAi || showPasteOnly;

    QRect screenRect;
    if (hasStrokeSel && !activeTransform) {
        const QRectF boxScreen(origin + m_selectionBoundsMm.topLeft() * ppm,
                               QSizeF(m_selectionBoundsMm.width() * ppm,
                                      m_selectionBoundsMm.height() * ppm));
        screenRect = boxScreen.adjusted(-6.0, -6.0, 6.0, 6.0).toAlignedRect();
    } else if (hasImgSel && !activeTransform) {
        const CanvasImage& ci = m_images[m_selectedImageIndex];
        const auto cornersMm = ShapeRecognizer::rectCornersMm(
            ci.centerMm, ci.halfW, ci.halfH, ci.angleRad);
        QPolygonF polyScreen;
        for (const QPointF& cMm : cornersMm) {
            polyScreen.append(origin + cMm * ppm);
        }
        screenRect = polyScreen.boundingRect().adjusted(-6.0, -6.0, 6.0, 6.0).toAlignedRect();
    } else if (hasRegionSel && !activeTransform) {
        const QRectF boxScreen(origin + m_lassoRegionMm.topLeft() * ppm,
                               QSizeF(m_lassoRegionMm.width() * ppm,
                                      m_lassoRegionMm.height() * ppm));
        screenRect = boxScreen.adjusted(-4.0, -4.0, 4.0, 4.0).toAlignedRect();
    } else if (showPasteOnly) {
        const QPoint pt = (origin + m_pasteAnchorWorldMm * ppm).toPoint();
        screenRect = QRect(pt.x(), pt.y(), 1, 1);
    }

    if (showBar != m_lastSelBarVisible ||
        (showBar && screenRect != m_lastSelScreenRect) ||
        hasSelection != m_lastSelHasSelection ||
        hasStrokeSel != m_lastSelHasStrokes ||
        hasClip != m_lastSelHasClipboard ||
        canAskAi != m_lastSelCanAskAi) {
        m_lastSelBarVisible = showBar;
        m_lastSelScreenRect = screenRect;
        m_lastSelHasSelection = hasSelection;
        m_lastSelHasStrokes = hasStrokeSel;
        m_lastSelHasClipboard = hasClip;
        m_lastSelCanAskAi = canAskAi;
        emit selectionUiChanged(showBar, screenRect, hasSelection, hasStrokeSel, hasClip, canAskAi);
    }
}

void Canvas::copySelection() {
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        const CanvasImage& ci = m_images[m_selectedImageIndex];
        m_clipboardStrokes.clear();
        m_clipboardImage = ci.image;
        m_clipboardImageHalfW = ci.halfW;
        m_clipboardImageHalfH = ci.halfH;
        showToast("Copied");
        clearSelection();
        return;
    }
    if (m_selectedIndices.empty()) {
        return;
    }
    m_clipboardImage = QImage();
    m_clipboardStrokes.clear();
    m_clipboardStrokes.reserve(m_selectedIndices.size());
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            m_clipboardStrokes.push_back(m_strokes[idx]);
        }
    }
    showToast("Copied");
    clearSelection();
}

void Canvas::duplicateSelection() {
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        pushImagesUndo();
        CanvasImage copy = m_images[m_selectedImageIndex];
        copy.centerMm += QPointF(8.0, 8.0);
        m_images.push_back(std::move(copy));
        m_lassoRegionMm = QRectF();
        m_selectedImageIndex = static_cast<int>(m_images.size()) - 1;
        showToast("Duplicated");
        update();
        return;
    }
    if (m_selectedIndices.empty()) {
        return;
    }
    pushUndoSnapshot(m_strokes);

    const QPointF offsetMm(6.0, 6.0);
    std::vector<size_t> newSelection;
    newSelection.reserve(m_selectedIndices.size());

    for (size_t idx : m_selectedIndices) {
        if (idx >= m_strokes.size()) {
            continue;
        }
        Stroke copy = m_strokes[idx];
        for (StrokePoint& pt : copy.points) {
            pt.pos += offsetMm;
        }
        copy.boundsMm.translate(offsetMm);
        if (copy.shapeKind == StrokeShapeKind::Rectangle ||
            copy.shapeKind == StrokeShapeKind::Ellipse) {
            copy.shapeCenterMm += offsetMm;
        }
        stampStrokeToCache(copy);
        newSelection.push_back(m_strokes.size());
        m_strokes.push_back(std::move(copy));
    }

    m_lassoRegionMm = QRectF();
    m_selectedIndices = std::move(newSelection);
    recomputeSelectionBounds();
    showToast("Duplicated");
    update();
}

void Canvas::pasteClipboard() {
    if (m_clipboardStrokes.empty()) {
        if (!m_clipboardImage.isNull()) {
            pushImagesUndo();
            QPointF targetCenterMm;
            if (m_showPasteBarAtAnchor) {
                targetCenterMm = m_pasteAnchorWorldMm;
                m_showPasteBarAtAnchor = false;
            } else {
                QPointF origin;
                qreal ppm = 1.0;
                computeView(origin, ppm);
                targetCenterMm = visibleWorldRect(origin, ppm).center();
            }
            CanvasImage ci;
            ci.image = m_clipboardImage;
            ci.centerMm = targetCenterMm;
            ci.halfW = m_clipboardImageHalfW;
            ci.halfH = m_clipboardImageHalfH;
            ci.angleRad = 0.0;
            m_images.push_back(std::move(ci));
            m_selectedIndices.clear();
            m_selectionBoundsMm = QRectF();
            m_selectedImageIndex = static_cast<int>(m_images.size()) - 1;
            m_toolMode = ToolMode::Lasso;
            emit toolModeChanged(ToolMode::Lasso);
            showToast("Pasted");
            update();
            return;
        }
        // Fallback: paste image from Windows system clipboard (e.g. Win+Shift+S screenshot!).
        if (const QClipboard* cb = QApplication::clipboard()) {
            const QImage sysImg = cb->image();
            if (!sysImg.isNull()) {
                insertImage(sysImg, "Screenshot pasted");
                return;
            }
        }
        return;
    }
    pushUndoSnapshot(m_strokes);

    // Paste centered at the tapped Lasso anchor if active, otherwise at viewport center.
    QRectF clipBounds;
    for (size_t i = 0; i < m_clipboardStrokes.size(); ++i) {
        const QRectF b = StrokeMath::paddedBoundsMm(m_clipboardStrokes[i]);
        clipBounds = (i == 0) ? b : clipBounds.united(b);
    }
    QPointF targetCenterMm;
    if (m_showPasteBarAtAnchor) {
        targetCenterMm = m_pasteAnchorWorldMm;
        m_showPasteBarAtAnchor = false;
    } else {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        targetCenterMm = visibleWorldRect(origin, ppm).center();
    }
    const QPointF offsetMm = targetCenterMm - clipBounds.center();

    std::vector<size_t> newSelection;
    newSelection.reserve(m_clipboardStrokes.size());
    for (const Stroke& src : m_clipboardStrokes) {
        Stroke copy = src;
        for (StrokePoint& pt : copy.points) {
            pt.pos += offsetMm;
        }
        copy.boundsMm.translate(offsetMm);
        if (copy.shapeKind == StrokeShapeKind::Rectangle ||
            copy.shapeKind == StrokeShapeKind::Ellipse) {
            copy.shapeCenterMm += offsetMm;
        }
        stampStrokeToCache(copy);
        newSelection.push_back(m_strokes.size());
        m_strokes.push_back(std::move(copy));
    }

    m_toolMode = ToolMode::Lasso;
    emit toolModeChanged(ToolMode::Lasso);
    m_lassoRegionMm = QRectF();
    m_selectedImageIndex = -1;
    m_selectedIndices = std::move(newSelection);
    recomputeSelectionBounds();
    showToast("Pasted");
    update();
}

const Stroke* Canvas::singleSelectedLine() const {
    if (m_editingLineEndpoint >= 0 && m_draggingStrokes.size() == 1 &&
        m_draggingStrokes[0].points.size() == 2) {
        return &m_draggingStrokes[0];
    }
    if (m_isDraggingSelection && m_draggingStrokes.size() == 1 &&
        m_draggingStrokes[0].points.size() == 2) {
        return &m_draggingStrokes[0];
    }
    if (m_selectedIndices.size() == 1 && m_selectedIndices[0] < m_strokes.size() &&
        m_strokes[m_selectedIndices[0]].points.size() == 2) {
        return &m_strokes[m_selectedIndices[0]];
    }
    return nullptr;
}

const Stroke* Canvas::singleSelectedRect() const {
    auto isParametric = [](const Stroke& s) {
        return s.shapeKind == StrokeShapeKind::Rectangle ||
               s.shapeKind == StrokeShapeKind::Ellipse;
    };
    if ((m_editingRectCorner >= 0 || m_isRotatingRect || m_isDraggingSelection) &&
        m_draggingStrokes.size() == 1 && isParametric(m_draggingStrokes[0])) {
        return &m_draggingStrokes[0];
    }
    if (m_selectedIndices.size() == 1 && m_selectedIndices[0] < m_strokes.size() &&
        isParametric(m_strokes[m_selectedIndices[0]])) {
        return &m_strokes[m_selectedIndices[0]];
    }
    return nullptr;
}

QPointF Canvas::rectRotateHandleScreenPos(const Stroke& rectStroke,
                                          const QPointF& origin, qreal ppm) const {
    QPointF topAnchor;
    if (rectStroke.shapeKind == StrokeShapeKind::Ellipse) {
        const auto handlesMm = ShapeRecognizer::ellipseAxisHandlesMm(
            rectStroke.shapeCenterMm, rectStroke.shapeHalfW,
            rectStroke.shapeHalfH, rectStroke.shapeAngleRad);
        topAnchor = origin + handlesMm[0] * ppm;
    } else {
        const auto cornersMm = ShapeRecognizer::rectCornersMm(
            rectStroke.shapeCenterMm, rectStroke.shapeHalfW,
            rectStroke.shapeHalfH, rectStroke.shapeAngleRad);
        topAnchor = 0.5 * ((origin + cornersMm[0] * ppm) + (origin + cornersMm[1] * ppm));
    }
    const QPointF centerPx = origin + rectStroke.shapeCenterMm * ppm;
    QPointF outDir = topAnchor - centerPx;
    const qreal len = std::hypot(outDir.x(), outDir.y());
    if (len > 1e-4) {
        outDir /= len;
    } else {
        outDir = QPointF(0.0, -1.0);
    }
    return topAnchor + outDir * 30.0;
}

int Canvas::hitTestImageAt(const QPointF& worldPos) const {
    for (int i = static_cast<int>(m_images.size()) - 1; i >= 0; --i) {
        const CanvasImage& ci = m_images[i];
        const QPointF rel = worldPos - ci.centerMm;
        const qreal c = std::cos(ci.angleRad);
        const qreal sn = std::sin(ci.angleRad);
        const qreal lx = rel.x() * c + rel.y() * sn;
        const qreal ly = -rel.x() * sn + rel.y() * c;
        if (std::abs(lx) <= ci.halfW + 1.5 && std::abs(ly) <= ci.halfH + 1.5) {
            return i;
        }
    }
    return -1;
}

QPointF Canvas::imageRotateHandleScreenPos(const CanvasImage& img,
                                           const QPointF& origin, qreal ppm) const {
    const auto cornersMm = ShapeRecognizer::rectCornersMm(
        img.centerMm, img.halfW, img.halfH, img.angleRad);
    const QPointF topMid = 0.5 * ((origin + cornersMm[0] * ppm) + (origin + cornersMm[1] * ppm));
    const QPointF centerPx = origin + img.centerMm * ppm;
    QPointF outDir = topMid - centerPx;
    const qreal len = std::hypot(outDir.x(), outDir.y());
    if (len > 1e-4) {
        outDir /= len;
    } else {
        outDir = QPointF(0.0, -1.0);
    }
    return topMid + outDir * 30.0;
}

void Canvas::beginImageDrag(const QPointF& worldPos) {
    if (m_selectedImageIndex < 0 || m_selectedImageIndex >= static_cast<int>(m_images.size())) {
        return;
    }
    pushImagesUndo();
    m_isDraggingImage = true;
    m_lastDragWorldPos = worldPos;
    m_imageDragUnsnappedCenterMm = m_images[m_selectedImageIndex].centerMm;
    m_hasSnapGuideX = false;
    m_hasSnapGuideY = false;
    update();
}

void Canvas::continueImageDrag(const QPointF& worldPos) {
    if (!m_isDraggingImage || m_selectedImageIndex < 0 ||
        m_selectedImageIndex >= static_cast<int>(m_images.size())) {
        return;
    }
    const QPointF delta = worldPos - m_lastDragWorldPos;
    m_lastDragWorldPos = worldPos;
    m_imageDragUnsnappedCenterMm += delta;

    CanvasImage& a = m_images[m_selectedImageIndex];
    QPointF snapped = m_imageDragUnsnappedCenterMm;
    m_hasSnapGuideX = false;
    m_hasSnapGuideY = false;

    // Magnetic snapping to other pages/images (aligns both vertically & horizontally!).
    if (std::abs(a.angleRad) < 0.08 && m_images.size() > 1) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const qreal snapThreshMm = std::clamp(16.0 / std::max(0.2, ppm), 2.5, 14.0);
        constexpr qreal kPageGapMm = 6.0;

        qreal bestDx = snapThreshMm;
        qreal bestDy = snapThreshMm;

        for (int i = 0; i < static_cast<int>(m_images.size()); ++i) {
            if (i == m_selectedImageIndex) continue;
            const CanvasImage& b = m_images[i];
            if (std::abs(b.angleRad) >= 0.08) continue;

            // --- X candidates: center, left-edge, right-edge, and side-by-side gap ---
            struct SnapCand { qreal targetCenter; qreal guidePos; };
            const SnapCand xCands[] = {
                { b.centerMm.x(),                                           b.centerMm.x() },
                { b.centerMm.x() - b.halfW + a.halfW,                       b.centerMm.x() - b.halfW },
                { b.centerMm.x() + b.halfW - a.halfW,                       b.centerMm.x() + b.halfW },
                { b.centerMm.x() + b.halfW + kPageGapMm + a.halfW,          b.centerMm.x() + b.halfW + kPageGapMm * 0.5 },
                { b.centerMm.x() - b.halfW - kPageGapMm - a.halfW,          b.centerMm.x() - b.halfW - kPageGapMm * 0.5 },
            };
            for (const auto& cand : xCands) {
                const qreal err = std::abs(m_imageDragUnsnappedCenterMm.x() - cand.targetCenter);
                if (err < bestDx) {
                    bestDx = err;
                    snapped.setX(cand.targetCenter);
                    m_hasSnapGuideX = true;
                    m_snapGuideXMm = cand.guidePos;
                }
            }

            // --- Y candidates: top-to-bottom stack gap, bottom-to-top stack gap, center, top, bottom ---
            const SnapCand yCands[] = {
                { b.centerMm.y() + b.halfH + kPageGapMm + a.halfH,          b.centerMm.y() + b.halfH + kPageGapMm * 0.5 },
                { b.centerMm.y() - b.halfH - kPageGapMm - a.halfH,          b.centerMm.y() - b.halfH - kPageGapMm * 0.5 },
                { b.centerMm.y(),                                           b.centerMm.y() },
                { b.centerMm.y() - b.halfH + a.halfH,                       b.centerMm.y() - b.halfH },
                { b.centerMm.y() + b.halfH - a.halfH,                       b.centerMm.y() + b.halfH },
            };
            for (const auto& cand : yCands) {
                const qreal err = std::abs(m_imageDragUnsnappedCenterMm.y() - cand.targetCenter);
                if (err < bestDy) {
                    bestDy = err;
                    snapped.setY(cand.targetCenter);
                    m_hasSnapGuideY = true;
                    m_snapGuideYMm = cand.guidePos;
                }
            }
        }
    }

    a.centerMm = snapped;
    update();
}

void Canvas::endImageDrag() {
    if (!m_isDraggingImage) {
        return;
    }
    m_isDraggingImage = false;
    m_hasSnapGuideX = false;
    m_hasSnapGuideY = false;
    update();
}

void Canvas::beginImageResize(int cornerIdx, const QPointF& worldPos) {
    if (m_selectedImageIndex < 0 || m_selectedImageIndex >= static_cast<int>(m_images.size()) ||
        cornerIdx < 0 || cornerIdx > 3) {
        return;
    }
    pushImagesUndo();
    const CanvasImage& ci = m_images[m_selectedImageIndex];
    const auto corners = ShapeRecognizer::rectCornersMm(
        ci.centerMm, ci.halfW, ci.halfH, ci.angleRad);
    m_rectOppCornerMm = corners[(cornerIdx + 2) % 4];
    m_imageAspectRatio = ci.halfW / std::max(0.5, ci.halfH);
    m_editingImageCorner = cornerIdx;
    continueImageResize(worldPos);
}

void Canvas::continueImageResize(const QPointF& worldPos) {
    if (m_editingImageCorner < 0 || m_selectedImageIndex < 0 ||
        m_selectedImageIndex >= static_cast<int>(m_images.size())) {
        return;
    }
    CanvasImage& ci = m_images[m_selectedImageIndex];
    const QPointF diag = worldPos - m_rectOppCornerMm;
    const qreal c = std::cos(ci.angleRad);
    const qreal sn = std::sin(ci.angleRad);
    const qreal localW = diag.x() * c + diag.y() * sn;
    const qreal localH = -diag.x() * sn + diag.y() * c;

    // Preserve exact aspect ratio so photos & PDF pages never distort.
    const qreal signX = (localW >= 0.0) ? 1.0 : -1.0;
    const qreal signY = (localH >= 0.0) ? 1.0 : -1.0;
    qreal newHalfW = std::max(5.0, std::abs(localW) * 0.5);
    qreal newHalfH = newHalfW / std::max(0.05, m_imageAspectRatio);
    if (newHalfH < 5.0) {
        newHalfH = 5.0;
        newHalfW = newHalfH * m_imageAspectRatio;
    }

    const QPointF axisX(c, sn);
    const QPointF axisY(-sn, c);
    ci.halfW = newHalfW;
    ci.halfH = newHalfH;
    ci.centerMm = m_rectOppCornerMm + axisX * (signX * newHalfW) + axisY * (signY * newHalfH);
    update();
}

void Canvas::endImageResize() {
    if (m_editingImageCorner < 0) {
        return;
    }
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        m_images[m_selectedImageIndex].hiResTile = QImage();
        m_images[m_selectedImageIndex].hiResPpmDpr = 0.0;
    }
    m_editingImageCorner = -1;
    update();
}

void Canvas::beginImageRotate(const QPointF& worldPos) {
    if (m_selectedImageIndex < 0 || m_selectedImageIndex >= static_cast<int>(m_images.size())) {
        return;
    }
    pushImagesUndo();
    const CanvasImage& ci = m_images[m_selectedImageIndex];
    m_rotateCenterMm = ci.centerMm;
    m_rectInitAngleRad = ci.angleRad;
    m_rotateStartAngleRad = std::atan2(worldPos.y() - m_rotateCenterMm.y(),
                                       worldPos.x() - m_rotateCenterMm.x());
    m_isRotatingImage = true;
    continueImageRotate(worldPos);
}

void Canvas::continueImageRotate(const QPointF& worldPos) {
    if (!m_isRotatingImage || m_selectedImageIndex < 0 ||
        m_selectedImageIndex >= static_cast<int>(m_images.size())) {
        return;
    }
    constexpr qreal kRadToDeg = 180.0 / 3.14159265358979323846;
    constexpr qreal kDegToRad = 3.14159265358979323846 / 180.0;

    CanvasImage& ci = m_images[m_selectedImageIndex];
    const qreal curAngle = std::atan2(worldPos.y() - m_rotateCenterMm.y(),
                                      worldPos.x() - m_rotateCenterMm.x());
    qreal rawAngleRad = m_rectInitAngleRad + (curAngle - m_rotateStartAngleRad);
    qreal angleDeg = -rawAngleRad * kRadToDeg;
    while (angleDeg > 180.0) angleDeg -= 360.0;
    while (angleDeg < -180.0) angleDeg += 360.0;

    const qreal nearest45 = std::round(angleDeg / 45.0) * 45.0;
    m_snapLineAxisLocked = (std::abs(angleDeg - nearest45) <= 2.5);
    if (m_snapLineAxisLocked) {
        angleDeg = nearest45;
        if (std::abs(angleDeg + 180.0) < 0.01) angleDeg = 180.0;
        rawAngleRad = -angleDeg * kDegToRad;
    }
    m_snapLineAngleDeg = angleDeg;
    ci.angleRad = rawAngleRad;
    update();
}

void Canvas::endImageRotate() {
    if (!m_isRotatingImage) {
        return;
    }
    m_isRotatingImage = false;
    update();
}

void Canvas::beginLassoSelect(const QPointF& worldPos) {
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF screenPos = origin + worldPos * ppm;
        const CanvasImage& ci = m_images[m_selectedImageIndex];
        const QPointF rotHandle = imageRotateHandleScreenPos(ci, origin, ppm);
        if (std::hypot(screenPos.x() - rotHandle.x(), screenPos.y() - rotHandle.y()) <= 20.0) {
            beginImageRotate(worldPos);
            return;
        }
        const auto cornersMm = ShapeRecognizer::rectCornersMm(
            ci.centerMm, ci.halfW, ci.halfH, ci.angleRad);
        for (int i = 0; i < 4; ++i) {
            const QPointF cPx = origin + cornersMm[i] * ppm;
            if (std::hypot(screenPos.x() - cPx.x(), screenPos.y() - cPx.y()) <= 20.0) {
                beginImageResize(i, worldPos);
                return;
            }
        }
        if (hitTestImageAt(worldPos) == m_selectedImageIndex) {
            beginImageDrag(worldPos);
            return;
        }
    }
    if (const Stroke* selLine = singleSelectedLine()) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF screenPos = origin + worldPos * ppm;
        const QPointF p0 = origin + selLine->points[0].pos * ppm;
        const QPointF p1 = origin + selLine->points[1].pos * ppm;

        if (std::hypot(screenPos.x() - p0.x(), screenPos.y() - p0.y()) <= 20.0) {
            beginLineEndpointEdit(0, worldPos);
            return;
        }
        if (std::hypot(screenPos.x() - p1.x(), screenPos.y() - p1.y()) <= 20.0) {
            beginLineEndpointEdit(1, worldPos);
            return;
        }
        if (StrokeMath::distancePointToSegment(screenPos, p0, p1) <= 16.0) {
            beginSelectionDrag(worldPos);
            return;
        }
    } else if (const Stroke* selShape = singleSelectedRect()) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF screenPos = origin + worldPos * ppm;
        const QPointF rotHandle = rectRotateHandleScreenPos(*selShape, origin, ppm);
        if (std::hypot(screenPos.x() - rotHandle.x(), screenPos.y() - rotHandle.y()) <= 20.0) {
            beginRectRotate(worldPos);
            return;
        }
        const bool isEll = (selShape->shapeKind == StrokeShapeKind::Ellipse);
        const auto handlesMm = isEll
                                   ? ShapeRecognizer::ellipseAxisHandlesMm(
                                         selShape->shapeCenterMm, selShape->shapeHalfW,
                                         selShape->shapeHalfH, selShape->shapeAngleRad)
                                   : ShapeRecognizer::rectCornersMm(
                                         selShape->shapeCenterMm, selShape->shapeHalfW,
                                         selShape->shapeHalfH, selShape->shapeAngleRad);
        QPolygonF polyMm;
        for (int i = 0; i < 4; ++i) {
            const QPointF cPx = origin + handlesMm[i] * ppm;
            if (std::hypot(screenPos.x() - cPx.x(), screenPos.y() - cPx.y()) <= 20.0) {
                beginRectCornerResize(i, worldPos);
                return;
            }
            polyMm.append(handlesMm[i]);
        }
        bool inside = false;
        if (isEll) {
            const QPointF rel = worldPos - selShape->shapeCenterMm;
            const qreal c = std::cos(selShape->shapeAngleRad);
            const qreal sn = std::sin(selShape->shapeAngleRad);
            const qreal lx = (rel.x() * c + rel.y() * sn) / std::max(1.0, selShape->shapeHalfW);
            const qreal ly = (-rel.x() * sn + rel.y() * c) / std::max(1.0, selShape->shapeHalfH);
            inside = (lx * lx + ly * ly) <= 1.15;
        } else {
            inside = polyMm.containsPoint(worldPos, Qt::OddEvenFill);
        }
        if (inside) {
            beginSelectionDrag(worldPos);
            return;
        }
    } else if (!m_selectedIndices.empty() && !m_selectionBoundsMm.isEmpty()) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF screenPos = origin + worldPos * ppm;
        const QPointF handlePos = rotationHandleScreenPos(origin, ppm);
        if (std::hypot(screenPos.x() - handlePos.x(), screenPos.y() - handlePos.y()) <= 20.0) {
            beginSelectionRotate(worldPos);
            return;
        }
        const QRectF boxScreen(origin + m_selectionBoundsMm.topLeft() * ppm,
                               QSizeF(m_selectionBoundsMm.width() * ppm,
                                      m_selectionBoundsMm.height() * ppm));
        const QRectF paddedBox = boxScreen.adjusted(-6.0, -6.0, 6.0, 6.0);
        const QPointF boxCorners[4] = {
            paddedBox.topLeft(),
            paddedBox.topRight(),
            paddedBox.bottomRight(),
            paddedBox.bottomLeft()
        };
        for (int i = 0; i < 4; ++i) {
            if (std::hypot(screenPos.x() - boxCorners[i].x(), screenPos.y() - boxCorners[i].y()) <= 20.0) {
                beginSelectionScale(i, worldPos);
                return;
            }
        }
        if (m_selectionBoundsMm.adjusted(-3.0, -3.0, 3.0, 3.0).contains(worldPos)) {
            beginSelectionDrag(worldPos);
            return;
        }
    }
    clearSelection();
    m_isSelectingLasso = true;
    m_lassoWorldPoints.clear();
    m_lassoWorldPoints.append(worldPos);
    update();
}

void Canvas::continueLassoSelect(const QPointF& worldPos) {
    if (m_isDraggingImage) {
        continueImageDrag(worldPos);
        return;
    }
    if (m_editingImageCorner >= 0) {
        continueImageResize(worldPos);
        return;
    }
    if (m_isRotatingImage) {
        continueImageRotate(worldPos);
        return;
    }
    if (m_editingLineEndpoint >= 0) {
        continueLineEndpointEdit(worldPos);
        return;
    }
    if (m_editingRectCorner >= 0) {
        continueRectCornerResize(worldPos);
        return;
    }
    if (m_isRotatingRect) {
        continueRectRotate(worldPos);
        return;
    }
    if (m_isRotatingSelection) {
        continueSelectionRotate(worldPos);
        return;
    }
    if (m_scalingSelectionCorner >= 0) {
        continueSelectionScale(worldPos);
        return;
    }
    if (m_isDraggingSelection) {
        continueSelectionDrag(worldPos);
        return;
    }
    if (!m_isSelectingLasso) {
        return;
    }
    if (m_lassoWorldPoints.isEmpty() ||
        std::hypot(worldPos.x() - m_lassoWorldPoints.back().x(),
                   worldPos.y() - m_lassoWorldPoints.back().y()) >= 0.4) {
        m_lassoWorldPoints.append(worldPos);
    }
    update();
}

void Canvas::endLassoSelect() {
    if (m_isDraggingImage) {
        endImageDrag();
        return;
    }
    if (m_editingImageCorner >= 0) {
        endImageResize();
        return;
    }
    if (m_isRotatingImage) {
        endImageRotate();
        return;
    }
    if (m_editingLineEndpoint >= 0) {
        endLineEndpointEdit();
        return;
    }
    if (m_editingRectCorner >= 0) {
        endRectCornerResize();
        return;
    }
    if (m_isRotatingRect) {
        endRectRotate();
        return;
    }
    if (m_isRotatingSelection) {
        endSelectionRotate();
        return;
    }
    if (m_scalingSelectionCorner >= 0) {
        endSelectionScale();
        return;
    }
    if (m_isDraggingSelection) {
        endSelectionDrag();
        return;
    }
    if (!m_isSelectingLasso) {
        return;
    }
    m_isSelectingLasso = false;

    m_selectedIndices.clear();
    m_lassoRegionMm = QRectF();
    const QRectF lassoBounds = m_lassoWorldPoints.boundingRect();
    const bool isSingleTap =
        !m_lassoWorldPoints.isEmpty() &&
        lassoBounds.width() < 2.2 && lassoBounds.height() < 2.2;

    if (!isSingleTap && m_lassoWorldPoints.size() >= 3) {
        for (size_t i = 0; i < m_strokes.size(); ++i) {
            if (!lassoBounds.intersects(StrokeMath::paddedBoundsMm(m_strokes[i]))) {
                continue;
            }
            if (StrokeMath::strokeSurroundedByLoop(m_strokes[i], m_lassoWorldPoints)) {
                m_selectedIndices.push_back(i);
            }
        }

        // If the lasso completely surrounded an image/PDF (and no strokes), select that image
        // so the user can immediately resize, move, rotate, copy, or Ask AI on it!
        if (m_selectedIndices.empty()) {
            const QRectF paddedLoop = lassoBounds.adjusted(-6.0, -6.0, 6.0, 6.0);
            for (int i = static_cast<int>(m_images.size()) - 1; i >= 0; --i) {
                const CanvasImage& ci = m_images[static_cast<size_t>(i)];
                const auto corners = ShapeRecognizer::rectCornersMm(
                    ci.centerMm, ci.halfW, ci.halfH, ci.angleRad);
                QPolygonF poly;
                for (const QPointF& c : corners) poly.append(c);
                if (paddedLoop.contains(poly.boundingRect())) {
                    m_selectedImageIndex = i;
                    break;
                }
            }
        }

        // Also enable AI Region Crop whenever the user circles a piece of a PDF, image,
        // or strokes (even if no complete stroke or whole image was surrounded!).
        bool hitsContent = !m_selectedIndices.empty();
        if (!hitsContent && m_selectedImageIndex < 0) {
            for (const CanvasImage& ci : m_images) {
                const qreal d = std::hypot(ci.halfW, ci.halfH);
                const QRectF aabb(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
                if (lassoBounds.intersects(aabb)) {
                    hitsContent = true;
                    break;
                }
            }
        }
        if (!hitsContent && m_selectedImageIndex < 0) {
            for (const Stroke& s : m_strokes) {
                if (lassoBounds.intersects(StrokeMath::paddedBoundsMm(s))) {
                    hitsContent = true;
                    break;
                }
            }
        }
        if (m_selectedImageIndex < 0 && hitsContent &&
            lassoBounds.width() >= 3.0 && lassoBounds.height() >= 3.0) {
            m_lassoRegionMm = lassoBounds;
        }
    }

    if (isSingleTap && m_selectedIndices.empty()) {
        const int hitImg = hitTestImageAt(m_lassoWorldPoints.first());
        if (hitImg >= 0) {
            m_selectedImageIndex = hitImg;
            m_showPasteBarAtAnchor = false;
        } else if (!m_clipboardStrokes.empty() || !m_clipboardImage.isNull()) {
            m_pasteAnchorWorldMm = m_lassoWorldPoints.first();
            m_showPasteBarAtAnchor = true;
        } else {
            m_showPasteBarAtAnchor = false;
        }
    } else {
        m_showPasteBarAtAnchor = false;
    }
    m_lassoWorldPoints.clear();
    recomputeSelectionBounds();
    update();
}

void Canvas::liftSelectionToDragging() {
    if (m_selectedIndices.empty()) {
        return;
    }
    m_lassoRegionMm = QRectF();
    pushUndoSnapshot(m_strokes);

    std::vector<bool> picked(m_strokes.size(), false);
    QRectF dirtyWorldMm;
    bool hasDirty = false;
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            picked[idx] = true;
            const QRectF box = StrokeMath::paddedBoundsMm(m_strokes[idx]).adjusted(-1.5, -1.5, 1.5, 1.5);
            dirtyWorldMm = hasDirty ? dirtyWorldMm.united(box) : box;
            hasDirty = true;
        }
    }

    m_draggingStrokes.clear();
    std::vector<Stroke> remaining;
    remaining.reserve(m_strokes.size());
    for (size_t i = 0; i < m_strokes.size(); ++i) {
        if (picked[i]) {
            m_draggingStrokes.push_back(std::move(m_strokes[i]));
        } else {
            remaining.push_back(std::move(m_strokes[i]));
        }
    }
    m_strokes = std::move(remaining);
    m_selectedIndices.clear();

    if (m_strokes.empty()) {
        resetInkCache();
        m_inkCacheDirty = false;
    } else if (hasDirty) {
        eraseRegionFromCache(dirtyWorldMm);
    } else {
        m_inkCacheDirty = true;
    }
}

void Canvas::finishSelectionTransform() {
    m_selectedIndices.clear();
    for (Stroke& s : m_draggingStrokes) {
        stampStrokeToCache(s);
        m_selectedIndices.push_back(m_strokes.size());
        m_strokes.push_back(std::move(s));
    }
    m_draggingStrokes.clear();
    m_rotateOriginalStrokes.clear();
    m_scaleOriginalStrokes.clear();
    recomputeSelectionBounds();
    update();
}

void Canvas::beginSelectionDrag(const QPointF& worldPos) {
    if (m_selectedIndices.empty()) {
        return;
    }
    liftSelectionToDragging();
    m_isDraggingSelection = true;
    m_lastDragWorldPos = worldPos;
    update();
}

void Canvas::continueSelectionDrag(const QPointF& worldPos) {
    if (!m_isDraggingSelection) {
        return;
    }
    const QPointF delta = worldPos - m_lastDragWorldPos;
    m_lastDragWorldPos = worldPos;
    if (delta.isNull()) {
        return;
    }
    for (Stroke& s : m_draggingStrokes) {
        for (StrokePoint& pt : s.points) {
            pt.pos += delta;
        }
        s.boundsMm.translate(delta);
        if (s.shapeKind == StrokeShapeKind::Rectangle ||
            s.shapeKind == StrokeShapeKind::Ellipse) {
            s.shapeCenterMm += delta;
        }
    }
    m_selectionBoundsMm.translate(delta);
    update();
}

void Canvas::endSelectionDrag() {
    if (!m_isDraggingSelection) {
        return;
    }
    m_isDraggingSelection = false;
    finishSelectionTransform();
}

void Canvas::beginSelectionRotate(const QPointF& worldPos) {
    if (m_selectedIndices.empty()) {
        return;
    }
    m_rotateCenterMm = m_selectionBoundsMm.center();
    m_rotateStartAngleRad = std::atan2(worldPos.y() - m_rotateCenterMm.y(),
                                       worldPos.x() - m_rotateCenterMm.x());
    m_rotateCurrentAngleDeg = 0.0;
    liftSelectionToDragging();
    m_rotateOriginalStrokes = m_draggingStrokes;
    m_isRotatingSelection = true;
    update();
}

void Canvas::continueSelectionRotate(const QPointF& worldPos) {
    if (!m_isRotatingSelection) {
        return;
    }
    const qreal curAngle = std::atan2(worldPos.y() - m_rotateCenterMm.y(),
                                      worldPos.x() - m_rotateCenterMm.x());
    const qreal deltaRad = curAngle - m_rotateStartAngleRad;
    m_rotateCurrentAngleDeg = deltaRad * (180.0 / 3.14159265358979323846);

    const qreal cosA = std::cos(deltaRad);
    const qreal sinA = std::sin(deltaRad);

    for (size_t sIdx = 0; sIdx < m_rotateOriginalStrokes.size(); ++sIdx) {
        const Stroke& src = m_rotateOriginalStrokes[sIdx];
        Stroke& dst = m_draggingStrokes[sIdx];
        for (size_t pIdx = 0; pIdx < src.points.size(); ++pIdx) {
            const QPointF rel = src.points[pIdx].pos - m_rotateCenterMm;
            dst.points[pIdx].pos = QPointF(
                m_rotateCenterMm.x() + rel.x() * cosA - rel.y() * sinA,
                m_rotateCenterMm.y() + rel.x() * sinA + rel.y() * cosA);
        }
        StrokeMath::recomputeBounds(dst);
    }
    recomputeSelectionBounds();
    update();
}

void Canvas::endSelectionRotate() {
    if (!m_isRotatingSelection) {
        return;
    }
    m_isRotatingSelection = false;
    finishSelectionTransform();
}

void Canvas::beginSelectionScale(int cornerIdx, const QPointF& worldPos) {
    if (m_selectedIndices.empty() || m_selectionBoundsMm.isEmpty() || cornerIdx < 0 || cornerIdx > 3) {
        return;
    }
    // 0=TL, 1=TR, 2=BR, 3=BL -> opposite corner stays anchored cleanly!
    const QPointF corners[4] = {
        m_selectionBoundsMm.topLeft(),
        m_selectionBoundsMm.topRight(),
        m_selectionBoundsMm.bottomRight(),
        m_selectionBoundsMm.bottomLeft()
    };
    m_scaleOrigCornerMm = corners[cornerIdx];
    m_scaleAnchorMm = corners[(cornerIdx + 2) % 4];
    m_scaleCurrentFactor = 1.0;
    liftSelectionToDragging();
    m_scaleOriginalStrokes = m_draggingStrokes;
    m_scalingSelectionCorner = cornerIdx;
    continueSelectionScale(worldPos);
}

void Canvas::continueSelectionScale(const QPointF& worldPos) {
    if (m_scalingSelectionCorner < 0 || m_scaleOriginalStrokes.empty()) {
        return;
    }
    const QPointF origVec = m_scaleOrigCornerMm - m_scaleAnchorMm;
    const qreal origLenSq = origVec.x() * origVec.x() + origVec.y() * origVec.y();
    qreal factor = 1.0;
    if (origLenSq > 1.0) {
        const QPointF curVec = worldPos - m_scaleAnchorMm;
        const qreal proj = (curVec.x() * origVec.x() + curVec.y() * origVec.y()) / origLenSq;
        factor = std::clamp(proj, 0.15, 8.0);
    } else {
        const qreal curLen = std::hypot(worldPos.x() - m_scaleAnchorMm.x(),
                                        worldPos.y() - m_scaleAnchorMm.y());
        factor = std::clamp(curLen / 10.0, 0.15, 8.0);
    }
    m_scaleCurrentFactor = factor;

    for (size_t sIdx = 0; sIdx < m_scaleOriginalStrokes.size(); ++sIdx) {
        const Stroke& src = m_scaleOriginalStrokes[sIdx];
        Stroke& dst = m_draggingStrokes[sIdx];
        dst.baseWidth = std::clamp(src.baseWidth * factor, 0.18, 12.0);
        for (size_t pIdx = 0; pIdx < src.points.size(); ++pIdx) {
            dst.points[pIdx].pos = m_scaleAnchorMm + (src.points[pIdx].pos - m_scaleAnchorMm) * factor;
        }
        if (src.shapeKind == StrokeShapeKind::Rectangle ||
            src.shapeKind == StrokeShapeKind::Ellipse) {
            dst.shapeCenterMm = m_scaleAnchorMm + (src.shapeCenterMm - m_scaleAnchorMm) * factor;
            dst.shapeHalfW = std::max(1.0, src.shapeHalfW * factor);
            dst.shapeHalfH = std::max(1.0, src.shapeHalfH * factor);
        }
        StrokeMath::recomputeBounds(dst);
    }
    recomputeSelectionBounds();
    update();
}

void Canvas::endSelectionScale() {
    if (m_scalingSelectionCorner < 0) {
        return;
    }
    m_scalingSelectionCorner = -1;
    finishSelectionTransform();
}

void Canvas::beginLineEndpointEdit(int endpointIdx, const QPointF& worldPos) {
    if (m_selectedIndices.size() != 1 || (endpointIdx != 0 && endpointIdx != 1)) {
        return;
    }
    liftSelectionToDragging();
    m_editingLineEndpoint = endpointIdx;
    continueLineEndpointEdit(worldPos);
}

void Canvas::continueLineEndpointEdit(const QPointF& worldPos) {
    if (m_editingLineEndpoint < 0 || m_draggingStrokes.size() != 1 ||
        m_draggingStrokes[0].points.size() != 2) {
        return;
    }
    const int pivotIdx = 1 - m_editingLineEndpoint;
    const QPointF pivotMm = m_draggingStrokes[0].points[pivotIdx].pos;
    m_draggingStrokes[0].points[m_editingLineEndpoint].pos =
        snapEndpointRelativeToPivot(pivotMm, worldPos,
                                    m_snapLineAngleDeg, m_snapLineAxisLocked);
    StrokeMath::recomputeBounds(m_draggingStrokes[0]);
    recomputeSelectionBounds();
    update();
}

void Canvas::endLineEndpointEdit() {
    if (m_editingLineEndpoint < 0) {
        return;
    }
    m_editingLineEndpoint = -1;
    finishSelectionTransform();
}

void Canvas::beginRectCornerResize(int cornerIdx, const QPointF& worldPos) {
    if (m_selectedIndices.size() != 1 || cornerIdx < 0 || cornerIdx > 3) {
        return;
    }
    const Stroke& s = m_strokes[m_selectedIndices[0]];
    const auto handles = (s.shapeKind == StrokeShapeKind::Ellipse)
                             ? ShapeRecognizer::ellipseAxisHandlesMm(
                                   s.shapeCenterMm, s.shapeHalfW, s.shapeHalfH, s.shapeAngleRad)
                             : ShapeRecognizer::rectCornersMm(
                                   s.shapeCenterMm, s.shapeHalfW, s.shapeHalfH, s.shapeAngleRad);
    m_rectOppCornerMm = handles[(cornerIdx + 2) % 4];
    liftSelectionToDragging();
    m_editingRectCorner = cornerIdx;
    continueRectCornerResize(worldPos);
}

void Canvas::continueRectCornerResize(const QPointF& worldPos) {
    if (m_editingRectCorner < 0 || m_draggingStrokes.size() != 1) {
        return;
    }
    Stroke& s = m_draggingStrokes[0];
    const QPointF diag = worldPos - m_rectOppCornerMm;
    const qreal c = std::cos(s.shapeAngleRad);
    const qreal sn = std::sin(s.shapeAngleRad);
    const qreal p = s.points.empty() ? 0.5 : s.points.front().pressure;

    if (s.shapeKind == StrokeShapeKind::Ellipse) {
        // Handles: 0 = top, 1 = right, 2 = bottom, 3 = left.
        if (m_editingRectCorner == 0 || m_editingRectCorner == 2) {
            // Stretch/compress along local Y axis (-sin, cos), anchoring opposite pole.
            const QPointF axisY(-sn, c);
            const qreal proj = diag.x() * axisY.x() + diag.y() * axisY.y();
            qreal newH = std::max(2.0, std::abs(proj) * 0.5);
            if (std::abs(newH - s.shapeHalfW) < std::max(newH, s.shapeHalfW) * 0.045) {
                newH = s.shapeHalfW; // Gentle snap to exact Circle!
            }
            const qreal sign = (proj >= 0.0) ? 1.0 : -1.0;
            s.shapeHalfH = newH;
            s.shapeCenterMm = m_rectOppCornerMm + axisY * (sign * newH);
        } else {
            // Stretch/compress along local X axis (cos, sin), anchoring opposite pole.
            const QPointF axisX(c, sn);
            const qreal proj = diag.x() * axisX.x() + diag.y() * axisX.y();
            qreal newW = std::max(2.0, std::abs(proj) * 0.5);
            if (std::abs(newW - s.shapeHalfH) < std::max(newW, s.shapeHalfH) * 0.045) {
                newW = s.shapeHalfH; // Gentle snap to exact Circle!
            }
            const qreal sign = (proj >= 0.0) ? 1.0 : -1.0;
            s.shapeHalfW = newW;
            s.shapeCenterMm = m_rectOppCornerMm + axisX * (sign * newW);
        }
        s.points = ShapeRecognizer::buildEllipseStrokePoints(
            s.shapeCenterMm, s.shapeHalfW, s.shapeHalfH, s.shapeAngleRad, p);
    } else {
        const qreal localW = diag.x() * c + diag.y() * sn;
        const qreal localH = -diag.x() * sn + diag.y() * c;

        s.shapeHalfW = std::max(2.0, std::abs(localW) * 0.5);
        s.shapeHalfH = std::max(2.0, std::abs(localH) * 0.5);
        s.shapeCenterMm = 0.5 * (m_rectOppCornerMm + worldPos);
        s.points = ShapeRecognizer::buildRectStrokePoints(
            s.shapeCenterMm, s.shapeHalfW, s.shapeHalfH, s.shapeAngleRad, p);
    }
    StrokeMath::recomputeBounds(s);
    recomputeSelectionBounds();
    update();
}

void Canvas::endRectCornerResize() {
    if (m_editingRectCorner < 0) {
        return;
    }
    m_editingRectCorner = -1;
    finishSelectionTransform();
}

void Canvas::beginRectRotate(const QPointF& worldPos) {
    if (m_selectedIndices.size() != 1) {
        return;
    }
    const Stroke& s = m_strokes[m_selectedIndices[0]];
    m_rotateCenterMm = s.shapeCenterMm;
    m_rectInitAngleRad = s.shapeAngleRad;
    m_rotateStartAngleRad = std::atan2(worldPos.y() - m_rotateCenterMm.y(),
                                       worldPos.x() - m_rotateCenterMm.x());
    liftSelectionToDragging();
    m_isRotatingRect = true;
    continueRectRotate(worldPos);
}

void Canvas::continueRectRotate(const QPointF& worldPos) {
    if (!m_isRotatingRect || m_draggingStrokes.size() != 1) {
        return;
    }
    constexpr qreal kRadToDeg = 180.0 / 3.14159265358979323846;
    constexpr qreal kDegToRad = 3.14159265358979323846 / 180.0;

    Stroke& s = m_draggingStrokes[0];
    const qreal curAngle = std::atan2(worldPos.y() - m_rotateCenterMm.y(),
                                      worldPos.x() - m_rotateCenterMm.x());
    qreal rawAngleRad = m_rectInitAngleRad + (curAngle - m_rotateStartAngleRad);
    qreal angleDeg = -rawAngleRad * kRadToDeg;
    while (angleDeg > 180.0) angleDeg -= 360.0;
    while (angleDeg < -180.0) angleDeg += 360.0;

    const qreal nearest45 = std::round(angleDeg / 45.0) * 45.0;
    m_snapLineAxisLocked = (std::abs(angleDeg - nearest45) <= 2.5);
    if (m_snapLineAxisLocked) {
        angleDeg = nearest45;
        if (std::abs(angleDeg + 180.0) < 0.01) angleDeg = 180.0;
        rawAngleRad = -angleDeg * kDegToRad;
    }
    m_snapLineAngleDeg = angleDeg;

    s.shapeAngleRad = rawAngleRad;
    const qreal p = s.points.empty() ? 0.5 : s.points.front().pressure;
    s.points = (s.shapeKind == StrokeShapeKind::Ellipse)
                   ? ShapeRecognizer::buildEllipseStrokePoints(
                         s.shapeCenterMm, s.shapeHalfW, s.shapeHalfH, s.shapeAngleRad, p)
                   : ShapeRecognizer::buildRectStrokePoints(
                         s.shapeCenterMm, s.shapeHalfW, s.shapeHalfH, s.shapeAngleRad, p);
    StrokeMath::recomputeBounds(s);
    recomputeSelectionBounds();
    update();
}

void Canvas::endRectRotate() {
    if (!m_isRotatingRect) {
        return;
    }
    m_isRotatingRect = false;
    finishSelectionTransform();
}

// --- Input Events ---

void Canvas::tabletEvent(QTabletEvent* event) {
    if (!m_isDrawing && !m_isErasing && !m_isSelectingLasso &&
        !m_isDraggingSelection && !m_isRotatingSelection &&
        m_scalingSelectionCorner < 0 &&
        m_editingLineEndpoint < 0 && m_editingRectCorner < 0 && !m_isRotatingRect &&
        !m_isDraggingImage && m_editingImageCorner < 0 && !m_isRotatingImage &&
        !m_isPenPanning && m_draggingAudioPinIndex < 0 &&
        childAt(event->position().toPoint()) != nullptr) {
        event->ignore();
        return;
    }

    m_hasSeenPen = true;
    m_lastPenTimer.restart();

    const bool physicalEraser = (event->pointerType() == QPointingDevice::PointerType::Eraser);
    const Qt::MouseButtons activeButtons = event->buttons() | event->button();
    const Qt::MouseButtons newlyPressedButtons = activeButtons & ~m_prevHoverButtons;
    const bool newlyPressedEraser = physicalEraser && !m_prevHoverEraser;
    m_prevHoverButtons = event->buttons();
    m_prevHoverEraser = physicalEraser;

    if (m_detectingSlot != 0) {
        int detectedCode = 0;
        QString label;
        const Qt::MouseButton candidates[] = {
            Qt::RightButton, Qt::MiddleButton, Qt::BackButton, Qt::ForwardButton,
            Qt::ExtraButton3, Qt::ExtraButton4
        };
        for (Qt::MouseButton btn : candidates) {
            if (activeButtons & btn) {
                detectedCode = static_cast<int>(btn);
                switch (btn) {
                case Qt::RightButton:   label = "Right Button"; break;
                case Qt::MiddleButton:  label = "Middle Button"; break;
                case Qt::BackButton:    label = "Back Button"; break;
                case Qt::ForwardButton: label = "Forward Button"; break;
                default:                label = QString("Extra (%1)").arg(detectedCode); break;
                }
                break;
            }
        }
        if (detectedCode == 0 && physicalEraser) {
            detectedCode = -1;
            label = "Eraser Signal";
        }
        if (detectedCode != 0) {
            const int slot = m_detectingSlot;
            m_detectingSlot = 0;
            m_buttonBindings[slot - 1].code = detectedCode;
            emit penButtonDetected(slot, detectedCode, label);
        }
        event->accept();
        return;
    }

    stopInertia(false);
    m_isPanningTouch = false;
    m_isPinching = false;
    m_panTouchId = -1;
    m_pinchId0 = -1;
    m_pinchId1 = -1;

    const QPointF worldPos = screenToWorld(event->position());

    auto resolveButtonAction = [&]() -> std::optional<PenButtonAction> {
        for (int i = 0; i < 2; ++i) {
            const PenButtonBinding& b = m_buttonBindings[i];
            if (b.code == 0 || b.action == PenButtonAction::None) {
                continue;
            }
            if ((b.code == -1 && physicalEraser) ||
                (b.code > 0 && (activeButtons & static_cast<Qt::MouseButton>(b.code)))) {
                return b.action;
            }
        }
        if (physicalEraser && m_buttonBindings[2].action != PenButtonAction::None) {
            return m_buttonBindings[2].action;
        }
        return std::nullopt;
    };

    if (m_buttonToggleMode && !m_isDrawing && !m_isErasing &&
        !m_isSelectingLasso && !m_isDraggingSelection && !m_isPenPanning &&
        (event->type() == QEvent::TabletMove || event->type() == QEvent::TabletPress) &&
        (!m_lastToggleTimer.isValid() || m_lastToggleTimer.elapsed() > 220)) {
        for (int i = 0; i < 2; ++i) {
            const PenButtonBinding& b = m_buttonBindings[i];
            if (b.code == 0 || b.action == PenButtonAction::None) {
                continue;
            }
            const bool justPressed =
                (b.code == -1 && newlyPressedEraser) ||
                (b.code > 0 && (newlyPressedButtons & static_cast<Qt::MouseButton>(b.code)));
            if (!justPressed) {
                continue;
            }
            m_lastToggleTimer.restart();
            if (b.action == PenButtonAction::Eraser) {
                const ToolMode next = (m_toolMode == ToolMode::Eraser) ? ToolMode::Pen : ToolMode::Eraser;
                setToolMode(next);
                emit toolModeChanged(next);
                showToast(next == ToolMode::Eraser ? "Eraser" : "Pen");
                event->accept();
                return;
            }
            if (b.action == PenButtonAction::LassoSelect) {
                const ToolMode next = (m_toolMode == ToolMode::Lasso) ? ToolMode::Pen : ToolMode::Lasso;
                setToolMode(next);
                emit toolModeChanged(next);
                showToast(next == ToolMode::Lasso ? "Lasso" : "Pen");
                event->accept();
                return;
            }
            if (b.action == PenButtonAction::OpenPenPopup) {
                emit penPopupRequested();
                event->accept();
                return;
            }
            if (b.action == PenButtonAction::OpenEraserPopup) {
                emit eraserPopupRequested();
                event->accept();
                return;
            }
        }
    }

    switch (event->type()) {
    case QEvent::TabletPress: {
        if (m_isDrawing) {
            endStroke();
        }
        m_isPenPanning = false;

        // Check movable Audio Stickers first so tapping with the stylus plays/pauses or drags!
        if (!physicalEraser) {
            bool hitRm = false;
            const int pinIdx = hitTestAudioPin(event->position(), hitRm);
            if (pinIdx >= 0) {
                if (hitRm) {
                    removeAudioPin(m_audioPins[static_cast<size_t>(pinIdx)].id);
                } else {
                    m_draggingAudioPinIndex = pinIdx;
                    m_audioPinPressScreen = event->position();
                    m_audioPinDragStartMm = m_audioPins[static_cast<size_t>(pinIdx)].posMm;
                    m_audioPinMoved = false;
                }
                break;
            }
        }

        if (!m_buttonToggleMode) {
            if (const auto mapped = resolveButtonAction()) {
                switch (*mapped) {
                case PenButtonAction::Eraser:
                    clearSelection();
                    beginErase(worldPos);
                    break;
                case PenButtonAction::LassoSelect:
                    m_isErasing = false;
                    beginLassoSelect(worldPos);
                    break;
                case PenButtonAction::Pan:
                    m_isErasing = false;
                    m_isPenPanning = true;
                    m_lastPenPanPos = event->position();
                    break;
                case PenButtonAction::OpenPenPopup:
                    emit penPopupRequested();
                    break;
                case PenButtonAction::OpenEraserPopup:
                    emit eraserPopupRequested();
                    break;
                case PenButtonAction::None:
                    break;
                }
                break;
            }
        }
        if (m_buttonToggleMode && physicalEraser &&
            m_buttonBindings[0].code != -1 && m_buttonBindings[1].code != -1 &&
            m_buttonBindings[2].action == PenButtonAction::Eraser) {
            clearSelection();
            beginErase(worldPos);
        } else if (m_toolMode == ToolMode::Eraser) {
            clearSelection();
            beginErase(worldPos);
        } else if (m_toolMode == ToolMode::Lasso) {
            m_isErasing = false;
            beginLassoSelect(worldPos);
        } else if (m_toolMode == ToolMode::Laser) {
            m_isErasing = false;
            beginLaser(worldPos);
        } else {
            m_isErasing = false;
            beginStroke(worldPos, event->pressure());
        }
        break;
    }

    case QEvent::TabletMove:
        if (m_draggingAudioPinIndex >= 0 &&
            m_draggingAudioPinIndex < static_cast<int>(m_audioPins.size())) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                const int idx = m_draggingAudioPinIndex;
                const bool moved = m_audioPinMoved;
                m_draggingAudioPinIndex = -1;
                m_audioPinMoved = false;
                if (moved) {
                    emit documentModified();
                    update();
                } else if (idx >= 0 && idx < static_cast<int>(m_audioPins.size())) {
                    emit audioPinPlayRequested(m_audioPins[static_cast<size_t>(idx)].clipId);
                }
            } else {
                const QPointF deltaPx = event->position() - m_audioPinPressScreen;
                if (!m_audioPinMoved && std::hypot(deltaPx.x(), deltaPx.y()) > 9.0) {
                    m_audioPinMoved = true;
                }
                if (m_audioPinMoved) {
                    QPointF origin;
                    qreal ppm = 1.0;
                    computeView(origin, ppm);
                    m_audioPins[static_cast<size_t>(m_draggingAudioPinIndex)].posMm =
                        m_audioPinDragStartMm + deltaPx / ppm;
                    update();
                }
            }
        } else if (m_isPenPanning) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                m_isPenPanning = false;
                m_sharpTimer.stop();
                m_isNavigating = false;
                m_inkCacheDirty = true;
                update();
            } else {
                QPointF origin;
                qreal ppm = 1.0;
                computeView(origin, ppm);
                const QPointF delta = event->position() - m_lastPenPanPos;
                m_lastPenPanPos = event->position();
                m_panMm -= delta / ppm;
                clampPan();
                scheduleSharpRebuild();
            }
        } else if (m_isErasing) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                endErase();
            } else {
                continueErase(worldPos);
            }
        } else if (m_isLaserDrawing) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                endLaser();
            } else {
                continueLaser(worldPos);
            }
        } else if (m_isSelectingLasso || m_isDraggingSelection ||
                   m_isRotatingSelection || m_scalingSelectionCorner >= 0 || m_editingLineEndpoint >= 0 ||
                   m_editingRectCorner >= 0 || m_isRotatingRect ||
                   m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                endLassoSelect();
            } else {
                continueLassoSelect(worldPos);
            }
        } else if (m_isDrawing) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                endStroke();
            } else {
                continueStroke(worldPos, event->pressure());
            }
        }
        break;

    case QEvent::TabletRelease:
        if (m_draggingAudioPinIndex >= 0) {
            const int idx = m_draggingAudioPinIndex;
            const bool moved = m_audioPinMoved;
            m_draggingAudioPinIndex = -1;
            m_audioPinMoved = false;
            if (moved) {
                emit documentModified();
                update();
            } else if (idx >= 0 && idx < static_cast<int>(m_audioPins.size())) {
                emit audioPinPlayRequested(m_audioPins[static_cast<size_t>(idx)].clipId);
            }
        } else if (m_isPenPanning) {
            m_isPenPanning = false;
            m_sharpTimer.stop();
            m_isNavigating = false;
            update();
        } else if (m_isErasing) {
            endErase();
        } else if (m_isLaserDrawing) {
            endLaser();
        } else if (m_isSelectingLasso || m_isDraggingSelection ||
                   m_isRotatingSelection || m_scalingSelectionCorner >= 0 || m_editingLineEndpoint >= 0 ||
                   m_editingRectCorner >= 0 || m_isRotatingRect ||
                   m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage) {
            endLassoSelect();
        } else {
            endStroke();
        }
        break;

    default:
        break;
    }

    event->accept();
}

void Canvas::mousePressEvent(QMouseEvent* event) {
    if (event->source() != Qt::MouseEventNotSynthesized) {
        event->ignore();
        return;
    }
    stopInertia(false);
    if (event->button() == Qt::MiddleButton) {
        m_isMiddlePanning = true;
        m_lastMousePanPos = event->position();
        event->accept();
    } else if (event->button() == Qt::LeftButton) {
        bool hitRm = false;
        const int pinIdx = hitTestAudioPin(event->position(), hitRm);
        if (pinIdx >= 0) {
            if (hitRm) {
                removeAudioPin(m_audioPins[static_cast<size_t>(pinIdx)].id);
            } else {
                m_draggingAudioPinIndex = pinIdx;
                m_audioPinPressScreen = event->position();
                m_audioPinDragStartMm = m_audioPins[static_cast<size_t>(pinIdx)].posMm;
                m_audioPinMoved = false;
            }
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Eraser) {
            clearSelection();
            beginErase(screenToWorld(event->position()));
        } else if (m_toolMode == ToolMode::Lasso) {
            beginLassoSelect(screenToWorld(event->position()));
        } else if (m_toolMode == ToolMode::Laser) {
            beginLaser(screenToWorld(event->position()));
        } else {
            beginStroke(screenToWorld(event->position()), 0.55);
        }
        event->accept();
    } else if (event->button() == Qt::RightButton) {
        clearSelection();
        beginErase(screenToWorld(event->position()));
        event->accept();
    }
}

void Canvas::mouseMoveEvent(QMouseEvent* event) {
    if (event->source() != Qt::MouseEventNotSynthesized) {
        event->ignore();
        return;
    }
    if (m_draggingAudioPinIndex >= 0 &&
        m_draggingAudioPinIndex < static_cast<int>(m_audioPins.size())) {
        const QPointF deltaPx = event->position() - m_audioPinPressScreen;
        if (!m_audioPinMoved && std::hypot(deltaPx.x(), deltaPx.y()) > 9.0) {
            m_audioPinMoved = true;
        }
        if (m_audioPinMoved) {
            QPointF origin;
            qreal ppm = 1.0;
            computeView(origin, ppm);
            m_audioPins[static_cast<size_t>(m_draggingAudioPinIndex)].posMm =
                m_audioPinDragStartMm + deltaPx / ppm;
            update();
        }
        event->accept();
    } else if (m_isMiddlePanning) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF delta = event->position() - m_lastMousePanPos;
        m_lastMousePanPos = event->position();
        const QPointF stepMm = -delta / ppm;
        m_panMm += stepMm;
        m_lastPanDeltaMm = stepMm;
        clampPan();
        scheduleSharpRebuild();
        event->accept();
    } else if (m_isErasing) {
        continueErase(screenToWorld(event->position()));
        event->accept();
    } else if (m_isLaserDrawing) {
        continueLaser(screenToWorld(event->position()));
        event->accept();
    } else if (m_isSelectingLasso || m_isDraggingSelection ||
               m_isRotatingSelection || m_editingLineEndpoint >= 0 ||
               m_editingRectCorner >= 0 || m_isRotatingRect ||
               m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage) {
        continueLassoSelect(screenToWorld(event->position()));
        event->accept();
    } else if (m_isDrawing) {
        continueStroke(screenToWorld(event->position()), 0.55);
        event->accept();
    }
}

void Canvas::mouseReleaseEvent(QMouseEvent* event) {
    if (event->source() != Qt::MouseEventNotSynthesized) {
        event->ignore();
        return;
    }
    if (event->button() == Qt::LeftButton && m_draggingAudioPinIndex >= 0) {
        const int idx = m_draggingAudioPinIndex;
        const bool moved = m_audioPinMoved;
        m_draggingAudioPinIndex = -1;
        m_audioPinMoved = false;
        if (moved) {
            emit documentModified();
            update();
        } else if (idx >= 0 && idx < static_cast<int>(m_audioPins.size())) {
            emit audioPinPlayRequested(m_audioPins[static_cast<size_t>(idx)].clipId);
        }
        event->accept();
    } else if (event->button() == Qt::MiddleButton && m_isMiddlePanning) {
        m_isMiddlePanning = false;
        m_sharpTimer.stop();
        m_isNavigating = false;
        update();
        event->accept();
    } else if ((event->button() == Qt::RightButton || event->button() == Qt::LeftButton) &&
               m_isErasing) {
        endErase();
        event->accept();
    } else if (event->button() == Qt::LeftButton && m_isLaserDrawing) {
        endLaser();
        event->accept();
    } else if (event->button() == Qt::LeftButton &&
               (m_isSelectingLasso || m_isDraggingSelection ||
                m_isRotatingSelection || m_editingLineEndpoint >= 0 ||
                m_editingRectCorner >= 0 || m_isRotatingRect ||
                m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage)) {
        endLassoSelect();
        event->accept();
    } else if (event->button() == Qt::LeftButton && m_isDrawing) {
        endStroke();
        event->accept();
    }
}

void Canvas::wheelEvent(QWheelEvent* event) {
    stopInertia(false);
    if (event->modifiers() & Qt::ControlModifier) {
        if (!m_zoomLocked) {
            const qreal deltaY = event->angleDelta().y();
            if (std::abs(deltaY) > 0.0) {
                zoomAround(event->position(), std::pow(1.0015, deltaY));
                scheduleSharpRebuild();
            }
        }
        event->accept();
        return;
    }

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    QPointF deltaScreen = event->pixelDelta();
    if (deltaScreen.isNull()) {
        deltaScreen = QPointF(event->angleDelta()) * 0.5;
    }
    if (!deltaScreen.isNull()) {
        const QPointF stepMm = -deltaScreen / ppm;
        m_panMm += stepMm;
        m_lastPanDeltaMm = stepMm;
        clampPan();
        scheduleSharpRebuild();
    }
    event->accept();
}

void Canvas::keyPressEvent(QKeyEvent* event) {
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Z) {
        if (event->modifiers() & Qt::ShiftModifier) {
            redo();
        } else {
            undo();
        }
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Y) {
        redo();
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_0) {
        resetView();
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Home) {
        goToCenter();
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_C) {
        copySelection();
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_D) {
        duplicateSelection();
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_V) {
        pasteClipboard();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) &&
        (!m_selectedIndices.empty() || !m_draggingStrokes.empty() ||
         m_selectedImageIndex >= 0 || !m_lassoRegionMm.isEmpty())) {
        deleteSelection();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool Canvas::event(QEvent* e) {
    auto resetTouchIds = [this]() {
        m_isPanningTouch = false;
        m_isPinching = false;
        m_panTouchId = -1;
        m_pinchId0 = -1;
        m_pinchId1 = -1;
    };

    switch (e->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate: {
        auto* touchEvent = static_cast<QTouchEvent*>(e);
        const auto& pts = touchEvent->points();

        if (e->type() == QEvent::TouchBegin) {
            m_gestureMaxFingers = 0;
            m_gestureMaxMovePx = 0.0;
            m_gestureSawPalm = false;
            m_gestureTimer.restart();
            for (int i = 0; i < 4; ++i) {
                m_gestureIds[i] = -1;
            }
            if (m_inertiaTimer.isActive()) {
                stopInertia(true);
            }
        }

        // Count distinct finger IDs across the whole tap (handles staggered
        // 3-finger landings where finger 1 lifts a few ms before finger 3 lands).
        for (const auto& pt : pts) {
            if (looksLikePalm(pt)) {
                m_gestureSawPalm = true;
            }
            int slot = -1;
            for (int j = 0; j < 4; ++j) {
                if (m_gestureIds[j] == pt.id()) {
                    slot = j;
                    break;
                }
            }
            if (slot == -1) {
                if (m_gestureMaxFingers < 4) {
                    m_gestureIds[m_gestureMaxFingers] = pt.id();
                    m_gestureStartPos[m_gestureMaxFingers] = pt.position();
                }
                ++m_gestureMaxFingers;
            } else {
                const qreal d = std::hypot(pt.position().x() - m_gestureStartPos[slot].x(),
                                           pt.position().y() - m_gestureStartPos[slot].y());
                m_gestureMaxMovePx = std::max(m_gestureMaxMovePx, d);
            }
        }

        if (m_isDrawing || m_isLaserDrawing || m_isErasing || m_isSelectingLasso ||
            m_isDraggingSelection || m_isRotatingSelection || m_scalingSelectionCorner >= 0 ||
            m_editingLineEndpoint >= 0 || m_editingRectCorner >= 0 || m_isRotatingRect ||
            m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage) {
            resetTouchIds();
            e->accept();
            return true;
        }

        const bool penNearby = m_hasSeenPen && (m_lastPenTimer.elapsed() < kPenPalmCooldownMs);

        if (pts.size() >= 2 && m_audioPinTouchId != -1) {
            if (m_draggingAudioPinIndex >= 0 &&
                m_draggingAudioPinIndex < static_cast<int>(m_audioPins.size())) {
                m_audioPins[static_cast<size_t>(m_draggingAudioPinIndex)].posMm = m_audioPinDragStartMm;
                update();
            }
            m_audioPinTouchId = -1;
            m_draggingAudioPinIndex = -1;
            m_audioPinMoved = false;
        }

        if (pts.size() >= 3) {
            // Don't pinch/pan when 3+ fingers are down (keeps 3-finger Redo rock-steady).
            stopInertia(false);
            resetTouchIds();
            m_panVelocityPxPerSec = QPointF(0.0, 0.0);
            e->accept();
            return true;
        }

        if (pts.size() == 2) {
            stopInertia(false);
            m_isPanningTouch = false;
            m_panTouchId = -1;
            m_panVelocityPxPerSec = QPointF(0.0, 0.0);

            const QEventPoint* p0 = m_isPinching ? findTouchPoint(pts, m_pinchId0) : nullptr;
            const QEventPoint* p1 = m_isPinching ? findTouchPoint(pts, m_pinchId1) : nullptr;

            if (!p0 || !p1) {
                m_isPinching = true;
                m_pinchId0 = pts[0].id();
                m_pinchId1 = pts[1].id();
                m_lastTouchMid = 0.5 * (pts[0].position() + pts[1].position());
                m_lastTouchDist = std::hypot(pts[1].position().x() - pts[0].position().x(),
                                             pts[1].position().y() - pts[0].position().y());
            } else {
                const QPointF mid = 0.5 * (p0->position() + p1->position());
                const qreal dist = std::hypot(p1->position().x() - p0->position().x(),
                                              p1->position().y() - p0->position().y());
                QPointF origin;
                qreal ppm = 1.0;
                computeView(origin, ppm);
                m_panMm -= (mid - m_lastTouchMid) / ppm;
                clampPan();

                if (!m_zoomLocked && m_lastTouchDist > 10.0 && dist > 10.0) {
                    zoomAround(mid, dist / m_lastTouchDist);
                }

                m_lastTouchMid = mid;
                m_lastTouchDist = dist;
                scheduleSharpRebuild();
            }

            e->accept();
            return true;
        }

        if (pts.size() == 1) {
            if (m_isPinching) {
                m_isPinching = false;
                m_pinchId0 = -1;
                m_pinchId1 = -1;
                m_panVelocityPxPerSec = QPointF(0.0, 0.0);
            }
            const QEventPoint& pt = pts[0];
            if (penNearby || looksLikePalm(pt)) {
                m_isPanningTouch = false;
                m_panTouchId = -1;
                e->accept();
                return true;
            }
            // Allow 1-finger tapping/dragging Audio Stickers directly on touchscreens!
            if (e->type() == QEvent::TouchBegin && m_audioPinTouchId == -1) {
                bool hitRm = false;
                const int pinIdx = hitTestAudioPin(pt.position(), hitRm);
                if (pinIdx >= 0) {
                    if (hitRm) {
                        removeAudioPin(m_audioPins[static_cast<size_t>(pinIdx)].id);
                    } else {
                        m_draggingAudioPinIndex = pinIdx;
                        m_audioPinTouchId = pt.id();
                        m_audioPinPressScreen = pt.position();
                        m_audioPinDragStartMm = m_audioPins[static_cast<size_t>(pinIdx)].posMm;
                        m_audioPinMoved = false;
                    }
                    e->accept();
                    return true;
                }
            }
            if (m_audioPinTouchId != -1 && pt.id() == m_audioPinTouchId &&
                m_draggingAudioPinIndex >= 0 &&
                m_draggingAudioPinIndex < static_cast<int>(m_audioPins.size())) {
                const QPointF deltaPx = pt.position() - m_audioPinPressScreen;
                if (!m_audioPinMoved && std::hypot(deltaPx.x(), deltaPx.y()) > 9.0) {
                    m_audioPinMoved = true;
                }
                if (m_audioPinMoved) {
                    QPointF origin;
                    qreal ppm = 1.0;
                    computeView(origin, ppm);
                    m_audioPins[static_cast<size_t>(m_draggingAudioPinIndex)].posMm =
                        m_audioPinDragStartMm + deltaPx / ppm;
                    update();
                }
                e->accept();
                return true;
            }
            if (!m_isPanningTouch || pt.id() != m_panTouchId) {
                m_isPanningTouch = true;
                m_panTouchId = pt.id();
                m_lastSingleTouchPos = pt.position();
                m_panVelocityPxPerSec = QPointF(0.0, 0.0);
                m_touchVelTimer.restart();
            } else {
                const qint64 dtMs = m_touchVelTimer.restart();
                const qreal dtSec = std::max(0.001, dtMs / 1000.0);
                const QPointF delta = pt.position() - m_lastSingleTouchPos;
                m_lastSingleTouchPos = pt.position();
                if (!delta.isNull()) {
                    QPointF origin;
                    qreal ppm = 1.0;
                    computeView(origin, ppm);
                    const QPointF stepMm = -delta / ppm;
                    m_panMm += stepMm;
                    m_lastPanDeltaMm = stepMm;
                    clampPan();
                    const QPointF instVel = delta / dtSec;
                    m_panVelocityPxPerSec = 0.6 * m_panVelocityPxPerSec + 0.4 * instVel;
                    scheduleSharpRebuild();
                }
            }
            e->accept();
            return true;
        }

        resetTouchIds();
        e->accept();
        return true;
    }

    case QEvent::TouchEnd:
    case QEvent::TouchCancel: {
        if (m_audioPinTouchId != -1) {
            const int idx = m_draggingAudioPinIndex;
            const bool moved = m_audioPinMoved;
            m_audioPinTouchId = -1;
            m_draggingAudioPinIndex = -1;
            m_audioPinMoved = false;
            if (e->type() == QEvent::TouchEnd && idx >= 0 &&
                idx < static_cast<int>(m_audioPins.size())) {
                if (moved) {
                    emit documentModified();
                    update();
                } else {
                    emit audioPinPlayRequested(m_audioPins[static_cast<size_t>(idx)].clipId);
                }
            } else if (idx >= 0 && idx < static_cast<int>(m_audioPins.size())) {
                m_audioPins[static_cast<size_t>(idx)].posMm = m_audioPinDragStartMm;
                update();
            }
            resetTouchIds();
            e->accept();
            return true;
        }
        const bool wasSinglePan = m_isPanningTouch && !m_isPinching;
        const int tapFingers = m_gestureMaxFingers;
        const qint64 tapDurationMs = m_gestureTimer.isValid() ? m_gestureTimer.elapsed() : 9999;
        const qreal tapMovePx = m_gestureMaxMovePx;
        const bool sawPalm = m_gestureSawPalm;
        m_gestureMaxFingers = 0;
        m_gestureMaxMovePx = 0.0;
        m_gestureSawPalm = false;
        for (int i = 0; i < 4; ++i) {
            m_gestureIds[i] = -1;
        }
        resetTouchIds();

        const bool debounced =
            m_lastTapActionTimer.isValid() && m_lastTapActionTimer.elapsed() < kTapDebounceMs;
        const bool penActiveNow = m_hasSeenPen && (m_lastPenTimer.elapsed() < 120);

        if (!debounced && !sawPalm && !m_isDrawing && !m_isErasing) {
            // 3-finger tap -> Redo:
            // On Windows 11, when 3-finger touch gestures are enabled, the OS often
            // sends TouchCancel as soon as the 3rd finger touches down (sometimes
            // BEFORE Qt even receives the 3rd point, leaving tapFingers == 2!).
            const bool is3FingerEnd =
                (e->type() == QEvent::TouchEnd && tapFingers == 3);
            const bool is3FingerWinCancel =
                (e->type() == QEvent::TouchCancel &&
                 (tapFingers == 3 || (tapFingers == 2 && isActiveWindow() && !penActiveNow)));

            if ((is3FingerEnd || is3FingerWinCancel) &&
                tapDurationMs < kTap3MaxDurationMs && tapMovePx < kTap3MaxMovePx) {
                m_lastTapActionTimer.restart();
                redo();
                e->accept();
                return true;
            }

            if (e->type() == QEvent::TouchEnd && tapFingers == 2 &&
                tapDurationMs < kTap2MaxDurationMs && tapMovePx < kTap2MaxMovePx) {
                m_lastTapActionTimer.restart();
                undo();
                e->accept();
                return true;
            }
        }

        const bool heldStill = m_touchVelTimer.isValid() && m_touchVelTimer.elapsed() > 80;
        const qreal speed = std::hypot(m_panVelocityPxPerSec.x(), m_panVelocityPxPerSec.y());

        if (e->type() == QEvent::TouchEnd && wasSinglePan && !heldStill &&
            speed >= kMinFlickSpeedPxPerSec) {
            m_sharpTimer.stop();
            m_isNavigating = true;
            syncInertiaInterval();
            m_inertiaClock.restart();
            m_inertiaTimer.start();
        } else {
            m_panVelocityPxPerSec = QPointF(0.0, 0.0);
            if (m_isNavigating) {
                m_sharpTimer.stop();
                m_isNavigating = false;
                update();
            }
        }
        e->accept();
        return true;
    }

    default:
        return QWidget::event(e);
    }
}
