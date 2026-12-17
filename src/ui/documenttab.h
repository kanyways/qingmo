// QingMo - 单个文档标签页（源码编辑 + 实时预览 + 查找栏）
#pragma once

#include "core/appearancesettings.h"
#include "core/textfile.h"
#include "editor/sourceblockmodel.h"
#include "theme.h"
#include "themehtml.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QPair>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QStringList>
#include <QTextDocument>
#include <QTextFormat>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <atomic>
#include <memory>

class QHideEvent;
class QShowEvent;
class QScrollBar;
class QStackedLayout;
class QThreadPool;
class QSplitter;
class QTextBrowser;
class QVBoxLayout;

namespace qingmo {

class CodeEditor;
class ExternalFileWatcher;
class FindReplaceBar;
class HighFidelityPreviewWidget;
struct HighFidelityRenderResult;
class IrBlockEditor;
class LoadingOverlay;
class MarkdownHighlighter;
class WorkspaceIndex;

class DocumentTab : public QWidget
{
    Q_OBJECT

public:
    /** 不超过该字符数：同步 setHtml 即时出预览。 */
    static constexpr int kSyncPreviewMaxChars = 64 * 1024;
    /** 大文档加载遮罩阈值：文件字节数达到 256 KiB 即预先显示遮罩。 */
    static constexpr qint64 kLargeFileLoadBytes = 256 * 1024;
    /** 大文档加载遮罩阈值：解码后字符数达到 128K 也显示遮罩。 */
    static constexpr int kLargeDocLoadChars = 128 * 1024;
    /** 加载遮罩默认最短展示时长（毫秒，防闪烁；可用 setLoadingMinDisplayMs 或 QINGMO_LOADING_MIN_MS 覆盖）。 */
    static constexpr int kDefaultLoadingMinDisplayMs = 180;
    /** 自动预览字符上限；超过后按 F5 手动渲染。 */
    static constexpr int kAutoPreviewMaxChars = 8 * 1024 * 1024;
    /** 语法高亮上限，超过后关闭高亮。 */
    static constexpr int kHighlighterMaxChars = 128 * 1024;
    /** 大纲/字数统计上限。 */
    static constexpr int kAnalysisMaxChars = 4 * 1024 * 1024;
    /** 超大文档分块渲染时每块的目标 HTML 字符数（小分片控制单帧插入耗时，目标 <50ms）。 */
    static constexpr int kPreviewChunkChars = 4096;
    /** 主题切换时就地重着色的最大字符数（更大的文档走异步分块重建，避免逐段重排卡顿）。 */
    static constexpr int kRecolorMaxChars = 32 * 1024;
    /** IR 模式允许的最大顶层块数（超过后安全降级，不进入/退出 IR）。 */
    static constexpr int kIrMaxBlocks = 4000;
    /** 预览文档中标记「代码块表格」与「圆角半径」的 QTextFormat 自定义属性键（与共享主题模块一致）。 */
    static constexpr int kPreviewCodeBlockTableProperty = kThemeCodeBlockTableProperty;
    static constexpr int kPreviewCodeBlockRadiusProperty = kThemeCodeBlockRadiusProperty;
    /** 高保真预览自动判定可处理的最大 Markdown 字符数；超过后回退 QTextDocument。 */
    static constexpr int kHighFidelityMaxChars = 256 * 1024;

    /** 预览渲染后端。 */
    enum class PreviewBackend {
        QTextDocument, ///< Qt 富文本（QTextDocument）兼容路径，默认用于纯 Markdown。
        HighFidelity   ///< litehtml + QPainter 高保真静态渲染路径（复杂 HTML/CSS 自动切换）。
    };
    Q_ENUM(PreviewBackend)

    /**
     * 自动判定给定 Markdown（及可选自定义 CSS）是否需要高保真渲染后端。
     * 检测 `<style>`、`<details>/<summary>/<div>/<span>/<section>/<figure>/<dl>/<kbd>/<mark>/<sub>/<sup>/<svg>/<canvas>`
     * 等复杂 HTML 标签、inline `style=`/`class=` 及 flex/grid/position/border-radius/box-shadow/text-shadow/
     * 渐变/transform/opacity/var()/calc()/@media/@keyframes/伪元素等 CSS 特性；
     * 围栏代码块与行内代码中的示例不参与判定；纯常见 Markdown 返回 false 走 QTextDocument。
     * @param markdown Markdown 源文（已预处理嵌入前或后均可）。
     * @param extraCss 额外 CSS（如自定义外观 CSS）；仅检测其中的复杂 CSS 特性。
     * @return true 表示应使用高保真后端；超过 kHighFidelityMaxChars 或为空返回 false。
     */
    static bool shouldUseHighFidelityPreview(const QString& markdown, const QString& extraCss = QString());

