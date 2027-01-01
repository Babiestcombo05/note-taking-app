#include "ui/MainWindow.h"
#include "canvas/Canvas.h"
#include "core/AudioManager.h"
#include "core/NoteExporter.h"
#include "core/NoteStorage.h"
#include "core/StickerStore.h"
#include "ui/Icons.h"
#include "ui/LeftToolSidebar.h"
#include "ui/LibraryView.h"
#include "ui/PageManagerDialog.h"
#include "ui/SettingsDrawer.h"
#include "ui/ToolDialogs.h"

#include <QApplication>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDate>
#include <QDesktopServices>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QEasingCurve>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QImage>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPdfDocument>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRadioButton>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QUrl>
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
    m_markerPresets = m_settings.markerPresets();
    m_stickers = StickerStore::loadAll();

    // Stacked layout: page 0 = Library Home Screen, page 1 = Note Editor Workspace.
    m_stack = new QStackedWidget(this);
    setCentralWidget(m_stack);

    m_libraryView = new LibraryView(&m_settings, m_stack);
    m_stack->addWidget(m_libraryView);

    // Sibling container so overlay controls & pen badges are never children of Canvas
    // (guarantees every button is 100% clickable by stylus with zero stray dots!).
    m_workspace = new QWidget(m_stack);
    m_stack->addWidget(m_workspace);
    m_stack->setCurrentWidget(m_libraryView);

    connect(m_libraryView, &LibraryView::openNoteRequested, this, &MainWindow::openNoteFile);
    connect(m_libraryView, &LibraryView::newNoteRequested, this, &MainWindow::createNewNoteInFolder);
    connect(m_libraryView, &LibraryView::importPdfRequested, this, &MainWindow::importPdfAsNewNote);
    connect(m_libraryView, &LibraryView::fullScreenToggleRequested, this, [this]() {
        setFullScreenMode(!isFullScreen());
    });

    m_autoSaveTimer.setSingleShot(true);
    m_autoSaveTimer.setInterval(2500);
    connect(&m_autoSaveTimer, &QTimer::timeout, this, &MainWindow::saveCurrentNote);

    m_canvas = new Canvas(m_workspace);
    m_canvas->setZoom(m_settings.savedZoom());
    m_canvas->setZoomLocked(m_settings.zoomLocked());
    m_canvas->setPenColor(m_settings.penColor());
    m_canvas->setPenWidthMm(m_settings.penWidthMm());
    m_canvas->setPenType(m_settings.penType());
    m_canvas->setPressureSensitivity(m_settings.pressureSensitivity());
    m_canvas->setStabilization(m_settings.stabilization());
    m_canvas->setPenLineStyle(m_settings.penLineStyle());
    m_canvas->setPaperBgColor(m_settings.paperBgColor(), false);
    m_canvas->setPatternColor(m_settings.patternColor(), false);
    m_canvas->setMarkerColor(m_settings.markerColor());
    m_canvas->setMarkerWidthMm(m_settings.markerWidthMm());
    m_canvas->setMarkerShape(m_settings.markerShape());
    m_canvas->setMarkerMode(m_settings.markerMode());
    m_canvas->setLaserColor(m_settings.laserColor());
    m_canvas->setLaserHoldMs(m_settings.laserHoldMs());
    m_canvas->setEraserRadiusMm(m_settings.eraserRadiusMm());
    m_canvas->setEraserMode(m_settings.eraserMode());
    m_canvas->setGeometry(m_workspace->rect());

    buildFloatingPill();
    buildAudioBar();
    buildSelectionBar();
    buildCornerButtons();
    buildLeftToolRail();
    buildPenStrip();
    buildTrashOverlay();

    // Floating left-side Advanced Tools Sidebar (Calculator, AI, Timer...) with smooth slide animation!
    m_leftSidebar = new LeftToolSidebar(m_canvas, &m_settings, m_workspace);
    m_leftSidebar->hide();
    m_leftSidebarAnim = new QPropertyAnimation(m_leftSidebar, "pos", this);
    m_leftSidebarAnim->setDuration(190);
    m_leftSidebarAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_leftSidebarAnim, &QPropertyAnimation::finished, this, [this]() {
        if (!m_leftSidebarOpen) {
            m_leftSidebar->hide();
        }
    });
    connect(m_leftSidebar, &LeftToolSidebar::closeRequested, this, [this]() {
        setLeftSidebarOpen(false);
    });
    connect(m_leftSidebar, &LeftToolSidebar::activeToolChanged, this, [this](LeftToolSidebar::Tool) {
        refreshLeftRailIcons();
    });
    connect(m_leftSidebar, &LeftToolSidebar::insertImageRequested, this,
            [this](const QImage& img, const QString& toastLabel) {
                m_canvas->insertImage(img, toastLabel);
            });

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
    connect(m_settingsDrawer, &SettingsDrawer::exportNoteRequested, this, &MainWindow::openExportDialog);
    connect(m_settingsDrawer, &SettingsDrawer::managePagesRequested, this, &MainWindow::openPageManager);
    connect(m_settingsDrawer, &SettingsDrawer::closeRequested, this, [this]() {
        setDrawerOpen(false);
    });
    connect(m_gearBtn, &QPushButton::clicked, this, [this](bool checked) {
        setDrawerOpen(checked);
    });

    connect(m_canvas, &Canvas::toolModeChanged, this, [this](ToolMode mode) {
        switch (mode) {
        case ToolMode::Pen:    m_penBtn->setChecked(true); break;
        case ToolMode::Marker: m_markerBtn->setChecked(true); break;
        case ToolMode::Eraser: m_eraserBtn->setChecked(true); break;
        case ToolMode::Lasso:  m_lassoBtn->setChecked(true); break;
        case ToolMode::Laser:  m_laserBtn->setChecked(true); break;
        }
    });
    connect(m_canvas, &Canvas::penPopupRequested, this, &MainWindow::openPenPopup);
    connect(m_canvas, &Canvas::eraserPopupRequested, this, &MainWindow::openEraserPopup);
    connect(m_canvas, &Canvas::selectionUiChanged, this, &MainWindow::updateSelectionBar);
    connect(m_canvas, &Canvas::undoRedoStateChanged, this, [this](bool canUndo, bool canRedo) {
        m_undoBtn->setEnabled(canUndo);
        m_redoBtn->setEnabled(canRedo);
    });
    connect(m_canvas, &Canvas::paperStyleChanged, this, &MainWindow::updatePagesButton);
    connect(m_canvas, &Canvas::pageCountChanged, this, [this](int) { updatePagesButton(); });
    connect(m_canvas, &Canvas::documentModified, this, [this]() {
        m_noteDirty = true;
        if (!m_currentNotePath.isEmpty()) {
            m_autoSaveTimer.start();
        }
    });

    auto* saveShortcut = new QShortcut(QKeySequence::Save, this);
    connect(saveShortcut, &QShortcut::activated, this, [this]() {
        if (m_stack->currentWidget() == m_workspace && !m_currentNotePath.isEmpty()) {
            m_autoSaveTimer.stop();
            saveCurrentNote();
            m_canvas->showToastMessage("Note saved");
        }
    });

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
        return QMainWindow::eventFilter(watched, event);
    }

    auto* btn = qobject_cast<QPushButton*>(watched);
    if (btn && btn->property("presetIdx").isValid()) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(event);
            if (me->button() == Qt::LeftButton) {
                m_dragSourceBtn = btn;
                m_dragIsMarker = btn->property("isMarker").toBool();
                m_dragIndex = btn->property("presetIdx").toInt();
                m_dragPressGlobal = me->globalPosition().toPoint();
                m_badgeDragActive = false;
                m_suppressNextBadgeClick = false;
                m_badgeHoldTimer.start(240);
            }
        } else if (event->type() == QEvent::MouseMove) {
            auto* me = static_cast<QMouseEvent*>(event);
            const QPoint gp = me->globalPosition().toPoint();
            if (m_badgeDragActive) {
                updateBadgeDrag(gp);
                return true;
            }
            if (m_badgeHoldTimer.isActive() && m_dragSourceBtn == btn &&
                (gp - m_dragPressGlobal).manhattanLength() > 14) {
                m_badgeHoldTimer.stop();
                startBadgeDrag(gp);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            m_badgeHoldTimer.stop();
            if (m_badgeDragActive) {
                finishBadgeDrag(m_trashHovered);
                return true;
            }
            m_dragSourceBtn = nullptr;
        }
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
        "  border-radius: 28px;"
        "}"
        "QPushButton {"
        "  background: transparent;"
        "  border: 1.5px solid transparent;"
        "  border-radius: 22px;"
        "  padding: 0px;"
        "}"
        "QPushButton:hover { background: #F1F5F9; border-color: #E2E8F0; }"
        "QPushButton:checked { background: #EFF6FF; border-color: #93C5FD; }");

    m_pillLayout = new QBoxLayout(QBoxLayout::LeftToRight, m_pillBar);
    m_pillLayout->setSizeConstraint(QLayout::SetFixedSize);
    m_pillLayout->setContentsMargins(7, 6, 7, 6);
    m_pillLayout->setSpacing(6);

    m_penBtn = new QPushButton(m_pillBar);
    m_penBtn->setIcon(Icons::makePenToolIcon(m_canvas->penColor()));
    m_penBtn->setToolTip("Pen (click for type, color, size & Advanced Options)");

    m_markerBtn = new QPushButton(m_pillBar);
    m_markerBtn->setIcon(Icons::makeMarkerToolIcon(m_canvas->markerColor()));
    m_markerBtn->setToolTip("Marker (click for size, color, shape, Free & Vectorial mode)");

    m_eraserBtn = new QPushButton(m_pillBar);
    m_eraserBtn->setIcon(Icons::makeEraserToolIcon());
    m_eraserBtn->setToolTip("Eraser (click for mode & size)");

    m_lassoBtn = new QPushButton(m_pillBar);
    m_lassoBtn->setIcon(Icons::makeLassoToolIcon());
    m_lassoBtn->setToolTip("Lasso — select strokes to move, rotate, copy, duplicate or save as Sticker");

    m_laserBtn = new QPushButton(m_pillBar);
    m_laserBtn->setIcon(Icons::makeLaserToolIcon(m_canvas->laserColor()));
    m_laserBtn->setToolTip("Laser Pointer — glowing trail that fades out when you stop writing (tap again for color/delay)");

    m_shapesBtn = new QPushButton(m_pillBar);
    m_shapesBtn->setIcon(Icons::makeShapesToolIcon(m_canvas->penColor()));
    m_shapesBtn->setToolTip("Geometric Shapes — insert squares, rectangles, circles, regular polygons, arrows & XY axes");

    m_stickerBtn = new QPushButton(m_pillBar);
    m_stickerBtn->setIcon(Icons::makeStickerToolIcon());
    m_stickerBtn->setToolTip("Stickers — insert saved stroke groups onto the page");

    m_audioBtn = new QPushButton(m_pillBar);
    m_audioBtn->setIcon(Icons::makeMicToolIcon(false));
    m_audioBtn->setToolTip("Audio Recording & Synchronized Ink Replay");

    for (auto* b : {m_penBtn, m_markerBtn, m_eraserBtn, m_lassoBtn, m_laserBtn}) {
        b->setFixedSize(44, 44);
        b->setIconSize(QSize(30, 30));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
    }
    for (auto* b : {m_shapesBtn, m_stickerBtn, m_audioBtn}) {
        b->setFixedSize(44, 44);
        b->setIconSize(QSize(30, 30));
        b->setCheckable(false);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
    }
    m_penBtn->setChecked(true);

    auto* toolGroup = new QButtonGroup(this);
    toolGroup->setExclusive(true);
    toolGroup->addButton(m_penBtn);
    toolGroup->addButton(m_markerBtn);
    toolGroup->addButton(m_eraserBtn);
    toolGroup->addButton(m_lassoBtn);
    toolGroup->addButton(m_laserBtn);

    m_pillLayout->addWidget(m_penBtn);
    m_pillLayout->addWidget(m_markerBtn);
    m_pillLayout->addWidget(m_eraserBtn);
    m_pillLayout->addWidget(m_lassoBtn);
    m_pillLayout->addWidget(m_laserBtn);
    m_pillLayout->addWidget(m_shapesBtn);
    m_pillLayout->addWidget(m_stickerBtn);
    m_pillLayout->addWidget(m_audioBtn);

    // Tap once to switch tool; tap again while already active to open its settings popup!
    connect(m_penBtn, &QPushButton::clicked, this, [this]() {
        if (m_canvas->toolMode() == ToolMode::Pen) {
            openPenPopup();
        } else {
            m_canvas->setToolMode(ToolMode::Pen);
        }
    });
    connect(m_markerBtn, &QPushButton::clicked, this, [this]() {
        if (m_canvas->toolMode() == ToolMode::Marker) {
            openMarkerPopup();
        } else {
            m_canvas->setToolMode(ToolMode::Marker);
        }
    });
    connect(m_eraserBtn, &QPushButton::clicked, this, [this]() {
        if (m_canvas->toolMode() == ToolMode::Eraser) {
            openEraserPopup();
        } else {
            m_canvas->setToolMode(ToolMode::Eraser);
        }
    });
    connect(m_lassoBtn, &QPushButton::clicked, m_canvas, [this]() {
        m_canvas->setToolMode(ToolMode::Lasso);
    });
    connect(m_laserBtn, &QPushButton::clicked, this, [this]() {
        if (m_canvas->toolMode() == ToolMode::Laser) {
            openLaserPopup();
        } else {
            m_canvas->setToolMode(ToolMode::Laser);
        }
    });
    connect(m_shapesBtn, &QPushButton::clicked, this, &MainWindow::openShapePicker);
    connect(m_stickerBtn, &QPushButton::clicked, this, &MainWindow::openStickerPicker);
    connect(m_audioBtn, &QPushButton::clicked, this, &MainWindow::toggleAudioBar);
}

