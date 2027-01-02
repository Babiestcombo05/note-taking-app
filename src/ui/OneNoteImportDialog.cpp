#include "ui/OneNoteImportDialog.h"
#include "core/NoteStorage.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr int kRoleKind = Qt::UserRole;          // 0=Notebook, 1=Section, 2=Page
constexpr int kRoleNbIdx = Qt::UserRole + 1;
constexpr int kRoleSecIdx = Qt::UserRole + 2;
constexpr int kRolePageIdx = Qt::UserRole + 3;
} // namespace

OneNoteImportDialog::OneNoteImportDialog(const QString& targetFolder, QWidget* parent)
    : QDialog(parent), m_targetFolder(targetFolder) {
    setWindowTitle("Import from Microsoft OneNote");
    resize(640, 560);
    setMinimumSize(480, 420);
    setStyleSheet("QDialog { background-color: #F8FAFC; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Top Header Banner (OneNote purple accent)
    auto* header = new QFrame(this);
    header->setStyleSheet("QFrame { background: #FFFFFF; border-bottom: 1px solid #E2E8F0; }");
    auto* hLay = new QHBoxLayout(header);
    hLay->setContentsMargins(20, 14, 18, 14);
    hLay->setSpacing(10);

    auto* badge = new QLabel("N", header);
    badge->setFixedSize(36, 36);
    badge->setAlignment(Qt::AlignCenter);
    badge->setStyleSheet(
        "background: #7719AA; color: #FFFFFF; border-radius: 10px; "
        "font-size: 16px; font-weight: 800; border: none;");

    auto* titleCol = new QVBoxLayout();
    titleCol->setSpacing(2);
    auto* titleLbl = new QLabel("Import from Microsoft OneNote", header);
    titleLbl->setStyleSheet("color: #0F172A; font-size: 15.5px; font-weight: 800; border: none;");
    auto* subLbl = new QLabel(
        "Converts OneNote handwriting into editable Scripta strokes, keeping images, printouts & folders", header);
    subLbl->setStyleSheet("color: #64748B; font-size: 11.5px; border: none;");
    titleCol->addWidget(titleLbl);
    titleCol->addWidget(subLbl);

    hLay->addWidget(badge);
    hLay->addLayout(titleCol, 1);
    root->addWidget(header);

    // Main Content Body
    auto* body = new QVBoxLayout();
    body->setContentsMargins(18, 14, 18, 14);
    body->setSpacing(10);

    // Action Bar: Search + Refresh Live OneNote + Open .one/.onepkg File
    auto* barRow = new QHBoxLayout();
    barRow->setSpacing(8);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText("Filter notebooks, sections, or pages…");
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setStyleSheet(
        "QLineEdit { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
        "border-radius: 9px; padding: 7px 11px; font-size: 12.5px; }"
        "QLineEdit:focus { border: 1.5px solid #7719AA; }");
    connect(m_searchEdit, &QLineEdit::textChanged, this, &OneNoteImportDialog::filterTree);

    const QString secBtnStyle =
        "QPushButton { background: #FFFFFF; color: #1E293B; border: 1px solid #CBD5E1; "
        "border-radius: 9px; padding: 7px 12px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #F5F3FF; border-color: #C4B5FD; color: #6D28D9; }";

    m_refreshBtn = new QPushButton("↻ Live OneNote", this);
    m_refreshBtn->setCursor(Qt::PointingHandCursor);
    m_refreshBtn->setFocusPolicy(Qt::NoFocus);
    m_refreshBtn->setToolTip("Reload notebooks from installed Microsoft OneNote Desktop");
    m_refreshBtn->setStyleSheet(secBtnStyle);
    connect(m_refreshBtn, &QPushButton::clicked, this, &OneNoteImportDialog::loadLiveNotebooks);

    m_openFileBtn = new QPushButton("Open .one / .onepkg…", this);
    m_openFileBtn->setCursor(Qt::PointingHandCursor);
    m_openFileBtn->setFocusPolicy(Qt::NoFocus);
    m_openFileBtn->setToolTip("Browse for a local .one section or .onepkg notebook package");
    m_openFileBtn->setStyleSheet(secBtnStyle);
    connect(m_openFileBtn, &QPushButton::clicked, this, &OneNoteImportDialog::openLocalOneNoteFile);

    barRow->addWidget(m_searchEdit, 1);
    barRow->addWidget(m_refreshBtn);
    barRow->addWidget(m_openFileBtn);
    body->addLayout(barRow);

    // Quick Select All / Clear row
    auto* selRow = new QHBoxLayout();
    m_statusLabel = new QLabel("Connecting to Microsoft OneNote…", this);
    m_statusLabel->setStyleSheet("color: #475569; font-size: 12px; font-weight: 600;");

    const QString linkStyle =
        "QPushButton { background: transparent; color: #6D28D9; border: none; "
        "font-size: 11.5px; font-weight: 700; padding: 2px 6px; }"
        "QPushButton:hover { text-decoration: underline; }";

    auto* selAllBtn = new QPushButton("Select All", this);
    selAllBtn->setCursor(Qt::PointingHandCursor);
    selAllBtn->setFocusPolicy(Qt::NoFocus);
    selAllBtn->setStyleSheet(linkStyle);
    connect(selAllBtn, &QPushButton::clicked, this, [this]() {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            m_tree->topLevelItem(i)->setCheckState(0, Qt::Checked);
        }
        updateSelectionSummary();
    });

    auto* clrSelBtn = new QPushButton("Clear", this);
    clrSelBtn->setCursor(Qt::PointingHandCursor);
    clrSelBtn->setFocusPolicy(Qt::NoFocus);
    clrSelBtn->setStyleSheet(linkStyle);
    connect(clrSelBtn, &QPushButton::clicked, this, [this]() {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            m_tree->topLevelItem(i)->setCheckState(0, Qt::Unchecked);
        }
        updateSelectionSummary();
    });

    selRow->addWidget(m_statusLabel, 1);
    selRow->addWidget(selAllBtn);
    selRow->addWidget(clrSelBtn);
    body->addLayout(selRow);

    // Checkable OneNote Tree
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setAnimated(true);
    m_tree->setIndentation(20);
    m_tree->setStyleSheet(
        "QTreeWidget { background: #FFFFFF; border: 1px solid #CBD5E1; border-radius: 10px; "
        "padding: 6px; font-size: 13px; color: #0F172A; }"
        "QTreeWidget::item { padding: 4px 2px; border-radius: 5px; }"
        "QTreeWidget::item:hover { background: #F5F3FF; }");
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int) {
        updateSelectionSummary();
    });
    body->addWidget(m_tree, 1);

    // Options Row
    auto* optRow = new QHBoxLayout();
    optRow->setSpacing(16);
    m_createFoldersCb = new QCheckBox("Also create Notebook & Section subfolders", this);
    m_createFoldersCb->setChecked(false);
    m_createFoldersCb->setToolTip("Off by default: imported notes are saved directly into the current folder without creating extra folders.");
    m_createFoldersCb->setStyleSheet("QCheckBox { font-size: 12px; color: #1E293B; font-weight: 600; }");

    m_includeTextCb = new QCheckBox("Include typed text blocks", this);
    m_includeTextCb->setChecked(true);
    m_includeTextCb->setStyleSheet("QCheckBox { font-size: 12px; color: #1E293B; font-weight: 600; }");

    optRow->addWidget(m_createFoldersCb);
    optRow->addWidget(m_includeTextCb);
    optRow->addStretch(1);
    body->addLayout(optRow);

    // Progress Bar (shown during import)
    m_progressBar = new QProgressBar(this);
    m_progressBar->setFixedHeight(8);
    m_progressBar->setTextVisible(false);
    m_progressBar->setStyleSheet(
        "QProgressBar { background: #E2E8F0; border: none; border-radius: 4px; }"
        "QProgressBar::chunk { background: #7719AA; border-radius: 4px; }");
    m_progressBar->hide();
    body->addWidget(m_progressBar);

    // Bottom Buttons
    auto* footRow = new QHBoxLayout();
    footRow->setSpacing(8);
    m_closeBtn = new QPushButton("Cancel", this);
    m_closeBtn->setCursor(Qt::PointingHandCursor);
    m_closeBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 16px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }"
        "QPushButton:hover { background: #E2E8F0; }");
    connect(m_closeBtn, &QPushButton::clicked, this, [this]() {
        if (m_importing) {
            m_cancelled = true;
            m_statusLabel->setText("Cancelling import…");
        } else {
            reject();
        }
    });

    m_importBtn = new QPushButton("Import Selected Pages", this);
    m_importBtn->setEnabled(false);
    m_importBtn->setCursor(Qt::PointingHandCursor);
    m_importBtn->setStyleSheet(
        "QPushButton { background: #7719AA; color: #FFFFFF; border: none; "
        "border-radius: 16px; padding: 8px 20px; font-size: 12.5px; font-weight: 700; }"
        "QPushButton:hover { background: #601389; }"
        "QPushButton:disabled { background: #CBD5E1; color: #FFFFFF; }");
    connect(m_importBtn, &QPushButton::clicked, this, &OneNoteImportDialog::runImport);

    footRow->addStretch(1);
    footRow->addWidget(m_closeBtn);
    footRow->addWidget(m_importBtn);
    body->addLayout(footRow);

    root->addLayout(body, 1);

    // Kick off live OneNote discovery right after dialog shows!
    QTimer::singleShot(40, this, &OneNoteImportDialog::loadLiveNotebooks);
}

