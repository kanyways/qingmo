// QingMo - Markdown 文档合并与拆分核心逻辑实现
#include "core/documenttools.h"

#include "core/textfile.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>

namespace qingmo {

namespace {

/** 合并时允许的最大累计输入字符数（约 64 MiB UTF-16 文本）。 */
constexpr qint64 kMaxMergeChars = 64LL * 1024 * 1024;
/** 生成文件名基名的最大字符数（不含 .md 扩展名）。 */
constexpr int kMaxFileNameBaseLength = 80;

/** 去掉开头 BOM，并把 CRLF/CR 统一为 LF。 */
QString normalizeText(const QString& raw)
{
    int start = 0;
    if (!raw.isEmpty() && raw.at(0) == QChar(0xFEFF)) {
        start = 1;
    }
    QString text = start > 0 ? raw.mid(start) : raw;
    if (!text.contains(QLatin1Char('\r'))) {
        return text;
    }
    QString out;
    out.reserve(text.size());
    const int n = text.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('\r')) {
            if (i + 1 < n && text.at(i + 1) == QLatin1Char('\n')) {
                ++i;
            }
            out.append(QLatin1Char('\n'));
        } else {
            out.append(c);
        }
    }
    return out;
}

/** 区间 [start, end) 是否全部为空白字符（不含换行）。 */
bool isBlankRange(const QString& s, int start, int end)
{
    for (int i = start; i < end; ++i) {
        if (!s.at(i).isSpace()) {
            return false;
        }
    }
    return true;
}

/** 去掉文档开头与结尾的纯空白行，保留剩余行内容原样（不含末尾换行）。 */
QString trimOuterBlankLines(const QString& text)
{
    const int n = text.size();
    if (n == 0) {
        return QString();
    }
    int firstStart = -1;
    int lastEnd = -1;
    int pos = 0;
    while (pos < n) {
        const int nl = text.indexOf(QLatin1Char('\n'), pos);
        const int lineEnd = nl < 0 ? n : nl;
        if (!isBlankRange(text, pos, lineEnd)) {
            if (firstStart < 0) {
                firstStart = pos;
            }
            lastEnd = lineEnd;
        }
        if (nl < 0) {
            break;
        }
        pos = nl + 1;
    }
    if (firstStart < 0) {
        return QString();
    }
    return text.mid(firstStart, lastEnd - firstStart);
}

/** 解析 ATX 标题行：返回级别与去掉可选闭合 # 后的原始文本。 */
bool parseAtxHeading(const QString& s, int start, int end, int* level, QString* text)
{
    int i = start;
    int spaces = 0;
    while (i < end && spaces < 4 && s.at(i) == QLatin1Char(' ')) {
        ++i;
        ++spaces;
    }
    if (spaces > 3) {
        return false;
    }
    if (i >= end || s.at(i) != QLatin1Char('#')) {
        return false;
    }
    int hashes = 0;
    while (i < end && s.at(i) == QLatin1Char('#')) {
        ++i;
        ++hashes;
    }
    if (hashes < 1 || hashes > 6) {
        return false;
    }
    if (i < end && s.at(i) != QLatin1Char(' ') && s.at(i) != QLatin1Char('\t')) {
        return false;
    }
    int cs = i;
    while (cs < end && (s.at(cs) == QLatin1Char(' ') || s.at(cs) == QLatin1Char('\t'))) {
        ++cs;
    }
    int ce = end;
    while (ce > cs && (s.at(ce - 1) == QLatin1Char(' ') || s.at(ce - 1) == QLatin1Char('\t'))) {
        --ce;
    }
    int hashStart = ce;
    while (hashStart > cs && s.at(hashStart - 1) == QLatin1Char('#')) {
        --hashStart;
    }
    if (hashStart < ce) {
        if (hashStart == cs) {
            ce = cs;
        } else if (s.at(hashStart - 1) == QLatin1Char(' ') || s.at(hashStart - 1) == QLatin1Char('\t')) {
            ce = hashStart;
            while (ce > cs && (s.at(ce - 1) == QLatin1Char(' ') || s.at(ce - 1) == QLatin1Char('\t'))) {
                --ce;
            }
        }
    }
    if (level) {
        *level = hashes;
    }
    if (text) {
        *text = s.mid(cs, ce - cs);
    }
    return true;
}

/** 单行范围内更新跨行 HTML 注释状态（跳过行内代码，避免误判 `<!--`）。 */
void updateCommentState(const QString& s, int start, int end, bool& inComment)
{
    int i = start;
    while (i < end) {
        if (inComment) {
            if (s.at(i) == QLatin1Char('-') && i + 2 < end
                && s.at(i + 1) == QLatin1Char('-') && s.at(i + 2) == QLatin1Char('>')) {
                inComment = false;
                i += 3;
            } else {
                ++i;
            }
            continue;
        }
        if (s.at(i) == QLatin1Char('`')) {
            int run = 0;
            while (i + run < end && s.at(i + run) == QLatin1Char('`')) {
                ++run;
            }
            int j = i + run;
            int after = -1;
            while (j < end) {
                if (s.at(j) == QLatin1Char('`')) {
                    int r2 = 0;
                    while (j + r2 < end && s.at(j + r2) == QLatin1Char('`')) {
                        ++r2;
                    }
                    if (r2 == run) {
                        after = j + r2;
                        break;
                    }
                    j += r2;
                } else {
                    ++j;
                }
            }
            i = after >= 0 ? after : (i + run);
            continue;
        }
        if (s.at(i) == QLatin1Char('<') && i + 3 < end
            && s.at(i + 1) == QLatin1Char('!') && s.at(i + 2) == QLatin1Char('-')
            && s.at(i + 3) == QLatin1Char('-')) {
            inComment = true;
            i += 4;
            continue;
        }
        ++i;
    }
}

