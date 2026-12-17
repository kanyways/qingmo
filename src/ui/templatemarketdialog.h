// QingMo - 离线模板集市对话框（来源管理 / 检索 / 预览 / 冲突预检 / 安装更新移除）
#pragma once

#include "extensions/templatemarket.h"
#include "theme.h"
#include "ui/extensionuistyle.h"

#include <QDialog>
#include <QString>
#include <QStringList>
#include <functional>

class QAction;
class QComboBox;
class QEvent;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QShowEvent;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QWidget;

namespace qingmo {

/**
 * 模板集市对话框（非模态双栏）。
 *
 * - 顶部工具栏：搜索、分类筛选、状态筛选（全部/未安装/可更新/已安装）、导入模板包、
 *   来源菜单（选择本地文件夹 / 导入索引 JSON / 输入在线集市地址 / 导入模板包 / 刷新 /
 *   清除网络缓存）。
 * - 左侧：集市条目卡片列表（标题、作者·版本、分类/标签、状态徽标）及引导/空态页。
 * - 右侧：详情（摘要、模板预览纯文本、冲突预检、策略、许可警告、安装/更新/移除）。
 * - 离线优先：默认不联网、无遥测；在线来源仅手动刷新，仅 HTTPS（测试模式可额外允许
 *   localhost HTTP），失败时展示离线缓存提示与错误横幅。
 * - 安装/更新默认重命名冲突模板，Overwrite 需二次确认。
 *
 * 键盘：Ctrl+F 聚焦搜索；Ctrl+R 刷新当前来源；Up/Down 切换列表；Esc 或“关闭”关闭；
 * Tab 顺序 搜索→分类→状态→导入模板包→来源→列表→模板列表→冲突策略→主按钮→移除→关闭。
 */
class TemplateMarketDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造模板集市对话框。
     * @param market 集市核心对象（非拥有，生命周期由调用方保证）。
     * @param parent 父窗口。
     */
    explicit TemplateMarketDialog(TemplateMarket* market, QWidget* parent = nullptr);
    /** 析构。 */
    ~TemplateMarketDialog() override;

    /** 返回绑定的集市核心对象。 */
    TemplateMarket* market() const;
    /** 应用亮/暗主题（主窗口切换主题时调用；未调用时按调色板明暗回退）。 */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    Theme currentTheme() const;

    /** 重新读取当前来源并刷新界面（保留搜索、分类、状态筛选与选中项）。 */
    void refresh();
    /** 按集市当前条目刷新界面（不重新读取磁盘来源）。 */
    void refreshFromMarket();

    /** 选择本地文件夹作为来源并刷新界面。 */
    bool loadLocalDirectory(const QString& dirPath, QString* error = nullptr);
    /** 导入 qingmo-market 索引 JSON 并刷新界面。 */
    bool importIndexFile(const QString& indexPath, QString* error = nullptr);
    /**
     * 加载在线集市索引并刷新界面（仅显式调用才会联网）。
     * 失败但已载入离线缓存时仍刷新界面并展示缓存警告与错误横幅。
     */
    bool loadRemoteIndex(const QUrl& url, QString* error = nullptr);
    /** 仅从离线缓存加载在线集市索引并刷新界面（不联网）。 */
    bool loadCachedRemoteIndex(const QUrl& url, QString* error = nullptr);
    /** 清除本地远程缓存并更新状态提示。 */
    bool clearRemoteCache(QString* error = nullptr);

    /** 选中指定条目（条目存在时返回 true）。 */
    bool selectItem(const QString& itemId);
    /** 返回当前选中条目 ID。 */
    QString selectedItemId() const;

    /** 返回当前冲突策略（冲突行隐藏或未选择时返回 Rename）。 */
    TemplateImportConflictPolicy conflictPolicy() const;
    /** 设置冲突策略下拉框当前项。 */
    void setConflictPolicy(TemplateImportConflictPolicy policy);

