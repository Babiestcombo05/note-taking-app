#include "ui/LibraryView.h"
#include "core/AppSettings.h"
#include "ui/Icons.h"
#include "ui/NewNoteDialog.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScroller>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

constexpr int kCardColWidth = 192;
constexpr int kCardGap = 18;
constexpr int kFolderArtW = 184;
constexpr int kFolderArtH = 144;
constexpr int kNoteCoverW = 184;
constexpr int kNoteCoverH = 236;
constexpr const char* kNoteDragMime = "application/x-noteapp-note-path";

QString formatRelativeDate(const QDateTime& dt) {
    if (!dt.isValid()) {
        return {};
    }
    const QDateTime now = QDateTime::currentDateTime();
    const qint64 secs = dt.secsTo(now);
    if (secs >= 0 && secs < 60) {
        return "Just now";
    }
    if (secs >= 0 && secs < 3600) {
        return QString("%1m ago").arg(secs / 60);
    }
    const QDate today = now.date();
    if (dt.date() == today) {
        return QString("Today %1").arg(dt.toString("HH:mm"));
    }
    if (dt.date() == today.addDays(-1)) {
        return QString("Yesterday %1").arg(dt.toString("HH:mm"));
    }
    if (dt.date().year() == today.year()) {
        return dt.toString("MMM d");
    }
    return dt.toString("MMM d, yyyy");
}

QString noteBadgeText(const NoteStorage::NoteSummary& s) {
    if (s.hasPdf) {
        return "PDF";
    }
    switch (s.paperPattern) {
    case PaperPattern::Grid:   return "Grid";
    case PaperPattern::Lined:  return "Lined";
    case PaperPattern::Dotted: return "Dotted";
    case PaperPattern::Blank:
    default:                   return "Blank";
    }
}

QString folderCountSubtitle(const NoteStorage::FolderMeta& m) {
    QStringList parts;
    if (m.subfolderCount > 0) {
        parts << (m.subfolderCount == 1 ? "1 folder" : QString("%1 folders").arg(m.subfolderCount));
    }
    if (m.noteCount > 0 || parts.isEmpty()) {
        parts << (m.noteCount == 1 ? "1 note" : QString("%1 notes").arg(m.noteCount));
    }
    return parts.join(" · ");
}

QPixmap makeFallbackThumbnail(const NoteStorage::NoteSummary& s) {
    QPixmap pm(kNoteCoverW * 2, kNoteCoverH * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(s.paperBgColor.isValid() ? s.paperBgColor : QColor("#FFFFFF"));

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor pat = s.patternColor.isValid() ? s.patternColor : QColor("#D0DCEB");

    if (s.paperPattern == PaperPattern::Lined) {
        p.setPen(QPen(pat, 0.8));
        for (int y = 16; y < kNoteCoverH; y += 16) {
            p.drawLine(0, y, kNoteCoverW, y);
        }
    } else if (s.paperPattern == PaperPattern::Grid) {
        p.setPen(QPen(pat, 0.7));
        for (int x = 16; x < kNoteCoverW; x += 16) {
            p.drawLine(x, 0, x, kNoteCoverH);
        }
        for (int y = 16; y < kNoteCoverH; y += 16) {
            p.drawLine(0, y, kNoteCoverW, y);
        }
    } else if (s.paperPattern == PaperPattern::Dotted) {
        p.setPen(Qt::NoPen);
        p.setBrush(pat);
        for (int y = 16; y < kNoteCoverH; y += 16) {
            for (int x = 16; x < kNoteCoverW; x += 16) {
                p.drawEllipse(QPointF(x, y), 1.15, 1.15);
            }
        }
    }
    return pm;
}

void drawCroppedPixmap(QPainter& p, const QRectF& target, const QPixmap& pm) {
    if (pm.isNull()) {
        return;
    }
    const qreal targetAspect = target.width() / std::max(1.0, target.height());
    const qreal srcW = pm.width();
    const qreal srcH = pm.height();
    const qreal srcAspect = srcW / std::max(1.0, srcH);

    QRectF srcRect;
    if (srcAspect > targetAspect) {
        const qreal cropW = srcH * targetAspect;
        srcRect = QRectF((srcW - cropW) * 0.5, 0.0, cropW, srcH);
    } else {
        const qreal cropH = srcW / targetAspect;
        srcRect = QRectF(0.0, (srcH - cropH) * 0.5, srcW, cropH);
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawPixmap(target, pm, srcRect);
}

// Reusable 3D-tabbed GoodNotes folder illustration (used on shelf cards & Customize dialog preview).
void paintGoodNotesFolder(QPainter& p, const QRectF& bounds, const QString& symbol,
                          const QColor& baseColor, const QPixmap& coverImage, bool hovered) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor col = baseColor.isValid() ? baseColor : QColor("#2563EB");
    const qreal x = bounds.x() + 2.0;
    const qreal y = bounds.y() + 2.0;
    const qreal w = bounds.width() - 4.0;
    const qreal h = bounds.height() - 6.0;

    const qreal tabW = w * 0.44;
    const qreal tabH = h * 0.19;
    const qreal bodyTop = y + tabH * 0.72;
    const qreal bodyH = (y + h) - bodyTop;
    const qreal r = 14.0;

    // Soft grounded shadow under the folder.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15, 23, 42, hovered ? 36 : 22));
    p.drawRoundedRect(QRectF(x + 3.0, bodyTop + 5.0, w - 6.0, bodyH), r, r);

    // Folder back tab (slightly darker shade of folder color).
    QPainterPath tabPath;
    tabPath.moveTo(x, bodyTop + 8.0);
    tabPath.lineTo(x, y + 10.0);
    tabPath.quadTo(x, y, x + 10.0, y);
    tabPath.lineTo(x + tabW - 14.0, y);
    tabPath.quadTo(x + tabW - 4.0, y, x + tabW + 2.0, y + 8.0);
    tabPath.lineTo(x + tabW + 10.0, bodyTop + 6.0);
    tabPath.closeSubpath();

    p.setBrush(col.darker(118));
    p.setPen(Qt::NoPen);
    p.drawPath(tabPath);

    // Main folder front silhouette (sharp-ish top-left under tab, rounded elsewhere).
    QPainterPath bodyPath;
    bodyPath.moveTo(x, bodyTop);
    bodyPath.lineTo(x + w - r, bodyTop);
    bodyPath.quadTo(x + w, bodyTop, x + w, bodyTop + r);
    bodyPath.lineTo(x + w, bodyTop + bodyH - r);
    bodyPath.quadTo(x + w, bodyTop + bodyH, x + w - r, bodyTop + bodyH);
    bodyPath.lineTo(x + r, bodyTop + bodyH);
    bodyPath.quadTo(x, bodyTop + bodyH, x, bodyTop + bodyH - r);
    bodyPath.closeSubpath();

    const QRectF bodyRect(x, bodyTop, w, bodyH);

    p.save();
    p.setClipPath(bodyPath);
    if (!coverImage.isNull()) {
        drawCroppedPixmap(p, bodyRect, coverImage);

        // Subtle dark scrim at bottom & top for crisp symbol/button contrast.
        QLinearGradient scrim(bodyRect.topLeft(), bodyRect.bottomLeft());
        scrim.setColorAt(0.0, QColor(0, 0, 0, 28));
        scrim.setColorAt(0.45, QColor(0, 0, 0, 0));
        scrim.setColorAt(1.0, QColor(0, 0, 0, 145));
        p.fillRect(bodyRect, scrim);

        // Frosted symbol badge in bottom-left corner.
        const QRectF badgeRect(x + 10.0, bodyRect.bottom() - 42.0, 32.0, 32.0);
        p.setBrush(QColor(255, 255, 255, 62));
        p.setPen(QPen(QColor(255, 255, 255, 115), 1.0));
        p.drawRoundedRect(badgeRect, 9.0, 9.0);
        Icons::drawFolderSymbol(p, symbol, badgeRect.adjusted(6.0, 6.0, -6.0, -6.0), Qt::white);
    } else {
        QLinearGradient grad(bodyRect.topLeft(), bodyRect.bottomRight());
        grad.setColorAt(0.0, col.lighter(108));
        grad.setColorAt(1.0, col.darker(114));
        p.fillRect(bodyRect, grad);

        // Subtle top highlight sheen.
        p.setPen(QPen(QColor(255, 255, 255, 75), 1.2));
        p.drawLine(QPointF(x + 1.0, bodyTop + 1.0), QPointF(x + w - r, bodyTop + 1.0));

        // Centered frosted rounded square with crisp white symbol.
        const qreal boxSize = std::min(w, bodyH) * 0.44;
        const QRectF symBox(bodyRect.center().x() - boxSize * 0.5,
                            bodyRect.center().y() - boxSize * 0.5,
                            boxSize, boxSize);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 50));
        p.drawRoundedRect(symBox, 14.0, 14.0);
        Icons::drawFolderSymbol(p, symbol, symBox.adjusted(10.0, 10.0, -10.0, -10.0), Qt::white);
    }
    p.restore();

    // Clean outline (blue hover ring when active).
    p.setBrush(Qt::NoBrush);
    p.setPen(hovered ? QPen(QColor("#2563EB"), 2.0) : QPen(QColor(15, 23, 42, 26), 1.0));
    p.drawPath(bodyPath);

    p.restore();
}

// Live preview widget inside the Customize / New Folder dialog.
class FolderPreviewWidget : public QWidget {
public:
    explicit FolderPreviewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(166, 130);
    }
    void setPreview(const QString& symbol, const QColor& color, const QPixmap& cover) {
        m_symbol = symbol;
        m_color = color;
        m_cover = cover;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        paintGoodNotesFolder(p, rect(), m_symbol, m_color, m_cover, false);
    }

private:
    QString m_symbol = "folder";
    QColor m_color = QColor("#2563EB");
    QPixmap m_cover;
};

// Sidebar Folder Tree that accepts dragged notes onto any folder (including My Notes root).
class FolderDropTreeWidget : public QTreeWidget {
public:
    explicit FolderDropTreeWidget(std::function<void(const QString&, const QString&)> onDropNote,
                                  QWidget* parent = nullptr)
        : QTreeWidget(parent), m_onDropNote(std::move(onDropNote)) {
        setAcceptDrops(true);
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(kNoteDragMime)) {
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(kNoteDragMime)) {
            QTreeWidgetItem* item = itemAt(event->position().toPoint());
            if (item) {
                setCurrentItem(item);
                event->acceptProposedAction();
                return;
            }
        }
        event->ignore();
    }

    void dropEvent(QDropEvent* event) override {
        if (!event->mimeData() || !event->mimeData()->hasFormat(kNoteDragMime)) {
            event->ignore();
            return;
        }
        QTreeWidgetItem* item = itemAt(event->position().toPoint());
        if (!item) {
            event->ignore();
            return;
        }
        const QString targetFolder = item->data(0, Qt::UserRole).toString();
        const QString notePath = QString::fromUtf8(event->mimeData()->data(kNoteDragMime));
        if (!targetFolder.isEmpty() && !notePath.isEmpty() && m_onDropNote) {
            event->acceptProposedAction();
            m_onDropNote(notePath, targetFolder);
            return;
        }
        event->ignore();
    }

private:
    std::function<void(const QString&, const QString&)> m_onDropNote;
};

// Design 1 3D-Tabbed Folder Card on the shelf (also accepts dragged notes!).
class FolderCardWidget : public QWidget {
public:
    FolderCardWidget(const NoteStorage::FolderMeta& meta,
                     std::function<void()> onOpen,
                     std::function<void(const QPoint&)> onMenu,
                     std::function<void(const QString&)> onDropNote,
                     QWidget* parent = nullptr)
        : QWidget(parent),
          m_meta(meta),
          m_onOpen(std::move(onOpen)),
          m_onMenu(std::move(onMenu)),
          m_onDropNote(std::move(onDropNote)) {
        setFixedSize(kCardColWidth, kFolderArtH + 48);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setAcceptDrops(true);
        setContextMenuPolicy(Qt::CustomContextMenu);

        m_menuBtn = new QPushButton("⋯", this);
        m_menuBtn->setFixedSize(26, 26);
        m_menuBtn->setCursor(Qt::PointingHandCursor);
        m_menuBtn->setFocusPolicy(Qt::NoFocus);
        m_menuBtn->setToolTip("Folder options (Customize, Cover, Rename, Delete)");
        m_menuBtn->setStyleSheet(
            "QPushButton {"
            "  background-color: rgba(15, 23, 42, 75);"
            "  color: #FFFFFF;"
            "  border: none;"
            "  border-radius: 13px;"
            "  font-size: 13px;"
            "  font-weight: 700;"
            "  padding: 0px;"
            "}"
            "QPushButton:hover { background-color: rgba(15, 23, 42, 150); }");
        m_menuBtn->move(kCardColWidth - 36, 30);
        connect(m_menuBtn, &QPushButton::clicked, this, [this]() {
            if (m_onMenu) {
                m_onMenu(m_menuBtn->mapToGlobal(QPoint(0, m_menuBtn->height() + 4)));
            }
        });

        connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
            if (m_onMenu) {
                m_onMenu(mapToGlobal(pos));
            }
        });
    }