    /**
     * 文档加载阶段（供加载遮罩步骤条与状态驱动；真实阶段推进，不伪造）。
     */
    enum class LoadStage {
        Idle,              ///< 未加载
        Queued,            ///< 已入队等待读取
        Reading,           ///< 读取/解码/装入源码
        SourceReady,       ///< 源文档已装入编辑器
        PreparingPreview,  ///< 解析 Markdown / 主题 / 图表 / 公式 / 切块
        FillingPreview,    ///< 真实分块渲染预览 0..N
        Finalize,          ///< 交换预览文档 / 格式化 / 恢复滚动
        Ready,             ///< 加载完成
        Failed,            ///< 加载失败（不残留遮罩）
        Cancelled          ///< 加载被取消/被新请求取代（丢弃过期结果）
    };
    Q_ENUM(LoadStage)

    explicit DocumentTab(QWidget* parent = nullptr);
    ~DocumentTab() override;

    /**
     * 同步加载文件（供 CLI 与非交互测试兼容）：内部复用统一阶段逻辑，
     * 大文档的预览准备仍异步进行（不阻塞返回后的 UI 事件循环）。
     * @param path 文件路径。
     * @param error 失败原因（可空）。
     * @return 文件读取与源文档装入是否成功。
     */
    bool loadFile(const QString& path, QString* error);
    /**
     * 异步加载文件（立即返回）：读取/解码在 worker 线程执行，源文档装入分片让出事件循环，
     * Markdown 解析在 worker 执行，随后由真实分块渲染预览。
     * 完成后发出 loadFinished（源文档与预览准备交棒完成或失败/取消）。
     * @param path 文件路径。
     */
    void beginLoadFile(const QString& path);
    /** 取消当前加载/预览准备（递增 epoch 丢弃过期 worker 结果并隐藏遮罩）。 */
    void cancelLoad();
    /** 当前加载阶段。 */
    LoadStage loadStage() const { return loadStage_; }
    /** 是否仍有异步加载事务进行中（含源文档装入与预览准备）。 */
    bool isLoadInProgress() const { return loadInFlight_; }
    void setUntitledText(const QString& text = QString());
    /** 用崩溃恢复草稿覆盖当前正文，标记为未保存并恢复光标。 */
    void setTextFromDraft(const QString& text, int cursorPosition);
    /** 整页加载遮罩（objectName LoadingOverlay），大文档加载期间显示；未加载时隐藏。 */
    LoadingOverlay* loadingOverlay() const { return loadingOverlay_; }
    /** 预览区渲染进度遮罩（objectName PreviewLoadingOverlay）。 */
    LoadingOverlay* previewLoadingOverlay() const { return previewLoadingOverlay_; }
    /** 是否处于大文档加载遮罩激活状态（含最短展示延迟）。 */
    bool isLoading() const { return loadOverlayActive_; }
    /** 是否正在增量渲染预览（准备/分块/淡出前）。 */
    bool isPreviewRendering() const { return previewRenderingActive_; }
    /** 设置加载遮罩最短展示时长（毫秒）；QINGMO_LOADING_MIN_MS 环境变量非负整数优先。 */
    void setLoadingMinDisplayMs(int ms) { loadingMinDisplayMs_ = qMax(0, ms); }
    int loadingMinDisplayMs() const { return loadingMinDisplayMs_; }
protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
public:
    /** 保存图片到文档 assets 并插入 Markdown 图片语法。 */
    void insertImage(const QImage& image);
    bool saveToFile(const QString& path, QString* error);

    QString filePath() const { return filePath_; }
    QString displayName() const;
    QString metaLabel() const;
    QString baseDirectory() const;
    QString draftId() const;
    bool isModified() const;
    int cursorPosition() const;
    void setCursorPosition(int position);
    int editorScroll() const;
    void setEditorScroll(int value);
    int previewScroll() const;
    void setPreviewScroll(int value);
    /** 是否启用源码与预览双向滚动同步（默认开启）。 */
    void setScrollSyncEnabled(bool enabled);
    bool isScrollSyncEnabled() const { return scrollSyncEnabled_; }
    const Theme& theme() const { return theme_; }
    CodeEditor* editor() const { return editor_; }
    QTextBrowser* preview() const { return preview_; }
    int previewFontSize() const { return previewFontPt_; }
    /** 当前生效的预览后端（复杂 HTML/CSS 自动切到 HighFidelity，失败/超限回退 QTextDocument）。 */
    PreviewBackend currentPreviewBackend() const { return currentPreviewBackend_; }
    /** 是否启用高保真预览自动切换（默认开启）。 */
    bool isHighFidelityPreviewEnabled() const { return highFidelityEnabled_; }
    /**
     * 启用或禁用高保真预览自动切换；切换后按当前文档重新判定并刷新预览（IR 模式保持 QTextDocument）。
     * @param enabled true 启用自动切换；false 强制使用 QTextDocument。
     */
    void setHighFidelityPreviewEnabled(bool enabled);
    /** 高保真预览显示控件（测试/截图/查询用；简单文档路径下隐藏）。 */
    HighFidelityPreviewWidget* highFidelityPreviewWidget() const { return hfPreview_; }
    /** 最近一次高保真渲染失败原因（成功或未失败时为空）。 */
    QString lastHighFidelityError() const { return hfLastError_; }

