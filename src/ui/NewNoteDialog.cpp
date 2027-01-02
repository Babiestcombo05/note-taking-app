#include "ui/NewNoteDialog.h"
#include "canvas/CanvasRenderer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

struct PaperPresetDef {
    const char* name;
    const char* sub;
    PaperMode mode;
    PaperPattern pattern;
    int themeIdx; // 0 = White, 1 = Cream, 2 = Dark
};

constexpr PaperPresetDef kPaperPresets[] = {
    {"Infinite Grid",   "↓ ← → · White",  PaperMode::HalfInfinite, PaperPattern::Grid,   0},
    {"Infinite Lined",  "↓ ← → · White",  PaperMode::HalfInfinite, PaperPattern::Lined,  0},
    {"Free Canvas",     "All dirs · Dots", PaperMode::Infinite,    PaperPattern::Dotted, 0},
    {"A4 Grid",         "210×297 · White", PaperMode::A4,          PaperPattern::Grid,   0},
    {"A4 Classic",      "210×297 · Cream", PaperMode::A4,          PaperPattern::Lined,  1},
    {"Dark Study",      "↓ ← → · Dark",   PaperMode::HalfInfinite, PaperPattern::Grid,   2},
};

void resolveThemeColors(int themeIdx, QColor& outBg, QColor& outPat) {
    if (themeIdx == 1) {
        outBg = QColor("#FFFBEB");
        outPat = QColor("#E5D5B5");
    } else if (themeIdx == 2) {
        outBg = QColor("#1E293B");
        outPat = QColor("#334155");
    } else {
        outBg = QColor("#FFFFFF");
        outPat = QColor("#D0DCEB");
    }
}

void drawCroppedCover(QPainter& p, const QRectF& target, const QImage& img) {
    if (img.isNull()) return;
    const qreal imgAsp = static_cast<qreal>(img.width()) / std::max(1, img.height());
    const qreal dstAsp = target.width() / std::max(1.0, target.height());
    QRectF src(0, 0, img.width(), img.height());
    if (imgAsp > dstAsp) {
        const qreal newW = img.height() * dstAsp;
        src = QRectF((img.width() - newW) * 0.5, 0.0, newW, img.height());
    } else {
        const qreal newH = img.width() / dstAsp;
        src = QRectF(0.0, (img.height() - newH) * 0.5, img.width(), newH);
    }
    p.drawImage(target, img, src);
}

