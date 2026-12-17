// QingMo - 文档导出实现（独立 HTML / PDF / Word / EPUB）
#include "export/exporter.h"

#include "core/markdownrenderer.h"
#include "diagram/mermaidrenderer.h"
#include "export/officedocument.h"
#include "rendering/mathrenderer.h"
#include "themehtml.h"

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QHash>
#include <QVector>

namespace qingmo {

namespace {

/** 内嵌图片大小上限：20MB。 */
constexpr qint64 kMaxEmbeddedImageBytes = 20 * 1024 * 1024;

void setError(QString* error, const QString& message)
{
    if (error != nullptr) {
        *error = message;
    }
}

void clearError(QString* error)
{
    if (error != nullptr) {
        error->clear();
    }
}

/** HTML 文本 / 属性值转义。 */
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

/** 还原 HTML 属性中的常见实体（md4c 的 URL 转义会把 & 写成 &amp;）。 */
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

/** 根据后缀返回栅格图片 MIME 类型，不支持时返回空字符串。 */
QString imageMimeTypeForPath(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("png")) {
        return QStringLiteral("image/png");
    }
    if (suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg")) {
        return QStringLiteral("image/jpeg");
    }
    if (suffix == QStringLiteral("gif")) {
        return QStringLiteral("image/gif");
    }
    if (suffix == QStringLiteral("bmp")) {
        return QStringLiteral("image/bmp");
    }
    if (suffix == QStringLiteral("webp")) {
        return QStringLiteral("image/webp");
    }
    return QString();
}

/** 把 baseUrl 解析为本地目录的规范路径，非本地目录返回空字符串。 */
QString localBaseDirectory(const QUrl& baseUrl)
{
    if (!baseUrl.isLocalFile()) {
        return QString();
    }
    const QString dirPath = baseUrl.toLocalFile();
    if (dirPath.isEmpty()) {
        return QString();
    }
    const QFileInfo info(dirPath);
    if (!info.exists() || !info.isDir()) {
        return QString();
    }
    return info.canonicalFilePath();
}

/** 判断 canonicalPath 是否严格位于 canonicalBase 目录内部（已解析符号链接与 ..）。 */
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
 * 校验并按安全规则读取文档目录内的相对栅格图片字节。
 * 仅接受相对路径、受支持后缀、≤20MB 且规范路径位于 baseDir 内的普通文件。
 */
bool readLocalRasterImageBytes(const QString& rawSrc, const QString& baseDir,
                               QByteArray* bytesOut, QString* mimeOut)
{
    if (rawSrc.isEmpty() || baseDir.isEmpty() || bytesOut == nullptr || mimeOut == nullptr) {
        return false;
    }

    const QString src = htmlUnescape(rawSrc);
    if (src.isEmpty()) {
        return false;
    }

    // 绝对路径、协议相对地址与带协议的 URL（http/https/data/file 等）保持原样
    if (src.startsWith(QLatin1Char('/')) || src.startsWith(QLatin1Char('\\'))
        || src.startsWith(QStringLiteral("//"))) {
        return false;
    }
    const int colonIndex = src.indexOf(QLatin1Char(':'));
    const int slashIndex = src.indexOf(QLatin1Char('/'));
    if (colonIndex >= 0 && (slashIndex < 0 || colonIndex < slashIndex)) {
        return false;
    }

    // md4c 会把空格、中文等百分号编码，解析本地文件前需还原
    const QString decoded = QUrl::fromPercentEncoding(src.toUtf8());
    if (decoded.isEmpty() || decoded.contains(QChar::Null)) {
        return false;
    }
    if (decoded.startsWith(QLatin1Char('/')) || decoded.startsWith(QLatin1Char('\\'))
        || decoded.startsWith(QStringLiteral("//")) || QDir::isAbsolutePath(decoded)) {
        return false;
    }

    const QString mime = imageMimeTypeForPath(decoded);
    if (mime.isEmpty()) {
        return false;
    }

    const QFileInfo info(QDir(baseDir).filePath(decoded));
    if (!info.exists() || !info.isFile()) {
        return false;
    }
    if (info.size() < 0 || info.size() > kMaxEmbeddedImageBytes) {
        return false;
    }

    // 目录穿越与越界符号链接防护：解析后的真实路径必须仍在基准目录内
    const QString canonicalPath = info.canonicalFilePath();
    if (!isInsideDirectory(baseDir, canonicalPath)) {
        return false;
    }

    QFile file(canonicalPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray bytes = file.read(kMaxEmbeddedImageBytes + 1);
    file.close();
    if (bytes.size() > kMaxEmbeddedImageBytes) {
        return false;
    }
    *bytesOut = bytes;
    *mimeOut = mime;
    return true;
}

/** 尝试把相对路径本地图片转为 data URI（沿用本地栅格图片安全规则）。 */
bool tryBuildImageDataUri(const QString& rawSrc, const QString& baseDir, QString* dataUri)
{
    QByteArray bytes;
    QString mime;
    if (!readLocalRasterImageBytes(rawSrc, baseDir, &bytes, &mime)) {
        return false;
    }
    *dataUri = QStringLiteral("data:%1;base64,%2")
                   .arg(mime, QString::fromLatin1(bytes.toBase64()));
    return true;
}

/** PDF 嵌入图片像素安全上限（与预览一致：单边 16384、总像素 6400 万）。 */
constexpr int kMaxExportImageEdge = 16384;
constexpr qint64 kMaxExportImagePixels = 64000000;

/** 规范化图片格式名（jpg 与 jpeg 等价）。 */
QString normalizedRasterFormat(QString format)
{
    format = format.trimmed().toLower();
    if (format == QLatin1String("jpg")) {
        format = QStringLiteral("jpeg");
    }
    return format;
}

/** 是否为导出允许的栅格图片格式。 */
bool isAllowedRasterFormat(const QString& format)
{
    const QString normalized = normalizedRasterFormat(format);
    return normalized == QLatin1String("png") || normalized == QLatin1String("jpeg")
        || normalized == QLatin1String("gif") || normalized == QLatin1String("bmp")
        || normalized == QLatin1String("webp");
}

/** 判断图片尺寸是否在安全上限内。 */
bool isWithinExportImageLimits(const QSize& size)
{
    if (!size.isValid() || size.isEmpty()) {
        return false;
    }
    if (size.width() > kMaxExportImageEdge || size.height() > kMaxExportImageEdge) {
        return false;
    }
    const qint64 pixels = static_cast<qint64>(size.width()) * size.height();
    return pixels > 0 && pixels <= kMaxExportImagePixels;
}

/** 解码并校验栅格图片字节；格式/尺寸/像素超限或损坏时返回 false。 */
bool decodeRasterImageBytes(const QByteArray& bytes, QImage* imageOut)
{
    if (bytes.isEmpty() || bytes.size() > kMaxEmbeddedImageBytes) {
        return false;
    }
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return false;
    }
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    if (!reader.canRead() || !isAllowedRasterFormat(QString::fromLatin1(reader.format()))) {
        return false;
    }
    const QSize declaredSize = reader.size();
    if (!isWithinExportImageLimits(declaredSize)) {
        return false;
    }
    const QImage image = reader.read();
    if (image.isNull() || !isWithinExportImageLimits(image.size())) {
        return false;
    }
    if (imageOut != nullptr) {
        *imageOut = image;
    }
    return true;
}

/** 解析 data URI 形式的栅格图片（支持 base64 与 percent 编码），沿用 20MB 与像素上限。 */
bool decodeDataUriRasterImage(const QString& src, QImage* imageOut)
{
    if (!src.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
        return false;
    }
    const int comma = src.indexOf(QLatin1Char(','));
    if (comma < 0) {
        return false;
    }
    const QString meta = src.mid(5, comma - 5);
    const QString payload = src.mid(comma + 1);
    const QStringList parts = meta.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return false;
    }
    QString mime = parts.first().trimmed().toLower();
    if (mime == QLatin1String("image/jpg")) {
        mime = QStringLiteral("image/jpeg");
    }
    if (mime != QLatin1String("image/png") && mime != QLatin1String("image/jpeg")
        && mime != QLatin1String("image/gif") && mime != QLatin1String("image/bmp")
        && mime != QLatin1String("image/webp")) {
        return false;
    }
    bool isBase64 = false;
    for (int i = 1; i < parts.size(); ++i) {
        if (parts.at(i).trimmed().compare(QStringLiteral("base64"), Qt::CaseInsensitive) == 0) {
            isBase64 = true;
            break;
        }
    }
    QByteArray bytes;
    if (isBase64) {
        QByteArray encoded = payload.toLatin1();
        encoded.replace('\n', "");
        encoded.replace('\r', "");
        encoded.replace(' ', "");
        encoded.replace('\t', "");
        const qint64 maxEncoded = (kMaxEmbeddedImageBytes / 3 + 1) * 4 + 16;
        if (encoded.size() > maxEncoded) {
            return false;
        }
        bytes = QByteArray::fromBase64(encoded);
    } else {
        if (payload.toUtf8().size() > kMaxEmbeddedImageBytes * 3) {
            return false;
        }
        bytes = QByteArray::fromPercentEncoding(payload.toUtf8());
    }
    if (bytes.size() > kMaxEmbeddedImageBytes) {
        return false;
    }
    return decodeRasterImageBytes(bytes, imageOut);
}

