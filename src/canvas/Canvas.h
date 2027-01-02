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

#include <functional>
#include <vector>

// Interactive drawing surface:
//   - Camera & gestures (1-finger inertial pan, 2-finger pinch, 2/3-finger tap undo/redo)
//   - Pixel-locked overscanned HiDPI ink cache (rendering delegated to CanvasRenderer)
//   - Pen, 3-mode Eraser (Stroke/Partial/Lasso), Lasso Select & Move
//   - Brand-agnostic stylus button detection & single-press toggle mode
class Canvas : public QWidget {
    Q_OBJECT

public:
    enum class PdfImportLayout {
        ExactPdf,
        SideMarginRight,
        SideMarginLeft,
        SideMarginBoth,
        InfiniteCanvas
    };

    explicit Canvas(QWidget* parent = nullptr);

    PaperMode paperMode() const { return m_paperMode; }
    PaperPattern paperPattern() const { return m_paperPattern; }
    InfiniteLock infiniteLock() const { return m_infiniteLock; }
    bool isInfiniteMode() const {
        return m_paperMode == PaperMode::Infinite || m_paperMode == PaperMode::HalfInfinite;
    }
    bool isFinitePageMode() const {
        return m_paperMode == PaperMode::A4 || m_paperMode == PaperMode::Custom;
    }
    int pageCount() const { return m_pageCount; }
    int currentVisiblePageIndex() const;
    PaperPattern pagePatternFor(int pageIndex) const;
    QColor pageBgColorFor(int pageIndex) const;
    QColor pagePatternColorFor(int pageIndex) const;
    PageStyleOverride pageStyleOverride(int pageIndex) const;
    QPixmap renderPageThumbnail(int pageIndex, const QSize& logicalSize) const;
    QImage captureCurrentViewSnapshot(int maxDimPx = 1280);
    QImage captureRegionSnapshot(const QRectF& worldRectMm, int maxDimPx = 1400) const;
    QImage captureSelectionSnapshot(int maxDimPx = 1400) const;
    const std::vector<AudioClip>& audioClips() const { return m_audioClips; }
    const std::vector<AudioPin>& audioPins() const { return m_audioPins; }
    void addAudioClip(const AudioClip& clip);
    void removeAudioClip(const QString& clipId);
    void addAudioPinForClip(const AudioClip& clip);
    void removeAudioPin(const QString& pinId);
    void setAudioRecordingContext(const QString& recId, std::function<qint64()> clockFn);
    void setAudioReplayState(bool active, const QString& clipId, qint64 posMs, bool playing = true);
    ToolMode toolMode() const { return m_toolMode; }
    qreal pageWidthMm() const { return m_pageWidthMm; }
    qreal pageHeightMm() const { return m_pageHeightMm; }
    QColor penColor() const { return m_penColor; }
    qreal penWidthMm() const { return m_penWidthMm; }
    PenType penType() const { return m_penType; }
    qreal pressureSensitivity() const { return m_pressureSensitivity; }
    qreal stabilization() const { return m_stabilization; }
    LineStyle penLineStyle() const { return m_penLineStyle; }
    QColor paperBgColor() const { return m_paperBgColor; }
    QColor patternColor() const { return m_patternColor; }
    QColor markerColor() const { return m_markerColor; }
    qreal markerWidthMm() const { return m_markerWidthMm; }
    MarkerShape markerShape() const { return m_markerShape; }
    MarkerMode markerMode() const { return m_markerMode; }
    QColor laserColor() const { return m_laserColor; }
    int laserHoldMs() const { return m_laserHoldMs; }
    qreal eraserRadiusMm() const { return m_eraserRadiusMm; }
    bool canUndo() const { return !m_undoStack.empty(); }
    bool canRedo() const { return !m_redoStack.empty(); }
    bool hasClipboard() const { return !m_clipboardStrokes.empty() || !m_clipboardImage.isNull(); }
    bool hasStrokeSelection() const { return !m_selectedIndices.empty(); }
    QColor selectionSampleColor() const;
    qreal selectionSampleWidthMm() const;
    std::vector<Stroke> selectedStrokesCopy() const;
    NoteDocument exportDocument(const QString& title) const;
    void loadDocument(const NoteDocument& doc);
    void clearDocument();
    bool isInteracting() const;
    qreal zoom() const { return m_zoom; }
    bool isZoomLocked() const { return m_zoomLocked; }
    bool zoomOutAlignEnabled() const { return m_zoomOutAlignEnabled; }
    ZoomOutAlignMode zoomOutAlignMode() const { return m_zoomOutAlignMode; }
    qreal zoomOutAlignStrength() const { return m_zoomOutAlignStrength; }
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
    void setPenLineStyle(LineStyle style);
    void setPaperBgColor(const QColor& color, bool recordUndo = true);
    void setPatternColor(const QColor& color, bool recordUndo = true);
    void setPaperColors(const QColor& bgColor, const QColor& patternColor, bool recordUndo = true);
    void setMarkerColor(const QColor& color);
    void setMarkerWidthMm(qreal widthMm);
    void setMarkerShape(MarkerShape shape);
    void setMarkerMode(MarkerMode mode);
    void setLaserColor(const QColor& color);
    void setLaserHoldMs(int ms);
    void setLineSnapEnabled(bool enabled);
    void setLineSnapHoldMs(int ms);
    void copySelection();
    void duplicateSelection();
    void pasteClipboard();
    void deleteSelection();
    void setSelectionStyle(const QColor& color, qreal widthMm, bool applyColor, bool applyWidth);
    void insertSticker(const Sticker& sticker);
    void insertGeometricShape(GeometricShapeKind kind, int customSides = 5);
    void showToastMessage(const QString& text);
    void insertImage(const QImage& image, const QString& toastLabel = "Image pasted");
    void insertPdfPages(std::shared_ptr<QPdfDocument> pdfDoc, int startPage, int endPage,
                        const QString& pdfSourcePath = QString());
    void importPdfAsDocument(std::shared_ptr<QPdfDocument> pdfDoc, int startPage, int endPage,
                             const QString& pdfSourcePath, PdfImportLayout layout,
                             PaperPattern pattern);
    void setPaperMode(PaperMode mode, bool recordUndo = true);
    void setInfiniteLock(const InfiniteLock& lock, bool recordUndo = true);
    void setCustomPageSizeMm(qreal widthMm, qreal heightMm, bool recordUndo = true);
    void setPaperPattern(PaperPattern pattern, bool recordUndo = true);
    void setZoom(qreal zoom);
    void setZoomLocked(bool locked);
    void setZoomOutAlignEnabled(bool enabled);
    void setZoomOutAlignMode(ZoomOutAlignMode mode);
    void setZoomOutAlignStrength(qreal strength);
    void goToCenter();
    void resetView();
    void jumpToPage(int pageIndex);
    void addPage();
    void insertPageAfter(int pageIndex);
    void insertBlankWhitePageAfter(int pageIndex);
    void duplicatePage(int pageIndex);
    void movePage(int fromIndex, int toIndex);
    void deletePage(int pageIndex);
    void setPagePattern(int pageIndex, PaperPattern pattern, bool recordUndo = true);
    void setPageBgColor(int pageIndex, const QColor& color, bool recordUndo = true);
    void setPageStyle(int pageIndex, const PageStyleOverride& style, bool recordUndo = true);
    void resetPageStyleToDefault(int pageIndex, bool recordUndo = true);
    void setPenButtonBinding(int slot, int bindCode, PenButtonAction action);
    void setPenButtonToggleMode(bool toggle);
    void startDetectPenButton(int slot); // 0 cancels, 1 or 2 detects next button press
    void undo();
    void redo();
    void clearSelection();

signals:
    void zoomChanged(qreal zoom);
    void toolModeChanged(ToolMode mode);
    void penPopupRequested();
    void eraserPopupRequested();
    void penButtonDetected(int slot, int bindCode, const QString& label);
    void selectionUiChanged(bool showBar, const QRect& selectionScreenRect,
                            bool hasSelection, bool hasStrokeSelection,
                            bool hasClipboard, bool canAskAi);
    void undoRedoStateChanged(bool canUndo, bool canRedo);
    void paperStyleChanged();
    void pageCountChanged(int count);
    void audioPinPlayRequested(const QString& clipId);
    void documentModified();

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
    void applyBlockedZoomOutAlignment(qreal oldZoom, qreal newZoom);
    QPointF screenToWorld(const QPointF& screenPos) const;
    void zoomAround(const QPointF& anchorScreen, qreal factor);
    void scheduleSharpRebuild();
    void stopInertia(bool rebuildIfNeeded = false);
    void syncInertiaInterval();
    void trimUndoStack();
    void ensurePdfBaseImage(CanvasImage& ci);
    void evictFarPdfBaseImages(const QRectF& visWorld);

