// QingMo - DocumentTab 测试（离屏）：双向滚动同步、预览图片安全边界、外观设置与嵌入预览
#include "core/appearancesettings.h"
#include "core/textfile.h"
#include "editor/codeeditor.h"
#include "editor/findreplacebar.h"
#include "export/exporter.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/documenttab.h"
#include "ui/imageviewer.h"
#include "ui/irblockeditor.h"
#include "ui/loadingoverlay.h"
#include "ui/viewmodeswitcher.h"

#include <QAbstractTextDocumentLayout>
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QTextTable>
#include <QTextTableCellFormat>
#include <QTextTableFormat>
#include <QToolButton>
#include <QUrl>
#include <QWheelEvent>
#include <QtTest>

#include <functional>

using namespace qingmo;

namespace {

/** 生成多标题 + 多段落的长 Markdown，用于撑开源码与预览两侧滚动范围。 */
QString makeLongMarkdown(int sections, int paragraphsPerSection)
{
    QString md;
    md.reserve(sections * paragraphsPerSection * 120);
    for (int s = 0; s < sections; ++s) {
        md += QStringLiteral("## Section %1\n\n").arg(s);
        for (int p = 0; p < paragraphsPerSection; ++p) {
            md += QStringLiteral(
                      "段落 %1-%2：这是一段用于撑开滚动区域的中文与 English mixed 文本，包含 **粗体** 与 `inline code` 以及更多内容用于产生多行高度。\n\n")
                      .arg(s)
                      .arg(p);
        }
    }
    return md;
}

bool showTab(DocumentTab& tab)
{
    tab.resize(1000, 650);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    return QTest::qWaitForWindowExposed(&tab);
}

/** 触发 QPlainTextEdit 的 QPlainTextDocumentLayout 懒布局，并返回指定行之前累计的可视行号。 */
int editorVisualLinesBeforeBlock(QTextDocument* doc, int line)
{
    int visual = 0;
    QAbstractTextDocumentLayout* layout = doc ? doc->documentLayout() : nullptr;
    for (int b = 0; b < line; ++b) {
        const QTextBlock block = doc->findBlockByNumber(b);
        if (!block.isValid()) {
            break;
        }
        if (layout) {
            layout->blockBoundingRect(block);
        }
        QTextLayout* bl = block.layout();
        visual += (bl && bl->lineCount() > 0) ? bl->lineCount() : 1;
    }
    return visual;
}

void forceEditorLayout(QTextDocument* doc)
{
    QAbstractTextDocumentLayout* layout = doc ? doc->documentLayout() : nullptr;
    if (!layout) {
        return;
    }
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        layout->blockBoundingRect(b);
    }
}

int findSourceHeadingLine(DocumentTab& tab, const QString& headingText)
{
    const QString wanted = QStringLiteral("## ") + headingText;
    for (QTextBlock b = tab.editor()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.text().trimmed() == wanted) {
            return b.blockNumber();
        }
    }
    return -1;
}

QTextBlock findPreviewHeadingBlock(DocumentTab& tab, const QString& headingText)
{
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() > 0 && b.text().trimmed() == headingText) {
            return b;
        }
    }
    return QTextBlock();
}

bool writeTextFile(const QString& path, const QString& text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return f.write(text.toUtf8()) >= 0;
}

bool savePng(const QString& path, const QSize& size = QSize(32, 24),
             const QColor& color = QColor(QStringLiteral("#1F6FEB")))
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(size, QImage::Format_ARGB32);
    image.fill(color);
    return image.save(path, "PNG");
}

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

void appendBe32(QByteArray& out, quint32 value)
{
    out.append(static_cast<char>((value >> 24) & 0xFF));
    out.append(static_cast<char>((value >> 16) & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
    out.append(static_cast<char>(value & 0xFF));
}

QByteArray pngChunk(const QByteArray& type, const QByteArray& payload)
{
    QByteArray chunk;
    appendBe32(chunk, static_cast<quint32>(payload.size()));
    chunk.append(type);
    chunk.append(payload);
    appendBe32(chunk, testCrc32(type + payload));
    return chunk;
}

/** 构造仅含 IHDR（声明超大尺寸）+ 占位 IDAT 的 PNG，供 QImageReader::size() 头部预检测试。 */
bool writePngWithHeaderSize(const QString& path, int width, int height)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QByteArray ihdr;
    appendBe32(ihdr, static_cast<quint32>(width));
    appendBe32(ihdr, static_cast<quint32>(height));
    ihdr.append(static_cast<char>(8));
    ihdr.append(static_cast<char>(2));
    ihdr.append(static_cast<char>(0));
    ihdr.append(static_cast<char>(0));
    ihdr.append(static_cast<char>(0));
    QByteArray bytes("\x89PNG\r\n\x1a\n", 8);
    bytes.append(pngChunk("IHDR", ihdr));
    bytes.append(pngChunk("IDAT", QByteArray("\x78\x9c\x03\x00\x00\x00\x00\x01", 8)));
    bytes.append(pngChunk("IEND", QByteArray()));
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return f.write(bytes) == bytes.size();
}

/** 将合法小 PNG 扩展为 >20MB 的稀疏文件，用于文件大小上限预检测试。 */
bool writeSparseOversizedPng(const QString& path, qint64 size = 20 * 1024 * 1024 + 4096)
{
    if (!savePng(path, QSize(8, 8))) {
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadWrite)) {
        return false;
    }
    const bool ok = f.resize(size);
    f.close();
    return ok && QFileInfo(path).size() == size;
}

QVector<QString> previewImageNames(DocumentTab& tab)
{
    QVector<QString> names;
    QTextDocument* doc = tab.preview()->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            if (!it.fragment().charFormat().isImageFormat()) {
                continue;
            }
            names.append(it.fragment().charFormat().toImageFormat().name());
        }
    }
    return names;
}

QVector<QString> previewMathImageNames(DocumentTab& tab)
{
    QVector<QString> names;
    const QVector<QString> all = previewImageNames(tab);
    for (const QString& name : all) {
        if (QUrl(name).scheme() == QLatin1String("qingmo-math")) {
            names.append(name);
        }
    }
    return names;
}

int opaquePixelCount(const QImage& image)
{
    if (image.isNull()) {
        return 0;
    }
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixelColor(x, y).alpha() > 16) {
                ++count;
            }
        }
    }
    return count;
}

bool imageContainsColorNear(const QImage& image, const QColor& target, int tolerance = 48)
{
    if (image.isNull() || !target.isValid()) {
        return false;
    }
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (c.alpha() > 96
                && qAbs(c.red() - target.red()) <= tolerance
                && qAbs(c.green() - target.green()) <= tolerance
                && qAbs(c.blue() - target.blue()) <= tolerance) {
                return true;
            }
        }
    }
    return false;
}


/** 返回图像中接近指定颜色的像素包围盒（无匹配返回空 QRect）。 */
QRect colorBoundingBox(const QImage& image, const QColor& target, int tolerance = 32)
{
    if (image.isNull() || !target.isValid()) {
        return QRect();
    }
    int minX = image.width();
    int minY = image.height();
    int maxX = -1;
    int maxY = -1;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (c.alpha() <= 128) {
                continue;
            }
            if (qAbs(c.red() - target.red()) <= tolerance
                && qAbs(c.green() - target.green()) <= tolerance
                && qAbs(c.blue() - target.blue()) <= tolerance) {
                minX = qMin(minX, x);
                minY = qMin(minY, y);
                maxX = qMax(maxX, x);
                maxY = qMax(maxY, y);
            }
        }
    }
    if (maxX < minX || maxY < minY) {
        return QRect();
    }
    return QRect(QPoint(minX, minY), QPoint(maxX, maxY));
}

QImage renderPreviewDocument(QTextDocument* doc, const QSize& size)
{
    QImage canvas(size, QImage::Format_ARGB32);
    canvas.fill(Qt::white);
    if (doc) {
        QPainter painter(&canvas);
        doc->drawContents(&painter, QRectF(0, 0, size.width(), size.height()));
        painter.end();
    }
    return canvas;
}

bool documentHasFragmentColor(QTextDocument* doc, const QColor& color)
{
    if (!doc) {
        return false;
    }
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || fragment.text().isEmpty()) {
                continue;
            }
            if (fragment.charFormat().foreground().style() != Qt::NoBrush
                && fragment.charFormat().foreground().color().rgb() == color.rgb()) {
                return true;
            }
        }
    }
    return false;
}

/** 视觉复核用截图（仅当 QINGMO_RENDER_SHOT_DIR 环境变量非空时写出）。 */
void maybeSaveShot(QWidget& widget, const QString& fileName)
{
    const QString dir = qEnvironmentVariable("QINGMO_RENDER_SHOT_DIR");
    if (dir.isEmpty()) {
        return;
    }
    QDir().mkpath(dir);
    widget.grab().save(dir + QLatin1Char('/') + fileName);
}

/** 视图模式控件截图目录（默认 /tmp/mode_shots，可用环境变量覆盖）。 */
QString modeShotDir()
{
    const QString env = qEnvironmentVariable("QINGMO_MODE_SHOT_DIR");
    return env.isEmpty() ? QStringLiteral("/tmp/mode_shots") : env;
}

void saveModeShot(QWidget& widget, const QString& fileName)
{
    const QString dir = modeShotDir();
    QDir().mkpath(dir);
    widget.grab().save(dir + QLatin1Char('/') + fileName);
}

/** 查找包含指定文本的预览块（首个命中）。 */
QTextBlock findPreviewBlockContaining(DocumentTab& tab, const QString& needle)
{
    QTextDocument* doc = tab.preview()->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(needle)) {
            return b;
        }
    }
    return QTextBlock();
}

/** 计算预览块在视口中的几何中心点，并把该块滚动到视口内。 */
QPoint pointForPreviewBlock(DocumentTab& tab, const QString& needle)
{
    QTextBrowser* preview = tab.preview();
    QTextDocument* doc = preview->document();
    QTextBlock block = findPreviewBlockContaining(tab, needle);
    if (!block.isValid()) {
        return QPoint(-1, -1);
    }
    preview->setTextCursor(QTextCursor(block));
    preview->ensureCursorVisible();
    QCoreApplication::processEvents();
    QTest::qWait(15);
    QAbstractTextDocumentLayout* layout = doc->documentLayout();
    if (!layout) {
        return QPoint(-1, -1);
    }
    const QRectF br = layout->blockBoundingRect(block);
    const QRect cr = preview->cursorRect(QTextCursor(block));
    const QPointF delta = QPointF(cr.topLeft()) - br.topLeft();
    QRectF viewRect = br.translated(delta);
    if (!viewRect.isValid() || viewRect.height() <= 0.0) {
        viewRect = QRectF(cr);
    }
    QPoint p = viewRect.center().toPoint();
    const QRect vp = preview->viewport()->rect();
    p.setX(qBound(vp.left() + 4, p.x(), vp.right() - 4));
    p.setY(qBound(vp.top() + 4, p.y(), vp.bottom() - 4));
    return p;
}

IrBlockEditor* irOverlayOf(DocumentTab& tab)
{
    return tab.findChild<IrBlockEditor*>(QStringLiteral("IrBlockEditor"));
}

QPlainTextEdit* irOverlayTextEdit(DocumentTab& tab)
{
    IrBlockEditor* overlay = irOverlayOf(tab);
    return overlay ? overlay->findChild<QPlainTextEdit*>(QStringLiteral("IrBlockEditorText")) : nullptr;
}

bool openIrOverlay(DocumentTab& tab, const QString& needle)
{
    const QPoint p = pointForPreviewBlock(tab, needle);
    if (p.x() < 0) {
        return false;
    }
    QTest::mouseClick(tab.preview()->viewport(), Qt::LeftButton, Qt::NoModifier, p);
    QCoreApplication::processEvents();
    QTest::qWait(20);
    IrBlockEditor* overlay = irOverlayOf(tab);
    return overlay && overlay->isVisible() && tab.hasActiveIrEdit();
}

void replaceIrOverlayText(DocumentTab& tab, const QString& text)
{
    QPlainTextEdit* edit = irOverlayTextEdit(tab);
    if (!edit) {
        return;
    }
    edit->setFocus();
    edit->selectAll();
    edit->insertPlainText(text);
    QCoreApplication::processEvents();
    QTest::qWait(10);
}

} // namespace

class TestDocumentTab : public QObject
{
    Q_OBJECT

private slots:
    void scrollSyncEditorToPreviewAndBack();
    void scrollSyncHeadingAnchorAlignment();
    void scrollSyncDisabledGuardAndEdges();
    void scrollSyncLargeDocumentIncremental();
    void previewAllowsRelativeRasterImagesAndMermaid();
    void previewImageWrappingContract();
    void previewRejectsUnsafeImageSources();
    void previewRejectsOversizedImages();
    void localImageViewerEnforcesSecurityBoundary();
    void previewRendersMathAndDegradesSafely();
    void previewMathUpdatesOnThemeAndResize();
    void previewMathIncrementalChunkPath();
    void previewThemeStructureMatchesSharedTransform();
    void previewHidesFrontMatterWhileKeepingSourceAndOutline();
    void appearanceSettingsApplyAndReset();
    void appearanceSettingsThemeSwitchKeepsAppearance();
    void appearanceSettingsExportCssAndPdfMargin();
    void embedPreviewExpandsNotesBlocksAndFailsSafely();
    void embedPreviewSkipsCodeAndKeepsTaskMapping();
    void embedPreviewIncrementalChunkPath();
    void incrementalPreviewDefersMathRendering();
    void previewTocCalloutsAndSizedImages();
    void previewCodeHighlightThemeAware();
    void previewWikiLinkCompletion();
    void viewModeSourceOnlyContract();
    void viewModeTransitionMatrixAndIrCommit();
    void loadFileIRCommitFailureCleansUp();
    void viewModeScrollThemeExportStability();
    void viewModeSwitcherControl();
    void viewModeSwitcherAnimationAndHover();
};

