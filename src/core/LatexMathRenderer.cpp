#include "core/LatexMathRenderer.h"

#include <QAbstractTextDocumentLayout>
#include <QBuffer>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QTextDocument>

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

namespace {

// =============================================================================
// 1. LaTeX Symbol Lookup Table (Greek, Quantum Physics, Calculus, Logic, Sets)
// =============================================================================

const std::unordered_map<std::string, QString>& symbolTable() {
    static const std::unordered_map<std::string, QString> map = {
        // Lowercase Greek
        {"alpha", QString::fromUtf8("α")},      {"beta", QString::fromUtf8("β")},
        {"gamma", QString::fromUtf8("γ")},      {"delta", QString::fromUtf8("δ")},
        {"epsilon", QString::fromUtf8("ϵ")},    {"varepsilon", QString::fromUtf8("ε")},
        {"zeta", QString::fromUtf8("ζ")},       {"eta", QString::fromUtf8("η")},
        {"theta", QString::fromUtf8("θ")},      {"vartheta", QString::fromUtf8("ϑ")},
        {"iota", QString::fromUtf8("ι")},       {"kappa", QString::fromUtf8("κ")},
        {"lambda", QString::fromUtf8("λ")},     {"mu", QString::fromUtf8("μ")},
        {"nu", QString::fromUtf8("ν")},         {"xi", QString::fromUtf8("ξ")},
        {"pi", QString::fromUtf8("π")},         {"varpi", QString::fromUtf8("ϖ")},
        {"rho", QString::fromUtf8("ρ")},        {"varrho", QString::fromUtf8("ϱ")},
        {"sigma", QString::fromUtf8("σ")},      {"varsigma", QString::fromUtf8("ς")},
        {"tau", QString::fromUtf8("τ")},        {"upsilon", QString::fromUtf8("υ")},
        {"phi", QString::fromUtf8("ϕ")},        {"varphi", QString::fromUtf8("φ")},
        {"chi", QString::fromUtf8("χ")},        {"psi", QString::fromUtf8("ψ")},
        {"omega", QString::fromUtf8("ω")},
        // Uppercase Greek
        {"Gamma", QString::fromUtf8("Γ")},      {"Delta", QString::fromUtf8("Δ")},
        {"Theta", QString::fromUtf8("Θ")},      {"Lambda", QString::fromUtf8("Λ")},
        {"Xi", QString::fromUtf8("Ξ")},         {"Pi", QString::fromUtf8("Π")},
        {"Sigma", QString::fromUtf8("Σ")},      {"Upsilon", QString::fromUtf8("Υ")},
        {"Phi", QString::fromUtf8("Φ")},        {"Psi", QString::fromUtf8("Ψ")},
        {"Omega", QString::fromUtf8("Ω")},
        // Quantum Physics, Calculus & Linear Algebra
        {"hbar", QString::fromUtf8("ℏ")},       {"hslash", QString::fromUtf8("ℏ")},
        {"ell", QString::fromUtf8("ℓ")},        {"nabla", QString::fromUtf8("∇")},
        {"partial", QString::fromUtf8("∂")},    {"infty", QString::fromUtf8("∞")},
        {"dagger", QString::fromUtf8("†")},     {"ddagger", QString::fromUtf8("‡")},
        {"otimes", QString::fromUtf8("⊗")},     {"oplus", QString::fromUtf8("⊕")},
        {"odot", QString::fromUtf8("⊙")},       {"perp", QString::fromUtf8("⊥")},
        {"parallel", QString::fromUtf8("∥")},   {"angle", QString::fromUtf8("∠")},
        {"degree", QString::fromUtf8("°")},     {"Re", QString::fromUtf8("Re")},
        {"Im", QString::fromUtf8("Im")},        {"aleph", QString::fromUtf8("ℵ")},
        {"prime", QString::fromUtf8("′")},      {"star", QString::fromUtf8("⋆")},
        {"ast", QString::fromUtf8("∗")},        {"circ", QString::fromUtf8("∘")},
        {"bullet", QString::fromUtf8("•")},     {"propto", QString::fromUtf8("∝")},
        // Operators & Relations
        {"pm", QString::fromUtf8("±")},         {"mp", QString::fromUtf8("∓")},
        {"times", QString::fromUtf8("×")},      {"cdot", QString::fromUtf8("·")},
        {"div", QString::fromUtf8("÷")},        {"neq", QString::fromUtf8("≠")},
        {"ne", QString::fromUtf8("≠")},         {"approx", QString::fromUtf8("≈")},
        {"equiv", QString::fromUtf8("≡")},      {"sim", QString::fromUtf8("∼")},
        {"simeq", QString::fromUtf8("≃")},      {"cong", QString::fromUtf8("≅")},
        {"le", QString::fromUtf8("≤")},         {"leq", QString::fromUtf8("≤")},
        {"ge", QString::fromUtf8("≥")},         {"geq", QString::fromUtf8("≥")},
        {"ll", QString::fromUtf8("≪")},         {"gg", QString::fromUtf8("≫")},
        {"to", QString::fromUtf8("→")},         {"rightarrow", QString::fromUtf8("→")},
        {"leftarrow", QString::fromUtf8("←")},  {"leftrightarrow", QString::fromUtf8("↔")},
        {"Rightarrow", QString::fromUtf8("⇒")}, {"Leftarrow", QString::fromUtf8("⇐")},
        {"Leftrightarrow", QString::fromUtf8("⇔")}, {"implies", QString::fromUtf8("⇒")},
        {"iff", QString::fromUtf8("⇔")},        {"mapsto", QString::fromUtf8("↦")},
        {"uparrow", QString::fromUtf8("↑")},    {"downarrow", QString::fromUtf8("↓")},
        // Sets & Logic
        {"in", QString::fromUtf8("∈")},         {"notin", QString::fromUtf8("∉")},
        {"ni", QString::fromUtf8("∋")},         {"subset", QString::fromUtf8("⊂")},
        {"subseteq", QString::fromUtf8("⊆")},   {"supset", QString::fromUtf8("⊃")},
        {"supseteq", QString::fromUtf8("⊇")},   {"cup", QString::fromUtf8("∪")},
        {"cap", QString::fromUtf8("∩")},        {"emptyset", QString::fromUtf8("∅")},
        {"varnothing", QString::fromUtf8("∅")}, {"forall", QString::fromUtf8("∀")},
        {"exists", QString::fromUtf8("∃")},     {"neg", QString::fromUtf8("¬")},
        {"land", QString::fromUtf8("∧")},       {"lor", QString::fromUtf8("∨")},
        {"therefore", QString::fromUtf8("∴")},  {"because", QString::fromUtf8("∵")},
        {"setminus", QString::fromUtf8("∖")},   {"mid", QString::fromUtf8("|")},
        // Delimiters & Dots
        {"langle", QString::fromUtf8("⟨")},     {"rangle", QString::fromUtf8("⟩")},
        {"lfloor", QString::fromUtf8("⌊")},     {"rfloor", QString::fromUtf8("⌋")},
        {"lceil", QString::fromUtf8("⌈")},      {"rceil", QString::fromUtf8("⌉")},
        {"vert", QString::fromUtf8("|")},       {"Vert", QString::fromUtf8("‖")},
        {"|", QString::fromUtf8("‖")},          {"{", "{"},
        {"}", "}"},                             {"%", "%"},
        {"&", "&"},                             {"$", "$"},
        {"#", "#"},                             {"_", "_"},
        {"dots", QString::fromUtf8("…")},       {"ldots", QString::fromUtf8("…")},
        {"cdots", QString::fromUtf8("⋯")},      {"vdots", QString::fromUtf8("⋮")},
        {"ddots", QString::fromUtf8("⋱")},
    };
    return map;
}

bool isUprightFunction(const std::string& cmd) {
    static const std::unordered_map<std::string, bool> funcs = {
        {"sin", true}, {"cos", true}, {"tan", true}, {"cot", true}, {"sec", true}, {"csc", true},
        {"arcsin", true}, {"arccos", true}, {"arctan", true}, {"sinh", true}, {"cosh", true}, {"tanh", true},
        {"ln", true}, {"log", true}, {"exp", true}, {"det", true}, {"dim", true}, {"ker", true},
        {"Tr", true}, {"tr", true}, {"diag", true}, {"arg", true}, {"deg", true}, {"gcd", true},
        {"min", true}, {"max", true}, {"sup", true}, {"inf", true}, {"lim", true}, {"mod", true},
        {"Pr", true}, {"sgn", true}, {"var", true}, {"cov", true}
    };
    return funcs.find(cmd) != funcs.end();
}

QString mapBlackboardBold(const QString& s) {
    QString out;
    for (QChar ch : s) {
        switch (ch.unicode()) {
        case 'R': out += QString::fromUtf8("ℝ"); break;
        case 'C': out += QString::fromUtf8("ℂ"); break;
        case 'N': out += QString::fromUtf8("ℕ"); break;
        case 'Z': out += QString::fromUtf8("ℤ"); break;
        case 'Q': out += QString::fromUtf8("ℚ"); break;
        case 'H': out += QString::fromUtf8("ℍ"); break;
        case 'E': out += QString::fromUtf8("𝔼"); break;
        case 'P': out += QString::fromUtf8("ℙ"); break;
        case '1': out += QString::fromUtf8("𝟙"); break;
        default: out += ch; break;
        }
    }
    return out;
}

bool isSpacedRelationOrOp(const QString& s) {
    static const QStringList ops = {
        "=", "+", "-", "<", ">",
        QString::fromUtf8("±"), QString::fromUtf8("∓"), QString::fromUtf8("×"),
        QString::fromUtf8("·"), QString::fromUtf8("÷"), QString::fromUtf8("≠"),
        QString::fromUtf8("≈"), QString::fromUtf8("≡"), QString::fromUtf8("∼"),
        QString::fromUtf8("≃"), QString::fromUtf8("≅"), QString::fromUtf8("≤"),
        QString::fromUtf8("≥"), QString::fromUtf8("≪"), QString::fromUtf8("≫"),
        QString::fromUtf8("→"), QString::fromUtf8("←"), QString::fromUtf8("↔"),
        QString::fromUtf8("⇒"), QString::fromUtf8("⇐"), QString::fromUtf8("⇔"),
        QString::fromUtf8("↦"), QString::fromUtf8("∈"), QString::fromUtf8("∉"),
        QString::fromUtf8("∝"), QString::fromUtf8("⊗"), QString::fromUtf8("⊕"),
        QString::fromUtf8("⊂"), QString::fromUtf8("⊆"), QString::fromUtf8("∪"),
        QString::fromUtf8("∩")
    };
    return ops.contains(s);
}

// =============================================================================
// 2. Recursive Math AST & Box Metrics Engine
// =============================================================================

struct MathNode {
    enum class Kind {
        Row,
        Text,
        Space,
        Fraction,
        Sqrt,
        Scripts,
        BigOp,
        Accent,
        Delimited,
        Matrix
    };

