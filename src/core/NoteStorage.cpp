#include "core/NoteStorage.h"
#include "canvas/CanvasRenderer.h"
#include "core/PdfRenderUtil.h"
#include "core/StrokeMath.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>
#include <QUuid>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <map>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#ifndef FILE_ATTRIBUTE_PINNED
#define FILE_ATTRIBUTE_PINNED 0x00080000
#endif
#ifndef FILE_ATTRIBUTE_UNPINNED
#define FILE_ATTRIBUTE_UNPINNED 0x00100000
#endif
#ifndef FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS 0x00400000
#endif
#endif

namespace {
constexpr char kNoteZlibMagic[4] = {'N', 'T', 'Z', '1'};
constexpr int kLoadPdfEagerPages = 6;
constexpr int kLoadPdfOverviewMaxDimPx = 1050;

// Serializes a compact binary container:
//   [4B "NTZ1"][4B big-endian headerLen][headerJsonBytes][qCompress(bodyJsonBytes, 6)]
// Library cards read ONLY headerJsonBytes (~5-10 KB) without ever decompressing strokes!
QByteArray packCompressedNote(const QJsonObject& headerObj, const QJsonObject& bodyObj) {
    const QByteArray headerBytes = QJsonDocument(headerObj).toJson(QJsonDocument::Compact);
    const QByteArray bodyRaw = QJsonDocument(bodyObj).toJson(QJsonDocument::Compact);
    const QByteArray bodyCompressed = qCompress(bodyRaw, 6);

    QByteArray out;
    out.reserve(8 + headerBytes.size() + bodyCompressed.size());
    out.append(kNoteZlibMagic, 4);
    uchar lenBuf[4];
    qToBigEndian<quint32>(static_cast<quint32>(headerBytes.size()), lenBuf);
    out.append(reinterpret_cast<const char*>(lenBuf), 4);
    out.append(headerBytes);
    out.append(bodyCompressed);
    return out;
}

bool isCompressedNoteHeader(const QByteArray& prefix) {
    return prefix.size() >= 8 &&
           prefix[0] == kNoteZlibMagic[0] && prefix[1] == kNoteZlibMagic[1] &&
           prefix[2] == kNoteZlibMagic[2] && prefix[3] == kNoteZlibMagic[3];
}

bool readCompressedNoteParts(QFile& f, QJsonObject& outHeader, QByteArray* outBodyCompressed,
                             bool loadBody) {
    const QByteArray head8 = f.read(8);
    if (!isCompressedNoteHeader(head8)) {
        return false;
    }
    const quint32 headerLen = qFromBigEndian<quint32>(
        reinterpret_cast<const uchar*>(head8.constData() + 4));
    if (headerLen == 0 || headerLen > 64u * 1024u * 1024u) {
        return false;
    }
    const QByteArray headerBytes = f.read(static_cast<qint64>(headerLen));
    if (headerBytes.size() != static_cast<qsizetype>(headerLen)) {
        return false;
    }
    const QJsonDocument hdoc = QJsonDocument::fromJson(headerBytes);
    if (!hdoc.isObject()) {
        return false;
    }
    outHeader = hdoc.object();
    if (loadBody && outBodyCompressed) {
        *outBodyCompressed = f.readAll();
    }
    return true;
}

QJsonObject strokeToJson(const Stroke& s) {
    QJsonObject obj;
    obj["c"] = s.color.name();
    obj["w"] = std::round(s.baseWidth * 100.0) / 100.0;
    if (s.penType != PenType::Stylus) {
        obj["t"] = static_cast<int>(s.penType);
    }
    if (std::abs(s.pressureSensitivity - 0.5) > 0.005) {
        obj["ps"] = std::round(s.pressureSensitivity * 100.0) / 100.0;
    }
    if (s.markerShape != MarkerShape::Chisel) {
        obj["ms"] = static_cast<int>(s.markerShape);
    }
    if (s.lineStyle != LineStyle::Solid) {
        obj["ls"] = static_cast<int>(s.lineStyle);
    }
    if (s.shapeKind != StrokeShapeKind::Freehand) {
        obj["sk"] = static_cast<int>(s.shapeKind);
        if (s.shapeKind == StrokeShapeKind::Rectangle || s.shapeKind == StrokeShapeKind::Ellipse) {
            obj["cx"] = std::round(s.shapeCenterMm.x() * 100.0) / 100.0;
            obj["cy"] = std::round(s.shapeCenterMm.y() * 100.0) / 100.0;
            obj["hw"] = std::round(s.shapeHalfW * 100.0) / 100.0;
            obj["hh"] = std::round(s.shapeHalfH * 100.0) / 100.0;
            obj["ang"] = std::round(s.shapeAngleRad * 10000.0) / 10000.0;
        }
    }
    if (!s.audioRecordingId.isEmpty()) {
        obj["aid"] = s.audioRecordingId;
        obj["as"] = s.audioStartMs;
        obj["ae"] = s.audioEndMs;
    }
    QJsonArray pts;
    for (const StrokePoint& pt : s.points) {
        QJsonArray p;
        p.append(std::round(pt.pos.x() * 1000.0) / 1000.0);
        p.append(std::round(pt.pos.y() * 1000.0) / 1000.0);
        p.append(std::round(pt.pressure * 100.0) / 100.0);
        if (pt.audioTimeMs >= 0) {
            p.append(static_cast<double>(pt.audioTimeMs));
        }
        pts.append(p);
    }
    obj["pts"] = pts;
    return obj;
}

Stroke strokeFromJson(const QJsonObject& obj) {
    Stroke s;
    const QColor c(obj["c"].toString("#1F2937"));
    s.color = c.isValid() ? c : QColor("#1F2937");
    s.baseWidth = std::clamp(obj["w"].toDouble(0.65), 0.15, 12.0);
    s.penType = static_cast<PenType>(std::clamp(obj["t"].toInt(0), 0, 3));
    s.pressureSensitivity = std::clamp(obj["ps"].toDouble(0.5), 0.0, 1.0);
    s.markerShape = static_cast<MarkerShape>(std::clamp(obj["ms"].toInt(1), 0, 2));
    s.lineStyle = static_cast<LineStyle>(std::clamp(obj["ls"].toInt(0), 0, 2));
    s.shapeKind = static_cast<StrokeShapeKind>(std::clamp(obj["sk"].toInt(0), 0, 3));
    if (s.shapeKind == StrokeShapeKind::Rectangle || s.shapeKind == StrokeShapeKind::Ellipse) {
        s.shapeCenterMm = QPointF(obj["cx"].toDouble(), obj["cy"].toDouble());
        s.shapeHalfW = obj["hw"].toDouble();
        s.shapeHalfH = obj["hh"].toDouble();
        s.shapeAngleRad = obj["ang"].toDouble();
    }
    s.audioRecordingId = obj["aid"].toString();
    s.audioStartMs = static_cast<qint64>(obj["as"].toDouble(-1.0));
    s.audioEndMs = static_cast<qint64>(obj["ae"].toDouble(-1.0));
    const QJsonArray pts = obj["pts"].toArray();
    s.points.reserve(static_cast<size_t>(pts.size()));
    for (const QJsonValue& v : pts) {
        const QJsonArray p = v.toArray();
        if (p.size() >= 3) {
            const qint64 tMs = (p.size() >= 4) ? static_cast<qint64>(p[3].toDouble(-1.0)) : -1;
            s.points.push_back(StrokePoint{QPointF(p[0].toDouble(), p[1].toDouble()),
                                           std::clamp(p[2].toDouble(0.5), 0.0, 1.0),
                                           tMs});
        }
    }
    StrokeMath::recomputeBounds(s);
    return s;
}

QString ensurePdfAssetInFolder(const QString& noteDirPath, const QString& sourcePdfPath) {
    if (sourcePdfPath.isEmpty()) {
        return {};
    }
    QDir noteDir(noteDirPath);
    QFileInfo srcInfo(sourcePdfPath);
    if (!srcInfo.exists()) {
        // Might already be a relative path inside noteDir!
        const QString resolved = noteDir.filePath(sourcePdfPath);
        if (QFileInfo::exists(resolved)) {
            return QDir::cleanPath(noteDir.relativeFilePath(resolved));
        }
        return {};
    }

    const QString assetsDirPath = noteDir.filePath(".assets");
    QDir().mkpath(assetsDirPath);

    // If source is already inside this folder's .assets, reuse it directly.
    const QString cleanSrc = QDir::cleanPath(srcInfo.absoluteFilePath());
    const QString cleanAssets = QDir::cleanPath(QFileInfo(assetsDirPath).absoluteFilePath());
    if (cleanSrc.startsWith(cleanAssets + "/", Qt::CaseInsensitive)) {
        return ".assets/" + srcInfo.fileName();
    }

    // Hash file size + path/first bytes for stable deduplicated asset filename.
    QCryptographicHash hash(QCryptographicHash::Sha1);
    QFile f(cleanSrc);
    if (f.open(QIODevice::ReadOnly)) {
        hash.addData(f.read(65536));
        hash.addData(QByteArray::number(f.size()));
    } else {
        hash.addData(cleanSrc.toUtf8());
    }
    const QString shortHash = QString::fromLatin1(hash.result().toHex().left(10));
    const QString safeBase = NoteStorage::sanitizeFileName(srcInfo.completeBaseName()).left(32);
    const QString assetRel = QString(".assets/%1_%2.pdf").arg(safeBase, shortHash);
    const QString assetAbs = noteDir.filePath(assetRel);

    if (!QFileInfo::exists(assetAbs)) {
        QFile::copy(cleanSrc, assetAbs);
    }
    return assetRel;
}

QString ensureAudioAssetInFolder(const QString& noteDirPath, const QString& sourceAudioPath) {
    if (sourceAudioPath.isEmpty()) {
        return {};
    }
    QDir noteDir(noteDirPath);
    QFileInfo srcInfo(sourceAudioPath);
    if (!srcInfo.exists()) {
        const QString resolved = noteDir.filePath(sourceAudioPath);
        if (QFileInfo::exists(resolved)) {
            return QDir::cleanPath(noteDir.relativeFilePath(resolved));
        }
        return {};
    }
    const QString assetsDirPath = noteDir.filePath(".assets");
    QDir().mkpath(assetsDirPath);

    const QString cleanSrc = QDir::cleanPath(srcInfo.absoluteFilePath());
    const QString cleanAssets = QDir::cleanPath(QFileInfo(assetsDirPath).absoluteFilePath());
    if (cleanSrc.startsWith(cleanAssets + "/", Qt::CaseInsensitive)) {
        return ".assets/" + srcInfo.fileName();
    }

    const QString assetRel = ".assets/" + srcInfo.fileName();
    const QString assetAbs = noteDir.filePath(assetRel);
    if (!QFileInfo::exists(assetAbs)) {
        QFile::copy(cleanSrc, assetAbs);
    }
    return assetRel;
}

// Saves a pasted/imported raster image once into deduplicated .assets/ (JPEG q88 for opaque
// images -> 5-15x smaller than inline base64 PNG; PNG only when real transparency is present!).
// Uses a thread-safe (assetsDir, cacheKey) lookup so repeated autosaves take 0 ms with ZERO re-encoding!
QString ensureImageAssetInFolder(const QString& noteDirPath, const CanvasImage& ci) {
    QDir noteDir(noteDirPath);
    const QString assetsDirPath = noteDir.filePath(".assets");
    QDir().mkpath(assetsDirPath);
    const QString cleanAssets = QDir::cleanPath(QFileInfo(assetsDirPath).absoluteFilePath());

    // Fast path 1: already saved inside this folder's .assets/ (or exists in another folder for moveNote)
    if (!ci.imageAssetPath.isEmpty()) {
        QFileInfo srcInfo(ci.imageAssetPath);
        if (!srcInfo.exists()) {
            const QString resolved = noteDir.filePath(ci.imageAssetPath);
            if (QFileInfo::exists(resolved)) {
                return QDir::cleanPath(noteDir.relativeFilePath(resolved));
            }
        } else {
            const QString cleanSrc = QDir::cleanPath(srcInfo.absoluteFilePath());
            if (cleanSrc.startsWith(cleanAssets + "/", Qt::CaseInsensitive)) {
                return ".assets/" + srcInfo.fileName();
            }
            const QString assetRel = ".assets/" + srcInfo.fileName();
            const QString assetAbs = noteDir.filePath(assetRel);
            if (!QFileInfo::exists(assetAbs)) {
                QFile::copy(cleanSrc, assetAbs);
            }
            if (QFileInfo::exists(assetAbs)) {
                return assetRel;
            }
        }
    }

    if (ci.image.isNull()) {
        return {};
    }

    // Fast path 2: immutable QImage::cacheKey() hit -> 0 ms lookup on repeated autosaves!
    static QMutex s_imgAssetMutex;
    static QHash<QPair<QString, qint64>, QString> s_imgAssetCache;
    const QPair<QString, qint64> cacheId(cleanAssets.toLower(), ci.image.cacheKey());
    {
        QMutexLocker lk(&s_imgAssetMutex);
        const auto it = s_imgAssetCache.constFind(cacheId);
        if (it != s_imgAssetCache.constEnd()) {
            const QString rel = it.value();
            if (QFileInfo::exists(noteDir.filePath(rel))) {
                return rel;
            }
        }
    }

    // First-time encode: JPEG q88 for opaque RGB32 images (tiny!), PNG only when alpha is used.
    const bool opaque = (ci.image.format() == QImage::Format_RGB32) || !ci.image.hasAlphaChannel();
    QByteArray encoded;
    {
        QBuffer buf(&encoded);
        buf.open(QIODevice::WriteOnly);
        if (opaque) {
            ci.image.save(&buf, "JPEG", 95);
        } else {
            ci.image.save(&buf, "PNG");
        }
    }
    if (encoded.isEmpty()) {
        return {};
    }

    const QString hashHex = QString::fromLatin1(
        QCryptographicHash::hash(encoded, QCryptographicHash::Sha1).toHex().left(14));
    const QString ext = opaque ? QStringLiteral(".jpg") : QStringLiteral(".png");
    const QString assetRel = QStringLiteral(".assets/img_") + hashHex + ext;
    const QString assetAbs = noteDir.filePath(assetRel);

    if (!QFileInfo::exists(assetAbs)) {
        QSaveFile sf(assetAbs);
        if (sf.open(QIODevice::WriteOnly)) {
            sf.write(encoded);
            sf.commit();
        }
    }

    if (QFileInfo::exists(assetAbs)) {
        QMutexLocker lk(&s_imgAssetMutex);
        if (s_imgAssetCache.size() > 512) {
            s_imgAssetCache.clear();
        }
        s_imgAssetCache.insert(cacheId, assetRel);
        return assetRel;
    }
    return {};
}

QByteArray renderThumbnailBytes(const NoteDocument& doc) {
    constexpr int w = 240;
    constexpr int h = 280;
    QImage img(w, h, QImage::Format_RGB32);
    const bool finite0 = (doc.paperMode == PaperMode::A4 || doc.paperMode == PaperMode::Custom) &&
                         !doc.pageStyles.empty();
    const QColor thumbBg = (finite0 && doc.pageStyles[0].hasBgColor)
                               ? doc.pageStyles[0].bgColor : doc.paperBgColor;
    const PaperPattern thumbPat = (finite0 && doc.pageStyles[0].hasPattern)
                                      ? doc.pageStyles[0].pattern : doc.paperPattern;
    const QColor thumbPatCol = (finite0 && doc.pageStyles[0].hasPatternColor)
                                   ? doc.pageStyles[0].patternColor : doc.patternColor;
    img.fill(thumbBg);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Determine content viewport to preview cleanly.
    QRectF contentBox;
    bool hasContent = false;
    for (const Stroke& s : doc.strokes) {
        const QRectF b = StrokeMath::paddedBoundsMm(s);
        contentBox = hasContent ? contentBox.united(b) : b;
        hasContent = true;
    }
    for (const CanvasImage& ci : doc.images) {
        const qreal d = std::hypot(ci.halfW, ci.halfH);
        const QRectF b(ci.centerMm.x() - d, ci.centerMm.y() - d, d * 2.0, d * 2.0);
        contentBox = hasContent ? contentBox.united(b) : b;
        hasContent = true;
    }

    QRectF viewMm;
    if (hasContent && !contentBox.isEmpty()) {
        // Frame the top/first region cleanly rather than shrinking huge infinite notes to specks.
        const qreal maxSpanW = std::min(std::max(contentBox.width() * 1.18, 120.0), 260.0);
        const qreal maxSpanH = maxSpanW * (static_cast<qreal>(h) / w);
        const qreal left = contentBox.center().x() - maxSpanW * 0.5;
        const qreal top = contentBox.top() - 8.0;
        viewMm = QRectF(left, top, maxSpanW, maxSpanH);
    } else {
        viewMm = QRectF(0.0, 0.0, 160.0, 160.0 * (static_cast<qreal>(h) / w));
    }

    const qreal ppm = w / std::max(1.0, viewMm.width());
    const QPointF origin = -viewMm.topLeft() * ppm;

    CanvasRenderer::drawPattern(p, PaperMode::Infinite, thumbPat, origin, ppm,
                                viewMm, doc.pageWidthMm, doc.pageHeightMm, false, thumbPatCol);

    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (const CanvasImage& ci : doc.images) {
        if (ci.image.isNull()) continue;
        p.save();
        p.translate(origin + ci.centerMm * ppm);
        p.rotate(ci.angleRad * (180.0 / 3.14159265358979323846));
        const QRectF dst(-ci.halfW * ppm, -ci.halfH * ppm, ci.halfW * 2.0 * ppm, ci.halfH * 2.0 * ppm);
        p.drawImage(dst, ci.image);
        p.restore();
    }

    for (const Stroke& s : doc.strokes) {
        if (s.penType == PenType::Highlighter && viewMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }
    for (const Stroke& s : doc.strokes) {
        if (s.penType != PenType::Highlighter && viewMm.intersects(StrokeMath::paddedBoundsMm(s))) {
            CanvasRenderer::drawStroke(p, s, origin, ppm);
        }
    }

    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPEG", 82);
    return bytes;
}

QString encodeCoverImageBase64(const QImage& source, int maxW, int maxH) {
    if (source.isNull()) {
        return {};
    }
    QImage scaled = source;
    if (scaled.width() > maxW || scaled.height() > maxH) {
        scaled = scaled.scaled(maxW, maxH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    // Flatten onto white before JPEG compression so transparent PNGs never turn black.
    QImage flat(scaled.size(), QImage::Format_RGB32);
    flat.fill(Qt::white);
    {
        QPainter p(&flat);
        p.drawImage(0, 0, scaled);
    }
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    flat.save(&buf, "JPEG", 90);
    return QString::fromLatin1(bytes.toBase64());
}
} // namespace

namespace NoteStorage {

bool ensureRootExists(const QString& rootPath) {
    return QDir().mkpath(rootPath);
}

QString sanitizeFileName(const QString& name) {
    QString s = name.trimmed();
    s.replace(QRegularExpression(R"([\\/:*?"<>|])"), "_");
    while (s.endsWith('.')) {
        s.chop(1);
    }
    return s.isEmpty() ? QString("Untitled Note") : s;
}

QString uniqueNotePath(const QString& folderPath, const QString& desiredTitle) {
    QDir dir(folderPath);
    dir.mkpath(".");
    const QString base = sanitizeFileName(desiredTitle);
    QString candidate = dir.filePath(base + kNoteExtension);
    int suffix = 2;
    while (QFileInfo::exists(candidate)) {
        candidate = dir.filePath(QString("%1 (%2)%3").arg(base).arg(suffix).arg(kNoteExtension));
        ++suffix;
    }
    return candidate;
}

bool saveNote(const QString& filePath, const NoteDocument& doc) {
    const QFileInfo fi(filePath);
    QDir().mkpath(fi.absolutePath());

    bool hasPdf = false;
    QJsonArray imagesArr;
    for (const CanvasImage& ci : doc.images) {
        QJsonObject imgObj;
        imgObj["cx"] = std::round(ci.centerMm.x() * 100.0) / 100.0;
        imgObj["cy"] = std::round(ci.centerMm.y() * 100.0) / 100.0;
        imgObj["hw"] = std::round(ci.halfW * 100.0) / 100.0;
        imgObj["hh"] = std::round(ci.halfH * 100.0) / 100.0;
        if (std::abs(ci.angleRad) > 1e-5) {
            imgObj["ang"] = std::round(ci.angleRad * 10000.0) / 10000.0;
        }

        if (ci.pdfPage >= 0 && !ci.pdfSourcePath.isEmpty()) {
            const QString assetRel = ensurePdfAssetInFolder(fi.absolutePath(), ci.pdfSourcePath);
            if (!assetRel.isEmpty()) {
                imgObj["pdfAsset"] = assetRel;
                imgObj["pdfPage"] = ci.pdfPage;
                imagesArr.append(imgObj);
                hasPdf = true;
                continue;
            }
        }
        if (!ci.image.isNull() || !ci.imageAssetPath.isEmpty()) {
            const QString imgRel = ensureImageAssetInFolder(fi.absolutePath(), ci);
            if (!imgRel.isEmpty()) {
                imgObj["imgAsset"] = imgRel;
                imagesArr.append(imgObj);
                continue;
            }
            if (!ci.image.isNull()) {
                QByteArray pngBytes;
                QBuffer buf(&pngBytes);
                buf.open(QIODevice::WriteOnly);
                ci.image.save(&buf, "PNG");
                imgObj["png"] = QString::fromLatin1(pngBytes.toBase64());
                imagesArr.append(imgObj);
            }
        }
    }

    // Compact summary header (read alone by LibraryView in < 1 ms without decompressing strokes!)
    QJsonObject header;
    header["version"] = 2;
    header["title"] = doc.title.isEmpty() ? fi.completeBaseName() : doc.title;
    header["updatedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    header["paperMode"] = static_cast<int>(doc.paperMode);
    header["paperPattern"] = static_cast<int>(doc.paperPattern);
    header["paperBgColor"] = doc.paperBgColor.name();
    header["patternColor"] = doc.patternColor.name();
    if (hasPdf) {
        header["hasPdf"] = true;
    }
    header["thumb"] = QString::fromLatin1(renderThumbnailBytes(doc).toBase64());
    if (!doc.coverImage.isNull()) {
        header["cover"] = encodeCoverImageBase64(doc.coverImage, 440, 580);
    }

    // Zlib-compressed body (4-6x smaller on disk!)
    QJsonObject body;
    body["pageWidthMm"] = doc.pageWidthMm;
    body["pageHeightMm"] = doc.pageHeightMm;
    body["pageCount"] = std::max(1, doc.pageCount);
    QJsonArray pageStylesArr;
    for (size_t i = 0; i < doc.pageStyles.size(); ++i) {
        const PageStyleOverride& ov = doc.pageStyles[i];
        if (ov.isDefault()) continue;
        QJsonObject po;
        po["p"] = static_cast<int>(i);
        if (ov.hasPattern) po["pat"] = static_cast<int>(ov.pattern);
        if (ov.hasBgColor) po["bg"] = ov.bgColor.name();
        if (ov.hasPatternColor) po["pc"] = ov.patternColor.name();
        pageStylesArr.append(po);
    }
    if (!pageStylesArr.isEmpty()) {
        body["pageStyles"] = pageStylesArr;
    }
    body["lockTop"] = doc.infiniteLock.blockTop;
    body["lockBottom"] = doc.infiniteLock.blockBottom;
    body["lockLeft"] = doc.infiniteLock.blockLeft;
    body["lockRight"] = doc.infiniteLock.blockRight;
    body["zoom"] = std::round(doc.zoom * 1000.0) / 1000.0;
    body["panX"] = std::round(doc.panMm.x() * 100.0) / 100.0;
    body["panY"] = std::round(doc.panMm.y() * 100.0) / 100.0;

    QJsonArray strokesArr;
    for (const Stroke& s : doc.strokes) {
        if (!s.points.empty()) {
            strokesArr.append(strokeToJson(s));
        }
    }
    body["strokes"] = strokesArr;
    body["images"] = imagesArr;

    QJsonArray audioArr;
    for (const AudioClip& clip : doc.audioClips) {
        if (clip.id.isEmpty() || clip.filePath.isEmpty()) continue;
        const QString rel = ensureAudioAssetInFolder(fi.absolutePath(), clip.filePath);
        if (rel.isEmpty()) continue;
        QJsonObject aObj;
        aObj["id"] = clip.id;
        aObj["title"] = clip.title;
        aObj["asset"] = rel;
        aObj["dur"] = static_cast<double>(clip.durationMs);
        if (clip.createdAt.isValid()) {
            aObj["createdAt"] = clip.createdAt.toUTC().toString(Qt::ISODate);
        }
        audioArr.append(aObj);
    }
    if (!audioArr.isEmpty()) {
        body["audioClips"] = audioArr;
    }

    QJsonArray pinsArr;
    for (const AudioPin& pin : doc.audioPins) {
        if (pin.id.isEmpty() || pin.clipId.isEmpty()) continue;
        QJsonObject pObj;
        pObj["id"] = pin.id;
        pObj["cid"] = pin.clipId;
        pObj["lbl"] = pin.label;
        pObj["dur"] = static_cast<double>(pin.durationMs);
        pObj["x"] = std::round(pin.posMm.x() * 100.0) / 100.0;
        pObj["y"] = std::round(pin.posMm.y() * 100.0) / 100.0;
        pinsArr.append(pObj);
    }
    if (!pinsArr.isEmpty()) {
        body["audioPins"] = pinsArr;
    }

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    out.write(packCompressedNote(header, body));
    const bool committed = out.commit();
    if (committed && detectProviderForPath(filePath) != CloudProvider::None) {
        pinPathForCloudSync(filePath, false);
    }
    return committed;
}

bool loadNote(const QString& filePath, NoteDocument& outDoc) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonObject header;
    QJsonObject root;
    const QByteArray peek = f.peek(8);
    if (isCompressedNoteHeader(peek)) {
        QByteArray bodyCompressed;
        if (!readCompressedNoteParts(f, header, &bodyCompressed, true)) {
            return false;
        }
        const QByteArray bodyRaw = qUncompress(bodyCompressed);
        const QJsonDocument bdoc = QJsonDocument::fromJson(bodyRaw);
        if (!bdoc.isObject()) {
            return false;
        }
        root = bdoc.object();
    } else {
        // Legacy uncompressed JSON note (100% backward compatible)
        const QJsonDocument jdoc = QJsonDocument::fromJson(f.readAll());
        if (!jdoc.isObject()) {
            return false;
        }
        root = jdoc.object();
        header = root;
    }

    const QFileInfo fi(filePath);
    const QDir noteDir(fi.absolutePath());

    outDoc = NoteDocument{};
    outDoc.title = header["title"].toString(fi.completeBaseName());
    outDoc.paperMode = static_cast<PaperMode>(std::clamp(header["paperMode"].toInt(2), 0, 3));
    outDoc.paperPattern = static_cast<PaperPattern>(std::clamp(header["paperPattern"].toInt(1), 0, 3));
    outDoc.pageWidthMm = std::clamp(root["pageWidthMm"].toDouble(210.0), 50.0, 2000.0);
    outDoc.pageHeightMm = std::clamp(root["pageHeightMm"].toDouble(297.0), 50.0, 2000.0);
    outDoc.pageCount = std::clamp(root["pageCount"].toInt(1), 1, 500);
    outDoc.pageStyles.clear();
    const QJsonArray pageStylesArr = root["pageStyles"].toArray();
    for (const QJsonValue& v : pageStylesArr) {
        const QJsonObject po = v.toObject();
        const int pIdx = po["p"].toInt(-1);
        if (pIdx < 0 || pIdx >= 500) continue;
        if (static_cast<int>(outDoc.pageStyles.size()) <= pIdx) {
            outDoc.pageStyles.resize(static_cast<size_t>(pIdx) + 1);
        }
        PageStyleOverride& ov = outDoc.pageStyles[static_cast<size_t>(pIdx)];
        if (po.contains("pat")) {
            ov.hasPattern = true;
            ov.pattern = static_cast<PaperPattern>(std::clamp(po["pat"].toInt(1), 0, 3));
        }
        if (po.contains("bg")) {
            const QColor c(po["bg"].toString());
            if (c.isValid()) {
                ov.hasBgColor = true;
                ov.bgColor = c;
            }
        }
        if (po.contains("pc")) {
            const QColor c(po["pc"].toString());
            if (c.isValid()) {
                ov.hasPatternColor = true;
                ov.patternColor = c;
            }
        }
    }
    if (root.contains("lockTop") || root.contains("lockBottom") ||
        root.contains("lockLeft") || root.contains("lockRight")) {
        outDoc.infiniteLock.blockTop = root["lockTop"].toBool(false);
        outDoc.infiniteLock.blockBottom = root["lockBottom"].toBool(false);
        outDoc.infiniteLock.blockLeft = root["lockLeft"].toBool(false);
        outDoc.infiniteLock.blockRight = root["lockRight"].toBool(false);
    } else {
        // Backwards compatibility with older HalfInfinite / Infinite files
        outDoc.infiniteLock.blockTop = (outDoc.paperMode == PaperMode::HalfInfinite);
        outDoc.infiniteLock.blockBottom = false;
        outDoc.infiniteLock.blockLeft = false;
        outDoc.infiniteLock.blockRight = false;
    }
    const QColor bg(header["paperBgColor"].toString("#FFFFFF"));
    const QColor pat(header["patternColor"].toString("#D0DCEB"));
    outDoc.paperBgColor = bg.isValid() ? bg : QColor("#FFFFFF");
    outDoc.patternColor = pat.isValid() ? pat : QColor("#D0DCEB");
    outDoc.zoom = std::clamp(root["zoom"].toDouble(1.0), 0.25, 8.0);
    outDoc.panMm = QPointF(root["panX"].toDouble(0.0), root["panY"].toDouble(-1e6));
    const QString coverB64 = header["cover"].toString();
    if (!coverB64.isEmpty()) {
        QImage cov;
        if (cov.loadFromData(QByteArray::fromBase64(coverB64.toLatin1()))) {
            outDoc.coverImage = std::move(cov);
        }
    }

    const QJsonArray strokesArr = root["strokes"].toArray();
    outDoc.strokes.reserve(static_cast<size_t>(strokesArr.size()));
    for (const QJsonValue& v : strokesArr) {
        Stroke s = strokeFromJson(v.toObject());
        if (!s.points.empty()) {
            outDoc.strokes.push_back(std::move(s));
        }
    }

    // Share one QPdfDocument instance per PDF asset path across all pasted pages.
    std::map<QString, std::shared_ptr<QPdfDocument>> loadedPdfs;
    const QJsonArray imagesArr = root["images"].toArray();
    outDoc.images.reserve(static_cast<size_t>(imagesArr.size()));
    int eagerPdfCount = 0;

    for (const QJsonValue& v : imagesArr) {
        const QJsonObject obj = v.toObject();
        CanvasImage ci;
        ci.centerMm = QPointF(obj["cx"].toDouble(), obj["cy"].toDouble());
        ci.halfW = std::max(5.0, obj["hw"].toDouble(40.0));
        ci.halfH = std::max(5.0, obj["hh"].toDouble(30.0));
        ci.angleRad = obj["ang"].toDouble(0.0);

        const QString pdfRel = obj["pdfAsset"].toString();
        const int pdfPage = obj["pdfPage"].toInt(-1);
        if (!pdfRel.isEmpty() && pdfPage >= 0) {
            const QString pdfAbs = QDir::cleanPath(noteDir.filePath(pdfRel));
            auto it = loadedPdfs.find(pdfAbs);
            std::shared_ptr<QPdfDocument> pdfDoc;
            if (it != loadedPdfs.end()) {
                pdfDoc = it->second;
            } else {
                auto candidate = std::make_shared<QPdfDocument>();
                if (candidate->load(pdfAbs) == QPdfDocument::Error::None && candidate->pageCount() > 0) {
                    pdfDoc = candidate;
                }
                loadedPdfs[pdfAbs] = pdfDoc;
            }
            if (pdfDoc && pdfPage < pdfDoc->pageCount()) {
                ci.pdfDoc = pdfDoc;
                ci.pdfSourcePath = pdfAbs;
                ci.pdfPage = pdfPage;
                // Eagerly render only the first few PDF pages; remaining pages render lazily on demand!
                if (eagerPdfCount < kLoadPdfEagerPages) {
                    const QSizeF ptSize = pdfDoc->pagePointSize(pdfPage);
                    const qreal maxPt = std::max(ptSize.width(), ptSize.height());
                    const qreal baseScale = std::min(1.8, static_cast<qreal>(kLoadPdfOverviewMaxDimPx) / std::max(1.0, maxPt));
                    const QSize basePx(std::max(1, qRound(ptSize.width() * baseScale)),
                                       std::max(1, qRound(ptSize.height() * baseScale)));
                    QPdfDocumentRenderOptions baseOpts;
                    baseOpts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
                    ci.image = PdfRenderUtil::renderPageWhite(*pdfDoc, pdfPage, basePx, baseOpts);
                }
                ++eagerPdfCount;
                outDoc.images.push_back(std::move(ci));
            }
            continue;
        }

        // New deduplicated .assets/ image format (fast load, tiny storage!)
        const QString imgRel = obj["imgAsset"].toString();
        if (!imgRel.isEmpty()) {
            const QString imgAbs = QDir::cleanPath(noteDir.filePath(imgRel));
            QImage img(imgAbs);
            if (!img.isNull()) {
                ci.image = PdfRenderUtil::optimizeRasterImage(img, 2600);
                ci.imageAssetPath = imgAbs;
                outDoc.images.push_back(std::move(ci));
                continue;
            }
        }

        // Legacy inline base64 PNG fallback (100% backward compatible)
        const QString pngB64 = obj["png"].toString();
        if (!pngB64.isEmpty()) {
            QImage img;
            if (img.loadFromData(QByteArray::fromBase64(pngB64.toLatin1()), "PNG")) {
                ci.image = PdfRenderUtil::optimizeRasterImage(img, 2600);
                outDoc.images.push_back(std::move(ci));
            }
        }
    }

    const QJsonArray audioArr = root["audioClips"].toArray();
    for (const QJsonValue& v : audioArr) {
        const QJsonObject obj = v.toObject();
        const QString rel = obj["asset"].toString();
        const QString id = obj["id"].toString();
        if (rel.isEmpty() || id.isEmpty()) continue;
        const QString absPath = QDir::cleanPath(noteDir.filePath(rel));
        if (!QFileInfo::exists(absPath)) continue;
        AudioClip clip;
        clip.id = id;
        clip.title = obj["title"].toString("Recording");
        clip.filePath = absPath;
        clip.durationMs = static_cast<qint64>(obj["dur"].toDouble(0.0));
        clip.createdAt = QDateTime::fromString(obj["createdAt"].toString(), Qt::ISODate).toLocalTime();
        outDoc.audioClips.push_back(std::move(clip));
    }

    const QJsonArray pinsArr = root["audioPins"].toArray();
    for (const QJsonValue& v : pinsArr) {
        const QJsonObject obj = v.toObject();
        const QString id = obj["id"].toString();
        const QString cid = obj["cid"].toString();
        if (id.isEmpty() || cid.isEmpty()) continue;
        AudioPin pin;
        pin.id = id;
        pin.clipId = cid;
        pin.label = obj["lbl"].toString("Recording");
        pin.durationMs = static_cast<qint64>(obj["dur"].toDouble(0.0));
        pin.posMm = QPointF(obj["x"].toDouble(), obj["y"].toDouble());
        outDoc.audioPins.push_back(std::move(pin));
    }
    return true;
}

NoteSummary readNoteSummary(const QString& filePath) {
    NoteSummary sum;
    const QFileInfo fi(filePath);
    sum.filePath = QDir::cleanPath(fi.absoluteFilePath());
    sum.folderPath = QDir::cleanPath(fi.absolutePath());
    sum.title = fi.completeBaseName();
    sum.modifiedAt = fi.lastModified();

    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return sum;
    }

    QJsonObject root;
    const QByteArray peek = f.peek(8);
    if (isCompressedNoteHeader(peek)) {
        // Ultra-fast path: reads ONLY the ~6 KB summary header — never touches strokes!
        if (!readCompressedNoteParts(f, root, nullptr, false)) {
            return sum;
        }
        sum.hasPdf = root["hasPdf"].toBool(false);
    } else {
        const QJsonDocument jdoc = QJsonDocument::fromJson(f.readAll());
        if (!jdoc.isObject()) {
            return sum;
        }
        root = jdoc.object();
        const QJsonArray imgs = root["images"].toArray();
        for (const QJsonValue& v : imgs) {
            if (!v.toObject()["pdfAsset"].toString().isEmpty()) {
                sum.hasPdf = true;
                break;
            }
        }
    }

    const QString t = root["title"].toString().trimmed();
    if (!t.isEmpty()) {
        sum.title = t;
    }
    const QColor bg(root["paperBgColor"].toString("#FFFFFF"));
    const QColor pat(root["patternColor"].toString("#D0DCEB"));
    if (bg.isValid()) sum.paperBgColor = bg;
    if (pat.isValid()) sum.patternColor = pat;
    sum.paperMode = static_cast<PaperMode>(std::clamp(root["paperMode"].toInt(2), 0, 3));
    sum.paperPattern = static_cast<PaperPattern>(std::clamp(root["paperPattern"].toInt(1), 0, 3));

    const QString thumbB64 = root["thumb"].toString();
    if (!thumbB64.isEmpty()) {
        QPixmap pm;
        if (pm.loadFromData(QByteArray::fromBase64(thumbB64.toLatin1()))) {
            sum.thumbnail = pm;
        }
    }
    const QString coverB64 = root["cover"].toString();
    if (!coverB64.isEmpty()) {
        QPixmap pm;
        if (pm.loadFromData(QByteArray::fromBase64(coverB64.toLatin1()))) {
            sum.coverImage = pm;
        }
    }
    return sum;
}

bool setNoteCover(const QString& filePath, const QImage& coverImage) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray peek = f.peek(8);
    if (isCompressedNoteHeader(peek)) {
        QJsonObject header;
        QByteArray bodyCompressed;
        if (!readCompressedNoteParts(f, header, &bodyCompressed, true)) {
            return false;
        }
        f.close();
        if (coverImage.isNull()) {
            header.remove("cover");
        } else {
            header["cover"] = encodeCoverImageBase64(coverImage, 440, 580);
        }
        const QByteArray headerBytes = QJsonDocument(header).toJson(QJsonDocument::Compact);
        QSaveFile out(filePath);
        if (!out.open(QIODevice::WriteOnly)) {
            return false;
        }
        out.write(kNoteZlibMagic, 4);
        uchar lenBuf[4];
        qToBigEndian<quint32>(static_cast<quint32>(headerBytes.size()), lenBuf);
        out.write(reinterpret_cast<const char*>(lenBuf), 4);
        out.write(headerBytes);
        out.write(bodyCompressed);
        const bool committed = out.commit();
        if (committed && detectProviderForPath(filePath) != CloudProvider::None) {
            pinPathForCloudSync(filePath, false);
        }
        return committed;
    }

    const QJsonDocument jdoc = QJsonDocument::fromJson(f.readAll());
    f.close();
    if (!jdoc.isObject()) {
        return false;
    }
    QJsonObject root = jdoc.object();
    if (coverImage.isNull()) {
        root.remove("cover");
    } else {
        root["cover"] = encodeCoverImageBase64(coverImage, 440, 580);
    }

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    const bool committed = out.commit();
    if (committed && detectProviderForPath(filePath) != CloudProvider::None) {
        pinPathForCloudSync(filePath, false);
    }
    return committed;
}

FolderMeta readFolderMeta(const QString& folderPath) {
    FolderMeta meta;
    const QFileInfo fi(folderPath);
    meta.folderPath = QDir::cleanPath(fi.absoluteFilePath());
    meta.name = fi.fileName();

    // Pick a tasteful deterministic default accent color if none saved yet.
    static const QList<QColor> kPalette = {
        QColor("#2563EB"), QColor("#EA580C"), QColor("#059669"),
        QColor("#7C3AED"), QColor("#0284C7"), QColor("#E11D48")
    };
    const uint h = qHash(meta.name.toLower());
    meta.color = kPalette[static_cast<int>(h % static_cast<uint>(kPalette.size()))];

    // Count direct notes & subfolders cleanly.
    QDir dir(meta.folderPath);
    if (dir.exists()) {
        meta.noteCount = dir.entryList(QStringList{"*" + QString(kNoteExtension)}, QDir::Files).size();
        meta.subfolderCount = listSubfolders(meta.folderPath).size();
    }

    const QString metaPath = dir.filePath(kFolderMetaFile);
    QFile f(metaPath);
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument jdoc = QJsonDocument::fromJson(f.readAll());
        if (jdoc.isObject()) {
            const QJsonObject obj = jdoc.object();
            const QString sym = obj["symbol"].toString().trimmed();
            if (!sym.isEmpty()) {
                meta.symbol = sym;
            }
            const QColor col(obj["color"].toString());
            if (col.isValid()) {
                meta.color = col;
            }
            const QString covB64 = obj["cover"].toString();
            if (!covB64.isEmpty()) {
                QPixmap pm;
                if (pm.loadFromData(QByteArray::fromBase64(covB64.toLatin1()))) {
                    meta.coverImage = pm;
                }
            }
        }
    }
    return meta;
}

bool saveFolderMeta(const QString& folderPath, const QString& symbol,
                    const QColor& color, const QImage& coverImage) {
    QDir dir(folderPath);
    if (!dir.exists()) {
        return false;
    }
    QJsonObject obj;
    obj["symbol"] = symbol.isEmpty() ? QString("folder") : symbol;
    obj["color"] = color.isValid() ? color.name() : QString("#2563EB");
    if (!coverImage.isNull()) {
        obj["cover"] = encodeCoverImageBase64(coverImage, 480, 380);
    }

    const QString metaPath = dir.filePath(kFolderMetaFile);
    QSaveFile out(metaPath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    const bool ok = out.commit();
    if (ok && detectProviderForPath(metaPath) != CloudProvider::None) {
        pinPathForCloudSync(metaPath, false);
    }
    return ok;
}

QList<NoteSummary> listNotes(const QString& folderPath, bool recursive) {
    QList<NoteSummary> list;
    QDir root(folderPath);
    if (!root.exists()) {
        return list;
    }

    const QDirIterator::IteratorFlags flags =
        recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags;
    QDirIterator it(folderPath, QStringList{"*" + QString(kNoteExtension)}, QDir::Files, flags);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.contains("/.assets/") || path.contains("\\.assets\\") ||
            path.contains("/.trash/") || path.contains("\\.trash\\")) {
            continue;
        }
        list.append(readNoteSummary(path));
    }

