#include "ui/ToolDialogs.h"
#include "canvas/CanvasRenderer.h"
#include "core/StickerStore.h"
#include "ui/Icons.h"

#include <QButtonGroup>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace {
class PenPreviewWidget : public QWidget {
public:
    explicit PenPreviewWidget(const ToolDialogs::PenSettingsState& state, QWidget* parent = nullptr)
        : QWidget(parent), m_state(state) {
        setFixedHeight(68);
    }

    void updatePen(const ToolDialogs::PenSettingsState& state) {
        m_state = state;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Qt::white);
        p.setPen(QPen(QColor("#E2E8F0"), 1.0));
        p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);

        // Render a realistic pressure-swept S-curve using the exact CanvasRenderer::drawStroke
        // so Stylus, Ballpoint, Fountain, Highlighter, and Pressure Sensitivity preview accurately!
        constexpr qreal previewPpm = 4.5;
        const qreal wMm = width() / previewPpm;
        const qreal hMm = height() / previewPpm;

        Stroke sample;
        sample.color = m_state.color;
        sample.baseWidth = m_state.widthMm;
        sample.penType = m_state.penType;
        sample.pressureSensitivity = m_state.pressureSensitivity;
        sample.lineStyle = m_state.lineStyle;

        constexpr int steps = 42;
        sample.points.reserve(steps + 1);
        for (int i = 0; i <= steps; ++i) {
            const qreal t = static_cast<qreal>(i) / steps;
            const qreal x = 5.0 + t * (wMm - 10.0);
            const qreal y = hMm * 0.50 - std::sin(t * 2.0 * 3.14159265) * (hMm * 0.24);
            // Natural light -> firm -> light pressure arch across the preview stroke.
            const qreal pressure = 0.15 + 0.80 * std::sin(t * 3.14159265);
            sample.points.push_back(StrokePoint{QPointF(x, y), pressure});
        }

        CanvasRenderer::drawStroke(p, sample, QPointF(0.0, 0.0), previewPpm);
    }

private:
    ToolDialogs::PenSettingsState m_state;
};

void showAdvancedPenOptions(QWidget* parentDlg, qreal& pressureSensInOut, qreal& stabInOut) {
    QDialog adv(parentDlg);
    adv.setWindowTitle("Advanced Options");
    adv.setMinimumWidth(310);

    qreal tempSens = pressureSensInOut;
    qreal tempStab = stabInOut;

    auto* layout = new QVBoxLayout(&adv);
    layout->setSpacing(10);

    // --- Pressure Sensitivity ---
    auto* sensHeader = new QHBoxLayout();
    auto* sensTitle = new QLabel("Pressure Sensitivity", &adv);
    sensTitle->setStyleSheet("font-weight: 600;");
    auto* sensValLbl = new QLabel(QString("%1%").arg(qRound(tempSens * 100.0)), &adv);
    sensValLbl->setStyleSheet("color: #2563EB; font-weight: 600;");
    sensHeader->addWidget(sensTitle);
    sensHeader->addStretch(1);
    sensHeader->addWidget(sensValLbl);
    layout->addLayout(sensHeader);

    auto* sensSlider = new QSlider(Qt::Horizontal, &adv);
    sensSlider->setRange(0, 100);
    sensSlider->setValue(qRound(std::clamp(tempSens, 0.0, 1.0) * 100.0));
    layout->addWidget(sensSlider);

    auto* sensHint = new QLabel("0% = uniform width  •  100% = strong thick/thin contrast", &adv);
    sensHint->setStyleSheet("color: #64748B; font-size: 11px;");
    layout->addWidget(sensHint);

    // --- Stabilization ---
    auto* stabHeader = new QHBoxLayout();
    auto* stabTitle = new QLabel("Stabilization", &adv);
    stabTitle->setStyleSheet("font-weight: 600; padding-top: 4px;");
    auto* stabValLbl = new QLabel(QString("%1%").arg(qRound(tempStab * 100.0)), &adv);
    stabValLbl->setStyleSheet("color: #2563EB; font-weight: 600; padding-top: 4px;");
    stabHeader->addWidget(stabTitle);
    stabHeader->addStretch(1);
    stabHeader->addWidget(stabValLbl);
    layout->addLayout(stabHeader);

    auto* stabSlider = new QSlider(Qt::Horizontal, &adv);
    stabSlider->setRange(0, 100);
    stabSlider->setValue(qRound(std::clamp(tempStab, 0.0, 1.0) * 100.0));
    layout->addWidget(stabSlider);

    auto* stabHint = new QLabel("0% = raw pen input  •  100% = extra-smooth steady strokes", &adv);
    stabHint->setStyleSheet("color: #64748B; font-size: 11px;");
    layout->addWidget(stabHint);

    QObject::connect(sensSlider, &QSlider::valueChanged, &adv, [&](int v) {
        tempSens = v / 100.0;
        sensValLbl->setText(QString("%1%").arg(v));
    });
    QObject::connect(stabSlider, &QSlider::valueChanged, &adv, [&](int v) {
        tempStab = v / 100.0;
        stabValLbl->setText(QString("%1%").arg(v));
    });

    auto* btnRow = new QHBoxLayout();
    auto* resetBtn = new QPushButton("Reset Defaults", &adv);
    auto* okBtn = new QPushButton("Done", &adv);
    okBtn->setObjectName("primaryBtn");
    btnRow->addWidget(resetBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(okBtn);
    layout->addLayout(btnRow);

    QObject::connect(resetBtn, &QPushButton::clicked, &adv, [&]() {
        sensSlider->setValue(50);
        stabSlider->setValue(35);
    });
    QObject::connect(okBtn, &QPushButton::clicked, &adv, &QDialog::accept);

    if (adv.exec() == QDialog::Accepted) {
        pressureSensInOut = tempSens;
        stabInOut = tempStab;
    }
}

class EraserPreviewWidget : public QWidget {
public:
    EraserPreviewWidget(qreal radiusMm, EraserMode mode, QWidget* parent = nullptr)
        : QWidget(parent), m_radiusMm(radiusMm), m_mode(mode) {
        setFixedHeight(58);
    }

    void updatePreview(qreal radiusMm, EraserMode mode) {
        m_radiusMm = radiusMm;
        m_mode = mode;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Qt::white);
        p.setPen(QPen(QColor("#E2E8F0"), 1.0));
        p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);

        if (m_mode == EraserMode::Lasso) {
            QPolygonF loop{{width() * 0.34, 16}, {width() * 0.66, 12},
                           {width() * 0.70, 42}, {width() * 0.30, 46}};
            p.setPen(QPen(QColor("#DC2626"), 1.6, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(QColor(239, 68, 68, 28));
            p.drawPolygon(loop);
            return;
        }

        const bool isPartial = (m_mode == EraserMode::Partial);
        const qreal rPx = std::clamp(m_radiusMm * 4.0, 4.0, 24.0);
        p.setPen(QPen(isPartial ? QColor("#D97706") : QColor("#EF4444"), 1.8));
        p.setBrush(isPartial ? QColor(245, 158, 11, 45) : QColor(239, 68, 68, 40));
        p.drawEllipse(QPointF(rect().center()), rPx, rPx);
    }

private:
    qreal m_radiusMm;
    EraserMode m_mode;
};
} // namespace

