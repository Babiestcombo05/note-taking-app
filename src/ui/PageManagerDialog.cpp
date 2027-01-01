#include "ui/PageManagerDialog.h"
#include "canvas/Canvas.h"

#include <QColorDialog>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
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
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace {

constexpr int kCardW = 166;
constexpr int kCardGap = 16;
constexpr int kThumbMaxW = 142;
constexpr int kThumbMaxH = 186;
constexpr const char* kPageDragMime = "application/x-noteapp-page-index";

void clearGridLayout(QLayout* lay) {
    if (!lay) return;
    while (QLayoutItem* item = lay->takeAt(0)) {
        if (QLayout* sub = item->layout()) {
            clearGridLayout(sub);
        }
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
}

class PageThumbCard : public QFrame {
public:
    PageThumbCard(int pageIndex, int totalPages, bool isCurrent,
                  const QString& layoutBadge,
                  const QPixmap& thumb,
                  std::function<void()> onJump,
                  std::function<void(int, int)> onMove,
                  std::function<void()> onInsertAfter,
                  std::function<void()> onInsertBlankWhiteAfter,
                  std::function<void()> onDuplicate,
                  std::function<void(int)> onSetLayout,
                  std::function<void()> onDelete,
                  QWidget* parent = nullptr)
        : QFrame(parent),
          m_pageIndex(pageIndex),
          m_isCurrent(isCurrent),
          m_thumb(thumb),
          m_onJump(std::move(onJump)),
          m_onMove(std::move(onMove)) {
        setObjectName("pageCard");
        setFixedWidth(kCardW);
        setCursor(Qt::PointingHandCursor);
        setAcceptDrops(true);
        updateBorderStyle();

        auto* lay = new QVBoxLayout(this);
        lay->setContentsMargins(10, 10, 10, 9);
        lay->setSpacing(7);

        // Live page thumbnail preview
        m_thumbLabel = new QLabel(this);
        m_thumbLabel->setAlignment(Qt::AlignCenter);
        m_thumbLabel->setFixedSize(kThumbMaxW, kThumbMaxH);
        m_thumbLabel->setStyleSheet(
            "QLabel { background: #F1F5F9; border: 1px solid #CBD5E1; border-radius: 7px; }");
        m_thumbLabel->setPixmap(thumb);
        lay->addWidget(m_thumbLabel, 0, Qt::AlignHCenter);

        // Page number + optional layout badge + current pill
        auto* titleRow = new QHBoxLayout();
        titleRow->setContentsMargins(2, 0, 2, 0);
        titleRow->setSpacing(4);
        auto* numLbl = new QLabel(QString("Page %1").arg(pageIndex + 1), this);
        numLbl->setStyleSheet("color: #0F172A; font-size: 12.5px; font-weight: 700; background: transparent;");
        titleRow->addWidget(numLbl);
        titleRow->addStretch(1);
        if (!layoutBadge.isEmpty()) {
            auto* layBadge = new QLabel(layoutBadge, this);
            layBadge->setStyleSheet(
                "background: #F1F5F9; color: #475569; border-radius: 7px; "
                "padding: 1px 6px; font-size: 9.5px; font-weight: 600;");
            titleRow->addWidget(layBadge);
        }
        if (isCurrent) {
            auto* curBadge = new QLabel("Now", this);
            curBadge->setStyleSheet(
                "background: #DBEAFE; color: #1D4ED8; border-radius: 7px; "
                "padding: 1px 6px; font-size: 9.5px; font-weight: 700;");
            titleRow->addWidget(curBadge);
        }
        lay->addLayout(titleRow);

        // 1-tap reorder & page action row: [ ← ] [ → ] [ ⋯ ]
        auto* actRow = new QHBoxLayout();
        actRow->setContentsMargins(0, 0, 0, 0);
        actRow->setSpacing(5);

        const QString miniBtnStyle =
            "QPushButton {"
            "  background: #F1F5F9; color: #1E293B; border: 1px solid #E2E8F0;"
            "  border-radius: 7px; padding: 3px 0px; font-size: 12px; font-weight: 700;"
            "}"
            "QPushButton:hover { background: #E2E8F0; border-color: #CBD5E1; }"
            "QPushButton:disabled { color: #CBD5E1; background: #F8FAFC; }";

        auto* leftBtn = new QPushButton("←", this);
        leftBtn->setFixedHeight(26);
        leftBtn->setEnabled(pageIndex > 0);
        leftBtn->setToolTip("Move page earlier");
        leftBtn->setStyleSheet(miniBtnStyle);
        leftBtn->setFocusPolicy(Qt::NoFocus);
        connect(leftBtn, &QPushButton::clicked, this, [this]() {
            if (m_onMove) m_onMove(m_pageIndex, m_pageIndex - 1);
        });

        auto* rightBtn = new QPushButton("→", this);
        rightBtn->setFixedHeight(26);
        rightBtn->setEnabled(pageIndex < totalPages - 1);
        rightBtn->setToolTip("Move page later");
        rightBtn->setStyleSheet(miniBtnStyle);
        rightBtn->setFocusPolicy(Qt::NoFocus);
        connect(rightBtn, &QPushButton::clicked, this, [this]() {
            if (m_onMove) m_onMove(m_pageIndex, m_pageIndex + 1);
        });

        auto* moreBtn = new QPushButton("⋯", this);
        moreBtn->setFixedHeight(26);
        moreBtn->setToolTip("Change Page Layout, Insert, Duplicate, or Delete");
        moreBtn->setStyleSheet(miniBtnStyle);
        moreBtn->setFocusPolicy(Qt::NoFocus);
        connect(moreBtn, &QPushButton::clicked, this,
                [this, moreBtn, totalPages, onInsertAfter, onInsertBlankWhiteAfter,
                 onDuplicate, onSetLayout, onDelete]() {
            QMenu menu(this);
            QAction* jumpAct = menu.addAction("Go to Page");
            QMenu* layMenu = menu.addMenu("Page Layout");
            QAction* layWhiteBlank = layMenu->addAction("Blank (White)");
            QAction* layBlank      = layMenu->addAction("Blank");
            QAction* layGrid       = layMenu->addAction("Grid");
            QAction* layLined      = layMenu->addAction("Lined");
            QAction* layDotted     = layMenu->addAction("Dotted");
            layMenu->addSeparator();
            QAction* layColor      = layMenu->addAction("Custom Paper Color…");
            QAction* layReset      = layMenu->addAction("Match All Pages (Default)");

            menu.addSeparator();
            QAction* insAct      = menu.addAction("Insert Page After");
            QAction* insWhiteAct = menu.addAction("Insert Blank White Page After");
            QAction* dupAct      = menu.addAction("Duplicate Page");
            menu.addSeparator();
            QAction* delAct = menu.addAction(totalPages > 1 ? "Delete Page…" : "Clear Page 1…");

            QAction* chosen = menu.exec(moreBtn->mapToGlobal(QPoint(0, moreBtn->height() + 4)));
            if (chosen == jumpAct && m_onJump) {
                m_onJump();
            } else if (chosen == layWhiteBlank && onSetLayout) {
                onSetLayout(0);
            } else if (chosen == layBlank && onSetLayout) {
                onSetLayout(1);
            } else if (chosen == layGrid && onSetLayout) {
                onSetLayout(2);
            } else if (chosen == layLined && onSetLayout) {
                onSetLayout(3);
            } else if (chosen == layDotted && onSetLayout) {
                onSetLayout(4);
            } else if (chosen == layColor && onSetLayout) {
                onSetLayout(5);
            } else if (chosen == layReset && onSetLayout) {
                onSetLayout(6);
            } else if (chosen == insAct && onInsertAfter) {
                onInsertAfter();
            } else if (chosen == insWhiteAct && onInsertBlankWhiteAfter) {
                onInsertBlankWhiteAfter();
            } else if (chosen == dupAct && onDuplicate) {
                onDuplicate();
            } else if (chosen == delAct && onDelete) {
                onDelete();
            }
        });

        actRow->addWidget(leftBtn, 1);
        actRow->addWidget(rightBtn, 1);
        actRow->addWidget(moreBtn, 1);
        lay->addLayout(actRow);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            m_pressPos = event->position().toPoint();
            m_pressed = true;
            m_dragStarted = false;
        }
        QFrame::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (m_pressed && !m_dragStarted && (event->buttons() & Qt::LeftButton)) {
            if ((event->position().toPoint() - m_pressPos).manhattanLength() >= 14) {
                m_dragStarted = true;
                m_pressed = false;
                auto* drag = new QDrag(this);
                auto* mime = new QMimeData();
                mime->setData(kPageDragMime, QByteArray::number(m_pageIndex));
                drag->setMimeData(mime);

                QPixmap ghost = m_thumb.scaled(86, 114, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                drag->setPixmap(ghost);
                drag->setHotSpot(QPoint(ghost.width() / 2, ghost.height() / 2));
                drag->exec(Qt::MoveAction);
                return;
            }
        }
        QFrame::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (m_pressed && !m_dragStarted && event->button() == Qt::LeftButton) {
            m_pressed = false;
            const QPoint pt = event->position().toPoint();
            if (m_thumbLabel->geometry().contains(pt) && (pt - m_pressPos).manhattanLength() < 14) {
                if (m_onJump) {
                    m_onJump();
                }
                return;
            }
        }
        m_pressed = false;
        m_dragStarted = false;
        QFrame::mouseReleaseEvent(event);
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(kPageDragMime)) {
            const int srcIdx = event->mimeData()->data(kPageDragMime).toInt();
            if (srcIdx != m_pageIndex) {
                m_dropHover = true;
                updateBorderStyle();
                event->acceptProposedAction();
                return;
            }
        }
        event->ignore();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(kPageDragMime)) {
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragLeaveEvent(QDragLeaveEvent*) override {
        m_dropHover = false;
        updateBorderStyle();
    }

    void dropEvent(QDropEvent* event) override {
        m_dropHover = false;
        updateBorderStyle();
        if (event->mimeData() && event->mimeData()->hasFormat(kPageDragMime)) {
            const int srcIdx = event->mimeData()->data(kPageDragMime).toInt();
            if (srcIdx != m_pageIndex && m_onMove) {
                event->acceptProposedAction();
                m_onMove(srcIdx, m_pageIndex);
                return;
            }
        }
        event->ignore();
    }

private:
    void updateBorderStyle() {
        if (m_dropHover) {
            setStyleSheet(
                "QFrame#pageCard { background: #EFF6FF; border: 2px solid #2563EB; border-radius: 12px; }");
        } else if (m_isCurrent) {
            setStyleSheet(
                "QFrame#pageCard { background: #FFFFFF; border: 2px solid #3B82F6; border-radius: 12px; }");
        } else {
            setStyleSheet(
                "QFrame#pageCard { background: #FFFFFF; border: 1px solid #CBD5E1; border-radius: 12px; }"
                "QFrame#pageCard:hover { border-color: #93C5FD; background: #F8FAFC; }");
        }
    }

    int m_pageIndex = 0;
    bool m_isCurrent = false;
    bool m_dropHover = false;
    QPixmap m_thumb;
    QLabel* m_thumbLabel = nullptr;
    QPoint m_pressPos;
    bool m_pressed = false;
    bool m_dragStarted = false;
    std::function<void()> m_onJump;
    std::function<void(int, int)> m_onMove;
};

} // namespace

PageManagerDialog::PageManagerDialog(Canvas* canvas, QWidget* parent)
    : QDialog(parent), m_canvas(canvas) {
    setWindowTitle("Manage Pages");
    resize(780, 560);
    setMinimumSize(460, 380);
    setStyleSheet("QDialog { background-color: #F8FAFC; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Top Header Bar
    auto* header = new QFrame(this);
    header->setStyleSheet("QFrame { background: #FFFFFF; border-bottom: 1px solid #E2E8F0; }");
    auto* hLay = new QHBoxLayout(header);
    hLay->setContentsMargins(20, 14, 18, 14);
    hLay->setSpacing(10);

    auto* titleCol = new QVBoxLayout();
    titleCol->setSpacing(2);
    auto* titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);
    auto* titleLbl = new QLabel("Manage Pages", header);
    titleLbl->setStyleSheet("color: #0F172A; font-size: 16px; font-weight: 800; border: none;");
    m_countLabel = new QLabel("1 page", header);
    m_countLabel->setStyleSheet(
        "background: #F1F5F9; color: #475569; border: none; border-radius: 9px; "
        "padding: 2px 9px; font-size: 11px; font-weight: 700;");
    titleRow->addWidget(titleLbl);
    titleRow->addWidget(m_countLabel);
    titleRow->addStretch(1);
    titleCol->addLayout(titleRow);

    auto* hintLbl = new QLabel("Tap a page to jump to it • Drag pages (or use ← / →) to reorder", header);
    hintLbl->setStyleSheet("color: #64748B; font-size: 11.5px; border: none;");
    titleCol->addWidget(hintLbl);
    hLay->addLayout(titleCol, 1);

    auto* addPageBtn = new QPushButton("+ Add Page", header);
    addPageBtn->setCursor(Qt::PointingHandCursor);
    addPageBtn->setFocusPolicy(Qt::NoFocus);
    addPageBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; border-radius: 16px; "
        "padding: 8px 16px; font-size: 12.5px; font-weight: 700; }"
        "QPushButton:hover { background: #1D4ED8; }");
    connect(addPageBtn, &QPushButton::clicked, this, [this]() {
        m_canvas->addPage();
        rebuildGrid();
    });
    hLay->addWidget(addPageBtn);

    auto* doneBtn = new QPushButton("Done", header);
    doneBtn->setCursor(Qt::PointingHandCursor);
    doneBtn->setFocusPolicy(Qt::NoFocus);
    doneBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #0F172A; border: 1px solid #CBD5E1; "
        "border-radius: 16px; padding: 8px 16px; font-size: 12.5px; font-weight: 600; }"
        "QPushButton:hover { background: #E2E8F0; }");
    connect(doneBtn, &QPushButton::clicked, this, &QDialog::accept);
    hLay->addWidget(doneBtn);

    root->addWidget(header);

    // Scrollable Thumbnail Grid
    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setStyleSheet("QScrollArea { background: #F8FAFC; border: none; }");
    QScroller::grabGesture(m_scrollArea->viewport(), QScroller::TouchGesture);

    m_gridHost = new QWidget(m_scrollArea);
    m_gridHost->setStyleSheet("background: #F8FAFC;");
    m_gridLayout = new QGridLayout(m_gridHost);
    m_gridLayout->setContentsMargins(20, 20, 20, 24);
    m_gridLayout->setHorizontalSpacing(kCardGap);
    m_gridLayout->setVerticalSpacing(kCardGap);
    m_gridLayout->setAlignment(Qt::AlignTop | Qt::AlignLeft);

    m_scrollArea->setWidget(m_gridHost);
    root->addWidget(m_scrollArea, 1);

    rebuildGrid();
}

