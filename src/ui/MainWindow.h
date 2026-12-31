#pragma once

#include "core/AppSettings.h"
#include "core/Types.h"

#include <QList>
#include <QMainWindow>
#include <QPoint>
#include <QString>
#include <QTimer>

class Canvas;
class LibraryView;
class QBoxLayout;
class QCloseEvent;
class QFrame;
class QLabel;
class QPropertyAnimation;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;
class SettingsDrawer;

// Top-level window switching seamlessly between the Library Home Screen (page 0)
// and the Note Editor Workspace (page 1), with automatic local-first saving.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void buildFloatingPill();
    void buildSelectionBar();
    void buildCornerButtons();
    void buildPenStrip();
    void buildTrashOverlay();
    void startBadgeDrag(const QPoint& globalPos);
    void updateBadgeDrag(const QPoint& globalPos);
    void finishBadgeDrag(bool dropOnTrash);
    void setTrashHovered(bool hovered);
    void rebuildPenBadges();
    void refreshBadgeIcons();
    void applyPillLayout();
    void repositionOverlays();
    void updateSelectionBar(bool showBar, const QRect& selectionScreenRect,
                            bool hasSelection, bool hasStrokeSelection, bool hasClipboard);
    void setDrawerOpen(bool open);
    void setFullScreenMode(bool full);
    void openPenPopup();
    void openMarkerPopup();
    void openEraserPopup();
    void openLaserPopup();
    void openStickerPicker();
    void saveSelectionAsSticker();
    void openInsertMenu();
    void insertImageFromFile();
    void insertPdfFromFile();

    // Library <-> Editor navigation & persistence
    void openNoteFile(const QString& filePath);
    void createNewNoteInFolder(const QString& folderPath);
    void importPdfAsNewNote(const QString& folderPath);
    void renameCurrentNote();
    void saveCurrentNote();
    void returnToLibrary();
    void openExportDialog();
    void updateNoteTitleDisplay();

    AppSettings m_settings;
    BarEdge m_currentEdge = BarEdge::Top;
    QList<PenPreset> m_penPresets;
    QList<MarkerPreset> m_markerPresets;
    QList<Sticker> m_stickers;
    int m_activeChipIndex = -1;
    int m_activeMarkerChipIndex = -1;

    QStackedWidget* m_stack = nullptr;
    LibraryView* m_libraryView = nullptr;
    QWidget* m_workspace = nullptr;
    Canvas* m_canvas = nullptr;

    QString m_currentNotePath;
    QString m_currentNoteTitle;
    QTimer m_autoSaveTimer;
    bool m_noteDirty = false;

    QFrame* m_pillBar = nullptr;
    QBoxLayout* m_pillLayout = nullptr;
    QPushButton* m_penBtn = nullptr;
    QPushButton* m_markerBtn = nullptr;
    QPushButton* m_eraserBtn = nullptr;
    QPushButton* m_lassoBtn = nullptr;
    QPushButton* m_laserBtn = nullptr;
    QPushButton* m_stickerBtn = nullptr;

    QFrame* m_selectionBar = nullptr;
    QPushButton* m_selCopyBtn = nullptr;
    QPushButton* m_selDupBtn = nullptr;
    QPushButton* m_selStickerBtn = nullptr;
    QPushButton* m_selPasteBtn = nullptr;
    QPushButton* m_selDelBtn = nullptr;

    QWidget* m_penStrip = nullptr;
    QVBoxLayout* m_penStripLayout = nullptr;
    QList<QPushButton*> m_badgeButtons;
    QList<QPushButton*> m_markerBadgeButtons;

    // Hold-and-drag to Trash Bin for saved Pen / Marker badges.
    QPushButton* m_trashBin = nullptr;
    QLabel* m_dragGhost = nullptr;
    QTimer m_badgeHoldTimer;
    QPushButton* m_dragSourceBtn = nullptr;
    bool m_dragIsMarker = false;
    int m_dragIndex = -1;
    QPoint m_dragPressGlobal;
    bool m_badgeDragActive = false;
    bool m_suppressNextBadgeClick = false;
    bool m_trashHovered = false;

    QPushButton* m_backBtn = nullptr;
    QPushButton* m_undoBtn = nullptr;
    QPushButton* m_redoBtn = nullptr;
    QPushButton* m_noteTitleBtn = nullptr;
    QPushButton* m_addBtn = nullptr;
    QPushButton* m_gearBtn = nullptr;
    QPushButton* m_fullscreenBtn = nullptr;
    QPushButton* m_centerBtn = nullptr;

    SettingsDrawer* m_settingsDrawer = nullptr;
    QPropertyAnimation* m_drawerAnim = nullptr;
    bool m_drawerOpen = false;
};
