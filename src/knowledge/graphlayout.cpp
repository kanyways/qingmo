// QingMo - 知识图谱数据构建与确定性力导向布局实现
#include "knowledge/graphlayout.h"

#include "knowledge/workspaceindex.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace qingmo {

namespace {

/** 黄金角（弧度），用于确定性螺旋初始布局。 */
constexpr double kGoldenAngle = 2.399963229728653;
/** 力导向迭代上限与节点规模阈值（性能保护）。 */
constexpr int kLargeGraphThreshold = 250;
constexpr int kHugeGraphThreshold = 400;
constexpr int kLargeGraphIterations = 100;
constexpr int kHugeGraphIterations = 70;

/** 简单确定性线性同余伪随机数生成器（仅用于初始位置微抖动）。 */
struct DeterministicRng {
    quint32 state;

    explicit DeterministicRng(quint32 seed)
        : state(seed == 0 ? 0x9E3779B9u : seed)
    {
    }

    quint32 next()
    {
        state = state * 1664525u + 1013904223u;
        return state;
    }

    /** 返回 [0, 1) 的确定性双精度数。 */
    double unit()
    {
        return static_cast<double>(next() >> 8) / 16777216.0;
    }
};

/** 去掉路径末尾 Markdown 扩展名（与 WorkspaceIndex 保持一致）。 */
QString stripMarkdownExtension(QString path)
{
    static const QStringList kExtensions = {
        QStringLiteral(".markdown"),
        QStringLiteral(".mdown"),
        QStringLiteral(".mkd"),
        QStringLiteral(".md")
    };
    for (int i = 0; i < kExtensions.size(); ++i) {
        const QString& ext = kExtensions.at(i);
        if (path.size() > ext.size() && path.endsWith(ext, Qt::CaseInsensitive)) {
            path.chop(ext.size());
            return path;
        }
    }
    return path;
}

/** 计算相对根目录去扩展名的路径；不在根目录下返回空。 */
QString relativePathNoExt(const QString& root, const QString& absPath)
{
    if (root.isEmpty()) {
        return QString();
    }
    QString rel = QDir(root).relativeFilePath(absPath);
    rel = QDir::fromNativeSeparators(rel);
    if (rel.isEmpty() || rel == QStringLiteral("..") || rel.startsWith(QStringLiteral("../"))
        || QDir::isAbsolutePath(rel)) {
        return QString();
    }
    return stripMarkdownExtension(rel);
}

/** 多个同名候选时优先来源文件同目录，其次路径字典序最小。 */
QString pickPreferredPath(QStringList paths, const QString& fromPath)
{
    if (paths.isEmpty()) {
        return QString();
    }
    paths.sort();
    if (!fromPath.isEmpty()) {
        const QString fromDir = QDir::cleanPath(QFileInfo(fromPath).absolutePath());
        for (int i = 0; i < paths.size(); ++i) {
            if (QDir::cleanPath(QFileInfo(paths.at(i)).absolutePath()) == fromDir) {
                return paths.at(i);
            }
        }
    }
    return paths.first();
}

/**
 * 快照内 wiki 链接解析器：与 WorkspaceIndex::resolveLinkTarget 规则保持一致。
 * 供不持有索引对象的调用方（buildGraphFromSnapshot）使用。
 */
class SnapshotLinkResolver
{
public:
    explicit SnapshotLinkResolver(const WorkspaceSnapshot& snapshot)
        : snapshot_(snapshot)
    {
        const QString root = QDir::cleanPath(snapshot.root);
        for (QMap<QString, NoteMeta>::const_iterator it = snapshot.notes.constBegin();
             it != snapshot.notes.constEnd(); ++it) {
            const QString& path = it.key();
            const NoteMeta& meta = it.value();
            const QString stem = QFileInfo(path).completeBaseName();
            const QString stemKey = stem.toLower();
            if (!stemKey.isEmpty()) {
                stemIndex_[stemKey].append(path);
                if (!titleIndex_.contains(stemKey)) {
                    titleIndex_.insert(stemKey, path);
                }
            }
            const QString titleKey = meta.title.trimmed().toLower();
            if (!titleKey.isEmpty() && !titleIndex_.contains(titleKey)) {
                titleIndex_.insert(titleKey, path);
            }
            const QString relKey = relativePathNoExt(root, path).toLower();
            if (!relKey.isEmpty() && !titleIndex_.contains(relKey)) {
                titleIndex_.insert(relKey, path);
            }
        }
    }