    // Offscreen ink cache management.
    void rebuildInkCache(const QPointF& origin, qreal ppm);
    void stampStrokeToCache(const Stroke& stroke);
    void eraseRegionFromCache(const QRectF& erasedWorldMm);
    void resetInkCache();

    // Cached 60 FPS audio replay layers & movable audio stickers.
    void clearReplayCaches();
    void ensureReplayCaches(const QPointF& origin, qreal ppm, qreal dpr, const QRectF& visWorld);
    QRectF audioPinScreenRect(const AudioPin& pin, const QPointF& origin, qreal ppm,
                              QRectF* outRemoveBtn = nullptr) const;
    int hitTestAudioPin(const QPointF& screenPos, bool& hitRemoveBtn) const;
    void drawAudioPins(QPainter& painter, const QPointF& origin, qreal ppm) const;

    // Undo / Redo + feedback toast.
    void pushAddStrokeUndo();
    void pushUndoSnapshot(std::vector<Stroke> snapshot);
    void pushPaperStyleUndo();
    void pushImagesUndo();
    void pushPageEditUndo();
    void maybeAutoAppendPage(const QRectF& touchedWorldMm);
    qreal pageStrideMm() const { return m_pageHeightMm + kPageGapMm; }
    int pageIndexForY(qreal yMm) const;
    void applyPaperStyleEntry(const UndoEntry& entry);
    void emitUndoRedoState();
    void showToast(const QString& text);

