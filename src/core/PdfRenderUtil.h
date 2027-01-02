#pragma once

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QSize>
#include <QtGlobal>

namespace PdfRenderUtil {

// Renders a PDF page onto an opaque white RGB32 surface across ALL Qt 6 versions:
// - Qt 6.10+ supports the direct 5-arg fillColor overload (zero extra copy).
// - Qt 6.4–6.9 (e.g. Ubuntu 24.04) renders with the 3-arg overload and composites
//   onto solid white so zoomed vector tiles never bleed over blurry overview bitmaps.
// Returns Format_RGB32 so QPainter uses the fast opaque blitter (no alpha blending).
inline QImage renderPageWhite(QPdfDocument& doc, int page, const QSize& imageSize,
                              const QPdfDocumentRenderOptions& opts) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    QImage img = doc.render(page, imageSize, opts, QImage::Format_ARGB32_Premultiplied, Qt::white);
    if (!img.isNull() && img.format() == QImage::Format_ARGB32_Premultiplied) {
        // Every pixel is already opaque (alpha == 0xFF) over Qt::white -> O(1) zero-copy tag switch!
        img.reinterpretAsFormat(QImage::Format_RGB32);
    }
    return img;
#else
    QImage raw = doc.render(page, imageSize, opts);
    if (raw.isNull()) {
        return raw;
    }
    QImage opaque(raw.size(), QImage::Format_RGB32);
    opaque.fill(Qt::white);
    QPainter p(&opaque);
    p.drawImage(0, 0, raw);
    return opaque;
#endif
}

// Converts a raster image into Qt's fastest native blitting format (Format_RGB32 when opaque,
// Format_ARGB32_Premultiplied when transparent) and caps oversized images to save RAM & CPU.
inline QImage optimizeRasterImage(const QImage& src, int maxDimPx = 2600) {
    if (src.isNull()) {
        return src;
    }
    QImage img = src;
    const int longSide = std::max(img.width(), img.height());
    if (maxDimPx > 0 && longSide > maxDimPx) {
        img = img.scaled(maxDimPx, maxDimPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (!img.hasAlphaChannel()) {
        if (img.format() != QImage::Format_RGB32) {
            img = img.convertToFormat(QImage::Format_RGB32);
        }
        return img;
    }
    // Check if the alpha channel is actually used (many pasted/OneNote PNGs carry an all-255 alpha!).
    QImage argb = (img.format() == QImage::Format_ARGB32_Premultiplied)
                      ? img
                      : img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    bool hasTransparency = false;
    const int h = argb.height();
    const int w = argb.width();
    // Sample every pixel fast via 32-bit scanline alpha mask check
    for (int y = 0; y < h && !hasTransparency; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(argb.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            if ((row[x] & 0xFF000000u) != 0xFF000000u) {
                hasTransparency = true;
                break;
            }
        }
    }
    if (!hasTransparency) {
        argb.reinterpretAsFormat(QImage::Format_RGB32);
    }
    return argb;
}

} // namespace PdfRenderUtil
