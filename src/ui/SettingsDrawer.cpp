#include "ui/SettingsDrawer.h"
#include "canvas/Canvas.h"
#include "core/AppSettings.h"
#include "ui/Icons.h"
#include "ui/ToolDialogs.h"

#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QScrollEvent>
#include <QScrollPrepareEvent>
#include <QScroller>
#include <QScrollerProperties>
#include <QShowEvent>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {
// Prevents 2-finger trackpad / mouse-wheel scrolling from accidentally altering
// sliders, dropdowns, or spinboxes while scrolling through the Settings drawer.
class WheelScrollGuard : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Wheel) {
            event->ignore();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
};

// Dedicated QScrollArea subclass that locks Note Settings strictly to UP/DOWN
// movement only — across mouse wheel, 2-finger trackpad (even diagonal swipes),
// touch/mouse kinetic QScroller drags, keyboard arrows, and layout resizes.
class VerticalOnlyScrollArea : public QScrollArea {
public:
    explicit VerticalOnlyScrollArea(QWidget* parent = nullptr) : QScrollArea(parent) {
        setWidgetResizable(true);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        verticalScrollBar()->setSingleStep(16);

        auto* hb = horizontalScrollBar();
        hb->setRange(0, 0);
        hb->setValue(0);
        connect(hb, &QScrollBar::rangeChanged, this, [this](int minVal, int maxVal) {
            if (minVal != 0 || maxVal != 0) {
                QScrollBar* bar = horizontalScrollBar();
                bar->blockSignals(true);
                bar->setRange(0, 0);
                bar->setValue(0);
                bar->blockSignals(false);
            }
        });
        connect(hb, &QScrollBar::valueChanged, this, [this](int val) {
            if (val != 0) {
                QScrollBar* bar = horizontalScrollBar();
                bar->blockSignals(true);
                bar->setValue(0);
                bar->blockSignals(false);
            }
        });
    }

    void syncContentWidth() {
        if (QWidget* w = widget()) {
            const int vw = viewport() ? viewport()->width() : 0;
            if (vw > 0 && (w->minimumWidth() != vw || w->maximumWidth() != vw)) {
                w->setFixedWidth(vw);
            }
        }
        if (QScrollBar* hb = horizontalScrollBar()) {
            if (hb->minimum() != 0 || hb->maximum() != 0 || hb->value() != 0) {
                hb->blockSignals(true);
                hb->setRange(0, 0);
                hb->setValue(0);
                hb->blockSignals(false);
            }
        }
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QScrollArea::resizeEvent(event);
        syncContentWidth();
    }

    void showEvent(QShowEvent* event) override {
        QScrollArea::showEvent(event);
        syncContentWidth();
    }

    void wheelEvent(QWheelEvent* event) override {
        // Strictly vertical scrolling ONLY: strip all horizontal wheel / trackpad delta!
        auto* vb = verticalScrollBar();
        const QPoint px = event->pixelDelta();
        const QPoint ang = event->angleDelta();
        if (!px.isNull()) {
            if (px.y() != 0) {
                vb->setValue(vb->value() - px.y());
            }
            event->accept();
            return;
        }
        if (ang.y() != 0) {
            const qreal deltaPx = (ang.y() / 120.0) * (vb->singleStep() * 3.0);
            int step = qRound(deltaPx);
            if (step == 0) {
                step = (ang.y() > 0) ? 1 : -1;
            }
            vb->setValue(vb->value() - step);
        }
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
            event->accept();
            return;
        }
        QScrollArea::keyPressEvent(event);
    }

    bool viewportEvent(QEvent* event) override {
        if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest) {
            const bool res = QScrollArea::viewportEvent(event);
            syncContentWidth();
            return res;
        }
        if (event->type() == QEvent::ScrollPrepare) {
            const bool res = QScrollArea::viewportEvent(event);
            auto* sp = static_cast<QScrollPrepareEvent*>(event);
            QRectF range = sp->contentPosRange();
            range.setLeft(0.0);
            range.setWidth(0.0);
            sp->setContentPosRange(range);
            sp->setContentPos(QPointF(0.0, sp->contentPos().y()));
            return res;
        }
        if (event->type() == QEvent::Scroll) {
            auto* se = static_cast<QScrollEvent*>(event);
            if (se->contentPos().x() != 0.0 || se->overshootDistance().x() != 0.0) {
                QScrollEvent vertScroll(
                    QPointF(0.0, se->contentPos().y()),
                    QPointF(0.0, se->overshootDistance().y()),
                    se->scrollState());
                return QScrollArea::viewportEvent(&vertScroll);
            }
        }
        return QScrollArea::viewportEvent(event);
    }
};

// Allows a single wide section inside SettingsDrawer to scroll horizontally on its own
// dedicated scrollbar without ever letting the main drawer drift sideways!
class HorizontalSectionWheelBridge : public QObject {
public:
    explicit HorizontalSectionWheelBridge(QScrollArea* area)
        : QObject(area), m_area(area) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Wheel && m_area) {
            auto* we = static_cast<QWheelEvent*>(event);
            const QPoint px = we->pixelDelta();
            const QPoint ang = we->angleDelta();
            const bool mostlyVertical =
                (!px.isNull() && std::abs(px.y()) >= std::abs(px.x())) ||
                (px.isNull() && std::abs(ang.y()) >= std::abs(ang.x()));
            if (mostlyVertical) {
                // Pass vertical scrolling seamlessly up to the main SettingsDrawer!
                we->ignore();
                return true;
            }
            // Apply horizontal scroll strictly to THIS section's horizontal scrollbar.
            auto* hb = m_area->horizontalScrollBar();
            if (hb && hb->maximum() > hb->minimum()) {
                if (!px.isNull() && px.x() != 0) {
                    hb->setValue(hb->value() - px.x());
                } else if (ang.x() != 0) {
                    const int step = qRound((ang.x() / 120.0) * 36.0);
                    hb->setValue(hb->value() - (step != 0 ? step : (ang.x() > 0 ? 1 : -1)));
                }
            }
            we->accept();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QScrollArea* m_area = nullptr;
};