protected:
    void enterEvent(QEnterEvent* event) override {
        m_hovered = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        m_hovered = false;
        update();
        QWidget::leaveEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRectF artRect((width() - kFolderArtW) * 0.5, 0.0, kFolderArtW, kFolderArtH);
        paintGoodNotesFolder(p, artRect, m_meta.symbol, m_meta.color, m_meta.coverImage,
                             m_hovered || m_dropHovered);

        if (m_dropHovered) {
            // Vivid blue drop-target overlay pill so the user clearly sees where the note lands!
            p.setPen(QPen(QColor("#2563EB"), 2.5));
            p.setBrush(QColor(37, 99, 235, 36));
            p.drawRoundedRect(artRect.adjusted(1.0, 15.0, -1.0, -2.0), 14.0, 14.0);

            const QRectF pill(artRect.center().x() - 52.0, artRect.center().y() - 4.0, 104.0, 26.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(37, 99, 235, 235));
            p.drawRoundedRect(pill, 13.0, 13.0);
            QFont pf = font();
            pf.setPointSizeF(8.3);
            pf.setWeight(QFont::Bold);
            p.setFont(pf);
            p.setPen(Qt::white);
            p.drawText(pill, Qt::AlignCenter, "Drop to move");
        }

        // Centered bold folder name + item count below folder.
        QFont nameFont = font();
        nameFont.setPointSizeF(9.5);
        nameFont.setWeight(QFont::Bold);
        p.setFont(nameFont);
        p.setPen(QColor("#0F172A"));
        const QString elidedName = p.fontMetrics().elidedText(m_meta.name, Qt::ElideRight, width() - 10);
        p.drawText(QRectF(4.0, kFolderArtH + 5.0, width() - 8.0, 20.0),
                   Qt::AlignHCenter | Qt::AlignVCenter, elidedName);

        QFont subFont = font();
        subFont.setPointSizeF(8.2);
        subFont.setWeight(QFont::Normal);
        p.setFont(subFont);
        p.setPen(QColor("#64748B"));
        p.drawText(QRectF(4.0, kFolderArtH + 24.0, width() - 8.0, 18.0),
                   Qt::AlignHCenter | Qt::AlignVCenter, folderCountSubtitle(m_meta));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            m_pressPos = event->position().toPoint();
            m_pressed = true;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (m_pressed && event->button() == Qt::LeftButton) {
            m_pressed = false;
            const QPoint pt = event->position().toPoint();
            if (rect().contains(pt) && (pt - m_pressPos).manhattanLength() < 14 &&
                !m_menuBtn->geometry().contains(pt)) {
                if (m_onOpen) {
                    m_onOpen();
                }
                return;
            }
        }
        QWidget::mouseReleaseEvent(event);
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(kNoteDragMime)) {
            m_dropHovered = true;
            update();
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(kNoteDragMime)) {
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragLeaveEvent(QDragLeaveEvent*) override {
        m_dropHovered = false;
        update();
    }

    void dropEvent(QDropEvent* event) override {
        m_dropHovered = false;
        update();
        if (event->mimeData() && event->mimeData()->hasFormat(kNoteDragMime)) {
            const QString notePath = QString::fromUtf8(event->mimeData()->data(kNoteDragMime));
            if (!notePath.isEmpty() && m_onDropNote) {
                event->acceptProposedAction();
                m_onDropNote(notePath);
                return;
            }
        }
        event->ignore();
    }

private:
    NoteStorage::FolderMeta m_meta;
    QPushButton* m_menuBtn = nullptr;
    QPoint m_pressPos;
    bool m_pressed = false;
    bool m_hovered = false;
    bool m_dropHovered = false;
    std::function<void()> m_onOpen;
    std::function<void(const QPoint&)> m_onMenu;
    std::function<void(const QString&)> m_onDropNote;
};

// Design 1 Portrait Notebook Card with book-spine shading for custom covers + live page fallback.
class NoteCardWidget : public QWidget {
public:
    NoteCardWidget(const NoteStorage::NoteSummary& summary,
                   std::function<void()> onOpen,
                   std::function<void(const QPoint&)> onMenu,
                   QWidget* parent = nullptr)
        : QWidget(parent),
          m_summary(summary),
          m_onOpen(std::move(onOpen)),
          m_onMenu(std::move(onMenu)) {
        setFixedSize(kCardColWidth, kNoteCoverH + 50);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setToolTip(summary.title);

        m_hasCustomCover = !summary.coverImage.isNull();
        m_displayPixmap = m_hasCustomCover
                              ? summary.coverImage
                              : (summary.thumbnail.isNull() ? makeFallbackThumbnail(summary) : summary.thumbnail);

        m_menuBtn = new QPushButton("⋯", this);
        m_menuBtn->setFixedSize(26, 26);
        m_menuBtn->setCursor(Qt::PointingHandCursor);
        m_menuBtn->setFocusPolicy(Qt::NoFocus);
        m_menuBtn->setToolTip("Note options (Cover, Rename, Move, Delete)");
        m_menuBtn->setStyleSheet(
            "QPushButton {"
            "  background-color: rgba(15, 23, 42, 85);"
            "  color: #FFFFFF;"
            "  border: none;"
            "  border-radius: 13px;"
            "  font-size: 13px;"
            "  font-weight: 700;"
            "  padding: 0px;"
            "}"
            "QPushButton:hover { background-color: rgba(15, 23, 42, 165); }");
        m_menuBtn->move(kCardColWidth - 36, 10);
        connect(m_menuBtn, &QPushButton::clicked, this, [this]() {
            if (m_onMenu) {
                m_onMenu(m_menuBtn->mapToGlobal(QPoint(0, m_menuBtn->height() + 4)));
            }
        });

        connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
            if (m_onMenu) {
                m_onMenu(mapToGlobal(pos));
            }
        });
    }

protected:
    void enterEvent(QEnterEvent* event) override {
        m_hovered = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        m_hovered = false;
        update();
        QWidget::leaveEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRectF cardRect((width() - kNoteCoverW) * 0.5, 2.0, kNoteCoverW, kNoteCoverH - 4.0);
        constexpr qreal radius = 12.0;

        // Soft notebook drop shadow.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(15, 23, 42, m_hovered ? 34 : 20));
        p.drawRoundedRect(cardRect.translated(0.0, 4.0).adjusted(3.0, 0.0, -3.0, 0.0), radius, radius);

        QPainterPath clip;
        clip.addRoundedRect(cardRect, radius, radius);

        p.save();
        p.setClipPath(clip);
        p.fillRect(cardRect, Qt::white);
        drawCroppedPixmap(p, cardRect, m_displayPixmap);

        // Realistic subtle notebook book-spine shading when a custom cover image is set.
        if (m_hasCustomCover) {
            QLinearGradient spine(cardRect.topLeft(), QPointF(cardRect.left() + 26.0, cardRect.top()));
            spine.setColorAt(0.0, QColor(0, 0, 0, 62));
            spine.setColorAt(0.32, QColor(255, 255, 255, 72));
            spine.setColorAt(0.58, QColor(0, 0, 0, 26));
            spine.setColorAt(1.0, QColor(0, 0, 0, 0));
            p.fillRect(QRectF(cardRect.left(), cardRect.top(), 26.0, cardRect.height()), spine);
        }

        // Compact top-left pill badge (PDF / Grid / Lined / Dotted / Blank).
        const QString badge = noteBadgeText(m_summary);
        QFont badgeFont = font();
        badgeFont.setPointSizeF(7.6);
        badgeFont.setWeight(QFont::Bold);
        p.setFont(badgeFont);
        const int bw = p.fontMetrics().horizontalAdvance(badge) + 14;
        const QRectF badgeRect(cardRect.left() + 9.0, cardRect.top() + 9.0, bw, 20.0);
        p.setPen(Qt::NoPen);
        p.setBrush(m_summary.hasPdf ? QColor(220, 38, 38, 215) : QColor(15, 23, 42, 165));
        p.drawRoundedRect(badgeRect, 6.0, 6.0);
        p.setPen(Qt::white);
        p.drawText(badgeRect, Qt::AlignCenter, badge);
        p.restore();

        // Crisp card border (blue ring on hover).
        p.setBrush(Qt::NoBrush);
        p.setPen(m_hovered ? QPen(QColor("#2563EB"), 2.0) : QPen(QColor("#CBD5E1"), 1.0));
        p.drawRoundedRect(cardRect, radius, radius);

        // Title + relative date cleanly below the notebook.
        QFont titleFont = font();
        titleFont.setPointSizeF(9.5);
        titleFont.setWeight(QFont::Bold);
        p.setFont(titleFont);
        p.setPen(QColor("#0F172A"));
        const QString title = m_summary.title.isEmpty() ? "Untitled Note" : m_summary.title;
        const QString elided = p.fontMetrics().elidedText(title, Qt::ElideRight, width() - 10);
        p.drawText(QRectF(5.0, kNoteCoverH + 5.0, width() - 10.0, 20.0),
                   Qt::AlignLeft | Qt::AlignVCenter, elided);

        QFont dateFont = font();
        dateFont.setPointSizeF(8.2);
        dateFont.setWeight(QFont::Normal);
        p.setFont(dateFont);
        p.setPen(QColor("#64748B"));
        p.drawText(QRectF(5.0, kNoteCoverH + 24.0, width() - 10.0, 18.0),
                   Qt::AlignLeft | Qt::AlignVCenter, formatRelativeDate(m_summary.modifiedAt));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && !m_menuBtn->geometry().contains(event->position().toPoint())) {
            m_pressPos = event->position().toPoint();
            m_pressed = true;
            m_dragStarted = false;
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (m_pressed && !m_dragStarted && (event->buttons() & Qt::LeftButton)) {
            if ((event->position().toPoint() - m_pressPos).manhattanLength() >= 14) {
                m_dragStarted = true;
                m_pressed = false;

                auto* drag = new QDrag(this);
                auto* mime = new QMimeData();
                mime->setData(kNoteDragMime, m_summary.filePath.toUtf8());
                drag->setMimeData(mime);

                // Crisp mini floating notebook cover preview under cursor/pen!
                QPixmap ghost(92, 118);
                ghost.fill(Qt::transparent);
                {
                    QPainter gp(&ghost);
                    gp.setRenderHint(QPainter::Antialiasing, true);
                    QPainterPath path;
                    path.addRoundedRect(QRectF(2, 2, 88, 114), 10, 10);
                    gp.setClipPath(path);
                    gp.setOpacity(0.92);
                    drawCroppedPixmap(gp, QRectF(2, 2, 88, 114), m_displayPixmap);
                    gp.setClipping(false);
                    gp.setPen(QPen(QColor("#2563EB"), 2.0));
                    gp.setBrush(Qt::NoBrush);
                    gp.drawPath(path);
                }
                drag->setPixmap(ghost);
                drag->setHotSpot(QPoint(ghost.width() / 2, ghost.height() / 2));
                drag->exec(Qt::MoveAction);
                return;
            }
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (m_pressed && !m_dragStarted && event->button() == Qt::LeftButton) {
            m_pressed = false;
            const QPoint pt = event->position().toPoint();
            if (rect().contains(pt) && (pt - m_pressPos).manhattanLength() < 14 &&
                !m_menuBtn->geometry().contains(pt)) {
                if (m_onOpen) {
                    m_onOpen();
                }
                return;
            }
        }
        m_pressed = false;
        m_dragStarted = false;
        QWidget::mouseReleaseEvent(event);
    }

private:
    NoteStorage::NoteSummary m_summary;
    QPixmap m_displayPixmap;
    bool m_hasCustomCover = false;
    QPushButton* m_menuBtn = nullptr;
    QPoint m_pressPos;
    bool m_pressed = false;
    bool m_dragStarted = false;
    bool m_hovered = false;
    std::function<void()> m_onOpen;
    std::function<void(const QPoint&)> m_onMenu;
};

struct FolderCustomizeResult {
    bool accepted = false;
    QString name;
    QString symbol = "folder";
    QColor color = QColor("#2563EB");
    QImage coverImage;
};