    Kind kind = Kind::Row;
    QString text;
    bool italic = false;
    bool bold = false;
    bool upright = false;
    qreal spaceEm = 0.0;
    QString leftDelim;
    QString rightDelim;
    QString accentKind; // "hat", "vec", "bar", "overline", "tilde", "dot", "ddot"
    bool stackLimits = false;

    std::vector<std::shared_ptr<MathNode>> children;
    std::shared_ptr<MathNode> num;
    std::shared_ptr<MathNode> den;
    std::shared_ptr<MathNode> base;
    std::shared_ptr<MathNode> sub;
    std::shared_ptr<MathNode> sup;
    std::shared_ptr<MathNode> rootIdx;
    std::vector<std::vector<std::shared_ptr<MathNode>>> rows;

    // Measured box metrics in logical pixels
    qreal width = 0.0;
    qreal ascent = 0.0;
    qreal descent = 0.0;
    qreal fontSizePt = 12.0;
    std::vector<qreal> colWidths;
    std::vector<qreal> rowAscents;
    std::vector<qreal> rowDescents;
};

using NodePtr = std::shared_ptr<MathNode>;

QFont makeMathFont(qreal ptSize, bool italic, bool bold) {
    QFont f("Cambria Math");
    if (!QFontMetricsF(f).inFont(QChar(0x03BB))) { // Check Greek lambda glyph
        f = QFont("Georgia");
    }
    f.setPointSizeF(std::max(5.5, ptSize));
    f.setItalic(italic);
    f.setBold(bold);
    return f;
}

class LatexParser {
public:
    explicit LatexParser(const QString& src) : m_s(src) {}

    NodePtr parseAll() {
        return parseSequence("");
    }

private:
    bool atEnd() const { return m_i >= m_s.size(); }
    QChar peek() const { return atEnd() ? QChar() : m_s[m_i]; }
    QChar next() { return atEnd() ? QChar() : m_s[m_i++]; }

    void skipSpaces() {
        while (!atEnd() && m_s[m_i].isSpace()) ++m_i;
    }

    QString readCommandName() {
        if (atEnd()) return {};
        if (!m_s[m_i].isLetter()) {
            return QString(next());
        }
        const int start = m_i;
        while (!atEnd() && m_s[m_i].isLetter()) ++m_i;
        return m_s.mid(start, m_i - start);
    }

    QString readRawGroup() {
        skipSpaces();
        if (atEnd()) return {};
        if (peek() != '{') {
            return QString(next());
        }
        ++m_i; // consume '{'
        int depth = 1;
        const int start = m_i;
        while (!atEnd() && depth > 0) {
            const QChar c = m_s[m_i];
            if (c == '\\' && m_i + 1 < m_s.size()) {
                m_i += 2;
                continue;
            }
            if (c == '{') ++depth;
            else if (c == '}') --depth;
            if (depth > 0) ++m_i;
        }
        const QString inner = m_s.mid(start, m_i - start);
        if (!atEnd() && peek() == '}') ++m_i;
        return inner;
    }

    QString readOptionalBracket() {
        skipSpaces();
        if (atEnd() || peek() != '[') return {};
        ++m_i;
        int depth = 1;
        const int start = m_i;
        while (!atEnd() && depth > 0) {
            const QChar c = m_s[m_i];
            if (c == '[') ++depth;
            else if (c == ']') --depth;
            if (depth > 0) ++m_i;
        }
        const QString inner = m_s.mid(start, m_i - start);
        if (!atEnd() && peek() == ']') ++m_i;
        return inner;
    }

    QString readDelimiterToken() {
        skipSpaces();
        if (atEnd()) return {};
        if (peek() == '\\') {
            ++m_i;
            const QString cmd = readCommandName();
            if (cmd == "langle") return QString::fromUtf8("⟨");
            if (cmd == "rangle") return QString::fromUtf8("⟩");
            if (cmd == "{" || cmd == "lbrace") return "{";
            if (cmd == "}" || cmd == "rbrace") return "}";
            if (cmd == "|" || cmd == "Vert") return QString::fromUtf8("‖");
            if (cmd == "vert") return "|";
            if (cmd == "lfloor") return QString::fromUtf8("⌊");
            if (cmd == "rfloor") return QString::fromUtf8("⌋");
            if (cmd == "lceil") return QString::fromUtf8("⌈");
            if (cmd == "rceil") return QString::fromUtf8("⌉");
            return cmd;
        }
        return QString(next());
    }

    NodePtr makeTextNode(const QString& t, bool italic, bool bold = false) {
        auto n = std::make_shared<MathNode>();
        n->kind = MathNode::Kind::Text;
        n->text = t;
        n->italic = italic;
        n->bold = bold;
        return n;
    }

    NodePtr makeSpaceNode(qreal em) {
        auto n = std::make_shared<MathNode>();
        n->kind = MathNode::Kind::Space;
        n->spaceEm = em;
        return n;
    }

    NodePtr parseGroupOrAtom() {
        skipSpaces();
        if (atEnd()) return makeTextNode("", false);
        if (peek() == '{') {
            ++m_i;
            auto inner = parseSequence("}");
            if (!atEnd() && peek() == '}') ++m_i;
            return inner;
        }
        return parseSingleAtom();
    }