    /** Overwrite 二次确认注入回调：返回 true 表示用户确认覆盖。 */
    using OverwriteConfirmHandler =
        std::function<bool(const MarketItem& item, const MarketConflictSummary& summary)>;
    /** 注入 Overwrite 确认回调（测试/集成可替换默认确认框）。 */
    void setOverwriteConfirmHandler(OverwriteConfirmHandler handler);

    /** 移除二次确认注入回调：返回 true 表示用户确认移除。 */
    using RemoveConfirmHandler =
        std::function<bool(const MarketItem& item, const MarketInstalledRecord& record)>;
    /** 注入移除确认回调（测试/集成可替换默认确认框）。 */
    void setRemoveConfirmHandler(RemoveConfirmHandler handler);

    /** 在线集市地址输入注入回调：写入 url 并设置 accepted；返回 true 表示确认。 */
    using RemoteUrlPromptHandler = std::function<bool(QString* url)>;
    /** 注入在线地址输入回调（测试/集成可替换默认 QInputDialog；不影响手动输入路径）。 */
    void setRemoteUrlPromptHandler(RemoteUrlPromptHandler handler);

    /**
     * 直接安装指定条目（不弹确认框；Overwrite 需确认调用方传 confirmOverwrite=true）。
     */
    MarketOperationResult installItemById(const QString& itemId,
                                          TemplateImportConflictPolicy policy =
                                              TemplateImportConflictPolicy::Rename,
                                          bool confirmOverwrite = false);
    /**
     * 直接更新指定条目（不弹二次确认；Overwrite 需 confirmOverwrite=true）。
     */
    MarketOperationResult updateItemById(const QString& itemId,
                                         TemplateImportConflictPolicy policy =
                                             TemplateImportConflictPolicy::Rename,
                                         bool confirmOverwrite = false);
    /**
     * 直接移除指定条目的安装登记（不弹确认框）。
     * @param removeTemplates true 时调用 removeItem(id, true) 删除未修改模板并保留本地修改。
     */
    MarketOperationResult removeItemById(const QString& itemId, bool removeTemplates = true);

