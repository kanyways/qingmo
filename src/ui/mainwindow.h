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
    /** 通过统一 ViewMode 切换当前标签页视图模式，失败时提示并回滚勾选。 */
    void applyViewMode(DocumentTab::ViewMode mode);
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
};

} // namespace qingmo
