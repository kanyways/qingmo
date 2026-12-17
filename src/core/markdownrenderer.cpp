// QingMo - Markdown 渲染实现（md4c）
#include "core/markdownrenderer.h"
#include "core/syntaxhighlight.h"

#include <QByteArray>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <functional>

extern "C" {
#include "md4c.h"
#include "md4c-html.h"
}

namespace qingmo {

namespace {

constexpr unsigned kParserFlags = MD_DIALECT_GITHUB | MD_FLAG_PERMISSIVEATXHEADERS
                                  | MD_FLAG_WIKILINKS | MD_FLAG_LATEXMATHSPANS;

void appendOutput(const MD_CHAR* text, MD_SIZE size, void* userdata)
{
    static_cast<QByteArray*>(userdata)->append(text, static_cast<int>(size));
}

// 递归渲染脚注定义内容时使用 options.footnotes = false 再次调用内部渲染
QString renderMarkdownInternal(const QString& markdown, const RenderOptions& options, int depth = 0);

QString unescapeHtmlAttribute(const QString& s)
{
    QString out = s;
    out.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    out.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    out.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    out.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return out;
}

// ---- ==高亮== 预处理 ----

struct FenceInfo {
    bool valid = false;
    QChar ch = QLatin1Char('\0');
    int length = 0;
};

int nextLineStart(const QString& src, int lineStart)
{
    const int nl = src.indexOf(QLatin1Char('\n'), lineStart);
    return nl < 0 ? src.size() : nl + 1;
}

FenceInfo fenceOpeningAt(const QString& src, int lineStart)
{
    const int n = src.size();
    int p = lineStart;
    int spaces = 0;
    while (p < n && src.at(p) == QLatin1Char(' ') && spaces < 4) {
        ++p;
        ++spaces;
    }
    if (spaces > 3 || p >= n) {
        return {};
    }
    const QChar ch = src.at(p);
    if (ch != QLatin1Char('`') && ch != QLatin1Char('~')) {
        return {};
    }
    int len = 0;
    while (p + len < n && src.at(p + len) == ch) {
        ++len;
    }
    if (len < 3) {
        return {};
    }
    // CommonMark：反引号围栏的信息串中不能包含反引号
    if (ch == QLatin1Char('`')) {
        const int nl = src.indexOf(QLatin1Char('\n'), p + len);
        const int lineEnd = (nl < 0) ? n : nl;
        for (int q = p + len; q < lineEnd; ++q) {
            if (src.at(q) == QLatin1Char('`')) {
                return {};
            }
        }
    }
    return {true, ch, len};
}

int fencedBlockEnd(const QString& src, int afterOpeningLine, QChar fenceChar, int fenceLen)
{
    const int n = src.size();
    int pos = afterOpeningLine;
    while (pos < n) {
        int p = pos;
        int spaces = 0;
        while (p < n && src.at(p) == QLatin1Char(' ') && spaces < 4) {
            ++p;
            ++spaces;
        }
        if (spaces <= 3 && p < n && src.at(p) == fenceChar) {
            int len = 0;
            while (p + len < n && src.at(p + len) == fenceChar) {
                ++len;
            }
            if (len >= fenceLen) {
                int q = p + len;
                while (q < n
                       && (src.at(q) == QLatin1Char(' ') || src.at(q) == QLatin1Char('\t')
                           || src.at(q) == QLatin1Char('\r'))) {
                    ++q;
                }
                if (q >= n || src.at(q) == QLatin1Char('\n')) {
                    return (q < n) ? q + 1 : n;
                }
            }
        }
        const int nl = src.indexOf(QLatin1Char('\n'), pos);
        if (nl < 0) {
            break;
        }
        pos = nl + 1;
    }
    return n;
}

bool blankLineStartsAfter(const QString& src, int newlineIndex)
{
    const int n = src.size();
    int p = newlineIndex + 1;
    while (p < n
           && (src.at(p) == QLatin1Char(' ') || src.at(p) == QLatin1Char('\t')
               || src.at(p) == QLatin1Char('\r'))) {
        ++p;
    }
    return p >= n || src.at(p) == QLatin1Char('\n');
}

int inlineCodeEnd(const QString& src, int searchFrom, int runLength)
{
    const int n = src.size();
    int p = searchFrom;
    while (p < n) {
        const QChar c = src.at(p);
        if (c == QLatin1Char('\n') && blankLineStartsAfter(src, p)) {
            return -1;
        }
        if (c == QLatin1Char('`')) {
            int len = 0;
            while (p + len < n && src.at(p + len) == QLatin1Char('`')) {
                ++len;
            }
            if (len == runLength) {
                return p + len;
            }
            p += len;
            continue;
        }
        ++p;
    }
    return -1;
}

bool isHighlightOpener(const QString& src, int pos)
{
    const int n = src.size();
    if (pos + 2 >= n) {
        return false;
    }
    if (pos > 0 && src.at(pos - 1) == QLatin1Char('=')) {
        return false;
    }
    const QChar after = src.at(pos + 2);
    if (after == QLatin1Char('=') || after.isSpace()) {
        return false;
    }
    return true;
}

bool findHighlightCloser(const QString& src, int openerPos, int* closerOut)
{
    const int n = src.size();
    int p = openerPos + 2;
    while (p < n) {
        if (p == 0 || src.at(p - 1) == QLatin1Char('\n')) {
            if (fenceOpeningAt(src, p).valid) {
                return false;
            }
        }
        const QChar c = src.at(p);
        if (c == QLatin1Char('`')) {
            int len = 0;
            while (p + len < n && src.at(p + len) == QLatin1Char('`')) {
                ++len;
            }
            const int after = inlineCodeEnd(src, p + len, len);
            p = (after > 0) ? after : p + len;
            continue;
        }
        if (c == QLatin1Char('\n')) {
            if (blankLineStartsAfter(src, p)) {
                return false;
            }
            ++p;
            continue;
        }
        if (c == QLatin1Char('=')) {
            int len = 0;
            while (p + len < n && src.at(p + len) == QLatin1Char('=')) {
                ++len;
            }
            if (len == 2 && p > openerPos + 2 && !src.at(p - 1).isSpace()
                && src.at(p - 1) != QLatin1Char('=')) {
                *closerOut = p;
                return true;
            }
            p += len;
            continue;
        }
        ++p;
    }
    return false;
}

/**
 * 把不在围栏代码块、行内反引号内的 ==文本== 转换为 Qt 可显示的高亮标记。
 * md4c 会让内部文本继续走常规 Markdown 解析，因此这里只做 HTML 转义，
 * 保留 `<mark>` 语义并用带背景色的 span 确保 Qt 富文本能显示。
 */
QString preprocessHighlights(const QString& src)
{
    if (!src.contains(QLatin1String("=="))) {
        return src;
    }
    const int n = src.size();
    QString out;
    out.reserve(n + 64);
    int i = 0;
    bool lineStart = true;
    while (i < n) {
        if (lineStart) {
            const FenceInfo fence = fenceOpeningAt(src, i);
            if (fence.valid) {
                const int bodyStart = nextLineStart(src, i);
                const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
                out += src.mid(i, end - i);
                i = end;
                lineStart = true;
                continue;
            }
        }
        const QChar c = src.at(i);
        if (c == QLatin1Char('`')) {
            int len = 0;
            while (i + len < n && src.at(i + len) == QLatin1Char('`')) {
                ++len;
            }
            const int after = inlineCodeEnd(src, i + len, len);
            if (after > 0) {
                out += src.mid(i, after - i);
                i = after;
            } else {
                out += src.mid(i, len);
                i += len;
            }
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('=') && i + 1 < n && src.at(i + 1) == QLatin1Char('=')) {
            int run = 2;
            while (i + run < n && src.at(i + run) == QLatin1Char('=')) {
                ++run;
            }
            if (run == 2 && isHighlightOpener(src, i)) {
                int closer = -1;
                if (findHighlightCloser(src, i, &closer)) {
                    const QString inner = src.mid(i + 2, closer - (i + 2));
                    out += QStringLiteral(
                        "<span style=\"background-color: #fff3a3; color: inherit;\"><mark>");
                    out += inner.toHtmlEscaped();
                    out += QStringLiteral("</mark></span>");
                    i = closer + 2;
                    lineStart = false;
                    continue;
                }
            }
            out += src.mid(i, run);
            i += run;
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('\n')) {
            out += c;
            ++i;
            lineStart = true;
            continue;
        }
        out += c;
        ++i;
        lineStart = false;
    }
    return out;
}

// ---- 脚注（GFM [^id] 引用与 [^id]: 定义） ----

struct FootnoteDefinitions {
    QString body;
    QHash<QString, QString> definitions;
};

struct FootnoteRefState {
    QHash<QString, int> numberByLabel;
    QVector<QString> contentByNumber;
    QVector<int> refCountByNumber;
};

bool isValidFootnoteLabelChar(QChar c)
{
    if (c == QLatin1Char(' ')) {
        return true;
    }
    if (c.isSpace() || (c.unicode() < 0x20 || c.unicode() == 0x7F)) {
        return false;
    }
    switch (c.unicode()) {
    case '[':
    case ']':
    case '<':
    case '>':
    case '&':
    case '"':
    case '\'':
    case '\\':
    case '`':
        return false;
    default:
        return true;
    }
}

bool isValidFootnoteLabel(const QString& label)
{
    const QString trimmed = label.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    for (const QChar c : trimmed) {
        if (!isValidFootnoteLabelChar(c)) {
            return false;
        }
    }
    return true;
}

QString normalizeFootnoteLabel(const QString& label)
{
    return label.trimmed().toCaseFolded();
}

int footnoteLineEnd(const QString& src, int pos, int* nextOut)
{
    const int n = src.size();
    const int nl = src.indexOf(QLatin1Char('\n'), pos);
    int contentEnd = (nl < 0) ? n : nl;
    if (contentEnd > pos && src.at(contentEnd - 1) == QLatin1Char('\r')) {
        --contentEnd;
    }
    if (nextOut) {
        *nextOut = (nl < 0) ? n : nl + 1;
    }
    return contentEnd;
}

bool isFootnoteContinuationLine(const QString& line)
{
    if (line.isEmpty()) {
        return false;
    }
    if (line.at(0) == QLatin1Char('\t')) {
        return true;
    }
    int spaces = 0;
    while (spaces < line.size() && spaces < 4 && line.at(spaces) == QLatin1Char(' ')) {
        ++spaces;
    }
    return spaces >= 4;
}

QString stripFootnoteContinuationIndent(const QString& line)
{
    if (line.startsWith(QLatin1Char('\t'))) {
        return line.mid(1);
    }
    int spaces = 0;
    while (spaces < line.size() && spaces < 4 && line.at(spaces) == QLatin1Char(' ')) {
        ++spaces;
    }
    return line.mid(spaces);
}

FootnoteDefinitions extractFootnoteDefinitions(const QString& src)
{
    FootnoteDefinitions result;
    result.body.reserve(src.size());
    const int n = src.size();
    int pos = 0;
    bool prevLineBlank = true;

    auto appendParagraphSeparator = [&result]() {
        if (result.body.isEmpty()) {
            return;
        }
        if (!result.body.endsWith(QLatin1Char('\n'))) {
            result.body += QStringLiteral("\n\n");
        } else if (!result.body.endsWith(QStringLiteral("\n\n"))) {
            result.body += QLatin1Char('\n');
        }
    };

    while (pos < n) {
        const FenceInfo fence = fenceOpeningAt(src, pos);
        if (fence.valid) {
            const int bodyStart = nextLineStart(src, pos);
            const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
            result.body += src.mid(pos, end - pos);
            pos = end;
            prevLineBlank = false;
            continue;
        }
        int nextPos = 0;
        const int lineEnd = footnoteLineEnd(src, pos, &nextPos);
        const QString line = src.mid(pos, lineEnd - pos);

        bool indentedCode = false;
        if (prevLineBlank) {
            int p = 0;
            int spaces = 0;
            while (p < line.size() && line.at(p) == QLatin1Char(' ') && spaces < 4) {
                ++p;
                ++spaces;
            }
            if (spaces >= 4 || (!line.isEmpty() && line.at(0) == QLatin1Char('\t'))) {
                indentedCode = true;
            }
        }

        if (!indentedCode) {
            int p = 0;
            while (p < line.size() && p < 3 && line.at(p) == QLatin1Char(' ')) {
                ++p;
            }
            if (p + 2 <= line.size() && line.at(p) == QLatin1Char('[')
                && p + 1 < line.size() && line.at(p + 1) == QLatin1Char('^')) {
                const int close = line.indexOf(QLatin1Char(']'), p + 2);
                if (close > p + 2 && close + 1 < line.size()
                    && line.at(close + 1) == QLatin1Char(':')) {
                    const QString label = line.mid(p + 2, close - (p + 2));
                    if (isValidFootnoteLabel(label)) {
                        const QString key = normalizeFootnoteLabel(label);
                        QString first = line.mid(close + 2).trimmed();
                        QStringList contentLines;
                        if (!first.isEmpty()) {
                            contentLines.append(first);
                        }
                        int contentPos = nextPos;
                        while (contentPos < n) {
                            int probeNext = 0;
                            const int probeEnd = footnoteLineEnd(src, contentPos, &probeNext);
                            const QString probeLine = src.mid(contentPos, probeEnd - contentPos);
                            if (probeLine.trimmed().isEmpty()) {
                                int scan = contentPos;
                                int blankCount = 0;
                                while (scan < n) {
                                    int scNext = 0;
                                    const int scEnd = footnoteLineEnd(src, scan, &scNext);
                                    const QString scLine = src.mid(scan, scEnd - scan);
                                    if (scLine.trimmed().isEmpty()) {
                                        ++blankCount;
                                        scan = scNext;
                                    } else {
                                        break;
                                    }
                                }
                                if (scan >= n) {
                                    break;
                                }
                                int scNext = 0;
                                const int scEnd = footnoteLineEnd(src, scan, &scNext);
                                const QString scLine = src.mid(scan, scEnd - scan);
                                if (!isFootnoteContinuationLine(scLine)) {
                                    break;
                                }
                                for (int b = 0; b < blankCount; ++b) {
                                    contentLines.append(QString());
                                }
                                contentPos = scan;
                                continue;
                            }
                            if (!isFootnoteContinuationLine(probeLine)) {
                                break;
                            }
                            contentLines.append(stripFootnoteContinuationIndent(probeLine));
                            contentPos = probeNext;
                        }
                        while (!contentLines.isEmpty() && contentLines.first().trimmed().isEmpty()) {
                            contentLines.removeFirst();
                        }
                        while (!contentLines.isEmpty() && contentLines.last().trimmed().isEmpty()) {
                            contentLines.removeLast();
                        }
                        // 保留续行相对缩进（脚注内容里的缩进代码块），只去除首尾空行
                        const QString content = contentLines.join(QLatin1Char('\n'));
                        appendParagraphSeparator();
                        if (!result.definitions.contains(key)) {
                            result.definitions.insert(key, content);
                        }
                        pos = contentPos;
                        prevLineBlank = true;
                        continue;
                    }
                }
            }
        }

        result.body += src.mid(pos, nextPos - pos);
        prevLineBlank = line.trimmed().isEmpty();
        pos = nextPos;
    }
    return result;
}

int findMathSpanClose(const QString& src, int from, int dollars)
{
    const int n = src.size();
    if (from >= n) {
        return -1;
    }
    if (dollars == 1 && src.at(from).isSpace()) {
        return -1;
    }
    for (int p = from; p < n; ++p) {
        if (src.at(p) == QLatin1Char('\\')) {
            ++p;
            continue;
        }
        if (src.at(p) == QLatin1Char('$')) {
            int run = 0;
            while (p + run < n && src.at(p + run) == QLatin1Char('$')) {
                ++run;
            }
            if (dollars == 1) {
                if (run == 1) {
                    if (p > from && !src.at(p - 1).isSpace()) {
                        return p;
                    }
                } else {
                    p += run - 1;
                }
                continue;
            }
            if (run == 2) {
                if (p > from) {
                    return p;
                }
                p += run - 1;
                continue;
            }
            if (run > 2) {
                p += run - 1;
            }
            continue;
        }
        if (dollars == 1 && src.at(p) == QLatin1Char('\n')
            && blankLineStartsAfter(src, p)) {
            return -1;
        }
    }
    return -1;
}

QString convertFootnoteReferences(const QString& src,
                                  const QHash<QString, QString>& defs,
                                  FootnoteRefState& state)
{
    if (defs.isEmpty()) {
        return src;
    }
    const int n = src.size();
    QString out;
    out.reserve(src.size() + 96);
    int i = 0;
    bool lineStart = true;
    bool prevLineBlank = true;
    bool inIndentedCode = false;

    auto copyWholeLine = [&](int start) {
        const int nl = src.indexOf(QLatin1Char('\n'), start);
        const int end = (nl < 0) ? n : nl + 1;
        out += src.mid(start, end - start);
        i = end;
        lineStart = true;
    };

    while (i < n) {
        if (lineStart) {
            if (!inIndentedCode) {
                const FenceInfo fence = fenceOpeningAt(src, i);
                if (fence.valid) {
                    const int bodyStart = nextLineStart(src, i);
                    const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
                    out += src.mid(i, end - i);
                    i = end;
                    lineStart = true;
                    prevLineBlank = false;
                    continue;
                }
            }
            const int nl = src.indexOf(QLatin1Char('\n'), i);
            const int lineEnd = (nl < 0) ? n : nl;
            bool blank = true;
            bool indented = false;
            int spaces = 0;
            int p = i;
            if (p < lineEnd && src.at(p) == QLatin1Char('\t')) {
                indented = true;
            }
            while (p < lineEnd && src.at(p) == QLatin1Char(' ') && spaces < 4) {
                ++p;
                ++spaces;
            }
            if (spaces >= 4) {
                indented = true;
            }
            for (int q = i; q < lineEnd; ++q) {
                const QChar ch = src.at(q);
                if (ch != QLatin1Char(' ') && ch != QLatin1Char('\t') && ch != QLatin1Char('\r')) {
                    blank = false;
                    break;
                }
            }
            if (inIndentedCode) {
                if (blank || indented) {
                    copyWholeLine(i);
                    prevLineBlank = blank;
                    continue;
                }
                inIndentedCode = false;
            }
            if (blank) {
                copyWholeLine(i);
                prevLineBlank = true;
                continue;
            }
            if (prevLineBlank && indented) {
                inIndentedCode = true;
                copyWholeLine(i);
                prevLineBlank = false;
                continue;
            }
            prevLineBlank = false;
            lineStart = false;
        }

        const QChar c = src.at(i);
        if (c == QLatin1Char('\\') && i + 1 < n) {
            out += src.mid(i, 2);
            i += 2;
            if (src.at(i - 1) == QLatin1Char('\n')) {
                lineStart = true;
            }
            continue;
        }
        if (c == QLatin1Char('\n')) {
            out += c;
            ++i;
            lineStart = true;
            prevLineBlank = false;
            continue;
        }
        if (c == QLatin1Char('`')) {
            int run = 0;
            while (i + run < n && src.at(i + run) == QLatin1Char('`')) {
                ++run;
            }
            const int after = inlineCodeEnd(src, i + run, run);
            if (after > 0) {
                out += src.mid(i, after - i);
                i = after;
            } else {
                out += src.mid(i, run);
                i += run;
            }
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('$')) {
            int run = 0;
            while (i + run < n && src.at(i + run) == QLatin1Char('$')) {
                ++run;
            }
            if (run == 1 || run == 2) {
                const int close = findMathSpanClose(src, i + run, run);
                if (close > 0) {
                    const int after = close + run;
                    out += src.mid(i, after - i);
                    i = after;
                    lineStart = false;
                    continue;
                }
            }
            out += src.mid(i, run);
            i += run;
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('<')) {
            if (src.mid(i, 4) == QLatin1String("<!--")) {
                const int end = src.indexOf(QStringLiteral("-->"), i + 4);
                const int after = end < 0 ? n : end + 3;
                out += src.mid(i, after - i);
                i = after;
                lineStart = false;
                continue;
            }
            const int p = i + 1;
            const bool tagStart = p < n
                && (src.at(p).isLetter() || src.at(p) == QLatin1Char('/')
                    || src.at(p) == QLatin1Char('!'));
            if (tagStart) {
                QChar quote;
                int q = p;
                for (; q < n; ++q) {
                    const QChar ch = src.at(q);
                    if (!quote.isNull()) {
                        if (ch == quote) {
                            quote = QChar();
                        }
                    } else if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                        quote = ch;
                    } else if (ch == QLatin1Char('>')) {
                        break;
                    } else if (ch == QLatin1Char('\n')) {
                        q = n;
                        break;
                    }
                }
                if (q < n && src.at(q) == QLatin1Char('>')) {
                    const int after = q + 1;
                    out += src.mid(i, after - i);
                    i = after;
                    lineStart = false;
                    continue;
                }
            }
            out += c;
            ++i;
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('[')) {
            if (i + 1 < n && src.at(i + 1) == QLatin1Char('[')) {
                const int close = src.indexOf(QStringLiteral("]]"), i + 2);
                if (close > 0) {
                    const int after = close + 2;
                    out += src.mid(i, after - i);
                    i = after;
                    lineStart = false;
                    continue;
                }
            }
            if (i + 2 < n && src.at(i + 1) == QLatin1Char('^')) {
                int close = -1;
                bool valid = true;
                for (int p = i + 2; p < n; ++p) {
                    const QChar ch = src.at(p);
                    if (ch == QLatin1Char(']')) {
                        close = p;
                        break;
                    }
                    if (ch == QLatin1Char('[') || ch == QLatin1Char('\n')
                        || ch == QLatin1Char('\r')) {
                        valid = false;
                        break;
                    }
                }
                if (valid && close > i + 2) {
                    const QString label = src.mid(i + 2, close - (i + 2));
                    const QChar nextChar = (close + 1 < n) ? src.at(close + 1) : QChar();
                    const bool looksLikeLink = nextChar == QLatin1Char('(')
                        || nextChar == QLatin1Char('[');
                    if (!looksLikeLink && isValidFootnoteLabel(label)) {
                        const QString key = normalizeFootnoteLabel(label);
                        const auto it = defs.constFind(key);
                        if (it != defs.constEnd()) {
                            int number = 0;
                            const auto numIt = state.numberByLabel.constFind(key);
                            if (numIt == state.numberByLabel.constEnd()) {
                                number = state.contentByNumber.size() + 1;
                                state.numberByLabel.insert(key, number);
                                state.contentByNumber.append(it.value());
                                state.refCountByNumber.append(0);
                            } else {
                                number = numIt.value();
                            }
                            const int count = ++state.refCountByNumber[number - 1];
                            const QString refId = count == 1
                                ? QStringLiteral("fnref-%1").arg(number)
                                : QStringLiteral("fnref-%1-%2").arg(number).arg(count);
                            out += QStringLiteral(
                                       "<sup class=\"footnote-ref\"><a href=\"#fn-%1\" id=\"%2\" name=\"%2\" class=\"footnote-ref\">%1</a></sup>")
                                       .arg(number)
                                       .arg(refId);
                            i = close + 1;
                            lineStart = false;
                            continue;
                        }
                    }
                    if (!looksLikeLink) {
                        out += src.mid(i, close + 1 - i);
                        i = close + 1;
                        lineStart = false;
                        continue;
                    }
                }
            }
            out += c;
            ++i;
            lineStart = false;
            continue;
        }
        out += c;
        ++i;
        lineStart = false;
    }
    return out;
}

QString buildFootnoteSection(const FootnoteRefState& state, const RenderOptions& options)
{
    RenderOptions noFoot = options;
    noFoot.footnotes = false;
    noFoot.linkTaskCheckboxes = false;
    QStringList items;
    for (int idx = 0; idx < state.contentByNumber.size(); ++idx) {
        const int number = idx + 1;
        const QString body = renderMarkdownInternal(state.contentByNumber.at(idx), noFoot, 1);
        int end = body.size();
        while (end > 0 && body.at(end - 1).isSpace()) {
            --end;
        }
        const QString trimmed = body.left(end);
        const QString backref = QStringLiteral(
            " <a href=\"#fnref-%1\" class=\"footnote-backref\">&#8617;</a>").arg(number);
        QString content;
        if (trimmed.endsWith(QLatin1String("</p>"))) {
            content = trimmed.left(trimmed.size() - 4) + backref + QStringLiteral("</p>");
        } else if (trimmed.isEmpty()) {
            content = QStringLiteral("<p>") + backref.trimmed() + QStringLiteral("</p>");
        } else {
            content = trimmed + QStringLiteral("\n<p>") + backref.trimmed() + QStringLiteral("</p>");
        }
        items.append(QStringLiteral("<li id=\"fn-%1\"><a name=\"fn-%1\"></a>%2</li>")
                         .arg(number)
                         .arg(content));
    }
    QString section;
    section += QStringLiteral("<hr>\n");
    section += QStringLiteral("<div class=\"footnotes\">\n<ol class=\"footnotes-list\">\n");
    section += items.join(QLatin1Char('\n'));
    section += QStringLiteral("\n</ol>\n</div>\n");
    return section;
}

// ---- 内嵌 HTML 样式映射与 Qt 降级 ----

bool isCssHexDigit(QChar c)
{
    const ushort u = c.unicode();
    return (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
}

bool isCssColorValue(const QString& raw)
{
    const QString t = raw.trimmed();
    if (t.isEmpty()) {
        return false;
    }
    const QString lower = t.toLower();
    if (lower == QLatin1String("inherit") || lower == QLatin1String("transparent")
        || lower == QLatin1String("currentcolor")) {
        return true;
    }
    if (t.startsWith(QLatin1Char('#'))) {
        const QString hex = t.mid(1);
        if (hex.size() != 3 && hex.size() != 4 && hex.size() != 6 && hex.size() != 8) {
            return false;
        }
        for (const QChar c : hex) {
            if (!isCssHexDigit(c)) {
                return false;
            }
        }
        return true;
    }
    if (lower.startsWith(QLatin1String("rgb(")) || lower.startsWith(QLatin1String("rgba("))
        || lower.startsWith(QLatin1String("hsl(")) || lower.startsWith(QLatin1String("hsla("))) {
        if (!t.endsWith(QLatin1Char(')'))) {
            return false;
        }
        for (const QChar c : t) {
            if (!(c.isLetterOrNumber() || c == QLatin1Char('(') || c == QLatin1Char(')')
                  || c == QLatin1Char(',') || c == QLatin1Char('.') || c == QLatin1Char('%')
                  || c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('/')
                  || c == QLatin1Char('-') || c == QLatin1Char('+'))) {
                return false;
            }
        }
        return true;
    }
    for (const QChar c : t) {
        if (!c.isLetter()) {
            return false;
        }
    }
    return true;
}

bool isCssLengthToken(const QString& raw, bool allowAuto)
{
    const QString t = raw.trimmed();
    if (t.isEmpty()) {
        return false;
    }
    const QString lower = t.toLower();
    if (allowAuto && lower == QLatin1String("auto")) {
        return true;
    }
    int i = 0;
    if (t.at(i) == QLatin1Char('-') || t.at(i) == QLatin1Char('+')) {
        ++i;
    }
    int digits = 0;
    while (i < t.size() && t.at(i).isDigit()) {
        ++i;
        ++digits;
    }
    if (i < t.size() && t.at(i) == QLatin1Char('.')) {
        ++i;
        while (i < t.size() && t.at(i).isDigit()) {
            ++i;
            ++digits;
        }
    }
    if (digits == 0) {
        return false;
    }
    if (i == t.size()) {
        return true;
    }
    const QString unit = t.mid(i).toLower();
    static const QSet<QString> units = {
        QStringLiteral("px"), QStringLiteral("pt"), QStringLiteral("em"),
        QStringLiteral("rem"), QStringLiteral("%"), QStringLiteral("ex"),
        QStringLiteral("ch"), QStringLiteral("cm"), QStringLiteral("mm"),
        QStringLiteral("in"), QStringLiteral("pc"), QStringLiteral("vw"),
        QStringLiteral("vh"), QStringLiteral("vmin"), QStringLiteral("vmax"),
    };
    return units.contains(unit);
}

bool isCssLengthList(const QString& raw, bool allowAuto, int maxTokens)
{
    const QStringList tokens = raw.split(QRegularExpression(QStringLiteral("\\s+")),
                                         Qt::SkipEmptyParts);
    if (tokens.isEmpty() || tokens.size() > maxTokens) {
        return false;
    }
    for (const QString& token : tokens) {
        if (!isCssLengthToken(token, allowAuto)) {
            return false;
        }
    }
    return true;
}

bool isCssFontFamilyValue(const QString& raw)
{
    const QString val = raw.trimmed();
    if (val.isEmpty()) {
        return false;
    }
    for (const QChar c : val) {
        if (c.isLetterOrNumber() || c.isSpace() || c == QLatin1Char('\'') || c == QLatin1Char('"')
            || c == QLatin1Char(',') || c == QLatin1Char('-') || c == QLatin1Char('_')
            || c == QLatin1Char('.') || c.unicode() >= 0x80) {
            continue;
        }
        return false;
    }
    return true;
}

bool isSupportedCssDeclaration(const QString& prop, const QString& rawValue)
{
    const QString val = rawValue.trimmed();
    if (val.isEmpty()) {
        return false;
    }
    const QString lower = val.toLower();
    if (lower.contains(QLatin1String("url(")) || lower.contains(QLatin1String("expression("))
        || lower.contains(QLatin1String("javascript:")) || lower.contains(QLatin1String("vbscript:"))
        || lower.contains(QLatin1String("@import")) || lower.contains(QLatin1String("var("))
        || lower.contains(QLatin1String("calc(")) || lower.contains(QLatin1String("-moz-"))
        || lower.contains(QLatin1String("-webkit-"))) {
        return false;
    }
    for (const QChar c : val) {
        if (c == QLatin1Char('<') || c == QLatin1Char('>') || c == QLatin1Char('{')
            || c == QLatin1Char('}') || c == QLatin1Char('\\') || (c.unicode() < 0x20 || c.unicode() == 0x7F)) {
            return false;
        }
    }
    if (prop == QLatin1String("color") || prop == QLatin1String("background-color")) {
        return isCssColorValue(val);
    }
    if (prop == QLatin1String("background")) {
        return lower == QLatin1String("none") || isCssColorValue(val);
    }
    if (prop == QLatin1String("font-family")) {
        return isCssFontFamilyValue(val);
    }
    if (prop == QLatin1String("font-size")) {
        static const QSet<QString> keywords = {
            QStringLiteral("xx-small"), QStringLiteral("x-small"), QStringLiteral("small"),
            QStringLiteral("medium"), QStringLiteral("large"), QStringLiteral("x-large"),
            QStringLiteral("xx-large"), QStringLiteral("smaller"), QStringLiteral("larger"),
            QStringLiteral("inherit"),
        };
        return keywords.contains(lower) || isCssLengthToken(val, false);
    }
    if (prop == QLatin1String("font-style")) {
        return lower == QLatin1String("normal") || lower == QLatin1String("italic")
               || lower == QLatin1String("oblique");
    }
    if (prop == QLatin1String("font-weight")) {
        if (lower == QLatin1String("normal") || lower == QLatin1String("bold")
            || lower == QLatin1String("bolder") || lower == QLatin1String("lighter")) {
            return true;
        }
        bool ok = false;
        const int weight = val.toInt(&ok);
        return ok && weight >= 1 && weight <= 1000;
    }
    if (prop == QLatin1String("text-decoration")
        || prop == QLatin1String("text-decoration-line")) {
        const QStringList tokens = lower.split(QRegularExpression(QStringLiteral("\\s+")),
                                               Qt::SkipEmptyParts);
        if (tokens.isEmpty()) {
            return false;
        }
        static const QSet<QString> allowed = {
            QStringLiteral("none"), QStringLiteral("underline"),
            QStringLiteral("overline"), QStringLiteral("line-through"),
        };
        for (const QString& token : tokens) {
            if (!allowed.contains(token)) {
                return false;
            }
        }
        return true;
    }
    if (prop == QLatin1String("text-align")) {
        return lower == QLatin1String("left") || lower == QLatin1String("right")
               || lower == QLatin1String("center") || lower == QLatin1String("justify")
               || lower == QLatin1String("start") || lower == QLatin1String("end")
               || lower == QLatin1String("inherit");
    }
    if (prop == QLatin1String("vertical-align")) {
        static const QSet<QString> keywords = {
            QStringLiteral("baseline"), QStringLiteral("sub"), QStringLiteral("super"),
            QStringLiteral("top"), QStringLiteral("middle"), QStringLiteral("bottom"),
            QStringLiteral("text-top"), QStringLiteral("text-bottom"), QStringLiteral("inherit"),
        };
        return keywords.contains(lower) || isCssLengthToken(val, false);
    }
    if (prop == QLatin1String("white-space")) {
        return lower == QLatin1String("normal") || lower == QLatin1String("pre")
               || lower == QLatin1String("pre-wrap") || lower == QLatin1String("pre-line")
               || lower == QLatin1String("nowrap");
    }
    if (prop == QLatin1String("line-height")) {
        return lower == QLatin1String("normal") || lower == QLatin1String("inherit")
               || isCssLengthToken(val, false);
    }
    if (prop == QLatin1String("margin") || prop == QLatin1String("margin-top")
        || prop == QLatin1String("margin-right") || prop == QLatin1String("margin-bottom")
        || prop == QLatin1String("margin-left")) {
        return isCssLengthList(val, true, 4);
    }
    if (prop == QLatin1String("padding") || prop == QLatin1String("padding-top")
        || prop == QLatin1String("padding-right") || prop == QLatin1String("padding-bottom")
        || prop == QLatin1String("padding-left")) {
        return isCssLengthList(val, false, 4);
    }
    if (prop == QLatin1String("border-collapse")) {
        return lower == QLatin1String("collapse") || lower == QLatin1String("separate");
    }
    if (prop == QLatin1String("list-style-type")) {
        static const QSet<QString> values = {
            QStringLiteral("none"), QStringLiteral("disc"), QStringLiteral("circle"),
            QStringLiteral("square"), QStringLiteral("decimal"), QStringLiteral("decimal-leading-zero"),
            QStringLiteral("lower-alpha"), QStringLiteral("upper-alpha"),
            QStringLiteral("lower-roman"), QStringLiteral("upper-roman"),
            QStringLiteral("lower-greek"), QStringLiteral("lower-latin"),
            QStringLiteral("upper-latin"),
        };
        return values.contains(lower);
    }
    if (prop == QLatin1String("border") || prop.startsWith(QLatin1String("border-"))) {
        if (val.size() > 160) {
            return false;
        }
        for (const QChar c : val) {
            if (c.isLetterOrNumber() || c.isSpace() || c == QLatin1Char('#')
                || c == QLatin1Char('.') || c == QLatin1Char(',') || c == QLatin1Char('%')
                || c == QLatin1Char('(') || c == QLatin1Char(')') || c == QLatin1Char('-')) {
                continue;
            }
            return false;
        }
        return true;
    }
    return false;
}

QString sanitizeStyleAttribute(const QString& rawStyle, bool* changed)
{
    QStringList kept;
    const QStringList parts = rawStyle.split(QLatin1Char(';'));
    for (const QString& part : parts) {
        const QString decl = part.trimmed();
        if (decl.isEmpty()) {
            continue;
        }
        const int colon = decl.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString prop = decl.left(colon).trimmed().toLower();
        const QString val = decl.mid(colon + 1).trimmed();
        if (isSupportedCssDeclaration(prop, val)) {
            kept.append(decl);
        }
    }
    QString out = kept.join(QStringLiteral("; "));
    if (!out.isEmpty() && rawStyle.trimmed().endsWith(QLatin1Char(';'))) {
        out += QLatin1Char(';');
    }
    if (changed) {
        *changed = (out != rawStyle);
    }
    return out;
}

struct HtmlRewriteAttr {
    QString name;
    QString nameLower;
    QString rawValue;
    bool hasValue = false;
};

struct HtmlRewriteTag {
    bool closing = false;
    bool selfClosing = false;
    QString rawName;
    QString nameLower;
    QVector<HtmlRewriteAttr> attrs;
    int start = 0;
    int end = 0;
};

bool parseHtmlRewriteTag(const QString& html, int pos, HtmlRewriteTag* out)
{
    const int n = html.size();
    if (pos >= n || html.at(pos) != QLatin1Char('<')) {
        return false;
    }
    int p = pos + 1;
    out->closing = false;
    out->selfClosing = false;
    out->attrs.clear();
    out->start = pos;
    if (p < n && html.at(p) == QLatin1Char('/')) {
        out->closing = true;
        ++p;
    }
    if (p >= n || !html.at(p).isLetter()) {
        return false;
    }
    const int nameStart = p;
    while (p < n) {
        const QChar c = html.at(p);
        if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')
            || c == QLatin1Char(':') || c == QLatin1Char('.')) {
            ++p;
        } else {
            break;
        }
    }
    out->rawName = html.mid(nameStart, p - nameStart);
    out->nameLower = out->rawName.toLower();
    if (out->closing) {
        const int gt = html.indexOf(QLatin1Char('>'), p);
        if (gt < 0) {
            return false;
        }
        out->end = gt + 1;
        return true;
    }
    while (p < n) {
        while (p < n && html.at(p).isSpace()) {
            ++p;
        }
        if (p >= n) {
            return false;
        }
        if (html.at(p) == QLatin1Char('>')) {
            out->end = p + 1;
            return true;
        }
        if (html.at(p) == QLatin1Char('/') && p + 1 < n
            && html.at(p + 1) == QLatin1Char('>')) {
            out->selfClosing = true;
            out->end = p + 2;
            return true;
        }
        if (html.at(p) == QLatin1Char('/')) {
            ++p;
            continue;
        }
        const int attrStart = p;
        while (p < n) {
            const QChar c = html.at(p);
            if (c.isSpace() || c == QLatin1Char('=') || c == QLatin1Char('>')
                || c == QLatin1Char('/')) {
                break;
            }
            ++p;
        }
        if (attrStart == p) {
            ++p;
            continue;
        }
        HtmlRewriteAttr attr;
        attr.name = html.mid(attrStart, p - attrStart);
        attr.nameLower = attr.name.toLower();
        while (p < n && html.at(p).isSpace()) {
            ++p;
        }
        if (p < n && html.at(p) == QLatin1Char('=')) {
            ++p;
            while (p < n && html.at(p).isSpace()) {
                ++p;
            }
            attr.hasValue = true;
            if (p < n && (html.at(p) == QLatin1Char('"') || html.at(p) == QLatin1Char('\''))) {
                const QChar quote = html.at(p);
                ++p;
                const int valueStart = p;
                while (p < n && html.at(p) != quote) {
                    ++p;
                }
                if (p >= n) {
                    return false;
                }
                attr.rawValue = html.mid(valueStart, p - valueStart);
                ++p;
            } else {
                const int valueStart = p;
                while (p < n && !html.at(p).isSpace() && html.at(p) != QLatin1Char('>')) {
                    if (html.at(p) == QLatin1Char('/') && p + 1 < n
                        && html.at(p + 1) == QLatin1Char('>')) {
                        break;
                    }
                    ++p;
                }
                attr.rawValue = html.mid(valueStart, p - valueStart);
            }
        }
        out->attrs.append(attr);
    }
    return false;
}

QString escapeHtmlAttrForOutput(const QString& value)
{
    QString out;
    out.reserve(value.size() + 8);
    for (const QChar c : value) {
        if (c == QLatin1Char('"')) {
            out += QStringLiteral("&quot;");
        } else if (c == QLatin1Char('<')) {
            out += QStringLiteral("&lt;");
        } else if (c == QLatin1Char('>')) {
            out += QStringLiteral("&gt;");
        } else {
            out += c;
        }
    }
    return out;
}

bool isDangerousHtmlUrl(const QString& url)
{
    QString compact;
    compact.reserve(url.size());
    for (const QChar c : url) {
        if (c.isSpace() || (c.unicode() < 0x20 || c.unicode() == 0x7F)) {
            continue;
        }
        compact += c.toLower();
    }
    return compact.startsWith(QLatin1String("javascript:"))
           || compact.startsWith(QLatin1String("vbscript:"))
           || compact.startsWith(QLatin1String("data:text/html"));
}

bool isHtmlPassThroughTag(const QString& t)
{
    static const QSet<QString> tags = {
        QStringLiteral("a"), QStringLiteral("abbr"), QStringLiteral("b"),
        QStringLiteral("big"), QStringLiteral("blockquote"), QStringLiteral("br"),
        QStringLiteral("center"), QStringLiteral("cite"), QStringLiteral("code"),
        QStringLiteral("dfn"), QStringLiteral("div"), QStringLiteral("em"),
        QStringLiteral("font"), QStringLiteral("h1"), QStringLiteral("h2"),
        QStringLiteral("h3"), QStringLiteral("h4"), QStringLiteral("h5"),
        QStringLiteral("h6"), QStringLiteral("hr"), QStringLiteral("i"),
        QStringLiteral("img"), QStringLiteral("li"), QStringLiteral("ol"),
        QStringLiteral("p"), QStringLiteral("pre"), QStringLiteral("q"),
        QStringLiteral("rp"), QStringLiteral("rt"), QStringLiteral("ruby"),
        QStringLiteral("s"), QStringLiteral("samp"), QStringLiteral("small"),
        QStringLiteral("span"), QStringLiteral("strong"), QStringLiteral("sub"),
        QStringLiteral("sup"), QStringLiteral("table"), QStringLiteral("tbody"),
        QStringLiteral("td"), QStringLiteral("tfoot"), QStringLiteral("th"),
        QStringLiteral("thead"), QStringLiteral("tr"), QStringLiteral("u"),
        QStringLiteral("ul"), QStringLiteral("var"),
    };
    return tags.contains(t);
}

bool isHtmlBlockMappedTag(const QString& t)
{
    static const QSet<QString> tags = {
        QStringLiteral("section"), QStringLiteral("article"), QStringLiteral("header"),
        QStringLiteral("footer"), QStringLiteral("main"), QStringLiteral("aside"),
        QStringLiteral("nav"), QStringLiteral("figure"), QStringLiteral("figcaption"),
        QStringLiteral("dl"), QStringLiteral("dt"), QStringLiteral("dd"),
        QStringLiteral("address"), QStringLiteral("fieldset"), QStringLiteral("legend"),
        QStringLiteral("form"), QStringLiteral("hgroup"), QStringLiteral("dialog"),
        QStringLiteral("menu"),
    };
    return tags.contains(t);
}

bool isHtmlRawSkipTag(const QString& t)
{
    static const QSet<QString> tags = {
        QStringLiteral("script"), QStringLiteral("style"), QStringLiteral("xml"),
        QStringLiteral("title"), QStringLiteral("noscript"), QStringLiteral("template"),
        QStringLiteral("head"),
    };
    return tags.contains(t);
}

bool isHtmlDropVoidTag(const QString& t)
{
    static const QSet<QString> tags = {
        QStringLiteral("meta"), QStringLiteral("link"), QStringLiteral("base"),
        QStringLiteral("col"), QStringLiteral("colgroup"), QStringLiteral("source"),
        QStringLiteral("track"), QStringLiteral("param"), QStringLiteral("embed"),
        QStringLiteral("area"), QStringLiteral("wbr"), QStringLiteral("command"),
        QStringLiteral("keygen"),
    };
    return tags.contains(t);
}

bool isHtmlRewriteVoidTag(const QString& t)
{
    static const QSet<QString> tags = {
        QStringLiteral("area"), QStringLiteral("base"), QStringLiteral("br"),
        QStringLiteral("col"), QStringLiteral("command"), QStringLiteral("embed"),
        QStringLiteral("hr"), QStringLiteral("img"), QStringLiteral("input"),
        QStringLiteral("keygen"), QStringLiteral("link"), QStringLiteral("meta"),
        QStringLiteral("param"), QStringLiteral("source"), QStringLiteral("track"),
        QStringLiteral("wbr"),
    };
    return tags.contains(t);
}

bool prepareHtmlRewriteAttrs(const QVector<HtmlRewriteAttr>& attrs,
                             QVector<HtmlRewriteAttr>& kept)
{
    kept.clear();
    bool changed = false;
    for (const HtmlRewriteAttr& attr : attrs) {
        if (attr.nameLower.startsWith(QLatin1String("on"))) {
            changed = true;
            continue;
        }
        if (attr.nameLower == QLatin1String("style")) {
            bool styleChanged = false;
            const QString sanitized = sanitizeStyleAttribute(attr.rawValue, &styleChanged);
            if (sanitized != attr.rawValue) {
                changed = true;
                if (!sanitized.isEmpty()) {
                    HtmlRewriteAttr copy = attr;
                    copy.rawValue = sanitized;
                    kept.append(copy);
                }
            } else {
                kept.append(attr);
            }
            continue;
        }
        if (attr.nameLower == QLatin1String("href") || attr.nameLower == QLatin1String("src")
            || attr.nameLower == QLatin1String("xlink:href")
            || attr.nameLower == QLatin1String("action")
            || attr.nameLower == QLatin1String("formaction")) {
            if (isDangerousHtmlUrl(unescapeHtmlAttribute(attr.rawValue))) {
                changed = true;
                continue;
            }
        }
        kept.append(attr);
    }
    return changed;
}

QString buildHtmlRewriteTagString(const QString& rawName,
                                  const QVector<HtmlRewriteAttr>& attrs,
                                  bool selfClosing)
{
    QString out = QStringLiteral("<") + rawName;
    for (const HtmlRewriteAttr& attr : attrs) {
        out += QLatin1Char(' ');
        out += attr.name;
        if (attr.hasValue) {
            out += QStringLiteral("=\"");
            out += escapeHtmlAttrForOutput(attr.rawValue);
            out += QLatin1Char('"');
        }
    }
    out += selfClosing ? QStringLiteral(" />") : QStringLiteral(">");
    return out;
}

struct HtmlRewriteFrame {
    QString sourceTag;
    QString closeHtml;
};

QString rewriteHtmlForQt(const QString& html)
{
    QString out;
    out.reserve(html.size() + 128);
    QVector<HtmlRewriteFrame> frames;
    const int n = html.size();
    int i = 0;

    auto closeFramesFor = [&](const QString& sourceTag) -> bool {
        for (int k = frames.size() - 1; k >= 0; --k) {
            if (frames.at(k).sourceTag == sourceTag) {
                while (frames.size() > k) {
                    out += frames.last().closeHtml;
                    frames.removeLast();
                }
                return true;
            }
        }
        return false;
    };

    while (i < n) {
        const QChar c = html.at(i);
        if (c != QLatin1Char('<')) {
            const int next = html.indexOf(QLatin1Char('<'), i);
            const int end = next < 0 ? n : next;
            out += html.mid(i, end - i);
            i = end;
            continue;
        }
        if (html.mid(i, 4) == QLatin1String("<!--")) {
            const int end = html.indexOf(QStringLiteral("-->"), i + 4);
            if (end < 0) {
                out += QStringLiteral("&lt;!--");
                i += 4;
            } else {
                i = end + 3;
            }
            continue;
        }
        if (i + 1 < n && (html.at(i + 1) == QLatin1Char('!') || html.at(i + 1) == QLatin1Char('?'))) {
            if (html.at(i + 1) == QLatin1Char('?')) {
                const int piEnd = html.indexOf(QStringLiteral("?>"), i + 2);
                if (piEnd >= 0) {
                    i = piEnd + 2;
                    continue;
                }
            }
            const int end = html.indexOf(QLatin1Char('>'), i + 2);
            i = end < 0 ? n : end + 1;
            continue;
        }
        HtmlRewriteTag tag;
        if (!parseHtmlRewriteTag(html, i, &tag)) {
            out += QStringLiteral("&lt;");
            ++i;
            continue;
        }
        i = tag.end;
        const QString& t = tag.nameLower;

        if (isHtmlRawSkipTag(t)) {
            if (!tag.closing && !tag.selfClosing) {
                const QString closeSeq = QStringLiteral("</") + t;
                const int closePos = html.indexOf(closeSeq, i, Qt::CaseInsensitive);
                if (closePos < 0) {
                    i = n;
                } else {
                    const int gt = html.indexOf(QLatin1Char('>'), closePos + closeSeq.size());
                    i = gt < 0 ? n : gt + 1;
                }
            }
            continue;
        }

        if (tag.closing) {
            if (isHtmlRewriteVoidTag(t)) {
                continue;
            }
            if (closeFramesFor(t)) {
                continue;
            }
            if (isHtmlPassThroughTag(t)) {
                out += html.mid(tag.start, tag.end - tag.start);
            }
            continue;
        }

        if (t == QLatin1String("html") || t == QLatin1String("body")) {
            if (!tag.selfClosing) {
                frames.append({t, QString()});
            }
            continue;
        }
        if (t == QLatin1String("details")) {
            out += QStringLiteral("<div class=\"details\">");
            if (tag.selfClosing) {
                out += QStringLiteral("</div>");
            } else {
                frames.append({QStringLiteral("details"), QStringLiteral("</div>")});
            }
            continue;
        }
        if (t == QLatin1String("summary")) {
            out += QStringLiteral("<div class=\"details-summary\"><strong>▾ ");
            if (tag.selfClosing) {
                out += QStringLiteral("</strong></div>");
            } else {
                frames.append({QStringLiteral("summary"), QStringLiteral("</strong></div>")});
            }
            continue;
        }
        if (t == QLatin1String("kbd")) {
            if (tag.selfClosing) {
                out += QStringLiteral(
                    "<span class=\"kbd\" style=\"font-family: monospace; background-color: #eef1f5; color: #1f2937;\">"
                    "<kbd></kbd></span>");
            } else {
                out += QStringLiteral(
                    "<span class=\"kbd\" style=\"font-family: monospace; background-color: #eef1f5; color: #1f2937;\">"
                    "<kbd>");
                frames.append({QStringLiteral("kbd"), QStringLiteral("</kbd></span>")});
            }
            continue;
        }
        if (t == QLatin1String("mark")) {
            const bool alreadyWrapped = out.endsWith(
                QStringLiteral("<span style=\"background-color: #fff3a3; color: inherit;\">"));
            if (alreadyWrapped) {
                out += QStringLiteral("<mark>");
                if (tag.selfClosing) {
                    out += QStringLiteral("</mark>");
                } else {
                    frames.append({QStringLiteral("mark"), QStringLiteral("</mark>")});
                }
            } else {
                out += QStringLiteral(
                    "<span class=\"mark\" style=\"background-color: #fff3a3; color: inherit;\"><mark>");
                if (tag.selfClosing) {
                    out += QStringLiteral("</mark></span>");
                } else {
                    frames.append({QStringLiteral("mark"), QStringLiteral("</mark></span>")});
                }
            }
            continue;
        }
        if (t == QLatin1String("del") || t == QLatin1String("strike")) {
            QVector<HtmlRewriteAttr> kept;
            prepareHtmlRewriteAttrs(tag.attrs, kept);
            out += buildHtmlRewriteTagString(QStringLiteral("s"), kept, false);
            if (tag.selfClosing) {
                out += QStringLiteral("</s>");
            } else {
                frames.append({t, QStringLiteral("</s>")});
            }
            continue;
        }
        if (t == QLatin1String("ins")) {
            QVector<HtmlRewriteAttr> kept;
            prepareHtmlRewriteAttrs(tag.attrs, kept);
            out += buildHtmlRewriteTagString(QStringLiteral("u"), kept, false);
            if (tag.selfClosing) {
                out += QStringLiteral("</u>");
            } else {
                frames.append({t, QStringLiteral("</u>")});
            }
            continue;
        }
        if (t == QLatin1String("tt")) {
            QVector<HtmlRewriteAttr> kept;
            prepareHtmlRewriteAttrs(tag.attrs, kept);
            out += buildHtmlRewriteTagString(QStringLiteral("code"), kept, false);
            if (tag.selfClosing) {
                out += QStringLiteral("</code>");
            } else {
                frames.append({t, QStringLiteral("</code>")});
            }
            continue;
        }
        if (t == QLatin1String("input")) {
            QString type;
            bool checked = false;
            for (const HtmlRewriteAttr& attr : tag.attrs) {
                if (attr.nameLower == QLatin1String("type")) {
                    type = unescapeHtmlAttribute(attr.rawValue).trimmed().toLower();
                } else if (attr.nameLower == QLatin1String("checked")) {
                    checked = true;
                }
            }
            if (type == QLatin1String("checkbox")) {
                out += checked ? QStringLiteral("&#9745;") : QStringLiteral("&#9744;");
            }
            continue;
        }
        if (t == QLatin1String("img")) {
            QString src;
            QString alt;
            bool hasAlt = false;
            const QString rawTag = html.mid(tag.start, tag.end - tag.start);
            for (const HtmlRewriteAttr& attr : tag.attrs) {
                if (attr.nameLower == QLatin1String("src")) {
                    src = unescapeHtmlAttribute(attr.rawValue).trimmed();
                } else if (attr.nameLower == QLatin1String("alt")) {
                    alt = unescapeHtmlAttribute(attr.rawValue);
                    hasAlt = true;
                }
            }
            if (src.isEmpty() || isDangerousHtmlUrl(src)) {
                if (hasAlt && !alt.trimmed().isEmpty()) {
                    out += alt.toHtmlEscaped();
                }
                continue;
            }
            QVector<HtmlRewriteAttr> kept;
            const bool changed = prepareHtmlRewriteAttrs(tag.attrs, kept);
            if (!changed) {
                out += rawTag;
            } else {
                out += buildHtmlRewriteTagString(QStringLiteral("img"), kept, tag.selfClosing);
            }
            continue;
        }
        if (t == QLatin1String("br") || t == QLatin1String("hr")) {
            out += html.mid(tag.start, tag.end - tag.start);
            continue;
        }
        if (isHtmlDropVoidTag(t)) {
            continue;
        }
        if (isHtmlPassThroughTag(t)) {
            const QString rawTag = html.mid(tag.start, tag.end - tag.start);
            QVector<HtmlRewriteAttr> kept;
            const bool changed = prepareHtmlRewriteAttrs(tag.attrs, kept);
            if (!changed) {
                out += rawTag;
            } else {
                out += buildHtmlRewriteTagString(tag.rawName, kept, tag.selfClosing);
            }
            continue;
        }
        if (isHtmlBlockMappedTag(t)) {
            QVector<HtmlRewriteAttr> kept;
            prepareHtmlRewriteAttrs(tag.attrs, kept);
            if (tag.selfClosing) {
                out += buildHtmlRewriteTagString(QStringLiteral("div"), kept, false)
                       + QStringLiteral("</div>");
            } else {
                out += buildHtmlRewriteTagString(QStringLiteral("div"), kept, false);
                frames.append({t, QStringLiteral("</div>")});
            }
            continue;
        }
        // 未知标签降级：自闭合丢弃；其余映射为 <span> 并保留内容与安全属性
        if (tag.selfClosing) {
            continue;
        }
        QVector<HtmlRewriteAttr> kept;
        prepareHtmlRewriteAttrs(tag.attrs, kept);
        out += buildHtmlRewriteTagString(QStringLiteral("span"), kept, false);
        frames.append({t, QStringLiteral("</span>")});
    }

    while (!frames.isEmpty()) {
        out += frames.last().closeHtml;
        frames.removeLast();
    }
    return out;
}

// ---- 数学公式转换 ----

QString convertMathEquations(const QString& html)
{
    static const QString inlineOpen = QStringLiteral(
        "<span class=\"math-inline\" style=\"font-family: 'Noto Serif CJK SC','Times New Roman',serif; "
        "font-style: italic; color: #7c3aed;\">");
    static const QString displayOpen = QStringLiteral(
        "<p class=\"math-display\" align=\"center\" style=\"font-family: 'Noto Serif CJK SC','Times New Roman',serif; "
        "font-style: italic; font-size: 1.15em; margin-top: 8px; margin-bottom: 12px;\">");
    static const QString inlineTag = QStringLiteral("<x-equation>");
    static const QString displayTag = QStringLiteral("<x-equation type=\"display\">");
    static const QString closeTag = QStringLiteral("</x-equation>");
    static const QString paragraphOpen = QStringLiteral("<p>");
    static const QString paragraphClose = QStringLiteral("</p>");

    QString out;
    out.reserve(html.size() + 128);
    int pos = 0;
    while (true) {
        const int openPos = html.indexOf(QStringLiteral("<x-equation"), pos);
        if (openPos < 0) {
            out += html.mid(pos);
            break;
        }
        out += html.mid(pos, openPos - pos);

        const bool display = html.mid(openPos, displayTag.size()) == displayTag;
        const int contentStart = openPos + (display ? displayTag.size() : inlineTag.size());
        const int closePos = html.indexOf(closeTag, contentStart);
        if (closePos < 0) {
            out += html.mid(openPos);
            break;
        }
        const QString content = html.mid(contentStart, closePos - contentStart);
        if (display) {
            const int afterClose = closePos + closeTag.size();
            const bool standaloneParagraph =
                openPos >= paragraphOpen.size()
                && html.mid(openPos - paragraphOpen.size(), paragraphOpen.size()) == paragraphOpen
                && html.mid(afterClose, paragraphClose.size()) == paragraphClose
                && out.endsWith(paragraphOpen);
            if (standaloneParagraph) {
                out.chop(paragraphOpen.size());
                out += displayOpen;
                out += content;
                out += paragraphClose;
                pos = afterClose + paragraphClose.size();
            } else {
                out += displayOpen;
                out += content;
                out += paragraphClose;
                pos = afterClose;
            }
        } else {
            out += inlineOpen;
            out += content;
            out += QStringLiteral("</span>");
            pos = closePos + closeTag.size();
        }
    }
    return out;
}

// ---- 任务列表 ----

struct TaskLineCollector {
    const QByteArray* input = nullptr;
    QVector<int> lines;
};

int collectEnterBlock(MD_BLOCKTYPE type, void* detail, void* userdata)
{
    if (type == MD_BLOCK_LI && detail != nullptr) {
        const MD_BLOCK_LI_DETAIL* li = static_cast<const MD_BLOCK_LI_DETAIL*>(detail);
        if (li->is_task) {
            TaskLineCollector* collector = static_cast<TaskLineCollector*>(userdata);
            const int limit = qMin(static_cast<int>(li->task_mark_offset), collector->input->size());
            const char* data = collector->input->constData();
            int line = 0;
            for (int i = 0; i < limit; ++i) {
                if (data[i] == '\n') {
                    ++line;
                }
            }
            collector->lines.append(line);
        }
    }
    return 0;
}

int noopBlock(MD_BLOCKTYPE, void*, void*)
{
    return 0;
}

int noopSpan(MD_SPANTYPE, void*, void*)
{
    return 0;
}

int noopText(MD_TEXTTYPE, const MD_CHAR*, MD_SIZE, void*)
{
    return 0;
}

/**
 * 关闭脚注解析时，转义正文中的 [^id] 与 [^id]: 定义，避免 md4c 把它们
 * 当成链接引用定义吞掉；代码块/行内代码/公式/wikilink/HTML 标签内不处理。
 */
QString escapeFootnoteMarkup(const QString& src)
{
    if (!src.contains(QLatin1String("[^"))) {
        return src;
    }
    const int n = src.size();
    QString out;
    out.reserve(src.size() + 32);
    int i = 0;
    bool lineStart = true;
    bool prevLineBlank = true;
    bool inIndentedCode = false;

    auto copyWholeLine = [&](int start) {
        const int nl = src.indexOf(QLatin1Char('\n'), start);
        const int end = (nl < 0) ? n : nl + 1;
        out += src.mid(start, end - start);
        i = end;
        lineStart = true;
    };

    while (i < n) {
        if (lineStart) {
            if (!inIndentedCode) {
                const FenceInfo fence = fenceOpeningAt(src, i);
                if (fence.valid) {
                    const int bodyStart = nextLineStart(src, i);
                    const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
                    out += src.mid(i, end - i);
                    i = end;
                    lineStart = true;
                    prevLineBlank = false;
                    continue;
                }
            }
            const int nl = src.indexOf(QLatin1Char('\n'), i);
            const int lineEnd = (nl < 0) ? n : nl;
            bool blank = true;
            bool indented = false;
            int spaces = 0;
            int p = i;
            if (p < lineEnd && src.at(p) == QLatin1Char('\t')) {
                indented = true;
            }
            while (p < lineEnd && src.at(p) == QLatin1Char(' ') && spaces < 4) {
                ++p;
                ++spaces;
            }
            if (spaces >= 4) {
                indented = true;
            }
            for (int q = i; q < lineEnd; ++q) {
                const QChar ch = src.at(q);
                if (ch != QLatin1Char(' ') && ch != QLatin1Char('\t') && ch != QLatin1Char('\r')) {
                    blank = false;
                    break;
                }
            }
            if (inIndentedCode) {
                if (blank || indented) {
                    copyWholeLine(i);
                    prevLineBlank = blank;
                    continue;
                }
                inIndentedCode = false;
            }
            if (blank) {
                copyWholeLine(i);
                prevLineBlank = true;
                continue;
            }
            if (prevLineBlank && indented) {
                inIndentedCode = true;
                copyWholeLine(i);
                prevLineBlank = false;
                continue;
            }
            prevLineBlank = false;
            lineStart = false;
        }

        const QChar c = src.at(i);
        if (c == QLatin1Char('\\') && i + 1 < n) {
            out += src.mid(i, 2);
            i += 2;
            if (src.at(i - 1) == QLatin1Char('\n')) {
                lineStart = true;
            }
            continue;
        }
        if (c == QLatin1Char('\n')) {
            out += c;
            ++i;
            lineStart = true;
            prevLineBlank = false;
            continue;
        }
        if (c == QLatin1Char('`')) {
            int run = 0;
            while (i + run < n && src.at(i + run) == QLatin1Char('`')) {
                ++run;
            }
            const int after = inlineCodeEnd(src, i + run, run);
            if (after > 0) {
                out += src.mid(i, after - i);
                i = after;
            } else {
                out += src.mid(i, run);
                i += run;
            }
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('$')) {
            int run = 0;
            while (i + run < n && src.at(i + run) == QLatin1Char('$')) {
                ++run;
            }
            if (run == 1 || run == 2) {
                const int close = findMathSpanClose(src, i + run, run);
                if (close > 0) {
                    const int after = close + run;
                    out += src.mid(i, after - i);
                    i = after;
                    lineStart = false;
                    continue;
                }
            }
            out += src.mid(i, run);
            i += run;
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('<')) {
            if (src.mid(i, 4) == QLatin1String("<!--")) {
                const int end = src.indexOf(QStringLiteral("-->"), i + 4);
                const int after = end < 0 ? n : end + 3;
                out += src.mid(i, after - i);
                i = after;
                lineStart = false;
                continue;
            }
            const int p = i + 1;
            if (p < n && (src.at(p).isLetter() || src.at(p) == QLatin1Char('/')
                          || src.at(p) == QLatin1Char('!'))) {
                QChar quote;
                int q = p;
                for (; q < n; ++q) {
                    const QChar ch = src.at(q);
                    if (!quote.isNull()) {
                        if (ch == quote) {
                            quote = QChar();
                        }
                    } else if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                        quote = ch;
                    } else if (ch == QLatin1Char('>')) {
                        break;
                    } else if (ch == QLatin1Char('\n')) {
                        q = n;
                        break;
                    }
                }
                if (q < n && src.at(q) == QLatin1Char('>')) {
                    const int after = q + 1;
                    out += src.mid(i, after - i);
                    i = after;
                    lineStart = false;
                    continue;
                }
            }
            out += c;
            ++i;
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('[')) {
            if (i + 1 < n && src.at(i + 1) == QLatin1Char('[')) {
                const int close = src.indexOf(QStringLiteral("]]"), i + 2);
                if (close > 0) {
                    const int after = close + 2;
                    out += src.mid(i, after - i);
                    i = after;
                    lineStart = false;
                    continue;
                }
            }
            if (i + 2 < n && src.at(i + 1) == QLatin1Char('^')) {
                int close = -1;
                for (int p = i + 2; p < n; ++p) {
                    const QChar ch = src.at(p);
                    if (ch == QLatin1Char(']')) {
                        close = p;
                        break;
                    }
                    if (ch == QLatin1Char('[') || ch == QLatin1Char('\n')
                        || ch == QLatin1Char('\r')) {
                        break;
                    }
                }
                if (close > i + 2) {
                    const QString label = src.mid(i + 2, close - (i + 2));
                    const QChar nextChar = (close + 1 < n) ? src.at(close + 1) : QChar();
                    // 关闭脚注时连 [^id]: 定义也按字面量转义，避免被 md4c 当成链接引用定义吞掉
                    const bool looksLikeLink = nextChar == QLatin1Char('(')
                        || nextChar == QLatin1Char('[');
                    if (!looksLikeLink && isValidFootnoteLabel(label)) {
                        out += QStringLiteral("\\[");
                        ++i;
                        lineStart = false;
                        continue;
                    }
                }
            }
            out += c;
            ++i;
            lineStart = false;
            continue;
        }
        out += c;
        ++i;
        lineStart = false;
    }
    return out;
}

