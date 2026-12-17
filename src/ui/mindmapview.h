// QingMo - 文档思维导图交互视图与对话框
#pragma once

#include "mindmapmodel.h"
#include "theme.h"

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

class QEvent;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QPainter;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QWheelEvent;

namespace qingmo {

/** 思维导图配色令牌（按亮 / 暗主题解析，所有文字对比度 ≥ 4.5）。 */
struct MindMapColors {
    /** 画布背景。 */
    QColor canvasBg;
    /** 画布边框。 */
    QColor canvasBorder;
    /** 背景点阵颜色（含 alpha）。 */
    QColor dot;
    /** 节点 / 提示卡片底色。 */
    QColor cardBg;
    /** 卡片主文字（已确保与 cardBg 对比度 ≥ 4.5）。 */
    QColor text;
    /** 画布上的弱化文字（已确保与 canvasBg 对比度 ≥ 4.5）。 */
    QColor muted;
    /** 空态提示标题色（已确保与 cardBg 对比度 ≥ 4.5）。 */
    QColor hintTitle;
    /** 空态提示副标题色（已确保与 cardBg 对比度 ≥ 4.5）。 */
    QColor hintSub;
    /** 中心主题填充色。 */
    QColor rootFill;
    /** 中心主题文字色。 */
    QColor rootText;
    /** 选中描边 / 焦点环颜色。 */
    QColor selection;
    /** 悬停光环颜色。 */
    QColor hoverRing;
    /** 搜索命中高亮颜色。 */
    QColor highlight;
    /** 节点投影颜色。 */
    QColor shadow;
    /** 徽标与画布之间的分隔描边色。 */
    QColor badgeBorder;
    /** 分支色序（8 色，按一级分支序号循环）。 */
    QVector<QColor> branches;
    /** 是否暗色主题。 */
    bool dark = false;

    /** 取分支色（负数 / 越界按分支数循环）。 */
    QColor branchColor(int index) const;
    /** 计算指定分支与树深度的节点填充色（深度 1 带淡分支底色，更深接近卡片底色）。 */
    QColor branchFill(int index, int depth) const;
    /** 计算节点描边色（深度 1 用纯分支色，更深与卡片底色混合）。 */
    QColor branchBorder(int index, int depth) const;
    /** 计算节点文字色（与 branchFill 对比度 ≥ 4.5）。 */
    QColor branchText(int index, int depth) const;
    /** 计算分支色徽标上的文字色（对比度 ≥ 4.5）。 */
    QColor badgeText(int index) const;
};

/** 按主题解析思维导图配色令牌。 */
MindMapColors mindMapColorsForTheme(const Theme& theme);

/**
 * 文档思维导图交互视图。
 *
 * 以 QPainter 自绘中心主题、左右分支节点卡片与贝塞尔连线；支持滚轮光标锚定缩放
 * （0.25–3.0）、空白左键 / 中键拖拽平移、点击选中、双击或 Enter 跳转标题
 * （发出 headingActivated / openLineRequested）、空格或点击徽标折叠展开、
 * 方向键导航、搜索高亮定位以及 2x PNG 导出。
 */
class MindMapView : public QWidget
{
    Q_OBJECT

public:
    /** 最小缩放倍率。 */
    static constexpr qreal kMinZoom = 0.25;
    /** 最大缩放倍率。 */
    static constexpr qreal kMaxZoom = 3.0;
    /** PNG 导出默认倍率。 */
    static constexpr qreal kExportScale = 2.0;

    explicit MindMapView(QWidget* parent = nullptr);
    ~MindMapView() override;

    /**
     * 设置文档（标题 + Markdown 全文）并重建思维导图。
     * 会清空选中、搜索并自动适合窗口。
     */
    void setDocument(const QString& title, const QString& markdown);
    /** 直接按标题列表设置文档（跳过 Markdown 解析）。 */
    void setHeadings(const QString& title, const QVector<Heading>& headings);
    /** 仅更新文档标题并重建模型（保留标题列表与当前主题）。 */
    void setDocumentTitle(const QString& title);

    /** 当前文档标题（原始输入）。 */
    QString documentTitle() const { return title_; }
    /** 当前 Markdown 文本（setHeadings 时为空）。 */
    QString markdownText() const { return markdown_; }
    /** 当前模型。 */
    const MindMapModel& model() const { return model_; }
    /** 当前布局结果。 */
    const MindMapLayout& layout() const { return layout_; }
    /** 当前布局样式。 */
    const MindMapStyle& style() const { return style_; }
    /** 更新布局样式并重新布局。 */
    void setStyle(const MindMapStyle& style);
    /** 当前构建限制。 */
    const MindMapLimits& limits() const { return limits_; }
    /** 更新构建限制并按当前文档重建模型。 */
    void setLimits(const MindMapLimits& limits);

