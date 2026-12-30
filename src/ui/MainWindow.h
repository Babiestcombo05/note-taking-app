#pragma once

#include "core/AppSettings.h"
#include "core/Types.h"

#include <QList>
#include <QMainWindow>

class Canvas;
class QBoxLayout;
class QFrame;
class QPropertyAnimation;
class QPushButton;
class QVBoxLayout;
class SettingsDrawer;

// Top-level window uniting Canvas, floating pill bar (Pen | Eraser | Lasso),
// saved-pen badges, corner Gear/FullScreen buttons, and animated Settings drawer.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildFloatingPill();
    void buildCornerButtons();
    void buildPenStrip();
    void rebuildPenBadges();
    void refreshBadgeIcons();
    void applyPillLayout();
    void repositionOverlays();
    void setDrawerOpen(bool open);
    void setFullScreenMode(bool full);
    void openPenPopup();
    void openEraserPopup();

    AppSettings m_settings;
    BarEdge m_currentEdge = BarEdge::Top;
    QList<PenPreset> m_penPresets;
    int m_activeChipIndex = -1;

    QWidget* m_workspace = nullptr;
    Canvas* m_canvas = nullptr;

    QFrame* m_pillBar = nullptr;
    QBoxLayout* m_pillLayout = nullptr;
    QPushButton* m_penBtn = nullptr;
    QPushButton* m_eraserBtn = nullptr;
    QPushButton* m_lassoBtn = nullptr;

    QWidget* m_penStrip = nullptr;
    QVBoxLayout* m_penStripLayout = nullptr;
    QList<QPushButton*> m_badgeButtons;

    QPushButton* m_gearBtn = nullptr;
    QPushButton* m_fullscreenBtn = nullptr;
    QPushButton* m_centerBtn = nullptr;

    SettingsDrawer* m_settingsDrawer = nullptr;
    QPropertyAnimation* m_drawerAnim = nullptr;
    bool m_drawerOpen = false;
};