/**
 * 移除文档开头的 YAML front matter（首行列 0 的 "---"，闭合行为列 0 的 "---" 或 "..."，
 * 允许行尾空白与 CRLF）；缺少闭合行时保持原文不变。判据与 SourceBlockModel 一致。
 */
QString stripLeadingFrontMatter(const QString& markdown)
{
    if (markdown.isEmpty()) {
        return markdown;
    }
    int start = 0;
    if (markdown.at(0) == QChar(0xFEFF)) {
        start = 1;
    }
    auto lineEndAt = [&markdown](int from) {
        const int nl = markdown.indexOf(QLatin1Char('\n'), from);
        return nl < 0 ? markdown.size() : nl;
    };
    auto trimmedLine = [&markdown](int from, int end) {
        QString line = markdown.mid(from, end - from);
        int len = line.size();
        while (len > 0) {
            const QChar ch = line.at(len - 1);
            if (ch == QLatin1Char('\r') || ch == QLatin1Char(' ') || ch == QLatin1Char('\t')) {
                --len;
            } else {
                break;
            }
        }
        line.truncate(len);
        return line;
    };
    const int firstEnd = lineEndAt(start);
    if (trimmedLine(start, firstEnd) != QStringLiteral("---")) {
        return markdown;
    }
    int pos = firstEnd < markdown.size() ? firstEnd + 1 : markdown.size();
    while (pos <= markdown.size()) {
        const int end = lineEndAt(pos);
        const QString line = trimmedLine(pos, end);
        if (line == QStringLiteral("---") || line == QStringLiteral("...")) {
            if (end >= markdown.size()) {
                return QString();
            }
            return markdown.mid(end + 1);
        }
        if (end >= markdown.size()) {
            break;
        }
        pos = end + 1;
    }
    return markdown;
}


