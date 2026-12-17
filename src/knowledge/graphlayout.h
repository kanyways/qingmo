// QingMo - 知识图谱数据构建与确定性力导向布局（纯 QtCore，可独立单测）
#pragma once

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

class WorkspaceIndex;
struct WorkspaceSnapshot;

/** 图谱节点：已解析笔记或未解析链接虚节点。 */
struct GraphNode {
    /** 节点稳定 id：笔记为规范绝对路径；未解析节点为 "unresolved:<target>"。 */
    QString id;
    /** 显示标题（笔记标题或未解析目标文本）。 */
    QString title;
    /** 笔记绝对路径；未解析节点为空。 */
    QString path;
    /** 笔记标签（未解析节点为空）。 */
    QStringList tags;
    /** true 表示未解析链接虚节点。 */
    bool unresolved = false;
    /** 连接度（由布局/构建阶段按边表计算）。 */
    int degree = 0;
    /** 布局输出坐标（世界坐标系，居中于原点附近）。 */
    QPointF position;
};

/** 图谱有向边：source 笔记指向 target（已解析笔记或未解析虚节点）。 */
struct GraphEdge {
    /** 起点节点索引。 */
    int source = -1;
    /** 终点节点索引。 */
    int target = -1;
    /** true 表示指向未解析虚节点的边。 */
    bool unresolved = false;
    /** 边权重（当前每条 wiki 链接权重为 1）。 */
    int weight = 1;
};

/** 图数据构建结果。 */
struct GraphData {
    /** 节点列表（笔记按绝对路径升序，未解析节点按目标字典序追加）。 */
    QVector<GraphNode> nodes;
    /** 边列表（父子关系全部来自 wiki 链接）。 */
    QVector<GraphEdge> edges;
    /** 因节点上限裁剪掉的节点数（布局阶段填充）。 */
    int truncatedNodes = 0;
    /** 因节点裁剪而丢弃的边数（布局阶段填充）。 */
    int truncatedEdges = 0;
};

/** 图数据构建选项。 */
struct GraphBuildOptions {
    /** 是否把未解析的 wiki 目标生成虚节点与虚边；false 时忽略。 */
    bool includeUnresolved = true;
    /** 是否保留指向自身的 wiki 链接边（默认保留，布局不对其施加引力）。 */
    bool includeSelfLinks = true;
};

/**
 * 从 WorkspaceIndex 构建图谱数据（使用索引自身的 wiki 解析规则）。
 * @param index 工作区索引（只读）
 * @param options 构建选项
 * @return 图数据；节点顺序稳定可重复
 */
GraphData buildGraphFromIndex(const WorkspaceIndex& index,
                              const GraphBuildOptions& options = GraphBuildOptions());

/**
 * 从 WorkspaceSnapshot 构建图谱数据（不依赖 WorkspaceIndex）。
 * 链接解析顺序与 WorkspaceIndex::resolveLinkTarget 保持一致：
 * 绝对/根相对/来源目录相对路径 → stem → title/相对根路径 → basename 兜底。
 * @param snapshot 工作区快照（只读）
 * @param options 构建选项
 * @return 图数据；节点顺序稳定可重复
 */
GraphData buildGraphFromSnapshot(const WorkspaceSnapshot& snapshot,
                                 const GraphBuildOptions& options = GraphBuildOptions());

/** 力导向布局参数；默认值面向 100~500 节点的桌面图谱视图。 */
struct GraphLayoutOptions {
    /** 最大力导向迭代次数（节点数过多时内部自动降迭代）。 */
    int iterations = 160;
    /** 参考画布宽高（决定初始温度与冷却幅度）。 */
    double width = 960.0;
    double height = 660.0;
    /** 理想边长（斥力/引力平衡距离，世界像素）。 */
    double idealLength = 105.0;
    /** 节点最小间距（重叠松弛与孤立节点网格单元，世界像素）。 */
    double spacing = 44.0;
    /** 速度阻尼系数（0~1）。 */
    double damping = 0.82;
    /** 向原点的重力系数，防止连通分量无限漂移。 */
    double gravity = 0.08;
    /** 最多参与布局的节点数；超出时按连接度降序（同度按原顺序）保留。 */
    int maxNodes = 500;
    /** 确定性初始抖动种子；相同输入与参数输出逐位一致。 */
    quint32 seed = 0x514D4F47u;
};

