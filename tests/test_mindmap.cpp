// QingMo - 文档思维导图视图单元测试（模型 / 布局 / 交互 / 导出 / 对话框，offscreen）
#include "theme.h"
#include "ui/mindmapmodel.h"
#include "ui/mindmapview.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>
#include <QtMath>

using namespace qingmo;

namespace {

/** 构造标题条目。 */
Heading makeHeading(int level, const QString& text, int line)
{
    Heading heading;
    heading.level = level;
    heading.text = text;
    heading.line = line;
    return heading;
}

/** 测试用 Markdown：4 个一级分支，三级嵌套。 */
QString sampleMarkdown()
{
    return QStringLiteral(
        "# 青墨思维导图\n"
        "\n"
        "## 项目背景\n"
        "### 目标用户\n"
        "#### 桌面写作者\n"
        "### 核心痛点\n"
        "## 功能规划\n"
        "### 视图系统\n"
        "#### 缩放与平移\n"
        "#### 折叠与搜索\n"
        "### 导出能力\n"
        "## 技术架构\n"
        "### 数据模型\n"
        "### 布局算法\n"
        "## 质量保障\n"
        "### 单元测试\n"
        "### 视觉验收\n");
}

/** 在布局中按完整文本查找节点 id。 */
QString idByText(const MindMapLayout& layout, const QString& text)
{
    for (const MindMapNodeLayout& node : layout.nodes) {
        if (node.text == text) {
            return node.id;
        }
    }
    return QString();
}

/** 节点矩形两两不重叠检查。 */
bool layoutHasNoOverlap(const MindMapLayout& layout)
{
    for (int i = 0; i < layout.nodes.size(); ++i) {
        const QRectF a = layout.nodes.at(i).rect;
        for (int j = i + 1; j < layout.nodes.size(); ++j) {
            const QRectF b = layout.nodes.at(j).rect;
            const QRectF inter = a.intersected(b);
            if (inter.width() > 0.01 && inter.height() > 0.01) {
                return false;
            }
        }
    }
    return true;
}

/** 发送滚轮事件（angleDelta.y 为 120 的倍数）。 */
void sendWheel(QWidget* widget, const QPointF& localPos, int deltaY)
{
    QWheelEvent event(localPos,
                      widget->mapToGlobal(localPos.toPoint()),
                      QPoint(),
                      QPoint(0, deltaY),
                      Qt::NoButton,
                      Qt::NoModifier,
                      Qt::NoScrollPhase,
                      false);
    QCoreApplication::sendEvent(widget, &event);
}

/** 发送鼠标事件。 */
void sendMouse(QWidget* widget,
               QEvent::Type type,
               const QPointF& localPos,
               Qt::MouseButton button,
               Qt::MouseButtons buttons,
               Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QMouseEvent event(type,
                      localPos,
                      widget->mapToGlobal(localPos.toPoint()),
                      button,
                      buttons,
                      modifiers);
    QCoreApplication::sendEvent(widget, &event);
}

/** 执行一次拖拽（按下 → 移动 → 释放）。 */
void dragMouse(QWidget* widget,
               const QPointF& from,
               const QPointF& to,
               Qt::MouseButton button)
{
    sendMouse(widget, QEvent::MouseButtonPress, from, button, button);
    sendMouse(widget, QEvent::MouseMove, to, Qt::NoButton, button);
    sendMouse(widget, QEvent::MouseButtonRelease, to, button, Qt::NoButton);
}

bool near(qreal a, qreal b, qreal epsilon = 1e-6)
{
    return qAbs(a - b) <= epsilon;
}

} // namespace

class TestMindMap : public QObject
{
    Q_OBJECT

private slots:
    void buildFromMarkdownHierarchy();
    void buildFromHeadingsEdgeCasesAndLimits();
    void collapseAndExpand();
    void layoutBasicsNoOverlap();
    void layoutSingleSideAndDeterminism();
    void layoutFoldCompact();
    void layoutLongTextWrap();
    void layoutPerformanceLargeDocument();
    void themeColorsContrast();
    void viewDocumentPaintAndTheme();
    void viewZoomAnchorAndPan();
    void viewSelectionAndActivation();
    void viewCollapseBadgeAndKeyboard();
    void viewSearchAndLocate();
    void viewExportPng();
    void dialogUiThemeEmptyAndScreenshots();
};

void TestMindMap::buildFromMarkdownHierarchy()
{
    const QString markdown = QStringLiteral(
        "# 项目总览\n"
        "\n"
        "## 背景\n"
        "### 目标\n"
        "#### 细节\n"
        "## 架构\n"
        "#### 跳级子项\n"
        "## 背景\n"
        "\n"
        "```markdown\n"
        "# 代码块伪标题\n"
        "## 也不应出现\n"
        "```\n"
        "\n"
        "### 结尾\n");

    const QVector<Heading> extracted = extractHeadings(markdown);
    const MindMapModel model = buildFromMarkdown(QStringLiteral("我的项目"), markdown);

    QCOMPARE(model.root.id, QStringLiteral("root"));
    QCOMPARE(model.root.text, QStringLiteral("我的项目"));
    QCOMPARE(model.root.level, 0);
    QCOMPARE(model.root.line, -1);
    QVERIFY(!model.isEmpty());
    QVERIFY(!model.truncated);
    QCOMPARE(model.sourceHeadingCount, extracted.size());
    QCOMPARE(model.sourceHeadingCount, 8); // 代码块内 2 行伪标题被忽略
    QCOMPARE(model.nodeCount(), 9); // 根 + 8 条有效标题

    // 标题与 title 不同，首个 H1 作为普通一级分支
    QCOMPARE(model.root.children.size(), 1);
    const MindMapNode& overview = model.root.children.at(0);
    QCOMPARE(overview.id, QStringLiteral("n1"));
    QCOMPARE(overview.text, QStringLiteral("项目总览"));
    QCOMPARE(overview.level, 1);
    QCOMPARE(overview.line, 0);

    // H2 同级挂载，重复标题保留
    QCOMPARE(overview.children.size(), 3);
    QCOMPARE(overview.children.at(0).text, QStringLiteral("背景"));
    QCOMPARE(overview.children.at(0).line, 2);
    QCOMPARE(overview.children.at(1).text, QStringLiteral("架构"));
    QCOMPARE(overview.children.at(1).line, 5);
    QCOMPARE(overview.children.at(2).text, QStringLiteral("背景"));
    QCOMPARE(overview.children.at(2).line, 7);
    QVERIFY(overview.children.at(0).id != overview.children.at(2).id);

    // H3 嵌套在 H2 下，H4 嵌套在最近的 H3 下
    const MindMapNode& background = overview.children.at(0);
    QCOMPARE(background.children.size(), 1);
    QCOMPARE(background.children.at(0).text, QStringLiteral("目标"));
    QCOMPARE(background.children.at(0).level, 3);
    QCOMPARE(background.children.at(0).line, 3);
    QCOMPARE(background.children.at(0).children.size(), 1);
    QCOMPARE(background.children.at(0).children.at(0).text, QStringLiteral("细节"));
    QCOMPARE(background.children.at(0).children.at(0).level, 4);
    QCOMPARE(background.children.at(0).children.at(0).line, 4);

    // 缺失层级（H4 直接跟在 H2 后）挂到 H2 下
    const MindMapNode& architecture = overview.children.at(1);
    QCOMPARE(architecture.children.size(), 1);
    QCOMPARE(architecture.children.at(0).text, QStringLiteral("跳级子项"));
    QCOMPARE(architecture.children.at(0).level, 4);
    QCOMPARE(architecture.children.at(0).line, 6);

    // 尾随 H3 挂在第二个 H2 背景 下
    const MindMapNode& secondBackground = overview.children.at(2);
    QCOMPARE(secondBackground.children.size(), 1);
    QCOMPARE(secondBackground.children.at(0).text, QStringLiteral("结尾"));
    QCOMPARE(secondBackground.children.at(0).line, 14);

    // 代码块内伪标题不得出现
    for (const MindMapNode* node : model.visibleNodes()) {
        QVERIFY(!node->text.contains(QStringLiteral("代码块伪标题")));
        QVERIFY(!node->text.contains(QStringLiteral("也不应出现")));
    }

    // 首个 H1 吸收规则：title 为空 → 根取首个 H1 且吸收
    const QString md2 = QStringLiteral("# 产品设计\n## 需求\n## 方案\n");
    const MindMapModel absorbed = buildFromMarkdown(QString(), md2);
    QCOMPARE(absorbed.root.text, QStringLiteral("产品设计"));
    QCOMPARE(absorbed.root.line, 0);
    QCOMPARE(absorbed.root.children.size(), 2);
    QCOMPARE(absorbed.root.children.at(0).text, QStringLiteral("需求"));
    QCOMPARE(absorbed.root.children.at(0).level, 2);
    QCOMPARE(absorbed.root.children.at(1).text, QStringLiteral("方案"));
    QCOMPARE(absorbed.nodeCount(), 3);

    // title 与首个 H1 相同（忽略大小写 / 首尾空白）→ 吸收
    const MindMapModel sameTitle = buildFromMarkdown(QStringLiteral("  产品设计  "), md2);
    QCOMPARE(sameTitle.root.text, QStringLiteral("产品设计"));
    QCOMPARE(sameTitle.root.line, 0);
    QCOMPARE(sameTitle.root.children.size(), 2);
    QCOMPARE(sameTitle.nodeCount(), 3);

    // title 与首个 H1 不同 → H1 作为分支
    const MindMapModel differentTitle = buildFromMarkdown(QStringLiteral("另一个标题"), md2);
    QCOMPARE(differentTitle.root.text, QStringLiteral("另一个标题"));
    QCOMPARE(differentTitle.root.line, -1);
    QCOMPARE(differentTitle.root.children.size(), 1);
    QCOMPARE(differentTitle.root.children.at(0).text, QStringLiteral("产品设计"));
    QCOMPARE(differentTitle.root.children.at(0).children.size(), 2);
    QCOMPARE(differentTitle.nodeCount(), 4);

    // buildFromMarkdown 与 buildFromHeadings 结果一致
    const MindMapModel viaHeadings = buildFromHeadings(QStringLiteral("我的项目"), extracted);
    QCOMPARE(viaHeadings.nodeCount(), model.nodeCount());
    QCOMPARE(viaHeadings.root.children.at(0).children.size(), model.root.children.at(0).children.size());
}