void OneNoteImportDialog::loadLiveNotebooks() {
    if (!OneNoteImporter::isPlatformSupported()) {
        m_statusLabel->setText("Direct OneNote Desktop import is currently Windows-only.");
        return;
    }
    m_tree->clear();
    m_notebooks.clear();
    m_importBtn->setEnabled(false);
    m_refreshBtn->setEnabled(false);
    m_openFileBtn->setEnabled(false);
    m_statusLabel->setText("Reading notebooks from Microsoft OneNote…");
    QApplication::processEvents();

    QList<OneNoteImporter::NotebookInfo> nbs;
    QString err;
    const bool ok = OneNoteImporter::fetchLiveHierarchy(nbs, &err);

    m_refreshBtn->setEnabled(true);
    m_openFileBtn->setEnabled(true);

    if (!ok) {
        m_statusLabel->setText("Could not connect to OneNote Desktop: " + err);
        return;
    }
    populateTree(nbs);
}

void OneNoteImportDialog::openLocalOneNoteFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, "Open OneNote Section or Notebook Package", QString(),
        "OneNote Files (*.one *.onepkg);;All Files (*)");
    if (path.isEmpty()) return;

    m_tree->clear();
    m_notebooks.clear();
    m_importBtn->setEnabled(false);
    m_refreshBtn->setEnabled(false);
    m_openFileBtn->setEnabled(false);
    m_statusLabel->setText("Opening " + QFileInfo(path).fileName() + " via OneNote…");
    QApplication::processEvents();

    QList<OneNoteImporter::NotebookInfo> nbs;
    QString err;
    const bool ok = OneNoteImporter::openFileHierarchy(path, nbs, &err);

    m_refreshBtn->setEnabled(true);
    m_openFileBtn->setEnabled(true);

    if (!ok) {
        m_statusLabel->setText("Could not open OneNote file: " + err);
        return;
    }
    populateTree(nbs);
}

