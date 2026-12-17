// QingMo - 知识库工作区索引实现（笔记解析 / 双链 / 反向链接 / 闪卡汇聚）
#include "knowledge/workspaceindex.h"

#include "core/textfile.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace qingmo {

namespace {

/** 块锚点预览截断长度。 */
constexpr int kBlockPreviewChars = 120;
/** 反向链接上下文截断长度。 */
constexpr int kBacklinkContextChars = 160;

/** 去掉首尾空白；若被成对单/双引号包裹则去掉引号。 */
QString stripQuotes(const QString& raw)
{
    QString value = raw.trimmed();
    if (value.size() >= 2) {
        const QChar first = value.at(0);
        const QChar last = value.at(value.size() - 1);
        if ((first == QLatin1Char('"') && last == QLatin1Char('"'))
            || (first == QLatin1Char('\'') && last == QLatin1Char('\''))) {
            value = value.mid(1, value.size() - 2).trimmed();
        }
    }
    return value;
}

/** 去掉文件开头的 UTF-8 BOM 字符并把 CRLF/CR 归一化为 LF，供逐行解析使用。 */
QString normalizeText(const QString& content)
{
    QString text = content;
    if (!text.isEmpty() && text.at(0) == QChar(0xFEFF)) {
        text.remove(0, 1);
    }
    if (text.contains(QLatin1Char('\r'))) {
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    }
    return text;
}

/** 按统一规则把正文拆分为行列表。 */
QStringList splitContentLines(const QString& content)
{
    return normalizeText(content).split(QLatin1Char('\n'));
}

/** 按字符数截断文本（不追加省略号）。 */
QString truncateChars(const QString& text, int maxChars)
{
    if (text.size() <= maxChars) {
        return text;
    }
    return text.left(maxChars);
}

/** 标签合法字符：Unicode 字母数字、下划线、连字符。 */
bool isTagChar(QChar ch)
{
    return ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-');
}

/** 块锚点/块引用 id 合法字符：ASCII 字母数字、下划线、连字符。 */
bool isAnchorIdChar(QChar ch)
{
    const ushort u = ch.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')
        || (u >= '0' && u <= '9') || u == '_' || u == '-';
}

/** 标签去重合并：大小写不敏感，保留首次出现的写法，不含 #。 */
void addUniqueTag(QStringList* tags, QSet<QString>* seen, const QString& raw)
{
    QString tag = raw.trimmed();
    if (tag.startsWith(QLatin1Char('#'))) {
        tag.remove(0, 1);
    }
    tag = tag.trimmed();
    if (tag.isEmpty()) {
        return;
    }
    const QString key = tag.toLower();
    if (seen->contains(key)) {
        return;
    }
    seen->insert(key);
    tags->append(tag);
}

/**
 * 解析 front matter 区域（不含首尾 --- 行）。
 * 支持 key: value、tags: [a, b]、key: 后跟 - item 列表；key 小写保存。
 */
void parseFrontMatterLines(const QStringList& lines, int startLine, int endLine,
                           QStringList* tags, QSet<QString>* seenTags,
                           QMap<QString, QString>* frontMatter)
{
    QString pendingKey;
    QStringList pendingItems;

    const auto flushPending = [&]() {
        if (pendingKey.isEmpty()) {
            return;
        }
        (*frontMatter)[pendingKey] = pendingItems.join(QStringLiteral(", "));
        if (pendingKey == QStringLiteral("tags")) {
            for (int i = 0; i < pendingItems.size(); ++i) {
                addUniqueTag(tags, seenTags, pendingItems.at(i));
            }
        }
        pendingKey.clear();
        pendingItems.clear();
    };

    for (int idx = startLine; idx < endLine; ++idx) {
        const QString raw = lines.at(idx);
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#'))) {
            continue;
        }
        if (trimmed == QStringLiteral("-") || trimmed.startsWith(QStringLiteral("- "))) {
            if (pendingKey.isEmpty()) {
                continue;
            }
            const QString item = stripQuotes(trimmed.mid(1));
            if (!item.isEmpty()) {
                pendingItems.append(item);
            }
            continue;
        }

        const int colon = raw.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString key = raw.left(colon).trimmed().toLower();
        if (key.isEmpty()) {
            continue;
        }
        const QString valueRaw = raw.mid(colon + 1).trimmed();
        flushPending();

        if (valueRaw.isEmpty()) {
            pendingKey = key;
            pendingItems.clear();
            continue;
        }

        QStringList listItems;
        bool isList = false;
        if (valueRaw.startsWith(QLatin1Char('[')) && valueRaw.endsWith(QLatin1Char(']'))) {
            const QString inner = valueRaw.mid(1, valueRaw.size() - 2);
            const QStringList parts = inner.split(QLatin1Char(','));
            for (int p = 0; p < parts.size(); ++p) {
                const QString item = stripQuotes(parts.at(p));
                if (!item.isEmpty()) {
                    listItems.append(item);
                }
            }
            isList = true;
        } else if (key == QStringLiteral("tags")
                   && !valueRaw.startsWith(QLatin1Char('"'))
                   && !valueRaw.startsWith(QLatin1Char('\''))
                   && valueRaw.contains(QLatin1Char(','))) {
            const QStringList parts = valueRaw.split(QLatin1Char(','));
            for (int p = 0; p < parts.size(); ++p) {
                const QString item = stripQuotes(parts.at(p));
                if (!item.isEmpty()) {
                    listItems.append(item);
                }
            }
            isList = true;
        }

        if (isList) {
            (*frontMatter)[key] = listItems.join(QStringLiteral(", "));
            if (key == QStringLiteral("tags")) {
                for (int i = 0; i < listItems.size(); ++i) {
                    addUniqueTag(tags, seenTags, listItems.at(i));
                }
            }
        } else {
            const QString value = stripQuotes(valueRaw);
            (*frontMatter)[key] = value;
            if (key == QStringLiteral("tags")) {
                addUniqueTag(tags, seenTags, value);
            }
        }
    }
    flushPending();
}

/**
 * 更新围栏代码块状态。
 * 返回值表示当前行是否应被当作代码块（含围栏界定行）整体跳过。
 */
