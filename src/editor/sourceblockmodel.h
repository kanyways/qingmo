// QingMo - IR（即时渲染）顶层源块分区模型（纯 QtCore，不依赖 GUI）
//
// 设计目标：为「源文为唯一真值 + 点击渲染块浮层编辑该块 Markdown 原文」提供确定性的顶层块切片。
// 本模块只做保守、可逆、可测试的源码区间划分，不负责 Markdown 渲染，也不猜测语义。
//
// 核心不变量（实现与测试必须共同保证）：
// 1. 偏移基于 QString 的 UTF-16 码元（与 QTextDocument / QPlainTextEdit 位置一致），
//    区间左闭右开 [startOffset, endOffset)；内部换行（LF / CRLF / CR）原样保留，不做规范化。
// 2. startOffset 指向首行逻辑内容起点（文件首字符为 BOM 时跳过 BOM，BOM 留在块外间隔中，
//    因此替换首块不会误删 BOM）；endOffset 指向末行内容末尾（不含该行换行符）。
//    对任意有效块，markdown.mid(startOffset, endOffset - startOffset) 精确等于该块原文，
//    不含块前/块后的空行分隔。
// 3. 行号 0 起始，startLine / endLine 均为闭区间；块的 startLine 与 endLine 对应行必为非空行。
//    松列表、引用、脚注续行、缩进代码块内部的空行保留在块内。
// 4. blocks 按 startOffset 严格递增、互不重叠、有序；所有非空行恰好属于一个块；
//    「块文本 + 块间/首尾间隔原文」按序拼接可逐字符还原整篇文档。
// 5. replaceBlock 只替换目标块 [startOffset, endOffset)，块外前缀/后缀逐字符不变；
//    越界或非法区间返回 false 且不写出结果；不重新解析、不改写换行。
#pragma once

#include <QString>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/** IR 顶层源块类型（按确定性语法保守分类）。 */
enum class SourceBlockKind {
    FrontMatter,        ///< 文件开头 YAML front matter（--- ... ---/...）
    Heading,            ///< ATX 标题（# .. ######）或 Setext 标题（=== / ---）
    Paragraph,          ///< 连续非空普通段落行（含硬换行、行内语法）
    List,               ///< 列表整组（无序/有序/任务列表，含嵌套、续行与松列表空行）
    BlockQuote,         ///< 引用块（连续 > 行及惰性续行；内部结构整体归入本块）
    FencedCode,         ///< 围栏代码块（``` / ~~~，含 Mermaid；未闭合延伸到文末非空行）
    Table,              ///< GFM 管道表格（表头 + 分隔行 + 数据行，逻辑与 tableedit 一致）
    MathBlock,          ///< 数学块（$$ ... $$，独占行、单行或跨行）
    ThematicBreak,      ///< 分隔线（--- / *** / ___，标记 >= 3）
    HtmlBlock,          ///< 顶层原始 HTML 块（以 <tag / <!-- / <? 等开头，到空行为止）
    LinkRefDefinition,  ///< 链接引用定义（[ref]: destination ...），MVP 不可内联编辑
    FootnoteDefinition, ///< 脚注定义 [^id]: ...（含 4 空格/Tab 续行与内部空行）
    Other               ///< 其他未支持块（当前用于缩进代码块等），MVP 整篇回退
};

/**
 * 一个顶层源块的源码区间。
 *
 * index 为块在 blocks 中的 0 起始序号；startLine/endLine 为 0 起始物理行号（含端点）；
 * startOffset/endOffset 为 QString UTF-16 偏移，左闭右开，定义见文件头不变量。
 */
struct SourceBlock {
    int index = 0;                                ///< 块序号（0 起始，与 blocks 下标一致）
    SourceBlockKind kind = SourceBlockKind::Paragraph; ///< 块类型
    int startLine = 0;                            ///< 首行号（含，0 起始）
    int endLine = 0;                              ///< 末行号（含，0 起始）
    int startOffset = 0;                          ///< 首字符 UTF-16 偏移（含）
    int endOffset = 0;                            ///< 末字符后 UTF-16 偏移（不含，不含末行换行）

    /** 行数（含端点）。
     * @return endLine - startLine + 1；非法区间返回 0。 */
    int lineCount() const { return endLine >= startLine ? (endLine - startLine + 1) : 0; }

    /** 偏移是否落在块区间内（左闭右开）。
     * @param offset UTF-16 偏移。
     * @return offset 在 [startOffset, endOffset) 返回 true。 */
    bool containsOffset(int offset) const
    {
        return startOffset >= 0 && endOffset >= startOffset && offset >= startOffset
               && offset < endOffset;
    }

    /** 行号是否落在块区间内（含端点）。
     * @param line 0 起始行号。
     * @return startLine <= line <= endLine 返回 true。 */
    bool containsLine(int line) const
    {
        return startLine >= 0 && endLine >= startLine && line >= startLine && line <= endLine;
    }

    /** 从原文本切出该块原文（含内部换行，不含首尾间隔与末行换行）。
     * @param markdown 原始 Markdown 文本。
     * @return 区间合法时返回 markdown.mid(startOffset, endOffset - startOffset)；非法返回空串。 */
    QString slice(const QString& markdown) const;
};

/** 整篇顶层分块结果。 */
struct BlockParseResult {
    QVector<SourceBlock> blocks; ///< 有序、不重叠的顶层块
    bool complete = true;        ///< 是否满足 MVP 内联编辑条件（结构完整 + 类型支持 + 单一脚注组 + 未超 64K）
    QString warning;             ///< complete 为 false 时的中文原因（多条以「；」连接）；无则空

    /** 按行号查找块（闭区间，含内部空行）。 */
    const SourceBlock* blockAtLine(int line) const;

