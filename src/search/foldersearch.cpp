// QingMo - 文件夹内容搜索实现
#include "search/foldersearch.h"

#include "core/textfile.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <limits>

namespace qingmo {

namespace {

/** 命中行显示的字符上限。 */
constexpr int kMaxLineTextChars = 240;

/** 判断文件后缀是否为支持的 Markdown / 文本文档。 */
bool isSupportedDocument(const QString& fileName)
{
    static const QStringList kExtensions = {
        QStringLiteral("md"),
        QStringLiteral("markdown"),
        QStringLiteral("mdown"),
        QStringLiteral("mkd"),
        QStringLiteral("txt")
    };
    const int dot = fileName.lastIndexOf(QLatin1Char('.'));
    if (dot < 0 || dot == fileName.size() - 1) {
        return false;
    }
    return kExtensions.contains(fileName.mid(dot + 1).toLower());
}

/** 判断目录名是否属于明显无关、应整体跳过的目录。 */
bool isSkippedDirectory(const QString& name)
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

/** 构建搜索正则；非法正则时写入中文错误并返回 false。 */
bool buildSearchRegex(const QString& query, const SearchOptions& options,
                      QRegularExpression* regex, QString* error)
{
    QRegularExpression::PatternOptions patternOptions =
        QRegularExpression::UseUnicodePropertiesOption;
    if (!options.caseSensitive) {
        patternOptions |= QRegularExpression::CaseInsensitiveOption;
    }

    QString pattern;
    if (options.useRegex) {
        // 先校验用户输入的正则，避免包装后的报错难以理解
        const QRegularExpression probe(query, patternOptions);
        if (!probe.isValid()) {
            *error = QStringLiteral("正则表达式无效：%1").arg(probe.errorString());
            return false;
        }
        pattern = options.wholeWord
            ? QStringLiteral("(?<!\\w)(?:%1)(?!\\w)").arg(query)
            : query;
    } else {
        const QString escaped = QRegularExpression::escape(query);
        pattern = options.wholeWord
            ? QStringLiteral("(?<!\\w)%1(?!\\w)").arg(escaped)
            : escaped;
    }

    const QRegularExpression compiled(pattern, patternOptions);
    if (!compiled.isValid()) {
        *error = QStringLiteral("正则表达式无效：%1").arg(compiled.errorString());
        return false;
    }
    *regex = compiled;
    return true;
}

/** 将命中行原文去掉首尾空白并截断到约 240 字符。 */
QString makeLineText(const QString& line)
{
    QString text = line.trimmed();
    if (text.size() > kMaxLineTextChars) {
        text.truncate(kMaxLineTextChars - 1);
        text.append(QChar(0x2026));
    }
    return text;
}

/** 去掉文件开头 UTF-8 BOM 并把 CRLF/CR 归一化为 LF。 */
QString normalizeContent(const QString& content)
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

/** 去除成对首尾引号并裁剪空白。 */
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

/** 标签合法字符：Unicode 字母数字、下划线、连字符（与 WorkspaceIndex 一致）。 */
bool isTagChar(QChar ch)
{
    return ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-');
}

/** 标签去重合并：大小写不敏感，保留首次出现写法，去掉前导 #。 */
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
    if (seen && seen->contains(key)) {
        return;
    }
    if (seen) {
        seen->insert(key);
    }
    tags->append(tag);
}

/** 解析 frontmatter 行区间中的 tags 字段（支持标量、内联数组、逗号分隔与块列表）。 */
void parseFrontMatterTags(const QStringList& lines, int startLine, int endLine,
                          QStringList* tags, QSet<QString>* seenTags)
{
    QString pendingKey;
    QStringList pendingItems;

    const auto flushPending = [&]() {
        if (pendingKey.isEmpty()) {
            return;
        }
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
            if (key == QStringLiteral("tags")) {
                for (int i = 0; i < listItems.size(); ++i) {
                    addUniqueTag(tags, seenTags, listItems.at(i));
                }
            }
        } else if (key == QStringLiteral("tags")) {
            addUniqueTag(tags, seenTags, stripQuotes(valueRaw));
        }
    }
    flushPending();
}

