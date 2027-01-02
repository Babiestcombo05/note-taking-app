#pragma once

#include "core/AppSettings.h"
#include "core/Types.h"

#include <QList>
#include <QMainWindow>
#include <QPoint>
#include <QString>
#include <QTimer>

#include <condition_variable>
#include <mutex>
#include <thread>

class AudioManager;
class Canvas;
class LeftToolSidebar;
class LibraryView;
class QBoxLayout;
class QCloseEvent;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPropertyAnimation;
class QPushButton;
class QScrollArea;
class QSlider;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;
class SettingsDrawer;

// Top-level window switching seamlessly between the Library Home Screen (page 0)
// and the Note Editor Workspace (page 1), with automatic local-first saving.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void buildFloatingPill();
    void buildAudioBar();
    void buildSelectionBar();
    void buildCornerButtons();
    void buildLeftToolRail();
    void buildNoteTabsUi();
    void buildPenStrip();
    void setNoteTabsMode(bool enabled);
    void setMiniNavOpen(bool open);
    void rebuildNoteTabs();
    void refreshMiniNavTree();
    void populateMiniNavFolder(QTreeWidgetItem* parentItem, const QString& folderPath,
                               const QString& filterLower, bool& anyMatch);
    void openNoteInTab(const QString& filePath);
    void activateTab(int index);
    void closeTab(int index);
    void cycleTab(int delta);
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
                            bool hasSelection, bool hasStrokeSelection,
                            bool hasClipboard, bool canAskAi);
    void askAiAboutSelection();
    void editSelectionStyle();
    void setDrawerOpen(bool open);
    void setLeftSidebarOpen(bool open);
    void refreshLeftRailIcons();
    void setFullScreenMode(bool full);
    void openPenPopup();
    void openMarkerPopup();
    void openEraserPopup();
    void openLaserPopup();
    void openStickerPicker();
    void openShapePicker();
    void saveSelectionAsSticker();
    void openInsertMenu();
    void insertImageFromFile();
    void insertPdfFromFile();

    // Library <-> Editor navigation & persistence
    void openNoteFile(const QString& filePath);
    void createNewNoteInFolder(const QString& folderPath);
    void importPdfAsNewNote(const QString& folderPath);
    void importFromOneNote(const QString& folderPath);
    void renameCurrentNote();
    void saveCurrentNote();
    void saveCurrentNoteAsync();
    void flushPendingSave();
    void returnToLibrary();
    void openExportDialog();
    void openPageManager();
    void updatePagesButton();
    void toggleAudioBar();
    void toggleAudioRecording();
    void toggleAudioPlayback();
    void stopAudioPlayback();
    void pinSelectedAudioClip();
    void handleAudioPinPlayRequested(const QString& clipId);
    void deleteSelectedAudioClip();
    void refreshAudioBarUi();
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

    // Non-blocking background autosave worker (0 ms GUI stall during editing/panning).
    std::mutex m_saveMutex;
    std::condition_variable m_saveCv;
    std::thread m_saveThread;
    bool m_saveThreadStop = false;
    bool m_saveJobPending = false;
    bool m_saveJobRunning = false;
    QString m_pendingSavePath;
    NoteDocument m_pendingSaveDoc;

    QFrame* m_pillBar = nullptr;
    QBoxLayout* m_pillLayout = nullptr;
    QPushButton* m_penBtn = nullptr;
    QPushButton* m_markerBtn = nullptr;
    QPushButton* m_eraserBtn = nullptr;
    QPushButton* m_lassoBtn = nullptr;
    QPushButton* m_laserBtn = nullptr;
    QPushButton* m_shapesBtn = nullptr;
    QPushButton* m_stickerBtn = nullptr;
    QPushButton* m_audioBtn = nullptr;
    QPushButton* m_tabsBtn = nullptr;

    // Synchronized Audio Recording & Ink Replay bar.
    AudioManager* m_audioManager = nullptr;
    QFrame* m_audioBar = nullptr;
    QPushButton* m_audioRecBtn = nullptr;
    QPushButton* m_audioPlayBtn = nullptr;
    QPushButton* m_audioStopPlayBtn = nullptr;
    QSlider* m_audioSlider = nullptr;
    QLabel* m_audioTimeLabel = nullptr;
    QPushButton* m_audioSpeedBtn = nullptr;
    QComboBox* m_audioClipCombo = nullptr;
    QPushButton* m_audioPinBtn = nullptr;
    QPushButton* m_audioDelClipBtn = nullptr;
    bool m_audioBarVisible = false;
    bool m_audioSliderDragging = false;

    QFrame* m_selectionBar = nullptr;
    QPushButton* m_selCopyBtn = nullptr;
    QPushButton* m_selDupBtn = nullptr;
    QPushButton* m_selStyleBtn = nullptr;
    QPushButton* m_selStickerBtn = nullptr;
    QPushButton* m_selAskAiBtn = nullptr;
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
    QPushButton* m_pagesBtn = nullptr;
    QPushButton* m_addBtn = nullptr;
    QPushButton* m_gearBtn = nullptr;
    QPushButton* m_fullscreenBtn = nullptr;
    QPushButton* m_centerBtn = nullptr;

    SettingsDrawer* m_settingsDrawer = nullptr;
    QPropertyAnimation* m_drawerAnim = nullptr;
    bool m_drawerOpen = false;

    // Left-side Advanced Tools Dock Rail + Slide-out Sidebar (Calculator, AI, Timer...)
    QFrame* m_leftRail = nullptr;
    QPushButton* m_leftRailToggleBtn = nullptr;
    QPushButton* m_leftRailToolBtns[3] = {nullptr, nullptr, nullptr};
    LeftToolSidebar* m_leftSidebar = nullptr;
    QPropertyAnimation* m_leftSidebarAnim = nullptr;
    bool m_leftSidebarOpen = false;

    // Optional Browser-Style Multi-Note Tabs & Mini Note Navigator (toggled from Note Settings)
    struct OpenNoteTab {
        QString filePath;
        QString title;
    };
    bool m_noteTabsMode = false;
    bool m_miniNavOpen = false;
    QList<OpenNoteTab> m_openTabs;
    QFrame* m_tabBar = nullptr;
    QPushButton* m_miniNavToggleBtn = nullptr;
    QScrollArea* m_tabsScroll = nullptr;
    QWidget* m_tabsContainer = nullptr;
    QHBoxLayout* m_tabsLayout = nullptr;
    QPushButton* m_tabAddBtn = nullptr;
    QFrame* m_miniNavDrawer = nullptr;
    QPropertyAnimation* m_miniNavAnim = nullptr;
    QLineEdit* m_miniNavSearch = nullptr;
    QTreeWidget* m_miniNavTree = nullptr;
};
