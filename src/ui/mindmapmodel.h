// QingMo - 文档思维导图数据模型与布局算法（纯逻辑，可单测）
#pragma once

#include "core/textfile.h"

#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace qingmo {

/** 思维导图节点。 */
struct MindMapNode {
    /** 节点唯一标识：根为 "root"，标题节点按阅读顺序为 "n1"、"n2"…… */
    QString id;
    /** 清理空白后的显示文本。 */
    QString text;
    /** 预留备注（MVP 为空）。 */
    QString note;
    /** 树级别：根为 0；标题节点保留 Markdown 原级别 1..6。 */
    int level = 0;
    /** 源文档 0 起始行号；合成根节点无对应行时为 -1。 */
    int line = -1;
    /** 是否折叠（仅含子节点的节点可折叠）。 */
    bool collapsed = false;
    /** 子节点（保持文档顺序）。 */
    QVector<MindMapNode> children;
};

/** 构建限制：超限时截断并记录计数，防止超大文档拖慢界面。 */
struct MindMapLimits {
    /** 节点总数上限（含根节点）。 */
    int maxNodes = 2000;
    /** 树深度上限（根深度为 0）。 */
    int maxDepth = 16;
};

/** 思维导图模型（值语义，可复制）。 */
struct MindMapModel {
    /** 中心主题根节点（始终存在）。 */
    MindMapNode root;
    /** 是否发生截断（节点数或深度超限）。 */
    bool truncated = false;
    /** 因超限被跳过的标题数量。 */
    int truncatedNodeCount = 0;
    /** 输入标题总数（含空文本标题）。 */
    int sourceHeadingCount = 0;

    /** 返回节点总数（含根节点）。 */
    int nodeCount() const;
    /** 返回当前可见节点数量（折叠节点的子树不计，含根节点）。 */
    int visibleNodeCount() const;
    /** 返回实际树深度（仅根节点时为 0）。 */
    int maxDepth() const;
    /** 没有标题分支（根节点无子节点）时返回 true。 */
    bool isEmpty() const;
    /** 前序返回所有可见节点指针（折叠节点的子树被跳过）。 */
    QVector<const MindMapNode*> visibleNodes() const;
    /**
     * 按 id 查找节点。
     * @param id 节点标识。
     * @return 找到返回节点指针；不存在返回 nullptr。
     */
    const MindMapNode* findNode(const QString& id) const;
    /** 按 id 查找可修改节点；不存在返回 nullptr。 */
    MindMapNode* findNode(const QString& id);
    /** 查找指定节点的父节点；根节点或不存在返回 nullptr。 */
    const MindMapNode* findParent(const QString& id) const;
    /**
     * 设置节点折叠状态。
     * @return 节点存在且含子节点并成功设置返回 true；否则返回 false。
     */
    bool setCollapsed(const QString& id, bool collapsed);
    /**
     * 切换节点折叠状态。
     * @return 节点存在且含子节点返回 true；否则返回 false。
     */
    bool toggleCollapsed(const QString& id);
    /** 展开全部节点。 */
    void expandAll();
    /** 折叠全部含子节点的节点；默认保留根节点展开。 */
    void collapseAll(bool includeRoot = false);
};

/**
 * 从标题列表构建思维导图模型。
 *
 * 规则：
 * 1. 中心主题取 title；若首条标题为 H1 且 title 为空或与 H1 文本相同（忽略大小写），
 *    吸收该 H1 作为根，root.line 取该标题行号。
 * 2. title 为空且没有可吸收的首个 H1 时，根文本为「未命名文档」。
 * 3. 其余标题挂到最近的低级别祖先下；缺失层级直接挂到合适父节点。
 * 4. 空文本标题跳过；重复标题保留；节点数 / 深度超限截断并标记 truncated。
 */
MindMapModel buildFromHeadings(const QString& title,
                               const QVector<Heading>& headings,
                               const MindMapLimits& limits = MindMapLimits());

/** 从 Markdown 文本提取标题（跳过围栏代码块）并构建模型。 */
MindMapModel buildFromMarkdown(const QString& title,
                               const QString& markdown,
                               const MindMapLimits& limits = MindMapLimits());

/** 布局方向：经典左右分列 / 单侧右向逻辑图。 */
enum class MindMapDirection {
    BothSides,
    RightSide
};