void MainWindow::buildAudioBar() {
    m_audioManager = new AudioManager(this);

    m_audioBar = new QFrame(m_workspace);
    m_audioBar->setObjectName("audioBar");
    m_audioBar->setStyleSheet(
        "QFrame#audioBar {"
        "  background-color: rgba(255, 255, 255, 245);"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 22px;"
        "}"
        "QLabel { color: #334155; font-size: 12px; font-weight: 600; background: transparent; }"
        "QComboBox {"
        "  background: #F1F5F9; color: #0F172A; border: 1px solid #CBD5E1;"
        "  border-radius: 10px; padding: 3px 8px; font-size: 11.5px; font-weight: 600;"
        "}"
        "QSlider::groove:horizontal { height: 5px; background: #E2E8F0; border-radius: 2.5px; }"
        "QSlider::sub-page:horizontal { background: #2563EB; border-radius: 2.5px; }"
        "QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; "
        "  background: #2563EB; border: 2px solid #FFFFFF; border-radius: 7px; }");

    auto* row = new QHBoxLayout(m_audioBar);
    row->setContentsMargins(10, 6, 10, 6);
    row->setSpacing(8);

    m_audioRecBtn = new QPushButton("● Rec", m_audioBar);
    m_audioRecBtn->setFixedHeight(30);
    m_audioRecBtn->setCursor(Qt::PointingHandCursor);
    m_audioRecBtn->setFocusPolicy(Qt::NoFocus);
    m_audioRecBtn->setToolTip("Start / Stop synchronized audio recording");
    connect(m_audioRecBtn, &QPushButton::clicked, this, &MainWindow::toggleAudioRecording);
    row->addWidget(m_audioRecBtn);

    m_audioPlayBtn = new QPushButton("▶ Play", m_audioBar);
    m_audioPlayBtn->setFixedHeight(30);
    m_audioPlayBtn->setCursor(Qt::PointingHandCursor);
    m_audioPlayBtn->setFocusPolicy(Qt::NoFocus);
    m_audioPlayBtn->setToolTip("Play selected recording with synchronized ink reveal");
    m_audioPlayBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; border-radius: 15px; "
        "padding: 0px 13px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #1D4ED8; }"
        "QPushButton:disabled { background: #CBD5E1; color: #64748B; }");
    connect(m_audioPlayBtn, &QPushButton::clicked, this, &MainWindow::toggleAudioPlayback);
    row->addWidget(m_audioPlayBtn);

    m_audioStopPlayBtn = new QPushButton("■", m_audioBar);
    m_audioStopPlayBtn->setFixedSize(28, 28);
    m_audioStopPlayBtn->setCursor(Qt::PointingHandCursor);
    m_audioStopPlayBtn->setFocusPolicy(Qt::NoFocus);
    m_audioStopPlayBtn->setToolTip("Stop replay and show all ink at full opacity");
    m_audioStopPlayBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 14px; font-size: 11px; font-weight: 700; padding: 0px; }"
        "QPushButton:hover { background: #E2E8F0; color: #0F172A; }");
    connect(m_audioStopPlayBtn, &QPushButton::clicked, this, &MainWindow::stopAudioPlayback);
    m_audioStopPlayBtn->hide();
    row->addWidget(m_audioStopPlayBtn);

    m_audioSlider = new QSlider(Qt::Horizontal, m_audioBar);
    m_audioSlider->setFixedWidth(150);
    m_audioSlider->setRange(0, 1000);
    m_audioSlider->setValue(0);
    m_audioSlider->setFocusPolicy(Qt::NoFocus);
    connect(m_audioSlider, &QSlider::sliderPressed, this, [this]() { m_audioSliderDragging = true; });
    connect(m_audioSlider, &QSlider::sliderReleased, this, [this]() {
        m_audioSliderDragging = false;
        m_audioManager->seekMs(m_audioSlider->value());
    });
    connect(m_audioSlider, &QSlider::sliderMoved, this, [this](int val) {
        m_audioManager->seekMs(val);
    });
    row->addWidget(m_audioSlider);

    m_audioTimeLabel = new QLabel("00:00", m_audioBar);
    m_audioTimeLabel->setMinimumWidth(78);
    m_audioTimeLabel->setAlignment(Qt::AlignCenter);
    row->addWidget(m_audioTimeLabel);

    m_audioSpeedBtn = new QPushButton("1×", m_audioBar);
    m_audioSpeedBtn->setFixedSize(40, 26);
    m_audioSpeedBtn->setCursor(Qt::PointingHandCursor);
    m_audioSpeedBtn->setFocusPolicy(Qt::NoFocus);
    m_audioSpeedBtn->setToolTip("Playback speed");
    m_audioSpeedBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #1E293B; border: 1px solid #CBD5E1; "
        "border-radius: 13px; font-size: 11px; font-weight: 700; padding: 0px; }"
        "QPushButton:hover { background: #E2E8F0; }");
    connect(m_audioSpeedBtn, &QPushButton::clicked, this, [this]() {
        static const QList<qreal> speeds = {1.0, 1.25, 1.5, 2.0, 0.75};
        const qreal cur = m_audioManager->playbackRate();
        int idx = 0;
        for (int i = 0; i < speeds.size(); ++i) {
            if (std::abs(speeds[i] - cur) < 0.05) {
                idx = (i + 1) % speeds.size();
                break;
            }
        }
        const qreal next = speeds[idx];
        m_audioManager->setPlaybackRate(next);
        m_audioSpeedBtn->setText(QString("%1×").arg(next, 0, 'g', 3));
    });
    row->addWidget(m_audioSpeedBtn);

    m_audioClipCombo = new QComboBox(m_audioBar);
    m_audioClipCombo->setMaximumWidth(128);
    m_audioClipCombo->setFocusPolicy(Qt::NoFocus);
    connect(m_audioClipCombo, &QComboBox::activated, this, [this](int) {
        if (m_audioManager->isPlaybackActive()) {
            stopAudioPlayback();
            toggleAudioPlayback();
        }
    });
    row->addWidget(m_audioClipCombo);

    m_audioPinBtn = new QPushButton("📌 Stick", m_audioBar);
    m_audioPinBtn->setFixedHeight(28);
    m_audioPinBtn->setCursor(Qt::PointingHandCursor);
    m_audioPinBtn->setFocusPolicy(Qt::NoFocus);
    m_audioPinBtn->setToolTip("Place a movable audio sticker next to your handwritten notes");
    m_audioPinBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #BFDBFE; "
        "border-radius: 14px; padding: 0px 10px; font-size: 11px; font-weight: 700; }"
        "QPushButton:hover { background: #DBEAFE; border-color: #60A5FA; }");
    connect(m_audioPinBtn, &QPushButton::clicked, this, &MainWindow::pinSelectedAudioClip);
    row->addWidget(m_audioPinBtn);

    m_audioDelClipBtn = new QPushButton("🗑", m_audioBar);
    m_audioDelClipBtn->setFixedSize(28, 28);
    m_audioDelClipBtn->setCursor(Qt::PointingHandCursor);
    m_audioDelClipBtn->setFocusPolicy(Qt::NoFocus);
    m_audioDelClipBtn->setToolTip("Delete selected audio recording");
    m_audioDelClipBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #64748B; border: none; border-radius: 14px; font-size: 13px; }"
        "QPushButton:hover { background: #FEF2F2; color: #DC2626; }");
    connect(m_audioDelClipBtn, &QPushButton::clicked, this, &MainWindow::deleteSelectedAudioClip);
    row->addWidget(m_audioDelClipBtn);

    auto* closeAudioBtn = new QPushButton("×", m_audioBar);
    closeAudioBtn->setFixedSize(26, 26);
    closeAudioBtn->setCursor(Qt::PointingHandCursor);
    closeAudioBtn->setFocusPolicy(Qt::NoFocus);
    closeAudioBtn->setToolTip("Hide Audio Bar");
    closeAudioBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #64748B; border: none; "
        "border-radius: 13px; font-size: 16px; font-weight: 600; padding: 0px; }"
        "QPushButton:hover { background: #E2E8F0; color: #0F172A; }");
    connect(closeAudioBtn, &QPushButton::clicked, this, [this]() {
        if (m_audioManager->isPlaybackActive()) {
            stopAudioPlayback();
        }
        m_audioBarVisible = false;
        m_audioBar->hide();
    });
    row->addWidget(closeAudioBtn);

    m_audioBar->hide();

    auto fmtMs = [](qint64 ms) -> QString {
        const qint64 secs = std::max<qint64>(0, ms / 1000);
        return QString("%1:%2").arg(secs / 60, 2, 10, QChar('0')).arg(secs % 60, 2, 10, QChar('0'));
    };

    connect(m_audioManager, &AudioManager::recordingStateChanged, this, [this](bool rec) {
        m_audioBtn->setIcon(Icons::makeMicToolIcon(rec));
        if (rec) {
            m_canvas->setAudioRecordingContext(
                m_audioManager->activeRecordingId(),
                [this]() { return m_audioManager->currentRecordingMs(); });
        } else {
            m_canvas->setAudioRecordingContext(QString(), nullptr);
        }
        refreshAudioBarUi();
    });

    connect(m_audioManager, &AudioManager::recordingElapsedChanged, this, [this, fmtMs](qint64 ms) {
        if (m_audioManager->isRecording()) {
            m_audioTimeLabel->setText(QString("● %1").arg(fmtMs(ms)));
        }
    });

    connect(m_audioManager, &AudioManager::recordingCompleted, this, [this](const AudioClip& clip) {
        m_canvas->addAudioClip(clip);
        refreshAudioBarUi();
        // Select the newly finished recording as the active clip so tapping Play replays it immediately!
        if (m_audioClipCombo->count() > 0) {
            m_audioClipCombo->setCurrentIndex(m_audioClipCombo->count() - 1);
        }
        m_canvas->showToastMessage(QString("Saved %1").arg(clip.title));
        saveCurrentNote();
    });

    connect(m_audioManager, &AudioManager::recordingError, this, [this](const QString& msg) {
        QMessageBox::warning(this, "Audio Recording", msg);
        refreshAudioBarUi();
    });

    connect(m_audioManager, &AudioManager::playbackStateChanged, this,
            [this](bool active, bool playing, const QString& clipId) {
                if (!active) {
                    m_canvas->setAudioReplayState(false, QString(), 0, false);
                } else {
                    m_canvas->setAudioReplayState(true, clipId, m_audioManager->currentPlaybackMs(), playing);
                }
                refreshAudioBarUi();
            });

    connect(m_audioManager, &AudioManager::playbackPositionChanged, this,
            [this, fmtMs](const QString& clipId, qint64 posMs, qint64 durMs) {
                m_canvas->setAudioReplayState(true, clipId, posMs, m_audioManager->isPlaying());
                const qint64 safeDur = std::max<qint64>(1, durMs);
                if (!m_audioSliderDragging) {
                    m_audioSlider->setRange(0, static_cast<int>(safeDur));
                    m_audioSlider->setValue(static_cast<int>(std::clamp<qint64>(posMs, 0, safeDur)));
                }
                m_audioTimeLabel->setText(QString("%1 / %2").arg(fmtMs(posMs), fmtMs(safeDur)));
            });

    connect(m_canvas, &Canvas::audioPinPlayRequested, this, &MainWindow::handleAudioPinPlayRequested);
}

