#pragma once

#include "core/Types.h"

#include <QFrame>
#include <functional>

class AppSettings;
class Canvas;
class QComboBox;
class QLabel;
class QPushButton;

// Floating right-side Settings panel (slides in/out smoothly over Canvas
// without resizing the canvas -> zero lag, zero un-rendered squares!).
class SettingsDrawer : public QFrame {
    Q_OBJECT

public:
    SettingsDrawer(Canvas* canvas, AppSettings* settings, QWidget* parent = nullptr);
    void refreshCurrentPageUi();

signals:
    void barEdgeChanged(BarEdge edge);
    void exportNoteRequested();
    void managePagesRequested();
    void closeRequested();

private:
    void populateActionBox(QComboBox* box, PenButtonAction current);

    Canvas* m_canvas = nullptr;
    AppSettings* m_settings = nullptr;

    int m_lastPaperIndex = 0;
    std::function<void()> m_syncPageOverrideUi;
    PenButtonBinding m_bindings[3];
    QPushButton* m_detectBtns[2] = {nullptr, nullptr};
    QLabel* m_bindLabels[2] = {nullptr, nullptr};
};