FolderCustomizeResult runFolderDialog(QWidget* parent, const QString& windowTitle,
                                      bool askName, const QString& initialName,
                                      const QString& initialSymbol, const QColor& initialColor,
                                      const QPixmap& initialCover) {
    FolderCustomizeResult res;
    res.name = initialName;
    res.symbol = initialSymbol.isEmpty() ? QString("folder") : initialSymbol;
    res.color = initialColor.isValid() ? initialColor : QColor("#2563EB");
    res.coverImage = initialCover.isNull() ? QImage() : initialCover.toImage();

    QDialog dlg(parent);
    dlg.setWindowTitle(windowTitle);
    dlg.setMinimumWidth(380);
    auto* root = new QVBoxLayout(&dlg);
    root->setSpacing(12);

    // Top live 3D folder preview.
    auto* preview = new FolderPreviewWidget(&dlg);
    auto refreshPreview = [&]() {
        preview->setPreview(res.symbol, res.color,
                            res.coverImage.isNull() ? QPixmap() : QPixmap::fromImage(res.coverImage));
    };
    refreshPreview();
    root->addWidget(preview, 0, Qt::AlignHCenter);

    QLineEdit* nameEdit = nullptr;
    if (askName) {
        root->addWidget(new QLabel("Folder Name:", &dlg));
        nameEdit = new QLineEdit(&dlg);
        nameEdit->setPlaceholderText("e.g. Physics II, Calculus, Lectures…");
        nameEdit->setText(initialName);
        nameEdit->selectAll();
        root->addWidget(nameEdit);
    }

    // Symbol picker grid (12 crisp symbols).
    root->addWidget(new QLabel("Folder Symbol:", &dlg));
    auto* symGrid = new QGridLayout();
    symGrid->setSpacing(6);
    const QStringList symIds = Icons::folderSymbolIds();
    QList<QPushButton*> symButtons;

    auto refreshSymbolButtons = [&]() {
        for (int i = 0; i < symButtons.size(); ++i) {
            symButtons[i]->setIcon(
                Icons::makeFolderSymbolPickerIcon(symIds[i], res.color, symIds[i] == res.symbol));
        }
    };

    for (int i = 0; i < symIds.size(); ++i) {
        const QString id = symIds[i];
        auto* b = new QPushButton(&dlg);
        b->setFixedSize(40, 40);
        b->setIconSize(QSize(34, 34));
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; }");
        b->setToolTip(id);
        QObject::connect(b, &QPushButton::clicked, &dlg, [&, id]() {
            res.symbol = id;
            refreshSymbolButtons();
            refreshPreview();
        });
        symButtons.append(b);
        symGrid->addWidget(b, i / 6, i % 6);
    }
    refreshSymbolButtons();
    root->addLayout(symGrid);

    // Color swatches + Custom color picker.
    root->addWidget(new QLabel("Folder Color:", &dlg));
    auto* colorRow = new QHBoxLayout();
    colorRow->setSpacing(6);
    const QList<QColor> palette = {
        QColor("#2563EB"), QColor("#EA580C"), QColor("#059669"), QColor("#7C3AED"),
        QColor("#E11D48"), QColor("#0284C7"), QColor("#D97706"), QColor("#475569")
    };
    QList<QPushButton*> colorBtns;
    auto refreshColorButtons = [&]() {
        for (int i = 0; i < colorBtns.size(); ++i) {
            colorBtns[i]->setIcon(Icons::makeColorDotIcon(palette[i], palette[i] == res.color));
        }
    };
    for (const QColor& c : palette) {
        auto* cb = new QPushButton(&dlg);
        cb->setFixedSize(30, 30);
        cb->setIconSize(QSize(26, 26));
        cb->setCursor(Qt::PointingHandCursor);
        cb->setFocusPolicy(Qt::NoFocus);
        cb->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; }");
        QObject::connect(cb, &QPushButton::clicked, &dlg, [&, c]() {
            res.color = c;
            refreshColorButtons();
            refreshSymbolButtons();
            refreshPreview();
        });
        colorBtns.append(cb);
        colorRow->addWidget(cb);
    }
    refreshColorButtons();

    auto* customColorBtn = new QPushButton("Custom…", &dlg);
    customColorBtn->setCursor(Qt::PointingHandCursor);
    QObject::connect(customColorBtn, &QPushButton::clicked, &dlg, [&]() {
        const QColor picked = QColorDialog::getColor(res.color, &dlg, "Choose Folder Color");
        if (picked.isValid()) {
            res.color = picked;
            refreshColorButtons();
            refreshSymbolButtons();
            refreshPreview();
        }
    });
    colorRow->addWidget(customColorBtn);
    colorRow->addStretch(1);
    root->addLayout(colorRow);

    // Optional Cover Image picker row.
    root->addWidget(new QLabel("Folder Cover Image (optional):", &dlg));
    auto* coverRow = new QHBoxLayout();
    auto* pickCoverBtn = new QPushButton("Choose Cover Image…", &dlg);
    auto* clearCoverBtn = new QPushButton("Remove Cover", &dlg);
    clearCoverBtn->setEnabled(!res.coverImage.isNull());
    pickCoverBtn->setCursor(Qt::PointingHandCursor);
    clearCoverBtn->setCursor(Qt::PointingHandCursor);

    QObject::connect(pickCoverBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString imgPath = QFileDialog::getOpenFileName(
            &dlg, "Choose Folder Cover Image", QString(),
            "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)");
        if (imgPath.isEmpty()) {
            return;
        }
        QImage img(imgPath);
        if (img.isNull()) {
            QMessageBox::warning(&dlg, "Cover Image", "Could not load the selected image.");
            return;
        }
        res.coverImage = std::move(img);
        clearCoverBtn->setEnabled(true);
        refreshPreview();
    });
    QObject::connect(clearCoverBtn, &QPushButton::clicked, &dlg, [&]() {
        res.coverImage = QImage();
        clearCoverBtn->setEnabled(false);
        refreshPreview();
    });
    coverRow->addWidget(pickCoverBtn, 1);
    coverRow->addWidget(clearCoverBtn);
    root->addLayout(coverRow);

    // OK / Cancel buttons.
    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    auto* okBtn = new QPushButton(askName ? "Create Folder" : "Save Changes", &dlg);
    okBtn->setObjectName("primaryBtn");
    okBtn->setDefault(true);
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(okBtn);
    root->addLayout(btnRow);

    QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        res.accepted = true;
        if (nameEdit) {
            res.name = nameEdit->text().trimmed();
        }
    }
    return res;
}

void clearLayout(QLayout* lay) {
    if (!lay) return;
    while (QLayoutItem* item = lay->takeAt(0)) {
        if (QLayout* childLay = item->layout()) {
            clearLayout(childLay);
        }
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
}

QPixmap makeSyncBadgePixmap(NoteStorage::SyncState state) {
    constexpr int s = 18;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(s * dpr), static_cast<int>(s * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (state == NoteStorage::SyncState::SyncedGreenTick) {
        // Solid emerald green circle + crisp white checkmark (Windows OneDrive green tick!)
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#16A34A"));
        p.drawEllipse(QRectF(1.0, 1.0, s - 2.0, s - 2.0));

        p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath tick;
        tick.moveTo(5.0, 9.4);
        tick.lineTo(7.8, 12.2);
        tick.lineTo(13.2, 6.2);
        p.drawPath(tick);
    } else if (state == NoteStorage::SyncState::SyncingOrUnpinned) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#2563EB"));
        p.drawEllipse(QRectF(1.0, 1.0, s - 2.0, s - 2.0));
        p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(QRectF(4.5, 4.5, s - 9.0, s - 9.0), 30 * 16, 250 * 16);
    } else if (state == NoteStorage::SyncState::ClientNotRunning) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#D97706"));
        p.drawEllipse(QRectF(1.0, 1.0, s - 2.0, s - 2.0));
        p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(9.0, 5.2), QPointF(9.0, 10.0));
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(9.0, 12.8), 1.2, 1.2);
    } else {
        // Local only: clean muted grey circle
        p.setPen(QPen(QColor("#94A3B8"), 1.6));
        p.setBrush(QColor("#E2E8F0"));
        p.drawEllipse(QRectF(1.5, 1.5, s - 3.0, s - 3.0));
    }
    return pm;
}

} // namespace

LibraryView::LibraryView(AppSettings* settings, QWidget* parent)
    : QWidget(parent), m_settings(settings) {
    NoteStorage::ensureRootExists(m_settings->storageRoot());
    buildUi();
    connect(&m_syncPollTimer, &QTimer::timeout, this, &LibraryView::updateSyncUi);
    m_syncPollTimer.start(10000);
    refresh();
}

