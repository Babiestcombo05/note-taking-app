#pragma once

#include "core/NoteStorage.h"

#include <QList>
#include <QString>
#include <QTimer>
#include <QWidget>

class AppSettings;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

// Design 1 — GoodNotes Classic Shelf Library Home Screen:
//   - Crisp white left sidebar with All Notes, Recent, icon-badged Folder Tree & OneDrive storage card
//   - Light studio main shelf with clickable breadcrumbs, live search, Import PDF, + New Note & Full-Screen
//   - Visual 3D-tabbed Folder cards (vector symbol + color OR custom cover image + symbol badge)
//   - Portrait Notebook cards with book-spine shading (custom cover image OR live page preview)
class LibraryView : public QWidget {
    Q_OBJECT

public:
    explicit LibraryView(AppSettings* settings, QWidget* parent = nullptr);

    void refresh();
    void setFullScreenIcon(bool isFullScreen);
    QString activeTargetFolder() const;

signals:
    void openNoteRequested(const QString& filePath);
    void newNoteRequested(const QString& folderPath);
    void importPdfRequested(const QString& folderPath);
    void importOneNoteRequested(const QString& folderPath);
    void fullScreenToggleRequested();
    void storageRootChanged(const QString& newRoot);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    enum class ViewFilter { AllNotes, Recent, Folder, Trash };

    void buildUi();
    void rebuildFolderTree();
    void populateFolderSubtree(QTreeWidgetItem* parentItem, const QString& folderPath);
    void reloadContent();
    void relayoutShelf();
    void updateSidebarSelectionVisuals();
    void rebuildBreadcrumbs();

    void selectAllNotes();
    void selectRecent();
    void selectTrash();
    void selectFolder(const QString& folderPath);
    void handleRestoreTrashItem(const NoteStorage::TrashedItem& item);
    void handlePermanentDeleteTrashItem(const NoteStorage::TrashedItem& item);
    void handleEmptyTrash();

    void createFolderIn(const QString& parentFolder);
    void customizeFolder(const QString& folderPath);
    void setFolderCoverImage(const QString& folderPath);
    void clearFolderCoverImage(const QString& folderPath);
    void renameFolder(const QString& folderPath);
    void deleteFolder(const QString& folderPath);
    void chooseStorageRoot();
    void handleSyncButtonClicked();
    void updateSyncUi();

    void handleSetNoteCover(const NoteStorage::NoteSummary& summary);
    void handleClearNoteCover(const NoteStorage::NoteSummary& summary);
    void handleRenameNote(const NoteStorage::NoteSummary& summary);
    void handleMoveNote(const NoteStorage::NoteSummary& summary);
    void handleDeleteNote(const NoteStorage::NoteSummary& summary);
    void moveNoteToFolder(const QString& notePath, const QString& targetFolder);

    QStringList collectAllFolderPaths(const QString& root) const;
    QString relativeFolderLabel(const QString& folderPath) const;

    AppSettings* m_settings = nullptr;
    ViewFilter m_filter = ViewFilter::AllNotes;
    QString m_selectedFolder;
    QList<NoteStorage::FolderMeta> m_loadedFolders;
    QList<NoteStorage::NoteSummary> m_loadedNotes;
    QList<NoteStorage::TrashedItem> m_loadedTrash;
    int m_totalNoteCount = 0;
    int m_trashCount = 0;
    int m_lastColumnCount = 0;

    // Sidebar widgets
    QLabel* m_brandSubLabel = nullptr;
    QPushButton* m_allNotesBtn = nullptr;
    QPushButton* m_recentBtn = nullptr;
    QPushButton* m_trashBtn = nullptr;
    QPushButton* m_newFolderBtn = nullptr;
    QTreeWidget* m_folderTree = nullptr;
    QLabel* m_storagePathLabel = nullptr;
    QLabel* m_syncBadgeIcon = nullptr;
    QLabel* m_syncStatusLabel = nullptr;
    QPushButton* m_syncBtn = nullptr;
    QTimer m_syncPollTimer;

    // Header widgets
    QWidget* m_breadcrumbHost = nullptr;
    QHBoxLayout* m_breadcrumbLayout = nullptr;
    QLabel* m_countLabel = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QPushButton* m_importPdfBtn = nullptr;
    QPushButton* m_importOneNoteBtn = nullptr;
    QPushButton* m_newNoteBtn = nullptr;
    QPushButton* m_emptyTrashBtn = nullptr;
    QPushButton* m_fullscreenBtn = nullptr;

    // Shelf content area (Trash banner + Folders section + Notebooks section)
    QScrollArea* m_scrollArea = nullptr;
    QWidget* m_shelfHost = nullptr;
    QVBoxLayout* m_shelfLayout = nullptr;

    QLabel* m_trashBanner = nullptr;
    QWidget* m_foldersSection = nullptr;
    QPushButton* m_foldersAddBtn = nullptr;
    QGridLayout* m_foldersGrid = nullptr;

    QWidget* m_notesSection = nullptr;
    QLabel* m_notesSectionLabel = nullptr;
    QGridLayout* m_notesGrid = nullptr;

    QWidget* m_emptyStateHost = nullptr;
};
