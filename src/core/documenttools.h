// QingMo - Markdown 文档合并与拆分核心逻辑（无 GUI 依赖）
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace qingmo {

/** 合并输入：一篇待合并文档（已解码文本，可含 BOM/CRLF）。 */
struct MergeDocumentInput {
    /** 源文件路径（可为空，用于默认标题与等路径校验）。 */
    QString path;
    /** 显式标题；为空时由 path 文件名去扩展名推导。 */
    QString title;
    /** 文档正文（内部会去 BOM、规范化换行并去掉首尾纯空白行）。 */
    QString content;
};

/** 合并时分隔方式。 */
enum class MergeSeparator {
    BlankLine,      ///< 空行衔接（两文档之间一个空行）
    HorizontalRule, ///< 插入 `---` 分隔线
    Custom          ///< 使用自定义分隔字符串（非空白）
};

/** 合并选项。 */
struct MergeOptions {
    /** 文档间分隔方式。 */
    MergeSeparator separator = MergeSeparator::BlankLine;
    /** 自定义分隔字符串（仅 Custom 使用；去首尾换行后不能为空）。 */
    QString customSeparator;
    /** 是否在每个文档前添加 `# <标题>` 一级标题（同名首行 H1 不重复）。 */
    bool addSourceHeadings = false;
    /** 是否在开头生成目录（收集 H1–H3，GitHub 风格中文锚点）。 */
    bool generateToc = false;
};

/** 合并结果。 */
struct MergeResult {
    /** 是否成功。 */
    bool ok = false;
    /** 合并后的 Markdown 正文（LF 换行、单个换行结尾）。 */
    QString content;
    /** 失败原因（中文）；成功时为空。 */
    QString error;
    /** 非致命提示（例如跳过的空文档、未生成目录）。 */
    QStringList warnings;
};

/**
 * 合并多篇 Markdown 文档为单篇文本（不写盘）。
 * 规则：去 BOM、CRLF/CR 归一化为 LF、去掉每篇首尾纯空白行；空白文档跳过并写入 warnings；
 * 按输入顺序以分隔符拼接；输出以单个换行结尾。输入为空、全部为空、含 NUL 二进制、
 * 自定义分隔符为空或总字符超过上限时返回 ok=false 与中文 error。
 * @param inputs 待合并文档，至少 1 篇。
 * @param options 合并选项。
 * @return 合并结果（含 warnings）。
 */
MergeResult mergeMarkdownDocuments(const QVector<MergeDocumentInput>& inputs, const MergeOptions& options);

/**
 * 读取磁盘上的若干文本文件并合并（不修改输入文件）。
 * 单个文件缺失/不可读/二进制时返回 ok=false 与中文 error。
 * @param paths 待合并文件路径（按合并顺序）。
 * @param options 合并选项。
 * @return 合并结果。
 */
MergeResult mergeMarkdownFiles(const QStringList& paths, const MergeOptions& options);

/** 拆分方式。 */
enum class SplitMode {
    ByHeadingLevel, ///< 按指定级别的 ATX 标题切分
    ByLineCount,    ///< 按固定行数切分
    ByMaxBytes      ///< 按 UTF-8 字节近似上限切分
};

/** 拆分选项。 */
struct SplitOptions {
    /** 拆分方式。 */
    SplitMode mode = SplitMode::ByHeadingLevel;
    /** 按标题拆分时的精确级别（1–6，仅识别 ATX 标题）。 */
    int headingLevel = 2;
    /** 按行数拆分时每个文件的目标行数（>= 1）。 */
    int linesPerFile = 500;
    /** 按大小拆分时每个文件的近似 UTF-8 字节上限（>= 1024）。 */
    int maxBytes = 256 * 1024;
    /** 按标题拆分时，首个标题前的有效内容是否单独作为「前言」分段。 */
    bool keepPreambleSeparate = true;
    /** 文件名前缀；去空白后为空时回退 "part"。 */
    QString fileNamePrefix;
    /** 是否在文件名中追加清理后的标题（前言/首标题）。 */
    bool useHeadingAsFilename = true;
    /** 按标题拆分时是否把标题行保留在分段正文开头（仅 ByHeadingLevel 生效）。 */
    bool headingIncludedInPart = true;
};

/** 拆分计划中的单个分段（尚未写盘）。 */
struct SplitPart {
    /** 建议文件名（含 .md 扩展名，已清理、去重）。 */
    QString fileName;
    /** 分段正文（原始行与换行保留；特定选项下可去掉段首标题行）。 */
    QString content;
    /** 在规范化原文中的起始行号（1 起始，闭区间）。 */
    int startLine = 0;
    /** 在规范化原文中的结束行号（1 起始，闭区间）。 */
    int endLine = 0;
    /** content 的 UTF-8 字节数。 */
    int bytes = 0;
    /** 建议标题（用于文件名/预览摘要；可能为空）。 */
    QString suggestedTitle;
};

/** 拆分计划结果。 */
struct SplitPlan {
    /** 是否成功生成计划（至少 1 个分段）。 */
    bool ok = false;
    /** 分段列表（按原文顺序）。 */
    QVector<SplitPart> parts;
    /** 失败原因（中文）；成功时为空。 */
    QString error;
    /** 非致命提示（多个提示以「；」连接）。 */
    QString warning;
};

/**
 * 生成 Markdown 拆分计划（不写盘）。
 * 输入会去 BOM 并把 CRLF/CR 归一化为 LF；按行区间切分时分段 content 顺序拼接等于规范化原文
 * （仅在 ByHeadingLevel 且 headingIncludedInPart=false 时移除标题行）。围栏代码块、
 * HTML 注释与 YAML front matter 中的伪标题不会被当作切分点；按行数/大小拆分不会切断未闭合围栏。
 * 参数非法或文档空白时 ok=false 并给出中文 error。
 * @param markdown 原始 Markdown 文本。
 * @param options 拆分选项。
 * @return 拆分计划（含分段、文件名、行范围与提示）。
 */
SplitPlan splitMarkdownDocument(const QString& markdown, const SplitOptions& options);

/**
 * 清理文件名片段：空白/非法字符（<>:"/\|?*）与控制字符转为 `-`，折叠连续 `-`，
 * 去掉首尾 `.`/`-`/空格，中文保留；超长截断到 maxLength；Windows 保留名（CON/PRN/AUX/NUL/COM1-9/LPT1-9）
 * 前加 `_`。清理后为空返回空串。
 * @param raw 原始名称片段。
 * @param maxLength 最大字符数（默认 80）。
 * @return 可安全用作文件名的片段。
 */
QString sanitizeFileComponent(const QString& raw, int maxLength = 80);

/**
 * 以 UTF-8（无 BOM）原子写入文本文件（QSaveFile）。
 * @param path 目标路径（父目录需已存在）。
 * @param text 文本内容。
 * @param error 失败时输出中文错误（可空）。
 * @return 写入并提交成功返回 true。
 */
bool writeTextFileAtomic(const QString& path, const QString& text, QString* error = nullptr);

/**
 * 判断两个路径是否指向同一文件位置。
 * 已存在文件使用 canonicalFilePath；不存在时对父目录规范化后拼接文件名；Windows 忽略大小写。
 * @param a 路径 A。
 * @param b 路径 B。
 * @return 指向同一位置返回 true；任一为空返回 false。
 */
bool pathsReferToSameFile(const QString& a, const QString& b);

} // namespace qingmo
