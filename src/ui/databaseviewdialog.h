// QingMo - 知识库数据库视图对话框
#pragma once

#include "knowledge/workspaceindex.h"

#include <QDialog>
#include <QMap>
#include <QStringList>
#include <QVector>

#include <memory>

class QAction;
class QCloseEvent;
class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QShowEvent;
class QTreeWidget;
class QTreeWidgetItem;

namespace qingmo {

class DatabaseViewStore;
struct DatabaseViewConfig;

/**
 * 数据库视图对话框：以可搜索、筛选、排序的表格浏览工作区全部笔记。
 *
 * 表格固定列：标题 / 标签 / 字数 / 修改时间 / 反链数 / 路径，
 * 并自动追加笔记 front matter 中出现过的自定义字段列（最多 8 列，按字母排序）。
 * 点击标题列或双击任意行发出 locationActivated，交由主窗口打开笔记。
 *
 * 多视图：顶部“视图”下拉框提供内置“全部笔记”与已保存视图，支持另存、更新、
 * 重命名、删除、设为默认以及自定义列可见性；配置持久化到 DatabaseViewStore。
 * 当前视图支持导出为 CSV（UTF-8 BOM，RFC 4180）或 Markdown 管道表格。
 */
class DatabaseViewDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 创建数据库视图对话框，使用默认视图配置文件路径。
     */
    explicit DatabaseViewDialog(QWidget* parent = nullptr);

    /**
     * 使用外部视图存储创建对话框（便于测试注入临时路径）。
     * store 的生命周期必须覆盖本对话框；store 为空时回退到内部默认存储。
     */
    explicit DatabaseViewDialog(DatabaseViewStore* store, QWidget* parent = nullptr);

    /** 析构时尽力持久化当前视图未保存的修改。 */
    ~DatabaseViewDialog() override;

    /**
     * 刷新表格数据；可反复调用。
     * @param snapshot 工作区快照；为空时清空数据并显示空状态。
     */
    void setSnapshot(const WorkspaceSnapshot* snapshot);

    /** 返回当前激活视图的 id；内置视图“全部笔记”返回空字符串。 */
    QString currentViewId() const;

    /** 返回当前激活视图的显示名称（内置视图返回“全部笔记”）。 */
    QString currentViewName() const;

    /**
     * 将当前筛选、标签、排序与列可见性保存为新视图，并立即切换为当前视图。
     * @param name 新视图名称（去空白后非空且不能与已有视图或内置视图重名）。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool saveCurrentViewAs(const QString& name, QString* error = nullptr);

    /**
     * 用当前筛选、标签、排序与列可见性更新当前自定义视图并落盘。
     * 内置视图“全部笔记”不可更新，返回 false。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool updateCurrentView(QString* error = nullptr);

    /**
     * 重命名当前自定义视图并落盘；内置视图不可重命名。
     * @param newName 新名称（需满足非空、长度与唯一性约束）。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool renameCurrentView(const QString& newName, QString* error = nullptr);

    /**
     * 删除当前自定义视图并落盘；删除默认视图时按 Store 语义回退。
     * 内置视图“全部笔记”不可删除。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool deleteCurrentView(QString* error = nullptr);

    /**
     * 将当前自定义视图设为默认视图并落盘；内置视图不可设为默认。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool setCurrentViewAsDefault(QString* error = nullptr);

    /**
     * 切换到指定视图；viewId 为空表示内置视图“全部笔记”。
     * 切换前会把当前视图未保存的修改（筛选/标签/排序/列可见性）自动持久化。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool switchToView(const QString& viewId, QString* error = nullptr);

    /**
     * 导出当前视图的筛选、排序与可见列结果为文件。
     * 空结果仍导出表头；空结果与正常结果采用同一格式，不做二次确认。
     * @param filePath 目标文件绝对路径；父目录必须已存在。
     * @param format 导出格式："csv"（UTF-8 BOM + RFC 4180）或 "md"/"markdown"
     *               （GFM 管道表格，标题含视图名与日期）。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool exportCurrentView(const QString& filePath, const QString& format,
                           QString* error = nullptr) const;

    /**
     * 生成默认导出文件名：<工作区名>-<视图名>.csv/.md，非法文件名字符替换为下划线。
     * @param format "csv" 或 "md"/"markdown"；未知格式按 csv 处理。
     */
    QString suggestedExportFileName(const QString& format) const;

signals:
    /** 激活某篇笔记：打开文件并定位到开头（line 固定为 0）。 */
    void locationActivated(const QString& filePath, int line);

protected:
    /** 主题/调色板变化时刷新搜索框图标颜色与提示文字配色。 */
    void changeEvent(QEvent* event) override;
    /** 首次显示或再次显示时按已生效的样式刷新图标颜色与提示文字配色。 */
    void showEvent(QShowEvent* event) override;
    /** 关闭窗口前持久化当前视图未保存的修改。 */
    void closeEvent(QCloseEvent* event) override;
    /** 关闭对话框（含 Esc/关闭按钮）前持久化当前视图未保存的修改。 */
    void done(int result) override;

private:
    /** 按当前调色板刷新搜索框与按钮图标。 */
    void updateIcons();
    /** 按当前调色板与样式表刷新空态/无匹配占位文字颜色（保证 WCAG 对比度）。 */
    void updatePlaceholderColors();
    /** 按当前调色板刷新状态提示与“默认视图”标记的局部样式。 */
    void updatePaletteStyles();
    /** 一行笔记在界面中需要的全部数据。 */
    struct RowData {
        /** snapshot.notes 的 key（绝对路径）。 */
        QString key;
        /** 展示与跳转使用的路径（优先 NoteMeta.path）。 */
        QString path;
        /** 展示标题（为空时用文件名兜底）。 */
        QString title;
        /** 标签列表。 */
        QStringList tags;
        /** 字数。 */
        int wordCount = 0;
        /** 修改时间（epoch 毫秒）。 */
        qint64 modifiedMs = 0;
        /** 反向链接数量。 */
        int backlinkCount = 0;
        /** front matter 字段。 */
        QMap<QString, QString> frontMatter;
    };

