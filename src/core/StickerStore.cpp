#include "core/StickerStore.h"
#include "canvas/CanvasRenderer.h"
#include "core/StrokeMath.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>

namespace {
QString stickerFilePath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + "/stickers.json";
}

QJsonObject strokeToJson(const Stroke& s) {
    QJsonObject obj;
    obj["color"] = s.color.name();
    obj["baseWidth"] = s.baseWidth;
    obj["penType"] = static_cast<int>(s.penType);
    obj["pressureSensitivity"] = s.pressureSensitivity;
    obj["markerShape"] = static_cast<int>(s.markerShape);
    obj["lineStyle"] = static_cast<int>(s.lineStyle);
    obj["shapeKind"] = static_cast<int>(s.shapeKind);
    if (s.shapeKind == StrokeShapeKind::Rectangle || s.shapeKind == StrokeShapeKind::Ellipse) {
        obj["cx"] = s.shapeCenterMm.x();
        obj["cy"] = s.shapeCenterMm.y();
        obj["hw"] = s.shapeHalfW;
        obj["hh"] = s.shapeHalfH;
        obj["ang"] = s.shapeAngleRad;
    }
    QJsonArray pts;
    for (const StrokePoint& pt : s.points) {
        QJsonArray p;
        p.append(pt.pos.x());
        p.append(pt.pos.y());
        p.append(pt.pressure);
        pts.append(p);
    }
    obj["pts"] = pts;
    return obj;
}

Stroke strokeFromJson(const QJsonObject& obj) {
    Stroke s;
    const QColor c(obj["color"].toString("#1F2937"));
    s.color = c.isValid() ? c : QColor("#1F2937");
    s.baseWidth = std::clamp(obj["baseWidth"].toDouble(0.65), 0.15, 12.0);
    s.penType = static_cast<PenType>(std::clamp(obj["penType"].toInt(0), 0, 3));
    s.pressureSensitivity = std::clamp(obj["pressureSensitivity"].toDouble(0.5), 0.0, 1.0);
    s.markerShape = static_cast<MarkerShape>(std::clamp(obj["markerShape"].toInt(1), 0, 2));
    s.lineStyle = static_cast<LineStyle>(std::clamp(obj["lineStyle"].toInt(0), 0, 2));
    s.shapeKind = static_cast<StrokeShapeKind>(std::clamp(obj["shapeKind"].toInt(0), 0, 3));
    if (s.shapeKind == StrokeShapeKind::Rectangle || s.shapeKind == StrokeShapeKind::Ellipse) {
        s.shapeCenterMm = QPointF(obj["cx"].toDouble(), obj["cy"].toDouble());
        s.shapeHalfW = obj["hw"].toDouble();
        s.shapeHalfH = obj["hh"].toDouble();
        s.shapeAngleRad = obj["ang"].toDouble();
    }
    const QJsonArray pts = obj["pts"].toArray();
    s.points.reserve(static_cast<size_t>(pts.size()));
    for (const QJsonValue& v : pts) {
        const QJsonArray p = v.toArray();
        if (p.size() >= 3) {
            s.points.push_back(StrokePoint{QPointF(p[0].toDouble(), p[1].toDouble()),
                                           std::clamp(p[2].toDouble(0.5), 0.0, 1.0)});
        }
    }
    StrokeMath::recomputeBounds(s);
    return s;
}
} // namespace

namespace StickerStore {

QList<Sticker> loadAll() {
    QList<Sticker> out;
    QFile f(stickerFilePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return out;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isArray()) {
        return out;
    }
    for (const QJsonValue& v : doc.array()) {
        const QJsonObject obj = v.toObject();
        Sticker st;
        st.id = obj["id"].toString();
        const QJsonArray arr = obj["strokes"].toArray();
        st.strokes.reserve(static_cast<size_t>(arr.size()));
        bool first = true;
        for (const QJsonValue& sv : arr) {
            Stroke s = strokeFromJson(sv.toObject());
            if (!s.points.empty()) {
                const QRectF b = StrokeMath::paddedBoundsMm(s);
                st.boundsMm = first ? b : st.boundsMm.united(b);
                first = false;
                st.strokes.push_back(std::move(s));
            }
        }
        if (!st.strokes.empty()) {
            out.append(std::move(st));
        }
    }
    return out;
}

bool saveAll(const QList<Sticker>& stickers) {
    QJsonArray root;
    for (const Sticker& st : stickers) {
        QJsonObject obj;
        obj["id"] = st.id;
        QJsonArray arr;
        for (const Stroke& s : st.strokes) {
            arr.append(strokeToJson(s));
        }
        obj["strokes"] = arr;
        root.append(obj);
    }
    QFile f(stickerFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return true;
}

Sticker createFromStrokes(const std::vector<Stroke>& strokes) {
    Sticker st;
    st.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (strokes.empty()) {
        return st;
    }

    QRectF totalBounds;
    for (size_t i = 0; i < strokes.size(); ++i) {
        const QRectF b = StrokeMath::paddedBoundsMm(strokes[i]);
        totalBounds = (i == 0) ? b : totalBounds.united(b);
    }
    const QPointF center = totalBounds.center();

    st.strokes.reserve(strokes.size());
    bool first = true;
    for (const Stroke& src : strokes) {
        Stroke copy = src;
        for (StrokePoint& pt : copy.points) {
            pt.pos -= center;
        }
        copy.boundsMm.translate(-center);
        if (copy.shapeKind == StrokeShapeKind::Rectangle ||
            copy.shapeKind == StrokeShapeKind::Ellipse) {
            copy.shapeCenterMm -= center;
        }
        const QRectF b = StrokeMath::paddedBoundsMm(copy);
        st.boundsMm = first ? b : st.boundsMm.united(b);
        first = false;
        st.strokes.push_back(std::move(copy));
    }
    return st;
}

QPixmap renderThumbnail(const Sticker& sticker, int sizeLogical) {
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(sizeLogical * dpr), static_cast<int>(sizeLogical * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    if (sticker.strokes.empty() || sticker.boundsMm.isEmpty()) {
        return pm;
    }

    const qreal padPx = 8.0;
    const qreal avail = std::max(8.0, sizeLogical - 2.0 * padPx);
    const qreal wMm = std::max(1.0, sticker.boundsMm.width());
    const qreal hMm = std::max(1.0, sticker.boundsMm.height());
    const qreal ppm = std::min(avail / wMm, avail / hMm);

    const QPointF origin =
        QPointF(sizeLogical * 0.5, sizeLogical * 0.5) - sticker.boundsMm.center() * ppm;

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    // Markers underneath, Pen ink on top.
    for (const Stroke& s : sticker.strokes) {
        if (s.penType == PenType::Highlighter) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    for (const Stroke& s : sticker.strokes) {
        if (s.penType != PenType::Highlighter) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    return pm;
}

} // namespace StickerStore
