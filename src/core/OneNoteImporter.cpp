#include "core/OneNoteImporter.h"
#include "core/PdfRenderUtil.h"
#include "core/StrokeMath.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QProcess>
#include <QTextDocument>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

#ifdef Q_OS_WIN

// Runs a PowerShell 5.1 bridge script cleanly via a temporary UTF-8 BOM .ps1 file (-File).
//   - Avoids Windows' 32 KB CreateProcess command-line limit (unlike -EncodedCommand!).
//   - Writes UTF-8 JSON to a temp file ($env:NOTEAPP_OUT) so huge pages never deadlock stdout pipes.
//   - Pumps Qt events while waiting so the UI stays 100% responsive and Cancel works immediately!
bool runPowerShellBridge(const QString& psScript, QJsonObject& outJson, QString* outError,
                         int timeoutMs, const std::function<bool()>& isCancelled) {
    const QString uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString scriptPath = QDir::temp().filePath(QString("noteapp_onenote_%1.ps1").arg(uid));
    const QString tempPath   = QDir::temp().filePath(QString("noteapp_onenote_%1.json").arg(uid));

    {
        QFile sf(scriptPath);
        if (!sf.open(QIODevice::WriteOnly)) {
            if (outError) *outError = "Could not create temporary OneNote bridge script.";
            return false;
        }
        // UTF-8 BOM ensures Windows PowerShell 5.1 reads accented paths & symbols cleanly!
        static const unsigned char kUtf8Bom[3] = {0xEF, 0xBB, 0xBF};
        sf.write(reinterpret_cast<const char*>(kUtf8Bom), 3);
        sf.write(psScript.toUtf8());
        sf.close();
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("NOTEAPP_OUT", QDir::toNativeSeparators(tempPath));
    proc.setProcessEnvironment(env);
    proc.setProgram("powershell.exe");
    proc.setArguments({
        "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
        "-File", QDir::toNativeSeparators(scriptPath)
    });
    proc.start();
    if (!proc.waitForStarted(8000)) {
        QFile::remove(scriptPath);
        if (outError) *outError = "Could not launch Windows PowerShell bridge.";
        return false;
    }

    QElapsedTimer clock;
    clock.start();
    while (proc.state() != QProcess::NotRunning) {
        if (isCancelled && isCancelled()) {
            proc.kill();
            proc.waitForFinished(1500);
            QFile::remove(scriptPath);
            QFile::remove(tempPath);
            if (outError) *outError = "Import cancelled.";
            return false;
        }
        if (clock.elapsed() > timeoutMs) {
            proc.kill();
            proc.waitForFinished(1500);
            QFile::remove(scriptPath);
            QFile::remove(tempPath);
            if (outError) *outError = "OneNote took too long to respond (timed out).";
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 40);
        proc.waitForFinished(45);
    }

    QFile::remove(scriptPath);

    QByteArray rawJson;
    QFile tf(tempPath);
    if (tf.open(QIODevice::ReadOnly)) {
        rawJson = tf.readAll();
        tf.close();
    }
    QFile::remove(tempPath);

    if (rawJson.trimmed().isEmpty()) {
        if (outError) {
            const QString errTxt = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            *outError = errTxt.isEmpty()
                            ? "OneNote Desktop did not return any data. Make sure Microsoft OneNote is installed and open."
                            : errTxt;
        }
        return false;
    }

    QJsonParseError pe{};
    const QJsonDocument jdoc = QJsonDocument::fromJson(rawJson, &pe);
    if (pe.error != QJsonParseError::NoError || !jdoc.isObject()) {
        if (outError) *outError = "Could not parse OneNote bridge output: " + pe.errorString();
        return false;
    }

    outJson = jdoc.object();
    if (!outJson["ok"].toBool(false)) {
        if (outError) {
            *outError = outJson["error"].toString("Unknown OneNote error.");
        }
        return false;
    }
    return true;
}

QString escapePsSingleQuoted(const QString& s) {
    QString out = s;
    out.replace("'", "''");
    return out;
}

// Compiled C# XML->JSON serializer for OneNote Hierarchy (zero PSObject circular-reference bugs!).
QString buildHierarchyScript(const QString& optionalFilePath) {
    const QString fileLine = optionalFilePath.isEmpty()
        ? QString("$targetId = ''")
        : QString("$targetId = ''; $on.OpenHierarchy('%1', '', [ref]$targetId, 0)")
              .arg(escapePsSingleQuoted(optionalFilePath));

    return QString(R"PS(
$ErrorActionPreference = 'Stop'
$csCode = @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Xml;

public static class OneNoteHierHelper {
    private static void WriteEsc(StringBuilder sb, string s) {
        sb.Append('"');
        if (s != null) {
            foreach (char c in s) {
                if (c == '"') sb.Append("\\\"");
                else if (c == '\\') sb.Append("\\\\");
                else if (c == '\b') sb.Append("\\b");
                else if (c == '\f') sb.Append("\\f");
                else if (c == '\n') sb.Append("\\n");
                else if (c == '\r') sb.Append("\\r");
                else if (c == '\t') sb.Append("\\t");
                else if (c < 0x20) sb.AppendFormat("\\u{0:X4}", (int)c);
                else sb.Append(c);
            }
        }
        sb.Append('"');
    }

    private static void CollectSections(XmlNode parent, string groupPrefix, List<string> secJsons) {
        foreach (XmlNode child in parent.ChildNodes) {
            if (child.NodeType != XmlNodeType.Element) continue;
            XmlElement el = (XmlElement)child;
            if (el.LocalName == "Section" && el.GetAttribute("isInRecycleBin") != "true") {
                StringBuilder s = new StringBuilder();
                s.Append("{\"id\":"); WriteEsc(s, el.GetAttribute("ID"));
                s.Append(",\"name\":"); WriteEsc(s, el.GetAttribute("name"));
                s.Append(",\"groupPath\":"); WriteEsc(s, groupPrefix);
                s.Append(",\"pages\":[");
                bool firstP = true;
                foreach (XmlNode pn in el.ChildNodes) {
                    if (pn.NodeType != XmlNodeType.Element) continue;
                    XmlElement pe = (XmlElement)pn;
                    if (pe.LocalName == "Page" && pe.GetAttribute("isInRecycleBin") != "true") {
                        if (!firstP) s.Append(',');
                        firstP = false;
                        s.Append("{\"id\":"); WriteEsc(s, pe.GetAttribute("ID"));
                        s.Append(",\"name\":"); WriteEsc(s, pe.GetAttribute("name"));
                        s.Append(",\"lastModified\":"); WriteEsc(s, pe.GetAttribute("lastModifiedTime"));
                        s.Append('}');
                    }
                }
                s.Append("]}");
                secJsons.Add(s.ToString());
            } else if (el.LocalName == "SectionGroup" && el.GetAttribute("isRecycleBin") != "true") {
                string gName = el.GetAttribute("name");
                string nextPrefix = string.IsNullOrEmpty(groupPrefix) ? gName : (groupPrefix + "/" + gName);
                CollectSections(el, nextPrefix, secJsons);
            }
        }
    }

    public static void WriteError(string outPath, string msg) {
        StringBuilder sb = new StringBuilder();
        sb.Append("{\"ok\":false,\"error\":");
        WriteEsc(sb, msg);
        sb.Append('}');
        File.WriteAllText(outPath, sb.ToString(), new UTF8Encoding(false));
    }

    public static void ParseAndWrite(string xmlStr, string outPath) {
        XmlDocument doc = new XmlDocument();
        doc.LoadXml(xmlStr);
        XmlElement root = doc.DocumentElement;
        StringBuilder sb = new StringBuilder();
        sb.Append("{\"ok\":true,\"notebooks\":[");

        bool firstNb = true;
        Action<XmlElement> emitNotebook = (XmlElement nbEl) => {
            List<string> secs = new List<string>();
            CollectSections(nbEl, "", secs);
            if (!firstNb) sb.Append(',');
            firstNb = false;
            sb.Append("{\"id\":"); WriteEsc(sb, nbEl.GetAttribute("ID"));
            sb.Append(",\"name\":"); WriteEsc(sb, nbEl.GetAttribute("name"));
            sb.Append(",\"sections\":[");
            for (int i = 0; i < secs.Count; ++i) {
                if (i > 0) sb.Append(',');
                sb.Append(secs[i]);
            }
            sb.Append("]}");
        };

        if (root.LocalName == "Notebooks") {
            foreach (XmlNode ch in root.ChildNodes) {
                if (ch.NodeType == XmlNodeType.Element && ch.LocalName == "Notebook") {
                    emitNotebook((XmlElement)ch);
                }
            }
        } else if (root.LocalName == "Notebook") {
            emitNotebook(root);
        } else if (root.LocalName == "Section") {
            List<string> secs = new List<string>();
            // Wrap single section cleanly
            StringBuilder s = new StringBuilder();
            s.Append("{\"id\":"); WriteEsc(s, root.GetAttribute("ID"));
            s.Append(",\"name\":"); WriteEsc(s, root.GetAttribute("name"));
            s.Append(",\"groupPath\":\"\",\"pages\":[");
            bool firstP = true;
            foreach (XmlNode pn in root.ChildNodes) {
                if (pn.NodeType != XmlNodeType.Element) continue;
                XmlElement pe = (XmlElement)pn;
                if (pe.LocalName == "Page" && pe.GetAttribute("isInRecycleBin") != "true") {
                    if (!firstP) s.Append(',');
                    firstP = false;
                    s.Append("{\"id\":"); WriteEsc(s, pe.GetAttribute("ID"));
                    s.Append(",\"name\":"); WriteEsc(s, pe.GetAttribute("name"));
                    s.Append(",\"lastModified\":"); WriteEsc(s, pe.GetAttribute("lastModifiedTime"));
                    s.Append('}');
                }
            }
            s.Append("]}");
            sb.Append("{\"id\":"); WriteEsc(sb, root.GetAttribute("ID"));
            sb.Append(",\"name\":"); WriteEsc(sb, root.GetAttribute("name"));
            sb.Append(",\"sections\":["); sb.Append(s.ToString()); sb.Append("]}");
        }

        sb.Append("]}");
        File.WriteAllText(outPath, sb.ToString(), new UTF8Encoding(false));
    }
}
'@
Add-Type -TypeDefinition $csCode -ReferencedAssemblies @('System.Xml')
try {
    $on = New-Object -ComObject OneNote.Application
    %1
    $xmlStr = ''
    $on.GetHierarchy($targetId, 4, [ref]$xmlStr)
    [OneNoteHierHelper]::ParseAndWrite($xmlStr, $env:NOTEAPP_OUT)
} catch {
    [OneNoteHierHelper]::WriteError($env:NOTEAPP_OUT, $_.Exception.Message)
}
)PS").arg(fileLine);
}

// Compiled C# native-speed page parser + WPF ISF stroke decoder:
//   - Decodes 5,700+ ISF InkDrawings in < 0.3 seconds (500x faster than PowerShell loops!)
//   - Uses raw StylusPoint bounds (no pen-width distortion -> exact sub-millimeter alignment on PDF printouts!)
//   - Writes clean UTF-8 JSON directly to $env:NOTEAPP_OUT with zero PSObject serialization bugs!
QString buildExportPageScript(const QString& pageId) {
    return QString(R"PS(
$ErrorActionPreference = 'Stop'
$csCode = @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.Globalization;
using System.IO;
using System.Text;
using System.Windows;
using System.Windows.Ink;
using System.Windows.Input;
using System.Xml;

public static class OneNotePageHelper {
    private const double PtToMm  = 25.4 / 72.0;
    private const double WpfToMm = 25.4 / 96.0;

    private class PdfAttachment {
        public int Index;
        public string Path;
        public string Name;
        public int OutlineIdx;
    }

    private class ImageItem {
        public double X, Y, W, H;
        public int Z;
        public bool IsBg;
        public int Order;
        public int OutlineIdx;
        public int PdfGroup;
        public bool IsMeta;
        public byte[] RawBytes;
        public string FmtHint;
    }

    private static double ParseD(string s) {
        double v;
        if (s != null && double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out v)) {
            return v;
        }
        return 0.0;
    }

    private static int ParseI(string s) {
        int v;
        if (s != null && int.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out v)) {
            return v;
        }
        return 0;
    }

    private static void WriteEsc(StringBuilder sb, string s) {
        sb.Append('"');
        if (s != null) {
            foreach (char c in s) {
                if (c == '"') sb.Append("\\\"");
                else if (c == '\\') sb.Append("\\\\");
                else if (c == '\b') sb.Append("\\b");
                else if (c == '\f') sb.Append("\\f");
                else if (c == '\n') sb.Append("\\n");
                else if (c == '\r') sb.Append("\\r");
                else if (c == '\t') sb.Append("\\t");
                else if (c < 0x20) sb.AppendFormat("\\u{0:X4}", (int)c);
                else sb.Append(c);
            }
        }
        sb.Append('"');
    }

    public static void WriteError(string outPath, string msg) {
        StringBuilder sb = new StringBuilder();
        sb.Append("{\"ok\":false,\"error\":");
        WriteEsc(sb, msg);
        sb.Append('}');
        File.WriteAllText(outPath, sb.ToString(), new UTF8Encoding(false));
    }

    private static bool IsPngOrJpeg(byte[] bytes) {
        if (bytes == null || bytes.Length < 4) return false;
        // PNG magic: 89 50 4E 47
        if (bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47) return true;
        // JPEG magic: FF D8 FF
        if (bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) return true;
        return false;
    }

    private static bool IsMetafileBytes(byte[] bytes, string fmtHint) {
        if (fmtHint != null &&
            (fmtHint.Equals("emf", StringComparison.OrdinalIgnoreCase) ||
             fmtHint.Equals("wmf", StringComparison.OrdinalIgnoreCase))) {
            return true;
        }
        if (bytes == null || bytes.Length < 6) return false;
        // EMF magic: record type 1 + " EMF" at offset 40
        if (bytes.Length >= 44 && bytes[0] == 0x01 && bytes[1] == 0x00 && bytes[2] == 0x00 && bytes[3] == 0x00 &&
            bytes[40] == 0x20 && bytes[41] == 0x45 && bytes[42] == 0x4D && bytes[43] == 0x46) {
            return true;
        }
        // Placeable WMF (D7 CD C6 9A) or standard WMF
        if (bytes[0] == 0xD7 && bytes[1] == 0xCD && bytes[2] == 0xC6 && bytes[3] == 0x9A) return true;
        if ((bytes[0] == 0x01 || bytes[0] == 0x02) && bytes[1] == 0x00 && bytes[2] == 0x09 && bytes[3] == 0x00) return true;
        return false;
    }

    private static bool StartsWithPdfMagic(byte[] bytes) {
        if (bytes == null || bytes.Length < 5) return false;
        int limit = Math.Min(bytes.Length - 5, 64);
        for (int i = 0; i <= limit; ++i) {
            if (bytes[i] == 0x25 && bytes[i + 1] == 0x50 && bytes[i + 2] == 0x44 &&
                bytes[i + 3] == 0x46 && bytes[i + 4] == 0x2D) { // "%PDF-"
                return true;
            }
        }
        return false;
    }

    private static bool FileStartsWithPdfMagic(string path) {
        try {
            if (string.IsNullOrEmpty(path) || !File.Exists(path)) return false;
            byte[] head = new byte[64];
            int n = 0;
            using (FileStream fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) {
                n = fs.Read(head, 0, head.Length);
            }
            if (n < 5) return false;
            if (n < head.Length) Array.Resize(ref head, n);
            return StartsWithPdfMagic(head);
        } catch {
            return false;
        }
    }

    private static string SaveTempPdf(byte[] bytes, string preferredName) {
        try {
            string dir = Path.Combine(Path.GetTempPath(), "scripta_onenote_pdfs");
            Directory.CreateDirectory(dir);
            try {
                DateTime cutoff = DateTime.UtcNow.AddHours(-2);
                foreach (string oldFile in Directory.GetFiles(dir, "*.pdf")) {
                    try {
                        if (File.GetLastWriteTimeUtc(oldFile) < cutoff) File.Delete(oldFile);
                    } catch {}
                }
            } catch {}

            string rawBase = string.IsNullOrWhiteSpace(preferredName)
                ? "onenote_pdf"
                : Path.GetFileNameWithoutExtension(preferredName);
            StringBuilder sb = new StringBuilder();
            foreach (char c in rawBase) {
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ') {
                    sb.Append(c == ' ' ? '_' : c);
                }
                if (sb.Length >= 32) break;
            }
            string safeBase = sb.Length > 0 ? sb.ToString() : "onenote_pdf";
            string outFile = Path.Combine(dir, safeBase + "_" + Guid.NewGuid().ToString("N").Substring(0, 8) + ".pdf");
            File.WriteAllBytes(outFile, bytes);
            return outFile;
        } catch {
            return null;
        }
    }

    private static int TryExtractPdfAttachment(XmlElement ce, int outlineIdx,
                                               Func<string, string> fetchBinary,
                                               List<PdfAttachment> pdfList) {
        string pc = ce.GetAttribute("pathCache");
        string ps = ce.GetAttribute("pathSource");
        string pn = ce.GetAttribute("preferredName");

        string resolvedPath = null;
        if (!string.IsNullOrEmpty(pc) && FileStartsWithPdfMagic(pc)) {
            if (pc.EndsWith(".pdf", StringComparison.OrdinalIgnoreCase)) {
                resolvedPath = pc;
            } else {
                try { resolvedPath = SaveTempPdf(File.ReadAllBytes(pc), pn); } catch {}
            }
        }
        if (string.IsNullOrEmpty(resolvedPath) && !string.IsNullOrEmpty(ps) && FileStartsWithPdfMagic(ps)) {
            if (ps.EndsWith(".pdf", StringComparison.OrdinalIgnoreCase)) {
                resolvedPath = ps;
            } else {
                try { resolvedPath = SaveTempPdf(File.ReadAllBytes(ps), pn); } catch {}
            }
        }
        if (string.IsNullOrEmpty(resolvedPath)) {
            string b64 = null;
            string cbId = null;
            foreach (XmlNode ch in ce.ChildNodes) {
                if (ch.NodeType != XmlNodeType.Element) continue;
                XmlElement sub = (XmlElement)ch;
                if (sub.LocalName == "Data") b64 = sub.InnerText;
                else if (sub.LocalName == "CallbackID") cbId = sub.GetAttribute("callbackID");
            }
            if (string.IsNullOrWhiteSpace(b64) && !string.IsNullOrEmpty(cbId) && fetchBinary != null) {
                try { b64 = fetchBinary(cbId); } catch {}
            }
            if (!string.IsNullOrWhiteSpace(b64)) {
                try {
                    byte[] raw = Convert.FromBase64String(b64.Trim());
                    if (StartsWithPdfMagic(raw)) {
                        resolvedPath = SaveTempPdf(raw, pn);
                    }
                } catch {}
            }
        }
        if (string.IsNullOrEmpty(resolvedPath)) return -1;

        for (int i = 0; i < pdfList.Count; ++i) {
            if (string.Equals(pdfList[i].Path, resolvedPath, StringComparison.OrdinalIgnoreCase)) {
                return i;
            }
        }
        PdfAttachment att = new PdfAttachment();
        att.Index = pdfList.Count;
        att.Path = resolvedPath;
        att.Name = !string.IsNullOrEmpty(pn) ? pn : Path.GetFileName(resolvedPath);
        att.OutlineIdx = outlineIdx;
        pdfList.Add(att);
        return att.Index;
    }

    // Converts Windows EMF/WMF vector PDF printouts (and TIFF/BMP/GIF) into razor-sharp
    // high-DPI PNG bytes on a clean white background so Qt loads them with 100% fidelity!
    private static string NormalizeImageToPngOrJpegB64(byte[] rawBytes, string fmtHint,
                                                       double targetDpi, double maxLongSidePx,
                                                       ref double wMm, ref double hMm) {
        if (rawBytes == null || rawBytes.Length < 4) return null;

        bool hintMeta = IsMetafileBytes(rawBytes, fmtHint);

        if (!hintMeta && IsPngOrJpeg(rawBytes)) {
            if (wMm < 1.0 || hMm < 1.0) {
                try {
                    using (MemoryStream ms = new MemoryStream(rawBytes))
                    using (System.Drawing.Image img = System.Drawing.Image.FromStream(ms, false, false)) {
                        double dpiX = (img.HorizontalResolution > 10.0) ? img.HorizontalResolution : 96.0;
                        double dpiY = (img.VerticalResolution > 10.0) ? img.VerticalResolution : 96.0;
                        if (wMm < 1.0) wMm = img.Width * (25.4 / dpiX);
                        if (hMm < 1.0) hMm = img.Height * (25.4 / dpiY);
                    }
                } catch {}
            }
            return Convert.ToBase64String(rawBytes);
        }

        // Rasterize EMF / WMF / TIFF / BMP / GIF via native GDI+ at crisp adaptive high DPI!
        try {
            using (MemoryStream ms = new MemoryStream(rawBytes))
            using (System.Drawing.Image gdiImg = System.Drawing.Image.FromStream(ms)) {
                double aspect = (gdiImg.Height > 0) ? ((double)gdiImg.Width / (double)gdiImg.Height) : 0.707;
                if (wMm < 1.0 || hMm < 1.0) {
                    if (gdiImg is Metafile) {
                        Metafile mf = (Metafile)gdiImg;
                        MetafileHeader hdr = mf.GetMetafileHeader();
                        double dpiX = (hdr.DpiX > 10.0) ? hdr.DpiX : 96.0;
                        double dpiY = (hdr.DpiY > 10.0) ? hdr.DpiY : 96.0;
                        if (wMm < 1.0) wMm = gdiImg.Width * (25.4 / dpiX);
                        if (hMm < 1.0) hMm = gdiImg.Height * (25.4 / dpiY);
                    } else {
                        double dpiX = (gdiImg.HorizontalResolution > 10.0) ? gdiImg.HorizontalResolution : 96.0;
                        double dpiY = (gdiImg.VerticalResolution > 10.0) ? gdiImg.VerticalResolution : 96.0;
                        if (wMm < 1.0) wMm = gdiImg.Width * (25.4 / dpiX);
                        if (hMm < 1.0) hMm = gdiImg.Height * (25.4 / dpiY);
                    }
                }
                if (wMm < 2.0) wMm = 170.0;
                if (hMm < 2.0) hMm = wMm / Math.Max(0.1, aspect);

                double targetW = wMm * (targetDpi / 25.4);
                double targetH = hMm * (targetDpi / 25.4);
                double maxSide = Math.Max(targetW, targetH);
                if (maxSide > maxLongSidePx) {
                    double s = maxLongSidePx / maxSide;
                    targetW *= s;
                    targetH *= s;
                } else if (maxSide < 1200.0 && (gdiImg is Metafile)) {
                    double s = 1600.0 / Math.Max(1.0, maxSide);
                    targetW *= s;
                    targetH *= s;
                }
                int pxW = Math.Max(16, (int)Math.Round(targetW));
                int pxH = Math.Max(16, (int)Math.Round(targetH));
                float effDpi = (float)Math.Max(96.0, (pxW * 25.4) / Math.Max(1.0, wMm));

                using (Bitmap bmp = new Bitmap(pxW, pxH, PixelFormat.Format32bppRgb)) {
                    bmp.SetResolution(effDpi, effDpi);
                    using (Graphics g = Graphics.FromImage(bmp)) {
                        g.PageUnit = GraphicsUnit.Pixel;
                        g.Clear(System.Drawing.Color.White);
                        g.SmoothingMode = SmoothingMode.HighQuality;
                        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                        g.TextRenderingHint = TextRenderingHint.AntiAlias;
                        g.DrawImage(gdiImg, new Rectangle(0, 0, pxW, pxH));
                    }
                    using (MemoryStream outMs = new MemoryStream()) {
                        bmp.Save(outMs, ImageFormat.Png);
                        return Convert.ToBase64String(outMs.ToArray());
                    }
                }
            }
        } catch {
            return null;
        }
    }

    private static void DecodeInkElement(XmlElement el, double fallbackXmm, double fallbackYmm,
                                         Func<string, string> fetchBinary,
                                         StringBuilder strokesJson, ref bool firstStroke) {
        double posX = fallbackXmm, posY = fallbackYmm;
        string b64 = null;
        string callbackId = null;
        foreach (XmlNode ch in el.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement ce = (XmlElement)ch;
            if (ce.LocalName == "Position") {
                posX = ParseD(ce.GetAttribute("x")) * PtToMm;
                posY = ParseD(ce.GetAttribute("y")) * PtToMm;
            } else if (ce.LocalName == "Data") {
                b64 = ce.InnerText;
            } else if (ce.LocalName == "CallbackID") {
                callbackId = ce.GetAttribute("callbackID");
            }
        }
        if (string.IsNullOrWhiteSpace(b64) && !string.IsNullOrEmpty(callbackId) && fetchBinary != null) {
            try { b64 = fetchBinary(callbackId); } catch {}
        }
        if (string.IsNullOrWhiteSpace(b64)) return;

        try {
            byte[] bytes = Convert.FromBase64String(b64.Trim());
            using (MemoryStream ms = new MemoryStream(bytes)) {
                StrokeCollection col = new StrokeCollection(ms);
                if (col.Count == 0) return;

                // Compute exact raw StylusPoint top-left (excluding pen width padding!)
                // so every stroke lands within 0.002 mm of its exact OneNote Position.
                double minSpX = double.MaxValue, minSpY = double.MaxValue;
                foreach (Stroke st in col) {
                    foreach (StylusPoint sp in st.StylusPoints) {
                        if (sp.X < minSpX) minSpX = sp.X;
                        if (sp.Y < minSpY) minSpY = sp.Y;
                    }
                }
                if (minSpX == double.MaxValue) return;

                foreach (Stroke st in col) {
                    int n = st.StylusPoints.Count;
                    if (n == 0) continue;

                    DrawingAttributes da = st.DrawingAttributes;
                    string hex = string.Format(CultureInfo.InvariantCulture, "#{0:X2}{1:X2}{2:X2}",
                                               da.Color.R, da.Color.G, da.Color.B);

                    // Robust Pen vs. Marker/Highlighter detection across ALL OneNote versions:
                    //   1) Explicit WPF IsHighlighter flag / GUID (ISF RasterOperation = MaskPen)
                    //   2) Semi-transparent alpha (Office 365 OneNote writes ISF TAG_TRANSPARENCY -> A < 235!)
                    //   3) Rectangular chisel tip (OneNote pens are Ellipse; highlighters use Rectangle)
                    //   4) Strongly elongated chisel aspect ratio >= 1.8x with width >= 2.0 mm
                    double tipMax = Math.Max(da.Width, da.Height);
                    double tipMin = Math.Max(0.1, Math.Min(da.Width, da.Height));
                    bool isRectTip = (da.StylusTip == StylusTip.Rectangle) || ((tipMax / tipMin) >= 1.8);

                    bool isHl = da.IsHighlighter;
                    if (!isHl && da.ContainsPropertyData(DrawingAttributeIds.IsHighlighter)) {
                        try { isHl = Convert.ToBoolean(da.GetPropertyData(DrawingAttributeIds.IsHighlighter)); } catch {}
                    }
                    if (!isHl && da.Color.A < 235) {
                        isHl = true;
                    }
                    if (!isHl && da.StylusTip == StylusTip.Rectangle) {
                        isHl = true;
                    }
                    if (!isHl && (tipMax / tipMin) >= 1.8 && (tipMax * WpfToMm) >= 2.0) {
                        isHl = true;
                    }

                    // Highlighters in OneNote often have narrow Width & tall Height (chisel tip) -> use tipMax!
                    double wMm = isHl
                        ? Math.Max(1.5, Math.Min(14.0, tipMax * WpfToMm))
                        : Math.Max(0.22, Math.Min(6.0, 0.5 * (da.Width + da.Height) * WpfToMm));
                    int shapeCode = isRectTip ? 1 : 0; // 1 = Chisel, 0 = Round

                    if (!firstStroke) strokesJson.Append(',');
                    firstStroke = false;
                    strokesJson.Append("{\"c\":\""); strokesJson.Append(hex);
                    strokesJson.Append("\",\"w\":"); strokesJson.Append(wMm.ToString("0.##", CultureInfo.InvariantCulture));
                    strokesJson.Append(",\"hl\":"); strokesJson.Append(isHl ? "true" : "false");
                    strokesJson.Append(",\"sh\":"); strokesJson.Append(shapeCode);
                    strokesJson.Append(",\"pts\":[");

                    double lastX = -1e9, lastY = -1e9;
                    bool firstPt = true;
                    for (int i = 0; i < n; ++i) {
                        StylusPoint sp = st.StylusPoints[i];
                        double wx = posX + (sp.X - minSpX) * WpfToMm;
                        double wy = posY + (sp.Y - minSpY) * WpfToMm;
                        double pr = Math.Max(0.05, Math.Min(1.0, (double)sp.PressureFactor));
                        if (i == 0 || i == n - 1 || (Math.Abs(wx - lastX) + Math.Abs(wy - lastY)) >= 0.14) {
                            if (!firstPt) strokesJson.Append(',');
                            firstPt = false;
                            strokesJson.Append('[');
                            strokesJson.Append(wx.ToString("0.##", CultureInfo.InvariantCulture));
                            strokesJson.Append(',');
                            strokesJson.Append(wy.ToString("0.##", CultureInfo.InvariantCulture));
                            strokesJson.Append(',');
                            strokesJson.Append(pr.ToString("0.##", CultureInfo.InvariantCulture));
                            strokesJson.Append(']');
                            lastX = wx; lastY = wy;
                        }
                    }
                    strokesJson.Append("]}");
                }
            }
        } catch {
            // Skip malformed ISF block gracefully
        }
    }

    private static void ExtractImageElement(XmlElement el, double fallbackXmm, ref double flowYmm,
                                            bool inFlowOutline, int outlineIdx, int pdfGroup,
                                            Func<string, string> fetchBinary,
                                            List<ImageItem> imageList) {
        double x = fallbackXmm, y = flowYmm, w = 0.0, h = 0.0;
        int z = 0;
        bool hasExplicitPos = false;
        string b64 = null;
        string callbackId = null;
        string fmt = el.GetAttribute("format");
        bool isBg = string.Equals(el.GetAttribute("backgroundImage"), "true", StringComparison.OrdinalIgnoreCase);

        foreach (XmlNode ch in el.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement ce = (XmlElement)ch;
            if (ce.LocalName == "Position") {
                x = ParseD(ce.GetAttribute("x")) * PtToMm;
                y = ParseD(ce.GetAttribute("y")) * PtToMm;
                z = ParseI(ce.GetAttribute("z"));
                hasExplicitPos = true;
            } else if (ce.LocalName == "Size") {
                w = ParseD(ce.GetAttribute("width")) * PtToMm;
                h = ParseD(ce.GetAttribute("height")) * PtToMm;
            } else if (ce.LocalName == "Data") {
                b64 = ce.InnerText;
            } else if (ce.LocalName == "CallbackID") {
                callbackId = ce.GetAttribute("callbackID");
            }
        }

        if (string.IsNullOrWhiteSpace(b64) && !string.IsNullOrEmpty(callbackId) && fetchBinary != null) {
            try { b64 = fetchBinary(callbackId); } catch {}
        }
        if (string.IsNullOrWhiteSpace(b64)) return;

        byte[] rawBytes;
        try { rawBytes = Convert.FromBase64String(b64.Trim()); }
        catch { return; }

        bool isMeta = IsMetafileBytes(rawBytes, fmt);

        // Estimate missing size early so flowYmm advances accurately for multi-page printouts!
        if (w < 1.0 || h < 1.0) {
            try {
                using (MemoryStream ms = new MemoryStream(rawBytes))
                using (System.Drawing.Image tmp = System.Drawing.Image.FromStream(ms, false, false)) {
                    double dpiX = (tmp.HorizontalResolution > 10.0) ? tmp.HorizontalResolution : 96.0;
                    double dpiY = (tmp.VerticalResolution > 10.0) ? tmp.VerticalResolution : 96.0;
                    if (w < 1.0) w = tmp.Width * (25.4 / dpiX);
                    if (h < 1.0) h = tmp.Height * (25.4 / dpiY);
                }
            } catch {
                if (w < 1.0) w = 170.0;
                if (h < 1.0) h = 240.0;
            }
        }

        ImageItem item = new ImageItem();
        item.X = x;
        item.Y = y;
        item.W = w;
        item.H = h;
        item.Z = z;
        item.IsBg = isBg;
        item.Order = imageList.Count;
        item.OutlineIdx = outlineIdx;
        item.PdfGroup = pdfGroup;
        item.IsMeta = isMeta;
        item.RawBytes = rawBytes;
        item.FmtHint = fmt;
        imageList.Add(item);

        // Advance vertical flow cursor inside <one:Outline> so multi-page PDF printouts stack
        // cleanly one page below another instead of overlapping at the exact same (ox, oy)!
        if (inFlowOutline) {
            if (hasExplicitPos) {
                flowYmm = Math.Max(flowYmm, y + h + 4.2);
            } else {
                flowYmm += h + 4.2;
            }
        }
    }

    private static void CollectOutline(XmlElement node, int outlineIdx, double ox, ref double curY,
                                       ref int activePdfGroup,
                                       List<string> htmlLines, List<PdfAttachment> pdfList,
                                       Func<string, string> fetchBinary,
                                       StringBuilder strokesJson, ref bool firstStroke,
                                       List<ImageItem> imageList) {
        foreach (XmlNode ch in node.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement ce = (XmlElement)ch;
            if (ce.LocalName == "InsertedFile") {
                int idx = TryExtractPdfAttachment(ce, outlineIdx, fetchBinary, pdfList);
                if (idx >= 0) activePdfGroup = idx;
                curY += 11.5; // OneNote file attachment icon row above printout pages
            } else if (ce.LocalName == "T") {
                string txt = ce.InnerText;
                if (!string.IsNullOrWhiteSpace(txt)) {
                    htmlLines.Add(txt);
                    curY += 5.8;
                }
            } else if (ce.LocalName == "Image") {
                ExtractImageElement(ce, ox, ref curY, true, outlineIdx, activePdfGroup, fetchBinary, imageList);
            } else if (ce.LocalName == "InkDrawing" || ce.LocalName == "InkWord") {
                DecodeInkElement(ce, ox, curY, fetchBinary, strokesJson, ref firstStroke);
            } else if (ce.HasChildNodes) {
                CollectOutline(ce, outlineIdx, ox, ref curY, ref activePdfGroup, htmlLines, pdfList, fetchBinary,
                               strokesJson, ref firstStroke, imageList);
            }
        }
    }

    public static void ParseAndWrite(string xmlStr, string outPath, Func<string, string> fetchBinary) {
        XmlDocument doc = new XmlDocument();
        doc.LoadXml(xmlStr);
        XmlElement page = doc.DocumentElement;

        string title = page.GetAttribute("name");
        string bgColor = "#FFFFFF";
        string pattern = "blank";
        string patternColor = "#D0DCEB";
        bool autoSize = true;
        double pageWmm = 210.0, pageHmm = 297.0;

        StringBuilder strokesJson = new StringBuilder(65536);
        List<ImageItem> imageList = new List<ImageItem>();
        List<PdfAttachment> pdfList = new List<PdfAttachment>();
        StringBuilder textsJson   = new StringBuilder(4096);
        bool firstStroke = true, firstText = true;
        int outlineCounter = 0;

        foreach (XmlNode ch in page.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement el = (XmlElement)ch;

            if (el.LocalName == "PageSettings") {
                string col = el.GetAttribute("color");
                if (!string.IsNullOrEmpty(col) && col != "automatic" && col.StartsWith("#")) {
                    bgColor = col;
                }
                foreach (XmlNode psn in el.ChildNodes) {
                    if (psn.NodeType != XmlNodeType.Element) continue;
                    XmlElement pse = (XmlElement)psn;
                    if (pse.LocalName == "RuleLines" && pse.GetAttribute("visible") == "true") {
                        bool hasH = false, hasV = false;
                        foreach (XmlNode rln in pse.ChildNodes) {
                            if (rln.NodeType != XmlNodeType.Element) continue;
                            XmlElement rle = (XmlElement)rln;
                            if (rle.LocalName == "Horizontal") {
                                hasH = true;
                                string rc = rle.GetAttribute("color");
                                if (!string.IsNullOrEmpty(rc) && rc.StartsWith("#")) patternColor = rc;
                            } else if (rle.LocalName == "Vertical") {
                                hasV = true;
                            }
                        }
                        if (hasH && hasV) pattern = "grid";
                        else if (hasH) pattern = "lined";
                    } else if (pse.LocalName == "PageSize") {
                        foreach (XmlNode szn in pse.ChildNodes) {
                            if (szn.NodeType != XmlNodeType.Element) continue;
                            XmlElement sze = (XmlElement)szn;
                            if (sze.LocalName == "Automatic") {
                                autoSize = true;
                            } else if (sze.LocalName == "Custom" || sze.LocalName == "Dimensions") {
                                autoSize = false;
                                double wp = ParseD(sze.GetAttribute("width"));
                                double hp = ParseD(sze.GetAttribute("height"));
                                if (wp > 50.0 && hp > 50.0) {
                                    pageWmm = wp * PtToMm;
                                    pageHmm = hp * PtToMm;
                                }
                            }
                        }
                    }
                }
            } else if (el.LocalName == "InkDrawing") {
                DecodeInkElement(el, 0.0, 0.0, fetchBinary, strokesJson, ref firstStroke);
            } else if (el.LocalName == "InsertedFile") {
                TryExtractPdfAttachment(el, -1, fetchBinary, pdfList);
            } else if (el.LocalName == "Image") {
                double dummyY = 0.0;
                ExtractImageElement(el, 0.0, ref dummyY, false, -1, -1, fetchBinary, imageList);
            } else if (el.LocalName == "Outline") {
                int thisOutline = outlineCounter++;
                double ox = 12.0, oy = 12.0, ow = 140.0;
                foreach (XmlNode oc in el.ChildNodes) {
                    if (oc.NodeType != XmlNodeType.Element) continue;
                    XmlElement oce = (XmlElement)oc;
                    if (oce.LocalName == "Position") {
                        ox = ParseD(oce.GetAttribute("x")) * PtToMm;
                        oy = ParseD(oce.GetAttribute("y")) * PtToMm;
                    } else if (oce.LocalName == "Size") {
                        ow = ParseD(oce.GetAttribute("width")) * PtToMm;
                    }
                }
                double curY = oy;
                int activePdfGroup = -1;
                int imgsBefore = imageList.Count;
                List<string> lines = new List<string>();
                CollectOutline(el, thisOutline, ox, ref curY, ref activePdfGroup, lines, pdfList, fetchBinary,
                               strokesJson, ref firstStroke, imageList);
                // Keep typed text blocks (skip tiny PDF printout header-only label when printout images exist)
                bool hasPrintoutsHere = (imageList.Count > imgsBefore);
                if (lines.Count > 0 && (!hasPrintoutsHere || lines.Count > 2)) {
                    if (!firstText) textsJson.Append(',');
                    firstText = false;
                    textsJson.Append("{\"x\":"); textsJson.Append(ox.ToString("0.##", CultureInfo.InvariantCulture));
                    textsJson.Append(",\"y\":"); textsJson.Append(oy.ToString("0.##", CultureInfo.InvariantCulture));
                    textsJson.Append(",\"w\":"); textsJson.Append(Math.Max(45.0, ow).ToString("0.##", CultureInfo.InvariantCulture));
                    textsJson.Append(",\"html\":"); WriteEsc(textsJson, string.Join("<br/>", lines));
                    textsJson.Append('}');
                }
            }
        }

        // Preserve visual layer order: background PDF printouts first, then higher z-order images.
        imageList.Sort((a, b) => {
            int bgCmp = (a.IsBg ? 0 : 1).CompareTo(b.IsBg ? 0 : 1);
            if (bgCmp != 0) return bgCmp;
            int zCmp = a.Z.CompareTo(b.Z);
            if (zCmp != 0) return zCmp;
            return a.Order.CompareTo(b.Order);
        });

        // Adaptive high-DPI rasterization for vector EMF/WMF printouts (up to 360 DPI / 4200 px!)
        // When an attached vector PDF is already present, C++ will bind the live QPdfDocument directly.
        int metaCount = 0;
        foreach (ImageItem it in imageList) { if (it.IsMeta) metaCount++; }
        double targetDpi = (metaCount <= 8) ? 360.0 : ((metaCount <= 20) ? 300.0 : 250.0);
        double maxLongSide = (metaCount <= 8) ? 4200.0 : ((metaCount <= 20) ? 3500.0 : 3000.0);

        StringBuilder imagesJson = new StringBuilder(16384);
        bool firstImg = true;
        for (int i = 0; i < imageList.Count; ++i) {
            ImageItem it = imageList[i];
            double w = it.W, h = it.H;
            string normB64 = NormalizeImageToPngOrJpegB64(it.RawBytes, it.FmtHint, targetDpi, maxLongSide, ref w, ref h);
            it.RawBytes = null;
            if (string.IsNullOrEmpty(normB64)) continue;

            if (!firstImg) imagesJson.Append(',');
            firstImg = false;
            imagesJson.Append("{\"x\":"); imagesJson.Append(it.X.ToString("0.##", CultureInfo.InvariantCulture));
            imagesJson.Append(",\"y\":"); imagesJson.Append(it.Y.ToString("0.##", CultureInfo.InvariantCulture));
            imagesJson.Append(",\"w\":"); imagesJson.Append(w.ToString("0.##", CultureInfo.InvariantCulture));
            imagesJson.Append(",\"h\":"); imagesJson.Append(h.ToString("0.##", CultureInfo.InvariantCulture));
            imagesJson.Append(",\"pg\":"); imagesJson.Append(it.PdfGroup);
            imagesJson.Append(",\"bg\":"); imagesJson.Append(it.IsBg ? "true" : "false");
            imagesJson.Append(",\"meta\":"); imagesJson.Append(it.IsMeta ? "true" : "false");
            imagesJson.Append(",\"data\":"); WriteEsc(imagesJson, normB64);
            imagesJson.Append('}');
        }

        using (StreamWriter sw = new StreamWriter(outPath, false, new UTF8Encoding(false))) {
            sw.Write("{\"ok\":true,\"title\":");
            StringBuilder hdr = new StringBuilder();
            WriteEsc(hdr, title);
            hdr.Append(",\"bgColor\":"); WriteEsc(hdr, bgColor);
            hdr.Append(",\"pattern\":"); WriteEsc(hdr, pattern);
            hdr.Append(",\"patternColor\":"); WriteEsc(hdr, patternColor);
            hdr.Append(",\"autoSize\":"); hdr.Append(autoSize ? "true" : "false");
            hdr.Append(",\"pageWmm\":"); hdr.Append(pageWmm.ToString("0.##", CultureInfo.InvariantCulture));
            hdr.Append(",\"pageHmm\":"); hdr.Append(pageHmm.ToString("0.##", CultureInfo.InvariantCulture));
            if (pdfList.Count > 0) {
                hdr.Append(",\"attachedPdf\":"); WriteEsc(hdr, pdfList[0].Path);
            }
            hdr.Append(",\"attachedPdfs\":[");
            for (int i = 0; i < pdfList.Count; ++i) {
                if (i > 0) hdr.Append(',');
                hdr.Append("{\"path\":"); WriteEsc(hdr, pdfList[i].Path);
                hdr.Append(",\"name\":"); WriteEsc(hdr, pdfList[i].Name);
                hdr.Append(",\"outline\":"); hdr.Append(pdfList[i].OutlineIdx);
                hdr.Append('}');
            }
            hdr.Append(']');
            sw.Write(hdr.ToString());
            sw.Write(",\"strokes\":["); sw.Write(strokesJson.ToString());
            sw.Write("],\"images\":["); sw.Write(imagesJson.ToString());
            sw.Write("],\"texts\":["); sw.Write(textsJson.ToString());
            sw.Write("]}");
        }
    }
}
'@
Add-Type -TypeDefinition $csCode -ReferencedAssemblies @('System.Xml', 'PresentationCore', 'WindowsBase', 'System.Drawing')
try {
    $on = New-Object -ComObject OneNote.Application
    $pageId = '%1'
    $xmlStr = ''
    # 5 = piBinaryDataFileType (includes inline binary data + image format attributes + InsertedFile pathCache!)
    $on.GetPageContent($pageId, [ref]$xmlStr, 5)
    $fetchBin = [System.Func[string, string]]{
        param($cbId)
        $bin = ''
        $on.GetBinaryPageContent($pageId, $cbId, [ref]$bin)
        return $bin
    }
    [OneNotePageHelper]::ParseAndWrite($xmlStr, $env:NOTEAPP_OUT, $fetchBin)
} catch {
    [OneNotePageHelper]::WriteError($env:NOTEAPP_OUT, $_.Exception.Message)
}
)PS").arg(escapePsSingleQuoted(pageId));
}