namespace ToolDialogs {

QPoint anchorNearButton(QWidget* btn, const QSize& dlgSize, BarEdge edge, QWidget* parentWindow) {
    QPoint globalPos;
    switch (edge) {
    case BarEdge::Bottom:
        globalPos = btn->mapToGlobal(QPoint((btn->width() - dlgSize.width()) / 2, -dlgSize.height() - 10));
        break;
    case BarEdge::Left:
        globalPos = btn->mapToGlobal(QPoint(btn->width() + 12, 0));
        break;
    case BarEdge::Right:
        globalPos = btn->mapToGlobal(QPoint(-dlgSize.width() - 12, 0));
        break;
    case BarEdge::Top:
    default:
        globalPos = btn->mapToGlobal(QPoint((btn->width() - dlgSize.width()) / 2, btn->height() + 10));
        break;
    }

    const QRect winRect = parentWindow->geometry();
    globalPos.setX(std::clamp(globalPos.x(), winRect.left() + 12,
                              std::max(winRect.left() + 12, winRect.right() - dlgSize.width() - 12)));
    globalPos.setY(std::clamp(globalPos.y(), winRect.top() + 12,
                              std::max(winRect.top() + 12, winRect.bottom() - dlgSize.height() - 12)));
    return globalPos;
}

PenDialogResult showPenSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                PenSettingsState& stateInOut) {
    QDialog dlg(parentWindow);
    dlg.setWindowTitle("Pen Settings");
    dlg.setMinimumWidth(346);

    PenSettingsState temp = stateInOut;
    PenDialogResult result = PenDialogResult::Cancelled;

    auto* layout = new QVBoxLayout(&dlg);
    layout->setSpacing(8);

    auto* preview = new PenPreviewWidget(temp, &dlg);
    layout->addWidget(preview);

    // --- Pen Type selector ---
    layout->addWidget(new QLabel("Pen Type:", &dlg));
    auto* typeRow = new QHBoxLayout();
    typeRow->setSpacing(6);
    auto* typeGroup = new QButtonGroup(&dlg);
    typeGroup->setExclusive(true);

    struct TypeOption {
        PenType type;
        const char* label;
        const char* tip;
    };
    const TypeOption typeOptions[] = {
        {PenType::Stylus,    "Stylus",    "Balanced everyday digital pen"},
        {PenType::Ballpoint, "Ballpoint", "Crisp, nearly uniform width"},
        {PenType::Fountain,  "Fountain",  "Expressive thick/thin calligraphy & tapered tips"},
    };
    const QString typeBtnStyle =
        "QPushButton { background: #F8FAFC; color: #0F172A; border: 1px solid #CBD5E1;"
        "  border-radius: 7px; padding: 6px 8px; font-size: 12px; font-weight: 500; }"
        "QPushButton:hover { background: #E2E8F0; }"
        "QPushButton:checked { background: #1E293B; color: #FFFFFF; border-color: #1E293B; }";

    for (const auto& opt : typeOptions) {
        auto* btn = new QPushButton(opt.label, &dlg);
        btn->setCheckable(true);
        btn->setChecked(temp.penType == opt.type);
        btn->setToolTip(opt.tip);
        btn->setStyleSheet(typeBtnStyle);
        typeGroup->addButton(btn, static_cast<int>(opt.type));
        typeRow->addWidget(btn);
        QObject::connect(btn, &QPushButton::clicked, &dlg, [&, t = opt.type]() {
            temp.penType = t;
            preview->updatePen(temp);
        });
    }
    layout->addLayout(typeRow);

    // --- Line Style selector (Solid / Dashed / Dotted) ---
    layout->addWidget(new QLabel("Line Style:", &dlg));
    auto* styleRow = new QHBoxLayout();
    styleRow->setSpacing(6);
    auto* styleGroup = new QButtonGroup(&dlg);
    styleGroup->setExclusive(true);

    struct StyleOption {
        LineStyle style;
        const char* label;
    };
    const StyleOption styleOptions[] = {
        {LineStyle::Solid,  "Solid"},
        {LineStyle::Dashed, "Dashed"},
        {LineStyle::Dotted, "Dotted"},
    };
    for (const auto& opt : styleOptions) {
        auto* btn = new QPushButton(opt.label, &dlg);
        btn->setCheckable(true);
        btn->setChecked(temp.lineStyle == opt.style);
        btn->setStyleSheet(typeBtnStyle);
        styleGroup->addButton(btn, static_cast<int>(opt.style));
        styleRow->addWidget(btn);
        QObject::connect(btn, &QPushButton::clicked, &dlg, [&, s = opt.style]() {
            temp.lineStyle = s;
            preview->updatePen(temp);
        });
    }
    layout->addLayout(styleRow);

    // --- Color selector ---
    layout->addWidget(new QLabel("Color:", &dlg));
    auto* colorRow = new QHBoxLayout();
    const QList<QColor> palette = {
        QColor("#1F2937"), QColor("#2563EB"), QColor("#DC2626"),
        QColor("#16A34A"), QColor("#7C3AED"), QColor("#EA580C"), QColor("#EAB308")
    };
    QList<QPushButton*> swatchBtns;
    auto refreshDots = [&]() {
        for (int i = 0; i < palette.size(); ++i) {
            swatchBtns[i]->setIcon(Icons::makeColorDotIcon(palette[i], palette[i] == temp.color));
        }
    };
    for (const QColor& c : palette) {
        auto* b = new QPushButton(&dlg);
        b->setFixedSize(30, 30);
        b->setIconSize(QSize(26, 26));
        b->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0; }");
        swatchBtns.append(b);
        colorRow->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, &dlg, [&, c]() {
            temp.color = c;
            refreshDots();
            preview->updatePen(temp);
        });
    }
    auto* customColBtn = new QPushButton("Custom…", &dlg);
    colorRow->addWidget(customColBtn);
    refreshDots();
    layout->addLayout(colorRow);

    QObject::connect(customColBtn, &QPushButton::clicked, &dlg, [&]() {
        const QColor chosen = QColorDialog::getColor(temp.color, &dlg, "Choose Pen Color");
        if (chosen.isValid()) {
            temp.color = chosen;
            refreshDots();
            preview->updatePen(temp);
        }
    });

    // --- Size slider ---
    layout->addWidget(new QLabel("Size:", &dlg));
    auto* sliderRow = new QHBoxLayout();
    auto* slider = new QSlider(Qt::Horizontal, &dlg);
    slider->setRange(15, 400);
    slider->setValue(qRound(std::clamp(temp.widthMm, 0.15, 4.00) * 100.0));

    auto* spin = new QDoubleSpinBox(&dlg);
    spin->setRange(0.15, 4.00);
    spin->setSingleStep(0.05);
    spin->setDecimals(2);
    spin->setSuffix(" mm");
    spin->setValue(std::clamp(temp.widthMm, 0.15, 4.00));

    sliderRow->addWidget(slider, 1);
    sliderRow->addWidget(spin);
    layout->addLayout(sliderRow);

    QObject::connect(slider, &QSlider::valueChanged, &dlg, [&](int val) {
        temp.widthMm = val / 100.0;
        if (std::abs(spin->value() - temp.widthMm) > 0.001) {
            spin->setValue(temp.widthMm);
        }
        preview->updatePen(temp);
    });
    QObject::connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dlg, [&](double val) {
        temp.widthMm = val;
        const int sv = qRound(val * 100.0);
        if (slider->value() != sv) {
            slider->setValue(sv);
        }
        preview->updatePen(temp);
    });

    // --- Advanced Options submenu button ---
    auto* advBtn = new QPushButton(&dlg);
    auto refreshAdvBtnText = [&]() {
        advBtn->setText(QString("Advanced Options…  (Pressure %1% • Stab %2%)")
                            .arg(qRound(temp.pressureSensitivity * 100.0))
                            .arg(qRound(temp.stabilization * 100.0)));
    };
    refreshAdvBtnText();
    layout->addWidget(advBtn);

    QObject::connect(advBtn, &QPushButton::clicked, &dlg, [&]() {
        showAdvancedPenOptions(&dlg, temp.pressureSensitivity, temp.stabilization);
        refreshAdvBtnText();
        preview->updatePen(temp);
    });

    // --- Footer actions ---
    auto* actionRow = new QHBoxLayout();
    auto* savePenBtn = new QPushButton("+ Save Pen", &dlg);
    auto* applyBtn = new QPushButton("Apply", &dlg);
    applyBtn->setObjectName("primaryBtn");
    actionRow->addWidget(savePenBtn);
    actionRow->addStretch(1);
    actionRow->addWidget(applyBtn);
    layout->addLayout(actionRow);

    QObject::connect(savePenBtn, &QPushButton::clicked, &dlg, [&]() {
        result = PenDialogResult::SavedPreset;
        dlg.accept();
    });
    QObject::connect(applyBtn, &QPushButton::clicked, &dlg, [&]() {
        result = PenDialogResult::Applied;
        dlg.accept();
    });

    dlg.adjustSize();
    dlg.move(anchorNearButton(anchorBtn, dlg.size(), edge, parentWindow));
    if (dlg.exec() == QDialog::Accepted && result != PenDialogResult::Cancelled) {
        stateInOut = temp;
    } else {
        result = PenDialogResult::Cancelled;
    }
    return result;
}