QImage renderPaperPreviewImage(PaperPattern pat, const QColor& bg, const QColor& patCol,
                               int wPx, int hPx) {
    QImage img(wPx, hPx, QImage::Format_RGB32);
    img.fill(bg);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF viewMm(0.0, 0.0, 90.0, 90.0 * (static_cast<qreal>(hPx) / std::max(1, wPx)));
    const qreal ppm = static_cast<qreal>(wPx) / viewMm.width();
    CanvasRenderer::drawPattern(p, PaperMode::Infinite, pat, QPointF(0.0, 0.0), ppm,
                                viewMm, 210.0, 297.0, false, patCol);
    // Subtle decorative mock lines of handwriting so Live Page preview feels alive
    const bool isDark = (bg.lightness() < 110);
    p.setPen(QPen(isDark ? QColor(226, 232, 240, 120) : QColor(30, 41, 59, 90),
                  std::max(1.5, wPx * 0.012), Qt::SolidLine, Qt::RoundCap));
    const qreal x0 = wPx * 0.16;
    const qreal y0 = hPx * 0.24;
    p.drawLine(QPointF(x0, y0), QPointF(wPx * 0.68, y0));
    p.setPen(QPen(isDark ? QColor(148, 163, 184, 90) : QColor(100, 116, 139, 75),
                  std::max(1.2, wPx * 0.008), Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(x0, y0 + hPx * 0.08), QPointF(wPx * 0.80, y0 + hPx * 0.08));
    p.drawLine(QPointF(x0, y0 + hPx * 0.14), QPointF(wPx * 0.72, y0 + hPx * 0.14));
    p.drawLine(QPointF(x0, y0 + hPx * 0.20), QPointF(wPx * 0.56, y0 + hPx * 0.20));
    return img;
}

// Wraps any cover/paper QImage into a tactile portrait notebook book-card pixmap with spine & shadow.
QPixmap renderBookMockupPixmap(const QImage& coverImg, int logicalW, int logicalH, qreal dpr = 2.0) {
    const int pad = 6;
    QPixmap pm(qRound((logicalW + 2 * pad) * dpr), qRound((logicalH + 2 * pad) * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRectF book(pad, pad - 1, logicalW, logicalH);

    // Soft book drop shadow
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15, 23, 42, 26));
    p.drawRoundedRect(book.translated(0.0, 4.0), 10.0, 10.0);
    p.setBrush(QColor(15, 23, 42, 12));
    p.drawRoundedRect(book.adjusted(-1, 1, 1, 6), 11.0, 11.0);

    QPainterPath clip;
    clip.addRoundedRect(book, 9.0, 9.0);
    p.save();
    p.setClipPath(clip);
    drawCroppedCover(p, book, coverImg);

    // Tactile left book-spine bevel
    const qreal spineW = std::max(8.0, logicalW * 0.085);
    QLinearGradient spineGrad(book.left(), 0, book.left() + spineW, 0);
    spineGrad.setColorAt(0.0, QColor(0, 0, 0, 44));
    spineGrad.setColorAt(0.45, QColor(255, 255, 255, 24));
    spineGrad.setColorAt(0.82, QColor(0, 0, 0, 16));
    spineGrad.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(QRectF(book.left(), book.top(), spineW, book.height()), spineGrad);
    p.restore();

    p.setPen(QPen(QColor(15, 23, 42, 34), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(book.adjusted(0.5, 0.5, -0.5, -0.5), 9.0, 9.0);
    return pm;
}

void drawCoverTitlePlate(QPainter& p, const QRectF& plateRect, const QString& titleText,
                         const QColor& plateFill, const QColor& borderCol,
                         const QColor& textCol, qreal radius, bool drawBorder = true) {
    p.save();
    p.setPen(drawBorder ? QPen(borderCol, std::max(1.0, plateRect.height() * 0.015)) : Qt::NoPen);
    p.setBrush(plateFill);
    p.drawRoundedRect(plateRect, radius, radius);

    const QString label = titleText.trimmed().isEmpty() ? QStringLiteral("Notebook") : titleText.trimmed();
    QFont f("Segoe UI");
    f.setPixelSize(std::max(12, qRound(plateRect.height() * 0.23)));
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(textCol);
    const QRectF textBox = plateRect.adjusted(plateRect.width() * 0.09, plateRect.height() * 0.14,
                                              -plateRect.width() * 0.09, -plateRect.height() * 0.14);
    p.drawText(textBox, Qt::AlignCenter | Qt::TextWordWrap, label);
    p.restore();
}

} // namespace

int NewNoteDialog::readyCoverCount() {
    return 9; // Template IDs 1..9 (0 = Live Page Preview)
}

QString NewNoteDialog::readyCoverName(int templateId) {
    switch (templateId) {
    case 0: return "Live Page";
    case 1: return "Classic Navy";
    case 2: return "Botanical Sage";
    case 3: return "Crimson Classic";
    case 4: return "Blueprint";
    case 5: return "Sunset Studio";
    case 6: return "Ocean Waves";
    case 7: return "Midnight";
    case 8: return "Lavender";
    case 9: return "Warm Kraft";
    default: return "Notebook";
    }
}

QImage NewNoteDialog::renderReadyCover(int templateId, const QString& titleText,
                                       bool showTitle, int wPx, int hPx) {
    QImage img(wPx, hPx, QImage::Format_RGB32);
    img.fill(Qt::white);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const qreal W = wPx;
    const qreal H = hPx;
    const qreal spineW = W * 0.105;

    switch (templateId) {
    case 1: { // Classic Navy + gold foil trim
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#1E3A5F"));
        bg.setColorAt(1.0, QColor("#0F2440"));
        p.fillRect(0, 0, wPx, hPx, bg);

        p.fillRect(QRectF(0, 0, spineW, H), QColor("#0B1A30"));
        p.fillRect(QRectF(spineW, 0, W * 0.012, H), QColor("#D4AF37"));

        // Elegant inset hairline border
        p.setPen(QPen(QColor(212, 175, 55, 110), std::max(1.0, W * 0.004)));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(spineW + W * 0.07, H * 0.055, W - spineW - W * 0.14, H * 0.89),
                          W * 0.02, W * 0.02);

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(spineW + W * 0.13, H * 0.25, W - spineW - W * 0.26, H * 0.24),
                                titleText, QColor("#FAF8F3"), QColor("#D4AF37"),
                                QColor("#0F2440"), W * 0.025, true);
        }
        // Subtle bottom gold divider bar
        p.fillRect(QRectF(spineW + (W - spineW) * 0.32, H * 0.82, (W - spineW) * 0.36, std::max(2.0, H * 0.005)),
                   QColor(212, 175, 55, 165));
        break;
    }
    case 2: { // Botanical Sage
        QLinearGradient bg(0, 0, 0, H);
        bg.setColorAt(0.0, QColor("#5B7B6A"));
        bg.setColorAt(1.0, QColor("#3C5849"));
        p.fillRect(0, 0, wPx, hPx, bg);
        p.fillRect(QRectF(0, 0, spineW, H), QColor("#2D4337"));

        // Soft minimalist botanical arcs
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 252, 242, 28));
        p.drawEllipse(QPointF(W * 0.85, H * 0.16), W * 0.38, W * 0.38);
        p.drawEllipse(QPointF(W * 0.26, H * 0.86), W * 0.44, W * 0.44);
        p.setPen(QPen(QColor(255, 252, 242, 70), std::max(1.5, W * 0.005)));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(W * 0.42, H * 0.54, W * 0.72, H * 0.52), 70 * 16, 150 * 16);
        p.drawArc(QRectF(W * 0.50, H * 0.62, W * 0.58, H * 0.42), 80 * 16, 140 * 16);

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(spineW + W * 0.12, H * 0.26, W - spineW - W * 0.24, H * 0.25),
                                titleText, QColor("#FAF7F0"), QColor("#D6CFC2"),
                                QColor("#2B4035"), W * 0.035, true);
        }
        break;
    }
    case 3: { // Academic Crimson
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#882334"));
        bg.setColorAt(1.0, QColor("#59111E"));
        p.fillRect(0, 0, wPx, hPx, bg);
        p.fillRect(QRectF(0, 0, spineW, H), QColor("#3F0B14"));

        // Classic double stitched gold frame
        const QRectF outerF(spineW + W * 0.06, H * 0.05, W - spineW - W * 0.12, H * 0.90);
        p.setPen(QPen(QColor(235, 198, 108, 165), std::max(1.5, W * 0.005)));
        p.setBrush(Qt::NoBrush);
        p.drawRect(outerF);
        p.setPen(QPen(QColor(235, 198, 108, 95), std::max(1.0, W * 0.003), Qt::DashLine));
        p.drawRect(outerF.adjusted(W * 0.02, W * 0.02, -W * 0.02, -W * 0.02));

        // Horizontal cream/gold band
        const QRectF band(spineW, H * 0.28, W - spineW, H * 0.24);
        p.fillRect(band, QColor("#FDF8EE"));
        p.fillRect(QRectF(spineW, band.top(), W - spineW, std::max(2.0, H * 0.006)), QColor("#D4AF37"));
        p.fillRect(QRectF(spineW, band.bottom() - std::max(2.0, H * 0.006), W - spineW, std::max(2.0, H * 0.006)), QColor("#D4AF37"));
        if (showTitle) {
            drawCoverTitlePlate(p, band.adjusted(W * 0.08, H * 0.02, -W * 0.08, -H * 0.02),
                                titleText, Qt::transparent, Qt::transparent,
                                QColor("#59111E"), 0.0, false);
        }
        break;
    }
    case 4: { // Engineering Blueprint
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#1D4ED8"));
        bg.setColorAt(1.0, QColor("#1E3A8A"));
        p.fillRect(0, 0, wPx, hPx, bg);

        // Minor + major blueprint grid
        const qreal step = W / 16.0;
        p.setPen(QPen(QColor(255, 255, 255, 32), 1.0));
        for (qreal x = step; x < W; x += step) p.drawLine(QPointF(x, 0), QPointF(x, H));
        for (qreal y = step; y < H; y += step) p.drawLine(QPointF(0, y), QPointF(W, y));
        p.setPen(QPen(QColor(255, 255, 255, 68), 1.2));
        for (qreal x = step * 4; x < W; x += step * 4) p.drawLine(QPointF(x, 0), QPointF(x, H));
        for (qreal y = step * 4; y < H; y += step * 4) p.drawLine(QPointF(0, y), QPointF(W, y));

        // Technical white border + compass circle
        p.setPen(QPen(QColor(255, 255, 255, 210), std::max(1.5, W * 0.005)));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(W * 0.08, H * 0.06, W * 0.84, H * 0.88));
        p.setPen(QPen(QColor(255, 255, 255, 80), std::max(1.2, W * 0.004)));
        p.drawEllipse(QPointF(W * 0.52, H * 0.72), W * 0.16, W * 0.16);
        p.drawLine(QPointF(W * 0.30, H * 0.72), QPointF(W * 0.74, H * 0.72));
        p.drawLine(QPointF(W * 0.52, H * 0.58), QPointF(W * 0.52, H * 0.86));

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(W * 0.15, H * 0.24, W * 0.70, H * 0.23),
                                titleText, QColor("#FFFFFF"), QColor("#93C5FD"),
                                QColor("#1E3A8A"), W * 0.015, true);
        }
        break;
    }
    case 5: { // Sunset Studio
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#FB923C"));
        bg.setColorAt(0.52, QColor("#EC4899"));
        bg.setColorAt(1.0, QColor("#7C3AED"));
        p.fillRect(0, 0, wPx, hPx, bg);

        // Soft glowing modern circles
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 36));
        p.drawEllipse(QPointF(W * 0.82, H * 0.18), W * 0.34, W * 0.34);
        p.setBrush(QColor(254, 240, 138, 42));
        p.drawEllipse(QPointF(W * 0.18, H * 0.78), W * 0.42, W * 0.42);

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(W * 0.14, H * 0.34, W * 0.72, H * 0.24),
                                titleText, QColor(255, 255, 255, 232), QColor(255, 255, 255, 255),
                                QColor("#1E1B4B"), W * 0.045, true);
        }
        break;
    }
    case 6: { // Ocean Waves
        QLinearGradient bg(0, 0, 0, H);
        bg.setColorAt(0.0, QColor("#0F766E"));
        bg.setColorAt(1.0, QColor("#0C4A6E"));
        p.fillRect(0, 0, wPx, hPx, bg);

        // Layered smooth geometric ocean waves
        auto drawWave = [&](qreal yBase, qreal amp, const QColor& c) {
            QPainterPath wp;
            wp.moveTo(0, H);
            wp.lineTo(0, yBase);
            wp.cubicTo(W * 0.30, yBase - amp, W * 0.65, yBase + amp, W, yBase - amp * 0.4);
            wp.lineTo(W, H);
            wp.closeSubpath();
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawPath(wp);
        };
        drawWave(H * 0.58, H * 0.08, QColor("#0284C7"));
        drawWave(H * 0.70, H * 0.07, QColor("#38BDF8"));
        drawWave(H * 0.82, H * 0.06, QColor("#BAE6FD"));

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(W * 0.15, H * 0.20, W * 0.70, H * 0.24),
                                titleText, QColor(255, 255, 255, 238), QColor("#E0F2FE"),
                                QColor("#0C4A6E"), W * 0.038, true);
        }
        break;
    }
    case 7: { // Midnight Minimal
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#18181B"));
        bg.setColorAt(1.0, QColor("#0F172A"));
        p.fillRect(0, 0, wPx, hPx, bg);

        // Subtle micro-dot grid
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(148, 163, 184, 42));
        const qreal step = W / 13.0;
        const qreal r = std::max(1.0, W * 0.004);
        for (qreal y = step; y < H; y += step) {
            for (qreal x = step; x < W; x += step) {
                p.drawEllipse(QPointF(x, y), r, r);
            }
        }

        // Sleek electric-blue vertical accent ribbon
        p.fillRect(QRectF(W * 0.14, 0, W * 0.028, H), QColor("#3B82F6"));

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(W * 0.23, H * 0.28, W * 0.65, H * 0.25),
                                titleText, QColor(30, 41, 59, 230), QColor("#3B82F6"),
                                QColor("#F8FAFC"), W * 0.03, true);
        }
        break;
    }
    case 8: { // Lavender Studio
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#C4B5FD"));
        bg.setColorAt(0.55, QColor("#A78BFA"));
        bg.setColorAt(1.0, QColor("#7C3AED"));
        p.fillRect(0, 0, wPx, hPx, bg);

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 45));
        p.drawRoundedRect(QRectF(W * 0.10, H * 0.07, W * 0.80, H * 0.86), W * 0.06, W * 0.06);
        p.setBrush(QColor(255, 255, 255, 55));
        p.drawEllipse(QPointF(W * 0.78, H * 0.80), W * 0.22, W * 0.22);

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(W * 0.16, H * 0.28, W * 0.68, H * 0.25),
                                titleText, QColor("#FFFFFF"), QColor("#DDD6FE"),
                                QColor("#4C1D95"), W * 0.04, true);
        }
        break;
    }
    case 9: // Warm Kraft
    default: {
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, QColor("#D6BA96"));
        bg.setColorAt(1.0, QColor("#B9966E"));
        p.fillRect(0, 0, wPx, hPx, bg);

        // Dark espresso cloth bookbinding spine
        p.fillRect(QRectF(0, 0, spineW * 1.45, H), QColor("#3E2723"));
        p.fillRect(QRectF(spineW * 1.45, 0, W * 0.008, H), QColor("#241512"));

        // Subtle organic paper speckles
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 60; ++i) {
            const qreal sx = spineW * 1.6 + std::fmod(i * 73.13, W - spineW * 1.7);
            const qreal sy = std::fmod(i * 119.37, H);
            p.setBrush((i % 2 == 0) ? QColor(80, 50, 25, 22) : QColor(255, 248, 235, 32));
            p.drawEllipse(QPointF(sx, sy), std::max(1.0, W * 0.004), std::max(1.0, W * 0.004));
        }

        if (showTitle) {
            drawCoverTitlePlate(p, QRectF(spineW * 1.75, H * 0.24, W - spineW * 2.15, H * 0.25),
                                titleText, QColor("#FFFDF9"), QColor("#8D6E63"),
                                QColor("#3E2723"), W * 0.02, true);
        }
        break;
    }
    }

    return img;
}

