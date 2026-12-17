// QingMo - 表格编辑命令定义、启用判断与线性图标实现
#include "editor/tableactions.h"

#include "editor/tableedit.h"

#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>

namespace qingmo {

namespace {

/** 主描边线宽（24 网格单位，与普通应用图标保持一致）。 */
constexpr qreal kMainStroke = 1.75;
/** 表格内部细格线线宽。 */
constexpr qreal kInnerStroke = 1.25;

void drawGrid(QPainter& p, const QRectF& rect)
{
    const QColor color = p.pen().color();
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, kInnerStroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const qreal midX = rect.left() + rect.width() / 2.0;
    const qreal midY = rect.top() + rect.height() / 2.0;
    p.drawLine(QPointF(midX, rect.top()), QPointF(midX, rect.bottom()));
    p.drawLine(QPointF(rect.left(), midY), QPointF(rect.right(), midY));
    p.setPen(QPen(color, kMainStroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawRoundedRect(rect, 2.0, 2.0);
    p.restore();
}

void drawAlignmentBars(QPainter& p, TableCommand command)
{
    const qreal ys[] = {4.5, 9.5, 14.5, 19.5};
    const qreal lengths[] = {15.0, 9.0, 12.0, 8.0};
    const qreal defaultLengths[] = {11.5, 7.0, 10.0, 6.0};
    for (int i = 0; i < 4; ++i) {
        const qreal len = command == TableCommand::AlignDefault ? defaultLengths[i] : lengths[i];
        qreal left = 4.5;
        if (command == TableCommand::AlignCenter) {
            left = 12.0 - len / 2.0;
        } else if (command == TableCommand::AlignRight) {
            left = 19.5 - len;
        } else if (command == TableCommand::AlignDefault) {
            left = 8.0;
        }
        p.drawLine(QPointF(left, ys[i]), QPointF(left + len, ys[i]));
    }
    if (command == TableCommand::AlignDefault) {
        p.drawLine(QPointF(4.0, 4.5), QPointF(4.0, 19.5));
    }
}

void drawCommandIcon(QPainter& p, TableCommand command)
{
    switch (command) {
    case TableCommand::InsertTable:
        drawGrid(p, QRectF(3.0, 4.0, 12.0, 10.0));
        p.drawLine(QPointF(15.7, 17.5), QPointF(20.7, 17.5));
        p.drawLine(QPointF(18.2, 15.0), QPointF(18.2, 20.0));
        break;
    case TableCommand::InsertRowAbove:
        drawGrid(p, QRectF(3.0, 11.0, 18.0, 10.0));
        p.drawLine(QPointF(12.0, 3.0), QPointF(12.0, 8.2));
        p.drawPolyline(QPolygonF({QPointF(8.6, 6.4), QPointF(12.0, 3.0),
                                  QPointF(15.4, 6.4)}));
        break;
    case TableCommand::InsertRowBelow:
        drawGrid(p, QRectF(3.0, 3.0, 18.0, 10.0));
        p.drawLine(QPointF(12.0, 15.8), QPointF(12.0, 21.0));
        p.drawPolyline(QPolygonF({QPointF(8.6, 17.6), QPointF(12.0, 21.0),
                                  QPointF(15.4, 17.6)}));
        break;
    case TableCommand::DeleteRow:
        drawGrid(p, QRectF(3.0, 4.5, 18.0, 10.5));
        p.drawLine(QPointF(8.5, 19.5), QPointF(15.5, 19.5));
        break;
    case TableCommand::InsertColumnLeft:
        drawGrid(p, QRectF(11.0, 3.0, 10.0, 18.0));
        p.drawLine(QPointF(3.0, 12.0), QPointF(8.2, 12.0));
        p.drawPolyline(QPolygonF({QPointF(6.4, 8.6), QPointF(3.0, 12.0),
                                  QPointF(6.4, 15.4)}));
        break;
    case TableCommand::InsertColumnRight:
        drawGrid(p, QRectF(3.0, 3.0, 10.0, 18.0));
        p.drawLine(QPointF(15.8, 12.0), QPointF(21.0, 12.0));
        p.drawPolyline(QPolygonF({QPointF(17.6, 8.6), QPointF(21.0, 12.0),
                                  QPointF(17.6, 15.4)}));
        break;
    case TableCommand::DeleteColumn:
        // 与「删除行」的横向减号呼应：左侧网格 + 右侧竖向减号
        drawGrid(p, QRectF(4.5, 3.0, 10.5, 18.0));
        p.drawLine(QPointF(19.5, 8.5), QPointF(19.5, 15.5));
        break;
    case TableCommand::AlignDefault:
    case TableCommand::AlignLeft:
    case TableCommand::AlignCenter:
    case TableCommand::AlignRight:
        drawAlignmentBars(p, command);
        break;
    case TableCommand::FormatTable:
        drawGrid(p, QRectF(3.0, 10.0, 18.0, 10.5));
        p.drawLine(QPointF(3.8, 5.0), QPointF(20.2, 5.0));
        p.drawPolyline(QPolygonF({QPointF(6.2, 3.1), QPointF(3.8, 5.0),
                                  QPointF(6.2, 6.9)}));
        p.drawPolyline(QPolygonF({QPointF(17.8, 3.1), QPointF(20.2, 5.0),
                                  QPointF(17.8, 6.9)}));
        break;
    }
}

QPixmap renderCommandPixmap(TableCommand command, const QColor& color, int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 24.0, size / 24.0);
    p.setPen(QPen(color, kMainStroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    drawCommandIcon(p, command);
    return pm;
}

/** 由实色渲染结果统一乘以禁用态透明度（0.4），避免交叉描边叠深。 */
QPixmap renderDisabledCommandPixmap(TableCommand command, const QColor& color, int size)
{
    QPixmap pm = renderCommandPixmap(command, color, size);
    QPainter p(&pm);
    p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    p.fillRect(pm.rect(), QColor(0, 0, 0, qRound(255.0 * 0.4)));
    return pm;
}

} // namespace

QString tableCommandText(TableCommand command)
{
    switch (command) {
    case TableCommand::InsertTable:
        return QStringLiteral("插入表格");
    case TableCommand::InsertRowAbove:
        return QStringLiteral("在上方插入行");
    case TableCommand::InsertRowBelow:
        return QStringLiteral("在下方插入行");
    case TableCommand::DeleteRow:
        return QStringLiteral("删除行");
    case TableCommand::InsertColumnLeft:
        return QStringLiteral("在左侧插入列");
    case TableCommand::InsertColumnRight:
        return QStringLiteral("在右侧插入列");
    case TableCommand::DeleteColumn:
        return QStringLiteral("删除列");
    case TableCommand::AlignDefault:
        return QStringLiteral("默认对齐");
    case TableCommand::AlignLeft:
        return QStringLiteral("左对齐");
    case TableCommand::AlignCenter:
        return QStringLiteral("居中对齐");
    case TableCommand::AlignRight:
        return QStringLiteral("右对齐");
    case TableCommand::FormatTable:
        return QStringLiteral("整理表格");
    }
    return QString();
}

QString tableCommandToolTip(TableCommand command)
{
    switch (command) {
    case TableCommand::InsertTable:
        return QStringLiteral("插入 2 列 2 行表格（表头 + 1 数据行）");
    case TableCommand::InsertRowAbove:
        return QStringLiteral("在当前行上方插入空行");
    case TableCommand::InsertRowBelow:
        return QStringLiteral("在当前行下方插入空行");
    case TableCommand::DeleteRow:
        return QStringLiteral("删除当前行（表头删除时提升首数据行）");
    case TableCommand::InsertColumnLeft:
        return QStringLiteral("在当前列左侧插入空列");
    case TableCommand::InsertColumnRight:
        return QStringLiteral("在当前列右侧插入空列");
    case TableCommand::DeleteColumn:
        return QStringLiteral("删除当前列（至少保留 1 列）");
    case TableCommand::AlignDefault:
        return QStringLiteral("当前列默认对齐（---）");
    case TableCommand::AlignLeft:
        return QStringLiteral("当前列左对齐（:---）");
    case TableCommand::AlignCenter:
        return QStringLiteral("当前列居中对齐（:---:）");
    case TableCommand::AlignRight:
        return QStringLiteral("当前列右对齐（---:）");
    case TableCommand::FormatTable:
        return QStringLiteral("按显示宽度整理表格列宽与对齐");
    }
    return QString();
}

QString tableCommandStatusTip(TableCommand command)
{
    if (command == TableCommand::InsertTable) {
        return QStringLiteral("在当前光标处插入 GFM 表格（Ctrl+Alt+I）");
    }
    return tableCommandToolTip(command);
}

QString tableCommandAccessibleName(TableCommand command)
{
    return tableCommandText(command);
}

QIcon makeTableCommandIcon(TableCommand command, const QColor& color)
{
    static QHash<quint64, QIcon> cache;
    const QRgb argb = color.toRgb().rgba();
    const quint64 key = (static_cast<quint64>(command) << 32) | static_cast<quint64>(argb);
    const auto it = cache.constFind(key);
    if (it != cache.constEnd()) {
        return it.value();
    }
    QIcon result;
    // 覆盖表格条 14/18px 及 2x 高分屏物理尺寸（28/36/38/40/48/64）
    for (int size : {14, 16, 18, 19, 20, 24, 32, 36, 38, 40, 48, 64}) {
        result.addPixmap(renderCommandPixmap(command, color, size));
        result.addPixmap(renderDisabledCommandPixmap(command, color, size), QIcon::Disabled);
    }
    cache.insert(key, result);
    return result;
}

bool isTableCommandEnabled(const QTextCursor& cursor, TableCommand command)
{
    if (cursor.isNull() || !cursor.document()) {
        return false;
    }
    if (command == TableCommand::InsertTable) {
        return true;
    }
    return isCursorInTable(cursor);
}

bool applyTableCommand(QTextCursor& cursor, TableCommand command, QString* error)
{
    switch (command) {
    case TableCommand::InsertTable:
        return insertTable(cursor, 2, 2, error);
    case TableCommand::InsertRowAbove:
        return insertRowAbove(cursor, error);
    case TableCommand::InsertRowBelow:
        return insertRowBelow(cursor, error);
    case TableCommand::DeleteRow:
        return deleteRow(cursor, error);
    case TableCommand::InsertColumnLeft:
        return insertColumnLeft(cursor, error);
    case TableCommand::InsertColumnRight:
        return insertColumnRight(cursor, error);
    case TableCommand::DeleteColumn:
        return deleteColumn(cursor, error);
    case TableCommand::AlignDefault:
        return setColumnAlignment(cursor, TableAlignment::Default, error);
    case TableCommand::AlignLeft:
        return setColumnAlignment(cursor, TableAlignment::Left, error);
    case TableCommand::AlignCenter:
        return setColumnAlignment(cursor, TableAlignment::Center, error);
    case TableCommand::AlignRight:
        return setColumnAlignment(cursor, TableAlignment::Right, error);
    case TableCommand::FormatTable:
        return formatTable(cursor, error);
    }
    if (error) {
        *error = QStringLiteral("未知表格命令");
    }
    return false;
}

} // namespace qingmo
