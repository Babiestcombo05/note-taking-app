#pragma once

#include <QFrame>
#include <QImage>
#include <QTimer>

class AppSettings;
class Canvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QNetworkAccessManager;
class QNetworkReply;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTextBrowser;

// Modular Left-Side Advanced Tools Sidebar (slides in smoothly from the left edge).
// Hosts extensible study & productivity tools:
//   0) Scientific Calculator (expression parser, DEG/RAD, history, paste onto page)
//   1) AI Assistant (page-aware Gemini vision/text helper + quick study actions)
//   2) Study Timer (Pomodoro & Stopwatch)
class LeftToolSidebar : public QFrame {
    Q_OBJECT

public:
    enum class Tool {
        Calculator = 0,
        AiAssistant = 1,
        StudyTimer = 2
    };

    LeftToolSidebar(Canvas* canvas, AppSettings* settings, QWidget* parent = nullptr);

    Tool activeTool() const { return m_activeTool; }
    void setActiveTool(Tool tool);
    void setCustomAttachment(const QImage& image, const QString& label = "Lasso Selection");
    void clearCustomAttachment();

signals:
    void activeToolChanged(Tool tool);
    void insertImageRequested(const QImage& image, const QString& toastLabel);
    void closeRequested();

private:
    QWidget* buildCalculatorPage();
    QWidget* buildAiAssistantPage();
    QWidget* buildStudyTimerPage();

    // Calculator helpers
    void evalCalculatorExpression(bool recordHistory);
    void insertCalcToken(const QString& token);
    void insertCalcResultOnPage();

    // AI Assistant helpers
    void sendAiPrompt(const QString& promptOverride = QString());
    void fetchAvailableModels();
    void appendAiMessage(const QString& role, const QString& text,
                         bool isError = false, const QImage& attachedThumb = QImage());
    void refreshAiStatusBadge();
    void insertLastAiReplyOnPage();

    // Study Timer helpers
    void setTimerMode(int modeIdx);
    void tickStudyTimer();
    void updateTimerDisplay();

    Canvas* m_canvas = nullptr;
    AppSettings* m_settings = nullptr;

    Tool m_activeTool = Tool::Calculator;
    QLabel* m_headerTitle = nullptr;
    QPushButton* m_tabBtns[3] = {nullptr, nullptr, nullptr};
    QStackedWidget* m_pages = nullptr;

    // Calculator widgets & state
    QLineEdit* m_calcInput = nullptr;
    QLabel* m_calcResultLabel = nullptr;
    QPushButton* m_calcDegRadBtn = nullptr;
    QListWidget* m_calcHistory = nullptr;
    bool m_calcUseDegrees = true;
    double m_calcLastAns = 0.0;
    QString m_calcLastExpr;
    QString m_calcLastResultStr;

    // AI Assistant widgets & state
    QLabel* m_aiStatusLabel = nullptr;
    QFrame* m_aiConfigCard = nullptr;
    QLineEdit* m_aiKeyEdit = nullptr;
    QComboBox* m_aiModelCombo = nullptr;
    QPushButton* m_aiLoadModelsBtn = nullptr;
    QCheckBox* m_aiAttachPageCb = nullptr;
    QFrame* m_aiSelectionCard = nullptr;
    QLabel* m_aiSelectionThumb = nullptr;
    QLabel* m_aiSelectionText = nullptr;
    QImage m_aiCustomImage;
    QString m_aiCustomLabel;
    QTextBrowser* m_aiChatView = nullptr;
    QLineEdit* m_aiPromptEdit = nullptr;
    QPushButton* m_aiSendBtn = nullptr;
    QPushButton* m_aiPasteBtn = nullptr;
    QNetworkAccessManager* m_netMgr = nullptr;
    QNetworkReply* m_activeReply = nullptr;
    QString m_lastAiResponse;

    // Study Timer widgets & state
    QLabel* m_timerDisplay = nullptr;
    QLabel* m_timerSubLabel = nullptr;
    QProgressBar* m_timerProgress = nullptr;
    QPushButton* m_timerStartBtn = nullptr;
    QPushButton* m_timerModeBtns[4] = {nullptr, nullptr, nullptr, nullptr};
    QTimer m_studyTimer;
    int m_timerMode = 0;       // 0 = Pomodoro 25m, 1 = Focus 50m, 2 = Break 5m, 3 = Stopwatch
    int m_timerTotalSecs = 25 * 60;
    int m_timerCurrentSecs = 25 * 60;
    bool m_timerRunning = false;
};
