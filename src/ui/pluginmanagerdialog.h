// QingMo - 插件管理对话框（列表/详情/安装确认/启用开关/卸载）
#pragma once

#include "extensions/pluginmanager.h"
#include "theme.h"
#include "ui/extensionuistyle.h"

#include <QDialog>
#include <QSet>
#include <QString>

class QAction;
class QComboBox;
class QEvent;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QShowEvent;
class QSplitter;
class QStackedWidget;
class QWidget;

namespace qingmo {

/**
 * 插件安装确认对话框：展示包预检信息并让用户选择“仅安装 / 安装并启用”。
 *
 * - 包无效时只展示错误原因并禁用安装按钮；
 * - 不兼容时禁用“安装并启用”；
 * - 已安装且非更高版本时禁用安装按钮；
 * - 启用且模板冲突时提供冲突策略（默认重命名），选择覆盖需勾选二次确认。
 */
class PluginInstallConfirmDialog : public QDialog
{
    Q_OBJECT

public:
    /** 用户在确认框中的选择。 */
    enum class Choice {
        /** 取消/关闭。 */
        Cancel,
        /** 仅安装，不启用（第三方插件默认禁用）。 */
        InstallOnly,
        /** 安装并立即启用（视为权限同意）。 */
        InstallAndEnable
    };

    /**
     * 构造安装确认对话框。
     * @param preview 包预检结果（inspectPackage 返回值）。
     * @param parent 父窗口。
     */
    explicit PluginInstallConfirmDialog(const PluginPackagePreview& preview,
                                        QWidget* parent = nullptr);
    /** 析构。 */
    ~PluginInstallConfirmDialog() override;

    /** 应用亮/暗主题。 */
    void setTheme(const Theme& theme);
    /** 返回用户选择。 */
    Choice choice() const;
    /** 是否选择“安装并启用”。 */
    bool enableAfterInstall() const;
    /** 返回启用时使用的冲突策略。 */
    TemplateImportConflictPolicy conflictPolicy() const;
    /** 返回被检查的包路径。 */
    QString packagePath() const;

protected:
    /** 显示时刷新图标颜色。 */
    void showEvent(QShowEvent* event) override;
    /** 调色板/样式变化时刷新图标。 */
    void changeEvent(QEvent* event) override;

private:
    /** 切换冲突策略时更新确认勾选与按钮可用态。 */
    void updatePolicyUi();
    /** 切换冲突策略下拉项时刷新按钮状态。 */
    void updateActionButtons();
    /** 按当前主题刷新图标颜色。 */
    void updateIcons();
    /** 记录选择并关闭。 */
    void finishWith(Choice choice);

    /** 包预检结果。 */
    PluginPackagePreview m_preview;
    /** 用户选择。 */
    Choice m_choice = Choice::Cancel;
    /** 当前主题。 */
    Theme m_theme;
    /** 当前配色。 */
    ExtensionUiColors m_colors;
    /** 冲突策略下拉框。 */
    QComboBox* m_policyCombo = nullptr;
    /** 覆盖二次确认复选框。 */
    ExtensionCheckBox* m_overwriteConfirm = nullptr;
    /** 覆盖确认标签。 */
    QLabel* m_overwriteHint = nullptr;
    /** 冲突策略行容器。 */
    QWidget* m_policyRow = nullptr;
    /** 错误横幅。 */
    QLabel* m_errorBanner = nullptr;
    /** 兼容性提示横幅。 */
    QLabel* m_compatBanner = nullptr;
    /** 升级/已安装提示横幅。 */
    QLabel* m_installNote = nullptr;
    /** 取消/关闭按钮。 */
    QPushButton* m_cancelButton = nullptr;
    /** 仅安装按钮。 */
    QPushButton* m_installOnlyButton = nullptr;
    /** 安装并启用按钮。 */
    QPushButton* m_installEnableButton = nullptr;
};

/**
 * 启用插件确认对话框：确认权限、模板冲突策略后启用。
 *
 * 模板冲突数 > 0 时提供冲突策略（默认重命名）；选择覆盖需勾选二次确认。
 */
class PluginEnableConfirmDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造启用确认对话框。
     * @param entry 待启用插件条目。
     * @param preview 包预检结果（用于提示模板冲突）。
     * @param parent 父窗口。
     */
    PluginEnableConfirmDialog(const PluginEntry& entry, const PluginPackagePreview& preview,
                              QWidget* parent = nullptr);
    /** 析构。 */
    ~PluginEnableConfirmDialog() override;

