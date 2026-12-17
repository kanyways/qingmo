// QingMo - 应用内置线性图标实现（24x24 设计网格，运行时按尺寸渲染）
// 几何风格参考 Lucide Icons（ISC 许可）的 24 网格单色线性语言，全部路径为原创重绘。
#include "ui/appicons.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace qingmo {

namespace {

/** 统一设计网格尺寸（24px 网格，主体占 3..21 共 18px，安全区 2px）。 */
constexpr qreal kGridSize = 24.0;
/** 主描边线宽（24 网格单位，约等于旧 64 网格 5.2 对应的现代观感）。 */
constexpr qreal kIconStroke = 1.75;
/** 图标内部细线（如表格内格线）。 */
constexpr qreal kInnerStroke = 1.25;
/** 禁用态不透明度（与实色渲染后统一相乘，避免交叉描边叠深）。 */
constexpr qreal kDisabledOpacity = 0.4;

void applyStroke(QPainter& p, const QColor& color, qreal width = kIconStroke)
{
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
}

void fillDot(QPainter& p, const QColor& color, const QPointF& center, qreal radius)
{
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(center, radius, radius);
    p.restore();
}

/** 折角文档页轮廓：左上圆角、右上切角、右下左上圆角。 */
QPainterPath foldedPagePath(qreal left = 5.0, qreal top = 3.0, qreal right = 19.0,
                            qreal bottom = 21.0, qreal fold = 5.0, qreal r = 2.0)
{
    QPainterPath path;
    path.moveTo(left + r, top);
    path.lineTo(right - fold, top);
    path.lineTo(right, top + fold);
    path.lineTo(right, bottom - r);
    path.arcTo(QRectF(right - 2 * r, bottom - 2 * r, 2 * r, 2 * r), 0, -90);
    path.lineTo(left + r, bottom);
    path.arcTo(QRectF(left, bottom - 2 * r, 2 * r, 2 * r), 270, -90);
    path.lineTo(left, top + r);
    path.arcTo(QRectF(left, top, 2 * r, 2 * r), 180, -90);
    path.closeSubpath();
    return path;
}

/** 折角页的折痕线：竖边 + 横边。 */
QPainterPath pageFoldPath(qreal right = 19.0, qreal top = 3.0, qreal fold = 5.0)
{
    QPainterPath path;
    path.moveTo(right - fold, top);
    path.lineTo(right - fold, top + fold);
    path.lineTo(right, top + fold);
    return path;
}

/** 标准文件夹轮廓：顶部标签 + 圆角外框（3..21 x top..bottom）。 */
QPainterPath closedFolderPath(qreal top = 3.5, qreal bottom = 20.5)
{
    const qreal left = 3.0;
    const qreal right = 21.0;
    const qreal bodyTop = top + 3.8;
    QPainterPath path;
    path.moveTo(left, bottom - 2);
    path.lineTo(left, top + 2);
    path.arcTo(QRectF(left, top, 4, 4), 180, -90);
    path.lineTo(9.0, top);
    path.cubicTo(10.3, top, 10.9, bodyTop, 12.6, bodyTop);
    path.lineTo(right - 2, bodyTop);
    path.arcTo(QRectF(right - 4, bodyTop, 4, 4), 90, -90);
    path.lineTo(right, bottom - 2);
    path.arcTo(QRectF(right - 4, bottom - 4, 4, 4), 0, -90);
    path.lineTo(left + 2, bottom);
    path.arcTo(QRectF(left, bottom - 4, 4, 4), 270, -90);
    path.closeSubpath();
    return path;
}

/** 放大镜镜片 + 右下手柄（Search / ZoomIn / ZoomOut 共用）。 */
void drawMagnifier(QPainter& p)
{
    p.drawEllipse(QPointF(11, 11), 7, 7);
    p.drawLine(QPointF(15.9, 15.9), QPointF(20.2, 20.2));
}

void drawIcon(QPainter& p, AppIcon icon, const QColor& color, bool compact)
{
    applyStroke(p, color);

    switch (icon) {
    case AppIcon::New: {
        // 折角页 + 中置加号
        p.drawPath(foldedPagePath());
        p.drawPath(pageFoldPath());
        p.drawLine(QPointF(12, 11.5), QPointF(12, 17.5));
        p.drawLine(QPointF(9, 14.5), QPointF(15, 14.5));
        break;
    }
    case AppIcon::Open: {
        // 打开文件：折角页 + 页内向右进入箭头（区别于 FolderOpen 文件夹）
        p.drawPath(foldedPagePath());
        p.drawPath(pageFoldPath());
        p.drawLine(QPointF(8.5, 14.5), QPointF(16.0, 14.5));
        p.drawPolyline(QPolygonF({QPointF(13.2, 11.7), QPointF(16.0, 14.5),
                                  QPointF(13.2, 17.3)}));
        break;
    }
    case AppIcon::FolderOpen: {
        // 打开文件夹：后层标签背板 + 向左前倾的外翻前板（左右不对称，避免读成容器）
        QPainterPath back;
        back.moveTo(5.0, 19.0);
        back.arcTo(QRectF(3.0, 15.0, 4.0, 4.0), 270, -90);
        back.lineTo(3.0, 6.0);
        back.arcTo(QRectF(3.0, 4.0, 4.0, 4.0), 180, -90);
        back.lineTo(9.0, 4.0);
        back.cubicTo(10.3, 4.0, 10.9, 7.4, 12.4, 7.4);
        back.lineTo(17.0, 7.4);
        back.arcTo(QRectF(15.0, 7.4, 4.0, 4.0), 90, -90);
        back.lineTo(19.0, 11.0);
        p.drawPath(back);

        QPainterPath front;
        front.moveTo(10.3, 11.0);
        front.lineTo(19.5, 11.0);
        front.quadTo(21.0, 11.0, 20.44, 12.39);
        front.lineTo(17.76, 19.01);
        front.quadTo(17.2, 20.4, 15.7, 20.4);
        front.lineTo(6.5, 20.4);
        front.quadTo(5.0, 20.4, 5.56, 19.01);
        front.lineTo(8.24, 12.39);
        front.quadTo(8.8, 11.0, 10.3, 11.0);
        front.closeSubpath();
        p.drawPath(front);
        break;
    }
    case AppIcon::Files: {
        // 文件树文件夹图标：标准闭合文件夹
        p.drawPath(closedFolderPath());
        break;
    }
    case AppIcon::Save: {
        // 软盘：切角外框 + 顶部滑盖 + 底部标签
        QPainterPath body;
        body.moveTo(19.0, 21.0);
        body.lineTo(5.0, 21.0);
        body.arcTo(QRectF(3.0, 17.0, 4.0, 4.0), 270, -90);
        body.lineTo(3.0, 5.0);
        body.arcTo(QRectF(3.0, 3.0, 4.0, 4.0), 180, -90);
        body.lineTo(16.0, 3.0);
        body.lineTo(21.0, 8.0);
        body.lineTo(21.0, 19.0);
        body.arcTo(QRectF(17.0, 17.0, 4.0, 4.0), 0, -90);
        body.closeSubpath();
        p.drawPath(body);

        p.drawPolyline(QPolygonF({QPointF(7.2, 3.0), QPointF(7.2, 8.0),
                                  QPointF(14.8, 8.0), QPointF(14.8, 3.0)}));

        QPainterPath label;
        label.moveTo(7.0, 21.0);
        label.lineTo(7.0, 14.2);
        label.quadTo(7.0, 13.2, 8.0, 13.2);
        label.lineTo(16.0, 13.2);
        label.quadTo(17.0, 13.2, 17.0, 14.2);
        label.lineTo(17.0, 21.0);
        p.drawPath(label);
        break;
    }
    case AppIcon::Export: {
        // 方框右上开口 + 向外箭头
        QPainterPath box;
        box.moveTo(18.0, 13.0);
        box.lineTo(18.0, 20.0);
        box.arcTo(QRectF(14.0, 17.0, 4.0, 4.0), 0, -90);
        box.lineTo(5.0, 21.0);
        box.arcTo(QRectF(3.0, 17.0, 4.0, 4.0), 270, -90);
        box.lineTo(3.0, 8.0);
        box.arcTo(QRectF(3.0, 6.0, 4.0, 4.0), 180, -90);
        box.lineTo(11.0, 6.0);
        p.drawPath(box);
        p.drawLine(QPointF(10.0, 14.0), QPointF(21.0, 3.0));
        p.drawPolyline(QPolygonF({QPointF(15.0, 3.0), QPointF(21.0, 3.0), QPointF(21.0, 9.0)}));
        break;
    }
    case AppIcon::Sidebar: {
        // 侧栏布局：窗口框 + 左侧 1/3 分栏线
        p.drawRoundedRect(QRectF(3.0, 4.0, 18.0, 16.0), 2.0, 2.0);
        p.drawLine(QPointF(9.0, 4.0), QPointF(9.0, 20.0));
        break;
    }
    case AppIcon::Preview: {
        // 预览：眼睛轮廓 + 圆形瞳孔
        QPainterPath eye;
        eye.moveTo(3.0, 12.0);
        eye.cubicTo(5.4, 7.8, 8.4, 5.8, 12.0, 5.8);
        eye.cubicTo(15.6, 5.8, 18.6, 7.8, 21.0, 12.0);
        eye.cubicTo(18.6, 16.2, 15.6, 18.2, 12.0, 18.2);
        eye.cubicTo(8.4, 18.2, 5.4, 16.2, 3.0, 12.0);
        eye.closeSubpath();
        p.drawPath(eye);
        p.drawEllipse(QPointF(12.0, 12.0), 3.2, 3.2);
        break;
    }
    case AppIcon::PreviewOnly: {
        // 全预览 / 阅读模式：打开的书（中缝为轴，左右对称）
        QPainterPath leftPage;
        leftPage.moveTo(12.0, 5.8);
        leftPage.cubicTo(10.2, 4.5, 7.2, 4.0, 3.0, 4.4);
        leftPage.lineTo(3.0, 17.8);
        leftPage.cubicTo(7.2, 17.4, 10.2, 17.8, 12.0, 19.2);
        p.drawPath(leftPage);

        QPainterPath rightPage;
        rightPage.moveTo(12.0, 5.8);
        rightPage.cubicTo(13.8, 4.5, 16.8, 4.0, 21.0, 4.4);
        rightPage.lineTo(21.0, 17.8);
        rightPage.cubicTo(16.8, 17.4, 13.8, 17.8, 12.0, 19.2);
        p.drawPath(rightPage);

        p.drawLine(QPointF(12.0, 5.8), QPointF(12.0, 19.2));
        break;
    }
    case AppIcon::Orientation: {
        // 横纵分栏：窗口框 + 水平中线
        p.drawRoundedRect(QRectF(3.0, 4.0, 18.0, 16.0), 2.0, 2.0);
        p.drawLine(QPointF(3.0, 12.0), QPointF(21.0, 12.0));
        break;
    }
    case AppIcon::Refresh: {
        // 刷新：双弧环形箭头（右上、左下各一箭头）
        const QRectF circle(3.8, 3.8, 16.4, 16.4);
        QPainterPath path;
        path.arcMoveTo(circle, 175.0);
        path.arcTo(circle, 175.0, -150.0);
        path.lineTo(16.52, 7.02);
        path.moveTo(19.43, 8.53);
        path.lineTo(20.15, 5.33);
        path.arcMoveTo(circle, 355.0);
        path.arcTo(circle, 355.0, -150.0);
        path.lineTo(7.48, 16.98);
        path.moveTo(4.57, 15.47);
        path.lineTo(3.86, 18.67);
        p.drawPath(path);
        break;
    }
    case AppIcon::ZoomIn:
    case AppIcon::ZoomOut: {
        drawMagnifier(p);
        p.drawLine(QPointF(8.0, 11.0), QPointF(14.0, 11.0));
        if (icon == AppIcon::ZoomIn) {
            p.drawLine(QPointF(11.0, 8.0), QPointF(11.0, 14.0));
        }
        break;
    }
    case AppIcon::Theme: {
        // 主题：圆 + 右半实心（保留明暗对比语义）
        p.drawEllipse(QPointF(12.0, 12.0), 9.0, 9.0);
        QPainterPath half;
        half.moveTo(12.0, 3.0);
        half.arcTo(QRectF(3.0, 3.0, 18.0, 18.0), 90.0, -180.0);
        half.closeSubpath();
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(half);
        p.restore();
        p.drawEllipse(QPointF(12.0, 12.0), 9.0, 9.0);
        break;
    }
    case AppIcon::Command: {
        // 命令面板：终端窗口 + 提示符 >_
        p.drawRoundedRect(QRectF(3.0, 4.0, 18.0, 16.0), 2.0, 2.0);
        p.drawPolyline(QPolygonF({QPointF(7.5, 8.8), QPointF(10.8, 12.0),
                                  QPointF(7.5, 15.2)}));
        p.drawLine(QPointF(13.2, 15.2), QPointF(16.5, 15.2));
        break;
    }
    case AppIcon::Search: {
        drawMagnifier(p);
        break;
    }
    case AppIcon::Replace: {
        // 替换：上下两条反向箭头
        p.drawLine(QPointF(4.0, 7.0), QPointF(15.0, 7.0));
        p.drawPolyline(QPolygonF({QPointF(12.0, 4.0), QPointF(15.0, 7.0), QPointF(12.0, 10.0)}));
        p.drawLine(QPointF(20.0, 17.0), QPointF(9.0, 17.0));
        p.drawPolyline(QPolygonF({QPointF(12.0, 14.0), QPointF(9.0, 17.0), QPointF(12.0, 20.0)}));
        break;
    }
    case AppIcon::Focus: {
        // 专注：四角内收括号 + 中心圆点
        p.drawPolyline(QPolygonF({QPointF(5.0, 10.0), QPointF(5.0, 5.0), QPointF(10.0, 5.0)}));
        p.drawPolyline(QPolygonF({QPointF(14.0, 5.0), QPointF(19.0, 5.0), QPointF(19.0, 10.0)}));
        p.drawPolyline(QPolygonF({QPointF(19.0, 14.0), QPointF(19.0, 19.0), QPointF(14.0, 19.0)}));
        p.drawPolyline(QPolygonF({QPointF(10.0, 19.0), QPointF(5.0, 19.0), QPointF(5.0, 14.0)}));
        fillDot(p, color, QPointF(12.0, 12.0), 1.7);
        break;
    }
    case AppIcon::Typewriter: {
        // 打字机 / 写作模式：衬线 T 字 + 底部基线
        p.drawPolyline(QPolygonF({QPointF(4.0, 7.0), QPointF(4.0, 4.0),
                                  QPointF(20.0, 4.0), QPointF(20.0, 7.0)}));
        p.drawLine(QPointF(12.0, 4.0), QPointF(12.0, 20.0));
        p.drawLine(QPointF(8.0, 20.0), QPointF(16.0, 20.0));
        break;
    }
    case AppIcon::Outline: {
        // 大纲：三行圆点 + 文本线
        for (qreal y : {5.5, 12.0, 18.5}) {
            fillDot(p, color, QPointF(5.0, y), 1.35);
            p.drawLine(QPointF(8.8, y), QPointF(20.5, y));
        }
        break;
    }
    case AppIcon::Undo:
    case AppIcon::Redo: {
        // 撤销 / 重做：左向箭头 + 回环曲线（Redo 水平镜像）
        p.save();
        if (icon == AppIcon::Redo) {
            p.translate(24.0, 0.0);
            p.scale(-1.0, 1.0);
        }
        QPainterPath path;
        path.moveTo(9.0, 4.0);
        path.lineTo(4.0, 9.0);
        path.lineTo(9.0, 14.0);
        path.moveTo(4.0, 9.0);
        path.lineTo(14.5, 9.0);
        path.arcTo(QRectF(9.0, 9.0, 11.0, 11.0), 90.0, -180.0);
        path.lineTo(11.0, 20.0);
        p.drawPath(path);
        p.restore();
        break;
    }
    case AppIcon::Cut: {
        // 剪切：两个指环 + 交叉刀刃
        p.drawEllipse(QPointF(7.25, 17.1), 2.75, 2.75);
        p.drawEllipse(QPointF(16.75, 17.1), 2.75, 2.75);
        p.drawLine(QPointF(8.93, 14.92), QPointF(17.2, 4.2));
        p.drawLine(QPointF(15.07, 14.92), QPointF(6.8, 4.2));
        break;
    }
    case AppIcon::Copy: {
        // 复制：前卡完整圆角框 + 后卡左上残缺轮廓
        p.drawRoundedRect(QRectF(9.0, 9.0, 12.0, 12.0), 2.0, 2.0);
        QPainterPath back;
        back.moveTo(9.0, 15.0);
        back.lineTo(5.0, 15.0);
        back.arcTo(QRectF(3.0, 11.0, 4.0, 4.0), 270, -90);
        back.lineTo(3.0, 5.0);
        back.arcTo(QRectF(3.0, 3.0, 4.0, 4.0), 180, -90);
        back.lineTo(13.0, 3.0);
        back.arcTo(QRectF(11.0, 3.0, 4.0, 4.0), 90, -90);
        back.lineTo(15.0, 9.0);
        p.drawPath(back);
        break;
    }
    case AppIcon::Paste: {
        // 粘贴：剪贴板 + 顶部夹子 + 两行文本
        QPainterPath body;
        body.moveTo(8.5, 5.0);
        body.lineTo(7.0, 5.0);
        body.arcTo(QRectF(5.0, 5.0, 4.0, 4.0), 90, 90);
        body.lineTo(5.0, 19.0);
        body.arcTo(QRectF(5.0, 17.0, 4.0, 4.0), 180, 90);
        body.lineTo(17.0, 21.0);
        body.arcTo(QRectF(15.0, 17.0, 4.0, 4.0), 270, 90);
        body.lineTo(19.0, 7.0);
        body.arcTo(QRectF(15.0, 5.0, 4.0, 4.0), 0, 90);
        body.lineTo(15.5, 5.0);
        p.drawPath(body);
        p.drawRoundedRect(QRectF(8.5, 3.0, 7.0, 4.0), 1.5, 1.5);
        p.drawLine(QPointF(9.0, 12.0), QPointF(15.0, 12.0));
        p.drawLine(QPointF(9.0, 16.0), QPointF(13.0, 16.0));
        break;
    }
    case AppIcon::SelectAll: {
        // 全选：外框 + 内框双层选区
        p.drawRoundedRect(QRectF(3.0, 3.0, 18.0, 18.0), 2.0, 2.0);
        p.drawRoundedRect(QRectF(8.0, 8.0, 8.0, 8.0), 1.5, 1.5);
        break;
    }
    case AppIcon::Close: {
        p.drawLine(QPointF(6.0, 6.0), QPointF(18.0, 18.0));
        p.drawLine(QPointF(18.0, 6.0), QPointF(6.0, 18.0));
        break;
    }
    case AppIcon::Links: {
        // 链接 / 双向引用：对角链环（双半环几何，避免正看像无穷符号）
        const qreal r = 4.1;
        const QRectF a1(13.643 - r, 10.364 - r, 2 * r, 2 * r);
        const QRectF a2(16.054 - r, 7.954 - r, 2 * r, 2 * r);
        const QRectF a3(10.357 - r, 13.636 - r, 2 * r, 2 * r);
        const QRectF a4(7.946 - r, 16.046 - r, 2 * r, 2 * r);
        QPainterPath path;
        path.arcMoveTo(a1, 216.7968);
        path.arcTo(a1, 216.7968, 98.2136);
        path.lineTo(19.003, 10.803);
        path.arcTo(a2, 315.9957, 178.0085);
        path.lineTo(11.795, 6.408);
        path.moveTo(13.640, 11.180);
        path.arcTo(a3, 36.7968, 98.2136);
        path.lineTo(4.997, 13.197);
        path.arcTo(a4, 135.9957, 178.0085);
        path.lineTo(12.197, 17.592);
        p.drawPath(path);
        break;
    }
    case AppIcon::Database: {
        // 数据库：顶部椭圆 + 两侧竖边 + 两道底部弧线
        p.drawEllipse(QRectF(4.0, 3.0, 16.0, 6.0));
        p.drawLine(QPointF(4.0, 6.0), QPointF(4.0, 18.0));
        p.drawLine(QPointF(20.0, 6.0), QPointF(20.0, 18.0));
        QPainterPath arcs;
        const QRectF mid(4.0, 9.0, 16.0, 6.0);
        arcs.arcMoveTo(mid, 180.0);
        arcs.arcTo(mid, 180.0, 180.0);
        const QRectF bottom(4.0, 15.0, 16.0, 6.0);
        arcs.arcMoveTo(bottom, 180.0);
        arcs.arcTo(bottom, 180.0, 180.0);
        p.drawPath(arcs);
        break;
    }
    case AppIcon::Cards: {
        // 闪卡/复习卡：两张错位叠放卡片，前卡带两行内容线
        p.drawRoundedRect(QRectF(8.0, 3.5, 12.0, 14.0), 2.0, 2.0);
        // 清空前卡及外扩安全区，让后卡在前卡边缘留出清晰间隙
        p.save();
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        QPainterPath clear;
        clear.addRoundedRect(QRectF(2.375, 5.375, 15.25, 17.25), 3.625, 3.625);
        p.fillPath(clear, Qt::black);
        p.restore();
        p.drawRoundedRect(QRectF(4.0, 7.0, 12.0, 14.0), 2.0, 2.0);
        p.drawLine(QPointF(7.2, 11.8), QPointF(12.8, 11.8));
        p.drawLine(QPointF(7.2, 15.8), QPointF(11.2, 15.8));
        break;
    }
    case AppIcon::Template: {
        // 模板：顶栏 + 左栏 + 右侧内容占位线
        p.drawRoundedRect(QRectF(3.0, 4.0, 18.0, 16.0), 2.0, 2.0);
        p.drawLine(QPointF(3.0, 9.0), QPointF(21.0, 9.0));
        p.drawLine(QPointF(9.0, 9.0), QPointF(9.0, 20.0));
        p.drawLine(QPointF(12.0, 12.5), QPointF(18.0, 12.5));
        p.drawLine(QPointF(12.0, 16.5), QPointF(15.5, 16.5));
        break;
    }
    case AppIcon::Delete: {
        // 删除：桶盖 + 提手 + 梯形桶身 + 两条竖线
        p.drawLine(QPointF(3.5, 7.0), QPointF(20.5, 7.0));
        QPainterPath handle;
        handle.moveTo(9.0, 7.0);
        handle.lineTo(9.0, 4.5);
        handle.arcTo(QRectF(9.0, 3.0, 3.0, 3.0), 180, -90);
        handle.lineTo(13.5, 3.0);
        handle.arcTo(QRectF(12.0, 3.0, 3.0, 3.0), 90, -90);
        handle.lineTo(15.0, 7.0);
        p.drawPath(handle);
        p.drawPolyline(QPolygonF({QPointF(6.5, 7.0), QPointF(7.6, 21.0),
                                  QPointF(16.4, 21.0), QPointF(17.5, 7.0)}));
        p.drawLine(QPointF(10.0, 10.8), QPointF(10.0, 17.2));
        p.drawLine(QPointF(14.0, 10.8), QPointF(14.0, 17.2));
        break;
    }
    case AppIcon::Tag: {
        // 标签：左尖五边形 + 右上圆孔
        QPainterPath tag;
        tag.moveTo(3.0, 12.0);
        tag.lineTo(11.0, 4.0);
        tag.lineTo(19.0, 4.0);
        tag.arcTo(QRectF(17.0, 4.0, 4.0, 4.0), 90, -90);
        tag.lineTo(21.0, 18.0);
        tag.arcTo(QRectF(17.0, 16.0, 4.0, 4.0), 0, -90);
        tag.lineTo(11.0, 20.0);
        tag.closeSubpath();
        p.drawPath(tag);
        fillDot(p, color, QPointF(16.5, 7.7), 1.4);
        break;
    }
    case AppIcon::File: {
        // 普通文档页：折角纸张 + 两行文本线
        p.drawPath(foldedPagePath());
        p.drawPath(pageFoldPath());
        p.drawLine(QPointF(8.0, 13.0), QPointF(16.0, 13.0));
        p.drawLine(QPointF(8.0, 17.0), QPointF(13.0, 17.0));
        break;
    }
    case AppIcon::Fullscreen: {
        // 全屏：四角外扩括号
        p.drawPolyline(QPolygonF({QPointF(3.5, 9.5), QPointF(3.5, 3.5), QPointF(9.5, 3.5)}));
        p.drawPolyline(QPolygonF({QPointF(14.5, 3.5), QPointF(20.5, 3.5), QPointF(20.5, 9.5)}));
        p.drawPolyline(QPolygonF({QPointF(20.5, 14.5), QPointF(20.5, 20.5), QPointF(14.5, 20.5)}));
        p.drawPolyline(QPolygonF({QPointF(9.5, 20.5), QPointF(3.5, 20.5), QPointF(3.5, 14.5)}));
        break;
    }
    case AppIcon::Backlinks: {
        // 反向链接：回指箭头 + 右下弯钩
        QPainterPath path;
        path.moveTo(9.75, 6.75);
        path.lineTo(4.75, 11.25);
        path.lineTo(9.75, 15.75);
        path.moveTo(4.75, 11.25);
        path.lineTo(13.25, 11.25);
        path.arcTo(QRectF(7.25, 11.25, 12.0, 12.0), 90.0, -90.0);
        p.drawPath(path);
        break;
    }
    case AppIcon::Table: {
        // 表格：圆角外框 + 内部细格线（小尺寸简化为 2x2 保持清晰）
        p.drawRoundedRect(QRectF(3.0, 4.0, 18.0, 16.0), 2.0, 2.0);
        p.save();
        applyStroke(p, color, kInnerStroke);
        if (compact) {
            p.drawLine(QPointF(12.0, 4.0), QPointF(12.0, 20.0));
            p.drawLine(QPointF(3.0, 12.0), QPointF(21.0, 12.0));
        } else {
            p.drawLine(QPointF(9.0, 4.0), QPointF(9.0, 20.0));
            p.drawLine(QPointF(15.0, 4.0), QPointF(15.0, 20.0));
            p.drawLine(QPointF(3.0, 9.3333), QPointF(21.0, 9.3333));
            p.drawLine(QPointF(3.0, 14.6667), QPointF(21.0, 14.6667));
        }
        p.restore();
        break;
    }
    case AppIcon::Plugin: {
        // 插件：拼图块（上、右凸榫，下凹槽，左平边）
        QPainterPath puzzle;
        puzzle.moveTo(4.5, 8.0);
        puzzle.arcTo(QRectF(4.5, 6.5, 3.0, 3.0), 180, -90);
        puzzle.lineTo(9.0, 6.5);
        puzzle.arcTo(QRectF(9.0, 4.5, 4.0, 4.0), 180, -180);
        puzzle.lineTo(16.0, 6.5);
        puzzle.arcTo(QRectF(14.5, 6.5, 3.0, 3.0), 90, -90);
        puzzle.lineTo(17.5, 11.0);
        puzzle.arcTo(QRectF(15.5, 11.0, 4.0, 4.0), 90, -180);
        puzzle.lineTo(17.5, 18.0);
        puzzle.arcTo(QRectF(14.5, 16.5, 3.0, 3.0), 0, -90);
        puzzle.lineTo(13.0, 19.5);
        puzzle.arcTo(QRectF(9.0, 17.5, 4.0, 4.0), 0, 180);
        puzzle.lineTo(6.0, 19.5);
        puzzle.arcTo(QRectF(4.5, 16.5, 3.0, 3.0), 270, -90);
        puzzle.lineTo(4.5, 8.0);
        puzzle.closeSubpath();
        p.drawPath(puzzle);
        break;
    }
    case AppIcon::Market: {
        // 模板市场：店铺门面（梯形雨棚 + 店身 + 门）
        p.drawPolyline(QPolygonF({QPointF(3.5, 10.0), QPointF(5.0, 4.5),
                                  QPointF(19.0, 4.5), QPointF(20.5, 10.0)}));
        p.drawLine(QPointF(3.5, 10.0), QPointF(20.5, 10.0));
        p.drawLine(QPointF(4.5, 10.0), QPointF(4.5, 19.5));
        p.drawLine(QPointF(19.5, 10.0), QPointF(19.5, 19.5));
        p.drawLine(QPointF(4.5, 19.5), QPointF(19.5, 19.5));
        p.drawPolyline(QPolygonF({QPointF(9.5, 19.5), QPointF(9.5, 14.5),
                                  QPointF(14.5, 14.5), QPointF(14.5, 19.5)}));
        break;
    }
    case AppIcon::History: {
        // 历史记录：逆时针时钟圆环 + 回退箭头 + 表针
        const QRectF circle(3.0, 3.0, 18.0, 18.0);
        QPainterPath ring;
        ring.arcMoveTo(circle, 180.0);
        ring.arcTo(circle, 180.0, 311.8);
        ring.lineTo(3.0, 8.0);
        ring.moveTo(3.0, 3.0);
        ring.lineTo(3.0, 8.0);
        ring.lineTo(8.0, 8.0);
        p.drawPath(ring);
        p.drawPolyline(QPolygonF({QPointF(12.0, 7.2), QPointF(12.0, 12.0),
                                  QPointF(15.2, 14.2)}));
        break;
    }
    case AppIcon::Settings: {
        // 外观/设置：三条滑轨 + 圆形滑块
        struct Knob {
            qreal y;
            qreal cx;
        };
        constexpr Knob knobs[] = {{5.5, 9.5}, {12.0, 15.0}, {18.5, 10.0}};
        constexpr qreal r = 2.0;
        constexpr qreal clearance = 3.775;
        for (const Knob& k : knobs) {
            if (k.cx - clearance > 3.0) {
                p.drawLine(QPointF(3.0, k.y), QPointF(k.cx - clearance, k.y));
            }
            if (k.cx + clearance < 21.0) {
                p.drawLine(QPointF(k.cx + clearance, k.y), QPointF(21.0, k.y));
            }
            fillDot(p, color, QPointF(k.cx, k.y), r);
        }
        break;
    }
    }
}

QPixmap renderIconPixmap(AppIcon icon, const QColor& color, int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / kGridSize, size / kGridSize);
    drawIcon(p, icon, color, size <= 16);
    return pm;
}