PenDialogResult showMarkerSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                   MarkerSettingsState& stateInOut) {
    class MarkerPreviewWidget : public QWidget {
    public:
        explicit MarkerPreviewWidget(const MarkerSettingsState& st, QWidget* parent = nullptr)
            : QWidget(parent), m_state(st) {
            setFixedHeight(66);
        }
        void updateMarker(const MarkerSettingsState& st) {
            m_state = st;
            update();
        }
    protected:
        void paintEvent(QPaintEvent*) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.fillRect(rect(), Qt::white);
            p.setPen(QPen(QColor("#E2E8F0"), 1.0));
            p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);

            // Subtle sample text behind the marker so translucency feels real.
            p.setPen(QColor("#475569"));
            QFont f = p.font();
            f.setPointSizeF(11.0);
            p.setFont(f);
            p.drawText(rect(), Qt::AlignCenter, "Highlighted note text");

            constexpr qreal previewPpm = 2.8;
            const qreal wMm = width() / previewPpm;
            const qreal hMm = height() / previewPpm;

            Stroke sample;
            sample.color = m_state.color;
            sample.baseWidth = m_state.widthMm;
            sample.penType = PenType::Highlighter;
            sample.markerShape = m_state.shape;

            if (m_state.mode == MarkerMode::Vectorial) {
                sample.points.push_back(StrokePoint{QPointF(10.0, hMm * 0.50), 0.5});
                sample.points.push_back(StrokePoint{QPointF(wMm - 10.0, hMm * 0.50), 0.5});
            } else {
                constexpr int steps = 28;
                for (int i = 0; i <= steps; ++i) {
                    const qreal t = static_cast<qreal>(i) / steps;
                    const qreal x = 10.0 + t * (wMm - 20.0);
                    const qreal y = hMm * 0.50 - std::sin(t * 2.0 * 3.14159265) * (hMm * 0.14);
                    sample.points.push_back(StrokePoint{QPointF(x, y), 0.5});
                }
            }
            CanvasRenderer::drawStroke(p, sample, QPointF(0.0, 0.0), previewPpm);
        }
    private:
        MarkerSettingsState m_state;
    };

    QDialog dlg(parentWindow);
    dlg.setWindowTitle("Marker Settings");
    dlg.setMinimumWidth(340);

    MarkerSettingsState temp = stateInOut;
    auto* layout = new QVBoxLayout(&dlg);
    layout->setSpacing(8);

    auto* preview = new MarkerPreviewWidget(temp, &dlg);
    layout->addWidget(preview);

    const QString segBtnStyle =
        "QPushButton { background: #F8FAFC; color: #0F172A; border: 1px solid #CBD5E1;"
        "  border-radius: 7px; padding: 6px 8px; font-size: 12px; font-weight: 500; }"
        "QPushButton:hover { background: #E2E8F0; }"
        "QPushButton:checked { background: #1E293B; color: #FFFFFF; border-color: #1E293B; }";

    // --- Mode: Free Marker vs Vectorial Marker ---
    layout->addWidget(new QLabel("Mode:", &dlg));
    auto* modeRow = new QHBoxLayout();
    modeRow->setSpacing(6);
    auto* modeGroup = new QButtonGroup(&dlg);
    modeGroup->setExclusive(true);

    auto* freeBtn = new QPushButton("Free Marker", &dlg);
    freeBtn->setToolTip("Draw freely along any curved path");
    auto* vecBtn = new QPushButton("Vectorial Marker", &dlg);
    vecBtn->setToolTip("Draw crisp straight highlight lines (auto-snaps horizontal & vertical)");
    for (auto* b : {freeBtn, vecBtn}) {
        b->setCheckable(true);
        b->setStyleSheet(segBtnStyle);
        modeGroup->addButton(b);
        modeRow->addWidget(b);
    }
    freeBtn->setChecked(temp.mode == MarkerMode::Free);
    vecBtn->setChecked(temp.mode == MarkerMode::Vectorial);
    QObject::connect(freeBtn, &QPushButton::clicked, &dlg, [&]() {
        temp.mode = MarkerMode::Free;
        preview->updateMarker(temp);
    });
    QObject::connect(vecBtn, &QPushButton::clicked, &dlg, [&]() {
        temp.mode = MarkerMode::Vectorial;
        preview->updateMarker(temp);
    });
    layout->addLayout(modeRow);

    // --- Shape: Round / Chisel / Square ---
    layout->addWidget(new QLabel("Tip Shape:", &dlg));
    auto* shapeRow = new QHBoxLayout();
    shapeRow->setSpacing(6);
    auto* shapeGroup = new QButtonGroup(&dlg);
    shapeGroup->setExclusive(true);

    struct ShapeOpt { MarkerShape s; const char* label; };
    const ShapeOpt shapeOpts[] = {
        {MarkerShape::Round,  "Round"},
        {MarkerShape::Chisel, "Chisel"},
        {MarkerShape::Square, "Square"},
    };
    for (const auto& opt : shapeOpts) {
        auto* b = new QPushButton(opt.label, &dlg);
        b->setCheckable(true);
        b->setChecked(temp.shape == opt.s);
        b->setStyleSheet(segBtnStyle);
        shapeGroup->addButton(b);
        shapeRow->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, &dlg, [&, sh = opt.s]() {
            temp.shape = sh;
            preview->updateMarker(temp);
        });
    }
    layout->addLayout(shapeRow);

    // --- Color ---
    layout->addWidget(new QLabel("Color:", &dlg));
    auto* colorRow = new QHBoxLayout();
    const QList<QColor> palette = {
        QColor("#FACC15"), QColor("#4ADE80"), QColor("#F472B6"),
        QColor("#38BDF8"), QColor("#FB923C"), QColor("#C084FC")
    };
    QList<QPushButton*> swatchBtns;
    auto refreshDots = [&]() {
        for (int i = 0; i < palette.size(); ++i) {
            swatchBtns[i]->setIcon(Icons::makeColorDotIcon(palette[i], palette[i] == temp.color));
        }
    };
    for (const QColor& c : palette) {
        auto* b = new QPushButton(&dlg);
        b->setFixedSize(30, 30);
        b->setIconSize(QSize(26, 26));
        b->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0; }");
        swatchBtns.append(b);
        colorRow->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, &dlg, [&, c]() {
            temp.color = c;
            refreshDots();
            preview->updateMarker(temp);
        });
    }
    auto* customColBtn = new QPushButton("Custom…", &dlg);
    colorRow->addWidget(customColBtn);
    refreshDots();
    layout->addLayout(colorRow);

    QObject::connect(customColBtn, &QPushButton::clicked, &dlg, [&]() {
        const QColor chosen = QColorDialog::getColor(temp.color, &dlg, "Choose Marker Color");
        if (chosen.isValid()) {
            temp.color = chosen;
            refreshDots();
            preview->updateMarker(temp);
        }
    });

    // --- Size ---
    layout->addWidget(new QLabel("Size:", &dlg));
    auto* sliderRow = new QHBoxLayout();
    auto* slider = new QSlider(Qt::Horizontal, &dlg);
    slider->setRange(120, 1200);
    slider->setValue(qRound(std::clamp(temp.widthMm, 1.2, 12.0) * 100.0));

    auto* spin = new QDoubleSpinBox(&dlg);
    spin->setRange(1.2, 12.0);
    spin->setSingleStep(0.5);
    spin->setDecimals(1);
    spin->setSuffix(" mm");
    spin->setValue(std::clamp(temp.widthMm, 1.2, 12.0));

    sliderRow->addWidget(slider, 1);
    sliderRow->addWidget(spin);
    layout->addLayout(sliderRow);

    QObject::connect(slider, &QSlider::valueChanged, &dlg, [&](int val) {
        temp.widthMm = val / 100.0;
        if (std::abs(spin->value() - temp.widthMm) > 0.01) {
            spin->setValue(temp.widthMm);
        }
        preview->updateMarker(temp);
    });
    QObject::connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dlg, [&](double val) {
        temp.widthMm = val;
        const int sv = qRound(val * 100.0);
        if (slider->value() != sv) {
            slider->setValue(sv);
        }
        preview->updateMarker(temp);
    });

    PenDialogResult result = PenDialogResult::Cancelled;
    auto* btnRow = new QHBoxLayout();
    auto* saveMarkerBtn = new QPushButton("+ Save Marker", &dlg);
    auto* applyBtn = new QPushButton("Apply", &dlg);
    applyBtn->setObjectName("primaryBtn");
    btnRow->addWidget(saveMarkerBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(applyBtn);
    layout->addLayout(btnRow);

    QObject::connect(saveMarkerBtn, &QPushButton::clicked, &dlg, [&]() {
        result = PenDialogResult::SavedPreset;
        dlg.accept();
    });
    QObject::connect(applyBtn, &QPushButton::clicked, &dlg, [&]() {
        result = PenDialogResult::Applied;
        dlg.accept();
    });

    dlg.adjustSize();
    dlg.move(anchorNearButton(anchorBtn, dlg.size(), edge, parentWindow));
    if (dlg.exec() == QDialog::Accepted && result != PenDialogResult::Cancelled) {
        stateInOut = temp;
    } else {
        result = PenDialogResult::Cancelled;
    }
    return result;
}