    /** 应用亮/暗主题。 */
    void setTheme(const Theme& theme);
    /** 返回用户选择的模板冲突策略。 */
    TemplateImportConflictPolicy conflictPolicy() const;

protected:
    /** 显示时刷新图标颜色。 */
    void showEvent(QShowEvent* event) override;
    /** 调色板/样式变化时刷新图标。 */
    void changeEvent(QEvent* event) override;

private:
    /** 按策略更新覆盖确认勾选与按钮可用态。 */
    void updatePolicyUi();
    /** 按当前主题刷新图标颜色。 */
    void updateIcons();

    /** 当前主题。 */
    Theme m_theme;
    /** 当前配色。 */
    ExtensionUiColors m_colors;
    /** 冲突策略下拉框（无冲突时为空）。 */
    QComboBox* m_policyCombo = nullptr;
    /** 冲突策略行容器。 */
    QWidget* m_policyRow = nullptr;
    /** 覆盖二次确认复选框。 */
    ExtensionCheckBox* m_overwriteConfirm = nullptr;
    /** 确认启用按钮。 */
    QPushButton* m_confirmButton = nullptr;
    /** 当前包是否允许启用。 */
    bool m_canEnable = false;
};

/**
 * 卸载插件确认对话框：默认“取消”，可选同时移除未修改的插件模板。
 */
class PluginUninstallConfirmDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造卸载确认对话框。
     * @param entry 待卸载的用户插件条目。
     * @param templateCount 插件导入的模板条数；>0 时显示移除模板复选框。
     * @param parent 父窗口。
     */
    PluginUninstallConfirmDialog(const PluginEntry& entry, int templateCount,
                                 QWidget* parent = nullptr);
    /** 析构。 */
    ~PluginUninstallConfirmDialog() override;

    /** 应用亮/暗主题。 */
    void setTheme(const Theme& theme);
    /** 是否同时移除未修改的插件模板（默认 false）。 */
    bool removeTemplates() const;

protected:
    /** 显示时刷新图标颜色。 */
    void showEvent(QShowEvent* event) override;
    /** 调色板/样式变化时刷新图标。 */
    void changeEvent(QEvent* event) override;

private:
    /** 按当前主题刷新图标颜色。 */
    void updateIcons();

    /** 当前主题。 */
    Theme m_theme;
    /** 当前配色。 */
    ExtensionUiColors m_colors;
    /** 移除未修改模板复选框（模板数为 0 时为空）。 */
    ExtensionCheckBox* m_removeTemplatesBox = nullptr;
    /** 取消按钮（默认）。 */
    QPushButton* m_cancelButton = nullptr;
};

/**
 * 插件管理对话框（非模态双栏）。
 *
 * 左侧按名称/作者/ID 搜索并按状态筛选插件卡片；右侧展示详情、权限、贡献、
 * 来源路径与错误详情，提供启用开关、卸载与安装入口。外部的 PluginManager
 * 不归本对话框所有；管理器信号变化时自动刷新并尽量保留选中项。
 *
 * 键盘：Ctrl+F 聚焦搜索；Up/Down 切换列表；Space 在列表/详情切换启用；
 * Esc 或“关闭”按钮关闭；Tab 顺序 搜索→筛选→安装→列表→详情开关→打开目录→卸载→关闭。
 */
class PluginManagerDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造插件管理对话框。
     * @param manager 插件管理器（非拥有，生命周期由调用方保证）。
     * @param parent 父窗口。
     */
    explicit PluginManagerDialog(PluginManager* manager, QWidget* parent = nullptr);
    /** 析构。 */
    ~PluginManagerDialog() override;

    /** 返回绑定的插件管理器。 */
    PluginManager* manager() const;
    /** 应用亮/暗主题（主窗口切换主题时调用；未调用时按调色板明暗回退）。 */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    Theme currentTheme() const;

    /** 重新扫描插件目录并刷新界面（保留搜索、筛选与选中项）。 */
    void refresh();
    /** 从管理器当前条目刷新界面（不重新扫描磁盘）。 */
    void rebuildFromManager();

    /** 选中指定 ID 的插件（条目存在或已选中时返回 true）。 */
    bool selectPlugin(const QString& id);
    /** 返回当前选中的插件 ID。 */
    QString selectedPluginId() const;

    /** 检查插件包并返回预检结果（不写任何文件）。 */
    PluginPackagePreview previewInstall(const QString& path) const;
    /**
     * 直接执行插件安装（不弹确认框，供确认对话框与测试调用）。
     * @param path 目录包或 .qingmo-plugin 路径。
     * @param enableAfterInstall 是否安装后立即启用。
     * @param allowUpgrade 已安装同 ID 时是否允许升级到更高版本。
     * @param policy 启用时模板冲突策略（默认 Rename）。
     * @param error 可选输出：失败原因。
     * @return 安装结果。
     */
    PluginInstallResult installFromPath(const QString& path, bool enableAfterInstall,
                                        bool allowUpgrade = true,
                                        TemplateImportConflictPolicy policy =
                                            TemplateImportConflictPolicy::Rename,
                                        QString* error = nullptr);
    /**
     * 打开安装确认对话框并执行用户选择（正常按钮流程使用）。
     * @param path 已选择的包路径。
     */
    void promptInstall(const QString& path);

    /**
     * 启用或停用指定插件（直接调用管理器并刷新界面）。
     * @param id 插件 ID。
     * @param enabled true 启用；false 停用。
     * @param policy 启用时模板冲突策略（默认 Rename）。
     * @param error 可选输出：失败原因。
     * @return 是否成功。
     */
    bool setPluginEnabled(const QString& id, bool enabled,
                          TemplateImportConflictPolicy policy =
                              TemplateImportConflictPolicy::Rename,
                          QString* error = nullptr);
    /**
     * 直接卸载用户插件（不弹确认框，供确认对话框与测试调用）。
     * @param id 插件 ID。
     * @param removeTemplates 是否同时移除未修改的插件模板（已修改的保留）。
     * @param error 可选输出：失败原因。
     * @param removedTemplates 可选输出：移除模板数。
     * @param keptModifiedTemplates 可选输出：保留的本地修改模板数。
     * @return 是否成功。
     */
    bool uninstallPluginById(const QString& id, bool removeTemplates = false,
                             QString* error = nullptr, int* removedTemplates = nullptr,
                             int* keptModifiedTemplates = nullptr);

signals:
    /** 对话框内操作产生的状态提示（中文）。 */
    void statusMessage(const QString& message);

