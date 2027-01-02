#include "core/AppSettings.h"

#include <QDir>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

AppSettings::AppSettings()
    : m_settings("NoteApp", "NoteApp") {}

QString AppSettings::storageRoot() const {
    const QString fallback =
        QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
            .filePath("NoteApp");
    const QString stored = m_settings.value("storage/root", fallback).toString().trimmed();
    return stored.isEmpty() ? fallback : stored;
}

void AppSettings::setStorageRoot(const QString& path) {
    if (!path.trimmed().isEmpty()) {
        m_settings.setValue("storage/root", QDir::cleanPath(path));
    }
}

bool AppSettings::oneDriveSyncEnabled() const {
    return m_settings.value("storage/oneDriveSync", false).toBool();
}

void AppSettings::setOneDriveSyncEnabled(bool enabled) {
    m_settings.setValue("storage/oneDriveSync", enabled);
}

QString AppSettings::localFallbackRoot() const {
    const QString fallback =
        QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
            .filePath("NoteApp");
    const QString stored = m_settings.value("storage/localFallback", fallback).toString().trimmed();
    return stored.isEmpty() ? fallback : stored;
}

void AppSettings::setLocalFallbackRoot(const QString& path) {
    if (!path.trimmed().isEmpty()) {
        m_settings.setValue("storage/localFallback", QDir::cleanPath(path));
    }
}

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

bool AppSettings::zoomOutAlignEnabled() const {
    return m_settings.value("view/zoomOutAlignEnabled", true).toBool();
}

void AppSettings::setZoomOutAlignEnabled(bool enabled) {
    m_settings.setValue("view/zoomOutAlignEnabled", enabled);
}

ZoomOutAlignMode AppSettings::zoomOutAlignMode() const {
    return static_cast<ZoomOutAlignMode>(
        std::clamp(m_settings.value("view/zoomOutAlignMode", 0).toInt(), 0, 3));
}

void AppSettings::setZoomOutAlignMode(ZoomOutAlignMode mode) {
    m_settings.setValue("view/zoomOutAlignMode", static_cast<int>(mode));
}

qreal AppSettings::zoomOutAlignStrength() const {
    return std::clamp(m_settings.value("view/zoomOutAlignStrength", 0.65).toDouble(), 0.2, 1.0);
}

