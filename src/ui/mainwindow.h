// QingMo - 主窗口（多标签、侧栏文件树与大纲、状态栏、主题与菜单）
#pragma once

#include "core/appearancesettings.h"
#include "core/textfile.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/documenttab.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QQueue>
#include <QStringList>

class QAction;
class QActionGroup;
class QLabel;
class QMenu;
class QMenuBar;
class QSettings;
class QSplitter;
class QTabWidget;
class QTimer;
class QToolBar;
class QToolButton;
class QTreeWidget;

namespace qingmo {

class AppearanceSettingsDialog;
class BacklinksPanel;
class CommandPalette;
class DatabaseViewDialog;
class DocumentTab;
class DraftStore;
class FileTreePanel;
class FlashcardStore;
class HistoryStore;
class KnowledgeGraphDialog;
class MergeDocumentsDialog;
class MindMapDialog;
class PluginManager;
class PluginManagerDialog;
class SearchPanel;
class SplitDocumentDialog;
class SyncManagerDialog;
class TableToolBar;
class TemplateDialog;
class TemplateMarket;
class TemplateMarketDialog;
class TemplateStore;
class TitleBar;
class ViewModeSwitcher;
struct ActivePluginCommand;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /** 依次打开若干路径（文件或目录）。 */
    void openFiles(const QStringList& paths);
    void openFile(const QString& path);
    void openFolder(const QString& path);
    /** 启动流程：优先打开命令行文件，否则恢复上次会话与未保存草稿。 */
    void startup(const QStringList& filesToOpen);
    /** 接收单实例转发请求：打开文件（可为空）并将主窗口带到前台。 */
    void handleForwardedFiles(const QStringList& paths);
    /** 多文件异步打开队列是否仍在进行（含等待开始的 0ms 启动定时器与当前加载项）。 */
    bool isOpenQueueActive() const { return openQueueActive_; }
    /** 当前正在处理的队列项序号（从 1 开始；空闲时为 0）。 */
    int openQueueCurrent() const { return openQueueCurrent_; }
    /** 当前批次队列文件总数（含已完成、失败与等待项；追加打开会累加）。 */
    int openQueueTotal() const { return openQueueTotal_; }
    /** 尚在队列中等待开始的文件数。 */
    int openQueuePendingCount() const { return pendingOpenQueue_.size(); }
    /** 最近一次批次中失败文件的错误汇总（批次结束保留，供状态栏/测试核对）。 */
    QStringList lastOpenQueueErrors() const { return lastOpenQueueErrors_; }

