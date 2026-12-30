#include "ui/MainWindow.h"
#include "canvas/Canvas.h"
#include "ui/Icons.h"
#include "ui/SettingsDrawer.h"
#include "ui/ToolDialogs.h"

#include <QBoxLayout>
#include <QButtonGroup>
#include <QEasingCurve>
#include <QEvent>
#include <QFrame>
#include <QKeySequence>
#include <QLayout>
#include <QMenu>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>

#include <cmath>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr int kEdgeMargin = 14;
constexpr int kDrawerTopPx = 58;
constexpr int kDrawerBottomMargin = 14;
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle("NoteApp");
    resize(1140, 800);

    m_currentEdge = m_settings.barEdge();
    m_penPresets = m_settings.penPresets();

    // Sibling container so overlay controls & pen badges are never children of Canvas
    // (guarantees every button is 100% clickable by stylus with zero stray dots!).
    m_workspace = new QWidget(this);
    setCentralWidget(m_workspace);

    m_canvas = new Canvas(m_workspace);
    m_canvas->setZoom(m_settings.savedZoom());
    m_canvas->setZoomLocked(m_settings.zoomLocked());
    m_canvas->setPenColor(m_settings.penColor());
    m_canvas->setPenWidthMm(m_settings.penWidthMm());
    m_canvas->setEraserRadiusMm(m_settings.eraserRadiusMm());
    m_canvas->setEraserMode(m_settings.eraserMode());
    m_canvas->setGeometry(m_workspace->rect());

    buildFloatingPill();
    buildCornerButtons();
    buildPenStrip();

    // Floating right-side Settings drawer with smooth slide animation (ZERO Canvas resize!).
    m_settingsDrawer = new SettingsDrawer(m_canvas, &m_settings, m_workspace);
    m_settingsDrawer->hide();

    m_drawerAnim = new QPropertyAnimation(m_settingsDrawer, "pos", this);
    m_drawerAnim->setDuration(190);
    m_drawerAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_drawerAnim, &QPropertyAnimation::finished, this, [this]() {
        if (!m_drawerOpen) {
            m_settingsDrawer->hide();
        }
    });

    connect(m_settingsDrawer, &SettingsDrawer::barEdgeChanged, this, [this](BarEdge edge) {
        m_currentEdge = edge;
        applyPillLayout();
    });
    connect(m_settingsDrawer, &SettingsDrawer::closeRequested, this, [this]() {
        setDrawerOpen(false);
    });
    connect(m_gearBtn, &QPushButton::clicked, this, [this](bool checked) {
        setDrawerOpen(checked);
    });

    connect(m_canvas, &Canvas::toolModeChanged, this, [this](ToolMode mode) {
        switch (mode) {
        case ToolMode::Pen:    m_penBtn->setChecked(true); break;
        case ToolMode::Eraser: m_eraserBtn->setChecked(true); break;
        case ToolMode::Lasso:  m_lassoBtn->setChecked(true); break;
        }
    });
    connect(m_canvas, &Canvas::penPopupRequested, this, &MainWindow::openPenPopup);
    connect(m_canvas, &Canvas::eraserPopupRequested, this, &MainWindow::openEraserPopup);

    auto* toggleFs = new QShortcut(QKeySequence(Qt::Key_F11), this);
    connect(toggleFs, &QShortcut::activated, this, [this]() {
        setFullScreenMode(!isFullScreen());
    });
    auto* exitFs = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(exitFs, &QShortcut::activated, this, [this]() {
        if (m_drawerOpen) {
            setDrawerOpen(false);
        } else if (isFullScreen()) {
            setFullScreenMode(false);
        }
    });

    m_workspace->installEventFilter(this);

    rebuildPenBadges();
    applyPillLayout();
    setFullScreenMode(true);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_workspace && event->type() == QEvent::Resize) {
        repositionOverlays();
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::buildFloatingPill() {
    m_pillBar = new QFrame(m_workspace);
    m_pillBar->setObjectName("pillBar");
    m_pillBar->setStyleSheet(
        "QFrame#pillBar {"
        "  background-color: #FFFFFF;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 22px;"
        "}"
        "QPushButton {"
        "  background: transparent;"
        "  color: #0F172A;"
        "  border: 1px solid transparent;"
        "  border-radius: 15px;"
        "  padding: 6px 14px;"
        "  font-size: 13px;"
        "  font-weight: 500;"
        "}"
        "QPushButton:hover { background: #F1F5F9; border-color: #E2E8F0; }"
        "QPushButton:checked { background: #1E293B; color: #FFFFFF; border-color: #1E293B; }");

    m_pillLayout = new QBoxLayout(QBoxLayout::LeftToRight, m_pillBar);
    m_pillLayout->setSizeConstraint(QLayout::SetFixedSize);
    m_pillLayout->setContentsMargins(8, 6, 8, 6);
    m_pillLayout->setSpacing(4);

    m_penBtn = new QPushButton("Pen", m_pillBar);
    m_eraserBtn = new QPushButton("Eraser", m_pillBar);
    m_lassoBtn = new QPushButton("Lasso", m_pillBar);
    m_lassoBtn->setToolTip("Draw a loop around strokes to select & move them (Delete removes selected)");

    for (auto* b : {m_penBtn, m_eraserBtn, m_lassoBtn}) {
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
    }
    m_penBtn->setChecked(true);

    auto* toolGroup = new QButtonGroup(this);
    toolGroup->setExclusive(true);
    toolGroup->addButton(m_penBtn);
    toolGroup->addButton(m_eraserBtn);
    toolGroup->addButton(m_lassoBtn);

    m_pillLayout->addWidget(m_penBtn);
    m_pillLayout->addWidget(m_eraserBtn);
    m_pillLayout->addWidget(m_lassoBtn);

    connect(m_penBtn, &QPushButton::clicked, this, &MainWindow::openPenPopup);
    connect(m_eraserBtn, &QPushButton::clicked, this, &MainWindow::openEraserPopup);
    connect(m_lassoBtn, &QPushButton::clicked, m_canvas, [this]() {
        m_canvas->setToolMode(ToolMode::Lasso);
    });
}

void MainWindow::buildCornerButtons() {
    const QString cornerStyle =
        "QPushButton {"
        "  background-color: rgba(31, 41, 55, 175);"
        "  border: none;"
        "  border-radius: 18px;"
        "}"
        "QPushButton:hover { background-color: rgba(31, 41, 55, 220); }"
        "QPushButton:checked { background-color: #2563EB; }";

    m_gearBtn = new QPushButton(m_workspace);
    m_gearBtn->setFixedSize(36, 36);
    m_gearBtn->setIconSize(QSize(20, 20));
    m_gearBtn->setIcon(Icons::makeGearIcon());
    m_gearBtn->setCheckable(true);
    m_gearBtn->setCursor(Qt::PointingHandCursor);
    m_gearBtn->setFocusPolicy(Qt::NoFocus);
    m_gearBtn->setToolTip("Open note settings panel");
    m_gearBtn->setStyleSheet(cornerStyle);

    m_fullscreenBtn = new QPushButton(m_workspace);
    m_fullscreenBtn->setFixedSize(36, 36);
    m_fullscreenBtn->setIconSize(QSize(20, 20));
    m_fullscreenBtn->setIcon(Icons::makeFullscreenIcon(true));
    m_fullscreenBtn->setCursor(Qt::PointingHandCursor);
    m_fullscreenBtn->setFocusPolicy(Qt::NoFocus);
    m_fullscreenBtn->setToolTip("Exit Full Screen (F11 / Esc)");
    m_fullscreenBtn->setStyleSheet(cornerStyle);

    connect(m_fullscreenBtn, &QPushButton::clicked, this, [this]() {
        setFullScreenMode(!isFullScreen());
    });

    // Always-visible bottom-left Center pill (sibling of Canvas -> zero stray dots).
    m_centerBtn = new QPushButton("Center", m_workspace);
    m_centerBtn->setFixedSize(78, 32);
    m_centerBtn->setCursor(Qt::PointingHandCursor);
    m_centerBtn->setFocusPolicy(Qt::NoFocus);
    m_centerBtn->setToolTip(
        "Return to center (Ctrl+Home)\n"
        "• Infinite (↓ ← →): recenters left/right only\n"
        "• Infinite / A4 / Custom: recenters all directions");
    m_centerBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: rgba(37, 99, 235, 220);"
        "  color: #FFFFFF;"
        "  font-size: 12px;"
        "  font-weight: 600;"
        "  border: none;"
        "  border-radius: 16px;"
        "}"
        "QPushButton:hover { background-color: rgba(29, 78, 216, 240); }");
    connect(m_centerBtn, &QPushButton::clicked, m_canvas, &Canvas::goToCenter);
}

