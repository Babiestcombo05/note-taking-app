#include "ui/LeftToolSidebar.h"
#include "canvas/Canvas.h"
#include "core/AppSettings.h"
#include "core/LatexMathRenderer.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFont>
#include <QFontMetricsF>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE  = 2.71828182845904523536;

// Clean recursive-descent scientific expression evaluator:
// Supports + - * / ^ % parentheses, implicit multiplication (2pi, 3(4+5), 2sin(30)),
// sin/cos/tan/asin/acos/atan (DEG or RAD), sqrt, abs, ln, log, exp, floor, ceil, pi, e, ans.
class MathParser {
public:
    MathParser(const QString& input, bool useDegrees, double ans)
        : m_deg(useDegrees), m_ans(ans) {
        QString cleaned = input;
        cleaned.replace(QString::fromUtf8("×"), "*");
        cleaned.replace(QString::fromUtf8("÷"), "/");
        cleaned.replace(QString::fromUtf8("−"), "-");
        cleaned.replace(QString::fromUtf8("π"), "pi");
        cleaned.replace(QString::fromUtf8("√"), "sqrt");
        cleaned.replace(',', '.');
        m_src = cleaned.toStdString();
    }

    std::optional<double> parse(QString* outError = nullptr) {
        skipWs();
        if (m_pos >= m_src.size()) {
            return std::nullopt;
        }
        const double val = parseAddSub();
        skipWs();
        if (!m_ok || m_pos != m_src.size() || !std::isfinite(val)) {
            if (outError) {
                *outError = m_err.isEmpty() ? QString("Syntax error") : m_err;
            }
            return std::nullopt;
        }
        return val;
    }

private:
    void skipWs() {
        while (m_pos < m_src.size() && std::isspace(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
    }

    bool peekImplicitMul() {
        skipWs();
        if (m_pos >= m_src.size()) return false;
        const char ch = m_src[m_pos];
        return ch == '(' || std::isalpha(static_cast<unsigned char>(ch));
    }

    double parseAddSub() {
        double lhs = parseMulDiv();
        while (m_ok) {
            skipWs();
            if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-')) {
                const char op = m_src[m_pos++];
                const double rhs = parseMulDiv();
                lhs = (op == '+') ? (lhs + rhs) : (lhs - rhs);
            } else {
                break;
            }
        }
        return lhs;
    }

    double parseMulDiv() {
        double lhs = parseUnary();
        while (m_ok) {
            skipWs();
            if (m_pos < m_src.size() && (m_src[m_pos] == '*' || m_src[m_pos] == '/')) {
                const char op = m_src[m_pos++];
                const double rhs = parseUnary();
                if (op == '/') {
                    if (std::abs(rhs) < 1e-15) {
                        fail("Division by zero");
                        return 0.0;
                    }
                    lhs /= rhs;
                } else {
                    lhs *= rhs;
                }
            } else if (peekImplicitMul()) {
                lhs *= parseUnary();
            } else {
                break;
            }
        }
        return lhs;
    }

    double parseUnary() {
        skipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == '+') {
            ++m_pos;
            return parseUnary();
        }
        if (m_pos < m_src.size() && m_src[m_pos] == '-') {
            ++m_pos;
            return -parseUnary();
        }
        return parsePower();
    }

    double parsePower() {
        double base = parsePostfix();
        skipWs();
        if (m_ok && m_pos < m_src.size() && m_src[m_pos] == '^') {
            ++m_pos;
            const double exp = parseUnary();
            base = std::pow(base, exp);
            if (!std::isfinite(base)) {
                fail("Math domain error");
                return 0.0;
            }
        }
        return base;
    }

    double parsePostfix() {
        double val = parsePrimary();
        while (m_ok) {
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == '%') {
                ++m_pos;
                val *= 0.01;
            } else {
                break;
            }
        }
        return val;
    }

    double parsePrimary() {
        skipWs();
        if (m_pos >= m_src.size()) {
            fail("Incomplete expression");
            return 0.0;
        }

        const char ch = m_src[m_pos];
        if (ch == '(') {
            ++m_pos;
            const double v = parseAddSub();
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == ')') {
                ++m_pos;
            }
            return v;
        }

        if (std::isdigit(static_cast<unsigned char>(ch)) || ch == '.') {
            const size_t start = m_pos;
            bool seenDot = false;
            while (m_pos < m_src.size() &&
                   (std::isdigit(static_cast<unsigned char>(m_src[m_pos])) ||
                    (m_src[m_pos] == '.' && !seenDot))) {
                if (m_src[m_pos] == '.') seenDot = true;
                ++m_pos;
            }
            if (m_pos < m_src.size() && (m_src[m_pos] == 'e' || m_src[m_pos] == 'E')) {
                const size_t save = m_pos;
                ++m_pos;
                if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-')) ++m_pos;
                if (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
                    while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
                        ++m_pos;
                    }
                } else {
                    m_pos = save;
                }
            }
            try {
                return std::stod(m_src.substr(start, m_pos - start));
            } catch (...) {
                fail("Invalid number");
                return 0.0;
            }
        }

        if (std::isalpha(static_cast<unsigned char>(ch))) {
            const size_t start = m_pos;
            while (m_pos < m_src.size() && std::isalpha(static_cast<unsigned char>(m_src[m_pos]))) {
                ++m_pos;
            }
            std::string ident = m_src.substr(start, m_pos - start);
            for (char& c : ident) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

            if (ident == "pi") return kPi;
            if (ident == "e") return kE;
            if (ident == "ans") return m_ans;

            // Function call: allow both f(x) and f x (e.g. sqrt 9 or sin 30)
            skipWs();
            double arg = 0.0;
            if (m_pos < m_src.size() && m_src[m_pos] == '(') {
                ++m_pos;
                arg = parseAddSub();
                skipWs();
                if (m_pos < m_src.size() && m_src[m_pos] == ')') {
                    ++m_pos;
                }
            } else {
                arg = parseUnary();
            }
            if (!m_ok) return 0.0;

            const double rad = m_deg ? (arg * kPi / 180.0) : arg;
            const double invScale = m_deg ? (180.0 / kPi) : 1.0;

            if (ident == "sin") return std::sin(rad);
            if (ident == "cos") return std::cos(rad);
            if (ident == "tan") return std::tan(rad);
            if (ident == "asin") return std::asin(arg) * invScale;
            if (ident == "acos") return std::acos(arg) * invScale;
            if (ident == "atan") return std::atan(arg) * invScale;
            if (ident == "sqrt") {
                if (arg < 0.0) { fail("√ of negative"); return 0.0; }
                return std::sqrt(arg);
            }
            if (ident == "ln") {
                if (arg <= 0.0) { fail("ln domain error"); return 0.0; }
                return std::log(arg);
            }
            if (ident == "log") {
                if (arg <= 0.0) { fail("log domain error"); return 0.0; }
                return std::log10(arg);
            }
            if (ident == "exp") return std::exp(arg);
            if (ident == "abs") return std::abs(arg);
            if (ident == "floor") return std::floor(arg);
            if (ident == "ceil") return std::ceil(arg);

            fail(QString("Unknown function '%1'").arg(QString::fromStdString(ident)));
            return 0.0;
        }

        fail("Unexpected symbol");
        return 0.0;
    }

    void fail(const QString& msg) {
        if (m_ok) {
            m_ok = false;
            m_err = msg;
        }
    }

    std::string m_src;
    size_t m_pos = 0;
    bool m_deg = true;
    double m_ans = 0.0;
    bool m_ok = true;
    QString m_err;
};