    /** 应用自定义外观设置（字体族/行距/页边距/自定义 CSS），按需重建预览。 */
    void setAppearanceSettings(const AppearanceSettings& settings);
    /** 当前生效的规范化外观设置（默认全部跟随主题）。 */
    const AppearanceSettings& appearanceSettings() const { return appearance_; }
    /** 设置嵌入预览使用的工作区索引（非拥有，可为 nullptr）；变化时按需刷新预览。 */
    void setWorkspaceIndex(const WorkspaceIndex* index);
    /** 启用或禁用块级嵌入预览（默认启用；无索引或无文件路径时不展开）。 */
    void setEmbedPreviewEnabled(bool enabled);
    bool isEmbedPreviewEnabled() const { return embedPreviewEnabled_; }

    void setTheme(const Theme& theme, bool refreshPreviewNow = true);
    /** 切换标签页时应用延迟的主题重着色/高亮更新。 */
    void applyPendingThemeUpdates();
    void setPreviewFontSize(int pt);
    void setPreviewVisible(bool visible);
    /** 全预览模式：隐藏源码编辑区，仅显示渲染预览。 */
    void setPreviewOnly(bool only);
    bool isPreviewOnly() const { return previewOnly_; }
    /**
     * 统一视图模式。
     * - Split：源码编辑 + 预览分屏；
     * - SourceOnly：纯源码模式（隐藏预览、仅源码编辑区）；
     * - Ir：即时渲染模式（整篇预览 + 块浮层编辑）；
     * - PreviewOnly：全预览阅读模式（隐藏源码编辑区）。
     */
    enum class ViewMode {
        Split,      ///< 源码编辑 + 预览分屏
        SourceOnly, ///< 纯源码模式（隐藏预览）
        Ir,         ///< 即时渲染模式
        PreviewOnly ///< 全预览模式
    };
    Q_ENUM(ViewMode)
    /**
     * 切换统一视图模式。
     * 切换前若存在活跃 IR 浮层会先提交，提交失败则中止切换并保持原模式（不丢字）。
     * @param mode 目标模式。
     * @param reason 失败时输出中文原因（可空）。
     * @return 是否成功处于目标模式。
     */
    bool setViewMode(ViewMode mode, QString* reason = nullptr);
    /** 当前真实视图模式（IR 优先，其次 PreviewOnly、SourceOnly、Split）。 */
    ViewMode viewMode() const;
    /** 是否处于纯源码模式（仅源码编辑区，预览隐藏，不是全预览）。 */
    bool isSourceOnly() const;
    /** 当前是否处于会渲染预览的模式（分屏显示预览、全预览、IR）；纯源码隐藏预览时为 false。 */
    bool previewActive() const { return previewVisible_ || previewOnly_; }
    /**
     * 启用或退出即时渲染（IR）模式：整篇预览 + 点击块浮层编辑原始 Markdown。
     * 启用前校验长度与源块模型完整性；退出前自动提交活跃浮层，提交失败时阻止退出。
     * @param enabled true 进入，false 退出。
     * @param reason 失败时输出中文原因（可空）。
     * @return 是否处于请求的目标状态。
     */
    bool setIrModeEnabled(bool enabled, QString* reason = nullptr);
    bool isIrModeEnabled() const { return irMode_; }
    /** 当前文档是否满足进入 IR 模式的条件（长度上限 + 源块模型完整 + 块数上限）。 */
    bool canEnterIrMode(QString* reason = nullptr) const;
    /**
     * 提交当前活跃的 IR 浮层编辑到源文（单次最小范围替换、可一步撤销）。
     * 源文目标块区间已被外部修改时拒绝覆盖并返回 false。
     * @param error 失败原因（可空）。
     * @return 无活跃编辑或提交成功返回 true；冲突/失败返回 false 且保留浮层。
     */
    bool commitIrBlockEdit(QString* error = nullptr);
    /** 是否存在活跃的 IR 块浮层编辑。 */
    bool hasActiveIrEdit() const;
    /** 取消并关闭活跃 IR 编辑（源文/脏标记/撤销栈零变化）。 */
    void cancelIrBlockEdit();
    /** 滚动预览到指定大纲标题（index 为源标题序号，level/text 用于定位）。 */
    void scrollPreviewToHeading(int headingIndex, int level, const QString& text);
    void setVerticalSplit(bool vertical);
    void setLineWrapEnabled(bool wrap);
    void refreshPreview(bool manual = true);
    void focusFind();
    void focusReplace();
    /** 外部修改后选择"保留当前内容"时刷新监听基线。 */
    void acceptExternalChange();

