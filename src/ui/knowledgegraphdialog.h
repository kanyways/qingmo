// QingMo - 知识图谱自绘画布与对话框（笔记双链关系可视化）
#pragma once

#include "knowledge/graphlayout.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"

#include <QColor>
#include <QDialog>
#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace qingmo {

class WorkspaceIndex;
struct WorkspaceSnapshot;

/**
 * 知识图谱自绘画布：QPainter 抗锯齿绘制节点/曲线边/标签/淡网格。
 *
 * 交互：滚轮以鼠标为锚缩放；左键拖拽平移；单击节点选中并发出 nodeSelected；
 * 双击节点发出 nodeActivated；双击空白适应窗口；键盘 +/- 缩放、方向键平移、
 * F/0 适应、R 重置、Enter 打开选中节点、Esc 交由对话框关闭。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class KnowledgeGraphCanvas : public QWidget
{
    Q_OBJECT

public:
    /** 构造画布。 */
    explicit KnowledgeGraphCanvas(QWidget* parent = nullptr);

    /** 设置主题并重绘。 */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    const Theme& theme() const { return theme_; }

    /** 传入图数据并执行确定性布局。 */
    void setGraphData(const GraphData& data,
                      const GraphLayoutOptions& options = GraphLayoutOptions());
    /** 直接设置已布局结果（测试/复用）。 */
    void setLayoutResult(const GraphLayoutResult& result);
    /** 返回当前布局结果。 */
    const GraphLayoutResult& layoutResult() const { return layout_; }

    /** 节点/边数量。 */
    int nodeCount() const { return layout_.nodes.size(); }
    int edgeCount() const { return layout_.edges.size(); }

    /** 当前视口变换。 */
    const GraphTransform& transform() const { return transform_; }
    double zoomFactor() const { return transform_.zoom; }
    QPointF panOffset() const { return transform_.pan; }
    /** 直接设置视口变换（用于测试/恢复视图）。 */
    void setTransform(const GraphTransform& transform);

    /** 适应窗口：完整显示图谱并居中。 */
    void fitToWindow();
    /** 重置视图：zoom=1、pan=(0,0)。 */
    void resetView();
    /** 以画布局部坐标 anchor 为锚点缩放。 */
    void zoomBy(double factor, const QPointF& anchorWidgetPos);
    /** 将指定节点平移到视口中心（不改变缩放）。 */
    void centerOnNode(int nodeIndex);

    /** 设置搜索关键字：匹配标题/路径/标签；非空时自动居中到首个匹配节点。 */
    void setSearchQuery(const QString& query);
    /** 当前搜索关键字。 */
    QString searchQuery() const { return searchQuery_; }
    /** 当前匹配节点 id 列表（按节点顺序，空查询为空）。 */
    QStringList matchingNodeIds() const;
    /** 当前匹配节点索引集合数量（供内部/测试）。 */
    int matchingNodeCount() const { return matchingIndices_.size(); }

    /** 选中节点索引（-1 表示未选中）；设置时发出 nodeSelected。 */
    int selectedNodeIndex() const { return selectedIndex_; }
    void setSelectedNodeIndex(int index);
    /** 选中节点的稳定 id；未选中返回空。 */
    QString selectedNodeId() const;
    /** 根据 id 查找节点索引，不存在返回 -1。 */
    int indexForNodeId(const QString& id) const;

    /** 节点屏幕坐标（画布局部坐标）；索引非法返回 (-1,-1)。 */
    QPointF nodeScreenPosition(int index) const;
    /** 世界坐标包围盒。 */
    QRectF worldBounds() const { return layout_.bounds; }
    /** 在画布局部坐标处命中测试，返回节点索引或 -1。 */
    int hitTestAt(const QPointF& widgetPos) const;

    /** 是否超过节点上限被裁剪（内部使用）。 */
    bool isTruncated() const { return layout_.truncatedNodes > 0; }

signals:
    /** 选中节点变化（-1 表示取消选中）。 */
    void nodeSelected(int index);
    /** 激活节点（双击/Enter），用于打开笔记。 */
    void nodeActivated(int index);
    /** 缩放/平移/适应等视图变化。 */
    void viewChanged();
    /** 搜索匹配结果变化。 */
    void searchMatchesChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    /** 依据主题与分组构建节点配色。 */
    void rebuildGroupColors();
    /** 重新计算搜索匹配集合并发出 searchMatchesChanged。 */
    void recomputeSearchMatches();
    /** 节点在当前选中/搜索状态下的不透明度系数（0.14~1.0）。 */
    double nodeOpacityFactor(int index) const;
    /** 重建选中节点邻接集合缓存。 */
    void rebuildSelectedNeighbors();
    void drawGrid(QPainter& painter, const QSizeF& viewport);
    void drawEdges(QPainter& painter, const QSizeF& viewport, int hovered,
                   const QSet<int>& neighbors);
    void drawNodes(QPainter& painter, const QSizeF& viewport, int hovered, double canvasZoom);
    void drawLabels(QPainter& painter, const QSizeF& viewport, int hovered, const QSet<int>& neighbors);
    void drawEmptyState(QPainter& painter, const QSizeF& viewport);
    QRectF canvasRect() const;

    Theme theme_;
    GraphLayoutResult layout_;
    GraphTransform transform_;
    QVector<QColor> nodeColors_;
    QHash<QString, int> idToIndex_;
    QSet<int> matchingIndices_;
    QStringList matchingIds_;
    QString searchQuery_;
    int selectedIndex_ = -1;
    int hoveredIndex_ = -1;
    QSet<int> selectedNeighbors_;
    bool dragging_ = false;
    bool dragMoved_ = false;
    QPointF pressPos_;
    QPointF pressPan_;
    bool autoFitPending_ = true;
};