void TestMindMap::buildFromHeadingsEdgeCasesAndLimits()
{
    // 空文档 / 无标题
    const MindMapModel emptyModel = buildFromMarkdown(QString(), QStringLiteral("只有正文段落，没有标题。\n\n第二段。\n"));
    QVERIFY(emptyModel.isEmpty());
    QCOMPARE(emptyModel.root.text, QStringLiteral("未命名文档"));
    QCOMPARE(emptyModel.root.line, -1);
    QCOMPARE(emptyModel.nodeCount(), 1);
    QCOMPARE(emptyModel.visibleNodeCount(), 1);
    QCOMPARE(emptyModel.maxDepth(), 0);
    QCOMPARE(emptyModel.root.children.size(), 0);
    QCOMPARE(emptyModel.truncatedNodeCount, 0);

    const MindMapModel titledEmpty = buildFromMarkdown(QStringLiteral("空笔记"), QStringLiteral("正文"));
    QVERIFY(titledEmpty.isEmpty());
    QCOMPARE(titledEmpty.root.text, QStringLiteral("空笔记"));
    QCOMPARE(titledEmpty.root.line, -1);

    // 空标题跳过、非法级别钳制
    QVector<Heading> oddHeadings;
    oddHeadings.append(makeHeading(1, QStringLiteral("   "), 0));
    oddHeadings.append(makeHeading(1, QString(), 1));
    oddHeadings.append(makeHeading(0, QStringLiteral("低级别\t文本"), 2));
    oddHeadings.append(makeHeading(9, QStringLiteral("高级别"), 3));
    const MindMapModel oddModel = buildFromHeadings(QStringLiteral("T"), oddHeadings);
    QCOMPARE(oddModel.sourceHeadingCount, 4);
    QCOMPARE(oddModel.nodeCount(), 3);
    QCOMPARE(oddModel.root.children.size(), 1);
    QCOMPARE(oddModel.root.children.at(0).text, QStringLiteral("低级别 文本"));
    QCOMPARE(oddModel.root.children.at(0).level, 1);
    QCOMPARE(oddModel.root.children.at(0).children.size(), 1);
    QCOMPARE(oddModel.root.children.at(0).children.at(0).text, QStringLiteral("高级别"));
    QCOMPARE(oddModel.root.children.at(0).children.at(0).level, 6);
    QVERIFY(!oddModel.truncated);

    // 节点数上限：含根 2000，超出截断并计数
    QString bigMarkdown = QStringLiteral("# 根\n");
    for (int i = 0; i < 2500; ++i) {
        bigMarkdown += QStringLiteral("## 项 %1\n").arg(i);
    }
    const MindMapModel capped = buildFromMarkdown(QString(), bigMarkdown);
    QVERIFY(capped.truncated);
    QCOMPARE(capped.sourceHeadingCount, 2501);
    QCOMPARE(capped.nodeCount(), 2000);
    QCOMPARE(capped.truncatedNodeCount, 501);
    QCOMPARE(capped.root.children.size(), 1999);
    QCOMPARE(capped.root.text, QStringLiteral("根"));
    QCOMPARE(capped.root.line, 0);

    // 自定义节点上限
    QVector<Heading> tenHeadings;
    for (int i = 0; i < 10; ++i) {
        tenHeadings.append(makeHeading(2, QStringLiteral("分支 %1").arg(i), i + 1));
    }
    MindMapLimits smallLimits;
    smallLimits.maxNodes = 5;
    const MindMapModel small = buildFromHeadings(QStringLiteral("T"), tenHeadings, smallLimits);
    QVERIFY(small.truncated);
    QCOMPARE(small.nodeCount(), 5);
    QCOMPARE(small.root.children.size(), 4);
    QCOMPARE(small.truncatedNodeCount, 6);

    // 深度上限：根深度 0，允许到 maxDepth=2，H3 被跳过
    QVector<Heading> depthHeadings;
    depthHeadings.append(makeHeading(1, QStringLiteral("A"), 1));
    depthHeadings.append(makeHeading(2, QStringLiteral("B"), 2));
    depthHeadings.append(makeHeading(3, QStringLiteral("C"), 3));
    depthHeadings.append(makeHeading(2, QStringLiteral("D"), 4));
    depthHeadings.append(makeHeading(1, QStringLiteral("E"), 5));
    depthHeadings.append(makeHeading(2, QStringLiteral("F"), 6));
    MindMapLimits depthLimits;
    depthLimits.maxDepth = 2;
    const MindMapModel depthModel = buildFromHeadings(QStringLiteral("T"), depthHeadings, depthLimits);
    QVERIFY(depthModel.truncated);
    QCOMPARE(depthModel.truncatedNodeCount, 1);
    QCOMPARE(depthModel.root.children.size(), 2);
    QCOMPARE(depthModel.root.children.at(0).text, QStringLiteral("A"));
    QCOMPARE(depthModel.root.children.at(0).children.size(), 2);
    QCOMPARE(depthModel.root.children.at(0).children.at(0).text, QStringLiteral("B"));
    QCOMPARE(depthModel.root.children.at(0).children.at(1).text, QStringLiteral("D"));
    QCOMPARE(depthModel.root.children.at(1).text, QStringLiteral("E"));
    QCOMPARE(depthModel.root.children.at(1).children.size(), 1);
    QCOMPARE(depthModel.root.children.at(1).children.at(0).text, QStringLiteral("F"));
    QCOMPARE(depthModel.nodeCount(), 6);
}

void TestMindMap::collapseAndExpand()
{
    MindMapModel model = buildFromMarkdown(QStringLiteral("青墨思维导图"), sampleMarkdown());
    QCOMPARE(model.nodeCount(), 16);
    QCOMPARE(model.visibleNodeCount(), 16);
    QVERIFY(!model.isEmpty());

    const MindMapNode* viewSystem = model.findNode(QStringLiteral("n6"));
    QVERIFY(viewSystem != nullptr);
    QCOMPARE(viewSystem->text, QStringLiteral("视图系统"));
    QCOMPARE(viewSystem->children.size(), 2);
    QVERIFY(model.findParent(QStringLiteral("n6")) != nullptr);
    QCOMPARE(model.findParent(QStringLiteral("n6"))->text, QStringLiteral("功能规划"));
    QVERIFY(model.findParent(QStringLiteral("root")) == nullptr);

    // 折叠「视图系统」隐藏其 2 个子节点，但数据仍在模型中
    QVERIFY(model.toggleCollapsed(QStringLiteral("n6")));
    QCOMPARE(model.visibleNodeCount(), 14);
    QCOMPARE(model.findNode(QStringLiteral("n6"))->collapsed, true);
    QVERIFY(model.findNode(QStringLiteral("n7")) != nullptr);
    QVERIFY(model.findNode(QStringLiteral("n8")) != nullptr);
    const QVector<const MindMapNode*> visible = model.visibleNodes();
    QCOMPARE(visible.size(), 14);
    bool sawN7 = false;
    bool sawN8 = false;
    for (const MindMapNode* node : visible) {
        if (node->id == QStringLiteral("n7")) {
            sawN7 = true;
        }
        if (node->id == QStringLiteral("n8")) {
            sawN8 = true;
        }
    }
    QVERIFY(!sawN7);
    QVERIFY(!sawN8);

    // 叶子节点不可折叠
    QVERIFY(!model.setCollapsed(QStringLiteral("n7"), true));
    QVERIFY(!model.toggleCollapsed(QStringLiteral("n7")));
    QVERIFY(!model.setCollapsed(QStringLiteral("does-not-exist"), true));
    QVERIFY(!model.toggleCollapsed(QStringLiteral("does-not-exist")));

    // 折叠技术架构（隐藏 2 个直接子节点）
    QVERIFY(model.setCollapsed(QStringLiteral("n10"), true));
    QCOMPARE(model.visibleNodeCount(), 12);

    model.expandAll();
    QCOMPARE(model.visibleNodeCount(), 16);

    // 全部折叠：折叠全部非根分支，仅保留中心主题 + 一级分支
    model.collapseAll();
    QCOMPARE(model.root.collapsed, false);
    QCOMPARE(model.findNode(QStringLiteral("n1"))->collapsed, true);
    QCOMPARE(model.findNode(QStringLiteral("n5"))->collapsed, true);
    QCOMPARE(model.findNode(QStringLiteral("n10"))->collapsed, true);
    QCOMPARE(model.findNode(QStringLiteral("n13"))->collapsed, true);
    QCOMPARE(model.findNode(QStringLiteral("n7"))->collapsed, false); // 叶子不标记折叠
    QCOMPARE(model.visibleNodeCount(), 5);
    QCOMPARE(model.visibleNodes().size(), 5);

    // 全部折叠（含根）
    model.collapseAll(true);
    QCOMPARE(model.root.collapsed, true);
    QCOMPARE(model.visibleNodeCount(), 1);
    model.expandAll();
    QCOMPARE(model.root.collapsed, false);
    QCOMPARE(model.visibleNodeCount(), 16);
}