struct TextLine {
    /** 行起始偏移。 */
    int start = 0;
    /** 行尾偏移（不含 `\n`）。 */
    int lineEnd = 0;
    /** 下一行起始偏移（若本行以 `\n` 结尾则包含该换行）。 */
    int next = 0;
    /** 是否属于开头 YAML front matter。 */
    bool inFrontMatter = false;
    /** 处理完本行后是否仍处于未闭合围栏代码块内。 */
    bool inFenceAfter = false;
    /** 处理完本行后是否仍处于跨行 HTML 注释内。 */
    bool inHtmlCommentAfter = false;
    /** 是否为 ATX 标题行。 */
    bool isHeading = false;
    /** ATX 标题级别（1–6）。 */
    int headingLevel = 0;
    /** 标题原始文本（去掉前导 # 与可选闭合 #）。 */
    QString headingText;
};

struct LineTable {
    QVector<TextLine> lines;
};

/** 按行切分并识别 front matter / 围栏代码 / HTML 注释 / ATX 标题。 */
LineTable buildLineTable(const QString& s)
{
    LineTable table;
    const int n = s.size();
    int pos = 0;
    while (pos < n) {
        TextLine line;
        line.start = pos;
        const int nl = s.indexOf(QLatin1Char('\n'), pos);
        line.lineEnd = nl < 0 ? n : nl;
        line.next = nl < 0 ? n : nl + 1;
        table.lines.append(line);
        pos = line.next;
    }

    // YAML front matter：首行 `---` 且后续存在闭合 `---` / `...`。
    if (!table.lines.isEmpty()) {
        const TextLine& first = table.lines.first();
        if (s.mid(first.start, first.lineEnd - first.start).trimmed() == QLatin1String("---")) {
            for (int j = 1; j < table.lines.size(); ++j) {
                const TextLine& cur = table.lines.at(j);
                const QString t = s.mid(cur.start, cur.lineEnd - cur.start).trimmed();
                if (t == QLatin1String("---") || t == QLatin1String("...")) {
                    for (int k = 0; k <= j; ++k) {
                        table.lines[k].inFrontMatter = true;
                    }
                    break;
                }
            }
        }
    }

    bool inFence = false;
    bool inComment = false;
    QChar fenceChar;
    int fenceLen = 0;
    for (int i = 0; i < table.lines.size(); ++i) {
        TextLine& line = table.lines[i];
        if (line.inFrontMatter) {
            line.inFenceAfter = false;
            line.inHtmlCommentAfter = false;
            continue;
        }
        const int start = line.start;
        const int end = line.lineEnd;
        if (inFence) {
            int j = start;
            int spaces = 0;
            while (j < end && spaces < 3 && s.at(j) == QLatin1Char(' ')) {
                ++j;
                ++spaces;
            }
            bool closed = false;
            if (j < end && s.at(j) == fenceChar) {
                int run = 0;
                while (j + run < end && s.at(j + run) == fenceChar) {
                    ++run;
                }
                if (run >= fenceLen && isBlankRange(s, j + run, end)) {
                    closed = true;
                }
            }
            if (closed) {
                inFence = false;
            }
            line.inFenceAfter = inFence;
            line.inHtmlCommentAfter = false;
            continue;
        }
        if (inComment) {
            updateCommentState(s, start, end, inComment);
            line.inFenceAfter = false;
            line.inHtmlCommentAfter = inComment;
            continue;
        }
        // 围栏代码块起始行
        {
            int j = start;
            int spaces = 0;
            while (j < end && spaces < 4 && s.at(j) == QLatin1Char(' ')) {
                ++j;
                ++spaces;
            }
            if (spaces <= 3 && j < end
                && (s.at(j) == QLatin1Char('`') || s.at(j) == QLatin1Char('~'))) {
                const QChar ch = s.at(j);
                int run = 0;
                while (j + run < end && s.at(j + run) == ch) {
                    ++run;
                }
                bool okFence = run >= 3;
                if (okFence && ch == QLatin1Char('`')) {
                    for (int k = j + run; k < end; ++k) {
                        if (s.at(k) == QLatin1Char('`')) {
                            okFence = false;
                            break;
                        }
                    }
                }
                if (okFence) {
                    inFence = true;
                    fenceChar = ch;
                    fenceLen = run;
                    line.inFenceAfter = true;
                    continue;
                }
            }
        }
        int level = 0;
        QString text;
        if (parseAtxHeading(s, start, end, &level, &text)) {
            line.isHeading = true;
            line.headingLevel = level;
            line.headingText = text;
        }
        updateCommentState(s, start, end, inComment);
        line.inFenceAfter = false;
        line.inHtmlCommentAfter = inComment;
    }
    return table;
}

/** 在 idx 行之后切分是否安全（不切断围栏、跨行 HTML 注释与 front matter）。 */
bool canCutAfterLine(const QVector<TextLine>& lines, int idx)
{
    if (idx < 0 || idx >= lines.size()) {
        return true;
    }
    if (lines.at(idx).inFenceAfter || lines.at(idx).inHtmlCommentAfter) {
        return false;
    }
    if (idx + 1 < lines.size() && lines.at(idx + 1).inFrontMatter) {
        return false;
    }
    return true;
}