void PageManagerDialog::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);
    if (!m_scrollArea) return;
    const int availW = std::max(kCardW + 40, m_scrollArea->viewport()->width() - 40);
    const int cols = std::max(1, (availW + kCardGap) / (kCardW + kCardGap));
    if (cols != m_lastCols) {
        rebuildGrid();
    }
}

void PageManagerDialog::rebuildGrid() {
    clearGridLayout(m_gridLayout);

    const int count = std::max(1, m_canvas->pageCount());
    const int currentPage = m_canvas->currentVisiblePageIndex();
    m_countLabel->setText(count == 1 ? "1 page" : QString("%1 pages").arg(count));

    const int availW = std::max(kCardW + 40, m_scrollArea->viewport()->width() - 40);
    const int cols = std::max(1, (availW + kCardGap) / (kCardW + kCardGap));
    m_lastCols = cols;

    // Fit thumbnail cleanly inside kThumbMaxW x kThumbMaxH preserving page aspect ratio.
    const qreal aspect = m_canvas->pageWidthMm() / std::max(1.0, m_canvas->pageHeightMm());
    int tw = kThumbMaxW;
    int th = qRound(tw / std::max(0.15, aspect));
    if (th > kThumbMaxH) {
        th = kThumbMaxH;
        tw = qRound(th * aspect);
    }
    const QSize thumbSize(std::max(36, tw), std::max(36, th));

    for (int i = 0; i < count; ++i) {
        const QPixmap pm = m_canvas->renderPageThumbnail(i, thumbSize);
        const PageStyleOverride ov = m_canvas->pageStyleOverride(i);
        QString layoutBadge;
        if (!ov.isDefault()) {
            const PaperPattern pat = m_canvas->pagePatternFor(i);
            switch (pat) {
            case PaperPattern::Blank:  layoutBadge = "Blank"; break;
            case PaperPattern::Grid:   layoutBadge = "Grid"; break;
            case PaperPattern::Lined:  layoutBadge = "Lined"; break;
            case PaperPattern::Dotted: layoutBadge = "Dots"; break;
            }
        }
        auto* card = new PageThumbCard(
            i, count, (i == currentPage), layoutBadge, pm,
            [this, i]() {
                m_canvas->jumpToPage(i);
                accept();
            },
            [this](int fromIdx, int toIdx) {
                m_canvas->movePage(fromIdx, toIdx);
                rebuildGrid();
            },
            [this, i]() {
                m_canvas->insertPageAfter(i);
                rebuildGrid();
            },
            [this, i]() {
                m_canvas->insertBlankWhitePageAfter(i);
                rebuildGrid();
            },
            [this, i]() {
                m_canvas->duplicatePage(i);
                rebuildGrid();
            },
            [this, i](int actionId) {
                if (actionId == 0) {
                    PageStyleOverride s;
                    s.hasPattern = true;
                    s.pattern = PaperPattern::Blank;
                    s.hasBgColor = true;
                    s.bgColor = QColor("#FFFFFF");
                    m_canvas->setPageStyle(i, s, true);
                } else if (actionId == 1) {
                    m_canvas->setPagePattern(i, PaperPattern::Blank, true);
                } else if (actionId == 2) {
                    m_canvas->setPagePattern(i, PaperPattern::Grid, true);
                } else if (actionId == 3) {
                    m_canvas->setPagePattern(i, PaperPattern::Lined, true);
                } else if (actionId == 4) {
                    m_canvas->setPagePattern(i, PaperPattern::Dotted, true);
                } else if (actionId == 5) {
                    const QColor chosen = QColorDialog::getColor(
                        m_canvas->pageBgColorFor(i), this,
                        QString("Choose Paper Color for Page %1").arg(i + 1));
                    if (chosen.isValid()) {
                        m_canvas->setPageBgColor(i, chosen, true);
                    }
                } else if (actionId == 6) {
                    m_canvas->resetPageStyleToDefault(i, true);
                }
                rebuildGrid();
            },
            [this, i, count]() {
                const QString msg = (count > 1)
                                        ? QString("Delete Page %1 and all content on it?\n\nYou can still undo with Ctrl+Z / Undo.").arg(i + 1)
                                        : QString("Clear all content on Page 1?\n\nYou can still undo with Ctrl+Z / Undo.");
                const auto ans = QMessageBox::question(
                    this, count > 1 ? "Delete Page" : "Clear Page",
                    msg, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_canvas->deletePage(i);
                    rebuildGrid();
                }
            },
            m_gridHost);

        m_gridLayout->addWidget(card, i / cols, i % cols);
    }
}
