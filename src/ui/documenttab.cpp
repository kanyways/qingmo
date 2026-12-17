// QingMo - 单个文档标签页实现
#include "ui/documenttab.h"

#include "core/appearancesettings.h"
#include "core/draftstore.h"
#include "core/markdownrenderer.h"
#include "diagram/mermaidrenderer.h"
#include "editor/codeeditor.h"
#include "editor/findreplacebar.h"
#include "editor/markdownhighlighter.h"
#include "knowledge/workspaceindex.h"
#include "rendering/highfidelityhtmlrenderer.h"
#include "rendering/mathrenderer.h"
#include "services/filewatchservice.h"
#include "themehtml.h"
#include "ui/highfidelitypreviewwidget.h"
#include "ui/imageviewer.h"
#include "ui/irblockeditor.h"
#include "ui/loadingoverlay.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QHideEvent>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTextList>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedLayout>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QUrl>
#include <QTextFrame>
#include <QTextFrameFormat>
#include <QTextList>
#include <QTextLayout>
#include <QTextTable>
#include <QTextTableCellFormat>
#include <QTextTableFormat>
#include <QUuid>
#include <QVBoxLayout>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>

namespace qingmo {

namespace {

/** 剥离开头引用块（>）与列表标记前缀，供代码块检测识别容器内的围栏/缩进代码。 */
QString stripMarkdownContainerPrefixes(const QString& rawLine)
{
    QString line = rawLine;
    for (int guard = 0; guard < 8; ++guard) {
        int i = 0;
        while (i < line.size() && line.at(i) == QLatin1Char(' ')) {
            ++i;
        }
        if (i < line.size() && line.at(i) == QLatin1Char('>')) {
            line = line.mid(i + 1);
            if (line.startsWith(QLatin1Char(' '))) {
                line.remove(0, 1);
            }
            continue;
        }
        if (i <= 3 && i < line.size()) {
            int markerEnd = -1;
            if (line.at(i) == QLatin1Char('-') || line.at(i) == QLatin1Char('+')
                || line.at(i) == QLatin1Char('*')) {
                markerEnd = i + 1;
            } else if (line.at(i).isDigit()) {
                int d = i;
                while (d < line.size() && line.at(d).isDigit()) {
                    ++d;
                }
                if (d < line.size() && (line.at(d) == QLatin1Char('.') || line.at(d) == QLatin1Char(')'))) {
                    markerEnd = d + 1;
                }
            }
            if (markerEnd > 0 && markerEnd < line.size()
                && (line.at(markerEnd) == QLatin1Char(' ') || line.at(markerEnd) == QLatin1Char('\t'))) {
                int contentStart = markerEnd;
                while (contentStart < line.size()
                       && (line.at(contentStart) == QLatin1Char(' ') || line.at(contentStart) == QLatin1Char('\t'))) {
                    ++contentStart;
                }
                line = line.mid(contentStart);
                continue;
            }
        }
        break;
    }
    return line;
}

/**
 * 高保真自动判定：移除围栏代码块、缩进代码块与行内代码，避免文档中作为示例展示的 HTML/CSS 误触发切换。
 * 保留换行结构供后续正则匹配。
 */
QString stripMarkdownCodeForDetection(const QString& markdown)
{
    QString out;
    out.reserve(markdown.size());
    bool inFence = false;
    QChar fenceChar;
    int fenceTicks = 0;
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    for (const QString& rawLine : lines) {
        const QString line = stripMarkdownContainerPrefixes(rawLine);
        const QString trimmed = line.trimmed();
        if (!inFence) {
            int ticks = 0;
            while (ticks < trimmed.size()
                   && (trimmed.at(ticks) == QLatin1Char('`') || trimmed.at(ticks) == QLatin1Char('~'))) {
                ++ticks;
            }
            if (ticks >= 3) {
                inFence = true;
                fenceChar = trimmed.at(0);
                fenceTicks = ticks;
                out += QLatin1Char('\n');
                continue;
            }
            if (line.startsWith(QStringLiteral("    ")) || line.startsWith(QLatin1Char('\t'))) {
                out += QLatin1Char('\n');
                continue;
            }
            // 去除行内代码 span 后再追加
            int pos = 0;
            bool inInline = false;
            QString cleaned;
            while (pos < line.size()) {
                if (line.at(pos) == QLatin1Char('`')) {
                    inInline = !inInline;
                    ++pos;
                    while (pos < line.size() && line.at(pos) == QLatin1Char('`')) {
                        ++pos;
                    }
                    continue;
                }
                if (!inInline) {
                    cleaned += line.at(pos);
                }
                ++pos;
            }
            out += cleaned;
            out += QLatin1Char('\n');
        } else {
            int count = 0;
            while (count < trimmed.size() && trimmed.at(count) == fenceChar) {
                ++count;
            }
            if (count >= fenceTicks && count == trimmed.size()) {
                inFence = false;
            }
            out += QLatin1Char('\n');
        }
    }
    return out;
}

/** 检测复杂 HTML 标签 / 内联样式属性 / 复杂 CSS 特性（用于自动切换高保真后端）。 */
bool containsComplexHtmlOrCss(const QString& markdown, const QString& extraCss)
{
    static const QRegularExpression complexTagRe(
        QStringLiteral("<\\s*(?:style|details|summary|div|span|section|figure|figcaption|dl|dt|dd|"
                       "kbd|mark|sub|sup|svg|canvas|article|header|footer|nav|aside|main|abbr|center)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression inlineAttrRe(
        QStringLiteral("<[A-Za-z][^>]*\\b(?:style|class)\\s*="), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression complexCssRe(
        QStringLiteral("(?:display\\s*:\\s*(?:inline-)?(?:flex|grid)\\b|"
                       "position\\s*:|border-radius\\s*:|box-shadow\\s*:|text-shadow\\s*:|"
                       "(?:linear|radial|conic)-gradient\\s*\\(|transform\\s*:|opacity\\s*:|"
                       "var\\s*\\(\\s*--|calc\\s*\\(|@media\\b|@keyframes\\b|@font-face\\b|"
                       "::?(?:before|after)\\b|:(?:hover|focus|active|nth-child|not)\\s*\\()"),
        QRegularExpression::CaseInsensitiveOption);
    const QString probe = stripMarkdownCodeForDetection(markdown);
    if (complexTagRe.match(probe).hasMatch() || inlineAttrRe.match(probe).hasMatch()) {
        return true;
    }
    return !extraCss.trimmed().isEmpty() && complexCssRe.match(extraCss).hasMatch();
}

/** 从 processDiagrams/processMath 的 QUrl 资源表构造渲染器内部嵌入图片映射（key 为完整 URL 文本）。 */
QHash<QString, QImage> embeddedImagesFromResources(const QHash<QUrl, QImage>& resources)
{
    QHash<QString, QImage> embedded;
    embedded.reserve(resources.size());
    for (auto it = resources.constBegin(); it != resources.constEnd(); ++it) {
        const QString key = it.key().toString();
        if (!key.isEmpty() && !it.value().isNull()) {
            embedded.insert(key, it.value());
        }
    }
    return embedded;
}
/** 高保真路径：把任务复选框锚点染成正文色并去掉下划线（Qt 主题结构转换跳过后补充）。 */
QString styleTaskAnchorsForHighFidelity(const QString& htmlIn, const Theme& theme)
{
    if (!htmlIn.contains(QStringLiteral("qingmo-task://"))) {
        return htmlIn;
    }
    static const QRegularExpression taskAnchorRe(
        QStringLiteral("<a href=\"(qingmo-task://[0-9]+)\" style=\"text-decoration:none;\">"));
    const QString taskColor = theme.previewText.isValid() ? theme.previewText.name()
                                                           : theme.accent.name();
    QString out;
    out.reserve(htmlIn.size() + 128);
    int last = 0;
    QRegularExpressionMatchIterator it = taskAnchorRe.globalMatch(htmlIn);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += htmlIn.mid(last, m.capturedStart() - last);
        out += QStringLiteral("<a href=\"%1\" style=\"text-decoration:none; color:%2;\">")
                   .arg(m.captured(1), taskColor);
        last = m.capturedEnd();
    }
    out += htmlIn.mid(last);
    return out;
}

/** 由主题 / 外观设置 / 宽度 / 嵌入图片构造高保真渲染选项。 */
HighFidelityRenderOptions buildHighFidelityOptions(const Theme& theme, const AppearanceSettings& appearance,
                                                   int fontPt, int pageMargin, const QString& baseDir,
                                                   int width, int viewportHeight, qreal scale,
                                                   const QHash<QString, QImage>& embedded,
                                                   const QString& extraCss)
{
    HighFidelityRenderOptions opt;
    opt.width = qBound(32, width, 20000);
    opt.viewportHeight = qMax(1, viewportHeight);
    opt.scale = qBound<qreal>(0.5, scale, 3.0);
    opt.dark = theme.dark;
    opt.background = theme.previewBg;
    opt.foreground = theme.previewText;
    opt.headingColor = theme.previewHeading;
    opt.mutedColor = theme.previewMuted;
    opt.linkColor = theme.effectiveLinkColor();
    opt.codeBackground = theme.previewCodeBg;
    opt.codeForeground = theme.mdCode.isValid() ? theme.mdCode
                                                 : (theme.previewCodeBlockText.isValid()
                                                        ? theme.previewCodeBlockText
                                                        : theme.previewText);
    opt.borderColor = theme.previewBorder;
    opt.accentColor = theme.accent;
    QString family;
    if (!appearance.fontFamily.trimmed().isEmpty()) {
        family = QStringLiteral("\"%1\"").arg(appearance.fontFamily.trimmed());
    } else {
        const QString body = themeBodyFontFamily(theme);
        if (!body.trimmed().isEmpty()) {
            family = QStringLiteral("\"%1\"").arg(body.trimmed());
        }
    }
    if (!family.isEmpty()) {
        opt.fontFamily = family
            + QStringLiteral(", \"Noto Sans CJK SC\", \"Noto Sans SC\", \"Source Han Sans SC\", "
                             "\"Microsoft YaHei\", \"PingFang SC\", \"WenQuanYi Micro Hei\", "
                             "\"DejaVu Sans\", sans-serif");
    }
    opt.fontSizePx = qBound(8, qRound(fontPt * 96.0 / 72.0), 200);
    opt.lineHeight = appearance.lineHeight > 0.0 ? appearance.lineHeight : 1.6;
    opt.baseDir = baseDir;
    opt.embeddedImages = embedded;
    opt.extraCss = extraCss;
    opt.maxHtmlChars = 4 * 1024 * 1024;
    opt.maxHeight = 16384;
    return opt;
}

/** 加载遮罩说明里的可读文件大小（B / KB / MB）。 */
QString formatLoadSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
    }
    return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
}

/** 快速判断文件是否可能落入大文档路径（避免为估算同步读取整个大文件）。 */
bool fileLikelyLargeDocument(const QString& path, qint64 fileSize)
{
    if (fileSize <= 0) {
        return false;
    }
    if (fileSize >= DocumentTab::kLargeFileLoadBytes) {
        return true;
    }
    if (fileSize < DocumentTab::kLargeDocLoadChars) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray sample = file.read(64 * 1024);
    if (sample.isEmpty()) {
        return false;
    }
    qint64 sampleChars = 0;
    if (sample.startsWith("\xFF\xFE") || sample.startsWith("\xFE\xFF")) {
        sampleChars = sample.size() / 2;
    } else {
        const int start = sample.startsWith("\xEF\xBB\xBF") ? 3 : 0;
        for (int i = start; i < sample.size(); ++i) {
            if ((static_cast<unsigned char>(sample.at(i)) & 0xC0) != 0x80) {
                ++sampleChars;
            }
        }
    }
    if (sampleChars <= 0) {
        return false;
    }
    const qint64 estimated = fileSize <= sample.size()
        ? sampleChars
        : static_cast<qint64>((static_cast<double>(sampleChars) / sample.size()) * fileSize);
    return estimated >= DocumentTab::kLargeDocLoadChars;
}

/** 可协作取消的文件读取与解码（分块读取并在块间检查取消令牌，保持与 loadTextFile 一致的错误语义）。 */
LoadResult loadTextFileCancellable(const QString& path, const std::shared_ptr<std::atomic_bool>& token)
{
    LoadResult result;
    if (token && token->load()) {
        result.error = QStringLiteral("已取消");
        return result;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("无法打开文件：%1").arg(file.errorString());
        return result;
    }
    QByteArray bytes;
    const qint64 total = file.size();
    if (total > 0 && total < std::numeric_limits<int>::max()) {
        bytes.reserve(static_cast<int>(total));
    }
    while (!file.atEnd()) {
        if (token && token->load()) {
            result.error = QStringLiteral("已取消");
            return result;
        }
        const QByteArray chunk = file.read(64 * 1024);
        if (chunk.isEmpty() && file.error() != QFileDevice::NoError) {
            result.error = QStringLiteral("读取失败：%1").arg(file.errorString());
            return result;
        }
        bytes.append(chunk);
    }
    if (file.error() != QFileDevice::NoError) {
        result.error = QStringLiteral("读取失败：%1").arg(file.errorString());
        return result;
    }
    if (token && token->load()) {
        result.error = QStringLiteral("已取消");
        return result;
    }
    return decodeText(bytes);
}

/** 异步装入源文档时启用时间片分片的字符阈值（更小文档直接同步装入足够快）。 */
constexpr int kChunkedInstallMinChars = 128 * 1024;
/** 分片装入每片的目标字符数（按 4ms 时间片让出事件循环）。 */
constexpr int kChunkedInstallChunkChars = 8 * 1024;
/** 预览准备 worker 的返回值（Markdown 解析 + 主题结构/图片净化，纯值传递）。 */
struct PreviewPrepResult {
    QString html;
    QSet<QString> allowedImagePaths;
};
/** 异步统计/大纲 worker 的返回值。 */
struct AsyncAnalysisResult {
    Stats stats;
    QVector<Heading> headings;
};

bool isVoidHtmlTag(const QString& name)
{
    static const QStringList kVoid = {
        QStringLiteral("area"), QStringLiteral("base"), QStringLiteral("br"), QStringLiteral("col"),
        QStringLiteral("embed"), QStringLiteral("hr"), QStringLiteral("img"), QStringLiteral("input"),
        QStringLiteral("link"), QStringLiteral("meta"), QStringLiteral("param"), QStringLiteral("source"),
        QStringLiteral("track"), QStringLiteral("wbr")
    };
    return kVoid.contains(name);
}

/**
 * 把 md4c 生成的 HTML 按顶层块边界切成若干片段，供 QTextCursor::insertHtml 分帧插入。
 * 只在标签嵌套深度回到 0 且累计长度达到 targetChars 时切分；无法安全切分时整段返回。
 */
QStringList splitHtmlTopLevel(const QString& html, int targetChars)
{
    QStringList chunks;
    const int n = html.size();
    if (n == 0) {
        return chunks;
    }

    int depth = 0;
    int lastCut = 0;
    int i = 0;
    while (i < n) {
        if (html.at(i) != QLatin1Char('<')) {
            ++i;
            continue;
        }
        if (html.midRef(i, 4) == QLatin1String("<!--")) {
            const int endComment = html.indexOf(QStringLiteral("-->"), i + 4);
            i = endComment < 0 ? n : endComment + 3;
            continue;
        }
        int j = i + 1;
        bool closing = false;
        if (j < n && html.at(j) == QLatin1Char('/')) {
            closing = true;
            ++j;
        }
        const int nameStart = j;
        while (j < n && (html.at(j).isLetterOrNumber() || html.at(j) == QLatin1Char('-'))) {
            ++j;
        }
        if (j == nameStart) {
            ++i;
            continue;
        }
        const QString name = html.mid(nameStart, j - nameStart).toLower();
        bool inQuote = false;
        QChar quoteChar;
        int k = j;
        for (; k < n; ++k) {
            const QChar c = html.at(k);
            if (inQuote) {
                if (c == quoteChar) {
                    inQuote = false;
                }
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                inQuote = true;
                quoteChar = c;
            } else if (c == QLatin1Char('>')) {
                break;
            }
        }
        if (k >= n) {
            break;
        }
        int back = k - 1;
        while (back >= j && html.at(back).isSpace()) {
            --back;
        }
        const bool selfClosing = back >= j && html.at(back) == QLatin1Char('/');
        if (closing) {
            if (depth > 0) {
                --depth;
            }
        } else if (!selfClosing && !isVoidHtmlTag(name)) {
            ++depth;
        }
        i = k + 1;
        if (depth == 0) {
            int end = i;
            if (end < n && html.at(end) == QLatin1Char('\n')) {
                ++end;
            }
            if (end - lastCut >= targetChars) {
                chunks.append(html.mid(lastCut, end - lastCut));
                lastCut = end;
            }
            i = end;
        }
    }
    if (lastCut < n) {
        chunks.append(html.mid(lastCut));
    }
    if (chunks.isEmpty()) {
        chunks.append(html);
    }
    return chunks;
}

/** 还原 md4c 转义后的 HTML 实体（用于 mermaid 源码）。 */
QString unescapeMermaidHtml(const QString& text)
{
    QString out = text;
    out.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    out.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&#x27;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    out.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    out.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return out;
}

/** 还原 HTML 属性值中的实体（用于 img src）。 */
QString unescapeHtmlAttribute(const QString& text)
{
    QString out = text;
    out.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    out.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&#x27;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    out.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    out.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return out;
}

/**
 * 把预览 HTML 中的本地 <img> 包成 qingmo-view://local/<编码后的 src> 链接，供阅读模式点击查看原图。
 * 跳过已在 <a> 内的图片、远程 http/https、data:、qingmo-diagram:// 等其他 scheme，
 * 并内联关闭链接下划线与着色，避免图片周围出现蓝色下划线/边框。
 */
QString wrapLocalImagesInHtml(const QString& html, const QString& textColor)
{
    if (!html.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
        return html;
    }
    static const QRegularExpression tokenRe(
        QStringLiteral("<a(?:\\s[^>]*)?>|</a\\s*>|<img(?:\\s[^>]*)?/?>"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression srcRe(
        QStringLiteral("\\bsrc\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression schemeRe(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*:"));
    QString out;
    out.reserve(html.size() + 256);
    int last = 0;
    int anchorDepth = 0;
    const QString linkStyle = QStringLiteral("text-decoration:none; color:") + textColor
        + QStringLiteral("; border:none;");
    QRegularExpressionMatchIterator it = tokenRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString token = m.captured(0);
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString lower = token.toLower();
        if (lower.startsWith(QLatin1String("</a"))) {
            if (anchorDepth > 0) {
                --anchorDepth;
            }
            out += token;
            continue;
        }
        if (lower.startsWith(QLatin1String("<a"))
            && !lower.endsWith(QLatin1String("/>"))) {
            ++anchorDepth;
            out += token;
            continue;
        }
        if (anchorDepth > 0) {
            out += token;
            continue;
        }
        const QRegularExpressionMatch sm = srcRe.match(token);
        if (!sm.hasMatch()) {
            out += token;
            continue;
        }
        const QString rawSrc = sm.capturedStart(1) >= 0 ? sm.captured(1) : sm.captured(2);
        const QString src = unescapeHtmlAttribute(rawSrc).trimmed();
        const QString lowerSrc = src.toLower();
        const bool windowsDrive = lowerSrc.size() >= 3 && lowerSrc.at(0).isLetter()
            && lowerSrc.at(1) == QLatin1Char(':')
            && (lowerSrc.at(2) == QLatin1Char('/') || lowerSrc.at(2) == QLatin1Char('\\'));
        const bool hasScheme = schemeRe.match(lowerSrc).hasMatch();
        const bool isFileScheme = lowerSrc.startsWith(QLatin1String("file:"));
        const bool skip = src.isEmpty()
            || lowerSrc.startsWith(QLatin1String("//"))
            || (hasScheme && !isFileScheme && !windowsDrive);
        if (skip) {
            out += token;
            continue;
        }
        const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(src));
        out += QStringLiteral("<a href=\"qingmo-view://local/") + encoded + QStringLiteral("\" style=\"")
            + linkStyle + QStringLiteral("\">") + token + QStringLiteral("</a>");
    }
    out += html.mid(last);
    return out;
}

/** 作用域布尔守卫：用于滚动条程序化赋值时抑制重入信号。 */
class BoolGuard
{
public:
    BoolGuard(bool& flag, bool value)
        : flag_(flag)
        , old_(flag)
    {
        flag_ = value;
    }
    ~BoolGuard() { flag_ = old_; }

    BoolGuard(const BoolGuard&) = delete;
    BoolGuard& operator=(const BoolGuard&) = delete;

private:
    bool& flag_;
    bool old_;
};

/** 预览图片安全上限：文件 20MB（与导出一致）、单边 16384px、总像素 64MP（与查看器一致）。 */
constexpr qint64 kPreviewMaxImageBytes = 20 * 1024 * 1024;
constexpr int kPreviewMaxImageEdge = 16384;
constexpr qint64 kPreviewMaxImagePixels = 64000000;
/** 预览图片解码缓存预算；超过预算或单图过大的图片不缓存，避免常驻大块内存。 */
constexpr qint64 kPreviewImageCacheBudget = 64 * 1024 * 1024;
/** 滚动同步标题锚点最多处理的编辑器块数；超过后仅按比例映射，避免超大文档整篇布局卡顿。 */
constexpr int kScrollSyncMaxAnchorBlocks = 12000;

/** 返回目录的规范路径；目录不存在时退回清理后的绝对路径。 */
QString canonicalDirectoryPath(const QString& dirPath)
{
    if (dirPath.isEmpty()) {
        return QString();
    }
    const QFileInfo info(dirPath);
    if (info.exists() && info.isDir()) {
        return info.canonicalFilePath();
    }
    return QDir::cleanPath(QFileInfo(dirPath).absoluteFilePath());
}

/** 判断 canonicalPath 是否严格位于 canonicalBase 目录内部（已解析 .. 与符号链接）。 */
bool isPathInsideDirectory(const QString& canonicalBase, const QString& canonicalPath)
{
    if (canonicalBase.isEmpty() || canonicalPath.isEmpty()) {
        return false;
    }
    const QString base = QDir::cleanPath(canonicalBase);
    const QString path = QDir::cleanPath(canonicalPath);
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    QString prefix = base;
    if (!prefix.endsWith(QLatin1Char('/'))) {
        prefix += QLatin1Char('/');
    }
    return path.size() > prefix.size() && path.startsWith(prefix, cs);
}

/** 允许作为预览图片的栅格扩展名（与导出一致；svg/svgz/html/js 等明确禁止）。 */
bool isAllowedRasterSuffix(const QString& path)
{
    static const QSet<QString> kSuffixes = {
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("webp")
    };
    return kSuffixes.contains(QFileInfo(path).suffix().toLower());
}

/** 允许 QImageReader 识别出的栅格格式。 */
bool isAllowedRasterFormat(const QString& format)
{
    static const QSet<QString> kFormats = {
        QStringLiteral("png"), QStringLiteral("jpeg"), QStringLiteral("jpg"),
        QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("webp")
    };
    return kFormats.contains(format.toLower());
}

QString normalizedImageFormat(QString format)
{
    format = format.toLower();
    if (format == QLatin1String("jpg")) {
        format = QStringLiteral("jpeg");
    }
    return format;
}

/** 预览图片尺寸/像素上限判断。 */
bool isWithinPreviewImageLimits(const QSize& size)
{
    if (!size.isValid() || size.isEmpty()) {
        return false;
    }
    if (size.width() > kPreviewMaxImageEdge || size.height() > kPreviewMaxImageEdge) {
        return false;
    }
    const qint64 pixels = static_cast<qint64>(size.width()) * size.height();
    return pixels > 0 && pixels <= kPreviewMaxImagePixels;
}

/** 仅允许文档目录内的相对本地路径（拒绝绝对路径、盘符、协议与协议相对地址）。 */
bool isRelativeLocalImagePath(const QString& decodedPath)
{
    if (decodedPath.isEmpty() || decodedPath.contains(QChar::Null)) {
        return false;
    }
    if (decodedPath.startsWith(QLatin1Char('/')) || decodedPath.startsWith(QLatin1Char('\\'))
        || decodedPath.startsWith(QStringLiteral("//"))) {
        return false;
    }
    if (QDir::isAbsolutePath(decodedPath)) {
        return false;
    }
    const int colon = decodedPath.indexOf(QLatin1Char(':'));
    if (colon >= 0) {
        const int slash = decodedPath.indexOf(QLatin1Char('/'));
        const int backslash = decodedPath.indexOf(QLatin1Char('\\'));
        int sep = slash;
        if (sep < 0) {
            sep = backslash;
        } else if (backslash >= 0 && backslash < sep) {
            sep = backslash;
        }
        if (sep < 0 || colon < sep) {
            return false;
        }
    }
    return true;
}

/**
 * 图片文件预检：存在性、栅格扩展名/格式、文件大小、QImageReader 头部尺寸与像素上限。
 * 只读取图片头，不分配解码像素内存，可用于快速拒绝解压炸弹/超大文件。
 */
bool precheckRasterImageFile(const QString& canonicalPath, QSize* sizeOut, QString* error)
{
    const QFileInfo info(canonicalPath);
    if (!info.exists() || !info.isFile()) {
        const QString name = info.fileName().isEmpty() ? canonicalPath : info.fileName();
        if (error) {
            *error = QStringLiteral("图片不存在：%1").arg(name);
        }
        return false;
    }
    if (!isAllowedRasterSuffix(canonicalPath)) {
        if (error) {
            *error = QStringLiteral("不支持的图片格式");
        }
        return false;
    }
    const qint64 fileBytes = info.size();
    if (fileBytes <= 0) {
        if (error) {
            *error = QStringLiteral("图片文件为空");
        }
        return false;
    }
    if (fileBytes > kPreviewMaxImageBytes) {
        if (error) {
            *error = QStringLiteral("图片超过 20MB 上限");
        }
        return false;
    }

    QImageReader reader(canonicalPath);
    reader.setAutoTransform(true);
    if (!reader.canRead()) {
        if (error) {
            *error = QStringLiteral("不支持的图片格式");
        }
        return false;
    }
    const QString format = normalizedImageFormat(reader.format());
    if (!isAllowedRasterFormat(format)) {
        if (error) {
            *error = QStringLiteral("不支持的图片格式");
        }
        return false;
    }
    const QSize size = reader.size();
    if (!size.isValid() || size.isEmpty()) {
        if (error) {
            *error = QStringLiteral("图片尺寸无效");
        }
        return false;
    }
    if (!isWithinPreviewImageLimits(size)) {
        if (error) {
            *error = QStringLiteral("图片超出大小或像素上限");
        }
        return false;
    }
    if (sizeOut) {
        *sizeOut = size;
    }
    return true;
}

/** 预检通过后解码栅格图片，并对实际解码尺寸再次校验。 */
bool loadRasterImageFile(const QString& canonicalPath, QImage* imageOut, QString* error)
{
    if (!precheckRasterImageFile(canonicalPath, nullptr, error)) {
        return false;
    }
    QImageReader reader(canonicalPath);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull()) {
        if (error) {
            *error = QStringLiteral("图片解码失败");
        }
        return false;
    }
    if (!isWithinPreviewImageLimits(image.size())) {
        if (error) {
            *error = QStringLiteral("图片超出大小或像素上限");
        }
        return false;
    }
    if (imageOut) {
        *imageOut = image;
    }
    return true;
}

/**
 * 解析并校验本地图片路径：解析符号链接后必须位于文档目录内，且为受支持的栅格文件。
 * requireRelative 为 true 时额外拒绝绝对路径与带协议地址（预览 HTML 图片使用）。
 */
bool resolvePreviewImagePath(const QString& decodedPath, const QString& baseDir, bool requireRelative,
                             QString* canonicalOut, QString* errorOut)
{
    if (decodedPath.isEmpty() || decodedPath.contains(QChar::Null)) {
        if (errorOut) {
            *errorOut = QStringLiteral("图片路径为空");
        }
        return false;
    }
    const QString baseCanonical = canonicalDirectoryPath(baseDir);
    if (baseCanonical.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("文档目录不可用");
        }
        return false;
    }
    if (requireRelative && !isRelativeLocalImagePath(decodedPath)) {
        if (errorOut) {
            *errorOut = QStringLiteral("仅允许文档目录内的相对图片");
        }
        return false;
    }

    QString candidate = decodedPath;
    if (!QDir::isAbsolutePath(candidate)) {
        candidate = QDir(baseDir).filePath(candidate);
    }
    candidate = QDir::cleanPath(candidate);
    const QFileInfo info(candidate);
    if (!info.exists() || !info.isFile()) {
        const QString name = info.fileName().isEmpty() ? candidate : info.fileName();
        if (errorOut) {
            *errorOut = QStringLiteral("图片不存在：%1").arg(name);
        }
        return false;
    }
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty() || !isPathInsideDirectory(baseCanonical, canonical)) {
        if (errorOut) {
            *errorOut = QStringLiteral("仅允许文档目录内的图片");
        }
        return false;
    }
    if (!isAllowedRasterSuffix(candidate) || !isAllowedRasterSuffix(canonical)) {
        if (errorOut) {
            *errorOut = QStringLiteral("不支持的图片格式");
        }
        return false;
    }
    if (canonicalOut) {
        *canonicalOut = canonical;
    }
    return true;
}