QString formatCalcNumber(double v) {
    if (std::abs(v) < 1e-12) v = 0.0;
    QString s = QString::number(v, 'g', 10);
    return s;
}

QImage renderTextCardImage(const QString& title, const QString& body, const QColor& accent) {
    constexpr int cardW = 620;
    constexpr int padX = 28;
    constexpr int padY = 22;

    QFont titleFont("Segoe UI", 14, QFont::Bold);
    QFont bodyFont("Segoe UI", 16, QFont::DemiBold);
    const QFontMetrics titleFm(titleFont);
    const QFontMetrics bodyFm(bodyFont);

    const QRect bodyRect = bodyFm.boundingRect(
        QRect(0, 0, cardW - 2 * padX, 2000), Qt::TextWordWrap | Qt::AlignLeft, body);
    const int headerH = title.isEmpty() ? 0 : (titleFm.height() + 10);
    const int cardH = std::clamp(padY * 2 + headerH + bodyRect.height() + 10, 96, 1400);

    QImage img(cardW, cardH, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRectF r(4, 4, cardW - 8, cardH - 8);
    p.setPen(QPen(QColor("#CBD5E1"), 2.0));
    p.setBrush(QColor("#FFFFFF"));
    p.drawRoundedRect(r, 18.0, 18.0);

    // Crisp left accent bar
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawRoundedRect(QRectF(14, 16, 6, cardH - 32), 3.0, 3.0);

    int y = padY;
    if (!title.isEmpty()) {
        p.setFont(titleFont);
        p.setPen(accent);
        p.drawText(QRect(padX + 8, y, cardW - 2 * padX - 8, titleFm.height() + 4),
                   Qt::AlignLeft | Qt::AlignVCenter, title);
        y += headerH;
    }

    p.setFont(bodyFont);
    p.setPen(QColor("#0F172A"));
    p.drawText(QRect(padX + 8, y, cardW - 2 * padX - 8, cardH - y - padY),
               Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, body);

    return img;
}

} // namespace

LeftToolSidebar::LeftToolSidebar(Canvas* canvas, AppSettings* settings, QWidget* parent)
    : QFrame(parent), m_canvas(canvas), m_settings(settings) {
    setObjectName("leftToolSidebar");
    setFixedWidth(308);
    setStyleSheet(
        "QFrame#leftToolSidebar {"
        "  background: #FFFFFF;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 14px;"
        "}");

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->setSpacing(0);

    // Header: Title + Close ('×')
    auto* header = new QWidget(this);
    header->setStyleSheet(
        "QWidget { background: #F8FAFC; border-bottom: 1px solid #E2E8F0;"
        "  border-top-left-radius: 13px; border-top-right-radius: 13px; }");
    auto* hLay = new QVBoxLayout(header);
    hLay->setContentsMargins(12, 9, 10, 9);
    hLay->setSpacing(8);

    auto* topRow = new QHBoxLayout();
    topRow->setContentsMargins(2, 0, 0, 0);
    m_headerTitle = new QLabel("Calculator", header);
    m_headerTitle->setStyleSheet("border: none; color: #0F172A; font-size: 13.5px; font-weight: 800; background: transparent;");
    auto* closeBtn = new QPushButton("×", header);
    closeBtn->setFixedSize(26, 26);
    closeBtn->setCursor(Qt::PointingHandCursor);
    closeBtn->setFocusPolicy(Qt::NoFocus);
    closeBtn->setToolTip("Collapse Tools Sidebar");
    closeBtn->setStyleSheet(
        "QPushButton { border: none; border-radius: 13px; background: transparent;"
        "  color: #475569; font-size: 18px; font-weight: 500; padding: 0px; }"
        "QPushButton:hover { background: #E2E8F0; color: #0F172A; }");
    connect(closeBtn, &QPushButton::clicked, this, &LeftToolSidebar::closeRequested);
    topRow->addWidget(m_headerTitle, 1);
    topRow->addWidget(closeBtn);
    hLay->addLayout(topRow);

    // Segmented Tool Switcher (extensible: add new tool tabs here!)
    auto* tabRow = new QHBoxLayout();
    tabRow->setContentsMargins(0, 0, 0, 0);
    tabRow->setSpacing(5);

    const QString tabStyle =
        "QPushButton {"
        "  background: #FFFFFF; color: #475569; border: 1px solid #E2E8F0;"
        "  border-radius: 8px; padding: 5px 6px; font-size: 11.5px; font-weight: 700;"
        "}"
        "QPushButton:hover { background: #F1F5F9; color: #0F172A; }"
        "QPushButton:checked { background: #2563EB; color: #FFFFFF; border-color: #2563EB; }";

    const QString tabNames[3] = {"Calculator", "AI Helper", "Timer"};
    for (int i = 0; i < 3; ++i) {
        auto* btn = new QPushButton(tabNames[i], header);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setStyleSheet(tabStyle);
        connect(btn, &QPushButton::clicked, this, [this, i]() {
            setActiveTool(static_cast<Tool>(i));
        });
        m_tabBtns[i] = btn;
        tabRow->addWidget(btn, 1);
    }
    hLay->addLayout(tabRow);
    outer->addWidget(header);

    // Stacked tool pages
    m_pages = new QStackedWidget(this);
    m_pages->setStyleSheet(
        "QStackedWidget { background: #FFFFFF; border-bottom-left-radius: 13px; border-bottom-right-radius: 13px; }");
    m_pages->addWidget(buildCalculatorPage());
    m_pages->addWidget(buildAiAssistantPage());
    m_pages->addWidget(buildStudyTimerPage());
    outer->addWidget(m_pages, 1);

    setActiveTool(Tool::Calculator);
}

void LeftToolSidebar::setActiveTool(Tool tool) {
    m_activeTool = tool;
    const int idx = static_cast<int>(tool);
    m_pages->setCurrentIndex(idx);
    for (int i = 0; i < 3; ++i) {
        if (m_tabBtns[i]) {
            m_tabBtns[i]->setChecked(i == idx);
        }
    }
    switch (tool) {
    case Tool::Calculator:  m_headerTitle->setText("Scientific Calculator"); break;
    case Tool::AiAssistant: m_headerTitle->setText("AI Study Assistant"); break;
    case Tool::StudyTimer:  m_headerTitle->setText("Study Timer"); break;
    }
    emit activeToolChanged(tool);
}

// =============================================================================
// Tool 0: Scientific Calculator
// =============================================================================

