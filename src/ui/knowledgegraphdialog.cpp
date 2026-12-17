// QingMo - 知识图谱自绘画布与对话框实现
#include "ui/knowledgegraphdialog.h"

#include "export/siteexporter.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace qingmo {

namespace {

/** 图谱视口缩放范围。 */
constexpr double kMinZoom = 0.10;
constexpr double kMaxZoom = 6.0;
/** 适应窗口时的最大缩放（避免小图被过度放大）。 */
constexpr double kFitMaxZoom = 1.35;
/** 标签绘制数量上限（性能保护）。 */
constexpr int kMaxLabels = 140;

QColor validColor(const QColor& color, const char* fallback)
{
    return color.isValid() ? color : QColor(QString::fromLatin1(fallback));
}

QColor withAlpha(const QColor& color, double alpha)
{
    QColor out = color;
    out.setAlphaF(qBound(0.0, alpha, 1.0));
    return out;
}

QColor canvasBackground(const Theme& theme)
{
    if (theme.editorBg.isValid()) {
        return theme.editorBg;
    }
    if (theme.previewBg.isValid()) {
        return theme.previewBg;
    }
    return theme.dark ? QColor(QStringLiteral("#0E1014")) : QColor(QStringLiteral("#FFFFFF"));
}

QColor warningColor(const Theme& theme)
{
    return theme.dark ? QColor(QStringLiteral("#FBBF24")) : QColor(QStringLiteral("#B45309"));
}

QColor searchRingColor(const Theme& theme)
{
    return theme.dark ? QColor(QStringLiteral("#FBBF24")) : QColor(QStringLiteral("#D97706"));
}

/** accent 底色上选择对比度更高的纯白或深墨文字（避免灰蒙蒙的中间色）。 */
QColor accentTextColor(const QColor& accent)
{
    const QColor white(QStringLiteral("#FFFFFF"));
    const QColor dark(QStringLiteral("#0F1115"));
    return contrastRatio(white, accent) >= contrastRatio(dark, accent) ? white : dark;
}

/** 详情面板富文本节点链接（显式 accent 颜色，避免深色主题下默认纯蓝不可读）。 */
QString richNodeLink(int nodeIndex, const QString& title, const QColor& accent)
{
    return QStringLiteral("<a href=\"qingmo-node:%1\" style=\"color:%2;\">%3</a>")
        .arg(nodeIndex)
        .arg(accent.name(), title.toHtmlEscaped());
}

/** 亮/暗主题下的节点分组调和色板。 */
QVector<QColor> graphPalette(bool dark)
{
    static const char* const kLight[] = {
        "#2563EB", "#0D9488", "#16A34A", "#D97706", "#DC2626",
        "#DB2777", "#7C3AED", "#4F46E5", "#0891B2", "#64748B"
    };
    static const char* const kDark[] = {
        "#60A5FA", "#2DD4BF", "#4ADE80", "#FBBF24", "#F87171",
        "#F472B6", "#A78BFA", "#818CF8", "#22D3EE", "#94A3B8"
    };
    QVector<QColor> colors;
    const int count = 10;
    for (int i = 0; i < count; ++i) {
        colors.append(QColor(QString::fromLatin1(dark ? kDark[i] : kLight[i])));
    }
    return colors;
}

/** 节点分组键：首个标签 -> 父文件夹名 -> 默认组。 */
QString groupKeyForNode(const GraphNode& node)
{
    if (node.unresolved) {
        return QStringLiteral("~unresolved");
    }
    for (int i = 0; i < node.tags.size(); ++i) {
        const QString tag = node.tags.at(i).trimmed();
        if (!tag.isEmpty()) {
            return QStringLiteral("tag:") + tag.toLower();
        }
    }
    if (!node.path.isEmpty()) {
        const QString folder = QFileInfo(node.path).dir().dirName();
        if (!folder.isEmpty()) {
            return QStringLiteral("dir:") + folder.toLower();
        }
    }
    return QStringLiteral("default");
}

/** 富文本转义（等价于 HTML 转义）。 */
QString richEscape(const QString& text)
{
    return text.toHtmlEscaped();
}

} // namespace

// ===========================================================================
// KnowledgeGraphCanvas
// ===========================================================================

KnowledgeGraphCanvas::KnowledgeGraphCanvas(QWidget* parent)
    : QWidget(parent)
    , theme_(makeTheme(ThemeKind::Light))
{
    setObjectName(QStringLiteral("KnowledgeGraphCanvas"));
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(400, 320);
    setCursor(Qt::ArrowCursor);
    setAccessibleName(QStringLiteral("知识图谱画布"));
    setToolTip(QStringLiteral(
        "滚轮缩放 · 拖动平移 · 单击选中节点 · 双击打开笔记 · +/- 缩放 · F 适应窗口 · R 重置"));
}

void KnowledgeGraphCanvas::setTheme(const Theme& theme)
{
    theme_ = theme;
    rebuildGroupColors();
    update();
}

void KnowledgeGraphCanvas::setGraphData(const GraphData& data, const GraphLayoutOptions& options)
{
    setLayoutResult(layoutGraph(data.nodes, data.edges, options));
}

void KnowledgeGraphCanvas::setLayoutResult(const GraphLayoutResult& result)
{
    layout_ = result;
    idToIndex_.clear();
    for (int i = 0; i < layout_.nodes.size(); ++i) {
        idToIndex_.insert(layout_.nodes.at(i).id, i);
    }
    selectedIndex_ = -1;
    hoveredIndex_ = -1;
    selectedNeighbors_.clear();
    rebuildGroupColors();
    recomputeSearchMatches();
    autoFitPending_ = true;
    if (isVisible() && width() > 0 && height() > 0 && !layout_.nodes.isEmpty()) {
        fitToWindow();
        autoFitPending_ = false;
    }
    update();
}

void KnowledgeGraphCanvas::setTransform(const GraphTransform& transform)
{
    if (!std::isfinite(transform.zoom) || transform.zoom <= 0.0
        || !std::isfinite(transform.pan.x()) || !std::isfinite(transform.pan.y())) {
        transform_.reset();
    } else {
        transform_ = transform;
    }
    autoFitPending_ = false;
    update();
    emit viewChanged();
}

void KnowledgeGraphCanvas::fitToWindow()
{
    if (layout_.nodes.isEmpty() || width() <= 0 || height() <= 0) {
        return;
    }
    if (transform_.fit(layout_.bounds, QSizeF(width(), height()), 44.0, kFitMaxZoom, 0.08)) {
        autoFitPending_ = false;
        update();
        emit viewChanged();
    }
}

void KnowledgeGraphCanvas::resetView()
{
    transform_.reset();
    autoFitPending_ = false;
    update();
    emit viewChanged();
}

void KnowledgeGraphCanvas::zoomBy(double factor, const QPointF& anchorWidgetPos)
{
    if (transform_.zoomAround(anchorWidgetPos, QSizeF(width(), height()), factor, kMinZoom,
                              kMaxZoom)) {
        autoFitPending_ = false;
        update();
        emit viewChanged();
    }
}

void KnowledgeGraphCanvas::centerOnNode(int nodeIndex)
{
    if (nodeIndex < 0 || nodeIndex >= layout_.nodes.size() || width() <= 0 || height() <= 0) {
        return;
    }
    transform_.pan = -(layout_.nodes.at(nodeIndex).position * transform_.zoom);
    autoFitPending_ = false;
    update();
    emit viewChanged();
}

void KnowledgeGraphCanvas::setSearchQuery(const QString& query)
{
    if (searchQuery_ == query) {
        return;
    }
    searchQuery_ = query;
    recomputeSearchMatches();
    if (!searchQuery_.trimmed().isEmpty()) {
        for (int i = 0; i < layout_.nodes.size(); ++i) {
            if (matchingIndices_.contains(i)) {
                centerOnNode(i);
                break;
            }
        }
    }
    update();
}

QStringList KnowledgeGraphCanvas::matchingNodeIds() const
{
    return matchingIds_;
}

void KnowledgeGraphCanvas::recomputeSearchMatches()
{
    matchingIndices_.clear();
    matchingIds_.clear();
    const QString query = searchQuery_.trimmed();
    if (!query.isEmpty()) {
        for (int i = 0; i < layout_.nodes.size(); ++i) {
            const GraphNode& node = layout_.nodes.at(i);
            bool matched = node.title.contains(query, Qt::CaseInsensitive)
                || node.path.contains(query, Qt::CaseInsensitive);
            if (!matched) {
                for (int t = 0; t < node.tags.size(); ++t) {
                    if (node.tags.at(t).contains(query, Qt::CaseInsensitive)) {
                        matched = true;
                        break;
                    }
                }
            }
            if (matched) {
                matchingIndices_.insert(i);
                matchingIds_.append(node.id);
            }
        }
    }
    emit searchMatchesChanged();
}

