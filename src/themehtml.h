// QingMo - 主题结构后处理（预览与导出共享的 HTML / QTextDocument 级主题排版）
#pragma once

#include "theme.h"

#include <QString>
#include <QTextDocument>
#include <QTextFormat>

namespace qingmo {

/** 主题代码块表格的 QTextFormat 自定义属性键（预览自绘圆角与测试契约共用）。 */
constexpr int kThemeCodeBlockTableProperty = QTextFormat::UserProperty + 0x101;
/** 主题代码块圆角半径的 QTextFormat 自定义属性键。 */
constexpr int kThemeCodeBlockRadiusProperty = QTextFormat::UserProperty + 0x102;

/**
 * 解析主题正文使用的字体族（用于数学公式 \text{} 中文排版）。
 *
 * 优先解析主题 previewExtraCss 中 body 规则的 font-family 列表，并选择系统已安装且支持
 * 中文的字体族；主题未声明或列表均不可用时回退到默认中文无衬线字体。
 * @param theme 主题
 * @return 字体族名称；无可用 GUI 环境时返回默认候选首项
 */
QString themeBodyFontFamily(const Theme& theme);

/**
 * 主题在独立文档（HTML / EPUB）导出中的补充 CSS。
 *
 * 与预览/PDF 的 applyThemeDocumentFormatting 对应：正文底色与文字色、公文/Lapis
 * 首行缩进与两端对齐（表格/列表/引用内段落不缩进）。
 * @param theme 主题
 * @return CSS 片段；主题无补充规则时返回空字符串
 */
QString themeExportCss(const Theme& theme);

/**
 * 应用主题的 HTML 结构后处理（预览、HTML/PDF/DOCX/EPUB 导出共享）。
 *
 * 依次完成：全宽表格、任务复选框/链接着色、自定义分隔线、Purple h1 短横线与 h2 竖条、
 * Lapis h2 胶囊、公文自动编号、引用块竖条表格、代码块 1×1 表格包裹。
 * 不包含预览专属的图片安全净化、本地图片点击包裹与 Mermaid/数学资源替换。
 * @param html Markdown 渲染后的 HTML 片段
 * @param theme 主题
 * @param fontPt 正文字号（pt），用于结构尺寸换算（如胶囊留白、引用字号）
 * @return 处理后的 HTML
 */
QString applyThemeHtmlStructure(const QString& html, const Theme& theme, int fontPt);

/**
 * 按主题限制正文列宽并居中（预览视口使用）。
 * @param doc 文档；为空时忽略
 * @param theme 主题
 * @param fontPt 正文字号（pt）
 */
void applyThemeDocumentColumn(QTextDocument* doc, const Theme& theme, int fontPt);

/**
 * 对 QTextDocument 应用主题结构格式（PDF 导出与预览共用，不改列宽）。
 *
 * 包括：识别代码块表格并写入单元格边框/背景/内边距与圆角标记；清除 Qt 标题
 * FontSizeAdjustment 以还原 CSS 字号；公文首行缩进与两端对齐；链接下划线色与任务链接色；
 * 数学公式图片垂直居中对齐。
 * @param doc 文档；为空时忽略
 * @param theme 主题
 * @param fontPt 正文字号（pt）
 */
void applyThemeDocumentFormatting(QTextDocument* doc, const Theme& theme, int fontPt);

/**
 * 预览便捷入口：按主题应用正文列宽与文档级格式（等价于原 DocumentTab 的格式处理）。
 * @param doc 文档；为空时忽略
 * @param theme 主题
 * @param fontPt 正文字号（pt）
 */
void applyThemeDocument(QTextDocument* doc, const Theme& theme, int fontPt);

} // namespace qingmo