    QString resolve(const QString& target, const QString& fromPath) const
    {
        QString text = target.trimmed();
        if (text.isEmpty()) {
            return QString();
        }
        text = stripMarkdownExtension(text);
        if (text.isEmpty()) {
            return QString();
        }
        const bool noSlash = !text.contains(QLatin1Char('/')) && !text.contains(QLatin1Char('\\'));
        const QString root = QDir::cleanPath(snapshot_.root);
        QStringList candidates;
        if (QDir::isAbsolutePath(text)) {
            candidates.append(QDir::cleanPath(text));
            if (!root.isEmpty()) {
                QString rel = text;
                while (rel.startsWith(QLatin1Char('/'))) {
                    rel.remove(0, 1);
                }
                if (!rel.isEmpty()) {
                    candidates.append(QDir::cleanPath(root + QLatin1Char('/') + rel));
                }
            }
        } else if (noSlash) {
            if (!fromPath.isEmpty()) {
                const QString fromDir = QFileInfo(fromPath).absolutePath();
                candidates.append(QDir::cleanPath(fromDir + QLatin1Char('/') + text));
            }
            if (!root.isEmpty()) {
                candidates.append(QDir::cleanPath(root + QLatin1Char('/') + text));
            }
        } else {
            if (!root.isEmpty()) {
                candidates.append(QDir::cleanPath(root + QLatin1Char('/') + text));
            }
            if (!fromPath.isEmpty()) {
                const QString fromDir = QFileInfo(fromPath).absolutePath();
                candidates.append(QDir::cleanPath(fromDir + QLatin1Char('/') + text));
            }
        }
        for (int i = 0; i < candidates.size(); ++i) {
            const QString found = findNotePath(candidates.at(i));
            if (!found.isEmpty()) {
                return found;
            }
        }

        const QString key = text.toLower();
        if (noSlash) {
            const QStringList stems = stemIndex_.value(key);
            if (!stems.isEmpty()) {
                return pickPreferredPath(stems, fromPath);
            }
        }
        const QHash<QString, QString>::const_iterator tit = titleIndex_.constFind(key);
        if (tit != titleIndex_.constEnd() && snapshot_.notes.contains(tit.value())) {
            return tit.value();
        }
        if (noSlash) {
            QStringList matches;
            for (QMap<QString, NoteMeta>::const_iterator it = snapshot_.notes.constBegin();
                 it != snapshot_.notes.constEnd(); ++it) {
                if (QFileInfo(it.key()).completeBaseName().compare(text, Qt::CaseInsensitive) == 0) {
                    matches.append(it.key());
                }
            }
            if (!matches.isEmpty()) {
                return pickPreferredPath(matches, fromPath);
            }
        }
        return QString();
    }

private:
    QString findNotePath(const QString& candidate) const
    {
        if (candidate.isEmpty()) {
            return QString();
        }
        const QString clean = QDir::cleanPath(candidate);
        if (snapshot_.notes.contains(clean)) {
            return clean;
        }
        static const QStringList kExtensions = {
            QStringLiteral(".md"),
            QStringLiteral(".markdown"),
            QStringLiteral(".mdown"),
            QStringLiteral(".mkd")
        };
        for (int i = 0; i < kExtensions.size(); ++i) {
            const QString form = clean + kExtensions.at(i);
            if (snapshot_.notes.contains(form)) {
                return form;
            }
        }
        return QString();
    }