QWidget* LeftToolSidebar::buildCalculatorPage() {
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(12, 10, 12, 12);
    lay->setSpacing(8);

    // Dark-slate crisp readout screen
    auto* screen = new QFrame(page);
    screen->setStyleSheet(
        "QFrame { background: #0F172A; border-radius: 10px; border: 1px solid #1E293B; }");
    auto* sLay = new QVBoxLayout(screen);
    sLay->setContentsMargins(10, 8, 10, 8);
    sLay->setSpacing(4);

    auto* modeRow = new QHBoxLayout();
    modeRow->setContentsMargins(0, 0, 0, 0);
    m_calcDegRadBtn = new QPushButton("DEG", screen);
    m_calcDegRadBtn->setCursor(Qt::PointingHandCursor);
    m_calcDegRadBtn->setFocusPolicy(Qt::NoFocus);
    m_calcDegRadBtn->setFixedSize(44, 20);
    m_calcDegRadBtn->setStyleSheet(
        "QPushButton { background: #1E293B; color: #93C5FD; border: 1px solid #334155; "
        "border-radius: 6px; font-size: 10px; font-weight: 800; padding: 0px; }"
        "QPushButton:hover { background: #334155; color: #FFFFFF; }");
    connect(m_calcDegRadBtn, &QPushButton::clicked, this, [this]() {
        m_calcUseDegrees = !m_calcUseDegrees;
        m_calcDegRadBtn->setText(m_calcUseDegrees ? "DEG" : "RAD");
        evalCalculatorExpression(false);
    });
    modeRow->addWidget(m_calcDegRadBtn);
    modeRow->addStretch(1);

    auto* copyResBtn = new QPushButton("Copy", screen);
    copyResBtn->setCursor(Qt::PointingHandCursor);
    copyResBtn->setFocusPolicy(Qt::NoFocus);
    copyResBtn->setFixedHeight(20);
    copyResBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #94A3B8; border: none; "
        "font-size: 10.5px; font-weight: 700; padding: 0px 4px; }"
        "QPushButton:hover { color: #FFFFFF; }");
    connect(copyResBtn, &QPushButton::clicked, this, [this]() {
        if (!m_calcLastResultStr.isEmpty()) {
            QApplication::clipboard()->setText(m_calcLastResultStr);
            if (m_canvas) m_canvas->showToastMessage("Copied " + m_calcLastResultStr);
        }
    });
    modeRow->addWidget(copyResBtn);
    sLay->addLayout(modeRow);

    m_calcInput = new QLineEdit(screen);
    m_calcInput->setPlaceholderText("Type or tap expression…");
    m_calcInput->setAlignment(Qt::AlignRight);
    m_calcInput->setStyleSheet(
        "QLineEdit { background: transparent; color: #E2E8F0; border: none; "
        "font-size: 15px; font-weight: 600; padding: 2px 0px; }");
    connect(m_calcInput, &QLineEdit::textChanged, this, [this]() {
        evalCalculatorExpression(false);
    });
    connect(m_calcInput, &QLineEdit::returnPressed, this, [this]() {
        evalCalculatorExpression(true);
    });
    sLay->addWidget(m_calcInput);

    m_calcResultLabel = new QLabel("0", screen);
    m_calcResultLabel->setAlignment(Qt::AlignRight);
    m_calcResultLabel->setStyleSheet(
        "QLabel { background: transparent; color: #38BDF8; border: none; "
        "font-size: 21px; font-weight: 800; }");
    sLay->addWidget(m_calcResultLabel);
    lay->addWidget(screen);

    // Scientific + Numeric Keypad
    const QString sciStyle =
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #E2E8F0; "
        "border-radius: 7px; font-size: 11.5px; font-weight: 700; min-height: 29px; }"
        "QPushButton:hover { background: #E2E8F0; }";
    const QString numStyle =
        "QPushButton { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
        "border-radius: 8px; font-size: 14px; font-weight: 700; min-height: 34px; }"
        "QPushButton:hover { background: #F8FAFC; border-color: #94A3B8; }";
    const QString opStyle =
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #BFDBFE; "
        "border-radius: 8px; font-size: 14px; font-weight: 800; min-height: 34px; }"
        "QPushButton:hover { background: #DBEAFE; }";
    const QString eqStyle =
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; "
        "border-radius: 8px; font-size: 15px; font-weight: 800; min-height: 34px; }"
        "QPushButton:hover { background: #1D4ED8; }";
    const QString clrStyle =
        "QPushButton { background: #FEF2F2; color: #DC2626; border: 1px solid #FECACA; "
        "border-radius: 8px; font-size: 12.5px; font-weight: 800; min-height: 34px; }"
        "QPushButton:hover { background: #FEE2E2; }";

    auto* sciGrid = new QGridLayout();
    sciGrid->setSpacing(4);
    struct KeyDef { const char* label; const char* insert; };
    const KeyDef sciKeys[2][5] = {
        {{"sin", "sin("}, {"cos", "cos("}, {"tan", "tan("}, {"√", "sqrt("}, {"x²", "^2"}},
        {{"ln", "ln("},   {"log", "log("}, {"π", "pi"},     {"e", "e"},     {"^", "^"}}
    };
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 5; ++c) {
            auto* b = new QPushButton(QString::fromUtf8(sciKeys[r][c].label), page);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(sciStyle);
            const QString tok = QString::fromUtf8(sciKeys[r][c].insert);
            connect(b, &QPushButton::clicked, this, [this, tok]() { insertCalcToken(tok); });
            sciGrid->addWidget(b, r, c);
        }
    }
    lay->addLayout(sciGrid);

    auto* numGrid = new QGridLayout();
    numGrid->setSpacing(5);
    const char* rows[5][4] = {
        {"(", ")", "%", "C"},
        {"7", "8", "9", "÷"},
        {"4", "5", "6", "×"},
        {"1", "2", "3", "−"},
        {"0", ".", "ANS", "+"}
    };
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 4; ++c) {
            const QString lbl = QString::fromUtf8(rows[r][c]);
            auto* b = new QPushButton(lbl, page);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            if (lbl == "C") b->setStyleSheet(clrStyle);
            else if (c == 3 || r == 0) b->setStyleSheet(opStyle);
            else b->setStyleSheet(numStyle);

            connect(b, &QPushButton::clicked, this, [this, lbl]() {
                if (lbl == "C") {
                    m_calcInput->clear();
                    m_calcResultLabel->setText("0");
                    m_calcLastResultStr.clear();
                } else if (lbl == "ANS") {
                    insertCalcToken("ans");
                } else {
                    insertCalcToken(lbl);
                }
            });
            numGrid->addWidget(b, r, c);
        }
    }

    auto* bkspBtn = new QPushButton("⌫", page);
    bkspBtn->setCursor(Qt::PointingHandCursor);
    bkspBtn->setFocusPolicy(Qt::NoFocus);
    bkspBtn->setStyleSheet(clrStyle);
    connect(bkspBtn, &QPushButton::clicked, this, [this]() {
        m_calcInput->backspace();
    });

    auto* eqBtn = new QPushButton("=", page);
    eqBtn->setCursor(Qt::PointingHandCursor);
    eqBtn->setFocusPolicy(Qt::NoFocus);
    eqBtn->setStyleSheet(eqStyle);
    connect(eqBtn, &QPushButton::clicked, this, [this]() {
        evalCalculatorExpression(true);
    });

    numGrid->addWidget(bkspBtn, 5, 0);
    numGrid->addWidget(eqBtn, 5, 1, 1, 3);
    lay->addLayout(numGrid);

    // Paste calculated result right onto the canvas!
    auto* pasteBtn = new QPushButton("📌 Insert Calculation on Page", page);
    pasteBtn->setCursor(Qt::PointingHandCursor);
    pasteBtn->setFocusPolicy(Qt::NoFocus);
    pasteBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #93C5FD; "
        "border-radius: 8px; padding: 7px 10px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #DBEAFE; border-color: #2563EB; }");
    connect(pasteBtn, &QPushButton::clicked, this, &LeftToolSidebar::insertCalcResultOnPage);
    lay->addWidget(pasteBtn);

    // Compact Calculation History
    auto* histHdr = new QHBoxLayout();
    auto* histLbl = new QLabel("HISTORY", page);
    histLbl->setStyleSheet("color: #64748B; font-size: 10.5px; font-weight: 700; letter-spacing: 0.4px;");
    auto* clrHistBtn = new QPushButton("Clear", page);
    clrHistBtn->setCursor(Qt::PointingHandCursor);
    clrHistBtn->setFocusPolicy(Qt::NoFocus);
    clrHistBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #64748B; border: none; font-size: 10.5px; font-weight: 600; }"
        "QPushButton:hover { color: #DC2626; }");
    histHdr->addWidget(histLbl);
    histHdr->addStretch(1);
    histHdr->addWidget(clrHistBtn);
    lay->addLayout(histHdr);

    m_calcHistory = new QListWidget(page);
    m_calcHistory->setFocusPolicy(Qt::NoFocus);
    m_calcHistory->setStyleSheet(
        "QListWidget { background: #F8FAFC; border: 1px solid #E2E8F0; border-radius: 8px; "
        "font-size: 12px; color: #334155; padding: 3px; }"
        "QListWidget::item { padding: 4px 6px; border-radius: 5px; }"
        "QListWidget::item:hover { background: #EFF6FF; color: #1D4ED8; }");
    connect(clrHistBtn, &QPushButton::clicked, m_calcHistory, &QListWidget::clear);
    connect(m_calcHistory, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString val = item->data(Qt::UserRole).toString();
        if (!val.isEmpty()) {
            m_calcInput->setText(val);
            evalCalculatorExpression(false);
        }
    });
    lay->addWidget(m_calcHistory, 1);

    return page;
}

