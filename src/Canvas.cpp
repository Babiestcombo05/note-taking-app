#include "Canvas.h"

#include <QColor>
#include <QEvent>
#include <QIcon>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPointingDevice>
#include <QPolygonF>
#include <QPushButton>
#include <QRectF>
#include <QResizeEvent>
#include <QTabletEvent>
#include <QTouchEvent>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <optional>

namespace {
constexpr qreal kMinZoom = 0.25;
constexpr qreal kMaxZoom = 8.0;
constexpr qreal kTopMarginPx = 28.0;
constexpr qint64 kPenPalmCooldownMs = 450;
constexpr qreal kMaxFingerDiameterPx = 38.0;
constexpr qreal kMaxCacheDimPx = 2600.0;
constexpr qreal kCacheOverscanFraction = 0.35;
constexpr size_t kMaxUndoSteps = 40;
constexpr qint64 kTapMaxDurationMs = 280;
constexpr qreal kTapMaxMovePx = 18.0;

// Inertial scrolling tuning constants.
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

StrokePoint lerpStrokePoint(const StrokePoint& a, const StrokePoint& b, qreal t) {
    return StrokePoint{a.pos + (b.pos - a.pos) * t,
                       a.pressure + (b.pressure - a.pressure) * t};
}

// Solves exact intersection parameter(s) t in [0, 1] where segment a->b meets
// the circle (center, radius). Returns true if the segment enters/crosses it.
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

QRectF paddedBoundsMm(const Stroke& stroke) {
    const qreal pad = stroke.baseWidth * 0.75;
    return stroke.boundsMm.adjusted(-pad, -pad, pad, pad);
}

// Exact top-right gear & fullscreen icons now live in main.cpp as siblings of Canvas
// so they are 100% clickable by stylus without ever drawing dots underneath!
} // namespace

Canvas::Canvas(QWidget* parent)
    : QWidget(parent) {
    setMinimumSize(400, 300);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    // Canvas always paints 100% of its pixels every frame, so tell Qt not to
    // erase the background first (eliminates white/gray flashing squares on resize).
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
    setTabletTracking(true);

    // Floating bottom-left pill that appears when roaming away from center.
    m_centerButton = new QPushButton("Back to Center", this);
    m_centerButton->setFixedSize(118, 30);
    m_centerButton->setCursor(Qt::PointingHandCursor);
    m_centerButton->setFocusPolicy(Qt::NoFocus);
    m_centerButton->setStyleSheet(
        "QPushButton {"
        "  background-color: rgba(37, 99, 235, 210);"
        "  color: #FFFFFF;"
        "  font-size: 12px;"
        "  font-weight: 500;"
        "  border: none;"
        "  border-radius: 15px;"
        "}"
        "QPushButton:hover {"
        "  background-color: rgba(29, 78, 216, 235);"
        "}");
    m_centerButton->hide();
    connect(m_centerButton, &QPushButton::clicked, this, &Canvas::goToCenter);

    m_sharpTimer.setSingleShot(true);
    m_sharpTimer.setInterval(120);
    connect(&m_sharpTimer, &QTimer::timeout, this, [this]() {
        m_isNavigating = false;
        m_inkCacheDirty = true;
        update();
    });

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(650);
    connect(&m_toastTimer, &QTimer::timeout, this, [this]() {
        m_toastText.clear();
        update();
    });

    m_inertiaTimer.setInterval(16);
    connect(&m_inertiaTimer, &QTimer::timeout, this, [this]() {
        const qreal dtSec = std::clamp(m_inertiaClock.restart() / 1000.0, 0.001, 0.05);

        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        m_panMm -= (m_panVelocityPxPerSec * dtSec) / ppm;

        const qreal beforeY = m_panMm.y();
        clampPan();
        if (m_paperMode == PaperMode::HalfInfinite && m_panMm.y() != beforeY) {
            // Stop vertical bounce cleanly when hitting the top ceiling (y = 0).
            m_panVelocityPxPerSec.setY(0.0);
        }

        m_panVelocityPxPerSec *= std::exp(-kInertiaFriction * dtSec);

        const qreal speed = std::hypot(m_panVelocityPxPerSec.x(), m_panVelocityPxPerSec.y());
        if (speed < kStopSpeedPxPerSec) {
            stopInertia(true);
            return;
        }
        update();
    });
}

// --- Public toolbar slots ---

void Canvas::setToolMode(ToolMode mode) {
    if (m_toolMode == mode) {
        return;
    }
    if (m_isDraggingSelection) {
        endSelectionDrag();
    }
    m_toolMode = mode;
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

void Canvas::setPaperMode(PaperMode mode) {
    if (m_paperMode == mode) {
        return;
    }
    m_paperMode = mode;
    if (mode == PaperMode::A4 || mode == PaperMode::HalfInfinite || mode == PaperMode::Infinite) {
        m_pageWidthMm = 210.0;
        m_pageHeightMm = 297.0;
    }
    m_inkCache = QPixmap();
    m_inkCacheWorldMm = QRectF();
    m_inkCacheDirty = true;
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;
    if (mode == PaperMode::HalfInfinite) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        m_panMm = QPointF(0.0, halfInfiniteMinPanY(ppm));
    } else {
        m_panMm = QPointF(0.0, 0.0);
    }
    update();
}

void Canvas::setCustomPageSizeMm(qreal widthMm, qreal heightMm) {
    m_pageWidthMm = std::clamp(widthMm, 50.0, 1000.0);
    m_pageHeightMm = std::clamp(heightMm, 50.0, 1000.0);
    m_paperMode = PaperMode::Custom;
    m_inkCache = QPixmap();
    m_inkCacheWorldMm = QRectF();
    m_inkCacheDirty = true;
    goToCenter();
}

void Canvas::setPaperPattern(PaperPattern pattern) {
    if (m_paperPattern == pattern) {
        return;
    }
    m_paperPattern = pattern;
    update();
}

void Canvas::setZoom(qreal zoom) {
    const qreal clamped = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (std::abs(clamped - m_zoom) < 1e-6) {
        return;
    }
    m_zoom = clamped;
    clampPan();
    m_inkCacheDirty = true;
    emit zoomChanged(m_zoom);
    update();
}