/** 把标题中的常见 Markdown 内联标记转成纯文本（用于目录、摘要与文件名）。 */
QString plainMarkdownInline(const QString& raw)
{
    if (raw.isEmpty()) {
        return QString();
    }
    // 1) 反斜杠转义与行内代码
    QString step1;
    step1.reserve(raw.size());
    const int n = raw.size();
    int i = 0;
    while (i < n) {
        const QChar c = raw.at(i);
        if (c == QLatin1Char('\\') && i + 1 < n) {
            const QChar next = raw.at(i + 1);
            if (next == QLatin1Char('\\') || next == QLatin1Char('`') || next == QLatin1Char('*')
                || next == QLatin1Char('_') || next == QLatin1Char('[') || next == QLatin1Char(']')
                || next == QLatin1Char('#') || next == QLatin1Char('~') || next == QLatin1Char('-')
                || next == QLatin1Char('!')) {
                step1.append(next);
                i += 2;
                continue;
            }
        }
        if (c == QLatin1Char('`')) {
            int run = 0;
            while (i + run < n && raw.at(i + run) == QLatin1Char('`')) {
                ++run;
            }
            int j = i + run;
            int close = -1;
            while (j < n) {
                if (raw.at(j) == QLatin1Char('`')) {
                    int r2 = 0;
                    while (j + r2 < n && raw.at(j + r2) == QLatin1Char('`')) {
                        ++r2;
                    }
                    if (r2 == run) {
                        close = j;
                        break;
                    }
                    j += r2;
                } else {
                    ++j;
                }
            }
            if (close >= 0) {
                QString code = raw.mid(i + run, close - (i + run));
                if (code.size() >= 2 && code.at(0) == QLatin1Char(' ')
                    && code.at(code.size() - 1) == QLatin1Char(' ')
                    && !code.trimmed().isEmpty()) {
                    code = code.mid(1, code.size() - 2);
                }
                step1.append(code);
                i = close + run;
                continue;
            }
            step1.append(raw.mid(i, run));
            i += run;
            continue;
        }
        step1.append(c);
        ++i;
    }
    // 2) 链接与图片：保留可见文本
    QString step2;
    step2.reserve(step1.size());
    i = 0;
    const int m = step1.size();
    while (i < m) {
        if (step1.at(i) == QLatin1Char('!') && i + 1 < m && step1.at(i + 1) == QLatin1Char('[')) {
            const int close = step1.indexOf(QLatin1Char(']'), i + 2);
            if (close > i + 1 && close + 1 < m && step1.at(close + 1) == QLatin1Char('(')) {
                const int closeParen = step1.indexOf(QLatin1Char(')'), close + 2);
                if (closeParen >= 0) {
                    step2.append(step1.mid(i + 2, close - (i + 2)));
                    i = closeParen + 1;
                    continue;
                }
            }
        }
        if (step1.at(i) == QLatin1Char('[')) {
            const int close = step1.indexOf(QLatin1Char(']'), i + 1);
            if (close > i && close + 1 < m && step1.at(close + 1) == QLatin1Char('(')) {
                const int closeParen = step1.indexOf(QLatin1Char(')'), close + 2);
                if (closeParen >= 0) {
                    step2.append(step1.mid(i + 1, close - (i + 1)));
                    i = closeParen + 1;
                    continue;
                }
            }
        }
        step2.append(step1.at(i));
        ++i;
    }
    // 3) 去强调/删除线标记（保留下划线连接的词内使用）
    QString step3;
    step3.reserve(step2.size());
    for (int k = 0; k < step2.size(); ++k) {
        const QChar c = step2.at(k);
        if (c == QLatin1Char('*') || c == QLatin1Char('~')) {
            continue;
        }
        if (c == QLatin1Char('_')) {
            const QChar prev = k > 0 ? step2.at(k - 1) : QChar();
            const QChar next = k + 1 < step2.size() ? step2.at(k + 1) : QChar();
            if (prev.isLetterOrNumber() && next.isLetterOrNumber()) {
                step3.append(c);
            }
            continue;
        }
        step3.append(c);
    }
    // 4) 折叠空白并去首尾
    QString result;
    result.reserve(step3.size());
    bool lastSpace = true;
    for (QChar c : step3) {
        if (c.isSpace()) {
            if (!lastSpace) {
                result.append(QLatin1Char(' '));
                lastSpace = true;
            }
        } else {
            result.append(c);
            lastSpace = false;
        }
    }
    while (result.endsWith(QLatin1Char(' '))) {
        result.chop(1);
    }
    return result;
}

/** 生成 GitHub 风格标题锚点：小写、空白转 `-`、仅保留字母数字（含中文）/`_`/`-`。 */
QString slugifyHeading(const QString& plain)
{
    QString out;
    out.reserve(plain.size());
    bool pendingDash = false;
    for (QChar c : plain) {
        if (c.isLetterOrNumber() || c == QLatin1Char('_')) {
            if (pendingDash && !out.isEmpty()) {
                out.append(QLatin1Char('-'));
            }
            pendingDash = false;
            out.append(c.toLower());
        } else if (c.isSpace() || c == QLatin1Char('-')) {
            if (!out.isEmpty()) {
                pendingDash = true;
            }
        }
    }
    if (out.isEmpty()) {
        out = QStringLiteral("section");
    }
    return out;
}