void KnowledgeGraphCanvas::setSelectedNodeIndex(int index)
{
    if (index < -1 || index >= layout_.nodes.size()) {
        index = -1;
    }
    if (selectedIndex_ == index) {
        return;
    }
    selectedIndex_ = index;
    rebuildSelectedNeighbors();
    update();
    emit nodeSelected(selectedIndex_);
}

void KnowledgeGraphCanvas::rebuildSelectedNeighbors()
{
    selectedNeighbors_.clear();
    if (selectedIndex_ < 0) {
        return;
    }
    for (int i = 0; i < layout_.edges.size(); ++i) {
        const GraphEdge& edge = layout_.edges.at(i);
        if (edge.source == edge.target) {
            continue;
        }
        if (edge.source == selectedIndex_) {
            selectedNeighbors_.insert(edge.target);
        } else if (edge.target == selectedIndex_) {
            selectedNeighbors_.insert(edge.source);
        }
    }
}

int KnowledgeGraphCanvas::indexForNodeId(const QString& id) const
{
    return idToIndex_.value(id, -1);
}

QString KnowledgeGraphCanvas::selectedNodeId() const
{
    if (selectedIndex_ < 0 || selectedIndex_ >= layout_.nodes.size()) {
        return QString();
    }
    return layout_.nodes.at(selectedIndex_).id;
}

QPointF KnowledgeGraphCanvas::nodeScreenPosition(int index) const
{
    if (index < 0 || index >= layout_.nodes.size()) {
        return QPointF(-1.0, -1.0);
    }
    return transform_.worldToScreen(layout_.nodes.at(index).position, QSizeF(width(), height()));
}

int KnowledgeGraphCanvas::hitTestAt(const QPointF& widgetPos) const
{
    return hitTestGraphNode(layout_.nodes, transform_, QSizeF(width(), height()), widgetPos, 4.0);
}

double KnowledgeGraphCanvas::nodeOpacityFactor(int index) const
{
    if (index == selectedIndex_ || index == hoveredIndex_) {
        return 1.0;
    }
    if (!matchingIndices_.isEmpty()) {
        return matchingIndices_.contains(index) ? 1.0 : 0.16;
    }
    if (selectedIndex_ >= 0) {
        return selectedNeighbors_.contains(index) ? 1.0 : 0.26;
    }
    return 1.0;
}

void KnowledgeGraphCanvas::rebuildGroupColors()
{
    nodeColors_.resize(layout_.nodes.size());
    QStringList keys;
    for (int i = 0; i < layout_.nodes.size(); ++i) {
        const QString key = groupKeyForNode(layout_.nodes.at(i));
        if (!keys.contains(key)) {
            keys.append(key);
        }
    }
    keys.sort();
    const QVector<QColor> palette = graphPalette(theme_.dark);
    for (int i = 0; i < layout_.nodes.size(); ++i) {
        const GraphNode& node = layout_.nodes.at(i);
        if (node.unresolved) {
            nodeColors_[i] = warningColor(theme_);
            continue;
        }
        const int idx = keys.indexOf(groupKeyForNode(node));
        nodeColors_[i] = palette.at(qMax(0, idx) % palette.size());
    }
}

QRectF KnowledgeGraphCanvas::canvasRect() const
{
    return QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
}

void KnowledgeGraphCanvas::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (autoFitPending_ && !layout_.nodes.isEmpty() && width() > 0 && height() > 0) {
        fitToWindow();
        autoFitPending_ = false;
    }
}

