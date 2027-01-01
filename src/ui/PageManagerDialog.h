#pragma once

#include <QDialog>

class Canvas;
class QGridLayout;
class QLabel;
class QScrollArea;

// Visual multi-page manager for finite page layouts (A4 / Custom):
//   - Live 2x HiDPI page thumbnails
//   - Click a page to jump directly to it
//   - Drag-and-drop OR 1-tap ← / → buttons to reorder pages
//   - Add page, Insert blank page after, Duplicate page, and Delete/Clear page (all Undoable!)
class PageManagerDialog : public QDialog {
    Q_OBJECT

public:
    explicit PageManagerDialog(Canvas* canvas, QWidget* parent = nullptr);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void rebuildGrid();

    Canvas* m_canvas = nullptr;
    QLabel* m_countLabel = nullptr;
    QScrollArea* m_scrollArea = nullptr;
    QWidget* m_gridHost = nullptr;
    QGridLayout* m_gridLayout = nullptr;
    int m_lastCols = 0;
};