QScrollArea* makeHorizontalScrollSection(QWidget* innerWidget, QWidget* parent) {
    auto* hs = new QScrollArea(parent);
    hs->setFrameShape(QFrame::NoFrame);
    hs->setWidgetResizable(false);
    hs->setMinimumWidth(0);
    hs->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    hs->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    hs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    hs->setStyleSheet(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollBar:horizontal { background: #F1F5F9; height: 8px; border-radius: 4px; margin: 3px 2px 0px 2px; }"
        "QScrollBar::handle:horizontal { background: #94A3B8; border-radius: 4px; min-width: 28px; }"
        "QScrollBar::handle:horizontal:hover { background: #64748B; }"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }");
    innerWidget->adjustSize();
    const QSize sh = innerWidget->sizeHint();
    innerWidget->setFixedSize(sh);
    hs->setWidget(innerWidget);
    // Reserve exact height for widget + dedicated 12 px horizontal bar when wider than drawer.
    hs->setFixedHeight(sh.height() + 14);
    auto* bridge = new HorizontalSectionWheelBridge(hs);
    hs->viewport()->installEventFilter(bridge);
    hs->installEventFilter(bridge);
    innerWidget->installEventFilter(bridge);
    return hs;
}
} // namespace

SettingsDrawer::SettingsDrawer(Canvas* canvas, AppSettings* settings, QWidget* parent)
    : QFrame(parent), m_canvas(canvas), m_settings(settings) {
    setObjectName("settingsDrawer");
    setFixedWidth(284);
    setStyleSheet(
        "QFrame#settingsDrawer {"
        "  background: #FFFFFF;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 12px;"
        "}");

    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(1, 1, 1, 1);
    outerLayout->setSpacing(0);

    // Clean sleek Notion Classic drawer header with title + Close ('×') button.
    auto* header = new QWidget(this);
    header->setStyleSheet(
        "QWidget { background: #F7F6F3; border-bottom: 1px solid #E9E8E4;"
        "  border-top-left-radius: 11px; border-top-right-radius: 11px; }");
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(14, 10, 10, 10);
    auto* titleLbl = new QLabel("Note Settings", header);
    titleLbl->setStyleSheet("border: none; color: #37352F; font-size: 13px; font-weight: 700;");
    auto* closeBtn = new QPushButton("×", header);
    closeBtn->setFixedSize(28, 28);
    closeBtn->setCursor(Qt::PointingHandCursor);
    closeBtn->setFocusPolicy(Qt::NoFocus);
    closeBtn->setStyleSheet(
        "QPushButton { border: none; border-radius: 14px; background: transparent;"
        "  color: #5F5E5B; font-size: 18px; font-weight: 500; padding: 0px; }"
        "QPushButton:hover { background: #EAEAE6; color: #37352F; }");
    connect(closeBtn, &QPushButton::clicked, this, &SettingsDrawer::closeRequested);
    headerLayout->addWidget(titleLbl, 1);
    headerLayout->addWidget(closeBtn);
    outerLayout->addWidget(header);

    // Smoothly scrollable body locked strictly to UP/DOWN (zero horizontal drift, zero overshoot!).
    auto* scroll = new VerticalOnlyScrollArea(this);
    scroll->setStyleSheet(
        "QScrollArea { background: #FFFFFF; border-bottom-left-radius: 13px; border-bottom-right-radius: 13px; }"
        "QScrollBar:vertical { background: transparent; width: 6px; margin: 6px 3px; }"
        "QScrollBar::handle:vertical { background: #CBD5E1; border-radius: 3px; min-height: 28px; }"
        "QScrollBar::handle:vertical:hover { background: #94A3B8; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }");

    QScroller* scroller = QScroller::scroller(scroll->viewport());
    QScrollerProperties props = scroller->scrollerProperties();
    props.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    props.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    props.setScrollMetric(QScrollerProperties::AxisLockThreshold, 1.0);
    props.setScrollMetric(QScrollerProperties::DragStartDistance, 0.002);
    props.setScrollMetric(QScrollerProperties::DecelerationFactor, 0.14);
    props.setScrollMetric(QScrollerProperties::MaximumVelocity, 0.65);
    props.setScrollMetric(QScrollerProperties::DragVelocitySmoothingFactor, 0.6);
    scroller->setScrollerProperties(props);
    scroller->grabGesture(scroll->viewport(), QScroller::LeftMouseButtonGesture);

    auto* content = new QWidget(scroll);
    content->setStyleSheet(
        "QWidget { background: #FFFFFF; color: #37352F; }"
        "QLabel#secHeader {"
        "  color: #9B9A97;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "  letter-spacing: 0.5px;"
        "  padding-top: 8px;"
        "}"
        "QLabel { font-size: 13px; color: #5F5E5B; }"
        "QPushButton {"
        "  background: #F7F6F3;"
        "  color: #37352F;"
        "  border: 1px solid #E9E8E4;"
        "  border-radius: 7px;"
        "  padding: 7px 10px;"
        "  font-size: 13px;"
        "}"
        "QPushButton:hover { background: #EFEFED; }"
        "QPushButton#lockBtn:checked {"
        "  background: #37352F;"
        "  color: #FFFFFF;"
        "  border-color: #37352F;"
        "}"
        "QCheckBox {"
        "  font-size: 13px;"
        "  color: #0F172A;"
        "  spacing: 8px;"
        "  padding: 2px 0px;"
        "}");

    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 10, 14, 16);
    layout->setSpacing(8);

    auto addHeader = [&](const QString& text) {
        auto* lbl = new QLabel(text, content);
        lbl->setObjectName("secHeader");
        layout->addWidget(lbl);
    };

    // --- PAGE ---
    addHeader("PAGE");
    layout->addWidget(new QLabel("Paper Mode:", content));
    auto* paperModeBox = new QComboBox(content);
    paperModeBox->addItem("A4 (210×297 mm)");
    paperModeBox->addItem("Custom…");
    paperModeBox->addItem("Infinite (↓ ← →)");
    paperModeBox->addItem("Infinite Canvas");
    m_lastPaperIndex = static_cast<int>(m_canvas->paperMode());
    paperModeBox->setCurrentIndex(m_lastPaperIndex);
    layout->addWidget(paperModeBox);

    // Customizable Infinite Canvas direction locks (block any combination of Top/Bottom/Left/Right).
    auto* dirBox = new QWidget(content);
    auto* dirLay = new QVBoxLayout(dirBox);
    dirLay->setContentsMargins(0, 4, 0, 2);
    dirLay->setSpacing(6);

    auto* dirTitle = new QLabel("Block Scroll Directions:", dirBox);
    dirTitle->setStyleSheet("font-size: 12px; font-weight: 600; color: #475569;");
    dirLay->addWidget(dirTitle);

    const QString dirBtnStyle =
        "QPushButton {"
        "  background: #F1F5F9;"
        "  color: #334155;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 7px;"
        "  padding: 6px 4px;"
        "  font-size: 11px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover { background: #E2E8F0; }"
        "QPushButton:checked {"
        "  background: #2563EB;"
        "  color: #FFFFFF;"
        "  border-color: #1D4ED8;"
        "}";

    auto* dirGrid = new QGridLayout();
    dirGrid->setContentsMargins(0, 0, 0, 0);
    dirGrid->setSpacing(6);

    auto* blockTopBtn = new QPushButton("↑ Top", dirBox);
    auto* blockBottomBtn = new QPushButton("↓ Bottom", dirBox);
    auto* blockLeftBtn = new QPushButton("← Left", dirBox);
    auto* blockRightBtn = new QPushButton("→ Right", dirBox);
    for (auto* b : {blockTopBtn, blockBottomBtn, blockLeftBtn, blockRightBtn}) {
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(dirBtnStyle);
    }
    dirGrid->addWidget(blockTopBtn, 0, 0);
    dirGrid->addWidget(blockBottomBtn, 0, 1);
    dirGrid->addWidget(blockLeftBtn, 1, 0);
    dirGrid->addWidget(blockRightBtn, 1, 1);
    dirLay->addLayout(dirGrid);

    auto* dirSummary = new QLabel(dirBox);
    dirSummary->setWordWrap(true);
    dirSummary->setStyleSheet("font-size: 11px; color: #64748B;");
    dirLay->addWidget(dirSummary);
    layout->addWidget(dirBox);

    // Manage Pages button (visible whenever in finite A4 / Custom page mode)
    auto* managePagesBtn = new QPushButton("Manage Pages…", content);
    managePagesBtn->setCursor(Qt::PointingHandCursor);
    managePagesBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #93C5FD; "
        "border-radius: 8px; padding: 7px 10px; font-size: 12.5px; font-weight: 700; }"
        "QPushButton:hover { background: #DBEAFE; border-color: #2563EB; }");
    connect(managePagesBtn, &QPushButton::clicked, this, &SettingsDrawer::managePagesRequested);
    layout->addWidget(managePagesBtn);

    auto syncDirUi = [this, dirBox, blockTopBtn, blockBottomBtn, blockLeftBtn, blockRightBtn, dirSummary, managePagesBtn]() {
        const bool inf = m_canvas->isInfiniteMode();
        dirBox->setVisible(inf);
        managePagesBtn->setVisible(m_canvas->isFinitePageMode());
        if (m_canvas->isFinitePageMode()) {
            const int n = m_canvas->pageCount();
            managePagesBtn->setText(n == 1 ? "Manage Pages (1 page)…"
                                           : QString("Manage Pages (%1 pages)…").arg(n));
        }
        if (!inf) return;
        const InfiniteLock lk = m_canvas->infiniteLock();
        blockTopBtn->blockSignals(true);
        blockBottomBtn->blockSignals(true);
        blockLeftBtn->blockSignals(true);
        blockRightBtn->blockSignals(true);
        blockTopBtn->setChecked(lk.blockTop);
        blockBottomBtn->setChecked(lk.blockBottom);
        blockLeftBtn->setChecked(lk.blockLeft);
        blockRightBtn->setChecked(lk.blockRight);
        blockTopBtn->blockSignals(false);
        blockBottomBtn->blockSignals(false);
        blockLeftBtn->blockSignals(false);
        blockRightBtn->blockSignals(false);

        QStringList freeDirs, blockedDirs;
        (lk.blockTop ? blockedDirs : freeDirs) << "↑";
        (lk.blockBottom ? blockedDirs : freeDirs) << "↓";
        (lk.blockLeft ? blockedDirs : freeDirs) << "←";
        (lk.blockRight ? blockedDirs : freeDirs) << "→";
        if (blockedDirs.isEmpty()) {
            dirSummary->setText("Free in all 4 directions (↑ ↓ ← →)");
        } else if (freeDirs.isEmpty()) {
            dirSummary->setText("All 4 directions locked to page frame");
        } else {
            dirSummary->setText(QString("Free: %1   •   Blocked: %2")
                                    .arg(freeDirs.join(" "), blockedDirs.join(" ")));
        }
    };
    syncDirUi();

    auto applyDirButtons = [this, blockTopBtn, blockBottomBtn, blockLeftBtn, blockRightBtn]() {
        InfiniteLock lk;
        lk.blockTop = blockTopBtn->isChecked();
        lk.blockBottom = blockBottomBtn->isChecked();
        lk.blockLeft = blockLeftBtn->isChecked();
        lk.blockRight = blockRightBtn->isChecked();
        m_canvas->setInfiniteLock(lk, true);
    };
    for (auto* b : {blockTopBtn, blockBottomBtn, blockLeftBtn, blockRightBtn}) {
        connect(b, &QPushButton::clicked, this, applyDirButtons);
    }

    connect(paperModeBox, &QComboBox::activated, this, [this, paperModeBox, syncDirUi](int idx) {
        if (idx == 0) {
            m_canvas->setPaperMode(PaperMode::A4);
            m_lastPaperIndex = 0;
        } else if (idx == 1) {
            qreal newW = m_canvas->pageWidthMm();
            qreal newH = m_canvas->pageHeightMm();
            if (ToolDialogs::askCustomPageSize(window(), newW, newH, newW, newH)) {
                m_canvas->setCustomPageSizeMm(newW, newH);
                m_lastPaperIndex = 1;
            } else {
                paperModeBox->setCurrentIndex(m_lastPaperIndex);
            }
        } else if (idx == 2) {
            m_canvas->setPaperMode(PaperMode::HalfInfinite);
            m_lastPaperIndex = 2;
        } else if (idx == 3) {
            m_canvas->setPaperMode(PaperMode::Infinite);
            m_lastPaperIndex = 3;
        }
        syncDirUi();
    });

    layout->addWidget(new QLabel("Default Pattern (All Pages):", content));
    auto* patternBox = new QComboBox(content);
    patternBox->addItem("Lined");
    patternBox->addItem("Grid");
    patternBox->addItem("Dotted");
    patternBox->addItem("Blank");
    patternBox->setCurrentIndex(static_cast<int>(m_canvas->paperPattern()));
    layout->addWidget(patternBox);

    connect(patternBox, &QComboBox::activated, this, [this](int idx) {
        switch (idx) {
        case 0: m_canvas->setPaperPattern(PaperPattern::Lined); break;
        case 1: m_canvas->setPaperPattern(PaperPattern::Grid); break;
        case 2: m_canvas->setPaperPattern(PaperPattern::Dotted); break;
        case 3: m_canvas->setPaperPattern(PaperPattern::Blank); break;
        default: break;
        }
    });

    // --- Single-Page Layout Override (visible in finite A4 / Custom page mode) ---
    auto* curPageBox = new QFrame(content);
    curPageBox->setStyleSheet(
        "QFrame { background: #F8FAFC; border: 1px solid #E2E8F0; border-radius: 9px; }");
    auto* curPageLay = new QVBoxLayout(curPageBox);
    curPageLay->setContentsMargins(10, 8, 10, 9);
    curPageLay->setSpacing(6);

    auto* curPageHdrRow = new QHBoxLayout();
    curPageHdrRow->setContentsMargins(0, 0, 0, 0);
    auto* curPageLbl = new QLabel("This Page (Page 1):", curPageBox);
    curPageLbl->setStyleSheet("font-size: 12px; font-weight: 700; color: #1E293B; border: none; background: transparent;");
    auto* resetPageBtn = new QPushButton("Reset", curPageBox);
    resetPageBtn->setCursor(Qt::PointingHandCursor);
    resetPageBtn->setFocusPolicy(Qt::NoFocus);
    resetPageBtn->setFixedHeight(22);
    resetPageBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #2563EB; border: none; "
        "font-size: 11px; font-weight: 700; padding: 0px 4px; }"
        "QPushButton:hover { text-decoration: underline; }");
    curPageHdrRow->addWidget(curPageLbl, 1);
    curPageHdrRow->addWidget(resetPageBtn);
    curPageLay->addLayout(curPageHdrRow);

    auto* curPagePatBox = new QComboBox(curPageBox);
    curPagePatBox->addItem("Match All Pages (Default)");
    curPagePatBox->addItem("Blank (White)");
    curPagePatBox->addItem("Blank");
    curPagePatBox->addItem("Grid");
    curPagePatBox->addItem("Lined");
    curPagePatBox->addItem("Dotted");
    curPageLay->addWidget(curPagePatBox);

    auto* curPageColorRow = new QHBoxLayout();
    curPageColorRow->setContentsMargins(0, 0, 0, 0);
    auto* curPageColorLbl = new QLabel("This Page Color:", curPageBox);
    curPageColorLbl->setStyleSheet("font-size: 11.5px; color: #475569; border: none; background: transparent;");
    auto* curPageColorBtn = new QPushButton(curPageBox);
    curPageColorBtn->setFixedSize(42, 22);
    curPageColorBtn->setCursor(Qt::PointingHandCursor);
    curPageColorBtn->setToolTip("Set paper background color for only the current page");
    curPageColorRow->addWidget(curPageColorLbl, 1);
    curPageColorRow->addWidget(curPageColorBtn);
    curPageLay->addLayout(curPageColorRow);
    layout->addWidget(curPageBox);

    auto styleCurPageSwatch = [curPageColorBtn](const QColor& c) {
        curPageColorBtn->setStyleSheet(
            QString("QPushButton { background: %1; border: 1.5px solid #94A3B8; "
                    "border-radius: 6px; padding: 0px; }"
                    "QPushButton:hover { border-color: #2563EB; }").arg(c.name()));
    };

    m_syncPageOverrideUi = [this, curPageBox, curPageLbl, resetPageBtn, curPagePatBox, styleCurPageSwatch]() {
        const bool finite = m_canvas->isFinitePageMode();
        curPageBox->setVisible(finite);
        if (!finite) return;
        const int pIdx = m_canvas->currentVisiblePageIndex();
        curPageLbl->setText(QString("This Page (Page %1):").arg(pIdx + 1));
        const PageStyleOverride ov = m_canvas->pageStyleOverride(pIdx);
        resetPageBtn->setVisible(!ov.isDefault());
        styleCurPageSwatch(m_canvas->pageBgColorFor(pIdx));

        int comboIdx = 0;
        if (ov.hasPattern) {
            if (ov.pattern == PaperPattern::Blank && ov.hasBgColor && ov.bgColor == QColor("#FFFFFF")) {
                comboIdx = 1;
            } else if (ov.pattern == PaperPattern::Blank) {
                comboIdx = 2;
            } else if (ov.pattern == PaperPattern::Grid) {
                comboIdx = 3;
            } else if (ov.pattern == PaperPattern::Lined) {
                comboIdx = 4;
            } else if (ov.pattern == PaperPattern::Dotted) {
                comboIdx = 5;
            }
        }
        curPagePatBox->blockSignals(true);
        curPagePatBox->setCurrentIndex(comboIdx);
        curPagePatBox->blockSignals(false);
    };
    m_syncPageOverrideUi();

    connect(curPagePatBox, &QComboBox::activated, this, [this](int idx) {
        const int pIdx = m_canvas->currentVisiblePageIndex();
        if (idx == 0) {
            m_canvas->resetPageStyleToDefault(pIdx, true);
        } else if (idx == 1) {
            PageStyleOverride s;
            s.hasPattern = true;
            s.pattern = PaperPattern::Blank;
            s.hasBgColor = true;
            s.bgColor = QColor("#FFFFFF");
            m_canvas->setPageStyle(pIdx, s, true);
        } else if (idx == 2) {
            m_canvas->setPagePattern(pIdx, PaperPattern::Blank, true);
        } else if (idx == 3) {
            m_canvas->setPagePattern(pIdx, PaperPattern::Grid, true);
        } else if (idx == 4) {
            m_canvas->setPagePattern(pIdx, PaperPattern::Lined, true);
        } else if (idx == 5) {
            m_canvas->setPagePattern(pIdx, PaperPattern::Dotted, true);
        }
    });
    connect(curPageColorBtn, &QPushButton::clicked, this, [this]() {
        const int pIdx = m_canvas->currentVisiblePageIndex();
        const QColor chosen = QColorDialog::getColor(
            m_canvas->pageBgColorFor(pIdx), window(),
            QString("Choose Paper Color for Page %1").arg(pIdx + 1));
        if (chosen.isValid()) {
            m_canvas->setPageBgColor(pIdx, chosen, true);
        }
    });
    connect(resetPageBtn, &QPushButton::clicked, this, [this]() {
        m_canvas->resetPageStyleToDefault(m_canvas->currentVisiblePageIndex(), true);
    });

    // --- Paper & Line/Grid Colors ---
    const QColor initBg = m_settings->paperBgColor();
    const QColor initPat = m_settings->patternColor();
    m_canvas->setPaperBgColor(initBg, false);
    m_canvas->setPatternColor(initPat, false);

    auto styleSwatchBtn = [](QPushButton* btn, const QColor& c) {
        btn->setStyleSheet(
            QString("QPushButton { background: %1; border: 1.5px solid #94A3B8;"
                    "  border-radius: 7px; padding: 0px; }"
                    "QPushButton:hover { border-color: #2563EB; }")
                .arg(c.name()));
    };

    auto* bgRow = new QHBoxLayout();
    bgRow->addWidget(new QLabel("Paper Color:", content), 1);
    auto* bgSwatch = new QPushButton(content);
    bgSwatch->setFixedSize(46, 26);
    bgSwatch->setCursor(Qt::PointingHandCursor);
    bgSwatch->setToolTip("Click to choose canvas background color");
    styleSwatchBtn(bgSwatch, initBg);
    bgRow->addWidget(bgSwatch);
    layout->addLayout(bgRow);

    // Quick paper theme chips (White, Cream, Dark).
    auto* themeRow = new QHBoxLayout();
    themeRow->setSpacing(6);
    auto* whiteChip = new QPushButton("White", content);
    auto* creamChip = new QPushButton("Cream", content);
    auto* darkChip = new QPushButton("Dark", content);
    for (auto* b : {whiteChip, creamChip, darkChip}) {
        b->setFixedHeight(26);
        b->setStyleSheet(
            "QPushButton { background: #F8FAFC; color: #0F172A; border: 1px solid #CBD5E1;"
            "  border-radius: 6px; padding: 2px 6px; font-size: 11px; }"
            "QPushButton:hover { background: #E2E8F0; }");
        themeRow->addWidget(b);
    }
    layout->addLayout(themeRow);

    auto* patRow = new QHBoxLayout();
    patRow->addWidget(new QLabel("Line / Grid Color:", content), 1);
    auto* patSwatch = new QPushButton(content);
    patSwatch->setFixedSize(46, 26);
    patSwatch->setCursor(Qt::PointingHandCursor);
    patSwatch->setToolTip("Click to choose lined/grid/dotted pattern color");
    styleSwatchBtn(patSwatch, initPat);
    patRow->addWidget(patSwatch);
    layout->addLayout(patRow);

    auto applyPaperColors = [this, bgSwatch, patSwatch, styleSwatchBtn](const QColor& bg, const QColor& pat) {
        m_canvas->setPaperColors(bg, pat, true);
        m_settings->setPaperBgColor(bg);
        m_settings->setPatternColor(pat);
        styleSwatchBtn(bgSwatch, bg);
        styleSwatchBtn(patSwatch, pat);
    };

    connect(bgSwatch, &QPushButton::clicked, this, [this, bgSwatch, styleSwatchBtn]() {
        const QColor chosen = QColorDialog::getColor(m_canvas->paperBgColor(), window(), "Choose Canvas Background Color");
        if (chosen.isValid()) {
            m_canvas->setPaperBgColor(chosen, true);
            m_settings->setPaperBgColor(chosen);
            styleSwatchBtn(bgSwatch, chosen);
        }
    });
    connect(patSwatch, &QPushButton::clicked, this, [this, patSwatch, styleSwatchBtn]() {
        const QColor chosen = QColorDialog::getColor(m_canvas->patternColor(), window(), "Choose Line / Grid Color");
        if (chosen.isValid()) {
            m_canvas->setPatternColor(chosen, true);
            m_settings->setPatternColor(chosen);
            styleSwatchBtn(patSwatch, chosen);
        }
    });
    connect(whiteChip, &QPushButton::clicked, this, [applyPaperColors]() {
        applyPaperColors(QColor("#FFFFFF"), QColor("#D0DCEB"));
    });
    connect(creamChip, &QPushButton::clicked, this, [applyPaperColors]() {
        applyPaperColors(QColor("#FDFBF2"), QColor("#DDD6C4"));
    });
    connect(darkChip, &QPushButton::clicked, this, [applyPaperColors]() {
        applyPaperColors(QColor("#1E293B"), QColor("#334155"));
    });

    // Keep SettingsDrawer controls & AppSettings in sync when Undo/Redo or Load changes paper style!
    connect(m_canvas, &Canvas::paperStyleChanged, this,
            [this, paperModeBox, patternBox, bgSwatch, patSwatch, styleSwatchBtn, syncDirUi]() {
        m_lastPaperIndex = static_cast<int>(m_canvas->paperMode());
        paperModeBox->blockSignals(true);
        paperModeBox->setCurrentIndex(m_lastPaperIndex);
        paperModeBox->blockSignals(false);
        patternBox->blockSignals(true);
        patternBox->setCurrentIndex(static_cast<int>(m_canvas->paperPattern()));
        patternBox->blockSignals(false);
        styleSwatchBtn(bgSwatch, m_canvas->paperBgColor());
        styleSwatchBtn(patSwatch, m_canvas->patternColor());
        m_settings->setPaperBgColor(m_canvas->paperBgColor());
        m_settings->setPatternColor(m_canvas->patternColor());
        syncDirUi();
        if (m_syncPageOverrideUi) m_syncPageOverrideUi();
    });
    connect(m_canvas, &Canvas::pageCountChanged, this, [this, syncDirUi](int) {
        syncDirUi();
        if (m_syncPageOverrideUi) m_syncPageOverrideUi();
    });

    // --- EXPORT ---
    // Wide button placed inside a dedicated per-section horizontal scroll strip so the main
    // Settings drawer itself stays strictly vertical-only!
    addHeader("EXPORT");
    auto* exportBtn = new QPushButton("Export Note… (PDF, PNG, JPEG, WebP, SVG)", content);
    exportBtn->setCursor(Qt::PointingHandCursor);
    exportBtn->setStyleSheet(
        "QPushButton {"
        "  background: #EFF6FF;"
        "  color: #1D4ED8;"
        "  border: 1px solid #93C5FD;"
        "  border-radius: 8px;"
        "  padding: 8px 12px;"
        "  font-size: 12.5px;"
        "  font-weight: 700;"
        "}"
        "QPushButton:hover { background: #DBEAFE; border-color: #2563EB; }");
    connect(exportBtn, &QPushButton::clicked, this, &SettingsDrawer::exportNoteRequested);
    layout->addWidget(makeHorizontalScrollSection(exportBtn, content));

    // --- ZOOM ---
    addHeader("ZOOM");
    auto* lockZoomBtn = new QPushButton(content);
    lockZoomBtn->setObjectName("lockBtn");
    lockZoomBtn->setCheckable(true);
    lockZoomBtn->setChecked(m_settings->zoomLocked());
    auto updateLockLabel = [lockZoomBtn, canvas]() {
        const int pct = qRound(canvas->zoom() * 100.0);
        lockZoomBtn->setText(canvas->isZoomLocked()
                                 ? QString("Locked at %1%").arg(pct)
                                 : QString("Lock Zoom (%1%)").arg(pct));
    };
    updateLockLabel();
    layout->addWidget(lockZoomBtn);

    connect(lockZoomBtn, &QPushButton::toggled, this, [this, updateLockLabel](bool checked) {
        m_canvas->setZoomLocked(checked);
        m_settings->setZoomLocked(checked);
        updateLockLabel();
    });
    connect(m_canvas, &Canvas::zoomChanged, this, [updateLockLabel](qreal) {
        updateLockLabel();
    });

    auto* saveZoomBtn = new QPushButton("Save Current Zoom", content);
    layout->addWidget(saveZoomBtn);
    connect(saveZoomBtn, &QPushButton::clicked, this, [this, saveZoomBtn]() {
        const qreal z = m_canvas->zoom();
        m_settings->setSavedZoom(z);
        saveZoomBtn->setText(QString("Saved %1%").arg(qRound(z * 100.0)));
        QTimer::singleShot(1200, saveZoomBtn, [saveZoomBtn]() {
            saveZoomBtn->setText("Save Current Zoom");
        });
    });

    // --- ZOOM-OUT REALIGN ---
    addHeader("ZOOM-OUT REALIGN");
    const bool alignOn = m_settings->zoomOutAlignEnabled();
    const ZoomOutAlignMode alignMode = m_settings->zoomOutAlignMode();
    const qreal alignStrength = m_settings->zoomOutAlignStrength();
    m_canvas->setZoomOutAlignEnabled(alignOn);
    m_canvas->setZoomOutAlignMode(alignMode);
    m_canvas->setZoomOutAlignStrength(alignStrength);

    auto* alignCard = new QFrame(content);
    alignCard->setStyleSheet(
        "QFrame { background: #F8FAFC; border: 1px solid #E2E8F0; border-radius: 9px; }");
    auto* alignLay = new QVBoxLayout(alignCard);
    alignLay->setContentsMargins(10, 8, 10, 9);
    alignLay->setSpacing(6);

    auto* alignCb = new QCheckBox("Live realign on zoom out", alignCard);
    alignCb->setChecked(alignOn);
    alignCb->setStyleSheet("font-size: 12.5px; font-weight: 700; color: #1E293B; border: none; background: transparent;");
    alignLay->addWidget(alignCb);

    auto* alignBody = new QWidget(alignCard);
    alignBody->setStyleSheet("border: none; background: transparent;");
    auto* alignBodyLay = new QVBoxLayout(alignBody);
    alignBodyLay->setContentsMargins(0, 2, 0, 0);
    alignBodyLay->setSpacing(6);

    auto* alignModeLbl = new QLabel("Realign axes:", alignBody);
    alignModeLbl->setStyleSheet("font-size: 11.5px; color: #475569;");
    alignBodyLay->addWidget(alignModeLbl);

    auto* alignModeBox = new QComboBox(alignBody);
    alignModeBox->addItem("Horizontal only (← / →)", static_cast<int>(ZoomOutAlignMode::HorizontalOnly));
    alignModeBox->addItem("Smart (← → + near edge)", static_cast<int>(ZoomOutAlignMode::SmartNearEdge));
    alignModeBox->addItem("Both axes (← → ↑ ↓)",     static_cast<int>(ZoomOutAlignMode::BothAxes));
    alignModeBox->addItem("Vertical only (↑ / ↓)",   static_cast<int>(ZoomOutAlignMode::VerticalOnly));
    alignModeBox->setCurrentIndex(static_cast<int>(alignMode));
    alignBodyLay->addWidget(alignModeBox);

    auto* alignDescLbl = new QLabel(alignBody);
    alignDescLbl->setWordWrap(true);
    alignDescLbl->setStyleSheet("font-size: 10.5px; color: #64748B;");
    auto updateAlignDesc = [alignDescLbl](ZoomOutAlignMode m) {
        switch (m) {
        case ZoomOutAlignMode::HorizontalOnly:
            alignDescLbl->setText("Centers Left/Right (or aligns to Left/Right wall) without pulling you back to the top.");
            break;
        case ZoomOutAlignMode::SmartNearEdge:
            alignDescLbl->setText("Always aligns Left/Right; pulls Top/Bottom only when already near that edge.");
            break;
        case ZoomOutAlignMode::BothAxes:
            alignDescLbl->setText("Pulls all blocked directions toward their walls whenever you zoom out.");
            break;
        case ZoomOutAlignMode::VerticalOnly:
            alignDescLbl->setText("Only aligns Top/Bottom blocked edges; keeps Left/Right position free.");
            break;
        }
    };
    updateAlignDesc(alignMode);
    alignBodyLay->addWidget(alignDescLbl);

    auto* strRow = new QHBoxLayout();
    strRow->setContentsMargins(0, 0, 0, 0);
    auto* strLbl = new QLabel("Realign strength:", alignBody);
    strLbl->setStyleSheet("font-size: 11.5px; color: #475569;");
    auto* strValLbl = new QLabel(QString("%1%").arg(qRound(alignStrength * 100.0)), alignBody);
    strValLbl->setStyleSheet("font-size: 11.5px; color: #2563EB; font-weight: 700;");
    strRow->addWidget(strLbl);
    strRow->addStretch(1);
    strRow->addWidget(strValLbl);
    alignBodyLay->addLayout(strRow);

    auto* strSlider = new QSlider(Qt::Horizontal, alignBody);
    strSlider->setRange(20, 100);
    strSlider->setSingleStep(5);
    strSlider->setValue(qRound(alignStrength * 100.0));
    alignBodyLay->addWidget(strSlider);

    auto* alignModeNote = new QLabel("Applies in Infinite Canvas when at least one direction is blocked.", alignBody);
    alignModeNote->setWordWrap(true);
    alignModeNote->setStyleSheet("font-size: 10px; color: #94A3B8;");
    alignModeNote->setVisible(!m_canvas->isInfiniteMode());
    alignBodyLay->addWidget(alignModeNote);

    alignBody->setVisible(alignOn);
    alignLay->addWidget(alignBody);
    layout->addWidget(alignCard);

    connect(m_canvas, &Canvas::paperStyleChanged, this, [this, alignModeNote]() {
        alignModeNote->setVisible(!m_canvas->isInfiniteMode());
    });

    connect(alignCb, &QCheckBox::toggled, this, [this, alignBody](bool on) {
        alignBody->setVisible(on);
        m_canvas->setZoomOutAlignEnabled(on);
        m_settings->setZoomOutAlignEnabled(on);
    });
    connect(alignModeBox, &QComboBox::activated, this, [this, alignModeBox, updateAlignDesc](int idx) {
        const auto m = static_cast<ZoomOutAlignMode>(alignModeBox->itemData(idx).toInt());
        m_canvas->setZoomOutAlignMode(m);
        m_settings->setZoomOutAlignMode(m);
        updateAlignDesc(m);
    });
    connect(strSlider, &QSlider::valueChanged, this, [this, strValLbl](int pct) {
        strValLbl->setText(QString("%1%").arg(pct));
        const qreal s = pct / 100.0;
        m_canvas->setZoomOutAlignStrength(s);
        m_settings->setZoomOutAlignStrength(s);
    });

    // --- TOOLBAR ---
    addHeader("TOOLBAR");
    layout->addWidget(new QLabel("Position:", content));
    auto* posBox = new QComboBox(content);
    posBox->addItem("Top",    static_cast<int>(BarEdge::Top));
    posBox->addItem("Bottom", static_cast<int>(BarEdge::Bottom));
    posBox->addItem("Left",   static_cast<int>(BarEdge::Left));
    posBox->addItem("Right",  static_cast<int>(BarEdge::Right));
    posBox->setCurrentIndex(static_cast<int>(m_settings->barEdge()));
    layout->addWidget(posBox);

    connect(posBox, &QComboBox::activated, this, [this](int idx) {
        const auto edge = static_cast<BarEdge>(std::clamp(idx, 0, 3));
        m_settings->setBarEdge(edge);
        emit barEdgeChanged(edge);
    });

    // --- DRAWING ---
    addHeader("DRAWING");
    const bool snapOn = m_settings->lineSnapEnabled();
    const int snapMs = m_settings->lineSnapHoldMs();
    m_canvas->setLineSnapEnabled(snapOn);
    m_canvas->setLineSnapHoldMs(snapMs);

    auto* snapCb = new QCheckBox("Hold to snap shapes & lines", content);
    snapCb->setChecked(snapOn);
    layout->addWidget(snapCb);

    auto* holdRow = new QHBoxLayout();
    holdRow->addWidget(new QLabel("Hold delay:", content));
    auto* holdValLbl = new QLabel(QString("%1 s").arg(snapMs / 1000.0, 0, 'f', 2), content);
    holdValLbl->setStyleSheet("color: #2563EB; font-weight: 600;");
    holdRow->addStretch(1);
    holdRow->addWidget(holdValLbl);
    layout->addLayout(holdRow);

    auto* holdSlider = new QSlider(Qt::Horizontal, content);
    holdSlider->setRange(200, 1200);
    holdSlider->setSingleStep(50);
    holdSlider->setValue(snapMs);
    holdSlider->setEnabled(snapOn);
    layout->addWidget(holdSlider);

    connect(snapCb, &QCheckBox::toggled, this, [this, holdSlider](bool on) {
        m_canvas->setLineSnapEnabled(on);
        m_settings->setLineSnapEnabled(on);
        holdSlider->setEnabled(on);
    });
    connect(holdSlider, &QSlider::valueChanged, this, [this, holdValLbl](int ms) {
        holdValLbl->setText(QString("%1 s").arg(ms / 1000.0, 0, 'f', 2));
        m_canvas->setLineSnapHoldMs(ms);
        m_settings->setLineSnapHoldMs(ms);
    });

    // --- STYLUS BUTTONS (brand-agnostic) ---
    addHeader("STYLUS BUTTONS");
    const bool toggleMode = m_settings->stylusToggleMode();
    m_canvas->setPenButtonToggleMode(toggleMode);
    auto* toggleCb = new QCheckBox("Single press toggles tool", content);
    toggleCb->setToolTip("Checked: tap button once to switch tool, tap again to return to Pen.\nUnchecked: hold button while touching screen.");
    toggleCb->setChecked(toggleMode);
    layout->addWidget(toggleCb);
    connect(toggleCb, &QCheckBox::toggled, this, [this](bool on) {
        m_canvas->setPenButtonToggleMode(on);
        m_settings->setStylusToggleMode(on);
    });

    m_bindings[0] = m_settings->stylusBinding(0, static_cast<int>(Qt::RightButton), PenButtonAction::Eraser);
    m_bindings[1] = m_settings->stylusBinding(1, static_cast<int>(Qt::MiddleButton), PenButtonAction::LassoSelect);
    m_bindings[2] = m_settings->stylusBinding(2, -1, PenButtonAction::Eraser);
    for (int i = 0; i < 3; ++i) {
        m_canvas->setPenButtonBinding(i, m_bindings[i].code, m_bindings[i].action);
    }

    for (int i = 0; i < 2; ++i) {
        auto* headerRow = new QHBoxLayout();
        headerRow->addWidget(new QLabel(QString("Button %1:").arg(i + 1), content));
        auto* detBtn = new QPushButton("Detect", content);
        detBtn->setToolTip("Click, then press that button on your pen over the canvas");
        detBtn->setFixedHeight(26);
        m_detectBtns[i] = detBtn;
        headerRow->addWidget(detBtn);
        layout->addLayout(headerRow);

        auto* infoLbl = new QLabel(QString("Signal: %1").arg(Icons::bindCodeLabel(m_bindings[i].code)), content);
        infoLbl->setStyleSheet("color: #64748B; font-size: 11px;");
        m_bindLabels[i] = infoLbl;
        layout->addWidget(infoLbl);

        auto* actionBox = new QComboBox(content);
        populateActionBox(actionBox, m_bindings[i].action);
        layout->addWidget(actionBox);

        connect(actionBox, &QComboBox::activated, this, [this, i, actionBox](int idx) {
            m_bindings[i].action = static_cast<PenButtonAction>(actionBox->itemData(idx).toInt());
            m_settings->setStylusAction(i, m_bindings[i].action);
            m_canvas->setPenButtonBinding(i, m_bindings[i].code, m_bindings[i].action);
        });
        connect(detBtn, &QPushButton::clicked, this, [this, i]() {
            m_canvas->startDetectPenButton(i + 1);
            m_detectBtns[i]->setText("Press pen…");
            m_detectBtns[1 - i]->setText("Detect");
        });
    }

    layout->addWidget(new QLabel("Tail / Inverted Eraser:", content));
    auto* tailBox = new QComboBox(content);
    populateActionBox(tailBox, m_bindings[2].action);
    layout->addWidget(tailBox);
    connect(tailBox, &QComboBox::activated, this, [this, tailBox](int idx) {
        m_bindings[2].action = static_cast<PenButtonAction>(tailBox->itemData(idx).toInt());
        m_settings->setStylusAction(2, m_bindings[2].action);
        m_canvas->setPenButtonBinding(2, m_bindings[2].code, m_bindings[2].action);
    });

    connect(m_canvas, &Canvas::penButtonDetected, this,
            [this](int slot, int bindCode, const QString& label) {
        const int idx = slot - 1;
        if (idx >= 0 && idx < 2) {
            m_bindings[idx].code = bindCode;
            m_settings->setStylusCode(idx, bindCode);
            m_canvas->setPenButtonBinding(idx, m_bindings[idx].code, m_bindings[idx].action);
            m_bindLabels[idx]->setText(QString("Signal: %1").arg(label));
            m_detectBtns[idx]->setText("Detect");
        }
    });

    layout->addStretch(1);

    // Block accidental 2-finger trackpad / wheel changes on ALL sliders, combos & spinboxes
    // inside Note Settings, AND prevent combo boxes from widening the drawer horizontally!
    auto* wheelGuard = new WheelScrollGuard(content);
    for (auto* w : content->findChildren<QWidget*>()) {
        if (auto* cb = qobject_cast<QComboBox*>(w)) {
            cb->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            cb->setMinimumContentsLength(8);
            cb->setFocusPolicy(Qt::StrongFocus);
            cb->installEventFilter(wheelGuard);
        } else if (qobject_cast<QAbstractSlider*>(w) && !qobject_cast<QScrollBar*>(w)) {
            w->setFocusPolicy(Qt::StrongFocus);
            w->installEventFilter(wheelGuard);
        } else if (qobject_cast<QAbstractSpinBox*>(w)) {
            w->setFocusPolicy(Qt::StrongFocus);
            w->installEventFilter(wheelGuard);
        }
    }

    scroll->setWidget(content);
    scroll->syncContentWidth();

    outerLayout->addWidget(scroll, 1);
}

void SettingsDrawer::populateActionBox(QComboBox* box, PenButtonAction current) {
    box->addItem("None",             static_cast<int>(PenButtonAction::None));
    box->addItem("Eraser",           static_cast<int>(PenButtonAction::Eraser));
    box->addItem("Lasso (Select)",   static_cast<int>(PenButtonAction::LassoSelect));
    box->addItem("Pan Canvas",       static_cast<int>(PenButtonAction::Pan));
    box->addItem("Open Pen Menu",    static_cast<int>(PenButtonAction::OpenPenPopup));
    box->addItem("Open Eraser Menu", static_cast<int>(PenButtonAction::OpenEraserPopup));
    for (int i = 0; i < box->count(); ++i) {
        if (box->itemData(i).toInt() == static_cast<int>(current)) {
            box->setCurrentIndex(i);
            break;
        }
    }
}

void SettingsDrawer::refreshCurrentPageUi() {
    if (m_syncPageOverrideUi) {
        m_syncPageOverrideUi();
    }
}