/** 布局结果。 */
struct GraphLayoutResult {
    /** 布局后的节点（含 degree 与 position）。 */
    QVector<GraphNode> nodes;
    /** 过滤后的边（端点索引指向 nodes）。 */
    QVector<GraphEdge> edges;
    /** 含节点留白的世界坐标包围盒（以原点为中心）。 */
    QRectF bounds;
    /** 输入节点总数（裁剪前）。 */
    int totalNodes = 0;
    /** 被裁剪的节点数。 */
    int truncatedNodes = 0;
    /** 被裁剪的边数。 */
    int truncatedEdges = 0;
};

/**
 * 计算确定性力导向布局。
 *
 * 连接节点使用黄金角螺旋确定性初始化 + Fruchterman-Reingold 迭代
 * （斥力/引力/重力、阻尼、线性冷却）+ 重叠松弛；孤立节点在主图下方网格排列；
 * 最后合并包围盒居中到原点。输入非法端点被忽略；结果保证无 NaN/Inf。
 *
 * @param nodes 输入节点（position 会被覆盖）
 * @param edges 输入边
 * @param options 布局参数
 * @return 布局结果
 */
GraphLayoutResult layoutGraph(const QVector<GraphNode>& nodes, const QVector<GraphEdge>& edges,
                              const GraphLayoutOptions& options = GraphLayoutOptions());

/** 节点绘制/命中半径（世界像素）：按连接度 5~16，未解析节点固定 5。 */
double graphNodeRadius(const GraphNode& node);

/**
 * 视口变换数学：屏幕坐标 = 视口中心 + pan + 世界坐标 * zoom。
 * 供画布绘制、命中测试与单元测试共享。
 */
struct GraphTransform {
    /** 屏幕平移偏移（像素）。 */
    QPointF pan;
    /** 缩放倍率（>0）。 */
    double zoom = 1.0;

    /** 世界坐标 → 画布局部屏幕坐标。 */
    QPointF worldToScreen(const QPointF& world, const QSizeF& viewport) const;
    /** 画布局部屏幕坐标 → 世界坐标。 */
    QPointF screenToWorld(const QPointF& screen, const QSizeF& viewport) const;
    /** 按屏幕像素平移。 */
    void panBy(const QPointF& delta);
    /**
     * 以屏幕锚点为中心缩放：保持锚点下的世界坐标不动。
     * @return 缩放倍率实际发生变化返回 true。
     */
    bool zoomAround(const QPointF& screenAnchor, const QSizeF& viewport, double factor,
                    double minZoom = 0.10, double maxZoom = 6.0);
    /**
     * 使 worldBounds 完整显示在视口内并居中。
     * @return 包围盒或视口有效时返回 true。
     */
    bool fit(const QRectF& worldBounds, const QSizeF& viewport, double padding = 44.0,
             double maxZoom = 1.40, double minZoom = 0.08);
    /** 当前视口可见的世界坐标矩形。 */
    QRectF visibleWorldRect(const QSizeF& viewport) const;
    /** 重置为 pan=(0,0)、zoom=1.0。 */
    void reset();
};

/**
 * 命中测试：返回屏幕坐标附近最近的节点索引；未命中返回 -1。
 * 命中半径为节点半径 * zoom + hitSlop。
 */
int hitTestGraphNode(const QVector<GraphNode>& nodes, const GraphTransform& transform,
                     const QSizeF& viewport, const QPointF& screenPos, double hitSlop = 4.0);

} // namespace qingmo