void KnowledgeGraphCanvas::leaveEvent(QEvent* event)
{
    if (hoveredIndex_ >= 0) {
        hoveredIndex_ = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
    QWidget::leaveEvent(event);
}

void KnowledgeGraphCanvas::wheelEvent(QWheelEvent* event)
{
    double steps = 0.0;
    if (event->angleDelta().y() != 0) {
        steps = event->angleDelta().y() / 120.0;
    } else if (!event->pixelDelta().isNull()) {
        steps = event->pixelDelta().y() / 60.0;
    }
    if (steps == 0.0) {
        event->ignore();
        return;
    }
    const double factor = qBound(0.5, std::pow(1.15, steps), 2.0);
    const QPointF anchor = event->position();
    zoomBy(factor, anchor);
    event->accept();
}

void KnowledgeGraphCanvas::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        setFocus(Qt::MouseFocusReason);
        pressPos_ = QPointF(event->pos());
        pressPan_ = transform_.pan;
        dragging_ = true;
        dragMoved_ = false;
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void KnowledgeGraphCanvas::mouseMoveEvent(QMouseEvent* event)
{
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        const QPointF delta = QPointF(event->pos()) - pressPos_;
        if (!dragMoved_) {
            const double threshold = qMax(3, QApplication::startDragDistance());
            if (std::hypot(delta.x(), delta.y()) >= threshold) {
                dragMoved_ = true;
            }
        }
        if (dragMoved_) {
            transform_.pan = pressPan_ + delta;
            autoFitPending_ = false;
            update();
            emit viewChanged();
        }
        event->accept();
        return;
    }
    const int hit = hitTestAt(QPointF(event->pos()));
    if (hit != hoveredIndex_) {
        hoveredIndex_ = hit;
        setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void KnowledgeGraphCanvas::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && dragging_) {
        dragging_ = false;
        if (!dragMoved_) {
            const int hit = hitTestAt(QPointF(event->pos()));
            setSelectedNodeIndex(hit);
        }
        setCursor(hoveredIndex_ >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void KnowledgeGraphCanvas::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const int hit = hitTestAt(QPointF(event->pos()));
        if (hit >= 0) {
            if (hit != selectedIndex_) {
                selectedIndex_ = hit;
                rebuildSelectedNeighbors();
                update();
                emit nodeSelected(selectedIndex_);
            }
            emit nodeActivated(hit);
        } else {
            fitToWindow();
        }
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void KnowledgeGraphCanvas::keyPressEvent(QKeyEvent* event)
{
    const QPointF center(width() * 0.5, height() * 0.5);
    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (selectedIndex_ >= 0) {
            emit nodeActivated(selectedIndex_);
        }
        event->accept();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoomBy(1.15, center);
        event->accept();
        return;
    case Qt::Key_Minus:
        zoomBy(1.0 / 1.15, center);
        event->accept();
        return;
    case Qt::Key_0:
    case Qt::Key_F:
        fitToWindow();
        event->accept();
        return;
    case Qt::Key_R:
        resetView();
        event->accept();
        return;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const double step = (event->modifiers() & Qt::ShiftModifier) ? 160.0 : 48.0;
        QPointF delta(0.0, 0.0);
        if (event->key() == Qt::Key_Left) {
            delta.setX(step);
        } else if (event->key() == Qt::Key_Right) {
            delta.setX(-step);
        } else if (event->key() == Qt::Key_Up) {
            delta.setY(step);
        } else {
            delta.setY(-step);
        }
        transform_.panBy(delta);
        autoFitPending_ = false;
        update();
        emit viewChanged();
        event->accept();
        return;
    }
    case Qt::Key_Escape:
        event->ignore();
        QWidget::keyPressEvent(event);
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void KnowledgeGraphCanvas::drawGrid(QPainter& painter, const QSizeF& viewport)
{
    const QRectF world = transform_.visibleWorldRect(viewport);
    if (!world.isValid() || world.isEmpty()) {
        return;
    }
    double step = 48.0;
    while (step * transform_.zoom < 18.0 && step < 1536.0) {
        step *= 2.0;
    }
    const QColor border = validColor(theme_.border, "#E3E5E8");
    QPen pen(withAlpha(border, theme_.dark ? 0.35 : 0.50));
    pen.setWidthF(1.0);
    painter.setPen(pen);
    const double left = std::floor(world.left() / step) * step;
    for (double x = left; x <= world.right() + 1e-6; x += step) {
        const QPointF p1 = transform_.worldToScreen(QPointF(x, world.top()), viewport);
        const QPointF p2 = transform_.worldToScreen(QPointF(x, world.bottom()), viewport);
        painter.drawLine(p1, p2);
    }
    const double top = std::floor(world.top() / step) * step;
    for (double y = top; y <= world.bottom() + 1e-6; y += step) {
        const QPointF p1 = transform_.worldToScreen(QPointF(world.left(), y), viewport);
        const QPointF p2 = transform_.worldToScreen(QPointF(world.right(), y), viewport);
        painter.drawLine(p1, p2);
    }
}

void KnowledgeGraphCanvas::drawEdges(QPainter& painter, const QSizeF& viewport, int hovered,
                                     const QSet<int>& neighbors)
{
    if (layout_.edges.isEmpty()) {
        return;
    }
    const QColor bg = canvasBackground(theme_);
    const QColor baseEdge = validColor(theme_.muted, "#676F79");
    const QColor accent = validColor(theme_.accent, "#085DC2");
    const QColor warn = warningColor(theme_);
    const QRectF viewRect(0.0, 0.0, viewport.width(), viewport.height());
    const QRectF cullRect = viewRect.adjusted(-90.0, -90.0, 90.0, 90.0);

    struct EdgeVisual {
        QPainterPath path;
        QColor color;
        double width = 1.2;
        bool dashed = false;
        bool highlighted = false;
    };
    QVector<EdgeVisual> normal;
    QVector<EdgeVisual> highlighted;
    normal.reserve(layout_.edges.size());
    highlighted.reserve(layout_.edges.size());

    for (int i = 0; i < layout_.edges.size(); ++i) {
        const GraphEdge& edge = layout_.edges.at(i);
        if (edge.source < 0 || edge.source >= layout_.nodes.size() || edge.target < 0
            || edge.target >= layout_.nodes.size()) {
            continue;
        }
        const GraphNode& sourceNode = layout_.nodes.at(edge.source);
        const GraphNode& targetNode = layout_.nodes.at(edge.target);
        const QPointF p1 = transform_.worldToScreen(sourceNode.position, viewport);
        const QPointF p2 = transform_.worldToScreen(targetNode.position, viewport);
        const double r1 = graphNodeRadius(sourceNode) * transform_.zoom;
        const double r2 = graphNodeRadius(targetNode) * transform_.zoom;

        bool isHighlighted = false;
        if (selectedIndex_ >= 0
            && (edge.source == selectedIndex_ || edge.target == selectedIndex_)) {
            isHighlighted = true;
        }
        if (edge.source == hovered || edge.target == hovered) {
            isHighlighted = true;
        }
        double dim = 1.0;
        if (!matchingIndices_.isEmpty()) {
            const bool sourceMatch = matchingIndices_.contains(edge.source);
            const bool targetMatch = matchingIndices_.contains(edge.target);
            if (!sourceMatch && !targetMatch) {
                dim = 0.12;
            } else if (!isHighlighted) {
                dim = 0.85;
            }
        } else if (selectedIndex_ >= 0 && !isHighlighted) {
            const bool bothNeighbors = neighbors.contains(edge.source) && neighbors.contains(edge.target);
            dim = bothNeighbors ? 0.55 : 0.18;
        }

        EdgeVisual visual;
        visual.highlighted = isHighlighted;
        visual.dashed = edge.unresolved;
        if (edge.source == edge.target) {
            const QPointF center(p1.x() + r1 * 0.35, p1.y() - r1 * 0.35);
            if (!cullRect.contains(center)) {
                continue;
            }
            const QRectF loopRect(center.x() - r1 * 0.2, center.y() - r1 * 1.6, r1 * 1.8 + 8.0,
                                  r1 * 1.8 + 8.0);
            visual.path.moveTo(p1.x() + r1 * 0.5, p1.y() - r1 * 0.8);
            visual.path.cubicTo(p1.x() + r1 * 2.2, p1.y() - r1 * 3.2,
                                p1.x() + r1 * 4.0, p1.y() - r1 * 1.0,
                                p1.x() + r1 * 0.7, p1.y() + r1 * 0.25);
            Q_UNUSED(loopRect);
        } else {
            const QRectF bounds = QRectF(p1, p2).normalized().adjusted(-40.0, -40.0, 40.0, 40.0);
            if (!cullRect.intersects(bounds)) {
                continue;
            }
            const double dx = p2.x() - p1.x();
            const double dy = p2.y() - p1.y();
            const double len = std::hypot(dx, dy);
            visual.path.moveTo(p1);
            if (len > 4.0) {
                const double bend = qMin(28.0, len * 0.11);
                const double nx = -dy / len;
                const double ny = dx / len;
                const QPointF mid((p1.x() + p2.x()) * 0.5, (p1.y() + p2.y()) * 0.5);
                const QPointF control(mid.x() + nx * bend, mid.y() + ny * bend);
                visual.path.quadTo(control, p2);
            } else {
                visual.path.lineTo(p2);
            }
        }

        if (edge.unresolved) {
            visual.color = withAlpha(warn, (isHighlighted ? 0.95 : 0.55) * dim);
            visual.width = isHighlighted ? 1.8 : 1.25;
        } else if (isHighlighted) {
            visual.color = withAlpha(accent, 0.92);
            visual.width = 1.8;
        } else {
            visual.color = withAlpha(baseEdge, (theme_.dark ? 0.42 : 0.48) * dim);
            visual.width = 1.15;
        }
        Q_UNUSED(bg);
        if (isHighlighted) {
            highlighted.append(visual);
        } else {
            normal.append(visual);
        }
    }

    auto drawVisual = [&painter](const EdgeVisual& visual) {
        QPen pen(visual.color);
        pen.setWidthF(visual.width);
        pen.setCapStyle(Qt::RoundCap);
        if (visual.dashed) {
            pen.setStyle(Qt::CustomDashLine);
            pen.setDashPattern({3.2, 2.6});
        }
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(visual.path);
    };
    for (int i = 0; i < normal.size(); ++i) {
        drawVisual(normal.at(i));
    }
    for (int i = 0; i < highlighted.size(); ++i) {
        drawVisual(highlighted.at(i));
    }
}

void KnowledgeGraphCanvas::drawNodes(QPainter& painter, const QSizeF& viewport, int hovered,
                                     double canvasZoom)
{
    Q_UNUSED(hovered);
    const QColor bg = canvasBackground(theme_);
    const QColor accent = validColor(theme_.accent, "#085DC2");
    const QColor warn = warningColor(theme_);
    const QColor ringColor = searchRingColor(theme_);
    const double zoom = qMax(0.01, canvasZoom);

    auto drawOne = [&](int index) {
        const GraphNode& node = layout_.nodes.at(index);
        const QPointF p = transform_.worldToScreen(node.position, viewport);
        double radius = graphNodeRadius(node) * zoom;
        if (radius < 2.4) {
            radius = 2.4;
        }
        if (p.x() + radius < -24.0 || p.y() + radius < -24.0
            || p.x() - radius > viewport.width() + 24.0
            || p.y() - radius > viewport.height() + 24.0) {
            return;
        }
        const double opacity = nodeOpacityFactor(index);
        const bool isSelected = index == selectedIndex_;
        const bool isHovered = index == hoveredIndex_;
        const QColor baseColor = nodeColors_.value(index, accent);

        if (isSelected) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(withAlpha(accent, 0.22));
            painter.drawEllipse(p, radius + 8.0, radius + 8.0);
        }

        if (node.unresolved) {
            QPen pen(withAlpha(warn, (isSelected || isHovered ? 0.98 : 0.78) * opacity));
            pen.setWidthF(1.7);
            pen.setStyle(Qt::CustomDashLine);
            pen.setDashPattern({2.8, 2.2});
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(p, radius, radius);
        } else {
            const double borderWidth = qBound(1.4, 1.8 * std::sqrt(zoom), 3.2);
            painter.setPen(QPen(withAlpha(bg, 0.95 * opacity), borderWidth));
            painter.setBrush(withAlpha(baseColor, 0.96 * opacity));
            painter.drawEllipse(p, radius, radius);
        }

        if (matchingIndices_.contains(index)) {
            QPen pen(withAlpha(ringColor, 0.95));
            pen.setWidthF(2.2);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(p, radius + 3.6, radius + 3.6);
        }
        if (isSelected) {
            QPen pen(accent);
            pen.setWidthF(2.6);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(p, radius + 2.6, radius + 2.6);
        } else if (isHovered) {
            QPen pen(withAlpha(accent, 0.85));
            pen.setWidthF(1.8);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(p, radius + 2.4, radius + 2.4);
        }
    };

    for (int i = 0; i < layout_.nodes.size(); ++i) {
        if (i != selectedIndex_ && i != hoveredIndex_) {
            drawOne(i);
        }
    }
    if (hoveredIndex_ >= 0 && hoveredIndex_ != selectedIndex_) {
        drawOne(hoveredIndex_);
    }
    if (selectedIndex_ >= 0) {
        drawOne(selectedIndex_);
    }
}

void KnowledgeGraphCanvas::drawLabels(QPainter& painter, const QSizeF& viewport, int hovered,
                                      const QSet<int>& neighbors)
{
    Q_UNUSED(neighbors);
    const double zoom = transform_.zoom;
    struct Candidate {
        int index;
        int priority;
        int degree;
    };
    QVector<Candidate> candidates;
    candidates.reserve(layout_.nodes.size());
    for (int i = 0; i < layout_.nodes.size(); ++i) {
        const GraphNode& node = layout_.nodes.at(i);
        if (node.title.trimmed().isEmpty()) {
            continue;
        }
        int priority = -1;
        if (i == selectedIndex_) {
            priority = 4;
        } else if (i == hovered || i == hoveredIndex_) {
            priority = 3;
        } else if (matchingIndices_.contains(i)) {
            priority = 2;
        } else if (zoom >= 1.25) {
            priority = 1;
        } else if (zoom >= 0.60 && (node.degree >= 2 || node.unresolved)) {
            priority = 1;
        } else if (zoom >= 0.85 && node.degree >= 1) {
            priority = 1;
        } else if (zoom >= 1.0 && node.degree == 0) {
            priority = 1;
        }
        if (priority >= 0) {
            candidates.append({i, priority, node.degree});
        }
    }
    if (candidates.isEmpty()) {
        return;
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        if (a.degree != b.degree) {
            return a.degree > b.degree;
        }
        return a.index < b.index;
    });
    if (candidates.size() > kMaxLabels) {
        candidates.resize(kMaxLabels);
    }

    QFont baseFont = font();
    baseFont.setPointSizeF(8.8);
    QFont strongFont = baseFont;
    strongFont.setBold(true);
    const QColor bg = canvasBackground(theme_);
    const QColor border = validColor(theme_.border, "#E3E5E8");
    const QColor accent = validColor(theme_.accent, "#085DC2");
    const QColor textColor = validColor(theme_.text, "#1F2328");

    QVector<QRectF> placed;
    placed.reserve(candidates.size());
    painter.save();
    for (int c = 0; c < candidates.size(); ++c) {
        const Candidate& cand = candidates.at(c);
        const GraphNode& node = layout_.nodes.at(cand.index);
        const QPointF p = transform_.worldToScreen(node.position, viewport);
        double radius = graphNodeRadius(node) * zoom;
        if (radius < 2.4) {
            radius = 2.4;
        }
        if (p.x() + radius < -30.0 || p.y() < -30.0 || p.x() - radius > viewport.width() + 30.0
            || p.y() > viewport.height() + 30.0) {
            continue;
        }
        const bool strong = cand.priority >= 3;
        const QFont& useFont = strong ? strongFont : baseFont;
        const QFontMetricsF fm(useFont);
        const QString text = fm.elidedText(node.title.trimmed(), Qt::ElideRight,
                                           strong ? 190.0 : 150.0);
        if (text.isEmpty()) {
            continue;
        }
        const double w = fm.horizontalAdvance(text) + 12.0;
        const double h = fm.height() + 5.0;
        double x = p.x() + radius + 6.0;
        double y = p.y() - h * 0.5;
        if (x + w > viewport.width() - 6.0) {
            x = p.x() - radius - 6.0 - w;
        }
        x = qBound(6.0, x, qMax(6.0, viewport.width() - w - 6.0));
        y = qBound(6.0, y, qMax(6.0, viewport.height() - h - 6.0));
        const QRectF rect(x, y, w, h);
        bool overlaps = false;
        for (int k = 0; k < placed.size(); ++k) {
            if (placed.at(k).adjusted(-2.0, -2.0, 2.0, 2.0).intersects(rect)) {
                overlaps = true;
                break;
            }
        }
        if (overlaps && !strong) {
            continue;
        }
        placed.append(rect);
        double opacity = nodeOpacityFactor(cand.index);
        if (strong || matchingIndices_.contains(cand.index)) {
            opacity = 1.0;
        }
        opacity = qBound(0.16, opacity, 1.0);
        painter.setPen(QPen(strong ? accent : withAlpha(border, 0.95), strong ? 1.2 : 1.0));
        painter.setBrush(withAlpha(bg, (strong ? 0.97 : 0.90) * opacity));
        painter.drawRoundedRect(rect, 5.0, 5.0);
        painter.setFont(useFont);
        painter.setPen(withAlpha(textColor, opacity));
        painter.drawText(rect, Qt::AlignCenter, text);
    }
    painter.restore();
}

void KnowledgeGraphCanvas::drawEmptyState(QPainter& painter, const QSizeF& viewport)
{
    const QColor muted = validColor(theme_.muted, "#676F79");
    const QColor line = withAlpha(muted, 0.32);
    const QPointF c(viewport.width() * 0.5, viewport.height() * 0.5 - 36.0);

    // 简洁的节点连线占位图形
    const QVector<QPointF> pts = {
        c + QPointF(-52.0, -34.0),
        c + QPointF(40.0, -48.0),
        c + QPointF(-18.0, 26.0),
        c + QPointF(58.0, 14.0)
    };
    const int links[4][2] = {{0, 1}, {0, 2}, {1, 3}, {2, 3}};
    QPen linkPen(line);
    linkPen.setWidthF(1.8);
    painter.setPen(linkPen);
    for (int i = 0; i < 4; ++i) {
        painter.drawLine(pts.at(links[i][0]), pts.at(links[i][1]));
    }
    for (int i = 0; i < pts.size(); ++i) {
        const QColor fill = withAlpha(i % 2 == 0 ? muted : line, 0.55);
        painter.setPen(QPen(withAlpha(muted, 0.65), 1.6));
        painter.setBrush(fill);
        painter.drawEllipse(pts.at(i), 7.0 + (i == 1 ? 2.0 : 0.0), 7.0 + (i == 1 ? 2.0 : 0.0));
    }

    QFont titleFont = font();
    titleFont.setPointSizeF(12.5);
    titleFont.setBold(true);
    painter.setFont(titleFont);
    painter.setPen(muted);
    const QRectF titleRect(0.0, c.y() + 66.0, viewport.width(), 30.0);
    painter.drawText(titleRect, Qt::AlignHCenter | Qt::AlignVCenter,
                     QStringLiteral("暂无图谱数据"));

    QFont subFont = font();
    subFont.setPointSizeF(9.5);
    painter.setFont(subFont);
    painter.setPen(withAlpha(muted, 0.88));
    const QRectF subRect(24.0, c.y() + 98.0, qMax(40.0, viewport.width() - 48.0), 48.0);
    painter.drawText(subRect, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                     QStringLiteral("打开包含 Markdown 笔记的工作区后，这里会显示笔记与链接关系"));
}

void KnowledgeGraphCanvas::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    const QSizeF vp(size());
    const QRectF frame = canvasRect();

    QPainterPath clipPath;
    clipPath.addRoundedRect(frame, 11.0, 11.0);
    painter.save();
    painter.setClipPath(clipPath);
    painter.fillRect(rect(), canvasBackground(theme_));

    if (layout_.nodes.isEmpty()) {
        drawEmptyState(painter, vp);
    } else {
        drawGrid(painter, vp);
        drawEdges(painter, vp, hoveredIndex_, selectedNeighbors_);
        drawNodes(painter, vp, hoveredIndex_, transform_.zoom);
        drawLabels(painter, vp, hoveredIndex_, selectedNeighbors_);
    }
    painter.restore();

    QPen borderPen(validColor(theme_.border, "#E3E5E8"));
    borderPen.setWidthF(1.0);
    painter.setPen(borderPen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(frame, 11.0, 11.0);
}

// ===========================================================================
// KnowledgeGraphDialog
// ===========================================================================

KnowledgeGraphDialog::KnowledgeGraphDialog(const Theme& theme, QWidget* parent)
    : QDialog(parent)
    , theme_(theme)
{
    buildUi();
    setTheme(theme);
    refresh();
}

KnowledgeGraphDialog::KnowledgeGraphDialog(const WorkspaceIndex* index, const Theme& theme,
                                           QWidget* parent)
    : QDialog(parent)
    , theme_(theme)
    , index_(index)
{
    buildUi();
    setTheme(theme);
    refresh();
}

KnowledgeGraphDialog::~KnowledgeGraphDialog() = default;

void KnowledgeGraphDialog::buildUi()
{
    setObjectName(QStringLiteral("KnowledgeGraphDialog"));
    setWindowTitle(QStringLiteral("知识图谱"));
    setModal(false);
    resize(960, 680);
    setMinimumSize(720, 520);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---- 顶部工具栏 ----
    auto* toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("KnowledgeGraphToolbar"));
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(16, 12, 16, 6);
    toolbarLayout->setSpacing(8);

    searchEdit_ = new QLineEdit(toolbar);
    searchEdit_->setObjectName(QStringLiteral("KnowledgeGraphSearch"));
    searchEdit_->setPlaceholderText(QStringLiteral("搜索标题、路径或标签…"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setMinimumWidth(210);
    searchEdit_->setMaximumWidth(320);
    searchEdit_->setAccessibleName(QStringLiteral("搜索图谱笔记"));
    searchEdit_->setToolTip(QStringLiteral("按标题、路径或标签过滤并高亮匹配节点（自动居中第一个匹配）"));
    toolbarLayout->addWidget(searchEdit_);
    toolbarLayout->addStretch(1);

    unresolvedButton_ = new QPushButton(QStringLiteral("未解析链接"), toolbar);
    unresolvedButton_->setObjectName(QStringLiteral("graphUnresolvedCheck"));
    unresolvedButton_->setCheckable(true);
    unresolvedButton_->setChecked(showUnresolved_);
    unresolvedButton_->setAutoDefault(false);
    unresolvedButton_->setAccessibleName(QStringLiteral("显示未解析链接节点"));
    unresolvedButton_->setToolTip(QStringLiteral("显示/隐藏未解析的 wiki 链接虚节点（虚线空心圆）"));
    toolbarLayout->addWidget(unresolvedButton_);

    fitButton_ = new QPushButton(QStringLiteral("适应窗口"), toolbar);
    fitButton_->setObjectName(QStringLiteral("graphFitButton"));
    fitButton_->setAutoDefault(false);
    fitButton_->setAccessibleName(QStringLiteral("适应窗口"));
    fitButton_->setToolTip(QStringLiteral("缩放并居中显示全部节点（F 或 0）"));
    toolbarLayout->addWidget(fitButton_);

    resetButton_ = new QPushButton(QStringLiteral("重置"), toolbar);
    resetButton_->setObjectName(QStringLiteral("graphResetButton"));
    resetButton_->setAutoDefault(false);
    resetButton_->setAccessibleName(QStringLiteral("重置视图"));
    resetButton_->setToolTip(QStringLiteral("恢复 100% 缩放并清除平移（R）"));
    toolbarLayout->addWidget(resetButton_);

    exportButton_ = new QPushButton(QStringLiteral("导出静态站点…"), toolbar);
    exportButton_->setObjectName(QStringLiteral("graphExportSiteButton"));
    exportButton_->setAutoDefault(false);
    exportButton_->setAccessibleName(QStringLiteral("导出静态站点"));
    exportButton_->setToolTip(QStringLiteral("把当前工作区导出为离线可浏览的静态 HTML 站点"));
    toolbarLayout->addWidget(exportButton_);
    root->addWidget(toolbar);

    // ---- 画布 + 详情面板 ----
    auto* content = new QWidget(this);
    auto* contentLayout = new QHBoxLayout(content);
    contentLayout->setContentsMargins(16, 6, 16, 10);
    contentLayout->setSpacing(12);

    canvas_ = new KnowledgeGraphCanvas(content);
    contentLayout->addWidget(canvas_, 1);

    auto* panel = new QWidget(content);
    panel->setObjectName(QStringLiteral("KnowledgeGraphDetailPanel"));
    panel->setFixedWidth(258);
    panel->setAttribute(Qt::WA_StyledBackground, true);
    auto* panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(14, 14, 14, 14);
    panelLayout->setSpacing(8);

    auto* detailHeader = new QLabel(QStringLiteral("节点详情"), panel);
    detailHeader->setObjectName(QStringLiteral("KnowledgeGraphDetailHeader"));
    panelLayout->addWidget(detailHeader);

    detailTitle_ = new QLabel(panel);
    detailTitle_->setObjectName(QStringLiteral("KnowledgeGraphDetailTitle"));
    detailTitle_->setWordWrap(true);
    detailTitle_->setTextFormat(Qt::PlainText);
    detailTitle_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detailTitle_->setAccessibleName(QStringLiteral("选中节点标题"));
    panelLayout->addWidget(detailTitle_);

    detailPath_ = new QLabel(panel);
    detailPath_->setObjectName(QStringLiteral("KnowledgeGraphDetailPath"));
    detailPath_->setWordWrap(true);
    detailPath_->setTextFormat(Qt::PlainText);
    detailPath_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detailPath_->setAccessibleName(QStringLiteral("选中节点路径"));
    panelLayout->addWidget(detailPath_);

    detailTags_ = new QLabel(panel);
    detailTags_->setObjectName(QStringLiteral("KnowledgeGraphDetailTags"));
    detailTags_->setWordWrap(true);
    detailTags_->setTextFormat(Qt::RichText);
    detailTags_->setAccessibleName(QStringLiteral("选中节点标签"));
    panelLayout->addWidget(detailTags_);

    detailStats_ = new QLabel(panel);
    detailStats_->setObjectName(QStringLiteral("KnowledgeGraphDetailStats"));
    detailStats_->setWordWrap(true);
    detailStats_->setTextFormat(Qt::PlainText);
    detailStats_->setAccessibleName(QStringLiteral("选中节点链接统计"));
    panelLayout->addWidget(detailStats_);

    openNoteButton_ = new QPushButton(QStringLiteral("打开笔记"), panel);
    openNoteButton_->setObjectName(QStringLiteral("graphOpenNoteButton"));
    openNoteButton_->setAutoDefault(false);
    openNoteButton_->setEnabled(false);
    openNoteButton_->setAccessibleName(QStringLiteral("打开选中的笔记"));
    openNoteButton_->setToolTip(QStringLiteral("打开当前选中的笔记（Enter）"));
    panelLayout->addWidget(openNoteButton_);

    detailOutlinks_ = new QLabel(panel);
    detailOutlinks_->setObjectName(QStringLiteral("KnowledgeGraphDetailOutlinks"));
    detailOutlinks_->setWordWrap(true);
    detailOutlinks_->setTextFormat(Qt::RichText);
    detailOutlinks_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    detailOutlinks_->setOpenExternalLinks(false);
    detailOutlinks_->setAccessibleName(QStringLiteral("出链列表"));
    panelLayout->addWidget(detailOutlinks_);

    detailBacklinks_ = new QLabel(panel);
    detailBacklinks_->setObjectName(QStringLiteral("KnowledgeGraphDetailBacklinks"));
    detailBacklinks_->setWordWrap(true);
    detailBacklinks_->setTextFormat(Qt::RichText);
    detailBacklinks_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    detailBacklinks_->setOpenExternalLinks(false);
    detailBacklinks_->setAccessibleName(QStringLiteral("反向链接列表"));
    panelLayout->addWidget(detailBacklinks_);

    panelLayout->addStretch(1);

    auto* legendTitle = new QLabel(QStringLiteral("图例"), panel);
    legendTitle->setObjectName(QStringLiteral("KnowledgeGraphLegendTitle"));
    panelLayout->addWidget(legendTitle);
    auto* legend = new QLabel(
        QStringLiteral("● 节点按首个标签 / 所在文件夹着色\n◌ 虚线空心圆：未解析链接\n○ 主图下方网格：孤立笔记"),
        panel);
    legend->setObjectName(QStringLiteral("KnowledgeGraphLegend"));
    legend->setWordWrap(true);
    legend->setTextFormat(Qt::PlainText);
    legend->setAccessibleName(QStringLiteral("图谱图例"));
    panelLayout->addWidget(legend);

    contentLayout->addWidget(panel, 0);
    root->addWidget(content, 1);

    // ---- 底部统计 ----
    auto* status = new QWidget(this);
    status->setObjectName(QStringLiteral("KnowledgeGraphStatusBar"));
    auto* statusLayout = new QHBoxLayout(status);
    statusLayout->setContentsMargins(16, 4, 16, 10);
    statusLayout->setSpacing(12);

    statsLabel_ = new QLabel(status);
    statsLabel_->setObjectName(QStringLiteral("KnowledgeGraphStats"));
    statsLabel_->setTextFormat(Qt::PlainText);
    statsLabel_->setAccessibleName(QStringLiteral("图谱统计"));
    statusLayout->addWidget(statsLabel_);

    warningLabel_ = new QLabel(status);
    warningLabel_->setObjectName(QStringLiteral("KnowledgeGraphWarning"));
    warningLabel_->setTextFormat(Qt::PlainText);
    warningLabel_->setWordWrap(true);
    warningLabel_->setAccessibleName(QStringLiteral("图谱警告"));
    warningLabel_->setVisible(false);
    statusLayout->addWidget(warningLabel_, 1);

    auto* hint = new QLabel(QStringLiteral("滚轮缩放 · 拖动平移 · 双击打开 · Esc 关闭"), status);
    hint->setObjectName(QStringLiteral("KnowledgeGraphHint"));
    statusLayout->addWidget(hint);
    root->addWidget(status);

    // ---- 信号接线 ----
    connect(searchEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (canvas_ != nullptr) {
            canvas_->setSearchQuery(text);
        }
    });
    connect(unresolvedButton_, &QPushButton::toggled, this, [this](bool checked) {
        if (showUnresolved_ != checked) {
            showUnresolved_ = checked;
            refresh();
        }
    });
    connect(fitButton_, &QPushButton::clicked, this, [this]() {
        if (canvas_ != nullptr) {
            canvas_->fitToWindow();
        }
    });
    connect(resetButton_, &QPushButton::clicked, this, [this]() {
        if (canvas_ != nullptr) {
            canvas_->resetView();
        }
    });
    connect(exportButton_, &QPushButton::clicked, this, &KnowledgeGraphDialog::onExportSiteClicked);
    connect(canvas_, &KnowledgeGraphCanvas::nodeSelected, this, &KnowledgeGraphDialog::onNodeSelected);
    connect(canvas_, &KnowledgeGraphCanvas::nodeActivated, this, &KnowledgeGraphDialog::onNodeActivated);
    connect(canvas_, &KnowledgeGraphCanvas::viewChanged, this, [this]() { updateStats(); });
    connect(openNoteButton_, &QPushButton::clicked, this, &KnowledgeGraphDialog::onOpenNoteClicked);
    connect(detailOutlinks_, &QLabel::linkActivated, this,
            &KnowledgeGraphDialog::onDetailLinkActivated);
    connect(detailBacklinks_, &QLabel::linkActivated, this,
            &KnowledgeGraphDialog::onDetailLinkActivated);
}

QString KnowledgeGraphDialog::dialogExtraStyleSheet() const
{
    const QColor windowBg = validColor(theme_.windowBg, theme_.dark ? "#0F1115" : "#F4F5F7");
    const QColor panelBg = validColor(theme_.panelBg, theme_.dark ? "#16181D" : "#FFFFFF");
    const QColor border = validColor(theme_.border, theme_.dark ? "#252A32" : "#E3E5E8");
    const QColor text = validColor(theme_.text, theme_.dark ? "#E6E9ED" : "#1F2328");
    const QColor muted = validColor(theme_.muted, theme_.dark ? "#8B93A1" : "#676F79");
    const QColor accent = validColor(theme_.accent, theme_.dark ? "#5BC0DA" : "#085DC2");
    const QColor accentText = accentTextColor(accent);
    const QColor accentHover = theme_.dark ? accent.lighter(112) : accent.darker(108);
    const QColor accentPressed = theme_.dark ? accent.lighter(124) : accent.darker(118);
    const QColor warn = ensureContrast(warningColor(theme_), windowBg, 4.5);
    const QColor focusRing = accentText;

    QString qss = QStringLiteral(R"QSS(
QDialog#KnowledgeGraphDialog { background: %windowBg%; }
QWidget#KnowledgeGraphToolbar, QWidget#KnowledgeGraphStatusBar { background: %windowBg%; }
QLineEdit#KnowledgeGraphSearch { padding: 6px 10px; border-radius: 8px; }
QLineEdit#KnowledgeGraphSearch:focus { border: 2px solid %accent%; padding: 5px 9px; }
QPushButton#graphUnresolvedCheck:checked { background: %accent%; color: %accentText%; border-color: %accent%; }
QPushButton#graphUnresolvedCheck:checked:hover { background: %accentHover%; border-color: %accentHover%; }
QPushButton#graphUnresolvedCheck:checked:pressed { background: %accentPressed%; border-color: %accentPressed%; }
QPushButton#graphUnresolvedCheck:checked:focus { border: 2px solid %focusRing%; }
QWidget#KnowledgeGraphDetailPanel { background: %panelBg%; border: 1px solid %border%; border-radius: 10px; }
QLabel#KnowledgeGraphDetailHeader, QLabel#KnowledgeGraphLegendTitle { color: %muted%; font-size: 9pt; font-weight: 600; }
QLabel#KnowledgeGraphDetailTitle { color: %text%; font-size: 14pt; font-weight: 700; }
QLabel#KnowledgeGraphDetailPath, QLabel#KnowledgeGraphDetailStats, QLabel#KnowledgeGraphLegend,
QLabel#KnowledgeGraphHint, QLabel#KnowledgeGraphStats { color: %muted%; }
QLabel#KnowledgeGraphDetailPath { font-size: 9pt; }
QLabel#KnowledgeGraphWarning { color: %warn%; }
QPushButton#graphOpenNoteButton { background: %accent%; color: %accentText%; border: 1px solid %accent%; font-weight: 600; padding: 7px 14px; }
QPushButton#graphOpenNoteButton:hover { background: %accentHover%; border-color: %accentHover%; }
QPushButton#graphOpenNoteButton:pressed { background: %accentPressed%; border-color: %accentPressed%; }
QPushButton#graphOpenNoteButton:focus { border: 2px solid %focusRing%; padding: 6px 13px; }
QPushButton#graphOpenNoteButton:disabled { background: %panelBg%; color: %muted%; border-color: %border%; }
)QSS");
    qss.replace(QStringLiteral("%windowBg%"), windowBg.name());
    qss.replace(QStringLiteral("%panelBg%"), panelBg.name());
    qss.replace(QStringLiteral("%border%"), border.name());
    qss.replace(QStringLiteral("%text%"), text.name());
    qss.replace(QStringLiteral("%muted%"), muted.name());
    qss.replace(QStringLiteral("%accent%"), accent.name());
    qss.replace(QStringLiteral("%accentText%"), accentText.name());
    qss.replace(QStringLiteral("%accentHover%"), accentHover.name());
    qss.replace(QStringLiteral("%accentPressed%"), accentPressed.name());
    qss.replace(QStringLiteral("%focusRing%"), focusRing.name());
    qss.replace(QStringLiteral("%warn%"), warn.name());
    return qss;
}

void KnowledgeGraphDialog::setTheme(const Theme& theme)
{
    theme_ = theme;
    const QColor windowBg = validColor(theme_.windowBg, theme_.dark ? "#0F1115" : "#F4F5F7");
    const QColor panelBg = validColor(theme_.panelBg, theme_.dark ? "#16181D" : "#FFFFFF");
    const QColor text = validColor(theme_.text, theme_.dark ? "#E6E9ED" : "#1F2328");
    const QColor accent = validColor(theme_.accent, theme_.dark ? "#5BC0DA" : "#085DC2");

    QPalette pal = palette();
    pal.setColor(QPalette::Window, windowBg);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, panelBg);
    pal.setColor(QPalette::AlternateBase, windowBg);
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::Button, panelBg);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, accentTextColor(accent));
    pal.setColor(QPalette::Link, accent);
    pal.setColor(QPalette::LinkVisited, accent);
    setPalette(pal);
    setStyleSheet(theme_.appStyleSheet() + dialogExtraStyleSheet());
    if (canvas_ != nullptr) {
        canvas_->setTheme(theme_);
        updateDetail(canvas_->selectedNodeIndex());
    }
}

