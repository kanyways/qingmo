// QingMo - 文件夹内容搜索（不依赖 GUI）
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <memory>

namespace qingmo {

/** 多标签过滤模式。 */
enum class TagFilterMode {
    /** 文档必须同时包含全部指定标签（默认）。 */
    And,
    /** 文档包含任一指定标签即可。 */
    Or
};

/** 文件夹搜索选项。 */
struct SearchOptions {
    bool caseSensitive = false;
    bool wholeWord = false;
    bool useRegex = false;
    int maxResults = 1000;
    int maxFileBytes = 5 * 1024 * 1024;
    /** 标签过滤列表；空表示不按标签过滤。匹配大小写不敏感。 */
    QStringList tags;
    /** 多标签过滤模式，默认 AND。 */
    TagFilterMode tagMode = TagFilterMode::And;
};

/** 单条搜索结果。 */
struct SearchHit {
    QString filePath;   // 绝对路径
    int line = 1;       // 1 起始
    int column = 1;     // 1 起始
    QString lineText;   // 命中行原文（可截断到约 240 字符，去首尾空白）
};

/** 一次文件夹搜索的结果。 */
struct SearchResult {
    QVector<SearchHit> hits;
    int filesScanned = 0;
    bool truncated = false;
    QString error;
};

/** 行内匹配范围（用于结果摘要高亮）。 */
struct SearchMatchRange {
    /** 起始 UTF-16 下标，0 起始。 */
    int start = 0;
    /** 匹配长度（字符数，始终大于 0）。 */
    int length = 0;
};

/** 搜索输入解析结果：剥离 tag: 语法后的文本查询与标签列表。 */
struct ParsedSearchInput {
    /** 去除 tag: 片段后的正文查询；可能为空（仅标签搜索）。 */
    QString textQuery;
    /** 从输入中提取的标签（去重、不含 #，保留首次写法）。 */
    QStringList tags;
    /** 标签组合模式。 */
    TagFilterMode tagMode = TagFilterMode::And;
};

/**
 * 从 Markdown 文本提取标签。
 *
 * 规则与 WorkspaceIndex 保持一致：
 * - frontmatter（首行 --- 到闭合 ---）中的 tags 字段，支持标量、内联数组、逗号分隔与块列表；
 * - 正文行内 #tag（# 位于行首或空白之后，标签字符为 Unicode 字母数字、下划线、连字符），
 *   跳过围栏代码块；
 * - 标签去重大小写不敏感，保留首次出现的写法，不含 #。
 */
QStringList extractDocumentTags(const QString& content);

/**
 * 解析搜索输入中的标签语法。
 *
 * 支持 `tag:标签`、`tag:"带 空格"` 与 `tag:a,b`；片段需位于开头或空白之后。
 * 从查询文本中移除标签片段，若不含标签语法则原样保留输入（不裁剪内部空白）。
 */
ParsedSearchInput parseSearchInput(const QString& input,
                                   TagFilterMode defaultMode = TagFilterMode::And);

/**
 * 计算一行文本中与查询匹配的高亮范围。
 *
 * 与 searchInFolder 使用完全一致的大小写/全词/正则规则；跳过零长度匹配；
 * 查询为空或正则非法时返回空列表。
 */
QVector<SearchMatchRange> findMatchRanges(const QString& line, const QString& query,
                                          const SearchOptions& options);

/** 在 rootDir 下递归搜索文本文件（.md .markdown .mdown .mkd .txt，忽略隐藏文件与 .git/build/node_modules 等目录）。 */
SearchResult searchInFolder(const QString& rootDir, const QString& query,
                            const SearchOptions& options,
                            const std::shared_ptr<std::atomic_bool>& cancelled = nullptr);

} // namespace qingmo
