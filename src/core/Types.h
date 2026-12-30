#pragma once

#include <QColor>
#include <QPointF>
#include <QRectF>

#include <vector>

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
    Lasso // Select strokes with a loop and drag/rotate/copy/duplicate them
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
    QPointF pos;    // mm relative to world origin
    qreal pressure; // 0.0 (light) .. 1.0 (hard)
};

// A complete stroke (one pen-down -> move -> pen-up gesture).
struct Stroke {
    std::vector<StrokePoint> points;
    QRectF boundsMm;                           // Bounding box in mm (for fast culling & erasing)
    QColor color = QColor("#1F2937");          // Captured from active pen/marker color when drawn
    qreal baseWidth = 0.65;                    // Captured from active pen/marker width (mm) when drawn
    PenType penType = PenType::Stylus;         // Captured from active pen type (Highlighter for Marker)
    qreal pressureSensitivity = 0.50;          // Captured from active sensitivity when drawn
    MarkerShape markerShape = MarkerShape::Chisel; // Tip cap shape for Marker/Highlighter strokes
};

// Lightweight Undo/Redo entry:
//   - Drawing a stroke stores NO full-page copy (O(1) instant pen-up!).
//   - Rare bulk edits (erase/move/delete) store a snapshot.
struct UndoEntry {
    enum class Kind { AddStroke, Snapshot };
    Kind kind = Kind::Snapshot;
    Stroke stroke;                // Used for redo of AddStroke
    std::vector<Stroke> snapshot; // Used for Snapshot undo/redo
};