    /** 重新计算统计与大纲（文件加载后调用）。 */
    void refreshAnalysis();

signals:
    void modificationChanged(bool modified);
    void cursorPositionChanged(int line, int column);
    void statsChanged(const Stats& stats);
    void headingsChanged(const QVector<Heading>& headings);
    void openFileRequested(const QString& path);
    /** 预览中点击 wiki 链接 [[target#heading]]。 */
    void wikiLinkActivated(const QString& target, const QString& heading);
    void zoomRequested(int delta);
    void statusMessage(const QString& message);
    void externalFileChanged(const QString& path);
    void externalFileRemoved(const QString& path);
    /** IR 模式状态变化（进入/退出/编辑后回退触发）。 */
    void irModeChanged(bool enabled);
    /** 视图模式变化（仅当 viewMode() 实际值变化时发出，含直接调用旧模式 API 引起的变化）。 */
    void viewModeChanged(ViewMode mode);
    /** 大文档加载遮罩激活状态变化（true=显示，false=隐藏）。 */
    void loadingChanged(bool loading);
    /** 真实加载阶段变化（detail 为阶段说明文案，供遮罩步骤条/阶段行显示）。 */
    void loadStageChanged(LoadStage stage, const QString& detail);
    /** 异步加载入口（beginLoadFile）结束：源文档与预览准备交棒完成、失败或取消。 */
    void loadFinished(bool ok, const QString& error);
    /** 增量预览确定性进度更新（percent 0–100，current/total 为已插入/总分块数）。 */
    void previewProgressChanged(int percent, int current, int total);
    /** 增量预览渲染状态变化（true=准备/分块中，false=完成或取消）。 */
    void previewRenderingChanged(bool active);
    /** 当前生效预览后端变化（QTextDocument ↔ HighFidelity）。 */
    void previewBackendChanged(PreviewBackend backend);

private slots:
    void onTextChanged();
    void onPreviewTimeout();
    void onAnalysisTimeout();
    void onBuildChunk();
    void onAnchorClicked(const QUrl& url);
    void onExternalFileChanged(const QString& path);
    void onExternalFileRemoved(const QString& path);
    void onEditorScrollValueChanged(int value);
    void onPreviewScrollValueChanged(int value);
    void onPostBuildScrollSyncSettle();
private:
    QString saveImageToAssets(const QImage& image, QString* markdownPath, QString* error);

private:
    void buildUi();
    void updateLargeFilePolicy(bool freshDocument = false);
    void showPreviewPausedNotice();
    void showPreviewRenderingNotice();
    /** 显示整页加载遮罩（不调用 processEvents，由事件循环自然绘制）。 */
    void showLoadOverlay(const QString& fileName, const QString& detail, int stageIndex);
    /** 加载正常结束：handoff 为 true 时淡出交棒预览胶囊；否则按最短展示延迟后进入完成态并隐藏。 */
    void finishLoadOverlay(bool handoffToPreview);
    /** 真实完成：进入完成态（对勾停留/淡出），由遮罩隐藏事件触发 loadingChanged(false)。 */
    void completeLoadOverlayWithCheck();
    /** 立即隐藏加载遮罩并发射 loadingChanged(false)（幂等）。 */
    void hideLoadOverlayNow();
    /** 开启一次加载会话（取消旧任务、递增纪元、建立取消令牌、进入 Queued/Reading）。 */
    void beginLoadSession(const QString& fileName, qint64 byteSize, bool async, const QString& detail,
                          bool showMainOverlay);
    /** 同步把文本装入编辑器（QSignalBlocker 包裹）。 */
    void installSourceSync(const QString& text);
    /** 异步大文档分片装入编辑器（时间片让出事件循环，取消时回滚旧文档）。 */
    void startChunkedSourceInstall();
    /** 中止分片装入并回滚到装入前文档。 */
    void abortChunkedSourceInstall();
    /** 源文档与元数据提交后进入预览/仅源码决策。 */
    void completeSourcePhase(bool asyncLoad);
    /** 仅源码或小文档同步预览完成：真实完成收尾并隐藏/完成主遮罩。 */
    void finishLoadSessionSourceOnly(bool asyncLoad, bool deferPreview, bool alreadyPrepared = false);
    /** 标记加载失败并清理遮罩/状态。 */
    void failLoadSession(const QString& error);
    /** 发出阶段信号并更新主遮罩步骤条/阶段说明。 */
    void emitLoadStage(LoadStage stage, const QString& detail);
    void updateLoadOverlayStage(LoadStage stage, const QString& detail);
    /** 仅在异步入口且尚未发出时发出 loadFinished。 */
    void maybeEmitLoadFinished(bool ok, const QString& error);
    /** 源文档分片装入完成后的公共元数据提交。 */
    void commitLoadedFileSource(bool asyncLoad);
    /** 预览准备 worker 完成回调（GUI 线程应用图表/公式/切块并开始真实分块）。 */
    void onPreviewPrepared(quint64 epoch, const QString& html, const QSet<QString>& allowedImagePaths);
    /** 生效的最短展示时长（显式设置 + QINGMO_LOADING_MIN_MS 覆盖）。 */
    int effectiveLoadingMinDisplayMs() const;
    /** 加载遮罩隐藏后，若窗口可见且焦点悬空则交还编辑器。 */
    void restoreEditorFocusAfterOverlay();
    bool autoPreviewAllowed() const;
    void applyPendingPreviewScroll();
    bool recolorPreviewInPlace(const Theme& oldTheme, const Theme& newTheme);
    QString applyThemeTokens(QString html, QSet<QString>* allowedImagePaths = nullptr) const;
    /** 预览 HTML 图片安全净化：仅保留文档目录内合法相对栅格图片，其余替换为占位提示，并输出允许加载的规范路径集合。 */
    QString sanitizePreviewImages(const QString& html, QSet<QString>* allowedImagePaths) const;
    /** 源码与预览双向滚动同步：是否处于可同步状态。 */
    bool scrollSyncActive() const;
    void invalidateScrollSyncAnchors();
    bool ensureScrollSyncAnchors();
    void syncPreviewFromEditor(int editorValue);
    void syncEditorFromPreview(int previewValue);
    void setScrollBarValueProgrammatic(QScrollBar* bar, int value);
    void cancelPendingPostBuildSync();
    /** 按当前主题对预览文档应用 CSS 不支持的结构化排版（公文首行缩进/两端对齐等）。 */
    void applyThemeDocumentFormatting(QTextDocument* doc);
    /** 按主题限制预览正文列宽并居中（公文 28 字/行）。 */
    void applyThemeDocumentColumn(QTextDocument* doc);
    /** 计算预览图表可用逻辑最大宽度（考虑正文列宽与视口宽度）。 */
    qreal diagramMaxWidth() const;
    /** 预览视口尺寸变化后调用：更新列宽并在需要时防抖重渲染图表。 */
    void handlePreviewViewportResized();
    /** 把 HTML 中的 mermaid 代码块渲染为图片并收集文档图片资源。 */
    QString processDiagrams(const QString& html, QHash<QUrl, QImage>* resources,
                            bool resetTransientState = true);
    /** 把 HTML 中的 LaTeX 数学公式渲染为图片并收集文档图片资源（失败保留原样式文本）。 */
    QString processMath(const QString& html, QHash<QUrl, QImage>* resources,
                        bool resetTransientState = true);
    /** 点击预览中的 Mermaid 图表链接：按当前主题高清重渲染并打开查看器。 */
    void openDiagramViewer(const QString& key);
    /** 点击预览中的本地图片链接：加载原始像素图片并打开查看器。 */
    void openLocalImageViewer(const QString& src);
    void updatePreviewInternal(bool manual);
    void startIncrementalPreview(bool manual);
    void finishIncrementalBuild();
    void cancelIncrementalBuild();
    /** 组合主题预览 CSS 与自定义外观 CSS。 */
    QString previewStyleSheet() const;
    /** 生效的预览文档页边距（主题默认 30px，可被外观设置覆盖）。 */
    int previewPageMargin() const;
    /** 高保真预览合并样式（主题 previewCss + 页边距 + 外观 CSS，由渲染器再次安全清洗）。 */
    QString highFidelityExtraCss() const;
    /** 计算高保真渲染布局宽度（考虑预览容器宽度、滚动条与主题列宽）。 */
    int highFidelityRenderWidth() const;
    /** 高保真渲染完成后若视口宽度已变化，安排一次防抖重渲染（渲染中则等成功回调再检查）。 */
    void scheduleHighFidelityWidthRefreshIfNeeded();
    /** 高保真内容指纹（文本 + 外观 CSS + 主题 + 字号 + 页边距 + 宽度），用于失败回退抑制重复尝试。 */
    QString highFidelityContentKey(const QString& markdown) const;
    /** 当前生效的预览滚动条（QTextDocument 或高保真控件）。 */
    QScrollBar* activePreviewScrollBar() const;
    /** 预览区域（容器）当前是否可见。 */
    bool previewSurfaceVisible() const;
    /** 取消进行中的高保真渲染（递增纪元并置取消令牌；不直接修改 UI 状态）。 */
    void cancelHighFidelityRender();
    /** 切换预览容器到 QTextDocument 后端并更新 backend 信号。 */
    void showQTextDocumentBackend();
    /** 同步应用 QTextDocument 预览（原同步路径 / 高保真失败回退共用）。 */
    void applyQTextPreviewSync(const QString& text, bool manual, double scrollRatio);
    /** 将成功的高保真结果安装到控件并切换后端（保持滚动比例）。 */
    void applyHighFidelityRenderSuccess(const HighFidelityRenderResult& result, double scrollRatio);
    /** 高保真增量路径准备完成后启动后台排版/绘制。 */
    void startHighFidelityIncremental(const QString& html, const QHash<QUrl, QImage>& resources,
                                      const QSet<QString>& allowedImagePaths);
    /** 高保真增量路径失败时回退到 QTextDocument 分块构建。 */
    void fallbackHighFidelityIncremental();
    /** 预览前预处理块级嵌入（![[...]] / !((...))），无索引或无文件路径时原样返回。 */
    QString preprocessEmbeds(const QString& markdown) const;
    /** 预览链接悬停反馈：高亮当前悬停链接并切换手型光标。 */
    void updatePreviewLinkHover(const QPoint& pos);
    void clearPreviewLinkHover();

