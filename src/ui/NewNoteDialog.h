#pragma once

#include "core/Types.h"

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QString>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QWidget;

struct NewNoteConfig {
    QString title;
    PaperMode paperMode = PaperMode::HalfInfinite;
    PaperPattern paperPattern = PaperPattern::Grid;
    qreal pageWidthMm = 210.0;
    qreal pageHeightMm = 297.0;
    QColor paperBgColor = QColor("#FFFFFF");
    QColor patternColor = QColor("#D0DCEB");
    QImage coverImage; // Null -> live page preview; Non-null -> ready layout or personal image
};

// GoodNotes-style New Note Studio dialog:
//   - Live notebook preview on the left (updates in real time with cover, title & paper)
//   - Tab 1 (Cover): 9 ready-made vector cover layouts + Live Page Preview + Personalized image upload
//   - Tab 2 (Paper Layout): 6 visual ready paper presets + full mode/pattern/theme/custom-size controls
class NewNoteDialog : public QDialog {
    Q_OBJECT

public:
    explicit NewNoteDialog(QWidget* parent = nullptr);

    NewNoteConfig resultConfig() const;

    // Renders one of the built-in ready-made notebook cover templates (index 1..9) cleanly at any size.
    static QImage renderReadyCover(int templateId, const QString& titleText,
                                   bool showTitle, int wPx = 440, int hPx = 580);
    static int readyCoverCount();
    static QString readyCoverName(int templateId);

private:
    enum class CoverSource { LivePreview, ReadyTemplate, PersonalImage };

    void refreshPreview();
    void updateCoverButtons();
    void updatePaperPresetButtons();
    void applyPaperPreset(int presetIdx);
    void syncPaperPresetFromCombos();

    QLineEdit* m_titleEdit = nullptr;
    QLabel* m_previewImageLbl = nullptr;
    QLabel* m_previewTitleLbl = nullptr;
    QLabel* m_previewMetaLbl = nullptr;

    QPushButton* m_coverTabBtn = nullptr;
    QPushButton* m_paperTabBtn = nullptr;
    QStackedWidget* m_tabsStack = nullptr;

    // Cover controls
    CoverSource m_coverSource = CoverSource::LivePreview;
    int m_selectedTemplateId = 0; // 0 = live preview, 1..9 = ready cover
    QImage m_personalCover;
    QString m_personalCoverName;
    QCheckBox* m_showTitleCb = nullptr;
    QLabel* m_personalStatusLbl = nullptr;
    QPushButton* m_clearPersonalBtn = nullptr;
    QList<QPushButton*> m_coverButtons;

    // Paper controls
    int m_selectedPaperPreset = 0;
    QList<QPushButton*> m_paperPresetButtons;
    QComboBox* m_modeCombo = nullptr;
    QWidget* m_customRowWidget = nullptr;
    QDoubleSpinBox* m_wSpin = nullptr;
    QDoubleSpinBox* m_hSpin = nullptr;
    QComboBox* m_patCombo = nullptr;
    QComboBox* m_themeCombo = nullptr;
    bool m_syncingCombos = false;
};

// Reusable cover picker for existing notes (choose between Ready Covers, Personalized Image, or Live Preview).
bool pickNoteCoverDialog(QWidget* parent, const QString& noteTitle,
                         const QImage& currentCover, QImage& outCover);
