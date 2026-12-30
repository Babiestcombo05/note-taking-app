#include "canvas/Canvas.h"
#include "canvas/CanvasRenderer.h"
#include "core/StrokeMath.h"

#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPointingDevice>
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
constexpr qint64 kPenPalmCooldownMs = 450;
constexpr qreal kMaxFingerDiameterPx = 38.0;
constexpr qreal kMaxCacheDimPx = 4800.0;
constexpr qreal kCacheOverscanFraction = 0.35;
constexpr size_t kMaxUndoSteps = 40;
constexpr qint64 kTapMaxDurationMs = 280;
constexpr qreal kTapMaxMovePx = 18.0;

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
    m_sharpTimer.setInterval(120);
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

    m_inertiaTimer.setTimerType(Qt::PreciseTimer);
    m_inertiaTimer.setInterval(8);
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
    resetInkCache();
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
    resetInkCache();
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

void Canvas::goToCenter() {
    stopInertia(false);
    m_sharpTimer.stop();
    m_isNavigating = false;

    if (m_paperMode == PaperMode::HalfInfinite) {
        m_panMm.setX(0.0); // Horizontal recenter only; keeps vertical scroll position!
    } else {
        m_panMm = QPointF(0.0, 0.0);
    }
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
        resetInkCache();
    }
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
    // Allow 3 ruled lines (24 mm) of clean white paper breathing room above y = 0,
    // so at the top scroll limit origin.y() sits at +24 mm down from the top edge.
    constexpr qreal kTopHeadroomMm = 24.0;
    return (height() * 0.5) / ppm - (m_pageHeightMm * 0.5 + kTopHeadroomMm);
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
        update();
    }
}

// --- Offscreen pixel-locked ink cache ---

void Canvas::resetInkCache() {
    m_inkCache = QPixmap();
    m_inkCacheWorldMm = QRectF();
    m_inkCacheContentMm = QRectF();
    m_inkCacheDirty = true;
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
    // travels much farther before needing another cache rebuild.
    qreal padLeft = padX;
    qreal padRight = padX;
    if (std::abs(m_lastPanDeltaMm.x()) > 1e-3) {
        if (m_lastPanDeltaMm.x() > 0.0) {
            padLeft = padX * 0.6;
            padRight = padX * 1.4;
        } else {
            padLeft = padX * 1.4;
            padRight = padX * 0.6;
        }
    }
    qreal padTop = padY;
    qreal padBottom = padY;
    if (std::abs(m_lastPanDeltaMm.y()) > 1e-3) {
        if (m_lastPanDeltaMm.y() > 0.0) {
            padTop = padY * 0.6;
            padBottom = padY * 1.4;
        } else {
            padTop = padY * 1.4;
            padBottom = padY * 0.6;
        }
    }

    const QRectF rawCacheWorld = visWorld.adjusted(-padLeft, -padTop, padRight, padBottom);

    // Snap cache origin to exact physical pixels -> ZERO sub-pixel shift on pen-up!
    const qreal cacheLeftLogical = std::floor((origin.x() + rawCacheWorld.left() * ppm) * dpr) / dpr;
    const qreal cacheTopLogical = std::floor((origin.y() + rawCacheWorld.top() * ppm) * dpr) / dpr;
    const qreal alignedWorldLeft = (cacheLeftLogical - origin.x()) / ppm;
    const qreal alignedWorldTop = (cacheTopLogical - origin.y()) / ppm;

    const int wPx = std::max(1, static_cast<int>(std::ceil((rawCacheWorld.right() - alignedWorldLeft) * ppm * dpr)));
    const int hPx = std::max(1, static_cast<int>(std::ceil((rawCacheWorld.bottom() - alignedWorldTop) * ppm * dpr)));
    const QRectF cacheWorld(alignedWorldLeft, alignedWorldTop,
                            wPx / (ppm * dpr), hPx / (ppm * dpr));

    // Check if any strokes actually fall inside the overscan region before clearing/allocating!
    QRectF contentBounds;
    for (const Stroke& stroke : m_strokes) {
        const QRectF b = StrokeMath::paddedBoundsMm(stroke);
        if (cacheWorld.intersects(b)) {
            contentBounds = contentBounds.isEmpty() ? b : contentBounds.united(b);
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
                                          m_pageWidthMm, m_pageHeightMm);

    for (const Stroke& stroke : m_strokes) {
        if (!cacheWorld.intersects(StrokeMath::paddedBoundsMm(stroke))) {
            continue;
        }
        CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, ppm);
    }

    m_inkCacheWorldMm = cacheWorld;
    m_inkCacheContentMm = contentBounds.intersected(cacheWorld);
    m_inkCachePpm = ppm;
    m_inkCacheDirty = false;
}

void Canvas::stampStrokeToCache(const Stroke& stroke) {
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
                                          m_pageWidthMm, m_pageHeightMm);
    CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
    m_inkCacheContentMm = m_inkCacheContentMm.isEmpty()
                              ? bounds.intersected(m_inkCacheWorldMm)
                              : m_inkCacheContentMm.united(bounds).intersected(m_inkCacheWorldMm);
}