    // ---- IR（即时渲染）模式 ----
    /** 用当前源文刷新 IR 源块模型缓存。 */
    void refreshIrModel();
    /** 以块锚点映射重建 IR 整篇预览；失败写入 irLastBuildError_ 并返回 false。 */
    bool rebuildIrPreview();
    /** 退出 IR 内部实现（恢复进入前视图并重建普通预览；不负责提交）。 */
    void leaveIrModeInternal();
    /** 模式切换内部实现：仅处理预览显隐标志与刷新（不处理 IR，不发信号）。 */
    void applyPreviewVisible(bool visible);
    void applyPreviewOnly(bool only);
    /** 模式切换信号合并：仅在最外层切换结束时按真实模式对比发出一次。 */
    void beginViewModeTransition();
    void endViewModeTransition();
    void notifyViewModeChanged();
    /** 隐藏预览前记录预览滚动比例；显示预览时恢复（避免布局变化重置滚动位置）。 */
    void savePreviewScrollRatioForModes();
    void applyPendingPreviewRatioIfAny();
    /** 视口宽度变化导致滚动范围改变时，按比例在布局稳定后恢复预览滚动位置。 */
    void restorePreviewRatioAfterLayout(double ratio);
    void applyPendingLayoutRestore();
    /** 按目标块在预览中的位置重算并显示浮层几何；块完全离屏时自动提交关闭。 */
    void positionIrBlockEditor();
    /** 在指定源块上打开浮层（校验映射与支持类型）。 */
    void openIrBlockEditor(int sourceIndex);
    /** 浮层 Ctrl+Enter 提交回调。 */
    void onIrEditorCommitRequested();
    /** 源块在预览视口中的矩形（合并所属预览块/表格框架）。 */
    QRect irBlockViewportRect(int sourceIndex) const;
    /** 单个预览块在视口中的矩形。 */
    QRect irPreviewBlockViewportRect(const QTextBlock& block) const;
    /** 预览块是否含可见内容（文本/图片/分隔线），用于空白点击判定。 */
    bool isIrPreviewContentBlock(const QTextBlock& block) const;
    /**
     * 按视口坐标解析目标源块。
     * @param pos 预览视口坐标。
     * @param isLink 输出是否命中锚点/链接（非空 anchorAt）。
     * @param isBlank 输出是否落在空白/无效区域。
     * @return 源块下标；无法映射/不支持/空白返回 -1。
     */
    int irPreviewSourceAt(const QPoint& pos, bool* isLink = nullptr, bool* isBlank = nullptr) const;
    /** 同步浮层主题/字号。 */
    void updateIrEditorAppearance();