/** 是否带有 URL scheme（如 http:、data:、file:、C: 盘符）。 */
bool hasUrlScheme(const QString& src)
{
    static const QRegularExpression schemeRe(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*:"));
    return schemeRe.match(src).hasMatch();
}

/**
 * 预览 HTML 图片安全净化：
 * - 仅保留文档目录内的相对栅格图片（canonical 路径校验 + 头部预检通过），记录到 allowedPaths；
 * - 绝对路径、越界 ..、越界符号链接、远程 URL、data URI、svg 等一律替换为占位提示文本；
 * - 不做任何网络请求，也不在 HTML 阶段解码图片像素。
 */
QString sanitizePreviewImageTags(const QString& html, const QString& baseDir, const QString& mutedColor,
                                 QSet<QString>* allowedPaths)
{
    if (!html.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
        return html;
    }
    static const QRegularExpression imgRe(
        QStringLiteral("<img\\b(?:[^>\"']|\"[^\"]*\"|'[^']*')*>"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression srcRe(
        QStringLiteral("\\bsrc\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'=<>`]+))"),
        QRegularExpression::CaseInsensitiveOption);
    QString out;
    out.reserve(html.size() + 256);
    int last = 0;
    QRegularExpressionMatchIterator it = imgRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString token = m.captured(0);
        const QRegularExpressionMatch sm = srcRe.match(token);
        QString reason;
        QString canonical;
        if (!sm.hasMatch()) {
            reason = QStringLiteral("图片地址为空");
        } else {
            const QString rawSrc = sm.capturedStart(1) >= 0
                ? sm.captured(1)
                : (sm.capturedStart(2) >= 0 ? sm.captured(2) : sm.captured(3));
            const QString src = unescapeHtmlAttribute(rawSrc).trimmed();
            if (src.isEmpty()) {
                reason = QStringLiteral("图片地址为空");
            } else if (src.startsWith(QStringLiteral("//"))) {
                reason = QStringLiteral("不支持远程图片");
            } else if (hasUrlScheme(src)) {
                const QString scheme = src.left(src.indexOf(QLatin1Char(':'))).toLower();
                if (scheme == QLatin1String("qingmo-math")
                    || scheme == QLatin1String("qingmo-diagram")) {
                    // 预览内部资源（数学公式/图表）：由 DocumentTab 预先 addResource 注册，不走文件加载
                    out += token;
                    continue;
                } else if (scheme == QLatin1String("data")) {
                    reason = QStringLiteral("不支持 data URI 图片");
                } else if (scheme == QLatin1String("http") || scheme == QLatin1String("https")
                           || scheme == QLatin1String("ftp") || scheme == QLatin1String("ftps")) {
                    reason = QStringLiteral("不支持远程图片");
                } else {
                    reason = QStringLiteral("仅允许文档目录内的相对图片");
                }
            } else if (src.startsWith(QLatin1Char('/')) || src.startsWith(QLatin1Char('\\'))) {
                reason = QStringLiteral("仅允许文档目录内的相对图片");
            } else {
                const QString decoded = QUrl::fromPercentEncoding(src.toUtf8());
                if (resolvePreviewImagePath(decoded, baseDir, true, &canonical, &reason)) {
                    if (!precheckRasterImageFile(canonical, nullptr, &reason)) {
                        canonical.clear();
                    }
                }
            }
        }
        if (canonical.isEmpty()) {
            if (reason.isEmpty()) {
                reason = QStringLiteral("图片不可用");
            }
            out += QStringLiteral("<span style=\"color:%1;\">[图片已阻止：%2]</span>")
                       .arg(mutedColor, reason.toHtmlEscaped());
        } else {
            if (allowedPaths) {
                allowedPaths->insert(canonical);
            }
            out += token;
        }
    }
    out += html.mid(last);
    return out;
}

/**
 * 预览专用 QTextDocument：接管图片资源加载，执行与预览 HTML 净化一致的本地图片安全校验，
 * 仅加载已通过净化并登记在 allowedImagePaths 中的文档目录内栅格图片。
 * 远程 URL / data URI / 非图片资源一律拒绝（不发起网络、不读任意文件）；
 * 图表资源由 DocumentTab 通过 addResource 写入缓存，不经过本地文件加载。
 */
class PreviewDocument : public QTextDocument
{
public:
    PreviewDocument(const QString& baseDir, const QSet<QString>& allowedImagePaths,
                    QObject* parent = nullptr)
        : QTextDocument(parent)
        , baseDir_(baseDir)
        , allowedImagePaths_(allowedImagePaths)
    {
    }

    QVariant loadResource(int type, const QUrl& name) override
    {
        if (type != QTextDocument::ImageResource) {
            return QVariant();
        }
        QString path;
        if (name.isLocalFile()) {
            path = name.toLocalFile();
        } else if (name.scheme().isEmpty()) {
            path = name.path();
            if (!path.isEmpty() && !QDir::isAbsolutePath(path)) {
                path = QDir(baseDir_).filePath(path);
            }
        } else {
            return QVariant();
        }
        if (path.isEmpty() || path.contains(QChar::Null)) {
            return QVariant();
        }
        const QString baseCanonical = canonicalDirectoryPath(baseDir_);
        if (baseCanonical.isEmpty()) {
            return QVariant();
        }
        const QFileInfo info(QDir::cleanPath(path));
        if (!info.exists() || !info.isFile()) {
            return QVariant();
        }
        const QString canonical = info.canonicalFilePath();
        if (canonical.isEmpty() || !isPathInsideDirectory(baseCanonical, canonical)) {
            return QVariant();
        }
        if (!allowedImagePaths_.contains(canonical)) {
            return QVariant();
        }
        const auto cached = cache_.constFind(canonical);
        if (cached != cache_.constEnd()) {
            return cached.value();
        }
        QImage image;
        QString error;
        if (!loadRasterImageFile(canonical, &image, &error) || image.isNull()) {
            return QVariant();
        }
        const qint64 bytes = static_cast<qint64>(image.bytesPerLine()) * image.height();
        if (bytes > 0 && bytes <= kPreviewImageCacheBudget) {
            if (cacheBytes_ + bytes > kPreviewImageCacheBudget) {
                cache_.clear();
                cacheBytes_ = 0;
            }
            if (cache_.size() < 64) {
                cache_.insert(canonical, image);
                cacheBytes_ += bytes;
            }
        }
        return image;
    }

private:
    QString baseDir_;
    QSet<QString> allowedImagePaths_;
    QHash<QString, QImage> cache_;
    qint64 cacheBytes_ = 0;
};

/** 标题文本规范化（仅保留字母/数字并小写），用于源码标题与预览标题匹配。 */
QString normalizeHeadingText(const QString& src)
{
    QString out;
    out.reserve(src.size());
    for (const QChar c : src) {
        if (c.isLetterOrNumber()) {
            out.append(c.toLower());
        }
    }
    return out;
}

/** 预览标题文本是否与规范化后的源码标题匹配（兼容主题自动编号前缀等）。 */
bool previewHeadingTextMatches(const QString& sourceNorm, const QString& previewText)
{
    const QString hNorm = normalizeHeadingText(previewText);
    if (sourceNorm.isEmpty() || hNorm.isEmpty()) {
        return true;
    }
    return hNorm == sourceNorm || hNorm.startsWith(sourceNorm) || sourceNorm.startsWith(hNorm)
        || sourceNorm.contains(hNorm) || hNorm.contains(sourceNorm);
}

/** 查找与源码第 srcIndex 个标题对应的预览标题块索引；找不到返回 -1。 */
int findPreviewHeadingIndex(const QVector<QTextBlock>& headingBlocks, int srcIndex, int wantedLevel,
                            const QString& sourceText)
{
    if (headingBlocks.isEmpty()) {
        return -1;
    }
    const QString srcNorm = normalizeHeadingText(sourceText);
    const int idx = qBound(0, srcIndex, headingBlocks.size() - 1);
    if (headingBlocks.at(idx).blockFormat().headingLevel() == wantedLevel
        && previewHeadingTextMatches(srcNorm, headingBlocks.at(idx).text())) {
        return idx;
    }
    for (int i = 0; i < headingBlocks.size(); ++i) {
        const int candidate = (idx + i) % headingBlocks.size();
        const QTextBlock& b = headingBlocks.at(candidate);
        if (b.blockFormat().headingLevel() == wantedLevel
            && previewHeadingTextMatches(srcNorm, b.text())) {
            return candidate;
        }
    }
    return -1;
}

/** 依据单调锚点表做分段线性映射，并夹紧到 [0, yMax]。 */
double interpolateScrollAnchors(const QVector<QPair<int, int>>& anchors, double x, double xMax,
                                double yMax)
{
    if (xMax <= 0.0 || yMax <= 0.0) {
        return 0.0;
    }
    if (anchors.isEmpty()) {
        return qBound(0.0, x / xMax * yMax, yMax);
    }
    if (x <= anchors.first().first) {
        const double ax = anchors.first().first;
        const double ay = anchors.first().second;
        if (ax <= 0.0) {
            return qBound(0.0, ay, yMax);
        }
        return qBound(0.0, x * ay / ax, yMax);
    }
    if (x >= anchors.last().first) {
        const double ax = anchors.last().first;
        const double ay = anchors.last().second;
        if (ax >= xMax) {
            return qBound(0.0, ay, yMax);
        }
        return qBound(0.0, ay + (x - ax) * (yMax - ay) / (xMax - ax), yMax);
    }
    for (int i = 0; i + 1 < anchors.size(); ++i) {
        const double x0 = anchors.at(i).first;
        const double x1 = anchors.at(i + 1).first;
        if (x <= x1) {
            const double y0 = anchors.at(i).second;
            const double y1 = anchors.at(i + 1).second;
            if (x1 <= x0) {
                return qBound(0.0, y0, yMax);
            }
            const double t = (x - x0) / (x1 - x0);
            return qBound(0.0, y0 + t * (y1 - y0), yMax);
        }
    }
    return qBound(0.0, x / xMax * yMax, yMax);
}

/** 渲染 Mermaid 并保证输出图像不超过预览安全上限；超限时降低倍率重试一次/两次。 */
MermaidResult renderMermaidWithLimits(const QString& source, const MermaidStyle& style)
{
    MermaidResult result = renderMermaid(source, style);
    if (result.ok && result.image.isNull()) {
        result.ok = false;
        result.error = QStringLiteral("图表图像为空");
        return result;
    }
    if (result.ok && isWithinPreviewImageLimits(result.image.size())) {
        return result;
    }
    if (!result.ok && !result.error.contains(QStringLiteral("过大"))) {
        return result;
    }
    QVector<qreal> candidates;
    const qreal halfClamped = qMin(style.scale * 0.5, 2.0);
    for (qreal s : {halfClamped, 1.0, style.scale * 0.25}) {
        if (s > 0.0 && s < style.scale && !candidates.contains(s)) {
            candidates.append(s);
        }
    }
    for (qreal s : candidates) {
        MermaidStyle fallback = style;
        fallback.scale = s;
        MermaidResult retry = renderMermaid(source, fallback);
        if (retry.ok && !retry.image.isNull() && isWithinPreviewImageLimits(retry.image.size())) {
            return retry;
        }
    }
    if (result.ok) {
        MermaidResult failed;
        failed.ok = false;
        failed.error = QStringLiteral("图表图像尺寸超出安全上限");
        return failed;
    }
    return result;
}

/** IR 模式锚点名称前缀与脚注区域哨兵锚点名称。 */
const QString kIrAnchorPrefix = QStringLiteral("qingmo-ir-b");
const QString kIrFootnoteSentinel = QStringLiteral("qingmo-ir-footnotes");

/** 构造源块锚点 HTML（空文本命名锚点，Qt 导入后附着到紧随的首个文本字符）。 */
QString irAnchorMarkup(int sourceIndex)
{
    return QStringLiteral("<a name=\"%1%2\"></a>").arg(kIrAnchorPrefix).arg(sourceIndex);
}

/** 去除 IR 渲染阶段注入的临时标记属性（`data-qingmo-ir="N"`）。 */
QString stripIrMarkerAttr(QString html)
{
    static const QRegularExpression markerAttrRe(QStringLiteral("\\s*data-qingmo-ir=\"\\d+\""));
    html.remove(markerAttrRe);
    return html;
}

/** 从标签/属性片段中解析 IR 源块标记下标；不存在返回 -1。 */
int extractIrMarkerIndex(const QString& html)
{
    static const QRegularExpression markerRe(QStringLiteral("data-qingmo-ir=\"(\\d+)\""));
    const QRegularExpressionMatch m = markerRe.match(html);
    if (!m.hasMatch()) {
        return -1;
    }
    bool ok = false;
    const int value = m.captured(1).toInt(&ok);
    return ok ? value : -1;
}

/** 查找 HTML 标签起始位置对应的结束 `>` 下标（忽略引号内的 `>`）；失败返回 -1。 */
int findIrTagEnd(const QString& html, int tagStart)
{
    const int n = html.size();
    if (tagStart < 0 || tagStart >= n || html.at(tagStart) != QLatin1Char('<')) {
        return -1;
    }
    bool inQuote = false;
    QChar quoteChar;
    for (int i = tagStart + 1; i < n; ++i) {
        const QChar c = html.at(i);
        if (inQuote) {
            if (c == quoteChar) {
                inQuote = false;
            }
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            inQuote = true;
            quoteChar = c;
        } else if (c == QLatin1Char('>')) {
            return i;
        }
    }
    return -1;
}

/**
 * 查找 HTML 片段中第一个可见文本字符位置（跳过标签与注释、忽略空白）。
 * 用于把命名锚点插到首个文本字符前，实测 Qt 导入后锚点会附着到该字符片段；
 * 纯图片/分隔线等无文本元素返回 -1（由特殊块间隙映射处理）。
 */
int findIrFirstTextPosition(const QString& html, int from = 0)
{
    const int n = html.size();
    int i = qMax(0, from);
    while (i < n) {
        const QChar c = html.at(i);
        if (c == QLatin1Char('<')) {
            if (html.midRef(i, 4) == QLatin1String("<!--")) {
                const int end = html.indexOf(QStringLiteral("-->"), i + 4);
                if (end < 0) {
                    return -1;
                }
                i = end + 3;
                continue;
            }
            const int tagEnd = findIrTagEnd(html, i);
            if (tagEnd < 0) {
                return -1;
            }
            // 跳过行内公式 span：锚点注入到其内部会污染 processMath 的源码捕获。
            if (html.midRef(i, 5) == QLatin1String("<span")
                && html.mid(i, tagEnd - i + 1).contains(QStringLiteral("math-inline"))) {
                const int closePos = html.indexOf(QStringLiteral("</span>"), tagEnd + 1);
                if (closePos >= 0) {
                    i = closePos + 7;
                    continue;
                }
            }
            i = tagEnd + 1;
            continue;
        }
        if (!c.isSpace()) {
            return i;
        }
        ++i;
    }
    return -1;
}

/** 在标签起始标签的 `>` 前插入 `data-qingmo-ir="N"` 标记属性。 */
QString insertIrMarkerAttrInTag(const QString& tagHtml, int tagStart, int sourceIndex)
{
    const int end = findIrTagEnd(tagHtml, tagStart);
    if (end < 0) {
        return QString();
    }
    int insertPos = end;
    if (insertPos > tagStart + 1 && tagHtml.at(insertPos - 1) == QLatin1Char('/')) {
        --insertPos;
    }
    return tagHtml.left(insertPos)
        + QStringLiteral(" data-qingmo-ir=\"%1\"").arg(sourceIndex)
        + tagHtml.mid(insertPos);
}

/** 在顶层元素的首个 `<code ...>` 起始标签中插入 IR 标记属性（用于 Mermaid 围栏）。 */
QString insertIrMarkerIntoFirstCodeTag(const QString& elementHtml, int sourceIndex)
{
    int codePos = elementHtml.indexOf(QStringLiteral("<code"));
    if (codePos < 0) {
        codePos = elementHtml.indexOf(QStringLiteral("<CODE"));
    }
    if (codePos < 0) {
        return QString();
    }
    const int end = findIrTagEnd(elementHtml, codePos);
    if (end < 0) {
        return QString();
    }
    int insertPos = end;
    if (insertPos > codePos + 1 && elementHtml.at(insertPos - 1) == QLatin1Char('/')) {
        --insertPos;
    }
    return elementHtml.left(insertPos)
        + QStringLiteral(" data-qingmo-ir=\"%1\"").arg(sourceIndex)
        + elementHtml.mid(insertPos);
}

/** 顶层 HTML 元素切片（start/end 为相对整个 HTML 串的起止下标，end 不含）。 */
struct IrHtmlElement {
    int start = 0;     ///< 起始 `<`
    int end = 0;       ///< 结束标签之后（不含）
    QString tag;       ///< 小写标签名
    QString html;      ///< 完整元素 HTML
};

/**
 * 把整篇 HTML 切分为顶层元素序列（忽略元素间空白文本）。
 * 支持注释、引号内 `>`、void 标签与自闭合标签；结构不闭合时返回 false。
 */
bool parseTopLevelIrElements(const QString& html, QVector<IrHtmlElement>* out, QString* error)
{
    if (!out) {
        return false;
    }
    out->clear();
    const int n = html.size();
    int i = 0;
    int depth = 0;
    int elemStart = -1;
    while (i < n) {
        if (html.at(i) != QLatin1Char('<')) {
            ++i;
            continue;
        }
        if (html.midRef(i, 4) == QLatin1String("<!--")) {
            const int end = html.indexOf(QStringLiteral("-->"), i + 4);
            if (end < 0) {
                if (error) {
                    *error = QStringLiteral("预览 HTML 注释不完整");
                }
                return false;
            }
            i = end + 3;
            continue;
        }
        if (i + 1 < n && (html.at(i + 1) == QLatin1Char('!') || html.at(i + 1) == QLatin1Char('?'))) {
            const int end = html.indexOf(QLatin1Char('>'), i + 2);
            if (end < 0) {
                break;
            }
            i = end + 1;
            continue;
        }
        int j = i + 1;
        bool closing = false;
        if (j < n && html.at(j) == QLatin1Char('/')) {
            closing = true;
            ++j;
        }
        const int nameStart = j;
        while (j < n && (html.at(j).isLetterOrNumber() || html.at(j) == QLatin1Char('-'))) {
            ++j;
        }
        if (j == nameStart) {
            ++i;
            continue;
        }
        const QString tag = html.mid(nameStart, j - nameStart).toLower();
        const int tagEnd = findIrTagEnd(html, i);
        if (tagEnd < 0) {
            if (error) {
                *error = QStringLiteral("预览 HTML 标签不完整");
            }
            return false;
        }
        int back = tagEnd - 1;
        while (back > j && html.at(back).isSpace()) {
            --back;
        }
        const bool selfClosing = back >= j && html.at(back) == QLatin1Char('/');
        const bool voidTag = isVoidHtmlTag(tag);
        if (!closing) {
            if (depth == 0) {
                elemStart = i;
            }
            if (selfClosing || voidTag) {
                if (depth == 0 && elemStart >= 0) {
                    IrHtmlElement el;
                    el.start = elemStart;
                    el.end = tagEnd + 1;
                    el.tag = tag;
                    el.html = html.mid(el.start, el.end - el.start);
                    out->append(el);
                    elemStart = -1;
                }
            } else {
                ++depth;
            }
        } else {
            if (depth > 0) {
                --depth;
                if (depth == 0 && elemStart >= 0) {
                    IrHtmlElement el;
                    el.start = elemStart;
                    el.end = tagEnd + 1;
                    el.tag = tag;
                    el.html = html.mid(el.start, el.end - el.start);
                    out->append(el);
                    elemStart = -1;
                }
            }
        }
        i = tagEnd + 1;
    }
    if (depth != 0) {
        if (error) {
            *error = QStringLiteral("预览 HTML 块结构未闭合");
        }
        return false;
    }
    return true;
}

/** 判断围栏源码块的信息串首个词是否为 mermaid（与 md4c 生成 language-mermaid 对应）。 */
bool irBlockIsMermaidFence(const QString& blockText)
{
    QString firstLine = blockText.section(QLatin1Char('\n'), 0, 0);
    if (firstLine.endsWith(QLatin1Char('\r'))) {
        firstLine.chop(1);
    }
    int i = 0;
    while (i < firstLine.size() && i < 3 && firstLine.at(i) == QLatin1Char(' ')) {
        ++i;
    }
    if (i >= firstLine.size()) {
        return false;
    }
    const QChar ch = firstLine.at(i);
    if (ch != QLatin1Char('`') && ch != QLatin1Char('~')) {
        return false;
    }
    while (i < firstLine.size() && firstLine.at(i) == ch) {
        ++i;
    }
    const QString info = firstLine.mid(i).trimmed();
    if (info.isEmpty()) {
        return false;
    }
    const QString token = info.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0);
    return token.compare(QStringLiteral("mermaid"), Qt::CaseInsensitive) == 0;
}

/** 预览控件：在 QTextBrowser 基础上按文档标记给圆角代码块补画圆角与描边、路由 IR 块点击。 */
class PreviewBrowser : public QTextBrowser
{
public:
    explicit PreviewBrowser(QWidget* parent = nullptr)
        : QTextBrowser(parent)
    {
    }

    /** 注册 IR 普通块点击回调（拖拽选区、链接/任务点击不触发）。 */
    void setIrClickHandler(std::function<void(const QPoint&)> handler)
    {
        irClickHandler_ = std::move(handler);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            irPressPos_ = event->pos();
            irPressActive_ = true;
            irDragExceeded_ = false;
        }
        QTextBrowser::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (irPressActive_ && (event->buttons() & Qt::LeftButton)
            && (event->pos() - irPressPos_).manhattanLength() > QApplication::startDragDistance()) {
            irDragExceeded_ = true;
        }
        QTextBrowser::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        const bool left = event->button() == Qt::LeftButton;
        const bool dragged = irDragExceeded_
            || (left && irPressActive_
                && (event->pos() - irPressPos_).manhattanLength() > QApplication::startDragDistance());
        const QString anchorBefore = left ? anchorAt(event->pos()) : QString();
        irPressActive_ = false;
        irDragExceeded_ = false;
        QTextBrowser::mouseReleaseEvent(event);
        if (left && !dragged && anchorBefore.isEmpty() && irClickHandler_
            && !textCursor().hasSelection()) {
            irClickHandler_(event->pos());
        }
    }

    void paintEvent(QPaintEvent* event) override
    {
        QTextBrowser::paintEvent(event);
        QTextDocument* doc = document();
        if (!doc) {
            return;
        }
        if (!doc->property("qingmoRoundedCodeBlocks").toBool()) {
            return;
        }
        QAbstractTextDocumentLayout* layout = doc->documentLayout();
        if (!layout) {
            return;
        }
        struct RoundedBlock {
            QRectF rect;
            QColor borderColor;
            qreal borderWidth = 0.0;
            qreal radius = 0.0;
        };
        QVector<RoundedBlock> blocks;
        std::function<void(QTextFrame*)> walk = [&](QTextFrame* frame) {
            for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
                QTextFrame* child = it.currentFrame();
                if (!child) {
                    continue;
                }
                if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                    const QTextTableFormat tf = table->format();
                    if (tf.property(DocumentTab::kPreviewCodeBlockTableProperty).toBool()) {
                        const int radius = tf.property(DocumentTab::kPreviewCodeBlockRadiusProperty).toInt();
                        if (radius > 0 && table->rows() == 1 && table->columns() == 1) {
                            const QTextTableCell cell = table->cellAt(0, 0);
                            QTextCursor firstCursor = cell.firstCursorPosition();
                            const QRectF firstBlockRect = layout->blockBoundingRect(firstCursor.block());
                            const QRect firstCursorRect = cursorRect(firstCursor);
                            const QPointF delta = QPointF(firstCursorRect.topLeft()) - firstBlockRect.topLeft();
                            QRectF contentRect;
                            for (QTextFrame::iterator cellIt = cell.begin(); !cellIt.atEnd(); ++cellIt) {
                                const QTextBlock block = cellIt.currentBlock();
                                if (!block.isValid()) {
                                    continue;
                                }
                                const QRectF br = layout->blockBoundingRect(block);
                                if (!br.isValid() || br.height() <= 0.0) {
                                    continue;
                                }
                                // 百分比行高下 blockBoundingRect 只给出脚本行高；按 QTextLayout 实际行高求外框
                                qreal blockHeight = br.height();
                                if (QTextLayout* blockLayout = block.layout()) {
                                    qreal layoutHeight = 0.0;
                                    const QTextBlockFormat bf = block.blockFormat();
                                    for (int lineIndex = 0; lineIndex < blockLayout->lineCount(); ++lineIndex) {
                                        layoutHeight += bf.lineHeight(blockLayout->lineAt(lineIndex).height(), 1.0);
                                    }
                                    if (layoutHeight > 0.0) {
                                        blockHeight = layoutHeight;
                                    }
                                }
                                const QRectF viewRect(br.left() + delta.x(), br.top() + delta.y(),
                                                      br.width(), blockHeight);
                                contentRect = contentRect.isNull() ? viewRect : contentRect.united(viewRect);
                            }
                            if (!contentRect.isNull() && contentRect.width() > 0.0) {
                                const QTextTableCellFormat cf = cell.format().toTableCellFormat();
                                const QRectF outer = contentRect.adjusted(
                                    -(cf.leftPadding() + cf.leftBorder()),
                                    -(cf.topPadding() + cf.topBorder()),
                                    cf.rightPadding() + cf.rightBorder(),
                                    cf.bottomPadding() + cf.bottomBorder());
                                RoundedBlock b;
                                b.rect = outer;
                                b.radius = radius;
                                b.borderWidth = cf.topBorder();
                                b.borderColor = cf.topBorderBrush().color();
                                blocks.append(b);
                            }
                        }
                    }
                }
                walk(child);
            }
        };
        walk(doc->rootFrame());
        if (blocks.isEmpty()) {
            return;
        }
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor pageBg = palette().base().color();
        const QRectF clip(event->rect());
        for (const RoundedBlock& block : blocks) {
            if (!block.rect.intersects(clip)) {
                continue;
            }
            QPainterPath rounded;
            rounded.addRoundedRect(block.rect, block.radius, block.radius);
            QPainterPath square;
            square.addRect(block.rect);
            // 先擦除方形背景/边框的四角，再按圆角路径描边
            painter.fillPath(square.subtracted(rounded), pageBg);
            if (block.borderWidth > 0.0 && block.borderColor.isValid()) {
                const qreal inset = block.borderWidth / 2.0;
                QPainterPath strokePath;
                strokePath.addRoundedRect(block.rect.adjusted(inset, inset, -inset, -inset),
                                          qMax<qreal>(0.0, block.radius - inset),
                                          qMax<qreal>(0.0, block.radius - inset));
                QPen pen(block.borderColor, block.borderWidth);
                pen.setJoinStyle(Qt::RoundJoin);
                painter.setPen(pen);
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(strokePath);
            }
        }
    }

private:
    std::function<void(const QPoint&)> irClickHandler_; ///< IR 普通块点击回调
    QPoint irPressPos_;                                 ///< 左键按下位置
    bool irPressActive_ = false;                        ///< 是否跟踪按下状态
    bool irDragExceeded_ = false;                       ///< 按下后移动是否超过拖拽阈值
};

/** 扫描到的顶层嵌入标记（源文绝对偏移，不跨行）。 */
struct EmbedTokenSpan {
    int start = 0;
    int end = 0;
    EmbedRef ref;
};

/** 判断围栏代码块起始行（最多 3 个前导空格，``` 或 ~~~ 至少 3 个，反引号围栏信息串不得含反引号）。 */
bool embedFenceOpening(const QString& line, QChar* fenceChar, int* fenceLen)
{
    int i = 0;
    while (i < line.size() && i < 3 && line.at(i) == QLatin1Char(' ')) {
        ++i;
    }
    if (i >= line.size()) {
        return false;
    }
    const QChar ch = line.at(i);
    if (ch != QLatin1Char('`') && ch != QLatin1Char('~')) {
        return false;
    }
    int len = 0;
    while (i + len < line.size() && line.at(i + len) == ch) {
        ++len;
    }
    if (len < 3) {
        return false;
    }
    if (ch == QLatin1Char('`')) {
        for (int p = i + len; p < line.size(); ++p) {
            if (line.at(p) == QLatin1Char('`')) {
                return false;
            }
        }
    }
    if (fenceChar) {
        *fenceChar = ch;
    }
    if (fenceLen) {
        *fenceLen = len;
    }
    return true;
}

/** 判断围栏代码块闭合行（同字符、长度不少于起始围栏，其余仅空白）。 */
bool embedFenceClosing(const QString& line, QChar fenceChar, int fenceLen)
{
    int i = 0;
    while (i < line.size() && i < 3 && line.at(i) == QLatin1Char(' ')) {
        ++i;
    }
    int len = 0;
    while (i + len < line.size() && line.at(i + len) == fenceChar) {
        ++len;
    }
    if (len < fenceLen) {
        return false;
    }
    for (int p = i + len; p < line.size(); ++p) {
        const QChar c = line.at(p);
        if (c != QLatin1Char(' ') && c != QLatin1Char('\t') && c != QLatin1Char('\r')) {
            return false;
        }
    }
    return true;
}

/** 行内反引号代码闭合位置（不跨行）；未找到返回 -1。 */
int embedInlineCodeEnd(const QString& src, int from, int run)
{
    const int n = src.size();
    int p = from;
    while (p < n) {
        const QChar c = src.at(p);
        if (c == QLatin1Char('\n')) {
            return -1;
        }
        if (c == QLatin1Char('`')) {
            int len = 0;
            while (p + len < n && src.at(p + len) == QLatin1Char('`')) {
                ++len;
            }
            if (len == run) {
                return p + len;
            }
            p += len;
            continue;
        }
        ++p;
    }
    return -1;
}

/** 数学公式闭合位置（与 md4c 数学跨度语法一致：单 $ 不跨空行，$$ 可跨行）；找不到返回 -1。 */
bool embedBlankLineStartsAfter(const QString& src, int newlinePos)
{
    int p = newlinePos + 1;
    const int n = src.size();
    while (p < n) {
        const QChar c = src.at(p);
        if (c == QLatin1Char('\n')) {
            return true;
        }
        if (c != QLatin1Char(' ') && c != QLatin1Char('\t') && c != QLatin1Char('\r')) {
            return false;
        }
        ++p;
    }
    return true;
}

int embedMathClose(const QString& src, int from, int dollars)
{
    const int n = src.size();
    if (from >= n) {
        return -1;
    }
    if (dollars == 1 && src.at(from).isSpace()) {
        return -1;
    }
    for (int p = from; p < n; ++p) {
        const QChar c = src.at(p);
        if (c == QLatin1Char('\\')) {
            ++p;
            continue;
        }
        if (c == QLatin1Char('$')) {
            int run = 0;
            while (p + run < n && src.at(p + run) == QLatin1Char('$')) {
                ++run;
            }
            if (dollars == 1) {
                if (run == 1) {
                    if (p > from && !src.at(p - 1).isSpace()) {
                        return p;
                    }
                } else {
                    p += run - 1;
                }
                continue;
            }
            if (run == 2) {
                if (p > from) {
                    return p;
                }
                p += run - 1;
                continue;
            }
            if (run > 2) {
                p += run - 1;
            }
            continue;
        }
        if (dollars == 1 && c == QLatin1Char('\n') && embedBlankLineStartsAfter(src, p)) {
            return -1;
        }
    }
    return -1;
}

/**
 * 扫描源文中的顶层嵌入标记：跳过围栏/缩进代码块、行内代码、数学公式与 HTML 注释区域。
 * 返回按起始偏移升序排列的标记列表。
 */
QVector<EmbedTokenSpan> scanEmbedTokens(const QString& src)
{
    QVector<EmbedTokenSpan> tokens;
    const int n = src.size();
    int pos = 0;
    bool atLineStart = true;
    bool prevLineBlank = true;
    bool inIndented = false;
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;

    while (pos < n) {
        if (atLineStart) {
            int lineEnd = src.indexOf(QLatin1Char('\n'), pos);
            if (lineEnd < 0) {
                lineEnd = n;
            }
            const QString line = src.mid(pos, lineEnd - pos);
            if (inFence) {
                if (embedFenceClosing(line, fenceChar, fenceLen)) {
                    inFence = false;
                }
                pos = lineEnd < n ? lineEnd + 1 : n;
                atLineStart = true;
                prevLineBlank = false;
                continue;
            }
            if (line.trimmed().isEmpty()) {
                prevLineBlank = true;
                inIndented = false;
                pos = lineEnd < n ? lineEnd + 1 : n;
                atLineStart = true;
                continue;
            }
            QChar fc;
            int fl = 0;
            if (embedFenceOpening(line, &fc, &fl)) {
                inFence = true;
                fenceChar = fc;
                fenceLen = fl;
                prevLineBlank = false;
                pos = lineEnd < n ? lineEnd + 1 : n;
                atLineStart = true;
                continue;
            }
            int spaces = 0;
            while (spaces < line.size() && line.at(spaces) == QLatin1Char(' ')) {
                ++spaces;
            }
            const bool indented = (!line.isEmpty() && line.at(0) == QLatin1Char('\t'))
                || spaces >= 4;
            if (indented && (prevLineBlank || inIndented)) {
                inIndented = true;
                prevLineBlank = false;
                pos = lineEnd < n ? lineEnd + 1 : n;
                atLineStart = true;
                continue;
            }
            inIndented = false;
            prevLineBlank = false;
        }

        const QChar c = src.at(pos);
        if (c == QLatin1Char('\n')) {
            ++pos;
            atLineStart = true;
            prevLineBlank = false;
            continue;
        }
        if (atLineStart) {
            atLineStart = false;
        }
        if (c == QLatin1Char('\\')) {
            if (pos + 1 < n) {
                if (src.at(pos + 1) == QLatin1Char('\n')) {
                    pos += 2;
                    atLineStart = true;
                    prevLineBlank = false;
                } else {
                    pos += 2;
                    atLineStart = false;
                }
            } else {
                ++pos;
            }
            continue;
        }
        if (c == QLatin1Char('<') && src.midRef(pos, 4) == QLatin1String("<!--")) {
            const int end = src.indexOf(QStringLiteral("-->"), pos + 4);
            pos = end < 0 ? n : end + 3;
            atLineStart = (pos > 0 && src.at(pos - 1) == QLatin1Char('\n'));
            continue;
        }
        if (c == QLatin1Char('`')) {
            int run = 0;
            while (pos + run < n && src.at(pos + run) == QLatin1Char('`')) {
                ++run;
            }
            const int after = embedInlineCodeEnd(src, pos + run, run);
            pos = after > 0 ? after : pos + run;
            continue;
        }
        if (c == QLatin1Char('$')) {
            int run = 0;
            while (pos + run < n && src.at(pos + run) == QLatin1Char('$')) {
                ++run;
            }
            if (run == 1 || run == 2) {
                const int close = embedMathClose(src, pos + run, run);
                if (close > 0) {
                    pos = close + run;
                    atLineStart = (pos > 0 && src.at(pos - 1) == QLatin1Char('\n'));
                    continue;
                }
            }
            pos += run;
            continue;
        }
        if (c == QLatin1Char('!') && pos + 2 < n) {
            const bool wiki = src.midRef(pos, 3) == QLatin1String("![[");
            const bool block = src.midRef(pos, 3) == QLatin1String("!((");
            if (wiki || block) {
                const QString closeToken = wiki ? QStringLiteral("]]") : QStringLiteral("))");
                const int end = src.indexOf(closeToken, pos + 3);
                if (end >= 0) {
                    const int newline = src.indexOf(QLatin1Char('\n'), pos);
                    if (newline < 0 || end < newline) {
                        const int endExcl = end + 2;
                        const QString candidate = src.mid(pos, endExcl - pos);
                        EmbedRef ref;
                        if (WorkspaceIndex::parseEmbedSyntax(candidate, &ref)) {
                            EmbedTokenSpan span;
                            span.start = pos;
                            span.end = endExcl;
                            span.ref = ref;
                            tokens.append(span);
                            pos = endExcl;
                            continue;
                        }
                    }
                }
            }
        }
        ++pos;
    }
    return tokens;
}

} // namespace

DocumentTab::DocumentTab(QWidget* parent)
    : QWidget(parent)
    , theme_(makeTheme(ThemeKind::Light))
{
    qRegisterMetaType<ViewMode>("ViewMode");
    qRegisterMetaType<ViewMode>("DocumentTab::ViewMode");
    qRegisterMetaType<ViewMode>("qingmo::DocumentTab::ViewMode");
    qRegisterMetaType<LoadStage>("LoadStage");
    qRegisterMetaType<LoadStage>("DocumentTab::LoadStage");
    qRegisterMetaType<LoadStage>("qingmo::DocumentTab::LoadStage");
    qRegisterMetaType<PreviewBackend>("PreviewBackend");
    qRegisterMetaType<PreviewBackend>("DocumentTab::PreviewBackend");
    qRegisterMetaType<PreviewBackend>("qingmo::DocumentTab::PreviewBackend");
    loadPool_ = new QThreadPool(this);
    loadPool_->setMaxThreadCount(1);
    previewPrepPool_ = new QThreadPool(this);
    previewPrepPool_->setMaxThreadCount(1);
    buildUi();
    editor_->setWikiLinkProvider([this]() -> QStringList {
        QStringList names;
        if (workspaceIndex_ == nullptr) {
            return names;
        }
        const WorkspaceSnapshot& snapshot = workspaceIndex_->snapshot();
        for (auto it = snapshot.notes.constBegin(); it != snapshot.notes.constEnd(); ++it) {
            const QString title = it.value().title.trimmed();
            if (!title.isEmpty()) {
                names.append(title);
            }
            const QString stem = QFileInfo(it.key()).completeBaseName();
            if (!stem.isEmpty()) {
                names.append(stem);
            }
        }
        names.removeDuplicates();
        std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
            const int ci = a.compare(b, Qt::CaseInsensitive);
            return ci != 0 ? ci < 0 : a < b;
        });
        return names;
    });
    highlighter_ = new MarkdownHighlighter(editor_->document());
    untitledId_ = DraftStore::newUntitledId();

    watcher_ = new ExternalFileWatcher(this);
    connect(watcher_, &ExternalFileWatcher::fileChangedExternally, this,
            &DocumentTab::onExternalFileChanged);
    connect(watcher_, &ExternalFileWatcher::fileRemovedExternally, this,
            &DocumentTab::onExternalFileRemoved);

    previewTimer_.setSingleShot(true);
    previewTimer_.setInterval(160);
    connect(&previewTimer_, &QTimer::timeout, this, &DocumentTab::onPreviewTimeout);

    analysisTimer_.setSingleShot(true);
    analysisTimer_.setInterval(280);
    connect(&analysisTimer_, &QTimer::timeout, this, &DocumentTab::onAnalysisTimeout);

    buildTimer_.setInterval(1);
    connect(&buildTimer_, &QTimer::timeout, this, &DocumentTab::onBuildChunk);

    loadingHideTimer_.setSingleShot(true);
    connect(&loadingHideTimer_, &QTimer::timeout, this, [this]() {
        completeLoadOverlayWithCheck();
    });

    sourceInstallTimer_.setInterval(0);
    connect(&sourceInstallTimer_, &QTimer::timeout, this, [this]() {
        if (!sourceInstallActive_) {
            sourceInstallTimer_.stop();
            return;
        }
        if (sourceInstallEpoch_ != loadEpoch_ || (loadCancel_ && loadCancel_->load())) {
            abortChunkedSourceInstall();
            return;
        }
        const QString& text = pendingLoadData_.text;
        QElapsedTimer budget;
        budget.start();
        int inserted = 0;
        {
            QSignalBlocker blocker(editor_);
            QSignalBlocker docBlocker(editor_->document());
            while (sourceInstallOffset_ < text.size() && (inserted == 0 || budget.elapsed() < 4)) {
                const int remaining = text.size() - sourceInstallOffset_;
                int count = qMin(kChunkedInstallChunkChars, remaining);
                // 分片边界不得拆开 UTF-16 代理对（emoji 等补充平面字符），否则会破坏文本一致性
                if (count < remaining && count > 0
                    && text.at(sourceInstallOffset_ + count - 1).isHighSurrogate()
                    && text.at(sourceInstallOffset_ + count).isLowSurrogate()) {
                    ++count;
                }
                QTextCursor cursor(editor_->document());
                cursor.movePosition(QTextCursor::End);
                cursor.insertText(text.mid(sourceInstallOffset_, count));
                sourceInstallOffset_ += count;
                ++inserted;
            }
        }
        if (sourceInstallOffset_ >= text.size()) {
            sourceInstallTimer_.stop();
            sourceInstallActive_ = false;
            sourceInstallBackupValid_ = false;
            sourceInstallBackupText_.clear();
            {
                QSignalBlocker blocker(editor_);
                QSignalBlocker docBlocker(editor_->document());
                editor_->document()->setUndoRedoEnabled(true);
                editor_->document()->setModified(false);
                QTextCursor startCursor(editor_->document());
                startCursor.movePosition(QTextCursor::Start);
                editor_->setTextCursor(startCursor);
            }
            editor_->verticalScrollBar()->setValue(0);
            loadingInProgress_ = false;
            commitLoadedFileSource(true);
            completeSourcePhase(true);
        }
    });

    connect(editor_, &CodeEditor::zoomRequested, this, &DocumentTab::zoomRequested);
    connect(editor_, &CodeEditor::filesDropped, this, [this](const QStringList& paths) {
        static const QStringList imageSuffixes = {
            QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
            QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("webp")
        };
        for (const QString& path : paths) {
            if (imageSuffixes.contains(QFileInfo(path).suffix().toLower())) {
                QImage image(path);
                if (!image.isNull()) {
                    insertImage(image);
                    continue;
                }
            }
            emit openFileRequested(path);
        }
    });
    connect(editor_, &CodeEditor::imagePasted, this, &DocumentTab::insertImage);
    connect(editor_, &QPlainTextEdit::textChanged, this, &DocumentTab::onTextChanged);
    connect(editor_, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        emit cursorPositionChanged(editor_->textCursor().blockNumber() + 1,
                                   editor_->textCursor().positionInBlock() + 1);
    });
    connect(editor_->document(), &QTextDocument::modificationChanged, this,
            &DocumentTab::modificationChanged);
    connect(preview_, &QTextBrowser::anchorClicked, this, &DocumentTab::onAnchorClicked);
    connect(editor_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            &DocumentTab::onEditorScrollValueChanged);
    connect(preview_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            &DocumentTab::onPreviewScrollValueChanged);
    connect(hfPreview_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            &DocumentTab::onPreviewScrollValueChanged);
    scrollSyncSettleTimer_.setSingleShot(true);
    scrollSyncSettleTimer_.setInterval(30);
    connect(&scrollSyncSettleTimer_, &QTimer::timeout, this,
            &DocumentTab::onPostBuildScrollSyncSettle);
    scrollSyncQuietTimer_.setSingleShot(true);
    scrollSyncQuietTimer_.setInterval(180);
    connect(&scrollSyncQuietTimer_, &QTimer::timeout, this,
            [this]() { pendingPostBuildSync_ = false; });
    auto armPostBuildSettleOnRangeChange = [this](QScrollBar* bar) {
        if (!bar) {
            return;
        }
        connect(bar, &QScrollBar::rangeChanged, this, [this](int, int) {
            if (pendingPostBuildSync_ && !scrollSyncing_) {
                scrollSyncSettleTimer_.start();
                scrollSyncQuietTimer_.start();
            }
        });
    };
    armPostBuildSettleOnRangeChange(editor_->verticalScrollBar());
    armPostBuildSettleOnRangeChange(preview_->verticalScrollBar());
    armPostBuildSettleOnRangeChange(hfPreview_->verticalScrollBar());
    lastEditorScrollValue_ = editor_->verticalScrollBar()->value();
    lastPreviewScrollValue_ = preview_->verticalScrollBar()->value();

    setTheme(theme_);
}