void KnowledgeGraphDialog::setWorkspaceIndex(const WorkspaceIndex* index)
{
    index_ = index;
    hasSnapshot_ = false;
    useProvidedData_ = false;
    snapshotCopy_ = WorkspaceSnapshot();
    refresh();
}

void KnowledgeGraphDialog::setSnapshot(const WorkspaceSnapshot& snapshot)
{
    index_ = nullptr;
    snapshotCopy_ = snapshot;
    hasSnapshot_ = true;
    useProvidedData_ = false;
    refresh();
}

void KnowledgeGraphDialog::setGraphData(const GraphData& data)
{
    index_ = nullptr;
    hasSnapshot_ = false;
    snapshotCopy_ = WorkspaceSnapshot();
    providedData_ = data;
    useProvidedData_ = true;
    refresh();
}

void KnowledgeGraphDialog::refresh()
{
    if (canvas_ == nullptr) {
        return;
    }
    GraphData data;
    if (index_ != nullptr) {
        GraphBuildOptions options;
        options.includeUnresolved = showUnresolved_;
        data = buildGraphFromIndex(*index_, options);
    } else if (hasSnapshot_) {
        GraphBuildOptions options;
        options.includeUnresolved = showUnresolved_;
        data = buildGraphFromSnapshot(snapshotCopy_, options);
    } else if (useProvidedData_) {
        data = providedData_;
        if (!showUnresolved_) {
            QVector<int> oldToNew(data.nodes.size(), -1);
            QVector<GraphNode> kept;
            for (int i = 0; i < data.nodes.size(); ++i) {
                if (data.nodes.at(i).unresolved) {
                    continue;
                }
                oldToNew[i] = kept.size();
                kept.append(data.nodes.at(i));
            }
            QVector<GraphEdge> remapped;
            for (int i = 0; i < data.edges.size(); ++i) {
                const GraphEdge& edge = data.edges.at(i);
                if (edge.source < 0 || edge.source >= oldToNew.size() || edge.target < 0
                    || edge.target >= oldToNew.size()) {
                    continue;
                }
                const int s = oldToNew.at(edge.source);
                const int t = oldToNew.at(edge.target);
                if (s < 0 || t < 0) {
                    continue;
                }
                GraphEdge copy = edge;
                copy.source = s;
                copy.target = t;
                remapped.append(copy);
            }
            data.nodes = kept;
            data.edges = remapped;
        }
    }
    GraphLayoutOptions layoutOptions;
    canvas_->setGraphData(data, layoutOptions);
    updateStats();
    updateDetail(-1);
}