void OneNoteImportDialog::populateTree(const QList<OneNoteImporter::NotebookInfo>& notebooks) {
    m_notebooks = notebooks;
    m_tree->blockSignals(true);
    m_tree->clear();

    int totalPages = 0;
    for (int nbIdx = 0; nbIdx < m_notebooks.size(); ++nbIdx) {
        const auto& nb = m_notebooks[nbIdx];
        auto* nbItem = new QTreeWidgetItem(m_tree);
        nbItem->setText(0, QString("📓  %1").arg(nb.name));
        QFont nbFont = nbItem->font(0);
        nbFont.setBold(true);
        nbItem->setFont(0, nbFont);
        nbItem->setFlags(nbItem->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
        nbItem->setCheckState(0, Qt::Unchecked);
        nbItem->setData(0, kRoleKind, 0);
        nbItem->setData(0, kRoleNbIdx, nbIdx);

        for (int secIdx = 0; secIdx < nb.sections.size(); ++secIdx) {
            const auto& sec = nb.sections[secIdx];
            auto* secItem = new QTreeWidgetItem(nbItem);
            const QString secLabel = sec.groupPath.isEmpty()
                                         ? sec.name
                                         : QString("%1 / %2").arg(sec.groupPath, sec.name);
            secItem->setText(0, QString("📂  %1  (%2)").arg(secLabel).arg(sec.pages.size()));
            secItem->setFlags(secItem->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
            secItem->setCheckState(0, Qt::Unchecked);
            secItem->setData(0, kRoleKind, 1);
            secItem->setData(0, kRoleNbIdx, nbIdx);
            secItem->setData(0, kRoleSecIdx, secIdx);

            for (int pgIdx = 0; pgIdx < sec.pages.size(); ++pgIdx) {
                const auto& pg = sec.pages[pgIdx];
                auto* pgItem = new QTreeWidgetItem(secItem);
                pgItem->setText(0, QString("📄  %1").arg(pg.name));
                pgItem->setFlags(pgItem->flags() | Qt::ItemIsUserCheckable);
                pgItem->setCheckState(0, Qt::Unchecked);
                pgItem->setData(0, kRoleKind, 2);
                pgItem->setData(0, kRoleNbIdx, nbIdx);
                pgItem->setData(0, kRoleSecIdx, secIdx);
                pgItem->setData(0, kRolePageIdx, pgIdx);
                ++totalPages;
            }
        }
        nbItem->setExpanded(true);
    }

    m_tree->blockSignals(false);
    if (totalPages == 0) {
        m_statusLabel->setText("No OneNote pages found. Open a notebook in OneNote or pick a .one / .onepkg file.");
    } else {
        m_statusLabel->setText(QString("Found %1 notebook%2 (%3 page%4) — check what you want to import")
                                   .arg(m_notebooks.size())
                                   .arg(m_notebooks.size() == 1 ? "" : "s")
                                   .arg(totalPages)
                                   .arg(totalPages == 1 ? "" : "s"));
    }
    updateSelectionSummary();
}

void OneNoteImportDialog::filterTree(const QString& query) {
    const QString q = query.trimmed().toLower();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* nbItem = m_tree->topLevelItem(i);
        bool nbVisible = q.isEmpty() || nbItem->text(0).toLower().contains(q);
        for (int j = 0; j < nbItem->childCount(); ++j) {
            QTreeWidgetItem* secItem = nbItem->child(j);
            bool secVisible = q.isEmpty() || secItem->text(0).toLower().contains(q);
            bool anyPageVis = false;
            for (int k = 0; k < secItem->childCount(); ++k) {
                QTreeWidgetItem* pgItem = secItem->child(k);
                const bool match = q.isEmpty() || secVisible || pgItem->text(0).toLower().contains(q);
                pgItem->setHidden(!match);
                if (match) anyPageVis = true;
            }
            const bool showSec = secVisible || anyPageVis;
            secItem->setHidden(!showSec);
            if (showSec) nbVisible = true;
        }
        nbItem->setHidden(!nbVisible);
    }
}

QList<OneNoteImporter::PageInfo> OneNoteImportDialog::collectCheckedPages() const {
    QList<OneNoteImporter::PageInfo> out;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* nbItem = m_tree->topLevelItem(i);
        for (int j = 0; j < nbItem->childCount(); ++j) {
            QTreeWidgetItem* secItem = nbItem->child(j);
            for (int k = 0; k < secItem->childCount(); ++k) {
                QTreeWidgetItem* pgItem = secItem->child(k);
                if (pgItem->checkState(0) == Qt::Checked) {
                    const int nbIdx = pgItem->data(0, kRoleNbIdx).toInt();
                    const int secIdx = pgItem->data(0, kRoleSecIdx).toInt();
                    const int pgIdx = pgItem->data(0, kRolePageIdx).toInt();
                    if (nbIdx >= 0 && nbIdx < m_notebooks.size() &&
                        secIdx >= 0 && secIdx < m_notebooks[nbIdx].sections.size() &&
                        pgIdx >= 0 && pgIdx < m_notebooks[nbIdx].sections[secIdx].pages.size()) {
                        out.append(m_notebooks[nbIdx].sections[secIdx].pages[pgIdx]);
                    }
                }
            }
        }
    }
    return out;
}

