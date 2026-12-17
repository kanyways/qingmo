// QingMo - LaTeX 数学公式真排版渲染（基于 MicroTeX，将公式排版为 QImage）
#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>

namespace qingmo {

/**
 * 数学公式渲染样式。
 *
 * 尺寸均以逻辑像素为单位；dpiScale 控制输出物理像素倍率（2.0 适合高清预览/导出）。
 * fontFamily 用于 \text{} 文本与降级文本的字体族，留空使用默认 Serif；
 * 数学符号字体固定为 MicroTeX 内置 Computer Modern 系列，保证 TeX 排版观感。
 */
struct MathStyle {
    QColor foreground = QColor(QStringLiteral("#1F2328"));
    QColor background = QColor(Qt::transparent);
    QString fontFamily;
    int fontSizePx = 16;
    qreal dpiScale = 1.0;
    /** 期望最大逻辑宽度（px）；<=0 表示不限制宽度、不自动换行。 */
    qreal maxWidth = 0.0;
};

/** 数学公式渲染结果；失败时 image 为空且 error 为中文原因。 */
struct MathResult {
    bool ok = false;
    QImage image;
    QString error;
};

/**
 * 将 LaTeX 数学公式排版渲染为 QImage。
 *
 * - latex 可带外层 $...$、$$...$$、\(...\)、\[...\] 分隔符，会自动剥离；
 *   兼容 HTML 管道常见的实体转义（&lt; &gt; &amp; &quot; &#39;）。
 * - 希腊字母既支持 \alpha..\omega 命令，也支持直接输入 Unicode 希腊字母（内部映射为内置命令）。
 * - displayMode 为 true 使用展示样式（独立公式，求和/积分上下限置于上下方），
 *   false 使用行内文本样式（上下限置于右侧）。
 * - 未知命令由渲染器降级为红色原文；解析异常降级绘制原文，均不崩溃。
 * - 空输入、超过复杂度/尺寸上限、缺少 Qt GUI 环境或资源缺失时返回 ok=false。
 * - 结果按（公式、样式、displayMode）缓存；内部加锁，可跨线程调用，
 *   但调用前需已存在 QGuiApplication/QApplication。
 */
MathResult renderMath(const QString& latex,
                      const MathStyle& style = MathStyle(),
                      bool displayMode = false);

/** 检测公式渲染器是否可用（资源已内嵌，需存在 Qt GUI 应用）。 */
bool mathRendererAvailable();

/** 清空公式渲染缓存。 */
void clearMathCache();

/** 当前缓存条目数（用于诊断与测试）。 */
int mathCacheSize();

/** 返回支持的语法类别/代表命令列表，便于 UI 提示与测试断言。 */
QStringList supportedMathConstructs();

} // namespace qingmo
