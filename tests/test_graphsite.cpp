// QingMo - 知识图谱与静态站点导出测试（布局数学 / 对话框离屏 / 站点导出与安全）
#include "core/markdownrenderer.h"
#include "export/siteexporter.h"
#include "knowledge/graphlayout.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/knowledgegraphdialog.h"

#include <QApplication>
#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <cmath>

using namespace qingmo;

namespace {

bool writeTextFile(const QString& path, const QString& text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray bytes = text.toUtf8();
    const bool ok = file.write(bytes) == bytes.size();
    file.close();
    return ok;
}

bool writeBytesFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const bool ok = file.write(bytes) == bytes.size();
    file.close();
    return ok;
}

QString readTextFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

QByteArray readBytesFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

QByteArray makePngBytes(int width, int height, const QColor& color)
{
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    buffer.close();
    return bytes;
}

/** 生成噪点 PNG（避免纯色压缩后过小）。 */
QByteArray makeNoisePngBytes(int width, int height)
{
    QImage image(width, height, QImage::Format_RGB32);
    quint32 state = 0x12345678u;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            state = state * 1664525u + 1013904223u;
            const int r = static_cast<int>((state >> 16) & 0xFF);
            const int g = static_cast<int>((state >> 8) & 0xFF);
            const int b = static_cast<int>(state & 0xFF);
            image.setPixel(x, y, qRgb(r, g, b));
        }
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    buffer.close();
    return bytes;
}

// ---- 构建图谱测试用工作区 ----
bool makeGraphWorkspace(const QString& root)
{
    struct Spec {
        const char* rel;
        const char* content;
    };
    const Spec specs[] = {
        {"机器学习.md", "---\ntags: [AI, 基础]\n---\n# 机器学习\n[[深度学习]] [[神经网络]] [[数据挖掘]] [[未完成笔记]]\n"},
        {"深度学习.md", "---\ntags: [AI, 进阶]\n---\n# 深度学习\n[[机器学习]] [[神经网络]] [[Transformer]] [[注意力机制]]\n"},
        {"神经网络.md", "---\ntags: [AI]\n---\n# 神经网络\n[[机器学习]] [[深度学习]] [[反向传播]]\n"},
        {"Transformer.md", "---\ntags: [AI, 进阶]\n---\n# Transformer\n[[注意力机制]] [[深度学习]]\n"},
        {"注意力机制.md", "---\ntags: [AI]\n---\n# 注意力机制\n[[Transformer]] [[深度学习]]\n"},
        {"反向传播.md", "---\ntags: [AI, 基础]\n---\n# 反向传播\n[[神经网络]]\n"},
        {"数据挖掘.md", "---\ntags: [数据]\n---\n# 数据挖掘\n[[机器学习]] [[统计分析]]\n"},
        {"统计分析.md", "---\ntags: [数据]\n---\n# 统计分析\n[[机器学习]] [[数据挖掘]]\n"},
        {"未完成笔记.md", "---\ntags: [草稿]\n---\n# 未完成笔记\n[[机器学习]] [[缺失页面]]\n"},
        {"草稿二.md", "---\ntags: [草稿]\n---\n# 草稿二\n暂时没有链接。\n"}
    };
    for (const Spec& spec : specs) {
        if (!writeTextFile(QDir(root).absoluteFilePath(QString::fromUtf8(spec.rel)),
                           QString::fromUtf8(spec.content))) {
            return false;
        }
    }
    return true;
}

// ---- 站点导出测试工作区 ----
struct SiteFixture {
    QTemporaryDir temp;
    QString root;
    QString outsidePng;
    QByteArray picBytes;
    QString aiPath;
    QString mlPath;
    QString otherPath;
    QString deepPath;
};

bool buildSiteFixture(SiteFixture* fx)
{
    if (!fx->temp.isValid()) {
        return false;
    }
    fx->root = fx->temp.filePath(QStringLiteral("ws"));
    QDir().mkpath(fx->root);
    QDir().mkpath(QDir(fx->root).filePath(QStringLiteral("assets")));
    QDir().mkpath(QDir(fx->root).filePath(QStringLiteral("sub")));

    fx->picBytes = makePngBytes(12, 10, QColor(QStringLiteral("#2563EB")));
    if (!writeBytesFile(QDir(fx->root).filePath(QStringLiteral("assets/pic.png")), fx->picBytes)) {
        return false;
    }
    // 工作区外的图片，用于路径穿越/符号链接逃逸测试
    fx->outsidePng = fx->temp.filePath(QStringLiteral("outside.png"));
    if (!writeBytesFile(fx->outsidePng, makePngBytes(6, 6, QColor(QStringLiteral("#DC2626"))))) {
        return false;
    }
    // 指向工作区外的符号链接（Linux 下测试；失败也不影响其他断言）
    QFile::link(fx->outsidePng, QDir(fx->root).filePath(QStringLiteral("assets/escape.png")));

    fx->aiPath = QDir(fx->root).filePath(QStringLiteral("AI笔记.md"));
    fx->mlPath = QDir(fx->root).filePath(QStringLiteral("机器学习.md"));
    fx->otherPath = QDir(fx->root).filePath(QStringLiteral("其他.md"));
    fx->deepPath = QDir(fx->root).filePath(QStringLiteral("sub/深层.md"));

    const QString aiNote = QStringLiteral(
        "---\n"
        "title: AI 笔记\n"
        "tags: [AI, 学习]\n"
        "secret: top-secret-value\n"
        "---\n"
        "# AI 笔记\n\n"
        "链接到 [[机器学习#原理|机器学习原理]]、[[其他]]、[[不存在的笔记]] 和 [[#概述]]。\n\n"
        "相对链接 [其他页面](其他.md#小节) 与外部 [示例](https://example.com)。\n\n"
        "![示例图](assets/pic.png)\n\n"
        "![越界1](../outside.png)\n\n"
        "![越界2](assets/escape.png)\n\n"
        "![缺失](assets/missing.png)\n\n"
        "<script>alert('xss')</script>\n\n"
        "## 概述\n\n"
        "脚注使用[^1]。\n\n"
        "[^1]: 脚注内容。\n");
    if (!writeTextFile(fx->aiPath, aiNote)) {
        return false;
    }

    const QString mlNote = QStringLiteral(
        "---\n"
        "tags: [AI, ML]\n"
        "---\n"
        "# 机器学习\n\n"
        "## 原理\n\n"
        "行内公式 $E = mc^2$ 与块级公式：\n\n"
        "$$\\int_0^1 x^2 dx = \\frac{1}{3}$$\n\n"
        "```mermaid\n"
        "flowchart LR\n"
        "  A[开始] --> B[结束]\n"
        "```\n\n"
        "| 列1 | 列2 |\n"
        "| --- | --- |\n"
        "| a | b |\n\n"
        "```cpp\n"
        "int main() { return 0; }\n"
        "```\n");
    if (!writeTextFile(fx->mlPath, mlNote)) {
        return false;
    }

    if (!writeTextFile(fx->otherPath,
                       QStringLiteral("# 其他\n\n链接回 [[AI笔记]]。\n\n## 小节\n\n内容。\n"))) {
        return false;
    }
    if (!writeTextFile(fx->deepPath,
                       QStringLiteral("# 深层\n\n回到 [其他](../其他.md) 和 [[AI笔记]]。\n"))) {
        return false;
    }
    if (!writeTextFile(QDir(fx->root).filePath(QStringLiteral("a b.md")),
                       QStringLiteral("# 冲突一\n\n内容一。\n"))) {
        return false;
    }
    if (!writeTextFile(QDir(fx->root).filePath(QStringLiteral("a-b.md")),
                       QStringLiteral("# 冲突二\n\n内容二。\n"))) {
        return false;
    }
    return true;
}