    std::sort(list.begin(), list.end(), [](const NoteSummary& a, const NoteSummary& b) {
        return a.modifiedAt > b.modifiedAt;
    });
    return list;
}

QStringList listSubfolders(const QString& parentFolder) {
    QStringList out;
    QDir dir(parentFolder);
    if (!dir.exists()) {
        return out;
    }
    const QFileInfoList entries =
        dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& fi : entries) {
        if (fi.fileName().startsWith('.')) {
            continue; // Hide internal .assets directories
        }
        out.append(QDir::cleanPath(fi.absoluteFilePath()));
    }
    return out;
}

bool renameNote(const QString& oldFilePath, const QString& newTitle, QString& outNewFilePath) {
    NoteDocument doc;
    if (!loadNote(oldFilePath, doc)) {
        return false;
    }
    const QFileInfo oldInfo(oldFilePath);
    const QString cleanTitle = newTitle.trimmed().isEmpty() ? oldInfo.completeBaseName() : newTitle.trimmed();
    doc.title = cleanTitle;

    const QString targetDir = oldInfo.absolutePath();
    const QString desiredPath = QDir(targetDir).filePath(sanitizeFileName(cleanTitle) + kNoteExtension);
    QString finalPath = oldFilePath;
    if (QDir::cleanPath(desiredPath).compare(QDir::cleanPath(oldFilePath), Qt::CaseInsensitive) != 0) {
        finalPath = uniqueNotePath(targetDir, cleanTitle);
    }

    if (!saveNote(finalPath, doc)) {
        return false;
    }
    if (QDir::cleanPath(finalPath).compare(QDir::cleanPath(oldFilePath), Qt::CaseInsensitive) != 0) {
        QFile::remove(oldFilePath);
    }
    outNewFilePath = finalPath;
    return true;
}

