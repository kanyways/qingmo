#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>

namespace qingmo {

/** Mermaid 图表渲染视觉样式；所有颜色与尺寸均以逻辑像素为单位。 */
struct MermaidStyle {
    QColor background = QColor("#F9FAFC");
    QColor text = QColor("#1F2328");
    QColor muted = QColor("#6E7781");
    QColor accent = QColor("#0969DA");
    QColor border = QColor("#D0D7DE");
    QString fontFamily;
    int fontSizePx = 16;
    qreal maxWidth = 760.0;  // 期望最大逻辑宽度（px）；<=0 不限制
    qreal scale = 1.0;       // 输出像素倍率（如 2.0 高清）
};

/**
 * Mermaid 实际绘制调色板（方案 1「现代极简靛蓝」）。
 *
 * 画布背景始终沿用 MermaidStyle::background；其余字段由背景明暗自动派生，
 * 与应用 accent 解耦（accent 不进入图表色板），作为渲染与测试的单一事实源。
 */
struct MermaidPalette {
    bool dark = false;
    QColor background;
    QColor text;
    QColor mutedText;
    QColor nodeFill;
    QColor nodeBorder;
    QColor diamondFill;
    QColor diamondBorder;
    QColor diamondText;
    QColor line;
    QColor arrow;
    QColor edgeLabelFill;
    QColor edgeLabelBorder;
    QColor edgeLabelText;
    QColor noteFill;
    QColor noteBorder;
    QColor noteText;
    QColor frameBorder;
    QColor frameTagFill;
    QColor frameTagBorder;
    QColor frameText;
    QColor lifeline;
    QColor actorFill;
    QColor actorBorder;
    QColor actorText;
    QColor subgraphFill;
    QColor subgraphBorder;
    QColor subgraphTitle;
    QColor classFill;
    QColor classHeader;
    QColor classSeparator;
    QColor highlight;
    QColor error;
};

/** Mermaid 渲染结果；失败时 image 为空且 error 为中文原因。 */
struct MermaidResult {
    bool ok = false;
    QImage image;
    QString error;           // 失败时中文错误原因
};

/** 渲染 Mermaid 源码；成功返回 ok=true 且 image 非空。 */
MermaidResult renderMermaid(const QString& source, const MermaidStyle& style = MermaidStyle());

/** 查询给定样式实际使用的 Mermaid 调色板；无效字段按默认值归一化。 */
MermaidPalette mermaidPaletteFor(const MermaidStyle& style);

/** 支持的图表类型名称（如 flowchart、sequenceDiagram 等）。 */
QStringList supportedMermaidTypes();

} // namespace qingmo