EraserDialogResult showEraserSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                      EraserMode currentMode, qreal currentRadiusMm) {
    QDialog dlg(parentWindow);
    dlg.setWindowTitle("Eraser Settings");
    dlg.setMinimumWidth(300);

    EraserMode tempMode = currentMode;
    qreal tempRadius = currentRadiusMm;

    auto* layout = new QVBoxLayout(&dlg);
    auto* preview = new EraserPreviewWidget(tempRadius, tempMode, &dlg);
    layout->addWidget(preview);

    auto* strokeRadio = new QRadioButton("Whole Stroke  (touch to delete)", &dlg);
    auto* partialRadio = new QRadioButton("Partial  (erase inside circle)", &dlg);
    auto* lassoRadio = new QRadioButton("Lasso Erase  (circle to delete)", &dlg);
    strokeRadio->setChecked(tempMode == EraserMode::Stroke);
    partialRadio->setChecked(tempMode == EraserMode::Partial);
    lassoRadio->setChecked(tempMode == EraserMode::Lasso);
    layout->addWidget(strokeRadio);
    layout->addWidget(partialRadio);
    layout->addWidget(lassoRadio);

    auto* radiusLabel = new QLabel("Eraser Radius:", &dlg);
    layout->addWidget(radiusLabel);
    auto* sliderRow = new QHBoxLayout();
    auto* slider = new QSlider(Qt::Horizontal, &dlg);
    slider->setRange(8, 100);
    slider->setValue(qRound(std::clamp(tempRadius, 0.8, 10.0) * 10.0));

    auto* spin = new QDoubleSpinBox(&dlg);
    spin->setRange(0.8, 10.0);
    spin->setSingleStep(0.2);
    spin->setDecimals(1);
    spin->setSuffix(" mm");
    spin->setValue(std::clamp(tempRadius, 0.8, 10.0));

    sliderRow->addWidget(slider, 1);
    sliderRow->addWidget(spin);
    layout->addLayout(sliderRow);

    auto syncRadiusEnabled = [&]() {
        const bool usesCircle = (tempMode != EraserMode::Lasso);
        radiusLabel->setEnabled(usesCircle);
        slider->setEnabled(usesCircle);
        spin->setEnabled(usesCircle);
        preview->updatePreview(tempRadius, tempMode);
    };
    syncRadiusEnabled();

    QObject::connect(strokeRadio, &QRadioButton::toggled, &dlg, [&](bool on) {
        if (on) { tempMode = EraserMode::Stroke; syncRadiusEnabled(); }
    });
    QObject::connect(partialRadio, &QRadioButton::toggled, &dlg, [&](bool on) {
        if (on) { tempMode = EraserMode::Partial; syncRadiusEnabled(); }
    });
    QObject::connect(lassoRadio, &QRadioButton::toggled, &dlg, [&](bool on) {
        if (on) { tempMode = EraserMode::Lasso; syncRadiusEnabled(); }
    });

    QObject::connect(slider, &QSlider::valueChanged, &dlg, [&](int val) {
        tempRadius = val / 10.0;
        if (std::abs(spin->value() - tempRadius) > 0.01) {
            spin->setValue(tempRadius);
        }
        preview->updatePreview(tempRadius, tempMode);
    });
    QObject::connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dlg, [&](double val) {
        tempRadius = val;
        const int sv = qRound(val * 10.0);
        if (slider->value() != sv) {
            slider->setValue(sv);
        }
        preview->updatePreview(tempRadius, tempMode);
    });

    auto* applyBtn = new QPushButton("Apply", &dlg);
    applyBtn->setObjectName("primaryBtn");
    layout->addWidget(applyBtn);
    QObject::connect(applyBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    dlg.adjustSize();
    dlg.move(anchorNearButton(anchorBtn, dlg.size(), edge, parentWindow));

    EraserDialogResult out;
    if (dlg.exec() == QDialog::Accepted) {
        out.accepted = true;
        out.mode = tempMode;
        out.radiusMm = tempRadius;
    }
    return out;
}