void LibraryView::buildUi() {
    setStyleSheet("LibraryView { background-color: #FFFFFF; }");

    auto* rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // ─── Left Sidebar (Notion Classic: Warm #F7F6F3 Studio Sidebar) ──────────
    auto* sidebar = new QFrame(this);
    sidebar->setObjectName("librarySidebar");
    sidebar->setFixedWidth(252);
    sidebar->setStyleSheet(
        "QFrame#librarySidebar {"
        "  background-color: #F7F6F3;"
        "  border-right: 1px solid #E9E8E4;"
        "}");

    auto* sideLay = new QVBoxLayout(sidebar);
    sideLay->setContentsMargins(16, 18, 16, 14);
    sideLay->setSpacing(10);

    // Brand Row: Scripta logo + title + subtitle
    auto* brandRow = new QHBoxLayout();
    brandRow->setSpacing(10);
    auto* logoBadge = new QLabel(sidebar);
    logoBadge->setFixedSize(38, 38);
    logoBadge->setAlignment(Qt::AlignCenter);
    logoBadge->setStyleSheet("background: transparent;");
    {
        QPixmap logoPm(":/app.png");
        if (!logoPm.isNull()) {
            const qreal dpr = 2.0;
            QPixmap scaled = logoPm.scaled(qRound(38 * dpr), qRound(38 * dpr),
                                           Qt::KeepAspectRatio, Qt::SmoothTransformation);
            scaled.setDevicePixelRatio(dpr);
            logoBadge->setPixmap(scaled);
        } else {
            logoBadge->setText("S");
            logoBadge->setStyleSheet(
                "background-color: #0F766E; color: #FFFFFF; border-radius: 10px; "
                "font-size: 16px; font-weight: 800;");
        }
    }
    auto* brandTextCol = new QVBoxLayout();
    brandTextCol->setContentsMargins(0, 0, 0, 0);
    brandTextCol->setSpacing(1);
    auto* brandTitle = new QLabel("Scripta", sidebar);
    brandTitle->setStyleSheet("color: #37352F; font-size: 15px; font-weight: 700; background: transparent;");
    m_brandSubLabel = new QLabel("Local Notes", sidebar);
    m_brandSubLabel->setStyleSheet("color: #787774; font-size: 11px; background: transparent;");
    brandTextCol->addWidget(brandTitle);
    brandTextCol->addWidget(m_brandSubLabel);
    brandRow->addWidget(logoBadge);
    brandRow->addLayout(brandTextCol, 1);
    sideLay->addLayout(brandRow);
    sideLay->addSpacing(6);

    const QString navBtnStyle =
        "QPushButton {"
        "  text-align: left;"
        "  padding: 7px 10px;"
        "  border-radius: 7px;"
        "  border: none;"
        "  font-size: 13px;"
        "  font-weight: 500;"
        "  color: #5F5E5B;"
        "  background: transparent;"
        "}"
        "QPushButton:hover { background-color: #EFEFED; color: #37352F; }"
        "QPushButton:checked { background-color: #EAEAE6; color: #37352F; font-weight: 600; }";

    m_allNotesBtn = new QPushButton("Home", sidebar);
    m_allNotesBtn->setCheckable(true);
    m_allNotesBtn->setChecked(true);
    m_allNotesBtn->setCursor(Qt::PointingHandCursor);
    m_allNotesBtn->setFocusPolicy(Qt::NoFocus);
    m_allNotesBtn->setStyleSheet(navBtnStyle);
    connect(m_allNotesBtn, &QPushButton::clicked, this, &LibraryView::selectAllNotes);
    sideLay->addWidget(m_allNotesBtn);

    m_recentBtn = new QPushButton("Recent", sidebar);
    m_recentBtn->setCheckable(true);
    m_recentBtn->setCursor(Qt::PointingHandCursor);
    m_recentBtn->setFocusPolicy(Qt::NoFocus);
    m_recentBtn->setStyleSheet(navBtnStyle);
    connect(m_recentBtn, &QPushButton::clicked, this, &LibraryView::selectRecent);
    sideLay->addWidget(m_recentBtn);

    m_trashBtn = new QPushButton("Trash", sidebar);
    m_trashBtn->setCheckable(true);
    m_trashBtn->setCursor(Qt::PointingHandCursor);
    m_trashBtn->setFocusPolicy(Qt::NoFocus);
    m_trashBtn->setStyleSheet(
        "QPushButton {"
        "  text-align: left;"
        "  padding: 9px 12px;"
        "  border-radius: 10px;"
        "  border: none;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "  color: #475569;"
        "  background: transparent;"
        "}"
        "QPushButton:hover { background-color: #FEF2F2; color: #B91C1C; }"
        "QPushButton:checked { background-color: #FEE2E2; color: #DC2626; font-weight: 700; }");
    connect(m_trashBtn, &QPushButton::clicked, this, &LibraryView::selectTrash);
    sideLay->addWidget(m_trashBtn);

    auto* divLine = new QFrame(sidebar);
    divLine->setFixedHeight(1);
    divLine->setStyleSheet("background-color: #E9E8E4;");
    sideLay->addWidget(divLine);

    // Folders section header
    auto* foldersRow = new QHBoxLayout();
    foldersRow->setContentsMargins(4, 2, 0, 0);
    auto* foldersLbl = new QLabel("FOLDERS", sidebar);
    foldersLbl->setStyleSheet(
        "color: #9B9A97; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; background: transparent;");
    m_newFolderBtn = new QPushButton("+ New", sidebar);
    m_newFolderBtn->setCursor(Qt::PointingHandCursor);
    m_newFolderBtn->setFocusPolicy(Qt::NoFocus);
    m_newFolderBtn->setStyleSheet(
        "QPushButton {"
        "  background: transparent;"
        "  color: #5F5E5B;"
        "  border: none;"
        "  border-radius: 6px;"
        "  padding: 2px 7px;"
        "  font-size: 12px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover { background: #EFEFED; color: #37352F; }");
    connect(m_newFolderBtn, &QPushButton::clicked, this, [this]() {
        createFolderIn(activeTargetFolder());
    });
    foldersRow->addWidget(foldersLbl);
    foldersRow->addStretch(1);
    foldersRow->addWidget(m_newFolderBtn);
    sideLay->addLayout(foldersRow);

    // Folder Tree with colored mini symbol badges + Drag-and-Drop target for notes!
    m_folderTree = new FolderDropTreeWidget(
        [this](const QString& notePath, const QString& targetFolder) {
            moveNoteToFolder(notePath, targetFolder);
        },
        sidebar);
    m_folderTree->setHeaderHidden(true);
    m_folderTree->setIndentation(16);
    m_folderTree->setIconSize(QSize(22, 22));
    m_folderTree->setAnimated(true);
    m_folderTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_folderTree->setStyleSheet(
        "QTreeWidget {"
        "  background: transparent;"
        "  border: none;"
        "  outline: none;"
        "  font-size: 13px;"
        "  color: #37352F;"
        "}"
        "QTreeWidget::item {"
        "  padding: 5px 6px;"
        "  border-radius: 6px;"
        "}"
        "QTreeWidget::item:hover { background-color: #EFEFED; }"
        "QTreeWidget::item:selected { background-color: #EAEAE6; color: #37352F; font-weight: 600; }");
    QScroller::grabGesture(m_folderTree->viewport(), QScroller::TouchGesture);

    connect(m_folderTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (!item) return;
        const QString path = item->data(0, Qt::UserRole).toString();
        if (!path.isEmpty()) {
            selectFolder(path);
        }
    });

    connect(m_folderTree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QTreeWidgetItem* item = m_folderTree->itemAt(pos);
        const QString root = QDir::cleanPath(m_settings->storageRoot());
        const QString path = item ? item->data(0, Qt::UserRole).toString() : root;
        const bool isRoot = (QDir::cleanPath(path) == root);

        QMenu menu(this);
        QAction* newSubAct = menu.addAction("New Subfolder…");
        QAction* customAct = nullptr;
        QAction* renameAct = nullptr;
        QAction* delAct = nullptr;
        if (!isRoot) {
            customAct = menu.addAction("Customize Symbol, Color & Cover…");
            renameAct = menu.addAction("Rename Folder…");
            menu.addSeparator();
            delAct = menu.addAction("Delete Folder…");
        }
        QAction* chosen = menu.exec(m_folderTree->viewport()->mapToGlobal(pos));
        if (chosen == newSubAct) {
            createFolderIn(path);
        } else if (customAct && chosen == customAct) {
            customizeFolder(path);
        } else if (renameAct && chosen == renameAct) {
            renameFolder(path);
        } else if (delAct && chosen == delAct) {
            deleteFolder(path);
        }
    });
    sideLay->addWidget(m_folderTree, 1);

    // Compact Storage & OneDrive Sync Card
    auto* storageCard = new QFrame(sidebar);
    storageCard->setObjectName("storageCard");
    storageCard->setStyleSheet(
        "QFrame#storageCard {"
        "  background-color: #FFFFFF;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 10px;"
        "}");
    auto* scLay = new QVBoxLayout(storageCard);
    scLay->setContentsMargins(10, 9, 10, 9);
    scLay->setSpacing(7);

    // Sync status row (Green tick icon + status label)
    auto* syncRow = new QHBoxLayout();
    syncRow->setContentsMargins(0, 0, 0, 0);
    syncRow->setSpacing(6);
    m_syncBadgeIcon = new QLabel(storageCard);
    m_syncBadgeIcon->setFixedSize(18, 18);
    m_syncBadgeIcon->setStyleSheet("background: transparent;");
    m_syncStatusLabel = new QLabel("Local folder only", storageCard);
    m_syncStatusLabel->setStyleSheet("color: #475569; font-size: 11px; font-weight: 700; background: transparent;");
    syncRow->addWidget(m_syncBadgeIcon);
    syncRow->addWidget(m_syncStatusLabel, 1);
    scLay->addLayout(syncRow);

    m_storagePathLabel = new QLabel(storageCard);
    m_storagePathLabel->setStyleSheet("color: #64748B; font-size: 10.5px; background: transparent;");
    scLay->addWidget(m_storagePathLabel);

    // OneDrive Sync Activation / Green-Tick button
    m_syncBtn = new QPushButton("Activate OneDrive Sync", storageCard);
    m_syncBtn->setCursor(Qt::PointingHandCursor);
    m_syncBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_syncBtn, &QPushButton::clicked, this, &LibraryView::handleSyncButtonClicked);
    scLay->addWidget(m_syncBtn);

    auto* scBtnRow = new QHBoxLayout();
    scBtnRow->setSpacing(6);
    auto* changeBtn = new QPushButton("Change…", storageCard);
    auto* openDirBtn = new QPushButton("Open", storageCard);
    const QString smallBtnStyle =
        "QPushButton {"
        "  background-color: #F7F6F3;"
        "  color: #37352F;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 6px;"
        "  padding: 4px 8px;"
        "  font-size: 11px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover { background-color: #EFEFED; border-color: #DCDAD3; }";
    for (auto* b : {changeBtn, openDirBtn}) {
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(smallBtnStyle);
    }
    changeBtn->setToolTip("Choose a local or OneDrive-synced folder to store your notes");
    openDirBtn->setToolTip("Open storage folder in Windows Explorer");
    connect(changeBtn, &QPushButton::clicked, this, &LibraryView::chooseStorageRoot);
    connect(openDirBtn, &QPushButton::clicked, this, [this]() {
        const QString root = m_settings->storageRoot();
        NoteStorage::ensureRootExists(root);
        QDesktopServices::openUrl(QUrl::fromLocalFile(root));
    });
    scBtnRow->addWidget(changeBtn, 1);
    scBtnRow->addWidget(openDirBtn);
    scLay->addLayout(scBtnRow);

    sideLay->addWidget(storageCard);
    rootLayout->addWidget(sidebar);

    // ─── Right Main Shelf Area (Notion Classic: Crisp White Workspace) ───────
    auto* mainPanel = new QWidget(this);
    mainPanel->setStyleSheet("background-color: #FFFFFF;");
    auto* mainLay = new QVBoxLayout(mainPanel);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // Whisper-thin Notion Top Breadcrumb Bar
    auto* headerBar = new QFrame(mainPanel);
    headerBar->setObjectName("libraryHeader");
    headerBar->setStyleSheet(
        "QFrame#libraryHeader {"
        "  background-color: #FFFFFF;"
        "  border-bottom: 1px solid #EFEFED;"
        "}");
    auto* hLay = new QHBoxLayout(headerBar);
    hLay->setContentsMargins(24, 13, 16, 13);
    hLay->setSpacing(10);

    m_breadcrumbHost = new QWidget(headerBar);
    m_breadcrumbHost->setStyleSheet("background: transparent;");
    m_breadcrumbLayout = new QHBoxLayout(m_breadcrumbHost);
    m_breadcrumbLayout->setContentsMargins(0, 0, 0, 0);
    m_breadcrumbLayout->setSpacing(4);
    hLay->addWidget(m_breadcrumbHost);

    m_countLabel = new QLabel("0 notes", headerBar);
    m_countLabel->setStyleSheet(
        "color: #787774; font-size: 11px; font-weight: 600; background: #F7F6F3; "
        "border: 1px solid #E9E8E4; border-radius: 8px; padding: 2px 9px;");
    hLay->addWidget(m_countLabel);

    hLay->addStretch(1);

    m_searchEdit = new QLineEdit(headerBar);
    m_searchEdit->setPlaceholderText("Search folders & notes…");
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setFixedWidth(220);
    m_searchEdit->setStyleSheet(
        "QLineEdit {"
        "  background-color: #F7F6F3;"
        "  color: #37352F;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 8px;"
        "  padding: 6px 12px;"
        "  font-size: 13px;"
        "}"
        "QLineEdit:focus { border: 1.5px solid #37352F; background-color: #FFFFFF; }");
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() {
        relayoutShelf();
    });
    hLay->addWidget(m_searchEdit);

    m_importPdfBtn = new QPushButton("Import PDF", headerBar);
    m_importPdfBtn->setCursor(Qt::PointingHandCursor);
    m_importPdfBtn->setFocusPolicy(Qt::NoFocus);
    m_importPdfBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: #F7F6F3;"
        "  color: #37352F;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 8px;"
        "  padding: 7px 13px;"
        "  font-size: 13px;"
        "  font-weight: 500;"
        "}"
        "QPushButton:hover { background-color: #EFEFED; }");
    connect(m_importPdfBtn, &QPushButton::clicked, this, [this]() {
        emit importPdfRequested(activeTargetFolder());
    });
    hLay->addWidget(m_importPdfBtn);

    m_importOneNoteBtn = new QPushButton("Import OneNote", headerBar);
    m_importOneNoteBtn->setCursor(Qt::PointingHandCursor);
    m_importOneNoteBtn->setFocusPolicy(Qt::NoFocus);
    m_importOneNoteBtn->setToolTip("Import notebooks, sections, or pages directly from Microsoft OneNote");
    m_importOneNoteBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: #F7F6F3;"
        "  color: #37352F;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 8px;"
        "  padding: 7px 13px;"
        "  font-size: 13px;"
        "  font-weight: 500;"
        "}"
        "QPushButton:hover { background-color: #EFEFED; }");
    connect(m_importOneNoteBtn, &QPushButton::clicked, this, [this]() {
        emit importOneNoteRequested(activeTargetFolder());
    });
    hLay->addWidget(m_importOneNoteBtn);

    m_newNoteBtn = new QPushButton("+ New Note", headerBar);
    m_newNoteBtn->setCursor(Qt::PointingHandCursor);
    m_newNoteBtn->setFocusPolicy(Qt::NoFocus);
    m_newNoteBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: #37352F;"
        "  color: #FFFFFF;"
        "  border: none;"
        "  border-radius: 8px;"
        "  padding: 7px 14px;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover { background-color: #2F2D28; }");
    connect(m_newNoteBtn, &QPushButton::clicked, this, [this]() {
        emit newNoteRequested(activeTargetFolder());
    });
    hLay->addWidget(m_newNoteBtn);

    m_emptyTrashBtn = new QPushButton("Empty Trash", headerBar);
    m_emptyTrashBtn->setCursor(Qt::PointingHandCursor);
    m_emptyTrashBtn->setFocusPolicy(Qt::NoFocus);
    m_emptyTrashBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: #DC2626;"
        "  color: #FFFFFF;"
        "  border: none;"
        "  border-radius: 18px;"
        "  padding: 8px 16px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "}"
        "QPushButton:hover { background-color: #B91C1C; }"
        "QPushButton:disabled { background-color: #FCA5A5; }");
    connect(m_emptyTrashBtn, &QPushButton::clicked, this, &LibraryView::handleEmptyTrash);
    m_emptyTrashBtn->hide();
    hLay->addWidget(m_emptyTrashBtn);

    m_fullscreenBtn = new QPushButton(headerBar);
    m_fullscreenBtn->setFixedSize(36, 36);
    m_fullscreenBtn->setIconSize(QSize(20, 20));
    m_fullscreenBtn->setIcon(Icons::makeFullscreenIcon(true));
    m_fullscreenBtn->setCursor(Qt::PointingHandCursor);
    m_fullscreenBtn->setFocusPolicy(Qt::NoFocus);
    m_fullscreenBtn->setToolTip("Toggle Full Screen (F11)");
    m_fullscreenBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: rgba(55, 53, 47, 195);"
        "  border: none;"
        "  border-radius: 18px;"
        "}"
        "QPushButton:hover { background-color: #37352F; }");
    connect(m_fullscreenBtn, &QPushButton::clicked, this, &LibraryView::fullScreenToggleRequested);
    hLay->addWidget(m_fullscreenBtn);

    mainLay->addWidget(headerBar);

    // Scrollable Shelf Content (Folders Section + Notebooks Section)
    m_scrollArea = new QScrollArea(mainPanel);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setStyleSheet(
        "QScrollArea { background-color: #FFFFFF; border: none; }"
        "QScrollBar:vertical { background: transparent; width: 8px; margin: 4px 2px; }"
        "QScrollBar::handle:vertical { background: #DCDAD3; border-radius: 4px; min-height: 28px; }"
        "QScrollBar::handle:vertical:hover { background: #BFBCB4; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }");
    QScroller::grabGesture(m_scrollArea->viewport(), QScroller::TouchGesture);

    m_shelfHost = new QWidget(m_scrollArea);
    m_shelfHost->setStyleSheet("background-color: #FFFFFF;");
    m_shelfLayout = new QVBoxLayout(m_shelfHost);
    m_shelfLayout->setContentsMargins(26, 22, 26, 32);
    m_shelfLayout->setSpacing(22);

    // Trash Info Banner (visible only in Trash view)
    m_trashBanner = new QLabel(
        "Items in Trash can be restored to their original folder or permanently deleted. Click any item to Restore or Delete Permanently.",
        m_shelfHost);
    m_trashBanner->setWordWrap(true);
    m_trashBanner->setStyleSheet(
        "background-color: #FEF2F2; color: #991B1B; border: 1px solid #FECACA; "
        "border-radius: 10px; padding: 10px 14px; font-size: 12.5px; font-weight: 600;");
    m_trashBanner->hide();
    m_shelfLayout->addWidget(m_trashBanner);

    // 1) Folders Shelf Section
    m_foldersSection = new QWidget(m_shelfHost);
    m_foldersSection->setStyleSheet("background: transparent;");
    auto* fSecLay = new QVBoxLayout(m_foldersSection);
    fSecLay->setContentsMargins(0, 0, 0, 0);
    fSecLay->setSpacing(12);

    auto* fHeader = new QHBoxLayout();
    auto* fLbl = new QLabel("FOLDERS", m_foldersSection);
    fLbl->setStyleSheet(
        "color: #9B9A97; font-size: 11px; font-weight: 700; letter-spacing: 0.8px; background: transparent;");
    m_foldersAddBtn = new QPushButton("+ New Folder", m_foldersSection);
    m_foldersAddBtn->setCursor(Qt::PointingHandCursor);
    m_foldersAddBtn->setFocusPolicy(Qt::NoFocus);
    m_foldersAddBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #5F5E5B; border: none; "
        "font-size: 12px; font-weight: 600; padding: 2px 6px; border-radius: 6px; }"
        "QPushButton:hover { background: #EFEFED; color: #37352F; }");
    connect(m_foldersAddBtn, &QPushButton::clicked, this, [this]() {
        createFolderIn(activeTargetFolder());
    });
    fHeader->addWidget(fLbl);
    fHeader->addStretch(1);
    fHeader->addWidget(m_foldersAddBtn);
    fSecLay->addLayout(fHeader);

    m_foldersGrid = new QGridLayout();
    m_foldersGrid->setContentsMargins(0, 0, 0, 0);
    m_foldersGrid->setHorizontalSpacing(kCardGap);
    m_foldersGrid->setVerticalSpacing(kCardGap);
    m_foldersGrid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    fSecLay->addLayout(m_foldersGrid);
    m_shelfLayout->addWidget(m_foldersSection);

    // 2) Notebooks Shelf Section
    m_notesSection = new QWidget(m_shelfHost);
    m_notesSection->setStyleSheet("background: transparent;");
    auto* nSecLay = new QVBoxLayout(m_notesSection);
    nSecLay->setContentsMargins(0, 0, 0, 0);
    nSecLay->setSpacing(12);

    m_notesSectionLabel = new QLabel("NOTEBOOKS", m_notesSection);
    m_notesSectionLabel->setStyleSheet(
        "color: #9B9A97; font-size: 11px; font-weight: 700; letter-spacing: 0.8px; background: transparent;");
    nSecLay->addWidget(m_notesSectionLabel);

    m_notesGrid = new QGridLayout();
    m_notesGrid->setContentsMargins(0, 0, 0, 0);
    m_notesGrid->setHorizontalSpacing(kCardGap);
    m_notesGrid->setVerticalSpacing(kCardGap);
    m_notesGrid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    nSecLay->addLayout(m_notesGrid);
    m_shelfLayout->addWidget(m_notesSection);

    // 3) Empty State placeholder
    m_emptyStateHost = new QWidget(m_shelfHost);
    m_emptyStateHost->setStyleSheet("background: transparent;");
    m_emptyStateHost->hide();
    m_shelfLayout->addWidget(m_emptyStateHost);

    m_shelfLayout->addStretch(1);

    m_scrollArea->setWidget(m_shelfHost);
    mainLay->addWidget(m_scrollArea, 1);

    rootLayout->addWidget(mainPanel, 1);
}