    CodeEditor* editor_ = nullptr;
    QTextBrowser* preview_ = nullptr;
    QWidget* previewContainer_ = nullptr;
    QStackedLayout* previewStack_ = nullptr;
    HighFidelityPreviewWidget* hfPreview_ = nullptr;
    IrBlockEditor* irEditor_ = nullptr;
    QSplitter* splitter_ = nullptr;
    QWidget* editorSide_ = nullptr;
    FindReplaceBar* findBar_ = nullptr;
    ExternalFileWatcher* watcher_ = nullptr;
    MarkdownHighlighter* highlighter_ = nullptr;
    QTimer previewTimer_;
    QTimer analysisTimer_;
    QTimer buildTimer_;
    QTimer loadingHideTimer_;
    QElapsedTimer loadOverlayElapsed_;

    // 加载遮罩 / 预览进度状态
    LoadingOverlay* loadingOverlay_ = nullptr;
    LoadingOverlay* previewLoadingOverlay_ = nullptr;
    bool loadOverlayActive_ = false;
    bool previewRenderingActive_ = false;
    bool loadingInProgress_ = false;
    int loadingMinDisplayMs_ = kDefaultLoadingMinDisplayMs;

    // 异步加载流水线状态（阶段机 / 纪元 / 取消令牌 / 分片装入 / 预览准备）
    quint64 loadEpoch_ = 0;
    std::shared_ptr<std::atomic_bool> loadCancel_;
    bool loadInFlight_ = false;
    bool loadAsync_ = false;
    bool loadHandoffDone_ = false;
    bool loadFinishedEmitted_ = false;
    bool loadSessionActive_ = false;
    bool loadTextFromMeta_ = false;
    LoadStage loadStage_ = LoadStage::Idle;
    QString loadFileName_;
    QString loadDetail_;
    qint64 loadByteSize_ = 0;
    TextFileData pendingLoadData_;
    QString pendingLoadPath_;
    bool pendingLoadUntitled_ = false;
    bool sourceInstallActive_ = false;
    bool sourceInstallBackupValid_ = false;
    bool sourceInstallBackupModified_ = false;
    QString sourceInstallBackupText_;
    int sourceInstallBackupCursor_ = 0;
    int sourceInstallBackupScroll_ = 0;
    int sourceInstallOffset_ = 0;
    quint64 sourceInstallEpoch_ = 0;
    QTimer sourceInstallTimer_;
    /** 源文档已提交（进入预览准备/完成阶段）；隐藏标签时据此延后而非取消加载事务。 */
    bool loadSourceCommitted_ = false;
    /** 显式标记：当前预览准备/重建归属于加载会话（仅 completeSourcePhase 开启，交棒/结束清除）。 */
    bool pendingLoadPreviewPrep_ = false;
    /** 当前增量预览构建归属本次加载会话（交棒后置位，完成/中断后清除）。 */
    bool loadPreviewBuildActive_ = false;
    /** 专用单线程池：限制大文件读取/异步统计并发，避免快速连续加载占满全局线程池。 */
    QThreadPool* loadPool_ = nullptr;
    /** 专用单线程池：限制预览解析并发，切换主题/重复刷新时取消旧令牌后串行执行。 */
    QThreadPool* previewPrepPool_ = nullptr;
    quint64 buildEpoch_ = 0;
    bool previewPrepInFlight_ = false;
    bool previewPrepIsLoad_ = false;
    quint64 previewPrepEpoch_ = 0;
    std::shared_ptr<std::atomic_bool> previewPrepCancel_;
    bool hiddenByUser_ = false;
    bool buildPausedHidden_ = false;
    bool previewDeferredHidden_ = false;