void TestDocumentTab::scrollSyncEditorToPreviewAndBack()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(makeLongMarkdown(60, 8));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 59")), 5000);
    forceEditorLayout(tab.editor()->document());
    QCoreApplication::processEvents();

    QScrollBar* es = tab.editor()->verticalScrollBar();
    QScrollBar* ps = tab.preview()->verticalScrollBar();
    QVERIFY2(es->maximum() > 0, "editor scroll range should be non-zero");
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 2000);

    // 源码 -> 预览：方向与比例近似
    const int editorTarget1 = (es->maximum() * 2) / 10;
    es->setValue(editorTarget1);
    QTRY_VERIFY_WITH_TIMEOUT(ps->value() > 0, 2000);
    const double editorRatio1 = static_cast<double>(es->value()) / es->maximum();
    const double previewRatio1 = static_cast<double>(ps->value()) / ps->maximum();
    QVERIFY2(qAbs(previewRatio1 - editorRatio1) < 0.30,
             qPrintable(QStringLiteral("editorRatio=%1 previewRatio=%2").arg(editorRatio1).arg(previewRatio1)));
    const int previewValue1 = ps->value();

    const int editorTarget2 = (es->maximum() * 8) / 10;
    es->setValue(editorTarget2);
    QTRY_VERIFY_WITH_TIMEOUT(ps->value() > previewValue1 + ps->maximum() / 10, 2000);
    const double previewRatio2 = static_cast<double>(ps->value()) / ps->maximum();
    QVERIFY(previewRatio2 > 0.50 && previewRatio2 < 0.98);

    // 预览 -> 源码：方向与比例近似
    const int editorHigh = es->value();
    ps->setValue((ps->maximum() * 3) / 10);
    QTRY_VERIFY_WITH_TIMEOUT(es->value() < editorHigh, 2000);
    const double editorRatioBack = static_cast<double>(es->value()) / es->maximum();
    const double previewRatioBack = static_cast<double>(ps->value()) / ps->maximum();
    QVERIFY2(qAbs(editorRatioBack - previewRatioBack) < 0.30,
             qPrintable(QStringLiteral("back editorRatio=%1 previewRatio=%2")
                            .arg(editorRatioBack)
                            .arg(previewRatioBack)));
    const int editorBack = es->value();
    ps->setValue((ps->maximum() * 7) / 10);
    QTRY_VERIFY_WITH_TIMEOUT(es->value() > editorBack, 2000);

    // 真实滚轮事件在预览视口滚动，也应反向带动源码
    const int editorBeforeWheel = es->value();
    const QPoint wheelPos(200, 200);
    const QPointF globalPos(tab.preview()->viewport()->mapToGlobal(wheelPos));
    QWheelEvent wheel(QPointF(wheelPos), globalPos, QPoint(), QPoint(0, -120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(tab.preview()->viewport(), &wheel);
    QTRY_VERIFY_WITH_TIMEOUT(es->value() != editorBeforeWheel, 2000);
}

void TestDocumentTab::scrollSyncHeadingAnchorAlignment()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(makeLongMarkdown(50, 8));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 49")), 5000);
    forceEditorLayout(tab.editor()->document());
    QCoreApplication::processEvents();

    QScrollBar* es = tab.editor()->verticalScrollBar();
    QScrollBar* ps = tab.preview()->verticalScrollBar();
    QVERIFY(es->maximum() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 2000);

    // 源码滚动到 Section 12 标题行：预览应把对应标题对齐到视口顶部附近
    const int line12 = findSourceHeadingLine(tab, QStringLiteral("Section 12"));
    QVERIFY(line12 > 0);
    const int editorScroll12 = editorVisualLinesBeforeBlock(tab.editor()->document(), line12);
    QVERIFY(editorScroll12 > 0);
    es->setValue(editorScroll12);
    QTRY_VERIFY_WITH_TIMEOUT(ps->value() > 0, 2000);
    const QTextBlock previewHeading12 = findPreviewHeadingBlock(tab, QStringLiteral("Section 12"));
    QVERIFY(previewHeading12.isValid());
    const qreal headingY12
        = tab.preview()->document()->documentLayout()->blockBoundingRect(previewHeading12).top();
    QVERIFY2(qAbs(ps->value() - headingY12) <= 80.0,
             qPrintable(QStringLiteral("previewScroll=%1 headingY=%2").arg(ps->value()).arg(headingY12)));
    const QRect cursorRect12 = tab.preview()->cursorRect(QTextCursor(previewHeading12));
    QVERIFY2(qAbs(cursorRect12.top()) <= 120,
             qPrintable(QStringLiteral("heading top in viewport=%1").arg(cursorRect12.top())));

    // 再滚到另一个标题，确认不是偶然对齐
    const int line38 = findSourceHeadingLine(tab, QStringLiteral("Section 38"));
    QVERIFY(line38 > 0);
    const int editorScroll38 = editorVisualLinesBeforeBlock(tab.editor()->document(), line38);
    es->setValue(editorScroll38);
    const QTextBlock previewHeading38 = findPreviewHeadingBlock(tab, QStringLiteral("Section 38"));
    QVERIFY(previewHeading38.isValid());
    const qreal headingY38
        = tab.preview()->document()->documentLayout()->blockBoundingRect(previewHeading38).top();
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(ps->value() - headingY38) <= 80.0, 2000);

    // 反向：预览滚到 Section 25 标题处，源码顶部应落在对应标题行附近
    const QTextBlock previewHeading25 = findPreviewHeadingBlock(tab, QStringLiteral("Section 25"));
    QVERIFY(previewHeading25.isValid());
    const qreal headingY25
        = tab.preview()->document()->documentLayout()->blockBoundingRect(previewHeading25).top();
    ps->setValue(qRound(headingY25));
    QTRY_VERIFY_WITH_TIMEOUT(es->value() > 0, 2000);
    const int line25 = findSourceHeadingLine(tab, QStringLiteral("Section 25"));
    QVERIFY(line25 > 0);
    QCoreApplication::processEvents();
    const QTextBlock topBlock = tab.editor()->cursorForPosition(QPoint(2, 2)).block();
    QVERIFY2(qAbs(topBlock.blockNumber() - line25) <= 2,
             qPrintable(QStringLiteral("editor top block=%1 expected heading line=%2")
                            .arg(topBlock.blockNumber())
                            .arg(line25)));
}

void TestDocumentTab::scrollSyncDisabledGuardAndEdges()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(makeLongMarkdown(30, 6));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 29")), 5000);
    forceEditorLayout(tab.editor()->document());
    QCoreApplication::processEvents();

    QScrollBar* es = tab.editor()->verticalScrollBar();
    QScrollBar* ps = tab.preview()->verticalScrollBar();
    QVERIFY(es->maximum() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 2000);
    QVERIFY(tab.isScrollSyncEnabled());

    es->setValue(es->maximum() / 3);
    QTRY_VERIFY_WITH_TIMEOUT(ps->value() > 0, 2000);
    const int previewBeforeDisable = ps->value();

    // 禁用同步后双向互不影响
    tab.setScrollSyncEnabled(false);
    QVERIFY(!tab.isScrollSyncEnabled());
    es->setValue((es->maximum() * 2) / 3);
    QCoreApplication::processEvents();
    QCOMPARE(ps->value(), previewBeforeDisable);
    const int editorWhileDisabled = es->value();
    ps->setValue((ps->maximum() * 2) / 3);
    QCoreApplication::processEvents();
    QCOMPARE(es->value(), editorWhileDisabled);
    tab.setScrollSyncEnabled(true);
    QVERIFY(tab.isScrollSyncEnabled());

    // 防回环：一次源码滚动只应触发一次预览更新，且值稳定不振荡
    QSignalSpy editorSpy(es, &QScrollBar::valueChanged);
    QSignalSpy previewSpy(ps, &QScrollBar::valueChanged);
    es->setValue((es->maximum() * 4) / 10);
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QCOMPARE(editorSpy.count(), 1);
    QVERIFY(previewSpy.count() >= 1 && previewSpy.count() <= 2);
    const int editorFinal = es->value();
    const int previewFinal = ps->value();
    QTest::qWait(120);
    QCOMPARE(es->value(), editorFinal);
    QCOMPARE(ps->value(), previewFinal);

    // 隐藏预览时安全无操作
    tab.setPreviewVisible(false);
    QCoreApplication::processEvents();
    const int previewHiddenValue = ps->value();
    es->setValue(qMax(0, es->value() / 2));
    QCoreApplication::processEvents();
    QCOMPARE(ps->value(), previewHiddenValue);
    tab.setPreviewVisible(true);
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 29")), 3000);
    // 显示预览后布局/滚动范围在慢平台（macOS ARM64、Linux ARM64）可能延迟一帧以上；
    // 等待滚动范围与延迟恢复稳定后再采样，避免以尚未布局的 0 范围作为基线导致偶发超时。
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 3000);
    QTest::qWait(60);
    QCoreApplication::processEvents();
    // 恢复后预览可能原本就停在底部；先确保基线不在底部，再验证源码滚到底部会带动预览位置增大。
    auto waitPreviewValue = [&](bool expectLower, int baseline) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 3000) {
            if (expectLower ? (ps->value() < baseline) : (ps->value() > baseline)) {
                return true;
            }
            QTest::qWait(10);
        }
        return false;
    };
    int previewSyncBaseline = ps->value();
    if (previewSyncBaseline > 0) {
        es->setValue(0);
        QVERIFY2(waitPreviewValue(true, previewSyncBaseline),
                 qPrintable(QStringLiteral("preview did not move toward top: ps=%1/%2 es=%3/%4 baseline=%5 rendering=%6")
                                .arg(ps->value()).arg(ps->maximum())
                                .arg(es->value()).arg(es->maximum())
                                .arg(previewSyncBaseline).arg(tab.isPreviewRendering())));
        previewSyncBaseline = ps->value();
    }
    es->setValue(es->maximum());
    QVERIFY2(waitPreviewValue(false, previewSyncBaseline),
             qPrintable(QStringLiteral("preview did not move toward bottom: ps=%1/%2 es=%3/%4 baseline=%5 rendering=%6")
                            .arg(ps->value()).arg(ps->maximum())
                            .arg(es->value()).arg(es->maximum())
                            .arg(previewSyncBaseline).arg(tab.isPreviewRendering())));

    // 全预览模式（仅预览）不做交叉同步且不崩溃
    tab.setPreviewOnly(true);
    QCoreApplication::processEvents();
    const int editorInPreviewOnly = es->value();
    ps->setValue((ps->maximum() * 3) / 10);
    QCoreApplication::processEvents();
    QCOMPARE(es->value(), editorInPreviewOnly);
    tab.setPreviewOnly(false);
    QCoreApplication::processEvents();

    // 空文档/空预览安全无操作
    DocumentTab empty;
    empty.resize(600, 400);
    empty.setTheme(makeThemeById(QStringLiteral("simple")), true);
    empty.show();
    QVERIFY(QTest::qWaitForWindowExposed(&empty));
    empty.setEditorScroll(50);
    empty.setPreviewScroll(50);
    QCoreApplication::processEvents();
    QCOMPARE(empty.editorScroll(), 0);
    QCOMPARE(empty.previewScroll(), 0);
    empty.setUntitledText(QString());
    QCoreApplication::processEvents();
    empty.setEditorScroll(10);
    empty.setPreviewScroll(10);
    QCoreApplication::processEvents();
    QCOMPARE(empty.previewScroll(), 0);
}

void TestDocumentTab::scrollSyncLargeDocumentIncremental()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = makeLongMarkdown(50, 18);
    QVERIFY(md.size() > DocumentTab::kSyncPreviewMaxChars);
    tab.setUntitledText(md);
    QVERIFY(tab.editor()->document()->characterCount() > DocumentTab::kSyncPreviewMaxChars);

    // 分块渲染尚未完成时先滚动编辑器到 Section 20 标题；完成后应自动恢复同步并对齐标题
    const int line20 = findSourceHeadingLine(tab, QStringLiteral("Section 20"));
    QVERIFY(line20 > 0);
    forceEditorLayout(tab.editor()->document());
    const int editorTarget = editorVisualLinesBeforeBlock(tab.editor()->document(), line20);
    QVERIFY(editorTarget > 0);
    tab.editor()->verticalScrollBar()->setValue(editorTarget);

    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 49")), 15000);
    QScrollBar* ps = tab.preview()->verticalScrollBar();
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 5000);
    const QTextBlock previewHeading20 = findPreviewHeadingBlock(tab, QStringLiteral("Section 20"));
    QVERIFY(previewHeading20.isValid());
    const qreal headingY20
        = tab.preview()->document()->documentLayout()->blockBoundingRect(previewHeading20).top();
    QTRY_VERIFY2_WITH_TIMEOUT(qAbs(ps->value() - headingY20) <= 120.0,
                              qPrintable(QStringLiteral("previewScroll=%1 headingY20=%2 previewMax=%3 editorScroll=%4 editorTopBlock=%5 expectedLine=%6")
                                             .arg(ps->value())
                                             .arg(headingY20)
                                             .arg(ps->maximum())
                                             .arg(tab.editor()->verticalScrollBar()->value())
                                             .arg(tab.editor()->cursorForPosition(QPoint(2, 2)).block().blockNumber())
                                             .arg(line20)),
                              5000);
}

void TestDocumentTab::previewAllowsRelativeRasterImagesAndMermaid()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docDir = dir.path();
    const QString photoPath = docDir + QStringLiteral("/photo.png");
    const QString nestedPath = docDir + QStringLiteral("/assets/nested.png");
    QVERIFY(savePng(photoPath, QSize(40, 30)));
    QVERIFY(savePng(nestedPath, QSize(18, 12)));

    const QString mdPath = docDir + QStringLiteral("/images.md");
    QVERIFY(writeTextFile(mdPath, QStringLiteral(
                                     "# 图片与图表\n\n"
                                     "![本地图片](photo.png)\n\n"
                                     "![子目录图片](assets/nested.png)\n\n"
                                     "```mermaid\n"
                                     "flowchart LR\n"
                                     "    A[开始] --> B[结束]\n"
                                     "```\n")));

    DocumentTab tab;
    tab.resize(960, 800);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://local/photo.png"))
                                 && tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://diagram/")),
                             3000);
    QVERIFY(!tab.preview()->toPlainText().contains(QStringLiteral("[图片已阻止")));
    const QString html = tab.preview()->toHtml();
    QCOMPARE(html.count(QStringLiteral("qingmo-view://local/photo.png")), 1);
    const QString nestedHref = QStringLiteral("qingmo-view://local/")
        + QString::fromLatin1(QUrl::toPercentEncoding(QStringLiteral("assets/nested.png")));
    QCOMPARE(html.count(nestedHref), 1);

    QTextDocument* doc = tab.preview()->document();
    bool photoLoaded = false;
    bool nestedLoaded = false;
    int diagramCount = 0;
    int localCount = 0;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            if (!it.fragment().charFormat().isImageFormat()) {
                continue;
            }
            const QString name = it.fragment().charFormat().toImageFormat().name();
            const QUrl url(name);
            if (url.scheme() == QStringLiteral("qingmo-diagram")) {
                ++diagramCount;
                const QImage image = doc->resource(QTextDocument::ImageResource, url).value<QImage>();
                QVERIFY(!image.isNull());
                QVERIFY(image.width() > 40);
                continue;
            }
            ++localCount;
            const QImage image = doc->resource(QTextDocument::ImageResource, QUrl(name)).value<QImage>();
            QVERIFY2(!image.isNull(), qPrintable(name));
            if (name == QStringLiteral("photo.png")) {
                photoLoaded = true;
                QCOMPARE(image.size(), QSize(40, 30));
            } else if (name == QStringLiteral("assets/nested.png")) {
                nestedLoaded = true;
                QCOMPARE(image.size(), QSize(18, 12));
            }
        }
    }
    QVERIFY(photoLoaded);
    QVERIFY(nestedLoaded);
    QCOMPARE(localCount, 2);
    QVERIFY(diagramCount >= 1);
}

void TestDocumentTab::previewImageWrappingContract()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docDir = dir.path();
    const QString photoPath = docDir + QStringLiteral("/photo.png");
    QVERIFY(savePng(photoPath, QSize(32, 24)));

    QByteArray pngBytes;
    {
        QImage img(8, 8, QImage::Format_ARGB32);
        img.fill(Qt::green);
        QBuffer buffer(&pngBytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(img.save(&buffer, "PNG"));
    }
    const QString dataUri = QStringLiteral("data:image/png;base64,")
        + QString::fromLatin1(pngBytes.toBase64());

    const QString mdPath = docDir + QStringLiteral("/wrap.md");
    const QString md = QStringLiteral(
                           "# 包裹契约\n\n"
                           "![本地图片](photo.png)\n\n"
                           "| 表头 |\n| --- |\n| ![表内](photo.png) |\n\n"
                           "- [ ] 任务 ![任务图](photo.png)\n"
                           "- [x] [带链接 ![链接图](photo.png)](https://example.com)\n"
                           "- ![远程](https://example.com/remote.png)\n"
                           "- ![数据](%1)\n")
                           .arg(dataUri);
    QVERIFY(writeTextFile(mdPath, md));

    DocumentTab tab;
    tab.resize(960, 800);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://local/photo.png")), 3000);

    const QString html = tab.preview()->toHtml();
    // 段落、表格、任务列表中的合法本地图片各包裹一次；链接内图片不重复包裹，远程/data 不包裹
    QCOMPARE(html.count(QStringLiteral("qingmo-view://local/photo.png")), 3);
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/https")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/data:")));
    QCOMPARE(tab.preview()->toPlainText().count(QStringLiteral("[图片已阻止：")), 2);

    const QVector<QString> names = previewImageNames(tab);
    QCOMPARE(names.size(), 4);
    for (const QString& name : names) {
        QCOMPARE(name, QStringLiteral("photo.png"));
    }
}