void LibraryView::setFullScreenIcon(bool isFullScreen) {
    if (!m_fullscreenBtn) return;
    m_fullscreenBtn->setIcon(Icons::makeFullscreenIcon(isFullScreen));
    m_fullscreenBtn->setToolTip(isFullScreen ? "Exit Full Screen (F11 / Esc)" : "Enter Full Screen (F11)");
}

QString LibraryView::activeTargetFolder() const {
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    if (m_filter == ViewFilter::Folder && !m_selectedFolder.isEmpty() && QDir(m_selectedFolder).exists()) {
        return QDir::cleanPath(m_selectedFolder);
    }
    return root;
}

void LibraryView::refresh() {
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    NoteStorage::ensureRootExists(root);

    const QString nativeRoot = QDir::toNativeSeparators(root);
    const QString elided = m_storagePathLabel->fontMetrics().elidedText(nativeRoot, Qt::ElideMiddle, 200);
    m_storagePathLabel->setText(elided);
    m_storagePathLabel->setToolTip(nativeRoot);

    const QString shortBrandSub = QFileInfo(root).fileName().isEmpty() ? "Local Notes" : QFileInfo(root).fileName();
    m_brandSubLabel->setText(shortBrandSub);

    if (m_filter == ViewFilter::Folder && !QDir(m_selectedFolder).exists()) {
        m_filter = ViewFilter::AllNotes;
        m_selectedFolder.clear();
    }

    m_totalNoteCount = NoteStorage::listNotes(root, true).size();
    m_allNotesBtn->setText(QString("Home   (%1)").arg(m_totalNoteCount));

    m_trashCount = NoteStorage::listTrashItems(root).size();
    m_trashBtn->setText(m_trashCount > 0 ? QString("Trash   (%1)").arg(m_trashCount) : "Trash");

    updateSyncUi();
    rebuildFolderTree();
    updateSidebarSelectionVisuals();
    reloadContent();
}

void LibraryView::rebuildFolderTree() {
    m_folderTree->blockSignals(true);
    m_folderTree->clear();

    const QString root = QDir::cleanPath(m_settings->storageRoot());
    auto* rootItem = new QTreeWidgetItem(m_folderTree, QStringList() << "My Notes");
    rootItem->setData(0, Qt::UserRole, root);
    rootItem->setIcon(0, Icons::makeFolderSidebarIcon("folder", QColor("#2563EB")));
    populateFolderSubtree(rootItem, root);
    rootItem->setExpanded(true);

    if (m_filter == ViewFilter::Folder && !m_selectedFolder.isEmpty()) {
        const QString target = QDir::cleanPath(m_selectedFolder);
        QList<QTreeWidgetItem*> stack{rootItem};
        while (!stack.isEmpty()) {
            QTreeWidgetItem* cur = stack.takeLast();
            if (QDir::cleanPath(cur->data(0, Qt::UserRole).toString()) == target) {
                m_folderTree->setCurrentItem(cur);
                break;
            }
            for (int i = 0; i < cur->childCount(); ++i) {
                stack.append(cur->child(i));
            }
        }
    }
    m_folderTree->blockSignals(false);
}

void LibraryView::populateFolderSubtree(QTreeWidgetItem* parentItem, const QString& folderPath) {
    const QStringList subs = NoteStorage::listSubfolders(folderPath);
    for (const QString& subPath : subs) {
        const NoteStorage::FolderMeta meta = NoteStorage::readFolderMeta(subPath);
        auto* child = new QTreeWidgetItem(parentItem, QStringList() << meta.name);
        child->setData(0, Qt::UserRole, QDir::cleanPath(subPath));
        child->setIcon(0, Icons::makeFolderSidebarIcon(meta.symbol, meta.color));
        populateFolderSubtree(child, subPath);
    }
}

void LibraryView::reloadContent() {
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    m_loadedFolders.clear();
    m_loadedNotes.clear();
    m_loadedTrash.clear();

    const bool inTrash = (m_filter == ViewFilter::Trash);
    m_importPdfBtn->setVisible(!inTrash);
    if (m_importOneNoteBtn) m_importOneNoteBtn->setVisible(!inTrash);
    m_newNoteBtn->setVisible(!inTrash);
    m_emptyTrashBtn->setVisible(inTrash);
    m_trashBanner->setVisible(inTrash);
    m_foldersAddBtn->setVisible(!inTrash);

    if (inTrash) {
        m_loadedTrash = NoteStorage::listTrashItems(root);
        m_trashCount = m_loadedTrash.size();
        m_trashBtn->setText(m_trashCount > 0 ? QString("Trash   (%1)").arg(m_trashCount) : "Trash");
        m_emptyTrashBtn->setEnabled(!m_loadedTrash.isEmpty());
        m_trashBanner->setVisible(!m_loadedTrash.isEmpty());
        m_notesSectionLabel->setText("TRASHED NOTEBOOKS");
    } else if (m_filter == ViewFilter::AllNotes) {
        const QStringList topSubs = NoteStorage::listSubfolders(root);
        for (const QString& sub : topSubs) {
            m_loadedFolders.append(NoteStorage::readFolderMeta(sub));
        }
        // Only show loose root-level notes on Home — notes inside folders stay inside their folders!
        m_loadedNotes = NoteStorage::listNotes(root, false);
        m_notesSectionLabel->setText("NOTEBOOKS");
    } else if (m_filter == ViewFilter::Recent) {
        m_loadedNotes = NoteStorage::listNotes(root, true);
        if (m_loadedNotes.size() > 24) {
            m_loadedNotes = m_loadedNotes.mid(0, 24);
        }
        m_notesSectionLabel->setText("RECENT NOTEBOOKS");
    } else {
        const QString target = activeTargetFolder();
        const QStringList subs = NoteStorage::listSubfolders(target);
        for (const QString& sub : subs) {
            m_loadedFolders.append(NoteStorage::readFolderMeta(sub));
        }
        m_loadedNotes = NoteStorage::listNotes(target, false);
        m_notesSectionLabel->setText("NOTEBOOKS");
    }

    rebuildBreadcrumbs();
    m_lastColumnCount = 0;
    relayoutShelf();
}