bool updateFenceState(const QString& line, bool* inFence, QChar* fenceChar,
                      int* fenceLen, bool* delimiter)
{
    *delimiter = false;
    int indent = 0;
    const int len = line.size();
    while (indent < len && indent < 4 && line.at(indent) == QLatin1Char(' ')) {
        ++indent;
    }
    if (indent <= 3 && indent < len) {
        const QChar first = line.at(indent);
        if (first == QLatin1Char('`') || first == QLatin1Char('~')) {
            int run = 0;
            while (indent + run < len && line.at(indent + run) == first) {
                ++run;
            }
            if (run >= 3) {
                if (!*inFence) {
                    *inFence = true;
                    *fenceChar = first;
                    *fenceLen = run;
                    *delimiter = true;
                } else if (first == *fenceChar && run >= *fenceLen
                           && line.mid(indent + run).trimmed().isEmpty()) {
                    *inFence = false;
                    *delimiter = true;
                }
            }
        }
    }
    return *inFence || *delimiter;
}

/** 扫描单行中的 wiki 链接，记录目标、标题、别名、行号和原始文本。 */
void scanWikiLinks(const QString& line, int lineNo, NoteMeta* meta)
{
    int pos = 0;
    while (true) {
        const int open = line.indexOf(QStringLiteral("[["), pos);
        if (open < 0) {
            break;
        }
        const int close = line.indexOf(QStringLiteral("]]"), open + 2);
        if (close < 0) {
            break;
        }
        const QString inner = line.mid(open + 2, close - open - 2);
        const QString raw = line.mid(open, close + 2 - open);

        QString left = inner;
        QString alias;
        const int pipe = inner.indexOf(QLatin1Char('|'));
        if (pipe >= 0) {
            left = inner.left(pipe);
            alias = inner.mid(pipe + 1).trimmed();
        }

        QString target;
        QString heading;
        const int hash = left.indexOf(QLatin1Char('#'));
        if (hash >= 0) {
            target = left.left(hash).trimmed();
            heading = left.mid(hash + 1).trimmed();
        } else {
            target = left.trimmed();
        }

        if (!target.isEmpty()) {
            WikiLink link;
            link.target = target;
            link.heading = heading;
            link.alias = alias;
            link.line = lineNo;
            link.raw = raw;
            meta->links.append(link);
        }
        pos = close + 2;
    }
}

/** 扫描单行中的 #tag 标签（前面为行首或空白）。 */
void scanTags(const QString& line, NoteMeta* meta, QSet<QString>* seenTags)
{
    const int len = line.size();
    for (int i = 0; i < len; ++i) {
        if (line.at(i) != QLatin1Char('#')) {
            continue;
        }
        if (i > 0 && !line.at(i - 1).isSpace()) {
            continue;
        }
        int j = i + 1;
        while (j < len && isTagChar(line.at(j))) {
            ++j;
        }
        if (j > i + 1) {
            const QString tag = line.mid(i + 1, j - i - 1);
            addUniqueTag(&meta->tags, seenTags, tag);
            i = j - 1;
        }
    }
}

/** 解析行尾块锚点 ^id，允许行尾空白。 */
bool parseBlockAnchor(const QString& line, BlockAnchor* out)
{
    QString trimmedRight = line;
    while (!trimmedRight.isEmpty() && trimmedRight.at(trimmedRight.size() - 1).isSpace()) {
        trimmedRight.chop(1);
    }
    const int caret = trimmedRight.lastIndexOf(QLatin1Char('^'));
    if (caret < 0) {
        return false;
    }
    if (caret > 0 && !trimmedRight.at(caret - 1).isSpace()) {
        return false;
    }
    const QString id = trimmedRight.mid(caret + 1);
    if (id.isEmpty()) {
        return false;
    }
    for (int i = 0; i < id.size(); ++i) {
        if (!isAnchorIdChar(id.at(i))) {
            return false;
        }
    }
    out->id = id;
    out->preview = truncateChars(trimmedRight.left(caret).trimmed(), kBlockPreviewChars);
    return true;
}

/** 扫描单行中的块引用 ((id)) / ((id "文本")) / ((id '文本'))。 */
void scanBlockRefs(const QString& line, int lineNo, NoteMeta* meta)
{
    static const QRegularExpression re(QStringLiteral(
        "\\(\\(\\s*([A-Za-z0-9_-]+)\\s*(?:(?:\"([^\"]*)\"|'([^']*)')\\s*)?\\)\\)"));
    QRegularExpressionMatchIterator it = re.globalMatch(line);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        BlockRef ref;
        ref.id = match.captured(1);
        if (match.capturedStart(2) >= 0) {
            ref.anchorText = match.captured(2);
        } else if (match.capturedStart(3) >= 0) {
            ref.anchorText = match.captured(3);
        }
        ref.line = lineNo;
        meta->blockRefs.append(ref);
    }
}

/** 校验块锚点/块引用 id：非空且仅含 [A-Za-z0-9_-]。 */
bool isValidAnchorId(const QString& id)
{
    if (id.isEmpty()) {
        return false;
    }
    for (int i = 0; i < id.size(); ++i) {
        if (!isAnchorIdChar(id.at(i))) {
            return false;
        }
    }
    return true;
}

/** 扫描单行中的嵌入引用（![[...]] 与 !((...))），按出现位置记录行列号。 */
void scanEmbeds(const QString& line, int lineNo, QVector<EmbedRef>* out)
{
    int pos = 0;
    const int len = line.size();
    while (pos < len) {
        const int wikiPos = line.indexOf(QStringLiteral("![["), pos);
        const int blockPos = line.indexOf(QStringLiteral("!(("), pos);
        if (wikiPos < 0 && blockPos < 0) {
            break;
        }
        if (wikiPos >= 0 && (blockPos < 0 || wikiPos <= blockPos)) {
            const int close = line.indexOf(QStringLiteral("]]"), wikiPos + 3);
            if (close < 0) {
                break;
            }
            const QString token = line.mid(wikiPos, close + 2 - wikiPos);
            EmbedRef ref;
            if (WorkspaceIndex::parseEmbedSyntax(token, &ref)) {
                ref.line = lineNo;
                ref.column = wikiPos;
                out->append(ref);
            }
            pos = close + 2;
        } else {
            const int close = line.indexOf(QStringLiteral("))"), blockPos + 3);
            if (close < 0) {
                break;
            }
            const QString token = line.mid(blockPos, close + 2 - blockPos);
            EmbedRef ref;
            if (WorkspaceIndex::parseEmbedSyntax(token, &ref)) {
                ref.line = lineNo;
                ref.column = blockPos;
                out->append(ref);
            }
            pos = close + 2;
        }
    }
}