    // Stroke, Eraser & Lasso lifecycle.
    void beginStroke(const QPointF& worldPos, qreal pressure);
    void continueStroke(const QPointF& worldPos, qreal pressure);
    void endStroke();
    void beginLaser(const QPointF& worldPos);
    void continueLaser(const QPointF& worldPos);
    void endLaser();
    void tickLaserFade();
    void triggerHoldLineSnap();
    void updateSnappedLineEnd(const QPointF& rawWorldPos);
    void updateSnappedRect(const QPointF& rawWorldPos);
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
    void beginSelectionScale(int cornerIdx, const QPointF& worldPos);
    void continueSelectionScale(const QPointF& worldPos);
    void endSelectionScale();
    const Stroke* singleSelectedLine() const;
    void beginLineEndpointEdit(int endpointIdx, const QPointF& worldPos);
    void continueLineEndpointEdit(const QPointF& worldPos);
    void endLineEndpointEdit();
    const Stroke* singleSelectedRect() const;
    QPointF rectRotateHandleScreenPos(const Stroke& rectStroke, const QPointF& origin, qreal ppm) const;
    void beginRectCornerResize(int cornerIdx, const QPointF& worldPos);
    void continueRectCornerResize(const QPointF& worldPos);
    void endRectCornerResize();
    void beginRectRotate(const QPointF& worldPos);
    void continueRectRotate(const QPointF& worldPos);
    void endRectRotate();
    int hitTestImageAt(const QPointF& worldPos) const;
    QPointF imageRotateHandleScreenPos(const CanvasImage& img, const QPointF& origin, qreal ppm) const;
    void beginImageDrag(const QPointF& worldPos);
    void continueImageDrag(const QPointF& worldPos);
    void endImageDrag();
    void beginImageResize(int cornerIdx, const QPointF& worldPos);
    void continueImageResize(const QPointF& worldPos);
    void endImageResize();
    void beginImageRotate(const QPointF& worldPos);
    void continueImageRotate(const QPointF& worldPos);
    void endImageRotate();
    void refreshSharpPdfTile(CanvasImage& ci, const QRectF& visWorld, qreal ppm, qreal dpr);
    QPointF snapEndpointRelativeToPivot(const QPointF& pivotMm, const QPointF& rawEndMm,
                                        qreal& outAngleDeg, bool& outAxisLocked) const;
    QPointF rotationHandleScreenPos(const QPointF& origin, qreal ppm) const;
    void notifySelectionUi(const QPointF& origin, qreal ppm);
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
    LineStyle m_penLineStyle = LineStyle::Solid;
    QColor m_paperBgColor = QColor("#FFFFFF");
    QColor m_patternColor = QColor("#D0DCEB");
    QColor m_markerColor = QColor("#FACC15");
    qreal m_markerWidthMm = 4.5;
    MarkerShape m_markerShape = MarkerShape::Chisel;
    MarkerMode m_markerMode = MarkerMode::Free;
    QColor m_laserColor = QColor("#EF4444");
    int m_laserHoldMs = 850;
    qreal m_eraserRadiusMm = 1.8;