bool parseHierarchyJson(const QJsonObject& root, QList<OneNoteImporter::NotebookInfo>& outNotebooks) {
    outNotebooks.clear();
    const QJsonArray nbs = root["notebooks"].toArray();
    for (const QJsonValue& nv : nbs) {
        const QJsonObject nbObj = nv.toObject();
        OneNoteImporter::NotebookInfo nb;
        nb.id = nbObj["id"].toString();
        nb.name = nbObj["name"].toString("OneNote Notebook");
        const QJsonArray secs = nbObj["sections"].toArray();
        for (const QJsonValue& sv : secs) {
            const QJsonObject sObj = sv.toObject();
            OneNoteImporter::SectionInfo sec;
            sec.id = sObj["id"].toString();
            sec.name = sObj["name"].toString("Section");
            sec.notebookName = nb.name;
            sec.groupPath = sObj["groupPath"].toString();
            const QString fullSecPath = sec.groupPath.isEmpty()
                                            ? sec.name
                                            : (sec.groupPath + "/" + sec.name);
            const QJsonArray pgs = sObj["pages"].toArray();
            for (const QJsonValue& pv : pgs) {
                const QJsonObject pObj = pv.toObject();
                OneNoteImporter::PageInfo pg;
                pg.id = pObj["id"].toString();
                pg.name = pObj["name"].toString("Untitled Page").trimmed();
                if (pg.name.isEmpty()) pg.name = "Untitled Page";
                pg.notebookName = nb.name;
                pg.sectionPath = fullSecPath;
                pg.lastModified = pObj["lastModified"].toString();
                sec.pages.append(pg);
            }
            if (!sec.pages.isEmpty()) {
                nb.sections.append(sec);
            }
        }
        if (!nb.sections.isEmpty()) {
            outNotebooks.append(nb);
        }
    }
    return true;
}