    /** 构建界面布局与信号连接（不加载存储）。 */
    void buildUi();
    /** 加载视图存储、恢复默认视图并刷新视图控件。 */
    void initializeViews();
    /** 根据当前搜索关键字与标签筛选重建表格行。 */
    void refreshTable();
    /** 重建标签筛选下拉框，并尽量保持原选中项。 */
    void rebuildTagFilter();
    /** 用指定标签重建标签筛选下拉框；标签不在当前笔记中时临时追加并选中。 */
    void populateTagFilter(const QString& selectedTag);
    /** 重建表格列（固定列 + 自定义 front matter 列）。 */
    void updateColumns();
    /** 向表格追加一行笔记。 */
    void appendRow(const RowData& row);
    /** 判断笔记是否匹配搜索关键字（标题 / 路径 / 标签 / 字段，忽略大小写）。 */
    static bool matchesQuery(const RowData& row, const QString& query);
    /**
     * 处理行激活（单击标题列、双击行或 Enter）。
     * @return 命中有效笔记行时返回 true。
     */
    bool activateRow(QTreeWidgetItem* item);

    /** 重建视图下拉框条目（内置“全部笔记”+ 存储中的视图）并选中 currentViewId_。 */
    void refreshViewSelector();
    /** 应用内置默认视图或指定视图配置到搜索框、标签、排序、列可见性与表格。 */
    void applyViewConfigState(const DatabaseViewConfig* config);
    /** 按当前 sortKey_/sortOrder_ 恢复表头排序指示。 */
    void applySortIndicatorFromState();
    /** 按当前可见列状态刷新表格列隐藏状态与列菜单勾选状态。 */
    void applyColumnVisibility();
    /** 重建“显示列”菜单（自定义字段列可勾选）。 */
    void rebuildColumnMenu();
    /** 自定义列菜单勾选变化时更新列隐藏状态与脏标记。 */
    void onCustomColumnToggled(const QString& columnName, bool visible);
    /** 按当前控件状态构造视图配置。 */
    DatabaseViewConfig captureConfig(const QString& id, const QString& name) const;
    /** 返回当前表格中可见的自定义列（按表格列顺序）。 */
    QStringList currentVisibleCustomColumns() const;
    /** 根据视图配置列标识或名称解析表格列下标；无法解析返回 -1。 */
    int columnIndexForSortKey(const QString& sortKey) const;
    /** 返回表格列下标对应的配置列标识；无效列返回空字符串。 */
    QString sortKeyForColumn(int column) const;
    /** 更新视图相关按钮、默认标记与工具提示的可用状态。 */
    void updateViewButtons();
    /** 标记当前视图有未保存修改（程序化切换期间忽略）。 */
    void markDirty();
    /** 持久化当前自定义视图未保存的修改（内置视图的临时修改直接丢弃）。 */
    bool persistPendingChanges(QString* error);
    /** 在底部状态栏区域显示提示/错误信息。 */
    void showStatus(const QString& message, int tone = 0);
    /** 收集当前表格可见列与（按显示顺序）笔记行的导出数据。 */
    void collectVisibleExportData(QStringList* headers,
                                  QVector<QStringList>* rows,
                                  QVector<bool>* rightAligned) const;