    qreal m_pageWidthMm = 210.0;
    qreal m_pageHeightMm = 297.0;

    // Camera state.
    qreal m_zoom = 1.0;
    bool m_zoomLocked = false;
    bool m_zoomOutAlignEnabled = true;
    ZoomOutAlignMode m_zoomOutAlignMode = ZoomOutAlignMode::HorizontalOnly;
    qreal m_zoomOutAlignStrength = 0.65;
    QPointF m_panMm{0.0, -1e6}; // Clamped to halfInfiniteMinPanY() on first resize/show

    // Strokes, pasted images/PDFs & tool interaction state.
    std::vector<Stroke> m_strokes;
    std::vector<CanvasImage> m_images;
    int m_selectedImageIndex = -1;
    bool m_isDraggingImage = false;
    QPointF m_imageDragUnsnappedCenterMm;
    bool m_hasSnapGuideX = false;
    qreal m_snapGuideXMm = 0.0;
    bool m_hasSnapGuideY = false;
    qreal m_snapGuideYMm = 0.0;
    int m_editingImageCorner = -1;
    bool m_isRotatingImage = false;
    qreal m_imageAspectRatio = 1.0;
    QImage m_clipboardImage;
    qreal m_clipboardImageHalfW = 40.0;
    qreal m_clipboardImageHalfH = 30.0;
    Stroke m_activeStroke;
    QPointF m_filteredStrokePos;
    QPointF m_lastRawStrokePos;
    qreal m_filteredPressure = 0.5;
    bool m_isDrawing = false;

    // Temporary Laser Pointer trails (zero impact on m_strokes, m_inkCache, or Undo!).
    struct LaserStroke {
        std::vector<QPointF> pointsMm;
        QColor color;
    };
    std::vector<LaserStroke> m_laserStrokes;
    bool m_isLaserDrawing = false;
    qreal m_laserOpacity = 1.0;
    QPointF m_laserTipWorldMm;
    QElapsedTimer m_laserActivityTimer;
    QTimer m_laserFadeTimer;

    // Hold-to-snap shape & line state.
    bool m_lineSnapEnabled = true;
    int m_lineSnapHoldMs = 450;
    QTimer m_holdSnapTimer;
    QPointF m_holdAnchorWorldMm;
    bool m_isLineSnapped = false;
    bool m_isRectSnapped = false;
    bool m_isShapeSnapped = false;
    QPointF m_snapLineStartMm;
    qreal m_snapLinePressure = 0.5;
    qreal m_snapLineAngleDeg = 0.0;
    bool m_snapLineAxisLocked = false;
    QPointF m_snapRectCenterMm;
    qreal m_snapRectInitHalfW = 0.0;
    qreal m_snapRectInitHalfH = 0.0;
    qreal m_snapRectInitAngleRad = 0.0;
    qreal m_snapRectHoldStartDist = 1.0;
    qreal m_snapRectHoldStartAngle = 0.0;
    bool m_isErasing = false;
    QPointF m_eraserWorldPos;
    QPolygonF m_lassoWorldPoints;