void LibraryView::rebuildBreadcrumbs() {
    clearLayout(m_breadcrumbLayout);

    auto makeCrumb = [this](const QString& text, bool active, std::function<void()> onClick) {
        auto* btn = new QPushButton(text, m_breadcrumbHost);
        btn->setCursor(active ? Qt::ArrowCursor : Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setStyleSheet(
            active
                ? "QPushButton { background: transparent; border: none; color: #37352F; "
                  "font-size: 17px; font-weight: 700; padding: 2px 4px; }"
                : "QPushButton { background: transparent; border: none; color: #787774; "
                  "font-size: 15px; font-weight: 500; padding: 2px 4px; border-radius: 6px; }"
                  "QPushButton:hover { color: #37352F; background: #EFEFED; }");
        if (!active && onClick) {
            connect(btn, &QPushButton::clicked, this, std::move(onClick));
        }
        m_breadcrumbLayout->addWidget(btn);
    };

    auto addSep = [this]() {
        auto* sep = new QLabel("›", m_breadcrumbHost);
        sep->setStyleSheet("color: #94A3B8; font-size: 17px; font-weight: 600; background: transparent;");
        m_breadcrumbLayout->addWidget(sep);
    };

    if (m_filter == ViewFilter::AllNotes) {
        makeCrumb("Home", true, nullptr);
        return;
    }
    if (m_filter == ViewFilter::Recent) {
        makeCrumb("Recent", true, nullptr);
        return;
    }
    if (m_filter == ViewFilter::Trash) {
        makeCrumb("Trash", true, nullptr);
        return;
    }

    const QString root = QDir::cleanPath(m_settings->storageRoot());
    const QString target = activeTargetFolder();
    if (target == root) {
        makeCrumb("My Notes", true, nullptr);
        return;
    }

    const QString rel = QDir(root).relativeFilePath(target);
    const QStringList segments = rel.split('/', Qt::SkipEmptyParts);
    makeCrumb("My Notes", false, [this, root]() { selectFolder(root); });

    QString accum = root;
    for (int i = 0; i < segments.size(); ++i) {
        addSep();
        accum = QDir(accum).filePath(segments[i]);
        const bool isLast = (i == segments.size() - 1);
        const QString navPath = QDir::cleanPath(accum);
        makeCrumb(segments[i], isLast, isLast ? std::function<void()>() : [this, navPath]() {
            selectFolder(navPath);
        });
    }
}

void LibraryView::updateSidebarSelectionVisuals() {
    m_allNotesBtn->setChecked(m_filter == ViewFilter::AllNotes);
    m_recentBtn->setChecked(m_filter == ViewFilter::Recent);
    m_trashBtn->setChecked(m_filter == ViewFilter::Trash);
    if (m_filter != ViewFilter::Folder) {
        m_folderTree->clearSelection();
    }
}

void LibraryView::selectAllNotes() {
    m_filter = ViewFilter::AllNotes;
    m_selectedFolder.clear();
    updateSidebarSelectionVisuals();
    reloadContent();
}

void LibraryView::selectRecent() {
    m_filter = ViewFilter::Recent;
    m_selectedFolder.clear();
    updateSidebarSelectionVisuals();
    reloadContent();
}

void LibraryView::selectTrash() {
    m_filter = ViewFilter::Trash;
    m_selectedFolder.clear();
    updateSidebarSelectionVisuals();
    reloadContent();
}

void LibraryView::selectFolder(const QString& folderPath) {
    m_filter = ViewFilter::Folder;
    m_selectedFolder = QDir::cleanPath(folderPath);
    rebuildFolderTree();
    updateSidebarSelectionVisuals();
    reloadContent();
}

void LibraryView::relayoutShelf() {
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const int availW = std::max(kCardColWidth + 48, m_scrollArea->viewport()->width() - 52);
    const int cols = std::max(1, (availW + kCardGap) / (kCardColWidth + kCardGap));
    m_lastColumnCount = cols;

    clearLayout(m_foldersGrid);
    clearLayout(m_notesGrid);

    // ─── Special Trash View layout ───────────────────────────────────────────
    if (m_filter == ViewFilter::Trash) {
        QList<NoteStorage::TrashedItem> trashFolders;
        QList<NoteStorage::TrashedItem> trashNotes;
        for (const auto& it : m_loadedTrash) {
            const QString label = it.isFolder ? it.folderMeta.name : it.noteSummary.title;
            if (!query.isEmpty() && !label.contains(query, Qt::CaseInsensitive)) {
                continue;
            }
            if (it.isFolder) {
                trashFolders.append(it);
            } else {
                trashNotes.append(it);
            }
        }

        const int totalVis = trashFolders.size() + trashNotes.size();
        m_countLabel->setText(totalVis == 1 ? "1 item" : QString("%1 items").arg(totalVis));

        auto showTrashMenu = [this](const NoteStorage::TrashedItem& item, const QPoint& globalPos) {
            QMenu menu(this);
            QAction* restoreAct = menu.addAction("Restore");
            menu.addSeparator();
            QAction* permDelAct = menu.addAction("Delete Permanently…");
            QAction* chosen = menu.exec(globalPos);
            if (chosen == restoreAct) {
                handleRestoreTrashItem(item);
            } else if (chosen == permDelAct) {
                handlePermanentDeleteTrashItem(item);
            }
        };

        m_foldersSection->setVisible(!trashFolders.isEmpty());
        for (int i = 0; i < trashFolders.size(); ++i) {
            const NoteStorage::TrashedItem item = trashFolders[i];
            auto* card = new FolderCardWidget(
                item.folderMeta,
                [showTrashMenu, item]() { showTrashMenu(item, QCursor::pos()); },
                [showTrashMenu, item](const QPoint& gp) { showTrashMenu(item, gp); },
                nullptr,
                m_foldersSection);
            m_foldersGrid->addWidget(card, i / cols, i % cols);
        }

        m_notesSection->setVisible(!trashNotes.isEmpty());
        for (int i = 0; i < trashNotes.size(); ++i) {
            const NoteStorage::TrashedItem item = trashNotes[i];
            auto* card = new NoteCardWidget(
                item.noteSummary,
                [showTrashMenu, item]() { showTrashMenu(item, QCursor::pos()); },
                [showTrashMenu, item](const QPoint& gp) { showTrashMenu(item, gp); },
                m_notesSection);
            m_notesGrid->addWidget(card, i / cols, i % cols);
        }

        if (trashFolders.isEmpty() && trashNotes.isEmpty()) {
            if (m_emptyStateHost->layout()) {
                clearLayout(m_emptyStateHost->layout());
                delete m_emptyStateHost->layout();
            }
            auto* lay = new QVBoxLayout(m_emptyStateHost);
            lay->setContentsMargins(0, 72, 0, 40);
            lay->setSpacing(10);
            lay->setAlignment(Qt::AlignCenter);
            auto* title = new QLabel(
                query.isEmpty() ? "Trash is empty" : "No trashed items match your search",
                m_emptyStateHost);
            title->setStyleSheet("color: #1E293B; font-size: 17px; font-weight: 800; background: transparent;");
            title->setAlignment(Qt::AlignCenter);
            lay->addWidget(title);
            auto* sub = new QLabel(
                "Deleted folders and notes appear here so you can restore them or permanently delete them.",
                m_emptyStateHost);
            sub->setStyleSheet("color: #64748B; font-size: 13px; background: transparent;");
            sub->setAlignment(Qt::AlignCenter);
            lay->addWidget(sub);
            m_emptyStateHost->show();
        } else {
            m_emptyStateHost->hide();
        }
        return;
    }

    QList<NoteStorage::FolderMeta> visFolders;
    for (const auto& f : m_loadedFolders) {
        if (query.isEmpty() || f.name.contains(query, Qt::CaseInsensitive)) {
            visFolders.append(f);
        }
    }

    QList<NoteStorage::NoteSummary> visNotes;
    if (m_filter == ViewFilter::AllNotes && !query.isEmpty()) {
        // Searching from Home searches recursively across all folders so nested notes are always findable!
        const QString root = QDir::cleanPath(m_settings->storageRoot());
        const QList<NoteStorage::NoteSummary> allNotes = NoteStorage::listNotes(root, true);
        for (const auto& n : allNotes) {
            if (n.title.contains(query, Qt::CaseInsensitive)) {
                visNotes.append(n);
            }
        }
    } else {
        for (const auto& n : m_loadedNotes) {
            if (query.isEmpty() || n.title.contains(query, Qt::CaseInsensitive)) {
                visNotes.append(n);
            }
        }
    }

    // Update header count pill cleanly.
    QStringList countParts;
    if (!visFolders.isEmpty()) {
        countParts << (visFolders.size() == 1 ? "1 folder"
                                              : QString("%1 folders").arg(visFolders.size()));
    }
    if (!visNotes.isEmpty() || visFolders.isEmpty()) {
        countParts << (visNotes.size() == 1 ? "1 note" : QString("%1 notes").arg(visNotes.size()));
    }
    m_countLabel->setText(countParts.join(" · "));

    // Populate Folder Cards section
    const bool showFolders = !visFolders.isEmpty();
    m_foldersSection->setVisible(showFolders);
    for (int i = 0; i < visFolders.size(); ++i) {
        const NoteStorage::FolderMeta meta = visFolders[i];
        auto* card = new FolderCardWidget(
            meta,
            [this, path = meta.folderPath]() {
                selectFolder(path);
            },
            [this, meta](const QPoint& globalPos) {
                QMenu menu(this);
                QAction* openAct = menu.addAction("Open Folder");
                QAction* customAct = menu.addAction("Customize Symbol, Color & Cover…");
                QAction* coverAct = menu.addAction("Set Cover Image…");
                QAction* clearCoverAct = nullptr;
                if (!meta.coverImage.isNull()) {
                    clearCoverAct = menu.addAction("Remove Cover Image");
                }
                menu.addSeparator();
                QAction* subAct = menu.addAction("New Subfolder…");
                QAction* renameAct = menu.addAction("Rename Folder…");
                menu.addSeparator();
                QAction* delAct = menu.addAction("Delete Folder…");

                QAction* chosen = menu.exec(globalPos);
                if (chosen == openAct) {
                    selectFolder(meta.folderPath);
                } else if (chosen == customAct) {
                    customizeFolder(meta.folderPath);
                } else if (chosen == coverAct) {
                    setFolderCoverImage(meta.folderPath);
                } else if (clearCoverAct && chosen == clearCoverAct) {
                    clearFolderCoverImage(meta.folderPath);
                } else if (chosen == subAct) {
                    createFolderIn(meta.folderPath);
                } else if (chosen == renameAct) {
                    renameFolder(meta.folderPath);
                } else if (chosen == delAct) {
                    deleteFolder(meta.folderPath);
                }
            },
            [this, targetFolder = meta.folderPath](const QString& notePath) {
                moveNoteToFolder(notePath, targetFolder);
            },
            m_foldersSection);
        m_foldersGrid->addWidget(card, i / cols, i % cols);
    }

    // Populate Notebook Cards section
    const bool showNotes = !visNotes.isEmpty();
    m_notesSection->setVisible(showNotes);
    for (int i = 0; i < visNotes.size(); ++i) {
        const NoteStorage::NoteSummary summary = visNotes[i];
        auto* card = new NoteCardWidget(
            summary,
            [this, path = summary.filePath]() {
                emit openNoteRequested(path);
            },
            [this, summary](const QPoint& globalPos) {
                QMenu menu(this);
                QAction* openAct = menu.addAction("Open");
                QAction* coverAct = menu.addAction("Change Cover…");
                QAction* clearCoverAct = nullptr;
                if (!summary.coverImage.isNull()) {
                    clearCoverAct = menu.addAction("Remove Cover Image");
                }
                menu.addSeparator();
                QAction* renameAct = menu.addAction("Rename…");
                QAction* moveAct = menu.addAction("Move to Folder…");
                menu.addSeparator();
                QAction* delAct = menu.addAction("Delete…");

                QAction* chosen = menu.exec(globalPos);
                if (chosen == openAct) {
                    emit openNoteRequested(summary.filePath);
                } else if (chosen == coverAct) {
                    handleSetNoteCover(summary);
                } else if (clearCoverAct && chosen == clearCoverAct) {
                    handleClearNoteCover(summary);
                } else if (chosen == renameAct) {
                    handleRenameNote(summary);
                } else if (chosen == moveAct) {
                    handleMoveNote(summary);
                } else if (chosen == delAct) {
                    handleDeleteNote(summary);
                }
            },
            m_notesSection);
        m_notesGrid->addWidget(card, i / cols, i % cols);
    }

    // Empty state when neither folders nor notes match
    if (!showFolders && !showNotes) {
        if (m_emptyStateHost->layout()) {
            clearLayout(m_emptyStateHost->layout());
            delete m_emptyStateHost->layout();
        }
        auto* lay = new QVBoxLayout(m_emptyStateHost);
        lay->setContentsMargins(0, 72, 0, 40);
        lay->setSpacing(10);
        lay->setAlignment(Qt::AlignCenter);

        auto* title = new QLabel(
            query.isEmpty() ? "Your shelf is empty" : "No folders or notes match your search",
            m_emptyStateHost);
        title->setStyleSheet("color: #1E293B; font-size: 17px; font-weight: 800; background: transparent;");
        title->setAlignment(Qt::AlignCenter);
        lay->addWidget(title);

        auto* sub = new QLabel(
            query.isEmpty()
                ? "Create a new notebook, organize with custom folders, or import a PDF."
                : "Try a different keyword or switch back to Home.",
            m_emptyStateHost);
        sub->setStyleSheet("color: #64748B; font-size: 13px; background: transparent;");
        sub->setAlignment(Qt::AlignCenter);
        lay->addWidget(sub);

        if (query.isEmpty()) {
            auto* btnRow = new QHBoxLayout();
            btnRow->setSpacing(10);
            btnRow->setAlignment(Qt::AlignCenter);

            auto* createNoteBtn = new QPushButton("+ New Note", m_emptyStateHost);
            createNoteBtn->setCursor(Qt::PointingHandCursor);
            createNoteBtn->setStyleSheet(
                "QPushButton { background: #2563EB; color: #FFFFFF; border: none; "
                "border-radius: 18px; padding: 9px 18px; font-size: 13px; font-weight: 700; }"
                "QPushButton:hover { background: #1D4ED8; }");
            connect(createNoteBtn, &QPushButton::clicked, this, [this]() {
                emit newNoteRequested(activeTargetFolder());
            });

            auto* createFolderBtn = new QPushButton("+ New Folder", m_emptyStateHost);
            createFolderBtn->setCursor(Qt::PointingHandCursor);
            createFolderBtn->setStyleSheet(
                "QPushButton { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
                "border-radius: 18px; padding: 9px 16px; font-size: 13px; font-weight: 600; }"
                "QPushButton:hover { background: #F1F5F9; }");
            connect(createFolderBtn, &QPushButton::clicked, this, [this]() {
                createFolderIn(activeTargetFolder());
            });

            auto* pdfBtn = new QPushButton("Import PDF", m_emptyStateHost);
            pdfBtn->setCursor(Qt::PointingHandCursor);
            pdfBtn->setStyleSheet(
                "QPushButton { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
                "border-radius: 18px; padding: 9px 16px; font-size: 13px; font-weight: 600; }"
                "QPushButton:hover { background: #F1F5F9; }");
            connect(pdfBtn, &QPushButton::clicked, this, [this]() {
                emit importPdfRequested(activeTargetFolder());
            });

            btnRow->addWidget(createNoteBtn);
            btnRow->addWidget(createFolderBtn);
            btnRow->addWidget(pdfBtn);
            lay->addSpacing(8);
            lay->addLayout(btnRow);
        }
        m_emptyStateHost->show();
    } else {
        m_emptyStateHost->hide();
    }
}

void LibraryView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (m_scrollArea && (!m_loadedFolders.isEmpty() || !m_loadedNotes.isEmpty() || !m_loadedTrash.isEmpty())) {
        const int availW = std::max(kCardColWidth + 48, m_scrollArea->viewport()->width() - 52);
        const int cols = std::max(1, (availW + kCardGap) / (kCardColWidth + kCardGap));
        if (cols != m_lastColumnCount) {
            relayoutShelf();
        }
    }
}