    /** 应用应用主题（仅刷新本控件配色，不修改全局样式）。 */
    void setTheme(const Theme& theme);
    /** 当前主题。 */
    const Theme& theme() const { return theme_; }
    /** 当前解析后的配色令牌。 */
    MindMapColors colors() const { return colors_; }

    /** 当前缩放倍率。 */
    qreal zoomFactor() const { return zoom_; }
    /** 画布原点在视口中的偏移。 */
    QPointF panOffset() const { return offset_; }
    /** 是否处于适合窗口模式。 */
    bool isFitMode() const { return fitMode_; }
    /** 以视口中心为锚设置缩放（钳制到 0.25–3.0）。 */
    void setZoomFactor(qreal zoom);
    /** 放大一档（以视口中心为锚）。 */
    void zoomIn();
    /** 缩小一档（以视口中心为锚）。 */
    void zoomOut();
    /** 重置为 100% 并居中画布。 */
    void zoomReset();
    /** 缩放并居中显示完整画布。 */
    void fitToWindow();
    /** 按视口像素平移。 */
    void panBy(const QPointF& delta);

    /** 当前选中节点 id；无选中返回空。 */
    QString selectedNodeId() const { return selectedId_; }
    /** 选中指定节点；不存在返回 false。传入空字符串等同清除选中。 */
    bool selectNode(const QString& id);
    /** 清除选中。 */
    void clearSelection();
    /** 激活指定节点（选中并跳转标题）；无有效行号时仅选中并返回 false。 */
    bool activateNode(const QString& id);

    /** 设置搜索关键字（空字符串关闭搜索）；自动高亮并定位首个匹配。 */
    void setSearchText(const QString& text);
    /** 当前搜索关键字。 */
    QString searchText() const { return searchText_; }
    /** 搜索是否激活（关键字非纯空白）。 */
    bool isSearchActive() const { return !searchText_.trimmed().isEmpty(); }
    /** 当前匹配数量。 */
    int searchMatchCount() const { return searchMatches_.size(); }
    /** 当前定位的匹配节点 id；无匹配返回空。 */
    QString focusedSearchNodeId() const;
    /** 切换到下一个匹配并居中；无匹配返回 -1。 */
    int focusNextSearchMatch();

    /** 切换节点折叠状态（含子节点才生效）。 */
    void toggleNodeCollapsed(const QString& id);
    /** 展开全部节点。 */
    void expandAll();
    /** 折叠全部非根分支节点。 */
    void collapseAll();
    /** 跳转当前选中节点的标题行（有有效行号时发出信号）。 */
    void activateSelected();

    /** 是否为空文档（无标题分支）。 */
    bool isEmpty() const { return model_.isEmpty(); }
    /** 当前可见节点数量。 */
    int visibleNodeCount() const;
    /** 按 id 查找布局节点；不存在返回 nullptr。 */
    const MindMapNodeLayout* nodeLayout(const QString& id) const;

    /** 画布坐标 → 视口坐标。 */
    QPointF mapToViewport(const QPointF& canvasPoint) const;
    /** 视口坐标 → 画布坐标。 */
    QPointF mapFromViewport(const QPointF& viewportPoint) const;
    /** 节点在视口中的矩形；不可见返回空矩形。 */
    QRectF nodeViewportRect(const QString& id) const;
    /** 节点折叠徽标在视口中的矩形；不存在返回空矩形。 */
    QRectF badgeViewportRect(const QString& id) const;