QString escapeTocLinkText(const QString& text)
{
    QString out;
    out.reserve(text.size() + 4);
    for (QChar c : text) {
        if (c == QLatin1Char('[') || c == QLatin1Char(']') || c == QLatin1Char('\\')) {
            out.append(QLatin1Char('\\'));
        }
        out.append(c);
    }
    return out;
}

/** 根据正文生成 `## 目录` 块（无标题时返回空串并置 found=false）。 */
QString buildTocMarkdown(const QString& body, bool* found)
{
    const LineTable table = buildLineTable(body);
    struct Entry {
        int level;
        QString text;
    };
    QVector<Entry> entries;
    int minLevel = 7;
    for (const TextLine& line : table.lines) {
        if (!line.isHeading || line.headingLevel < 1 || line.headingLevel > 3) {
            continue;
        }
        const QString plain = plainMarkdownInline(line.headingText);
        if (plain.isEmpty()) {
            continue;
        }
        entries.append({line.headingLevel, plain});
        minLevel = qMin(minLevel, line.headingLevel);
    }
    if (found) {
        *found = !entries.isEmpty();
    }
    if (entries.isEmpty()) {
        return QString();
    }
    QSet<QString> usedSlugs;
    QStringList out;
    out.append(QStringLiteral("## 目录"));
    out.append(QString());
    for (const Entry& e : entries) {
        const QString base = slugifyHeading(e.text);
        QString slug = base;
        int suffix = 1;
        while (usedSlugs.contains(slug)) {
            slug = base + QLatin1Char('-') + QString::number(suffix++);
        }
        usedSlugs.insert(slug);
        const int indent = (e.level - minLevel) * 2;
        out.append(QString(indent, QLatin1Char(' ')) + QStringLiteral("- [")
                   + escapeTocLinkText(e.text) + QStringLiteral("](#") + slug + QLatin1Char(')'));
    }
    return out.join(QLatin1Char('\n'));
}

/** 若文本开头是 YAML front matter，返回闭合行之后（含换行）的偏移；否则返回 0。 */
int frontMatterRestOffset(const QString& s)
{
    if (s.isEmpty()) {
        return 0;
    }
    const int firstNl = s.indexOf(QLatin1Char('\n'));
    const int firstEnd = firstNl < 0 ? s.size() : firstNl;
    if (s.mid(0, firstEnd).trimmed() != QLatin1String("---")) {
        return 0;
    }
    if (firstNl < 0) {
        return 0;
    }
    int pos = firstNl + 1;
    while (pos < s.size()) {
        const int nl = s.indexOf(QLatin1Char('\n'), pos);
        const int lineEnd = nl < 0 ? s.size() : nl;
        const QString t = s.mid(pos, lineEnd - pos).trimmed();
        if (t == QLatin1String("---") || t == QLatin1String("...")) {
            return nl < 0 ? s.size() : nl + 1;
        }
        if (nl < 0) {
            break;
        }
        pos = nl + 1;
    }
    return 0;
}

/** 跳过 front matter 后首个非空行是否为与 title 同名的一级标题。 */
bool startsWithSameH1(const QString& body, int scanStart, const QString& title)
{
    const QString wanted = title.trimmed();
    int pos = scanStart;
    while (pos < body.size()) {
        const int nl = body.indexOf(QLatin1Char('\n'), pos);
        const int lineEnd = nl < 0 ? body.size() : nl;
        if (!isBlankRange(body, pos, lineEnd)) {
            int level = 0;
            QString text;
            if (!parseAtxHeading(body, pos, lineEnd, &level, &text)) {
                return false;
            }
            return level == 1
                && plainMarkdownInline(text).trimmed().compare(wanted, Qt::CaseInsensitive) == 0;
        }
        if (nl < 0) {
            break;
        }
        pos = nl + 1;
    }
    return false;
}

/** 规范化标题：单行、折叠空白、去首尾；为空回退默认标题。 */
QString normalizeTitle(const QString& rawTitle, const QString& path)
{
    QString title = rawTitle;
    if (title.trimmed().isEmpty() && !path.trimmed().isEmpty()) {
        title = QFileInfo(path).completeBaseName();
    }
    title.replace(QLatin1Char('\n'), QLatin1Char(' '));
    title.replace(QLatin1Char('\r'), QLatin1Char(' '));
    title.replace(QLatin1Char('\t'), QLatin1Char(' '));
    title = title.simplified();
    if (title.isEmpty()) {
        title = QStringLiteral("未命名文档");
    }
    return title;
}

/** 计算 QString 区间 [start, end) 的 UTF-8 字节数（不分配中间字符串）。 */
int utf8Length(const QString& s, int start, int end)
{
    int total = 0;
    for (int i = start; i < end; ++i) {
        const QChar c = s.at(i);
        const ushort u = c.unicode();
        if (u < 0x80) {
            total += 1;
        } else if (u < 0x800) {
            total += 2;
        } else if (c.isHighSurrogate() && i + 1 < end && s.at(i + 1).isLowSurrogate()) {
            total += 4;
            ++i;
        } else {
            total += 3;
        }
    }
    return total;
}

/** 区间内首个有效 ATX 标题的纯文本（无则空）。 */
QString firstHeadingTitleInRange(const QVector<TextLine>& lines, int first, int last)
{
    for (int i = first; i <= last; ++i) {
        if (lines.at(i).isHeading) {
            const QString t = plainMarkdownInline(lines.at(i).headingText);
            if (!t.isEmpty()) {
                return t;
            }
        }
    }
    return QString();
}