/** 由实色渲染结果统一乘以禁用态透明度，保证同色且交叉处 alpha 一致。 */
QPixmap renderDisabledPixmap(AppIcon icon, const QColor& color, int size)
{
    QPixmap pm = renderIconPixmap(icon, color, size);
    QPainter p(&pm);
    p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    p.fillRect(pm.rect(), QColor(0, 0, 0, qRound(255.0 * kDisabledOpacity)));
    return pm;
}

} // namespace

QIcon makeAppIcon(AppIcon icon, const QColor& color)
{
    static QHash<quint64, QIcon> cache;
    // 缓存键必须包含 alpha：QColor 可能来自 HSV/HSL/CMYK 等色彩空间，先统一转 RGB，
    // 再用含 alpha 的 ARGB32 规范化，避免同 RGB 不同透明度复用错误图标。
    const QRgb argb = color.toRgb().rgba();
    const quint64 key = (static_cast<quint64>(icon) << 32) | static_cast<quint64>(argb);
    const auto it = cache.constFind(key);
    if (it != cache.constEnd()) {
        return it.value();
    }
    QIcon result;
    // 覆盖反向链接树 14px、侧栏 16px、表格条 18px、工具栏 19px 及 2x 高分屏物理尺寸
    for (int size : {14, 16, 18, 19, 20, 24, 32, 36, 38, 40, 48, 64}) {
        result.addPixmap(renderIconPixmap(icon, color, size));
        result.addPixmap(renderDisabledPixmap(icon, color, size), QIcon::Disabled);
    }
    cache.insert(key, result);
    return result;
}