// ---- [TOC] 自动目录 / 标题锚点 ----

/** 解码标题/边界文本中的常见 HTML 实体（含十进制/十六进制数字实体）。 */
QString decodeBasicHtmlEntities(const QString& s)
{
    if (!s.contains(QLatin1Char('&'))) {
        return s;
    }
    QString out;
    out.reserve(s.size());
    const int n = s.size();
    int i = 0;
    while (i < n) {
        const QChar c = s.at(i);
        if (c != QLatin1Char('&')) {
            out += c;
            ++i;
            continue;
        }
        const int semi = s.indexOf(QLatin1Char(';'), i + 1);
        if (semi < 0 || semi - i > 12) {
            out += c;
            ++i;
            continue;
        }
        const QString ent = s.mid(i + 1, semi - i - 1);
        bool handled = true;
        if (ent == QLatin1String("amp")) {
            out += QLatin1Char('&');
        } else if (ent == QLatin1String("lt")) {
            out += QLatin1Char('<');
        } else if (ent == QLatin1String("gt")) {
            out += QLatin1Char('>');
        } else if (ent == QLatin1String("quot")) {
            out += QLatin1Char('"');
        } else if (ent == QLatin1String("apos") || ent == QLatin1String("#39") || ent == QLatin1String("#x27")) {
            out += QLatin1Char('\'');
        } else if (ent == QLatin1String("nbsp")) {
            out += QLatin1Char(' ');
        } else if (ent.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            uint code = 0;
            if (ent.size() > 1 && (ent.at(1) == QLatin1Char('x') || ent.at(1) == QLatin1Char('X'))) {
                code = ent.mid(2).toUInt(&ok, 16);
            } else {
                code = ent.mid(1).toUInt(&ok, 10);
            }
            if (ok && code > 0 && code <= 0x10FFFF) {
                out += QString::fromUcs4(reinterpret_cast<const uint*>(&code), 1);
            } else {
                handled = false;
            }
        } else {
            handled = false;
        }
        if (handled) {
            i = semi + 1;
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

/** 提取标题内联 HTML 的纯文本（剥离标签并解码实体）。 */
QString headingPlainText(const QString& innerHtml)
{
    QString text;
    text.reserve(innerHtml.size());
    const int n = innerHtml.size();
    int i = 0;
    while (i < n) {
        const QChar c = innerHtml.at(i);
        if (c == QLatin1Char('<')) {
            const int gt = innerHtml.indexOf(QLatin1Char('>'), i + 1);
            if (gt < 0) {
                break;
            }
            i = gt + 1;
            continue;
        }
        text += c;
        ++i;
    }
    text = decodeBasicHtmlEntities(text);
    return text.simplified();
}

/** GitHub 风格标题 slug：小写、空白→-、去标点、保留中文/字母/数字/_/-。 */
QString slugifyHeadingText(const QString& plain)
{
    const QString lower = plain.trimmed().toLower();
    QString slug;
    slug.reserve(lower.size());
    bool lastDash = false;
    for (const QChar c : lower) {
        if (c.isSpace()) {
            if (!slug.isEmpty() && !lastDash) {
                slug += QLatin1Char('-');
                lastDash = true;
            }
            continue;
        }
        if (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-')) {
            slug += c;
            lastDash = (c == QLatin1Char('-'));
        }
    }
    while (slug.endsWith(QLatin1Char('-'))) {
        slug.chop(1);
    }
    while (slug.startsWith(QLatin1Char('-'))) {
        slug.remove(0, 1);
    }
    if (slug.isEmpty()) {
        slug = QStringLiteral("section");
    }
    return slug;
}

struct TocHeadingInfo {
    int level = 0;
    QString plain;
    QString slug;
};

QString buildTocHtml(const QVector<TocHeadingInfo>& headings, bool darkTheme)
{
    if (headings.isEmpty()) {
        const QString muted = darkTheme ? QStringLiteral("#8b949e") : QStringLiteral("#57606a");
        return QStringLiteral(
                   "<p class=\"qingmo-toc-empty\" style=\"color:%1; margin-top:8px; margin-bottom:12px;\">"
                   "目录：文档中暂无标题</p>")
            .arg(muted);
    }
    struct Node {
        TocHeadingInfo heading;
        int parent = -1;
        QVector<int> children;
    };
    QVector<Node> nodes;
    QVector<int> roots;
    QVector<int> stack;
    for (const TocHeadingInfo& h : headings) {
        while (!stack.isEmpty() && nodes.at(stack.last()).heading.level >= h.level) {
            stack.removeLast();
        }
        const int parent = stack.isEmpty() ? -1 : stack.last();
        Node node;
        node.heading = h;
        node.parent = parent;
        const int index = nodes.size();
        nodes.append(node);
        if (parent >= 0) {
            nodes[parent].children.append(index);
        } else {
            roots.append(index);
        }
        stack.append(index);
    }
    QString out;
    out += QStringLiteral("<div class=\"qingmo-toc toc\" data-qingmo-toc=\"1\" "
                          "style=\"margin-top:8px; margin-bottom:12px;\">\n");
    out += QStringLiteral("<ul style=\"list-style-type:none; margin-top:0px; margin-bottom:0px; padding-left:4px;\">\n");
    std::function<void(int)> renderNode = [&](int index) {
        const Node& node = nodes.at(index);
        out += QStringLiteral("<li style=\"margin-top:2px; margin-bottom:2px;\">");
        out += QStringLiteral("<a href=\"#%1\">%2</a>")
                   .arg(escapeHtmlAttrForOutput(node.heading.slug),
                        node.heading.plain.toHtmlEscaped());
        if (!node.children.isEmpty()) {
            out += QStringLiteral(
                "\n<ul style=\"list-style-type:none; margin-top:2px; margin-bottom:2px; padding-left:18px;\">\n");
            for (int child : node.children) {
                renderNode(child);
            }
            out += QStringLiteral("</ul>\n");
        }
        out += QStringLiteral("</li>\n");
    };
    for (int root : roots) {
        renderNode(root);
    }
    out += QStringLiteral("</ul>\n</div>\n");
    return out;
}

/** 判断行是否为独立段落中的 [TOC]（允许最多 3 个前导空格与大小写差异）。 */
bool isStandaloneTocLine(const QString& line)
{
    int i = 0;
    int spaces = 0;
    while (i < line.size() && line.at(i) == QLatin1Char(' ') && spaces < 4) {
        ++i;
        ++spaces;
    }
    if (spaces > 3) {
        return false;
    }
    const QString rest = line.mid(i).trimmed();
    return rest.compare(QStringLiteral("[toc]"), Qt::CaseInsensitive) == 0;
}

/**
 * 把独立 [TOC] 行替换为占位 div（跳过围栏代码与 HTML 注释）。
 * 占位 div 前后保证空行，避免 md4c 把后续 Markdown 吞进 HTML block。
 */
QString preprocessTocMarkers(const QString& src)
{
    if (!src.contains(QLatin1Char('['))) {
        return src;
    }
    const int n = src.size();
    QString out;
    out.reserve(src.size() + 64);
    int i = 0;
    bool lineStart = true;
    bool inComment = false;
    while (i < n) {
        if (inComment) {
            const int end = src.indexOf(QStringLiteral("-->"), i);
            if (end < 0) {
                out += src.mid(i);
                break;
            }
            out += src.mid(i, end + 3 - i);
            i = end + 3;
            inComment = false;
            lineStart = false;
            continue;
        }
        if (lineStart) {
            const FenceInfo fence = fenceOpeningAt(src, i);
            if (fence.valid) {
                const int bodyStart = nextLineStart(src, i);
                const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
                out += src.mid(i, end - i);
                i = end;
                lineStart = true;
                continue;
            }
            const int nl = src.indexOf(QLatin1Char('\n'), i);
            const int lineEnd = nl < 0 ? n : nl;
            QString line = src.mid(i, lineEnd - i);
            if (line.endsWith(QLatin1Char('\r'))) {
                line.chop(1);
            }
            if (isStandaloneTocLine(line)) {
                if (!out.isEmpty()) {
                    if (!out.endsWith(QLatin1Char('\n'))) {
                        out += QStringLiteral("\n\n");
                    } else if (!out.endsWith(QStringLiteral("\n\n"))) {
                        out += QLatin1Char('\n');
                    }
                }
                out += QStringLiteral("<div class=\"qingmo-toc-marker\" data-qingmo-toc=\"1\"></div>");
                out += QStringLiteral("\n\n");
                i = nl < 0 ? n : nl + 1;
                lineStart = true;
                continue;
            }
        }
        const QChar c = src.at(i);
        if (c == QLatin1Char('<') && src.mid(i, 4) == QLatin1String("<!--")) {
            inComment = true;
            out += QStringLiteral("<!--");
            i += 4;
            lineStart = false;
            continue;
        }
        out += c;
        ++i;
        lineStart = (c == QLatin1Char('\n'));
    }
    return out;
}

/** 在最终 HTML 中唯一化标题 slug、注入 `<a name>` 并替换目录占位块。 */
QString injectHeadingAnchorsAndToc(const QString& html, bool darkTheme)
{
    static const QRegularExpression headingRe(
        QStringLiteral("<h([1-6])((?:\\s[^>]*)?)>([\\s\\S]*?)</h\\1>"));
    QVector<TocHeadingInfo> headings;
    QSet<QString> used;
    QHash<QString, int> duplicateCounter;
    QString out;
    out.reserve(html.size() + 128);
    int last = 0;
    QRegularExpressionMatchIterator it = headingRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        const int level = m.captured(1).toInt();
        const QString attrs = m.captured(2);
        const QString inner = m.captured(3);
        const QString plain = headingPlainText(inner);
        const QString base = slugifyHeadingText(plain);
        QString slug;
        if (!used.contains(base)) {
            slug = base;
            used.insert(slug);
            duplicateCounter.insert(base, 1);
        } else {
            int suffix = duplicateCounter.value(base, 1);
            while (true) {
                const QString candidate = base + QLatin1Char('-') + QString::number(suffix);
                if (!used.contains(candidate)) {
                    slug = candidate;
                    used.insert(slug);
                    duplicateCounter.insert(base, suffix + 1);
                    break;
                }
                ++suffix;
            }
        }
        TocHeadingInfo info;
        info.level = level;
        info.plain = plain.isEmpty() ? QStringLiteral("(无标题)") : plain;
        info.slug = slug;
        headings.append(info);
        // Qt 在文档已有前置块时会丢弃标题前的空锚点：把锚点放在标题内部，既保持块级标题也保证预览可跳转
        out += QStringLiteral("<h%1%2><a name=\"%3\"></a>%4</h%1>")
                   .arg(QString::number(level), attrs, escapeHtmlAttrForOutput(slug), inner);
        last = m.capturedEnd();
    }
    out += html.mid(last);

    static const QRegularExpression markerRe(
        QStringLiteral("<div\\b[^>]*data-qingmo-toc=\"1\"[^>]*>\\s*</div>"),
        QRegularExpression::CaseInsensitiveOption);
    if (markerRe.match(out).hasMatch()) {
        const QString tocHtml = buildTocHtml(headings, darkTheme);
        QString replaced;
        replaced.reserve(out.size() + tocHtml.size());
        int pos = 0;
        QRegularExpressionMatchIterator mit = markerRe.globalMatch(out);
        while (mit.hasNext()) {
            const QRegularExpressionMatch mm = mit.next();
            replaced += out.mid(pos, mm.capturedStart() - pos);
            replaced += tocHtml;
            pos = mm.capturedEnd();
        }
        replaced += out.mid(pos);
        out = replaced;
    }
    return out;
}

// ---- Callout 提示块 ----

struct CalloutPalette {
    QString accent;
    QString background;
    QString title;
    QString label;
    QString icon;
};

CalloutPalette calloutPaletteFor(const QString& typeLower, bool darkTheme)
{
    CalloutPalette pal;
    pal.label = QStringLiteral("Note");
    pal.icon = QStringLiteral("\u2139");
    if (typeLower == QLatin1String("note")) {
        pal.label = QStringLiteral("Note");
        pal.icon = QStringLiteral("\u2139");
        if (darkTheme) {
            pal.accent = QStringLiteral("#58a6ff");
            pal.background = QStringLiteral("#13283d");
            pal.title = QStringLiteral("#79c0ff");
        } else {
            pal.accent = QStringLiteral("#0969da");
            pal.background = QStringLiteral("#ddf4ff");
            pal.title = QStringLiteral("#0550ae");
        }
    } else if (typeLower == QLatin1String("tip")) {
        pal.label = QStringLiteral("Tip");
        pal.icon = QStringLiteral("\u2726");
        if (darkTheme) {
            pal.accent = QStringLiteral("#3fb950");
            pal.background = QStringLiteral("#122d1c");
            pal.title = QStringLiteral("#56d364");
        } else {
            pal.accent = QStringLiteral("#1a7f37");
            pal.background = QStringLiteral("#dafbe1");
            pal.title = QStringLiteral("#116329");
        }
    } else if (typeLower == QLatin1String("important")) {
        pal.label = QStringLiteral("Important");
        pal.icon = QStringLiteral("\u2757");
        if (darkTheme) {
            pal.accent = QStringLiteral("#a371f7");
            pal.background = QStringLiteral("#271c3d");
            pal.title = QStringLiteral("#c297ff");
        } else {
            pal.accent = QStringLiteral("#8250df");
            pal.background = QStringLiteral("#fbefff");
            pal.title = QStringLiteral("#6639ba");
        }
    } else if (typeLower == QLatin1String("warning")) {
        pal.label = QStringLiteral("Warning");
        pal.icon = QStringLiteral("\u26a0");
        if (darkTheme) {
            pal.accent = QStringLiteral("#d29922");
            pal.background = QStringLiteral("#34280d");
            pal.title = QStringLiteral("#e3b341");
        } else {
            pal.accent = QStringLiteral("#9a6700");
            pal.background = QStringLiteral("#fff8c5");
            pal.title = QStringLiteral("#7d4e00");
        }
    } else if (typeLower == QLatin1String("caution")) {
        pal.label = QStringLiteral("Caution");
        pal.icon = QStringLiteral("\u26d4");
        if (darkTheme) {
            pal.accent = QStringLiteral("#f85149");
            pal.background = QStringLiteral("#3a1b1b");
            pal.title = QStringLiteral("#ff7b72");
        } else {
            pal.accent = QStringLiteral("#cf222e");
            pal.background = QStringLiteral("#ffebe9");
            pal.title = QStringLiteral("#a40e26");
        }
    }
    return pal;
}

QString buildCalloutHtml(const QString& typeLower, const QString& customTitle, const QString& innerHtml,
                         bool darkTheme)
{
    const CalloutPalette pal = calloutPaletteFor(typeLower, darkTheme);
    const QString titleText = customTitle.trimmed().isEmpty() ? pal.label : customTitle.trimmed();
    const QString titleHtml = titleText.toHtmlEscaped();
    // Qt 不支持嵌套表格：内容含表格或嵌套引用时降级为无表格卡片，保留语义色标题
    const bool fallback = innerHtml.contains(QStringLiteral("<table"), Qt::CaseInsensitive)
        || innerHtml.contains(QStringLiteral("<blockquote"), Qt::CaseInsensitive);
    QString html;
    if (fallback) {
        html += QStringLiteral("<div class=\"callout callout-%1 callout-fallback\" data-callout=\"%1\" "
                               "style=\"margin-top:8px; margin-bottom:12px;\">\n")
                    .arg(typeLower);
        html += QStringLiteral("<p style=\"margin-top:0px; margin-bottom:4px;\">"
                               "<span style=\"color:%1; font-weight:bold;\">\u258d %2 %3</span></p>\n")
                    .arg(pal.accent, pal.icon, titleHtml);
        html += innerHtml;
        if (!innerHtml.isEmpty() && !innerHtml.endsWith(QLatin1Char('\n'))) {
            html += QLatin1Char('\n');
        }
        html += QStringLiteral("</div>\n");
        return html;
    }
    html += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                           "class=\"callout callout-%1\" data-callout=\"%1\" "
                           "style=\"margin-top:8px; margin-bottom:12px; border-collapse:collapse;\">\n")
                .arg(typeLower);
    html += QStringLiteral("<tr><td bgcolor=\"%1\" style=\"background-color:%1; border-left:4px solid %2; "
                           "border-top:none; border-right:none; border-bottom:none; border-radius:6px; "
                           "padding:10px 12px 10px 12px;\">\n")
                .arg(pal.background, pal.accent);
    html += QStringLiteral("<p style=\"margin-top:0px; margin-bottom:6px;\">"
                           "<span style=\"color:%1; font-weight:bold;\">%2 %3</span></p>\n")
                .arg(pal.title, pal.icon, titleHtml);
    html += innerHtml;
    if (!innerHtml.isEmpty() && !innerHtml.endsWith(QLatin1Char('\n'))) {
        html += QLatin1Char('\n');
    }
    html += QStringLiteral("</td></tr></table>\n");
    return html;
}

/**
 * 预处理 Obsidian/GitHub 风格 Callout：> [!TYPE] [标题] + 后续 > 行内容。
 * 匹配块替换为占位段落，内部 Markdown 递归渲染；跳过围栏代码/HTML 注释。
 */
QString preprocessCallouts(const QString& src, const RenderOptions& options, int depth,
                           QVector<QString>* placeholderHtml)
{
    if (depth >= 8 || !src.contains(QStringLiteral("[!"))) {
        return src;
    }
    static const QRegularExpression headerRe(
        QStringLiteral("^ {0,3}>[ \\t]*\\[!([A-Za-z]+)\\][ \\t]*(.*)$"),
        QRegularExpression::CaseInsensitiveOption);
    const int n = src.size();
    QString out;
    out.reserve(src.size() + 64);
    int i = 0;
    bool lineStart = true;
    bool inComment = false;
    while (i < n) {
        if (inComment) {
            const int end = src.indexOf(QStringLiteral("-->"), i);
            if (end < 0) {
                out += src.mid(i);
                break;
            }
            out += src.mid(i, end + 3 - i);
            i = end + 3;
            inComment = false;
            lineStart = false;
            continue;
        }
        if (lineStart) {
            const FenceInfo fence = fenceOpeningAt(src, i);
            if (fence.valid) {
                const int bodyStart = nextLineStart(src, i);
                const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
                out += src.mid(i, end - i);
                i = end;
                lineStart = true;
                continue;
            }
            const int nl = src.indexOf(QLatin1Char('\n'), i);
            const int lineEnd = nl < 0 ? n : nl;
            QString line = src.mid(i, lineEnd - i);
            if (line.endsWith(QLatin1Char('\r'))) {
                line.chop(1);
            }
            const QRegularExpressionMatch header = headerRe.match(line);
            if (header.hasMatch()) {
                const QString typeLower = header.captured(1).toLower();
                static const QSet<QString> validTypes = {
                    QStringLiteral("note"), QStringLiteral("tip"), QStringLiteral("important"),
                    QStringLiteral("warning"), QStringLiteral("caution")
                };
                if (validTypes.contains(typeLower)) {
                    const QString customTitle = header.captured(2).trimmed();
                    QStringList innerLines;
                    int scanPos = nl < 0 ? n : nl + 1;
                    int blockEnd = scanPos;
                    while (scanPos < n) {
                        const int lnl = src.indexOf(QLatin1Char('\n'), scanPos);
                        const int lend = lnl < 0 ? n : lnl;
                        QString raw = src.mid(scanPos, lend - scanPos);
                        if (raw.endsWith(QLatin1Char('\r'))) {
                            raw.chop(1);
                        }
                        int p = 0;
                        int spaces = 0;
                        while (p < raw.size() && raw.at(p) == QLatin1Char(' ') && spaces < 4) {
                            ++p;
                            ++spaces;
                        }
                        if (spaces > 3 || p >= raw.size() || raw.at(p) != QLatin1Char('>')) {
                            break;
                        }
                        ++p;
                        if (p < raw.size() && (raw.at(p) == QLatin1Char(' ') || raw.at(p) == QLatin1Char('\t'))) {
                            ++p;
                        }
                        innerLines.append(raw.mid(p));
                        blockEnd = lnl < 0 ? n : lnl + 1;
                        scanPos = blockEnd;
                        if (lnl < 0) {
                            break;
                        }
                    }
                    while (!innerLines.isEmpty() && innerLines.first().trimmed().isEmpty()) {
                        innerLines.removeFirst();
                    }
                    while (!innerLines.isEmpty() && innerLines.last().trimmed().isEmpty()) {
                        innerLines.removeLast();
                    }
                    const QString innerText = innerLines.join(QLatin1Char('\n'));
                    QString innerHtml;
                    if (!innerText.trimmed().isEmpty()) {
                        RenderOptions innerOptions = options;
                        innerOptions.linkTaskCheckboxes = false;
                        innerOptions.footnotes = false;
                        innerHtml = renderMarkdownInternal(innerText, innerOptions, depth + 1);
                    }
                    if (!out.isEmpty()) {
                        if (!out.endsWith(QLatin1Char('\n'))) {
                            out += QStringLiteral("\n\n");
                        } else if (!out.endsWith(QStringLiteral("\n\n"))) {
                            out += QLatin1Char('\n');
                        }
                    }
                    const int index = placeholderHtml->size();
                    placeholderHtml->append(buildCalloutHtml(typeLower, customTitle, innerHtml,
                                                             options.darkTheme));
                    out += QStringLiteral("QINGMOCALLOUTBLOCK%1END").arg(index);
                    out += QStringLiteral("\n\n");
                    i = blockEnd;
                    lineStart = true;
                    continue;
                }
            }
        }
        const QChar c = src.at(i);
        if (c == QLatin1Char('<') && src.mid(i, 4) == QLatin1String("<!--")) {
            inComment = true;
            out += QStringLiteral("<!--");
            i += 4;
            lineStart = false;
            continue;
        }
        out += c;
        ++i;
        lineStart = (c == QLatin1Char('\n'));
    }
    return out;
}

// ---- 图片尺寸语法（Typora 风格 ![alt](path =300x200)） ----

struct ParsedImageSize {
    QString dest;
    int width = 0;
    int height = 0;
    QString title;
};

int findImageAltClose(const QString& src, int start)
{
    const int n = src.size();
    int p = start;
    int depth = 0;
    while (p < n) {
        const QChar c = src.at(p);
        if (c == QLatin1Char('\\') && p + 1 < n) {
            p += 2;
            continue;
        }
        if (c == QLatin1Char('`')) {
            int len = 0;
            while (p + len < n && src.at(p + len) == QLatin1Char('`')) {
                ++len;
            }
            const int after = inlineCodeEnd(src, p + len, len);
            p = after > 0 ? after : p + len;
            continue;
        }
        if (c == QLatin1Char('[')) {
            ++depth;
            ++p;
            continue;
        }
        if (c == QLatin1Char(']')) {
            if (depth == 0) {
                return p;
            }
            --depth;
            ++p;
            continue;
        }
        ++p;
    }
    return -1;
}

int findImageParenClose(const QString& src, int start)
{
    const int n = src.size();
    int p = start;
    int depth = 0;
    QChar quote;
    while (p < n) {
        const QChar c = src.at(p);
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\') && p + 1 < n) {
                p += 2;
                continue;
            }
            if (c == quote) {
                quote = QChar();
            }
            ++p;
            continue;
        }
        if (c == QLatin1Char('\\') && p + 1 < n) {
            p += 2;
            continue;
        }
        if (c == QLatin1Char('<') && depth == 0) {
            ++p;
            while (p < n && src.at(p) != QLatin1Char('>') && src.at(p) != QLatin1Char('\n')) {
                ++p;
            }
            if (p < n && src.at(p) == QLatin1Char('>')) {
                ++p;
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            ++p;
            continue;
        }
        if (c == QLatin1Char('(')) {
            ++depth;
            ++p;
            continue;
        }
        if (c == QLatin1Char(')')) {
            if (depth == 0) {
                return p;
            }
            --depth;
            ++p;
            continue;
        }
        if (c == QLatin1Char('\n') && blankLineStartsAfter(src, p)) {
            return -1;
        }
        ++p;
    }
    return -1;
}