    /**
     * 将当前工作区导出为离线静态站点（不弹出目录选择对话框）。
     * @param outputDir 输出目录；必须不存在或为空目录。
     * @param error 失败时写入中文错误信息，可为 nullptr。
     * @param indexPath 成功时写入生成的 index.html 绝对路径，可为 nullptr。
     * @return 导出成功返回 true。
     */
    bool exportWorkspaceToStaticSite(const QString& outputDir, QString* error = nullptr,
                                     QString* indexPath = nullptr);
    /**
     * 设置静态站点导出动作使用的输出目录覆盖值（空串清除）。
     * 供自动化测试或无交互场景跳过目录选择对话框。
     */
    void setStaticSiteExportDirectoryOverride(const QString& directory);
    /**
     * 按导出格式合并插件导出样式 CSS。
     * 仅 HTML / EPUB 在 pluginCss 非空时追加到 baseCss 末尾；PDF / DOCX 及其他格式原样返回。
     * 无插件样式时返回的字符串与 baseCss 完全一致，保证导出输出不变。
     * @param baseCss 基础导出样式（主题 + 外观）。
     * @param pluginCss 插件导出的已清洗 CSS。
     * @param format 导出格式标识（html / epub / pdf / docx）。
     * @return 合并后的导出样式表。
     */
    static QString mergePluginExportCss(const QString& baseCss, const QString& pluginCss,
                                        const QString& format);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private slots:
    void newFile();
    void openFileDialog();
    void openFolderDialog();
    void showMergeDocuments();
    void showSplitDocument();
    void saveCurrent();
    void saveCurrentAs();
    void closeTab(int index);
    void onCurrentTabChanged(int index);
    void showFind();
    void showFolderSearch();
    void showCommandPalette();
    void exportCurrentHtml();
    void exportCurrentPdf();
    void exportCurrentDocx();
    void exportCurrentEpub();
    void saveDraftsNow();
    void zoomIn();
    void zoomOut();
    void resetZoom();
    void toggleTheme();
    void refreshPreview();
    void showShortcuts();
    void showAbout();
    void showDatabaseView();
    void showFlashcardReview();
    void showTemplates();
    void showHistory();
    void showAppearanceSettings();
    void showTemplateMarket();
    void showPluginManager();
    void showMindMap();
    void showKnowledgeGraph();
    void showSyncBackup();
    void showExportStaticSite();
    void refreshKnowledgeIndex();
    void openWikiTarget(const QString& target, const QString& heading);

private:
    void buildActions();
    void buildMenus();
    void buildToolBar();
    void buildCentral();
    void buildStatusBar();
    void wireSidebar();
    void buildCommands();
    void updateEditActions();
    void handleExternalChange(DocumentTab* tab, bool removed);
    bool restoreSession();
    void saveSession();
    void restoreDrafts();
    void scheduleDraftSave();
    void clearDraftForTab(DocumentTab* tab);
    DocumentTab* findTabByPath(const QString& absolutePath) const;
    /** 文件是否达到异步队列阈值（仅按字节数判断，避免同步读取大文件）。 */
    bool isLargeFileForAsyncLoad(const QString& path) const;
    /** 路径是否已在异步打开队列中（当前活动项或等待队列，按绝对路径比较）。 */
    bool isPathQueuedOrLoading(const QString& absolutePath) const;
    /** 将一批路径按顺序加入异步打开队列（去重、去目录；含大文件批次统一走异步队列）。 */
    void enqueueOpenPaths(const QStringList& paths);
    /** 处理队首文件：创建/复用标签并启动 DocumentTab::beginLoadFile。 */
    void processNextQueuedOpen();
    /** 当前活动异步加载完成回调（成功收尾/失败清理并推进队列）。 */
    void handleActiveLoadFinished(bool ok, const QString& error);
    /** 队列全部完成：恢复会话激活标签、汇总失败（状态栏非模态）并复位状态。 */
    void finishOpenQueueIfDrained();
    /** 取消当前活动队列项（如关闭正在加载的标签）并推进队列。 */
    void cancelActiveLoadTab(DocumentTab* tab, bool countAsCancelled);
    /** 更新当前活动标签加载遮罩上的队列胶囊（当前/总数）。 */
    void updateActiveLoadOverlayQueueInfo();
    /** 去抖刷新知识库面板，避免异步加载回调里同步做重活。 */
    void scheduleKnowledgeRefresh();
    /** 延迟重建工作区索引（队列首文件打开目录时避免同步递归扫描阻塞加载回调）。 */
    void openFolderForQueue(const QString& path);
    void scheduleWorkspaceRootRebuild(const QString& root);
    /** 恢复会话时异步加载文件的待恢复光标/滚动状态。 */
    void applyPendingSessionRestore(const QString& absPath, DocumentTab* tab);
    QString normalizeOpenPath(const QString& path) const;