void LeftToolSidebar::insertCalcToken(const QString& token) {
    m_calcInput->insert(token);
}

void LeftToolSidebar::evalCalculatorExpression(bool recordHistory) {
    const QString expr = m_calcInput->text().trimmed();
    if (expr.isEmpty()) {
        m_calcResultLabel->setText("0");
        m_calcResultLabel->setStyleSheet(
            "QLabel { background: transparent; color: #38BDF8; border: none; font-size: 21px; font-weight: 800; }");
        return;
    }

    QString err;
    MathParser parser(expr, m_calcUseDegrees, m_calcLastAns);
    const auto res = parser.parse(&err);
    if (!res.has_value()) {
        if (recordHistory) {
            m_calcResultLabel->setText(err);
            m_calcResultLabel->setStyleSheet(
                "QLabel { background: transparent; color: #F87171; border: none; font-size: 15px; font-weight: 700; }");
        }
        return;
    }

    const QString formatted = formatCalcNumber(*res);
    m_calcResultLabel->setStyleSheet(
        "QLabel { background: transparent; color: #38BDF8; border: none; font-size: 21px; font-weight: 800; }");
    m_calcResultLabel->setText("= " + formatted);
    m_calcLastExpr = expr;
    m_calcLastResultStr = formatted;

    if (recordHistory) {
        m_calcLastAns = *res;
        auto* item = new QListWidgetItem(QString("%1  =  %2").arg(expr, formatted));
        item->setData(Qt::UserRole, formatted);
        m_calcHistory->insertItem(0, item);
        while (m_calcHistory->count() > 25) {
            delete m_calcHistory->takeItem(m_calcHistory->count() - 1);
        }
    }
}

void LeftToolSidebar::insertCalcResultOnPage() {
    evalCalculatorExpression(true);
    if (m_calcLastResultStr.isEmpty()) {
        if (m_canvas) m_canvas->showToastMessage("Calculate an expression first");
        return;
    }
    const QString body = m_calcLastExpr.isEmpty()
                             ? m_calcLastResultStr
                             : QString("%1 = %2").arg(m_calcLastExpr, m_calcLastResultStr);
    const QImage card = renderTextCardImage("CALCULATION", body, QColor("#2563EB"));
    emit insertImageRequested(card, "Calculation inserted on page");
}

// =============================================================================
// Tool 1: AI Study Assistant (Gemini-ready + Page Vision)
// =============================================================================

