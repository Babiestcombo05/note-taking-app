#pragma once

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QSize>
#include <QtGlobal>

namespace PdfRenderUtil {

// Renders a PDF page onto an opaque white surface across ALL Qt 6 versions:
// - Qt 6.10+ supports the direct 5-arg fillColor overload (zero extra copy).
// - Qt 6.4–6.9 (e.g. Ubuntu 24.04) renders with the 3-arg overload and composites
//   onto solid white so zoomed vector tiles never bleed over blurry overview bitmaps.
inline QImage renderPageWhite(QPdfDocument& doc, int page, const QSize& imageSize,
                              const QPdfDocumentRenderOptions& opts) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    return doc.render(page, imageSize, opts, QImage::Format_ARGB32_Premultiplied, Qt::white);
#else
    QImage raw = doc.render(page, imageSize, opts);
    if (raw.isNull()) {
        return raw;
    }
    QImage opaque(raw.size(), QImage::Format_ARGB32_Premultiplied);
    opaque.fill(Qt::white);
    QPainter p(&opaque);
    p.drawImage(0, 0, raw);
    return opaque;
#endif
}

} // namespace PdfRenderUtil