void AppSettings::setZoomOutAlignStrength(qreal strength) {
    m_settings.setValue("view/zoomOutAlignStrength", std::clamp(strength, 0.2, 1.0));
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

PenType AppSettings::penType() const {
    return static_cast<PenType>(
        std::clamp(m_settings.value("pen/type", 0).toInt(), 0, 3));
}

void AppSettings::setPenType(PenType type) {
    m_settings.setValue("pen/type", static_cast<int>(type));
}

qreal AppSettings::pressureSensitivity() const {
    return std::clamp(m_settings.value("pen/pressureSensitivity", 0.50).toDouble(), 0.0, 1.0);
}

void AppSettings::setPressureSensitivity(qreal sensitivity) {
    m_settings.setValue("pen/pressureSensitivity", std::clamp(sensitivity, 0.0, 1.0));
}

qreal AppSettings::stabilization() const {
    return std::clamp(m_settings.value("pen/stabilization", 0.35).toDouble(), 0.0, 1.0);
}

void AppSettings::setStabilization(qreal stabilization) {
    m_settings.setValue("pen/stabilization", std::clamp(stabilization, 0.0, 1.0));
}

LineStyle AppSettings::penLineStyle() const {
    return static_cast<LineStyle>(
        std::clamp(m_settings.value("pen/lineStyle", 0).toInt(), 0, 2));
}

void AppSettings::setPenLineStyle(LineStyle style) {
    m_settings.setValue("pen/lineStyle", static_cast<int>(style));
}

QList<PenPreset> AppSettings::penPresets() const {
    QList<PenPreset> list;
    const QStringList raw = m_settings.value("pen/presets").toStringList();
    for (const QString& entry : raw) {
        const QStringList parts = entry.split('|');
        if (parts.size() >= 2) {
            const QColor c(parts[0]);
            bool ok = false;
            const qreal w = parts[1].toDouble(&ok);
            if (c.isValid() && ok) {
                PenPreset preset;
                preset.color = c;
                preset.widthMm = std::clamp(w, 0.15, 4.00);
                if (parts.size() >= 3) {
                    preset.penType = static_cast<PenType>(std::clamp(parts[2].toInt(), 0, 3));
                }
                if (parts.size() >= 4) {
                    preset.pressureSensitivity = std::clamp(parts[3].toDouble(), 0.0, 1.0);
                }
                if (parts.size() >= 5) {
                    preset.stabilization = std::clamp(parts[4].toDouble(), 0.0, 1.0);
                }
                if (parts.size() >= 6) {
                    preset.lineStyle = static_cast<LineStyle>(std::clamp(parts[5].toInt(), 0, 2));
                }
                list.append(preset);
            }
        }
    }
    if (list.isEmpty()) {
        list = {
            {QColor("#1F2937"), 0.45, PenType::Stylus, 0.50, 0.35, LineStyle::Solid},
            {QColor("#2563EB"), 0.70, PenType::Fountain, 0.70, 0.40, LineStyle::Solid},
            {QColor("#DC2626"), 1.30, PenType::Ballpoint, 0.25, 0.30, LineStyle::Solid},
        };
    }
    return list;
}

void AppSettings::setPenPresets(const QList<PenPreset>& presets) {
    QStringList raw;
    for (const auto& p : presets) {
        raw.append(QString("%1|%2|%3|%4|%5|%6")
                       .arg(p.color.name())
                       .arg(p.widthMm, 0, 'f', 2)
                       .arg(static_cast<int>(p.penType))
                       .arg(p.pressureSensitivity, 0, 'f', 2)
                       .arg(p.stabilization, 0, 'f', 2)
                       .arg(static_cast<int>(p.lineStyle)));
    }
    m_settings.setValue("pen/presets", raw);
}

QColor AppSettings::markerColor() const {
    const QColor c(m_settings.value("marker/color", "#FACC15").toString());
    return c.isValid() ? c : QColor("#FACC15");
}

void AppSettings::setMarkerColor(const QColor& color) {
    m_settings.setValue("marker/color", color.name());
}

qreal AppSettings::markerWidthMm() const {
    return std::clamp(m_settings.value("marker/widthMm", 4.5).toDouble(), 1.2, 12.0);
}

void AppSettings::setMarkerWidthMm(qreal widthMm) {
    m_settings.setValue("marker/widthMm", std::clamp(widthMm, 1.2, 12.0));
}

MarkerShape AppSettings::markerShape() const {
    return static_cast<MarkerShape>(
        std::clamp(m_settings.value("marker/shape", 1).toInt(), 0, 2));
}

void AppSettings::setMarkerShape(MarkerShape shape) {
    m_settings.setValue("marker/shape", static_cast<int>(shape));
}

MarkerMode AppSettings::markerMode() const {
    return static_cast<MarkerMode>(
        std::clamp(m_settings.value("marker/mode", 0).toInt(), 0, 1));
}

void AppSettings::setMarkerMode(MarkerMode mode) {
    m_settings.setValue("marker/mode", static_cast<int>(mode));
}

QList<MarkerPreset> AppSettings::markerPresets() const {
    QList<MarkerPreset> list;
    const QStringList raw = m_settings.value("marker/presets").toStringList();
    for (const QString& entry : raw) {
        const QStringList parts = entry.split('|');
        if (parts.size() >= 2) {
            const QColor c(parts[0]);
            bool ok = false;
            const qreal w = parts[1].toDouble(&ok);
            if (c.isValid() && ok) {
                MarkerPreset preset;
                preset.color = c;
                preset.widthMm = std::clamp(w, 1.2, 12.0);
                if (parts.size() >= 3) {
                    preset.shape = static_cast<MarkerShape>(std::clamp(parts[2].toInt(), 0, 2));
                }
                if (parts.size() >= 4) {
                    preset.mode = static_cast<MarkerMode>(std::clamp(parts[3].toInt(), 0, 1));
                }
                list.append(preset);
            }
        }
    }
    if (list.isEmpty()) {
        list = {
            {QColor("#FACC15"), 4.5, MarkerShape::Chisel, MarkerMode::Vectorial},
        };
    }
    return list;
}

void AppSettings::setMarkerPresets(const QList<MarkerPreset>& presets) {
    QStringList raw;
    for (const auto& p : presets) {
        raw.append(QString("%1|%2|%3|%4")
                       .arg(p.color.name())
                       .arg(p.widthMm, 0, 'f', 1)
                       .arg(static_cast<int>(p.shape))
                       .arg(static_cast<int>(p.mode)));
    }
    m_settings.setValue("marker/presets", raw);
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

QColor AppSettings::laserColor() const {
    const QColor c(m_settings.value("laser/color", "#EF4444").toString());
    return c.isValid() ? c : QColor("#EF4444");
}

void AppSettings::setLaserColor(const QColor& color) {
    if (color.isValid()) {
        m_settings.setValue("laser/color", color.name());
    }
}

int AppSettings::laserHoldMs() const {
    return std::clamp(m_settings.value("laser/holdMs", 850).toInt(), 300, 2500);
}

void AppSettings::setLaserHoldMs(int ms) {
    m_settings.setValue("laser/holdMs", std::clamp(ms, 300, 2500));
}

QColor AppSettings::paperBgColor() const {
    const QColor c(m_settings.value("paper/bgColor", "#FFFFFF").toString());
    return c.isValid() ? c : QColor("#FFFFFF");
}

void AppSettings::setPaperBgColor(const QColor& color) {
    if (color.isValid()) {
        m_settings.setValue("paper/bgColor", color.name());
    }
}

QColor AppSettings::patternColor() const {
    const QColor c(m_settings.value("paper/patternColor", "#D0DCEB").toString());
    return c.isValid() ? c : QColor("#D0DCEB");
}

void AppSettings::setPatternColor(const QColor& color) {
    if (color.isValid()) {
        m_settings.setValue("paper/patternColor", color.name());
    }
}

bool AppSettings::lineSnapEnabled() const {
    return m_settings.value("drawing/lineSnapEnabled", true).toBool();
}

void AppSettings::setLineSnapEnabled(bool enabled) {
    m_settings.setValue("drawing/lineSnapEnabled", enabled);
}

int AppSettings::lineSnapHoldMs() const {
    return std::clamp(m_settings.value("drawing/lineSnapHoldMs", 450).toInt(), 200, 1200);
}

void AppSettings::setLineSnapHoldMs(int ms) {
    m_settings.setValue("drawing/lineSnapHoldMs", std::clamp(ms, 200, 1200));
}

BarEdge AppSettings::barEdge() const {
    return static_cast<BarEdge>(
        std::clamp(m_settings.value("toolbar/edge", 0).toInt(), 0, 3));
}

void AppSettings::setBarEdge(BarEdge edge) {
    m_settings.setValue("toolbar/edge", static_cast<int>(edge));
}

bool AppSettings::noteTabsModeEnabled() const {
    return m_settings.value("editor/noteTabsMode", false).toBool();
}

void AppSettings::setNoteTabsModeEnabled(bool enabled) {
    m_settings.setValue("editor/noteTabsMode", enabled);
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

QString AppSettings::aiApiKey() const {
    return m_settings.value("ai/apiKey", "").toString();
}

void AppSettings::setAiApiKey(const QString& key) {
    m_settings.setValue("ai/apiKey", key.trimmed());
}

QString AppSettings::aiModel() const {
    const QString m = m_settings.value("ai/model", "gemini-3.5-flash").toString().trimmed();
    if (m.isEmpty() || m == "gemini-2.5-flash") {
        return QString("gemini-3.5-flash");
    }
    return m;
}

void AppSettings::setAiModel(const QString& model) {
    m_settings.setValue("ai/model", model.trimmed());
}
