// QingMo - 轻量代码语法高亮（纯 QtCore，输出内联颜色 span 的 HTML 片段）
#pragma once

#include <QString>

namespace qingmo {

/**
 * 判断语言是否受代码高亮支持（忽略大小写，支持常见别名，如 py/js/ts/sh/yml）。
 * @param language fenced code 的语言标识（不含 language- 前缀）
 * @return 支持返回 true；空字符串或未知语言返回 false
 */
bool isSyntaxHighlightLanguageSupported(const QString& language);

/**
 * 规范化语言别名。
 * @param language 原始语言标识
 * @return 规范名（如 cpp/python/javascript/typescript/bash/yaml）；未知时返回小写去空白原值
 */
QString normalizeSyntaxHighlightLanguage(const QString& language);

/**
 * 代码块是否在高亮上限内：行数不超过 2000 且 UTF-8 字节数不超过 200 KiB。
 * 超出上限时调用方应跳过高亮直接输出纯文本转义结果，避免大块卡顿。
 * @param code 代码纯文本
 * @return 在上限内返回 true
 */
bool isWithinSyntaxHighlightLimits(const QString& code);

/**
 * 把代码纯文本转换为带内联颜色 span 的 HTML 片段。
 *
 * 输出已做 HTML 转义；未知语言、空代码或超过上限时返回纯文本转义结果（不含 span）。
 * 亮色/暗色使用两套高对比可读调色板；保证去除标签并还原实体后的文本与输入完全一致。
 *
 * @param code 代码纯文本（不含围栏）
 * @param language 语言标识（如 cpp、python、json、html）
 * @param darkTheme true 使用暗色主题调色板，false 使用亮色调色板
 * @return HTML 片段
 */
QString highlightCodeToHtml(const QString& code, const QString& language, bool darkTheme = false);

} // namespace qingmo
