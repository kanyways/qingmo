// QingMo - 文档导出（独立 HTML / PDF / Word / EPUB）
#pragma once

#include "diagram/mermaidrenderer.h"
#include "theme.h"

#include <QString>
#include <QUrl>

namespace qingmo {

/** 导出上下文：相对路径解析基准、预览样式表与导出标题。 */
struct ExportContext {
    QUrl baseUrl;   // 文档所在目录（用于解析相对图片），如 QUrl::fromLocalFile(dir + "/")
    QString css;    // 预览样式表（theme.previewCss(...)）
    QString title;  // 导出标题
    /** Mermaid 图表渲染样式（颜色/字号）；默认中性浅色。 */
    MermaidStyle diagramStyle;
    /**
     * 可选主题：非空时导出应用与预览一致的主题结构后处理
     * （自动编号、胶囊标题、公文缩进样式、引用/代码块表格、全宽表格等）与数学公式配色/字体。
     * 调用期间须保持指针有效（通常传入 &tab->theme()）；为空时保持原有导出行为。
     */
    const Theme* theme = nullptr;
    /** 主题正文基础字号（pt）；theme 非空时用于主题结构尺寸与数学公式字号，<=0 时按 11 处理。 */
    int themeFontPt = 11;
    /**
     * PDF 文档页边距（px，0–120）；-1 表示使用默认 30px。
     * HTML/EPUB 的页边距由 ctx.css 中的 body padding 规则体现（appearanceCss 生成），
     * DOCX 不使用 CSS，暂不支持自定义页边距。
     */
    int pageMarginPx = -1;
};

/**
 * 导出独立 HTML5 文件。
 * 相对路径的本地栅格图片以内嵌 base64 data URI 写入，保证单文件可带走；
 * 远程地址、不满足条件的图片保持原样。
 * @param markdown Markdown 源文
 * @param ctx 导出上下文
 * @param outPath 输出文件路径
 * @param error 失败时写入中文错误信息，可为 nullptr
 * @return 写入成功返回 true
 */
bool exportHtml(const QString& markdown, const ExportContext& ctx, const QString& outPath,
                QString* error = nullptr);

/**
 * 导出 A4 PDF（QTextDocument + QPdfWriter）。
 * 文档目录内的相对栅格图片与合法的 data URI 栅格图片会注册为 QTextDocument 图片资源并嵌入 PDF；
 * 远程地址、越界路径、超限/不支持的图片不读取外部文件。
 * @param markdown Markdown 源文
 * @param ctx 导出上下文
 * @param outPath 输出文件路径
 * @param error 失败时写入中文错误信息，可为 nullptr
 * @return 生成有效 PDF 返回 true
 */
bool exportPdf(const QString& markdown, const ExportContext& ctx, const QString& outPath,
               QString* error = nullptr);

/**
 * 导出 Word 文档（.docx，OOXML）。
 * 支持标题 h1-h6、段落、粗体/斜体/删除线/行内代码、外部链接、有序/无序/任务列表、
 * 引用块、围栏代码块、表格（表头加粗与边框）、本地栅格图片（按 DPI 与最大宽度缩放，
 * 写入 word/media）、Mermaid 图表（离线渲染为 PNG 写入 word/media）、水平线与换行；
 * 图片解析沿用 20MB 上限与文档目录内相对路径防护。
 * 空 Markdown 或图片超限时返回 false 并写入中文错误。
 * @param markdown Markdown 源文
 * @param ctx 导出上下文
 * @param outPath 输出文件路径
 * @param error 失败时写入中文错误信息，可为 nullptr
 * @return 生成有效 docx 返回 true
 */
bool exportDocx(const QString& markdown, const ExportContext& ctx, const QString& outPath,
                QString* error = nullptr);

/**
 * 导出 EPUB 3 电子书（.epub）。
 * 第一项为不压缩 mimetype，包含 container.xml、content.opf、nav.xhtml、封面、
 * 按最高级标题拆分的章节 XHTML、清理后的样式表与内嵌图片（本地图片、data URI 与
 * 离线渲染的 Mermaid 图表 PNG）；远程图片保留链接，目录穿越/缺失/超限图片按安全策略跳过或报错。
 * 空 Markdown 或图片超限时返回 false 并写入中文错误。
 * @param markdown Markdown 源文
 * @param ctx 导出上下文
 * @param outPath 输出文件路径
 * @param error 失败时写入中文错误信息，可为 nullptr
 * @return 生成有效 epub 返回 true
 */
bool exportEpub(const QString& markdown, const ExportContext& ctx, const QString& outPath,
                QString* error = nullptr);

/**
 * 由文档路径推导导出元数据标题：取去扩展名的文件名（如 export.md → export、a.b.md → a.b）。
 * 路径为空或仅空白时返回空字符串，由调用方保留未命名文档的显示名。
 * @param filePath 文档文件路径
 * @return 去除扩展名后的标题文本
 */
QString exportTitleFromPath(const QString& filePath);

/**
 * Word 导出文件对话框过滤器与推荐扩展名（不含前导点），供 GUI 文件选择使用。
 */
QString docxFileFilter();
QString docxExtension();

/**
 * EPUB 导出文件对话框过滤器与推荐扩展名（不含前导点），供 GUI 文件选择使用。
 */
QString epubFileFilter();
QString epubExtension();

} // namespace qingmo