bool moveNote(const QString& filePath, const QString& targetFolderPath, QString& outNewFilePath) {
    const QFileInfo oldInfo(filePath);
    if (QDir::cleanPath(oldInfo.absolutePath())
            .compare(QDir::cleanPath(targetFolderPath), Qt::CaseInsensitive) == 0) {
        outNewFilePath = filePath;
        return true;
    }
    NoteDocument doc;
    if (!loadNote(filePath, doc)) {
        return false;
    }
    const QString destPath = uniqueNotePath(targetFolderPath, doc.title);
    if (!saveNote(destPath, doc)) {
        return false;
    }
    QFile::remove(filePath);
    outNewFilePath = destPath;
    return true;
}

#ifdef Q_OS_WIN
namespace {
QString winErrorText(DWORD err) {
    if (err == 0) return {};
    LPWSTR buf = nullptr;
    const DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    QString msg = (len > 0 && buf) ? QString::fromWCharArray(buf, static_cast<int>(len)).trimmed()
                                   : QString("Windows error %1").arg(err);
    if (buf) LocalFree(buf);
    return msg;
}

bool winShellDelete(const QString& path, bool toRecycleBin) {
    std::wstring wpath = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    while (wpath.size() > 3 && (wpath.back() == L'\\' || wpath.back() == L'/')) {
        wpath.pop_back();
    }
    wpath.push_back(L'\0'); // SHFileOperationW requires double-null-terminated string
    wpath.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = wpath.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT | (toRecycleBin ? FOF_ALLOWUNDO : 0);
    const int rc = SHFileOperationW(&op);
    return (rc == 0) && !op.fAnyOperationsAborted;
}

void winClearRestrictiveAttrs(const std::wstring& wpath) {
    const DWORD attrs = GetFileAttributesW(wpath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    DWORD clean = attrs & ~(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN |
                            FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_PINNED);
    if (clean == 0) {
        clean = FILE_ATTRIBUTE_NORMAL;
    }
    SetFileAttributesW(wpath.c_str(), clean);
}

// Pure Win32 bottom-up recursive delete: closes every FindFirstFileW handle BEFORE deleting,
// strips ReadOnly/Hidden/Pinned flags, and handles OneDrive CFAPI reparse-point directories!
bool winDeleteTreeNative(const std::wstring& dirPath, DWORD* outLastErr) {
    winClearRestrictiveAttrs(dirPath);

    std::vector<std::wstring> childFiles;
    std::vector<std::wstring> childDirs;

    {
        WIN32_FIND_DATAW fd{};
        const std::wstring pattern = dirPath + L"\\*";
        HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                    continue;
                }
                const std::wstring full = dirPath + L"\\" + fd.cFileName;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    childDirs.push_back(full);
                } else {
                    childFiles.push_back(full);
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind); // Crucial: release directory handle BEFORE removing anything!
        }
    }

    for (const std::wstring& f : childFiles) {
        winClearRestrictiveAttrs(f);
        bool ok = false;
        for (int i = 0; i < 4 && !ok; ++i) {
            if (DeleteFileW(f.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
                ok = true;
            } else {
                if (outLastErr) *outLastErr = GetLastError();
                QThread::msleep(60);
            }
        }
        if (!ok) return false;
    }

    for (const std::wstring& d : childDirs) {
        if (!winDeleteTreeNative(d, outLastErr)) {
            return false;
        }
    }

    winClearRestrictiveAttrs(dirPath);
    for (int i = 0; i < 5; ++i) {
        if (RemoveDirectoryW(dirPath.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND ||
            GetLastError() == ERROR_PATH_NOT_FOUND) {
            return true;
        }
        if (outLastErr) *outLastErr = GetLastError();
        QThread::msleep(80);
    }
    return false;
}
} // namespace
#endif