    /**
     * 按当前布局渲染完整思维导图为 2x 清晰图像（与当前缩放 / 平移无关）。
     * @param scale 像素倍率，默认 2.0。
     * @param transparent 是否透明底（不绘制背景、点阵与投影）。
     * @param error 失败时填写中文原因。
     * @return 成功返回图像；尺寸超限等失败返回空 QImage。
     */
    QImage renderToImage(qreal scale = kExportScale,
                         bool transparent = false,
                         QString* error = nullptr) const;
    /**
     * 导出 PNG 文件。
     * @param filePath 目标路径（UTF-8 / 本地路径）。
     * @param scale 像素倍率，默认 2.0。
     * @param transparent 是否透明底。
     * @param error 失败时填写中文原因。
     * @return 写入成功返回 true。
     */
    bool exportPng(const QString& filePath,
                   qreal scale = kExportScale,
                   bool transparent = false,
                   QString* error = nullptr) const;

signals:
    /** 激活带行号的节点（双击 / Enter）时发出，line 为 0 起始源行号。 */
    void headingActivated(int line);
    /** 与 headingActivated 同义的行号跳转请求，便于主窗口连接。 */
    void openLineRequested(int line);
    /** 缩放倍率变化时发出。 */
    void zoomChanged(qreal zoom);
    /** 选中节点变化时发出（清除选中时 id 为空）。 */
    void selectionChanged(const QString& id);
    /** 搜索文本或匹配数量变化时发出。 */
    void searchChanged(const QString& text, int matchCount);
    /** 模型 / 布局变化（文档更新、折叠、样式变更）时发出。 */
    void modelChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool event(QEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    QSize sizeHint() const override;

private:
    /** 命中测试结果。 */
    struct HitResult {
        QString nodeId;
        bool onBadge = false;
    };

    HitResult hitTestPoint(const QPointF& viewportPos) const;
    QString nodeIdAt(const QPointF& viewportPos, bool* onBadge = nullptr) const;
    void resetWithModel(MindMapModel model);
    void rebuildLayout(bool resetFit);
    void rebuildSearchMatches();
    void applyFit();
    void setTransform(qreal zoom, const QPointF& offset);
    void centerOnCanvasPoint(const QPointF& canvasPoint);
    void ensureNodeVisible(const QString& id);
    void emitActivations(const MindMapNodeLayout& node);
    void handleArrowKey(int key);
    void updateHover(const QPointF& viewportPos);
    void startPan(const QPointF& viewportPos);
    void endPan();
    void paintViewportDots(QPainter& painter) const;
    void paintCanvas(QPainter& painter, bool exporting, bool transparentBg) const;
    void paintExportDots(QPainter& painter) const;

    /** 当前文档标题。 */
    QString title_;
    /** 当前 Markdown 文本。 */
    QString markdown_;
    /** 最近一次解析的标题列表。 */
    QVector<Heading> headings_;
    /** 模型。 */
    MindMapModel model_;
    /** 布局结果。 */
    MindMapLayout layout_;
    /** 布局样式。 */
    MindMapStyle style_;
    /** 构建限制。 */
    MindMapLimits limits_;
    /** 当前主题与配色。 */
    Theme theme_;
    MindMapColors colors_;
    /** 视图变换：screen = canvas * zoom + offset。 */
    qreal zoom_ = 1.0;
    QPointF offset_;
    bool fitMode_ = true;
    /** 交互状态。 */
    QString selectedId_;
    QString hoverId_;
    bool hoverBadge_ = false;
    bool panning_ = false;
    Qt::MouseButton panButton_ = Qt::NoButton;
    QPointF lastMousePos_;
    /** 搜索状态。 */
    QString searchText_;
    QStringList searchMatches_;
    int searchFocusIndex_ = -1;
};

/**
 * 文档思维导图对话框（非模态）。
 *
 * 顶部显示文档标题、节点数、当前缩放与搜索框；工具条提供适合窗口、缩放、
 * 全部展开 / 折叠与导出 PNG；主体嵌入 MindMapView。标题跳转信号由视图转发。
 */
class MindMapDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MindMapDialog(QWidget* parent = nullptr);
    ~MindMapDialog() override;

    /** 设置文档（标题 + Markdown 全文）。 */
    void setDocument(const QString& title, const QString& markdown);
    /** 直接按标题列表设置文档。 */
    void setHeadings(const QString& title, const QVector<Heading>& headings);
    /** 仅更新文档标题并重建。 */
    void setDocumentTitle(const QString& title);
    /** 应用主题（对话框局部 QSS + 视图配色）。 */
    void setTheme(const Theme& theme);
    /** 当前主题。 */
    const Theme& theme() const { return theme_; }
    /** 内嵌思维导图视图。 */
    MindMapView* view() const { return view_; }
    /** 当前文档标题（原始输入）。 */
    QString documentTitle() const;
    /**
     * 导出 PNG（2x 清晰输出，复用当前布局）。
     * @param filePath 目标路径。
     * @param transparent 是否透明背景（不绘制画布底色、点阵与投影）。
     * @param error 失败时填写中文原因。
     * @return 写入成功返回 true。
     */
    bool exportPng(const QString& filePath, bool transparent = false, QString* error = nullptr) const;

signals:
    /** 节点激活跳转标题（行号 0 起始）。 */
    void headingActivated(int line);
    /** 同义行号跳转请求。 */
    void openLineRequested(int line);

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void buildUi();
    void applyAppearance();
    void updateHeader();
    void updateMetaLabel();
    void updateZoomLabel();
    void onSearchTextChanged(const QString& text);
    void exportWithDialog();

    /** 内嵌视图。 */
    MindMapView* view_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* metaLabel_ = nullptr;
    QLabel* zoomLabel_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QPushButton* fitButton_ = nullptr;
    QPushButton* zoomInButton_ = nullptr;
    QPushButton* zoomOutButton_ = nullptr;
    QPushButton* resetZoomButton_ = nullptr;
    QPushButton* expandAllButton_ = nullptr;
    QPushButton* collapseAllButton_ = nullptr;
    QPushButton* transparentButton_ = nullptr;
    QPushButton* exportButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;
    Theme theme_;
};

} // namespace qingmo
