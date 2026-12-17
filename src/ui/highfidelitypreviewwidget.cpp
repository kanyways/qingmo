// QingMo - 高保真预览显示控件实现
#include "ui/highfidelitypreviewwidget.h"

#include <QEvent>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>

namespace qingmo {

HighFidelityPreviewWidget::HighFidelityPreviewWidget(QWidget* parent)
    : QAbstractScrollArea(parent)
{
    setObjectName(QStringLiteral("HighFidelityPreviewWidget"));
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(40);
    setAccessibleName(QStringLiteral("高保真预览"));
    setAccessibleDescription(QStringLiteral("高保真 HTML/CSS 静态渲染预览，可使用滚轮或方向键滚动"));
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        viewport()->update();
        emit scrolled(value, verticalScrollBar()->maximum());
    });
}

void HighFidelityPreviewWidget::setRenderResult(const HighFidelityRenderResult& result)
{
    result_ = result;
    if (!result_.ok || result_.image.isNull()) {
        result_ = HighFidelityRenderResult();
        image_ = QImage();
        hasResult_ = false;
    } else {
        image_ = result_.image;
        hasResult_ = true;
    }
    hoverLinkIndex_ = -1;
    viewport()->unsetCursor();
    updateScrollBars();
    const QSize size = documentSize();
    setAccessibleDescription(QStringLiteral("高保真预览，文档尺寸 %1×%2 像素，链接 %3 个，图片 %4 张")
                                 .arg(size.width())
                                 .arg(size.height())
                                 .arg(result_.links.size())
                                 .arg(result_.images.size()));
    viewport()->update();
}

void HighFidelityPreviewWidget::clearResult()
{
    result_ = HighFidelityRenderResult();
    image_ = QImage();
    hasResult_ = false;
    hoverLinkIndex_ = -1;
    viewport()->unsetCursor();
    updateScrollBars();
    viewport()->update();
}

QSize HighFidelityPreviewWidget::documentSize() const
{
    if (!hasResult_) {
        return QSize();
    }
    const int width = result_.contentWidth > 0 ? result_.contentWidth : qCeil(result_.documentSize.width());
    const int height = result_.contentHeight > 0 ? result_.contentHeight : qCeil(result_.documentSize.height());
    return QSize(width, height);
}

void HighFidelityPreviewWidget::setBackgroundColor(const QColor& color)
{
    if (!color.isValid()) {
        return;
    }
    backgroundColor_ = color;
    viewport()->update();
}

bool HighFidelityPreviewWidget::scrollToAnchor(const QString& id)
{
    if (id.isEmpty() || !hasResult_) {
        return false;
    }
    QString wanted = id.trimmed();
    if (wanted.startsWith(QLatin1Char('#'))) {
        wanted.remove(0, 1);
    }
    const QString decoded = QUrl::fromPercentEncoding(wanted.toUtf8());
    const QString decodedTrimmed = decoded.trimmed();
    for (const HighFidelityAnchor& anchor : result_.anchors) {
        if (anchor.id == wanted || anchor.id == decoded || anchor.id == decodedTrimmed) {
            const int top = qMax(0, qFloor(anchor.rect.top()) - 12);
            scrollToPosition(top);
            return true;
        }
    }
    return false;
}

void HighFidelityPreviewWidget::scrollToPosition(int y)
{
    QScrollBar* bar = verticalScrollBar();
    bar->setValue(qBound(bar->minimum(), y, bar->maximum()));
}

void HighFidelityPreviewWidget::scrollBy(int delta)
{
    QScrollBar* bar = verticalScrollBar();
    bar->setValue(qBound(bar->minimum(), bar->value() + delta, bar->maximum()));
}

int HighFidelityPreviewWidget::scrollValue() const
{
    return verticalScrollBar()->value();
}

int HighFidelityPreviewWidget::scrollMaximum() const
{
    return verticalScrollBar()->maximum();
}