bool showLaserSettings(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                       QColor& colorInOut, int& holdMsInOut) {
    QDialog dlg(parentWindow);
    dlg.setWindowTitle("Laser Pointer");
    dlg.setMinimumWidth(300);

    QColor tempColor = colorInOut;
    int tempHoldMs = holdMsInOut;

    auto* layout = new QVBoxLayout(&dlg);
    layout->setSpacing(10);

    layout->addWidget(new QLabel("Laser Color:", &dlg));
    auto* colorRow = new QHBoxLayout();
    const QList<QColor> palette = {
        QColor("#EF4444"), QColor("#3B82F6"), QColor("#22C55E"),
        QColor("#EC4899"), QColor("#F59E0B"), QColor("#A855F7")
    };
    QList<QPushButton*> swatchBtns;
    auto refreshDots = [&]() {
        for (int i = 0; i < palette.size(); ++i) {
            swatchBtns[i]->setIcon(Icons::makeColorDotIcon(palette[i], palette[i] == tempColor));
        }
    };
    for (const QColor& c : palette) {
        auto* b = new QPushButton(&dlg);
        b->setFixedSize(30, 30);
        b->setIconSize(QSize(26, 26));
        b->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0; }");
        swatchBtns.append(b);
        colorRow->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, &dlg, [&, c]() {
            tempColor = c;
            refreshDots();
        });
    }
    colorRow->addStretch(1);
    refreshDots();
    layout->addLayout(colorRow);

    auto* holdRow = new QHBoxLayout();
    holdRow->addWidget(new QLabel("Disappear delay:", &dlg));
    auto* holdVal = new QLabel(QString("%1 s").arg(tempHoldMs / 1000.0, 0, 'f', 2), &dlg);
    holdVal->setStyleSheet("color: #2563EB; font-weight: 600;");
    holdRow->addStretch(1);
    holdRow->addWidget(holdVal);
    layout->addLayout(holdRow);

    auto* slider = new QSlider(Qt::Horizontal, &dlg);
    slider->setRange(300, 2500);
    slider->setSingleStep(50);
    slider->setValue(std::clamp(tempHoldMs, 300, 2500));
    layout->addWidget(slider);
    QObject::connect(slider, &QSlider::valueChanged, &dlg, [&](int ms) {
        tempHoldMs = ms;
        holdVal->setText(QString("%1 s").arg(ms / 1000.0, 0, 'f', 2));
    });

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    auto* applyBtn = new QPushButton("Apply", &dlg);
    applyBtn->setObjectName("primaryBtn");
    btnRow->addWidget(applyBtn);
    layout->addLayout(btnRow);
    QObject::connect(applyBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    dlg.adjustSize();
    dlg.move(anchorNearButton(anchorBtn, dlg.size(), edge, parentWindow));
    if (dlg.exec() == QDialog::Accepted) {
        colorInOut = tempColor;
        holdMsInOut = tempHoldMs;
        return true;
    }
    return false;
}

