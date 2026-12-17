// QingMo - 文档思维导图交互视图与对话框实现
#include "ui/mindmapview.h"

#include "core/textfile.h"
#include "theme.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPen>
#include <QPolygonF>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>
#include <utility>

namespace qingmo {

namespace {

/** 颜色有效则返回自身，否则返回回退色。 */
QColor validColor(const QColor& color, const QColor& fallback)
{
    return color.isValid() ? color : fallback;
}

/** 按权重混合两色（weight 越大越接近 to）。 */
QColor mixColor(const QColor& from, const QColor& to, qreal weight)
{
    const qreal w = qBound<qreal>(0.0, weight, 1.0);
    auto mixChannel = [w](int a, int b) {
        return qRound(a + (b - a) * w);
    };
    return QColor(mixChannel(from.red(), to.red()),
                  mixChannel(from.green(), to.green()),
                  mixChannel(from.blue(), to.blue()),
                  mixChannel(from.alpha(), to.alpha()));
}

/** 为指定背景色选择对比度更高的黑 / 白前景色，并确保对比度 ≥ 4.5。 */
QColor readableTextOn(const QColor& background)
{
    const QColor dark(QStringLiteral("#0B1220"));
    const QColor light(Qt::white);
    const QColor base = contrastRatio(light, background) >= contrastRatio(dark, background) ? light : dark;
    return ensureContrast(base, background, 4.5);
}

/** 颜色转 QSS 文本。 */
QString cssColor(const QColor& color)
{
    if (color.alpha() >= 255) {
        return color.name(QColor::HexRgb);
    }
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(color.alpha());
}

/** 圆角矩形路径。 */
QPainterPath roundedRectPath(const QRectF& rect, qreal radius)
{
    QPainterPath path;
    const qreal r = qMax<qreal>(0.0, qMin(radius, qMin(rect.width(), rect.height()) / 2.0));
    path.addRoundedRect(rect, r, r);
    return path;
}

/** 按倍率取整像素尺寸（与导出测试 / 渲染一致）。 */
int scaledPixelSize(qreal value)
{
    return qMax(1, static_cast<int>(qCeil(value)));
}

} // namespace

MindMapColors mindMapColorsForTheme(const Theme& theme)
{
    MindMapColors colors;
    colors.dark = theme.dark;
    const QColor windowBg = validColor(theme.windowBg, theme.dark ? QColor(QStringLiteral("#0F1115")) : QColor(QStringLiteral("#F4F5F7")));
    const QColor panelBg = validColor(theme.panelBg, theme.dark ? QColor(QStringLiteral("#16181D")) : QColor(QStringLiteral("#FFFFFF")));
    const QColor border = validColor(theme.border, theme.dark ? QColor(QStringLiteral("#252A32")) : QColor(QStringLiteral("#E3E5E8")));
    const QColor themeText = validColor(theme.text, theme.dark ? QColor(QStringLiteral("#E6E9ED")) : QColor(QStringLiteral("#1F2328")));
    const QColor themeMuted = validColor(theme.muted, theme.dark ? QColor(QStringLiteral("#8B93A1")) : QColor(QStringLiteral("#676F79")));
    const QColor accent = validColor(theme.accent, theme.dark ? QColor(QStringLiteral("#5BC0DA")) : QColor(QStringLiteral("#085DC2")));

    colors.canvasBg = theme.dark ? mixColor(windowBg, QColor(QStringLiteral("#0B1020")), 0.18)
                                 : mixColor(windowBg, QColor(QStringLiteral("#FFFFFF")), 0.72);
    colors.canvasBorder = border;
    colors.dot = theme.dark ? mixColor(colors.canvasBg, QColor(QStringLiteral("#FFFFFF")), 0.16)
                            : mixColor(colors.canvasBg, QColor(QStringLiteral("#0B1220")), 0.14);
    colors.dot.setAlpha(theme.dark ? 150 : 115);
    colors.cardBg = theme.dark ? mixColor(panelBg, QColor(QStringLiteral("#FFFFFF")), 0.05) : panelBg;
    colors.text = ensureContrast(themeText, colors.cardBg, 4.5);
    colors.muted = ensureContrast(themeMuted, colors.canvasBg, 4.5);
    colors.hintTitle = ensureContrast(themeText, colors.cardBg, 4.5);
    colors.hintSub = ensureContrast(themeMuted, colors.cardBg, 4.5);
    colors.rootFill = theme.dark ? mixColor(accent, QColor(QStringLiteral("#4F46E5")), 0.45)
                                 : mixColor(accent, QColor(QStringLiteral("#312E81")), 0.65);
    colors.rootText = readableTextOn(colors.rootFill);
    colors.selection = theme.dark ? QColor(QStringLiteral("#A5B4FC")) : QColor(QStringLiteral("#4F46E5"));
    colors.hoverRing = theme.dark ? QColor(QStringLiteral("#C7D2FE")) : QColor(QStringLiteral("#818CF8"));
    colors.highlight = theme.dark ? QColor(QStringLiteral("#FBBF24")) : QColor(QStringLiteral("#D97706"));
    colors.shadow = theme.dark ? QColor(0, 0, 0, 120) : QColor(15, 23, 42, 30);
    colors.badgeBorder = colors.cardBg;

    static const char* const kLightBranches[] = {
        "#4F46E5", "#0D9488", "#D97706", "#E11D48",
        "#7C3AED", "#0284C7", "#059669", "#C026D3"
    };
    static const char* const kDarkBranches[] = {
        "#818CF8", "#2DD4BF", "#FBBF24", "#FB7185",
        "#A78BFA", "#38BDF8", "#34D399", "#E879F9"
    };
    const int branchCount = 8;
    colors.branches.reserve(branchCount);
    for (int i = 0; i < branchCount; ++i) {
        colors.branches.append(QColor(QString::fromLatin1(theme.dark ? kDarkBranches[i] : kLightBranches[i])));
    }
    return colors;
}

QColor MindMapColors::branchColor(int index) const
{
    if (branches.isEmpty()) {
        return selection.isValid() ? selection : QColor(QStringLiteral("#4F46E5"));
    }
    const int count = branches.size();
    const int normalized = ((index % count) + count) % count;
    return branches.at(normalized);
}

QColor MindMapColors::branchFill(int index, int depth) const
{
    const QColor base = branchColor(index);
    if (depth <= 1) {
        return mixColor(cardBg, base, dark ? 0.18 : 0.10);
    }
    return mixColor(cardBg, base, dark ? 0.045 : 0.025);
}

QColor MindMapColors::branchBorder(int index, int depth) const
{
    const QColor base = branchColor(index);
    if (depth <= 1) {
        return base;
    }
    return mixColor(base, cardBg, dark ? 0.35 : 0.45);
}

QColor MindMapColors::branchText(int index, int depth) const
{
    return ensureContrast(text, branchFill(index, depth), 4.5);
}

QColor MindMapColors::badgeText(int index) const
{
    return readableTextOn(branchColor(index));
}

MindMapView::MindMapView(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("MindMapView"));
    setAccessibleName(QStringLiteral("文档思维导图视图"));
    setAccessibleDescription(QStringLiteral("显示当前 Markdown 文档标题层级的思维导图，可缩放、平移、折叠节点，双击或回车跳转标题"));
    setToolTip(QStringLiteral("滚轮缩放 · 拖拽平移 · 双击或回车跳转标题 · 空格折叠 / 展开"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(320, 220);

    theme_ = makeTheme(ThemeKind::Light);
    colors_ = mindMapColorsForTheme(theme_);
    style_ = MindMapStyle();
    limits_ = MindMapLimits();
    model_ = buildFromHeadings(QString(), QVector<Heading>(), limits_);
    layout_ = layoutMindMap(model_, style_);
    fitMode_ = true;
    applyFit();
}

MindMapView::~MindMapView() = default;

void MindMapView::setDocument(const QString& title, const QString& markdown)
{
    title_ = title;
    markdown_ = markdown;
    headings_ = extractHeadings(markdown);
    resetWithModel(buildFromHeadings(title_, headings_, limits_));
}

void MindMapView::setHeadings(const QString& title, const QVector<Heading>& headings)
{
    title_ = title;
    headings_ = headings;
    markdown_.clear();
    resetWithModel(buildFromHeadings(title_, headings_, limits_));
}

void MindMapView::setDocumentTitle(const QString& title)
{
    title_ = title;
    resetWithModel(buildFromHeadings(title_, headings_, limits_));
}

void MindMapView::setStyle(const MindMapStyle& style)
{
    style_ = style;
    rebuildLayout(false);
}

void MindMapView::setLimits(const MindMapLimits& limits)
{
    limits_ = limits;
    resetWithModel(buildFromHeadings(title_, headings_, limits_));
}

void MindMapView::setTheme(const Theme& theme)
{
    theme_ = theme;
    colors_ = mindMapColorsForTheme(theme_);
    update();
}

void MindMapView::resetWithModel(MindMapModel model)
{
    model_ = std::move(model);
    selectedId_.clear();
    hoverId_.clear();
    hoverBadge_ = false;
    panning_ = false;
    panButton_ = Qt::NoButton;
    const bool hadSearch = !searchText_.isEmpty();
    searchText_.clear();
    searchMatches_.clear();
    searchFocusIndex_ = -1;
    layout_ = layoutMindMap(model_, style_);
    fitMode_ = true;
    applyFit();
    emit selectionChanged(selectedId_);
    if (hadSearch) {
        emit searchChanged(searchText_, 0);
    }
    emit modelChanged();
    update();
}

void MindMapView::rebuildLayout(bool resetFit)
{
    layout_ = layoutMindMap(model_, style_);
    if (!selectedId_.isEmpty() && !layout_.find(selectedId_)) {
        selectedId_.clear();
        emit selectionChanged(selectedId_);
    }
    if (!hoverId_.isEmpty() && !layout_.find(hoverId_)) {
        hoverId_.clear();
        hoverBadge_ = false;
    }
    rebuildSearchMatches();
    if (resetFit) {
        fitMode_ = true;
    }
    if (fitMode_) {
        applyFit();
    } else {
        update();
    }
    emit modelChanged();
}

void MindMapView::rebuildSearchMatches()
{
    const QString previousFocused = focusedSearchNodeId();
    searchMatches_.clear();
    const QString query = searchText_.trimmed();
    if (!query.isEmpty()) {
        for (const MindMapNodeLayout& node : layout_.nodes) {
            if (node.text.contains(query, Qt::CaseInsensitive)) {
                searchMatches_.append(node.id);
            }
        }
    }
    if (searchMatches_.isEmpty()) {
        searchFocusIndex_ = -1;
        return;
    }
    const int existing = previousFocused.isEmpty() ? -1 : searchMatches_.indexOf(previousFocused);
    searchFocusIndex_ = existing >= 0 ? existing : 0;
}

void MindMapView::applyFit()
{
    const qreal viewWidth = width();
    const qreal viewHeight = height();
    const qreal canvasWidth = layout_.size.width();
    const qreal canvasHeight = layout_.size.height();
    if (viewWidth <= 0.0 || viewHeight <= 0.0 || canvasWidth <= 0.0 || canvasHeight <= 0.0) {
        return;
    }
    const qreal fitScale = qMin(viewWidth / canvasWidth, viewHeight / canvasHeight);
    const qreal newZoom = qBound(kMinZoom, qMin(fitScale, 1.0), kMaxZoom);
    const QPointF newOffset((viewWidth - canvasWidth * newZoom) / 2.0,
                            (viewHeight - canvasHeight * newZoom) / 2.0);
    setTransform(newZoom, newOffset);
}

void MindMapView::setTransform(qreal zoom, const QPointF& offset)
{
    const bool zoomChangedNow = qAbs(zoom - zoom_) > 1e-9;
    zoom_ = zoom;
    offset_ = offset;
    if (zoomChangedNow) {
        emit zoomChanged(zoom_);
    }
    update();
}

void MindMapView::setZoomFactor(qreal zoom)
{
    const qreal clamped = qBound(kMinZoom, zoom, kMaxZoom);
    const QPointF viewportCenter(width() / 2.0, height() / 2.0);
    const QPointF canvasPoint = mapFromViewport(viewportCenter);
    const QPointF newOffset = viewportCenter - canvasPoint * clamped;
    fitMode_ = false;
    setTransform(clamped, newOffset);
}

void MindMapView::zoomIn()
{
    setZoomFactor(zoom_ * 1.2);
}

void MindMapView::zoomOut()
{
    setZoomFactor(zoom_ / 1.2);
}

void MindMapView::zoomReset()
{
    fitMode_ = false;
    const QPointF viewportCenter(width() / 2.0, height() / 2.0);
    const QPointF layoutCenter(layout_.size.width() / 2.0, layout_.size.height() / 2.0);
    setTransform(1.0, viewportCenter - layoutCenter);
}

void MindMapView::fitToWindow()
{
    fitMode_ = true;
    applyFit();
}

void MindMapView::panBy(const QPointF& delta)
{
    offset_ += delta;
    fitMode_ = false;
    update();
}

void MindMapView::centerOnCanvasPoint(const QPointF& canvasPoint)
{
    offset_ = QPointF(width() / 2.0, height() / 2.0) - canvasPoint * zoom_;
    fitMode_ = false;
    update();
}

void MindMapView::ensureNodeVisible(const QString& id)
{
    const MindMapNodeLayout* node = layout_.find(id);
    if (!node || width() <= 0 || height() <= 0) {
        return;
    }
    const QRectF viewportRect = QRectF(rect()).adjusted(24.0, 24.0, -24.0, -24.0);
    const QRectF nodeRect = nodeViewportRect(id);
    if (!viewportRect.contains(nodeRect)) {
        centerOnCanvasPoint(node->rect.center());
    }
}

bool MindMapView::selectNode(const QString& id)
{
    if (id.isEmpty()) {
        clearSelection();
        return true;
    }
    if (!layout_.find(id)) {
        return false;
    }
    if (selectedId_ != id) {
        selectedId_ = id;
        emit selectionChanged(selectedId_);
        update();
    }
    return true;
}

void MindMapView::clearSelection()
{
    if (selectedId_.isEmpty()) {
        return;
    }
    selectedId_.clear();
    emit selectionChanged(selectedId_);
    update();
}

bool MindMapView::activateNode(const QString& id)
{
    const MindMapNodeLayout* node = layout_.find(id);
    if (!node) {
        return false;
    }
    selectNode(id);
    if (node->line < 0) {
        return false;
    }
    emitActivations(*node);
    return true;
}

void MindMapView::activateSelected()
{
    const MindMapNodeLayout* node = layout_.find(selectedId_);
    if (node) {
        emitActivations(*node);
    }
}

void MindMapView::emitActivations(const MindMapNodeLayout& node)
{
    if (node.line < 0) {
        return;
    }
    emit headingActivated(node.line);
    emit openLineRequested(node.line);
}

void MindMapView::setSearchText(const QString& text)
{
    searchText_ = text;
    rebuildSearchMatches();
    if (searchMatches_.isEmpty()) {
        searchFocusIndex_ = -1;
    } else {
        searchFocusIndex_ = 0;
        if (const MindMapNodeLayout* node = layout_.find(searchMatches_.at(0))) {
            centerOnCanvasPoint(node->rect.center());
        }
    }
    emit searchChanged(searchText_, searchMatches_.size());
    update();
}

QString MindMapView::focusedSearchNodeId() const
{
    if (searchMatches_.isEmpty() || searchFocusIndex_ < 0 || searchFocusIndex_ >= searchMatches_.size()) {
        return QString();
    }
    return searchMatches_.at(searchFocusIndex_);
}

int MindMapView::focusNextSearchMatch()
{
    if (searchMatches_.isEmpty()) {
        return -1;
    }
    searchFocusIndex_ = (searchFocusIndex_ + 1) % searchMatches_.size();
    if (const MindMapNodeLayout* node = layout_.find(searchMatches_.at(searchFocusIndex_))) {
        centerOnCanvasPoint(node->rect.center());
    }
    update();
    return searchFocusIndex_;
}

void MindMapView::toggleNodeCollapsed(const QString& id)
{
    if (!model_.toggleCollapsed(id)) {
        return;
    }
    rebuildLayout(false);
}

void MindMapView::expandAll()
{
    model_.expandAll();
    rebuildLayout(false);
}

void MindMapView::collapseAll()
{
    model_.collapseAll(false);
    rebuildLayout(false);
}

int MindMapView::visibleNodeCount() const
{
    return model_.visibleNodeCount();
}

const MindMapNodeLayout* MindMapView::nodeLayout(const QString& id) const
{
    return layout_.find(id);
}

QPointF MindMapView::mapToViewport(const QPointF& canvasPoint) const
{
    return canvasPoint * zoom_ + offset_;
}

QPointF MindMapView::mapFromViewport(const QPointF& viewportPoint) const
{
    if (zoom_ <= 0.0) {
        return viewportPoint;
    }
    return (viewportPoint - offset_) / zoom_;
}

QRectF MindMapView::nodeViewportRect(const QString& id) const
{
    const MindMapNodeLayout* node = layout_.find(id);
    if (!node) {
        return QRectF();
    }
    return QRectF(mapToViewport(node->rect.topLeft()), mapToViewport(node->rect.bottomRight())).normalized();
}

QRectF MindMapView::badgeViewportRect(const QString& id) const
{
    const MindMapNodeLayout* node = layout_.find(id);
    if (!node || !node->hasChildren || node->badgeRect.isEmpty()) {
        return QRectF();
    }
    return QRectF(mapToViewport(node->badgeRect.topLeft()), mapToViewport(node->badgeRect.bottomRight())).normalized();
}

MindMapView::HitResult MindMapView::hitTestPoint(const QPointF& viewportPos) const
{
    const QPointF canvasPoint = mapFromViewport(viewportPos);
    for (int i = layout_.nodes.size() - 1; i >= 0; --i) {
        const MindMapNodeLayout& node = layout_.nodes.at(i);
        if (node.hasChildren && node.badgeRect.contains(canvasPoint)) {
            return {node.id, true};
        }
    }
    for (int i = layout_.nodes.size() - 1; i >= 0; --i) {
        const MindMapNodeLayout& node = layout_.nodes.at(i);
        if (node.rect.contains(canvasPoint)) {
            return {node.id, false};
        }
    }
    return HitResult();
}

QString MindMapView::nodeIdAt(const QPointF& viewportPos, bool* onBadge) const
{
    const HitResult hit = hitTestPoint(viewportPos);
    if (onBadge) {
        *onBadge = hit.onBadge;
    }
    return hit.nodeId;
}

void MindMapView::updateHover(const QPointF& viewportPos)
{
    const HitResult hit = hitTestPoint(viewportPos);
    if (hoverId_ != hit.nodeId || hoverBadge_ != hit.onBadge) {
        hoverId_ = hit.nodeId;
        hoverBadge_ = hit.onBadge;
        update();
    }
    setCursor(hit.nodeId.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
}

void MindMapView::startPan(const QPointF& viewportPos)
{
    panning_ = true;
    lastMousePos_ = viewportPos;
    setCursor(Qt::ClosedHandCursor);
}

void MindMapView::endPan()
{
    panning_ = false;
    panButton_ = Qt::NoButton;
    updateHover(lastMousePos_);
}

void MindMapView::paintViewportDots(QPainter& painter) const
{
    const qreal spacing = 24.0 * zoom_;
    if (spacing < 9.0) {
        return;
    }
    const qreal phaseX = std::fmod(offset_.x(), spacing) + (offset_.x() < 0 ? spacing : 0.0);
    const qreal phaseY = std::fmod(offset_.y(), spacing) + (offset_.y() < 0 ? spacing : 0.0);
    const int maxPoints = 12000;
    QPolygonF points;
    bool full = false;
    for (qreal y = phaseY; y < height() && !full; y += spacing) {
        for (qreal x = phaseX; x < width(); x += spacing) {
            points.append(QPointF(x, y));
            if (points.size() >= maxPoints) {
                full = true;
                break;
            }
        }
    }
    if (points.isEmpty()) {
        return;
    }
    painter.setPen(QPen(colors_.dot, 1.8, Qt::SolidLine, Qt::RoundCap));
    painter.drawPoints(points);
}

void MindMapView::paintExportDots(QPainter& painter) const
{
    const qreal step = 24.0;
    const int cols = static_cast<int>(layout_.size.width() / step) + 1;
    const int rows = static_cast<int>(layout_.size.height() / step) + 1;
    if (cols <= 0 || rows <= 0 || static_cast<qint64>(cols) * rows > 120000) {
        return;
    }
    QPolygonF points;
    points.reserve(cols * rows);
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            points.append(QPointF(col * step, row * step));
        }
    }
    painter.setPen(QPen(colors_.dot, 1.5, Qt::SolidLine, Qt::RoundCap));
    painter.drawPoints(points);
}

void MindMapView::paintCanvas(QPainter& painter, bool exporting, bool transparentBg) const
{
    const bool searchActive = !searchText_.trimmed().isEmpty();
    const QString focusedId = exporting ? QString() : focusedSearchNodeId();

    // 连线：先画边，节点覆盖在连线之上
    for (const MindMapNodeLayout& node : layout_.nodes) {
        if (node.parentId.isEmpty()) {
            continue;
        }
        const bool dim = !exporting && searchActive && !searchMatches_.contains(node.id);
        QColor lineColor = colors_.branchColor(node.branchIndex);
        lineColor.setAlpha(dim ? 55 : 215);
        const qreal width = node.depth == 1 ? 2.4 : (node.depth == 2 ? 1.9 : 1.5);
        painter.setPen(QPen(lineColor, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        const QPointF start = node.parentAnchor;
        const QPointF end = node.childAnchor;
        const qreal dx = end.x() - start.x();
        QPainterPath path(start);
        path.cubicTo(QPointF(start.x() + dx * 0.55, start.y()),
                     QPointF(end.x() - dx * 0.55, end.y()),
                     end);
        painter.drawPath(path);
    }

    // 节点
    for (const MindMapNodeLayout& node : layout_.nodes) {
        const bool dim = !exporting && searchActive && !searchMatches_.contains(node.id);
        const bool selected = !exporting && node.id == selectedId_;
        const bool hovered = !exporting && node.id == hoverId_;
        const bool match = !exporting && searchActive && searchMatches_.contains(node.id);
        const bool focusedMatch = match && node.id == focusedId;
        const bool isRoot = node.depth == 0;
        const qreal radius = isRoot ? node.rect.height() / 2.0 : style_.cornerRadius;

        painter.save();
        if (dim) {
            painter.setOpacity(0.30);
        }
        const QPainterPath cardPath = roundedRectPath(node.rect, radius);

        if (!transparentBg) {
            const QPainterPath shadowPath = roundedRectPath(node.rect.translated(0.0, isRoot ? 3.0 : 2.0), radius);
            painter.fillPath(shadowPath, colors_.shadow);
        }

        if (selected || hovered || match) {
            QColor halo = selected ? colors_.selection : (match ? colors_.highlight : colors_.hoverRing);
            halo.setAlpha(selected ? 70 : (match ? 85 : 45));
            const QPainterPath haloPath = roundedRectPath(node.rect.adjusted(-4.5, -4.5, 4.5, 4.5), radius + 4.5);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(halo, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(haloPath);
        }

        QColor fillColor;
        if (isRoot) {
            fillColor = colors_.rootFill;
        } else {
            fillColor = colors_.branchFill(node.branchIndex, node.depth);
        }
        painter.fillPath(cardPath, fillColor);

        QPen borderPen;
        if (selected) {
            borderPen = QPen(colors_.selection, 2.2);
        } else if (match) {
            borderPen = QPen(colors_.highlight, focusedMatch ? 2.6 : 2.0);
        } else if (hovered) {
            borderPen = QPen(mixColor(colors_.branchColor(node.branchIndex), colors_.hoverRing, 0.5), 1.7);
        } else if (isRoot) {
            borderPen = QPen(mixColor(colors_.rootFill, QColor(Qt::white), 0.16), 1.0);
        } else {
            borderPen = QPen(colors_.branchBorder(node.branchIndex, node.depth), node.depth == 1 ? 1.4 : 1.0);
        }
        painter.setPen(borderPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(cardPath);

        if (!isRoot && node.rect.height() > 12.0) {
            const qreal barWidth = node.depth == 1 ? 3.5 : 2.5;
            const qreal barHeight = qMax<qreal>(4.0, node.rect.height() - 14.0);
            const QRectF barRect(node.rect.left() + 5.0,
                                 node.rect.center().y() - barHeight / 2.0,
                                 barWidth,
                                 barHeight);
            painter.fillPath(roundedRectPath(barRect, barWidth / 2.0),
                             colors_.branchColor(node.branchIndex));
        }

        const QFont font = mindMapNodeFont(style_, node.depth);
        painter.setFont(font);
        const QFontMetricsF metrics(font);
        const qreal lineHeight = qMax<qreal>(metrics.lineSpacing(), 1.0);
        const qreal totalHeight = lineHeight * node.lines.size();
        qreal lineTop = node.rect.center().y() - totalHeight / 2.0;
        painter.setPen(isRoot ? colors_.rootText : colors_.branchText(node.branchIndex, node.depth));
        const QRectF textRect = node.textRect;
        const int alignFlags = isRoot ? (Qt::AlignHCenter | Qt::AlignVCenter)
                                      : (Qt::AlignLeft | Qt::AlignVCenter);
        for (const QString& line : node.lines) {
            const QRectF lineRect(textRect.left(), lineTop, textRect.width(), lineHeight);
            painter.drawText(lineRect, alignFlags, line);
            lineTop += lineHeight;
        }

        if (node.hasChildren) {
            const bool showBadge = exporting ? node.collapsed
                                             : (node.collapsed || hovered || selected);
            if (showBadge) {
                const QColor badgeFill = isRoot ? colors_.rootFill : colors_.branchColor(node.branchIndex);
                painter.setPen(QPen(colors_.badgeBorder, 1.5));
                painter.setBrush(badgeFill);
                painter.drawEllipse(node.badgeRect);
                const QString badgeLabel = node.collapsed
                    ? QStringLiteral("+%1").arg(node.hiddenChildCount)
                    : QStringLiteral("−");
                QFont badgeFont = font;
                badgeFont.setPixelSize(10);
                badgeFont.setBold(true);
                const QFontMetricsF badgeMetrics(badgeFont);
                if (badgeMetrics.horizontalAdvance(badgeLabel) > node.badgeRect.width() - 4.0) {
                    badgeFont.setPixelSize(8);
                }
                painter.setFont(badgeFont);
                painter.setPen(isRoot ? colors_.rootText : colors_.badgeText(node.branchIndex));
                painter.drawText(node.badgeRect, Qt::AlignCenter, badgeLabel);
            }
        }
        painter.restore();
    }

    if (layout_.empty && !layout_.emptyHintRect.isEmpty()) {
        const QRectF hint = layout_.emptyHintRect;
        const QPainterPath hintPath = roundedRectPath(hint, 12.0);
        painter.fillPath(hintPath, colors_.cardBg);
        painter.setPen(QPen(colors_.canvasBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(hintPath);

        QFont titleFont;
        titleFont.setPixelSize(14);
        titleFont.setBold(true);
        painter.setFont(titleFont);
        painter.setPen(colors_.hintTitle);
        painter.drawText(QRectF(hint.left() + 12.0, hint.top() + 5.0, hint.width() - 24.0, 18.0),
                         Qt::AlignCenter,
                         QStringLiteral("当前文档没有标题层级"));

        QFont subFont;
        subFont.setPixelSize(12);
        painter.setFont(subFont);
        painter.setPen(colors_.hintSub);
        painter.drawText(QRectF(hint.left() + 12.0, hint.top() + 23.0, hint.width() - 24.0, 16.0),
                         Qt::AlignCenter,
                         QStringLiteral("在文档中添加 # 标题即可生成思维导图"));
    }
}

void MindMapView::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    const QRectF outer = QRectF(rect());
    if (outer.width() <= 0.0 || outer.height() <= 0.0) {
        return;
    }
    const qreal radius = 12.0;
    QPainterPath clipPath;
    clipPath.addRoundedRect(outer, radius, radius);
    painter.save();
    painter.setClipPath(clipPath);
    painter.fillPath(clipPath, colors_.canvasBg);
    paintViewportDots(painter);
    painter.save();
    painter.translate(offset_);
    painter.scale(zoom_, zoom_);
    paintCanvas(painter, false, false);
    painter.restore();
    painter.restore();

    const bool focused = hasFocus();
    const qreal borderWidth = focused ? 2.0 : 1.0;
    const QRectF borderRect = outer.adjusted(borderWidth / 2.0, borderWidth / 2.0,
                                             -borderWidth / 2.0, -borderWidth / 2.0);
    QPainterPath borderPath;
    borderPath.addRoundedRect(borderRect, qMax<qreal>(1.0, radius - 0.5), qMax<qreal>(1.0, radius - 0.5));
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(focused ? colors_.selection : colors_.canvasBorder, borderWidth));
    painter.drawPath(borderPath);
}

void MindMapView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (fitMode_) {
        applyFit();
    } else {
        update();
    }
}

void MindMapView::mousePressEvent(QMouseEvent* event)
{
    setFocus(Qt::MouseFocusReason);
    const QPointF pos = event->localPos();
    if (event->button() == Qt::MiddleButton) {
        panButton_ = Qt::MiddleButton;
        startPan(pos);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        bool onBadge = false;
        const QString id = nodeIdAt(pos, &onBadge);
        if (!id.isEmpty() && onBadge) {
            toggleNodeCollapsed(id);
            event->accept();
            return;
        }
        if (!id.isEmpty()) {
            selectNode(id);
            event->accept();
            return;
        }
        clearSelection();
        panButton_ = Qt::LeftButton;
        startPan(pos);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void MindMapView::mouseMoveEvent(QMouseEvent* event)
{
    const QPointF pos = event->localPos();
    if (panning_) {
        const QPointF delta = pos - lastMousePos_;
        offset_ += delta;
        lastMousePos_ = pos;
        fitMode_ = false;
        update();
        event->accept();
        return;
    }
    updateHover(pos);
    QWidget::mouseMoveEvent(event);
}

void MindMapView::mouseReleaseEvent(QMouseEvent* event)
{
    if (panning_ && event->button() == panButton_) {
        lastMousePos_ = event->localPos();
        endPan();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void MindMapView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    const HitResult hit = hitTestPoint(event->localPos());
    if (hit.nodeId.isEmpty()) {
        event->ignore();
        return;
    }
    if (hit.onBadge) {
        event->accept();
        return;
    }
    selectNode(hit.nodeId);
    if (const MindMapNodeLayout* node = layout_.find(hit.nodeId)) {
        emitActivations(*node);
    }
    event->accept();
}

void MindMapView::wheelEvent(QWheelEvent* event)
{
    const QPointF angle = event->angleDelta();
    if (angle.y() == 0.0) {
        event->ignore();
        return;
    }
    const qreal steps = angle.y() / 120.0;
    const qreal factor = std::pow(1.14, steps);
    const qreal newZoom = qBound(kMinZoom, zoom_ * factor, kMaxZoom);
    const QPointF anchor = event->position();
    const QPointF canvasPoint = mapFromViewport(anchor);
    offset_ = anchor - canvasPoint * newZoom;
    fitMode_ = false;
    setTransform(newZoom, offset_);
    event->accept();
}

void MindMapView::keyPressEvent(QKeyEvent* event)
{
    const int key = event->key();
    if (key == Qt::Key_Space) {
        if (const MindMapNodeLayout* node = layout_.find(selectedId_)) {
            if (node->hasChildren) {
                toggleNodeCollapsed(node->id);
            }
        }
        event->accept();
        return;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        activateSelected();
        event->accept();
        return;
    }
    if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down) {
        handleArrowKey(key);
        event->accept();
        return;
    }
    if (key == Qt::Key_Plus || key == Qt::Key_Equal) {
        zoomIn();
        event->accept();
        return;
    }
    if (key == Qt::Key_Minus || key == Qt::Key_Underscore) {
        zoomOut();
        event->accept();
        return;
    }
    if (key == Qt::Key_0) {
        fitToWindow();
        event->accept();
        return;
    }
    if (key == Qt::Key_1) {
        zoomReset();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void MindMapView::handleArrowKey(int key)
{
    const int count = layout_.nodes.size();
    if (count <= 0) {
        return;
    }
    int index = -1;
    for (int i = 0; i < count; ++i) {
        if (layout_.nodes.at(i).id == selectedId_) {
            index = i;
            break;
        }
    }
    QString targetId;
    if (index < 0) {
        if (key == Qt::Key_Down || key == Qt::Key_Right) {
            targetId = layout_.nodes.first().id;
        } else if (key == Qt::Key_Up) {
            targetId = layout_.nodes.last().id;
        }
    } else {
        const MindMapNodeLayout& current = layout_.nodes.at(index);
        if (key == Qt::Key_Left) {
            if (!current.parentId.isEmpty()) {
                targetId = current.parentId;
            }
        } else if (key == Qt::Key_Right) {
            for (int i = index + 1; i < count; ++i) {
                if (layout_.nodes.at(i).parentId == current.id) {
                    targetId = layout_.nodes.at(i).id;
                    break;
                }
            }
        } else if (key == Qt::Key_Up) {
            if (index > 0) {
                targetId = layout_.nodes.at(index - 1).id;
            }
        } else if (key == Qt::Key_Down) {
            if (index + 1 < count) {
                targetId = layout_.nodes.at(index + 1).id;
            }
        }
    }
    if (!targetId.isEmpty()) {
        selectNode(targetId);
        ensureNodeVisible(targetId);
    }
}

void MindMapView::leaveEvent(QEvent* event)
{
    if (!hoverId_.isEmpty() || hoverBadge_) {
        hoverId_.clear();
        hoverBadge_ = false;
        update();
    }
    if (!panning_) {
        setCursor(Qt::ArrowCursor);
    }
    QWidget::leaveEvent(event);
}

bool MindMapView::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const QString id = nodeIdAt(QPointF(help->pos()));
        const MindMapNodeLayout* node = layout_.find(id);
        if (!node) {
            QToolTip::hideText();
            event->ignore();
            return true;
        }
        QString tip = node->text;
        if (node->line >= 0) {
            tip += QStringLiteral("\n第 %1 行").arg(node->line + 1);
        }
        if (node->hasChildren && node->collapsed) {
            tip += QStringLiteral("\n已折叠 %1 个子节点").arg(node->hiddenChildCount);
        }
        QToolTip::showText(help->globalPos(), tip, this);
        return true;
    }
    return QWidget::event(event);
}

void MindMapView::focusInEvent(QFocusEvent* event)
{
    QWidget::focusInEvent(event);
    update();
}

void MindMapView::focusOutEvent(QFocusEvent* event)
{
    QWidget::focusOutEvent(event);
    update();
}

QSize MindMapView::sizeHint() const
{
    return QSize(760, 500);
}

QImage MindMapView::renderToImage(qreal scale, bool transparent, QString* error) const
{
    if (error) {
        error->clear();
    }
    const qreal useScale = scale > 0.0 ? scale : kExportScale;
    const qreal canvasWidth = layout_.size.width();
    const qreal canvasHeight = layout_.size.height();
    if (canvasWidth <= 0.0 || canvasHeight <= 0.0) {
        if (error) {
            *error = QStringLiteral("导出 PNG 失败：当前没有可导出的思维导图内容。");
        }
        return QImage();
    }
    const qint64 outWidth = static_cast<qint64>(qCeil(canvasWidth * useScale));
    const qint64 outHeight = static_cast<qint64>(qCeil(canvasHeight * useScale));
    const int maxEdge = 16384;
    const qint64 maxPixels = 64LL * 1024LL * 1024LL;
    if (outWidth > maxEdge || outHeight > maxEdge || outWidth * outHeight > maxPixels) {
        if (error) {
            *error = QStringLiteral("导出的图片尺寸过大（%1 × %2 像素），请折叠部分分支后重试。")
                         .arg(outWidth)
                         .arg(outHeight);
        }
        return QImage();
    }
    QImage image(scaledPixelSize(canvasWidth * useScale),
                 scaledPixelSize(canvasHeight * useScale),
                 QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        if (error) {
            *error = QStringLiteral("导出 PNG 失败：无法分配图像内存。");
        }
        return QImage();
    }
    image.fill(transparent ? QColor(Qt::transparent) : colors_.canvasBg);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.scale(useScale, useScale);
    if (!transparent) {
        paintExportDots(painter);
    }
    paintCanvas(painter, true, transparent);
    painter.end();
    return image;
}

bool MindMapView::exportPng(const QString& filePath, qreal scale, bool transparent, QString* error) const
{
    if (error) {
        error->clear();
    }
    if (filePath.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("导出 PNG 失败：文件路径为空。");
        }
        return false;
    }
    QImage image = renderToImage(scale, transparent, error);
    if (image.isNull()) {
        return false;
    }
    if (!image.save(filePath, "PNG")) {
        if (error) {
            *error = QStringLiteral("导出 PNG 失败：无法写入文件 %1").arg(QDir::toNativeSeparators(filePath));
        }
        return false;
    }
    return true;
}

// ---- MindMapDialog ----

MindMapDialog::MindMapDialog(QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("MindMapDialog"));
    setWindowTitle(QStringLiteral("思维导图"));
    setModal(false);
    setWindowModality(Qt::NonModal);
    setMinimumSize(760, 520);
    resize(1040, 720);
    setSizeGripEnabled(false);
    setAccessibleName(QStringLiteral("文档思维导图"));
    setAccessibleDescription(QStringLiteral("以思维导图展示当前文档标题层级，可缩放、平移、折叠、搜索并跳转标题"));
    theme_ = makeTheme(ThemeKind::Light);
    buildUi();
    view_->setTheme(theme_);
    applyAppearance();
    updateHeader();
}

MindMapDialog::~MindMapDialog() = default;

void MindMapDialog::buildUi()
{
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(14, 12, 14, 12);
    rootLayout->setSpacing(10);

    auto* header = new QHBoxLayout();
    header->setContentsMargins(2, 0, 2, 0);
    header->setSpacing(10);

    titleLabel_ = new QLabel(this);
    titleLabel_->setObjectName(QStringLiteral("MindMapTitleLabel"));
    titleLabel_->setTextFormat(Qt::PlainText);
    titleLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    titleLabel_->setMinimumWidth(80);
    titleLabel_->setAccessibleName(QStringLiteral("文档标题"));

    metaLabel_ = new QLabel(this);
    metaLabel_->setObjectName(QStringLiteral("MindMapMetaLabel"));
    metaLabel_->setAccessibleName(QStringLiteral("节点数量与搜索匹配信息"));

    zoomLabel_ = new QLabel(this);
    zoomLabel_->setObjectName(QStringLiteral("MindMapZoomLabel"));
    zoomLabel_->setAccessibleName(QStringLiteral("当前缩放比例"));

    searchEdit_ = new QLineEdit(this);
    searchEdit_->setObjectName(QStringLiteral("MindMapSearchEdit"));
    searchEdit_->setPlaceholderText(QStringLiteral("搜索节点…"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setMinimumWidth(150);
    searchEdit_->setMaximumWidth(220);
    searchEdit_->setFixedHeight(32);
    searchEdit_->setToolTip(QStringLiteral("输入关键字高亮匹配节点并自动定位，回车切换到下一个匹配 (Ctrl+F)"));
    searchEdit_->setAccessibleName(QStringLiteral("搜索思维导图节点"));

    header->addWidget(titleLabel_, 1);
    header->addWidget(metaLabel_, 0);
    header->addWidget(zoomLabel_, 0);
    header->addWidget(searchEdit_, 0);
    rootLayout->addLayout(header);

    auto* toolbar = new QHBoxLayout();
    toolbar->setContentsMargins(2, 0, 2, 0);
    toolbar->setSpacing(6);

    auto makeButton = [this](const QString& text,
                             const QString& objectName,
                             const QString& toolTip,
                             const QString& accessibleName) {
        auto* button = new QPushButton(text, this);
        button->setObjectName(objectName);
        button->setToolTip(toolTip);
        button->setAccessibleName(accessibleName);
        button->setAutoDefault(false);
        button->setDefault(false);
        button->setFocusPolicy(Qt::TabFocus);
        button->setFixedHeight(32);
        return button;
    };

    fitButton_ = makeButton(QStringLiteral("适合窗口"),
                            QStringLiteral("MindMapFitButton"),
                            QStringLiteral("缩放并居中显示完整思维导图 (0)"),
                            QStringLiteral("适合窗口显示完整思维导图"));
    zoomOutButton_ = makeButton(QStringLiteral("缩小"),
                                QStringLiteral("MindMapZoomOutButton"),
                                QStringLiteral("缩小视图 (-)"),
                                QStringLiteral("缩小思维导图"));
    resetZoomButton_ = makeButton(QStringLiteral("100%"),
                                  QStringLiteral("MindMapResetZoomButton"),
                                  QStringLiteral("重置为 100% 并居中 (1)"),
                                  QStringLiteral("重置思维导图缩放为 100%"));
    zoomInButton_ = makeButton(QStringLiteral("放大"),
                               QStringLiteral("MindMapZoomInButton"),
                               QStringLiteral("放大视图 (+)"),
                               QStringLiteral("放大思维导图"));
    expandAllButton_ = makeButton(QStringLiteral("全部展开"),
                                  QStringLiteral("MindMapExpandAllButton"),
                                  QStringLiteral("展开全部折叠的节点"),
                                  QStringLiteral("展开全部思维导图节点"));
    collapseAllButton_ = makeButton(QStringLiteral("全部折叠"),
                                    QStringLiteral("MindMapCollapseAllButton"),
                                    QStringLiteral("折叠所有分支（保留中心主题与一级分支）"),
                                    QStringLiteral("折叠全部思维导图分支"));
    transparentButton_ = makeButton(QStringLiteral("透明底"),
                                    QStringLiteral("MindMapTransparentButton"),
                                    QStringLiteral("开启后导出的 PNG 使用透明背景（不绘制画布底色、点阵与投影）"),
                                    QStringLiteral("导出透明背景 PNG"));
    transparentButton_->setCheckable(true);
    transparentButton_->setChecked(false);
    exportButton_ = makeButton(QStringLiteral("导出 PNG…"),
                               QStringLiteral("MindMapExportButton"),
                               QStringLiteral("按当前布局导出 2x 清晰 PNG 图片"),
                               QStringLiteral("导出思维导图为 PNG 图片"));
    closeButton_ = makeButton(QStringLiteral("关闭"),
                              QStringLiteral("MindMapCloseButton"),
                              QStringLiteral("关闭思维导图窗口 (Esc)"),
                              QStringLiteral("关闭思维导图窗口"));

    toolbar->addWidget(fitButton_);
    toolbar->addSpacing(2);
    toolbar->addWidget(zoomOutButton_);
    toolbar->addWidget(resetZoomButton_);
    toolbar->addWidget(zoomInButton_);
    toolbar->addSpacing(4);
    toolbar->addWidget(expandAllButton_);
    toolbar->addWidget(collapseAllButton_);
    toolbar->addStretch(1);
    toolbar->addWidget(transparentButton_);
    toolbar->addWidget(exportButton_);
    toolbar->addWidget(closeButton_);
    rootLayout->addLayout(toolbar);

    view_ = new MindMapView(this);
    view_->setObjectName(QStringLiteral("MindMapView"));
    view_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    rootLayout->addWidget(view_, 1);

    connect(view_, &MindMapView::zoomChanged, this, [this](qreal) { updateZoomLabel(); });
    connect(view_, &MindMapView::modelChanged, this, &MindMapDialog::updateMetaLabel);
    connect(view_, &MindMapView::searchChanged, this, [this](const QString&, int) { updateMetaLabel(); });
    connect(view_, &MindMapView::headingActivated, this, &MindMapDialog::headingActivated);
    connect(view_, &MindMapView::openLineRequested, this, &MindMapDialog::openLineRequested);

    connect(fitButton_, &QPushButton::clicked, view_, &MindMapView::fitToWindow);
    connect(zoomOutButton_, &QPushButton::clicked, view_, &MindMapView::zoomOut);
    connect(resetZoomButton_, &QPushButton::clicked, view_, &MindMapView::zoomReset);
    connect(zoomInButton_, &QPushButton::clicked, view_, &MindMapView::zoomIn);
    connect(expandAllButton_, &QPushButton::clicked, view_, &MindMapView::expandAll);
    connect(collapseAllButton_, &QPushButton::clicked, view_, &MindMapView::collapseAll);
    connect(exportButton_, &QPushButton::clicked, this, &MindMapDialog::exportWithDialog);
    connect(closeButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(searchEdit_, &QLineEdit::textChanged, this, &MindMapDialog::onSearchTextChanged);
    connect(searchEdit_, &QLineEdit::returnPressed, this, [this]() { view_->focusNextSearchMatch(); });

    setTabOrder(searchEdit_, view_);
    setTabOrder(view_, fitButton_);
    setTabOrder(fitButton_, zoomOutButton_);
    setTabOrder(zoomOutButton_, resetZoomButton_);
    setTabOrder(resetZoomButton_, zoomInButton_);
    setTabOrder(zoomInButton_, expandAllButton_);
    setTabOrder(expandAllButton_, collapseAllButton_);
    setTabOrder(collapseAllButton_, exportButton_);
    setTabOrder(exportButton_, closeButton_);
}

void MindMapDialog::setDocument(const QString& title, const QString& markdown)
{
    if (searchEdit_) {
        QSignalBlocker blocker(searchEdit_);
        searchEdit_->clear();
    }
    view_->setDocument(title, markdown);
    updateHeader();
}

void MindMapDialog::setHeadings(const QString& title, const QVector<Heading>& headings)
{
    if (searchEdit_) {
        QSignalBlocker blocker(searchEdit_);
        searchEdit_->clear();
    }
    view_->setHeadings(title, headings);
    updateHeader();
}

void MindMapDialog::setDocumentTitle(const QString& title)
{
    if (searchEdit_) {
        QSignalBlocker blocker(searchEdit_);
        searchEdit_->clear();
    }
    view_->setDocumentTitle(title);
    updateHeader();
}

QString MindMapDialog::documentTitle() const
{
    return view_ ? view_->documentTitle() : QString();
}

bool MindMapDialog::exportPng(const QString& filePath, bool transparent, QString* error) const
{
    if (error) {
        error->clear();
    }
    if (!view_) {
        if (error) {
            *error = QStringLiteral("导出 PNG 失败：思维导图视图不可用。");
        }
        return false;
    }
    return view_->exportPng(filePath, MindMapView::kExportScale, transparent, error);
}

void MindMapDialog::setTheme(const Theme& theme)
{
    theme_ = theme;
    if (view_) {
        view_->setTheme(theme_);
    }
    applyAppearance();
}

void MindMapDialog::applyAppearance()
{
    const bool dark = theme_.dark;
    const QColor windowBg = validColor(theme_.windowBg, dark ? QColor(QStringLiteral("#0F1115")) : QColor(QStringLiteral("#F4F5F7")));
    const QColor panelBg = validColor(theme_.panelBg, dark ? QColor(QStringLiteral("#16181D")) : QColor(QStringLiteral("#FFFFFF")));
    const QColor border = validColor(theme_.border, dark ? QColor(QStringLiteral("#252A32")) : QColor(QStringLiteral("#E3E5E8")));
    const QColor themeText = validColor(theme_.text, dark ? QColor(QStringLiteral("#E6E9ED")) : QColor(QStringLiteral("#1F2328")));
    const QColor themeMuted = validColor(theme_.muted, dark ? QColor(QStringLiteral("#8B93A1")) : QColor(QStringLiteral("#676F79")));
    const QColor accent = validColor(theme_.accent, dark ? QColor(QStringLiteral("#5BC0DA")) : QColor(QStringLiteral("#4F46E5")));
    const QColor text = ensureContrast(themeText, windowBg, 4.5);
    const QColor muted = ensureContrast(themeMuted, windowBg, 4.5);
    const QColor hover = validColor(theme_.hover, dark ? QColor(QStringLiteral("#1E222A")) : QColor(QStringLiteral("#EBEEF2")));
    const QColor pressed = mixColor(hover, border, 0.55);
    const QColor inputBg = validColor(theme_.editorBg, panelBg);
    const QColor selection = validColor(theme_.selection, dark ? QColor(QStringLiteral("#24313B")) : QColor(QStringLiteral("#D9E6EE")));
    const QColor accentText = readableTextOn(accent);
    const QColor accentHover = dark ? mixColor(accent, QColor(Qt::white), 0.14)
                                    : mixColor(accent, QColor(Qt::black), 0.14);

    QString qss = QStringLiteral(R"QSS(
QDialog#MindMapDialog { background: @window@; }
QLabel#MindMapTitleLabel { color: @text@; font-size: 15px; font-weight: 600; background: transparent; }
QLabel#MindMapMetaLabel, QLabel#MindMapZoomLabel { color: @muted@; font-size: 12px; background: transparent; }
QLineEdit#MindMapSearchEdit { background: @input@; color: @text@; border: 1px solid @border@; border-radius: 7px; padding: 4px 9px; selection-background-color: @selection@; selection-color: @text@; }
QLineEdit#MindMapSearchEdit:focus { border: 1px solid @accent@; }
QPushButton { background: @panel@; color: @text@; border: 1px solid @border@; border-radius: 7px; padding: 5px 11px; font-size: 12px; }
QPushButton:hover { background: @hover@; }
QPushButton:pressed { background: @pressed@; }
QPushButton:checked { background: @accent@; color: @accentText@; border: 1px solid @accent@; }
QPushButton:checked:hover { background: @accentHover@; border: 1px solid @accentHover@; }
QPushButton:focus { border: 2px solid @accent@; padding: 4px 10px; }
QPushButton:disabled { color: @muted@; }
)QSS");
    qss.replace(QStringLiteral("@window@"), cssColor(windowBg));
    qss.replace(QStringLiteral("@text@"), cssColor(text));
    qss.replace(QStringLiteral("@muted@"), cssColor(muted));
    qss.replace(QStringLiteral("@input@"), cssColor(inputBg));
    qss.replace(QStringLiteral("@border@"), cssColor(border));
    qss.replace(QStringLiteral("@selection@"), cssColor(selection));
    qss.replace(QStringLiteral("@accent@"), cssColor(accent));
    qss.replace(QStringLiteral("@accentText@"), cssColor(accentText));
    qss.replace(QStringLiteral("@accentHover@"), cssColor(accentHover));
    qss.replace(QStringLiteral("@panel@"), cssColor(panelBg));
    qss.replace(QStringLiteral("@hover@"), cssColor(hover));
    qss.replace(QStringLiteral("@pressed@"), cssColor(pressed));
    setStyleSheet(qss);

    if (searchEdit_) {
        QPalette palette = searchEdit_->palette();
        palette.setColor(QPalette::PlaceholderText, muted);
        searchEdit_->setPalette(palette);
    }
    if (QStyle* currentStyle = style()) {
        currentStyle->unpolish(this);
        currentStyle->polish(this);
    }
    update();
}

void MindMapDialog::updateHeader()
{
    const QString rawTitle = view_ ? view_->documentTitle().trimmed() : QString();
    const QString displayTitle = rawTitle.isEmpty() ? QStringLiteral("未命名文档") : rawTitle;
    if (titleLabel_) {
        titleLabel_->setText(displayTitle);
        titleLabel_->setToolTip(displayTitle);
    }
    setWindowTitle(QStringLiteral("思维导图 — %1").arg(displayTitle));
    updateMetaLabel();
    updateZoomLabel();
}

void MindMapDialog::updateMetaLabel()
{
    if (!metaLabel_ || !view_) {
        return;
    }
    const MindMapModel& model = view_->model();
    QString meta = QStringLiteral("%1 个节点").arg(model.nodeCount());
    if (model.truncated) {
        meta += QStringLiteral("（已截断）");
    }
    if (view_->isSearchActive()) {
        const int matches = view_->searchMatchCount();
        if (matches > 0) {
            meta += QStringLiteral(" · 匹配 %1 项").arg(matches);
        } else {
            meta += QStringLiteral(" · 无匹配");
        }
    }
    metaLabel_->setText(meta);
}

void MindMapDialog::updateZoomLabel()
{
    if (!zoomLabel_ || !view_) {
        return;
    }
    zoomLabel_->setText(QStringLiteral("缩放 %1%").arg(qRound(view_->zoomFactor() * 100.0)));
}

void MindMapDialog::onSearchTextChanged(const QString& text)
{
    if (view_) {
        view_->setSearchText(text);
    }
}

void MindMapDialog::exportWithDialog()
{
    QString baseName = view_ ? view_->documentTitle().trimmed() : QString();
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("思维导图");
    }
    QString safeName;
    for (const QChar ch : baseName) {
        if (ch.unicode() < 0x20 || QStringLiteral("\\/:*?\"<>|").contains(ch)) {
            safeName.append(QLatin1Char('_'));
        } else {
            safeName.append(ch);
        }
    }
    safeName = safeName.trimmed();
    if (safeName.isEmpty()) {
        safeName = QStringLiteral("思维导图");
    }
    QString directory = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath();
    }
    const QString suggested = QDir(directory).filePath(safeName + QStringLiteral(".png"));
    QString path = QFileDialog::getSaveFileName(this,
                                                QStringLiteral("导出思维导图 PNG"),
                                                suggested,
                                                QStringLiteral("PNG 图片 (*.png)"));
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".png");
    }
    QString error;
    const bool transparent = transparentButton_ && transparentButton_->isChecked();
    if (!view_->exportPng(path, MindMapView::kExportScale, transparent, &error)) {
        QMessageBox::warning(this,
                             QStringLiteral("导出失败"),
                             error.isEmpty() ? QStringLiteral("导出 PNG 失败。") : error);
        return;
    }
    QMessageBox::information(this,
                             QStringLiteral("导出成功"),
                             QStringLiteral("已导出思维导图 PNG：\n%1").arg(QDir::toNativeSeparators(path)));
}

void MindMapDialog::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_F && (event->modifiers() & Qt::ControlModifier)) {
        if (searchEdit_) {
            searchEdit_->setFocus(Qt::ShortcutFocusReason);
            searchEdit_->selectAll();
        }
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

void MindMapDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    if (view_ && !view_->hasFocus() && !(searchEdit_ && searchEdit_->hasFocus())) {
        view_->setFocus(Qt::OtherFocusReason);
    }
}

} // namespace qingmo