    /** 外部传入或内部持有的视图存储。 */
    DatabaseViewStore* store_ = nullptr;
    /** 默认构造时持有的内部视图存储。 */
    std::unique_ptr<DatabaseViewStore> ownedStore_;

    /** 顶部搜索框。 */
    QLineEdit* searchEdit_ = nullptr;
    /** 搜索框前置搜索图标动作。 */
    QAction* searchIconAction_ = nullptr;
    /** 标签筛选下拉框。 */
    QComboBox* tagFilter_ = nullptr;
    /** 右上角笔记数量统计。 */
    QLabel* countLabel_ = nullptr;
    /** 视图选择下拉框。 */
    QComboBox* viewSelector_ = nullptr;
    /** 当前视图为默认视图时显示的标记。 */
    QLabel* defaultBadge_ = nullptr;
    /** 新视图名称输入框。 */
    QLineEdit* viewNameEdit_ = nullptr;
    /** 保存为新视图按钮。 */
    QPushButton* saveAsViewButton_ = nullptr;
    /** 列可见性菜单按钮。 */
    QPushButton* columnButton_ = nullptr;
    /** 自定义列可见性菜单。 */
    QMenu* columnMenu_ = nullptr;
    /** 用当前配置更新当前视图按钮。 */
    QPushButton* saveViewButton_ = nullptr;
    /** 重命名当前视图按钮。 */
    QPushButton* renameViewButton_ = nullptr;
    /** 删除当前视图按钮。 */
    QPushButton* deleteViewButton_ = nullptr;
    /** 设为默认视图按钮。 */
    QPushButton* defaultViewButton_ = nullptr;
    /** 导出当前视图按钮。 */
    QPushButton* exportButton_ = nullptr;
    /** 底部状态提示。 */
    QLabel* statusLabel_ = nullptr;
    /** 笔记表格。 */
    QTreeWidget* tree_ = nullptr;

    /** 当前快照中的全部笔记行。 */
    QVector<RowData> rows_;
    /** 动态追加的自定义字段列名。 */
    QStringList customColumns_;
    /** 全部标签（去重排序）。 */
    QStringList allTags_;
    /** 当前工作区根目录（用于默认导出文件名）。 */
    QString workspaceRoot_;
    /** 当前激活视图 id；空字符串表示内置视图“全部笔记”。 */
    QString currentViewId_;
    /** 当前排序配置列标识（title/tags/words/modified/backlinks/path 或自定义列名）。 */
    QString sortKey_ = QStringLiteral("title");
    /** 当前排序方向。 */
    Qt::SortOrder sortOrder_ = Qt::AscendingOrder;
    /** true 表示当前所有自定义列均显示（内置默认视图语义）。 */
    bool showAllCustomColumns_ = true;
    /** 当前自定义视图期望可见的自定义列列表。 */
    QStringList visibleCustomColumns_;
    /** 当前视图是否有未保存修改。 */
    bool dirty_ = false;
    /** 程序化更新界面期间抑制信号引发的脏标记。 */
    bool suppressDirty_ = false;
    /** 状态提示配色档位：0 中性，1 信息，2 错误。 */
    int statusTone_ = 0;

    /** 最近一次激活的路径，用于点击/双击去重。 */
    QString lastActivatedPath_;
    /** 最近一次激活时间（epoch 毫秒）。 */
    qint64 lastActivatedAtMs_ = 0;
};

} // namespace qingmo
