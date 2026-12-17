// QingMo - 离线静态站点导出实现
#include "export/siteexporter.h"

#include "core/markdownrenderer.h"
#include "diagram/mermaidrenderer.h"
#include "rendering/mathrenderer.h"
#include "theme.h"
#include "themehtml.h"

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace qingmo {

namespace {

/** 单页正文渲染基础字号（pt），与预览/导出默认一致。 */
constexpr int kSiteFontPt = 11;
/** 1x1 透明 PNG data URI，用于替换缺失/越界/超限/不支持格式的图片。 */
const char* const kPlaceholderImageDataUri =
    "data:image/png;base64,"
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNkYAAAAAYAAjCB0C8AAAAASUVORK5CYII=";

// ---------------------------------------------------------------------------
// 通用文本/路径辅助
// ---------------------------------------------------------------------------

void setError(QString* error, const QString& message)
{
    if (error != nullptr) {
        *error = message;
    }
}

QString htmlEscape(const QString& text)
{
    QString out;
    out.reserve(text.size() + text.size() / 8);
    for (const QChar ch : text) {
        switch (ch.unicode()) {
        case '&':
            out += QStringLiteral("&amp;");
            break;
        case '<':
            out += QStringLiteral("&lt;");
            break;
        case '>':
            out += QStringLiteral("&gt;");
            break;
        case '"':
            out += QStringLiteral("&quot;");
            break;
        case '\'':
            out += QStringLiteral("&#39;");
            break;
        default:
            out += ch;
            break;
        }
    }
    return out;
}

QString htmlUnescape(const QString& text)
{
    QString out = text;
    out.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    out.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
    out.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    out.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    out.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return out;
}

/** 解码常见 HTML 命名实体与十进制/十六进制数字实体（用于标题/摘要纯文本）。 */
QString decodeHtmlEntities(const QString& text)
{
    if (!text.contains(QLatin1Char('&'))) {
        return text;
    }
    QString out;
    out.reserve(text.size());
    int i = 0;
    while (i < text.size()) {
        const QChar ch = text.at(i);
        if (ch != QLatin1Char('&')) {
            out += ch;
            ++i;
            continue;
        }
        const int semi = text.indexOf(QLatin1Char(';'), i + 1);
        if (semi < 0 || semi - i > 12) {
            out += ch;
            ++i;
            continue;
        }
        const QString entity = text.mid(i + 1, semi - i - 1);
        const QString lower = entity.toLower();
        bool handled = true;
        if (lower == QStringLiteral("amp")) {
            out += QLatin1Char('&');
        } else if (lower == QStringLiteral("lt")) {
            out += QLatin1Char('<');
        } else if (lower == QStringLiteral("gt")) {
            out += QLatin1Char('>');
        } else if (lower == QStringLiteral("quot")) {
            out += QLatin1Char('"');
        } else if (lower == QStringLiteral("apos") || entity == QStringLiteral("#39")) {
            out += QLatin1Char('\'');
        } else if (lower == QStringLiteral("nbsp")) {
            out += QLatin1Char(' ');
        } else if (entity.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            uint code = 0;
            if (entity.size() > 2
                && (entity.at(1) == QLatin1Char('x') || entity.at(1) == QLatin1Char('X'))) {
                code = entity.mid(2).toUInt(&ok, 16);
            } else {
                code = entity.mid(1).toUInt(&ok, 10);
            }
            if (ok && code > 0 && code <= 0x10FFFF) {
                out += QString::fromUcs4(&code, 1);
            } else {
                handled = false;
            }
        } else {
            handled = false;
        }
        if (handled) {
            i = semi + 1;
        } else {
            out += ch;
            ++i;
        }
    }
    return out;
}

/** 去除 HTML 标签并还原实体，得到纯文本（折叠空白）。 */
QString plainTextFromHtml(const QString& html)
{
    static const QRegularExpression tagRe(QStringLiteral("<[^>]*>"));
    QString text = html;
    text.remove(tagRe);
    text = decodeHtmlEntities(text);
    text.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    return text.trimmed();
}

QString colorHex(const QColor& color, const QString& fallback)
{
    return color.isValid() ? color.name() : fallback;
}

/** 规范化标题 slug：ASCII 小写、保留 Unicode 字母数字/下划线/连字符，空白转 '-'，标点丢弃。 */
QString slugifyHeading(const QString& text)
{
    QString out;
    out.reserve(text.size());
    bool lastDash = false;
    for (const QChar ch : text.trimmed()) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_')) {
            out += ch.toLower();
            lastDash = false;
        } else if (ch == QLatin1Char('-')) {
            if (!out.isEmpty() && !lastDash) {
                out += QLatin1Char('-');
                lastDash = true;
            }
        } else if (ch.isSpace()) {
            if (!out.isEmpty() && !lastDash) {
                out += QLatin1Char('-');
                lastDash = true;
            }
        }
        // 其余标点符号直接丢弃
    }
    while (out.endsWith(QLatin1Char('-'))) {
        out.chop(1);
    }
    if (out.isEmpty()) {
        out = QStringLiteral("section");
    }
    return out;
}

/** 文件名 slug：保留 Unicode 字母数字，其他字符转为 '-' 并折叠，长度上限 80。 */
QString slugifyFileBase(const QString& text)
{
    QString out;
    out.reserve(text.size());
    bool lastDash = false;
    for (const QChar ch : text.trimmed()) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_')) {
            out += ch.toLower();
            lastDash = false;
        } else if (ch == QLatin1Char('-') || ch.isSpace() || ch.isPunct() || ch.isSymbol()) {
            if (!out.isEmpty() && !lastDash) {
                out += QLatin1Char('-');
                lastDash = true;
            }
        }
    }
    while (out.endsWith(QLatin1Char('-'))) {
        out.chop(1);
    }
    if (out.size() > 80) {
        out.truncate(80);
        while (out.endsWith(QLatin1Char('-'))) {
            out.chop(1);
        }
    }
    if (out.isEmpty()) {
        out = QStringLiteral("note");
    }
    return out;
}

/** 去重 slug：大小写不敏感，碰撞追加 -2/-3…；结果写入 used。 */
QString uniqueSlug(const QString& base, QSet<QString>* used, int startIndex = 2)
{
    QString candidate = base.isEmpty() ? QStringLiteral("section") : base;
    int counter = startIndex;
    while (used->contains(candidate.toLower())) {
        candidate = base + QLatin1Char('-') + QString::number(counter++);
    }
    used->insert(candidate.toLower());
    return candidate;
}

/** 判断 canonicalPath 是否严格位于 canonicalBase 目录内部（已解析 .. 与符号链接）。 */
bool isInsideDirectory(const QString& canonicalBase, const QString& canonicalPath)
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

/**
 * 校验并按安全规则读取工作区内文件字节：普通文件、canonical 在工作区内、大小 ≤ maxBytes。
 */
bool readFileWithinRoot(const QString& path, const QString& canonicalRoot, qint64 maxBytes,
                        QByteArray* bytesOut, QString* reason)
{
    if (path.isEmpty()) {
        setError(reason, QStringLiteral("路径为空"));
        return false;
    }
    const QFileInfo info(path);
    if (!info.exists()) {
        setError(reason, QStringLiteral("文件不存在"));
        return false;
    }
    if (!info.isFile()) {
        setError(reason, QStringLiteral("不是普通文件"));
        return false;
    }
    if (info.size() < 0) {
        setError(reason, QStringLiteral("无法获取文件大小"));
        return false;
    }
    if (maxBytes > 0 && info.size() > maxBytes) {
        setError(reason, QStringLiteral("文件超过大小上限（%1 字节）").arg(maxBytes));
        return false;
    }
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        setError(reason, QStringLiteral("无法解析真实路径"));
        return false;
    }
    if (!isInsideDirectory(canonicalRoot, canonical)) {
        setError(reason, QStringLiteral("文件不在工作区内（拒绝路径穿越或符号链接逃逸）"));
        return false;
    }
    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(reason, QStringLiteral("无法读取文件（%1）").arg(file.errorString()));
        return false;
    }
    const qint64 limit = maxBytes > 0 ? static_cast<qint64>(maxBytes) : static_cast<qint64>(1) << 40;
    const QByteArray data = file.read(limit + 1);
    file.close();
    if (maxBytes > 0 && data.size() > maxBytes) {
        setError(reason, QStringLiteral("文件超过大小上限（%1 字节）").arg(maxBytes));
        return false;
    }
    *bytesOut = data;
    return true;
}

/**
 * 由站点相对页面路径与目标站点相对路径计算相对 URL（纯词法计算，不依赖当前工作目录）。
 * 例如：notes/a.html -> notes/b.html 得 "b.html"；notes/a.html -> media/x.png 得 "../media/x.png"。
 */
QString relativeUrl(const QString& fromPageRel, const QString& toSiteRel)
{
    const QString fromDir = QFileInfo(fromPageRel).path();
    if (fromDir.isEmpty() || fromDir == QStringLiteral(".")) {
        return toSiteRel;
    }
    const QStringList fromParts = fromDir.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const QStringList toParts = toSiteRel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    int common = 0;
    while (common < fromParts.size() && common < toParts.size()
           && fromParts.at(common) == toParts.at(common)) {
        ++common;
    }
    QStringList out;
    for (int i = common; i < fromParts.size(); ++i) {
        out.append(QStringLiteral(".."));
    }
    for (int i = common; i < toParts.size(); ++i) {
        out.append(toParts.at(i));
    }
    if (out.isEmpty()) {
        return QFileInfo(toSiteRel).fileName();
    }
    return out.join(QLatin1Char('/'));
}

/** 识别栅格图片魔数，返回规范扩展名（png/jpg/gif/bmp/webp）；无法识别返回空。 */
QString sniffRasterExtension(const QByteArray& bytes)
{
    static const unsigned char kPngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() >= 8 && std::memcmp(bytes.constData(), kPngSig, 8) == 0) {
        return QStringLiteral("png");
    }
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes.at(0)) == 0xFF
        && static_cast<unsigned char>(bytes.at(1)) == 0xD8
        && static_cast<unsigned char>(bytes.at(2)) == 0xFF) {
        return QStringLiteral("jpg");
    }
    if (bytes.size() >= 6
        && (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a"))) {
        return QStringLiteral("gif");
    }
    if (bytes.size() >= 2 && bytes.startsWith("BM")) {
        return QStringLiteral("bmp");
    }
    if (bytes.size() >= 12 && bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP") {
        return QStringLiteral("webp");
    }
    return QString();
}

/** 是否为允许的栅格图片扩展名。 */
bool isAllowedImageExtension(const QString& suffix)
{
    const QString s = suffix.toLower();
    return s == QStringLiteral("png") || s == QStringLiteral("jpg")
        || s == QStringLiteral("jpeg") || s == QStringLiteral("gif")
        || s == QStringLiteral("bmp") || s == QStringLiteral("webp");
}