void TestDocumentTab::previewRejectsUnsafeImageSources()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString docDir = root.path() + QStringLiteral("/doc");
    const QString outsideDir = root.path() + QStringLiteral("/outside");
    QVERIFY(QDir().mkpath(docDir));
    QVERIFY(QDir().mkpath(outsideDir));

    const QString photoPath = docDir + QStringLiteral("/photo.png");
    QVERIFY(savePng(photoPath, QSize(32, 24)));
    const QString outsidePath = outsideDir + QStringLiteral("/outside.png");
    QVERIFY(savePng(outsidePath, QSize(16, 16)));
    const QString linkPath = docDir + QStringLiteral("/escape-link.png");
    QFile::remove(linkPath);
    QVERIFY(QFile::link(outsidePath, linkPath));
    QVERIFY(QFileInfo(linkPath).isSymLink());
    const QString svgPath = docDir + QStringLiteral("/icon.svg");
    QVERIFY(writeTextFile(svgPath, QStringLiteral(
                                      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\">"
                                      "<rect width=\"16\" height=\"16\" fill=\"red\"/></svg>")));
    const QString htmlPath = docDir + QStringLiteral("/page.html");
    QVERIFY(writeTextFile(htmlPath, QStringLiteral("<html><body>not an image</body></html>")));

    QByteArray pngBytes;
    {
        QImage img(8, 8, QImage::Format_ARGB32);
        img.fill(Qt::green);
        QBuffer buffer(&pngBytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(img.save(&buffer, "PNG"));
    }
    const QString dataUri = QStringLiteral("data:image/png;base64,")
        + QString::fromLatin1(pngBytes.toBase64());

    const QString mdPath = docDir + QStringLiteral("/unsafe.md");
    QString md = QStringLiteral("# 安全测试\n\n"
                                "![合法](photo.png)\n\n"
                                "![穿越](../outside/outside.png)\n\n"
                                "![目录外绝对](<%1>)\n\n"
                                "![目录内绝对](<%2>)\n\n"
                                "![符号链接](escape-link.png)\n\n"
                                "![SVG](icon.svg)\n\n"
                                "![HTML](page.html)\n\n"
                                "![远程](https://example.com/remote.png)\n\n"
                                "![协议相对](//example.com/proto.png)\n\n"
                                "![数据](%3)\n")
                     .arg(outsidePath, photoPath, dataUri);
    QVERIFY(writeTextFile(mdPath, md));

    DocumentTab tab;
    tab.resize(960, 800);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("安全测试")), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("[图片已阻止")), 3000);

    const QString plain = tab.preview()->toPlainText();
    QCOMPARE(plain.count(QStringLiteral("[图片已阻止：")), 9);
    QVERIFY(plain.contains(QStringLiteral("不支持远程图片")));
    QVERIFY(plain.contains(QStringLiteral("不支持 data URI 图片")));
    QVERIFY(plain.contains(QStringLiteral("不支持的图片格式")));
    QVERIFY(plain.contains(QStringLiteral("仅允许文档目录内的图片")));
    QVERIFY(plain.contains(QStringLiteral("仅允许文档目录内的相对图片")));

    // 只有合法的相对 PNG 保留为图片 fragment
    const QVector<QString> names = previewImageNames(tab);
    QCOMPARE(names.size(), 1);
    QCOMPARE(names.first(), QStringLiteral("photo.png"));

    const QString html = tab.preview()->toHtml();
    QCOMPARE(html.count(QStringLiteral("qingmo-view://local/photo.png")), 1);
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/https")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/data:")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/icon.svg")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/escape-link.png")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/../")));

    // 资源加载层拒绝所有非法来源
    QTextDocument* doc = tab.preview()->document();
    const QImage legal = doc->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("photo.png")))
                             .value<QImage>();
    QVERIFY(!legal.isNull());
    QCOMPARE(legal.size(), QSize(32, 24));
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl::fromLocalFile(outsidePath))
                .value<QImage>()
                .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl::fromLocalFile(linkPath))
                .value<QImage>()
                .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("icon.svg")))
                .value<QImage>()
                .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource,
                          QUrl(QStringLiteral("https://example.com/remote.png")))
                .value<QImage>()
                .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl(dataUri)).value<QImage>().isNull());
}

void TestDocumentTab::previewRejectsOversizedImages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docDir = dir.path();
    const QString photoPath = docDir + QStringLiteral("/photo.png");
    QVERIFY(savePng(photoPath, QSize(24, 18)));

    const QString hugeEdgePath = docDir + QStringLiteral("/huge-edge.png");
    QVERIFY(writePngWithHeaderSize(hugeEdgePath, 20000, 64));
    const QString hugePixelsPath = docDir + QStringLiteral("/huge-pixels.png");
    QVERIFY(writePngWithHeaderSize(hugePixelsPath, 10000, 10000));
    const QString sparsePath = docDir + QStringLiteral("/sparse-large.png");
    QVERIFY(writeSparseOversizedPng(sparsePath));

    // 确认构造的 PNG 头能被 QImageReader 正确预检识别（而不是格式错误碰巧被拒）
    QImageReader edgeReader(hugeEdgePath);
    QVERIFY(edgeReader.canRead());
    QCOMPARE(edgeReader.size(), QSize(20000, 64));
    QImageReader pixelReader(hugePixelsPath);
    QVERIFY(pixelReader.canRead());
    QCOMPARE(pixelReader.size(), QSize(10000, 10000));
    QVERIFY(QFileInfo(sparsePath).size() > 20 * 1024 * 1024);

    const QString mdPath = docDir + QStringLiteral("/oversized.md");
    QVERIFY(writeTextFile(mdPath, QStringLiteral(
                                     "# 超大测试\n\n"
                                     "![合法](photo.png)\n\n"
                                     "![单边超限](huge-edge.png)\n\n"
                                     "![像素超限](huge-pixels.png)\n\n"
                                     "![文件超限](sparse-large.png)\n")));

    DocumentTab tab;
    tab.resize(960, 700);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QElapsedTimer elapsed;
    elapsed.start();
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("[图片已阻止")), 3000);
    QVERIFY2(elapsed.elapsed() < 5000, qPrintable(QStringLiteral("oversized rejection took %1ms").arg(elapsed.elapsed())));

    const QString plain = tab.preview()->toPlainText();
    QCOMPARE(plain.count(QStringLiteral("[图片已阻止：")), 3);
    QVERIFY(plain.contains(QStringLiteral("图片超出大小或像素上限")));
    QVERIFY(plain.contains(QStringLiteral("图片超过 20MB 上限")));
    const QVector<QString> names = previewImageNames(tab);
    QCOMPARE(names.size(), 1);
    QCOMPARE(names.first(), QStringLiteral("photo.png"));

    QTextDocument* doc = tab.preview()->document();
    QVERIFY(!doc->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("photo.png")))
                 .value<QImage>()
                 .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("huge-edge.png")))
                .value<QImage>()
                .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("huge-pixels.png")))
                .value<QImage>()
                .isNull());
    QVERIFY(doc->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("sparse-large.png")))
                .value<QImage>()
                .isNull());
}

void TestDocumentTab::localImageViewerEnforcesSecurityBoundary()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString docDir = root.path() + QStringLiteral("/doc");
    const QString outsideDir = root.path() + QStringLiteral("/outside");
    QVERIFY(QDir().mkpath(docDir));
    QVERIFY(QDir().mkpath(outsideDir));

    const QString photoPath = docDir + QStringLiteral("/photo.png");
    QVERIFY(savePng(photoPath, QSize(32, 24)));
    const QString outsidePath = outsideDir + QStringLiteral("/outside.png");
    QVERIFY(savePng(outsidePath, QSize(16, 16)));
    const QString linkPath = docDir + QStringLiteral("/escape-link.png");
    QFile::remove(linkPath);
    QVERIFY(QFile::link(outsidePath, linkPath));
    const QString svgPath = docDir + QStringLiteral("/icon.svg");
    QVERIFY(writeTextFile(svgPath, QStringLiteral(
                                      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\"/>")));
    const QString hugeEdgePath = docDir + QStringLiteral("/huge-edge.png");
    QVERIFY(writePngWithHeaderSize(hugeEdgePath, 20000, 64));
    const QString sparsePath = docDir + QStringLiteral("/sparse-large.png");
    QVERIFY(writeSparseOversizedPng(sparsePath));

    const QString mdPath = docDir + QStringLiteral("/viewer.md");
    QVERIFY(writeTextFile(mdPath, QStringLiteral("# 查看器测试\n\n![图片](photo.png)\n")));

    DocumentTab tab;
    tab.resize(960, 700);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("查看器测试")), 3000);

    auto invokeLocal = [&tab](const QString& rawSrc) -> bool {
        const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(rawSrc));
        return QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                         Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-view://local/") + encoded)));
    };
    auto closeViewer = [&tab]() -> bool {
        ImageViewerDialog* viewer = tab.findChild<ImageViewerDialog*>();
        if (!viewer) {
            return false;
        }
        viewer->close();
        return true;
    };

    QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);

    // 合法相对路径
    QVERIFY(invokeLocal(QStringLiteral("photo.png")));
    ImageViewerDialog* viewer = tab.findChild<ImageViewerDialog*>();
    QTRY_VERIFY_WITH_TIMEOUT((viewer = tab.findChild<ImageViewerDialog*>()) != nullptr, 2000);
    QVERIFY(!viewer->image().isNull());
    QCOMPARE(viewer->image().size(), QSize(32, 24));
    QCOMPARE(viewer->windowTitle(), QStringLiteral("photo.png"));
    QVERIFY(closeViewer());
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    // 合法：由预览包装链接生成的文档目录内绝对路径（percent-encoded）
    QVERIFY(invokeLocal(QFileInfo(photoPath).absoluteFilePath()));
    QTRY_VERIFY_WITH_TIMEOUT((viewer = tab.findChild<ImageViewerDialog*>()) != nullptr, 2000);
    QCOMPARE(viewer->image().size(), QSize(32, 24));
    QVERIFY(closeViewer());
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    auto rejected = [&](const QString& rawSrc) -> bool {
        statusSpy.clear();
        if (!invokeLocal(rawSrc)) {
            return false;
        }
        QCoreApplication::processEvents();
        if (tab.findChild<ImageViewerDialog*>() != nullptr) {
            return false;
        }
        if (statusSpy.isEmpty()) {
            return false;
        }
        return statusSpy.first().at(0).toString().startsWith(QStringLiteral("无法打开图片"));
    };

    QVERIFY2(rejected(QFileInfo(outsidePath).absoluteFilePath()), "external absolute path");
    QVERIFY2(rejected(QStringLiteral("../outside/outside.png")), "traversal path");
    QVERIFY2(rejected(QStringLiteral("escape-link.png")), "symlink escape");
    QVERIFY2(rejected(QStringLiteral("icon.svg")), "svg format");
    QVERIFY2(rejected(QStringLiteral("missing-image.png")), "missing image");
    QVERIFY2(rejected(QStringLiteral("huge-edge.png")), "huge pixel header");
    QVERIFY2(rejected(QStringLiteral("sparse-large.png")), "over 20MB sparse file");
}

void TestDocumentTab::previewRendersMathAndDegradesSafely()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral(
        "# 数学公式预览\n\n"
        "## 工作目标\n\n"
        "行内公式 $a^2 + b^2 = c^2$ 与中文 $\\text{中文公式}$。\n\n"
        "$$\n\\sum_{i=1}^{n} i = \\frac{n(n+1)}{2}\n$$\n\n"
        "$$\n\\begin{bmatrix} a_{11} & a_{12} \\\\ a_{21} & a_{22} \\end{bmatrix}\n$$\n\n"
        "坏公式 $\\newcommand{\\bad}{\\bad}\\bad$ 应降级保留原文。\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("应降级保留原文")),
                             5000);

    // 行内、中文、展示（求和）、矩阵共 4 条合法公式应生成内部资源；坏公式保留原始文字不生成图片
    const QVector<QString> mathNames = previewMathImageNames(tab);
    QVERIFY2(mathNames.size() == 4,
             qPrintable(QStringLiteral("math image count=%1").arg(mathNames.size())));
    QTextDocument* doc = tab.preview()->document();
    int maxWidth = 0;
    int maxHeight = 0;
    for (const QString& name : mathNames) {
        const QImage image = doc->resource(QTextDocument::ImageResource, QUrl(name)).value<QImage>();
        QVERIFY2(!image.isNull(), qPrintable(QStringLiteral("缺少数学资源：") + name));
        QVERIFY(image.width() > 4 && image.height() > 4);
        QVERIFY2(opaquePixelCount(image) > 10, qPrintable(QStringLiteral("空白公式图：") + name));
        maxWidth = qMax(maxWidth, image.width());
        maxHeight = qMax(maxHeight, image.height());
    }
    QVERIFY2(maxWidth >= 40, qPrintable(QStringLiteral("maxWidth=%1").arg(maxWidth)));
    QVERIFY2(maxHeight >= 12, qPrintable(QStringLiteral("maxHeight=%1").arg(maxHeight)));

    const QString html = tab.preview()->toHtml();
    QVERIFY(html.contains(QStringLiteral("qingmo-math://")));
    QVERIFY(!html.contains(QStringLiteral("[图片已阻止")));

    const QString plain = tab.preview()->toPlainText();
    QVERIFY(plain.contains(QStringLiteral("行内公式")));
    QVERIFY(plain.contains(QStringLiteral("坏公式")));
    QVERIFY(plain.contains(QStringLiteral("newcommand")));
    maybeSaveShot(tab, QStringLiteral("documenttab_math_simple.png"));

    // 公文主题：自动编号 + 首行缩进与数学公式共存
    tab.setTheme(makeThemeById(QStringLiteral("gongwen")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("一、工作目标")), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(previewMathImageNames(tab).size() == 4, 3000);
    QTest::qWait(50);
    maybeSaveShot(tab, QStringLiteral("documenttab_math_gongwen.png"));
}

void TestDocumentTab::previewMathUpdatesOnThemeAndResize()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral(
        "# 数学主题\n\n"
        "行内公式 $e^{i\\pi}+1=0$ 与展示公式：\n\n"
        "$$\n\\int_0^1 x^2\\,\\mathrm{d}x = \\frac{1}{3}\n$$\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("数学主题")), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!previewMathImageNames(tab).isEmpty(), 5000);

    const Theme simple = tab.theme();
    const QVector<QString> lightNames = previewMathImageNames(tab);
    QVERIFY(lightNames.size() >= 2);
    const QImage lightImage = tab.preview()->document()
                                  ->resource(QTextDocument::ImageResource, QUrl(lightNames.first()))
                                  .value<QImage>();
    QVERIFY(!lightImage.isNull());
    QVERIFY2(imageContainsColorNear(lightImage, simple.previewText),
             "浅色主题公式图应使用主题正文文字色");
    maybeSaveShot(tab, QStringLiteral("documenttab_math_light.png"));

    // 切换深色主题：含公式图片的预览不能只就地换色，必须按新主题重新生成
    const Theme ink = makeThemeById(QStringLiteral("ink"));
    tab.setTheme(ink, true);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        const QVector<QString> names = previewMathImageNames(tab);
        return !names.isEmpty() && names != lightNames;
    }()), 5000);
    const QVector<QString> darkNames = previewMathImageNames(tab);
    const QImage darkImage = tab.preview()->document()
                                 ->resource(QTextDocument::ImageResource, QUrl(darkNames.first()))
                                 .value<QImage>();
    QVERIFY(!darkImage.isNull());
    QVERIFY2(opaquePixelCount(darkImage) > 10, "深色主题公式图不应为空");
    QVERIFY2(imageContainsColorNear(darkImage, ink.previewText),
             "深色主题公式图应使用新主题正文文字色");
    maybeSaveShot(tab, QStringLiteral("documenttab_math_ink.png"));

    // 列宽变化（视口变窄超过阈值）应重新生成公式图片以适配新最大宽度
    tab.setTheme(simple, true);
    QTRY_VERIFY_WITH_TIMEOUT(!previewMathImageNames(tab).isEmpty(), 5000);
    const QVector<QString> beforeResize = previewMathImageNames(tab);
    tab.resize(520, 650);
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        const QVector<QString> names = previewMathImageNames(tab);
        return !names.isEmpty() && names != beforeResize;
    }()), 5000);
    const QVector<QString> afterResize = previewMathImageNames(tab);
    for (const QString& name : afterResize) {
        const QImage image = tab.preview()->document()
                                 ->resource(QTextDocument::ImageResource, QUrl(name))
                                 .value<QImage>();
        QVERIFY2(!image.isNull(), qPrintable(name));
    }
}