bool deleteNoteFile(const QString& filePath, QString* outError) {
    if (!QFileInfo::exists(filePath)) {
        return true;
    }
#ifdef Q_OS_WIN
    if (winShellDelete(filePath, true) && !QFileInfo::exists(filePath)) {
        return true;
    }
    const std::wstring wpath = QDir::toNativeSeparators(QFileInfo(filePath).absoluteFilePath()).toStdWString();
    winClearRestrictiveAttrs(wpath);
    DWORD lastErr = 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (DeleteFileW(wpath.c_str()) || !QFileInfo::exists(filePath)) {
            return true;
        }
        lastErr = GetLastError();
        QThread::msleep(80);
    }
    if (outError) *outError = winErrorText(lastErr);
    return !QFileInfo::exists(filePath);
#else
    if (QFile::moveToTrash(filePath)) {
        return true;
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (QFile::remove(filePath)) {
            return true;
        }
        QThread::msleep(80);
    }
    if (outError) *outError = "Could not delete file.";
    return !QFileInfo::exists(filePath);
#endif
}

bool deleteFolder(const QString& folderPath, QString* outError) {
    if (!QDir(folderPath).exists()) {
        return true;
    }
#ifdef Q_OS_WIN
    // 1) Try direct Windows Shell delete (handles OneDrive & accented paths cleanly).
    if (winShellDelete(folderPath, false) && !QDir(folderPath).exists()) {
        return true;
    }
    // 2) Pure Win32 bottom-up deleter (clears ReadOnly/Pinned/Hidden & closes all search handles!).
    std::wstring wpath = QDir::toNativeSeparators(QFileInfo(folderPath).absoluteFilePath()).toStdWString();
    while (wpath.size() > 3 && (wpath.back() == L'\\' || wpath.back() == L'/')) {
        wpath.pop_back();
    }
    DWORD lastErr = 0;
    if (winDeleteTreeNative(wpath, &lastErr) || !QDir(folderPath).exists()) {
        return true;
    }
    if (outError) *outError = winErrorText(lastErr);
    return !QDir(folderPath).exists();
#else
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (QDir(folderPath).removeRecursively()) {
            return true;
        }
        QThread::msleep(100);
    }
    if (outError) *outError = "Could not delete folder.";
    return !QDir(folderPath).exists();