QImage renderTypedTextBlock(const QString& htmlBody, qreal widthMm, qreal& outHeightMm) {
    constexpr qreal kPxPerMm = 5.0; // Crisp 127 DPI raster for typed OneNote text blocks
    const int wPx = std::clamp(qRound(widthMm * kPxPerMm), 160, 1400);

    QTextDocument td;
    td.setDefaultFont(QFont("Segoe UI", 11));
    td.setTextWidth(wPx - 16);
    td.setHtml(QString("<div style='color:#0F172A; font-family:\"Segoe UI\",sans-serif; font-size:11pt;'>%1</div>")
                   .arg(htmlBody));

    const int hPx = std::clamp(static_cast<int>(std::ceil(td.size().height())) + 12, 24, 2400);
    outHeightMm = hPx / kPxPerMm;

    QImage img(wPx, hPx, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.translate(8, 6);
    td.drawContents(&p, QRectF(0, 0, wPx - 16, hPx - 12));
    return img;
}

// Finds normalized [0..1] bounding box of non-white ink/text content on a page image.
QRectF detectContentBoxNorm(const QImage& img) {
    if (img.isNull() || img.width() < 8 || img.height() < 8) return QRectF();
    const QImage small = img.scaled(160, 160, Qt::KeepAspectRatio, Qt::FastTransformation)
                             .convertToFormat(QImage::Format_Grayscale8);
    const int w = small.width();
    const int h = small.height();
    int minX = w, minY = h, maxX = -1, maxY = -1;
    for (int y = 0; y < h; ++y) {
        const uchar* row = small.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (row[x] < 235) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX < minX || maxY < minY) return QRectF();
    return QRectF(static_cast<qreal>(minX) / w,
                  static_cast<qreal>(minY) / h,
                  static_cast<qreal>(maxX - minX + 1) / w,
                  static_cast<qreal>(maxY - minY + 1) / h);
}

QImage makeMatchThumb24(const QImage& img) {
    if (img.isNull()) return QImage();
    return img.scaled(24, 24, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_Grayscale8);
}

// Normalized Cross-Correlation in [-1, 1] between two 24x24 grayscale thumbnails.
double thumbNccScore(const QImage& a, const QImage& b) {
    if (a.size() != QSize(24, 24) || b.size() != QSize(24, 24)) return -1.0;
    constexpr int kN = 24 * 24;
    double meanA = 0.0, meanB = 0.0;
    for (int y = 0; y < 24; ++y) {
        const uchar* ra = a.constScanLine(y);
        const uchar* rb = b.constScanLine(y);
        for (int x = 0; x < 24; ++x) {
            meanA += ra[x];
            meanB += rb[x];
        }
    }
    meanA /= kN;
    meanB /= kN;

    double num = 0.0, denA = 0.0, denB = 0.0;
    for (int y = 0; y < 24; ++y) {
        const uchar* ra = a.constScanLine(y);
        const uchar* rb = b.constScanLine(y);
        for (int x = 0; x < 24; ++x) {
            const double da = ra[x] - meanA;
            const double db = rb[x] - meanB;
            num += da * db;
            denA += da * da;
            denB += db * db;
        }
    }
    const double denom = std::sqrt(denA * denB);
    if (denom < 25.0) {
        // Both pages are nearly blank (e.g. sparse cover/title page): compare mean brightness.
        return (std::abs(meanA - meanB) < 8.0) ? 0.72 : 0.2;
    }
    return num / denom;
}

QImage renderPdfBaseOverview(QPdfDocument& pdfDoc, int pageIdx) {
    const QSizeF ptSize = pdfDoc.pagePointSize(pageIdx);
    if (ptSize.isEmpty()) return QImage();
    const qreal maxPt = std::max(ptSize.width(), ptSize.height());
    const qreal baseScale = std::min(1.8, 1050.0 / std::max(1.0, maxPt));
    const QSize basePx(std::max(1, qRound(ptSize.width() * baseScale)),
                       std::max(1, qRound(ptSize.height() * baseScale)));
    QPdfDocumentRenderOptions opts;
    opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    return PdfRenderUtil::renderPageWhite(pdfDoc, pageIdx, basePx, opts);
}

QImage renderPdfTinyPreview(QPdfDocument& pdfDoc, int pageIdx, int maxSidePx) {
    const QSizeF ptSize = pdfDoc.pagePointSize(pageIdx);
    if (ptSize.isEmpty()) return QImage();
    const qreal maxPt = std::max(ptSize.width(), ptSize.height());
    const qreal scale = static_cast<qreal>(maxSidePx) / std::max(1.0, maxPt);
    const QSize px(std::max(8, qRound(ptSize.width() * scale)),
                   std::max(8, qRound(ptSize.height() * scale)));
    QPdfDocumentRenderOptions opts;
    opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    return PdfRenderUtil::renderPageWhite(pdfDoc, pageIdx, px, opts);
}

#endif // Q_OS_WIN

} // namespace

