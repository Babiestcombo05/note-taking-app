#pragma once

#include "core/Types.h"

#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QString>

namespace NoteStorage {

constexpr const char* kNoteExtension = ".noteapp";
constexpr const char* kFolderMetaFile = ".folder.json";

struct NoteSummary {
    QString filePath;
    QString folderPath;
    QString title;
    QDateTime modifiedAt;
    QColor paperBgColor = QColor("#FFFFFF");
    QColor patternColor = QColor("#D0DCEB");
    PaperMode paperMode = PaperMode::HalfInfinite;
    PaperPattern paperPattern = PaperPattern::Grid;
    bool hasPdf = false;
    QPixmap thumbnail;
    QPixmap coverImage; // Non-null when the user set a custom notebook cover image
};

struct FolderMeta {
    QString folderPath;
    QString name;
    QString symbol = "folder";
    QColor color = QColor("#2563EB");
    QPixmap coverImage; // Non-null when the user set a custom folder cover image
    int noteCount = 0;
    int subfolderCount = 0;
};

// Ensures the root directory exists on disk.
bool ensureRootExists(const QString& rootPath);

// Strips invalid Windows filename characters.
QString sanitizeFileName(const QString& name);

// Generates a non-colliding .noteapp file path inside folderPath.
QString uniqueNotePath(const QString& folderPath, const QString& desiredTitle);

// Atomically saves a NoteDocument (including strokes, images, PDF asset refs, cover & thumbnail).
bool saveNote(const QString& filePath, const NoteDocument& doc);

// Loads a full NoteDocument (re-attaching live shared QPdfDocument handles for sharp zoom).
bool loadNote(const QString& filePath, NoteDocument& outDoc);

// Reads lightweight metadata + cached thumbnail + custom cover for Library cards.
NoteSummary readNoteSummary(const QString& filePath);

// Updates (or clears if null) a note's custom cover image atomically on disk.
bool setNoteCover(const QString& filePath, const QImage& coverImage);

// Reads/writes folder visual customization (.folder.json) — symbol, color, and optional cover image.
FolderMeta readFolderMeta(const QString& folderPath);
bool saveFolderMeta(const QString& folderPath, const QString& symbol,
                    const QColor& color, const QImage& coverImage);

// Lists notes inside a specific folder (or recursively across rootPath if recursive == true).
QList<NoteSummary> listNotes(const QString& folderPath, bool recursive);

// Lists all real subfolders under parentFolder (excluding hidden folders like ".assets").
QStringList listSubfolders(const QString& parentFolder);

// Renames a note file and updates its stored title field.
bool renameNote(const QString& oldFilePath, const QString& newTitle, QString& outNewFilePath);

// Moves a note file (and copies any referenced .assets PDFs) into targetFolderPath.
bool moveNote(const QString& filePath, const QString& targetFolderPath, QString& outNewFilePath);

// Safely deletes a note file or folder permanently (handles Windows OneDrive cloud/read-only folders cleanly).
bool deleteNoteFile(const QString& filePath, QString* outError = nullptr);
bool deleteFolder(const QString& folderPath, QString* outError = nullptr);

// --- In-App Trash (<storageRoot>/.trash/) ---
struct TrashedItem {
    QString trashEntryDir;      // <root>/.trash/<uniqueId>
    QString storedPath;         // actual .noteapp file or folder inside trashEntryDir
    bool isFolder = false;
    QString originalRelParent;  // original parent folder relative to storageRoot ("" = root)
    QDateTime deletedAt;
    NoteSummary noteSummary;    // populated when !isFolder
    FolderMeta folderMeta;      // populated when isFolder
};

bool moveNoteToAppTrash(const QString& rootPath, const QString& filePath, QString* outError = nullptr);
bool moveFolderToAppTrash(const QString& rootPath, const QString& folderPath, QString* outError = nullptr);
QList<TrashedItem> listTrashItems(const QString& rootPath);
bool restoreTrashItem(const QString& rootPath, const TrashedItem& item, QString* outError = nullptr);
bool permanentlyDeleteTrashItem(const TrashedItem& item, QString* outError = nullptr);
bool emptyAppTrash(const QString& rootPath, QString* outError = nullptr);

// --- Multi-Cloud Sync (OneDrive, Google Drive, Dropbox, iCloud, Custom) & Green-Tick Pinning ---
enum class CloudProvider {
    None,
    OneDrive,
    GoogleDrive,
    Dropbox,
    ICloudDrive,
    CustomCloud
};

enum class SyncState {
    LocalOnly,          // Sync off or local-only folder
    SyncedGreenTick,    // Cloud folder active, client running & pinned (green checkmark)
    SyncingOrUnpinned,  // Cloud folder waiting on pin / sync pass
    ClientNotRunning    // Cloud folder detected, but desktop sync app is not running
};

struct DetectedCloudDrive {
    CloudProvider provider = CloudProvider::None;
    QString name;
    QString rootPath;
    bool running = false;
};

struct CloudSyncStatus {
    SyncState state = SyncState::LocalOnly;
    CloudProvider provider = CloudProvider::None;
    QString providerName = "Local";
    bool insideCloudDrive = false;
    bool clientRunning = false;
    bool pinnedLocally = false;
    QString statusText;
};

QString cloudProviderName(CloudProvider provider);
QList<DetectedCloudDrive> detectCloudDrives();
CloudProvider detectProviderForPath(const QString& path);
bool isCloudClientRunning(CloudProvider provider);
bool pinPathForCloudSync(const QString& path, bool recursive);
CloudSyncStatus inspectCloudSyncStatus(const QString& folderPath, bool syncEnabled);
int copyNotesTree(const QString& srcFolder, const QString& dstFolder);

} // namespace NoteStorage