NewNoteDialog::NewNoteDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle("Create New Note");
    setMinimumSize(730, 520);
    resize(760, 540);
    setStyleSheet(
        "QDialog { background-color: #F8FAFC; color: #0F172A; }"
        "QLabel { color: #334155; background: transparent; }"
        "QLineEdit {"
        "  background: #FFFFFF; color: #0F172A; border: 1.5px solid #CBD5E1;"
        "  border-radius: 9px; padding: 8px 12px; font-size: 14px; font-weight: 600;"
        "}"
        "QLineEdit:focus { border-color: #2563EB; }");

    auto* rootLay = new QVBoxLayout(this);
    rootLay->setContentsMargins(20, 18, 20, 18);
    rootLay->setSpacing(14);

    // ─── Top Title Input Row ──────────────────────────────────────────────────
    auto* titleRow = new QHBoxLayout();
    titleRow->setSpacing(10);
    auto* titleCaption = new QLabel("Note Title", this);
    titleCaption->setStyleSheet("font-size: 13px; font-weight: 700; color: #1E293B;");
    m_titleEdit = new QLineEdit(this);
    m_titleEdit->setPlaceholderText("Enter a title for your notebook…");
    m_titleEdit->setText(QString("Note %1").arg(QDate::currentDate().toString("yyyy-MM-dd")));
    m_titleEdit->selectAll();
    titleRow->addWidget(titleCaption);
    titleRow->addWidget(m_titleEdit, 1);
    rootLay->addLayout(titleRow);

    // ─── Main Split: Left Live Preview | Right Cover & Paper Studio ───────────
    auto* bodyRow = new QHBoxLayout();
    bodyRow->setSpacing(18);

    // Left Live Notebook Preview Panel
    auto* previewCard = new QFrame(this);
    previewCard->setFixedWidth(214);
    previewCard->setStyleSheet(
        "QFrame { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 14px; }");
    auto* prevLay = new QVBoxLayout(previewCard);
    prevLay->setContentsMargins(14, 16, 14, 16);
    prevLay->setSpacing(8);
    prevLay->setAlignment(Qt::AlignHCenter);

    auto* prevHdr = new QLabel("LIVE PREVIEW", previewCard);
    prevHdr->setStyleSheet("color: #94A3B8; font-size: 10px; font-weight: 800; letter-spacing: 0.8px;");
    prevHdr->setAlignment(Qt::AlignCenter);
    prevLay->addWidget(prevHdr);

    prevLay->addStretch(1);
    m_previewImageLbl = new QLabel(previewCard);
    m_previewImageLbl->setAlignment(Qt::AlignCenter);
    m_previewImageLbl->setFixedSize(172, 224);
    prevLay->addWidget(m_previewImageLbl, 0, Qt::AlignCenter);

    m_previewTitleLbl = new QLabel(previewCard);
    m_previewTitleLbl->setAlignment(Qt::AlignCenter);
    m_previewTitleLbl->setWordWrap(true);
    m_previewTitleLbl->setStyleSheet("color: #0F172A; font-size: 13px; font-weight: 700; margin-top: 4px;");
    prevLay->addWidget(m_previewTitleLbl);

    m_previewMetaLbl = new QLabel(previewCard);
    m_previewMetaLbl->setAlignment(Qt::AlignCenter);
    m_previewMetaLbl->setWordWrap(true);
    m_previewMetaLbl->setStyleSheet(
        "color: #475569; font-size: 11px; background: #F1F5F9; border-radius: 8px; padding: 5px 8px;");
    prevLay->addWidget(m_previewMetaLbl);
    prevLay->addStretch(1);
    bodyRow->addWidget(previewCard);

    // Right Tabbed Configuration Panel
    auto* rightCol = new QVBoxLayout();
    rightCol->setSpacing(12);

    // Segmented Tab Bar ("Cover" | "Paper Layout")
    auto* segHost = new QFrame(this);
    segHost->setStyleSheet(
        "QFrame { background: #E2E8F0; border-radius: 10px; padding: 3px; }");
    auto* segLay = new QHBoxLayout(segHost);
    segLay->setContentsMargins(3, 3, 3, 3);
    segLay->setSpacing(4);

    const QString segBtnStyle =
        "QPushButton { background: transparent; color: #475569; border: none; "
        "  border-radius: 8px; padding: 7px 14px; font-size: 13px; font-weight: 700; }"
        "QPushButton:hover { color: #0F172A; }"
        "QPushButton:checked { background: #FFFFFF; color: #1D4ED8; }";

    m_coverTabBtn = new QPushButton("Cover Design", segHost);
    m_coverTabBtn->setCheckable(true);
    m_coverTabBtn->setChecked(true);
    m_coverTabBtn->setCursor(Qt::PointingHandCursor);
    m_coverTabBtn->setFocusPolicy(Qt::NoFocus);
    m_coverTabBtn->setStyleSheet(segBtnStyle);

    m_paperTabBtn = new QPushButton("Paper Layout", segHost);
    m_paperTabBtn->setCheckable(true);
    m_paperTabBtn->setCursor(Qt::PointingHandCursor);
    m_paperTabBtn->setFocusPolicy(Qt::NoFocus);
    m_paperTabBtn->setStyleSheet(segBtnStyle);

    segLay->addWidget(m_coverTabBtn, 1);
    segLay->addWidget(m_paperTabBtn, 1);
    rightCol->addWidget(segHost);

    m_tabsStack = new QStackedWidget(this);

    // ─── TAB 1: COVER DESIGN (Ready Layouts + Personalized Cover Upload) ──────
    auto* coverPage = new QWidget(m_tabsStack);
    auto* coverLay = new QVBoxLayout(coverPage);
    coverLay->setContentsMargins(0, 0, 0, 0);
    coverLay->setSpacing(10);

    auto* readyHdr = new QLabel("READY COVER LAYOUTS", coverPage);
    readyHdr->setStyleSheet("color: #64748B; font-size: 10.5px; font-weight: 800; letter-spacing: 0.7px;");
    coverLay->addWidget(readyHdr);

    auto* coverGrid = new QGridLayout();
    coverGrid->setContentsMargins(0, 0, 0, 0);
    coverGrid->setHorizontalSpacing(10);
    coverGrid->setVerticalSpacing(10);

    // 10 items (5 columns x 2 rows): ID 0 = Live Page Preview, IDs 1..9 = Ready Covers
    for (int id = 0; id <= readyCoverCount(); ++id) {
        auto* btn = new QPushButton(coverPage);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setFixedSize(88, 118);
        btn->setToolTip(readyCoverName(id));

        auto* bLay = new QVBoxLayout(btn);
        bLay->setContentsMargins(4, 5, 4, 4);
        bLay->setSpacing(3);
        bLay->setAlignment(Qt::AlignCenter);

        auto* thumbLbl = new QLabel(btn);
        thumbLbl->setAlignment(Qt::AlignCenter);
        thumbLbl->setFixedSize(64, 84);
        thumbLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QImage thumbImg = (id == 0)
                              ? renderPaperPreviewImage(PaperPattern::Grid, QColor("#FFFFFF"), QColor("#D0DCEB"), 140, 184)
                              : renderReadyCover(id, "Aa", true, 160, 210);
        thumbLbl->setPixmap(renderBookMockupPixmap(thumbImg, 54, 72, 2.0));
        bLay->addWidget(thumbLbl, 0, Qt::AlignCenter);

        auto* capLbl = new QLabel(readyCoverName(id), btn);
        capLbl->setAlignment(Qt::AlignCenter);
        capLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        capLbl->setStyleSheet("font-size: 10px; font-weight: 600; color: #334155; background: transparent;");
        bLay->addWidget(capLbl);

        connect(btn, &QPushButton::clicked, this, [this, id]() {
            m_selectedTemplateId = id;
            m_coverSource = (id == 0) ? CoverSource::LivePreview : CoverSource::ReadyTemplate;
            updateCoverButtons();
            refreshPreview();
        });
        m_coverButtons.append(btn);
        coverGrid->addWidget(btn, id / 5, id % 5);
    }
    coverLay->addLayout(coverGrid);

    m_showTitleCb = new QCheckBox("Show note title on ready cover", coverPage);
    m_showTitleCb->setChecked(true);
    m_showTitleCb->setStyleSheet("font-size: 12px; color: #334155;");
    connect(m_showTitleCb, &QCheckBox::toggled, this, [this]() { refreshPreview(); });
    coverLay->addWidget(m_showTitleCb);

    // Personalized Cover Upload Card
    auto* personalBox = new QFrame(coverPage);
    personalBox->setStyleSheet(
        "QFrame { background: #FFFFFF; border: 1.5px dashed #93C5FD; border-radius: 11px; }");
    auto* pRow = new QHBoxLayout(personalBox);
    pRow->setContentsMargins(12, 10, 12, 10);
    pRow->setSpacing(10);

    auto* pTextCol = new QVBoxLayout();
    pTextCol->setSpacing(2);
    auto* pTitle = new QLabel("Personalized Cover", personalBox);
    pTitle->setStyleSheet("font-size: 12.5px; font-weight: 700; color: #0F172A; border: none;");
    m_personalStatusLbl = new QLabel("Upload any photo or custom artwork from your device", personalBox);
    m_personalStatusLbl->setStyleSheet("font-size: 11px; color: #64748B; border: none;");
    pTextCol->addWidget(pTitle);
    pTextCol->addWidget(m_personalStatusLbl);
    pRow->addLayout(pTextCol, 1);

    auto* uploadBtn = new QPushButton("Upload Image…", personalBox);
    uploadBtn->setCursor(Qt::PointingHandCursor);
    uploadBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #93C5FD; "
        "  border-radius: 8px; padding: 6px 12px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #DBEAFE; border-color: #2563EB; }");

    m_clearPersonalBtn = new QPushButton("Remove", personalBox);
    m_clearPersonalBtn->setCursor(Qt::PointingHandCursor);
    m_clearPersonalBtn->setVisible(false);
    m_clearPersonalBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #475569; border: 1px solid #CBD5E1; "
        "  border-radius: 8px; padding: 6px 10px; font-size: 12px; font-weight: 600; }"
        "QPushButton:hover { background: #FEE2E2; color: #B91C1C; border-color: #FCA5A5; }");

    connect(uploadBtn, &QPushButton::clicked, this, [this]() {
        const QString p = QFileDialog::getOpenFileName(
            this, "Choose Personalized Note Cover", QString(),
            "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)");
        if (p.isEmpty()) return;
        QImage img(p);
        if (img.isNull()) {
            QMessageBox::warning(this, "Cover Image", "Could not load the selected image.");
            return;
        }
        m_personalCover = std::move(img);
        m_personalCoverName = QFileInfo(p).fileName();
        m_coverSource = CoverSource::PersonalImage;
        m_personalStatusLbl->setText(QString("Selected: %1").arg(m_personalCoverName));
        m_personalStatusLbl->setStyleSheet("font-size: 11px; font-weight: 600; color: #15803D; border: none;");
        m_clearPersonalBtn->setVisible(true);
        updateCoverButtons();
        refreshPreview();
    });
    connect(m_clearPersonalBtn, &QPushButton::clicked, this, [this]() {
        m_personalCover = QImage();
        m_personalCoverName.clear();
        m_coverSource = (m_selectedTemplateId == 0) ? CoverSource::LivePreview : CoverSource::ReadyTemplate;
        m_personalStatusLbl->setText("Upload any photo or custom artwork from your device");
        m_personalStatusLbl->setStyleSheet("font-size: 11px; color: #64748B; border: none;");
        m_clearPersonalBtn->setVisible(false);
        updateCoverButtons();
        refreshPreview();
    });

    pRow->addWidget(uploadBtn);
    pRow->addWidget(m_clearPersonalBtn);
    coverLay->addWidget(personalBox);
    coverLay->addStretch(1);
    m_tabsStack->addWidget(coverPage);

    // ─── TAB 2: PAPER LAYOUT (Ready Paper Presets + Fine Tuning) ──────────────
    auto* paperPage = new QWidget(m_tabsStack);
    auto* paperLay = new QVBoxLayout(paperPage);
    paperLay->setContentsMargins(0, 0, 0, 0);
    paperLay->setSpacing(10);

    auto* pPresetHdr = new QLabel("READY PAPER PRESETS", paperPage);
    pPresetHdr->setStyleSheet("color: #64748B; font-size: 10.5px; font-weight: 800; letter-spacing: 0.7px;");
    paperLay->addWidget(pPresetHdr);

    auto* presetGrid = new QGridLayout();
    presetGrid->setContentsMargins(0, 0, 0, 0);
    presetGrid->setHorizontalSpacing(10);
    presetGrid->setVerticalSpacing(10);

    constexpr int numPresets = static_cast<int>(sizeof(kPaperPresets) / sizeof(kPaperPresets[0]));
    for (int i = 0; i < numPresets; ++i) {
        const PaperPresetDef& pr = kPaperPresets[i];
        auto* btn = new QPushButton(paperPage);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setFixedHeight(78);

        auto* hLay = new QHBoxLayout(btn);
        hLay->setContentsMargins(8, 8, 8, 8);
        hLay->setSpacing(8);

        QColor bg, patCol;
        resolveThemeColors(pr.themeIdx, bg, patCol);
        auto* thumb = new QLabel(btn);
        thumb->setFixedSize(46, 60);
        thumb->setAlignment(Qt::AlignCenter);
        thumb->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        thumb->setPixmap(renderBookMockupPixmap(
            renderPaperPreviewImage(pr.pattern, bg, patCol, 110, 144), 38, 50, 2.0));
        hLay->addWidget(thumb);

        auto* txtCol = new QVBoxLayout();
        txtCol->setSpacing(2);
        auto* nm = new QLabel(pr.name, btn);
        nm->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        nm->setStyleSheet("font-size: 12px; font-weight: 700; color: #0F172A; background: transparent;");
        auto* sb = new QLabel(pr.sub, btn);
        sb->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        sb->setStyleSheet("font-size: 10.5px; color: #64748B; background: transparent;");
        txtCol->addStretch(1);
        txtCol->addWidget(nm);
        txtCol->addWidget(sb);
        txtCol->addStretch(1);
        hLay->addLayout(txtCol, 1);

        connect(btn, &QPushButton::clicked, this, [this, i]() { applyPaperPreset(i); });
        m_paperPresetButtons.append(btn);
        presetGrid->addWidget(btn, i / 3, i % 3);
    }
    paperLay->addLayout(presetGrid);

    // Custom Paper Fine-Tuning Card
    auto* customPaperCard = new QFrame(paperPage);
    customPaperCard->setStyleSheet(
        "QFrame { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 11px; }");
    auto* cpGrid = new QGridLayout(customPaperCard);
    cpGrid->setContentsMargins(12, 12, 12, 12);
    cpGrid->setHorizontalSpacing(10);
    cpGrid->setVerticalSpacing(8);

    auto makeFieldLbl = [&](const QString& txt) {
        auto* l = new QLabel(txt, customPaperCard);
        l->setStyleSheet("font-size: 12px; font-weight: 600; color: #475569; border: none;");
        return l;
    };

    m_modeCombo = new QComboBox(customPaperCard);
    m_modeCombo->addItem("Infinite (↓ ← →)", static_cast<int>(PaperMode::HalfInfinite));
    m_modeCombo->addItem("Infinite Canvas (All Directions)", static_cast<int>(PaperMode::Infinite));
    m_modeCombo->addItem("A4 Page (210 × 297 mm)", static_cast<int>(PaperMode::A4));
    m_modeCombo->addItem("Custom Page Size…", static_cast<int>(PaperMode::Custom));

    m_patCombo = new QComboBox(customPaperCard);
    m_patCombo->addItem("Grid", static_cast<int>(PaperPattern::Grid));
    m_patCombo->addItem("Lined", static_cast<int>(PaperPattern::Lined));
    m_patCombo->addItem("Dotted", static_cast<int>(PaperPattern::Dotted));
    m_patCombo->addItem("Blank", static_cast<int>(PaperPattern::Blank));

    m_themeCombo = new QComboBox(customPaperCard);
    m_themeCombo->addItem("White (Classic)", 0);
    m_themeCombo->addItem("Cream (Warm)", 1);
    m_themeCombo->addItem("Dark (Chalkboard)", 2);

    cpGrid->addWidget(makeFieldLbl("Canvas Mode:"), 0, 0);
    cpGrid->addWidget(m_modeCombo, 0, 1, 1, 3);
    cpGrid->addWidget(makeFieldLbl("Pattern:"), 1, 0);
    cpGrid->addWidget(m_patCombo, 1, 1);
    cpGrid->addWidget(makeFieldLbl("Theme:"), 1, 2);
    cpGrid->addWidget(m_themeCombo, 1, 3);

    m_customRowWidget = new QWidget(customPaperCard);
    m_customRowWidget->setStyleSheet("border: none;");
    auto* cRow = new QHBoxLayout(m_customRowWidget);
    cRow->setContentsMargins(0, 2, 0, 0);
    cRow->setSpacing(8);
    m_wSpin = new QDoubleSpinBox(m_customRowWidget);
    m_hSpin = new QDoubleSpinBox(m_customRowWidget);
    m_wSpin->setRange(40.0, 1200.0);
    m_hSpin->setRange(40.0, 1200.0);
    m_wSpin->setDecimals(0);
    m_hSpin->setDecimals(0);
    m_wSpin->setSuffix(" mm");
    m_hSpin->setSuffix(" mm");
    m_wSpin->setValue(210.0);
    m_hSpin->setValue(297.0);
    cRow->addWidget(new QLabel("Width:", m_customRowWidget));
    cRow->addWidget(m_wSpin, 1);
    cRow->addWidget(new QLabel("Height:", m_customRowWidget));
    cRow->addWidget(m_hSpin, 1);
    m_customRowWidget->hide();
    cpGrid->addWidget(m_customRowWidget, 2, 0, 1, 4);

    paperLay->addWidget(customPaperCard);
    paperLay->addStretch(1);
    m_tabsStack->addWidget(paperPage);

    rightCol->addWidget(m_tabsStack, 1);
    bodyRow->addLayout(rightCol, 1);
    rootLay->addLayout(bodyRow, 1);

    // ─── Footer Buttons ───────────────────────────────────────────────────────
    auto* footRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", this);
    cancelBtn->setCursor(Qt::PointingHandCursor);
    auto* createBtn = new QPushButton("Create Note", this);
    createBtn->setObjectName("primaryBtn");
    createBtn->setCursor(Qt::PointingHandCursor);
    createBtn->setDefault(true);
    createBtn->setMinimumWidth(126);
    footRow->addStretch(1);
    footRow->addWidget(cancelBtn);
    footRow->addWidget(createBtn);
    rootLay->addLayout(footRow);

    // Wire signals
    connect(m_coverTabBtn, &QPushButton::clicked, this, [this]() {
        m_coverTabBtn->setChecked(true);
        m_paperTabBtn->setChecked(false);
        m_tabsStack->setCurrentIndex(0);
    });
    connect(m_paperTabBtn, &QPushButton::clicked, this, [this]() {
        m_paperTabBtn->setChecked(true);
        m_coverTabBtn->setChecked(false);
        m_tabsStack->setCurrentIndex(1);
    });
    connect(m_titleEdit, &QLineEdit::textChanged, this, [this]() { refreshPreview(); });
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this]() {
        const auto m = static_cast<PaperMode>(m_modeCombo->currentData().toInt());
        m_customRowWidget->setVisible(m == PaperMode::Custom);
        syncPaperPresetFromCombos();
        refreshPreview();
    });
    connect(m_patCombo, &QComboBox::currentIndexChanged, this, [this]() {
        syncPaperPresetFromCombos();
        refreshPreview();
    });
    connect(m_themeCombo, &QComboBox::currentIndexChanged, this, [this]() {
        syncPaperPresetFromCombos();
        refreshPreview();
    });
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(createBtn, &QPushButton::clicked, this, &QDialog::accept);

    updateCoverButtons();
    updatePaperPresetButtons();
    refreshPreview();
}