void MainWindow::buildSelectionBar() {
    m_selectionBar = new QFrame(m_workspace);
    m_selectionBar->setObjectName("selectionBar");
    m_selectionBar->setStyleSheet(
        "QFrame#selectionBar {"
        "  background-color: #FFFFFF;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 18px;"
        "}"
        "QPushButton {"
        "  background: transparent;"
        "  color: #0F172A;"
        "  border: none;"
        "  border-radius: 13px;"
        "  padding: 5px 11px;"
        "  font-size: 12px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover { background: #EFF6FF; color: #1D4ED8; }"
        "QPushButton#askAiSelBtn { background: #F5F3FF; color: #6D28D9; font-weight: 700; }"
        "QPushButton#askAiSelBtn:hover { background: #EDE9FE; color: #5B21B6; }"
        "QPushButton#deleteSelBtn { color: #DC2626; }"
        "QPushButton#deleteSelBtn:hover { background: #FEF2F2; color: #B91C1C; }");

    auto* row = new QHBoxLayout(m_selectionBar);
    row->setSizeConstraint(QLayout::SetFixedSize);
    row->setContentsMargins(6, 4, 6, 4);
    row->setSpacing(2);

    m_selCopyBtn = new QPushButton("Copy", m_selectionBar);
    m_selDupBtn = new QPushButton("Duplicate", m_selectionBar);
    m_selStyleBtn = new QPushButton("Color / Size", m_selectionBar);
    m_selStyleBtn->setToolTip("Change color and/or thickness of all selected strokes");
    m_selStickerBtn = new QPushButton("+ Sticker", m_selectionBar);
    m_selAskAiBtn = new QPushButton("✨ Ask AI", m_selectionBar);
    m_selAskAiBtn->setObjectName("askAiSelBtn");
    m_selAskAiBtn->setToolTip("Send this selected region (strokes, PDF, or image) to AI Helper");
    m_selPasteBtn = new QPushButton("Paste", m_selectionBar);
    m_selDelBtn = new QPushButton("Delete", m_selectionBar);
    m_selDelBtn->setObjectName("deleteSelBtn");

    for (auto* b : {m_selCopyBtn, m_selDupBtn, m_selStyleBtn, m_selStickerBtn, m_selAskAiBtn, m_selPasteBtn, m_selDelBtn}) {
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        row->addWidget(b);
    }
    m_selPasteBtn->hide();

    connect(m_selCopyBtn, &QPushButton::clicked, m_canvas, &Canvas::copySelection);
    connect(m_selDupBtn, &QPushButton::clicked, m_canvas, &Canvas::duplicateSelection);
    connect(m_selStyleBtn, &QPushButton::clicked, this, &MainWindow::editSelectionStyle);
    connect(m_selStickerBtn, &QPushButton::clicked, this, &MainWindow::saveSelectionAsSticker);
    connect(m_selAskAiBtn, &QPushButton::clicked, this, &MainWindow::askAiAboutSelection);
    connect(m_selPasteBtn, &QPushButton::clicked, m_canvas, &Canvas::pasteClipboard);
    connect(m_selDelBtn, &QPushButton::clicked, m_canvas, &Canvas::deleteSelection);

    m_selectionBar->hide();
}

void MainWindow::editSelectionStyle() {
    if (!m_canvas || !m_canvas->hasStrokeSelection()) {
        return;
    }
    const auto res = ToolDialogs::showSelectionStylePopup(
        this, m_selStyleBtn,
        m_canvas->selectionSampleColor(),
        m_canvas->selectionSampleWidthMm());
    if (res.accepted && (res.applyColor || res.applyWidth)) {
        m_canvas->setSelectionStyle(res.color, res.widthMm, res.applyColor, res.applyWidth);
    }
}

void MainWindow::askAiAboutSelection() {
    if (!m_canvas || !m_leftSidebar) {
        return;
    }
    const QImage crop = m_canvas->captureSelectionSnapshot(1400);
    if (crop.isNull()) {
        m_canvas->showToastMessage("Nothing selected to send to AI");
        return;
    }
    m_leftSidebar->setActiveTool(LeftToolSidebar::Tool::AiAssistant);
    setLeftSidebarOpen(true);
    m_leftSidebar->setCustomAttachment(crop, "Lasso Selection");
}

void MainWindow::updateSelectionBar(bool showBar, const QRect& selectionScreenRect,
                                    bool hasSelection, bool hasStrokeSelection,
                                    bool hasClipboard, bool canAskAi) {
    if (!m_selectionBar) {
        return;
    }
    if (!showBar) {
        m_selectionBar->hide();
        return;
    }
    m_selCopyBtn->setVisible(hasSelection);
    m_selDupBtn->setVisible(hasSelection);
    m_selStyleBtn->setVisible(hasStrokeSelection);
    m_selStickerBtn->setVisible(hasStrokeSelection);
    m_selAskAiBtn->setVisible(canAskAi);
    m_selDelBtn->setVisible(hasSelection);
    m_selPasteBtn->setVisible(hasClipboard);
    m_selectionBar->adjustSize();

    const int bw = m_selectionBar->width();
    const int bh = m_selectionBar->height();
    const int cw = m_workspace->width();
    const int ch = m_workspace->height();

    const bool hasBox = hasSelection || canAskAi;
    int x = selectionScreenRect.center().x() - bw / 2;
    int y = hasBox ? (selectionScreenRect.bottom() + 12)
                   : (selectionScreenRect.top() - bh - 12);
    if (hasBox && y + bh > ch - 60) {
        // Place cleanly above the rotation handle if near the bottom edge.
        y = selectionScreenRect.top() - bh - 48;
    } else if (!hasBox && y < kEdgeMargin) {
        y = selectionScreenRect.bottom() + 12;
    }
    x = std::clamp(x, kEdgeMargin, std::max(kEdgeMargin, cw - bw - kEdgeMargin));
    y = std::clamp(y, kEdgeMargin, std::max(kEdgeMargin, ch - bh - kEdgeMargin));

    m_selectionBar->move(x, y);
    m_selectionBar->show();
    m_selectionBar->raise();
}

void MainWindow::buildCornerButtons() {
    const QString cornerStyle =
        "QPushButton {"
        "  background-color: rgba(31, 41, 55, 175);"
        "  border: none;"
        "  border-radius: 18px;"
        "}"
        "QPushButton:hover { background-color: rgba(31, 41, 55, 220); }"
        "QPushButton:checked { background-color: #2563EB; }"
        "QPushButton:disabled { background-color: rgba(31, 41, 55, 70); }";

    // Top-left Back to Library button + Undo / Redo + clickable Note Title pill.
    m_backBtn = new QPushButton(m_workspace);
    m_backBtn->setFixedSize(36, 36);
    m_backBtn->setIconSize(QSize(20, 20));
    m_backBtn->setIcon(Icons::makeBackIcon());
    m_backBtn->setCursor(Qt::PointingHandCursor);
    m_backBtn->setFocusPolicy(Qt::NoFocus);
    m_backBtn->setToolTip("Back to Library (saves note automatically)");
    m_backBtn->setStyleSheet(cornerStyle);
    connect(m_backBtn, &QPushButton::clicked, this, &MainWindow::returnToLibrary);

    m_undoBtn = new QPushButton(m_workspace);
    m_undoBtn->setFixedSize(36, 36);
    m_undoBtn->setIconSize(QSize(20, 20));
    m_undoBtn->setIcon(Icons::makeUndoRedoIcon(false));
    m_undoBtn->setCursor(Qt::PointingHandCursor);
    m_undoBtn->setFocusPolicy(Qt::NoFocus);
    m_undoBtn->setToolTip("Undo (Ctrl+Z / 2-finger tap)");
    m_undoBtn->setStyleSheet(cornerStyle);
    m_undoBtn->setEnabled(false);
    connect(m_undoBtn, &QPushButton::clicked, m_canvas, &Canvas::undo);

    m_redoBtn = new QPushButton(m_workspace);
    m_redoBtn->setFixedSize(36, 36);
    m_redoBtn->setIconSize(QSize(20, 20));
    m_redoBtn->setIcon(Icons::makeUndoRedoIcon(true));
    m_redoBtn->setCursor(Qt::PointingHandCursor);
    m_redoBtn->setFocusPolicy(Qt::NoFocus);
    m_redoBtn->setToolTip("Redo (Ctrl+Y / 3-finger tap)");
    m_redoBtn->setStyleSheet(cornerStyle);
    m_redoBtn->setEnabled(false);
    connect(m_redoBtn, &QPushButton::clicked, m_canvas, &Canvas::redo);

    m_noteTitleBtn = new QPushButton(m_workspace);
    m_noteTitleBtn->setFixedHeight(32);
    m_noteTitleBtn->setCursor(Qt::PointingHandCursor);
    m_noteTitleBtn->setFocusPolicy(Qt::NoFocus);
    m_noteTitleBtn->setToolTip("Click to rename this note");
    m_noteTitleBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: rgba(255, 255, 255, 225);"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 16px;"
        "  padding: 0px 13px;"
        "  font-size: 12px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover { background-color: #F8FAFC; border-color: #94A3B8; }");
    connect(m_noteTitleBtn, &QPushButton::clicked, this, &MainWindow::renameCurrentNote);
    m_noteTitleBtn->hide();

    m_addBtn = new QPushButton(m_workspace);
    m_addBtn->setFixedSize(36, 36);
    m_addBtn->setIconSize(QSize(20, 20));
    m_addBtn->setIcon(Icons::makePlusIcon());
    m_addBtn->setCursor(Qt::PointingHandCursor);
    m_addBtn->setFocusPolicy(Qt::NoFocus);
    m_addBtn->setToolTip("Insert Image or PDF onto page");
    m_addBtn->setStyleSheet(cornerStyle);
    connect(m_addBtn, &QPushButton::clicked, this, &MainWindow::openInsertMenu);

    // Sleek top-right Pages Manager pill (visible in A4 / Custom finite page mode!)
    m_pagesBtn = new QPushButton("Pages (1)", m_workspace);
    m_pagesBtn->setFixedHeight(36);
    m_pagesBtn->setCursor(Qt::PointingHandCursor);
    m_pagesBtn->setFocusPolicy(Qt::NoFocus);
    m_pagesBtn->setToolTip("View, reorder, add, duplicate, or delete pages");
    m_pagesBtn->setStyleSheet(
        "QPushButton {"
        "  background-color: rgba(31, 41, 55, 175);"
        "  color: #FFFFFF;"
        "  border: none;"
        "  border-radius: 18px;"
        "  padding: 0px 13px;"
        "  font-size: 12px;"
        "  font-weight: 700;"
        "}"
        "QPushButton:hover { background-color: rgba(31, 41, 55, 225); }");
    connect(m_pagesBtn, &QPushButton::clicked, this, &MainWindow::openPageManager);
    m_pagesBtn->hide();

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

void MainWindow::buildTrashOverlay() {
    m_trashBin = new QPushButton(m_workspace);
    m_trashBin->setFixedSize(60, 60);
    m_trashBin->setIconSize(QSize(28, 28));
    m_trashBin->setFocusPolicy(Qt::NoFocus);
    m_trashBin->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setTrashHovered(false);
    m_trashBin->hide();

    m_dragGhost = new QLabel(m_workspace);
    m_dragGhost->setFixedSize(48, 48);
    m_dragGhost->setAlignment(Qt::AlignCenter);
    m_dragGhost->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_dragGhost->setStyleSheet("background: transparent;");
    m_dragGhost->hide();

    m_badgeHoldTimer.setSingleShot(true);
    connect(&m_badgeHoldTimer, &QTimer::timeout, this, [this]() {
        if (m_dragSourceBtn) {
            startBadgeDrag(QCursor::pos());
        }
    });
}

void MainWindow::setTrashHovered(bool hovered) {
    m_trashHovered = hovered;
    if (!m_trashBin) {
        return;
    }
    m_trashBin->setIcon(Icons::makeTrashIcon(hovered));
    if (hovered) {
        m_trashBin->setStyleSheet(
            "QPushButton {"
            "  background-color: #DC2626;"
            "  border: 2px solid #991B1B;"
            "  border-radius: 30px;"
            "}");
    } else {
        m_trashBin->setStyleSheet(
            "QPushButton {"
            "  background-color: rgba(254, 242, 242, 240);"
            "  border: 2px solid #FCA5A5;"
            "  border-radius: 30px;"
            "}");
    }
}

void MainWindow::startBadgeDrag(const QPoint& globalPos) {
    if (!m_dragSourceBtn) {
        return;
    }
    m_badgeDragActive = true;
    m_suppressNextBadgeClick = true;

    const int cw = m_workspace->width();
    const int ch = m_workspace->height();
    const int bottomOffset = (m_currentEdge == BarEdge::Bottom) ? 136 : 84;
    m_trashBin->move((cw - m_trashBin->width()) / 2, ch - bottomOffset);
    setTrashHovered(false);
    m_trashBin->show();
    m_trashBin->raise();

    m_dragGhost->setPixmap(m_dragSourceBtn->icon().pixmap(46, 46));
    m_dragGhost->show();
    m_dragGhost->raise();
    updateBadgeDrag(globalPos);
}

