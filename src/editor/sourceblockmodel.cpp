// QingMo - IR（即时渲染）顶层源块分区模型实现
#include "editor/sourceblockmodel.h"

#include <QChar>
#include <QStringList>
#include <QStringView>

namespace qingmo {

namespace {

/** 单行物理位置信息（偏移均为 QString UTF-16 码元）。 */
struct LineInfo {
    int start = 0;        ///< 物理行起点（含行首 BOM，若有）
    int contentStart = 0; ///< 逻辑内容起点（首行跳过 BOM）
    int contentEnd = 0;   ///< 内容末尾（不含换行符）
    int fullEnd = 0;      ///< 含行尾换行符后的下一行起点
};

/** 围栏开启信息。 */
struct FenceInfo {
    bool valid = false;
    QChar ch;
    int length = 0;
};

/** 计算前导空白列数（Tab 按 4 列制表位展开）与首个非空白字符下标。 */
void leadingIndentInfo(QStringView view, int* columnsOut, int* indexOut)
{
    int columns = 0;
    int index = 0;
    const int n = static_cast<int>(view.size());
    while (index < n) {
        const QChar c = view.at(index);
        if (c == QLatin1Char(' ')) {
            ++columns;
            ++index;
        } else if (c == QLatin1Char('\t')) {
            columns += 4 - (columns % 4);
            ++index;
        } else {
            break;
        }
    }
    *columnsOut = columns;
    *indexOut = index;
}

/** 是否所有字符均为空格/Tab 或为空。 */
bool isBlankView(QStringView view)
{
    const int n = static_cast<int>(view.size());
    for (int i = 0; i < n; ++i) {
        const QChar c = view.at(i);
        if (c != QLatin1Char(' ') && c != QLatin1Char('\t')) {
            return false;
        }
    }
    return true;
}

bool isAsciiSpaceOrTab(QChar c)
{
    return c == QLatin1Char(' ') || c == QLatin1Char('\t');
}

/** 去掉行尾空格/Tab 后的长度。 */
int trimmedRightEnd(QStringView view)
{
    int end = static_cast<int>(view.size());
    while (end > 0 && isAsciiSpaceOrTab(view.at(end - 1))) {
        --end;
    }
    return end;
}

/** 去除首尾 Unicode 空白，返回视图切片。 */
QStringView trimmedView(QStringView view)
{
    int start = 0;
    int end = static_cast<int>(view.size());
    while (start < end && view.at(start).isSpace()) {
        ++start;
    }
    while (end > start && view.at(end - 1).isSpace()) {
        --end;
    }
    return view.mid(start, end - start);
}

/** 与 ASCII 字面量逐字符比较（长度必须一致）。 */
bool viewEqualsAscii(QStringView view, const char* ascii, int length)
{
    if (static_cast<int>(view.size()) != length) {
        return false;
    }
    for (int i = 0; i < length; ++i) {
        if (view.at(i).unicode() != static_cast<ushort>(static_cast<unsigned char>(ascii[i]))) {
            return false;
        }
    }
    return true;
}

/**
 * 顶层源块解析器：单次 O(n) 行扫描。
 *
 * 优先级（与 CommonMark 简化一致、避免歧义）：
 * front matter（仅首行）→ 缩进代码（Other）→ 围栏 → 数学块 → ATX 标题 → 分隔线 →
 * 引用 → 列表 → GFM 表格 → HTML 块 → 脚注定义 → 链接引用定义 → 段落/Setext 标题。
 */
class Parser
{
public:
    explicit Parser(const QString& markdown)
        : md_(markdown)
        , view_(markdown)
    {
        buildLines();
    }

    BlockParseResult run();

private:
    const QString& md_;
    QStringView view_;
    QVector<LineInfo> lines_;
    QVector<SourceBlock> blocks_;

    void buildLines();
    QStringView lineView(int index) const;
    bool isBlankAt(int index) const;
    SourceBlock makeBlock(SourceBlockKind kind, int startLine, int endLine) const;

    bool isFrontMatterStart() const;
    int findFrontMatterClose() const;

    int consumeIndentedCode(int i) const;

    bool matchFenceOpen(QStringView view, FenceInfo* out) const;
    bool isClosingFence(QStringView view, QChar ch, int minLength) const;
    int consumeFence(int i, const FenceInfo& info) const;

    bool isMathBlockStart(QStringView view) const;
    int findDoubleDollarInLine(QStringView view, int from) const;
    int consumeMathBlock(int i) const;

    bool matchAtxHeading(QStringView view) const;
    bool isSetextUnderline(QStringView view) const;
    bool isThematicBreak(QStringView view) const;

    bool isBlockQuoteLine(QStringView view) const;
    bool quoteLineAllowsLazy(QStringView view) const;
    bool isParagraphInterruptAt(int lineIndex) const;
    int consumeBlockQuote(int i) const;

    bool matchListMarker(QStringView view, bool allowIndented) const;
    int consumeList(int i) const;

    bool isTableBlockInterrupt(QStringView view) const;
    bool parseTableRowView(QStringView line, bool requirePipe,
                           QVector<QStringView>* cells) const;
    bool parseTableAlignmentRowView(const QVector<QStringView>& cells) const;
    bool matchTableAt(int i, int* endLineOut) const;

    bool isHtmlBlockStart(QStringView view) const;
    int consumeHtmlBlock(int i) const;

    bool isValidFootnoteLabelChar(QChar c) const;
    bool isValidFootnoteLabelView(QStringView label) const;
    bool matchFootnoteDefinition(QStringView view) const;
    bool isFootnoteContinuationLine(QStringView view) const;
    int consumeFootnoteDefinition(int i) const;