void NewNoteDialog::updateCoverButtons() {
    for (int i = 0; i < m_coverButtons.size(); ++i) {
        const bool active =
            (m_coverSource == CoverSource::LivePreview && i == 0) ||
            (m_coverSource == CoverSource::ReadyTemplate && i == m_selectedTemplateId);
        m_coverButtons[i]->setChecked(active);
        m_coverButtons[i]->setStyleSheet(
            active
                ? "QPushButton { background: #EFF6FF; border: 2px solid #2563EB; border-radius: 10px; }"
                : "QPushButton { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 10px; }"
                  "QPushButton:hover { background: #F8FAFC; border-color: #94A3B8; }");
    }
    if (m_showTitleCb) {
        m_showTitleCb->setEnabled(m_coverSource == CoverSource::ReadyTemplate);
    }
}

void NewNoteDialog::updatePaperPresetButtons() {
    for (int i = 0; i < m_paperPresetButtons.size(); ++i) {
        const bool active = (i == m_selectedPaperPreset);
        m_paperPresetButtons[i]->setChecked(active);
        m_paperPresetButtons[i]->setStyleSheet(
            active
                ? "QPushButton { background: #EFF6FF; border: 2px solid #2563EB; border-radius: 10px; text-align: left; }"
                : "QPushButton { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 10px; text-align: left; }"
                  "QPushButton:hover { background: #F8FAFC; border-color: #94A3B8; }");
    }
}