int showStickerPicker(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                      QList<Sticker>& stickersInOut, bool& didModifyList) {
    didModifyList = false;
    QDialog dlg(parentWindow);
    dlg.setWindowTitle("Stickers");
    dlg.setMinimumWidth(340);

    int chosenIndex = -1;
    auto* outer = new QVBoxLayout(&dlg);
    outer->setSpacing(8);

    auto* hint = new QLabel(
        stickersInOut.isEmpty()
            ? "No stickers yet.\nSelect strokes with the Lasso and tap '+ Sticker' to save reusable drawings!"
            : "Tap a sticker to place it on the page (right-click to delete):",
        &dlg);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #64748B; font-size: 12px;");
    outer->addWidget(hint);

    auto* scroll = new QScrollArea(&dlg);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMaximumHeight(290);

    auto* container = new QWidget(scroll);
    auto* grid = new QGridLayout(container);
    grid->setSpacing(8);
    grid->setContentsMargins(2, 2, 2, 2);

    std::function<void()> rebuildGrid = [&]() {
        while (QLayoutItem* it = grid->takeAt(0)) {
            if (QWidget* w = it->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete it;
        }
        hint->setText(
            stickersInOut.isEmpty()
                ? "No stickers yet.\nSelect strokes with the Lasso and tap '+ Sticker' to save reusable drawings!"
                : "Tap a sticker to place it on the page (right-click to delete):");

        constexpr int cols = 3;
        for (int i = 0; i < stickersInOut.size(); ++i) {
            auto* card = new QPushButton(container);
            card->setFixedSize(94, 94);
            card->setIconSize(QSize(78, 78));
            card->setIcon(QIcon(StickerStore::renderThumbnail(stickersInOut[i], 78)));
            card->setCursor(Qt::PointingHandCursor);
            card->setStyleSheet(
                "QPushButton { background: #FFFFFF; border: 1.5px solid #E2E8F0;"
                "  border-radius: 12px; padding: 6px; }"
                "QPushButton:hover { border-color: #2563EB; background: #EFF6FF; }");
            card->setContextMenuPolicy(Qt::CustomContextMenu);

            QObject::connect(card, &QPushButton::clicked, &dlg, [&, i]() {
                chosenIndex = i;
                dlg.accept();
            });
            QObject::connect(card, &QPushButton::customContextMenuRequested, card,
                             [&, card, i](const QPoint& pos) {
                QMenu m(card);
                QAction* delAct = m.addAction("Delete Sticker");
                if (m.exec(card->mapToGlobal(pos)) == delAct) {
                    stickersInOut.removeAt(i);
                    didModifyList = true;
                    rebuildGrid();
                }
            });
            grid->addWidget(card, i / cols, i % cols);
        }
    };

    rebuildGrid();
    scroll->setWidget(container);
    outer->addWidget(scroll);

    auto* closeRow = new QHBoxLayout();
    closeRow->addStretch(1);
    auto* closeBtn = new QPushButton("Close", &dlg);
    closeRow->addWidget(closeBtn);
    outer->addLayout(closeRow);
    QObject::connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

    dlg.adjustSize();
    dlg.move(anchorNearButton(anchorBtn, dlg.size(), edge, parentWindow));
    dlg.exec();
    return chosenIndex;
}

ShapePickerResult showShapePicker(QWidget* parentWindow, QWidget* anchorBtn, BarEdge edge,
                                  const QColor& previewColor) {
    ShapePickerResult result;

    QDialog dlg(parentWindow, Qt::Popup | Qt::FramelessWindowHint);
    dlg.setStyleSheet(
        "QDialog { background: #FFFFFF; border: 1px solid #CBD5E1; border-radius: 14px; }"
        "QLabel { color: #0F172A; font-size: 12px; }"
        "QSpinBox { background: #F8FAFC; color: #0F172A; border: 1px solid #CBD5E1; "
        "  border-radius: 7px; padding: 3px 6px; font-size: 12px; font-weight: 700; }");

    auto* outer = new QVBoxLayout(&dlg);
    outer->setContentsMargins(14, 12, 14, 12);
    outer->setSpacing(9);

    auto* hdrRow = new QHBoxLayout();
    auto* title = new QLabel("Geometric Shapes", &dlg);
    title->setStyleSheet("font-size: 13.5px; font-weight: 800; color: #0F172A;");
    auto* sub = new QLabel("Tap to paste onto page", &dlg);
    sub->setStyleSheet("font-size: 11px; color: #64748B;");
    hdrRow->addWidget(title);
    hdrRow->addStretch(1);
    hdrRow->addWidget(sub);
    outer->addLayout(hdrRow);

    const QColor ink = previewColor.isValid() ? previewColor : QColor("#1F2937");
    constexpr qreal kPi = 3.14159265358979323846;

    auto makeShapeTileIcon = [ink](GeometricShapeKind kind) -> QIcon {
        constexpr int sz = 36;
        constexpr qreal dpr = 2.0;
        QPixmap pm(qRound(sz * dpr), qRound(sz * dpr));
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);

        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(ink, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QColor fill = ink;
        fill.setAlpha(24);
        p.setBrush(fill);

        const QPointF c(sz * 0.5, sz * 0.5);
        constexpr qreal r = 12.2;

        auto drawPoly = [&](int sides, qreal startAng) {
            QPolygonF poly;
            for (int i = 0; i < sides; ++i) {
                const qreal a = startAng + (2.0 * kPi * i) / sides;
                poly.append(QPointF(c.x() + r * std::cos(a), c.y() + r * std::sin(a)));
            }
            p.drawPolygon(poly);
        };

        switch (kind) {
        case GeometricShapeKind::Square:
            p.drawRect(QRectF(c.x() - 10.5, c.y() - 10.5, 21.0, 21.0));
            break;
        case GeometricShapeKind::Rectangle:
            p.drawRect(QRectF(c.x() - 13.5, c.y() - 8.5, 27.0, 17.0));
            break;
        case GeometricShapeKind::Circle:
            p.drawEllipse(c, 11.5, 11.5);
            break;
        case GeometricShapeKind::Ellipse:
            p.drawEllipse(c, 13.5, 8.2);
            break;
        case GeometricShapeKind::Triangle:
            drawPoly(3, -kPi * 0.5);
            break;
        case GeometricShapeKind::RightTriangle: {
            QPolygonF tri;
            tri << QPointF(c.x() - 11.0, c.y() + 10.5)
                << QPointF(c.x() + 11.5, c.y() + 10.5)
                << QPointF(c.x() - 11.0, c.y() - 10.5);
            p.drawPolygon(tri);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(ink, 1.3));
            p.drawPolyline(QPolygonF{
                QPointF(c.x() - 11.0, c.y() + 5.5),
                QPointF(c.x() - 6.0,  c.y() + 5.5),
                QPointF(c.x() - 6.0,  c.y() + 10.5)
            });
            break;
        }
        case GeometricShapeKind::Diamond: {
            QPolygonF d;
            d << QPointF(c.x(), c.y() - 12.8) << QPointF(c.x() + 9.5, c.y())
              << QPointF(c.x(), c.y() + 12.8) << QPointF(c.x() - 9.5, c.y());
            p.drawPolygon(d);
            break;
        }
        case GeometricShapeKind::Pentagon:
            drawPoly(5, -kPi * 0.5);
            break;
        case GeometricShapeKind::Hexagon:
            drawPoly(6, 0.0);
            break;
        case GeometricShapeKind::Octagon:
            drawPoly(8, kPi / 8.0);
            break;
        case GeometricShapeKind::Star: {
            QPolygonF st;
            for (int i = 0; i < 10; ++i) {
                const qreal rad = (i % 2 == 0) ? 12.6 : 5.2;
                const qreal a = -kPi * 0.5 + (kPi * i) / 5.0;
                st.append(QPointF(c.x() + rad * std::cos(a), c.y() + rad * std::sin(a)));
            }
            p.drawPolygon(st);
            break;
        }
        case GeometricShapeKind::Line:
            p.setBrush(Qt::NoBrush);
            p.drawLine(QPointF(c.x() - 12.5, c.y() + 7.5), QPointF(c.x() + 12.5, c.y() - 7.5));
            break;
        case GeometricShapeKind::Arrow:
            p.setBrush(Qt::NoBrush);
            p.drawLine(QPointF(c.x() - 12.5, c.y()), QPointF(c.x() + 11.5, c.y()));
            p.drawPolyline(QPolygonF{
                QPointF(c.x() + 6.0,  c.y() - 5.2),
                QPointF(c.x() + 11.8, c.y()),
                QPointF(c.x() + 6.0,  c.y() + 5.2)
            });
            break;
        case GeometricShapeKind::DoubleArrow:
            p.setBrush(Qt::NoBrush);
            p.drawLine(QPointF(c.x() - 11.5, c.y()), QPointF(c.x() + 11.5, c.y()));
            p.drawPolyline(QPolygonF{
                QPointF(c.x() + 6.2,  c.y() - 4.8),
                QPointF(c.x() + 11.8, c.y()),
                QPointF(c.x() + 6.2,  c.y() + 4.8)
            });
            p.drawPolyline(QPolygonF{
                QPointF(c.x() - 6.2,  c.y() - 4.8),
                QPointF(c.x() - 11.8, c.y()),
                QPointF(c.x() - 6.2,  c.y() + 4.8)
            });
            break;
        case GeometricShapeKind::Axes2D:
            p.setBrush(Qt::NoBrush);
            p.drawLine(QPointF(c.x() - 12.0, c.y() + 6.0), QPointF(c.x() + 12.5, c.y() + 6.0));
            p.drawLine(QPointF(c.x() - 6.0,  c.y() + 12.0), QPointF(c.x() - 6.0,  c.y() - 12.5));
            p.drawPolyline(QPolygonF{
                QPointF(c.x() + 8.5,  c.y() + 3.0),
                QPointF(c.x() + 12.5, c.y() + 6.0),
                QPointF(c.x() + 8.5,  c.y() + 9.0)
            });
            p.drawPolyline(QPolygonF{
                QPointF(c.x() - 9.0,  c.y() - 8.5),
                QPointF(c.x() - 6.0,  c.y() - 12.5),
                QPointF(c.x() - 3.0,  c.y() - 8.5)
            });
            break;
        case GeometricShapeKind::RegularNGon:
            drawPoly(7, -kPi * 0.5);
            break;
        }
        return QIcon(pm);
    };

    struct TileItem {
        GeometricShapeKind kind;
        const char* label;
    };
    const TileItem items[] = {
        {GeometricShapeKind::Square,        "Square"},
        {GeometricShapeKind::Rectangle,     "Rectangle"},
        {GeometricShapeKind::Circle,        "Circle"},
        {GeometricShapeKind::Ellipse,       "Ellipse"},
        {GeometricShapeKind::Triangle,      "Triangle"},
        {GeometricShapeKind::RightTriangle, "Right △"},
        {GeometricShapeKind::Diamond,       "Diamond"},
        {GeometricShapeKind::Star,          "Star"},
        {GeometricShapeKind::Pentagon,      "Pentagon"},
        {GeometricShapeKind::Hexagon,       "Hexagon"},
        {GeometricShapeKind::Octagon,       "Octagon"},
        {GeometricShapeKind::Line,          "Line"},
        {GeometricShapeKind::Arrow,         "Arrow →"},
        {GeometricShapeKind::DoubleArrow,   "Double ↔"},
        {GeometricShapeKind::Axes2D,        "XY Axes"}
    };

    auto* grid = new QGridLayout();
    grid->setSpacing(6);
    constexpr int cols = 4;

    const QString tileStyle =
        "QPushButton {"
        "  background: #F8FAFC; color: #1E293B; border: 1.5px solid #E2E8F0;"
        "  border-radius: 10px; padding: 5px 3px; font-size: 10.5px; font-weight: 600;"
        "}"
        "QPushButton:hover { background: #EFF6FF; border-color: #2563EB; color: #1D4ED8; }";

    for (int i = 0; i < static_cast<int>(std::size(items)); ++i) {
        auto* cell = new QWidget(&dlg);
        auto* cellLay = new QVBoxLayout(cell);
        cellLay->setContentsMargins(0, 0, 0, 0);
        cellLay->setSpacing(2);

        auto* btn = new QPushButton(cell);
        btn->setFixedSize(70, 56);
        btn->setIcon(makeShapeTileIcon(items[i].kind));
        btn->setIconSize(QSize(36, 36));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setToolTip(QString("Insert %1").arg(QString::fromUtf8(items[i].label)));
        btn->setStyleSheet(tileStyle);

        auto* lbl = new QLabel(QString::fromUtf8(items[i].label), cell);
        lbl->setAlignment(Qt::AlignCenter);
        lbl->setStyleSheet("font-size: 10px; font-weight: 600; color: #475569;");

        const GeometricShapeKind k = items[i].kind;
        QObject::connect(btn, &QPushButton::clicked, &dlg, [&result, &dlg, k]() {
            result.accepted = true;
            result.kind = k;
            dlg.accept();
        });

        cellLay->addWidget(btn, 0, Qt::AlignHCenter);
        cellLay->addWidget(lbl);
        grid->addWidget(cell, i / cols, i % cols);
    }
    outer->addLayout(grid);

    // Regular N-gon custom builder row (e.g. 7-gon, 9-gon, 10-gon, 12-gon...)
    auto* polySep = new QFrame(&dlg);
    polySep->setFrameShape(QFrame::HLine);
    polySep->setStyleSheet("color: #E2E8F0;");
    outer->addWidget(polySep);

    auto* polyRow = new QHBoxLayout();
    polyRow->setSpacing(6);
    auto* polyLbl = new QLabel("Regular Polygon:", &dlg);
    polyLbl->setStyleSheet("font-size: 11.5px; font-weight: 700; color: #334155;");
    auto* sidesSpin = new QSpinBox(&dlg);
    sidesSpin->setRange(3, 16);
    sidesSpin->setValue(7);
    sidesSpin->setSuffix(" sides");
    auto* insertPolyBtn = new QPushButton("Insert", &dlg);
    insertPolyBtn->setCursor(Qt::PointingHandCursor);
    insertPolyBtn->setFocusPolicy(Qt::NoFocus);
    insertPolyBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; "
        "border-radius: 7px; padding: 5px 12px; font-size: 11.5px; font-weight: 700; }"
        "QPushButton:hover { background: #1D4ED8; }");
    QObject::connect(insertPolyBtn, &QPushButton::clicked, &dlg, [&result, &dlg, sidesSpin]() {
        result.accepted = true;
        result.kind = GeometricShapeKind::RegularNGon;
        result.customSides = sidesSpin->value();
        dlg.accept();
    });

    polyRow->addWidget(polyLbl);
    polyRow->addWidget(sidesSpin);
    polyRow->addStretch(1);
    polyRow->addWidget(insertPolyBtn);
    outer->addLayout(polyRow);

    dlg.adjustSize();
    dlg.move(anchorNearButton(anchorBtn, dlg.size(), edge, parentWindow));
    dlg.exec();
    return result;
}

