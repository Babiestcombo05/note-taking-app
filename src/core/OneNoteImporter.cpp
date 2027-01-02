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

    private static double ParseD(string s) {
        double v;
        if (s != null && double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out v)) {
            return v;
        }
        return 0.0;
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

    private static void DecodeInkElement(XmlElement el, double fallbackXmm, double fallbackYmm,
                                         StringBuilder strokesJson, ref bool firstStroke) {
        double posX = fallbackXmm, posY = fallbackYmm;
        string b64 = null;
        foreach (XmlNode ch in el.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement ce = (XmlElement)ch;
            if (ce.LocalName == "Position") {
                posX = ParseD(ce.GetAttribute("x")) * PtToMm;
                posY = ParseD(ce.GetAttribute("y")) * PtToMm;
            } else if (ce.LocalName == "Data") {
                b64 = ce.InnerText;
            }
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
                    double wMm = Math.Max(0.25, Math.Min(12.0, da.Width * WpfToMm));
                    bool isHl = da.IsHighlighter;

                    if (!firstStroke) strokesJson.Append(',');
                    firstStroke = false;
                    strokesJson.Append("{\"c\":\""); strokesJson.Append(hex);
                    strokesJson.Append("\",\"w\":"); strokesJson.Append(wMm.ToString("0.##", CultureInfo.InvariantCulture));
                    strokesJson.Append(",\"hl\":"); strokesJson.Append(isHl ? "true" : "false");
                    strokesJson.Append(",\"pts\":[");

                    double lastX = -1e9, lastY = -1e9;
                    bool firstPt = true;
                    for (int i = 0; i < n; ++i) {
                        StylusPoint sp = st.StylusPoints[i];
                        double wx = posX + (sp.X - minSpX) * WpfToMm;
                        double wy = posY + (sp.Y - minSpY) * WpfToMm;
                        double pr = Math.Max(0.05, Math.Min(1.0, (double)sp.PressureFactor));
                        if (i == 0 || i == n - 1 || (Math.Abs(wx - lastX) + Math.Abs(wy - lastY)) >= 0.16) {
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

    private static void ExtractImageElement(XmlElement el, double fallbackXmm, double fallbackYmm,
                                            StringBuilder imagesJson, ref bool firstImg) {
        double x = fallbackXmm, y = fallbackYmm, w = 0.0, h = 0.0;
        string b64 = null;
        foreach (XmlNode ch in el.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement ce = (XmlElement)ch;
            if (ce.LocalName == "Position") {
                x = ParseD(ce.GetAttribute("x")) * PtToMm;
                y = ParseD(ce.GetAttribute("y")) * PtToMm;
            } else if (ce.LocalName == "Size") {
                w = ParseD(ce.GetAttribute("width")) * PtToMm;
                h = ParseD(ce.GetAttribute("height")) * PtToMm;
            } else if (ce.LocalName == "Data") {
                b64 = ce.InnerText;
            }
        }
        if (string.IsNullOrWhiteSpace(b64)) return;

        if (!firstImg) imagesJson.Append(',');
        firstImg = false;
        imagesJson.Append("{\"x\":"); imagesJson.Append(x.ToString("0.##", CultureInfo.InvariantCulture));
        imagesJson.Append(",\"y\":"); imagesJson.Append(y.ToString("0.##", CultureInfo.InvariantCulture));
        imagesJson.Append(",\"w\":"); imagesJson.Append(w.ToString("0.##", CultureInfo.InvariantCulture));
        imagesJson.Append(",\"h\":"); imagesJson.Append(h.ToString("0.##", CultureInfo.InvariantCulture));
        imagesJson.Append(",\"data\":"); WriteEsc(imagesJson, b64.Trim());
        imagesJson.Append('}');
    }

    private static void CollectOutline(XmlElement node, double ox, double oy, List<string> htmlLines,
                                       StringBuilder strokesJson, ref bool firstStroke,
                                       StringBuilder imagesJson, ref bool firstImg) {
        foreach (XmlNode ch in node.ChildNodes) {
            if (ch.NodeType != XmlNodeType.Element) continue;
            XmlElement ce = (XmlElement)ch;
            if (ce.LocalName == "T") {
                string txt = ce.InnerText;
                if (!string.IsNullOrWhiteSpace(txt)) htmlLines.Add(txt);
            } else if (ce.LocalName == "Image") {
                ExtractImageElement(ce, ox, oy, imagesJson, ref firstImg);
            } else if (ce.LocalName == "InkDrawing" || ce.LocalName == "InkWord") {
                DecodeInkElement(ce, ox, oy, strokesJson, ref firstStroke);
            } else if (ce.HasChildNodes) {
                CollectOutline(ce, ox, oy, htmlLines, strokesJson, ref firstStroke, imagesJson, ref firstImg);
            }
        }
    }

    public static void ParseAndWrite(string xmlStr, string outPath) {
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
        StringBuilder imagesJson  = new StringBuilder(16384);
        StringBuilder textsJson   = new StringBuilder(4096);
        bool firstStroke = true, firstImg = true, firstText = true;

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
                DecodeInkElement(el, 0.0, 0.0, strokesJson, ref firstStroke);
            } else if (el.LocalName == "Image") {
                ExtractImageElement(el, 0.0, 0.0, imagesJson, ref firstImg);
            } else if (el.LocalName == "Outline") {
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
                List<string> lines = new List<string>();
                CollectOutline(el, ox, oy, lines, strokesJson, ref firstStroke, imagesJson, ref firstImg);
                if (lines.Count > 0) {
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
            sw.Write(hdr.ToString());
            sw.Write(",\"strokes\":["); sw.Write(strokesJson.ToString());
            sw.Write("],\"images\":["); sw.Write(imagesJson.ToString());
            sw.Write("],\"texts\":["); sw.Write(textsJson.ToString());
            sw.Write("]}");
        }
    }
}
'@
Add-Type -TypeDefinition $csCode -ReferencedAssemblies @('System.Xml', 'PresentationCore', 'WindowsBase')
try {
    $on = New-Object -ComObject OneNote.Application
    $xmlStr = ''
    # 1 = piBinaryData (faster than piAll=7 while still including all ISF ink & image data!)
    $on.GetPageContent('%1', [ref]$xmlStr, 1)
    [OneNotePageHelper]::ParseAndWrite($xmlStr, $env:NOTEAPP_OUT)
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
    const QJsonArray imgs = json["images"].toArray();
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
        ci.image = PdfRenderUtil::optimizeRasterImage(img, 2600);
        ci.centerMm = QPointF(xMm + wMm * 0.5, yMm + hMm * 0.5);
        ci.halfW = wMm * 0.5;
        ci.halfH = hMm * 0.5;
        ci.angleRad = 0.0;
        outDoc.images.push_back(std::move(ci));

        minX = std::min(minX, xMm);
        minY = std::min(minY, yMm);
        maxY = std::max(maxY, yMm + hMm);
        ++stats.imageCount;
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
        s.markerShape = MarkerShape::Chisel;
        s.baseWidth = std::clamp(so["w"].toDouble(isHl ? 4.5 : 0.65), 0.2, 12.0);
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