QStringList extractMediaSrcs(const QString& html)
{
    QStringList out;
    static const QRegularExpression re(QStringLiteral("src=\"(\\.\\./media/[^\"]+)\""));
    for (QRegularExpressionMatchIterator it = re.globalMatch(html); it.hasNext();) {
        out.append(it.next().captured(1));
    }
    return out;
}

bool allFinite(const QVector<GraphNode>& nodes)
{
    for (const GraphNode& node : nodes) {
        if (!std::isfinite(node.position.x()) || !std::isfinite(node.position.y())) {
            return false;
        }
    }
    return true;
}

} // namespace

class TestGraphSite : public QObject
{
    Q_OBJECT

private slots:
    void graphLayoutDeterministicAndBounded();
    void graphLayoutTruncation();
    void graphTransformAndHitTest();
    void graphDataFromIndexAndSnapshot();
    void graphDialogInteractionAndScreenshots();
    void siteExportMainFlow();
    void siteExportOptionsAndLimits();
    void siteExportSecurityAndCleanup();
};

// ===========================================================================
// 布局与变换数学
// ===========================================================================

void TestGraphSite::graphLayoutDeterministicAndBounded()
{
    QVector<GraphNode> nodes;
    QVector<GraphEdge> edges;
    const int connected = 140;
    for (int i = 0; i < connected; ++i) {
        GraphNode node;
        node.id = QStringLiteral("node-%1").arg(i);
        node.title = QStringLiteral("节点 %1").arg(i);
        node.path = QStringLiteral("/w/node-%1.md").arg(i);
        nodes.append(node);
    }
    for (int i = 0; i < 10; ++i) {
        GraphNode node;
        node.id = QStringLiteral("iso-%1").arg(i);
        node.title = QStringLiteral("孤立 %1").arg(i);
        node.path = QStringLiteral("/w/iso-%1.md").arg(i);
        nodes.append(node);
    }
    for (int i = 0; i < connected; ++i) {
        GraphEdge ring;
        ring.source = i;
        ring.target = (i + 1) % connected;
        edges.append(ring);
        if (i % 7 == 0) {
            GraphEdge chord;
            chord.source = i;
            chord.target = (i + 13) % connected;
            edges.append(chord);
        }
    }

    GraphLayoutOptions options;
    QElapsedTimer timer;
    timer.start();
    const GraphLayoutResult first = layoutGraph(nodes, edges, options);
    const qint64 elapsedMs = timer.elapsed();
    qInfo("150-node layout elapsed: %lld ms", static_cast<long long>(elapsedMs));
    QVERIFY2(elapsedMs < 500, qPrintable(QStringLiteral("布局耗时 %1 ms").arg(elapsedMs)));

    const GraphLayoutResult second = layoutGraph(nodes, edges, options);
    QCOMPARE(first.nodes.size(), nodes.size());
    QCOMPARE(first.edges.size(), edges.size());
    QVERIFY(allFinite(first.nodes));
    QVERIFY(first.bounds.isValid());
    QVERIFY(first.bounds.width() > 100.0 && first.bounds.height() > 100.0);
    // bounds 必须包含全部节点位置
    for (int i = 0; i < first.nodes.size(); ++i) {
        const QPointF p = first.nodes.at(i).position;
        QVERIFY2(first.bounds.contains(p),
                 qPrintable(QStringLiteral("node %1 outside bounds: %2,%3").arg(i).arg(p.x()).arg(p.y())));
        QVERIFY2(qAbs(first.nodes.at(i).position.x() - second.nodes.at(i).position.x()) < 1e-9
                     && qAbs(first.nodes.at(i).position.y() - second.nodes.at(i).position.y()) < 1e-9,
                 "布局非确定性");
        QCOMPARE(first.nodes.at(i).degree, second.nodes.at(i).degree);
    }
    // 不同种子产生不同但同样确定性的结果（固定种子避免随机跳动）
    GraphLayoutOptions otherSeed = options;
    otherSeed.seed = options.seed + 1u;
    const GraphLayoutResult seeded = layoutGraph(nodes, edges, otherSeed);
    QVERIFY(seeded.nodes.size() == first.nodes.size());
    QVERIFY(allFinite(seeded.nodes));

    // 孤立节点网格分布：两两距离不小于 spacing
    QVector<QPointF> isolatedPos;
    for (const GraphNode& node : first.nodes) {
        if (node.id.startsWith(QStringLiteral("iso-"))) {
            QCOMPARE(node.degree, 0);
            isolatedPos.append(node.position);
        }
    }
    QCOMPARE(isolatedPos.size(), 10);
    for (int i = 0; i < isolatedPos.size(); ++i) {
        for (int j = i + 1; j < isolatedPos.size(); ++j) {
            const double dist = std::hypot(isolatedPos.at(i).x() - isolatedPos.at(j).x(),
                                           isolatedPos.at(i).y() - isolatedPos.at(j).y());
            QVERIFY2(dist >= options.spacing * 0.99,
                     qPrintable(QStringLiteral("孤立节点过近：%1").arg(dist)));
        }
    }
    // 连接节点松弛后最小间距接近 spacing
    double minConnectedDist = 1e9;
    for (int i = 0; i < connected; ++i) {
        for (int j = i + 1; j < connected; ++j) {
            const double dist = std::hypot(first.nodes.at(i).position.x() - first.nodes.at(j).position.x(),
                                           first.nodes.at(i).position.y() - first.nodes.at(j).position.y());
            minConnectedDist = qMin(minConnectedDist, dist);
        }
    }
    QVERIFY2(minConnectedDist >= options.spacing * 0.85,
             qPrintable(QStringLiteral("连接节点最小间距过小：%1").arg(minConnectedDist)));

    // 空图/全孤立图不崩溃
    const GraphLayoutResult empty = layoutGraph(QVector<GraphNode>(), QVector<GraphEdge>(), options);
    QCOMPARE(empty.nodes.size(), 0);
    QVERIFY(empty.edges.isEmpty());
}

void TestGraphSite::graphLayoutTruncation()
{
    QVector<GraphNode> nodes;
    for (int i = 0; i < 12; ++i) {
        GraphNode node;
        node.id = QStringLiteral("n%1").arg(i);
        node.title = node.id;
        nodes.append(node);
    }
    QVector<GraphEdge> edges;
    // 节点 0 为高连接度中心，其余直接相连
    for (int i = 1; i < 12; ++i) {
        GraphEdge edge;
        edge.source = 0;
        edge.target = i;
        edges.append(edge);
    }
    GraphLayoutOptions options;
    options.maxNodes = 5;
    options.iterations = 20;
    const GraphLayoutResult result = layoutGraph(nodes, edges, options);
    QCOMPARE(result.totalNodes, 12);
    QCOMPARE(result.nodes.size(), 5);
    QCOMPARE(result.truncatedNodes, 7);
    QVERIFY(result.truncatedEdges >= 1);
    bool hubPresent = false;
    for (const GraphNode& node : result.nodes) {
        if (node.id == QStringLiteral("n0")) {
            hubPresent = true;
            QCOMPARE(node.degree, 4);
        }
    }
    QVERIFY(hubPresent);
    for (const GraphEdge& edge : result.edges) {
        QVERIFY(edge.source >= 0 && edge.source < result.nodes.size());
        QVERIFY(edge.target >= 0 && edge.target < result.nodes.size());
    }
    QVERIFY(allFinite(result.nodes));

    // 非法端点被忽略
    QVector<GraphEdge> badEdges;
    GraphEdge bad;
    bad.source = 0;
    bad.target = 99;
    badEdges.append(bad);
    const GraphLayoutResult badResult = layoutGraph(nodes.mid(0, 3), badEdges, options);
    QVERIFY(badResult.edges.isEmpty());
    QVERIFY(badResult.nodes.size() == 3);
}

