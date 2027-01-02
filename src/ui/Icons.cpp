#include "ui/Icons.h"

#include <QFont>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QRadialGradient>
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

QIcon makeTrashIcon(bool activeDrop) {
    constexpr int size = 28;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor fg = activeDrop ? Qt::white : QColor("#DC2626");
    p.setPen(QPen(fg, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);

    // Lid handle + bar (tilted slightly open when activeDrop is true!).
    p.save();
    if (activeDrop) {
        p.translate(14.0, 7.5);
        p.rotate(-14.0);
        p.translate(-14.0, -7.5);
    }
    p.drawLine(QPointF(6.5, 8.2), QPointF(21.5, 8.2));
    p.drawRoundedRect(QRectF(11.0, 4.8, 6.0, 3.4), 1.2, 1.2);
    p.restore();

    // Bin body.
    QPainterPath body;
    body.moveTo(8.2, 10.2);
    body.lineTo(9.4, 22.6);
    body.quadTo(9.6, 24.0, 11.2, 24.0);
    body.lineTo(16.8, 24.0);
    body.quadTo(18.4, 24.0, 18.6, 22.6);
    body.lineTo(19.8, 10.2);
    p.drawPath(body);

    // Inner vertical ribs.
    p.setPen(QPen(fg, 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(12.2, 13.0), QPointF(12.5, 20.8));
    p.drawLine(QPointF(15.8, 13.0), QPointF(15.5, 20.8));

    return QIcon(pm);
}

QIcon makeUndoRedoIcon(bool isRedo) {
    constexpr int size = 24;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (isRedo) {
        p.translate(size, 0.0);
        p.scale(-1.0, 1.0);
    }

    p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);

    // Curved U-turn arrow pointing left (mirrored for Redo).
    QPainterPath arc;
    arc.moveTo(6.2, 9.2);
    arc.lineTo(13.8, 9.2);
    arc.cubicTo(18.6, 9.2, 18.6, 17.5, 13.2, 17.5);
    arc.lineTo(9.2, 17.5);
    p.drawPath(arc);

    // Arrowhead.
    p.drawPolyline(QPolygonF{{9.6, 5.8}, {5.8, 9.2}, {9.6, 12.6}});
    return QIcon(pm);
}

QIcon makePlusIcon() {
    constexpr int size = 24;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(12.0, 5.5), QPointF(12.0, 18.5));
    p.drawLine(QPointF(5.5, 12.0), QPointF(18.5, 12.0));
    return QIcon(pm);
}