    NodePtr parseSequence(const QString& stopToken, bool stopAtAmpOrNl = false) {
        auto row = std::make_shared<MathNode>();
        row->kind = MathNode::Kind::Row;

        while (!atEnd()) {
            skipSpaces();
            if (atEnd()) break;

            if (stopToken == "}" && peek() == '}') break;
            if (stopAtAmpOrNl && peek() == '&') break;
            if (stopAtAmpOrNl && m_s.mid(m_i, 2) == "\\\\") break;
            if (stopToken == "\\right" && m_s.mid(m_i, 6) == "\\right" &&
                (m_i + 6 >= m_s.size() || !m_s[m_i + 6].isLetter())) {
                break;
            }
            if (stopToken.startsWith("\\end{") && m_s.mid(m_i, stopToken.size()) == stopToken) {
                break;
            }

            NodePtr atom = parseSingleAtom();
            if (!atom) break;

            // Attach any following ^ (superscript), _ (subscript), or ' (prime)
            NodePtr subNode, supNode;
            while (!atEnd()) {
                skipSpaces();
                if (atEnd()) break;
                const QChar c = peek();
                if (c == '_' && !subNode) {
                    ++m_i;
                    subNode = parseGroupOrAtom();
                } else if (c == '^' && !supNode) {
                    ++m_i;
                    supNode = parseGroupOrAtom();
                } else if (c == '\'') {
                    QString primes;
                    while (!atEnd() && peek() == '\'') {
                        primes += QString::fromUtf8("′");
                        ++m_i;
                    }
                    if (!supNode) {
                        supNode = makeTextNode(primes, false);
                    } else {
                        auto comb = std::make_shared<MathNode>();
                        comb->kind = MathNode::Kind::Row;
                        comb->children.push_back(supNode);
                        comb->children.push_back(makeTextNode(primes, false));
                        supNode = comb;
                    }
                } else {
                    break;
                }
            }

            if (subNode || supNode) {
                if (atom->kind == MathNode::Kind::BigOp) {
                    atom->sub = subNode;
                    atom->sup = supNode;
                    row->children.push_back(atom);
                } else {
                    auto sc = std::make_shared<MathNode>();
                    sc->kind = MathNode::Kind::Scripts;
                    sc->base = atom;
                    sc->sub = subNode;
                    sc->sup = supNode;
                    row->children.push_back(sc);
                }
            } else {
                row->children.push_back(atom);
            }
        }

        if (row->children.size() == 1) {
            return row->children[0];
        }
        return row;
    }

    NodePtr parseSingleAtom() {
        skipSpaces();
        if (atEnd()) return nullptr;
        const QChar c = peek();

        if (c == '{') {
            ++m_i;
            auto inner = parseSequence("}");
            if (!atEnd() && peek() == '}') ++m_i;
            return inner;
        }
        if (c == '}') {
            ++m_i;
            return makeTextNode("", false);
        }

        if (c == '\\') {
            ++m_i;
            const QString cmd = readCommandName();
            const std::string cmdStd = cmd.toStdString();

            // Fractions & Binomials
            if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac" || cmd == "cfrac") {
                auto f = std::make_shared<MathNode>();
                f->kind = MathNode::Kind::Fraction;
                f->num = parseGroupOrAtom();
                f->den = parseGroupOrAtom();
                return f;
            }
            if (cmd == "binom" || cmd == "dbinom") {
                auto d = std::make_shared<MathNode>();
                d->kind = MathNode::Kind::Delimited;
                d->leftDelim = "(";
                d->rightDelim = ")";
                auto mat = std::make_shared<MathNode>();
                mat->kind = MathNode::Kind::Matrix;
                mat->rows.push_back({parseGroupOrAtom()});
                mat->rows.push_back({parseGroupOrAtom()});
                d->base = mat;
                return d;
            }

            // Square roots & nth roots
            if (cmd == "sqrt") {
                auto sq = std::make_shared<MathNode>();
                sq->kind = MathNode::Kind::Sqrt;
                const QString opt = readOptionalBracket();
                if (!opt.isEmpty()) {
                    LatexParser p(opt);
                    sq->rootIdx = p.parseAll();
                }
                sq->base = parseGroupOrAtom();
                return sq;
            }

            // Big operators (integrals, sums, products, limits)
            if (cmd == "int" || cmd == "oint" || cmd == "iint" || cmd == "iiint" ||
                cmd == "sum" || cmd == "prod" || cmd == "lim" || cmd == "bigcup" || cmd == "bigcap") {
                auto op = std::make_shared<MathNode>();
                op->kind = MathNode::Kind::BigOp;
                if (cmd == "int") op->text = QString::fromUtf8("∫");
                else if (cmd == "oint") op->text = QString::fromUtf8("∮");
                else if (cmd == "iint") op->text = QString::fromUtf8("∬");
                else if (cmd == "iiint") op->text = QString::fromUtf8("∭");
                else if (cmd == "sum") { op->text = QString::fromUtf8("∑"); op->stackLimits = true; }
                else if (cmd == "prod") { op->text = QString::fromUtf8("∏"); op->stackLimits = true; }
                else if (cmd == "bigcup") { op->text = QString::fromUtf8("⋃"); op->stackLimits = true; }
                else if (cmd == "bigcap") { op->text = QString::fromUtf8("⋂"); op->stackLimits = true; }
                else if (cmd == "lim") { op->text = "lim"; op->stackLimits = true; op->upright = true; }
                return op;
            }

            // Accents & Vectors
            if (cmd == "hat" || cmd == "widehat" || cmd == "vec" || cmd == "overrightarrow" ||
                cmd == "bar" || cmd == "overline" || cmd == "tilde" || cmd == "widetilde" ||
                cmd == "dot" || cmd == "ddot") {
                auto acc = std::make_shared<MathNode>();
                acc->kind = MathNode::Kind::Accent;
                if (cmd == "hat" || cmd == "widehat") acc->accentKind = "hat";
                else if (cmd == "vec" || cmd == "overrightarrow") acc->accentKind = "vec";
                else if (cmd == "bar" || cmd == "overline") acc->accentKind = "bar";
                else if (cmd == "tilde" || cmd == "widetilde") acc->accentKind = "tilde";
                else acc->accentKind = cmd;
                acc->base = parseGroupOrAtom();
                return acc;
            }

            // Dirac Bra-Ket physics macros
            if (cmd == "ket") {
                auto d = std::make_shared<MathNode>();
                d->kind = MathNode::Kind::Delimited;
                d->leftDelim = "|";
                d->rightDelim = QString::fromUtf8("⟩");
                d->base = parseGroupOrAtom();
                return d;
            }
            if (cmd == "bra") {
                auto d = std::make_shared<MathNode>();
                d->kind = MathNode::Kind::Delimited;
                d->leftDelim = QString::fromUtf8("⟨");
                d->rightDelim = "|";
                d->base = parseGroupOrAtom();
                return d;
            }
            if (cmd == "braket" || cmd == "ip") {
                auto d = std::make_shared<MathNode>();
                d->kind = MathNode::Kind::Delimited;
                d->leftDelim = QString::fromUtf8("⟨");
                d->rightDelim = QString::fromUtf8("⟩");
                d->base = parseGroupOrAtom();
                return d;
            }

            // Dynamic scaled delimiters \left ... \right
            if (cmd == "left") {
                auto d = std::make_shared<MathNode>();
                d->kind = MathNode::Kind::Delimited;
                d->leftDelim = readDelimiterToken();
                d->base = parseSequence("\\right");
                if (m_s.mid(m_i, 6) == "\\right") {
                    m_i += 6;
                    d->rightDelim = readDelimiterToken();
                }
                return d;
            }
            if (cmd == "big" || cmd == "Big" || cmd == "bigg" || cmd == "Bigg" ||
                cmd == "bigl" || cmd == "bigr" || cmd == "Bigl" || cmd == "Bigr" ||
                cmd == "limits" || cmd == "nolimits" || cmd == "displaystyle" || cmd == "textstyle") {
                return makeSpaceNode(0.0);
            }

            // Environments: pmatrix, bmatrix, vmatrix, matrix, cases, aligned
            if (cmd == "begin") {
                const QString env = readRawGroup().trimmed();
                const QString endTag = QString("\\end{%1}").arg(env);
                auto mat = std::make_shared<MathNode>();
                mat->kind = MathNode::Kind::Matrix;

                while (!atEnd()) {
                    skipSpaces();
                    if (m_s.mid(m_i, endTag.size()) == endTag) {
                        m_i += endTag.size();
                        break;
                    }
                    std::vector<NodePtr> rowCells;
                    while (!atEnd()) {
                        rowCells.push_back(parseSequence(endTag, true));
                        skipSpaces();
                        if (!atEnd() && peek() == '&') {
                            ++m_i;
                            continue;
                        }
                        if (m_s.mid(m_i, 2) == "\\\\") {
                            m_i += 2;
                            readOptionalBracket(); // skip optional \\[4pt]
                        }
                        break;
                    }
                    if (!rowCells.empty()) {
                        mat->rows.push_back(std::move(rowCells));
                    }
                }

                QString lDel, rDel;
                if (env == "pmatrix") { lDel = "("; rDel = ")"; }
                else if (env == "bmatrix") { lDel = "["; rDel = "]"; }
                else if (env == "Bmatrix") { lDel = "{"; rDel = "}"; }
                else if (env == "vmatrix") { lDel = "|"; rDel = "|"; }
                else if (env == "Vmatrix") { lDel = QString::fromUtf8("‖"); rDel = QString::fromUtf8("‖"); }
                else if (env == "cases") { lDel = "{"; rDel = "."; }

                if (!lDel.isEmpty() || !rDel.isEmpty()) {
                    auto d = std::make_shared<MathNode>();
                    d->kind = MathNode::Kind::Delimited;
                    d->leftDelim = lDel;
                    d->rightDelim = rDel;
                    d->base = mat;
                    return d;
                }
                return mat;
            }

            // Text / styling wrappers
            if (cmd == "text" || cmd == "textrm" || cmd == "mathrm" || cmd == "operatorname" || cmd == "mbox") {
                const QString raw = readRawGroup();
                return makeTextNode(raw, false, false);
            }
            if (cmd == "mathbf" || cmd == "boldsymbol" || cmd == "bm" || cmd == "textbf") {
                const QString raw = readRawGroup();
                if (raw.contains('\\')) {
                    LatexParser p(raw);
                    auto sub = p.parseAll();
                    sub->bold = true;
                    return sub;
                }
                return makeTextNode(raw, false, true);
            }
            if (cmd == "mathbb") {
                return makeTextNode(mapBlackboardBold(readRawGroup()), false, true);
            }
            if (cmd == "mathcal" || cmd == "mathscr") {
                return makeTextNode(readRawGroup(), true, true);
            }
            if (cmd == "color" || cmd == "textcolor") {
                readRawGroup(); // consume color name
                if (cmd == "textcolor") return parseGroupOrAtom();
                return makeSpaceNode(0.0);
            }

            // Explicit spacing commands
            if (cmd == ",") return makeSpaceNode(0.18);
            if (cmd == ":" || cmd == ";") return makeSpaceNode(0.28);
            if (cmd == " ") return makeSpaceNode(0.32);
            if (cmd == "quad") return makeSpaceNode(0.9);
            if (cmd == "qquad") return makeSpaceNode(1.6);
            if (cmd == "!") return makeSpaceNode(-0.12);
            if (cmd == "\\") return makeSpaceNode(0.4);

            // Standard math function names (upright)
            if (isUprightFunction(cmdStd)) {
                auto fn = makeTextNode(cmd, false, false);
                fn->upright = true;
                return fn;
            }

            // Symbol map lookup
            const auto& syms = symbolTable();
            auto it = syms.find(cmdStd);
            if (it != syms.end()) {
                return makeTextNode(it->second, false, false);
            }

            // Fallback: display clean command name upright without raw backslash
            return makeTextNode(cmd, false, false);
        }