void DocumentTab::buildUi()
{
    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    splitter_ = new QSplitter(Qt::Horizontal, this);
    splitter_->setChildrenCollapsible(false);
    splitter_->setHandleWidth(1);
    root->addWidget(splitter_);

    // 左侧：查找栏 + 编辑器
    editorSide_ = new QWidget(splitter_);
    QVBoxLayout* editorLayout = new QVBoxLayout(editorSide_);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(0);

    editor_ = new CodeEditor(editorSide_);
    findBar_ = new FindReplaceBar(editor_, editorSide_);
    findBar_->setVisible(false);
    editorLayout->addWidget(findBar_);
    editorLayout->addWidget(editor_, 1);
    connect(findBar_, &FindReplaceBar::statusMessage, this, &DocumentTab::statusMessage);
    connect(findBar_, &FindReplaceBar::closed, this, [this]() { editor_->setFocus(); });

    previewContainer_ = new QWidget(splitter_);
    previewStack_ = new QStackedLayout(previewContainer_);
    previewStack_->setContentsMargins(0, 0, 0, 0);
    previewStack_->setSpacing(0);
    previewStack_->setStackingMode(QStackedLayout::StackAll);

    PreviewBrowser* previewBrowser = new PreviewBrowser(previewContainer_);
    preview_ = previewBrowser;
    preview_->setFrameShape(QFrame::NoFrame);
    preview_->setOpenLinks(false);
    preview_->setOpenExternalLinks(false);
    preview_->setAcceptDrops(false);
    preview_->setUndoRedoEnabled(false);
    {
        QPointer<QTextDocument> defaultDoc = preview_->document();
        auto* initialDoc = new PreviewDocument(QString(), QSet<QString>(), preview_);
        initialDoc->setDocumentMargin(previewPageMargin());
        initialDoc->setUndoRedoEnabled(false);
        preview_->setDocument(initialDoc);
        if (!defaultDoc.isNull() && defaultDoc.data() != initialDoc) {
            delete defaultDoc.data();
        }
    }
    preview_->document()->setDocumentMargin(previewPageMargin());
    preview_->viewport()->installEventFilter(this);
    preview_->viewport()->setMouseTracking(true);

    hfPreview_ = new HighFidelityPreviewWidget(previewContainer_);
    hfPreview_->hide();
    previewStack_->addWidget(preview_);
    previewStack_->addWidget(hfPreview_);
    previewStack_->setCurrentWidget(preview_);
    connect(hfPreview_, &HighFidelityPreviewWidget::linkActivated, this, &DocumentTab::onAnchorClicked);
    connect(hfPreview_, &HighFidelityPreviewWidget::viewportResized, this, [this]() {
        QTimer::singleShot(0, this, [this]() { handlePreviewViewportResized(); });
    });
    connect(hfPreview_, &HighFidelityPreviewWidget::imageActivated, this, [this](const QString& src) {
        if (src.startsWith(QStringLiteral("qingmo-diagram://"))) {
            openDiagramViewer(src.mid(int(qstrlen("qingmo-diagram://"))));
        } else if (src.startsWith(QStringLiteral("qingmo-math://"))) {
            return;
        } else {
            openLocalImageViewer(src);
        }
    });
    previewBrowser->setIrClickHandler([this](const QPoint& pos) {
        if (!irMode_ || hasActiveIrEdit()) {
            return;
        }
        bool isLink = false;
        bool isBlank = false;
        const int sourceIndex = irPreviewSourceAt(pos, &isLink, &isBlank);
        if (isLink) {
            return;
        }
        if (isBlank) {
            return;
        }
        if (sourceIndex < 0) {
            emit statusMessage(QStringLiteral("该块暂不支持即时编辑"));
            return;
        }
        openIrBlockEditor(sourceIndex);
    });

    irEditor_ = new IrBlockEditor(preview_->viewport());
    irEditor_->hide();
    connect(irEditor_, &IrBlockEditor::commitRequested, this, [this](const QString&) {
        onIrEditorCommitRequested();
    });
    connect(irEditor_, &IrBlockEditor::cancelled, this, &DocumentTab::cancelIrBlockEdit);
    irEditor_->setTheme(theme_);

    splitter_->addWidget(editorSide_);
    splitter_->addWidget(previewContainer_);
    splitter_->setStretchFactor(0, 1);
    splitter_->setStretchFactor(1, 1);
    // 窄窗口（640px 最小宽度 + 侧栏）下防止任一分栏被挤到不可读的宽度
    editorSide_->setMinimumWidth(150);
    preview_->setMinimumWidth(150);
    previewContainer_->setMinimumWidth(150);
    hfPreview_->setMinimumWidth(150);
    splitter_->setSizes({600, 600});

    // 整页加载遮罩覆盖源码 + 预览；预览区进度遮罩只覆盖预览且不抢焦点
    loadingOverlay_ = new LoadingOverlay(this);
    loadingOverlay_->setObjectName(QStringLiteral("LoadingOverlay"));
    loadingOverlay_->setPresentation(LoadingOverlay::Presentation::FullCard);
    loadingOverlay_->setFocusOnShow(true);
    loadingOverlay_->setTheme(theme_);
    connect(loadingOverlay_, &LoadingOverlay::visibilityChanged, this, [this](bool active) {
        if (active) {
            return;
        }
        if (loadOverlayActive_) {
            loadOverlayActive_ = false;
            loadingHideTimer_.stop();
            restoreEditorFocusAfterOverlay();
            emit loadingChanged(false);
        }
    });

    previewLoadingOverlay_ = new LoadingOverlay(previewContainer_);
    previewLoadingOverlay_->setObjectName(QStringLiteral("PreviewLoadingOverlay"));
    previewLoadingOverlay_->setPresentation(LoadingOverlay::Presentation::PreviewPill);
    previewLoadingOverlay_->setFocusOnShow(false);
    previewLoadingOverlay_->setTheme(theme_);
}

DocumentTab::~DocumentTab()
{
    // 通知仍在 worker 线程运行的任务尽快放弃，丢弃未开始的排队任务；
    // 回调监听者随对象析构自动断开（析构期间不再发 loadFinished/loadingChanged，避免向半析构调用方回调）。
    if (loadCancel_) {
        loadCancel_->store(true);
    }
    if (previewPrepCancel_) {
        previewPrepCancel_->store(true);
    }
    if (hfRenderCancel_) {
        hfRenderCancel_->store(true);
    }
    if (loadPool_) {
        loadPool_->clear();
    }
    if (previewPrepPool_) {
        previewPrepPool_->clear();
    }
}

bool DocumentTab::shouldUseHighFidelityPreview(const QString& markdown, const QString& extraCss)
{
    if (markdown.trimmed().isEmpty() || markdown.size() > kHighFidelityMaxChars) {
        return false;
    }
    return containsComplexHtmlOrCss(markdown, extraCss);
}

QString DocumentTab::highFidelityExtraCss() const
{
    const AppearanceSettings ap = appearance_.normalized();
    QString css = theme_.previewCss(previewFontPt_);
    // 外观字体/行距需排在主题 previewCss 之后覆盖主题硬编码的字体族
    if (!ap.fontFamily.trimmed().isEmpty()) {
        QString family = ap.fontFamily.trimmed();
        family.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        family.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        css += QStringLiteral("\nbody, p, li, td, th, h1, h2, h3, h4, h5, h6 { font-family: \"%1\"; }\n")
                   .arg(family);
    }
    if (ap.lineHeight > 0.0) {
        css += QStringLiteral("\nbody, p, li, td, th { line-height: %1; }\n")
                   .arg(QString::number(ap.lineHeight, 'f', 2));
    }
    css += QStringLiteral("\nbody { padding: %1px; }\n").arg(previewPageMargin());
    css += QStringLiteral(
        ".footnotes { color: var(--qingmo-muted); font-size: 0.9em; }\n"
        ".task-list-item { list-style-type: none; }\n"
        ".callout-fallback { border-left: 4px solid var(--qingmo-accent); padding-left: 10px; }\n");
    const QString custom = ap.customCss;
    if (!custom.trimmed().isEmpty()) {
        css += QLatin1Char('\n') + custom + QLatin1Char('\n');
    }
    return css;
}

int DocumentTab::highFidelityRenderWidth() const
{
    int width = 0;
    if (hfPreview_ && hfPreview_->isVisible() && hfPreview_->width() > 60) {
        width = hfPreview_->width();
    } else if (previewContainer_ && previewContainer_->width() > 60) {
        width = previewContainer_->width();
    } else if (preview_ && preview_->viewport()->width() > 60) {
        width = preview_->viewport()->width();
    }
    if (width <= 0) {
        width = 760;
    }
    const int extent = hfPreview_ ? hfPreview_->verticalScrollBar()->sizeHint().width() : 12;
    width = qMax(160, width - qMax(8, extent));
    if (theme_.previewMaxColumns > 0) {
        const qreal emPx = previewFontPt_ * (96.0 / 72.0);
        const int maxWidth = qRound(theme_.previewMaxColumns * emPx) + 2 * previewPageMargin();
        width = qMin(width, qMax(240, maxWidth));
    }
    return qBound(160, width, 4000);
}

void DocumentTab::scheduleHighFidelityWidthRefreshIfNeeded()
{
    if (irMode_ || hiddenByUser_ || !previewActive() || previewTimer_.isActive()
        || hfRenderInFlight_ || currentPreviewBackend_ != PreviewBackend::HighFidelity) {
        return;
    }
    if (qAbs(highFidelityRenderWidth() - hfLastRenderWidth_) > 16.0) {
        previewTimer_.start();
    }
}

QString DocumentTab::highFidelityContentKey(const QString& markdown) const
{
    const QString source = markdown + QStringLiteral("|") + theme_.id + QLatin1Char('|')
        + (theme_.dark ? QStringLiteral("d") : QStringLiteral("l")) + QLatin1Char('|')
        + theme_.previewBg.name() + QLatin1Char('|') + theme_.previewText.name() + QLatin1Char('|')
        + QString::number(previewFontPt_) + QLatin1Char('|') + QString::number(previewPageMargin())
        + QLatin1Char('|') + QString::number(highFidelityRenderWidth()) + QLatin1Char('|')
        + appearance_.normalized().fontFamily + QLatin1Char('|')
        + QString::number(appearance_.normalized().lineHeight, 'g', 6) + QLatin1Char('|')
        + appearance_.normalized().customCss;
    return QString::fromLatin1(
        QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QScrollBar* DocumentTab::activePreviewScrollBar() const
{
    if (currentPreviewBackend_ == PreviewBackend::HighFidelity && hfPreview_) {
        return hfPreview_->verticalScrollBar();
    }
    return preview_ ? preview_->verticalScrollBar() : nullptr;
}

bool DocumentTab::previewSurfaceVisible() const
{
    if (previewContainer_) {
        return previewContainer_->isVisible();
    }
    return preview_ && preview_->isVisible();
}

void DocumentTab::cancelHighFidelityRender()
{
    ++hfRenderEpoch_;
    if (hfRenderCancel_) {
        hfRenderCancel_->store(true);
        hfRenderCancel_.reset();
    }
    hfRenderInFlight_ = false;
    hfPendingIncremental_ = false;
    hfPendingLoadOwned_ = false;
    hfPillShown_ = false;
    hfFallbackHtml_.clear();
    hfFallbackAllowedPaths_.clear();
    hfFallbackResources_.clear();
}

void DocumentTab::showQTextDocumentBackend()
{
    const bool hfHadFocus = hfPreview_ && hfPreview_->hasFocus();
    if (hfPreview_) {
        hfPreview_->hide();
        hfPreview_->clearResult();
    }
    if (previewStack_ && preview_) {
        previewStack_->setCurrentWidget(preview_);
    }
    if (preview_) {
        preview_->show();
        preview_->setFocusPolicy(Qt::StrongFocus);
        preview_->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        if (hfHadFocus) {
            preview_->setFocus(Qt::OtherFocusReason);
        }
    }
    if (currentPreviewBackend_ != PreviewBackend::QTextDocument) {
        currentPreviewBackend_ = PreviewBackend::QTextDocument;
        emit previewBackendChanged(currentPreviewBackend_);
    }
}

void DocumentTab::setHighFidelityPreviewEnabled(bool enabled)
{
    if (highFidelityEnabled_ == enabled) {
        return;
    }
    highFidelityEnabled_ = enabled;
    hfFallbackKey_.clear();
    if (irMode_) {
        return;
    }
    if (editor_ && !editor_->document()->isEmpty() && previewActive()) {
        cancelIncrementalBuild();
        refreshPreview(false);
    }
}

void DocumentTab::applyHighFidelityRenderSuccess(const HighFidelityRenderResult& result, double scrollRatio)
{
    if (!result.ok || result.image.isNull() || !hfPreview_ || irMode_) {
        return;
    }
    hfLastError_.clear();
    const QColor bg = theme_.previewBg.isValid()
        ? theme_.previewBg
        : QColor(theme_.dark ? QStringLiteral("#0E1014") : QStringLiteral("#FFFFFF"));
    hfPreview_->setBackgroundColor(bg);
    hfPreview_->setRenderResult(result);
    const bool previewHadFocus = preview_ && preview_->hasFocus();
    if (preview_) {
        // QStackedLayout::StackAll 下保持原 QTextBrowser 可见以兼容既有查询，高保真控件位于上层；
        // 下层仅作布局/测试兼容占位，禁用其焦点与鼠标命中，避免 Tab 落到被遮挡控件。
        preview_->show();
        preview_->setFocusPolicy(Qt::NoFocus);
        preview_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }
    hfPreview_->show();
    if (previewStack_) {
        previewStack_->setCurrentWidget(hfPreview_);
    }
    hfPreview_->raise();
    {
        BoolGuard guard(scrollSyncing_, true);
        hfPreview_->setScrollRatio(scrollRatio);
        lastPreviewScrollValue_ = hfPreview_->scrollValue();
    }
    if (previewHadFocus) {
        hfPreview_->setFocus(Qt::OtherFocusReason);
    }
    if (previewLoadingOverlay_) {
        previewLoadingOverlay_->raise();
    }
    if (currentPreviewBackend_ != PreviewBackend::HighFidelity) {
        currentPreviewBackend_ = PreviewBackend::HighFidelity;
        emit previewBackendChanged(currentPreviewBackend_);
    }
    clearPreviewLinkHover();
    previewPlaceholder_ = false;
    previewPaused_ = false;
    previewDirty_ = false;
    previewStyledTheme_ = hfRenderTheme_;
    invalidateScrollSyncAnchors();
    if (pendingHeading_.active) {
        QTimer::singleShot(0, this, [this]() { applyPendingPreviewScroll(); });
    }
}

void DocumentTab::setTheme(const Theme& theme, bool refreshPreviewNow)
{
    if (hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            emit statusMessage(err);
            cancelIrBlockEdit();
        }
    }
    const Theme previous = theme_;
    theme_ = theme;
    if (loadingOverlay_) {
        loadingOverlay_->setTheme(theme_);
    }
    if (previewLoadingOverlay_) {
        previewLoadingOverlay_->setTheme(theme_);
    }
    invalidateScrollSyncAnchors();
    clearPreviewLinkHover();
    {
        // 重着色/换主题仅改变格式与调色，不应当作正文编辑触发 onTextChanged（否则加载读取期间切主题会误取消加载）
        QSignalBlocker editorBlocker(editor_);
        editor_->setTheme(theme_);
        if (refreshPreviewNow) {
            highlighter_->setTheme(theme_, true);
            highlighterThemeDirty_ = false;
        } else {
            highlighter_->setTheme(theme_, false);
            highlighterThemeDirty_ = true;
        }
    }
    QPalette pal = preview_->palette();
    pal.setColor(QPalette::Base, theme_.previewBg);
    pal.setColor(QPalette::Text, theme_.previewText);
    pal.setColor(QPalette::Highlight, theme_.previewCodeBg);
    pal.setColor(QPalette::HighlightedText, theme_.previewText);
    preview_->setPalette(pal);
    if (hfPreview_ && theme_.previewBg.isValid()) {
        hfPreview_->setBackgroundColor(theme_.previewBg);
    }
    updateIrEditorAppearance();
    if (irMode_) {
        if (!refreshPreviewNow) {
            previewThemeDirty_ = true;
            update();
            return;
        }
        previewThemeDirty_ = false;
        if (!rebuildIrPreview()) {
            const QString err = irLastBuildError_.isEmpty()
                ? QStringLiteral("无法建立即时渲染预览映射")
                : irLastBuildError_;
            emit statusMessage(err + QStringLiteral("，已退出即时渲染模式"));
            leaveIrModeInternal();
        }
        update();
        return;
    }
    if (refreshPreviewNow && previous.id == theme_.id && previous.previewBg == theme_.previewBg
        && previous.previewText == theme_.previewText
        && previous.accent == theme_.accent && previous.previewHeading == theme_.previewHeading
        && previous.previewExtraCss == theme_.previewExtraCss) {
        update();
        return;
    }

    if (buildDoc_ || previewPrepInFlight_) {
        // 分帧构建/后台解析进行中：放弃旧构建，按需以新主题重建
        cancelIncrementalBuild();
        if (refreshPreviewNow) {
            previewThemeDirty_ = false;
            refreshPreview(false);
        } else {
            previewThemeDirty_ = true;
        }
        update();
        return;
    }

    if (!refreshPreviewNow) {
        // 后台标签页：只更新界面调色，预览与高亮在切到该标签时再处理，避免切换主题卡顿
        if (hfRenderInFlight_ && !loadPreviewBuildActive_ && !loadInFlight_) {
            // 取消后台标签在途高保真渲染；渲染结果记录 hfRenderTheme_ 旧主题，显示时由 pending 逻辑重建
            cancelIncrementalBuild();
        }
        previewThemeDirty_ = true;
        update();
        return;
    }

    previewThemeDirty_ = false;
    if (!previewPlaceholder_ && !previewPaused_
        && !previewHasMath_
        && currentPreviewBackend_ == PreviewBackend::QTextDocument
        && appearance_.isDefault()
        && preview_->document()->characterCount() <= kRecolorMaxChars
        && (previewStyledTheme_.id != theme_.id || previewStyledTheme_.previewBg != theme_.previewBg)) {
        if (recolorPreviewInPlace(previewStyledTheme_, theme_)) {
            previewStyledTheme_ = theme_;
            preview_->document()->setDocumentMargin(previewPageMargin());
            preview_->document()->setDefaultStyleSheet(previewStyleSheet());
            preview_->viewport()->update();
            update();
            return;
        }
    }
    const bool themeStyleChanged = previewStyledTheme_.id != theme_.id
        || previewStyledTheme_.previewBg != theme_.previewBg
        || previewStyledTheme_.previewText != theme_.previewText
        || previewStyledTheme_.previewExtraCss != theme_.previewExtraCss;
    if (previewPlaceholder_ || previewPaused_ || themeStyleChanged
        || (previewHasMath_
            && (previewStyledTheme_.previewText != theme_.previewText
                || previewStyledTheme_.previewBg != theme_.previewBg))) {
        cancelIncrementalBuild();
        refreshPreview(false);
    }
    update();
}

void DocumentTab::applyPendingThemeUpdates()
{
    if (highlighterThemeDirty_) {
        highlighterThemeDirty_ = false;
        QSignalBlocker editorBlocker(editor_);
        highlighter_->setTheme(theme_, true);
    }
    updateIrEditorAppearance();
    if (irMode_) {
        if (previewThemeDirty_) {
            previewThemeDirty_ = false;
            if (!rebuildIrPreview()) {
                const QString err = irLastBuildError_.isEmpty()
                    ? QStringLiteral("无法建立即时渲染预览映射")
                    : irLastBuildError_;
                emit statusMessage(err + QStringLiteral("，已退出即时渲染模式"));
                leaveIrModeInternal();
            }
        }
        return;
    }
    if (!previewThemeDirty_) {
        return;
    }
    previewThemeDirty_ = false;
    if (buildDoc_ || previewPrepInFlight_) {
        cancelIncrementalBuild();
        refreshPreview(false);
        return;
    }
    if (!previewPlaceholder_ && !previewPaused_
        && !previewHasMath_
        && currentPreviewBackend_ == PreviewBackend::QTextDocument
        && appearance_.isDefault()
        && preview_->document()->characterCount() <= kRecolorMaxChars
        && (previewStyledTheme_.id != theme_.id || previewStyledTheme_.previewBg != theme_.previewBg)) {
        if (recolorPreviewInPlace(previewStyledTheme_, theme_)) {
            previewStyledTheme_ = theme_;
            preview_->document()->setDocumentMargin(previewPageMargin());
            preview_->document()->setDefaultStyleSheet(previewStyleSheet());
            preview_->viewport()->update();
            return;
        }
    }
    const bool themeStyleChanged = previewStyledTheme_.id != theme_.id
        || previewStyledTheme_.previewBg != theme_.previewBg
        || previewStyledTheme_.previewText != theme_.previewText
        || previewStyledTheme_.previewExtraCss != theme_.previewExtraCss;
    if (previewPlaceholder_ || previewPaused_ || themeStyleChanged
        || (previewHasMath_
            && (previewStyledTheme_.previewText != theme_.previewText
                || previewStyledTheme_.previewBg != theme_.previewBg))) {
        cancelIncrementalBuild();
        refreshPreview(false);
    }
}

QString DocumentTab::previewStyleSheet() const
{
    return theme_.previewCss(previewFontPt_) + QLatin1Char('\n') + appearanceCss(appearance_, theme_);
}

int DocumentTab::previewPageMargin() const
{
    return effectivePageMargin(appearance_, theme_, AppearanceSettings::kDefaultThemePageMarginPx);
}

void DocumentTab::setAppearanceSettings(const AppearanceSettings& settings)
{
    if (hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            emit statusMessage(err);
            cancelIrBlockEdit();
        }
    }
    const AppearanceSettings normalized = settings.normalized();
    if (appearance_ == normalized) {
        return;
    }
    appearance_ = normalized;
    // 样式表/字体/行距/页边距变化无法通过就地换色表达，直接按新设置重建预览
    QTextDocument* doc = preview_ ? preview_->document() : nullptr;
    if (doc) {
        doc->setDocumentMargin(previewPageMargin());
        doc->setDefaultStyleSheet(previewStyleSheet());
    }
    if (irMode_ || (editor_ && !editor_->document()->isEmpty())) {
        refreshPreview(false);
    }
}

void DocumentTab::setWorkspaceIndex(const WorkspaceIndex* index)
{
    const bool pointerChanged = workspaceIndex_ != index;
    workspaceIndex_ = index;
    if (!pointerChanged) {
        // 同一索引指针：不再触发所有已开大文档重新渲染（消除打开文件时的 O(N²) 预处理）。
        // 外部契约：索引内容重建后若需刷新嵌入预览，调用方须显式 refreshPreview（MainWindow::refreshKnowledgeIndex 已补偿）。
        return;
    }
    if (!embedPreviewEnabled_ || untitled_ || filePath_.isEmpty()) {
        return;
    }
    if (!editor_ || editor_->document()->isEmpty()) {
        // 空文档无需刷新；后续 loadFile 会直接使用新索引
        return;
    }
    refreshPreview(false);
}

void DocumentTab::setEmbedPreviewEnabled(bool enabled)
{
    if (embedPreviewEnabled_ == enabled) {
        return;
    }
    embedPreviewEnabled_ = enabled;
    if (!untitled_ && !filePath_.isEmpty() && editor_ && !editor_->document()->isEmpty()) {
        refreshPreview(false);
    }
}

bool DocumentTab::recolorPreviewInPlace(const Theme& oldTheme, const Theme& newTheme)
{
    QTextDocument* doc = preview_ ? preview_->document() : nullptr;
    if (!doc || oldTheme.id.isEmpty() || oldTheme.id == newTheme.id) {
        return false;
    }
    // 结构/字体排版不同（标题居中、自动编号、首行缩进、标题字号、主题专属 CSS）时不能仅靠换色，需重建文档
    if (oldTheme.dark != newTheme.dark
        || oldTheme.centeredH1 != newTheme.centeredH1
        || oldTheme.autoHeadingNumbers != newTheme.autoHeadingNumbers
        || oldTheme.paragraphIndentEm != newTheme.paragraphIndentEm
        || oldTheme.justifyText != newTheme.justifyText
        || oldTheme.h2PillBg != newTheme.h2PillBg
        || oldTheme.h2PillFg != newTheme.h2PillFg
        || oldTheme.previewExtraCss != newTheme.previewExtraCss
        || oldTheme.fullWidthTables != newTheme.fullWidthTables
        || oldTheme.previewMaxColumns != newTheme.previewMaxColumns
        || oldTheme.hrColor != newTheme.hrColor
        || oldTheme.quoteBarColor != newTheme.quoteBarColor
        || oldTheme.h1UnderlineColor != newTheme.h1UnderlineColor
        || oldTheme.h2BarColor != newTheme.h2BarColor
        || oldTheme.linkColor != newTheme.linkColor
        || oldTheme.linkUnderlineColor != newTheme.linkUnderlineColor
        || oldTheme.codeBlockBorderColor != newTheme.codeBlockBorderColor
        || oldTheme.codeBlockBorderWidth != newTheme.codeBlockBorderWidth
        || oldTheme.codeBlockRadius != newTheme.codeBlockRadius
        || oldTheme.codeBlockPadding != newTheme.codeBlockPadding
        || oldTheme.codeBlockMarginTop != newTheme.codeBlockMarginTop
        || oldTheme.codeBlockMarginBottom != newTheme.codeBlockMarginBottom
        || oldTheme.h1Scale != newTheme.h1Scale
        || oldTheme.h2Scale != newTheme.h2Scale
        || oldTheme.h3Scale != newTheme.h3Scale
        || oldTheme.h4Scale != newTheme.h4Scale
        || oldTheme.h5Scale != newTheme.h5Scale
        || oldTheme.h6Scale != newTheme.h6Scale) {
        return false;
    }
    QHash<QRgb, QColor> fgMap;
    QHash<QRgb, QColor> bgMap;
    auto addFg = [&fgMap](const QColor& from, const QColor& to) {
        if (from.isValid() && to.isValid() && from.rgb() != to.rgb()) {
            fgMap.insert(from.rgb(), to);
        }
    };
    auto addBg = [&bgMap](const QColor& from, const QColor& to) {
        if (from.isValid() && to.isValid() && from.rgb() != to.rgb()) {
            bgMap.insert(from.rgb(), to);
        }
    };
    addFg(oldTheme.previewText, newTheme.previewText);
    addFg(oldTheme.previewHeading, newTheme.previewHeading);
    addFg(oldTheme.previewMuted, newTheme.previewMuted);
    addFg(oldTheme.previewQuote, newTheme.previewQuote);
    addFg(oldTheme.mdCode, newTheme.mdCode);
    addFg(oldTheme.accent, newTheme.accent);
    addFg(oldTheme.mdInlineCode, newTheme.mdInlineCode);
    addBg(oldTheme.previewCodeBg, newTheme.previewCodeBg);
    addBg(oldTheme.mdInlineCodeBg, newTheme.mdInlineCodeBg);
    if (fgMap.isEmpty() && bgMap.isEmpty()) {
        return true;
    }

    // 预览文档只读，不需要撤销栈；关闭后再批量改格式可避免命令记录开销
    doc->setUndoRedoEnabled(false);
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        // 块级背景（代码块等）
        QTextBlockFormat blockFormat = block.blockFormat();
        const QBrush blockBg = blockFormat.background();
        if (blockBg.style() != Qt::NoBrush && bgMap.contains(blockBg.color().rgb())) {
            blockFormat.setBackground(bgMap.value(blockBg.color().rgb()));
            QTextCursor bc(block);
            bc.setBlockFormat(blockFormat);
        }
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            QTextCharFormat fmt = fragment.charFormat();
            bool changed = false;
            if (fmt.foreground().style() != Qt::NoBrush) {
                const auto itFg = fgMap.constFind(fmt.foreground().color().rgb());
                if (itFg != fgMap.constEnd()) {
                    fmt.setForeground(itFg.value());
                    changed = true;
                }
            }
            if (fmt.background().style() != Qt::NoBrush) {
                const auto itBg = bgMap.constFind(fmt.background().color().rgb());
                if (itBg != bgMap.constEnd()) {
                    fmt.setBackground(itBg.value());
                    changed = true;
                }
            }
            if (changed) {
                QTextCursor fc(doc);
                fc.setPosition(fragment.position());
                fc.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
                fc.setCharFormat(fmt);
            }
        }
    }

    // 表格单元格背景（表头等使用 codeBg）
    std::function<void(QTextFrame*)> walkFrames = [&](QTextFrame* frame) {
        for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
            QTextFrame* child = it.currentFrame();
            if (!child) {
                continue;
            }
            if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                QTextTableFormat tf = table->format();
                if (tf.background().style() != Qt::NoBrush && bgMap.contains(tf.background().color().rgb())) {
                    tf.setBackground(bgMap.value(tf.background().color().rgb()));
                    table->setFormat(tf);
                }
                for (int r = 0; r < table->rows(); ++r) {
                    for (int c = 0; c < table->columns(); ++c) {
                        QTextTableCell cell = table->cellAt(r, c);
                        QTextCharFormat cf = cell.format();
                        if (cf.background().style() != Qt::NoBrush && bgMap.contains(cf.background().color().rgb())) {
                            cf.setBackground(bgMap.value(cf.background().color().rgb()));
                            cell.setFormat(cf);
                        }
                    }
                }
            }
            walkFrames(child);
        }
    };
    walkFrames(doc->rootFrame());
    preview_->viewport()->update();
    return true;
}

QString DocumentTab::processDiagrams(const QString& html, QHash<QUrl, QImage>* resources,
                                     bool resetTransientState)
{
    if (resetTransientState) {
        diagramMaxWidthUsed_ = 0.0;
        diagramSources_.clear();
    }
    if (!html.contains(QStringLiteral("language-mermaid"))) {
        return html;
    }
    static const QRegularExpression mermaidRe(
        QStringLiteral("<pre><code class=\"[^\"]*language-mermaid[^\"]*\"([^>]*)>([\\s\\S]*?)</code></pre>"));
    if (!mermaidRe.match(html).hasMatch()) {
        return html;
    }

    MermaidStyle style;
    style.background = theme_.previewBg;
    style.text = theme_.previewText;
    style.muted = theme_.previewMuted;
    style.accent = theme_.accent;
    style.border = theme_.previewBorder;
    style.fontSizePx = qMax(12, qRound(previewFontPt_ * 96.0 / 72.0));
    style.scale = 2.0;
    style.maxWidth = diagramMaxWidth();
    diagramMaxWidthUsed_ = resetTransientState ? style.maxWidth
                                               : qMax(diagramMaxWidthUsed_, style.maxWidth);

    QString out;
    out.reserve(html.size());
    int last = 0;
    QRegularExpressionMatchIterator it = mermaidRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();

        const int irSourceIndex = irRenderContext_ ? extractIrMarkerIndex(m.captured(1)) : -1;
        const QString source = unescapeMermaidHtml(m.captured(2)).trimmed();
        const QString keySource = source + QLatin1Char('|') + theme_.id + QLatin1Char('|')
            + QString::number(static_cast<int>(style.maxWidth)) + QLatin1Char('|')
            + QString::number(style.fontSizePx);
        const QString key = QString::fromLatin1(
            QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex());

        QImage image = diagramCache_.value(key);
        if (image.isNull()) {
            const MermaidResult result = renderMermaidWithLimits(source, style);
            if (!result.ok || result.image.isNull() || !isWithinPreviewImageLimits(result.image.size())) {
                const QString err = result.error.isEmpty() ? QStringLiteral("未知错误") : result.error;
                QString errorHtml = QStringLiteral("<p style=\"color:%1;\">")
                                        .arg(theme_.accent.darker(120).name());
                if (irSourceIndex >= 0) {
                    errorHtml += irAnchorMarkup(irSourceIndex);
                    irDiagramFailureIndices_.insert(irSourceIndex);
                }
                errorHtml += QStringLiteral("Mermaid 渲染失败：%1</p>").arg(err.toHtmlEscaped());
                out += errorHtml;
                QString originalCode = m.captured(0);
                if (irSourceIndex >= 0) {
                    originalCode = stripIrMarkerAttr(originalCode);
                }
                out += originalCode;
                continue;
            }
            image = result.image;
            image.setDevicePixelRatio(style.scale);
            if (diagramCache_.size() >= 64) {
                diagramCache_.clear();
            }
            diagramCache_.insert(key, image);
        }

        if (irSourceIndex >= 0) {
            irDiagramImageIndices_.insert(irSourceIndex);
        }
        diagramSources_.insert(key, source);

        const QString urlText = QStringLiteral("qingmo-diagram://") + key;
        const QUrl url(urlText);
        if (resources) {
            resources->insert(url, image);
        }
        const QString linkStyle = QStringLiteral("text-decoration:none; color:%1; border:none;")
                                      .arg(theme_.previewText.name());
        out += QStringLiteral("<p align=\"center\" style=\"margin-top:8px; margin-bottom:12px;\">"
                              "<a href=\"qingmo-view://diagram/%1\" style=\"%2\">"
                              "<img src=\"%3\" /></a></p>")
                   .arg(key, linkStyle, urlText);
    }
    out += html.mid(last);
    return out;
}

QString DocumentTab::processMath(const QString& html, QHash<QUrl, QImage>* resources,
                                 bool resetTransientState)
{
    if (resetTransientState) {
        previewHasMath_ = false;
        mathMaxWidthUsed_ = 0.0;
    }
    if (!html.contains(QStringLiteral("math-inline"))
        && !html.contains(QStringLiteral("math-display"))) {
        return html;
    }
    static const QRegularExpression mathRe(QStringLiteral(
        "<span class=\"math-inline\"[^>]*>([\\s\\S]*?)</span>"
        "|<p class=\"math-display\"[^>]*>([\\s\\S]*?)</p>"));
    if (!mathRe.match(html).hasMatch()) {
        return html;
    }

    MathStyle baseStyle;
    baseStyle.foreground = theme_.previewText.isValid() ? theme_.previewText
                                                        : QColor(QStringLiteral("#1F2328"));
    baseStyle.background = QColor(Qt::transparent);
    baseStyle.fontFamily = themeBodyFontFamily(theme_);
    const int fontPx = qMax(8, qRound(previewFontPt_ * (96.0 / 72.0)));
    baseStyle.fontSizePx = fontPx;
    baseStyle.dpiScale = 2.0;
    baseStyle.maxWidth = diagramMaxWidth();
    MathStyle displayStyle = baseStyle;
    displayStyle.fontSizePx = qMax(8, qRound(fontPx * 1.15));

    QString out;
    out.reserve(html.size() + 512);
    int last = 0;
    QRegularExpressionMatchIterator it = mathRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const bool display = m.capturedStart(1) < 0;
        const QString source = display ? m.captured(2) : m.captured(1);
        const int irSourceIndex = (display && irRenderContext_)
            ? extractIrMarkerIndex(m.captured(0)) : -1;
        const MathStyle& style = display ? displayStyle : baseStyle;
        const QString cacheKey = (display ? QStringLiteral("D|") : QStringLiteral("I|")) + source
            + QLatin1Char('|') + style.foreground.name() + QLatin1Char('|') + style.fontFamily
            + QLatin1Char('|') + QString::number(style.fontSizePx)
            + QLatin1Char('|') + QString::number(style.maxWidth, 'g', 17)
            + QLatin1Char('|') + QString::number(style.dpiScale, 'g', 17);
        QImage renderedImage = mathCache_.value(cacheKey);
        if (renderedImage.isNull()) {
            const MathResult result = renderMath(source, style, display);
            if (!result.ok || result.image.isNull()) {
                // 渲染失败：保留 markdownrenderer 生成的原始样式文字，不显示破图
                if (irSourceIndex >= 0) {
                    QString original = stripIrMarkerAttr(m.captured(0));
                    const int openEnd = original.indexOf(QLatin1Char('>'));
                    if (openEnd >= 0) {
                        original.insert(openEnd + 1, irAnchorMarkup(irSourceIndex));
                    }
                    irMathFailureIndices_.insert(irSourceIndex);
                    out += original;
                } else {
                    out += m.captured(0);
                }
                continue;
            }
            renderedImage = result.image;
            if (mathCache_.size() >= 512) {
                mathCache_.clear();
            }
            mathCache_.insert(cacheKey, renderedImage);
        }
        if (irSourceIndex >= 0) {
            irMathImageIndices_.insert(irSourceIndex);
        }
        const qreal dpr = style.dpiScale;
        const int logicalW = qMax(1, qRound(renderedImage.width() / dpr));
        const int logicalH = qMax(1, qRound(renderedImage.height() / dpr));
        const QString keySource = (display ? QStringLiteral("D|") : QStringLiteral("I|")) + source
            + QLatin1Char('|') + style.foreground.name() + QLatin1Char('|') + style.fontFamily
            + QLatin1Char('|') + QString::number(style.fontSizePx) + QLatin1Char('|')
            + QString::number(style.maxWidth, 'g', 17) + QLatin1Char('|')
            + QString::number(dpr, 'g', 17) + QLatin1Char('|')
            + QString::number(logicalW) + QLatin1Char('x') + QString::number(logicalH);
        const QString key = QString::fromLatin1(
            QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex());
        const QString urlText = QStringLiteral("qingmo-math://") + key;
        if (resources) {
            resources->insert(QUrl(urlText), renderedImage);
        }
        const QString img = QStringLiteral(
            "<img src=\"%1\" width=\"%2\" height=\"%3\" alt=\"数学公式\" style=\"vertical-align:middle;\" />")
            .arg(urlText)
            .arg(logicalW)
            .arg(logicalH);
        if (display) {
            out += QStringLiteral("<p align=\"center\" style=\"margin-top:8px; margin-bottom:12px;\">")
                + img + QStringLiteral("</p>");
        } else {
            out += img;
        }
        previewHasMath_ = true;
    }
    out += html.mid(last);
    if (previewHasMath_) {
        mathMaxWidthUsed_ = resetTransientState ? baseStyle.maxWidth
                                                : qMax(mathMaxWidthUsed_, baseStyle.maxWidth);
    }
    return out;
}