void Canvas::setZoomLocked(bool locked) {
    m_zoomLocked = locked;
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

void Canvas::pushAddStrokeUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::AddStroke;
    m_undoStack.push_back(std::move(e));
    if (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
}

void Canvas::pushUndoSnapshot(std::vector<Stroke> snapshot) {
    UndoEntry e;
    e.kind = UndoEntry::Kind::Snapshot;
    e.snapshot = std::move(snapshot);
    m_undoStack.push_back(std::move(e));
    if (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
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
    if (m_isDraggingSelection) {
        endSelectionDrag();
    }
    clearSelection();

    UndoEntry entry = std::move(m_undoStack.back());
    m_undoStack.pop_back();

    if (entry.kind == UndoEntry::Kind::AddStroke && !m_strokes.empty()) {
        Stroke removed = std::move(m_strokes.back());
        m_strokes.pop_back();
        const QRectF box = paddedBoundsMm(removed).adjusted(-1.5, -1.5, 1.5, 1.5);
        if (m_strokes.empty()) {
            m_inkCache = QPixmap();
            m_inkCacheWorldMm = QRectF();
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
        m_inkCache = QPixmap();
        m_inkCacheWorldMm = QRectF();
        m_inkCacheDirty = true;
    }
    showToast("Undo");
}

void Canvas::redo() {
    if (m_redoStack.empty()) {
        return;
    }
    if (m_isDraggingSelection) {
        endSelectionDrag();
    }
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
        m_inkCache = QPixmap();
        m_inkCacheWorldMm = QRectF();
        m_inkCacheDirty = true;
    }
    showToast("Redo");
}

void Canvas::goToCenter() {
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;

    if (m_paperMode == PaperMode::HalfInfinite) {
        // Recenter ONLY horizontally (left-right); keep your vertical scroll position!
        m_panMm.setX(0.0);
    } else {
        // Infinite / A4 / Custom: recenter in every direction.
        m_panMm = QPointF(0.0, 0.0);
    }

    m_inkCacheDirty = true;
    update();
}

void Canvas::resetView() {
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;

    // Respect zoom lock: if locked, only recenter without changing your favorite zoom!
    if (!m_zoomLocked) {
        const qreal oldZoom = m_zoom;
        m_zoom = 1.0;
        if (std::abs(oldZoom - m_zoom) > 1e-6) {
            emit zoomChanged(m_zoom);
        }
    }
    goToCenter();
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
    if (m_paperMode == PaperMode::HalfInfinite) {
        return QPointF(m_pageWidthMm * 0.5, 0.0);
    }
    return QPointF(m_pageWidthMm * 0.5, m_pageHeightMm * 0.5);
}

qreal Canvas::halfInfiniteMinPanY(qreal ppm) const {
    // Prevents scrolling up past y = 0 (keeps top edge at or above kTopMarginPx).
    return (height() * 0.5 - kTopMarginPx) / ppm - m_pageHeightMm * 0.5;
}

void Canvas::clampPan() {
    if (m_paperMode == PaperMode::HalfInfinite) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const qreal minY = halfInfiniteMinPanY(ppm);
        if (m_panMm.y() < minY) {
            m_panMm.setY(minY);
        }
    }
}

QPointF Canvas::screenToWorld(const QPointF& screenPos) const {
    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    return (screenPos - origin) / ppm;
}

void Canvas::zoomAround(const QPointF& anchorScreen, qreal factor) {
    if (m_zoomLocked) {
        return;
    }

    const qreal newZoom = std::clamp(m_zoom * factor, kMinZoom, kMaxZoom);
    if (std::abs(newZoom - m_zoom) < 1e-6) {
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
    clampPan();
    emit zoomChanged(m_zoom);
}

void Canvas::scheduleSharpRebuild() {
    m_isNavigating = true;
    m_sharpTimer.start();
    update();
}

void Canvas::stopInertia(bool rebuildIfNeeded) {
    const bool wasActive = m_inertiaTimer.isActive();
    m_inertiaTimer.stop();
    m_panVelocityPxPerSec = QPointF(0.0, 0.0);

    if (wasActive && rebuildIfNeeded) {
        m_sharpTimer.stop();
        m_isNavigating = false;
        m_inkCacheDirty = true;
        update();
    }
}

void Canvas::updateCenterButtonVisibility(const QPointF& origin, qreal ppm) {
    if (!m_centerButton) {
        return;
    }
    const bool isInfiniteLike =
        (m_paperMode == PaperMode::Infinite || m_paperMode == PaperMode::HalfInfinite);
    if (!isInfiniteLike) {
        m_centerButton->hide();
        return;
    }
    const QPointF homeScreen = origin + homeWorldPoint() * ppm;
    bool offScreen = false;
    if (m_paperMode == PaperMode::HalfInfinite) {
        // Show only when roamed away left/right from the horizontal center!
        offScreen = (homeScreen.x() < -40.0 || homeScreen.x() > width() + 40.0);
    } else {
        // Infinite: show when center crosshair leaves screen in ANY direction.
        const QRectF safeZone = QRectF(rect()).adjusted(-40.0, -40.0, 40.0, 40.0);
        offScreen = !safeZone.contains(homeScreen);
    }
    if (m_centerButton->isVisible() != offScreen) {
        m_centerButton->setVisible(offScreen);
    }
    if (offScreen) {
        const QPoint target(14, height() - m_centerButton->height() - 14);
        if (m_centerButton->pos() != target) {
            m_centerButton->move(target);
        }
    }
}

void Canvas::applyClipForPaperMode(QPainter& painter, const QPointF& origin, qreal ppm) const {
    if (m_paperMode == PaperMode::A4 || m_paperMode == PaperMode::Custom) {
        painter.setClipRect(QRectF(origin.x(), origin.y(),
                                   m_pageWidthMm * ppm, m_pageHeightMm * ppm));
    } else if (m_paperMode == PaperMode::HalfInfinite) {
        // Clip only the top boundary (y >= 0); completely free left, right, and down!
        const qreal topPx = origin.y();
        painter.setClipRect(QRectF(-1e6, topPx, 2e6, 2e6));
    }
}

// --- Paper & pattern rendering ---

void Canvas::drawPattern(QPainter& painter, const QPointF& origin, qreal ppm,
                         const QRectF& regionMm, bool drawMarginLine) const {
    if (m_paperPattern == PaperPattern::Blank || regionMm.isEmpty()) {
        return;
    }

    const qreal leftPx = origin.x() + regionMm.left() * ppm;
    const qreal rightPx = origin.x() + regionMm.right() * ppm;
    const qreal topPx = origin.y() + regionMm.top() * ppm;
    const qreal bottomPx = origin.y() + regionMm.bottom() * ppm;

    switch (m_paperPattern) {
    case PaperPattern::Lined: {
        constexpr qreal stepMm = 8.0;
        const qreal startY = std::floor(regionMm.top() / stepMm) * stepMm;
        const qreal minY = drawMarginLine ? std::max(24.0, startY)
                                          : (m_paperMode == PaperMode::HalfInfinite
                                                 ? std::max(stepMm, startY)
                                                 : startY);
        const qreal maxY = drawMarginLine ? std::min(m_pageHeightMm - 10.0, regionMm.bottom())
                                          : regionMm.bottom();

        // Batch all horizontal lines into ONE drawLines() call with antialiasing off
        // (strictly axis-aligned lines stay razor-sharp and render much faster).
        QVector<QLineF> lines;
        lines.reserve(static_cast<int>(std::max(0.0, (maxY - minY) / stepMm)) + 2);
        for (qreal yMm = minY; yMm <= maxY; yMm += stepMm) {
            const qreal yPx = origin.y() + yMm * ppm;
            lines.append(QLineF(leftPx, yPx, rightPx, yPx));
        }

        const bool prevAA = painter.testRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(QColor("#CFE0F5"), std::max(0.8, 0.25 * ppm)));
        painter.drawLines(lines);

        if (drawMarginLine && m_pageWidthMm > 40.0) {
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
        QVector<QLineF> lines;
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
        const qreal startX = std::floor(regionMm.left() / effectiveStep) * effectiveStep;
        const qreal startY = std::floor(regionMm.top() / effectiveStep) * effectiveStep;
        const qreal radiusPx = std::clamp(0.32 * ppm, 1.0, 2.8);

        // One single drawPoints() call with a round-capped pen is 10-20x faster
        // than calling drawEllipse() thousands of times per frame!
        const int estX = static_cast<int>(std::max(0.0, (regionMm.right() - startX) / effectiveStep)) + 2;
        const int estY = static_cast<int>(std::max(0.0, (regionMm.bottom() - startY) / effectiveStep)) + 2;
        QVector<QPointF> dots;
        dots.reserve(estX * estY);

        for (qreal yMm = startY; yMm <= regionMm.bottom(); yMm += effectiveStep) {
            const qreal yPx = origin.y() + yMm * ppm;
            for (qreal xMm = startX; xMm <= regionMm.right(); xMm += effectiveStep) {
                const qreal xPx = origin.x() + xMm * ppm;
                dots.append(QPointF(xPx, yPx));
            }
        }

        painter.setPen(QPen(QColor("#B8C4D4"), radiusPx * 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawPoints(dots);
        break;
    }

    case PaperPattern::Blank:
        break;
    }
}

void Canvas::drawPaperBackground(QPainter& painter, const QPointF& origin, qreal ppm) const {
    const QRectF visWorld = visibleWorldRect(origin, ppm);

    if (m_paperMode == PaperMode::Infinite) {
        painter.fillRect(rect(), Qt::white);
        drawPattern(painter, origin, ppm, visWorld, false);

        // Subtle center anchor crosshair so you always recognize home.
        const QPointF homePx = origin + homeWorldPoint() * ppm;
        if (rect().adjusted(-20, -20, 20, 20).contains(homePx.toPoint())) {
            painter.setPen(QPen(QColor("#94A3B8"), 1.2));
            painter.drawLine(homePx + QPointF(-10, 0), homePx + QPointF(10, 0));
            painter.drawLine(homePx + QPointF(0, -10), homePx + QPointF(0, 10));
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#64748B"));
            painter.drawEllipse(homePx, 2.5, 2.5);
        }
        return;
    }

    if (m_paperMode == PaperMode::HalfInfinite) {
        // Gray band above y = 0, endless white paper below (y >= 0, any x).
        painter.fillRect(rect(), QColor("#E8EAED"));
        const qreal topPx = origin.y();
        if (topPx < height()) {
            const QRectF sheetPx(0.0, std::max(0.0, topPx), width(), height() - std::max(0.0, topPx));
            painter.fillRect(sheetPx, Qt::white);

            const QRectF patternRegionMm =
                visWorld.intersected(QRectF(visWorld.left(), 0.0, visWorld.width(), std::max(0.0, visWorld.bottom())));
            drawPattern(painter, origin, ppm, patternRegionMm, false);

            // Crisp top ceiling line + subtle center tick at x = pageCenter, y = 0.
            if (topPx >= -2.0 && topPx <= height() + 2.0) {
                painter.setPen(QPen(QColor("#CBD5E1"), 1.5));
                painter.drawLine(QPointF(0.0, topPx), QPointF(width(), topPx));

                const qreal centerX = origin.x() + homeWorldPoint().x() * ppm;
                painter.setPen(QPen(QColor("#64748B"), 2.0));
                painter.drawLine(QPointF(centerX, topPx), QPointF(centerX, topPx + 8.0));
            }
        }
        return;
    }

    // Finite page mode (A4 or Custom).
    painter.fillRect(rect(), QColor("#E8EAED"));

    const QRectF paper(origin.x(), origin.y(), m_pageWidthMm * ppm, m_pageHeightMm * ppm);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 28));
    painter.drawRoundedRect(paper.translated(0.0, 4.0 * m_zoom), 4.0, 4.0);

    painter.setPen(QPen(QColor("#D0D5DD"), 1.0));
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(paper, 2.0, 2.0);

    const QRectF visPaperPx = paper.intersected(QRectF(rect()));
    if (visPaperPx.isEmpty()) {
        return;
    }

    const QRectF visPaperMm(
        (visPaperPx.topLeft() - origin) / ppm,
        (visPaperPx.bottomRight() - origin) / ppm);
    const QRectF clippedMm = visPaperMm.intersected(
        QRectF(0.3, 0.3, m_pageWidthMm - 0.6, m_pageHeightMm - 0.6));

    painter.save();
    painter.setClipRect(paper);
    drawPattern(painter, origin, ppm, clippedMm, true);
    painter.restore();
}

void Canvas::drawStroke(QPainter& painter, const Stroke& stroke,
                        const QPointF& origin, qreal ppm) const {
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

    // Reuse a single QPen and batch consecutive segments with similar width
    // so we avoid allocating & rebinding a pen on every single point.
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

void Canvas::rebuildInkCache(const QPointF& origin, qreal ppm) {
    const qreal dpr = devicePixelRatioF();
    const QRectF visWorld = visibleWorldRect(origin, ppm);

    // 25% overscan on each side keeps panning smooth while keeping bitmap memory ~2.5x smaller.
    qreal padX = visWorld.width() * kCacheOverscanFraction;
    qreal padY = visWorld.height() * kCacheOverscanFraction;

    const qreal maxLogicalW = kMaxCacheDimPx / dpr;
    const qreal maxLogicalH = kMaxCacheDimPx / dpr;
    const qreal maxPadX = std::max(0.0, (maxLogicalW / ppm - visWorld.width()) * 0.5);
    const qreal maxPadY = std::max(0.0, (maxLogicalH / ppm - visWorld.height()) * 0.5);
    padX = std::min(padX, maxPadX);
    padY = std::min(padY, maxPadY);

    const QRectF rawCacheWorld = visWorld.adjusted(-padX, -padY, padX, padY);

    // Snap the cache top-left to the EXACT physical pixel grid of the Canvas widget
    // and derive cacheWorld from the actual integer pixel dimensions.
    // Result: ZERO fractional skew, ZERO sub-pixel stroke shift on pen-up!
    const qreal cacheLeftLogical = std::floor((origin.x() + rawCacheWorld.left() * ppm) * dpr) / dpr;
    const qreal cacheTopLogical = std::floor((origin.y() + rawCacheWorld.top() * ppm) * dpr) / dpr;
    const qreal alignedWorldLeft = (cacheLeftLogical - origin.x()) / ppm;
    const qreal alignedWorldTop = (cacheTopLogical - origin.y()) / ppm;

    const qreal rawW = rawCacheWorld.right() - alignedWorldLeft;
    const qreal rawH = rawCacheWorld.bottom() - alignedWorldTop;
    const int wPx = std::max(1, static_cast<int>(std::ceil(rawW * ppm * dpr)));
    const int hPx = std::max(1, static_cast<int>(std::ceil(rawH * ppm * dpr)));

    const QRectF cacheWorld(alignedWorldLeft, alignedWorldTop,
                            wPx / (ppm * dpr), hPx / (ppm * dpr));

    if (m_inkCache.size() != QSize(wPx, hPx) ||
        std::abs(m_inkCache.devicePixelRatio() - dpr) > 1e-4) {
        m_inkCache = QPixmap(wPx, hPx);
        m_inkCache.setDevicePixelRatio(dpr);
    }

    m_inkCache.fill(Qt::transparent);

    const QPointF cacheOrigin = -cacheWorld.topLeft() * ppm;

    QPainter painter(&m_inkCache);
    painter.setRenderHint(QPainter::Antialiasing, true);
    applyClipForPaperMode(painter, cacheOrigin, ppm);

    for (const Stroke& stroke : m_strokes) {
        if (!cacheWorld.intersects(paddedBoundsMm(stroke))) {
            continue;
        }
        drawStroke(painter, stroke, cacheOrigin, ppm);
    }

    m_inkCacheWorldMm = cacheWorld;
    m_inkCachePpm = ppm;
    m_inkCacheDirty = false;
}

void Canvas::stampStrokeToCache(const Stroke& stroke) {
    if (m_inkCacheDirty || m_isNavigating || m_inkCache.isNull() ||
        !m_inkCacheWorldMm.contains(paddedBoundsMm(stroke))) {
        m_inkCacheDirty = true;
        return;
    }

    const QPointF cacheOrigin = -m_inkCacheWorldMm.topLeft() * m_inkCachePpm;

    QPainter painter(&m_inkCache);
    painter.setRenderHint(QPainter::Antialiasing, true);
    applyClipForPaperMode(painter, cacheOrigin, m_inkCachePpm);
    drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
}

void Canvas::eraseRegionFromCache(const QRectF& erasedWorldMm) {
    // Fast partial update: clear & redraw ONLY the tiny bounding box of deleted strokes
    // instead of wiping and redrawing the entire HiDPI ink bitmap!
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

    // Apply paper boundary FIRST, then intersect with the tiny erased rectangle.
    applyClipForPaperMode(painter, cacheOrigin, m_inkCachePpm);
    painter.setClipRect(clipPx, Qt::IntersectClip);

    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.fillRect(clipPx, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    for (const Stroke& stroke : m_strokes) {
        if (!erasedWorldMm.intersects(paddedBoundsMm(stroke))) {
            continue;
        }
        drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
    }
}

void Canvas::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    drawPaperBackground(painter, origin, ppm);
    updateCenterButtonVisibility(origin, ppm);

    const QRectF visWorld = visibleWorldRect(origin, ppm);
    const qreal dpr = devicePixelRatioF();
    const bool dprChanged =
        !m_inkCache.isNull() && std::abs(m_inkCache.devicePixelRatio() - dpr) > 1e-4;
    const bool escapedCache = !m_inkCacheWorldMm.contains(visWorld);
    const qreal zoomRatio = (m_inkCachePpm > 1e-6) ? (ppm / m_inkCachePpm) : 1.0;
    const bool extremeZoomChange = (zoomRatio > 1.5 || zoomRatio < 0.67);
    const bool sharpZoomMismatch = std::abs(zoomRatio - 1.0) > 0.01;

    const bool needRebuild =
        m_inkCacheDirty || m_inkCache.isNull() || dprChanged ||
        escapedCache || extremeZoomChange || (!m_isNavigating && sharpZoomMismatch);

    if (needRebuild && !m_strokes.empty()) {
        rebuildInkCache(origin, ppm);
    } else if (m_inkCacheDirty && m_strokes.empty()) {
        m_inkCache = QPixmap();
        m_inkCacheWorldMm = QRectF();
        m_inkCacheDirty = false;
    }

    if (!m_strokes.empty() && !m_inkCache.isNull()) {
        painter.save();
        applyClipForPaperMode(painter, origin, ppm);

        const bool isUnscaled = std::abs(ppm - m_inkCachePpm) / std::max(1e-6, m_inkCachePpm) < 1e-4;
        painter.setRenderHint(QPainter::Antialiasing, false);
        if (isUnscaled) {
            // Exact 1:1 physical-pixel copy -> ZERO sub-pixel shift when lifting the pen!
            const QPointF dstLogical(
                std::round((origin.x() + m_inkCacheWorldMm.left() * ppm) * dpr) / dpr,
                std::round((origin.y() + m_inkCacheWorldMm.top() * ppm) * dpr) / dpr);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
            painter.drawPixmap(dstLogical, m_inkCache);
        } else {
            const QRectF dstRect(
                origin + m_inkCacheWorldMm.topLeft() * ppm,
                QSizeF(m_inkCacheWorldMm.width() * ppm, m_inkCacheWorldMm.height() * ppm));
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawPixmap(dstRect, m_inkCache, QRectF(m_inkCache.rect()));
        }

        painter.restore();
    }

    if (m_isDrawing) {
        painter.save();
        applyClipForPaperMode(painter, origin, ppm);
        drawStroke(painter, m_activeStroke, origin, ppm);
        painter.restore();
    }

    // Draw Lasso selection loop or active selection box + moving strokes.
    if (!m_draggingStrokes.empty()) {
        painter.save();
        applyClipForPaperMode(painter, origin, ppm);
        for (const Stroke& stroke : m_draggingStrokes) {
            drawStroke(painter, stroke, origin, ppm);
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

    if ((!m_selectedIndices.empty() || !m_draggingStrokes.empty()) && !m_selectionBoundsMm.isEmpty()) {
        const QRectF boxScreen(
            origin + m_selectionBoundsMm.topLeft() * ppm,
            QSizeF(m_selectionBoundsMm.width() * ppm, m_selectionBoundsMm.height() * ppm));
        const QRectF padded = boxScreen.adjusted(-6.0, -6.0, 6.0, 6.0);
        painter.setPen(QPen(QColor("#2563EB"), 1.5, Qt::DashLine));
        painter.setBrush(QColor(37, 99, 235, 16));
        painter.drawRoundedRect(padded, 6.0, 6.0);

        const QRectF tag(16.0, 16.0, 132.0, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(37, 99, 235, 210));
        painter.drawRoundedRect(tag, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, "DRAG TO MOVE");
    }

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
            const QRectF tag(16.0, 16.0, 108.0, 26.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(220, 38, 38, 210));
            painter.drawRoundedRect(tag, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, "LASSO ERASE");
        } else {
            const bool isPartial = (m_eraserMode == EraserMode::Partial);
            const QPointF eraserScreen = origin + m_eraserWorldPos * ppm;
            const qreal rPx = std::max(4.0, m_eraserRadiusMm * ppm);
            const QColor accent = isPartial ? QColor("#D97706") : QColor("#EF4444");
            const QColor fill = isPartial ? QColor(245, 158, 11, 38) : QColor(239, 68, 68, 35);
            painter.setPen(QPen(accent, 1.5));
            painter.setBrush(fill);
            painter.drawEllipse(eraserScreen, rPx, rPx);

            const QRectF tag(16.0, 16.0, isPartial ? 116.0 : 80.0, 26.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(isPartial ? QColor(217, 119, 6, 215) : QColor(220, 38, 38, 210));
            painter.drawRoundedRect(tag, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, isPartial ? "PARTIAL ERASE" : "ERASER");
        }
    }

    // Subtle zoom badge in bottom-right whenever zoomed away from 100% or locked.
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

    // Brief feedback toast pill (e.g., "Undo", "Redo", "Pen", "Eraser", "Lasso").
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

    // Only rebuild the ink cache if the new viewport actually escapes the overscan
    // or changed zoom scale (e.g., Top <-> Bottom or Mini <-> Full stays instant!).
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

void Canvas::beginStroke(const QPointF& worldPos, qreal pressure) {
    stopInertia(false);
    if (m_isNavigating) {
        m_sharpTimer.stop();
        m_isNavigating = false;
        m_inkCacheDirty = true;
    }

    m_activeStroke = Stroke{};
    m_activeStroke.color = m_penColor;
    m_activeStroke.baseWidth = m_penWidthMm;
    m_activeStroke.points.push_back(StrokePoint{worldPos, std::clamp(pressure, 0.0, 1.0)});
    expandBounds(m_activeStroke.boundsMm, worldPos, true);
    m_isDrawing = true;
    update();
}

void Canvas::continueStroke(const QPointF& worldPos, qreal pressure) {
    if (!m_isDrawing) {
        return;
    }
    if (!m_activeStroke.points.empty()) {
        const QPointF prev = m_activeStroke.points.back().pos;
        if (std::hypot(worldPos.x() - prev.x(), worldPos.y() - prev.y()) < 0.08) {
            return;
        }
    }
    m_activeStroke.points.push_back(StrokePoint{worldPos, std::clamp(pressure, 0.0, 1.0)});
    expandBounds(m_activeStroke.boundsMm, worldPos, false);
    update();
}

void Canvas::endStroke() {
    if (!m_isDrawing) {
        return;
    }
    if (!m_activeStroke.points.empty()) {
        pushAddStrokeUndo();
        stampStrokeToCache(m_activeStroke);
        m_strokes.push_back(std::move(m_activeStroke));
    }
    m_activeStroke = Stroke{};
    m_isDrawing = false;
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
        update();
    } else if (m_eraserMode == EraserMode::Partial) {
        erasePartialAt(worldPos, m_eraserRadiusMm);
        update();
    } else {
        eraseAt(worldPos, m_eraserRadiusMm);
        update();
    }
}

void Canvas::continueErase(const QPointF& worldPos) {
    m_eraserWorldPos = worldPos;
    if (m_eraserMode == EraserMode::Lasso) {
        if (m_lassoWorldPoints.isEmpty() ||
            std::hypot(worldPos.x() - m_lassoWorldPoints.back().x(),
                       worldPos.y() - m_lassoWorldPoints.back().y()) >= 0.4) {
            m_lassoWorldPoints.append(worldPos);
        }
        update();
    } else if (m_eraserMode == EraserMode::Partial) {
        erasePartialAt(worldPos, m_eraserRadiusMm);
        update();
    } else {
        eraseAt(worldPos, m_eraserRadiusMm);
        update();
    }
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
                           const auto& pts = stroke.points;
                           bool hit = false;
                           if (pts.empty()) {
                               return true;
                           }
                           if (!eraserBox.intersects(paddedBoundsMm(stroke))) {
                               return false;
                           }
                           if (pts.size() == 1) {
                               const qreal d = std::hypot(worldPos.x() - pts[0].pos.x(),
                                                          worldPos.y() - pts[0].pos.y());
                               hit = (d <= radiusMm);
                           } else {
                               for (size_t i = 1; i < pts.size(); ++i) {
                                   if (distancePointToSegment(worldPos, pts[i - 1].pos, pts[i].pos) <= radiusMm) {
                                       hit = true;
                                       break;
                                   }
                               }
                           }
                           if (hit) {
                               const QRectF box = paddedBoundsMm(stroke).adjusted(-1.5, -1.5, 1.5, 1.5);
                               erasedWorldMm = hasErasedRect ? erasedWorldMm.united(box) : box;
                               hasErasedRect = true;
                           }
                           return hit;
                       }),
        m_strokes.end());

    if (m_strokes.size() != before) {
        m_eraseDidModify = true;
        if (m_strokes.empty()) {
            m_inkCache = QPixmap();
            m_inkCacheWorldMm = QRectF();
            m_inkCacheDirty = false;
        } else if (hasErasedRect) {
            eraseRegionFromCache(erasedWorldMm);
        } else {
            m_inkCacheDirty = true;
        }
        update();
    }
}

void Canvas::erasePartialAt(const QPointF& worldPos, qreal radiusMm) {
    // Splits strokes analytically where segments cross the eraser circle,
    // leaving everything outside the circle intact with its original pressure & color.
    const QRectF eraserBox(worldPos.x() - radiusMm, worldPos.y() - radiusMm,
                           radiusMm * 2.0, radiusMm * 2.0);
    const qreal rSq = radiusMm * radiusMm;
    auto isInside = [&](const QPointF& pt) {
        const qreal dx = pt.x() - worldPos.x();
        const qreal dy = pt.y() - worldPos.y();
        return (dx * dx + dy * dy) <= rSq;
    };

    bool anyChanged = false;
    QRectF dirtyWorldMm;
    bool hasDirtyRect = false;
    auto markDirty = [&](const QRectF& box) {
        const QRectF padded = box.adjusted(-1.5, -1.5, 1.5, 1.5);
        dirtyWorldMm = hasDirtyRect ? dirtyWorldMm.united(padded) : padded;
        hasDirtyRect = true;
    };

    std::vector<Stroke> nextStrokes;
    nextStrokes.reserve(m_strokes.size() + 4);

    for (Stroke& stroke : m_strokes) {
        const auto& pts = stroke.points;
        if (pts.empty()) {
            anyChanged = true;
            continue;
        }
        if (!eraserBox.intersects(paddedBoundsMm(stroke))) {
            nextStrokes.push_back(std::move(stroke));
            continue;
        }

        // Single-point dot: delete only if its center falls inside the circle.
        if (pts.size() == 1) {
            if (isInside(pts[0].pos)) {
                markDirty(paddedBoundsMm(stroke));
                anyChanged = true;
            } else {
                nextStrokes.push_back(std::move(stroke));
            }
            continue;
        }

        bool strokeModified = false;
        std::vector<Stroke> fragments;
        Stroke current;
        current.color = stroke.color;
        current.baseWidth = stroke.baseWidth;

        auto flushFragment = [&]() {
            if (!current.points.empty()) {
                recomputeBounds(current);
                fragments.push_back(std::move(current));
                current = Stroke{};
                current.color = stroke.color;
                current.baseWidth = stroke.baseWidth;
            }
        };

        if (!isInside(pts[0].pos)) {
            current.points.push_back(pts[0]);
        } else {
            strokeModified = true;
        }

        for (size_t i = 1; i < pts.size(); ++i) {
            const StrokePoint& a = pts[i - 1];
            const StrokePoint& b = pts[i];
            const bool aIn = isInside(a.pos);
            const bool bIn = isInside(b.pos);

            qreal t1 = 0.0;
            qreal t2 = 0.0;
            const bool hits = segmentCircleIntersections(a.pos, b.pos, worldPos, radiusMm, t1, t2);

            if (!aIn && !bIn) {
                if (hits && t1 > 0.0 && t2 < 1.0 && t1 < t2) {
                    // Segment punches straight through the circle -> split into two fragments!
                    current.points.push_back(lerpStrokePoint(a, b, t1));
                    flushFragment();
                    current.points.push_back(lerpStrokePoint(a, b, t2));
                    current.points.push_back(b);
                    strokeModified = true;
                } else {
                    current.points.push_back(b);
                }
            } else if (!aIn && bIn) {
                if (hits && t1 >= 0.0 && t1 <= 1.0) {
                    current.points.push_back(lerpStrokePoint(a, b, t1));
                }
                flushFragment();
                strokeModified = true;
            } else if (aIn && !bIn) {
                if (hits && t2 >= 0.0 && t2 <= 1.0) {
                    current.points.push_back(lerpStrokePoint(a, b, t2));
                }
                current.points.push_back(b);
                strokeModified = true;
            } else {
                // Both endpoints inside circle -> erased.
                strokeModified = true;
            }
        }
        flushFragment();

        if (strokeModified) {
            markDirty(paddedBoundsMm(stroke));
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
            m_inkCache = QPixmap();
            m_inkCacheWorldMm = QRectF();
            m_inkCacheDirty = false;
        } else if (hasDirtyRect) {
            // Only the tiny area actually erased by the circle needs refreshing!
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
                           const auto& pts = stroke.points;
                           if (pts.empty()) {
                               return true;
                           }
                           if (!lassoBounds.intersects(paddedBoundsMm(stroke))) {
                               return false;
                           }

                           size_t insideCount = 0;
                           for (const StrokePoint& pt : pts) {
                               if (m_lassoWorldPoints.containsPoint(pt.pos, Qt::OddEvenFill)) {
                                   ++insideCount;
                               }
                           }
                           const bool surrounded =
                               (pts.size() == 1) ? (insideCount == 1)
                                                 : (insideCount * 2 >= pts.size());
                           if (surrounded) {
                               const QRectF box = paddedBoundsMm(stroke).adjusted(-1.5, -1.5, 1.5, 1.5);
                               erasedWorldMm = hasErasedRect ? erasedWorldMm.united(box) : box;
                               hasErasedRect = true;
                           }
                           return surrounded;
                       }),
        m_strokes.end());

    if (m_strokes.size() != before) {
        m_eraseDidModify = true;
        if (m_strokes.empty()) {
            m_inkCache = QPixmap();
            m_inkCacheWorldMm = QRectF();
            m_inkCacheDirty = false;
        } else if (hasErasedRect) {
            eraseRegionFromCache(erasedWorldMm);
        } else {
            m_inkCacheDirty = true;
        }
    }
}