    const WorkspaceSnapshot& snapshot_;
    QHash<QString, QString> titleIndex_;
    QHash<QString, QStringList> stemIndex_;
};

/** 使用自定义解析函数构建图数据（保证索引与快照两条路径生成逻辑一致）。 */
template <typename Resolver>
GraphData buildGraph(const WorkspaceSnapshot& snapshot, const GraphBuildOptions& options,
                     Resolver&& resolve)
{
    GraphData data;
    QHash<QString, int> pathToIndex;
    pathToIndex.reserve(snapshot.notes.size());

    for (QMap<QString, NoteMeta>::const_iterator it = snapshot.notes.constBegin();
         it != snapshot.notes.constEnd(); ++it) {
        const QString& path = it.key();
        const NoteMeta& meta = it.value();
        GraphNode node;
        node.id = path;
        node.title = meta.title.trimmed().isEmpty() ? QFileInfo(path).completeBaseName()
                                                    : meta.title;
        node.path = path;
        node.tags = meta.tags;
        node.unresolved = false;
        pathToIndex.insert(path, data.nodes.size());
        data.nodes.append(node);
    }

    struct PendingUnresolved {
        int sourceIndex;
        QString target;
    };
    QVector<PendingUnresolved> pendingUnresolved;
    QSet<QString> unresolvedTargets;

    for (QMap<QString, NoteMeta>::const_iterator it = snapshot.notes.constBegin();
         it != snapshot.notes.constEnd(); ++it) {
        const QString& path = it.key();
        const NoteMeta& meta = it.value();
        const int sourceIndex = pathToIndex.value(path, -1);
        if (sourceIndex < 0) {
            continue;
        }
        for (int i = 0; i < meta.links.size(); ++i) {
            const WikiLink& link = meta.links.at(i);
            const QString targetPath = resolve(link.target, path);
            if (!targetPath.isEmpty() && pathToIndex.contains(targetPath)) {
                const int targetIndex = pathToIndex.value(targetPath);
                if (sourceIndex == targetIndex && !options.includeSelfLinks) {
                    continue;
                }
                GraphEdge edge;
                edge.source = sourceIndex;
                edge.target = targetIndex;
                edge.unresolved = false;
                edge.weight = 1;
                data.edges.append(edge);
                continue;
            }
            if (!options.includeUnresolved) {
                continue;
            }
            const QString targetText = link.target.trimmed();
            if (targetText.isEmpty()) {
                continue;
            }
            pendingUnresolved.append({sourceIndex, targetText});
            unresolvedTargets.insert(targetText);
        }
    }

    if (!pendingUnresolved.isEmpty()) {
        QStringList sortedTargets = unresolvedTargets.values();
        sortedTargets.sort();
        QHash<QString, int> unresolvedIndex;
        unresolvedIndex.reserve(sortedTargets.size());
        for (int i = 0; i < sortedTargets.size(); ++i) {
            const QString& target = sortedTargets.at(i);
            GraphNode node;
            node.id = QStringLiteral("unresolved:") + target;
            node.title = target;
            node.path.clear();
            node.unresolved = true;
            unresolvedIndex.insert(target, data.nodes.size());
            data.nodes.append(node);
        }
        for (int i = 0; i < pendingUnresolved.size(); ++i) {
            const int targetIndex = unresolvedIndex.value(pendingUnresolved.at(i).target, -1);
            if (targetIndex < 0) {
                continue;
            }
            GraphEdge edge;
            edge.source = pendingUnresolved.at(i).sourceIndex;
            edge.target = targetIndex;
            edge.unresolved = true;
            edge.weight = 1;
            data.edges.append(edge);
        }
    }

    // 统计连接度：非自环边两端各 +1，自环边计 1。
    for (int i = 0; i < data.edges.size(); ++i) {
        const GraphEdge& edge = data.edges.at(i);
        if (edge.source < 0 || edge.source >= data.nodes.size() || edge.target < 0
            || edge.target >= data.nodes.size()) {
            continue;
        }
        if (edge.source == edge.target) {
            data.nodes[edge.source].degree += 1;
        } else {
            data.nodes[edge.source].degree += 1;
            data.nodes[edge.target].degree += 1;
        }
    }
    return data;
}

/** 沿给定轴把两个节点推开，保证最小间距。 */
void separatePair(QPointF* a, QPointF* b, double minDist, int seedA, int seedB)
{
    double dx = b->x() - a->x();
    double dy = b->y() - a->y();
    double d2 = dx * dx + dy * dy;
    if (d2 >= minDist * minDist) {
        return;
    }
    double d = std::sqrt(d2);
    if (d < 1e-6) {
        // 完全重合时使用确定性方向，避免除零与随机抖动
        const double angle = static_cast<double>((seedA * 31 + seedB * 17) % 360) * 0.0174532925;
        dx = std::cos(angle);
        dy = std::sin(angle);
        d = 1.0;
    }
    const double nx = dx / d;
    const double ny = dy / d;
    const double push = (minDist - d) * 0.5;
    a->rx() -= nx * push;
    a->ry() -= ny * push;
    b->rx() += nx * push;
    b->ry() += ny * push;
}

} // namespace