void DocumentTab::openDiagramViewer(const QString& key)
{
    if (key.isEmpty()) {
        emit statusMessage(QStringLiteral("无法打开 Mermaid 图表：链接无效"));
        return;
    }
    QImage image;
    QString renderError;
    const QString source = diagramSources_.value(key);
    if (!source.isEmpty()) {
        MermaidStyle style;
        style.background = theme_.previewBg;
        style.text = theme_.previewText;
        style.muted = theme_.previewMuted;
        style.accent = theme_.accent;
        style.border = theme_.previewBorder;
        style.fontSizePx = qMax(12, qRound(previewFontPt_ * 96.0 / 72.0));
        style.scale = 3.0;
        style.maxWidth = 1200.0;
        const MermaidResult result = renderMermaidWithLimits(source, style);
        if (result.ok && !result.image.isNull() && isWithinPreviewImageLimits(result.image.size())) {
            image = result.image;
        } else {
            renderError = result.error;
        }
    }
    if (image.isNull()) {
        image = diagramCache_.value(key);
    }
    if (image.isNull()) {
        emit statusMessage(renderError.isEmpty()
                               ? QStringLiteral("无法打开 Mermaid 图表")
                               : QStringLiteral("无法打开 Mermaid 图表：%1").arg(renderError));
        return;
    }
    auto* viewer = new ImageViewerDialog(image, QStringLiteral("Mermaid 图表"), this);
    viewer->showImmersive();
}

void DocumentTab::openLocalImageViewer(const QString& src)
{
    const QString trimmed = src.trimmed();
    if (trimmed.isEmpty()) {
        emit statusMessage(QStringLiteral("无法打开图片：路径为空"));
        return;
    }
    QString path;
    if (trimmed.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        path = QUrl(trimmed).toLocalFile();
    } else {
        path = QUrl::fromPercentEncoding(trimmed.toUtf8());
    }
    if (path.isEmpty()) {
        emit statusMessage(QStringLiteral("无法打开图片：路径为空"));
        return;
    }
    if (!QDir::isAbsolutePath(path)) {
        path = QDir(baseDirectory()).absoluteFilePath(path);
    }
    path = QDir::cleanPath(path);
    const QFileInfo info(path);

    // 查看器与预览共用安全边界：规范化后必须位于文档目录内（拒绝外部绝对路径、../ 与越界符号链接），
    // 仅允许受支持的栅格格式，并执行 20MB / 单边 16384px / 总像素 64MP 上限预检。
    QString canonical;
    QString error;
    if (!resolvePreviewImagePath(path, baseDirectory(), false, &canonical, &error)
        || !precheckRasterImageFile(canonical, nullptr, &error)) {
        emit statusMessage(QStringLiteral("无法打开图片：%1").arg(error));
        return;
    }
    QImage image;
    if (!loadRasterImageFile(canonical, &image, &error) || image.isNull()) {
        emit statusMessage(QStringLiteral("无法打开图片：%1").arg(error));
        return;
    }
    auto* viewer = new ImageViewerDialog(image, info.fileName(), this);
    viewer->showImmersive();
}

QString DocumentTab::applyThemeTokens(QString html, QSet<QString>* allowedImagePaths) const
{
    // 主题结构后处理与导出共享（自动编号、胶囊标题、引用/代码块表格、全宽表格等）
    html = applyThemeHtmlStructure(html, theme_, previewFontPt_);
    // 预览图片安全净化：仅保留文档目录内合法相对栅格图片，其余替换为占位提示
    html = sanitizePreviewImages(html, allowedImagePaths);
    // 本地图片包裹为可点击链接（Mermaid 图表由 processDiagrams 另行包裹）
    const QString textColor = theme_.previewText.isValid() ? theme_.previewText.name()
                                                           : QStringLiteral("#1F2328");
    html = wrapLocalImagesInHtml(html, textColor);
    return html;
}

QString DocumentTab::sanitizePreviewImages(const QString& html, QSet<QString>* allowedImagePaths) const
{
    if (allowedImagePaths) {
        allowedImagePaths->clear();
    }
    const QString mutedColor = theme_.previewMuted.isValid() ? theme_.previewMuted.name()
                                                             : QStringLiteral("#6E7781");
    return sanitizePreviewImageTags(html, baseDirectory(), mutedColor, allowedImagePaths);
}

void DocumentTab::applyThemeDocumentColumn(QTextDocument* doc)
{
    qingmo::applyThemeDocumentColumn(doc, theme_, previewFontPt_);
}

qreal DocumentTab::diagramMaxWidth() const
{
    qreal available = 900.0;
    if (currentPreviewBackend_ == PreviewBackend::HighFidelity && hfPreview_ && hfPreview_->isVisible()
        && hfPreview_->width() > 80) {
        available = hfPreview_->width() - 60.0;
    } else if (preview_ && preview_->isVisible() && preview_->viewport()->width() > 80) {
        available = preview_->viewport()->width() - 60.0;
    }
    if (theme_.previewMaxColumns > 0) {
        const qreal emPx = previewFontPt_ * (96.0 / 72.0);
        available = qMin(available, theme_.previewMaxColumns * emPx);
    }
    return qBound(220.0, available, 1180.0);
}

void DocumentTab::handlePreviewViewportResized()
{
    if (!preview_ || previewPlaceholder_ || previewPaused_) {
        return;
    }
    applyThemeDocumentColumn(preview_->document());
    invalidateScrollSyncAnchors();
    if (irMode_ && hasActiveIrEdit()) {
        QTimer::singleShot(0, this, [this]() {
            if (irMode_ && hasActiveIrEdit()) {
                positionIrBlockEditor();
            }
        });
    }
    scheduleHighFidelityWidthRefreshIfNeeded();
    if ((diagramMaxWidthUsed_ > 0.0 || mathMaxWidthUsed_ > 0.0) && preview_->isVisible()
        && !previewTimer_.isActive()) {
        const qreal desired = diagramMaxWidth();
        const qreal used = qMax(diagramMaxWidthUsed_, mathMaxWidthUsed_);
        if (qAbs(desired - used) > 24.0) {
            previewTimer_.start();
        }
    }
    applyPendingLayoutRestore();
}

bool DocumentTab::eventFilter(QObject* watched, QEvent* event)
{
    if (preview_ && watched == preview_->viewport()) {
        if (event->type() == QEvent::Resize) {
            QTimer::singleShot(0, this, [this]() {
                handlePreviewViewportResized();
                if (irMode_ && hasActiveIrEdit()) {
                    positionIrBlockEditor();
                }
            });
        } else if (event->type() == QEvent::MouseButtonPress) {
            if (irMode_ && hasActiveIrEdit()
                && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
                QString err;
                if (!commitIrBlockEdit(&err)) {
                    if (!err.isEmpty()) {
                        emit statusMessage(err);
                    }
                }
                irSwallowClickRelease_ = true;
                return true;
            }
            irSwallowClickRelease_ = false;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            if (irSwallowClickRelease_) {
                irSwallowClickRelease_ = false;
                return true;
            }
        } else if (event->type() == QEvent::MouseMove) {
            updatePreviewLinkHover(static_cast<QMouseEvent*>(event)->pos());
        } else if (event->type() == QEvent::Leave) {
            clearPreviewLinkHover();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void DocumentTab::updatePreviewLinkHover(const QPoint& pos)
{
    if (!preview_) {
        return;
    }
    QTextDocument* doc = preview_->document();
    if (!doc || !preview_->viewport()->rect().contains(pos)) {
        clearPreviewLinkHover();
        return;
    }
    const QString href = preview_->anchorAt(pos);
    if (href.isEmpty()) {
        clearPreviewLinkHover();
        return;
    }
    const QTextCursor hoveredCursor = preview_->cursorForPosition(pos);
    const int posInDoc = hoveredCursor.position();
    const QTextBlock block = doc->findBlock(posInDoc);
    int start = -1;
    int length = 0;
    if (block.isValid()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) {
                continue;
            }
            if (posInDoc >= fragment.position() && posInDoc < fragment.position() + fragment.length()) {
                if (fragment.charFormat().anchorHref() == href) {
                    start = fragment.position();
                    length = fragment.length();
                }
                break;
            }
        }
    }
    if (start < 0) {
        clearPreviewLinkHover();
        return;
    }
    if (start == hoveredAnchorStart_ && length == hoveredAnchorLength_ && href == hoveredAnchorHref_) {
        return;
    }
    QTextEdit::ExtraSelection sel;
    sel.cursor = QTextCursor(doc);
    sel.cursor.setPosition(start);
    sel.cursor.setPosition(start + length, QTextCursor::KeepAnchor);
    QTextCharFormat fmt;
    QColor hoverBg = theme_.accent;
    hoverBg.setAlpha(theme_.dark ? 64 : 32);
    fmt.setBackground(hoverBg);
    if (!href.startsWith(QLatin1String("qingmo-task://"))
        && !href.startsWith(QLatin1String("qingmo-view://"))) {
        fmt.setUnderlineStyle(QTextCharFormat::SingleUnderline);
        fmt.setUnderlineColor(theme_.effectiveLinkUnderlineColor());
    }
    sel.format = fmt;
    preview_->setExtraSelections({sel});
    hoveredAnchorHref_ = href;
    hoveredAnchorStart_ = start;
    hoveredAnchorLength_ = length;
    preview_->viewport()->setCursor(Qt::PointingHandCursor);
}

void DocumentTab::clearPreviewLinkHover()
{
    if (!preview_) {
        return;
    }
    if (hoveredAnchorStart_ >= 0 || !hoveredAnchorHref_.isEmpty()) {
        preview_->setExtraSelections({});
    }
    hoveredAnchorHref_.clear();
    hoveredAnchorStart_ = -1;
    hoveredAnchorLength_ = 0;
    if (preview_->viewport()) {
        preview_->viewport()->unsetCursor();
    }
}

void DocumentTab::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    invalidateScrollSyncAnchors();
    QTimer::singleShot(0, this, [this]() {
        handlePreviewViewportResized();
        if (irMode_ && hasActiveIrEdit()) {
            positionIrBlockEditor();
        }
    });
}

void DocumentTab::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    hiddenByUser_ = false;
    if (buildPausedHidden_) {
        buildPausedHidden_ = false;
        if (buildDoc_) {
            // 隐藏期间已准备好分块：直接从当前位置继续，不重新解析/刷新预览
            previewDeferredHidden_ = false;
            const int total = buildChunks_.size();
            const int current = buildChunkIndex_;
            const int pct = total > 0 ? qMin(99, (100 * current) / total) : 0;
            if (previewLoadingOverlay_) {
                previewLoadingOverlay_->showProgress(
                    QStringLiteral("正在渲染预览 %1/%2").arg(current).arg(total), pct,
                    QStringLiteral("分块生成预览，界面保持可操作"));
            }
            buildTimer_.start();
            return;
        }
    }
    if (hfDeferredHidden_) {
        hfDeferredHidden_ = false;
        if (previewActive() && !loadingInProgress_ && editor_ && !editor_->document()->isEmpty()
            && !(loadInFlight_ && loadSourceCommitted_)) {
            refreshPreview(false);
        }
    }
    if (previewDeferredHidden_) {
        previewDeferredHidden_ = false;
        if (loadInFlight_ && loadSourceCommitted_) {
            // 加载会话仍在准备预览：不重新刷新，等待 onPreviewPrepared 完成交棒
            return;
        }
        if (previewActive() && !untitled_ && !filePath_.isEmpty() && !loadingInProgress_
            && editor_ && !editor_->document()->isEmpty()) {
            refreshPreview(false);
        }
    }
}

void DocumentTab::hideEvent(QHideEvent* event)
{
    if (hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err) && !err.isEmpty()) {
            emit statusMessage(err);
        }
    }
    hiddenByUser_ = true;
    if (loadInFlight_ && !loadSourceCommitted_) {
        // 读取/分片装入阶段隐藏标签：取消本次加载事务、回滚中间文档并发出完成信号
        cancelLoad();
    } else if (loadInFlight_ && loadSourceCommitted_) {
        // 源文档已提交、正在准备预览：不取消整个加载事务，延后到 showEvent 继续预览
        previewDeferredHidden_ = true;
        previewDirty_ = true;
    } else if (buildTimer_.isActive()) {
        // 已装入文档的后台标签：暂停真实分块，激活时从当前位置继续
        buildTimer_.stop();
        buildPausedHidden_ = true;
    }
    if (hfRenderInFlight_ && !loadPreviewBuildActive_ && !loadInFlight_) {
        // 高保真渲染进行中隐藏标签：取消本次渲染并延后到激活时重新刷新
        cancelHighFidelityRender();
        if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
            previewLoadingOverlay_->hideNow();
        }
        if (previewRenderingActive_) {
            previewRenderingActive_ = false;
            emit previewRenderingChanged(false);
        }
        previewDirty_ = true;
        hfDeferredHidden_ = true;
    }
    QWidget::hideEvent(event);
}

void DocumentTab::applyThemeDocumentFormatting(QTextDocument* doc)
{
    // 与 HTML/PDF 导出共享的主题文档格式（标题字号修正、代码块表格、公文缩进/两端对齐、链接与公式图片对齐）
    qingmo::applyThemeDocument(doc, theme_, previewFontPt_);
}

void DocumentTab::setPreviewFontSize(int pt)
{
    if (hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            emit statusMessage(err);
            cancelIrBlockEdit();
        }
    }
    previewFontPt_ = qBound(8, pt, 36);
    preview_->document()->setDefaultStyleSheet(previewStyleSheet());
    cancelIncrementalBuild();
    refreshPreview(false);
    updateIrEditorAppearance();
}

void DocumentTab::setPreviewVisible(bool visible)
{
    beginViewModeTransition();
    QScopeGuard guard([this]() { endViewModeTransition(); });
    if (irMode_) {
        if (visible) {
            return;
        }
        QString err;
        if (!setIrModeEnabled(false, &err)) {
            emit statusMessage(err);
            return;
        }
    }
    if (previewVisible_ == visible) {
        return;
    }
    applyPreviewVisible(visible);
}

void DocumentTab::setPreviewOnly(bool only)
{
    beginViewModeTransition();
    QScopeGuard guard([this]() { endViewModeTransition(); });
    if (irMode_) {
        QString err;
        if (hasActiveIrEdit() && !commitIrBlockEdit(&err)) {
            // 提交失败时中止切换并保留浮层，避免丢失未提交编辑
            if (!err.isEmpty()) {
                emit statusMessage(err);
            }
            return;
        }
        if (!setIrModeEnabled(false, &err)) {
            if (!err.isEmpty()) {
                emit statusMessage(err);
            }
            return;
        }
    }
    if (previewOnly_ == only) {
        return;
    }
    applyPreviewOnly(only);
}

void DocumentTab::applyPreviewVisible(bool visible)
{
    if (previewVisible_ == visible) {
        return;
    }
    if (!visible) {
        if (loadInFlight_) {
            // 切到纯源码模式：取消活跃加载事务，丢弃过期 worker 结果，不残留遮罩/中间文档
            cancelLoad();
        }
        // 隐藏预览（进入纯源码）前记录预览滚动比例，返回分屏时恢复
        savePreviewScrollRatioForModes();
        pendingLayoutRestoreRatio_ = -1.0;
        previewVisible_ = false;
        invalidateScrollSyncAnchors();
        if (previewOnly_) {
            // 全预览模式下预览始终保持可见；隐藏状态仅记录，退出全预览时生效
            if (previewContainer_) {
                previewContainer_->setVisible(true);
            }
            return;
        }
        if (previewContainer_) {
            previewContainer_->setVisible(false);
        } else if (preview_) {
            preview_->setVisible(false);
        }
        previewDirty_ = true;
        previewTimer_.stop();
        cancelIncrementalBuild();
        return;
    }

    previewVisible_ = true;
    invalidateScrollSyncAnchors();
    if (previewContainer_) {
        previewContainer_->setVisible(true);
    } else if (preview_) {
        preview_->setVisible(true);
    }
    if (previewOnly_) {
        return;
    }
    if (previewDirty_) {
        if (previewRestoreRatio_ >= 0.0) {
            pendingPreviewRestoreRatio_ = previewRestoreRatio_;
        }
        refreshPreview(false);
        applyPendingPreviewRatioIfAny();
    } else if (previewRestoreRatio_ >= 0.0 && preview_) {
        // 未触发重建时直接恢复滚动比例（隐藏期间布局可能改写滚动条值）
        pendingPreviewRestoreRatio_ = previewRestoreRatio_;
        applyPendingPreviewRatioIfAny();
    }
}

void DocumentTab::applyPreviewOnly(bool only)
{
    if (previewOnly_ == only) {
        return;
    }
    if (preview_ && previewSurfaceVisible()) {
        // 进入/离开全预览都会改变预览视口宽度，先记录当前滚动比例
        savePreviewScrollRatioForModes();
    }
    if (!only) {
        previewOnly_ = only;
        invalidateScrollSyncAnchors();
        if (editorSide_) {
            editorSide_->setVisible(true);
        }
        if (previewContainer_) {
            previewContainer_->setVisible(previewVisible_);
        } else if (preview_) {
            preview_->setVisible(previewVisible_);
        }
        if (!previewVisible_) {
            pendingLayoutRestoreRatio_ = -1.0;
            previewDirty_ = true;
            previewTimer_.stop();
            cancelIncrementalBuild();
        } else if (previewRestoreRatio_ >= 0.0) {
            restorePreviewRatioAfterLayout(previewRestoreRatio_);
        }
        if (editor_) {
            editor_->setFocus();
        }
        return;
    }

    const bool previewWasHidden = !previewSurfaceVisible();
    previewOnly_ = true;
    invalidateScrollSyncAnchors();
    if (editorSide_) {
        editorSide_->setVisible(false);
    }
    if (previewContainer_) {
        previewContainer_->setVisible(true);
    } else if (preview_) {
        preview_->setVisible(true);
    }
    if (previewWasHidden && previewRestoreRatio_ >= 0.0) {
        pendingPreviewRestoreRatio_ = previewRestoreRatio_;
    }
    if (previewDirty_ || previewPlaceholder_ || (preview_ && preview_->document()->isEmpty())) {
        refreshPreview(false);
        applyPendingPreviewRatioIfAny();
    } else if (pendingPreviewRestoreRatio_ >= 0.0) {
        applyPendingPreviewRatioIfAny();
    }
    if (previewRestoreRatio_ >= 0.0) {
        restorePreviewRatioAfterLayout(previewRestoreRatio_);
    }
}
bool DocumentTab::setViewMode(ViewMode mode, QString* reason)
{
    if (reason) {
        reason->clear();
    }
    beginViewModeTransition();
    QScopeGuard guard([this]() { endViewModeTransition(); });

    const ViewMode before = viewMode();
    if (mode == before) {
        return true;
    }

    auto fail = [reason](const QString& message) {
        if (reason) {
            *reason = message;
        }
        return false;
    };

    // 切换前提交活跃 IR 浮层；提交失败中止切换并保留浮层（不丢字）
    if (hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            return fail(err.isEmpty() ? QStringLiteral("无法提交当前块编辑，已取消模式切换") : err);
        }
        if (viewMode() == mode) {
            return true;
        }
    }

    // 离开 IR（提交成功后退出；失败保持原模式）
    if (irMode_) {
        QString err;
        if (!setIrModeEnabled(false, &err)) {
            return fail(err.isEmpty() ? QStringLiteral("无法退出即时渲染模式") : err);
        }
        if (viewMode() == mode) {
            return true;
        }
    }

    switch (mode) {
    case ViewMode::Ir: {
        QString why;
        if (!setIrModeEnabled(true, &why)) {
            // setIrModeEnabled 已发出 statusMessage，并恢复进入前状态
            if (reason) {
                *reason = why;
            }
            return false;
        }
        return true;
    }
    case ViewMode::Split:
        if (previewOnly_) {
            applyPreviewOnly(false);
        }
        applyPreviewVisible(true);
        if (editor_) {
            editor_->setFocus();
        }
        return true;
    case ViewMode::SourceOnly:
        if (previewOnly_) {
            applyPreviewOnly(false);
        }
        applyPreviewVisible(false);
        if (editor_) {
            editor_->setFocus();
        }
        return true;
    case ViewMode::PreviewOnly:
        applyPreviewOnly(true);
        return true;
    }
    return false;
}

DocumentTab::ViewMode DocumentTab::viewMode() const
{
    if (irMode_) {
        return ViewMode::Ir;
    }
    if (previewOnly_) {
        return ViewMode::PreviewOnly;
    }
    if (!previewVisible_) {
        return ViewMode::SourceOnly;
    }
    return ViewMode::Split;
}

bool DocumentTab::isSourceOnly() const
{
    return viewMode() == ViewMode::SourceOnly;
}

void DocumentTab::beginViewModeTransition()
{
    ++viewModeTransitionDepth_;
}

void DocumentTab::endViewModeTransition()
{
    if (viewModeTransitionDepth_ > 0) {
        --viewModeTransitionDepth_;
    }
    notifyViewModeChanged();
}

void DocumentTab::notifyViewModeChanged()
{
    if (viewModeTransitionDepth_ > 0) {
        return;
    }
    const ViewMode current = viewMode();
    if (current != lastNotifiedViewMode_) {
        lastNotifiedViewMode_ = current;
        emit viewModeChanged(current);
    }
}

void DocumentTab::savePreviewScrollRatioForModes()
{
    if (!preview_ || !previewSurfaceVisible()) {
        return;
    }
    QScrollBar* bar = activePreviewScrollBar();
    if (!bar) {
        return;
    }
    if (bar->maximum() > 0) {
        previewRestoreRatio_ = qBound(0.0, static_cast<double>(bar->value()) / bar->maximum(), 1.0);
    } else if (!previewPlaceholder_ && preview_->document() && !preview_->document()->isEmpty()) {
        previewRestoreRatio_ = 0.0;
    }
}

void DocumentTab::applyPendingPreviewRatioIfAny()
{
    if (pendingPreviewRestoreRatio_ < 0.0) {
        return;
    }
    const double ratio = qBound(0.0, pendingPreviewRestoreRatio_, 1.0);
    pendingPreviewRestoreRatio_ = -1.0;
    QScrollBar* bar = activePreviewScrollBar();
    if (!bar) {
        return;
    }
    if (bar->maximum() <= 0) {
        return;
    }
    setScrollBarValueProgrammatic(bar, qRound(ratio * bar->maximum()));
    ++previewScrollEpoch_;
    const quint64 restoreEpoch = previewScrollEpoch_;
    QTimer::singleShot(0, this, [this, ratio, restoreEpoch]() {
        if (previewScrollEpoch_ != restoreEpoch) {
            return;
        }
        QScrollBar* s = activePreviewScrollBar();
        if (s && s->maximum() > 0) {
            setScrollBarValueProgrammatic(s, qRound(ratio * s->maximum()));
        }
    });
}

void DocumentTab::applyPendingLayoutRestore()
{
    if (pendingLayoutRestoreRatio_ < 0.0 || !previewSurfaceVisible()) {
        return;
    }
    QScrollBar* bar = activePreviewScrollBar();
    if (!bar || bar->maximum() <= 0) {
        return;
    }
    setScrollBarValueProgrammatic(bar, qRound(pendingLayoutRestoreRatio_ * bar->maximum()));
}

void DocumentTab::restorePreviewRatioAfterLayout(double ratio)
{
    if (ratio < 0.0 || !previewSurfaceVisible()) {
        return;
    }
    pendingLayoutRestoreRatio_ = qBound(0.0, ratio, 1.0);
    applyPendingLayoutRestore();
    QTimer::singleShot(0, this, [this]() { applyPendingLayoutRestore(); });
    QTimer::singleShot(30, this, [this]() {
        applyPendingLayoutRestore();
        pendingLayoutRestoreRatio_ = -1.0;
    });
}

void DocumentTab::scrollPreviewToHeading(int headingIndex, int level, const QString& text)
{
    if (!previewActive() || previewPaused_) {
        pendingHeading_.active = false;
        return;
    }
    pendingHeading_.active = true;
    pendingHeading_.index = headingIndex;
    pendingHeading_.level = level;
    pendingHeading_.text = text;
    // 分块渲染进行中：等新预览文档完成后自动定位；当前已就绪则立即定位
    if (!buildDoc_) {
        applyPendingPreviewScroll();
    }
}

void DocumentTab::applyPendingPreviewScroll()
{
    if (!pendingHeading_.active || buildDoc_ || previewPlaceholder_ || previewPaused_) {
        return;
    }
    if (currentPreviewBackend_ == PreviewBackend::HighFidelity && hfPreview_) {
        if (!hfPreview_->hasRenderResult()) {
            // 高保真结果尚未就绪：保留待定位标题，渲染成功后由回调再次应用，避免误用旧 QText 文档清空请求
            return;
        }
        pendingHeading_.active = false;
        const QVector<Heading> headings = headingCacheValid_ ? headingCache_
                                                             : extractHeadings(editor_->toPlainText());
        const int headingCount = qMax(1, headings.size());
        const int idx = qBound(0, pendingHeading_.index, headingCount - 1);
        const int sourceBlocks = qMax(1, editor_->blockCount());
        int sourceLine = 0;
        if (!headings.isEmpty()) {
            sourceLine = qBound(0, headings.at(qMin(idx, headings.size() - 1)).line, sourceBlocks - 1);
        }
        const qreal ratio = static_cast<qreal>(sourceLine) / qMax(1, sourceBlocks - 1);
        const int target = qRound(ratio * hfPreview_->scrollMaximum());
        {
            BoolGuard guard(scrollSyncing_, true);
            hfPreview_->scrollToPosition(target);
            lastPreviewScrollValue_ = hfPreview_->scrollValue();
        }
        ++previewScrollEpoch_;
        return;
    }
    QTextDocument* doc = preview_->document();
    if (!doc) {
        pendingHeading_.active = false;
        return;
    }

    QVector<QTextBlock> headingBlocks;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() > 0) {
            headingBlocks.append(b);
        }
    }
    if (headingBlocks.isEmpty()) {
        pendingHeading_.active = false;
        return;
    }

    const int idx = qBound(0, pendingHeading_.index, headingBlocks.size() - 1);
    QTextBlock target;
    // 1) 源标题序号与预览标题序号通常一一对应
    // 2) 顺序对不上（源文含 Setext 标题等）时按级别 + 文本查找
    const int match = findPreviewHeadingIndex(headingBlocks, pendingHeading_.index,
                                              pendingHeading_.level, pendingHeading_.text);
    if (match >= 0) {
        target = headingBlocks.at(match);
    }
    // 3) 兜底：同序号/夹紧到最后一个标题
    if (!target.isValid()) {
        target = headingBlocks.at(idx);
    }
    pendingHeading_.active = false;

    BoolGuard guard(scrollSyncing_, true);
    QTextCursor cursor(target);
    preview_->setTextCursor(cursor);
    preview_->ensureCursorVisible();
    QScrollBar* sb = preview_->verticalScrollBar();
    const QRect cr = preview_->cursorRect();
    if (cr.isValid() && preview_->viewport()->height() > 0) {
        // 让目标标题落在预览区上部约 18% 位置
        const int desiredTop = qMax(16, preview_->viewport()->height() / 5);
        const int delta = cr.top() - desiredTop;
        sb->setValue(qBound(0, sb->value() + delta, sb->maximum()));
    }
    lastPreviewScrollValue_ = sb->value();
    ++previewScrollEpoch_;
}

void DocumentTab::setVerticalSplit(bool vertical)
{
    verticalSplit_ = vertical;
    splitter_->setOrientation(vertical ? Qt::Vertical : Qt::Horizontal);
    invalidateScrollSyncAnchors();
}

void DocumentTab::setLineWrapEnabled(bool wrap)
{
    editor_->setLineWrapEnabled(wrap);
    invalidateScrollSyncAnchors();
}

QString DocumentTab::displayName() const
{
    if (untitled_ || filePath_.isEmpty()) {
        return QStringLiteral("未命名");
    }
    return QFileInfo(filePath_).fileName();
}

QString DocumentTab::metaLabel() const
{
    QString label = encodingName(meta_.encoding) + QStringLiteral(" · ") + eolLabel(meta_.eol);
    if (meta_.mixedEol) {
        label += QStringLiteral("（混合）");
    }
    return label;
}

bool DocumentTab::isModified() const
{
    return editor_->document()->isModified();
}

bool DocumentTab::autoPreviewAllowed() const
{
    return editor_->document()->characterCount() <= kAutoPreviewMaxChars;
}

QString DocumentTab::baseDirectory() const
{
    return (untitled_ || filePath_.isEmpty()) ? QDir::currentPath()
                                              : QFileInfo(filePath_).absolutePath();
}

void DocumentTab::updateLargeFilePolicy(bool freshDocument)
{
    const int chars = editor_->document()->characterCount();
    const bool wantHighlighter = chars <= kHighlighterMaxChars;
    if (wantHighlighter != highlighterAttached_) {
        highlighterAttached_ = wantHighlighter;
        // 不销毁/重绑 QSyntaxHighlighter（setDocument(nullptr) 实测会卡死），只切换开关。
        // 刚 setPlainText 的大文档没有旧格式，无需整篇 rehighlight。
        highlighter_->setActive(wantHighlighter, !(freshDocument && !wantHighlighter));
    }
}

void DocumentTab::showPreviewPausedNotice()
{
    cancelHighFidelityRender();
    showQTextDocumentBackend();
    clearPreviewLinkHover();
    previewPaused_ = true;
    previewPlaceholder_ = true;
    previewDirty_ = false;
    previewStyledTheme_ = theme_;
    diagramSources_.clear();
    {
        BoolGuard guard(scrollSyncing_, true);
        preview_->setHtml(QStringLiteral(
                              "<div style=\"color:%1; margin-top:40px;\">"
                              "<p style=\"font-size:13pt;\">文件超大，已暂停自动预览</p>"
                              "<p>当前文档约 %2 个字符（上限 %3 万字符）。编辑与保存不受影响，按 F5 可手动渲染预览。</p>"
                              "</div>")
                              .arg(theme_.previewMuted.name())
                              .arg(editor_->document()->characterCount())
                              .arg(kAutoPreviewMaxChars / 10000));
        invalidateScrollSyncAnchors();
    }
    emit statusMessage(QStringLiteral("超大文件：已暂停自动预览（F5 手动渲染）"));
}

void DocumentTab::showPreviewRenderingNotice()
{
    cancelHighFidelityRender();
    showQTextDocumentBackend();
    clearPreviewLinkHover();
    previewPlaceholder_ = true;
    previewStyledTheme_ = theme_;
    diagramSources_.clear();
    {
        BoolGuard guard(scrollSyncing_, true);
        preview_->setHtml(QStringLiteral(
                              "<div style=\"color:%1; margin-top:40px;\">"
                              "<p style=\"font-size:13pt;\">正在渲染预览…</p>"
                              "<p>当前文档约 %2 个字符，将分块生成，界面保持可操作。</p>"
                              "</div>")
                              .arg(theme_.previewMuted.name())
                              .arg(editor_->document()->characterCount()));
        invalidateScrollSyncAnchors();
    }
}

void DocumentTab::onTextChanged()
{
    if (loadingInProgress_) {
        return;
    }
    if (loadInFlight_) {
        // 编辑打断加载：取消当前加载纪元并丢弃过期 worker 结果
        cancelLoad();
    } else if (loadSessionActive_ && !loadHandoffDone_) {
        loadSessionActive_ = false;
    }
    loadTextFromMeta_ = false;
    invalidateScrollSyncAnchors();
    irModelDirty_ = true;
    const int chars = editor_->document()->characterCount();

    // 高亮器阈值只在跨越阈值时切换，避免每次输入都检查
    const bool wantHighlighter = chars <= kHighlighterMaxChars;
    if (wantHighlighter != highlighterAttached_) {
        updateLargeFilePolicy();
    }

    // 文本变了：放弃正在进行的旧预览分块渲染
    cancelIncrementalBuild();
    pendingHeading_.active = false;

    if (irMode_) {
        if (chars <= kInlineEditMaxChars + 1024) {
            refreshIrModel();
        }
        if (chars <= kAutoPreviewMaxChars) {
            previewPaused_ = false;
            previewTimer_.setInterval(160);
            previewTimer_.start();
        } else if (!previewPaused_) {
            showPreviewPausedNotice();
        }
        analysisTimer_.start();
        return;
    }

    if (!previewActive()) {
        previewDirty_ = true;
    } else if (chars <= kAutoPreviewMaxChars) {
        previewPaused_ = false;
        // 大文档用稍长的防抖，连续输入不触发重复渲染
        previewTimer_.setInterval(chars <= kSyncPreviewMaxChars ? 160 : 320);
        previewTimer_.start();
    } else if (!previewPaused_) {
        showPreviewPausedNotice();
    }
    analysisTimer_.start();
}

void DocumentTab::onPreviewTimeout()
{
    if (loadingInProgress_) {
        return;
    }
    if (irMode_ && hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            if (!err.isEmpty()) {
                emit statusMessage(err);
            }
            return;
        }
    }
    updatePreviewInternal(false);
}

void DocumentTab::onAnalysisTimeout()
{
    refreshAnalysis();
}

