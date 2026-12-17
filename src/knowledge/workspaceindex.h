// QingMo - 知识库工作区索引（笔记解析 / 双链 / 反向链接 / 闪卡汇聚，纯 QtCore）
#pragma once

#include <QHash>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/** 一条 wiki 链接：[[target]] / [[target|alias]] / [[target#heading|alias]]。 */
struct WikiLink {
    /** [[ 与 | 或 # 之间的目标（去空白，不含 .md 也可以匹配）。 */
    QString target;
    /** # 后的标题，可空。 */
    QString heading;
    /** | 后的显示文本，可空。 */
    QString alias;
    /** 0 起始行号。 */
    int line = 0;
    /** 原始 [[...]] 文本。 */
    QString raw;
};

/** 行尾块锚点 ^id。 */
struct BlockAnchor {
    /** 锚点 id，字符集 [A-Za-z0-9_-]。 */
    QString id;
    /** 0 起始行号。 */
    int line = 0;
    /** 去掉 ^id 后的块文本摘要（约 120 字符）。 */
    QString preview;
};

/** 块引用 ((id)) 或 ((id "文本"))。 */
struct BlockRef {
    /** 被引用的块 id，字符集 [A-Za-z0-9_-]。 */
    QString id;
    /** ((id "文本")) 中的文本，可空。 */
    QString anchorText;
    /** 0 起始行号。 */
    int line = 0;
};

/**
 * 嵌入引用：![[笔记]] / ![[笔记#标题]] / ![[笔记#^块id]] / ![[#标题]] /
 * ![[#^块id]] / !((块id)) / !((笔记#^块id))。
 */
struct EmbedRef {
    /** 原始嵌入文本（含 ! 前缀，已去除首尾空白）。 */
    QString raw;
    /** 目标笔记名或路径；同文档嵌入（![[#标题]] / !((块id))）为空。 */
    QString target;
    /** 目标标题（![[笔记#标题]]），可空。 */
    QString heading;
    /** 目标块 id（![[笔记#^块id]] 或 !((块id))），可空。 */
    QString blockId;
    /** true 表示 !((...)) 形式的块嵌入。 */
    bool isBlockRef = false;
    /** 0 起始行号。 */
    int line = 0;
    /** 0 起始列号（! 字符在该行的位置）。 */
    int column = 0;
};

/** 嵌入内容解析结果。 */
struct EmbedResolveResult {
    /** 是否解析成功。 */
    bool ok = false;
    /** 失败原因（ok=false 时非空）。 */
    QString error;
    /** 实际命中的目标笔记绝对路径。 */
    QString sourcePath;
    /** 抽取出的目标片段文本（整篇 / 标题章节 / 块段落）。 */
    QString content;
    /** 片段在目标笔记中的起始行（0 起始，含）；无法确定时为 -1。 */
    int startLine = -1;
    /** 片段在目标笔记中的结束行（0 起始，含）；无法确定时为 -1。 */
    int endLine = -1;
};

/** 从笔记 Q/A 块抽取的闪卡来源。 */
struct FlashcardSource {
    /** 稳定 id：sha1(absPath + "\n" + question + "\n" + answer) 十六进制。 */
    QString id;
    /** 来源文件绝对路径。 */
    QString filePath;
    /** 问题文本（去首尾空白）。 */
    QString question;
    /** 答案文本（去首尾空白，多行以 \n 连接）。 */
    QString answer;
    /** Q 行 0 起始行号。 */
    int line = 0;
};