#endif
}

namespace {
constexpr const char* kTrashDirName = ".trash";
constexpr const char* kTrashMetaFile = ".trash_meta.json";

bool movePathRobust(const QString& srcPath, const QString& dstPath, bool isDir, QString* outError) {
    QDir().mkpath(QFileInfo(dstPath).absolutePath());
#ifdef Q_OS_WIN
    const std::wstring wsrc = QDir::toNativeSeparators(QFileInfo(srcPath).absoluteFilePath()).toStdWString();
    const std::wstring wdst = QDir::toNativeSeparators(QFileInfo(dstPath).absoluteFilePath()).toStdWString();
    if (MoveFileExW(wsrc.c_str(), wdst.c_str(), MOVEFILE_COPY_ALLOWED)) {
        return true;
    }
#else
    if (QDir().rename(srcPath, dstPath)) {
        return true;
    }
#endif
    // Fallback for cloud drives that momentarily block direct directory renames: copy + delete!
    if (isDir) {
        QDir().mkpath(dstPath);
        copyNotesTree(srcPath, dstPath);
        if (!deleteFolder(srcPath, outError)) {
            return false;
        }
        return true;
    } else {
        if (QFile::copy(srcPath, dstPath)) {
            return deleteNoteFile(srcPath, outError);
        }
    }
    if (outError && outError->isEmpty()) {
        *outError = "Could not move item to Trash.";
    }
    return false;
}

QString computeRelativeParent(const QString& rootPath, const QString& itemPath) {
    const QString cleanRoot = QDir::cleanPath(QFileInfo(rootPath).absoluteFilePath());
    const QString parentAbs = QDir::cleanPath(QFileInfo(itemPath).absolutePath());
    if (parentAbs.compare(cleanRoot, Qt::CaseInsensitive) == 0) {
        return {};
    }
    const QString rel = QDir(cleanRoot).relativeFilePath(parentAbs);
    return rel.startsWith("..") ? QString() : rel;
}

bool writeTrashMeta(const QString& entryDir, bool isFolder, const QString& itemName,
                    const QString& originalRelParent) {
    QJsonObject meta;
    meta["kind"] = isFolder ? "folder" : "note";
    meta["itemName"] = itemName;
    meta["originalRelParent"] = originalRelParent;
    meta["deletedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    QSaveFile out(QDir(entryDir).filePath(kTrashMetaFile));
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    out.write(QJsonDocument(meta).toJson(QJsonDocument::Compact));
    return out.commit();
}
} // namespace

bool moveNoteToAppTrash(const QString& rootPath, const QString& filePath, QString* outError) {
    const QFileInfo fi(filePath);
    if (!fi.exists()) {
        return true;
    }
    const QString trashRoot = QDir(rootPath).filePath(kTrashDirName);
    const QString entryId = QString("%1_%2")
                                .arg(QDateTime::currentMSecsSinceEpoch())
                                .arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
    const QString entryDir = QDir(trashRoot).filePath(entryId);
    if (!QDir().mkpath(entryDir)) {
        if (outError) *outError = "Could not create Trash directory.";
        return false;
    }
#ifdef Q_OS_WIN
    SetFileAttributesW(QDir::toNativeSeparators(trashRoot).toStdWString().c_str(), FILE_ATTRIBUTE_HIDDEN);
#endif

    // Use moveNote so any referenced .assets/ PDFs travel cleanly into entryDir/.assets/ too!
    QString movedPath;
    if (!moveNote(filePath, entryDir, movedPath)) {
        // Fallback direct file move if note JSON couldn't be parsed
        movedPath = QDir(entryDir).filePath(fi.fileName());
        if (!movePathRobust(filePath, movedPath, false, outError)) {
            deleteFolder(entryDir);
            return false;
        }
    }

    writeTrashMeta(entryDir, false, QFileInfo(movedPath).fileName(),
                   computeRelativeParent(rootPath, filePath));
    return true;
}

bool moveFolderToAppTrash(const QString& rootPath, const QString& folderPath, QString* outError) {
    const QFileInfo fi(folderPath);
    if (!QDir(folderPath).exists()) {
        return true;
    }
    const QString trashRoot = QDir(rootPath).filePath(kTrashDirName);
    const QString entryId = QString("%1_%2")
                                .arg(QDateTime::currentMSecsSinceEpoch())
                                .arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
    const QString entryDir = QDir(trashRoot).filePath(entryId);
    if (!QDir().mkpath(entryDir)) {
        if (outError) *outError = "Could not create Trash directory.";
        return false;
    }
#ifdef Q_OS_WIN
    SetFileAttributesW(QDir::toNativeSeparators(trashRoot).toStdWString().c_str(), FILE_ATTRIBUTE_HIDDEN);
#endif

    const QString destFolder = QDir(entryDir).filePath(fi.fileName());
    if (!movePathRobust(folderPath, destFolder, true, outError)) {
        deleteFolder(entryDir);
        return false;
    }

    writeTrashMeta(entryDir, true, fi.fileName(), computeRelativeParent(rootPath, folderPath));
    return true;
}

QList<TrashedItem> listTrashItems(const QString& rootPath) {
    QList<TrashedItem> out;
    const QDir trashDir(QDir(rootPath).filePath(kTrashDirName));
    if (!trashDir.exists()) {
        return out;
    }

    const QFileInfoList entries =
        trashDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
    for (const QFileInfo& entryFi : entries) {
        const QString entryDir = QDir::cleanPath(entryFi.absoluteFilePath());
        QFile mf(QDir(entryDir).filePath(kTrashMetaFile));
        if (!mf.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonDocument jdoc = QJsonDocument::fromJson(mf.readAll());
        if (!jdoc.isObject()) {
            continue;
        }
        const QJsonObject obj = jdoc.object();
        const QString itemName = obj["itemName"].toString();
        if (itemName.isEmpty()) {
            continue;
        }
        const QString stored = QDir::cleanPath(QDir(entryDir).filePath(itemName));
        if (!QFileInfo::exists(stored)) {
            continue;
        }

        TrashedItem item;
        item.trashEntryDir = entryDir;
        item.storedPath = stored;
        item.isFolder = (obj["kind"].toString() == "folder");
        item.originalRelParent = obj["originalRelParent"].toString();
        item.deletedAt = QDateTime::fromString(obj["deletedAt"].toString(), Qt::ISODate).toLocalTime();
        if (!item.deletedAt.isValid()) {
            item.deletedAt = entryFi.lastModified();
        }

        if (item.isFolder) {
            item.folderMeta = readFolderMeta(stored);
        } else {
            item.noteSummary = readNoteSummary(stored);
        }
        out.append(std::move(item));
    }

    std::sort(out.begin(), out.end(), [](const TrashedItem& a, const TrashedItem& b) {
        return a.deletedAt > b.deletedAt;
    });
    return out;
}

bool restoreTrashItem(const QString& rootPath, const TrashedItem& item, QString* outError) {
    if (!QFileInfo::exists(item.storedPath)) {
        deleteFolder(item.trashEntryDir);
        return true;
    }

    const QString targetParent = item.originalRelParent.isEmpty()
                                     ? QDir::cleanPath(rootPath)
                                     : QDir::cleanPath(QDir(rootPath).filePath(item.originalRelParent));
    QDir().mkpath(targetParent);

    if (!item.isFolder) {
        QString restoredPath;
        if (!moveNote(item.storedPath, targetParent, restoredPath)) {
            const QString dest = uniqueNotePath(targetParent, QFileInfo(item.storedPath).completeBaseName());
            if (!movePathRobust(item.storedPath, dest, false, outError)) {
                return false;
            }
        }
        deleteFolder(item.trashEntryDir);
        return true;
    }

    // Restoring a folder: pick a non-colliding folder name if one already exists there.
    const QString baseName = QFileInfo(item.storedPath).fileName();
    QString destFolder = QDir(targetParent).filePath(baseName);
    int suffix = 2;
    while (QDir(destFolder).exists()) {
        destFolder = QDir(targetParent).filePath(QString("%1 (%2)").arg(baseName).arg(suffix++));
    }
    if (!movePathRobust(item.storedPath, destFolder, true, outError)) {
        return false;
    }
    deleteFolder(item.trashEntryDir);
    return true;
}

bool permanentlyDeleteTrashItem(const TrashedItem& item, QString* outError) {
    return deleteFolder(item.trashEntryDir, outError);
}

bool emptyAppTrash(const QString& rootPath, QString* outError) {
    const QString trashRoot = QDir(rootPath).filePath(kTrashDirName);
    if (!QDir(trashRoot).exists()) {
        return true;
    }
    const QList<TrashedItem> items = listTrashItems(rootPath);
    bool allOk = true;
    for (const TrashedItem& it : items) {
        if (!deleteFolder(it.trashEntryDir, outError)) {
            allOk = false;
        }
    }
    // Also clean up any leftover orphaned directories inside .trash
    const QFileInfoList rem = QDir(trashRoot).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : rem) {
        if (fi.isDir()) {
            if (!deleteFolder(fi.absoluteFilePath(), outError)) allOk = false;
        } else {
            if (!deleteNoteFile(fi.absoluteFilePath(), outError)) allOk = false;
        }
    }
    return allOk;
}

namespace {
bool isAnyProcessRunning(const QStringList& exeNames) {
#ifdef Q_OS_WIN
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            const QString cur = QString::fromWCharArray(pe.szExeFile);
            for (const QString& target : exeNames) {
                if (cur.compare(target, Qt::CaseInsensitive) == 0) {
                    found = true;
                    break;
                }
            }
            if (found) break;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
#else
    (void)exeNames;
    return false;
#endif
}

QStringList detectDropboxRoots() {
    QStringList roots;
    const QStringList infoFiles = {
        QDir(qEnvironmentVariable("APPDATA")).filePath("Dropbox/info.json"),
        QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Dropbox/info.json")
    };
    for (const QString& infoPath : infoFiles) {
        QFile f(infoPath);
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonDocument jdoc = QJsonDocument::fromJson(f.readAll());
        if (!jdoc.isObject()) continue;
        const QJsonObject obj = jdoc.object();
        for (const QString& key : {"personal", "business"}) {
            const QString p = obj[key].toObject()["path"].toString().trimmed();
            if (!p.isEmpty() && QDir(p).exists()) {
                const QString clean = QDir::cleanPath(p);
                if (!roots.contains(clean, Qt::CaseInsensitive)) {
                    roots.append(clean);
                }
            }
        }
    }
    const QString fallback = QDir::cleanPath(QDir::homePath() + "/Dropbox");
    if (QDir(fallback).exists() && !roots.contains(fallback, Qt::CaseInsensitive)) {
        roots.append(fallback);
    }
    return roots;
}

QStringList detectGoogleDriveRoots() {
    QStringList roots;
    // Google Drive for Desktop mounts a virtual drive (e.g. G:\My Drive or G:\Il mio Drive).
    const QStringList localizedNames = {
        "My Drive", "Il mio Drive", "Mon Drive", "Mi unidad", "Meine Ablage", "Meu Drive"
    };
    for (const QFileInfo& drv : QDir::drives()) {
        const QString drvRoot = drv.absoluteFilePath();
        for (const QString& sub : localizedNames) {
            const QString cand = QDir::cleanPath(QDir(drvRoot).filePath(sub));
            if (QDir(cand).exists() && !roots.contains(cand, Qt::CaseInsensitive)) {
                roots.append(cand);
            }
        }
    }
    for (const QString& homeSub : {"Google Drive", "GoogleDrive"}) {
        const QString cand = QDir::cleanPath(QDir::homePath() + "/" + homeSub);
        if (QDir(cand).exists() && !roots.contains(cand, Qt::CaseInsensitive)) {
            roots.append(cand);
        }
    }
    return roots;
}
} // namespace

QString cloudProviderName(CloudProvider provider) {
    switch (provider) {
    case CloudProvider::OneDrive:    return "OneDrive";
    case CloudProvider::GoogleDrive: return "Google Drive";
    case CloudProvider::Dropbox:     return "Dropbox";
    case CloudProvider::ICloudDrive: return "iCloud Drive";
    case CloudProvider::CustomCloud: return "Cloud Folder";
    case CloudProvider::None:
    default:                         return "Local";
    }
}

bool isCloudClientRunning(CloudProvider provider) {
    switch (provider) {
    case CloudProvider::OneDrive:
        return isAnyProcessRunning({"OneDrive.exe"});
    case CloudProvider::GoogleDrive:
        return isAnyProcessRunning({"GoogleDriveFS.exe"});
    case CloudProvider::Dropbox:
        return isAnyProcessRunning({"Dropbox.exe"});
    case CloudProvider::ICloudDrive:
        return isAnyProcessRunning({"iCloudDrive.exe", "iCloudServices.exe"});
    case CloudProvider::CustomCloud:
        return true; // Custom client (MEGA, Proton, Nextcloud, Syncthing, etc.)
    case CloudProvider::None:
    default:
        return false;
    }
}

QList<DetectedCloudDrive> detectCloudDrives() {
    QList<DetectedCloudDrive> out;
    auto addUnique = [&](CloudProvider prov, const QString& name, const QString& root) {
        if (root.trimmed().isEmpty() || !QDir(root).exists()) return;
        const QString clean = QDir::cleanPath(root);
        for (const auto& existing : out) {
            if (existing.rootPath.compare(clean, Qt::CaseInsensitive) == 0) {
                return;
            }
        }
        out.append(DetectedCloudDrive{prov, name, clean, isCloudClientRunning(prov)});
    };

    // 1. OneDrive
    const QStringList odCandidates = {
        qEnvironmentVariable("OneDrive"),
        qEnvironmentVariable("OneDriveConsumer"),
        qEnvironmentVariable("OneDriveCommercial"),
        QDir::homePath() + "/OneDrive"
    };
    for (const QString& c : odCandidates) {
        addUnique(CloudProvider::OneDrive, "OneDrive", c);
    }

    // 2. Google Drive for Desktop
    for (const QString& g : detectGoogleDriveRoots()) {
        addUnique(CloudProvider::GoogleDrive, "Google Drive", g);
    }

    // 3. Dropbox
    for (const QString& d : detectDropboxRoots()) {
        addUnique(CloudProvider::Dropbox, "Dropbox", d);
    }

    // 4. iCloud Drive
    addUnique(CloudProvider::ICloudDrive, "iCloud Drive", QDir::homePath() + "/iCloudDrive");

    return out;
}

CloudProvider detectProviderForPath(const QString& path) {
    if (path.trimmed().isEmpty()) {
        return CloudProvider::None;
    }
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());

