#include "canvas/Canvas.h"
#include "canvas/CanvasRenderer.h"
#include "core/PdfRenderUtil.h"
#include "core/ShapeRecognizer.h"
#include "core/StrokeMath.h"

#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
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
constexpr size_t kMaxUndoSteps = 30;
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

    m_holdSnapTimer.setSingleShot(true);
    connect(&m_holdSnapTimer, &QTimer::timeout, this, &Canvas::triggerHoldLineSnap);

    // Laser fade animation timer: runs ONLY while laser trails exist (0% idle CPU!).
    m_laserFadeTimer.setTimerType(Qt::PreciseTimer);
    m_laserFadeTimer.setInterval(16);
    connect(&m_laserFadeTimer, &QTimer::timeout, this, &Canvas::tickLaserFade);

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
    if (m_isRotatingSelection) {
        endSelectionRotate();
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
    doc.infiniteLock = m_infiniteLock;
    doc.paperBgColor = m_paperBgColor;
    doc.patternColor = m_patternColor;
    doc.zoom = m_zoom;
    doc.panMm = m_panMm;
    doc.coverImage = m_noteCoverImage;
    doc.strokes = m_strokes;
    doc.images = m_images;
    for (CanvasImage& ci : doc.images) {
        ci.hiResTile = QImage();
        ci.hiResLocalRectMm = QRectF();
        ci.hiResPpmDpr = 0.0;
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
    m_editingLineEndpoint = -1;
    m_editingRectCorner = -1;
    m_isRotatingRect = false;
    m_isDraggingImage = false;
    m_editingImageCorner = -1;
    m_isRotatingImage = false;
    m_laserStrokes.clear();
    m_draggingStrokes.clear();
    m_rotateOriginalStrokes.clear();
    m_selectedIndices.clear();
    m_selectedImageIndex = -1;
    m_selectionBoundsMm = QRectF();
    m_showPasteBarAtAnchor = false;
    m_undoStack.clear();
    m_redoStack.clear();

    m_paperMode = doc.paperMode;
    m_paperPattern = doc.paperPattern;
    m_pageWidthMm = doc.pageWidthMm;
    m_pageHeightMm = doc.pageHeightMm;
    m_infiniteLock = doc.infiniteLock;
    m_paperBgColor = doc.paperBgColor;
    m_patternColor = doc.patternColor;
    m_zoom = std::clamp(doc.zoom, kMinZoom, kMaxZoom);
    m_panMm = doc.panMm;
    m_noteCoverImage = doc.coverImage;
    m_strokes = doc.strokes;
    m_images = doc.images;

    clampPan();
    resetInkCache();
    emit zoomChanged(m_zoom);
    emit paperStyleChanged();
    emitUndoRedoState();
    update();
}

void Canvas::clearDocument() {
    // Release all strokes, images, undo/redo snapshots, and QPdfDocument file handles
    // so folders/files can be cleanly renamed, moved, or deleted on Windows!
    loadDocument(NoteDocument{});
    m_clipboardImage = QImage{};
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

    if (isInfiniteMode() && m_infiniteLock.blockTop && !m_infiniteLock.blockBottom &&
        !m_infiniteLock.blockLeft && !m_infiniteLock.blockRight) {
        m_panMm.setX(0.0); // Horizontal recenter only; keeps vertical scroll position!
    } else if (isInfiniteMode() && m_infiniteLock.blockTop && !m_infiniteLock.blockBottom) {
        QPointF origin;
        qreal ppm = 1.0;
        computeView(origin, ppm);
        m_panMm = QPointF(0.0, halfInfiniteMinPanY(ppm));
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

void Canvas::pushAddStrokeUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::AddStroke;
    m_undoStack.push_back(std::move(e));
    if (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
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
    e.infiniteLock = m_infiniteLock;
    m_undoStack.push_back(std::move(e));
    if (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
}

void Canvas::pushImagesUndo() {
    UndoEntry e;
    e.kind = UndoEntry::Kind::Images;
    e.images = m_images;
    // Strip transient hiResTile bitmaps from undo history so RAM stays tiny!
    for (CanvasImage& ci : e.images) {
        ci.hiResTile = QImage();
        ci.hiResLocalRectMm = QRectF();
        ci.hiResPpmDpr = 0.0;
    }
    m_undoStack.push_back(std::move(e));
    if (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
    emitUndoRedoState();
    emit documentModified();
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
    ci.image = image;
    ci.centerMm = visWorld.center();
    ci.halfW = wMm * 0.5;
    ci.halfH = hMm * 0.5;
    ci.angleRad = 0.0;
    m_images.push_back(std::move(ci));

    m_selectedIndices.clear();
    m_selectionBoundsMm = QRectF();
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

    for (int p = startPage; p <= endPage; ++p) {
        const QSizeF ptSize = pdfDoc->pagePointSize(p);
        if (ptSize.isEmpty()) {
            continue;
        }
        // Render a crisp overview bitmap (~1400 px max dim); zooming in lazily renders
        // full native HiDPI vector tiles straight from QPdfDocument!
        qreal baseScale = 2.0;
        const qreal maxPt = std::max(ptSize.width(), ptSize.height());
        if (maxPt * baseScale > 1400.0) {
            baseScale = 1400.0 / maxPt;
        }
        const QSize basePx(std::max(1, qRound(ptSize.width() * baseScale)),
                           std::max(1, qRound(ptSize.height() * baseScale)));
        QPdfDocumentRenderOptions baseOpts;
        baseOpts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
        QImage baseImg = PdfRenderUtil::renderPageWhite(*pdfDoc, p, basePx, baseOpts);
        if (baseImg.isNull()) {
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
        ci.image = std::move(baseImg);
        ci.centerMm = singlePage ? visWorld.center() : QPointF(centerX, curTopMm + hMm * 0.5);
        ci.halfW = wMm * 0.5;
        ci.halfH = hMm * 0.5;
        ci.angleRad = 0.0;
        ci.pdfDoc = pdfDoc;
        ci.pdfSourcePath = pdfSourcePath;
        ci.pdfPage = p;
        m_images.push_back(std::move(ci));
        curTopMm += hMm + 6.0;
    }

    const int count = static_cast<int>(m_images.size()) - firstNewIdx;
    if (count > 0) {
        m_selectedIndices.clear();
        m_selectionBoundsMm = QRectF();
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

    if (layout == PdfImportLayout::InfiniteCanvas) {
        m_paperMode = PaperMode::Infinite;
        m_infiniteLock = InfiniteLock{false, false, false, false};
    } else if (singlePage) {
        m_paperMode = PaperMode::Custom;
        m_infiniteLock = InfiniteLock{true, true, true, true};
    } else {
        // Multi-page Exact PDF or Side Margin: lock Top, Left & Right so pages stay framed while scrolling down!
        m_paperMode = PaperMode::Infinite;
        m_infiniteLock = InfiniteLock{true, false, true, true};
    }

    m_images.clear();
    const qreal pdfCenterX = marginLeftMm + refPdfW * 0.5;
    qreal curTopMm = 0.0;

    for (int p = startPage; p <= endPage; ++p) {
        const QSizeF ptSize = pdfDoc->pagePointSize(p);
        if (ptSize.isEmpty()) {
            continue;
        }
        qreal baseScale = 2.0;
        const qreal maxPt = std::max(ptSize.width(), ptSize.height());
        if (maxPt * baseScale > 1400.0) {
            baseScale = 1400.0 / maxPt;
        }
        const QSize basePx(std::max(1, qRound(ptSize.width() * baseScale)),
                           std::max(1, qRound(ptSize.height() * baseScale)));
        QPdfDocumentRenderOptions baseOpts;
        baseOpts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
        QImage baseImg = PdfRenderUtil::renderPageWhite(*pdfDoc, p, basePx, baseOpts);
        if (baseImg.isNull()) {
            continue;
        }

        const qreal aspect = ptSize.width() / std::max(1.0, ptSize.height());
        const qreal wMm = refPdfW;
        const qreal hMm = wMm / std::max(0.1, aspect);

        CanvasImage ci;
        ci.image = std::move(baseImg);
        ci.centerMm = QPointF(pdfCenterX, curTopMm + hMm * 0.5);
        ci.halfW = wMm * 0.5;
        ci.halfH = hMm * 0.5;
        ci.angleRad = 0.0;
        ci.pdfDoc = pdfDoc;
        ci.pdfSourcePath = pdfSourcePath;
        ci.pdfPage = p;
        m_images.push_back(std::move(ci));
        curTopMm += hMm + 6.0;
    }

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
    emit paperStyleChanged();
    emit documentModified();
    showToast(QString("Imported %1 PDF page%2")
                  .arg(m_images.size())
                  .arg(m_images.size() == 1 ? "" : "s"));
    update();
}

void Canvas::refreshSharpPdfTile(CanvasImage& ci, const QRectF& visWorld, qreal ppm, qreal dpr) {
    if (!ci.pdfDoc || ci.pdfPage < 0) {
        return;
    }
    const qreal targetScale = ppm * dpr;
    const qreal fullW = ci.halfW * 2.0 * targetScale;
    const qreal fullH = ci.halfH * 2.0 * targetScale;

    // If base overview bitmap already has >= 92% of needed resolution, no extra tile needed.
    if (ci.image.width() >= fullW * 0.92 && ci.image.height() >= fullH * 0.92) {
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

    // Cap single tile dimension at 4400 px (fits full 2858x1790 HiDPI + overscan at true 1:1!)
    // and keep virtual full-page size <= 24000 px for PDFium safety.
    qreal renderScale = targetScale;
    const qreal reqMaxPx = std::max(reqLocal.width(), reqLocal.height()) * renderScale;
    if (reqMaxPx > 4400.0) {
        renderScale *= (4400.0 / reqMaxPx);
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
    m_infiniteLock = entry.infiniteLock;
    if (modeChanged) {
        resetInkCache();
        clampPan();
    }
    emit paperStyleChanged();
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
        redoEntry.infiniteLock = m_infiniteLock;
        m_redoStack.push_back(std::move(redoEntry));
        applyPaperStyleEntry(entry);
    } else if (entry.kind == UndoEntry::Kind::Images) {
        UndoEntry redoEntry;
        redoEntry.kind = UndoEntry::Kind::Images;
        redoEntry.images = std::move(m_images);
        for (CanvasImage& ci : redoEntry.images) {
            ci.hiResTile = QImage();
            ci.hiResLocalRectMm = QRectF();
            ci.hiResPpmDpr = 0.0;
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
        undoEntry.infiniteLock = m_infiniteLock;
        m_undoStack.push_back(std::move(undoEntry));
        applyPaperStyleEntry(entry);
    } else if (entry.kind == UndoEntry::Kind::Images) {
        UndoEntry undoEntry;
        undoEntry.kind = UndoEntry::Kind::Images;
        undoEntry.images = std::move(m_images);
        for (CanvasImage& ci : undoEntry.images) {
            ci.hiResTile = QImage();
            ci.hiResLocalRectMm = QRectF();
            ci.hiResPpmDpr = 0.0;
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
    // Allow 3 ruled lines (24 mm) of clean white paper breathing room above y = 0,
    // so at the top scroll limit origin.y() sits at +24 mm down from the top edge.
    constexpr qreal kTopHeadroomMm = 24.0;
    return (height() * 0.5) / ppm - (m_pageHeightMm * 0.5 + kTopHeadroomMm);
}

void Canvas::clampPan() {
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

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);
    constexpr qreal kHeadroomMm = 24.0;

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
                                          m_pageWidthMm, m_pageHeightMm, m_infiniteLock);

    // Two-pass layering: ALL Markers strictly on the bottom layer, ALL Pen ink crisp on top!
    for (const Stroke& stroke : m_strokes) {
        if (stroke.penType != PenType::Highlighter ||
            !cacheWorld.intersects(StrokeMath::paddedBoundsMm(stroke))) {
            continue;
        }
        CanvasRenderer::drawStroke(painter, stroke, cacheOrigin, ppm);
    }
    for (const Stroke& stroke : m_strokes) {
        if (stroke.penType == PenType::Highlighter ||
            !cacheWorld.intersects(StrokeMath::paddedBoundsMm(stroke))) {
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
                                          m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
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
                                          m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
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

void Canvas::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPointF origin;
    qreal ppm = 1.0;
    computeView(origin, ppm);

    CanvasRenderer::drawPaperBackground(painter, rect(), m_paperMode, m_paperPattern,
                                        origin, ppm, m_zoom, m_pageWidthMm, m_pageHeightMm,
                                        homeWorldPoint(), m_paperBgColor, m_patternColor);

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

    // Bottom-most layer: pasted images & PDF pages (always underneath Marker & Pen ink!).
    if (!m_images.empty()) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (CanvasImage& ci : m_images) {
            const qreal diag = std::hypot(ci.halfW, ci.halfH);
            const QRectF aabb(ci.centerMm.x() - diag, ci.centerMm.y() - diag,
                              diag * 2.0, diag * 2.0);
            if (!visWorld.intersects(aabb)) {
                // Evict off-screen HiDPI PDF tiles to keep RAM low on long multi-page PDFs!
                if (!ci.hiResTile.isNull()) {
                    ci.hiResTile = QImage();
                    ci.hiResLocalRectMm = QRectF();
                    ci.hiResPpmDpr = 0.0;
                }
                continue;
            }
            if (!m_isNavigating && ci.pdfDoc) {
                refreshSharpPdfTile(ci, visWorld, ppm, dpr);
            }
            painter.save();
            painter.translate(origin + ci.centerMm * ppm);
            painter.rotate(ci.angleRad * (180.0 / 3.14159265358979323846));
            const QRectF dst(-ci.halfW * ppm, -ci.halfH * ppm,
                             ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm);
            painter.drawImage(dst, ci.image);
            if (!ci.hiResTile.isNull() && !ci.hiResLocalRectMm.isEmpty()) {
                const QRectF tileDst(ci.hiResLocalRectMm.left() * ppm,
                                     ci.hiResLocalRectMm.top() * ppm,
                                     ci.hiResLocalRectMm.width() * ppm,
                                     ci.hiResLocalRectMm.height() * ppm);
                const bool exactScale =
                    std::abs(ci.hiResPpmDpr - ppm * dpr) / std::max(1e-6, ppm * dpr) < 0.02;
                painter.setRenderHint(QPainter::SmoothPixmapTransform, !exactScale);
                painter.drawImage(tileDst, ci.hiResTile);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            }
            painter.setPen(QPen(QColor(148, 163, 184, 140), 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(dst);
            painter.restore();
        }
        painter.restore();
    }

    // Live active Marker draws UNDERNEATH m_inkCache so pen ink stays 100% vivid even while highlighting!
    if (m_isDrawing && m_activeStroke.penType == PenType::Highlighter) {
        painter.save();
        CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
        CanvasRenderer::drawStroke(painter, m_activeStroke, origin, ppm);
        painter.restore();
    }

    if (!m_strokes.empty() && !m_inkCache.isNull() && !m_inkCacheContentMm.isEmpty()) {
        const QRectF blitWorld = m_inkCacheContentMm.intersected(visWorld).intersected(m_inkCacheWorldMm);
        if (!blitWorld.isEmpty()) {
            painter.save();
            CanvasRenderer::applyClipForPaperMode(painter, m_paperMode, origin, ppm,
                                                  m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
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
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
        CanvasRenderer::drawStroke(painter, m_activeStroke, origin, ppm);
        painter.restore();
    }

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
                                      ? QString("%1°").arg(qRound(m_snapLineAngleDeg))
                                      : QString("%1°").arg(m_snapLineAngleDeg, 0, 'f', 1);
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
                                              m_pageWidthMm, m_pageHeightMm, m_infiniteLock);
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
        // Straight-line selection: NO dashed box — show two crisp draggable endpoint handles!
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
                                          ? QString("%1°").arg(qRound(m_snapLineAngleDeg))
                                          : QString("%1°").arg(m_snapLineAngleDeg, 0, 'f', 1);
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
                ? QString("ROTATE %1°").arg(qRound(m_snapLineAngleDeg))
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
                ? QString("ROTATE %1°").arg(qRound(m_snapLineAngleDeg))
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

        const QString tagText =
            m_isRotatingSelection
                ? QString("ROTATE %1°").arg(qRound(m_rotateCurrentAngleDeg))
                : QString("DRAG OR ROTATE");
        const QRectF tag(16.0, 62.0, 138.0, 26.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(37, 99, 235, 210));
        painter.drawRoundedRect(tag, 13.0, 13.0);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, tagText);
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
    if (m_toolMode == ToolMode::Marker) {
        m_activeStroke.color = m_markerColor;
        m_activeStroke.baseWidth = m_markerWidthMm;
        m_activeStroke.penType = PenType::Highlighter;
        m_activeStroke.pressureSensitivity = 0.0;
        m_activeStroke.markerShape = m_markerShape;
        m_activeStroke.lineStyle = LineStyle::Solid;
        m_activeStroke.points.push_back(StrokePoint{worldPos, 0.5});
        if (m_markerMode == MarkerMode::Vectorial) {
            m_activeStroke.points.push_back(StrokePoint{worldPos, 0.5});
        }
    } else {
        m_activeStroke.color = m_penColor;
        m_activeStroke.baseWidth = m_penWidthMm;
        m_activeStroke.penType = m_penType;
        m_activeStroke.pressureSensitivity = m_pressureSensitivity;
        m_activeStroke.lineStyle = m_penLineStyle;
        m_activeStroke.points.push_back(StrokePoint{worldPos, clampedP});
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

    // Reset hold-to-straighten timer whenever the pen moves beyond a 1.3 mm jitter zone.
    if (m_lineSnapEnabled &&
        std::hypot(worldPos.x() - m_holdAnchorWorldMm.x(),
                   worldPos.y() - m_holdAnchorWorldMm.y()) > 1.3) {
        m_holdAnchorWorldMm = worldPos;
        m_holdSnapTimer.start(m_lineSnapHoldMs);
    }

    // Exponential Moving Average stabilization:
    //   0.0 -> alpha = 1.00 (raw stylus input)
    //   0.5 -> alpha = 0.61 (smooth handwriting, negligible lag)
    //   1.0 -> alpha = 0.22 (strong calligraphy / diagram smoothing)
    const qreal stab = (m_toolMode == ToolMode::Marker) ? 0.30 : m_stabilization;
    const qreal posAlpha = 1.0 - 0.78 * stab;
    m_filteredStrokePos = m_filteredStrokePos + (worldPos - m_filteredStrokePos) * posAlpha;
    m_filteredPressure = m_filteredPressure + (clampedP - m_filteredPressure) * 0.45;

    if (!m_activeStroke.points.empty()) {
        const QPointF prev = m_activeStroke.points.back().pos;
        if (std::hypot(m_filteredStrokePos.x() - prev.x(), m_filteredStrokePos.y() - prev.y()) < 0.08) {
            return;
        }
    }
    m_activeStroke.points.push_back(StrokePoint{m_filteredStrokePos, m_filteredPressure});
    StrokeMath::expandBounds(m_activeStroke.boundsMm, m_filteredStrokePos, false);
    update();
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
        pushAddStrokeUndo();
        stampStrokeToCache(m_activeStroke);
        m_strokes.push_back(std::move(m_activeStroke));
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
    m_selectedImageIndex = -1;
    m_showPasteBarAtAnchor = false;
    update();
}

void Canvas::deleteSelection() {
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        pushImagesUndo();
        m_images.erase(m_images.begin() + m_selectedImageIndex);
        m_selectedImageIndex = -1;
        update();
        return;
    }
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
    const bool activeTransform = m_isDraggingSelection || m_isRotatingSelection ||
                                 m_editingLineEndpoint >= 0 || m_editingRectCorner >= 0 ||
                                 m_isRotatingRect || m_isDraggingImage ||
                                 m_editingImageCorner >= 0 || m_isRotatingImage;
    const bool hasSelection = (hasStrokeSel || hasImgSel) && !activeTransform;
    const bool hasClip = !m_clipboardStrokes.empty() || !m_clipboardImage.isNull();
    const bool showPasteOnly = !hasSelection && m_showPasteBarAtAnchor && hasClip &&
                               !m_isSelectingLasso && !activeTransform;
    const bool showBar = hasSelection || showPasteOnly;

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
    } else if (showPasteOnly) {
        const QPoint pt = (origin + m_pasteAnchorWorldMm * ppm).toPoint();
        screenRect = QRect(pt.x(), pt.y(), 1, 1);
    }

    if (showBar != m_lastSelBarVisible ||
        (showBar && screenRect != m_lastSelScreenRect) ||
        hasSelection != m_lastSelHasSelection ||
        hasStrokeSel != m_lastSelHasStrokes ||
        hasClip != m_lastSelHasClipboard) {
        m_lastSelBarVisible = showBar;
        m_lastSelScreenRect = screenRect;
        m_lastSelHasSelection = hasSelection;
        m_lastSelHasStrokes = hasStrokeSel;
        m_lastSelHasClipboard = hasClip;
        emit selectionUiChanged(showBar, screenRect, hasSelection, hasStrokeSel, hasClip);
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
        update();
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
    update();
}

void Canvas::duplicateSelection() {
    if (m_selectedImageIndex >= 0 && m_selectedImageIndex < static_cast<int>(m_images.size())) {
        pushImagesUndo();
        CanvasImage copy = m_images[m_selectedImageIndex];
        copy.centerMm += QPointF(8.0, 8.0);
        m_images.push_back(std::move(copy));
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
    if (m_isDraggingSelection) {
        endSelectionDrag();
        return;
    }
    if (!m_isSelectingLasso) {
        return;
    }
    m_isSelectingLasso = false;

    m_selectedIndices.clear();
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
        m_editingLineEndpoint < 0 && m_editingRectCorner < 0 && !m_isRotatingRect &&
        !m_isDraggingImage && m_editingImageCorner < 0 && !m_isRotatingImage &&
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
        } else if (m_isLaserDrawing) {
            if (event->pressure() <= 0.0 && event->buttons() == Qt::NoButton) {
                endLaser();
            } else {
                continueLaser(worldPos);
            }
        } else if (m_isSelectingLasso || m_isDraggingSelection ||
                   m_isRotatingSelection || m_editingLineEndpoint >= 0 ||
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
        if (m_isPenPanning) {
            m_isPenPanning = false;
            m_sharpTimer.stop();
            m_isNavigating = false;
            update();
        } else if (m_isErasing) {
            endErase();
        } else if (m_isLaserDrawing) {
            endLaser();
        } else if (m_isSelectingLasso || m_isDraggingSelection ||
                   m_isRotatingSelection || m_editingLineEndpoint >= 0 ||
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
    } else if (event->button() == Qt::RightButton ||
               (event->button() == Qt::LeftButton && m_toolMode == ToolMode::Eraser)) {
        clearSelection();
        beginErase(screenToWorld(event->position()));
        event->accept();
    } else if (event->button() == Qt::LeftButton && m_toolMode == ToolMode::Lasso) {
        beginLassoSelect(screenToWorld(event->position()));
        event->accept();
    } else if (event->button() == Qt::LeftButton && m_toolMode == ToolMode::Laser) {
        beginLaser(screenToWorld(event->position()));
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
        (!m_selectedIndices.empty() || !m_draggingStrokes.empty() || m_selectedImageIndex >= 0)) {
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
            m_isDraggingSelection || m_isRotatingSelection ||
            m_editingLineEndpoint >= 0 || m_editingRectCorner >= 0 || m_isRotatingRect ||
            m_isDraggingImage || m_editingImageCorner >= 0 || m_isRotatingImage) {
            resetTouchIds();
            e->accept();
            return true;
        }

        const bool penNearby = m_hasSeenPen && (m_lastPenTimer.elapsed() < kPenPalmCooldownMs);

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