void KnowledgeGraphDialog::setShowUnresolved(bool show)
{
    if (showUnresolved_ == show) {
        return;
    }
    showUnresolved_ = show;
    syncUnresolvedToggle();
    refresh();
}

void KnowledgeGraphDialog::syncUnresolvedToggle()
{
    if (unresolvedButton_ == nullptr) {
        return;
    }
    const bool blocked = unresolvedButton_->blockSignals(true);
    unresolvedButton_->setChecked(showUnresolved_);
    unresolvedButton_->blockSignals(blocked);
}

void KnowledgeGraphDialog::updateStats()
{
    if (canvas_ == nullptr || statsLabel_ == nullptr) {
        return;
    }
    const GraphLayoutResult& layout = canvas_->layoutResult();
    int notes = 0;
    int unresolved = 0;
    for (int i = 0; i < layout.nodes.size(); ++i) {
        if (layout.nodes.at(i).unresolved) {
            ++unresolved;
        } else {
            ++notes;
        }
    }
    QString stats = QStringLiteral("%1 笔记 · %2 链接").arg(notes).arg(canvas_->edgeCount());
    if (unresolved > 0) {
        stats += QStringLiteral(" · %1 未解析").arg(unresolved);
    }
    statsLabel_->setText(stats);

    if (warningLabel_ != nullptr) {
        if (layout.truncatedNodes > 0) {
            warningLabel_->setText(
                QStringLiteral("节点较多，仅显示连接度最高的 %1 / %2 个（上限 %3）")
                    .arg(layout.nodes.size())
                    .arg(layout.totalNodes)
                    .arg(layout.nodes.size() + layout.truncatedNodes));
            warningLabel_->setVisible(true);
        } else {
            warningLabel_->clear();
            warningLabel_->setVisible(false);
        }
    }
    if (exportButton_ != nullptr) {
        exportButton_->setEnabled(index_ != nullptr);
    }
}