QWidget* LeftToolSidebar::buildAiAssistantPage() {
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(12, 10, 12, 12);
    lay->setSpacing(8);

    m_netMgr = new QNetworkAccessManager(this);

    // Status + API Config Toggle Row
    auto* topRow = new QHBoxLayout();
    m_aiStatusLabel = new QLabel(page);
    m_aiStatusLabel->setStyleSheet("font-size: 11px; font-weight: 700; color: #475569;");
    auto* cfgBtn = new QPushButton("API Settings ▾", page);
    cfgBtn->setCursor(Qt::PointingHandCursor);
    cfgBtn->setFocusPolicy(Qt::NoFocus);
    cfgBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 7px; padding: 3px 8px; font-size: 11px; font-weight: 700; }"
        "QPushButton:hover { background: #E2E8F0; }");
    topRow->addWidget(m_aiStatusLabel, 1);
    topRow->addWidget(cfgBtn);
    lay->addLayout(topRow);

    // Collapsible inline API settings card
    m_aiConfigCard = new QFrame(page);
    m_aiConfigCard->setStyleSheet(
        "QFrame { background: #F8FAFC; border: 1px solid #CBD5E1; border-radius: 9px; }");
    auto* cfgLay = new QVBoxLayout(m_aiConfigCard);
    cfgLay->setContentsMargins(10, 8, 10, 8);
    cfgLay->setSpacing(6);

    auto* keyLbl = new QLabel("Gemini API Key (saved locally):", m_aiConfigCard);
    keyLbl->setStyleSheet("font-size: 11px; font-weight: 700; color: #334155; border: none; background: transparent;");
    m_aiKeyEdit = new QLineEdit(m_aiConfigCard);
    m_aiKeyEdit->setEchoMode(QLineEdit::Password);
    m_aiKeyEdit->setPlaceholderText("AIza… (from aistudio.google.com)");
    m_aiKeyEdit->setText(m_settings ? m_settings->aiApiKey() : QString());
    m_aiKeyEdit->setStyleSheet(
        "QLineEdit { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
        "border-radius: 6px; padding: 5px 8px; font-size: 11.5px; }");

    auto* modLbl = new QLabel("Model (select or type, or tap ↻ to fetch live list):", m_aiConfigCard);
    modLbl->setStyleSheet("font-size: 10.5px; font-weight: 700; color: #334155; border: none; background: transparent;");

    auto* modRow = new QHBoxLayout();
    modRow->setContentsMargins(0, 0, 0, 0);
    modRow->setSpacing(5);

    m_aiModelCombo = new QComboBox(m_aiConfigCard);
    m_aiModelCombo->setEditable(true);
    m_aiModelCombo->addItems({
        "gemini-3.5-flash",
        "gemini-3.5-flash-lite",
        "gemini-3-flash-preview",
        "gemini-3.1-pro-preview"
    });
    const QString savedModel = m_settings ? m_settings->aiModel() : QString("gemini-3.5-flash");
    m_aiModelCombo->setCurrentText(savedModel);
    m_aiModelCombo->setStyleSheet(
        "QComboBox { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
        "border-radius: 6px; padding: 4px 8px; font-size: 11.5px; }");

    m_aiLoadModelsBtn = new QPushButton("↻", m_aiConfigCard);
    m_aiLoadModelsBtn->setFixedSize(28, 28);
    m_aiLoadModelsBtn->setCursor(Qt::PointingHandCursor);
    m_aiLoadModelsBtn->setFocusPolicy(Qt::NoFocus);
    m_aiLoadModelsBtn->setToolTip("Fetch live available Gemini models for your API key");
    m_aiLoadModelsBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #BFDBFE; "
        "border-radius: 6px; font-size: 13px; font-weight: 800; padding: 0px; }"
        "QPushButton:hover { background: #DBEAFE; }");
    connect(m_aiLoadModelsBtn, &QPushButton::clicked, this, &LeftToolSidebar::fetchAvailableModels);

    modRow->addWidget(m_aiModelCombo, 1);
    modRow->addWidget(m_aiLoadModelsBtn);

    auto* saveKeyBtn = new QPushButton("Save AI Settings", m_aiConfigCard);
    saveKeyBtn->setCursor(Qt::PointingHandCursor);
    saveKeyBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; border-radius: 7px; "
        "padding: 5px 10px; font-size: 11.5px; font-weight: 700; }"
        "QPushButton:hover { background: #1D4ED8; }");
    connect(saveKeyBtn, &QPushButton::clicked, this, [this]() {
        if (m_settings) {
            m_settings->setAiApiKey(m_aiKeyEdit->text());
            m_settings->setAiModel(m_aiModelCombo->currentText());
        }
        m_aiConfigCard->hide();
        refreshAiStatusBadge();
        if (m_canvas) m_canvas->showToastMessage("AI settings saved");
    });

    cfgLay->addWidget(keyLbl);
    cfgLay->addWidget(m_aiKeyEdit);
    cfgLay->addWidget(modLbl);
    cfgLay->addLayout(modRow);
    cfgLay->addWidget(saveKeyBtn);
    m_aiConfigCard->hide();
    lay->addWidget(m_aiConfigCard);

    connect(cfgBtn, &QPushButton::clicked, this, [this]() {
        m_aiConfigCard->setVisible(!m_aiConfigCard->isVisible());
    });

    // Attach current page checkbox (hidden while a Lasso Selection crop is attached)
    m_aiAttachPageCb = new QCheckBox("Read current handwritten page", page);
    m_aiAttachPageCb->setChecked(true);
    m_aiAttachPageCb->setStyleSheet("QCheckBox { font-size: 12px; color: #1E293B; font-weight: 600; }");
    lay->addWidget(m_aiAttachPageCb);

    // Attached Lasso Selection preview card (strokes, PDF crop, or image crop!)
    m_aiSelectionCard = new QFrame(page);
    m_aiSelectionCard->setStyleSheet(
        "QFrame { background: #F5F3FF; border: 1px solid #C4B5FD; border-radius: 9px; }");
    auto* selLay = new QHBoxLayout(m_aiSelectionCard);
    selLay->setContentsMargins(8, 6, 6, 6);
    selLay->setSpacing(8);

    m_aiSelectionThumb = new QLabel(m_aiSelectionCard);
    m_aiSelectionThumb->setFixedSize(64, 44);
    m_aiSelectionThumb->setAlignment(Qt::AlignCenter);
    m_aiSelectionThumb->setStyleSheet(
        "QLabel { background: #FFFFFF; border: 1px solid #DDD6FE; border-radius: 5px; }");

    auto* selTextCol = new QVBoxLayout();
    selTextCol->setContentsMargins(0, 0, 0, 0);
    selTextCol->setSpacing(1);
    m_aiSelectionText = new QLabel("Lasso Selection", m_aiSelectionCard);
    m_aiSelectionText->setStyleSheet(
        "font-size: 11.5px; font-weight: 700; color: #5B21B6; border: none; background: transparent;");
    auto* selSub = new QLabel("AI will read only this crop", m_aiSelectionCard);
    selSub->setStyleSheet(
        "font-size: 10px; color: #6D28D9; border: none; background: transparent;");
    selTextCol->addWidget(m_aiSelectionText);
    selTextCol->addWidget(selSub);

    auto* clearSelBtn = new QPushButton("×", m_aiSelectionCard);
    clearSelBtn->setFixedSize(22, 22);
    clearSelBtn->setCursor(Qt::PointingHandCursor);
    clearSelBtn->setFocusPolicy(Qt::NoFocus);
    clearSelBtn->setToolTip("Clear lasso crop and switch back to full page");
    clearSelBtn->setStyleSheet(
        "QPushButton { background: transparent; color: #6D28D9; border: none; "
        "border-radius: 11px; font-size: 15px; font-weight: 700; padding: 0px; }"
        "QPushButton:hover { background: #DDD6FE; color: #4C1D95; }");
    connect(clearSelBtn, &QPushButton::clicked, this, &LeftToolSidebar::clearCustomAttachment);

    selLay->addWidget(m_aiSelectionThumb);
    selLay->addLayout(selTextCol, 1);
    selLay->addWidget(clearSelBtn, 0, Qt::AlignTop);
    m_aiSelectionCard->hide();
    lay->addWidget(m_aiSelectionCard);

    // Quick Study Action Chips
    auto* chipsGrid = new QGridLayout();
    chipsGrid->setSpacing(5);
    const QString chipStyle =
        "QPushButton { background: #F5F3FF; color: #5B21B6; border: 1px solid #DDD6FE; "
        "border-radius: 8px; padding: 6px 6px; font-size: 11px; font-weight: 700; }"
        "QPushButton:hover { background: #EDE9FE; border-color: #A78BFA; }";

    struct QuickPrompt { const char* label; const char* pagePrompt; const char* selPrompt; };
    const QuickPrompt quicks[4] = {
        {"✨ Summarize",
         "Summarize the notes on this page clearly with key bullet points.",
         "Summarize what is shown in this selected region clearly with key bullet points."},
        {"🧮 Solve Math",
         "Solve the math problem shown on this page step by step clearly.",
         "Solve the math or physics problem shown in this selected region step by step clearly."},
        {"💡 Explain",
         "Explain the concepts written on this page in simple, intuitive terms.",
         "Explain what is shown in this selected region in simple, intuitive terms."},
        {"📝 Quiz Me",
         "Create 3 quick self-test study questions based on this page's notes.",
         "Create 3 quick self-test study questions based on this selected region."}
    };
    for (int i = 0; i < 4; ++i) {
        auto* b = new QPushButton(QString::fromUtf8(quicks[i].label), page);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(chipStyle);
        const QString pPage = QString::fromUtf8(quicks[i].pagePrompt);
        const QString pSel  = QString::fromUtf8(quicks[i].selPrompt);
        connect(b, &QPushButton::clicked, this, [this, pPage, pSel]() {
            sendAiPrompt(m_aiCustomImage.isNull() ? pPage : pSel);
        });
        chipsGrid->addWidget(b, i / 2, i % 2);
    }
    lay->addLayout(chipsGrid);

    // Scrollable AI Conversation View
    m_aiChatView = new QTextBrowser(page);
    m_aiChatView->setOpenExternalLinks(true);
    m_aiChatView->setStyleSheet(
        "QTextBrowser { background: #F8FAFC; border: 1px solid #E2E8F0; border-radius: 10px; "
        "padding: 8px; font-size: 12.5px; color: #0F172A; }");
    m_aiChatView->setHtml(
        "<div style='color:#475569; font-size:12px;'>"
        "<b>Scripta AI Helper</b><br/>"
        "Ask questions about your handwritten page, solve equations, or generate study summaries.<br/><br/>"
        "<span style='color:#64748B;'>Tip: Add your Gemini API key in <b>API Settings</b> above to enable live page vision &amp; answers.</span>"
        "</div>");
    lay->addWidget(m_aiChatView, 1);

    // Action bar under chat (Paste on Page / Clear)
    auto* replyActRow = new QHBoxLayout();
    replyActRow->setSpacing(6);
    m_aiPasteBtn = new QPushButton("📌 Paste Reply on Page", page);
    m_aiPasteBtn->setEnabled(false);
    m_aiPasteBtn->setCursor(Qt::PointingHandCursor);
    m_aiPasteBtn->setFocusPolicy(Qt::NoFocus);
    m_aiPasteBtn->setStyleSheet(
        "QPushButton { background: #EFF6FF; color: #1D4ED8; border: 1px solid #93C5FD; "
        "border-radius: 7px; padding: 5px 8px; font-size: 11px; font-weight: 700; }"
        "QPushButton:hover { background: #DBEAFE; }"
        "QPushButton:disabled { background: #F1F5F9; color: #94A3B8; border-color: #E2E8F0; }");
    connect(m_aiPasteBtn, &QPushButton::clicked, this, &LeftToolSidebar::insertLastAiReplyOnPage);

    auto* clrChatBtn = new QPushButton("Clear", page);
    clrChatBtn->setCursor(Qt::PointingHandCursor);
    clrChatBtn->setFocusPolicy(Qt::NoFocus);
    clrChatBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #475569; border: 1px solid #CBD5E1; "
        "border-radius: 7px; padding: 5px 9px; font-size: 11px; font-weight: 600; }"
        "QPushButton:hover { background: #E2E8F0; }");
    connect(clrChatBtn, &QPushButton::clicked, this, [this]() {
        m_aiChatView->clear();
        m_lastAiResponse.clear();
        m_aiPasteBtn->setEnabled(false);
    });
    replyActRow->addWidget(m_aiPasteBtn, 1);
    replyActRow->addWidget(clrChatBtn);
    lay->addLayout(replyActRow);

    // Prompt composer
    auto* compRow = new QHBoxLayout();
    compRow->setSpacing(6);
    m_aiPromptEdit = new QLineEdit(page);
    m_aiPromptEdit->setPlaceholderText("Ask AI about your notes…");
    m_aiPromptEdit->setStyleSheet(
        "QLineEdit { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; "
        "border-radius: 8px; padding: 7px 9px; font-size: 12px; }"
        "QLineEdit:focus { border-color: #7C3AED; }");
    connect(m_aiPromptEdit, &QLineEdit::returnPressed, this, [this]() { sendAiPrompt(); });

    m_aiSendBtn = new QPushButton("Ask", page);
    m_aiSendBtn->setCursor(Qt::PointingHandCursor);
    m_aiSendBtn->setFocusPolicy(Qt::NoFocus);
    m_aiSendBtn->setStyleSheet(
        "QPushButton { background: #7C3AED; color: #FFFFFF; border: none; border-radius: 8px; "
        "padding: 7px 14px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #6D28D9; }"
        "QPushButton:disabled { background: #C4B5FD; }");
    connect(m_aiSendBtn, &QPushButton::clicked, this, [this]() { sendAiPrompt(); });

    compRow->addWidget(m_aiPromptEdit, 1);
    compRow->addWidget(m_aiSendBtn);
    lay->addLayout(compRow);

    refreshAiStatusBadge();
    return page;
}