    bool matchLinkRefDefinition(QStringView view) const;
    int consumeLinkRefDefinition(int i) const;

    void consumeParagraphOrSetext(int i, int* endLineOut, SourceBlockKind* kindOut) const;
};

void Parser::buildLines()
{
    lines_.clear();
    const int n = md_.size();
    int pos = 0;
    bool firstLine = true;
    while (pos < n) {
        LineInfo info;
        info.start = pos;
        info.contentStart = pos;
        if (firstLine && md_.at(0) == QChar(0xFEFF)) {
            // 文件开头 BOM 归入首个间隔，不进入任何块，替换首块时不会误删。
            info.contentStart = 1;
        }
        int contentEnd = pos;
        while (contentEnd < n) {
            const QChar c = md_.at(contentEnd);
            if (c == QLatin1Char('\n') || c == QLatin1Char('\r')) {
                break;
            }
            ++contentEnd;
        }
        info.contentEnd = contentEnd;
        int fullEnd = contentEnd;
        if (fullEnd < n) {
            if (md_.at(fullEnd) == QLatin1Char('\r') && fullEnd + 1 < n
                && md_.at(fullEnd + 1) == QLatin1Char('\n')) {
                fullEnd += 2;
            } else {
                fullEnd += 1;
            }
        }
        info.fullEnd = fullEnd;
        lines_.append(info);
        firstLine = false;
        pos = fullEnd;
    }
}

QStringView Parser::lineView(int index) const
{
    const LineInfo& line = lines_.at(index);
    return view_.mid(line.contentStart, line.contentEnd - line.contentStart);
}

bool Parser::isBlankAt(int index) const
{
    return isBlankView(lineView(index));
}

SourceBlock Parser::makeBlock(SourceBlockKind kind, int startLine, int endLine) const
{
    SourceBlock block;
    block.index = blocks_.size();
    block.kind = kind;
    block.startLine = startLine;
    block.endLine = endLine;
    block.startOffset = lines_.at(startLine).contentStart;
    block.endOffset = lines_.at(endLine).contentEnd;
    return block;
}

bool Parser::isFrontMatterStart() const
{
    if (lines_.isEmpty()) {
        return false;
    }
    // 起始分隔行必须位于文件首行（BOM 已跳过），列 0 的 "---"，允许行尾空白。
    const QStringView first = lineView(0);
    return trimmedRightEnd(first) == 3 && viewEqualsAscii(first.left(3), "---", 3);
}

int Parser::findFrontMatterClose() const
{
    for (int j = 1; j < static_cast<int>(lines_.size()); ++j) {
        // 闭合分隔行与起始行一致：必须位于列 0，仅允许行尾空白。
        const QStringView line = lineView(j);
        if (trimmedRightEnd(line) != 3) {
            continue;
        }
        const QStringView head = line.left(3);
        if (viewEqualsAscii(head, "---", 3) || viewEqualsAscii(head, "...", 3)) {
            return j;
        }
    }
    return -1;
}

int Parser::consumeIndentedCode(int i) const
{
    int last = i;
    int k = i + 1;
    const int lineCount = static_cast<int>(lines_.size());
    while (k < lineCount) {
        if (isBlankAt(k)) {
            int next = k;
            while (next < lineCount && isBlankAt(next)) {
                ++next;
            }
            if (next >= lineCount) {
                break;
            }
            int cols = 0;
            int idx = 0;
            leadingIndentInfo(lineView(next), &cols, &idx);
            if (cols >= 4) {
                last = next;
                k = next + 1;
                continue;
            }
            break;
        }
        int cols = 0;
        int idx = 0;
        leadingIndentInfo(lineView(k), &cols, &idx);
        if (cols >= 4) {
            last = k;
            ++k;
            continue;
        }
        break;
    }
    return last;
}

bool Parser::matchFenceOpen(QStringView view, FenceInfo* out) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    if (idx >= n) {
        return false;
    }
    const QChar c = view.at(idx);
    if (c != QLatin1Char('`') && c != QLatin1Char('~')) {
        return false;
    }
    int p = idx;
    int run = 0;
    while (p < n && view.at(p) == c) {
        ++run;
        ++p;
    }
    if (run < 3) {
        return false;
    }
    if (c == QLatin1Char('`')) {
        // CommonMark：反引号围栏的信息串不得再包含反引号。
        for (int q = p; q < n; ++q) {
            if (view.at(q) == QLatin1Char('`')) {
                return false;
            }
        }
    }
    out->valid = true;
    out->ch = c;
    out->length = run;
    return true;
}

bool Parser::isClosingFence(QStringView view, QChar ch, int minLength) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    int p = idx;
    int run = 0;
    while (p < n && view.at(p) == ch) {
        ++run;
        ++p;
    }
    if (run < minLength) {
        return false;
    }
    for (int q = p; q < n; ++q) {
        if (!isAsciiSpaceOrTab(view.at(q))) {
            return false;
        }
    }
    return true;
}

int Parser::consumeFence(int i, const FenceInfo& info) const
{
    const int lineCount = static_cast<int>(lines_.size());
    for (int k = i + 1; k < lineCount; ++k) {
        if (isClosingFence(lineView(k), info.ch, info.length)) {
            return k;
        }
    }
    // 未闭合围栏延伸至文末；尾部空行归入块外间隔，保证末行非空。
    int end = lineCount - 1;
    while (end > i && isBlankAt(end)) {
        --end;
    }
    return end;
}