void NewNoteDialog::applyPaperPreset(int presetIdx) {
    constexpr int numPresets = static_cast<int>(sizeof(kPaperPresets) / sizeof(kPaperPresets[0]));
    if (presetIdx < 0 || presetIdx >= numPresets) return;

    m_selectedPaperPreset = presetIdx;
    const PaperPresetDef& pr = kPaperPresets[presetIdx];

    m_syncingCombos = true;
    const int modeIdx = m_modeCombo->findData(static_cast<int>(pr.mode));
    if (modeIdx >= 0) m_modeCombo->setCurrentIndex(modeIdx);
    const int patIdx = m_patCombo->findData(static_cast<int>(pr.pattern));
    if (patIdx >= 0) m_patCombo->setCurrentIndex(patIdx);
    const int themeIdx = m_themeCombo->findData(pr.themeIdx);
    if (themeIdx >= 0) m_themeCombo->setCurrentIndex(themeIdx);
    m_customRowWidget->setVisible(pr.mode == PaperMode::Custom);
    m_syncingCombos = false;

    updatePaperPresetButtons();
    refreshPreview();
}

void NewNoteDialog::syncPaperPresetFromCombos() {
    if (m_syncingCombos) return;
    const auto mode = static_cast<PaperMode>(m_modeCombo->currentData().toInt());
    const auto pat = static_cast<PaperPattern>(m_patCombo->currentData().toInt());
    const int theme = m_themeCombo->currentData().toInt();

    m_selectedPaperPreset = -1;
    constexpr int numPresets = static_cast<int>(sizeof(kPaperPresets) / sizeof(kPaperPresets[0]));
    for (int i = 0; i < numPresets; ++i) {
        if (kPaperPresets[i].mode == mode &&
            kPaperPresets[i].pattern == pat &&
            kPaperPresets[i].themeIdx == theme) {
            m_selectedPaperPreset = i;
            break;
        }
    }
    updatePaperPresetButtons();
}