/** 单篇笔记的解析元数据。 */
struct NoteMeta {
    /** 绝对路径。 */
    QString path;
    /** front matter title > 第一个 H1 > 文件名去扩展名。 */
    QString title;
    /** 去重后的标签（大小写不敏感，不含 #）。 */
    QStringList tags;
    /** 简单 YAML key -> 字符串/列表逗号连接（key 小写保存）。 */
    QMap<QString, QString> frontMatter;
    /** 正文中的 wiki 链接。 */
    QVector<WikiLink> links;
    /** 行尾块锚点。 */
    QVector<BlockAnchor> blocks;
    /** 块引用。 */
    QVector<BlockRef> blockRefs;
    /** 块级嵌入引用（![[...]] / !((...))）。 */
    QVector<EmbedRef> embeds;
    /** 抽取出的闪卡。 */
    QVector<FlashcardSource> flashcards;
    /** 字数（复用 computeStats）。 */
    int wordCount = 0;
    /** 字符数（复用 computeStats）。 */
    int charCount = 0;
    /** 行数（复用 computeStats）。 */
    int lineCount = 0;
    /** 文件修改时间（epoch 毫秒）。 */
    qint64 modifiedMs = 0;
};

/** 指向某篇笔记的反向链接。 */
struct Backlink {
    /** 来源文件绝对路径。 */
    QString fromPath;
    /** 0 起始行号。 */
    int line = 0;
    /** 来源行文本（trim，截断约 160 字符）。 */
    QString context;
    /** 原始链接文本。 */
    QString raw;
};

/** 一次工作区索引快照。 */
struct WorkspaceSnapshot {
    /** 工作区绝对路径。 */
    QString root;
    /** 全部已解析笔记，key = 绝对路径。 */
    QMap<QString, NoteMeta> notes;
    /** 反向链接，key = 目标文件绝对路径。 */
    QHash<QString, QVector<Backlink>> backlinks;
    /** 未解析的 wiki 目标（去重排序）。 */
    QStringList unresolvedTargets;
    /** 汇总所有卡片的闪卡来源（按 filePath、line 稳定排序）。 */
    QVector<FlashcardSource> allFlashcards;
};

/**
 * 解析单篇 Markdown 文本（不读写文件）。
 *
 * 支持 front matter、ATX 标题、正文 # 标签、wiki 链接、块锚点/块引用与 Q/A 闪卡；
 * 围栏代码块与 front matter 区域内的正文语法会被忽略。
 *
 * @param absPath 笔记绝对路径（用于标题兜底与闪卡稳定 id）。
 * @param content 笔记文本内容（LF/CRLF 均可）。
 * @param modifiedMs 文件修改时间（epoch 毫秒），由调用方提供。
 * @return 解析出的笔记元数据。
 */
NoteMeta parseNoteContent(const QString& absPath, const QString& content, qint64 modifiedMs = 0);

/**
 * 工作区索引：扫描根目录下的 Markdown 笔记，维护链接解析、反向链接与闪卡汇总。
 */
class WorkspaceIndex {
public:
    /** 构造索引；rootDir 非空时立即记录根并扫描。 */
    explicit WorkspaceIndex(const QString& rootDir = QString());

    /** 记录根目录并立即重建索引。 */
    void setRoot(const QString& rootDir);

    /** 返回当前工作区根目录绝对路径（未设置/已清空时为空）。 */
    QString root() const;

    /** 清空根目录、笔记与所有派生索引。 */
    void clear();

    /**
     * 递归扫描根目录下的 .md/.markdown/.mdown/.mkd 文件并重建索引。
     * 跳过隐藏文件/目录及 .git、build、node_modules、dist 等目录；重复调用幂等。
     */
    void rebuild();

    /**
     * 重新读取并解析单个文件；文件不存在或读取失败时从索引移除并返回 false。
     * 成功后刷新标题索引、反向链接、未解析目标与闪卡汇总。
     */
    bool updateFile(const QString& absPath);

    /** 从索引移除指定文件；实际移除返回 true，不存在返回 false。 */
    bool removeFile(const QString& absPath);

    /** 返回当前索引快照（只读引用，下一次修改前有效）。 */
    const WorkspaceSnapshot& snapshot() const;

    /** 查找指定绝对路径的笔记元数据；不存在返回 nullptr。 */
    const NoteMeta* note(const QString& absPath) const;