bool Parser::isMathBlockStart(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    return idx + 1 < n && view.at(idx) == QLatin1Char('$')
           && view.at(idx + 1) == QLatin1Char('$');
}

int Parser::findDoubleDollarInLine(QStringView view, int from) const
{
    const int n = static_cast<int>(view.size());
    for (int p = from; p + 1 < n; ++p) {
        if (view.at(p) == QLatin1Char('\\')) {
            ++p;
            continue;
        }
        if (view.at(p) == QLatin1Char('$') && view.at(p + 1) == QLatin1Char('$')) {
            return p;
        }
    }
    return -1;
}

int Parser::consumeMathBlock(int i) const
{
    const QStringView first = lineView(i);
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(first, &cols, &idx);
    if (findDoubleDollarInLine(first, idx + 2) >= 0) {
        return i; // 单行 $$...$$
    }
    const int lineCount = static_cast<int>(lines_.size());
    for (int k = i + 1; k < lineCount; ++k) {
        const QStringView line = lineView(k);
        int lcols = 0;
        int lidx = 0;
        leadingIndentInfo(line, &lcols, &lidx);
        if (lcols > 3) {
            continue;
        }
        const int end = trimmedRightEnd(line);
        if (end - lidx >= 2 && line.at(end - 2) == QLatin1Char('$')
            && line.at(end - 1) == QLatin1Char('$')) {
            return k;
        }
    }
    int end = lineCount - 1;
    while (end > i && isBlankAt(end)) {
        --end;
    }
    return end;
}

bool Parser::matchAtxHeading(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    int p = idx;
    int hashes = 0;
    while (p < n && view.at(p) == QLatin1Char('#')) {
        ++hashes;
        ++p;
    }
    if (hashes < 1 || hashes > 6) {
        return false;
    }
    if (p < n && !isAsciiSpaceOrTab(view.at(p))) {
        return false;
    }
    return true;
}

bool Parser::isSetextUnderline(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    if (idx >= n) {
        return false;
    }
    const QChar marker = view.at(idx);
    if (marker != QLatin1Char('=') && marker != QLatin1Char('-')) {
        return false;
    }
    int p = idx;
    while (p < n && view.at(p) == marker) {
        ++p;
    }
    for (int q = p; q < n; ++q) {
        if (!isAsciiSpaceOrTab(view.at(q))) {
            return false;
        }
    }
    return true;
}

bool Parser::isThematicBreak(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    QChar marker;
    int count = 0;
    for (int p = idx; p < n; ++p) {
        const QChar c = view.at(p);
        if (isAsciiSpaceOrTab(c)) {
            continue;
        }
        if (c != QLatin1Char('-') && c != QLatin1Char('*') && c != QLatin1Char('_')) {
            return false;
        }
        if (marker.isNull()) {
            marker = c;
        } else if (c != marker) {
            return false;
        }
        ++count;
    }
    return count >= 3;
}

bool Parser::isBlockQuoteLine(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    return idx < static_cast<int>(view.size()) && view.at(idx) == QLatin1Char('>');
}

bool Parser::quoteLineAllowsLazy(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3 || idx >= static_cast<int>(view.size())
        || view.at(idx) != QLatin1Char('>')) {
        return false;
    }
    int p = idx + 1;
    if (p < static_cast<int>(view.size()) && isAsciiSpaceOrTab(view.at(p))) {
        ++p;
    }
    const QStringView content = view.mid(p);
    if (isBlankView(content)) {
        return false;
    }
    FenceInfo fence;
    if (matchFenceOpen(content, &fence)) {
        return false;
    }
    if (isMathBlockStart(content)) {
        return false;
    }
    if (matchAtxHeading(content)) {
        return false;
    }
    if (isThematicBreak(content)) {
        return false;
    }
    if (matchListMarker(content, false)) {
        return false;
    }
    if (isHtmlBlockStart(content)) {
        return false;
    }
    return true;
}

bool Parser::isParagraphInterruptAt(int lineIndex) const
{
    if (lineIndex < 0 || lineIndex >= static_cast<int>(lines_.size())) {
        return true;
    }
    if (isBlankAt(lineIndex)) {
        return true;
    }
    const QStringView view = lineView(lineIndex);
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols >= 4) {
        // CommonMark：缩进代码块不能打断段落，视为段落续行。
        return false;
    }
    FenceInfo fence;
    if (matchFenceOpen(view, &fence)) {
        return true;
    }
    if (isMathBlockStart(view)) {
        return true;
    }
    if (matchAtxHeading(view)) {
        return true;
    }
    if (isThematicBreak(view)) {
        return true;
    }
    if (isBlockQuoteLine(view)) {
        return true;
    }
    if (matchListMarker(view, false)) {
        return true;
    }
    if (isHtmlBlockStart(view)) {
        return true;
    }
    if (matchFootnoteDefinition(view)) {
        return true;
    }
    if (matchLinkRefDefinition(view)) {
        return true;
    }
    return false;
}

int Parser::consumeBlockQuote(int i) const
{
    int last = i;
    bool canLazy = quoteLineAllowsLazy(lineView(i));
    int k = i + 1;
    const int lineCount = static_cast<int>(lines_.size());
    while (k < lineCount) {
        if (isBlankAt(k)) {
            break;
        }
        const QStringView view = lineView(k);
        if (isBlockQuoteLine(view)) {
            last = k;
            canLazy = quoteLineAllowsLazy(view);
            ++k;
            continue;
        }
        if (!canLazy) {
            break;
        }
        if (isParagraphInterruptAt(k)) {
            break;
        }
        int tableEnd = -1;
        if (matchTableAt(k, &tableEnd)) {
            break;
        }
        last = k;
        canLazy = true;
        ++k;
    }
    return last;
}