void LeftToolSidebar::refreshAiStatusBadge() {
    const bool hasKey = m_settings && !m_settings->aiApiKey().isEmpty();
    if (hasKey) {
        m_aiStatusLabel->setText("● Gemini Ready");
        m_aiStatusLabel->setStyleSheet("font-size: 11px; font-weight: 700; color: #16A34A;");
    } else {
        m_aiStatusLabel->setText("○ Add API Key to enable");
        m_aiStatusLabel->setStyleSheet("font-size: 11px; font-weight: 700; color: #64748B;");
    }
}

void LeftToolSidebar::setCustomAttachment(const QImage& image, const QString& label) {
    if (image.isNull()) {
        clearCustomAttachment();
        return;
    }
    m_aiCustomImage = image;
    m_aiCustomLabel = label.isEmpty() ? QString("Lasso Selection") : label;

    const QPixmap pm = QPixmap::fromImage(
        image.scaled(124, 84, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_aiSelectionThumb->setPixmap(pm.scaled(60, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_aiSelectionText->setText(m_aiCustomLabel);
    m_aiSelectionCard->show();
    m_aiAttachPageCb->hide();
    m_aiPromptEdit->setPlaceholderText("Ask AI about this selection…");
    m_aiPromptEdit->setFocus();
}

void LeftToolSidebar::clearCustomAttachment() {
    m_aiCustomImage = QImage();
    m_aiCustomLabel.clear();
    if (m_aiSelectionCard) m_aiSelectionCard->hide();
    if (m_aiAttachPageCb) m_aiAttachPageCb->show();
    if (m_aiPromptEdit) m_aiPromptEdit->setPlaceholderText("Ask AI about your notes…");
}

void LeftToolSidebar::appendAiMessage(const QString& role, const QString& text,
                                      bool isError, const QImage& attachedThumb) {
    QString renderedBody;
    if (isError || role == "You") {
        renderedBody = text.toHtmlEscaped();
        renderedBody.replace("\n", "<br/>");
    } else {
        renderedBody = LatexMathRenderer::markdownToRichHtml(text, 10.5, 240, QColor("#0F172A"));
    }

    QString thumbHtml;
    if (!attachedThumb.isNull()) {
        const QImage scaled = attachedThumb.scaled(220, 120, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        scaled.save(&buf, "PNG");
        thumbHtml = QString("<div style='margin-bottom:5px;'>"
                            "<img src='data:image/png;base64,%1' width='%2' height='%3' "
                            "style='border:1px solid #CBD5E1; border-radius:6px;'/></div>")
                        .arg(QString::fromLatin1(png.toBase64()))
                        .arg(scaled.width())
                        .arg(scaled.height());
    }

    const QString color = isError ? "#DC2626" : (role == "You" ? "#1D4ED8" : "#5B21B6");
    const QString bg = isError ? "#FEF2F2" : (role == "You" ? "#EFF6FF" : "#FFFFFF");
    const QString html = QString(
        "<div style='margin-bottom:8px; padding:7px 9px; background:%1; border-radius:8px;'>"
        "<div style='font-size:10.5px; font-weight:700; color:%2; margin-bottom:3px;'>%3</div>"
        "%4"
        "<div style='font-size:12px; color:#0F172A;'>%5</div>"
        "</div>").arg(bg, color, role.toHtmlEscaped(), thumbHtml, renderedBody);
    m_aiChatView->append(html);
}

void LeftToolSidebar::fetchAvailableModels() {
    const QString key = m_aiKeyEdit->text().trimmed().isEmpty()
                            ? (m_settings ? m_settings->aiApiKey() : QString())
                            : m_aiKeyEdit->text().trimmed();
    if (key.isEmpty()) {
        appendAiMessage("AI Helper", "Enter your Gemini API key first, then tap ↻ to load available models.", true);
        return;
    }
    m_aiLoadModelsBtn->setEnabled(false);
    m_aiLoadModelsBtn->setText("…");

    QNetworkRequest req(QUrl(QString("https://generativelanguage.googleapis.com/v1beta/models?key=%1").arg(key)));
    req.setTransferTimeout(15000);
    QNetworkReply* reply = m_netMgr->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_aiLoadModelsBtn->setEnabled(true);
        m_aiLoadModelsBtn->setText("↻");
        const QByteArray data = reply->readAll();
        const auto err = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (err != QNetworkReply::NoError) {
            appendAiMessage("AI Helper", "Could not load model list: " + errStr, true);
            return;
        }
        const QJsonArray models = QJsonDocument::fromJson(data).object()["models"].toArray();
        QStringList ids;
        for (const QJsonValue& v : models) {
            const QJsonObject obj = v.toObject();
            const QJsonArray methods = obj["supportedGenerationMethods"].toArray();
            bool supportsGen = false;
            for (const QJsonValue& mv : methods) {
                if (mv.toString() == "generateContent") {
                    supportsGen = true;
                    break;
                }
            }
            if (!supportsGen) continue;
            QString id = obj["name"].toString();
            if (id.startsWith("models/")) id = id.mid(7);
            if (id.startsWith("gemini-", Qt::CaseInsensitive) && !id.contains("embedding") && !id.contains("tts")) {
                ids.append(id);
            }
        }
        if (ids.isEmpty()) {
            appendAiMessage("AI Helper", "No compatible Gemini models were returned for this key.", true);
            return;
        }
        std::sort(ids.begin(), ids.end(), std::greater<QString>());
        const QString cur = m_aiModelCombo->currentText().trimmed();
        m_aiModelCombo->clear();
        m_aiModelCombo->addItems(ids);
        if (ids.contains(cur)) {
            m_aiModelCombo->setCurrentText(cur);
        }
        if (m_canvas) m_canvas->showToastMessage(QString("Loaded %1 live Gemini models").arg(ids.size()));
    });
}

void LeftToolSidebar::sendAiPrompt(const QString& promptOverride) {
    const QString prompt = promptOverride.isEmpty() ? m_aiPromptEdit->text().trimmed() : promptOverride.trimmed();
    if (prompt.isEmpty()) {
        return;
    }
    if (promptOverride.isEmpty()) {
        m_aiPromptEdit->clear();
    }

    const QString apiKey = m_settings ? m_settings->aiApiKey() : QString();
    if (apiKey.isEmpty()) {
        m_aiConfigCard->show();
        appendAiMessage("AI Helper",
                        "No API key configured yet. Paste your Gemini API key in 'API Settings' above and click Save to ask questions about your handwritten page!",
                        true);
        return;
    }

    if (m_activeReply) {
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply = nullptr;
    }

    QImage imageToSend;
    const bool usingCustomCrop = !m_aiCustomImage.isNull();
    if (usingCustomCrop) {
        imageToSend = m_aiCustomImage;
    } else if (m_aiAttachPageCb->isChecked() && m_canvas) {
        imageToSend = m_canvas->captureCurrentViewSnapshot(1280);
    }

    appendAiMessage("You", prompt, false, usingCustomCrop ? imageToSend : QImage());
    m_aiSendBtn->setEnabled(false);
    m_aiSendBtn->setText("…");

    QJsonArray parts;
    QJsonObject textPart;
    textPart["text"] = prompt;
    parts.append(textPart);

    if (!imageToSend.isNull()) {
        QByteArray jpegBytes;
        QBuffer buf(&jpegBytes);
        buf.open(QIODevice::WriteOnly);
        imageToSend.save(&buf, "JPEG", 88);
        QJsonObject inlineData;
        inlineData["mime_type"] = "image/jpeg";
        inlineData["data"] = QString::fromLatin1(jpegBytes.toBase64());
        QJsonObject imgPart;
        imgPart["inline_data"] = inlineData;
        parts.append(imgPart);
    }

    QJsonObject contentObj;
    contentObj["parts"] = parts;
    QJsonArray contents;
    contents.append(contentObj);
    QJsonObject payload;
    payload["contents"] = contents;

    const QString model = m_settings ? m_settings->aiModel() : QString("gemini-3.5-flash");
    const QUrl url(QString("https://generativelanguage.googleapis.com/v1beta/models/%1:generateContent?key=%2")
                       .arg(model, apiKey));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(35000);

    m_activeReply = m_netMgr->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(m_activeReply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply* reply = m_activeReply;
        m_activeReply = nullptr;
        m_aiSendBtn->setEnabled(true);
        m_aiSendBtn->setText("Ask");
        if (!reply) return;

        const QByteArray body = reply->readAll();
        const auto err = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (err != QNetworkReply::NoError) {
            QString detail = errStr;
            const QJsonDocument jErr = QJsonDocument::fromJson(body);
            const QString apiMsg = jErr.object()["error"].toObject()["message"].toString();
            if (!apiMsg.isEmpty()) detail = apiMsg;
            appendAiMessage("AI Helper", "Request failed: " + detail, true);
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(body);
        const QJsonArray cands = doc.object()["candidates"].toArray();
        QString answer;
        if (!cands.isEmpty()) {
            const QJsonArray rParts = cands[0].toObject()["content"].toObject()["parts"].toArray();
            for (const QJsonValue& pv : rParts) {
                const QString t = pv.toObject()["text"].toString();
                if (!t.isEmpty()) {
                    if (!answer.isEmpty()) answer += "\n";
                    answer += t;
                }
            }
        }
        if (answer.trimmed().isEmpty()) {
            appendAiMessage("AI Helper", "Received an empty response from the model.", true);
            return;
        }

        m_lastAiResponse = answer.trimmed();
        m_aiPasteBtn->setEnabled(true);
        appendAiMessage("AI Helper", m_lastAiResponse);
    });
}

void LeftToolSidebar::insertLastAiReplyOnPage() {
    if (m_lastAiResponse.isEmpty()) return;
    QString clipped = m_lastAiResponse;
    if (clipped.size() > 1400) {
        clipped = clipped.left(1397) + "…";
    }
    const QImage card = LatexMathRenderer::renderRichNoteCard("AI NOTE", clipped, QColor("#7C3AED"), 680);
    emit insertImageRequested(card, "AI note inserted on page");
}

// =============================================================================
// Tool 2: Study Timer (Pomodoro & Stopwatch)
// =============================================================================

QWidget* LeftToolSidebar::buildStudyTimerPage() {
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(14, 14, 14, 14);
    lay->setSpacing(12);

    // Preset Mode Buttons
    auto* modeGrid = new QGridLayout();
    modeGrid->setSpacing(6);
    const QString modeBtnStyle =
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 8px; padding: 7px 6px; font-size: 11.5px; font-weight: 700; }"
        "QPushButton:hover { background: #E2E8F0; }"
        "QPushButton:checked { background: #EFF6FF; color: #1D4ED8; border-color: #2563EB; }";
    const QString labels[4] = {"Pomodoro 25m", "Deep Focus 50m", "Short Break 5m", "Stopwatch"};
    for (int i = 0; i < 4; ++i) {
        auto* b = new QPushButton(labels[i], page);
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(modeBtnStyle);
        connect(b, &QPushButton::clicked, this, [this, i]() { setTimerMode(i); });
        m_timerModeBtns[i] = b;
        modeGrid->addWidget(b, i / 2, i % 2);
    }
    lay->addLayout(modeGrid);

    // Big crisp timer card
    auto* card = new QFrame(page);
    card->setStyleSheet(
        "QFrame { background: #0F172A; border-radius: 14px; border: 1px solid #1E293B; }");
    auto* cLay = new QVBoxLayout(card);
    cLay->setContentsMargins(16, 22, 16, 18);
    cLay->setSpacing(8);

    m_timerDisplay = new QLabel("25:00", card);
    m_timerDisplay->setAlignment(Qt::AlignCenter);
    m_timerDisplay->setStyleSheet(
        "QLabel { background: transparent; border: none; color: #FFFFFF; "
        "font-size: 40px; font-weight: 800; letter-spacing: 1px; }");
    cLay->addWidget(m_timerDisplay);

    m_timerSubLabel = new QLabel("Pomodoro Session", card);
    m_timerSubLabel->setAlignment(Qt::AlignCenter);
    m_timerSubLabel->setStyleSheet(
        "QLabel { background: transparent; border: none; color: #94A3B8; font-size: 12px; font-weight: 600; }");
    cLay->addWidget(m_timerSubLabel);

    m_timerProgress = new QProgressBar(card);
    m_timerProgress->setTextVisible(false);
    m_timerProgress->setFixedHeight(7);
    m_timerProgress->setStyleSheet(
        "QProgressBar { background: #1E293B; border: none; border-radius: 3px; }"
        "QProgressBar::chunk { background: #38BDF8; border-radius: 3px; }");
    cLay->addWidget(m_timerProgress);
    lay->addWidget(card);

    // Start/Pause + Reset Controls
    auto* ctrlRow = new QHBoxLayout();
    ctrlRow->setSpacing(8);
    m_timerStartBtn = new QPushButton("▶ Start", page);
    m_timerStartBtn->setCursor(Qt::PointingHandCursor);
    m_timerStartBtn->setFocusPolicy(Qt::NoFocus);
    m_timerStartBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; border-radius: 10px; "
        "padding: 10px 14px; font-size: 13px; font-weight: 700; }"
        "QPushButton:hover { background: #1D4ED8; }");
    connect(m_timerStartBtn, &QPushButton::clicked, this, [this]() {
        if (m_timerRunning) {
            m_timerRunning = false;
            m_studyTimer.stop();
            m_timerStartBtn->setText("▶ Resume");
        } else {
            if (m_timerMode != 3 && m_timerCurrentSecs <= 0) {
                m_timerCurrentSecs = m_timerTotalSecs;
            }
            m_timerRunning = true;
            m_studyTimer.start();
            m_timerStartBtn->setText("⏸ Pause");
        }
    });

    auto* resetBtn = new QPushButton("Reset", page);
    resetBtn->setCursor(Qt::PointingHandCursor);
    resetBtn->setFocusPolicy(Qt::NoFocus);
    resetBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 10px; padding: 10px 14px; font-size: 13px; font-weight: 700; }"
        "QPushButton:hover { background: #E2E8F0; }");
    connect(resetBtn, &QPushButton::clicked, this, [this]() {
        setTimerMode(m_timerMode);
    });

    ctrlRow->addWidget(m_timerStartBtn, 2);
    ctrlRow->addWidget(resetBtn, 1);
    lay->addLayout(ctrlRow);
    lay->addStretch(1);

    m_studyTimer.setInterval(1000);
    connect(&m_studyTimer, &QTimer::timeout, this, &LeftToolSidebar::tickStudyTimer);
    setTimerMode(0);
    return page;
}

