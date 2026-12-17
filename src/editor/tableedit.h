// QingMo - GFM 管道表格编辑核心逻辑（无界面，可单测）
#pragma once

#include <QString>
#include <QTextCursor>
#include <QVector>

class QTextDocument;

namespace qingmo {

/** 表格列对齐方式（对应分隔行 --- / :--- / :---: / ---:）。 */
enum class TableAlignment {
    Default,
    Left,
    Center,
    Right
};

/** 表格单元格解析结果（偏移均相对于所在行文本）。 */
struct TableCellSpan {
    /** 去除首尾空白后的内容起始偏移。 */
    int start = 0;
    /** 去除首尾空白后的内容结束偏移（不含）；空单元格时 start == end。 */
    int end = 0;
    /** 两侧竖线之间的原始区间起点。 */
    int interiorStart = 0;
    /** 两侧竖线之间的原始区间终点（不含）。 */
    int interiorEnd = 0;
};

/** 表格单行解析结果。 */
struct TableRowInfo {
    /** 文档块号（0-based 行号）。 */
    int line = 0;
    /** 行原文（不含换行）。 */
    QString text;
    /** 行首空格缩进（0..3）。 */
    int indent = 0;
    /** 是否存在首部竖线。 */
    bool leadingPipe = false;
    /** 是否存在尾部竖线。 */
    bool trailingPipe = false;
    /** 拆分后的单元格区间。 */
    QVector<TableCellSpan> cells;
};

/** 一个完整 GFM 表格块的解析结果。 */
struct TableInfo {
    /** 是否为合法表格（包含表头与分隔行）。 */
    bool valid = false;
    /** 表头行块号。 */
    int headerLine = -1;
    /** 分隔行块号。 */
    int delimiterLine = -1;
    /** 首数据行块号（无数据行时等于 headerLine + 2）。 */
    int firstDataLine = -1;
    /** 表格最后一行块号（无数据行时为分隔行）。 */
    int lastLine = -1;
    /** 列数（以表头与分隔行共同列数为准）。 */
    int columnCount = 0;
    /** 各列对齐方式。 */
    QVector<TableAlignment> alignments;
    /** rows[0] 为表头行，rows[1] 为分隔行，rows[2..] 为数据行。 */
    QVector<TableRowInfo> rows;