/**
 * 为 PDF 资源设置显示尺寸：按图片 DPI 换算逻辑尺寸，超过页面内容区上限时提高
 * devicePixelRatio 缩小逻辑尺寸，同时保留原始像素分辨率避免嵌入后变糊。
 */
void fitPdfImageForPage(QImage* image, qreal maxWidth, qreal maxHeight)
{
    if (image == nullptr || image->isNull()) {
        return;
    }
    qreal dpiX = image->dotsPerMeterX() > 0 ? image->dotsPerMeterX() * 0.0254 : 96.0;
    qreal dpiY = image->dotsPerMeterY() > 0 ? image->dotsPerMeterY() * 0.0254 : 96.0;
    if (dpiX <= 0.0) {
        dpiX = 96.0;
    }
    if (dpiY <= 0.0) {
        dpiY = 96.0;
    }
    qreal baseScale = (dpiX + dpiY) / (2.0 * 96.0);
    if (baseScale < 0.01) {
        baseScale = 1.0;
    }
    const qreal logicalW = image->width() / baseScale;
    const qreal logicalH = image->height() / baseScale;
    qreal factor = 1.0;
    if (maxWidth > 0.0 && logicalW > maxWidth) {
        factor = qMin(factor, maxWidth / logicalW);
    }
    if (maxHeight > 0.0 && logicalH > maxHeight) {
        factor = qMin(factor, maxHeight / logicalH);
    }
    const qreal displayScale = factor < 0.999 ? baseScale / factor : baseScale;
    image->setDevicePixelRatio(displayScale);
}

/**
 * EPUB 章节拆分器按顶层元素识别标题：把 markdownrenderer 生成的
 * `<a name="slug"></a><hN>` 改为 `<hN><a name="slug"></a>`（锚点移入标题，
 * 现有 EPUB 序列化器会保留标题文本并在序列化时忽略无 href 的锚点），
 * 避免标题前锚点被误判为前言章节并保证章节标题位于顶层。
 */
