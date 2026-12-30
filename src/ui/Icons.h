#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

namespace Icons {

// Formats pen width for compact badge text (e.g. 0.5, 0.7, 1.3, 2, 3).
QString formatChipSize(qreal widthMm);

// Human-readable name for a captured stylus button code.
QString bindCodeLabel(int code);

// Solid colored round badge with white pen nib drawing + rounded size number.
QIcon makePenBadgeIcon(const QColor& color, qreal widthMm, bool selected);

// Solid colored round badge with chisel marker nib drawing + rounded size number.
QIcon makeMarkerBadgeIcon(const QColor& color, qreal widthMm, bool selected);

// Circular swatch dot for the Pen Settings color picker.
QIcon makeColorDotIcon(const QColor& color, bool selected);

// 8-tooth vector gear icon for the top-right Settings button.
QIcon makeGearIcon();

// 4-corner vector expand/shrink icon for the top-right Full-Screen button.
QIcon makeFullscreenIcon(bool isFullScreen);

// Detailed 3D-shaded upright toolbar icons (Option 1 — Apple Notes / GoodNotes style).
// Pen & Marker icons dynamically tint their tip & accent band to match their active color.
QIcon makePenToolIcon(const QColor& inkColor);
QIcon makeMarkerToolIcon(const QColor& markerColor);
QIcon makeEraserToolIcon();
QIcon makeLassoToolIcon();

} // namespace Icons