void MainWindow::updateBadgeDrag(const QPoint& globalPos) {
    const QPoint localPos = m_workspace->mapFromGlobal(globalPos);
    m_dragGhost->move(localPos.x() - m_dragGhost->width() / 2,
                      localPos.y() - m_dragGhost->height() / 2);
    const QPoint binCenter = m_trashBin->geometry().center();
    const bool overBin =
        std::hypot(localPos.x() - binCenter.x(), localPos.y() - binCenter.y()) <= 54.0;
    if (overBin != m_trashHovered) {
        setTrashHovered(overBin);
    }
}

void MainWindow::finishBadgeDrag(bool dropOnTrash) {
    const bool isMarker = m_dragIsMarker;
    const int idx = m_dragIndex;

    m_badgeDragActive = false;
    m_dragSourceBtn = nullptr;
    m_trashBin->hide();
    m_dragGhost->hide();
    setTrashHovered(false);

    if (!dropOnTrash || idx < 0) {
        return;
    }

    if (isMarker) {
        if (idx < m_markerPresets.size()) {
            m_markerPresets.removeAt(idx);
            if (m_activeMarkerChipIndex == idx) {
                m_activeMarkerChipIndex = -1;
            } else if (m_activeMarkerChipIndex > idx) {
                --m_activeMarkerChipIndex;
            }
            m_settings.setMarkerPresets(m_markerPresets);
            rebuildPenBadges();
        }
    } else {
        if (idx < m_penPresets.size()) {
            m_penPresets.removeAt(idx);
            if (m_activeChipIndex == idx) {
                m_activeChipIndex = -1;
            } else if (m_activeChipIndex > idx) {
                --m_activeChipIndex;
            }
            m_settings.setPenPresets(m_penPresets);
            rebuildPenBadges();
        }
    }
}

void MainWindow::refreshBadgeIcons() {
    for (int i = 0; i < m_badgeButtons.size() && i < m_penPresets.size(); ++i) {
        m_badgeButtons[i]->setIcon(
            Icons::makePenBadgeIcon(m_penPresets[i].color, m_penPresets[i].widthMm, i == m_activeChipIndex));
    }
    for (int i = 0; i < m_markerBadgeButtons.size() && i < m_markerPresets.size(); ++i) {
        m_markerBadgeButtons[i]->setIcon(
            Icons::makeMarkerBadgeIcon(m_markerPresets[i].color, m_markerPresets[i].widthMm,
                                       i == m_activeMarkerChipIndex));
    }
}

