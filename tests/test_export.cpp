// QingMo - 导出模块测试（独立 HTML / A4 PDF / Word / EPUB）
#include "core/markdownrenderer.h"
#include "export/exporter.h"
#include "theme.h"
#include "themehtml.h"

#include <QApplication>
#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>

using namespace qingmo;

namespace {

/** 生成一张小 PNG 图片用于导出测试。 */
bool saveTestPng(const QString& path, const QColor& color)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(color);
    return image.save(path, "PNG");
}

/** 生成指定尺寸的不透明 PNG 文件（RGB32 无 alpha 通道，便于断言 PDF 内嵌图像尺寸）。 */
bool saveOpaquePng(const QString& path, int width, int height, const QColor& color)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    return image.save(path, "PNG");
}

/** 生成内存中的不透明 PNG 字节。 */
QByteArray makeOpaquePngBytes(int width, int height, const QColor& color)
{
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    buffer.close();
    return bytes;
}

/** 从 PDF 字节中提取图像 XObject 声明的宽高（扫描 /Subtype /Image 字典）。 */
QVector<QSize> pdfImageSizes(const QByteArray& pdf)
{
    QVector<QSize> sizes;
    const QString text = QString::fromLatin1(pdf.constData(), pdf.size());
    static const QRegularExpression subtypeRe(QStringLiteral("/Subtype\\s*/Image\\b"));
    static const QRegularExpression widthRe(QStringLiteral("/Width\\s+(\\d+)"));
    static const QRegularExpression heightRe(QStringLiteral("/Height\\s+(\\d+)"));
    QRegularExpressionMatchIterator it = subtypeRe.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const int start = m.capturedEnd();
        int limit = qMin(text.size(), start + 600);
        const int streamPos = text.indexOf(QStringLiteral("stream"), start);
        if (streamPos >= 0 && streamPos < limit) {
            limit = streamPos;
        }
        const QString dict = text.mid(start, limit - start);
        const QRegularExpressionMatch wm = widthRe.match(dict);
        const QRegularExpressionMatch hm = heightRe.match(dict);
        if (wm.hasMatch() && hm.hasMatch()) {
            sizes.append(QSize(wm.captured(1).toInt(), hm.captured(1).toInt()));
        }
    }
    return sizes;
}

/** 判断 PDF 图像尺寸列表中是否包含指定宽高。 */
bool pdfHasImageSize(const QVector<QSize>& sizes, int width, int height)
{
    for (const QSize& size : sizes) {
        if (size.width() == width && size.height() == height) {
            return true;
        }
    }
    return false;
}

/** 读取整个文件的字节内容。 */
QByteArray readAllBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

/** 测试侧独立 CRC32 实现（不与被测实现共享代码）。 */
quint32 testCrc32(const QByteArray& data)
{
    quint32 crc = 0xFFFFFFFFu;
    for (const char ch : data) {
        crc ^= static_cast<quint8>(ch);
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

quint16 readLe16(const QByteArray& bytes, int offset)
{
    if (offset < 0 || offset + 2 > bytes.size()) {
        return 0;
    }
    return static_cast<quint16>(static_cast<quint8>(bytes.at(offset)))
           | (static_cast<quint16>(static_cast<quint8>(bytes.at(offset + 1))) << 8);
}

quint32 readLe32(const QByteArray& bytes, int offset)
{
    if (offset < 0 || offset + 4 > bytes.size()) {
        return 0;
    }
    return static_cast<quint32>(static_cast<quint8>(bytes.at(offset)))
           | (static_cast<quint32>(static_cast<quint8>(bytes.at(offset + 1))) << 8)
           | (static_cast<quint32>(static_cast<quint8>(bytes.at(offset + 2))) << 16)
           | (static_cast<quint32>(static_cast<quint8>(bytes.at(offset + 3))) << 24);
}

struct ZipEntryInfo {
    QString name;
    quint16 flags = 0;
    quint16 method = 0;
    quint32 crc = 0;
    quint32 compressedSize = 0;
    quint32 uncompressedSize = 0;
    quint32 localOffset = 0;
    quint16 localExtraLen = 0;
    QByteArray data;
};

struct ZipArchiveInfo {
    QVector<ZipEntryInfo> entries;
    QString error;

    const ZipEntryInfo* find(const QString& name) const
    {
        for (const ZipEntryInfo& entry : entries) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }
};

/** 解析 ZIP（Store 方法），校验 local/central 头一致性、EOCD 与 CRC32。 */
ZipArchiveInfo parseZip(const QByteArray& bytes)
{
    ZipArchiveInfo result;
    if (bytes.size() < 22 || readLe32(bytes, 0) != 0x04034b50u) {
        result.error = QStringLiteral("缺少 ZIP 本地文件头");
        return result;
    }

    int eocd = -1;
    const int minOffset = qMax(0, bytes.size() - 65557);
    for (int i = bytes.size() - 22; i >= minOffset; --i) {
        if (readLe32(bytes, i) == 0x06054b50u) {
            const quint16 commentLen = readLe16(bytes, i + 20);
            if (i + 22 + commentLen == bytes.size()) {
                eocd = i;
                break;
            }
        }
    }
    if (eocd < 0) {
        result.error = QStringLiteral("缺少 ZIP 中央目录结束记录");
        return result;
    }
    if (readLe16(bytes, eocd + 4) != 0 || readLe16(bytes, eocd + 6) != 0) {
        result.error = QStringLiteral("不支持分卷 ZIP");
        return result;
    }
    const quint16 total = readLe16(bytes, eocd + 10);
    if (readLe16(bytes, eocd + 8) != total) {
        result.error = QStringLiteral("ZIP 条目计数不一致");
        return result;
    }
    const quint32 cdSize = readLe32(bytes, eocd + 12);
    const quint32 cdOffset = readLe32(bytes, eocd + 16);
    if (cdOffset > static_cast<quint32>(bytes.size())
        || cdOffset + cdSize > static_cast<quint32>(bytes.size())) {
        result.error = QStringLiteral("ZIP 中央目录越界");
        return result;
    }

    int cursor = static_cast<int>(cdOffset);
    for (int index = 0; index < total; ++index) {
        if (cursor + 46 > bytes.size() || readLe32(bytes, cursor) != 0x02014b50u) {
            result.error = QStringLiteral("ZIP 中央目录条目损坏");
            return result;
        }
        ZipEntryInfo entry;
        entry.flags = readLe16(bytes, cursor + 8);
        entry.method = readLe16(bytes, cursor + 10);
        entry.crc = readLe32(bytes, cursor + 16);
        entry.compressedSize = readLe32(bytes, cursor + 20);
        entry.uncompressedSize = readLe32(bytes, cursor + 24);
        const quint16 nameLen = readLe16(bytes, cursor + 28);
        const quint16 extraLen = readLe16(bytes, cursor + 30);
        const quint16 commentLen = readLe16(bytes, cursor + 32);
        entry.localOffset = readLe32(bytes, cursor + 42);
        if (cursor + 46 + nameLen + extraLen + commentLen > bytes.size()) {
            result.error = QStringLiteral("ZIP 中央目录名称越界");
            return result;
        }
        entry.name = QString::fromUtf8(bytes.constData() + cursor + 46, nameLen);
        cursor += 46 + nameLen + extraLen + commentLen;

        const int local = static_cast<int>(entry.localOffset);
        if (local + 30 > bytes.size() || readLe32(bytes, local) != 0x04034b50u) {
            result.error = QStringLiteral("ZIP 本地文件头损坏：%1").arg(entry.name);
            return result;
        }
        const quint16 localFlags = readLe16(bytes, local + 6);
        const quint16 localMethod = readLe16(bytes, local + 8);
        const quint32 localCrc = readLe32(bytes, local + 14);
        const quint32 localComp = readLe32(bytes, local + 18);
        const quint32 localUncomp = readLe32(bytes, local + 22);
        const quint16 localNameLen = readLe16(bytes, local + 26);
        entry.localExtraLen = readLe16(bytes, local + 28);
        if (local + 30 + localNameLen + entry.localExtraLen > bytes.size()) {
            result.error = QStringLiteral("ZIP 本地文件头越界：%1").arg(entry.name);
            return result;
        }
        const QString localName =
            QString::fromUtf8(bytes.constData() + local + 30, localNameLen);
        if (localName != entry.name || localMethod != entry.method || localFlags != entry.flags
            || localCrc != entry.crc || localComp != entry.compressedSize
            || localUncomp != entry.uncompressedSize) {
            result.error = QStringLiteral("ZIP 本地/中央目录头不一致：%1").arg(entry.name);
            return result;
        }
        if (entry.method != 0 || entry.compressedSize != entry.uncompressedSize) {
            result.error = QStringLiteral("ZIP 条目不是 Store 存储：%1").arg(entry.name);
            return result;
        }
        const int dataStart = local + 30 + localNameLen + entry.localExtraLen;
        if (dataStart + static_cast<int>(entry.compressedSize) > bytes.size()) {
            result.error = QStringLiteral("ZIP 条目数据越界：%1").arg(entry.name);
            return result;
        }
        entry.data = bytes.mid(dataStart, static_cast<int>(entry.compressedSize));
        if (testCrc32(entry.data) != entry.crc) {
            result.error = QStringLiteral("ZIP CRC32 校验失败：%1").arg(entry.name);
            return result;
        }
        result.entries.append(entry);
    }
    if (cursor != static_cast<int>(cdOffset + cdSize)) {
        result.error = QStringLiteral("ZIP 中央目录大小不一致");
        return result;
    }
    return result;
}

/** 用 QXmlStreamReader 校验字节内容为 well-formed XML。 */
bool isValidXml(const QByteArray& bytes, QString* detail = nullptr)
{
    QXmlStreamReader reader(bytes);
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.hasError()) {
            if (detail != nullptr) {
                *detail = QStringLiteral("%1（第 %2 行）")
                              .arg(reader.errorString())
                              .arg(reader.lineNumber());
            }
            return false;
        }
    }
    return !reader.hasError();
}

/** 校验 ZIP 中所有 XML/关系/XHTML/OPF 条目均为 well-formed XML。 */
bool allMarkupWellFormed(const ZipArchiveInfo& zip, QString* badEntry, QString* detail)
{
    for (const ZipEntryInfo& entry : zip.entries) {
        if (entry.name.endsWith(QStringLiteral(".xml"))
            || entry.name.endsWith(QStringLiteral(".rels"))
            || entry.name.endsWith(QStringLiteral(".xhtml"))
            || entry.name.endsWith(QStringLiteral(".opf"))) {
            QString reason;
            if (!isValidXml(entry.data, &reason)) {
                if (badEntry != nullptr) {
                    *badEntry = entry.name;
                }
                if (detail != nullptr) {
                    *detail = reason;
                }
                return false;
            }
        }
    }
    return true;
}

/** 生成内存中的 PNG 字节。 */
QByteArray makePngBytes(int width, int height, const QColor& color)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    buffer.close();
    return bytes;
}

/** 提取 HTML 中所有 data:image/png;base64 载荷并解码。 */
QVector<QByteArray> extractHtmlPngDataUris(const QString& html)
{
    QVector<QByteArray> images;
    static const QRegularExpression re(QStringLiteral("data:image/png;base64,([A-Za-z0-9+/=]+)"));
    QRegularExpressionMatchIterator it = re.globalMatch(html);
    while (it.hasNext()) {
        images.append(QByteArray::fromBase64(it.next().captured(1).toLatin1()));
    }
    return images;
}

/** 校验字节可解码为有效 PNG，并返回尺寸。 */
bool decodePng(const QByteArray& bytes, QSize* sizeOut = nullptr)
{
    QImage image;
    if (!image.loadFromData(bytes, "PNG") || image.isNull() || image.width() <= 0
        || image.height() <= 0) {
        return false;
    }
    if (sizeOut != nullptr) {
        *sizeOut = image.size();
    }
    return true;
}