// --- Lasso Select & Move tool (completely separate from Eraser Lasso!) ---

void Canvas::recomputeSelectionBounds() {
    m_selectionBoundsMm = QRectF();
    bool first = true;
    auto include = [&](const Stroke& s) {
        const QRectF b = paddedBoundsMm(s);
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
    update();
}

void Canvas::deleteSelection() {
    if (m_selectedIndices.empty() && m_draggingStrokes.empty()) {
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
                const QRectF box = paddedBoundsMm(m_strokes[idx]).adjusted(-1.5, -1.5, 1.5, 1.5);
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
            m_inkCache = QPixmap();
            m_inkCacheWorldMm = QRectF();
            m_inkCacheDirty = false;
        } else if (hasDirty) {
            eraseRegionFromCache(dirtyWorldMm);
        } else {
            m_inkCacheDirty = true;
        }
    }

    m_selectionBoundsMm = QRectF();
    update();
}

void Canvas::beginLassoSelect(const QPointF& worldPos) {
    // Tapping inside an existing selection box starts dragging those strokes!
    if (!m_selectedIndices.empty() &&
        m_selectionBoundsMm.adjusted(-3.0, -3.0, 3.0, 3.0).contains(worldPos)) {
        beginSelectionDrag(worldPos);
        return;
    }

    clearSelection();
    m_isSelectingLasso = true;
    m_lassoWorldPoints.clear();
    m_lassoWorldPoints.append(worldPos);
    update();
}