    /**
     * 直接导入单个 .qingmo-template 文件到模板存储（校验、冲突策略、保存与失败回滚）。
     * @param filePath 分享包路径。
     * @param policy 冲突策略（默认 Rename）。
     * @param confirmOverwrite Overwrite 时须为 true，否则拒绝。
     * @param error 可选输出：失败原因。
     * @return 是否成功。
     */
    bool importTemplatePackageFile(const QString& filePath,
                                   TemplateImportConflictPolicy policy =
                                       TemplateImportConflictPolicy::Rename,
                                   bool confirmOverwrite = false,
                                   QString* error = nullptr);

signals:
    /** 对话框内操作产生的状态提示（中文）。 */
    void statusMessage(const QString& message);

protected:
    /** 显示时刷新图标与界面（首次显示谨慎保留用户状态）。 */
    void showEvent(QShowEvent* event) override;
    /** 主题/调色板变化时刷新局部样式与图标。 */
    void changeEvent(QEvent* event) override;
    /** 列表键盘处理。 */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /** 构建界面与信号连接。 */
    void buildUi();
    /** 构建引导/空态页。 */
    QWidget* buildOnboardingPage();
    /** 构建来源为空页。 */
    QWidget* buildEmptySourcePage();
    /** 构建筛选无结果页。 */
    QWidget* buildEmptyFilteredPage();
    /** 构建详情面板。 */
    QWidget* buildDetailPanel();
    /** 应用主题。 */
    void applyTheme(const Theme& theme);
    /** 按当前主题刷新图标颜色。 */
    void updateIcons();
    /** 更新来源栏（名称/路径/警告）。 */
    void updateSourceBar();
    /** 更新在线来源信息横幅（在线/离线缓存/隐藏）。 */
    void updateRemoteBanner();
    /** 弹出在线集市地址输入框并尝试加载。 */
    void promptRemoteUrl();
    /** 重建分类下拉框并尽量保留当前分类。 */
    void rebuildCategoryCombo();
    /** 按当前筛选重建条目列表并保留选中。 */
    void rebuildList();
    /** 返回当前筛选后的条目（关键词+分类+状态）。 */
    QVector<MarketItem> filteredItems() const;
    /** 刷新详情面板。 */
    void updateDetail();
    /** 更新空态/引导页可见性。 */
    void updateEmptyState(int visibleCount);
    /** 更新顶部统计徽标。 */
    void updateSummary();
    /** 根据条目刷新模板预览列表与纯文本预览。 */
    void updateTemplatePreview(const MarketItem& item, bool parsed,
                               const TemplateSharePackage& package, const QString& parseError);
    /** 切换模板列表选中项时刷新正文预览。 */
    void showTemplatePreviewRow(int row);
    /** 根据当前选中条目更新详情徽标与按钮状态。 */
    void updateDetailActions(const MarketItem& item, bool conflictOk,
                             const MarketConflictSummary& summary);
    /** 详情行操作：执行主按钮（安装/更新，含 Overwrite 二次确认）。 */
    void onPrimaryClicked();
    /** 详情行操作：执行移除（含二次确认）。 */
    void onRemoveClicked();
    /** 请求覆盖确认（使用注入回调或默认确认框）。 */
    bool requestOverwriteConfirm(const MarketItem& item, const MarketConflictSummary& summary);
    /** 请求移除确认（使用注入回调或默认确认框）。 */
    bool requestRemoveConfirm(const MarketItem& item, const MarketInstalledRecord& record);
    /** 弹出文件选择并导入单个模板包。 */
    void chooseTemplatePackage();
    /** 显示导入模板包确认框并执行导入。 */
    void promptImportTemplatePackage(const QString& path);
    /** 显示底部状态并发出信号。 */
    void showStatus(const QString& text, const QString& tone, bool emitSignal = true);
    /** 设置忙状态（禁用控件并显示不确定进度条）。 */
    void setBusy(bool busy);
    /** 显示来源错误横幅（可重试）。 */
    void showSourceError(const QString& text, int retryAction, const QString& retryPath);
    /** 隐藏来源错误横幅。 */
    void clearSourceError();
    /** 移除已安装条目提示信息文本。 */
    static QString installedInfoText(const MarketItem& item,
                                     const MarketInstalledRecord& record);
    /** 状态徽标文字与色调。 */
    static void badgeForItem(const MarketItem& item, QString* text, QString* tone);

    /** 集市核心。 */
    TemplateMarket* m_market = nullptr;
    /** 当前主题。 */
    Theme m_theme;
    /** 当前配色。 */
    ExtensionUiColors m_colors;
    /** 是否已显示过。 */
    bool m_shownOnce = false;
    /** 忙状态。 */
    bool m_busy = false;
    /** 程序化更新时抑制联动。 */
    bool m_updatingUi = false;
    /** 当前选中条目 ID。 */
    QString m_selectedItemId;
    /** 当前焦点模板预览的解析结果。 */
    TemplateSharePackage m_previewPackage;
    /** 是否成功解析当前条目模板包。 */
    bool m_previewParsed = false;
    /** 最近一次失败来源操作（0 无 / 1 本地目录 / 2 索引）。 */
    int m_lastSourceAction = 0;
    /** 最近一次失败来源路径（重试使用）。 */
    QString m_lastSourcePath;
    /** Overwrite 确认回调。 */
    OverwriteConfirmHandler m_overwriteConfirm;
    /** 移除确认回调。 */
    RemoveConfirmHandler m_removeConfirm;
    /** 在线地址输入回调。 */
    RemoteUrlPromptHandler m_remoteUrlPrompt;