void MainWindow::rebuildPenBadges() {
    m_badgeButtons.clear();
    m_markerBadgeButtons.clear();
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
        auto penTypeName = [](PenType t) -> QString {
            switch (t) {
            case PenType::Ballpoint:   return "Ballpoint";
            case PenType::Fountain:    return "Fountain";
            case PenType::Highlighter: return "Highlighter";
            case PenType::Stylus:
            default:                   return "Stylus";
            }
        };
        badge->setToolTip(QString("%1 • %2 mm (%3)\nPressure %4% • Stab %5%\n(Hold & drag to trash, or right-click to remove)")
                              .arg(penTypeName(preset.penType))
                              .arg(preset.widthMm, 0, 'f', 2)
                              .arg(preset.color.name())
                              .arg(qRound(preset.pressureSensitivity * 100.0))
                              .arg(qRound(preset.stabilization * 100.0)));
        badge->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; }");
        badge->setContextMenuPolicy(Qt::CustomContextMenu);
        badge->setProperty("isMarker", false);
        badge->setProperty("presetIdx", i);
        badge->installEventFilter(this);

        connect(badge, &QPushButton::clicked, this, [this, i, preset]() {
            if (m_suppressNextBadgeClick) {
                m_suppressNextBadgeClick = false;
                return;
            }
            m_activeChipIndex = i;
            m_activeMarkerChipIndex = -1;
            m_canvas->setPenColor(preset.color);
            m_canvas->setPenWidthMm(preset.widthMm);
            m_canvas->setPenType(preset.penType);
            m_canvas->setPressureSensitivity(preset.pressureSensitivity);
            m_canvas->setStabilization(preset.stabilization);
            m_canvas->setPenLineStyle(preset.lineStyle);
            m_canvas->setToolMode(ToolMode::Pen);
            m_penBtn->setChecked(true);
            m_penBtn->setIcon(Icons::makePenToolIcon(preset.color));
            m_settings.setPenColor(preset.color);
            m_settings.setPenWidthMm(preset.widthMm);
            m_settings.setPenType(preset.penType);
            m_settings.setPressureSensitivity(preset.pressureSensitivity);
            m_settings.setStabilization(preset.stabilization);
            m_settings.setPenLineStyle(preset.lineStyle);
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

    // Subtle divider between saved Pens and saved Markers.
    if (!m_penPresets.isEmpty() && !m_markerPresets.isEmpty()) {
        auto* sep = new QFrame(m_penStrip);
        sep->setFixedSize(26, 2);
        sep->setStyleSheet("background: #CBD5E1; border-radius: 1px;");
        m_penStripLayout->addWidget(sep, 0, Qt::AlignHCenter);
    }

    for (int i = 0; i < m_markerPresets.size(); ++i) {
        const MarkerPreset preset = m_markerPresets[i];
        auto* badge = new QPushButton(m_penStrip);
        badge->setFixedSize(44, 44);
        badge->setIconSize(QSize(42, 42));
        badge->setIcon(Icons::makeMarkerBadgeIcon(preset.color, preset.widthMm, i == m_activeMarkerChipIndex));
        badge->setCursor(Qt::PointingHandCursor);
        badge->setFocusPolicy(Qt::NoFocus);
        auto shapeName = [](MarkerShape s) -> QString {
            switch (s) {
            case MarkerShape::Round:  return "Round";
            case MarkerShape::Square: return "Square";
            case MarkerShape::Chisel:
            default:                  return "Chisel";
            }
        };
        badge->setToolTip(QString("Marker • %1 mm • %2 • %3\n(Hold & drag to trash, or right-click to remove)")
                              .arg(preset.widthMm, 0, 'f', 1)
                              .arg(shapeName(preset.shape))
                              .arg(preset.mode == MarkerMode::Vectorial ? "Vectorial" : "Free"));
        badge->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; }");
        badge->setContextMenuPolicy(Qt::CustomContextMenu);
        badge->setProperty("isMarker", true);
        badge->setProperty("presetIdx", i);
        badge->installEventFilter(this);

        connect(badge, &QPushButton::clicked, this, [this, i, preset]() {
            if (m_suppressNextBadgeClick) {
                m_suppressNextBadgeClick = false;
                return;
            }
            m_activeMarkerChipIndex = i;
            m_activeChipIndex = -1;
            m_canvas->setMarkerColor(preset.color);
            m_canvas->setMarkerWidthMm(preset.widthMm);
            m_canvas->setMarkerShape(preset.shape);
            m_canvas->setMarkerMode(preset.mode);
            m_canvas->setToolMode(ToolMode::Marker);
            m_markerBtn->setChecked(true);
            m_markerBtn->setIcon(Icons::makeMarkerToolIcon(preset.color));
            m_settings.setMarkerColor(preset.color);
            m_settings.setMarkerWidthMm(preset.widthMm);
            m_settings.setMarkerShape(preset.shape);
            m_settings.setMarkerMode(preset.mode);
            refreshBadgeIcons();
        });
        connect(badge, &QPushButton::customContextMenuRequested, badge, [this, badge, i](const QPoint& pos) {
            QMenu menu(badge);
            QAction* removeAct = menu.addAction("Remove Marker");
            if (menu.exec(badge->mapToGlobal(pos)) == removeAct) {
                m_markerPresets.removeAt(i);
                if (m_activeMarkerChipIndex == i) {
                    m_activeMarkerChipIndex = -1;
                } else if (m_activeMarkerChipIndex > i) {
                    --m_activeMarkerChipIndex;
                }
                m_settings.setMarkerPresets(m_markerPresets);
                rebuildPenBadges();
            }
        });

        m_markerBadgeButtons.append(badge);
        m_penStripLayout->addWidget(badge, 0, Qt::AlignHCenter);
    }

    m_penStrip->setVisible(!m_penPresets.isEmpty() || !m_markerPresets.isEmpty());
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

    const int railOffset = m_leftRail ? (m_leftRail->sizeHint().width() + 10) : 0;
    const int leftBarX = (m_leftSidebarOpen && m_leftSidebar)
                             ? (kEdgeMargin + railOffset + m_leftSidebar->width() + 10)
                             : (kEdgeMargin + railOffset);
    switch (m_currentEdge) {
    case BarEdge::Bottom: m_pillBar->move((cw - pw) / 2, ch - ph - kEdgeMargin); break;
    case BarEdge::Left:   m_pillBar->move(leftBarX, (ch - ph) / 2); break;
    case BarEdge::Right:  m_pillBar->move(cw - pw - kEdgeMargin, (ch - ph) / 2); break;
    case BarEdge::Top:
    default:              m_pillBar->move((cw - pw) / 2, kEdgeMargin); break;
    }
    m_pillBar->raise();

    m_penStrip->adjustSize();
    const int leftRailX = kEdgeMargin;
    if (m_leftRail) {
        m_leftRail->adjustSize();
        m_leftRail->move(leftRailX, kDrawerTopPx);
        m_leftRail->raise();
    }

    const int leftSidebarOpenX = leftRailX + (m_leftRail ? m_leftRail->width() + 8 : 0);
    if (m_leftSidebar) {
        const int maxLeftH = std::max(260, ch - kDrawerTopPx - kDrawerBottomMargin - 46);
        m_leftSidebar->setFixedHeight(maxLeftH);
        const int targetX = m_leftSidebarOpen ? leftSidebarOpenX : (-m_leftSidebar->width() - 16);
        if (m_leftSidebarAnim->state() != QAbstractAnimation::Running) {
            m_leftSidebar->move(targetX, kDrawerTopPx);
        }
        m_leftSidebar->raise();
    }

    int leftX = kEdgeMargin;
    if (m_currentEdge == BarEdge::Left) {
        leftX = m_pillBar->x() + pw + 10;
    } else if (m_leftSidebarOpen && m_leftSidebar) {
        leftX = leftSidebarOpenX + m_leftSidebar->width() + 10;
    }
    int penStripY = (ch - m_penStrip->height()) / 2;
    if (!m_leftSidebarOpen && m_currentEdge != BarEdge::Left &&
        m_leftRail && leftX < m_leftRail->x() + m_leftRail->width() + 6) {
        const int minY = m_leftRail->y() + m_leftRail->height() + 12;
        const int maxY = std::max(minY, ch - m_centerBtn->height() - kEdgeMargin - m_penStrip->height() - 10);
        penStripY = std::clamp(penStripY, minY, maxY);
    }
    m_penStrip->move(leftX, penStripY);
    m_penStrip->raise();

    m_backBtn->move(kEdgeMargin, kEdgeMargin);
    m_undoBtn->move(m_backBtn->x() + m_backBtn->width() + 8, kEdgeMargin);
    m_redoBtn->move(m_undoBtn->x() + m_undoBtn->width() + 8, kEdgeMargin);
    m_backBtn->raise();
    m_undoBtn->raise();
    m_redoBtn->raise();

    if (m_noteTitleBtn && !m_currentNoteTitle.isEmpty()) {
        const int titleX = m_redoBtn->x() + m_redoBtn->width() + 10;
        const int rightLimit = (m_currentEdge == BarEdge::Top)
                                   ? (m_pillBar->x() - 12)
                                   : (m_addBtn ? m_addBtn->x() - 12 : cw - 160);
        const int maxTitleW = std::min(220, rightLimit - titleX);
        if (maxTitleW >= 72) {
            const QString elided = m_noteTitleBtn->fontMetrics().elidedText(
                m_currentNoteTitle, Qt::ElideRight, maxTitleW - 28);
            m_noteTitleBtn->setText(elided);
            m_noteTitleBtn->adjustSize();
            m_noteTitleBtn->setFixedHeight(32);
            m_noteTitleBtn->move(titleX, kEdgeMargin + 2);
            m_noteTitleBtn->show();
            m_noteTitleBtn->raise();
        } else {
            m_noteTitleBtn->hide();
        }
    }

    m_fullscreenBtn->move(cw - m_fullscreenBtn->width() - kEdgeMargin, kEdgeMargin);
    m_gearBtn->move(m_fullscreenBtn->x() - m_gearBtn->width() - 8, kEdgeMargin);
    m_addBtn->move(m_gearBtn->x() - m_addBtn->width() - 8, kEdgeMargin);
    m_fullscreenBtn->raise();
    m_gearBtn->raise();
    m_addBtn->raise();

    if (m_pagesBtn && m_pagesBtn->isVisible()) {
        m_pagesBtn->adjustSize();
        m_pagesBtn->setFixedHeight(36);
        m_pagesBtn->move(m_addBtn->x() - m_pagesBtn->width() - 8, kEdgeMargin);
        m_pagesBtn->raise();
    }

    m_centerBtn->move(kEdgeMargin, ch - m_centerBtn->height() - kEdgeMargin);
    m_centerBtn->raise();

    if (m_audioBar && m_audioBarVisible) {
        m_audioBar->adjustSize();
        const int aw = m_audioBar->width();
        const int ah = m_audioBar->height();
        int ax = (cw - aw) / 2;
        int ay = (m_currentEdge == BarEdge::Top)
                     ? (m_pillBar->y() + ph + 10)
                     : ((m_currentEdge == BarEdge::Bottom) ? (m_pillBar->y() - ah - 10) : kEdgeMargin);
        ax = std::clamp(ax, kEdgeMargin, std::max(kEdgeMargin, cw - aw - kEdgeMargin));
        ay = std::clamp(ay, kEdgeMargin, std::max(kEdgeMargin, ch - ah - kEdgeMargin));
        m_audioBar->move(ax, ay);
        m_audioBar->show();
        m_audioBar->raise();
    }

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
    if (open && m_settingsDrawer) {
        m_settingsDrawer->refreshCurrentPageUi();
    }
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

void MainWindow::buildLeftToolRail() {
    m_leftRail = new QFrame(m_workspace);
    m_leftRail->setObjectName("leftToolRail");
    m_leftRail->setStyleSheet(
        "QFrame#leftToolRail {"
        "  background-color: rgba(255, 255, 255, 238);"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 16px;"
        "}");

    auto* col = new QVBoxLayout(m_leftRail);
    col->setSizeConstraint(QLayout::SetFixedSize);
    col->setContentsMargins(4, 5, 4, 5);
    col->setSpacing(4);

    const QString railBtnStyle =
        "QPushButton {"
        "  background: transparent; border: none; border-radius: 11px; padding: 0px;"
        "}"
        "QPushButton:hover { background: #F1F5F9; }"
        "QPushButton:checked { background: #2563EB; }";

    m_leftRailToggleBtn = new QPushButton(m_leftRail);
    m_leftRailToggleBtn->setCheckable(true);
    m_leftRailToggleBtn->setFixedSize(34, 34);
    m_leftRailToggleBtn->setIconSize(QSize(20, 20));
    m_leftRailToggleBtn->setCursor(Qt::PointingHandCursor);
    m_leftRailToggleBtn->setFocusPolicy(Qt::NoFocus);
    m_leftRailToggleBtn->setToolTip("Toggle Advanced Tools Sidebar");
    m_leftRailToggleBtn->setStyleSheet(railBtnStyle);
    connect(m_leftRailToggleBtn, &QPushButton::clicked, this, [this]() {
        setLeftSidebarOpen(!m_leftSidebarOpen);
    });
    col->addWidget(m_leftRailToggleBtn);

    auto* sep = new QFrame(m_leftRail);
    sep->setFixedSize(22, 1);
    sep->setStyleSheet("background: #E2E8F0; border: none;");
    col->addWidget(sep, 0, Qt::AlignHCenter);

    const QString tips[3] = {
        "Scientific Calculator",
        "AI Study Assistant",
        "Study Timer (Pomodoro & Stopwatch)"
    };
    for (int i = 0; i < 3; ++i) {
        auto* btn = new QPushButton(m_leftRail);
        btn->setCheckable(true);
        btn->setFixedSize(34, 34);
        btn->setIconSize(QSize(20, 20));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setToolTip(tips[i]);
        btn->setStyleSheet(railBtnStyle);
        connect(btn, &QPushButton::clicked, this, [this, i]() {
            const auto target = static_cast<LeftToolSidebar::Tool>(i);
            if (m_leftSidebarOpen && m_leftSidebar && m_leftSidebar->activeTool() == target) {
                setLeftSidebarOpen(false);
            } else {
                if (m_leftSidebar) m_leftSidebar->setActiveTool(target);
                setLeftSidebarOpen(true);
            }
        });
        m_leftRailToolBtns[i] = btn;
        col->addWidget(btn);
    }

    refreshLeftRailIcons();
}

void MainWindow::refreshLeftRailIcons() {
    if (!m_leftRailToggleBtn) return;
    m_leftRailToggleBtn->setChecked(m_leftSidebarOpen);
    m_leftRailToggleBtn->setIcon(Icons::makeSidebarToggleIcon(m_leftSidebarOpen));

    const int activeIdx = (m_leftSidebarOpen && m_leftSidebar)
                              ? static_cast<int>(m_leftSidebar->activeTool())
                              : -1;
    if (m_leftRailToolBtns[0]) {
        const bool on = (activeIdx == 0);
        m_leftRailToolBtns[0]->setChecked(on);
        m_leftRailToolBtns[0]->setIcon(Icons::makeCalculatorIcon(on));
    }
    if (m_leftRailToolBtns[1]) {
        const bool on = (activeIdx == 1);
        m_leftRailToolBtns[1]->setChecked(on);
        m_leftRailToolBtns[1]->setIcon(Icons::makeAiSparkleIcon(on));
    }
    if (m_leftRailToolBtns[2]) {
        const bool on = (activeIdx == 2);
        m_leftRailToolBtns[2]->setChecked(on);
        m_leftRailToolBtns[2]->setIcon(Icons::makeTimerIcon(on));
    }
}

void MainWindow::setLeftSidebarOpen(bool open) {
    if (!m_leftSidebar || !m_leftSidebarAnim) {
        return;
    }
    if (m_leftSidebarOpen == open) {
        refreshLeftRailIcons();
        return;
    }
    m_leftSidebarOpen = open;
    refreshLeftRailIcons();

    const int ch = m_workspace->height();
    const int maxLeftH = std::max(260, ch - kDrawerTopPx - kDrawerBottomMargin - 46);
    m_leftSidebar->setFixedHeight(maxLeftH);

    const int openX = kEdgeMargin + (m_leftRail ? m_leftRail->width() + 8 : 0);
    const QPoint openPos(openX, kDrawerTopPx);
    const QPoint closedPos(-m_leftSidebar->width() - 16, kDrawerTopPx);

    m_leftSidebarAnim->stop();
    if (open) {
        if (!m_leftSidebar->isVisible()) {
            m_leftSidebar->move(closedPos);
            m_leftSidebar->show();
        }
        m_leftSidebar->raise();
        m_leftSidebarAnim->setEasingCurve(QEasingCurve::OutCubic);
        m_leftSidebarAnim->setStartValue(m_leftSidebar->pos());
        m_leftSidebarAnim->setEndValue(openPos);
    } else {
        m_leftSidebarAnim->setEasingCurve(QEasingCurve::InCubic);
        m_leftSidebarAnim->setStartValue(m_leftSidebar->pos());
        m_leftSidebarAnim->setEndValue(closedPos);
    }
    m_leftSidebarAnim->start();
    repositionOverlays();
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
    if (m_libraryView) {
        m_libraryView->setFullScreenIcon(full);
    }
    repositionOverlays();
}

void MainWindow::openPenPopup() {
    m_canvas->setToolMode(ToolMode::Pen);
    m_penBtn->setChecked(true);

    ToolDialogs::PenSettingsState state;
    state.color = m_canvas->penColor();
    state.widthMm = m_canvas->penWidthMm();
    state.penType = m_canvas->penType();
    state.pressureSensitivity = m_canvas->pressureSensitivity();
    state.stabilization = m_canvas->stabilization();
    state.lineStyle = m_canvas->penLineStyle();

    const auto res = ToolDialogs::showPenSettings(this, m_penBtn, m_currentEdge, state);

    auto applyState = [&]() {
        m_canvas->setPenColor(state.color);
        m_canvas->setPenWidthMm(state.widthMm);
        m_canvas->setPenType(state.penType);
        m_canvas->setPressureSensitivity(state.pressureSensitivity);
        m_canvas->setStabilization(state.stabilization);
        m_canvas->setPenLineStyle(state.lineStyle);
        m_penBtn->setIcon(Icons::makePenToolIcon(state.color));
        m_settings.setPenColor(state.color);
        m_settings.setPenWidthMm(state.widthMm);
        m_settings.setPenType(state.penType);
        m_settings.setPressureSensitivity(state.pressureSensitivity);
        m_settings.setStabilization(state.stabilization);
        m_settings.setPenLineStyle(state.lineStyle);
    };

    if (res == ToolDialogs::PenDialogResult::SavedPreset) {
        m_penPresets.append(PenPreset{
            state.color, state.widthMm, state.penType,
            state.pressureSensitivity, state.stabilization, state.lineStyle
        });
        m_settings.setPenPresets(m_penPresets);
        m_activeChipIndex = m_penPresets.size() - 1;
        applyState();
        rebuildPenBadges();
    } else if (res == ToolDialogs::PenDialogResult::Applied) {
        applyState();
        m_activeChipIndex = -1;
        for (int i = 0; i < m_penPresets.size(); ++i) {
            if (m_penPresets[i].color == state.color &&
                m_penPresets[i].penType == state.penType &&
                std::abs(m_penPresets[i].widthMm - state.widthMm) < 0.02) {
                m_activeChipIndex = i;
                break;
            }
        }
        refreshBadgeIcons();
    }
}

void MainWindow::openMarkerPopup() {
    m_canvas->setToolMode(ToolMode::Marker);
    m_markerBtn->setChecked(true);

    ToolDialogs::MarkerSettingsState state;
    state.color = m_canvas->markerColor();
    state.widthMm = m_canvas->markerWidthMm();
    state.shape = m_canvas->markerShape();
    state.mode = m_canvas->markerMode();

    const auto res = ToolDialogs::showMarkerSettings(this, m_markerBtn, m_currentEdge, state);

    auto applyState = [&]() {
        m_canvas->setMarkerColor(state.color);
        m_canvas->setMarkerWidthMm(state.widthMm);
        m_canvas->setMarkerShape(state.shape);
        m_canvas->setMarkerMode(state.mode);
        m_markerBtn->setIcon(Icons::makeMarkerToolIcon(state.color));
        m_settings.setMarkerColor(state.color);
        m_settings.setMarkerWidthMm(state.widthMm);
        m_settings.setMarkerShape(state.shape);
        m_settings.setMarkerMode(state.mode);
    };

    if (res == ToolDialogs::PenDialogResult::SavedPreset) {
        m_markerPresets.append(MarkerPreset{state.color, state.widthMm, state.shape, state.mode});
        m_settings.setMarkerPresets(m_markerPresets);
        m_activeMarkerChipIndex = m_markerPresets.size() - 1;
        m_activeChipIndex = -1;
        applyState();
        rebuildPenBadges();
    } else if (res == ToolDialogs::PenDialogResult::Applied) {
        applyState();
        m_activeMarkerChipIndex = -1;
        m_activeChipIndex = -1;
        for (int i = 0; i < m_markerPresets.size(); ++i) {
            if (m_markerPresets[i].color == state.color &&
                m_markerPresets[i].shape == state.shape &&
                m_markerPresets[i].mode == state.mode &&
                std::abs(m_markerPresets[i].widthMm - state.widthMm) < 0.05) {
                m_activeMarkerChipIndex = i;
                break;
            }
        }
        refreshBadgeIcons();
    }
}

void MainWindow::openShapePicker() {
    const auto res = ToolDialogs::showShapePicker(
        this, m_shapesBtn, m_currentEdge, m_canvas->penColor());
    if (res.accepted) {
        m_canvas->insertGeometricShape(res.kind, res.customSides);
    }
}

void MainWindow::openInsertMenu() {
    QMenu menu(this);
    QAction* imgAct = menu.addAction("Insert Image…");
    QAction* pdfAct = menu.addAction("Insert PDF…");

    const QImage clipImg = QApplication::clipboard() ? QApplication::clipboard()->image() : QImage();
    QAction* pasteClipAct = nullptr;
    if (!clipImg.isNull()) {
        menu.addSeparator();
        pasteClipAct = menu.addAction("Paste Image from Clipboard");
    }

    const QPoint pos = m_addBtn->mapToGlobal(QPoint(0, m_addBtn->height() + 6));
    QAction* chosen = menu.exec(pos);
    if (chosen == imgAct) {
        insertImageFromFile();
    } else if (chosen == pdfAct) {
        insertPdfFromFile();
    } else if (pasteClipAct && chosen == pasteClipAct) {
        m_canvas->insertImage(clipImg, "Clipboard image pasted");
    }
}

void MainWindow::insertImageFromFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, "Insert Image", QString(),
        "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)");
    if (path.isEmpty()) {
        return;
    }
    QImage img(path);
    if (img.isNull()) {
        QMessageBox::warning(this, "Insert Image", "Could not load the selected image file.");
        return;
    }
    m_canvas->insertImage(img, "Image pasted");
}

