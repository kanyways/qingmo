// QingMo - 配色主题（界面 QSS + 预览 CSS + 编辑器高亮色）
#pragma once

#include <QColor>
#include <QList>
#include <QString>

namespace qingmo {

enum class ThemeKind {
    Light,
    Dark
};

/** 内置主题元信息（用于主题选择菜单）。 */
struct ThemeInfo {
    QString id;
    QString name;
    QString description;
    bool dark = false;
};

struct Theme {
    QString id;
    QString name;
    bool dark = false;
    /** 预览一级标题是否居中（简约/Lapis/公文 等主题）。 */
    bool centeredH1 = false;
    /** 公文主题：预览标题自动编号（二、/（一）/1./（1））。 */
    bool autoHeadingNumbers = false;
    /** 正文首行缩进（em）；0 表示不缩进。 */
    double paragraphIndentEm = 0.0;
    /** 正文两端对齐（公文/Lapis 主题）。 */
    bool justifyText = false;
    /** 预览表格是否撑满内容宽度（Typora 基础样式默认 table width:100%，个别主题可覆盖为 false）。 */
    bool fullWidthTables = true;
    /** 预览正文最大列宽（按正文字符数计）；0 表示跟随窗口宽度。 */
    int previewMaxColumns = 0;
    /** Lapis 主题：二级标题胶囊底色与文字色；无效表示不使用胶囊。 */
    QColor h2PillBg;
    QColor h2PillFg;
    /** 自定义分隔线颜色（公文红色横线）；无效时使用默认 hr 样式。 */
    QColor hrColor;
    /** 主题装饰：一级标题下方短横线颜色（Purple）；无效表示不绘制。 */
    QColor h1UnderlineColor;
    /** 主题装饰：二级标题左侧竖条与底部横线颜色（Purple）；无效表示不绘制。 */
    QColor h2BarColor;
    /** 引用块左侧竖条颜色；有效时预览会把 blockquote 转成带竖条表格（Qt 富文本不支持 border-left）。 */
    QColor quoteBarColor;
    /** 引用块背景色；无效时使用预览背景色。 */
    QColor quotePanelBg;
    /** 引用块文字颜色；无效时沿用正文颜色。 */
    QColor quoteTextColor;
    /** 引用块字体族；为空沿用正文字体。 */
    QString quoteFontFamily;
    /** 链接文字颜色；无效时沿用主题 accent / 预览 CSS 的 a 规则。 */
    QColor linkColor;
    /** 链接下划线颜色；无效时回退 linkColor，再回退 accent（Qt CSS 不支持 text-decoration-color，需程序化设置）。 */
    QColor linkUnderlineColor;
    /** 代码块边框颜色；无效或宽度 <= 0 表示无边框。 */
    QColor codeBlockBorderColor;
    /** 代码块边框宽度（px）。 */
    int codeBlockBorderWidth = 0;
    /** 代码块圆角半径（px）；0 表示直角（Qt 预览由自绘覆盖层实现圆角）。 */
    int codeBlockRadius = 0;
    /** 代码块四边内边距（px）。 */
    int codeBlockPadding = 12;
    /** 代码块上下外边距（px）。 */
    int codeBlockMarginTop = 8;
    int codeBlockMarginBottom = 12;
    /** 标题字号相对正文的倍率。 */
    double h1Scale = 1.9;
    double h2Scale = 1.58;
    double h3Scale = 1.32;
    double h4Scale = 1.15;
    double h5Scale = 1.03;
    double h6Scale = 0.95;
    /** 追加到默认预览 CSS 之后覆盖的主题专属样式（由 previewCss() 一并展开）。 */
    QString previewExtraCss;
    /** 代码块文字颜色；无效时回退 mdCode（用于覆盖 <pre><code> 同时命中 code 规则的问题）。 */
    QColor previewCodeBlockText;
    /** 行内代码 / 代码块 / 表格字号相对正文倍率。 */
    double codeScale = 0.9;
    double codeBlockScale = 0.9;
    double tableScale = 1.0;
    /** 自定义分隔线像素高度与上下留白（hrColor 有效时生效）。 */
    int hrThickness = 1;
    int hrMarginTop = 4;
    int hrMarginBottom = 14;
    /** 引用块竖条宽度、四边内边距、上下外边距与字号倍率（quoteBarColor 有效时生效）。 */
    int quoteBarWidth = 4;
    int quotePadTop = 6;
    int quotePadBottom = 6;
    int quotePadLeft = 16;
    int quotePadRight = 8;
    int quoteMarginTop = 8;
    int quoteMarginBottom = 12;
    double quoteFontScale = 1.0;

    // 界面
    QColor windowBg;
    QColor panelBg;
    QColor border;
    QColor text;
    QColor muted;
    QColor accent;
    QColor hover;
    QColor selection;
    QColor sidebarBg;

    // 编辑器
    QColor editorBg;
    QColor editorText;
    QColor editorSelection;
    QColor lineNumberBg;
    QColor lineNumberText;
    QColor lineNumberCurrent;
    QColor currentLine;

    // 预览
    QColor previewBg;
    QColor previewText;
    QColor previewMuted;
    QColor previewCodeBg;
    QColor previewBorder;
    QColor previewQuote;
    QColor previewHeading;

    // 语法高亮
    QColor mdHeading;
    QColor mdCode;
    QColor mdCodeBg;
    QColor mdQuote;
    QColor mdListMarker;
    QColor mdLink;
    QColor mdEmphasis;
    QColor mdInlineCode;
    QColor mdInlineCodeBg;

    /** 生效的链接文字颜色：显式 linkColor 优先，否则回退主题 accent。 */
    QColor effectiveLinkColor() const { return linkColor.isValid() ? linkColor : accent; }
    /** 生效的链接下划线颜色：linkUnderlineColor -> linkColor -> accent。 */
    QColor effectiveLinkUnderlineColor() const
    {
        if (linkUnderlineColor.isValid()) {
            return linkUnderlineColor;
        }
        return effectiveLinkColor();
    }

    /** 主窗口 / 应用的全局样式表。 */
    QString appStyleSheet() const;

    /** QTextDocument 默认样式表（预览正文），fontPt 为基础字号。 */
    QString previewCss(int fontPt) const;
};

/** 全部内置主题（浅色在前、深色在后）。 */
QList<ThemeInfo> availableThemes();

/** 按 id 创建主题；未知 id 回落到默认浅色主题 simple（简约）。 */
Theme makeThemeById(const QString& id);

/** 兼容入口：Light -> paper，Dark -> ink。 */
Theme makeTheme(ThemeKind kind);

QString defaultLightThemeId();
QString defaultDarkThemeId();

/**
 * 计算前景色与背景色的 WCAG 2.x 对比度（1.0 ~ 21.0）。
 * @param foreground 前景色；带 alpha 时先按 sRGB 与背景色合成。
 * @param background 背景色（视为不透明）。
 * @return 对比度；任一颜色无效时返回 1.0。
 */
qreal contrastRatio(const QColor& foreground, const QColor& background);

/**
 * 调整前景色明度，使其与背景色对比度至少达到 minRatio。
 * 优先保持原色相并向黑/白方向二分混合，返回不透明颜色。
 * @param foreground 期望的前景色，可带 alpha（会先与背景合成）。
 * @param background 背景色（视为不透明）。
 * @param minRatio 最小对比度，例如正文 4.5、大号文字/图形 3.0。
 * @return 满足对比度要求的不透明前景色。
 */
QColor ensureContrast(const QColor& foreground, const QColor& background, qreal minRatio = 4.5);

} // namespace qingmo