void NewNoteDialog::refreshPreview() {
    const QString title = m_titleEdit->text().trimmed().isEmpty()
                              ? QStringLiteral("Untitled Note")
                              : m_titleEdit->text().trimmed();
    const auto mode = static_cast<PaperMode>(m_modeCombo->currentData().toInt());
    const auto pat = static_cast<PaperPattern>(m_patCombo->currentData().toInt());
    const int theme = m_themeCombo->currentData().toInt();
    QColor bg, patCol;
    resolveThemeColors(theme, bg, patCol);

    QImage coverImg;
    QString coverTag;
    if (m_coverSource == CoverSource::PersonalImage && !m_personalCover.isNull()) {
        coverImg = m_personalCover;
        coverTag = "Personal Cover";
    } else if (m_coverSource == CoverSource::ReadyTemplate && m_selectedTemplateId >= 1) {
        coverImg = renderReadyCover(m_selectedTemplateId, title, m_showTitleCb->isChecked(), 320, 424);
        coverTag = readyCoverName(m_selectedTemplateId);
    } else {
        coverImg = renderPaperPreviewImage(pat, bg, patCol, 320, 424);
        coverTag = "Live Page";
    }

    m_previewImageLbl->setPixmap(renderBookMockupPixmap(coverImg, 154, 206, 2.0));
    m_previewTitleLbl->setText(title);

    QString modeStr;
    switch (mode) {
    case PaperMode::A4:           modeStr = "A4"; break;
    case PaperMode::Custom:       modeStr = "Custom"; break;
    case PaperMode::Infinite:     modeStr = "Infinite All"; break;
    case PaperMode::HalfInfinite:
    default:                      modeStr = "Infinite ↓←→"; break;
    }
    const QString patStr = m_patCombo->currentText();
    m_previewMetaLbl->setText(QString("%1\n%2 · %3").arg(coverTag, modeStr, patStr));
}