    DocumentTab* currentTab() const;
    DocumentTab* tabAt(int index) const;
    DocumentTab* addTab();
    bool openInTab(DocumentTab* tab, const QString& path);
    bool maybeSave(DocumentTab* tab);
    bool saveTab(DocumentTab* tab, bool forceDialog);
    /** 懒初始化默认路径的历史版本存储；打开失败返回 nullptr（调用方静默处理）。 */
    HistoryStore* ensureHistoryStore();
    /** 保存成功后写入当前文档内容快照；失败不影响保存流程。 */
    void recordHistorySnapshot(DocumentTab* tab, const QString& path);
    void updateTabTitle(DocumentTab* tab);
    void updateWindowTitle();
    void updateOutline(const QVector<Heading>& headings);
    void scrollEditorToLine(int line);
    void applyTheme(const QString& id);
    void applyThemeIcons();
    void updateSidebarTabIcons();
    void applyFontSizes();
    void setFocusMode(bool enabled);
    void rememberRecent(const QString& path);
    void rebuildRecentMenu();
    void loadPreferences();
    void saveSettings();
    void refreshKnowledge();
    void updateBacklinksPanel();
    void jumpToHeading(DocumentTab* tab, const QString& heading);
    bool isWorkspacePath(const QString& absPath) const;
    QString workspaceBaseDir() const;
    /** 应用外观设置：持久化并同步所有标签页。 */
    void applyAppearanceSettings(const AppearanceSettings& settings);
    /** 重建“扩展 → 插件命令”子菜单。 */
    void rebuildPluginCommandMenu();
    /** 按当前是否存在文档标签更新插件命令可用态。 */
    void updatePluginCommandStates();
    /** 更新状态栏扩展异常指示。 */
    void updateExtensionStatus();
    /** 执行插件命令并将结果写回当前编辑器（支持撤销）。 */
    void runPluginCommand(const ActivePluginCommand& command);
    /** 将当前工作区索引同步到所有标签页（用于嵌入预览）。 */
    void syncWorkspaceIndexToTabs();
    /** 若标签页存在活跃 IR 浮层编辑则先提交；失败时状态栏提示并返回 false。 */
    bool commitIrEditForTab(DocumentTab* tab);
    /** 同步 IR 模式动作勾选状态与当前标签页一致。 */
    void syncIrModeAction();
    /** 重建主题菜单（内置主题 + 插件主题子菜单）并同步当前勾选态。 */
    void rebuildThemeMenu();
    /** 插件主题集合变化：重建菜单并在当前插件主题失效时回退内置主题。 */
    void handlePluginThemesChanged();
    /** 解析主题 id（先内置后插件）；未找到时 found 置 false。 */
    Theme resolveTheme(const QString& id, bool* found = nullptr) const;
    /** 主题 id 当前是否可用（内置或已启用插件提供）。 */
    bool isThemeAvailable(const QString& id) const;
    /** 将当前主题 id 持久化到 QSettings（仅主题相关键）。 */
    void persistThemeSelection();
    /** 用当前文档刷新思维导图对话框内容。 */
    void refreshMindMap();
    /** 思维导图节点激活：定位编辑器行并同步预览滚动。 */
    void activateHeadingAtLine(int line);
    /** 在编辑器当前光标/选区处插入模板文本并定位光标（单次撤销块）。 */
    void insertTemplateContent(const QString& content, int cursorOffset);
    /** 通过统一 ViewMode 切换当前标签页视图模式，失败时提示并回滚勾选；大文档合并为最后一次请求。 */
    void applyViewMode(DocumentTab::ViewMode mode);
    /** 立即把视图模式应用到指定标签页（调用方已完成去抖/合并）。 */
    void applyViewModeNow(DocumentTab* tab, DocumentTab::ViewMode mode);
    /** 去抖定时器到期：应用最后一次待处理的大文档视图模式请求。 */
    void flushPendingViewMode();
    /** 取消尚未应用的待处理视图模式请求。 */
    void cancelPendingViewMode();
    /** 大文档（超过同步预览阈值）的视图模式切换需要尾随去抖合并，只处理最后一次点击。 */
    bool isLargeDocumentForViewModeSwitch(const DocumentTab* tab) const;
    /** 去抖等待期间立即更新工具栏切换器/菜单动作的选中反馈（不触碰文档渲染）。 */
    void reflectPendingViewModeUi(DocumentTab::ViewMode mode);
    /** 将当前标签页真实视图模式同步到菜单分组、旧动作与工具栏切换器。 */
    void syncViewModeUi();