/** 判断 child 是否位于 root 内（二者均为绝对 clean 路径），不含 root 本身。 */
bool isLexicallyInside(const QString& root, const QString& child)
{
    if (root.isEmpty() || child.isEmpty()) {
        return false;
    }
    const QString r = QDir::cleanPath(root);
    const QString c = QDir::cleanPath(child);
    if (r == c) {
        return false;
    }
    QString prefix = r;
    if (!prefix.endsWith(QLatin1Char('/'))) {
        prefix += QLatin1Char('/');
    }
#ifdef Q_OS_WIN
    return c.startsWith(prefix, Qt::CaseInsensitive);
#else
    return c.startsWith(prefix);
#endif
}

/**
 * 校验 path 是工作区 root 内真实存在的普通文件。
 * 同时做词法包含与规范路径（解析符号链接）包含检查，拒绝路径穿越与符号链接逃逸。
 */
bool isSafeWorkspaceFile(const QString& root, const QString& path)
{
    if (!isLexicallyInside(root, path)) {
        return false;
    }
    const QFileInfo rootInfo(root);
    const QFileInfo targetInfo(path);
    if (!targetInfo.exists() || !targetInfo.isFile()) {
        return false;
    }
    const QString canonicalRoot = rootInfo.canonicalFilePath();
    const QString canonicalTarget = targetInfo.canonicalFilePath();
    if (canonicalRoot.isEmpty() || canonicalTarget.isEmpty()) {
        return false;
    }
    QString prefix = canonicalRoot;
    if (!prefix.endsWith(QLatin1Char('/'))) {
        prefix += QLatin1Char('/');
    }
#ifdef Q_OS_WIN
    return canonicalTarget.compare(canonicalRoot, Qt::CaseInsensitive) != 0
        && canonicalTarget.startsWith(prefix, Qt::CaseInsensitive);
#else
    return canonicalTarget != canonicalRoot && canonicalTarget.startsWith(prefix);
#endif
}

/** 生成用于循环检测的片段键：块 id > 标题（大小写折叠） > 整篇。 */
QString fragmentKeyOf(const EmbedRef& ref)
{
    if (!ref.blockId.isEmpty()) {
        return QStringLiteral("^") + ref.blockId;
    }
    if (!ref.heading.isEmpty()) {
        return QStringLiteral("#") + ref.heading.trimmed().toCaseFolded();
    }
    return QStringLiteral("*");
}

/** 判断行是否以问题标记 Q:/问： 开头，并返回标记后的文本。 */
bool matchQuestionMarker(const QString& line, QString* rest)
{
    const QString trimmed = line.trimmed();
    if (trimmed.startsWith(QStringLiteral("Q:"))) {
        if (rest) {
            *rest = trimmed.mid(2);
        }
        return true;
    }
    if (trimmed.startsWith(QStringLiteral("问："))) {
        if (rest) {
            *rest = trimmed.mid(2);
        }
        return true;
    }
    return false;
}

/** 判断行是否以答案标记 A:/答： 开头，并返回标记后的文本。 */
bool matchAnswerMarker(const QString& line, QString* rest)
{
    const QString trimmed = line.trimmed();
    if (trimmed.startsWith(QStringLiteral("A:"))) {
        if (rest) {
            *rest = trimmed.mid(2);
        }
        return true;
    }
    if (trimmed.startsWith(QStringLiteral("答："))) {
        if (rest) {
            *rest = trimmed.mid(2);
        }
        return true;
    }
    return false;
}

/** 在问题同行的剩余文本中查找被空白分隔的 A:/答： 标记，返回标记起始下标或 -1。 */
int findInlineAnswerMarker(const QString& rest)
{
    const int len = rest.size();
    for (int i = 1; i + 1 < len; ++i) {
        if (!rest.at(i - 1).isSpace()) {
            continue;
        }
        const QChar ch = rest.at(i);
        if (ch == QLatin1Char('A') && rest.at(i + 1) == QLatin1Char(':')) {
            return i;
        }
        if (ch == QChar(0x7B54) && rest.at(i + 1) == QChar(0xFF1A)) {
            return i;
        }
    }
    return -1;
}

/** 闪卡抽取状态机。 */
struct CardBuilder {
    enum State {
        Idle,
        WaitingAnswer,
        CollectingAnswer
    };
    State state = Idle;
    int line = 0;
    QString question;
    QStringList answerLines;
};

/** 清空闪卡构建状态。 */
void resetCard(CardBuilder* card)
{
    card->state = CardBuilder::Idle;
    card->line = 0;
    card->question.clear();
    card->answerLines.clear();
}

/** 完成当前卡片：问题与答案均非空时生成稳定 id 的 FlashcardSource。 */
void finalizeCard(CardBuilder* card, const QString& absPath,
                  QVector<FlashcardSource>* out)
{
    if (card->state == CardBuilder::CollectingAnswer) {
        const QString question = card->question.trimmed();
        const QString answer = card->answerLines.join(QLatin1Char('\n')).trimmed();
        if (!question.isEmpty() && !answer.isEmpty()) {
            FlashcardSource source;
            source.filePath = absPath;
            source.question = question;
            source.answer = answer;
            source.line = card->line;
            const QString idInput = absPath + QLatin1Char('\n') + question
                + QLatin1Char('\n') + answer;
            source.id = QString::fromLatin1(
                QCryptographicHash::hash(idInput.toUtf8(), QCryptographicHash::Sha1).toHex());
            out->append(source);
        }
    }
    resetCard(card);
}

/** 用当前行推进闪卡状态机。 */
void updateCardState(const QString& line, int lineNo, const QString& absPath,
                     CardBuilder* card, QVector<FlashcardSource>* out)
{
    if (line.trimmed().isEmpty()) {
        if (card->state == CardBuilder::CollectingAnswer) {
            finalizeCard(card, absPath, out);
        } else {
            resetCard(card);
        }
        return;
    }

    QString questionRest;
    if (matchQuestionMarker(line, &questionRest)) {
        if (card->state == CardBuilder::CollectingAnswer) {
            finalizeCard(card, absPath, out);
        } else {
            resetCard(card);
        }
        const int inlinePos = findInlineAnswerMarker(questionRest);
        if (inlinePos >= 0) {
            card->state = CardBuilder::CollectingAnswer;
            card->line = lineNo;
            card->question = questionRest.left(inlinePos).trimmed();
            card->answerLines.clear();
            card->answerLines.append(questionRest.mid(inlinePos + 2).trimmed());
        } else {
            card->state = CardBuilder::WaitingAnswer;
            card->line = lineNo;
            card->question = questionRest.trimmed();
            card->answerLines.clear();
        }
        return;
    }

    if (card->state == CardBuilder::WaitingAnswer) {
        QString answerRest;
        if (matchAnswerMarker(line, &answerRest)) {
            card->state = CardBuilder::CollectingAnswer;
            card->answerLines.clear();
            card->answerLines.append(answerRest.trimmed());
        } else {
            resetCard(card);
        }
        return;
    }

    if (card->state == CardBuilder::CollectingAnswer) {
        card->answerLines.append(line.trimmed());
    }
}