void TestMindMap::layoutBasicsNoOverlap()
{
    const MindMapStyle style;
    const MindMapModel model = buildFromMarkdown(QStringLiteral("青墨思维导图"), sampleMarkdown());
    const MindMapLayout layout = layoutMindMap(model, style);

    QCOMPARE(layout.nodes.size(), 16);
    QCOMPARE(layout.nodes.first().id, QStringLiteral("root"));
    QVERIFY(!layout.empty);
    QVERIFY(layout.emptyHintRect.isEmpty());
    QVERIFY(layout.leftBranchCount > 0);
    QVERIFY(layout.rightBranchCount > 0);
    QCOMPARE(layout.leftBranchCount + layout.rightBranchCount, model.root.children.size());
    QVERIFY(layoutHasNoOverlap(layout));
    QVERIFY(layout.size.width() >= style.minCanvasWidth);
    QVERIFY(layout.size.height() >= style.minCanvasHeight);

    // 中心主题居中（左右均有分支时画布以根节点中心对称）
    const MindMapNodeLayout* root = layout.find(QStringLiteral("root"));
    QVERIFY(root != nullptr);
    QCOMPARE(root->depth, 0);
    QCOMPARE(root->side, 0);
    QCOMPARE(root->branchIndex, -1);
    QCOMPARE(root->parentId, QString());
    QVERIFY(root->parentAnchor.isNull());
    QVERIFY(root->childAnchor.isNull());
    QVERIFY(near(root->rect.center().x(), layout.rootCenter.x()));
    QVERIFY(near(root->rect.center().y(), layout.rootCenter.y()));
    QVERIFY(near(layout.rootCenter.x(), layout.size.width() / 2.0));
    QVERIFY(near(layout.rootCenter.y(), layout.size.height() / 2.0));
    QVERIFY(root->hasChildren);
    QVERIFY(!root->badgeRect.isEmpty());

    // 外接矩形等于所有节点矩形并集
    QRectF unionRect;
    for (const MindMapNodeLayout& node : layout.nodes) {
        QVERIFY(node.rect.width() > 0.0);
        QVERIFY(node.rect.height() > 0.0);
        QVERIFY(node.textRect.left() >= node.rect.left() - 0.01);
        QVERIFY(node.textRect.right() <= node.rect.right() + 0.01);
        QVERIFY(node.textRect.top() >= node.rect.top() - 0.01);
        QVERIFY(node.textRect.bottom() <= node.rect.bottom() + 0.01);
        QVERIFY(node.rect.left() >= 0.0);
        QVERIFY(node.rect.top() >= 0.0);
        QVERIFY(node.rect.right() <= layout.size.width() + 0.01);
        QVERIFY(node.rect.bottom() <= layout.size.height() + 0.01);
        unionRect = unionRect.isNull() ? node.rect : unionRect.united(node.rect);
    }
    QVERIFY(near(layout.contentBounds.left(), unionRect.left()));
    QVERIFY(near(layout.contentBounds.right(), unionRect.right()));
    QVERIFY(near(layout.contentBounds.top(), unionRect.top()));
    QVERIFY(near(layout.contentBounds.bottom(), unionRect.bottom()));

    // 左右分布：前缀右侧、后缀左侧，子树继承一级分支序号
    const QStringList branchNames = {
        QStringLiteral("项目背景"), QStringLiteral("功能规划"),
        QStringLiteral("技术架构"), QStringLiteral("质量保障")
    };
    for (int i = 0; i < branchNames.size(); ++i) {
        const QString id = idByText(layout, branchNames.at(i));
        QVERIFY(!id.isEmpty());
        const MindMapNodeLayout* branch = layout.find(id);
        QVERIFY(branch != nullptr);
        QCOMPARE(branch->branchIndex, i);
        QCOMPARE(branch->parentId, QStringLiteral("root"));
        if (i < layout.rightBranchCount) {
            QCOMPARE(branch->side, 1);
        } else {
            QCOMPARE(branch->side, -1);
        }
    }
    const MindMapNodeLayout* viewSystem = layout.find(idByText(layout, QStringLiteral("视图系统")));
    QVERIFY(viewSystem != nullptr);
    QCOMPARE(viewSystem->branchIndex, 1);
    QCOMPARE(viewSystem->side, 1);
    QCOMPARE(viewSystem->depth, 2);

    // 父子间距与连接锚点位于边中点
    for (const MindMapNodeLayout& node : layout.nodes) {
        if (node.parentId.isEmpty()) {
            continue;
        }
        const MindMapNodeLayout* parent = layout.find(node.parentId);
        QVERIFY(parent != nullptr);
        if (!parent->parentId.isEmpty()) {
            QCOMPARE(node.branchIndex, parent->branchIndex);
            QCOMPARE(node.side, parent->side);
        }
        if (node.side > 0) {
            QVERIFY(node.rect.left() >= parent->rect.right() + style.hGap - 0.01);
            QVERIFY(near(node.childAnchor.x(), node.rect.left()));
            QVERIFY(near(node.childAnchor.y(), node.rect.center().y()));
            QVERIFY(near(node.parentAnchor.x(), parent->rect.right()));
            QVERIFY(near(node.parentAnchor.y(), parent->rect.center().y()));
        } else {
            QVERIFY(node.rect.right() <= parent->rect.left() - style.hGap + 0.01);
            QVERIFY(near(node.childAnchor.x(), node.rect.right()));
            QVERIFY(near(node.childAnchor.y(), node.rect.center().y()));
            QVERIFY(near(node.parentAnchor.x(), parent->rect.left()));
            QVERIFY(near(node.parentAnchor.y(), parent->rect.center().y()));
        }
        QVERIFY(parent->rect.adjusted(-0.01, -0.01, 0.01, 0.01).contains(node.parentAnchor));
    }

    // 父子纵向居中：同一父节点的子节点应围绕父节点中心分布
    const MindMapNodeLayout* planning = layout.find(idByText(layout, QStringLiteral("功能规划")));
    QVERIFY(planning != nullptr);
    QVector<const MindMapNodeLayout*> planningChildren;
    for (const MindMapNodeLayout& node : layout.nodes) {
        if (node.parentId == planning->id) {
            planningChildren.append(&node);
        }
    }
    QCOMPARE(planningChildren.size(), 2);
    qreal childTop = planningChildren.first()->rect.top();
    qreal childBottom = planningChildren.last()->rect.bottom();
    // 子节点矩形中心应在父节点上下；父节点中心位于子节点外包纵区间内
    QVERIFY(planning->rect.center().y() >= childTop);
    QVERIFY(planning->rect.center().y() <= childBottom);

    // 徽标位于朝外一侧
    for (const MindMapNodeLayout& node : layout.nodes) {
        if (!node.hasChildren) {
            QVERIFY(node.badgeRect.isEmpty());
            continue;
        }
        QVERIFY(!node.badgeRect.isEmpty());
        if (node.side < 0) {
            QVERIFY(node.badgeRect.center().x() < node.rect.left());
        } else {
            QVERIFY(node.badgeRect.center().x() > node.rect.right());
        }
        QVERIFY(near(node.badgeRect.center().y(), node.rect.center().y()));
        QVERIFY(near(node.badgeRect.width(), style.badgeRadius * 2.0));
    }
}

void TestMindMap::layoutSingleSideAndDeterminism()
{
    const MindMapModel model = buildFromMarkdown(QStringLiteral("青墨思维导图"), sampleMarkdown());
    const MindMapLayout defaultLayout = layoutMindMap(model);
    const MindMapLayout defaultAgain = layoutMindMap(model);

    // 确定性：重复布局结果完全一致
    QCOMPARE(defaultLayout.nodes.size(), defaultAgain.nodes.size());
    QCOMPARE(defaultLayout.size, defaultAgain.size);
    QCOMPARE(defaultLayout.rootCenter, defaultAgain.rootCenter);
    QCOMPARE(defaultLayout.leftBranchCount, defaultAgain.leftBranchCount);
    QCOMPARE(defaultLayout.rightBranchCount, defaultAgain.rightBranchCount);
    for (int i = 0; i < defaultLayout.nodes.size(); ++i) {
        const MindMapNodeLayout& a = defaultLayout.nodes.at(i);
        const MindMapNodeLayout& b = defaultAgain.nodes.at(i);
        QCOMPARE(a.id, b.id);
        QCOMPARE(a.rect, b.rect);
        QCOMPARE(a.textRect, b.textRect);
        QCOMPARE(a.badgeRect, b.badgeRect);
        QCOMPARE(a.parentAnchor, b.parentAnchor);
        QCOMPARE(a.childAnchor, b.childAnchor);
        QCOMPARE(a.lines, b.lines);
        QCOMPARE(a.elided, b.elided);
        QCOMPARE(a.branchIndex, b.branchIndex);
        QCOMPARE(a.side, b.side);
    }

    // 单侧右向逻辑图
    MindMapStyle rightStyle;
    rightStyle.direction = MindMapDirection::RightSide;
    const MindMapLayout rightLayout = layoutMindMap(model, rightStyle);
    const MindMapLayout rightAgain = layoutMindMap(model, rightStyle);
    QCOMPARE(rightLayout.leftBranchCount, 0);
    QCOMPARE(rightLayout.rightBranchCount, model.root.children.size());
    QCOMPARE(rightLayout.nodes.size(), 16);
    QVERIFY(layoutHasNoOverlap(rightLayout));
    QVERIFY(rightLayout.size.width() >= rightStyle.minCanvasWidth);
    for (const MindMapNodeLayout& node : rightLayout.nodes) {
        if (!node.parentId.isEmpty()) {
            QCOMPARE(node.side, 1);
        }
        QVERIFY(node.rect.left() >= 0.0);
        QVERIFY(node.rect.right() <= rightLayout.size.width() + 0.01);
    }
    const MindMapNodeLayout* rightRoot = rightLayout.find(QStringLiteral("root"));
    QVERIFY(rightRoot != nullptr);
    // 单侧模式根节点靠左留边距，不强行水平居中
    QVERIFY(near(rightRoot->rect.left(), rightStyle.margin, 0.01));
    QVERIFY(near(rightRoot->rect.center().y(), rightLayout.size.height() / 2.0));
    QVERIFY(rightRoot->rect.center().x() < rightLayout.size.width() / 2.0);
    for (int i = 0; i < rightLayout.nodes.size(); ++i) {
        QCOMPARE(rightLayout.nodes.at(i).rect, rightAgain.nodes.at(i).rect);
        QCOMPARE(rightLayout.nodes.at(i).parentAnchor, rightAgain.nodes.at(i).parentAnchor);
        QCOMPARE(rightLayout.nodes.at(i).childAnchor, rightAgain.nodes.at(i).childAnchor);
    }
}