    // UI
    QTabWidget* tabs_ = nullptr;
    QSplitter* mainSplitter_ = nullptr;
    QTabWidget* sidebar_ = nullptr;
    TitleBar* titleBar_ = nullptr;
    QMenuBar* menuBar_ = nullptr;
    FileTreePanel* fileTree_ = nullptr;
    QTreeWidget* outline_ = nullptr;
    SearchPanel* searchPanel_ = nullptr;
    BacklinksPanel* backlinksPanel_ = nullptr;
    QToolBar* toolBar_ = nullptr;
    TableToolBar* tableToolBar_ = nullptr;
    QToolButton* themeButton_ = nullptr;
    QMenu* themeMenu_ = nullptr;
    QActionGroup* themeGroup_ = nullptr;
    QHash<QString, QAction*> themeActions_;
    ViewModeSwitcher* viewModeSwitcher_ = nullptr;
    QActionGroup* viewModeGroup_ = nullptr;
    QLabel* cursorLabel_ = nullptr;
    QLabel* statsLabel_ = nullptr;
    QLabel* metaLabel_ = nullptr;
    QMenu* recentMenu_ = nullptr;
    QMenu* exportMenu_ = nullptr;
    QMenu* extensionMenu_ = nullptr;
    QMenu* pluginCommandsMenu_ = nullptr;
    QAction* pluginCommandsSeparator_ = nullptr;
    QLabel* extensionStatusLabel_ = nullptr;
    QSettings* settings_ = nullptr;
    DraftStore* drafts_ = nullptr;
    FlashcardStore* flashcardStore_ = nullptr;
    TemplateStore* templateStore_ = nullptr;
    PluginManager* pluginManager_ = nullptr;
    TemplateMarket* templateMarket_ = nullptr;
    HistoryStore* historyStore_ = nullptr;
    WorkspaceIndex workspaceIndex_;
    QPointer<DatabaseViewDialog> databaseDialog_;
    QPointer<TemplateDialog> templateDialog_;
    QPointer<PluginManagerDialog> pluginManagerDialog_;
    QPointer<TemplateMarketDialog> templateMarketDialog_;
    QPointer<AppearanceSettingsDialog> appearanceDialog_;
    QPointer<MindMapDialog> mindMapDialog_;
    QPointer<KnowledgeGraphDialog> knowledgeGraphDialog_;
    QPointer<SyncManagerDialog> syncDialog_;
    QTimer* draftTimer_ = nullptr;
    QTimer* mindMapRefreshTimer_ = nullptr;
    CommandPalette* commandPalette_ = nullptr;
    QString staticSiteExportDirOverride_;
    bool templateInsertViaNewSignal_ = false;