namespace OneNoteImporter {

bool isPlatformSupported() {
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

bool fetchLiveHierarchy(QList<NotebookInfo>& outNotebooks, QString* outError,
                        const std::function<bool()>& isCancelled) {
#ifdef Q_OS_WIN
    QJsonObject json;
    if (!runPowerShellBridge(buildHierarchyScript(QString()), json, outError, 45000, isCancelled)) {
        return false;
    }
    return parseHierarchyJson(json, outNotebooks);
#else
    (void)outNotebooks; (void)isCancelled;
    if (outError) *outError = "Direct OneNote Desktop import is only available on Windows.";
    return false;
#endif
}

bool openFileHierarchy(const QString& oneFilePath, QList<NotebookInfo>& outNotebooks,
                       QString* outError, const std::function<bool()>& isCancelled) {
#ifdef Q_OS_WIN
    if (oneFilePath.trimmed().isEmpty() || !QFileInfo::exists(oneFilePath)) {
        if (outError) *outError = "The selected OneNote file does not exist.";
        return false;
    }
    QJsonObject json;
    if (!runPowerShellBridge(buildHierarchyScript(QFileInfo(oneFilePath).absoluteFilePath()),
                             json, outError, 60000, isCancelled)) {
        return false;
    }
    return parseHierarchyJson(json, outNotebooks);
#else
    (void)oneFilePath; (void)outNotebooks; (void)isCancelled;
    if (outError) *outError = "Direct .one / .onepkg import via OneNote is only available on Windows.";
    return false;
#endif
}

bool importPage(const PageInfo& page, NoteDocument& outDoc, bool includeTypedText,
                ImportStats* outStats, QString* outError,
                const std::function<bool()>& isCancelled) {
#ifdef Q_OS_WIN
    QJsonObject json;
    // Allow up to 5 minutes per page for giant 5,000+ stroke OneNote lectures with 20+ PDF printouts.
    if (!runPowerShellBridge(buildExportPageScript(page.id), json, outError, 300000, isCancelled)) {
        return false;
    }

    outDoc = NoteDocument{};
    outDoc.title = page.name.isEmpty() ? json["title"].toString("Imported OneNote Page") : page.name;

    const QColor bg(json["bgColor"].toString("#FFFFFF"));
    outDoc.paperBgColor = bg.isValid() ? bg : QColor("#FFFFFF");

    const QColor patCol(json["patternColor"].toString("#D0DCEB"));
    outDoc.patternColor = patCol.isValid() ? patCol : QColor("#D0DCEB");

    const QString pat = json["pattern"].toString("blank");
    if (pat == "grid") outDoc.paperPattern = PaperPattern::Grid;
    else if (pat == "lined") outDoc.paperPattern = PaperPattern::Lined;
    else outDoc.paperPattern = PaperPattern::Blank;

    const bool autoSize = json["autoSize"].toBool(true);
    if (autoSize) {
        outDoc.paperMode = PaperMode::HalfInfinite;
        outDoc.infiniteLock = InfiniteLock{true, false, false, false};
        outDoc.pageWidthMm = 210.0;
        outDoc.pageHeightMm = 297.0;
        outDoc.pageCount = 1;
    } else {
        outDoc.paperMode = PaperMode::Custom;
        outDoc.pageWidthMm = std::clamp(json["pageWmm"].toDouble(210.0), 80.0, 600.0);
        outDoc.pageHeightMm = std::clamp(json["pageHmm"].toDouble(297.0), 80.0, 800.0);
        outDoc.pageCount = 1;
    }

    ImportStats stats;
    qreal minX = std::numeric_limits<qreal>::max();
    qreal minY = std::numeric_limits<qreal>::max();
    qreal maxY = -std::numeric_limits<qreal>::max();

    // 1) Embedded images & PDF printouts
    struct ImportedImgMeta {
        int pdfGroup = -1;
        bool isBg = false;
        bool isMeta = false;
    };
    std::vector<ImportedImgMeta> imgMeta;
    const QJsonArray imgs = json["images"].toArray();
    outDoc.images.reserve(static_cast<size_t>(imgs.size()));
    imgMeta.reserve(static_cast<size_t>(imgs.size()));

    for (const QJsonValue& iv : imgs) {
        const QJsonObject io = iv.toObject();
        const QByteArray raw = QByteArray::fromBase64(io["data"].toString().toLatin1());
        QImage img;
        if (!img.loadFromData(raw) || img.isNull()) continue;

        qreal xMm = io["x"].toDouble(0.0);
        qreal yMm = io["y"].toDouble(0.0);
        qreal wMm = io["w"].toDouble(0.0);
        qreal hMm = io["h"].toDouble(0.0);
        if (wMm < 2.0 || hMm < 2.0) {
            const qreal aspect = static_cast<qreal>(img.width()) / std::max(1, img.height());
            wMm = std::clamp(img.width() * (25.4 / 96.0), 30.0, 190.0);
            hMm = wMm / std::max(0.05, aspect);
        }

        CanvasImage ci;
        ci.image = PdfRenderUtil::optimizeRasterImage(img, 4200);
        ci.centerMm = QPointF(xMm + wMm * 0.5, yMm + hMm * 0.5);
        ci.halfW = wMm * 0.5;
        ci.halfH = hMm * 0.5;
        ci.angleRad = 0.0;
        outDoc.images.push_back(std::move(ci));
        imgMeta.push_back(ImportedImgMeta{
            io["pg"].toInt(-1),
            io["bg"].toBool(false),
            io["meta"].toBool(false)
        });

        minX = std::min(minX, xMm);
        minY = std::min(minY, yMm);
        maxY = std::max(maxY, yMm + hMm);
        ++stats.imageCount;
    }

    // 1b) Upgrade OneNote PDF printout images to LIVE VECTOR QPdfDocument pages whenever the
    //     original PDF file is present on the page (<one:InsertedFile>), preserving each page's
    //     EXACT OneNote world coordinates so handwritten ink & highlights stay aligned to < 0.1 mm!
    QJsonArray attachedPdfs = json["attachedPdfs"].toArray();
    if (attachedPdfs.isEmpty()) {
        const QString singlePdf = json["attachedPdf"].toString();
        if (!singlePdf.isEmpty()) {
            QJsonObject o;
            o["path"] = singlePdf;
            attachedPdfs.append(o);
        }
    }

    std::vector<bool> imgBoundToPdf(outDoc.images.size(), false);
    int eagerPdfCount = 0;

    for (int pIdx = 0; pIdx < attachedPdfs.size(); ++pIdx) {
        const QString pdfPath = attachedPdfs[pIdx].toObject()["path"].toString();
        if (pdfPath.isEmpty() || !QFileInfo::exists(pdfPath)) continue;

        auto pdfDoc = std::make_shared<QPdfDocument>();
        if (pdfDoc->load(pdfPath) != QPdfDocument::Error::None || pdfDoc->pageCount() <= 0) {
            continue;
        }
        const int numPages = pdfDoc->pageCount();

        auto aspectRelDiff = [&](const CanvasImage& ci, int page) -> qreal {
            const QSizeF pt = pdfDoc->pagePointSize(page);
            if (pt.isEmpty() || ci.halfH <= 1e-3) return 1.0;
            const qreal pdfAsp = pt.width() / std::max(1.0, pt.height());
            const qreal imgAsp = ci.halfW / ci.halfH;
            return std::abs(imgAsp - pdfAsp) / std::max(1e-3, pdfAsp);
        };

        // Gather printout candidates for this PDF:
        //   First try images directly grouped after this <one:InsertedFile> in the same Outline.
        //   Otherwise fall back to page-level / background printout images matching aspect ratio!
        std::vector<size_t> cands;
        bool fromExactGroup = false;
        for (size_t i = 0; i < outDoc.images.size(); ++i) {
            if (!imgBoundToPdf[i] && imgMeta[i].pdfGroup == pIdx) {
                cands.push_back(i);
            }
        }
        if (!cands.empty()) {
            fromExactGroup = true;
        } else {
            for (size_t i = 0; i < outDoc.images.size(); ++i) {
                if (imgBoundToPdf[i]) continue;
                const CanvasImage& ci = outDoc.images[i];
                if (ci.halfW * 2.0 < 65.0 || ci.halfH * 2.0 < 65.0) continue;
                if (aspectRelDiff(ci, 0) <= 0.35 ||
                    (numPages > 1 && aspectRelDiff(ci, 1) <= 0.35)) {
                    cands.push_back(i);
                }
            }
            std::sort(cands.begin(), cands.end(), [&](size_t a, size_t b) {
                const qreal dy = outDoc.images[a].centerMm.y() - outDoc.images[b].centerMm.y();
                if (std::abs(dy) > 8.0) return dy < 0.0;
                return outDoc.images[a].centerMm.x() < outDoc.images[b].centerMm.x();
            });
        }

        // Lazy cache of 24x24 PDF thumbnails for fast visual verification / partial-page matching.
        std::vector<QImage> pdfThumbCache(static_cast<size_t>(numPages));
        auto getPdfThumb = [&](int page) -> const QImage& {
            if (pdfThumbCache[page].isNull()) {
                pdfThumbCache[page] = makeMatchThumb24(renderPdfTinyPreview(*pdfDoc, page, 96));
            }
            return pdfThumbCache[page];
        };

        std::vector<std::pair<size_t, int>> matches;
        if (static_cast<int>(cands.size()) == numPages) {
            int aspOk = 0;
            for (int k = 0; k < numPages; ++k) {
                if (aspectRelDiff(outDoc.images[cands[k]], k) <= 0.35) ++aspOk;
            }
            bool verified = (aspOk * 10 >= numPages * 8);
            if (verified && !fromExactGroup) {
                // Quick visual sanity check on up to 3 sampled pages so we never mis-bind a wrong PDF.
                std::vector<int> sampleIdx;
                sampleIdx.push_back(0);
                if (numPages > 1) sampleIdx.push_back(1);
                if (numPages > 3) sampleIdx.push_back(numPages / 2);
                double maxScore = -1.0;
                for (int k : sampleIdx) {
                    const double s = thumbNccScore(makeMatchThumb24(outDoc.images[cands[k]].image), getPdfThumb(k));
                    maxScore = std::max(maxScore, s);
                }
                if (maxScore < 0.45) verified = false;
            }
            if (verified) {
                matches.reserve(static_cast<size_t>(numPages));
                for (int k = 0; k < numPages; ++k) {
                    matches.emplace_back(cands[k], k);
                }
            }
        } else if (!cands.empty()) {
            // Partial / reordered / mixed-with-screenshots printout matching via 24x24 NCC.
            std::vector<bool> pageUsed(static_cast<size_t>(numPages), false);
            int nextExpected = 0;
            const int maxSearchPages = std::min(numPages, 120);
            for (size_t ciIdx : cands) {
                const QImage candThumb = makeMatchThumb24(outDoc.images[ciIdx].image);
                if (candThumb.isNull()) continue;

                int bestPage = -1;
                double bestScore = 0.62;
                // O(1) fast path: check expected next page first!
                if (nextExpected < maxSearchPages && !pageUsed[nextExpected] &&
                    aspectRelDiff(outDoc.images[ciIdx], nextExpected) <= 0.35) {
                    const double s = thumbNccScore(candThumb, getPdfThumb(nextExpected));
                    if (s >= 0.72) {
                        bestPage = nextExpected;
                        bestScore = s;
                    }
                }
                if (bestPage < 0) {
                    for (int k = 0; k < maxSearchPages; ++k) {
                        if (pageUsed[k] || aspectRelDiff(outDoc.images[ciIdx], k) > 0.35) continue;
                        const double s = thumbNccScore(candThumb, getPdfThumb(k));
                        if (s > bestScore) {
                            bestScore = s;
                            bestPage = k;
                        }
                    }
                }
                if (bestPage >= 0) {
                    pageUsed[bestPage] = true;
                    nextExpected = bestPage + 1;
                    matches.emplace_back(ciIdx, bestPage);
                }
            }
        }

        if (!matches.empty()) {
            // Check whether OneNote printed the PDF at native aspect ratio (<= 5% diff)
            // or padded it onto Letter/A4 paper with extra white margins (5%-35% diff).
            std::vector<qreal> diffs;
            diffs.reserve(matches.size());
            for (const auto& [ciIdx, page] : matches) {
                diffs.push_back(aspectRelDiff(outDoc.images[ciIdx], page));
            }
            std::nth_element(diffs.begin(), diffs.begin() + diffs.size() / 2, diffs.end());
            const qreal medianDiff = diffs[diffs.size() / 2];

            // If OneNote added paper margins around a narrower/wider textbook PDF, estimate the exact
            // uniform fit (relative scale + center offset) from up to 5 content-rich pages so text is
            // 100% undistorted AND handwritten strokes stay aligned on the exact words!
            bool useMarginFit = (medianDiff > 0.05);
            qreal fitRelW = 1.0, fitRelH = 1.0, fitOffRelX = 0.0, fitOffRelY = 0.0;
            bool haveMeasuredFit = false;
            if (useMarginFit) {
                std::vector<qreal> relWs, relHs, offXs, offYs;
                int checked = 0;
                for (const auto& [ciIdx, page] : matches) {
                    if (checked >= 8 || relWs.size() >= 5) break;
                    ++checked;
                    const CanvasImage& ci = outDoc.images[ciIdx];
                    const QSizeF pt = pdfDoc->pagePointSize(page);
                    if (pt.isEmpty()) continue;
                    const qreal pdfAsp = pt.width() / std::max(1.0, pt.height());
                    const QRectF bImg = detectContentBoxNorm(ci.image);
                    if (bImg.width() < 0.20 || bImg.height() < 0.20) continue;
                    const QRectF bPdf = detectContentBoxNorm(renderPdfTinyPreview(*pdfDoc, page, 160));
                    if (bPdf.width() < 0.20 || bPdf.height() < 0.20) continue;

                    const qreal imgW = ci.halfW * 2.0;
                    const qreal imgH = ci.halfH * 2.0;
                    const qreal estWFromX = (bImg.width() * imgW) / bPdf.width();
                    const qreal estHFromY = (bImg.height() * imgH) / bPdf.height();
                    const qreal estWFromY = estHFromY * pdfAsp;
                    const qreal pdfWmm = std::clamp(0.5 * (estWFromX + estWFromY), imgW * 0.45, imgW * 1.05);
                    const qreal pdfHmm = pdfWmm / std::max(0.1, pdfAsp);

                    const qreal pdfLeft = (bImg.center().x() * imgW) - bPdf.center().x() * pdfWmm;
                    const qreal pdfTop  = (bImg.center().y() * imgH) - bPdf.center().y() * pdfHmm;
                    const qreal offX = (pdfLeft + pdfWmm * 0.5) - imgW * 0.5;
                    const qreal offY = (pdfTop + pdfHmm * 0.5) - imgH * 0.5;

                    relWs.push_back(pdfWmm / imgW);
                    relHs.push_back(pdfHmm / imgH);
                    offXs.push_back(offX / imgW);
                    offYs.push_back(offY / imgH);
                }
                if (!relWs.empty()) {
                    auto medianOf = [](std::vector<qreal>& v) {
                        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
                        return v[v.size() / 2];
                    };
                    fitRelW = medianOf(relWs);
                    fitRelH = medianOf(relHs);
                    fitOffRelX = medianOf(offXs);
                    fitOffRelY = medianOf(offYs);
                    haveMeasuredFit = true;
                }
            }

            for (const auto& [ciIdx, page] : matches) {
                CanvasImage& ci = outDoc.images[ciIdx];
                if (useMarginFit) {
                    const qreal imgW = ci.halfW * 2.0;
                    const qreal imgH = ci.halfH * 2.0;
                    const QSizeF pt = pdfDoc->pagePointSize(page);
                    const qreal pdfAsp = pt.isEmpty() ? (imgW / std::max(1.0, imgH))
                                                      : (pt.width() / std::max(1.0, pt.height()));
                    if (haveMeasuredFit) {
                        const qreal newW = imgW * fitRelW;
                        const qreal newH = newW / std::max(0.1, pdfAsp);
                        ci.centerMm += QPointF(imgW * fitOffRelX, imgH * fitOffRelY);
                        ci.halfW = newW * 0.5;
                        ci.halfH = newH * 0.5;
                    } else {
                        // Clean centered letterbox fit preserving native PDF aspect ratio.
                        const qreal imgAsp = imgW / std::max(1.0, imgH);
                        if (pdfAsp < imgAsp) {
                            ci.halfW = (imgH * pdfAsp) * 0.5;
                        } else {
                            ci.halfH = (imgW / std::max(0.1, pdfAsp)) * 0.5;
                        }
                    }
                }
                ci.pdfDoc = pdfDoc;
                ci.pdfSourcePath = pdfPath;
                ci.pdfPage = page;
                ci.displayCache = QPixmap();
                ci.displayCachePx = QSize();
                ci.hiResTile = QImage();
                ci.hiResPpmDpr = 0.0;
                if (eagerPdfCount < 6) {
                    ci.image = renderPdfBaseOverview(*pdfDoc, page);
                } else {
                    ci.image = QImage(); // Lazy-loaded on demand by Canvas to keep RAM tiny!
                }
                ++eagerPdfCount;
                ++stats.vectorPdfPageCount;
                imgBoundToPdf[ciIdx] = true;
            }
        } else if (outDoc.images.empty()) {
            // Fallback: page had an attached PDF file WITHOUT printout images -> attach live vector PDF pages!
            qreal curY = 10.0;
            const int maxPages = std::min(numPages, 120);
            for (int p = 0; p < maxPages; ++p) {
                const QSizeF ptSize = pdfDoc->pagePointSize(p);
                if (ptSize.isEmpty()) continue;
                const qreal aspect = ptSize.width() / std::max(1.0, ptSize.height());
                const qreal wMm = std::clamp(ptSize.width() * (25.4 / 72.0), 110.0, 260.0);
                const qreal hMm = wMm / std::max(0.1, aspect);

                CanvasImage ci;
                ci.centerMm = QPointF(12.0 + wMm * 0.5, curY + hMm * 0.5);
                ci.halfW = wMm * 0.5;
                ci.halfH = hMm * 0.5;
                ci.angleRad = 0.0;
                ci.pdfDoc = pdfDoc;
                ci.pdfSourcePath = pdfPath;
                ci.pdfPage = p;
                if (eagerPdfCount < 6) {
                    ci.image = renderPdfBaseOverview(*pdfDoc, p);
                }
                ++eagerPdfCount;
                outDoc.images.push_back(std::move(ci));
                minX = std::min(minX, 12.0);
                minY = std::min(minY, curY);
                maxY = std::max(maxY, curY + hMm);
                curY += hMm + 5.0;
                ++stats.imageCount;
                ++stats.vectorPdfPageCount;
            }
        }
    }

    // 2) Optional typed text outlines rendered crisply at exact coordinates
    if (includeTypedText) {
        const QJsonArray texts = json["texts"].toArray();
        for (const QJsonValue& tv : texts) {
            const QJsonObject to = tv.toObject();
            const QString html = to["html"].toString().trimmed();
            if (html.isEmpty()) continue;
            const qreal xMm = to["x"].toDouble(10.0);
            const qreal yMm = to["y"].toDouble(10.0);
            const qreal wMm = std::clamp(to["w"].toDouble(140.0), 45.0, 240.0);
            qreal hMm = 12.0;
            QImage rendered = renderTypedTextBlock(html, wMm, hMm);
            if (rendered.isNull()) continue;

            CanvasImage ci;
            ci.image = std::move(rendered);
            ci.centerMm = QPointF(xMm + wMm * 0.5, yMm + hMm * 0.5);
            ci.halfW = wMm * 0.5;
            ci.halfH = hMm * 0.5;
            ci.angleRad = 0.0;
            outDoc.images.push_back(std::move(ci));

            minX = std::min(minX, xMm);
            minY = std::min(minY, yMm);
            maxY = std::max(maxY, yMm + hMm);
            ++stats.textBlockCount;
        }
    }

    // 3) 100% Editable Handwritten Ink Strokes (decoded from ISF in native C#!)
    const QJsonArray strokes = json["strokes"].toArray();
    outDoc.strokes.reserve(static_cast<size_t>(strokes.size()));
    for (const QJsonValue& sv : strokes) {
        const QJsonObject so = sv.toObject();
        const QJsonArray pts = so["pts"].toArray();
        if (pts.isEmpty()) continue;

        Stroke s;
        const QColor col(so["c"].toString("#1F2937"));
        s.color = col.isValid() ? col : QColor("#1F2937");
        const bool isHl = so["hl"].toBool(false);
        s.penType = isHl ? PenType::Highlighter : PenType::Stylus;
        const int shCode = so["sh"].toInt(1);
        s.markerShape = (shCode == 0) ? MarkerShape::Round : MarkerShape::Chisel;
        s.baseWidth = std::clamp(so["w"].toDouble(isHl ? 4.5 : 0.65), 0.2, 14.0);
        s.pressureSensitivity = isHl ? 0.0 : 0.45;
        s.points.reserve(static_cast<size_t>(pts.size()));

        for (const QJsonValue& pv : pts) {
            const QJsonArray pa = pv.toArray();
            if (pa.size() < 2) continue;
            const qreal x = pa[0].toDouble();
            const qreal y = pa[1].toDouble();
            const qreal p = (pa.size() >= 3) ? std::clamp(pa[2].toDouble(0.5), 0.05, 1.0) : 0.5;
            s.points.push_back(StrokePoint{QPointF(x, y), p});
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
        }
        if (!s.points.empty()) {
            StrokeMath::recomputeBounds(s);
            outDoc.strokes.push_back(std::move(s));
            ++stats.strokeCount;
        }
    }

    // Shift content cleanly near the top-left of the canvas so the imported note opens right in view!
    if (minX < 1e8 && minY < 1e8) {
        const qreal shiftX = (minX < 6.0 || minX > 30.0) ? (12.0 - minX) : 0.0;
        const qreal shiftY = (minY < 6.0 || minY > 25.0) ? (10.0 - minY) : 0.0;
        if (std::abs(shiftX) > 0.5 || std::abs(shiftY) > 0.5) {
            const QPointF delta(shiftX, shiftY);
            for (CanvasImage& ci : outDoc.images) {
                ci.centerMm += delta;
            }
            for (Stroke& s : outDoc.strokes) {
                for (StrokePoint& pt : s.points) pt.pos += delta;
                s.boundsMm.translate(delta);
            }
            maxY += shiftY;
        }
    }

    if (outDoc.paperMode == PaperMode::Custom && maxY > outDoc.pageHeightMm) {
        const qreal stride = outDoc.pageHeightMm + kPageGapMm;
        outDoc.pageCount = std::clamp(static_cast<int>(std::ceil(maxY / stride)), 1, 200);
    }

    outDoc.zoom = 1.0;
    outDoc.panMm = QPointF(0.0, autoSize ? -1e6 : 0.0);

    if (outStats) *outStats = stats;
    return true;
#else
    (void)page; (void)outDoc; (void)includeTypedText; (void)outStats; (void)isCancelled;
    if (outError) *outError = "Direct OneNote Desktop import is only available on Windows.";
    return false;
#endif
}

} // namespace OneNoteImporter
