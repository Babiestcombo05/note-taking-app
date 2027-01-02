#pragma once

#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QPixmap>
#include <QPointF>
#include <QRectF>

#include <memory>
#include <vector>

class QPdfDocument;

enum class PaperMode {
    A4,
    Custom,
    HalfInfinite, // Top boundary fixed at y = 0; free down, left, and right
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
    Marker,
    Eraser,
    Lasso, // Select strokes with a loop and drag/rotate/copy/duplicate/save as sticker
    Laser  // Temporary glowing pointer beam that fades out smoothly when you stop writing
};

enum class EraserMode {
    Stroke,  // Deletes the entire stroke when touched
    Partial, // Splits strokes at the eraser circle (removes only the touched part)
    Lasso    // Draw a loop around strokes to delete everything inside
};

enum class PenType {
    Stylus = 0,      // Balanced everyday digital pen
    Ballpoint = 1,   // Nearly uniform crisp ink (minimal pressure variation)
    Fountain = 2,    // Expressive pressure-driven thick/thin + natural tapers
    Highlighter = 3  // Translucent marker stroke
};

enum class LineStyle {
    Solid = 0,
    Dashed = 1,
    Dotted = 2
};

enum class StrokeShapeKind {
    Freehand = 0,
    Line = 1,
    Rectangle = 2,
    Ellipse = 3 // Covers both Circle (halfW == halfH) and Ellipse
};

enum class GeometricShapeKind {
    Square,
    Rectangle,
    Circle,
    Ellipse,
    Triangle,
    RightTriangle,
    Diamond,
    Pentagon,
    Hexagon,
    Octagon,
    Star,
    Line,
    Arrow,
    DoubleArrow,
    Axes2D,
    RegularNGon
};

enum class MarkerShape {
    Round = 0,
    Chisel = 1,
    Square = 2
};

enum class MarkerMode {
    Free = 0,      // Freehand smooth curve
    Vectorial = 1  // Straight vector line (with gentle horizontal/vertical snap)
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

enum class BarEdge {
    Top = 0,
    Bottom = 1,
    Left = 2,
    Right = 3
};

// Brand-agnostic stylus button binding (0 = unset, -1 = PointerType::Eraser).
struct PenButtonBinding {
    int code = 0; // Qt::MouseButton integer, 0 = none, -1 = inverted/eraser tip
    PenButtonAction action = PenButtonAction::None;
};

struct PenPreset {
    QColor color;
    qreal widthMm = 0.65;
    PenType penType = PenType::Stylus;
    qreal pressureSensitivity = 0.50; // 0.0 (uniform) .. 1.0 (maximum dynamic range)
    qreal stabilization = 0.35;       // 0.0 (raw input) .. 1.0 (strong smoothing)
    LineStyle lineStyle = LineStyle::Solid;
};

struct MarkerPreset {
    QColor color = QColor("#FACC15");
    qreal widthMm = 4.5;
    MarkerShape shape = MarkerShape::Chisel;
    MarkerMode mode = MarkerMode::Free;
};

// One sampled point along a pen stroke.
// Coordinates are stored in logical world units (millimeters), NOT screen pixels:
//   - A4 paper occupies (0, 0) .. (210, 297).
//   - Custom paper occupies (0, 0) .. (pageWidthMm, pageHeightMm).
//   - HalfInfinite allows y >= 0, any x in (-inf, +inf).
//   - Infinite has NO bounds at all.
struct StrokePoint {
    QPointF pos;            // mm relative to world origin
    qreal pressure = 0.5;   // 0.0 (light) .. 1.0 (hard)
    qint64 audioTimeMs = -1; // ms offset inside Stroke::audioRecordingId (-1 if not recorded)
};

// A complete stroke (one pen-down -> move -> pen-up gesture).
struct Stroke {
    std::vector<StrokePoint> points;
    QRectF boundsMm;                               // Bounding box in mm (for fast culling & erasing)
    QColor color = QColor("#1F2937");              // Captured from active pen/marker color when drawn
    qreal baseWidth = 0.65;                        // Captured from active pen/marker width (mm) when drawn
    PenType penType = PenType::Stylus;             // Captured from active pen type (Highlighter for Marker)
    qreal pressureSensitivity = 0.50;              // Captured from active sensitivity when drawn
    MarkerShape markerShape = MarkerShape::Chisel; // Tip cap shape for Marker/Highlighter strokes
    LineStyle lineStyle = LineStyle::Solid;        // Solid, Dashed, or Dotted pen style

    // Parametric shape metadata (for live & post-lasso rescale/rotate of Rectangles).
    StrokeShapeKind shapeKind = StrokeShapeKind::Freehand;
    QPointF shapeCenterMm;
    qreal shapeHalfW = 0.0;
    qreal shapeHalfH = 0.0;
    qreal shapeAngleRad = 0.0;

    // Optional synchronized audio recording link
    QString audioRecordingId;
    qint64 audioStartMs = -1;
    qint64 audioEndMs = -1;
};

// An audio clip recorded inside a note (stored in .assets/ for portable sync).
struct AudioClip {
    QString id;
    QString title;
    QString filePath;     // Absolute or .assets-relative path
    qint64 durationMs = 0;
    QDateTime createdAt;
};

// A movable, clickable Audio Sticker pinned onto the canvas next to handwritten notes.
struct AudioPin {
    QString id;           // Unique sticker pin ID
    QString clipId;       // Links to AudioClip::id
    QString label;        // Display label (e.g. "Recording 1")
    qint64 durationMs = 0;
    QPointF posMm;        // Center position in world mm
};

// Reusable saved group of strokes (normalized around (0, 0) in mm).
struct Sticker {
    QString id;
    std::vector<Stroke> strokes;
    QRectF boundsMm; // Normalized bounding box centered at (0, 0)
};

// An image or rendered PDF page pasted onto the canvas (always drawn below ink/marker).
struct CanvasImage {
    QImage image;                            // Base raster (Format_RGB32 / ARGB32_Premultiplied; lazy for large PDFs)
    QString imageAssetPath;                  // Deduplicated .assets/ path on disk (avoids PNG re-encoding on every save!)
    QPointF centerMm;
    qreal halfW = 40.0;
    qreal halfH = 30.0;
    qreal angleRad = 0.0;