GraphData buildGraphFromIndex(const WorkspaceIndex& index, const GraphBuildOptions& options)
{
    const WorkspaceSnapshot& snapshot = index.snapshot();
    return buildGraph(snapshot, options, [&index](const QString& target, const QString& fromPath) {
        return index.resolveLinkTarget(target, fromPath);
    });
}

GraphData buildGraphFromSnapshot(const WorkspaceSnapshot& snapshot, const GraphBuildOptions& options)
{
    const SnapshotLinkResolver resolver(snapshot);
    return buildGraph(snapshot, options, [&resolver](const QString& target, const QString& fromPath) {
        return resolver.resolve(target, fromPath);
    });
}

GraphLayoutResult layoutGraph(const QVector<GraphNode>& nodes, const QVector<GraphEdge>& edges,
                              const GraphLayoutOptions& options)
{
    GraphLayoutResult result;
    result.totalNodes = nodes.size();
    const int maxNodes = qMax(1, options.maxNodes);

    // ---- 节点上限裁剪（按连接度降序、原索引升序保留） ----
    QVector<int> keepIndices;
    if (nodes.size() > maxNodes) {
        QVector<int> fullDegree(nodes.size(), 0);
        for (int i = 0; i < edges.size(); ++i) {
            const GraphEdge& edge = edges.at(i);
            if (edge.source < 0 || edge.source >= nodes.size() || edge.target < 0
                || edge.target >= nodes.size()) {
                continue;
            }
            if (edge.source == edge.target) {
                fullDegree[edge.source] += 1;
            } else {
                fullDegree[edge.source] += 1;
                fullDegree[edge.target] += 1;
            }
        }
        QVector<int> order(nodes.size());
        for (int i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::stable_sort(order.begin(), order.end(), [&fullDegree](int a, int b) {
            if (fullDegree.at(a) != fullDegree.at(b)) {
                return fullDegree.at(a) > fullDegree.at(b);
            }
            return a < b;
        });
        keepIndices = order.mid(0, maxNodes);
        std::sort(keepIndices.begin(), keepIndices.end());
        result.truncatedNodes = nodes.size() - maxNodes;
    } else {
        keepIndices.reserve(nodes.size());
        for (int i = 0; i < nodes.size(); ++i) {
            keepIndices.append(i);
        }
    }

    QVector<int> oldToNew(nodes.size(), -1);
    result.nodes.reserve(keepIndices.size());
    for (int i = 0; i < keepIndices.size(); ++i) {
        const int oldIndex = keepIndices.at(i);
        oldToNew[oldIndex] = i;
        GraphNode node = nodes.at(oldIndex);
        node.degree = 0;
        node.position = QPointF(0.0, 0.0);
        result.nodes.append(node);
    }

    for (int i = 0; i < edges.size(); ++i) {
        const GraphEdge& edge = edges.at(i);
        if (edge.source < 0 || edge.source >= nodes.size() || edge.target < 0
            || edge.target >= nodes.size()) {
            continue;
        }
        const int newSource = oldToNew.at(edge.source);
        const int newTarget = oldToNew.at(edge.target);
        if (newSource < 0 || newTarget < 0) {
            ++result.truncatedEdges;
            continue;
        }
        GraphEdge mapped = edge;
        mapped.source = newSource;
        mapped.target = newTarget;
        result.edges.append(mapped);
    }

    // 重新统计裁剪后的度数
    for (int i = 0; i < result.edges.size(); ++i) {
        const GraphEdge& edge = result.edges.at(i);
        if (edge.source == edge.target) {
            result.nodes[edge.source].degree += 1;
        } else {
            result.nodes[edge.source].degree += 1;
            result.nodes[edge.target].degree += 1;
        }
    }

    const int n = result.nodes.size();
    if (n == 0) {
        result.bounds = QRectF();
        return result;
    }

    // ---- 拆分连接节点与孤立节点 ----
    QVector<int> connected;
    QVector<int> isolated;
    for (int i = 0; i < n; ++i) {
        if (result.nodes.at(i).degree > 0) {
            connected.append(i);
        } else {
            isolated.append(i);
        }
    }

    const double k = qMax(10.0, options.idealLength);
    const double spacing = qMax(8.0, options.spacing);
    const double damping = qBound(0.0, options.damping, 1.0);
    const double gravity = qMax(0.0, options.gravity);

    // ---- 连接节点：确定性螺旋初始化 ----
    if (!connected.isEmpty()) {
        DeterministicRng rng(options.seed);
        for (int i = 0; i < connected.size(); ++i) {
            const int nodeIndex = connected.at(i);
            const double angle = i * kGoldenAngle + (rng.unit() - 0.5) * 0.25;
            const double radius = 0.45 * k * std::sqrt(static_cast<double>(i) + 1.0)
                * (1.0 + (rng.unit() - 0.5) * 0.2);
            result.nodes[nodeIndex].position = QPointF(radius * std::cos(angle),
                                                       radius * std::sin(angle));
        }

        int iterations = qMax(0, options.iterations);
        if (connected.size() > kHugeGraphThreshold) {
            iterations = qMin(iterations, kHugeGraphIterations);
        } else if (connected.size() > kLargeGraphThreshold) {
            iterations = qMin(iterations, kLargeGraphIterations);
        }

        const int nodeCount = n;
        QVector<QPointF> force(nodeCount, QPointF(0.0, 0.0));
        QVector<QPointF> velocity(nodeCount, QPointF(0.0, 0.0));
        const double initialTemp = qMax(options.width, options.height) * 0.10;
        const double finalTemp = 0.5;

        // 收集连接节点间的非自环边，避免每轮重复判断
        QVector<QPair<int, int>> attractedEdges;
        attractedEdges.reserve(result.edges.size());
        for (int i = 0; i < result.edges.size(); ++i) {
            const GraphEdge& edge = result.edges.at(i);
            if (edge.source != edge.target) {
                attractedEdges.append(qMakePair(edge.source, edge.target));
            }
        }

        for (int iter = 0; iter < iterations; ++iter) {
            const double t = iterations <= 1 ? 1.0
                                             : static_cast<double>(iter) / (iterations - 1);
            const double temp = initialTemp + (finalTemp - initialTemp) * t;
            for (int i = 0; i < nodeCount; ++i) {
                force[i] = QPointF(0.0, 0.0);
            }

            // 斥力（仅连接节点之间，O(N²)）
            for (int a = 0; a < connected.size(); ++a) {
                const int i = connected.at(a);
                const QPointF pi = result.nodes.at(i).position;
                for (int b = a + 1; b < connected.size(); ++b) {
                    const int j = connected.at(b);
                    const QPointF pj = result.nodes.at(j).position;
                    double dx = pi.x() - pj.x();
                    double dy = pi.y() - pj.y();
                    double d2 = dx * dx + dy * dy;
                    if (d2 < 1e-6) {
                        // 重合节点确定性分离
                        const double angle = static_cast<double>((i * 13 + j * 7) % 360) * 0.0174532925;
                        dx = std::cos(angle) * 0.01;
                        dy = std::sin(angle) * 0.01;
                        d2 = dx * dx + dy * dy;
                    }
                    const double d = std::sqrt(d2);
                    const double repulse = (k * k) / qMax(d, k * 0.15);
                    const double fx = (dx / d) * repulse;
                    const double fy = (dy / d) * repulse;
                    force[i].rx() += fx;
                    force[i].ry() += fy;
                    force[j].rx() -= fx;
                    force[j].ry() -= fy;
                }
            }

            // 引力（边）
            for (int e = 0; e < attractedEdges.size(); ++e) {
                const int u = attractedEdges.at(e).first;
                const int v = attractedEdges.at(e).second;
                double dx = result.nodes.at(v).position.x() - result.nodes.at(u).position.x();
                double dy = result.nodes.at(v).position.y() - result.nodes.at(u).position.y();
                const double d2 = dx * dx + dy * dy;
                if (d2 < 1e-6) {
                    continue;
                }
                const double d = std::sqrt(d2);
                const double attract = d2 / k;
                const double fx = (dx / d) * attract;
                const double fy = (dy / d) * attract;
                force[u].rx() += fx;
                force[u].ry() += fy;
                force[v].rx() -= fx;
                force[v].ry() -= fy;
            }

            // 重力 + 阻尼积分 + 温度限幅
            double maxMove = 0.0;
            for (int a = 0; a < connected.size(); ++a) {
                const int i = connected.at(a);
                QPointF& pos = result.nodes[i].position;
                force[i].rx() -= pos.x() * gravity;
                force[i].ry() -= pos.y() * gravity;
                velocity[i].rx() = (velocity[i].x() + force[i].x()) * damping;
                velocity[i].ry() = (velocity[i].y() + force[i].y()) * damping;
                double stepX = velocity[i].x();
                double stepY = velocity[i].y();
                const double speed = std::sqrt(stepX * stepX + stepY * stepY);
                if (speed > temp && speed > 1e-9) {
                    const double scale = temp / speed;
                    stepX *= scale;
                    stepY *= scale;
                    velocity[i] = QPointF(stepX, stepY);
                }
                pos.rx() += stepX;
                pos.ry() += stepY;
                maxMove = qMax(maxMove, qMax(std::fabs(stepX), std::fabs(stepY)));
            }
            if (maxMove < 0.05) {
                break;
            }
        }

        // 重叠松弛：确保连接节点间距不小于 spacing
        const double minDist = spacing;
        const int relaxationPasses = 24;
        for (int pass = 0; pass < relaxationPasses; ++pass) {
            bool moved = false;
            for (int a = 0; a < connected.size(); ++a) {
                const int i = connected.at(a);
                for (int b = a + 1; b < connected.size(); ++b) {
                    const int j = connected.at(b);
                    QPointF& pa = result.nodes[i].position;
                    QPointF& pb = result.nodes[j].position;
                    const double before = (pb.x() - pa.x()) * (pb.x() - pa.x())
                        + (pb.y() - pa.y()) * (pb.y() - pa.y());
                    if (before < minDist * minDist) {
                        separatePair(&pa, &pb, minDist, i, j);
                        moved = true;
                    }
                }
            }
            if (!moved) {
                break;
            }
        }

        // 连接节点包围盒居中到原点
        double minX = result.nodes.at(connected.first()).position.x();
        double maxX = minX;
        double minY = result.nodes.at(connected.first()).position.y();
        double maxY = minY;
        for (int a = 1; a < connected.size(); ++a) {
            const QPointF& p = result.nodes.at(connected.at(a)).position;
            minX = qMin(minX, p.x());
            maxX = qMax(maxX, p.x());
            minY = qMin(minY, p.y());
            maxY = qMax(maxY, p.y());
        }
        const QPointF center((minX + maxX) * 0.5, (minY + maxY) * 0.5);
        for (int a = 0; a < connected.size(); ++a) {
            result.nodes[connected.at(a)].position -= center;
        }
    }

    // ---- 孤立节点：网格排列（有连接图时置于下方，否则居中） ----
    if (!isolated.isEmpty()) {
        const double cell = qMax(spacing * 1.3, 52.0);
        const int count = isolated.size();
        const int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
        const int rows = (count + cols - 1) / cols;
        const double startX = -(cols - 1) * cell * 0.5;
        double startY = -(rows - 1) * cell * 0.5;
        if (!connected.isEmpty()) {
            double maxY = result.nodes.at(connected.first()).position.y();
            for (int a = 1; a < connected.size(); ++a) {
                maxY = qMax(maxY, result.nodes.at(connected.at(a)).position.y());
            }
            startY = maxY + spacing * 2.0;
        }
        for (int i = 0; i < count; ++i) {
            const int row = i / cols;
            const int col = i % cols;
            result.nodes[isolated.at(i)].position =
                QPointF(startX + col * cell, startY + row * cell);
        }
    }

    // ---- 合并包围盒居中并计算留白 ----
    double minX = result.nodes.first().position.x();
    double maxX = minX;
    double minY = result.nodes.first().position.y();
    double maxY = minY;
    for (int i = 1; i < n; ++i) {
        const QPointF& p = result.nodes.at(i).position;
        minX = qMin(minX, p.x());
        maxX = qMax(maxX, p.x());
        minY = qMin(minY, p.y());
        maxY = qMax(maxY, p.y());
    }
    const QPointF center((minX + maxX) * 0.5, (minY + maxY) * 0.5);
    const double margin = qMax(24.0, spacing);
    for (int i = 0; i < n; ++i) {
        result.nodes[i].position -= center;
    }
    result.bounds = QRectF(minX - center.x() - margin, minY - center.y() - margin,
                           (maxX - minX) + 2.0 * margin, (maxY - minY) + 2.0 * margin);
    return result;
}

double graphNodeRadius(const GraphNode& node)
{
    if (node.unresolved) {
        return 5.0;
    }
    const double d = static_cast<double>(qMax(0, node.degree));
    return qBound(5.0, 6.0 + 2.2 * std::sqrt(d), 16.0);
}

QPointF GraphTransform::worldToScreen(const QPointF& world, const QSizeF& viewport) const
{
    const QPointF center(viewport.width() * 0.5, viewport.height() * 0.5);
    return center + pan + world * zoom;
}

QPointF GraphTransform::screenToWorld(const QPointF& screen, const QSizeF& viewport) const
{
    const QPointF center(viewport.width() * 0.5, viewport.height() * 0.5);
    if (zoom <= 0.0 || !std::isfinite(zoom)) {
        return QPointF(0.0, 0.0);
    }
    return (screen - center - pan) / zoom;
}

void GraphTransform::panBy(const QPointF& delta)
{
    pan += delta;
}

bool GraphTransform::zoomAround(const QPointF& screenAnchor, const QSizeF& viewport, double factor,
                                double minZoom, double maxZoom)
{
    if (!(factor > 0.0) || !std::isfinite(factor) || !std::isfinite(screenAnchor.x())
        || !std::isfinite(screenAnchor.y())) {
        return false;
    }
    const double minZ = qMax(1e-4, minZoom);
    const double maxZ = qMax(minZ, maxZoom);
    const double target = qBound(minZ, zoom * factor, maxZ);
    if (qFuzzyCompare(target, zoom)) {
        return false;
    }
    const QPointF worldAnchor = screenToWorld(screenAnchor, viewport);
    zoom = target;
    const QPointF center(viewport.width() * 0.5, viewport.height() * 0.5);
    pan = screenAnchor - center - worldAnchor * zoom;
    return true;
}

bool GraphTransform::fit(const QRectF& worldBounds, const QSizeF& viewport, double padding,
                         double maxZoom, double minZoom)
{
    if (!worldBounds.isValid() || worldBounds.width() <= 1e-6 || worldBounds.height() <= 1e-6) {
        return false;
    }
    const double pad = qMax(0.0, padding);
    const double availW = viewport.width() - 2.0 * pad;
    const double availH = viewport.height() - 2.0 * pad;
    if (availW <= 1.0 || availH <= 1.0) {
        return false;
    }
    const double minZ = qMax(1e-4, minZoom);
    const double maxZ = qMax(minZ, maxZoom);
    double target = qMin(availW / worldBounds.width(), availH / worldBounds.height());
    if (!std::isfinite(target) || target <= 0.0) {
        return false;
    }
    target = qBound(minZ, target, maxZ);
    zoom = target;
    // 使包围盒中心对齐视口中心：center + pan + bounds.center * zoom = center
    pan = -(worldBounds.center() * zoom);
    return true;
}

QRectF GraphTransform::visibleWorldRect(const QSizeF& viewport) const
{
    if (viewport.width() <= 0.0 || viewport.height() <= 0.0) {
        return QRectF();
    }
    const QPointF topLeft = screenToWorld(QPointF(0.0, 0.0), viewport);
    const QPointF bottomRight = screenToWorld(QPointF(viewport.width(), viewport.height()), viewport);
    return QRectF(topLeft, bottomRight).normalized();
}

void GraphTransform::reset()
{
    pan = QPointF(0.0, 0.0);
    zoom = 1.0;
}

int hitTestGraphNode(const QVector<GraphNode>& nodes, const GraphTransform& transform,
                     const QSizeF& viewport, const QPointF& screenPos, double hitSlop)
{
    int bestIndex = -1;
    double bestDist2 = 0.0;
    for (int i = 0; i < nodes.size(); ++i) {
        const GraphNode& node = nodes.at(i);
        const QPointF screen = transform.worldToScreen(node.position, viewport);
        const double radius = graphNodeRadius(node) * transform.zoom + qMax(0.0, hitSlop);
        const double dx = screenPos.x() - screen.x();
        const double dy = screenPos.y() - screen.y();
        const double dist2 = dx * dx + dy * dy;
        if (dist2 <= radius * radius && (bestIndex < 0 || dist2 < bestDist2)) {
            bestIndex = i;
            bestDist2 = dist2;
        }
    }
    return bestIndex;
}

} // namespace qingmo