void MainWindow::insertPdfFromFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, "Insert PDF onto Page", QString(),
        "PDF Documents (*.pdf)");
    if (path.isEmpty()) {
        return;
    }

    auto doc = std::make_shared<QPdfDocument>();
    if (doc->load(path) != QPdfDocument::Error::None || doc->pageCount() <= 0) {
        QMessageBox::warning(this, "Insert PDF", "Could not open the selected PDF file.");
        return;
    }

    const int totalPages = doc->pageCount();
    int startPage = 0;
    int endPage = 0;

    if (totalPages > 1) {
        QDialog dlg(this);
        dlg.setWindowTitle("Insert PDF Pages");
        dlg.setMinimumWidth(290);
        auto* layout = new QVBoxLayout(&dlg);
        layout->setSpacing(10);

        layout->addWidget(new QLabel(
            QString("This PDF has %1 pages. Choose what to paste:").arg(totalPages), &dlg));

        auto* singleRadio = new QRadioButton("Single page:", &dlg);
        auto* rangeRadio = new QRadioButton("Page range:", &dlg);
        auto* allRadio = new QRadioButton(QString("All pages (1–%1)").arg(totalPages), &dlg);
        singleRadio->setChecked(true);

        auto* singleSpin = new QSpinBox(&dlg);
        singleSpin->setRange(1, totalPages);
        singleSpin->setValue(1);
        auto* singleRow = new QHBoxLayout();
        singleRow->addWidget(singleRadio);
        singleRow->addWidget(singleSpin);
        singleRow->addStretch(1);
        layout->addLayout(singleRow);

        auto* fromSpin = new QSpinBox(&dlg);
        auto* toSpin = new QSpinBox(&dlg);
        fromSpin->setRange(1, totalPages);
        toSpin->setRange(1, totalPages);
        fromSpin->setValue(1);
        toSpin->setValue(std::min(totalPages, 3));
        fromSpin->setEnabled(false);
        toSpin->setEnabled(false);
        auto* rangeRow = new QHBoxLayout();
        rangeRow->addWidget(rangeRadio);
        rangeRow->addWidget(fromSpin);
        rangeRow->addWidget(new QLabel("to", &dlg));
        rangeRow->addWidget(toSpin);
        rangeRow->addStretch(1);
        layout->addLayout(rangeRow);

        layout->addWidget(allRadio);

        connect(singleRadio, &QRadioButton::toggled, &dlg, [singleSpin](bool on) {
            singleSpin->setEnabled(on);
        });
        connect(rangeRadio, &QRadioButton::toggled, &dlg, [fromSpin, toSpin](bool on) {
            fromSpin->setEnabled(on);
            toSpin->setEnabled(on);
        });

        auto* btnRow = new QHBoxLayout();
        auto* cancelBtn = new QPushButton("Cancel", &dlg);
        auto* okBtn = new QPushButton("Paste", &dlg);
        okBtn->setObjectName("primaryBtn");
        btnRow->addStretch(1);
        btnRow->addWidget(cancelBtn);
        btnRow->addWidget(okBtn);
        layout->addLayout(btnRow);

        connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
        connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

        if (dlg.exec() != QDialog::Accepted) {
            return;
        }
        if (singleRadio->isChecked()) {
            startPage = singleSpin->value() - 1;
            endPage = startPage;
        } else if (rangeRadio->isChecked()) {
            startPage = std::min(fromSpin->value(), toSpin->value()) - 1;
            endPage = std::max(fromSpin->value(), toSpin->value()) - 1;
        } else {
            startPage = 0;
            endPage = totalPages - 1;
        }
    }

    m_canvas->insertPdfPages(std::move(doc), startPage, endPage, path);
}

void MainWindow::openLaserPopup() {
    m_canvas->setToolMode(ToolMode::Laser);
    m_laserBtn->setChecked(true);

    QColor col = m_canvas->laserColor();
    int holdMs = m_canvas->laserHoldMs();
    if (ToolDialogs::showLaserSettings(this, m_laserBtn, m_currentEdge, col, holdMs)) {
        m_canvas->setLaserColor(col);
        m_canvas->setLaserHoldMs(holdMs);
        m_laserBtn->setIcon(Icons::makeLaserToolIcon(col));
        m_settings.setLaserColor(col);
        m_settings.setLaserHoldMs(holdMs);
    }
}

void MainWindow::openStickerPicker() {
    bool modified = false;
    const int idx = ToolDialogs::showStickerPicker(
        this, m_stickerBtn, m_currentEdge, m_stickers, modified);
    if (modified) {
        StickerStore::saveAll(m_stickers);
    }
    if (idx >= 0 && idx < m_stickers.size()) {
        m_canvas->insertSticker(m_stickers[idx]);
    }
}