    /** 数据行数量（不含表头与分隔行）。 */
    int dataRowCount() const { return qMax(0, rows.size() - 2); }
};

/** 光标在表格中的位置信息。 */
struct TableCursorPosition {
    /** 光标是否位于表格内。 */
    bool inTable = false;
    /** 光标是否位于分隔行。 */
    bool onDelimiter = false;
    /** 逻辑行号：0 表示表头（分隔行归入 0），1.. 表示数据行。 */
    int logicalRow = -1;
    /** 0-based 列号（已限制在表格列数范围内）。 */
    int column = -1;
    /** 数据行数量。 */
    int dataRowCount = 0;
    /** 表格列数。 */
    int columnCount = 0;
    /** 当前列对齐方式。 */
    TableAlignment alignment = TableAlignment::Default;
    /** 光标所在表格的完整解析信息。 */
    TableInfo table;
};

/**
 * 解析单行管道表格行。
 *
 * 支持无首尾竖线、0..3 空格缩进、转义 \| 与行内代码反引号内的 | 不拆分。
 * requirePipe 为 false 时，允许无任何竖线的数据行按单个单元格解析。
 *
 * @param line 行文本（不含换行）。
 * @param lineNumber 行号，仅写入结果。
 * @param out 解析结果。
 * @param requirePipe 是否必须包含未转义竖线。
 * @return 解析成功返回 true。
 */
bool parseTableRow(const QString& line, int lineNumber, TableRowInfo* out, bool requirePipe = true);

/**
 * 解析分隔行的各列对齐方式。
 *
 * 单元格须匹配 :?-+:?，且行内至少有一个竖线。
 *
 * @param row 已解析的分隔行。
 * @param alignments 输出对齐方式列表。
 * @return 合法分隔行返回 true。
 */
bool parseTableAlignmentRow(const TableRowInfo& row, QVector<TableAlignment>* alignments);

/**
 * 查找包含指定行号的 GFM 表格块。
 *
 * 表头与分隔行列数必须一致；数据行持续到空行、列表项、引用块、
 * 分隔线或 4 空格缩进行等块级中断为止。
 *
 * @param document 文档。
 * @param lineNumber 0-based 块号。
 * @return 合法表格信息；不在表格内时 valid 为 false。
 */
TableInfo findTableAtLine(const QTextDocument* document, int lineNumber);

/** 光标是否位于表格内。 */
bool isCursorInTable(const QTextCursor& cursor);

/** 解析光标所在表格及行列位置。 */
TableCursorPosition locateCursorInTable(const QTextCursor& cursor);

/**
 * 获取光标所在列的对齐方式。
 * @param cursor 光标。
 * @param alignment 输出对齐方式。
 * @return 光标位于表格内返回 true。
 */
bool currentColumnAlignment(const QTextCursor& cursor, TableAlignment* alignment);

/**
 * 按东亚宽字符（占 2 列）计算字符串显示宽度。
 * 组合符号与零宽格式字符计 0，常见全角/中文/Emoji 计 2。
 */
int displayWidth(const QString& text);

/**
 * 在光标处插入规范对齐的 GFM 表格。
 *
 * 表格单独成块并与相邻文本保持空行分隔；选区会被替换。
 *
 * @param cursor 当前光标，成功后选中首个表头单元格内容。
 * @param rows 含表头的总行数（最小 2，默认 2 即表头 + 1 数据行）。
 * @param columns 列数（1..32，默认 2）。
 * @param error 失败原因（可为 nullptr）。
 * @return 成功返回 true；参数非法时不修改文档。
 */
bool insertTable(QTextCursor& cursor, int rows = 2, int columns = 2, QString* error = nullptr);

/** 在当前行上方插入空行（表头行上方不可插入）。 */
bool insertRowAbove(QTextCursor& cursor, QString* error = nullptr);

/** 在当前行下方插入空行（表头/分隔行下方插入为首数据行）。 */
bool insertRowBelow(QTextCursor& cursor, QString* error = nullptr);

/**
 * 删除当前行。
 *
 * 删除表头时把首数据行提升为表头；仅含表头的表格会整体删除。
 */
bool deleteRow(QTextCursor& cursor, QString* error = nullptr);

/** 在当前列左侧插入空列，同步全部行与分隔行列数。 */
bool insertColumnLeft(QTextCursor& cursor, QString* error = nullptr);

/** 在当前列右侧插入空列，同步全部行与分隔行列数。 */
bool insertColumnRight(QTextCursor& cursor, QString* error = nullptr);

/** 删除当前列；至少保留 1 列，删除最后一列时安全失败。 */
bool deleteColumn(QTextCursor& cursor, QString* error = nullptr);

/**
 * 设置当前列对齐方式。
 *
 * 仅修改分隔行目标单元格内容，保留其余列的对齐、列宽与单元格内空格。
 */
bool setColumnAlignment(QTextCursor& cursor, TableAlignment alignment, QString* error = nullptr);

/**
 * 整理表格：按显示宽度对齐各列、规范列宽与分隔行，保持光标在表格内。
 */
bool formatTable(QTextCursor& cursor, QString* error = nullptr);

/**
 * Tab / Shift+Tab 单元格导航。
 *
 * 移动到下一/上一单元格并选中单元格文本（空单元格时定位在内部）；
 * 最后一格向后导航时可追加新行；首格向前导航保持在首格。
 *
 * @param cursor 当前光标；导航后更新到目标单元格。
 * @param backward true 为 Shift+Tab。
 * @param appendRowAtEnd 是否允许在最后一格向后导航时追加新行。
 * @param error 失败原因（可为 nullptr）。
 * @return 光标位于表格内并完成导航返回 true；不在表格内返回 false。
 */
bool navigateTableCell(QTextCursor& cursor, bool backward, bool appendRowAtEnd = true,
                       QString* error = nullptr);

} // namespace qingmo
