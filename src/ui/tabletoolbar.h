// QingMo - 表格编辑工具条
#pragma once

#include "editor/tableactions.h"
#include "theme.h"

#include <QHash>
#include <QPointer>
#include <QToolBar>

class QAction;
class QMenu;

namespace qingmo {

class CodeEditor;

/**
 * 表格编辑工具条。
 *
 * 按钮与主菜单“表格”、编辑器右键菜单共用同一组命令与启用状态：
 * 插入表格始终可用，其余命令仅在当前编辑器光标位于 GFM 表格内时启用。
 */
class TableToolBar : public QToolBar
{
    Q_OBJECT

public:
    explicit TableToolBar(QWidget* parent = nullptr);

    /** 绑定当前活动编辑器；传 nullptr 表示无活动标签。 */
    void setEditor(CodeEditor* editor);
    CodeEditor* editor() const;

    /** 按主题前景色刷新线性图标。 */
    void setTheme(const Theme& theme);

    /** 将全部表格命令添加到外部菜单（共享动作对象，含快捷键与图标）。 */
    void addCommandsToMenu(QMenu* menu);

    /** 按命令类型获取动作对象。 */
    QAction* action(TableCommand command) const;

signals:
    /** 表格操作失败时的提示信息。 */
    void statusMessage(const QString& message);

private slots:
    void updateState();

private:
    void execute(TableCommand command);
    void configureButton(TableCommand command);

    QHash<int, QAction*> actions_;
    QPointer<CodeEditor> editor_;
    Theme theme_;
};

} // namespace qingmo