bool parseImageSizeDestination(const QString& rawInside, ParsedImageSize* out)
{
    if (!out) {
        return false;
    }
    const QString inside = rawInside.trimmed();
    if (inside.isEmpty() || !inside.contains(QLatin1Char('='))) {
        return false;
    }
    static const QRegularExpression sizeRe(
        QStringLiteral("^([\\s\\S]*?)([ \\t]*)=\\s*([0-9]*)\\s*[xX]\\s*([0-9]*)(?:[ \\t]+(\"[^\"]*\"|'[^']*'|\\([^)]*\\)))?\\s*$"));
    const QRegularExpressionMatch m = sizeRe.match(inside);
    if (!m.hasMatch()) {
        return false;
    }
    QString dest = m.captured(1).trimmed();
    if (dest.isEmpty()) {
        return false;
    }
    const bool hasSpaceBefore = !m.captured(2).isEmpty();
    const bool angle = dest.startsWith(QLatin1Char('<')) && dest.endsWith(QLatin1Char('>'))
        && dest.size() >= 2;
    if (!angle) {
        for (const QChar c : dest) {
            if (c.isSpace()) {
                return false;
            }
        }
        if (!hasSpaceBefore
            && (dest.contains(QLatin1Char('?')) || dest.contains(QLatin1Char('&'))
                || dest.contains(QLatin1Char('#')) || dest.contains(QLatin1Char('=')))) {
            return false;
        }
    }
    const QString wText = m.captured(3);
    const QString hText = m.captured(4);
    if (wText.isEmpty() && hText.isEmpty()) {
        return false;
    }
    int width = 0;
    int height = 0;
    if (!wText.isEmpty()) {
        bool ok = false;
        width = wText.toInt(&ok);
        if (!ok || width <= 0) {
            return false;
        }
    }
    if (!hText.isEmpty()) {
        bool ok = false;
        height = hText.toInt(&ok);
        if (!ok || height <= 0) {
            return false;
        }
    }
    QString title;
    const QString titleRaw = m.captured(5);
    if (!titleRaw.isEmpty() && titleRaw.size() >= 2) {
        QChar first = titleRaw.at(0);
        QChar last = titleRaw.at(titleRaw.size() - 1);
        if ((first == QLatin1Char('"') && last == QLatin1Char('"'))
            || (first == QLatin1Char('\'') && last == QLatin1Char('\''))
            || (first == QLatin1Char('(') && last == QLatin1Char(')'))) {
            title = titleRaw.mid(1, titleRaw.size() - 2);
        }
    }
    out->dest = dest;
    out->width = width;
    out->height = height;
    out->title = title;
    return true;
}

