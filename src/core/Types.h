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
    QRectF boundsMm;                  // Bounding box in mm (for fast culling & erasing)
    QColor color = QColor("#1F2937"); // Captured from active pen color when drawn
    qreal baseWidth = 0.65;           // Captured from active pen width (mm) when drawn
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