/** 统计 ZIP 中某前缀下的条目数量。 */
int countZipEntriesWithPrefix(const ZipArchiveInfo& zip, const QString& prefix)
{
    int count = 0;
    for (const ZipEntryInfo& entry : zip.entries) {
        if (entry.name.startsWith(prefix)) {
            ++count;
        }
    }
    return count;
}

/** 统计字符串出现次数（非重叠）。 */
int countOccurrences(const QString& text, const QString& needle)
{
    if (needle.isEmpty()) {
        return 0;
    }
    int count = 0;
    int from = 0;
    while (true) {
        const int pos = text.indexOf(needle, from);
        if (pos < 0) {
            break;
        }
        ++count;
        from = pos + needle.size();
    }
    return count;
}

/** 保存导出样例供人工复核（仅当 QINGMO_RENDER_SHOT_DIR 环境变量非空时写出）。 */
void maybeSaveExportSample(const QString& sourcePath, const QString& fileName)
{
    const QString dir = qEnvironmentVariable("QINGMO_RENDER_SHOT_DIR");
    if (dir.isEmpty()) {
        return;
    }
    const QString targetDir = dir + QStringLiteral("/export_samples");
    QDir().mkpath(targetDir);
    const QString dest = targetDir + QLatin1Char('/') + fileName;
    QFile::remove(dest);
    QFile::copy(sourcePath, dest);
}

} // namespace

class TestExport : public QObject
{
    Q_OBJECT

private slots:
    void exportHtmlEmbedsLocalImage();
    void exportHtmlRejectsDirectoryTraversal();
    void exportPdfCreatesValidFile();
    void exportPdfRejectsInvalidPaths();
    void exportPdfEmbedsLocalAndDataImages();
    void exportPdfBlocksUnsafeImages();
    void exportEmptyMarkdown();
    void exportMermaidDiagrams();
    void exportMermaidDocxEpub();
    void exportFormatFilters();
    void exportDocxCreatesValidPackage();
    void exportDocxRejectsInvalidInputs();
    void exportEpubCreatesValidPackage();
    void exportEpubSplitsChaptersAndHandlesErrors();
    void exportMathWithThemeAllFormats();
    void exportThemeStructureReuseHtml();
    void exportThemeStructureDocxEpub();
    void exportFrontMatterHiddenAllFormats();
    void exportTitleStripsExtension();
    void exportMarkdownEnhancementsAllFormats();
};

void TestExport::exportHtmlEmbedsLocalImage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString imagePath = dir.filePath(QStringLiteral("images/local.png"));
    QVERIFY(saveTestPng(imagePath, QColor(Qt::red)));
    const QByteArray pngBytes = readAllBytes(imagePath);
    QVERIFY(!pngBytes.isEmpty());

    const QString markdown = QStringLiteral(
        "# 导出标题\n\n"
        "正文 **加粗** 与 `代码`\n\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n\n"
        "![本地图片](images/local.png)\n\n"
        "![远程图片](https://example.com/remote.png)\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #123456; background: #ffffff; }");
    ctx.title = QStringLiteral("测试 <标题> & \"引号\"");

    const QString mdPath = dir.filePath(QStringLiteral("doc.md"));
    {
        QFile mdFile(mdPath);
        QVERIFY(mdFile.open(QIODevice::WriteOnly));
        QVERIFY(mdFile.write(markdown.toUtf8()) == markdown.toUtf8().size());
    }
    const QString markdownFromFile = QString::fromUtf8(readAllBytes(mdPath));
    QVERIFY(!markdownFromFile.isEmpty());

    const QString outPath = dir.filePath(QStringLiteral("out.html"));
    QString error = QStringLiteral("旧错误");
    QVERIFY(exportHtml(markdownFromFile, ctx, outPath, &error));
    QVERIFY(error.isEmpty());

    QVERIFY(QFileInfo::exists(outPath));
    const QByteArray bytes = readAllBytes(outPath);
    QVERIFY(!bytes.isEmpty());
    const QString html = QString::fromUtf8(bytes);

    QVERIFY(html.startsWith(QStringLiteral("<!DOCTYPE html>")));
    QVERIFY(html.contains(QStringLiteral("<html lang=\"zh-CN\">")));
    QVERIFY(html.contains(QStringLiteral("<meta charset=\"utf-8\">")));
    QVERIFY(html.contains(QStringLiteral("name=\"viewport\"")));
    QVERIFY(html.contains(QStringLiteral(
        "<title>测试 &lt;标题&gt; &amp; &quot;引号&quot;</title>")));
    QVERIFY(!html.contains(QStringLiteral("<title>测试 <标题>")));

    QVERIFY(html.contains(QStringLiteral("<style>")));
    QVERIFY(html.contains(ctx.css));
    QVERIFY(html.contains(QStringLiteral("<h1>导出标题</h1>")));
    QVERIFY(html.contains(QStringLiteral("<table>")));
    QVERIFY(html.contains(QStringLiteral("加粗")));

    const QString expectedDataUri = QStringLiteral("data:image/png;base64,")
                                    + QString::fromLatin1(pngBytes.toBase64());
    QVERIFY(html.contains(expectedDataUri));
    QVERIFY(!html.contains(QStringLiteral("src=\"images/local.png\"")));

    QVERIFY(html.contains(QStringLiteral("src=\"https://example.com/remote.png\"")));
    QCOMPARE(html.count(QStringLiteral("data:image/png;base64,")), 1);
}

void TestExport::exportHtmlRejectsDirectoryTraversal()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString outsideImage = dir.filePath(QStringLiteral("outside.png"));
    QVERIFY(saveTestPng(outsideImage, QColor(Qt::blue)));

    const QString markdown = QStringLiteral(
        "![目录穿越](../outside.png)\n\n"
        "![缺失图片](missing.png)\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(docsDir + QStringLiteral("/"));
    ctx.title = QStringLiteral("目录穿越");

    const QString outPath = dir.filePath(QStringLiteral("traversal.html"));
    QString error;
    QVERIFY(exportHtml(markdown, ctx, outPath, &error));
    QVERIFY(error.isEmpty());

    const QString html = QString::fromUtf8(readAllBytes(outPath));
    QVERIFY(html.contains(QStringLiteral("src=\"../outside.png\"")));
    QVERIFY(html.contains(QStringLiteral("src=\"missing.png\"")));
    QVERIFY(!html.contains(QStringLiteral("data:image/png;base64,")));
}

void TestExport::exportPdfCreatesValidFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString markdown = QStringLiteral(
        "# PDF 标题\n\n"
        "这是一段用于 PDF 导出的正文。\n\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #222222; }");
    ctx.title = QStringLiteral("PDF 导出测试");

    const QString outPath = dir.filePath(QStringLiteral("out.pdf"));
    QString error;
    QVERIFY(exportPdf(markdown, ctx, outPath, &error));
    QVERIFY(error.isEmpty());

    const QFileInfo info(outPath);
    QVERIFY(info.exists());
    QVERIFY(info.isFile());
    QVERIFY(info.size() > 1000);

    const QByteArray bytes = readAllBytes(outPath);
    QVERIFY(bytes.startsWith("%PDF-"));
}

void TestExport::exportPdfRejectsInvalidPaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    ExportContext ctx;
    ctx.title = QStringLiteral("无效路径");
    const QString markdown = QStringLiteral("# 标题\n\n正文\n");

    QString error;
    QVERIFY(!exportPdf(markdown, ctx, QString(), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!exportPdf(markdown, ctx, QStringLiteral("   "), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QString missingDirOut = dir.filePath(QStringLiteral("no_such_dir/out.pdf"));
    QVERIFY(!exportPdf(markdown, ctx, missingDirOut, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(missingDirOut));

    error.clear();
    QVERIFY(!exportPdf(markdown, ctx, dir.path(), &error));
    QVERIFY(!error.isEmpty());
}

void TestExport::exportEmptyMarkdown()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { font-size: 12pt; }");
    ctx.title = QStringLiteral("空文档");

    const QString htmlPath = dir.filePath(QStringLiteral("empty.html"));
    QString error;
    QVERIFY(exportHtml(QString(), ctx, htmlPath, &error));
    QVERIFY(error.isEmpty());
    const QString html = QString::fromUtf8(readAllBytes(htmlPath));
    QVERIFY(html.startsWith(QStringLiteral("<!DOCTYPE html>")));
    QVERIFY(html.contains(QStringLiteral("<body>")));
    QVERIFY(html.contains(QStringLiteral("</body>")));

    error.clear();
    const QString pdfPath = dir.filePath(QStringLiteral("empty.pdf"));
    QVERIFY(exportPdf(QString(), ctx, pdfPath, &error));
    QVERIFY(error.isEmpty());
    const QByteArray pdfBytes = readAllBytes(pdfPath);
    QVERIFY(pdfBytes.startsWith("%PDF-"));
    QVERIFY(pdfBytes.size() > 0);
}

void TestExport::exportMermaidDiagrams()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString markdown = QStringLiteral(
        "# 图表导出\n\n"
        "```mermaid\n"
        "flowchart LR\n"
        "    A[开始] --> B{判断}\n"
        "    B -->|是| C[完成]\n"
        "```\n\n"
        "```mermaid\n"
        "sequenceDiagram\n"
        "    participant A as 甲\n"
        "    participant B as 乙\n"
        "    A->>B: 你好\n"
        "    B-->>A: 收到\n"
        "```\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #1F2328; background: #ffffff; }");
    ctx.title = QStringLiteral("图表导出");
    ctx.diagramStyle.background = QColor("#ffffff");
    ctx.diagramStyle.text = QColor("#1F2328");
    ctx.diagramStyle.accent = QColor("#0969DA");
    ctx.diagramStyle.border = QColor("#D0D7DE");
    ctx.diagramStyle.muted = QColor("#6E7781");
    ctx.diagramStyle.fontSizePx = 14;

    const QString htmlPath = dir.filePath(QStringLiteral("out.html"));
    QString error;
    QVERIFY2(exportHtml(markdown, ctx, htmlPath, &error), qPrintable(error));
    const QString html = QString::fromUtf8(readAllBytes(htmlPath));
    QVERIFY(html.contains(QStringLiteral("data:image/png;base64,")));
    QVERIFY(!html.contains(QStringLiteral("language-mermaid")));
    QVERIFY(html.count(QStringLiteral("alt=\"Mermaid diagram\"")) == 2);

    const QString pdfPath = dir.filePath(QStringLiteral("out.pdf"));
    QVERIFY2(exportPdf(markdown, ctx, pdfPath, &error), qPrintable(error));
    const QByteArray pdf = readAllBytes(pdfPath);
    QVERIFY(pdf.startsWith("%PDF-"));
    QVERIFY(pdf.size() > 1000);
}

void TestExport::exportFormatFilters()
{
    QCOMPARE(docxExtension(), QStringLiteral("docx"));
    QCOMPARE(epubExtension(), QStringLiteral("epub"));
    QVERIFY(docxFileFilter().contains(QStringLiteral("*.docx")));
    QVERIFY(epubFileFilter().contains(QStringLiteral("*.epub")));
}

void TestExport::exportDocxCreatesValidPackage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString imagePath = dir.filePath(QStringLiteral("images/local.png"));
    QVERIFY(saveTestPng(imagePath, QColor(Qt::red)));
    const QByteArray pngBytes = readAllBytes(imagePath);
    QVERIFY(!pngBytes.isEmpty());

    const QString markdown = QStringLiteral(
        "# 中文标题 H1\n\n"
        "## 二级标题\n\n"
        "这是一段包含 **粗体**、*斜体*、~~删除线~~ 与 `行内代码` 的正文，"
        "以及 [外部链接](https://example.com/page?a=1&b=2)。\n\n"
        "第一行  \n第二行\n\n"
        "- 无序一\n"
        "- 无序二\n"
        "  - 嵌套项\n\n"
        "1. 有序一\n"
        "2. 有序二\n\n"
        "- [x] 已完成任务\n"
        "- [ ] 未完成任务\n\n"
        "> 引用块内容\n"
        ">\n"
        "> 第二段引用\n\n"
        "```cpp\n"
        "int main() {\n"
        "    return 0; // <xml> & 特殊\n"
        "}\n"
        "```\n\n"
        "| 列A | 列B |\n"
        "| --- | :---: |\n"
        "| 甲 | 乙 |\n"
        "| 丙 | 丁 |\n\n"
        "![本地图片](images/local.png)\n\n"
        "---\n\n"
        "结尾段落。\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #222222; }");
    ctx.title = QStringLiteral("Word 测试 <标题> & \"引号\"");

    const QString outPath = dir.filePath(QStringLiteral("out.docx"));
    QString error = QStringLiteral("旧错误");
    QVERIFY2(exportDocx(markdown, ctx, outPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());

    const QByteArray bytes = readAllBytes(outPath);
    QVERIFY(bytes.startsWith(QByteArrayLiteral("PK\x03\x04")));
    const ZipArchiveInfo zip = parseZip(bytes);
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));

    const QStringList required = {
        QStringLiteral("[Content_Types].xml"),       QStringLiteral("_rels/.rels"),
        QStringLiteral("word/document.xml"),         QStringLiteral("word/styles.xml"),
        QStringLiteral("word/numbering.xml"),        QStringLiteral("word/_rels/document.xml.rels"),
        QStringLiteral("docProps/core.xml"),         QStringLiteral("docProps/app.xml"),
        QStringLiteral("word/media/image1.png"),
    };
    for (const QString& name : required) {
        QVERIFY2(zip.find(name) != nullptr, qPrintable(QStringLiteral("缺少条目：") + name));
    }

    QString badEntry;
    QString xmlDetail;
    QVERIFY2(allMarkupWellFormed(zip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));

    const ZipEntryInfo* documentEntry = zip.find(QStringLiteral("word/document.xml"));
    const ZipEntryInfo* relsEntry = zip.find(QStringLiteral("word/_rels/document.xml.rels"));
    const ZipEntryInfo* coreEntry = zip.find(QStringLiteral("docProps/core.xml"));
    const ZipEntryInfo* stylesEntry = zip.find(QStringLiteral("word/styles.xml"));
    const ZipEntryInfo* numberingEntry = zip.find(QStringLiteral("word/numbering.xml"));
    const ZipEntryInfo* mediaEntry = zip.find(QStringLiteral("word/media/image1.png"));
    QVERIFY(documentEntry != nullptr && relsEntry != nullptr && coreEntry != nullptr);
    QVERIFY(stylesEntry != nullptr && numberingEntry != nullptr && mediaEntry != nullptr);

    const QString coreXml = QString::fromUtf8(coreEntry->data);
    QVERIFY(coreXml.contains(QStringLiteral("Word 测试 &lt;标题&gt; &amp; &quot;引号&quot;")));

    const QString documentXml = QString::fromUtf8(documentEntry->data);
    QVERIFY(documentXml.contains(QStringLiteral("中文标题 H1")));
    QVERIFY(documentXml.contains(QStringLiteral("二级标题")));
    QVERIFY(documentXml.contains(QStringLiteral("w:val=\"Heading1\"")));
    QVERIFY(documentXml.contains(QStringLiteral("w:val=\"Heading2\"")));
    QVERIFY(documentXml.contains(QStringLiteral("粗体")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:b/>")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:i/>")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:strike/>")));
    QVERIFY(documentXml.contains(QStringLiteral("Consolas")));
    QVERIFY(documentXml.contains(QStringLiteral("w:fill=\"F6F8FA\"")));
    QVERIFY(documentXml.contains(QStringLiteral("w:numId")));
    QVERIFY(documentXml.contains(QStringLiteral("w:val=\"Quote\"")));
    QVERIFY(documentXml.contains(QStringLiteral("引用块内容")));
    QVERIFY(documentXml.contains(QStringLiteral("&lt;xml&gt; &amp; 特殊")));
    QVERIFY(documentXml.contains(QStringLiteral("第一行")));
    QVERIFY(documentXml.contains(QStringLiteral("第二行")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:br/>")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:tbl>")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:tblHeader/>")));
    QVERIFY(documentXml.contains(QStringLiteral("w:fill=\"F2F4F7\"")));
    QVERIFY(documentXml.contains(QStringLiteral("☑")));
    QVERIFY(documentXml.contains(QStringLiteral("☐")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:drawing>")));
    QVERIFY(documentXml.contains(QStringLiteral("<wp:extent cx=\"")));
    QVERIFY(documentXml.contains(QStringLiteral("<w:hyperlink r:id=\"")));

    QCOMPARE(mediaEntry->data, pngBytes);

    const QString relsXml = QString::fromUtf8(relsEntry->data);
    QVERIFY(relsXml.contains(QStringLiteral("Target=\"media/image1.png\"")));
    QVERIFY(relsXml.contains(QStringLiteral("relationships/image")));
    QVERIFY(relsXml.contains(QStringLiteral("Target=\"https://example.com/page?a=1&amp;b=2\"")));
    QVERIFY(relsXml.contains(QStringLiteral("TargetMode=\"External\"")));
    static const QRegularExpression embedRe(QStringLiteral("r:embed=\"([^\"]+)\""));
    const QRegularExpressionMatch embedMatch = embedRe.match(documentXml);
    QVERIFY(embedMatch.hasMatch());
    QVERIFY(relsXml.contains(QStringLiteral("Id=\"%1\"").arg(embedMatch.captured(1))));

    const QString stylesXml = QString::fromUtf8(stylesEntry->data);
    QVERIFY(stylesXml.contains(QStringLiteral("w:styleId=\"Heading1\"")));
    QVERIFY(stylesXml.contains(QStringLiteral("w:styleId=\"CodeBlock\"")));
    QVERIFY(stylesXml.contains(QStringLiteral("w:styleId=\"Quote\"")));
    QVERIFY(stylesXml.contains(QStringLiteral("w:styleId=\"TableText\"")));

    const QString numberingXml = QString::fromUtf8(numberingEntry->data);
    QVERIFY(numberingXml.contains(QStringLiteral("w:numFmt w:val=\"bullet\"")));
    QVERIFY(numberingXml.contains(QStringLiteral("w:numFmt w:val=\"decimal\"")));
    QVERIFY(numberingXml.contains(QStringLiteral("w:lvlText w:val=\"%1.\"")));
    QVERIFY(!numberingXml.contains(QStringLiteral("w:lvlText w:val=\"720.\"")));
}

void TestExport::exportDocxRejectsInvalidInputs()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString outsideImage = dir.filePath(QStringLiteral("outside.png"));
    QVERIFY(saveTestPng(outsideImage, QColor(Qt::blue)));
    const QByteArray outsideBytes = readAllBytes(outsideImage);

    const QString largeImage = QDir(docsDir).filePath(QStringLiteral("large.png"));
    {
        QFile largeFile(largeImage);
        QVERIFY(largeFile.open(QIODevice::WriteOnly));
        QVERIFY(largeFile.resize(20 * 1024 * 1024 + 1));
        largeFile.close();
    }

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(docsDir + QStringLiteral("/"));
    ctx.title = QStringLiteral("错误路径测试");

    // 空 Markdown 与纯空白 Markdown 应失败且不生成文件
    const QString emptyOut = dir.filePath(QStringLiteral("empty.docx"));
    QString error;
    QVERIFY(!exportDocx(QString(), ctx, emptyOut, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(emptyOut));

    error.clear();
    QVERIFY(!exportDocx(QStringLiteral("   \n\t  "), ctx, emptyOut, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(emptyOut));

    // 不可写/非法输出路径
    const QString markdown = QStringLiteral("# 标题\n\n正文\n");
    error.clear();
    QVERIFY(!exportDocx(markdown, ctx, QString(), &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!exportDocx(markdown, ctx, QStringLiteral("   "), &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    const QString missingDirOut = dir.filePath(QStringLiteral("no_such_dir/out.docx"));
    QVERIFY(!exportDocx(markdown, ctx, missingDirOut, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(missingDirOut));
    error.clear();
    QVERIFY(!exportDocx(markdown, ctx, dir.path(), &error));
    QVERIFY(!error.isEmpty());

    // 超限图片（>20MB）返回失败与中文错误
    const QString oversizedOut = dir.filePath(QStringLiteral("oversized.docx"));
    error.clear();
    QVERIFY(!exportDocx(QStringLiteral("![大图](large.png)\n\n正文\n"), ctx, oversizedOut, &error));
    QVERIFY(error.contains(QStringLiteral("20MB")));
    QVERIFY(!QFileInfo::exists(oversizedOut));

    // 目录穿越与缺失图片不读取外部文件，导出仍成功
    const QString traversalMarkdown = QStringLiteral(
        "![外部图片](../outside.png)\n\n"
        "![缺失图片](missing.png)\n\n"
        "正文段落\n");
    const QString traversalOut = dir.filePath(QStringLiteral("traversal.docx"));
    error.clear();
    QVERIFY2(exportDocx(traversalMarkdown, ctx, traversalOut, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const ZipArchiveInfo zip = parseZip(readAllBytes(traversalOut));
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));
    for (const ZipEntryInfo& entry : zip.entries) {
        QVERIFY2(!entry.name.startsWith(QStringLiteral("word/media/")),
                 qPrintable(QStringLiteral("不应嵌入图片：") + entry.name));
        QVERIFY(!entry.data.contains(outsideBytes));
    }
    const ZipEntryInfo* documentEntry = zip.find(QStringLiteral("word/document.xml"));
    QVERIFY(documentEntry != nullptr);
    QVERIFY(QString::fromUtf8(documentEntry->data).contains(QStringLiteral("正文段落")));
}

void TestExport::exportEpubCreatesValidPackage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString imagePath = dir.filePath(QStringLiteral("images/local.png"));
    QVERIFY(saveTestPng(imagePath, QColor(Qt::red)));
    const QByteArray pngBytes = readAllBytes(imagePath);
    QVERIFY(!pngBytes.isEmpty());

    const QByteArray dataPng = makePngBytes(4, 4, QColor(Qt::green));
    QVERIFY(!dataPng.isEmpty());
    const QString dataUri = QStringLiteral("data:image/png;base64,")
                            + QString::fromLatin1(dataPng.toBase64());

    const QString markdown = QStringLiteral(
                                 "# 第一章 启程\n\n"
                                 "第一章正文，含 **粗体**、*斜体*、~~删除线~~、`行内代码` 与 "
                                 "[链接](https://example.com/doc?x=1&y=2)。\n\n"
                                 "![本地图片](images/local.png)\n\n"
                                 "![内嵌图片](%1)\n\n"
                                 "![远程图片](https://example.com/remote.png)\n\n"
                                 "## 小节一\n\n"
                                 "- 无序项\n"
                                 "- [x] 完成任务\n"
                                 "- [ ] 待办任务\n\n"
                                 "> 引用文字\n\n"
                                 "```python\n"
                                 "print('<tag> & ok')\n"
                                 "```\n\n"
                                 "| 名称 | 数值 |\n"
                                 "| --- | --- |\n"
                                 "| 甲 | 1 |\n\n"
                                 "---\n\n"
                                 "# 第二章 终章\n\n"
                                 "第二章正文，结束。\n")
                                 .arg(dataUri);

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral(
        "@import url(\"https://evil.example/evil.css\");\n"
        "/* 注释 */\n"
        "body { color: #123456; background-image: url(https://evil.example/bg.png); }\n"
        "p { font-size: 12pt; }\n");
    ctx.title = QStringLiteral("EPUB <测试> & 书名");

    const QString outPath = dir.filePath(QStringLiteral("out.epub"));
    QString error = QStringLiteral("旧错误");
    QVERIFY2(exportEpub(markdown, ctx, outPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());

    const QByteArray bytes = readAllBytes(outPath);
    QVERIFY(bytes.startsWith(QByteArrayLiteral("PK\x03\x04")));
    const ZipArchiveInfo zip = parseZip(bytes);
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));
    QVERIFY(!zip.entries.isEmpty());

    // mimetype 必须第一项、Store、无额外字段、无数据描述符
    const ZipEntryInfo& mime = zip.entries.first();
    QCOMPARE(mime.name, QStringLiteral("mimetype"));
    QCOMPARE(mime.localOffset, quint32(0));
    QCOMPARE(mime.method, quint16(0));
    QCOMPARE(mime.localExtraLen, quint16(0));
    QVERIFY((mime.flags & 0x0008u) == 0);
    QCOMPARE(mime.data, QByteArrayLiteral("application/epub+zip"));

    const QStringList required = {
        QStringLiteral("META-INF/container.xml"),     QStringLiteral("OEBPS/content.opf"),
        QStringLiteral("OEBPS/nav.xhtml"),            QStringLiteral("OEBPS/styles/style.css"),
        QStringLiteral("OEBPS/Text/cover.xhtml"),     QStringLiteral("OEBPS/Text/chapter1.xhtml"),
        QStringLiteral("OEBPS/Text/chapter2.xhtml"),
    };
    for (const QString& name : required) {
        QVERIFY2(zip.find(name) != nullptr, qPrintable(QStringLiteral("缺少条目：") + name));
    }

    int chapterCount = 0;
    int mediaCount = 0;
    bool hasLocalPng = false;
    bool hasDataPng = false;
    for (const ZipEntryInfo& entry : zip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/Text/chapter"))
            && entry.name.endsWith(QStringLiteral(".xhtml"))) {
            ++chapterCount;
        }
        if (entry.name.startsWith(QStringLiteral("OEBPS/media/"))) {
            ++mediaCount;
            if (entry.data == pngBytes) {
                hasLocalPng = true;
            }
            if (entry.data == dataPng) {
                hasDataPng = true;
            }
        }
    }
    QCOMPARE(chapterCount, 2);
    QCOMPARE(mediaCount, 2);
    QVERIFY(hasLocalPng);
    QVERIFY(hasDataPng);

    QString badEntry;
    QString xmlDetail;
    QVERIFY2(allMarkupWellFormed(zip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));

    const ZipEntryInfo* container = zip.find(QStringLiteral("META-INF/container.xml"));
    const ZipEntryInfo* opf = zip.find(QStringLiteral("OEBPS/content.opf"));
    const ZipEntryInfo* nav = zip.find(QStringLiteral("OEBPS/nav.xhtml"));
    const ZipEntryInfo* css = zip.find(QStringLiteral("OEBPS/styles/style.css"));
    const ZipEntryInfo* cover = zip.find(QStringLiteral("OEBPS/Text/cover.xhtml"));
    const ZipEntryInfo* chapter1 = zip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    const ZipEntryInfo* chapter2 = zip.find(QStringLiteral("OEBPS/Text/chapter2.xhtml"));
    QVERIFY(container && opf && nav && css && cover && chapter1 && chapter2);

    const QString containerXml = QString::fromUtf8(container->data);
    QVERIFY(containerXml.contains(QStringLiteral("full-path=\"OEBPS/content.opf\"")));
    QVERIFY(containerXml.contains(QStringLiteral("application/oebps-package+xml")));

    const QString opfXml = QString::fromUtf8(opf->data);
    QVERIFY(opfXml.contains(QStringLiteral("EPUB &lt;测试&gt; &amp; 书名")));
    QVERIFY(opfXml.contains(QStringLiteral("<dc:language>zh-CN</dc:language>")));
    QVERIFY(opfXml.contains(QStringLiteral("properties=\"nav\"")));
    QVERIFY(opfXml.contains(QStringLiteral("properties=\"cover-image\"")));
    QVERIFY(opfXml.contains(QStringLiteral("idref=\"cover\"")));
    QVERIFY(opfXml.contains(QStringLiteral("idref=\"chap1\"")));
    QVERIFY(opfXml.contains(QStringLiteral("idref=\"chap2\"")));
    QVERIFY(opfXml.contains(QStringLiteral("dcterms:modified")));

    const QString navXml = QString::fromUtf8(nav->data);
    QVERIFY(navXml.contains(QStringLiteral("Text/cover.xhtml")));
    QVERIFY(navXml.contains(QStringLiteral("Text/chapter1.xhtml")));
    QVERIFY(navXml.contains(QStringLiteral("第一章 启程")));
    QVERIFY(navXml.contains(QStringLiteral("第二章 终章")));

    const QString coverXml = QString::fromUtf8(cover->data);
    QVERIFY(coverXml.contains(QStringLiteral("EPUB &lt;测试&gt; &amp; 书名")));
    QVERIFY(coverXml.contains(QStringLiteral("../media/image1.png")));

    const QString chapter1Xml = QString::fromUtf8(chapter1->data);
    QVERIFY(chapter1Xml.contains(QStringLiteral("第一章正文")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<h1>第一章 启程</h1>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<h2>小节一</h2>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<strong>粗体</strong>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<em>斜体</em>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<s>删除线</s>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<code>行内代码</code>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<a href=\"https://example.com/doc?x=1&amp;y=2\">")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<table>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<blockquote>")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("引用文字")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("<pre><code class=\"language-python\">")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("&lt;tag&gt; &amp; ok")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("class=\"task-list\"")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("class=\"task-list-item\"")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("☑")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("☐")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("src=\"../media/image1.png\"")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("src=\"../media/image2.png\"")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("src=\"https://example.com/remote.png\"")));
    QVERIFY(chapter1Xml.contains(QStringLiteral("class=\"remote-image\"")));

    const QString chapter2Xml = QString::fromUtf8(chapter2->data);
    QVERIFY(chapter2Xml.contains(QStringLiteral("第二章正文")));
    QVERIFY(!chapter2Xml.contains(QStringLiteral("第一章正文")));

    const QString cssText = QString::fromUtf8(css->data);
    QVERIFY(cssText.contains(QStringLiteral("#123456")));
    QVERIFY(!cssText.contains(QStringLiteral("@import")));
    QVERIFY(!cssText.contains(QStringLiteral("evil.example")));
    QVERIFY(!cssText.contains(QStringLiteral("https://")));
    QVERIFY(cssText.contains(QStringLiteral("table")));

    // 相同输入产生完全相同的 EPUB 字节（确定性）
    const QString outPath2 = dir.filePath(QStringLiteral("out2.epub"));
    QString error2;
    QVERIFY2(exportEpub(markdown, ctx, outPath2, &error2), qPrintable(error2));
    QCOMPARE(readAllBytes(outPath2), bytes);
}

void TestExport::exportEpubSplitsChaptersAndHandlesErrors()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.title = QStringLiteral("无标题文档");

    // 无标题文档：单章，使用默认样式表与纯标题封面
    const QString noHeadingOut = dir.filePath(QStringLiteral("no_heading.epub"));
    QString error;
    QVERIFY2(exportEpub(QStringLiteral("只有一段正文。\n\n第二段。\n"), ctx, noHeadingOut, &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo zip = parseZip(readAllBytes(noHeadingOut));
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));
    int chapterCount = 0;
    for (const ZipEntryInfo& entry : zip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/Text/chapter"))
            && entry.name.endsWith(QStringLiteral(".xhtml"))) {
            ++chapterCount;
        }
    }
    QCOMPARE(chapterCount, 1);
    const ZipEntryInfo* nav = zip.find(QStringLiteral("OEBPS/nav.xhtml"));
    const ZipEntryInfo* cover = zip.find(QStringLiteral("OEBPS/Text/cover.xhtml"));
    const ZipEntryInfo* css = zip.find(QStringLiteral("OEBPS/styles/style.css"));
    const ZipEntryInfo* opf = zip.find(QStringLiteral("OEBPS/content.opf"));
    QVERIFY(nav && cover && css && opf);
    QVERIFY(QString::fromUtf8(nav->data).contains(QStringLiteral("无标题文档")));
    QVERIFY(QString::fromUtf8(cover->data).contains(QStringLiteral("无标题文档")));
    QVERIFY(!QString::fromUtf8(cover->data).contains(QStringLiteral("<img")));
    QVERIFY(!QString::fromUtf8(opf->data).contains(QStringLiteral("cover-image")));
    const QString defaultCss = QString::fromUtf8(css->data);
    QVERIFY(defaultCss.contains(QStringLiteral("font-family")));
    QVERIFY(defaultCss.contains(QStringLiteral("table")));

    // 仅有 h2 时按最高级标题 h2 拆分
    ctx.title.clear();
    const QString h2Out = dir.filePath(QStringLiteral("h2.epub"));
    error.clear();
    QVERIFY2(exportEpub(QStringLiteral("## 第一节\n\n内容甲\n\n## 第二节\n\n内容乙\n"), ctx, h2Out,
                        &error),
             qPrintable(error));
    zip = parseZip(readAllBytes(h2Out));
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));
    chapterCount = 0;
    for (const ZipEntryInfo& entry : zip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/Text/chapter"))
            && entry.name.endsWith(QStringLiteral(".xhtml"))) {
            ++chapterCount;
        }
    }
    QCOMPARE(chapterCount, 2);
    const ZipEntryInfo* h2Chapter1 = zip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    const ZipEntryInfo* h2Chapter2 = zip.find(QStringLiteral("OEBPS/Text/chapter2.xhtml"));
    const ZipEntryInfo* h2Nav = zip.find(QStringLiteral("OEBPS/nav.xhtml"));
    const ZipEntryInfo* h2Opf = zip.find(QStringLiteral("OEBPS/content.opf"));
    QVERIFY(h2Chapter1 && h2Chapter2 && h2Nav && h2Opf);
    QVERIFY(QString::fromUtf8(h2Chapter1->data).contains(QStringLiteral("内容甲")));
    QVERIFY(QString::fromUtf8(h2Chapter2->data).contains(QStringLiteral("内容乙")));
    QVERIFY(!QString::fromUtf8(h2Chapter2->data).contains(QStringLiteral("内容甲")));
    QVERIFY(QString::fromUtf8(h2Nav->data).contains(QStringLiteral("第一节")));
    QVERIFY(QString::fromUtf8(h2Nav->data).contains(QStringLiteral("第二节")));
    QVERIFY(QString::fromUtf8(h2Opf->data).contains(QStringLiteral("<dc:title>第一节</dc:title>")));

    // 标题前存在正文时生成「前言」章节
    ctx.title = QStringLiteral("带前言");
    const QString prefaceOut = dir.filePath(QStringLiteral("preface.epub"));
    error.clear();
    QVERIFY2(exportEpub(QStringLiteral("前言段落。\n\n# 第一章\n\n正文一。\n"), ctx, prefaceOut,
                        &error),
             qPrintable(error));
    zip = parseZip(readAllBytes(prefaceOut));
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));
    chapterCount = 0;
    for (const ZipEntryInfo& entry : zip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/Text/chapter"))
            && entry.name.endsWith(QStringLiteral(".xhtml"))) {
            ++chapterCount;
        }
    }
    QCOMPARE(chapterCount, 2);
    const ZipEntryInfo* prefaceChapter1 = zip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    const ZipEntryInfo* prefaceChapter2 = zip.find(QStringLiteral("OEBPS/Text/chapter2.xhtml"));
    const ZipEntryInfo* prefaceNav = zip.find(QStringLiteral("OEBPS/nav.xhtml"));
    QVERIFY(prefaceChapter1 && prefaceChapter2 && prefaceNav);
    QVERIFY(QString::fromUtf8(prefaceChapter1->data).contains(QStringLiteral("前言段落")));
    QVERIFY(QString::fromUtf8(prefaceChapter2->data).contains(QStringLiteral("正文一")));
    QVERIFY(QString::fromUtf8(prefaceNav->data).contains(QStringLiteral("前言")));
    QVERIFY(QString::fromUtf8(prefaceNav->data).contains(QStringLiteral("第一章")));

    // 错误路径：空 Markdown
    const QString emptyOut = dir.filePath(QStringLiteral("empty.epub"));
    error.clear();
    QVERIFY(!exportEpub(QString(), ctx, emptyOut, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(emptyOut));
    error.clear();
    QVERIFY(!exportEpub(QStringLiteral("  \n\t"), ctx, emptyOut, &error));
    QVERIFY(!error.isEmpty());

    // 错误路径：非法输出路径
    const QString validMarkdown = QStringLiteral("# 标题\n\n正文\n");
    error.clear();
    QVERIFY(!exportEpub(validMarkdown, ctx, QString(), &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!exportEpub(validMarkdown, ctx, dir.filePath(QStringLiteral("no_such/out.epub")), &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!exportEpub(validMarkdown, ctx, dir.path(), &error));
    QVERIFY(!error.isEmpty());

    // 错误路径：超限图片
    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString largeImage = QDir(docsDir).filePath(QStringLiteral("large.png"));
    {
        QFile largeFile(largeImage);
        QVERIFY(largeFile.open(QIODevice::WriteOnly));
        QVERIFY(largeFile.resize(20 * 1024 * 1024 + 1));
        largeFile.close();
    }
    ExportContext docsCtx;
    docsCtx.baseUrl = QUrl::fromLocalFile(docsDir + QStringLiteral("/"));
    docsCtx.title = QStringLiteral("超限图片测试");
    const QString oversizedOut = dir.filePath(QStringLiteral("oversized.epub"));
    error.clear();
    QVERIFY(!exportEpub(QStringLiteral("![大图](large.png)\n\n正文\n"), docsCtx, oversizedOut, &error));
    QVERIFY(error.contains(QStringLiteral("20MB")));
    QVERIFY(!QFileInfo::exists(oversizedOut));

    // 目录穿越与缺失图片不读取外部文件，不产生媒体条目
    const QString outsideImage = dir.filePath(QStringLiteral("outside.png"));
    QVERIFY(saveTestPng(outsideImage, QColor(Qt::blue)));
    const QByteArray outsideBytes = readAllBytes(outsideImage);
    const QString traversalOut = dir.filePath(QStringLiteral("traversal.epub"));
    error.clear();
    QVERIFY2(exportEpub(
                 QStringLiteral("![外部图片](../outside.png)\n\n![缺失图片](missing.png)\n\n正文段落\n"),
                 docsCtx, traversalOut, &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    zip = parseZip(readAllBytes(traversalOut));
    QVERIFY2(zip.error.isEmpty(), qPrintable(zip.error));
    for (const ZipEntryInfo& entry : zip.entries) {
        QVERIFY2(!entry.name.startsWith(QStringLiteral("OEBPS/media/")),
                 qPrintable(QStringLiteral("不应嵌入图片：") + entry.name));
        QVERIFY(!entry.data.contains(outsideBytes));
    }
    const ZipEntryInfo* traversalChapter = zip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    QVERIFY(traversalChapter != nullptr);
    const QString traversalChapterXml = QString::fromUtf8(traversalChapter->data);
    QVERIFY(traversalChapterXml.contains(QStringLiteral("正文段落")));
    QVERIFY(!traversalChapterXml.contains(QStringLiteral("outside.png")));
    QVERIFY(!traversalChapterXml.contains(QStringLiteral("missing.png")));
}

void TestExport::exportMathWithThemeAllFormats()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const Theme theme = makeThemeById(QStringLiteral("gongwen"));
    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = theme.previewCss(11);
    ctx.title = QStringLiteral("数学公式导出");
    ctx.theme = &theme;
    ctx.themeFontPt = 11;

    const QString markdown = QStringLiteral(
        "# 数学公式示例\n\n"
        "## 公式目标\n\n"
        "行内公式 $a^2 + b^2 = c^2$ 与中文 $\\text{中文公式}$。\n\n"
        "$$\n\\sum_{i=1}^{n} i = \\frac{n(n+1)}{2}\n$$\n\n"
        "$$\n\\begin{bmatrix} a_{11} & a_{12} \\\\ a_{21} & a_{22} \\end{bmatrix}\n$$\n\n"
        "坏公式 $\\newcommand{\\bad}{\\bad}\\bad$ 应降级保留原文。\n");

    // HTML：4 条合法公式转为可解码 PNG data URI，坏公式保留原始样式文字；主题结构/缩进 CSS 生效
    const QString htmlPath = dir.filePath(QStringLiteral("math.html"));
    QString error;
    QVERIFY2(exportHtml(markdown, ctx, htmlPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QString html = QString::fromUtf8(readAllBytes(htmlPath));
    maybeSaveExportSample(htmlPath, QStringLiteral("math_gongwen.html"));
    QVERIFY(html.contains(QStringLiteral("一、公式目标")));
    QVERIFY(html.contains(QStringLiteral("text-indent: 2em")));
    QVERIFY(html.contains(QStringLiteral("text-align: justify")));
    QVERIFY(html.contains(QStringLiteral("坏公式")));
    QVERIFY(html.contains(QStringLiteral("应降级保留原文")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-math://")));
    QVERIFY(html.contains(QStringLiteral("class=\"math-inline\"")));
    const QVector<QByteArray> htmlPngs = extractHtmlPngDataUris(html);
    QCOMPARE(htmlPngs.size(), 4);
    QCOMPARE(countOccurrences(html, QStringLiteral("alt=\"数学公式\"")), 4);
    for (const QByteArray& png : htmlPngs) {
        QSize size;
        QVERIFY2(decodePng(png, &size), "HTML data URI 中的 PNG 无法解码");
        QVERIFY(size.width() > 4 && size.height() > 4);
    }

    // PDF：有效文件且包含数学图片与主题结构（资源注册 qingmo-math:// 后可正常输出）
    const QString pdfPath = dir.filePath(QStringLiteral("math.pdf"));
    error.clear();
    QVERIFY2(exportPdf(markdown, ctx, pdfPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QByteArray pdfBytes = readAllBytes(pdfPath);
    QVERIFY(pdfBytes.startsWith("%PDF-"));
    QVERIFY2(pdfBytes.size() > 1500,
             qPrintable(QStringLiteral("PDF 大小过小：%1").arg(pdfBytes.size())));
    maybeSaveExportSample(pdfPath, QStringLiteral("math_gongwen.pdf"));

    // DOCX：数学图片写入 word/media，XML well-formed，主题自动编号在 document.xml 生效
    const QString docxPath = dir.filePath(QStringLiteral("math.docx"));
    error.clear();
    QVERIFY2(exportDocx(markdown, ctx, docxPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo docxZip = parseZip(readAllBytes(docxPath));
    QVERIFY2(docxZip.error.isEmpty(), qPrintable(docxZip.error));
    maybeSaveExportSample(docxPath, QStringLiteral("math_gongwen.docx"));
    QString badEntry;
    QString xmlDetail;
    QVERIFY2(allMarkupWellFormed(docxZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("DOCX XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QCOMPARE(countZipEntriesWithPrefix(docxZip, QStringLiteral("word/media/")), 4);
    for (const ZipEntryInfo& entry : docxZip.entries) {
        if (entry.name.startsWith(QStringLiteral("word/media/"))) {
            QVERIFY2(decodePng(entry.data), qPrintable(entry.name));
        }
    }
    const ZipEntryInfo* docxDocument = docxZip.find(QStringLiteral("word/document.xml"));
    const ZipEntryInfo* docxRels = docxZip.find(QStringLiteral("word/_rels/document.xml.rels"));
    QVERIFY(docxDocument != nullptr && docxRels != nullptr);
    const QString docxXml = QString::fromUtf8(docxDocument->data);
    QVERIFY(docxXml.contains(QStringLiteral("一、公式目标")));
    QVERIFY(docxXml.contains(QStringLiteral("坏公式")));
    QVERIFY(docxXml.contains(QStringLiteral("应降级保留原文")));
    QVERIFY(docxXml.contains(QStringLiteral("newcommand")));
    QCOMPARE(countOccurrences(docxXml, QStringLiteral("<w:drawing>")), 4);
    const QString docxRelsXml = QString::fromUtf8(docxRels->data);
    QCOMPARE(countOccurrences(docxRelsXml, QStringLiteral("relationships/image")), 4);

    // EPUB：数学图片写入 OEBPS/media，章节引用相对路径，XML well-formed，主题结构/CSS 生效
    const QString epubPath = dir.filePath(QStringLiteral("math.epub"));
    error.clear();
    QVERIFY2(exportEpub(markdown, ctx, epubPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo epubZip = parseZip(readAllBytes(epubPath));
    QVERIFY2(epubZip.error.isEmpty(), qPrintable(epubZip.error));
    maybeSaveExportSample(epubPath, QStringLiteral("math_gongwen.epub"));
    QVERIFY2(allMarkupWellFormed(epubZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("EPUB XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QCOMPARE(countZipEntriesWithPrefix(epubZip, QStringLiteral("OEBPS/media/")), 4);
    for (const ZipEntryInfo& entry : epubZip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/media/"))) {
            QVERIFY2(decodePng(entry.data), qPrintable(entry.name));
        }
    }
    const ZipEntryInfo* epubChapter = epubZip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    const ZipEntryInfo* epubCss = epubZip.find(QStringLiteral("OEBPS/styles/style.css"));
    QVERIFY(epubChapter != nullptr && epubCss != nullptr);
    const QString epubChapterXml = QString::fromUtf8(epubChapter->data);
    QVERIFY(epubChapterXml.contains(QStringLiteral("一、公式目标")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("坏公式")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("应降级保留原文")));
    QVERIFY(!epubChapterXml.contains(QStringLiteral("data:image/png")));
    QVERIFY2(countOccurrences(epubChapterXml, QStringLiteral("src=\"../media/")) >= 4,
             "EPUB 章节应引用 4 张数学公式图片");
    const QString epubCssText = QString::fromUtf8(epubCss->data);
    QVERIFY(epubCssText.contains(QStringLiteral("text-indent: 2em")));
    QVERIFY(epubCssText.contains(QStringLiteral("text-align: justify")));
}

void TestExport::exportThemeStructureReuseHtml()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString markdown = QStringLiteral(
        "# 主标题\n\n"
        "## 工作目标\n\n"
        "### 小节\n\n"
        "#### 细项\n\n"
        "##### 条目\n\n"
        "正文段落，包含 **加粗** 与 [链接](https://example.com)。\n\n"
        "> 引用内容\n\n"
        "```cpp\n"
        "int answer = 42;\n"
        "```\n\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| 甲 | 乙 |\n\n"
        "- [x] 已完成\n"
        "- [ ] 待办\n\n"
        "---\n");
    const QStringList themeIds = {
        QStringLiteral("simple"), QStringLiteral("gongwen"),
        QStringLiteral("lapis"), QStringLiteral("purple")
    };
    const QString expectedBaseHtml = renderMarkdownToHtml(markdown);
    for (const QString& themeId : themeIds) {
        const Theme theme = makeThemeById(themeId);
        ExportContext ctx;
        ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
        ctx.css = theme.previewCss(11);
        ctx.title = themeId;
        ctx.theme = &theme;
        ctx.themeFontPt = 11;

        const QString outPath = dir.filePath(themeId + QStringLiteral(".html"));
        QString error;
        QVERIFY2(exportHtml(markdown, ctx, outPath, &error), qPrintable(error));
        maybeSaveExportSample(outPath, QStringLiteral("theme_%1.html").arg(themeId));
        const QString html = QString::fromUtf8(readAllBytes(outPath));
        const QString expected = applyThemeHtmlStructure(expectedBaseHtml, theme, 11);
        QVERIFY2(html.contains(expected),
                 qPrintable(QStringLiteral("主题 %1 未复用 applyThemeHtmlStructure").arg(themeId)));
        QVERIFY2(html.contains(QStringLiteral("<table width=\"100%\">")),
                 qPrintable(QStringLiteral("主题 %1 未输出全宽表格").arg(themeId)));
        QVERIFY(html.contains(QStringLiteral(
                    "<pre style=\"margin:0px; padding:0px; border:none; background-color:")));
        QVERIFY(html.contains(QStringLiteral("language-cpp")));
        if (!themeExportCss(theme).isEmpty()) {
            QVERIFY2(html.contains(themeExportCss(theme)),
                     qPrintable(QStringLiteral("主题 %1 缺少导出补充 CSS").arg(themeId)));
        }

        if (themeId == QLatin1String("gongwen")) {
            QVERIFY(html.contains(QStringLiteral("<h2>一、工作目标</h2>")));
            QVERIFY(html.contains(QStringLiteral("<h3>（一）小节</h3>")));
            QVERIFY(html.contains(QStringLiteral("<h4>1.细项</h4>")));
            QVERIFY(html.contains(QStringLiteral("<h5>（1）条目</h5>")));
            QVERIFY(html.contains(QStringLiteral("background-color:#d40000")));
            QVERIFY(html.contains(QStringLiteral("border:1px solid #d9d6d0;")));
            QVERIFY(html.contains(QStringLiteral("background-color:#c9c5bd")));
            QVERIFY(html.contains(QStringLiteral("color:#b50000")));
            QVERIFY(html.contains(QStringLiteral("p { text-indent: 2em; }")));
            QVERIFY(html.contains(QStringLiteral("p { text-align: justify; }")));
            QVERIFY(!html.contains(QStringLiteral("<blockquote>")));
        } else if (themeId == QLatin1String("lapis")) {
            QVERIFY(html.contains(QStringLiteral(
                "<h2><span style=\"background-color:#4870ac; color:#ffffff;\">"
                "&#160;&#160;工作目标&#160;&#160;</span></h2>")));
            QVERIFY(html.contains(QStringLiteral("border-radius:10px;")));
            QVERIFY(html.contains(QStringLiteral("background-color:#4870ac")));
            QVERIFY(html.contains(QStringLiteral("p { text-align: justify; }")));
            QVERIFY(!html.contains(QStringLiteral("<h2>一、工作目标")));
            QVERIFY(!html.contains(QStringLiteral("<blockquote>")));
        } else if (themeId == QLatin1String("purple")) {
            QVERIFY(html.contains(QStringLiteral("<table align=\"center\" width=\"88\"")));
            QVERIFY(html.contains(QStringLiteral("background-color:#8064a9")));
            QVERIFY(html.contains(QStringLiteral("width:10px")));
            QVERIFY(html.contains(QStringLiteral("border:1px solid #e7e7e7;")));
            QVERIFY(html.contains(QStringLiteral("border-radius:5px;")));
            QVERIFY(html.contains(QStringLiteral("background-color:#e3dff0")));
            QVERIFY(!html.contains(QStringLiteral("<h2>一、工作目标")));
            QVERIFY(!html.contains(QStringLiteral("<blockquote>")));
        } else {
            QVERIFY(html.contains(QStringLiteral("<blockquote>")));
            QVERIFY(html.contains(QStringLiteral("<h2>工作目标</h2>")));
            QVERIFY(!html.contains(QStringLiteral("<h2>一、工作目标")));
            QVERIFY(!html.contains(QStringLiteral("background-color:#4870ac")));
            QVERIFY(!html.contains(QStringLiteral("<table align=\"center\" width=\"88\"")));
        }
    }
}

void TestExport::exportThemeStructureDocxEpub()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const Theme theme = makeThemeById(QStringLiteral("gongwen"));
    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.title = QStringLiteral("主题结构与数学");
    ctx.theme = &theme;
    ctx.themeFontPt = 11;

    const QString markdown = QStringLiteral(
        "# 第一章 总则\n\n"
        "## 工作目标\n\n"
        "### 小节\n\n"
        "正文段落，包含行内公式 $a^2 + b^2 = c^2$。\n\n"
        "$$\n\\frac{1}{2} + \\frac{1}{3} = \\frac{5}{6}\n$$\n\n"
        "> 引用内容\n\n"
        "```cpp\n"
        "int answer = 42;\n"
        "```\n\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| 甲 | 乙 |\n");

    // DOCX：公文自动编号/引用与代码块表格化 + 数学图片
    const QString docxPath = dir.filePath(QStringLiteral("theme.docx"));
    QString error;
    QVERIFY2(exportDocx(markdown, ctx, docxPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo docxZip = parseZip(readAllBytes(docxPath));
    QVERIFY2(docxZip.error.isEmpty(), qPrintable(docxZip.error));
    maybeSaveExportSample(docxPath, QStringLiteral("theme_gongwen.docx"));
    QString badEntry;
    QString xmlDetail;
    QVERIFY2(allMarkupWellFormed(docxZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("DOCX XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QCOMPARE(countZipEntriesWithPrefix(docxZip, QStringLiteral("word/media/")), 2);
    for (const ZipEntryInfo& entry : docxZip.entries) {
        if (entry.name.startsWith(QStringLiteral("word/media/"))) {
            QVERIFY2(decodePng(entry.data), qPrintable(entry.name));
        }
    }
    const ZipEntryInfo* docxDocument = docxZip.find(QStringLiteral("word/document.xml"));
    QVERIFY(docxDocument != nullptr);
    const QString docxXml = QString::fromUtf8(docxDocument->data);
    QVERIFY(docxXml.contains(QStringLiteral("一、工作目标")));
    QVERIFY(docxXml.contains(QStringLiteral("（一）小节")));
    QVERIFY(docxXml.contains(QStringLiteral("引用内容")));
    QVERIFY(docxXml.contains(QStringLiteral("int answer = 42;")));
    QVERIFY(docxXml.contains(QStringLiteral("甲")));
    QVERIFY(docxXml.contains(QStringLiteral("乙")));
    QVERIFY(countOccurrences(docxXml, QStringLiteral("<w:tbl>")) >= 3);
    QVERIFY(countOccurrences(docxXml, QStringLiteral("<w:drawing>")) >= 2);

    // PDF：模板化主题结构 + 数学资源在 A4 PDF 中正常输出
    const QString pdfPath = dir.filePath(QStringLiteral("theme.pdf"));
    error.clear();
    QVERIFY2(exportPdf(markdown, ctx, pdfPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QByteArray themePdfBytes = readAllBytes(pdfPath);
    QVERIFY(themePdfBytes.startsWith("%PDF-"));
    QVERIFY(themePdfBytes.size() > 1200);
    maybeSaveExportSample(pdfPath, QStringLiteral("theme_gongwen.pdf"));

    // EPUB：分章后应用共享主题结构，章节 XHTML 与内嵌数学媒体均可解析
    const QString epubPath = dir.filePath(QStringLiteral("theme.epub"));
    error.clear();
    QVERIFY2(exportEpub(markdown, ctx, epubPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo epubZip = parseZip(readAllBytes(epubPath));
    QVERIFY2(epubZip.error.isEmpty(), qPrintable(epubZip.error));
    maybeSaveExportSample(epubPath, QStringLiteral("theme_gongwen.epub"));
    QVERIFY2(allMarkupWellFormed(epubZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("EPUB XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QCOMPARE(countZipEntriesWithPrefix(epubZip, QStringLiteral("OEBPS/media/")), 2);
    for (const ZipEntryInfo& entry : epubZip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/media/"))) {
            QVERIFY2(decodePng(entry.data), qPrintable(entry.name));
        }
    }
    const ZipEntryInfo* epubChapter = epubZip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    const ZipEntryInfo* epubCss = epubZip.find(QStringLiteral("OEBPS/styles/style.css"));
    QVERIFY(epubChapter != nullptr && epubCss != nullptr);
    const QString epubChapterXml = QString::fromUtf8(epubChapter->data);
    QVERIFY(epubChapterXml.contains(QStringLiteral("一、工作目标")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("（一）小节")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("<table width=\"100%\">")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("language-cpp")));
    QVERIFY(epubChapterXml.contains(QStringLiteral(
        "<pre style=\"margin:0px; padding:0px; border:none; background-color:")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("引用内容")));
    QVERIFY(epubChapterXml.contains(QStringLiteral("int answer = 42;")));
    QVERIFY(countOccurrences(epubChapterXml, QStringLiteral("src=\"../media/")) >= 2);
    QVERIFY(!epubChapterXml.contains(QStringLiteral("data:image/png")));
    QVERIFY(!epubChapterXml.contains(QStringLiteral("<blockquote>")));
    const QString epubCssText = QString::fromUtf8(epubCss->data);
    QVERIFY(epubCssText.contains(QStringLiteral("text-indent: 2em")));
    QVERIFY(epubCssText.contains(QStringLiteral("text-align: justify")));
    QVERIFY(epubCssText.contains(QStringLiteral("font-family")));

    // 未提供 theme 时导出行为保持原样：不自动编号、不包裹主题表格
    ExportContext plainCtx;
    plainCtx.baseUrl = ctx.baseUrl;
    plainCtx.title = ctx.title;
    const QString plainEpubPath = dir.filePath(QStringLiteral("plain.epub"));
    error.clear();
    QVERIFY2(exportEpub(markdown, plainCtx, plainEpubPath, &error), qPrintable(error));
    ZipArchiveInfo plainZip = parseZip(readAllBytes(plainEpubPath));
    QVERIFY2(plainZip.error.isEmpty(), qPrintable(plainZip.error));
    const ZipEntryInfo* plainChapter = plainZip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    QVERIFY(plainChapter != nullptr);
    const QString plainChapterXml = QString::fromUtf8(plainChapter->data);
    QVERIFY(plainChapterXml.contains(QStringLiteral("<h2>工作目标</h2>")));
    QVERIFY(!plainChapterXml.contains(QStringLiteral("一、工作目标")));
    QVERIFY(plainChapterXml.contains(QStringLiteral("<blockquote>")));
}

void TestExport::exportPdfEmbedsLocalAndDataImages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));

    QVERIFY(saveOpaquePng(QDir(docsDir).filePath(QStringLiteral("images/photo.png")), 96, 64,
                          QColor(Qt::red)));
    QVERIFY(saveOpaquePng(QDir(docsDir).filePath(QStringLiteral("images/second.png")), 40, 30,
                          QColor(Qt::blue)));
    QVERIFY(saveOpaquePng(QDir(docsDir).filePath(QStringLiteral("图片 空间.png")), 24, 18,
                          QColor(Qt::darkGreen)));
    const QByteArray dataPng = makeOpaquePngBytes(12, 10, QColor(Qt::magenta));
    QVERIFY(!dataPng.isEmpty());
    const QString dataUri = QStringLiteral("data:image/png;base64,")
                            + QString::fromLatin1(dataPng.toBase64());

    const QString markdown = QStringLiteral(
        "# PDF 图片导出\n\n"
        "![本地图片](images/photo.png)\n\n"
        "![第二张](images/second.png)\n\n"
        "![中文路径](图片%20空间.png)\n\n"
        "![内嵌图片](%1)\n\n"
        "结尾段落。\n")
                                 .arg(dataUri);

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(docsDir + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #222222; }");
    ctx.title = QStringLiteral("PDF 图片导出");

    const QString outPath = dir.filePath(QStringLiteral("images.pdf"));
    QString error;
    QVERIFY2(exportPdf(markdown, ctx, outPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    maybeSaveExportSample(outPath, QStringLiteral("pdf_images.pdf"));

    const QByteArray pdf = readAllBytes(outPath);
    QVERIFY(pdf.startsWith("%PDF-"));
    QVERIFY(pdf.size() > 2000);
    const QVector<QSize> sizes = pdfImageSizes(pdf);
    QVERIFY2(!sizes.isEmpty(), "PDF 中未找到图像对象");
    QVERIFY2(pdfHasImageSize(sizes, 96, 64), "PDF 缺少 96x64 本地图片");
    QVERIFY2(pdfHasImageSize(sizes, 40, 30), "PDF 缺少 40x30 第二张本地图片");
    QVERIFY2(pdfHasImageSize(sizes, 24, 18), "PDF 缺少 percent-encoded 中文路径图片");
    QVERIFY2(pdfHasImageSize(sizes, 12, 10), "PDF 缺少 data URI 图片");
    QVERIFY2(!pdfHasImageSize(sizes, 16, 16), "PDF 仍包含 16x16 破图占位图");
}

void TestExport::exportPdfBlocksUnsafeImages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString outsidePath = dir.filePath(QStringLiteral("outside.png"));
    QVERIFY(saveOpaquePng(outsidePath, 33, 21, QColor(Qt::blue)));
    const QString svgPath = QDir(docsDir).filePath(QStringLiteral("vector.svg"));
    {
        QFile svg(svgPath);
        QVERIFY(svg.open(QIODevice::WriteOnly));
        svg.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"20\" height=\"20\"></svg>");
    }

    const QString markdown = QStringLiteral(
        "# 图片安全边界\n\n"
        "![目录穿越](../outside.png)\n\n"
        "![缺失图片](missing.png)\n\n"
        "![SVG](vector.svg)\n\n"
        "![远程](https://example.com/remote.png)\n\n"
        "![坏数据](data:image/svg+xml;base64,PHN2Zy8+)\n\n"
        "正文段落。\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(docsDir + QStringLiteral("/"));
    ctx.title = QStringLiteral("图片安全边界");

    const QString outPath = dir.filePath(QStringLiteral("unsafe.pdf"));
    QString error;
    QVERIFY2(exportPdf(markdown, ctx, outPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QByteArray pdf = readAllBytes(outPath);
    QVERIFY(pdf.startsWith("%PDF-"));
    const QVector<QSize> sizes = pdfImageSizes(pdf);
    QVERIFY2(!pdfHasImageSize(sizes, 33, 21), "越界图片不应被嵌入 PDF");
    QVERIFY2(!pdfHasImageSize(sizes, 20, 20), "SVG 不应被嵌入 PDF");
}

void TestExport::exportMermaidDocxEpub()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString markdown = QStringLiteral(
        "# 图表导出\n\n"
        "```mermaid\n"
        "flowchart LR\n"
        "    A[开始] --> B{判断}\n"
        "    B -->|是| C[完成]\n"
        "```\n\n"
        "```mermaid\n"
        "sequenceDiagram\n"
        "    participant A as 甲\n"
        "    participant B as 乙\n"
        "    A->>B: 你好\n"
        "    B-->>A: 收到\n"
        "```\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #1F2328; background: #ffffff; }");
    ctx.title = QStringLiteral("图表导出");
    ctx.diagramStyle.background = QColor("#ffffff");
    ctx.diagramStyle.text = QColor("#1F2328");
    ctx.diagramStyle.accent = QColor("#0969DA");
    ctx.diagramStyle.border = QColor("#D0D7DE");
    ctx.diagramStyle.muted = QColor("#6E7781");
    ctx.diagramStyle.fontSizePx = 14;

    // DOCX：两张 Mermaid 图写入 word/media，document.xml 引用图片且不再包含源码。
    const QString docxPath = dir.filePath(QStringLiteral("mermaid.docx"));
    QString error;
    QVERIFY2(exportDocx(markdown, ctx, docxPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    maybeSaveExportSample(docxPath, QStringLiteral("mermaid.docx"));
    ZipArchiveInfo docxZip = parseZip(readAllBytes(docxPath));
    QVERIFY2(docxZip.error.isEmpty(), qPrintable(docxZip.error));
    QString badEntry;
    QString xmlDetail;
    QVERIFY2(allMarkupWellFormed(docxZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("DOCX XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QCOMPARE(countZipEntriesWithPrefix(docxZip, QStringLiteral("word/media/")), 2);
    for (const ZipEntryInfo& entry : docxZip.entries) {
        if (entry.name.startsWith(QStringLiteral("word/media/"))) {
            QSize size;
            QVERIFY2(decodePng(entry.data, &size), qPrintable(entry.name));
            QVERIFY2(size.width() >= 150 && size.height() >= 60,
                     qPrintable(QStringLiteral("图表尺寸过小：%1x%2").arg(size.width()).arg(size.height())));
            QVERIFY2(size.width() <= 2400 && size.height() <= 2400,
                     qPrintable(QStringLiteral("图表尺寸过大：%1x%2").arg(size.width()).arg(size.height())));
        }
    }
    const ZipEntryInfo* docxDocument = docxZip.find(QStringLiteral("word/document.xml"));
    QVERIFY(docxDocument != nullptr);
    const QString docxXml = QString::fromUtf8(docxDocument->data);
    QCOMPARE(countOccurrences(docxXml, QStringLiteral("<w:drawing>")), 2);
    QVERIFY(!docxXml.contains(QStringLiteral("language-mermaid")));
    QVERIFY(!docxXml.contains(QStringLiteral("A[开始]")));
    QVERIFY(!docxXml.contains(QStringLiteral("sequenceDiagram")));

    // EPUB：两张 Mermaid 图写入 OEBPS/media，章节引用 ../media/ 且不再包含源码。
    const QString epubPath = dir.filePath(QStringLiteral("mermaid.epub"));
    error.clear();
    QVERIFY2(exportEpub(markdown, ctx, epubPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    maybeSaveExportSample(epubPath, QStringLiteral("mermaid.epub"));
    ZipArchiveInfo epubZip = parseZip(readAllBytes(epubPath));
    QVERIFY2(epubZip.error.isEmpty(), qPrintable(epubZip.error));
    QVERIFY2(allMarkupWellFormed(epubZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("EPUB XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QCOMPARE(countZipEntriesWithPrefix(epubZip, QStringLiteral("OEBPS/media/")), 2);
    for (const ZipEntryInfo& entry : epubZip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/media/"))) {
            QSize size;
            QVERIFY2(decodePng(entry.data, &size), qPrintable(entry.name));
            QVERIFY(size.width() >= 150 && size.height() >= 60);
            QVERIFY(size.width() <= 2400 && size.height() <= 2400);
        }
    }
    const ZipEntryInfo* epubChapter = epubZip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    QVERIFY(epubChapter != nullptr);
    const QString chapterXml = QString::fromUtf8(epubChapter->data);
    QCOMPARE(countOccurrences(chapterXml, QStringLiteral("src=\"../media/")), 2);
    QVERIFY(!chapterXml.contains(QStringLiteral("data:image/png")));
    QVERIFY(!chapterXml.contains(QStringLiteral("language-mermaid")));
    QVERIFY(!chapterXml.contains(QStringLiteral("A[开始]")));
    QVERIFY(!chapterXml.contains(QStringLiteral("sequenceDiagram")));

    // 渲染失败时降级为普通代码块并保留源码，不崩溃。
    const QString fallbackMarkdown = QStringLiteral(
        "# 降级\n\n"
        "```mermaid\n"
        "flowchart TD\n"
        "```\n\n"
        "降级后正文 FALLBACK_TEXT\n");
    const QString fallbackDocx = dir.filePath(QStringLiteral("fallback.docx"));
    error.clear();
    QVERIFY2(exportDocx(fallbackMarkdown, ctx, fallbackDocx, &error), qPrintable(error));
    ZipArchiveInfo fallbackDocxZip = parseZip(readAllBytes(fallbackDocx));
    QVERIFY2(fallbackDocxZip.error.isEmpty(), qPrintable(fallbackDocxZip.error));
    QCOMPARE(countZipEntriesWithPrefix(fallbackDocxZip, QStringLiteral("word/media/")), 0);
    const ZipEntryInfo* fallbackDoc = fallbackDocxZip.find(QStringLiteral("word/document.xml"));
    QVERIFY(fallbackDoc != nullptr);
    const QString fallbackDocXml = QString::fromUtf8(fallbackDoc->data);
    QVERIFY(fallbackDocXml.contains(QStringLiteral("flowchart TD")));
    QVERIFY(fallbackDocXml.contains(QStringLiteral("FALLBACK_TEXT")));

    const QString fallbackEpub = dir.filePath(QStringLiteral("fallback.epub"));
    error.clear();
    QVERIFY2(exportEpub(fallbackMarkdown, ctx, fallbackEpub, &error), qPrintable(error));
    ZipArchiveInfo fallbackEpubZip = parseZip(readAllBytes(fallbackEpub));
    QVERIFY2(fallbackEpubZip.error.isEmpty(), qPrintable(fallbackEpubZip.error));
    QCOMPARE(countZipEntriesWithPrefix(fallbackEpubZip, QStringLiteral("OEBPS/media/")), 0);
    const ZipEntryInfo* fallbackChapter = fallbackEpubZip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    QVERIFY(fallbackChapter != nullptr);
    const QString fallbackChapterXml = QString::fromUtf8(fallbackChapter->data);
    QVERIFY(fallbackChapterXml.contains(QStringLiteral("flowchart TD")));
    QVERIFY(fallbackChapterXml.contains(QStringLiteral("FALLBACK_TEXT")));
}

void TestExport::exportFrontMatterHiddenAllFormats()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString markdown = QStringLiteral(
        "---\n"
        "title: FM_SECRET_TITLE\n"
        "tags: [a, b]\n"
        "---\n\n"
        "# 正文标题\n\n"
        "正文段落 BODY_TEXT。\n");

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/"));
    ctx.css = QStringLiteral("body { color: #222222; }");
    ctx.title = QStringLiteral("front matter 导出");
    ctx.diagramStyle.background = QColor("#ffffff");

    const QString htmlPath = dir.filePath(QStringLiteral("frontmatter.html"));
    QString error;
    QVERIFY2(exportHtml(markdown, ctx, htmlPath, &error), qPrintable(error));
    const QString html = QString::fromUtf8(readAllBytes(htmlPath));
    QVERIFY(!html.contains(QStringLiteral("FM_SECRET_TITLE")));
    QVERIFY(!html.contains(QStringLiteral("tags:")));
    QVERIFY(!html.contains(QStringLiteral("<hr")));
    QVERIFY(html.contains(QStringLiteral("<h1>正文标题</h1>")));
    QVERIFY(html.contains(QStringLiteral("BODY_TEXT")));

    const QString docxPath = dir.filePath(QStringLiteral("frontmatter.docx"));
    error.clear();
    QVERIFY2(exportDocx(markdown, ctx, docxPath, &error), qPrintable(error));
    ZipArchiveInfo docxZip = parseZip(readAllBytes(docxPath));
    QVERIFY2(docxZip.error.isEmpty(), qPrintable(docxZip.error));
    const ZipEntryInfo* docxDocument = docxZip.find(QStringLiteral("word/document.xml"));
    QVERIFY(docxDocument != nullptr);
    const QString docxXml = QString::fromUtf8(docxDocument->data);
    QVERIFY(!docxXml.contains(QStringLiteral("FM_SECRET_TITLE")));
    QVERIFY(!docxXml.contains(QStringLiteral("tags:")));
    QVERIFY(docxXml.contains(QStringLiteral("正文标题")));
    QVERIFY(docxXml.contains(QStringLiteral("BODY_TEXT")));

    const QString epubPath = dir.filePath(QStringLiteral("frontmatter.epub"));
    error.clear();
    QVERIFY2(exportEpub(markdown, ctx, epubPath, &error), qPrintable(error));
    ZipArchiveInfo epubZip = parseZip(readAllBytes(epubPath));
    QVERIFY2(epubZip.error.isEmpty(), qPrintable(epubZip.error));
    const ZipEntryInfo* epubChapter = epubZip.find(QStringLiteral("OEBPS/Text/chapter1.xhtml"));
    QVERIFY(epubChapter != nullptr);
    const QString chapterXml = QString::fromUtf8(epubChapter->data);
    QVERIFY(!chapterXml.contains(QStringLiteral("FM_SECRET_TITLE")));
    QVERIFY(!chapterXml.contains(QStringLiteral("tags:")));
    QVERIFY(chapterXml.contains(QStringLiteral("正文标题")));
    QVERIFY(chapterXml.contains(QStringLiteral("BODY_TEXT")));

    const QString pdfPath = dir.filePath(QStringLiteral("frontmatter.pdf"));
    error.clear();
    QVERIFY2(exportPdf(markdown, ctx, pdfPath, &error), qPrintable(error));
    const QByteArray pdf = readAllBytes(pdfPath);
    QVERIFY(pdf.startsWith("%PDF-"));
    QVERIFY(pdf.size() > 1000);
}

void TestExport::exportTitleStripsExtension()
{
    QCOMPARE(exportTitleFromPath(QStringLiteral("/tmp/docs/export.md")), QStringLiteral("export"));
    QCOMPARE(exportTitleFromPath(QStringLiteral("/tmp/docs/年度报告.v2.md")),
             QStringLiteral("年度报告.v2"));
    QCOMPARE(exportTitleFromPath(QStringLiteral("/tmp/docs/note")), QStringLiteral("note"));
    QVERIFY(exportTitleFromPath(QString()).isEmpty());
    QVERIFY(exportTitleFromPath(QStringLiteral("   ")).isEmpty());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ExportContext ctx;
    ctx.title = exportTitleFromPath(QStringLiteral("/tmp/docs/export.md"));
    ctx.css = QStringLiteral("body { color: #222222; }");
    const QString htmlPath = dir.filePath(QStringLiteral("title.html"));
    QString error;
    QVERIFY2(exportHtml(QStringLiteral("# 标题\n\n正文\n"), ctx, htmlPath, &error), qPrintable(error));
    const QString html = QString::fromUtf8(readAllBytes(htmlPath));
    QVERIFY(html.contains(QStringLiteral("<title>export</title>")));
    QVERIFY(!html.contains(QStringLiteral("<title>export.md</title>")));
}

void TestExport::exportMarkdownEnhancementsAllFormats()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString photoPath = docsDir + QStringLiteral("/photo.png");
    QVERIFY(saveOpaquePng(photoPath, 40, 20, QColor(QStringLiteral("#1f6feb"))));

    const QString markdown = QStringLiteral(
        "# 总览\n\n"
        "[TOC]\n\n"
        "## 章节\n\n"
        "> [!NOTE] 提示标题\n"
        "> 提示内容 **重点**\n\n"
        "![尺寸图](photo.png =120x60)\n\n"
        "![仅宽](photo.png =100x)\n\n"
        "![仅高](photo.png =x40)\n\n"
        "```cpp\n"
        "int answer = 42; // 注释\n"
        "```\n");

    const Theme light = makeThemeById(QStringLiteral("simple"));
    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(docsDir + QLatin1Char('/'));
    ctx.css = light.previewCss(11);
    ctx.title = QStringLiteral("增强导出");
    ctx.theme = &light;
    ctx.themeFontPt = 11;

    // ---- HTML：TOC/Callout/图片尺寸/代码高亮自包含 ----
    const QString htmlPath = dir.filePath(QStringLiteral("enhance.html"));
    QString error;
    QVERIFY2(exportHtml(markdown, ctx, htmlPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QString html = QString::fromUtf8(readAllBytes(htmlPath));
    QVERIFY(html.contains(QStringLiteral("<h1><a name=\"总览\"></a>总览</h1>")));
    QVERIFY(html.contains(QStringLiteral("<h2><a name=\"章节\"></a>章节</h2>")));
    QVERIFY(html.contains(QStringLiteral("class=\"qingmo-toc toc\"")));
    QVERIFY(html.contains(QStringLiteral("href=\"#章节\"")));
    QVERIFY(html.contains(QStringLiteral("class=\"callout callout-note\"")));
    QVERIFY(html.contains(QStringLiteral("border-left:4px solid #0969da")));
    QVERIFY(html.contains(QStringLiteral("background-color:#ddf4ff")));
    QVERIFY(html.contains(QStringLiteral("提示标题")));
    QVERIFY(html.contains(QStringLiteral("提示内容")));
    QVERIFY(html.contains(QStringLiteral("<strong>重点</strong>")));
    QVERIFY(html.contains(QStringLiteral("color:#cf222e;\">int</span>")));
    QVERIFY(html.contains(QStringLiteral("color:#57606a;\">// 注释</span>")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-size")));
    QVERIFY(!html.contains(QStringLiteral("=120x60")));
    QCOMPARE(html.count(QStringLiteral("data:image/png;base64,")), 3);
    QVERIFY(html.contains(QStringLiteral("width=\"120\" height=\"60\"")));
    QVERIFY(html.contains(QStringLiteral("width=\"100\" height=\"50\"")));
    QVERIFY(html.contains(QStringLiteral("width=\"80\" height=\"40\"")));
    QVERIFY(html.contains(QStringLiteral("max-width:100%")));

    // 暗色 HTML：Callout 与代码高亮切换暗色调色板
    const Theme ink = makeThemeById(QStringLiteral("ink"));
    ExportContext darkCtx = ctx;
    darkCtx.theme = &ink;
    darkCtx.css = ink.previewCss(11);
    darkCtx.title = QStringLiteral("增强导出暗色");
    const QString darkHtmlPath = dir.filePath(QStringLiteral("enhance_dark.html"));
    error.clear();
    QVERIFY2(exportHtml(markdown, darkCtx, darkHtmlPath, &error), qPrintable(error));
    const QString darkHtml = QString::fromUtf8(readAllBytes(darkHtmlPath));
    QVERIFY(darkHtml.contains(QStringLiteral("border-left:4px solid #58a6ff")));
    QVERIFY(darkHtml.contains(QStringLiteral("background-color:#13283d")));
    QVERIFY(darkHtml.contains(QStringLiteral("color:#ff7b72;\">int</span>")));
    QVERIFY(!darkHtml.contains(QStringLiteral("color:#cf222e;\">int</span>")));

    // ---- PDF：导出成功且包含内嵌图片 ----
    const QString pdfPath = dir.filePath(QStringLiteral("enhance.pdf"));
    error.clear();
    QVERIFY2(exportPdf(markdown, ctx, pdfPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QByteArray pdfBytes = readAllBytes(pdfPath);
    QVERIFY(pdfBytes.startsWith("%PDF-"));
    QVERIFY(pdfBytes.size() > 1200);

    // ---- DOCX：文本/表格/代码完整，图片按 96DPI 尺寸约束输出 ----
    const QString docxPath = dir.filePath(QStringLiteral("enhance.docx"));
    error.clear();
    QVERIFY2(exportDocx(markdown, ctx, docxPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo docxZip = parseZip(readAllBytes(docxPath));
    QVERIFY2(docxZip.error.isEmpty(), qPrintable(docxZip.error));
    QString badEntry;
    QString xmlDetail;
    QVERIFY2(allMarkupWellFormed(docxZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("DOCX XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    const ZipEntryInfo* docxDocument = docxZip.find(QStringLiteral("word/document.xml"));
    QVERIFY(docxDocument != nullptr);
    const QString docxXml = QString::fromUtf8(docxDocument->data);
    QVERIFY(docxXml.contains(QStringLiteral("总览")));
    QVERIFY(docxXml.contains(QStringLiteral("章节")));
    QVERIFY(docxXml.contains(QStringLiteral("提示标题")));
    QVERIFY(docxXml.contains(QStringLiteral("提示内容")));
    QVERIFY(docxXml.contains(QStringLiteral("重点")));
    QVERIFY(docxXml.contains(QStringLiteral("int answer = 42; // 注释")));
    QVERIFY(docxXml.contains(QStringLiteral("<wp:extent cx=\"1143000\" cy=\"571500\"/>")));
    QVERIFY(docxXml.contains(QStringLiteral("<wp:extent cx=\"952500\" cy=\"476250\"/>")));
    QVERIFY(docxXml.contains(QStringLiteral("<wp:extent cx=\"762000\" cy=\"381000\"/>")));
    QVERIFY(!docxXml.contains(QStringLiteral("qingmo-size")));
    QVERIFY(countZipEntriesWithPrefix(docxZip, QStringLiteral("word/media/")) >= 1);

    // ---- EPUB：章节 XHTML 合法，TOC/Callout/代码文本与图片尺寸均保留 ----
    const QString epubPath = dir.filePath(QStringLiteral("enhance.epub"));
    error.clear();
    QVERIFY2(exportEpub(markdown, ctx, epubPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    ZipArchiveInfo epubZip = parseZip(readAllBytes(epubPath));
    QVERIFY2(epubZip.error.isEmpty(), qPrintable(epubZip.error));
    QVERIFY2(allMarkupWellFormed(epubZip, &badEntry, &xmlDetail),
             qPrintable(QStringLiteral("EPUB XML 非法：") + badEntry + QStringLiteral("：") + xmlDetail));
    QString allChapters;
    for (const ZipEntryInfo& entry : epubZip.entries) {
        if (entry.name.startsWith(QStringLiteral("OEBPS/Text/chapter"))
            && entry.name.endsWith(QStringLiteral(".xhtml"))) {
            allChapters += QString::fromUtf8(entry.data);
        }
    }
    QVERIFY(!allChapters.isEmpty());
    QVERIFY(allChapters.contains(QStringLiteral("href=\"#章节\"")));
    QVERIFY(allChapters.contains(QStringLiteral("总览")));
    QVERIFY(allChapters.contains(QStringLiteral("章节")));
    QVERIFY(allChapters.contains(QStringLiteral("提示标题")));
    QVERIFY(allChapters.contains(QStringLiteral("提示内容")));
    QVERIFY(allChapters.contains(QStringLiteral("重点")));
    QVERIFY(allChapters.contains(QStringLiteral("int answer = 42; // 注释")));
    QVERIFY(allChapters.contains(QStringLiteral("width=\"120\" height=\"60\"")));
    QVERIFY(allChapters.contains(QStringLiteral("width=\"100\" height=\"50\"")));
    QVERIFY(allChapters.contains(QStringLiteral("width=\"80\" height=\"40\"")));
    QVERIFY(allChapters.contains(QStringLiteral("src=\"../media/")));
    QVERIFY(!allChapters.contains(QStringLiteral("qingmo-size")));
    QVERIFY(countZipEntriesWithPrefix(epubZip, QStringLiteral("OEBPS/media/")) >= 1);
}

QTEST_MAIN(TestExport)
#include "test_export.moc"