/** 判断文件名后缀是否为支持的 Markdown 扩展名。 */
bool isMarkdownFileName(const QString& fileName)
{
    const int dot = fileName.lastIndexOf(QLatin1Char('.'));
    if (dot < 0 || dot == fileName.size() - 1) {
        return false;
    }
    static const QStringList kExtensions = {
        QStringLiteral("md"),
        QStringLiteral("markdown"),
        QStringLiteral("mdown"),
        QStringLiteral("mkd")
    };
    return kExtensions.contains(fileName.mid(dot + 1).toLower());
}

/** 判断目录名是否属于应跳过的无关目录。 */
bool isSkippedDirName(const QString& name)
{
    static const QStringList kSkipped = {
        QStringLiteral(".git"),
        QStringLiteral(".svn"),
        QStringLiteral(".hg"),
        QStringLiteral(".bzr"),
        QStringLiteral(".idea"),
        QStringLiteral(".vscode"),
        QStringLiteral(".cache"),
        QStringLiteral("node_modules"),
        QStringLiteral("bower_components"),
        QStringLiteral("build"),
        QStringLiteral("dist"),
        QStringLiteral("out"),
        QStringLiteral("target"),
        QStringLiteral("cmakefiles"),
        QStringLiteral("__pycache__"),
        QStringLiteral("venv"),
        QStringLiteral(".venv"),
        QStringLiteral(".tox"),
        QStringLiteral("coverage")
    };
    return kSkipped.contains(name.toLower());
}

/** 递归收集目录下的 Markdown 文件绝对路径，跳过隐藏文件/目录与无关目录。 */
void collectMarkdownFiles(const QString& dirPath, QStringList* out)
{
    const QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot
        | QDir::NoSymLinks | QDir::Readable;
    QDirIterator it(dirPath, filters, QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString name = info.fileName();
        if (name.startsWith(QLatin1Char('.')) || info.isHidden()) {
            continue;
        }
        if (info.isDir()) {
            if (isSkippedDirName(name)) {
                continue;
            }
            collectMarkdownFiles(info.absoluteFilePath(), out);
            continue;
        }
        if (!info.isFile()) {
            continue;
        }
        if (!isMarkdownFileName(name)) {
            continue;
        }
        out->append(QDir::cleanPath(info.absoluteFilePath()));
    }
}