SelectionStyleResult showSelectionStylePopup(QWidget* parentWindow, QWidget* anchorBtn,
                                             const QColor& initialColor, qreal initialWidthMm) {
    SelectionStyleResult res;
    res.color = initialColor.isValid() ? initialColor : QColor("#1F2937");
    res.widthMm = std::clamp(initialWidthMm, 0.15, 12.0);

    QDialog dlg(parentWindow, Qt::Popup | Qt::FramelessWindowHint);
    dlg.setStyleSheet(
        "QDialog { background: #FFFFFF; border: 1px solid #CBD5E1; border-radius: 14px; }"
        "QLabel { color: #0F172A; font-size: 12px; }");

    auto* outer = new QVBoxLayout(&dlg);
    outer->setContentsMargins(14, 12, 14, 12);
    outer->setSpacing(10);

    auto* title = new QLabel("Edit Selected Strokes", &dlg);
    title->setStyleSheet("font-size: 13px; font-weight: 800; color: #0F172A;");
    outer->addWidget(title);

    // Live stroke preview banner
    PenSettingsState previewState;
    previewState.color = res.color;
    previewState.widthMm = std::clamp(res.widthMm, 0.15, 6.0);
    previewState.penType = PenType::Ballpoint;
    previewState.pressureSensitivity = 0.0;
    auto* preview = new PenPreviewWidget(previewState, &dlg);
    preview->setFixedHeight(50);
    outer->addWidget(preview);

    // Color palette grid
    auto* colHdrRow = new QHBoxLayout();
    auto* colLbl = new QLabel("Color:", &dlg);
    colLbl->setStyleSheet("font-size: 11.5px; font-weight: 700; color: #475569;");
    auto* colStateLbl = new QLabel("Unchanged", &dlg);
    colStateLbl->setStyleSheet("font-size: 10.5px; color: #94A3B8;");
    colHdrRow->addWidget(colLbl);
    colHdrRow->addStretch(1);
    colHdrRow->addWidget(colStateLbl);
    outer->addLayout(colHdrRow);

    const QList<QColor> palette = {
        QColor("#1F2937"), QColor("#0F172A"), QColor("#DC2626"), QColor("#EA580C"),
        QColor("#CA8A04"), QColor("#16A34A"), QColor("#0D9488"), QColor("#2563EB"),
        QColor("#7C3AED"), QColor("#DB2777"), QColor("#64748B"), QColor("#FFFFFF")
    };
    auto* colGrid = new QGridLayout();
    colGrid->setSpacing(6);
    QList<QPushButton*> dotBtns;

    auto refreshDots = [&]() {
        for (int i = 0; i < dotBtns.size(); ++i) {
            const bool sel = (res.color == palette[i]);
            dotBtns[i]->setIcon(Icons::makeColorDotIcon(palette[i], sel));
        }
        previewState.color = res.color;
        preview->updatePen(previewState);
        colStateLbl->setText(res.applyColor ? res.color.name().toUpper() : "Unchanged");
        colStateLbl->setStyleSheet(res.applyColor
                                       ? "font-size: 10.5px; font-weight: 700; color: #2563EB;"
                                       : "font-size: 10.5px; color: #94A3B8;");
    };

    for (int i = 0; i < palette.size(); ++i) {
        auto* dot = new QPushButton(&dlg);
        dot->setFixedSize(30, 30);
        dot->setIconSize(QSize(26, 26));
        dot->setCursor(Qt::PointingHandCursor);
        dot->setFocusPolicy(Qt::NoFocus);
        dot->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; }");
        const QColor c = palette[i];
        QObject::connect(dot, &QPushButton::clicked, &dlg, [&, c]() {
            res.color = c;
            res.applyColor = true;
            refreshDots();
        });
        dotBtns.append(dot);
        colGrid->addWidget(dot, i / 6, i % 6);
    }
    outer->addLayout(colGrid);

    auto* customColBtn = new QPushButton("Custom Color…", &dlg);
    customColBtn->setCursor(Qt::PointingHandCursor);
    customColBtn->setFocusPolicy(Qt::NoFocus);
    customColBtn->setStyleSheet(
        "QPushButton { background: #F8FAFC; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 7px; padding: 5px 10px; font-size: 11.5px; font-weight: 600; }"
        "QPushButton:hover { background: #E2E8F0; }");
    QObject::connect(customColBtn, &QPushButton::clicked, &dlg, [&]() {
        const QColor chosen = QColorDialog::getColor(res.color, parentWindow, "Choose Stroke Color");
        if (chosen.isValid()) {
            res.color = chosen;
            res.applyColor = true;
            refreshDots();
        }
    });
    outer->addWidget(customColBtn);

    // Thickness slider + quick presets
    auto* sizeHdrRow = new QHBoxLayout();
    auto* sizeLbl = new QLabel("Thickness:", &dlg);
    sizeLbl->setStyleSheet("font-size: 11.5px; font-weight: 700; color: #475569;");
    auto* sizeValLbl = new QLabel(QString("%1 mm (Unchanged)").arg(res.widthMm, 0, 'f', 2), &dlg);
    sizeValLbl->setStyleSheet("font-size: 10.5px; color: #94A3B8;");
    sizeHdrRow->addWidget(sizeLbl);
    sizeHdrRow->addStretch(1);
    sizeHdrRow->addWidget(sizeValLbl);
    outer->addLayout(sizeHdrRow);

    auto* sizeSlider = new QSlider(Qt::Horizontal, &dlg);
    sizeSlider->setRange(15, 800); // 0.15 mm .. 8.00 mm
    sizeSlider->setValue(std::clamp(qRound(res.widthMm * 100.0), 15, 800));
    outer->addWidget(sizeSlider);

    auto updateWidthUi = [&](qreal wMm, bool markChanged) {
        res.widthMm = std::clamp(wMm, 0.15, 8.0);
        if (markChanged) res.applyWidth = true;
        previewState.widthMm = std::clamp(res.widthMm, 0.15, 6.0);
        preview->updatePen(previewState);
        sizeValLbl->setText(res.applyWidth
                                ? QString("%1 mm").arg(res.widthMm, 0, 'f', 2)
                                : QString("%1 mm (Unchanged)").arg(res.widthMm, 0, 'f', 2));
        sizeValLbl->setStyleSheet(res.applyWidth
                                      ? "font-size: 10.5px; font-weight: 700; color: #2563EB;"
                                      : "font-size: 10.5px; color: #94A3B8;");
    };

    QObject::connect(sizeSlider, &QSlider::valueChanged, &dlg, [&](int v) {
        updateWidthUi(v / 100.0, true);
    });

    auto* presetRow = new QHBoxLayout();
    presetRow->setSpacing(5);
    const qreal presets[] = {0.35, 0.65, 1.2, 2.5, 4.5};
    const char* presetLbls[] = {"0.35", "0.65", "1.2", "2.5", "4.5"};
    for (int i = 0; i < 5; ++i) {
        auto* pb = new QPushButton(presetLbls[i], &dlg);
        pb->setCursor(Qt::PointingHandCursor);
        pb->setFocusPolicy(Qt::NoFocus);
        pb->setStyleSheet(
            "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
            "border-radius: 6px; padding: 3px 6px; font-size: 11px; font-weight: 700; }"
            "QPushButton:hover { background: #EFF6FF; border-color: #2563EB; color: #1D4ED8; }");
        const qreal pw = presets[i];
        QObject::connect(pb, &QPushButton::clicked, &dlg, [&, pw]() {
            sizeSlider->setValue(qRound(pw * 100.0));
            updateWidthUi(pw, true);
        });
        presetRow->addWidget(pb, 1);
    }
    outer->addLayout(presetRow);

    // Bottom Cancel / Apply row
    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(6);
    auto* cancelBtn = new QPushButton("Cancel", &dlg);
    cancelBtn->setCursor(Qt::PointingHandCursor);
    cancelBtn->setStyleSheet(
        "QPushButton { background: #F1F5F9; color: #334155; border: 1px solid #CBD5E1; "
        "border-radius: 8px; padding: 6px 12px; font-size: 12px; font-weight: 600; }"
        "QPushButton:hover { background: #E2E8F0; }");
    auto* applyBtn = new QPushButton("Apply", &dlg);
    applyBtn->setCursor(Qt::PointingHandCursor);
    applyBtn->setDefault(true);
    applyBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; "
        "border-radius: 8px; padding: 6px 16px; font-size: 12px; font-weight: 700; }"
        "QPushButton:hover { background: #1D4ED8; }");
    QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(applyBtn, &QPushButton::clicked, &dlg, [&]() {
        res.accepted = true;
        dlg.accept();
    });
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(applyBtn);
    outer->addLayout(btnRow);

    refreshDots();
    dlg.adjustSize();

    // Anchor cleanly right near the floating selection bar button, clamped inside parent window!
    QPoint pos = anchorBtn ? anchorBtn->mapToGlobal(QPoint(0, anchorBtn->height() + 8)) : QPoint(100, 100);
    if (parentWindow) {
        const QPoint topLeft = parentWindow->mapToGlobal(QPoint(0, 0));
        const QRect bounds(topLeft, parentWindow->size());
        if (pos.y() + dlg.height() > bounds.bottom() - 10 && anchorBtn) {
            pos.setY(anchorBtn->mapToGlobal(QPoint(0, 0)).y() - dlg.height() - 8);
        }
        pos.setX(std::clamp(pos.x(), bounds.left() + 10, std::max(bounds.left() + 10, bounds.right() - dlg.width() - 10)));
        pos.setY(std::clamp(pos.y(), bounds.top() + 10, std::max(bounds.top() + 10, bounds.bottom() - dlg.height() - 10)));
    }
    dlg.move(pos);
    dlg.exec();
    return res;
}

