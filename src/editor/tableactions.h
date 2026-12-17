// QingMo - 表格编辑命令定义、启用判断与线性图标
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>
#include <QTextCursor>

namespace qingmo {

/** 表格编辑命令（工具条、主菜单与右键菜单共用）。 */
enum class TableCommand {
    InsertTable,
    InsertRowAbove,
    InsertRowBelow,
    DeleteRow,
    InsertColumnLeft,
    InsertColumnRight,
    DeleteColumn,
    AlignDefault,
    AlignLeft,
    AlignCenter,
    AlignRight,
    FormatTable
};

/** 命令中文名称（按钮、菜单文本）。 */
QString tableCommandText(TableCommand command);

/** 命令提示文本（toolTip）。 */
QString tableCommandToolTip(TableCommand command);

/** 命令状态栏提示（statusTip）。 */
QString tableCommandStatusTip(TableCommand command);

/** 命令无障碍名称（accessibleName）。 */
QString tableCommandAccessibleName(TableCommand command);

/** 生成随主题着色的线性表格图标（64x64 设计坐标系）。 */
QIcon makeTableCommandIcon(TableCommand command, const QColor& color);

/** 命令在当前光标下是否可用（插入表格仅需有效光标，其余需位于表格内）。 */
bool isTableCommandEnabled(const QTextCursor& cursor, TableCommand command);

/**
 * 执行表格命令并更新 cursor。
 *
 * @param cursor 当前光标；成功后更新到操作后的合理位置。
 * @param command 命令。
 * @param error 失败原因（可为 nullptr）。
 * @return 成功返回 true；失败不修改文档。
 */
bool applyTableCommand(QTextCursor& cursor, TableCommand command, QString* error = nullptr);

} // namespace qingmo