bool isWindowsReservedName(const QString& name)
{
    const QString upper = name.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
    if (upper == QLatin1String("CON") || upper == QLatin1String("PRN")
        || upper == QLatin1String("AUX") || upper == QLatin1String("NUL")) {
        return true;
    }
    if (upper.size() == 4) {
        const QString head = upper.left(3);
        const QChar digit = upper.at(3);
        if ((head == QLatin1String("COM") || head == QLatin1String("LPT"))
            && digit >= QLatin1Char('1') && digit <= QLatin1Char('9')) {
            return true;
        }
    }
    return false;
}

bool isHighSurrogateAt(const QString& s, int index)
{
    return index >= 0 && index < s.size() && s.at(index).isHighSurrogate();
}

bool isLowSurrogateAt(const QString& s, int index)
{
    return index >= 0 && index < s.size() && s.at(index).isLowSurrogate();
}

/** 截断到 maxLength，避免把代理对从中间切开。 */
void truncateSafe(QString& s, int maxLength)
{
    if (maxLength <= 0) {
        s.clear();
        return;
    }
    if (s.size() <= maxLength) {
        return;
    }
    int cut = maxLength;
    if (isHighSurrogateAt(s, cut - 1) && isLowSurrogateAt(s, cut)) {
        --cut;
    }
    s.truncate(cut);
}

QString trimmedBaseName(const QString& base, int maxLength)
{
    QString cut = base;
    if (cut.size() > maxLength) {
        truncateSafe(cut, maxLength);
        while (cut.endsWith(QLatin1Char('-')) || cut.endsWith(QLatin1Char('.'))) {
            cut.chop(1);
        }
    }
    return cut;
}

/** 生成唯一分段文件名：prefix-NN[-标题].md，基名不超过 80 字符。 */
QString buildPartFileName(const QString& prefix, int number, int width, const QString& title,
                          QSet<QString>& usedNames)
{
    const QString num = QStringLiteral("%1").arg(number, width, 10, QLatin1Char('0'));
    const QString numPart = QStringLiteral("-") + num;
    QString pre = prefix;
    if (pre.size() + numPart.size() > kMaxFileNameBaseLength) {
        pre = trimmedBaseName(pre, qMax(0, kMaxFileNameBaseLength - numPart.size()));
    }
    QString base = pre + numPart;
    const QString titleSeg = title.isEmpty() ? QString() : sanitizeFileComponent(title, kMaxFileNameBaseLength);
    if (!titleSeg.isEmpty()) {
        const int avail = kMaxFileNameBaseLength - base.size() - 1;
        if (avail > 0) {
            const QString t = trimmedBaseName(titleSeg, avail);
            if (!t.isEmpty()) {
                base.append(QLatin1Char('-'));
                base.append(t);
            }
        }
    }
    QString candidate = base;
    int suffix = 2;
    while (usedNames.contains(candidate.toLower())) {
        const QString sfx = QStringLiteral("-") + QString::number(suffix++);
        candidate = trimmedBaseName(base, kMaxFileNameBaseLength - sfx.size()) + sfx;
    }
    usedNames.insert(candidate.toLower());
    return candidate + QStringLiteral(".md");
}

QString normalizedPathForCompare(const QString& path)
{
    const QFileInfo fi(path);
    if (fi.exists()) {
        const QString canonical = fi.canonicalFilePath();
        if (!canonical.isEmpty()) {
            return canonical;
        }
    }
    const QDir parentDir(fi.absolutePath());
    const QString canonicalDir = parentDir.canonicalPath();
    if (!canonicalDir.isEmpty()) {
        return QDir::cleanPath(canonicalDir + QLatin1Char('/') + fi.fileName());
    }
    return QDir::cleanPath(fi.absoluteFilePath());
}

} // namespace

