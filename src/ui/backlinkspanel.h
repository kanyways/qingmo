// QingMo - 侧栏反向链接面板
#pragma once

#include "knowledge/workspaceindex.h"

#include <QWidget>

class QEvent;
class QShowEvent;
class QTreeWidget;
class QTreeWidgetItem;

namespace qingmo {

/**
 * 侧栏链接面板：展示当前笔记的反向链接、出链、未解析链接与标签。
 *
 * 只读取调用方传入的 WorkspaceSnapshot，不持有索引对象本身；
 * 面板本身不解析链接，出链与未解析链接统一交由主窗口处理。
 * 适合放在 220~320px 宽度的侧栏中使用。
 */
class BacklinksPanel : public QWidget
{
    Q_OBJECT

public:
    /** 创建链接面板。 */
    explicit BacklinksPanel(QWidget* parent = nullptr);

    /**
     * 刷新面板：显示当前文档反向链接、出链、未解析出链、标签。
     * @param snapshot 工作区快照；为空时清空并显示空状态。
     * @param currentFilePath 当前文档绝对路径。
     */
    void setSnapshot(const WorkspaceSnapshot* snapshot, const QString& currentFilePath);

signals:
    /** 点击反向链接：打开来源位置；line 为 0 起始行号。 */
    void locationActivated(const QString& filePath, int line);
    /** 点击出链/未解析链接：由主窗口解析目标并跳转。 */
    void wikiTargetActivated(const QString& target, const QString& heading);

protected:
    /** 首次显示/样式生效后刷新分组与占位文字颜色。 */
    void showEvent(QShowEvent* event) override;
    /** 主题/调色板变化时刷新分组与占位文字颜色。 */
    void changeEvent(QEvent* event) override;

private:
    /** 使用当前调色板重新计算可读的分组/占位颜色。 */
    void applyMutedColors();
    /**
     * 响应条目激活（双击、Enter 或程序触发）。
     * @return 条目属于可激活类型并已处理时返回 true。
     */
    bool activateItem(QTreeWidgetItem* item);
    /** 创建顶层分组条目。 */
    QTreeWidgetItem* addGroup(const QString& title);

    /** 单列链接树。 */
    QTreeWidget* tree_ = nullptr;
    /** 最近一次激活的条目，用于双击去重。 */
    QTreeWidgetItem* lastActivatedItem_ = nullptr;
    /** 最近一次激活时间（epoch 毫秒）。 */
    qint64 lastActivatedAtMs_ = 0;
};

} // namespace qingmo
