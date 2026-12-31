#pragma once

#include "core/Types.h"

#include <QList>
#include <QPixmap>

namespace StickerStore {

// Loads all saved stickers from %APPDATA%/NoteApp/stickers.json (fast, zero Registry bloat).
QList<Sticker> loadAll();

// Persists all stickers atomically to stickers.json.
bool saveAll(const QList<Sticker>& stickers);

// Normalizes a group of strokes around (0, 0) to create a reusable Sticker.
Sticker createFromStrokes(const std::vector<Stroke>& strokes);

// Renders a crisp HiDPI preview thumbnail for the Sticker picker UI.
QPixmap renderThumbnail(const Sticker& sticker, int sizeLogical = 76);

} // namespace StickerStore
