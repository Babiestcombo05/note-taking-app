#include "core/AppSettings.h"

#include <QStringList>

#include <algorithm>

AppSettings::AppSettings()
    : m_settings("NoteApp", "NoteApp") {}

qreal AppSettings::savedZoom() const {
    return m_settings.value("view/savedZoom", 1.0).toDouble();
}

void AppSettings::setSavedZoom(qreal zoom) {
    m_settings.setValue("view/savedZoom", zoom);
}

bool AppSettings::zoomLocked() const {
    return m_settings.value("view/zoomLocked", false).toBool();
}

void AppSettings::setZoomLocked(bool locked) {
    m_settings.setValue("view/zoomLocked", locked);
}

QColor AppSettings::penColor() const {
    const QColor c(m_settings.value("pen/color", "#1F2937").toString());
    return c.isValid() ? c : QColor("#1F2937");
}

void AppSettings::setPenColor(const QColor& color) {
    m_settings.setValue("pen/color", color.name());
}

qreal AppSettings::penWidthMm() const {
    return m_settings.value("pen/widthMm", 0.65).toDouble();
}

void AppSettings::setPenWidthMm(qreal widthMm) {
    m_settings.setValue("pen/widthMm", widthMm);
}

QList<PenPreset> AppSettings::penPresets() const {
    QList<PenPreset> list;
    const QStringList raw = m_settings.value("pen/presets").toStringList();
    for (const QString& entry : raw) {
        const QStringList parts = entry.split('|');
        if (parts.size() == 2) {
            const QColor c(parts[0]);
            bool ok = false;
            const qreal w = parts[1].toDouble(&ok);
            if (c.isValid() && ok) {
                list.append(PenPreset{c, std::clamp(w, 0.15, 4.00)});
            }
        }
    }
    if (list.isEmpty()) {
        list = {
            {QColor("#1F2937"), 0.45},
            {QColor("#2563EB"), 0.70},
            {QColor("#DC2626"), 1.30},
        };
    }
    return list;
}

void AppSettings::setPenPresets(const QList<PenPreset>& presets) {
    QStringList raw;
    for (const auto& p : presets) {
        raw.append(QString("%1|%2").arg(p.color.name()).arg(p.widthMm, 0, 'f', 2));
    }
    m_settings.setValue("pen/presets", raw);
}

EraserMode AppSettings::eraserMode() const {
    return static_cast<EraserMode>(
        std::clamp(m_settings.value("eraser/mode", 0).toInt(), 0, 2));
}

void AppSettings::setEraserMode(EraserMode mode) {
    m_settings.setValue("eraser/mode", static_cast<int>(mode));
}

qreal AppSettings::eraserRadiusMm() const {
    return m_settings.value("eraser/radiusMm", 1.8).toDouble();
}

void AppSettings::setEraserRadiusMm(qreal radiusMm) {
    m_settings.setValue("eraser/radiusMm", radiusMm);
}

BarEdge AppSettings::barEdge() const {
    return static_cast<BarEdge>(
        std::clamp(m_settings.value("toolbar/edge", 0).toInt(), 0, 3));
}

void AppSettings::setBarEdge(BarEdge edge) {
    m_settings.setValue("toolbar/edge", static_cast<int>(edge));
}

bool AppSettings::stylusToggleMode() const {
    return m_settings.value("stylus/toggleMode", true).toBool();
}

void AppSettings::setStylusToggleMode(bool toggle) {
    m_settings.setValue("stylus/toggleMode", toggle);
}

PenButtonBinding AppSettings::stylusBinding(int slot, int defaultCode,
                                            PenButtonAction defaultAction) const {
    const QString prefix = QString("stylus/btn%1").arg(slot + 1);
    const int code = m_settings.value(prefix + "_code", defaultCode).toInt();
    const auto action = static_cast<PenButtonAction>(
        std::clamp(m_settings.value(prefix + "_action", static_cast<int>(defaultAction)).toInt(), 0, 5));
    return PenButtonBinding{code, action};
}

void AppSettings::setStylusCode(int slot, int code) {
    m_settings.setValue(QString("stylus/btn%1_code").arg(slot + 1), code);
}

void AppSettings::setStylusAction(int slot, PenButtonAction action) {
    m_settings.setValue(QString("stylus/btn%1_action").arg(slot + 1), static_cast<int>(action));
}