/** 更新围栏代码块状态；当前行属于代码块（含围栏界定行）时返回 true。 */
bool updateFenceState(const QString& line, bool* inFence, QChar* fenceChar, int* fenceLen)
{
    bool delimiter = false;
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
                    delimiter = true;
                } else if (first == *fenceChar && run >= *fenceLen
                           && line.mid(indent + run).trimmed().isEmpty()) {
                    *inFence = false;
                    delimiter = true;
                }
            }
        }
    }
    return *inFence || delimiter;
}

/** 扫描单行中的 #tag（# 位于行首或空白之后）。 */
void scanInlineTags(const QString& line, QStringList* tags, QSet<QString>* seenTags)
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
            addUniqueTag(tags, seenTags, line.mid(i + 1, j - i - 1));
            i = j - 1;
        }
    }
}

/** 过滤并规范化请求标签：去空白、去 #、去空、大小写不敏感去重。 */
QStringList normalizeRequestedTags(const QStringList& rawTags)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString& raw : rawTags) {
        addUniqueTag(&result, &seen, raw);
    }
    return result;
}

/** 判断文档标签集合是否满足请求的标签过滤条件。 */
bool documentMatchesTags(const QStringList& docTags, const QStringList& requested,
                         TagFilterMode mode)
{
    if (requested.isEmpty()) {
        return true;
    }
    if (docTags.isEmpty()) {
        return false;
    }
    QSet<QString> have;
    for (const QString& tag : docTags) {
        have.insert(tag.toLower());
    }
    if (mode == TagFilterMode::Or) {
        for (const QString& tag : requested) {
            if (have.contains(tag.toLower())) {
                return true;
            }
        }
        return false;
    }
    for (const QString& tag : requested) {
        if (!have.contains(tag.toLower())) {
            return false;
        }
    }
    return true;
}

/** 查找正文首个非空行的行号（1 起始）与去空白截断文本；跳过 frontmatter，空文件退化到第 1 行。 */
void findFirstVisibleLine(const QString& text, int* lineNumber, QString* lineText)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    int start = 0;
    if (!lines.isEmpty() && lines.at(0).trimmed() == QStringLiteral("---")) {
        for (int i = 1; i < lines.size(); ++i) {
            if (lines.at(i).trimmed() == QStringLiteral("---")) {
                start = i + 1;
                break;
            }
        }
    }
    for (int i = start; i < lines.size(); ++i) {
        if (!lines.at(i).trimmed().isEmpty()) {
            *lineNumber = i + 1;
            *lineText = makeLineText(lines.at(i));
            return;
        }
    }
    *lineNumber = 1;
    *lineText = QString();
}

/** 递归收集候选文本文件；被取消时返回 false。 */
bool collectCandidateFiles(const QString& dirPath, const QString& rootAbs,
                           const SearchOptions& options,
                           const std::shared_ptr<std::atomic_bool>& cancelled,
                           int* visitedCount, QStringList* outFiles)
{
    const QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot
        | QDir::NoSymLinks | QDir::Readable;
    QDirIterator it(dirPath, filters, QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        it.next();
        if (cancelled && cancelled->load()) {
            return false;
        }
        const QFileInfo info = it.fileInfo();
        if (info.isSymLink()) {
            continue;
        }
        const QString name = info.fileName();
        if (name.startsWith(QLatin1Char('.')) || info.isHidden()) {
            continue;
        }
        if (info.isDir()) {
            if (isSkippedDirectory(name)) {
                continue;
            }
            if (!collectCandidateFiles(info.absoluteFilePath(), rootAbs, options,
                                       cancelled, visitedCount, outFiles)) {
                return false;
            }
            continue;
        }
        if (!info.isFile()) {
            continue;
        }
        ++(*visitedCount);
        if ((*visitedCount % 50) == 0 && cancelled && cancelled->load()) {
            return false;
        }
        if (!isSupportedDocument(name)) {
            continue;
        }
        const qint64 size = info.size();
        if (size <= 0 || size > static_cast<qint64>(options.maxFileBytes)) {
            continue;
        }
        const QString absPath = QDir::cleanPath(info.absoluteFilePath());
        if (!absPath.startsWith(rootAbs)) {
            continue;
        }
        outFiles->append(absPath);
    }
    return true;
}

} // namespace