void Canvas::continueLassoSelect(const QPointF& worldPos) {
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
    if (m_isDraggingSelection) {
        endSelectionDrag();
        return;
    }
    if (!m_isSelectingLasso) {
        return;
    }
    m_isSelectingLasso = false;

    m_selectedIndices.clear();
    if (m_lassoWorldPoints.size() >= 3) {
        const QRectF lassoBounds = m_lassoWorldPoints.boundingRect();
        for (size_t i = 0; i < m_strokes.size(); ++i) {
            const auto& pts = m_strokes[i].points;
            if (pts.empty() || !lassoBounds.intersects(paddedBoundsMm(m_strokes[i]))) {
                continue;
            }
            size_t insideCount = 0;
            for (const StrokePoint& pt : pts) {
                if (m_lassoWorldPoints.containsPoint(pt.pos, Qt::OddEvenFill)) {
                    ++insideCount;
                }
            }
            const bool surrounded =
                (pts.size() == 1) ? (insideCount == 1) : (insideCount * 2 >= pts.size());
            if (surrounded) {
                m_selectedIndices.push_back(i);
            }
        }
    }

    m_lassoWorldPoints.clear();
    recomputeSelectionBounds();
    update();
}

void Canvas::beginSelectionDrag(const QPointF& worldPos) {
    if (m_selectedIndices.empty()) {
        return;
    }

    // Lift selected strokes OUT of m_strokes and erase them from the cache once,
    // so dragging them live on top produces zero ghost trails and smooth 120 FPS!
    pushUndoSnapshot(m_strokes);
    std::vector<bool> picked(m_strokes.size(), false);
    QRectF dirtyWorldMm;
    bool hasDirty = false;
    for (size_t idx : m_selectedIndices) {
        if (idx < m_strokes.size()) {
            picked[idx] = true;
            const QRectF box = paddedBoundsMm(m_strokes[idx]).adjusted(-1.5, -1.5, 1.5, 1.5);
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
        m_inkCache = QPixmap();
        m_inkCacheWorldMm = QRectF();
        m_inkCacheDirty = false;
    } else if (hasDirty) {
        eraseRegionFromCache(dirtyWorldMm);
    } else {
        m_inkCacheDirty = true;
    }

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
    }
    m_selectionBoundsMm.translate(delta);
    update();
}

