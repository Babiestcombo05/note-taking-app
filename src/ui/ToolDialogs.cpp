#include "ui/ToolDialogs.h"
#include "ui/Icons.h"

#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace {
class PenPreviewWidget : public QWidget {
public:
    PenPreviewWidget(const QColor& color, qreal widthMm, QWidget* parent = nullptr)
        : QWidget(parent), m_color(color), m_widthMm(widthMm) {
        setFixedHeight(64);
    }

    void updatePen(const QColor& color, qreal widthMm) {
        m_color = color;
        m_widthMm = widthMm;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Qt::white);
        p.setPen(QPen(QColor("#E2E8F0"), 1.0));
        p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);

        constexpr qreal previewPpm = 4.5;
        const qreal w = width();
        const qreal h = height();
        QPainterPath path;
        path.moveTo(22.0, h * 0.62);
        path.cubicTo(w * 0.35, h * 0.10, w * 0.65, h * 0.90, w - 22.0, h * 0.38);

        p.setPen(QPen(m_color, std::max(0.8, m_widthMm * previewPpm),
                      Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }

private:
    QColor m_color;
    qreal m_widthMm;
};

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
                                QColor& colorInOut, qreal& widthMmInOut) {
    QDialog dlg(parentWindow);
    dlg.setWindowTitle("Pen Settings");
    dlg.setMinimumWidth(330);

    QColor tempColor = colorInOut;
    qreal tempWidth = widthMmInOut;
    PenDialogResult result = PenDialogResult::Cancelled;

    auto* layout = new QVBoxLayout(&dlg);
    auto* preview = new PenPreviewWidget(tempColor, tempWidth, &dlg);
    layout->addWidget(preview);

    layout->addWidget(new QLabel("Color:", &dlg));
    auto* colorRow = new QHBoxLayout();
    const QList<QColor> palette = {
        QColor("#1F2937"), QColor("#2563EB"), QColor("#DC2626"),
        QColor("#16A34A"), QColor("#7C3AED"), QColor("#EA580C"), QColor("#0891B2")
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
            preview->updatePen(tempColor, tempWidth);
        });
    }
    auto* customColBtn = new QPushButton("Custom…", &dlg);
    colorRow->addWidget(customColBtn);
    refreshDots();
    layout->addLayout(colorRow);

    QObject::connect(customColBtn, &QPushButton::clicked, &dlg, [&]() {
        const QColor chosen = QColorDialog::getColor(tempColor, &dlg, "Choose Pen Color");
        if (chosen.isValid()) {
            tempColor = chosen;
            refreshDots();
            preview->updatePen(tempColor, tempWidth);
        }
    });

    layout->addWidget(new QLabel("Size:", &dlg));
    auto* sliderRow = new QHBoxLayout();
    auto* slider = new QSlider(Qt::Horizontal, &dlg);
    slider->setRange(15, 400);
    slider->setValue(qRound(std::clamp(tempWidth, 0.15, 4.00) * 100.0));

    auto* spin = new QDoubleSpinBox(&dlg);
    spin->setRange(0.15, 4.00);
    spin->setSingleStep(0.05);
    spin->setDecimals(2);
    spin->setSuffix(" mm");
    spin->setValue(std::clamp(tempWidth, 0.15, 4.00));

    sliderRow->addWidget(slider, 1);
    sliderRow->addWidget(spin);
    layout->addLayout(sliderRow);

    QObject::connect(slider, &QSlider::valueChanged, &dlg, [&](int val) {
        tempWidth = val / 100.0;
        if (std::abs(spin->value() - tempWidth) > 0.001) {
            spin->setValue(tempWidth);
        }
        preview->updatePen(tempColor, tempWidth);
    });
    QObject::connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dlg, [&](double val) {
        tempWidth = val;
        const int sv = qRound(val * 100.0);
        if (slider->value() != sv) {
            slider->setValue(sv);
        }
        preview->updatePen(tempColor, tempWidth);
    });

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
        colorInOut = tempColor;
        widthMmInOut = tempWidth;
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