MergeResult mergeMarkdownDocuments(const QVector<MergeDocumentInput>& inputs, const MergeOptions& options)
{
    MergeResult result;
    if (inputs.isEmpty()) {
        result.error = QStringLiteral("没有可合并的文档");
        return result;
    }
    if (options.separator == MergeSeparator::Custom) {
        QString custom = normalizeText(options.customSeparator);
        int a = 0;
        int b = custom.size();
        while (a < b && custom.at(a) == QLatin1Char('\n')) {
            ++a;
        }
        while (b > a && custom.at(b - 1) == QLatin1Char('\n')) {
            --b;
        }
        custom = custom.mid(a, b - a);
        if (custom.trimmed().isEmpty()) {
            result.error = QStringLiteral("自定义分隔符不能为空");
            return result;
        }
        result.warnings.clear();
    }

    qint64 totalChars = 0;
    for (const MergeDocumentInput& input : inputs) {
        totalChars += input.content.size();
    }
    if (totalChars > kMaxMergeChars) {
        result.error = QStringLiteral("合并内容过大（超过 64 MiB 上限）");
        return result;
    }

    QString separator;
    switch (options.separator) {
    case MergeSeparator::BlankLine:
        separator = QStringLiteral("\n\n");
        break;
    case MergeSeparator::HorizontalRule:
        separator = QStringLiteral("\n\n---\n\n");
        break;
    case MergeSeparator::Custom: {
        QString custom = normalizeText(options.customSeparator);
        int a = 0;
        int b = custom.size();
        while (a < b && custom.at(a) == QLatin1Char('\n')) {
            ++a;
        }
        while (b > a && custom.at(b - 1) == QLatin1Char('\n')) {
            --b;
        }
        custom = custom.mid(a, b - a);
        separator = QStringLiteral("\n\n") + custom + QStringLiteral("\n\n");
        break;
    }
    }

    struct PreparedDoc {
        QString title;
        QString body;
    };
    QVector<PreparedDoc> docs;
    docs.reserve(inputs.size());
    for (const MergeDocumentInput& input : inputs) {
        const QString title = normalizeTitle(input.title, input.path);
        if (input.content.contains(QChar(0))) {
            result.error = QStringLiteral("「%1」包含二进制内容，无法合并").arg(title);
            return result;
        }
        const QString normalized = normalizeText(input.content);
        const QString body = trimOuterBlankLines(normalized);
        if (body.isEmpty()) {
            result.warnings.append(QStringLiteral("已跳过空文档：%1").arg(title));
            continue;
        }
        docs.append({title, body});
    }
    if (docs.isEmpty()) {
        result.error = QStringLiteral("所有文档均为空，无法合并");
        return result;
    }

    QString joined;
    for (int i = 0; i < docs.size(); ++i) {
        PreparedDoc& doc = docs[i];
        const int restOffset = frontMatterRestOffset(doc.body);
        if (i > 0 && restOffset > 0) {
            result.warnings.append(
                QStringLiteral("第 %1 篇文档的 YAML front matter 将作为普通正文保留").arg(i + 1));
        }
        if (options.addSourceHeadings) {
            if (!startsWithSameH1(doc.body, restOffset, doc.title)) {
                const QString heading = QStringLiteral("# ") + doc.title + QStringLiteral("\n\n");
                if (restOffset > 0) {
                    const QString fm = doc.body.left(restOffset);
                    QString rest = doc.body.mid(restOffset);
                    while (rest.startsWith(QLatin1Char('\n'))) {
                        rest.remove(0, 1);
                    }
                    const QString gap = fm.endsWith(QLatin1Char('\n')) ? QStringLiteral("\n")
                                                                      : QStringLiteral("\n\n");
                    doc.body = fm + gap + heading + rest;
                } else {
                    doc.body = heading + doc.body;
                }
            }
        }
        if (i > 0) {
            joined.append(separator);
        }
        joined.append(doc.body);
    }

    QString toc;
    if (options.generateToc) {
        bool foundToc = false;
        toc = buildTocMarkdown(joined, &foundToc);
        if (!foundToc) {
            result.warnings.append(QStringLiteral("未找到可生成目录的标题（H1–H3）"));
        }
    }

    QString finalText;
    if (!toc.isEmpty()) {
        const int restOffset = frontMatterRestOffset(joined);
        if (restOffset > 0) {
            const QString fm = joined.left(restOffset);
            QString rest = joined.mid(restOffset);
            while (rest.startsWith(QLatin1Char('\n'))) {
                rest.remove(0, 1);
            }
            const QString gap = fm.endsWith(QLatin1Char('\n')) ? QStringLiteral("\n")
                                                              : QStringLiteral("\n\n");
            finalText = fm + gap + toc + QStringLiteral("\n\n") + rest;
        } else {
            finalText = toc + QStringLiteral("\n\n") + joined;
        }
    } else {
        finalText = joined;
    }
    while (finalText.endsWith(QLatin1Char('\n'))) {
        finalText.chop(1);
    }
    finalText.append(QLatin1Char('\n'));
    result.ok = true;
    result.content = finalText;
    result.error.clear();
    return result;
}

MergeResult mergeMarkdownFiles(const QStringList& paths, const MergeOptions& options)
{
    if (paths.isEmpty()) {
        return mergeMarkdownDocuments(QVector<MergeDocumentInput>(), options);
    }
    QVector<MergeDocumentInput> inputs;
    inputs.reserve(paths.size());
    for (const QString& path : paths) {
        const QFileInfo fi(path);
        if (!fi.exists()) {
            MergeResult result;
            result.error = QStringLiteral("文件不存在：%1").arg(path);
            return result;
        }
        if (fi.isDir()) {
            MergeResult result;
            result.error = QStringLiteral("不是文件：%1").arg(path);
            return result;
        }
        const LoadResult loaded = loadTextFile(path);
        if (!loaded.ok) {
            MergeResult result;
            result.error = QStringLiteral("无法读取「%1」：%2").arg(fi.fileName(), loaded.error);
            return result;
        }
        if (loaded.binary) {
            MergeResult result;
            result.error = QStringLiteral("「%1」包含二进制内容，无法合并").arg(fi.fileName());
            return result;
        }
        MergeDocumentInput input;
        input.path = fi.absoluteFilePath();
        input.title = fi.completeBaseName();
        input.content = loaded.data.text;
        inputs.append(input);
    }
    return mergeMarkdownDocuments(inputs, options);
}