        // Numbers (read whole number together, upright)
        if (c.isDigit()) {
            const int start = m_i;
            while (!atEnd() && (m_s[m_i].isDigit() || m_s[m_i] == '.')) ++m_i;
            return makeTextNode(m_s.mid(start, m_i - start), false, false);
        }

        // Single Latin letter variable (italic!)
        if (c.isLetter()) {
            ++m_i;
            return makeTextNode(QString(c), true, false);
        }

        // Operators & punctuation
        ++m_i;
        if (c == '-') return makeTextNode(QString::fromUtf8("−"), false, false);
        return makeTextNode(QString(c), false, false);
    }

    QString m_s;
    int m_i = 0;
};

// =============================================================================
// 3. Measure & Paint Recursive Box Engine
// =============================================================================

void measureNode(const NodePtr& n, qreal ptSize, bool displayMode) {
    if (!n) return;
    n->fontSizePt = ptSize;

    switch (n->kind) {
    case MathNode::Kind::Space:
        n->width = n->spaceEm * ptSize;
        n->ascent = ptSize * 0.6;
        n->descent = ptSize * 0.2;
        break;

    case MathNode::Kind::Text: {
        const QFont f = makeMathFont(ptSize, n->italic, n->bold);
        const QFontMetricsF fm(f);
        qreal extraPad = 0.0;
        if (isSpacedRelationOrOp(n->text)) {
            extraPad = ptSize * 0.36;
        } else if (n->upright) {
            extraPad = ptSize * 0.14;
        } else if (n->text == "," || n->text == ";") {
            extraPad = ptSize * 0.16;
        }
        n->width = fm.horizontalAdvance(n->text) + extraPad;
        if (n->italic && !n->text.isEmpty()) n->width += ptSize * 0.06;
        n->ascent = fm.ascent();
        n->descent = fm.descent();
        break;
    }

    case MathNode::Kind::Row: {
        qreal w = 0.0, asc = ptSize * 0.6, desc = ptSize * 0.2;
        for (const auto& ch : n->children) {
            measureNode(ch, ptSize, displayMode);
            w += ch->width;
            asc = std::max(asc, ch->ascent);
            desc = std::max(desc, ch->descent);
        }
        n->width = w;
        n->ascent = asc;
        n->descent = desc;
        break;
    }

    case MathNode::Kind::Fraction: {
        const qreal subPt = std::max(7.0, ptSize * (displayMode ? 0.86 : 0.78));
        measureNode(n->num, subPt, false);
        measureNode(n->den, subPt, false);
        const qreal nw = n->num ? n->num->width : 6.0;
        const qreal dw = n->den ? n->den->width : 6.0;
        const qreal na = n->num ? (n->num->ascent + n->num->descent) : subPt;
        const qreal da = n->den ? (n->den->ascent + n->den->descent) : subPt;
        const qreal axisY = ptSize * 0.34; // Center of fraction bar above baseline
        const qreal gap = std::max(2.0, ptSize * 0.16);
        n->width = std::max(nw, dw) + ptSize * 0.45;
        n->ascent = axisY + gap + na;
        n->descent = std::max(ptSize * 0.25, da + gap - axisY);
        break;
    }

    case MathNode::Kind::Sqrt: {
        measureNode(n->base, ptSize, displayMode);
        const qreal bw = n->base ? n->base->width : 8.0;
        const qreal ba = n->base ? n->base->ascent : ptSize * 0.8;
        const qreal bd = n->base ? n->base->descent : ptSize * 0.25;
        const qreal radW = std::max(8.0, ptSize * 0.62);
        qreal idxW = 0.0;
        if (n->rootIdx) {
            measureNode(n->rootIdx, std::max(6.0, ptSize * 0.60), false);
            idxW = std::max(0.0, n->rootIdx->width - radW * 0.35);
        }
        n->width = idxW + radW + bw + ptSize * 0.22;
        n->ascent = ba + std::max(3.0, ptSize * 0.24);
        n->descent = bd + 1.0;
        break;
    }

    case MathNode::Kind::Scripts: {
        measureNode(n->base, ptSize, displayMode);
        const qreal subPt = std::max(6.5, ptSize * 0.68);
        if (n->sub) measureNode(n->sub, subPt, false);
        if (n->sup) measureNode(n->sup, subPt, false);

        const qreal bw = n->base ? n->base->width : 0.0;
        const qreal ba = n->base ? n->base->ascent : ptSize * 0.7;
        const qreal bd = n->base ? n->base->descent : ptSize * 0.2;
        const qreal subW = n->sub ? n->sub->width : 0.0;
        const qreal supW = n->sup ? n->sup->width : 0.0;

        n->width = bw + std::max(subW, supW) + ptSize * 0.06;
        n->ascent = ba;
        n->descent = bd;
        if (n->sup) {
            const qreal supShift = std::max(ba * 0.48, ptSize * 0.42);
            n->ascent = std::max(n->ascent, supShift + n->sup->ascent);
        }
        if (n->sub) {
            const qreal subShift = std::max(bd + ptSize * 0.22, ptSize * 0.32);
            n->descent = std::max(n->descent, subShift + n->sub->descent);
        }
        break;
    }

    case MathNode::Kind::BigOp: {
        const qreal opPt = n->upright ? ptSize : (ptSize * (displayMode ? 1.55 : 1.25));
        const QFont f = makeMathFont(opPt, false, false);
        const QFontMetricsF fm(f);
        const qreal opW = fm.horizontalAdvance(n->text) + ptSize * 0.16;
        const qreal opAsc = fm.ascent();
        const qreal opDesc = fm.descent();

        const qreal limPt = std::max(6.5, ptSize * 0.65);
        if (n->sub) measureNode(n->sub, limPt, false);
        if (n->sup) measureNode(n->sup, limPt, false);

        if (n->stackLimits && (displayMode || n->upright)) {
            const qreal subW = n->sub ? n->sub->width : 0.0;
            const qreal supW = n->sup ? n->sup->width : 0.0;
            n->width = std::max({opW, subW, supW}) + ptSize * 0.22;
            n->ascent = opAsc + (n->sup ? (n->sup->ascent + n->sup->descent + 2.0) : 0.0);
            n->descent = opDesc + (n->sub ? (n->sub->ascent + n->sub->descent + 2.0) : 0.0);
        } else {
            const qreal subW = n->sub ? n->sub->width : 0.0;
            const qreal supW = n->sup ? n->sup->width : 0.0;
            n->width = opW + std::max(subW, supW) + ptSize * 0.14;
            n->ascent = opAsc + (n->sup ? n->sup->ascent * 0.55 : 0.0);
            n->descent = opDesc + (n->sub ? n->sub->descent * 0.65 + ptSize * 0.15 : 0.0);
        }
        break;
    }

    case MathNode::Kind::Accent: {
        measureNode(n->base, ptSize, displayMode);
        n->width = (n->base ? n->base->width : ptSize * 0.6) + 1.0;
        n->ascent = (n->base ? n->base->ascent : ptSize * 0.7) + std::max(4.0, ptSize * 0.34);
        n->descent = n->base ? n->base->descent : ptSize * 0.2;
        break;
    }

    case MathNode::Kind::Delimited: {
        measureNode(n->base, ptSize, displayMode);
        const qreal ba = n->base ? n->base->ascent : ptSize * 0.7;
        const qreal bd = n->base ? n->base->descent : ptSize * 0.25;
        const qreal delimW = std::max(5.5, ptSize * 0.42);
        const qreal lw = (!n->leftDelim.isEmpty() && n->leftDelim != ".") ? delimW : 0.0;
        const qreal rw = (!n->rightDelim.isEmpty() && n->rightDelim != ".") ? delimW : 0.0;
        n->width = lw + (n->base ? n->base->width : 0.0) + rw + ptSize * 0.12;
        n->ascent = ba + 1.5;
        n->descent = bd + 1.5;
        break;
    }

    case MathNode::Kind::Matrix: {
        size_t maxCols = 0;
        for (const auto& r : n->rows) maxCols = std::max(maxCols, r.size());
        n->colWidths.assign(maxCols, 0.0);
        n->rowAscents.assign(n->rows.size(), ptSize * 0.65);
        n->rowDescents.assign(n->rows.size(), ptSize * 0.25);

        for (size_t r = 0; r < n->rows.size(); ++r) {
            for (size_t c = 0; c < n->rows[r].size(); ++c) {
                measureNode(n->rows[r][c], ptSize * 0.92, false);
                n->colWidths[c] = std::max(n->colWidths[c], n->rows[r][c]->width);
                n->rowAscents[r] = std::max(n->rowAscents[r], n->rows[r][c]->ascent);
                n->rowDescents[r] = std::max(n->rowDescents[r], n->rows[r][c]->descent);
            }
        }
        const qreal colGap = ptSize * 0.75;
        const qreal rowGap = ptSize * 0.35;
        qreal totalW = 0.0;
        for (size_t c = 0; c < maxCols; ++c) {
            totalW += n->colWidths[c] + (c + 1 < maxCols ? colGap : 0.0);
        }
        qreal totalH = 0.0;
        for (size_t r = 0; r < n->rows.size(); ++r) {
            totalH += n->rowAscents[r] + n->rowDescents[r] + (r + 1 < n->rows.size() ? rowGap : 0.0);
        }
        const qreal axisY = ptSize * 0.34;
        n->width = totalW + ptSize * 0.3;
        n->ascent = totalH * 0.5 + axisY;
        n->descent = std::max(ptSize * 0.25, totalH * 0.5 - axisY);
        break;
    }
    }
}