    // Optional live PDF backing for razor-sharp zoom-adaptive re-rendering (via Qt6::Pdf).
    std::shared_ptr<QPdfDocument> pdfDoc;
    QString pdfSourcePath; // Source or .assets relative/absolute PDF path for persistence
    int pdfPage = -1;

    // Transient screen-resolution display cache (1:1 blit during pan with zero software scaling!).
    QPixmap displayCache;
    QSize displayCachePx;

    // High-resolution viewport tile cache (re-rendered lazily on zoom settle).
    QImage hiResTile;
    QRectF hiResLocalRectMm; // Sub-rect in page-local mm [-halfW..+halfW, -halfH..+halfH]
    qreal hiResPpmDpr = 0.0;
};

// Directional scroll locks for Infinite Canvas (any combination of Top/Bottom/Left/Right).
struct InfiniteLock {
    bool blockTop = true;     // Default: blocked at top, infinite down/left/right
    bool blockBottom = false;
    bool blockLeft = false;
    bool blockRight = false;

    bool operator==(const InfiniteLock& o) const {
        return blockTop == o.blockTop && blockBottom == o.blockBottom &&
               blockLeft == o.blockLeft && blockRight == o.blockRight;
    }
    bool operator!=(const InfiniteLock& o) const { return !(*this == o); }
};

// Vertical spacing (mm) between stacked pages in finite A4 / Custom multi-page mode.
constexpr qreal kPageGapMm = 14.0;

// Tight breathing room (mm) past blocked edges in direction-locked Infinite Canvas
// (5 mm = exactly 1 grid square so strokes align snugly with screen edges).
constexpr qreal kInfiniteBlockHeadroomMm = 5.0;

// Axis behavior for automatic camera alignment when zooming out on direction-blocked Infinite Canvas.
enum class ZoomOutAlignMode {
    HorizontalOnly = 0, // Align Left/Right only (keeps vertical position in middle of long notes!)
    SmartNearEdge = 1,  // Always align Left/Right; align Top/Bottom only when already near that edge
    BothAxes = 2,       // Align both Horizontal and Vertical blocked edges
    VerticalOnly = 3    // Align Top/Bottom blocked edges only
};

// Optional per-page layout override for multi-page (A4 / Custom) documents.
// When has* is false, that property seamlessly inherits the document default.
struct PageStyleOverride {
    bool hasPattern = false;
    PaperPattern pattern = PaperPattern::Grid;
    bool hasBgColor = false;
    QColor bgColor = QColor("#FFFFFF");
    bool hasPatternColor = false;
    QColor patternColor = QColor("#D0DCEB");

    bool isDefault() const { return !hasPattern && !hasBgColor && !hasPatternColor; }
    bool operator==(const PageStyleOverride& o) const {
        return hasPattern == o.hasPattern && (!hasPattern || pattern == o.pattern) &&
               hasBgColor == o.hasBgColor && (!hasBgColor || bgColor == o.bgColor) &&
               hasPatternColor == o.hasPatternColor && (!hasPatternColor || patternColor == o.patternColor);
    }
    bool operator!=(const PageStyleOverride& o) const { return !(*this == o); }
};

// Complete serializable note document (stored as one .noteapp JSON file on disk).
struct NoteDocument {
    QString title = "Untitled Note";
    PaperMode paperMode = PaperMode::HalfInfinite;
    PaperPattern paperPattern = PaperPattern::Grid;
    qreal pageWidthMm = 210.0;
    qreal pageHeightMm = 297.0;
    int pageCount = 1; // Number of stacked pages in A4 / Custom mode
    std::vector<PageStyleOverride> pageStyles; // Optional per-page overrides (indexed by page)
    InfiniteLock infiniteLock;
    QColor paperBgColor = QColor("#FFFFFF");
    QColor patternColor = QColor("#D0DCEB");
    qreal zoom = 1.0;
    QPointF panMm{0.0, -1e6};
    QImage coverImage; // Optional custom notebook cover image
    std::vector<Stroke> strokes;
    std::vector<CanvasImage> images;
    std::vector<AudioClip> audioClips;
    std::vector<AudioPin> audioPins;
};

// Lightweight Undo/Redo entry covering strokes, images/PDFs, page edits, bulk edits, AND paper style changes.
struct UndoEntry {
    enum class Kind { AddStroke, Snapshot, PaperStyle, Images, PageEdit };
    Kind kind = Kind::Snapshot;
    Stroke stroke;                     // Used for redo of AddStroke
    std::vector<Stroke> snapshot;      // Used for Snapshot / PageEdit undo/redo
    std::vector<CanvasImage> images;   // Used for Images / PageEdit undo/redo

    // Used when kind == PaperStyle or PageEdit:
    QColor bgColor = QColor("#FFFFFF");
    QColor patternColor = QColor("#D0DCEB");
    PaperMode paperMode = PaperMode::HalfInfinite;
    PaperPattern paperPattern = PaperPattern::Grid;
    qreal pageWidthMm = 210.0;
    qreal pageHeightMm = 297.0;
    int pageCount = 1;
    std::vector<PageStyleOverride> pageStyles;
    InfiniteLock infiniteLock;
};