void MainWindow::saveSelectionAsSticker() {
    const std::vector<Stroke> strokes = m_canvas->selectedStrokesCopy();
    if (strokes.empty()) {
        return;
    }
    Sticker st = StickerStore::createFromStrokes(strokes);
    if (!st.strokes.empty()) {
        m_stickers.append(std::move(st));
        StickerStore::saveAll(m_stickers);
        m_canvas->showToastMessage("Sticker saved!");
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

void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_audioManager) {
        if (m_audioManager->isRecording()) m_audioManager->stopRecording();
        if (m_audioManager->isPlaybackActive()) m_audioManager->stopPlayback();
    }
    m_autoSaveTimer.stop();
    if (!m_currentNotePath.isEmpty()) {
        saveCurrentNote();
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::updateNoteTitleDisplay() {
    if (m_currentNoteTitle.isEmpty()) {
        setWindowTitle("NoteApp");
        if (m_noteTitleBtn) {
            m_noteTitleBtn->hide();
        }
    } else {
        setWindowTitle(QString("%1 — NoteApp").arg(m_currentNoteTitle));
        repositionOverlays();
    }
}

void MainWindow::openNoteFile(const QString& filePath) {
    if (filePath.isEmpty()) {
        return;
    }
    m_autoSaveTimer.stop();
    if (!m_currentNotePath.isEmpty() && m_noteDirty) {
        saveCurrentNote();
    }

    NoteDocument doc;
    if (!NoteStorage::loadNote(filePath, doc)) {
        QMessageBox::warning(this, "Open Note",
                             "Could not open the selected note file. It may have been moved or corrupted.");
        return;
    }

    m_currentNotePath = filePath;
    m_currentNoteTitle = doc.title.isEmpty() ? QFileInfo(filePath).completeBaseName() : doc.title;
    m_noteDirty = false;

    m_canvas->loadDocument(doc);
    if (m_audioManager) {
        if (m_audioManager->isRecording()) m_audioManager->stopRecording();
        if (m_audioManager->isPlaybackActive()) m_audioManager->stopPlayback();
    }
    m_audioBarVisible = false;
    if (m_audioBar) m_audioBar->hide();
    refreshAudioBarUi();
    setDrawerOpen(false);
    m_stack->setCurrentWidget(m_workspace);
    updateNoteTitleDisplay();
    repositionOverlays();
    m_canvas->setFocus();
}

void MainWindow::createNewNoteInFolder(const QString& folderPath) {
    QDialog dlg(this);
    dlg.setWindowTitle("New Note");
    dlg.setMinimumWidth(360);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setSpacing(11);

    lay->addWidget(new QLabel("Note Title:", &dlg));
    auto* titleEdit = new QLineEdit(&dlg);
    titleEdit->setText(QString("Note %1").arg(QDate::currentDate().toString("yyyy-MM-dd")));
    titleEdit->selectAll();
    lay->addWidget(titleEdit);

    lay->addWidget(new QLabel("Paper Layout:", &dlg));
    auto* modeCombo = new QComboBox(&dlg);
    modeCombo->addItem("Infinite (↓ ← →)", static_cast<int>(PaperMode::HalfInfinite));
    modeCombo->addItem("Infinite Canvas (All Directions)", static_cast<int>(PaperMode::Infinite));
    modeCombo->addItem("A4 Page (210 × 297 mm)", static_cast<int>(PaperMode::A4));
    modeCombo->addItem("Custom Page Size…", static_cast<int>(PaperMode::Custom));
    lay->addWidget(modeCombo);

    auto* customRowWidget = new QWidget(&dlg);
    auto* customRow = new QHBoxLayout(customRowWidget);
    customRow->setContentsMargins(0, 0, 0, 0);
    customRow->setSpacing(8);
    auto* wSpin = new QDoubleSpinBox(customRowWidget);
    auto* hSpin = new QDoubleSpinBox(customRowWidget);
    wSpin->setRange(40.0, 1200.0);
    hSpin->setRange(40.0, 1200.0);
    wSpin->setDecimals(0);
    hSpin->setDecimals(0);
    wSpin->setSuffix(" mm");
    hSpin->setSuffix(" mm");
    wSpin->setValue(210.0);
    hSpin->setValue(297.0);
    customRow->addWidget(new QLabel("W:", customRowWidget));
    customRow->addWidget(wSpin, 1);
    customRow->addWidget(new QLabel("H:", customRowWidget));
    customRow->addWidget(hSpin, 1);
    customRowWidget->hide();
    lay->addWidget(customRowWidget);

    connect(modeCombo, &QComboBox::currentIndexChanged, &dlg, [modeCombo, customRowWidget]() {
        const auto m = static_cast<PaperMode>(modeCombo->currentData().toInt());
        customRowWidget->setVisible(m == PaperMode::Custom);
    });

    lay->addWidget(new QLabel("Paper Pattern:", &dlg));
    auto* patCombo = new QComboBox(&dlg);
    patCombo->addItem("Grid", static_cast<int>(PaperPattern::Grid));
    patCombo->addItem("Lined", static_cast<int>(PaperPattern::Lined));
    patCombo->addItem("Dotted", static_cast<int>(PaperPattern::Dotted));
    patCombo->addItem("Blank", static_cast<int>(PaperPattern::Blank));
    lay->addWidget(patCombo);

    lay->addWidget(new QLabel("Paper Theme:", &dlg));
    auto* themeCombo = new QComboBox(&dlg);
    themeCombo->addItem("White (Classic)", 0);
    themeCombo->addItem("Cream (Warm)", 1);
    themeCombo->addItem("Dark (Chalkboard)", 2);
    lay->addWidget(themeCombo);

    lay->addWidget(new QLabel("Cover Image (optional):", &dlg));
    QImage chosenCover;
    auto* coverRow = new QHBoxLayout();
    auto* coverBtn = new QPushButton("Choose Cover Image…", &dlg);
    auto* coverStatus = new QLabel("Live page preview", &dlg);
    coverStatus->setStyleSheet("color: #64748B; font-size: 11px;");
    auto* clearCoverBtn = new QPushButton("Clear", &dlg);
    clearCoverBtn->setEnabled(false);
    connect(coverBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString p = QFileDialog::getOpenFileName(
            &dlg, "Choose Note Cover Image", QString(),
            "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)");
        if (p.isEmpty()) return;
        QImage img(p);
        if (img.isNull()) {
            QMessageBox::warning(&dlg, "Cover Image", "Could not load the selected image.");
            return;
        }
        chosenCover = std::move(img);
        coverStatus->setText(QFileInfo(p).fileName());
        clearCoverBtn->setEnabled(true);
    });
    connect(clearCoverBtn, &QPushButton::clicked, &dlg, [&]() {
        chosenCover = QImage();
        coverStatus->setText("Live page preview");
        clearCoverBtn->setEnabled(false);
    });
    coverRow->addWidget(coverBtn);
    coverRow->addWidget(clearCoverBtn);
    lay->addLayout(coverRow);
    lay->addWidget(coverStatus);

    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    auto* createBtn = new QPushButton("Create Note", &dlg);
    createBtn->setObjectName("primaryBtn");
    createBtn->setDefault(true);
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(createBtn);
    lay->addLayout(btnRow);

    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(createBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    NoteDocument doc;
    doc.title = titleEdit->text().trimmed().isEmpty() ? "Untitled Note" : titleEdit->text().trimmed();
    doc.paperMode = static_cast<PaperMode>(modeCombo->currentData().toInt());
    doc.paperPattern = static_cast<PaperPattern>(patCombo->currentData().toInt());
    if (doc.paperMode == PaperMode::Custom) {
        doc.pageWidthMm = wSpin->value();
        doc.pageHeightMm = hSpin->value();
    } else {
        doc.pageWidthMm = 210.0;
        doc.pageHeightMm = 297.0;
    }
    const int themeIdx = themeCombo->currentData().toInt();
    if (themeIdx == 1) {
        doc.paperBgColor = QColor("#FFFBEB");
        doc.patternColor = QColor("#E5D5B5");
    } else if (themeIdx == 2) {
        doc.paperBgColor = QColor("#1E293B");
        doc.patternColor = QColor("#334155");
    } else {
        doc.paperBgColor = QColor("#FFFFFF");
        doc.patternColor = QColor("#D0DCEB");
    }
    doc.zoom = m_settings.savedZoom();
    doc.coverImage = std::move(chosenCover);

    NoteStorage::ensureRootExists(folderPath);
    const QString filePath = NoteStorage::uniqueNotePath(folderPath, doc.title);
    if (!NoteStorage::saveNote(filePath, doc)) {
        QMessageBox::warning(this, "New Note", "Could not create the note file on disk.");
        return;
    }

    openNoteFile(filePath);
}

void MainWindow::importPdfAsNewNote(const QString& folderPath) {
    const QString path = QFileDialog::getOpenFileName(
        this, "Import PDF as New Note", QString(),
        "PDF Documents (*.pdf)");
    if (path.isEmpty()) {
        return;
    }

    auto pdfDoc = std::make_shared<QPdfDocument>();
    if (pdfDoc->load(path) != QPdfDocument::Error::None || pdfDoc->pageCount() <= 0) {
        QMessageBox::warning(this, "Import PDF", "Could not open the selected PDF file.");
        return;
    }

    const int totalPages = pdfDoc->pageCount();
    int startPage = 0;
    int endPage = totalPages - 1;
    Canvas::PdfImportLayout chosenLayout = Canvas::PdfImportLayout::ExactPdf;
    PaperPattern chosenPattern = PaperPattern::Grid;

    // Always show the Import PDF dialog so the user can pick Layout (Exact PDF / Space Next to PDF / Infinite)
    // as well as page range (when multi-page).
    QDialog dlg(this);
    dlg.setWindowTitle("Import PDF as Note");
    dlg.setMinimumWidth(380);
    auto* layout = new QVBoxLayout(&dlg);
    layout->setSpacing(10);

    // 1) Page range selector (only shown for multi-page PDFs)
    QRadioButton* allRadio = nullptr;
    QRadioButton* rangeRadio = nullptr;
    QRadioButton* singleRadio = nullptr;
    QSpinBox* fromSpin = nullptr;
    QSpinBox* toSpin = nullptr;
    QSpinBox* singleSpin = nullptr;

    if (totalPages > 1) {
        auto* pagesHdr = new QLabel(QString("Pages (%1 total):").arg(totalPages), &dlg);
        pagesHdr->setStyleSheet("font-weight: 700; color: #0F172A;");
        layout->addWidget(pagesHdr);

        auto* pageGroup = new QButtonGroup(&dlg);
        allRadio = new QRadioButton(QString("All pages (1–%1)").arg(totalPages), &dlg);
        rangeRadio = new QRadioButton("Page range:", &dlg);
        singleRadio = new QRadioButton("Single page:", &dlg);
        pageGroup->addButton(allRadio);
        pageGroup->addButton(rangeRadio);
        pageGroup->addButton(singleRadio);
        allRadio->setChecked(true);

        layout->addWidget(allRadio);

        fromSpin = new QSpinBox(&dlg);
        toSpin = new QSpinBox(&dlg);
        fromSpin->setRange(1, totalPages);
        toSpin->setRange(1, totalPages);
        fromSpin->setValue(1);
        toSpin->setValue(std::min(totalPages, 10));
        fromSpin->setEnabled(false);
        toSpin->setEnabled(false);
        auto* rangeRow = new QHBoxLayout();
        rangeRow->addWidget(rangeRadio);
        rangeRow->addWidget(fromSpin);
        rangeRow->addWidget(new QLabel("to", &dlg));
        rangeRow->addWidget(toSpin);
        rangeRow->addStretch(1);
        layout->addLayout(rangeRow);

        singleSpin = new QSpinBox(&dlg);
        singleSpin->setRange(1, totalPages);
        singleSpin->setValue(1);
        singleSpin->setEnabled(false);
        auto* singleRow = new QHBoxLayout();
        singleRow->addWidget(singleRadio);
        singleRow->addWidget(singleSpin);
        singleRow->addStretch(1);
        layout->addLayout(singleRow);

        connect(rangeRadio, &QRadioButton::toggled, &dlg, [fromSpin, toSpin](bool on) {
            fromSpin->setEnabled(on);
            toSpin->setEnabled(on);
        });
        connect(singleRadio, &QRadioButton::toggled, &dlg, [singleSpin](bool on) {
            singleSpin->setEnabled(on);
        });

        auto* sep = new QFrame(&dlg);
        sep->setFrameShape(QFrame::HLine);
        sep->setStyleSheet("color: #E2E8F0;");
        layout->addWidget(sep);
    }

    // 2) PDF Page Layout mode
    auto* layHdr = new QLabel("Note Layout:", &dlg);
    layHdr->setStyleSheet("font-weight: 700; color: #0F172A;");
    layout->addWidget(layHdr);

    auto* layoutGroup = new QButtonGroup(&dlg);
    auto* exactRadio = new QRadioButton("Same size as PDF (fit strictly to PDF pages)", &dlg);
    auto* marginRadio = new QRadioButton("Extra space next to PDF (for side notes)", &dlg);
    auto* infRadio = new QRadioButton("Infinite Canvas (free space in all directions)", &dlg);
    layoutGroup->addButton(exactRadio);
    layoutGroup->addButton(marginRadio);
    layoutGroup->addButton(infRadio);
    exactRadio->setChecked(true);

    layout->addWidget(exactRadio);
    layout->addWidget(marginRadio);

    // Sub-options for "Extra space next to PDF" (side placement)
    auto* marginSideRowWidget = new QWidget(&dlg);
    auto* marginSideRow = new QHBoxLayout(marginSideRowWidget);
    marginSideRow->setContentsMargins(24, 0, 0, 0);
    marginSideRow->setSpacing(8);
    marginSideRow->addWidget(new QLabel("Extra space on:", marginSideRowWidget));
    auto* sideCombo = new QComboBox(marginSideRowWidget);
    sideCombo->addItem("Right side", static_cast<int>(Canvas::PdfImportLayout::SideMarginRight));
    sideCombo->addItem("Left side", static_cast<int>(Canvas::PdfImportLayout::SideMarginLeft));
    sideCombo->addItem("Both sides", static_cast<int>(Canvas::PdfImportLayout::SideMarginBoth));
    marginSideRow->addWidget(sideCombo, 1);
    marginSideRowWidget->hide();
    layout->addWidget(marginSideRowWidget);

    layout->addWidget(infRadio);

    // Pattern picker for side-margin / infinite space around PDF
    auto* patRowWidget = new QWidget(&dlg);
    auto* patRow = new QHBoxLayout(patRowWidget);
    patRow->setContentsMargins(24, 2, 0, 0);
    patRow->setSpacing(8);
    patRow->addWidget(new QLabel("Space pattern:", patRowWidget));
    auto* patCombo = new QComboBox(patRowWidget);
    patCombo->addItem("Grid", static_cast<int>(PaperPattern::Grid));
    patCombo->addItem("Lined", static_cast<int>(PaperPattern::Lined));
    patCombo->addItem("Dotted", static_cast<int>(PaperPattern::Dotted));
    patCombo->addItem("Blank", static_cast<int>(PaperPattern::Blank));
    patRow->addWidget(patCombo, 1);
    patRowWidget->hide();
    layout->addWidget(patRowWidget);

    auto updateLayoutOptions = [marginRadio, infRadio, marginSideRowWidget, patRowWidget]() {
        marginSideRowWidget->setVisible(marginRadio->isChecked());
        patRowWidget->setVisible(marginRadio->isChecked() || infRadio->isChecked());
    };
    connect(exactRadio, &QRadioButton::toggled, &dlg, updateLayoutOptions);
    connect(marginRadio, &QRadioButton::toggled, &dlg, updateLayoutOptions);
    connect(infRadio, &QRadioButton::toggled, &dlg, updateLayoutOptions);

    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    auto* okBtn = new QPushButton("Import PDF", &dlg);
    okBtn->setObjectName("primaryBtn");
    okBtn->setDefault(true);
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(okBtn);
    layout->addSpacing(4);
    layout->addLayout(btnRow);

    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    if (totalPages > 1) {
        if (singleRadio->isChecked()) {
            startPage = singleSpin->value() - 1;
            endPage = startPage;
        } else if (rangeRadio->isChecked()) {
            startPage = std::min(fromSpin->value(), toSpin->value()) - 1;
            endPage = std::max(fromSpin->value(), toSpin->value()) - 1;
        } else {
            startPage = 0;
            endPage = totalPages - 1;
        }
    }

    if (marginRadio->isChecked()) {
        chosenLayout = static_cast<Canvas::PdfImportLayout>(sideCombo->currentData().toInt());
        chosenPattern = static_cast<PaperPattern>(patCombo->currentData().toInt());
    } else if (infRadio->isChecked()) {
        chosenLayout = Canvas::PdfImportLayout::InfiniteCanvas;
        chosenPattern = static_cast<PaperPattern>(patCombo->currentData().toInt());
    } else {
        chosenLayout = Canvas::PdfImportLayout::ExactPdf;
        chosenPattern = PaperPattern::Blank;
    }

    NoteDocument doc;
    doc.title = QFileInfo(path).completeBaseName();
    if (doc.title.isEmpty()) {
        doc.title = "Imported PDF";
    }
    doc.paperBgColor = QColor("#FFFFFF");
    doc.patternColor = QColor("#D0DCEB");
    doc.zoom = 1.0;

    NoteStorage::ensureRootExists(folderPath);
    const QString filePath = NoteStorage::uniqueNotePath(folderPath, doc.title);
    if (!NoteStorage::saveNote(filePath, doc)) {
        QMessageBox::warning(this, "Import PDF", "Could not create the note file on disk.");
        return;
    }

    openNoteFile(filePath);
    m_canvas->importPdfAsDocument(std::move(pdfDoc), startPage, endPage, path,
                                  chosenLayout, chosenPattern);
    m_autoSaveTimer.stop();
    saveCurrentNote();
}

void MainWindow::renameCurrentNote() {
    if (m_currentNotePath.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString newTitle = QInputDialog::getText(
        this, "Rename Note", "Note title:",
        QLineEdit::Normal, m_currentNoteTitle, &ok);
    if (!ok || newTitle.trimmed().isEmpty() || newTitle.trimmed() == m_currentNoteTitle) {
        return;
    }
    m_autoSaveTimer.stop();
    saveCurrentNote();
    QString outPath;
    if (NoteStorage::renameNote(m_currentNotePath, newTitle.trimmed(), outPath)) {
        m_currentNotePath = outPath;
        m_currentNoteTitle = newTitle.trimmed();
        updateNoteTitleDisplay();
        m_canvas->showToastMessage("Note renamed");
    } else {
        QMessageBox::warning(this, "Rename Note", "Could not rename the note file.");
    }
}

void MainWindow::saveCurrentNote() {
    if (m_currentNotePath.isEmpty()) {
        return;
    }
    const NoteDocument doc = m_canvas->exportDocument(m_currentNoteTitle);
    if (NoteStorage::saveNote(m_currentNotePath, doc)) {
        m_noteDirty = false;
    }
}

void MainWindow::returnToLibrary() {
    if (m_audioManager) {
        if (m_audioManager->isRecording()) m_audioManager->stopRecording();
        if (m_audioManager->isPlaybackActive()) m_audioManager->stopPlayback();
    }
    m_audioBarVisible = false;
    if (m_audioBar) m_audioBar->hide();
    m_autoSaveTimer.stop();
    if (!m_currentNotePath.isEmpty()) {
        saveCurrentNote();
    }
    if (m_drawerOpen) {
        setDrawerOpen(false);
    }
    if (m_leftSidebarOpen) {
        setLeftSidebarOpen(false);
    }
    if (m_leftSidebar) {
        m_leftSidebar->clearCustomAttachment();
    }
    m_canvas->clearDocument();
    m_currentNotePath.clear();
    m_currentNoteTitle.clear();
    m_noteDirty = false;
    updateNoteTitleDisplay();

    m_libraryView->refresh();
    m_stack->setCurrentWidget(m_libraryView);
}

void MainWindow::openExportDialog() {
    setDrawerOpen(false);

    QDialog dlg(this);
    dlg.setWindowTitle("Export Note");
    dlg.setMinimumWidth(360);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setSpacing(11);

    lay->addWidget(new QLabel("File Format:", &dlg));
    auto* fmtCombo = new QComboBox(&dlg);
    fmtCombo->addItem("PDF Document (.pdf) — Vector & Print Ready", static_cast<int>(NoteExporter::ExportFormat::Pdf));
    fmtCombo->addItem("PNG Image (.png) — Lossless High Quality", static_cast<int>(NoteExporter::ExportFormat::Png));
    fmtCombo->addItem("JPEG Image (.jpg) — Compact & Shareable", static_cast<int>(NoteExporter::ExportFormat::Jpeg));
    fmtCombo->addItem("WebP Image (.webp) — Modern Compact Image", static_cast<int>(NoteExporter::ExportFormat::WebP));
    fmtCombo->addItem("SVG Vector (.svg) — Scalable Graphics", static_cast<int>(NoteExporter::ExportFormat::Svg));
    lay->addWidget(fmtCombo);

    lay->addWidget(new QLabel("Quality / Resolution:", &dlg));
    auto* dpiCombo = new QComboBox(&dlg);
    dpiCombo->addItem("Standard (150 DPI)", 150);
    dpiCombo->addItem("High (240 DPI — Recommended)", 240);
    dpiCombo->addItem("Print (300 DPI)", 300);
    dpiCombo->setCurrentIndex(1);
    lay->addWidget(dpiCombo);

    auto* includePaperCb = new QCheckBox("Include paper color & pattern (grid / lines / dots)", &dlg);
    includePaperCb->setChecked(true);
    lay->addWidget(includePaperCb);

    auto* paginateCb = new QCheckBox("Split tall / infinite note into multiple PDF pages", &dlg);
    paginateCb->setChecked(true);
    paginateCb->setVisible(m_canvas->isInfiniteMode());
    lay->addWidget(paginateCb);

    auto* openAfterCb = new QCheckBox("Open exported file when finished", &dlg);
    openAfterCb->setChecked(true);
    lay->addWidget(openAfterCb);

    connect(fmtCombo, &QComboBox::currentIndexChanged, &dlg, [this, fmtCombo, paginateCb]() {
        const auto f = static_cast<NoteExporter::ExportFormat>(fmtCombo->currentData().toInt());
        paginateCb->setVisible(f == NoteExporter::ExportFormat::Pdf && m_canvas->isInfiniteMode());
    });

    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    auto* exportBtn = new QPushButton("Export…", &dlg);
    exportBtn->setObjectName("primaryBtn");
    exportBtn->setDefault(true);
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(exportBtn);
    lay->addSpacing(4);
    lay->addLayout(btnRow);

    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(exportBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    NoteExporter::ExportOptions opts;
    opts.format = static_cast<NoteExporter::ExportFormat>(fmtCombo->currentData().toInt());
    opts.dpi = dpiCombo->currentData().toInt();
    opts.includePaper = includePaperCb->isChecked();
    opts.pdfPaginate = paginateCb->isChecked();

    QString ext = "pdf";
    QString filter = "PDF Document (*.pdf)";
    switch (opts.format) {
    case NoteExporter::ExportFormat::Pdf:
        ext = "pdf";
        filter = "PDF Document (*.pdf)";
        break;
    case NoteExporter::ExportFormat::Png:
        ext = "png";
        filter = "PNG Image (*.png)";
        break;
    case NoteExporter::ExportFormat::Jpeg:
        ext = "jpg";
        filter = "JPEG Image (*.jpg *.jpeg)";
        break;
    case NoteExporter::ExportFormat::WebP:
        ext = "webp";
        filter = "WebP Image (*.webp)";
        break;
    case NoteExporter::ExportFormat::Svg:
        ext = "svg";
        filter = "SVG Vector Graphic (*.svg)";
        break;
    }

    const QString baseName = NoteStorage::sanitizeFileName(
        m_currentNoteTitle.isEmpty() ? "Untitled Note" : m_currentNoteTitle);
    const QString defaultDir = m_currentNotePath.isEmpty()
                                   ? m_settings.storageRoot()
                                   : QFileInfo(m_currentNotePath).absolutePath();
    const QString defaultOut = QDir(defaultDir).filePath(baseName + "." + ext);

    const QString outPath = QFileDialog::getSaveFileName(this, "Export Note As", defaultOut, filter);
    if (outPath.isEmpty()) {
        return;
    }

    const NoteDocument doc = m_canvas->exportDocument(m_currentNoteTitle);
    QString err;
    if (!NoteExporter::exportNote(doc, outPath, opts, &err)) {
        QMessageBox::warning(this, "Export Failed",
                             err.isEmpty() ? "Could not export the note." : err);
        return;
    }

    m_canvas->showToastMessage(QString("Exported %1").arg(ext.toUpper()));
    if (openAfterCb->isChecked()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(outPath));
    }
}

void MainWindow::openPageManager() {
    if (!m_canvas || !m_canvas->isFinitePageMode()) {
        return;
    }
    if (m_drawerOpen) {
        setDrawerOpen(false);
    }
    PageManagerDialog dlg(m_canvas, this);
    dlg.exec();
    updatePagesButton();
}

void MainWindow::updatePagesButton() {
    if (!m_pagesBtn || !m_canvas) {
        return;
    }
    const bool finite = m_canvas->isFinitePageMode();
    m_pagesBtn->setVisible(finite);
    if (finite) {
        m_pagesBtn->setText(QString("Pages (%1)").arg(m_canvas->pageCount()));
        repositionOverlays();
    }
}

void MainWindow::toggleAudioBar() {
    m_audioBarVisible = !m_audioBarVisible;
    if (!m_audioBarVisible) {
        if (m_audioManager && m_audioManager->isPlaybackActive()) {
            stopAudioPlayback();
        }
        m_audioBar->hide();
        return;
    }
    refreshAudioBarUi();
    // Default dropdown to the latest recording so pressing Play immediately replays the last one!
    if (m_audioClipCombo->count() > 0 && !m_audioManager->isPlaybackActive()) {
        m_audioClipCombo->setCurrentIndex(m_audioClipCombo->count() - 1);
    }
    m_audioBar->show();
    repositionOverlays();
}

void MainWindow::toggleAudioRecording() {
    if (!m_audioManager) return;
    if (m_audioManager->isRecording()) {
        m_audioManager->stopRecording();
        return;
    }
    const QString assetsDir = m_currentNotePath.isEmpty()
                                  ? QDir(m_settings.storageRoot()).filePath(".assets")
                                  : QDir(QFileInfo(m_currentNotePath).absolutePath()).filePath(".assets");
    const int nextNum = static_cast<int>(m_canvas->audioClips().size()) + 1;
    const QString title = QString("Recording %1").arg(nextNum);
    QString err;
    if (!m_audioManager->startRecording(assetsDir, title, &err)) {
        QMessageBox::warning(this, "Audio Recording",
                             err.isEmpty() ? "Could not start recording." : err);
        return;
    }
    m_audioBarVisible = true;
    m_canvas->showToastMessage("Recording started — write to sync ink!");
    repositionOverlays();
}

void MainWindow::toggleAudioPlayback() {
    if (!m_audioManager) return;
    if (m_audioManager->isRecording()) {
        m_audioManager->stopRecording();
    }
    if (m_audioManager->isPlaybackActive()) {
        m_audioManager->togglePlayPause();
        return;
    }
    const auto& clips = m_canvas->audioClips();
    if (clips.empty()) {
        m_canvas->showToastMessage("No recordings in this note yet");
        return;
    }
    int idx = m_audioClipCombo->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(clips.size())) {
        idx = static_cast<int>(clips.size()) - 1; // Always default to the last recording!
    }
    QString err;
    if (!m_audioManager->playClip(clips[static_cast<size_t>(idx)], &err)) {
        QMessageBox::warning(this, "Audio Playback",
                             err.isEmpty() ? "Could not play the selected recording." : err);
    }
}

void MainWindow::stopAudioPlayback() {
    if (m_audioManager) {
        m_audioManager->stopPlayback();
    }
    m_canvas->setAudioReplayState(false, QString(), 0, false);
    refreshAudioBarUi();
}

void MainWindow::pinSelectedAudioClip() {
    const auto& clips = m_canvas->audioClips();
    if (clips.empty()) {
        m_canvas->showToastMessage("Record audio first to create a sticker");
        return;
    }
    int idx = m_audioClipCombo->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(clips.size())) {
        idx = static_cast<int>(clips.size()) - 1;
    }
    m_canvas->addAudioPinForClip(clips[static_cast<size_t>(idx)]);
    saveCurrentNote();
}

void MainWindow::handleAudioPinPlayRequested(const QString& clipId) {
    if (!m_audioManager || clipId.isEmpty()) {
        return;
    }
    if (m_audioManager->isRecording()) {
        m_audioManager->stopRecording();
    }
    m_audioBarVisible = true;
    m_audioBar->show();
    repositionOverlays();

    if (m_audioManager->isPlaybackActive() && m_audioManager->activePlaybackClipId() == clipId) {
        m_audioManager->togglePlayPause();
        return;
    }

    const auto& clips = m_canvas->audioClips();
    for (int i = 0; i < static_cast<int>(clips.size()); ++i) {
        if (clips[static_cast<size_t>(i)].id == clipId) {
            refreshAudioBarUi();
            m_audioClipCombo->setCurrentIndex(i);
            QString err;
            if (!m_audioManager->playClip(clips[static_cast<size_t>(i)], &err)) {
                QMessageBox::warning(this, "Audio Playback",
                                     err.isEmpty() ? "Could not play this audio sticker." : err);
            }
            return;
        }
    }
    m_canvas->showToastMessage("Audio file not found for this sticker");
}

void MainWindow::deleteSelectedAudioClip() {
    const auto& clips = m_canvas->audioClips();
    const int idx = m_audioClipCombo->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(clips.size())) {
        return;
    }
    const AudioClip clip = clips[static_cast<size_t>(idx)];
    const auto ans = QMessageBox::question(
        this, "Delete Recording",
        QString("Delete \"%1\"?\n\nYour handwritten strokes will stay on the page.").arg(clip.title),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }
    if (m_audioManager->activePlaybackClipId() == clip.id) {
        stopAudioPlayback();
    }
    m_canvas->removeAudioClip(clip.id);
    NoteStorage::deleteNoteFile(clip.filePath);
    refreshAudioBarUi();
    saveCurrentNote();
}

