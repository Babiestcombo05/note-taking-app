#pragma once

#include "core/Types.h"

#include <QColor>
#include <QList>
#include <QSettings>
#include <QString>

// Typed wrapper around QSettings so preference keys live in one single place.
class AppSettings {
public:
    AppSettings();

    // Storage root (real folders + .noteapp files, OneDrive-friendly)
    QString storageRoot() const;
    void setStorageRoot(const QString& path);
    bool oneDriveSyncEnabled() const;
    void setOneDriveSyncEnabled(bool enabled);
    QString localFallbackRoot() const;
    void setLocalFallbackRoot(const QString& path);

    // View / Zoom
    qreal savedZoom() const;
    void setSavedZoom(qreal zoom);
    bool zoomLocked() const;
    void setZoomLocked(bool locked);
    bool zoomOutAlignEnabled() const;
    void setZoomOutAlignEnabled(bool enabled);
    ZoomOutAlignMode zoomOutAlignMode() const;
    void setZoomOutAlignMode(ZoomOutAlignMode mode);
    qreal zoomOutAlignStrength() const;
    void setZoomOutAlignStrength(qreal strength);

    // Pen
    QColor penColor() const;
    void setPenColor(const QColor& color);
    qreal penWidthMm() const;
    void setPenWidthMm(qreal widthMm);
    PenType penType() const;
    void setPenType(PenType type);
    qreal pressureSensitivity() const;
    void setPressureSensitivity(qreal sensitivity);
    qreal stabilization() const;
    void setStabilization(qreal stabilization);
    LineStyle penLineStyle() const;
    void setPenLineStyle(LineStyle style);
    QList<PenPreset> penPresets() const;
    void setPenPresets(const QList<PenPreset>& presets);

    // Marker (Highlighter)
    QColor markerColor() const;
    void setMarkerColor(const QColor& color);
    qreal markerWidthMm() const;
    void setMarkerWidthMm(qreal widthMm);
    MarkerShape markerShape() const;
    void setMarkerShape(MarkerShape shape);
    MarkerMode markerMode() const;
    void setMarkerMode(MarkerMode mode);
    QList<MarkerPreset> markerPresets() const;
    void setMarkerPresets(const QList<MarkerPreset>& presets);

    // Eraser
    EraserMode eraserMode() const;
    void setEraserMode(EraserMode mode);
    qreal eraserRadiusMm() const;
    void setEraserRadiusMm(qreal radiusMm);

    // Laser pointer
    QColor laserColor() const;
    void setLaserColor(const QColor& color);
    int laserHoldMs() const;
    void setLaserHoldMs(int ms);

    // Paper appearance
    QColor paperBgColor() const;
    void setPaperBgColor(const QColor& color);
    QColor patternColor() const;
    void setPatternColor(const QColor& color);

    // Drawing gestures
    bool lineSnapEnabled() const;
    void setLineSnapEnabled(bool enabled);
    int lineSnapHoldMs() const;
    void setLineSnapHoldMs(int ms);

    // Toolbar layout
    BarEdge barEdge() const;
    void setBarEdge(BarEdge edge);

    // Multi-note browser tabs & mini navigator inside editor
    bool noteTabsModeEnabled() const;
    void setNoteTabsModeEnabled(bool enabled);

    // Stylus buttons (brand-agnostic)
    bool stylusToggleMode() const;
    void setStylusToggleMode(bool toggle);
    PenButtonBinding stylusBinding(int slot, int defaultCode, PenButtonAction defaultAction) const;
    void setStylusCode(int slot, int code);
    void setStylusAction(int slot, PenButtonAction action);

    // AI Assistant configuration (optional user API key + model)
    QString aiApiKey() const;
    void setAiApiKey(const QString& key);
    QString aiModel() const;
    void setAiModel(const QString& model);

private:
    mutable QSettings m_settings;
};