void LeftToolSidebar::setTimerMode(int modeIdx) {
    m_timerMode = std::clamp(modeIdx, 0, 3);
    m_timerRunning = false;
    m_studyTimer.stop();
    m_timerStartBtn->setText("▶ Start");
    for (int i = 0; i < 4; ++i) {
        if (m_timerModeBtns[i]) m_timerModeBtns[i]->setChecked(i == m_timerMode);
    }
    switch (m_timerMode) {
    case 0:
        m_timerTotalSecs = 25 * 60;
        m_timerCurrentSecs = m_timerTotalSecs;
        m_timerSubLabel->setText("Pomodoro Session");
        break;
    case 1:
        m_timerTotalSecs = 50 * 60;
        m_timerCurrentSecs = m_timerTotalSecs;
        m_timerSubLabel->setText("Deep Focus Session");
        break;
    case 2:
        m_timerTotalSecs = 5 * 60;
        m_timerCurrentSecs = m_timerTotalSecs;
        m_timerSubLabel->setText("Short Break");
        break;
    case 3:
    default:
        m_timerTotalSecs = 0;
        m_timerCurrentSecs = 0;
        m_timerSubLabel->setText("Stopwatch");
        break;
    }
    updateTimerDisplay();
}

void LeftToolSidebar::tickStudyTimer() {
    if (m_timerMode == 3) {
        ++m_timerCurrentSecs;
    } else if (m_timerCurrentSecs > 0) {
        --m_timerCurrentSecs;
        if (m_timerCurrentSecs == 0) {
            m_timerRunning = false;
            m_studyTimer.stop();
            m_timerStartBtn->setText("▶ Restart");
            if (m_canvas) m_canvas->showToastMessage("Study timer finished!");
        }
    }
    updateTimerDisplay();
}

void LeftToolSidebar::updateTimerDisplay() {
    const int mins = m_timerCurrentSecs / 60;
    const int secs = m_timerCurrentSecs % 60;
    m_timerDisplay->setText(QString("%1:%2").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0')));
    if (m_timerMode == 3 || m_timerTotalSecs <= 0) {
        m_timerProgress->setRange(0, 1);
        m_timerProgress->setValue(m_timerRunning ? 1 : 0);
    } else {
        m_timerProgress->setRange(0, m_timerTotalSecs);
        m_timerProgress->setValue(m_timerTotalSecs - m_timerCurrentSecs);
    }
}