/** 思维导图布局样式（画布像素 / 缩放前坐标）。 */
struct MindMapStyle {
    /** 一级分支分布方向。 */
    MindMapDirection direction = MindMapDirection::BothSides;
    /** 普通节点最大宽度。 */
    qreal nodeMaxWidth = 236.0;
    /** 根节点最大宽度。 */
    qreal rootMaxWidth = 300.0;
    /** 普通节点最小宽度。 */
    qreal nodeMinWidth = 64.0;
    /** 普通节点水平内边距。 */
    qreal nodePadX = 13.0;
    /** 普通节点垂直内边距。 */
    qreal nodePadY = 8.0;
    /** 根节点水平内边距。 */
    qreal rootPadX = 22.0;
    /** 根节点垂直内边距。 */
    qreal rootPadY = 12.0;
    /** 普通节点最小高度。 */
    qreal nodeMinHeight = 34.0;
    /** 根节点最小高度。 */
    qreal rootMinHeight = 46.0;
    /** 相邻层级列之间的水平间距。 */
    qreal hGap = 58.0;
    /** 同一父节点下相邻子块之间的垂直间距。 */
    qreal siblingGap = 12.0;
    /** 中心主题各一级分支块之间的垂直间距。 */
    qreal branchGap = 22.0;
    /** 画布四周边距。 */
    qreal margin = 44.0;
    /** 普通节点圆角半径。 */
    qreal cornerRadius = 10.0;
    /** 根节点圆角参考值（绘制时使用高度一半形成胶囊）。 */
    qreal rootCornerRadius = 23.0;
    /** 正文字号（像素）。 */
    int fontSize = 13;
    /** 根节点字号（像素）。 */
    int rootFontSize = 16;
    /** 普通节点最多显示行数。 */
    int maxTextLines = 2;
    /** 根节点最多显示行数。 */
    int maxRootTextLines = 2;
    /** 折叠徽标半径。 */
    qreal badgeRadius = 10.0;
    /** 徽标圆心到节点朝外边缘的水平偏移。 */
    qreal badgeOffset = 11.0;
    /** 最小画布宽度。 */
    qreal minCanvasWidth = 560.0;
    /** 最小画布高度。 */
    qreal minCanvasHeight = 280.0;
};

/** 返回指定深度节点使用的字体（布局测量与绘制共用，保证尺寸一致）。 */
QFont mindMapNodeFont(const MindMapStyle& style, int depth);

/** 布局后的单个可见节点。 */
struct MindMapNodeLayout {
    /** 节点标识。 */
    QString id;
    /** 父节点标识；根节点为空。 */
    QString parentId;
    /** 节点完整文本（tooltip 使用）。 */
    QString text;
    /** 折行并可能省略后的显示行。 */
    QStringList lines;
    /** 文本是否被省略（折行截断或超长截断）。 */
    bool elided = false;
    /** 原标题级别：根 0，标题 1..6。 */
    int level = 0;
    /** 树深度：根 0，一级分支 1…… */
    int depth = 0;
    /** 源文档行号（根可能为 -1）。 */
    int line = -1;
    /** 所在侧：-1 左侧、0 根、+1 右侧。 */
    int side = 0;
    /** 所属一级分支序号（根为 -1），用于配色。 */
    int branchIndex = -1;
    /** 当前是否折叠。 */
    bool collapsed = false;
    /** 是否含子节点（无论是否折叠）。 */
    bool hasChildren = false;
    /** 折叠时隐藏的直接子节点数量；展开时为 0。 */
    int hiddenChildCount = 0;
    /** 节点卡片矩形（画布坐标）。 */
    QRectF rect;
    /** 文本绘制区域（画布坐标）。 */
    QRectF textRect;
    /** 折叠 / 展开徽标圆形矩形；仅 hasChildren 时有效。 */
    QRectF badgeRect;
    /** 父节点侧连接锚点（画布坐标）；根节点无效。 */
    QPointF parentAnchor;
    /** 本节点侧连接锚点（画布坐标）；根节点无效。 */
    QPointF childAnchor;
};

/** 一次布局的完整结果。 */
struct MindMapLayout {
    /** 可见节点列表（前序，根节点在首位）。 */
    QVector<MindMapNodeLayout> nodes;
    /** 所有节点矩形的外接矩形（紧致包围盒）。 */
    QRectF contentBounds;
    /** 画布尺寸（含边距与居中留白）。 */
    QSizeF size;
    /** 中心主题中心在画布中的位置。 */
    QPointF rootCenter;
    /** 空文档提示卡片矩形（仅 empty 时有效）。 */
    QRectF emptyHintRect;
    /** 是否为空文档（无标题分支）。 */
    bool empty = false;
    /** 左侧一级分支数量。 */
    int leftBranchCount = 0;
    /** 右侧一级分支数量。 */
    int rightBranchCount = 0;
    /** 实际采用的样式。 */
    MindMapStyle style;

    /** 按 id 查找布局节点；不存在返回 nullptr。 */
    const MindMapNodeLayout* find(const QString& id) const;
    /** 按 id 返回节点矩形；不存在返回空矩形。 */
    QRectF nodeRect(const QString& id) const;
};

/**
 * 计算思维导图布局。
 *
 * 需要已创建 QGuiApplication（文本测量依赖字体数据库）。布局完全确定，
 * 同一模型与样式重复调用结果一致；各节点矩形互不重叠。
 */
MindMapLayout layoutMindMap(const MindMapModel& model, const MindMapStyle& style = MindMapStyle());

} // namespace qingmo