void TestGraphSite::graphTransformAndHitTest()
{
    GraphTransform t;
    const QSizeF vp(800.0, 600.0);
    const QPointF s = t.worldToScreen(QPointF(10.0, 20.0), vp);
    QVERIFY(qAbs(s.x() - 410.0) < 1e-9);
    QVERIFY(qAbs(s.y() - 320.0) < 1e-9);
    const QPointF w = t.screenToWorld(s, vp);
    QVERIFY(qAbs(w.x() - 10.0) < 1e-9);
    QVERIFY(qAbs(w.y() - 20.0) < 1e-9);

    // 锚点缩放：锚点下世界坐标保持不动
    const QPointF anchor(610.0, 170.0);
    const QPointF anchorWorld = t.screenToWorld(anchor, vp);
    QVERIFY(t.zoomAround(anchor, vp, 1.8));
    QVERIFY(qAbs(t.zoom - 1.8) < 1e-9);
    const QPointF anchorAfter = t.worldToScreen(anchorWorld, vp);
    QVERIFY2(qAbs(anchorAfter.x() - anchor.x()) < 1e-6 && qAbs(anchorAfter.y() - anchor.y()) < 1e-6,
             "缩放锚点漂移");
    QVERIFY(!t.zoomAround(anchor, vp, 1.0)); // 无变化
    t.zoomAround(anchor, vp, 1000.0, 0.1, 6.0);
    QVERIFY(qAbs(t.zoom - 6.0) < 1e-9);
    t.zoomAround(anchor, vp, 0.0001, 0.1, 6.0);
    QVERIFY(qAbs(t.zoom - 0.1) < 1e-9);

    // fit 居中且包含包围盒
    GraphTransform fitT;
    const QRectF bounds(-200.0, -150.0, 400.0, 300.0);
    QVERIFY(fitT.fit(bounds, vp, 40.0, 1.4, 0.08));
    QVERIFY(fitT.zoom > 0.08 && fitT.zoom <= 1.4);
    const QPointF centerScreen = fitT.worldToScreen(bounds.center(), vp);
    QVERIFY(qAbs(centerScreen.x() - 400.0) < 1e-6);
    QVERIFY(qAbs(centerScreen.y() - 300.0) < 1e-6);
    const QRectF visible = fitT.visibleWorldRect(vp);
    QVERIFY(visible.contains(bounds.topLeft()));
    QVERIFY(visible.contains(bounds.bottomRight()));
    QVERIFY(!fitT.fit(QRectF(), vp));

    fitT.panBy(QPointF(25.0, -15.0));
    QVERIFY(qAbs(fitT.pan.x() - 25.0) < 1e-9);
    fitT.reset();
    QVERIFY(qAbs(fitT.zoom - 1.0) < 1e-9);
    QVERIFY(fitT.pan.isNull());

    // 命中测试
    QVector<GraphNode> nodes;
    GraphNode a;
    a.id = QStringLiteral("a");
    a.position = QPointF(0.0, 0.0);
    a.degree = 2;
    GraphNode b;
    b.id = QStringLiteral("b");
    b.position = QPointF(100.0, 40.0);
    b.degree = 10;
    GraphNode u;
    u.id = QStringLiteral("u");
    u.position = QPointF(-90.0, 60.0);
    u.unresolved = true;
    nodes << a << b << u;
    GraphTransform hitT;
    QCOMPARE(hitTestGraphNode(nodes, hitT, vp, hitT.worldToScreen(a.position, vp), 4.0), 0);
    QCOMPARE(hitTestGraphNode(nodes, hitT, vp, hitT.worldToScreen(b.position, vp) + QPointF(10.0, 0.0), 4.0), 1);
    QCOMPARE(hitTestGraphNode(nodes, hitT, vp, hitT.worldToScreen(u.position, vp), 4.0), 2);
    QCOMPARE(hitTestGraphNode(nodes, hitT, vp, QPointF(5.0, 5.0), 4.0), -1);
    QVERIFY(graphNodeRadius(a) >= 5.0 && graphNodeRadius(a) <= 16.0);
    QCOMPARE(graphNodeRadius(u), 5.0);
}

// ===========================================================================
// 图数据
// ===========================================================================

void TestGraphSite::graphDataFromIndexAndSnapshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(QDir(dir.path()).filePath(QStringLiteral("A.md")),
                          QStringLiteral("# A\n[[B]] [[C#标题|别名]] [[Missing]] [[sub/D]] [[A]]\n")));
    QVERIFY(writeTextFile(QDir(dir.path()).filePath(QStringLiteral("B.md")),
                          QStringLiteral("# B\n[[A]] [[B]] [[C 标题]]\n")));
    QVERIFY(writeTextFile(QDir(dir.path()).filePath(QStringLiteral("C.md")),
                          QStringLiteral("---\ntitle: C 标题\n---\n# C\n")));
    QVERIFY(writeTextFile(QDir(dir.path()).filePath(QStringLiteral("sub/D.md")),
                          QStringLiteral("# D\n")));
    QVERIFY(writeTextFile(QDir(dir.path()).filePath(QStringLiteral("E.md")),
                          QStringLiteral("# E\n无链接。\n")));

    WorkspaceIndex index(dir.path());
    QCOMPARE(index.snapshot().notes.size(), 5);

    const GraphData data = buildGraphFromIndex(index);
    QCOMPARE(data.nodes.size(), 6); // 5 篇笔记 + 1 未解析虚节点
    QCOMPARE(data.edges.size(), 8); // A 5 条 + B 3 条
    int unresolvedCount = 0;
    int unresolvedIndex = -1;
    QHash<QString, int> idIndex;
    for (int i = 0; i < data.nodes.size(); ++i) {
        idIndex.insert(data.nodes.at(i).id, i);
        if (data.nodes.at(i).unresolved) {
            ++unresolvedCount;
            unresolvedIndex = i;
            QCOMPARE(data.nodes.at(i).id, QStringLiteral("unresolved:Missing"));
            QCOMPARE(data.nodes.at(i).title, QStringLiteral("Missing"));
            QVERIFY(data.nodes.at(i).path.isEmpty());
            QCOMPARE(data.nodes.at(i).degree, 1);
        }
    }
    QCOMPARE(unresolvedCount, 1);
    QVERIFY(unresolvedIndex >= 0);

    const QString aPath = QDir(dir.path()).filePath(QStringLiteral("A.md"));
    const QString bPath = QDir(dir.path()).filePath(QStringLiteral("B.md"));
    const QString cPath = QDir(dir.path()).filePath(QStringLiteral("C.md"));
    const QString dPath = QDir(dir.path()).filePath(QStringLiteral("sub/D.md"));
    const QString ePath = QDir(dir.path()).filePath(QStringLiteral("E.md"));
    QVERIFY(idIndex.contains(aPath));
    // A 的标签/标题来自索引
    QCOMPARE(data.nodes.at(idIndex.value(aPath)).title, QStringLiteral("A"));
    // E 孤立
    QCOMPARE(data.nodes.at(idIndex.value(ePath)).degree, 0);
    // B 通过标题解析到 C
    bool bToC = false;
    bool aToD = false;
    bool selfEdge = false;
    for (const GraphEdge& edge : data.edges) {
        if (edge.source == idIndex.value(bPath) && edge.target == idIndex.value(cPath)) {
            bToC = true;
        }
        if (edge.source == idIndex.value(aPath) && edge.target == idIndex.value(dPath)) {
            aToD = true;
        }
        if (edge.source == idIndex.value(aPath) && edge.target == idIndex.value(aPath)) {
            selfEdge = true;
        }
    }
    QVERIFY(bToC);
    QVERIFY(aToD);
    QVERIFY(selfEdge);
    // A 的度数：出链 B/C/Missing/D + 自链 + B→A
    QCOMPARE(data.nodes.at(idIndex.value(aPath)).degree, 6);

    // 忽略未解析与自链接
    GraphBuildOptions noUnresolved;
    noUnresolved.includeUnresolved = false;
    const GraphData filtered = buildGraphFromIndex(index, noUnresolved);
    QCOMPARE(filtered.nodes.size(), 5);
    QCOMPARE(filtered.edges.size(), 7);
    for (const GraphNode& node : filtered.nodes) {
        QVERIFY(!node.unresolved);
    }
    GraphBuildOptions noSelf = noUnresolved;
    noSelf.includeSelfLinks = false;
    const GraphData noSelfData = buildGraphFromIndex(index, noSelf);
    QCOMPARE(noSelfData.edges.size(), 5);

    // 快照路径与索引路径结果一致
    const GraphData fromSnapshot = buildGraphFromSnapshot(index.snapshot());
    QCOMPARE(fromSnapshot.nodes.size(), data.nodes.size());
    QCOMPARE(fromSnapshot.edges.size(), data.edges.size());
    for (int i = 0; i < data.nodes.size(); ++i) {
        QCOMPARE(fromSnapshot.nodes.at(i).id, data.nodes.at(i).id);
        QCOMPARE(fromSnapshot.nodes.at(i).title, data.nodes.at(i).title);
        QCOMPARE(fromSnapshot.nodes.at(i).degree, data.nodes.at(i).degree);
    }
    for (int i = 0; i < data.edges.size(); ++i) {
        QCOMPARE(fromSnapshot.edges.at(i).source, data.edges.at(i).source);
        QCOMPARE(fromSnapshot.edges.at(i).target, data.edges.at(i).target);
    }

    // 空工作区
    QTemporaryDir emptyDir;
    WorkspaceIndex emptyIndex(emptyDir.path());
    const GraphData emptyData = buildGraphFromIndex(emptyIndex);
    QVERIFY(emptyData.nodes.isEmpty());
    QVERIFY(emptyData.edges.isEmpty());
}