    // First match against real detected cloud roots on this PC.
    const QList<DetectedCloudDrive> drives = detectCloudDrives();
    for (const auto& drv : drives) {
        if (clean.compare(drv.rootPath, Qt::CaseInsensitive) == 0 ||
            clean.startsWith(drv.rootPath + "/", Qt::CaseInsensitive)) {
            return drv.provider;
        }
    }

    // Fallback heuristic on path segments (handles custom-named or unmounted cloud folders).
    const QStringList parts = clean.split('/', Qt::SkipEmptyParts);
    for (const QString& seg : parts) {
        if (seg.contains("OneDrive", Qt::CaseInsensitive)) return CloudProvider::OneDrive;
        if (seg.contains("Google Drive", Qt::CaseInsensitive) ||
            seg.compare("My Drive", Qt::CaseInsensitive) == 0 ||
            seg.compare("Il mio Drive", Qt::CaseInsensitive) == 0) {
            return CloudProvider::GoogleDrive;
        }
        if (seg.contains("Dropbox", Qt::CaseInsensitive)) return CloudProvider::Dropbox;
        if (seg.contains("iCloudDrive", Qt::CaseInsensitive) ||
            seg.contains("iCloud Drive", Qt::CaseInsensitive)) {
            return CloudProvider::ICloudDrive;
        }
        if (seg.contains("Nextcloud", Qt::CaseInsensitive) ||
            seg.contains("Proton Drive", Qt::CaseInsensitive) ||
            seg.compare("MEGA", Qt::CaseInsensitive) == 0 ||
            seg.compare("Box", Qt::CaseInsensitive) == 0) {
            return CloudProvider::CustomCloud;
        }
    }
    return CloudProvider::None;
}