void DocumentTab::onBuildChunk()
{
    if (!buildDoc_) {
        buildTimer_.stop();
        return;
    }
    if (hiddenByUser_) {
        // 后台/隐藏标签暂停真实分块，激活时从当前位置继续
        buildTimer_.stop();
        buildPausedHidden_ = true;
        return;
    }
    QElapsedTimer budget;
    budget.start();
    QTextCursor cursor(buildDoc_);
    cursor.movePosition(QTextCursor::End);
    int inserted = 0;
    while (buildChunkIndex_ < buildChunks_.size()) {
        // 单个大块 insertHtml 自身可能耗十几毫秒：首块后若已超出短预算立即让出事件循环
        if (inserted > 0 && budget.elapsed() >= 4) {
            break;
        }
        // 在已有内容后插入新片段前先另起一段；若分片以标题开头，预置标题块格式
        // 以抵消 QTextCursor 插入首块继承当前块格式的行为（避免分片起点标题退化为正文）。
        const int chunkNumber = buildChunkIndex_++;
        QString chunk = buildChunks_.at(chunkNumber);
        if (buildProcessMediaPerChunk_) {
            QHash<QUrl, QImage> chunkResources;
            const bool resetMediaState = buildMediaFirstChunk_;
            buildMediaFirstChunk_ = false;
            chunk = processMath(processDiagrams(chunk, &chunkResources, resetMediaState),
                                &chunkResources, resetMediaState);
            for (auto it = chunkResources.constBegin(); it != chunkResources.constEnd(); ++it) {
                if (buildAddedResources_.contains(it.key())) {
                    continue;
                }
                buildAddedResources_.insert(it.key());
                buildDoc_->addResource(QTextDocument::ImageResource, it.key(), it.value());
            }
        }
        if (chunkNumber > 0) {
            int pos = 0;
            while (pos < chunk.size() && chunk.at(pos).isSpace()) {
                ++pos;
            }
            int headingLevel = 0;
            if (pos + 2 < chunk.size() && chunk.at(pos) == QLatin1Char('<')
                && (chunk.at(pos + 1) == QLatin1Char('h') || chunk.at(pos + 1) == QLatin1Char('H'))
                && chunk.at(pos + 2).isDigit()) {
                const int level = chunk.at(pos + 2).digitValue();
                if (level >= 1 && level <= 6) {
                    headingLevel = level;
                }
            }
            QTextBlockFormat blockFormat;
            if (headingLevel > 0) {
                blockFormat.setHeadingLevel(headingLevel);
            }
            cursor.insertBlock(blockFormat);
        }
        cursor.insertHtml(chunk);
        ++inserted;
    }
    if (buildChunkIndex_ >= buildChunks_.size()) {
        finishIncrementalBuild();
        return;
    }
    const int total = buildChunks_.size();
    const int current = buildChunkIndex_;
    const int pct = total > 0 ? qMin(99, (100 * current) / total) : 0;
    if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
        previewLoadingOverlay_->showProgress(
            QStringLiteral("正在渲染预览 %1/%2").arg(current).arg(total), pct,
            QStringLiteral("分块生成预览，界面保持可操作"));
    }
    emit previewProgressChanged(pct, current, total);
    if (pct >= lastReportedProgress_ + 10) {
        lastReportedProgress_ = pct;
        emit statusMessage(QStringLiteral("正在渲染预览… %1%").arg(pct));
    }
}

void DocumentTab::refreshAnalysis()
{
    const int chars = editor_->document()->characterCount();
    if (chars > kAnalysisMaxChars) {
        // 超大文档不复制全文：只取行数 / 字符数
        Stats stats;
        stats.lines = editor_->blockCount();
        stats.chars = qMax(0, chars - 1);
        stats.wordsComputed = false;
        headingCache_.clear();
        headingCacheRevision_ = editor_->document()->revision();
        headingCacheValid_ = true;
        emit statsChanged(stats);
        emit headingsChanged(QVector<Heading>());
        return;
    }
    const QString text = editor_->toPlainText();
    const Stats stats = computeStats(text);
    const QVector<Heading> headings = extractHeadings(text);
    headingCache_ = headings;
    headingCacheRevision_ = editor_->document()->revision();
    headingCacheValid_ = true;
    emit statsChanged(stats);
    emit headingsChanged(headings);
}

void DocumentTab::refreshPreview(bool manual)
{
    if (irMode_ && hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            if (!err.isEmpty()) {
                emit statusMessage(err);
            }
            return;
        }
    }
    previewDirty_ = false;
    if (!manual && !autoPreviewAllowed()) {
        showPreviewPausedNotice();
        return;
    }
    if (!manual && !previewActive()) {
        previewDirty_ = true;
        return;
    }
    updatePreviewInternal(manual);
}

void DocumentTab::updatePreviewInternal(bool manual)
{
    if (irMode_) {
        previewTimer_.stop();
        if (!rebuildIrPreview()) {
            const QString err = irLastBuildError_.isEmpty()
                ? QStringLiteral("无法建立即时渲染预览映射")
                : irLastBuildError_;
            emit statusMessage(err + QStringLiteral("，已退出即时渲染模式"));
            leaveIrModeInternal();
            if (manual) {
                emit statusMessage(QStringLiteral("预览已刷新"));
            }
            return;
        }
        if (manual) {
            emit statusMessage(QStringLiteral("预览已刷新"));
        }
        return;
    }
    previewPaused_ = false;
    const int chars = editor_->document()->characterCount();

    if (chars > kSyncPreviewMaxChars) {
        startIncrementalPreview(manual);
        return;
    }

    cancelIncrementalBuild();

    // 保留预览滚动位置（按比例）；模式切换恢复优先使用隐藏前记录的比例
    const QScrollBar* sb = activePreviewScrollBar();
    const int oldValue = sb ? sb->value() : 0;
    const int oldMax = sb ? sb->maximum() : 0;
    double ratio = oldMax > 0 ? static_cast<double>(oldValue) / oldMax : 0.0;
    if (pendingPreviewRestoreRatio_ >= 0.0) {
        ratio = qBound(0.0, pendingPreviewRestoreRatio_, 1.0);
        pendingPreviewRestoreRatio_ = -1.0;
    }

    const QString text = editor_->toPlainText();
    const bool useHf = highFidelityEnabled_ && shouldUseHighFidelityPreview(text, appearance_.customCss)
        && highFidelityContentKey(text) != hfFallbackKey_;
    if (!useHf) {
        applyQTextPreviewSync(text, manual, ratio);
        return;
    }
    if (hiddenByUser_) {
        // 后台/隐藏标签：不启动高保真渲染，激活时再按要求刷新
        previewDirty_ = true;
        hfDeferredHidden_ = true;
        return;
    }

    // 复用 Markdown→HTML 入口；高保真后端保留 md4c 原始 HTML 输出（跳过 Qt 降级重写），
    // 由主题 CSS + 默认 CSS 渲染，并最终经 HighFidelityHtmlRenderer::sanitizeHtml 安全清洗。
    const QString renderSource = preprocessEmbeds(text);
    QHash<QUrl, QImage> resources;
    QSet<QString> allowedImagePaths;
    RenderOptions renderOptions;
    renderOptions.linkTaskCheckboxes = true;
    renderOptions.darkTheme = theme_.dark;
    renderOptions.preserveRawHtml = true;
    QString html = renderMarkdownToHtml(renderSource, renderOptions);
    html = sanitizePreviewImages(html, &allowedImagePaths);
    const QString textColor = theme_.previewText.isValid() ? theme_.previewText.name()
                                                           : QStringLiteral("#1F2328");
    html = wrapLocalImagesInHtml(html, textColor);
    html = styleTaskAnchorsForHighFidelity(html, theme_);
    html = processMath(processDiagrams(html, &resources), &resources);

    const QHash<QString, QImage> embedded = embeddedImagesFromResources(resources);
    const qreal scale = hfPreview_ ? qBound<qreal>(1.0, hfPreview_->devicePixelRatioF(), 2.0) : 1.0;
    const int renderWidth = highFidelityRenderWidth();
    const int viewportHeight = hfPreview_ ? qMax(200, hfPreview_->viewport()->height()) : 800;
    const HighFidelityRenderOptions options = buildHighFidelityOptions(
        theme_, appearance_, previewFontPt_, previewPageMargin(), baseDirectory(), renderWidth,
        viewportHeight, scale, embedded, highFidelityExtraCss());

    hfPendingScrollRatio_ = ratio;
    hfPendingManual_ = manual;
    hfPendingLoadOwned_ = false;
    hfPendingIncremental_ = false;
    hfPendingPreserveRatio_ = false;
    hfPendingFallbackKey_ = highFidelityContentKey(text);
    hfLastRenderWidth_ = options.width;
    hfRenderTheme_ = theme_;
    hfRenderInFlight_ = true;
    const quint64 epoch = ++hfRenderEpoch_;
    const std::shared_ptr<std::atomic_bool> token = std::make_shared<std::atomic_bool>(false);
    hfRenderCancel_ = token;

    previewRenderingActive_ = true;
    if (previewLoadingOverlay_) {
        previewLoadingOverlay_->showIndeterminate(QStringLiteral("正在渲染高保真预览…"),
                                                  QStringLiteral("正在排版并绘制高保真预览"));
    }
    emit previewRenderingChanged(true);

    auto* watcher = new QFutureWatcher<HighFidelityRenderResult>(this);
    connect(watcher, &QFutureWatcher<HighFidelityRenderResult>::finished, this,
            [this, watcher, epoch, token]() {
                const HighFidelityRenderResult result = watcher->result();
                watcher->deleteLater();
                if (epoch != hfRenderEpoch_ || !hfRenderInFlight_ || (token && token->load())) {
                    return;
                }
                hfRenderInFlight_ = false;
                hfRenderCancel_.reset();
                if (result.ok && !result.image.isNull()) {
                    applyHighFidelityRenderSuccess(result, hfPendingScrollRatio_);
                    const bool wasRendering = previewRenderingActive_;
                    if (wasRendering) {
                        previewRenderingActive_ = false;
                        emit previewRenderingChanged(false);
                    }
                    if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
                        previewLoadingOverlay_->showCompleted(QStringLiteral("预览已就绪"),
                                                              QStringLiteral("高保真预览渲染完成"));
                    }
                    if (hfPendingManual_) {
                        emit statusMessage(QStringLiteral("预览已刷新"));
                    }
                    hfPendingManual_ = false;
                    scheduleHighFidelityWidthRefreshIfNeeded();
                } else {
                    const QString error = result.error.isEmpty() ? QStringLiteral("高保真渲染失败")
                                                                 : result.error;
                    hfLastError_ = error;
                    hfFallbackKey_ = hfPendingFallbackKey_;
                    emit statusMessage(QStringLiteral("高保真预览不可用，已回退兼容渲染：%1").arg(error));
                    const double fallbackRatio = hfPendingScrollRatio_;
                    applyQTextPreviewSync(editor_ ? editor_->toPlainText() : QString(), false,
                                          fallbackRatio);
                    if (previewRenderingActive_) {
                        previewRenderingActive_ = false;
                        emit previewRenderingChanged(false);
                    }
                    if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
                        previewLoadingOverlay_->showCompleted(QStringLiteral("预览已就绪"),
                                                              QStringLiteral("已回退兼容渲染"));
                    }
                    hfPendingManual_ = false;
                }
            });
    QThreadPool* pool = previewPrepPool_ ? previewPrepPool_ : QThreadPool::globalInstance();
    watcher->setFuture(QtConcurrent::run(pool, [html, options, token]() {
        if (token && token->load()) {
            HighFidelityRenderResult canceled;
            canceled.error = QStringLiteral("已取消");
            return canceled;
        }
        return HighFidelityHtmlRenderer::renderHtml(html, options);
    }));
}

void DocumentTab::applyQTextPreviewSync(const QString& text, bool manual, double scrollRatio)
{
    cancelHighFidelityRender();
    showQTextDocumentBackend();
    const QString renderSource = preprocessEmbeds(text);
    QHash<QUrl, QImage> resources;
    QSet<QString> allowedImagePaths;
    RenderOptions renderOptions;
    renderOptions.linkTaskCheckboxes = true;
    renderOptions.darkTheme = theme_.dark;
    const QString html = processMath(
        processDiagrams(
            applyThemeTokens(renderMarkdownToHtml(renderSource, renderOptions), &allowedImagePaths),
            &resources),
        &resources);

    // 每次同步刷新重建 QTextDocument，确保上一轮图表/公式 ImageResource 被释放，避免长会话内存累积
    clearPreviewLinkHover();
    const QString baseDir = baseDirectory();
    QTextDocument* doc = new PreviewDocument(baseDir, allowedImagePaths, preview_);
    doc->setUndoRedoEnabled(false);
    doc->setDocumentMargin(previewPageMargin());
    doc->setDefaultStyleSheet(previewStyleSheet());
    for (auto it = resources.constBegin(); it != resources.constEnd(); ++it) {
        doc->addResource(QTextDocument::ImageResource, it.key(), it.value());
    }
    doc->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
    {
        BoolGuard guard(scrollSyncing_, true);
        doc->setHtml(html);
        QPointer<QTextDocument> oldDoc = preview_->document();
        preview_->setDocument(doc);
        // 旧文档若挂在 preview_ 下不会被 setDocument 自动释放，手动删除以释放上一轮图片资源
        if (!oldDoc.isNull() && oldDoc.data() != doc) {
            delete oldDoc.data();
        }
        applyThemeDocumentFormatting(doc);
        doc->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
        previewPlaceholder_ = false;
        previewPaused_ = false;
        previewDirty_ = false;
        previewStyledTheme_ = theme_;
        invalidateScrollSyncAnchors();

        QScrollBar* newSb = preview_->verticalScrollBar();
        newSb->setValue(static_cast<int>(scrollRatio * newSb->maximum()));
        lastPreviewScrollValue_ = newSb->value();
    }
    // 布局延迟一帧后再次校正（若期间用户滚动或同步已改变位置，则不覆盖）
    const quint64 restoreEpoch = previewScrollEpoch_;
    QTimer::singleShot(0, this, [this, scrollRatio, restoreEpoch]() {
        if (previewScrollEpoch_ != restoreEpoch || currentPreviewBackend_ != PreviewBackend::QTextDocument) {
            return;
        }
        QScrollBar* s = preview_ ? preview_->verticalScrollBar() : nullptr;
        if (s && s->maximum() > 0) {
            setScrollBarValueProgrammatic(s, static_cast<int>(scrollRatio * s->maximum()));
        }
    });

    if (pendingHeading_.active) {
        applyPendingPreviewScroll();
    }
    if (manual) {
        emit statusMessage(QStringLiteral("预览已刷新"));
    }
}

void DocumentTab::startIncrementalPreview(bool manual)
{
    // 仅由 completeSourcePhase（或其触发的加载会话重渲染）显式开启加载归属；
    // 读取/装入阶段对旧文档的 refreshPreview 不会被误判为加载会话交棒。
    const bool loadMode = pendingLoadPreviewPrep_;
    cancelIncrementalBuild();
    if (!manual && !previewActive()) {
        previewDirty_ = true;
        return;
    }
    const int chars = editor_->document()->characterCount();
    if (!manual && chars > kAutoPreviewMaxChars) {
        showPreviewPausedNotice();
        return;
    }

    const QString text = (loadMode && loadTextFromMeta_ && !meta_.text.isEmpty())
                             ? meta_.text
                             : editor_->toPlainText();
    const QString renderSource = preprocessEmbeds(text);
    const bool wantHighFidelity = highFidelityEnabled_
        && shouldUseHighFidelityPreview(text, appearance_.customCss)
        && highFidelityContentKey(text) != hfFallbackKey_;
    if (wantHighFidelity && hiddenByUser_ && !loadMode) {
        // 后台/隐藏标签：不启动高保真渲染，激活时再按要求刷新
        previewDirty_ = true;
        hfDeferredHidden_ = true;
        return;
    }
    buildHighFidelity_ = wantHighFidelity;
    buildHighFidelityKey_ = highFidelityContentKey(text);

    previewPaused_ = false;
    previewTimer_.stop();
    // 首次打开（当前是占位提示）时先显示渲染中提示；编辑已有内容时保留旧预览直到新文档完成
    if (previewPlaceholder_) {
        showPreviewRenderingNotice();
        buildHighFidelity_ = wantHighFidelity;
    }

    // 非加载路径：预览区胶囊先进入不确定准备态；加载路径由主遮罩覆盖到交棒时再显示胶囊
    previewRenderingActive_ = true;
    if (!loadOverlayActive_ && previewLoadingOverlay_) {
        // 没有主遮罩覆盖准备阶段时（例如 64K–128K 字符文档），仍显示预览胶囊真实进度
        previewLoadingOverlay_->showIndeterminate(
            wantHighFidelity ? QStringLiteral("正在准备高保真预览…") : QStringLiteral("正在准备预览…"),
            wantHighFidelity ? QStringLiteral("正在解析 Markdown 并准备高保真渲染")
                             : QStringLiteral("正在解析 Markdown 并生成预览内容"));
    }
    emit previewRenderingChanged(true);

    const QScrollBar* sb = activePreviewScrollBar();
    double scrollRatio = (sb && sb->maximum() > 0)
                             ? static_cast<double>(sb->value()) / sb->maximum()
                             : 0.0;
    buildPreserveRatio_ = false;
    if (pendingPreviewRestoreRatio_ >= 0.0) {
        scrollRatio = qBound(0.0, pendingPreviewRestoreRatio_, 1.0);
        pendingPreviewRestoreRatio_ = -1.0;
        buildPreserveRatio_ = true;
    }
    buildScrollRatio_ = scrollRatio;
    buildChunkIndex_ = 0;
    buildManual_ = manual;
    lastReportedProgress_ = 0;
    buildPausedHidden_ = false;

    previewPrepCancel_ = std::make_shared<std::atomic_bool>(false);
    const std::shared_ptr<std::atomic_bool> token = previewPrepCancel_;
    const quint64 prepEpoch = buildEpoch_;
    previewPrepInFlight_ = true;
    previewPrepEpoch_ = prepEpoch;
    previewPrepIsLoad_ = loadMode;

    const Theme themeCopy = theme_;
    const int fontPt = previewFontPt_;
    const QString baseDir = baseDirectory();
    RenderOptions renderOptions;
    renderOptions.linkTaskCheckboxes = true;
    renderOptions.darkTheme = themeCopy.dark;
    renderOptions.preserveRawHtml = wantHighFidelity;

    auto* watcher = new QFutureWatcher<PreviewPrepResult>(this);
    connect(watcher, &QFutureWatcher<PreviewPrepResult>::finished, this,
            [this, watcher, prepEpoch]() {
                const PreviewPrepResult result = watcher->result();
                watcher->deleteLater();
                if (prepEpoch != buildEpoch_ || !previewPrepInFlight_) {
                    return;
                }
                onPreviewPrepared(prepEpoch, result.html, result.allowedImagePaths);
            });
    QThreadPool* prepPool = previewPrepPool_ ? previewPrepPool_ : QThreadPool::globalInstance();
    watcher->setFuture(QtConcurrent::run(
        prepPool,
        [renderSource, renderOptions, themeCopy, fontPt, baseDir, token, wantHighFidelity]() {
            PreviewPrepResult result;
            if (token && token->load()) {
                return result;
            }
            QString html = renderMarkdownToHtml(renderSource, renderOptions);
            if (token && token->load()) {
                return PreviewPrepResult();
            }
            if (!wantHighFidelity) {
                html = applyThemeHtmlStructure(html, themeCopy, fontPt);
            }
            QSet<QString> allowed;
            const QString mutedColor = themeCopy.previewMuted.isValid()
                ? themeCopy.previewMuted.name()
                : QStringLiteral("#6E7781");
            html = sanitizePreviewImageTags(html, baseDir, mutedColor, &allowed);
            const QString textColor = themeCopy.previewText.isValid()
                ? themeCopy.previewText.name()
                : QStringLiteral("#1F2328");
            html = wrapLocalImagesInHtml(html, textColor);
            if (wantHighFidelity) {
                html = styleTaskAnchorsForHighFidelity(html, themeCopy);
            }
            result.html = html;
            result.allowedImagePaths = allowed;
            return result;
        }));
}

void DocumentTab::onPreviewPrepared(quint64 epoch, const QString& htmlIn,
                                    const QSet<QString>& allowedImagePaths)
{
    if (epoch != buildEpoch_ || !previewPrepInFlight_) {
        return;
    }
    previewPrepInFlight_ = false;
    const bool loadPrep = previewPrepIsLoad_;
    previewPrepIsLoad_ = false;

    QHash<QUrl, QImage> resources;
    buildProcessMediaPerChunk_ = false;
    buildMediaFirstChunk_ = false;

    if (loadPrep && loadInFlight_ && !loadHandoffDone_) {
        // 真实准备完成：交棒预览胶囊，主遮罩在此之后才淡出隐藏
        loadInFlight_ = false;
        loadHandoffDone_ = true;
        pendingLoadPreviewPrep_ = false;
        loadPreviewBuildActive_ = true;
        emitLoadStage(LoadStage::FillingPreview, QStringLiteral("正在渲染预览"));
        finishLoadOverlay(true);
        maybeEmitLoadFinished(true, QString());
    } else if (loadPrep) {
        // 已收尾/过期的加载准备结果：不再交棒或重复发完成信号
        pendingLoadPreviewPrep_ = false;
    }

    if (hiddenByUser_ && !loadPrep) {
        // 后台标签在准备阶段被隐藏：不继续启动高保真渲染/分块构建，显示时再刷新
        buildHighFidelity_ = false;
        if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
            previewLoadingOverlay_->hideNow();
        }
        if (previewRenderingActive_) {
            previewRenderingActive_ = false;
            emit previewRenderingChanged(false);
        }
        previewDirty_ = true;
        hfDeferredHidden_ = true;
        return;
    }

    if (buildHighFidelity_) {
        const QString html = processMath(processDiagrams(htmlIn, &resources), &resources);
        buildHighFidelity_ = false;
        startHighFidelityIncremental(html, resources, allowedImagePaths);
        return;
    }

    // 非高保真增量路径：原始 HTML 分块，图表/公式在 onBuildChunk 中逐块渲染并让出事件循环，
    // 避免超大文档（大量公式/图表）在单次 GUI 调用里同步阻塞。
    buildProcessMediaPerChunk_ = true;
    buildMediaFirstChunk_ = true;
    buildAddedResources_.clear();
    buildChunks_ = splitHtmlTopLevel(htmlIn, kPreviewChunkChars);
    buildChunkIndex_ = 0;

    const QString baseDir = baseDirectory();
    buildDoc_ = new PreviewDocument(baseDir, allowedImagePaths, this);
    buildDoc_->setUndoRedoEnabled(false);
    buildDoc_->setDocumentMargin(previewPageMargin());
    buildDoc_->setDefaultStyleSheet(previewStyleSheet());
    buildDoc_->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
    for (auto it = resources.constBegin(); it != resources.constEnd(); ++it) {
        buildAddedResources_.insert(it.key());
        buildDoc_->addResource(QTextDocument::ImageResource, it.key(), it.value());
    }

    if (buildChunks_.isEmpty()) {
        finishIncrementalBuild();
        return;
    }
    const int totalChunks = buildChunks_.size();
    if (previewLoadingOverlay_) {
        if (hiddenByUser_) {
            previewLoadingOverlay_->hideNow();
        } else {
            previewLoadingOverlay_->showProgress(
                QStringLiteral("正在渲染预览 0/%1").arg(totalChunks), 0,
                QStringLiteral("分块生成预览，界面保持可操作"));
        }
    }
    emit previewProgressChanged(0, 0, totalChunks);
    emit statusMessage(QStringLiteral("正在渲染预览…"));
    if (hiddenByUser_) {
        buildPausedHidden_ = true;
        return;
    }
    buildTimer_.start();
}

void DocumentTab::startHighFidelityIncremental(const QString& html,
                                               const QHash<QUrl, QImage>& resources,
                                               const QSet<QString>& allowedImagePaths)
{
    hfFallbackHtml_ = html;
    hfFallbackAllowedPaths_ = allowedImagePaths;
    hfFallbackResources_ = resources;
    hfPendingScrollRatio_ = buildScrollRatio_;
    hfPendingPreserveRatio_ = buildPreserveRatio_;
    hfPendingManual_ = buildManual_;
    hfPendingLoadOwned_ = loadPreviewBuildActive_;
    hfPendingIncremental_ = true;
    hfPendingFallbackKey_ = buildHighFidelityKey_;
    buildPreserveRatio_ = false;

    if (!previewPrepCancel_) {
        previewPrepCancel_ = std::make_shared<std::atomic_bool>(false);
    }
    const std::shared_ptr<std::atomic_bool> token = previewPrepCancel_;
    hfRenderCancel_ = token;
    hfRenderInFlight_ = true;
    const quint64 epoch = ++hfRenderEpoch_;

    const QHash<QString, QImage> embedded = embeddedImagesFromResources(resources);
    const qreal scale = hfPreview_ ? qBound<qreal>(1.0, hfPreview_->devicePixelRatioF(), 2.0) : 1.0;
    const int renderWidth = highFidelityRenderWidth();
    const int viewportHeight = hfPreview_ ? qMax(200, hfPreview_->viewport()->height()) : 800;
    const HighFidelityRenderOptions options = buildHighFidelityOptions(
        theme_, appearance_, previewFontPt_, previewPageMargin(), baseDirectory(), renderWidth,
        viewportHeight, scale, embedded, highFidelityExtraCss());
    hfLastRenderWidth_ = options.width;
    hfRenderTheme_ = theme_;

    if (previewLoadingOverlay_ && !hiddenByUser_) {
        previewLoadingOverlay_->showIndeterminate(QStringLiteral("正在渲染高保真预览…"),
                                                  QStringLiteral("正在排版并绘制高保真预览"));
    }
    emit statusMessage(QStringLiteral("正在渲染高保真预览…"));

    auto* watcher = new QFutureWatcher<HighFidelityRenderResult>(this);
    connect(watcher, &QFutureWatcher<HighFidelityRenderResult>::finished, this,
            [this, watcher, epoch, token]() {
                const HighFidelityRenderResult result = watcher->result();
                watcher->deleteLater();
                if (epoch != hfRenderEpoch_ || !hfRenderInFlight_ || (token && token->load())) {
                    return;
                }
                hfRenderInFlight_ = false;
                hfRenderCancel_.reset();
                const bool loadOwnedBuild = hfPendingLoadOwned_;
                const bool manualBuild = hfPendingManual_;
                const bool preserveRatio = hfPendingPreserveRatio_;
                const double ratio = hfPendingScrollRatio_;
                if (result.ok && !result.image.isNull()) {
                    if (loadOwnedBuild) {
                        emitLoadStage(LoadStage::Finalize, QStringLiteral("正在准备预览"));
                    }
                    applyHighFidelityRenderSuccess(result, ratio);
                    buildManual_ = false;
                    buildPreserveRatio_ = false;
                    buildChunks_.clear();
                    buildChunkIndex_ = 0;
                    lastReportedProgress_ = -1;
                    hfFallbackHtml_.clear();
                    hfFallbackAllowedPaths_.clear();
                    hfFallbackResources_.clear();
                    hfPendingIncremental_ = false;
                    hfPendingLoadOwned_ = false;
                    hfPendingManual_ = false;
                    const bool hasOverlay = previewLoadingOverlay_ && previewLoadingOverlay_->isActive();
                    if (previewRenderingActive_) {
                        previewRenderingActive_ = false;
                        emit previewRenderingChanged(false);
                    }
                    if (hasOverlay) {
                        previewLoadingOverlay_->showCompleted(QStringLiteral("预览已就绪"),
                                                              QStringLiteral("高保真预览渲染完成"));
                    }
                    if (manualBuild) {
                        emit statusMessage(QStringLiteral("预览已刷新（%1 个字符）")
                                               .arg(editor_->document()->characterCount()));
                    }
                    if (loadOwnedBuild) {
                        loadPreviewBuildActive_ = false;
                        loadSessionActive_ = false;
                        loadHandoffDone_ = true;
                        emitLoadStage(LoadStage::Ready, QStringLiteral("已就绪"));
                    }
                    scheduleHighFidelityWidthRefreshIfNeeded();
                    const quint64 restoreEpoch = previewScrollEpoch_;
                    QTimer::singleShot(0, this, [this, ratio, restoreEpoch, preserveRatio]() {
                        if (!hfPreview_ || currentPreviewBackend_ != PreviewBackend::HighFidelity) {
                            return;
                        }
                        if (scrollSyncEnabled_ && scrollSyncActive() && !pendingHeading_.active
                            && !preserveRatio) {
                            pendingPostBuildSync_ = true;
                            scrollSyncSettleTimer_.start(0);
                            scrollSyncQuietTimer_.start();
                            return;
                        }
                        if (previewScrollEpoch_ == restoreEpoch) {
                            BoolGuard guard(scrollSyncing_, true);
                            hfPreview_->setScrollRatio(ratio);
                            lastPreviewScrollValue_ = hfPreview_->scrollValue();
                        }
                    });
                } else {
                    const QString error = result.error.isEmpty() ? QStringLiteral("高保真渲染失败")
                                                                 : result.error;
                    hfLastError_ = error;
                    hfFallbackKey_ = hfPendingFallbackKey_;
                    emit statusMessage(QStringLiteral("高保真预览不可用，已回退兼容渲染：%1").arg(error));
                    fallbackHighFidelityIncremental();
                }
            });
    QThreadPool* pool = previewPrepPool_ ? previewPrepPool_ : QThreadPool::globalInstance();
    watcher->setFuture(QtConcurrent::run(pool, [html, options, token]() {
        if (token && token->load()) {
            HighFidelityRenderResult canceled;
            canceled.error = QStringLiteral("已取消");
            return canceled;
        }
        return HighFidelityHtmlRenderer::renderHtml(html, options);
    }));
}

void DocumentTab::fallbackHighFidelityIncremental()
{
    const double ratio = hfPendingScrollRatio_;
    const bool preserve = hfPendingPreserveRatio_;
    const bool manual = hfPendingManual_;
    const QString fallbackHtml = applyThemeHtmlStructure(hfFallbackHtml_, theme_, previewFontPt_);
    const QSet<QString> allowed = hfFallbackAllowedPaths_;
    const QHash<QUrl, QImage> resources = hfFallbackResources_;
    hfFallbackHtml_.clear();
    hfFallbackAllowedPaths_.clear();
    hfFallbackResources_.clear();
    hfPendingIncremental_ = false;
    buildProcessMediaPerChunk_ = false;
    buildMediaFirstChunk_ = false;
    buildAddedResources_.clear();
    hfPendingLoadOwned_ = false;
    hfPendingManual_ = false;
    hfPendingPreserveRatio_ = false;
    hfPillShown_ = false;

    buildScrollRatio_ = ratio;
    buildPreserveRatio_ = preserve;
    buildManual_ = manual;
    buildChunks_ = splitHtmlTopLevel(fallbackHtml, kPreviewChunkChars);
    buildChunkIndex_ = 0;
    const QString baseDir = baseDirectory();
    buildDoc_ = new PreviewDocument(baseDir, allowed, this);
    buildDoc_->setUndoRedoEnabled(false);
    buildDoc_->setDocumentMargin(previewPageMargin());
    buildDoc_->setDefaultStyleSheet(previewStyleSheet());
    buildDoc_->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
    for (auto it = resources.constBegin(); it != resources.constEnd(); ++it) {
        buildAddedResources_.insert(it.key());
        buildDoc_->addResource(QTextDocument::ImageResource, it.key(), it.value());
    }
    if (buildChunks_.isEmpty()) {
        finishIncrementalBuild();
        return;
    }
    const int totalChunks = buildChunks_.size();
    if (previewLoadingOverlay_) {
        if (hiddenByUser_) {
            previewLoadingOverlay_->hideNow();
        } else {
            previewLoadingOverlay_->showProgress(
                QStringLiteral("正在渲染预览 0/%1").arg(totalChunks), 0,
                QStringLiteral("分块生成预览，界面保持可操作"));
        }
    }
    emit previewProgressChanged(0, 0, totalChunks);
    if (hiddenByUser_) {
        buildPausedHidden_ = true;
        return;
    }
    buildTimer_.start();
}

void DocumentTab::finishIncrementalBuild()
{
    buildTimer_.stop();
    buildPausedHidden_ = false;
    buildProcessMediaPerChunk_ = false;
    buildMediaFirstChunk_ = false;
    buildAddedResources_.clear();
    const bool loadOwned = loadPreviewBuildActive_;
    if (!buildDoc_) {
        if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
            previewLoadingOverlay_->hideNow();
        }
        if (previewRenderingActive_) {
            previewRenderingActive_ = false;
            emit previewRenderingChanged(false);
        }
        if (loadOwned) {
            loadPreviewBuildActive_ = false;
            loadSessionActive_ = false;
            loadHandoffDone_ = true;
            emitLoadStage(LoadStage::Ready, QStringLiteral("已就绪"));
        }
        return;
    }
    if (loadOwned) {
        emitLoadStage(LoadStage::Finalize, QStringLiteral("正在准备预览"));
    }
    const int totalChunks = buildChunks_.size();
    QTextDocument* newDoc = buildDoc_;
    buildDoc_ = nullptr;
    newDoc->setDefaultStyleSheet(previewStyleSheet());
    newDoc->setBaseUrl(QUrl::fromLocalFile(baseDirectory() + QLatin1Char('/')));
    applyThemeDocumentFormatting(newDoc);
    const double ratio = buildScrollRatio_;
    const bool preserveRatio = buildPreserveRatio_;
    buildPreserveRatio_ = false;
    {
        BoolGuard guard(scrollSyncing_, true);
        newDoc->setParent(preview_);
        clearPreviewLinkHover();
        QPointer<QTextDocument> oldDoc = preview_->document();
        preview_->setDocument(newDoc);
        if (!oldDoc.isNull() && oldDoc.data() != newDoc) {
            delete oldDoc.data();
        }
        applyThemeDocumentColumn(newDoc);
        previewPlaceholder_ = false;
        previewPaused_ = false;
        previewDirty_ = false;
        previewStyledTheme_ = theme_;
        invalidateScrollSyncAnchors();

        QScrollBar* sb = preview_->verticalScrollBar();
        sb->setValue(static_cast<int>(ratio * sb->maximum()));
        lastPreviewScrollValue_ = sb->value();
    }
    if (hfPreview_) {
        hfPreview_->hide();
        hfPreview_->clearResult();
    }
    if (previewStack_ && preview_) {
        previewStack_->setCurrentWidget(preview_);
    }
    if (currentPreviewBackend_ != PreviewBackend::QTextDocument) {
        currentPreviewBackend_ = PreviewBackend::QTextDocument;
        emit previewBackendChanged(currentPreviewBackend_);
    }
    const quint64 restoreEpoch = previewScrollEpoch_;
    QTimer::singleShot(0, this, [this, ratio, restoreEpoch, preserveRatio]() {
        // 分块渲染完成后恢复源码/预览滚动同步：预览/源码滚动条范围可能仍在延迟布局中变化，
        // 通过沉降定时器在范围稳定后重新对齐，避免用中间态范围计算出错误位置。
        if (scrollSyncEnabled_ && scrollSyncActive() && !pendingHeading_.active && !preserveRatio) {
            pendingPostBuildSync_ = true;
            scrollSyncSettleTimer_.start(0);
            scrollSyncQuietTimer_.start();
            return;
        }
        QScrollBar* s = preview_->verticalScrollBar();
        if (previewScrollEpoch_ == restoreEpoch && s && s->maximum() > 0) {
            setScrollBarValueProgrammatic(s, static_cast<int>(ratio * s->maximum()));
        }
    });

    if (buildManual_) {
        emit statusMessage(QStringLiteral("预览已刷新（%1 个字符）")
                               .arg(editor_->document()->characterCount()));
    }
    buildManual_ = false;
    buildChunks_.clear();
    buildChunkIndex_ = 0;
    lastReportedProgress_ = -1;

    // 新文档安装、格式化与滚动恢复完成后才发 100%、渲染结束与完成态
    const bool hasPreviewOverlay = previewLoadingOverlay_ && previewLoadingOverlay_->isActive();
    if (totalChunks > 0) {
        if (hasPreviewOverlay) {
            previewLoadingOverlay_->showProgress(
                QStringLiteral("正在渲染预览 %1/%2").arg(totalChunks).arg(totalChunks), 100,
                QStringLiteral("预览渲染完成"));
        }
        if (previewRenderingActive_) {
            emit previewProgressChanged(100, totalChunks, totalChunks);
        }
    }
    if (previewRenderingActive_) {
        previewRenderingActive_ = false;
        emit previewRenderingChanged(false);
    }
    if (hasPreviewOverlay) {
        if (totalChunks > 0) {
            previewLoadingOverlay_->showCompleted(QStringLiteral("预览已就绪"),
                                                  QStringLiteral("预览渲染完成"));
        } else {
            previewLoadingOverlay_->hideNow();
        }
    }
    if (loadOwned) {
        // 仅加载会话拥有本次构建时才推进加载阶段并结束会话；普通编辑/主题刷新不误发
        loadPreviewBuildActive_ = false;
        loadSessionActive_ = false;
        loadHandoffDone_ = true;
        emitLoadStage(LoadStage::Ready, QStringLiteral("已就绪"));
    }
    if (pendingHeading_.active) {
        QTimer::singleShot(0, this, [this]() { applyPendingPreviewScroll(); });
    }
}

