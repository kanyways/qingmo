// QingMo - 高保真预览显示控件（QAbstractScrollArea + QImage，支持滚动/链接/图片点击/键盘可达）
#pragma once

#include "rendering/highfidelityhtmlrenderer.h"

#include <QAbstractScrollArea>
#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QUrl>

class QFocusEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;
class QWheelEvent;

namespace qingmo {

/**
 * 高保真预览控件：显示 HighFidelityHtmlRenderer 输出的 QImage，按逻辑尺寸（CSS px）绘制，
 * 支持 devicePixelRatio 清晰度、垂直滚动条、滚轮与键盘滚动。
 *
 * 交互：
 * - 鼠标左键命中 result.links：内部 `#anchor` 直接滚动到动画/锚点位置并发出 anchorActivated；
 *   其余链接发出 linkActivated(QUrl)，由 DocumentTab 复用现有链接协议处理；
 * - 未命中链接时命中 result.images 且图片已加载：发出 imageActivated(src)；
 * - 键盘 PageUp/PageDown/Home/End/方向键滚动；焦点可见；accessibleName/Description 提供读屏信息。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class HighFidelityPreviewWidget : public QAbstractScrollArea
{
    Q_OBJECT

public:
    /**
     * 构造高保真预览控件。
     * @param parent 父控件。
     */
    explicit HighFidelityPreviewWidget(QWidget* parent = nullptr);

    /**
     * 设置渲染结果（图像与链接/锚点/图片命中区域）；会更新滚动范围并重绘。
     * @param result 高保真渲染结果；失败结果会被忽略（等价于清空显示）。
     */
    void setRenderResult(const HighFidelityRenderResult& result);
    /** 清空当前渲染结果与命中信息。 */
    void clearResult();
    /** 是否已有成功渲染结果。 */
    bool hasRenderResult() const { return !result_.image.isNull() && result_.ok; }
    /** 返回当前渲染结果（只读）。 */
    const HighFidelityRenderResult& renderResult() const { return result_; }
    /** 返回当前渲染图像（只读）。 */
    QImage image() const { return result_.image; }
    /** 返回文档逻辑尺寸（CSS px，考虑 devicePixelRatio 还原）。 */
    QSize documentSize() const;

    /**
     * 设置视口背景色（未绘制图像/图像空白处填充色）。
     * @param color 背景色。
     */
    void setBackgroundColor(const QColor& color);
    /** 返回当前视口背景色。 */
    QColor backgroundColor() const { return backgroundColor_; }

    /**
     * 滚动到指定锚点（按 result.anchors 中 id 匹配）。
     * @param id 锚点 id（可为 URL 编码形式）。
     * @return 找到并滚动返回 true；未找到返回 false。
     */
    bool scrollToAnchor(const QString& id);
    /** 滚动到文档纵坐标（CSS px，顶部对齐）。 */
    void scrollToPosition(int y);
    /** 当前垂直滚动值。 */
    int scrollValue() const;
    /** 当前垂直滚动最大值。 */
    int scrollMaximum() const;
    /** 当前滚动比例 [0,1]；无滚动范围时返回 0。 */
    qreal scrollRatio() const;
    /** 设置滚动比例 [0,1]（自动钳制）。 */
    void setScrollRatio(qreal ratio);

signals:
    /** 点击了非文档内锚点的链接（外链、wiki、任务、图片查看器等）。 */
    void linkActivated(const QUrl& url);
    /** 点击了文档内锚点链接（已自动滚动到对应位置）。 */
    void anchorActivated(const QString& id);
    /** 点击了已加载的图片（仅本地/内部资源图片）。 */
    void imageActivated(const QString& src);
    /** 垂直滚动值变化。 */
    void scrolled(int value, int maximum);
    /** 视口尺寸变化。 */
    void viewportResized();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool viewportEvent(QEvent* event) override;

private:
    void updateScrollBars();
    void updateHover(const QPoint& viewportPos);
    QPointF toDocumentPos(const QPoint& viewportPos) const;
    int linkIndexAt(const QPointF& docPos) const;
    int imageIndexAt(const QPointF& docPos) const;
    void scrollBy(int delta);
    int horizontalOffset() const;

    HighFidelityRenderResult result_;
    QImage image_;
    QColor backgroundColor_ = QColor(QStringLiteral("#FFFFFF"));
    int hoverLinkIndex_ = -1;
    bool hasResult_ = false;
};

} // namespace qingmo