bool pinPathForCloudSync(const QString& path, bool recursive) {
#ifdef Q_OS_WIN
    auto pinSingle = [](const QString& p) -> bool {
        const std::wstring wpath = QDir::toNativeSeparators(p).toStdWString();
        const DWORD attrs = GetFileAttributesW(wpath.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            return false;
        }
        const DWORD newAttrs = (attrs | FILE_ATTRIBUTE_PINNED) & ~FILE_ATTRIBUTE_UNPINNED;
        if (newAttrs == attrs) {
            return true;
        }
        return SetFileAttributesW(wpath.c_str(), newAttrs) != 0;
    };

    bool anyOk = pinSingle(path);
    if (recursive && QDir(path).exists()) {
        QDirIterator it(path, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            anyOk = pinSingle(it.next()) || anyOk;
        }
    }
    return anyOk;
#else
    (void)path;
    (void)recursive;
    return false;
#endif
}

CloudSyncStatus inspectCloudSyncStatus(const QString& folderPath, bool syncEnabled) {
    CloudSyncStatus st;
    st.provider = detectProviderForPath(folderPath);
    if (st.provider == CloudProvider::None && syncEnabled) {
        // User explicitly activated sync on a custom synced folder (e.g. MEGA / Syncthing).
        st.provider = CloudProvider::CustomCloud;
    }
    st.providerName = cloudProviderName(st.provider);
    st.insideCloudDrive = (st.provider != CloudProvider::None);
    st.clientRunning = isCloudClientRunning(st.provider);

#ifdef Q_OS_WIN
    if (st.insideCloudDrive && QDir(folderPath).exists()) {
        const std::wstring wpath = QDir::toNativeSeparators(folderPath).toStdWString();
        const DWORD attrs = GetFileAttributesW(wpath.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES) {
            const bool isPinned = (attrs & FILE_ATTRIBUTE_PINNED) != 0;
            const bool isOnlineOnly = (attrs & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_UNPINNED)) != 0;
            st.pinnedLocally = isPinned || !isOnlineOnly;
        }
    }