qreal HighFidelityPreviewWidget::scrollRatio() const
{
    QScrollBar* bar = verticalScrollBar();
    if (!bar || bar->maximum() <= 0) {
        return 0.0;
    }
    return qBound<qreal>(0.0, static_cast<qreal>(bar->value()) / bar->maximum(), 1.0);
}

void HighFidelityPreviewWidget::setScrollRatio(qreal ratio)
{
    QScrollBar* bar = verticalScrollBar();
    if (!bar || bar->maximum() <= 0) {
        return;
    }
    const qreal clamped = qBound<qreal>(0.0, ratio, 1.0);
    bar->setValue(qRound(clamped * bar->maximum()));
}

void HighFidelityPreviewWidget::updateScrollBars()
{
    const int contentHeight = hasResult_ ? qMax(0, qCeil(result_.documentSize.height() > 0
                                                              ? result_.documentSize.height()
                                                              : result_.contentHeight))
                                         : 0;
    const int viewportHeight = qMax(1, viewport()->height());
    const int maximum = qMax(0, contentHeight - viewportHeight);
    QScrollBar* bar = verticalScrollBar();
    {
        const QSignalBlocker blocker(bar);
        bar->setRange(0, maximum);
        bar->setPageStep(viewportHeight);
        bar->setSingleStep(qMax(16, viewportHeight / 20));
        if (bar->value() > maximum) {
            bar->setValue(maximum);
        }
    }
}

void HighFidelityPreviewWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), backgroundColor_);
    if (!hasResult_ || image_.isNull()) {
        return;
    }
    const QSize logical = documentSize();
    const int scroll = verticalScrollBar()->value();
    const QRectF target(horizontalOffset(), -scroll, logical.width(), logical.height());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(target, image_);
    if (hasFocus()) {
        QPen focusPen(palette().color(QPalette::Highlight), 2);
        focusPen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(focusPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(viewport()->rect().adjusted(1, 1, -2, -2));
    }
}

void HighFidelityPreviewWidget::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateScrollBars();
}

bool HighFidelityPreviewWidget::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::Resize) {
        updateScrollBars();
        emit viewportResized();
    } else if (event->type() == QEvent::Leave) {
        if (hoverLinkIndex_ >= 0 || viewport()->cursor().shape() != Qt::ArrowCursor) {
            hoverLinkIndex_ = -1;
            viewport()->unsetCursor();
        }
    }
    return QAbstractScrollArea::viewportEvent(event);
}

int HighFidelityPreviewWidget::horizontalOffset() const
{
    if (!hasResult_) {
        return 0;
    }
    return qMax(0, (viewport()->width() - documentSize().width()) / 2);
}

QPointF HighFidelityPreviewWidget::toDocumentPos(const QPoint& viewportPos) const
{
    return QPointF(viewportPos.x() - horizontalOffset(),
                   viewportPos.y() + verticalScrollBar()->value());
}

int HighFidelityPreviewWidget::linkIndexAt(const QPointF& docPos) const
{
    if (!hasResult_) {
        return -1;
    }
    int best = -1;
    qreal bestArea = 0.0;
    for (int i = 0; i < result_.links.size(); ++i) {
        const QRectF& rect = result_.links.at(i).rect;
        if (rect.width() <= 0.0 || rect.height() <= 0.0) {
            continue;
        }
        if (!rect.contains(docPos)) {
            continue;
        }
        const qreal area = rect.width() * rect.height();
        if (best < 0 || area < bestArea) {
            best = i;
            bestArea = area;
        }
    }
    return best;
}

int HighFidelityPreviewWidget::imageIndexAt(const QPointF& docPos) const
{
    if (!hasResult_) {
        return -1;
    }
    for (int i = 0; i < result_.images.size(); ++i) {
        const HighFidelityImageInfo& info = result_.images.at(i);
        if (info.src.isEmpty() || !info.loaded
            || info.src.trimmed().startsWith(QStringLiteral("qingmo-math://"), Qt::CaseInsensitive)) {
            continue;
        }
        if (info.rect.width() > 0.0 && info.rect.height() > 0.0 && info.rect.contains(docPos)) {
            return i;
        }
    }
    return -1;
}

