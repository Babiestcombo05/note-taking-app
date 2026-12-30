#include "ui/SettingsDrawer.h"
#include "canvas/Canvas.h"
#include "core/AppSettings.h"
#include "ui/Icons.h"
#include "ui/ToolDialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QScroller>
#include <QScrollerProperties>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

SettingsDrawer::SettingsDrawer(Canvas* canvas, AppSettings* settings, QWidget* parent)
    : QFrame(parent), m_canvas(canvas), m_settings(settings) {
    setObjectName("settingsDrawer");
    setFixedWidth(268);
    setStyleSheet(
        "QFrame#settingsDrawer {"
        "  background: #FFFFFF;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 14px;"
        "}");

    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(1, 1, 1, 1);
    outerLayout->setSpacing(0);

    // Clean sleek drawer header with title + Close ('×') button.
    auto* header = new QWidget(this);
    header->setStyleSheet(
        "QWidget { background: #F8FAFC; border-bottom: 1px solid #E2E8F0;"
        "  border-top-left-radius: 13px; border-top-right-radius: 13px; }");
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(14, 10, 10, 10);
    auto* titleLbl = new QLabel("Note Settings", header);
    titleLbl->setStyleSheet("border: none; color: #0F172A; font-size: 13px; font-weight: 700;");
    auto* closeBtn = new QPushButton("×", header);
    closeBtn->setFixedSize(28, 28);
    closeBtn->setCursor(Qt::PointingHandCursor);
    closeBtn->setFocusPolicy(Qt::NoFocus);
    closeBtn->setStyleSheet(
        "QPushButton { border: none; border-radius: 14px; background: transparent;"
        "  color: #475569; font-size: 18px; font-weight: 500; padding: 0px; }"
        "QPushButton:hover { background: #E2E8F0; color: #0F172A; }");
    connect(closeBtn, &QPushButton::clicked, this, &SettingsDrawer::closeRequested);
    headerLayout->addWidget(titleLbl, 1);
    headerLayout->addWidget(closeBtn);
    outerLayout->addWidget(header);

    // Smoothly scrollable body (zero overshoot bounce jitter!).
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->verticalScrollBar()->setSingleStep(16);
    scroll->setStyleSheet(
        "QScrollArea { background: #FFFFFF; border-bottom-left-radius: 13px; border-bottom-right-radius: 13px; }"
        "QScrollBar:vertical { background: transparent; width: 6px; margin: 6px 3px; }"
        "QScrollBar::handle:vertical { background: #CBD5E1; border-radius: 3px; min-height: 28px; }"
        "QScrollBar::handle:vertical:hover { background: #94A3B8; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }");

    QScroller* scroller = QScroller::scroller(scroll->viewport());
    QScrollerProperties props = scroller->scrollerProperties();
    props.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    props.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    props.setScrollMetric(QScrollerProperties::DragStartDistance, 0.002);
    props.setScrollMetric(QScrollerProperties::DecelerationFactor, 0.14);
    props.setScrollMetric(QScrollerProperties::MaximumVelocity, 0.65);
    props.setScrollMetric(QScrollerProperties::DragVelocitySmoothingFactor, 0.6);
    scroller->setScrollerProperties(props);
    scroller->grabGesture(scroll->viewport(), QScroller::LeftMouseButtonGesture);

    auto* content = new QWidget(scroll);
    content->setStyleSheet(
        "QWidget { background: #FFFFFF; color: #0F172A; }"
        "QLabel#secHeader {"
        "  color: #64748B;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "  letter-spacing: 0.5px;"
        "  padding-top: 8px;"
        "}"
        "QLabel { font-size: 13px; color: #334155; }"
        "QPushButton {"
        "  background: #F8FAFC;"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 7px;"
        "  padding: 7px 10px;"
        "  font-size: 13px;"
        "}"
        "QPushButton:hover { background: #E2E8F0; }"
        "QPushButton#lockBtn:checked {"
        "  background: #2563EB;"
        "  color: #FFFFFF;"
        "  border-color: #2563EB;"
        "}"
        "QCheckBox {"
        "  font-size: 13px;"
        "  color: #0F172A;"
        "  spacing: 8px;"
        "  padding: 2px 0px;"
        "}");

    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 10, 14, 16);
    layout->setSpacing(8);

    auto addHeader = [&](const QString& text) {
        auto* lbl = new QLabel(text, content);
        lbl->setObjectName("secHeader");
        layout->addWidget(lbl);
    };

    // --- PAGE ---
    addHeader("PAGE");
    layout->addWidget(new QLabel("Paper Mode:", content));
    auto* paperModeBox = new QComboBox(content);
    paperModeBox->addItem("A4 (210×297 mm)");
    paperModeBox->addItem("Custom…");
    paperModeBox->addItem("Infinite (↓ ← →)");
    paperModeBox->addItem("Infinite Canvas");
    m_lastPaperIndex = static_cast<int>(m_canvas->paperMode());
    paperModeBox->setCurrentIndex(m_lastPaperIndex);
    layout->addWidget(paperModeBox);

    connect(paperModeBox, &QComboBox::activated, this, [this, paperModeBox](int idx) {
        if (idx == 0) {
            m_canvas->setPaperMode(PaperMode::A4);
            m_lastPaperIndex = 0;
        } else if (idx == 1) {
            qreal newW = m_canvas->pageWidthMm();
            qreal newH = m_canvas->pageHeightMm();
            if (ToolDialogs::askCustomPageSize(window(), newW, newH, newW, newH)) {
                m_canvas->setCustomPageSizeMm(newW, newH);
                m_lastPaperIndex = 1;
            } else {
                paperModeBox->setCurrentIndex(m_lastPaperIndex);
            }
        } else if (idx == 2) {
            m_canvas->setPaperMode(PaperMode::HalfInfinite);
            m_lastPaperIndex = 2;
        } else if (idx == 3) {
            m_canvas->setPaperMode(PaperMode::Infinite);
            m_lastPaperIndex = 3;
        }
    });

    layout->addWidget(new QLabel("Pattern:", content));
    auto* patternBox = new QComboBox(content);
    patternBox->addItem("Lined");
    patternBox->addItem("Grid");
    patternBox->addItem("Dotted");
    patternBox->addItem("Blank");
    patternBox->setCurrentIndex(static_cast<int>(m_canvas->paperPattern()));
    layout->addWidget(patternBox);

    connect(patternBox, &QComboBox::activated, this, [this](int idx) {
        switch (idx) {
        case 0: m_canvas->setPaperPattern(PaperPattern::Lined); break;
        case 1: m_canvas->setPaperPattern(PaperPattern::Grid); break;
        case 2: m_canvas->setPaperPattern(PaperPattern::Dotted); break;
        case 3: m_canvas->setPaperPattern(PaperPattern::Blank); break;
        default: break;
        }
    });

    // --- ZOOM ---
    addHeader("ZOOM");
    auto* lockZoomBtn = new QPushButton(content);
    lockZoomBtn->setObjectName("lockBtn");
    lockZoomBtn->setCheckable(true);
    lockZoomBtn->setChecked(m_settings->zoomLocked());
    auto updateLockLabel = [lockZoomBtn, canvas]() {
        const int pct = qRound(canvas->zoom() * 100.0);
        lockZoomBtn->setText(canvas->isZoomLocked()
                                 ? QString("Locked at %1%").arg(pct)
                                 : QString("Lock Zoom (%1%)").arg(pct));
    };
    updateLockLabel();
    layout->addWidget(lockZoomBtn);

    connect(lockZoomBtn, &QPushButton::toggled, this, [this, updateLockLabel](bool checked) {
        m_canvas->setZoomLocked(checked);
        m_settings->setZoomLocked(checked);
        updateLockLabel();
    });
    connect(m_canvas, &Canvas::zoomChanged, this, [updateLockLabel](qreal) {
        updateLockLabel();
    });

    auto* saveZoomBtn = new QPushButton("Save Current Zoom", content);
    layout->addWidget(saveZoomBtn);
    connect(saveZoomBtn, &QPushButton::clicked, this, [this, saveZoomBtn]() {
        const qreal z = m_canvas->zoom();
        m_settings->setSavedZoom(z);
        saveZoomBtn->setText(QString("Saved %1%").arg(qRound(z * 100.0)));
        QTimer::singleShot(1200, saveZoomBtn, [saveZoomBtn]() {
            saveZoomBtn->setText("Save Current Zoom");
        });
    });

    // --- TOOLBAR ---
    addHeader("TOOLBAR");
    layout->addWidget(new QLabel("Position:", content));
    auto* posBox = new QComboBox(content);
    posBox->addItem("Top",    static_cast<int>(BarEdge::Top));
    posBox->addItem("Bottom", static_cast<int>(BarEdge::Bottom));
    posBox->addItem("Left",   static_cast<int>(BarEdge::Left));
    posBox->addItem("Right",  static_cast<int>(BarEdge::Right));
    posBox->setCurrentIndex(static_cast<int>(m_settings->barEdge()));
    layout->addWidget(posBox);

    connect(posBox, &QComboBox::activated, this, [this](int idx) {
        const auto edge = static_cast<BarEdge>(std::clamp(idx, 0, 3));
        m_settings->setBarEdge(edge);
        emit barEdgeChanged(edge);
    });

    // --- STYLUS BUTTONS (brand-agnostic) ---
    addHeader("STYLUS BUTTONS");
    const bool toggleMode = m_settings->stylusToggleMode();
    m_canvas->setPenButtonToggleMode(toggleMode);
    auto* toggleCb = new QCheckBox("Single press toggles tool", content);
    toggleCb->setToolTip("Checked: tap button once to switch tool, tap again to return to Pen.\nUnchecked: hold button while touching screen.");
    toggleCb->setChecked(toggleMode);
    layout->addWidget(toggleCb);
    connect(toggleCb, &QCheckBox::toggled, this, [this](bool on) {
        m_canvas->setPenButtonToggleMode(on);
        m_settings->setStylusToggleMode(on);
    });

    m_bindings[0] = m_settings->stylusBinding(0, static_cast<int>(Qt::RightButton), PenButtonAction::Eraser);
    m_bindings[1] = m_settings->stylusBinding(1, static_cast<int>(Qt::MiddleButton), PenButtonAction::LassoSelect);
    m_bindings[2] = m_settings->stylusBinding(2, -1, PenButtonAction::Eraser);
    for (int i = 0; i < 3; ++i) {
        m_canvas->setPenButtonBinding(i, m_bindings[i].code, m_bindings[i].action);
    }

    for (int i = 0; i < 2; ++i) {
        auto* headerRow = new QHBoxLayout();
        headerRow->addWidget(new QLabel(QString("Button %1:").arg(i + 1), content));
        auto* detBtn = new QPushButton("Detect", content);
        detBtn->setToolTip("Click, then press that button on your pen over the canvas");
        detBtn->setFixedHeight(26);
        m_detectBtns[i] = detBtn;
        headerRow->addWidget(detBtn);
        layout->addLayout(headerRow);

        auto* infoLbl = new QLabel(QString("Signal: %1").arg(Icons::bindCodeLabel(m_bindings[i].code)), content);
        infoLbl->setStyleSheet("color: #64748B; font-size: 11px;");
        m_bindLabels[i] = infoLbl;
        layout->addWidget(infoLbl);

        auto* actionBox = new QComboBox(content);
        populateActionBox(actionBox, m_bindings[i].action);
        layout->addWidget(actionBox);

        connect(actionBox, &QComboBox::activated, this, [this, i, actionBox](int idx) {
            m_bindings[i].action = static_cast<PenButtonAction>(actionBox->itemData(idx).toInt());
            m_settings->setStylusAction(i, m_bindings[i].action);
            m_canvas->setPenButtonBinding(i, m_bindings[i].code, m_bindings[i].action);
        });
        connect(detBtn, &QPushButton::clicked, this, [this, i]() {
            m_canvas->startDetectPenButton(i + 1);
            m_detectBtns[i]->setText("Press pen…");
            m_detectBtns[1 - i]->setText("Detect");
        });
    }

    layout->addWidget(new QLabel("Tail / Inverted Eraser:", content));
    auto* tailBox = new QComboBox(content);
    populateActionBox(tailBox, m_bindings[2].action);
    layout->addWidget(tailBox);
    connect(tailBox, &QComboBox::activated, this, [this, tailBox](int idx) {
        m_bindings[2].action = static_cast<PenButtonAction>(tailBox->itemData(idx).toInt());
        m_settings->setStylusAction(2, m_bindings[2].action);
        m_canvas->setPenButtonBinding(2, m_bindings[2].code, m_bindings[2].action);
    });

    connect(m_canvas, &Canvas::penButtonDetected, this,
            [this](int slot, int bindCode, const QString& label) {
        const int idx = slot - 1;
        if (idx >= 0 && idx < 2) {
            m_bindings[idx].code = bindCode;
            m_settings->setStylusCode(idx, bindCode);
            m_canvas->setPenButtonBinding(idx, m_bindings[idx].code, m_bindings[idx].action);
            m_bindLabels[idx]->setText(QString("Signal: %1").arg(label));
            m_detectBtns[idx]->setText("Detect");
        }
    });

    layout->addStretch(1);
    scroll->setWidget(content);
    outerLayout->addWidget(scroll, 1);
}

void SettingsDrawer::populateActionBox(QComboBox* box, PenButtonAction current) {
    box->addItem("None",             static_cast<int>(PenButtonAction::None));
    box->addItem("Eraser",           static_cast<int>(PenButtonAction::Eraser));
    box->addItem("Lasso (Select)",   static_cast<int>(PenButtonAction::LassoSelect));
    box->addItem("Pan Canvas",       static_cast<int>(PenButtonAction::Pan));
    box->addItem("Open Pen Menu",    static_cast<int>(PenButtonAction::OpenPenPopup));
    box->addItem("Open Eraser Menu", static_cast<int>(PenButtonAction::OpenEraserPopup));
    for (int i = 0; i < box->count(); ++i) {
        if (box->itemData(i).toInt() == static_cast<int>(current)) {
            box->setCurrentIndex(i);
            break;
        }
    }
}