void MainWindow::buildPenStrip() {
    m_penStrip = new QWidget(m_workspace);
    m_penStrip->setStyleSheet("background: transparent;");
    m_penStripLayout = new QVBoxLayout(m_penStrip);
    m_penStripLayout->setSizeConstraint(QLayout::SetFixedSize);
    m_penStripLayout->setContentsMargins(6, 6, 6, 6);
    m_penStripLayout->setSpacing(10);
}

void MainWindow::refreshBadgeIcons() {
    for (int i = 0; i < m_badgeButtons.size() && i < m_penPresets.size(); ++i) {
        m_badgeButtons[i]->setIcon(
            Icons::makePenBadgeIcon(m_penPresets[i].color, m_penPresets[i].widthMm, i == m_activeChipIndex));
    }
}

void MainWindow::rebuildPenBadges() {
    m_badgeButtons.clear();
    while (QLayoutItem* item = m_penStripLayout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }

    for (int i = 0; i < m_penPresets.size(); ++i) {
        const PenPreset preset = m_penPresets[i];
        auto* badge = new QPushButton(m_penStrip);
        badge->setFixedSize(44, 44);
        badge->setIconSize(QSize(42, 42));
        badge->setIcon(Icons::makePenBadgeIcon(preset.color, preset.widthMm, i == m_activeChipIndex));
        badge->setCursor(Qt::PointingHandCursor);
        badge->setFocusPolicy(Qt::NoFocus);
        badge->setToolTip(QString("Color %1 • %2 mm\n(Right-click to remove)")
                              .arg(preset.color.name())
                              .arg(preset.widthMm, 0, 'f', 2));
        badge->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; }");
        badge->setContextMenuPolicy(Qt::CustomContextMenu);

        connect(badge, &QPushButton::clicked, this, [this, i, preset]() {
            m_activeChipIndex = i;
            m_canvas->setPenColor(preset.color);
            m_canvas->setPenWidthMm(preset.widthMm);
            m_canvas->setToolMode(ToolMode::Pen);
            m_penBtn->setChecked(true);
            m_settings.setPenColor(preset.color);
            m_settings.setPenWidthMm(preset.widthMm);
            refreshBadgeIcons();
        });
        connect(badge, &QPushButton::customContextMenuRequested, badge, [this, badge, i](const QPoint& pos) {
            QMenu menu(badge);
            QAction* removeAct = menu.addAction("Remove Pen");
            if (menu.exec(badge->mapToGlobal(pos)) == removeAct) {
                m_penPresets.removeAt(i);
                if (m_activeChipIndex == i) {
                    m_activeChipIndex = -1;
                } else if (m_activeChipIndex > i) {
                    --m_activeChipIndex;
                }
                m_settings.setPenPresets(m_penPresets);
                rebuildPenBadges();
            }
        });

        m_badgeButtons.append(badge);
        m_penStripLayout->addWidget(badge, 0, Qt::AlignHCenter);
    }

    m_penStrip->setVisible(!m_penPresets.isEmpty());
    m_penStripLayout->activate();
    repositionOverlays();
}