bool Parser::matchListMarker(QStringView view, bool allowIndented) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (!allowIndented && cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    if (idx >= n) {
        return false;
    }
    const QChar c = view.at(idx);
    if (c == QLatin1Char('-') || c == QLatin1Char('+') || c == QLatin1Char('*')) {
        return idx + 1 >= n || isAsciiSpaceOrTab(view.at(idx + 1));
    }
    int p = idx;
    int digits = 0;
    while (p < n) {
        const ushort u = view.at(p).unicode();
        if (u < '0' || u > '9') {
            break;
        }
        ++p;
        ++digits;
    }
    if (digits == 0 || digits > 9 || p >= n) {
        return false;
    }
    const QChar delim = view.at(p);
    if (delim != QLatin1Char('.') && delim != QLatin1Char(')')) {
        return false;
    }
    ++p;
    return p >= n || isAsciiSpaceOrTab(view.at(p));
}

int Parser::consumeList(int i) const
{
    int last = i;
    int k = i + 1;
    const int lineCount = static_cast<int>(lines_.size());
    while (k < lineCount) {
        if (isBlankAt(k)) {
            int next = k;
            while (next < lineCount && isBlankAt(next)) {
                ++next;
            }
            if (next >= lineCount) {
                break;
            }
            const QStringView nextView = lineView(next);
            int cols = 0;
            int idx = 0;
            leadingIndentInfo(nextView, &cols, &idx);
            const bool isItem = matchListMarker(nextView, true)
                                && !(cols <= 3 && isThematicBreak(nextView));
            // 松列表：空行之后仍为列表项或缩进续行时，整组延续并保留内部空行。
            const bool indentedContinuation = cols >= 1;
            if (isItem || indentedContinuation) {
                last = next;
                k = next + 1;
                continue;
            }
            break;
        }
        const QStringView view = lineView(k);
        int cols = 0;
        int idx = 0;
        leadingIndentInfo(view, &cols, &idx);
        if (cols <= 3 && isThematicBreak(view)) {
            break;
        }
        if (matchListMarker(view, true)) {
            last = k;
            ++k;
            continue;
        }
        if (cols >= 1) {
            last = k;
            ++k;
            continue;
        }
        break;
    }
    return last;
}

bool Parser::isTableBlockInterrupt(QStringView view) const
{
    const int n = static_cast<int>(view.size());
    int i = 0;
    while (i < n && view.at(i) == QLatin1Char(' ')) {
        ++i;
    }
    if (i >= n) {
        return true;
    }
    if (i >= 4 || view.at(i) == QLatin1Char('\t')) {
        return true;
    }
    const QStringView rest = view.mid(i);
    if (rest.at(0) == QLatin1Char('>')) {
        return true;
    }
    const QChar first = rest.at(0);
    if (first == QLatin1Char('-') || first == QLatin1Char('*') || first == QLatin1Char('_')) {
        int count = 0;
        bool onlyMarker = true;
        const int rn = static_cast<int>(rest.size());
        for (int p = 0; p < rn; ++p) {
            const QChar c = rest.at(p);
            if (c == first) {
                ++count;
            } else if (!c.isSpace()) {
                onlyMarker = false;
                break;
            }
        }
        if (onlyMarker && count >= 3) {
            return true;
        }
    }
    const int rn = static_cast<int>(rest.size());
    if ((rest.at(0) == QLatin1Char('-') || rest.at(0) == QLatin1Char('+')
         || rest.at(0) == QLatin1Char('*'))
        && (rn == 1 || rest.at(1).isSpace())) {
        return true;
    }
    int digits = 0;
    while (digits < rn && rest.at(digits).isDigit()) {
        ++digits;
    }
    if (digits > 0 && digits <= 9 && digits < rn
        && (rest.at(digits) == QLatin1Char('.') || rest.at(digits) == QLatin1Char(')'))
        && (digits + 1 == rn || rest.at(digits + 1).isSpace())) {
        return true;
    }
    return false;
}