QIcon makeBackIcon() {
    constexpr int size = 24;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(QPointF(6.5, 12.0), QPointF(18.0, 12.0));
    p.drawPolyline(QPolygonF{{11.5, 6.8}, {6.2, 12.0}, {11.5, 17.2}});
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

QIcon makeLaserToolIcon(const QColor& laserColor) {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 32.0, size / 32.0);

    // Soft glowing laser halo at the tip.
    QRadialGradient glow(16.0, 5.4, 7.0);
    QColor cOuter = laserColor;
    cOuter.setAlpha(0);
    QColor cMid = laserColor;
    cMid.setAlpha(135);
    glow.setColorAt(0.0, Qt::white);
    glow.setColorAt(0.32, cMid);
    glow.setColorAt(1.0, cOuter);
    p.setPen(Qt::NoPen);
    p.setBrush(glow);
    p.drawEllipse(QPointF(16.0, 5.4), 6.8, 6.8);

    // Short laser beam rays around the emitter tip.
    p.setPen(QPen(laserColor, 1.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(16.0, 1.2), QPointF(16.0, 2.7));
    p.drawLine(QPointF(11.2, 3.0), QPointF(12.5, 4.1));
    p.drawLine(QPointF(20.8, 3.0), QPointF(19.5, 4.1));

    // Metallic silver nozzle collar.
    QLinearGradient collarGrad(12.0, 10.0, 20.0, 10.0);
    collarGrad.setColorAt(0.0, QColor("#94A3B8"));
    collarGrad.setColorAt(0.42, QColor("#F8FAFC"));
    collarGrad.setColorAt(1.0, QColor("#64748B"));
    p.setPen(QPen(QColor("#475569"), 0.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(collarGrad);
    p.drawPolygon(QPolygonF{{13.2, 7.4}, {18.8, 7.4}, {20.2, 12.2}, {11.8, 12.2}});

    // Sleek dark graphite laser pointer body.
    QLinearGradient bodyGrad(11.5, 19.0, 20.5, 19.0);
    bodyGrad.setColorAt(0.0, QColor("#1E293B"));
    bodyGrad.setColorAt(0.35, QColor("#475569"));
    bodyGrad.setColorAt(0.75, QColor("#334155"));
    bodyGrad.setColorAt(1.0, QColor("#0F172A"));
    p.setPen(QPen(QColor("#0F172A"), 0.8));
    p.setBrush(bodyGrad);
    p.drawRoundedRect(QRectF(11.8, 12.2, 8.4, 16.4), 2.2, 2.2);

    // Glowing laser power button on the barrel.
    p.setPen(QPen(Qt::white, 0.7));
    p.setBrush(laserColor);
    p.drawEllipse(QPointF(16.0, 18.2), 2.1, 2.1);

    // Bright emitter core dot.
    p.setPen(Qt::NoPen);
    p.setBrush(laserColor);
    p.drawEllipse(QPointF(16.0, 5.4), 2.0, 2.0);
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(16.0, 5.4), 0.9, 0.9);

    return QIcon(pm);
}

QIcon makeStickerToolIcon() {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 32.0, size / 32.0);

    // Warm golden-amber rounded sticker body with peeled bottom-right corner.
    QPainterPath body;
    body.moveTo(8.0, 4.5);
    body.lineTo(24.0, 4.5);
    body.quadTo(27.5, 4.5, 27.5, 8.0);
    body.lineTo(27.5, 19.5);
    body.lineTo(19.5, 27.5);
    body.lineTo(8.0, 27.5);
    body.quadTo(4.5, 27.5, 4.5, 24.0);
    body.lineTo(4.5, 8.0);
    body.quadTo(4.5, 4.5, 8.0, 4.5);
    body.closeSubpath();

    QLinearGradient stickerGrad(5.0, 5.0, 27.0, 27.0);
    stickerGrad.setColorAt(0.0, QColor("#FDE68A"));
    stickerGrad.setColorAt(0.5, QColor("#FBBF24"));
    stickerGrad.setColorAt(1.0, QColor("#F59E0B"));
    p.setPen(QPen(QColor("#B45309"), 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(stickerGrad);
    p.drawPath(body);

    // Crisp 5-point white star inside the sticker.
    QPolygonF star;
    constexpr qreal pi = 3.14159265358979323846;
    for (int i = 0; i < 10; ++i) {
        const qreal r = (i % 2 == 0) ? 6.2 : 2.8;
        const qreal a = -pi * 0.5 + i * (pi / 5.0);
        star.append(QPointF(15.2 + r * std::cos(a), 15.2 + r * std::sin(a)));
    }
    p.setPen(QPen(QColor("#D97706"), 0.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor("#FFFFFF"));
    p.drawPolygon(star);

    // Peeled corner flap at bottom-right.
    QPainterPath peel;
    peel.moveTo(27.5, 19.5);
    peel.lineTo(21.2, 19.5);
    peel.quadTo(19.5, 19.5, 19.5, 21.2);
    peel.lineTo(19.5, 27.5);
    peel.closeSubpath();

    QLinearGradient peelGrad(19.5, 19.5, 27.5, 27.5);
    peelGrad.setColorAt(0.0, QColor("#FFFBEB"));
    peelGrad.setColorAt(1.0, QColor("#FDE68A"));
    p.setPen(QPen(QColor("#B45309"), 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(peelGrad);
    p.drawPath(peel);

    return QIcon(pm);
}

QIcon makeMicToolIcon(bool isRecording) {
    constexpr int size = 32;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (isRecording) {
        // Subtle glowing red pulse halo behind mic while actively recording.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(239, 68, 68, 42));
        p.drawEllipse(QPointF(16.0, 12.5), 11.5, 11.5);
    }

    // Upright studio condenser mic capsule with 3D metallic shading.
    const QRectF capsule(11.4, 4.0, 9.2, 14.2);
    QLinearGradient capGrad(capsule.left(), capsule.top(), capsule.right(), capsule.top());
    if (isRecording) {
        capGrad.setColorAt(0.0, QColor("#DC2626"));
        capGrad.setColorAt(0.38, QColor("#F87171"));
        capGrad.setColorAt(0.75, QColor("#EF4444"));
        capGrad.setColorAt(1.0, QColor("#991B1B"));
    } else {
        capGrad.setColorAt(0.0, QColor("#334155"));
        capGrad.setColorAt(0.38, QColor("#94A3B8"));
        capGrad.setColorAt(0.72, QColor("#475569"));
        capGrad.setColorAt(1.0, QColor("#1E293B"));
    }
    p.setPen(QPen(isRecording ? QColor("#7F1D1D") : QColor("#0F172A"), 1.0));
    p.setBrush(capGrad);
    p.drawRoundedRect(capsule, 4.6, 4.6);

    // Crisp horizontal microphone grille slots.
    p.setPen(QPen(QColor(255, 255, 255, isRecording ? 185 : 155), 1.05, Qt::SolidLine, Qt::RoundCap));
    for (qreal y : {7.4, 10.0, 12.6}) {
        p.drawLine(QPointF(13.6, y), QPointF(18.4, y));
    }

    // U-shaped cradle arc + stand stem + base.
    const QColor standCol = isRecording ? QColor("#DC2626") : QColor("#334155");
    p.setPen(QPen(standCol, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(8.6, 8.2, 14.8, 13.6), 180 * 16, 180 * 16);
    p.drawLine(QPointF(16.0, 21.8), QPointF(16.0, 26.8));
    p.drawLine(QPointF(11.8, 26.8), QPointF(20.2, 26.8));

    return QIcon(pm);
}

QStringList folderSymbolIds() {
    return {
        "folder", "atom", "sigma", "code",
        "book", "flask", "globe", "music",
        "palette", "star", "briefcase", "heart"
    };
}

void drawFolderSymbol(QPainter& p, const QString& symbolId, const QRectF& rect, const QColor& color) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal s = std::min(rect.width(), rect.height());
    const qreal scale = s / 24.0;
    p.translate(rect.center().x() - 12.0 * scale, rect.center().y() - 12.0 * scale);
    p.scale(scale, scale);

    QPen pen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    if (symbolId == "atom") {
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(12.0, 12.0), 2.3, 2.3);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (int a : {0, 60, 120}) {
            p.save();
            p.translate(12.0, 12.0);
            p.rotate(a);
            p.drawEllipse(QPointF(0.0, 0.0), 9.0, 3.8);
            p.restore();
        }
    } else if (symbolId == "sigma") {
        p.setPen(QPen(color, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath path;
        path.moveTo(18.0, 5.0);
        path.lineTo(6.5, 5.0);
        path.lineTo(13.2, 12.0);
        path.lineTo(6.5, 19.0);
        path.lineTo(18.0, 19.0);
        p.drawPath(path);
    } else if (symbolId == "code") {
        p.setPen(QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath left;
        left.moveTo(8.0, 8.0);
        left.lineTo(4.0, 12.0);
        left.lineTo(8.0, 16.0);
        p.drawPath(left);
        QPainterPath right;
        right.moveTo(16.0, 8.0);
        right.lineTo(20.0, 12.0);
        right.lineTo(16.0, 16.0);
        p.drawPath(right);
        p.drawLine(QPointF(13.6, 5.5), QPointF(10.4, 18.5));
    } else if (symbolId == "book") {
        QPainterPath b;
        b.moveTo(5.0, 4.5);
        b.lineTo(18.5, 4.5);
        b.lineTo(18.5, 19.5);
        b.lineTo(7.2, 19.5);
        b.quadTo(5.0, 19.5, 5.0, 17.5);
        b.closeSubpath();
        p.drawPath(b);
        p.drawLine(QPointF(8.5, 8.5), QPointF(15.2, 8.5));
        p.drawLine(QPointF(8.5, 12.0), QPointF(13.5, 12.0));
    } else if (symbolId == "flask") {
        QPainterPath fl;
        fl.moveTo(9.2, 4.0);
        fl.lineTo(14.8, 4.0);
        fl.moveTo(10.2, 4.0);
        fl.lineTo(10.2, 9.5);
        fl.lineTo(5.2, 18.0);
        fl.quadTo(4.5, 19.5, 6.2, 19.5);
        fl.lineTo(17.8, 19.5);
        fl.quadTo(19.5, 19.5, 18.8, 18.0);
        fl.lineTo(13.8, 9.5);
        fl.lineTo(13.8, 4.0);
        p.drawPath(fl);
        p.drawLine(QPointF(7.6, 15.2), QPointF(16.4, 15.2));
    } else if (symbolId == "globe") {
        p.drawEllipse(QPointF(12.0, 12.0), 8.5, 8.5);
        p.drawEllipse(QPointF(12.0, 12.0), 4.0, 8.5);
        p.drawLine(QPointF(3.8, 12.0), QPointF(20.2, 12.0));
        p.drawLine(QPointF(5.5, 7.6), QPointF(18.5, 7.6));
        p.drawLine(QPointF(5.5, 16.4), QPointF(18.5, 16.4));
    } else if (symbolId == "music") {
        p.drawLine(QPointF(10.0, 16.5), QPointF(10.0, 6.0));
        p.drawLine(QPointF(10.0, 6.0), QPointF(19.0, 4.5));
        p.drawLine(QPointF(19.0, 4.5), QPointF(19.0, 14.5));
        p.setBrush(color);
        p.drawEllipse(QPointF(7.8, 17.0), 2.4, 2.0);
        p.drawEllipse(QPointF(16.8, 15.0), 2.4, 2.0);
    } else if (symbolId == "palette") {
        QPainterPath pal;
        pal.moveTo(12.0, 3.8);
        pal.cubicTo(6.5, 3.8, 3.5, 7.8, 3.8, 12.8);
        pal.cubicTo(4.0, 17.5, 7.8, 20.2, 11.8, 20.0);
        pal.cubicTo(13.8, 19.9, 14.4, 18.4, 13.8, 17.2);
        pal.cubicTo(13.2, 16.0, 14.2, 15.0, 15.8, 15.0);
        pal.lineTo(17.2, 15.0);
        pal.cubicTo(19.6, 15.0, 20.6, 13.2, 20.2, 10.6);
        pal.cubicTo(19.5, 6.5, 16.2, 3.8, 12.0, 3.8);
        p.drawPath(pal);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(8.2, 9.8), 1.3, 1.3);
        p.drawEllipse(QPointF(12.0, 7.8), 1.3, 1.3);
        p.drawEllipse(QPointF(15.6, 9.6), 1.3, 1.3);
        p.drawEllipse(QPointF(7.8, 14.0), 1.3, 1.3);
    } else if (symbolId == "star") {
        QPolygonF star;
        constexpr qreal pi = 3.14159265358979323846;
        for (int i = 0; i < 10; ++i) {
            const qreal r = (i % 2 == 0) ? 8.6 : 4.0;
            const qreal a = -pi * 0.5 + i * (pi / 5.0);
            star.append(QPointF(12.0 + r * std::cos(a), 12.4 + r * std::sin(a)));
        }
        p.drawPolygon(star);
    } else if (symbolId == "briefcase") {
        p.drawRoundedRect(QRectF(4.0, 7.8, 16.0, 11.8), 2.2, 2.2);
        QPainterPath handle;
        handle.moveTo(9.0, 7.8);
        handle.lineTo(9.0, 5.6);
        handle.quadTo(9.0, 4.4, 10.4, 4.4);
        handle.lineTo(13.6, 4.4);
        handle.quadTo(15.0, 4.4, 15.0, 5.6);
        handle.lineTo(15.0, 7.8);
        p.drawPath(handle);
        p.drawLine(QPointF(4.0, 12.6), QPointF(20.0, 12.6));
    } else if (symbolId == "heart") {
        QPainterPath h;
        h.moveTo(12.0, 19.6);
        h.cubicTo(6.0, 15.2, 3.8, 11.6, 3.8, 8.6);
        h.cubicTo(3.8, 5.8, 6.2, 4.2, 8.6, 4.2);
        h.cubicTo(10.3, 4.2, 11.4, 5.2, 12.0, 6.4);
        h.cubicTo(12.6, 5.2, 13.7, 4.2, 15.4, 4.2);
        h.cubicTo(17.8, 4.2, 20.2, 5.8, 20.2, 8.6);
        h.cubicTo(20.2, 11.6, 18.0, 15.2, 12.0, 19.6);
        p.drawPath(h);
    } else {
        // Classic clean folder outline
        QPainterPath f;
        f.moveTo(3.8, 7.4);
        f.quadTo(3.8, 5.6, 5.6, 5.6);
        f.lineTo(9.6, 5.6);
        f.lineTo(11.6, 7.6);
        f.lineTo(18.4, 7.6);
        f.quadTo(20.2, 7.6, 20.2, 9.4);
        f.lineTo(20.2, 16.8);
        f.quadTo(20.2, 18.6, 18.4, 18.6);
        f.lineTo(5.6, 18.6);
        f.quadTo(3.8, 18.6, 3.8, 16.8);
        f.closeSubpath();
        p.drawPath(f);
    }

    p.restore();
}

QIcon makeTabsToolIcon(bool active) {
    constexpr int size = 32;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor backFill   = active ? QColor("#CCFBF1") : QColor("#E2E8F0");
    const QColor backStroke = active ? QColor("#0F766E") : QColor("#475569");
    const QColor frontFill  = active ? QColor("#FFFFFF") : QColor("#F8FAFC");
    const QColor frontEdge  = active ? QColor("#0F766E") : QColor("#1E293B");
    const QColor tabBarCol  = active ? QColor("#0F766E") : QColor("#37352F");

    // Back stacked browser/note window (slightly offset up-right)
    const QRectF backWin(8.5, 5.0, 18.5, 16.5);
    p.setPen(QPen(backStroke, 1.35));
    p.setBrush(backFill);
    p.drawRoundedRect(backWin, 3.0, 3.0);

    // Front browser/note window with a clean rounded top tab header
    const QRectF frontWin(5.0, 10.5, 18.5, 16.5);
    p.setPen(QPen(frontEdge, 1.5));
    p.setBrush(frontFill);
    p.drawRoundedRect(frontWin, 3.2, 3.2);

    // Top browser tab bar strip inside front window
    QPainterPath barClip;
    barClip.addRoundedRect(frontWin, 3.2, 3.2);
    p.save();
    p.setClipPath(barClip);
    p.fillRect(QRectF(frontWin.left(), frontWin.top(), frontWin.width(), 5.0),
               active ? QColor("#CCFBF1") : QColor("#EAEAE6"));
    // Active tab pill on the left
    p.setPen(Qt::NoPen);
    p.setBrush(tabBarCol);
    p.drawRoundedRect(QRectF(frontWin.left() + 2.2, frontWin.top() + 1.4, 7.0, 3.6), 1.4, 1.4);
    // Inactive tab hint on the right
    p.setBrush(active ? QColor("#5EEAD4") : QColor("#94A3B8"));
    p.drawRoundedRect(QRectF(frontWin.left() + 10.4, frontWin.top() + 1.8, 5.4, 2.8), 1.2, 1.2);
    p.restore();

    // Subtle divider line below tab strip + clean note lines
    p.setPen(QPen(frontEdge, 1.0));
    p.drawLine(QPointF(frontWin.left(), frontWin.top() + 5.0),
               QPointF(frontWin.right(), frontWin.top() + 5.0));

    p.setPen(QPen(active ? QColor("#0F766E") : QColor("#64748B"), 1.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(frontWin.left() + 3.8, frontWin.top() + 9.2),
               QPointF(frontWin.right() - 3.8, frontWin.top() + 9.2));
    p.drawLine(QPointF(frontWin.left() + 3.8, frontWin.top() + 12.6),
               QPointF(frontWin.right() - 6.6, frontWin.top() + 12.6));

    return QIcon(pm);
}

QIcon makeFolderSidebarIcon(const QString& symbolId, const QColor& color) {
    constexpr int size = 22;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QColor tint = color.isValid() ? color : QColor("#2563EB");
    QColor bgTint = tint;
    bgTint.setAlpha(36);

    p.setPen(Qt::NoPen);
    p.setBrush(bgTint);
    p.drawRoundedRect(QRectF(1.0, 1.0, size - 2.0, size - 2.0), 6.0, 6.0);

    drawFolderSymbol(p, symbolId, QRectF(3.8, 3.8, size - 7.6, size - 7.6), tint);
    return QIcon(pm);
}

QIcon makeFolderSymbolPickerIcon(const QString& symbolId, const QColor& color, bool selected) {
    constexpr int size = 34;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor c = color.isValid() ? color : QColor("#2563EB");
    if (selected) {
        p.setPen(QPen(c.darker(115), 1.6));
        p.setBrush(c);
        p.drawRoundedRect(QRectF(1.5, 1.5, size - 3.0, size - 3.0), 8.0, 8.0);
        drawFolderSymbol(p, symbolId, QRectF(6.5, 6.5, size - 13.0, size - 13.0), Qt::white);
    } else {
        p.setPen(QPen(QColor("#CBD5E1"), 1.0));
        p.setBrush(QColor("#F8FAFC"));
        p.drawRoundedRect(QRectF(1.5, 1.5, size - 3.0, size - 3.0), 8.0, 8.0);
        drawFolderSymbol(p, symbolId, QRectF(6.5, 6.5, size - 13.0, size - 13.0), QColor("#334155"));
    }
    return QIcon(pm);
}

QIcon makeShapesToolIcon(const QColor& accentColor) {
    constexpr int size = 30;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor accent = accentColor.isValid() ? accentColor : QColor("#2563EB");

    // Back-left soft blue/accent circle
    QColor circleFill = accent;
    circleFill.setAlpha(46);
    p.setPen(QPen(accent, 1.85));
    p.setBrush(circleFill);
    p.drawEllipse(QPointF(11.0, 11.2), 6.2, 6.2);

    // Back-right crisp rounded square
    p.setPen(QPen(QColor("#334155"), 1.8));
    p.setBrush(QColor("#F8FAFC"));
    p.drawRoundedRect(QRectF(14.0, 13.0, 11.2, 11.2), 2.2, 2.2);

    // Front-bottom crisp equilateral triangle
    QPolygonF tri;
    tri << QPointF(11.8, 13.4) << QPointF(18.0, 24.4) << QPointF(5.6, 24.4);
    p.setPen(QPen(QColor("#0F172A"), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor("#FFFFFF"));
    p.drawPolygon(tri);

    return QIcon(pm);
}

QIcon makeCalculatorIcon(bool active) {
    constexpr int size = 22;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor fg = active ? Qt::white : QColor("#1E293B");

    p.setPen(QPen(fg, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(4.0, 2.5, 14.0, 17.0), 2.8, 2.8);
    // Display bar
    p.setBrush(active ? QColor(255, 255, 255, 65) : QColor("#DBEAFE"));
    p.drawRoundedRect(QRectF(6.5, 5.0, 9.0, 3.6), 1.0, 1.0);
    // Keypad dots (3x3)
    p.setPen(Qt::NoPen);
    p.setBrush(fg);
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            const qreal cx = 7.4 + c * 3.6;
            const qreal cy = 11.4 + r * 2.8;
            p.drawEllipse(QPointF(cx, cy), 1.0, 1.0);
        }
    }
    return QIcon(pm);
}

QIcon makeAiSparkleIcon(bool active) {
    constexpr int size = 22;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    auto drawStar = [&](const QPointF& c, qreal r) {
        QPainterPath path;
        path.moveTo(c.x(), c.y() - r);
        path.quadTo(c.x(), c.y(), c.x() + r, c.y());
        path.quadTo(c.x(), c.y(), c.x(), c.y() + r);
        path.quadTo(c.x(), c.y(), c.x() - r, c.y());
        path.quadTo(c.x(), c.y(), c.x(), c.y() - r);
        path.closeSubpath();
        p.drawPath(path);
    };

    p.setPen(Qt::NoPen);
    if (active) {
        p.setBrush(Qt::white);
    } else {
        QLinearGradient grad(3.0, 3.0, 19.0, 19.0);
        grad.setColorAt(0.0, QColor("#2563EB"));
        grad.setColorAt(1.0, QColor("#7C3AED"));
        p.setBrush(grad);
    }
    drawStar(QPointF(9.5, 11.5), 7.2);
    drawStar(QPointF(16.6, 5.8), 3.3);
    drawStar(QPointF(16.8, 16.5), 2.3);
    return QIcon(pm);
}

QIcon makeTimerIcon(bool active) {
    constexpr int size = 22;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor fg = active ? Qt::white : QColor("#1E293B");

    p.setPen(QPen(fg, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    // Top crown button
    p.drawLine(QPointF(8.5, 3.2), QPointF(13.5, 3.2));
    p.drawLine(QPointF(11.0, 3.2), QPointF(11.0, 5.4));
    // Stopwatch body
    p.drawEllipse(QPointF(11.0, 12.2), 6.8, 6.8);
    // Hands
    p.drawLine(QPointF(11.0, 12.2), QPointF(11.0, 8.6));
    p.drawLine(QPointF(11.0, 12.2), QPointF(14.0, 13.6));
    return QIcon(pm);
}

QIcon makeSidebarToggleIcon(bool open) {
    constexpr int size = 22;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor fg = open ? Qt::white : QColor("#334155");

    p.setPen(QPen(fg, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(3.2, 4.2, 15.6, 13.6), 2.8, 2.8);
    p.drawLine(QPointF(8.8, 4.4), QPointF(8.8, 17.6));
    if (open) {
        // Left-pointing collapse chevron inside right pane
        p.drawLine(QPointF(14.8, 8.8), QPointF(12.2, 11.0));
        p.drawLine(QPointF(12.2, 11.0), QPointF(14.8, 13.2));
    } else {
        // Right-pointing expand chevron
        p.drawLine(QPointF(12.2, 8.8), QPointF(14.8, 11.0));
        p.drawLine(QPointF(14.8, 11.0), QPointF(12.2, 13.2));
    }
    return QIcon(pm);
}

} // namespace Icons