    /**
     * 解析 wiki 链接目标。
     *
     * 顺序：目标去空白并去掉 .md/.markdown 等后缀；(1) 绝对路径/根相对/来源文件目录相对路径
     * 在 notes 中存在；(2) title/stem 小写 lookup；(3) basename 匹配（多篇同名时优先同目录，
     * 其次路径字典序最小）。找不到返回空字符串。
     */
    QString resolveLinkTarget(const QString& target, const QString& fromPath = QString()) const;

    /** 返回指向指定文件的反向链接列表；不存在时为空。 */
    QVector<Backlink> backlinksFor(const QString& absPath) const;

    /**
     * 解析单条嵌入语法文本（允许首尾空白）。
     *
     * 支持：![[笔记]]、![[笔记#标题]]、![[笔记#^块id]]、![[#标题]]、![[#^块id]]、
     * ![[笔记|别名]]、!((块id))、!((笔记#^块id))。块 id 字符集为 [A-Za-z0-9_-]。
     * 解析成功时 out 写入结果（raw 为去首尾空白后的文本，line/column 为 0）。
     * @return 语法合法返回 true。
     */
    static bool parseEmbedSyntax(const QString& text, EmbedRef* out);

    /**
     * 解析单个嵌入引用并返回目标片段文本（不递归展开片段内的嵌套嵌入）。
     *
     * 目标解析：
     * - ![[笔记]] 返回整篇归一化正文（BOM 去除、换行归一为 LF，含 front matter）；
     * - ![[笔记#标题]] 返回标题行到下一个同级/上级标题之前的行（去除末尾空行）；
     * - ![[笔记#^块id]] / !((块id)) 返回块 id 所在段落到空行/标题边界，
     *   并去除该行末尾的 ^id 标记；
     * - 同文档嵌入（target 为空）在 fromPath 对应笔记内解析。
     *
     * 安全：目标必须位于工作区根目录内且为索引中的普通文件，拒绝路径穿越、
     * 绝对路径越界与符号链接逃逸；目标未索引/文件不存在/标题或块不存在均返回错误。
     *
     * @param embed 嵌入引用（可来自 NoteMeta::embeds 或 parseEmbedSyntax）。
     * @param fromPath 嵌入所在笔记的绝对路径（相对链接与同文档嵌入需要）。
     */
    EmbedResolveResult resolveEmbed(const EmbedRef& embed,
                                    const QString& fromPath = QString()) const;

    /**
     * 解析嵌入引用并递归展开片段中的嵌套嵌入。
     *
     * 循环检测以“目标文件 + 目标片段键（标题/块 id）”为粒度，检测到递归引用返回错误；
     * 最大嵌套深度限制避免恶意/异常文档导致无限展开。
     *
     * @param embed 嵌入引用。
     * @param fromPath 嵌入所在笔记的绝对路径。
     * @param maxDepth 最大嵌套深度（根嵌入深度为 1，必须 >=1；默认 8）。
     */
    EmbedResolveResult resolveEmbedExpanded(const EmbedRef& embed,
                                            const QString& fromPath = QString(),
                                            int maxDepth = 8) const;

private:
    /** 递归展开嵌套嵌入（内部使用），activeFragments 记录当前展开链上的片段键。 */
    EmbedResolveResult expandEmbed(const EmbedRef& embed, const QString& fromPath, int depth,
                                   int maxDepth, QSet<QString>& activeFragments) const;

    /** 重建 titleIndex / backlinks / unresolvedTargets / allFlashcards 等派生结构。 */
    void refreshDerived();

    /** 工作区根目录绝对路径。 */
    QString m_root;
    /** 当前快照数据。 */
    WorkspaceSnapshot m_snapshot;
    /** 小写名称/标题/相对路径 -> 绝对路径（冲突保留排序后的第一个）。 */
    QHash<QString, QString> m_titleIndex;
    /** 小写文件名（去扩展名）-> 全部匹配的笔记绝对路径（按路径排序）。 */
    QHash<QString, QStringList> m_stemIndex;
    /** 每篇笔记按行拆分的文本缓存，用于生成反向链接上下文。 */
    QHash<QString, QStringList> m_contentLines;
};

} // namespace qingmo