bool Parser::parseTableRowView(QStringView line, bool requirePipe,
                               QVector<QStringView>* cells) const
{
    const int n = static_cast<int>(line.size());
    int p = 0;
    while (p < n && line.at(p) == QLatin1Char(' ')) {
        ++p;
    }
    if (p >= n || line.at(p) == QLatin1Char('\t') || p > 3) {
        return false;
    }
    int contentEnd = n;
    while (contentEnd > p && line.at(contentEnd - 1).isSpace()) {
        --contentEnd;
    }
    if (contentEnd <= p) {
        return false;
    }
    const bool leadingPipe = line.at(p) == QLatin1Char('|');
    const int scanStart = leadingPipe ? p + 1 : p;
    QVector<int> pipes;
    {
        int pos = scanStart;
        while (pos < contentEnd) {
            const QChar ch = line.at(pos);
            if (ch == QLatin1Char('\\')) {
                // 反斜杠转义其后字符（\| 不拆列，\\| 中竖线仍为分隔符）。
                pos += 2;
                continue;
            }
            if (ch == QLatin1Char('`')) {
                int run = 0;
                while (pos + run < contentEnd && line.at(pos + run) == QLatin1Char('`')) {
                    ++run;
                }
                int j = pos + run;
                int close = -1;
                while (j < contentEnd) {
                    if (line.at(j) == QLatin1Char('`')) {
                        int otherRun = 0;
                        while (j + otherRun < contentEnd
                               && line.at(j + otherRun) == QLatin1Char('`')) {
                            ++otherRun;
                        }
                        if (otherRun == run) {
                            close = j;
                            break;
                        }
                        j += otherRun;
                    } else {
                        ++j;
                    }
                }
                if (close >= 0) {
                    pos = close + run;
                    continue;
                }
                pos += run;
                continue;
            }
            if (ch == QLatin1Char('|')) {
                pipes.append(pos);
            }
            ++pos;
        }
    }
    bool trailingPipe = false;
    if (!pipes.isEmpty() && pipes.last() == contentEnd - 1) {
        trailingPipe = true;
        pipes.removeLast();
    } else if (leadingPipe && contentEnd - 1 == p) {
        return false;
    }
    if (!leadingPipe && !trailingPipe && pipes.isEmpty()) {
        if (requirePipe) {
            return false;
        }
        if (cells) {
            int s = p;
            int e = contentEnd;
            while (s < e && line.at(s).isSpace()) {
                ++s;
            }
            while (e > s && line.at(e - 1).isSpace()) {
                --e;
            }
            cells->append(line.mid(s, e - s));
        }
        return true;
    }
    const int interiorStart = leadingPipe ? p + 1 : p;
    const int interiorEnd = trailingPipe ? contentEnd - 1 : contentEnd;
    if (interiorEnd < interiorStart) {
        return false;
    }
    int segmentStart = interiorStart;
    auto appendCell = [&](int s, int e) {
        if (!cells) {
            return;
        }
        while (s < e && line.at(s).isSpace()) {
            ++s;
        }
        while (e > s && line.at(e - 1).isSpace()) {
            --e;
        }
        cells->append(line.mid(s, e - s));
    };
    for (int pipe : pipes) {
        if (pipe < interiorStart || pipe >= interiorEnd) {
            continue;
        }
        appendCell(segmentStart, pipe);
        segmentStart = pipe + 1;
    }
    appendCell(segmentStart, interiorEnd);
    return true;
}

bool Parser::parseTableAlignmentRowView(const QVector<QStringView>& cells) const
{
    if (cells.isEmpty()) {
        return false;
    }
    for (const QStringView& raw : cells) {
        const QStringView cell = trimmedView(raw);
        const int n = static_cast<int>(cell.size());
        if (n == 0) {
            return false;
        }
        int i = 0;
        if (cell.at(i) == QLatin1Char(':')) {
            ++i;
        }
        const int dashStart = i;
        while (i < n && cell.at(i) == QLatin1Char('-')) {
            ++i;
        }
        if (i == dashStart) {
            return false;
        }
        if (i == n - 1 && cell.at(i) == QLatin1Char(':')) {
            ++i;
        }
        if (i != n) {
            return false;
        }
    }
    return true;
}

bool Parser::matchTableAt(int i, int* endLineOut) const
{
    const int lineCount = static_cast<int>(lines_.size());
    if (i < 0 || i + 1 >= lineCount) {
        return false;
    }
    const QStringView header = lineView(i);
    if (isTableBlockInterrupt(header)) {
        return false;
    }
    QVector<QStringView> headerCells;
    if (!parseTableRowView(header, true, &headerCells) || headerCells.isEmpty()) {
        return false;
    }
    const QStringView delimiter = lineView(i + 1);
    if (isTableBlockInterrupt(delimiter)) {
        return false;
    }
    QVector<QStringView> delimiterCells;
    if (!parseTableRowView(delimiter, true, &delimiterCells) || delimiterCells.isEmpty()) {
        return false;
    }
    if (delimiterCells.size() != headerCells.size()) {
        return false;
    }
    if (!parseTableAlignmentRowView(delimiterCells)) {
        return false;
    }
    int last = i + 1;
    for (int k = i + 2; k < lineCount; ++k) {
        const QStringView row = lineView(k);
        if (isTableBlockInterrupt(row)) {
            break;
        }
        QVector<QStringView> cells;
        if (!parseTableRowView(row, false, &cells)) {
            break;
        }
        last = k;
    }
    if (endLineOut) {
        *endLineOut = last;
    }
    return true;
}

bool Parser::isHtmlBlockStart(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3 || idx >= static_cast<int>(view.size())
        || view.at(idx) != QLatin1Char('<')) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    int p = idx + 1;
    if (p >= n) {
        return false;
    }
    const QChar c = view.at(p);
    if (c == QLatin1Char('!') || c == QLatin1Char('?')) {
        return true;
    }
    if (c == QLatin1Char('/')) {
        ++p;
    }
    if (p >= n) {
        return false;
    }
    const QChar first = view.at(p);
    if (!(first.isLetter() && first.unicode() < 128)) {
        return false;
    }
    ++p;
    while (p < n) {
        const QChar ch = view.at(p);
        if ((ch.isLetterOrNumber() && ch.unicode() < 128) || ch == QLatin1Char('-')) {
            ++p;
        } else {
            break;
        }
    }
    if (p >= n) {
        return true;
    }
    const QChar delim = view.at(p);
    return delim == QLatin1Char('>') || delim == QLatin1Char('/') || delim.isSpace();
}

int Parser::consumeHtmlBlock(int i) const
{
    int last = i;
    const int lineCount = static_cast<int>(lines_.size());
    for (int k = i + 1; k < lineCount; ++k) {
        if (isBlankAt(k)) {
            break;
        }
        last = k;
    }
    return last;
}

bool Parser::isValidFootnoteLabelChar(QChar c) const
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