void Canvas::endSelectionDrag() {
    if (!m_isDraggingSelection) {
        return;
    }
    m_isDraggingSelection = false;

    m_selectedIndices.clear();
    for (Stroke& s : m_draggingStrokes) {
        stampStrokeToCache(s);
        m_selectedIndices.push_back(m_strokes.size());
        m_strokes.push_back(std::move(s));
    }
    m_draggingStrokes.clear();
    recomputeSelectionBounds();
    update();
}

void Canvas::tabletEvent(QTabletEvent* event) {
    // Crucial: never draw under child buttons (like the top-right fullscreen button
    // or "Back to Center" pill) — let Qt synthesize a real click for them instead!
    if (!m_isDrawing && !m_isErasing && !m_isSelectingLasso && !m_isDraggingSelection &&
        !m_isPenPanning && childAt(event->position().toPoint()) != nullptr) {
        event->ignore();
        return;
    }

    m_hasSeenPen = true;
    m_lastPenTimer.restart();

    const bool physicalEraser = (event->pointerType() == QPointingDevice::PointerType::Eraser);
    const Qt::MouseButtons activeButtons = event->buttons() | event->button();

    // Rising-edge detection for single-press barrel button toggling (Lenovo, HP, etc.)
    const Qt::MouseButtons newlyPressedButtons = activeButtons & ~m_prevHoverButtons;
    const bool newlyPressedEraser = physicalEraser && !m_prevHoverEraser;
    m_prevHoverButtons = event->buttons();
    m_prevHoverEraser = physicalEraser;

    // Brand-agnostic "Detect Button" mode: captures whichever hardware signal
    // your specific pen (Lenovo, HP, Surface, Dell, Wacom...) sends to Windows!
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
    if (m_isPanningTouch || m_isPinching) {
        m_isPanningTouch = false;
        m_isPinching = false;
        m_panTouchId = -1;
        m_pinchId0 = -1;
        m_pinchId1 = -1;
    }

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

    // Single-press Toggle Mode: clicking a pen button once while hovering switches
    // straight to Eraser/Lasso; clicking it again switches right back to Pen!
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
        } else {
            m_isErasing = false;
            beginStroke(worldPos, event->pressure());
        }
        break;
    }

    case QEvent::TabletMove:
        if (m_isPenPanning) {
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
        } else if (m_isSelectingLasso || m_isDraggingSelection) {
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
        if (m_isPenPanning) {
            m_isPenPanning = false;
            m_sharpTimer.stop();
            m_isNavigating = false;
            m_inkCacheDirty = true;
            update();
        } else if (m_isErasing) {
            endErase();
        } else if (m_isSelectingLasso || m_isDraggingSelection) {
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
    } else if (event->button() == Qt::RightButton ||
               (event->button() == Qt::LeftButton && m_toolMode == ToolMode::Eraser)) {
        clearSelection();
        beginErase(screenToWorld(event->position()));
        event->accept();
    } else if (event->button() == Qt::LeftButton && m_toolMode == ToolMode::Lasso) {
        beginLassoSelect(screenToWorld(event->position()));
        event->accept();
    } else if (event->button() == Qt::LeftButton) {
        beginStroke(screenToWorld(event->position()), 0.55);
        event->accept();
    }
}