void LibraryView::createFolderIn(const QString& parentFolder) {
    const FolderCustomizeResult res = runFolderDialog(
        this,
        QString("New Folder in \"%1\"").arg(relativeFolderLabel(parentFolder)),
        true, QString(), "folder", QColor("#2563EB"), QPixmap());
    if (!res.accepted) {
        return;
    }
    const QString rawName = res.name.trimmed().isEmpty() ? QString("New Folder") : res.name;
    const QString cleanName = NoteStorage::sanitizeFileName(rawName);
    if (cleanName.isEmpty()) {
        return;
    }
    const QString newPath = QDir(parentFolder).filePath(cleanName);
    if (QDir(newPath).exists()) {
        QMessageBox::information(this, "New Folder", "A folder with that name already exists here.");
        return;
    }
    if (!QDir().mkpath(newPath)) {
        QMessageBox::warning(this, "New Folder", "Could not create the folder on disk.");
        return;
    }
    NoteStorage::saveFolderMeta(newPath, res.symbol, res.color, res.coverImage);
    refresh();
}

void LibraryView::customizeFolder(const QString& folderPath) {
    const NoteStorage::FolderMeta meta = NoteStorage::readFolderMeta(folderPath);
    const FolderCustomizeResult res = runFolderDialog(
        this,
        QString("Customize \"%1\"").arg(meta.name),
        false, meta.name, meta.symbol, meta.color, meta.coverImage);
    if (!res.accepted) {
        return;
    }
    NoteStorage::saveFolderMeta(folderPath, res.symbol, res.color, res.coverImage);
    refresh();
}

void LibraryView::setFolderCoverImage(const QString& folderPath) {
    const QString imgPath = QFileDialog::getOpenFileName(
        this, "Choose Folder Cover Image", QString(),
        "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)");
    if (imgPath.isEmpty()) {
        return;
    }
    QImage img(imgPath);
    if (img.isNull()) {
        QMessageBox::warning(this, "Folder Cover", "Could not load the selected image file.");
        return;
    }
    const NoteStorage::FolderMeta meta = NoteStorage::readFolderMeta(folderPath);
    NoteStorage::saveFolderMeta(folderPath, meta.symbol, meta.color, img);
    refresh();
}

void LibraryView::clearFolderCoverImage(const QString& folderPath) {
    const NoteStorage::FolderMeta meta = NoteStorage::readFolderMeta(folderPath);
    NoteStorage::saveFolderMeta(folderPath, meta.symbol, meta.color, QImage());
    refresh();
}

void LibraryView::renameFolder(const QString& folderPath) {
    const QFileInfo fi(folderPath);
    bool ok = false;
    const QString newName = QInputDialog::getText(
        this, "Rename Folder", "New folder name:",
        QLineEdit::Normal, fi.fileName(), &ok);
    if (!ok) {
        return;
    }
    const QString cleanName = NoteStorage::sanitizeFileName(newName);
    if (cleanName.isEmpty() || cleanName == fi.fileName()) {
        return;
    }
    const QString newPath = QDir(fi.absolutePath()).filePath(cleanName);
    if (QDir(newPath).exists()) {
        QMessageBox::warning(this, "Rename Folder", "A folder with that name already exists.");
        return;
    }
    if (!QDir().rename(folderPath, newPath)) {
        QMessageBox::warning(this, "Rename Folder", "Could not rename the folder.");
        return;
    }
    if (QDir::cleanPath(m_selectedFolder) == QDir::cleanPath(folderPath)) {
        m_selectedFolder = QDir::cleanPath(newPath);
    }
    refresh();
}

