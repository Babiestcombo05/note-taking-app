#pragma once

#include "core/Types.h"

#include <QColor>
#include <QElapsedTimer>
#include <QPixmap>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QTimer>
#include <QWidget>

#include <vector>

// Interactive drawing surface:
//   - Camera & gestures (1-finger inertial pan, 2-finger pinch, 2/3-finger tap undo/redo)
//   - Pixel-locked overscanned HiDPI ink cache (rendering delegated to CanvasRenderer)
//   - Pen, 3-mode Eraser (Stroke/Partial/Lasso), Lasso Select & Move
//   - Brand-agnostic stylus button detection & single-press toggle mode
class Canvas : public QWidget {
    Q_OBJECT

public:
    explicit Canvas(QWidget* parent = nullptr);

    PaperMode paperMode() const { return m_paperMode; }
    PaperPattern paperPattern() const { return m_paperPattern; }
    ToolMode toolMode() const { return m_toolMode; }
    qreal pageWidthMm() const { return m_pageWidthMm; }
    qreal pageHeightMm() const { return m_pageHeightMm; }
    QColor penColor() const { return m_penColor; }
    qreal penWidthMm() const { return m_penWidthMm; }
    PenType penType() const { return m_penType; }
    qreal pressureSensitivity() const { return m_pressureSensitivity; }
    qreal stabilization() const { return m_stabilization; }
    QColor markerColor() const { return m_markerColor; }
    qreal markerWidthMm() const { return m_markerWidthMm; }
    MarkerShape markerShape() const { return m_markerShape; }
    MarkerMode markerMode() const { return m_markerMode; }
    qreal eraserRadiusMm() const { return m_eraserRadiusMm; }
    bool hasClipboard() const { return !m_clipboardStrokes.empty(); }
    qreal zoom() const { return m_zoom; }
    bool isZoomLocked() const { return m_zoomLocked; }
    EraserMode eraserMode() const { return m_eraserMode; }

public slots:
    void setToolMode(ToolMode mode);
    void setEraserMode(EraserMode mode);
    void setEraserRadiusMm(qreal radiusMm);
    void setPenColor(const QColor& color);
    void setPenWidthMm(qreal widthMm);
    void setPenType(PenType type);
    void setPressureSensitivity(qreal sensitivity);
    void setStabilization(qreal stabilization);
    void setMarkerColor(const QColor& color);
    void setMarkerWidthMm(qreal widthMm);
    void setMarkerShape(MarkerShape shape);
    void setMarkerMode(MarkerMode mode);
    void copySelection();
    void duplicateSelection();
    void pasteClipboard();
    void deleteSelection();
    void setPaperMode(PaperMode mode);
    void setCustomPageSizeMm(qreal widthMm, qreal heightMm);
    void setPaperPattern(PaperPattern pattern);
    void setZoom(qreal zoom);
    void setZoomLocked(bool locked);
    void goToCenter();
    void resetView();
    void setPenButtonBinding(int slot, int bindCode, PenButtonAction action);
    void setPenButtonToggleMode(bool toggle);
    void startDetectPenButton(int slot); // 0 cancels, 1 or 2 detects next button press
    void undo();
    void redo();

signals:
    void zoomChanged(qreal zoom);
    void toolModeChanged(ToolMode mode);
    void penPopupRequested();
    void eraserPopupRequested();
    void penButtonDetected(int slot, int bindCode, const QString& label);
    void selectionUiChanged(bool showBar, const QRect& selectionScreenRect,
                            bool hasSelection, bool hasClipboard);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool event(QEvent* e) override;

private:
    // Camera / coordinate helpers.
    void computeView(QPointF& origin, qreal& ppm) const;
    QRectF visibleWorldRect(const QPointF& origin, qreal ppm) const;
    QPointF homeWorldPoint() const;
    qreal halfInfiniteMinPanY(qreal ppm) const;
    void clampPan();
    QPointF screenToWorld(const QPointF& screenPos) const;
    void zoomAround(const QPointF& anchorScreen, qreal factor);
    void scheduleSharpRebuild();
    void stopInertia(bool rebuildIfNeeded = false);

    // Offscreen ink cache management.
    void rebuildInkCache(const QPointF& origin, qreal ppm);
    void stampStrokeToCache(const Stroke& stroke);
    void eraseRegionFromCache(const QRectF& erasedWorldMm);
    void resetInkCache();

    // Undo / Redo + feedback toast.
    void pushAddStrokeUndo();
    void pushUndoSnapshot(std::vector<Stroke> snapshot);
    void showToast(const QString& text);

    // Stroke, Eraser & Lasso lifecycle.
    void beginStroke(const QPointF& worldPos, qreal pressure);
    void continueStroke(const QPointF& worldPos, qreal pressure);
    void endStroke();
    void beginErase(const QPointF& worldPos);
    void continueErase(const QPointF& worldPos);
    void endErase();
    void eraseAt(const QPointF& worldPos, qreal radiusMm);
    void erasePartialAt(const QPointF& worldPos, qreal radiusMm);
    void applyLassoErase();

    void beginLassoSelect(const QPointF& worldPos);
    void continueLassoSelect(const QPointF& worldPos);
    void endLassoSelect();
    void beginSelectionDrag(const QPointF& worldPos);
    void continueSelectionDrag(const QPointF& worldPos);
    void endSelectionDrag();
    void liftSelectionToDragging();
    void finishSelectionTransform();
    void beginSelectionRotate(const QPointF& worldPos);
    void continueSelectionRotate(const QPointF& worldPos);
    void endSelectionRotate();
    QPointF rotationHandleScreenPos(const QPointF& origin, qreal ppm) const;
    void notifySelectionUi(const QPointF& origin, qreal ppm);
    void clearSelection();
    void recomputeSelectionBounds();

