// QingMo - GFM 管道表格编辑核心逻辑实现
#include "editor/tableedit.h"

#include <QTextBlock>
#include <QTextDocument>

namespace qingmo {

namespace {

constexpr int kMaxTableColumns = 128;
constexpr int kMaxInsertRows = 200;
constexpr int kMaxInsertColumns = 32;

bool setError(QString* error, const QString& message)
{
    if (error) {
        *error = message;
    }
    return false;
}

QString blockText(const QTextDocument* doc, int line)
{
    if (!doc) {
        return QString();
    }
    const QTextBlock block = doc->findBlockByNumber(line);
    return block.isValid() ? block.text() : QString();
}

int blockStart(const QTextDocument* doc, int line)
{
    if (!doc) {
        return 0;
    }
    const QTextBlock block = doc->findBlockByNumber(line);
    return block.isValid() ? block.position() : 0;
}

/**
 * 判断该行是否中断表格数据行（与 md4c 的表格续行规则保持一致）：
 * 空行、4 空格以上缩进、引用块、列表项、分隔线会结束表格。
 */
bool isTableBlockInterrupt(const QString& line)
{
    int i = 0;
    while (i < line.size() && line.at(i) == QLatin1Char(' ')) {
        ++i;
    }
    if (i >= line.size()) {
        return true;
    }
    if (i >= 4 || line.at(i) == QLatin1Char('\t')) {
        return true;
    }
    const QString rest = line.mid(i);
    if (rest.startsWith(QLatin1Char('>'))) {
        return true;
    }
    // 分隔线：仅由 -, * 或 _ 与空白组成，且标记字符不少于 3 个。
    const QChar first = rest.at(0);
    if (first == QLatin1Char('-') || first == QLatin1Char('*') || first == QLatin1Char('_')) {
        int count = 0;
        bool onlyMarker = true;
        for (const QChar c : rest) {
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
    // 无序列表项。
    if ((rest.startsWith(QLatin1Char('-')) || rest.startsWith(QLatin1Char('+'))
         || rest.startsWith(QLatin1Char('*')))
        && (rest.size() == 1 || rest.at(1).isSpace())) {
        return true;
    }
    // 有序列表项。
    int digits = 0;
    while (digits < rest.size() && rest.at(digits).isDigit()) {
        ++digits;
    }
    if (digits > 0 && digits <= 9 && digits < rest.size()
        && (rest.at(digits) == QLatin1Char('.') || rest.at(digits) == QLatin1Char(')'))
        && (digits + 1 == rest.size() || rest.at(digits + 1).isSpace())) {
        return true;
    }
    return false;
}

/** 扫描行内未转义、且不在行内代码中的竖线位置。 */
void scanRowPipes(const QString& line, int from, int to, QVector<int>* pipes)
{
    int i = from;
    while (i < to) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char('\\')) {
            // 反斜杠转义其后字符（\| 不拆分，\\| 中竖线仍是分隔符）。
            i += 2;
            continue;
        }
        if (ch == QLatin1Char('`')) {
            int run = 0;
            while (i + run < to && line.at(i + run) == QLatin1Char('`')) {
                ++run;
            }
            int j = i + run;
            int close = -1;
            while (j < to) {
                if (line.at(j) == QLatin1Char('`')) {
                    int otherRun = 0;
                    while (j + otherRun < to && line.at(j + otherRun) == QLatin1Char('`')) {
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
                i = close + run;
                continue;
            }
            i += run;
            continue;
        }
        if (ch == QLatin1Char('|')) {
            pipes->append(i);
        }
        ++i;
    }
}

TableCellSpan makeCellSpan(const QString& line, int interiorStart, int interiorEnd)
{
    TableCellSpan cell;
    cell.interiorStart = interiorStart;
    cell.interiorEnd = interiorEnd;
    int trimStart = interiorStart;
    int trimEnd = interiorEnd;
    while (trimStart < interiorEnd && line.at(trimStart).isSpace()) {
        ++trimStart;
    }
    while (trimEnd > interiorStart && line.at(trimEnd - 1).isSpace()) {
        --trimEnd;
    }
    if (trimStart < trimEnd) {
        cell.start = trimStart;
        cell.end = trimEnd;
    } else {
        // 空单元格：光标放在首个前导空格之后，便于输入时保留左右内边距。
        int pos = interiorStart;
        if (interiorStart < interiorEnd && line.at(interiorStart).isSpace()) {
            pos = interiorStart + 1;
        }
        if (pos > interiorEnd) {
            pos = interiorEnd;
        }
        cell.start = pos;
        cell.end = pos;
    }
    return cell;
}

int columnForPosition(const TableRowInfo& row, int positionInBlock)
{
    if (row.cells.isEmpty()) {
        return -1;
    }
    for (int i = 0; i < row.cells.size(); ++i) {
        if (positionInBlock <= row.cells.at(i).interiorEnd) {
            return i;
        }
    }
    return row.cells.size() - 1;
}

QString makeRowText(const QStringList& cells, int indent)
{
    QString out(qBound(0, indent, 3), QLatin1Char(' '));
    out += QLatin1Char('|');
    for (const QString& cell : cells) {
        out += QLatin1Char(' ');
        out += cell;
        out += QLatin1String(" |");
    }
    return out;
}

int preferredMarkerWidth(TableAlignment alignment)
{
    switch (alignment) {
    case TableAlignment::Left:
    case TableAlignment::Right:
        return 4;
    case TableAlignment::Center:
        return 5;
    case TableAlignment::Default:
        break;
    }
    return 3;
}

QString markerForWidth(TableAlignment alignment, int width)
{
    const int w = qMax(3, width);
    switch (alignment) {
    case TableAlignment::Left: {
        return QStringLiteral(":") + QString(w - 1, QLatin1Char('-'));
    }
    case TableAlignment::Center: {
        return QStringLiteral(":") + QString(w - 2, QLatin1Char('-')) + QStringLiteral(":");
    }
    case TableAlignment::Right: {
        return QString(w - 1, QLatin1Char('-')) + QStringLiteral(":");
    }
    case TableAlignment::Default:
        break;
    }
    return QString(w, QLatin1Char('-'));
}

bool isWideCodepoint(uint code)
{
    if (code < 0x1100) {
        return false;
    }
    return (code <= 0x115F)
        || (code >= 0x231A && code <= 0x231B)
        || (code >= 0x2329 && code <= 0x232A)
        || (code >= 0x23E9 && code <= 0x23EC)
        || code == 0x23F0 || code == 0x23F3
        || (code >= 0x25FD && code <= 0x25FE)
        || (code >= 0x2614 && code <= 0x2615)
        || (code >= 0x2648 && code <= 0x2653)
        || code == 0x267F || code == 0x2693 || code == 0x26A1
        || (code >= 0x26AA && code <= 0x26AB)
        || (code >= 0x26BD && code <= 0x26BE)
        || (code >= 0x26C4 && code <= 0x26C5)
        || code == 0x26CE || code == 0x26D4 || code == 0x26EA
        || (code >= 0x26F2 && code <= 0x26F3)
        || code == 0x26F5 || code == 0x26FA || code == 0x26FD
        || code == 0x2705 || (code >= 0x270A && code <= 0x270B)
        || code == 0x2728 || code == 0x274C || code == 0x274E
        || (code >= 0x2753 && code <= 0x2755)
        || code == 0x2757 || (code >= 0x2795 && code <= 0x2797)
        || code == 0x27B0 || code == 0x27BF
        || (code >= 0x2B1B && code <= 0x2B1C)
        || code == 0x2B50 || code == 0x2B55
        || (code >= 0x2E80 && code <= 0xA4CF && code != 0x303F)
        || (code >= 0xAC00 && code <= 0xD7A3)
        || (code >= 0xF900 && code <= 0xFAFF)
        || (code >= 0xFE10 && code <= 0xFE19)
        || (code >= 0xFE30 && code <= 0xFE6F)
        || (code >= 0xFF00 && code <= 0xFF60)
        || (code >= 0xFFE0 && code <= 0xFFE6)
        || (code >= 0x1F300 && code <= 0x1F64F)
        || (code >= 0x1F900 && code <= 0x1F9FF)
        || (code >= 0x1FA70 && code <= 0x1FAFF)
        || (code >= 0x20000 && code <= 0x3FFFD);
}

QStringList buildFormattedTableLines(const QVector<QStringList>& inputRows,
                                     const QVector<TableAlignment>& inputAlignments,
                                     int indent)
{
    if (inputRows.isEmpty()) {
        return QStringList();
    }
    int columns = qMax(1, inputAlignments.size());
    for (const QStringList& row : inputRows) {
        columns = qMax(columns, row.size());
    }
    QVector<TableAlignment> alignments = inputAlignments;
    while (alignments.size() < columns) {
        alignments.append(TableAlignment::Default);
    }
    QVector<QStringList> rows = inputRows;
    for (QStringList& row : rows) {
        while (row.size() < columns) {
            row.append(QString());
        }
    }
    QVector<int> widths(columns);
    for (int c = 0; c < columns; ++c) {
        widths[c] = preferredMarkerWidth(alignments.at(c));
    }
    for (const QStringList& row : rows) {
        for (int c = 0; c < columns; ++c) {
            widths[c] = qMax(widths[c], displayWidth(row.at(c)));
        }
    }
    auto padCell = [](const QString& text, int width, TableAlignment alignment) {
        const int diff = qMax(0, width - displayWidth(text));
        switch (alignment) {
        case TableAlignment::Right:
            return QString(diff, QLatin1Char(' ')) + text;
        case TableAlignment::Center: {
            const int left = diff / 2;
            return QString(left, QLatin1Char(' ')) + text + QString(diff - left, QLatin1Char(' '));
        }
        case TableAlignment::Left:
        case TableAlignment::Default:
            break;
        }
        return text + QString(diff, QLatin1Char(' '));
    };
    const QString indentPrefix(qBound(0, indent, 3), QLatin1Char(' '));
    QStringList lines;
    auto renderRow = [&](const QStringList& row, bool delimiter) {
        QString line = indentPrefix;
        line += QLatin1Char('|');
        for (int c = 0; c < columns; ++c) {
            line += QLatin1Char(' ');
            if (delimiter) {
                line += markerForWidth(alignments.at(c), widths.at(c));
            } else {
                line += padCell(row.at(c), widths.at(c), alignments.at(c));
            }
            line += QLatin1String(" |");
        }
        return line;
    };
    lines.append(renderRow(rows.first(), false));
    lines.append(renderRow(QStringList(), true));
    for (int r = 1; r < rows.size(); ++r) {
        lines.append(renderRow(rows.at(r), false));
    }
    return lines;
}

QStringList cellTexts(const TableRowInfo& row, int minCount)
{
    const int count = qMax(minCount, row.cells.size());
    QStringList cells;
    cells.reserve(count);
    for (int i = 0; i < count; ++i) {
        if (i < row.cells.size()) {
            const TableCellSpan& cell = row.cells.at(i);
            cells.append(row.text.mid(cell.start, cell.end - cell.start));
        } else {
            cells.append(QString());
        }
    }
    return cells;
}

QStringList emptyCells(int count)
{
    QStringList cells;
    cells.reserve(count);
    for (int i = 0; i < count; ++i) {
        cells.append(QString());
    }
    return cells;
}

/**
 * 用 newLines 替换 [firstLine, lastLine] 行范围；newLines 为空时整行删除（含换行符）。
 */
bool replaceLineRange(QTextDocument* doc, int firstLine, int lastLine, const QStringList& newLines)
{
    if (!doc || firstLine < 0 || lastLine < firstLine || lastLine >= doc->blockCount()) {
        return false;
    }
    const QTextBlock first = doc->findBlockByNumber(firstLine);
    const QTextBlock last = doc->findBlockByNumber(lastLine);
    if (!first.isValid() || !last.isValid()) {
        return false;
    }
    const int startPos = first.position();
    const int endPos = last.position() + last.length() - 1;
    QTextCursor edit(doc);
    if (newLines.isEmpty()) {
        const QTextBlock next = last.next();
        if (next.isValid()) {
            edit.setPosition(startPos);
            edit.setPosition(next.position(), QTextCursor::KeepAnchor);
            edit.removeSelectedText();
        } else {
            const QTextBlock prev = first.previous();
            if (prev.isValid()) {
                edit.setPosition(startPos - 1);
                edit.setPosition(endPos, QTextCursor::KeepAnchor);
                edit.removeSelectedText();
            } else {
                edit.setPosition(startPos);
                edit.setPosition(endPos, QTextCursor::KeepAnchor);
                edit.removeSelectedText();
            }
        }
        return true;
    }
    edit.setPosition(startPos);
    edit.setPosition(endPos, QTextCursor::KeepAnchor);
    edit.insertText(newLines.join(QLatin1Char('\n')));
    return true;
}

void selectCellSpan(QTextCursor& cursor, const TableInfo& table, int rowIndexInRows, int column,
                    bool selectContent)
{
    if (!table.valid || rowIndexInRows < 0 || rowIndexInRows >= table.rows.size()) {
        return;
    }
    QTextDocument* doc = cursor.document();
    if (!doc) {
        return;
    }
    const TableRowInfo& row = table.rows.at(rowIndexInRows);
    const QTextBlock block = doc->findBlockByNumber(row.line);
    if (!block.isValid()) {
        return;
    }
    const int base = block.position();
    int start = row.text.size();
    int end = start;
    if (column >= 0 && column < row.cells.size()) {
        start = row.cells.at(column).start;
        end = row.cells.at(column).end;
    }
    start = qBound(0, start, row.text.size());
    end = qBound(start, end, row.text.size());
    if (selectContent && end > start) {
        cursor.setPosition(base + start);
        cursor.setPosition(base + end, QTextCursor::KeepAnchor);
    } else {
        cursor.setPosition(base + start);
    }
}

void restoreCellCaret(QTextCursor& cursor, const TableInfo& table, int rowIndexInRows, int column,
                      int offsetInCell)
{
    if (!table.valid || rowIndexInRows < 0 || rowIndexInRows >= table.rows.size()) {
        return;
    }
    QTextDocument* doc = cursor.document();
    if (!doc) {
        return;
    }
    const TableRowInfo& row = table.rows.at(rowIndexInRows);
    const QTextBlock block = doc->findBlockByNumber(row.line);
    if (!block.isValid()) {
        return;
    }
    int start = row.text.size();
    int length = 0;
    if (column >= 0 && column < row.cells.size()) {
        start = row.cells.at(column).start;
        length = row.cells.at(column).end - row.cells.at(column).start;
    }
    const int pos = block.position() + start + qBound(0, offsetInCell, length);
    cursor.setPosition(qBound(0, pos, doc->characterCount() - 1));
}

bool locateTableOrFail(const QTextCursor& cursor, TableCursorPosition* out, QString* error)
{
    if (!out) {
        return setError(error, QStringLiteral("内部错误：缺少定位输出"));
    }
    if (cursor.isNull() || !cursor.document()) {
        return setError(error, QStringLiteral("光标无效"));
    }
    *out = locateCursorInTable(cursor);
    if (!out->inTable) {
        return setError(error, QStringLiteral("光标不在表格内"));
    }
    return true;
}

int currentRowIndex(const TableCursorPosition& pos)
{
    if (pos.onDelimiter) {
        return 1;
    }
    return pos.logicalRow == 0 ? 0 : pos.logicalRow + 1;
}

} // namespace

bool parseTableRow(const QString& line, int lineNumber, TableRowInfo* out, bool requirePipe)
{
    if (!out) {
        return false;
    }
    *out = TableRowInfo();
    out->line = lineNumber;
    out->text = line;

    int p = 0;
    while (p < line.size() && line.at(p) == QLatin1Char(' ')) {
        ++p;
    }
    if (p >= line.size() || line.at(p) == QLatin1Char('\t') || p > 3) {
        return false;
    }
    out->indent = p;

    int contentEnd = line.size();
    while (contentEnd > p && line.at(contentEnd - 1).isSpace()) {
        --contentEnd;
    }
    if (contentEnd <= p) {
        return false;
    }

    const bool leadingPipe = line.at(p) == QLatin1Char('|');
    const int scanStart = leadingPipe ? p + 1 : p;
    QVector<int> pipes;
    scanRowPipes(line, scanStart, contentEnd, &pipes);
    bool trailingPipe = false;
    if (!pipes.isEmpty() && pipes.last() == contentEnd - 1) {
        trailingPipe = true;
        pipes.removeLast();
    } else if (leadingPipe && contentEnd - 1 == p) {
        // 仅有单个竖线，没有单元格。
        return false;
    }

    out->leadingPipe = leadingPipe;
    out->trailingPipe = trailingPipe;

    if (!leadingPipe && !trailingPipe && pipes.isEmpty()) {
        if (requirePipe) {
            return false;
        }
        out->cells.append(makeCellSpan(line, p, contentEnd));
        return !out->cells.isEmpty();
    }

    const int interiorStart = leadingPipe ? p + 1 : p;
    const int interiorEnd = trailingPipe ? contentEnd - 1 : contentEnd;
    if (interiorEnd < interiorStart) {
        return false;
    }
    int segmentStart = interiorStart;
    QVector<QPair<int, int>> segments;
    for (int pipe : pipes) {
        if (pipe < interiorStart || pipe >= interiorEnd) {
            continue;
        }
        segments.append(qMakePair(segmentStart, pipe));
        segmentStart = pipe + 1;
    }
    segments.append(qMakePair(segmentStart, interiorEnd));
    for (const auto& segment : segments) {
        out->cells.append(makeCellSpan(line, segment.first, segment.second));
    }
    return !out->cells.isEmpty();
}

bool parseTableAlignmentRow(const TableRowInfo& row, QVector<TableAlignment>* alignments)
{
    if (!alignments || row.cells.isEmpty()) {
        return false;
    }
    alignments->clear();
    for (const TableCellSpan& cell : row.cells) {
        const QString text = row.text.mid(cell.start, cell.end - cell.start);
        if (text.isEmpty()) {
            return false;
        }
        int i = 0;
        bool left = false;
        bool right = false;
        if (text.at(i) == QLatin1Char(':')) {
            left = true;
            ++i;
        }
        const int dashStart = i;
        while (i < text.size() && text.at(i) == QLatin1Char('-')) {
            ++i;
        }
        if (i == dashStart) {
            return false;
        }
        if (i == text.size() - 1 && text.at(i) == QLatin1Char(':')) {
            right = true;
            ++i;
        }
        if (i != text.size()) {
            return false;
        }
        TableAlignment alignment = TableAlignment::Default;
        if (left && right) {
            alignment = TableAlignment::Center;
        } else if (left) {
            alignment = TableAlignment::Left;
        } else if (right) {
            alignment = TableAlignment::Right;
        }
        alignments->append(alignment);
    }
    return !alignments->isEmpty();
}

TableInfo findTableAtLine(const QTextDocument* document, int lineNumber)
{
    TableInfo result;
    if (!document || lineNumber < 0 || lineNumber >= document->blockCount()) {
        return result;
    }
    const QString currentLine = blockText(document, lineNumber);
    if (isTableBlockInterrupt(currentLine)) {
        return result;
    }
    int top = lineNumber;
    while (top - 1 >= 0 && !isTableBlockInterrupt(blockText(document, top - 1))) {
        --top;
    }
    for (int headerLine = top; headerLine <= lineNumber; ++headerLine) {
        TableRowInfo header;
        if (!parseTableRow(blockText(document, headerLine), headerLine, &header, true)) {
            continue;
        }
        if (header.cells.isEmpty()) {
            continue;
        }
        const int delimiterLine = headerLine + 1;
        if (delimiterLine >= document->blockCount()) {
            continue;
        }
        const QString delimiterText = blockText(document, delimiterLine);
        if (isTableBlockInterrupt(delimiterText)) {
            continue;
        }
        TableRowInfo delimiter;
        if (!parseTableRow(delimiterText, delimiterLine, &delimiter, true)) {
            continue;
        }
        QVector<TableAlignment> alignments;
        if (!parseTableAlignmentRow(delimiter, &alignments)) {
            continue;
        }
        if (alignments.size() != header.cells.size()) {
            continue;
        }
        bool linesValid = true;
        for (int line = headerLine + 2; line <= lineNumber; ++line) {
            if (isTableBlockInterrupt(blockText(document, line))) {
                linesValid = false;
                break;
            }
        }
        if (!linesValid) {
            continue;
        }
        int lastLine = qMax(lineNumber, delimiterLine);
        while (lastLine + 1 < document->blockCount()
               && !isTableBlockInterrupt(blockText(document, lastLine + 1))) {
            ++lastLine;
        }
        TableInfo candidate;
        candidate.valid = true;
        candidate.headerLine = headerLine;
        candidate.delimiterLine = delimiterLine;
        candidate.firstDataLine = headerLine + 2;
        candidate.lastLine = lastLine;
        candidate.columnCount = header.cells.size();
        candidate.alignments = alignments;
        candidate.rows.append(header);
        candidate.rows.append(delimiter);
        for (int line = headerLine + 2; line <= lastLine; ++line) {
            TableRowInfo row;
            if (!parseTableRow(blockText(document, line), line, &row, false)) {
                candidate.valid = false;
                break;
            }
            candidate.rows.append(row);
        }
        if (candidate.valid) {
            return candidate;
        }
    }
    return result;
}

bool isCursorInTable(const QTextCursor& cursor)
{
    if (cursor.isNull() || !cursor.document()) {
        return false;
    }
    return findTableAtLine(cursor.document(), cursor.blockNumber()).valid;
}

TableCursorPosition locateCursorInTable(const QTextCursor& cursor)
{
    TableCursorPosition position;
    if (cursor.isNull() || !cursor.document()) {
        return position;
    }
    const int line = cursor.blockNumber();
    const TableInfo table = findTableAtLine(cursor.document(), line);
    if (!table.valid) {
        return position;
    }
    position.inTable = true;
    position.table = table;
    position.dataRowCount = table.dataRowCount();
    position.columnCount = table.columnCount;
    if (line == table.headerLine) {
        position.logicalRow = 0;
        position.onDelimiter = false;
    } else if (line == table.delimiterLine) {
        position.logicalRow = 0;
        position.onDelimiter = true;
    } else {
        const int dataIndex = line - table.firstDataLine;
        position.logicalRow = 1 + qMax(0, dataIndex);
        position.onDelimiter = false;
    }
    const int rowIndex = qBound(0, line - table.headerLine, table.rows.size() - 1);
    const TableRowInfo& row = table.rows.at(rowIndex);
    int column = columnForPosition(row, cursor.positionInBlock());
    if (column < 0) {
        column = 0;
    }
    column = qBound(0, column, qMax(0, table.columnCount - 1));
    position.column = column;
    if (column < table.alignments.size()) {
        position.alignment = table.alignments.at(column);
    }
    return position;
}

bool currentColumnAlignment(const QTextCursor& cursor, TableAlignment* alignment)
{
    const TableCursorPosition position = locateCursorInTable(cursor);
    if (!position.inTable) {
        return false;
    }
    if (alignment) {
        *alignment = position.alignment;
    }
    return true;
}

int displayWidth(const QString& text)
{
    int width = 0;
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
            const uint code = QChar::surrogateToUcs4(ch, text.at(i + 1));
            width += isWideCodepoint(code) ? 2 : 1;
            ++i;
            continue;
        }
        switch (ch.category()) {
        case QChar::Mark_NonSpacing:
        case QChar::Mark_SpacingCombining:
        case QChar::Mark_Enclosing:
        case QChar::Other_Format:
            continue;
        default:
            break;
        }
        const ushort u = ch.unicode();
        if (u < 0x20 || (u >= 0x7F && u < 0xA0) || u == 0x200B || u == 0xFEFF) {
            continue;
        }
        width += isWideCodepoint(u) ? 2 : 1;
    }
    return width;
}

bool insertTable(QTextCursor& cursor, int rows, int columns, QString* error)
{
    if (cursor.isNull() || !cursor.document()) {
        return setError(error, QStringLiteral("光标无效"));
    }
    if (rows < 2 || rows > kMaxInsertRows) {
        return setError(error, QStringLiteral("表格行数需在 2 到 %1 之间").arg(kMaxInsertRows));
    }
    if (columns < 1 || columns > kMaxInsertColumns) {
        return setError(error, QStringLiteral("表格列数需在 1 到 %1 之间").arg(kMaxInsertColumns));
    }

    QVector<QStringList> tableRows;
    QStringList header;
    for (int c = 0; c < columns; ++c) {
        header.append(QStringLiteral("列 %1").arg(c + 1));
    }
    tableRows.append(header);
    for (int r = 1; r < rows; ++r) {
        tableRows.append(emptyCells(columns));
    }
    const QVector<TableAlignment> alignments(columns, TableAlignment::Default);
    const QStringList lines = buildFormattedTableLines(tableRows, alignments, 0);
    const QString tableText = lines.join(QLatin1Char('\n'));

    QTextDocument* doc = cursor.document();
    cursor.beginEditBlock();
    if (cursor.hasSelection()) {
        cursor.removeSelectedText();
    }
    const QTextBlock currentBlock = cursor.block();
    const int blockPos = currentBlock.position();
    const QString originalText = currentBlock.text();
    const int posInBlock = cursor.positionInBlock();
    const QString prefix = originalText.left(posInBlock);
    const QString suffix = originalText.mid(posInBlock);
    const bool prefixHasContent = !prefix.trimmed().isEmpty();
    const bool suffixHasContent = !suffix.trimmed().isEmpty();

    QString newBlockText;
    int tableOffset = 0;
    if (!prefixHasContent && !suffixHasContent) {
        newBlockText = tableText;
        tableOffset = 0;
    } else if (prefixHasContent && suffixHasContent) {
        newBlockText = prefix + QStringLiteral("\n\n") + tableText + QStringLiteral("\n\n") + suffix;
        tableOffset = prefix.size() + 2;
    } else if (prefixHasContent) {
        newBlockText = prefix + QStringLiteral("\n\n") + tableText;
        tableOffset = prefix.size() + 2;
    } else {
        newBlockText = tableText + QStringLiteral("\n\n") + suffix;
        tableOffset = 0;
    }
    if (!prefixHasContent) {
        const QTextBlock prev = currentBlock.previous();
        if (prev.isValid() && !prev.text().trimmed().isEmpty()) {
            newBlockText.prepend(QLatin1Char('\n'));
            ++tableOffset;
        }
    }
    if (!suffixHasContent) {
        const QTextBlock next = currentBlock.next();
        if (next.isValid() && !next.text().trimmed().isEmpty()) {
            newBlockText.append(QLatin1Char('\n'));
        }
    }

    cursor.setPosition(blockPos);
    cursor.setPosition(blockPos + originalText.size(), QTextCursor::KeepAnchor);
    cursor.insertText(newBlockText);
    const int tableStartPos = blockPos + tableOffset;
    const QTextBlock tableBlock = doc->findBlock(tableStartPos);
    if (tableBlock.isValid()) {
        const TableInfo info = findTableAtLine(doc, tableBlock.blockNumber());
        if (info.valid) {
            selectCellSpan(cursor, info, 0, 0, true);
        } else {
            cursor.setPosition(qBound(0, tableStartPos, doc->characterCount() - 1));
        }
    }
    cursor.endEditBlock();
    return true;
}

bool insertRowAbove(QTextCursor& cursor, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    if (pos.logicalRow == 0) {
        return setError(error, QStringLiteral("表头行上方不能插入行"));
    }
    const TableInfo& table = pos.table;
    const TableRowInfo& row = table.rows.at(pos.logicalRow + 1);
    const int insertBeforeLine = row.line;
    const QString newRow = makeRowText(emptyCells(table.columnCount), table.rows.first().indent);
    QTextDocument* doc = cursor.document();
    const QTextBlock block = doc->findBlockByNumber(insertBeforeLine);
    if (!block.isValid()) {
        return setError(error, QStringLiteral("无法定位表格行"));
    }

    cursor.beginEditBlock();
    QTextCursor edit(doc);
    edit.setPosition(block.position());
    edit.insertText(newRow + QLatin1Char('\n'));
    cursor.endEditBlock();

    const TableInfo updated = findTableAtLine(doc, table.headerLine);
    if (updated.valid) {
        const int rowIndex = qBound(0, insertBeforeLine - updated.headerLine, updated.rows.size() - 1);
        selectCellSpan(cursor, updated, rowIndex, qMin(pos.column, updated.columnCount - 1), true);
    } else {
        cursor.setPosition(qBound(0, block.position(), doc->characterCount() - 1));
    }
    return true;
}

bool insertRowBelow(QTextCursor& cursor, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    const TableInfo& table = pos.table;
    int insertAfterLine = table.delimiterLine;
    if (pos.logicalRow > 0) {
        insertAfterLine = table.rows.at(pos.logicalRow + 1).line;
    }
    const QString newRow = makeRowText(emptyCells(table.columnCount), table.rows.first().indent);
    QTextDocument* doc = cursor.document();
    const QTextBlock block = doc->findBlockByNumber(insertAfterLine);
    if (!block.isValid()) {
        return setError(error, QStringLiteral("无法定位表格行"));
    }
    const int insertPos = block.position() + block.length() - 1;

    cursor.beginEditBlock();
    QTextCursor edit(doc);
    edit.setPosition(insertPos);
    edit.insertText(QStringLiteral("\n") + newRow);
    cursor.endEditBlock();

    const TableInfo updated = findTableAtLine(doc, table.headerLine);
    if (updated.valid) {
        const int newLine = insertAfterLine + 1;
        const int rowIndex = qBound(0, newLine - updated.headerLine, updated.rows.size() - 1);
        selectCellSpan(cursor, updated, rowIndex, qMin(pos.column, updated.columnCount - 1), true);
    } else {
        cursor.setPosition(qBound(0, insertPos, doc->characterCount() - 1));
    }
    return true;
}

bool deleteRow(QTextCursor& cursor, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    const TableInfo table = pos.table;
    QTextDocument* doc = cursor.document();
    const int column = qMin(pos.column, qMax(0, table.columnCount - 1));

    if (pos.logicalRow == 0) {
        if (table.dataRowCount() == 0) {
            const int deletePos = blockStart(doc, table.headerLine);
            cursor.beginEditBlock();
            replaceLineRange(doc, table.headerLine, table.delimiterLine, QStringList());
            cursor.endEditBlock();
            cursor.setPosition(qBound(0, deletePos, doc->characterCount() - 1));
            return true;
        }
        // 删除表头：把首数据行提升为表头，保留原分隔行。
        const TableRowInfo& firstData = table.rows.at(2);
        QStringList promotedCells;
        for (int c = 0; c < table.columnCount; ++c) {
            if (c < firstData.cells.size()) {
                const TableCellSpan& cell = firstData.cells.at(c);
                promotedCells.append(firstData.text.mid(cell.start, cell.end - cell.start));
            } else {
                promotedCells.append(QString());
            }
        }
        const QString newHeader = makeRowText(promotedCells, table.rows.first().indent);
        const QStringList replacement{newHeader, table.rows.at(1).text};
        cursor.beginEditBlock();
        const bool replaced = replaceLineRange(doc, table.headerLine, table.headerLine + 2, replacement);
        cursor.endEditBlock();
        if (!replaced) {
            return setError(error, QStringLiteral("无法删除表头行"));
        }
        const TableInfo updated = findTableAtLine(doc, table.headerLine);
        if (updated.valid) {
            selectCellSpan(cursor, updated, 0, qMin(column, updated.columnCount - 1), true);
        }
        return true;
    }

    const TableRowInfo& row = table.rows.at(pos.logicalRow + 1);
    const int deletedLine = row.line;
    const int deletePos = blockStart(doc, deletedLine);
    const int remainingData = table.dataRowCount() - 1;
    const int targetLogical = remainingData <= 0 ? 0 : qMin(pos.logicalRow, remainingData);

    cursor.beginEditBlock();
    const bool deleted = replaceLineRange(doc, deletedLine, deletedLine, QStringList());
    cursor.endEditBlock();
    if (!deleted) {
        return setError(error, QStringLiteral("无法删除当前行"));
    }
    const TableInfo updated = findTableAtLine(doc, table.headerLine);
    if (updated.valid) {
        int rowIndex = 0;
        if (targetLogical > 0) {
            rowIndex = qMin(targetLogical + 1, updated.rows.size() - 1);
        }
        selectCellSpan(cursor, updated, rowIndex, qMin(column, updated.columnCount - 1), true);
    } else {
        cursor.setPosition(qBound(0, deletePos, doc->characterCount() - 1));
    }
    return true;
}

namespace {

bool modifyColumn(QTextCursor& cursor, bool insert, bool insertRight, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    const TableInfo table = pos.table;
    const int columns = table.columnCount;
    if (columns <= 0) {
        return setError(error, QStringLiteral("无法定位表格"));
    }
    if (insert && columns >= kMaxTableColumns) {
        return setError(error, QStringLiteral("表格列数已达上限（%1 列）").arg(kMaxTableColumns));
    }
    if (!insert && columns <= 1) {
        return setError(error, QStringLiteral("表格至少保留 1 列"));
    }
    const int column = qBound(0, pos.column, columns - 1);
    const int targetColumn = insert ? (insertRight ? column + 1 : column) : column;
    const int indent = table.rows.first().indent;

    QStringList headerCells = cellTexts(table.rows.at(0), columns);
    QStringList delimiterCells = cellTexts(table.rows.at(1), columns);
    if (insert) {
        const int at = qBound(0, targetColumn, headerCells.size());
        headerCells.insert(at, QString());
        delimiterCells.insert(qBound(0, targetColumn, delimiterCells.size()), QStringLiteral("---"));
    } else {
        headerCells.removeAt(qBound(0, targetColumn, headerCells.size() - 1));
        delimiterCells.removeAt(qBound(0, targetColumn, delimiterCells.size() - 1));
    }

    QStringList newLines;
    newLines.append(makeRowText(headerCells, indent));
    newLines.append(makeRowText(delimiterCells, indent));
    for (int i = 2; i < table.rows.size(); ++i) {
        QStringList cells = cellTexts(table.rows.at(i), columns);
        if (insert) {
            cells.insert(qBound(0, targetColumn, cells.size()), QString());
        } else if (targetColumn < cells.size()) {
            cells.removeAt(targetColumn);
        }
        newLines.append(makeRowText(cells, indent));
    }

    QTextDocument* doc = cursor.document();
    cursor.beginEditBlock();
    const bool replaced = replaceLineRange(doc, table.headerLine, table.lastLine, newLines);
    cursor.endEditBlock();
    if (!replaced) {
        return setError(error, QStringLiteral("无法修改表格列"));
    }
    const TableInfo updated = findTableAtLine(doc, table.headerLine);
    if (updated.valid) {
        const int rowIndex = qBound(0, currentRowIndex(pos), updated.rows.size() - 1);
        const int finalColumn = qMin(targetColumn, updated.columnCount - 1);
        selectCellSpan(cursor, updated, rowIndex, finalColumn, true);
    }
    return true;
}

} // namespace

bool insertColumnLeft(QTextCursor& cursor, QString* error)
{
    return modifyColumn(cursor, true, false, error);
}

bool insertColumnRight(QTextCursor& cursor, QString* error)
{
    return modifyColumn(cursor, true, true, error);
}

bool deleteColumn(QTextCursor& cursor, QString* error)
{
    return modifyColumn(cursor, false, false, error);
}

bool setColumnAlignment(QTextCursor& cursor, TableAlignment alignment, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    const TableInfo table = pos.table;
    const int column = qBound(0, pos.column, table.columnCount - 1);
    if (table.rows.size() < 2) {
        return setError(error, QStringLiteral("无法定位表格分隔行"));
    }
    const TableRowInfo& delimiter = table.rows.at(1);
    if (column >= delimiter.cells.size()) {
        return setError(error, QStringLiteral("列超出表格范围"));
    }
    const TableCellSpan& cell = delimiter.cells.at(column);
    const QString oldMarker = delimiter.text.mid(cell.start, cell.end - cell.start);
    const int width = qMax(oldMarker.size(), preferredMarkerWidth(alignment));
    const QString newMarker = markerForWidth(alignment, width);
    if (newMarker == oldMarker) {
        return true;
    }

    const int rowIndex = currentRowIndex(pos);
    const TableRowInfo& cursorRow = table.rows.at(rowIndex);
    int offsetInCell = 0;
    if (column < cursorRow.cells.size()) {
        const TableCellSpan& cursorCell = cursorRow.cells.at(column);
        offsetInCell = qBound(0, cursor.positionInBlock() - cursorCell.start,
                              cursorCell.end - cursorCell.start);
    }

    QTextDocument* doc = cursor.document();
    const QTextBlock delimiterBlock = doc->findBlockByNumber(table.delimiterLine);
    if (!delimiterBlock.isValid()) {
        return setError(error, QStringLiteral("无法定位表格分隔行"));
    }
    cursor.beginEditBlock();
    QTextCursor edit(doc);
    edit.setPosition(delimiterBlock.position() + cell.start);
    edit.setPosition(delimiterBlock.position() + cell.end, QTextCursor::KeepAnchor);
    edit.insertText(newMarker);
    cursor.endEditBlock();

    const TableInfo updated = findTableAtLine(doc, table.headerLine);
    if (updated.valid) {
        restoreCellCaret(cursor, updated, qBound(0, rowIndex, updated.rows.size() - 1),
                         qMin(column, updated.columnCount - 1), offsetInCell);
    }
    return true;
}

bool formatTable(QTextCursor& cursor, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    const TableInfo table = pos.table;
    if (table.rows.isEmpty()) {
        return setError(error, QStringLiteral("无法定位表格"));
    }
    const int rowIndex = currentRowIndex(pos);
    const int column = qBound(0, pos.column, qMax(0, table.columnCount - 1));
    int offsetInCell = 0;
    if (rowIndex < table.rows.size() && column < table.rows.at(rowIndex).cells.size()) {
        const TableCellSpan& cell = table.rows.at(rowIndex).cells.at(column);
        offsetInCell = qBound(0, cursor.positionInBlock() - cell.start, cell.end - cell.start);
    }

    QVector<QStringList> inputRows;
    inputRows.append(cellTexts(table.rows.at(0), 0));
    for (int i = 2; i < table.rows.size(); ++i) {
        inputRows.append(cellTexts(table.rows.at(i), 0));
    }
    QStringList oldLines;
    for (const TableRowInfo& row : table.rows) {
        oldLines.append(row.text);
    }
    const QStringList newLines = buildFormattedTableLines(inputRows, table.alignments,
                                                          table.rows.first().indent);
    if (newLines == oldLines) {
        return true;
    }

    QTextDocument* doc = cursor.document();
    cursor.beginEditBlock();
    const bool replaced = replaceLineRange(doc, table.headerLine, table.lastLine, newLines);
    cursor.endEditBlock();
    if (!replaced) {
        return setError(error, QStringLiteral("无法整理表格"));
    }
    const TableInfo updated = findTableAtLine(doc, table.headerLine);
    if (updated.valid) {
        restoreCellCaret(cursor, updated, qBound(0, rowIndex, updated.rows.size() - 1),
                         qMin(column, updated.columnCount - 1), offsetInCell);
    }
    return true;
}

bool navigateTableCell(QTextCursor& cursor, bool backward, bool appendRowAtEnd, QString* error)
{
    TableCursorPosition pos;
    if (!locateTableOrFail(cursor, &pos, error)) {
        return false;
    }
    QTextDocument* doc = cursor.document();
    const TableInfo table = pos.table;
    const int columns = table.columnCount;
    const int dataCount = table.dataRowCount();
    const int currentRow = pos.logicalRow;
    const int currentColumn = qBound(0, pos.column, columns - 1);

    int targetRow = currentRow;
    int targetColumn = currentColumn;
    if (!backward) {
        if (currentColumn + 1 < columns) {
            targetColumn = currentColumn + 1;
        } else if (currentRow < dataCount) {
            targetRow = currentRow + 1;
            targetColumn = 0;
        } else if (appendRowAtEnd) {
            targetRow = dataCount + 1;
            targetColumn = 0;
        } else {
            targetRow = currentRow;
            targetColumn = currentColumn;
        }
    } else {
        if (currentColumn > 0) {
            targetColumn = currentColumn - 1;
        } else if (currentRow > 0) {
            targetRow = currentRow - 1;
            targetColumn = columns - 1;
        } else {
            targetRow = 0;
            targetColumn = 0;
        }
    }

    if (targetRow > dataCount) {
        const QString newRow = makeRowText(emptyCells(columns), table.rows.first().indent);
        const QTextBlock lastBlock = doc->findBlockByNumber(table.lastLine);
        if (!lastBlock.isValid()) {
            return setError(error, QStringLiteral("无法追加表格行"));
        }
        cursor.beginEditBlock();
        QTextCursor edit(doc);
        edit.setPosition(lastBlock.position() + lastBlock.length() - 1);
        edit.insertText(QStringLiteral("\n") + newRow);
        cursor.endEditBlock();
        TableInfo updated = findTableAtLine(doc, table.lastLine + 1);
        if (!updated.valid) {
            updated = findTableAtLine(doc, table.lastLine);
        }
        if (updated.valid) {
            selectCellSpan(cursor, updated, updated.rows.size() - 1, 0, true);
        }
        return true;
    }

    int rowIndex = targetRow == 0 ? 0 : targetRow + 1;
    TableInfo currentTable = table;
    if (rowIndex < currentTable.rows.size()
        && targetColumn >= currentTable.rows.at(rowIndex).cells.size()) {
        // 短行缺少目标虚拟单元格：先补齐该行再定位。
        const TableRowInfo& row = currentTable.rows.at(rowIndex);
        QStringList cells;
        for (int c = 0; c < columns; ++c) {
            if (c < row.cells.size()) {
                const TableCellSpan& cell = row.cells.at(c);
                cells.append(row.text.mid(cell.start, cell.end - cell.start));
            } else {
                cells.append(QString());
            }
        }
        const QString newRowText = makeRowText(cells, row.indent);
        if (newRowText != row.text) {
            const QTextBlock block = doc->findBlockByNumber(row.line);
            if (!block.isValid()) {
                return setError(error, QStringLiteral("无法定位表格行"));
            }
            cursor.beginEditBlock();
            QTextCursor edit(doc);
            edit.setPosition(block.position());
            edit.setPosition(block.position() + row.text.size(), QTextCursor::KeepAnchor);
            edit.insertText(newRowText);
            cursor.endEditBlock();
            currentTable = findTableAtLine(doc, row.line);
            if (!currentTable.valid) {
                return setError(error, QStringLiteral("无法定位表格"));
            }
            rowIndex = qBound(0, rowIndex, currentTable.rows.size() - 1);
        }
    }
    selectCellSpan(cursor, currentTable, rowIndex, targetColumn, true);
    return true;
}

} // namespace qingmo