    // 超大文档分块渲染状态
    QTextDocument* buildDoc_ = nullptr;
    QStringList buildChunks_;
    int buildChunkIndex_ = 0;
    bool buildManual_ = false;
    double buildScrollRatio_ = 0.0;
    int lastReportedProgress_ = -1;

    Theme theme_;
    Theme previewStyledTheme_;
    /** 自定义外观设置（字体族/行距/页边距/自定义 CSS），默认全部跟随主题。 */
    AppearanceSettings appearance_;
    /** 嵌入预览使用的工作区索引（非拥有，可为 nullptr）。 */
    const WorkspaceIndex* workspaceIndex_ = nullptr;
    /** 是否启用块级嵌入预览（默认启用）。 */
    bool embedPreviewEnabled_ = true;
    bool previewThemeDirty_ = false;
    bool highlighterThemeDirty_ = false;
    QString filePath_;
    QString untitledId_;
    TextFileData meta_;
    bool untitled_ = true;
    bool previewPaused_ = false;
    bool previewDirty_ = false;
    bool previewPlaceholder_ = true;
    bool highlighterAttached_ = true;
    bool previewVisible_ = true;
    bool previewOnly_ = false;
    bool verticalSplit_ = false;

    // 高保真预览后端状态（自动切换 / 异步渲染 / 回退）
    PreviewBackend currentPreviewBackend_ = PreviewBackend::QTextDocument;
    bool highFidelityEnabled_ = true;
    bool hfRenderInFlight_ = false;
    quint64 hfRenderEpoch_ = 0;
    std::shared_ptr<std::atomic_bool> hfRenderCancel_;
    QString hfFallbackKey_;
    QString hfLastError_;
    QString hfPendingFallbackKey_;
    double hfPendingScrollRatio_ = 0.0;
    bool hfPendingManual_ = false;
    bool hfPendingLoadOwned_ = false;
    bool hfPendingIncremental_ = false;
    bool hfPendingPreserveRatio_ = false;
    bool hfPillShown_ = false;
    bool hfDeferredHidden_ = false;
    bool buildHighFidelity_ = false;
    QString buildHighFidelityKey_;
    QString hfFallbackHtml_;
    QSet<QString> hfFallbackAllowedPaths_;
    QHash<QUrl, QImage> hfFallbackResources_;
    qreal hfLastRenderWidth_ = 0.0;
    Theme hfRenderTheme_; ///< 最近一次启动高保真渲染时使用的主题（用于隐藏标签后台换主题后的失效判断）

    // 统一视图模式状态与滚动保持
    ViewMode lastNotifiedViewMode_ = ViewMode::Split; ///< 最近一次发出的 viewModeChanged 值
    int viewModeTransitionDepth_ = 0;                 ///< 模式切换嵌套深度（>0 时合并信号）
    double previewRestoreRatio_ = -1.0;               ///< 隐藏预览前记录的滚动比例（<0 无效）
    double pendingPreviewRestoreRatio_ = -1.0;        ///< 等待预览重建时消费的恢复比例
    double pendingLayoutRestoreRatio_ = -1.0;         ///< 视口变化后等待布局稳定恢复的比例
    bool buildPreserveRatio_ = false;                 ///< 分块构建用于模式切换恢复滚动，不覆盖为源码同步

