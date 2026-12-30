#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QTimer>
#include <QWidget>

#include <vector>

class QPushButton;

enum class PaperMode {
    A4,
    Custom,
    HalfInfinite, // Top boundary fixed at y = 0; free down, left, and right!
    Infinite      // Completely boundless in all 4 directions
};

enum class PaperPattern {
    Lined,
    Grid,
    Dotted,
    Blank
};

enum class ToolMode {
    Pen,
    Eraser,
    Lasso // Select strokes with a loop and drag them around without deleting
};

enum class EraserMode {
    Stroke,  // Deletes the entire stroke when touched
    Partial, // Splits strokes at the eraser circle (removes only the touched part)
    Lasso    // Draw a loop around strokes to delete everything inside
};

// Actions any stylus barrel button (Lenovo, HP, Surface, Dell, Wacom, etc.) can trigger.
enum class PenButtonAction {
    None,
    Eraser,
    LassoSelect,
    Pan,
    OpenPenPopup,
    OpenEraserPopup
};

// Brand-agnostic stylus button bindings (0 = unset, -1 = PointerType::Eraser).
struct PenButtonBinding {
    int code = 0; // Qt::MouseButton integer, 0 = none, -1 = inverted/eraser tip
    PenButtonAction action = PenButtonAction::None;
};

// One sampled point along a pen stroke.
// Coordinates are stored in logical world units (millimeters), NOT screen pixels:
//   - A4 paper occupies (0, 0) .. (210, 297).
//   - Custom paper occupies (0, 0) .. (m_pageWidthMm, m_pageHeightMm).
//   - HalfInfinite allows y >= 0, any x in (-inf, +inf).
//   - Infinite has NO bounds at all.
struct StrokePoint {
    QPointF pos;    // mm relative to world origin
    qreal pressure; // 0.0 (light) .. 1.0 (hard)
};

// A complete stroke (one pen-down -> move -> pen-up gesture).
struct Stroke {
    std::vector<StrokePoint> points;
    QRectF boundsMm;                  // Bounding box in mm (for fast culling & erasing)
    QColor color = QColor("#1F2937"); // Captured from active pen color when drawn
    qreal baseWidth = 0.65;           // Captured from active pen width (mm) when drawn
};

// Lightweight Undo/Redo entry (declared after Stroke so Stroke is known):
//   - Drawing a stroke stores NO full-page copy (O(1) instant pen-up!).
//   - Rare bulk edits (erase/move/delete) store a snapshot.
struct UndoEntry {
    enum class Kind { AddStroke, Snapshot };
    Kind kind = Kind::Snapshot;
    Stroke stroke;                // Used for redo of AddStroke
    std::vector<Stroke> snapshot; // Used for Snapshot undo/redo
};

// Canvas is our custom drawing surface.
// Performance & navigation architecture:
//   1. Desk, paper, shadow, border, patterns, and origin marker are drawn LIVE every frame.
//   2. Finished ink strokes are cached in a transparent, OVERSCANNED HiDPI QPixmap.
//   3. 1-finger pan has inertial momentum + instant tap-to-stop across ALL paper modes.
//   4. Zoom can be locked (and persisted via QSettings) so grid size & hand motion stay consistent.
class Canvas : public QWidget {
    Q_OBJECT

public:
    explicit Canvas(QWidget* parent = nullptr);

    PaperMode paperMode() const { return m_paperMode; }
    qreal pageWidthMm() const { return m_pageWidthMm; }
    qreal pageHeightMm() const { return m_pageHeightMm; }
    QColor penColor() const { return m_penColor; }
    qreal penWidthMm() const { return m_penWidthMm; }
    qreal eraserRadiusMm() const { return m_eraserRadiusMm; }
    qreal zoom() const { return m_zoom; }
    bool isZoomLocked() const { return m_zoomLocked; }
    EraserMode eraserMode() const { return m_eraserMode; }

public slots:
    void setToolMode(ToolMode mode);
    void setEraserMode(EraserMode mode);
    void setEraserRadiusMm(qreal radiusMm);
    void setPenColor(const QColor& color);
    void setPenWidthMm(qreal widthMm);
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

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

    // Handles 1-finger pan (with momentum & tap-to-stop) + 2-finger pinch-to-zoom,
    // while ignoring palms via pen-proximity cooldown and contact size checks.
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
    void updateCenterButtonVisibility(const QPointF& origin, qreal ppm);

    // Drawing helpers.
    void drawPaperBackground(QPainter& painter, const QPointF& origin, qreal ppm) const;
    void drawPattern(QPainter& painter, const QPointF& origin, qreal ppm,
                     const QRectF& regionMm, bool drawMarginLine) const;
    void drawStroke(QPainter& painter, const Stroke& stroke,
                    const QPointF& origin, qreal ppm) const;

    // Overscanned transparent ink cache management.
    void rebuildInkCache(const QPointF& origin, qreal ppm);
    void stampStrokeToCache(const Stroke& stroke);
    void eraseRegionFromCache(const QRectF& erasedWorldMm);
    void applyClipForPaperMode(QPainter& painter, const QPointF& origin, qreal ppm) const;

    // Undo / Redo helpers + toast feedback.
    void pushAddStrokeUndo();
    void pushUndoSnapshot(std::vector<Stroke> snapshot);
    void showToast(const QString& text);