void TestMindMap::layoutFoldCompact()
{
    MindMapModel model = buildFromMarkdown(QStringLiteral("青墨思维导图"), sampleMarkdown());
    const MindMapLayout fullLayout = layoutMindMap(model);

    const QString planningId = idByText(fullLayout, QStringLiteral("功能规划"));
    QVERIFY(!planningId.isEmpty());
    QVERIFY(model.setCollapsed(planningId, true));
    const MindMapLayout foldedLayout = layoutMindMap(model);
    QCOMPARE(foldedLayout.nodes.size(), 12); // 16 - 4 个后代
    QVERIFY(foldedLayout.size.height() < fullLayout.size.height());
    QVERIFY(layoutHasNoOverlap(foldedLayout));
    QVERIFY(foldedLayout.find(QStringLiteral("n8")) == nullptr);
    QVERIFY(foldedLayout.find(QStringLiteral("n9")) == nullptr);
    const MindMapNodeLayout* foldedNode = foldedLayout.find(planningId);
    QVERIFY(foldedNode != nullptr);
    QCOMPARE(foldedNode->collapsed, true);
    QVERIFY(foldedNode->hasChildren);
    QCOMPARE(foldedNode->hiddenChildCount, 2);
    QVERIFY(!foldedNode->badgeRect.isEmpty());
    // 模型仍保留被折叠的后代
    QVERIFY(model.findNode(QStringLiteral("n9")) != nullptr);

    model.expandAll();
    const MindMapLayout expandedLayout = layoutMindMap(model);
    QCOMPARE(expandedLayout.nodes.size(), 16);
    QVERIFY(expandedLayout.size.height() > foldedLayout.size.height());
    const MindMapNodeLayout* expandedNode = expandedLayout.find(planningId);
    QVERIFY(expandedNode != nullptr);
    QCOMPARE(expandedNode->collapsed, false);
    QCOMPARE(expandedNode->hiddenChildCount, 0);
    QVERIFY(!expandedNode->badgeRect.isEmpty());

    // 全部折叠后画布显著更紧凑
    model.collapseAll();
    const MindMapLayout collapsedLayout = layoutMindMap(model);
    QCOMPARE(collapsedLayout.nodes.size(), 5);
    QVERIFY(collapsedLayout.size.height() < fullLayout.size.height());
    QVERIFY(layoutHasNoOverlap(collapsedLayout));

    // 根节点折叠：只显示根节点，徽标显示隐藏分支数，不显示空态
    model.expandAll();
    QVERIFY(model.setCollapsed(QStringLiteral("root"), true));
    const MindMapLayout rootFolded = layoutMindMap(model);
    QCOMPARE(rootFolded.nodes.size(), 1);
    QVERIFY(!rootFolded.empty);
    QVERIFY(rootFolded.emptyHintRect.isEmpty());
    const MindMapNodeLayout& rootNode = rootFolded.nodes.first();
    QCOMPARE(rootNode.id, QStringLiteral("root"));
    QVERIFY(rootNode.collapsed);
    QVERIFY(rootNode.hasChildren);
    QCOMPARE(rootNode.hiddenChildCount, 4);
    QVERIFY(!rootNode.badgeRect.isEmpty());
    QVERIFY(rootNode.badgeRect.center().x() > rootNode.rect.right());
    QVERIFY(near(rootNode.rect.center().x(), rootFolded.size.width() / 2.0));
    QVERIFY(near(rootNode.rect.center().y(), rootFolded.size.height() / 2.0));
}

void TestMindMap::layoutLongTextWrap()
{
    const MindMapStyle style;
    const QString longChinese = QStringLiteral("超长中文标题测试内容用于验证折行与省略号").repeated(5);
    const QString longAscii(120, QLatin1Char('W'));
    const QString shortText = QStringLiteral("短标题");
    QVector<Heading> headings;
    headings.append(makeHeading(2, longChinese, 1));
    headings.append(makeHeading(2, shortText, 2));
    headings.append(makeHeading(2, longAscii, 3));
    const MindMapModel model = buildFromHeadings(QStringLiteral("T"), headings);
    const MindMapLayout layout = layoutMindMap(model, style);

    const MindMapNodeLayout* cnNode = layout.find(idByText(layout, longChinese));
    const MindMapNodeLayout* shortNode = layout.find(idByText(layout, shortText));
    const MindMapNodeLayout* asciiNode = layout.find(idByText(layout, longAscii));
    QVERIFY(cnNode != nullptr);
    QVERIFY(shortNode != nullptr);
    QVERIFY(asciiNode != nullptr);

    // 中文长标题：宽度不超上限、最多 2 行、带省略标记、文本全文保留
    QVERIFY(cnNode->rect.width() <= style.nodeMaxWidth + 0.01);
    QVERIFY(cnNode->rect.width() >= style.nodeMinWidth);
    QCOMPARE(cnNode->lines.size(), 2);
    QVERIFY(cnNode->elided);
    QVERIFY(cnNode->lines.last().contains(QChar(0x2026)));
    QCOMPARE(cnNode->text, longChinese);
    QVERIFY(cnNode->rect.height() > shortNode->rect.height());
    QVERIFY(cnNode->rect.height() >= style.nodeMinHeight);

    // 短标题单行且高度更小
    QCOMPARE(shortNode->lines.size(), 1);
    QVERIFY(!shortNode->elided);
    QVERIFY(shortNode->rect.width() >= style.nodeMinWidth - 0.01);
    QVERIFY(shortNode->rect.width() < style.nodeMaxWidth);
    QVERIFY(shortNode->rect.height() >= style.nodeMinHeight - 0.01);

    // 超长英文词按字符硬切并省略
    QCOMPARE(asciiNode->lines.size(), 2);
    QVERIFY(asciiNode->elided);
    QVERIFY(asciiNode->rect.width() <= style.nodeMaxWidth + 0.01);
    const QFontMetricsF metrics(mindMapNodeFont(style, 2));
    const qreal textMaxWidth = style.nodeMaxWidth - 2.0 * style.nodePadX;
    for (const QString& line : asciiNode->lines) {
        QVERIFY(metrics.horizontalAdvance(line) <= textMaxWidth + 0.05);
    }
    for (const QString& line : cnNode->lines) {
        QVERIFY(metrics.horizontalAdvance(line) <= textMaxWidth + 0.05);
    }

    // 超长 1000 字符标题同样受保护
    const QString hugeText = QString(QChar(0x6D4B)).repeated(1000);
    QVector<Heading> hugeHeadings;
    hugeHeadings.append(makeHeading(3, hugeText, 1));
    const MindMapModel hugeModel = buildFromHeadings(QStringLiteral("T"), hugeHeadings);
    const MindMapLayout hugeLayout = layoutMindMap(hugeModel, style);
    const MindMapNodeLayout* hugeNode = hugeLayout.find(QStringLiteral("n1"));
    QVERIFY(hugeNode != nullptr);
    QCOMPARE(hugeNode->lines.size(), 2);
    QVERIFY(hugeNode->elided);
    QVERIFY(hugeNode->rect.width() <= style.nodeMaxWidth + 0.01);
    QCOMPARE(hugeNode->text.size(), 1000);

    // 根节点长标题同样折行受控
    const QString longRootTitle = QStringLiteral("根标题很长需要验证胶囊折行与宽度上限").repeated(4);
    const MindMapModel rootModel = buildFromHeadings(longRootTitle, QVector<Heading>());
    const MindMapLayout rootLayout = layoutMindMap(rootModel, style);
    QVERIFY(rootLayout.empty);
    const MindMapNodeLayout& root = rootLayout.nodes.first();
    QVERIFY(root.rect.width() <= style.rootMaxWidth + 0.01);
    QVERIFY(root.lines.size() >= 1);
    QVERIFY(root.lines.size() <= style.maxRootTextLines);
    QVERIFY(root.elided);
    QVERIFY(root.rect.height() >= style.rootMinHeight - 0.01);
    QVERIFY(!rootLayout.emptyHintRect.isEmpty());
    QVERIFY(rootLayout.emptyHintRect.top() > root.rect.bottom());
    QVERIFY(rootLayout.emptyHintRect.bottom() <= rootLayout.size.height());
}

void TestMindMap::layoutPerformanceLargeDocument()
{
    QString markdown = QStringLiteral("# 大型文档\n");
    for (int chapter = 0; chapter < 10; ++chapter) {
        markdown += QStringLiteral("## 第%1章\n").arg(chapter);
        for (int section = 0; section < 9; ++section) {
            markdown += QStringLiteral("### 小节 %1-%2\n").arg(chapter).arg(section);
            for (int point = 0; point < 10; ++point) {
                markdown += QStringLiteral("#### 要点 %1-%2-%3\n").arg(chapter).arg(section).arg(point);
            }
        }
    }
    QElapsedTimer timer;
    timer.start();
    const MindMapModel model = buildFromMarkdown(QString(), markdown);
    const qint64 buildMs = timer.elapsed();
    QVERIFY(!model.truncated);
    QCOMPARE(model.nodeCount(), 1001);
    timer.restart();
    const MindMapLayout layout = layoutMindMap(model);
    const qint64 layoutMs = timer.elapsed();
    qInfo() << "1001-node mindmap build ms:" << buildMs << "layout ms:" << layoutMs;
    QCOMPARE(layout.nodes.size(), 1001);
    QVERIFY(layoutMs < 5000);
    QVERIFY(layout.size.width() > 0.0);
    QVERIFY(layout.size.height() > 0.0);
    QVERIFY(layoutHasNoOverlap(layout));
}