const WorkspaceSnapshot* KnowledgeGraphDialog::currentSnapshot() const
{
    if (index_ != nullptr) {
        return &index_->snapshot();
    }
    if (hasSnapshot_) {
        return &snapshotCopy_;
    }
    return nullptr;
}

void KnowledgeGraphDialog::updateDetail(int nodeIndex)
{
    if (canvas_ == nullptr || detailTitle_ == nullptr) {
        return;
    }
    selectedPath_.clear();
    const QVector<GraphNode>& nodes = canvas_->layoutResult().nodes;
    const QColor accent = validColor(theme_.accent, theme_.dark ? "#5BC0DA" : "#085DC2");
    const QColor muted = validColor(theme_.muted, theme_.dark ? "#8B93A1" : "#676F79");
    const QColor warn = warningColor(theme_);

    if (nodeIndex < 0 || nodeIndex >= nodes.size()) {
        detailTitle_->setText(QStringLiteral("未选中节点"));
        detailPath_->setText(QStringLiteral("点击画布中的节点查看标题、路径、标签与链接关系。"));
        detailTags_->clear();
        detailStats_->clear();
        detailOutlinks_->clear();
        detailBacklinks_->clear();
        openNoteButton_->setEnabled(false);
        return;
    }

    const GraphNode& node = nodes.at(nodeIndex);
    if (node.unresolved) {
        detailTitle_->setText(node.title);
        detailPath_->setText(QStringLiteral("未解析的 wiki 链接目标"));
        detailTags_->setText(QStringLiteral("<span style=\"color:%1;\">尚未创建对应笔记</span>")
                                 .arg(muted.name()));
        QStringList sources;
        for (int i = 0; i < canvas_->layoutResult().edges.size(); ++i) {
            const GraphEdge& edge = canvas_->layoutResult().edges.at(i);
            if (edge.target != nodeIndex || edge.source == nodeIndex) {
                continue;
            }
            const GraphNode& sourceNode = nodes.at(edge.source);
            const QString title = richEscape(sourceNode.title);
            if (node.path.isEmpty() && !sourceNode.path.isEmpty()) {
                sources.append(richNodeLink(edge.source, sourceNode.title, accent));
            } else {
                sources.append(title);
            }
        }
        detailStats_->setText(QStringLiteral("被 %1 篇笔记引用").arg(sources.size()));
        if (sources.isEmpty()) {
            detailOutlinks_->setText(QStringLiteral("<span style=\"color:%1;\">暂无引用</span>")
                                         .arg(muted.name()));
        } else {
            detailOutlinks_->setText(QStringLiteral("<b>引用来源</b><br>")
                                     + sources.join(QStringLiteral("<br>")));
        }
        detailBacklinks_->clear();
        openNoteButton_->setEnabled(false);
        return;
    }

    selectedPath_ = node.path;
    detailTitle_->setText(node.title);
    const WorkspaceSnapshot* snapshot = currentSnapshot();
    QString displayPath = node.path;
    if (snapshot != nullptr && !snapshot->root.isEmpty() && !node.path.isEmpty()) {
        const QString rel = QDir::fromNativeSeparators(QDir(snapshot->root).relativeFilePath(node.path));
        if (!rel.isEmpty() && rel != QStringLiteral("..") && !rel.startsWith(QStringLiteral("../"))
            && !QDir::isAbsolutePath(rel)) {
            displayPath = rel;
        }
    }
    detailPath_->setText(displayPath);

    if (node.tags.isEmpty()) {
        detailTags_->setText(QStringLiteral("<span style=\"color:%1;\">无标签</span>")
                                 .arg(muted.name()));
    } else {
        QStringList tagSpans;
        for (int i = 0; i < node.tags.size(); ++i) {
            tagSpans.append(QStringLiteral("<span style=\"color:%1;\">#%2</span>")
                                .arg(accent.name(), richEscape(node.tags.at(i))));
        }
        detailTags_->setText(tagSpans.join(QStringLiteral("&nbsp;&nbsp;")));
    }

    QStringList outItems;
    QStringList backItems;
    int outCount = 0;
    int backCount = 0;
    const NoteMeta* meta = nullptr;
    if (snapshot != nullptr) {
        const QMap<QString, NoteMeta>::const_iterator noteIt = snapshot->notes.constFind(node.path);
        if (noteIt != snapshot->notes.constEnd()) {
            meta = &noteIt.value();
        }
    }
    if (meta != nullptr) {
        outCount = meta->links.size();
        QSet<QString> seenOut;
        for (int i = 0; i < meta->links.size(); ++i) {
            const WikiLink& link = meta->links.at(i);
            QString display = link.alias.trimmed();
            if (display.isEmpty()) {
                display = link.target;
                if (!link.heading.isEmpty()) {
                    display += QLatin1Char('#') + link.heading;
                }
            }
            QString resolved;
            if (index_ != nullptr) {
                resolved = index_->resolveLinkTarget(link.target, node.path);
            } else {
                // 仅快照模式：按标题/文件名近似匹配图上节点
                const QString targetLower = link.target.trimmed().toLower();
                for (int n = 0; n < nodes.size(); ++n) {
                    const GraphNode& candidate = nodes.at(n);
                    if (candidate.unresolved) {
                        continue;
                    }
                    if (candidate.title.toLower() == targetLower
                        || QFileInfo(candidate.path).completeBaseName().toLower() == targetLower) {
                        resolved = candidate.path;
                        break;
                    }
                }
            }
            const int targetIndex = resolved.isEmpty() ? -1 : canvas_->indexForNodeId(resolved);
            const QString dedupe = resolved.isEmpty() ? QStringLiteral("u:") + link.target : resolved;
            if (!resolved.isEmpty() && seenOut.contains(dedupe)) {
                continue;
            }
            if (!resolved.isEmpty()) {
                seenOut.insert(dedupe);
            }
            if (targetIndex >= 0) {
                outItems.append(richNodeLink(targetIndex, display, accent));
            } else {
                outItems.append(QStringLiteral("<span style=\"color:%1;\">%2</span>")
                                    .arg(warn.name(), richEscape(display)));
            }
        }
    } else {
        // 直接注入图数据时从边表推导出链
        QSet<int> seenTargets;
        for (int i = 0; i < canvas_->layoutResult().edges.size(); ++i) {
            const GraphEdge& edge = canvas_->layoutResult().edges.at(i);
            if (edge.source != nodeIndex || edge.target == nodeIndex
                || seenTargets.contains(edge.target)) {
                continue;
            }
            seenTargets.insert(edge.target);
            outItems.append(richNodeLink(edge.target, nodes.at(edge.target).title, accent));
        }
        outCount = outItems.size();
    }

    if (snapshot != nullptr) {
        const QVector<Backlink> backlinks = snapshot->backlinks.value(node.path);
        backCount = backlinks.size();
        for (int i = 0; i < backlinks.size(); ++i) {
            const Backlink& bl = backlinks.at(i);
            const NoteMeta sourceMeta = snapshot->notes.value(bl.fromPath);
            QString sourceTitle = sourceMeta.title.trimmed();
            if (sourceTitle.isEmpty()) {
                sourceTitle = QFileInfo(bl.fromPath).completeBaseName();
            }
            const int sourceIndex = canvas_->indexForNodeId(bl.fromPath);
            if (sourceIndex >= 0) {
                backItems.append(richNodeLink(sourceIndex, sourceTitle, accent));
            } else {
                backItems.append(richEscape(sourceTitle));
            }
        }
    } else {
        QSet<int> seenSources;
        for (int i = 0; i < canvas_->layoutResult().edges.size(); ++i) {
            const GraphEdge& edge = canvas_->layoutResult().edges.at(i);
            if (edge.target != nodeIndex || edge.source == nodeIndex
                || seenSources.contains(edge.source)) {
                continue;
            }
            seenSources.insert(edge.source);
            backItems.append(richNodeLink(edge.source, nodes.at(edge.source).title, accent));
        }
        backCount = backItems.size();
    }

    detailStats_->setText(QStringLiteral("出链 %1 · 反链 %2").arg(outCount).arg(backCount));

    if (outItems.isEmpty()) {
        detailOutlinks_->setText(QStringLiteral("<b>出链</b><br><span style=\"color:%1;\">无出链</span>")
                                     .arg(muted.name()));
    } else {
        detailOutlinks_->setText(QStringLiteral("<b>出链</b><br>")
                                 + outItems.join(QStringLiteral("<br>")));
    }
    if (backItems.isEmpty()) {
        detailBacklinks_->setText(QStringLiteral("<b>反向链接</b><br><span style=\"color:%1;\">暂无反向链接</span>")
                                      .arg(muted.name()));
    } else {
        detailBacklinks_->setText(QStringLiteral("<b>反向链接</b><br>")
                                  + backItems.join(QStringLiteral("<br>")));
    }
    openNoteButton_->setEnabled(!selectedPath_.isEmpty());
}