/**
 * 把 Typora 风格图片尺寸语法改写为合法 Markdown + 伪标题标记，
 * 跳过围栏代码、行内代码、HTML 注释与 wiki 嵌入。
 */
QString preprocessImageSizes(const QString& src)
{
    if (!src.contains(QStringLiteral("!["))) {
        return src;
    }
    const int n = src.size();
    QString out;
    out.reserve(src.size() + 64);
    int i = 0;
    bool lineStart = true;
    bool inComment = false;
    while (i < n) {
        if (inComment) {
            const int end = src.indexOf(QStringLiteral("-->"), i);
            if (end < 0) {
                out += src.mid(i);
                break;
            }
            out += src.mid(i, end + 3 - i);
            i = end + 3;
            inComment = false;
            lineStart = false;
            continue;
        }
        if (lineStart) {
            const FenceInfo fence = fenceOpeningAt(src, i);
            if (fence.valid) {
                const int bodyStart = nextLineStart(src, i);
                const int end = fencedBlockEnd(src, bodyStart, fence.ch, fence.length);
                out += src.mid(i, end - i);
                i = end;
                lineStart = true;
                continue;
            }
        }
        const QChar c = src.at(i);
        if (c == QLatin1Char('<') && src.mid(i, 4) == QLatin1String("<!--")) {
            inComment = true;
            out += QStringLiteral("<!--");
            i += 4;
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('\\') && i + 1 < n) {
            out += src.mid(i, 2);
            i += 2;
            lineStart = (src.at(i - 1) == QLatin1Char('\n'));
            continue;
        }
        if (c == QLatin1Char('`')) {
            int len = 0;
            while (i + len < n && src.at(i + len) == QLatin1Char('`')) {
                ++len;
            }
            const int after = inlineCodeEnd(src, i + len, len);
            if (after > 0) {
                out += src.mid(i, after - i);
                i = after;
            } else {
                out += src.mid(i, len);
                i += len;
            }
            lineStart = false;
            continue;
        }
        if (c == QLatin1Char('!') && i + 1 < n && src.at(i + 1) == QLatin1Char('[')
            && !(i + 2 < n && src.at(i + 2) == QLatin1Char('['))) {
            const int closeBracket = findImageAltClose(src, i + 2);
            if (closeBracket > 0 && closeBracket + 1 < n
                && src.at(closeBracket + 1) == QLatin1Char('(')) {
                const int closeParen = findImageParenClose(src, closeBracket + 2);
                if (closeParen > closeBracket + 2) {
                    const QString inside = src.mid(closeBracket + 2, closeParen - (closeBracket + 2));
                    ParsedImageSize parsed;
                    if (parseImageSizeDestination(inside, &parsed)) {
                        QString marker = QStringLiteral("qingmo-size:%1x%2")
                                             .arg(parsed.width > 0 ? QString::number(parsed.width) : QString(),
                                                  parsed.height > 0 ? QString::number(parsed.height) : QString());
                        if (!parsed.title.isEmpty()) {
                            marker += QStringLiteral("||")
                                + QString::fromLatin1(parsed.title.toUtf8().toBase64());
                        }
                        out += src.mid(i, closeBracket + 1 - i);
                        out += QStringLiteral("(");
                        out += parsed.dest;
                        out += QStringLiteral(" \"");
                        out += marker;
                        out += QStringLiteral("\")");
                        i = closeParen + 1;
                        lineStart = false;
                        continue;
                    }
                }
            }
        }
        out += c;
        ++i;
        lineStart = (c == QLatin1Char('\n'));
    }
    return out;
}

