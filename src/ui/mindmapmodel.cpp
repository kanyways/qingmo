// QingMo - 文档思维导图数据模型与布局算法实现
#include "ui/mindmapmodel.h"

#include <QFontMetricsF>
#include <QtMath>

#include <cmath>

namespace qingmo {

namespace {

/** 清理文本：把换行 / 制表符折叠为空格并压缩连续空白。 */
QString cleanNodeText(const QString& raw)
{
    QString text = raw;
    text.replace(QLatin1Char('\t'), QLatin1Char(' '));
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return text.simplified();
}

int countAllNodes(const MindMapNode& node)
{
    int total = 1;
    for (const MindMapNode& child : node.children) {
        total += countAllNodes(child);
    }
    return total;
}

int countVisibleNodes(const MindMapNode& node)
{
    if (node.collapsed) {
        return 1;
    }
    int total = 1;
    for (const MindMapNode& child : node.children) {
        total += countVisibleNodes(child);
    }
    return total;
}

int computeTreeDepth(const MindMapNode& node, int depth)
{
    int deepest = depth;
    for (const MindMapNode& child : node.children) {
        deepest = qMax(deepest, computeTreeDepth(child, depth + 1));
    }
    return deepest;
}

void collectVisibleNodes(const MindMapNode& node, QVector<const MindMapNode*>& out)
{
    out.append(&node);
    if (node.collapsed) {
        return;
    }
    for (const MindMapNode& child : node.children) {
        collectVisibleNodes(child, out);
    }
}

const MindMapNode* findNodeConst(const MindMapNode& node, const QString& id)
{
    if (node.id == id) {
        return &node;
    }
    for (const MindMapNode& child : node.children) {
        if (const MindMapNode* found = findNodeConst(child, id)) {
            return found;
        }
    }
    return nullptr;
}

MindMapNode* findNodeMutable(MindMapNode& node, const QString& id)
{
    if (node.id == id) {
        return &node;
    }
    for (MindMapNode& child : node.children) {
        if (MindMapNode* found = findNodeMutable(child, id)) {
            return found;
        }
    }
    return nullptr;
}

const MindMapNode* findParentConst(const MindMapNode& node, const QString& id)
{
    for (const MindMapNode& child : node.children) {
        if (child.id == id) {
            return &node;
        }
        if (const MindMapNode* found = findParentConst(child, id)) {
            return found;
        }
    }
    return nullptr;
}

void setCollapsedRecursive(MindMapNode& node, bool includeRoot, bool isRoot)
{
    if ((!isRoot || includeRoot) && !node.children.isEmpty()) {
        node.collapsed = true;
    } else if (!isRoot) {
        node.collapsed = false;
    } else if (isRoot && !includeRoot) {
        node.collapsed = false;
    }
    for (MindMapNode& child : node.children) {
        setCollapsedRecursive(child, includeRoot, false);
    }
}

void expandAllRecursive(MindMapNode& node)
{
    node.collapsed = false;
    for (MindMapNode& child : node.children) {
        expandAllRecursive(child);
    }
}

MindMapNode* nodeAtPath(MindMapNode& root, const QVector<int>& path)
{
    MindMapNode* current = &root;
    for (int index : path) {
        if (index < 0 || index >= current->children.size()) {
            return nullptr;
        }
        current = &current->children[index];
    }
    return current;
}

/** 日文 / 中文 / 韩文等可任意断行的字符范围。 */
bool isCjkChar(QChar ch)
{
    const ushort code = ch.unicode();
    return (code >= 0x2E80 && code <= 0x9FFF)
        || (code >= 0xAC00 && code <= 0xD7AF)
        || (code >= 0xF900 && code <= 0xFAFF)
        || (code >= 0xFE30 && code <= 0xFE4F)
        || (code >= 0xFF00 && code <= 0xFFEF)
        || (code >= 0x3000 && code <= 0x303F);
}

/**
 * 节点文本折行。
 *
 * 按空格 / 单个 CJK 字符 / 拉丁词分词后贪心折行；拉丁词超宽按字符硬切；
 * 超过 maxLines 时保留前 maxLines 行并对末行加省略号。文本测量长度上限 400 字符。
 */
QStringList wrapNodeText(const QString& rawText,
                         const QFontMetricsF& metrics,
                         qreal maxWidth,
                         int maxLines,
                         bool* elided)
{
    if (elided) {
        *elided = false;
    }
    QString text = cleanNodeText(rawText);
    bool textCut = false;
    const int kMaxMeasureChars = 400;
    if (text.size() > kMaxMeasureChars) {
        text = text.left(kMaxMeasureChars);
        textCut = true;
    }
    if (text.isEmpty()) {
        text = QStringLiteral("(无标题)");
    }
    const int lineLimit = qMax(1, maxLines);

    struct Token {
        QString text;
        bool space = false;
    };
    QVector<Token> tokens;
    int i = 0;
    while (i < text.size()) {
        const QChar ch = text.at(i);
        if (ch.isSpace()) {
            tokens.append({QStringLiteral(" "), true});
            ++i;
        } else if (isCjkChar(ch)) {
            tokens.append({QString(ch), false});
            ++i;
        } else {
            const int start = i;
            while (i < text.size() && !text.at(i).isSpace() && !isCjkChar(text.at(i))) {
                ++i;
            }
            tokens.append({text.mid(start, i - start), false});
        }
    }

    QStringList lines;
    QString line;
    bool pendingSpace = false;
    auto flushLine = [&lines, &line, &pendingSpace]() {
        while (line.endsWith(QLatin1Char(' '))) {
            line.chop(1);
        }
        lines.append(line);
        line.clear();
        pendingSpace = false;
    };

    for (const Token& token : tokens) {
        if (token.space) {
            if (!line.isEmpty()) {
                pendingSpace = true;
            }
            continue;
        }
        const QString separator = (pendingSpace && !line.isEmpty()) ? QStringLiteral(" ") : QString();
        const QString candidate = line + separator + token.text;
        if (metrics.horizontalAdvance(candidate) <= maxWidth + 0.01) {
            line = candidate;
            pendingSpace = false;
            continue;
        }
        if (!line.isEmpty()) {
            flushLine();
        }
        if (metrics.horizontalAdvance(token.text) <= maxWidth + 0.01) {
            line = token.text;
            pendingSpace = false;
            continue;
        }
        // 超宽拉丁词按字符硬切
        for (int c = 0; c < token.text.size(); ++c) {
            const QString chStr(token.text.at(c));
            if (line.isEmpty()) {
                line = chStr;
            } else if (metrics.horizontalAdvance(line + chStr) <= maxWidth + 0.01) {
                line += chStr;
            } else {
                flushLine();
                line = chStr;
            }
        }
    }
    if (!line.isEmpty()) {
        flushLine();
    }
    if (lines.isEmpty()) {
        lines.append(QStringLiteral("(无标题)"));
    }

    bool wasElided = textCut;
    if (lines.size() > lineLimit) {
        lines = lines.mid(0, lineLimit);
        const QString marked = lines.at(lineLimit - 1) + QChar(0x2026);
        lines[lineLimit - 1] = metrics.elidedText(marked, Qt::ElideRight, maxWidth);
        wasElided = true;
    } else if (textCut) {
        const QString marked = lines.last() + QChar(0x2026);
        lines.last() = metrics.elidedText(marked, Qt::ElideRight, maxWidth);
    }
    // 兜底：任何仍超出宽度的行做省略，保证节点宽度不超过上限
    for (QString& textLine : lines) {
        if (metrics.horizontalAdvance(textLine) > maxWidth + 0.01) {
            textLine = metrics.elidedText(textLine, Qt::ElideRight, maxWidth);
            wasElided = true;
        }
    }
    if (elided) {
        *elided = wasElided;
    }
    return lines;
}

/** 测量结果。 */
struct MeasuredText {
    qreal width = 0.0;
    qreal height = 0.0;
    QStringList lines;
    bool elided = false;
};

void measureNode(const MindMapNode& node,
                 const MindMapStyle& style,
                 int depth,
                 MeasuredText& out)
{
    const bool isRoot = depth == 0;
    const QFont font = mindMapNodeFont(style, depth);
    const QFontMetricsF metrics(font);
    const qreal padX = isRoot ? style.rootPadX : style.nodePadX;
    const qreal padY = isRoot ? style.rootPadY : style.nodePadY;
    const qreal maxWidth = isRoot ? qMax<qreal>(style.rootMaxWidth, 80.0)
                                  : qMax(style.nodeMaxWidth, style.nodeMinWidth);
    const int maxLines = isRoot ? style.maxRootTextLines : style.maxTextLines;
    const qreal textMaxWidth = qMax<qreal>(16.0, maxWidth - 2.0 * padX);
    bool elided = false;
    QStringList lines = wrapNodeText(node.text, metrics, textMaxWidth, maxLines, &elided);

    qreal textWidth = 0.0;
    for (const QString& line : lines) {
        textWidth = qMax(textWidth, metrics.horizontalAdvance(line));
    }
    const qreal lineHeight = qMax<qreal>(metrics.lineSpacing(), 1.0);
    const qreal textHeight = lineHeight * lines.size();

    qreal width = textWidth + 2.0 * padX;
    if (!isRoot) {
        width = qMax(width, style.nodeMinWidth);
    }
    width = qBound(isRoot ? 0.0 : style.nodeMinWidth, width, maxWidth);
    qreal height = textHeight + 2.0 * padY;
    height = qMax(height, isRoot ? style.rootMinHeight : style.nodeMinHeight);

    out.width = qMax<qreal>(1.0, qCeil(width));
    out.height = qMax<qreal>(1.0, qCeil(height));
    out.lines = lines;
    out.elided = elided;
}

/** 布局内部树节点（持有测量结果、块高与放置后的矩形）。 */
struct LayoutItem {
    const MindMapNode* node = nullptr;
    int depth = 0;
    int branchIndex = -1;
    int side = 0;
    qreal width = 0.0;
    qreal height = 0.0;
    qreal blockHeight = 0.0;
    QStringList lines;
    bool elided = false;
    QRectF rect;
    QVector<LayoutItem> children;
};

LayoutItem buildLayoutItem(const MindMapNode& node,
                           const MindMapStyle& style,
                           int depth,
                           int branchIndex,
                           int side)
{
    LayoutItem item;
    item.node = &node;
    item.depth = depth;
    item.branchIndex = branchIndex;
    item.side = side;
    MeasuredText measured;
    measureNode(node, style, depth, measured);
    item.width = measured.width;
    item.height = measured.height;
    item.lines = measured.lines;
    item.elided = measured.elided;
    if (node.collapsed) {
        return item;
    }
    for (int i = 0; i < node.children.size(); ++i) {
        const MindMapNode& child = node.children.at(i);
        const int childBranch = (depth == 0) ? i : branchIndex;
        item.children.append(buildLayoutItem(child, style, depth + 1, childBranch, side));
    }
    return item;
}

qreal computeBlockHeight(LayoutItem& item, const MindMapStyle& style)
{
    if (item.children.isEmpty()) {
        item.blockHeight = item.height;
        return item.blockHeight;
    }
    qreal childrenTotal = 0.0;
    for (LayoutItem& child : item.children) {
        childrenTotal += computeBlockHeight(child, style);
    }
    childrenTotal += style.siblingGap * (item.children.size() - 1);
    item.blockHeight = qMax(item.height, childrenTotal);
    return item.blockHeight;
}

void assignSide(LayoutItem& item, int side)
{
    item.side = side;
    for (LayoutItem& child : item.children) {
        assignSide(child, side);
    }
}

int maxLayoutItemDepth(const LayoutItem& item)
{
    int deepest = item.depth;
    for (const LayoutItem& child : item.children) {
        deepest = qMax(deepest, maxLayoutItemDepth(child));
    }
    return deepest;
}

void collectMaxWidths(const LayoutItem& item, QVector<qreal>& rightWidths, QVector<qreal>& leftWidths)
{
    if (item.side > 0 && item.depth < rightWidths.size()) {
        rightWidths[item.depth] = qMax(rightWidths[item.depth], item.width);
    } else if (item.side < 0 && item.depth < leftWidths.size()) {
        leftWidths[item.depth] = qMax(leftWidths[item.depth], item.width);
    }
    for (const LayoutItem& child : item.children) {
        collectMaxWidths(child, rightWidths, leftWidths);
    }
}

void collectBounds(const LayoutItem& item, qreal& minX, qreal& maxX, qreal& minY, qreal& maxY)
{
    minX = qMin(minX, item.rect.left());
    maxX = qMax(maxX, item.rect.right());
    minY = qMin(minY, item.rect.top());
    maxY = qMax(maxY, item.rect.bottom());
    for (const LayoutItem& child : item.children) {
        collectBounds(child, minX, maxX, minY, maxY);
    }
}

void placeItem(LayoutItem& item,
               qreal blockTop,
               const QVector<qreal>& rightColumnLeft,
               const QVector<qreal>& leftColumnRight,
               const MindMapStyle& style)
{
    const qreal centerY = blockTop + item.blockHeight / 2.0;
    qreal x = 0.0;
    if (item.side > 0) {
        x = item.depth < rightColumnLeft.size() ? rightColumnLeft.at(item.depth) : 0.0;
    } else {
        const qreal columnRight = item.depth < leftColumnRight.size() ? leftColumnRight.at(item.depth) : 0.0;
        x = columnRight - item.width;
    }
    item.rect = QRectF(x, centerY - item.height / 2.0, item.width, item.height);
    if (item.children.isEmpty()) {
        return;
    }
    qreal childrenTotal = 0.0;
    for (const LayoutItem& child : item.children) {
        childrenTotal += child.blockHeight;
    }
    childrenTotal += style.siblingGap * (item.children.size() - 1);
    qreal cursor = blockTop + (item.blockHeight - childrenTotal) / 2.0;
    for (LayoutItem& child : item.children) {
        placeItem(child, cursor, rightColumnLeft, leftColumnRight, style);
        cursor += child.blockHeight + style.siblingGap;
    }
}

void emitNodeLayouts(const LayoutItem& item,
                     const LayoutItem* parentItem,
                     const QPointF& translation,
                     const MindMapStyle& style,
                     QVector<MindMapNodeLayout>& out)
{
    MindMapNodeLayout layoutNode;
    layoutNode.id = item.node->id;
    layoutNode.parentId = parentItem ? parentItem->node->id : QString();
    layoutNode.text = item.node->text;
    layoutNode.lines = item.lines;
    layoutNode.elided = item.elided;
    layoutNode.level = item.node->level;
    layoutNode.depth = item.depth;
    layoutNode.line = item.node->line;
    layoutNode.side = item.side;
    layoutNode.branchIndex = item.branchIndex;
    layoutNode.collapsed = item.node->collapsed;
    layoutNode.hasChildren = !item.node->children.isEmpty();
    layoutNode.hiddenChildCount = item.node->collapsed ? item.node->children.size() : 0;
    layoutNode.rect = item.rect.translated(translation);

    const bool isRoot = item.depth == 0;
    const qreal padX = isRoot ? style.rootPadX : style.nodePadX;
    const qreal padY = isRoot ? style.rootPadY : style.nodePadY;
    layoutNode.textRect = layoutNode.rect.adjusted(padX, padY, -padX, -padY);

    if (layoutNode.hasChildren) {
        const bool badgeOnLeft = item.side < 0;
        const qreal badgeX = badgeOnLeft ? layoutNode.rect.left() - style.badgeOffset
                                         : layoutNode.rect.right() + style.badgeOffset;
        const qreal badgeY = layoutNode.rect.center().y();
        layoutNode.badgeRect = QRectF(badgeX - style.badgeRadius,
                                      badgeY - style.badgeRadius,
                                      style.badgeRadius * 2.0,
                                      style.badgeRadius * 2.0);
    }

    if (!isRoot && parentItem) {
        const QRectF parentRect = parentItem->rect.translated(translation);
        if (item.side > 0) {
            layoutNode.childAnchor = QPointF(layoutNode.rect.left(), layoutNode.rect.center().y());
            layoutNode.parentAnchor = QPointF(parentRect.right(), parentRect.center().y());
        } else if (item.side < 0) {
            layoutNode.childAnchor = QPointF(layoutNode.rect.right(), layoutNode.rect.center().y());
            layoutNode.parentAnchor = QPointF(parentRect.left(), parentRect.center().y());
        } else {
            layoutNode.childAnchor = layoutNode.rect.center();
            layoutNode.parentAnchor = parentRect.center();
        }
    }

    out.append(layoutNode);
    for (const LayoutItem& child : item.children) {
        emitNodeLayouts(child, &item, translation, style, out);
    }
}

/** 一级分支按子树块高做前缀切分，返回右侧分支数量（前缀长度）。 */
int findSplitIndex(const QVector<LayoutItem>& branches)
{
    const int n = branches.size();
    if (n <= 1) {
        return n;
    }
    qreal total = 0.0;
    for (const LayoutItem& branch : branches) {
        total += branch.blockHeight;
    }
    qreal prefix = 0.0;
    qreal bestDiff = 0.0;
    int bestK = 1;
    bool first = true;
    for (int k = 1; k < n; ++k) {
        prefix += branches.at(k - 1).blockHeight;
        const qreal diff = qAbs(prefix - (total - prefix));
        if (first || diff < bestDiff - 1e-9) {
            first = false;
            bestDiff = diff;
            bestK = k;
        }
    }
    return bestK;
}

} // namespace

int MindMapModel::nodeCount() const
{
    return countAllNodes(root);
}

int MindMapModel::visibleNodeCount() const
{
    return countVisibleNodes(root);
}

int MindMapModel::maxDepth() const
{
    return computeTreeDepth(root, 0);
}

bool MindMapModel::isEmpty() const
{
    return root.children.isEmpty();
}

QVector<const MindMapNode*> MindMapModel::visibleNodes() const
{
    QVector<const MindMapNode*> nodes;
    collectVisibleNodes(root, nodes);
    return nodes;
}

const MindMapNode* MindMapModel::findNode(const QString& id) const
{
    if (id.isEmpty()) {
        return nullptr;
    }
    return findNodeConst(root, id);
}

MindMapNode* MindMapModel::findNode(const QString& id)
{
    if (id.isEmpty()) {
        return nullptr;
    }
    return findNodeMutable(root, id);
}

const MindMapNode* MindMapModel::findParent(const QString& id) const
{
    if (id.isEmpty() || id == root.id) {
        return nullptr;
    }
    return findParentConst(root, id);
}

bool MindMapModel::setCollapsed(const QString& id, bool collapsed)
{
    MindMapNode* node = findNode(id);
    if (!node || node->children.isEmpty()) {
        return false;
    }
    node->collapsed = collapsed;
    return true;
}

bool MindMapModel::toggleCollapsed(const QString& id)
{
    MindMapNode* node = findNode(id);
    if (!node || node->children.isEmpty()) {
        return false;
    }
    node->collapsed = !node->collapsed;
    return true;
}

void MindMapModel::expandAll()
{
    expandAllRecursive(root);
}

void MindMapModel::collapseAll(bool includeRoot)
{
    setCollapsedRecursive(root, includeRoot, true);
}

MindMapModel buildFromHeadings(const QString& title,
                               const QVector<Heading>& headings,
                               const MindMapLimits& limits)
{
    MindMapModel model;
    model.sourceHeadingCount = headings.size();
    const MindMapLimits effective{qMax(1, limits.maxNodes), qMax(1, limits.maxDepth)};
    const QString cleanedTitle = cleanNodeText(title);

    struct HeadingItem {
        int level = 1;
        int line = -1;
        QString text;
    };
    QVector<HeadingItem> items;
    items.reserve(headings.size());
    for (const Heading& heading : headings) {
        const QString text = cleanNodeText(heading.text);
        if (text.isEmpty()) {
            continue;
        }
        HeadingItem item;
        item.level = qBound(1, heading.level, 6);
        item.line = heading.line;
        item.text = text;
        items.append(item);
    }

    model.root.id = QStringLiteral("root");
    model.root.level = 0;
    model.root.line = -1;

    QString rootText = cleanedTitle;
    int startIndex = 0;
    if (!items.isEmpty() && items.first().level == 1) {
        const HeadingItem& first = items.first();
        if (rootText.isEmpty()) {
            rootText = first.text;
            model.root.line = first.line;
            startIndex = 1;
        } else if (first.text.compare(rootText, Qt::CaseInsensitive) == 0) {
            model.root.line = first.line;
            startIndex = 1;
        }
    }
    if (rootText.isEmpty()) {
        rootText = QStringLiteral("未命名文档");
    }
    model.root.text = rootText;

    struct StackFrame {
        int level = 1;
        QVector<int> path;
    };
    QVector<StackFrame> stack;
    int nextId = 1;
    int acceptedNodes = 1;

    for (int i = startIndex; i < items.size(); ++i) {
        const HeadingItem& item = items.at(i);
        while (!stack.isEmpty() && stack.last().level >= item.level) {
            stack.removeLast();
        }
        const int depth = stack.size() + 1;
        if (depth > effective.maxDepth || acceptedNodes >= effective.maxNodes) {
            model.truncatedNodeCount++;
            continue;
        }
        const QVector<int> parentPath = stack.isEmpty() ? QVector<int>() : stack.last().path;
        MindMapNode* parent = nodeAtPath(model.root, parentPath);
        if (!parent) {
            model.truncatedNodeCount++;
            continue;
        }
        MindMapNode child;
        child.id = QStringLiteral("n%1").arg(nextId++);
        child.text = item.text;
        child.level = item.level;
        child.line = item.line;
        parent->children.append(child);
        QVector<int> path = parentPath;
        path.append(parent->children.size() - 1);
        StackFrame frame;
        frame.level = item.level;
        frame.path = path;
        stack.append(frame);
        ++acceptedNodes;
    }
    model.truncated = model.truncatedNodeCount > 0;
    return model;
}

MindMapModel buildFromMarkdown(const QString& title,
                               const QString& markdown,
                               const MindMapLimits& limits)
{
    return buildFromHeadings(title, extractHeadings(markdown), limits);
}

QFont mindMapNodeFont(const MindMapStyle& style, int depth)
{
    QFont font;
    if (depth <= 0) {
        font.setPixelSize(qMax(8, style.rootFontSize));
        font.setBold(true);
    } else if (depth == 1) {
        font.setPixelSize(qMax(8, style.fontSize));
        font.setBold(true);
    } else {
        font.setPixelSize(qMax(8, style.fontSize));
        font.setBold(false);
    }
    return font;
}

const MindMapNodeLayout* MindMapLayout::find(const QString& id) const
{
    for (const MindMapNodeLayout& node : nodes) {
        if (node.id == id) {
            return &node;
        }
    }
    return nullptr;
}

QRectF MindMapLayout::nodeRect(const QString& id) const
{
    const MindMapNodeLayout* node = find(id);
    return node ? node->rect : QRectF();
}

MindMapLayout layoutMindMap(const MindMapModel& model, const MindMapStyle& style)
{
    MindMapLayout layout;
    layout.style = style;
    layout.empty = model.isEmpty();

    LayoutItem rootItem = buildLayoutItem(model.root, style, 0, -1, 0);
    const QRectF initialRootRect(-rootItem.width / 2.0,
                                 -rootItem.height / 2.0,
                                 rootItem.width,
                                 rootItem.height);
    rootItem.rect = initialRootRect;

    // 一级分支块高与左右分组
    QVector<int> rightIndices;
    QVector<int> leftIndices;
    if (!rootItem.children.isEmpty()) {
        for (LayoutItem& branch : rootItem.children) {
            computeBlockHeight(branch, style);
        }
        int splitIndex = rootItem.children.size();
        if (style.direction == MindMapDirection::BothSides) {
            splitIndex = findSplitIndex(rootItem.children);
        }
        for (int i = 0; i < rootItem.children.size(); ++i) {
            if (i < splitIndex) {
                assignSide(rootItem.children[i], 1);
                rightIndices.append(i);
            } else {
                assignSide(rootItem.children[i], -1);
                leftIndices.append(i);
            }
        }
        layout.rightBranchCount = rightIndices.size();
        layout.leftBranchCount = leftIndices.size();
    }

    // 列宽统计与列坐标
    const int maxDepthVisited = qMax(1, maxLayoutItemDepth(rootItem));
    QVector<qreal> rightWidths(maxDepthVisited + 2, 0.0);
    QVector<qreal> leftWidths(maxDepthVisited + 2, 0.0);
    for (const LayoutItem& branch : rootItem.children) {
        collectMaxWidths(branch, rightWidths, leftWidths);
    }
    QVector<qreal> rightColumnLeft(maxDepthVisited + 2, 0.0);
    QVector<qreal> leftColumnRight(maxDepthVisited + 2, 0.0);
    if (!rightIndices.isEmpty()) {
        rightColumnLeft[1] = rootItem.width / 2.0 + style.hGap;
        for (int depth = 2; depth <= maxDepthVisited; ++depth) {
            rightColumnLeft[depth] = rightColumnLeft[depth - 1] + rightWidths[depth - 1] + style.hGap;
        }
    }
    if (!leftIndices.isEmpty()) {
        leftColumnRight[1] = -rootItem.width / 2.0 - style.hGap;
        for (int depth = 2; depth <= maxDepthVisited; ++depth) {
            leftColumnRight[depth] = leftColumnRight[depth - 1] - leftWidths[depth - 1] - style.hGap;
        }
    }

    auto placeBranchGroup = [&](const QVector<int>& indices) {
        if (indices.isEmpty()) {
            return;
        }
        qreal total = 0.0;
        for (int index : indices) {
            total += rootItem.children.at(index).blockHeight;
        }
        total += style.branchGap * (indices.size() - 1);
        qreal cursor = -total / 2.0;
        for (int index : indices) {
            LayoutItem& branch = rootItem.children[index];
            placeItem(branch, cursor, rightColumnLeft, leftColumnRight, style);
            cursor += branch.blockHeight + style.branchGap;
        }
    };
    placeBranchGroup(rightIndices);
    placeBranchGroup(leftIndices);

    // 画布尺寸与根节点目标位置
    QPointF rootTarget;
    QRectF emptyHintRect;
    if (layout.empty) {
        const qreal hintHeight = 44.0;
        const qreal hintGap = 16.0;
        const qreal blockHeight = rootItem.height + hintGap + hintHeight;
        const qreal canvasWidth = qMax(style.minCanvasWidth, rootItem.width + 2.0 * style.margin);
        const qreal canvasHeight = qMax(style.minCanvasHeight, blockHeight + 2.0 * style.margin);
        const qreal startY = (canvasHeight - blockHeight) / 2.0;
        rootTarget = QPointF(canvasWidth / 2.0, startY + rootItem.height / 2.0);
        emptyHintRect = QRectF(canvasWidth / 2.0 - 190.0,
                               startY + rootItem.height + hintGap,
                               380.0,
                               hintHeight);
        layout.size = QSizeF(canvasWidth, canvasHeight);
    } else if (rootItem.children.isEmpty()) {
        // 根节点折叠或仅根节点
        const qreal canvasWidth = qMax(style.minCanvasWidth, rootItem.width + 2.0 * style.margin);
        const qreal canvasHeight = qMax(style.minCanvasHeight, rootItem.height + 2.0 * style.margin);
        rootTarget = QPointF(canvasWidth / 2.0, canvasHeight / 2.0);
        layout.size = QSizeF(canvasWidth, canvasHeight);
    } else {
        qreal minX = initialRootRect.left();
        qreal maxX = initialRootRect.right();
        qreal minY = initialRootRect.top();
        qreal maxY = initialRootRect.bottom();
        collectBounds(rootItem, minX, maxX, minY, maxY);
        const bool bothSides = !rightIndices.isEmpty() && !leftIndices.isEmpty();
        if (bothSides) {
            const qreal halfX = qMax(maxX, -minX) + style.margin;
            const qreal halfY = qMax(maxY, -minY) + style.margin;
            const qreal canvasWidth = qMax(style.minCanvasWidth, halfX * 2.0);
            const qreal canvasHeight = qMax(style.minCanvasHeight, halfY * 2.0);
            rootTarget = QPointF(canvasWidth / 2.0, canvasHeight / 2.0);
            layout.size = QSizeF(canvasWidth, canvasHeight);
        } else {
            const qreal contentWidth = (maxX - minX) + 2.0 * style.margin;
            const qreal contentHeight = (maxY - minY) + 2.0 * style.margin;
            const qreal canvasWidth = qMax(style.minCanvasWidth, contentWidth);
            const qreal canvasHeight = qMax(style.minCanvasHeight, contentHeight);
            const qreal targetX = -minX + style.margin;
            rootTarget = QPointF(targetX, canvasHeight / 2.0);
            layout.size = QSizeF(canvasWidth, canvasHeight);
        }
    }
    const QPointF translation = rootTarget;

    emitNodeLayouts(rootItem, nullptr, translation, style, layout.nodes);
    layout.emptyHintRect = emptyHintRect;
    layout.rootCenter = rootTarget;

    QRectF bounds;
    for (const MindMapNodeLayout& node : layout.nodes) {
        bounds = bounds.isNull() ? node.rect : bounds.united(node.rect);
    }
    layout.contentBounds = bounds;
    return layout;
}

} // namespace qingmo