void KnowledgeGraphDialog::onNodeSelected(int index)
{
    updateDetail(index);
}

void KnowledgeGraphDialog::onNodeActivated(int index)
{
    if (canvas_ == nullptr) {
        return;
    }
    const QVector<GraphNode>& nodes = canvas_->layoutResult().nodes;
    if (index < 0 || index >= nodes.size()) {
        return;
    }
    const GraphNode& node = nodes.at(index);
    if (!node.unresolved && !node.path.isEmpty()) {
        emit openFileRequested(node.path);
    }
}

void KnowledgeGraphDialog::onOpenNoteClicked()
{
    if (!selectedPath_.isEmpty()) {
        emit openFileRequested(selectedPath_);
    }
}

void KnowledgeGraphDialog::onDetailLinkActivated(const QString& link)
{
    static const QString prefix = QStringLiteral("qingmo-node:");
    if (!link.startsWith(prefix) || canvas_ == nullptr) {
        return;
    }
    bool ok = false;
    const int index = link.mid(prefix.size()).toInt(&ok);
    if (!ok || index < 0 || index >= canvas_->nodeCount()) {
        return;
    }
    canvas_->setSelectedNodeIndex(index);
    canvas_->centerOnNode(index);
}

void KnowledgeGraphDialog::onExportSiteClicked()
{
    if (index_ == nullptr) {
        QMessageBox::information(this, QStringLiteral("导出静态站点"),
                                 QStringLiteral("请先打开一个工作区。"));
        return;
    }
    const QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择静态站点输出目录（空目录或新目录）"), startDir);
    if (dir.isEmpty()) {
        return;
    }
    SiteExportOptions options;
    options.outputDir = dir;
    const QString rootName = QFileInfo(index_->root()).fileName();
    if (!rootName.isEmpty()) {
        options.siteTitle = rootName;
    }
    const SiteExportResult result = exportStaticSite(*index_, options);
    if (result.ok) {
        QString message = QStringLiteral("已导出 %1 篇笔记到：\n%2").arg(result.noteCount).arg(result.indexPath);
        if (!result.warnings.isEmpty()) {
            message += QStringLiteral("\n\n警告（%1）：\n%2")
                           .arg(result.warnings.size())
                           .arg(result.warnings.mid(0, 5).join(QLatin1Char('\n')));
        }
        QMessageBox::information(this, QStringLiteral("导出静态站点"), message);
    } else {
        QMessageBox::warning(this, QStringLiteral("导出静态站点"),
                             QStringLiteral("导出失败：%1").arg(result.error));
    }
}

void KnowledgeGraphDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
}

int KnowledgeGraphDialog::nodeCount() const
{
    return canvas_ != nullptr ? canvas_->nodeCount() : 0;
}

int KnowledgeGraphDialog::edgeCount() const
{
    return canvas_ != nullptr ? canvas_->edgeCount() : 0;
}

QString KnowledgeGraphDialog::selectedNodeId() const
{
    return canvas_ != nullptr ? canvas_->selectedNodeId() : QString();
}

QStringList KnowledgeGraphDialog::matchingNodeIds() const
{
    return canvas_ != nullptr ? canvas_->matchingNodeIds() : QStringList();
}

double KnowledgeGraphDialog::zoomFactor() const
{
    return canvas_ != nullptr ? canvas_->zoomFactor() : 1.0;
}

QPointF KnowledgeGraphDialog::panOffset() const
{
    return canvas_ != nullptr ? canvas_->panOffset() : QPointF();
}

bool KnowledgeGraphDialog::selectNodeById(const QString& id, bool center)
{
    if (canvas_ == nullptr) {
        return false;
    }
    const int index = canvas_->indexForNodeId(id);
    if (index < 0) {
        return false;
    }
    canvas_->setSelectedNodeIndex(index);
    updateDetail(index);
    if (center) {
        canvas_->centerOnNode(index);
    }
    return true;
}

QPointF KnowledgeGraphDialog::nodeScreenPosition(const QString& id) const
{
    if (canvas_ == nullptr) {
        return QPointF(-1.0, -1.0);
    }
    const int index = canvas_->indexForNodeId(id);
    if (index < 0) {
        return QPointF(-1.0, -1.0);
    }
    return canvas_->nodeScreenPosition(index);
}

void KnowledgeGraphDialog::fitToWindow()
{
    if (canvas_ != nullptr) {
        canvas_->fitToWindow();
    }
}

void KnowledgeGraphDialog::resetView()
{
    if (canvas_ != nullptr) {
        canvas_->resetView();
    }
}

void KnowledgeGraphDialog::setSearchText(const QString& text)
{
    if (searchEdit_ != nullptr) {
        if (searchEdit_->text() != text) {
            searchEdit_->setText(text);
        }
    }
    if (canvas_ != nullptr) {
        canvas_->setSearchQuery(text);
    }
}

QString KnowledgeGraphDialog::searchText() const
{
    return searchEdit_ != nullptr ? searchEdit_->text() : QString();
}

QString KnowledgeGraphDialog::statsText() const
{
    return statsLabel_ != nullptr ? statsLabel_->text() : QString();
}

QString KnowledgeGraphDialog::warningText() const
{
    return warningLabel_ != nullptr ? warningLabel_->text() : QString();
}

} // namespace qingmo