QStringList extractDocumentTags(const QString& content)
{
    const QString text = normalizeContent(content);
    const QStringList lines = text.split(QLatin1Char('\n'));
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
            parseFrontMatterTags(lines, 1, close, &tags, &seenTags);
            bodyStart = close + 1;
        }
    }

    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    for (int i = bodyStart; i < lines.size(); ++i) {
        const QString& line = lines.at(i);
        if (updateFenceState(line, &inFence, &fenceChar, &fenceLen)) {
            continue;
        }
        scanInlineTags(line, &tags, &seenTags);
    }
    return tags;
}

ParsedSearchInput parseSearchInput(const QString& input, TagFilterMode defaultMode)
{
    ParsedSearchInput result;
    result.tagMode = defaultMode;
    QSet<QString> seen;
    QString remaining;
    remaining.reserve(input.size());

    const int n = input.size();
    int i = 0;
    while (i < n) {
        const QChar ch = input.at(i);
        const bool atTokenStart = (i == 0) || input.at(i - 1).isSpace();
        if (atTokenStart && i + 4 <= n
            && input.mid(i, 4).compare(QStringLiteral("tag:"), Qt::CaseInsensitive) == 0) {
            int j = i + 4;
            QString value;
            bool valid = false;
            if (j < n && input.at(j) == QLatin1Char('"')) {
                const int close = input.indexOf(QLatin1Char('"'), j + 1);
                if (close > j) {
                    value = input.mid(j + 1, close - j - 1);
                    j = close + 1;
                    valid = true;
                }
            } else {
                while (j < n && !input.at(j).isSpace()) {
                    ++j;
                }
                value = input.mid(i + 4, j - (i + 4));
                valid = true;
            }
            if (valid && !value.trimmed().isEmpty()) {
                const QStringList parts = value.split(QLatin1Char(','));
                const bool anyTag = !value.trimmed().isEmpty();
                for (const QString& part : parts) {
                    addUniqueTag(&result.tags, &seen, part);
                }
                if (anyTag) {
                    i = j;
                    // 吞掉紧随标签后的一个空白，避免正文前多出空格
                    if (i < n && input.at(i).isSpace()) {
                        ++i;
                    }
                    continue;
                }
            }
        }
        remaining.append(ch);
        ++i;
    }

    if (result.tags.isEmpty()) {
        result.textQuery = input;
    } else {
        result.textQuery = remaining.trimmed();
    }
    return result;
}

QVector<SearchMatchRange> findMatchRanges(const QString& line, const QString& query,
                                          const SearchOptions& options)
{
    QVector<SearchMatchRange> ranges;
    if (line.isEmpty() || query.isEmpty()) {
        return ranges;
    }
    QRegularExpression regex;
    QString error;
    if (!buildSearchRegex(query, options, &regex, &error)) {
        return ranges;
    }
    int offset = 0;
    while (offset <= line.size()) {
        const QRegularExpressionMatch match = regex.match(line, offset);
        if (!match.hasMatch()) {
            break;
        }
        const int start = match.capturedStart();
        const int end = match.capturedEnd();
        if (end <= start) {
            if (start >= line.size()) {
                break;
            }
            offset = start + 1;
            continue;
        }
        SearchMatchRange range;
        range.start = start;
        range.length = end - start;
        ranges.append(range);
        offset = end;
    }
    return ranges;
}