void drawScaledDelimiter(QPainter& p, const QString& delim, qreal x, qreal topY,
                         qreal botY, qreal w, const QColor& col) {
    if (delim.isEmpty() || delim == ".") return;
    const qreal h = std::max(8.0, botY - topY);
    const qreal midY = 0.5 * (topY + botY);
    const qreal strokeW = std::clamp(h * 0.045, 1.05, 1.85);
    p.save();
    p.setPen(QPen(col, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);

    if (delim == "(") {
        QPainterPath path;
        path.moveTo(x + w * 0.82, topY + 1.0);
        path.quadTo(x + w * 0.12, midY, x + w * 0.82, botY - 1.0);
        p.drawPath(path);
    } else if (delim == ")") {
        QPainterPath path;
        path.moveTo(x + w * 0.18, topY + 1.0);
        path.quadTo(x + w * 0.88, midY, x + w * 0.18, botY - 1.0);
        p.drawPath(path);
    } else if (delim == "[") {
        QPainterPath path;
        path.moveTo(x + w * 0.82, topY + 1.0);
        path.lineTo(x + w * 0.28, topY + 1.0);
        path.lineTo(x + w * 0.28, botY - 1.0);
        path.lineTo(x + w * 0.82, botY - 1.0);
        p.drawPath(path);
    } else if (delim == "]") {
        QPainterPath path;
        path.moveTo(x + w * 0.18, topY + 1.0);
        path.lineTo(x + w * 0.72, topY + 1.0);
        path.lineTo(x + w * 0.72, botY - 1.0);
        path.lineTo(x + w * 0.18, botY - 1.0);
        p.drawPath(path);
    } else if (delim == "|") {
        p.drawLine(QPointF(x + w * 0.5, topY + 1.0), QPointF(x + w * 0.5, botY - 1.0));
    } else if (delim == QString::fromUtf8("‖")) {
        p.drawLine(QPointF(x + w * 0.34, topY + 1.0), QPointF(x + w * 0.34, botY - 1.0));
        p.drawLine(QPointF(x + w * 0.68, topY + 1.0), QPointF(x + w * 0.68, botY - 1.0));
    } else if (delim == QString::fromUtf8("⟨")) {
        QPainterPath path;
        path.moveTo(x + w * 0.82, topY + 1.0);
        path.lineTo(x + w * 0.22, midY);
        path.lineTo(x + w * 0.82, botY - 1.0);
        p.drawPath(path);
    } else if (delim == QString::fromUtf8("⟩")) {
        QPainterPath path;
        path.moveTo(x + w * 0.18, topY + 1.0);
        path.lineTo(x + w * 0.78, midY);
        path.lineTo(x + w * 0.18, botY - 1.0);
        p.drawPath(path);
    } else if (delim == "{") {
        QPainterPath path;
        path.moveTo(x + w * 0.84, topY + 1.0);
        path.cubicTo(x + w * 0.36, topY + 1.0, x + w * 0.58, midY - 2.0, x + w * 0.18, midY);
        path.cubicTo(x + w * 0.58, midY + 2.0, x + w * 0.36, botY - 1.0, x + w * 0.84, botY - 1.0);
        p.drawPath(path);
    } else if (delim == "}") {
        QPainterPath path;
        path.moveTo(x + w * 0.16, topY + 1.0);
        path.cubicTo(x + w * 0.64, topY + 1.0, x + w * 0.42, midY - 2.0, x + w * 0.82, midY);
        path.cubicTo(x + w * 0.42, midY + 2.0, x + w * 0.64, botY - 1.0, x + w * 0.16, botY - 1.0);
        p.drawPath(path);
    } else {
        QFont f = makeMathFont(h * 0.62, false, false);
        p.setFont(f);
        p.setPen(col);
        p.drawText(QRectF(x, topY, w, h), Qt::AlignCenter, delim);
    }
    p.restore();
}

void paintNode(QPainter& p, const NodePtr& n, qreal x, qreal baselineY,
               bool displayMode, const QColor& col) {
    if (!n) return;
    const qreal ptSize = n->fontSizePt;

    switch (n->kind) {
    case MathNode::Kind::Space:
        break;

    case MathNode::Kind::Text: {
        const QFont f = makeMathFont(ptSize, n->italic, n->bold);
        p.setFont(f);
        p.setPen(col);
        qreal leftPad = 0.0;
        if (isSpacedRelationOrOp(n->text)) leftPad = ptSize * 0.18;
        else if (n->upright) leftPad = ptSize * 0.05;
        p.drawText(QPointF(x + leftPad, baselineY), n->text);
        break;
    }

    case MathNode::Kind::Row: {
        qreal cx = x;
        for (const auto& ch : n->children) {
            paintNode(p, ch, cx, baselineY, displayMode, col);
            cx += ch->width;
        }
        break;
    }

    case MathNode::Kind::Fraction: {
        const qreal axisY = baselineY - ptSize * 0.34;
        const qreal gap = std::max(2.0, ptSize * 0.16);
        const qreal barPad = ptSize * 0.14;

        // Crisp horizontal vinculum bar
        p.setPen(QPen(col, std::max(1.0, ptSize * 0.075), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x + barPad, axisY), QPointF(x + n->width - barPad, axisY));

        if (n->num) {
            const qreal nx = x + (n->width - n->num->width) * 0.5;
            const qreal ny = axisY - gap - n->num->descent;
            paintNode(p, n->num, nx, ny, false, col);
        }
        if (n->den) {
            const qreal dx = x + (n->width - n->den->width) * 0.5;
            const qreal dy = axisY + gap + n->den->ascent;
            paintNode(p, n->den, dx, dy, false, col);
        }
        break;
    }

    case MathNode::Kind::Sqrt: {
        const qreal radW = std::max(8.0, ptSize * 0.62);
        const qreal idxW = n->rootIdx ? std::max(0.0, n->rootIdx->width - radW * 0.35) : 0.0;
        const qreal rx = x + idxW;
        const qreal topBarY = baselineY - n->ascent + 1.5;
        const qreal botY = baselineY + n->descent - 1.0;
        const qreal midY = baselineY - ptSize * 0.25;

        if (n->rootIdx) {
            paintNode(p, n->rootIdx, x, midY - 2.0, false, col);
        }

        // Crisp radical check + overbar spanning exact radicand width
        QPainterPath rad;
        rad.moveTo(rx + 1.0, midY);
        rad.lineTo(rx + radW * 0.28, midY - 1.0);
        rad.lineTo(rx + radW * 0.55, botY);
        rad.lineTo(rx + radW * 0.94, topBarY);
        rad.lineTo(x + n->width - 1.5, topBarY);
        p.setPen(QPen(col, std::max(1.05, ptSize * 0.075), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(rad);

        if (n->base) {
            paintNode(p, n->base, rx + radW + 1.0, baselineY, displayMode, col);
        }
        break;
    }

    case MathNode::Kind::Scripts: {
        const qreal bw = n->base ? n->base->width : 0.0;
        const qreal ba = n->base ? n->base->ascent : ptSize * 0.7;
        const qreal bd = n->base ? n->base->descent : ptSize * 0.2;
        if (n->base) {
            paintNode(p, n->base, x, baselineY, displayMode, col);
        }
        const qreal sx = x + bw + 0.5;
        if (n->sup) {
            const qreal supShift = std::max(ba * 0.48, ptSize * 0.42);
            paintNode(p, n->sup, sx, baselineY - supShift, false, col);
        }
        if (n->sub) {
            const qreal subShift = std::max(bd + ptSize * 0.22, ptSize * 0.32);
            paintNode(p, n->sub, sx, baselineY + subShift, false, col);
        }
        break;
    }

    case MathNode::Kind::BigOp: {
        const qreal opPt = n->upright ? ptSize : (ptSize * (displayMode ? 1.55 : 1.25));
        const QFont f = makeMathFont(opPt, false, false);
        const QFontMetricsF fm(f);
        const qreal opW = fm.horizontalAdvance(n->text);

        if (n->stackLimits && (displayMode || n->upright)) {
            const qreal opX = x + (n->width - opW) * 0.5;
            p.setFont(f);
            p.setPen(col);
            p.drawText(QPointF(opX, baselineY), n->text);

            if (n->sup) {
                const qreal sx = x + (n->width - n->sup->width) * 0.5;
                const qreal sy = baselineY - fm.ascent() - 2.0 - n->sup->descent;
                paintNode(p, n->sup, sx, sy, false, col);
            }
            if (n->sub) {
                const qreal sx = x + (n->width - n->sub->width) * 0.5;
                const qreal sy = baselineY + fm.descent() + 2.0 + n->sub->ascent;
                paintNode(p, n->sub, sx, sy, false, col);
            }
        } else {
            p.setFont(f);
            p.setPen(col);
            p.drawText(QPointF(x + ptSize * 0.06, baselineY), n->text);
            const qreal sx = x + opW + ptSize * 0.14;
            if (n->sup) {
                paintNode(p, n->sup, sx, baselineY - fm.ascent() * 0.52, false, col);
            }
            if (n->sub) {
                paintNode(p, n->sub, sx, baselineY + fm.descent() + ptSize * 0.18, false, col);
            }
        }
        break;
    }

    case MathNode::Kind::Accent: {
        if (n->base) {
            paintNode(p, n->base, x + 0.5, baselineY, displayMode, col);
        }
        const qreal bw = n->base ? n->base->width : ptSize * 0.6;
        const qreal topY = baselineY - (n->base ? n->base->ascent : ptSize * 0.7) - 1.5;
        const qreal cx = x + 0.5 + bw * 0.5;
        p.setPen(QPen(col, std::max(1.0, ptSize * 0.075), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);

        if (n->accentKind == "hat") {
            const qreal hw = std::min(bw * 0.48, ptSize * 0.34);
            QPainterPath hat;
            hat.moveTo(cx - hw, topY);
            hat.lineTo(cx, topY - std::max(2.6, ptSize * 0.22));
            hat.lineTo(cx + hw, topY);
            p.drawPath(hat);
        } else if (n->accentKind == "vec") {
            const qreal hw = std::max(bw * 0.45, ptSize * 0.3);
            const qreal y = topY - std::max(1.8, ptSize * 0.14);
            p.drawLine(QPointF(cx - hw, y), QPointF(cx + hw, y));
            p.drawLine(QPointF(cx + hw - 2.6, y - 1.8), QPointF(cx + hw, y));
            p.drawLine(QPointF(cx + hw - 2.6, y + 1.8), QPointF(cx + hw, y));
        } else if (n->accentKind == "bar") {
            const qreal y = topY - 1.2;
            p.drawLine(QPointF(x + 1.0, y), QPointF(x + bw, y));
        } else if (n->accentKind == "tilde") {
            const qreal hw = std::min(bw * 0.46, ptSize * 0.34);
            const qreal y = topY - 1.5;
            QPainterPath tilde;
            tilde.moveTo(cx - hw, y + 0.8);
            tilde.cubicTo(cx - hw * 0.3, y - 2.2, cx + hw * 0.3, y + 2.2, cx + hw, y - 0.8);
            p.drawPath(tilde);
        } else if (n->accentKind == "dot") {
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawEllipse(QPointF(cx, topY - 1.5), 1.35, 1.35);
        } else if (n->accentKind == "ddot") {
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawEllipse(QPointF(cx - 2.4, topY - 1.5), 1.25, 1.25);
            p.drawEllipse(QPointF(cx + 2.4, topY - 1.5), 1.25, 1.25);
        }
        break;
    }

    case MathNode::Kind::Delimited: {
        const qreal delimW = std::max(5.5, ptSize * 0.42);
        const qreal lw = (!n->leftDelim.isEmpty() && n->leftDelim != ".") ? delimW : 0.0;
        const qreal rw = (!n->rightDelim.isEmpty() && n->rightDelim != ".") ? delimW : 0.0;
        const qreal topY = baselineY - n->ascent;
        const qreal botY = baselineY + n->descent;

        if (lw > 0.0) drawScaledDelimiter(p, n->leftDelim, x, topY, botY, lw, col);
        if (n->base) paintNode(p, n->base, x + lw + ptSize * 0.06, baselineY, displayMode, col);
        if (rw > 0.0) drawScaledDelimiter(p, n->rightDelim, x + n->width - rw, topY, botY, rw, col);
        break;
    }

    case MathNode::Kind::Matrix: {
        const qreal colGap = ptSize * 0.75;
        const qreal rowGap = ptSize * 0.35;
        qreal curY = baselineY - n->ascent;
        for (size_t r = 0; r < n->rows.size(); ++r) {
            const qreal rBase = curY + n->rowAscents[r];
            qreal curX = x + ptSize * 0.15;
            for (size_t c = 0; c < n->rows[r].size(); ++c) {
                const qreal cellW = n->rows[r][c]->width;
                const qreal offsetX = (n->colWidths[c] - cellW) * 0.5;
                paintNode(p, n->rows[r][c], curX + offsetX, rBase, false, col);
                curX += n->colWidths[c] + colGap;
            }
            curY += n->rowAscents[r] + n->rowDescents[r] + rowGap;
        }
        break;
    }
    }
}

QString encodeImageTag(const QImage& img, int logicalW, int logicalH, bool blockCentered) {
    if (img.isNull()) return {};
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    const QString b64 = QString::fromLatin1(png.toBase64());
    if (blockCentered) {
        return QString("<div style='text-align:center; margin:7px 0px;'>"
                       "<img src='data:image/png;base64,%1' width='%2' height='%3'/></div>")
            .arg(b64).arg(logicalW).arg(logicalH);
    }
    return QString("<img src='data:image/png;base64,%1' width='%2' height='%3' "
                   "style='vertical-align:middle;'/>")
        .arg(b64).arg(logicalW).arg(logicalH);
}

// Inline Markdown formatter (bold, italic, inline code, AND inline LaTeX $...$ / \(...\))
QString formatInlineMarkdownAndMath(const QString& text, qreal baseFontPt,
                                    int maxMathWidthPx, const QColor& inkColor) {
    QString out;
    const int n = text.size();
    int i = 0;

    while (i < n) {
        // Escaped dollar \$ -> literal $
        if (text[i] == '\\' && i + 1 < n && text[i + 1] == '$') {
            out += '$';
            i += 2;
            continue;
        }

        // Inline LaTeX \( ... \)
        if (text[i] == '\\' && i + 1 < n && text[i + 1] == '(') {
            const int end = text.indexOf("\\)", i + 2);
            if (end > i + 2) {
                const QString latex = text.mid(i + 2, end - (i + 2)).trimmed();
                int lw = 0, lh = 0;
                const QImage img = LatexMathRenderer::renderMathFormula(
                    latex, baseFontPt * 1.08, inkColor, maxMathWidthPx, &lw, &lh);
                out += encodeImageTag(img, lw, lh, false);
                i = end + 2;
                continue;
            }
        }

        // Inline LaTeX $ ... $ (non-empty, not $$)
        if (text[i] == '$' && !(i + 1 < n && text[i + 1] == '$')) {
            int end = i + 1;
            bool found = false;
            while (end < n) {
                if (text[end] == '\\' && end + 1 < n) {
                    end += 2;
                    continue;
                }
                if (text[end] == '$') {
                    found = true;
                    break;
                }
                ++end;
            }
            if (found && end > i + 1) {
                const QString latex = text.mid(i + 1, end - (i + 1)).trimmed();
                // Skip obvious currency amounts like "$10" if next char was space/digit only without math chars
                const bool looksLikeCurrency = QRegularExpression(R"(^\d+([.,]\d+)?$)").match(latex).hasMatch() &&
                                               (i + 1 < end) && text[i + 1].isDigit();
                if (!latex.isEmpty() && !looksLikeCurrency) {
                    int lw = 0, lh = 0;
                    const QImage img = LatexMathRenderer::renderMathFormula(
                        latex, baseFontPt * 1.08, inkColor, maxMathWidthPx, &lw, &lh);
                    out += encodeImageTag(img, lw, lh, false);
                    i = end + 1;
                    continue;
                }
            }
        }

        // Inline code `...`
        if (text[i] == '`') {
            const int end = text.indexOf('`', i + 1);
            if (end > i + 1) {
                const QString code = text.mid(i + 1, end - (i + 1)).toHtmlEscaped();
                out += QString("<code style='background:#E2E8F0; color:#0F172A; "
                               "padding:1px 4px; border-radius:4px; font-family:Consolas,monospace; font-size:90%%;'>%1</code>")
                           .arg(code);
                i = end + 1;
                continue;
            }
        }

        // Bold **...**
        if (i + 1 < n && text[i] == '*' && text[i + 1] == '*') {
            const int end = text.indexOf("**", i + 2);
            if (end > i + 2) {
                const QString inner = text.mid(i + 2, end - (i + 2));
                out += "<b>" + formatInlineMarkdownAndMath(inner, baseFontPt, maxMathWidthPx, inkColor) + "</b>";
                i = end + 2;
                continue;
            }
        }

        // Italic *...* (single asterisk not followed by space)
        if (text[i] == '*' && i + 1 < n && !text[i + 1].isSpace()) {
            const int end = text.indexOf('*', i + 1);
            if (end > i + 1 && !text[end - 1].isSpace()) {
                const QString inner = text.mid(i + 1, end - (i + 1));
                out += "<i>" + formatInlineMarkdownAndMath(inner, baseFontPt, maxMathWidthPx, inkColor) + "</i>";
                i = end + 1;
                continue;
            }
        }

        // Normal HTML-escaped character
        const QChar ch = text[i++];
        if (ch == '&') out += "&amp;";
        else if (ch == '<') out += "&lt;";
        else if (ch == '>') out += "&gt;";
        else out += ch;
    }
    return out;
}

} // namespace

namespace LatexMathRenderer {

QImage renderMathFormula(const QString& latex, qreal baseFontPt,
                         const QColor& inkColor, int maxLogicalWidthPx,
                         int* outLogicalW, int* outLogicalH) {
    LatexParser parser(latex.trimmed());
    NodePtr root = parser.parseAll();
    if (!root) {
        if (outLogicalW) *outLogicalW = 1;
        if (outLogicalH) *outLogicalH = 1;
        return {};
    }

    const bool displayMode = (baseFontPt >= 12.2);
    qreal pt = baseFontPt;
    measureNode(root, pt, displayMode);

    // Gracefully shrink very wide equations so they fit cleanly inside the sidebar without clipping!
    constexpr qreal padX = 4.0;
    constexpr qreal padY = 3.0;
    if (maxLogicalWidthPx > 40 && root->width + 2.0 * padX > maxLogicalWidthPx) {
        const qreal scale = std::clamp((maxLogicalWidthPx - 2.0 * padX) / std::max(1.0, root->width), 0.52, 1.0);
        pt = std::max(6.8, baseFontPt * scale);
        measureNode(root, pt, displayMode);
    }

    const int logicalW = std::max(4, static_cast<int>(std::ceil(root->width + 2.0 * padX)));
    const int logicalH = std::max(8, static_cast<int>(std::ceil(root->ascent + root->descent + 2.0 * padY)));

    constexpr qreal dpr = 2.0;
    QImage img(qRound(logicalW * dpr), qRound(logicalH * dpr), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::transparent);

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    paintNode(painter, root, padX, padY + root->ascent, displayMode, inkColor);
    painter.end();

    if (outLogicalW) *outLogicalW = logicalW;
    if (outLogicalH) *outLogicalH = logicalH;
    return img;
}

QString markdownToRichHtml(const QString& markdown, qreal baseFontPt,
                           int maxMathWidthPx, const QColor& inkColor) {
    // Step 1: Extract multi-line display math blocks ($$...$$ and \[...\]) into placeholders
    // so they are never broken up by line-by-line Markdown parsing!
    QString work = markdown;
    work.replace("\r\n", "\n");

    struct BlockMath { QString latex; };
    std::vector<BlockMath> blocks;

    auto extractBlock = [&](const QRegularExpression& rx) {
        QString rebuilt;
        int lastPos = 0;
        auto it = rx.globalMatch(work);
        while (it.hasNext()) {
            const auto m = it.next();
            rebuilt += work.mid(lastPos, m.capturedStart() - lastPos);
            const int idx = static_cast<int>(blocks.size());
            blocks.push_back(BlockMath{m.captured(1).trimmed()});
            rebuilt += QString("\n@@MATHBLOCK_%1@@\n").arg(idx);
            lastPos = m.capturedEnd();
        }
        rebuilt += work.mid(lastPos);
        work = std::move(rebuilt);
    };

    extractBlock(QRegularExpression(R"(\$\$([\s\S]+?)\$\$)"));
    extractBlock(QRegularExpression(R"(\\\[([\s\S]+?)\\\])"));

    // Step 2: Process line-by-line Markdown structure (headings, lists, code fences, paragraphs)
    const QStringList lines = work.split('\n');
    QString html;
    bool inUl = false;
    bool inOl = false;
    bool inCode = false;
    QString codeBuf;

    auto closeLists = [&]() {
        if (inUl) { html += "</ul>"; inUl = false; }
        if (inOl) { html += "</ol>"; inOl = false; }
    };

    const QRegularExpression blockTagRx(R"(^@@MATHBLOCK_(\d+)@@$)");
    const QRegularExpression ulRx(R"(^\s*[-*•]\s+(.*)$)");
    const QRegularExpression olRx(R"(^\s*\d+[.)]\s+(.*)$)");
    const QRegularExpression hdrRx(R"(^\s*(#{1,4})\s+(.*)$)");

    for (const QString& rawLine : lines) {
        const QString trimmed = rawLine.trimmed();

        if (trimmed.startsWith("```")) {
            closeLists();
            if (!inCode) {
                inCode = true;
                codeBuf.clear();
            } else {
                inCode = false;
                html += QString("<pre style='background:#0F172A; color:#E2E8F0; padding:7px 9px; "
                                "border-radius:7px; font-family:Consolas,monospace; font-size:10.5px; "
                                "white-space:pre-wrap; margin:5px 0px;'>%1</pre>")
                            .arg(codeBuf.toHtmlEscaped());
            }
            continue;
        }
        if (inCode) {
            if (!codeBuf.isEmpty()) codeBuf += '\n';
            codeBuf += rawLine;
            continue;
        }

        if (trimmed.isEmpty()) {
            closeLists();
            continue;
        }

        const auto bm = blockTagRx.match(trimmed);
        if (bm.hasMatch()) {
            closeLists();
            const int idx = bm.captured(1).toInt();
            if (idx >= 0 && idx < static_cast<int>(blocks.size())) {
                int lw = 0, lh = 0;
                const QImage img = renderMathFormula(
                    blocks[static_cast<size_t>(idx)].latex,
                    baseFontPt * 1.24, inkColor, maxMathWidthPx, &lw, &lh);
                html += encodeImageTag(img, lw, lh, true);
            }
            continue;
        }

        const auto hm = hdrRx.match(rawLine);
        if (hm.hasMatch()) {
            closeLists();
            const int level = hm.captured(1).size();
            const qreal sz = (level == 1) ? (baseFontPt * 1.22) : ((level == 2) ? (baseFontPt * 1.12) : (baseFontPt * 1.04));
            html += QString("<div style='font-size:%1pt; font-weight:700; color:#0F172A; margin:7px 0px 3px 0px;'>%2</div>")
                        .arg(sz, 0, 'f', 1)
                        .arg(formatInlineMarkdownAndMath(hm.captured(2), baseFontPt, maxMathWidthPx, inkColor));
            continue;
        }

        const auto um = ulRx.match(rawLine);
        if (um.hasMatch()) {
            if (inOl) { html += "</ol>"; inOl = false; }
            if (!inUl) { html += "<ul style='margin:3px 0px 5px 0px; padding-left:16px;'>"; inUl = true; }
            html += QString("<li style='margin:2px 0px;'>%1</li>")
                        .arg(formatInlineMarkdownAndMath(um.captured(1), baseFontPt, maxMathWidthPx - 18, inkColor));
            continue;
        }

        const auto om = olRx.match(rawLine);
        if (om.hasMatch()) {
            if (inUl) { html += "</ul>"; inUl = false; }
            if (!inOl) { html += "<ol style='margin:3px 0px 5px 0px; padding-left:18px;'>"; inOl = true; }
            html += QString("<li style='margin:2px 0px;'>%1</li>")
                        .arg(formatInlineMarkdownAndMath(om.captured(1), baseFontPt, maxMathWidthPx - 20, inkColor));
            continue;
        }

        closeLists();
        html += QString("<p style='margin:3px 0px 5px 0px; line-height:135%%;'>%1</p>")
                    .arg(formatInlineMarkdownAndMath(trimmed, baseFontPt, maxMathWidthPx, inkColor));
    }

    closeLists();
    return html;
}

QImage renderRichNoteCard(const QString& title, const QString& markdown,
                          const QColor& accent, int cardWidthPx) {
    constexpr int padX = 28;
    constexpr int padY = 22;
    const int contentW = std::max(240, cardWidthPx - 2 * padX - 10);

    QTextDocument doc;
    doc.setDefaultFont(QFont("Segoe UI", 12));
    doc.setTextWidth(contentW);
    const QString richBody = markdownToRichHtml(markdown, 12.0, contentW - 8, QColor("#0F172A"));
    doc.setHtml(QString("<div style='color:#0F172A;'>%1</div>").arg(richBody));

    QFont titleFont("Segoe UI", 13, QFont::Bold);
    const QFontMetrics titleFm(titleFont);
    const int headerH = title.isEmpty() ? 0 : (titleFm.height() + 10);
    const int docH = static_cast<int>(std::ceil(doc.size().height()));
    const int cardH = std::clamp(padY * 2 + headerH + docH + 12, 110, 2200);

    constexpr qreal dpr = 2.0;
    QImage img(qRound(cardWidthPx * dpr), qRound(cardH * dpr), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRectF r(4, 4, cardWidthPx - 8, cardH - 8);
    p.setPen(QPen(QColor("#CBD5E1"), 1.8));
    p.setBrush(QColor("#FFFFFF"));
    p.drawRoundedRect(r, 16.0, 16.0);

    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawRoundedRect(QRectF(14, 16, 5.5, cardH - 32), 2.75, 2.75);

    int y = padY;
    if (!title.isEmpty()) {
        p.setFont(titleFont);
        p.setPen(accent);
        p.drawText(QRect(padX + 8, y, contentW, titleFm.height() + 4),
                   Qt::AlignLeft | Qt::AlignVCenter, title);
        y += headerH;
    }

    p.save();
    p.translate(padX + 8, y);
    doc.drawContents(&p, QRectF(0, 0, contentW, cardH - y - padY));
    p.restore();
    return img;
}

} // namespace LatexMathRenderer
