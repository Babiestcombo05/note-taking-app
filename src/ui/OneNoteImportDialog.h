#pragma once

#include "core/OneNoteImporter.h"

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

// Interactive OneNote -> NoteApp migration dialog:
//   - Lists all live Microsoft OneNote Notebooks, Sections, and Pages (or opens a .one/.onepkg file)
//   - Lets you check any combination of pages/sections/notebooks to convert
//   - Translates handwritten ISF ink into editable NoteApp strokes, preserves embedded images/PDF
//     printouts, typed text blocks, page background & rule lines, and folder structure!
class OneNoteImportDialog : public QDialog {
    Q_OBJECT

public:
    explicit OneNoteImportDialog(const QString& targetFolder, QWidget* parent = nullptr);

    QStringList importedNotePaths() const { return m_importedPaths; }

private:
    void loadLiveNotebooks();
    void openLocalOneNoteFile();
    void populateTree(const QList<OneNoteImporter::NotebookInfo>& notebooks);
    void filterTree(const QString& query);
    void updateSelectionSummary();
    QList<OneNoteImporter::PageInfo> collectCheckedPages() const;
    void runImport();

    QString m_targetFolder;
    QList<OneNoteImporter::NotebookInfo> m_notebooks;
    QStringList m_importedPaths;

    QLineEdit* m_searchEdit = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_statusLabel = nullptr;
    QCheckBox* m_createFoldersCb = nullptr;
    QCheckBox* m_includeTextCb = nullptr;
    QProgressBar* m_progressBar = nullptr;
    QPushButton* m_refreshBtn = nullptr;
    QPushButton* m_openFileBtn = nullptr;
    QPushButton* m_importBtn = nullptr;
    QPushButton* m_closeBtn = nullptr;
    bool m_importing = false;
    bool m_cancelled = false;
};