void TestMindMap::themeColorsContrast()
{
    const QList<ThemeInfo> themes = availableThemes();
    QVERIFY(!themes.isEmpty());
    bool sawLight = false;
    bool sawDark = false;
    for (const ThemeInfo& info : themes) {
        const Theme theme = makeThemeById(info.id);
        const MindMapColors colors = mindMapColorsForTheme(theme);
        QVERIFY2(colors.branches.size() >= 6, qPrintable(info.id));
        QVERIFY2(colors.branchColor(-1) == colors.branchColor(colors.branches.size() - 1), qPrintable(info.id));
        QVERIFY2(colors.branchColor(0) == colors.branches.at(0), qPrintable(info.id));
        if (colors.dark) {
            sawDark = true;
        } else {
            sawLight = true;
        }
        const auto checkContrast = [&](const QColor& fg, const QColor& bg, const char* what) {
            const qreal ratio = contrastRatio(fg, bg);
            QVERIFY2(ratio >= 4.49,
                     qPrintable(QStringLiteral("主题 %1 %2 对比度不足：%3")
                                    .arg(info.id, QString::fromLatin1(what))
                                    .arg(ratio)));
        };
        checkContrast(colors.text, colors.cardBg, "text/cardBg");
        checkContrast(colors.muted, colors.canvasBg, "muted/canvasBg");
        checkContrast(colors.hintTitle, colors.cardBg, "hintTitle/cardBg");
        checkContrast(colors.hintSub, colors.cardBg, "hintSub/cardBg");
        checkContrast(colors.rootText, colors.rootFill, "rootText/rootFill");
        for (int branch = 0; branch < 8; ++branch) {
            checkContrast(colors.badgeText(branch), colors.branchColor(branch), "badgeText/branchColor");
            for (int depth : {1, 2, 3, 6}) {
                checkContrast(colors.branchText(branch, depth),
                              colors.branchFill(branch, depth),
                              "branchText/branchFill");
                QVERIFY(colors.branchFill(branch, depth).alpha() == 255);
                QVERIFY(colors.branchBorder(branch, depth).alpha() == 255);
            }
        }
    }
    QVERIFY(sawLight);
    QVERIFY(sawDark);

    // 亮 / 暗主题 token 应明显不同
    const MindMapColors lightColors = mindMapColorsForTheme(makeTheme(ThemeKind::Light));
    const MindMapColors darkColors = mindMapColorsForTheme(makeTheme(ThemeKind::Dark));
    QVERIFY(!lightColors.dark);
    QVERIFY(darkColors.dark);
    QVERIFY(lightColors.canvasBg != darkColors.canvasBg);
    QVERIFY(lightColors.cardBg != darkColors.cardBg);
    QVERIFY(lightColors.branches.at(0) != darkColors.branches.at(0));
}

void TestMindMap::viewDocumentPaintAndTheme()
{
    MindMapView view;
    QCOMPARE(view.objectName(), QStringLiteral("MindMapView"));
    QVERIFY(!view.accessibleName().isEmpty());
    QVERIFY(!view.accessibleDescription().isEmpty());
    QVERIFY(!view.toolTip().isEmpty());
    QVERIFY(view.isEmpty()); // 默认空模型
    QCOMPARE(view.model().root.text, QStringLiteral("未命名文档"));

    view.resize(900, 600);
    view.setDocument(QStringLiteral("青墨思维导图"), sampleMarkdown());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCoreApplication::processEvents();

    QVERIFY(!view.isEmpty());
    QCOMPARE(view.documentTitle(), QStringLiteral("青墨思维导图"));
    QCOMPARE(view.model().nodeCount(), 16);
    QCOMPARE(view.visibleNodeCount(), 16);
    QCOMPARE(view.layout().nodes.size(), 16);
    QCOMPARE(view.selectedNodeId(), QString());
    QVERIFY(view.isFitMode());
    QVERIFY(view.zoomFactor() >= MindMapView::kMinZoom);
    QVERIFY(view.zoomFactor() <= MindMapView::kMaxZoom);
    QVERIFY(view.nodeLayout(QStringLiteral("root")) != nullptr);
    QVERIFY(view.nodeLayout(QStringLiteral("nope")) == nullptr);
    QVERIFY(!view.nodeViewportRect(QStringLiteral("root")).isEmpty());
    QVERIFY(view.nodeViewportRect(QStringLiteral("nope")).isEmpty());
    QVERIFY(!view.badgeViewportRect(QStringLiteral("n2")).isEmpty());
    QVERIFY(view.badgeViewportRect(QStringLiteral("n9")).isEmpty()); // 叶子无徽标

    // 坐标变换可逆
    const QPointF canvasPoint(123.5, 77.25);
    const QPointF back = view.mapFromViewport(view.mapToViewport(canvasPoint));
    QVERIFY(near(back.x(), canvasPoint.x(), 1e-6));
    QVERIFY(near(back.y(), canvasPoint.y(), 1e-6));

    // 绘制输出非空且包含多种颜色（背景、卡片、分支色等）
    const QPixmap lightPixmap = view.grab();
    QVERIFY(!lightPixmap.isNull());
    QCOMPARE(lightPixmap.width(), view.width());
    QCOMPARE(lightPixmap.height(), view.height());
    const QImage lightImage = lightPixmap.toImage();
    QSet<QRgb> sampledColors;
    for (int y = 0; y < lightImage.height(); y += 13) {
        for (int x = 0; x < lightImage.width(); x += 13) {
            sampledColors.insert(lightImage.pixel(x, y));
        }
    }
    QVERIFY(sampledColors.size() > 6);

    // 主题切换：亮 → 暗，配色与输出变化
    const MindMapColors lightColors = view.colors();
    view.setTheme(makeTheme(ThemeKind::Dark));
    QVERIFY(view.theme().dark);
    const MindMapColors darkColors = view.colors();
    QVERIFY(darkColors.dark);
    QVERIFY(darkColors.canvasBg != lightColors.canvasBg);
    QCoreApplication::processEvents();
    const QImage darkImage = view.grab().toImage();
    QVERIFY(!darkImage.isNull());
    QVERIFY(darkImage.pixelColor(12, 12) != lightImage.pixelColor(12, 12));

    // setHeadings 直接构建
    QVector<Heading> customHeadings;
    customHeadings.append(makeHeading(2, QStringLiteral("第一节"), 2));
    customHeadings.append(makeHeading(2, QStringLiteral("第二节"), 4));
    view.setHeadings(QStringLiteral("手工标题"), customHeadings);
    QVERIFY(view.markdownText().isEmpty());
    QCOMPARE(view.model().root.text, QStringLiteral("手工标题"));
    QCOMPARE(view.model().nodeCount(), 3);
    QCOMPARE(view.model().root.children.size(), 2);

    // setDocumentTitle 重建并吸收匹配的 H1
    view.setDocument(QStringLiteral("旧标题"), sampleMarkdown());
    QCOMPARE(view.model().nodeCount(), 17); // 根 + 16 个标题（首个 H1 成为分支）
    view.setDocumentTitle(QStringLiteral("青墨思维导图"));
    QCOMPARE(view.model().root.text, QStringLiteral("青墨思维导图"));
    QCOMPARE(view.model().nodeCount(), 16); // 首 H1 被吸收
    QVERIFY(view.layout().nodes.size() == 16);

    // setStyle / setLimits
    MindMapStyle rightStyle;
    rightStyle.direction = MindMapDirection::RightSide;
    view.setStyle(rightStyle);
    QCOMPARE(view.layout().leftBranchCount, 0);
    QCOMPARE(view.layout().rightBranchCount, 4);
    MindMapLimits limits;
    limits.maxNodes = 5;
    view.setLimits(limits);
    QCOMPARE(view.model().nodeCount(), 5);
    QVERIFY(view.model().truncated);
}

void TestMindMap::viewZoomAnchorAndPan()
{
    MindMapView view;
    view.resize(800, 600);
    view.setDocument(QStringLiteral("青墨思维导图"), sampleMarkdown());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCoreApplication::processEvents();

    view.fitToWindow();
    QVERIFY(view.isFitMode());
    const qreal fitZoom = view.zoomFactor();
    QVERIFY(fitZoom >= MindMapView::kMinZoom && fitZoom <= MindMapView::kMaxZoom);
    const QPointF layoutCenter(view.layout().size.width() / 2.0, view.layout().size.height() / 2.0);
    const QPointF centerViewport = view.mapToViewport(layoutCenter);
    QVERIFY(near(centerViewport.x(), view.width() / 2.0, 1.0));
    QVERIFY(near(centerViewport.y(), view.height() / 2.0, 1.0));

    // 放大 / 缩小 / 100% / 范围钳制
    view.zoomIn();
    QVERIFY(view.zoomFactor() > fitZoom);
    QVERIFY(!view.isFitMode());
    view.zoomReset();
    QVERIFY(near(view.zoomFactor(), 1.0));
    const QPointF resetCenter = view.mapToViewport(layoutCenter);
    QVERIFY(near(resetCenter.x(), view.width() / 2.0, 1.0));
    QVERIFY(near(resetCenter.y(), view.height() / 2.0, 1.0));
    for (int i = 0; i < 40; ++i) {
        view.zoomOut();
    }
    QVERIFY(near(view.zoomFactor(), MindMapView::kMinZoom));
    for (int i = 0; i < 60; ++i) {
        view.zoomIn();
    }
    QVERIFY(near(view.zoomFactor(), MindMapView::kMaxZoom));

    // 滚轮以光标为锚缩放
    view.fitToWindow();
    QCoreApplication::processEvents();
    const QPointF wheelPos(420.25, 310.5);
    const QPointF beforeCanvas = view.mapFromViewport(wheelPos);
    const qreal beforeZoom = view.zoomFactor();
    sendWheel(&view, wheelPos, 120);
    QVERIFY(view.zoomFactor() > beforeZoom);
    QVERIFY(!view.isFitMode());
    const QPointF afterCanvas = view.mapFromViewport(wheelPos);
    QVERIFY(near(afterCanvas.x(), beforeCanvas.x(), 1e-6));
    QVERIFY(near(afterCanvas.y(), beforeCanvas.y(), 1e-6));
    const qreal zoomAfterUp = view.zoomFactor();
    sendWheel(&view, wheelPos, -120);
    QVERIFY(view.zoomFactor() < zoomAfterUp);
    const QPointF afterDownCanvas = view.mapFromViewport(wheelPos);
    QVERIFY(near(afterDownCanvas.x(), beforeCanvas.x(), 1e-6));
    QVERIFY(near(afterDownCanvas.y(), beforeCanvas.y(), 1e-6));

    // 空白处左键拖拽平移
    view.fitToWindow();
    QCoreApplication::processEvents();
    const QPointF blankPos(5.0, 5.0);
    QVERIFY(!view.nodeViewportRect(QStringLiteral("root")).contains(blankPos));
    const QPointF canvasBefore = view.mapToViewport(QPointF(10.0, 10.0));
    const QPointF offsetBefore = view.panOffset();
    dragMouse(&view, blankPos, blankPos + QPointF(50.0, 30.0), Qt::LeftButton);
    QVERIFY(!view.isFitMode());
    const QPointF offsetAfter = view.panOffset();
    QVERIFY(near(offsetAfter.x() - offsetBefore.x(), 50.0, 0.01));
    QVERIFY(near(offsetAfter.y() - offsetBefore.y(), 30.0, 0.01));
    const QPointF canvasAfter = view.mapToViewport(QPointF(10.0, 10.0));
    QVERIFY(near(canvasAfter.x() - canvasBefore.x(), 50.0, 0.01));
    QVERIFY(near(canvasAfter.y() - canvasBefore.y(), 30.0, 0.01));

    // 中键在节点上拖拽也平移且不改变选中
    view.fitToWindow();
    QCoreApplication::processEvents();
    const QPointF rootCenter = view.nodeViewportRect(QStringLiteral("root")).center();
    const QPointF midOffsetBefore = view.panOffset();
    const QString selectionBefore = view.selectedNodeId();
    dragMouse(&view, rootCenter, rootCenter + QPointF(-30.0, 20.0), Qt::MiddleButton);
    QVERIFY(near(view.panOffset().x() - midOffsetBefore.x(), -30.0, 0.01));
    QVERIFY(near(view.panOffset().y() - midOffsetBefore.y(), 20.0, 0.01));
    QCOMPARE(view.selectedNodeId(), selectionBefore);

    // panBy
    const QPointF beforePanBy = view.panOffset();
    view.panBy(QPointF(12.0, -8.0));
    QVERIFY(near(view.panOffset().x() - beforePanBy.x(), 12.0));
    QVERIFY(near(view.panOffset().y() - beforePanBy.y(), -8.0));
}