/** 放行受支持的栅格 data URI（不接受 svg 等可能含脚本的类型）。 */
bool isAllowedRasterDataUri(const QString& src)
{
    static const QRegularExpression re(QStringLiteral("^data:image/(png|jpe?g|gif|bmp|webp)(;[^,]*)?,"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re.match(src).hasMatch();
}

/** 截断用于警告消息的原始文本，避免超长。 */
QString shortText(const QString& text, int maxChars = 80)
{
    return text.size() <= maxChars ? text : text.left(maxChars) + QStringLiteral("…");
}

/** 将 QImage 编码为 PNG data URI（写入 DPI 元数据保留逻辑尺寸）。 */
QString encodePngDataUri(const QImage& image, qreal dpr)
{
    QImage raw = image;
    raw.setDevicePixelRatio(1.0);
    const qreal dpi = 96.0 * (dpr > 0.0 ? dpr : 1.0);
    const int dotsPerMeter = qMax(1, qRound(dpi / 0.0254));
    raw.setDotsPerMeterX(dotsPerMeter);
    raw.setDotsPerMeterY(dotsPerMeter);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly)) {
        return QString();
    }
    raw.save(&buffer, "PNG");
    buffer.close();
    if (bytes.isEmpty()) {
        return QString();
    }
    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(bytes.toBase64());
}

/** 写入器：跟踪本次新建的文件与目录，失败时仅清理这些新增内容。 */
class ExportWriter
{
public:
    ExportWriter(const QString& rootDir, bool rootExisted)
        : root_(rootDir)
        , rootExisted_(rootExisted)
    {
    }

    bool rootExisted() const { return rootExisted_; }

    /** 创建目录（若不存在）；记录本次新建的每一级目录。 */
    bool ensureDir(const QString& absDir, QString* error)
    {
        if (absDir.isEmpty()) {
            return true;
        }
        const QFileInfo info(absDir);
        if (info.exists()) {
            if (!info.isDir()) {
                setError(error, QStringLiteral("路径不是目录：%1").arg(absDir));
                return false;
            }
            return true;
        }
        QStringList missing;
        QString cur = QDir::cleanPath(absDir);
        while (!cur.isEmpty()) {
            const QFileInfo curInfo(cur);
            if (curInfo.exists()) {
                break;
            }
            missing.prepend(cur);
            const QString parent = QFileInfo(cur).absolutePath();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
        if (!QDir().mkpath(absDir)) {
            setError(error, QStringLiteral("无法创建目录：%1").arg(absDir));
            return false;
        }
        for (int i = 0; i < missing.size(); ++i) {
            createdDirs_.append(missing.at(i));
        }
        return true;
    }

    /** 以 QSaveFile 原子写入站点相对路径文件。 */
    bool writeFile(const QString& relPath, const QByteArray& bytes, QString* error)
    {
        const QString abs = QDir(root_).absoluteFilePath(relPath);
        const QString parent = QFileInfo(abs).absolutePath();
        if (!ensureDir(parent, error)) {
            return false;
        }
        QSaveFile file(abs);
        if (!file.open(QIODevice::WriteOnly)) {
            setError(error, QStringLiteral("无法写入站点文件：%1（%2）").arg(relPath, file.errorString()));
            return false;
        }
        if (file.write(bytes) != bytes.size()) {
            const QString reason = file.errorString();
            file.cancelWriting();
            setError(error, QStringLiteral("写入站点文件失败：%1（%2）").arg(relPath, reason));
            return false;
        }
        if (!file.commit()) {
            setError(error, QStringLiteral("保存站点文件失败：%1（%2）").arg(relPath, file.errorString()));
            return false;
        }
        createdFiles_.append(abs);
        return true;
    }

    /** 失败清理：仅删除本次写入的文件与本次创建且已空的目录。 */
    void cleanup()
    {
        for (int i = createdFiles_.size() - 1; i >= 0; --i) {
            QFile::remove(createdFiles_.at(i));
        }
        for (int i = createdDirs_.size() - 1; i >= 0; --i) {
            const QFileInfo info(createdDirs_.at(i));
            if (!info.exists() || !info.isDir()) {
                continue;
            }
            QDir parent(info.absolutePath());
            parent.rmdir(info.fileName());
        }
        createdFiles_.clear();
        createdDirs_.clear();
    }

private:
    QString root_;
    bool rootExisted_ = false;
    QStringList createdFiles_;
    QStringList createdDirs_;
};

// ---------------------------------------------------------------------------
// 页面数据结构
// ---------------------------------------------------------------------------

struct HeadingInfo {
    /** 本页全部标题 id（小写）。 */
    QSet<QString> ids;
    /** 标题纯文本（小写）-> 实际 id（首个同名标题）。 */
    QHash<QString, QString> idByTextLower;
};

struct NotePage {
    QString path;
    QString title;
    QStringList tags;
    QString relPath;
    QString pagePath;
    QString markdownSource;
    QString bodyHtml;
    QString summary;
    HeadingInfo headings;
    int wordCount = 0;
};

struct TagGroup {
    QString display;
    QString anchor;
    QVector<int> pageIndices;
};

/** 重写阶段共享环境。 */
struct RewriteEnv {
    const WorkspaceIndex* index = nullptr;
    const WorkspaceSnapshot* snapshot = nullptr;
    const QVector<NotePage>* pages = nullptr;
    QHash<QString, int> pageIndexByPath;
    const SiteExportOptions* options = nullptr;
    ExportWriter* writer = nullptr;
    QString rootClean;
    QString rootCanon;
    QHash<QString, QString> mediaCache;
    QSet<QString> mediaNamesUsed;
    int mediaCount = 0;
    QStringList warnings;
    QSet<QString> warningSeen;
    QSet<QString> unresolvedWarned;
    QString error;
};

void addWarning(RewriteEnv* env, const QString& message)
{
    if (env->warningSeen.contains(message)) {
        return;
    }
    env->warningSeen.insert(message);
    env->warnings.append(message);
}

// ---------------------------------------------------------------------------
// Mermaid / 数学公式渲染
// ---------------------------------------------------------------------------

MermaidStyle mermaidStyleForTheme(const Theme& theme)
{
    MermaidStyle style;
    style.background = theme.previewBg.isValid() ? theme.previewBg : QColor(QStringLiteral("#FFFFFF"));
    style.text = theme.previewText.isValid() ? theme.previewText : QColor(QStringLiteral("#1F2328"));
    style.muted = theme.previewMuted.isValid() ? theme.previewMuted : QColor(QStringLiteral("#676F79"));
    style.accent = theme.accent.isValid() ? theme.accent : QColor(QStringLiteral("#085DC2"));
    style.border = theme.previewBorder.isValid() ? theme.previewBorder : QColor(QStringLiteral("#D0D7DE"));
    style.fontSizePx = 15;
    style.maxWidth = 720.0;
    style.scale = 2.0;
    return style;
}

QString processMermaidBlocks(const QString& html, const Theme& theme, const NotePage& page,
                             RewriteEnv* env)
{
    if (!html.contains(QStringLiteral("language-mermaid"))) {
        return html;
    }
    static const QRegularExpression mermaidRe(
        QStringLiteral("<pre><code class=\"[^\"]*language-mermaid[^\"]*\">([\\s\\S]*?)</code></pre>"));
    if (!mermaidRe.match(html).hasMatch()) {
        return html;
    }
    const MermaidStyle style = mermaidStyleForTheme(theme);
    QString out;
    out.reserve(html.size());
    int last = 0;
    QRegularExpressionMatchIterator it = mermaidRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString source = decodeHtmlEntities(m.captured(1)).trimmed();
        const MermaidResult result = renderMermaid(source, style);
        if (!result.ok || result.image.isNull()) {
            const QString err = result.error.isEmpty() ? QStringLiteral("未知错误") : result.error;
            addWarning(env, QStringLiteral("Mermaid 渲染失败（%1）：%2").arg(page.relPath, err));
            out += QStringLiteral("<p class=\"render-error\">Mermaid 渲染失败：%1</p>")
                       .arg(htmlEscape(err));
            out += m.captured(0);
            continue;
        }
        const QString src = encodePngDataUri(result.image, style.scale);
        if (src.isEmpty()) {
            out += m.captured(0);
            continue;
        }
        const int logicalW = qMax(1, qRound(result.image.width() / style.scale));
        const int logicalH = qMax(1, qRound(result.image.height() / style.scale));
        out += QStringLiteral("<p class=\"diagram\"><img src=\"%1\" width=\"%2\" height=\"%3\" "
                              "alt=\"Mermaid 图表\" /></p>")
                   .arg(src)
                   .arg(logicalW)
                   .arg(logicalH);
    }
    out += html.mid(last);
    return out;
}

QString processMathHtml(const QString& html, const Theme& theme)
{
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
    const int fontPx = qMax(8, qRound(kSiteFontPt * (96.0 / 72.0)));
    MathStyle baseStyle;
    baseStyle.foreground = theme.previewText.isValid() ? theme.previewText
                                                       : QColor(QStringLiteral("#1F2328"));
    baseStyle.background = QColor(Qt::transparent);
    baseStyle.fontFamily = themeBodyFontFamily(theme);
    baseStyle.fontSizePx = fontPx;
    baseStyle.dpiScale = 2.0;
    baseStyle.maxWidth = 680.0;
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
        const MathStyle& style = display ? displayStyle : baseStyle;
        const MathResult result = renderMath(source, style, display);
        if (!result.ok || result.image.isNull()) {
            out += m.captured(0);
            continue;
        }
        const qreal dpr = style.dpiScale;
        const int logicalW = qMax(1, qRound(result.image.width() / dpr));
        const int logicalH = qMax(1, qRound(result.image.height() / dpr));
        const QString src = encodePngDataUri(result.image, dpr);
        if (src.isEmpty()) {
            out += m.captured(0);
            continue;
        }
        const QString img = QStringLiteral(
            "<img src=\"%1\" width=\"%2\" height=\"%3\" alt=\"数学公式\" "
            "style=\"vertical-align:middle;\" />")
                                .arg(src)
                                .arg(logicalW)
                                .arg(logicalH);
        if (display) {
            out += QStringLiteral("<p class=\"math-display\" align=\"center\">") + img
                + QStringLiteral("</p>");
        } else {
            out += img;
        }
    }
    out += html.mid(last);
    return out;
}

// ---------------------------------------------------------------------------
// 标题 id 注入
// ---------------------------------------------------------------------------