/** 规范化为绝对、clean 路径；空输入返回空。 */
QString normalizedAbsPath(const QString& path)
{
    if (path.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

/** 规范化工作区根目录为绝对、clean 路径。 */
QString normalizedRootPath(const QString& rootDir)
{
    if (rootDir.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QDir(rootDir).absolutePath());
}

/** 去掉路径末尾的 Markdown 扩展名（大小写不敏感）。 */
QString stripMarkdownExtension(QString path)
{
    static const QStringList kExtensions = {
        QStringLiteral(".markdown"),
        QStringLiteral(".mdown"),
        QStringLiteral(".mkd"),
        QStringLiteral(".md")
    };
    for (int i = 0; i < kExtensions.size(); ++i) {
        const QString& ext = kExtensions.at(i);
        if (path.size() > ext.size() && path.endsWith(ext, Qt::CaseInsensitive)) {
            path.chop(ext.size());
            return path;
        }
    }
    return path;
}

/** 计算笔记相对根目录、去掉扩展名的路径；不在根目录下返回空。 */
QString relativePathNoExt(const QString& root, const QString& absPath)
{
    if (root.isEmpty()) {
        return QString();
    }
    QString rel = QDir(root).relativeFilePath(absPath);
    rel = QDir::fromNativeSeparators(rel);
    if (rel.isEmpty() || rel == QStringLiteral("..")
        || rel.startsWith(QStringLiteral("../")) || QDir::isAbsolutePath(rel)) {
        return QString();
    }
    return stripMarkdownExtension(rel);
}

/** 在 notes 中查找候选路径（含补全支持的 Markdown 扩展名）。 */
QString findNotePath(const WorkspaceSnapshot& snapshot, const QString& candidate)
{
    if (candidate.isEmpty()) {
        return QString();
    }
    const QString clean = QDir::cleanPath(candidate);
    if (snapshot.notes.contains(clean)) {
        return clean;
    }
    static const QStringList kExtensions = {
        QStringLiteral(".md"),
        QStringLiteral(".markdown"),
        QStringLiteral(".mdown"),
        QStringLiteral(".mkd")
    };
    for (int i = 0; i < kExtensions.size(); ++i) {
        const QString form = clean + kExtensions.at(i);
        if (snapshot.notes.contains(form)) {
            return form;
        }
    }
    return QString();
}

/** 多个同名候选时：优先与来源文件同目录，其次路径字典序最小。 */
QString pickPreferredPath(QStringList paths, const QString& fromPath)
{
    if (paths.isEmpty()) {
        return QString();
    }
    paths.sort();
    if (!fromPath.isEmpty()) {
        const QString fromDir = QDir::cleanPath(QFileInfo(fromPath).absolutePath());
        for (int i = 0; i < paths.size(); ++i) {
            if (QDir::cleanPath(QFileInfo(paths.at(i)).absolutePath()) == fromDir) {
                return paths.at(i);
            }
        }
    }
    return paths.first();
}

} // namespace

NoteMeta parseNoteContent(const QString& absPath, const QString& content, qint64 modifiedMs)
{
    NoteMeta meta;
    meta.path = absPath;
    meta.modifiedMs = modifiedMs;

    const Stats stats = computeStats(content);
    meta.wordCount = stats.words;
    meta.charCount = static_cast<int>(stats.chars);
    meta.lineCount = stats.lines;

    const QStringList lines = splitContentLines(content);

    QStringList tags;
    QSet<QString> seenTags;
    int bodyStart = 0;
    if (!lines.isEmpty() && lines.at(0).trimmed() == QStringLiteral("---")) {
        int close = -1;
        for (int i = 1; i < lines.size(); ++i) {
            if (lines.at(i).trimmed() == QStringLiteral("---")) {
                close = i;
                break;
            }
        }
        if (close > 0) {
            parseFrontMatterLines(lines, 1, close, &tags, &seenTags, &meta.frontMatter);
            bodyStart = close + 1;
        }
    }
    meta.tags = tags;

    QString title = meta.frontMatter.value(QStringLiteral("title")).trimmed();
    const QString bodyText = lines.mid(bodyStart).join(QLatin1Char('\n'));
    if (title.isEmpty()) {
        const QVector<Heading> headings = extractHeadings(bodyText);
        for (int i = 0; i < headings.size(); ++i) {
            if (headings.at(i).level == 1) {
                title = headings.at(i).text.trimmed();
                break;
            }
        }
    }
    if (title.isEmpty()) {
        title = QFileInfo(absPath).completeBaseName();
    }
    meta.title = title;

    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    CardBuilder card;
    for (int i = bodyStart; i < lines.size(); ++i) {
        const QString& line = lines.at(i);
        bool delimiter = false;
        const bool skipped = updateFenceState(line, &inFence, &fenceChar, &fenceLen, &delimiter);
        if (skipped) {
            if (card.state == CardBuilder::CollectingAnswer) {
                finalizeCard(&card, absPath, &meta.flashcards);
            } else {
                resetCard(&card);
            }
            continue;
        }

        scanWikiLinks(line, i, &meta);
        scanEmbeds(line, i, &meta.embeds);
        scanTags(line, &meta, &seenTags);

        BlockAnchor anchor;
        if (parseBlockAnchor(line, &anchor)) {
            anchor.line = i;
            meta.blocks.append(anchor);
        }
        scanBlockRefs(line, i, &meta);

        updateCardState(line, i, absPath, &card, &meta.flashcards);
    }
    if (card.state == CardBuilder::CollectingAnswer) {
        finalizeCard(&card, absPath, &meta.flashcards);
    }

    return meta;
}

WorkspaceIndex::WorkspaceIndex(const QString& rootDir)
{
    if (!rootDir.isEmpty()) {
        setRoot(rootDir);
    }
}

void WorkspaceIndex::setRoot(const QString& rootDir)
{
    m_root = normalizedRootPath(rootDir);
    rebuild();
}

QString WorkspaceIndex::root() const
{
    return m_root;
}

void WorkspaceIndex::clear()
{
    m_root.clear();
    m_snapshot = WorkspaceSnapshot();
    m_titleIndex.clear();
    m_stemIndex.clear();
    m_contentLines.clear();
}

void WorkspaceIndex::rebuild()
{
    m_snapshot = WorkspaceSnapshot();
    m_snapshot.root = m_root;
    m_titleIndex.clear();
    m_stemIndex.clear();
    m_contentLines.clear();

    if (m_root.isEmpty()) {
        return;
    }
    const QFileInfo rootInfo(m_root);
    if (!rootInfo.exists() || !rootInfo.isDir()) {
        return;
    }

    QStringList files;
    collectMarkdownFiles(m_root, &files);
    std::sort(files.begin(), files.end());

    for (int i = 0; i < files.size(); ++i) {
        const QString& path = files.at(i);
        const LoadResult loaded = loadTextFile(path);
        if (!loaded.ok || loaded.binary) {
            continue;
        }
        const qint64 modifiedMs = QFileInfo(path).lastModified().toMSecsSinceEpoch();
        const NoteMeta meta = parseNoteContent(path, loaded.data.text, modifiedMs);
        m_snapshot.notes.insert(path, meta);
        m_contentLines.insert(path, splitContentLines(loaded.data.text));
    }
    refreshDerived();
}

bool WorkspaceIndex::updateFile(const QString& absPath)
{
    const QString path = normalizedAbsPath(absPath);
    if (path.isEmpty()) {
        return false;
    }
    const LoadResult loaded = loadTextFile(path);
    if (!loaded.ok || loaded.binary) {
        if (m_snapshot.notes.remove(path) > 0) {
            m_contentLines.remove(path);
            refreshDerived();
        }
        return false;
    }
    const qint64 modifiedMs = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    const NoteMeta meta = parseNoteContent(path, loaded.data.text, modifiedMs);
    m_snapshot.notes.insert(path, meta);
    m_contentLines.insert(path, splitContentLines(loaded.data.text));
    refreshDerived();
    return true;
}

bool WorkspaceIndex::removeFile(const QString& absPath)
{
    const QString path = normalizedAbsPath(absPath);
    if (path.isEmpty()) {
        return false;
    }
    if (m_snapshot.notes.remove(path) == 0) {
        return false;
    }
    m_contentLines.remove(path);
    refreshDerived();
    return true;
}

const WorkspaceSnapshot& WorkspaceIndex::snapshot() const
{
    return m_snapshot;
}

const NoteMeta* WorkspaceIndex::note(const QString& absPath) const
{
    const QString path = normalizedAbsPath(absPath);
    if (path.isEmpty()) {
        return nullptr;
    }
    const QMap<QString, NoteMeta>::const_iterator it = m_snapshot.notes.constFind(path);
    if (it == m_snapshot.notes.constEnd()) {
        return nullptr;
    }
    return &it.value();
}

QString WorkspaceIndex::resolveLinkTarget(const QString& target, const QString& fromPath) const
{
    QString text = target.trimmed();
    if (text.isEmpty()) {
        return QString();
    }
    text = stripMarkdownExtension(text);
    if (text.isEmpty()) {
        return QString();
    }

    // (1) 绝对路径 / 根相对 / 来源文件目录相对路径
    const bool noSlash = !text.contains(QLatin1Char('/'))
        && !text.contains(QLatin1Char('\\'));
    QStringList candidates;
    if (QDir::isAbsolutePath(text)) {
        candidates.append(QDir::cleanPath(text));
        if (!m_root.isEmpty()) {
            QString rel = text;
            while (rel.startsWith(QLatin1Char('/'))) {
                rel.remove(0, 1);
            }
            if (!rel.isEmpty()) {
                candidates.append(QDir::cleanPath(m_root + QLatin1Char('/') + rel));
            }
        }
    } else if (noSlash) {
        // 纯文件名：优先同目录，支持多篇同名时优先同目录
        if (!fromPath.isEmpty()) {
            const QString fromDir = QFileInfo(fromPath).absolutePath();
            candidates.append(QDir::cleanPath(fromDir + QLatin1Char('/') + text));
        }
        if (!m_root.isEmpty()) {
            candidates.append(QDir::cleanPath(m_root + QLatin1Char('/') + text));
        }
    } else {
        if (!m_root.isEmpty()) {
            candidates.append(QDir::cleanPath(m_root + QLatin1Char('/') + text));
        }
        if (!fromPath.isEmpty()) {
            const QString fromDir = QFileInfo(fromPath).absolutePath();
            candidates.append(QDir::cleanPath(fromDir + QLatin1Char('/') + text));
        }
    }
    for (int i = 0; i < candidates.size(); ++i) {
        const QString found = findNotePath(m_snapshot, candidates.at(i));
        if (!found.isEmpty()) {
            return found;
        }
    }

    const QString key = text.toLower();

    // (2) 文件名（去扩展名）/stem 小写 lookup；多篇同名时优先同目录
    if (noSlash) {
        const QStringList stems = m_stemIndex.value(key);
        if (!stems.isEmpty()) {
            return pickPreferredPath(stems, fromPath);
        }
    }

    // (2) title / 相对根路径（去扩展名）小写 lookup
    const QHash<QString, QString>::const_iterator tit = m_titleIndex.constFind(key);
    if (tit != m_titleIndex.constEnd() && m_snapshot.notes.contains(tit.value())) {
        return tit.value();
    }

    // (3) basename 兜底匹配
    if (noSlash) {
        QStringList matches;
        for (QMap<QString, NoteMeta>::const_iterator it = m_snapshot.notes.constBegin();
             it != m_snapshot.notes.constEnd(); ++it) {
            if (QFileInfo(it.key()).completeBaseName().compare(text, Qt::CaseInsensitive) == 0) {
                matches.append(it.key());
            }
        }
        if (!matches.isEmpty()) {
            return pickPreferredPath(matches, fromPath);
        }
    }
    return QString();
}

QVector<Backlink> WorkspaceIndex::backlinksFor(const QString& absPath) const
{
    const QString path = normalizedAbsPath(absPath);
    if (path.isEmpty()) {
        return QVector<Backlink>();
    }
    return m_snapshot.backlinks.value(path);
}

bool WorkspaceIndex::parseEmbedSyntax(const QString& text, EmbedRef* out)
{
    if (!out) {
        return false;
    }
    const QString trimmed = text.trimmed();
    if (trimmed.size() < 6) {
        return false;
    }

    if (trimmed.startsWith(QStringLiteral("![[")) && trimmed.endsWith(QStringLiteral("]]"))) {
        const QString inner = trimmed.mid(3, trimmed.size() - 5);
        if (inner.isEmpty() || inner.contains(QStringLiteral("]]"))
            || inner.contains(QLatin1Char('\n')) || inner.contains(QLatin1Char('\r'))) {
            return false;
        }
        QString left = inner;
        const int pipe = left.indexOf(QLatin1Char('|'));
        if (pipe >= 0) {
            left = left.left(pipe);
        }
        left = left.trimmed();
        if (left.isEmpty()) {
            return false;
        }
        EmbedRef ref;
        const int hash = left.indexOf(QLatin1Char('#'));
        if (hash >= 0) {
            ref.target = left.left(hash).trimmed();
            const QString anchor = left.mid(hash + 1).trimmed();
            if (anchor.isEmpty()) {
                return false;
            }
            if (anchor.startsWith(QLatin1Char('^'))) {
                const QString blockId = anchor.mid(1).trimmed();
                if (!isValidAnchorId(blockId)) {
                    return false;
                }
                ref.blockId = blockId;
            } else {
                ref.heading = anchor;
            }
        } else {
            ref.target = left;
        }
        if (ref.target.isEmpty() && ref.heading.isEmpty() && ref.blockId.isEmpty()) {
            return false;
        }
        ref.isBlockRef = false;
        ref.raw = trimmed;
        *out = ref;
        return true;
    }

    if (trimmed.startsWith(QStringLiteral("!((")) && trimmed.endsWith(QStringLiteral("))"))) {
        const QString inner = trimmed.mid(3, trimmed.size() - 5).trimmed();
        if (inner.isEmpty() || inner.contains(QLatin1Char('(')) || inner.contains(QLatin1Char(')'))
            || inner.contains(QLatin1Char('\n')) || inner.contains(QLatin1Char('\r'))) {
            return false;
        }
        EmbedRef ref;
        const int hash = inner.indexOf(QLatin1Char('#'));
        if (hash >= 0) {
            ref.target = inner.left(hash).trimmed();
            QString anchor = inner.mid(hash + 1).trimmed();
            if (!anchor.startsWith(QLatin1Char('^'))) {
                return false;
            }
            anchor = anchor.mid(1).trimmed();
            if (!isValidAnchorId(anchor)) {
                return false;
            }
            ref.blockId = anchor;
        } else {
            if (!isValidAnchorId(inner)) {
                return false;
            }
            ref.blockId = inner;
        }
        ref.isBlockRef = true;
        ref.raw = trimmed;
        *out = ref;
        return true;
    }
    return false;
}

EmbedResolveResult WorkspaceIndex::resolveEmbed(const EmbedRef& embed, const QString& fromPath) const
{
    EmbedResolveResult result;
    const auto fail = [&result](const QString& message) {
        result.ok = false;
        result.error = message;
        result.sourcePath.clear();
        result.content.clear();
        result.startLine = -1;
        result.endLine = -1;
        return result;
    };

    if (m_root.isEmpty()) {
        return fail(QStringLiteral("工作区根目录未设置"));
    }
    if (!QFileInfo(m_root).isDir()) {
        return fail(QStringLiteral("工作区根目录不存在：%1").arg(m_root));
    }

    const QString normFrom = normalizedAbsPath(fromPath);
    const QString targetText = embed.target.trimmed();
    const bool sameDocument = targetText.isEmpty()
        && (embed.isBlockRef || !embed.heading.trimmed().isEmpty()
            || !embed.blockId.trimmed().isEmpty());

    QString targetPath;
    if (sameDocument) {
        if (normFrom.isEmpty()) {
            return fail(QStringLiteral("自引用嵌入缺少来源文档路径"));
        }
        if (!isLexicallyInside(m_root, normFrom)) {
            return fail(QStringLiteral("来源文档不在工作区根目录内：%1").arg(fromPath));
        }
        targetPath = normFrom;
    } else {
        if (targetText.isEmpty()) {
            return fail(QStringLiteral("嵌入目标为空"));
        }
        targetPath = resolveLinkTarget(targetText, normFrom);
        if (targetPath.isEmpty()) {
            return fail(QStringLiteral("未找到嵌入目标：%1").arg(targetText));
        }
    }

    if (!isLexicallyInside(m_root, targetPath)) {
        return fail(QStringLiteral("嵌入目标越出工作区根目录：%1").arg(targetPath));
    }
    if (!isSafeWorkspaceFile(m_root, targetPath)) {
        return fail(QStringLiteral("嵌入目标不存在或越出工作区根目录：%1").arg(targetPath));
    }
    const NoteMeta* meta = note(targetPath);
    if (!meta || !m_contentLines.contains(meta->path)) {
        return fail(QStringLiteral("嵌入目标未建立索引：%1").arg(targetPath));
    }

    const QString indexedPath = meta->path;
    const QStringList lines = m_contentLines.value(indexedPath);
    const QString fullText = lines.join(QLatin1Char('\n'));
    const QString headingText = embed.heading.trimmed();
    const QString blockId = embed.blockId.trimmed();

    // 整篇嵌入
    if (headingText.isEmpty() && blockId.isEmpty()) {
        result.ok = true;
        result.error.clear();
        result.sourcePath = indexedPath;
        result.content = fullText;
        if (lines.isEmpty()) {
            result.startLine = -1;
            result.endLine = -1;
        } else {
            result.startLine = 0;
            result.endLine = lines.size() - 1;
        }
        return result;
    }

    QVector<Heading> headings;
    QSet<int> headingLines;
    const auto ensureHeadings = [&]() {
        if (headings.isEmpty() && headingLines.isEmpty()) {
            headings = extractHeadings(fullText);
            for (const Heading& heading : headings) {
                headingLines.insert(heading.line);
            }
        }
    };

    // 块 id 嵌入：定位段落到下一空行/标题边界，并移除 ^id 标记
    if (!blockId.isEmpty()) {
        if (!isValidAnchorId(blockId)) {
            return fail(QStringLiteral("块 id 不合法：%1").arg(blockId));
        }
        ensureHeadings();
        int anchorLine = -1;
        int anchorCaret = -1;
        // 记录所有围栏代码块行（含围栏行），作为块边界，避免相邻代码块并入段落
        QSet<int> fencedLines;
        bool inFence = false;
        QChar fenceChar;
        int fenceLen = 0;
        for (int i = 0; i < lines.size(); ++i) {
            bool delimiter = false;
            const bool fenced = updateFenceState(lines.at(i), &inFence, &fenceChar, &fenceLen,
                                                 &delimiter);
            if (fenced) {
                fencedLines.insert(i);
                continue;
            }
            BlockAnchor anchor;
            if (anchorLine < 0 && parseBlockAnchor(lines.at(i), &anchor) && anchor.id == blockId) {
                QString rightTrimmed = lines.at(i);
                while (!rightTrimmed.isEmpty()
                       && rightTrimmed.at(rightTrimmed.size() - 1).isSpace()) {
                    rightTrimmed.chop(1);
                }
                anchorLine = i;
                anchorCaret = rightTrimmed.lastIndexOf(QLatin1Char('^'));
            }
        }
        if (anchorLine < 0 || fencedLines.contains(anchorLine)) {
            return fail(QStringLiteral("未找到块：%1（%2）").arg(blockId).arg(indexedPath));
        }
        int start = anchorLine;
        while (start > 0 && !lines.at(start - 1).trimmed().isEmpty()
               && !headingLines.contains(start - 1) && !fencedLines.contains(start - 1)) {
            --start;
        }
        int end = anchorLine;
        while (end + 1 < lines.size() && !lines.at(end + 1).trimmed().isEmpty()
               && !headingLines.contains(end + 1) && !fencedLines.contains(end + 1)) {
            ++end;
        }
        QStringList fragmentLines = lines.mid(start, end - start + 1);
        if (anchorCaret >= 0 && anchorLine >= start && anchorLine - start < fragmentLines.size()) {
            QString left = fragmentLines.at(anchorLine - start).left(anchorCaret);
            while (!left.isEmpty() && left.at(left.size() - 1).isSpace()) {
                left.chop(1);
            }
            fragmentLines[anchorLine - start] = left;
        }
        while (!fragmentLines.isEmpty() && fragmentLines.last().trimmed().isEmpty()) {
            fragmentLines.removeLast();
        }
        result.ok = true;
        result.error.clear();
        result.sourcePath = indexedPath;
        result.content = fragmentLines.join(QLatin1Char('\n'));
        if (fragmentLines.isEmpty()) {
            result.startLine = -1;
            result.endLine = -1;
        } else {
            result.startLine = start;
            result.endLine = start + fragmentLines.size() - 1;
        }
        return result;
    }

    // 标题嵌入：标题行到下一同级/上级标题之前（去除末尾空行）
    ensureHeadings();
    int matchIndex = -1;
    for (int i = 0; i < headings.size(); ++i) {
        if (headings.at(i).text.trimmed().compare(headingText, Qt::CaseInsensitive) == 0) {
            matchIndex = i;
            break;
        }
    }
    if (matchIndex < 0) {
        return fail(QStringLiteral("未找到标题：%1（%2）").arg(headingText).arg(indexedPath));
    }
    const Heading& heading = headings.at(matchIndex);
    if (heading.line < 0 || heading.line >= lines.size()) {
        return fail(QStringLiteral("标题行号无效：%1").arg(headingText));
    }
    int endExclusive = lines.size();
    for (int i = matchIndex + 1; i < headings.size(); ++i) {
        if (headings.at(i).level <= heading.level) {
            endExclusive = headings.at(i).line;
            break;
        }
    }
    int endLine = endExclusive - 1;
    if (endLine >= lines.size()) {
        endLine = lines.size() - 1;
    }
    while (endLine > heading.line && lines.at(endLine).trimmed().isEmpty()) {
        --endLine;
    }
    if (endLine < heading.line) {
        return fail(QStringLiteral("标题片段范围无效：%1").arg(headingText));
    }
    result.ok = true;
    result.error.clear();
    result.sourcePath = indexedPath;
    result.startLine = heading.line;
    result.endLine = endLine;
    result.content = lines.mid(heading.line, endLine - heading.line + 1).join(QLatin1Char('\n'));
    return result;
}

EmbedResolveResult WorkspaceIndex::resolveEmbedExpanded(const EmbedRef& embed,
                                                       const QString& fromPath,
                                                       int maxDepth) const
{
    if (maxDepth < 1) {
        EmbedResolveResult result;
        result.error = QStringLiteral("最大嵌入深度必须大于 0");
        return result;
    }
    QSet<QString> activeFragments;
    return expandEmbed(embed, fromPath, 1, maxDepth, activeFragments);
}

EmbedResolveResult WorkspaceIndex::expandEmbed(const EmbedRef& embed, const QString& fromPath,
                                               int depth, int maxDepth,
                                               QSet<QString>& activeFragments) const
{
    EmbedResolveResult single = resolveEmbed(embed, fromPath);
    if (!single.ok) {
        return single;
    }
    const QString key = single.sourcePath + QChar(0x1f) + fragmentKeyOf(embed);
    if (activeFragments.contains(key)) {
        single.ok = false;
        single.error = QStringLiteral("检测到循环嵌入：%1").arg(embed.raw);
        single.content.clear();
        return single;
    }

    const NoteMeta fragmentMeta = parseNoteContent(single.sourcePath, single.content, 0);
    const QVector<EmbedRef> nested = fragmentMeta.embeds;
    if (nested.isEmpty()) {
        return single;
    }
    if (depth >= maxDepth) {
        single.ok = false;
        single.error = QStringLiteral("嵌入嵌套超过最大深度（%1）").arg(maxDepth);
        single.content.clear();
        return single;
    }

    activeFragments.insert(key);
    QStringList lines = single.content.split(QLatin1Char('\n'));
    QVector<int> order;
    order.reserve(nested.size());
    for (int i = 0; i < nested.size(); ++i) {
        order.append(i);
    }
    // 从后往前替换，避免同一行前面列偏移变化
    std::sort(order.begin(), order.end(), [&nested](int a, int b) {
        if (nested.at(a).line != nested.at(b).line) {
            return nested.at(a).line > nested.at(b).line;
        }
        return nested.at(a).column > nested.at(b).column;
    });
    for (int idx : order) {
        const EmbedRef& childRef = nested.at(idx);
        const EmbedResolveResult child = expandEmbed(childRef, single.sourcePath, depth + 1,
                                                     maxDepth, activeFragments);
        if (!child.ok) {
            activeFragments.remove(key);
            return child;
        }
        if (childRef.line >= 0 && childRef.line < lines.size()) {
            QString& line = lines[childRef.line];
            if (childRef.column >= 0 && childRef.column + childRef.raw.size() <= line.size()) {
                line.replace(childRef.column, childRef.raw.size(), child.content);
            }
        }
    }
    activeFragments.remove(key);
    single.content = lines.join(QLatin1Char('\n'));
    return single;
}

void WorkspaceIndex::refreshDerived()
{
    m_titleIndex.clear();
    m_stemIndex.clear();
    m_snapshot.backlinks.clear();
    m_snapshot.unresolvedTargets.clear();
    m_snapshot.allFlashcards.clear();

    // 先构建名称索引；QMap 遍历本身按绝对路径升序，保证冲突时保留稳定排序后的第一个
    for (QMap<QString, NoteMeta>::const_iterator it = m_snapshot.notes.constBegin();
         it != m_snapshot.notes.constEnd(); ++it) {
        const QString& path = it.key();
        const NoteMeta& meta = it.value();

        const QString stem = QFileInfo(path).completeBaseName();
        const QString stemKey = stem.toLower();
        if (!stemKey.isEmpty()) {
            m_stemIndex[stemKey].append(path);
            if (!m_titleIndex.contains(stemKey)) {
                m_titleIndex.insert(stemKey, path);
            }
        }
        const QString titleKey = meta.title.trimmed().toLower();
        if (!titleKey.isEmpty() && !m_titleIndex.contains(titleKey)) {
            m_titleIndex.insert(titleKey, path);
        }
        const QString relKey = relativePathNoExt(m_root, path).toLower();
        if (!relKey.isEmpty() && !m_titleIndex.contains(relKey)) {
            m_titleIndex.insert(relKey, path);
        }
    }

    // 再基于完整索引解析链接，生成反向链接、未解析目标与闪卡汇总
    QSet<QString> unresolvedSet;
    for (QMap<QString, NoteMeta>::const_iterator it = m_snapshot.notes.constBegin();
         it != m_snapshot.notes.constEnd(); ++it) {
        const QString& path = it.key();
        const NoteMeta& meta = it.value();
        const QStringList lines = m_contentLines.value(path);

        for (int i = 0; i < meta.links.size(); ++i) {
            const WikiLink& link = meta.links.at(i);
            const QString targetPath = resolveLinkTarget(link.target, path);
            if (targetPath.isEmpty()) {
                unresolvedSet.insert(link.target);
                continue;
            }
            Backlink backlink;
            backlink.fromPath = path;
            backlink.line = link.line;
            QString context;
            if (link.line >= 0 && link.line < lines.size()) {
                context = lines.at(link.line).trimmed();
            }
            backlink.context = truncateChars(context, kBacklinkContextChars);
            backlink.raw = link.raw;
            m_snapshot.backlinks[targetPath].append(backlink);
        }
        for (int i = 0; i < meta.flashcards.size(); ++i) {
            m_snapshot.allFlashcards.append(meta.flashcards.at(i));
        }
    }

    QStringList unresolved;
    const QList<QString> unresolvedValues = unresolvedSet.values();
    for (int i = 0; i < unresolvedValues.size(); ++i) {
        unresolved.append(unresolvedValues.at(i));
    }
    unresolved.sort();
    m_snapshot.unresolvedTargets = unresolved;

    std::stable_sort(m_snapshot.allFlashcards.begin(), m_snapshot.allFlashcards.end(),
                     [](const FlashcardSource& a, const FlashcardSource& b) {
                         if (a.filePath != b.filePath) {
                             return a.filePath < b.filePath;
                         }
                         if (a.line != b.line) {
                             return a.line < b.line;
                         }
                         return false;
                     });
}

} // namespace qingmo