void TestDocumentTab::previewMathIncrementalChunkPath()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QString md = QStringLiteral("开头公式 $a^2 + b^2 = c^2$。\n\n");
    int index = 0;
    while (md.size() <= DocumentTab::kSyncPreviewMaxChars + 4096 && index < 4000) {
        md += QStringLiteral(
                  "增量分块第 %1 段：本段用于填充预览字符并验证分块渲染路径下数学公式替换与资源注册保持正常。\n\n")
                  .arg(index++);
    }
    md += QStringLiteral("$$\n\\sum_{k=1}^{n} k^2\n$$\n\n增量末尾标记\n");
    QVERIFY(md.size() > DocumentTab::kSyncPreviewMaxChars);

    tab.setUntitledText(md);
    QVERIFY(tab.editor()->document()->characterCount() > DocumentTab::kSyncPreviewMaxChars);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("增量末尾标记")),
                             15000);
    QTRY_VERIFY_WITH_TIMEOUT(previewMathImageNames(tab).size() >= 2, 3000);

    const QVector<QString> mathNames = previewMathImageNames(tab);
    QVERIFY2(mathNames.size() == 2,
             qPrintable(QStringLiteral("incremental math image count=%1").arg(mathNames.size())));
    QTextDocument* doc = tab.preview()->document();
    for (const QString& name : mathNames) {
        const QImage image = doc->resource(QTextDocument::ImageResource, QUrl(name)).value<QImage>();
        QVERIFY2(!image.isNull(), qPrintable(QStringLiteral("增量路径缺少数学资源：") + name));
        QVERIFY2(opaquePixelCount(image) > 10, qPrintable(QStringLiteral("增量公式图为空：") + name));
    }
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("开头公式")));
}

void TestDocumentTab::previewThemeStructureMatchesSharedTransform()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral(
        "# 标题\n\n"
        "## 工作目标\n\n"
        "### 小节\n\n"
        "正文段落内容。\n\n"
        "> 引用内容\n\n"
        "```cpp\n"
        "int answer = 42;\n"
        "```\n\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n");
    auto walkTables = [&tab](const std::function<void(QTextTable*)>& visit) {
        std::function<void(QTextFrame*)> walk = [&](QTextFrame* frame) {
            for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
                QTextFrame* child = it.currentFrame();
                if (!child) {
                    continue;
                }
                if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                    visit(table);
                }
                walk(child);
            }
        };
        walk(tab.preview()->document()->rootFrame());
    };
    auto findCodeTable = [&walkTables]() -> QTextTable* {
        QTextTable* found = nullptr;
        walkTables([&found](QTextTable* table) {
            if (found || table->rows() != 1 || table->columns() != 1) {
                return;
            }
            if (table->cellAt(0, 0).firstCursorPosition().block().text().contains(
                    QStringLiteral("int answer"))) {
                found = table;
            }
        });
        return found;
    };

    // 公文：自动编号、首行缩进、全宽表格与代码块表格格式
    tab.setTheme(makeThemeById(QStringLiteral("gongwen")), true);
    tab.setUntitledText(md);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("一、工作目标")), 3000);
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("（一）小节")));
    bool foundIndent = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("正文段落内容")) && b.blockFormat().textIndent() > 1.0) {
            foundIndent = true;
        }
    }
    QVERIFY(foundIndent);
    bool foundFullWidthTable = false;
    walkTables([&foundFullWidthTable](QTextTable* table) {
        if (table->rows() == 2 && table->columns() == 2
            && table->format().width().type() == QTextLength::PercentageLength
            && qAbs(table->format().width().value(100.0) - 100.0) < 0.5) {
            foundFullWidthTable = true;
        }
    });
    QVERIFY(foundFullWidthTable);
    QTextTable* gongwenCode = findCodeTable();
    QVERIFY(gongwenCode != nullptr);
    QVERIFY(gongwenCode->format().property(DocumentTab::kPreviewCodeBlockTableProperty).toBool());
    const QTextTableCellFormat gongwenCell = gongwenCode->cellAt(0, 0).format().toTableCellFormat();
    QVERIFY(gongwenCell.topBorder() >= 1.0);
    QCOMPARE(gongwenCell.topBorderBrush().color(), QColor(QStringLiteral("#d9d6d0")));
    QCOMPARE(gongwenCell.background().color(), QColor(QStringLiteral("#f6f5f2")));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("引用内容")));
    maybeSaveShot(tab, QStringLiteral("documenttab_theme_gongwen.png"));

    // Lapis：二级标题胶囊（蓝底白字），无公文自动编号
    tab.setTheme(makeThemeById(QStringLiteral("lapis")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("工作目标"))
                                 && !tab.preview()->toPlainText().contains(QStringLiteral("一、工作目标")),
                             3000);
    bool foundPill = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() != 2) {
            continue;
        }
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat cf = it.fragment().charFormat();
            if (cf.background().style() != Qt::NoBrush
                && cf.background().color() == QColor(QStringLiteral("#4870ac"))
                && cf.foreground().color() == QColor(QStringLiteral("#ffffff"))) {
                foundPill = true;
            }
        }
    }
    QVERIFY(foundPill);
    maybeSaveShot(tab, QStringLiteral("documenttab_theme_lapis.png"));

    // Purple：标题字号修正、h2 竖条/h1 短横线表格、代码块圆角与边框
    tab.setTheme(makeThemeById(QStringLiteral("purple")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("工作目标")), 3000);
    bool foundHeading = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() == 2 && b.text().contains(QStringLiteral("工作目标"))) {
            foundHeading = true;
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat cf = it.fragment().charFormat();
                QVERIFY(!cf.hasProperty(QTextFormat::FontSizeAdjustment));
                QVERIFY(cf.fontPointSize() > 12.0);
            }
        }
    }
    QVERIFY(foundHeading);
    bool foundPurpleBar = false;
    walkTables([&foundPurpleBar](QTextTable* table) {
        for (int r = 0; r < table->rows() && !foundPurpleBar; ++r) {
            for (int c = 0; c < table->columns(); ++c) {
                const QTextCharFormat cf = table->cellAt(r, c).format();
                if (cf.background().style() != Qt::NoBrush
                    && cf.background().color() == QColor(QStringLiteral("#8064a9"))) {
                    foundPurpleBar = true;
                    break;
                }
            }
        }
    });
    QVERIFY(foundPurpleBar);
    QTextTable* purpleCode = findCodeTable();
    QVERIFY(purpleCode != nullptr);
    QCOMPARE(purpleCode->format().property(DocumentTab::kPreviewCodeBlockRadiusProperty).toInt(), 5);
    const QTextTableCellFormat purpleCell = purpleCode->cellAt(0, 0).format().toTableCellFormat();
    QVERIFY(purpleCell.topBorder() >= 1.0);
    QCOMPARE(purpleCell.topBorderBrush().color(), QColor(QStringLiteral("#e7e7e7")));
    QCOMPARE(purpleCell.background().color(), QColor(QStringLiteral("#fdfdfd")));
    maybeSaveShot(tab, QStringLiteral("documenttab_theme_purple.png"));

    // 切回简约：公文编号与首行缩进消失
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("工作目标"))
                                 && !tab.preview()->toPlainText().contains(QStringLiteral("一、工作目标")),
                             3000);
    bool stillIndent = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("正文段落内容")) && b.blockFormat().textIndent() > 1.0) {
            stillIndent = true;
        }
    }
    QVERIFY(!stillIndent);
}

void TestDocumentTab::appearanceSettingsApplyAndReset()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QVERIFY(tab.appearanceSettings().isDefault());
    tab.setUntitledText(QStringLiteral(
        "# 外观标题\n\n正文段落内容用于验证字体族与行距 CSS。\n\n- 列表项\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("正文段落内容")),
                             3000);
    QVERIFY(qAbs(tab.preview()->document()->documentMargin() - 30.0) < 0.01);
    const QString defaultCss = tab.preview()->document()->defaultStyleSheet();
    QVERIFY(defaultCss.contains(QStringLiteral("Noto Sans CJK SC")));
    QVERIFY(!defaultCss.contains(QStringLiteral("line-height: 180%")));

    AppearanceSettings settings;
    settings.fontFamily = QStringLiteral("DejaVu Sans");
    settings.lineHeight = 1.8;
    settings.pageMarginPx = 48;
    settings.customCss = QStringLiteral(
        "p { color: #123456; } @import url(http://evil.example/x.css); "
        "body { background-color: #ffeecc; }");
    tab.setAppearanceSettings(settings);
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.preview()->document()->defaultStyleSheet().contains(QStringLiteral("line-height: 180%;")),
        3000);
    const QString css = tab.preview()->document()->defaultStyleSheet();
    QVERIFY(css.contains(QStringLiteral("font-family: \"DejaVu Sans\";")));
    QVERIFY(css.contains(QStringLiteral("line-height: 180%;")));
    QVERIFY(css.contains(QStringLiteral("padding: 48px;")));
    QVERIFY(css.contains(QStringLiteral("color: #123456;")));
    QVERIFY(css.contains(QStringLiteral("background-color: #ffeecc;")));
    QVERIFY(!css.contains(QStringLiteral("@import")));
    QVERIFY(!css.contains(QStringLiteral("evil.example")));
    QVERIFY(qAbs(tab.preview()->document()->documentMargin() - 48.0) < 0.01);
    QVERIFY(tab.preview()->document()->toHtml().contains(QStringLiteral("DejaVu Sans")));
    QVERIFY(!tab.appearanceSettings().customCss.contains(QStringLiteral("@import")));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("正文段落内容")));

    // 显式 0 页边距
    AppearanceSettings zero;
    zero.pageMarginPx = 0;
    tab.setAppearanceSettings(zero);
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(tab.preview()->document()->documentMargin()) < 0.01, 3000);
    const QString zeroCss = tab.preview()->document()->defaultStyleSheet();
    QVERIFY(zeroCss.contains(QStringLiteral("padding: 0px;")));
    QVERIFY(!zeroCss.contains(QStringLiteral("line-height: 180%")));

    // 回退主题默认（30px、主题字体与 CSS）
    tab.setAppearanceSettings(AppearanceSettings());
    QTRY_VERIFY_WITH_TIMEOUT(
        qAbs(tab.preview()->document()->documentMargin() - 30.0) < 0.01, 3000);
    const QString resetCss = tab.preview()->document()->defaultStyleSheet();
    QVERIFY(!resetCss.contains(QStringLiteral("color: #123456")));
    QVERIFY(resetCss.contains(QStringLiteral("Noto Sans CJK SC")));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("正文段落内容")));
}

void TestDocumentTab::appearanceSettingsThemeSwitchKeepsAppearance()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    AppearanceSettings settings;
    settings.fontFamily = QStringLiteral("DejaVu Serif");
    settings.lineHeight = 1.6;
    settings.pageMarginPx = 42;
    settings.customCss = QStringLiteral("p { color: #336699; }");
    tab.setAppearanceSettings(settings);
    tab.setUntitledText(QStringLiteral("## 标题\n\n切换主题后仍保留外观。\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("切换主题后仍保留外观")),
                             3000);

    tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.preview()->document()->defaultStyleSheet().contains(QStringLiteral("DejaVu Serif")),
        3000);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("切换主题后仍保留外观")),
                             3000);
    const QString css = tab.preview()->document()->defaultStyleSheet();
    QVERIFY(css.contains(QStringLiteral("font-family: \"DejaVu Serif\";")));
    QVERIFY(css.contains(QStringLiteral("line-height: 160%;")));
    QVERIFY(css.contains(QStringLiteral("padding: 42px;")));
    QVERIFY(css.contains(QStringLiteral("color: #336699;")));
    QVERIFY(qAbs(tab.preview()->document()->documentMargin() - 42.0) < 0.01);
}

void TestDocumentTab::appearanceSettingsExportCssAndPdfMargin()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DocumentTab tab;
    QVERIFY(showTab(tab));
    AppearanceSettings settings;
    settings.fontFamily = QStringLiteral("DejaVu Sans");
    settings.lineHeight = 1.7;
    settings.pageMarginPx = 48;
    settings.customCss = QStringLiteral("p { color: #123456; }");
    tab.setAppearanceSettings(settings);
    tab.setUntitledText(QStringLiteral("# 导出标题\n\n导出测试正文。\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("导出测试正文")),
                             3000);

    const Theme& theme = tab.theme();
    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QLatin1Char('/'));
    ctx.css = theme.previewCss(tab.previewFontSize()) + QLatin1Char('\n')
        + appearanceCss(tab.appearanceSettings(), theme);
    ctx.title = QStringLiteral("外观导出");
    ctx.diagramStyle.background = theme.previewBg;
    ctx.diagramStyle.text = theme.previewText;
    ctx.diagramStyle.muted = theme.previewMuted;
    ctx.diagramStyle.accent = theme.accent;
    ctx.diagramStyle.border = theme.previewBorder;
    ctx.theme = &theme;
    ctx.themeFontPt = tab.previewFontSize();
    ctx.pageMarginPx = effectivePageMargin(tab.appearanceSettings(), theme, 30);
    QCOMPARE(ctx.pageMarginPx, 48);

    const QString md = tab.editor()->toPlainText();
    QString error;
    const QString htmlPath = dir.filePath(QStringLiteral("out.html"));
    QVERIFY2(exportHtml(md, ctx, htmlPath, &error), qPrintable(error));
    QFile htmlFile(htmlPath);
    QVERIFY(htmlFile.open(QIODevice::ReadOnly));
    const QString html = QString::fromUtf8(htmlFile.readAll());
    htmlFile.close();
    QVERIFY(html.contains(QStringLiteral("DejaVu Sans")));
    QVERIFY(html.contains(QStringLiteral("line-height: 170%")));
    QVERIFY(html.contains(QStringLiteral("padding: 48px")));
    QVERIFY(html.contains(QStringLiteral("color: #123456")));

    // PDF 页边距应用：0 与 100 应生成不同版心内容且均为有效 PDF
    const QString pdf0Path = dir.filePath(QStringLiteral("margin0.pdf"));
    const QString pdf100Path = dir.filePath(QStringLiteral("margin100.pdf"));
    ExportContext pdfCtx = ctx;
    pdfCtx.pageMarginPx = 0;
    QVERIFY2(exportPdf(md, pdfCtx, pdf0Path, &error), qPrintable(error));
    pdfCtx.pageMarginPx = 100;
    QVERIFY2(exportPdf(md, pdfCtx, pdf100Path, &error), qPrintable(error));
    QFile pdf0(pdf0Path);
    QFile pdf100(pdf100Path);
    QVERIFY(pdf0.open(QIODevice::ReadOnly));
    QVERIFY(pdf100.open(QIODevice::ReadOnly));
    const QByteArray bytes0 = pdf0.readAll();
    const QByteArray bytes100 = pdf100.readAll();
    QVERIFY(bytes0.startsWith("%PDF-"));
    QVERIFY(bytes100.startsWith("%PDF-"));
    QVERIFY(bytes0 != bytes100);
}