/** 把图片伪标题标记还原为 width/height 属性并恢复用户原始 title。 */
QString applyImageSizeHtml(const QString& html)
{
    if (!html.contains(QStringLiteral("qingmo-size:"), Qt::CaseInsensitive)) {
        return html;
    }
    static const QRegularExpression imgRe(
        QStringLiteral("<img\\b(?:[^>\"']|\"[^\"]*\"|'[^']*')*>"),
        QRegularExpression::CaseInsensitiveOption);
    QString out;
    out.reserve(html.size() + 64);
    int last = 0;
    QRegularExpressionMatchIterator it = imgRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString token = m.captured(0);
        HtmlRewriteTag tag;
        if (!parseHtmlRewriteTag(token, 0, &tag) || tag.nameLower != QLatin1String("img")) {
            out += token;
            continue;
        }
        int markerIndex = -1;
        QString markerPayload;
        for (int k = 0; k < tag.attrs.size(); ++k) {
            if (tag.attrs.at(k).nameLower == QLatin1String("title") && tag.attrs.at(k).hasValue) {
                const QString value = unescapeHtmlAttribute(tag.attrs.at(k).rawValue);
                if (value.startsWith(QStringLiteral("qingmo-size:"), Qt::CaseInsensitive)) {
                    markerIndex = k;
                    markerPayload = value.mid(12);
                    break;
                }
            }
        }
        if (markerIndex < 0) {
            out += token;
            continue;
        }
        const int sep = markerPayload.indexOf(QStringLiteral("||"));
        const QString sizePart = sep >= 0 ? markerPayload.left(sep) : markerPayload;
        const QString titleEncoded = sep >= 0 ? markerPayload.mid(sep + 2) : QString();
        static const QRegularExpression dimRe(QStringLiteral("^(\\d*)x(\\d*)$"),
                                              QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch dm = dimRe.match(sizePart);
        int width = 0;
        int height = 0;
        if (dm.hasMatch()) {
            if (!dm.captured(1).isEmpty()) {
                width = dm.captured(1).toInt();
            }
            if (!dm.captured(2).isEmpty()) {
                height = dm.captured(2).toInt();
            }
        }
        QString originalTitle;
        if (!titleEncoded.isEmpty()) {
            originalTitle = QString::fromUtf8(QByteArray::fromBase64(titleEncoded.toLatin1()));
        }
        QString rebuilt = QStringLiteral("<img");
        for (int k = 0; k < tag.attrs.size(); ++k) {
            if (k == markerIndex) {
                continue;
            }
            const HtmlRewriteAttr& attr = tag.attrs.at(k);
            if (attr.nameLower == QLatin1String("width") || attr.nameLower == QLatin1String("height")) {
                continue;
            }
            rebuilt += QLatin1Char(' ');
            rebuilt += attr.name;
            if (attr.hasValue) {
                rebuilt += QStringLiteral("=\"");
                rebuilt += escapeHtmlAttrForOutput(attr.rawValue);
                rebuilt += QLatin1Char('"');
            }
        }
        if (!originalTitle.isEmpty()) {
            rebuilt += QStringLiteral(" title=\"") + escapeHtmlAttrForOutput(originalTitle.toHtmlEscaped())
                + QLatin1Char('"');
        }
        if (width > 0) {
            rebuilt += QStringLiteral(" width=\"%1\"").arg(width);
        }
        if (height > 0) {
            rebuilt += QStringLiteral(" height=\"%1\"").arg(height);
        }
        rebuilt += tag.selfClosing ? QStringLiteral(" />") : QStringLiteral(">");
        out += rebuilt;
    }
    out += html.mid(last);
    return out;
}