protected:
    /** 显示时更新图标并在首次/再次打开时重新扫描插件目录。 */
    void showEvent(QShowEvent* event) override;
    /** 主题/调色板变化时刷新局部样式与图标。 */
    void changeEvent(QEvent* event) override;
    /** 列表/详情键盘处理（Space 切换启用，Ctrl+F 聚焦搜索）。 */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /** 构建界面与信号连接。 */
    void buildUi();
    /** 按主题刷新局部样式与图标。 */
    void applyTheme(const Theme& theme);
    /** 按当前主题刷新图标颜色。 */
    void updateIcons();
    /** 重新填充列表并保留选中项。 */
    void rebuildList();
    /** 按当前选中项刷新详情面板。 */
    void updateDetail();
    /** 更新空态页内容与可见性。 */
    void updateEmptyState(int visibleCount);
    /** 更新顶部统计徽标。 */
    void updateSummary();
    /** 更新底部状态文字与色调，并发出 statusMessage。 */
    void showStatus(const QString& text, const QString& tone, bool emitSignal = true);
    /** 设置操作进行中状态（禁用按钮并显示处理中）。 */
    void setOperationBusy(bool busy, const QString& label = QString());
    /** 当前筛选后的条目列表。 */
    QVector<PluginEntry> filteredEntries() const;
    /** 按 ID 取当前条目副本。 */
    bool findEntry(const QString& id, PluginEntry* out) const;
    /** 按当前选中 ID 与来源路径取条目副本（区分同 ID 冲突条目）。 */
    bool findSelectedEntry(PluginEntry* out) const;
    /** 状态徽标文字与色调。 */
    static QString badgeToneFor(PluginStatus status, bool policyDisabled);
    /** 权限标签重绘。 */
    void rebuildPermissionChips(const PluginEntry& entry);

    /** 插件管理器。 */
    PluginManager* m_manager = nullptr;
    /** 当前主题。 */
    Theme m_theme;
    /** 当前配色。 */
    ExtensionUiColors m_colors;
    /** 是否已显示过。 */
    bool m_shownOnce = false;
    /** 程序化更新控件时抑制联动。 */
    bool m_updatingUi = false;
    /** 操作进行中。 */
    bool m_busy = false;
    /** 当前选中的插件 ID。 */
    QString m_selectedId;
    /** 当前选中的插件来源路径（区分同 ID 冲突条目）。 */
    QString m_selectedPath;
    /** 本次会话已确认权限的插件 ID。 */
    QSet<QString> m_approvedEnableIds;

    // 顶部
    /** 统计徽标。 */
    QLabel* m_summaryLabel = nullptr;
    /** 搜索框。 */
    QLineEdit* m_searchEdit = nullptr;
    /** 搜索框前置图标动作。 */
    QAction* m_searchIconAction = nullptr;
    /** 筛选下拉框。 */
    QComboBox* m_filterCombo = nullptr;
    /** 刷新按钮。 */
    QPushButton* m_refreshButton = nullptr;
    /** 安装插件按钮。 */
    QPushButton* m_installButton = nullptr;
    // 左侧
    /** 列表/空态堆栈。 */
    QStackedWidget* m_listStack = nullptr;
    /** 插件列表。 */
    QListWidget* m_list = nullptr;
    /** 空态页。 */
    QWidget* m_emptyWidget = nullptr;
    /** 空态图标。 */
    QLabel* m_emptyIconLabel = nullptr;
    /** 空态标题。 */
    QLabel* m_emptyTitle = nullptr;
    /** 空态说明。 */
    QLabel* m_emptyDesc = nullptr;
    /** 空态安装按钮。 */
    QPushButton* m_emptyInstallButton = nullptr;
    /** 空态清除筛选按钮。 */
    QPushButton* m_emptyClearButton = nullptr;
    // 右侧
    /** 详情容器。 */
    QFrame* m_detailFrame = nullptr;
    /** 详情空页/内容堆栈。 */
    QStackedWidget* m_detailStack = nullptr;
    /** 详情滚动区。 */
    QScrollArea* m_detailScroll = nullptr;
    /** 详情内容。 */
    QWidget* m_detailContent = nullptr;
    /** 详情名称。 */
    QLabel* m_detailName = nullptr;
    /** 详情状态徽标。 */
    QLabel* m_detailBadge = nullptr;
    /** 详情 ID 行。 */
    QLabel* m_detailId = nullptr;
    /** 详情元信息行。 */
    QLabel* m_detailMeta = nullptr;
    /** 详情描述。 */
    QLabel* m_detailDescription = nullptr;
    /** 许可提醒横幅。 */
    QLabel* m_licenseBanner = nullptr;
    /** 错误横幅。 */
    QLabel* m_errorBanner = nullptr;
    /** 权限标签容器。 */
    QWidget* m_permissionsWidget = nullptr;
    /** 权限标签布局（自动换行）。 */
    ExtensionFlowLayout* m_permissionsLayout = nullptr;
    /** 贡献摘要。 */
    QLabel* m_contributionLabel = nullptr;
    /** 来源路径。 */
    QLineEdit* m_pathEdit = nullptr;
    /** 哈希短码。 */
    QLabel* m_shaLabel = nullptr;
    /** 启用开关。 */
    ExtensionCheckBox* m_enabledToggle = nullptr;
    // 底部
    /** 打开目录按钮。 */
    QPushButton* m_openDirButton = nullptr;
    /** 卸载按钮。 */
    QPushButton* m_uninstallButton = nullptr;
    /** 状态标签。 */
    QLabel* m_statusLabel = nullptr;
    /** 关闭按钮。 */
    QPushButton* m_closeButton = nullptr;
};

} // namespace qingmo