void OneNoteImportDialog::updateSelectionSummary() {
    const int n = collectCheckedPages().size();
    m_importBtn->setEnabled(n > 0);
    m_importBtn->setText(n == 0 ? "Import Selected Pages"
                                : (n == 1 ? "Import 1 Page"
                                          : QString("Import %1 Pages").arg(n)));
}

void OneNoteImportDialog::runImport() {
    const QList<OneNoteImporter::PageInfo> selected = collectCheckedPages();
    if (selected.isEmpty()) return;

    m_importing = true;
    m_cancelled = false;
    m_importBtn->setEnabled(false);
    m_refreshBtn->setEnabled(false);
    m_openFileBtn->setEnabled(false);
    m_closeBtn->setText("Cancel");
    m_closeBtn->setEnabled(true);
    m_tree->setEnabled(false);

    if (selected.size() == 1) {
        m_progressBar->setRange(0, 0); // Smooth pulsing indicator for single page
    } else {
        m_progressBar->setRange(0, selected.size());
        m_progressBar->setValue(0);
    }
    m_progressBar->show();

    const bool makeFolders = m_createFoldersCb->isChecked();
    const bool includeText = m_includeTextCb->isChecked();
    auto isCancelledFn = [this]() { return m_cancelled; };

    int totalStrokes = 0;
    int totalImages = 0;
    int totalVectorPdfPages = 0;
    int failures = 0;
    QString lastError;
    m_importedPaths.clear();

    for (int i = 0; i < selected.size(); ++i) {
        if (m_cancelled) break;
        const auto& pg = selected[i];
        m_statusLabel->setText(QString("Reading \"%1\" from OneNote (%2 / %3) — large pages may take ~1 min…")
                                   .arg(pg.name).arg(i + 1).arg(selected.size()));
        if (selected.size() > 1) m_progressBar->setValue(i);
        QApplication::processEvents();

        NoteDocument doc;
        OneNoteImporter::ImportStats st;
        QString err;
        if (!OneNoteImporter::importPage(pg, doc, includeText, &st, &err, isCancelledFn)) {
            if (m_cancelled) break;
            ++failures;
            lastError = err;
            continue;
        }

        // Determine destination folder (recreating Notebook / Section hierarchy cleanly if enabled)
        QString destFolder = m_targetFolder;
        if (makeFolders) {
            QDir d(destFolder);
            const QString nbClean = NoteStorage::sanitizeFileName(pg.notebookName);
            if (!nbClean.isEmpty()) {
                destFolder = d.filePath(nbClean);
                d = QDir(destFolder);
            }
            const QStringList secParts = pg.sectionPath.split('/', Qt::SkipEmptyParts);
            for (const QString& part : secParts) {
                const QString cleanPart = NoteStorage::sanitizeFileName(part);
                if (!cleanPart.isEmpty()) {
                    destFolder = d.filePath(cleanPart);
                    d = QDir(destFolder);
                }
            }
        }
        NoteStorage::ensureRootExists(destFolder);

        const QString savePath = NoteStorage::uniqueNotePath(destFolder, doc.title);
        if (NoteStorage::saveNote(savePath, doc)) {
            m_importedPaths.append(savePath);
            totalStrokes += st.strokeCount;
            totalImages += st.imageCount;
            totalVectorPdfPages += st.vectorPdfPageCount;
        } else {
            ++failures;
            lastError = "Failed to save " + savePath;
        }
    }

    m_importing = false;
    m_progressBar->setRange(0, std::max(1, static_cast<int>(selected.size())));
    m_progressBar->setValue(selected.size());
    m_tree->setEnabled(true);
    m_refreshBtn->setEnabled(true);
    m_openFileBtn->setEnabled(true);

    if (m_cancelled && m_importedPaths.isEmpty()) {
        m_progressBar->hide();
        m_statusLabel->setText("Import cancelled.");
        updateSelectionSummary();
        return;
    }

    if (m_importedPaths.isEmpty()) {
        m_progressBar->hide();
        m_statusLabel->setText("Import failed: " + lastError);
        QMessageBox::warning(this, "OneNote Import",
                             "Could not import the selected pages.\n\n" + lastError);
        updateSelectionSummary();
        return;
    }

    QString summary = QString("Successfully imported %1 page%2 (%3 editable stroke%4, %5 image%6%7)!")
                          .arg(m_importedPaths.size())
                          .arg(m_importedPaths.size() == 1 ? "" : "s")
                          .arg(totalStrokes)
                          .arg(totalStrokes == 1 ? "" : "s")
                          .arg(totalImages)
                          .arg(totalImages == 1 ? "" : "s")
                          .arg(totalVectorPdfPages > 0
                                   ? QString(" — %1 live vector PDF").arg(totalVectorPdfPages)
                                   : QString());
    if (failures > 0) {
        summary += QString("\n\n(%1 page%2 could not be imported: %3)")
                       .arg(failures).arg(failures == 1 ? "" : "s").arg(lastError);
    }
    QMessageBox::information(this, "OneNote Import Complete", summary);
    accept();
}
