#include "ui/Icons.h"

#include <QFont>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QRectF>

#include <cmath>

namespace Icons {

QString formatChipSize(qreal widthMm) {
    const qreal rounded = std::round(widthMm * 10.0) / 10.0;
    if (std::abs(rounded - std::round(rounded)) < 0.05) {
        return QString::number(qRound(rounded));
    }
    return QString::number(rounded, 'f', 1);
}

QString bindCodeLabel(int code) {
    if (code == -1) return "Eraser Signal";
    switch (static_cast<Qt::MouseButton>(code)) {
    case Qt::RightButton:   return "Right Button";
    case Qt::MiddleButton:  return "Middle Button";
    case Qt::BackButton:    return "Back Button";
    case Qt::ForwardButton: return "Forward Button";
    case Qt::NoButton:      return "Not Set";
    default:                return QString("Extra (%1)").arg(code);
    }
}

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

    const qreal lum = 0.299 * color.redF() + 0.587 * color.greenF() + 0.114 * color.blueF();
    const QColor fg = (lum > 0.72) ? QColor("#0F172A") : Qt::white;

    // Minimalist diagonal pen nib.
    p.save();
    p.translate(center.x(), center.y() - 5.5);
    p.rotate(-42.0);
    p.setPen(QPen(fg, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(fg);
    p.drawRoundedRect(QRectF(-2.2, -7.5, 4.4, 9.5), 1.0, 1.0);
    p.drawPolygon(QPolygonF{{-2.2, 2.0}, {2.2, 2.0}, {0.0, 6.2}});
    p.restore();

    QFont font = p.font();
    font.setPointSizeF(7.8);
    font.setWeight(QFont::Bold);
    p.setFont(font);
    p.setPen(fg);
    p.drawText(QRectF(0, 21.5, size, 15.0), Qt::AlignCenter, formatChipSize(widthMm));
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

} // namespace Icons