bool Parser::isValidFootnoteLabelView(QStringView label) const
{
    const QStringView trimmed = trimmedView(label);
    if (trimmed.isEmpty()) {
        return false;
    }
    for (int i = 0; i < static_cast<int>(trimmed.size()); ++i) {
        if (!isValidFootnoteLabelChar(trimmed.at(i))) {
            return false;
        }
    }
    return true;
}

bool Parser::matchFootnoteDefinition(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    if (idx + 2 >= n || view.at(idx) != QLatin1Char('[')
        || view.at(idx + 1) != QLatin1Char('^')) {
        return false;
    }
    int close = -1;
    for (int p = idx + 2; p < n; ++p) {
        if (view.at(p) == QLatin1Char(']')) {
            close = p;
            break;
        }
    }
    if (close <= idx + 2) {
        return false;
    }
    if (close + 1 >= n || view.at(close + 1) != QLatin1Char(':')) {
        return false;
    }
    return isValidFootnoteLabelView(view.mid(idx + 2, close - (idx + 2)));
}

bool Parser::isFootnoteContinuationLine(QStringView view) const
{
    const int n = static_cast<int>(view.size());
    if (n == 0) {
        return false;
    }
    if (view.at(0) == QLatin1Char('\t')) {
        return true;
    }
    int spaces = 0;
    while (spaces < n && spaces < 4 && view.at(spaces) == QLatin1Char(' ')) {
        ++spaces;
    }
    return spaces >= 4;
}

int Parser::consumeFootnoteDefinition(int i) const
{
    int last = i;
    int k = i + 1;
    const int lineCount = static_cast<int>(lines_.size());
    while (k < lineCount) {
        if (isBlankAt(k)) {
            int next = k;
            while (next < lineCount && isBlankAt(next)) {
                ++next;
            }
            if (next >= lineCount || !isFootnoteContinuationLine(lineView(next))) {
                break;
            }
            last = next;
            k = next + 1;
            continue;
        }
        if (!isFootnoteContinuationLine(lineView(k))) {
            break;
        }
        last = k;
        ++k;
    }
    return last;
}

bool Parser::matchLinkRefDefinition(QStringView view) const
{
    int cols = 0;
    int idx = 0;
    leadingIndentInfo(view, &cols, &idx);
    if (cols > 3 || idx >= static_cast<int>(view.size())
        || view.at(idx) != QLatin1Char('[')) {
        return false;
    }
    const int n = static_cast<int>(view.size());
    int p = idx + 1;
    bool hasNonSpace = false;
    while (p < n) {
        const QChar c = view.at(p);
        if (c == QLatin1Char('\\') && p + 1 < n) {
            hasNonSpace = true;
            p += 2;
            continue;
        }
        if (c == QLatin1Char('[')) {
            return false;
        }
        if (c == QLatin1Char(']')) {
            break;
        }
        if (!isAsciiSpaceOrTab(c)) {
            hasNonSpace = true;
        }
        ++p;
    }
    if (p >= n || view.at(p) != QLatin1Char(']') || !hasNonSpace) {
        return false;
    }
    ++p;
    if (p >= n || view.at(p) != QLatin1Char(':')) {
        return false;
    }
    ++p;
    // MVP 仅识别同一行含目标地址/尖括号地址的定义。
    while (p < n && isAsciiSpaceOrTab(view.at(p))) {
        ++p;
    }
    return p < n;
}

int Parser::consumeLinkRefDefinition(int i) const
{
    int last = i;
    int k = i + 1;
    const int lineCount = static_cast<int>(lines_.size());
    while (k < lineCount) {
        if (isBlankAt(k)) {
            break;
        }
        const QStringView view = lineView(k);
        int cols = 0;
        int idx = 0;
        leadingIndentInfo(view, &cols, &idx);
        // 允许 1..3 空格缩进的标题/折行续行；遇到其他块起始则结束。
        if (cols >= 1 && cols <= 3 && !isParagraphInterruptAt(k)) {
            last = k;
            ++k;
            continue;
        }
        break;
    }
    return last;
}

void Parser::consumeParagraphOrSetext(int i, int* endLineOut, SourceBlockKind* kindOut) const
{
    int last = i;
    int k = i + 1;
    const int lineCount = static_cast<int>(lines_.size());
    while (k < lineCount) {
        if (isBlankAt(k)) {
            break;
        }
        const QStringView view = lineView(k);
        if (isSetextUnderline(view)) {
            *endLineOut = k;
            *kindOut = SourceBlockKind::Heading;
            return;
        }
        if (isParagraphInterruptAt(k)) {
            break;
        }
        int tableEnd = -1;
        if (matchTableAt(k, &tableEnd)) {
            break;
        }
        last = k;
        ++k;
    }
    *endLineOut = last;
    *kindOut = SourceBlockKind::Paragraph;
}

