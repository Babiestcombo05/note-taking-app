#pragma once

#include "core/Types.h"

#include <QList>
#include <QString>
#include <functional>

// Native Microsoft OneNote -> NoteApp Importer:
//   - Reads live OneNote Desktop Notebooks / Sections / Pages (or .one / .onepkg files)
//     via Windows OneNote COM API (`OneNote.Application`).
//   - Decodes OneNote handwritten ink (`<one:InkDrawing>` / `<one:InkWord>` ISF streams)
//     using Windows WPF `System.Windows.Ink.StrokeCollection` into 100% editable,
//     pressure-sensitive NoteApp strokes (preserving Pen vs Highlighter, color & width!).
//   - Extracts embedded images & PDF printouts (`<one:Image>`) and typed text outlines (`<one:Outline>`)
//     at their exact millimeter positions, plus page background color & Grid/Lined/Blank rule lines.
namespace OneNoteImporter {

struct PageInfo {
    QString id;
    QString name;
    QString notebookName;
    QString sectionPath; // e.g. "Quantum Physics" or "Semester 2 / Quantum Physics"
    QString lastModified;
};

struct SectionInfo {
    QString id;
    QString name;
    QString notebookName;
    QString groupPath;
    QList<PageInfo> pages;
};

struct NotebookInfo {
    QString id;
    QString name;
    QList<SectionInfo> sections;
};

struct ImportStats {
    int strokeCount = 0;
    int imageCount = 0;
    int vectorPdfPageCount = 0;
    int textBlockCount = 0;
};

// Returns true on Windows builds where the OneNote Desktop COM bridge is supported.
bool isPlatformSupported();

// Queries the live OneNote Desktop hierarchy (Notebooks -> Sections -> Pages).
bool fetchLiveHierarchy(QList<NotebookInfo>& outNotebooks, QString* outError = nullptr,
                        const std::function<bool()>& isCancelled = nullptr);

// Opens a .one or .onepkg file on disk via OneNote COM and lists its sections & pages.
bool openFileHierarchy(const QString& oneFilePath, QList<NotebookInfo>& outNotebooks,
                       QString* outError = nullptr,
                       const std::function<bool()>& isCancelled = nullptr);

// Extracts one OneNote page by ID into a fully editable NoteDocument.
bool importPage(const PageInfo& page, NoteDocument& outDoc, bool includeTypedText = true,
                ImportStats* outStats = nullptr, QString* outError = nullptr,
                const std::function<bool()>& isCancelled = nullptr);

} // namespace OneNoteImporter