    // Paper & tool settings.
    PaperMode m_paperMode = PaperMode::HalfInfinite;
    PaperPattern m_paperPattern = PaperPattern::Grid;
    ToolMode m_toolMode = ToolMode::Pen;
    EraserMode m_eraserMode = EraserMode::Stroke;
    QColor m_penColor = QColor("#1F2937");
    qreal m_penWidthMm = 0.65;
    PenType m_penType = PenType::Stylus;
    qreal m_pressureSensitivity = 0.50;
    qreal m_stabilization = 0.35;
    QColor m_markerColor = QColor("#FACC15");
    qreal m_markerWidthMm = 4.5;
    MarkerShape m_markerShape = MarkerShape::Chisel;
    MarkerMode m_markerMode = MarkerMode::Free;
    qreal m_eraserRadiusMm = 1.8;

    qreal m_pageWidthMm = 210.0;
    qreal m_pageHeightMm = 297.0;

    // Camera state.
    qreal m_zoom = 1.0;
    bool m_zoomLocked = false;
    QPointF m_panMm{0.0, -1e6}; // Clamped to halfInfiniteMinPanY() on first resize/show

    // Strokes & tool interaction state.
    std::vector<Stroke> m_strokes;
    Stroke m_activeStroke;
    QPointF m_filteredStrokePos;
    QPointF m_lastRawStrokePos;
    qreal m_filteredPressure = 0.5;
    bool m_isDrawing = false;
    bool m_isErasing = false;
    QPointF m_eraserWorldPos;
    QPolygonF m_lassoWorldPoints;

    // Lasso select, move, rotate & clipboard state.
    bool m_isSelectingLasso = false;
    bool m_isDraggingSelection = false;
    bool m_isRotatingSelection = false;
    QPointF m_lastDragWorldPos;
    QPointF m_rotateCenterMm;
    qreal m_rotateStartAngleRad = 0.0;
    qreal m_rotateCurrentAngleDeg = 0.0;
    std::vector<Stroke> m_rotateOriginalStrokes;
    std::vector<size_t> m_selectedIndices;
    std::vector<Stroke> m_draggingStrokes;
    std::vector<Stroke> m_clipboardStrokes;
    QRectF m_selectionBoundsMm;
    bool m_showPasteBarAtAnchor = false;
    QPointF m_pasteAnchorWorldMm;
    bool m_lastSelBarVisible = false;
    QRect m_lastSelScreenRect;
    bool m_lastSelHasSelection = false;
    bool m_lastSelHasClipboard = false;

    // Middle-mouse pan state.
    bool m_isMiddlePanning = false;
    QPointF m_lastMousePanPos;

    // Brand-agnostic stylus button bindings.
    PenButtonBinding m_buttonBindings[3] = {
        {static_cast<int>(Qt::RightButton),  PenButtonAction::Eraser},
        {static_cast<int>(Qt::MiddleButton), PenButtonAction::LassoSelect},
        {-1,                                 PenButtonAction::Eraser},
    };
    bool m_buttonToggleMode = true;
    Qt::MouseButtons m_prevHoverButtons = Qt::NoButton;
    bool m_prevHoverEraser = false;
    QElapsedTimer m_lastToggleTimer;
    int m_detectingSlot = 0;
    bool m_isPenPanning = false;
    QPointF m_lastPenPanPos;

    // Undo / Redo stacks.
    std::vector<UndoEntry> m_undoStack;
    std::vector<UndoEntry> m_redoStack;
    std::vector<Stroke> m_pendingUndoSnapshot;
    bool m_eraseDidModify = false;

    // Touch gesture & momentum state.
    bool m_isPanningTouch = false;
    int m_panTouchId = -1;
    QPointF m_lastSingleTouchPos;
    QPointF m_panVelocityPxPerSec{0.0, 0.0};
    QElapsedTimer m_touchVelTimer;

    bool m_isPinching = false;
    int m_pinchId0 = -1;
    int m_pinchId1 = -1;
    QPointF m_lastTouchMid;
    qreal m_lastTouchDist = 0.0;

    int m_gestureMaxFingers = 0;
    QElapsedTimer m_gestureTimer;
    QPointF m_gestureStartPos[4];
    int m_gestureIds[4] = {-1, -1, -1, -1};
    qreal m_gestureMaxMovePx = 0.0;
    bool m_gestureSawPalm = false;
    QElapsedTimer m_lastTapActionTimer;

    QTimer m_inertiaTimer;
    QElapsedTimer m_inertiaClock;

    bool m_hasSeenPen = false;
    QElapsedTimer m_lastPenTimer;

    // Pixel-locked overscanned transparent HiDPI ink cache.
    QPixmap m_inkCache;
    QRectF m_inkCacheWorldMm;
    QRectF m_inkCacheContentMm; // Tight union bounds of strokes actually painted in m_inkCache
    qreal m_inkCachePpm = 1.0;
    bool m_inkCacheDirty = true;
    QPointF m_lastPanDeltaMm;

    bool m_isNavigating = false;
    QTimer m_sharpTimer;

    QString m_toastText;
    QTimer m_toastTimer;
};
