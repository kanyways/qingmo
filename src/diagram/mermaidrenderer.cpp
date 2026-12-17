#include "mermaidrenderer.h"

#include <QBrush>
#include <QDate>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
#include <QQueue>
#include <QRegularExpression>
#include <QVector>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace qingmo {
namespace {

const qreal kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// 基础工具
// ---------------------------------------------------------------------------

qreal clamp01(qreal v)
{
    return qBound<qreal>(0.0, v, 1.0);
}

QColor mixColor(const QColor& a, const QColor& b, qreal t)
{
    t = clamp01(t);
    const qreal inv = 1.0 - t;
    return QColor::fromRgbF(a.redF() * inv + b.redF() * t,
                            a.greenF() * inv + b.greenF() * t,
                            a.blueF() * inv + b.blueF() * t,
                            a.alphaF() * inv + b.alphaF() * t);
}

QColor withAlpha(QColor c, int alpha)
{
    c.setAlpha(qBound(0, alpha, 255));
    return c;
}

// 柔和投影：用低透明度偏移填充与逐级外扩描边近似模糊，保持纯 QtGui 实现。
// 阴影仅落在节点四周，不改变画布四角纯色（paintCanvas 留白 28px 足够容纳）。
void drawSoftShadow(QPainter& p, const QPainterPath& path, bool dark)
{
    if (path.isEmpty())
        return;
    p.save();
    const QColor shadowColor = dark ? QColor(0, 0, 0) : QColor(15, 23, 42);
    const QPointF offset(0.0, 2.0);
    const QPainterPath shifted = path.translated(offset);
    p.setPen(Qt::NoPen);
    p.setBrush(withAlpha(shadowColor, dark ? 64 : 20));
    p.drawPath(shifted);
    p.setBrush(Qt::NoBrush);
    const qreal widths[3] = {3.0, 6.0, 10.0};
    const int alphas[3] = {dark ? 26 : 10, dark ? 14 : 6, dark ? 8 : 3};
    for (int i = 0; i < 3; ++i) {
        p.setPen(QPen(withAlpha(shadowColor, alphas[i]), widths[i], Qt::SolidLine,
                      Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(shifted);
    }
    p.restore();
}

MermaidStyle normalizeStyle(const MermaidStyle& in)
{
    MermaidStyle s = in;
    if (!s.background.isValid())
        s.background = QColor(QStringLiteral("#F9FAFC"));
    if (!s.text.isValid())
        s.text = QColor(QStringLiteral("#1F2328"));
    if (!s.muted.isValid())
        s.muted = QColor(QStringLiteral("#6E7781"));
    if (!s.accent.isValid())
        s.accent = QColor(QStringLiteral("#0969DA"));
    if (!s.border.isValid())
        s.border = QColor(QStringLiteral("#D0D7DE"));
    if (s.fontSizePx <= 0)
        s.fontSizePx = 16;
    s.fontSizePx = qBound(8, s.fontSizePx, 96);
    if (std::isnan(s.maxWidth))
        s.maxWidth = 760.0;
    if (!std::isfinite(s.scale) || s.scale <= 0.0)
        s.scale = 1.0;
    s.scale = qBound<qreal>(0.1, s.scale, 8.0);
    return s;
}

QFont makeFont(const MermaidStyle& st, bool bold = false, bool italic = false, int sizeDelta = 0)
{
    QFont f;
    if (!st.fontFamily.trimmed().isEmpty())
        f.setFamily(st.fontFamily.trimmed());
    f.setPixelSize(qMax(6, st.fontSizePx + sizeDelta));
    f.setBold(bold);
    f.setItalic(italic);
    return f;
}

// Mermaid 默认主题色板：方案 1「现代极简靛蓝」（冷中性底 + 靛蓝强调）。
// 画布底色保留 style.background，明暗由背景亮度自动判定；其余元素不读取应用 accent。
constexpr qreal kNodeBorderWidth = 1.2;
constexpr qreal kRectRadius = 8.0;
constexpr qreal kDiamondCorner = 3.0;
constexpr qreal kEdgeLabelRadius = 4.0;
constexpr qreal kSubgraphRadius = 8.0;
constexpr qreal kActorRadius = 3.0;
constexpr qreal kActorHeight = 65.0;
constexpr qreal kArrowSize = 12.0;
constexpr qreal kEdgeWidth = 2.0;
constexpr qreal kThickEdgeWidth = 3.5;
constexpr qreal kMsgWidth = 1.5;

MermaidPalette makeMermaidPalette(const MermaidStyle& st)
{
    MermaidPalette p;
    p.background = st.background;
    p.dark = st.background.lightnessF() < 0.48;
    if (!p.dark) {
        p.text = QColor(QStringLiteral("#1E1E2E"));
        p.mutedText = QColor(QStringLiteral("#5B6472"));
        p.nodeFill = QColor(QStringLiteral("#EEF2FF"));
        p.nodeBorder = QColor(QStringLiteral("#4F46E5"));
        p.diamondFill = QColor(QStringLiteral("#E0E7FF"));
        p.diamondBorder = QColor(QStringLiteral("#4F46E5"));
        p.diamondText = QColor(QStringLiteral("#1E1E2E"));
        p.line = QColor(QStringLiteral("#4B5563"));
        p.arrow = QColor(QStringLiteral("#4B5563"));
        p.edgeLabelFill = QColor(QStringLiteral("#EEEEF4"));
        p.edgeLabelBorder = QColor(QStringLiteral("#D6D6E5"));
        p.edgeLabelText = QColor(QStringLiteral("#1E1E2E"));
        p.noteFill = QColor(QStringLiteral("#EEF2FF"));
        p.noteBorder = QColor(QStringLiteral("#818CF8"));
        p.noteText = QColor(QStringLiteral("#312E81"));
        p.frameBorder = QColor(QStringLiteral("#A5B4FC"));
        p.frameTagFill = QColor(QStringLiteral("#EEF2FF"));
        p.frameTagBorder = QColor(QStringLiteral("#A5B4FC"));
        p.frameText = QColor(QStringLiteral("#3730A3"));
        p.lifeline = QColor(QStringLiteral("#C7CBD6"));
        p.actorFill = QColor(QStringLiteral("#FFFFFF"));
        p.actorBorder = QColor(QStringLiteral("#6B7280"));
        p.actorText = QColor(QStringLiteral("#1E1E2E"));
        p.subgraphFill = QColor(QStringLiteral("#F1F2FA"));
        p.subgraphBorder = QColor(QStringLiteral("#C7D2FE"));
        p.subgraphTitle = QColor(QStringLiteral("#3730A3"));
        p.classFill = QColor(QStringLiteral("#EEF2FF"));
        p.classHeader = QColor(QStringLiteral("#E0E7FF"));
        p.classSeparator = QColor(QStringLiteral("#4F46E5"));
        p.highlight = QColor(QStringLiteral("#4F46E5"));
        p.error = QColor(QStringLiteral("#E11D48"));
    } else {
        p.text = QColor(QStringLiteral("#E8E9F0"));
        p.mutedText = QColor(QStringLiteral("#9CA3AF"));
        p.nodeFill = QColor(QStringLiteral("#1E1F2A"));
        p.nodeBorder = QColor(QStringLiteral("#818CF8"));
        p.diamondFill = QColor(QStringLiteral("#252438"));
        p.diamondBorder = QColor(QStringLiteral("#818CF8"));
        p.diamondText = QColor(QStringLiteral("#E8E9F0"));
        p.line = QColor(QStringLiteral("#9CA3AF"));
        p.arrow = QColor(QStringLiteral("#C7CBD8"));
        p.edgeLabelFill = QColor(QStringLiteral("#232536"));
        p.edgeLabelBorder = QColor(QStringLiteral("#3F4156"));
        p.edgeLabelText = QColor(QStringLiteral("#D1D5E8"));
        p.noteFill = QColor(QStringLiteral("#26283A"));
        p.noteBorder = QColor(QStringLiteral("#FBBF24"));
        p.noteText = QColor(QStringLiteral("#FDE68A"));
        p.frameBorder = QColor(QStringLiteral("#6366F1"));
        p.frameTagFill = QColor(QStringLiteral("#262A40"));
        p.frameTagBorder = QColor(QStringLiteral("#6366F1"));
        p.frameText = QColor(QStringLiteral("#A5B4FC"));
        p.lifeline = QColor(QStringLiteral("#3A3D52"));
        p.actorFill = QColor(QStringLiteral("#1B1D28"));
        p.actorBorder = QColor(QStringLiteral("#6B7280"));
        p.actorText = QColor(QStringLiteral("#E8E9F0"));
        p.subgraphFill = QColor(QStringLiteral("#1B1D2B"));
        p.subgraphBorder = QColor(QStringLiteral("#4F46E5"));
        p.subgraphTitle = QColor(QStringLiteral("#A5B4FC"));
        p.classFill = QColor(QStringLiteral("#252438"));
        p.classHeader = QColor(QStringLiteral("#2E2B44"));
        p.classSeparator = QColor(QStringLiteral("#818CF8"));
        p.highlight = QColor(QStringLiteral("#818CF8"));
        p.error = QColor(QStringLiteral("#FB7185"));
    }
    return p;
}

QPen mermaidLinePen(const QColor& color, qreal width, bool dashed)
{
    QPen pen(color, width, dashed ? Qt::CustomDashLine : Qt::SolidLine,
             Qt::RoundCap, Qt::RoundJoin);
    if (dashed)
        pen.setDashPattern(QVector<qreal>() << 4.0 << 3.0);
    return pen;
}

QPen mermaidDottedPen(const QColor& color, qreal width)
{
    QPen pen(color, width, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
    pen.setDashPattern(QVector<qreal>() << 1.4 << 2.2);
    return pen;
}

QString stripOuterQuotes(const QString& raw)
{
    QString s = raw.trimmed();
    if (s.size() >= 2) {
        const QChar first = s.at(0);
        const QChar last = s.at(s.size() - 1);
        if ((first == QLatin1Char('"') && last == QLatin1Char('"'))
            || (first == QLatin1Char('\'') && last == QLatin1Char('\''))) {
            s = s.mid(1, s.size() - 2);
            s.replace(QStringLiteral("\\\""), QStringLiteral("\""));
            s.replace(QStringLiteral("\\'"), QStringLiteral("'"));
        }
    }
    return s.trimmed();
}

QString normalizeBreaks(const QString& raw)
{
    QString s = raw;
    if (s.size() > 4000)
        s.truncate(4000);
    static const QRegularExpression brRe(QStringLiteral("<br\\s*/?>"),
                                         QRegularExpression::CaseInsensitiveOption);
    s.replace(brRe, QStringLiteral("\n"));
    s.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return s;
}

bool isBreakableWide(QChar ch)
{
    const ushort u = ch.unicode();
    if (ch.isHighSurrogate() || ch.isLowSurrogate())
        return true;
    return (u >= 0x2E80 && u <= 0x9FFF)
        || (u >= 0xAC00 && u <= 0xD7AF)
        || (u >= 0xF900 && u <= 0xFAFF)
        || (u >= 0xFE30 && u <= 0xFE4F)
        || (u >= 0xFF00 && u <= 0xFFEF);
}

struct WrappedText {
    QStringList lines;
    qreal maxWidth = 0.0;
    qreal lineHeight = 0.0;
    qreal height = 0.0;
};

// 文本换行片段：spaceBefore 表示它与前一个片段之间原本是否有空格。
struct WrapAtom {
    QString text;
    bool spaceBefore = false;
};

QString wrapLineText(const QVector<WrapAtom>& atoms)
{
    QString line;
    for (int i = 0; i < atoms.size(); ++i) {
        if (i > 0 && atoms.at(i).spaceBefore)
            line += QLatin1Char(' ');
        line += atoms.at(i).text;
    }
    return line;
}

void appendWrapAtom(QVector<WrapAtom>& atoms, const QString& text, bool spaceBefore,
                    const QFontMetricsF& fm, qreal maxAtomWidth)
{
    if (text.isEmpty())
        return;
    if (maxAtomWidth <= 0.0 || fm.horizontalAdvance(text) <= maxAtomWidth + 0.01) {
        WrapAtom atom;
        atom.text = text;
        atom.spaceBefore = spaceBefore;
        atoms.append(atom);
        return;
    }
    // 极长且没有任何可断点的单词才退化为按码点切分，避免节点/画布无限变宽。
    int start = 0;
    bool first = true;
    const int len = text.size();
    while (start < len) {
        int end = start;
        while (end < len) {
            int step = 1;
            if (text.at(end).isHighSurrogate() && end + 1 < len
                && text.at(end + 1).isLowSurrogate())
                step = 2;
            const int nextEnd = end + step;
            if (nextEnd > start
                && fm.horizontalAdvance(text.mid(start, nextEnd - start)) > maxAtomWidth + 0.01) {
                if (end == start)
                    end = nextEnd;
                break;
            }
            end = nextEnd;
        }
        if (end <= start) {
            end = start + 1;
            if (text.at(start).isHighSurrogate() && start + 1 < len
                && text.at(start + 1).isLowSurrogate())
                end = start + 2;
        }
        WrapAtom atom;
        atom.text = text.mid(start, end - start);
        atom.spaceBefore = first ? spaceBefore : false;
        atoms.append(atom);
        first = false;
        start = end;
    }
}

QVector<WrapAtom> buildWrapAtoms(const QString& para, const QFontMetricsF& fm,
                                 qreal maxAtomWidth)
{
    QVector<WrapAtom> atoms;
    QString current;
    bool pendingSpace = false;
    const int len = para.size();
    auto flush = [&]() {
        if (!current.isEmpty()) {
            appendWrapAtom(atoms, current, pendingSpace, fm, maxAtomWidth);
            pendingSpace = false;
            current.clear();
        }
    };

    int i = 0;
    while (i < len) {
        const QChar ch = para.at(i);
        if (ch.isSpace()) {
            flush();
            pendingSpace = true;
            while (i < len && para.at(i).isSpace())
                ++i;
            continue;
        }
        int step = 1;
        if (ch.isHighSurrogate() && i + 1 < len && para.at(i + 1).isLowSurrogate())
            step = 2;
        const QString unit = para.mid(i, step);

        bool breakBefore = false;
        if (!current.isEmpty() && i > 0) {
            const QChar prev = para.at(i - 1);
            if (isBreakableWide(ch) || isBreakableWide(prev))
                breakBefore = true;
            else if (prev == QLatin1Char('_') || prev == QLatin1Char('/')
                     || prev == QLatin1Char(',') || prev == QLatin1Char('-'))
                breakBefore = true;
            else if (ch == QLatin1Char('('))
                breakBefore = true;
            else if (ch.isUpper()) {
                if (prev.isLower() || prev.isDigit()) {
                    breakBefore = true;
                } else if (prev.isUpper() && i + 1 < len && para.at(i + 1).isLower()
                           && i >= 2 && para.at(i - 2).isUpper()) {
                    // 连续缩写后的新词边界（如 MQProducer -> MQ / Producer），
                    // 同时避免把 IDs 这类混合缩写拆成 I / Ds。
                    breakBefore = true;
                }
            }
        }
        if (breakBefore)
            flush();
        current += unit;
        i += step;
    }
    flush();
    return atoms;
}

WrappedText wrapText(const QString& raw, const QFont& font, qreal maxWidth,
                     qreal maxAtomWidth = -1.0)
{
    WrappedText result;
    QFontMetricsF fm(font);
    const qreal limit = qMax<qreal>(4.0, maxWidth);
    if (maxAtomWidth <= 0.0)
        maxAtomWidth = qMax<qreal>(limit * 1.65, limit + 140.0);
    result.lineHeight = fm.lineSpacing();
    if (raw.isEmpty())
        return result;

    const QString normalized = normalizeBreaks(raw);
    if (normalized.isEmpty()) {
        result.height = result.lineHeight;
        return result;
    }
    const QStringList paragraphs = normalized.split(QLatin1Char('\n'));

    for (const QString& para : paragraphs) {
        if (para.trimmed().isEmpty()) {
            if (result.lines.isEmpty() || !result.lines.last().isEmpty())
                result.lines.append(QString());
            continue;
        }
        const QVector<WrapAtom> atoms = buildWrapAtoms(para, fm, maxAtomWidth);
        if (atoms.isEmpty())
            continue;

        QVector<QVector<WrapAtom>> lineAtoms;
        QVector<WrapAtom> curLine;
        auto flushLine = [&]() {
            if (!curLine.isEmpty()) {
                lineAtoms.append(curLine);
                curLine.clear();
            }
        };
        for (const WrapAtom& atom : atoms) {
            if (curLine.isEmpty()) {
                curLine.append(atom);
                continue;
            }
            QVector<WrapAtom> candidate = curLine;
            candidate.append(atom);
            if (fm.horizontalAdvance(wrapLineText(candidate)) > limit + 0.01) {
                flushLine();
                curLine.append(atom);
            } else {
                curLine.append(atom);
            }
        }
        flushLine();

        // 避免单字母/单汉字孤行
        const int beforeCount = result.lines.size();
        for (int li = 0; li < lineAtoms.size(); ++li) {
            const QString visible = wrapLineText(lineAtoms.at(li));
            if (visible.size() != 1)
                continue;
            const QChar only = visible.at(0);
            if (!(only.isLetterOrNumber() || isBreakableWide(only)))
                continue;
            if (li > 0 && !lineAtoms.at(li - 1).isEmpty()) {
                const QVector<WrapAtom>& prev = lineAtoms.at(li - 1);
                const bool prevKeepsMultiple = prev.size() >= 3
                    || (prev.size() == 2 && prev.first().text.size() > 1);
                if (prevKeepsMultiple) {
                    WrapAtom moved = lineAtoms[li - 1].takeLast();
                    moved.spaceBefore = false;
                    const bool keepSpace = lineAtoms.at(li).first().spaceBefore;
                    lineAtoms[li].prepend(moved);
                    lineAtoms[li].first().spaceBefore = false;
                    if (lineAtoms.at(li).size() > 1)
                        lineAtoms[li][1].spaceBefore = keepSpace;
                } else {
                    // 把孤行并入上一行，避免上一行移走片段后又变成单字行
                    lineAtoms[li - 1].append(lineAtoms.at(li).first());
                    lineAtoms.removeAt(li);
                    --li;
                }
            } else if (li + 1 < lineAtoms.size()) {
                WrapAtom orphan = lineAtoms.at(li).first();
                orphan.spaceBefore = false;
                const bool nextKeepSpace = lineAtoms.at(li + 1).first().spaceBefore;
                lineAtoms[li + 1].prepend(orphan);
                lineAtoms[li + 1].first().spaceBefore = false;
                if (lineAtoms.at(li + 1).size() > 1)
                    lineAtoms[li + 1][1].spaceBefore = nextKeepSpace;
                lineAtoms.removeAt(li);
                --li;
            }
        }
        for (const QVector<WrapAtom>& line : lineAtoms) {
            const QString text = wrapLineText(line);
            if (!text.trimmed().isEmpty())
                result.lines.append(text);
        }
        // 保证非空段落至少产出一行
        if (result.lines.size() == beforeCount)
            result.lines.append(para.trimmed());
    }

    while (!result.lines.isEmpty() && result.lines.last().isEmpty())
        result.lines.removeLast();
    if (result.lines.isEmpty() && !normalized.trimmed().isEmpty())
        result.lines.append(normalized.trimmed());

    for (const QString& line : result.lines)
        result.maxWidth = qMax(result.maxWidth, fm.horizontalAdvance(line));
    result.height = result.lines.size() * result.lineHeight;
    return result;
}

// 时序图块条件/分支标签的换行：优先按空格分词，避免把 "<= 0]"、"compareTo(0)"
// 这类片段拆成孤立残行；单个超长词再回退到通用换行。
QStringList wrapSeqWords(const QString& raw, const QFont& font, qreal maxWidth)
{
    QStringList out;
    const QFontMetricsF fm(font);
    const QString normalized = normalizeBreaks(raw);
    const QStringList paras = normalized.split(QLatin1Char('\n'));
    for (const QString& para : paras) {
        if (para.trimmed().isEmpty()) {
            out.append(QString());
            continue;
        }
        if (fm.horizontalAdvance(para) <= maxWidth + 0.01) {
            out.append(para);
            continue;
        }
        const QStringList words = para.split(QRegularExpression(QStringLiteral("\\s+")),
                                             Qt::SkipEmptyParts);
        QString cur;
        auto appendLongWord = [&](const QString& word) {
            const WrappedText wt = wrapText(word, font, maxWidth, maxWidth);
            for (int k = 0; k < wt.lines.size(); ++k) {
                if (k + 1 < wt.lines.size())
                    out.append(wt.lines.at(k));
                else
                    cur = wt.lines.at(k);
            }
        };
        for (const QString& w : words) {
            if (cur.isEmpty()) {
                if (fm.horizontalAdvance(w) <= maxWidth + 0.01)
                    cur = w;
                else
                    appendLongWord(w);
                continue;
            }
            const QString cand = cur + QLatin1Char(' ') + w;
            if (fm.horizontalAdvance(cand) <= maxWidth + 0.01) {
                cur = cand;
            } else {
                out.append(cur);
                cur.clear();
                if (fm.horizontalAdvance(w) <= maxWidth + 0.01)
                    cur = w;
                else
                    appendLongWord(w);
            }
        }
        if (!cur.isEmpty())
            out.append(cur);
    }
    if (out.isEmpty() && !normalized.trimmed().isEmpty())
        out = wrapText(raw, font, maxWidth, maxWidth).lines;
    return out;
}

void drawTextLines(QPainter& p, const QRectF& rect, const QStringList& lines,
                   const QFont& font, const QColor& color, Qt::Alignment hAlign,
                   qreal lineHeight)
{
    if (lines.isEmpty())
        return;
    p.save();
    p.setFont(font);
    p.setPen(color);
    const qreal lh = lineHeight > 0.0 ? lineHeight : QFontMetricsF(font).lineSpacing();
    const qreal total = lines.size() * lh;
    qreal y = rect.top() + (rect.height() - total) / 2.0;
    const int flags = int(hAlign) | int(Qt::AlignVCenter);
    for (const QString& line : lines) {
        p.drawText(QRectF(rect.left(), y, rect.width(), lh), flags, line);
        y += lh;
    }
    p.restore();
}

struct LabelBox {
    QStringList lines;
    qreal lineHeight = 0.0;
    QSizeF size;
    QRectF rect;
    bool valid = false;
};

LabelBox makeLabelBox(const QString& text, const QFont& font, qreal maxTextWidth,
                      qreal padX = 6.0, qreal padY = 3.0)
{
    LabelBox box;
    const qreal atomWidth = qMax<qreal>(maxTextWidth * 2.2, 360.0);
    const WrappedText wt = wrapText(text, font, maxTextWidth, atomWidth);
    box.lines = wt.lines;
    if (box.lines.isEmpty())
        return box;
    box.lineHeight = wt.lineHeight;
    box.size = QSizeF(wt.maxWidth + 2.0 * padX, wt.height + 2.0 * padY);
    box.valid = true;
    return box;
}

QRectF centeredRect(const QPointF& center, const QSizeF& size)
{
    return QRectF(center.x() - size.width() / 2.0, center.y() - size.height() / 2.0,
                  size.width(), size.height());
}

void drawLabelBox(QPainter& p, const LabelBox& box, const QFont& font,
                  const MermaidPalette& pal)
{
    if (!box.valid)
        return;
    p.save();
    p.setBrush(pal.edgeLabelFill);
    p.setPen(QPen(pal.edgeLabelBorder, 1.0));
    p.drawRoundedRect(box.rect.adjusted(0.5, 0.5, -0.5, -0.5), kEdgeLabelRadius,
                      kEdgeLabelRadius);
    drawTextLines(p, box.rect, box.lines, font, pal.edgeLabelText, Qt::AlignHCenter,
                  box.lineHeight);
    p.restore();
}

bool normalizeDir(QPointF& v, qreal eps = 1e-7)
{
    const qreal len = std::sqrt(v.x() * v.x() + v.y() * v.y());
    if (len < eps)
        return false;
    v /= len;
    return true;
}

void drawFilledArrow(QPainter& p, const QPointF& tip, const QPointF& from,
                     const QColor& color, qreal size)
{
    QPointF dir = tip - from;
    if (!normalizeDir(dir))
        return;
    const QPointF perp(-dir.y(), dir.x());
    const QPointF base = tip - dir * size;
    QPolygonF poly;
    poly << tip << (base + perp * size * 0.5) << (base - perp * size * 0.5);
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(poly);
    p.restore();
}

void drawOpenArrow(QPainter& p, const QPointF& tip, const QPointF& from,
                   const QColor& color, qreal size)
{
    QPointF dir = tip - from;
    if (!normalizeDir(dir))
        return;
    const QPointF perp(-dir.y(), dir.x());
    const QPointF base = tip - dir * size;
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(tip, base + perp * size * 0.5);
    p.drawLine(tip, base - perp * size * 0.5);
    p.restore();
}

void drawCrossMarker(QPainter& p, const QPointF& tip, const QPointF& from,
                     const QColor& color, qreal size)
{
    QPointF dir = tip - from;
    if (!normalizeDir(dir))
        return;
    const QPointF perp(-dir.y(), dir.x());
    const QPointF center = tip - dir * size * 0.35;
    const qreal h = size * 0.5;
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(center - dir * h - perp * h, center + dir * h + perp * h);
    p.drawLine(center - dir * h + perp * h, center + dir * h - perp * h);
    p.restore();
}

void includeRect(QRectF& bounds, bool& hasBounds, const QRectF& r)
{
    if (!r.isValid() || (r.width() <= 0.0 && r.height() <= 0.0))
        return;
    if (!hasBounds) {
        bounds = r;
        hasBounds = true;
    } else {
        bounds = bounds.united(r);
    }
}

// 圆角折线路径，用于跨层边/类图长边的正交避让。
QPainterPath roundedPolylinePath(const QVector<QPointF>& pts, qreal radius = 8.0)
{
    QPainterPath path;
    if (pts.isEmpty())
        return path;
    if (pts.size() == 1) {
        path.moveTo(pts.at(0));
        return path;
    }
    path.moveTo(pts.at(0));
    for (int i = 1; i + 1 < pts.size(); ++i) {
        const QPointF prev = pts.at(i - 1);
        const QPointF cur = pts.at(i);
        const QPointF next = pts.at(i + 1);
        QPointF v1 = prev - cur;
        QPointF v2 = next - cur;
        const qreal d1 = std::sqrt(v1.x() * v1.x() + v1.y() * v1.y());
        const qreal d2 = std::sqrt(v2.x() * v2.x() + v2.y() * v2.y());
        if (d1 < 1e-4 || d2 < 1e-4) {
            path.lineTo(cur);
            continue;
        }
        normalizeDir(v1);
        normalizeDir(v2);
        const qreal rr = qMin(radius, qMin(d1, d2) * 0.42);
        const QPointF a = cur + v1 * rr;
        const QPointF b = cur + v2 * rr;
        path.lineTo(a);
        path.quadTo(cur, b);
    }
    path.lineTo(pts.last());
    return path;
}

// 清理正交折线中的重复点与共线中间点，保证圆角只在真实拐点出现。
QVector<QPointF> prunePolyline(const QVector<QPointF>& pts)
{
    QVector<QPointF> dedup;
    dedup.reserve(pts.size());
    for (const QPointF& p : pts) {
        if (!dedup.isEmpty() && qAbs(dedup.last().x() - p.x()) < 1e-6
            && qAbs(dedup.last().y() - p.y()) < 1e-6)
            continue;
        dedup.append(p);
    }
    QVector<QPointF> out;
    out.reserve(dedup.size());
    for (const QPointF& p : dedup) {
        while (out.size() >= 2) {
            const QPointF a = out.at(out.size() - 2);
            const QPointF b = out.last();
            const qreal cross = (b.x() - a.x()) * (p.y() - b.y())
                                - (b.y() - a.y()) * (p.x() - b.x());
            const qreal dot = (b.x() - a.x()) * (p.x() - b.x())
                              + (b.y() - a.y()) * (p.y() - b.y());
            if (qAbs(cross) < 1e-6 && dot >= 0.0)
                out.removeLast();
            else
                break;
        }
        out.append(p);
    }
    return out;
}

qreal rectOverlapArea(const QRectF& a, const QRectF& b)
{
    const QRectF inter = a.intersected(b);
    if (inter.width() <= 0.0 || inter.height() <= 0.0)
        return 0.0;
    return inter.width() * inter.height();
}

// 线段与矩形（Liang-Barsky）相交判定，用于跨层边路径避让节点。
bool segmentHitsRect(const QPointF& a, const QPointF& b, const QRectF& rect)
{
    const QRectF r = rect.adjusted(1.0, 1.0, -1.0, -1.0);
    if (r.width() <= 0.0 || r.height() <= 0.0)
        return false;
    const qreal dx = b.x() - a.x();
    const qreal dy = b.y() - a.y();
    qreal t0 = 0.0;
    qreal t1 = 1.0;
    auto clipTest = [&](qreal p, qreal q) -> bool {
        if (std::fabs(p) < 1e-12)
            return q >= 0.0;
        const qreal t = q / p;
        if (p < 0.0) {
            if (t > t1)
                return false;
            if (t > t0)
                t0 = t;
        } else {
            if (t < t0)
                return false;
            if (t < t1)
                t1 = t;
        }
        return true;
    };
    if (!clipTest(-dx, a.x() - r.left()))
        return false;
    if (!clipTest(dx, r.right() - a.x()))
        return false;
    if (!clipTest(-dy, a.y() - r.top()))
        return false;
    if (!clipTest(dy, r.bottom() - a.y()))
        return false;
    return t0 <= t1;
}

struct EdgeLabelTarget {
    const QPainterPath* path = nullptr;
    LabelBox* label = nullptr;
    bool hasPreferred = false;
    QPointF preferredCenter;
};

// 边标签候选位置避让：优先路径中点及小偏移，避开所有节点 bbox 与已放置标签。
void placeEdgeLabels(QVector<EdgeLabelTarget>& targets, const QVector<QRectF>& nodeRects)
{
    QVector<QRectF> placed;
    static const qreal ts[] = {0.5, 0.35, 0.65, 0.25, 0.75, 0.15, 0.85, 0.45, 0.55, 0.08, 0.92};
    for (EdgeLabelTarget& target : targets) {
        if (!target.path || !target.label || !target.label->valid)
            continue;
        LabelBox& label = *target.label;
        const QSizeF sz = label.size;
        const qreal halfW = sz.width() / 2.0;
        const qreal halfH = sz.height() / 2.0;

        struct Candidate {
            QRectF rect;
            qreal score = 0.0;
        };
        QVector<Candidate> candidates;
        auto consider = [&](const QPointF& center, qreal baseScore) {
            const QRectF r = centeredRect(center, sz);
            const QRectF probe = r.adjusted(-2.0, -2.0, 2.0, 2.0);
            qreal overlap = 0.0;
            for (const QRectF& n : nodeRects)
                overlap += rectOverlapArea(probe, n);
            for (const QRectF& l : placed)
                overlap += rectOverlapArea(probe, l);
            Candidate c;
            c.rect = r;
            c.score = baseScore + overlap * 120.0;
            candidates.append(c);
        };

        if (target.hasPreferred)
            consider(target.preferredCenter, 0.0);

        QVector<qreal> mags;
        mags << halfH + 7.0 << halfH + 18.0 << halfW + 8.0 << halfW + 20.0
             << halfH + 34.0 << halfW + 38.0 << halfH + 54.0 << halfW + 60.0
             << 76.0 << 100.0;

        for (qreal t : ts) {
            const QPointF p = target.path->pointAtPercent(t);
            const QPointF p1 = target.path->pointAtPercent(qBound<qreal>(0.0, t - 0.02, 1.0));
            const QPointF p2 = target.path->pointAtPercent(qBound<qreal>(0.0, t + 0.02, 1.0));
            QPointF tangent = p2 - p1;
            if (!normalizeDir(tangent))
                tangent = QPointF(0.0, 1.0);
            const QPointF normal(-tangent.y(), tangent.x());
            const qreal tPenalty = qAbs(t - 0.5) * 140.0;
            consider(p, tPenalty);
            for (qreal m : mags) {
                const qreal base = tPenalty + m * 0.65;
                consider(p + normal * m, base);
                consider(p - normal * m, base);
            }
        }
        int best = 0;
        for (int i = 1; i < candidates.size(); ++i) {
            if (candidates.at(i).score < candidates.at(best).score)
                best = i;
        }
        label.rect = candidates.at(best).rect;
        placed.append(label.rect);
    }
}

struct LayoutAuditState {
    bool enabled = false;
    QVector<QRectF> nodeRects;
    QVector<QRectF> labelRects;
    QVector<QRectF> mindmapNodeRects;
    QVector<QRectF> seqLabelRects;
    QVector<QRectF> seqCardRects;
    QVector<QRectF> seqBlockRects;
    QVector<QRectF> seqNoteRects;
    QRectF seqCanvasRect;
    int seqParticipants = 0;
    int seqActivations = 0;
    int seqBlocks = 0;
    int seqNotes = 0;
    int seqAutoClosedActivations = 0;
    int seqNumberedMessages = 0;
    int seqMaxCardLines = 0;
    int seqMaxLabelLines = 0;
    qreal seqMaxCardWidth = 0.0;
    qreal seqMaxLabelWidth = 0.0;
    qreal seqLogicalW = 0.0;
    int parallelGroups = 0;
    int parallelSeparated = 0;
    int edgeNodeOverlaps = 0;
    int componentCount = 0;
    qreal maxDiamondW = 0.0;
    qreal maxDiamondH = 0.0;
    int diagonalEdges = 0;
    int straightEdges = 0;
};

thread_local LayoutAuditState gAudit;

MermaidResult failure(const QString& error)
{
    MermaidResult r;
    r.ok = false;
    r.error = error;
    return r;
}

template <typename DrawFn>
MermaidResult paintCanvas(qreal logicalW, qreal logicalH, const MermaidStyle& st,
                          DrawFn&& draw)
{
    if (!(logicalW > 0.0) || !(logicalH > 0.0) || !std::isfinite(logicalW)
        || !std::isfinite(logicalH))
        return failure(QStringLiteral("图表布局尺寸无效"));

    qreal fit = 1.0;
    if (st.maxWidth > 0.0 && logicalW > st.maxWidth)
        fit = st.maxWidth / logicalW;
    const qreal outScale = st.scale * fit;
    const qreal outWf = logicalW * outScale;
    const qreal outHf = logicalH * outScale;
    if (!(outWf >= 1.0) || !(outHf >= 1.0) || !std::isfinite(outWf) || !std::isfinite(outHf)
        || outWf > 20000.0 || outHf > 20000.0 || outWf * outHf > 180000000.0)
        return failure(QStringLiteral("渲染图像尺寸过大，无法生成图像"));

    const int outW = qMax(1, int(std::floor(outWf + 1e-6)));
    const int outH = qMax(1, int(std::floor(outHf + 1e-6)));
    QImage img(outW, outH, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return failure(QStringLiteral("无法分配渲染图像内存"));

    img.fill(Qt::transparent);
    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(img.rect(), st.background);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.scale(outScale, outScale);
    draw(painter);
    painter.end();

    MermaidResult res;
    res.ok = true;
    res.image = img;
    return res;
}

// ---------------------------------------------------------------------------
// 分层布局公共算法
// ---------------------------------------------------------------------------

struct LayerInfo {
    QVector<int> layer;
    QVector<bool> back;
};

LayerInfo assignLayers(int count, const QVector<QPair<int, int>>& arcs)
{
    LayerInfo info;
    info.layer.fill(0, count);
    info.back.fill(false, arcs.size());
    if (count <= 0)
        return info;

    QVector<QVector<int>> adj(count);
    for (int i = 0; i < arcs.size(); ++i) {
        const int a = arcs.at(i).first;
        const int b = arcs.at(i).second;
        if (a >= 0 && a < count && b >= 0 && b < count && a != b)
            adj[a].append(i);
    }

    // 迭代 DFS 标记回边，避免深图递归栈溢出。
    QVector<int> color(count, 0);
    for (int start = 0; start < count; ++start) {
        if (color[start] != 0)
            continue;
        QVector<QPair<int, int>> stack;
        stack.append(qMakePair(start, 0));
        color[start] = 1;
        while (!stack.isEmpty()) {
            QPair<int, int>& top = stack.last();
            const int u = top.first;
            if (top.second < adj[u].size()) {
                const int edgeIndex = adj[u].at(top.second);
                ++top.second;
                const int v = arcs.at(edgeIndex).second;
                if (color[v] == 0) {
                    color[v] = 1;
                    stack.append(qMakePair(v, 0));
                } else if (color[v] == 1) {
                    info.back[edgeIndex] = true;
                }
            } else {
                color[u] = 2;
                stack.removeLast();
            }
        }
    }

    QVector<QVector<int>> out(count);
    QVector<int> indeg(count, 0);
    for (int i = 0; i < arcs.size(); ++i) {
        if (info.back.at(i))
            continue;
        const int a = arcs.at(i).first;
        const int b = arcs.at(i).second;
        if (a < 0 || a >= count || b < 0 || b >= count || a == b)
            continue;
        out[a].append(b);
        indeg[b]++;
    }

    QQueue<int> q;
    for (int i = 0; i < count; ++i) {
        if (indeg[i] == 0)
            q.enqueue(i);
    }
    QVector<int> topo;
    topo.reserve(count);
    while (!q.isEmpty()) {
        const int u = q.dequeue();
        topo.append(u);
        for (int v : out.at(u)) {
            info.layer[v] = qMax(info.layer[v], info.layer[u] + 1);
            if (--indeg[v] == 0)
                q.enqueue(v);
        }
    }
    // 尽早发现源点后，再按逆拓扑把节点尽量后推，贴近 Mermaid/dagre 的紧凑分层：
    // 例如汇合前的分支节点会下移到与兄弟分支同层，避免产生跨层长边绕行。
    for (int k = topo.size() - 1; k >= 0; --k) {
        const int u = topo.at(k);
        if (out.at(u).isEmpty())
            continue;
        int latest = 0x7fffffff;
        for (int v : out.at(u))
            latest = qMin(latest, info.layer.at(v) - 1);
        if (latest != 0x7fffffff && latest >= info.layer.at(u))
            info.layer[u] = latest;
    }
    return info;
}

// ---------------------------------------------------------------------------
// 流程图
// ---------------------------------------------------------------------------

enum class FlowShape {
    Rect,
    Rounded,
    Diamond,
    Stadium,
    Circle,
    Asymmetric,
    StartCircle,
    EndCircle
};

struct FlowNode {
    QString id;
    QString label;
    FlowShape shape = FlowShape::Rect;
    bool explicitLabel = false;
    QStringList lines;
    qreal lineHeight = 0.0;
    QSizeF size;
    QRectF rect;
};

struct FlowEdge {
    int from = 0;
    int to = 0;
    bool arrow = true;
    bool dashed = false;
    bool thick = false;
    bool back = false;
    QString label;
};

struct FlowSubgraph {
    QString id;
    QString title;
    int parent = -1;
    int depth = 0;
    QVector<int> nodes;
    QRectF rect;
    bool hasRect = false;
};

struct FlowGraph {
    QVector<FlowNode> nodes;
    QHash<QString, int> nodeIndex;
    QVector<FlowEdge> edges;
    QVector<FlowSubgraph> subgraphs;
    QVector<int> subgraphStack;
    QString direction = QStringLiteral("TD");
};

struct FlowCursor {
    const QString& s;
    int pos = 0;
    explicit FlowCursor(const QString& str) : s(str) {}
    bool eof() const { return pos >= s.size(); }
    QChar peek(int offset = 0) const
    {
        const int i = pos + offset;
        return (i >= 0 && i < s.size()) ? s.at(i) : QChar();
    }
    void skipWs()
    {
        while (pos < s.size() && s.at(pos).isSpace())
            ++pos;
    }
};

bool startsWithAt(const QString& s, int pos, const char* lit)
{
    const int n = int(qstrlen(lit));
    if (pos < 0 || pos + n > s.size())
        return false;
    for (int i = 0; i < n; ++i) {
        if (s.at(pos + i).unicode() != QLatin1Char(lit[i]).unicode())
            return false;
    }
    return true;
}

QString stripMermaidComment(const QString& line)
{
    bool inQuote = false;
    for (int i = 0; i + 1 < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char('"') && (i == 0 || line.at(i - 1) != QLatin1Char('\\'))) {
            inQuote = !inQuote;
            continue;
        }
        if (!inQuote && ch == QLatin1Char('%') && line.at(i + 1) == QLatin1Char('%'))
            return line.left(i);
    }
    return line;
}

void splitFlowStatements(const QString& line, QStringList& out)
{
    int start = 0;
    int depth = 0;
    bool inQuote = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char('"') && (i == 0 || line.at(i - 1) != QLatin1Char('\\'))) {
            inQuote = !inQuote;
            continue;
        }
        if (inQuote)
            continue;
        if (ch == QLatin1Char('[') || ch == QLatin1Char('(') || ch == QLatin1Char('{')) {
            ++depth;
        } else if (ch == QLatin1Char(']') || ch == QLatin1Char(')') || ch == QLatin1Char('}')) {
            if (depth > 0)
                --depth;
        } else if (ch == QLatin1Char(';') && depth == 0) {
            const QString part = line.mid(start, i - start).trimmed();
            if (!part.isEmpty())
                out.append(part);
            start = i + 1;
        }
    }
    const QString tail = line.mid(start).trimmed();
    if (!tail.isEmpty())
        out.append(tail);
}

bool isFlowKeyword(const QString& line, const QString& keyword)
{
    if (!line.startsWith(keyword, Qt::CaseInsensitive))
        return false;
    if (line.size() == keyword.size())
        return true;
    const QChar ch = line.at(keyword.size());
    return ch.isSpace() || ch == QLatin1Char(';');
}

bool isIgnoredFlowStatement(const QString& line)
{
    static const char* const keywords[] = {
        "click", "classDef", "class", "linkStyle", "style", "direction",
        "accTitle", "accDescr", "title"
    };
    for (const char* kw : keywords) {
        if (isFlowKeyword(line, QString::fromLatin1(kw)))
            return true;
    }
    return false;
}

QString readFlowBalanced(FlowCursor& c, QChar open, QChar close)
{
    if (c.peek() == open)
        ++c.pos;
    const int labelStart = c.pos;
    int depth = 1;
    bool inQuote = false;
    while (c.pos < c.s.size()) {
        const QChar ch = c.s.at(c.pos);
        if (ch == QLatin1Char('"') && (c.pos == 0 || c.s.at(c.pos - 1) != QLatin1Char('\\'))) {
            inQuote = !inQuote;
        } else if (!inQuote) {
            if (ch == open) {
                ++depth;
            } else if (ch == close) {
                --depth;
                if (depth == 0) {
                    const QString raw = c.s.mid(labelStart, c.pos - labelStart);
                    ++c.pos;
                    return raw;
                }
            }
        }
        ++c.pos;
    }
    return c.s.mid(labelStart);
}

QString readFlowUntilSequence(FlowCursor& c, const QString& closeSeq)
{
    const int labelStart = c.pos;
    bool inQuote = false;
    while (c.pos < c.s.size()) {
        const QChar ch = c.s.at(c.pos);
        if (ch == QLatin1Char('"') && (c.pos == 0 || c.s.at(c.pos - 1) != QLatin1Char('\\'))) {
            inQuote = !inQuote;
        } else if (!inQuote && c.s.mid(c.pos, closeSeq.size()) == closeSeq) {
            const QString raw = c.s.mid(labelStart, c.pos - labelStart);
            c.pos += closeSeq.size();
            return raw;
        }
        ++c.pos;
    }
    return c.s.mid(labelStart);
}

QString readFlowUntilChar(FlowCursor& c, QChar close)
{
    const int labelStart = c.pos;
    bool inQuote = false;
    while (c.pos < c.s.size()) {
        const QChar ch = c.s.at(c.pos);
        if (ch == QLatin1Char('"') && (c.pos == 0 || c.s.at(c.pos - 1) != QLatin1Char('\\'))) {
            inQuote = !inQuote;
        } else if (!inQuote && ch == close) {
            const QString raw = c.s.mid(labelStart, c.pos - labelStart);
            ++c.pos;
            return raw;
        }
        ++c.pos;
    }
    return c.s.mid(labelStart);
}

struct FlowNodeDef {
    QString id;
    bool hasShape = false;
    FlowShape shape = FlowShape::Rect;
    QString label;
    bool explicitLabel = false;
};

bool parseFlowNodeRef(FlowCursor& c, FlowNodeDef& def)
{
    c.skipWs();
    if (c.eof())
        return false;
    QString id;
    while (c.pos < c.s.size()) {
        const QChar ch = c.s.at(c.pos);
        if (ch.isSpace() || ch == QLatin1Char('&') || ch == QLatin1Char('|')
            || ch == QLatin1Char(':') || ch == QLatin1Char(';') || ch == QLatin1Char('[')
            || ch == QLatin1Char(']') || ch == QLatin1Char('(') || ch == QLatin1Char(')')
            || ch == QLatin1Char('{') || ch == QLatin1Char('}') || ch == QLatin1Char('>')
            || ch == QLatin1Char('<') || ch == QLatin1Char('-') || ch == QLatin1Char('=')
            || ch == QLatin1Char('.') || ch == QLatin1Char(','))
            break;
        id.append(ch);
        ++c.pos;
    }
    if (id.isEmpty())
        return false;

    def = FlowNodeDef();
    def.id = id;
    def.label = id;

    const int afterId = c.pos;
    c.skipWs();
    bool parsedShape = false;
    QString raw;
    const QChar ch = c.peek();
    if (ch == QLatin1Char('[')) {
        def.shape = FlowShape::Rect;
        raw = readFlowBalanced(c, QLatin1Char('['), QLatin1Char(']'));
        parsedShape = true;
    } else if (ch == QLatin1Char('(')) {
        if (c.peek(1) == QLatin1Char('[')) {
            c.pos += 2;
            def.shape = FlowShape::Stadium;
            raw = readFlowUntilSequence(c, QStringLiteral("])"));
            parsedShape = true;
        } else if (c.peek(1) == QLatin1Char('(')) {
            c.pos += 2;
            def.shape = FlowShape::Circle;
            raw = readFlowUntilSequence(c, QStringLiteral("))"));
            parsedShape = true;
        } else {
            def.shape = FlowShape::Rounded;
            raw = readFlowBalanced(c, QLatin1Char('('), QLatin1Char(')'));
            parsedShape = true;
        }
    } else if (ch == QLatin1Char('{')) {
        def.shape = FlowShape::Diamond;
        raw = readFlowBalanced(c, QLatin1Char('{'), QLatin1Char('}'));
        parsedShape = true;
    } else if (ch == QLatin1Char('>')) {
        ++c.pos;
        def.shape = FlowShape::Asymmetric;
        raw = readFlowUntilChar(c, QLatin1Char(']'));
        parsedShape = true;
    }

    if (parsedShape) {
        def.hasShape = true;
        def.explicitLabel = true;
        const QString cleaned = stripOuterQuotes(raw);
        def.label = cleaned.isEmpty() ? id : cleaned;
    } else {
        c.pos = afterId;
    }

    if (c.s.mid(c.pos, 3) == QLatin1String(":::")) {
        c.pos += 3;
        while (c.pos < c.s.size()) {
            const QChar cch = c.s.at(c.pos);
            if (cch.isLetterOrNumber() || cch == QLatin1Char('_') || cch == QLatin1Char('-'))
                ++c.pos;
            else
                break;
        }
    }
    return true;
}

struct FlowEdgeSpec {
    bool ok = false;
    bool arrow = true;
    bool dashed = false;
    bool thick = false;
    QString label;
};

bool parseFlowEdgeOp(FlowCursor& c, FlowEdgeSpec& out)
{
    c.skipWs();
    out = FlowEdgeSpec();
    const QString& s = c.s;
    const int len = s.size();
    const int p = c.pos;
    if (p >= len)
        return false;

    auto takePipe = [&](QString& label) {
        const int save = c.pos;
        c.skipWs();
        if (c.pos < len && s.at(c.pos) == QLatin1Char('|')) {
            int q = c.pos + 1;
            bool inQuote = false;
            while (q < len) {
                const QChar ch = s.at(q);
                if (ch == QLatin1Char('"') && (q == 0 || s.at(q - 1) != QLatin1Char('\\')))
                    inQuote = !inQuote;
                else if (ch == QLatin1Char('|') && !inQuote)
                    break;
                ++q;
            }
            if (q < len && s.at(q) == QLatin1Char('|')) {
                const QString inner = stripOuterQuotes(s.mid(c.pos + 1, q - c.pos - 1));
                if (!inner.isEmpty() || label.isEmpty())
                    label = inner;
                c.pos = q + 1;
                return;
            }
        }
        c.pos = save;
    };

    auto setResult = [&](int pos, bool arrow, bool dashed, bool thick, const QString& label) {
        c.pos = pos;
        out.ok = true;
        out.arrow = arrow;
        out.dashed = dashed;
        out.thick = thick;
        out.label = label;
    };

    const QChar c0 = s.at(p);
    if (c0 == QLatin1Char('-')) {
        // 虚线边：-.-> / -. 文本 .->
        if (p + 1 < len && s.at(p + 1) == QLatin1Char('.')) {
            c.pos = p + 2;
            if (startsWithAt(s, c.pos, "->")) {
                c.pos += 2;
                QString label;
                takePipe(label);
                setResult(c.pos, true, true, false, label);
                return true;
            }
            bool found = false;
            bool inQuote = false;
            for (int q = c.pos; q < len; ++q) {
                const QChar ch = s.at(q);
                if (ch == QLatin1Char('"') && (q == 0 || s.at(q - 1) != QLatin1Char('\\'))) {
                    inQuote = !inQuote;
                    continue;
                }
                if (inQuote)
                    continue;
                if (ch == QLatin1Char('.') && q + 1 < len && s.at(q + 1) == QLatin1Char('-')) {
                    int r = q + 1;
                    while (r < len && s.at(r) == QLatin1Char('-'))
                        ++r;
                    if (r < len && s.at(r) == QLatin1Char('>')) {
                        const QString label = stripOuterQuotes(s.mid(c.pos, q - c.pos));
                        if (!label.isEmpty()) {
                            c.pos = r + 1;
                            QString finalLabel = label;
                            takePipe(finalLabel);
                            setResult(c.pos, true, true, false, finalLabel);
                            found = true;
                            break;
                        }
                    }
                }
            }
            if (found)
                return true;
            return false;
        }

        int r = p;
        while (r < len && s.at(r) == QLatin1Char('-'))
            ++r;
        const int n = r - p;
        if (n == 1) {
            if (r < len && s.at(r) == QLatin1Char('>')) {
                c.pos = r + 1;
                QString label;
                takePipe(label);
                setResult(c.pos, true, false, false, label);
                return true;
            }
            return false;
        }
        if (r < len && s.at(r) == QLatin1Char('>')) {
            c.pos = r + 1;
            QString label;
            takePipe(label);
            setResult(c.pos, true, false, false, label);
            return true;
        }
        if (n >= 3) {
            c.pos = r;
            QString label;
            takePipe(label);
            setResult(c.pos, false, false, false, label);
            return true;
        }
        // n == 2
        if (r < len && s.at(r) == QLatin1Char('|')) {
            c.pos = r;
            QString label;
            takePipe(label);
            setResult(c.pos, false, false, false, label);
            return true;
        }
        bool found = false;
        bool inQuote = false;
        for (int q = r; q < len; ++q) {
            const QChar ch = s.at(q);
            if (ch == QLatin1Char('"') && (q == 0 || s.at(q - 1) != QLatin1Char('\\'))) {
                inQuote = !inQuote;
                continue;
            }
            if (inQuote)
                continue;
            if (ch == QLatin1Char('-')) {
                int e = q;
                while (e < len && s.at(e) == QLatin1Char('-'))
                    ++e;
                const int run = e - q;
                const bool arrow = (e < len && s.at(e) == QLatin1Char('>'));
                const bool prevSpace = (q == r) || (q > 0 && s.at(q - 1).isSpace());
                const bool candidate = (arrow && (prevSpace || run >= 2))
                    || (!arrow && prevSpace && run >= 3);
                if (candidate) {
                    const QString label = stripOuterQuotes(s.mid(r, q - r));
                    if (!label.isEmpty()) {
                        c.pos = e + (arrow ? 1 : 0);
                        QString finalLabel = label;
                        takePipe(finalLabel);
                        setResult(c.pos, arrow, false, false, finalLabel);
                        found = true;
                        break;
                    }
                }
            }
        }
        if (found)
            return true;
        // 兜底：-- 作为无箭头边（如 A -- B）
        c.pos = r;
        QString label;
        takePipe(label);
        setResult(c.pos, false, false, false, label);
        return true;
    }

    if (c0 == QLatin1Char('=')) {
        int r = p;
        while (r < len && s.at(r) == QLatin1Char('='))
            ++r;
        const int n = r - p;
        if (n < 2)
            return false;
        if (r < len && s.at(r) == QLatin1Char('>')) {
            c.pos = r + 1;
            QString label;
            takePipe(label);
            setResult(c.pos, true, false, true, label);
            return true;
        }
        if (n >= 3) {
            c.pos = r;
            QString label;
            takePipe(label);
            setResult(c.pos, false, false, true, label);
            return true;
        }
        if (r < len && s.at(r) == QLatin1Char('|')) {
            c.pos = r;
            QString label;
            takePipe(label);
            setResult(c.pos, false, false, true, label);
            return true;
        }
        bool found = false;
        bool inQuote = false;
        for (int q = r; q < len; ++q) {
            const QChar ch = s.at(q);
            if (ch == QLatin1Char('"') && (q == 0 || s.at(q - 1) != QLatin1Char('\\'))) {
                inQuote = !inQuote;
                continue;
            }
            if (inQuote)
                continue;
            if (ch == QLatin1Char('=')) {
                int e = q;
                while (e < len && s.at(e) == QLatin1Char('='))
                    ++e;
                const int run = e - q;
                const bool arrow = (e < len && s.at(e) == QLatin1Char('>'));
                const bool prevSpace = (q == r) || (q > 0 && s.at(q - 1).isSpace());
                const bool candidate = (arrow && (prevSpace || run >= 2))
                    || (!arrow && prevSpace && run >= 3);
                if (candidate) {
                    const QString label = stripOuterQuotes(s.mid(r, q - r));
                    if (!label.isEmpty()) {
                        c.pos = e + (arrow ? 1 : 0);
                        QString finalLabel = label;
                        takePipe(finalLabel);
                        setResult(c.pos, arrow, false, true, finalLabel);
                        found = true;
                        break;
                    }
                }
            }
        }
        if (found)
            return true;
        c.pos = r;
        QString label;
        takePipe(label);
        setResult(c.pos, false, false, true, label);
        return true;
    }
    return false;
}

void attachNodeToSubgraphs(FlowGraph& g, int nodeIdx)
{
    for (int sgIdx : g.subgraphStack) {
        if (sgIdx >= 0 && sgIdx < g.subgraphs.size() && !g.subgraphs[sgIdx].nodes.contains(nodeIdx))
            g.subgraphs[sgIdx].nodes.append(nodeIdx);
    }
}

int ensureFlowNode(FlowGraph& g, const FlowNodeDef& def)
{
    int index = -1;
    auto it = g.nodeIndex.find(def.id);
    if (it == g.nodeIndex.end()) {
        FlowNode node;
        node.id = def.id;
        node.label = def.explicitLabel ? def.label : def.id;
        if (node.label.isEmpty())
            node.label = def.id;
        node.shape = def.hasShape ? def.shape : FlowShape::Rect;
        node.explicitLabel = def.explicitLabel;
        index = g.nodes.size();
        g.nodes.append(node);
        g.nodeIndex.insert(def.id, index);
    } else {
        index = it.value();
        FlowNode& node = g.nodes[index];
        if (!node.explicitLabel && def.explicitLabel) {
            node.shape = def.shape;
            node.label = def.label.isEmpty() ? def.id : def.label;
            node.explicitLabel = true;
        }
    }
    attachNodeToSubgraphs(g, index);
    return index;
}

QVector<int> parseFlowGroup(FlowCursor& c, FlowGraph& g)
{
    QVector<int> result;
    int guard = 0;
    while (!c.eof() && guard++ < 200) {
        c.skipWs();
        FlowNodeDef def;
        if (!parseFlowNodeRef(c, def))
            break;
        result.append(ensureFlowNode(g, def));
        c.skipWs();
        if (!c.eof() && c.peek() == QLatin1Char('&')) {
            ++c.pos;
            continue;
        }
        break;
    }
    return result;
}

void parseFlowStatement(const QString& stmt, FlowGraph& g)
{
    FlowCursor c(stmt);
    QVector<int> left = parseFlowGroup(c, g);
    if (left.isEmpty())
        return;
    int guard = 0;
    while (!c.eof() && guard++ < 200) {
        c.skipWs();
        if (c.eof())
            break;
        FlowEdgeSpec spec;
        if (!parseFlowEdgeOp(c, spec) || !spec.ok)
            break;
        QVector<int> right = parseFlowGroup(c, g);
        if (right.isEmpty())
            break;
        for (int a : left) {
            for (int b : right) {
                FlowEdge e;
                e.from = a;
                e.to = b;
                e.arrow = spec.arrow;
                e.dashed = spec.dashed;
                e.thick = spec.thick;
                e.label = spec.label;
                g.edges.append(e);
            }
        }
        left = right;
    }
}

void parseFlowSubgraphHeader(const QString& rest, FlowGraph& g)
{
    const QString t = rest.trimmed();
    QString id;
    QString title;
    const int lb = t.indexOf(QLatin1Char('['));
    if (lb > 0 && t.endsWith(QLatin1Char(']'))) {
        id = t.left(lb).trimmed();
        title = stripOuterQuotes(t.mid(lb + 1, t.size() - lb - 2));
    } else {
        // Mermaid 的 subgraph 标题允许直接写完整标题（可含空格）
        title = stripOuterQuotes(t);
        id = title;
    }
    if (id.isEmpty())
        id = QStringLiteral("subgraph%1").arg(g.subgraphs.size());
    if (title.isEmpty())
        title = id;

    FlowSubgraph sg;
    sg.id = id;
    sg.title = title;
    sg.parent = g.subgraphStack.isEmpty() ? -1 : g.subgraphStack.last();
    sg.depth = g.subgraphStack.size();
    const int index = g.subgraphs.size();
    g.subgraphs.append(sg);
    g.subgraphStack.append(index);
}

qreal flowNodeLineHeight(const MermaidStyle& st)
{
    // 使用字体真实行距略放大，替代 1.6*fontSizePx 的粗放行高，避免节点整体被撑高。
    const QFontMetricsF fm(makeFont(st));
    return qMax<qreal>(12.0, fm.lineSpacing() * 1.08);
}

QFont flowEdgeLabelFont(const MermaidStyle& st)
{
    const int edgeSize = qMax(10, qRound(st.fontSizePx * 0.82));
    return makeFont(st, false, false, edgeSize - st.fontSizePx);
}

QPointF clipToFlowShape(FlowShape shape, const QRectF& r, const QPointF& toward)
{
    const QPointF c = r.center();
    const QPointF d = toward - c;
    if (std::fabs(d.x()) < 1e-9 && std::fabs(d.y()) < 1e-9)
        return c;
    if (shape == FlowShape::Diamond) {
        const qreal hw = qMax<qreal>(1e-6, r.width() / 2.0);
        const qreal hh = qMax<qreal>(1e-6, r.height() / 2.0);
        const qreal t = 1.0 / (std::fabs(d.x()) / hw + std::fabs(d.y()) / hh);
        return c + d * t;
    }
    if (shape == FlowShape::Circle || shape == FlowShape::StartCircle
        || shape == FlowShape::EndCircle) {
        const qreal rx = qMax<qreal>(1e-6, r.width() / 2.0);
        const qreal ry = qMax<qreal>(1e-6, r.height() / 2.0);
        const qreal a = (d.x() * d.x()) / (rx * rx) + (d.y() * d.y()) / (ry * ry);
        const qreal t = 1.0 / std::sqrt(qMax<qreal>(a, 1e-12));
        return c + d * t;
    }
    const qreal hw = qMax<qreal>(1e-6, r.width() / 2.0);
    const qreal hh = qMax<qreal>(1e-6, r.height() / 2.0);
    const qreal tx = std::fabs(d.x()) < 1e-9 ? 1e9 : hw / std::fabs(d.x());
    const qreal ty = std::fabs(d.y()) < 1e-9 ? 1e9 : hh / std::fabs(d.y());
    return c + d * qMin(tx, ty);
}

// 计算节点在指定横向位置处的上/下边界 y（菱形/圆形按斜边取真实落点）。
qreal flowPortY(const FlowNode& node, qreal x, bool topSide)
{
    const QRectF r = node.rect;
    if (node.shape == FlowShape::Diamond) {
        const qreal hw = qMax<qreal>(1e-6, r.width() / 2.0);
        const qreal hh = qMax<qreal>(1e-6, r.height() / 2.0);
        const qreal f = 1.0 - qMin<qreal>(1.0, std::fabs(x - r.center().x()) / hw);
        return topSide ? r.center().y() - hh * f : r.center().y() + hh * f;
    }
    if (node.shape == FlowShape::Circle || node.shape == FlowShape::StartCircle
        || node.shape == FlowShape::EndCircle) {
        const qreal rx = qMax<qreal>(1e-6, r.width() / 2.0);
        const qreal ry = qMax<qreal>(1e-6, r.height() / 2.0);
        const qreal nx = qBound<qreal>(-1.0, (x - r.center().x()) / rx, 1.0);
        const qreal f = std::sqrt(qMax<qreal>(0.0, 1.0 - nx * nx));
        return topSide ? r.center().y() - ry * f : r.center().y() + ry * f;
    }
    return topSide ? r.top() : r.bottom();
}

// 计算节点在指定纵向位置处的左/右边界 x（菱形/圆形按斜边取真实落点）。
qreal flowPortX(const FlowNode& node, qreal y, bool leftSide)
{
    const QRectF r = node.rect;
    if (node.shape == FlowShape::Diamond) {
        const qreal hw = qMax<qreal>(1e-6, r.width() / 2.0);
        const qreal hh = qMax<qreal>(1e-6, r.height() / 2.0);
        const qreal f = 1.0 - qMin<qreal>(1.0, std::fabs(y - r.center().y()) / hh);
        return leftSide ? r.center().x() - hw * f : r.center().x() + hw * f;
    }
    if (node.shape == FlowShape::Circle || node.shape == FlowShape::StartCircle
        || node.shape == FlowShape::EndCircle) {
        const qreal rx = qMax<qreal>(1e-6, r.width() / 2.0);
        const qreal ry = qMax<qreal>(1e-6, r.height() / 2.0);
        const qreal ny = qBound<qreal>(-1.0, (y - r.center().y()) / ry, 1.0);
        const qreal f = std::sqrt(qMax<qreal>(0.0, 1.0 - ny * ny));
        return leftSide ? r.center().x() - rx * f : r.center().x() + rx * f;
    }
    return leftSide ? r.left() : r.right();
}

void measureFlowNodes(FlowGraph& g, const MermaidStyle& st)
{
    const QFont font = makeFont(st, false, false, 0);
    const QFontMetricsF fm(font);
    const qreal lineH = flowNodeLineHeight(st);
    // 节点文本软上限 300px；长标识符优先单行（最高约 520px）。
    const qreal maxTextWidth = 300.0;
    const qreal maxAtomWidth = 520.0;
    const qreal pad = 7.5;  // Mermaid flowchart 节点内边距（总 15px）
    for (FlowNode& node : g.nodes) {
        if (node.shape == FlowShape::StartCircle) {
            node.size = QSizeF(18.0, 18.0);
            node.lines.clear();
            node.lineHeight = 0.0;
            continue;
        }
        if (node.shape == FlowShape::EndCircle) {
            node.size = QSizeF(26.0, 26.0);
            node.lines.clear();
            node.lineHeight = 0.0;
            continue;
        }

        const WrappedText wt = wrapText(node.label, font, maxTextWidth, maxAtomWidth);
        node.lines = wt.lines;
        if (node.lines.isEmpty())
            node.lines.append(node.id);
        node.lineHeight = lineH;
        qreal lineW = wt.maxWidth;
        if (wt.lines.isEmpty()) {
            lineW = 0.0;
            for (const QString& line : node.lines)
                lineW = qMax(lineW, fm.horizontalAdvance(line));
        }
        const qreal textH = node.lines.size() * lineH;

        if (node.shape == FlowShape::Diamond) {
            // 菱形按形状拆行：先评估保持显式换行/整行的方案，再遍历候选行宽，
            // 以「内接净空尺寸 + 拆词/孤行惩罚」打分，避免把标识符从中间切断，
            // 同时用高宽比 0.82 + 尺寸上限避免出现支配全图的巨大正方形菱形。
            const qreal ratio = 0.82;
            const qreal padSide = 8.0;
            const qreal padVert = 6.0;
            const qreal hardCap = qMax<qreal>(248.0, 15.5 * st.fontSizePx);
            auto diamondNeed = [&](const QStringList& lines) {
                qreal maxW = 0.0;
                for (const QString& line : lines)
                    maxW = qMax(maxW, fm.horizontalAdvance(line));
                // 以墨迹块高度而非整行框估算，避免多行文本把菱形撑得过大。
                const qreal blockH = (qMax(1, lines.size()) - 1) * lineH
                                     + st.fontSizePx * 1.25;
                return qMax<qreal>(56.0,
                                   maxW + blockH / ratio
                                       + 2.0 * qMax(padSide, padVert / ratio));
            };
            const QString normalized = normalizeBreaks(node.label);
            const QStringList paras = normalized.split(QLatin1Char('\n'));
            auto wrapDiamond = [&](qreal limit, qreal atomW,
                                   QVector<QStringList>* perPara) -> QStringList {
                QStringList all;
                if (perPara)
                    perPara->clear();
                for (const QString& para : paras) {
                    if (para.trimmed().isEmpty()) {
                        if (all.isEmpty() || !all.last().isEmpty())
                            all.append(QString());
                        if (perPara)
                            perPara->append(QStringList());
                        continue;
                    }
                    const WrappedText wt = wrapText(para, font, limit, atomW);
                    all.append(wt.lines);
                    if (perPara)
                        perPara->append(wt.lines);
                }
                while (!all.isEmpty() && all.last().isEmpty())
                    all.removeLast();
                if (all.isEmpty() && !normalized.trimmed().isEmpty())
                    all.append(normalized.trimmed());
                return all;
            };
            auto wrapPenalty = [&](const QVector<QStringList>& perPara) {
                qreal pen = 0.0;
                for (const QStringList& lines : perPara) {
                    if (lines.size() <= 1)
                        continue;
                    for (int i = 0; i + 1 < lines.size(); ++i) {
                        const QString& a = lines.at(i);
                        const QString& b = lines.at(i + 1);
                        if (a.isEmpty() || b.isEmpty())
                            continue;
                        const QChar ca = a.at(a.size() - 1);
                        const QChar cb = b.at(0);
                        const bool tokenA = (ca.isLetterOrNumber() || ca == QLatin1Char('_'))
                                            && !isBreakableWide(ca);
                        const bool tokenB = (cb.isLetterOrNumber() || cb == QLatin1Char('_'))
                                            && !isBreakableWide(cb);
                        // 在 ASCII 标识符/驼峰内部硬断行扣分，保护可读性。
                        if (tokenA && tokenB)
                            pen += 50.0;
                        else if (isBreakableWide(ca) && isBreakableWide(cb))
                            pen += 26.0;
                        // 避免把括号/标点甩到下一行开头。
                        if (cb == QLatin1Char('(') || cb == QLatin1Char(')')
                            || cb == QLatin1Char(',') || cb == QLatin1Char('?')
                            || cb == QLatin1Char('.'))
                            pen += 30.0;
                        if (ca == QLatin1Char('('))
                            pen += 30.0;
                        // 下一行过短（孤行）也轻微扣分。
                        if (fm.horizontalAdvance(b.trimmed()) < 26.0)
                            pen += 18.0;
                    }
                }
                return pen;
            };
            QStringList bestLines;
            bestLines.append(node.id);
            qreal bestScore = 1e18;
            qreal bestNeed = 1e18;
            auto considerWrap = [&](qreal limit, qreal atomW) {
                QVector<QStringList> perPara;
                QStringList lines = wrapDiamond(limit, atomW, &perPara);
                if (lines.isEmpty())
                    lines.append(node.id);
                const qreal need = diamondNeed(lines);
                const qreal score = need + wrapPenalty(perPara);
                if (score + 1e-6 < bestScore) {
                    bestScore = score;
                    bestNeed = need;
                    bestLines = lines;
                }
            };

            // 候选 1：尽量保持显式换行/整行（长行不折断时仍可读性最佳）。
            qreal explicitMax = 0.0;
            for (const QString& para : paras) {
                const QString p = para.trimmed();
                if (!p.isEmpty())
                    explicitMax = qMax(explicitMax, fm.horizontalAdvance(p));
            }
            const qreal singleLimit = qMax<qreal>(explicitMax + 4.0, 8.0);
            considerWrap(singleLimit, qMax<qreal>(singleLimit * 2.5, 520.0));
            // 候选 2：按多个行宽尝试折行，挑选尺寸与断行质量综合最优者。
            const qreal fsScale = qreal(st.fontSizePx) / 16.0;
            static const qreal kDiamondLimits[] = {176.0, 160.0, 144.0,
                                                   128.0, 112.0, 96.0, 80.0};
            for (qreal base : kDiamondLimits) {
                const qreal lim = base * fsScale;
                if (lim >= singleLimit)
                    continue;
                considerWrap(lim, qMax<qreal>(lim * 1.55, 72.0));
            }
            node.lines = bestLines;
            const qreal side = qBound<qreal>(56.0, bestNeed, hardCap);
            node.size = QSizeF(side, side * ratio);
        } else if (node.shape == FlowShape::Circle) {
            const qreal side = qMax<qreal>(44.0, qMax(lineW, textH) + 30.0);
            node.size = QSizeF(side, side);
        } else {
            qreal extraX = 0.0;
            if (node.shape == FlowShape::Asymmetric)
                extraX = 8.0;
            else if (node.shape == FlowShape::Stadium)
                extraX = 6.0;
            const qreal w = qMax<qreal>(30.0, lineW + 2.0 * pad + extraX);
            const qreal h = qMax<qreal>(20.0, textH + 2.0 * pad);
            node.size = QSizeF(w, h);
        }
    }
}

QPainterPath buildFlowNodePath(const QRectF& r, FlowShape shape)
{
    QPainterPath path;
    switch (shape) {
    case FlowShape::Rect: {
        const qreal radius = qMin<qreal>(kRectRadius, qMin(r.width(), r.height()) / 2.0);
        path.addRoundedRect(r, radius, radius);
        break;
    }
    case FlowShape::Rounded:
        path.addRoundedRect(r, qMin<qreal>(9.0, qMin(r.width(), r.height()) / 2.0),
                            qMin<qreal>(9.0, qMin(r.width(), r.height()) / 2.0));
        break;
    case FlowShape::Stadium:
        path.addRoundedRect(r, r.height() / 2.0, r.height() / 2.0);
        break;
    case FlowShape::Diamond: {
        // 微圆角菱形：四顶点用二次曲线倒小圆角，保持判断语义且外接矩形不变。
        const QPointF v[4] = {QPointF(r.center().x(), r.top()),
                              QPointF(r.right(), r.center().y()),
                              QPointF(r.center().x(), r.bottom()),
                              QPointF(r.left(), r.center().y())};
        const qreal edge = std::hypot(r.width() / 2.0, r.height() / 2.0);
        const qreal cut = qMin(kDiamondCorner, edge * 0.25);
        auto toward = [](const QPointF& from, const QPointF& to, qreal dist) {
            const QPointF d = to - from;
            const qreal len = std::hypot(d.x(), d.y());
            if (len < 1e-9)
                return from;
            return from + d * (dist / len);
        };
        QPointF in[4];
        QPointF out[4];
        for (int i = 0; i < 4; ++i) {
            in[i] = toward(v[i], v[(i + 3) % 4], cut);
            out[i] = toward(v[i], v[(i + 1) % 4], cut);
        }
        path.moveTo(out[0]);
        for (int i = 1; i < 4; ++i) {
            path.lineTo(in[i]);
            path.quadTo(v[i], out[i]);
        }
        path.lineTo(in[0]);
        path.quadTo(v[0], out[0]);
        path.closeSubpath();
        break;
    }
    case FlowShape::Circle:
    case FlowShape::StartCircle:
    case FlowShape::EndCircle:
        path.addEllipse(r);
        break;
    case FlowShape::Asymmetric: {
        const qreal notch = qMin<qreal>(12.0, r.width() * 0.22);
        QPolygonF poly;
        poly << QPointF(r.left() + notch, r.top()) << QPointF(r.right(), r.top())
             << QPointF(r.right(), r.bottom()) << QPointF(r.left() + notch, r.bottom())
             << QPointF(r.left(), r.center().y());
        path.addPolygon(poly);
        path.closeSubpath();
        break;
    }
    }
    return path;
}

struct FlowEdgeGeom {
    QPainterPath path;
    QPointF tip;
    QPointF arrowFrom;
    bool hasArrow = true;
    bool dashed = false;
    bool thick = false;
    bool selfEdge = false;
    bool straightAdjacent = false;
    bool hasPreferred = false;
    bool deferLabelPath = false;
    QPointF preferredCenter;
    int fromNode = -1;
    int toNode = -1;
    qreal lineWidth = 2.0;
    qreal targetPortOffset = 0.0;
    LabelBox label;
};

// 无向连通分量，用于把互不相连的子图分别打包、对齐与副轴居中。
struct FlowComponents {
    QVector<int> comp;  // 节点下标 -> 分量号
    int count = 0;
};

FlowComponents findFlowComponents(const FlowGraph& g)
{
    const int n = g.nodes.size();
    FlowComponents out;
    out.comp.fill(-1, n);
    QVector<int> parent(n);
    for (int i = 0; i < n; ++i)
        parent[i] = i;
    auto findRoot = [&](int x) {
        while (parent.at(x) != x) {
            parent[x] = parent.at(parent.at(x));
            x = parent.at(x);
        }
        return x;
    };
    for (const FlowEdge& e : g.edges) {
        if (e.from < 0 || e.to < 0 || e.from >= n || e.to >= n || e.from == e.to)
            continue;
        const int ra = findRoot(e.from);
        const int rb = findRoot(e.to);
        if (ra != rb)
            parent[ra] = rb;
    }
    QHash<int, int> remap;
    for (int i = 0; i < n; ++i) {
        const int root = findRoot(i);
        if (!remap.contains(root))
            remap.insert(root, remap.size());
        out.comp[i] = remap.value(root);
    }
    out.count = remap.size();
    return out;
}

MermaidResult renderFlowGraph(FlowGraph& g, const MermaidStyle& st)
{
    if (g.nodes.isEmpty())
        return failure(QStringLiteral("流程图中没有可渲染的节点"));
    if (g.nodes.size() > 600 || g.edges.size() > 3000)
        return failure(QStringLiteral("流程图规模过大，无法渲染"));

    const MermaidPalette pal = makeMermaidPalette(st);
    if (gAudit.enabled) {
        gAudit.nodeRects.clear();
        gAudit.labelRects.clear();
        gAudit.parallelGroups = 0;
        gAudit.parallelSeparated = 0;
        gAudit.edgeNodeOverlaps = 0;
        gAudit.componentCount = 0;
        gAudit.maxDiamondW = 0.0;
        gAudit.maxDiamondH = 0.0;
        gAudit.diagonalEdges = 0;
        gAudit.straightEdges = 0;
    }
    const QFont font = makeFont(st, false, false, 0);
    const QFont labelFont = flowEdgeLabelFont(st);
    const qreal nodeLineH = flowNodeLineHeight(st);
    measureFlowNodes(g, st);
    const int nodeCount = g.nodes.size();

    const bool vertical = (g.direction == QLatin1String("TD")
                           || g.direction == QLatin1String("TB")
                           || g.direction == QLatin1String("BT"));
    const bool mirrorX = (g.direction == QLatin1String("RL"));
    const bool mirrorY = (g.direction == QLatin1String("BT"));

    QVector<QPair<int, int>> arcs;
    arcs.reserve(g.edges.size());
    for (const FlowEdge& e : g.edges)
        arcs.append(qMakePair(e.from, e.to));
    const LayerInfo li = assignLayers(g.nodes.size(), arcs);
    for (int i = 0; i < g.edges.size(); ++i)
        g.edges[i].back = li.back.at(i);

    int maxLayer = 0;
    for (int l : li.layer)
        maxLayer = qMax(maxLayer, l);
    const int layerCount = maxLayer + 1;
    const qreal crossGap = 50.0;

    QVector<QVector<int>> layerNodes(layerCount);
    for (int i = 0; i < g.nodes.size(); ++i)
        layerNodes[li.layer.at(i)].append(i);
    const FlowComponents comps = findFlowComponents(g);
    if (gAudit.enabled)
        gAudit.componentCount = comps.count;

    QVector<qreal> rankGap(qMax(0, layerCount - 1), 50.0);
    for (int i = 0; i < g.edges.size(); ++i) {
        const FlowEdge& e = g.edges.at(i);
        if (li.back.value(i, false) || e.from == e.to || e.label.trimmed().isEmpty())
            continue;
        const int lf = li.layer.value(e.from, 0);
        const int lt = li.layer.value(e.to, 0);
        if (qAbs(lt - lf) != 1)
            continue;
        const LabelBox lb = makeLabelBox(e.label, labelFont, 180.0, 7.0, 4.0);
        if (!lb.valid)
            continue;
        const int gi = qMin(lf, lt);
        if (gi >= 0 && gi < rankGap.size()) {
            const qreal need = 50.0 + (vertical ? lb.size.height() : lb.size.width());
            rankGap[gi] = qMax(rankGap.at(gi), need);
        }
    }

    // 层内按父节点重心排序，尽量让纵向链路保持列对齐（贴近 dagre）。
    QVector<QVector<int>> predsByNode(g.nodes.size());
    for (int i = 0; i < g.edges.size(); ++i) {
        if (li.back.at(i))
            continue;
        const FlowEdge& e = g.edges.at(i);
        if (e.from != e.to && e.from >= 0 && e.from < g.nodes.size() && e.to >= 0
            && e.to < g.nodes.size())
            predsByNode[e.to].append(e.from);
    }
    QVector<int> nodePos(g.nodes.size(), 0);
    for (int l = 0; l < layerCount; ++l) {
        QVector<int>& list = layerNodes[l];
        if (list.size() > 1) {
            QHash<int, double> bary;
            for (int idx : list) {
                double sum = 0.0;
                int cnt = 0;
                for (int p : predsByNode.at(idx)) {
                    const int pl = li.layer.value(p, l);
                    if (pl < l) {
                        sum += nodePos.value(p, 0);
                        ++cnt;
                    }
                }
                bary.insert(idx, cnt > 0 ? sum / cnt : double(idx));
            }
            std::stable_sort(list.begin(), list.end(), [&](int a, int b) {
                const double ka = bary.value(a);
                const double kb = bary.value(b);
                if (ka + 1e-9 < kb)
                    return true;
                if (kb + 1e-9 < ka)
                    return false;
                return a < b;
            });
        }
        for (int i = 0; i < list.size(); ++i)
            nodePos[list.at(i)] = i;
    }

    if (vertical) {
        QVector<qreal> bandW(layerCount, 0.0);
        QVector<qreal> bandH(layerCount, 0.0);
        for (int l = 0; l < layerCount; ++l) {
            qreal w = 0.0;
            qreal h = 0.0;
            for (int idx : layerNodes.at(l)) {
                w += g.nodes.at(idx).size.width();
                h = qMax(h, g.nodes.at(idx).size.height());
            }
            if (layerNodes.at(l).size() > 1)
                w += crossGap * (layerNodes.at(l).size() - 1);
            bandW[l] = w;
            bandH[l] = h;
        }
        qreal maxBandW = 0.0;
        for (qreal w : bandW)
            maxBandW = qMax(maxBandW, w);
        qreal y = 0.0;
        for (int l = 0; l < layerCount; ++l) {
            qreal x = (maxBandW - bandW.at(l)) / 2.0;
            for (int idx : layerNodes.at(l)) {
                FlowNode& n = g.nodes[idx];
                n.rect = QRectF(x, y + (bandH.at(l) - n.size.height()) / 2.0,
                                n.size.width(), n.size.height());
                x += n.size.width() + crossGap;
            }
            y += bandH.at(l) + (l < layerCount - 1 ? rankGap.at(l) : 0.0);
        }
    } else {
        QVector<qreal> colW(layerCount, 0.0);
        QVector<qreal> colH(layerCount, 0.0);
        for (int l = 0; l < layerCount; ++l) {
            qreal w = 0.0;
            qreal h = 0.0;
            for (int idx : layerNodes.at(l)) {
                w = qMax(w, g.nodes.at(idx).size.width());
                h += g.nodes.at(idx).size.height();
            }
            if (layerNodes.at(l).size() > 1)
                h += crossGap * (layerNodes.at(l).size() - 1);
            colW[l] = w;
            colH[l] = h;
        }
        qreal maxColH = 0.0;
        for (qreal h : colH)
            maxColH = qMax(maxColH, h);
        qreal x = 0.0;
        for (int l = 0; l < layerCount; ++l) {
            qreal y = (maxColH - colH.at(l)) / 2.0;
            for (int idx : layerNodes.at(l)) {
                FlowNode& n = g.nodes[idx];
                n.rect = QRectF(x + (colW.at(l) - n.size.width()) / 2.0, y,
                                n.size.width(), n.size.height());
                y += n.size.height() + crossGap;
            }
            x += colW.at(l) + (l < layerCount - 1 ? rankGap.at(l) : 0.0);
        }
    }

    // 跨层列/行对齐：无向邻居重心迭代 + 保序最小间距（PAVA 保序回归），
    // 让父子链路尽量落在同一列（如 A->B->G->H），同时保留层内顺序与最小间距。
    {
        const bool alongX = vertical;
        auto extentOf = [&](int idx) -> qreal {
            const QSizeF sz = g.nodes.at(idx).size;
            return alongX ? sz.width() : sz.height();
        };
        QVector<QVector<int>> nbrs(g.nodes.size());
        for (const FlowEdge& e : g.edges) {
            if (e.from == e.to || e.from < 0 || e.to < 0 || e.from >= g.nodes.size()
                || e.to >= g.nodes.size())
                continue;
            nbrs[e.from].append(e.to);
            nbrs[e.to].append(e.from);
        }
        for (QVector<int>& v : nbrs) {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
        }
        QVector<qreal> center(g.nodes.size(), 0.0);
        for (int i = 0; i < g.nodes.size(); ++i) {
            const QRectF r = g.nodes.at(i).rect;
            center[i] = alongX ? r.center().x() : r.center().y();
        }
        auto avgNeighbor = [&](int idx) -> qreal {
            qreal sum = 0.0;
            int cnt = 0;
            for (int nb : nbrs.at(idx)) {
                sum += center.at(nb);
                ++cnt;
            }
            return cnt > 0 ? sum / cnt : center.at(idx);
        };
        auto moveNodeCenter = [&](int idx, qreal c) {
            QRectF r = g.nodes.at(idx).rect;
            if (alongX)
                r.moveCenter(QPointF(c, r.center().y()));
            else
                r.moveCenter(QPointF(r.center().x(), c));
            g.nodes[idx].rect = r;
        };
        for (int iter = 0; iter < 16; ++iter) {
            for (int l = 0; l < layerCount; ++l) {
                const QVector<int>& list = layerNodes.at(l);
                const int m = list.size();
                if (m == 0)
                    continue;
                if (m == 1) {
                    const int idx = list.at(0);
                    if (!nbrs.at(idx).isEmpty()) {
                        center[idx] = avgNeighbor(idx);
                        moveNodeCenter(idx, center.at(idx));
                    }
                    continue;
                }
                QVector<qreal> desired(m, 0.0);
                QVector<qreal> offset(m, 0.0);
                qreal acc = 0.0;
                for (int k = 0; k < m; ++k) {
                    const int idx = list.at(k);
                    desired[k] = avgNeighbor(idx);
                    offset[k] = acc;
                    if (k + 1 < m)
                        acc += (extentOf(idx) + extentOf(list.at(k + 1))) / 2.0 + crossGap;
                }
                QVector<qreal> stackMean;
                QVector<int> stackCnt;
                for (int k = 0; k < m; ++k) {
                    qreal mean = desired.at(k) - offset.at(k);
                    int cnt = 1;
                    while (!stackMean.isEmpty() && stackMean.last() > mean) {
                        const qreal pm = stackMean.last();
                        const int pc = stackCnt.last();
                        stackMean.removeLast();
                        stackCnt.removeLast();
                        mean = (pm * pc + mean * cnt) / qreal(pc + cnt);
                        cnt += pc;
                    }
                    stackMean.append(mean);
                    stackCnt.append(cnt);
                }
                int pos = 0;
                for (int bi = 0; bi < stackMean.size(); ++bi) {
                    for (int c = 0; c < stackCnt.at(bi); ++c) {
                        const int k = pos++;
                        center[list.at(k)] = stackMean.at(bi) + offset.at(k);
                    }
                }
                for (int k = 0; k < m; ++k)
                    moveNodeCenter(list.at(k), center.at(list.at(k)));
            }
        }
    }

    // 刚性单链列/行对齐：相邻层仅有一条前向连接的单链节点共享同一中心轴。
    // PAVA 邻域平均会在分叉/汇合层附近让单链节点产生数像素的渐进偏移，
    // 导致相邻层边被画成小 S 弯；这里以分叉节点或多节点层节点为锚点，
    // 将其余单节点层节点对齐到锚点中心轴（多节点层节点保持原位避免同层重叠）。
    {
        const bool alongX = vertical;
        auto sortUnique = [](QVector<int>& v) {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
        };
        const int totalNodes = g.nodes.size();
        QVector<QVector<int>> nextNbrs(totalNodes);
        QVector<QVector<int>> prevNbrs(totalNodes);
        for (const FlowEdge& e : g.edges) {
            if (e.from == e.to || e.from < 0 || e.to < 0 || e.from >= totalNodes
                || e.to >= totalNodes)
                continue;
            const int lf = li.layer.value(e.from, 0);
            const int lt = li.layer.value(e.to, 0);
            if (!e.back && lt == lf + 1) {
                nextNbrs[e.from].append(e.to);
                prevNbrs[e.to].append(e.from);
            }
        }
        for (int i = 0; i < totalNodes; ++i) {
            sortUnique(nextNbrs[i]);
            sortUnique(prevNbrs[i]);
        }
        QVector<QVector<int>> chainAdj(totalNodes);
        for (int u = 0; u < totalNodes; ++u) {
            if (nextNbrs.at(u).size() != 1)
                continue;
            const int v = nextNbrs.at(u).first();
            if (prevNbrs.at(v).size() == 1 && prevNbrs.at(v).first() == u) {
                chainAdj[u].append(v);
                chainAdj[v].append(u);
            }
        }
        // 同层多节点判定必须按连通分量统计，避免另一分量的同层节点把本分量误判为多节点层。
        QVector<QHash<int, int>> layerCompCount(layerCount);
        for (int l = 0; l < layerCount; ++l) {
            for (int idx : layerNodes.at(l)) {
                const int comp = comps.comp.value(idx, -1);
                layerCompCount[l][comp] = layerCompCount.at(l).value(comp, 0) + 1;
            }
        }
        QVector<bool> visited(totalNodes, false);
        for (int start = 0; start < totalNodes; ++start) {
            if (visited.at(start) || chainAdj.at(start).isEmpty())
                continue;
            QVector<int> chain;
            QVector<int> stack;
            stack.append(start);
            visited[start] = true;
            while (!stack.isEmpty()) {
                const int u = stack.takeLast();
                chain.append(u);
                for (int v : chainAdj.at(u)) {
                    if (!visited.at(v)) {
                        visited[v] = true;
                        stack.append(v);
                    }
                }
            }
            if (chain.size() < 2)
                continue;
            QVector<QPair<int, qreal>> anchors;  // (节点下标, 中心坐标)
            QVector<int> movable;
            for (int idx : chain) {
                const int outDegree = nextNbrs.at(idx).size();
                const int l = li.layer.value(idx, 0);
                const int comp = comps.comp.value(idx, -1);
                const bool multiLayer = l >= 0 && l < layerCompCount.size()
                    && layerCompCount.at(l).value(comp, 0) > 1;
                const QRectF r = g.nodes.at(idx).rect;
                const qreal c = alongX ? r.center().x() : r.center().y();
                // 分叉节点（出度>1）与同层多节点保持锚定；纯汇合节点（入度>1）可跟随下游分支对齐，
                // 避免合并点与下游菱形之间的短横段形成小 S 弯。
                if (outDegree > 1 || multiLayer)
                    anchors.append(qMakePair(idx, c));
                else
                    movable.append(idx);
            }
            if (movable.isEmpty())
                continue;
            qreal target = 0.0;
            if (!anchors.isEmpty()) {
                // 多锚点时优先对齐到更下游（主轴层号更大）的锚点，其次选度数更高者；
                // 避免取平均把整条链路拆成两半偏移，产生半截小 S 弯。
                qreal bestCenter = anchors.first().second;
                const int firstAnchor = anchors.first().first;
                int bestLayer = li.layer.value(firstAnchor, 0);
                int bestDeg = nextNbrs.at(firstAnchor).size()
                    + prevNbrs.at(firstAnchor).size();
                for (int i = 1; i < anchors.size(); ++i) {
                    const int idx = anchors.at(i).first;
                    const int l = li.layer.value(idx, 0);
                    const int deg = nextNbrs.at(idx).size() + prevNbrs.at(idx).size();
                    if (l > bestLayer || (l == bestLayer && deg > bestDeg)) {
                        bestCenter = anchors.at(i).second;
                        bestLayer = l;
                        bestDeg = deg;
                    }
                }
                target = bestCenter;
            } else {
                for (int idx : chain) {
                    const QRectF r = g.nodes.at(idx).rect;
                    target += alongX ? r.center().x() : r.center().y();
                }
                target /= qreal(chain.size());
            }
            for (int idx : movable) {
                QRectF r = g.nodes.at(idx).rect;
                if (alongX)
                    r.moveCenter(QPointF(target, r.center().y()));
                else
                    r.moveCenter(QPointF(r.center().x(), target));
                g.nodes[idx].rect = r;
            }
        }
    }

    // 多连通分量：沿副轴并排打包并按主轴居中，消除分量间的错位留白与高度失衡。
    // 单分量图完全跳过，保持既有布局结果不变。
    if (comps.count > 1) {
        QVector<QRectF> cr(comps.count);
        QVector<bool> hasC(comps.count, false);
        for (int i = 0; i < nodeCount; ++i)
            includeRect(cr[comps.comp.at(i)], hasC[comps.comp.at(i)],
                        g.nodes.at(i).rect);
        QVector<int> order;
        for (int c = 0; c < comps.count; ++c)
            if (hasC.at(c))
                order.append(c);
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            const qreal ea = vertical ? cr.at(a).width() : cr.at(a).height();
            const qreal eb = vertical ? cr.at(b).width() : cr.at(b).height();
            if (std::fabs(ea - eb) > 1e-6)
                return ea > eb;
            return a < b;
        });
        const qreal gap = 44.0;
        QVector<QPointF> shifts(comps.count, QPointF(0.0, 0.0));
        qreal cursor = 0.0;
        qreal maxMain = 0.0;
        for (int c : order) {
            if (vertical) {
                shifts[c].rx() = cursor - cr.at(c).left();
                cursor += cr.at(c).width() + gap;
                maxMain = qMax(maxMain, cr.at(c).height());
            } else {
                shifts[c].ry() = cursor - cr.at(c).top();
                cursor += cr.at(c).height() + gap;
                maxMain = qMax(maxMain, cr.at(c).width());
            }
        }
        for (int c : order) {
            if (vertical)
                shifts[c].ry() = (maxMain - cr.at(c).height()) / 2.0 - cr.at(c).top();
            else
                shifts[c].rx() = (maxMain - cr.at(c).width()) / 2.0 - cr.at(c).left();
        }
        for (int i = 0; i < nodeCount; ++i)
            g.nodes[i].rect.translate(shifts.at(comps.comp.at(i)));
    }

    // 方向镜像
    QRectF nodeBox;
    bool hasNodeBox = false;
    for (const FlowNode& n : g.nodes)
        includeRect(nodeBox, hasNodeBox, n.rect);
    if (hasNodeBox) {
        if (mirrorX) {
            const qreal sum = nodeBox.left() + nodeBox.right();
            for (FlowNode& n : g.nodes) {
                const qreal nx = sum - (n.rect.left() + n.rect.width());
                n.rect.moveLeft(nx);
            }
        }
        if (mirrorY) {
            const qreal sum = nodeBox.top() + nodeBox.bottom();
            for (FlowNode& n : g.nodes) {
                const qreal ny = sum - (n.rect.top() + n.rect.height());
                n.rect.moveTop(ny);
            }
        }
    }

    // 各分量在各层的包围盒：多分量并排后层边界不再全局共享，
    // 边路由必须使用所属分量的层边界，避免跨分量错位。
    QVector<QVector<QRectF>> compLayerRect(comps.count);
    QVector<QVector<bool>> compLayerHas(comps.count);
    for (int c = 0; c < comps.count; ++c) {
        compLayerRect[c] = QVector<QRectF>(layerCount);
        compLayerHas[c] = QVector<bool>(layerCount, false);
    }
    for (int i = 0; i < nodeCount; ++i) {
        const int c = comps.comp.value(i, -1);
        const int l = li.layer.value(i, -1);
        if (c < 0 || c >= comps.count || l < 0 || l >= layerCount)
            continue;
        includeRect(compLayerRect[c][l], compLayerHas[c][l], g.nodes.at(i).rect);
    }
    auto layerRectOf = [&](int comp, int layer) -> QRectF {
        if (comp < 0 || comp >= comps.count || layer < 0 || layer >= layerCount
            || !compLayerHas.at(comp).at(layer))
            return QRectF();
        return compLayerRect.at(comp).at(layer);
    };

    auto pairKey = [](int a, int b) -> quint64 {
        // 平行边按有向端点对分组；A->B 与 B->A 属于不同方向，不能互相挤占端口/lane。
        return (quint64(quint32(a)) << 32) | quint64(quint32(b));
    };
    QHash<quint64, int> pairCount;
    for (const FlowEdge& e : g.edges) {
        if (e.from != e.to && e.from >= 0 && e.from < nodeCount && e.to >= 0
            && e.to < nodeCount)
            pairCount[pairKey(e.from, e.to)]++;
    }
    QHash<quint64, int> pairSeen;

    int maxSgDepth = 0;
    for (const FlowSubgraph& sg : g.subgraphs)
        maxSgDepth = qMax(maxSgDepth, sg.depth);
    for (FlowSubgraph& sg : g.subgraphs) {
        QRectF u;
        bool any = false;
        for (int idx : sg.nodes) {
            if (idx >= 0 && idx < g.nodes.size())
                includeRect(u, any, g.nodes.at(idx).rect);
        }
        if (!any) {
            sg.hasRect = false;
            continue;
        }
        const qreal extra = 14.0 + 36.0 * (maxSgDepth - sg.depth);
        const qreal titleH = 24.0;
        sg.rect = QRectF(u.left() - extra, u.top() - extra - titleH,
                         u.width() + 2.0 * extra, u.height() + 2.0 * extra + titleH);
        sg.hasRect = true;
    }

    QRectF baseBounds;
    bool hasBaseBounds = false;
    for (const FlowNode& n : g.nodes)
        includeRect(baseBounds, hasBaseBounds, n.rect);
    for (const FlowSubgraph& sg : g.subgraphs) {
        if (sg.hasRect)
            includeRect(baseBounds, hasBaseBounds, sg.rect);
    }
    QVector<QRectF> compBase(comps.count);
    QVector<bool> compBaseHas(comps.count, false);
    for (int i = 0; i < nodeCount; ++i) {
        const int c = comps.comp.value(i, -1);
        if (c >= 0 && c < comps.count)
            includeRect(compBase[c], compBaseHas[c], g.nodes.at(i).rect);
    }
    auto edgeBaseBounds = [&](int comp) -> QRectF {
        if (comps.count > 1 && comp >= 0 && comp < comps.count
            && compBaseHas.at(comp))
            return compBase.at(comp);
        return baseBounds;
    };

    auto clampX = [](const QRectF& r, qreal off) -> qreal {
        const qreal lim = qMax<qreal>(0.0, r.width() / 2.0 - 10.0);
        return qBound<qreal>(-lim, off, lim);
    };
    auto clampY = [](const QRectF& r, qreal off) -> qreal {
        const qreal lim = qMax<qreal>(0.0, r.height() / 2.0 - 10.0);
        return qBound<qreal>(-lim, off, lim);
    };
    auto isVertexShape = [](FlowShape shape) {
        return shape == FlowShape::Diamond || shape == FlowShape::Circle
            || shape == FlowShape::StartCircle || shape == FlowShape::EndCircle;
    };
    // 带标签的相邻层边：正交折线绕行到标签盒上下（左右）锚点，
    // 让标签位于线段正中且边缘水平/竖直，消除大跨度斜线。
    auto buildLabelPath = [&](FlowEdgeGeom& eg, const QPointF& anchor) {
        const FlowNode& fn = g.nodes.at(eg.fromNode);
        const FlowNode& tn = g.nodes.at(eg.toNode);
        const QRectF sr = fn.rect;
        const QRectF tr = tn.rect;
        const qreal halfW = eg.label.valid ? eg.label.size.width() / 2.0 : 0.0;
        const qreal halfH = eg.label.valid ? eg.label.size.height() / 2.0 : 0.0;
        const qreal stub = 6.0;
        QVector<QPointF> raw;
        if (vertical) {
            const bool targetBelow = tr.center().y() >= sr.center().y();
            // 源端口随标签横向位置偏移（限幅在节点边内），目标端口优先使用入边端口分配。
            const qreal fx = sr.center().x()
                + (isVertexShape(fn.shape) ? 0.0
                                           : clampX(sr, anchor.x() - sr.center().x()));
            qreal tx = tr.center().x();
            if (qAbs(eg.targetPortOffset) > 1e-6)
                tx += eg.targetPortOffset;
            else if (!isVertexShape(tn.shape))
                tx += clampX(tr, anchor.x() - tr.center().x());
            tx = qBound(tr.left() + 6.0, tx, tr.right() - 6.0);
            const qreal nearStartY = targetBelow ? anchor.y() - halfH - stub
                                                 : anchor.y() + halfH + stub;
            const qreal nearEndY = targetBelow ? anchor.y() + halfH + stub
                                               : anchor.y() - halfH - stub;
            const QPointF start(fx, targetBelow ? sr.bottom() : sr.top());
            const QPointF end(tx, flowPortY(tn, tx, targetBelow));
            raw << start << QPointF(fx, nearStartY)
                << QPointF(anchor.x(), nearStartY)
                << QPointF(anchor.x(), nearEndY)
                << QPointF(tx, nearEndY) << end;
        } else {
            const bool targetRight = tr.center().x() >= sr.center().x();
            const qreal fy = sr.center().y()
                + (isVertexShape(fn.shape) ? 0.0
                                           : clampY(sr, anchor.y() - sr.center().y()));
            qreal ty = tr.center().y();
            if (qAbs(eg.targetPortOffset) > 1e-6)
                ty += eg.targetPortOffset;
            else if (!isVertexShape(tn.shape))
                ty += clampY(tr, anchor.y() - tr.center().y());
            ty = qBound(tr.top() + 6.0, ty, tr.bottom() - 6.0);
            const qreal nearStartX = targetRight ? anchor.x() - halfW - stub
                                                 : anchor.x() + halfW + stub;
            const qreal nearEndX = targetRight ? anchor.x() + halfW + stub
                                               : anchor.x() - halfW - stub;
            const QPointF start(targetRight ? sr.right() : sr.left(), fy);
            const QPointF end(flowPortX(tn, ty, targetRight), ty);
            raw << start << QPointF(nearStartX, fy)
                << QPointF(nearStartX, anchor.y())
                << QPointF(nearEndX, anchor.y())
                << QPointF(nearEndX, ty) << end;
        }
        QVector<QPointF> poly = prunePolyline(raw);
        if (poly.size() < 2)
            poly = raw;
        eg.path = roundedPolylinePath(poly, 6.0);
        eg.arrowFrom = poly.size() >= 2 ? poly.at(poly.size() - 2) : raw.first();
        eg.tip = poly.last();
    };

    // 入边端口分配：多条边汇入同一节点时在目标边界居中均匀错开落点，避免箭头重合。
    // 菱形/圆形端口间距上限 26px，矩形类上限 40px，并按目标边宽自动收敛。
    QVector<qreal> targetPortOffset(g.edges.size(), 0.0);
    {
        QHash<int, QVector<int>> incoming;
        for (int ei = 0; ei < g.edges.size(); ++ei) {
            const FlowEdge& e = g.edges.at(ei);
            if (e.from == e.to || e.from < 0 || e.to < 0 || e.from >= nodeCount
                || e.to >= nodeCount)
                continue;
            // 回边从目标侧边进出，不占用顶部/底部入边端口；单入边因此保持中心落点。
            const int lf = li.layer.value(e.from, 0);
            const int lt = li.layer.value(e.to, 0);
            if (e.back || lt <= lf)
                continue;
            incoming[e.to].append(ei);
        }
        for (auto it = incoming.constBegin(); it != incoming.constEnd(); ++it) {
            const QVector<int>& list = it.value();
            if (list.size() <= 1)
                continue;
            const FlowNode& tn = g.nodes.at(it.key());
            const QRectF nr = tn.rect;
            const qreal lim = qMax<qreal>(
                0.0, (vertical ? nr.width() : nr.height()) / 2.0 - 12.0);
            if (lim <= 0.5)
                continue;
            QVector<int> order = list;
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                const int la = li.layer.value(g.edges.at(a).from, 0);
                const int lb = li.layer.value(g.edges.at(b).from, 0);
                if (la != lb)
                    return la < lb;
                const QPointF ca = g.nodes.at(g.edges.at(a).from).rect.center();
                const QPointF cb = g.nodes.at(g.edges.at(b).from).rect.center();
                const qreal ka = vertical ? ca.x() : ca.y();
                const qreal kb = vertical ? cb.x() : cb.y();
                if (std::fabs(ka - kb) > 1e-6)
                    return ka < kb;
                return a < b;
            });
            const qreal maxSpacing = isVertexShape(tn.shape) ? 26.0 : 40.0;
            const qreal spacing = qMin<qreal>(
                maxSpacing, (2.0 * lim) / qreal(qMax(1, int(order.size()) - 1)));
            for (int k = 0; k < order.size(); ++k)
                targetPortOffset[order.at(k)] = (k - (order.size() - 1) / 2.0) * spacing;
        }
    }

    QVector<FlowEdgeGeom> geoms;
    geoms.reserve(g.edges.size());
    int lane = 0;
    int spanLaneLeft = 0;
    int spanLaneRight = 0;
    int spanLaneTop = 0;
    int spanLaneBottom = 0;
    for (int ei = 0; ei < g.edges.size(); ++ei) {
        const FlowEdge& e = g.edges.at(ei);
        FlowEdgeGeom eg;
        eg.dashed = e.dashed;
        eg.thick = e.thick;
        eg.hasArrow = e.arrow;
        eg.lineWidth = e.thick ? kThickEdgeWidth : kEdgeWidth;
        eg.targetPortOffset = targetPortOffset.value(ei, 0.0);

        const int from = e.from;
        const int to = e.to;
        if (from < 0 || from >= g.nodes.size() || to < 0 || to >= g.nodes.size())
            continue;
        const QRectF sr = g.nodes.at(from).rect;
        const QRectF tr = g.nodes.at(to).rect;
        const bool selfEdge = (from == to);
        eg.fromNode = from;
        eg.toNode = to;
        eg.selfEdge = selfEdge;
        if (!e.label.trimmed().isEmpty())
            eg.label = makeLabelBox(e.label, labelFont, 180.0, 7.0, 4.0);

        qreal parOffset = 0.0;
        int parIdx = 0;
        int parTotal = 1;
        if (!selfEdge) {
            const quint64 key = pairKey(from, to);
            parTotal = pairCount.value(key, 1);
            parIdx = pairSeen[key]++;
            if (parTotal > 1)
                parOffset = (parIdx - (parTotal - 1) / 2.0) * 26.0;
        }

        const int layerFrom = li.layer.value(from, 0);
        const int layerTo = li.layer.value(to, 0);
        const int edgeComp = comps.comp.value(from, 0);
        const bool isBack = !selfEdge && (e.back || layerTo <= layerFrom);
        const bool spanning = !selfEdge && !isBack && qAbs(layerTo - layerFrom) >= 2;

        if (selfEdge) {
            if (vertical) {
                const qreal off = 34.0 + lane * 16.0;
                const qreal sy = sr.center().y() - 8.0;
                const qreal ey = sr.center().y() + 8.0;
                const QPointF p0(sr.right(), sy);
                const QPointF p3(sr.right(), ey);
                const QPointF c1(sr.right() + off, sy - 16.0);
                const QPointF c2(sr.right() + off, ey + 16.0);
                eg.path.moveTo(p0);
                eg.path.cubicTo(c1, c2, p3);
                eg.arrowFrom = c2;
                eg.tip = p3;
            } else {
                const qreal off = 34.0 + lane * 16.0;
                const qreal sx = sr.center().x() - 8.0;
                const qreal ex = sr.center().x() + 8.0;
                const QPointF p0(sx, sr.top());
                const QPointF p3(ex, sr.top());
                const QPointF c1(sx - 16.0, sr.top() - off);
                const QPointF c2(ex + 16.0, sr.top() - off);
                eg.path.moveTo(p0);
                eg.path.cubicTo(c1, c2, p3);
                eg.arrowFrom = c2;
                eg.tip = p3;
            }
            ++lane;
            if (eg.label.valid) {
                const QPointF mid = eg.path.pointAtPercent(0.5);
                if (vertical) {
                    eg.preferredCenter = QPointF(mid.x() + 6.0 + eg.label.size.width() / 2.0,
                                                 mid.y());
                } else {
                    eg.preferredCenter = QPointF(mid.x(),
                                                 mid.y() - 6.0 - eg.label.size.height() / 2.0);
                }
                eg.hasPreferred = true;
            }
        } else if (isBack) {
            const qreal off = 28.0 + lane * 16.0;
            const QRectF eBase = edgeBaseBounds(edgeComp);
            const qreal eBaseRight = hasBaseBounds ? eBase.right() : 0.0;
            const qreal eBaseBottom = hasBaseBounds ? eBase.bottom() : 0.0;
            const qreal eBaseLeft = hasBaseBounds ? eBase.left() : 0.0;
            const qreal eBaseTop = hasBaseBounds ? eBase.top() : 0.0;
            auto pathHits = [&](const QPainterPath& path) {
                int hits = 0;
                for (int k = 1; k < 20; ++k) {
                    const QPointF pt = path.pointAtPercent(k / 20.0);
                    for (int ni = 0; ni < nodeCount; ++ni) {
                        if (ni == from || ni == to)
                            continue;
                        if (g.nodes.at(ni).rect.adjusted(1.0, 1.0, -1.0, -1.0).contains(pt)) {
                            ++hits;
                            break;
                        }
                    }
                }
                return hits;
            };
            QPainterPath pathA;
            QPainterPath pathB;
            QPointF fromA;
            QPointF tipA;
            QPointF fromB;
            QPointF tipB;
            if (vertical) {
                const qreal sy = sr.center().y() + clampY(sr, parOffset);
                const qreal ty = tr.center().y() + clampY(tr, parOffset);
                const QPointF p0a(sr.right(), sy);
                const QPointF p3a(tr.right(), ty);
                const QPointF c1a(eBaseRight + off, sy);
                const QPointF c2a(eBaseRight + off, ty);
                pathA.moveTo(p0a);
                pathA.cubicTo(c1a, c2a, p3a);
                fromA = c2a;
                tipA = p3a;

                const QPointF p0b(sr.left(), sy);
                const QPointF p3b(tr.left(), ty);
                const QPointF c1b(eBaseLeft - off, sy);
                const QPointF c2b(eBaseLeft - off, ty);
                pathB.moveTo(p0b);
                pathB.cubicTo(c1b, c2b, p3b);
                fromB = c2b;
                tipB = p3b;
            } else {
                const qreal sx = sr.center().x() + clampX(sr, parOffset);
                const qreal tx = tr.center().x() + clampX(tr, parOffset);
                const QPointF p0a(sx, sr.bottom());
                const QPointF p3a(tx, tr.bottom());
                const QPointF c1a(sx, eBaseBottom + off);
                const QPointF c2a(tx, eBaseBottom + off);
                pathA.moveTo(p0a);
                pathA.cubicTo(c1a, c2a, p3a);
                fromA = c2a;
                tipA = p3a;

                const QPointF p0b(sx, sr.top());
                const QPointF p3b(tx, tr.top());
                const QPointF c1b(sx, eBaseTop - off);
                const QPointF c2b(tx, eBaseTop - off);
                pathB.moveTo(p0b);
                pathB.cubicTo(c1b, c2b, p3b);
                fromB = c2b;
                tipB = p3b;
            }
            if (pathHits(pathB) < pathHits(pathA)) {
                eg.path = pathB;
                eg.arrowFrom = fromB;
                eg.tip = tipB;
            } else {
                eg.path = pathA;
                eg.arrowFrom = fromA;
                eg.tip = tipA;
            }
            ++lane;
        } else if (spanning) {
            const QRectF lrFrom = layerRectOf(edgeComp, layerFrom);
            const QRectF lrTo = layerRectOf(edgeComp, layerTo);
            QVector<QPointF> direct;
            bool targetPositive = false;
            if (vertical) {
                const bool targetBelow = tr.center().y() >= sr.center().y();
                targetPositive = targetBelow;
                const qreal yOut = (targetBelow
                    ? (lrFrom.isValid() ? lrFrom.bottom() : sr.bottom())
                    : (lrFrom.isValid() ? lrFrom.top() : sr.top()))
                    + (targetBelow ? 22.0 : -22.0);
                const QPointF start(sr.center().x(), targetBelow ? sr.bottom() : sr.top());
                const FlowNode& tnode = g.nodes.at(to);
                qreal tx = tr.center().x() + targetPortOffset.value(ei, 0.0);
                tx = qBound(tr.left() + 6.0, tx, tr.right() - 6.0);
                const QPointF end(tx, flowPortY(tnode, tx, targetBelow));
                direct << start << QPointF(sr.center().x(), yOut)
                       << QPointF(tx, yOut) << end;
            } else {
                const bool targetRight = tr.center().x() >= sr.center().x();
                targetPositive = targetRight;
                const qreal xOut = (targetRight
                    ? (lrFrom.isValid() ? lrFrom.right() : sr.right())
                    : (lrFrom.isValid() ? lrFrom.left() : sr.left()))
                    + (targetRight ? 22.0 : -22.0);
                const QPointF start(targetRight ? sr.right() : sr.left(), sr.center().y());
                const FlowNode& tnode = g.nodes.at(to);
                qreal ty = tr.center().y() + targetPortOffset.value(ei, 0.0);
                ty = qBound(tr.top() + 6.0, ty, tr.bottom() - 6.0);
                const QPointF end(flowPortX(tnode, ty, targetRight), ty);
                direct << start << QPointF(xOut, sr.center().y())
                       << QPointF(xOut, ty) << end;
            }
            QVector<QPointF> directPoly = prunePolyline(direct);
            if (directPoly.size() < 2)
                directPoly = direct;
            bool clear = true;
            for (int k = 0; k + 1 < directPoly.size() && clear; ++k) {
                for (int ni = 0; ni < nodeCount; ++ni) {
                    if (ni == from || ni == to)
                        continue;
                    if (segmentHitsRect(directPoly.at(k), directPoly.at(k + 1),
                                        g.nodes.at(ni).rect)) {
                        clear = false;
                        break;
                    }
                }
            }
            auto applyDirect = [&]() {
                eg.path = roundedPolylinePath(directPoly, 8.0);
                eg.arrowFrom = directPoly.at(directPoly.size() - 2);
                eg.tip = directPoly.last();
            };
            if (clear) {
                applyDirect();
            } else {
                const int l0 = qMin(layerFrom, layerTo) + 1;
                const int l1 = qMax(layerFrom, layerTo) - 1;
                QRectF obs;
                bool hasObs = false;
                // 只统计同一连通分量在中间层占据的节点，避免其他分量拉宽绕行通道。
                for (int l = l0; l <= l1; ++l) {
                    for (int idx : layerNodes.at(l)) {
                        if (comps.comp.value(idx, -1) != edgeComp)
                            continue;
                        includeRect(obs, hasObs, g.nodes.at(idx).rect);
                    }
                }
                if (!hasObs) {
                    applyDirect();
                } else if (vertical) {
                    const bool targetBelow = targetPositive;
                    const bool useRight = (sr.center().x() + tr.center().x()) / 2.0
                                          >= obs.center().x();
                    int sideIdx = 0;
                    qreal channelX = 0.0;
                    if (useRight) {
                        sideIdx = spanLaneRight++;
                        channelX = obs.right() + 24.0 + sideIdx * 16.0;
                    } else {
                        sideIdx = spanLaneLeft++;
                        channelX = obs.left() - 24.0 - sideIdx * 16.0;
                    }
                    const FlowShape fromShape = g.nodes.at(from).shape;
                    const FlowShape toShape = g.nodes.at(to).shape;
                    const qreal sx = sr.center().x()
                        + (isVertexShape(fromShape) ? 0.0 : clampX(sr, parOffset));
                    const FlowNode& tnode = g.nodes.at(to);
                    qreal portOff = targetPortOffset.value(ei, 0.0);
                    if (qAbs(portOff) < 1e-6 && !isVertexShape(toShape)) {
                        const qreal anchorOff = qMax<qreal>(
                            0.0, qMin<qreal>(tr.width() / 2.0 - 12.0, 18.0 + sideIdx * 14.0));
                        portOff = clampX(tr, parOffset) + (useRight ? anchorOff : -anchorOff);
                    }
                    const qreal tx = qBound(tr.left() + 6.0, tr.center().x() + portOff,
                                            tr.right() - 6.0);
                    const qreal yOut = (targetBelow
                        ? (lrFrom.isValid() ? lrFrom.bottom() : sr.bottom())
                        : (lrFrom.isValid() ? lrFrom.top() : sr.top()))
                        + (targetBelow ? 22.0 : -22.0);
                    const qreal yIn = (targetBelow
                        ? (lrTo.isValid() ? lrTo.top() : tr.top())
                        : (lrTo.isValid() ? lrTo.bottom() : tr.bottom()))
                        + (targetBelow ? -22.0 : 22.0);
                    const QPointF start(sx, targetBelow ? sr.bottom() : sr.top());
                    const QPointF end(tx, flowPortY(tnode, tx, targetBelow));
                    QVector<QPointF> raw;
                    raw << start << QPointF(sx, yOut) << QPointF(channelX, yOut)
                        << QPointF(channelX, yIn) << QPointF(tx, yIn) << end;
                    QVector<QPointF> poly = prunePolyline(raw);
                    if (poly.size() < 2)
                        poly = raw;
                    eg.path = roundedPolylinePath(poly, 8.0);
                    eg.arrowFrom = poly.size() >= 2 ? poly.at(poly.size() - 2)
                                                    : raw.first();
                    eg.tip = poly.last();
                } else {
                    const bool targetRight = targetPositive;
                    const bool useBottom = (sr.center().y() + tr.center().y()) / 2.0
                                           >= obs.center().y();
                    int sideIdx = 0;
                    qreal channelY = 0.0;
                    if (useBottom) {
                        sideIdx = spanLaneBottom++;
                        channelY = obs.bottom() + 24.0 + sideIdx * 16.0;
                    } else {
                        sideIdx = spanLaneTop++;
                        channelY = obs.top() - 24.0 - sideIdx * 16.0;
                    }
                    const FlowShape fromShape = g.nodes.at(from).shape;
                    const FlowShape toShape = g.nodes.at(to).shape;
                    const qreal sy = sr.center().y()
                        + (isVertexShape(fromShape) ? 0.0 : clampY(sr, parOffset));
                    const FlowNode& tnode = g.nodes.at(to);
                    qreal portOff = targetPortOffset.value(ei, 0.0);
                    if (qAbs(portOff) < 1e-6 && !isVertexShape(toShape)) {
                        const qreal anchorOff = qMax<qreal>(
                            0.0, qMin<qreal>(tr.height() / 2.0 - 12.0, 18.0 + sideIdx * 14.0));
                        portOff = clampY(tr, parOffset) + (useBottom ? anchorOff : -anchorOff);
                    }
                    const qreal ty = qBound(tr.top() + 6.0, tr.center().y() + portOff,
                                            tr.bottom() - 6.0);
                    const qreal xOut = (targetRight
                        ? (lrFrom.isValid() ? lrFrom.right() : sr.right())
                        : (lrFrom.isValid() ? lrFrom.left() : sr.left()))
                        + (targetRight ? 22.0 : -22.0);
                    const qreal xIn = (targetRight
                        ? (lrTo.isValid() ? lrTo.left() : tr.left())
                        : (lrTo.isValid() ? lrTo.right() : tr.right()))
                        + (targetRight ? -22.0 : 22.0);
                    const QPointF start(targetRight ? sr.right() : sr.left(), sy);
                    const QPointF end(flowPortX(tnode, ty, targetRight), ty);
                    QVector<QPointF> raw;
                    raw << start << QPointF(xOut, sy) << QPointF(xOut, channelY)
                        << QPointF(xIn, channelY) << QPointF(xIn, ty) << end;
                    QVector<QPointF> poly = prunePolyline(raw);
                    if (poly.size() < 2)
                        poly = raw;
                    eg.path = roundedPolylinePath(poly, 8.0);
                    eg.arrowFrom = poly.size() >= 2 ? poly.at(poly.size() - 2)
                                                    : raw.first();
                    eg.tip = poly.last();
                }
            }
        } else {
            // 相邻层：圆角正交折线（源/目标端口垂直进出，层间间隙水平过渡）
            const QRectF lrFrom = layerRectOf(edgeComp, layerFrom);
            const QRectF lrTo = layerRectOf(edgeComp, layerTo);
            if (vertical) {
                const bool targetBelow = tr.center().y() >= sr.center().y();
                const qreal boundaryFrom = targetBelow
                    ? (lrFrom.isValid() ? lrFrom.bottom() : sr.bottom())
                    : (lrFrom.isValid() ? lrFrom.top() : sr.top());
                const qreal boundaryTo = targetBelow
                    ? (lrTo.isValid() ? lrTo.top() : tr.top())
                    : (lrTo.isValid() ? lrTo.bottom() : tr.bottom());
                const qreal midGapY = (boundaryFrom + boundaryTo) / 2.0;
                if (eg.label.valid) {
                    qreal prefX = tr.center().x();
                    if (parTotal > 1)
                        prefX += (parIdx - (parTotal - 1) / 2.0)
                            * (eg.label.size.width() + 12.0);
                    else
                        prefX += eg.targetPortOffset;
                    eg.preferredCenter = QPointF(prefX, midGapY);
                    eg.hasPreferred = true;
                    eg.deferLabelPath = true;
                    buildLabelPath(eg, eg.preferredCenter);
                } else {
                    const qreal railOff = qMin<qreal>(
                        22.0, qAbs(boundaryTo - boundaryFrom) * 0.5);
                    const qreal gapY = targetBelow ? boundaryFrom + railOff
                                                   : boundaryFrom - railOff;
                    const FlowNode& fnode = g.nodes.at(from);
                    const FlowNode& tnode = g.nodes.at(to);
                    const FlowShape fromShape = fnode.shape;
                    const FlowShape toShape = tnode.shape;
                    const qreal sx = sr.center().x()
                        + (isVertexShape(fromShape) ? 0.0 : clampX(sr, parOffset));
                    qreal portOff = targetPortOffset.value(ei, 0.0);
                    if (qAbs(portOff) < 1e-6 && parTotal > 1)
                        portOff = clampX(tr, parOffset);
                    const qreal tx = qBound(tr.left() + 6.0, tr.center().x() + portOff,
                                            tr.right() - 6.0);
                    const bool singlePort = (parTotal == 1 && qAbs(eg.targetPortOffset) < 1e-6);
                    const bool fromVertex = isVertexShape(fromShape);
                    const bool toVertex = isVertexShape(toShape);
                    const qreal centerDx = tr.center().x() - sx;
                    // 相邻层单边且横向偏差在阈值内：直接画垂直直线，避免小 S 弯；
                    // 箭头落点对准目标边界中心（矩形/菱形），源端保持在边界上。
                    qreal lineX = 0.0;
                    bool straight = false;
                    if (singlePort) {
                        if (!fromVertex && !toVertex && qAbs(centerDx) <= 12.0) {
                            lineX = tr.center().x();
                            straight = true;
                        } else if (toVertex && !fromVertex
                                   && qAbs(tr.center().x() - sx) <= 12.0) {
                            lineX = tr.center().x();
                            straight = true;
                        } else if (fromVertex && !toVertex
                                   && qAbs(tr.center().x() - sr.center().x()) <= 12.0) {
                            lineX = sr.center().x();
                            straight = true;
                        } else if (fromVertex && toVertex
                                   && qAbs(tr.center().x() - sr.center().x()) <= 1.0) {
                            lineX = tr.center().x();
                            straight = true;
                        }
                    }
                    QPointF start;
                    QPointF end;
                    if (straight) {
                        start = QPointF(lineX, flowPortY(fnode, lineX, !targetBelow));
                        end = QPointF(lineX, flowPortY(tnode, lineX, targetBelow));
                        eg.path.moveTo(start);
                        eg.path.lineTo(end);
                        eg.arrowFrom = start;
                        eg.tip = end;
                        eg.straightAdjacent = true;
                    } else {
                        start = QPointF(sx, targetBelow ? sr.bottom() : sr.top());
                        end = QPointF(tx, flowPortY(tnode, tx, targetBelow));
                        QVector<QPointF> raw;
                        raw << start << QPointF(sx, gapY) << QPointF(tx, gapY) << end;
                        QVector<QPointF> poly = prunePolyline(raw);
                        if (poly.size() < 2)
                            poly = raw;
                        // 确需横向偏移时用大圆角平滑折线，避免短横段形成急促小 S 弯。
                        eg.path = roundedPolylinePath(poly, 12.0);
                        eg.arrowFrom = poly.size() >= 2 ? poly.at(poly.size() - 2) : start;
                        eg.tip = end;
                    }
                }
            } else {
                const bool targetRight = tr.center().x() >= sr.center().x();
                const qreal boundaryFrom = targetRight
                    ? (lrFrom.isValid() ? lrFrom.right() : sr.right())
                    : (lrFrom.isValid() ? lrFrom.left() : sr.left());
                const qreal boundaryTo = targetRight
                    ? (lrTo.isValid() ? lrTo.left() : tr.left())
                    : (lrTo.isValid() ? lrTo.right() : tr.right());
                const qreal midGapX = (boundaryFrom + boundaryTo) / 2.0;
                if (eg.label.valid) {
                    qreal prefY = tr.center().y();
                    if (parTotal > 1)
                        prefY += (parIdx - (parTotal - 1) / 2.0)
                            * (eg.label.size.height() + 10.0);
                    else
                        prefY += eg.targetPortOffset;
                    eg.preferredCenter = QPointF(midGapX, prefY);
                    eg.hasPreferred = true;
                    eg.deferLabelPath = true;
                    buildLabelPath(eg, eg.preferredCenter);
                } else {
                    const qreal railOff = qMin<qreal>(
                        22.0, qAbs(boundaryTo - boundaryFrom) * 0.5);
                    const qreal gapX = targetRight ? boundaryFrom + railOff
                                                   : boundaryFrom - railOff;
                    const FlowNode& fnode = g.nodes.at(from);
                    const FlowNode& tnode = g.nodes.at(to);
                    const FlowShape fromShape = fnode.shape;
                    const FlowShape toShape = tnode.shape;
                    const qreal sy = sr.center().y()
                        + (isVertexShape(fromShape) ? 0.0 : clampY(sr, parOffset));
                    qreal portOff = targetPortOffset.value(ei, 0.0);
                    if (qAbs(portOff) < 1e-6 && parTotal > 1)
                        portOff = clampY(tr, parOffset);
                    const qreal ty = qBound(tr.top() + 6.0, tr.center().y() + portOff,
                                            tr.bottom() - 6.0);
                    const bool singlePort = (parTotal == 1 && qAbs(eg.targetPortOffset) < 1e-6);
                    const bool fromVertex = isVertexShape(fromShape);
                    const bool toVertex = isVertexShape(toShape);
                    const qreal centerDy = tr.center().y() - sy;
                    qreal lineY = 0.0;
                    bool straight = false;
                    if (singlePort) {
                        if (!fromVertex && !toVertex && qAbs(centerDy) <= 12.0) {
                            lineY = tr.center().y();
                            straight = true;
                        } else if (toVertex && !fromVertex
                                   && qAbs(tr.center().y() - sy) <= 12.0) {
                            lineY = tr.center().y();
                            straight = true;
                        } else if (fromVertex && !toVertex
                                   && qAbs(tr.center().y() - sr.center().y()) <= 12.0) {
                            lineY = sr.center().y();
                            straight = true;
                        } else if (fromVertex && toVertex
                                   && qAbs(tr.center().y() - sr.center().y()) <= 1.0) {
                            lineY = tr.center().y();
                            straight = true;
                        }
                    }
                    QPointF start;
                    QPointF end;
                    if (straight) {
                        start = QPointF(flowPortX(fnode, lineY, !targetRight), lineY);
                        end = QPointF(flowPortX(tnode, lineY, targetRight), lineY);
                        eg.path.moveTo(start);
                        eg.path.lineTo(end);
                        eg.arrowFrom = start;
                        eg.tip = end;
                        eg.straightAdjacent = true;
                    } else {
                        start = QPointF(targetRight ? sr.right() : sr.left(), sy);
                        end = QPointF(flowPortX(tnode, ty, targetRight), ty);
                        QVector<QPointF> raw;
                        raw << start << QPointF(gapX, sy) << QPointF(gapX, ty) << end;
                        QVector<QPointF> poly = prunePolyline(raw);
                        if (poly.size() < 2)
                            poly = raw;
                        // 确需横向偏移时用大圆角平滑折线，避免短横段形成急促小 S 弯。
                        eg.path = roundedPolylinePath(poly, 12.0);
                        eg.arrowFrom = poly.size() >= 2 ? poly.at(poly.size() - 2) : start;
                        eg.tip = end;
                    }
                }
            }
        }
        geoms.append(eg);
    }

    QVector<QRectF> nodeRects;
    nodeRects.reserve(nodeCount);
    for (const FlowNode& n : g.nodes)
        nodeRects.append(n.rect);
    QVector<EdgeLabelTarget> labelTargets;
    for (FlowEdgeGeom& eg : geoms) {
        if (!eg.label.valid)
            continue;
        EdgeLabelTarget target;
        target.path = &eg.path;
        target.label = &eg.label;
        target.hasPreferred = eg.hasPreferred;
        target.preferredCenter = eg.preferredCenter;
        labelTargets.append(target);
    }
    if (!labelTargets.isEmpty())
        placeEdgeLabels(labelTargets, nodeRects);
    for (FlowEdgeGeom& eg : geoms) {
        if (eg.deferLabelPath && eg.label.valid)
            buildLabelPath(eg, eg.label.rect.center());
    }

    if (gAudit.enabled) {
        gAudit.nodeRects = nodeRects;
        for (const FlowEdgeGeom& eg : geoms) {
            if (eg.label.valid)
                gAudit.labelRects.append(eg.label.rect);
        }
        int edgeNodeHits = 0;
        for (const FlowEdgeGeom& eg : geoms) {
            bool hit = false;
            for (int k = 1; k < 20 && !hit; ++k) {
                const QPointF pt = eg.path.pointAtPercent(k / 20.0);
                for (int ni = 0; ni < nodeCount; ++ni) {
                    if (ni == eg.fromNode || ni == eg.toNode)
                        continue;
                    if (g.nodes.at(ni).rect.adjusted(1.0, 1.0, -1.0, -1.0).contains(pt)) {
                        hit = true;
                        break;
                    }
                }
            }
            if (hit)
                ++edgeNodeHits;
        }
        gAudit.edgeNodeOverlaps = edgeNodeHits;

        QHash<quint64, QVector<int>> parallelGeoms;
        for (int gi = 0; gi < geoms.size(); ++gi) {
            const FlowEdgeGeom& eg = geoms.at(gi);
            if (eg.fromNode >= 0 && eg.toNode >= 0 && eg.fromNode != eg.toNode)
                parallelGeoms[pairKey(eg.fromNode, eg.toNode)].append(gi);
        }
        int groups = 0;
        int separated = 0;
        for (auto it = parallelGeoms.constBegin(); it != parallelGeoms.constEnd(); ++it) {
            const QVector<int>& vec = it.value();
            if (vec.size() <= 1)
                continue;
            ++groups;
            bool clean = true;
            for (int a = 0; a < vec.size() && clean; ++a) {
                const LabelBox& la = geoms.at(vec.at(a)).label;
                if (!la.valid)
                    continue;
                for (int b = a + 1; b < vec.size(); ++b) {
                    const LabelBox& lb = geoms.at(vec.at(b)).label;
                    if (lb.valid && rectOverlapArea(la.rect, lb.rect) > 0.0) {
                        clean = false;
                        break;
                    }
                }
            }
            if (clean)
                ++separated;
        }
        gAudit.parallelGroups = groups;
        gAudit.parallelSeparated = separated;

        qreal maxDiamondW = 0.0;
        qreal maxDiamondH = 0.0;
        for (const FlowNode& n : g.nodes) {
            if (n.shape != FlowShape::Diamond)
                continue;
            maxDiamondW = qMax(maxDiamondW, n.rect.width());
            maxDiamondH = qMax(maxDiamondH, n.rect.height());
        }
        gAudit.maxDiamondW = maxDiamondW;
        gAudit.maxDiamondH = maxDiamondH;

        // 统计包含明显斜线直线段的边（圆角用曲线，不计入）；正交路由应为 0。
        int diagEdges = 0;
        for (const FlowEdgeGeom& eg : geoms) {
            bool diag = false;
            QPointF prev;
            bool hasPrev = false;
            for (int k = 0; k < eg.path.elementCount() && !diag; ++k) {
                const QPainterPath::Element el = eg.path.elementAt(k);
                const QPointF cur(el.x, el.y);
                if (el.type == QPainterPath::LineToElement && hasPrev) {
                    const qreal dx = qAbs(cur.x() - prev.x());
                    const qreal dy = qAbs(cur.y() - prev.y());
                    if (qMin(dx, dy) > 4.0)
                        diag = true;
                }
                prev = cur;
                hasPrev = true;
            }
            if (diag)
                ++diagEdges;
        }
        gAudit.diagonalEdges = diagEdges;
        int straightEdges = 0;
        for (const FlowEdgeGeom& eg : geoms) {
            if (eg.straightAdjacent)
                ++straightEdges;
        }
        gAudit.straightEdges = straightEdges;
    }

    QRectF bounds = baseBounds;
    bool hasBounds = hasBaseBounds;
    for (const FlowEdgeGeom& eg : geoms) {
        includeRect(bounds, hasBounds, eg.path.controlPointRect());
        if (eg.label.valid)
            includeRect(bounds, hasBounds, eg.label.rect);
    }
    if (!hasBounds)
        return failure(QStringLiteral("流程图布局失败"));

    const qreal margin = 28.0;
    const qreal logicalW = qCeil(bounds.width() + 2.0 * margin);
    const qreal logicalH = qCeil(bounds.height() + 2.0 * margin);
    const qreal dx = margin - bounds.left();
    const qreal dy = margin - bounds.top();

    const QFont titleFont = makeFont(st, true, false, 0);

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        p.translate(dx, dy);

        // 子图背景框（先画，不遮挡节点和边）
        QVector<int> sgOrder;
        for (int i = 0; i < g.subgraphs.size(); ++i)
            sgOrder.append(i);
        std::sort(sgOrder.begin(), sgOrder.end(), [&](int a, int b) {
            if (g.subgraphs.at(a).depth != g.subgraphs.at(b).depth)
                return g.subgraphs.at(a).depth < g.subgraphs.at(b).depth;
            return a < b;
        });
        for (int idx : sgOrder) {
            const FlowSubgraph& sg = g.subgraphs.at(idx);
            if (!sg.hasRect)
                continue;
            p.save();
            p.setBrush(pal.subgraphFill);
            p.setPen(mermaidLinePen(pal.subgraphBorder, 1.0, true));
            p.drawRoundedRect(sg.rect, kSubgraphRadius, kSubgraphRadius);
            if (!sg.title.isEmpty()) {
                const QFontMetricsF tfm(titleFont);
                const QString title = tfm.elidedText(sg.title, Qt::ElideRight,
                                                     qMax<qreal>(20.0, sg.rect.width() - 24.0));
                p.setFont(titleFont);
                p.setPen(pal.subgraphTitle);
                p.drawText(QPointF(sg.rect.left() + 12.0,
                                   sg.rect.top() + 7.0 + tfm.ascent()), title);
            }
            p.restore();
        }

        // 边
        for (const FlowEdgeGeom& eg : geoms) {
            p.save();
            QPen pen = mermaidLinePen(pal.line, eg.lineWidth, eg.dashed);
            pen.setCapStyle(Qt::FlatCap);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawPath(eg.path);
            p.restore();
            if (eg.hasArrow)
                drawFilledArrow(p, eg.tip, eg.arrowFrom, pal.arrow, kArrowSize);
        }

        // 节点
        const bool withShadow = nodeCount <= 300;
        for (const FlowNode& n : g.nodes) {
            const QRectF r = n.rect;
            if (n.shape == FlowShape::StartCircle) {
                p.save();
                p.setPen(Qt::NoPen);
                p.setBrush(pal.line);
                p.drawEllipse(r);
                p.restore();
                continue;
            }
            if (n.shape == FlowShape::EndCircle) {
                p.save();
                p.setBrush(pal.background);
                p.setPen(QPen(pal.line, 1.5));
                p.drawEllipse(r);
                const qreal inset = r.width() * 0.28;
                p.setPen(Qt::NoPen);
                p.setBrush(pal.line);
                p.drawEllipse(r.adjusted(inset, inset, -inset, -inset));
                p.restore();
                continue;
            }
            const QPainterPath path = buildFlowNodePath(r, n.shape);
            if (withShadow)
                drawSoftShadow(p, path, pal.dark);
            const bool diamond = (n.shape == FlowShape::Diamond);
            const QColor fill = diamond ? pal.diamondFill : pal.nodeFill;
            const QColor border = diamond ? pal.diamondBorder : pal.nodeBorder;
            const QColor ink = diamond ? pal.diamondText : pal.text;
            p.save();
            p.setBrush(fill);
            p.setPen(QPen(border, kNodeBorderWidth));
            p.drawPath(path);
            p.restore();
            if (!n.lines.isEmpty()) {
                QRectF textRect = r;
                if (n.shape == FlowShape::Asymmetric)
                    textRect.adjust(5.0, 0.0, 0.0, 0.0);
                drawTextLines(p, textRect, n.lines, font, ink, Qt::AlignHCenter,
                              nodeLineH);
            }
        }

        // 边标签
        for (const FlowEdgeGeom& eg : geoms) {
            if (eg.label.valid)
                drawLabelBox(p, eg.label, labelFont, pal);
        }
    });
}

// ---------------------------------------------------------------------------
// 状态图（复用流程图布局与绘制）
// ---------------------------------------------------------------------------

MermaidResult renderStateDiagram(const QStringList& lines, int headerIndex,
                                 const MermaidStyle& st)
{
    FlowGraph g;
    g.direction = QStringLiteral("TD");

    auto addPseudo = [&](const QString& id, FlowShape shape) -> int {
        auto it = g.nodeIndex.find(id);
        if (it != g.nodeIndex.end())
            return it.value();
        FlowNode node;
        node.id = id;
        node.label = QString();
        node.shape = shape;
        node.explicitLabel = true;
        const int idx = g.nodes.size();
        g.nodes.append(node);
        g.nodeIndex.insert(id, idx);
        return idx;
    };

    auto getState = [&](const QString& rawRef, bool asTarget) -> int {
        const QString ref = rawRef.trimmed();
        if (ref == QLatin1String("[*]")) {
            if (asTarget)
                return addPseudo(QStringLiteral("__qingmo_end__"), FlowShape::EndCircle);
            return addPseudo(QStringLiteral("__qingmo_start__"), FlowShape::StartCircle);
        }
        FlowNodeDef def;
        def.id = ref;
        def.label = ref;
        def.hasShape = true;
        def.shape = FlowShape::Rounded;
        def.explicitLabel = false;
        return ensureFlowNode(g, def);
    };

    auto ensureNamedState = [&](const QString& rawId, const QString& rawLabel,
                                bool hasLabel) -> void {
        QString id = rawId.trimmed();
        if (id.isEmpty())
            return;
        FlowNodeDef def;
        def.id = id;
        def.hasShape = true;
        def.shape = FlowShape::Rounded;
        if (hasLabel) {
            def.explicitLabel = true;
            def.label = rawLabel.trimmed().isEmpty() ? id : rawLabel.trimmed();
        } else {
            def.explicitLabel = false;
            def.label = id;
        }
        ensureFlowNode(g, def);
    };

    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 5000)
            return failure(QStringLiteral("状态图语句过多，无法渲染"));
        QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty())
            continue;
        if (t.startsWith(QStringLiteral("%%")))
            continue;
        if (isFlowKeyword(t, QStringLiteral("direction"))) {
            const QStringList toks = t.split(QRegularExpression(QStringLiteral("\\s+")),
                                             Qt::SkipEmptyParts);
            if (toks.size() > 1) {
                const QString dir = toks.at(1).toUpper();
                if (dir == QLatin1String("TD") || dir == QLatin1String("TB")
                    || dir == QLatin1String("LR") || dir == QLatin1String("RL")
                    || dir == QLatin1String("BT"))
                    g.direction = dir;
            }
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("note")) || isFlowKeyword(t, QStringLiteral("end"))) {
            if (t.compare(QStringLiteral("end note"), Qt::CaseInsensitive) == 0
                || isFlowKeyword(t, QStringLiteral("note"))
                || t.compare(QStringLiteral("end"), Qt::CaseInsensitive) == 0)
                continue;
        }
        if (t == QLatin1String("}") || t == QLatin1String("{"))
            continue;
        if (isFlowKeyword(t, QStringLiteral("classDef"))
            || isFlowKeyword(t, QStringLiteral("class"))
            || isFlowKeyword(t, QStringLiteral("style"))
            || isFlowKeyword(t, QStringLiteral("linkStyle"))
            || isFlowKeyword(t, QStringLiteral("click"))
            || isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr")))
            continue;

        if (isFlowKeyword(t, QStringLiteral("state"))) {
            QString rest = t.mid(5).trimmed();
            if (rest.isEmpty())
                continue;
            if (rest.startsWith(QLatin1Char('"'))) {
                int close = -1;
                for (int i = 1; i < rest.size(); ++i) {
                    if (rest.at(i) == QLatin1Char('"') && rest.at(i - 1) != QLatin1Char('\\')) {
                        close = i;
                        break;
                    }
                }
                if (close > 0) {
                    const QString desc = rest.mid(1, close - 1);
                    QString after = rest.mid(close + 1).trimmed();
                    if (after.endsWith(QLatin1Char('{')))
                        after.chop(1);
                    after = after.trimmed();
                    QString id;
                    if (after.startsWith(QStringLiteral("as "), Qt::CaseInsensitive))
                        id = after.mid(3).trimmed();
                    if (id.endsWith(QLatin1Char('{')))
                        id = id.left(id.size() - 1).trimmed();
                    if (id.isEmpty())
                        id = desc;
                    else {
                        const int sp = id.indexOf(QRegularExpression(QStringLiteral("\\s")));
                        if (sp > 0)
                            id = id.left(sp);
                    }
                    ensureNamedState(id, desc, true);
                    continue;
                }
            }
            const int asPos = rest.indexOf(QStringLiteral(" as "), 0, Qt::CaseInsensitive);
            if (asPos > 0) {
                const QString id = rest.left(asPos).trimmed();
                const QString desc = stripOuterQuotes(rest.mid(asPos + 4).trimmed());
                ensureNamedState(id, desc, true);
                continue;
            }
            if (rest.endsWith(QLatin1Char('{')))
                rest.chop(1);
            const int colon = rest.indexOf(QLatin1Char(':'));
            if (colon >= 0)
                rest = rest.left(colon).trimmed();
            const int sp = rest.indexOf(QRegularExpression(QStringLiteral("\\s")));
            if (sp > 0)
                rest = rest.left(sp);
            rest = stripOuterQuotes(rest);
            ensureNamedState(rest, rest, false);
            continue;
        }

        QString transitionPart = t;
        QString label;
        const int colon = transitionPart.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            label = stripOuterQuotes(transitionPart.mid(colon + 1).trimmed());
            transitionPart = transitionPart.left(colon).trimmed();
        }
        int arrowPos = transitionPart.indexOf(QStringLiteral("-->"));
        int arrowLen = 3;
        if (arrowPos < 0) {
            arrowPos = transitionPart.indexOf(QStringLiteral("->"));
            arrowLen = 2;
        }
        if (arrowPos < 0)
            continue;
        const QString left = transitionPart.left(arrowPos).trimmed();
        const QString right = transitionPart.mid(arrowPos + arrowLen).trimmed();
        if (left.isEmpty() || right.isEmpty())
            continue;
        const int from = getState(left, false);
        const int to = getState(right, true);
        FlowEdge e;
        e.from = from;
        e.to = to;
        e.arrow = true;
        e.label = label;
        g.edges.append(e);
    }

    if (g.nodes.isEmpty())
        return failure(QStringLiteral("状态图中没有可渲染的状态"));
    return renderFlowGraph(g, st);
}

// ---------------------------------------------------------------------------
// 类图
// ---------------------------------------------------------------------------

enum class ClassMarker {
    None,
    Arrow,
    HollowTriangle,
    FilledDiamond,
    HollowDiamond
};

struct ClassInfo {
    QString id;
    QStringList annotations;
    QStringList attributes;
    QStringList methods;

    QStringList titleLines;
    QStringList annotationLines;
    QStringList attrLines;
    QStringList methodLines;
    qreal lineHeight = 0.0;
    qreal headerBottom = 0.0;
    qreal attrTop = 0.0;
    qreal attrBottom = 0.0;
    qreal methodTop = 0.0;
    qreal methodBottom = 0.0;
    QSizeF size;
    QRectF rect;
};

struct ClassRelation {
    int from = -1;
    int to = -1;
    bool dashed = false;
    ClassMarker startMarker = ClassMarker::None;
    ClassMarker endMarker = ClassMarker::None;
    bool back = false;
    QString label;
};

struct ClassGraph {
    QVector<ClassInfo> classes;
    QHash<QString, int> index;
    QVector<ClassRelation> relations;
};

int ensureClassNode(ClassGraph& g, const QString& rawName)
{
    QString name = rawName.trimmed();
    if (name.startsWith(QLatin1Char('"')))
        name = stripOuterQuotes(name);
    if (name.isEmpty())
        return -1;
    auto it = g.index.find(name);
    if (it != g.index.end())
        return it.value();
    ClassInfo info;
    info.id = name;
    const int idx = g.classes.size();
    g.classes.append(info);
    g.index.insert(name, idx);
    return idx;
}

void addClassBodyLine(ClassGraph& g, int cls, const QString& rawLine)
{
    if (cls < 0 || cls >= g.classes.size())
        return;
    QString line = rawLine.trimmed();
    if (line.isEmpty())
        return;
    if (line.startsWith(QLatin1Char('{')))
        line = line.mid(1).trimmed();
    if (line.endsWith(QLatin1Char('}')))
        line.chop(1);
    line = line.trimmed();
    if (line.isEmpty())
        return;
    if (line.startsWith(QStringLiteral("<<")) && line.endsWith(QStringLiteral(">>"))) {
        g.classes[cls].annotations.append(line);
    } else if (line.contains(QLatin1Char('('))) {
        g.classes[cls].methods.append(line);
    } else {
        g.classes[cls].attributes.append(line);
    }
}

void addClassBodyContent(ClassGraph& g, int cls, const QString& content)
{
    QString c = content;
    c.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    const QStringList parts = c.split(QLatin1Char('\n'));
    for (const QString& part : parts)
        addClassBodyLine(g, cls, part);
}

bool parseClassRelationLine(const QString& line, QString& leftName, QString& rightName,
                            bool& dashed, ClassMarker& startMarker,
                            ClassMarker& endMarker, QString& label)
{
    struct OpDef {
        const char* text;
        bool dashed;
        ClassMarker start;
        ClassMarker end;
    };
    static const OpDef ops[] = {
        {"<|--", false, ClassMarker::HollowTriangle, ClassMarker::None},
        {"--|>", false, ClassMarker::None, ClassMarker::HollowTriangle},
        {"<|..", true, ClassMarker::HollowTriangle, ClassMarker::None},
        {"..|>", true, ClassMarker::None, ClassMarker::HollowTriangle},
        {"*--", false, ClassMarker::FilledDiamond, ClassMarker::None},
        {"--*", false, ClassMarker::None, ClassMarker::FilledDiamond},
        {"o--", false, ClassMarker::HollowDiamond, ClassMarker::None},
        {"--o", false, ClassMarker::None, ClassMarker::HollowDiamond},
        {"<--", false, ClassMarker::Arrow, ClassMarker::None},
        {"-->", false, ClassMarker::None, ClassMarker::Arrow},
        {"<..", true, ClassMarker::Arrow, ClassMarker::None},
        {"..>", true, ClassMarker::None, ClassMarker::Arrow},
        {"--", false, ClassMarker::None, ClassMarker::None},
        {"..", true, ClassMarker::None, ClassMarker::None}
    };

    int p = 0;
    while (p < line.size() && line.at(p).isSpace())
        ++p;
    QString left;
    while (p < line.size()) {
        const QChar ch = line.at(p);
        if (ch.isSpace() || ch == QLatin1Char('<') || ch == QLatin1Char('>')
            || ch == QLatin1Char('-') || ch == QLatin1Char('.') || ch == QLatin1Char('*')
            || ch == QLatin1Char(':') || ch == QLatin1Char('{') || ch == QLatin1Char('}')
            || ch == QLatin1Char('"') || ch == QLatin1Char('[') || ch == QLatin1Char(']'))
            break;
        left.append(ch);
        ++p;
    }
    if (left.isEmpty())
        return false;
    while (p < line.size() && line.at(p).isSpace())
        ++p;
    const OpDef* matched = nullptr;
    for (const OpDef& op : ops) {
        if (startsWithAt(line, p, op.text)) {
            matched = &op;
            break;
        }
    }
    if (!matched)
        return false;
    p += int(qstrlen(matched->text));
    while (p < line.size() && line.at(p).isSpace())
        ++p;

    QString right;
    while (p < line.size()) {
        const QChar ch = line.at(p);
        if (ch.isSpace() || ch == QLatin1Char(':') || ch == QLatin1Char('<')
            || ch == QLatin1Char('>') || ch == QLatin1Char('-') || ch == QLatin1Char('.')
            || ch == QLatin1Char('*') || ch == QLatin1Char('{') || ch == QLatin1Char('}'))
            break;
        right.append(ch);
        ++p;
    }
    if (right.isEmpty())
        return false;
    QString lbl;
    while (p < line.size() && line.at(p).isSpace())
        ++p;
    if (p < line.size() && line.at(p) == QLatin1Char(':'))
        lbl = stripOuterQuotes(line.mid(p + 1).trimmed());

    leftName = stripOuterQuotes(left);
    rightName = stripOuterQuotes(right);
    dashed = matched->dashed;
    startMarker = matched->start;
    endMarker = matched->end;
    label = lbl;
    return true;
}

void measureClassNodes(ClassGraph& g, const MermaidStyle& st)
{
    const QFont titleFont = makeFont(st, true, false, 0);
    const QFont annotFont = makeFont(st, false, true, 0);
    const QFont memberFont = makeFont(st, false, false, 0);
    const QFontMetricsF titleFm(titleFont);
    const QFontMetricsF annotFm(annotFont);
    const QFontMetricsF memberFm(memberFont);
    const qreal maxTextW = 260.0;

    for (ClassInfo& cls : g.classes) {
        const WrappedText titleWt = wrapText(cls.id, titleFont, maxTextW, 420.0);
        cls.titleLines = titleWt.lines;
        if (cls.titleLines.isEmpty())
            cls.titleLines.append(cls.id);

        cls.annotationLines.clear();
        qreal annotationW = 0.0;
        for (const QString& ann : cls.annotations) {
            const WrappedText wt = wrapText(ann, annotFont, maxTextW, 420.0);
            for (const QString& line : wt.lines) {
                cls.annotationLines.append(line);
                annotationW = qMax(annotationW, annotFm.horizontalAdvance(line));
            }
        }

        cls.attrLines.clear();
        qreal attrW = 0.0;
        for (const QString& attr : cls.attributes) {
            const WrappedText wt = wrapText(attr, memberFont, maxTextW, 420.0);
            for (const QString& line : wt.lines) {
                cls.attrLines.append(line);
                attrW = qMax(attrW, memberFm.horizontalAdvance(line));
            }
        }

        cls.methodLines.clear();
        qreal methodW = 0.0;
        for (const QString& method : cls.methods) {
            const WrappedText wt = wrapText(method, memberFont, maxTextW, 420.0);
            for (const QString& line : wt.lines) {
                cls.methodLines.append(line);
                methodW = qMax(methodW, memberFm.horizontalAdvance(line));
            }
        }

        const qreal lh = memberFm.lineSpacing();
        cls.lineHeight = lh;
        const qreal titleW = titleFm.horizontalAdvance(cls.id);
        qreal maxW = qMax(titleW, titleWt.maxWidth);
        maxW = qMax(maxW, annotationW);
        maxW = qMax(maxW, attrW);
        maxW = qMax(maxW, methodW);
        const qreal boxW = qMax<qreal>(120.0, maxW + 24.0);

        const qreal padTop = 8.0;
        const qreal titleH = cls.titleLines.size() * lh;
        const qreal annotH = cls.annotationLines.size() * lh;
        const qreal headerBottom = padTop + titleH + annotH + 8.0;
        const qreal attrH = cls.attrLines.isEmpty() ? 0.0 : (6.0 + cls.attrLines.size() * lh + 6.0);
        const qreal methodH = cls.methodLines.isEmpty() ? 0.0 : (6.0 + cls.methodLines.size() * lh + 6.0);
        const bool both = !cls.attrLines.isEmpty() && !cls.methodLines.isEmpty();
        cls.headerBottom = headerBottom;
        cls.attrTop = headerBottom;
        cls.attrBottom = headerBottom + attrH;
        cls.methodTop = cls.attrBottom + (both ? 1.0 : 0.0);
        cls.methodBottom = cls.methodTop + methodH;
        qreal totalH = cls.headerBottom;
        if (!cls.attrLines.isEmpty())
            totalH = cls.attrBottom;
        if (!cls.methodLines.isEmpty())
            totalH = cls.methodBottom;
        cls.size = QSizeF(boxW, totalH);
    }
}

void drawClassMarker(QPainter& p, const QPointF& tip, const QPointF& dirIn,
                     ClassMarker kind, const QColor& lineColor, const QColor& bgColor)
{
    if (kind == ClassMarker::None)
        return;
    QPointF dir = dirIn;
    if (!normalizeDir(dir))
        return;
    const QPointF perp(-dir.y(), dir.x());
    if (kind == ClassMarker::Arrow) {
        const qreal size = 12.0;
        const QPointF base = tip - dir * size;
        QPolygonF poly;
        poly << tip << (base + perp * size * 0.45) << (base - perp * size * 0.45);
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(lineColor);
        p.drawPolygon(poly);
        p.restore();
        return;
    }
    if (kind == ClassMarker::HollowTriangle) {
        const qreal size = 15.0;
        const QPointF base = tip - dir * size;
        QPolygonF poly;
        poly << tip << (base + perp * size * 0.52) << (base - perp * size * 0.52);
        p.save();
        p.setBrush(bgColor);
        p.setPen(QPen(lineColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolygon(poly);
        p.restore();
        return;
    }
    if (kind == ClassMarker::FilledDiamond || kind == ClassMarker::HollowDiamond) {
        const qreal len = 16.0;
        const qreal halfW = 5.5;
        const QPointF farTip = tip - dir * len;
        const QPointF mid = tip - dir * (len / 2.0);
        QPolygonF poly;
        poly << tip << (mid + perp * halfW) << farTip << (mid - perp * halfW);
        p.save();
        if (kind == ClassMarker::FilledDiamond) {
            p.setPen(Qt::NoPen);
            p.setBrush(lineColor);
        } else {
            p.setBrush(bgColor);
            p.setPen(QPen(lineColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        }
        p.drawPolygon(poly);
        p.restore();
    }
}

struct ClassEdgeGeom {
    QPainterPath path;
    QPointF startTip;
    QPointF startDir;
    QPointF endTip;
    QPointF endDir;
    ClassMarker startMarker = ClassMarker::None;
    ClassMarker endMarker = ClassMarker::None;
    bool dashed = false;
    bool hasPreferred = false;
    QPointF preferredCenter;
    LabelBox label;
};

MermaidResult renderClassGraph(ClassGraph& g, const MermaidStyle& st)
{
    if (g.classes.isEmpty())
        return failure(QStringLiteral("类图中没有可渲染的类"));
    if (g.classes.size() > 300 || g.relations.size() > 1200)
        return failure(QStringLiteral("类图规模过大，无法渲染"));

    const MermaidPalette pal = makeMermaidPalette(st);
    if (gAudit.enabled) {
        gAudit.nodeRects.clear();
        gAudit.labelRects.clear();
        gAudit.parallelGroups = 0;
        gAudit.parallelSeparated = 0;
        gAudit.edgeNodeOverlaps = 0;
    }
    const QFont font = makeFont(st, false, false, 0);
    const QFont titleFont = makeFont(st, true, false, 0);
    const QFont annotFont = makeFont(st, false, true, 0);
    measureClassNodes(g, st);

    QVector<QPair<int, int>> arcs;
    arcs.reserve(g.relations.size());
    for (const ClassRelation& r : g.relations)
        arcs.append(qMakePair(r.from, r.to));
    const LayerInfo li = assignLayers(g.classes.size(), arcs);
    for (int i = 0; i < g.relations.size(); ++i)
        g.relations[i].back = li.back.at(i);

    int maxLayer = 0;
    for (int l : li.layer)
        maxLayer = qMax(maxLayer, l);
    const int layerCount = maxLayer + 1;
    QVector<QVector<int>> layerNodes(layerCount);
    for (int i = 0; i < g.classes.size(); ++i)
        layerNodes[li.layer.at(i)].append(i);

    const qreal hGap = 56.0;
    const qreal vGap = 84.0;
    QVector<qreal> bandW(layerCount, 0.0);
    QVector<qreal> bandH(layerCount, 0.0);
    for (int l = 0; l < layerCount; ++l) {
        qreal w = 0.0;
        qreal h = 0.0;
        for (int idx : layerNodes.at(l)) {
            w += g.classes.at(idx).size.width();
            h = qMax(h, g.classes.at(idx).size.height());
        }
        if (layerNodes.at(l).size() > 1)
            w += hGap * (layerNodes.at(l).size() - 1);
        bandW[l] = w;
        bandH[l] = h;
    }
    qreal maxBandW = 0.0;
    for (qreal w : bandW)
        maxBandW = qMax(maxBandW, w);
    qreal y = 0.0;
    for (int l = 0; l < layerCount; ++l) {
        qreal x = (maxBandW - bandW.at(l)) / 2.0;
        for (int idx : layerNodes.at(l)) {
            ClassInfo& c = g.classes[idx];
            c.rect = QRectF(x, y + (bandH.at(l) - c.size.height()) / 2.0,
                            c.size.width(), c.size.height());
            x += c.size.width() + hGap;
        }
        y += bandH.at(l) + vGap;
    }

    QVector<qreal> layerTop(layerCount, 0.0);
    QVector<qreal> layerBottom(layerCount, 0.0);
    QVector<qreal> layerLeft(layerCount, 0.0);
    QVector<qreal> layerRight(layerCount, 0.0);
    for (int l = 0; l < layerCount; ++l) {
        bool anyLayer = false;
        qreal top = 0.0;
        qreal bottom = 0.0;
        qreal left = 0.0;
        qreal right = 0.0;
        for (int idx : layerNodes.at(l)) {
            const QRectF r = g.classes.at(idx).rect;
            if (!anyLayer) {
                top = r.top();
                bottom = r.bottom();
                left = r.left();
                right = r.right();
                anyLayer = true;
            } else {
                top = qMin(top, r.top());
                bottom = qMax(bottom, r.bottom());
                left = qMin(left, r.left());
                right = qMax(right, r.right());
            }
        }
        layerTop[l] = top;
        layerBottom[l] = bottom;
        layerLeft[l] = left;
        layerRight[l] = right;
    }

    QRectF baseBounds;
    bool hasBaseBounds = false;
    for (const ClassInfo& c : g.classes)
        includeRect(baseBounds, hasBaseBounds, c.rect);
    const qreal baseRight = hasBaseBounds ? baseBounds.right() : 0.0;

    QVector<ClassEdgeGeom> geoms;
    geoms.reserve(g.relations.size());
    int lane = 0;
    int spanLaneLeft = 0;
    int spanLaneRight = 0;
    for (const ClassRelation& rel : g.relations) {
        if (rel.from < 0 || rel.from >= g.classes.size() || rel.to < 0
            || rel.to >= g.classes.size())
            continue;
        const QRectF sr = g.classes.at(rel.from).rect;
        const QRectF tr = g.classes.at(rel.to).rect;
        const bool selfEdge = (rel.from == rel.to);
        ClassEdgeGeom eg;
        eg.startMarker = rel.startMarker;
        eg.endMarker = rel.endMarker;
        eg.dashed = rel.dashed;

        if (rel.from == rel.to) {
            const qreal off = 34.0 + lane * 14.0;
            const qreal sy = sr.center().y() - 8.0;
            const qreal ey = sr.center().y() + 8.0;
            const QPointF p0(sr.right(), sy);
            const QPointF p3(sr.right(), ey);
            const QPointF c1(sr.right() + off, sy - 16.0);
            const QPointF c2(sr.right() + off, ey + 16.0);
            eg.path.moveTo(p0);
            eg.path.cubicTo(c1, c2, p3);
            eg.startTip = p0;
            eg.endTip = p3;
            eg.startDir = p0 - c1;
            eg.endDir = p3 - c2;
            normalizeDir(eg.startDir);
            normalizeDir(eg.endDir);
            ++lane;
        } else if (rel.back || li.layer.value(rel.to, 0) <= li.layer.value(rel.from, 0)) {
            const qreal off = 28.0 + lane * 14.0;
            const qreal cx = baseRight + off;
            const QPointF p0(sr.right(), sr.center().y());
            const QPointF p3(tr.right(), tr.center().y());
            const QPointF c1(cx, p0.y());
            const QPointF c2(cx, p3.y());
            eg.path.moveTo(p0);
            eg.path.cubicTo(c1, c2, p3);
            eg.startTip = p0;
            eg.endTip = p3;
            eg.startDir = p0 - c1;
            eg.endDir = p3 - c2;
            normalizeDir(eg.startDir);
            normalizeDir(eg.endDir);
            ++lane;
        } else if (li.layer.value(rel.to, 0) - li.layer.value(rel.from, 0) >= 2) {
            // 跨多层的类关系绕中间类框走局部侧通道，避免穿过中间类框
            const int lf = li.layer.value(rel.from, 0);
            const int lt = li.layer.value(rel.to, 0);
            QRectF obs;
            bool hasObs = false;
            for (int l = lf + 1; l < lt; ++l) {
                for (int idx : layerNodes.at(l))
                    includeRect(obs, hasObs, g.classes.at(idx).rect);
            }
            const bool targetBelow = tr.center().y() >= sr.center().y();
            if (hasObs) {
                qreal channelX = 0.0;
                const qreal avgX = (sr.center().x() + tr.center().x()) / 2.0;
                if (avgX >= obs.center().x()) {
                    channelX = obs.right() + 26.0 + spanLaneRight * 16.0;
                    ++spanLaneRight;
                } else {
                    channelX = obs.left() - 26.0 - spanLaneLeft * 16.0;
                    ++spanLaneLeft;
                }
                const qreal yOut = targetBelow ? layerBottom.value(lf) + vGap * 0.5
                                               : layerTop.value(lf) - vGap * 0.5;
                const qreal yIn = targetBelow ? layerTop.value(lt) - vGap * 0.5
                                              : layerBottom.value(lt) + vGap * 0.5;
                const QPointF p0(sr.center().x(), targetBelow ? sr.bottom() : sr.top());
                const QPointF p1(p0.x(), yOut);
                const QPointF p2(channelX, yOut);
                const QPointF p3(channelX, yIn);
                const QPointF p4(tr.center().x(), yIn);
                const QPointF p5(tr.center().x(), targetBelow ? tr.top() : tr.bottom());
                QVector<QPointF> pts;
                pts << p0 << p1 << p2 << p3 << p4 << p5;
                eg.path = roundedPolylinePath(pts, 8.0);
                eg.startTip = p0;
                eg.endTip = p5;
                eg.startDir = p0 - p1;
                eg.endDir = p5 - p4;
                normalizeDir(eg.startDir);
                normalizeDir(eg.endDir);
            } else {
                QPointF p0;
                QPointF p3;
                if (tr.center().y() >= sr.center().y()) {
                    p0 = QPointF(sr.center().x(), sr.bottom());
                    p3 = QPointF(tr.center().x(), tr.top());
                } else {
                    p0 = QPointF(sr.center().x(), sr.top());
                    p3 = QPointF(tr.center().x(), tr.bottom());
                }
                const qreal dyv = p3.y() - p0.y();
                const QPointF c1(p0.x(), p0.y() + dyv * 0.45);
                const QPointF c2(p3.x(), p3.y() - dyv * 0.45);
                eg.path.moveTo(p0);
                eg.path.cubicTo(c1, c2, p3);
                eg.startTip = p0;
                eg.endTip = p3;
                eg.startDir = p0 - c1;
                eg.endDir = p3 - c2;
                normalizeDir(eg.startDir);
                normalizeDir(eg.endDir);
            }
        } else {
            QPointF p0;
            QPointF p3;
            if (tr.center().y() >= sr.center().y()) {
                p0 = QPointF(sr.center().x(), sr.bottom());
                p3 = QPointF(tr.center().x(), tr.top());
            } else {
                p0 = QPointF(sr.center().x(), sr.top());
                p3 = QPointF(tr.center().x(), tr.bottom());
            }
            const qreal dyv = p3.y() - p0.y();
            const QPointF c1(p0.x(), p0.y() + dyv * 0.45);
            const QPointF c2(p3.x(), p3.y() - dyv * 0.45);
            eg.path.moveTo(p0);
            eg.path.cubicTo(c1, c2, p3);
            eg.startTip = p0;
            eg.endTip = p3;
            eg.startDir = p0 - c1;
            eg.endDir = p3 - c2;
            normalizeDir(eg.startDir);
            normalizeDir(eg.endDir);
        }

        if (!rel.label.trimmed().isEmpty()) {
            eg.label = makeLabelBox(rel.label, font, 200.0, 8.0, 4.0);
            if (eg.label.valid && selfEdge) {
                const QPointF mid = eg.path.pointAtPercent(0.5);
                eg.preferredCenter = QPointF(mid.x() + 6.0 + eg.label.size.width() / 2.0,
                                             mid.y());
                eg.hasPreferred = true;
            }
        }
        geoms.append(eg);
    }

    QVector<QRectF> nodeRects;
    nodeRects.reserve(g.classes.size());
    for (const ClassInfo& c : g.classes)
        nodeRects.append(c.rect);
    QVector<EdgeLabelTarget> labelTargets;
    for (ClassEdgeGeom& eg : geoms) {
        if (!eg.label.valid)
            continue;
        EdgeLabelTarget target;
        target.path = &eg.path;
        target.label = &eg.label;
        target.hasPreferred = eg.hasPreferred;
        target.preferredCenter = eg.preferredCenter;
        labelTargets.append(target);
    }
    if (!labelTargets.isEmpty())
        placeEdgeLabels(labelTargets, nodeRects);

    if (gAudit.enabled) {
        gAudit.nodeRects = nodeRects;
        for (const ClassEdgeGeom& eg : geoms) {
            if (eg.label.valid)
                gAudit.labelRects.append(eg.label.rect);
        }
    }

    QRectF bounds = baseBounds;
    bool hasBounds = hasBaseBounds;
    for (const ClassEdgeGeom& eg : geoms) {
        includeRect(bounds, hasBounds, eg.path.controlPointRect());
        if (eg.label.valid)
            includeRect(bounds, hasBounds, eg.label.rect);
    }
    if (!hasBounds)
        return failure(QStringLiteral("类图布局失败"));

    const qreal margin = 28.0;
    const qreal logicalW = qCeil(bounds.width() + 2.0 * margin);
    const qreal logicalH = qCeil(bounds.height() + 2.0 * margin);
    const qreal dx = margin - bounds.left();
    const qreal dy = margin - bounds.top();

    const QColor lineColor = pal.line;
    const QColor bodyFill = pal.classFill;
    const QColor headFill = pal.classHeader;
    const QColor sepColor = pal.classSeparator;
    const QColor hollowFill = pal.background;

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        p.translate(dx, dy);

        for (const ClassEdgeGeom& eg : geoms) {
            p.save();
            p.setBrush(Qt::NoBrush);
            p.setPen(mermaidLinePen(pal.line, 1.5, eg.dashed));
            p.drawPath(eg.path);
            p.restore();
        }
        for (const ClassEdgeGeom& eg : geoms) {
            drawClassMarker(p, eg.startTip, eg.startDir, eg.startMarker, lineColor, hollowFill);
            drawClassMarker(p, eg.endTip, eg.endDir, eg.endMarker, lineColor, hollowFill);
        }

        // 类框
        const qreal padX = 12.0;
        for (const ClassInfo& c : g.classes) {
            const QRectF r = c.rect;
            QPainterPath boxPath;
            boxPath.addRoundedRect(r, 6.0, 6.0);
            drawSoftShadow(p, boxPath, pal.dark);
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(bodyFill);
            p.drawPath(boxPath);
            p.save();
            p.setClipPath(boxPath);
            p.fillRect(QRectF(r.left(), r.top(), r.width(), c.headerBottom), headFill);
            p.restore();
            if (!c.attrLines.isEmpty() || !c.methodLines.isEmpty()) {
                p.setPen(QPen(sepColor, 1.0));
                const qreal y1 = r.top() + c.headerBottom;
                p.drawLine(QPointF(r.left() + 1.0, y1), QPointF(r.right() - 1.0, y1));
                if (!c.attrLines.isEmpty() && !c.methodLines.isEmpty()) {
                    const qreal y2 = r.top() + c.attrBottom;
                    p.drawLine(QPointF(r.left() + 1.0, y2), QPointF(r.right() - 1.0, y2));
                }
            }
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(pal.nodeBorder, 1.5));
            p.drawPath(boxPath);
            p.restore();

            qreal ty = r.top() + 8.0;
            const qreal titleH = c.titleLines.size() * c.lineHeight;
            drawTextLines(p, QRectF(r.left() + padX, ty, r.width() - 2.0 * padX, titleH),
                          c.titleLines, titleFont, pal.text, Qt::AlignHCenter, c.lineHeight);
            ty += titleH;
            if (!c.annotationLines.isEmpty()) {
                const qreal ah = c.annotationLines.size() * c.lineHeight;
                drawTextLines(p, QRectF(r.left() + padX, ty, r.width() - 2.0 * padX, ah),
                              c.annotationLines, annotFont, pal.mutedText, Qt::AlignHCenter,
                              c.lineHeight);
            }
            if (!c.attrLines.isEmpty()) {
                const QRectF ar(r.left() + padX, r.top() + c.attrTop + 6.0,
                                r.width() - 2.0 * padX, c.attrLines.size() * c.lineHeight);
                drawTextLines(p, ar, c.attrLines, font, pal.text, Qt::AlignLeft, c.lineHeight);
            }
            if (!c.methodLines.isEmpty()) {
                const QRectF mr(r.left() + padX, r.top() + c.methodTop + 6.0,
                                r.width() - 2.0 * padX, c.methodLines.size() * c.lineHeight);
                drawTextLines(p, mr, c.methodLines, font, pal.text, Qt::AlignLeft, c.lineHeight);
            }
        }

        for (const ClassEdgeGeom& eg : geoms) {
            if (eg.label.valid)
                drawLabelBox(p, eg.label, font, pal);
        }
    });
}

MermaidResult renderClassDiagram(const QStringList& lines, int headerIndex,
                                 const MermaidStyle& st)
{
    ClassGraph g;
    int openClass = -1;
    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 5000)
            return failure(QStringLiteral("类图语句过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty() || t.startsWith(QStringLiteral("%%")))
            continue;
        if (openClass >= 0) {
            if (t.startsWith(QLatin1Char('}'))) {
                openClass = -1;
                continue;
            }
            if (t.endsWith(QLatin1Char('}')) && !t.startsWith(QStringLiteral("<<"))) {
                addClassBodyContent(g, openClass, t.left(t.size() - 1));
                openClass = -1;
                continue;
            }
            addClassBodyContent(g, openClass, t);
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("note"))
            || isFlowKeyword(t, QStringLiteral("end"))
            || isFlowKeyword(t, QStringLiteral("direction"))
            || isFlowKeyword(t, QStringLiteral("classDef"))
            || isFlowKeyword(t, QStringLiteral("cssClass"))
            || isFlowKeyword(t, QStringLiteral("style"))
            || isFlowKeyword(t, QStringLiteral("link"))
            || isFlowKeyword(t, QStringLiteral("click"))
            || isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr")))
            continue;

        if (isFlowKeyword(t, QStringLiteral("class"))) {
            QString rest = t.mid(5).trimmed();
            if (rest.isEmpty())
                continue;
            const int lb = rest.indexOf(QLatin1Char('{'));
            const int rb = rest.lastIndexOf(QLatin1Char('}'));
            QString namePart = (lb >= 0) ? rest.left(lb).trimmed() : rest;
            int cut = namePart.size();
            for (int i = 0; i < namePart.size(); ++i) {
                if (namePart.at(i).isSpace() || namePart.at(i) == QLatin1Char('[')) {
                    cut = i;
                    break;
                }
            }
            namePart = namePart.left(cut).trimmed();
            const int cls = ensureClassNode(g, namePart);
            if (cls < 0)
                continue;
            if (lb >= 0) {
                if (rb > lb) {
                    addClassBodyContent(g, cls, rest.mid(lb + 1, rb - lb - 1));
                } else {
                    const QString inlineBody = rest.mid(lb + 1).trimmed();
                    if (!inlineBody.isEmpty())
                        addClassBodyContent(g, cls, inlineBody);
                    openClass = cls;
                }
            }
            continue;
        }

        if (t.startsWith(QStringLiteral("<<")) && t.contains(QStringLiteral(">>"))) {
            const int close = t.indexOf(QStringLiteral(">>"));
            if (close > 1) {
                const QString ann = t.left(close + 2);
                const QString rest = t.mid(close + 2).trimmed();
                if (!rest.isEmpty()) {
                    int cut = rest.size();
                    for (int i = 0; i < rest.size(); ++i) {
                        if (rest.at(i).isSpace() || rest.at(i) == QLatin1Char('{')) {
                            cut = i;
                            break;
                        }
                    }
                    const int cls = ensureClassNode(g, rest.left(cut));
                    if (cls >= 0 && !g.classes[cls].annotations.contains(ann))
                        g.classes[cls].annotations.append(ann);
                }
            }
            continue;
        }

        QString leftName;
        QString rightName;
        QString label;
        bool dashed = false;
        ClassMarker sm = ClassMarker::None;
        ClassMarker em = ClassMarker::None;
        if (parseClassRelationLine(t, leftName, rightName, dashed, sm, em, label)) {
            const int a = ensureClassNode(g, leftName);
            const int b = ensureClassNode(g, rightName);
            if (a >= 0 && b >= 0) {
                ClassRelation rel;
                rel.from = a;
                rel.to = b;
                rel.dashed = dashed;
                rel.startMarker = sm;
                rel.endMarker = em;
                rel.label = label;
                g.relations.append(rel);
            }
            continue;
        }

        const int colon = t.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            const QString clsName = t.left(colon).trimmed();
            if (!clsName.isEmpty()
                && clsName.indexOf(QRegularExpression(QStringLiteral("\\s"))) < 0) {
                const int cls = ensureClassNode(g, stripOuterQuotes(clsName));
                if (cls >= 0)
                    addClassBodyContent(g, cls, t.mid(colon + 1));
            }
            continue;
        }
    }
    return renderClassGraph(g, st);
}

// ---------------------------------------------------------------------------
// 饼图
// ---------------------------------------------------------------------------

struct PieItem {
    QString label;
    double value = 0.0;
};

QColor derivePieColor(const MermaidPalette& pal, int index)
{
    const QColor base = pal.nodeBorder;
    if (index == 0)
        return base;
    // 以靛蓝为起点的协调扇区色序（天蓝 → 青绿 → 琥珀 → 玫红 → 紫罗兰 → 翠绿 → 钢蓝 → 兰紫），
    // 统一控制饱和度与明度起伏，避免金角随机色轮造成高饱和霓虹感。
    static const qreal kHueOffsetsDeg[] = {-45.0, -75.0, 155.0, 105.0,
                                           27.0, -95.0, -28.0, 65.0};
    const int offsetCount = int(sizeof(kHueOffsetsDeg) / sizeof(kHueOffsetsDeg[0]));
    qreal hue = base.hslHueF();
    if (hue < 0.0)
        hue = 0.67;
    const int slot = (index - 1) % offsetCount;
    const qreal cycle = qreal((index - 1) / offsetCount) * 14.0;
    const qreal offsetDeg = kHueOffsetsDeg[slot] + ((index - 1) % 2) * 8.0 + cycle;
    const qreal h = std::fmod(hue + offsetDeg / 360.0 + 1.0, 1.0);
    const qreal sat = pal.dark ? 0.60 : 0.66;
    qreal light = pal.dark ? 0.64 : 0.55;
    light += ((slot % 3) - 1) * 0.035;
    light = qBound<qreal>(pal.dark ? 0.54 : 0.48, light, pal.dark ? 0.70 : 0.60);
    return QColor::fromHslF(h, sat, light);
}

qreal colorLuminance(const QColor& c)
{
    auto linear = [](qreal v) {
        return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF())
        + 0.0722 * linear(c.blueF());
}

qreal colorContrastRatio(const QColor& a, const QColor& b)
{
    qreal la = colorLuminance(a);
    qreal lb = colorLuminance(b);
    if (la < lb)
        std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

QColor contrastInk(const MermaidPalette& pal, const QColor& fill)
{
    // 按 WCAG 对比度在浅墨/深墨之间选择可读性更高的扇区百分比文字颜色。
    const QColor lightInk = pal.dark ? mixColor(pal.text, QColor(QStringLiteral("#FFFFFF")), 0.35)
                                     : QColor(QStringLiteral("#FFFFFF"));
    const QColor darkInk = pal.dark ? pal.background : pal.text;
    if (colorContrastRatio(fill, lightInk) >= colorContrastRatio(fill, darkInk))
        return lightInk;
    return darkInk;
}

QString formatPieNumber(double v)
{
    if (std::fabs(v - std::round(v)) < 1e-9)
        return QString::number(qRound64(v));
    return QString::number(v, 'f', 2);
}

MermaidResult renderPie(const QString& headerLine, const QStringList& lines,
                        int headerIndex, const MermaidStyle& st)
{
    QString title;
    bool showData = false;

    QString restHeader = headerLine.trimmed();
    if (restHeader.size() >= 3)
        restHeader = restHeader.mid(3).trimmed();
    if (restHeader.startsWith(QStringLiteral("showData"), Qt::CaseInsensitive)
        && (restHeader.size() == 8 || restHeader.at(8).isSpace())) {
        showData = true;
        restHeader = restHeader.mid(8).trimmed();
    }
    if (restHeader.startsWith(QStringLiteral("title"), Qt::CaseInsensitive)
        && (restHeader.size() == 5 || restHeader.at(5).isSpace())) {
        title = stripOuterQuotes(restHeader.mid(5).trimmed());
    }

    QVector<PieItem> items;
    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 4000)
            return failure(QStringLiteral("饼图数据过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty() || t.startsWith(QStringLiteral("%%")))
            continue;
        if (isFlowKeyword(t, QStringLiteral("title"))) {
            title = stripOuterQuotes(t.mid(5).trimmed());
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("showData"))) {
            showData = true;
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr")))
            continue;

        int colon = -1;
        bool inQuote = false;
        for (int i = 0; i < t.size(); ++i) {
            const QChar ch = t.at(i);
            if (ch == QLatin1Char('"') && (i == 0 || t.at(i - 1) != QLatin1Char('\\'))) {
                inQuote = !inQuote;
            } else if (!inQuote && ch == QLatin1Char(':')) {
                colon = i;
                break;
            }
        }
        if (colon < 0)
            return failure(QStringLiteral("饼图数据格式无效：") + t);
        const QString rawLabel = t.left(colon).trimmed();
        const QString rawValue = t.mid(colon + 1).trimmed();
        const QString label = stripOuterQuotes(rawLabel);
        if (label.isEmpty())
            return failure(QStringLiteral("饼图类别名称不能为空"));
        bool ok = false;
        const double value = rawValue.toDouble(&ok);
        if (!ok || !std::isfinite(value) || value < 0.0)
            return failure(QStringLiteral("饼图数值无效：") + rawValue);
        PieItem item;
        item.label = label;
        item.value = value;
        items.append(item);
    }
    if (items.isEmpty())
        return failure(QStringLiteral("饼图中没有有效数据"));
    double total = 0.0;
    for (const PieItem& it : items)
        total += it.value;
    if (!(total > 0.0) || !std::isfinite(total))
        return failure(QStringLiteral("饼图数值总和必须大于 0"));

    const MermaidPalette pal = makeMermaidPalette(st);
    const QFont baseFont = makeFont(st, false, false, 0);
    const QFont titleFont = makeFont(st, true, false, 2);
    const QFont pctFont = makeFont(st, true, false, -1);
    const QFontMetricsF pctFm(pctFont);

    WrappedText titleWt;
    if (!title.isEmpty())
        titleWt = wrapText(title, titleFont, 560.0, 760.0);
    const qreal titleBlockH = titleWt.lines.isEmpty() ? 0.0 : (titleWt.height + 14.0);

    struct LegendRow {
        QStringList lines;
        qreal lineHeight = 0.0;
        qreal height = 0.0;
        qreal width = 0.0;
        QColor color;
    };
    QVector<LegendRow> legendRows;
    qreal legendH = 0.0;
    qreal legendTextW = 0.0;
    for (int i = 0; i < items.size(); ++i) {
        const PieItem& it = items.at(i);
        const double pct = it.value / total * 100.0;
        const QString pctText = QString::number(pct, 'f', 1) + QLatin1Char('%');
        QString text;
        if (showData) {
            text = QStringLiteral("%1  %2 (%3)")
                       .arg(it.label, formatPieNumber(it.value), pctText);
        } else {
            text = QStringLiteral("%1  %2").arg(it.label, pctText);
        }
        const WrappedText wt = wrapText(text, baseFont, 220.0, 380.0);
        LegendRow row;
        row.lines = wt.lines;
        row.lineHeight = wt.lineHeight;
        row.height = qMax<qreal>(wt.height, wt.lineHeight) + 8.0;
        row.width = 12.0 + 8.0 + wt.maxWidth;
        row.color = derivePieColor(pal, i);
        legendTextW = qMax(legendTextW, row.width);
        legendH += row.height;
        legendRows.append(row);
    }

    const qreal diameter = 220.0;
    const qreal radius = diameter / 2.0;
    const qreal gap = 28.0;
    const qreal margin = 28.0;
    const qreal coreW = diameter + gap + legendTextW;
    const qreal contentW = qMax(coreW, titleWt.maxWidth);
    const qreal coreH = qMax(diameter, legendH);
    const qreal logicalW = qCeil(contentW + 2.0 * margin);
    const qreal logicalH = qCeil(margin + titleBlockH + coreH + margin);

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        if (!titleWt.lines.isEmpty()) {
            drawTextLines(p,
                          QRectF(margin, margin, logicalW - 2.0 * margin, titleWt.height),
                          titleWt.lines, titleFont, pal.text, Qt::AlignHCenter,
                          titleWt.lineHeight);
        }
        const qreal coreTop = margin + titleBlockH;
        const qreal pieTop = coreTop + (coreH - diameter) / 2.0;
        const QPointF center(margin + radius, pieTop + radius);
        const QRectF pieRect(center.x() - radius, center.y() - radius, diameter, diameter);

        QVector<double> fractions;
        fractions.reserve(items.size());
        for (const PieItem& it : items)
            fractions.append(it.value / total);

        const QColor sectorSep = mixColor(pal.background, pal.line, 0.18);
        double cumulative = 0.0;
        for (int i = 0; i < items.size(); ++i) {
            const double frac = fractions.at(i);
            const QColor color = derivePieColor(pal, i);
            if (frac > 0.0) {
                p.save();
                p.setBrush(color);
                p.setPen(QPen(sectorSep, 1.5));
                if (frac >= 0.999999) {
                    p.drawEllipse(pieRect);
                } else {
                    const qreal startDeg = 90.0 - cumulative * 360.0;
                    const qreal spanDeg = -frac * 360.0;
                    p.drawPie(pieRect, int(qRound(startDeg * 16.0)),
                              int(qRound(spanDeg * 16.0)));
                }
                p.restore();
            }
            cumulative += frac;
        }

        p.save();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(mixColor(pal.line, pal.background, 0.25), 1.2));
        p.drawEllipse(pieRect);
        p.restore();

        // 扇区百分比标签（空间不足时交给图例，避免重叠）
        cumulative = 0.0;
        for (int i = 0; i < items.size(); ++i) {
            const double frac = fractions.at(i);
            const QColor fill = derivePieColor(pal, i);
            if (frac > 0.0 && (items.size() == 1 || frac >= 0.04)) {
                const QString text = QString::number(frac * 100.0, 'f', 1) + QLatin1Char('%');
                const qreal tw = pctFm.horizontalAdvance(text);
                const qreal th = pctFm.height();
                bool fits = true;
                QPointF pos;
                if (items.size() == 1) {
                    pos = center;
                } else {
                    const double midDeg = 90.0 - (cumulative + frac / 2.0) * 360.0;
                    const qreal rad = qreal(midDeg) * kPi / 180.0;
                    const qreal rr = radius * 0.62;
                    pos = QPointF(center.x() + rr * std::cos(rad),
                                  center.y() - rr * std::sin(rad));
                    const qreal chord = 2.0 * rr * std::sin(qMin(frac * kPi, kPi));
                    if (tw > chord * 0.94)
                        fits = false;
                }
                if (fits) {
                    p.save();
                    p.setFont(pctFont);
                    p.setPen(contrastInk(pal, fill));
                    p.drawText(QRectF(pos.x() - tw / 2.0 - 2.0, pos.y() - th / 2.0,
                                      tw + 4.0, th),
                               int(Qt::AlignHCenter) | int(Qt::AlignVCenter), text);
                    p.restore();
                }
            }
            cumulative += frac;
        }

        // 图例
        const qreal legendX = margin + diameter + gap;
        qreal legendY = coreTop + (coreH - legendH) / 2.0;
        for (int i = 0; i < legendRows.size(); ++i) {
            const LegendRow& row = legendRows.at(i);
            const QRectF swatch(legendX, legendY + (qMax<qreal>(row.lineHeight, row.height - 8.0) - 12.0) / 2.0 + 2.0,
                                12.0, 12.0);
            p.save();
            p.setBrush(row.color);
            p.setPen(QPen(mixColor(row.color, pal.background, 0.35), 1.0));
            p.drawRoundedRect(swatch, 3.0, 3.0);
            p.restore();
            const qreal textX = legendX + 20.0;
            const qreal textH = row.lines.size() * row.lineHeight;
            drawTextLines(p, QRectF(textX, legendY + 4.0 + (qMax<qreal>(row.lineHeight, row.height - 8.0) - textH) / 2.0,
                                    qMax<qreal>(10.0, legendTextW - 20.0), textH),
                          row.lines, baseFont, pal.text, Qt::AlignLeft, row.lineHeight);
            legendY += row.height;
        }
    });
}

// ---------------------------------------------------------------------------
// 时序图
// ---------------------------------------------------------------------------

enum class SeqNotePos { Left, Right, Over };
enum class SeqHead { None, Filled, Cross, Async };

constexpr qreal kSeqCardRadius = 8.0;
constexpr qreal kSeqCardMinW = 100.0;
constexpr qreal kSeqCardMaxW = 176.0;
constexpr qreal kSeqMsgMaxTextW = 240.0;
constexpr qreal kSeqSelfMaxTextW = 200.0;
constexpr qreal kSeqNoteMaxTextW = 230.0;
constexpr qreal kSeqCondMaxW = 260.0;
constexpr qreal kSeqMsgLineW = 1.7;
constexpr qreal kSeqArrowSize = 11.0;
constexpr qreal kSeqActBarW = 9.0;
constexpr qreal kSeqPlatePadX = 6.0;
constexpr qreal kSeqPlatePadY = 3.0;
constexpr qreal kSeqBadgeD = 18.0;
constexpr qreal kSeqBlockRadius = 10.0;
constexpr qreal kSeqNotePadX = 14.0;
constexpr qreal kSeqNotePadY = 8.0;

struct SeqParticipant {
    QString id;
    QString display;
    bool actor = false;
    QStringList lines;
    qreal lineHeight = 0.0;
    QSizeF boxSize;
    qreal x = 0.0;
    qreal headerHeight = 0.0;
};

struct SeqRawEvent {
    enum Type { Message, Note, BlockStart, BlockSep, BlockEnd, Activate, Deactivate };
    Type type = Message;
    int from = -1;
    int to = -1;
    bool dotted = false;
    SeqHead head = SeqHead::None;
    QString text;
    SeqNotePos notePos = SeqNotePos::Over;
    int actorA = -1;
    int actorB = -1;
    QString kind;
    QString title;
    QString label;
    int targetAct = 0;
};

struct SeqMessageDraw {
    int from = 0;
    int to = 0;
    bool dotted = false;
    SeqHead head = SeqHead::None;
    bool self = false;
    QStringList lines;
    qreal lineHeight = 0.0;
    qreal textWidth = 0.0;
    qreal plateWidth = 0.0;
    QRectF labelRect;
    qreal arrowY = 0.0;
    qreal loopW = 48.0;
    qreal loopTop = 0.0;
    qreal loopBottom = 0.0;
    int number = 0;
};

struct SeqActivationDraw {
    int participant = 0;
    qreal top = 0.0;
    qreal bottom = -1.0;
    int level = 0;
};

struct SeqNoteDraw {
    QRectF rect;
    QStringList lines;
    qreal lineHeight = 0.0;
};

struct SeqSepDraw {
    qreal y = 0.0;
    QStringList lines;
    qreal lineHeight = 0.0;
    qreal pillWidth = 0.0;
    qreal pillHeight = 0.0;
};

struct SeqBlockDraw {
    QString kind;
    QString title;
    QStringList conditionLines;
    qreal conditionLineHeight = 0.0;
    qreal headerHeight = 46.0;
    qreal tagWidth = 50.0;
    qreal condMaxWidth = 0.0;
    qreal sepMaxWidth = 0.0;
    int depth = 0;
    qreal top = 0.0;
    qreal bottom = 0.0;
    qreal minX = 0.0;
    qreal maxX = 0.0;
    bool hasSpan = false;
    qreal lastBottom = -1.0;
    QVector<SeqSepDraw> seps;
    QRectF rect;
};

struct SeqMsgWrap {
    QStringList lines;
    qreal textWidth = 0.0;
    qreal plateWidth = 0.0;
    qreal plateHeight = 0.0;
    int number = 0;
};

struct SeqNameWrap {
    QStringList lines;
    qreal maxWidth = 0.0;
};

// 角色强调色：以主色 nodeBorder 为基色做 HSL 色相小幅偏移，保持同一视觉家族。
QColor seqRoleAccent(const MermaidPalette& pal, int index)
{
    const QColor base = pal.nodeBorder;
    static const qreal hueOffsets[] = {0.0, 0.055, -0.05, 0.10, -0.09, 0.15, -0.14, 0.20};
    qreal h = base.hueF();
    if (h < 0.0)
        h = 0.67;
    const qreal s = base.saturationF() > 0.01 ? base.saturationF() : 0.70;
    const qreal l = base.lightnessF() > 0.01 ? base.lightnessF() : 0.55;
    h = std::fmod(h + hueOffsets[index % 8] + 1.0, 1.0);
    return QColor::fromHslF(h, qBound<qreal>(0.35, s, 0.90), qBound<qreal>(0.32, l, 0.78));
}

// 长文本平衡折行：优先在驼峰/下划线/空格/斜杠等断点处做平衡的 2 行切分，
// 避免贪心折行留下「Id」这类孤字尾行；仅当整段超过两倍宽度上限时才退化为多行折行。
SeqNameWrap wrapSeqBalanced(const QString& raw, const QFont& font, qreal maxWidth)
{
    SeqNameWrap out;
    const QFontMetricsF fm(font);
    const QString normalized = normalizeBreaks(raw);
    const QStringList paras = normalized.split(QLatin1Char('\n'));
    for (const QString& paraRaw : paras) {
        const QString s = paraRaw.simplified();
        if (s.isEmpty()) {
            if (!out.lines.isEmpty())
                out.lines.append(QString());
            continue;
        }
        const qreal fullW = fm.horizontalAdvance(s);
        if (fullW <= maxWidth + 0.01) {
            out.lines << s;
            out.maxWidth = qMax(out.maxWidth, fullW);
            continue;
        }
        const QVector<WrapAtom> atoms = buildWrapAtoms(s, fm, qMax<qreal>(maxWidth, 36.0));
        int bestSplit = -1;
        qreal bestScore = 1e18;
        for (int k = 1; k < atoms.size(); ++k) {
            const QString l1 = wrapLineText(atoms.mid(0, k)).trimmed();
            const QString l2 = wrapLineText(atoms.mid(k)).trimmed();
            if (l1.isEmpty() || l2.isEmpty())
                continue;
            const qreal w1 = fm.horizontalAdvance(l1);
            const qreal w2 = fm.horizontalAdvance(l2);
            qreal score = qMax(w1, w2) + qAbs(w1 - w2) * 0.20;
            if (w1 > maxWidth)
                score += (w1 - maxWidth) * 4.0;
            if (w2 > maxWidth)
                score += (w2 - maxWidth) * 4.0;
            if (score < bestScore) {
                bestScore = score;
                bestSplit = k;
            }
        }
        if (bestSplit > 0) {
            const QString l1 = wrapLineText(atoms.mid(0, bestSplit)).trimmed();
            const QString l2 = wrapLineText(atoms.mid(bestSplit)).trimmed();
            const qreal w1 = fm.horizontalAdvance(l1);
            const qreal w2 = fm.horizontalAdvance(l2);
            const qreal twoLineCap = maxWidth * 1.08 + 1.0;
            if (w1 <= twoLineCap && w2 <= twoLineCap) {
                out.lines << l1 << l2;
                out.maxWidth = qMax(out.maxWidth, qMax(w1, w2));
                continue;
            }
        }
        const WrappedText wt = wrapText(s, font, maxWidth, maxWidth);
        if (wt.lines.isEmpty()) {
            out.lines << s;
            out.maxWidth = qMax(out.maxWidth, fullW);
        } else {
            for (const QString& line : wt.lines) {
                out.lines << line;
                out.maxWidth = qMax(out.maxWidth, fm.horizontalAdvance(line));
            }
        }
    }
    while (!out.lines.isEmpty() && out.lines.last().isEmpty())
        out.lines.removeLast();
    if (out.lines.isEmpty() && !normalized.trimmed().isEmpty()) {
        out.lines << normalized.trimmed();
        out.maxWidth = fm.horizontalAdvance(out.lines.last());
    }
    return out;
}

QString seqBracketLabel(const QString& raw)
{
    QString s = raw.trimmed();
    if (s.isEmpty())
        return QString();
    if (s.startsWith(QLatin1Char('[')) && s.endsWith(QLatin1Char(']')))
        return s;
    return QLatin1Char('[') + s + QLatin1Char(']');
}

int findColonOutsideQuotes(const QString& s)
{
    bool inQuote = false;
    for (int i = 0; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if (ch == QLatin1Char('"') && (i == 0 || s.at(i - 1) != QLatin1Char('\\')))
            inQuote = !inQuote;
        else if (!inQuote && ch == QLatin1Char(':'))
            return i;
    }
    return -1;
}

int findSeqAsSeparator(const QString& s)
{
    for (int i = 0; i + 4 <= s.size(); ++i) {
        if (s.mid(i, 4).compare(QStringLiteral(" as "), Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

bool parseSeqMessageLine(const QString& t, QString& sender, QString& target,
                         bool& dotted, SeqHead& head, QString& text, int& targetAct)
{
    const int colon = findColonOutsideQuotes(t);
    if (colon < 0)
        return false;
    const QString left = t.left(colon).trimmed();
    const QString body = t.mid(colon + 1).trimmed();

    struct ArrowDef {
        const char* op;
        bool dotted;
        SeqHead head;
    };
    static const ArrowDef defs[] = {
        {"-->>", true, SeqHead::Filled},
        {"->>", false, SeqHead::Filled},
        {"--x", true, SeqHead::Cross},
        {"-x", false, SeqHead::Cross},
        {"--)", true, SeqHead::Async},
        {"-)", false, SeqHead::Async},
        {"-->", true, SeqHead::None},
        {"->", false, SeqHead::None}
    };
    int foundPos = -1;
    int foundLen = 0;
    bool foundDotted = false;
    SeqHead foundHead = SeqHead::None;
    for (int i = 0; i < left.size() && foundPos < 0; ++i) {
        for (const ArrowDef& def : defs) {
            if (startsWithAt(left, i, def.op)) {
                foundPos = i;
                foundLen = int(qstrlen(def.op));
                foundDotted = def.dotted;
                foundHead = def.head;
                break;
            }
        }
    }
    if (foundPos < 0)
        return false;
    const QString s = left.left(foundPos).trimmed();
    QString tg = left.mid(foundPos + foundLen).trimmed();
    if (s.isEmpty() || tg.isEmpty())
        return false;
    int act = 0;
    if (tg.startsWith(QLatin1Char('+'))) {
        act = 1;
        tg = tg.mid(1).trimmed();
    } else if (tg.startsWith(QLatin1Char('-'))) {
        act = -1;
        tg = tg.mid(1).trimmed();
    } else if (tg.endsWith(QLatin1Char('+')) && tg.size() > 1) {
        act = 1;
        tg.chop(1);
        tg = tg.trimmed();
    } else if (tg.endsWith(QLatin1Char('-')) && tg.size() > 1) {
        act = -1;
        tg.chop(1);
        tg = tg.trimmed();
    }
    if (tg.isEmpty())
        return false;
    sender = stripOuterQuotes(s);
    target = stripOuterQuotes(tg);
    dotted = foundDotted;
    head = foundHead;
    text = body;
    targetAct = act;
    return true;
}

MermaidResult renderSequenceDiagram(const QStringList& lines, int headerIndex,
                                    const MermaidStyle& st)
{
    QVector<SeqParticipant> participants;
    QHash<QString, int> pIndex;
    QVector<SeqRawEvent> events;
    QString titleText;
    bool autoNumber = false;

    auto ensureParticipant = [&](const QString& rawId) -> int {
        const QString id = stripOuterQuotes(rawId.trimmed());
        if (id.isEmpty())
            return -1;
        auto it = pIndex.find(id);
        if (it != pIndex.end())
            return it.value();
        SeqParticipant p;
        p.id = id;
        p.display = id;
        const int idx = participants.size();
        participants.append(p);
        pIndex.insert(id, idx);
        return idx;
    };

    auto declareParticipant = [&](const QString& rawId, const QString& rawDisplay, bool actor) {
        const QString id = stripOuterQuotes(rawId.trimmed());
        if (id.isEmpty())
            return;
        const int idx = ensureParticipant(id);
        if (idx < 0)
            return;
        if (!rawDisplay.trimmed().isEmpty())
            participants[idx].display = rawDisplay.trimmed();
        if (actor)
            participants[idx].actor = true;
    };

    int parseDepth = 0;
    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 5000)
            return failure(QStringLiteral("时序图语句过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty() || t.startsWith(QStringLiteral("%%")))
            continue;

        if (isFlowKeyword(t, QStringLiteral("autonumber"))) {
            const QString arg = t.mid(10).trimmed().toLower();
            autoNumber = (arg != QLatin1String("off"));
            continue;
        }

        if (t.startsWith(QStringLiteral("title"), Qt::CaseInsensitive)
            && (t.size() == 5 || t.at(5).isSpace() || t.at(5) == QLatin1Char(':'))) {
            QString title = t.mid(5).trimmed();
            if (title.startsWith(QLatin1Char(':')))
                title = title.mid(1).trimmed();
            title = stripOuterQuotes(title);
            if (!title.isEmpty())
                titleText = title;
            continue;
        }

        if (isFlowKeyword(t, QStringLiteral("activate"))
            || isFlowKeyword(t, QStringLiteral("deactivate"))) {
            const bool isAct = isFlowKeyword(t, QStringLiteral("activate"));
            const QString rest = t.mid(isAct ? 8 : 10).trimmed();
            if (!rest.isEmpty()) {
                const QString name = stripOuterQuotes(rest);
                int idx = -1;
                auto it = pIndex.find(name);
                if (it != pIndex.end()) {
                    idx = it.value();
                } else {
                    for (int pi = 0; pi < participants.size(); ++pi) {
                        if (participants.at(pi).display == name) {
                            idx = pi;
                            break;
                        }
                    }
                    if (idx < 0)
                        idx = ensureParticipant(name);
                }
                if (idx >= 0) {
                    SeqRawEvent ev;
                    ev.type = isAct ? SeqRawEvent::Activate : SeqRawEvent::Deactivate;
                    ev.from = idx;
                    events.append(ev);
                }
            }
            continue;
        }

        if (isFlowKeyword(t, QStringLiteral("link"))
            || isFlowKeyword(t, QStringLiteral("links"))
            || isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr"))
            || isFlowKeyword(t, QStringLiteral("create"))
            || isFlowKeyword(t, QStringLiteral("destroy")))
            continue;

        if (isFlowKeyword(t, QStringLiteral("participant"))
            || isFlowKeyword(t, QStringLiteral("actor"))) {
            const bool isActor = isFlowKeyword(t, QStringLiteral("actor"));
            const int kwLen = isActor ? 5 : 11;
            const QString rest = t.mid(kwLen).trimmed();
            if (rest.isEmpty())
                continue;
            const int asPos = findSeqAsSeparator(rest);
            QString id;
            QString disp;
            if (asPos > 0) {
                id = rest.left(asPos).trimmed();
                disp = stripOuterQuotes(rest.mid(asPos + 4).trimmed());
            } else {
                id = stripOuterQuotes(rest);
                disp = id;
            }
            declareParticipant(id, disp, isActor);
            continue;
        }

        if (t.startsWith(QStringLiteral("note"), Qt::CaseInsensitive)
            && (t.size() == 4 || t.at(4).isSpace())) {
            const int colon = findColonOutsideQuotes(t);
            if (colon < 0)
                continue;
            const QString left = t.mid(4, colon - 4).trimmed();
            const QString lower = left.toLower();
            SeqNotePos pos = SeqNotePos::Over;
            QString actorPart;
            bool valid = false;
            if (lower.startsWith(QStringLiteral("right of "))) {
                pos = SeqNotePos::Right;
                actorPart = left.mid(9).trimmed();
                valid = true;
            } else if (lower.startsWith(QStringLiteral("left of "))) {
                pos = SeqNotePos::Left;
                actorPart = left.mid(8).trimmed();
                valid = true;
            } else if (lower.startsWith(QStringLiteral("over "))) {
                pos = SeqNotePos::Over;
                actorPart = left.mid(5).trimmed();
                valid = true;
            }
            if (!valid || actorPart.isEmpty())
                continue;
            const QStringList actorParts = actorPart.split(QLatin1Char(','), Qt::SkipEmptyParts);
            QVector<int> actorIdx;
            for (const QString& part : actorParts) {
                const QString clean = stripOuterQuotes(part.trimmed());
                if (clean.isEmpty())
                    continue;
                const int idx = ensureParticipant(clean);
                if (idx >= 0)
                    actorIdx.append(idx);
            }
            if (actorIdx.isEmpty())
                continue;
            SeqRawEvent ev;
            ev.type = SeqRawEvent::Note;
            ev.notePos = pos;
            ev.actorA = actorIdx.at(0);
            if (pos == SeqNotePos::Over && actorIdx.size() >= 2)
                ev.actorB = actorIdx.at(1);
            else
                ev.actorB = actorIdx.at(0);
            ev.text = stripOuterQuotes(t.mid(colon + 1).trimmed());
            events.append(ev);
            continue;
        }

        if (isFlowKeyword(t, QStringLiteral("else")) || isFlowKeyword(t, QStringLiteral("and"))) {
            const bool isElse = isFlowKeyword(t, QStringLiteral("else"));
            if (parseDepth > 0) {
                SeqRawEvent ev;
                ev.type = SeqRawEvent::BlockSep;
                ev.label = t.mid(isElse ? 4 : 3).trimmed();
                events.append(ev);
            }
            continue;
        }

        if (isFlowKeyword(t, QStringLiteral("end"))) {
            if (t.startsWith(QStringLiteral("end note"), Qt::CaseInsensitive))
                continue;
            if (parseDepth > 0) {
                SeqRawEvent ev;
                ev.type = SeqRawEvent::BlockEnd;
                events.append(ev);
                --parseDepth;
            }
            continue;
        }

        QString blockKind;
        static const char* const blockKinds[] = {
            "loop", "alt", "opt", "par", "rect", "critical", "break"
        };
        for (const char* kw : blockKinds) {
            const QString lowerKw = QString::fromLatin1(kw);
            if (isFlowKeyword(t, lowerKw)) {
                blockKind = lowerKw;
                break;
            }
        }
        if (!blockKind.isEmpty()) {
            if (parseDepth >= 32)
                return failure(QStringLiteral("时序图组合片段嵌套层数过深"));
            SeqRawEvent ev;
            ev.type = SeqRawEvent::BlockStart;
            ev.kind = blockKind;
            ev.title = t.mid(blockKind.size()).trimmed();
            events.append(ev);
            ++parseDepth;
            continue;
        }

        if (isFlowKeyword(t, QStringLiteral("box")))
            continue;

        QString sender;
        QString target;
        bool dotted = false;
        SeqHead head = SeqHead::None;
        QString text;
        int targetAct = 0;
        if (!parseSeqMessageLine(t, sender, target, dotted, head, text, targetAct))
            continue;
        const int from = ensureParticipant(sender);
        const int to = ensureParticipant(target);
        if (from < 0 || to < 0)
            continue;
        SeqRawEvent ev;
        ev.type = SeqRawEvent::Message;
        ev.from = from;
        ev.to = to;
        ev.dotted = dotted;
        ev.head = head;
        ev.text = text;
        ev.targetAct = targetAct;
        events.append(ev);
    }

    if (participants.isEmpty())
        return failure(QStringLiteral("时序图中没有可渲染的参与者或消息"));

    const MermaidPalette pal = makeMermaidPalette(st);
    const QFont partFont = makeFont(st, true);
    const QFont msgFont = makeFont(st, false);
    const QFont tagFont = makeFont(st, true);
    const QFont titleFont = makeFont(st, true, false, 3);
    const QFont badgeFont = makeFont(st, true, false, -4);
    const QFontMetricsF partFm(partFont);
    const QFontMetricsF msgFm(msgFont);
    const QFontMetricsF tagFm(tagFont);
    const QFontMetricsF titleFm(titleFont);
    const qreal lh = st.fontSizePx * 1.5;
    const qreal cardPadX = qMax<qreal>(8.0, st.fontSizePx * 0.56);
    const qreal cardMaxTextW = kSeqCardMaxW - 2.0 * cardPadX;
    const qreal actorIconD = 22.0;
    const qreal actorIconGap = 8.0;
    const qreal tagH = qMax<qreal>(28.0, lh + 4.0);
    const qreal titleLh = (st.fontSizePx + 3) * 1.45;

    QStringList titleLines;
    qreal titleBlockH = 0.0;
    if (!titleText.trimmed().isEmpty()) {
        const WrappedText tw = wrapText(titleText, titleFont, 600.0, 720.0);
        titleLines = tw.lines;
        if (titleLines.isEmpty())
            titleLines << titleText.trimmed();
        titleBlockH = titleLines.size() * titleLh + 16.0;
    }

    // 参与者卡片：长名称折行（2 行平衡切分），限制卡片宽度并统一卡片高度。
    int maxCardLines = 1;
    for (SeqParticipant& p : participants) {
        const QString display = p.display.trimmed().isEmpty() ? p.id : p.display.trimmed();
        const qreal actorExtra = p.actor ? (actorIconD + actorIconGap) : 0.0;
        const qreal textMaxW = qMax<qreal>(48.0, cardMaxTextW - actorExtra);
        const SeqNameWrap nw = wrapSeqBalanced(display, partFont, textMaxW);
        p.lines = nw.lines;
        if (p.lines.isEmpty())
            p.lines << display;
        p.lineHeight = lh;
        qreal lineMaxW = 0.0;
        for (const QString& line : p.lines)
            lineMaxW = qMax(lineMaxW, partFm.horizontalAdvance(line));
        const qreal w = qMax(kSeqCardMinW, lineMaxW + 2.0 * cardPadX + actorExtra);
        p.boxSize = QSizeF(w, 0.0);
        maxCardLines = qMax(maxCardLines, p.lines.size());
    }
    const qreal boxH = qMax<qreal>(kActorHeight, maxCardLines * lh + 24.0);
    for (SeqParticipant& p : participants) {
        p.boxSize.setHeight(boxH);
        p.headerHeight = boxH;
    }
    const qreal topCardY = titleBlockH;

    const int n = participants.size();

    // 消息预换行：长标签按最大宽度折行，计算标签盘尺寸与编号徽标占位。
    QVector<SeqMsgWrap> msgWraps(events.size());
    int autoNum = 0;
    for (int ei = 0; ei < events.size(); ++ei) {
        const SeqRawEvent& ev = events.at(ei);
        if (ev.type != SeqRawEvent::Message)
            continue;
        SeqMsgWrap mw;
        if (autoNumber)
            mw.number = ++autoNum;
        const qreal maxW = (ev.from == ev.to) ? kSeqSelfMaxTextW : kSeqMsgMaxTextW;
        const SeqNameWrap nw = wrapSeqBalanced(ev.text, msgFont, maxW);
        mw.lines = nw.lines;
        mw.textWidth = nw.lines.isEmpty() ? 0.0 : nw.maxWidth;
        if (mw.lines.isEmpty() && mw.number <= 0) {
            mw.plateWidth = 0.0;
            mw.plateHeight = 0.0;
        } else {
            const qreal badgeW = mw.number > 0
                ? (kSeqBadgeD + (mw.lines.isEmpty() ? 0.0 : 6.0)) : 0.0;
            const qreal textH = mw.lines.isEmpty() ? 0.0 : mw.lines.size() * lh;
            const qreal contentH = qMax(textH, mw.number > 0 ? kSeqBadgeD : 0.0);
            mw.plateWidth = badgeW + mw.textWidth + 2.0 * kSeqPlatePadX;
            mw.plateHeight = contentH + 2.0 * kSeqPlatePadY;
        }
        msgWraps[ei] = mw;
    }
    auto selfLoopW = [](const SeqMsgWrap& mw) {
        return qBound<qreal>(42.0, 40.0 + mw.textWidth * 0.08
                                      + (mw.lines.size() > 1 ? 8.0 : 0.0), 64.0);
    };
    auto selfLoopH = [](const SeqMsgWrap& mw) {
        return qBound<qreal>(26.0, 24.0 + double(qMax(0, int(mw.lines.size()) - 1)) * 8.0, 40.0);
    };

    QVector<qreal> gaps(qMax(0, n - 1), 0.0);
    for (int i = 0; i + 1 < n; ++i) {
        gaps[i] = participants.at(i).boxSize.width() / 2.0
            + participants.at(i + 1).boxSize.width() / 2.0 + 28.0;
    }
    for (int ei = 0; ei < events.size(); ++ei) {
        const SeqRawEvent& ev = events.at(ei);
        if (ev.type != SeqRawEvent::Message || ev.from < 0 || ev.to < 0
            || ev.from >= n || ev.to >= n)
            continue;
        const SeqMsgWrap& mw = msgWraps.at(ei);
        if (mw.plateWidth <= 0.0)
            continue;
        if (ev.from == ev.to) {
            if (ev.from < n - 1) {
                const qreal req = selfLoopW(mw) + 10.0 + mw.plateWidth + 14.0;
                gaps[ev.from] = qMax(gaps.at(ev.from), req);
            }
            continue;
        }
        const int a = qMin(ev.from, ev.to);
        const int b = qMax(ev.from, ev.to);
        if (b <= a || b > n - 1)
            continue;
        const qreal req = mw.plateWidth + 28.0;
        qreal dist = 0.0;
        for (int i = a; i < b; ++i)
            dist += gaps.at(i);
        if (dist + 0.01 < req) {
            const qreal extra = (req - dist) / qreal(b - a);
            for (int i = a; i < b; ++i)
                gaps[i] += extra;
        }
    }

    QVector<qreal> xs(n, 0.0);
    for (int i = 1; i < n; ++i) {
        xs[i] = xs.at(i - 1) + gaps.at(i - 1);
        participants[i].x = xs.at(i);
    }
    qreal minParticipantX = xs.at(0);
    qreal maxParticipantX = xs.at(0);
    for (qreal x : xs) {
        minParticipantX = qMin(minParticipantX, x);
        maxParticipantX = qMax(maxParticipantX, x);
    }

    QVector<SeqMessageDraw> msgDraws;
    QVector<SeqNoteDraw> noteDraws;
    QVector<SeqBlockDraw> blocks;
    QVector<int> blockStack;
    QVector<SeqActivationDraw> activations;
    QVector<int> openActIdx;

    auto expandBlocks = [&](qreal l, qreal r) {
        const qreal lo = qMin(l, r);
        const qreal hi = qMax(l, r);
        for (int bi : blockStack) {
            SeqBlockDraw& b = blocks[bi];
            if (!b.hasSpan) {
                b.minX = lo;
                b.maxX = hi;
                b.hasSpan = true;
            } else {
                b.minX = qMin(b.minX, lo);
                b.maxX = qMax(b.maxX, hi);
            }
        }
    };
    auto touchBottom = [&](qreal bottom) {
        for (int bi : blockStack)
            blocks[bi].lastBottom = qMax(blocks[bi].lastBottom, bottom);
    };
    auto finalizeBlock = [&](int idx) {
        SeqBlockDraw& bd = blocks[idx];
        const qreal baseL = bd.hasSpan ? bd.minX : minParticipantX;
        const qreal baseR = bd.hasSpan ? bd.maxX : maxParticipantX;
        const qreal pad = 18.0;
        qreal left = baseL - pad;
        qreal right = baseR + pad;
        const qreal headerNeed = 20.0 + bd.tagWidth
            + (bd.conditionLines.isEmpty() ? 0.0 : bd.condMaxWidth + 10.0);
        const qreal minW = qMax<qreal>(headerNeed, bd.sepMaxWidth + 28.0);
        if (right - left < minW) {
            const qreal mid = (left + right) / 2.0;
            left = mid - minW / 2.0;
            right = mid + minW / 2.0;
        }
        qreal bottom = (bd.lastBottom >= 0.0) ? bd.lastBottom + 14.0
                                              : bd.top + bd.headerHeight + 12.0;
        if (bottom < bd.top + bd.headerHeight + 10.0)
            bottom = bd.top + bd.headerHeight + 10.0;
        bd.rect = QRectF(left, bd.top, right - left, bottom - bd.top);
        bd.bottom = bottom;
        bd.minX = left;
        bd.maxX = right;
        if (!blockStack.isEmpty()) {
            SeqBlockDraw& pb = blocks[blockStack.last()];
            if (!pb.hasSpan) {
                pb.minX = left;
                pb.maxX = right;
                pb.hasSpan = true;
            } else {
                pb.minX = qMin(pb.minX, left);
                pb.maxX = qMax(pb.maxX, right);
            }
            pb.lastBottom = qMax(pb.lastBottom, bottom);
        }
    };

    auto openActivation = [&](int p, qreal y) {
        if (p < 0 || p >= n)
            return;
        int level = 0;
        for (int idx : openActIdx) {
            if (activations.at(idx).participant == p)
                ++level;
        }
        SeqActivationDraw a;
        a.participant = p;
        a.top = y;
        a.bottom = -1.0;
        a.level = level;
        openActIdx.append(activations.size());
        activations.append(a);
    };
    auto closeActivation = [&](int p, qreal y) {
        for (int oi = openActIdx.size() - 1; oi >= 0; --oi) {
            const int idx = openActIdx.at(oi);
            if (activations.at(idx).participant == p) {
                activations[idx].bottom = qMax(y, activations.at(idx).top + 10.0);
                openActIdx.removeAt(oi);
                break;
            }
        }
    };

    const qreal minTopY = topCardY + boxH + 12.0;
    qreal cursorY = topCardY + boxH + 20.0;
    qreal activationCursorY = topCardY + boxH;
    for (int ei = 0; ei < events.size(); ++ei) {
        const SeqRawEvent& ev = events.at(ei);
        if (ev.type == SeqRawEvent::Message) {
            if (ev.from < 0 || ev.from >= n || ev.to < 0 || ev.to >= n)
                continue;
            const SeqMsgWrap& mw = msgWraps.at(ei);
            SeqMessageDraw md;
            md.from = ev.from;
            md.to = ev.to;
            md.dotted = ev.dotted;
            md.head = ev.head;
            md.lines = mw.lines;
            md.lineHeight = lh;
            md.textWidth = mw.textWidth;
            md.plateWidth = mw.plateWidth;
            md.number = mw.number;
            if (ev.from == ev.to) {
                md.self = true;
                md.loopW = selfLoopW(mw);
                const qreal loopH = selfLoopH(mw);
                const qreal rowH = qMax(loopH, mw.plateHeight);
                md.loopTop = cursorY + (rowH - loopH) / 2.0;
                md.loopBottom = md.loopTop + loopH;
                if (mw.plateWidth > 0.0) {
                    md.labelRect = QRectF(xs.at(ev.from) + md.loopW + 10.0,
                                          cursorY + (rowH - mw.plateHeight) / 2.0,
                                          mw.plateWidth, mw.plateHeight);
                }
                expandBlocks(xs.at(ev.from), xs.at(ev.from) + md.loopW);
                if (mw.plateWidth > 0.0)
                    expandBlocks(md.labelRect.left(), md.labelRect.right());
                touchBottom(md.loopBottom);
                if (mw.plateWidth > 0.0)
                    touchBottom(md.labelRect.bottom());
                cursorY += rowH + 18.0;
                activationCursorY = md.loopBottom;
                if (ev.targetAct > 0)
                    openActivation(ev.to, md.loopTop);
                else if (ev.targetAct < 0)
                    closeActivation(ev.from, md.loopBottom);
            } else {
                const qreal midX = (xs.at(ev.from) + xs.at(ev.to)) / 2.0;
                if (mw.plateWidth > 0.0) {
                    md.labelRect = QRectF(midX - mw.plateWidth / 2.0, cursorY,
                                          mw.plateWidth, mw.plateHeight);
                    md.arrowY = md.labelRect.bottom() + 6.0;
                } else {
                    md.arrowY = cursorY + 20.0;
                }
                cursorY = md.arrowY + 18.0;
                expandBlocks(xs.at(ev.from), xs.at(ev.to));
                touchBottom(md.arrowY);
                activationCursorY = md.arrowY;
                if (ev.targetAct > 0)
                    openActivation(ev.to, md.arrowY);
                else if (ev.targetAct < 0)
                    closeActivation(ev.from, md.arrowY);
            }
            msgDraws.append(md);
        } else if (ev.type == SeqRawEvent::Note) {
            SeqNoteDraw nd;
            const bool overMulti = (ev.notePos == SeqNotePos::Over && ev.actorA >= 0
                                    && ev.actorB >= 0 && ev.actorA != ev.actorB);
            const qreal noteMaxW = overMulti ? kSeqNoteMaxTextW : 220.0;
            const SeqNameWrap nw = wrapSeqBalanced(ev.text, msgFont, noteMaxW);
            nd.lines = nw.lines;
            nd.lineHeight = lh;
            qreal boxW = qMax<qreal>(96.0, nw.maxWidth + 2.0 * kSeqNotePadX);
            const qreal linesH = nd.lines.isEmpty() ? lh : nd.lines.size() * lh;
            const qreal noteH = linesH + 2.0 * kSeqNotePadY;
            qreal cx = (ev.actorA >= 0 && ev.actorA < n) ? xs.at(ev.actorA) : 0.0;
            qreal left = 0.0;
            if (ev.notePos == SeqNotePos::Over) {
                if (overMulti) {
                    const qreal xa = xs.at(ev.actorA);
                    const qreal xb = xs.at(ev.actorB);
                    const qreal span = std::fabs(xb - xa);
                    boxW = qMax(boxW, span + 44.0);
                    cx = (xa + xb) / 2.0;
                }
                left = cx - boxW / 2.0;
            } else if (ev.notePos == SeqNotePos::Right) {
                left = cx + 14.0;
            } else {
                left = cx - 14.0 - boxW;
            }
            const qreal top = qMax(cursorY, minTopY);
            nd.rect = QRectF(left, top, boxW, noteH);
            noteDraws.append(nd);
            expandBlocks(nd.rect.left(), nd.rect.right());
            touchBottom(nd.rect.bottom());
            cursorY = nd.rect.bottom() + 18.0;
            activationCursorY = nd.rect.bottom();
        } else if (ev.type == SeqRawEvent::BlockStart) {
            SeqBlockDraw bd;
            bd.kind = ev.kind;
            bd.title = ev.title;
            bd.depth = blockStack.size();
            qreal top = qMax(cursorY - 8.0, minTopY);
            if (!blockStack.isEmpty()) {
                const SeqBlockDraw& pb = blocks.at(blockStack.last());
                top = qMax(top, pb.top + pb.headerHeight + 8.0);
            }
            bd.top = top;
            QString cond = ev.title.trimmed();
            if (!cond.isEmpty()) {
                if (ev.kind != QLatin1String("rect"))
                    cond = seqBracketLabel(cond);
                bd.conditionLines = wrapSeqWords(cond, msgFont, kSeqCondMaxW);
                bd.conditionLineHeight = lh;
                for (const QString& line : bd.conditionLines)
                    bd.condMaxWidth = qMax(bd.condMaxWidth, msgFm.horizontalAdvance(line));
            }
            bd.tagWidth = qMax<qreal>(54.0, tagFm.horizontalAdvance(ev.kind) + 22.0);
            const qreal condH = bd.conditionLines.size() * lh;
            bd.headerHeight = qMax(tagH, condH) + 14.0;
            bd.lastBottom = -1.0;
            const int idx = blocks.size();
            blocks.append(bd);
            blockStack.append(idx);
            cursorY = bd.top + bd.headerHeight + 6.0;
            activationCursorY = qMax(activationCursorY, bd.top + bd.headerHeight);
        } else if (ev.type == SeqRawEvent::BlockSep) {
            if (!blockStack.isEmpty()) {
                SeqBlockDraw& bd = blocks[blockStack.last()];
                SeqSepDraw sd;
                sd.lineHeight = lh;
                const QString lbl = seqBracketLabel(ev.label);
                if (!lbl.isEmpty())
                    sd.lines = wrapSeqWords(lbl, msgFont, 250.0);
                if (!sd.lines.isEmpty()) {
                    qreal maxW = 0.0;
                    for (const QString& line : sd.lines)
                        maxW = qMax(maxW, msgFm.horizontalAdvance(line));
                    sd.pillWidth = maxW + 20.0;
                    sd.pillHeight = sd.lines.size() * lh + 6.0;
                    bd.sepMaxWidth = qMax(bd.sepMaxWidth, sd.pillWidth);
                }
                const qreal lastB = (bd.lastBottom >= 0.0) ? bd.lastBottom
                                                           : bd.top + bd.headerHeight;
                const qreal sepLine = qMax(lastB + 16.0 + sd.pillHeight * 0.5,
                                           bd.top + bd.headerHeight + 10.0 + sd.pillHeight * 0.5);
                sd.y = sepLine;
                bd.seps.append(sd);
                const qreal sepBottom = qMax(sepLine + sd.pillHeight * 0.5, sepLine + 1.0);
                bd.lastBottom = qMax(bd.lastBottom, sepBottom);
                touchBottom(sepBottom);
                cursorY = sepBottom + 16.0;
                activationCursorY = qMax(activationCursorY, sepBottom);
            }
        } else if (ev.type == SeqRawEvent::BlockEnd) {
            if (!blockStack.isEmpty()) {
                const int idx = blockStack.last();
                blockStack.removeLast();
                finalizeBlock(idx);
                cursorY = blocks.at(idx).bottom + 16.0;
                activationCursorY = qMax(activationCursorY, blocks.at(idx).bottom);
            }
        } else if (ev.type == SeqRawEvent::Activate) {
            if (ev.from >= 0 && ev.from < n)
                openActivation(ev.from, qMax(activationCursorY, minTopY));
        } else if (ev.type == SeqRawEvent::Deactivate) {
            if (ev.from >= 0 && ev.from < n)
                closeActivation(ev.from, qMax(activationCursorY, minTopY));
        }
    }
    while (!blockStack.isEmpty()) {
        const int idx = blockStack.last();
        blockStack.removeLast();
        finalizeBlock(idx);
        cursorY = blocks.at(idx).bottom + 16.0;
        activationCursorY = qMax(activationCursorY, blocks.at(idx).bottom);
    }
    int autoClosedActivations = 0;
    for (int oi = openActIdx.size() - 1; oi >= 0; --oi) {
        const int idx = openActIdx.at(oi);
        activations[idx].bottom = qMax(activationCursorY,
                                       activations.at(idx).top + 10.0);
        ++autoClosedActivations;
    }
    openActIdx.clear();

    const qreal bottomBoxTop = cursorY;
    const qreal contentBottom = bottomBoxTop + boxH;

    qreal contentMinX = 0.0;
    qreal contentMaxX = 0.0;
    bool hasX = false;
    auto includeXRange = [&](qreal l, qreal r) {
        if (!hasX) {
            contentMinX = l;
            contentMaxX = r;
            hasX = true;
        } else {
            contentMinX = qMin(contentMinX, l);
            contentMaxX = qMax(contentMaxX, r);
        }
    };
    for (int i = 0; i < n; ++i) {
        includeXRange(xs.at(i) - participants.at(i).boxSize.width() / 2.0,
                      xs.at(i) + participants.at(i).boxSize.width() / 2.0);
    }
    for (const SeqMessageDraw& md : msgDraws) {
        if (md.self) {
            includeXRange(xs.at(md.from), xs.at(md.from) + md.loopW);
            if (md.plateWidth > 0.0)
                includeXRange(md.labelRect.left(), md.labelRect.right());
        } else {
            includeXRange(qMin(xs.at(md.from), xs.at(md.to)),
                          qMax(xs.at(md.from), xs.at(md.to)));
            if (md.plateWidth > 0.0)
                includeXRange(md.labelRect.left(), md.labelRect.right());
        }
    }
    for (const SeqNoteDraw& nd : noteDraws)
        includeXRange(nd.rect.left(), nd.rect.right());
    for (const SeqBlockDraw& b : blocks)
        includeXRange(b.rect.left(), b.rect.right());
    if (!hasX)
        return failure(QStringLiteral("时序图布局失败"));
    if (!titleLines.isEmpty()) {
        qreal titleW = 0.0;
        for (const QString& line : titleLines)
            titleW = qMax(titleW, titleFm.horizontalAdvance(line));
        const qreal center = (contentMinX + contentMaxX) / 2.0;
        const qreal half = qMax((contentMaxX - contentMinX) / 2.0, titleW / 2.0 + 8.0);
        contentMinX = center - half;
        contentMaxX = center + half;
    }

    QRectF bounds(contentMinX, 0.0, contentMaxX - contentMinX, contentBottom);
    if (!bounds.isValid())
        return failure(QStringLiteral("时序图布局失败"));

    const qreal margin = 16.0;
    const qreal logicalW = qCeil(bounds.width() + 2.0 * margin);
    const qreal logicalH = qCeil(bounds.height() + 2.0 * margin);
    const qreal dx = margin - bounds.left();
    const qreal dy = margin - bounds.top();

    if (gAudit.enabled) {
        gAudit.nodeRects.clear();
        gAudit.labelRects.clear();
        gAudit.seqLabelRects.clear();
        gAudit.seqCardRects.clear();
        gAudit.seqBlockRects.clear();
        gAudit.seqNoteRects.clear();
        gAudit.seqAutoClosedActivations = 0;
        gAudit.seqNumberedMessages = 0;
        gAudit.seqMaxCardLines = 0;
        gAudit.seqMaxLabelLines = 0;
        gAudit.seqMaxCardWidth = 0.0;
        gAudit.seqMaxLabelWidth = 0.0;
        gAudit.seqCanvasRect = QRectF(0.0, 0.0, logicalW, logicalH);
        gAudit.seqLogicalW = logicalW;
        gAudit.seqParticipants = n;
        gAudit.seqBlocks = blocks.size();
        gAudit.seqNotes = noteDraws.size();
        gAudit.seqActivations = activations.size();
        gAudit.seqAutoClosedActivations = autoClosedActivations;
        auto toCanvas = [&](const QRectF& r) { return r.translated(dx, dy); };
        for (int i = 0; i < n; ++i) {
            const SeqParticipant& part = participants.at(i);
            gAudit.seqMaxCardWidth = qMax(gAudit.seqMaxCardWidth, part.boxSize.width());
            gAudit.seqMaxCardLines = qMax(gAudit.seqMaxCardLines, int(part.lines.size()));
            const QRectF topR(xs.at(i) - part.boxSize.width() / 2.0, topCardY,
                              part.boxSize.width(), boxH);
            const QRectF botR(xs.at(i) - part.boxSize.width() / 2.0, bottomBoxTop,
                              part.boxSize.width(), boxH);
            gAudit.seqCardRects.append(toCanvas(topR));
            gAudit.seqCardRects.append(toCanvas(botR));
        }
        gAudit.nodeRects = gAudit.seqCardRects;
        for (const SeqMessageDraw& md : msgDraws) {
            if (md.number > 0)
                ++gAudit.seqNumberedMessages;
            gAudit.seqMaxLabelLines = qMax(gAudit.seqMaxLabelLines, int(md.lines.size()));
            gAudit.seqMaxLabelWidth = qMax(gAudit.seqMaxLabelWidth, md.textWidth);
            if (md.plateWidth > 0.0) {
                const QRectF r = toCanvas(md.labelRect);
                gAudit.seqLabelRects.append(r);
                gAudit.labelRects.append(r);
            }
        }
        for (const SeqNoteDraw& nd : noteDraws)
            gAudit.seqNoteRects.append(toCanvas(nd.rect));
        for (const SeqBlockDraw& b : blocks)
            gAudit.seqBlockRects.append(toCanvas(b.rect));
    }

    auto dashedPen = [](const QColor& color, qreal width, qreal dash, qreal gap) {
        QPen pen(color, width, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
        pen.setDashPattern(QVector<qreal>() << dash << gap);
        return pen;
    };
    auto notePath = [](const QRectF& r, qreal radius, qreal fold) {
        const qreal l = r.left();
        const qreal t = r.top();
        const qreal rr = r.right();
        const qreal b = r.bottom();
        const qreal rad = qMin(radius, qMin(r.width(), r.height()) / 2.0);
        const qreal f = qMin(fold, qMin(r.width(), r.height()) * 0.35);
        QPainterPath path;
        path.moveTo(l + rad, t);
        path.lineTo(rr - f, t);
        path.lineTo(rr, t + f);
        path.lineTo(rr, b - rad);
        path.quadTo(rr, b, rr - rad, b);
        path.lineTo(l + rad, b);
        path.quadTo(l, b, l, b - rad);
        path.lineTo(l, t + rad);
        path.quadTo(l, t, l + rad, t);
        path.closeSubpath();
        return path;
    };

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        p.translate(dx, dy);

        QVector<int> blockOrder;
        blockOrder.reserve(blocks.size());
        for (int i = 0; i < blocks.size(); ++i)
            blockOrder.append(i);
        std::sort(blockOrder.begin(), blockOrder.end(), [&](int a, int b) {
            return blocks.at(a).depth < blocks.at(b).depth;
        });

        // 组合片段极浅底色：先于生命线绘制，不遮挡内容；嵌套逐层加深。
        for (int bi : blockOrder) {
            const SeqBlockDraw& b = blocks.at(bi);
            const qreal tint = qBound<qreal>(0.35, 0.50 + 0.12 * b.depth, 0.85);
            const QColor fill = mixColor(pal.background, pal.frameTagFill, tint);
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawRoundedRect(b.rect, kSeqBlockRadius, kSeqBlockRadius);
            p.restore();
        }

        // 生命线：细虚线连接上下参与者卡片。
        for (int i = 0; i < n; ++i) {
            p.save();
            p.setPen(dashedPen(pal.lifeline, 1.2, 3.2, 3.0));
            p.setBrush(Qt::NoBrush);
            p.drawLine(QPointF(xs.at(i), topCardY + boxH),
                       QPointF(xs.at(i), bottomBoxTop));
            p.restore();
        }

        // 激活条：窄圆角竖条，嵌套层级右移并加深。
        for (const SeqActivationDraw& a : activations) {
            if (a.participant < 0 || a.participant >= n || a.bottom <= a.top)
                continue;
            const qreal cx = xs.at(a.participant) + a.level * 4.0;
            const QRectF bar(cx - kSeqActBarW / 2.0, a.top, kSeqActBarW, a.bottom - a.top);
            p.save();
            p.setBrush(mixColor(pal.nodeFill, pal.nodeBorder,
                                qBound<qreal>(0.30, 0.34 + 0.14 * a.level, 0.78)));
            p.setPen(QPen(pal.nodeBorder, 1.1));
            p.drawRoundedRect(bar, 4.0, 4.0);
            p.restore();
        }

        // 组合片段边框、胶囊标签、条件与分支分隔。
        for (int bi : blockOrder) {
            const SeqBlockDraw& b = blocks.at(bi);
            const QRectF r = b.rect;
            const QColor border = b.depth == 0 ? pal.frameBorder
                : mixColor(pal.frameBorder, pal.frameText,
                           qBound<qreal>(0.0, 0.30 * b.depth, 0.55));
            p.save();
            p.setBrush(Qt::NoBrush);
            if (b.depth % 2 == 0)
                p.setPen(dashedPen(border, 1.8, 3.0, 2.6));
            else
                p.setPen(QPen(border, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawRoundedRect(r, kSeqBlockRadius, kSeqBlockRadius);
            p.restore();

            const qreal tagW = b.tagWidth;
            const QRectF tagRect(r.left() + 10.0, r.top() + (b.headerHeight - tagH) / 2.0,
                                 tagW, tagH);
            p.save();
            p.setBrush(pal.frameTagFill);
            p.setPen(QPen(pal.frameTagBorder, 1.2));
            p.drawRoundedRect(tagRect, 8.0, 8.0);
            p.restore();
            drawTextLines(p, tagRect, QStringList() << b.kind, tagFont, pal.frameText,
                          Qt::AlignHCenter, lh);

            if (!b.conditionLines.isEmpty()) {
                const qreal condH = b.conditionLines.size() * lh;
                const qreal condLeft = tagRect.right() + 10.0;
                const qreal condW = qMax<qreal>(10.0, r.right() - 10.0 - condLeft);
                const qreal condTop = r.top() + (b.headerHeight - condH) / 2.0;
                drawTextLines(p, QRectF(condLeft, condTop, condW, condH),
                              b.conditionLines, msgFont, pal.frameText, Qt::AlignLeft, lh);
            }

            for (const SeqSepDraw& sep : b.seps) {
                p.save();
                p.setPen(dashedPen(border, 1.4, 3.0, 2.6));
                p.drawLine(QPointF(r.left() + 9.0, sep.y), QPointF(r.right() - 9.0, sep.y));
                p.restore();
                if (!sep.lines.isEmpty()) {
                    const QRectF pill(r.center().x() - sep.pillWidth / 2.0,
                                      sep.y - sep.pillHeight / 2.0,
                                      sep.pillWidth, sep.pillHeight);
                    p.save();
                    p.setBrush(pal.frameTagFill);
                    p.setPen(QPen(pal.frameTagBorder, 1.1));
                    p.drawRoundedRect(pill, 7.0, 7.0);
                    p.restore();
                    drawTextLines(p, pill.adjusted(2.0, 0.0, -2.0, 0.0), sep.lines, msgFont,
                                  pal.frameText, Qt::AlignHCenter, sep.lineHeight);
                }
            }
        }

        auto activeBarAt = [&](int participant, qreal y) -> const SeqActivationDraw* {
            const SeqActivationDraw* best = nullptr;
            for (const SeqActivationDraw& a : activations) {
                if (a.participant != participant)
                    continue;
                if (y + 0.5 < a.top || y - 0.5 > a.bottom)
                    continue;
                if (!best || a.level > best->level)
                    best = &a;
            }
            return best;
        };

        // 消息线、箭头与浅底标签盘（含自动编号徽标）。
        for (const SeqMessageDraw& md : msgDraws) {
            const QPen pen = md.dotted ? dashedPen(pal.line, kSeqMsgLineW, 2.4, 2.2)
                                       : QPen(pal.line, kSeqMsgLineW, Qt::SolidLine,
                                              Qt::RoundCap, Qt::RoundJoin);
            QPointF tip;
            QPointF fromPoint;
            if (md.self) {
                const qreal x = xs.at(md.from);
                const qreal loopRight = x + md.loopW;
                const SeqActivationDraw* bar = activeBarAt(md.from, (md.loopTop + md.loopBottom) / 2.0);
                qreal startX = x;
                if (bar)
                    startX = x + bar->level * 4.0 + kSeqActBarW / 2.0;
                if (startX > loopRight - 12.0)
                    startX = loopRight - 12.0;
                const QVector<QPointF> pts = QVector<QPointF>()
                    << QPointF(startX, md.loopTop) << QPointF(loopRight, md.loopTop)
                    << QPointF(loopRight, md.loopBottom) << QPointF(startX, md.loopBottom);
                const QPainterPath path = roundedPolylinePath(pts, 7.0);
                p.save();
                p.setPen(pen);
                p.setBrush(Qt::NoBrush);
                p.drawPath(path);
                p.restore();
                tip = QPointF(startX, md.loopBottom);
                fromPoint = QPointF(startX + 14.0, md.loopBottom);
            } else {
                fromPoint = QPointF(xs.at(md.from), md.arrowY);
                tip = QPointF(xs.at(md.to), md.arrowY);
                const qreal dir = (xs.at(md.to) >= xs.at(md.from)) ? 1.0 : -1.0;
                const SeqActivationDraw* srcBar = activeBarAt(md.from, md.arrowY);
                if (srcBar)
                    fromPoint.setX(xs.at(md.from) + srcBar->level * 4.0
                                   + dir * kSeqActBarW / 2.0);
                const SeqActivationDraw* dstBar = activeBarAt(md.to, md.arrowY);
                if (dstBar)
                    tip.setX(xs.at(md.to) + dstBar->level * 4.0
                             - dir * kSeqActBarW / 2.0);
                p.save();
                p.setPen(pen);
                p.setBrush(Qt::NoBrush);
                p.drawLine(fromPoint, tip);
                p.restore();
            }
            if (md.head == SeqHead::Filled)
                drawFilledArrow(p, tip, fromPoint, pal.arrow, kSeqArrowSize);
            else if (md.head == SeqHead::Cross)
                drawCrossMarker(p, tip, fromPoint, pal.arrow, 10.0);
            else if (md.head == SeqHead::Async)
                drawOpenArrow(p, tip, fromPoint, pal.arrow, kSeqArrowSize);

            if (md.plateWidth > 0.0) {
                p.save();
                p.setBrush(pal.edgeLabelFill);
                p.setPen(QPen(pal.edgeLabelBorder, 1.0));
                p.drawRoundedRect(md.labelRect.adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
                p.restore();
                qreal textLeft = md.labelRect.left() + kSeqPlatePadX;
                if (md.number > 0) {
                    const qreal cx = md.labelRect.left() + kSeqPlatePadX + kSeqBadgeD / 2.0;
                    const qreal cy = md.labelRect.center().y();
                    p.save();
                    p.setPen(Qt::NoPen);
                    p.setBrush(pal.nodeBorder);
                    p.drawEllipse(QPointF(cx, cy), kSeqBadgeD / 2.0, kSeqBadgeD / 2.0);
                    p.setFont(badgeFont);
                    p.setPen(pal.background);
                    p.drawText(QRectF(cx - kSeqBadgeD / 2.0, cy - kSeqBadgeD / 2.0,
                                      kSeqBadgeD, kSeqBadgeD),
                               Qt::AlignCenter, QString::number(md.number));
                    p.restore();
                    textLeft += kSeqBadgeD + (md.lines.isEmpty() ? 0.0 : 6.0);
                }
                if (!md.lines.isEmpty()) {
                    drawTextLines(p, QRectF(textLeft, md.labelRect.top(), md.textWidth,
                                            md.labelRect.height()),
                                  md.lines, msgFont, pal.edgeLabelText, Qt::AlignHCenter,
                                  md.lineHeight);
                }
            }
        }

        // 便签：圆角卡片 + 柔和阴影 + 右上折角。
        for (const SeqNoteDraw& nd : noteDraws) {
            const QRectF r = nd.rect;
            const qreal fold = 11.0;
            const QPainterPath path = notePath(r, 6.0, fold);
            drawSoftShadow(p, path, pal.dark);
            p.save();
            p.setBrush(pal.noteFill);
            p.setPen(QPen(pal.noteBorder, kNodeBorderWidth));
            p.drawPath(path);
            p.restore();
            if (r.width() > fold * 2.4 && r.height() > fold * 2.0) {
                QPolygonF flap;
                flap << QPointF(r.right() - fold, r.top())
                     << QPointF(r.right(), r.top() + fold)
                     << QPointF(r.right() - fold, r.top() + fold);
                p.save();
                p.setBrush(mixColor(pal.noteFill, pal.noteBorder, 0.30));
                p.setPen(QPen(pal.noteBorder, 1.0));
                p.drawPolygon(flap);
                p.restore();
            }
            if (!nd.lines.isEmpty()) {
                const QRectF tr = r.adjusted(kSeqNotePadX, kSeqNotePadY,
                                             -kSeqNotePadX, -kSeqNotePadY);
                drawTextLines(p, tr, nd.lines, msgFont, pal.noteText, Qt::AlignHCenter,
                              nd.lineHeight);
            }
        }

        // 参与者卡片（顶部 + 底部镜像）：圆角 8px、柔和阴影、顶部角色色条、actor 头像。
        auto drawParticipantRow = [&](qreal topY) {
            for (int i = 0; i < n; ++i) {
                const SeqParticipant& part = participants.at(i);
                const qreal w = part.boxSize.width();
                const QRectF r(xs.at(i) - w / 2.0, topY, w, boxH);
                QPainterPath boxPath;
                boxPath.addRoundedRect(r, kSeqCardRadius, kSeqCardRadius);
                drawSoftShadow(p, boxPath, pal.dark);
                p.save();
                p.setBrush(pal.actorFill);
                p.setPen(QPen(pal.actorBorder, kNodeBorderWidth));
                p.drawPath(boxPath);
                p.restore();

                const QColor accent = seqRoleAccent(pal, i);
                p.save();
                p.setClipPath(boxPath);
                p.setPen(Qt::NoPen);
                p.setBrush(accent);
                p.drawRect(QRectF(r.left(), r.top(), r.width(), 4.0));
                p.restore();

                qreal textLeft = r.left() + cardPadX;
                const qreal textRight = r.right() - cardPadX;
                if (part.actor) {
                    const qreal acx = r.left() + cardPadX + actorIconD / 2.0;
                    const qreal acy = r.center().y() + 1.0;
                    p.save();
                    p.setPen(QPen(accent, 1.2));
                    p.setBrush(mixColor(pal.actorFill, accent, 0.14));
                    p.drawEllipse(QPointF(acx, acy), actorIconD / 2.0, actorIconD / 2.0);
                    p.setBrush(accent);
                    p.setPen(Qt::NoPen);
                    p.drawEllipse(QPointF(acx, acy - 3.2), 3.1, 3.1);
                    p.setBrush(Qt::NoBrush);
                    p.setPen(QPen(accent, 2.2, Qt::SolidLine, Qt::RoundCap));
                    p.drawArc(QRectF(acx - 5.4, acy + 1.2, 10.8, 8.4), 0, 180 * 16);
                    p.restore();
                    textLeft += actorIconD + actorIconGap;
                }
                if (!part.lines.isEmpty()) {
                    drawTextLines(p, QRectF(textLeft, r.top() + 3.0,
                                            qMax<qreal>(1.0, textRight - textLeft),
                                            r.height() - 3.0),
                                  part.lines, partFont, pal.actorText, Qt::AlignHCenter,
                                  part.lineHeight);
                }
            }
        };
        drawParticipantRow(topCardY);
        drawParticipantRow(bottomBoxTop);

        // 生命线两端连接圆点。
        for (int i = 0; i < n; ++i) {
            const QColor accent = seqRoleAccent(pal, i);
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            p.drawEllipse(QPointF(xs.at(i), topCardY + boxH), 3.0, 3.0);
            p.drawEllipse(QPointF(xs.at(i), bottomBoxTop), 3.0, 3.0);
            p.restore();
        }

        // 居中标题。
        if (!titleLines.isEmpty()) {
            const QRectF tr(contentMinX, 0.0, contentMaxX - contentMinX,
                            titleLines.size() * titleLh);
            drawTextLines(p, tr, titleLines, titleFont, pal.text, Qt::AlignHCenter, titleLh);
        }
    });
}

// ---------------------------------------------------------------------------
// Gantt（甘特图）
// ---------------------------------------------------------------------------

struct GanttDatePattern {
    QRegularExpression re;
    QVector<QChar> parts;
    bool valid = false;
};

GanttDatePattern buildGanttDatePattern(const QString& fmt)
{
    GanttDatePattern pat;
    QString pattern = QStringLiteral("^");
    int i = 0;
    while (i < fmt.size()) {
        if (fmt.mid(i, 4).compare(QStringLiteral("YYYY"), Qt::CaseInsensitive) == 0) {
            pattern += QStringLiteral("(\\d{4})");
            pat.parts.append(QLatin1Char('Y'));
            i += 4;
        } else if (fmt.mid(i, 2).compare(QStringLiteral("YY"), Qt::CaseInsensitive) == 0) {
            pattern += QStringLiteral("(\\d{2})");
            pat.parts.append(QLatin1Char('y'));
            i += 2;
        } else if (fmt.mid(i, 2).compare(QStringLiteral("MM"), Qt::CaseInsensitive) == 0) {
            pattern += QStringLiteral("(\\d{1,2})");
            pat.parts.append(QLatin1Char('M'));
            i += 2;
        } else if (fmt.mid(i, 2).compare(QStringLiteral("DD"), Qt::CaseInsensitive) == 0) {
            pattern += QStringLiteral("(\\d{1,2})");
            pat.parts.append(QLatin1Char('D'));
            i += 2;
        } else if (fmt.at(i) == QLatin1Char('M')) {
            pattern += QStringLiteral("(\\d{1,2})");
            pat.parts.append(QLatin1Char('M'));
            ++i;
        } else if (fmt.at(i) == QLatin1Char('D')) {
            pattern += QStringLiteral("(\\d{1,2})");
            pat.parts.append(QLatin1Char('D'));
            ++i;
        } else if (fmt.at(i).isSpace()) {
            pattern += QStringLiteral("\\s*");
            ++i;
        } else {
            const QChar c = fmt.at(i);
            if (c == QLatin1Char('-') || c == QLatin1Char('/') || c == QLatin1Char('.'))
                pattern += QStringLiteral("[-/.]");
            else
                pattern += QRegularExpression::escape(QString(c));
            ++i;
        }
    }
    pattern += QStringLiteral("$");
    pat.re = QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption);
    pat.valid = pat.re.isValid() && !pat.parts.isEmpty();
    return pat;
}

bool parseGanttDate(const QString& raw, const QVector<GanttDatePattern>& patterns, QDate& out)
{
    const QString tok = raw.trimmed();
    for (const GanttDatePattern& pat : patterns) {
        if (!pat.valid)
            continue;
        const QRegularExpressionMatch m = pat.re.match(tok);
        if (!m.hasMatch())
            continue;
        int year = 0;
        int month = 0;
        int day = 0;
        bool ok = true;
        for (int i = 0; i < pat.parts.size(); ++i) {
            const int v = m.captured(i + 1).toInt(&ok);
            if (!ok)
                break;
            switch (pat.parts.at(i).unicode()) {
            case 'Y': year = v; break;
            case 'y': year = 2000 + v; break;
            case 'M': month = v; break;
            case 'D': day = v; break;
            default: break;
            }
        }
        if (!ok)
            continue;
        const QDate d(year, month, day);
        if (d.isValid()) {
            out = d;
            return true;
        }
    }
    return false;
}

bool parseGanttDuration(const QString& raw, qreal& days)
{
    static const QRegularExpression re(QStringLiteral("^\\s*(\\d+(?:\\.\\d+)?)\\s*([dDwWhHmM]?)\\s*$"));
    const QRegularExpressionMatch m = re.match(raw);
    if (!m.hasMatch())
        return false;
    const qreal v = m.captured(1).toDouble();
    const QString unit = m.captured(2).toLower();
    if (unit.isEmpty() || unit == QLatin1String("d"))
        days = v;
    else if (unit == QLatin1String("w"))
        days = v * 7.0;
    else if (unit == QLatin1String("h"))
        days = v / 24.0;
    else if (unit == QLatin1String("m"))
        days = v / 1440.0;
    else
        return false;
    return std::isfinite(days) && days >= 0.0;
}

QStringList splitGanttFields(const QString& raw)
{
    QStringList out;
    QString cur;
    bool inQuote = false;
    for (int i = 0; i < raw.size(); ++i) {
        const QChar ch = raw.at(i);
        if (ch == QLatin1Char('"') && (i == 0 || raw.at(i - 1) != QLatin1Char('\\'))) {
            inQuote = !inQuote;
            cur += ch;
        } else if (!inQuote && ch == QLatin1Char(',')) {
            const QString part = cur.trimmed();
            if (!part.isEmpty())
                out.append(part);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    const QString tail = cur.trimmed();
    if (!tail.isEmpty())
        out.append(tail);
    return out;
}

QString formatGanttAxisDate(const QDate& d, const QString& axisFormat, const QString& fallback)
{
    QString fmt = axisFormat.trimmed();
    if (fmt.isEmpty())
        fmt = fallback;
    static const char* const kMonthsShort[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                               "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const char* const kMonthsLong[] = {"January", "February", "March", "April", "May",
                                              "June", "July", "August", "September", "October",
                                              "November", "December"};
    QString out;
    for (int i = 0; i < fmt.size(); ++i) {
        const QChar ch = fmt.at(i);
        if (ch == QLatin1Char('%') && i + 1 < fmt.size()) {
            const QChar c = fmt.at(++i);
            if (c == QLatin1Char('%'))
                out += QLatin1Char('%');
            else if (c == QLatin1Char('Y'))
                out += QString::number(d.year());
            else if (c == QLatin1Char('y'))
                out += QStringLiteral("%1").arg(d.year() % 100, 2, 10, QLatin1Char('0'));
            else if (c == QLatin1Char('m'))
                out += QStringLiteral("%1").arg(d.month(), 2, 10, QLatin1Char('0'));
            else if (c == QLatin1Char('d'))
                out += QStringLiteral("%1").arg(d.day(), 2, 10, QLatin1Char('0'));
            else if (c == QLatin1Char('e'))
                out += QString::number(d.day());
            else if (c == QLatin1Char('b'))
                out += QString::fromLatin1(kMonthsShort[d.month() - 1]);
            else if (c == QLatin1Char('B'))
                out += QString::fromLatin1(kMonthsLong[d.month() - 1]);
            else {
                out += QLatin1Char('%');
                out += c;
            }
        } else {
            out += ch;
        }
    }
    return out;
}

struct GanttTask {
    QString name;
    QString id;
    bool done = false;
    bool active = false;
    bool crit = false;
    bool milestone = false;
    int section = 0;
    bool hasExplicitStart = false;
    QDate startDate;
    QStringList afterIds;
    qreal spanDays = 0.0;
    bool resolved = false;
    qreal startJD = 0.0;
    qreal endJD = 0.0;
    WrappedText nameWt;
    WrappedText rightWt;
    bool labelInside = false;
    qreal rowY = 0.0;
    qreal rowH = 34.0;
};

struct GanttSection {
    QString name;
    QVector<int> tasks;
};

struct GanttBand {
    QString name;
    qreal y = 0.0;
    qreal h = 26.0;
};

QColor ganttTaskFill(const MermaidPalette& pal, const GanttTask& t)
{
    if (t.crit)
        return mixColor(pal.error, pal.background, pal.dark ? 0.55 : 0.80);
    if (t.active)
        return mixColor(pal.nodeBorder, pal.highlight, 0.35);
    if (t.done)
        return mixColor(pal.nodeFill, pal.mutedText, pal.dark ? 0.34 : 0.22);
    return mixColor(pal.nodeFill, pal.nodeBorder, pal.dark ? 0.40 : 0.26);
}

QColor ganttTaskBorder(const MermaidPalette& pal, const GanttTask& t)
{
    if (t.crit)
        return pal.error;
    if (t.active)
        return pal.highlight;
    if (t.done)
        return mixColor(pal.mutedText, pal.line, 0.35);
    return pal.nodeBorder;
}

MermaidResult renderGantt(const QStringList& lines, int headerIndex, const MermaidStyle& st)
{
    QString title;
    QString dateFormat = QStringLiteral("YYYY-MM-DD");
    bool dateFormatSet = false;
    QString axisFormat;
    bool todayMarkerOn = true;

    // 先扫描 dateFormat，保证指令写在任务之后也能统一生效。
    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (isFlowKeyword(t, QStringLiteral("dateFormat"))) {
            const QString fmt = t.mid(10).trimmed();
            if (fmt.isEmpty())
                return failure(QStringLiteral("gantt dateFormat 不能为空"));
            dateFormat = fmt;
            dateFormatSet = true;
        }
    }
    QVector<GanttDatePattern> patterns;
    if (dateFormatSet) {
        patterns.append(buildGanttDatePattern(dateFormat));
    } else {
        patterns.append(buildGanttDatePattern(QStringLiteral("YYYY-MM-DD")));
        patterns.append(buildGanttDatePattern(QStringLiteral("YYYY/MM/DD")));
        patterns.append(buildGanttDatePattern(QStringLiteral("YYYYMMDD")));
    }

    QVector<GanttSection> sections;
    sections.append(GanttSection());
    QVector<GanttTask> tasks;
    QHash<QString, int> idIndex;

    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 4000)
            return failure(QStringLiteral("gantt 源码行数过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty())
            continue;
        if (isFlowKeyword(t, QStringLiteral("title"))) {
            title = stripOuterQuotes(t.mid(5).trimmed());
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("dateFormat")))
            continue;
        if (isFlowKeyword(t, QStringLiteral("axisFormat"))) {
            axisFormat = t.mid(10).trimmed();
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("todayMarker"))) {
            const QString arg = t.mid(11).trimmed();
            todayMarkerOn = !(arg.compare(QStringLiteral("off"), Qt::CaseInsensitive) == 0
                              || arg.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0);
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("excludes"))
            || isFlowKeyword(t, QStringLiteral("includes"))
            || isFlowKeyword(t, QStringLiteral("weekday"))
            || isFlowKeyword(t, QStringLiteral("inclusiveEndDates"))
            || isFlowKeyword(t, QStringLiteral("topAxis"))
            || isFlowKeyword(t, QStringLiteral("displayMode"))
            || isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr"))) {
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("section"))) {
            GanttSection sec;
            sec.name = stripOuterQuotes(t.mid(7).trimmed());
            sections.append(sec);
            continue;
        }

        int colon = -1;
        bool inQuote = false;
        for (int i = 0; i < t.size(); ++i) {
            const QChar ch = t.at(i);
            if (ch == QLatin1Char('"') && (i == 0 || t.at(i - 1) != QLatin1Char('\\'))) {
                inQuote = !inQuote;
            } else if (!inQuote && ch == QLatin1Char(':')) {
                colon = i;
                break;
            }
        }
        // 不含冒号且未识别的行按 Mermaid 指令容错忽略；含冒号则严格按任务解析。
        if (colon < 0)
            continue;
        const QString taskName = stripOuterQuotes(t.left(colon).trimmed());
        if (taskName.isEmpty())
            return failure(QStringLiteral("gantt 任务名称不能为空"));
        QStringList fields = splitGanttFields(t.mid(colon + 1));
        if (fields.isEmpty())
            return failure(QStringLiteral("gantt 任务行缺少字段：") + t);

        GanttTask task;
        task.name = taskName;
        task.section = sections.size() - 1;
        QStringList core;
        for (const QString& f : fields) {
            const QString low = f.trimmed().toLower();
            if (low == QLatin1String("done"))
                task.done = true;
            else if (low == QLatin1String("active"))
                task.active = true;
            else if (low == QLatin1String("crit"))
                task.crit = true;
            else if (low == QLatin1String("milestone"))
                task.milestone = true;
            else
                core.append(f);
        }
        if (core.size() != 2 && core.size() != 3)
            return failure(QStringLiteral("gantt 任务行格式无效（需要 2 或 3 个字段）：") + t);
        if (core.size() == 3) {
            task.id = stripOuterQuotes(core.at(0));
            if (task.id.isEmpty())
                return failure(QStringLiteral("gantt 任务 id 不能为空：") + t);
        } else {
            int seq = tasks.size() + 1;
            do {
                task.id = QStringLiteral("task%1").arg(seq++);
            } while (idIndex.contains(task.id));
        }
        const QString startTok = core.at(core.size() == 2 ? 0 : 1);
        const QString endTok = core.at(core.size() == 2 ? 1 : 2);

        const QString startTrim = startTok.trimmed();
        if (startTrim.compare(QStringLiteral("after"), Qt::CaseInsensitive) == 0
            || startTrim.startsWith(QStringLiteral("after "), Qt::CaseInsensitive)
            || startTrim.startsWith(QStringLiteral("after\t"), Qt::CaseInsensitive)) {
            const QString rest = startTrim.mid(5).trimmed();
            task.afterIds = rest.split(QRegularExpression(QStringLiteral("\\s+")),
                                       Qt::SkipEmptyParts);
            if (task.afterIds.isEmpty())
                return failure(QStringLiteral("gantt after 依赖缺少任务 id：") + t);
            task.hasExplicitStart = false;
        } else {
            QDate startDate;
            if (!parseGanttDate(startTrim, patterns, startDate))
                return failure(QStringLiteral("gantt 任务开始日期无效：") + startTok);
            task.startDate = startDate;
            task.hasExplicitStart = true;
        }

        QDate endDate;
        if (parseGanttDate(endTok, patterns, endDate)) {
            if (task.hasExplicitStart) {
                const qint64 span = task.startDate.daysTo(endDate);
                if (span < 0)
                    return failure(QStringLiteral("gantt 任务结束日期早于开始日期：") + t);
                task.spanDays = qreal(span);
            } else {
                return failure(QStringLiteral("gantt after 依赖任务需使用工期而非结束日期：") + t);
            }
        } else {
            qreal days = 0.0;
            if (!parseGanttDuration(endTok, days))
                return failure(QStringLiteral("gantt 任务工期或结束日期无效：") + endTok);
            task.spanDays = days;
        }
        if (task.milestone)
            task.spanDays = 0.0;

        if (idIndex.contains(task.id))
            return failure(QStringLiteral("gantt 任务 id 重复：") + task.id);
        const int idx = tasks.size();
        tasks.append(task);
        idIndex.insert(task.id, idx);
        sections.last().tasks.append(idx);
    }

    if (tasks.isEmpty())
        return failure(QStringLiteral("gantt 图中没有有效任务"));
    if (tasks.size() > 250)
        return failure(QStringLiteral("gantt 任务数量过多，无法渲染"));

    // 解析显式开始任务并迭代解析 after 依赖。
    for (GanttTask& t : tasks) {
        if (t.hasExplicitStart) {
            t.startJD = qreal(t.startDate.toJulianDay());
            t.endJD = t.startJD + t.spanDays;
            t.resolved = true;
        }
    }
    bool progress = true;
    int guard = 0;
    while (progress && guard++ <= tasks.size() + 2) {
        progress = false;
        for (GanttTask& t : tasks) {
            if (t.resolved)
                continue;
            bool allReady = true;
            qreal maxEnd = -1.0e18;
            for (const QString& dep : t.afterIds) {
                const auto it = idIndex.constFind(dep);
                if (it == idIndex.constEnd())
                    return failure(QStringLiteral("gantt 任务依赖不存在：") + dep);
                const GanttTask& ref = tasks.at(it.value());
                if (!ref.resolved) {
                    allReady = false;
                    break;
                }
                maxEnd = qMax(maxEnd, ref.endJD);
            }
            if (allReady) {
                t.startJD = maxEnd;
                t.endJD = t.startJD + t.spanDays;
                t.resolved = true;
                progress = true;
            }
        }
    }
    for (const GanttTask& t : tasks) {
        if (!t.resolved)
            return failure(QStringLiteral("gantt 任务依赖存在循环或无法解析：") + t.id);
    }

    qreal minJD = tasks.at(0).startJD;
    qreal maxJD = tasks.at(0).endJD;
    for (const GanttTask& t : tasks) {
        minJD = qMin(minJD, qMin(t.startJD, t.endJD));
        maxJD = qMax(maxJD, qMax(t.startJD, t.endJD));
    }
    const qreal domainStart = minJD - 0.5;
    const qreal domainEnd = qMax(maxJD + 0.5, domainStart + 1.0);
    const qreal domainDays = domainEnd - domainStart;
    QDate minDate = QDate::fromJulianDay(int(std::floor(minJD)));
    QDate maxDate = QDate::fromJulianDay(int(std::ceil(maxJD)));
    if (!minDate.isValid())
        minDate = QDate::fromJulianDay(int(std::round(minJD)));
    if (!maxDate.isValid() || maxDate < minDate)
        maxDate = minDate;
    const int calendarDays = int(minDate.daysTo(maxDate)) + 1;
    const qreal timelineW = qBound<qreal>(220.0, qreal(calendarDays) * 26.0, 560.0);
    const qreal dayWidth = timelineW / domainDays;

    const MermaidPalette pal = makeMermaidPalette(st);
    const qreal margin = 28.0;
    const QFont titleFont = makeFont(st, true, false, 2);
    const QFont taskFont = makeFont(st, false, false, -1);
    const QFont barFont = makeFont(st, false, false, -2);
    const QFont sectionFont = makeFont(st, true, false, -1);
    const QFont axisFont = makeFont(st, false, false, -2);
    const QFont headerFont = makeFont(st, true, false, -2);
    const QFontMetricsF taskFm(taskFont);
    const QFontMetricsF barFm(barFont);
    const QFontMetricsF axisFm(axisFont);

    qreal maxNameW = 0.0;
    for (const GanttTask& t : tasks)
        maxNameW = qMax(maxNameW, taskFm.horizontalAdvance(t.name));
    const qreal nameColW = qBound<qreal>(96.0, maxNameW + 18.0, 180.0);
    const qreal timelineX = margin + nameColW + 16.0;
    const qreal timelineRight = timelineX + timelineW;

    WrappedText titleWt;
    if (!title.isEmpty())
        titleWt = wrapText(title, titleFont, 560.0, 760.0);
    const qreal titleBlockH = titleWt.lines.isEmpty() ? 0.0 : (titleWt.height + 14.0);

    qreal rightReserve = 0.0;
    for (GanttTask& t : tasks) {
        t.nameWt = wrapText(t.name, taskFont, nameColW - 14.0, 360.0);
        const qreal x0 = timelineX + (t.startJD - domainStart) * dayWidth;
        const qreal x1 = timelineX + (t.endJD - domainStart) * dayWidth;
        if (t.milestone || t.spanDays <= 0.0) {
            t.labelInside = false;
            t.rightWt = wrapText(t.name, barFont, 140.0, 280.0);
            rightReserve = qMax(rightReserve, x0 + 10.0 + t.rightWt.maxWidth - timelineRight + 8.0);
        } else {
            const qreal actualW = qMax<qreal>(6.0, x1 - x0);
            if (barFm.horizontalAdvance(t.name) + 16.0 <= actualW) {
                t.labelInside = true;
            } else {
                t.labelInside = false;
                t.rightWt = wrapText(t.name, barFont, 140.0, 280.0);
                rightReserve = qMax(rightReserve,
                                    x0 + actualW + 8.0 + t.rightWt.maxWidth - timelineRight + 8.0);
            }
        }
        const qreal extraH = t.labelInside ? 0.0 : t.rightWt.height;
        t.rowH = qMax<qreal>(34.0, qMax(t.nameWt.height + 10.0, extraH + 10.0));
    }
    rightReserve = qMax<qreal>(0.0, rightReserve);

    const qreal contentW = nameColW + 16.0 + timelineW + rightReserve;
    const qreal axisH = 28.0;
    const qreal plotTop = margin + titleBlockH + axisH;

    QVector<GanttBand> bands;
    qreal curY = plotTop;
    for (GanttSection& sec : sections) {
        if (sec.tasks.isEmpty())
            continue;
        if (!sec.name.isEmpty()) {
            GanttBand band;
            band.name = sec.name;
            band.y = curY;
            band.h = 26.0;
            bands.append(band);
            curY += band.h + 6.0;
        }
        for (int ti : sec.tasks) {
            GanttTask& t = tasks[ti];
            t.rowY = curY;
            curY += t.rowH;
        }
        curY += 4.0;
    }
    const qreal plotBottom = curY > plotTop ? curY - 4.0 : plotTop;

    const int todayJd = QDate::currentDate().toJulianDay();
    const bool showToday = todayMarkerOn && todayJd >= minDate.toJulianDay()
                           && todayJd <= maxDate.toJulianDay();
    const qreal todayX = timelineX + (qreal(todayJd) + 0.5 - domainStart) * dayWidth;
    const qreal bottomExtra = showToday ? 24.0 : 0.0;

    // 日期刻度：按候选粒度（日/周/月）生成后按标签宽度贪心抽稀。
    QVector<QDate> candidates;
    if (calendarDays <= 60) {
        for (int i = 0; i < calendarDays; ++i)
            candidates.append(minDate.addDays(i));
    } else if (calendarDays <= 800) {
        for (int i = 0; i < calendarDays; i += 7)
            candidates.append(minDate.addDays(i));
    } else {
        const QDate first = minDate;
        candidates.append(first);
        QDate monthStart(first.year(), first.month(), 1);
        int guardMonths = 0;
        while (monthStart <= maxDate && guardMonths++ < 1200) {
            if (monthStart > first)
                candidates.append(monthStart);
            monthStart = monthStart.addMonths(1);
        }
    }
    const QString defaultTickFmt = calendarDays > 150 ? QStringLiteral("yyyy-MM")
                                                      : QStringLiteral("MM-dd");
    QVector<QDate> tickDates;
    qreal maxTickLabelW = 0.0;
    for (const QDate& d : candidates) {
        const QString label = formatGanttAxisDate(d, axisFormat, defaultTickFmt);
        maxTickLabelW = qMax(maxTickLabelW, axisFm.horizontalAdvance(label));
    }
    if (maxTickLabelW <= 0.0)
        maxTickLabelW = 48.0;
    qreal lastTickX = -1.0e18;
    for (const QDate& d : candidates) {
        const qreal x = timelineX + (qreal(d.toJulianDay()) - domainStart) * dayWidth;
        if (tickDates.isEmpty() || x - lastTickX >= maxTickLabelW + 16.0) {
            tickDates.append(d);
            lastTickX = x;
        }
    }

    const qreal logicalW = qCeil(qMax<qreal>(2.0 * margin + contentW,
                                             titleWt.maxWidth + 2.0 * margin));
    const qreal logicalH = qCeil(plotBottom + bottomExtra + margin);

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        if (!titleWt.lines.isEmpty()) {
            drawTextLines(p,
                          QRectF(margin, margin, logicalW - 2.0 * margin, titleWt.height),
                          titleWt.lines, titleFont, pal.text, Qt::AlignHCenter,
                          titleWt.lineHeight);
        }

        // 分区分隔带
        for (const GanttBand& band : bands) {
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(pal.subgraphFill);
            p.drawRoundedRect(QRectF(margin, band.y, contentW, band.h), 6.0, 6.0);
            p.setBrush(pal.nodeBorder);
            p.drawRoundedRect(QRectF(margin + 8.0, band.y + 6.0, 3.5, band.h - 12.0), 1.75,
                              1.75);
            p.setFont(sectionFont);
            p.setPen(pal.subgraphTitle);
            p.drawText(QRectF(margin + 18.0, band.y, contentW - 28.0, band.h),
                       int(Qt::AlignLeft) | int(Qt::AlignVCenter), band.name);
            p.restore();
        }

        // 行分隔线
        for (const GanttTask& t : tasks) {
            p.save();
            p.setPen(QPen(mixColor(pal.background, pal.line, pal.dark ? 0.20 : 0.12), 0.8));
            p.drawLine(QPointF(margin, t.rowY + t.rowH - 0.5),
                       QPointF(margin + contentW, t.rowY + t.rowH - 0.5));
            p.restore();
        }

        // 垂直网格线
        const QColor gridColor = mixColor(pal.background, pal.line, pal.dark ? 0.24 : 0.16);
        for (const QDate& d : tickDates) {
            const qreal x = timelineX + (qreal(d.toJulianDay()) - domainStart) * dayWidth;
            p.save();
            p.setPen(QPen(gridColor, 1.0));
            p.drawLine(QPointF(x, plotTop), QPointF(x, plotBottom));
            p.restore();
        }

        // 表头：任务列 + 日期刻度
        const qreal axisTextTop = plotTop - axisH + 4.0;
        p.save();
        p.setPen(QPen(mixColor(pal.line, pal.background, 0.55), 1.0));
        p.drawLine(QPointF(margin, plotTop - 0.5), QPointF(margin + contentW, plotTop - 0.5));
        p.setFont(headerFont);
        p.setPen(pal.mutedText);
        p.drawText(QRectF(margin, axisTextTop, nameColW, axisH - 4.0),
                   int(Qt::AlignLeft) | int(Qt::AlignVCenter), QStringLiteral("任务"));
        p.setFont(axisFont);
        for (const QDate& d : tickDates) {
            const QString label = formatGanttAxisDate(d, axisFormat, defaultTickFmt);
            const qreal tw = axisFm.horizontalAdvance(label);
            const qreal x = timelineX + (qreal(d.toJulianDay()) - domainStart) * dayWidth;
            const qreal tx = qBound(timelineX - 8.0, x - tw / 2.0,
                                    logicalW - margin - tw);
            p.setPen(pal.mutedText);
            p.drawText(QRectF(tx, axisTextTop, tw + 2.0, axisH - 4.0),
                       int(Qt::AlignLeft) | int(Qt::AlignVCenter), label);
        }
        p.restore();

        // 今天线（可选）
        if (showToday) {
            p.save();
            p.setPen(mermaidLinePen(withAlpha(pal.error, 170), 1.4, true));
            p.drawLine(QPointF(todayX, plotTop), QPointF(todayX, plotBottom));
            const QFont todayFont = makeFont(st, true, false, -4);
            const QFontMetricsF tfm(todayFont);
            const QString todayText = QStringLiteral("今天");
            const qreal pillW = tfm.horizontalAdvance(todayText) + 14.0;
            const qreal pillH = 18.0;
            const qreal px = qBound(margin, todayX - pillW / 2.0, logicalW - margin - pillW);
            const QRectF pill(px, plotBottom + 4.0, pillW, pillH);
            p.setPen(QPen(pal.error, 1.0));
            p.setBrush(pal.edgeLabelFill);
            p.drawRoundedRect(pill, 6.0, 6.0);
            p.setFont(todayFont);
            p.setPen(pal.error);
            p.drawText(pill, int(Qt::AlignHCenter) | int(Qt::AlignVCenter), todayText);
            p.restore();
        }

        // 任务行
        for (const GanttTask& t : tasks) {
            const qreal rowCenter = t.rowY + t.rowH / 2.0;
            const QColor borderColor = ganttTaskBorder(pal, t);
            const QColor fillColor = ganttTaskFill(pal, t);

            // 左侧状态色条
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(borderColor);
            p.drawRoundedRect(QRectF(margin, rowCenter - 6.0, 4.0, 12.0), 2.0, 2.0);
            p.restore();

            // 左侧任务名称列
            drawTextLines(p, QRectF(margin + 12.0, t.rowY, nameColW - 14.0, t.rowH),
                          t.nameWt.lines, taskFont, pal.text, Qt::AlignLeft, t.nameWt.lineHeight);

            const qreal x0 = timelineX + (t.startJD - domainStart) * dayWidth;
            const qreal x1 = timelineX + (t.endJD - domainStart) * dayWidth;
            if (t.milestone || t.spanDays <= 0.0) {
                // 里程碑菱形
                const qreal r = 7.5;
                QPainterPath diamond;
                diamond.moveTo(x0, rowCenter - r);
                diamond.lineTo(x0 + r, rowCenter);
                diamond.lineTo(x0, rowCenter + r);
                diamond.lineTo(x0 - r, rowCenter);
                diamond.closeSubpath();
                drawSoftShadow(p, diamond, pal.dark);
                p.save();
                p.setBrush(t.crit ? mixColor(pal.error, pal.background, pal.dark ? 0.5 : 0.78)
                                  : pal.diamondFill);
                p.setPen(QPen(t.crit ? pal.error : pal.diamondBorder, 1.3));
                p.drawPath(diamond);
                p.restore();
                const QRectF labelRect(x0 + 11.0, rowCenter - t.rightWt.height / 2.0,
                                       t.rightWt.maxWidth + 2.0, t.rightWt.height);
                drawTextLines(p, labelRect, t.rightWt.lines, barFont, pal.text, Qt::AlignLeft,
                              t.rightWt.lineHeight);
            } else {
                const qreal barW = qMax<qreal>(6.0, x1 - x0);
                const qreal barH = 18.0;
                const QRectF bar(x0, rowCenter - barH / 2.0, barW, barH);
                QPainterPath barPath;
                const qreal radius = qMin<qreal>(6.0, barW / 2.0);
                barPath.addRoundedRect(bar, radius, radius);
                if (t.active) {
                    p.save();
                    p.setPen(Qt::NoPen);
                    p.setBrush(withAlpha(pal.highlight, pal.dark ? 55 : 38));
                    p.drawRoundedRect(bar.adjusted(-3.0, -3.0, 3.0, 3.0), radius + 3.0,
                                      radius + 3.0);
                    p.restore();
                }
                drawSoftShadow(p, barPath, pal.dark);
                p.save();
                p.setBrush(fillColor);
                p.setPen(QPen(borderColor, t.crit ? 1.4 : 1.2));
                p.drawPath(barPath);
                p.restore();
                if (t.labelInside) {
                    p.save();
                    p.setFont(barFont);
                    p.setPen(contrastInk(pal, fillColor));
                    p.drawText(bar.adjusted(7.0, 0.0, -7.0, 0.0),
                               int(Qt::AlignHCenter) | int(Qt::AlignVCenter), t.name);
                    p.restore();
                } else {
                    const QRectF labelRect(bar.right() + 8.0,
                                           rowCenter - t.rightWt.height / 2.0,
                                           t.rightWt.maxWidth + 2.0, t.rightWt.height);
                    drawTextLines(p, labelRect, t.rightWt.lines, barFont, pal.text,
                                  Qt::AlignLeft, t.rightWt.lineHeight);
                }
            }
        }
    });
}

// ---------------------------------------------------------------------------
// ER 图（erDiagram）
// ---------------------------------------------------------------------------

struct ErAttr {
    QString type;
    QString name;
    QString comment;
    bool pk = false;
    bool fk = false;
    WrappedText typeWt;
    WrappedText nameWt;
    WrappedText commentWt;
    qreal rowH = 24.0;
};

struct ErEntity {
    QString name;
    QVector<ErAttr> attrs;
    WrappedText headerWt;
    QSizeF size;
    QRectF rect;
    int layer = -1;
    int row = -1;
    qreal headerH = 34.0;
};

struct ErRel {
    int a = -1;
    int b = -1;
    QString leftToken;
    QString rightToken;
    QString label;
    bool dashed = false;
    int sideA = 0;
    int sideB = 0;
    int routeKind = 0;  // 0 Vertical, 1 Horizontal, 2 RowBelow, 3 Self
    int lane = 0;
    QPointF endA;
    QPointF endB;
    QPointF inA;
    QPointF inB;
    QVector<QPointF> pts;
    QPainterPath path;
    LabelBox labelBox;
};

struct ErPortReq {
    int rel = -1;
    bool isA = false;
    qreal otherCenter = 0.0;
};

int findUnquotedChar(const QString& s, QChar target, int from = 0)
{
    bool inQuote = false;
    QChar quoteChar;
    for (int i = from; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if ((ch == QLatin1Char('"') || ch == QLatin1Char('\''))
            && (i == 0 || s.at(i - 1) != QLatin1Char('\\'))) {
            if (!inQuote) {
                inQuote = true;
                quoteChar = ch;
            } else if (ch == quoteChar) {
                inQuote = false;
            }
            continue;
        }
        if (!inQuote && ch == target)
            return i;
    }
    return -1;
}

int findErOperator(const QString& s, QString& op)
{
    bool inQuote = false;
    QChar quoteChar;
    for (int i = 0; i + 1 < s.size(); ++i) {
        const QChar ch = s.at(i);
        if ((ch == QLatin1Char('"') || ch == QLatin1Char('\''))
            && (i == 0 || s.at(i - 1) != QLatin1Char('\\'))) {
            if (!inQuote) {
                inQuote = true;
                quoteChar = ch;
            } else if (ch == quoteChar) {
                inQuote = false;
            }
            continue;
        }
        if (inQuote)
            continue;
        const QChar next = s.at(i + 1);
        if ((ch == QLatin1Char('-') && next == QLatin1Char('-'))
            || (ch == QLatin1Char('.') && next == QLatin1Char('.'))) {
            op = s.mid(i, 2);
            return i;
        }
    }
    return -1;
}

QString erEntityDisplayName(const QString& raw, bool& ok)
{
    QString s = raw.trimmed();
    ok = false;
    if (s.isEmpty())
        return QString();
    const bool quoted = s.size() >= 2
                        && ((s.at(0) == QLatin1Char('"') && s.at(s.size() - 1) == QLatin1Char('"'))
                            || (s.at(0) == QLatin1Char('\'')
                                && s.at(s.size() - 1) == QLatin1Char('\'')));
    const QString name = stripOuterQuotes(s);
    if (name.isEmpty())
        return QString();
    if (!quoted && name.contains(QRegularExpression(QStringLiteral("\\s"))))
        return QString();
    ok = true;
    return name;
}

const QStringList& erCardinalityTokens()
{
    static const QStringList tokens = {
        QStringLiteral("}||"), QStringLiteral("}o{"), QStringLiteral("||"),
        QStringLiteral("|o"),  QStringLiteral("o|"),  QStringLiteral("}o"),
        QStringLiteral("o{"),  QStringLiteral("}|"),  QStringLiteral("|{")
    };
    return tokens;
}

bool splitErLeftEndpoint(const QString& raw, QString& name, QString& token)
{
    const QString s = raw.trimmed();
    for (const QString& tok : erCardinalityTokens()) {
        if (s.size() > tok.size() && s.endsWith(tok)) {
            const QString left = s.left(s.size() - tok.size()).trimmed();
            if (left.isEmpty())
                continue;
            bool ok = false;
            const QString n = erEntityDisplayName(left, ok);
            if (!ok)
                continue;
            name = n;
            token = tok;
            return true;
        }
    }
    return false;
}

bool splitErRightEndpoint(const QString& raw, QString& token, QString& name)
{
    const QString s = raw.trimmed();
    for (const QString& tok : erCardinalityTokens()) {
        if (s.size() > tok.size() && s.startsWith(tok)) {
            const QString right = s.mid(tok.size()).trimmed();
            if (right.isEmpty())
                continue;
            bool ok = false;
            const QString n = erEntityDisplayName(right, ok);
            if (!ok)
                continue;
            token = tok;
            name = n;
            return true;
        }
    }
    return false;
}

bool parseErAttribute(const QString& raw, ErAttr& out)
{
    QString s = raw.trimmed();
    int qpos = -1;
    QChar qch;
    for (int i = 0; i < s.size(); ++i) {
        if (s.at(i) == QLatin1Char('"') || s.at(i) == QLatin1Char('\'')) {
            qpos = i;
            qch = s.at(i);
            break;
        }
    }
    if (qpos >= 0) {
        int end = -1;
        for (int i = qpos + 1; i < s.size(); ++i) {
            if (s.at(i) == qch && s.at(i - 1) != QLatin1Char('\\')) {
                end = i;
                break;
            }
        }
        if (end < 0)
            return false;
        out.comment = s.mid(qpos + 1, end - qpos - 1).trimmed();
        s = (s.left(qpos) + QLatin1Char(' ') + s.mid(end + 1)).trimmed();
    }
    const QStringList toks = s.split(QRegularExpression(QStringLiteral("\\s+")),
                                     Qt::SkipEmptyParts);
    if (toks.size() < 2)
        return false;
    out.type = stripOuterQuotes(toks.at(0));
    out.name = stripOuterQuotes(toks.at(1));
    if (out.type.isEmpty() || out.name.isEmpty())
        return false;
    for (int i = 2; i < toks.size(); ++i) {
        const QStringList parts = toks.at(i).split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString& p : parts) {
            const QString up = p.trimmed().toUpper();
            if (up == QLatin1String("PK"))
                out.pk = true;
            else if (up == QLatin1String("FK"))
                out.fk = true;
        }
    }
    return true;
}

void drawErCardinality(QPainter& p, const QPointF& edgePoint, const QPointF& inward,
                       const QString& token, const MermaidPalette& pal)
{
    QPointF n = inward;
    if (!normalizeDir(n))
        n = QPointF(1.0, 0.0);
    const QPointF out = -n;
    const QPointF perp(-n.y(), n.x());
    const bool many = token.contains(QLatin1Char('{')) || token.contains(QLatin1Char('}'));
    const bool zero = token.contains(QLatin1Char('o'));
    const int bars = token.count(QLatin1Char('|'));
    p.save();
    p.setPen(QPen(pal.line, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    if (many) {
        const QPointF apex = edgePoint + out * 14.0;
        p.drawLine(apex, edgePoint + perp * 6.5);
        p.drawLine(apex, edgePoint);
        p.drawLine(apex, edgePoint - perp * 6.5);
    }
    auto drawBar = [&](qreal dist) {
        const QPointF c = edgePoint + out * dist;
        p.drawLine(c + perp * 6.0, c - perp * 6.0);
    };
    auto drawCircle = [&](qreal dist) {
        const QPointF c = edgePoint + out * dist;
        p.setBrush(pal.background);
        p.drawEllipse(c, 3.6, 3.6);
        p.setBrush(Qt::NoBrush);
    };
    if (many) {
        if (bars >= 1)
            drawBar(20.0);
        if (zero)
            drawCircle(20.0);
        if (bars >= 2)
            drawBar(25.0);
    } else if (zero && bars >= 1) {
        drawBar(8.0);
        drawCircle(18.0);
    } else if (zero) {
        drawCircle(7.0);
    } else if (bars >= 2) {
        drawBar(7.0);
        drawBar(12.5);
    } else if (bars == 1) {
        drawBar(8.0);
    }
    p.restore();
}

MermaidResult renderErDiagram(const QStringList& lines, int headerIndex,
                              const MermaidStyle& st)
{
    const MermaidPalette pal = makeMermaidPalette(st);
    QString title;
    QVector<ErEntity> entities;
    QHash<QString, int> entityIndex;
    QVector<ErRel> rels;
    int currentEntity = -1;

    auto ensureEntity = [&](const QString& name) -> int {
        const auto it = entityIndex.constFind(name);
        if (it != entityIndex.constEnd())
            return it.value();
        ErEntity e;
        e.name = name;
        const int idx = entities.size();
        entities.append(e);
        entityIndex.insert(name, idx);
        return idx;
    };

    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 4000)
            return failure(QStringLiteral("erDiagram 源码行数过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty())
            continue;

        if (currentEntity >= 0) {
            const int closePos = findUnquotedChar(t, QLatin1Char('}'));
            if (closePos >= 0) {
                const QString before = t.left(closePos).trimmed();
                if (!before.isEmpty()) {
                    ErAttr attr;
                    if (!parseErAttribute(before, attr))
                        return failure(QStringLiteral("erDiagram 实体属性格式无效：") + t);
                    entities[currentEntity].attrs.append(attr);
                }
                currentEntity = -1;
                continue;
            }
            if (t.startsWith(QStringLiteral("<<")) || t.startsWith(QStringLiteral("::")))
                continue;
            ErAttr attr;
            if (!parseErAttribute(t, attr))
                return failure(QStringLiteral("erDiagram 实体属性格式无效：") + t);
            if (entities.at(currentEntity).attrs.size() >= 80)
                return failure(QStringLiteral("erDiagram 实体属性过多，无法渲染"));
            entities[currentEntity].attrs.append(attr);
            continue;
        }

        if (isFlowKeyword(t, QStringLiteral("title"))) {
            title = stripOuterQuotes(t.mid(5).trimmed());
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("direction"))
            || isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr"))
            || isFlowKeyword(t, QStringLiteral("classDef"))
            || isFlowKeyword(t, QStringLiteral("class"))
            || isFlowKeyword(t, QStringLiteral("style"))
            || isFlowKeyword(t, QStringLiteral("linkStyle"))) {
            continue;
        }

        QString op;
        const int opPos = findErOperator(t, op);
        if (opPos >= 0) {
            const QString leftRaw = t.left(opPos).trimmed();
            QString rightRaw = t.mid(opPos + 2).trimmed();
            QString label;
            const int colonPos = findUnquotedChar(rightRaw, QLatin1Char(':'));
            if (colonPos >= 0) {
                label = stripOuterQuotes(rightRaw.mid(colonPos + 1).trimmed());
                rightRaw = rightRaw.left(colonPos).trimmed();
            }
            QString aName, leftTok, rightTok, bName;
            if (!splitErLeftEndpoint(leftRaw, aName, leftTok)
                || !splitErRightEndpoint(rightRaw, rightTok, bName))
                return failure(QStringLiteral("erDiagram 关系行格式无效：") + t);
            const int ai = ensureEntity(aName);
            const int bi = ensureEntity(bName);
            if (entities.size() > 80)
                return failure(QStringLiteral("erDiagram 实体数量过多，无法渲染"));
            ErRel rel;
            rel.a = ai;
            rel.b = bi;
            rel.leftToken = leftTok;
            rel.rightToken = rightTok;
            rel.label = label;
            rel.dashed = (op == QLatin1String(".."));
            if (rels.size() >= 200)
                return failure(QStringLiteral("erDiagram 关系数量过多，无法渲染"));
            rels.append(rel);
            continue;
        }

        const int bracePos = findUnquotedChar(t, QLatin1Char('{'));
        if (bracePos >= 0) {
            const QString leftRaw = t.left(bracePos).trimmed();
            bool nameOk = false;
            const QString eName = erEntityDisplayName(leftRaw, nameOk);
            if (!nameOk)
                return failure(QStringLiteral("erDiagram 实体名称无效：") + t);
            const int idx = ensureEntity(eName);
            if (entities.size() > 80)
                return failure(QStringLiteral("erDiagram 实体数量过多，无法渲染"));
            const QString rest = t.mid(bracePos + 1).trimmed();
            const int closePos = findUnquotedChar(rest, QLatin1Char('}'));
            if (closePos >= 0) {
                const QString inner = rest.left(closePos).trimmed();
                if (!inner.isEmpty()) {
                    ErAttr attr;
                    if (!parseErAttribute(inner, attr))
                        return failure(QStringLiteral("erDiagram 实体属性格式无效：") + t);
                    entities[idx].attrs.append(attr);
                }
                currentEntity = -1;
            } else if (rest.isEmpty()) {
                currentEntity = idx;
            } else {
                ErAttr attr;
                if (!parseErAttribute(rest, attr))
                    return failure(QStringLiteral("erDiagram 实体属性格式无效：") + t);
                entities[idx].attrs.append(attr);
                currentEntity = idx;
            }
            continue;
        }
        return failure(QStringLiteral("erDiagram 无法识别的行：") + t);
    }
    if (currentEntity >= 0)
        return failure(QStringLiteral("erDiagram 实体块缺少右花括号"));
    if (entities.isEmpty())
        return failure(QStringLiteral("erDiagram 中没有实体或关系"));

    // ---- 卡片尺寸与统一列宽 ----
    const qreal margin = 28.0;
    const qreal cardPadX = 12.0;
    const qreal colGap = 10.0;
    const qreal hGap = 48.0;
    const qreal vGap = 66.0;
    const qreal maxRowW = 860.0;
    const QFont titleFont = makeFont(st, true, false, 2);
    const QFont headerFont = makeFont(st, true, false, -1);
    const QFont typeFont = makeFont(st, false, false, -2);
    const QFont nameFont = makeFont(st, false, false, -1);
    const QFont commentFont = makeFont(st, false, true, -2);
    const QFont badgeFont = makeFont(st, true, false, -4);
    const QFont labelFont = makeFont(st, false, false, -2);
    const QFontMetricsF fmType(typeFont);
    const QFontMetricsF fmName(nameFont);
    const QFontMetricsF fmBadge(badgeFont);

    qreal maxTypeRaw = 0.0;
    qreal maxNameRaw = 0.0;
    bool anyComment = false;
    bool anyKey = false;
    for (const ErEntity& e : entities) {
        for (const ErAttr& a : e.attrs) {
            maxTypeRaw = qMax(maxTypeRaw, fmType.horizontalAdvance(a.type));
            maxNameRaw = qMax(maxNameRaw, fmName.horizontalAdvance(a.name));
            if (!a.comment.isEmpty())
                anyComment = true;
            if (a.pk || a.fk)
                anyKey = true;
        }
    }
    const qreal typeW = qBound<qreal>(36.0, maxTypeRaw + 2.0, 64.0);
    const qreal nameW = qBound<qreal>(40.0, maxNameRaw + 2.0, 108.0);
    const qreal pkBadgeW = fmBadge.horizontalAdvance(QStringLiteral("PK")) + 10.0;
    const qreal fkBadgeW = fmBadge.horizontalAdvance(QStringLiteral("FK")) + 10.0;
    const qreal badgeH = qMax<qreal>(16.0, fmBadge.height() + 2.0);
    qreal keyW = 0.0;
    if (anyKey) {
        for (const ErEntity& e : entities) {
            for (const ErAttr& a : e.attrs) {
                qreal w = 0.0;
                if (a.pk)
                    w += pkBadgeW;
                if (a.fk)
                    w += (a.pk ? 3.0 : 0.0) + fkBadgeW;
                keyW = qMax(keyW, w);
            }
        }
        keyW = qMax(keyW, pkBadgeW);
    }
    qreal commentW = 0.0;
    for (ErEntity& e : entities) {
        for (ErAttr& a : e.attrs) {
            a.typeWt = wrapText(a.type, typeFont, typeW, 180.0);
            a.nameWt = wrapText(a.name, nameFont, nameW, 180.0);
            if (!a.comment.isEmpty()) {
                a.commentWt = wrapText(a.comment, commentFont, 112.0, 200.0);
                commentW = qMax(commentW, a.commentWt.maxWidth);
            }
        }
    }
    if (anyComment)
        commentW = qBound<qreal>(50.0, commentW + 2.0, 116.0);

    for (ErEntity& e : entities) {
        e.headerWt = wrapText(e.name, headerFont, 180.0, 300.0);
        e.headerH = qMax<qreal>(34.0, e.headerWt.height + 14.0);
        qreal sumH = 0.0;
        for (ErAttr& a : e.attrs) {
            qreal contentH = qMax(a.typeWt.height, a.nameWt.height);
            if (!a.comment.isEmpty())
                contentH = qMax(contentH, a.commentWt.height);
            contentH = qMax(contentH, badgeH);
            a.rowH = qMax<qreal>(24.0, contentH + 8.0);
            sumH += a.rowH;
        }
        qreal tableW = 2.0 * cardPadX + typeW + colGap + nameW;
        if (keyW > 0.0)
            tableW += colGap + keyW;
        if (commentW > 0.0)
            tableW += colGap + commentW;
        const qreal headerMinW = e.headerWt.maxWidth + 2.0 * cardPadX;
        e.size = QSizeF(qMax<qreal>(qMax(tableW, headerMinW), 96.0),
                        e.attrs.isEmpty() ? (e.headerH + 4.0) : (e.headerH + sumH + 6.0));
    }

    // ---- BFS 分层 + 层内重心排序 + 行装填 ----
    const int n = entities.size();
    QVector<QVector<int>> adj(n);
    for (const ErRel& rel : rels) {
        if (rel.a != rel.b) {
            adj[rel.a].append(rel.b);
            adj[rel.b].append(rel.a);
        }
    }
    QVector<int> seeds(n);
    for (int i = 0; i < n; ++i)
        seeds[i] = i;
    std::sort(seeds.begin(), seeds.end(), [&](int x, int y) {
        if (adj.at(x).size() != adj.at(y).size())
            return adj.at(x).size() > adj.at(y).size();
        return x < y;
    });
    QVector<int> layer(n, -1);
    int maxLayer = 0;
    for (int seed : seeds) {
        if (layer.at(seed) >= 0)
            continue;
        layer[seed] = 0;
        QQueue<int> q;
        q.enqueue(seed);
        while (!q.isEmpty()) {
            const int u = q.dequeue();
            maxLayer = qMax(maxLayer, layer.at(u));
            for (int v : adj.at(u)) {
                if (layer.at(v) < 0) {
                    layer[v] = layer.at(u) + 1;
                    q.enqueue(v);
                }
            }
        }
    }
    for (int i = 0; i < n; ++i)
        entities[i].layer = layer.at(i);
    QVector<QVector<int>> layerEntities(maxLayer + 1);
    for (int i = 0; i < n; ++i)
        layerEntities[layer.at(i)].append(i);
    QVector<QVector<int>> orderedLayers(maxLayer + 1);
    for (int L = 0; L <= maxLayer; ++L) {
        const QVector<int>& layerVec = layerEntities.at(L);
        QVector<int> order = layerVec;
        std::sort(order.begin(), order.end());
        if (L > 0) {
            QHash<int, int> prevPos;
            for (int k = 0; k < orderedLayers.at(L - 1).size(); ++k)
                prevPos.insert(orderedLayers.at(L - 1).at(k), k);
            QHash<int, qreal> bary;
            for (int e : order) {
                qreal sum = 0.0;
                int cnt = 0;
                for (int v : adj.at(e)) {
                    const auto it = prevPos.constFind(v);
                    if (it != prevPos.constEnd()) {
                        sum += qreal(it.value());
                        ++cnt;
                    }
                }
                bary.insert(e, cnt > 0 ? sum / qreal(cnt) : 1.0e9 + e);
            }
            std::sort(order.begin(), order.end(), [&](int x, int y) {
                const qreal bx = bary.value(x);
                const qreal by = bary.value(y);
                if (qAbs(bx - by) > 1e-9)
                    return bx < by;
                return x < y;
            });
        }
        orderedLayers[L] = order;
    }
    QVector<QVector<int>> rows;
    for (int L = 0; L <= maxLayer; ++L) {
        QVector<int> curRow;
        qreal curW = 0.0;
        for (int e : orderedLayers.at(L)) {
            const qreal w = entities.at(e).size.width();
            const qreal need = curRow.isEmpty() ? w : curW + hGap + w;
            if (!curRow.isEmpty() && need > maxRowW) {
                rows.append(curRow);
                curRow.clear();
                curW = 0.0;
                curRow.append(e);
                curW = w;
            } else {
                curRow.append(e);
                curW = need;
            }
        }
        if (!curRow.isEmpty())
            rows.append(curRow);
    }
    qreal maxRowWActual = 0.0;
    for (const QVector<int>& row : rows) {
        qreal w = 0.0;
        for (int k = 0; k < row.size(); ++k) {
            if (k > 0)
                w += hGap;
            w += entities.at(row.at(k)).size.width();
        }
        maxRowWActual = qMax(maxRowWActual, w);
    }
    QVector<qreal> rowTop(rows.size(), 0.0);
    QVector<qreal> rowBottom(rows.size(), 0.0);
    qreal curY = 0.0;
    for (int r = 0; r < rows.size(); ++r) {
        const QVector<int>& row = rows.at(r);
        qreal rowW = 0.0;
        qreal rowH = 0.0;
        for (int k = 0; k < row.size(); ++k) {
            if (k > 0)
                rowW += hGap;
            const ErEntity& e = entities.at(row.at(k));
            rowW += e.size.width();
            rowH = qMax(rowH, e.size.height());
        }
        qreal x = (maxRowWActual - rowW) / 2.0;
        for (int eIdx : row) {
            ErEntity& e = entities[eIdx];
            e.row = r;
            const qreal y = curY + (rowH - e.size.height()) / 2.0;
            e.rect = QRectF(x, y, e.size.width(), e.size.height());
            x += e.size.width() + hGap;
        }
        rowTop[r] = curY;
        rowBottom[r] = curY + rowH;
        curY += rowH + vGap;
    }
    const qreal contentH = rows.isEmpty() ? 0.0 : (curY - vGap);

    // ---- 端口分配与走线 ----
    enum { SideTop = 0, SideBottom = 1, SideLeft = 2, SideRight = 3 };
    QVector<QVector<QVector<ErPortReq>>> sideReq(n);
    for (auto& perEnt : sideReq)
        perEnt.resize(4);
    QHash<int, int> rowLaneCount;
    auto addSideReq = [&](int relIdx, bool isA, int ent, int side, qreal otherCenter) {
        ErPortReq req;
        req.rel = relIdx;
        req.isA = isA;
        req.otherCenter = otherCenter;
        sideReq[ent][side].append(req);
    };

    for (int ri = 0; ri < rels.size(); ++ri) {
        ErRel& rel = rels[ri];
        if (rel.a == rel.b) {
            rel.routeKind = 3;
            const QRectF& r = entities.at(rel.a).rect;
            rel.endA = QPointF(r.right(), r.center().y());
            rel.inA = QPointF(-1.0, 0.0);
            rel.endB = QPointF(r.center().x(), r.bottom());
            rel.inB = QPointF(0.0, -1.0);
            continue;
        }
        const ErEntity& ea = entities.at(rel.a);
        const ErEntity& eb = entities.at(rel.b);
        if (ea.row == eb.row) {
            const bool aLeft = ea.rect.center().x() < eb.rect.center().x();
            const int leftIdx = aLeft ? rel.a : rel.b;
            const int rightIdx = aLeft ? rel.b : rel.a;
            const qreal leftC = entities.at(leftIdx).rect.center().x();
            const qreal rightC = entities.at(rightIdx).rect.center().x();
            bool blocked = false;
            for (int e = 0; e < n; ++e) {
                if (e == leftIdx || e == rightIdx)
                    continue;
                const ErEntity& mid = entities.at(e);
                if (mid.row == ea.row && mid.rect.center().x() > leftC
                    && mid.rect.center().x() < rightC) {
                    blocked = true;
                    break;
                }
            }
            if (blocked) {
                rel.routeKind = 2;
                rel.lane = rowLaneCount.value(ea.row, 0);
                rowLaneCount[ea.row] = rel.lane + 1;
                rel.sideA = SideBottom;
                rel.sideB = SideBottom;
            } else {
                rel.routeKind = 1;
                if (aLeft) {
                    rel.sideA = SideRight;
                    rel.sideB = SideLeft;
                } else {
                    rel.sideA = SideLeft;
                    rel.sideB = SideRight;
                }
            }
        } else {
            rel.routeKind = 0;
            if (ea.rect.center().y() <= eb.rect.center().y()) {
                rel.sideA = SideBottom;
                rel.sideB = SideTop;
            } else {
                rel.sideA = SideTop;
                rel.sideB = SideBottom;
            }
        }
        const qreal otherForA = (rel.sideA == SideTop || rel.sideA == SideBottom)
                                    ? eb.rect.center().x()
                                    : eb.rect.center().y();
        const qreal otherForB = (rel.sideB == SideTop || rel.sideB == SideBottom)
                                    ? ea.rect.center().x()
                                    : ea.rect.center().y();
        addSideReq(ri, true, rel.a, rel.sideA, otherForA);
        addSideReq(ri, false, rel.b, rel.sideB, otherForB);
    }

    for (int e = 0; e < n; ++e) {
        const QRectF& r = entities.at(e).rect;
        for (int side = 0; side < 4; ++side) {
            QVector<ErPortReq>& reqs = sideReq[e][side];
            if (reqs.isEmpty())
                continue;
            std::sort(reqs.begin(), reqs.end(), [](const ErPortReq& x, const ErPortReq& y) {
                if (qAbs(x.otherCenter - y.otherCenter) > 1e-9)
                    return x.otherCenter < y.otherCenter;
                if (x.rel != y.rel)
                    return x.rel < y.rel;
                return !x.isA && y.isA;
            });
            const int cnt = reqs.size();
            for (int k = 0; k < cnt; ++k) {
                const qreal frac = qreal(k + 1) / qreal(cnt + 1);
                QPointF pt;
                QPointF inward;
                if (side == SideTop) {
                    pt = QPointF(r.left() + 12.0 + frac * (r.width() - 24.0), r.top());
                    inward = QPointF(0.0, 1.0);
                } else if (side == SideBottom) {
                    pt = QPointF(r.left() + 12.0 + frac * (r.width() - 24.0), r.bottom());
                    inward = QPointF(0.0, -1.0);
                } else if (side == SideLeft) {
                    pt = QPointF(r.left(), r.top() + 10.0 + frac * (r.height() - 20.0));
                    inward = QPointF(1.0, 0.0);
                } else {
                    pt = QPointF(r.right(), r.top() + 10.0 + frac * (r.height() - 20.0));
                    inward = QPointF(-1.0, 0.0);
                }
                const ErPortReq& req = reqs.at(k);
                ErRel& rel = rels[req.rel];
                if (req.isA) {
                    rel.endA = pt;
                    rel.inA = inward;
                } else {
                    rel.endB = pt;
                    rel.inB = inward;
                }
            }
        }
    }

    // 关系路径构造
    for (ErRel& rel : rels) {
        rel.pts.clear();
        if (rel.routeKind == 3) {
            const QRectF& r = entities.at(rel.a).rect;
            rel.pts << rel.endA
                    << QPointF(r.right() + 30.0, rel.endA.y())
                    << QPointF(r.right() + 30.0, r.bottom() + 22.0)
                    << QPointF(r.center().x(), r.bottom() + 22.0)
                    << rel.endB;
        } else if (rel.routeKind == 0) {
            const ErEntity& ea = entities.at(rel.a);
            const ErEntity& eb = entities.at(rel.b);
            const int lowerRow = (ea.rect.center().y() > eb.rect.center().y()) ? ea.row : eb.row;
            const qreal channelY = rowTop.at(lowerRow) - vGap / 2.0;
            if (qAbs(rel.endA.x() - rel.endB.x()) < 0.75) {
                rel.pts << rel.endA << rel.endB;
            } else {
                rel.pts << rel.endA << QPointF(rel.endA.x(), channelY)
                        << QPointF(rel.endB.x(), channelY) << rel.endB;
            }
        } else if (rel.routeKind == 1) {
            const ErEntity& ea = entities.at(rel.a);
            const ErEntity& eb = entities.at(rel.b);
            const bool aLeft = ea.rect.center().x() < eb.rect.center().x();
            const qreal leftRight = aLeft ? ea.rect.right() : eb.rect.right();
            const qreal rightLeft = aLeft ? eb.rect.left() : ea.rect.left();
            const qreal channelX = (leftRight + rightLeft) / 2.0;
            if (qAbs(rel.endA.y() - rel.endB.y()) < 0.75) {
                rel.pts << rel.endA << rel.endB;
            } else {
                rel.pts << rel.endA << QPointF(channelX, rel.endA.y())
                        << QPointF(channelX, rel.endB.y()) << rel.endB;
            }
        } else {
            const int row = entities.at(rel.a).row;
            const qreal channelY = rowBottom.at(row) + 20.0 + qreal(rel.lane % 4) * 8.0;
            rel.pts << rel.endA << QPointF(rel.endA.x(), channelY)
                    << QPointF(rel.endB.x(), channelY) << rel.endB;
        }
        rel.pts = prunePolyline(rel.pts);
        if (rel.pts.size() <= 1) {
            rel.path = QPainterPath(rel.pts.isEmpty() ? QPointF() : rel.pts.first());
        } else if (rel.pts.size() == 2) {
            rel.path = QPainterPath();
            rel.path.moveTo(rel.pts.at(0));
            rel.path.lineTo(rel.pts.at(1));
        } else {
            rel.path = roundedPolylinePath(rel.pts, 10.0);
        }
    }

    // 关系标签避让
    QVector<QRectF> cardRects;
    for (const ErEntity& e : entities)
        cardRects.append(e.rect.adjusted(-4.0, -4.0, 4.0, 4.0));
    QVector<EdgeLabelTarget> labelTargets;
    for (ErRel& rel : rels) {
        if (rel.label.isEmpty())
            continue;
        rel.labelBox = makeLabelBox(rel.label, labelFont, 140.0, 6.0, 3.0);
        if (!rel.labelBox.valid)
            continue;
        EdgeLabelTarget target;
        target.path = &rel.path;
        target.label = &rel.labelBox;
        labelTargets.append(target);
    }
    if (!labelTargets.isEmpty())
        placeEdgeLabels(labelTargets, cardRects);

    // 内容边界并集（卡片、折线、端点符号、标签盒）
    qreal minX = 1.0e18;
    qreal minY = 1.0e18;
    qreal maxX = -1.0e18;
    qreal maxY = -1.0e18;
    auto addPoint = [&](const QPointF& pt) {
        minX = qMin(minX, pt.x());
        minY = qMin(minY, pt.y());
        maxX = qMax(maxX, pt.x());
        maxY = qMax(maxY, pt.y());
    };
    auto addRectBounds = [&](const QRectF& r) {
        addPoint(r.topLeft());
        addPoint(r.bottomRight());
    };
    for (const ErEntity& e : entities)
        addRectBounds(e.rect.adjusted(-6.0, -6.0, 6.0, 6.0));
    for (const ErRel& rel : rels) {
        for (const QPointF& pt : rel.pts)
            addPoint(pt);
        const QPointF outA = -rel.inA;
        const QPointF perpA(-rel.inA.y(), rel.inA.x());
        addPoint(rel.endA + outA * 26.0 + perpA * 9.0);
        addPoint(rel.endA + outA * 26.0 - perpA * 9.0);
        const QPointF outB = -rel.inB;
        const QPointF perpB(-rel.inB.y(), rel.inB.x());
        addPoint(rel.endB + outB * 26.0 + perpB * 9.0);
        addPoint(rel.endB + outB * 26.0 - perpB * 9.0);
        if (rel.labelBox.valid)
            addRectBounds(rel.labelBox.rect.adjusted(-2.0, -2.0, 2.0, 2.0));
    }
    if (minX > maxX) {
        minX = 0.0;
        minY = 0.0;
        maxX = maxRowWActual;
        maxY = contentH;
    }
    WrappedText titleWt;
    if (!title.isEmpty())
        titleWt = wrapText(title, titleFont, 560.0, 760.0);
    const qreal titleBlockH = titleWt.lines.isEmpty() ? 0.0 : (titleWt.height + 14.0);
    const qreal boundsW = maxX - minX;
    const qreal boundsH = maxY - minY;
    const qreal logicalW = qCeil(qMax<qreal>(boundsW, titleWt.maxWidth) + 2.0 * margin);
    const qreal logicalH = qCeil(margin + titleBlockH + boundsH + margin);
    const QPointF offset((logicalW - boundsW) / 2.0 - minX, margin + titleBlockH - minY);

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        if (!titleWt.lines.isEmpty()) {
            drawTextLines(p,
                          QRectF(margin, margin, logicalW - 2.0 * margin, titleWt.height),
                          titleWt.lines, titleFont, pal.text, Qt::AlignHCenter,
                          titleWt.lineHeight);
        }
        p.save();
        p.translate(offset);

        // 关系线与端点符号
        for (const ErRel& rel : rels) {
            p.save();
            p.setBrush(Qt::NoBrush);
            p.setPen(mermaidLinePen(pal.line, 1.6, rel.dashed));
            p.drawPath(rel.path);
            p.restore();
            drawErCardinality(p, rel.endA, rel.inA, rel.leftToken, pal);
            drawErCardinality(p, rel.endB, rel.inB, rel.rightToken, pal);
        }

        // 实体卡片
        for (const ErEntity& e : entities) {
            const QRectF card = e.rect;
            QPainterPath cardPath;
            cardPath.addRoundedRect(card, 10.0, 10.0);
            drawSoftShadow(p, cardPath, pal.dark);
            p.save();
            p.setBrush(pal.classFill);
            p.setPen(Qt::NoPen);
            p.drawPath(cardPath);
            p.save();
            p.setClipPath(cardPath);
            p.fillRect(QRectF(card.left(), card.top(), card.width(), e.headerH), pal.classHeader);
            p.restore();
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(pal.nodeBorder, 1.2));
            p.drawPath(cardPath);
            p.setPen(QPen(pal.classSeparator, 1.2));
            p.drawLine(QPointF(card.left() + 0.5, card.top() + e.headerH),
                       QPointF(card.right() - 0.5, card.top() + e.headerH));
            p.restore();

            drawTextLines(p,
                          QRectF(card.left() + cardPadX, card.top(),
                                 card.width() - 2.0 * cardPadX, e.headerH),
                          e.headerWt.lines, headerFont, pal.text, Qt::AlignLeft,
                          e.headerWt.lineHeight);

            qreal y = card.top() + e.headerH;
            for (int ai = 0; ai < e.attrs.size(); ++ai) {
                const ErAttr& a = e.attrs.at(ai);
                const qreal rowH = a.rowH;
                if (ai > 0) {
                    p.save();
                    p.setPen(QPen(mixColor(pal.classFill, pal.line, pal.dark ? 0.20 : 0.12), 0.8));
                    p.drawLine(QPointF(card.left() + 8.0, y),
                               QPointF(card.right() - 8.0, y));
                    p.restore();
                }
                qreal x = card.left() + cardPadX;
                drawTextLines(p, QRectF(x, y, typeW, rowH), a.typeWt.lines, typeFont,
                              pal.mutedText, Qt::AlignLeft, a.typeWt.lineHeight);
                x += typeW + colGap;
                drawTextLines(p, QRectF(x, y, nameW, rowH), a.nameWt.lines, nameFont,
                              pal.text, Qt::AlignLeft, a.nameWt.lineHeight);
                x += nameW + colGap;
                if (keyW > 0.0) {
                    const qreal bh = badgeH;
                    const qreal by = y + (rowH - bh) / 2.0;
                    qreal bx = x;
                    if (a.pk) {
                        const QRectF pill(bx, by, pkBadgeW, bh);
                        p.save();
                        p.setBrush(pal.diamondFill);
                        p.setPen(QPen(pal.diamondBorder, 1.0));
                        p.drawRoundedRect(pill, 4.0, 4.0);
                        p.setFont(badgeFont);
                        p.setPen(pal.diamondText);
                        p.drawText(pill, int(Qt::AlignHCenter) | int(Qt::AlignVCenter),
                                   QStringLiteral("PK"));
                        p.restore();
                        bx += pkBadgeW + 3.0;
                    }
                    if (a.fk) {
                        const QRectF pill(bx, by, fkBadgeW, bh);
                        p.save();
                        p.setBrush(pal.edgeLabelFill);
                        p.setPen(QPen(pal.edgeLabelBorder, 1.0));
                        p.drawRoundedRect(pill, 4.0, 4.0);
                        p.setFont(badgeFont);
                        p.setPen(pal.edgeLabelText);
                        p.drawText(pill, int(Qt::AlignHCenter) | int(Qt::AlignVCenter),
                                   QStringLiteral("FK"));
                        p.restore();
                    }
                    x += keyW + colGap;
                }
                if (commentW > 0.0) {
                    drawTextLines(p, QRectF(x, y, commentW, rowH), a.commentWt.lines,
                                  commentFont, pal.mutedText, Qt::AlignLeft,
                                  a.commentWt.lineHeight);
                }
                y += rowH;
            }
        }

        // 关系标签盒（置于卡片之上，带背景）
        for (const ErRel& rel : rels) {
            if (rel.labelBox.valid)
                drawLabelBox(p, rel.labelBox, labelFont, pal);
        }
        p.restore();
    });
}

// ---------------------------------------------------------------------------
// Journey（用户旅程图）
// ---------------------------------------------------------------------------

struct JourneyChip {
    QStringList lines;
    qreal lineHeight = 0.0;
    QSizeF size;
    qreal relX = 0.0;
    qreal relY = 0.0;
};

struct JourneyTask {
    QString name;
    qreal score = 3.0;
    QStringList actors;
    WrappedText nameWt;
    QVector<JourneyChip> chips;
    qreal chipsH = 0.0;
    qreal cardH = 0.0;
    QRectF rect;
};

struct JourneySection {
    QString name;
    QVector<JourneyTask> tasks;
    qreal headerY = 0.0;
};

QColor journeyScoreColor(const MermaidPalette& pal, qreal score)
{
    if (score < 1.75)
        return pal.error;
    if (score < 2.75)
        return pal.dark ? QColor(QStringLiteral("#FBBF24")) : QColor(QStringLiteral("#B45309"));
    if (score < 3.75)
        return pal.mutedText;
    if (score < 4.75)
        return pal.nodeBorder;
    return pal.dark ? QColor(QStringLiteral("#34D399")) : QColor(QStringLiteral("#047857"));
}

QString formatJourneyScore(qreal score)
{
    if (std::fabs(score - std::round(score)) < 0.05)
        return QString::number(qRound(score));
    return QString::number(score, 'f', 1);
}

int journeyFindColon(const QString& s, int from)
{
    bool inQuote = false;
    QChar quoteChar;
    for (int i = from; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if ((ch == QLatin1Char('"') || ch == QLatin1Char('\''))
            && (i == 0 || s.at(i - 1) != QLatin1Char('\\'))) {
            if (!inQuote) {
                inQuote = true;
                quoteChar = ch;
            } else if (ch == quoteChar) {
                inQuote = false;
            }
            continue;
        }
        if (!inQuote && ch == QLatin1Char(':'))
            return i;
    }
    return -1;
}

MermaidResult renderJourney(const QStringList& lines, int headerIndex,
                            const MermaidStyle& st)
{
    const MermaidPalette pal = makeMermaidPalette(st);
    QString title;
    QVector<JourneySection> sections;
    sections.append(JourneySection());
    int taskCount = 0;

    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 4000)
            return failure(QStringLiteral("journey 源码行数过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty())
            continue;
        if (isFlowKeyword(t, QStringLiteral("title"))) {
            title = stripOuterQuotes(t.mid(5).trimmed());
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr"))) {
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("section"))) {
            JourneySection sec;
            sec.name = stripOuterQuotes(t.mid(7).trimmed());
            sections.append(sec);
            continue;
        }
        const int c1 = journeyFindColon(t, 0);
        const int c2 = c1 >= 0 ? journeyFindColon(t, c1 + 1) : -1;
        if (c1 < 0 || c2 < 0)
            return failure(QStringLiteral("journey 任务格式无效（应为 名称: 分数: 角色）：") + t);
        const QString name = stripOuterQuotes(t.left(c1).trimmed());
        if (name.isEmpty())
            return failure(QStringLiteral("journey 任务名称不能为空：") + t);
        const QString scoreTok = t.mid(c1 + 1, c2 - c1 - 1).trimmed();
        bool scoreOk = false;
        double score = scoreTok.toDouble(&scoreOk);
        if (!scoreOk || !std::isfinite(score))
            return failure(QStringLiteral("journey 任务分数无效：") + scoreTok);
        JourneyTask task;
        task.name = name;
        task.score = qBound(1.0, qreal(score), 5.0);
        const QString actorsRaw = t.mid(c2 + 1).trimmed();
        if (!actorsRaw.isEmpty()) {
            const QStringList rawActors = actorsRaw.split(QLatin1Char(','));
            for (const QString& a : rawActors) {
                const QString actor = stripOuterQuotes(a.trimmed());
                if (!actor.isEmpty())
                    task.actors.append(actor);
            }
        }
        if (++taskCount > 400)
            return failure(QStringLiteral("journey 任务数量过多，无法渲染"));
        sections.last().tasks.append(task);
    }

    if (taskCount == 0)
        return failure(QStringLiteral("journey 中没有有效任务"));

    const qreal margin = 24.0;
    const qreal contentMaxW = 816.0;
    const qreal cardGap = 14.0;
    const qreal rowGap = 12.0;
    const qreal sectionGap = 18.0;
    const qreal sectionHeaderH = 30.0;
    const qreal cardPad = 14.0;
    const QFont titleFont = makeFont(st, true, false, 2);
    const QFont sectionFont = makeFont(st, true, false, -1);
    const QFont sectionIdxFont = makeFont(st, true, false, -3);
    const QFont nameFont = makeFont(st, true, false, -1);
    const QFont scoreFont = makeFont(st, true, false, -2);
    const QFont actorFont = makeFont(st, false, false, -3);
    const QFontMetricsF nameFm(nameFont);
    const QFontMetricsF scoreFm(scoreFont);
    const QFontMetricsF actorFm(actorFont);
    const QFontMetricsF sectionFm(sectionFont);

    qreal nameNatural = 0.0;
    qreal scoreNatural = 0.0;
    for (const JourneySection& sec : sections) {
        for (const JourneyTask& task : sec.tasks) {
            nameNatural = qMax(nameNatural, qMin<qreal>(190.0, nameFm.horizontalAdvance(task.name)));
            const QString scoreText = formatJourneyScore(task.score);
            scoreNatural = qMax(scoreNatural,
                                scoreFm.horizontalAdvance(scoreText) + 3.0
                                    + actorFm.horizontalAdvance(QStringLiteral("/5")));
        }
    }
    const qreal needW = qMax<qreal>(qMax<qreal>(nameNatural, 168.0), 132.0 + 10.0 + scoreNatural);
    const qreal cardW = qBound<qreal>(224.0, needW + 2.0 * cardPad, 264.0);
    const qreal innerW = cardW - 2.0 * cardPad;
    const int cols = qMax(1, int(std::floor((contentMaxW + cardGap) / (cardW + cardGap))));

    const qreal scoreRowH = qMax<qreal>(20.0, scoreFm.height() + 2.0);
    for (JourneySection& sec : sections) {
        for (JourneyTask& task : sec.tasks) {
            task.nameWt = wrapText(task.name, nameFont, innerW, 360.0);
            task.chips.clear();
            task.chipsH = 0.0;
            qreal cx = 0.0;
            qreal cy = 0.0;
            qreal rowH = 0.0;
            for (const QString& actor : task.actors) {
                const WrappedText wt = wrapText(actor, actorFont, innerW - 16.0, 200.0);
                if (wt.lines.isEmpty())
                    continue;
                JourneyChip chip;
                chip.lines = wt.lines;
                chip.lineHeight = wt.lineHeight;
                chip.size = QSizeF(qMin<qreal>(innerW, wt.maxWidth + 16.0), wt.height + 8.0);
                if (cx > 0.0 && cx + chip.size.width() > innerW + 0.01) {
                    cx = 0.0;
                    cy += rowH + 6.0;
                    rowH = 0.0;
                }
                chip.relX = cx;
                chip.relY = cy;
                cx += chip.size.width() + 6.0;
                rowH = qMax(rowH, chip.size.height());
                task.chips.append(chip);
            }
            if (!task.chips.isEmpty())
                task.chipsH = cy + rowH;
            const qreal nameH = task.nameWt.lines.isEmpty() ? 0.0 : task.nameWt.height;
            task.cardH = cardPad + nameH + 8.0 + scoreRowH
                         + (task.chipsH > 0.0 ? 8.0 + task.chipsH : 0.0) + cardPad;
        }
    }

    WrappedText titleWt;
    if (!title.isEmpty())
        titleWt = wrapText(title, titleFont, 560.0, 760.0);
    const qreal titleBlockH = titleWt.lines.isEmpty() ? 0.0 : (titleWt.height + 14.0);

    // 计算内容宽度（卡片行 + 分区标题）
    qreal contentW = 0.0;
    for (const JourneySection& sec : sections) {
        if (sec.tasks.isEmpty())
            continue;
        qreal rowW = 0.0;
        for (int i = 0; i < sec.tasks.size(); ++i) {
            if (i % cols == 0) {
                rowW = 0.0;
            }
            if (i % cols > 0)
                rowW += cardGap;
            rowW += cardW;
            if (i % cols == cols - 1 || i == sec.tasks.size() - 1)
                contentW = qMax(contentW, rowW);
        }
        if (!sec.name.isEmpty())
            contentW = qMax(contentW,
                            sectionFm.horizontalAdvance(sec.name) + 10.0 + 24.0 + 10.0 + 18.0 + 16.0);
    }
    contentW = qMax<qreal>(contentW, cardW);
    const qreal logicalW = qCeil(qMax<qreal>(contentW, titleWt.maxWidth) + 2.0 * margin);
    const qreal contentLeft = (logicalW - contentW) / 2.0;

    // 纵向布局
    qreal curY = margin + titleBlockH;
    for (JourneySection& sec : sections) {
        if (sec.tasks.isEmpty())
            continue;
        if (!sec.name.isEmpty()) {
            sec.headerY = curY;
            curY += sectionHeaderH + 10.0;
        }
        for (int i = 0; i < sec.tasks.size(); i += cols) {
            const int end = qMin(i + cols, sec.tasks.size());
            qreal rowH = 0.0;
            for (int k = i; k < end; ++k)
                rowH = qMax(rowH, sec.tasks.at(k).cardH);
            for (int k = i; k < end; ++k) {
                JourneyTask& task = sec.tasks[k];
                const int col = k - i;
                task.rect = QRectF(contentLeft + col * (cardW + cardGap), curY, cardW, rowH);
            }
            curY += rowH + rowGap;
        }
        curY -= rowGap;
        curY += sectionGap;
    }
    const qreal contentBottom = curY - sectionGap;
    const qreal logicalH = qCeil(contentBottom + margin);

    int sectionNumber = 0;
    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        if (!titleWt.lines.isEmpty()) {
            drawTextLines(p,
                          QRectF(margin, margin, logicalW - 2.0 * margin, titleWt.height),
                          titleWt.lines, titleFont, pal.text, Qt::AlignHCenter,
                          titleWt.lineHeight);
        }

        // 分区带
        for (const JourneySection& sec : sections) {
            if (sec.tasks.isEmpty())
                continue;
            if (sec.name.isEmpty())
                continue;
            ++sectionNumber;
            const QRectF band(contentLeft, sec.headerY, contentW, sectionHeaderH);
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(pal.subgraphFill);
            p.drawRoundedRect(band, 8.0, 8.0);
            const QRectF badge(band.left() + 10.0, band.top() + (sectionHeaderH - 20.0) / 2.0,
                              24.0, 20.0);
            p.setBrush(pal.nodeBorder);
            p.drawRoundedRect(badge, 6.0, 6.0);
            p.setFont(sectionIdxFont);
            p.setPen(contrastInk(pal, pal.nodeBorder));
            p.drawText(badge, int(Qt::AlignHCenter) | int(Qt::AlignVCenter),
                       QString::number(sectionNumber));
            p.setFont(sectionFont);
            p.setPen(pal.subgraphTitle);
            p.drawText(QRectF(band.left() + 44.0, band.top(), band.width() - 54.0,
                              sectionHeaderH),
                       int(Qt::AlignLeft) | int(Qt::AlignVCenter), sec.name);
            p.restore();
        }

        // 任务卡片
        for (const JourneySection& sec : sections) {
            for (const JourneyTask& task : sec.tasks) {
                const QRectF card = task.rect;
                QPainterPath cardPath;
                cardPath.addRoundedRect(card, 10.0, 10.0);
                drawSoftShadow(p, cardPath, pal.dark);
                p.save();
                p.setBrush(pal.nodeFill);
                p.setPen(QPen(mixColor(pal.nodeBorder, pal.background, pal.dark ? 0.45 : 0.55),
                              1.2));
                p.drawPath(cardPath);
                p.restore();

                const qreal innerX = card.left() + cardPad;
                const qreal nameH = task.nameWt.lines.isEmpty() ? 0.0 : task.nameWt.height;
                if (!task.nameWt.lines.isEmpty()) {
                    drawTextLines(p, QRectF(innerX, card.top() + cardPad, innerW, nameH),
                                  task.nameWt.lines, nameFont, pal.text, Qt::AlignLeft,
                                  task.nameWt.lineHeight);
                }

                // 分数行：进度条 + 数值 + /5
                const qreal rowY = card.top() + cardPad + nameH + 8.0;
                const QString scoreText = formatJourneyScore(task.score);
                const qreal scoreW = scoreFm.horizontalAdvance(scoreText);
                const QString suffix = QStringLiteral("/5");
                const qreal suffixW = actorFm.horizontalAdvance(suffix);
                const qreal groupX = card.right() - cardPad - (scoreW + 3.0 + suffixW);
                p.save();
                p.setFont(scoreFont);
                p.setPen(pal.text);
                p.drawText(QRectF(groupX, rowY, scoreW + 2.0, scoreRowH),
                           int(Qt::AlignLeft) | int(Qt::AlignVCenter), scoreText);
                p.setFont(actorFont);
                p.setPen(pal.mutedText);
                p.drawText(QRectF(groupX + scoreW + 3.0, rowY, suffixW + 2.0, scoreRowH),
                           int(Qt::AlignLeft) | int(Qt::AlignVCenter), suffix);
                p.restore();

                const qreal trackX = innerX;
                const qreal trackW = qMax<qreal>(30.0, groupX - 10.0 - trackX);
                const qreal trackH = 8.0;
                const qreal trackY = rowY + (scoreRowH - trackH) / 2.0;
                p.save();
                p.setPen(Qt::NoPen);
                p.setBrush(mixColor(pal.background, pal.line, pal.dark ? 0.26 : 0.14));
                p.drawRoundedRect(QRectF(trackX, trackY, trackW, trackH), trackH / 2.0,
                                  trackH / 2.0);
                const qreal frac = qBound<qreal>(0.0, task.score / 5.0, 1.0);
                const qreal fillW = qMax<qreal>(8.0, trackW * frac);
                p.setBrush(journeyScoreColor(pal, task.score));
                p.drawRoundedRect(QRectF(trackX, trackY, qMin(trackW, fillW), trackH),
                                  trackH / 2.0, trackH / 2.0);
                p.restore();

                // 角色 chip
                if (task.chipsH > 0.0) {
                    const qreal chipsTop = rowY + scoreRowH + 8.0;
                    for (const JourneyChip& chip : task.chips) {
                        const QRectF cr(innerX + chip.relX, chipsTop + chip.relY,
                                        chip.size.width(), chip.size.height());
                        p.save();
                        p.setBrush(pal.edgeLabelFill);
                        p.setPen(QPen(pal.edgeLabelBorder, 1.0));
                        p.drawRoundedRect(cr, 8.0, 8.0);
                        drawTextLines(p, cr, chip.lines, actorFont, pal.edgeLabelText,
                                      Qt::AlignHCenter, chip.lineHeight);
                        p.restore();
                    }
                }
            }
        }
    });
}

// ---------------------------------------------------------------------------
// GitGraph（Git 提交图）
// ---------------------------------------------------------------------------

struct GitCommit {
    int index = 0;
    QString id;
    QString msg;
    QString tag;
    int branch = 0;
    QVector<int> parents;
    bool isMerge = false;
    qreal x = 0.0;
    qreal y = 0.0;
    WrappedText msgWt;
    qreal idW = 0.0;
    qreal tagW = 0.0;
    qreal tagPillW = 0.0;
    qreal tagH = 0.0;
    qreal line1H = 0.0;
    qreal blockW = 0.0;
    qreal blockH = 0.0;
    qreal labelX = 0.0;
    qreal labelTop = 0.0;
};

struct GitBranch {
    QString name;
    QColor color;
    int lane = 0;
    int head = -1;
    int firstOwn = -1;
    int createdFrom = -1;
    qreal pillW = 0.0;
    qreal pillH = 0.0;
};

struct GitAttrs {
    QString id;
    QString tag;
    QString msg;
};

GitAttrs parseGitAttrs(const QString& raw)
{
    GitAttrs out;
    static const QRegularExpression re(
        QStringLiteral("(id|tag|msg)\\s*:\\s*(?:\"((?:\\\\.|[^\"])*)\"|'((?:\\\\.|[^'])*)'|(\\S+))"),
        QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator it = re.globalMatch(raw);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString key = m.captured(1).toLower();
        QString val;
        const QString whole = m.captured(0);
        if (whole.contains(QLatin1Char('"')))
            val = m.captured(2);
        else if (whole.contains(QLatin1Char('\'')))
            val = m.captured(3);
        else
            val = m.captured(4);
        val.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        val.replace(QStringLiteral("\\'"), QStringLiteral("'"));
        if (key == QLatin1String("id"))
            out.id = val;
        else if (key == QLatin1String("tag"))
            out.tag = val;
        else if (key == QLatin1String("msg"))
            out.msg = val;
    }
    return out;
}

void splitGitNameRest(const QString& raw, QString& name, QString& rest)
{
    name.clear();
    rest.clear();
    const QString s = raw.trimmed();
    if (s.isEmpty())
        return;
    if (s.at(0) == QLatin1Char('"') || s.at(0) == QLatin1Char('\'')) {
        const QChar q = s.at(0);
        int end = -1;
        for (int i = 1; i < s.size(); ++i) {
            if (s.at(i) == q && s.at(i - 1) != QLatin1Char('\\')) {
                end = i;
                break;
            }
        }
        if (end > 0) {
            name = s.mid(1, end - 1);
            rest = s.mid(end + 1).trimmed();
            return;
        }
    }
    int sp = -1;
    for (int i = 0; i < s.size(); ++i) {
        if (s.at(i).isSpace()) {
            sp = i;
            break;
        }
    }
    if (sp < 0) {
        name = s;
    } else {
        name = s.left(sp);
        rest = s.mid(sp + 1).trimmed();
    }
}

MermaidResult renderGitGraph(const QString& headerLine, const QStringList& lines,
                             int headerIndex, const MermaidStyle& st)
{
    bool lr = true;
    {
        const QStringList toks = headerLine.trimmed().split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        for (int i = 1; i < toks.size(); ++i) {
            QString tok = toks.at(i).trimmed();
            if (tok.endsWith(QLatin1Char(':')))
                tok.chop(1);
            const QString up = tok.toUpper();
            if (up == QLatin1String("LR"))
                lr = true;
            else if (up == QLatin1String("TB") || up == QLatin1String("BT"))
                lr = false;
            else if (!up.isEmpty())
                return failure(QStringLiteral("gitGraph 方向无效：") + toks.at(i));
        }
    }

    QString title;
    QVector<GitBranch> branches;
    QHash<QString, int> branchIndex;
    QVector<GitCommit> commits;
    QHash<QString, int> commitIds;
    int currentBranch = 0;
    int autoCommitSeq = 1;
    {
        GitBranch mainBranch;
        mainBranch.name = QStringLiteral("main");
        mainBranch.lane = 0;
        branches.append(mainBranch);
        branchIndex.insert(mainBranch.name, 0);
    }

    auto addCommit = [&](const GitAttrs& attrs, bool isMerge, QVector<int> parents,
                         QString& err) -> int {
        if (commits.size() >= 300) {
            err = QStringLiteral("gitGraph 提交数量过多，无法渲染");
            return -1;
        }
        GitCommit c;
        c.id = attrs.id.trimmed();
        if (c.id.isEmpty()) {
            do {
                c.id = QStringLiteral("c%1").arg(autoCommitSeq++);
            } while (commitIds.contains(c.id));
        } else if (commitIds.contains(c.id)) {
            err = QStringLiteral("gitGraph commit id 重复：") + c.id;
            return -1;
        }
        c.msg = attrs.msg;
        c.tag = attrs.tag;
        c.branch = currentBranch;
        c.isMerge = isMerge;
        if (parents.isEmpty()) {
            const int head = branches.at(currentBranch).head;
            if (head >= 0)
                parents.append(head);
        }
        c.parents = parents;
        c.index = commits.size();
        const int newIdx = c.index;
        commits.append(c);
        commitIds.insert(c.id, newIdx);
        branches[currentBranch].head = newIdx;
        if (branches[currentBranch].firstOwn < 0)
            branches[currentBranch].firstOwn = newIdx;
        return newIdx;
    };

    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 4000)
            return failure(QStringLiteral("gitGraph 源码行数过多，无法渲染"));
        const QString t = stripMermaidComment(lines.at(li)).trimmed();
        if (t.isEmpty())
            continue;
        if (isFlowKeyword(t, QStringLiteral("title"))) {
            title = stripOuterQuotes(t.mid(5).trimmed());
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("accTitle"))
            || isFlowKeyword(t, QStringLiteral("accDescr"))) {
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("commit"))) {
            const GitAttrs attrs = parseGitAttrs(t.mid(6).trimmed());
            QString err;
            if (addCommit(attrs, false, QVector<int>(), err) < 0)
                return failure(err);
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("branch"))) {
            QString name;
            QString rest;
            splitGitNameRest(t.mid(6), name, rest);
            if (name.isEmpty())
                return failure(QStringLiteral("gitGraph branch 缺少分支名"));
            if (branchIndex.contains(name))
                return failure(QStringLiteral("gitGraph 分支已存在：") + name);
            if (branches.size() >= 32)
                return failure(QStringLiteral("gitGraph 分支数量过多，无法渲染"));
            GitBranch b;
            b.name = name;
            b.lane = branches.size();
            b.createdFrom = branches.at(currentBranch).head;
            b.head = branches.at(currentBranch).head;
            const int newIdx = branches.size();
            branches.append(b);
            branchIndex.insert(name, newIdx);
            currentBranch = newIdx;
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("checkout"))
            || isFlowKeyword(t, QStringLiteral("switch"))) {
            const int kwLen = isFlowKeyword(t, QStringLiteral("checkout")) ? 8 : 6;
            QString name;
            QString rest;
            splitGitNameRest(t.mid(kwLen), name, rest);
            if (name.isEmpty())
                return failure(QStringLiteral("gitGraph 切换分支缺少名称"));
            const auto it = branchIndex.constFind(name);
            if (it == branchIndex.constEnd())
                return failure(QStringLiteral("gitGraph 切换的分支不存在：") + name);
            currentBranch = it.value();
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("merge"))) {
            QString name;
            QString rest;
            splitGitNameRest(t.mid(5), name, rest);
            if (name.isEmpty())
                return failure(QStringLiteral("gitGraph merge 缺少分支名"));
            const auto it = branchIndex.constFind(name);
            if (it == branchIndex.constEnd())
                return failure(QStringLiteral("gitGraph 合并的分支不存在：") + name);
            const int targetIdx = it.value();
            if (targetIdx == currentBranch)
                return failure(QStringLiteral("gitGraph 不能合并当前分支：") + name);
            const GitAttrs attrs = parseGitAttrs(rest);
            QVector<int> parents;
            const int curHead = branches.at(currentBranch).head;
            const int otherHead = branches.at(targetIdx).head;
            if (curHead >= 0)
                parents.append(curHead);
            if (otherHead >= 0 && otherHead != curHead)
                parents.append(otherHead);
            QString err;
            if (addCommit(attrs, true, parents, err) < 0)
                return failure(err);
            continue;
        }
        if (isFlowKeyword(t, QStringLiteral("cherry-pick"))) {
            const QString rest = t.mid(11).trimmed();
            QString targetId;
            if (rest.contains(QStringLiteral("id:"), Qt::CaseInsensitive))
                targetId = parseGitAttrs(rest).id;
            else
                targetId = stripOuterQuotes(rest);
            if (targetId.isEmpty())
                return failure(QStringLiteral("gitGraph cherry-pick 缺少目标提交 id"));
            const auto it = commitIds.constFind(targetId);
            if (it == commitIds.constEnd())
                return failure(QStringLiteral("gitGraph cherry-pick 目标提交不存在：") + targetId);
            GitAttrs attrs;
            attrs.msg = commits.at(it.value()).msg;
            if (attrs.msg.isEmpty())
                attrs.msg = QStringLiteral("cherry-pick ") + targetId;
            QString err;
            if (addCommit(attrs, false, QVector<int>(), err) < 0)
                return failure(err);
            continue;
        }
        return failure(QStringLiteral("gitGraph 无法识别的指令：") + t);
    }

    if (commits.isEmpty())
        return failure(QStringLiteral("gitGraph 中没有提交记录"));

    const MermaidPalette pal = makeMermaidPalette(st);
    const qreal margin = 28.0;
    const qreal laneGap = lr ? 46.0 : qMax<qreal>(96.0, 0.0);
    const QFont titleFont = makeFont(st, true, false, 2);
    const QFont branchFont = makeFont(st, true, false, -3);
    const QFont idFont = makeFont(st, true, false, -2);
    const QFont msgFont = makeFont(st, false, false, -2);
    const QFont tagFont = makeFont(st, true, false, -4);
    const QFontMetricsF branchFm(branchFont);
    const QFontMetricsF idFm(idFont);
    const QFontMetricsF tagFm(tagFont);

    qreal maxPillW = 0.0;
    qreal pillH = 0.0;
    for (GitBranch& b : branches) {
        b.color = derivePieColor(pal, b.lane);
        b.pillH = qMax<qreal>(24.0, branchFm.height() + 8.0);
        b.pillW = branchFm.horizontalAdvance(b.name) + 34.0;
        maxPillW = qMax(maxPillW, b.pillW);
        pillH = qMax(pillH, b.pillH);
    }
    const qreal actualLaneGap = lr ? laneGap : qMax<qreal>(96.0, maxPillW + 28.0);
    const qreal maxMsgW = lr ? 150.0 : 200.0;

    WrappedText titleWt;
    if (!title.isEmpty())
        titleWt = wrapText(title, titleFont, 560.0, 760.0);
    const qreal titleBlockH = titleWt.lines.isEmpty() ? 0.0 : (titleWt.height + 14.0);
    const qreal contentTop = margin + titleBlockH;

    for (GitCommit& c : commits) {
        c.idW = idFm.horizontalAdvance(c.id);
        c.line1H = idFm.lineSpacing();
        qreal line1W = c.idW;
        if (!c.tag.isEmpty()) {
            c.tagW = tagFm.horizontalAdvance(c.tag);
            c.tagPillW = c.tagW + 12.0;
            c.tagH = qMax<qreal>(16.0, tagFm.height() + 3.0);
            c.line1H = qMax(c.line1H, c.tagH);
            line1W = c.idW + 8.0 + c.tagPillW;
        }
        if (!c.msg.isEmpty())
            c.msgWt = wrapText(c.msg, msgFont, maxMsgW, 260.0);
        const qreal msgW = c.msgWt.lines.isEmpty() ? 0.0 : c.msgWt.maxWidth;
        const qreal msgH = c.msgWt.lines.isEmpty() ? 0.0 : c.msgWt.height;
        c.blockW = qMax(line1W, msgW);
        c.blockH = c.line1H + (msgH > 0.0 ? 4.0 + msgH : 0.0);
    }

    qreal logicalW = 0.0;
    qreal logicalH = 0.0;
    qreal laneX0 = 0.0;
    qreal lanesBottom = 0.0;
    QVector<qreal> lanePos(branches.size(), 0.0);
    if (lr) {
        laneX0 = margin + maxPillW + 28.0;
        commits[0].x = laneX0;
        for (int i = 1; i < commits.size(); ++i)
            commits[i].x = commits[i - 1].x + qMax<qreal>(66.0, commits[i - 1].blockW + 28.0);
        const qreal firstLaneY = contentTop + pillH / 2.0 + 6.0;
        for (int b = 0; b < branches.size(); ++b)
            lanePos[b] = firstLaneY + qreal(b) * actualLaneGap;
        for (GitCommit& c : commits)
            c.y = lanePos.at(c.branch);
        lanesBottom = firstLaneY + qreal(qMax(0, branches.size() - 1)) * actualLaneGap
                      + pillH / 2.0;
        const qreal labelsTop = lanesBottom + 22.0;
        qreal maxBlockH = 0.0;
        qreal maxRight = laneX0 + 40.0;
        for (int i = 0; i < commits.size(); ++i) {
            GitCommit& c = commits[i];
            c.labelX = c.x - 4.0;
            c.labelTop = labelsTop;
            maxBlockH = qMax(maxBlockH, c.blockH);
            maxRight = qMax(maxRight, c.labelX + c.blockW);
        }
        logicalW = qCeil(qMax(maxRight, titleWt.maxWidth) + margin);
        logicalH = qCeil(labelsTop + maxBlockH + margin);
    } else {
        const qreal firstPillTop = contentTop;
        for (int b = 0; b < branches.size(); ++b)
            lanePos[b] = margin + maxPillW / 2.0 + qreal(b) * actualLaneGap;
        const qreal lanesRight = margin + maxPillW + qreal(qMax(0, branches.size() - 1)) * actualLaneGap;
        const qreal laneTopY = firstPillTop + pillH + 18.0;
        commits[0].y = laneTopY;
        for (int i = 1; i < commits.size(); ++i)
            commits[i].y = commits[i - 1].y + qMax<qreal>(48.0, commits[i - 1].blockH + 22.0);
        for (GitCommit& c : commits)
            c.x = lanePos.at(c.branch);
        const qreal xLabel = lanesRight + 30.0;
        qreal maxBlockW = 0.0;
        qreal bottom = 0.0;
        for (GitCommit& c : commits) {
            c.labelX = xLabel;
            c.labelTop = c.y - 10.0;
            maxBlockW = qMax(maxBlockW, c.blockW);
            bottom = qMax(bottom, c.labelTop + c.blockH);
        }
        bottom = qMax(bottom, commits.last().y + 24.0);
        lanesBottom = bottom;
        logicalW = qCeil(qMax(xLabel + maxBlockW, titleWt.maxWidth) + margin);
        logicalH = qCeil(bottom + margin);
    }

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        if (!titleWt.lines.isEmpty()) {
            drawTextLines(p,
                          QRectF(margin, margin, logicalW - 2.0 * margin, titleWt.height),
                          titleWt.lines, titleFont, pal.text, Qt::AlignHCenter,
                          titleWt.lineHeight);
        }

        // 泳道/列参考线
        const QColor guideColor = mixColor(pal.background, pal.line, pal.dark ? 0.36 : 0.20);
        const qreal lrGuideEnd = commits.last().x + 22.0;
        for (int b = 0; b < branches.size(); ++b) {
            p.save();
            p.setPen(QPen(guideColor, 1.2, Qt::SolidLine, Qt::RoundCap));
            if (lr) {
                p.drawLine(QPointF(laneX0 - 12.0, lanePos.at(b)),
                           QPointF(qMax(lrGuideEnd, laneX0 + 24.0), lanePos.at(b)));
            } else {
                const qreal guideTop = contentTop + pillH + 6.0;
                p.drawLine(QPointF(lanePos.at(b), guideTop),
                           QPointF(lanePos.at(b), lanesBottom + 8.0));
            }
            p.restore();
        }

        // 父提交连线
        for (const GitCommit& c : commits) {
            const QColor color = branches.at(c.branch).color;
            const QPointF child(c.x, c.y);
            for (int pi : c.parents) {
                if (pi < 0 || pi >= commits.size())
                    continue;
                const GitCommit& par = commits.at(pi);
                const QPointF parent(par.x, par.y);
                p.save();
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(color, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                if (lr) {
                    if (qAbs(parent.y() - child.y()) < 0.5) {
                        p.drawLine(parent, child);
                    } else {
                        QPainterPath path(parent);
                        const qreal midX = (parent.x() + child.x()) / 2.0;
                        path.cubicTo(QPointF(midX, parent.y()),
                                     QPointF(midX, child.y()), child);
                        p.drawPath(path);
                    }
                } else {
                    if (qAbs(parent.x() - child.x()) < 0.5) {
                        p.drawLine(parent, child);
                    } else {
                        QPainterPath path(parent);
                        const qreal midY = (parent.y() + child.y()) / 2.0;
                        path.cubicTo(QPointF(parent.x(), midY),
                                     QPointF(child.x(), midY), child);
                        p.drawPath(path);
                    }
                }
                p.restore();
            }
        }

        // 无提交分支的短桩线
        for (const GitBranch& b : branches) {
            if (b.firstOwn >= 0)
                continue;
            p.save();
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(b.color, 2.2, Qt::SolidLine, Qt::RoundCap));
            if (lr) {
                const qreal startX = (b.createdFrom >= 0 && b.createdFrom < commits.size())
                                         ? commits.at(b.createdFrom).x + 16.0
                                         : laneX0;
                p.drawLine(QPointF(startX, lanePos.at(b.lane)),
                           QPointF(startX + 34.0, lanePos.at(b.lane)));
                p.setBrush(pal.background);
                p.drawEllipse(QPointF(startX + 34.0, lanePos.at(b.lane)), 3.2, 3.2);
            } else {
                const qreal startY = (b.createdFrom >= 0 && b.createdFrom < commits.size())
                                         ? commits.at(b.createdFrom).y + 16.0
                                         : contentTop + pillH + 18.0;
                p.drawLine(QPointF(lanePos.at(b.lane), startY),
                           QPointF(lanePos.at(b.lane), startY + 32.0));
                p.setBrush(pal.background);
                p.drawEllipse(QPointF(lanePos.at(b.lane), startY + 32.0), 3.2, 3.2);
            }
            p.restore();
        }

        // 提交圆点
        for (const GitCommit& c : commits) {
            const QColor color = branches.at(c.branch).color;
            const QPointF center(c.x, c.y);
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(pal.background);
            p.drawEllipse(center, c.isMerge ? 9.0 : 8.0, c.isMerge ? 9.0 : 8.0);
            if (c.isMerge) {
                p.setBrush(pal.background);
                p.setPen(QPen(color, 2.4));
                p.drawEllipse(center, 7.0, 7.0);
                p.setPen(Qt::NoPen);
                p.setBrush(color);
                p.drawEllipse(center, 2.8, 2.8);
            } else {
                p.setBrush(color);
                p.setPen(QPen(mixColor(color, pal.background, 0.28), 1.0));
                p.drawEllipse(center, 5.5, 5.5);
            }
            p.restore();
        }

        // 分支标签胶囊
        for (const GitBranch& b : branches) {
            QPointF pillPos;
            if (lr) {
                pillPos = QPointF(margin, lanePos.at(b.lane) - b.pillH / 2.0);
            } else {
                pillPos = QPointF(lanePos.at(b.lane) - b.pillW / 2.0,
                                  contentTop + (pillH - b.pillH) / 2.0);
            }
            const QRectF pill(pillPos, QSizeF(b.pillW, b.pillH));
            p.save();
            p.setBrush(mixColor(b.color, pal.background, pal.dark ? 0.78 : 0.88));
            p.setPen(QPen(b.color, 1.2));
            p.drawRoundedRect(pill, 8.0, 8.0);
            p.setPen(Qt::NoPen);
            p.setBrush(b.color);
            p.drawEllipse(QPointF(pill.left() + 12.0, pill.center().y()), 3.5, 3.5);
            p.setFont(branchFont);
            p.setPen(pal.text);
            p.drawText(QRectF(pill.left() + 20.0, pill.top(), pill.width() - 24.0, pill.height()),
                       int(Qt::AlignLeft) | int(Qt::AlignVCenter), b.name);
            p.restore();
        }

        // LR：泳道底部到标签列的短刻度
        if (lr) {
            for (const GitCommit& c : commits) {
                p.save();
                p.setPen(QPen(withAlpha(branches.at(c.branch).color, 150), 1.4,
                              Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(c.x, lanesBottom + 4.0),
                           QPointF(c.x, c.labelTop - 4.0));
                p.restore();
            }
        }

        // 提交标签块
        for (const GitCommit& c : commits) {
            const QColor color = branches.at(c.branch).color;
            p.save();
            p.setFont(idFont);
            p.setPen(pal.text);
            p.drawText(QRectF(c.labelX, c.labelTop, c.idW + 2.0, c.line1H),
                       int(Qt::AlignLeft) | int(Qt::AlignVCenter), c.id);
            if (!c.tag.isEmpty()) {
                const QRectF tagRect(c.labelX + c.idW + 8.0,
                                     c.labelTop + (c.line1H - c.tagH) / 2.0,
                                     c.tagPillW, c.tagH);
                p.setBrush(mixColor(color, pal.background, pal.dark ? 0.60 : 0.80));
                p.setPen(QPen(color, 1.0));
                p.drawRoundedRect(tagRect, tagRect.height() / 2.0, tagRect.height() / 2.0);
                p.setFont(tagFont);
                p.setPen(pal.text);
                p.drawText(tagRect, int(Qt::AlignHCenter) | int(Qt::AlignVCenter), c.tag);
            }
            if (!c.msgWt.lines.isEmpty()) {
                const qreal msgTop = c.labelTop + c.line1H + 4.0;
                drawTextLines(p,
                              QRectF(c.labelX, msgTop, c.blockW + 2.0, c.msgWt.height),
                              c.msgWt.lines, msgFont, pal.mutedText, Qt::AlignLeft,
                              c.msgWt.lineHeight);
            }
            p.restore();
        }
    });
}

// ---------------------------------------------------------------------------
// Mindmap（思维导图）
// ---------------------------------------------------------------------------

struct MindNode {
    QString text;
    int shape = 0;
    int parent = -1;
    QVector<int> children;
    int level = 0;
    int branchOrdinal = -1;
    int side = 0;  // 0 右 / 1 左
    WrappedText wt;
    QSizeF size;
    QRectF rect;
    qreal yCenter = 0.0;
};

int mindmapIndentColumns(const QString& line)
{
    int cols = 0;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char(' '))
            ++cols;
        else if (ch == QLatin1Char('\t'))
            cols += 4;
        else
            break;
    }
    return cols;
}

QString parseMindmapNodeText(const QString& raw, int& shape)
{
    QString content = raw;
    static const QRegularExpression iconRe(QStringLiteral("\\s*::icon\\s*\\([^)]*\\)"));
    content.remove(iconRe);
    static const QRegularExpression classRe(QStringLiteral("\\s*:::[A-Za-z0-9_-]+\\s*$"));
    content.remove(classRe);
    content = content.trimmed();
    shape = 0;
    if (content.isEmpty())
        return QString();

    struct ShapePattern {
        const char* pattern;
        int shape;
    };
    static const ShapePattern patterns[] = {
        {"^([^\\s{}\\[\\]()]+)\\s*\\{\\{(.+)\\}\\}$", 4},
        {"^([^\\s()]+)\\s*\\(\\((.+)\\)\\)$", 3},
        {"^([^\\s\\[\\]]+)\\s*\\[(.+)\\]$", 1},
        {"^([^\\s()]+)\\s*\\((.+)\\)$", 2}
    };
    for (const ShapePattern& sp : patterns) {
        const QRegularExpression re(QString::fromLatin1(sp.pattern));
        const QRegularExpressionMatch m = re.match(content);
        if (m.hasMatch()) {
            const QString inner = stripOuterQuotes(m.captured(2).trimmed());
            if (!inner.isEmpty()) {
                shape = sp.shape;
                return inner;
            }
        }
    }
    if (content.startsWith(QLatin1Char('[')) && content.endsWith(QLatin1Char(']'))
        && content.size() > 2) {
        shape = 1;
        return stripOuterQuotes(content.mid(1, content.size() - 2).trimmed());
    }
    if (content.startsWith(QStringLiteral("((")) && content.endsWith(QStringLiteral("))"))
        && content.size() > 4) {
        shape = 3;
        return stripOuterQuotes(content.mid(2, content.size() - 4).trimmed());
    }
    return stripOuterQuotes(content);
}

MermaidResult renderMindmap(const QStringList& lines, int headerIndex,
                            const MermaidStyle& st)
{
    QVector<MindNode> nodes;
    struct IndentFrame {
        int indent;
        int node;
    };
    QVector<IndentFrame> stack;
    int rootIndent = -1;

    for (int li = headerIndex + 1; li < lines.size(); ++li) {
        if (li - headerIndex > 4000)
            return failure(QStringLiteral("mindmap 源码行数过多，无法渲染"));
        const QString raw = lines.at(li);
        const QString t = stripMermaidComment(raw).trimmed();
        if (t.isEmpty())
            continue;
        if (t.startsWith(QStringLiteral("::")))
            continue;
        const int indent = mindmapIndentColumns(raw);
        int shape = 0;
        const QString text = parseMindmapNodeText(t, shape);
        if (text.isEmpty())
            continue;

        int parent = -1;
        int level = 0;
        if (nodes.isEmpty()) {
            rootIndent = indent;
        } else {
            if (indent <= rootIndent)
                return failure(QStringLiteral("mindmap 只允许一个根节点（子节点需缩进）"));
            while (!stack.isEmpty() && stack.last().indent >= indent)
                stack.removeLast();
            if (stack.isEmpty())
                return failure(QStringLiteral("mindmap 缩进层级无效：") + t);
            parent = stack.last().node;
            level = nodes.at(parent).level + 1;
            if (level > 12)
                return failure(QStringLiteral("mindmap 层级过深，无法渲染"));
        }
        if (nodes.size() >= 300)
            return failure(QStringLiteral("mindmap 节点数量过多，无法渲染"));
        MindNode node;
        node.text = text;
        node.shape = shape;
        node.parent = parent;
        node.level = level;
        const int idx = nodes.size();
        if (parent >= 0)
            nodes[parent].children.append(idx);
        nodes.append(node);
        stack.append(IndentFrame{indent, idx});
    }

    if (nodes.isEmpty())
        return failure(QStringLiteral("mindmap 中没有节点"));

    const MermaidPalette pal = makeMermaidPalette(st);
    const qreal margin = 28.0;
    const QFont rootFont = makeFont(st, true, false, 1);
    const QFont level1Font = makeFont(st, true, false, 0);
    const QFont deepFont = makeFont(st, false, false, -1);

    for (MindNode& node : nodes) {
        const QFont& font = node.level == 0 ? rootFont : (node.level == 1 ? level1Font : deepFont);
        const qreal wrapW = node.level == 0 ? 220.0 : (node.level == 1 ? 170.0 : 160.0);
        node.wt = wrapText(node.text, font, wrapW, wrapW * 2.0 + 80.0);
        if (node.wt.lines.isEmpty())
            node.wt = wrapText(node.text, font, wrapW, 360.0);
        const qreal textW = node.wt.maxWidth;
        const qreal textH = node.wt.height;
        if (node.level == 0) {
            node.size = QSizeF(qMax<qreal>(80.0, textW + 40.0),
                               qMax<qreal>(44.0, textH + 24.0));
        } else if (node.level == 1) {
            node.size = QSizeF(qMax<qreal>(64.0, textW + 28.0),
                               qMax<qreal>(36.0, textH + 18.0));
        } else {
            node.size = QSizeF(qMax<qreal>(32.0, textW + 16.0), textH + 14.0);
        }
    }

    const int n = nodes.size();
    QVector<qreal> subH(n, -1.0);
    std::function<qreal(int)> calcH = [&](int idx) -> qreal {
        if (subH.at(idx) >= 0.0)
            return subH.at(idx);
        const MindNode& node = nodes.at(idx);
        if (node.children.isEmpty()) {
            subH[idx] = node.size.height();
            return subH[idx];
        }
        const qreal gap = nodes.at(node.children.first()).level == 1 ? 16.0 : 10.0;
        qreal sum = 0.0;
        for (int k = 0; k < node.children.size(); ++k) {
            if (k > 0)
                sum += gap;
            sum += calcH(node.children.at(k));
        }
        subH[idx] = qMax(node.size.height(), sum);
        return subH[idx];
    };
    calcH(0);

    std::function<void(int, int, int)> assignBranch = [&](int idx, int ordinal, int side) {
        nodes[idx].branchOrdinal = ordinal;
        nodes[idx].side = side;
        for (int child : nodes.at(idx).children)
            assignBranch(child, ordinal, side);
    };
    QVector<int> rightBranches;
    QVector<int> leftBranches;
    qreal rightH = 0.0;
    qreal leftH = 0.0;
    for (int k = 0; k < nodes.at(0).children.size(); ++k) {
        const int child = nodes.at(0).children.at(k);
        const qreal h = calcH(child);
        if (rightH <= leftH) {
            rightBranches.append(child);
            rightH += h;
            assignBranch(child, k, 0);
        } else {
            leftBranches.append(child);
            leftH += h;
            assignBranch(child, k, 1);
        }
    }

    int maxDepthR = 0;
    int maxDepthL = 0;
    for (const MindNode& node : nodes) {
        if (node.level == 0)
            continue;
        if (node.side == 0)
            maxDepthR = qMax(maxDepthR, node.level);
        else
            maxDepthL = qMax(maxDepthL, node.level);
    }
    QVector<qreal> colWidthR(maxDepthR + 1, 0.0);
    QVector<qreal> colWidthL(maxDepthL + 1, 0.0);
    for (const MindNode& node : nodes) {
        if (node.level == 0)
            continue;
        if (node.side == 0)
            colWidthR[node.level] = qMax(colWidthR.at(node.level), node.size.width());
        else
            colWidthL[node.level] = qMax(colWidthL.at(node.level), node.size.width());
    }
    QVector<qreal> colLeftR(maxDepthR + 1, 0.0);
    QVector<qreal> colRightL(maxDepthL + 1, 0.0);
    {
        qreal x = nodes.at(0).size.width() / 2.0 + 48.0;
        for (int d = 1; d <= maxDepthR; ++d) {
            colLeftR[d] = x;
            x += colWidthR.at(d) + 34.0;
        }
        qreal rightEdge = -nodes.at(0).size.width() / 2.0 - 48.0;
        for (int d = 1; d <= maxDepthL; ++d) {
            colRightL[d] = rightEdge;
            rightEdge -= colWidthL.at(d) + 34.0;
        }
    }

    const qreal level1Gap = 18.0;
    std::function<void(int, qreal)> placeSubtree = [&](int idx, qreal topY) {
        MindNode& node = nodes[idx];
        const qreal h = subH.at(idx);
        const qreal nodeCY = topY + h / 2.0;
        if (!node.children.isEmpty()) {
            const qreal gap = nodes.at(node.children.first()).level == 1 ? 16.0 : 10.0;
            qreal childrenTotal = 0.0;
            for (int k = 0; k < node.children.size(); ++k) {
                if (k > 0)
                    childrenTotal += gap;
                childrenTotal += subH.at(node.children.at(k));
            }
            qreal childTop = topY + (h - childrenTotal) / 2.0;
            for (int child : node.children) {
                placeSubtree(child, childTop);
                childTop += subH.at(child) + gap;
            }
        }
        node.yCenter = nodeCY;
    };
    auto layoutSide = [&](const QVector<int>& branches) {
        qreal total = 0.0;
        for (int k = 0; k < branches.size(); ++k) {
            if (k > 0)
                total += level1Gap;
            total += subH.at(branches.at(k));
        }
        qreal cursor = -total / 2.0;
        for (int child : branches) {
            placeSubtree(child, cursor);
            cursor += subH.at(child) + level1Gap;
        }
    };
    layoutSide(rightBranches);
    layoutSide(leftBranches);

    nodes[0].yCenter = 0.0;
    nodes[0].rect = QRectF(-nodes.at(0).size.width() / 2.0,
                           -nodes.at(0).size.height() / 2.0,
                           nodes.at(0).size.width(), nodes.at(0).size.height());
    for (int i = 1; i < n; ++i) {
        MindNode& node = nodes[i];
        const qreal w = node.size.width();
        const qreal h = node.size.height();
        qreal left = 0.0;
        if (node.side == 0) {
            left = colLeftR.at(node.level);
        } else {
            left = colRightL.at(node.level) - w;
        }
        node.rect = QRectF(left, node.yCenter - h / 2.0, w, h);
    }

    qreal minX = 1.0e18;
    qreal minY = 1.0e18;
    qreal maxX = -1.0e18;
    qreal maxY = -1.0e18;
    for (const MindNode& node : nodes) {
        minX = qMin(minX, node.rect.left());
        minY = qMin(minY, node.rect.top());
        maxX = qMax(maxX, node.rect.right());
        maxY = qMax(maxY, node.rect.bottom());
    }
    const qreal boundsW = maxX - minX;
    const qreal boundsH = maxY - minY;
    const qreal logicalW = qCeil(boundsW + 2.0 * margin);
    const qreal logicalH = qCeil(boundsH + 2.0 * margin);
    const QPointF offset((logicalW - boundsW) / 2.0 - minX,
                         (logicalH - boundsH) / 2.0 - minY);

    if (gAudit.enabled) {
        gAudit.mindmapNodeRects.clear();
        for (const MindNode& node : nodes)
            gAudit.mindmapNodeRects.append(node.rect.translated(offset));
    }

    QVector<QColor> branchColors;
    for (int k = 0; k < nodes.at(0).children.size(); ++k)
        branchColors.append(derivePieColor(pal, k + 1));

    return paintCanvas(logicalW, logicalH, st, [&](QPainter& p) {
        p.save();
        p.translate(offset);

        // 平滑贝塞尔连接线
        for (int i = 1; i < n; ++i) {
            const MindNode& node = nodes.at(i);
            const MindNode& parent = nodes.at(node.parent);
            QPointF start;
            QPointF end;
            if (node.side == 0) {
                start = QPointF(parent.rect.right(), parent.rect.center().y());
                end = QPointF(node.rect.left(), node.rect.center().y());
            } else {
                start = QPointF(parent.rect.left(), parent.rect.center().y());
                end = QPointF(node.rect.right(), node.rect.center().y());
            }
            const QColor color = branchColors.value(node.branchOrdinal, pal.nodeBorder);
            p.save();
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(withAlpha(color, node.level == 1 ? 235 : 190),
                          node.level == 1 ? 2.6 : 1.8, Qt::SolidLine, Qt::RoundCap,
                          Qt::RoundJoin));
            QPainterPath path(start);
            const qreal midX = start.x() + (end.x() - start.x()) * 0.5;
            path.cubicTo(QPointF(midX, start.y()), QPointF(midX, end.y()), end);
            p.drawPath(path);
            p.restore();
        }

        // 节点
        for (int i = 0; i < n; ++i) {
            const MindNode& node = nodes.at(i);
            const QRectF r = node.rect;
            const QColor branchColor = branchColors.value(node.branchOrdinal, pal.nodeBorder);
            if (node.level == 0) {
                QPainterPath path;
                const qreal radius = r.height() / 2.0;
                path.addRoundedRect(r, radius, radius);
                drawSoftShadow(p, path, pal.dark);
                QLinearGradient grad(r.topLeft(), r.bottomLeft());
                const QColor bottomColor = mixColor(
                    pal.nodeBorder, pal.dark ? pal.background : QColor(QStringLiteral("#1E1B4B")),
                    pal.dark ? 0.28 : 0.36);
                grad.setColorAt(0.0, pal.nodeBorder);
                grad.setColorAt(1.0, bottomColor);
                p.save();
                p.setBrush(grad);
                p.setPen(QPen(mixColor(pal.nodeBorder, pal.background, 0.10), 1.2));
                p.drawPath(path);
                drawTextLines(p, r.adjusted(8.0, 0.0, -8.0, 0.0), node.wt.lines, rootFont,
                              contrastInk(pal, mixColor(pal.nodeBorder, bottomColor, 0.5)),
                              Qt::AlignHCenter, node.wt.lineHeight);
                p.restore();
            } else if (node.level == 1) {
                QPainterPath path;
                const qreal radius = node.shape == 3 ? r.height() / 2.0 : 10.0;
                path.addRoundedRect(r, radius, radius);
                drawSoftShadow(p, path, pal.dark);
                p.save();
                p.setBrush(mixColor(branchColor, pal.background, pal.dark ? 0.72 : 0.86));
                p.setPen(QPen(branchColor, 1.4));
                p.drawPath(path);
                drawTextLines(p, r.adjusted(14.0, 0.0, -14.0, 0.0), node.wt.lines, level1Font,
                              pal.text, Qt::AlignLeft, node.wt.lineHeight);
                p.restore();
            } else {
                drawTextLines(p, QRectF(r.left() + 8.0, r.top() + 5.0, r.width() - 16.0,
                                        node.wt.height),
                              node.wt.lines, deepFont, pal.text, Qt::AlignLeft,
                              node.wt.lineHeight);
                p.save();
                p.setPen(QPen(withAlpha(branchColor, 175), 1.8, Qt::SolidLine, Qt::RoundCap));
                const qreal underlineY = r.top() + 5.0 + node.wt.height + 3.0;
                p.drawLine(QPointF(r.left() + 6.0, underlineY),
                           QPointF(r.right() - 6.0, underlineY));
                p.restore();
            }
        }
        p.restore();
    });
}

} // namespace

MermaidPalette mermaidPaletteFor(const MermaidStyle& style)
{
    return makeMermaidPalette(normalizeStyle(style));
}

QStringList supportedMermaidTypes()
{
    return QStringList() << QStringLiteral("flowchart") << QStringLiteral("graph")
                         << QStringLiteral("sequenceDiagram") << QStringLiteral("stateDiagram")
                         << QStringLiteral("classDiagram") << QStringLiteral("pie")
                         << QStringLiteral("gantt") << QStringLiteral("erDiagram")
                         << QStringLiteral("journey") << QStringLiteral("gitGraph")
                         << QStringLiteral("mindmap");
}

MermaidResult renderMermaid(const QString& source, const MermaidStyle& style)
{
    const MermaidStyle st = normalizeStyle(style);
    QString src = source;
    if (src.startsWith(QChar(0xFEFF)))
        src.remove(0, 1);
    src.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    src.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    const QStringList lines = src.split(QLatin1Char('\n'));

    int headerIndex = -1;
    for (int i = 0; i < lines.size(); ++i) {
        const QString trimmed = lines.at(i).trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QStringLiteral("%%")))
            continue;
        headerIndex = i;
        break;
    }
    if (headerIndex < 0)
        return failure(QStringLiteral("Mermaid 源码为空或仅包含注释，需要图表类型声明"));

    const QString header = stripMermaidComment(lines.at(headerIndex)).trimmed();
    QStringList headerTokens;
    {
        const QStringList raw = header.split(QRegularExpression(QStringLiteral("[\\s;]+")),
                                             Qt::SkipEmptyParts);
        headerTokens = raw;
    }
    if (headerTokens.isEmpty())
        return failure(QStringLiteral("Mermaid 源码为空或缺少图表类型"));
    const QString type = headerTokens.first();
    if (type == QLatin1String("flowchart") || type == QLatin1String("graph")) {
        FlowGraph g;
        QStringList headerParts;
        splitFlowStatements(header, headerParts);
        if (!headerParts.isEmpty()) {
            const QStringList toks = headerParts.takeFirst().split(
                QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            if (toks.size() > 1) {
                const QString dir = toks.at(1).trimmed().toUpper();
                if (dir == QLatin1String("TD") || dir == QLatin1String("TB")
                    || dir == QLatin1String("LR") || dir == QLatin1String("RL")
                    || dir == QLatin1String("BT"))
                    g.direction = dir;
            }
        }
        QStringList statements;
        for (const QString& part : headerParts)
            statements.append(part);
        for (int i = headerIndex + 1; i < lines.size(); ++i) {
            if (statements.size() > 6000)
                return failure(QStringLiteral("流程图语句过多，无法渲染"));
            QString line = stripMermaidComment(lines.at(i)).trimmed();
            if (line.isEmpty())
                continue;
            splitFlowStatements(line, statements);
        }
        for (QString stmt : statements) {
            stmt = stmt.trimmed();
            if (stmt.isEmpty())
                continue;
            if (isFlowKeyword(stmt, QStringLiteral("subgraph"))) {
                parseFlowSubgraphHeader(stmt.mid(8).trimmed(), g);
                continue;
            }
            if (stmt.compare(QStringLiteral("end"), Qt::CaseInsensitive) == 0) {
                if (!g.subgraphStack.isEmpty())
                    g.subgraphStack.removeLast();
                continue;
            }
            if (isIgnoredFlowStatement(stmt))
                continue;
            parseFlowStatement(stmt, g);
        }
        return renderFlowGraph(g, st);
    }
    if (type == QLatin1String("sequenceDiagram"))
        return renderSequenceDiagram(lines, headerIndex, st);
    if (type == QLatin1String("stateDiagram") || type == QLatin1String("stateDiagram-v2"))
        return renderStateDiagram(lines, headerIndex, st);
    if (type == QLatin1String("classDiagram") || type == QLatin1String("classDiagram-v2"))
        return renderClassDiagram(lines, headerIndex, st);
    if (type == QLatin1String("pie"))
        return renderPie(header, lines, headerIndex, st);
    if (type == QLatin1String("gantt"))
        return renderGantt(lines, headerIndex, st);
    if (type == QLatin1String("erDiagram"))
        return renderErDiagram(lines, headerIndex, st);
    if (type == QLatin1String("journey"))
        return renderJourney(lines, headerIndex, st);
    if (type == QLatin1String("gitGraph") || type == QLatin1String("gitGraph:"))
        return renderGitGraph(header, lines, headerIndex, st);
    if (type == QLatin1String("mindmap"))
        return renderMindmap(lines, headerIndex, st);
    return failure(QStringLiteral("暂不支持的图表类型：") + type);
}

namespace detail {

QString mermaidLayoutAudit(const QString& source, const MermaidStyle& style)
{
    gAudit = LayoutAuditState();
    gAudit.enabled = true;
    const MermaidResult res = renderMermaid(source, style);
    gAudit.enabled = false;

    int labelNodeOverlaps = 0;
    int labelLabelOverlaps = 0;
    for (int i = 0; i < gAudit.labelRects.size(); ++i) {
        for (const QRectF& n : gAudit.nodeRects) {
            if (rectOverlapArea(gAudit.labelRects.at(i), n) > 0.0)
                ++labelNodeOverlaps;
        }
        for (int j = i + 1; j < gAudit.labelRects.size(); ++j) {
            if (rectOverlapArea(gAudit.labelRects.at(i), gAudit.labelRects.at(j)) > 0.0)
                ++labelLabelOverlaps;
        }
    }
    int mindmapNodeOverlaps = 0;
    for (int i = 0; i < gAudit.mindmapNodeRects.size(); ++i) {
        for (int j = i + 1; j < gAudit.mindmapNodeRects.size(); ++j) {
            if (rectOverlapArea(gAudit.mindmapNodeRects.at(i),
                                gAudit.mindmapNodeRects.at(j)) > 0.0)
                ++mindmapNodeOverlaps;
        }
    }
    int seqLabelLabelOverlaps = 0;
    for (int i = 0; i < gAudit.seqLabelRects.size(); ++i) {
        for (int j = i + 1; j < gAudit.seqLabelRects.size(); ++j) {
            if (rectOverlapArea(gAudit.seqLabelRects.at(i), gAudit.seqLabelRects.at(j)) > 0.0)
                ++seqLabelLabelOverlaps;
        }
    }
    int seqLabelCardOverlaps = 0;
    for (const QRectF& lr : gAudit.seqLabelRects) {
        for (const QRectF& cr : gAudit.seqCardRects) {
            if (rectOverlapArea(lr, cr) > 0.0)
                ++seqLabelCardOverlaps;
        }
    }
    int seqCardCardOverlaps = 0;
    for (int i = 0; i < gAudit.seqCardRects.size(); ++i) {
        for (int j = i + 1; j < gAudit.seqCardRects.size(); ++j) {
            if (rectOverlapArea(gAudit.seqCardRects.at(i), gAudit.seqCardRects.at(j)) > 0.0)
                ++seqCardCardOverlaps;
        }
    }
    int seqLabelOutOfBounds = 0;
    if (!gAudit.seqCanvasRect.isEmpty()) {
        for (const QRectF& lr : gAudit.seqLabelRects) {
            if (!gAudit.seqCanvasRect.adjusted(-0.5, -0.5, 0.5, 0.5).contains(lr))
                ++seqLabelOutOfBounds;
        }
    }
    return QStringLiteral("ok=%1;labels=%2;labelNodeOverlaps=%3;labelLabelOverlaps=%4;"
                          "parallelGroups=%5;parallelSeparated=%6;edgeNodeOverlaps=%7;"
                          "components=%8;maxDiamondW=%9;maxDiamondH=%10;diagonalEdges=%11;"
                          "straightEdges=%12;mindmapNodes=%13;mindmapNodeOverlaps=%14"
                          ";seqParticipants=%15;seqLabels=%16;seqLabelLabelOverlaps=%17"
                          ";seqLabelCardOverlaps=%18;seqCardCardOverlaps=%19"
                          ";seqLabelOutOfBounds=%20;seqActivations=%21;seqBlocks=%22"
                          ";seqNotes=%23;seqLogicalW=%24;seqAutoClosedActivations=%25"
                          ";seqNumberedMessages=%26;seqMaxCardWidth=%27;seqMaxCardLines=%28"
                          ";seqMaxLabelLines=%29;seqMaxLabelWidth=%30")
        .arg(res.ok ? 1 : 0)
        .arg(gAudit.labelRects.size())
        .arg(labelNodeOverlaps)
        .arg(labelLabelOverlaps)
        .arg(gAudit.parallelGroups)
        .arg(gAudit.parallelSeparated)
        .arg(gAudit.edgeNodeOverlaps)
        .arg(gAudit.componentCount)
        .arg(gAudit.maxDiamondW, 0, 'f', 1)
        .arg(gAudit.maxDiamondH, 0, 'f', 1)
        .arg(gAudit.diagonalEdges)
        .arg(gAudit.straightEdges)
        .arg(gAudit.mindmapNodeRects.size())
        .arg(mindmapNodeOverlaps)
        .arg(gAudit.seqParticipants)
        .arg(gAudit.seqLabelRects.size())
        .arg(seqLabelLabelOverlaps)
        .arg(seqLabelCardOverlaps)
        .arg(seqCardCardOverlaps)
        .arg(seqLabelOutOfBounds)
        .arg(gAudit.seqActivations)
        .arg(gAudit.seqBlocks)
        .arg(gAudit.seqNotes)
        .arg(gAudit.seqLogicalW, 0, 'f', 1)
        .arg(gAudit.seqAutoClosedActivations)
        .arg(gAudit.seqNumberedMessages)
        .arg(gAudit.seqMaxCardWidth, 0, 'f', 1)
        .arg(gAudit.seqMaxCardLines)
        .arg(gAudit.seqMaxLabelLines)
        .arg(gAudit.seqMaxLabelWidth, 0, 'f', 1);
}

} // namespace detail

} // namespace qingmo