#else
    if (st.insideCloudDrive && QDir(folderPath).exists()) {
        st.pinnedLocally = true;
    }
#endif

    if (!syncEnabled) {
        st.state = SyncState::LocalOnly;
        st.statusText = st.insideCloudDrive
                            ? QString("Sync paused (%1)").arg(st.providerName)
                            : "Local folder only";
        return st;
    }

    if (!st.clientRunning) {
        st.state = SyncState::ClientNotRunning;
        st.statusText = QString("%1 not running").arg(st.providerName);
        return st;
    }

    if (st.pinnedLocally || st.provider == CloudProvider::Dropbox || st.provider == CloudProvider::CustomCloud) {
        st.state = SyncState::SyncedGreenTick;
        st.statusText = QString("%1 Synced").arg(st.providerName);
    } else {
        st.state = SyncState::SyncingOrUnpinned;
        st.statusText = QString("Syncing %1…").arg(st.providerName);
    }
    return st;
}

int copyNotesTree(const QString& srcFolder, const QString& dstFolder) {
    const QString cleanSrc = QDir::cleanPath(srcFolder);
    const QString cleanDst = QDir::cleanPath(dstFolder);
    if (cleanSrc.compare(cleanDst, Qt::CaseInsensitive) == 0 || !QDir(cleanSrc).exists()) {
        return 0;
    }
    QDir().mkpath(cleanDst);
    int copied = 0;
    QDirIterator it(cleanSrc, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString srcFile = it.next();
        const QString rel = QDir(cleanSrc).relativeFilePath(srcFile);
        const QString dstFile = QDir(cleanDst).filePath(rel);
        QDir().mkpath(QFileInfo(dstFile).absolutePath());
        if (!QFileInfo::exists(dstFile)) {
            if (QFile::copy(srcFile, dstFile)) {
                ++copied;
            }
        }
    }
    if (detectProviderForPath(cleanDst) != CloudProvider::None) {
        pinPathForCloudSync(cleanDst, true);
    }
    return copied;
}

} // namespace NoteStorage