void TestDocumentTab::embedPreviewExpandsNotesBlocksAndFailsSafely()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).absolutePath();
    const QString targetPath = root + QStringLiteral("/target.md");
    const QString nestedPath = root + QStringLiteral("/nested.md");
    const QString cycleAPath = root + QStringLiteral("/cycle-a.md");
    const QString cycleBPath = root + QStringLiteral("/cycle-b.md");
    const QString mainPath = root + QStringLiteral("/main.md");
    QVERIFY(writeTextFile(targetPath, QStringLiteral(
        "# 目标笔记\n\n"
        "目标正文唯一标记 ALPHA_TARGET_BODY。脚注引用[^t1]。\n\n"
        "[^t1]: 嵌入脚注内容。\n\n"
        "## 章节一\n\n"
        "章节内容唯一标记 BETA_SECTION。\n\n"
        "- [ ] 嵌入任务\n"
        "- [x] 嵌入已完成\n\n"
        "块段落内容唯一标记 GAMMA_BLOCK。 ^block-1\n")));
    QVERIFY(writeTextFile(nestedPath, QStringLiteral(
        "# 嵌套笔记\n\n"
        "嵌套目标内容 NESTED_UNIQUE。\n\n"
        "![[target#章节一]]\n")));
    QVERIFY(writeTextFile(cycleAPath, QStringLiteral(
        "# 循环 A\n\n循环A内容。\n\n![[cycle-b]]\n")));
    QVERIFY(writeTextFile(cycleBPath, QStringLiteral(
        "# 循环 B\n\n循环B内容。\n\n![[cycle-a]]\n")));
    QVERIFY(writeTextFile(mainPath, QStringLiteral(
        "# 主笔记\n\n"
        "结尾块内容 MAIN_BLOCK。 ^main-block\n\n"
        "![[#同文档章节]]\n\n"
        "![[target]]\n\n"
        "![[target#章节一]]\n\n"
        "![[target#^block-1]]\n\n"
        "![[nested]]\n\n"
        "![[cycle-a]]\n\n"
        "![[missing-note]]\n\n"
        "行内文本 ![[target#章节一]] 尾巴文字。\n\n"
        "## 同文档章节\n\n"
        "同文档章节内容 SAME_DOC_SECTION。\n\n"
        "- [ ] 同文档任务\n\n"
        "!((main-block))\n\n"
        "开头段落 FIRST_PARA。\n\n"
        "- [ ] 主任务一\n"
        "- [ ] 主任务二\n\n"
        "主文档脚注引用[^m1]。\n\n"
        "[^m1]: 主文档脚注内容。\n")));

    WorkspaceIndex index(root);
    QVERIFY(index.snapshot().notes.size() >= 5);

    DocumentTab tab;
    QVERIFY(showTab(tab));
    QString error;
    QVERIFY2(tab.loadFile(mainPath, &error), qPrintable(error));
    tab.setWorkspaceIndex(&index);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("ALPHA_TARGET_BODY")),
                             5000);

    const QString previewText = tab.preview()->toPlainText();
    QVERIFY(previewText.contains(QStringLiteral("嵌入")));
    QVERIFY(previewText.contains(QStringLiteral("BETA_SECTION")));
    QVERIFY(previewText.contains(QStringLiteral("GAMMA_BLOCK")));
    QVERIFY(previewText.contains(QStringLiteral("NESTED_UNIQUE")));
    QVERIFY(previewText.contains(QStringLiteral("SAME_DOC_SECTION")));
    QVERIFY(previewText.contains(QStringLiteral("MAIN_BLOCK")));
    QVERIFY(previewText.contains(QStringLiteral("FIRST_PARA")));
    QVERIFY(previewText.contains(QStringLiteral("行内文本")));
    QVERIFY(previewText.contains(QStringLiteral("尾巴文字")));
    QVERIFY(previewText.contains(QStringLiteral("嵌入未找到")));
    QVERIFY(previewText.contains(QStringLiteral("missing-note")));
    QVERIFY(previewText.contains(QStringLiteral("循环")));
    QVERIFY(previewText.contains(QStringLiteral("嵌入任务")));
    QVERIFY(previewText.contains(QStringLiteral("主文档脚注内容")));
    QVERIFY(previewText.contains(QStringLiteral("嵌入脚注内容")));

    // 嵌入内容中的任务标记改为普通文本，不产生额外 qingmo-task 链接；
    // 主文档 3 个任务复选框仍按源码行顺序映射
    int taskLinkCount = 0;
    for (QTextBlock block = tab.preview()->document()->begin(); block.isValid();
         block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            if (it.fragment().charFormat().anchorHref().startsWith(QStringLiteral("qingmo-task://"))) {
                ++taskLinkCount;
            }
        }
    }
    QCOMPARE(taskLinkCount, 3);

    auto findSourceLine = [&tab](const QString& needle) {
        for (QTextBlock block = tab.editor()->document()->begin(); block.isValid();
             block = block.next()) {
            if (block.text().contains(needle)) {
                return block.blockNumber();
            }
        }
        return -1;
    };
    const int sameTaskLine = findSourceLine(QStringLiteral("同文档任务"));
    const int mainTaskLine = findSourceLine(QStringLiteral("主任务一"));
    QVERIFY(sameTaskLine >= 0);
    QVERIFY(mainTaskLine >= 0);
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-task://0")))));
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.editor()->document()->findBlockByNumber(sameTaskLine).text().contains(QStringLiteral("[x]")),
        3000);
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-task://1")))));
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.editor()->document()->findBlockByNumber(mainTaskLine).text().contains(QStringLiteral("[x]")),
        3000);

    // 关闭嵌入预览后恢复原语法显示
    tab.setEmbedPreviewEnabled(false);
    QTRY_VERIFY_WITH_TIMEOUT(
        !tab.preview()->toPlainText().contains(QStringLiteral("ALPHA_TARGET_BODY")), 3000);
    tab.setEmbedPreviewEnabled(true);
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.preview()->toPlainText().contains(QStringLiteral("ALPHA_TARGET_BODY")), 3000);

    // 无索引、未命名文档不展开，保持原语法
    DocumentTab plain;
    QVERIFY(showTab(plain));
    plain.setUntitledText(QStringLiteral("![[target]] 与 ![[target#章节一]]"));
    QTRY_VERIFY_WITH_TIMEOUT(plain.preview()->toPlainText().contains(QStringLiteral("target")), 3000);
    QVERIFY(!plain.preview()->toPlainText().contains(QStringLiteral("嵌入")));
    QVERIFY(!plain.preview()->toPlainText().contains(QStringLiteral("ALPHA_TARGET_BODY")));
    plain.setWorkspaceIndex(&index);
    QCoreApplication::processEvents();
    QVERIFY(!plain.preview()->toPlainText().contains(QStringLiteral("ALPHA_TARGET_BODY")));
    QVERIFY(!plain.preview()->toPlainText().contains(QStringLiteral("嵌入")));
}

void TestDocumentTab::embedPreviewSkipsCodeAndKeepsTaskMapping()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).absolutePath();
    QVERIFY(writeTextFile(root + QStringLiteral("/target.md"), QStringLiteral(
        "# 目标\n\n目标正文 ALPHA_TARGET_BODY。\n\n## 章节一\n\n章节内容 BETA_SECTION。\n")));
    const QString codePath = root + QStringLiteral("/code.md");
    QVERIFY(writeTextFile(codePath, QStringLiteral(
        "# 代码测试\n\n"
        "```markdown\n"
        "![[target]]\n"
        "![[target#章节一]]\n"
        "```\n\n"
        "行内代码 `![[target]]` 保留。\n\n"
        "    ![[target]]\n\n"
        "$$ ![[target]] $$\n\n"
        "<!-- ![[target]] -->\n\n"
        "正文结束。\n")));

    WorkspaceIndex index(root);
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QString error;
    QVERIFY2(tab.loadFile(codePath, &error), qPrintable(error));
    tab.setWorkspaceIndex(&index);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("正文结束")), 3000);
    const QString previewText = tab.preview()->toPlainText();
    QVERIFY(previewText.contains(QStringLiteral("![[target]]")));
    QVERIFY(!previewText.contains(QStringLiteral("ALPHA_TARGET_BODY")));
    QVERIFY(!previewText.contains(QStringLiteral("BETA_SECTION")));
    QVERIFY(!previewText.contains(QStringLiteral("嵌入")));
}

void TestDocumentTab::embedPreviewIncrementalChunkPath()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).absolutePath();
    QVERIFY(writeTextFile(root + QStringLiteral("/target.md"), QStringLiteral(
        "# 目标\n\n增量嵌入标记 INCREMENTAL_EMBED_TARGET。\n")));
    QString md = QStringLiteral("# 增量嵌入测试\n\n开头段落。\n\n![[target]]\n\n");
    int index = 0;
    while (md.size() <= DocumentTab::kSyncPreviewMaxChars + 4096 && index < 4000) {
        md += QStringLiteral(
                  "增量分块第 %1 段：本段用于填充预览字符并验证嵌入预处理在分块渲染路径下正常生效。\n\n")
                  .arg(index++);
    }
    md += QStringLiteral("增量末尾标记。\n");
    QVERIFY(md.size() > DocumentTab::kSyncPreviewMaxChars);
    const QString mainPath = root + QStringLiteral("/main.md");
    QVERIFY(writeTextFile(mainPath, md));

    WorkspaceIndex indexObj(root);
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QString error;
    QVERIFY2(tab.loadFile(mainPath, &error), qPrintable(error));
    tab.setWorkspaceIndex(&indexObj);
    QVERIFY(tab.editor()->document()->characterCount() > DocumentTab::kSyncPreviewMaxChars);
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.preview()->toPlainText().contains(QStringLiteral("增量末尾标记")), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.preview()->toPlainText().contains(QStringLiteral("INCREMENTAL_EMBED_TARGET")), 5000);
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("嵌入")));
}

void TestDocumentTab::previewHidesFrontMatterWhileKeepingSourceAndOutline()
{
    const QString md = QStringLiteral(
        "---\n"
        "title: FM_SECRET_TITLE\n"
        "tags: [a, b]\n"
        "---\n\n"
        "# 正文标题\n\n"
        "预览正文 FM_BODY_TEXT。\n\n"
        "## 小节\n\n"
        "小节内容。\n");

    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(md);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("FM_BODY_TEXT")),
                             3000);
    const QString previewText = tab.preview()->toPlainText();
    QVERIFY2(previewText.trimmed().startsWith(QStringLiteral("正文标题")),
             qPrintable(previewText.left(80)));
    QVERIFY(!previewText.contains(QStringLiteral("FM_SECRET_TITLE")));
    QVERIFY(!previewText.contains(QStringLiteral("tags:")));
    QVERIFY(previewText.contains(QStringLiteral("小节内容")));

    // 源文保持不变（含 front matter 与行号），大纲提取的行号仍指向源码真实行。
    QCOMPARE(tab.editor()->toPlainText(), md);
    const QVector<Heading> headings = extractHeadings(tab.editor()->toPlainText());
    QCOMPARE(headings.size(), 2);
    QCOMPARE(headings.at(0).text, QStringLiteral("正文标题"));
    QCOMPARE(headings.at(0).level, 1);
    QCOMPARE(headings.at(0).line, 5);
    QCOMPARE(headings.at(1).text, QStringLiteral("小节"));
    QCOMPARE(headings.at(1).line, 9);

    // 预览首块应为标题而不是分隔线/元数据段落。
    QTextDocument* doc = tab.preview()->document();
    bool foundHeading = false;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.text().trimmed().isEmpty()) {
            continue;
        }
        QVERIFY2(!b.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth),
                 "预览不应把 front matter 渲染为分隔线");
        QCOMPARE(b.blockFormat().headingLevel(), 1);
        QVERIFY(b.text().contains(QStringLiteral("正文标题")));
        foundHeading = true;
        break;
    }
    QVERIFY(foundHeading);
}

void TestDocumentTab::incrementalPreviewDefersMathRendering()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));

    // 构造 >64K 的大量公式文档：增量路径应逐块渲染公式并让出事件循环，而不是一次性同步渲染全部公式
    QString md;
    md.reserve(120 * 1024);
    for (int i = 0; i < 2200; ++i) {
        md += QStringLiteral("段落 %1：含公式 $x^2 + y^2 = z^2$ 的增量预览内容。").arg(i);
        if (i % 100 == 0) {
            md += QStringLiteral(" 独立公式 $a_{%1}$").arg(i);
        }
        md += QStringLiteral("\n\n");
    }
    md += QStringLiteral("```mermaid\ngraph TD\n  A[开始] --> B[结束]\n```\n");
    QVERIFY(md.size() > DocumentTab::kSyncPreviewMaxChars);

    QElapsedTimer clock;
    clock.start();
    qint64 lastTick = clock.elapsed();
    qint64 maxGap = 0;
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, this, [&]() {
        const qint64 now = clock.elapsed();
        maxGap = qMax(maxGap, now - lastTick);
        lastTick = now;
        ++ticks;
    });
    heartbeat.start();

    tab.setUntitledText(md);
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(tab.isPreviewRendering(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
    heartbeat.stop();
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("段落 2199")), 10000);
    QVERIFY(!tab.preview()->toPlainText().contains(QStringLiteral("已暂停自动预览")));

    const QVector<QString> mathNames = previewMathImageNames(tab);
    QVERIFY2(mathNames.size() >= 1000, qPrintable(QStringLiteral("math images=%1").arg(mathNames.size())));
    // 相同公式复用 mathCache_，资源以同一 qingmo-math:// URL 注册且可解析
    const QImage mathImage = tab.preview()->document()
                                 ->resource(QTextDocument::ImageResource, QUrl(mathNames.first()))
                                 .value<QImage>();
    QVERIFY(!mathImage.isNull());
    bool hasDiagram = false;
    for (const QString& name : previewImageNames(tab)) {
        if (QUrl(name).scheme() == QLatin1String("qingmo-diagram")) {
            hasDiagram = true;
            break;
        }
    }
    QVERIFY2(hasDiagram, "增量分块路径中的 Mermaid 图表应保留并注册资源");
    QVERIFY2(ticks >= 3, qPrintable(QStringLiteral("ticks=%1").arg(ticks)));
    QVERIFY2(maxGap < 500,
             qPrintable(QStringLiteral("incremental math build blocked UI %1 ms (ticks=%2)")
                            .arg(maxGap)
                            .arg(ticks)));
}