    /** 按 UTF-16 偏移查找块（左闭右开）。 */
    const SourceBlock* blockAtOffset(int offset) const;

    /** 按行号查找块下标；未命中返回 -1。 */
    int blockIndexAtLine(int line) const;

    /** 按偏移查找块下标；未命中返回 -1。 */
    int blockIndexAtOffset(int offset) const;
};

/** MVP 内联编辑允许的最大文档长度（QString UTF-16 码元数，64K）。 */
constexpr int kInlineEditMaxChars = 64 * 1024;

/**
 * 解析 Markdown 顶层源块。
 *
 * 纯行扫描，复杂度 O(n)（按 UTF-16 码元计）；对无法确定的复杂结构采用保守分类并
 * 在 complete=false / warning 中提示整篇回退，绝不猜测写回范围。
 *
 * @param markdown 原始 Markdown 源文（保留原始换行，可含 BOM）。
 * @return 分块结果；块区间满足文件头不变量。
 */
BlockParseResult parseBlocks(const QString& markdown);

/** 该块类型在 MVP 中是否支持浮层内联编辑（整块原文编辑）。 */
bool isSupportedForInlineEdit(SourceBlockKind kind);

/** 块类型的中文展示名（用于浮层底栏/提示/无障碍文案）。 */
QString sourceBlockKindLabel(SourceBlockKind kind);

/**
 * 查找包含指定行号的块（0 起始行号；闭区间，包含松列表等内部空行）。
 *
 * @param result 解析结果。
 * @param line 0 起始行号。
 * @return 命中块指针（指向 result.blocks 内部）；空白间隔行或越界返回 nullptr。
 */
const SourceBlock* blockAtLine(const BlockParseResult& result, int line);

/**
 * 查找包含指定 UTF-16 偏移的块（左闭右开 [startOffset, endOffset)）。
 *
 * @param result 解析结果。
 * @param offset UTF-16 偏移。
 * @return 命中块指针；落在块间/首尾空白、换行、BOM 或越界返回 nullptr。
 */
const SourceBlock* blockAtOffset(const BlockParseResult& result, int offset);

/**
 * 仅替换目标块区间，生成新文档文本。
 *
 * 校验 block.startOffset/endOffset 合法且位于 text 内；成功时 *outText = 前缀 + newText + 后缀，
 * 块外每个字符（含 BOM、CRLF、空行）保持不变；不重新解析。失败时不写 *outText。
 *
 * @param text 原文本。
 * @param block 目标块（使用其 startOffset/endOffset，允许手工构造）。
 * @param newText 替换文本（可为空串，表示删除块原文但保留块外空行/换行）。
 * @param outText 输出新文本（可为 nullptr，此时仅校验并返回是否合法）。
 * @return 区间合法返回 true；非法返回 false。
 */
bool replaceBlock(const QString& text, const SourceBlock& block, const QString& newText,
                  QString* outText);

/**
 * 源块模型：持有源文与解析结果，提供按行/按偏移查询与最小范围替换辅助。
 *
 * 非线程安全；setText 后旧块指针失效。文本始终保持调用者给出的原始内容（不规范化）。
 */
class SourceBlockModel
{
public:
    /** 构造空模型（零块，complete=true）。 */
    SourceBlockModel() = default;

    /** 以给定 Markdown 文本构造并立即解析。 */
    explicit SourceBlockModel(const QString& markdown);

    /** 重新设置源文并解析。 */
    void setText(const QString& markdown);

    /** 当前源文（原始换行与 BOM 不变）。 */
    const QString& text() const { return text_; }

    /** 最近一次解析结果。 */
    const BlockParseResult& result() const { return result_; }

    /** 块列表快捷访问。 */
    const QVector<SourceBlock>& blocks() const { return result_.blocks; }

    /** 块数量。 */
    int blockCount() const { return result_.blocks.size(); }

    /** 是否满足 MVP 内联编辑条件（见 complete 语义）。 */
    bool isComplete() const { return result_.complete; }

    /** complete 为 false 时的原因；否则空串。 */
    QString warning() const { return result_.warning; }

    /** 按行号查找块（闭区间）。 */
    const SourceBlock* blockAtLine(int line) const;

    /** 按 UTF-16 偏移查找块（左闭右开）。 */
    const SourceBlock* blockAtOffset(int offset) const;

    /** 按行号查找块下标；未命中返回 -1。 */
    int blockIndexAtLine(int line) const;

    /** 按偏移查找块下标；未命中返回 -1。 */
    int blockIndexAtOffset(int offset) const;

    /** 切出指定下标块的原文；越界返回空串。 */
    QString blockText(int index) const;

    /** 使用给定块对象做最小范围替换（校验通过后委托自由函数 replaceBlock）。 */
    bool replaceBlock(const SourceBlock& block, const QString& newText, QString* outText) const;

    /** 按块下标替换并返回新文本；index 越界返回 false 且不写 *outText。 */
    bool replaceBlock(int index, const QString& newText, QString* outText) const;

    /** 按块下标替换并返回新文本；失败时 ok（若非空）置 false 并返回空串。 */
    QString replacedText(int index, const QString& newText, bool* ok = nullptr) const;

    /** 解析给定文本（等价于自由函数 parseBlocks）。 */
    static BlockParseResult parseBlocks(const QString& markdown);

    /** 该块类型在 MVP 中是否支持浮层内联编辑。 */
    static bool isSupportedForInlineEdit(SourceBlockKind kind);

    /** 块类型中文名。 */
    static QString kindLabel(SourceBlockKind kind);

private:
    QString text_;             ///< 原始 Markdown 文本
    BlockParseResult result_;  ///< 当前解析结果
};

} // namespace qingmo
