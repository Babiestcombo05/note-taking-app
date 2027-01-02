#pragma once

#include <QColor>
#include <QIcon>
#include <QRectF>
#include <QString>
#include <QStringList>

class QPainter;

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

// Vector trash bin icon for drag-to-delete saved Pen / Marker badges.
QIcon makeTrashIcon(bool activeDrop);

// Crisp curved Undo / Redo arrow icon for the top-left corner buttons.
QIcon makeUndoRedoIcon(bool isRedo);

// Crisp '+' icon for the top-right Insert (Image / PDF) button.
QIcon makePlusIcon();

// Crisp left arrow icon for the top-left Back to Library button.
QIcon makeBackIcon();

// Detailed 3D-shaded upright toolbar icons (Option 1 — Apple Notes / GoodNotes style).
// Pen & Marker icons dynamically tint their tip & accent band to match their active color.
QIcon makePenToolIcon(const QColor& inkColor);
QIcon makeMarkerToolIcon(const QColor& markerColor);
QIcon makeEraserToolIcon();
QIcon makeLassoToolIcon();
QIcon makeLaserToolIcon(const QColor& laserColor);
QIcon makeStickerToolIcon();
QIcon makeShapesToolIcon(const QColor& accentColor);
QIcon makeMicToolIcon(bool isRecording);
QIcon makeTabsToolIcon(bool active);

// Folder symbol catalog & crisp vector renderer (used on folder cards, sidebar badges & picker).
QStringList folderSymbolIds();
void drawFolderSymbol(QPainter& p, const QString& symbolId, const QRectF& rect, const QColor& color);
QIcon makeFolderSidebarIcon(const QString& symbolId, const QColor& color);
QIcon makeFolderSymbolPickerIcon(const QString& symbolId, const QColor& color, bool selected);

// Left Advanced Tools Sidebar icons (Calculator, AI Sparkle, Study Timer, Sidebar Toggle).
QIcon makeCalculatorIcon(bool active);
QIcon makeAiSparkleIcon(bool active);
QIcon makeTimerIcon(bool active);
QIcon makeSidebarToggleIcon(bool open);

} // namespace Icons
