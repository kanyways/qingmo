// QingMo - 富文本 HTML（Word / Excel / 网页剪贴板）转 Markdown
#pragma once

#include <QString>

namespace qingmo {

/**
 * HTML 转 Markdown 选项。
 */
struct HtmlToMarkdownOptions {
    /** 为 true 时把 <img> 转为 ![alt](src)；为 false 时仅保留 alt 文本。 */
    bool preserveImages = true;
    /** 为 true 时把 <a href> 转为 [text](href)；为 false 时仅保留链接文字。 */
    bool preserveLinks = true;
    /** 为 true 时转义正文里的 Markdown 特殊字符（\ * _ ` [ ] < ~ 等）。 */
    bool escapeMarkdown = true;
};

/**
 * 把剪贴板 HTML 转为干净的 GFM Markdown。
 *
 * 支持标题、段落、<br> 换行、水平线、粗体/斜体/删除线、行内代码、
 * 链接、图片（保留 src）、无序/有序/嵌套列表、引用块、围栏代码块，
 * 以及 <table> 到 GFM 管道表格的转换（colspan/rowspan 降级为网格占位，
 * 无表头时补齐空表头行）。
 *
 * 会忽略 Word 条件注释、<style>/<script>/<head>/<xml>、mso-* 样式属性
 * 与只含 &nbsp;/空白的空段落，并解码常见命名与数字 HTML 实体。
 *
 * @param html 剪贴板 HTML 文本。
 * @param plainFallback HTML 为空或转换结果为空时使用的纯文本回退。
 * @param options 转换选项。
 * @return Markdown 文本（不含首尾空行）；无内容时返回经过换行规范化的
 *         plainFallback（两者皆空时返回空字符串）。
 */
QString htmlToMarkdown(const QString& html,
                       const QString& plainFallback = QString(),
                       const HtmlToMarkdownOptions& options = HtmlToMarkdownOptions());

/**
 * 带选项、不带纯文本回退的便捷重载。
 */
QString htmlToMarkdown(const QString& html, const HtmlToMarkdownOptions& options);

} // namespace qingmo