void HighFidelityPreviewWidget::updateHover(const QPoint& viewportPos)
{
    const QPointF docPos = toDocumentPos(viewportPos);
    const int linkIndex = linkIndexAt(docPos);
    const int imageIndex = linkIndex >= 0 ? -1 : imageIndexAt(docPos);
    if (linkIndex != hoverLinkIndex_ || (linkIndex < 0 && imageIndex >= 0)) {
        hoverLinkIndex_ = linkIndex;
    }
    const bool clickable = linkIndex >= 0 || imageIndex >= 0;
    if (clickable) {
        viewport()->setCursor(Qt::PointingHandCursor);
    } else {
        viewport()->unsetCursor();
    }
}

void HighFidelityPreviewWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    setFocus(Qt::MouseFocusReason);
    const QPointF docPos = toDocumentPos(event->pos());
    const int linkIndex = linkIndexAt(docPos);
    if (linkIndex >= 0) {
        const QString href = result_.links.at(linkIndex).href;
        if (href.startsWith(QLatin1Char('#'))) {
            QString anchor = href.mid(1);
            anchor = QUrl::fromPercentEncoding(anchor.toUtf8());
            scrollToAnchor(anchor);
            emit anchorActivated(anchor);
        } else if (!href.isEmpty()) {
            emit linkActivated(QUrl(href));
        }
        event->accept();
        return;
    }
    const int imageIndex = imageIndexAt(docPos);
    if (imageIndex >= 0) {
        const QString src = result_.images.at(imageIndex).src;
        if (!src.isEmpty()) {
            emit imageActivated(src);
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void HighFidelityPreviewWidget::mouseMoveEvent(QMouseEvent* event)
{
    updateHover(event->pos());
    QAbstractScrollArea::mouseMoveEvent(event);
}

void HighFidelityPreviewWidget::leaveEvent(QEvent* event)
{
    hoverLinkIndex_ = -1;
    viewport()->unsetCursor();
    QAbstractScrollArea::leaveEvent(event);
}

void HighFidelityPreviewWidget::focusInEvent(QFocusEvent* event)
{
    QAbstractScrollArea::focusInEvent(event);
    viewport()->update();
}

void HighFidelityPreviewWidget::focusOutEvent(QFocusEvent* event)
{
    QAbstractScrollArea::focusOutEvent(event);
    viewport()->update();
}

void HighFidelityPreviewWidget::keyPressEvent(QKeyEvent* event)
{
    const int page = qMax(40, qRound(viewport()->height() * 0.9));
    const int line = 48;
    bool handled = true;
    switch (event->key()) {
    case Qt::Key_PageUp:
        scrollBy(-page);
        break;
    case Qt::Key_PageDown:
        scrollBy(page);
        break;
    case Qt::Key_Home:
        scrollToPosition(verticalScrollBar()->minimum());
        break;
    case Qt::Key_End:
        scrollToPosition(verticalScrollBar()->maximum());
        break;
    case Qt::Key_Up:
        scrollBy(-line);
        break;
    case Qt::Key_Down:
        scrollBy(line);
        break;
    case Qt::Key_Left:
    case Qt::Key_Right:
        break;
    default:
        handled = false;
        break;
    }
    if (handled) {
        event->accept();
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void HighFidelityPreviewWidget::wheelEvent(QWheelEvent* event)
{
    QScrollBar* bar = verticalScrollBar();
    if (!bar || bar->maximum() <= 0) {
        event->accept();
        return;
    }
    int delta = 0;
    if (event->pixelDelta().y() != 0) {
        delta = -event->pixelDelta().y();
    } else {
        delta = -qRound(event->angleDelta().y() / 120.0 * qMax(48, bar->singleStep() * 2));
    }
    scrollBy(delta);
    event->accept();
}

} // namespace qingmo