NewNoteConfig NewNoteDialog::resultConfig() const {
    NewNoteConfig cfg;
    cfg.title = m_titleEdit->text().trimmed().isEmpty()
                    ? QStringLiteral("Untitled Note")
                    : m_titleEdit->text().trimmed();
    cfg.paperMode = static_cast<PaperMode>(m_modeCombo->currentData().toInt());
    cfg.paperPattern = static_cast<PaperPattern>(m_patCombo->currentData().toInt());
    if (cfg.paperMode == PaperMode::Custom) {
        cfg.pageWidthMm = m_wSpin->value();
        cfg.pageHeightMm = m_hSpin->value();
    } else {
        cfg.pageWidthMm = 210.0;
        cfg.pageHeightMm = 297.0;
    }
    resolveThemeColors(m_themeCombo->currentData().toInt(), cfg.paperBgColor, cfg.patternColor);

    if (m_coverSource == CoverSource::PersonalImage && !m_personalCover.isNull()) {
        cfg.coverImage = m_personalCover;
    } else if (m_coverSource == CoverSource::ReadyTemplate && m_selectedTemplateId >= 1) {
        cfg.coverImage = renderReadyCover(m_selectedTemplateId, cfg.title,
                                          m_showTitleCb->isChecked(), 440, 580);
    } else {
        cfg.coverImage = QImage();
    }
    return cfg;
}