SplitPlan splitMarkdownDocument(const QString& markdown, const SplitOptions& options)
{
    SplitPlan plan;
    if (options.mode == SplitMode::ByHeadingLevel) {
        if (options.headingLevel < 1 || options.headingLevel > 6) {
            plan.error = QStringLiteral("标题级别必须在 1-6 之间");
            return plan;
        }
    } else if (options.mode == SplitMode::ByLineCount) {
        if (options.linesPerFile < 1) {
            plan.error = QStringLiteral("每个文件的行数必须大于等于 1");
            return plan;
        }
    } else if (options.mode == SplitMode::ByMaxBytes) {
        if (options.maxBytes < 1024) {
            plan.error = QStringLiteral("每个文件的最大大小不能小于 1 KB（1024 字节）");
            return plan;
        }
    } else {
        plan.error = QStringLiteral("未知的拆分方式");
        return plan;
    }

    const QString normalized = normalizeText(markdown);
    bool hasNonSpace = false;
    for (QChar c : normalized) {
        if (!c.isSpace()) {
            hasNonSpace = true;
            break;
        }
    }
    if (normalized.isEmpty() || !hasNonSpace) {
        plan.error = QStringLiteral("文档内容为空，无法拆分");
        return plan;
    }
    const LineTable table = buildLineTable(normalized);
    const QVector<TextLine>& lines = table.lines;
    const int lineCount = lines.size();
    if (lineCount == 0) {
        plan.error = QStringLiteral("文档内容为空，无法拆分");
        return plan;
    }

    struct PendingPart {
        int firstLine = 0;
        int lastLine = 0;
        int number = 0;
        QString title;
        bool hasTitle = false;
        bool stripHeading = false;
        int headingLine = -1;
    };
    QVector<PendingPart> pending;
    QStringList warnings;
    auto addWarning = [&warnings](const QString& w) {
        if (!w.isEmpty()) {
            warnings.append(w);
        }
    };

    if (options.mode == SplitMode::ByHeadingLevel) {
        QVector<int> headingIndices;
        for (int i = 0; i < lineCount; ++i) {
            if (lines.at(i).isHeading && lines.at(i).headingLevel == options.headingLevel) {
                headingIndices.append(i);
            }
        }
        if (headingIndices.isEmpty()) {
            addWarning(QStringLiteral("未找到 H%1 标题，已保留为单个文件").arg(options.headingLevel));
            int anyHeading = -1;
            for (int i = 0; i < lineCount; ++i) {
                if (lines.at(i).isHeading) {
                    anyHeading = i;
                    break;
                }
            }
            PendingPart p;
            p.firstLine = 0;
            p.lastLine = lineCount - 1;
            p.number = 1;
            if (anyHeading >= 0) {
                p.title = plainMarkdownInline(lines.at(anyHeading).headingText);
                p.hasTitle = !p.title.isEmpty();
            }
            pending.append(p);
        } else {
            const int firstHeading = headingIndices.first();
            bool meaningfulPreamble = false;
            for (int i = 0; i < firstHeading; ++i) {
                if (lines.at(i).inFrontMatter) {
                    continue;
                }
                if (!isBlankRange(normalized, lines.at(i).start, lines.at(i).lineEnd)) {
                    meaningfulPreamble = true;
                    break;
                }
            }
            const bool separatePreamble = options.keepPreambleSeparate && firstHeading > 0 && meaningfulPreamble;
            int firstHeadingPartStart = firstHeading;
            if (!options.keepPreambleSeparate) {
                firstHeadingPartStart = 0;
            } else if (firstHeading > 0 && !meaningfulPreamble) {
                // 只有 front matter / 空行时并入首个标题段，保证 front matter 位于文件开头
                firstHeadingPartStart = 0;
            }
            if (separatePreamble) {
                PendingPart pre;
                pre.firstLine = 0;
                pre.lastLine = firstHeading - 1;
                pre.number = 0;
                pre.title = QStringLiteral("前言");
                pre.hasTitle = true;
                pending.append(pre);
            }
            int nextNumber = 1;
            for (int k = 0; k < headingIndices.size(); ++k) {
                const int h = headingIndices.at(k);
                const int startLine = (k == 0) ? firstHeadingPartStart : h;
                const int endLine = (k + 1 < headingIndices.size()) ? headingIndices.at(k + 1) - 1 : lineCount - 1;
                PendingPart p;
                p.firstLine = startLine;
                p.lastLine = endLine;
                p.number = nextNumber++;
                p.title = plainMarkdownInline(lines.at(h).headingText);
                p.hasTitle = !p.title.isEmpty();
                if (!options.headingIncludedInPart) {
                    p.stripHeading = true;
                    p.headingLine = h;
                }
                pending.append(p);
            }
        }
    } else if (options.mode == SplitMode::ByLineCount) {
        int s = 0;
        int number = 1;
        while (s < lineCount) {
            int e = qMin(s + options.linesPerFile - 1, lineCount - 1);
            while (e < lineCount - 1 && !canCutAfterLine(lines, e)) {
                ++e;
            }
            PendingPart p;
            p.firstLine = s;
            p.lastLine = e;
            p.number = number++;
            p.title = firstHeadingTitleInRange(lines, s, e);
            p.hasTitle = !p.title.isEmpty();
            pending.append(p);
            s = e + 1;
        }
    } else {
        int s = 0;
        int number = 1;
        while (s < lineCount) {
            int e = s;
            int total = 0;
            while (e < lineCount) {
                const int lb = utf8Length(normalized, lines.at(e).start, lines.at(e).next);
                if (e > s && total + lb > options.maxBytes && canCutAfterLine(lines, e - 1)) {
                    break;
                }
                total += lb;
                ++e;
                if (total >= options.maxBytes && canCutAfterLine(lines, e - 1)) {
                    break;
                }
            }
            if (e <= s) {
                ++e;
            }
            PendingPart p;
            p.firstLine = s;
            p.lastLine = e - 1;
            p.number = number++;
            p.title = firstHeadingTitleInRange(lines, s, e - 1);
            p.hasTitle = !p.title.isEmpty();
            pending.append(p);
            s = e;
        }
    }

    struct FinalPart {
        PendingPart pending;
        QString content;
        int startLine;
        int endLine;
    };
    QVector<FinalPart> finalParts;
    for (const PendingPart& p : pending) {
        if (p.firstLine < 0 || p.lastLine >= lineCount || p.firstLine > p.lastLine) {
            continue;
        }
        QString content;
        if (p.stripHeading && p.headingLine >= p.firstLine && p.headingLine <= p.lastLine) {
            const int h = p.headingLine;
            const QString before = normalized.mid(lines.at(p.firstLine).start,
                                                  lines.at(h).start - lines.at(p.firstLine).start);
            const QString after = normalized.mid(lines.at(h).next,
                                                 lines.at(p.lastLine).next - lines.at(h).next);
            content = before + after;
        } else {
            content = normalized.mid(lines.at(p.firstLine).start,
                                     lines.at(p.lastLine).next - lines.at(p.firstLine).start);
        }
        if (p.stripHeading && content.trimmed().isEmpty()) {
            addWarning(QStringLiteral("已跳过无正文的标题分段：%1")
                           .arg(p.hasTitle ? p.title : QStringLiteral("未命名")));
            continue;
        }
        finalParts.append({p, content, p.firstLine + 1, p.lastLine + 1});
    }
    if (finalParts.isEmpty()) {
        plan.error = QStringLiteral("未生成任何分段");
        return plan;
    }

    // 跳过空段后重新连续编号（前言保留 0）
    int nextSequence = 1;
    for (FinalPart& fp : finalParts) {
        if (fp.pending.number != 0) {
            fp.pending.number = nextSequence++;
        }
    }
    int maxNumber = 1;
    for (const FinalPart& fp : finalParts) {
        maxNumber = qMax(maxNumber, fp.pending.number);
    }
    const int width = qMax(2, QString::number(maxNumber).size());
    QString prefixRaw = options.fileNamePrefix;
    if (prefixRaw.trimmed().isEmpty()) {
        prefixRaw = QStringLiteral("part");
    }
    QString prefix = sanitizeFileComponent(prefixRaw, kMaxFileNameBaseLength);
    if (prefix.isEmpty()) {
        prefix = QStringLiteral("part");
    }
    QSet<QString> usedNames;
    for (const FinalPart& fp : finalParts) {
        SplitPart part;
        part.startLine = fp.startLine;
        part.endLine = fp.endLine;
        part.content = fp.content;
        part.bytes = fp.content.toUtf8().size();
        part.suggestedTitle = fp.pending.hasTitle ? fp.pending.title : QString();
        part.fileName = buildPartFileName(prefix, fp.pending.number, width,
                                          options.useHeadingAsFilename ? part.suggestedTitle : QString(),
                                          usedNames);
        plan.parts.append(part);
    }
    plan.ok = true;
    plan.warning = warnings.join(QStringLiteral("；"));
    plan.error.clear();
    return plan;
}