void Canvas::mouseMoveEvent(QMouseEvent* event) {
    if (event->source() != Qt::MouseEventNotSynthesized) {
        event->ignore();
        return;
    }
    if (m_isMiddlePanning) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        const QPointF deltaScreen = event->position() - m_lastMousePanPos;
        m_lastMousePanPos = event->position();
        m_panMm -= deltaScreen / ppm;
        clampPan();
        scheduleSharpRebuild();
        event->accept();
    } else if (m_isErasing) {
        continueErase(screenToWorld(event->position()));
        event->accept();
    } else if (m_isSelectingLasso || m_isDraggingSelection) {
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
    if (event->button() == Qt::MiddleButton && m_isMiddlePanning) {
        m_isMiddlePanning = false;
        m_sharpTimer.stop();
        m_isNavigating = false;
        m_inkCacheDirty = true;
        update();
        event->accept();
    } else if ((event->button() == Qt::RightButton || event->button() == Qt::LeftButton) &&
               m_isErasing) {
        endErase();
        event->accept();
    } else if (event->button() == Qt::LeftButton &&
               (m_isSelectingLasso || m_isDraggingSelection)) {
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
        m_panMm -= deltaScreen / ppm;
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
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) &&
        (!m_selectedIndices.empty() || !m_draggingStrokes.empty())) {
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
            m_gestureMaxFingers = pts.size();
            m_gestureMaxMovePx = 0.0;
            m_gestureTimer.restart();
            for (int i = 0; i < 3; ++i) {
                if (i < pts.size()) {
                    m_gestureIds[i] = pts[i].id();
                    m_gestureStartPos[i] = pts[i].position();
                } else {
                    m_gestureIds[i] = -1;
                }
            }
            if (m_inertiaTimer.isActive()) {
                stopInertia(true);
            }
        } else {
            if (pts.size() > m_gestureMaxFingers) {
                m_gestureMaxFingers = pts.size();
                for (int i = 0; i < 3 && i < pts.size(); ++i) {
                    bool found = false;
                    for (int j = 0; j < 3; ++j) {
                        if (m_gestureIds[j] == pts[i].id()) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        for (int j = 0; j < 3; ++j) {
                            if (m_gestureIds[j] == -1) {
                                m_gestureIds[j] = pts[i].id();
                                m_gestureStartPos[j] = pts[i].position();
                                break;
                            }
                        }
                    }
                }
            }
            for (const auto& pt : pts) {
                for (int j = 0; j < 3; ++j) {
                    if (m_gestureIds[j] == pt.id()) {
                        const qreal d = std::hypot(pt.position().x() - m_gestureStartPos[j].x(),
                                                   pt.position().y() - m_gestureStartPos[j].y());
                        m_gestureMaxMovePx = std::max(m_gestureMaxMovePx, d);
                        break;
                    }
                }
            }
        }

        if (m_isDrawing || m_isErasing || m_isSelectingLasso || m_isDraggingSelection) {
            resetTouchIds();
            e->accept();
            return true;
        }

        const bool penNearby = m_hasSeenPen && (m_lastPenTimer.elapsed() < kPenPalmCooldownMs);

        if (pts.size() >= 2) {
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
                    m_panMm -= delta / ppm;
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
        const bool wasSinglePan = m_isPanningTouch && !m_isPinching;
        const int tapFingers = m_gestureMaxFingers;
        const qint64 tapDurationMs = m_gestureTimer.isValid() ? m_gestureTimer.elapsed() : 9999;
        const qreal tapMovePx = m_gestureMaxMovePx;
        m_gestureMaxFingers = 0;
        m_gestureMaxMovePx = 0.0;
        for (int i = 0; i < 3; ++i) {
            m_gestureIds[i] = -1;
        }

        resetTouchIds();

        // 2-finger tap = Undo, 3-finger tap = Redo!
        if (e->type() == QEvent::TouchEnd &&
            tapDurationMs < kTapMaxDurationMs && tapMovePx < kTapMaxMovePx &&
            !m_isDrawing && !m_isErasing) {
            if (tapFingers == 2) {
                undo();
                e->accept();
                return true;
            }
            if (tapFingers == 3) {
                redo();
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
            m_inertiaClock.restart();
            m_inertiaTimer.start();
        } else {
            m_panVelocityPxPerSec = QPointF(0.0, 0.0);
            if (m_isNavigating) {
                m_sharpTimer.stop();
                m_isNavigating = false;
                m_inkCacheDirty = true;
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