QString relocateHeadingAnchorsForEpub(const QString& html)
{
    static const QRegularExpression re(
        QStringLiteral("<a name=\"([^\"]*)\"></a>(<h([1-6])(?:\\s[^>]*)?>)"));
    if (!re.match(html).hasMatch()) {
        return html;
    }
    QString out;
    out.reserve(html.size());
    int last = 0;
    QRegularExpressionMatchIterator it = re.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        out += m.captured(2);
        out += QStringLiteral("<a name=\"") + m.captured(1) + QStringLiteral("\"></a>");
        last = m.capturedEnd();
    }
    out += html.mid(last);
    return out;
}

// ---- 图片尺寸属性约束（Typora 尺寸语法导出） ----

struct ExportImgAttr {
    QString name;
    QString nameLower;
    QString rawValue;
    bool hasValue = false;
};

bool parseExportImgAttrs(const QString& tag, QVector<ExportImgAttr>* attrs)
{
    const int n = tag.size();
    if (n < 4 || tag.mid(0, 4).compare(QStringLiteral("<img"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    int p = 4;
    while (p < n) {
        while (p < n && tag.at(p).isSpace()) {
            ++p;
        }
        if (p >= n) {
            return false;
        }
        if (tag.at(p) == QLatin1Char('>')) {
            return true;
        }
        if (tag.at(p) == QLatin1Char('/') && p + 1 < n && tag.at(p + 1) == QLatin1Char('>')) {
            return true;
        }
        if (tag.at(p) == QLatin1Char('/')) {
            ++p;
            continue;
        }
        const int nameStart = p;
        while (p < n) {
            const QChar c = tag.at(p);
            if (c.isSpace() || c == QLatin1Char('=') || c == QLatin1Char('>') || c == QLatin1Char('/')) {
                break;
            }
            ++p;
        }
        if (p == nameStart) {
            ++p;
            continue;
        }
        ExportImgAttr attr;
        attr.name = tag.mid(nameStart, p - nameStart);
        attr.nameLower = attr.name.toLower();
        while (p < n && tag.at(p).isSpace()) {
            ++p;
        }
        if (p < n && tag.at(p) == QLatin1Char('=')) {
            ++p;
            while (p < n && tag.at(p).isSpace()) {
                ++p;
            }
            attr.hasValue = true;
            if (p < n && (tag.at(p) == QLatin1Char('"') || tag.at(p) == QLatin1Char('\''))) {
                const QChar quote = tag.at(p);
                ++p;
                const int valueStart = p;
                while (p < n && tag.at(p) != quote) {
                    ++p;
                }
                if (p >= n) {
                    return false;
                }
                attr.rawValue = tag.mid(valueStart, p - valueStart);
                ++p;
            } else {
                const int valueStart = p;
                while (p < n && !tag.at(p).isSpace() && tag.at(p) != QLatin1Char('>')) {
                    if (tag.at(p) == QLatin1Char('/') && p + 1 < n && tag.at(p + 1) == QLatin1Char('>')) {
                        break;
                    }
                    ++p;
                }
                attr.rawValue = tag.mid(valueStart, p - valueStart);
            }
        }
        attrs->append(attr);
    }
    return false;
}

QString buildExportImgTag(const QVector<ExportImgAttr>& attrs, bool selfClosing)
{
    QString out = QStringLiteral("<img");
    for (const ExportImgAttr& attr : attrs) {
        out += QLatin1Char(' ');
        out += attr.name;
        if (attr.hasValue) {
            out += QStringLiteral("=\"");
            out += attr.rawValue;
            out += QLatin1Char('"');
        }
    }
    out += selfClosing ? QStringLiteral(" />") : QStringLiteral(">");
    return out;
}

bool readExportLocalImageSize(const QString& rawSrc, const QString& baseDir, QSize* sizeOut)
{
    if (rawSrc.isEmpty() || baseDir.isEmpty()) {
        return false;
    }
    const QString src = htmlUnescape(rawSrc).trimmed();
    if (src.isEmpty() || src.startsWith(QLatin1Char('/')) || src.startsWith(QLatin1Char('\\'))
        || src.startsWith(QStringLiteral("//"))) {
        return false;
    }
    const int colonIndex = src.indexOf(QLatin1Char(':'));
    const int slashIndex = src.indexOf(QLatin1Char('/'));
    if (colonIndex >= 0 && (slashIndex < 0 || colonIndex < slashIndex)) {
        return false;
    }
    const QString decoded = QUrl::fromPercentEncoding(src.toUtf8());
    if (decoded.isEmpty() || decoded.contains(QChar::Null) || decoded.startsWith(QLatin1Char('/'))
        || decoded.startsWith(QLatin1Char('\\')) || QDir::isAbsolutePath(decoded)) {
        return false;
    }
    if (imageMimeTypeForPath(decoded).isEmpty()) {
        return false;
    }
    const QFileInfo info(QDir(baseDir).filePath(decoded));
    if (!info.exists() || !info.isFile() || info.size() <= 0 || info.size() > kMaxEmbeddedImageBytes) {
        return false;
    }
    const QString canonical = info.canonicalFilePath();
    if (!isInsideDirectory(baseDir, canonical)) {
        return false;
    }
    QImageReader reader(canonical);
    if (!reader.canRead() || !isAllowedRasterFormat(QString::fromLatin1(reader.format()))) {
        return false;
    }
    const QSize size = reader.size();
    if (!isWithinExportImageLimits(size)) {
        return false;
    }
    if (sizeOut != nullptr) {
        *sizeOut = size;
    }
    return true;
}

/**
 * 对带 width/height 的 <img> 应用尺寸约束：
 * - 仅给单边且本地图片可读取头部时，按比例补齐另一边（DOCX/EPUB 需要双属性）；
 * - 超过 maxWidthPx/maxHeightPx 时等比缩放；
 * - addResponsiveStyle 为 true 时追加 max-width:100%;height:auto 防 HTML 溢出。
 * 普通不带尺寸属性的图片保持原样。
 */
QString constrainSizedImagesInHtml(const QString& html, const QUrl& baseUrl, int maxWidthPx,
                                   int maxHeightPx, bool addResponsiveStyle)
{
    if (html.isEmpty() || !html.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
        return html;
    }
    static const QRegularExpression imgRe(
        QStringLiteral("<img\\b(?:[^>\"']|\"[^\"]*\"|'[^']*')*>"),
        QRegularExpression::CaseInsensitiveOption);
    const QString baseDir = localBaseDirectory(baseUrl);
    QString out;
    out.reserve(html.size() + 128);
    int last = 0;
    QRegularExpressionMatchIterator it = imgRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString tag = m.captured(0);
        QVector<ExportImgAttr> attrs;
        if (!parseExportImgAttrs(tag, &attrs)) {
            out += tag;
            continue;
        }
        int widthIndex = -1;
        int heightIndex = -1;
        int styleIndex = -1;
        int srcIndex = -1;
        int origW = 0;
        int origH = 0;
        bool hasW = false;
        bool hasH = false;
        bool invalid = false;
        for (int k = 0; k < attrs.size(); ++k) {
            const ExportImgAttr& a = attrs.at(k);
            if (a.nameLower == QLatin1String("width")) {
                widthIndex = k;
                bool ok = false;
                origW = htmlUnescape(a.rawValue).trimmed().toInt(&ok);
                if (!ok || origW <= 0) {
                    invalid = true;
                } else {
                    hasW = true;
                }
            } else if (a.nameLower == QLatin1String("height")) {
                heightIndex = k;
                bool ok = false;
                origH = htmlUnescape(a.rawValue).trimmed().toInt(&ok);
                if (!ok || origH <= 0) {
                    invalid = true;
                } else {
                    hasH = true;
                }
            } else if (a.nameLower == QLatin1String("style")) {
                styleIndex = k;
            } else if (a.nameLower == QLatin1String("src")) {
                srcIndex = k;
            }
        }
        if (invalid || (!hasW && !hasH)) {
            out += tag;
            continue;
        }
        int targetW = origW;
        int targetH = origH;
        QSize srcSize;
        bool srcSizeLoaded = false;
        auto ensureSourceSize = [&]() {
            if (!srcSizeLoaded && srcIndex >= 0) {
                srcSizeLoaded = true;
                readExportLocalImageSize(attrs.at(srcIndex).rawValue, baseDir, &srcSize);
            }
            return !srcSize.isNull() && srcSize.width() > 0 && srcSize.height() > 0;
        };
        if (hasW && !hasH && ensureSourceSize()) {
            targetH = qMax(1, qRound(static_cast<double>(targetW) * srcSize.height() / srcSize.width()));
            hasH = true;
        } else if (!hasW && hasH && ensureSourceSize()) {
            targetW = qMax(1, qRound(static_cast<double>(targetH) * srcSize.width() / srcSize.height()));
            hasW = true;
        }
        double scale = 1.0;
        if (hasW && maxWidthPx > 0 && targetW > maxWidthPx) {
            scale = qMin(scale, static_cast<double>(maxWidthPx) / targetW);
        }
        if (hasH && maxHeightPx > 0 && targetH > maxHeightPx) {
            scale = qMin(scale, static_cast<double>(maxHeightPx) / targetH);
        }
        if (scale < 1.0) {
            if (hasW) {
                targetW = qMax(1, qRound(targetW * scale));
            }
            if (hasH) {
                targetH = qMax(1, qRound(targetH * scale));
            }
        }
        const bool dimsChanged = (hasW != (widthIndex >= 0) || hasH != (heightIndex >= 0)
                                  || (hasW && targetW != origW) || (hasH && targetH != origH));
        bool needResponsive = false;
        if (addResponsiveStyle) {
            const QString existingStyle = styleIndex >= 0 ? attrs.at(styleIndex).rawValue.toLower() : QString();
            needResponsive = !existingStyle.contains(QStringLiteral("max-width"));
        }
        if (!dimsChanged && !needResponsive) {
            out += tag;
            continue;
        }
        QVector<ExportImgAttr> rebuiltAttrs;
        rebuiltAttrs.reserve(attrs.size() + 2);
        for (int k = 0; k < attrs.size(); ++k) {
            if (k == widthIndex || k == heightIndex) {
                continue;
            }
            if (k == styleIndex) {
                ExportImgAttr styleAttr = attrs.at(k);
                if (needResponsive && !styleAttr.rawValue.trimmed().endsWith(QLatin1Char(';'))) {
                    styleAttr.rawValue += QLatin1Char(';');
                }
                if (needResponsive) {
                    styleAttr.rawValue += QStringLiteral(" max-width:100%; height:auto;");
                }
                rebuiltAttrs.append(styleAttr);
                continue;
            }
            rebuiltAttrs.append(attrs.at(k));
        }
        auto appendAttr = [&rebuiltAttrs](const QString& name, const QString& value) {
            ExportImgAttr a;
            a.name = name;
            a.nameLower = name.toLower();
            a.hasValue = true;
            a.rawValue = value;
            rebuiltAttrs.append(a);
        };
        if (hasW) {
            appendAttr(QStringLiteral("width"), QString::number(targetW));
        }
        if (hasH) {
            appendAttr(QStringLiteral("height"), QString::number(targetH));
        }
        if (needResponsive && styleIndex < 0) {
            appendAttr(QStringLiteral("style"), QStringLiteral("max-width:100%; height:auto;"));
        }
        const bool selfClosing = tag.trimmed().endsWith(QStringLiteral("/>"));
        out += buildExportImgTag(rebuiltAttrs, selfClosing);
    }
    out += html.mid(last);
    return out;
}

/**
 * 将 PDF HTML 中的本地相对栅格图片与 data URI 栅格图片注册为文档资源。
 * 合法图片改用 qingmo-image:// 资源 URL；越界/缺失/超限/不支持的本地图片改用不可加载的
 * qingmo-blocked:// 占位 URL，避免底层文档按 baseUrl 读取目录外文件；远程图片保持原样。
 */
QString processPdfImages(const QString& html, const QUrl& baseUrl,
                         QHash<QUrl, QImage>* resources)
{
    if (html.isEmpty() || resources == nullptr
        || !html.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
        return html;
    }
    const QString baseDir = localBaseDirectory(baseUrl);
    static const QRegularExpression imgTagRe(QStringLiteral("<img\\b[^>]*>"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression srcAttrRe(
        QStringLiteral("(\\bsrc\\s*=\\s*)(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'=<>`]+))"),
        QRegularExpression::CaseInsensitiveOption);

    QString result;
    result.reserve(html.size());
    int copiedUpTo = 0;
    int imageSerial = 0;
    QRegularExpressionMatchIterator it = imgTagRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch tagMatch = it.next();
        const QString tag = tagMatch.captured(0);
        const QRegularExpressionMatch srcMatch = srcAttrRe.match(tag);
        if (!srcMatch.hasMatch()) {
            continue;
        }
        int valueGroup = 2;
        if (srcMatch.capturedStart(2) < 0) {
            valueGroup = srcMatch.capturedStart(3) >= 0 ? 3 : 4;
        }
        const QString rawSrc = srcMatch.captured(valueGroup);
        const QString src = htmlUnescape(rawSrc).trimmed();
        if (src.isEmpty()) {
            continue;
        }
        // 已由 Mermaid/数学公式阶段注册的资源保持不变。
        if (src.startsWith(QStringLiteral("qingmo-math:"), Qt::CaseInsensitive)
            || src.startsWith(QStringLiteral("qingmo-diagram:"), Qt::CaseInsensitive)
            || src.startsWith(QStringLiteral("qingmo-image:"), Qt::CaseInsensitive)) {
            continue;
        }
        // 远程图片不联网加载，保持原有行为。
        if (src.startsWith(QStringLiteral("//"))
            || src.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
            || src.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
            continue;
        }

        QImage image;
        bool ok = false;
        if (src.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
            ok = decodeDataUriRasterImage(src, &image);
        } else {
            QByteArray bytes;
            QString mime;
            ok = readLocalRasterImageBytes(rawSrc, baseDir, &bytes, &mime)
                && decodeRasterImageBytes(bytes, &image);
        }
        const QString url = ok
                                ? QStringLiteral("qingmo-image://img%1").arg(imageSerial)
                                : QStringLiteral("qingmo-blocked://img%1").arg(imageSerial);
        ++imageSerial;
        if (ok) {
            fitPdfImageForPage(&image, 620.0, 860.0);
            resources->insert(QUrl(url), image);
        }
        QString newTag = tag;
        newTag.replace(srcMatch.capturedStart(valueGroup), srcMatch.capturedLength(valueGroup), url);
        result += html.mid(copiedUpTo, tagMatch.capturedStart() - copiedUpTo);
        result += newTag;
        copiedUpTo = tagMatch.capturedEnd();
    }
    result += html.mid(copiedUpTo);
    return result;
}

/** 把 HTML 中可内嵌的本地图片 src 替换为 data URI。 */
QString embedLocalImages(const QString& html, const QUrl& baseUrl)
{
    const QString baseDir = localBaseDirectory(baseUrl);
    if (baseDir.isEmpty() || html.isEmpty()) {
        return html;
    }

    static const QRegularExpression imgTagRe(QStringLiteral("<img\\b[^>]*>"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression srcAttrRe(
        QStringLiteral("(\\bsrc\\s*=\\s*)(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'=<>`]+))"),
        QRegularExpression::CaseInsensitiveOption);

    QString result;
    result.reserve(html.size());
    int copiedUpTo = 0;
    QRegularExpressionMatchIterator it = imgTagRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch tagMatch = it.next();
        const QString tag = tagMatch.captured(0);
        const QRegularExpressionMatch srcMatch = srcAttrRe.match(tag);
        if (!srcMatch.hasMatch()) {
            continue;
        }

        int valueGroup = 2;
        if (srcMatch.capturedStart(2) < 0) {
            valueGroup = srcMatch.capturedStart(3) >= 0 ? 3 : 4;
        }
        QString dataUri;
        if (!tryBuildImageDataUri(srcMatch.captured(valueGroup), baseDir, &dataUri)) {
            continue;
        }

        QString newTag = tag;
        newTag.replace(srcMatch.capturedStart(valueGroup),
                       srcMatch.capturedLength(valueGroup), dataUri);
        result += html.mid(copiedUpTo, tagMatch.capturedStart() - copiedUpTo);
        result += newTag;
        copiedUpTo = tagMatch.capturedEnd();
    }
    result += html.mid(copiedUpTo);
    return result;
}

/**
 * 把 HTML 中的 mermaid 代码块渲染为图片。
 * embedBase64=true 时输出 data URI（独立 HTML）；否则输出 qingmo-diagram:// 资源引用并写入 resources（PDF）。
 */
QString processMermaidBlocks(const QString& html, const MermaidStyle& baseStyle, bool embedBase64,
                             QHash<QUrl, QImage>* resources)
{
    if (!html.contains(QStringLiteral("language-mermaid"))) {
        return html;
    }
    static const QRegularExpression mermaidRe(
        QStringLiteral("<pre><code class=\"[^\"]*language-mermaid[^\"]*\">([\\s\\S]*?)</code></pre>"));
    if (!mermaidRe.match(html).hasMatch()) {
        return html;
    }
    MermaidStyle style = baseStyle;
    style.scale = 2.0;
    if (style.maxWidth <= 0.0) {
        style.maxWidth = 760.0;
    }
    if (style.fontSizePx <= 0) {
        style.fontSizePx = 14;
    }

    QString out;
    out.reserve(html.size());
    int last = 0;
    QRegularExpressionMatchIterator it = mermaidRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();

        const QString source = htmlUnescape(m.captured(1)).trimmed();
        const MermaidResult result = renderMermaid(source, style);
        if (!result.ok || result.image.isNull()) {
            const QString err = result.error.isEmpty() ? QStringLiteral("未知错误") : result.error;
            out += QStringLiteral("<p style=\"color:#b42318;\">Mermaid 渲染失败：%1</p>")
                       .arg(htmlEscape(err));
            out += m.captured(0);
            continue;
        }
        const int logicalW = qMax(1, qRound(result.image.width() / style.scale));
        const int logicalH = qMax(1, qRound(result.image.height() / style.scale));
        QString imgSrc;
        if (embedBase64) {
            QImage raw = result.image;
            raw.setDevicePixelRatio(1.0);
            QByteArray bytes;
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            raw.save(&buffer, "PNG");
            buffer.close();
            imgSrc = QStringLiteral("data:image/png;base64,")
                + QString::fromLatin1(bytes.toBase64());
            out += QStringLiteral("<p align=\"center\" style=\"margin-top:8px; margin-bottom:12px;\">"
                                  "<img src=\"%1\" width=\"%2\" height=\"%3\" alt=\"Mermaid diagram\" /></p>")
                       .arg(imgSrc)
                       .arg(logicalW)
                       .arg(logicalH);
        } else {
            const QString keySource = source + QLatin1Char('|')
                + QString::number(static_cast<int>(style.maxWidth)) + QLatin1Char('|')
                + style.background.name() + style.text.name() + style.accent.name();
            const QString key = QString::fromLatin1(
                QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex());
            const QString urlText = QStringLiteral("qingmo-diagram://") + key;
            QImage image = result.image;
            // PDF 页面内容区约 180mm 宽（约 680 CSS px），同时限制高度避免高图跨页；
            // 通过提高 DPR 缩小逻辑显示尺寸，保留高清像素避免裁切。
            qreal displayScale = style.scale;
            qreal factor = 1.0;
            const qreal maxPdfWidth = 620.0;
            const qreal maxPdfHeight = 860.0;
            if (logicalW > maxPdfWidth) {
                factor = qMin(factor, maxPdfWidth / logicalW);
            }
            if (logicalH > maxPdfHeight) {
                factor = qMin(factor, maxPdfHeight / logicalH);
            }
            if (factor < 0.999) {
                displayScale = style.scale / factor;
            }
            image.setDevicePixelRatio(displayScale);
            if (resources) {
                resources->insert(QUrl(urlText), image);
            }
            out += QStringLiteral("<p align=\"center\" style=\"margin-top:8px; margin-bottom:12px;\">"
                                  "<img src=\"%1\" /></p>")
                       .arg(urlText);
        }
    }
    out += html.mid(last);
    return out;
}

/** 导出正文基础字号（pt）；无效时回退 11pt。 */
int exportFontPt(const ExportContext& ctx)
{
    return ctx.themeFontPt > 0 ? ctx.themeFontPt : 11;
}

/** 生效的导出样式表：ctx.css 为空且提供主题时回退主题预览 CSS。 */
QString effectiveExportCss(const ExportContext& ctx)
{
    if (!ctx.css.trimmed().isEmpty() || ctx.theme == nullptr) {
        return ctx.css;
    }
    return ctx.theme->previewCss(exportFontPt(ctx));
}

/** 将 QImage 编码为 PNG data URI；按 dpr 写入 DPI 元数据，使不读取 width/height 的消费者得到逻辑尺寸。 */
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

/**
 * 把 HTML 中的数学公式标记渲染为 PNG 图片标记。
 * embedBase64=true 输出 data URI（HTML/DOCX/EPUB）；false 输出 qingmo-math:// 资源并写入 resources（PDF）。
 * 渲染失败时保留原始样式标记，不产生破图。
 */
QString processMathHtml(const QString& html, const ExportContext& ctx, bool embedBase64,
                        qreal maxWidth, QHash<QUrl, QImage>* resources)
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
    const int fontPt = exportFontPt(ctx);
    const int fontPx = qMax(8, qRound(fontPt * (96.0 / 72.0)));
    MathStyle baseStyle;
    baseStyle.foreground = (ctx.theme != nullptr && ctx.theme->previewText.isValid())
                               ? ctx.theme->previewText
                               : QColor(QStringLiteral("#1F2328"));
    baseStyle.background = QColor(Qt::transparent);
    baseStyle.fontFamily = ctx.theme != nullptr ? themeBodyFontFamily(*ctx.theme)
                                                 : themeBodyFontFamily(Theme());
    baseStyle.fontSizePx = fontPx;
    baseStyle.dpiScale = 2.0;
    baseStyle.maxWidth = maxWidth;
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
        QString src;
        if (embedBase64) {
            src = encodePngDataUri(result.image, dpr);
            if (src.isEmpty()) {
                out += m.captured(0);
                continue;
            }
        } else {
            const QString keySource = (display ? QStringLiteral("D|") : QStringLiteral("I|"))
                + source + QLatin1Char('|') + style.foreground.name() + QLatin1Char('|')
                + style.fontFamily + QLatin1Char('|') + QString::number(style.fontSizePx)
                + QLatin1Char('|') + QString::number(style.maxWidth, 'g', 17)
                + QLatin1Char('|') + QString::number(dpr, 'g', 17);
            const QString key = QString::fromLatin1(
                QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex());
            src = QStringLiteral("qingmo-math://") + key;
            if (resources != nullptr) {
                resources->insert(QUrl(src), result.image);
            }
        }
        const QString img = QStringLiteral(
            "<img src=\"%1\" width=\"%2\" height=\"%3\" alt=\"数学公式\" style=\"vertical-align:middle;\" />")
            .arg(src)
            .arg(logicalW)
            .arg(logicalH);
        if (display) {
            out += QStringLiteral(
                       "<p align=\"center\" style=\"margin-top:8px; margin-bottom:12px; text-indent:0;\">")
                + img + QStringLiteral("</p>");
        } else {
            out += img;
        }
    }
    out += html.mid(last);
    return out;
}

/** 组装完整 HTML5 文档。 */
QString buildHtmlDocument(const QString& markdown, const ExportContext& ctx)
{
    const int fontPt = exportFontPt(ctx);
    RenderOptions renderOptions;
    renderOptions.darkTheme = ctx.theme != nullptr && ctx.theme->dark;
    QString body = renderMarkdownToHtml(markdown, renderOptions);
    body = processMermaidBlocks(body, ctx.diagramStyle, true, nullptr);
    if (ctx.theme != nullptr) {
        body = applyThemeHtmlStructure(body, *ctx.theme, fontPt);
    }
    body = processMathHtml(body, ctx, true, 640.0, nullptr);
    body = constrainSizedImagesInHtml(body, ctx.baseUrl, 1200, 1600, true);
    body = embedLocalImages(body, ctx.baseUrl);

    const QString css = effectiveExportCss(ctx);
    QString html;
    html.reserve(body.size() + css.size() + 640);
    html += QStringLiteral("<!DOCTYPE html>\n");
    html += QStringLiteral("<html lang=\"zh-CN\">\n");
    html += QStringLiteral("<head>\n");
    html += QStringLiteral("<meta charset=\"utf-8\">\n");
    html += QStringLiteral("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n");
    html += QStringLiteral("<title>");
    html += htmlEscape(ctx.title);
    html += QStringLiteral("</title>\n");
    html += QStringLiteral("<style>\n");
    html += css;
    if (ctx.theme != nullptr) {
        const QString extraCss = themeExportCss(*ctx.theme);
        if (!extraCss.isEmpty()) {
            html += QLatin1Char('\n');
            html += extraCss;
        }
    }
    if (!css.endsWith(QLatin1Char('\n'))) {
        html += QLatin1Char('\n');
    }
    html += QStringLiteral("</style>\n");
    html += QStringLiteral("</head>\n");
    html += QStringLiteral("<body>\n");
    html += body;
    if (!body.isEmpty() && !body.endsWith(QLatin1Char('\n'))) {
        html += QLatin1Char('\n');
    }
    html += QStringLiteral("</body>\n");
    html += QStringLiteral("</html>\n");
    return html;
}

/** 校验输出路径的目录部分；非法时返回 false 并填写中文错误。 */
bool validateOutputPath(const QString& outPath, QString* error)
{
    if (outPath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("输出路径为空"));
        return false;
    }
    const QFileInfo outInfo(outPath);
    if (outInfo.exists() && outInfo.isDir()) {
        setError(error, QStringLiteral("输出路径是目录：%1").arg(outPath));
        return false;
    }
    const QFileInfo parentInfo(outInfo.absolutePath());
    if (!parentInfo.exists() || !parentInfo.isDir()) {
        setError(error, QStringLiteral("输出目录不存在：%1").arg(outInfo.absolutePath()));
        return false;
    }
    if (outInfo.exists()) {
        if (!outInfo.isWritable()) {
            setError(error, QStringLiteral("输出文件不可写：%1").arg(outPath));
            return false;
        }
    } else if (!parentInfo.isWritable()) {
        setError(error, QStringLiteral("输出目录不可写：%1").arg(outInfo.absolutePath()));
        return false;
    }
    return true;
}