void TestMindMap::viewSelectionAndActivation()
{
    const QString markdown = QStringLiteral(
        "# 标题根\n"
        "## 部署\n"
        "### 步骤\n"
        "## 测试\n");
    MindMapView view;
    view.resize(900, 600);
    view.setDocument(QStringLiteral("标题根"), markdown);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCoreApplication::processEvents();
    view.fitToWindow();
    QCoreApplication::processEvents();

    QCOMPARE(view.model().nodeCount(), 4);
    QCOMPARE(view.nodeLayout(QStringLiteral("n1"))->text, QStringLiteral("部署"));
    QCOMPARE(view.nodeLayout(QStringLiteral("n1"))->line, 1);
    QCOMPARE(view.nodeLayout(QStringLiteral("n3"))->text, QStringLiteral("测试"));
    QCOMPARE(view.nodeLayout(QStringLiteral("n3"))->line, 3);
    QCOMPARE(view.nodeLayout(QStringLiteral("root"))->line, 0);

    QSignalSpy headingSpy(&view, SIGNAL(headingActivated(int)));
    QSignalSpy openSpy(&view, SIGNAL(openLineRequested(int)));
    QSignalSpy selectionSpy(&view, SIGNAL(selectionChanged(QString)));
    QVERIFY(headingSpy.isValid());
    QVERIFY(openSpy.isValid());
    QVERIFY(selectionSpy.isValid());

    // 单击选中，不跳转
    const QPointF deployPoint = view.nodeViewportRect(QStringLiteral("n1")).center();
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, deployPoint.toPoint());
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n1"));
    QVERIFY(!selectionSpy.isEmpty());
    QCOMPARE(headingSpy.count(), 0);
    QCOMPARE(openSpy.count(), 0);

    // 双击节点跳转对应行号
    QTest::mouseDClick(&view, Qt::LeftButton, Qt::NoModifier, deployPoint.toPoint());
    QCOMPARE(headingSpy.count(), 1);
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(headingSpy.at(0).at(0).toInt(), 1);
    QCOMPARE(openSpy.at(0).at(0).toInt(), 1);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n1"));

    // 选中后按 Enter 跳转
    view.selectNode(QStringLiteral("n3"));
    QTest::keyClick(&view, Qt::Key_Return);
    QCOMPARE(headingSpy.count(), 2);
    QCOMPARE(openSpy.count(), 2);
    QCOMPARE(headingSpy.at(1).at(0).toInt(), 3);

    // activateNode 接口
    QVERIFY(view.activateNode(QStringLiteral("n2")));
    QCOMPARE(headingSpy.count(), 3);
    QCOMPARE(headingSpy.at(2).at(0).toInt(), 2);
    QVERIFY(!view.activateNode(QStringLiteral("missing")));

    // 点击空白清除选中
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, QPoint(5, 5));
    QVERIFY(view.selectedNodeId().isEmpty());

    // 合成根（无对应行）双击不发出跳转信号
    view.setDocument(QStringLiteral("外部标题"), QStringLiteral("## 只有二级\n"));
    QCoreApplication::processEvents();
    view.fitToWindow();
    QCoreApplication::processEvents();
    headingSpy.clear();
    openSpy.clear();
    const MindMapNodeLayout* root = view.nodeLayout(QStringLiteral("root"));
    QVERIFY(root != nullptr);
    QCOMPARE(root->line, -1);
    QTest::mouseDClick(&view, Qt::LeftButton, Qt::NoModifier,
                       view.nodeViewportRect(QStringLiteral("root")).center().toPoint());
    QCOMPARE(headingSpy.count(), 0);
    QCOMPARE(openSpy.count(), 0);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("root"));
}

void TestMindMap::viewCollapseBadgeAndKeyboard()
{
    const QString markdown = QStringLiteral(
        "# 根\n"
        "## 章节\n"
        "### 小节一\n"
        "### 小节二\n"
        "### 小节三\n");
    MindMapView view;
    view.resize(900, 600);
    view.setDocument(QStringLiteral("根"), markdown);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCoreApplication::processEvents();
    view.fitToWindow();
    QCoreApplication::processEvents();

    QCOMPARE(view.visibleNodeCount(), 5);
    const MindMapNodeLayout* chapter = view.nodeLayout(QStringLiteral("n1"));
    QVERIFY(chapter != nullptr);
    QCOMPARE(chapter->text, QStringLiteral("章节"));
    QVERIFY(chapter->hasChildren);
    QCOMPARE(chapter->hiddenChildCount, 0);
    QVERIFY(!view.nodeViewportRect(QStringLiteral("n2")).isEmpty());

    // 点击折叠圆标：子节点隐藏，徽标显示 +3
    QPointF badgePoint = view.badgeViewportRect(QStringLiteral("n1")).center();
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, badgePoint.toPoint());
    QCOMPARE(view.model().findNode(QStringLiteral("n1"))->collapsed, true);
    QCOMPARE(view.visibleNodeCount(), 2);
    QVERIFY(view.nodeLayout(QStringLiteral("n2")) == nullptr);
    QVERIFY(view.nodeLayout(QStringLiteral("n3")) == nullptr);
    QVERIFY(view.nodeViewportRect(QStringLiteral("n2")).isEmpty());
    chapter = view.nodeLayout(QStringLiteral("n1"));
    QVERIFY(chapter != nullptr);
    QVERIFY(chapter->collapsed);
    QCOMPARE(chapter->hiddenChildCount, 3);
    QVERIFY(!chapter->badgeRect.isEmpty());
    QVERIFY(!view.grab().isNull());

    // 再次点击徽标展开子节点
    badgePoint = view.badgeViewportRect(QStringLiteral("n1")).center();
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, badgePoint.toPoint());
    QCOMPARE(view.model().findNode(QStringLiteral("n1"))->collapsed, false);
    QCOMPARE(view.visibleNodeCount(), 5);
    QVERIFY(view.nodeLayout(QStringLiteral("n2")) != nullptr);
    QVERIFY(view.nodeLayout(QStringLiteral("n3")) != nullptr);
    QVERIFY(view.nodeLayout(QStringLiteral("n4")) != nullptr);

    // 点击节点选中后空格折叠 / 展开
    const QPointF chapterPoint = view.nodeViewportRect(QStringLiteral("n1")).center();
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, chapterPoint.toPoint());
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n1"));
    QTest::keyClick(&view, Qt::Key_Space);
    QCOMPARE(view.model().findNode(QStringLiteral("n1"))->collapsed, true);
    QCOMPARE(view.visibleNodeCount(), 2);
    QTest::keyClick(&view, Qt::Key_Space);
    QCOMPARE(view.model().findNode(QStringLiteral("n1"))->collapsed, false);
    QCOMPARE(view.visibleNodeCount(), 5);

    // 叶子节点空格不改变折叠，也不崩溃
    view.selectNode(QStringLiteral("n2"));
    QTest::keyClick(&view, Qt::Key_Space);
    QCOMPARE(view.visibleNodeCount(), 5);

    // 全部折叠 / 全部展开 API
    view.collapseAll();
    QCOMPARE(view.visibleNodeCount(), 2);
    QCOMPARE(view.model().root.collapsed, false);
    QCOMPARE(view.model().findNode(QStringLiteral("n1"))->collapsed, true);
    view.expandAll();
    QCOMPARE(view.visibleNodeCount(), 5);

    // 选中被折叠隐藏的后代时清除选中
    view.selectNode(QStringLiteral("n2"));
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n2"));
    QSignalSpy selectionSpy(&view, SIGNAL(selectionChanged(QString)));
    badgePoint = view.badgeViewportRect(QStringLiteral("n1")).center();
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, badgePoint.toPoint());
    QCOMPARE(view.model().findNode(QStringLiteral("n1"))->collapsed, true);
    QVERIFY(view.selectedNodeId().isEmpty());
    QVERIFY(!selectionSpy.isEmpty());
    view.expandAll();

    // 方向键导航：右进子、左回父、上下按可见前序移动
    view.clearSelection();
    view.selectNode(QStringLiteral("root"));
    QTest::keyClick(&view, Qt::Key_Right);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n1"));
    QTest::keyClick(&view, Qt::Key_Right);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n2"));
    QTest::keyClick(&view, Qt::Key_Left);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n1"));
    QTest::keyClick(&view, Qt::Key_Down);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n2"));
    QTest::keyClick(&view, Qt::Key_Up);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("n1"));
    QTest::keyClick(&view, Qt::Key_Left);
    QCOMPARE(view.selectedNodeId(), QStringLiteral("root"));
}

