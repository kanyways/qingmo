// QingMo - Office 文档生成（DOCX / EPUB 3，纯 C++ ZIP Store 容器）
#pragma once

#include "export/exporter.h"

#include <QByteArray>
#include <QString>

namespace qingmo {
namespace office {

/**
 * 生成 Word 文档（.docx，OOXML）的完整 ZIP 字节内容。
 *
 * 纯内存生成，ZIP 采用 Store（方法 0）与自实现 CRC32；所有时间戳固定，
 * 相同输入产生相同字节。空 Markdown 返回失败并写入中文错误。
 * html 为导出层预处理后的 HTML（已包含数学公式图片与主题结构变换）。
 * @param markdown Markdown 源文（用于空文档校验）
 * @param html 预处理后的 HTML 片段
 * @param ctx 导出上下文（baseUrl 解析本地图片，title 写入核心属性）
 * @param outBytes 成功时写入完整 .docx 文件字节
 * @param error 失败时写入中文错误信息，可为 nullptr
 * @return 生成成功返回 true
 */
bool buildDocx(const QString& markdown, const QString& html, const ExportContext& ctx,
               QByteArray* outBytes, QString* error = nullptr);

/**
 * 生成 EPUB 3 电子书的完整 ZIP 字节内容。
 *
 * 第一项为不压缩的 mimetype（application/epub+zip），随后为
 * META-INF/container.xml、OEBPS/content.opf、nav.xhtml、章节 XHTML、
 * 样式表与内嵌图片；按最高级标题拆分章节，无标题则单章。
 * 相同输入产生相同字节（标识符与修改时间为确定性值）。
 * 空 Markdown 返回失败并写入中文错误。
 * html 为导出层预处理后的 HTML（已包含数学公式图片）；若 ctx.theme 非空，
 * 主题结构变换在章节拆分之后应用于各章 XHTML 正文，避免影响标题拆分。
 * @param markdown Markdown 源文（用于空文档校验与确定性标识符）
 * @param html 预处理后的 HTML 片段
 * @param ctx 导出上下文（baseUrl 解析本地图片，css 为清理后的样式表，title 为书名）
 * @param outBytes 成功时写入完整 .epub 文件字节
 * @param error 失败时写入中文错误信息，可为 nullptr
 * @return 生成成功返回 true
 */
bool buildEpub(const QString& markdown, const QString& html, const ExportContext& ctx,
               QByteArray* outBytes, QString* error = nullptr);

} // namespace office
} // namespace qingmo