/** 用 QSaveFile 原子写入 UTF-8 内容，失败时填写中文错误。 */
bool writeUtf8Atomically(const QString& outPath, const QByteArray& bytes, QString* error)
{
    QSaveFile file(outPath);
    if (!file.open(QIODevice::WriteOnly)) {
        setError(error, QStringLiteral("无法打开输出文件：%1（%2）").arg(outPath, file.errorString()));
        return false;
    }
    const qint64 written = file.write(bytes);
    if (written != bytes.size()) {
        const QString reason = file.errorString();
        file.cancelWriting();
        setError(error, QStringLiteral("写入输出文件失败：%1（%2）").arg(outPath, reason));
        return false;
    }
    if (!file.commit()) {
        setError(error, QStringLiteral("保存输出文件失败：%1（%2）").arg(outPath, file.errorString()));
        return false;
    }
    return true;
}

} // namespace

bool exportHtml(const QString& markdown, const ExportContext& ctx, const QString& outPath,
                QString* error)
{
    clearError(error);
    if (!validateOutputPath(outPath, error)) {
        return false;
    }
    const QString html = buildHtmlDocument(markdown, ctx);
    return writeUtf8Atomically(outPath, html.toUtf8(), error);
}

bool exportPdf(const QString& markdown, const ExportContext& ctx, const QString& outPath,
               QString* error)
{
    clearError(error);
    if (!validateOutputPath(outPath, error)) {
        return false;
    }

    const int fontPt = exportFontPt(ctx);
    QTextDocument document;
    document.setBaseUrl(ctx.baseUrl);
    document.setDefaultStyleSheet(effectiveExportCss(ctx));
    QHash<QUrl, QImage> resources;
    RenderOptions renderOptions;
    renderOptions.darkTheme = ctx.theme != nullptr && ctx.theme->dark;
    QString pdfHtml = renderMarkdownToHtml(markdown, renderOptions);
    pdfHtml = processMermaidBlocks(pdfHtml, ctx.diagramStyle, false, &resources);
    if (ctx.theme != nullptr) {
        pdfHtml = applyThemeHtmlStructure(pdfHtml, *ctx.theme, fontPt);
    }
    pdfHtml = processMathHtml(pdfHtml, ctx, false, 620.0, &resources);
    pdfHtml = constrainSizedImagesInHtml(pdfHtml, ctx.baseUrl, 620, 860, false);
    pdfHtml = processPdfImages(pdfHtml, ctx.baseUrl, &resources);
    for (auto it = resources.constBegin(); it != resources.constEnd(); ++it) {
        document.addResource(QTextDocument::ImageResource, it.key(), it.value());
    }
    document.setHtml(pdfHtml);
    if (ctx.theme != nullptr) {
        applyThemeDocumentFormatting(&document, *ctx.theme, fontPt);
    } else {
        // Qt 会给 h1-h6 自动添加 FontSizeAdjustment 覆盖 CSS 字号，PDF 导出同样清除
        for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
            if (block.blockFormat().headingLevel() <= 0) {
                continue;
            }
            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid()) {
                    continue;
                }
                QTextCharFormat cf = fragment.charFormat();
                if (cf.hasProperty(QTextFormat::FontSizeAdjustment)) {
                    const int start = fragment.position();
                    const int length = fragment.length();
                    cf.clearProperty(QTextFormat::FontSizeAdjustment);
                    QTextCursor cursor(&document);
                    cursor.setPosition(start);
                    cursor.setPosition(start + length, QTextCursor::KeepAnchor);
                    cursor.setCharFormat(cf);
                }
            }
        }
    }

    {
        QPdfWriter writer(outPath);
        // 自定义外观页边距：Qt 5.15 的 QTextDocument::print 不反映 documentMargin，改由页面边距生效；
        // 按 96dpi 将预览像素边距换算为毫米（-1 表示默认 30px）。
        const int pageMarginPx = ctx.pageMarginPx >= 0 ? qBound(0, ctx.pageMarginPx, 120) : 30;
        const qreal pageMarginMm = pageMarginPx * 25.4 / 96.0;
        const QPageLayout layout(QPageSize(QPageSize::A4), QPageLayout::Portrait,
                                 QMarginsF(pageMarginMm, pageMarginMm, pageMarginMm, pageMarginMm),
                                 QPageLayout::Millimeter);
        writer.setPageLayout(layout);
        writer.setResolution(300);
        writer.setTitle(ctx.title);
        document.print(&writer);
    }

    const QFileInfo outInfo(outPath);
    if (!outInfo.exists() || !outInfo.isFile() || outInfo.size() <= 0) {
        QFile::remove(outPath);
        setError(error, QStringLiteral("PDF 导出失败：未生成有效输出文件：%1").arg(outPath));
        return false;
    }

    QFile check(outPath);
    if (!check.open(QIODevice::ReadOnly)) {
        QFile::remove(outPath);
        setError(error, QStringLiteral("PDF 导出失败：无法读取输出文件：%1").arg(outPath));
        return false;
    }
    const QByteArray header = check.read(5);
    check.close();
    if (header != QByteArrayLiteral("%PDF-")) {
        QFile::remove(outPath);
        setError(error, QStringLiteral("PDF 导出失败：输出文件格式无效：%1").arg(outPath));
        return false;
    }
    return true;
}

