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
    void buildSelectionBar();
    void buildCornerButtons();
    void buildPenStrip();
    void rebuildPenBadges();
    void refreshBadgeIcons();
    void applyPillLayout();
    void repositionOverlays();
    void updateSelectionBar(bool showBar, const QRect& selectionScreenRect,
                            bool hasSelection, bool hasClipboard);
    void setDrawerOpen(bool open);
    void setFullScreenMode(bool full);
    void openPenPopup();
    void openMarkerPopup();
    void openEraserPopup();

    AppSettings m_settings;
    BarEdge m_currentEdge = BarEdge::Top;
    QList<PenPreset> m_penPresets;
    QList<MarkerPreset> m_markerPresets;
    int m_activeChipIndex = -1;
    int m_activeMarkerChipIndex = -1;

    QWidget* m_workspace = nullptr;
    Canvas* m_canvas = nullptr;

    QFrame* m_pillBar = nullptr;
    QBoxLayout* m_pillLayout = nullptr;
    QPushButton* m_penBtn = nullptr;
    QPushButton* m_markerBtn = nullptr;
    QPushButton* m_eraserBtn = nullptr;
    QPushButton* m_lassoBtn = nullptr;

    QFrame* m_selectionBar = nullptr;
    QPushButton* m_selCopyBtn = nullptr;
    QPushButton* m_selDupBtn = nullptr;
    QPushButton* m_selPasteBtn = nullptr;
    QPushButton* m_selDelBtn = nullptr;

    QWidget* m_penStrip = nullptr;
    QVBoxLayout* m_penStripLayout = nullptr;
    QList<QPushButton*> m_badgeButtons;
    QList<QPushButton*> m_markerBadgeButtons;

    QPushButton* m_gearBtn = nullptr;
    QPushButton* m_fullscreenBtn = nullptr;
    QPushButton* m_centerBtn = nullptr;

    SettingsDrawer* m_settingsDrawer = nullptr;
    QPropertyAnimation* m_drawerAnim = nullptr;
    bool m_drawerOpen = false;
};