void MainWindow::refreshAudioBarUi() {
    if (!m_audioBar || !m_audioManager) return;

    const auto& clips = m_canvas->audioClips();
    const QString prevSelectedId = m_audioClipCombo->currentData().toString();

    m_audioClipCombo->blockSignals(true);
    m_audioClipCombo->clear();
    int restoreIdx = -1;
    for (int i = 0; i < static_cast<int>(clips.size()); ++i) {
        const AudioClip& c = clips[static_cast<size_t>(i)];
        m_audioClipCombo->addItem(c.title, c.id);
        if (c.id == prevSelectedId) {
            restoreIdx = i;
        }
    }
    if (!clips.empty()) {
        m_audioClipCombo->setCurrentIndex(restoreIdx >= 0 ? restoreIdx : static_cast<int>(clips.size()) - 1);
    }
    m_audioClipCombo->blockSignals(false);

    const bool hasClips = !clips.empty();
    const bool recording = m_audioManager->isRecording();
    const bool playActive = m_audioManager->isPlaybackActive();
    const bool playing = m_audioManager->isPlaying();

    if (recording) {
        m_audioRecBtn->setText("■ Stop");
        m_audioRecBtn->setStyleSheet(
            "QPushButton { background: #DC2626; color: #FFFFFF; border: none; border-radius: 15px; "
            "padding: 0px 13px; font-size: 12px; font-weight: 700; }"
            "QPushButton:hover { background: #B91C1C; }");
    } else {
        m_audioRecBtn->setText("● Rec");
        m_audioRecBtn->setStyleSheet(
            "QPushButton { background: #FEF2F2; color: #DC2626; border: 1px solid #FCA5A5; "
            "border-radius: 15px; padding: 0px 13px; font-size: 12px; font-weight: 700; }"
            "QPushButton:hover { background: #FEE2E2; border-color: #EF4444; }");
    }

    m_audioPlayBtn->setEnabled(hasClips && !recording);
    m_audioPlayBtn->setText(playing ? "⏸ Pause" : "▶ Play");
    m_audioStopPlayBtn->setVisible(playActive);
    m_audioSlider->setVisible(playActive);
    m_audioSpeedBtn->setVisible(hasClips && !recording);
    m_audioClipCombo->setVisible(hasClips && !recording);
    m_audioPinBtn->setVisible(hasClips && !recording);
    m_audioDelClipBtn->setVisible(hasClips && !recording);

    if (!recording && !playActive) {
        if (hasClips) {
            const int idx = std::clamp(m_audioClipCombo->currentIndex(), 0, static_cast<int>(clips.size()) - 1);
            const qint64 secs = std::max<qint64>(0, clips[static_cast<size_t>(idx)].durationMs / 1000);
            m_audioTimeLabel->setText(
                QString("%1:%2").arg(secs / 60, 2, 10, QChar('0')).arg(secs % 60, 2, 10, QChar('0')));
        } else {
            m_audioTimeLabel->setText("Ready");
        }
    }

    if (m_audioBarVisible) {
        repositionOverlays();
    }
}