BlockParseResult Parser::run()
{
    const int lineCount = static_cast<int>(lines_.size());
    int i = 0;
    while (i < lineCount) {
        if (isBlankAt(i)) {
            ++i;
            continue;
        }

        if (i == 0 && isFrontMatterStart()) {
            const int close = findFrontMatterClose();
            if (close > 0) {
                blocks_.append(makeBlock(SourceBlockKind::FrontMatter, 0, close));
                i = close + 1;
                continue;
            }
        }

        const QStringView view = lineView(i);
        int cols = 0;
        int idx = 0;
        leadingIndentInfo(view, &cols, &idx);

        if (cols >= 4) {
            const int end = consumeIndentedCode(i);
            blocks_.append(makeBlock(SourceBlockKind::Other, i, end));
            i = end + 1;
            continue;
        }

        FenceInfo fence;
        if (matchFenceOpen(view, &fence)) {
            const int end = consumeFence(i, fence);
            blocks_.append(makeBlock(SourceBlockKind::FencedCode, i, end));
            i = end + 1;
            continue;
        }

        if (isMathBlockStart(view)) {
            const int end = consumeMathBlock(i);
            blocks_.append(makeBlock(SourceBlockKind::MathBlock, i, end));
            i = end + 1;
            continue;
        }

        if (matchAtxHeading(view)) {
            blocks_.append(makeBlock(SourceBlockKind::Heading, i, i));
            ++i;
            continue;
        }

        if (isThematicBreak(view)) {
            blocks_.append(makeBlock(SourceBlockKind::ThematicBreak, i, i));
            ++i;
            continue;
        }

        if (isBlockQuoteLine(view)) {
            const int end = consumeBlockQuote(i);
            blocks_.append(makeBlock(SourceBlockKind::BlockQuote, i, end));
            i = end + 1;
            continue;
        }

        if (matchListMarker(view, false)) {
            const int end = consumeList(i);
            blocks_.append(makeBlock(SourceBlockKind::List, i, end));
            i = end + 1;
            continue;
        }

        int tableEnd = -1;
        if (matchTableAt(i, &tableEnd)) {
            blocks_.append(makeBlock(SourceBlockKind::Table, i, tableEnd));
            i = tableEnd + 1;
            continue;
        }

        if (isHtmlBlockStart(view)) {
            const int end = consumeHtmlBlock(i);
            blocks_.append(makeBlock(SourceBlockKind::HtmlBlock, i, end));
            i = end + 1;
            continue;
        }

        if (matchFootnoteDefinition(view)) {
            const int end = consumeFootnoteDefinition(i);
            blocks_.append(makeBlock(SourceBlockKind::FootnoteDefinition, i, end));
            i = end + 1;
            continue;
        }

        if (matchLinkRefDefinition(view)) {
            const int end = consumeLinkRefDefinition(i);
            blocks_.append(makeBlock(SourceBlockKind::LinkRefDefinition, i, end));
            i = end + 1;
            continue;
        }

        int paraEnd = i;
        SourceBlockKind paraKind = SourceBlockKind::Paragraph;
        consumeParagraphOrSetext(i, &paraEnd, &paraKind);
        blocks_.append(makeBlock(paraKind, i, paraEnd));
        i = paraEnd + 1;
    }

    BlockParseResult result;
    result.blocks = blocks_;

    bool hasHtml = false;
    bool hasLinkRef = false;
    bool hasOther = false;
    bool inFootnoteGroup = false;
    int footnoteGroups = 0;
    for (const SourceBlock& block : blocks_) {
        switch (block.kind) {
        case SourceBlockKind::HtmlBlock:
            hasHtml = true;
            break;
        case SourceBlockKind::LinkRefDefinition:
            hasLinkRef = true;
            break;
        case SourceBlockKind::Other:
            hasOther = true;
            break;
        default:
            break;
        }
        if (block.kind == SourceBlockKind::FootnoteDefinition) {
            if (!inFootnoteGroup) {
                ++footnoteGroups;
                inFootnoteGroup = true;
            }
        } else {
            inFootnoteGroup = false;
        }
    }

    QStringList reasons;
    if (hasHtml) {
        reasons << QStringLiteral("包含 HTML 块");
    }
    if (hasLinkRef) {
        reasons << QStringLiteral("包含链接引用定义");
    }
    if (hasOther) {
        reasons << QStringLiteral("包含不支持的块结构（如缩进代码块）");
    }
    if (footnoteGroups > 1) {
        reasons << QStringLiteral("脚注定义分散为多组");
    }
    if (md_.size() > kInlineEditMaxChars) {
        reasons << QStringLiteral("文档超过 64K（%1 字符）上限").arg(kInlineEditMaxChars);
    }
    result.complete = reasons.isEmpty();
    if (!reasons.isEmpty()) {
        result.warning = reasons.join(QStringLiteral("；"))
                         + QStringLiteral("，暂不支持即时渲染内联编辑");
    }
    return result;
}

int indexOfBlockAtLine(const QVector<SourceBlock>& blocks, int line)
{
    int lo = 0;
    int hi = blocks.size() - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const SourceBlock& block = blocks.at(mid);
        if (line < block.startLine) {
            hi = mid - 1;
        } else if (line > block.endLine) {
            lo = mid + 1;
        } else {
            return mid;
        }
    }
    return -1;
}

int indexOfBlockAtOffset(const QVector<SourceBlock>& blocks, int offset)
{
    if (offset < 0) {
        return -1;
    }
    int lo = 0;
    int hi = blocks.size() - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const SourceBlock& block = blocks.at(mid);
        if (offset < block.startOffset) {
            hi = mid - 1;
        } else if (offset >= block.endOffset) {
            lo = mid + 1;
        } else {
            return mid;
        }
    }
    return -1;
}

} // namespace

QString SourceBlock::slice(const QString& markdown) const
{
    if (startOffset < 0 || endOffset < startOffset || endOffset > markdown.size()) {
        return QString();
    }
    return markdown.mid(startOffset, endOffset - startOffset);
}

BlockParseResult parseBlocks(const QString& markdown)
{
    Parser parser(markdown);
    return parser.run();
}

const SourceBlock* BlockParseResult::blockAtLine(int line) const
{
    const int index = indexOfBlockAtLine(blocks, line);
    return index >= 0 ? &blocks.at(index) : nullptr;
}