void DocumentTab::cancelIncrementalBuild()
{
    ++buildEpoch_;
    cancelHighFidelityRender();
    buildHighFidelity_ = false;
    buildHighFidelityKey_.clear();
    buildProcessMediaPerChunk_ = false;
    buildMediaFirstChunk_ = false;
    buildAddedResources_.clear();
    if (previewPrepCancel_) {
        previewPrepCancel_->store(true);
        previewPrepCancel_.reset();
    }
    previewPrepInFlight_ = false;
    previewPrepIsLoad_ = false;
    buildTimer_.stop();
    buildPausedHidden_ = false;
    if (buildDoc_) {
        delete buildDoc_;
        buildDoc_ = nullptr;
    }
    buildChunks_.clear();
    buildChunkIndex_ = 0;
    buildManual_ = false;
    buildPreserveRatio_ = false;
    lastReportedProgress_ = -1;
    if (previewLoadingOverlay_ && previewLoadingOverlay_->isActive()) {
        previewLoadingOverlay_->hideNow();
    }
    if (previewRenderingActive_) {
        previewRenderingActive_ = false;
        emit previewRenderingChanged(false);
    }
    const bool wasLoadBuild = loadPreviewBuildActive_;
    loadPreviewBuildActive_ = false;
    if (wasLoadBuild) {
        // 加载会话的预览构建被编辑/主题/模式切换打断：清理会话状态，后续普通预览不再推进加载阶段
        pendingLoadPreviewPrep_ = false;
        loadSessionActive_ = false;
        loadHandoffDone_ = true;
        emitLoadStage(LoadStage::Cancelled, QStringLiteral("已取消"));
    }
}

QString DocumentTab::preprocessEmbeds(const QString& markdown) const
{
    if (!embedPreviewEnabled_ || workspaceIndex_ == nullptr || untitled_ || filePath_.isEmpty()
        || workspaceIndex_->root().trimmed().isEmpty()) {
        return markdown;
    }
    if (!markdown.contains(QStringLiteral("![[")) && !markdown.contains(QStringLiteral("!(("))) {
        return markdown;
    }
    const QVector<EmbedTokenSpan> tokens = scanEmbedTokens(markdown);
    if (tokens.isEmpty()) {
        return markdown;
    }

    QStringList lines = markdown.split(QLatin1Char('\n'));
    QVector<int> lineStarts;
    lineStarts.reserve(lines.size());
    int offset = 0;
    for (const QString& line : lines) {
        lineStarts.append(offset);
        offset += line.size() + 1;
    }
    QVector<QVector<EmbedTokenSpan>> byLine(lines.size());
    for (const EmbedTokenSpan& token : tokens) {
        const int lineIndex = int(std::upper_bound(lineStarts.constBegin(), lineStarts.constEnd(),
                                                   token.start) - lineStarts.constBegin()) - 1;
        if (lineIndex >= 0 && lineIndex < lines.size()) {
            byLine[lineIndex].append(token);
        }
    }

    const auto escapeMarkdownText = [](QString text) {
        text.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        text.replace(QLatin1Char('*'), QStringLiteral("\\*"));
        text.replace(QLatin1Char('_'), QStringLiteral("\\_"));
        text.replace(QLatin1Char('`'), QStringLiteral("\\`"));
        text.replace(QLatin1Char('['), QStringLiteral("\\["));
        text.replace(QLatin1Char(']'), QStringLiteral("\\]"));
        text.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
        text.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
        return text;
    };

    const auto neutralizeEmbeddedContent = [](QString content) {
        content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        content.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        // 嵌入内容中的任务列表改为普通 Unicode 方框，避免与源码任务列表行索引错位
        static const QRegularExpression taskRe(QStringLiteral(
            "(?m)^([ \\t]*(?:>[ \\t]*)*(?:[-+*]|\\d+[.)])[ \\t]+)\\[([ xX])\\]"));
        QString taskSafe;
        int last = 0;
        QRegularExpressionMatchIterator it = taskRe.globalMatch(content);
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            taskSafe += content.mid(last, match.capturedStart() - last);
            const bool checked = match.captured(2).compare(QLatin1String(" ")) != 0;
            taskSafe += match.captured(1) + (checked ? QStringLiteral("☑") : QStringLiteral("☐"));
            last = match.capturedEnd();
        }
        taskSafe += content.mid(last);
        content = taskSafe;
        // 脚注标记转义，避免嵌入内容与主文档的脚注 id/定义冲突
        content.replace(QStringLiteral("[^"), QStringLiteral("\\[^"));
        return content;
    };

    const auto displayLabel = [this](const EmbedRef& ref) {
        QString target = ref.target.trimmed();
        if (target.isEmpty()) {
            target = displayName();
        }
        QString label = target;
        if (!ref.heading.isEmpty()) {
            label += QStringLiteral(" › ") + ref.heading;
        }
        if (!ref.blockId.isEmpty()) {
            label += QStringLiteral(" › ^") + ref.blockId;
        }
        return label;
    };

    const auto renderEmbedBlock = [&](const EmbedRef& ref, int lineIndex, int column) {
        EmbedRef stamped = ref;
        stamped.line = lineIndex;
        stamped.column = column;
        const QString label = escapeMarkdownText(displayLabel(ref));
        const EmbedResolveResult result
            = workspaceIndex_->resolveEmbedExpanded(stamped, filePath_, 8);
        QStringList block;
        block.append(QStringLiteral("> **嵌入 · %1**").arg(label));
        block.append(QStringLiteral(">"));
        if (!result.ok) {
            QString error = result.error.trimmed();
            if (error.isEmpty()) {
                error = QStringLiteral("未知错误");
            }
            error.replace(QLatin1Char('\n'), QLatin1Char(' '));
            block.append(QStringLiteral("> ⚠ 嵌入未找到：%1").arg(escapeMarkdownText(error)));
            return block;
        }
        QString content = neutralizeEmbeddedContent(result.content);
        while (content.endsWith(QLatin1Char('\n'))) {
            content.chop(1);
        }
        if (content.trimmed().isEmpty()) {
            block.append(QStringLiteral("> （嵌入内容为空）"));
            return block;
        }
        const QStringList contentLines = content.split(QLatin1Char('\n'));
        for (const QString& line : contentLines) {
            if (line.isEmpty()) {
                block.append(QStringLiteral(">"));
            } else {
                block.append(QStringLiteral("> ") + line);
            }
        }
        return block;
    };

    const auto appendBlockWithSpacing = [](QStringList& out, const QStringList& block) {
        if (!out.isEmpty() && !out.last().trimmed().isEmpty()) {
            out.append(QString());
        }
        out.append(block);
        out.append(QString());
    };

    QStringList out;
    out.reserve(lines.size() + tokens.size() * 4);
    for (int li = 0; li < lines.size(); ++li) {
        if (byLine.at(li).isEmpty()) {
            out.append(lines.at(li));
            continue;
        }
        const QString& line = lines.at(li);
        const int lineStart = lineStarts.at(li);
        struct ColumnToken {
            int startCol = 0;
            int endCol = 0;
            EmbedRef ref;
        };
        QVector<ColumnToken> cols;
        cols.reserve(byLine.at(li).size());
        for (const EmbedTokenSpan& token : byLine.at(li)) {
            ColumnToken ct;
            ct.startCol = token.start - lineStart;
            ct.endCol = token.end - lineStart;
            ct.ref = token.ref;
            cols.append(ct);
        }
        const bool single = cols.size() == 1;
        const bool standalone = single
            && line.left(cols.at(0).startCol).trimmed().isEmpty()
            && line.mid(cols.at(0).endCol).trimmed().isEmpty();
        if (standalone) {
            const ColumnToken& ct = cols.at(0);
            appendBlockWithSpacing(out, renderEmbedBlock(ct.ref, li, ct.startCol));
            continue;
        }
        int cursor = 0;
        for (const ColumnToken& ct : cols) {
            if (ct.startCol > cursor) {
                const QString before = line.mid(cursor, ct.startCol - cursor);
                if (!before.trimmed().isEmpty()) {
                    out.append(before.trimmed());
                }
            }
            appendBlockWithSpacing(out, renderEmbedBlock(ct.ref, li, ct.startCol));
            cursor = ct.endCol;
        }
        if (cursor < line.size()) {
            const QString after = line.mid(cursor);
            if (!after.trimmed().isEmpty()) {
                out.append(after.trimmed());
            }
        }
    }
    return out.join(QLatin1Char('\n'));
}

void DocumentTab::onAnchorClicked(const QUrl& url)
{
    if (url.scheme() == QLatin1String("qingmo-task")) {
        QString indexText = url.host();
        if (indexText.isEmpty()) {
            indexText = QUrl::fromPercentEncoding(url.path(QUrl::FullyEncoded).toUtf8());
            while (indexText.startsWith(QLatin1Char('/'))) {
                indexText.remove(0, 1);
            }
        }
        bool ok = false;
        qint64 indexValue = -1;
        // QUrl 会把纯数字 host 规范化为 IPv4（如 qingmo-task://0 -> 0.0.0.0），这里还原原始序号
        const QStringList octets = indexText.split(QLatin1Char('.'));
        if (octets.size() == 4) {
            bool allValid = true;
            quint64 value = 0;
            for (const QString& octet : octets) {
                bool octetOk = false;
                const uint part = octet.toUInt(&octetOk);
                if (!octetOk || part > 255 || octet.isEmpty()) {
                    allValid = false;
                    break;
                }
                value = (value << 8) | part;
            }
            if (allValid && value <= static_cast<quint64>(std::numeric_limits<int>::max())) {
                ok = true;
                indexValue = static_cast<qint64>(value);
            }
        } else {
            indexValue = indexText.toLongLong(&ok);
        }
        const QVector<int> taskLines = findTaskListLines(editor_->toPlainText());
        const int index = (ok && indexValue >= 0 && indexValue <= std::numeric_limits<int>::max())
            ? static_cast<int>(indexValue) : -1;
        if (!ok || index < 0 || index >= taskLines.size()) {
            emit statusMessage(QStringLiteral("无法切换任务项：索引无效"));
            return;
        }
        QTextDocument* doc = editor_->document();
        const int lineNumber = taskLines.at(index);
        const QTextBlock block = doc->findBlockByNumber(lineNumber);
        if (!block.isValid()) {
            emit statusMessage(QStringLiteral("无法切换任务项：未找到对应行"));
            return;
        }
        static const QRegularExpression taskRe(
            QStringLiteral("^([ \\t]*(?:>[ \\t]*)*(?:[-+*]|\\d+[.)])[ \\t]+)(\\[([ xX])\\])"));
        const QRegularExpressionMatch m = taskRe.match(block.text());
        if (!m.hasMatch()) {
            emit statusMessage(QStringLiteral("无法切换任务项：未找到复选框"));
            return;
        }
        const QChar current = m.captured(3).at(0);
        const QChar replacement = (current == QLatin1Char(' ')) ? QLatin1Char('x') : QLatin1Char(' ');
        const int checkboxStart = block.position() + m.capturedStart(2);
        QTextCursor cursor(doc);
        cursor.setPosition(checkboxStart + 1);
        cursor.setPosition(checkboxStart + 2, QTextCursor::KeepAnchor);
        cursor.beginEditBlock();
        cursor.insertText(QString(replacement));
        cursor.endEditBlock();
        previewTimer_.stop();
        refreshPreview(false);
        return;
    }
    if (url.scheme() == QLatin1String("qingmo-view")) {
        const QString host = url.host();
        const QString decodedPath = QUrl::fromPercentEncoding(url.path(QUrl::FullyEncoded).toUtf8());
        const QString suffix = decodedPath.startsWith(QLatin1Char('/')) ? decodedPath.mid(1)
                                                                        : decodedPath;
        if (host == QLatin1String("diagram")) {
            openDiagramViewer(suffix);
        } else if (host == QLatin1String("local")) {
            openLocalImageViewer(suffix);
        } else if (suffix.startsWith(QLatin1String("diagram/"))) {
            openDiagramViewer(suffix.mid(8));
        } else if (suffix.startsWith(QLatin1String("local/"))) {
            openLocalImageViewer(suffix.mid(6));
        }
        return;
    }
    if (url.scheme().isEmpty() && url.path().isEmpty() && url.hasFragment()) {
        QString fragment = QUrl::fromPercentEncoding(url.fragment(QUrl::FullyEncoded).toUtf8());
        if (fragment.isEmpty()) {
            fragment = url.fragment();
        }
        if (currentPreviewBackend_ == PreviewBackend::HighFidelity && hfPreview_
            && hfPreview_->hasRenderResult()) {
            hfPreview_->scrollToAnchor(fragment);
        } else {
            preview_->scrollToAnchor(fragment);
        }
        return;
    }
    if (url.scheme() == QLatin1String("qingmo-wiki")) {
        const QString decoded = QUrl::fromPercentEncoding(url.path().toUtf8());
        const int hash = decoded.indexOf(QLatin1Char('#'));
        const QString target = (hash >= 0 ? decoded.left(hash) : decoded).trimmed();
        const QString heading = hash >= 0 ? decoded.mid(hash + 1).trimmed() : QString();
        if (!target.isEmpty()) {
            emit wikiLinkActivated(target, heading);
        }
        return;
    }
    if (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https")
        || url.scheme() == QLatin1String("mailto")) {
        QDesktopServices::openUrl(url);
        return;
    }
    if (url.isLocalFile() || url.scheme().isEmpty()) {
        QString path = url.isLocalFile() ? url.toLocalFile() : url.path();
        if (!QDir::isAbsolutePath(path)) {
            path = QDir(baseDirectory()).absoluteFilePath(path);
        }
        emit openFileRequested(QDir::cleanPath(path));
    }
}

void DocumentTab::focusFind()
{
    if (irMode_) {
        QString err;
        if (hasActiveIrEdit() && !commitIrBlockEdit(&err)) {
            emit statusMessage(err);
            return;
        }
        if (!setIrModeEnabled(false, &err)) {
            emit statusMessage(err);
            return;
        }
    }
    findBar_->activate(false);
}

void DocumentTab::focusReplace()
{
    if (irMode_) {
        QString err;
        if (hasActiveIrEdit() && !commitIrBlockEdit(&err)) {
            emit statusMessage(err);
            return;
        }
        if (!setIrModeEnabled(false, &err)) {
            emit statusMessage(err);
            return;
        }
    }
    findBar_->activate(true);
}

void DocumentTab::acceptExternalChange()
{
    if (watcher_) {
        watcher_->updateBaseline();
    }
}

void DocumentTab::onExternalFileChanged(const QString& path)
{
    if (loadingInProgress_) {
        return;
    }
    emit externalFileChanged(path);
}

void DocumentTab::onExternalFileRemoved(const QString& path)
{
    if (loadingInProgress_) {
        return;
    }
    emit externalFileRemoved(path);
}

int DocumentTab::cursorPosition() const
{
    return editor_->textCursor().position();
}

void DocumentTab::setCursorPosition(int position)
{
    QTextDocument* doc = editor_->document();
    const int pos = qBound(0, position, qMax(0, doc->characterCount() - 1));
    QTextCursor c(doc);
    c.setPosition(pos);
    editor_->setTextCursor(c);
    editor_->centerCursor();
}

int DocumentTab::editorScroll() const
{
    return editor_->verticalScrollBar()->value();
}

void DocumentTab::setEditorScroll(int value)
{
    editor_->verticalScrollBar()->setValue(value);
}

int DocumentTab::previewScroll() const
{
    QScrollBar* bar = activePreviewScrollBar();
    return bar ? bar->value() : 0;
}

void DocumentTab::setPreviewScroll(int value)
{
    QScrollBar* bar = activePreviewScrollBar();
    if (bar) {
        bar->setValue(value);
    }
}

void DocumentTab::setScrollSyncEnabled(bool enabled)
{
    scrollSyncEnabled_ = enabled;
    if (!enabled) {
        cancelPendingPostBuildSync();
    }
}

void DocumentTab::cancelPendingPostBuildSync()
{
    pendingPostBuildSync_ = false;
    scrollSyncSettleTimer_.stop();
    scrollSyncQuietTimer_.stop();
}

void DocumentTab::onPostBuildScrollSyncSettle()
{
    if (!pendingPostBuildSync_) {
        return;
    }
    if (!scrollSyncEnabled_ || !scrollSyncActive() || pendingHeading_.active) {
        return;
    }
    syncPreviewFromEditor(editor_->verticalScrollBar()->value());
}

bool DocumentTab::scrollSyncActive() const
{
    if (!scrollSyncEnabled_ || !editor_ || !preview_) {
        return false;
    }
    // 隐藏预览 / 全预览模式 / IR 模式不做双向同步；占位提示、暂停预览、分块构建中也不做
    if (!previewVisible_ || previewOnly_ || irMode_) {
        return false;
    }
    if (!previewActive() || previewPlaceholder_ || previewPaused_ || buildDoc_) {
        return false;
    }
    QTextDocument* edoc = editor_->document();
    if (!edoc || edoc->isEmpty() || edoc->characterCount() <= 1) {
        return false;
    }
    if (currentPreviewBackend_ == PreviewBackend::HighFidelity) {
        return hfPreview_ && hfPreview_->hasRenderResult() && !hfRenderInFlight_;
    }
    QTextDocument* pdoc = preview_->document();
    if (!pdoc || pdoc->isEmpty()) {
        return false;
    }
    return true;
}

void DocumentTab::invalidateScrollSyncAnchors()
{
    scrollAnchorsValid_ = false;
    editorToPreviewAnchors_.clear();
    previewToEditorAnchors_.clear();
    anchorPreviewDoc_.clear();
    anchorEditorBlockCount_ = -1;
    anchorEditorRevision_ = -1;
    anchorEditorWidth_ = -1;
    anchorEditorLineSpacing_ = -1;
    anchorPreviewWidth_ = -1;
    anchorPreviewHeight_ = -1;
    anchorPreviewDocHeight_ = -1.0;
    anchorPreviewDocWidth_ = -1.0;
}

bool DocumentTab::ensureScrollSyncAnchors()
{
    if (!editor_ || !preview_) {
        return false;
    }
    if (currentPreviewBackend_ == PreviewBackend::HighFidelity) {
        // 高保真后端使用比例映射，避免依赖 QTextDocument 标题块布局
        return false;
    }
    QTextDocument* edoc = editor_->document();
    QTextDocument* pdoc = preview_->document();
    if (!edoc || !pdoc || edoc->characterCount() <= 1 || pdoc->isEmpty()) {
        return false;
    }

    const int editorBlocks = edoc->blockCount();
    if (editorBlocks > kScrollSyncMaxAnchorBlocks) {
        // 仅按块数阈值降级为比例映射；避免超大文档整篇布局阻塞，同时保留中等字符数文档的标题锚点
        scrollAnchorsValid_ = false;
        editorToPreviewAnchors_.clear();
        previewToEditorAnchors_.clear();
        return false;
    }
    const int editorWidth = editor_->viewport()->width();
    const int editorLineSpacing = qRound(QFontMetricsF(editor_->font()).lineSpacing() * 100.0);
    const int editorRevision = edoc->revision();
    const bool editorWrap = editor_->lineWrapEnabled();
    const int previewWidth = preview_->viewport()->width();
    const int previewHeight = preview_->viewport()->height();
    const qreal pdocHeight = pdoc->size().height();
    const qreal pdocWidth = pdoc->size().width();

    const bool cacheHit = scrollAnchorsValid_
        && anchorPreviewDoc_ == pdoc
        && anchorEditorBlockCount_ == editorBlocks
        && anchorEditorRevision_ == editorRevision
        && anchorEditorWidth_ == editorWidth
        && anchorEditorLineSpacing_ == editorLineSpacing
        && anchorEditorWrap_ == editorWrap
        && anchorPreviewWidth_ == previewWidth
        && anchorPreviewHeight_ == previewHeight
        && qAbs(anchorPreviewDocHeight_ - pdocHeight) < 0.5
        && qAbs(anchorPreviewDocWidth_ - pdocWidth) < 0.5;
    if (cacheHit) {
        return !editorToPreviewAnchors_.isEmpty() && !previewToEditorAnchors_.isEmpty();
    }

    scrollAnchorsValid_ = true;
    editorToPreviewAnchors_.clear();
    previewToEditorAnchors_.clear();
    anchorPreviewDoc_ = pdoc;
    anchorEditorBlockCount_ = editorBlocks;
    anchorEditorRevision_ = editorRevision;
    anchorEditorWidth_ = editorWidth;
    anchorEditorLineSpacing_ = editorLineSpacing;
    anchorEditorWrap_ = editorWrap;
    anchorPreviewWidth_ = previewWidth;
    anchorPreviewHeight_ = previewHeight;
    anchorPreviewDocHeight_ = pdocHeight;
    anchorPreviewDocWidth_ = pdocWidth;

    if (editorBlocks > kScrollSyncMaxAnchorBlocks) {
        return false;
    }

    // 源码标题缓存：避免依赖 280ms 异步分析定时器
    if (!headingCacheValid_ || headingCacheRevision_ != editorRevision) {
        if (edoc->characterCount() <= 512 * 1024) {
            headingCache_ = extractHeadings(editor_->toPlainText());
        } else {
            headingCache_.clear();
        }
        headingCacheRevision_ = editorRevision;
        headingCacheValid_ = true;
    }
    if (headingCache_.isEmpty()) {
        return false;
    }

    QVector<QTextBlock> previewHeadingBlocks;
    for (QTextBlock b = pdoc->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() > 0) {
            previewHeadingBlocks.append(b);
        }
    }
    if (previewHeadingBlocks.isEmpty()) {
        return false;
    }

    struct HeadingPair {
        int sourceLine = 0;
        int previewIndex = 0;
    };
    QVector<HeadingPair> pairs;
    QSet<int> usedPreview;
    for (int i = 0; i < headingCache_.size(); ++i) {
        const Heading& h = headingCache_.at(i);
        const int line = qBound(0, h.line, editorBlocks - 1);
        const int match = findPreviewHeadingIndex(previewHeadingBlocks, i, h.level, h.text);
        if (match < 0 || usedPreview.contains(match)) {
            continue;
        }
        const QTextBlock& pb = previewHeadingBlocks.at(match);
        if (pb.blockFormat().headingLevel() != h.level) {
            continue;
        }
        usedPreview.insert(match);
        pairs.append({line, match});
    }
    if (pairs.isEmpty()) {
        return false;
    }

    // 强制 QPlainTextDocumentLayout 懒布局并累计标题前的可视行号（即 QPlainTextEdit 纵向滚动条值）
    QHash<int, int> visualAtLine;
    QSet<int> wantedLines;
    for (const HeadingPair& p : pairs) {
        wantedLines.insert(p.sourceLine);
    }
    QAbstractTextDocumentLayout* edocLayout = edoc->documentLayout();
    int visualLines = 0;
    // 块数在阈值内时完整触发一次布局，确保换行行数与滚动条范围稳定（同时得到所有标题锚点）
    for (int b = 0; b < editorBlocks; ++b) {
        if (wantedLines.contains(b)) {
            visualAtLine.insert(b, visualLines);
        }
        const QTextBlock block = edoc->findBlockByNumber(b);
        if (!block.isValid()) {
            ++visualLines;
            continue;
        }
        if (edocLayout) {
            edocLayout->blockBoundingRect(block);
        }
        int lines = 1;
        if (QTextLayout* layout = block.layout()) {
            if (layout->lineCount() > 0) {
                lines = layout->lineCount();
            }
        }
        visualLines += lines;
    }

    QAbstractTextDocumentLayout* pdocLayout = pdoc->documentLayout();
    if (!pdocLayout) {
        return false;
    }
    QVector<QPair<int, int>> rawAnchors;
    rawAnchors.reserve(pairs.size());
    for (const HeadingPair& p : pairs) {
        if (!visualAtLine.contains(p.sourceLine)) {
            continue;
        }
        const int sourceScroll = visualAtLine.value(p.sourceLine);
        const QTextBlock pb = previewHeadingBlocks.at(p.previewIndex);
        const qreal previewTop = pdocLayout->blockBoundingRect(pb).top();
        rawAnchors.append(qMakePair(sourceScroll, qMax(0, qRound(previewTop))));
    }
    if (rawAnchors.isEmpty()) {
        return false;
    }

    // 源码顺序锚点（源码行单调递增；预览坐标异常倒退时跳过避免抖动）
    for (const QPair<int, int>& a : rawAnchors) {
        if (!editorToPreviewAnchors_.isEmpty()
            && (a.first <= editorToPreviewAnchors_.last().first
                || a.second < editorToPreviewAnchors_.last().second)) {
            continue;
        }
        editorToPreviewAnchors_.append(a);
    }
    // 预览顺序锚点（按预览坐标排序并严格递增）
    QVector<QPair<int, int>> byPreview;
    byPreview.reserve(rawAnchors.size());
    for (const QPair<int, int>& a : rawAnchors) {
        byPreview.append(qMakePair(a.second, a.first));
    }
    std::sort(byPreview.begin(), byPreview.end(),
              [](const QPair<int, int>& a, const QPair<int, int>& b) {
                  if (a.first != b.first) {
                      return a.first < b.first;
                  }
                  return a.second < b.second;
              });
    for (const QPair<int, int>& a : byPreview) {
        if (!previewToEditorAnchors_.isEmpty()
            && a.first <= previewToEditorAnchors_.last().first) {
            continue;
        }
        previewToEditorAnchors_.append(a);
    }
    return !editorToPreviewAnchors_.isEmpty() && !previewToEditorAnchors_.isEmpty();
}

void DocumentTab::setScrollBarValueProgrammatic(QScrollBar* bar, int value)
{
    if (!bar) {
        return;
    }
    value = qBound(bar->minimum(), value, bar->maximum());
    {
        BoolGuard guard(scrollSyncing_, true);
        if (bar->value() != value) {
            bar->setValue(value);
        }
    }
    if (editor_ && bar == editor_->verticalScrollBar()) {
        lastEditorScrollValue_ = bar->value();
    } else if (QScrollBar* activeBar = activePreviewScrollBar(); bar == activeBar
               || (preview_ && bar == preview_->verticalScrollBar())) {
        lastPreviewScrollValue_ = bar->value();
    }
}

void DocumentTab::onEditorScrollValueChanged(int value)
{
    const int editorMax = editor_ ? editor_->verticalScrollBar()->maximum() : 0;
    // 滚动条范围收缩导致的被动夹紧不作为用户滚动，避免与另一侧来回拉扯
    if (lastEditorScrollValue_ > editorMax && value == editorMax) {
        lastEditorScrollValue_ = value;
        return;
    }
    lastEditorScrollValue_ = value;
    if (scrollSyncing_ || !scrollSyncActive() || pendingHeading_.active) {
        return;
    }
    syncPreviewFromEditor(value);
}

void DocumentTab::onPreviewScrollValueChanged(int value)
{
    QScrollBar* activeBar = activePreviewScrollBar();
    const int previewMax = activeBar ? activeBar->maximum() : 0;
    if (activeBar) {
        QScrollBar* senderBar = qobject_cast<QScrollBar*>(sender());
        if (senderBar && senderBar != activeBar) {
            return;
        }
    }
    if (lastPreviewScrollValue_ > previewMax && value == previewMax) {
        lastPreviewScrollValue_ = value;
        return;
    }
    lastPreviewScrollValue_ = value;
    if (!scrollSyncing_) {
        ++previewScrollEpoch_;
        pendingLayoutRestoreRatio_ = -1.0;
        // 用户主动滚动预览时取消未完成的构建后对齐，避免覆盖用户当前位置
        cancelPendingPostBuildSync();
    }
    if (irMode_) {
        if (!scrollSyncing_ && hasActiveIrEdit()) {
            QString err;
            if (!commitIrBlockEdit(&err)) {
                if (!err.isEmpty()) {
                    emit statusMessage(err);
                }
                positionIrBlockEditor();
            }
        }
        return;
    }
    if (scrollSyncing_ || !scrollSyncActive() || pendingHeading_.active) {
        return;
    }
    syncEditorFromPreview(value);
}

void DocumentTab::syncPreviewFromEditor(int editorValue)
{
    if (!editor_ || !preview_) {
        return;
    }
    QScrollBar* editorBar = editor_->verticalScrollBar();
    QScrollBar* previewBar = activePreviewScrollBar();
    if (!editorBar || !previewBar) {
        return;
    }
    const bool anchored = ensureScrollSyncAnchors();
    const int editorMax = editorBar->maximum();
    const int previewMax = previewBar->maximum();
    if (previewMax <= 0) {
        return;
    }
    double target = 0.0;
    if (anchored && editorMax > 0 && !editorToPreviewAnchors_.isEmpty()) {
        target = interpolateScrollAnchors(editorToPreviewAnchors_, editorValue, editorMax, previewMax);
    } else if (editorMax > 0) {
        target = static_cast<double>(editorValue) * previewMax / editorMax;
    }
    const int targetValue = qBound(0, qRound(target), previewMax);
    if (targetValue == previewBar->value()) {
        return;
    }
    setScrollBarValueProgrammatic(previewBar, targetValue);
    ++previewScrollEpoch_;
}

void DocumentTab::syncEditorFromPreview(int previewValue)
{
    if (!editor_ || !preview_) {
        return;
    }
    QScrollBar* editorBar = editor_->verticalScrollBar();
    QScrollBar* previewBar = activePreviewScrollBar();
    if (!editorBar || !previewBar) {
        return;
    }
    const bool anchored = ensureScrollSyncAnchors();
    const int editorMax = editorBar->maximum();
    const int previewMax = previewBar->maximum();
    if (editorMax <= 0 || previewMax <= 0) {
        return;
    }
    double target = 0.0;
    if (anchored && !previewToEditorAnchors_.isEmpty()) {
        target = interpolateScrollAnchors(previewToEditorAnchors_, previewValue, previewMax, editorMax);
    } else {
        target = static_cast<double>(previewValue) * editorMax / previewMax;
    }
    const int targetValue = qBound(0, qRound(target), editorMax);
    if (targetValue == editorBar->value()) {
        return;
    }
    setScrollBarValueProgrammatic(editorBar, targetValue);
}

QString DocumentTab::draftId() const
{
    if (untitled_ || filePath_.isEmpty()) {
        return untitledId_;
    }
    return DraftStore::idForPath(filePath_);
}

void DocumentTab::showLoadOverlay(const QString& fileName, const QString& detail, int stageIndex)
{
    if (!loadingOverlay_) {
        return;
    }
    loadingHideTimer_.stop();
    const bool wasActive = loadOverlayActive_;
    loadOverlayActive_ = true;
    loadingOverlay_->setPresentation(LoadingOverlay::Presentation::FullCard);
    loadingOverlay_->setFocusOnShow(true);
    loadingOverlay_->setFileInfo(fileName, QFileInfo(fileName).suffix());
    loadingOverlay_->setStage(stageIndex, 4, detail);
    loadingOverlay_->showIndeterminate(QStringLiteral("正在打开文档"), detail);
    loadOverlayElapsed_.start();
    if (!wasActive) {
        emit loadingChanged(true);
    }
    // 不调用 processEvents：让事件循环自然绘制遮罩首帧，避免重入
}

int DocumentTab::effectiveLoadingMinDisplayMs() const
{
    int ms = loadingMinDisplayMs_;
    const QString env = qEnvironmentVariable("QINGMO_LOADING_MIN_MS").trimmed();
    if (!env.isEmpty()) {
        bool ok = false;
        const int value = env.toInt(&ok);
        if (ok && value >= 0) {
            ms = value;
        }
    }
    return ms;
}

void DocumentTab::restoreEditorFocusAfterOverlay()
{
    if (!editor_ || !isVisible()) {
        return;
    }
    QWidget* fw = QApplication::focusWidget();
    if (!fw || !fw->isVisible()) {
        editor_->setFocus(Qt::OtherFocusReason);
    }
}

void DocumentTab::hideLoadOverlayNow()
{
    loadingHideTimer_.stop();
    if (loadingOverlay_ && (loadingOverlay_->isActive() || loadingOverlay_->isVisible())) {
        loadingOverlay_->hideNow();
    }
    if (loadOverlayActive_) {
        loadOverlayActive_ = false;
        restoreEditorFocusAfterOverlay();
        emit loadingChanged(false);
    }
}

void DocumentTab::completeLoadOverlayWithCheck()
{
    if (!loadOverlayActive_) {
        return;
    }
    if (!loadingOverlay_ || !loadingOverlay_->isActive() || !isVisible()) {
        hideLoadOverlayNow();
        return;
    }
    loadingOverlay_->setStage(3, 4, QStringLiteral("已就绪"));
    loadingOverlay_->showCompleted(QStringLiteral("已就绪"), QStringLiteral("文档已准备就绪"));
    // 完成态对勾停留/淡出结束后 LoadingOverlay 自身 hideNow，经 visibilityChanged 发出 loadingChanged(false)
}

void DocumentTab::finishLoadOverlay(bool handoffToPreview)
{
    if (!loadOverlayActive_) {
        return;
    }
    loadingHideTimer_.stop();
    if (handoffToPreview) {
        if (!loadingOverlay_ || !loadingOverlay_->isActive()) {
            hideLoadOverlayNow();
            return;
        }
        if (!isVisible() || loadingOverlay_->isReduceMotion()) {
            loadingOverlay_->hideNow();
        } else {
            loadingOverlay_->hideAnimated(120);
        }
        return;
    }
    const int minMs = effectiveLoadingMinDisplayMs();
    const qint64 elapsed = loadOverlayElapsed_.isValid() ? loadOverlayElapsed_.elapsed() : minMs;
    if (minMs > 0 && elapsed < minMs && isVisible()) {
        loadingHideTimer_.start(static_cast<int>(minMs - elapsed));
        return;
    }
    completeLoadOverlayWithCheck();
}

void DocumentTab::emitLoadStage(LoadStage stage, const QString& detail)
{
    loadStage_ = stage;
    loadDetail_ = detail;
    emit loadStageChanged(stage, detail);
    updateLoadOverlayStage(stage, detail);
}

void DocumentTab::updateLoadOverlayStage(LoadStage stage, const QString& detail)
{
    if (!loadingOverlay_ || !loadOverlayActive_ || loadingOverlay_->isFading()) {
        return;
    }
    if (stage == LoadStage::Idle || stage == LoadStage::FillingPreview || stage == LoadStage::Finalize
        || stage == LoadStage::Ready || stage == LoadStage::Failed || stage == LoadStage::Cancelled) {
        return;
    }
    int index = 1;
    switch (stage) {
    case LoadStage::Queued:
        index = 0;
        break;
    case LoadStage::Reading:
    case LoadStage::SourceReady:
        index = 1;
        break;
    case LoadStage::PreparingPreview:
        index = 2;
        break;
    default:
        index = 1;
        break;
    }
    loadingOverlay_->setStage(index, 4, detail);
    if (loadingOverlay_->isActive()) {
        loadingOverlay_->showIndeterminate(QStringLiteral("正在打开文档"), detail);
    }
}

void DocumentTab::maybeEmitLoadFinished(bool ok, const QString& error)
{
    if (!loadAsync_ || loadFinishedEmitted_) {
        return;
    }
    loadFinishedEmitted_ = true;
    emit loadFinished(ok, error);
}

void DocumentTab::beginLoadSession(const QString& fileName, qint64 byteSize, bool async,
                                   const QString& detail, bool showMainOverlay)
{
    const bool oldAsyncInFlight = loadInFlight_ && loadAsync_ && !loadFinishedEmitted_;
    if (sourceInstallActive_) {
        abortChunkedSourceInstall();
    }
    ++loadEpoch_;
    if (loadCancel_) {
        loadCancel_->store(true);
        loadCancel_.reset();
    }
    loadCancel_ = std::make_shared<std::atomic_bool>(false);
    sourceInstallTimer_.stop();
    previewTimer_.stop();
    analysisTimer_.stop();
    cancelIncrementalBuild();
    pendingHeading_.active = false;
    loadingInProgress_ = false;

    loadInFlight_ = true;
    loadAsync_ = async;
    loadHandoffDone_ = false;
    loadFinishedEmitted_ = false;
    loadSessionActive_ = true;
    loadStage_ = LoadStage::Idle;
    loadFileName_ = fileName;
    loadByteSize_ = byteSize;
    loadDetail_ = detail;
    loadTextFromMeta_ = false;
    previewDeferredHidden_ = false;
    loadSourceCommitted_ = false;
    pendingLoadPreviewPrep_ = false;
    loadPreviewBuildActive_ = false;

    if (oldAsyncInFlight) {
        // 旧异步请求被新请求取代：发出结束信号，避免调用方悬挂（旧 epoch 结果随后被丢弃）
        emit loadFinished(false, QStringLiteral("已被新的加载请求取消"));
    }
    if (loadOverlayActive_ && !showMainOverlay) {
        hideLoadOverlayNow();
    }
    emitLoadStage(LoadStage::Queued, QStringLiteral("等待读取"));
    if (showMainOverlay) {
        showLoadOverlay(fileName, detail, 1);
    }
    emitLoadStage(LoadStage::Reading, detail);
}

void DocumentTab::installSourceSync(const QString& text)
{
    QSignalBlocker blocker(editor_);
    QSignalBlocker docBlocker(editor_->document());
    editor_->setPlainText(text);
}