SearchResult searchInFolder(const QString& rootDir, const QString& query,
                            const SearchOptions& options,
                            const std::shared_ptr<std::atomic_bool>& cancelled)
{
    SearchResult result;
    const QStringList requestedTags = normalizeRequestedTags(options.tags);
    if (query.isEmpty() && requestedTags.isEmpty()) {
        result.error = QStringLiteral("请输入搜索内容");
        return result;
    }

    if (rootDir.isEmpty()) {
        result.error = QStringLiteral("搜索目录不存在");
        return result;
    }
    const QString rootAbs = QDir::cleanPath(QFileInfo(rootDir).absoluteFilePath());
    const QFileInfo rootInfo(rootAbs);
    if (!rootInfo.exists() || !rootInfo.isDir()) {
        result.error = QStringLiteral("搜索目录不存在：%1").arg(rootDir);
        return result;
    }

    QRegularExpression regex;
    QString regexError;
    if (!query.isEmpty() && !buildSearchRegex(query, options, &regex, &regexError)) {
        result.error = regexError;
        return result;
    }

    if (cancelled && cancelled->load()) {
        return result;
    }

    QStringList files;
    int visited = 0;
    if (!collectCandidateFiles(rootAbs, rootAbs, options, cancelled, &visited, &files)) {
        return result;
    }
    // 文件路径字典序保证结果顺序稳定
    std::sort(files.begin(), files.end(), [](const QString& left, const QString& right) {
        return left < right;
    });

    const int limit = options.maxResults > 0
        ? options.maxResults
        : std::numeric_limits<int>::max();

    int processed = 0;
    for (const QString& filePath : files) {
        if (cancelled && cancelled->load()) {
            return result;
        }
        ++processed;
        if ((processed % 50) == 0 && cancelled && cancelled->load()) {
            return result;
        }

        const LoadResult loaded = loadTextFile(filePath);
        if (!loaded.ok || loaded.binary) {
            continue;
        }
        ++result.filesScanned;

        if (!requestedTags.isEmpty()) {
            const QStringList docTags = extractDocumentTags(loaded.data.text);
            if (!documentMatchesTags(docTags, requestedTags, options.tagMode)) {
                continue;
            }
        }

        // 仅标签搜索：每个匹配文件产生一条摘要命中
        if (query.isEmpty()) {
            SearchHit hit;
            hit.filePath = filePath;
            findFirstVisibleLine(loaded.data.text, &hit.line, &hit.lineText);
            hit.column = 1;
            result.hits.append(hit);
            if (result.hits.size() >= limit) {
                result.truncated = true;
                return result;
            }
            continue;
        }

        const QStringList lines = loaded.data.text.split(QLatin1Char('\n'));
        for (int lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            if ((lineIndex % 1024) == 0 && cancelled && cancelled->load()) {
                return result;
            }
            const QString& line = lines.at(lineIndex);
            if (line.isEmpty()) {
                continue;
            }

            int offset = 0;
            while (offset <= line.size()) {
                const QRegularExpressionMatch match = regex.match(line, offset);
                if (!match.hasMatch()) {
                    break;
                }
                const int matchStart = match.capturedStart();
                const int matchEnd = match.capturedEnd();
                // 跳过零长度匹配，避免死循环与无意义命中
                if (matchEnd <= matchStart) {
                    if (matchStart >= line.size()) {
                        break;
                    }
                    offset = matchStart + 1;
                    continue;
                }

                SearchHit hit;
                hit.filePath = filePath;
                hit.line = lineIndex + 1;
                hit.column = matchStart + 1;
                hit.lineText = makeLineText(line);
                result.hits.append(hit);

                if (result.hits.size() >= limit) {
                    result.truncated = true;
                    return result;
                }
                offset = matchEnd;
            }
        }
    }

    return result;
}

} // namespace qingmo