void TestMindMap::viewSearchAndLocate()
{
    const QString markdown = QStringLiteral(
        "# 文档\n"
        "## 快速部署\n"
        "### 部署步骤\n"
        "## 测试计划\n"
        "### API 测试\n");
    MindMapView view;
    view.resize(900, 600);
    view.setDocument(QStringLiteral("文档"), markdown);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCoreApplication::processEvents();
    view.fitToWindow();
    QCoreApplication::processEvents();

    QCOMPARE(view.model().nodeCount(), 5);
    QSignalSpy searchSpy(&view, SIGNAL(searchChanged(QString, int)));
    QVERIFY(searchSpy.isValid());

    view.setSearchText(QStringLiteral("部署"));
    QVERIFY(view.isSearchActive());
    QCOMPARE(view.searchMatchCount(), 2);
    QCOMPARE(searchSpy.count(), 1);
    QCOMPARE(searchSpy.at(0).at(0).toString(), QStringLiteral("部署"));
    QCOMPARE(searchSpy.at(0).at(1).toInt(), 2);
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n1"));
    // 首个匹配被定位到视口中心
    const QPointF focusedCenter = view.mapToViewport(view.nodeLayout(QStringLiteral("n1"))->rect.center());
    QVERIFY(near(focusedCenter.x(), view.width() / 2.0, 1.0));
    QVERIFY(near(focusedCenter.y(), view.height() / 2.0, 1.0));

    // 回车 / focusNext 循环切换下一个匹配
    QCOMPARE(view.focusNextSearchMatch(), 1);
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n2"));
    const QPointF secondCenter = view.mapToViewport(view.nodeLayout(QStringLiteral("n2"))->rect.center());
    QVERIFY(near(secondCenter.x(), view.width() / 2.0, 1.0));
    QVERIFY(near(secondCenter.y(), view.height() / 2.0, 1.0));
    QCOMPARE(view.focusNextSearchMatch(), 0);
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n1"));

    // 大小写不敏感
    view.setSearchText(QStringLiteral("api"));
    QCOMPARE(view.searchMatchCount(), 1);
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n4"));
    view.setSearchText(QStringLiteral("API 测试"));
    QCOMPARE(view.searchMatchCount(), 1);
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n4"));

    // 无匹配与清空
    view.setSearchText(QStringLiteral("不存在的关键字xyz"));
    QVERIFY(view.isSearchActive());
    QCOMPARE(view.searchMatchCount(), 0);
    QVERIFY(view.focusedSearchNodeId().isEmpty());
    QCOMPARE(view.focusNextSearchMatch(), -1);
    view.setSearchText(QStringLiteral("   "));
    QVERIFY(!view.isSearchActive());
    QCOMPARE(view.searchMatchCount(), 0);
    QVERIFY(view.focusedSearchNodeId().isEmpty());
    view.setSearchText(QString());
    QVERIFY(!view.isSearchActive());
    QCOMPARE(view.searchMatchCount(), 0);
    QVERIFY(!view.grab().isNull());

    // 折叠会隐藏当前匹配：回退到剩余可见匹配
    view.setSearchText(QStringLiteral("部署"));
    QCOMPARE(view.searchMatchCount(), 2);
    view.focusNextSearchMatch();
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n2"));
    view.toggleNodeCollapsed(QStringLiteral("n1"));
    QVERIFY(view.model().findNode(QStringLiteral("n1"))->collapsed);
    QCOMPARE(view.searchMatchCount(), 1);
    QCOMPARE(view.focusedSearchNodeId(), QStringLiteral("n1"));
    view.expandAll();
    QCOMPARE(view.searchMatchCount(), 2);
    view.setSearchText(QString());
}

void TestMindMap::viewExportPng()
{
    MindMapView view;
    view.resize(900, 600);
    view.setDocument(QStringLiteral("青墨思维导图"), sampleMarkdown());
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QCoreApplication::processEvents();

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString opaquePath = tempDir.filePath(QStringLiteral("mindmap.png"));
    QString error = QStringLiteral("stale");
    QVERIFY(view.exportPng(opaquePath, 2.0, false, &error));
    QVERIFY(error.isEmpty());
    QFileInfo info(opaquePath);
    QVERIFY(info.exists());
    QVERIFY(info.size() > 1000);

    const QImage image(opaquePath);
    QVERIFY(!image.isNull());
    const int expectedWidth = qMax(1, static_cast<int>(qCeil(view.layout().size.width() * 2.0)));
    const int expectedHeight = qMax(1, static_cast<int>(qCeil(view.layout().size.height() * 2.0)));
    QCOMPARE(image.width(), expectedWidth);
    QCOMPARE(image.height(), expectedHeight);
    QVERIFY(image.width() >= 1000);
    QVERIFY(image.height() >= 500);
    const QColor corner = image.pixelColor(5, 5);
    QCOMPARE(corner.alpha(), 255);
    QCOMPARE(corner.rgb(), view.colors().canvasBg.rgb());

    // 透明背景导出
    const QString transparentPath = tempDir.filePath(QStringLiteral("mindmap-transparent.png"));
    QVERIFY(view.exportPng(transparentPath, 2.0, true, &error));
    QVERIFY(error.isEmpty());
    const QImage transparentImage(transparentPath);
    QVERIFY(!transparentImage.isNull());
    QCOMPARE(transparentImage.width(), expectedWidth);
    QCOMPARE(transparentImage.height(), expectedHeight);
    QCOMPARE(transparentImage.pixelColor(5, 5).alpha(), 0);
    const QPointF rootPixel = view.layout().find(QStringLiteral("root"))->rect.center() * 2.0;
    QVERIFY(rootPixel.x() > 0 && rootPixel.y() > 0);
    QVERIFY(transparentImage.pixelColor(qRound(rootPixel.x()), qRound(rootPixel.y())).alpha() > 0);

    // 1x 导出尺寸
    const QImage oneX = view.renderToImage(1.0, false, &error);
    QVERIFY(!oneX.isNull());
    QCOMPARE(oneX.width(), static_cast<int>(qCeil(view.layout().size.width())));
    QCOMPARE(oneX.height(), static_cast<int>(qCeil(view.layout().size.height())));

    // 非法路径 / 空路径失败并给出中文错误
    const QString badPath = tempDir.filePath(QStringLiteral("missing-subdir/out.png"));
    error.clear();
    QVERIFY(!view.exportPng(badPath, 2.0, false, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("失败")));
    error.clear();
    QVERIFY(!view.exportPng(QString(), 2.0, false, &error));
    QVERIFY(!error.isEmpty());

    // 超大画布导出触发安全上限并返回中文错误
    QString hugeMarkdown = QStringLiteral("# 根\n");
    for (int i = 0; i < 500; ++i) {
        hugeMarkdown += QStringLiteral("## 分支 %1\n").arg(i);
    }
    MindMapView hugeView;
    hugeView.setDocument(QString(), hugeMarkdown);
    const QImage hugeImage = hugeView.renderToImage(2.0, false, &error);
    QVERIFY(hugeImage.isNull());
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("过大")));
}