void MainWindow::applyPillLayout() {
    const bool vertical = (m_currentEdge == BarEdge::Left || m_currentEdge == BarEdge::Right);
    m_pillLayout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_pillBar->adjustSize();
    repositionOverlays();
}

void MainWindow::repositionOverlays() {
    m_canvas->setGeometry(m_workspace->rect());
    m_pillBar->adjustSize();
    const int pw = m_pillBar->width();
    const int ph = m_pillBar->height();
    const int cw = m_workspace->width();
    const int ch = m_workspace->height();

    switch (m_currentEdge) {
    case BarEdge::Bottom: m_pillBar->move((cw - pw) / 2, ch - ph - kEdgeMargin); break;
    case BarEdge::Left:   m_pillBar->move(kEdgeMargin, (ch - ph) / 2); break;
    case BarEdge::Right:  m_pillBar->move(cw - pw - kEdgeMargin, (ch - ph) / 2); break;
    case BarEdge::Top:
    default:              m_pillBar->move((cw - pw) / 2, kEdgeMargin); break;
    }
    m_pillBar->raise();

    m_penStrip->adjustSize();
    const int leftX = (m_currentEdge == BarEdge::Left) ? (kEdgeMargin + pw + 10) : kEdgeMargin;
    m_penStrip->move(leftX, (ch - m_penStrip->height()) / 2);
    m_penStrip->raise();

    m_fullscreenBtn->move(cw - m_fullscreenBtn->width() - kEdgeMargin, kEdgeMargin);
    m_gearBtn->move(m_fullscreenBtn->x() - m_gearBtn->width() - 8, kEdgeMargin);
    m_fullscreenBtn->raise();
    m_gearBtn->raise();

    m_centerBtn->move(kEdgeMargin, ch - m_centerBtn->height() - kEdgeMargin);
    m_centerBtn->raise();

    // Keep Settings drawer sized cleanly right below the top-right buttons.
    if (m_settingsDrawer) {
        const int maxDrawerH = std::max(120, ch - kDrawerTopPx - kDrawerBottomMargin);
        m_settingsDrawer->setFixedHeight(maxDrawerH);
        const int targetX = m_drawerOpen ? (cw - m_settingsDrawer->width() - kEdgeMargin)
                                         : (cw + 12);
        if (m_drawerAnim->state() != QAbstractAnimation::Running) {
            m_settingsDrawer->move(targetX, kDrawerTopPx);
        }
        m_settingsDrawer->raise();
    }
}