bool pickNoteCoverDialog(QWidget* parent, const QString& noteTitle,
                         const QImage& currentCover, QImage& outCover) {
    QDialog dlg(parent);
    dlg.setWindowTitle(QString("Choose Cover — %1").arg(noteTitle));
    dlg.setMinimumWidth(520);
    dlg.setStyleSheet("QDialog { background-color: #F8FAFC; color: #0F172A; }");

    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(18, 16, 18, 16);
    lay->setSpacing(12);

    auto* hdr = new QLabel("READY COVER LAYOUTS", &dlg);
    hdr->setStyleSheet("color: #64748B; font-size: 10.5px; font-weight: 800; letter-spacing: 0.7px;");
    lay->addWidget(hdr);

    int selectedId = currentCover.isNull() ? 0 : -1;
    QImage personalCover = currentCover;

    auto* grid = new QGridLayout();
    grid->setSpacing(10);
    QList<QPushButton*> btns;

    auto* showTitleCb = new QCheckBox("Show note title on ready cover", &dlg);
    showTitleCb->setChecked(true);

    auto* statusLbl = new QLabel(
        currentCover.isNull() ? "Upload any photo or custom artwork from your device"
                              : "Current: Custom cover image",
        &dlg);
    statusLbl->setStyleSheet("font-size: 11px; color: #64748B;");

    auto syncBtns = [&]() {
        for (int i = 0; i < btns.size(); ++i) {
            const bool active = (selectedId == i);
            btns[i]->setChecked(active);
            btns[i]->setStyleSheet(
                active
                    ? "QPushButton { background: #EFF6FF; border: 2px solid #2563EB; border-radius: 10px; }"
                    : "QPushButton { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 10px; }"
                      "QPushButton:hover { background: #F8FAFC; border-color: #94A3B8; }");
        }
        showTitleCb->setEnabled(selectedId >= 1);
    };

    for (int id = 0; id <= NewNoteDialog::readyCoverCount(); ++id) {
        auto* btn = new QPushButton(&dlg);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setFixedSize(88, 118);

        auto* bLay = new QVBoxLayout(btn);
        bLay->setContentsMargins(4, 5, 4, 4);
        bLay->setSpacing(3);
        bLay->setAlignment(Qt::AlignCenter);

        auto* thumbLbl = new QLabel(btn);
        thumbLbl->setAlignment(Qt::AlignCenter);
        thumbLbl->setFixedSize(64, 84);
        thumbLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QImage thumbImg = (id == 0)
                              ? renderPaperPreviewImage(PaperPattern::Grid, QColor("#FFFFFF"), QColor("#D0DCEB"), 140, 184)
                              : NewNoteDialog::renderReadyCover(id, "Aa", true, 160, 210);
        thumbLbl->setPixmap(renderBookMockupPixmap(thumbImg, 54, 72, 2.0));
        bLay->addWidget(thumbLbl, 0, Qt::AlignCenter);

        auto* capLbl = new QLabel(NewNoteDialog::readyCoverName(id), btn);
        capLbl->setAlignment(Qt::AlignCenter);
        capLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        capLbl->setStyleSheet("font-size: 10px; font-weight: 600; color: #334155; background: transparent;");
        bLay->addWidget(capLbl);

        QObject::connect(btn, &QPushButton::clicked, &dlg, [&, id]() {
            selectedId = id;
            syncBtns();
        });
        btns.append(btn);
        grid->addWidget(btn, id / 5, id % 5);
    }
    lay->addLayout(grid);
    lay->addWidget(showTitleCb);

    auto* pBox = new QFrame(&dlg);
    pBox->setStyleSheet("QFrame { background: #FFFFFF; border: 1.5px dashed #93C5FD; border-radius: 11px; }");
    auto* pRow = new QHBoxLayout(pBox);
    pRow->setContentsMargins(12, 10, 12, 10);
    auto* pCol = new QVBoxLayout();
    auto* pHdr = new QLabel("Personalized Cover", pBox);
    pHdr->setStyleSheet("font-size: 12.5px; font-weight: 700; color: #0F172A; border: none;");
    pCol->addWidget(pHdr);
    pCol->addWidget(statusLbl);
    pRow->addLayout(pCol, 1);

    auto* upBtn = new QPushButton("Upload Image…", pBox);
    upBtn->setCursor(Qt::PointingHandCursor);
    upBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #93C5FD; "
        "  border-radius: 8px; padding: 6px 12px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #DBEAFE; border-color: #2563EB; }");
    QObject::connect(upBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString p = QFileDialog::getOpenFileName(
            &dlg, QString("Choose Cover Image for \"%1\"").arg(noteTitle), QString(),
            "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)");
        if (p.isEmpty()) return;
        QImage img(p);
        if (img.isNull()) {
            QMessageBox::warning(&dlg, "Cover Image", "Could not load the selected image.");
            return;
        }
        personalCover = std::move(img);
        selectedId = -1;
        statusLbl->setText(QString("Selected: %1").arg(QFileInfo(p).fileName()));
        statusLbl->setStyleSheet("font-size: 11px; font-weight: 600; color: #15803D; border: none;");
        syncBtns();
    });
    pRow->addWidget(upBtn);
    lay->addWidget(pBox);

    auto* foot = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    auto* applyBtn = new QPushButton("Apply Cover", &dlg);
    applyBtn->setObjectName("primaryBtn");
    applyBtn->setDefault(true);
    foot->addStretch(1);
    foot->addWidget(cancelBtn);
    foot->addWidget(applyBtn);
    lay->addLayout(foot);

    QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(applyBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    syncBtns();

    if (dlg.exec() != QDialog::Accepted) {
        return false;
    }

    if (selectedId == 0) {
        outCover = QImage();
    } else if (selectedId >= 1) {
        outCover = NewNoteDialog::renderReadyCover(selectedId, noteTitle,
                                                   showTitleCb->isChecked(), 440, 580);
    } else {
        outCover = personalCover;
    }
    return true;
}