bool exportDocx(const QString& markdown, const ExportContext& ctx, const QString& outPath,
                QString* error)
{
    clearError(error);
    if (!validateOutputPath(outPath, error)) {
        return false;
    }
    QByteArray bytes;
    const int fontPt = exportFontPt(ctx);
    RenderOptions renderOptions;
    renderOptions.darkTheme = ctx.theme != nullptr && ctx.theme->dark;
    QString html = renderMarkdownToHtml(markdown, renderOptions);
    // Mermaid 图表离线渲染为 PNG data URI，供 Word 构建器写入 word/media。
    html = processMermaidBlocks(html, ctx.diagramStyle, true, nullptr);
    if (ctx.theme != nullptr) {
        html = applyThemeHtmlStructure(html, *ctx.theme, fontPt);
    }
    html = processMathHtml(html, ctx, true, 540.0, nullptr);
    html = constrainSizedImagesInHtml(html, ctx.baseUrl, 576, 816, false);
    if (!office::buildDocx(markdown, html, ctx, &bytes, error)) {
        return false;
    }
    return writeUtf8Atomically(outPath, bytes, error);
}

bool exportEpub(const QString& markdown, const ExportContext& ctx, const QString& outPath,
                QString* error)
{
    clearError(error);
    if (!validateOutputPath(outPath, error)) {
        return false;
    }
    QByteArray bytes;
    // Mermaid 图表与数学公式转为 data URI 供 EPUB 解析器写入 media；主题结构变换由 EpubWriter 在章节拆分后应用
    RenderOptions renderOptions;
    renderOptions.darkTheme = ctx.theme != nullptr && ctx.theme->dark;
    QString html = renderMarkdownToHtml(markdown, renderOptions);
    html = relocateHeadingAnchorsForEpub(html);
    html = processMermaidBlocks(html, ctx.diagramStyle, true, nullptr);
    html = processMathHtml(html, ctx, true, 600.0, nullptr);
    html = constrainSizedImagesInHtml(html, ctx.baseUrl, 720, 960, false);
    if (!office::buildEpub(markdown, html, ctx, &bytes, error)) {
        return false;
    }
    return writeUtf8Atomically(outPath, bytes, error);
}

QString exportTitleFromPath(const QString& filePath)
{
    if (filePath.trimmed().isEmpty()) {
        return QString();
    }
    const QFileInfo info(filePath);
    const QString base = info.completeBaseName();
    return base.isEmpty() ? info.fileName() : base;
}

QString docxFileFilter()
{
    return QStringLiteral("Word 文档 (*.docx)");
}

QString docxExtension()
{
    return QStringLiteral("docx");
}

QString epubFileFilter()
{
    return QStringLiteral("EPUB 电子书 (*.epub)");
}

QString epubExtension()
{
    return QStringLiteral("epub");
}

} // namespace qingmo