void TestDocumentTab::previewTocCalloutsAndSizedImages()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString docDir = root.path() + QStringLiteral("/doc");
    const QString outsideDir = root.path() + QStringLiteral("/outside");
    QVERIFY(QDir().mkpath(docDir));
    QVERIFY(QDir().mkpath(outsideDir));
    const QColor magenta(QStringLiteral("#ff00ff"));
    const QColor cyan(QStringLiteral("#00ffff"));
    const QString sizedPath = docDir + QStringLiteral("/sized.png");
    const QString widthOnlyPath = docDir + QStringLiteral("/widthonly.png");
    const QString outsidePath = outsideDir + QStringLiteral("/outside.png");
    QVERIFY(savePng(sizedPath, QSize(40, 30), magenta));
    QVERIFY(savePng(widthOnlyPath, QSize(30, 20), cyan));
    QVERIFY(savePng(outsidePath, QSize(20, 20), Qt::green));

    const QString mdPath = docDir + QStringLiteral("/images.md");
    QVERIFY(writeTextFile(mdPath, QStringLiteral(
        "# 图片尺寸\n\n"
        "![尺寸](sized.png =120x80)\n\n"
        "![仅宽](widthonly.png =90x)\n\n"
        "![越界](../outside/outside.png =120x80)\n")));

    DocumentTab tab;
    tab.resize(1000, 760);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("图片尺寸")), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("[图片已阻止")), 3000);
    const QString plain = tab.preview()->toPlainText();
    QVERIFY(plain.contains(QStringLiteral("仅允许文档目录内的图片")));
    const QString html = tab.preview()->toHtml();
    QVERIFY(html.contains(QStringLiteral("qingmo-view://local/sized.png")));
    QVERIFY(html.contains(QStringLiteral("qingmo-view://local/widthonly.png")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/../")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-size")));

    // 预览图片格式尺寸：=120x80 精确；=90x 仅设宽、高度由 Qt 按比例布局
    QTextDocument* doc = tab.preview()->document();
    bool foundSized = false;
    bool foundWidthOnly = false;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.charFormat().isImageFormat()) {
                continue;
            }
            const QTextImageFormat img = fragment.charFormat().toImageFormat();
            if (img.name() == QStringLiteral("sized.png")) {
                foundSized = true;
                QCOMPARE(qRound(img.width()), 120);
                QCOMPARE(qRound(img.height()), 80);
            } else if (img.name() == QStringLiteral("widthonly.png")) {
                foundWidthOnly = true;
                QCOMPARE(qRound(img.width()), 90);
            }
            QVERIFY(!img.name().contains(QStringLiteral("=")));
        }
    }
    QVERIFY(foundSized);
    QVERIFY(foundWidthOnly);

    // 预览像素宽度（实际渲染）：sized 120x80，widthonly 90x60（30x20 按比例）
    QCoreApplication::processEvents();
    QImage rendered = renderPreviewDocument(doc, QSize(900, 900));
    const QRect sizedBox = colorBoundingBox(rendered, magenta, 40);
    QVERIFY2(!sizedBox.isNull(), "预览未绘制 sized.png");
    QVERIFY2(qAbs(sizedBox.width() - 119) <= 4,
             qPrintable(QStringLiteral("sized width=%1").arg(sizedBox.width())));
    QVERIFY2(qAbs(sizedBox.height() - 79) <= 4,
             qPrintable(QStringLiteral("sized height=%1").arg(sizedBox.height())));
    const QRect widthBox = colorBoundingBox(rendered, cyan, 40);
    QVERIFY2(!widthBox.isNull(), "预览未绘制 widthonly.png");
    QVERIFY2(qAbs(widthBox.width() - 89) <= 4,
             qPrintable(QStringLiteral("widthonly width=%1").arg(widthBox.width())));
    QVERIFY2(qAbs(widthBox.height() - 59) <= 4,
             qPrintable(QStringLiteral("widthonly height=%1").arg(widthBox.height())));

    // 点击尺寸图片打开查看器：使用去掉尺寸后缀的原图路径
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-view://local/sized.png")))));
    ImageViewerDialog* viewer = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((viewer = tab.findChild<ImageViewerDialog*>()) != nullptr, 2000);
    QVERIFY(!viewer->image().isNull());
    QCOMPARE(viewer->image().size(), QSize(40, 30));
    QCOMPARE(viewer->windowTitle(), QStringLiteral("sized.png"));
    viewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    // ---- TOC + Callout（亮/暗主题） ----
    QString tocMd = QStringLiteral("[TOC]\n\n# 目录一\n\n");
    for (int i = 0; i < 30; ++i) {
        tocMd += QStringLiteral("填充段落 %1：用于撑开预览滚动区域的内容。\n\n").arg(i);
    }
    tocMd += QStringLiteral(
        "## 目录二\n\n"
        "> [!WARNING] 警告标题\n"
        "> 提示内容 **加粗** 与 [链接](https://example.com)\n\n"
        "```cpp\n"
        "int answer = 42; // 注释\n"
        "```\n");

    DocumentTab tab2;
    tab2.resize(1000, 760);
    tab2.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab2.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab2));
    tab2.setUntitledText(tocMd);
    QTRY_VERIFY_WITH_TIMEOUT(tab2.preview()->toPlainText().contains(QStringLiteral("警告标题")), 5000);
    const QString tocPlain = tab2.preview()->toPlainText();
    QVERIFY(tocPlain.contains(QStringLiteral("目录一")));
    QVERIFY(tocPlain.contains(QStringLiteral("目录二")));
    QVERIFY(!tocPlain.contains(QStringLiteral("[TOC]")));
    QVERIFY(tocPlain.contains(QStringLiteral("提示内容")));
    QVERIFY(tocPlain.contains(QStringLiteral("加粗")));
    QVERIFY(tocPlain.contains(QStringLiteral("int answer = 42; // 注释")));

    // 标题锚点与目录内部链接存在
    QTextDocument* tocDoc = tab2.preview()->document();
    bool hasTocLinkOne = false;
    bool hasTocLinkTwo = false;
    bool hasHeadingAnchorOne = false;
    bool hasHeadingAnchorTwo = false;
    for (QTextBlock b = tocDoc->begin(); b.isValid(); b = b.next()) {
        const QString text = b.text();
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) {
                continue;
            }
            const QTextCharFormat cf = fragment.charFormat();
            if (cf.anchorHref() == QStringLiteral("#目录一") && (text.contains(QStringLiteral("目录一")))) {
                hasTocLinkOne = true;
            }
            if (cf.anchorHref() == QStringLiteral("#目录二") && (text.contains(QStringLiteral("目录二")))) {
                hasTocLinkTwo = true;
            }
            for (const QString& name : cf.anchorNames()) {
                if (name == QStringLiteral("目录一")) {
                    hasHeadingAnchorOne = true;
                } else if (name == QStringLiteral("目录二")) {
                    hasHeadingAnchorTwo = true;
                }
            }
        }
    }
    QVERIFY2(hasTocLinkOne || hasTocLinkTwo, "目录内部链接缺失");
    QVERIFY2(hasHeadingAnchorOne && hasHeadingAnchorTwo, "标题锚点缺失");

    // 点击目录锚点滚动到标题
    const QByteArray encodedAnchor = QByteArray("#") + QUrl::toPercentEncoding(QStringLiteral("目录二"));
    QVERIFY(QMetaObject::invokeMethod(&tab2, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl::fromEncoded(encodedAnchor))));
    QTRY_VERIFY_WITH_TIMEOUT(tab2.preview()->verticalScrollBar()->value() > 0, 2000);

    // Callout 在 QTextDocument 中渲染为带左边框/底色/内边距的 1x1 表格卡片
    auto findCalloutCell = [](DocumentTab& t, const QString& needle) -> QTextTableCell {
        QTextTableCell result;
        std::function<void(QTextFrame*)> walk = [&](QTextFrame* frame) {
            for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
                QTextFrame* child = it.currentFrame();
                if (!child) {
                    continue;
                }
                if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                    if (table->rows() == 1 && table->columns() == 1) {
                        const QTextTableCell cell = table->cellAt(0, 0);
                        if (cell.firstCursorPosition().block().document() != nullptr
                            && cell.firstCursorPosition().block().text().contains(needle)) {
                            result = cell;
                            return;
                        }
                    }
                }
                walk(child);
            }
        };
        walk(t.preview()->document()->rootFrame());
        return result;
    };
    QTextTableCell callout = findCalloutCell(tab2, QStringLiteral("警告标题"));
    QVERIFY(callout.isValid());
    QTextTableCellFormat cf = callout.format().toTableCellFormat();
    QVERIFY2(cf.leftBorder() >= 3.5, qPrintable(QStringLiteral("leftBorder=%1").arg(cf.leftBorder())));
    QCOMPARE(cf.leftBorderBrush().color(), QColor(QStringLiteral("#9a6700")));
    QCOMPARE(cf.background().color(), QColor(QStringLiteral("#fff8c5")));
    QVERIFY2(cf.leftPadding() >= 8.0, qPrintable(QStringLiteral("leftPadding=%1").arg(cf.leftPadding())));
    QString calloutText;
    for (QTextFrame::iterator it = callout.begin(); !it.atEnd(); ++it) {
        calloutText += it.currentBlock().text() + QLatin1Char('\n');
    }
    QVERIFY(calloutText.contains(QStringLiteral("警告标题")));
    QVERIFY(calloutText.contains(QStringLiteral("提示内容")));
    QVERIFY(calloutText.contains(QStringLiteral("加粗")));
    maybeSaveShot(tab2, QStringLiteral("documenttab_callout_toc_light.png"));

    // 切换暗色主题：Callout 配色必须随主题重建而非保留亮色
    const Theme ink = makeThemeById(QStringLiteral("ink"));
    tab2.setTheme(ink, true);
    QTRY_VERIFY_WITH_TIMEOUT(tab2.preview()->toPlainText().contains(QStringLiteral("警告标题")), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        const QTextTableCell cell = findCalloutCell(tab2, QStringLiteral("警告标题"));
        if (!cell.isValid()) {
            return false;
        }
        const QTextTableCellFormat cellFormat = cell.format().toTableCellFormat();
        return cellFormat.leftBorderBrush().color() == QColor(QStringLiteral("#d29922"))
            && cellFormat.background().color() == QColor(QStringLiteral("#34280d"));
    }()), 3000);
    callout = findCalloutCell(tab2, QStringLiteral("警告标题"));
    cf = callout.format().toTableCellFormat();
    QCOMPARE(cf.leftBorderBrush().color(), QColor(QStringLiteral("#d29922")));
    QCOMPARE(cf.background().color(), QColor(QStringLiteral("#34280d")));
    maybeSaveShot(tab2, QStringLiteral("documenttab_callout_toc_dark.png"));
}

void TestDocumentTab::previewCodeHighlightThemeAware()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral("```cpp\nint answer = 42; // 注释\n```\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("int answer = 42; // 注释")),
                             3000);
    QTextDocument* doc = tab.preview()->document();
    QVERIFY2(documentHasFragmentColor(doc, QColor(QStringLiteral("#cf222e"))), "亮色关键字颜色缺失");
    QVERIFY2(documentHasFragmentColor(doc, QColor(QStringLiteral("#57606a"))), "亮色注释颜色缺失");
    QVERIFY2(documentHasFragmentColor(doc, QColor(QStringLiteral("#0550ae"))), "亮色数字颜色缺失");
    QVERIFY(!documentHasFragmentColor(doc, QColor(QStringLiteral("#ff7b72"))));

    // 代码块表格包裹不回归
    bool foundCodeTable = false;
    std::function<void(QTextFrame*)> walk = [&](QTextFrame* frame) {
        for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
            QTextFrame* child = it.currentFrame();
            if (!child) {
                continue;
            }
            if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                if (table->rows() == 1 && table->columns() == 1
                    && table->cellAt(0, 0).firstCursorPosition().block().text().contains(
                        QStringLiteral("int answer"))) {
                    foundCodeTable = true;
                }
            }
            walk(child);
        }
    };
    walk(doc->rootFrame());
    QVERIFY(foundCodeTable);

    // 切换暗色主题后重建为暗色高亮调色板
    tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    QTRY_VERIFY_WITH_TIMEOUT(documentHasFragmentColor(tab.preview()->document(),
                                                     QColor(QStringLiteral("#ff7b72"))),
                             3000);
    doc = tab.preview()->document();
    QVERIFY(documentHasFragmentColor(doc, QColor(QStringLiteral("#8b949e"))));
    QVERIFY(documentHasFragmentColor(doc, QColor(QStringLiteral("#79c0ff"))));
    QVERIFY(!documentHasFragmentColor(doc, QColor(QStringLiteral("#cf222e"))));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("int answer = 42; // 注释")));
}

void TestDocumentTab::previewWikiLinkCompletion()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("AlphaNote.md")),
                          QStringLiteral("# 笔记标题\n\n正文\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("BetaNote.md")),
                          QStringLiteral("# 另一篇\n\n正文\n")));
    WorkspaceIndex index(dir.path());
    if (index.snapshot().notes.isEmpty()) {
        index.rebuild();
    }
    QVERIFY(index.snapshot().notes.size() >= 2);

    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setWorkspaceIndex(&index);
    tab.editor()->setFocus();
    QTest::keyClicks(tab.editor(), QStringLiteral("[["));
    QListWidget* popup = tab.editor()->findChild<QListWidget*>(QStringLiteral("WikiLinkCompleter"));
    QVERIFY(popup != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 2000);
    QStringList names;
    for (int i = 0; i < popup->count(); ++i) {
        names.append(popup->item(i)->text());
    }
    QVERIFY2(names.contains(QStringLiteral("AlphaNote")), qPrintable(names.join(QLatin1Char(','))));
    QVERIFY(names.contains(QStringLiteral("BetaNote")));
    QVERIFY(names.contains(QStringLiteral("笔记标题")));

    QTest::keyClicks(tab.editor(), QStringLiteral("Al"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->count() == 1, 1000);
    QCOMPARE(popup->item(0)->text(), QStringLiteral("AlphaNote"));
    QTest::keyClick(tab.editor(), Qt::Key_Tab);
    QCOMPARE(tab.editor()->toPlainText(), QStringLiteral("AlphaNote]]"));
    QVERIFY(!popup->isVisible());

    // 清除工作区索引后不弹
    tab.setWorkspaceIndex(nullptr);
    tab.editor()->clear();
    tab.editor()->setFocus();
    QTest::keyClicks(tab.editor(), QStringLiteral("[["));
    QTest::qWait(50);
    QVERIFY(!popup->isVisible());
}

void TestDocumentTab::viewModeSourceOnlyContract()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral("# 模式切换测试\n\n") + makeLongMarkdown(6, 4);
    tab.setUntitledText(md);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 5")), 5000);

    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Split);
    QVERIFY(!tab.isSourceOnly());
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    const int splitEditorWidth = tab.editor()->width();
    QVERIFY(splitEditorWidth > 100);

    QSignalSpy modeSpy(&tab, &DocumentTab::viewModeChanged);
    QString reason = QStringLiteral("stale");
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    QVERIFY(reason.isEmpty());
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tab.isSourceOnly());
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(tab.editor()->width() > splitEditorWidth, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(tab.editor()->width() >= tab.width() - 24, 2000);
    QCOMPARE(modeSpy.count(), 1);
    QCOMPARE(modeSpy.at(0).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::SourceOnly);
    saveModeShot(tab, QStringLiteral("tab_source_only_light.png"));

    // 重复设置同一模式：成功且不重复发信号
    QVERIFY(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason));
    QCOMPARE(modeSpy.count(), 1);

    // 源文编辑、查找栏与保存均正常；纯源码下预览不刷新
    tab.setCursorPosition(tab.editor()->toPlainText().size());
    tab.editor()->insertPlainText(QStringLiteral("\n\n源码模式新增段落 UNIQUE_SOURCE_ONLY\n"));
    QVERIFY(tab.isModified());
    tab.focusFind();
    FindReplaceBar* findBar = tab.findChild<FindReplaceBar*>(QStringLiteral("FindBar"));
    QVERIFY(findBar != nullptr);
    QVERIFY(findBar->isActive());
    QVERIFY(findBar->isVisible());
    QVERIFY(!tab.preview()->toPlainText().contains(QStringLiteral("UNIQUE_SOURCE_ONLY")));
    const QString savePath = dir.filePath(QStringLiteral("source_only.md"));
    QString saveError;
    QVERIFY2(tab.saveToFile(savePath, &saveError), qPrintable(saveError));
    QFile savedFile(savePath);
    QVERIFY(savedFile.open(QIODevice::ReadOnly));
    const QString savedText = QString::fromUtf8(savedFile.readAll());
    QVERIFY(savedText.contains(QStringLiteral("UNIQUE_SOURCE_ONLY")));

    // 返回分屏：预览恢复显示且内容为最新
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Split, &reason), qPrintable(reason));
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Split);
    QVERIFY(!tab.isSourceOnly());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("UNIQUE_SOURCE_ONLY")), 3000);
    QCOMPARE(modeSpy.count(), 2);
    QCOMPARE(modeSpy.at(1).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::Split);
    saveModeShot(tab, QStringLiteral("tab_split_light.png"));

    // 分屏恢复后预览继续随编辑刷新
    tab.setCursorPosition(tab.editor()->toPlainText().size());
    tab.editor()->insertPlainText(QStringLiteral("\n\n分屏恢复后刷新 UNIQUE_SPLIT\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("UNIQUE_SPLIT")), 3000);

    // 切到全预览：仅预览可见，编辑器不可见
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::PreviewOnly, &reason), qPrintable(reason));
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(!tab.isSourceOnly());
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QCOMPARE(modeSpy.count(), 3);

    // 切到纯源码：预览隐藏、编辑器恢复可见、非全预览
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tab.isSourceOnly());
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());
    QCOMPARE(modeSpy.count(), 4);

    // 切到 IR（短文档）
    tab.setUntitledText(QStringLiteral("# 即时\n\n短段落用于模式切换。\n"));
    QCoreApplication::processEvents();
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Ir);
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(!tab.isSourceOnly());
    QVERIFY(tab.preview()->isVisible());
    QVERIFY(!tab.editor()->isVisible());
    QCOMPARE(modeSpy.count(), 5);

    // 退出 IR 回到纯源码
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());
    QCOMPARE(modeSpy.count(), 6);
}

