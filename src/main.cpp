#include "Canvas.h"

#include <QAction>
#include <QApplication>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScroller>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {
struct PenPreset {
    QColor color;
    qreal widthMm;
};

// Formats a pen width cleanly for inside a round badge (e.g. 0.5, 0.7, 1.3, 2, 3).
QString formatChipSize(qreal widthMm) {
    const qreal rounded = std::round(widthMm * 10.0) / 10.0;
    if (std::abs(rounded - std::round(rounded)) < 0.05) {
        return QString::number(qRound(rounded));
    }
    return QString::number(rounded, 'f', 1);
}

// Aesthetic saved-pen badge: fully colored circle with a crisp white pen nib
// drawing and the rounded size number nestled cleanly underneath!
QIcon makePenBadgeIcon(const QColor& color, qreal widthMm, bool selected) {
    constexpr int size = 42;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QPointF center(size * 0.5, size * 0.5);
    if (selected) {
        // Sleek double selection ring around active pen badge.
        p.setPen(QPen(QColor("#0F172A"), 2.2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(center, 19.5, 19.5);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(center, 16.5, 16.5);
    } else {
        p.setPen(QPen(QColor(255, 255, 255, 220), 1.5));
        p.setBrush(color);
        p.drawEllipse(center, 17.5, 17.5);
    }

    // Contrast-aware foreground (white on dark/saturated pens, dark on very pale colors).
    const qreal lum = 0.299 * color.redF() + 0.587 * color.greenF() + 0.114 * color.blueF();
    const QColor fg = (lum > 0.72) ? QColor("#0F172A") : Qt::white;

    // Minimalist white pen body + nib tilted gently at the top-center.
    p.save();
    p.translate(center.x(), center.y() - 5.5);
    p.rotate(-42.0);
    p.setPen(QPen(fg, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(fg);
    // Barrel
    p.drawRoundedRect(QRectF(-2.2, -7.5, 4.4, 9.5), 1.0, 1.0);
    // Tip triangle
    QPolygonF tip{{-2.2, 2.0}, {2.2, 2.0}, {0.0, 6.2}};
    p.drawPolygon(tip);
    p.restore();

    // Crisp rounded size number below the pen drawing.
    QFont font = p.font();
    font.setPointSizeF(7.8);
    font.setWeight(QFont::Bold);
    p.setFont(font);
    p.setPen(fg);
    p.drawText(QRectF(0, 21.5, size, 15.0), Qt::AlignCenter, formatChipSize(widthMm));
    return QIcon(pm);
}

// Crisp vector gear icon (8 teeth) for the top-right Settings button.
QIcon makeGearIcon() {
    constexpr int size = 24;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.translate(size * 0.5, size * 0.5);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);

    for (int i = 0; i < 8; ++i) {
        p.save();
        p.rotate(i * 45.0);
        p.drawRoundedRect(QRectF(-1.6, -8.8, 3.2, 3.4), 0.9, 0.9);
        p.restore();
    }
    p.drawEllipse(QPointF(0, 0), 6.2, 6.2);
    p.setCompositionMode(QPainter::CompositionMode_Clear);
    p.drawEllipse(QPointF(0, 0), 2.8, 2.8);
    return QIcon(pm);
}

// Crisp vector expand/shrink icon (4 corners) for the top-right Full-Screen button.
QIcon makeFullscreenIcon(bool isFullScreen) {
    constexpr int size = 24;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

    if (isFullScreen) {
        p.drawPolyline(QPolygonF{{5, 9}, {9, 9}, {9, 5}});
        p.drawPolyline(QPolygonF{{19, 9}, {15, 9}, {15, 5}});
        p.drawPolyline(QPolygonF{{5, 15}, {9, 15}, {9, 19}});
        p.drawPolyline(QPolygonF{{19, 15}, {15, 15}, {15, 19}});
    } else {
        p.drawPolyline(QPolygonF{{5, 9}, {5, 5}, {9, 5}});
        p.drawPolyline(QPolygonF{{19, 9}, {19, 5}, {15, 5}});
        p.drawPolyline(QPolygonF{{5, 15}, {5, 19}, {9, 19}});
        p.drawPolyline(QPolygonF{{19, 15}, {19, 19}, {15, 19}});
    }
    return QIcon(pm);
}

QIcon makeColorDotIcon(const QColor& color, bool selected) {
    constexpr int size = 26;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (selected) {
        p.setPen(QPen(QColor("#111827"), 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(13, 13), 11.0, 11.0);
    }
    p.setPen(QPen(QColor(0, 0, 0, 45), 1.0));
    p.setBrush(color);
    p.drawEllipse(QPointF(13, 13), 8.0, 8.0);
    return QIcon(pm);
}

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
        const QColor stroke = isPartial ? QColor("#D97706") : QColor("#EF4444");
        const QColor fill = isPartial ? QColor(245, 158, 11, 45) : QColor(239, 68, 68, 40);
        p.setPen(QPen(stroke, 1.8));
        p.setBrush(fill);
        p.drawEllipse(QPointF(rect().center()), rPx, rPx);
    }

private:
    qreal m_radiusMm;
    EraserMode m_mode;
};

class ResizeWatcher : public QObject {
public:
    ResizeWatcher(std::function<void()> callback, QObject* parent = nullptr)
        : QObject(parent), m_callback(std::move(callback)) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Resize) {
            m_callback();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> m_callback;
};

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

QList<PenPreset> loadPenPresets(QSettings& settings) {
    QList<PenPreset> list;
    const QStringList raw = settings.value("pen/presets").toStringList();
    for (const QString& entry : raw) {
        const QStringList parts = entry.split('|');
        if (parts.size() == 2) {
            QColor c(parts[0]);
            bool ok = false;
            qreal w = parts[1].toDouble(&ok);
            if (c.isValid() && ok) {
                list.append(PenPreset{c, std::clamp(w, 0.15, 4.00)});
            }
        }
    }
    if (list.isEmpty()) {
        list = {
            {QColor("#1F2937"), 0.45}, // Charcoal 0.5
            {QColor("#2563EB"), 0.70}, // Blue 0.7
            {QColor("#DC2626"), 1.30}, // Red 1.3
        };
    }
    return list;
}

void savePenPresets(QSettings& settings, const QList<PenPreset>& list) {
    QStringList raw;
    for (const auto& p : list) {
        raw.append(QString("%1|%2").arg(p.color.name()).arg(p.widthMm, 0, 'f', 2));
    }
    settings.setValue("pen/presets", raw);
}

QFrame* makeDivider(bool vertical, QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFrameShape(vertical ? QFrame::HLine : QFrame::VLine);
    line->setStyleSheet("background: #CBD5E1; border: none;");
    if (vertical) {
        line->setFixedHeight(1);
    } else {
        line->setFixedWidth(1);
        line->setFixedHeight(22);
    }
    return line;
}

enum class BarEdge { Top = 0, Bottom = 1, Left = 2, Right = 3 };

QPoint dialogAnchorNear(QWidget* btn, const QSize& dlgSize, BarEdge edge, QWidget* parentWindow) {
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
} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);

    app.setStyleSheet(
        "QDialog, QMenu {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "}"
        "QDialog QLabel, QDialog QCheckBox, QDialog QRadioButton {"
        "  color: #0F172A;"
        "  font-size: 13px;"
        "}"
        "QDialog QPushButton {"
        "  background-color: #F1F5F9;"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 7px;"
        "  padding: 6px 12px;"
        "  font-size: 13px;"
        "}"
        "QDialog QPushButton:hover { background-color: #E2E8F0; }"
        "QDialog QPushButton#primaryBtn {"
        "  background-color: #2563EB;"
        "  color: #FFFFFF;"
        "  border-color: #2563EB;"
        "}"
        "QDialog QPushButton#primaryBtn:hover { background-color: #1D4ED8; }"
        "QDoubleSpinBox, QSpinBox {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #94A3B8;"
        "  border-radius: 5px;"
        "  padding: 4px 6px;"
        "  font-size: 13px;"
        "}"
        "QComboBox {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 6px;"
        "  padding: 6px 10px;"
        "  font-size: 13px;"
        "}"
        "QComboBox:hover { border-color: #94A3B8; }"
        "QComboBox::drop-down { border: none; width: 22px; }"
        "QComboBox QAbstractItemView {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #94A3B8;"
        "  selection-background-color: #2563EB;"
        "  selection-color: #FFFFFF;"
        "  padding: 4px;"
        "  outline: 0;"
        "}"
        "QMenu {"
        "  border: 1px solid #94A3B8;"
        "  border-radius: 6px;"
        "  padding: 5px;"
        "}"
        "QMenu::item {"
        "  padding: 7px 20px 7px 12px;"
        "  color: #0F172A;"
        "  font-size: 13px;"
        "  border-radius: 5px;"
        "}"
        "QMenu::item:selected { background-color: #2563EB; color: #FFFFFF; }");

    QSettings settings("NoteApp", "NoteApp");
    const qreal savedZoom = settings.value("view/savedZoom", 1.0).toDouble();
    const bool savedZoomLocked = settings.value("view/zoomLocked", false).toBool();
    const qreal savedPenWidth = settings.value("pen/widthMm", 0.65).toDouble();
    const QColor savedPenColor(settings.value("pen/color", "#1F2937").toString());
    const qreal savedEraserRadius = settings.value("eraser/radiusMm", 1.8).toDouble();
    EraserMode savedEraserMode =
        static_cast<EraserMode>(std::clamp(settings.value("eraser/mode", 0).toInt(), 0, 2));
    BarEdge currentEdge = static_cast<BarEdge>(std::clamp(settings.value("toolbar/edge", 0).toInt(), 0, 3));
    bool isMinimized = settings.value("toolbar/minimized", false).toBool();
    QList<PenPreset> penPresets = loadPenPresets(settings);
    int activeChipIndex = -1;

    QMainWindow window;
    window.setWindowTitle("NoteApp — Floating Pill & Lasso Select");
    window.resize(1140, 800);

    // Sibling container so floating pillBar & penStrip are NOT children of Canvas.
    // Crucial for stylus usability: when you tap a button/chip with the pen,
    // Qt bubbles ignored QTabletEvents to workspace (not Canvas!), so NO dot is
    // drawn underneath and Qt triggers a real button click every single time!
    auto* workspace = new QWidget(&window);
    window.setCentralWidget(workspace);

    auto* canvas = new Canvas(workspace);
    canvas->setZoom(savedZoom);
    canvas->setZoomLocked(savedZoomLocked);
    canvas->setPenColor(savedPenColor.isValid() ? savedPenColor : QColor("#1F2937"));
    canvas->setPenWidthMm(savedPenWidth);
    canvas->setEraserRadiusMm(savedEraserRadius);
    canvas->setEraserMode(savedEraserMode);
    canvas->setGeometry(workspace->rect());

    // =========================================================================
    // 1. FLOATING ROUNDED PILL TOOLBAR (sibling of canvas, zero blur shadow lag!)
    // =========================================================================
    auto* pillBar = new QFrame(workspace);
    pillBar->setObjectName("pillBar");
    pillBar->setStyleSheet(
        "QFrame#pillBar {"
        "  background-color: #FFFFFF;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 22px;"
        "}"
        "QPushButton {"
        "  background: transparent;"
        "  color: #0F172A;"
        "  border: 1px solid transparent;"
        "  border-radius: 15px;"
        "  padding: 6px 12px;"
        "  font-size: 13px;"
        "  font-weight: 500;"
        "}"
        "QPushButton:hover {"
        "  background: #F1F5F9;"
        "  border-color: #E2E8F0;"
        "}"
        "QPushButton:checked {"
        "  background: #1E293B;"
        "  color: #FFFFFF;"
        "  border-color: #1E293B;"
        "}"
        "QPushButton#settingsBtn:checked {"
        "  background: #2563EB;"
        "  color: #FFFFFF;"
        "  border-color: #2563EB;"
        "}"
        "QPushButton#miniToggleBtn {"
        "  background: #F1F5F9;"
        "  color: #334155;"
        "  border: 1px solid #E2E8F0;"
        "}"
        "QPushButton#miniToggleBtn:hover {"
        "  background: #E2E8F0;"
        "}");

    auto* pillLayout = new QBoxLayout(QBoxLayout::LeftToRight, pillBar);
    pillLayout->setSizeConstraint(QLayout::SetFixedSize);
    pillLayout->setContentsMargins(10, 6, 10, 6);
    pillLayout->setSpacing(5);

    auto* penBtn = new QPushButton("Pen", pillBar);
    auto* eraserBtn = new QPushButton("Eraser", pillBar);
    auto* lassoBtn = new QPushButton("Lasso", pillBar);
    lassoBtn->setToolTip("Draw a loop around strokes to select & move them (Delete removes selected)");
    for (auto* b : {penBtn, eraserBtn, lassoBtn}) {
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
    }
    penBtn->setChecked(true);
    auto* toolGroup = new QButtonGroup(&window);
    toolGroup->setExclusive(true);
    toolGroup->addButton(penBtn);
    toolGroup->addButton(eraserBtn);
    toolGroup->addButton(lassoBtn);

    pillLayout->addWidget(penBtn);
    pillLayout->addWidget(eraserBtn);
    pillLayout->addWidget(lassoBtn);

    auto* midDivider = makeDivider(false, pillBar);
    pillLayout->addWidget(midDivider);

    auto* miniToggleBtn = new QPushButton("Mini", pillBar);
    miniToggleBtn->setObjectName("miniToggleBtn");
    miniToggleBtn->setCursor(Qt::PointingHandCursor);
    miniToggleBtn->setFocusPolicy(Qt::NoFocus);
    miniToggleBtn->setToolTip("Minimize / Expand floating toolbar");
    pillLayout->addWidget(miniToggleBtn);

    // Top-right corner round buttons (Gear Settings + Full-Screen).
    // Siblings of Canvas so BOTH are 100% pen-clickable with zero dots underneath!
    const QString cornerBtnStyle =
        "QPushButton {"
        "  background-color: rgba(31, 41, 55, 175);"
        "  border: none;"
        "  border-radius: 18px;"
        "}"
        "QPushButton:hover {"
        "  background-color: rgba(31, 41, 55, 220);"
        "}"
        "QPushButton:checked {"
        "  background-color: #2563EB;"
        "}";

    auto* gearBtn = new QPushButton(workspace);
    gearBtn->setFixedSize(36, 36);
    gearBtn->setIconSize(QSize(20, 20));
    gearBtn->setIcon(makeGearIcon());
    gearBtn->setCheckable(true);
    gearBtn->setCursor(Qt::PointingHandCursor);
    gearBtn->setFocusPolicy(Qt::NoFocus);
    gearBtn->setToolTip("Open note settings panel");
    gearBtn->setStyleSheet(cornerBtnStyle);

    auto* fullscreenBtn = new QPushButton(workspace);
    fullscreenBtn->setFixedSize(36, 36);
    fullscreenBtn->setIconSize(QSize(20, 20));
    fullscreenBtn->setIcon(makeFullscreenIcon(true));
    fullscreenBtn->setCursor(Qt::PointingHandCursor);
    fullscreenBtn->setFocusPolicy(Qt::NoFocus);
    fullscreenBtn->setToolTip("Exit Full Screen (F11 / Esc)");
    fullscreenBtn->setStyleSheet(cornerBtnStyle);

    // =========================================================================
    // 2. FLOATING ROUND SAVED-PEN BADGES (separate vertical column on the LEFT!)
    //    Each badge is a crisp circle framed in its pen color holding the size.
    // =========================================================================
    auto* penStrip = new QWidget(workspace);
    penStrip->setStyleSheet("background: transparent;");
    auto* penStripLayout = new QVBoxLayout(penStrip);
    penStripLayout->setSizeConstraint(QLayout::SetFixedSize);
    penStripLayout->setContentsMargins(6, 6, 6, 6);
    penStripLayout->setSpacing(10);

    auto isMiniItem = [&](const QString& key, bool def) {
        return settings.value(QString("toolbar/mini_%1").arg(key), def).toBool();
    };

    auto repositionOverlays = [&]() {
        canvas->setGeometry(workspace->rect());
        pillBar->adjustSize();
        const int pw = pillBar->width();
        const int ph = pillBar->height();
        const int cw = workspace->width();
        const int ch = workspace->height();
        constexpr int edgeMargin = 14;

        switch (currentEdge) {
        case BarEdge::Bottom:
            pillBar->move((cw - pw) / 2, ch - ph - edgeMargin);
            break;
        case BarEdge::Left:
            pillBar->move(edgeMargin, (ch - ph) / 2);
            break;
        case BarEdge::Right:
            pillBar->move(cw - pw - edgeMargin, (ch - ph) / 2);
            break;
        case BarEdge::Top:
        default:
            pillBar->move((cw - pw) / 2, edgeMargin);
            break;
        }
        pillBar->raise();

        // Position saved-pen badges cleanly on the LEFT side of the page.
        penStrip->adjustSize();
        const int leftX = (currentEdge == BarEdge::Left) ? (edgeMargin + pw + 10) : edgeMargin;
        penStrip->move(leftX, (ch - penStrip->height()) / 2);
        penStrip->raise();

        // Position top-right corner buttons: [Gear] [FullScreen].
        fullscreenBtn->move(cw - fullscreenBtn->width() - 14, 14);
        gearBtn->move(fullscreenBtn->x() - gearBtn->width() - 8, 14);
        fullscreenBtn->raise();
        gearBtn->raise();
    };

    QList<QPushButton*> badgeButtons;
    auto refreshBadgeIcons = [&]() {
        for (int i = 0; i < badgeButtons.size() && i < penPresets.size(); ++i) {
            badgeButtons[i]->setIcon(
                makePenBadgeIcon(penPresets[i].color, penPresets[i].widthMm, i == activeChipIndex));
        }
    };

    std::function<void()> rebuildPenBadges;
    rebuildPenBadges = [&]() {
        badgeButtons.clear();
        while (QLayoutItem* item = penStripLayout->takeAt(0)) {
            if (QWidget* w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }

        for (int i = 0; i < penPresets.size(); ++i) {
            const PenPreset preset = penPresets[i];
            const bool selected = (i == activeChipIndex);

            auto* badge = new QPushButton(penStrip);
            badge->setFixedSize(44, 44);
            badge->setIconSize(QSize(42, 42));
            badge->setIcon(makePenBadgeIcon(preset.color, preset.widthMm, selected));
            badge->setCursor(Qt::PointingHandCursor);
            badge->setFocusPolicy(Qt::NoFocus);
            badge->setToolTip(QString("Color %1 • %2 mm\n(Right-click to remove)")
                                  .arg(preset.color.name())
                                  .arg(preset.widthMm, 0, 'f', 2));
            badge->setStyleSheet(
                "QPushButton { background: transparent; border: none; padding: 0px; }");

            badge->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(badge, &QPushButton::clicked, canvas, [&, i, preset]() {
                activeChipIndex = i;
                canvas->setPenColor(preset.color);
                canvas->setPenWidthMm(preset.widthMm);
                canvas->setToolMode(ToolMode::Pen);
                penBtn->setChecked(true);
                settings.setValue("pen/color", preset.color.name());
                settings.setValue("pen/widthMm", preset.widthMm);
                // Update icons in-place (never delete/recreate buttons -> ZERO movement!).
                refreshBadgeIcons();
            });
            QObject::connect(badge, &QPushButton::customContextMenuRequested, badge, [&, badge, i](const QPoint& pos) {
                QMenu menu(badge);
                QAction* removeAct = menu.addAction("Remove Pen");
                if (menu.exec(badge->mapToGlobal(pos)) == removeAct) {
                    penPresets.removeAt(i);
                    if (activeChipIndex == i) {
                        activeChipIndex = -1;
                    } else if (activeChipIndex > i) {
                        --activeChipIndex;
                    }
                    savePenPresets(settings, penPresets);
                    rebuildPenBadges();
                }
            });

            badgeButtons.append(badge);
            penStripLayout->addWidget(badge, 0, Qt::AlignHCenter);
        }

        const bool showStrip = !penPresets.isEmpty() && (!isMinimized || isMiniItem("chips", true));
        penStrip->setVisible(showStrip);
        penStripLayout->activate();
        repositionOverlays();
    };

    auto applyPillLayout = [&]() {
        const bool vertical = (currentEdge == BarEdge::Left || currentEdge == BarEdge::Right);
        pillLayout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);

        midDivider->setFrameShape(vertical ? QFrame::HLine : QFrame::VLine);
        if (vertical) {
            midDivider->setMinimumSize(22, 1);
            midDivider->setMaximumSize(16777215, 1);
        } else {
            midDivider->setMinimumSize(1, 22);
            midDivider->setMaximumSize(1, 16777215);
        }

        penBtn->setVisible(!isMinimized || isMiniItem("pen", true));
        eraserBtn->setVisible(!isMinimized || isMiniItem("eraser", true));
        lassoBtn->setVisible(!isMinimized || isMiniItem("lasso", true));
        const bool anyToolVisible = penBtn->isVisible() || eraserBtn->isVisible() || lassoBtn->isVisible();
        midDivider->setVisible(anyToolVisible);
        miniToggleBtn->setText(isMinimized ? "Expand" : "Mini");

        const bool showStrip = !penPresets.isEmpty() && (!isMinimized || isMiniItem("chips", true));
        penStrip->setVisible(showStrip);

        pillBar->adjustSize();
        repositionOverlays();
    };

    rebuildPenBadges();
    applyPillLayout();
    workspace->installEventFilter(new ResizeWatcher(repositionOverlays, workspace));

    // Keep toolbar button highlight synced when toggling tools via a stylus barrel button!
    QObject::connect(canvas, &Canvas::toolModeChanged, &window, [penBtn, eraserBtn, lassoBtn](ToolMode mode) {
        switch (mode) {
        case ToolMode::Pen:    penBtn->setChecked(true); break;
        case ToolMode::Eraser: eraserBtn->setChecked(true); break;
        case ToolMode::Lasso:  lassoBtn->setChecked(true); break;
        }
    });

    // --- PEN BUTTON: opens Pen Settings popup (Color + Size + Save Pen Circle) ---
    QObject::connect(penBtn, &QPushButton::clicked, &window, [&]() {
        canvas->setToolMode(ToolMode::Pen);
        penBtn->setChecked(true);

        QDialog dlg(&window);
        dlg.setWindowTitle("Pen Settings");
        dlg.setMinimumWidth(330);

        QColor tempColor = canvas->penColor();
        qreal tempWidth = canvas->penWidthMm();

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
                swatchBtns[i]->setIcon(makeColorDotIcon(palette[i], palette[i] == tempColor));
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
            penPresets.append(PenPreset{tempColor, tempWidth});
            savePenPresets(settings, penPresets);
            activeChipIndex = penPresets.size() - 1;
            canvas->setPenColor(tempColor);
            canvas->setPenWidthMm(tempWidth);
            settings.setValue("pen/color", tempColor.name());
            settings.setValue("pen/widthMm", tempWidth);
            rebuildPenBadges();
            dlg.accept();
        });
        QObject::connect(applyBtn, &QPushButton::clicked, &dlg, [&]() {
            canvas->setPenColor(tempColor);
            canvas->setPenWidthMm(tempWidth);
            settings.setValue("pen/color", tempColor.name());
            settings.setValue("pen/widthMm", tempWidth);
            activeChipIndex = -1;
            for (int i = 0; i < penPresets.size(); ++i) {
                if (penPresets[i].color == tempColor &&
                    std::abs(penPresets[i].widthMm - tempWidth) < 0.02) {
                    activeChipIndex = i;
                    break;
                }
            }
            refreshBadgeIcons();
            dlg.accept();
        });

        dlg.adjustSize();
        dlg.move(dialogAnchorNear(penBtn, dlg.size(), currentEdge, &window));
        dlg.exec();
    });

    // --- ERASER BUTTON: opens Eraser Settings with Stroke / Partial / Eraser Lasso + Size ---
    QObject::connect(eraserBtn, &QPushButton::clicked, &window, [&]() {
        canvas->setToolMode(ToolMode::Eraser);
        eraserBtn->setChecked(true);

        QDialog dlg(&window);
        dlg.setWindowTitle("Eraser Settings");
        dlg.setMinimumWidth(300);

        EraserMode tempMode = canvas->eraserMode();
        qreal tempRadius = canvas->eraserRadiusMm();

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

        QObject::connect(applyBtn, &QPushButton::clicked, &dlg, [&]() {
            canvas->setEraserMode(tempMode);
            canvas->setEraserRadiusMm(tempRadius);
            settings.setValue("eraser/mode", static_cast<int>(tempMode));
            settings.setValue("eraser/radiusMm", tempRadius);
            dlg.accept();
        });

        dlg.adjustSize();
        dlg.move(dialogAnchorNear(eraserBtn, dlg.size(), currentEdge, &window));
        dlg.exec();
    });

    // --- LASSO BUTTON: true Select & Move tool (separate from Eraser Lasso!) ---
    QObject::connect(lassoBtn, &QPushButton::clicked, canvas, [canvas]() {
        canvas->setToolMode(ToolMode::Lasso);
    });

    // =========================================================================
    // 3. RIGHT-SIDE SETTINGS DRAWER (QDockWidget, smoothly scrollable!)
    // =========================================================================
    auto* settingsDock = new QDockWidget("Note Settings", &window);
    settingsDock->setAllowedAreas(Qt::RightDockWidgetArea);
    settingsDock->setFeatures(QDockWidget::DockWidgetClosable);
    settingsDock->setFixedWidth(260);
    settingsDock->setStyleSheet(
        "QDockWidget {"
        "  background: #F8FAFC;"
        "  color: #0F172A;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "}"
        "QDockWidget::title {"
        "  background: #F1F5F9;"
        "  color: #0F172A;"
        "  padding: 10px 12px;"
        "  border-bottom: 1px solid #CBD5E1;"
        "  border-left: 1px solid #CBD5E1;"
        "}");

    auto* scroll = new QScrollArea(settingsDock);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setStyleSheet(
        "QScrollArea { background: #F8FAFC; border-left: 1px solid #CBD5E1; }"
        "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }"
        "QScrollBar::handle:vertical { background: #CBD5E1; border-radius: 4px; min-height: 28px; }"
        "QScrollBar::handle:vertical:hover { background: #94A3B8; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }");
    // Enable smooth kinetic finger/stylus drag scrolling on the Settings drawer!
    QScroller::grabGesture(scroll->viewport(), QScroller::LeftMouseButtonGesture);

    auto* drawerContent = new QWidget(scroll);
    drawerContent->setStyleSheet(
        "QWidget { background: #F8FAFC; color: #0F172A; }"
        "QLabel#secHeader {"
        "  color: #64748B;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "  letter-spacing: 0.5px;"
        "  padding-top: 8px;"
        "}"
        "QLabel { font-size: 13px; color: #334155; }"
        "QPushButton {"
        "  background: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 6px;"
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

    auto* drawerLayout = new QVBoxLayout(drawerContent);
    drawerLayout->setContentsMargins(14, 12, 14, 16);
    drawerLayout->setSpacing(8);

    auto addHeader = [&](const QString& text) {
        auto* lbl = new QLabel(text, drawerContent);
        lbl->setObjectName("secHeader");
        drawerLayout->addWidget(lbl);
    };

    // PAGE
    addHeader("PAGE");
    drawerLayout->addWidget(new QLabel("Paper Mode:", drawerContent));
    auto* paperModeBox = new QComboBox(drawerContent);
    paperModeBox->addItem("A4 (210×297 mm)");
    paperModeBox->addItem("Custom…");
    paperModeBox->addItem("Infinite (↓ ← →)");
    paperModeBox->addItem("Infinite Canvas");
    drawerLayout->addWidget(paperModeBox);

    int lastPaperIndex = 0;
    QObject::connect(paperModeBox, &QComboBox::activated, &window,
                     [canvas, paperModeBox, &window, &lastPaperIndex](int idx) {
        if (idx == 0) {
            canvas->setPaperMode(PaperMode::A4);
            lastPaperIndex = 0;
        } else if (idx == 1) {
            qreal newW = canvas->pageWidthMm();
            qreal newH = canvas->pageHeightMm();
            if (askCustomPageSize(&window, newW, newH, newW, newH)) {
                canvas->setCustomPageSizeMm(newW, newH);
                lastPaperIndex = 1;
            } else {
                paperModeBox->setCurrentIndex(lastPaperIndex);
            }
        } else if (idx == 2) {
            canvas->setPaperMode(PaperMode::HalfInfinite);
            lastPaperIndex = 2;
        } else if (idx == 3) {
            canvas->setPaperMode(PaperMode::Infinite);
            lastPaperIndex = 3;
        }
    });

    drawerLayout->addWidget(new QLabel("Pattern:", drawerContent));
    auto* patternBox = new QComboBox(drawerContent);
    patternBox->addItem("Lined");
    patternBox->addItem("Grid");
    patternBox->addItem("Dotted");
    patternBox->addItem("Blank");
    drawerLayout->addWidget(patternBox);

    QObject::connect(patternBox, &QComboBox::activated, canvas, [canvas](int idx) {
        switch (idx) {
        case 0: canvas->setPaperPattern(PaperPattern::Lined); break;
        case 1: canvas->setPaperPattern(PaperPattern::Grid); break;
        case 2: canvas->setPaperPattern(PaperPattern::Dotted); break;
        case 3: canvas->setPaperPattern(PaperPattern::Blank); break;
        default: break;
        }
    });

    // ZOOM
    addHeader("ZOOM");
    auto* lockZoomBtn = new QPushButton(drawerContent);
    lockZoomBtn->setObjectName("lockBtn");
    lockZoomBtn->setCheckable(true);
    lockZoomBtn->setChecked(savedZoomLocked);
    auto updateLockButtonLabel = [lockZoomBtn, canvas]() {
        const int pct = qRound(canvas->zoom() * 100.0);
        lockZoomBtn->setText(canvas->isZoomLocked()
                                 ? QString("Locked at %1%").arg(pct)
                                 : QString("Lock Zoom (%1%)").arg(pct));
    };
    updateLockButtonLabel();
    drawerLayout->addWidget(lockZoomBtn);

    QObject::connect(lockZoomBtn, &QPushButton::toggled, canvas,
                     [canvas, &settings, updateLockButtonLabel](bool checked) {
        canvas->setZoomLocked(checked);
        settings.setValue("view/zoomLocked", checked);
        updateLockButtonLabel();
    });
    QObject::connect(canvas, &Canvas::zoomChanged, &window, [updateLockButtonLabel](qreal) {
        updateLockButtonLabel();
    });

    auto* saveZoomBtn = new QPushButton("Save Current Zoom", drawerContent);
    drawerLayout->addWidget(saveZoomBtn);
    QObject::connect(saveZoomBtn, &QPushButton::clicked, &window, [canvas, saveZoomBtn, &settings]() {
        const qreal z = canvas->zoom();
        settings.setValue("view/savedZoom", z);
        saveZoomBtn->setText(QString("Saved %1%").arg(qRound(z * 100.0)));
        QTimer::singleShot(1200, saveZoomBtn, [saveZoomBtn]() {
            saveZoomBtn->setText("Save Current Zoom");
        });
    });

    // TOOLBAR
    addHeader("TOOLBAR");
    drawerLayout->addWidget(new QLabel("Position:", drawerContent));
    auto* posBox = new QComboBox(drawerContent);
    posBox->addItem("Top",    0);
    posBox->addItem("Bottom", 1);
    posBox->addItem("Left",   2);
    posBox->addItem("Right",  3);
    posBox->setCurrentIndex(static_cast<int>(currentEdge));
    drawerLayout->addWidget(posBox);

    QObject::connect(posBox, &QComboBox::activated, &window, [&, posBox](int idx) {
        currentEdge = static_cast<BarEdge>(std::clamp(idx, 0, 3));
        settings.setValue("toolbar/edge", idx);
        applyPillLayout();
    });

    drawerLayout->addWidget(new QLabel("Keep in Mini Bar:", drawerContent));
    struct MiniOption { const char* key; const char* label; bool def; };
    const QList<MiniOption> miniOptions = {
        {"chips",  "Saved Pen Badges", true},
        {"pen",    "Pen",              true},
        {"eraser", "Eraser",           true},
        {"lasso",  "Lasso (Select)",   true},
    };
    for (const auto& opt : miniOptions) {
        auto* cb = new QCheckBox(opt.label, drawerContent);
        cb->setChecked(isMiniItem(opt.key, opt.def));
        const QString key = opt.key;
        QObject::connect(cb, &QCheckBox::toggled, &window, [&, key](bool checked) {
            settings.setValue(QString("toolbar/mini_%1").arg(key), checked);
            applyPillLayout();
        });
        drawerLayout->addWidget(cb);
    }

    // --- STYLUS BUTTONS (brand-agnostic: works on Lenovo, HP, Surface, Dell, Wacom, etc.) ---
    addHeader("STYLUS BUTTONS");

    auto bindCodeLabel = [](int code) -> QString {
        if (code == -1) return "Eraser Signal";
        switch (static_cast<Qt::MouseButton>(code)) {
        case Qt::RightButton:   return "Right Button";
        case Qt::MiddleButton:  return "Middle Button";
        case Qt::BackButton:    return "Back Button";
        case Qt::ForwardButton: return "Forward Button";
        case Qt::NoButton:      return "Not Set";
        default:                return QString("Extra (%1)").arg(code);
        }
    };

    // Toggle vs Hold mode for stylus barrel buttons (default: single press toggles!).
    const bool savedToggleMode = settings.value("stylus/toggleMode", true).toBool();
    canvas->setPenButtonToggleMode(savedToggleMode);
    auto* toggleModeCb = new QCheckBox("Single press toggles tool", drawerContent);
    toggleModeCb->setToolTip("Checked: tap button once to switch tool, tap again to return to Pen.\nUnchecked: hold button while touching screen.");
    toggleModeCb->setChecked(savedToggleMode);
    drawerLayout->addWidget(toggleModeCb);
    QObject::connect(toggleModeCb, &QCheckBox::toggled, &window, [canvas, &settings](bool on) {
        canvas->setPenButtonToggleMode(on);
        settings.setValue("stylus/toggleMode", on);
    });

    auto loadAndApplyBinding = [&](int slot, int defCode, PenButtonAction defAction,
                                   int& outCode, PenButtonAction& outAction) {
        const QString prefix = QString("stylus/btn%1").arg(slot + 1);
        outCode = settings.value(prefix + "_code", defCode).toInt();
        outAction = static_cast<PenButtonAction>(
            std::clamp(settings.value(prefix + "_action", static_cast<int>(defAction)).toInt(), 0, 5));
        canvas->setPenButtonBinding(slot, outCode, outAction);
    };

    int btnCodes[3];
    PenButtonAction btnActions[3];
    loadAndApplyBinding(0, static_cast<int>(Qt::RightButton),  PenButtonAction::Eraser,      btnCodes[0], btnActions[0]);
    loadAndApplyBinding(1, static_cast<int>(Qt::MiddleButton), PenButtonAction::LassoSelect, btnCodes[1], btnActions[1]);
    loadAndApplyBinding(2, -1,                                 PenButtonAction::Eraser,      btnCodes[2], btnActions[2]);

    QPushButton* detectBtns[2] = {nullptr, nullptr};
    QLabel* bindLabels[2] = {nullptr, nullptr};

    auto populateActionBox = [](QComboBox* box, PenButtonAction current) {
        box->addItem("None",              static_cast<int>(PenButtonAction::None));
        box->addItem("Eraser",            static_cast<int>(PenButtonAction::Eraser));
        box->addItem("Lasso (Select)",    static_cast<int>(PenButtonAction::LassoSelect));
        box->addItem("Pan Canvas",        static_cast<int>(PenButtonAction::Pan));
        box->addItem("Open Pen Menu",     static_cast<int>(PenButtonAction::OpenPenPopup));
        box->addItem("Open Eraser Menu",  static_cast<int>(PenButtonAction::OpenEraserPopup));
        for (int i = 0; i < box->count(); ++i) {
            if (box->itemData(i).toInt() == static_cast<int>(current)) {
                box->setCurrentIndex(i);
                break;
            }
        }
    };

    for (int i = 0; i < 2; ++i) {
        auto* headerRow = new QHBoxLayout();
        headerRow->addWidget(new QLabel(QString("Button %1:").arg(i + 1), drawerContent));
        auto* detBtn = new QPushButton("Detect", drawerContent);
        detBtn->setToolTip("Click, then press that button on your pen over the canvas");
        detBtn->setFixedHeight(26);
        detectBtns[i] = detBtn;
        headerRow->addWidget(detBtn);
        drawerLayout->addLayout(headerRow);

        auto* infoLbl = new QLabel(QString("Signal: %1").arg(bindCodeLabel(btnCodes[i])), drawerContent);
        infoLbl->setStyleSheet("color: #64748B; font-size: 11px;");
        bindLabels[i] = infoLbl;
        drawerLayout->addWidget(infoLbl);

        auto* actionBox = new QComboBox(drawerContent);
        populateActionBox(actionBox, btnActions[i]);
        drawerLayout->addWidget(actionBox);

        QObject::connect(actionBox, &QComboBox::activated, &window, [&, i, actionBox](int idx) {
            btnActions[i] = static_cast<PenButtonAction>(actionBox->itemData(idx).toInt());
            settings.setValue(QString("stylus/btn%1_action").arg(i + 1), static_cast<int>(btnActions[i]));
            canvas->setPenButtonBinding(i, btnCodes[i], btnActions[i]);
        });

        QObject::connect(detBtn, &QPushButton::clicked, &window, [&, i]() {
            canvas->startDetectPenButton(i + 1);
            detectBtns[i]->setText("Press pen…");
            detectBtns[1 - i]->setText("Detect");
        });
    }

    drawerLayout->addWidget(new QLabel("Tail / Inverted Eraser:", drawerContent));
    auto* tailBox = new QComboBox(drawerContent);
    populateActionBox(tailBox, btnActions[2]);
    drawerLayout->addWidget(tailBox);
    QObject::connect(tailBox, &QComboBox::activated, &window, [&, tailBox](int idx) {
        btnActions[2] = static_cast<PenButtonAction>(tailBox->itemData(idx).toInt());
        settings.setValue("stylus/btn3_action", static_cast<int>(btnActions[2]));
        canvas->setPenButtonBinding(2, btnCodes[2], btnActions[2]);
    });

    QObject::connect(canvas, &Canvas::penButtonDetected, &window,
                     [&](int slot, int bindCode, const QString& label) {
        const int idx = slot - 1;
        if (idx >= 0 && idx < 2) {
            btnCodes[idx] = bindCode;
            settings.setValue(QString("stylus/btn%1_code").arg(slot), bindCode);
            canvas->setPenButtonBinding(idx, btnCodes[idx], btnActions[idx]);
            bindLabels[idx]->setText(QString("Signal: %1").arg(label));
            detectBtns[idx]->setText("Detect");
        }
    });

    QObject::connect(canvas, &Canvas::penPopupRequested, penBtn, &QPushButton::click);
    QObject::connect(canvas, &Canvas::eraserPopupRequested, eraserBtn, &QPushButton::click);

    drawerLayout->addStretch(1);
    scroll->setWidget(drawerContent);
    settingsDock->setWidget(scroll);
    window.addDockWidget(Qt::RightDockWidgetArea, settingsDock);
    settingsDock->hide();

    QObject::connect(gearBtn, &QPushButton::clicked, &window, [&](bool checked) {
        window.setUpdatesEnabled(false);
        settingsDock->setVisible(checked);
        if (window.layout()) {
            window.layout()->activate();
        }
        window.setUpdatesEnabled(true);
        if (window.isVisible()) {
            window.update();
            canvas->repaint();
        }
    });
    QObject::connect(settingsDock, &QDockWidget::visibilityChanged, &window, [gearBtn](bool vis) {
        gearBtn->setChecked(vis);
    });

    QObject::connect(miniToggleBtn, &QPushButton::clicked, &window, [&]() {
        isMinimized = !isMinimized;
        settings.setValue("toolbar/minimized", isMinimized);
        applyPillLayout();
    });

    // --- Full-screen toggle (F11, Esc, and floating top-right button) ---
    auto setFullScreen = [&window, fullscreenBtn](bool full) {
        if (full) {
            window.showFullScreen();
        } else {
            window.showNormal();
        }
        fullscreenBtn->setIcon(makeFullscreenIcon(full));
        fullscreenBtn->setToolTip(full ? "Exit Full Screen (F11 / Esc)" : "Enter Full Screen (F11)");
    };

    QObject::connect(fullscreenBtn, &QPushButton::clicked, &window, [&window, setFullScreen]() {
        setFullScreen(!window.isFullScreen());
    });

    auto* toggleFullscreen = new QShortcut(QKeySequence(Qt::Key_F11), &window);
    QObject::connect(toggleFullscreen, &QShortcut::activated, &window, [&window, setFullScreen]() {
        setFullScreen(!window.isFullScreen());
    });

    auto* exitFullscreen = new QShortcut(QKeySequence(Qt::Key_Escape), &window);
    QObject::connect(exitFullscreen, &QShortcut::activated, &window, [&window, setFullScreen]() {
        if (window.isFullScreen()) {
            setFullScreen(false);
        }
    });

    setFullScreen(true);
    return app.exec();
}