void DocumentTab::startChunkedSourceInstall()
{
    sourceInstallActive_ = true;
    sourceInstallEpoch_ = loadEpoch_;
    sourceInstallOffset_ = 0;
    sourceInstallBackupValid_ = true;
    sourceInstallBackupText_ = editor_->toPlainText();
    sourceInstallBackupModified_ = editor_->document()->isModified();
    sourceInstallBackupCursor_ = editor_->textCursor().position();
    sourceInstallBackupScroll_ = editor_->verticalScrollBar()->value();
    loadingInProgress_ = true;
    if (highlighter_) {
        highlighter_->setActive(false, false);
        highlighterAttached_ = false;
    }
    {
        QSignalBlocker blocker(editor_);
        QSignalBlocker docBlocker(editor_->document());
        editor_->document()->setUndoRedoEnabled(false);
        editor_->document()->clear();
    }
    sourceInstallTimer_.start();
}

void DocumentTab::abortChunkedSourceInstall()
{
    sourceInstallTimer_.stop();
    if (!sourceInstallActive_) {
        return;
    }
    sourceInstallActive_ = false;
    loadingInProgress_ = false;
    const bool backupModified = sourceInstallBackupModified_;
    if (sourceInstallBackupValid_) {
        {
            QSignalBlocker blocker(editor_);
            QSignalBlocker docBlocker(editor_->document());
            editor_->setPlainText(sourceInstallBackupText_);
            editor_->document()->setModified(backupModified);
        }
        QTextCursor restoredCursor(editor_->document());
        restoredCursor.setPosition(
            qBound(0, sourceInstallBackupCursor_, qMax(0, editor_->document()->characterCount() - 1)));
        editor_->setTextCursor(restoredCursor);
        editor_->verticalScrollBar()->setValue(sourceInstallBackupScroll_);
        // 说明：setPlainText 回滚会重置文档撤销栈，无法在不保留整份旧文档快照的前提下完整恢复撤销历史。
    }
    sourceInstallBackupValid_ = false;
    sourceInstallBackupText_.clear();
    sourceInstallBackupCursor_ = 0;
    sourceInstallBackupScroll_ = 0;
    {
        // 恢复高亮器可能触发重新着色：屏蔽信号并在之后还原修改标记，避免回滚被误判为已编辑
        QSignalBlocker blocker(editor_);
        QSignalBlocker docBlocker(editor_->document());
        updateLargeFilePolicy(true);
        if (editor_ && editor_->document()) {
            editor_->document()->setModified(backupModified);
        }
    }
}

void DocumentTab::commitLoadedFileSource(bool asyncLoad)
{
    loadSourceCommitted_ = true;
    filePath_ = pendingLoadPath_;
    untitled_ = pendingLoadUntitled_;
    meta_ = pendingLoadData_;
    previewPaused_ = false;
    previewPlaceholder_ = true;
    previewDirty_ = false;
    invalidateScrollSyncAnchors();
    headingCacheValid_ = false;
    {
        QSignalBlocker blocker(editor_);
        QSignalBlocker docBlocker(editor_->document());
        editor_->document()->setModified(false);
    }
    irModelDirty_ = true;
    if (editor_->document()->characterCount() <= kInlineEditMaxChars + 1024) {
        refreshIrModel();
    }
    {
        QSignalBlocker blocker(editor_);
        QSignalBlocker docBlocker(editor_->document());
        updateLargeFilePolicy(true);
        editor_->document()->setModified(false);
    }
    if (watcher_) {
        watcher_->setFile(filePath_);
    }
    emit cursorPositionChanged(1, 1);
    loadingInProgress_ = false;
    if (asyncLoad) {
        const int chars = editor_->document()->characterCount();
        if (chars > kAnalysisMaxChars) {
            refreshAnalysis();
            return;
        }
        // 大文档统计/大纲移出 GUI 线程，避免装入后单帧阻塞
        const QString analysisText = meta_.text;
        const int revision = editor_->document()->revision();
        const quint64 epoch = loadEpoch_;
        auto* watcher = new QFutureWatcher<AsyncAnalysisResult>(this);
        connect(watcher, &QFutureWatcher<AsyncAnalysisResult>::finished, this,
                [this, watcher, epoch, revision]() {
                    const AsyncAnalysisResult result = watcher->result();
                    watcher->deleteLater();
                    if (epoch != loadEpoch_ || !editor_
                        || editor_->document()->revision() != revision) {
                        return;
                    }
                    headingCache_ = result.headings;
                    headingCacheRevision_ = revision;
                    headingCacheValid_ = true;
                    emit statsChanged(result.stats);
                    emit headingsChanged(result.headings);
                });
        QThreadPool* analysisPool = loadPool_ ? loadPool_ : QThreadPool::globalInstance();
        watcher->setFuture(QtConcurrent::run(analysisPool, [analysisText]() {
            AsyncAnalysisResult result;
            result.stats = computeStats(analysisText);
            result.headings = extractHeadings(analysisText);
            return result;
        }));
    } else {
        refreshAnalysis();
    }
}

void DocumentTab::completeSourcePhase(bool asyncLoad)
{
    pendingLoadPreviewPrep_ = false;
    if (!previewActive()) {
        previewDirty_ = true;
        finishLoadSessionSourceOnly(asyncLoad, false);
        return;
    }
    if (asyncLoad && !isVisible()) {
        // 后台/隐藏标签：先完成源文档加载，预览延后到标签激活时再启动
        previewDirty_ = true;
        previewDeferredHidden_ = true;
        finishLoadSessionSourceOnly(asyncLoad, true);
        return;
    }
    const int chars = editor_->document()->characterCount();
    if (irMode_) {
        if (chars <= kSyncPreviewMaxChars) {
            emitLoadStage(LoadStage::PreparingPreview, QStringLiteral("正在解析 Markdown"));
            refreshPreview(false);
            finishLoadSessionSourceOnly(asyncLoad, false, true);
            return;
        }
        // 大文档超过 IR 映射上限：与小文档失败路径一致退出 IR，再走增量预览（仍归属本次加载会话）
        emitLoadStage(LoadStage::PreparingPreview, QStringLiteral("正在解析 Markdown"));
        const QString message = QStringLiteral("文档超过 64K 字符（当前 %1 字符），无法建立即时渲染映射").arg(chars);
        emit statusMessage(message + QStringLiteral("，已退出即时渲染模式"));
        pendingLoadPreviewPrep_ = true;
        leaveIrModeInternal();
        if (previewPrepInFlight_) {
            // leaveIrModeInternal 已触发新主题/普通预览刷新，本次加载会话继续等待该准备交棒
            return;
        }
        pendingLoadPreviewPrep_ = false;
        if (!autoPreviewAllowed()) {
            refreshPreview(false);
            finishLoadSessionSourceOnly(asyncLoad, false);
            return;
        }
        if (previewActive()) {
            pendingLoadPreviewPrep_ = true;
            startIncrementalPreview(false);
        } else {
            previewDirty_ = true;
            finishLoadSessionSourceOnly(asyncLoad, false);
        }
        return;
    }
    if (!autoPreviewAllowed()) {
        refreshPreview(false);
        finishLoadSessionSourceOnly(asyncLoad, false);
        return;
    }
    emitLoadStage(LoadStage::PreparingPreview, QStringLiteral("正在解析 Markdown"));
    if (chars <= kSyncPreviewMaxChars) {
        refreshPreview(false);
        finishLoadSessionSourceOnly(asyncLoad, false, true);
        return;
    }
    pendingLoadPreviewPrep_ = true;
    startIncrementalPreview(false);
}

void DocumentTab::finishLoadSessionSourceOnly(bool asyncLoad, bool deferPreview, bool alreadyPrepared)
{
    Q_UNUSED(alreadyPrepared);
    loadInFlight_ = false;
    loadHandoffDone_ = true;
    pendingLoadPreviewPrep_ = false;
    loadPreviewBuildActive_ = false;
    loadSourceCommitted_ = false;
    loadSessionActive_ = false;
    emitLoadStage(LoadStage::Ready,
                  deferPreview ? QStringLiteral("源文档已就绪") : QStringLiteral("已就绪"));
    if (asyncLoad) {
        maybeEmitLoadFinished(true, QString());
    }
    finishLoadOverlay(false);
}

void DocumentTab::failLoadSession(const QString& error)
{
    sourceInstallTimer_.stop();
    if (sourceInstallActive_) {
        abortChunkedSourceInstall();
    }
    loadingInProgress_ = false;
    loadInFlight_ = false;
    loadSessionActive_ = false;
    loadHandoffDone_ = true;
    loadSourceCommitted_ = false;
    pendingLoadPreviewPrep_ = false;
    loadPreviewBuildActive_ = false;
    previewDeferredHidden_ = false;
    emitLoadStage(LoadStage::Failed, error);
    maybeEmitLoadFinished(false, error);
    hideLoadOverlayNow();
}

void DocumentTab::cancelLoad()
{
    const bool wasInFlight = loadInFlight_;
    const bool wasSession = loadSessionActive_;
    const bool wasAsync = loadAsync_;
    ++loadEpoch_;
    if (loadCancel_) {
        loadCancel_->store(true);
        loadCancel_.reset();
    }
    if (sourceInstallActive_) {
        abortChunkedSourceInstall();
    }
    sourceInstallTimer_.stop();
    previewTimer_.stop();
    analysisTimer_.stop();
    cancelIncrementalBuild();
    pendingHeading_.active = false;
    loadingInProgress_ = false;
    loadInFlight_ = false;
    loadSessionActive_ = false;
    loadHandoffDone_ = true;
    loadSourceCommitted_ = false;
    pendingLoadPreviewPrep_ = false;
    loadPreviewBuildActive_ = false;
    previewDeferredHidden_ = false;
    if (wasInFlight || wasSession) {
        emitLoadStage(LoadStage::Cancelled, QStringLiteral("已取消"));
    }
    if (wasInFlight && wasAsync) {
        maybeEmitLoadFinished(false, QStringLiteral("已取消"));
    }
    hideLoadOverlayNow();
}

void DocumentTab::beginLoadFile(const QString& path)
{
    if (hasActiveIrEdit()) {
        QString irErr;
        if (!commitIrBlockEdit(&irErr)) {
            emit statusMessage(irErr);
            // 清理可能存在的旧加载事务/遮罩后经统一失败收尾，确保只按 maybeEmit 发一次错误信号
            cancelLoad();
            loadAsync_ = true;
            loadInFlight_ = true;
            loadSessionActive_ = true;
            loadHandoffDone_ = false;
            loadFinishedEmitted_ = false;
            failLoadSession(irErr);
            return;
        }
    }
    const QFileInfo fi(path);
    const qint64 fileSize = fi.exists() ? fi.size() : 0;
    const QString fileName = fi.fileName().isEmpty() ? QStringLiteral("文档") : fi.fileName();
    const QString detail = QStringLiteral("正在读取文件 · %1").arg(formatLoadSize(fileSize));
    beginLoadSession(fileName, fileSize, true, detail,
                     fi.exists() && fileLikelyLargeDocument(path, fileSize));

    const quint64 epoch = loadEpoch_;
    const std::shared_ptr<std::atomic_bool> token = loadCancel_;
    auto* watcher = new QFutureWatcher<LoadResult>(this);
    connect(watcher, &QFutureWatcher<LoadResult>::finished, this, [this, watcher, epoch, token, path]() {
        const LoadResult result = watcher->result();
        watcher->deleteLater();
        if (epoch != loadEpoch_ || !loadInFlight_ || (token && token->load())) {
            return;
        }
        if (!result.ok) {
            failLoadSession(result.error);
            return;
        }
        const QString detailNow = QStringLiteral("正在读取文件 · %1").arg(formatLoadSize(loadByteSize_));
        if (!loadOverlayActive_ && result.data.text.size() >= kLargeDocLoadChars) {
            showLoadOverlay(loadFileName_, detailNow, 1);
        }
        pendingLoadData_ = result.data;
        pendingLoadPath_ = QFileInfo(path).absoluteFilePath();
        pendingLoadUntitled_ = false;
        emitLoadStage(LoadStage::SourceReady, QStringLiteral("正在准备编辑与预览"));
        loadTextFromMeta_ = true;
        loadingInProgress_ = true;
        if (pendingLoadData_.text.size() >= kChunkedInstallMinChars && isVisible()) {
            startChunkedSourceInstall();
        } else {
            installSourceSync(pendingLoadData_.text);
            commitLoadedFileSource(true);
            completeSourcePhase(true);
        }
    });
    QThreadPool* readPool = loadPool_ ? loadPool_ : QThreadPool::globalInstance();
    watcher->setFuture(QtConcurrent::run(readPool, [path, token]() -> LoadResult {
        LoadResult result = loadTextFileCancellable(path, token);
        if (token && token->load()) {
            result.ok = false;
            result.error = QStringLiteral("已取消");
        }
        return result;
    }));
}

bool DocumentTab::loadFile(const QString& path, QString* error)
{
    if (hasActiveIrEdit()) {
        QString irErr;
        if (!commitIrBlockEdit(&irErr)) {
            if (error) {
                *error = irErr;
            }
            emit statusMessage(irErr);
            return false;
        }
    }
    const QFileInfo fi(path);
    const qint64 fileSize = fi.exists() ? fi.size() : 0;
    const QString fileName = fi.fileName().isEmpty() ? QStringLiteral("文档") : fi.fileName();
    const QString detail = QStringLiteral("正在读取文件 · %1").arg(formatLoadSize(fileSize));
    beginLoadSession(fileName, fileSize, false, detail,
                     fi.exists() && fileLikelyLargeDocument(path, fileSize));

    loadingInProgress_ = true;
    const LoadResult result = loadTextFile(path);
    if (!result.ok) {
        if (error) {
            *error = result.error;
        }
        failLoadSession(result.error);
        return false;
    }
    if (!loadOverlayActive_ && result.data.text.size() >= kLargeDocLoadChars) {
        showLoadOverlay(loadFileName_, detail, 1);
    }
    pendingLoadData_ = result.data;
    pendingLoadPath_ = fi.absoluteFilePath();
    pendingLoadUntitled_ = false;
    emitLoadStage(LoadStage::SourceReady, QStringLiteral("正在准备编辑与预览"));
    loadTextFromMeta_ = true;
    installSourceSync(pendingLoadData_.text);
    commitLoadedFileSource(false);
    completeSourcePhase(false);
    return true;
}

void DocumentTab::setUntitledText(const QString& text)
{
    if (hasActiveIrEdit()) {
        QString irErr;
        if (!commitIrBlockEdit(&irErr)) {
            emit statusMessage(irErr);
            return;
        }
    }
    const bool large = text.size() >= kLargeDocLoadChars;
    const qint64 byteSize = large ? text.toUtf8().size() : text.size();
    const QString detail = QStringLiteral("正在准备编辑与预览 · %1").arg(formatLoadSize(byteSize));
    beginLoadSession(QStringLiteral("文档"), byteSize, false, detail, large);
    loadingInProgress_ = true;
    emitLoadStage(LoadStage::SourceReady, QStringLiteral("正在准备编辑与预览"));

    filePath_.clear();
    untitled_ = true;
    meta_ = TextFileData();
    meta_.text = text;
    previewPaused_ = false;
    previewPlaceholder_ = true;
    previewDirty_ = false;
    invalidateScrollSyncAnchors();
    headingCacheValid_ = false;
    installSourceSync(text);
    editor_->document()->setModified(false);
    irModelDirty_ = true;
    if (editor_->document()->characterCount() <= kInlineEditMaxChars + 1024) {
        refreshIrModel();
    }
    updateLargeFilePolicy(true);
    if (watcher_) {
        watcher_->clear();
    }
    emit cursorPositionChanged(1, 1);
    loadingInProgress_ = false;
    loadTextFromMeta_ = true;
    refreshAnalysis();
    completeSourcePhase(false);
}

void DocumentTab::setTextFromDraft(const QString& text, int cursorPosition)
{
    if (hasActiveIrEdit()) {
        QString irErr;
        if (!commitIrBlockEdit(&irErr)) {
            emit statusMessage(irErr);
            return;
        }
    }
    const bool large = text.size() >= kLargeDocLoadChars;
    const qint64 byteSize = large ? text.toUtf8().size() : text.size();
    const QString detail = QStringLiteral("正在准备编辑与预览 · %1").arg(formatLoadSize(byteSize));
    beginLoadSession(QStringLiteral("文档"), byteSize, false, detail, large);
    loadingInProgress_ = true;
    emitLoadStage(LoadStage::SourceReady, QStringLiteral("正在准备编辑与预览"));

    previewPaused_ = false;
    previewPlaceholder_ = true;
    previewDirty_ = false;
    invalidateScrollSyncAnchors();
    headingCacheValid_ = false;
    installSourceSync(text);
    updateLargeFilePolicy(true);
    irModelDirty_ = true;
    if (editor_->document()->characterCount() <= kInlineEditMaxChars + 1024) {
        refreshIrModel();
    }
    loadingInProgress_ = false;
    loadTextFromMeta_ = false;
    refreshAnalysis();
    completeSourcePhase(false);
    editor_->document()->setModified(true);
    setCursorPosition(cursorPosition);
    if (watcher_) {
        if (filePath_.isEmpty()) {
            watcher_->clear();
        } else {
            watcher_->setFile(filePath_);
        }
    }
}

QString DocumentTab::saveImageToAssets(const QImage& image, QString* markdownPath, QString* error)
{
    if (image.isNull()) {
        if (error) {
            *error = QStringLiteral("图片内容为空");
        }
        return QString();
    }
    const bool fileBacked = !untitled_ && !filePath_.isEmpty();
    const QString assetsDir = fileBacked
                                  ? baseDirectory() + QStringLiteral("/assets")
                                  : QDir::tempPath() + QStringLiteral("/QingMo-images");
    if (!QDir().mkpath(assetsDir)) {
        if (error) {
            *error = QStringLiteral("无法创建图片目录：%1").arg(assetsDir);
        }
        return QString();
    }
    const QString fileName = QStringLiteral("image-%1-%2.png")
                                 .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")))
                                 .arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
    const QString fullPath = assetsDir + QLatin1Char('/') + fileName;
    if (!image.save(fullPath, "PNG")) {
        if (error) {
            *error = QStringLiteral("保存图片失败：%1").arg(fullPath);
        }
        return QString();
    }
    if (markdownPath) {
        *markdownPath = fileBacked ? QStringLiteral("assets/") + fileName : fullPath;
    }
    return fullPath;
}

void DocumentTab::insertImage(const QImage& image)
{
    QString mdPath;
    QString error;
    const QString savedPath = saveImageToAssets(image, &mdPath, &error);
    if (savedPath.isEmpty()) {
        emit statusMessage(error);
        return;
    }
    const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(mdPath, "/"));
    const QString snippet = QStringLiteral("![图片](%1)").arg(encoded);
    QTextCursor cursor = editor_->textCursor();
    cursor.insertText(snippet);
    editor_->setTextCursor(cursor);
    emit statusMessage(QStringLiteral("图片已保存：%1").arg(savedPath));
}

bool DocumentTab::saveToFile(const QString& path, QString* error)
{
    if (hasActiveIrEdit()) {
        QString irErr;
        if (!commitIrBlockEdit(&irErr)) {
            if (error) {
                *error = irErr;
            }
            emit statusMessage(irErr);
            return false;
        }
    }
    const QString oldBaseDir = baseDirectory();
    TextFileData data;
    data.text = editor_->toPlainText();
    data.encoding = meta_.encoding;
    data.eol = meta_.eol;
    if (!saveTextFile(path, data, error)) {
        return false;
    }
    filePath_ = QFileInfo(path).absoluteFilePath();
    untitled_ = false;
    meta_.text = data.text;
    meta_.mixedEol = false;
    editor_->document()->setModified(false);
    if (watcher_) {
        watcher_->setFile(filePath_);
    }
    if (irMode_ && baseDirectory() != oldBaseDir) {
        if (!rebuildIrPreview()) {
            const QString err = irLastBuildError_.isEmpty()
                ? QStringLiteral("无法建立即时渲染预览映射")
                : irLastBuildError_;
            emit statusMessage(err + QStringLiteral("，已退出即时渲染模式"));
            leaveIrModeInternal();
        }
    }
    return true;
}

namespace {

/** 主题将指定主题色分隔线转为带背景色的 nbsp 段落。 */
bool irPreviewBlockIsThemedHr(const QTextBlock& block, const Theme& theme)
{
    if (!theme.hrColor.isValid() || !block.isValid()) {
        return false;
    }
    const QTextBlockFormat bf = block.blockFormat();
    if (bf.background().style() == Qt::NoBrush
        || bf.background().color().rgb() != theme.hrColor.rgb()) {
        return false;
    }
    QString text = block.text();
    text.remove(QChar(0x00A0));
    return text.trimmed().isEmpty();
}

/** 预览块是否表示分隔线（原生 <hr> 或主题化段落）。 */
bool irPreviewBlockIsHr(const QTextBlock& block, const Theme& theme)
{
    if (!block.isValid()) {
        return false;
    }
    return block.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
        || irPreviewBlockIsThemedHr(block, theme);
}

/** 预览块是否仅包含图片（文本只含对象替换字符/空白）。 */
bool irPreviewBlockIsImageOnly(const QTextBlock& block)
{
    if (!block.isValid()) {
        return false;
    }
    bool hasImage = false;
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (fragment.isValid() && fragment.charFormat().isImageFormat()) {
            hasImage = true;
            break;
        }
    }
    if (!hasImage) {
        return false;
    }
    QString text = block.text();
    text.remove(QChar::ObjectReplacementCharacter);
    return text.trimmed().isEmpty();
}

/** 预览块是否位于顶层（不在表格单元格或列表项内部）。 */
bool irPreviewBlockIsTopLevel(const QTextBlock& block)
{
    if (!block.isValid()) {
        return false;
    }
    QTextBlock copy = block;
    if (QTextCursor(copy).currentTable() != nullptr) {
        return false;
    }
    return block.textList() == nullptr;
}

/** 预览块内是否包含指定 scheme 的图片片段。 */
bool irPreviewBlockHasImageScheme(const QTextBlock& block, const QString& schemePrefix)
{
    if (!block.isValid()) {
        return false;
    }
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (!fragment.isValid()) {
            continue;
        }
        const QTextCharFormat cf = fragment.charFormat();
        if (cf.isImageFormat() && cf.toImageFormat().name().startsWith(schemePrefix)) {
            return true;
        }
    }
    return false;
}

/** 预览块内是否包含普通本地/链接图片（非图表/公式内部资源）。 */
bool irPreviewBlockHasRegularImage(const QTextBlock& block)
{
    if (!block.isValid()) {
        return false;
    }
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (!fragment.isValid()) {
            continue;
        }
        const QTextCharFormat cf = fragment.charFormat();
        if (!cf.isImageFormat()) {
            continue;
        }
        const QString name = cf.toImageFormat().name();
        if (!name.startsWith(QStringLiteral("qingmo-diagram://"))
            && !name.startsWith(QStringLiteral("qingmo-math://"))) {
            return true;
        }
    }
    return false;
}

/** 预览块是否为普通图片段落（顶层、仅图片、非图表/公式内部资源）。 */
bool irPreviewBlockIsRegularImageOnly(const QTextBlock& block)
{
    return irPreviewBlockIsTopLevel(block) && irPreviewBlockIsImageOnly(block)
        && irPreviewBlockHasRegularImage(block);
}

/** 预览块是否为 Mermaid 图表图片块。 */
bool irPreviewBlockIsDiagramImage(const QTextBlock& block)
{
    return irPreviewBlockIsTopLevel(block)
        && irPreviewBlockHasImageScheme(block, QStringLiteral("qingmo-diagram://"));
}

/** 预览块是否为公式图片块。 */
bool irPreviewBlockIsMathImage(const QTextBlock& block)
{
    return irPreviewBlockIsTopLevel(block)
        && irPreviewBlockHasImageScheme(block, QStringLiteral("qingmo-math://"));
}

} // namespace

void DocumentTab::refreshIrModel()
{
    if (!editor_) {
        return;
    }
    irModel_.setText(editor_->toPlainText());
    irModelDirty_ = false;
}

bool DocumentTab::canEnterIrMode(QString* reason) const
{
    auto fail = [reason](const QString& message) {
        if (reason) {
            *reason = message;
        }
        return false;
    };
    if (!editor_) {
        return fail(QStringLiteral("当前没有可编辑文档"));
    }
    const QString keptView = previewOnly_ ? QStringLiteral("已保持当前视图")
                                          : (previewVisible_ ? QStringLiteral("已保持分屏模式")
                                                             : QStringLiteral("已保持纯源码模式"));
    const QString text = editor_->toPlainText();
    if (text.size() > kInlineEditMaxChars) {
        return fail(QStringLiteral("文档超过 64K 字符（当前 %1 字符），无法进入即时渲染模式，%2")
                        .arg(text.size())
                        .arg(keptView));
    }
    const BlockParseResult parsed = parseBlocks(text);
    if (!parsed.complete) {
        QString detail = parsed.warning;
        const QString suffix = QStringLiteral("，暂不支持即时渲染内联编辑");
        if (detail.endsWith(suffix)) {
            detail.chop(suffix.size());
        }
        if (detail.isEmpty()) {
            detail = QStringLiteral("包含不支持的块结构");
        }
        return fail(QStringLiteral("文档包含 IR 模式暂不支持的块：%1，%2").arg(detail, keptView));
    }
    if (parsed.blocks.size() > kIrMaxBlocks) {
        return fail(QStringLiteral("文档包含 %1 个顶层块，超过即时渲染上限（%2 块），%3")
                        .arg(parsed.blocks.size())
                        .arg(kIrMaxBlocks)
                        .arg(keptView));
    }
    if (reason) {
        reason->clear();
    }
    return true;
}

bool DocumentTab::hasActiveIrEdit() const
{
    return irMode_ && irActiveBlockIndex_ >= 0 && irEditor_ != nullptr;
}

void DocumentTab::updateIrEditorAppearance()
{
    if (!irEditor_) {
        return;
    }
    irEditor_->setTheme(theme_);
    irEditor_->setEditorFontSize(editor_ ? editor_->editorFontSize() : 11);
}

void DocumentTab::cancelIrBlockEdit()
{
    if (irActiveBlockIndex_ < 0 && !irEditor_) {
        return;
    }
    irActiveBlockIndex_ = -1;
    irActiveBlock_ = SourceBlock();
    irActiveOriginalText_.clear();
    if (irEditor_) {
        irEditor_->hide();
    }
    if (irMode_ && preview_) {
        preview_->setFocus();
    }
}

void DocumentTab::onIrEditorCommitRequested()
{
    commitIrBlockEdit(nullptr);
}

bool DocumentTab::commitIrBlockEdit(QString* error)
{
    if (!irMode_ || irActiveBlockIndex_ < 0 || !irEditor_) {
        return true;
    }
    auto fail = [this, error](const QString& message) {
        if (error) {
            *error = message;
        }
        emit statusMessage(message);
        return false;
    };
    const QString currentText = editor_->toPlainText();
    const SourceBlock active = irActiveBlock_;
    if (active.index < 0 || active.startOffset < 0 || active.endOffset < active.startOffset
        || active.endOffset > currentText.size()) {
        return fail(QStringLiteral("提交失败：目标块范围已失效"));
    }
    const QString currentSlice
        = currentText.mid(active.startOffset, active.endOffset - active.startOffset);
    if (currentSlice != irActiveOriginalText_) {
        return fail(QStringLiteral("源文已被外部修改，已拒绝提交当前块的编辑"));
    }
    const QString newText = irEditor_->text();
    if (newText == irActiveOriginalText_) {
        // 未修改：直接关闭，不产生撤销步或脏标记。
        cancelIrBlockEdit();
        return true;
    }

    QTextDocument* doc = editor_->document();
    QTextCursor cursor(doc);
    cursor.beginEditBlock();
    cursor.setPosition(active.startOffset);
    cursor.setPosition(active.endOffset, QTextCursor::KeepAnchor);
    cursor.insertText(newText);
    cursor.endEditBlock();
    previewTimer_.stop();

    irActiveBlockIndex_ = -1;
    irActiveBlock_ = SourceBlock();
    irActiveOriginalText_.clear();
    if (irEditor_) {
        irEditor_->hide();
    }

    const QString updatedText = editor_->toPlainText();
    irModel_.setText(updatedText);
    irModelDirty_ = false;
    QString why;
    if (!canEnterIrMode(&why)) {
        emit statusMessage(why + QStringLiteral("，已退出即时渲染模式"));
        leaveIrModeInternal();
        return true;
    }
    if (!rebuildIrPreview()) {
        const QString message = irLastBuildError_.isEmpty()
            ? QStringLiteral("无法建立即时渲染预览映射")
            : irLastBuildError_;
        emit statusMessage(message + QStringLiteral("，已退出即时渲染模式"));
        leaveIrModeInternal();
        return true;
    }
    if (preview_) {
        preview_->setFocus();
    }
    return true;
}

void DocumentTab::leaveIrModeInternal()
{
    if (!irMode_) {
        return;
    }
    if (irEditor_) {
        irEditor_->hide();
    }
    irActiveBlockIndex_ = -1;
    irActiveBlock_ = SourceBlock();
    irActiveOriginalText_.clear();
    irSwallowClickRelease_ = false;
    irMode_ = false;
    irPreviewBlockOwner_.clear();
    irBlockPreviewRanges_.clear();
    const bool restoreOnly = irRestorePreviewOnly_;
    const bool restoreVisible = irRestorePreviewVisible_;
    previewOnly_ = restoreOnly;
    previewVisible_ = restoreVisible;
    invalidateScrollSyncAnchors();
    clearPreviewLinkHover();
    if (editorSide_) {
        editorSide_->setVisible(!restoreOnly);
    }
    if (preview_) {
        preview_->setAccessibleName(QString());
        preview_->setAccessibleDescription(QString());
        preview_->show();
    }
    if (previewContainer_) {
        previewContainer_->setVisible(restoreOnly || restoreVisible);
    }
    if (restoreOnly || restoreVisible) {
        if (previewRestoreRatio_ >= 0.0) {
            pendingPreviewRestoreRatio_ = previewRestoreRatio_;
        }
        refreshPreview(false);
        applyPendingPreviewRatioIfAny();
    } else {
        previewDirty_ = true;
        previewTimer_.stop();
        cancelIncrementalBuild();
    }
    emit irModeChanged(false);
    notifyViewModeChanged();
    if (editor_ && editorSide_ && editorSide_->isVisible()) {
        editor_->setFocus();
    } else if (preview_) {
        preview_->setFocus();
    }
}

bool DocumentTab::setIrModeEnabled(bool enabled, QString* reason)
{
    beginViewModeTransition();
    QScopeGuard viewModeGuard([this]() { endViewModeTransition(); });
    if (!enabled) {
        if (!irMode_) {
            if (reason) {
                reason->clear();
            }
            return true;
        }
        if (hasActiveIrEdit()) {
            QString err;
            if (!commitIrBlockEdit(&err)) {
                if (reason) {
                    *reason = err;
                }
                emit statusMessage(err);
                return false;
            }
        }
        if (irMode_) {
            leaveIrModeInternal();
        }
        if (reason) {
            reason->clear();
        }
        return true;
    }

    if (irMode_) {
        if (reason) {
            reason->clear();
        }
        return true;
    }
    QString why;
    if (loadInFlight_) {
        // 切模式取消当前加载纪元，丢弃过期 worker 结果
        cancelLoad();
    } else if (previewPrepInFlight_ || buildDoc_ || hfRenderInFlight_) {
        cancelIncrementalBuild();
    }
    if (!canEnterIrMode(&why)) {
        if (reason) {
            *reason = why;
        }
        emit statusMessage(why);
        return false;
    }

    const bool oldPreviewOnly = previewOnly_;
    const bool oldPreviewVisible = previewVisible_;
    if (oldPreviewOnly || oldPreviewVisible) {
        savePreviewScrollRatioForModes();
    }
    pendingLayoutRestoreRatio_ = -1.0;
    irRestorePreviewOnly_ = oldPreviewOnly;
    irRestorePreviewVisible_ = oldPreviewVisible;
    previewOnly_ = false;
    previewVisible_ = true;
    invalidateScrollSyncAnchors();
    clearPreviewLinkHover();
    if (editorSide_) {
        editorSide_->setVisible(false);
    }
    showQTextDocumentBackend();
    if (previewContainer_) {
        previewContainer_->setVisible(true);
    }
    if (preview_) {
        preview_->setVisible(true);
    }
    if (layout()) {
        layout()->activate();
    }
    irMode_ = true;
    irModelDirty_ = true;
    updateIrEditorAppearance();
    if (!rebuildIrPreview()) {
        const QString err = irLastBuildError_.isEmpty()
            ? QStringLiteral("无法建立即时渲染预览映射")
            : irLastBuildError_;
        irMode_ = false;
        previewOnly_ = oldPreviewOnly;
        previewVisible_ = oldPreviewVisible;
        irPreviewBlockOwner_.clear();
        irBlockPreviewRanges_.clear();
        if (editorSide_) {
            editorSide_->setVisible(!oldPreviewOnly);
        }
        if (preview_) {
            preview_->setAccessibleName(QString());
            preview_->setAccessibleDescription(QString());
            preview_->show();
        }
        if (previewContainer_) {
            previewContainer_->setVisible(oldPreviewOnly ? true : oldPreviewVisible);
        }
        invalidateScrollSyncAnchors();
        if (oldPreviewOnly || oldPreviewVisible) {
            refreshPreview(false);
        } else {
            previewDirty_ = true;
            previewTimer_.stop();
            cancelIncrementalBuild();
        }
        if (reason) {
            *reason = err;
        }
        emit statusMessage(err);
        if (editor_ && editorSide_ && editorSide_->isVisible()) {
            editor_->setFocus();
        }
        return false;
    }
    if (preview_) {
        preview_->setAccessibleName(QStringLiteral("即时渲染预览：%1").arg(displayName()));
        preview_->setAccessibleDescription(
            QStringLiteral("点击块编辑 Markdown 原文，Esc 取消，Ctrl+Enter 提交，Ctrl+Alt+I 退出即时渲染"));
        preview_->setFocus();
    }
    emit statusMessage(QStringLiteral("即时渲染：点击块编辑 · Esc 取消 · Ctrl+Enter 提交"));
    emit irModeChanged(true);
    if (reason) {
        reason->clear();
    }
    return true;
}