void MainWindow::setDrawerOpen(bool open) {
    if (m_drawerOpen == open) {
        m_gearBtn->setChecked(open);
        return;
    }
    m_drawerOpen = open;
    m_gearBtn->setChecked(open);

    const int cw = m_workspace->width();
    const int ch = m_workspace->height();
    const int maxDrawerH = std::max(120, ch - kDrawerTopPx - kDrawerBottomMargin);
    m_settingsDrawer->setFixedHeight(maxDrawerH);

    const QPoint openPos(cw - m_settingsDrawer->width() - kEdgeMargin, kDrawerTopPx);
    const QPoint closedPos(cw + 12, kDrawerTopPx);

    m_drawerAnim->stop();
    if (open) {
        if (!m_settingsDrawer->isVisible()) {
            m_settingsDrawer->move(closedPos);
            m_settingsDrawer->show();
        }
        m_settingsDrawer->raise();
        m_drawerAnim->setEasingCurve(QEasingCurve::OutCubic);
        m_drawerAnim->setStartValue(m_settingsDrawer->pos());
        m_drawerAnim->setEndValue(openPos);
    } else {
        m_drawerAnim->setEasingCurve(QEasingCurve::InCubic);
        m_drawerAnim->setStartValue(m_settingsDrawer->pos());
        m_drawerAnim->setEndValue(closedPos);
    }
    m_drawerAnim->start();
}

void MainWindow::setFullScreenMode(bool full) {
    if (full) {
        if (isMaximized()) {
            showNormal();
        }
        setWindowState((windowState() & ~Qt::WindowMaximized) | Qt::WindowFullScreen);
        showFullScreen();

#ifdef Q_OS_WIN
        if (HWND hwnd = reinterpret_cast<HWND>(winId())) {
            LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
            SetWindowLongPtrW(hwnd, GWL_STYLE, style);

            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                SetWindowPos(hwnd, nullptr,
                             mi.rcMonitor.left, mi.rcMonitor.top,
                             mi.rcMonitor.right - mi.rcMonitor.left,
                             mi.rcMonitor.bottom - mi.rcMonitor.top,
                             SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            } else {
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            }
        }
#endif
        raise();
        activateWindow();
    } else {
#ifdef Q_OS_WIN
        if (HWND hwnd = reinterpret_cast<HWND>(winId())) {
            LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            style |= (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
            SetWindowLongPtrW(hwnd, GWL_STYLE, style);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
#endif
        setWindowState(windowState() & ~Qt::WindowFullScreen);
        showNormal();
    }
    m_fullscreenBtn->setIcon(Icons::makeFullscreenIcon(full));
    m_fullscreenBtn->setToolTip(full ? "Exit Full Screen (F11 / Esc)" : "Enter Full Screen (F11)");
    repositionOverlays();
}

void MainWindow::openPenPopup() {
    m_canvas->setToolMode(ToolMode::Pen);
    m_penBtn->setChecked(true);

    QColor color = m_canvas->penColor();
    qreal widthMm = m_canvas->penWidthMm();
    const auto res = ToolDialogs::showPenSettings(this, m_penBtn, m_currentEdge, color, widthMm);

    if (res == ToolDialogs::PenDialogResult::SavedPreset) {
        m_penPresets.append(PenPreset{color, widthMm});
        m_settings.setPenPresets(m_penPresets);
        m_activeChipIndex = m_penPresets.size() - 1;
        m_canvas->setPenColor(color);
        m_canvas->setPenWidthMm(widthMm);
        m_settings.setPenColor(color);
        m_settings.setPenWidthMm(widthMm);
        rebuildPenBadges();
    } else if (res == ToolDialogs::PenDialogResult::Applied) {
        m_canvas->setPenColor(color);
        m_canvas->setPenWidthMm(widthMm);
        m_settings.setPenColor(color);
        m_settings.setPenWidthMm(widthMm);
        m_activeChipIndex = -1;
        for (int i = 0; i < m_penPresets.size(); ++i) {
            if (m_penPresets[i].color == color &&
                std::abs(m_penPresets[i].widthMm - widthMm) < 0.02) {
                m_activeChipIndex = i;
                break;
            }
        }
        refreshBadgeIcons();
    }
}

void MainWindow::openEraserPopup() {
    m_canvas->setToolMode(ToolMode::Eraser);
    m_eraserBtn->setChecked(true);

    const auto res = ToolDialogs::showEraserSettings(
        this, m_eraserBtn, m_currentEdge, m_canvas->eraserMode(), m_canvas->eraserRadiusMm());
    if (res.accepted) {
        m_canvas->setEraserMode(res.mode);
        m_canvas->setEraserRadiusMm(res.radiusMm);
        m_settings.setEraserMode(res.mode);
        m_settings.setEraserRadiusMm(res.radiusMm);
    }
}