void TestMindMap::dialogUiThemeEmptyAndScreenshots()
{
    MindMapDialog dialog;
    QCOMPARE(dialog.objectName(), QStringLiteral("MindMapDialog"));
    QVERIFY(!dialog.isModal());
    QVERIFY(dialog.windowModality() == Qt::NonModal);
    QCOMPARE(dialog.minimumSize(), QSize(760, 520));
    QVERIFY(dialog.width() >= 760 && dialog.height() >= 520);
    QVERIFY(dialog.accessibleName().size() > 0);
    QVERIFY(dialog.windowTitle().contains(QStringLiteral("思维导图")));

    MindMapView* view = dialog.view();
    QVERIFY(view != nullptr);
    QCOMPARE(view->objectName(), QStringLiteral("MindMapView"));
    QLabel* titleLabel = dialog.findChild<QLabel*>(QStringLiteral("MindMapTitleLabel"));
    QLabel* metaLabel = dialog.findChild<QLabel*>(QStringLiteral("MindMapMetaLabel"));
    QLabel* zoomLabel = dialog.findChild<QLabel*>(QStringLiteral("MindMapZoomLabel"));
    QLineEdit* searchEdit = dialog.findChild<QLineEdit*>(QStringLiteral("MindMapSearchEdit"));
    QPushButton* fitButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapFitButton"));
    QPushButton* zoomInButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapZoomInButton"));
    QPushButton* zoomOutButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapZoomOutButton"));
    QPushButton* resetZoomButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapResetZoomButton"));
    QPushButton* expandAllButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapExpandAllButton"));
    QPushButton* collapseAllButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapCollapseAllButton"));
    QPushButton* transparentButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapTransparentButton"));
    QPushButton* exportButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapExportButton"));
    QPushButton* closeButton = dialog.findChild<QPushButton*>(QStringLiteral("MindMapCloseButton"));
    QVERIFY(titleLabel != nullptr);
    QVERIFY(metaLabel != nullptr);
    QVERIFY(zoomLabel != nullptr);
    QVERIFY(searchEdit != nullptr);
    QVERIFY(fitButton != nullptr);
    QVERIFY(zoomInButton != nullptr);
    QVERIFY(zoomOutButton != nullptr);
    QVERIFY(resetZoomButton != nullptr);
    QVERIFY(expandAllButton != nullptr);
    QVERIFY(collapseAllButton != nullptr);
    QVERIFY(transparentButton != nullptr);
    QVERIFY(exportButton != nullptr);
    QVERIFY(closeButton != nullptr);
    QVERIFY(transparentButton->isCheckable());
    QVERIFY(!transparentButton->isChecked());
    for (QPushButton* button : {fitButton, zoomInButton, zoomOutButton, resetZoomButton,
                                expandAllButton, collapseAllButton, transparentButton,
                                exportButton, closeButton}) {
        QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!button->toolTip().isEmpty());
    }
    QVERIFY(!searchEdit->accessibleName().isEmpty());
    QVERIFY(!searchEdit->toolTip().isEmpty());
    QVERIFY(!view->accessibleName().isEmpty());
    QVERIFY(!view->toolTip().isEmpty());

    // 默认空态标签
    QCOMPARE(titleLabel->text(), QStringLiteral("未命名文档"));
    QVERIFY(metaLabel->text().contains(QStringLiteral("1 个节点")));
    QVERIFY(zoomLabel->text().contains(QStringLiteral("缩放")));

    dialog.setDocument(QStringLiteral("青墨思维导图"), sampleMarkdown());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCoreApplication::processEvents();
    QTest::qWait(20);

    QCOMPARE(dialog.documentTitle(), QStringLiteral("青墨思维导图"));
    QCOMPARE(titleLabel->text(), QStringLiteral("青墨思维导图"));
    QCOMPARE(titleLabel->toolTip(), QStringLiteral("青墨思维导图"));
    QVERIFY(metaLabel->text().contains(QStringLiteral("16 个节点")));
    QVERIFY(zoomLabel->text().contains(QStringLiteral("缩放")));
    QVERIFY(zoomLabel->text().endsWith(QLatin1Char('%')));
    QVERIFY(dialog.windowTitle().contains(QStringLiteral("青墨思维导图")));
    QCOMPARE(view->model().nodeCount(), 16);
    QVERIFY(view->isFitMode());

    // 工具条：缩放按钮与标签联动
    const qreal initialZoom = view->zoomFactor();
    zoomInButton->click();
    QVERIFY(view->zoomFactor() > initialZoom);
    QVERIFY(!view->isFitMode());
    resetZoomButton->click();
    QVERIFY(near(view->zoomFactor(), 1.0));
    QCOMPARE(zoomLabel->text(), QStringLiteral("缩放 100%"));
    zoomOutButton->click();
    QVERIFY(view->zoomFactor() < 1.0);
    QVERIFY(zoomLabel->text().startsWith(QStringLiteral("缩放 ")));
    fitButton->click();
    QVERIFY(view->isFitMode());
    QVERIFY(zoomLabel->text().contains(QStringLiteral("%")));

    // 工具条：全部折叠 / 全部展开
    collapseAllButton->click();
    QCOMPARE(view->visibleNodeCount(), 5);
    QCOMPARE(view->model().root.collapsed, false);
    expandAllButton->click();
    QCOMPARE(view->visibleNodeCount(), 16);

    // 搜索框联动与匹配提示
    searchEdit->setText(QStringLiteral("视图"));
    QCOMPARE(view->searchMatchCount(), 1);
    QVERIFY(view->isSearchActive());
    QVERIFY(metaLabel->text().contains(QStringLiteral("匹配 1 项")));
    searchEdit->setText(QStringLiteral("不存在xyz"));
    QCOMPARE(view->searchMatchCount(), 0);
    QVERIFY(metaLabel->text().contains(QStringLiteral("无匹配")));
    searchEdit->clear();
    QVERIFY(!view->isSearchActive());
    QCOMPARE(view->searchMatchCount(), 0);
    QVERIFY(!metaLabel->text().contains(QStringLiteral("匹配")));
    QVERIFY(!metaLabel->text().contains(QStringLiteral("无匹配")));

    // 对话框转发标题跳转信号
    QSignalSpy dialogHeadingSpy(&dialog, SIGNAL(headingActivated(int)));
    QVERIFY(dialogHeadingSpy.isValid());
    QSignalSpy dialogOpenSpy(&dialog, SIGNAL(openLineRequested(int)));
    QVERIFY(dialogOpenSpy.isValid());
    const QString viewSystemId = idByText(view->layout(), QStringLiteral("视图系统"));
    QVERIFY(!viewSystemId.isEmpty());
    const QPointF nodePoint = view->nodeViewportRect(viewSystemId).center();
    QTest::mouseDClick(view, Qt::LeftButton, Qt::NoModifier, nodePoint.toPoint());
    QCOMPARE(dialogHeadingSpy.count(), 1);
    QCOMPARE(dialogHeadingSpy.at(0).at(0).toInt(), 7);
    QCOMPARE(dialogOpenSpy.count(), 1);
    QCOMPARE(dialogOpenSpy.at(0).at(0).toInt(), 7);

    // 对话框导出 API：当前主题背景 / 透明底
    QTemporaryDir exportDir;
    QVERIFY(exportDir.isValid());
    const QString opaqueDialogPng = exportDir.filePath(QStringLiteral("dialog-opaque.png"));
    const QString transparentDialogPng = exportDir.filePath(QStringLiteral("dialog-transparent.png"));
    QString exportError;
    QVERIFY(dialog.exportPng(opaqueDialogPng, false, &exportError));
    QVERIFY(exportError.isEmpty());
    const QImage opaqueDialogImage(opaqueDialogPng);
    QVERIFY(!opaqueDialogImage.isNull());
    QCOMPARE(opaqueDialogImage.pixelColor(5, 5).alpha(), 255);
    QVERIFY(dialog.exportPng(transparentDialogPng, true, &exportError));
    QVERIFY(exportError.isEmpty());
    const QImage transparentDialogImage(transparentDialogPng);
    QVERIFY(!transparentDialogImage.isNull());
    QCOMPARE(transparentDialogImage.pixelColor(5, 5).alpha(), 0);
    transparentButton->setChecked(true);
    QVERIFY(transparentButton->isChecked());
    transparentButton->setChecked(false);
    view->clearSelection();
    QCoreApplication::processEvents();

    // 主题切换：亮 / 暗截图
    const QString shotsDir = qEnvironmentVariable("QINGMO_MINDMAP_SHOTS");
    const bool wantShots = !shotsDir.trimmed().isEmpty();
    if (wantShots) {
        QVERIFY(QDir().mkpath(shotsDir));
    }
    dialog.setTheme(makeThemeById(QStringLiteral("paper")));
    view->clearSelection();
    view->fitToWindow();
    QCoreApplication::processEvents();
    QTest::qWait(20);
    const QPixmap lightShot = dialog.grab();
    QVERIFY(!lightShot.isNull());
    if (wantShots) {
        const QString path = QDir(shotsDir).filePath(QStringLiteral("light.png"));
        QVERIFY(lightShot.save(path, "PNG"));
        QVERIFY(QFileInfo(path).size() > 2000);
    }

    dialog.setTheme(makeThemeById(QStringLiteral("ink")));
    QCoreApplication::processEvents();
    QTest::qWait(20);
    const QPixmap darkShot = dialog.grab();
    QVERIFY(!darkShot.isNull());
    QVERIFY(lightShot.toImage().pixelColor(10, 10) != darkShot.toImage().pixelColor(10, 10));
    if (wantShots) {
        const QString path = QDir(shotsDir).filePath(QStringLiteral("dark.png"));
        QVERIFY(darkShot.save(path, "PNG"));
        QVERIFY(QFileInfo(path).size() > 2000);
    }

    // 折叠状态截图（亮色）
    dialog.setTheme(makeThemeById(QStringLiteral("paper")));
    view->expandAll();
    const QString planningId = idByText(view->layout(), QStringLiteral("功能规划"));
    QVERIFY(!planningId.isEmpty());
    view->toggleNodeCollapsed(planningId);
    QCoreApplication::processEvents();
    QTest::qWait(20);
    const QPixmap collapsedShot = dialog.grab();
    QVERIFY(!collapsedShot.isNull());
    QCOMPARE(view->visibleNodeCount(), 12);
    if (wantShots) {
        const QString path = QDir(shotsDir).filePath(QStringLiteral("collapsed.png"));
        QVERIFY(collapsedShot.save(path, "PNG"));
        QVERIFY(QFileInfo(path).size() > 2000);
    }
    view->expandAll();

    // 搜索高亮截图（亮色）：保持定位逻辑，截图时适合窗口以展示完整导图
    searchEdit->setText(QStringLiteral("视图"));
    view->fitToWindow();
    QCoreApplication::processEvents();
    QTest::qWait(20);
    const QPixmap searchShot = dialog.grab();
    QVERIFY(!searchShot.isNull());
    if (wantShots) {
        const QString path = QDir(shotsDir).filePath(QStringLiteral("search.png"));
        QVERIFY(searchShot.save(path, "PNG"));
        QVERIFY(QFileInfo(path).size() > 2000);
    }
    searchEdit->clear();

    // 空态：无标题文档
    dialog.setDocument(QStringLiteral("空文档"),
                       QStringLiteral("这里只有正文段落，没有任何 Markdown 标题。\n\n继续阅读正文内容。\n"));
    QCoreApplication::processEvents();
    QTest::qWait(20);
    QCOMPARE(titleLabel->text(), QStringLiteral("空文档"));
    QVERIFY(metaLabel->text().contains(QStringLiteral("1 个节点")));
    QVERIFY(view->isEmpty());
    QCOMPARE(view->model().root.text, QStringLiteral("空文档"));
    QVERIFY(view->model().root.children.isEmpty());
    QVERIFY(view->layout().empty);
    QVERIFY(!view->layout().emptyHintRect.isEmpty());
    QVERIFY(view->layout().nodes.size() == 1);
    const QPixmap emptyShot = dialog.grab();
    QVERIFY(!emptyShot.isNull());
    if (wantShots) {
        const QString path = QDir(shotsDir).filePath(QStringLiteral("empty.png"));
        QVERIFY(emptyShot.save(path, "PNG"));
        QVERIFY(QFileInfo(path).size() > 2000);
    }

    // 截断提示：自定义限制后 meta 显示已截断
    MindMapLimits limits;
    limits.maxNodes = 5;
    view->setLimits(limits);
    dialog.setDocument(QStringLiteral("青墨思维导图"), sampleMarkdown());
    QVERIFY(view->model().truncated);
    QVERIFY(metaLabel->text().contains(QStringLiteral("已截断")));

    // 关闭按钮
    closeButton->click();
    QVERIFY(!dialog.isVisible());
}

QTEST_MAIN(TestMindMap)
#include "test_mindmap.moc"