bool DocumentTab::rebuildIrPreview()
{
    irLastBuildError_.clear();
    if (!irMode_ || !editor_ || !preview_) {
        irLastBuildError_ = QStringLiteral("即时渲染模式未启用");
        return false;
    }
    const QString text = editor_->toPlainText();
    if (text.size() > kInlineEditMaxChars) {
        irLastBuildError_
            = QStringLiteral("文档超过 64K 字符（当前 %1 字符），无法建立即时渲染映射").arg(text.size());
        return false;
    }
    if (irModelDirty_ || irModel_.text() != text) {
        irModel_.setText(text);
        irModelDirty_ = false;
    }
    const BlockParseResult& parseResult = irModel_.result();
    if (!parseResult.complete) {
        QString detail = parseResult.warning;
        const QString suffix = QStringLiteral("，暂不支持即时渲染内联编辑");
        if (detail.endsWith(suffix)) {
            detail.chop(suffix.size());
        }
        irLastBuildError_ = QStringLiteral("文档包含 IR 模式暂不支持的块：%1").arg(detail);
        return false;
    }
    const QVector<SourceBlock>& blocks = irModel_.blocks();
    if (blocks.size() > kIrMaxBlocks) {
        irLastBuildError_ = QStringLiteral("文档包含 %1 个顶层块，超过即时渲染上限（%2 块）")
                                .arg(blocks.size())
                                .arg(kIrMaxBlocks);
        return false;
    }

    irMermaidMarkerIndices_.clear();
    irDiagramImageIndices_.clear();
    irDiagramFailureIndices_.clear();
    irMathMarkerIndices_.clear();
    irMathImageIndices_.clear();
    irMathFailureIndices_.clear();

    enum class IrExpect : quint8 {
        None = 0,
        Anchor,
        SpecialHr,
        SpecialImage,
        SpecialDiagram,
        SpecialMath,
        PendingMermaid,
        PendingMath,
        Footnote
    };
    QVector<IrExpect> expect(blocks.size(), IrExpect::None);
    auto isSpecial = [](IrExpect e) {
        return e == IrExpect::SpecialHr || e == IrExpect::SpecialImage
            || e == IrExpect::SpecialDiagram || e == IrExpect::SpecialMath;
    };

    int frontMatterIndex = -1;
    QString bodyText = text;
    if (!blocks.isEmpty() && blocks.at(0).kind == SourceBlockKind::FrontMatter) {
        frontMatterIndex = 0;
        bodyText = text.mid(blocks.at(0).endOffset);
        expect[0] = IrExpect::Anchor;
    }
    const QString renderSource = preprocessEmbeds(bodyText);
    if (renderSource != bodyText) {
        irLastBuildError_ = QStringLiteral("文档包含嵌入预览内容，暂无法建立即时渲染块映射");
        return false;
    }
    RenderOptions renderOptions;
    renderOptions.linkTaskCheckboxes = true;
    renderOptions.darkTheme = theme_.dark;
    const QString rawHtml = renderMarkdownToHtml(renderSource, renderOptions);
    QString bodyHtml = rawHtml;
    QString footHtml;
    {
        const QString footMarker = QStringLiteral("<hr>\n<div class=\"footnotes\">");
        int footIdx = rawHtml.indexOf(footMarker);
        if (footIdx >= 0) {
            bodyHtml = rawHtml.left(footIdx);
            footHtml = rawHtml.mid(footIdx);
        } else {
            const int divIdx = rawHtml.indexOf(QStringLiteral("<div class=\"footnotes\">"));
            if (divIdx >= 0) {
                const int hrIdx = rawHtml.lastIndexOf(QStringLiteral("<hr>"), divIdx);
                if (hrIdx >= 0 && rawHtml.mid(hrIdx, divIdx - hrIdx).trimmed() == QStringLiteral("<hr>")) {
                    bodyHtml = rawHtml.left(hrIdx);
                    footHtml = rawHtml.mid(hrIdx);
                } else {
                    bodyHtml = rawHtml.left(divIdx);
                    footHtml = rawHtml.mid(divIdx);
                }
            }
        }
    }

    QString cardHtml;
    if (frontMatterIndex >= 0) {
        const QString fmText = blocks.at(frontMatterIndex).slice(text);
        const QStringList lines = fmText.split(QLatin1Char('\n'));
        QString escaped;
        for (int li = 0; li < lines.size(); ++li) {
            if (li > 0) {
                escaped += QStringLiteral("<br/>");
            }
            escaped += lines.at(li).toHtmlEscaped();
        }
        const QString muted = theme_.previewMuted.isValid() ? theme_.previewMuted.name()
                                                            : theme_.muted.name();
        const QString fg = theme_.previewText.isValid() ? theme_.previewText.name()
                                                        : theme_.text.name();
        const QString cardBg = theme_.previewCodeBg.isValid() ? theme_.previewCodeBg.name()
                                                              : theme_.previewBg.name();
        cardHtml = QStringLiteral(
                       "<p style=\"background-color:%1; color:%2; margin-top:8px; margin-bottom:12px;\">"
                       "%3<span style=\"color:%4;\"><b>Front Matter</b></span><br/>%5</p>")
                       .arg(cardBg, fg, irAnchorMarkup(frontMatterIndex))
                       .arg(muted, escaped);
    }

    QVector<IrHtmlElement> elements;
    QString parseErr;
    if (!parseTopLevelIrElements(bodyHtml, &elements, &parseErr)) {
        irLastBuildError_ = QStringLiteral("预览结构解析失败：%1").arg(parseErr);
        return false;
    }
    // 标题锚点（<a name="..."></a>）不是独立内容块，过滤后保持 IR 源块映射对齐
    {
        QVector<IrHtmlElement> filtered;
        filtered.reserve(elements.size());
        for (const IrHtmlElement& el : elements) {
            if (el.tag == QLatin1String("a")
                && !el.html.contains(QStringLiteral("href="), Qt::CaseInsensitive)) {
                continue;
            }
            filtered.append(el);
        }
        elements = filtered;
    }
    QString injectedBody;
    int bodyCursor = 0;
    int ei = 0;
    auto appendUntil = [&](int pos) {
        injectedBody += bodyHtml.mid(bodyCursor, pos - bodyCursor);
        bodyCursor = pos;
    };
    for (int bi = 0; bi < blocks.size(); ++bi) {
        const SourceBlock& block = blocks.at(bi);
        if (block.kind == SourceBlockKind::FrontMatter) {
            if (bi != frontMatterIndex) {
                irLastBuildError_ = QStringLiteral("Front Matter 位置异常");
                return false;
            }
            continue;
        }
        if (block.kind == SourceBlockKind::FootnoteDefinition) {
            expect[bi] = IrExpect::Footnote;
            continue;
        }
        if (block.kind == SourceBlockKind::ThematicBreak) {
            if (ei >= elements.size() || elements.at(ei).tag != QLatin1String("hr")) {
                irLastBuildError_ = QStringLiteral("预览结构与源块顺序不一致（块 %1）").arg(bi + 1);
                return false;
            }
            const IrHtmlElement el = elements.at(ei++);
            appendUntil(el.start);
            if (theme_.hrColor.isValid()) {
                injectedBody += QStringLiteral(
                                    "<p style=\"background-color:%1; color:%1; margin-top:%2px; "
                                    "margin-bottom:%3px; line-height:%4px;\">%5"
                                    "<span style=\"font-size:1pt;\">&#160;</span></p>")
                                    .arg(theme_.hrColor.name())
                                    .arg(theme_.hrMarginTop)
                                    .arg(theme_.hrMarginBottom)
                                    .arg(theme_.hrThickness)
                                    .arg(irAnchorMarkup(bi));
                expect[bi] = IrExpect::Anchor;
            } else {
                injectedBody += el.html;
                expect[bi] = IrExpect::SpecialHr;
            }
            bodyCursor = el.end;
            continue;
        }

        QStringList allowedTags;
        bool isList = false;
        bool isMath = false;
        bool isMermaid = false;
        switch (block.kind) {
        case SourceBlockKind::Heading:
            allowedTags << QStringLiteral("h1") << QStringLiteral("h2") << QStringLiteral("h3")
                        << QStringLiteral("h4") << QStringLiteral("h5") << QStringLiteral("h6");
            break;
        case SourceBlockKind::Paragraph:
            allowedTags << QStringLiteral("p");
            break;
        case SourceBlockKind::List:
            allowedTags << QStringLiteral("ul") << QStringLiteral("ol");
            isList = true;
            break;
        case SourceBlockKind::BlockQuote:
            allowedTags << QStringLiteral("blockquote");
            break;
        case SourceBlockKind::FencedCode:
            allowedTags << QStringLiteral("pre");
            isMermaid = irBlockIsMermaidFence(block.slice(text));
            break;
        case SourceBlockKind::Table:
            allowedTags << QStringLiteral("table");
            break;
        case SourceBlockKind::MathBlock:
            allowedTags << QStringLiteral("p");
            isMath = true;
            break;
        default:
            irLastBuildError_ = QStringLiteral("源块类型暂不支持即时编辑（块 %1）").arg(bi + 1);
            return false;
        }
        if (ei >= elements.size()) {
            irLastBuildError_ = QStringLiteral("预览结构与源块顺序不一致（块 %1）").arg(bi + 1);
            return false;
        }
        const IrHtmlElement firstEl = elements.at(ei);
        if (!allowedTags.contains(firstEl.tag)) {
            irLastBuildError_ = QStringLiteral("预览块类型与源块不一致（块 %1）").arg(bi + 1);
            return false;
        }
        if (isMath && !firstEl.html.contains(QStringLiteral("math-display"))) {
            irLastBuildError_ = QStringLiteral("预览结构与数学块不一致（块 %1）").arg(bi + 1);
            return false;
        }
        QVector<IrHtmlElement> group;
        group.append(firstEl);
        ++ei;
        if (isList) {
            while (ei < elements.size()
                   && (elements.at(ei).tag == QLatin1String("ul")
                       || elements.at(ei).tag == QLatin1String("ol"))) {
                group.append(elements.at(ei));
                ++ei;
            }
        }
        appendUntil(firstEl.start);
        QString modified;
        if (isMath) {
            modified = insertIrMarkerAttrInTag(firstEl.html, 0, bi);
            if (modified.isEmpty() || extractIrMarkerIndex(modified) != bi) {
                irLastBuildError_ = QStringLiteral("无法标记数学块（块 %1）").arg(bi + 1);
                return false;
            }
            irMathMarkerIndices_.insert(bi);
            expect[bi] = IrExpect::PendingMath;
        } else if (isMermaid) {
            modified = insertIrMarkerIntoFirstCodeTag(firstEl.html, bi);
            if (modified.isEmpty()) {
                irLastBuildError_ = QStringLiteral("无法标记 Mermaid 块（块 %1）").arg(bi + 1);
                return false;
            }
            irMermaidMarkerIndices_.insert(bi);
            expect[bi] = IrExpect::PendingMermaid;
        } else {
            const int textPos = findIrFirstTextPosition(firstEl.html);
            if (textPos >= 0) {
                modified = firstEl.html.left(textPos) + irAnchorMarkup(bi)
                    + firstEl.html.mid(textPos);
                expect[bi] = IrExpect::Anchor;
            } else if (block.kind == SourceBlockKind::Paragraph
                       || block.kind == SourceBlockKind::Heading) {
                modified = firstEl.html;
                expect[bi] = firstEl.html.contains(QStringLiteral("math-inline"))
                    ? IrExpect::SpecialMath
                    : IrExpect::SpecialImage;
            } else {
                irLastBuildError_ = QStringLiteral("无法定位块 %1 的预览内容").arg(bi + 1);
                return false;
            }
        }
        injectedBody += modified;
        bodyCursor = firstEl.end;
        for (int gi = 1; gi < group.size(); ++gi) {
            const IrHtmlElement& el = group.at(gi);
            appendUntil(el.start);
            injectedBody += el.html;
            bodyCursor = el.end;
        }
    }
    if (ei != elements.size()) {
        irLastBuildError_ = QStringLiteral("预览元素数量与源块不一致");
        return false;
    }
    injectedBody += bodyHtml.mid(bodyCursor);

    bool hadFootHtml = !footHtml.isEmpty();
    if (hadFootHtml) {
        const int liPos = footHtml.indexOf(QStringLiteral("<li"));
        QString modifiedFoot;
        if (liPos >= 0) {
            const int textPos = findIrFirstTextPosition(footHtml, liPos);
            if (textPos >= 0) {
                modifiedFoot = footHtml.left(textPos)
                    + QStringLiteral("<a name=\"%1\"></a>").arg(kIrFootnoteSentinel)
                    + footHtml.mid(textPos);
            }
        }
        if (modifiedFoot.isEmpty()) {
            irLastBuildError_ = QStringLiteral("脚注区域映射失败");
            return false;
        }
        footHtml = modifiedFoot;
    }

    QString combinedHtml;
    combinedHtml.reserve(cardHtml.size() + injectedBody.size() + footHtml.size());
    combinedHtml += cardHtml;
    combinedHtml += injectedBody;
    combinedHtml += footHtml;
    const QString baseDir = baseDirectory();
    QHash<QUrl, QImage> resources;
    QSet<QString> allowedImagePaths;
    irRenderContext_ = true;
    const QString themed = applyThemeTokens(combinedHtml, &allowedImagePaths);
    const QString withDiagrams = processDiagrams(themed, &resources);
    const QString processedHtml = processMath(withDiagrams, &resources);
    irRenderContext_ = false;

    bool pendingMissing = false;
    for (auto it = irMermaidMarkerIndices_.constBegin(); it != irMermaidMarkerIndices_.constEnd(); ++it) {
        const int idx = *it;
        if (idx < 0 || idx >= expect.size()) {
            pendingMissing = true;
            continue;
        }
        if (irDiagramImageIndices_.contains(idx)) {
            expect[idx] = IrExpect::SpecialDiagram;
        } else if (irDiagramFailureIndices_.contains(idx)) {
            expect[idx] = IrExpect::Anchor;
        } else {
            pendingMissing = true;
        }
    }
    for (auto it = irMathMarkerIndices_.constBegin(); it != irMathMarkerIndices_.constEnd(); ++it) {
        const int idx = *it;
        if (idx < 0 || idx >= expect.size()) {
            pendingMissing = true;
            continue;
        }
        if (irMathImageIndices_.contains(idx)) {
            expect[idx] = IrExpect::SpecialMath;
        } else if (irMathFailureIndices_.contains(idx)) {
            expect[idx] = IrExpect::Anchor;
        } else {
            pendingMissing = true;
        }
    }
    if (pendingMissing) {
        irLastBuildError_ = QStringLiteral("图表或公式块映射失败");
        return false;
    }

    const QScrollBar* oldSb = preview_->verticalScrollBar();
    const double oldRatio
        = (oldSb && oldSb->maximum() > 0) ? static_cast<double>(oldSb->value()) / oldSb->maximum() : 0.0;
    QTextDocument* doc = new PreviewDocument(baseDir, allowedImagePaths, preview_);
    doc->setUndoRedoEnabled(false);
    doc->setDocumentMargin(previewPageMargin());
    doc->setDefaultStyleSheet(previewStyleSheet());
    for (auto it = resources.constBegin(); it != resources.constEnd(); ++it) {
        doc->addResource(QTextDocument::ImageResource, it.key(), it.value());
    }
    doc->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
    doc->setHtml(processedHtml);

    auto failMap = [this, doc](const QString& message) {
        irLastBuildError_ = message;
        delete doc;
        return false;
    };

    const int docBlockCount = doc->blockCount();
    QHash<int, QPair<int, int>> anchorHits; // source index -> (blockNumber, position)
    bool sentinelFound = false;
    int sentinelBlock = -1;
    bool sentinelDuplicate = false;
    for (int bn = 0; bn < docBlockCount; ++bn) {
        const QTextBlock block = doc->findBlockByNumber(bn);
        if (!block.isValid()) {
            continue;
        }
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) {
                continue;
            }
            const QStringList names = fragment.charFormat().anchorNames();
            for (const QString& name : names) {
                if (name == kIrFootnoteSentinel) {
                    if (sentinelFound) {
                        sentinelDuplicate = true;
                    }
                    sentinelFound = true;
                    sentinelBlock = bn;
                } else if (name.startsWith(kIrAnchorPrefix)) {
                    bool ok = false;
                    const int idx = name.mid(kIrAnchorPrefix.size()).toInt(&ok);
                    if (!ok || idx < 0 || idx >= blocks.size()) {
                        return failMap(QStringLiteral("预览锚点编号无效"));
                    }
                    if (anchorHits.contains(idx)) {
                        return failMap(QStringLiteral("预览锚点重复（块 %1）").arg(idx + 1));
                    }
                    anchorHits.insert(idx, qMakePair(bn, fragment.position()));
                }
            }
        }
    }
    if (sentinelDuplicate) {
        return failMap(QStringLiteral("脚注区域锚点重复"));
    }
    for (int bi = 0; bi < blocks.size(); ++bi) {
        if (expect.at(bi) == IrExpect::Anchor && !anchorHits.contains(bi)) {
            return failMap(QStringLiteral("预览缺少块锚点（块 %1）").arg(bi + 1));
        }
    }
    for (auto it = anchorHits.constBegin(); it != anchorHits.constEnd(); ++it) {
        if (it.key() < 0 || it.key() >= expect.size() || expect.at(it.key()) != IrExpect::Anchor) {
            return failMap(QStringLiteral("预览锚点与源块不一致"));
        }
    }
    QVector<int> anchorOrder;
    for (int bi = 0; bi < blocks.size(); ++bi) {
        if (expect.at(bi) == IrExpect::Anchor) {
            anchorOrder.append(bi);
        }
    }
    int prevPos = -1;
    int prevBlock = -1;
    for (int idx : anchorOrder) {
        const QPair<int, int> hit = anchorHits.value(idx);
        if (hit.second <= prevPos || hit.first <= prevBlock) {
            return failMap(QStringLiteral("预览块顺序与源文不一致"));
        }
        prevPos = hit.second;
        prevBlock = hit.first;
    }
    if (hadFootHtml && !sentinelFound) {
        return failMap(QStringLiteral("脚注区域映射失败"));
    }
    int footRegionStart = -1;
    if (sentinelFound) {
        footRegionStart = sentinelBlock;
        if (footRegionStart > 0) {
            bool prevHasAnchor = false;
            for (auto it = anchorHits.constBegin(); it != anchorHits.constEnd(); ++it) {
                if (it.value().first == footRegionStart - 1) {
                    prevHasAnchor = true;
                    break;
                }
            }
            const QTextBlock prevBlockObj = doc->findBlockByNumber(footRegionStart - 1);
            if (!prevHasAnchor && irPreviewBlockIsHr(prevBlockObj, theme_)) {
                footRegionStart -= 1;
            }
        }
        for (auto it = anchorHits.constBegin(); it != anchorHits.constEnd(); ++it) {
            if (it.value().first >= footRegionStart) {
                return failMap(QStringLiteral("预览锚点位于脚注区域"));
            }
        }
    }

    QVector<int> owner(docBlockCount, -1);
    for (auto it = anchorHits.constBegin(); it != anchorHits.constEnd(); ++it) {
        const int bn = it.value().first;
        if (owner.at(bn) >= 0 && owner.at(bn) != it.key()) {
            return failMap(QStringLiteral("多个源块映射到同一预览块"));
        }
        owner[bn] = it.key();
    }
    QHash<QTextTable*, QVector<int>> tableGroups;
    QHash<QTextList*, QVector<int>> listGroups;
    for (int bn = 0; bn < docBlockCount; ++bn) {
        const QTextBlock block = doc->findBlockByNumber(bn);
        if (!block.isValid()) {
            continue;
        }
        QTextBlock copy = block;
        if (QTextTable* table = QTextCursor(copy).currentTable()) {
            tableGroups[table].append(bn);
        }
        if (QTextList* list = block.textList()) {
            listGroups[list].append(bn);
        }
    }
    auto propagateGroup = [this, &owner](const QVector<int>& group, const QString& what) {
        int found = -1;
        for (int bn : group) {
            if (owner.at(bn) >= 0) {
                if (found < 0) {
                    found = owner.at(bn);
                } else if (found != owner.at(bn)) {
                    irLastBuildError_ = QStringLiteral("%1跨越多个源块").arg(what);
                    return false;
                }
            }
        }
        if (found >= 0) {
            for (int bn : group) {
                if (owner.at(bn) < 0) {
                    owner[bn] = found;
                } else if (owner.at(bn) != found) {
                    irLastBuildError_ = QStringLiteral("%1跨越多个源块").arg(what);
                    return false;
                }
            }
        }
        return true;
    };
    for (auto it = tableGroups.constBegin(); it != tableGroups.constEnd(); ++it) {
        if (!propagateGroup(it.value(), QStringLiteral("表格"))) {
            return failMap(irLastBuildError_);
        }
    }
    for (auto it = listGroups.constBegin(); it != listGroups.constEnd(); ++it) {
        if (!propagateGroup(it.value(), QStringLiteral("列表"))) {
            return failMap(irLastBuildError_);
        }
    }

    auto blockMatchesSpecial = [this](const QTextBlock& block, IrExpect type) {
        switch (type) {
        case IrExpect::SpecialHr: {
            if (!irPreviewBlockIsHr(block, theme_)) {
                return false;
            }
            QTextBlock copy = block;
            return QTextCursor(copy).currentTable() == nullptr;
        }
        case IrExpect::SpecialImage:
            return irPreviewBlockIsRegularImageOnly(block);
        case IrExpect::SpecialDiagram:
            return irPreviewBlockIsDiagramImage(block);
        case IrExpect::SpecialMath:
            return irPreviewBlockIsMathImage(block);
        default:
            return false;
        }
    };
    struct SpecialReq {
        int sourceIndex = -1;
        IrExpect type = IrExpect::None;
    };
    auto processSegment = [&](int fromIdx, int toIdx, int lowerBlock, int upperBlock) {
        QVector<SpecialReq> reqs;
        for (int bi = fromIdx; bi < toIdx; ++bi) {
            if (bi < 0 || bi >= expect.size()) {
                continue;
            }
            const IrExpect e = expect.at(bi);
            if (isSpecial(e)) {
                reqs.append({bi, e});
            }
        }
        if (reqs.isEmpty()) {
            return true;
        }
        const int rangeStart = (lowerBlock >= 0) ? lowerBlock + 1 : 0;
        const int bodyEnd = (footRegionStart >= 0) ? footRegionStart - 1 : docBlockCount - 1;
        const int rangeEnd = (upperBlock >= 0) ? upperBlock - 1 : bodyEnd;
        if (rangeEnd < rangeStart) {
            irLastBuildError_ = QStringLiteral("特殊块缺少预览区域");
            return false;
        }
        QVector<int> candidates;
        for (int bn = rangeStart; bn <= rangeEnd && bn < docBlockCount; ++bn) {
            if (bn < 0 || owner.at(bn) >= 0) {
                continue;
            }
            const QTextBlock block = doc->findBlockByNumber(bn);
            if (!block.isValid()) {
                continue;
            }
            bool matched = false;
            for (const SpecialReq& req : reqs) {
                if (blockMatchesSpecial(block, req.type)) {
                    matched = true;
                    break;
                }
            }
            if (matched) {
                candidates.append(bn);
            }
        }
        if (candidates.size() != reqs.size()) {
            irLastBuildError_ = QStringLiteral("特殊块与预览内容数量不一致");
            return false;
        }
        for (int i = 0; i < reqs.size(); ++i) {
            const QTextBlock block = doc->findBlockByNumber(candidates.at(i));
            if (!blockMatchesSpecial(block, reqs.at(i).type)) {
                irLastBuildError_ = QStringLiteral("特殊块类型与预览内容不一致");
                return false;
            }
            owner[candidates.at(i)] = reqs.at(i).sourceIndex;
        }
        return true;
    };
    {
        int segStart = 0;
        int lowerBlock = -1;
        for (int aIdx : anchorOrder) {
            const int upperBlock = anchorHits.value(aIdx).first;
            if (!processSegment(segStart, aIdx, lowerBlock, upperBlock)) {
                return failMap(irLastBuildError_);
            }
            lowerBlock = upperBlock;
            segStart = aIdx + 1;
        }
        if (!processSegment(segStart, blocks.size(), lowerBlock, -1)) {
            return failMap(irLastBuildError_);
        }
    }

    if (footRegionStart >= 0) {
        for (int bn = footRegionStart; bn < docBlockCount; ++bn) {
            if (owner.at(bn) >= 0) {
                return failMap(QStringLiteral("脚注区域与正文映射冲突"));
            }
            owner[bn] = -2;
        }
    }
    int lastOwner = -1;
    for (int bn = 0; bn < docBlockCount; ++bn) {
        if (owner.at(bn) == -2) {
            continue;
        }
        if (owner.at(bn) >= 0) {
            lastOwner = owner.at(bn);
        } else if (lastOwner >= 0) {
            owner[bn] = lastOwner;
        }
    }
    QSet<int> mappedSources;
    for (int bn = 0; bn < docBlockCount; ++bn) {
        const int o = owner.at(bn);
        if (o >= 0 && o < blocks.size()) {
            mappedSources.insert(o);
        }
    }
    for (int bi = 0; bi < blocks.size(); ++bi) {
        const IrExpect e = expect.at(bi);
        if ((e == IrExpect::Anchor || isSpecial(e)) && !mappedSources.contains(bi)) {
            return failMap(QStringLiteral("块 %1 未能映射到预览区域").arg(bi + 1));
        }
        if (e == IrExpect::None) {
            return failMap(QStringLiteral("块 %1 类型未映射").arg(bi + 1));
        }
    }
    QVector<QPair<int, int>> ranges(blocks.size(), qMakePair(-1, -1));
    for (int bn = 0; bn < docBlockCount; ++bn) {
        const int o = owner.at(bn);
        if (o >= 0 && o < ranges.size()) {
            if (ranges[o].first < 0) {
                ranges[o].first = bn;
            }
            ranges[o].second = bn;
        }
    }

    // 记录注入锚点的原始字符格式，格式后处理会清理空 href 锚点的下划线与链接色。
    struct AnchorFmtSnapshot {
        int start = 0;
        int length = 0;
        bool hasFg = false;
        QBrush fg;
    };
    QVector<AnchorFmtSnapshot> anchorFmts;
    for (int bn = 0; bn < docBlockCount; ++bn) {
        const QTextBlock block = doc->findBlockByNumber(bn);
        if (!block.isValid()) {
            continue;
        }
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) {
                continue;
            }
            const QTextCharFormat cf = fragment.charFormat();
            if (!cf.anchorHref().isEmpty()) {
                continue;
            }
            bool ours = false;
            const QStringList names = cf.anchorNames();
            for (const QString& name : names) {
                if (name.startsWith(kIrAnchorPrefix) || name == kIrFootnoteSentinel) {
                    ours = true;
                    break;
                }
            }
            if (!ours) {
                continue;
            }
            AnchorFmtSnapshot snap;
            snap.start = fragment.position();
            snap.length = fragment.length();
            snap.hasFg = cf.hasProperty(QTextFormat::ForegroundBrush);
            snap.fg = cf.foreground();
            anchorFmts.append(snap);
        }
    }

    clearPreviewLinkHover();
    {
        BoolGuard guard(scrollSyncing_, true);
        QPointer<QTextDocument> oldDoc = preview_->document();
        preview_->setDocument(doc);
        if (!oldDoc.isNull() && oldDoc.data() != doc) {
            delete oldDoc.data();
        }
        applyThemeDocumentFormatting(doc);
        doc->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
        if (!anchorFmts.isEmpty()) {
            QHash<int, AnchorFmtSnapshot> byStart;
            for (const AnchorFmtSnapshot& snap : anchorFmts) {
                byStart.insert(snap.start, snap);
            }
            struct PendingFmt {
                int start = 0;
                int length = 0;
                QTextCharFormat format;
            };
            QVector<PendingFmt> pending;
            for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
                for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
                    const QTextFragment fragment = it.fragment();
                    if (!fragment.isValid()) {
                        continue;
                    }
                    const QTextCharFormat cf = fragment.charFormat();
                    if (!cf.anchorHref().isEmpty()) {
                        continue;
                    }
                    const auto snapIt = byStart.constFind(fragment.position());
                    if (snapIt == byStart.constEnd()) {
                        continue;
                    }
                    QTextCharFormat fmt = cf;
                    fmt.setUnderlineStyle(QTextCharFormat::NoUnderline);
                    fmt.clearProperty(QTextFormat::TextUnderlineColor);
                    if (snapIt.value().hasFg) {
                        fmt.setForeground(snapIt.value().fg);
                    } else {
                        fmt.clearProperty(QTextFormat::ForegroundBrush);
                    }
                    pending.append({fragment.position(), fragment.length(), fmt});
                }
            }
            for (const PendingFmt& p : pending) {
                QTextCursor c(doc);
                c.setPosition(p.start);
                c.setPosition(p.start + p.length, QTextCursor::KeepAnchor);
                c.setCharFormat(p.format);
            }
        }
        previewPlaceholder_ = false;
        previewPaused_ = false;
        previewDirty_ = false;
        previewStyledTheme_ = theme_;
        invalidateScrollSyncAnchors();
        QScrollBar* sb = preview_->verticalScrollBar();
        const int target = oldSb && oldSb->maximum() > 0
            ? qRound(oldRatio * sb->maximum())
            : 0;
        sb->setValue(qBound(0, target, sb->maximum()));
        lastPreviewScrollValue_ = sb->value();
    }
    irPreviewBlockOwner_ = owner;
    irBlockPreviewRanges_ = ranges;
    updateIrEditorAppearance();
    if (hasActiveIrEdit()) {
        if (irActiveBlockIndex_ < 0 || irActiveBlockIndex_ >= ranges.size()
            || ranges.at(irActiveBlockIndex_).first < 0) {
            cancelIrBlockEdit();
        } else {
            positionIrBlockEditor();
        }
    }
    return true;
}

QRect DocumentTab::irPreviewBlockViewportRect(const QTextBlock& block) const
{
    if (!preview_ || !block.isValid()) {
        return QRect();
    }
    QTextDocument* doc = preview_->document();
    if (!doc) {
        return QRect();
    }
    QAbstractTextDocumentLayout* layout = doc->documentLayout();
    if (!layout) {
        return QRect();
    }
    const QTextCursor cursor(block);
    const QRect cr = preview_->cursorRect(cursor);
    const QRectF br = layout->blockBoundingRect(block);
    const QPointF delta = QPointF(cr.topLeft()) - br.topLeft();
    QTextBlock copy = block;
    QRectF rect = br;
    if (QTextTable* table = QTextCursor(copy).currentTable()) {
        const QRectF frame = layout->frameBoundingRect(table);
        if (frame.isValid() && frame.height() > 0.0) {
            rect = frame;
        }
    }
    if (!rect.isValid() || rect.height() <= 0.0) {
        return QRect();
    }
    return rect.translated(delta).toAlignedRect();
}

QRect DocumentTab::irBlockViewportRect(int sourceIndex) const
{
    if (sourceIndex < 0 || sourceIndex >= irBlockPreviewRanges_.size()) {
        return QRect();
    }
    const QPair<int, int> range = irBlockPreviewRanges_.at(sourceIndex);
    if (range.first < 0 || range.second < range.first || !preview_) {
        return QRect();
    }
    QTextDocument* doc = preview_->document();
    if (!doc) {
        return QRect();
    }
    QAbstractTextDocumentLayout* layout = doc->documentLayout();
    if (!layout) {
        return QRect();
    }
    const QTextBlock firstBlock = doc->findBlockByNumber(range.first);
    if (!firstBlock.isValid()) {
        return QRect();
    }
    const QTextCursor firstCursor(firstBlock);
    const QRect cr = preview_->cursorRect(firstCursor);
    const QRectF br = layout->blockBoundingRect(firstBlock);
    const QPointF delta = QPointF(cr.topLeft()) - br.topLeft();
    QRectF united;
    QSet<QTextTable*> seenTables;
    for (int bn = range.first; bn <= range.second; ++bn) {
        const QTextBlock block = doc->findBlockByNumber(bn);
        if (!block.isValid() || !isIrPreviewContentBlock(block)) {
            continue;
        }
        QTextBlock copy = block;
        if (QTextTable* table = QTextCursor(copy).currentTable()) {
            if (seenTables.contains(table)) {
                continue;
            }
            seenTables.insert(table);
            const QRectF frame = layout->frameBoundingRect(table);
            if (frame.isValid() && frame.height() > 0.0) {
                const QRectF view = frame.translated(delta);
                united = united.isNull() ? view : united.united(view);
            }
            continue;
        }
        const QRectF r = layout->blockBoundingRect(block);
        if (!r.isValid() || r.height() <= 0.0) {
            continue;
        }
        const QRectF view = r.translated(delta);
        united = united.isNull() ? view : united.united(view);
    }
    if (united.isNull()) {
        return QRect();
    }
    return united.toAlignedRect();
}

bool DocumentTab::isIrPreviewContentBlock(const QTextBlock& block) const
{
    if (!block.isValid()) {
        return false;
    }
    if (block.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)) {
        return true;
    }
    QTextBlock copy = block;
    if (QTextCursor(copy).currentTable() != nullptr || block.textList() != nullptr) {
        return true;
    }
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (fragment.isValid() && fragment.charFormat().isImageFormat()) {
            return true;
        }
    }
    return !block.text().trimmed().isEmpty();
}

int DocumentTab::irPreviewSourceAt(const QPoint& pos, bool* isLink, bool* isBlank) const
{
    if (isLink) {
        *isLink = false;
    }
    if (isBlank) {
        *isBlank = false;
    }
    if (!irMode_ || !preview_) {
        return -1;
    }
    if (!preview_->viewport()->rect().contains(pos)) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    const QString href = preview_->anchorAt(pos);
    if (!href.isEmpty()) {
        if (isLink) {
            *isLink = true;
        }
        return -1;
    }
    QTextDocument* doc = preview_->document();
    if (!doc) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    const QTextCursor cursor = preview_->cursorForPosition(pos);
    const QTextBlock block = cursor.block();
    if (!block.isValid()) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    const int bn = block.blockNumber();
    if (bn < 0 || bn >= irPreviewBlockOwner_.size()) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    const int owner = irPreviewBlockOwner_.at(bn);
    if (owner == -2) {
        if (!isIrPreviewContentBlock(block)) {
            if (isBlank) {
                *isBlank = true;
            }
            return -1;
        }
        const QRect blockRect = irPreviewBlockViewportRect(block);
        if (!blockRect.isValid() || !blockRect.contains(pos)) {
            if (isBlank) {
                *isBlank = true;
            }
            return -1;
        }
        return -1;
    }
    if (owner < 0) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    if (!isIrPreviewContentBlock(block)) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    const QRect ownerRect = irBlockViewportRect(owner);
    if (!ownerRect.isValid() || !ownerRect.contains(pos)) {
        if (isBlank) {
            *isBlank = true;
        }
        return -1;
    }
    return owner;
}

void DocumentTab::openIrBlockEditor(int sourceIndex)
{
    if (!irMode_ || !preview_ || !irEditor_) {
        return;
    }
    const QString text = editor_->toPlainText();
    if (irModelDirty_ || irModel_.text() != text) {
        refreshIrModel();
        if (!rebuildIrPreview()) {
            const QString err = irLastBuildError_.isEmpty()
                ? QStringLiteral("无法建立即时渲染预览映射")
                : irLastBuildError_;
            emit statusMessage(err);
            return;
        }
    }
    if (sourceIndex < 0 || sourceIndex >= irModel_.blocks().size()
        || sourceIndex >= irBlockPreviewRanges_.size()
        || irBlockPreviewRanges_.at(sourceIndex).first < 0) {
        emit statusMessage(QStringLiteral("该块暂不支持即时编辑"));
        return;
    }
    const SourceBlock& block = irModel_.blocks().at(sourceIndex);
    if (!isSupportedForInlineEdit(block.kind) || block.startOffset < 0
        || block.endOffset < block.startOffset || block.endOffset > text.size()) {
        emit statusMessage(QStringLiteral("该块暂不支持即时编辑"));
        return;
    }
    if (hasActiveIrEdit()) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            if (!err.isEmpty()) {
                emit statusMessage(err);
            }
            return;
        }
    }
    irActiveBlockIndex_ = sourceIndex;
    irActiveBlock_ = block;
    irActiveOriginalText_ = block.slice(text);
    irSwallowClickRelease_ = false;
    updateIrEditorAppearance();
    const QString kindLabel = sourceBlockKindLabel(block.kind);
    irEditor_->prepare(kindLabel, block.startLine + 1, block.lineCount(), irActiveOriginalText_);
    // 可见提示同步展示块类型与行号（prepare 保留通用快捷键文案与 tooltip）。
    if (QLabel* hint = irEditor_->findChild<QLabel*>(QStringLiteral("IrBlockEditorHint"))) {
        const QString lineInfo = block.lineCount() > 1
            ? QStringLiteral("第 %1 行 · %2 行").arg(block.startLine + 1).arg(block.lineCount())
            : QStringLiteral("第 %1 行").arg(block.startLine + 1);
        hint->setText(QStringLiteral("%1 · %2 · Esc 取消 · Ctrl+Enter 提交")
                          .arg(kindLabel, lineInfo));
    }
    positionIrBlockEditor();
    if (irEditor_ && irEditor_->isVisible()) {
        irEditor_->raise();
        irEditor_->focusTextEdit();
    } else if (hasActiveIrEdit()) {
        cancelIrBlockEdit();
        emit statusMessage(QStringLiteral("无法定位目标块，已取消编辑"));
    }
}

void DocumentTab::positionIrBlockEditor()
{
    if (!irMode_ || !irEditor_ || !preview_ || !preview_->viewport()) {
        return;
    }
    if (!hasActiveIrEdit()) {
        return;
    }
    if (irActiveBlockIndex_ < 0 || irActiveBlockIndex_ >= irBlockPreviewRanges_.size()
        || irBlockPreviewRanges_.at(irActiveBlockIndex_).first < 0) {
        cancelIrBlockEdit();
        return;
    }
    const QRect viewportRect = preview_->viewport()->rect();
    const QRect blockRect = irBlockViewportRect(irActiveBlockIndex_);
    if (blockRect.isEmpty()) {
        return;
    }
    if (!blockRect.intersects(viewportRect)) {
        QString err;
        if (!commitIrBlockEdit(&err)) {
            if (!err.isEmpty()) {
                emit statusMessage(err);
            }
        }
        return;
    }
    irEditor_->updateGeometryForRect(blockRect, viewportRect);
    irEditor_->show();
    irEditor_->raise();
}

} // namespace qingmo