const SourceBlock* BlockParseResult::blockAtOffset(int offset) const
{
    const int index = indexOfBlockAtOffset(blocks, offset);
    return index >= 0 ? &blocks.at(index) : nullptr;
}

int BlockParseResult::blockIndexAtLine(int line) const
{
    return indexOfBlockAtLine(blocks, line);
}

int BlockParseResult::blockIndexAtOffset(int offset) const
{
    return indexOfBlockAtOffset(blocks, offset);
}

bool isSupportedForInlineEdit(SourceBlockKind kind)
{
    switch (kind) {
    case SourceBlockKind::FrontMatter:
    case SourceBlockKind::Heading:
    case SourceBlockKind::Paragraph:
    case SourceBlockKind::List:
    case SourceBlockKind::BlockQuote:
    case SourceBlockKind::FencedCode:
    case SourceBlockKind::Table:
    case SourceBlockKind::MathBlock:
    case SourceBlockKind::ThematicBreak:
    case SourceBlockKind::FootnoteDefinition:
        return true;
    case SourceBlockKind::HtmlBlock:
    case SourceBlockKind::LinkRefDefinition:
    case SourceBlockKind::Other:
        return false;
    }
    return false;
}

QString sourceBlockKindLabel(SourceBlockKind kind)
{
    switch (kind) {
    case SourceBlockKind::FrontMatter:
        return QStringLiteral("Front Matter");
    case SourceBlockKind::Heading:
        return QStringLiteral("标题");
    case SourceBlockKind::Paragraph:
        return QStringLiteral("段落");
    case SourceBlockKind::List:
        return QStringLiteral("列表");
    case SourceBlockKind::BlockQuote:
        return QStringLiteral("引用");
    case SourceBlockKind::FencedCode:
        return QStringLiteral("代码块");
    case SourceBlockKind::Table:
        return QStringLiteral("表格");
    case SourceBlockKind::MathBlock:
        return QStringLiteral("公式");
    case SourceBlockKind::ThematicBreak:
        return QStringLiteral("分隔线");
    case SourceBlockKind::HtmlBlock:
        return QStringLiteral("HTML 块");
    case SourceBlockKind::LinkRefDefinition:
        return QStringLiteral("链接引用定义");
    case SourceBlockKind::FootnoteDefinition:
        return QStringLiteral("脚注");
    case SourceBlockKind::Other:
        return QStringLiteral("其他块");
    }
    return QString();
}

const SourceBlock* blockAtLine(const BlockParseResult& result, int line)
{
    const int index = indexOfBlockAtLine(result.blocks, line);
    return index >= 0 ? &result.blocks.at(index) : nullptr;
}

const SourceBlock* blockAtOffset(const BlockParseResult& result, int offset)
{
    const int index = indexOfBlockAtOffset(result.blocks, offset);
    return index >= 0 ? &result.blocks.at(index) : nullptr;
}

bool replaceBlock(const QString& text, const SourceBlock& block, const QString& newText,
                  QString* outText)
{
    if (block.startOffset < 0 || block.endOffset < block.startOffset
        || block.endOffset > text.size()) {
        return false;
    }
    if (block.startLine < 0 || block.endLine < block.startLine) {
        return false;
    }
    if (outText) {
        *outText = text.left(block.startOffset) + newText + text.mid(block.endOffset);
    }
    return true;
}

SourceBlockModel::SourceBlockModel(const QString& markdown)
{
    setText(markdown);
}

void SourceBlockModel::setText(const QString& markdown)
{
    text_ = markdown;
    result_ = parseBlocks(text_);
}

const SourceBlock* SourceBlockModel::blockAtLine(int line) const
{
    const int index = indexOfBlockAtLine(result_.blocks, line);
    return index >= 0 ? &result_.blocks.at(index) : nullptr;
}

const SourceBlock* SourceBlockModel::blockAtOffset(int offset) const
{
    const int index = indexOfBlockAtOffset(result_.blocks, offset);
    return index >= 0 ? &result_.blocks.at(index) : nullptr;
}

int SourceBlockModel::blockIndexAtLine(int line) const
{
    return indexOfBlockAtLine(result_.blocks, line);
}

int SourceBlockModel::blockIndexAtOffset(int offset) const
{
    return indexOfBlockAtOffset(result_.blocks, offset);
}

QString SourceBlockModel::blockText(int index) const
{
    if (index < 0 || index >= result_.blocks.size()) {
        return QString();
    }
    return result_.blocks.at(index).slice(text_);
}

bool SourceBlockModel::replaceBlock(const SourceBlock& block, const QString& newText,
                                    QString* outText) const
{
    return qingmo::replaceBlock(text_, block, newText, outText);
}

bool SourceBlockModel::replaceBlock(int index, const QString& newText, QString* outText) const
{
    if (index < 0 || index >= result_.blocks.size()) {
        return false;
    }
    return qingmo::replaceBlock(text_, result_.blocks.at(index), newText, outText);
}

QString SourceBlockModel::replacedText(int index, const QString& newText, bool* ok) const
{
    QString out;
    const bool success = replaceBlock(index, newText, &out);
    if (ok) {
        *ok = success;
    }
    return success ? out : QString();
}

BlockParseResult SourceBlockModel::parseBlocks(const QString& markdown)
{
    return qingmo::parseBlocks(markdown);
}

bool SourceBlockModel::isSupportedForInlineEdit(SourceBlockKind kind)
{
    return qingmo::isSupportedForInlineEdit(kind);
}

QString SourceBlockModel::kindLabel(SourceBlockKind kind)
{
    return qingmo::sourceBlockKindLabel(kind);
}

} // namespace qingmo