QString sanitizeFileComponent(const QString& raw, int maxLength)
{
    if (maxLength <= 0) {
        return QString();
    }
    QString out;
    out.reserve(raw.size());
    bool lastDash = false;
    for (QChar c : raw) {
        const ushort u = c.unicode();
        const bool bad = u < 0x20 || u == 0x7F || c == QLatin1Char('<') || c == QLatin1Char('>')
            || c == QLatin1Char(':') || c == QLatin1Char('"') || c == QLatin1Char('/')
            || c == QLatin1Char('\\') || c == QLatin1Char('|') || c == QLatin1Char('?')
            || c == QLatin1Char('*');
        if (bad || c.isSpace()) {
            if (!out.isEmpty() && !lastDash) {
                out.append(QLatin1Char('-'));
                lastDash = true;
            }
            continue;
        }
        if (c == QLatin1Char('-')) {
            if (!out.isEmpty() && !lastDash) {
                out.append(QLatin1Char('-'));
                lastDash = true;
            }
            continue;
        }
        out.append(c);
        lastDash = false;
    }
    while (out.startsWith(QLatin1Char('-')) || out.startsWith(QLatin1Char('.'))) {
        out.remove(0, 1);
    }
    while (out.endsWith(QLatin1Char('-')) || out.endsWith(QLatin1Char('.'))) {
        out.chop(1);
    }
    if (out.size() > maxLength) {
        truncateSafe(out, maxLength);
        while (out.endsWith(QLatin1Char('-')) || out.endsWith(QLatin1Char('.'))) {
            out.chop(1);
        }
    }
    if (isWindowsReservedName(out)) {
        out.prepend(QLatin1Char('_'));
        if (out.size() > maxLength) {
            truncateSafe(out, maxLength);
        }
    }
    return out;
}

bool writeTextFileAtomic(const QString& path, const QString& text, QString* error)
{
    if (path.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("输出路径为空");
        }
        return false;
    }
    const QByteArray bytes = text.toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入文件「%1」：%2")
                         .arg(QFileInfo(path).fileName(), file.errorString());
        }
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        if (error) {
            *error = QStringLiteral("写入失败「%1」：%2")
                         .arg(QFileInfo(path).fileName(), file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("提交写入失败「%1」：%2")
                         .arg(QFileInfo(path).fileName(), file.errorString());
        }
        return false;
    }
    return true;
}

bool pathsReferToSameFile(const QString& a, const QString& b)
{
    if (a.trimmed().isEmpty() || b.trimmed().isEmpty()) {
        return false;
    }
    const QString pa = normalizedPathForCompare(a);
    const QString pb = normalizedPathForCompare(b);
#ifdef Q_OS_WIN
    return pa.compare(pb, Qt::CaseInsensitive) == 0;
#else
    return pa == pb;
#endif
}

} // namespace qingmo
