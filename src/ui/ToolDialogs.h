#pragma once

#include "core/Types.h"

#include <QColor>
#include <QPoint>
#include <QSize>

class QWidget;

namespace ToolDialogs {

enum class PenDialogResult {
    Cancelled,
    Applied,
    SavedPreset
};

struct PenSettingsState {
    QColor color = QColor("#1F2937");
    qreal widthMm = 0.65;
    PenType penType = PenType::Stylus;
    qreal pressureSensitivity = 0.50;
    qreal stabilization = 0.35;
    LineStyle lineStyle = LineStyle::Solid;
};

struct MarkerSettingsState {
    QColor color = QColor("#FACC15");
    qreal widthMm = 4.5;
    MarkerShape shape = MarkerShape::Chisel;
    MarkerMode mode = MarkerMode::Free;
};

struct EraserDialogResult {
    bool accepted = false;
    EraserMode mode = EraserMode::Stroke;
    qreal radiusMm = 1.8;
};

struct ShapePickerResult {
    bool accepted = false;
    GeometricShapeKind kind = GeometricShapeKind::Square;
    int customSides = 5;
};

struct SelectionStyleResult {
    bool accepted = false;
    bool applyColor = false;
    bool applyWidth = false;
    QColor color = QColor("#1F2937");
    qreal widthMm = 0.65;
};

// Computes a clean popup position adjacent to a button along any screen edge.
QPoint anchorNearButton(QWidget* btn, const QSize& dlgSize, BarEdge edge, QWidget* parentWindow);

// Opens the Pen Settings popup (live preview, pen type, colors, size, Advanced Options submenu).
PenDialogResult showPenSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                PenSettingsState& stateInOut);

// Opens the Marker Settings popup (live preview, color, size, tip shape, Free vs Vectorial mode).
PenDialogResult showMarkerSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                   MarkerSettingsState& stateInOut);

// Opens the Eraser Settings popup (Whole Stroke, Partial, Lasso Erase + radius slider).
EraserDialogResult showEraserSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                      EraserMode currentMode, qreal currentRadiusMm);

// Opens the Laser Pointer Settings popup (color swatches + fade delay slider).
bool showLaserSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                       QColor& colorInOut, int& holdMsInOut);

// Opens the Sticker Picker popup; returns index of chosen sticker (>= 0) or -1 if cancelled.
// Deletes any stickers the user removes directly from the picker.
int showStickerPicker(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                      QList<Sticker>& stickersInOut, bool& didModifyList);

// Opens the Geometric Shapes Picker popup (squares, rectangles, circles, regular polygons, arrows, XY axes, custom N-gon).
ShapePickerResult showShapePicker(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                  const QColor& previewColor);

// Opens a compact Color & Thickness editor popup for the currently lasso-selected strokes.
SelectionStyleResult showSelectionStylePopup(QWidget* parentWindow, QWidget* anchorBtn,
                                             const QColor& initialColor, qreal initialWidthMm);

// Opens the Custom Paper Size dialog (width & height in mm + quick presets).
bool askCustomPageSize(QWidget* parent, qreal curW, qreal curH, qreal& outW, qreal& outH);

} // namespace ToolDialogs