    // IR（即时渲染）模式状态与源块映射
    bool irMode_ = false;                 ///< 当前是否处于 IR 模式
    bool irRestorePreviewOnly_ = false;   ///< 进入 IR 前的全预览状态
    bool irRestorePreviewVisible_ = true; ///< 进入 IR 前的预览显隐状态
    SourceBlockModel irModel_;            ///< 当前源块模型（随源文同步/按需解析）
    bool irModelDirty_ = true;            ///< 源文已变更、模型待刷新
    QVector<int> irPreviewBlockOwner_;    ///< 预览块号 -> 源块下标；-1 未映射，-2 脚注/不可编辑区
    QVector<QPair<int, int>> irBlockPreviewRanges_; ///< 源块下标 -> 预览块闭区间
    int irActiveBlockIndex_ = -1;         ///< 当前浮层编辑的源块下标（-1 无）
    SourceBlock irActiveBlock_;           ///< 当前浮层编辑的目标块快照
    QString irActiveOriginalText_;        ///< 打开浮层时的目标块原文（防外部改动冲突）
    bool irSwallowClickRelease_ = false;  ///< 浮层外部点击提交后吞掉对应释放事件
    bool irRenderContext_ = false;        ///< 正在执行 IR 渲染管线（用于解析标记属性）
    QSet<int> irMermaidMarkerIndices_;    ///< 本次 IR 渲染中带标记的顶层 Mermaid 块下标
    QSet<int> irDiagramImageIndices_;     ///< Mermaid 成功渲染为图片块的源块下标
    QSet<int> irDiagramFailureIndices_;   ///< Mermaid 渲染失败并注入文本锚点的源块下标
    QSet<int> irMathMarkerIndices_;       ///< 本次 IR 渲染中带标记的顶层数学块下标
    QSet<int> irMathImageIndices_;        ///< 数学块成功渲染为图片的源块下标
    QSet<int> irMathFailureIndices_;      ///< 数学块渲染失败并注入文本锚点的源块下标
    QString irLastBuildError_;            ///< 最近一次 IR 构建失败原因
    struct PendingHeading {
        bool active = false;
        int index = 0;
        int level = 0;
        QString text;
    };
    PendingHeading pendingHeading_;
    int previewFontPt_ = 11;
    /** Mermaid 渲染图缓存（key = 源码 + 主题 + 宽度哈希）。 */
    QHash<QString, QImage> diagramCache_;
    QHash<QString, QImage> mathCache_;
    bool buildProcessMediaPerChunk_ = false;
    bool buildMediaFirstChunk_ = false;
    /** 分块构建期间已注册到 buildDoc_ 的图片资源 URL，避免重复 addResource 触发资源缓存失效。 */
    QSet<QUrl> buildAddedResources_;
    /** 当前预览中 Mermaid 图表 key -> 原始源码；每次刷新重建，供点击时高清重渲染。 */
    QHash<QString, QString> diagramSources_;
    /** 最近一次预览渲染图表使用的逻辑最大宽度；用于窗口变窄时触发重渲染。 */
    qreal diagramMaxWidthUsed_ = 0.0;
    /** 最近一次预览是否渲染了数学公式图片（图片颜色无法就地换色，主题切换需重建）。 */
    bool previewHasMath_ = false;
    /** 最近一次预览数学公式使用的逻辑最大宽度；用于视口宽度变化时触发重渲染。 */
    qreal mathMaxWidthUsed_ = 0.0;
    /** 当前悬停链接的 href 与文档范围（用于清除/更新 ExtraSelection）。 */
    QString hoveredAnchorHref_;
    int hoveredAnchorStart_ = -1;
    int hoveredAnchorLength_ = 0;

    // 源码与预览双向滚动同步状态
    bool scrollSyncEnabled_ = true;
    /** 程序化设置滚动条值时的防重入守卫（避免 A→B→A 回环）。 */
    bool scrollSyncing_ = false;
    int lastEditorScrollValue_ = 0;
    int lastPreviewScrollValue_ = 0;
    /** 预览滚动位置变更纪元：用于让刷新后的延迟比例恢复不与用户滚动/同步竞争。 */
    quint64 previewScrollEpoch_ = 0;
    /** 分块构建完成后等待布局/滚动条范围稳定再进行源码→预览同步。 */
    bool pendingPostBuildSync_ = false;
    QTimer scrollSyncSettleTimer_;
    QTimer scrollSyncQuietTimer_;
    /** 滚动同步标题锚点缓存（仅当标题匹配且文档规模适中时启用）。 */
    bool scrollAnchorsValid_ = false;
    QVector<Heading> headingCache_;
    int headingCacheRevision_ = -1;
    bool headingCacheValid_ = false;
    /** (源码顶部可视行号, 预览文档像素偏移) 单调锚点表。 */
    QVector<QPair<int, int>> editorToPreviewAnchors_;
    /** (预览文档像素偏移, 源码顶部可视行号) 单调锚点表。 */
    QVector<QPair<int, int>> previewToEditorAnchors_;
    QPointer<QTextDocument> anchorPreviewDoc_;
    int anchorEditorBlockCount_ = -1;
    int anchorEditorRevision_ = -1;
    int anchorEditorWidth_ = -1;
    int anchorEditorLineSpacing_ = -1;
    bool anchorEditorWrap_ = true;
    int anchorPreviewWidth_ = -1;
    int anchorPreviewHeight_ = -1;
    qreal anchorPreviewDocHeight_ = -1.0;
    qreal anchorPreviewDocWidth_ = -1.0;
};

} // namespace qingmo

Q_DECLARE_METATYPE(qingmo::DocumentTab::ViewMode)
Q_DECLARE_METATYPE(qingmo::DocumentTab::LoadStage)
Q_DECLARE_METATYPE(qingmo::DocumentTab::PreviewBackend)
