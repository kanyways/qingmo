// QingMo - Markdown 渲染（md4c -> 适配 Qt 富文本的 HTML 片段）
#pragma once

#include <QString>
#include <QVector>

namespace qingmo {

/**
 * Markdown 渲染选项。
 */
struct RenderOptions {
    /** 为 true 时把任务列表复选框渲染为 qingmo-task://<index> 链接。 */
    bool linkTaskCheckboxes = false;
    /** 为 true 时解析 GFM 脚注（[^id] 引用与 [^id]: 定义），输出上标链接与文末脚注区。 */
    bool footnotes = true;
    /** 为 true 时 Callout 与代码高亮使用暗色调色板；默认 false（亮色）。 */
    bool darkTheme = false;
    /** 为 true 时对 fenced code block 已知语言生成内联颜色 span；默认开启。 */
    bool syntaxHighlight = true;
    /**
     * 为 true 时跳过 rewriteHtmlForQt，保留 md4c 输出的原始 HTML（含 <style>/class/style 等完整属性），
     * 供高保真渲染器（HighFidelityHtmlRenderer）安全清洗后消费；默认 false 保持 Qt 富文本降级行为。
     */
    bool preserveRawHtml = false;
};

/**
 * 把 Markdown 渲染成 Qt QTextDocument 可解析的 HTML 片段（不含 <html>/<body>）。
 * 启用 GFM 方言（表格、删除线、任务列表、自动链接）、wiki 链接
 * （[[目标#标题|别名]] → <a href="qingmo-wiki:...">）、LaTeX 数学公式
 * 与脚注，并把任务列表复选框转成字符。
 *
 * 内嵌 HTML 会按 Qt 富文本能力做样式映射与降级：<details>/<summary> 展开为
 * 标题+内容块，<kbd>/<mark> 补充可见样式，<del>/<strike>/<ins>/<tt> 转换为
 * Qt 支持的语义标签，未知/<script>/<style> 等按规则清理或映射，style 仅保留
 * Qt 支持的 CSS 子集。
 *
 * 文档开头的 YAML front matter（首行 --- 且有闭合 ---/... 行）不参与渲染输出，
 * 源文保持不变；IR 模式由 DocumentTab 预先剥离正文并单独渲染元数据卡片。
 */
QString renderMarkdownToHtml(const QString& markdown);

/**
 * 带渲染选项的 Markdown 渲染重载。
 * 默认行为与单参重载完全一致；linkTaskCheckboxes 为 true 时，任务复选框
 * 按出现顺序渲染为 <a href="qingmo-task://<index>">，index 与
 * findTaskListLines() 的返回顺序一一对应；footnotes 默认为 true，
 * 置 false 时关闭脚注解析（保持原有普通 Markdown 输出）。
 */
QString renderMarkdownToHtml(const QString& markdown, const RenderOptions& options);

/**
 * 返回每个任务列表项在源文中的 0 起始行号。
 * 跳过围栏代码块，识别 - [ ] / - [x] / * [ ] / + [ ] / 1. [ ] 等写法，
 * 返回顺序与 md4c 的渲染顺序一致。
 */
QVector<int> findTaskListLines(const QString& markdown);

} // namespace qingmo
