#include "ui/Icons.h"

#include <QFont>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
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

QIcon makeMarkerBadgeIcon(const QColor& color, qreal widthMm, bool selected) {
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
    const QColor fg = (lum > 0.68) ? QColor("#0F172A") : Qt::white;

    // Minimalist angled chisel highlighter nib (distinct from pointed pen nib).
    p.save();
    p.translate(center.x(), center.y() - 5.5);
    p.rotate(-35.0);
    p.setPen(QPen(fg, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(fg);
    p.drawRoundedRect(QRectF(-3.4, -6.8, 6.8, 8.2), 1.2, 1.2);
    p.drawPolygon(QPolygonF{{-3.0, 1.4}, {3.0, 1.4}, {2.2, 5.2}, {-2.2, 4.0}});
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

QIcon makePenToolIcon(const QColor& inkColor) {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 32.0, size / 32.0);

    // Metallic tapered tip cone.
    QLinearGradient coneGrad(12.0, 7.0, 20.0, 7.0);
    coneGrad.setColorAt(0.0, QColor("#CBD5E1"));
    coneGrad.setColorAt(0.4, QColor("#F8FAFC"));
    coneGrad.setColorAt(1.0, QColor("#94A3B8"));
    p.setPen(QPen(QColor("#475569"), 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(coneGrad);
    p.drawPolygon(QPolygonF{{16.0, 2.5}, {11.4, 11.5}, {20.6, 11.5}});

    // Ink-colored nib tip.
    p.setPen(Qt::NoPen);
    p.setBrush(inkColor);
    p.drawPolygon(QPolygonF{{16.0, 2.5}, {14.1, 6.3}, {17.9, 6.3}});

    // Cylindrical 3D-shaded dark slate barrel.
    QLinearGradient bodyGrad(11.0, 12.0, 21.0, 12.0);
    bodyGrad.setColorAt(0.0, QColor("#1E293B"));
    bodyGrad.setColorAt(0.32, QColor("#475569"));
    bodyGrad.setColorAt(0.68, QColor("#334155"));
    bodyGrad.setColorAt(1.0, QColor("#0F172A"));
    p.setBrush(bodyGrad);
    p.drawRoundedRect(QRectF(11.2, 11.5, 9.6, 17.0), 2.2, 2.2);

    // Silver collar ring.
    p.setBrush(QColor("#E2E8F0"));
    p.drawRect(QRectF(11.2, 11.5, 9.6, 1.8));

    // Dynamic ink-colored shaded accent band.
    QLinearGradient accentGrad(11.0, 15.0, 21.0, 15.0);
    accentGrad.setColorAt(0.0, inkColor.darker(120));
    accentGrad.setColorAt(0.45, inkColor.lighter(135));
    accentGrad.setColorAt(1.0, inkColor.darker(130));
    p.setBrush(accentGrad);
    p.drawRect(QRectF(11.2, 15.2, 9.6, 3.2));

    // Subtle specular highlight streak.
    p.setBrush(QColor(255, 255, 255, 56));
    p.drawRoundedRect(QRectF(13.4, 12.5, 1.2, 14.5), 0.6, 0.6);

    return QIcon(pm);
}

QIcon makeMarkerToolIcon(const QColor& markerColor) {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 32.0, size / 32.0);

    // Chisel highlighter tip (angled top bevel).
    QLinearGradient tipGrad(12.0, 4.0, 20.0, 8.0);
    tipGrad.setColorAt(0.0, markerColor.lighter(125));
    tipGrad.setColorAt(0.6, markerColor);
    tipGrad.setColorAt(1.0, markerColor.darker(120));
    p.setPen(QPen(markerColor.darker(150), 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(tipGrad);
    p.drawPolygon(QPolygonF{{13.0, 5.2}, {19.0, 2.8}, {19.4, 9.0}, {12.6, 9.0}});

    // Tapered metallic shoulder.
    QLinearGradient neckGrad(10.0, 10.0, 22.0, 10.0);
    neckGrad.setColorAt(0.0, QColor("#CBD5E1"));
    neckGrad.setColorAt(0.4, QColor("#FFFFFF"));
    neckGrad.setColorAt(1.0, QColor("#94A3B8"));
    p.setPen(QPen(QColor("#64748B"), 0.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(neckGrad);
    p.drawPolygon(QPolygonF{{11.8, 9.0}, {20.2, 9.0}, {22.0, 13.4}, {10.0, 13.4}});

    // Broad cylindrical 3D-shaded marker barrel.
    QLinearGradient bodyGrad(10.0, 18.0, 22.0, 18.0);
    bodyGrad.setColorAt(0.0, QColor("#E2E8F0"));
    bodyGrad.setColorAt(0.32, QColor("#FFFFFF"));
    bodyGrad.setColorAt(0.75, QColor("#F1F5F9"));
    bodyGrad.setColorAt(1.0, QColor("#CBD5E1"));
    p.setPen(QPen(QColor("#64748B"), 0.9));
    p.setBrush(bodyGrad);
    p.drawRoundedRect(QRectF(9.8, 13.4, 12.4, 15.2), 2.2, 2.2);

    // Vivid colored marker wrap band.
    QLinearGradient bandGrad(10.0, 18.0, 22.0, 18.0);
    bandGrad.setColorAt(0.0, markerColor.darker(112));
    bandGrad.setColorAt(0.4, markerColor.lighter(120));
    bandGrad.setColorAt(1.0, markerColor.darker(122));
    p.setPen(Qt::NoPen);
    p.setBrush(bandGrad);
    p.drawRect(QRectF(10.2, 16.4, 11.6, 7.6));

    // Specular highlight streak.
    p.setBrush(QColor(255, 255, 255, 110));
    p.drawRoundedRect(QRectF(12.2, 14.4, 1.5, 13.0), 0.7, 0.7);

    return QIcon(pm);
}

QIcon makeEraserToolIcon() {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 32.0, size / 32.0);

    // Soft 3D-shaded pink rubber top.
    QLinearGradient pinkGrad(9.0, 7.0, 23.0, 7.0);
    pinkGrad.setColorAt(0.0, QColor("#EC4899"));
    pinkGrad.setColorAt(0.35, QColor("#F9A8D4"));
    pinkGrad.setColorAt(0.75, QColor("#F472B6"));
    pinkGrad.setColorAt(1.0, QColor("#DB2777"));
    p.setPen(QPen(QColor("#BE185D"), 0.9));
    p.setBrush(pinkGrad);
    p.drawRoundedRect(QRectF(9.2, 3.5, 13.6, 10.2), 3.4, 3.4);

    // Top-left rubber highlight.
    p.setPen(QPen(QColor(255, 255, 255, 165), 1.3, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(12.2, 5.4), QPointF(14.4, 5.4));

    // White shaded paper sleeve.
    QLinearGradient sleeveGrad(9.0, 20.0, 23.0, 20.0);
    sleeveGrad.setColorAt(0.0, QColor("#E2E8F0"));
    sleeveGrad.setColorAt(0.35, QColor("#FFFFFF"));
    sleeveGrad.setColorAt(0.85, QColor("#F1F5F9"));
    sleeveGrad.setColorAt(1.0, QColor("#CBD5E1"));
    p.setPen(QPen(QColor("#64748B"), 0.9));
    p.setBrush(sleeveGrad);
    p.drawRoundedRect(QRectF(9.2, 13.2, 13.6, 15.0), 2.0, 2.0);

    // Metallic silver band.
    QLinearGradient bandGrad(9.0, 13.0, 23.0, 13.0);
    bandGrad.setColorAt(0.0, QColor("#94A3B8"));
    bandGrad.setColorAt(0.4, QColor("#F8FAFC"));
    bandGrad.setColorAt(1.0, QColor("#64748B"));
    p.setPen(Qt::NoPen);
    p.setBrush(bandGrad);
    p.drawRect(QRectF(9.2, 12.2, 13.6, 2.8));

    // Subtle sleeve label lines.
    p.setPen(QPen(QColor("#94A3B8"), 1.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(12.2, 19.2), QPointF(19.8, 19.2));
    p.setPen(QPen(QColor("#CBD5E1"), 1.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(13.4, 22.4), QPointF(18.6, 22.4));

    return QIcon(pm);
}

QIcon makeLassoToolIcon() {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 32.0, size / 32.0);

    // Soft translucent selection glow fill.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(59, 130, 246, 26));
    p.drawEllipse(QPointF(16.0, 13.5), 10.2, 7.4);

    // Outer dashed blue lasso loop.
    QPen outerDash(QColor("#2563EB"), 2.2, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
    outerDash.setDashPattern({2.0, 1.5});
    p.setPen(outerDash);
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(16.0, 13.5), 10.2, 7.4);

    // Inner highlight dash ring.
    QPen innerDash(QColor("#93C5FD"), 0.9, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
    innerDash.setDashPattern({2.8, 5.2});
    p.setPen(innerDash);
    p.drawEllipse(QPointF(16.0, 13.5), 8.3, 5.5);

    // Trailing glossy rope tail.
    QPainterPath tail;
    tail.moveTo(12.2, 22.8);
    tail.cubicTo(11.8, 26.2, 15.3, 28.4, 19.6, 27.2);
    p.setPen(QPen(QColor("#1D4ED8"), 2.3, Qt::SolidLine, Qt::RoundCap));
    p.drawPath(tail);
    p.setPen(QPen(QColor(147, 197, 253, 180), 0.8, Qt::SolidLine, Qt::RoundCap));
    p.drawPath(tail);

    // White-rimmed knot clasp.
    p.setPen(QPen(Qt::white, 1.1));
    p.setBrush(QColor("#1D4ED8"));
    p.drawEllipse(QPointF(12.2, 20.4), 2.7, 2.7);

    return QIcon(pm);
}

} // namespace Icons
