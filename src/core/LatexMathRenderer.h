#pragma once

#include <QColor>
#include <QImage>
#include <QString>

// Self-contained native LaTeX math + Markdown renderer using Qt QPainter (zero external deps).
// Renders fractions, square roots, superscripts/subscripts, integrals/sums with limits,
// accents (\hat, \vec, \bar, \dot), scaled delimiters (\left/\right), bra-ket notation,
// matrices/cases, and Greek/physics symbols into HiDPI PNGs embedded directly in rich HTML.
namespace LatexMathRenderer {

// Renders a single LaTeX math formula to a crisp HiDPI transparent QImage.
// Outputs logical width/height (in CSS px) so HTML <img> tags render sharply on HiDPI screens.
QImage renderMathFormula(const QString& latex, qreal baseFontPt,
                         const QColor& inkColor, int maxLogicalWidthPx,
                         int* outLogicalW = nullptr, int* outLogicalH = nullptr);

// Converts Markdown + LaTeX ($...$, $$...$$, \(...\), \[...\]) into rich HTML
// suitable for QTextBrowser or QTextDocument.
QString markdownToRichHtml(const QString& markdown, qreal baseFontPt = 10.5,
                           int maxMathWidthPx = 248,
                           const QColor& inkColor = QColor("#0F172A"));

// Renders a Markdown + LaTeX response onto a clean, crisp white card QImage for pasting onto Canvas.
QImage renderRichNoteCard(const QString& title, const QString& markdown,
                          const QColor& accent, int cardWidthPx = 680);

} // namespace LatexMathRenderer