/**
 * 知识图谱对话框：工具栏（搜索/未解析开关/适应/重置/导出站点）+ 画布 + 详情面板 + 统计。
 *
 * 支持注入 WorkspaceIndex（非拥有）、WorkspaceSnapshot（按值快照）或直接 setGraphData。
 * 主窗口接入：构造后连接 openFileRequested(QString) 打开对应笔记，show() 非模态显示即可。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class KnowledgeGraphDialog : public QDialog
{
    Q_OBJECT

public:
    /** 构造空图谱对话框（后续通过 setWorkspaceIndex / setSnapshot / setGraphData 注入）。 */
    explicit KnowledgeGraphDialog(const Theme& theme = makeTheme(ThemeKind::Light),
                                  QWidget* parent = nullptr);
    /** 构造并立即加载 WorkspaceIndex（非拥有指针，调用期间保持有效）。 */
    KnowledgeGraphDialog(const WorkspaceIndex* index, const Theme& theme, QWidget* parent = nullptr);
    ~KnowledgeGraphDialog() override;

    /** 切换主题（样式表/画布/详情配色）。 */
    void setTheme(const Theme& theme);
    /** 当前主题。 */
    const Theme& theme() const { return theme_; }

    /** 设置工作区索引（非拥有，可为 nullptr）并刷新；会清除 setSnapshot/setGraphData 数据。 */
    void setWorkspaceIndex(const WorkspaceIndex* index);
    /** 设置工作区快照（按值保存，便于测试/离线复用）并刷新。 */
    void setSnapshot(const WorkspaceSnapshot& snapshot);
    /** 直接设置图数据并刷新（不再依赖索引/快照）；详情面板仅显示图中可推导信息。 */
    void setGraphData(const GraphData& data);
    /** 重新构建并布局图谱。 */
    void refresh();

    /** 是否显示未解析链接虚节点。 */
    void setShowUnresolved(bool show);
    bool showUnresolved() const { return showUnresolved_; }

    /** 画布访问器（测试/高级集成）。 */
    KnowledgeGraphCanvas* canvas() const { return canvas_; }

    /** 图规模统计。 */
    int nodeCount() const;
    int edgeCount() const;
    /** 选中节点稳定 id。 */
    QString selectedNodeId() const;
    /** 当前搜索匹配 id 列表。 */
    QStringList matchingNodeIds() const;
    double zoomFactor() const;
    QPointF panOffset() const;
    /** 根据节点 id 选中并可选居中；成功返回 true。 */
    bool selectNodeById(const QString& id, bool center = true);
    /** 节点在画布中的局部坐标；不存在返回 (-1,-1)。 */
    QPointF nodeScreenPosition(const QString& id) const;
    /** 适应窗口 / 重置视图。 */
    void fitToWindow();
    void resetView();
    /** 设置搜索文本（与搜索框同步）。 */
    void setSearchText(const QString& text);
    /** 当前搜索文本。 */
    QString searchText() const;
    /** 底部统计文本。 */
    QString statsText() const;
    /** 警告文本（无警告为空）。 */
    QString warningText() const;

signals:
    /** 请求打开笔记（双击节点、Enter 或“打开笔记”按钮）；path 为笔记绝对路径。 */
    void openFileRequested(const QString& path);

protected:
    void showEvent(QShowEvent* event) override;

private:
    /** 构建完整对话框界面。 */
    void buildUi();
    /** 生成对话框局部追加样式表。 */
    QString dialogExtraStyleSheet() const;
    /** 刷新统计/警告/导出按钮状态。 */
    void updateStats();
    /** 根据选中节点更新详情面板。 */
    void updateDetail(int nodeIndex);
    /** 当前快照（索引优先，否则副本）。 */
    const WorkspaceSnapshot* currentSnapshot() const;
    /** 画布节点选中回调。 */
    void onNodeSelected(int index);
    /** 画布节点激活回调（发出 openFileRequested）。 */
    void onNodeActivated(int index);
    /** 打开导出静态站点目录选择与导出。 */
    void onExportSiteClicked();
    /** 详情面板链接激活（选中对应节点）。 */
    void onDetailLinkActivated(const QString& link);
    /** 打开按钮点击。 */
    void onOpenNoteClicked();
    /** 同步未解析开关复选状态/样式。 */
    void syncUnresolvedToggle();

    Theme theme_;
    const WorkspaceIndex* index_ = nullptr;
    WorkspaceSnapshot snapshotCopy_;
    bool hasSnapshot_ = false;
    bool useProvidedData_ = false;
    GraphData providedData_;
    bool showUnresolved_ = true;

    KnowledgeGraphCanvas* canvas_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QPushButton* unresolvedButton_ = nullptr;
    QPushButton* fitButton_ = nullptr;
    QPushButton* resetButton_ = nullptr;
    QPushButton* exportButton_ = nullptr;
    QLabel* detailTitle_ = nullptr;
    QLabel* detailPath_ = nullptr;
    QLabel* detailTags_ = nullptr;
    QLabel* detailStats_ = nullptr;
    QLabel* detailOutlinks_ = nullptr;
    QLabel* detailBacklinks_ = nullptr;
    QPushButton* openNoteButton_ = nullptr;
    QLabel* statsLabel_ = nullptr;
    QLabel* warningLabel_ = nullptr;
    QString selectedPath_;
};

} // namespace qingmo
