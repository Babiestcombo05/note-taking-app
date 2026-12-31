#pragma once

#include "core/Types.h"

#include <QString>

namespace NoteExporter {

enum class ExportFormat {
    Pdf,
    Png,
    Jpeg,
    WebP,
    Svg
};

struct ExportOptions {
    ExportFormat format = ExportFormat::Pdf;
    int dpi = 240;             // 150 (Standard), 240 (High), 300 (Print)
    bool includePaper = true;  // Include paper background color & grid/lined/dotted pattern
    bool pdfPaginate = true;   // Split tall/infinite notes cleanly across pages in PDF
};

// Exports a NoteDocument to PDF, PNG, JPEG, WebP, or SVG.
bool exportNote(const NoteDocument& doc, const QString& outputPath,
                const ExportOptions& opts, QString* outError = nullptr);

} // namespace NoteExporter