    // Actions
    QAction* actUndo_ = nullptr;
    QAction* actRedo_ = nullptr;
    QAction* actCut_ = nullptr;
    QAction* actCopy_ = nullptr;
    QAction* actPaste_ = nullptr;
    QAction* actSelectAll_ = nullptr;
    QAction* actNew_ = nullptr;
    QAction* actOpenFile_ = nullptr;
    QAction* actOpenFolder_ = nullptr;
    QAction* actMergeDocuments_ = nullptr;
    QAction* actSplitDocument_ = nullptr;
    QAction* actSave_ = nullptr;
    QAction* actSaveAs_ = nullptr;
    QAction* actHistory_ = nullptr;
    QAction* actExportHtml_ = nullptr;
    QAction* actExportPdf_ = nullptr;
    QAction* actExportDocx_ = nullptr;
    QAction* actExportEpub_ = nullptr;
    QAction* actCloseTab_ = nullptr;
    QAction* actQuit_ = nullptr;
    QAction* actFind_ = nullptr;
    QAction* actReplace_ = nullptr;
    QAction* actFolderSearch_ = nullptr;
    QAction* actCommandPalette_ = nullptr;
    QAction* actZoomIn_ = nullptr;
    QAction* actZoomOut_ = nullptr;
    QAction* actZoomReset_ = nullptr;
    QAction* actToggleSidebar_ = nullptr;
    QAction* actTogglePreview_ = nullptr;
    QAction* actPreviewOnly_ = nullptr;
    QAction* actIrMode_ = nullptr;
    QAction* actViewSplit_ = nullptr;
    QAction* actViewSource_ = nullptr;
    QAction* actViewIr_ = nullptr;
    QAction* actViewPreview_ = nullptr;
    QAction* actToggleTheme_ = nullptr;
    QAction* actToggleOrientation_ = nullptr;
    QAction* actToggleWrap_ = nullptr;
    QAction* actRefreshPreview_ = nullptr;
    QAction* actFocusMode_ = nullptr;
    QAction* actTypewriter_ = nullptr;
    QAction* actDatabaseView_ = nullptr;
    QAction* actReviewCards_ = nullptr;
    QAction* actTemplates_ = nullptr;
    QAction* actRefreshKnowledge_ = nullptr;
    QAction* actAppearanceSettings_ = nullptr;
    QAction* actTemplateMarket_ = nullptr;
    QAction* actPluginManager_ = nullptr;
    QAction* actMindMap_ = nullptr;
    QAction* actKnowledgeGraph_ = nullptr;
    QAction* actSyncBackup_ = nullptr;
    QAction* actExportStaticSite_ = nullptr;
    QAction* actAbout_ = nullptr;

    // State
    Theme theme_;
    AppearanceSettings appearance_;
    QString themeId_;
    QString lastLightThemeId_;
    QString lastDarkThemeId_;
    int editorFontPt_ = 11;
    int previewFontPt_ = 11;
    bool wrapEnabled_ = true;
    bool previewVisible_ = true;
    bool previewOnly_ = false;
    bool sidebarVisible_ = true;
    bool verticalSplit_ = false;
    bool typewriterMode_ = false;
    bool focusMode_ = false;
    QString folderRoot_;
    QStringList recentFiles_;
    QByteArray geom_;
    QByteArray winState_;
    QByteArray splitterState_;
    QPointer<DocumentTab> lastActiveTab_;
    bool syncingIrAction_ = false;

    // 多文件异步打开队列状态
    struct PendingOpen {
        QString path;
    };
    struct PendingSessionState {
        int cursorPosition = 0;
        int editorScroll = 0;
        int previewScroll = 0;
    };
    QQueue<PendingOpen> pendingOpenQueue_;
    QPointer<DocumentTab> activeLoadTab_;
    QString activeLoadPath_;
    bool activeLoadTabReused_ = false;
    QMetaObject::Connection activeLoadConnection_;
    quint64 activeLoadOpId_ = 0;
    bool openQueueActive_ = false;
    int openQueueTotal_ = 0;
    int openQueueCurrent_ = 0;
    int openQueueCompleted_ = 0;
    int openQueueCancelCount_ = 0;
    QStringList openQueueErrors_;
    QStringList lastOpenQueueErrors_;
    QHash<QString, PendingSessionState> pendingSessionRestore_;
    QString pendingSessionActivePath_;
    QTimer* knowledgeRefreshTimer_ = nullptr;
    QTimer* workspaceRootTimer_ = nullptr;
    QTimer* viewModeDebounceTimer_ = nullptr;
    QPointer<DocumentTab> pendingViewModeTab_;
    DocumentTab::ViewMode pendingViewMode_ = DocumentTab::ViewMode::Split;
    QString pendingWorkspaceRoot_;
    bool pendingKnowledgeRefresh_ = false;
    QLabel* openQueueSummaryLabel_ = nullptr;
};

} // namespace qingmo