    // Lasso select, move, rotate & clipboard state.
    bool m_isSelectingLasso = false;
    bool m_isDraggingSelection = false;
    bool m_isRotatingSelection = false;
    int m_scalingSelectionCorner = -1; // 0=TL, 1=TR, 2=BR, 3=BL proportional resize
    int m_editingLineEndpoint = -1; // -1 = none, 0 or 1 = dragging that endpoint of a selected straight line
    int m_editingRectCorner = -1;   // -1 = none, 0..3 = resizing that corner of a selected rectangle
    bool m_isRotatingRect = false;
    QPointF m_rectOppCornerMm;
    qreal m_rectInitAngleRad = 0.0;
    QPointF m_lastDragWorldPos;
    QPointF m_rotateCenterMm;
    qreal m_rotateStartAngleRad = 0.0;
    qreal m_rotateCurrentAngleDeg = 0.0;
    std::vector<Stroke> m_rotateOriginalStrokes;
    QPointF m_scaleAnchorMm;
    QPointF m_scaleOrigCornerMm;
    qreal m_scaleCurrentFactor = 1.0;
    std::vector<Stroke> m_scaleOriginalStrokes;
    std::vector<size_t> m_selectedIndices;
    std::vector<Stroke> m_draggingStrokes;
    std::vector<Stroke> m_clipboardStrokes;
    QRectF m_selectionBoundsMm;
    QRectF m_lassoRegionMm; // Remembered lasso crop region (works for strokes, PDFs, & images!)
    bool m_showPasteBarAtAnchor = false;
    QPointF m_pasteAnchorWorldMm;
    bool m_lastSelBarVisible = false;
    QRect m_lastSelScreenRect;
    bool m_lastSelHasSelection = false;
    bool m_lastSelHasStrokes = false;
    bool m_lastSelHasClipboard = false;
    bool m_lastSelCanAskAi = false;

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
    QImage m_noteCoverImage;
    InfiniteLock m_infiniteLock;
    int m_pageCount = 1;
    std::vector<PageStyleOverride> m_pageStyles;

    // Synchronized audio recording & live ink replay state.
    std::vector<AudioClip> m_audioClips;
    std::vector<AudioPin> m_audioPins;
    QString m_activeAudioRecId;
    std::function<qint64()> m_audioRecClockFn;
    bool m_audioReplayActive = false;
    bool m_audioReplayPlaying = false;
    QString m_audioReplayClipId;
    qint64 m_audioReplayPosMs = 0;

    // Two-layer HiDPI viewport caches for 60 FPS synchronized audio ink replay:
    //   - m_replayBaseCache: non-clip strokes (100%) + clip strokes (16% ghost)
    //   - m_replayRevealCache: completed clip strokes incrementally stamped at 100%
    QPixmap m_replayBaseCache;
    QPixmap m_replayRevealCache;
    QString m_replayCacheClipId;
    QSize m_replayCacheSize;
    qreal m_replayCacheDpr = 0.0;
    QPointF m_replayCacheOrigin;
    qreal m_replayCachePpm = 0.0;
    bool m_replayCacheDirty = true;
    std::vector<size_t> m_replayClipStrokeIndices;
    size_t m_replayStampedCursor = 0;
    qint64 m_replayRevealWatermarkMs = -1;

    // Movable Audio Sticker interaction state (pen, mouse & 1-finger touch).
    int m_draggingAudioPinIndex = -1;
    int m_audioPinTouchId = -1;
    QPointF m_audioPinPressScreen;
    QPointF m_audioPinDragStartMm;
    bool m_audioPinMoved = false;
};