void Canvas::eraseRegionFromCache(const QRectF& erasedWorldMm) {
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
                                          m_pageWidthMm, m_pageHeightMm);
    painter.setClipRect(clipPx, Qt::IntersectClip);

    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.fillRect(clipPx, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    for (const Stroke& stroke : m_strokes) {
        if (!erasedWorldMm.intersects(StrokeMath::paddedBoundsMm(stroke))) {
            continue;
        }
        CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, m_inkCachePpm);
    }
}

// --- Paint & Resize ---

void Canvas::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    CanvasRenderer::drawPaperBackground(painter, rect(), m_paperMode, m_paperPattern,
                                        origin, ppm, m_zoom, m_pageWidthMm, m_pageHeightMm,
                                        homeWorldPoint());

    const QRectF visWorld = visibleWorldRect(origin, ppm);
    const qreal dpr = devicePixelRatioF();
    const bool dprChanged =
        !m_inkCache.isNull() && std::abs(m_inkCache.devicePixelRatio() - dpr) > 1e-4;
    const bool escapedCache = !m_inkCacheWorldMm.contains(visWorld);
    const qreal zoomRatio = (m_inkCachePpm > 1e-6) ? (ppm / m_inkCachePpm) : 1.0;
    const bool extremeZoomChange = (zoomRatio > 1.5 || zoomRatio < 0.67);
    const bool sharpZoomMismatch = std::abs(zoomRatio - 1.0) > 0.01;

    const bool needRebuild =
        m_inkCacheDirty || (m_inkCache.isNull() && !m_inkCacheContentMm.isEmpty()) ||
        dprChanged || escapedCache || extremeZoomChange || (!m_isNavigating && sharpZoomMismatch);

    if (needRebuild && !m_strokes.empty()) {
        rebuildInkCache(origin, ppm);
    } else if (m_inkCacheDirty && m_strokes.empty()) {
        resetInkCache();
        m_inkCacheDirty = false;
    }

    if (!m_strokes.empty() && !m_inkCache.isNull() && !m_inkCacheContentMm.isEmpty()) {
        const QRectF blitWorld = m_inkCacheContentMm.intersected(visWorld).intersected(m_inkCacheWorldMm);
        if (!blitWorld.isEmpty()) {
            painter.save();
            CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                                  m_pageWidthMm, m_pageHeightMm);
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

    if (m_isDrawing) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm);
        CanvasRenderer::drawStroke(painter, m_activeStroke, origin, ppm);
        painter.restore();
    }

    if (!m_draggingStrokes.empty()) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm);
        for (const Stroke& stroke : m_draggingStrokes) {
            CanvasRenderer::drawStroke(painter, stroke, origin, ppm);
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
        const QRectF boxScreen(origin + m_selectionBoundsMm.topLeft() * ppm,
                               QSizeF(m_selectionBoundsMm.width() * ppm,
                                      m_selectionBoundsMm.height() * ppm));
        painter.setPen(QPen(QColor("#2563EB"), 1.5, Qt::DashLine));
        painter.setBrush(QColor(37, 99, 235, 16));
        painter.drawRoundedRect(boxScreen.adjusted(-6.0, -6.0, 6.0, 6.0), 6.0, 6.0);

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
            painter.setPen(QPen(isPartial ? QColor("#D97706") : QColor("#EF4444"), 1.5));
            painter.setBrush(isPartial ? QColor(245, 158, 11, 38) : QColor(239, 68, 68, 35));
            painter.drawEllipse(eraserScreen, rPx, rPx);

            const QRectF tag(16.0, 16.0, isPartial ? 116.0 : 80.0, 26.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(isPartial ? QColor(217, 119, 6, 215) : QColor(220, 38, 38, 210));
            painter.drawRoundedRect(tag, 13.0, 13.0);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, isPartial ? "PARTIAL ERASE" : "ERASER");
        }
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

    m_activeStroke = Stroke{};
    m_activeStroke.color = m_penColor;
    m_activeStroke.baseWidth = m_penWidthMm;
    m_activeStroke.points.push_back(StrokePoint{worldPos, std::clamp(pressure, 0.0, 1.0)});
    StrokeMath::expandBounds(m_activeStroke.boundsMm, worldPos, true);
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
    StrokeMath::expandBounds(m_activeStroke.boundsMm, worldPos, false);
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
    m_selectionBoundsMm = QRectF();
    update();
}

void Canvas::beginLassoSelect(const QPointF& worldPos) {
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
            if (!lassoBounds.intersects(StrokeMath::paddedBoundsMm(m_strokes[i]))) {
                continue;
            }
            if (StrokeMath::strokeSurroundedByLoop(m_strokes[i], m_lassoWorldPoints)) {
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

// --- Input Events ---

void Canvas::tabletEvent(QTabletEvent* event) {
    if (!m_isDrawing && !m_isErasing && !m_isSelectingLasso && !m_isDraggingSelection &&
        !m_isPenPanning && childAt(event->position().toPoint()) != nullptr) {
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