void LibraryView::deleteFolder(const QString& folderPath) {
    const QString name = QFileInfo(folderPath).fileName();
    const auto ans = QMessageBox::question(
        this, "Move Folder to Trash",
        QString("Move folder \"%1\" and all notes inside it to Trash?\n\nYou can restore or permanently delete it from Trash in the sidebar.").arg(name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }
    QString err;
    if (!NoteStorage::moveFolderToAppTrash(m_settings->storageRoot(), folderPath, &err)) {
        QMessageBox::warning(
            this, "Delete Folder",
            err.isEmpty()
                ? "Could not move the folder to Trash."
                : QString("Could not move the folder to Trash:\n%1").arg(err));
        return;
    }
    if (m_filter == ViewFilter::Folder &&
        QDir::cleanPath(m_selectedFolder).startsWith(QDir::cleanPath(folderPath))) {
        m_filter = ViewFilter::AllNotes;
        m_selectedFolder.clear();
    }
    refresh();
}

void LibraryView::handleRestoreTrashItem(const NoteStorage::TrashedItem& item) {
    QString err;
    if (!NoteStorage::restoreTrashItem(m_settings->storageRoot(), item, &err)) {
        QMessageBox::warning(
            this, "Restore",
            err.isEmpty() ? "Could not restore the item from Trash."
                          : QString("Could not restore the item:\n%1").arg(err));
        return;
    }
    refresh();
}

void LibraryView::handlePermanentDeleteTrashItem(const NoteStorage::TrashedItem& item) {
    const QString label = item.isFolder ? item.folderMeta.name : item.noteSummary.title;
    const auto ans = QMessageBox::question(
        this, "Delete Permanently",
        QString("Permanently delete \"%1\"?\n\nThis cannot be undone.").arg(label),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }
    QString err;
    if (!NoteStorage::permanentlyDeleteTrashItem(item, &err)) {
        QMessageBox::warning(
            this, "Delete Permanently",
            err.isEmpty() ? "Could not permanently delete the item."
                          : QString("Could not permanently delete the item:\n%1").arg(err));
        return;
    }
    refresh();
}

void LibraryView::handleEmptyTrash() {
    if (m_loadedTrash.isEmpty()) {
        return;
    }
    const auto ans = QMessageBox::question(
        this, "Empty Trash",
        QString("Permanently delete all %1 item%2 in Trash?\n\nThis cannot be undone.")
            .arg(m_loadedTrash.size())
            .arg(m_loadedTrash.size() == 1 ? "" : "s"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }
    QString err;
    if (!NoteStorage::emptyAppTrash(m_settings->storageRoot(), &err)) {
        QMessageBox::warning(
            this, "Empty Trash",
            err.isEmpty() ? "Could not empty Trash completely."
                          : QString("Could not empty Trash completely:\n%1").arg(err));
    }
    refresh();
}

void LibraryView::chooseStorageRoot() {
    const QString current = m_settings->storageRoot();
    const QString picked = QFileDialog::getExistingDirectory(
        this, "Choose Notes Storage Folder (OneDrive, Google Drive, Dropbox, or Local)", current);
    if (picked.isEmpty()) {
        return;
    }
    const auto prov = NoteStorage::detectProviderForPath(picked);
    if (prov == NoteStorage::CloudProvider::None) {
        m_settings->setLocalFallbackRoot(picked);
        m_settings->setOneDriveSyncEnabled(false);
    } else if (m_settings->oneDriveSyncEnabled()) {
        NoteStorage::pinPathForCloudSync(picked, true);
    }
    m_settings->setStorageRoot(picked);
    NoteStorage::ensureRootExists(picked);
    m_filter = ViewFilter::AllNotes;
    m_selectedFolder.clear();
    refresh();
    emit storageRootChanged(picked);
}

void LibraryView::updateSyncUi() {
    if (!m_syncBtn || !m_syncBadgeIcon || !m_syncStatusLabel) {
        return;
    }
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    const bool syncOn = m_settings->oneDriveSyncEnabled();
    const NoteStorage::CloudSyncStatus st = NoteStorage::inspectCloudSyncStatus(root, syncOn);

    m_syncBadgeIcon->setPixmap(makeSyncBadgePixmap(st.state));
    m_syncStatusLabel->setText(st.statusText);

    if (st.state == NoteStorage::SyncState::SyncedGreenTick) {
        m_syncStatusLabel->setStyleSheet(
            "color: #15803D; font-size: 11px; font-weight: 700; background: transparent;");
        m_syncBtn->setText(QString("✓ %1 Sync Active").arg(st.providerName));
        m_syncBtn->setToolTip(
            QString("Notes are synced with %1 and pinned locally (green tick).\nClick for cloud sync options.")
                .arg(st.providerName));
        m_syncBtn->setStyleSheet(
            "QPushButton {"
            "  background-color: #16A34A;"
            "  color: #FFFFFF;"
            "  border: none;"
            "  border-radius: 8px;"
            "  padding: 6px 8px;"
            "  font-size: 11.5px;"
            "  font-weight: 700;"
            "}"
            "QPushButton:hover { background-color: #15803D; }");
    } else if (st.state == NoteStorage::SyncState::ClientNotRunning) {
        m_syncStatusLabel->setStyleSheet(
            "color: #B45309; font-size: 11px; font-weight: 700; background: transparent;");
        m_syncBtn->setText(QString("%1 Paused — Retry").arg(st.providerName));
        m_syncBtn->setToolTip(
            QString("Folder is inside %1, but the desktop sync app is not running.").arg(st.providerName));
        m_syncBtn->setStyleSheet(
            "QPushButton {"
            "  background-color: #FEF3C7;"
            "  color: #92400E;"
            "  border: 1px solid #F59E0B;"
            "  border-radius: 8px;"
            "  padding: 6px 8px;"
            "  font-size: 11.5px;"
            "  font-weight: 700;"
            "}"
            "QPushButton:hover { background-color: #FDE68A; }");
    } else if (st.state == NoteStorage::SyncState::SyncingOrUnpinned) {
        m_syncStatusLabel->setStyleSheet(
            "color: #1D4ED8; font-size: 11px; font-weight: 700; background: transparent;");
        m_syncBtn->setText("Pin & Sync Now");
        m_syncBtn->setStyleSheet(
            "QPushButton {"
            "  background-color: #2563EB;"
            "  color: #FFFFFF;"
            "  border: none;"
            "  border-radius: 8px;"
            "  padding: 6px 8px;"
            "  font-size: 11.5px;"
            "  font-weight: 700;"
            "}"
            "QPushButton:hover { background-color: #1D4ED8; }");
    } else {
        m_syncStatusLabel->setStyleSheet(
            "color: #64748B; font-size: 11px; font-weight: 700; background: transparent;");
        m_syncBtn->setText(st.insideCloudDrive
                               ? QString("Activate %1 Sync").arg(st.providerName)
                               : "Activate Cloud Sync");
        m_syncBtn->setToolTip(
            "Sync your notes online via OneDrive, Google Drive, Dropbox, iCloud, or any cloud folder.");
        m_syncBtn->setStyleSheet(
            "QPushButton {"
            "  background-color: #EFF6FF;"
            "  color: #1D4ED8;"
            "  border: 1px solid #93C5FD;"
            "  border-radius: 8px;"
            "  padding: 6px 8px;"
            "  font-size: 11.5px;"
            "  font-weight: 700;"
            "}"
            "QPushButton:hover { background-color: #DBEAFE; border-color: #2563EB; }");
    }
}

void LibraryView::handleSyncButtonClicked() {
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    const bool syncOn = m_settings->oneDriveSyncEnabled();
    const NoteStorage::CloudSyncStatus st = NoteStorage::inspectCloudSyncStatus(root, syncOn);

    auto switchToCloudTarget = [&](const QString& targetFolder, const QString& label) {
        if (QDir::cleanPath(root).compare(QDir::cleanPath(targetFolder), Qt::CaseInsensitive) != 0) {
            if (NoteStorage::detectProviderForPath(root) == NoteStorage::CloudProvider::None) {
                m_settings->setLocalFallbackRoot(root);
            }
            const auto ans = QMessageBox::question(
                this, QString("Sync with %1").arg(label),
                QString("Sync your notes online using:\n\n%1\n\n"
                        "Copy existing notes from your current folder into %2 and pin them for offline + online sync?")
                    .arg(QDir::toNativeSeparators(targetFolder), label),
                QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
            if (ans == QMessageBox::Cancel) {
                return;
            }
            NoteStorage::ensureRootExists(targetFolder);
            if (ans == QMessageBox::Yes) {
                NoteStorage::copyNotesTree(root, targetFolder);
            }
            m_settings->setStorageRoot(targetFolder);
        }
        NoteStorage::pinPathForCloudSync(targetFolder, true);
        m_settings->setOneDriveSyncEnabled(true);
        m_filter = ViewFilter::AllNotes;
        m_selectedFolder.clear();
        refresh();
        emit storageRootChanged(targetFolder);
    };

    auto openProviderPickerDialog = [&]() {
        const QList<NoteStorage::DetectedCloudDrive> drives = NoteStorage::detectCloudDrives();
        QDialog dlg(this);
        dlg.setWindowTitle("Cloud Synchronization");
        dlg.setMinimumWidth(400);
        auto* lay = new QVBoxLayout(&dlg);
        lay->setSpacing(10);

        auto* intro = new QLabel(
            "Choose a cloud drive to synchronize your notes & folders online.\n"
            "Files are kept pinned locally (green tick) so you can also write offline.",
            &dlg);
        intro->setWordWrap(true);
        intro->setStyleSheet("color: #475569; font-size: 12px;");
        lay->addWidget(intro);

        QString chosenPath;
        QString chosenLabel;

        if (!drives.isEmpty()) {
            auto* detLbl = new QLabel("DETECTED ON THIS PC", &dlg);
            detLbl->setStyleSheet("color: #94A3B8; font-size: 10.5px; font-weight: 700; letter-spacing: 0.6px;");
            lay->addWidget(detLbl);

            for (const auto& drv : drives) {
                const QString target = QDir(drv.rootPath).filePath("Scripta");
                auto* btn = new QPushButton(&dlg);
                btn->setCursor(Qt::PointingHandCursor);
                const QString stateTag = drv.running ? "Running ✓" : "App not running";
                btn->setText(QString("%1  —  %2\n%3")
                                 .arg(drv.name, stateTag, QDir::toNativeSeparators(target)));
                btn->setStyleSheet(
                    "QPushButton {"
                    "  text-align: left;"
                    "  background: #F8FAFC;"
                    "  color: #0F172A;"
                    "  border: 1px solid #CBD5E1;"
                    "  border-radius: 10px;"
                    "  padding: 10px 12px;"
                    "  font-size: 12.5px;"
                    "  font-weight: 600;"
                    "}"
                    "QPushButton:hover { background: #EFF6FF; border-color: #2563EB; }");
                connect(btn, &QPushButton::clicked, &dlg, [&, target, name = drv.name]() {
                    chosenPath = target;
                    chosenLabel = name;
                    dlg.accept();
                });
                lay->addWidget(btn);
            }
        } else {
            auto* noneLbl = new QLabel(
                "No OneDrive, Google Drive, Dropbox, or iCloud Desktop folder was detected automatically.\n"
                "Install the desktop app (Google Drive for Desktop, Dropbox, OneDrive) or pick any synced folder below.",
                &dlg);
            noneLbl->setWordWrap(true);
            noneLbl->setStyleSheet(
                "background: #FEF3C7; color: #92400E; border: 1px solid #FDE68A; "
                "border-radius: 8px; padding: 9px; font-size: 12px;");
            lay->addWidget(noneLbl);
        }

        auto* customBtn = new QPushButton("Choose Custom Cloud Folder… (Google Drive / Dropbox / MEGA / Nextcloud)", &dlg);
        customBtn->setCursor(Qt::PointingHandCursor);
        customBtn->setStyleSheet(
            "QPushButton {"
            "  background: #FFFFFF; color: #1D4ED8; border: 1px solid #93C5FD; "
            "  border-radius: 10px; padding: 9px 12px; font-size: 12px; font-weight: 700;"
            "}"
            "QPushButton:hover { background: #EFF6FF; }");
        connect(customBtn, &QPushButton::clicked, &dlg, [&]() {
            const QString picked = QFileDialog::getExistingDirectory(
                &dlg, "Select Your Cloud Synced Folder", QDir::homePath());
            if (!picked.isEmpty()) {
                chosenPath = QDir::cleanPath(picked);
                const auto p = NoteStorage::detectProviderForPath(chosenPath);
                chosenLabel = (p == NoteStorage::CloudProvider::None)
                                  ? QString("Cloud Folder")
                                  : NoteStorage::cloudProviderName(p);
                dlg.accept();
            }
        });
        lay->addWidget(customBtn);

        auto* cancelRow = new QHBoxLayout();
        auto* cancelBtn = new QPushButton("Cancel", &dlg);
        cancelRow->addStretch(1);
        cancelRow->addWidget(cancelBtn);
        lay->addLayout(cancelRow);
        connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

        if (dlg.exec() == QDialog::Accepted && !chosenPath.isEmpty()) {
            switchToCloudTarget(chosenPath, chosenLabel);
        }
    };

    // If sync is already active, show quick actions menu (including switching cloud provider!)
    if (syncOn) {
        QMenu menu(this);
        QAction* pinNowAct = menu.addAction(
            QString("✓ Sync & Pin All Notes Now (%1)").arg(st.providerName));
        QAction* switchAct = menu.addAction("Switch Cloud Provider… (OneDrive / Google Drive / Dropbox)");
        QAction* openAct = menu.addAction("Open Cloud Folder in Explorer");
        menu.addSeparator();
        QAction* pauseAct = menu.addAction("Disable Sync");
        QAction* localAct = nullptr;
        const QString localFb = m_settings->localFallbackRoot();
        if (!localFb.isEmpty() && NoteStorage::detectProviderForPath(localFb) == NoteStorage::CloudProvider::None) {
            localAct = menu.addAction("Switch Back to Local Folder");
        }

        QAction* chosen = menu.exec(m_syncBtn->mapToGlobal(QPoint(0, -10)));
        if (chosen == pinNowAct) {
            NoteStorage::pinPathForCloudSync(root, true);
            updateSyncUi();
        } else if (chosen == switchAct) {
            openProviderPickerDialog();
        } else if (chosen == openAct) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(root));
        } else if (chosen == pauseAct) {
            m_settings->setOneDriveSyncEnabled(false);
            updateSyncUi();
        } else if (localAct && chosen == localAct) {
            m_settings->setOneDriveSyncEnabled(false);
            m_settings->setStorageRoot(localFb);
            m_filter = ViewFilter::AllNotes;
            m_selectedFolder.clear();
            refresh();
            emit storageRootChanged(localFb);
        }
        return;
    }

    // If current folder is ALREADY inside a detected cloud drive, activate immediately with green tick!
    if (st.insideCloudDrive) {
        m_settings->setOneDriveSyncEnabled(true);
        NoteStorage::pinPathForCloudSync(root, true);
        updateSyncUi();
        if (!NoteStorage::isCloudClientRunning(st.provider)) {
            QMessageBox::information(
                this, QString("%1 Sync Activated").arg(st.providerName),
                QString("Your folder has been pinned for %1 sync, but %1 does not appear to be running right now.\n\n"
                        "Start the %1 desktop app so files sync online and display the green checkmark.")
                    .arg(st.providerName));
        }
        return;
    }

    // Otherwise open the multi-cloud provider picker (OneDrive, Google Drive, Dropbox, iCloud, Custom)!
    openProviderPickerDialog();
}

void LibraryView::moveNoteToFolder(const QString& notePath, const QString& targetFolder) {
    const QFileInfo fi(notePath);
    if (!fi.exists()) {
        return;
    }
    if (QDir::cleanPath(fi.absolutePath()).compare(QDir::cleanPath(targetFolder), Qt::CaseInsensitive) == 0) {
        return; // Already inside this folder
    }
    QString outPath;
    if (!NoteStorage::moveNote(notePath, targetFolder, outPath)) {
        QMessageBox::warning(this, "Move Note", "Could not move the note into the selected folder.");
        return;
    }
    refresh();
}

void LibraryView::handleSetNoteCover(const NoteStorage::NoteSummary& summary) {
    QImage chosenCover;
    const QImage curCover = summary.coverImage.isNull() ? QImage() : summary.coverImage.toImage();
    if (!pickNoteCoverDialog(this, summary.title, curCover, chosenCover)) {
        return;
    }
    if (!NoteStorage::setNoteCover(summary.filePath, chosenCover)) {
        QMessageBox::warning(this, "Note Cover", "Could not save the cover image into the note file.");
        return;
    }
    reloadContent();
}

void LibraryView::handleClearNoteCover(const NoteStorage::NoteSummary& summary) {
    if (!NoteStorage::setNoteCover(summary.filePath, QImage())) {
        QMessageBox::warning(this, "Note Cover", "Could not remove the cover image.");
        return;
    }
    reloadContent();
}

void LibraryView::handleRenameNote(const NoteStorage::NoteSummary& summary) {
    bool ok = false;
    const QString newTitle = QInputDialog::getText(
        this, "Rename Note", "Note title:",
        QLineEdit::Normal, summary.title, &ok);
    if (!ok || newTitle.trimmed().isEmpty() || newTitle.trimmed() == summary.title) {
        return;
    }
    QString outPath;
    if (!NoteStorage::renameNote(summary.filePath, newTitle.trimmed(), outPath)) {
        QMessageBox::warning(this, "Rename Note", "Could not rename the note file.");
        return;
    }
    reloadContent();
}

void LibraryView::handleMoveNote(const NoteStorage::NoteSummary& summary) {
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    const QStringList folders = collectAllFolderPaths(root);

    QDialog dlg(this);
    dlg.setWindowTitle("Move Note to Folder");
    dlg.setMinimumWidth(320);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setSpacing(10);

    lay->addWidget(new QLabel(QString("Move \"%1\" to:").arg(summary.title), &dlg));

    auto* combo = new QComboBox(&dlg);
    int currentIdx = 0;
    for (int i = 0; i < folders.size(); ++i) {
        combo->addItem(relativeFolderLabel(folders[i]), folders[i]);
        if (QDir::cleanPath(folders[i]) == QDir::cleanPath(summary.folderPath)) {
            currentIdx = i;
        }
    }
    combo->setCurrentIndex(currentIdx);
    lay->addWidget(combo);

    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    auto* moveBtn = new QPushButton("Move", &dlg);
    moveBtn->setObjectName("primaryBtn");
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(moveBtn);
    lay->addLayout(btnRow);

    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(moveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    const QString targetFolder = combo->currentData().toString();
    if (QDir::cleanPath(targetFolder) == QDir::cleanPath(summary.folderPath)) {
        return;
    }
    QString outPath;
    if (!NoteStorage::moveNote(summary.filePath, targetFolder, outPath)) {
        QMessageBox::warning(this, "Move Note", "Could not move the note to the selected folder.");
        return;
    }
    refresh();
}

void LibraryView::handleDeleteNote(const NoteStorage::NoteSummary& summary) {
    const auto ans = QMessageBox::question(
        this, "Move Note to Trash",
        QString("Move \"%1\" to Trash?\n\nYou can restore or permanently delete it from Trash in the sidebar.").arg(summary.title),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }
    QString err;
    if (!NoteStorage::moveNoteToAppTrash(m_settings->storageRoot(), summary.filePath, &err)) {
        QMessageBox::warning(
            this, "Delete Note",
            err.isEmpty()
                ? "Could not move the note to Trash."
                : QString("Could not move the note to Trash:\n%1").arg(err));
        return;
    }
    refresh();
}

QStringList LibraryView::collectAllFolderPaths(const QString& root) const {
    QStringList out;
    out.append(QDir::cleanPath(root));
    std::function<void(const QString&)> walk = [&](const QString& dir) {
        const QStringList subs = NoteStorage::listSubfolders(dir);
        for (const QString& sub : subs) {
            out.append(QDir::cleanPath(sub));
            walk(sub);
        }
    };
    walk(root);
    return out;
}

QString LibraryView::relativeFolderLabel(const QString& folderPath) const {
    const QString root = QDir::cleanPath(m_settings->storageRoot());
    const QString clean = QDir::cleanPath(folderPath);
    if (clean == root) {
        return "My Notes";
    }
    const QString rel = QDir(root).relativeFilePath(clean);
    if (rel.startsWith("..")) {
        return QFileInfo(clean).fileName();
    }
    return QString("My Notes / %1").arg(QString(rel).replace('/', " / "));
}