void TestDocumentTab::viewModeTransitionMatrixAndIrCommit()
{
    // 模式组合矩阵与信号计数
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral("# 标题\n\n段落 ONE。\n\n- 项目 A\n- 项目 B\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("段落 ONE")), 3000);
    QSignalSpy modeSpy(&tab, &DocumentTab::viewModeChanged);
    QString reason;
    int expected = 0;
    auto expectMode = [&](DocumentTab::ViewMode mode, const DocumentTab::ViewMode previous) {
        QCOMPARE(tab.viewMode(), mode);
        QCOMPARE(modeSpy.count(), ++expected);
        QCOMPARE(modeSpy.at(expected - 1).at(0).value<DocumentTab::ViewMode>(), mode);
        Q_UNUSED(previous);
    };

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    expectMode(DocumentTab::ViewMode::SourceOnly, DocumentTab::ViewMode::Split);
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());
    QVERIFY(!tab.isPreviewOnly());

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::PreviewOnly, &reason), qPrintable(reason));
    expectMode(DocumentTab::ViewMode::PreviewOnly, DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
    expectMode(DocumentTab::ViewMode::Ir, DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(tab.preview()->isVisible());

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    expectMode(DocumentTab::ViewMode::SourceOnly, DocumentTab::ViewMode::Ir);
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Split, &reason), qPrintable(reason));
    expectMode(DocumentTab::ViewMode::Split, DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("段落 ONE")), 3000);

    // 同模式重复切换不发信号
    QVERIFY(tab.setViewMode(DocumentTab::ViewMode::Split, &reason));
    QCOMPARE(modeSpy.count(), expected);

    // 旧 API 与 viewMode() 一致性
    tab.setPreviewOnly(true);
    expectMode(DocumentTab::ViewMode::PreviewOnly, DocumentTab::ViewMode::Split);
    tab.setPreviewOnly(false);
    expectMode(DocumentTab::ViewMode::Split, DocumentTab::ViewMode::PreviewOnly);
    tab.setPreviewVisible(false);
    expectMode(DocumentTab::ViewMode::SourceOnly, DocumentTab::ViewMode::Split);
    tab.setPreviewVisible(true);
    expectMode(DocumentTab::ViewMode::Split, DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tab.setIrModeEnabled(true, &reason));
    expectMode(DocumentTab::ViewMode::Ir, DocumentTab::ViewMode::Split);
    QVERIFY(tab.setIrModeEnabled(false, &reason));
    expectMode(DocumentTab::ViewMode::Split, DocumentTab::ViewMode::Ir);

    // 纯源码进入全预览后直接 setPreviewOnly(false)：回到纯源码（previewVisible_ 记录为隐藏）
    QVERIFY(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason));
    expectMode(DocumentTab::ViewMode::SourceOnly, DocumentTab::ViewMode::Split);
    tab.setPreviewOnly(true);
    expectMode(DocumentTab::ViewMode::PreviewOnly, DocumentTab::ViewMode::SourceOnly);
    QVERIFY(!tab.isSourceOnly());
    QVERIFY(tab.preview()->isVisible());
    tab.setPreviewOnly(false);
    expectMode(DocumentTab::ViewMode::SourceOnly, DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());

    // IR 活跃浮层时切换：先提交修改再切换（不丢字）
    DocumentTab irTab;
    QVERIFY(showTab(irTab));
    irTab.setUntitledText(QStringLiteral(
        "# 即时提交\n\n第一段落内容 ALPHA\n\n第二段落内容 BETA\n\n第三段落尾部\n"));
    QTRY_VERIFY_WITH_TIMEOUT(irTab.preview()->toPlainText().contains(QStringLiteral("第一段落内容 ALPHA")), 3000);
    QVERIFY2(irTab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
    QVERIFY2(openIrOverlay(irTab, QStringLiteral("第一段落内容 ALPHA")), "应成功打开 IR 浮层");
    QVERIFY(irTab.hasActiveIrEdit());
    replaceIrOverlayText(irTab, QStringLiteral("第一段落已提交 MODE_SWITCH"));
    QVERIFY2(irTab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    QCOMPARE(irTab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(!irTab.hasActiveIrEdit());
    QVERIFY(irTab.editor()->toPlainText().contains(QStringLiteral("第一段落已提交 MODE_SWITCH")));
    QVERIFY(!irTab.preview()->isVisible());

    // 提交失败（源文被外部改写）：中止切换，保持 IR 与浮层，不覆盖外部修改
    QVERIFY2(irTab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
    QVERIFY2(openIrOverlay(irTab, QStringLiteral("第二段落内容 BETA")), "应成功打开第二块浮层");
    replaceIrOverlayText(irTab, QStringLiteral("不应覆盖外部"));
    {
        const QString oldText = QStringLiteral("第二段落内容 BETA");
        const int pos = irTab.editor()->toPlainText().indexOf(oldText);
        QVERIFY(pos >= 0);
        QTextCursor external(irTab.editor()->document());
        external.setPosition(pos);
        external.setPosition(pos + oldText.size(), QTextCursor::KeepAnchor);
        external.insertText(QStringLiteral("外部直接改写"));
        QCoreApplication::processEvents();
    }
    reason.clear();
    QVERIFY(!irTab.setViewMode(DocumentTab::ViewMode::Split, &reason));
    QVERIFY(!reason.isEmpty());
    QVERIFY(reason.contains(QStringLiteral("外部修改")));
    QCOMPARE(irTab.viewMode(), DocumentTab::ViewMode::Ir);
    QVERIFY(irTab.isIrModeEnabled());
    QVERIFY(irTab.hasActiveIrEdit());
    QVERIFY(!irTab.editor()->toPlainText().contains(QStringLiteral("不应覆盖外部")));
    QVERIFY(irTab.editor()->toPlainText().contains(QStringLiteral("外部直接改写")));
    irTab.cancelIrBlockEdit();
    QVERIFY(!irTab.hasActiveIrEdit());
    QVERIFY2(irTab.setViewMode(DocumentTab::ViewMode::Split, &reason), qPrintable(reason));
    QCOMPARE(irTab.viewMode(), DocumentTab::ViewMode::Split);

    // IR 不支持文档：切换失败保持原模式并给出中文 reason
    DocumentTab bad;
    QVERIFY(showTab(bad));
    QSignalSpy badSpy(&bad, &DocumentTab::viewModeChanged);
    bad.setUntitledText(QStringLiteral("<div>\n原始 HTML 块\n</div>\n\n普通段落\n"));
    QCoreApplication::processEvents();
    reason.clear();
    QVERIFY(!bad.setViewMode(DocumentTab::ViewMode::Ir, &reason));
    QVERIFY(reason.contains(QStringLiteral("不支持")));
    QVERIFY(reason.contains(QStringLiteral("HTML")));
    QCOMPARE(bad.viewMode(), DocumentTab::ViewMode::Split);
    QVERIFY(bad.editor()->isVisible());
    QVERIFY(bad.preview()->isVisible());
    QCOMPARE(badSpy.count(), 0);

    QVERIFY(bad.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason));
    QCOMPARE(badSpy.count(), 1);
    reason.clear();
    QVERIFY(!bad.setViewMode(DocumentTab::ViewMode::Ir, &reason));
    QVERIFY(reason.contains(QStringLiteral("纯源码")));
    QVERIFY(reason.contains(QStringLiteral("不支持")));
    QCOMPARE(bad.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(bad.editor()->isVisible());
    QVERIFY(!bad.preview()->isVisible());
    QCOMPARE(badSpy.count(), 1);

    QVERIFY(bad.setViewMode(DocumentTab::ViewMode::Split, &reason));
    QCOMPARE(badSpy.count(), 2);
    QString big = QStringLiteral("# 大文档\n\n");
    big += QString(kInlineEditMaxChars + 128, QLatin1Char('a'));
    bad.setUntitledText(big);
    QCoreApplication::processEvents();
    reason.clear();
    QVERIFY(!bad.setViewMode(DocumentTab::ViewMode::Ir, &reason));
    QVERIFY(reason.contains(QStringLiteral("64K")));
    QVERIFY(reason.contains(QStringLiteral("字符")));
    QVERIFY(reason.contains(QStringLiteral("分屏")));
    QCOMPARE(bad.viewMode(), DocumentTab::ViewMode::Split);
    QCOMPARE(badSpy.count(), 2);
}

void TestDocumentTab::viewModeScrollThemeExportStability()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(makeLongMarkdown(40, 8));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 39")), 8000);
    forceEditorLayout(tab.editor()->document());
    QCoreApplication::processEvents();

    QScrollBar* es = tab.editor()->verticalScrollBar();
    QScrollBar* ps = tab.preview()->verticalScrollBar();
    QVERIFY(es != nullptr && ps != nullptr);
    QVERIFY(es->maximum() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 3000);

    const int sectionPos = tab.editor()->toPlainText().indexOf(QStringLiteral("Section 15"));
    QVERIFY(sectionPos > 0);
    tab.setCursorPosition(sectionPos);
    const int cursorBefore = tab.cursorPosition();
    QCOMPARE(cursorBefore, sectionPos);
    ps->setValue((ps->maximum() * 35) / 100);
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    QVERIFY(ps->value() > 0);
    const double previewRatioBefore = static_cast<double>(ps->value()) / ps->maximum();

    QString reason;
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    QCoreApplication::processEvents();
    QVERIFY(!tab.preview()->isVisible());
    QCOMPARE(tab.cursorPosition(), cursorBefore);
    QVERIFY(tab.editor()->isVisible());

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Split, &reason), qPrintable(reason));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->isVisible(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("Section 39")), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 3000);
    QTRY_VERIFY2_WITH_TIMEOUT(
        qAbs(static_cast<double>(ps->value()) / ps->maximum() - previewRatioBefore) < 0.10,
        qPrintable(QStringLiteral("previewRatioBefore=%1 after=%2")
                       .arg(previewRatioBefore)
                       .arg(static_cast<double>(ps->value()) / ps->maximum())),
        3000);
    QCOMPARE(tab.cursorPosition(), cursorBefore);
    QVERIFY(es->value() > 0);

    // 全预览与分屏互切保持预览滚动比例（视口宽度变化会改变最大滚动范围）
    QVERIFY(ps->maximum() > 0);
    const double scrollRatioBeforeOnly = static_cast<double>(ps->value()) / ps->maximum();
    const int previewScrollBeforeOnly = ps->value();
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::PreviewOnly, &reason), qPrintable(reason));
    QCoreApplication::processEvents();
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(ps->maximum() > 0, 2000);
    auto previewRatio = [ps]() {
        return ps->maximum() > 0 ? static_cast<double>(ps->value()) / ps->maximum() : -1.0;
    };
    QTRY_VERIFY2_WITH_TIMEOUT(
        ps->maximum() > 0 && qAbs(previewRatio() - scrollRatioBeforeOnly) < 0.10,
        qPrintable(QStringLiteral("previewOnly scrollRatio before=%1 after=%2 valueBefore=%3 valueAfter=%4 maxAfter=%5")
                       .arg(scrollRatioBeforeOnly)
                       .arg(previewRatio())
                       .arg(previewScrollBeforeOnly)
                       .arg(ps->value())
                       .arg(ps->maximum())),
        2000);
    const double scrollRatioInOnlyStable = previewRatio();
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Split, &reason), qPrintable(reason));
    QCoreApplication::processEvents();
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QTRY_VERIFY2_WITH_TIMEOUT(
        ps->maximum() > 0 && qAbs(previewRatio() - scrollRatioInOnlyStable) < 0.10,
        qPrintable(QStringLiteral("split scrollRatio before=%1 after=%2 value=%3 max=%4")
                       .arg(scrollRatioInOnlyStable)
                       .arg(previewRatio())
                       .arg(ps->value())
                       .arg(ps->maximum())),
        2000);

    // 纯源码下切换主题、外观设置、导出均正常；切回分屏刷新出最新内容
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::SourceOnly, &reason), qPrintable(reason));
    tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    QCoreApplication::processEvents();
    QVERIFY(tab.theme().dark);
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(!tab.preview()->isVisible());
    saveModeShot(tab, QStringLiteral("tab_source_only_dark.png"));

    tab.setCursorPosition(tab.editor()->toPlainText().size());
    tab.editor()->insertPlainText(QStringLiteral("\n\n暗色源码模式编辑 THEME_SOURCE\n"));
    const int editorCursorInSource = tab.cursorPosition();

    AppearanceSettings settings;
    settings.fontFamily = QStringLiteral("DejaVu Sans");
    settings.lineHeight = 1.6;
    settings.pageMarginPx = 40;
    tab.setAppearanceSettings(settings);
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(!tab.appearanceSettings().isDefault());
    QCOMPARE(tab.cursorPosition(), editorCursorInSource);

    ExportContext ctx;
    ctx.baseUrl = QUrl::fromLocalFile(dir.path() + QLatin1Char('/'));
    ctx.css = tab.theme().previewCss(tab.previewFontSize()) + QLatin1Char('\n')
        + appearanceCss(tab.appearanceSettings(), tab.theme());
    ctx.title = QStringLiteral("源码模式导出");
    ctx.theme = &tab.theme();
    const QString htmlPathSource = dir.filePath(QStringLiteral("source_only_export.html"));
    QString exportError;
    QVERIFY2(exportHtml(tab.editor()->toPlainText(), ctx, htmlPathSource, &exportError),
             qPrintable(exportError));
    QVERIFY(QFileInfo::exists(htmlPathSource));

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::PreviewOnly, &reason), qPrintable(reason));
    QCoreApplication::processEvents();
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(tab.preview()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("THEME_SOURCE")), 5000);
    const QString htmlPathPreview = dir.filePath(QStringLiteral("preview_only_export.html"));
    QVERIFY2(exportHtml(tab.editor()->toPlainText(), ctx, htmlPathPreview, &exportError),
             qPrintable(exportError));
    QVERIFY(QFileInfo::exists(htmlPathPreview));

    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Split, &reason), qPrintable(reason));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->isVisible(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("THEME_SOURCE")), 5000);
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Split);
    QCOMPARE(tab.editor()->toPlainText().count(QStringLiteral("THEME_SOURCE")), 1);

    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    QCoreApplication::processEvents();
    QVERIFY(!tab.theme().dark);
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Split);
    QVERIFY(tab.preview()->isVisible());
}