bool askCustomPageSize(QWidget* parent, qreal curW, qreal curH, qreal& outW, qreal& outH) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Custom Paper Size (mm)");
    dialog.setMinimumWidth(300);

    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();

    auto* widthSpin = new QDoubleSpinBox(&dialog);
    widthSpin->setRange(50.0, 1000.0);
    widthSpin->setSuffix(" mm");
    widthSpin->setDecimals(1);
    widthSpin->setValue(curW);

    auto* heightSpin = new QDoubleSpinBox(&dialog);
    heightSpin->setRange(50.0, 1000.0);
    heightSpin->setSuffix(" mm");
    heightSpin->setDecimals(1);
    heightSpin->setValue(curH);

    form->addRow("Width:", widthSpin);
    form->addRow("Height:", heightSpin);
    layout->addLayout(form);

    auto* presetsRow = new QHBoxLayout();
    auto addPreset = [&](const QString& label, qreal w, qreal h) {
        auto* btn = new QPushButton(label, &dialog);
        QObject::connect(btn, &QPushButton::clicked, &dialog, [widthSpin, heightSpin, w, h]() {
            widthSpin->setValue(w);
            heightSpin->setValue(h);
        });
        presetsRow->addWidget(btn);
    };
    addPreset("A5", 148.0, 210.0);
    addPreset("A4 Wide", 297.0, 210.0);
    addPreset("Letter", 215.9, 279.4);
    addPreset("Square", 210.0, 210.0);
    layout->addLayout(presetsRow);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    outW = widthSpin->value();
    outH = heightSpin->value();
    return true;
}

} // namespace ToolDialogs