    // 顶部
    /** 统计徽标。 */
    QLabel* m_summaryLabel = nullptr;
    /** 搜索框。 */
    QLineEdit* m_searchEdit = nullptr;
    /** 搜索框前置图标动作。 */
    QAction* m_searchIconAction = nullptr;
    /** 分类筛选。 */
    QComboBox* m_categoryCombo = nullptr;
    /** 状态筛选。 */
    QComboBox* m_stateCombo = nullptr;
    /** 导入模板包按钮。 */
    QPushButton* m_importPackageButton = nullptr;
    /** 来源菜单按钮。 */
    QToolButton* m_sourceButton = nullptr;
    /** 来源菜单动作。 */
    QAction* m_chooseFolderAction = nullptr;
    QAction* m_importIndexAction = nullptr;
    QAction* m_enterRemoteUrlAction = nullptr;
    QAction* m_importPackageMenuAction = nullptr;
    QAction* m_refreshAction = nullptr;
    QAction* m_clearCacheAction = nullptr;
    /** 来源标签（单行省略）。 */
    ElidedLabel* m_sourceLabel = nullptr;
    /** 来源警告标签。 */
    QLabel* m_sourceWarnings = nullptr;
    /** 在线来源信息/离线缓存横幅。 */
    QLabel* m_remoteBanner = nullptr;
    // 错误横幅与进度
    /** 错误横幅容器。 */
    QWidget* m_errorBar = nullptr;
    /** 错误横幅文字。 */
    QLabel* m_errorBanner = nullptr;
    /** 重试按钮。 */
    QPushButton* m_retryButton = nullptr;
    /** 不确定进度条。 */
    QProgressBar* m_progressBar = nullptr;
    // 左侧
    /** 列表/空态堆栈。 */
    QStackedWidget* m_listStack = nullptr;
    /** 条目列表。 */
    QListWidget* m_list = nullptr;
    /** 引导空态页。 */
    QWidget* m_onboardingPage = nullptr;
    /** 来源为空页。 */
    QWidget* m_emptySourcePage = nullptr;
    /** 来源为空说明。 */
    QLabel* m_emptySourceDesc = nullptr;
    /** 筛选无结果页。 */
    QWidget* m_emptyFilteredPage = nullptr;
    // 右侧
    /** 详情容器。 */
    QFrame* m_detailFrame = nullptr;
    /** 详情空页/内容堆栈。 */
    QStackedWidget* m_detailStack = nullptr;
    /** 详情滚动区。 */
    QScrollArea* m_detailScroll = nullptr;
    /** 详情内容。 */
    QWidget* m_detailContent = nullptr;
    /** 详情标题。 */
    QLabel* m_detailTitle = nullptr;
    /** 详情状态徽标。 */
    QLabel* m_detailBadge = nullptr;
    /** 详情元信息。 */
    QLabel* m_detailMeta = nullptr;
    /** 详情徽标行容器与布局（自动换行）。 */
    QWidget* m_detailBadgesWidget = nullptr;
    ExtensionFlowLayout* m_detailBadgesLayout = nullptr;
    /** 详情摘要。 */
    QLabel* m_detailSummary = nullptr;
    /** 许可提醒横幅。 */
    QLabel* m_licenseWarning = nullptr;
    /** 详情错误横幅。 */
    QLabel* m_detailError = nullptr;
    /** 已安装信息。 */
    QLabel* m_installedInfo = nullptr;
    /** 模板预览小标题。 */
    QLabel* m_templateSectionLabel = nullptr;
    /** 模板名称列表。 */
    QListWidget* m_templateList = nullptr;
    /** 模板正文纯文本预览。 */
    QPlainTextEdit* m_previewText = nullptr;
    /** 冲突预检小标题。 */
    QLabel* m_conflictSectionLabel = nullptr;
    /** 冲突预检摘要。 */
    QLabel* m_conflictSummary = nullptr;
    /** 冲突策略行。 */
    QWidget* m_conflictRow = nullptr;
    /** 冲突策略下拉框。 */
    QComboBox* m_conflictCombo = nullptr;
    /** 覆盖警示标签。 */
    QLabel* m_overwriteWarning = nullptr;
    /** 主操作按钮。 */
    QPushButton* m_primaryButton = nullptr;
    /** 移除按钮。 */
    QPushButton* m_removeButton = nullptr;
    // 底部
    /** 状态标签。 */
    QLabel* m_statusLabel = nullptr;
    /** 关闭按钮。 */
    QPushButton* m_closeButton = nullptr;
};

} // namespace qingmo
