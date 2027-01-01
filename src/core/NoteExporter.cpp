#include "core/NoteExporter.h"
#include "canvas/CanvasRenderer.h"
#include "core/PdfRenderUtil.h"
#include "core/StrokeMath.h"

#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPdfWriter>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>
#include <cmath>

namespace {

constexpr qreal kRadToDeg = 180.0 / 3.14159265358979323846;

QRectF computeExportRegionMm(const NoteDocument& doc) {
    if (doc.paperMode == PaperMode::A4 || doc.paperMode == PaperMode::Custom) {
        const int pages = std::max(1, doc.pageCount);
        const qreal totalH = pages * doc.pageHeightMm + (pages - 1) * kPageGapMm;
        return QRectF(0.0, 0.0, doc.pageWidthMm, totalH);
    }

    QRectF bounds;
    bool hasAny = false;
    for (const Stroke& s : doc.strokes) {
        if (s.points.empty()) continue;
        const QRectF b = StrokeMath::paddedBoundsMm(s);
        bounds = hasAny ? bounds.united(b) : b;
        hasAny = true;
    }
    for (const CanvasImage& ci : doc.images) {
        const qreal d = std::hypot(ci.halfW, ci.halfH);
        const QRectF b(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
        bounds = hasAny ? bounds.united(b) : b;
        hasAny = true;
    }

    if (!hasAny || bounds.isEmpty()) {
        return QRectF(0.0, 0.0, doc.pageWidthMm, doc.pageHeightMm);
    }

    // Add tidy 12 mm breathing margin around content (and keep at least sensible minimum size).
    QRectF padded = bounds.adjusted(-12.0, -12.0, 12.0, 12.0);
    if (padded.width() < 80.0) {
        const qreal cx = padded.center().x();
        padded.setLeft(cx - 40.0);
        padded.setRight(cx + 40.0);
    }
    if (padded.height() < 80.0) {
        const qreal cy = padded.center().y();
        padded.setTop(cy - 40.0);
        padded.setBottom(cy + 40.0);
    }
    return padded;
}

QImage renderSharpImageForExport(const CanvasImage& ci, qreal ppm) {
    if (ci.pdfDoc && ci.pdfPage >= 0 && ci.pdfPage < ci.pdfDoc->pageCount()) {
        qreal targetW = ci.halfW * 2.0 * ppm;
        qreal targetH = ci.halfH * 2.0 * ppm;
        const qreal maxDim = std::max(targetW, targetH);
        if (maxDim > 3400.0) {
            const qreal s = 3400.0 / maxDim;
            targetW *= s;
            targetH *= s;
        }
        const QSize px(std::max(1, qRound(targetW)), std::max(1, qRound(targetH)));
        QPdfDocumentRenderOptions opts;
        opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
        QImage img = PdfRenderUtil::renderPageWhite(*ci.pdfDoc, ci.pdfPage, px, opts);
        if (!img.isNull()) {
            return img;
        }
    }
    return ci.image;
}

void paintSlice(QPainter& p, const NoteDocument& doc, const QRectF& sliceMm,
                qreal ppm, bool includePaper, bool transparentBg, int finitePageIndex = -1) {
    const QPointF origin = -sliceMm.topLeft() * ppm;
    const QRectF targetPx(0.0, 0.0, sliceMm.width() * ppm, sliceMm.height() * ppm);

    auto resolvedBg = [&](int idx) -> QColor {
        if (idx >= 0 && static_cast<size_t>(idx) < doc.pageStyles.size() &&
            doc.pageStyles[static_cast<size_t>(idx)].hasBgColor) {
            return doc.pageStyles[static_cast<size_t>(idx)].bgColor;
        }
        return doc.paperBgColor;
    };
    auto resolvedPat = [&](int idx) -> PaperPattern {
        if (idx >= 0 && static_cast<size_t>(idx) < doc.pageStyles.size() &&
            doc.pageStyles[static_cast<size_t>(idx)].hasPattern) {
            return doc.pageStyles[static_cast<size_t>(idx)].pattern;
        }
        return doc.paperPattern;
    };
    auto resolvedPatCol = [&](int idx) -> QColor {
        if (idx >= 0 && static_cast<size_t>(idx) < doc.pageStyles.size() &&
            doc.pageStyles[static_cast<size_t>(idx)].hasPatternColor) {
            return doc.pageStyles[static_cast<size_t>(idx)].patternColor;
        }
        return doc.patternColor;
    };

    if (includePaper) {
        const bool isFinite = (doc.paperMode == PaperMode::A4 || doc.paperMode == PaperMode::Custom);
        if (isFinite && finitePageIndex >= 0) {
            p.fillRect(targetPx, resolvedBg(finitePageIndex));
            const QRectF localRegion(0.0, 0.0, sliceMm.width(), sliceMm.height());
            CanvasRenderer::drawPattern(p, doc.paperMode, resolvedPat(finitePageIndex), QPointF(0.0, 0.0), ppm,
                                        localRegion, doc.pageWidthMm, doc.pageHeightMm,
                                        true, resolvedPatCol(finitePageIndex));
        } else if (isFinite) {
            // Multi-page raster export: render each individual page sheet with its own style!
            p.fillRect(targetPx, QColor("#E8EAED"));
            const int numPages = std::max(1, doc.pageCount);
            const qreal strideMm = doc.pageHeightMm + kPageGapMm;
            for (int i = 0; i < numPages; ++i) {
                const QPointF pageOrig(origin.x(), origin.y() + i * strideMm * ppm);
                const QRectF pagePx(pageOrig.x(), pageOrig.y(), doc.pageWidthMm * ppm, doc.pageHeightMm * ppm);
                p.save();
                p.setClipRect(pagePx);
                p.fillRect(pagePx, resolvedBg(i));
                CanvasRenderer::drawPattern(p, doc.paperMode, resolvedPat(i), pageOrig, ppm,
                                            QRectF(0.0, 0.0, doc.pageWidthMm, doc.pageHeightMm),
                                            doc.pageWidthMm, doc.pageHeightMm, true, resolvedPatCol(i));
                p.restore();
            }
        } else {
            p.fillRect(targetPx, doc.paperBgColor);
            CanvasRenderer::drawPattern(p, doc.paperMode, doc.paperPattern, origin, ppm,
                                        sliceMm, doc.pageWidthMm, doc.pageHeightMm,
                                        false, doc.patternColor);
        }
    } else if (!transparentBg) {
        p.fillRect(targetPx, Qt::white);
    }

    // 1) Bottom layer: Images & high-DPI PDF pages
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (const CanvasImage& ci : doc.images) {
        const qreal d = std::hypot(ci.halfW, ci.halfH);
        const QRectF aabb(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
        if (!sliceMm.intersects(aabb)) continue;

        const QImage sharp = renderSharpImageForExport(ci, ppm);
        if (sharp.isNull()) continue;

        p.save();
        p.translate(origin + ci.centerMm * ppm);
        p.rotate(ci.angleRad * kRadToDeg);
        const QRectF dst(-ci.halfW * ppm, -ci.halfH * ppm, ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm);
        p.drawImage(dst, sharp);
        p.restore();
    }

    // 2) Middle layer: Highlighters / Markers
    p.setRenderHint(QPainter::Antialiasing, true);
    for (const Stroke& s : doc.strokes) {
        if (s.penType == PenType::Highlighter && sliceMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }

    // 3) Top layer: Pen ink
    for (const Stroke& s : doc.strokes) {
        if (s.penType != PenType::Highlighter && sliceMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
}

bool exportPdf(const NoteDocument& doc, const QString& outputPath,
               const NoteExporter::ExportOptions& opts, QString* outError) {
    const bool isFinite = (doc.paperMode == PaperMode::A4 || doc.paperMode == PaperMode::Custom);
    const QRectF regionMm = computeExportRegionMm(doc);

    if (isFinite) {
        const int numPages = std::max(1, doc.pageCount);
        const qreal strideMm = doc.pageHeightMm + kPageGapMm;

        QPdfWriter writer(outputPath);
        writer.setCreator("NoteApp");
        writer.setTitle(doc.title.isEmpty() ? "Note" : doc.title);
        writer.setResolution(opts.dpi);
        writer.setPageMargins(QMarginsF(0.0, 0.0, 0.0, 0.0), QPageLayout::Millimeter);
        writer.setPageSize(QPageSize(QSizeF(doc.pageWidthMm, doc.pageHeightMm), QPageSize::Millimeter));

        QPainter painter;
        if (!painter.begin(&writer)) {
            if (outError) *outError = "Could not open output PDF file for writing.";
            return false;
        }
        const qreal ppm = static_cast<qreal>(opts.dpi) / 25.4;
        for (int i = 0; i < numPages; ++i) {
            if (i > 0) writer.newPage();
            const QRectF slice(0.0, i * strideMm, doc.pageWidthMm, doc.pageHeightMm);
            painter.save();
            painter.setClipRect(QRectF(0.0, 0.0, doc.pageWidthMm * ppm, doc.pageHeightMm * ppm));
            paintSlice(painter, doc, slice, ppm, opts.includePaper, false, i);
            painter.restore();
        }
        painter.end();
        return true;
    }

    const qreal sliceH = std::max(doc.pageHeightMm, regionMm.width() * (297.0 / 210.0));
    const bool paginate = opts.pdfPaginate && (regionMm.height() > sliceH * 1.25);

    const qreal pageW = regionMm.width();
    const qreal pageH = paginate ? sliceH : regionMm.height();

    QPdfWriter writer(outputPath);
    writer.setCreator("NoteApp");
    writer.setTitle(doc.title.isEmpty() ? "Note" : doc.title);
    writer.setResolution(opts.dpi);
    writer.setPageMargins(QMarginsF(0.0, 0.0, 0.0, 0.0), QPageLayout::Millimeter);
    writer.setPageSize(QPageSize(QSizeF(pageW, pageH), QPageSize::Millimeter));

    QPainter painter;
    if (!painter.begin(&writer)) {
        if (outError) *outError = "Could not open output PDF file for writing.";
        return false;
    }

    const qreal ppm = static_cast<qreal>(opts.dpi) / 25.4;

    if (!paginate) {
        paintSlice(painter, doc, regionMm, ppm, opts.includePaper, false);
    } else {
        const int numPages = std::max(1, static_cast<int>(std::ceil(regionMm.height() / pageH)));
        for (int i = 0; i < numPages; ++i) {
            if (i > 0) {
                writer.newPage();
            }
            const QRectF slice(regionMm.left(), regionMm.top() + i * pageH, pageW, pageH);
            painter.save();
            painter.setClipRect(QRectF(0.0, 0.0, pageW * ppm, pageH * ppm));
            paintSlice(painter, doc, slice, ppm, opts.includePaper, false);
            painter.restore();
        }
    }

    painter.end();
    return true;
}

bool exportRaster(const NoteDocument& doc, const QString& outputPath,
                  const NoteExporter::ExportOptions& opts, QString* outError) {
    const QRectF regionMm = computeExportRegionMm(doc);
    qreal ppm = static_cast<qreal>(opts.dpi) / 25.4;

    // Protect RAM on huge infinite notes by capping max pixel dimension at 6400 px.
    constexpr qreal kMaxExportPx = 6400.0;
    const qreal maxPx = std::max(regionMm.width(), regionMm.height()) * ppm;
    if (maxPx > kMaxExportPx) {
        ppm *= (kMaxExportPx / maxPx);
    }

    const int wPx = std::max(1, qRound(regionMm.width() * ppm));
    const int hPx = std::max(1, qRound(regionMm.height() * ppm));

    const bool supportsAlpha = (opts.format == NoteExporter::ExportFormat::Png ||
                                opts.format == NoteExporter::ExportFormat::WebP);
    const bool transparentBg = supportsAlpha && !opts.includePaper;

    QImage img(wPx, hPx, transparentBg ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    img.fill(transparentBg ? Qt::transparent : Qt::white);

    QPainter painter(&img);
    paintSlice(painter, doc, regionMm, ppm, opts.includePaper, transparentBg);
    painter.end();

    const char* fmt = "PNG";
    int quality = -1;
    if (opts.format == NoteExporter::ExportFormat::Jpeg) {
        fmt = "JPEG";
        quality = 92;
    } else if (opts.format == NoteExporter::ExportFormat::WebP) {
        fmt = "WEBP";
        quality = 90;
    }

    if (!img.save(outputPath, fmt, quality)) {
        if (outError) *outError = QString("Could not save %1 image file.").arg(fmt);
        return false;
    }
    return true;
}

bool exportSvg(const NoteDocument& doc, const QString& outputPath,
               const NoteExporter::ExportOptions& opts, QString* outError) {
    const QRectF regionMm = computeExportRegionMm(doc);
    QSaveFile out(outputPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (outError) *outError = "Could not open output SVG file for writing.";
        return false;
    }

    QTextStream ts(&out);
    ts.setRealNumberNotation(QTextStream::FixedNotation);
    ts.setRealNumberPrecision(2);

    const qreal ox = regionMm.left();
    const qreal oy = regionMm.top();
    const qreal w = regionMm.width();
    const qreal h = regionMm.height();

    ts << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    ts << "<svg xmlns=\"http://www.w3.org/2000/svg\" "
       << "width=\"" << w << "mm\" height=\"" << h << "mm\" "
       << "viewBox=\"0 0 " << w << " " << h << "\">\n";

    // Optional paper background & pattern
    if (opts.includePaper) {
        ts << "  <rect x=\"0\" y=\"0\" width=\"" << w << "\" height=\"" << h
           << "\" fill=\"" << doc.paperBgColor.name() << "\"/>\n";
        const QString patCol = doc.patternColor.name();
        if (doc.paperPattern == PaperPattern::Lined) {
            ts << "  <g stroke=\"" << patCol << "\" stroke-width=\"0.25\">\n";
            for (qreal y = std::ceil(oy / 8.0) * 8.0; y <= oy + h; y += 8.0) {
                ts << "    <line x1=\"0\" y1=\"" << (y - oy) << "\" x2=\"" << w << "\" y2=\"" << (y - oy) << "\"/>\n";
            }
            ts << "  </g>\n";
        } else if (doc.paperPattern == PaperPattern::Grid) {
            ts << "  <g stroke=\"" << patCol << "\" stroke-width=\"0.22\">\n";
            for (qreal x = std::ceil(ox / 5.0) * 5.0; x <= ox + w; x += 5.0) {
                ts << "    <line x1=\"" << (x - ox) << "\" y1=\"0\" x2=\"" << (x - ox) << "\" y2=\"" << h << "\"/>\n";
            }
            for (qreal y = std::ceil(oy / 5.0) * 5.0; y <= oy + h; y += 5.0) {
                ts << "    <line x1=\"0\" y1=\"" << (y - oy) << "\" x2=\"" << w << "\" y2=\"" << (y - oy) << "\"/>\n";
            }
            ts << "  </g>\n";
        } else if (doc.paperPattern == PaperPattern::Dotted) {
            ts << "  <g fill=\"" << patCol << "\">\n";
            for (qreal y = std::ceil(oy / 5.0) * 5.0; y <= oy + h; y += 5.0) {
                for (qreal x = std::ceil(ox / 5.0) * 5.0; x <= ox + w; x += 5.0) {
                    ts << "    <circle cx=\"" << (x - ox) << "\" cy=\"" << (y - oy) << "\" r=\"0.35\"/>\n";
                }
            }
            ts << "  </g>\n";
        }
    }

    // Embedded images / PDF pages
    const qreal imgPpm = static_cast<qreal>(opts.dpi) / 25.4;
    for (const CanvasImage& ci : doc.images) {
        const QImage sharp = renderSharpImageForExport(ci, imgPpm);
        if (sharp.isNull()) continue;
        QByteArray pngBytes;
        QBuffer buf(&pngBytes);
        buf.open(QIODevice::WriteOnly);
        sharp.save(&buf, "PNG");
        const qreal cx = ci.centerMm.x() - ox;
        const qreal cy = ci.centerMm.y() - oy;
        const qreal deg = ci.angleRad * kRadToDeg;
        ts << "  <image x=\"" << -ci.halfW << "\" y=\"" << -ci.halfH
           << "\" width=\"" << (ci.halfW * 2.0) << "\" height=\"" << (ci.halfH * 2.0)
           << "\" transform=\"translate(" << cx << "," << cy << ") rotate(" << deg << ")\""
           << " href=\"data:image/png;base64," << QString::fromLatin1(pngBytes.toBase64()) << "\"/>\n";
    }

    auto writeStroke = [&](const Stroke& s) {
        if (s.points.empty()) return;
        const qreal opacity = (s.penType == PenType::Highlighter) ? 0.38 : 1.0;
        const QString cap = (s.penType == PenType::Highlighter && s.markerShape == MarkerShape::Square)
                                ? "square" : "round";
        QString dashAttr;
        if (s.penType != PenType::Highlighter && s.lineStyle == LineStyle::Dashed) {
            dashAttr = QString(" stroke-dasharray=\"%1 %2\"").arg(s.baseWidth * 3.2, 0, 'f', 2).arg(s.baseWidth * 2.4, 0, 'f', 2);
        } else if (s.penType != PenType::Highlighter && s.lineStyle == LineStyle::Dotted) {
            dashAttr = QString(" stroke-dasharray=\"0.01 %1\"").arg(s.baseWidth * 2.4, 0, 'f', 2);
        }

        if (s.points.size() == 1) {
            const QPointF pt = s.points[0].pos;
            ts << "  <circle cx=\"" << (pt.x() - ox) << "\" cy=\"" << (pt.y() - oy)
               << "\" r=\"" << (s.baseWidth * 0.5) << "\" fill=\"" << s.color.name()
               << "\" fill-opacity=\"" << opacity << "\"/>\n";
            return;
        }

        ts << "  <path d=\"M " << (s.points[0].pos.x() - ox) << " " << (s.points[0].pos.y() - oy);
        for (size_t i = 1; i < s.points.size(); ++i) {
            ts << " L " << (s.points[i].pos.x() - ox) << " " << (s.points[i].pos.y() - oy);
        }
        ts << "\" fill=\"none\" stroke=\"" << s.color.name()
           << "\" stroke-width=\"" << s.baseWidth
           << "\" stroke-linecap=\"" << cap << "\" stroke-linejoin=\"round\""
           << " stroke-opacity=\"" << opacity << "\"" << dashAttr << "/>\n";
    };

    for (const Stroke& s : doc.strokes) {
        if (s.penType == PenType::Highlighter) writeStroke(s);
    }
    for (const Stroke& s : doc.strokes) {
        if (s.penType != PenType::Highlighter) writeStroke(s);
    }

    ts << "</svg>\n";
    ts.flush();
    return out.commit();
}

} // namespace

namespace NoteExporter {

bool exportNote(const NoteDocument& doc, const QString& outputPath,
                const ExportOptions& opts, QString* outError) {
    if (outputPath.trimmed().isEmpty()) {
        if (outError) *outError = "No output file path specified.";
        return false;
    }
    switch (opts.format) {
    case ExportFormat::Pdf:
        return exportPdf(doc, outputPath, opts, outError);
    case ExportFormat::Png:
    case ExportFormat::Jpeg:
    case ExportFormat::WebP:
        return exportRaster(doc, outputPath, opts, outError);
    case ExportFormat::Svg:
        return exportSvg(doc, outputPath, opts, outError);
    }
    return false;
}

} // namespace NoteExporter