    // Stroke lifecycle helpers.
    void beginStroke(const QPointF& worldPos, qreal pressure);
    void continueStroke(const QPointF& worldPos, qreal pressure);
    void endStroke();
    void beginErase(const QPointF& worldPos);
    void continueErase(const QPointF& worldPos);
    void endErase();
    void eraseAt(const QPointF& worldPos, qreal radiusMm);
    void erasePartialAt(const QPointF& worldPos, qreal radiusMm);
    void applyLassoErase();

    // Lasso select & move helpers (separate from Eraser Lasso!).
    void beginLassoSelect(const QPointF& worldPos);
    void continueLassoSelect(const QPointF& worldPos);
    void endLassoSelect();
    void beginSelectionDrag(const QPointF& worldPos);
    void continueSelectionDrag(const QPointF& worldPos);
    void endSelectionDrag();
    void clearSelection();
    void deleteSelection();
    void recomputeSelectionBounds();

    // Paper & tool settings.
    PaperMode m_paperMode = PaperMode::A4;
    PaperPattern m_paperPattern = PaperPattern::Lined;
    ToolMode m_toolMode = ToolMode::Pen;
    EraserMode m_eraserMode = EraserMode::Stroke;
    QColor m_penColor = QColor("#1F2937");
    qreal m_penWidthMm = 0.65;
    qreal m_eraserRadiusMm = 1.8;

    // Logical paper size in millimeters (used for A4/Custom, and as reference scale elsewhere).
    qreal m_pageWidthMm = 210.0;
    qreal m_pageHeightMm = 297.0;

    // Camera state (m_zoom = 1.0 fits reference page; m_panMm = (0,0) centers it).
    qreal m_zoom = 1.0;
    bool m_zoomLocked = false;
    QPointF m_panMm{0.0, 0.0};

    // Stored completed strokes + the stroke currently being drawn.
    std::vector<Stroke> m_strokes;
    Stroke m_activeStroke;
    bool m_isDrawing = false;
    bool m_isErasing = false;
    QPointF m_eraserWorldPos;
    QPolygonF m_lassoWorldPoints;

    // Lasso selection & drag-to-move state.
    bool m_isSelectingLasso = false;
    bool m_isDraggingSelection = false;
    QPointF m_lastDragWorldPos;
    std::vector<size_t> m_selectedIndices;
    std::vector<Stroke> m_draggingStrokes; // Temporarily lifted out of cache while moving
    QRectF m_selectionBoundsMm;

    // Middle-mouse pan state.
    bool m_isMiddlePanning = false;
    QPointF m_lastMousePanPos;

    // Brand-agnostic stylus button bindings (slot 0 = Button 1, slot 1 = Button 2, slot 2 = Tail Eraser).
    PenButtonBinding m_buttonBindings[3] = {
        {static_cast<int>(Qt::RightButton),  PenButtonAction::Eraser},
        {static_cast<int>(Qt::MiddleButton), PenButtonAction::LassoSelect},
        {-1,                                 PenButtonAction::Eraser},
    };
    bool m_buttonToggleMode = true; // True = single tap toggles tool; false = hold while touching
    Qt::MouseButtons m_prevHoverButtons = Qt::NoButton;
    bool m_prevHoverEraser = false;
    QElapsedTimer m_lastToggleTimer;
    int m_detectingSlot = 0; // 0 = normal, 1 = waiting for Btn 1, 2 = waiting for Btn 2
    bool m_isPenPanning = false;
    QPointF m_lastPenPanPos;

    // Undo / Redo stacks (O(1) for drawing; snapshots only for erase/move/delete).
    std::vector<UndoEntry> m_undoStack;
    std::vector<UndoEntry> m_redoStack;
    std::vector<Stroke> m_pendingUndoSnapshot;
    bool m_eraseDidModify = false;

    // Multi-finger tap detection (2-finger tap = Undo, 3-finger tap = Redo).
    int m_gestureMaxFingers = 0;
    QElapsedTimer m_gestureTimer;
    QPointF m_gestureStartPos[3];
    int m_gestureIds[3] = {-1, -1, -1};
    qreal m_gestureMaxMovePx = 0.0;

    // Brief floating feedback pill (e.g., "Undo", "Redo", "Eraser").
    QString m_toastText;
    QTimer m_toastTimer;

    // Touch gesture state (tracks exact hardware finger IDs so transitions never jump).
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

    // Inertial scrolling (smooth deceleration after lifting 1 finger).
    QTimer m_inertiaTimer;
    QElapsedTimer m_inertiaClock;

    // Pen-proximity guard for palm rejection during 1-finger touch scrolling.
    bool m_hasSeenPen = false;
    QElapsedTimer m_lastPenTimer;

    // Transparent overscanned HiDPI ink bitmap + exact world-mm region it covers.
    QPixmap m_inkCache;
    QRectF m_inkCacheWorldMm;
    qreal m_inkCachePpm = 1.0;
    bool m_inkCacheDirty = true;

    // True while actively pinching/scrolling/gliding (rebuilds crisp cache after pausing).
    bool m_isNavigating = false;
    QTimer m_sharpTimer;

    // Floating bottom-left button when roaming off-screen from center.
    QPushButton* m_centerButton = nullptr;
};