/** 为正文中的 h1-h6 注入唯一 id，并记录标题文本/ id 映射用于 wiki 锚点解析。 */
void addHeadingIds(QString* html, HeadingInfo* info)
{
    static const QRegularExpression idRe(
        QStringLiteral("\\bid\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression headingRe(
        QStringLiteral("<h([1-6])([^>]*)>([\\s\\S]*?)</h\\1>"));

    QSet<QString> used;
    for (QRegularExpressionMatchIterator it = idRe.globalMatch(*html); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const QString id = m.capturedStart(1) >= 0 ? m.captured(1) : m.captured(2);
        if (!id.isEmpty()) {
            used.insert(id.toLower());
        }
    }

    QString out;
    out.reserve(html->size() + 256);
    int last = 0;
    for (QRegularExpressionMatchIterator it = headingRe.globalMatch(*html); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += html->mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString level = m.captured(1);
        const QString attrs = m.captured(2);
        const QString inner = m.captured(3);
        const QString plain = plainTextFromHtml(inner);
        QString id;
        const QRegularExpressionMatch existing = idRe.match(attrs);
        if (existing.hasMatch()) {
            id = existing.capturedStart(1) >= 0 ? existing.captured(1) : existing.captured(2);
            if (!id.isEmpty()) {
                used.insert(id.toLower());
            }
            out += QStringLiteral("<h%1%2>%3</h%1>").arg(level, attrs, inner);
        } else {
            const QString base = slugifyHeading(plain);
            id = uniqueSlug(base, &used, 2);
            out += QStringLiteral("<h%1 id=\"%2\"%3>%4</h%1>")
                      .arg(level, htmlEscape(id), attrs, inner);
        }
        if (!id.isEmpty()) {
            info->ids.insert(id);
            const QString key = plain.trimmed().toLower();
            if (!key.isEmpty() && !info->idByTextLower.contains(key)) {
                info->idByTextLower.insert(key, id);
            }
        }
    }
    out += html->mid(last);
    *html = out;
}

/** 解析 wiki 锚点：优先匹配标题文本，其次匹配 slug；找不到时仍返回 slug（浏览器忽略无效锚点）。 */
QString anchorForPage(const NotePage* page, const QString& heading)
{
    const QString trimmed = heading.trimmed();
    if (trimmed.isEmpty()) {
        return QString();
    }
    if (page != nullptr) {
        const QHash<QString, QString>::const_iterator it =
            page->headings.idByTextLower.constFind(trimmed.toLower());
        if (it != page->headings.idByTextLower.constEnd()) {
            return it.value();
        }
    }
    const QString slug = slugifyHeading(trimmed);
    if (page != nullptr && page->headings.ids.contains(slug)) {
        return slug;
    }
    return slug;
}

// ---------------------------------------------------------------------------
// HTML 链接/图片重写
// ---------------------------------------------------------------------------

/** 重写 wiki 链接：已解析 -> 相对 .html + 锚点；未解析 -> span 样式。 */
QString rewriteWikiLinks(const QString& html, NotePage* page, RewriteEnv* env)
{
    if (!html.contains(QStringLiteral("qingmo-wiki:"))) {
        return html;
    }
    static const QRegularExpression wikiRe(
        QStringLiteral("<a href=\"qingmo-wiki:([^\"]*)\" class=\"wikilink\">([\\s\\S]*?)</a>"));
    QString out;
    out.reserve(html.size());
    int last = 0;
    for (QRegularExpressionMatchIterator it = wikiRe.globalMatch(html); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString decoded = QUrl::fromPercentEncoding(htmlUnescape(m.captured(1)).toUtf8());
        const QString label = m.captured(2);
        QString targetPart = decoded;
        QString headingPart;
        const int hashPos = decoded.indexOf(QLatin1Char('#'));
        if (hashPos >= 0) {
            targetPart = decoded.left(hashPos);
            headingPart = decoded.mid(hashPos + 1);
        }
        targetPart = targetPart.trimmed();
        headingPart = headingPart.trimmed();

        if (targetPart.isEmpty()) {
            if (!headingPart.isEmpty()) {
                const QString anchor = anchorForPage(page, headingPart);
                out += QStringLiteral("<a href=\"#%1\" class=\"wikilink\">%2</a>")
                           .arg(htmlEscape(anchor), label);
            } else {
                out += label;
            }
            continue;
        }

        const QString resolved = env->index->resolveLinkTarget(targetPart, page->path);
        const QHash<QString, int>::const_iterator targetIt =
            env->pageIndexByPath.constFind(resolved);
        if (!resolved.isEmpty() && targetIt != env->pageIndexByPath.constEnd()) {
            const NotePage& targetPage = env->pages->at(targetIt.value());
            QString href = relativeUrl(page->pagePath, targetPage.pagePath);
            if (!headingPart.isEmpty()) {
                href += QLatin1Char('#') + anchorForPage(&targetPage, headingPart);
            }
            out += QStringLiteral("<a href=\"%1\" class=\"wikilink\">%2</a>")
                       .arg(htmlEscape(href), label);
            continue;
        }

        if (!env->unresolvedWarned.contains(targetPart)) {
            env->unresolvedWarned.insert(targetPart);
            addWarning(env, QStringLiteral("未解析 wiki 链接：%1").arg(targetPart));
        }
        out += QStringLiteral("<span class=\"wikilink-unresolved\" title=\"%1\">%2</span>")
                   .arg(htmlEscape(QStringLiteral("未解析链接：") + targetPart), label);
    }
    out += html.mid(last);
    return out;
}

/** 重写 Markdown 相对 .md 链接为站点相对 .html 页面。 */
QString rewriteMarkdownLinks(const QString& html, const NotePage& page, RewriteEnv* env)
{
    if (!html.contains(QStringLiteral("href="))) {
        return html;
    }
    static const QRegularExpression anchorRe(QStringLiteral("<a\\b[^>]*>"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression hrefRe(
        QStringLiteral("(\\bhref\\s*=\\s*)(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'=<>`]+))"),
        QRegularExpression::CaseInsensitiveOption);

    QString out;
    out.reserve(html.size());
    int last = 0;
    for (QRegularExpressionMatchIterator it = anchorRe.globalMatch(html); it.hasNext();) {
        const QRegularExpressionMatch tagMatch = it.next();
        const QString tag = tagMatch.captured(0);
        out += html.mid(last, tagMatch.capturedStart() - last);
        last = tagMatch.capturedEnd();

        const QRegularExpressionMatch hrefMatch = hrefRe.match(tag);
        if (!hrefMatch.hasMatch()) {
            out += tag;
            continue;
        }
        int valueGroup = 2;
        if (hrefMatch.capturedStart(2) < 0) {
            valueGroup = hrefMatch.capturedStart(3) >= 0 ? 3 : 4;
        }
        const QString rawHref = hrefMatch.captured(valueGroup);
        const QString href = htmlUnescape(rawHref).trimmed();
        if (href.isEmpty() || href.startsWith(QLatin1Char('#')) || href.startsWith(QStringLiteral("//"))) {
            out += tag;
            continue;
        }
        const int colon = href.indexOf(QLatin1Char(':'));
        const int slash = href.indexOf(QLatin1Char('/'));
        const int question = href.indexOf(QLatin1Char('?'));
        const int hash = href.indexOf(QLatin1Char('#'));
        if (colon >= 0 && (slash < 0 || colon < slash) && (question < 0 || colon < question)
            && (hash < 0 || colon < hash)) {
            out += tag;
            continue;
        }

        QString fragment;
        QString beforeHash = href;
        const int hashPos = href.indexOf(QLatin1Char('#'));
        if (hashPos >= 0) {
            // md4c 会对非 ASCII 片段做百分号编码；还原为与标题 id 一致的 UTF-8 文本
            const QString rawFragment = href.mid(hashPos + 1);
            fragment = QLatin1Char('#') + QUrl::fromPercentEncoding(rawFragment.toUtf8());
            beforeHash = href.left(hashPos);
        }
        QString query;
        QString pathPart = beforeHash;
        const int queryPos = beforeHash.indexOf(QLatin1Char('?'));
        if (queryPos >= 0) {
            query = beforeHash.mid(queryPos);
            pathPart = beforeHash.left(queryPos);
        }
        const QString decodedPath = QUrl::fromPercentEncoding(pathPart.toUtf8());
        const QString suffix = QFileInfo(decodedPath).suffix().toLower();
        if (suffix != QStringLiteral("md") && suffix != QStringLiteral("markdown")
            && suffix != QStringLiteral("mdown") && suffix != QStringLiteral("mkd")) {
            out += tag;
            continue;
        }

        QString candidate;
        if (decodedPath.startsWith(QLatin1Char('/'))) {
            candidate = QDir::cleanPath(env->rootClean + decodedPath);
        } else {
            candidate = QDir::cleanPath(QFileInfo(page.path).absolutePath() + QLatin1Char('/')
                                        + decodedPath);
        }
        const QHash<QString, int>::const_iterator targetIt =
            env->pageIndexByPath.constFind(candidate);
        if (targetIt == env->pageIndexByPath.constEnd()) {
            out += tag;
            continue;
        }
        const NotePage& targetPage = env->pages->at(targetIt.value());
        QString newHref = relativeUrl(page.pagePath, targetPage.pagePath) + query + fragment;
        QString newTag = tag;
        newTag.replace(hrefMatch.capturedStart(valueGroup), hrefMatch.capturedLength(valueGroup),
                       htmlEscape(newHref));
        out += newTag;
    }
    out += html.mid(last);
    return out;
}

/** 构造媒体文件名：ASCII 安全基名 + 工作区相对路径哈希 + 魔数扩展名。 */
QString makeMediaFileName(const QString& canonicalPath, const QString& rootCanon,
                          const QString& ext, const QSet<QString>& usedNames)
{
    const QString rawStem = QFileInfo(canonicalPath).completeBaseName().toLower();
    QString safe;
    bool lastDash = false;
    for (const QChar ch : rawStem) {
        if (ch.unicode() < 128 && (ch.isLetterOrNumber() || ch == QLatin1Char('_')
                                  || ch == QLatin1Char('-'))) {
            safe += ch;
            lastDash = false;
        } else if (!safe.isEmpty() && !lastDash) {
            safe += QLatin1Char('-');
            lastDash = true;
        }
    }
    while (safe.endsWith(QLatin1Char('-'))) {
        safe.chop(1);
    }
    if (safe.size() > 32) {
        safe.truncate(32);
        while (safe.endsWith(QLatin1Char('-'))) {
            safe.chop(1);
        }
    }
    if (safe.isEmpty()) {
        safe = QStringLiteral("img");
    }
    const QString relToRoot = QDir::fromNativeSeparators(
        QDir(rootCanon).relativeFilePath(canonicalPath));
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(relToRoot.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));
    QString name = QStringLiteral("%1-%2.%3").arg(safe, hash, ext);
    int counter = 2;
    while (usedNames.contains(name.toLower())) {
        name = QStringLiteral("%1-%2-%3.%4").arg(safe, hash).arg(counter++).arg(ext);
    }
    return name;
}

/** 重写本地图片：安全校验、复制到 media/ 并重写 src；非法/缺失替换为占位图并警告。 */
bool rewriteImages(const QString& html, NotePage* page, RewriteEnv* env, QString* resultOut)
{
    static const QRegularExpression imgRe(QStringLiteral("<img\\b[^>]*>"),
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression srcRe(
        QStringLiteral("(\\bsrc\\s*=\\s*)(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'=<>`]+))"),
        QRegularExpression::CaseInsensitiveOption);
    if (!html.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
        *resultOut = html;
        return true;
    }

    const QString placeholder = QString::fromLatin1(kPlaceholderImageDataUri);
    QString out;
    out.reserve(html.size());
    int last = 0;
    for (QRegularExpressionMatchIterator it = imgRe.globalMatch(html); it.hasNext();) {
        const QRegularExpressionMatch tagMatch = it.next();
        const QString tag = tagMatch.captured(0);
        out += html.mid(last, tagMatch.capturedStart() - last);
        last = tagMatch.capturedEnd();

        const QRegularExpressionMatch srcMatch = srcRe.match(tag);
        if (!srcMatch.hasMatch()) {
            out += tag;
            continue;
        }
        int valueGroup = 2;
        if (srcMatch.capturedStart(2) < 0) {
            valueGroup = srcMatch.capturedStart(3) >= 0 ? 3 : 4;
        }
        const QString rawSrc = srcMatch.captured(valueGroup);
        const QString src = htmlUnescape(rawSrc).trimmed();
        if (src.isEmpty()) {
            out += tag;
            continue;
        }

        const QString lower = src.toLower();
        QString replacement;
        bool replace = false;

        if (lower.startsWith(QStringLiteral("data:"))) {
            if (isAllowedRasterDataUri(src)) {
                out += tag;
                continue;
            }
            addWarning(env, QStringLiteral("已移除不受支持的 data 图片（%1）").arg(page->relPath));
            replacement = placeholder;
            replace = true;
        } else if (lower.startsWith(QStringLiteral("http://"))
                   || lower.startsWith(QStringLiteral("https://"))
                   || src.startsWith(QStringLiteral("//"))) {
            out += tag;
            continue;
        } else {
            const int colon = src.indexOf(QLatin1Char(':'));
            const int slash = src.indexOf(QLatin1Char('/'));
            if (colon >= 0 && (slash < 0 || colon < slash)) {
                addWarning(env, QStringLiteral("已阻止不安全的图片地址：%1（%2）")
                                      .arg(shortText(src), page->relPath));
                replacement = placeholder;
                replace = true;
            } else if (!env->options->includeAssets) {
                out += tag;
                continue;
            } else if (src.startsWith(QLatin1Char('/')) || src.startsWith(QLatin1Char('\\'))) {
                addWarning(env, QStringLiteral("已阻止工作区外的图片地址：%1（%2）")
                                      .arg(shortText(src), page->relPath));
                replacement = placeholder;
                replace = true;
            } else {
                QString decoded = QUrl::fromPercentEncoding(src.toUtf8());
                const int hashPos = decoded.indexOf(QLatin1Char('#'));
                if (hashPos >= 0) {
                    decoded.truncate(hashPos);
                }
                const int queryPos = decoded.indexOf(QLatin1Char('?'));
                if (queryPos >= 0) {
                    decoded.truncate(queryPos);
                }
                const QString suffix = QFileInfo(decoded).suffix().toLower();
                const bool extAllowed = isAllowedImageExtension(suffix);
                const bool basicInvalid = decoded.isEmpty() || decoded.contains(QChar::Null)
                    || decoded.startsWith(QLatin1Char('/')) || decoded.startsWith(QLatin1Char('\\'))
                    || QDir::isAbsolutePath(decoded);
                if (basicInvalid) {
                    addWarning(env, QStringLiteral("已阻止不安全的图片地址：%1（%2）")
                                          .arg(shortText(src), page->relPath));
                    replacement = placeholder;
                    replace = true;
                } else if (!extAllowed) {
                    addWarning(env, QStringLiteral("不支持的图片类型：%1（%2）")
                                          .arg(shortText(src), page->relPath));
                    replacement = placeholder;
                    replace = true;
                } else {
                    const QString candidate = QDir::cleanPath(
                        QFileInfo(page->path).absolutePath() + QLatin1Char('/') + decoded);
                    const QFileInfo info(candidate);
                    if (!info.exists() || !info.isFile()) {
                        addWarning(env, QStringLiteral("图片缺失：%1（%2）")
                                              .arg(shortText(decoded), page->relPath));
                        replacement = placeholder;
                        replace = true;
                    } else if (env->options->maxFileBytes > 0
                               && info.size() > env->options->maxFileBytes) {
                        addWarning(env, QStringLiteral("图片超过大小上限：%1（%2）")
                                              .arg(shortText(decoded), page->relPath));
                        replacement = placeholder;
                        replace = true;
                    } else {
                        const QString canonical = info.canonicalFilePath();
                        if (canonical.isEmpty()
                            || !isInsideDirectory(env->rootCanon, canonical)) {
                            addWarning(env, QStringLiteral("已阻止越界图片路径：%1（%2）")
                                                  .arg(shortText(decoded), page->relPath));
                            replacement = placeholder;
                            replace = true;
                        } else {
                            const QHash<QString, QString>::const_iterator cached =
                                env->mediaCache.constFind(canonical);
                            if (cached != env->mediaCache.constEnd()) {
                                replacement = relativeUrl(page->pagePath, cached.value());
                                replace = true;
                            } else {
                                QByteArray bytes;
                                QString reason;
                                if (!readFileWithinRoot(canonical, env->rootCanon,
                                                        env->options->maxFileBytes, &bytes,
                                                        &reason)) {
                                    addWarning(env, QStringLiteral("图片无法复制：%1（%2：%3）")
                                                          .arg(shortText(decoded), reason,
                                                               page->relPath));
                                    replacement = placeholder;
                                    replace = true;
                                } else {
                                    const QString ext = sniffRasterExtension(bytes);
                                    if (ext.isEmpty()) {
                                        addWarning(env, QStringLiteral("图片内容无法识别：%1（%2）")
                                                              .arg(shortText(decoded), page->relPath));
                                        replacement = placeholder;
                                        replace = true;
                                    } else {
                                        const QString mediaName = makeMediaFileName(
                                            canonical, env->rootCanon, ext,
                                            env->mediaNamesUsed);
                                        const QString mediaRel = QStringLiteral("media/") + mediaName;
                                        if (!env->writer->writeFile(mediaRel, bytes, &env->error)) {
                                            return false;
                                        }
                                        env->mediaNamesUsed.insert(mediaName.toLower());
                                        env->mediaCache.insert(canonical, mediaRel);
                                        ++env->mediaCount;
                                        replacement = relativeUrl(page->pagePath, mediaRel);
                                        replace = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (replace) {
            QString newTag = tag;
            newTag.replace(srcMatch.capturedStart(valueGroup),
                           srcMatch.capturedLength(valueGroup), replacement);
            out += newTag;
        } else {
            out += tag;
        }
    }
    out += html.mid(last);
    *resultOut = out;
    return true;
}

// ---------------------------------------------------------------------------
// 页面渲染
// ---------------------------------------------------------------------------

QString buildNotePageHtml(const NotePage& page, int pageIndex, const QVector<int>& ordered,
                          const QHash<QString, QString>& tagAnchorByLower, RewriteEnv* env)
{
    const SiteExportOptions& options = *env->options;
    const QString siteTitle = options.siteTitle.trimmed().isEmpty()
        ? (QFileInfo(env->rootClean).fileName().isEmpty() ? QStringLiteral("QingMo 知识站点")
                                                          : QFileInfo(env->rootClean).fileName())
        : options.siteTitle.trimmed();
    const QString homeRel = relativeUrl(page.pagePath, QStringLiteral("index.html"));

    QString html;
    html.reserve(page.bodyHtml.size() + 12000);
    html += QStringLiteral("<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n");
    html += QStringLiteral("<meta charset=\"utf-8\">\n");
    html += QStringLiteral("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n");
    html += QStringLiteral("<meta name=\"generator\" content=\"QingMo Static Site Export\">\n");
    html += QStringLiteral("<title>") + htmlEscape(page.title) + QStringLiteral(" · ")
        + htmlEscape(siteTitle) + QStringLiteral("</title>\n");
    html += QStringLiteral("<link rel=\"stylesheet\" href=\"")
        + htmlEscape(relativeUrl(page.pagePath, QStringLiteral("style.css")))
        + QStringLiteral("\">\n</head>\n<body>\n");

    // 顶栏
    html += QStringLiteral("<header class=\"site-header\"><div class=\"header-inner\">");
    html += QStringLiteral("<a class=\"brand\" href=\"") + htmlEscape(homeRel)
        + QStringLiteral("\">") + htmlEscape(siteTitle) + QStringLiteral("</a>");
    html += QStringLiteral("<nav class=\"breadcrumb\" aria-label=\"面包屑\">");
    html += QStringLiteral("<a href=\"") + htmlEscape(homeRel) + QStringLiteral("\">首页</a>");
    const QString dirPart = QFileInfo(page.relPath).path();
    if (!dirPart.isEmpty() && dirPart != QStringLiteral(".")) {
        html += QStringLiteral("<span class=\"sep\">/</span><span>")
            + htmlEscape(dirPart) + QStringLiteral("</span>");
    }
    html += QStringLiteral("<span class=\"sep\">/</span><span aria-current=\"page\">")
        + htmlEscape(page.title) + QStringLiteral("</span></nav>");
    if (options.includeSearch) {
        html += QStringLiteral("<form class=\"search-form\" action=\"") + htmlEscape(homeRel)
            + QStringLiteral("\" method=\"get\" role=\"search\">"
                             "<input type=\"search\" name=\"q\" placeholder=\"搜索笔记…\" "
                             "aria-label=\"搜索笔记\"><button type=\"submit\">搜索</button></form>");
    }
    html += QStringLiteral("</div></header>\n");

    html += QStringLiteral("<div class=\"layout\">\n");

    // 侧栏笔记列表
    html += QStringLiteral("<aside class=\"sidebar\" aria-label=\"笔记列表\">"
                           "<h2 class=\"sidebar-title\">笔记</h2><ul class=\"note-nav\">");
    for (int i = 0; i < ordered.size(); ++i) {
        const NotePage& target = env->pages->at(ordered.at(i));
        const bool active = ordered.at(i) == pageIndex;
        html += QStringLiteral("<li class=\"nav-item") + (active ? QStringLiteral(" active") : QString())
            + QStringLiteral("\"><a href=\"")
            + htmlEscape(relativeUrl(page.pagePath, target.pagePath))
            + QStringLiteral("\"");
        if (active) {
            html += QStringLiteral(" aria-current=\"page\"");
        }
        html += QStringLiteral(">") + htmlEscape(target.title) + QStringLiteral("</a>")
            + QStringLiteral("<span class=\"nav-path\">") + htmlEscape(target.relPath)
            + QStringLiteral("</span></li>");
    }
    html += QStringLiteral("</ul></aside>\n");

    html += QStringLiteral("<main class=\"content\">\n<article class=\"note\">\n");

    // 元信息
    html += QStringLiteral("<div class=\"note-meta\">");
    html += QStringLiteral("<span class=\"note-path\">") + htmlEscape(page.relPath)
        + QStringLiteral("</span>");
    html += QStringLiteral("<span class=\"note-words\">") + QString::number(page.wordCount)
        + QStringLiteral(" 字</span>");
    if (!page.tags.isEmpty()) {
        html += QStringLiteral("<span class=\"note-tags\">");
        for (int i = 0; i < page.tags.size(); ++i) {
            const QString& tag = page.tags.at(i);
            const QString anchor = tagAnchorByLower.value(tag.toLower());
            html += QStringLiteral("<a class=\"tag-chip\" href=\"")
                + htmlEscape(homeRel + QLatin1Char('#') + anchor) + QStringLiteral("\">#")
                + htmlEscape(tag) + QStringLiteral("</a>");
        }
        html += QStringLiteral("</span>");
    }
    html += QStringLiteral("</div>\n");

    // 正文
    html += QStringLiteral("<div class=\"note-body\">\n");
    if (!page.bodyHtml.contains(QStringLiteral("<h1"), Qt::CaseInsensitive)) {
        html += QStringLiteral("<h1 class=\"note-title\">") + htmlEscape(page.title)
            + QStringLiteral("</h1>\n");
    }
    html += page.bodyHtml;
    if (!page.bodyHtml.endsWith(QLatin1Char('\n'))) {
        html += QLatin1Char('\n');
    }
    html += QStringLiteral("</div>\n</article>\n");

    // 上一篇 / 下一篇（按 ordered 顺序定位当前页）
    int orderPos = -1;
    for (int i = 0; i < ordered.size(); ++i) {
        if (ordered.at(i) == pageIndex) {
            orderPos = i;
            break;
        }
    }
    html += QStringLiteral("<nav class=\"pager\" aria-label=\"上下篇导航\">");
    if (orderPos > 0) {
        const NotePage& prev = env->pages->at(ordered.at(orderPos - 1));
        html += QStringLiteral("<a class=\"pager-prev\" href=\"")
            + htmlEscape(relativeUrl(page.pagePath, prev.pagePath))
            + QStringLiteral("\"><span class=\"pager-label\">← 上一篇</span><span class=\"pager-title\">")
            + htmlEscape(prev.title) + QStringLiteral("</span></a>");
    } else {
        html += QStringLiteral("<span class=\"pager-disabled\">← 上一篇</span>");
    }
    if (orderPos >= 0 && orderPos + 1 < ordered.size()) {
        const NotePage& next = env->pages->at(ordered.at(orderPos + 1));
        html += QStringLiteral("<a class=\"pager-next\" href=\"")
            + htmlEscape(relativeUrl(page.pagePath, next.pagePath))
            + QStringLiteral("\"><span class=\"pager-label\">下一篇 →</span><span class=\"pager-title\">")
            + htmlEscape(next.title) + QStringLiteral("</span></a>");
    } else {
        html += QStringLiteral("<span class=\"pager-disabled\">下一篇 →</span>");
    }
    html += QStringLiteral("</nav>\n");

    // 链接面板：出链 + 可选反向链接
    const NoteMeta meta = env->snapshot->notes.value(page.path);
    html += QStringLiteral("<section class=\"link-panel\" id=\"outlinks\"><h2>出链</h2>");
    if (meta.links.isEmpty()) {
        html += QStringLiteral("<p class=\"muted\">没有出链。</p>");
    } else {
        QStringList items;
        QSet<QString> seen;
        for (int i = 0; i < meta.links.size(); ++i) {
            const WikiLink& link = meta.links.at(i);
            QString display = link.alias.trimmed();
            if (display.isEmpty()) {
                display = link.target;
                if (!link.heading.isEmpty()) {
                    display += QLatin1Char('#') + link.heading;
                }
            }
            const QString resolved = env->index->resolveLinkTarget(link.target, page.path);
            const QString dedupeKey = (resolved.isEmpty() ? QStringLiteral("u:") + link.target
                                                          : QStringLiteral("r:") + resolved)
                + QLatin1Char('|') + link.heading;
            if (seen.contains(dedupeKey)) {
                continue;
            }
            seen.insert(dedupeKey);
            const QHash<QString, int>::const_iterator targetIt =
                env->pageIndexByPath.constFind(resolved);
            if (!resolved.isEmpty() && targetIt != env->pageIndexByPath.constEnd()) {
                const NotePage& targetPage = env->pages->at(targetIt.value());
                QString href = relativeUrl(page.pagePath, targetPage.pagePath);
                if (!link.heading.trimmed().isEmpty()) {
                    href += QLatin1Char('#') + anchorForPage(&targetPage, link.heading);
                }
                items.append(QStringLiteral("<li><a href=\"%1\">%2</a></li>")
                                 .arg(htmlEscape(href), htmlEscape(display)));
            } else {
                items.append(QStringLiteral("<li><span class=\"wikilink-unresolved\">%1</span></li>")
                                 .arg(htmlEscape(display)));
            }
        }
        html += QStringLiteral("<ul class=\"link-list\">") + items.join(QString()) + QStringLiteral("</ul>");
    }
    html += QStringLiteral("</section>\n");

    if (options.includeBacklinks) {
        const QVector<Backlink> backlinks = env->snapshot->backlinks.value(page.path);
        html += QStringLiteral("<section class=\"backlinks\" id=\"backlinks\"><h2>反向链接</h2>");
        if (backlinks.isEmpty()) {
            html += QStringLiteral("<p class=\"muted\">暂无反向链接。</p>");
        } else {
            html += QStringLiteral("<ul class=\"backlink-list\">");
            for (int i = 0; i < backlinks.size(); ++i) {
                const Backlink& bl = backlinks.at(i);
                const NoteMeta sourceMeta = env->snapshot->notes.value(bl.fromPath);
                const QString sourceTitle = sourceMeta.title.trimmed().isEmpty()
                    ? QFileInfo(bl.fromPath).completeBaseName()
                    : sourceMeta.title;
                const QHash<QString, int>::const_iterator sourceIt =
                    env->pageIndexByPath.constFind(bl.fromPath);
                html += QStringLiteral("<li>");
                if (sourceIt != env->pageIndexByPath.constEnd()) {
                    const NotePage& sourcePage = env->pages->at(sourceIt.value());
                    html += QStringLiteral("<a class=\"backlink-source\" href=\"")
                        + htmlEscape(relativeUrl(page.pagePath, sourcePage.pagePath))
                        + QStringLiteral("\">") + htmlEscape(sourceTitle) + QStringLiteral("</a>");
                } else {
                    html += QStringLiteral("<span class=\"backlink-source\">")
                        + htmlEscape(sourceTitle) + QStringLiteral("</span>");
                }
                if (!bl.context.trimmed().isEmpty()) {
                    html += QStringLiteral("<div class=\"backlink-context\">")
                        + htmlEscape(bl.context.trimmed()) + QStringLiteral("</div>");
                }
                html += QStringLiteral("</li>");
            }
            html += QStringLiteral("</ul>");
        }
        html += QStringLiteral("</section>\n");
    }

    html += QStringLiteral("<footer class=\"site-footer\">由 QingMo 静态站点导出 · 离线可用</footer>\n");
    html += QStringLiteral("</main>\n</div>\n</body>\n</html>\n");
    return html;
}

QString buildIndexPageHtml(const QVector<NotePage>& pages, const QVector<int>& ordered,
                           const QVector<TagGroup>& tagGroups,
                           const QHash<QString, QString>& tagAnchorByLower,
                           const QString& siteTitle, const QString& description, int linkCount,
                           const SiteExportOptions& options)
{
    QString html;
    html.reserve(pages.size() * 600 + 8000);
    html += QStringLiteral("<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n");
    html += QStringLiteral("<meta charset=\"utf-8\">\n");
    html += QStringLiteral("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n");
    html += QStringLiteral("<meta name=\"generator\" content=\"QingMo Static Site Export\">\n");
    html += QStringLiteral("<title>") + htmlEscape(siteTitle) + QStringLiteral("</title>\n");
    html += QStringLiteral("<link rel=\"stylesheet\" href=\"style.css\">\n</head>\n<body class=\"home-page\">\n");

    html += QStringLiteral("<header class=\"site-header\"><div class=\"header-inner\">");
    html += QStringLiteral("<a class=\"brand\" href=\"index.html\">") + htmlEscape(siteTitle)
        + QStringLiteral("</a>");
    html += QStringLiteral("<span class=\"header-note\">离线知识站点</span>");
    html += QStringLiteral("</div></header>\n");

    html += QStringLiteral("<main class=\"home\">\n");
    html += QStringLiteral("<section class=\"hero\">\n<h1>") + htmlEscape(siteTitle)
        + QStringLiteral("</h1>\n<p class=\"site-desc\">") + htmlEscape(description)
        + QStringLiteral("</p>\n<p class=\"site-stats\">")
        + QString::number(pages.size()) + QStringLiteral(" 篇笔记 · ")
        + QString::number(linkCount) + QStringLiteral(" 条链接 · ")
        + QString::number(tagGroups.size()) + QStringLiteral(" 个标签</p>\n");

    if (options.includeSearch) {
        html += QStringLiteral(
            "<form class=\"search-form home-search\" action=\"index.html\" method=\"get\" role=\"search\">"
            "<input id=\"site-search\" name=\"q\" type=\"search\" "
            "placeholder=\"搜索标题、标签或正文…\" aria-label=\"站内搜索\" autocomplete=\"off\">"
            "<button type=\"submit\">搜索</button></form>\n"
            "<div id=\"search-results\" class=\"search-results\" hidden aria-live=\"polite\"></div>\n");
    }
    html += QStringLiteral("</section>\n");

    // 全部笔记
    html += QStringLiteral("<section class=\"home-section\" id=\"all-notes\"><h2>全部笔记</h2>\n");
    html += QStringLiteral("<ul class=\"note-cards\" id=\"note-list\">\n");
    for (int i = 0; i < ordered.size(); ++i) {
        const NotePage& page = pages.at(ordered.at(i));
        html += QStringLiteral("<li class=\"note-card\"><a class=\"note-card-title\" href=\"")
            + htmlEscape(page.pagePath) + QStringLiteral("\">") + htmlEscape(page.title)
            + QStringLiteral("</a><div class=\"note-card-path\">") + htmlEscape(page.relPath)
            + QStringLiteral("</div>");
        if (!page.tags.isEmpty()) {
            html += QStringLiteral("<div class=\"note-card-tags\">");
            for (int t = 0; t < page.tags.size(); ++t) {
                const QString& tag = page.tags.at(t);
                const QString anchor = tagAnchorByLower.value(tag.toLower());
                html += QStringLiteral("<a class=\"tag-chip\" href=\"#")
                    + htmlEscape(anchor) + QStringLiteral("\">#") + htmlEscape(tag)
                    + QStringLiteral("</a>");
            }
            html += QStringLiteral("</div>");
        }
        html += QStringLiteral("<span class=\"note-card-words\">") + QString::number(page.wordCount)
            + QStringLiteral(" 字</span></li>\n");
    }
    html += QStringLiteral("</ul>\n</section>\n");

    // 标签云 + 按标签分组
    html += QStringLiteral("<section class=\"home-section\" id=\"tags\"><h2>标签</h2>\n");
    if (tagGroups.isEmpty()) {
        html += QStringLiteral("<p class=\"muted\">暂无标签。</p>\n");
    } else {
        html += QStringLiteral("<div class=\"tag-cloud\">");
        for (int i = 0; i < tagGroups.size(); ++i) {
            const TagGroup& group = tagGroups.at(i);
            html += QStringLiteral("<a class=\"tag-chip tag-cloud-chip\" href=\"#")
                + htmlEscape(group.anchor) + QStringLiteral("\">#") + htmlEscape(group.display)
                + QStringLiteral(" <span class=\"tag-count\">") + QString::number(group.pageIndices.size())
                + QStringLiteral("</span></a>");
        }
        html += QStringLiteral("</div>\n<div class=\"tag-groups\">");
        for (int i = 0; i < tagGroups.size(); ++i) {
            const TagGroup& group = tagGroups.at(i);
            html += QStringLiteral("<section class=\"tag-group\" id=\"") + htmlEscape(group.anchor)
                + QStringLiteral("\"><h3>#") + htmlEscape(group.display)
                + QStringLiteral("</h3><ul>");
            for (int p = 0; p < group.pageIndices.size(); ++p) {
                const NotePage& page = pages.at(group.pageIndices.at(p));
                html += QStringLiteral("<li><a href=\"") + htmlEscape(page.pagePath)
                    + QStringLiteral("\">") + htmlEscape(page.title) + QStringLiteral("</a></li>");
            }
            html += QStringLiteral("</ul></section>");
        }
        html += QStringLiteral("</div>\n");
    }
    html += QStringLiteral("</section>\n");

    html += QStringLiteral("<footer class=\"site-footer\">由 QingMo 静态站点导出 · 离线可用</footer>\n");
    html += QStringLiteral("</main>\n");
    if (options.includeSearch) {
        html += QStringLiteral("<script src=\"search-index.js\" defer></script>\n");
        html += QStringLiteral("<script src=\"search.js\" defer></script>\n");
    }
    html += QStringLiteral("</body>\n</html>\n");
    return html;
}

// ---------------------------------------------------------------------------
// CSS / JS 资源
// ---------------------------------------------------------------------------

QString buildSiteCss()
{
    const Theme light = makeTheme(ThemeKind::Light);
    const Theme dark = makeTheme(ThemeKind::Dark);
    QString css = QStringLiteral(R"CSS(/* QingMo 静态站点样式（离线，无外部资源） */
:root {
  --bg: @LBG@;
  --panel: @LPANEL@;
  --sidebar: @LSIDEBAR@;
  --text: @LTEXT@;
  --muted: @LMUTED@;
  --accent: @LACCENT@;
  --border: @LBORDER@;
  --hover: @LHOVER@;
  --code-bg: @LCODE@;
  --heading: @LHEADING@;
  --warn: #B45309;
  --shadow: 0 1px 2px rgba(15, 23, 42, 0.04), 0 10px 28px rgba(15, 23, 42, 0.06);
  --radius: 12px;
}
@media (prefers-color-scheme: dark) {
  :root {
    --bg: @DBG@;
    --panel: @DPANEL@;
    --sidebar: @DSIDEBAR@;
    --text: @DTEXT@;
    --muted: @DMUTED@;
    --accent: @DACCENT@;
    --border: @DBORDER@;
    --hover: @DHOVER@;
    --code-bg: @DCODE@;
    --heading: @DHEADING@;
    --warn: #FBBF24;
    --shadow: 0 1px 2px rgba(0, 0, 0, 0.3), 0 12px 32px rgba(0, 0, 0, 0.35);
  }
}
* { box-sizing: border-box; }
html { scroll-behavior: smooth; }
body {
  margin: 0;
  background: var(--bg);
  color: var(--text);
  font-family: "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Microsoft YaHei", "PingFang SC", "WenQuanYi Micro Hei", sans-serif;
  font-size: 16px;
  line-height: 1.75;
  -webkit-font-smoothing: antialiased;
}
a { color: var(--accent); text-decoration: none; }
a:hover { text-decoration: underline; }
:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; border-radius: 4px; }
.muted { color: var(--muted); }
.site-header {
  position: sticky;
  top: 0;
  z-index: 20;
  background: color-mix(in srgb, var(--bg) 88%, transparent);
  backdrop-filter: blur(10px);
  border-bottom: 1px solid var(--border);
}
.header-inner {
  max-width: 1180px;
  margin: 0 auto;
  padding: 10px 20px;
  display: flex;
  align-items: center;
  gap: 14px;
  flex-wrap: wrap;
}
.brand { font-weight: 700; font-size: 17px; color: var(--text); letter-spacing: 0.2px; }
.brand:hover { color: var(--accent); text-decoration: none; }
.header-note { color: var(--muted); font-size: 13px; }
.breadcrumb { display: flex; align-items: center; gap: 6px; font-size: 13px; color: var(--muted); flex-wrap: wrap; }
.breadcrumb a { color: var(--muted); }
.breadcrumb a:hover { color: var(--accent); }
.breadcrumb .sep { opacity: 0.55; }
.search-form { display: flex; gap: 6px; margin-left: auto; }
.search-form input[type="search"] {
  width: 210px;
  max-width: 46vw;
  padding: 7px 11px;
  border: 1px solid var(--border);
  border-radius: 9px;
  background: var(--panel);
  color: var(--text);
  font: inherit;
  font-size: 14px;
}
.search-form input[type="search"]:focus { border-color: var(--accent); outline: none; box-shadow: 0 0 0 3px color-mix(in srgb, var(--accent) 20%, transparent); }
.search-form button {
  padding: 7px 14px;
  border: 1px solid var(--border);
  border-radius: 9px;
  background: var(--panel);
  color: var(--text);
  font: inherit;
  font-size: 14px;
  cursor: pointer;
}
.search-form button:hover { background: var(--hover); }
.layout {
  max-width: 1180px;
  margin: 26px auto 48px;
  padding: 0 20px;
  display: grid;
  grid-template-columns: 236px minmax(0, 1fr);
  gap: 26px;
  align-items: start;
}
.sidebar {
  position: sticky;
  top: 78px;
  max-height: calc(100vh - 100px);
  overflow: auto;
  background: var(--panel);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 14px 12px;
  box-shadow: var(--shadow);
}
.sidebar-title { margin: 2px 8px 10px; font-size: 13px; letter-spacing: 0.08em; text-transform: uppercase; color: var(--muted); }
.note-nav { list-style: none; margin: 0; padding: 0; display: flex; flex-direction: column; gap: 2px; }
.nav-item a { display: block; padding: 6px 9px; border-radius: 8px; color: var(--text); font-size: 14px; line-height: 1.4; }
.nav-item a:hover { background: var(--hover); text-decoration: none; }
.nav-item.active a { background: color-mix(in srgb, var(--accent) 13%, transparent); color: var(--accent); font-weight: 600; }
.nav-path { display: block; padding: 0 9px 4px; color: var(--muted); font-size: 11px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.nav-item:not(.active) .nav-path { display: none; }
.content { min-width: 0; }
.note, .link-panel, .backlinks, .home-section, .tag-group {
  background: var(--panel);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  box-shadow: var(--shadow);
}
.note { padding: 30px 36px 34px; }
.note-meta { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-bottom: 18px; color: var(--muted); font-size: 13px; }
.note-meta .note-tags { display: inline-flex; flex-wrap: wrap; gap: 6px; }
.tag-chip {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 2px 9px;
  border-radius: 999px;
  background: color-mix(in srgb, var(--accent) 10%, transparent);
  color: var(--accent);
  font-size: 12.5px;
  line-height: 1.6;
}
.tag-chip:hover { background: color-mix(in srgb, var(--accent) 18%, transparent); text-decoration: none; }
.tag-count { color: var(--muted); font-size: 11px; }
.note-body { overflow-wrap: anywhere; }
.note-body > :first-child { margin-top: 0; }
.note-body h1, .note-body h2, .note-body h3, .note-body h4, .note-body h5, .note-body h6 {
  color: var(--heading);
  line-height: 1.3;
  margin-top: 1.5em;
  margin-bottom: 0.55em;
  font-weight: 650;
}
.note-body h1.note-title { font-size: 30px; margin-bottom: 0.4em; }
.note-body h1 { font-size: 28px; }
.note-body h2 { font-size: 22px; padding-bottom: 6px; border-bottom: 1px solid var(--border); }
.note-body h3 { font-size: 18px; }
.note-body p { margin: 0.7em 0; }
.note-body code {
  font-family: "JetBrains Mono", "DejaVu Sans Mono", "Cascadia Code", Consolas, Menlo, monospace;
  font-size: 0.88em;
  background: var(--code-bg);
  color: var(--text);
  padding: 2px 5px;
  border-radius: 5px;
}
.note-body pre {
  background: var(--code-bg) !important;
  color: var(--text) !important;
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 14px 16px;
  overflow-x: auto;
  line-height: 1.55;
}
.note-body pre code { background: transparent !important; padding: 0; color: inherit !important; font-size: 13.5px; }
.note-body table td[bgcolor] { background-color: var(--code-bg) !important; }
.note-body table { border-collapse: collapse; width: 100%; margin: 1em 0; font-size: 14.5px; }
.note-body th, .note-body td { border: 1px solid var(--border); padding: 8px 11px; text-align: left; vertical-align: top; }
.note-body th { background: var(--code-bg); color: var(--heading); font-weight: 600; }
.note-body blockquote {
  margin: 1em 0;
  padding: 6px 16px;
  border-left: 3px solid var(--accent);
  color: var(--muted);
  background: color-mix(in srgb, var(--accent) 5%, transparent);
  border-radius: 0 8px 8px 0;
}
.note-body img { max-width: 100%; height: auto; border-radius: 8px; }
.note-body p.diagram, .note-body p.math-display { text-align: center; }
.note-body p.diagram img { background: #FFFFFF; padding: 6px; }
.note-body hr { border: none; border-top: 1px solid var(--border); margin: 1.6em 0; }
.note-body .footnotes { color: var(--muted); font-size: 14px; margin-top: 1.6em; }
.note-body .footnote-ref a { text-decoration: none; }
.wikilink { text-decoration: underline; text-decoration-style: dotted; text-underline-offset: 2px; }
.wikilink-unresolved { color: var(--warn); border-bottom: 1px dashed var(--warn); cursor: help; }
.render-error { color: var(--warn); font-weight: 600; }
.pager { display: flex; justify-content: space-between; gap: 12px; margin: 18px 0; flex-wrap: wrap; }
.pager a, .pager-disabled {
  flex: 1 1 200px;
  display: flex;
  flex-direction: column;
  gap: 2px;
  padding: 12px 16px;
  background: var(--panel);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  box-shadow: var(--shadow);
}
.pager a:hover { border-color: var(--accent); text-decoration: none; }
.pager-next { text-align: right; }
.pager-label { color: var(--muted); font-size: 12px; }
.pager-title { color: var(--text); font-weight: 600; font-size: 14.5px; }
.pager-disabled { color: var(--muted); font-size: 13px; opacity: 0.7; }
.link-panel, .backlinks { padding: 18px 22px; margin: 18px 0; }
.link-panel h2, .backlinks h2, .home-section h2 { margin: 0 0 10px; font-size: 17px; color: var(--heading); }
.link-list, .backlink-list { margin: 0; padding-left: 20px; }
.link-list li, .backlink-list li { margin: 5px 0; }
.backlink-context { color: var(--muted); font-size: 13px; margin-top: 2px; }
.backlink-source { font-weight: 600; }
.site-footer { text-align: center; color: var(--muted); font-size: 12.5px; padding: 26px 0 8px; }
/* 首页 */
.home { max-width: 1080px; margin: 0 auto; padding: 0 20px 48px; }
.hero { text-align: center; padding: 54px 12px 30px; }
.hero h1 { font-size: 36px; line-height: 1.25; margin: 0 0 12px; color: var(--heading); letter-spacing: -0.01em; }
.site-desc { color: var(--muted); max-width: 640px; margin: 0 auto 10px; font-size: 15.5px; }
.site-stats { color: var(--muted); font-size: 13px; margin: 0 0 22px; }
.home-search { justify-content: center; max-width: 560px; margin: 0 auto; }
.home-search input[type="search"] { width: 100%; max-width: none; padding: 11px 15px; font-size: 15px; border-radius: 11px; }
.home-search button { padding: 11px 18px; border-radius: 11px; }
.search-results { max-width: 780px; margin: 18px auto 0; text-align: left; }
.home-section { padding: 24px 28px; margin: 22px 0; }
.note-cards { list-style: none; margin: 0; padding: 0; display: grid; grid-template-columns: repeat(auto-fill, minmax(260px, 1fr)); gap: 14px; }
.note-card {
  position: relative;
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 15px 16px;
  border: 1px solid var(--border);
  border-radius: 10px;
  background: var(--panel);
  transition: border-color .15s ease, transform .15s ease;
}
.note-card:hover { border-color: var(--accent); transform: translateY(-1px); }
.note-card-title { font-weight: 650; font-size: 16px; color: var(--text); }
.note-card-title:hover { color: var(--accent); text-decoration: none; }
.note-card-path { color: var(--muted); font-size: 12px; overflow-wrap: anywhere; }
.note-card-tags { display: flex; flex-wrap: wrap; gap: 5px; margin-top: 4px; }
.note-card-words { color: var(--muted); font-size: 11.5px; margin-top: 2px; }
.tag-cloud { display: flex; flex-wrap: wrap; gap: 8px; margin-bottom: 18px; }
.tag-cloud-chip { font-size: 13.5px; padding: 4px 12px; }
.tag-groups { display: grid; grid-template-columns: repeat(auto-fill, minmax(240px, 1fr)); gap: 14px; }
.tag-group { padding: 14px 16px; box-shadow: none; }
.tag-group h3 { margin: 0 0 6px; font-size: 14.5px; color: var(--accent); }
.tag-group ul { margin: 0; padding-left: 18px; font-size: 14px; }
.tag-group li { margin: 3px 0; }
@media (max-width: 860px) {
  .layout { grid-template-columns: 1fr; gap: 16px; margin-top: 16px; }
  .sidebar { position: static; max-height: none; }
  .note { padding: 22px 18px 26px; }
  .note-body h1 { font-size: 24px; }
  .hero { padding-top: 36px; }
  .hero h1 { font-size: 28px; }
  .home-section { padding: 18px 16px; }
  .search-form { width: 100%; margin-left: 0; }
  .search-form input[type="search"] { flex: 1; width: auto; max-width: none; }
}
@media print {
  .site-header, .sidebar, .pager, .search-form, .site-footer { display: none !important; }
  body { background: #FFFFFF; }
  .layout { display: block; max-width: none; padding: 0; }
  .note { border: none; box-shadow: none; padding: 0; }
}
)CSS");
    auto repl = [&css](const QString& key, const QString& value) { css.replace(key, value); };
    repl(QStringLiteral("@LBG@"), colorHex(light.windowBg, QStringLiteral("#F4F5F7")));
    repl(QStringLiteral("@LPANEL@"), colorHex(light.panelBg, QStringLiteral("#FFFFFF")));
    repl(QStringLiteral("@LSIDEBAR@"), colorHex(light.sidebarBg, QStringLiteral("#F7F8FA")));
    repl(QStringLiteral("@LTEXT@"), colorHex(light.text, QStringLiteral("#1F2328")));
    repl(QStringLiteral("@LMUTED@"), colorHex(light.muted, QStringLiteral("#676F79")));
    repl(QStringLiteral("@LACCENT@"), colorHex(light.accent, QStringLiteral("#085DC2")));
    repl(QStringLiteral("@LBORDER@"), colorHex(light.border, QStringLiteral("#E3E5E8")));
    repl(QStringLiteral("@LHOVER@"), colorHex(light.hover, QStringLiteral("#EBEEF2")));
    repl(QStringLiteral("@LCODE@"), colorHex(light.previewCodeBg, QStringLiteral("#F6F8FA")));
    repl(QStringLiteral("@LHEADING@"), colorHex(light.previewHeading, QStringLiteral("#111827")));
    repl(QStringLiteral("@DBG@"), colorHex(dark.windowBg, QStringLiteral("#0F1115")));
    repl(QStringLiteral("@DPANEL@"), colorHex(dark.panelBg, QStringLiteral("#16181D")));
    repl(QStringLiteral("@DSIDEBAR@"), colorHex(dark.sidebarBg, QStringLiteral("#121419")));
    repl(QStringLiteral("@DTEXT@"), colorHex(dark.text, QStringLiteral("#E6E9ED")));
    repl(QStringLiteral("@DMUTED@"), colorHex(dark.muted, QStringLiteral("#8B93A1")));
    repl(QStringLiteral("@DACCENT@"), colorHex(dark.accent, QStringLiteral("#5BC0DA")));
    repl(QStringLiteral("@DBORDER@"), colorHex(dark.border, QStringLiteral("#252A32")));
    repl(QStringLiteral("@DHOVER@"), colorHex(dark.hover, QStringLiteral("#1E222A")));
    repl(QStringLiteral("@DCODE@"), colorHex(dark.previewCodeBg, QStringLiteral("#171A20")));
    repl(QStringLiteral("@DHEADING@"), colorHex(dark.previewHeading, QStringLiteral("#F1F5F9")));
    return css;
}

QString buildSearchJs()
{
    return QStringLiteral(R"JS(/* QingMo 静态站点站内搜索（离线，原生 JS，无外部依赖） */
(function () {
  'use strict';
  var input = document.getElementById('site-search');
  var results = document.getElementById('search-results');
  var listSection = document.getElementById('all-notes');
  var data = window.QINGMO_SEARCH_INDEX || [];
  if (!input || !results) {
    return;
  }
  function normalize(value) {
    return String(value == null ? '' : value).toLowerCase();
  }
  function buildCard(item) {
    var li = document.createElement('li');
    li.className = 'note-card';
    var title = document.createElement('a');
    title.className = 'note-card-title';
    title.href = item.url || '#';
    title.textContent = item.title || item.path || '未命名笔记';
    li.appendChild(title);
    var pathLine = document.createElement('div');
    pathLine.className = 'note-card-path';
    pathLine.textContent = item.path || '';
    li.appendChild(pathLine);
    if (item.tags && item.tags.length) {
      var tags = document.createElement('div');
      tags.className = 'note-card-tags';
      item.tags.forEach(function (tag) {
        var span = document.createElement('span');
        span.className = 'tag-chip';
        span.textContent = '#' + tag;
        tags.appendChild(span);
      });
      li.appendChild(tags);
    }
    if (item.summary) {
      var summary = document.createElement('div');
      summary.className = 'note-card-path';
      summary.textContent = item.summary;
      li.appendChild(summary);
    }
    return li;
  }
  function render(query) {
    var q = normalize(query).trim();
    results.textContent = '';
    if (!q) {
      results.hidden = true;
      if (listSection) {
        listSection.hidden = false;
      }
      return;
    }
    var matches = [];
    for (var i = 0; i < data.length; i++) {
      var item = data[i] || {};
      var haystack = normalize(item.title) + ' ' + normalize(item.path) + ' '
        + normalize((item.tags || []).join(' ')) + ' ' + normalize(item.summary);
      if (haystack.indexOf(q) !== -1) {
        matches.push(item);
      }
    }
    if (!matches.length) {
      var empty = document.createElement('p');
      empty.className = 'muted';
      empty.textContent = '未找到匹配的笔记。';
      results.appendChild(empty);
    } else {
      var count = document.createElement('p');
      count.className = 'muted';
      count.textContent = '找到 ' + matches.length + ' 篇笔记';
      results.appendChild(count);
      var ul = document.createElement('ul');
      ul.className = 'note-cards';
      matches.forEach(function (item) {
        ul.appendChild(buildCard(item));
      });
      results.appendChild(ul);
    }
    results.hidden = false;
    if (listSection) {
      listSection.hidden = true;
    }
  }
  input.addEventListener('input', function () {
    render(input.value);
  });
  try {
    var params = new URLSearchParams(window.location.search);
    var initial = params.get('q');
    if (initial) {
      input.value = initial;
      render(initial);
    }
  } catch (err) {
    /* 忽略旧浏览器不支持 URLSearchParams 的情况 */
  }
})();
)JS");
}

// ---------------------------------------------------------------------------
// 导出主流程
// ---------------------------------------------------------------------------

} // namespace

SiteExportResult exportStaticSite(const WorkspaceIndex& index, const SiteExportOptions& options)
{
    SiteExportResult result;
    const WorkspaceSnapshot& snapshot = index.snapshot();
    const QString rootClean = index.root();
    if (rootClean.isEmpty()) {
        result.error = QStringLiteral("工作区根目录为空，无法导出静态站点");
        return result;
    }
    if (snapshot.notes.isEmpty()) {
        result.error = QStringLiteral("工作区没有可导出的 Markdown 笔记");
        return result;
    }
    if (options.outputDir.trimmed().isEmpty()) {
        result.error = QStringLiteral("输出目录为空");
        return result;
    }

    const QString outAbs = QDir::cleanPath(QFileInfo(options.outputDir).absoluteFilePath());
    const QFileInfo outInfo(outAbs);
    const bool outExisted = outInfo.exists();
    if (outExisted) {
        if (!outInfo.isDir()) {
            result.error = QStringLiteral("输出路径不是目录：%1").arg(outAbs);
            return result;
        }
        QDir existing(outAbs);
        const QStringList entries = existing.entryList(
            QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::System);
        if (!entries.isEmpty()) {
            result.error = QStringLiteral("输出目录非空：%1（请选择空目录或新目录，本导出不会覆盖或删除已有文件）")
                               .arg(outAbs);
            return result;
        }
        if (!outInfo.isWritable()) {
            result.error = QStringLiteral("输出目录不可写：%1").arg(outAbs);
            return result;
        }
    }

    const QFileInfo rootInfo(rootClean);
    QString rootCanon = rootInfo.canonicalFilePath();
    if (rootCanon.isEmpty()) {
        rootCanon = QDir::cleanPath(QFileInfo(rootClean).absoluteFilePath());
    }

    ExportWriter writer(outAbs, outExisted);
    QString error;
    if (!writer.ensureDir(outAbs, &error)) {
        result.error = error;
        return result;
    }

    RewriteEnv env;
    env.index = &index;
    env.snapshot = &snapshot;
    env.options = &options;
    env.writer = &writer;
    env.rootClean = rootClean;
    env.rootCanon = rootCanon;

    auto fail = [&](const QString& message) {
        writer.cleanup();
        SiteExportResult failed;
        failed.ok = false;
        failed.error = message;
        failed.warnings = env.warnings;
        return failed;
    };

    const Theme theme = options.themeId.trimmed().isEmpty()
        ? makeTheme(ThemeKind::Light)
        : makeThemeById(options.themeId.trimmed());

    QVector<NotePage> pages;
    QSet<QString> usedPageSlugs;
    QHash<QString, QString> pagePaths; // note abs path -> site relative page path

    // ---- 读取笔记并分配页面 slug ----
    for (QMap<QString, NoteMeta>::const_iterator it = snapshot.notes.constBegin();
         it != snapshot.notes.constEnd(); ++it) {
        const QString& notePath = it.key();
        const NoteMeta& meta = it.value();
        QString relPath = QDir::fromNativeSeparators(QDir(rootClean).relativeFilePath(notePath));
        if (relPath.isEmpty() || relPath == QStringLiteral("..")
            || relPath.startsWith(QStringLiteral("../")) || QDir::isAbsolutePath(relPath)) {
            relPath = QFileInfo(notePath).fileName();
        }
        QByteArray bytes;
        QString reason;
        if (!readFileWithinRoot(notePath, rootCanon, options.maxFileBytes, &bytes, &reason)) {
            addWarning(&env, QStringLiteral("跳过笔记 %1：%2").arg(relPath, reason));
            continue;
        }
        const QString markdown = QString::fromUtf8(bytes);
        NotePage page;
        page.path = notePath;
        page.title = meta.title.trimmed().isEmpty() ? QFileInfo(notePath).completeBaseName()
                                                    : meta.title;
        page.tags = meta.tags;
        page.relPath = relPath;
        page.wordCount = meta.wordCount;
        page.markdownSource = QString::fromUtf8(bytes);
        const QString baseName = QFileInfo(relPath).completeBaseName();
        const QString slug = uniqueSlug(slugifyFileBase(baseName), &usedPageSlugs, 2);
        page.pagePath = QStringLiteral("notes/") + slug + QStringLiteral(".html");
        pages.append(page);
        pagePaths.insert(notePath, page.pagePath);
    }

    if (pages.isEmpty()) {
        return fail(QStringLiteral("工作区没有可导出的 Markdown 笔记（全部笔记读取失败或为空）"));
    }

    env.pages = &pages;
    for (int i = 0; i < pages.size(); ++i) {
        env.pageIndexByPath.insert(pages.at(i).path, i);
    }

    // ---- Pass A：渲染 Markdown -> Mermaid -> 主题结构 -> 数学公式 -> 标题 id ----
    for (int i = 0; i < pages.size(); ++i) {
        NotePage& page = pages[i];
        QString html = renderMarkdownToHtml(page.markdownSource);
        html = processMermaidBlocks(html, theme, page, &env);
        html = applyThemeHtmlStructure(html, theme, kSiteFontPt);
        html = processMathHtml(html, theme);
        addHeadingIds(&html, &page.headings);
        page.bodyHtml = html;
        page.markdownSource.clear();
    }

    // 排序（标题大小写不敏感 -> 路径）用于侧栏、首页与上下篇
    QVector<int> ordered(pages.size());
    for (int i = 0; i < ordered.size(); ++i) {
        ordered[i] = i;
    }
    std::stable_sort(ordered.begin(), ordered.end(), [&pages](int a, int b) {
        const int cmp = QString::compare(pages.at(a).title, pages.at(b).title, Qt::CaseInsensitive);
        if (cmp != 0) {
            return cmp < 0;
        }
        return pages.at(a).path < pages.at(b).path;
    });

    // 标签分组与索引页锚点
    struct TagAccum {
        QString display;
        QVector<int> indices;
    };
    QMap<QString, TagAccum> tagMap;
    for (int oi = 0; oi < ordered.size(); ++oi) {
        const int idx = ordered.at(oi);
        const NotePage& page = pages.at(idx);
        for (const QString& tag : page.tags) {
            const QString key = tag.toLower();
            if (key.isEmpty()) {
                continue;
            }
            QMap<QString, TagAccum>::iterator it = tagMap.find(key);
            if (it == tagMap.end()) {
                TagAccum acc;
                acc.display = tag;
                acc.indices.append(idx);
                tagMap.insert(key, acc);
            } else if (!it.value().indices.contains(idx)) {
                it.value().indices.append(idx);
            }
        }
    }
    QVector<TagGroup> tagGroups;
    QHash<QString, QString> tagAnchorByLower;
    QSet<QString> usedTagAnchors;
    for (QMap<QString, TagAccum>::const_iterator it = tagMap.constBegin(); it != tagMap.constEnd();
         ++it) {
        TagGroup group;
        group.display = it.value().display;
        group.pageIndices = it.value().indices;
        const QString baseSlug = QStringLiteral("tag-") + slugifyHeading(group.display);
        group.anchor = uniqueSlug(baseSlug, &usedTagAnchors, 2);
        tagAnchorByLower.insert(it.key(), group.anchor);
        tagGroups.append(group);
    }

    // ---- Pass B：改写 wiki / .md 链接与图片，写入笔记页面 ----
    for (int i = 0; i < pages.size(); ++i) {
        NotePage& page = pages[i];
        QString html = page.bodyHtml;
        html = rewriteWikiLinks(html, &page, &env);
        html = rewriteMarkdownLinks(html, page, &env);
        QString rewritten;
        if (!rewriteImages(html, &page, &env, &rewritten)) {
            return fail(env.error.isEmpty() ? QStringLiteral("图片处理失败") : env.error);
        }
        page.bodyHtml = rewritten;
        page.summary = plainTextFromHtml(page.bodyHtml).left(180);
        const QString pageHtml = buildNotePageHtml(page, i, ordered, tagAnchorByLower, &env);
        if (!writer.writeFile(page.pagePath, pageHtml.toUtf8(), &error)) {
            return fail(error);
        }
    }

    // ---- 全局样式、搜索索引与首页 ----
    if (!writer.writeFile(QStringLiteral("style.css"), buildSiteCss().toUtf8(), &error)) {
        return fail(error);
    }

    int linkCount = 0;
    for (int i = 0; i < pages.size(); ++i) {
        linkCount += snapshot.notes.value(pages.at(i).path).links.size();
    }

    const QString siteTitle = options.siteTitle.trimmed().isEmpty()
        ? (QFileInfo(rootClean).fileName().isEmpty()
               ? QStringLiteral("QingMo 知识站点")
               : QFileInfo(rootClean).fileName())
        : options.siteTitle.trimmed();
    QString description = options.siteDescription.trimmed();
    if (description.isEmpty()) {
        description = QStringLiteral("由 QingMo 导出的离线知识站点，共 %1 篇笔记、%2 条链接。")
                          .arg(pages.size())
                          .arg(linkCount);
    }

    if (options.includeSearch) {
        QJsonArray array;
        for (int oi = 0; oi < ordered.size(); ++oi) {
            const NotePage& page = pages.at(ordered.at(oi));
            QJsonObject obj;
            obj.insert(QStringLiteral("title"), page.title);
            obj.insert(QStringLiteral("url"), page.pagePath);
            obj.insert(QStringLiteral("path"), page.relPath);
            QJsonArray tagArray;
            for (int t = 0; t < page.tags.size(); ++t) {
                tagArray.append(page.tags.at(t));
            }
            obj.insert(QStringLiteral("tags"), tagArray);
            obj.insert(QStringLiteral("summary"), page.summary);
            array.append(obj);
        }
        QString json = QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
        json.replace(QStringLiteral("</"), QStringLiteral("<\\/"));
        json.replace(QChar(0x2028), QStringLiteral("\\u2028"));
        json.replace(QChar(0x2029), QStringLiteral("\\u2029"));
        const QString indexJs = QStringLiteral("window.QINGMO_SEARCH_INDEX = ") + json
            + QStringLiteral(";\n");
        if (!writer.writeFile(QStringLiteral("search-index.js"), indexJs.toUtf8(), &error)) {
            return fail(error);
        }
        if (!writer.writeFile(QStringLiteral("search.js"), buildSearchJs().toUtf8(), &error)) {
            return fail(error);
        }
    }

    const QString indexHtml = buildIndexPageHtml(pages, ordered, tagGroups, tagAnchorByLower,
                                                 siteTitle, description, linkCount, options);
    if (!writer.writeFile(QStringLiteral("index.html"), indexHtml.toUtf8(), &error)) {
        return fail(error);
    }

    for (int i = 0; i < pages.size(); ++i) {
        result.pagePaths.insert(pages.at(i).path, pages.at(i).pagePath);
    }
    result.ok = true;
    result.noteCount = pages.size();
    result.error.clear();
    result.warnings = env.warnings;
    result.indexPath = QDir(outAbs).absoluteFilePath(QStringLiteral("index.html"));
    result.mediaCount = env.mediaCount;
    result.linkCount = linkCount;
    return result;
}

} // namespace qingmo