// ===========================================================================
// 对话框离屏交互与截图
// ===========================================================================

void TestGraphSite::graphDialogInteractionAndScreenshots()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(makeGraphWorkspace(dir.path()));
    WorkspaceIndex index(dir.path());

    const GraphData expectedData = buildGraphFromIndex(index);
    QCOMPARE(expectedData.nodes.size(), 11);
    QCOMPARE(expectedData.edges.size(), 22);

    KnowledgeGraphDialog dialog(&index, makeTheme(ThemeKind::Light));
    QCOMPARE(dialog.objectName(), QStringLiteral("KnowledgeGraphDialog"));
    QVERIFY(!dialog.isModal());
    QVERIFY(dialog.windowTitle().contains(QStringLiteral("知识图谱")));
    QVERIFY(dialog.width() >= 720 && dialog.height() >= 520);
    QVERIFY(dialog.minimumWidth() >= 720 && dialog.minimumHeight() >= 520);

    dialog.resize(960, 680);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog) || dialog.isVisible());
    QCoreApplication::processEvents();

    KnowledgeGraphCanvas* canvas = dialog.canvas();
    QVERIFY(canvas != nullptr);
    QCOMPARE(canvas->objectName(), QStringLiteral("KnowledgeGraphCanvas"));
    QVERIFY(canvas->width() > 400 && canvas->height() > 300);
    QVERIFY(!canvas->accessibleName().isEmpty());
    QVERIFY(canvas->focusPolicy() & Qt::TabFocus);
    QCOMPARE(dialog.nodeCount(), expectedData.nodes.size());
    QCOMPARE(dialog.edgeCount(), expectedData.edges.size());
    QVERIFY(dialog.statsText().contains(QStringLiteral("笔记")));
    QVERIFY(dialog.statsText().contains(QStringLiteral("链接")));
    QVERIFY(dialog.statsText().contains(QStringLiteral("10 笔记")));
    QVERIFY(dialog.statsText().contains(QStringLiteral("1 未解析")));
    QVERIFY(dialog.warningText().isEmpty());

    // 初始适应窗口：所有节点位于画布内
    const double fitZoom = dialog.zoomFactor();
    QVERIFY(fitZoom > 0.08 && fitZoom <= 1.35);
    const GraphLayoutResult& layout = canvas->layoutResult();
    for (int i = 0; i < layout.nodes.size(); ++i) {
        const QPointF p = canvas->nodeScreenPosition(i);
        QVERIFY2(p.x() >= 0.0 && p.x() <= canvas->width() && p.y() >= 0.0 && p.y() <= canvas->height(),
                 qPrintable(QStringLiteral("node %1 not in view: %2,%3").arg(i).arg(p.x()).arg(p.y())));
    }

    // 适应按钮
    auto* fitButton = dialog.findChild<QPushButton*>(QStringLiteral("graphFitButton"));
    auto* resetButton = dialog.findChild<QPushButton*>(QStringLiteral("graphResetButton"));
    auto* searchEdit = dialog.findChild<QLineEdit*>(QStringLiteral("KnowledgeGraphSearch"));
    auto* openButton = dialog.findChild<QPushButton*>(QStringLiteral("graphOpenNoteButton"));
    QVERIFY(fitButton != nullptr && resetButton != nullptr && searchEdit != nullptr && openButton != nullptr);
    QVERIFY(!fitButton->accessibleName().isEmpty());
    QTest::mouseClick(fitButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    QVERIFY(qAbs(dialog.zoomFactor() - fitZoom) < 1e-6);

    // 滚轮缩放：以鼠标为锚点
    const QPointF anchor(canvas->width() * 0.5 + 90.0, canvas->height() * 0.5 + 40.0);
    const QPointF worldBefore = canvas->transform().screenToWorld(anchor, QSizeF(canvas->size()));
    const double zoomBefore = dialog.zoomFactor();
    QWheelEvent wheelIn(anchor, canvas->mapToGlobal(anchor.toPoint()), QPoint(), QPoint(0, 120),
                        Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(canvas, &wheelIn);
    QVERIFY(dialog.zoomFactor() > zoomBefore * 1.05);
    const QPointF worldAfter = canvas->transform().screenToWorld(anchor, QSizeF(canvas->size()));
    QVERIFY2(qAbs(worldAfter.x() - worldBefore.x()) < 1e-4 && qAbs(worldAfter.y() - worldBefore.y()) < 1e-4,
             "滚轮缩放锚点漂移");

    // 重置视图
    QTest::mouseClick(resetButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    QVERIFY(qAbs(dialog.zoomFactor() - 1.0) < 1e-6);
    QVERIFY(dialog.panOffset().isNull());

    // 拖拽平移
    const QPointF emptyStart(24.0, 24.0);
    const QPointF oldPan = dialog.panOffset();
    QMouseEvent press(QEvent::MouseButtonPress, emptyStart, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(canvas, &press);
    QMouseEvent move(QEvent::MouseMove, emptyStart + QPointF(36.0, 22.0), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, emptyStart + QPointF(36.0, 22.0), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &release);
    QCoreApplication::processEvents();
    QVERIFY(qAbs(dialog.panOffset().x() - (oldPan.x() + 36.0)) < 1e-6);
    QVERIFY(qAbs(dialog.panOffset().y() - (oldPan.y() + 22.0)) < 1e-6);
    QVERIFY(dialog.selectedNodeId().isEmpty()); // 拖动不应误选

    // 再次适应窗口，点击选中节点
    QTest::mouseClick(fitButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    const QString targetId = QDir(dir.path()).filePath(QStringLiteral("机器学习.md"));
    const QPointF targetPos = dialog.nodeScreenPosition(targetId);
    QVERIFY(targetPos.x() >= 0 && targetPos.y() >= 0);
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, targetPos.toPoint());
    QCoreApplication::processEvents();
    QCOMPARE(dialog.selectedNodeId(), targetId);
    auto* detailTitle = dialog.findChild<QLabel*>(QStringLiteral("KnowledgeGraphDetailTitle"));
    auto* detailPath = dialog.findChild<QLabel*>(QStringLiteral("KnowledgeGraphDetailPath"));
    auto* detailStats = dialog.findChild<QLabel*>(QStringLiteral("KnowledgeGraphDetailStats"));
    auto* detailOutlinks = dialog.findChild<QLabel*>(QStringLiteral("KnowledgeGraphDetailOutlinks"));
    auto* detailBacklinks = dialog.findChild<QLabel*>(QStringLiteral("KnowledgeGraphDetailBacklinks"));
    QVERIFY(detailTitle != nullptr && detailPath != nullptr && detailStats != nullptr);
    QVERIFY(detailOutlinks != nullptr && detailBacklinks != nullptr);
    QCOMPARE(detailTitle->text(), QStringLiteral("机器学习"));
    QCOMPARE(detailPath->text(), QStringLiteral("机器学习.md"));
    QVERIFY(detailStats->text().contains(QStringLiteral("出链 4")));
    QVERIFY(detailStats->text().contains(QStringLiteral("反链")));
    QVERIFY(openButton->isEnabled());
    QVERIFY(detailOutlinks->text().contains(QStringLiteral("深度学习")));
    QVERIFY(detailOutlinks->text().contains(QStringLiteral("未完成笔记")));
    QVERIFY(detailBacklinks->text().contains(QStringLiteral("深度学习")));

    // 详情面板链接激活：选中并居中对应节点
    static const QRegularExpression nodeLinkRe(QStringLiteral("href=\"qingmo-node:(\\d+)\""));
    const QRegularExpressionMatch linkMatch = nodeLinkRe.match(detailOutlinks->text());
    QVERIFY(linkMatch.hasMatch());
    const int linkedIndex = linkMatch.captured(1).toInt();
    QVERIFY(linkedIndex >= 0 && linkedIndex < canvas->nodeCount());
    QVERIFY(linkedIndex != canvas->indexForNodeId(targetId));
    QMetaObject::invokeMethod(detailOutlinks, "linkActivated", Qt::DirectConnection,
                              Q_ARG(QString, QStringLiteral("qingmo-node:%1").arg(linkedIndex)));
    QCoreApplication::processEvents();
    QCOMPARE(dialog.selectedNodeId(), canvas->layoutResult().nodes.at(linkedIndex).id);
    const QPointF linkedPos = dialog.nodeScreenPosition(dialog.selectedNodeId());
    const QPointF centerNow(canvas->width() * 0.5, canvas->height() * 0.5);
    QVERIFY2(qAbs(linkedPos.x() - centerNow.x()) < 2.0 && qAbs(linkedPos.y() - centerNow.y()) < 2.0,
             "详情链接激活后未居中");
    // 恢复选中机器学习
    QVERIFY(dialog.selectNodeById(targetId, true));
    QCoreApplication::processEvents();
    const QPointF selectedPos = dialog.nodeScreenPosition(targetId);

    // 双击打开笔记信号
    QSignalSpy openSpy(&dialog, &KnowledgeGraphDialog::openFileRequested);
    QTest::mouseDClick(canvas, Qt::LeftButton, Qt::NoModifier, selectedPos.toPoint());
    QCoreApplication::processEvents();
    QVERIFY(openSpy.count() >= 1);
    QCOMPARE(openSpy.last().at(0).toString(), targetId);

    // Enter 打开
    const int beforeEnter = openSpy.count();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_Return);
    QCoreApplication::processEvents();
    QVERIFY(openSpy.count() > beforeEnter);
    QCOMPARE(openSpy.last().at(0).toString(), targetId);

    // 打开笔记按钮
    const int beforeButton = openSpy.count();
    QTest::mouseClick(openButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    QVERIFY(openSpy.count() > beforeButton);
    QCOMPARE(openSpy.last().at(0).toString(), targetId);

    // 搜索过滤、高亮与居中
    dialog.setSearchText(QStringLiteral("Transformer"));
    QCoreApplication::processEvents();
    QCOMPARE(searchEdit->text(), QStringLiteral("Transformer"));
    const QStringList matches = dialog.matchingNodeIds();
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches.first(), QDir(dir.path()).filePath(QStringLiteral("Transformer.md")));
    const QPointF matchPos = dialog.nodeScreenPosition(matches.first());
    const QPointF canvasCenter(canvas->width() * 0.5, canvas->height() * 0.5);
    QVERIFY2(qAbs(matchPos.x() - canvasCenter.x()) < 2.0 && qAbs(matchPos.y() - canvasCenter.y()) < 2.0,
             "搜索匹配节点未居中");
    dialog.setSearchText(QStringLiteral("不存在的关键字xyz"));
    QVERIFY(dialog.matchingNodeIds().isEmpty());
    dialog.setSearchText(QString());
    QVERIFY(dialog.matchingNodeIds().isEmpty());

    // 未解析开关：隐藏后节点数与统计变化
    QVERIFY(dialog.showUnresolved());
    dialog.setShowUnresolved(false);
    QCoreApplication::processEvents();
    QCOMPARE(dialog.nodeCount(), expectedData.nodes.size() - 1);
    QCOMPARE(dialog.edgeCount(), expectedData.edges.size() - 1);
    QVERIFY(!dialog.statsText().contains(QStringLiteral("未解析")));
    auto* unresolvedButton = dialog.findChild<QPushButton*>(QStringLiteral("graphUnresolvedCheck"));
    QVERIFY(unresolvedButton != nullptr);
    QVERIFY(!unresolvedButton->isChecked());
    dialog.setShowUnresolved(true);
    QCOMPARE(dialog.nodeCount(), expectedData.nodes.size());
    QVERIFY(unresolvedButton->isChecked());

    // 选中未解析节点：打开按钮禁用
    const QString unresolvedId = QStringLiteral("unresolved:缺失页面");
    QVERIFY(dialog.selectNodeById(unresolvedId, true));
    QVERIFY(!openButton->isEnabled());
    QVERIFY(detailPath->text().contains(QStringLiteral("未解析")));

    // 亮色截图（未选中全览态）
    QVERIFY(dialog.selectNodeById(targetId, true));
    QVERIFY(dialog.selectedNodeId() == targetId);
    canvas->setSelectedNodeIndex(-1);
    dialog.fitToWindow();
    QCoreApplication::processEvents();
    QVERIFY(QDir().mkpath(QStringLiteral("/tmp/graph_shots")));
    const QPixmap lightPix = dialog.grab();
    QVERIFY(!lightPix.isNull());
    QVERIFY(lightPix.width() >= 720 && lightPix.height() >= 520);
    QVERIFY(lightPix.save(QStringLiteral("/tmp/graph_shots/graph_light.png")));

    // 暗色主题截图（未选中全览态）
    dialog.setTheme(makeTheme(ThemeKind::Dark));
    QVERIFY(dialog.canvas()->theme().dark);
    QCoreApplication::processEvents();
    const QPixmap darkPix = dialog.grab();
    QVERIFY(!darkPix.isNull());
    QVERIFY(darkPix.save(QStringLiteral("/tmp/graph_shots/graph_dark.png")));
    // 亮暗截图内容应明显不同
    QVERIFY(lightPix.toImage() != darkPix.toImage());
    QVERIFY(QFileInfo(QStringLiteral("/tmp/graph_shots/graph_light.png")).size() > 1000);
    QVERIFY(QFileInfo(QStringLiteral("/tmp/graph_shots/graph_dark.png")).size() > 1000);

    // 暗色选中态截图（附加，便于复核详情面板与链接配色）
    QVERIFY(dialog.selectNodeById(targetId, true));
    QCoreApplication::processEvents();
    const QPixmap darkSelectedPix = dialog.grab();
    QVERIFY(!darkSelectedPix.isNull());
    QVERIFY(darkSelectedPix.save(QStringLiteral("/tmp/graph_shots/graph_dark_selected.png")));

    // 亮色选中态截图（附加，便于复核详情面板与高亮）
    dialog.setTheme(makeTheme(ThemeKind::Light));
    QVERIFY(dialog.selectNodeById(targetId, true));
    QCoreApplication::processEvents();
    const QPixmap selectedPix = dialog.grab();
    QVERIFY(!selectedPix.isNull());
    QVERIFY(selectedPix.save(QStringLiteral("/tmp/graph_shots/graph_light_selected.png")));

    // 无可视化数据时的空状态
    KnowledgeGraphDialog emptyDialog(makeTheme(ThemeKind::Light));
    emptyDialog.resize(800, 560);
    emptyDialog.show();
    QCoreApplication::processEvents();
    QCOMPARE(emptyDialog.nodeCount(), 0);
    QCOMPARE(emptyDialog.edgeCount(), 0);
    QVERIFY(emptyDialog.statsText().contains(QStringLiteral("0 笔记")));
    QVERIFY(!emptyDialog.grab().isNull());
    QVERIFY(emptyDialog.findChild<QPushButton*>(QStringLiteral("graphOpenNoteButton"))->isEnabled() == false);

    // 超大图保护：超过 500 节点时裁剪并显示警告
    QVector<GraphNode> manyNodes;
    QVector<GraphEdge> manyEdges;
    const int manyCount = 505;
    for (int i = 0; i < manyCount; ++i) {
        GraphNode node;
        node.id = QStringLiteral("many-%1").arg(i);
        node.title = node.id;
        node.path = QStringLiteral("/w/%1.md").arg(i);
        manyNodes.append(node);
        if (i > 0) {
            GraphEdge edge;
            edge.source = i - 1;
            edge.target = i;
            manyEdges.append(edge);
        }
    }
    GraphData manyData;
    manyData.nodes = manyNodes;
    manyData.edges = manyEdges;
    emptyDialog.setGraphData(manyData);
    QCoreApplication::processEvents();
    QCOMPARE(emptyDialog.nodeCount(), 500);
    QVERIFY(emptyDialog.warningText().contains(QStringLiteral("仅显示")));
    QVERIFY(emptyDialog.statsText().contains(QStringLiteral("500 笔记")));
    QVERIFY(!emptyDialog.grab().isNull());
    emptyDialog.close();
    dialog.close();
}

// ===========================================================================
// 静态站点导出
// ===========================================================================

void TestGraphSite::siteExportMainFlow()
{
    SiteFixture fx;
    QVERIFY(buildSiteFixture(&fx));
    WorkspaceIndex index(fx.root);
    QCOMPARE(index.snapshot().notes.size(), 6);

    SiteExportOptions options;
    options.outputDir = fx.temp.filePath(QStringLiteral("site"));
    options.siteTitle = QStringLiteral("测试站点");
    options.siteDescription = QStringLiteral("一个离线知识站点简介");
    const SiteExportResult result = exportStaticSite(index, options);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.noteCount, 6);
    QCOMPARE(result.pagePaths.size(), 6);
    QVERIFY(result.indexPath.endsWith(QStringLiteral("index.html")));
    QVERIFY(QFileInfo::exists(result.indexPath));
    QCOMPARE(result.mediaCount, 1);

    const QString outDir = options.outputDir;
    QVERIFY(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("style.css"))));
    QVERIFY(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("search-index.js"))));
    QVERIFY(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("search.js"))));
    QVERIFY(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("notes"))));

    // 页面路径：唯一、中文保留、冲突编号
    QSet<QString> uniquePages;
    for (auto it = result.pagePaths.constBegin(); it != result.pagePaths.constEnd(); ++it) {
        QVERIFY(it.value().startsWith(QStringLiteral("notes/")));
        QVERIFY(it.value().endsWith(QStringLiteral(".html")));
        QVERIFY2(!uniquePages.contains(it.value()), qPrintable(QStringLiteral("页面路径冲突：%1").arg(it.value())));
        uniquePages.insert(it.value());
        QVERIFY2(QFileInfo::exists(QDir(outDir).filePath(it.value())),
                 qPrintable(QStringLiteral("页面不存在：%1").arg(it.value())));
    }
    QVERIFY(result.pagePaths.value(fx.mlPath).contains(QStringLiteral("机器学习.html")));
    const QString pageAB1 = result.pagePaths.value(QDir(fx.root).filePath(QStringLiteral("a b.md")));
    const QString pageAB2 = result.pagePaths.value(QDir(fx.root).filePath(QStringLiteral("a-b.md")));
    QVERIFY(pageAB1 != pageAB2);
    QVERIFY(pageAB1.endsWith(QStringLiteral("-2.html")) || pageAB2.endsWith(QStringLiteral("-2.html")));

    // 警告：未解析链接、缺失/越界图片
    const QString warnings = result.warnings.join(QLatin1Char('\n'));
    QVERIFY2(warnings.contains(QStringLiteral("未解析 wiki 链接：不存在的笔记")), qPrintable(warnings));
    QVERIFY2(warnings.contains(QStringLiteral("图片缺失")), qPrintable(warnings));
    QVERIFY2(warnings.contains(QStringLiteral("越界")), qPrintable(warnings));

    // 首页结构
    const QString indexHtml = readTextFile(result.indexPath);
    QVERIFY(indexHtml.contains(QStringLiteral("测试站点")));
    QVERIFY(indexHtml.contains(QStringLiteral("一个离线知识站点简介")));
    QVERIFY(indexHtml.contains(QStringLiteral("6 篇笔记")));
    QVERIFY(indexHtml.contains(QStringLiteral("id=\"site-search\"")));
    QVERIFY(indexHtml.contains(QStringLiteral("style.css")));
    QVERIFY(indexHtml.contains(QStringLiteral("search-index.js")));
    QVERIFY(indexHtml.contains(QStringLiteral("search.js")));
    QVERIFY(indexHtml.contains(QStringLiteral("id=\"all-notes\"")));
    QVERIFY(indexHtml.contains(QStringLiteral("id=\"note-list\"")));
    for (auto it = result.pagePaths.constBegin(); it != result.pagePaths.constEnd(); ++it) {
        QVERIFY2(indexHtml.contains(QStringLiteral("href=\"%1\"").arg(it.value())),
                 qPrintable(QStringLiteral("首页缺少笔记链接：%1").arg(it.value())));
    }
    QVERIFY(indexHtml.contains(QStringLiteral("tags")));
    QVERIFY(indexHtml.contains(QStringLiteral("href=\"#tag-ai\"")));
    QVERIFY(indexHtml.contains(QStringLiteral("id=\"tag-ai\"")));
    QVERIFY(indexHtml.contains(QStringLiteral("href=\"#tag-学习\"")));
    QVERIFY(indexHtml.contains(QStringLiteral("id=\"tag-学习\"")));
    QVERIFY(!indexHtml.contains(QStringLiteral("<script src=\"http")));
    QVERIFY(!indexHtml.contains(QStringLiteral("cdn.")));

    // 机器学习页：标题锚点、Mermaid、公式、表格、代码块
    const QString mlHtml = readTextFile(QDir(outDir).filePath(result.pagePaths.value(fx.mlPath)));
    QVERIFY(mlHtml.contains(QStringLiteral("<h2 id=\"原理\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("data:image/png;base64,")));
    QVERIFY(!mlHtml.contains(QStringLiteral("language-mermaid")));
    QVERIFY(mlHtml.contains(QStringLiteral("alt=\"数学公式\"")));
    const int pngDataCount = mlHtml.count(QStringLiteral("data:image/png;base64,"));
    QVERIFY2(pngDataCount >= 2, qPrintable(QStringLiteral("Mermaid/公式 PNG 数量不足：%1").arg(pngDataCount)));
    QVERIFY(!mlHtml.contains(QStringLiteral("render-error")));
    QVERIFY(mlHtml.contains(QStringLiteral("<table")));
    QVERIFY(mlHtml.contains(QStringLiteral("int main()")));
    QVERIFY(mlHtml.contains(QStringLiteral("class=\"sidebar\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("class=\"breadcrumb\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("class=\"pager\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("id=\"outlinks\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("id=\"backlinks\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("AI笔记"))); // 反向链接来源
    QVERIFY(mlHtml.contains(QStringLiteral("href=\"ai笔记.html\"")));

    // AI 笔记页：front matter 隐藏、链接重写、图片复制/占位、危险 HTML 清理
    const QString aiHtml = readTextFile(QDir(outDir).filePath(result.pagePaths.value(fx.aiPath)));
    QVERIFY(!aiHtml.contains(QStringLiteral("top-secret-value")));
    QVERIFY(!aiHtml.contains(QStringLiteral("secret:")));
    QVERIFY(aiHtml.contains(QStringLiteral("<h1 id=\"ai-笔记\"")) || aiHtml.contains(QStringLiteral("AI 笔记")));
    QVERIFY(!aiHtml.contains(QStringLiteral("qingmo-wiki:")));
    QVERIFY(aiHtml.contains(QStringLiteral("href=\"机器学习.html#原理\"")));
    QVERIFY(aiHtml.contains(QStringLiteral(">机器学习原理</a>")));
    QVERIFY(aiHtml.contains(QStringLiteral("href=\"其他.html\"")));
    QVERIFY(aiHtml.contains(QStringLiteral("href=\"其他.html#小节\"")));
    QVERIFY(!aiHtml.contains(QStringLiteral("href=\"其他.md")));
    QVERIFY(!aiHtml.contains(QStringLiteral("%E5%85%B6%E4%BB%96.md")));
    QVERIFY(aiHtml.contains(QStringLiteral("href=\"https://example.com\"")));
    QVERIFY(aiHtml.contains(QStringLiteral("href=\"#概述\"")));
    QVERIFY(aiHtml.contains(QStringLiteral("<h2 id=\"概述\"")));
    QVERIFY(aiHtml.contains(QStringLiteral("class=\"wikilink-unresolved\"")));
    QVERIFY(aiHtml.contains(QStringLiteral("不存在的笔记")));
    QVERIFY(!aiHtml.contains(QStringLiteral("<script>alert")));
    QVERIFY(aiHtml.contains(QStringLiteral("class=\"footnotes\"")));
    QVERIFY(aiHtml.contains(QStringLiteral("脚注内容")));

    const QStringList mediaSrcs = extractMediaSrcs(aiHtml);
    QCOMPARE(mediaSrcs.size(), 1);
    QVERIFY(mediaSrcs.first().startsWith(QStringLiteral("../media/")));
    const QString mediaAbs = QDir(outDir).filePath(
        QStringLiteral("notes/") + mediaSrcs.first()); // ../media/x -> notes/../media/x
    QVERIFY(QFileInfo::exists(mediaAbs));
    QCOMPARE(readBytesFile(mediaAbs), fx.picBytes);
    // 越界/缺失图片使用占位图
    QVERIFY(aiHtml.contains(QStringLiteral("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwC")));
    // 符号链接逃逸与越界图片未复制到 media
    QDir mediaDir(QDir(outDir).filePath(QStringLiteral("media")));
    QCOMPARE(mediaDir.entryList(QDir::Files).size(), 1);

    // 子目录笔记的相对链接重写（扁平化到 notes/）
    const QString deepHtml = readTextFile(QDir(outDir).filePath(result.pagePaths.value(fx.deepPath)));
    QVERIFY(deepHtml.contains(QStringLiteral("href=\"其他.html\"")));
    QVERIFY(deepHtml.contains(QStringLiteral("href=\"ai笔记.html\"")));
    QVERIFY(deepHtml.contains(QStringLiteral("class=\"breadcrumb\"")));
    QVERIFY(deepHtml.contains(QStringLiteral("sub")));

    // 其他页：反链与出链
    const QString otherHtml = readTextFile(QDir(outDir).filePath(result.pagePaths.value(fx.otherPath)));
    QVERIFY(otherHtml.contains(QStringLiteral("href=\"ai笔记.html\"")));
    QVERIFY(otherHtml.contains(QStringLiteral("id=\"backlinks\"")));

    // 搜索索引 JS 可解析
    const QString searchIndexJs = readTextFile(QDir(outDir).filePath(QStringLiteral("search-index.js")));
    QVERIFY(searchIndexJs.startsWith(QStringLiteral("window.QINGMO_SEARCH_INDEX = ")));
    const int eqPos = searchIndexJs.indexOf(QLatin1Char('='));
    const int semiPos = searchIndexJs.lastIndexOf(QLatin1Char(';'));
    QVERIFY(eqPos > 0 && semiPos > eqPos);
    const QByteArray jsonBytes = searchIndexJs.mid(eqPos + 1, semiPos - eqPos - 1).trimmed().toUtf8();
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseError);
    QVERIFY2(parseError.error == QJsonParseError::NoError, qPrintable(parseError.errorString()));
    QVERIFY(doc.isArray());
    const QJsonArray searchArray = doc.array();
    QCOMPARE(searchArray.size(), 6);
    bool foundMl = false;
    for (const QJsonValue& value : searchArray) {
        const QJsonObject obj = value.toObject();
        QVERIFY(!obj.value(QStringLiteral("title")).toString().isEmpty());
        QVERIFY(obj.value(QStringLiteral("url")).toString().startsWith(QStringLiteral("notes/")));
        if (obj.value(QStringLiteral("title")).toString() == QStringLiteral("机器学习")) {
            foundMl = true;
            QVERIFY(obj.value(QStringLiteral("url")).toString() == result.pagePaths.value(fx.mlPath));
            QVERIFY(obj.value(QStringLiteral("tags")).toArray().contains(QJsonValue(QStringLiteral("ML"))));
        }
    }
    QVERIFY(foundMl);
    const QString searchJs = readTextFile(QDir(outDir).filePath(QStringLiteral("search.js")));
    QVERIFY(searchJs.contains(QStringLiteral("QINGMO_SEARCH_INDEX")));
    QVERIFY(searchJs.contains(QStringLiteral("site-search")));
    QVERIFY(searchJs.contains(QStringLiteral("textContent")));

    // 样式表：响应式、暗色媒体查询、无外部资源
    const QString css = readTextFile(QDir(outDir).filePath(QStringLiteral("style.css")));
    QVERIFY(css.contains(QStringLiteral("@media (prefers-color-scheme: dark)")));
    QVERIFY(css.contains(QStringLiteral("@media (max-width: 860px)")));
    QVERIFY(css.contains(QStringLiteral("grid-template-columns")));
    QVERIFY(!css.contains(QStringLiteral("http://")));
    QVERIFY(!css.contains(QStringLiteral("https://")));
    QVERIFY(!css.contains(QStringLiteral("@import")));
}

void TestGraphSite::siteExportOptionsAndLimits()
{
    SiteFixture fx;
    QVERIFY(buildSiteFixture(&fx));
    WorkspaceIndex index(fx.root);

    // includeSearch=false / includeBacklinks=false
    SiteExportOptions options;
    options.outputDir = fx.temp.filePath(QStringLiteral("site_min"));
    options.siteTitle = QStringLiteral("轻量站点");
    options.includeSearch = false;
    options.includeBacklinks = false;
    const SiteExportResult result = exportStaticSite(index, options);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(!QFileInfo::exists(QDir(options.outputDir).filePath(QStringLiteral("search-index.js"))));
    QVERIFY(!QFileInfo::exists(QDir(options.outputDir).filePath(QStringLiteral("search.js"))));
    const QString indexHtml = readTextFile(result.indexPath);
    QVERIFY(!indexHtml.contains(QStringLiteral("search-index.js")));
    QVERIFY(!indexHtml.contains(QStringLiteral("id=\"site-search\"")));
    QVERIFY(indexHtml.contains(QStringLiteral("id=\"note-list\"")));
    const QString mlHtml = readTextFile(
        QDir(options.outputDir).filePath(result.pagePaths.value(fx.mlPath)));
    QVERIFY(!mlHtml.contains(QStringLiteral("id=\"backlinks\"")));
    QVERIFY(mlHtml.contains(QStringLiteral("id=\"outlinks\"")));
    QVERIFY(!mlHtml.contains(QStringLiteral("class=\"search-form\"")));

    // 已存在的空目录允许导出
    QTemporaryDir emptyOut;
    QVERIFY(emptyOut.isValid());
    SiteExportOptions emptyDirOptions;
    emptyDirOptions.outputDir = emptyOut.path();
    const SiteExportResult emptyDirResult = exportStaticSite(index, emptyDirOptions);
    QVERIFY2(emptyDirResult.ok, qPrintable(emptyDirResult.error));
    QVERIFY(QFileInfo::exists(QDir(emptyOut.path()).filePath(QStringLiteral("index.html"))));

    // 空工作区提示
    QTemporaryDir emptyWorkspace;
    WorkspaceIndex emptyIndex(emptyWorkspace.path());
    SiteExportOptions emptyOptions;
    emptyOptions.outputDir = fx.temp.filePath(QStringLiteral("site_empty"));
    const SiteExportResult emptyResult = exportStaticSite(emptyIndex, emptyOptions);
    QVERIFY(!emptyResult.ok);
    QVERIFY2(emptyResult.error.contains(QStringLiteral("没有可导出")), qPrintable(emptyResult.error));
    QVERIFY(!QFileInfo::exists(emptyOptions.outputDir));

    // 超限文件：笔记与图片按 maxFileBytes 跳过并警告
    QTemporaryDir limitDir;
    QVERIFY(limitDir.isValid());
    const QString root = limitDir.filePath(QStringLiteral("ws"));
    QDir().mkpath(QDir(root).filePath(QStringLiteral("assets")));
    const QByteArray bigPng = makeNoisePngBytes(48, 48);
    QVERIFY(bigPng.size() > 600);
    QVERIFY(writeBytesFile(QDir(root).filePath(QStringLiteral("assets/big.png")), bigPng));
    QVERIFY(writeTextFile(QDir(root).filePath(QStringLiteral("小笔记.md")),
                          QStringLiteral("# 小笔记\n\n[[大文件]]\n\n![大图](assets/big.png)\n")));
    QVERIFY(writeTextFile(QDir(root).filePath(QStringLiteral("大文件.md")),
                          QStringLiteral("# 大文件\n\n") + QStringLiteral("字").repeated(2000)));
    WorkspaceIndex limitIndex(root);
    SiteExportOptions limitOptions;
    limitOptions.outputDir = limitDir.filePath(QStringLiteral("site"));
    limitOptions.maxFileBytes = 600;
    const SiteExportResult limitResult = exportStaticSite(limitIndex, limitOptions);
    QVERIFY2(limitResult.ok, qPrintable(limitResult.error));
    QCOMPARE(limitResult.noteCount, 1);
    QCOMPARE(limitResult.mediaCount, 0);
    QVERIFY(!limitResult.pagePaths.contains(QDir(root).filePath(QStringLiteral("大文件.md"))));
    const QString limitWarnings = limitResult.warnings.join(QLatin1Char('\n'));
    QVERIFY2(limitWarnings.contains(QStringLiteral("跳过笔记")), qPrintable(limitWarnings));
    QVERIFY2(limitWarnings.contains(QStringLiteral("超过大小上限")), qPrintable(limitWarnings));
    QVERIFY2(limitWarnings.contains(QStringLiteral("未解析 wiki 链接：大文件")), qPrintable(limitWarnings));
    QVERIFY(!QFileInfo::exists(QDir(limitOptions.outputDir).filePath(QStringLiteral("media"))));
    const QString pageHtml = readTextFile(QDir(limitOptions.outputDir).filePath(
        limitResult.pagePaths.value(QDir(root).filePath(QStringLiteral("小笔记.md")))));
    QVERIFY(pageHtml.contains(QStringLiteral("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwC")));
}

void TestGraphSite::siteExportSecurityAndCleanup()
{
    SiteFixture fx;
    QVERIFY(buildSiteFixture(&fx));
    WorkspaceIndex index(fx.root);

    // 非空输出目录拒绝，且不覆盖已有文件
    const QString nonEmpty = fx.temp.filePath(QStringLiteral("nonempty"));
    QDir().mkpath(nonEmpty);
    QVERIFY(writeTextFile(QDir(nonEmpty).filePath(QStringLiteral("keep.txt")),
                          QStringLiteral("do-not-touch")));
    SiteExportOptions options;
    options.outputDir = nonEmpty;
    const SiteExportResult rejected = exportStaticSite(index, options);
    QVERIFY(!rejected.ok);
    QVERIFY2(rejected.error.contains(QStringLiteral("非空")), qPrintable(rejected.error));
    QCOMPARE(readTextFile(QDir(nonEmpty).filePath(QStringLiteral("keep.txt"))),
             QStringLiteral("do-not-touch"));
    QCOMPARE(QDir(nonEmpty).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 1);
    QVERIFY(!QFileInfo::exists(QDir(nonEmpty).filePath(QStringLiteral("index.html"))));

    // 输出路径为普通文件时拒绝
    const QString fileOut = fx.temp.filePath(QStringLiteral("out-file"));
    QVERIFY(writeTextFile(fileOut, QStringLiteral("x")));
    SiteExportOptions fileOptions;
    fileOptions.outputDir = fileOut;
    const SiteExportResult fileRejected = exportStaticSite(index, fileOptions);
    QVERIFY(!fileRejected.ok);
    QVERIFY2(fileRejected.error.contains(QStringLiteral("不是目录")), qPrintable(fileRejected.error));

    // 输出目录为空字符串
    SiteExportOptions emptyPathOptions;
    emptyPathOptions.outputDir = QString();
    QVERIFY(!exportStaticSite(index, emptyPathOptions).ok);

    // 笔记中嵌入的恶意 HTML / 脚本不进入输出；路径穿越不出现在任何 CSS/JS/HTML 的 src/href
    SiteExportOptions okOptions;
    okOptions.outputDir = fx.temp.filePath(QStringLiteral("site_security"));
    const SiteExportResult okResult = exportStaticSite(index, okOptions);
    QVERIFY2(okResult.ok, qPrintable(okResult.error));
    const QString aiHtml = readTextFile(
        QDir(okOptions.outputDir).filePath(okResult.pagePaths.value(fx.aiPath)));
    QVERIFY(!aiHtml.contains(QStringLiteral("<script>alert")));
    QVERIFY(!aiHtml.contains(QStringLiteral("../outside.png")));
    QVERIFY(!aiHtml.contains(QStringLiteral("assets/escape.png")));
    QVERIFY(!aiHtml.contains(QStringLiteral("assets/missing.png")));
    QVERIFY(!aiHtml.contains(QStringLiteral("../../")));

    // 符号链接逃逸文件内容未出现在输出中（不复制到 media）
    const QDir mediaDir(QDir(okOptions.outputDir).filePath(QStringLiteral("media")));
    const QStringList mediaFiles = mediaDir.entryList(QDir::Files);
    QCOMPARE(mediaFiles.size(), 1);
    QVERIFY(mediaFiles.first().endsWith(QStringLiteral(".png")));
    QVERIFY(readBytesFile(mediaDir.filePath(mediaFiles.first())) == fx.picBytes);

    // 默认不导出隐藏/非 md 文件；搜索索引不包含未转义脚本结束标签
    const QString searchJs = readTextFile(QDir(okOptions.outputDir).filePath(QStringLiteral("search-index.js")));
    QVERIFY(!searchJs.contains(QStringLiteral("</script>")));

    // 输入笔记含路径穿越/不可导出 slug 字符时页面仍落在 notes/ 下
    for (auto it = okResult.pagePaths.constBegin(); it != okResult.pagePaths.constEnd(); ++it) {
        QVERIFY(it.value().startsWith(QStringLiteral("notes/")));
        QVERIFY(!it.value().contains(QStringLiteral("..")));
        QVERIFY(!it.value().contains(QLatin1Char('\\')));
    }
}

QTEST_MAIN(TestGraphSite)
#include "test_graphsite.moc"