void TestDocumentTab::loadFileIRCommitFailureCleansUp()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral("# 标题\n\n第一段落内容 ALPHA\n\n第二段落 BETA\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("第一段落内容 ALPHA")), 3000);
    QString reason;
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
    QVERIFY2(openIrOverlay(tab, QStringLiteral("第一段落内容 ALPHA")), "应成功打开 IR 浮层");
    replaceIrOverlayText(tab, QStringLiteral("不应覆盖外部"));
    {
        const QString oldText = QStringLiteral("第一段落内容 ALPHA");
        const int pos = tab.editor()->toPlainText().indexOf(oldText);
        QVERIFY(pos >= 0);
        QTextCursor external(tab.editor()->document());
        external.setPosition(pos);
        external.setPosition(pos + oldText.size(), QTextCursor::KeepAnchor);
        external.insertText(QStringLiteral("外部直接改写"));
        QCoreApplication::processEvents();
    }

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString missingPath = dir.filePath(QStringLiteral("missing-ir.md"));
    QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
    QSignalSpy stageSpy(&tab, &DocumentTab::loadStageChanged);
    tab.beginLoadFile(missingPath);
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(0).toBool(), false);
    QVERIFY(!finishedSpy.at(0).at(1).toString().isEmpty());
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.isLoadInProgress());
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Failed);
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QVERIFY(tab.hasActiveIrEdit());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("外部直接改写")));
    QVERIFY(!tab.editor()->toPlainText().contains(QStringLiteral("不应覆盖外部")));
    QVERIFY(stageSpy.count() >= 1);
    QCOMPARE(stageSpy.last().at(0).value<DocumentTab::LoadStage>(), DocumentTab::LoadStage::Failed);
    QTest::qWait(100);
    QCOMPARE(finishedSpy.count(), 1);
}

void TestDocumentTab::viewModeSwitcherControl()
{
    ViewModeSwitcher switcher;
    QCOMPARE(switcher.objectName(), QStringLiteral("ViewModeSwitcher"));
    QCOMPARE(switcher.mode(), DocumentTab::ViewMode::Split);
    QVERIFY(switcher.isIrAvailable());

    QToolButton* split = switcher.findChild<QToolButton*>(QStringLiteral("ViewModeSplitButton"));
    QToolButton* source = switcher.findChild<QToolButton*>(QStringLiteral("ViewModeSourceButton"));
    QToolButton* ir = switcher.findChild<QToolButton*>(QStringLiteral("ViewModeIrButton"));
    QToolButton* preview = switcher.findChild<QToolButton*>(QStringLiteral("ViewModePreviewButton"));
    QVERIFY(split != nullptr);
    QVERIFY(source != nullptr);
    QVERIFY(ir != nullptr);
    QVERIFY(preview != nullptr);
    const QList<QToolButton*> allButtons = {split, source, ir, preview};
    for (QToolButton* b : allButtons) {
        QVERIFY(b->isCheckable());
        QVERIFY(b->isVisibleTo(&switcher));
        QCOMPARE(b->focusPolicy(), Qt::StrongFocus);
        QVERIFY(!b->accessibleName().isEmpty());
        QVERIFY(!b->toolTip().isEmpty());
        QVERIFY(!b->text().isEmpty());
    }
    QVERIFY(split->isChecked());
    QVERIFY(!source->isChecked());
    QVERIFY(!ir->isChecked());
    QVERIFY(!preview->isChecked());
    QVERIFY(ir->toolTip().contains(QStringLiteral("Ctrl+Alt+I")));
    QVERIFY(ir->accessibleName().contains(QStringLiteral("Ctrl+Alt+I")));
    QVERIFY(preview->toolTip().contains(QStringLiteral("Ctrl+Alt+P")));
    QVERIFY(preview->accessibleName().contains(QStringLiteral("Ctrl+Alt+P")));

    switcher.resize(switcher.sizeHint());
    switcher.show();
    QVERIFY(QTest::qWaitForWindowExposed(&switcher));
    QCoreApplication::processEvents();
    QVERIFY(switcher.sizeHint().width() <= 240);
    for (QToolButton* b : allButtons) {
        const QRect r = b->geometry();
        QVERIFY2(switcher.rect().contains(r),
                 qPrintable(QStringLiteral("button %1 rect=%2,%3 %4x%5 outside %6x%7")
                                .arg(b->objectName())
                                .arg(r.x())
                                .arg(r.y())
                                .arg(r.width())
                                .arg(r.height())
                                .arg(switcher.width())
                                .arg(switcher.height())));
        QVERIFY(b->width() >= 40);
        QVERIFY(b->height() >= 20);
    }

    // setMode 同步选中态且不发 modeRequested
    QSignalSpy reqSpy(&switcher, &ViewModeSwitcher::modeRequested);
    switcher.setMode(DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(switcher.mode(), DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(preview->isChecked());
    QVERIFY(!split->isChecked());
    QVERIFY(!source->isChecked());
    QVERIFY(!ir->isChecked());
    QCOMPARE(reqSpy.count(), 0);

    // 鼠标点击：互斥选中并发出正确模式
    QTest::mouseClick(source, Qt::LeftButton);
    QCOMPARE(reqSpy.count(), 1);
    QCOMPARE(reqSpy.at(0).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(source->isChecked());
    QVERIFY(!preview->isChecked());
    QCOMPARE(switcher.mode(), DocumentTab::ViewMode::SourceOnly);

    QTest::mouseClick(ir, Qt::LeftButton);
    QCOMPARE(reqSpy.count(), 2);
    QCOMPARE(reqSpy.at(1).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::Ir);
    QVERIFY(ir->isChecked());
    QVERIFY(!source->isChecked());

    QTest::mouseClick(preview, Qt::LeftButton);
    QCOMPARE(reqSpy.count(), 3);
    QCOMPARE(reqSpy.at(2).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(preview->isChecked());
    QVERIFY(!ir->isChecked());

    QTest::mouseClick(split, Qt::LeftButton);
    QCOMPARE(reqSpy.count(), 4);
    QCOMPARE(reqSpy.at(3).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::Split);
    QVERIFY(split->isChecked());
    QVERIFY(!preview->isChecked());

    // 键盘：Tab 可聚焦（StrongFocus），空格/回车触发，方向键在分段间移动焦点
    source->setFocus(Qt::OtherFocusReason);
    QCOMPARE(switcher.focusWidget(), source);
    QTest::keyClick(source, Qt::Key_Space);
    QCOMPARE(reqSpy.count(), 5);
    QCOMPARE(reqSpy.at(4).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::SourceOnly);
    QTest::keyClick(source, Qt::Key_Return);
    QCOMPARE(reqSpy.count(), 6);
    QCOMPARE(reqSpy.at(5).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::SourceOnly);
    QTest::keyClick(source, Qt::Key_Enter);
    QCOMPARE(reqSpy.count(), 7);
    QCOMPARE(reqSpy.at(6).at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::SourceOnly);

    split->setFocus(Qt::OtherFocusReason);
    QTest::keyClick(split, Qt::Key_Right);
    QCOMPARE(switcher.focusWidget(), source);
    QTest::keyClick(source, Qt::Key_Right);
    QCOMPARE(switcher.focusWidget(), ir);
    QTest::keyClick(ir, Qt::Key_Left);
    QCOMPARE(switcher.focusWidget(), source);
    QTest::keyClick(source, Qt::Key_Home);
    QCOMPARE(switcher.focusWidget(), split);
    QTest::keyClick(split, Qt::Key_End);
    QCOMPARE(switcher.focusWidget(), preview);

    // 即时渲染不可用：置灰但保持可点击，由主窗口处理失败与回滚
    switcher.setIrAvailable(false);
    QVERIFY(!switcher.isIrAvailable());
    QVERIFY(ir->property("unavailable").toBool());
    QVERIFY(ir->isEnabled());
    QVERIFY(ir->toolTip().contains(QStringLiteral("不支持")));
    QVERIFY(ir->accessibleName().contains(QStringLiteral("不支持")));
    const int reqBeforeUnavailable = reqSpy.count();
    QTest::mouseClick(ir, Qt::LeftButton);
    QCOMPARE(reqSpy.count(), reqBeforeUnavailable + 1);
    QCOMPARE(reqSpy.last().at(0).value<DocumentTab::ViewMode>(), DocumentTab::ViewMode::Ir);
    switcher.setIrAvailable(true);
    QVERIFY(switcher.isIrAvailable());
    QVERIFY(!ir->property("unavailable").toBool());
    QVERIFY(!ir->toolTip().contains(QStringLiteral("不支持")));

    // 亮/暗主题：样式变化且普通/选中文字对比度 >= 4.5
    const Theme light = makeThemeById(QStringLiteral("simple"));
    const Theme dark = makeThemeById(QStringLiteral("ink"));
    switcher.setMode(DocumentTab::ViewMode::Split);
    switcher.setTheme(light);
    const QString lightSheet = switcher.styleSheet();
    const QColor lightNormalFg = split->property("normalFg").value<QColor>();
    const QColor lightNormalBg = split->property("normalBg").value<QColor>();
    const QColor lightCheckedFg = split->property("checkedFg").value<QColor>();
    const QColor lightCheckedBg = split->property("checkedBg").value<QColor>();
    QVERIFY(lightNormalFg.isValid() && lightNormalBg.isValid());
    QVERIFY(lightCheckedFg.isValid() && lightCheckedBg.isValid());
    QVERIFY(lightNormalBg != lightCheckedBg);
    QVERIFY2(contrastRatio(lightNormalFg, lightNormalBg) >= 4.5,
             qPrintable(QStringLiteral("light normal contrast=%1")
                            .arg(contrastRatio(lightNormalFg, lightNormalBg))));
    QVERIFY2(contrastRatio(lightCheckedFg, lightCheckedBg) >= 4.5,
             qPrintable(QStringLiteral("light checked contrast=%1")
                            .arg(contrastRatio(lightCheckedFg, lightCheckedBg))));

    switcher.setTheme(dark);
    QVERIFY(switcher.styleSheet() != lightSheet);
    const QColor darkNormalFg = split->property("normalFg").value<QColor>();
    const QColor darkNormalBg = split->property("normalBg").value<QColor>();
    const QColor darkCheckedFg = split->property("checkedFg").value<QColor>();
    const QColor darkCheckedBg = split->property("checkedBg").value<QColor>();
    QVERIFY(darkNormalBg != lightNormalBg);
    QVERIFY2(contrastRatio(darkNormalFg, darkNormalBg) >= 4.5,
             qPrintable(QStringLiteral("dark normal contrast=%1")
                            .arg(contrastRatio(darkNormalFg, darkNormalBg))));
    QVERIFY2(contrastRatio(darkCheckedFg, darkCheckedBg) >= 4.5,
             qPrintable(QStringLiteral("dark checked contrast=%1")
                            .arg(contrastRatio(darkCheckedFg, darkCheckedBg))));

    // 离屏亮/暗截图（核验现代视觉、选中态清晰与无裁切）
    const QString shotDir = modeShotDir();
    QDir().mkpath(shotDir);
    auto captureSwitcher = [](const Theme& theme, DocumentTab::ViewMode mode, bool irAvailable,
                              const QString& fileName) {
        QWidget host;
        host.setAutoFillBackground(true);
        QPalette hp = host.palette();
        hp.setColor(QPalette::Window, theme.windowBg);
        host.setPalette(hp);
        QHBoxLayout* layout = new QHBoxLayout(&host);
        layout->setContentsMargins(16, 10, 16, 10);
        ViewModeSwitcher* sw = new ViewModeSwitcher(&host);
        sw->setTheme(theme);
        sw->setMode(mode);
        sw->setIrAvailable(irAvailable);
        layout->addWidget(sw);
        host.adjustSize();
        host.resize(host.sizeHint() + QSize(8, 4));
        host.show();
        const bool exposed = QTest::qWaitForWindowExposed(&host);
        Q_UNUSED(exposed);
        QCoreApplication::processEvents();
        if (QWidget* focused = QApplication::focusWidget()) {
            focused->clearFocus();
        }
        QCoreApplication::processEvents();
        QTest::qWait(40);
        saveModeShot(host, fileName);
        host.close();
    };
    captureSwitcher(light, DocumentTab::ViewMode::Split, true,
                    QStringLiteral("switcher_light_split.png"));
    captureSwitcher(dark, DocumentTab::ViewMode::Ir, true,
                    QStringLiteral("switcher_dark_ir.png"));
    captureSwitcher(dark, DocumentTab::ViewMode::PreviewOnly, false,
                    QStringLiteral("switcher_dark_preview_unavailable.png"));
    QVERIFY(QFileInfo::exists(shotDir + QStringLiteral("/switcher_light_split.png")));
    QVERIFY(QFileInfo::exists(shotDir + QStringLiteral("/switcher_dark_ir.png")));
    QVERIFY(QFileInfo::exists(shotDir + QStringLiteral("/switcher_dark_preview_unavailable.png")));
}

void TestDocumentTab::viewModeSwitcherAnimationAndHover()
{
    ViewModeSwitcher switcher;
    switcher.setTheme(makeThemeById(QStringLiteral("simple")));
    switcher.resize(switcher.sizeHint());
    switcher.show();
    QVERIFY(QTest::qWaitForWindowExposed(&switcher));
    QCoreApplication::processEvents();

    QToolButton* split = switcher.findChild<QToolButton*>(QStringLiteral("ViewModeSplitButton"));
    QToolButton* source = switcher.findChild<QToolButton*>(QStringLiteral("ViewModeSourceButton"));
    QToolButton* preview = switcher.findChild<QToolButton*>(QStringLiteral("ViewModePreviewButton"));
    QVERIFY(split && source && preview);

    const QRectF splitRect(split->geometry());
    const QRectF sourceRect(source->geometry());
    QCOMPARE(switcher.indicatorRect(), splitRect);
    QVERIFY(!switcher.isIndicatorAnimating());

    // 点击切换：选中滑块从当前分段平滑滑动到目标分段（动画中间态与终态）
    QTest::mouseClick(source, Qt::LeftButton);
    QVERIFY(switcher.isIndicatorAnimating());
    const QRectF during = switcher.indicatorRect();
    QVERIFY(during != sourceRect);
    QCOMPARE(switcher.mode(), DocumentTab::ViewMode::SourceOnly);
    QTRY_VERIFY_WITH_TIMEOUT(!switcher.isIndicatorAnimating(), 2000);
    QCOMPARE(switcher.indicatorRect(), sourceRect);
    QVERIFY(source->isChecked());
    QVERIFY(!split->isChecked());

    // 悬停反馈由父控件绘制，鼠标进入显示、离开立即清除（不残留）
    const QPoint probe(preview->geometry().left() + 4, preview->geometry().center().y());
    const QColor baseColor = switcher.grab().toImage().pixelColor(probe);
    QEvent enter(QEvent::Enter);
    QApplication::sendEvent(preview, &enter);
    QCoreApplication::processEvents();
    const QColor hoverColor = switcher.grab().toImage().pixelColor(probe);
    QVERIFY2(hoverColor != baseColor,
             qPrintable(QStringLiteral("base=%1 hover=%2").arg(baseColor.name(), hoverColor.name())));
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(preview, &leave);
    QCoreApplication::processEvents();
    const QColor afterLeave = switcher.grab().toImage().pixelColor(probe);
    QCOMPARE(afterLeave, baseColor);

    // 减少动效模式下立即定位（不启动动画）
    QByteArray oldReduce = qgetenv("QINGMO_REDUCE_MOTION");
    qputenv("QINGMO_REDUCE_MOTION", "1");
    switcher.setMode(DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(!switcher.isIndicatorAnimating());
    QCOMPARE(switcher.indicatorRect(), QRectF(preview->geometry()));
    if (oldReduce.isEmpty()) {
        qunsetenv("QINGMO_REDUCE_MOTION");
    } else {
        qputenv("QINGMO_REDUCE_MOTION", oldReduce);
    }
}

QTEST_MAIN(TestDocumentTab)
#include "test_documenttab.moc"
