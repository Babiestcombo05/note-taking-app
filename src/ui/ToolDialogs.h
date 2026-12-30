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

struct EraserDialogResult {
    bool accepted = false;
    EraserMode mode = EraserMode::Stroke;
    qreal radiusMm = 1.8;
};

// Computes a clean popup position adjacent to a button along any screen edge.
QPoint anchorNearButton(QWidget* btn, const QSize& dlgSize, BarEdge edge, QWidget* parentWindow);

// Opens the Pen Settings popup (live preview, color swatches, custom picker, size slider).
PenDialogResult showPenSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                QColor& colorInOut, qreal& widthMmInOut);

// Opens the Eraser Settings popup (Whole Stroke, Partial, Lasso Erase + radius slider).
EraserDialogResult showEraserSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                      EraserMode currentMode, qreal currentRadiusMm);

// Opens the Custom Paper Size dialog (width & height in mm + quick presets).
bool askCustomPageSize(QWidget* parent, qreal curW, qreal curH, qreal& outW, qreal& outH);

} // namespace ToolDialogs