// ---- 代码块语法高亮接入 ----

QString unescapeCodeHtml(const QString& text)
{
    QString out;
    out.reserve(text.size());
    const int n = text.size();
    int i = 0;
    while (i < n) {
        if (text.at(i) == QLatin1Char('&')) {
            if (text.mid(i, 4) == QLatin1String("&lt;")) {
                out += QLatin1Char('<');
                i += 4;
                continue;
            }
            if (text.mid(i, 4) == QLatin1String("&gt;")) {
                out += QLatin1Char('>');
                i += 4;
                continue;
            }
            if (text.mid(i, 5) == QLatin1String("&amp;")) {
                out += QLatin1Char('&');
                i += 5;
                continue;
            }
            if (text.mid(i, 6) == QLatin1String("&quot;")) {
                out += QLatin1Char('"');
                i += 6;
                continue;
            }
            if (text.mid(i, 5) == QLatin1String("&#39;")) {
                out += QLatin1Char('\'');
                i += 5;
                continue;
            }
            if (text.mid(i, 6) == QLatin1String("&#x27;")) {
                out += QLatin1Char('\'');
                i += 6;
                continue;
            }
        }
        out += text.at(i);
        ++i;
    }
    return out;
}

QString escapeCodeSourceAttr(const QString& raw)
{
    QString out;
    out.reserve(raw.size() + 16);
    for (const QChar c : raw) {
        switch (c.unicode()) {
        case '&':
            out += QStringLiteral("&amp;");
            break;
        case '<':
            out += QStringLiteral("&lt;");
            break;
        case '>':
            out += QStringLiteral("&gt;");
            break;
        case '"':
            out += QStringLiteral("&quot;");
            break;
        case '\n':
            out += QStringLiteral("&#10;");
            break;
        case '\r':
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

/** 对 fenced code block 已知语言生成内联颜色 span；未知语言/Mermaid/超大块保持原样。 */
QString applySyntaxHighlight(const QString& html, const RenderOptions& options)
{
    if (!options.syntaxHighlight || !html.contains(QStringLiteral("<pre><code"))) {
        return html;
    }
    static const QRegularExpression codeRe(
        QStringLiteral("<pre><code([^>]*)>([\\s\\S]*?)</code></pre>"));
    static const QRegularExpression classRe(
        QStringLiteral("\\bclass\\s*=\\s*\"([^\"]*)\""));
    static const QRegularExpression langRe(
        QStringLiteral("(?:^|\\s)language-([A-Za-z0-9_+.#-]+)"));
    if (!codeRe.match(html).hasMatch()) {
        return html;
    }
    QString out;
    out.reserve(html.size() + html.size() / 4);
    int last = 0;
    QRegularExpressionMatchIterator it = codeRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString attrs = m.captured(1);
        QString language;
        const QRegularExpressionMatch cm = classRe.match(attrs);
        if (cm.hasMatch()) {
            const QRegularExpressionMatch lm = langRe.match(cm.captured(1));
            if (lm.hasMatch()) {
                language = lm.captured(1);
            }
        }
        const QString normalized = normalizeSyntaxHighlightLanguage(language);
        if (language.isEmpty() || normalized == QLatin1String("mermaid")
            || !isSyntaxHighlightLanguageSupported(language)) {
            out += m.captured(0);
            continue;
        }
        const QString raw = unescapeCodeHtml(m.captured(2));
        if (raw.isEmpty() || !isWithinSyntaxHighlightLimits(raw)) {
            out += m.captured(0);
            continue;
        }
        const QString highlighted = highlightCodeToHtml(raw, language, options.darkTheme);
        if (highlighted == raw.toHtmlEscaped()) {
            out += m.captured(0);
            continue;
        }
        out += QStringLiteral("<pre><code") + attrs + QLatin1Char('>');
        out += QStringLiteral("<span data-qingmo-source=\"") + escapeCodeSourceAttr(raw)
            + QStringLiteral("\"></span>");
        out += highlighted;
        out += QStringLiteral("</code></pre>");
    }
    out += html.mid(last);
    return out;
}

QString renderMarkdownInternal(const QString& markdown, const RenderOptions& options, int depth)
{
    FootnoteRefState footnoteState;
    QString source = stripLeadingFrontMatter(markdown);
    if (depth == 0) {
        source = preprocessTocMarkers(source);
    }
    QVector<QString> calloutHtml;
    source = preprocessCallouts(source, options, depth, &calloutHtml);
    source = preprocessImageSizes(source);
    QString body = source;
    if (options.footnotes && source.contains(QStringLiteral("[^"))) {
        const FootnoteDefinitions defs = extractFootnoteDefinitions(source);
        body = preprocessHighlights(defs.body);
        body = convertFootnoteReferences(body, defs.definitions, footnoteState);
    } else if (options.footnotes) {
        body = preprocessHighlights(source);
    } else {
        body = preprocessHighlights(escapeFootnoteMarkup(source));
    }

    const QByteArray input = body.toUtf8();
    QByteArray out;
    out.reserve(input.size() + input.size() / 2 + 64);

    md_html(input.constData(), static_cast<MD_SIZE>(input.size()), &appendOutput, &out,
            kParserFlags, 0);

    QString html = QString::fromUtf8(out);

    // 任务列表去掉列表圆点，避免「• ☑」重复；Qt 富文本不认识 <input> 复选框，换成 Unicode 方框字符
    html.replace(QStringLiteral("<li class=\"task-list-item\">"), QStringLiteral("<li style=\"list-style-type:none;\">"));
    if (options.linkTaskCheckboxes) {
        static const QRegularExpression checkboxRe(QStringLiteral(
            "<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled( checked)?>"));
        QString converted;
        converted.reserve(html.size() + 64);
        int last = 0;
        int index = 0;
        QRegularExpressionMatchIterator it = checkboxRe.globalMatch(html);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            converted += html.mid(last, m.capturedStart() - last);
            const bool checked = !m.captured(1).isEmpty();
            converted += QStringLiteral(
                             "<a href=\"qingmo-task://%1\" style=\"text-decoration:none;\">%2</a>")
                             .arg(index)
                             .arg(checked ? QStringLiteral("&#9745;") : QStringLiteral("&#9744;"));
            ++index;
            last = m.capturedEnd();
        }
        converted += html.mid(last);
        html = converted;
        // 松散任务列表：md4c 输出 `<a ...>☑</a><p>正文</p>`，Qt 会把 <p> 另起一块导致复选框独占一行；
        // 将锚点移入同一段落，并在对勾后补一个不换行空格（紧致列表同样补齐间距）。
        static const QRegularExpression looseTaskRe(QStringLiteral(
            "(<a href=\"qingmo-task://[0-9]+\" style=\"text-decoration:none;\">[^<]*</a>)<p>"));
        html.replace(looseTaskRe, QStringLiteral("<p>\\1&#160;"));
        static const QRegularExpression tightTaskRe(QStringLiteral(
            "(<a href=\"qingmo-task://[0-9]+\" style=\"text-decoration:none;\">[^<]*</a>)(?!&#160;|<p>)"));
        html.replace(tightTaskRe, QStringLiteral("\\1&#160;"));
    } else {
        html.replace(QStringLiteral("<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled checked>"),
                     QStringLiteral("<span class=\"task-checked\">&#9745;</span>"));
        html.replace(QStringLiteral("<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled>"),
                     QStringLiteral("<span>&#9744;</span>"));
    }

    // md4c 的数学公式输出 <x-equation>标签</x-equation>，转换成 Qt 富文本可显示的语义 HTML
    html = convertMathEquations(html);

    // md4c 的 wiki 链接输出 <x-wikilink data-target="...">标签</x-wikilink>；
    // Qt 富文本只把 <a href> 当可点击链接，转换成自定义 scheme 让 DocumentTab 拦截。
    static const QRegularExpression wikiRe(QStringLiteral("<x-wikilink data-target=\"([^\"]*)\">([\\s\\S]*?)</x-wikilink>"));
    QString converted;
    converted.reserve(html.size());
    int last = 0;
    QRegularExpressionMatchIterator it = wikiRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        converted += html.mid(last, m.capturedStart() - last);
        const QString target = unescapeHtmlAttribute(m.captured(1));
        const QString label = m.captured(2).isEmpty() ? target.toHtmlEscaped() : m.captured(2);
        const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(target));
        converted += QStringLiteral("<a href=\"qingmo-wiki:%1\" class=\"wikilink\">%2</a>")
                         .arg(encoded, label);
        last = m.capturedEnd();
    }
    converted += html.mid(last);
    html = converted;

    // 内嵌 HTML 样式映射/Qt 降级（同时完成 <del>/<strike> -> <s> 等标签转换）
    if (!options.preserveRawHtml) {
        html = rewriteHtmlForQt(html);
    }

    // 图片尺寸后缀：伪标题标记 → width/height 属性并恢复原 title
    html = applyImageSizeHtml(html);

    // 代码块语法高亮（内联 span，亮/暗主题调色板）
    html = applySyntaxHighlight(html, options);

    // Callout 占位块替换（内部已完成 Markdown 渲染）
    for (int ci = 0; ci < calloutHtml.size(); ++ci) {
        const QString token = QStringLiteral("QINGMOCALLOUTBLOCK%1END").arg(ci);
        const QString wrapped = QStringLiteral("<p>") + token + QStringLiteral("</p>");
        if (html.contains(wrapped)) {
            html.replace(wrapped, calloutHtml.at(ci));
        } else {
            html.replace(token, calloutHtml.at(ci));
        }
    }

    // 顶层：[TOC] 目录与唯一标题锚点注入；仅当存在目录或内部 # 链接时注入，保持既有标题标签输出契约
    if (depth == 0) {
        const bool hasTocMarker = html.contains(QStringLiteral("data-qingmo-toc=\"1\""));
        bool hasInternalLink = source.contains(QStringLiteral("](#"))
            || source.contains(QStringLiteral("href=\"#"));
        if (!hasInternalLink) {
            for (const QString& callout : calloutHtml) {
                if (callout.contains(QStringLiteral("href=\"#"))) {
                    hasInternalLink = true;
                    break;
                }
            }
        }
        if (hasTocMarker || hasInternalLink) {
            html = injectHeadingAnchorsAndToc(html, options.darkTheme);
        }
    }

    if (options.footnotes && !footnoteState.contentByNumber.isEmpty()) {
        html += buildFootnoteSection(footnoteState, options);
    }
    return html;
}

} // namespace

QString renderMarkdownToHtml(const QString& markdown)
{
    return renderMarkdownToHtml(markdown, RenderOptions{});
}

QString renderMarkdownToHtml(const QString& markdown, const RenderOptions& options)
{
    return renderMarkdownInternal(markdown, options);
}

QVector<int> findTaskListLines(const QString& markdown)
{
    const QByteArray input = markdown.toUtf8();
    TaskLineCollector collector;
    collector.input = &input;

    MD_PARSER parser{};
    parser.abi_version = 0;
    parser.flags = kParserFlags;
    parser.enter_block = &collectEnterBlock;
    parser.leave_block = &noopBlock;
    parser.enter_span = &noopSpan;
    parser.leave_span = &noopSpan;
    parser.text = &noopText;
    parser.debug_log = nullptr;
    parser.syntax = nullptr;

    md_parse(input.constData(), static_cast<MD_SIZE>(input.size()), &parser, &collector);
    return collector.lines;
}

} // namespace qingmo