QIcon makeBrandIcon()
{
    static QIcon cached;
    if (!cached.isNull()) {
        return cached;
    }
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal s = size;
        const QRectF bg(s * 0.04, s * 0.04, s * 0.92, s * 0.92);
        QLinearGradient grad(bg.topLeft(), bg.bottomRight());
        grad.setColorAt(0.0, QColor(0x3A, 0xA6, 0xB9));
        grad.setColorAt(1.0, QColor(0x0E, 0x5C, 0x70));
        p.setPen(Qt::NoPen);
        p.setBrush(grad);
        p.drawRoundedRect(bg, s * 0.22, s * 0.22);
        const QRectF page(s * 0.25, s * 0.19, s * 0.5, s * 0.62);
        p.setBrush(QColor(255, 255, 255));
        p.drawRoundedRect(page, s * 0.06, s * 0.06);
        p.setPen(QPen(QColor(0x0E, 0x74, 0x90), qMax(1.0, s * 0.035), Qt::SolidLine, Qt::RoundCap));
        for (int i = 0; i < 3; ++i) {
            const qreal y = s * (0.33 + i * 0.12);
            const qreal w = i == 2 ? s * 0.22 : s * 0.34;
            p.drawLine(QPointF(s * 0.33, y), QPointF(s * 0.33 + w, y));
        }
        p.end();
        icon.addPixmap(pm);
    }
    cached = icon;
    return cached;
}

QIcon makeSwatchIcon(const QColor& background, const QColor& accent, const QColor& border)
{
    QIcon result;
    for (int size : {16, 24, 32, 48}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.scale(size / 16.0, size / 16.0);
        p.setPen(QPen(border, 1.0));
        p.setBrush(background);
        p.drawRoundedRect(QRectF(1, 1, 14, 14), 3.5, 3.5);
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawRoundedRect(QRectF(4, 9.5, 8, 3), 1.5, 1.5);
        p.setBrush(border);
        p.drawEllipse(QPointF(5.5, 5.5), 1.6, 1.6);
        p.drawEllipse(QPointF(10.5, 5.5), 1.6, 1.6);
        result.addPixmap(pm);
    }
    return result;
}

} // namespace qingmo
