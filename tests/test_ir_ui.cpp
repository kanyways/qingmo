// QingMo - IR（即时渲染）模式 UI 测试（离屏）：
// 模式进入/退出与回退、预览块锚点映射与点击优先级、浮层编辑提交/取消、
// 生命周期自动提交、主题/外观/resize/滚动处理、主窗口集成与亮暗截图。
#include "core/appearancesettings.h"
#include "editor/codeeditor.h"
#include "editor/sourceblockmodel.h"
#include "theme.h"
#include "ui/documenttab.h"
#include "ui/imageviewer.h"
#include "ui/irblockeditor.h"
#include "ui/mainwindow.h"

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QTimer>
#include <QtTest>

using namespace qingmo;

namespace {

QString shotDir()
{
    const QString env = qEnvironmentVariable("QINGMO_IR_SHOT_DIR");
    return env.isEmpty() ? QStringLiteral("/tmp/ir_shots") : env;
}

void saveShot(QWidget& widget, const QString& name)
{
    const QString dir = shotDir();
    QDir().mkpath(dir);
    widget.grab().save(dir + QLatin1Char('/') + name);
}

void pump(int ms = 20)
{
    QCoreApplication::processEvents();
    QTest::qWait(ms);
    QCoreApplication::processEvents();
}

/**
 * 直接向预览视口派发鼠标按下/释放事件。
 * QTest::mouseClick 在窗口系统路径下会把短时间内同位置点击合成为双击，
 * QTextBrowser 双击选中文本后会令 IR 点击处理器因存在选区而跳过，造成偶发失败。
 */
void sendPreviewClick(QWidget* viewport, const QPoint& pos)
{
    const QPointF local(pos);
    const QPointF screen(viewport->mapToGlobal(pos));
    QMouseEvent press(QEvent::MouseButtonPress, local, screen,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(viewport, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, local, screen,
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(viewport, &release);
}

bool showTab(DocumentTab& tab, const QString& themeId = QStringLiteral("simple"))
{
    tab.resize(1040, 700);
    tab.setTheme(makeThemeById(themeId), true);
    tab.show();
    return QTest::qWaitForWindowExposed(&tab);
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

QString readTextFile(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(f.readAll());
}

bool savePng(const QString& path, const QSize& size = QSize(40, 28))
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(size, QImage::Format_ARGB32);
    image.fill(QColor(QStringLiteral("#1F6FEB")));
    return image.save(path, "PNG");
}

/** 在文档中查找包含指定文本的预览块（首个命中）。 */
QTextBlock findPreviewBlockContaining(QTextDocument* doc, const QString& needle)
{
    if (!doc) {
        return QTextBlock();
    }
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(needle)) {
            return b;
        }
    }
    return QTextBlock();
}

/** 在文档中查找首个名称以指定 scheme 开头的图片块。 */
QTextBlock findImageBlockWithScheme(QTextDocument* doc, const QString& schemePrefix)
{
    if (!doc) {
        return QTextBlock();
    }
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && f.charFormat().isImageFormat()
                && f.charFormat().toImageFormat().name().startsWith(schemePrefix)) {
                return b;
            }
        }
    }
    return QTextBlock();
}

/**
 * 通用预览块点击点计算：先把块滚入视口，处理事件后重新获取文档/布局/块，
 * 再返回块可见区域中心。事件处理期间预览文档可能因 IR 防抖或主题切换重建，
 * 重取可避免使用悬空 QTextDocument/QTextBlock（macOS 上曾致 SIGSEGV）。
 */
template <typename Finder>
QPoint pointForPreviewBlockUsing(DocumentTab& tab, Finder find)
{
    QTextBrowser* preview = tab.preview();
    if (!preview || !preview->document()) {
        return QPoint(-1, -1);
    }
    // 先用命中块初始化滚动位置；随后在每次尝试中重新获取文档/布局（可能因 IR 防抖或主题切换重建），
    // 直到目标点命中的预览块与目标块一致，避免慢平台布局尚未稳定时点击落空。
    {
        QTextBlock initial = find(preview->document());
        if (!initial.isValid()) {
            return QPoint(-1, -1);
        }
        QTextCursor c(initial);
        preview->setTextCursor(c);
        preview->ensureCursorVisible();
    }
    QPoint fallback(-1, -1);
    for (int attempt = 0; attempt < 3; ++attempt) {
        pump(attempt == 0 ? 15 : 25);
        QTextDocument* doc = preview->document();
        if (!doc) {
            continue;
        }
        QTextBlock block = find(doc);
        if (!block.isValid()) {
            continue;
        }
        QTextCursor cursor(block);
        preview->setTextCursor(cursor);
        preview->ensureCursorVisible();
        QAbstractTextDocumentLayout* layout = doc->documentLayout();
        if (!layout) {
            continue;
        }
        const QRectF br = layout->blockBoundingRect(block);
        const QRect cr = preview->cursorRect(cursor);
        QRectF viewRect = br.isValid() && br.height() > 0.0
            ? br.translated(QPointF(cr.topLeft()) - br.topLeft()) : QRectF(cr);
        const QRect vp = preview->viewport()->rect();
        const QRectF visible = viewRect.intersected(QRectF(vp));
        auto clampToViewport = [&vp](QPoint p) {
            p.setX(qBound(vp.left() + 4, p.x(), vp.right() - 4));
            p.setY(qBound(vp.top() + 4, p.y(), vp.bottom() - 4));
            return p;
        };
        QPoint p = clampToViewport((visible.width() > 0.0 && visible.height() > 0.0)
            ? visible.center().toPoint() : cr.center());
        fallback = p;
        const QTextBlock hit = preview->cursorForPosition(p).block();
        if (hit.isValid() && hit.blockNumber() == block.blockNumber()
            && hit.position() == block.position()) {
            return p;
        }
        // 中心点被邻近内容命中时，优先使用块内光标位置中心。
        QPoint alt = clampToViewport(cr.center());
        const QTextBlock altHit = preview->cursorForPosition(alt).block();
        if (altHit.isValid() && altHit.blockNumber() == block.blockNumber()
            && altHit.position() == block.position()) {
            return alt;
        }
    }
    return fallback;
}

/** 计算包含指定文本的预览块在视口中的稳定点击点，并把该块滚动到视口内。 */
QPoint pointForPreviewBlock(DocumentTab& tab, const QString& needle)
{
    return pointForPreviewBlockUsing(tab, [&needle](QTextDocument* doc) {
        return findPreviewBlockContaining(doc, needle);
    });
}

/** 计算文档位置对应的字符中心视口坐标（用于点击链接/任务框/图片）。 */
QPoint pointForCharPosition(DocumentTab& tab, int docPos)
{
    QTextBrowser* preview = tab.preview();
    if (!preview || !preview->document()) {
        return QPoint(-1, -1);
    }
    {
        QTextDocument* doc = preview->document();
        const int maxPos = qMax(0, doc->characterCount() - 1);
        QTextCursor c1(doc);
        c1.setPosition(qBound(0, docPos, maxPos));
        preview->setTextCursor(c1);
        preview->ensureCursorVisible();
    }
    pump(15);
    QTextDocument* doc = preview->document();
    if (!doc) {
        return QPoint(-1, -1);
    }
    const int maxPos = qMax(0, doc->characterCount() - 1);
    const int pos = qBound(0, docPos, maxPos);
    QTextCursor c1(doc);
    c1.setPosition(pos);
    preview->setTextCursor(c1);
    preview->ensureCursorVisible();
    const QRect r1 = preview->cursorRect(c1);
    QTextCursor c2(doc);
    c2.setPosition(qMin(maxPos, pos + 1));
    QRect r2 = preview->cursorRect(c2);
    if (r2.top() != r1.top()) {
        r2 = r1.adjusted(0, 0, 8, 0);
    }
    const int x = qBound(0, (r1.left() + r2.left()) / 2, preview->viewport()->width() - 1);
    const int y = qBound(0, r1.center().y(), preview->viewport()->height() - 1);
    return QPoint(x, y);
}

int findAnchorPosition(DocumentTab& tab, const QString& hrefPrefix)
{
    QTextDocument* doc = tab.preview()->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid()) {
                continue;
            }
            if (f.charFormat().anchorHref().startsWith(hrefPrefix)) {
                return f.position();
            }
        }
    }
    return -1;
}

int findImagePosition(DocumentTab& tab)
{
    QTextDocument* doc = tab.preview()->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && f.charFormat().isImageFormat()) {
                return f.position();
            }
        }
    }
    return -1;
}

/** 在预览中点击包含 needle 的普通块。 */
bool clickPreviewBlock(DocumentTab& tab, const QString& needle)
{
    const QPoint p = pointForPreviewBlock(tab, needle);
    if (p.x() < 0) {
        return false;
    }
    sendPreviewClick(tab.preview()->viewport(), p);
    pump(20);
    return true;
}

IrBlockEditor* overlayOf(DocumentTab& tab)
{
    return tab.findChild<IrBlockEditor*>(QStringLiteral("IrBlockEditor"));
}

QPlainTextEdit* overlayTextEdit(DocumentTab& tab)
{
    IrBlockEditor* overlay = overlayOf(tab);
    return overlay ? overlay->findChild<QPlainTextEdit*>(QStringLiteral("IrBlockEditorText")) : nullptr;
}

/** 将浮层文本整体替换为指定文本（选中后以纯文本插入，触发浮层文本变更）。 */
void replaceOverlayText(DocumentTab& tab, const QString& text)
{
    QPlainTextEdit* edit = overlayTextEdit(tab);
    if (!edit) {
        return;
    }
    edit->setFocus();
    edit->selectAll();
    edit->insertPlainText(text);
    pump(10);
}

bool openBlockOverlay(DocumentTab& tab, const QString& needle)
{
    // IR 预览在主题/外观切换或防抖后可能仍在收尾，首次合成点击偶发未触发浮层；
    // 重新按最新布局定位后再尝试一次，映射持续错误时仍会失败。
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool clicked = clickPreviewBlock(tab, needle);
        IrBlockEditor* overlay = overlayOf(tab);
        if (clicked && overlay && overlay->isVisible() && tab.hasActiveIrEdit()) {
            return true;
        }
        if (attempt == 0) {
            pump(25);
        }
    }
    return false;
}

/** 按目标块定位并点击打开 IR 浮层；对慢平台首击未命中时按最新布局重试。 */
template <typename Finder>
bool openBlockOverlayByFinder(DocumentTab& tab, Finder find, int attempts = 3)
{
    for (int attempt = 0; attempt < attempts; ++attempt) {
        const QPoint p = pointForPreviewBlockUsing(tab, find);
        if (p.x() < 0) {
            pump(25);
            continue;
        }
        sendPreviewClick(tab.preview()->viewport(), p);
        pump(25);
        IrBlockEditor* overlay = overlayOf(tab);
        if (overlay && overlay->isVisible() && tab.hasActiveIrEdit()) {
            return true;
        }
        pump(25);
    }
    return false;
}

QTabWidget* mainTabs(MainWindow& window)
{
    for (QTabWidget* tabs : window.findChildren<QTabWidget*>()) {
        if (tabs->tabsClosable()) {
            return tabs;
        }
    }
    return nullptr;
}

DocumentTab* findTabByPath(MainWindow& window, const QString& path)
{
    const QString abs = QFileInfo(path).absoluteFilePath();
    for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
        if (tab && tab->filePath() == abs) {
            return tab;
        }
    }
    return nullptr;
}

QAction* findActionByText(QWidget& root, const QString& text)
{
    for (QAction* action : root.findChildren<QAction*>()) {
        if (action && action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

} // namespace

class TestIrUi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void enterExitAndFallback();
    void clickOpenOverlayAndPriority();
    void editCommitUndoAndOutsideClick();
    void escCancelZeroSideEffects();
    void autoCommitLifecycle();
    void themeResizeScrollAndStaleSource();
    void mappingOtherBlocks();
    void commitBecomesUnsupportedFallsBack();
    void mainWindowIntegration();
    void mainWindowExportPreCommit();
    void previewRegressionBasics();
    void screenshotsLightDark();
};

void TestIrUi::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("QingMo"));
    QCoreApplication::setApplicationName(QStringLiteral("QingMo"));
    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    settings.clear();
    settings.sync();
}

void TestIrUi::enterExitAndFallback()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral(
        "# 一级标题\n\n"
        "第一段正文，用于进入即时渲染模式。\n\n"
        "- 列表项甲\n"
        "- 列表项乙\n\n"
        "```cpp\nint answer = 42;\n```\n");
    tab.setUntitledText(md);
    pump();
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());

    QSignalSpy irSpy(&tab, &DocumentTab::irModeChanged);
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(tab.isPreviewOnly() == false);
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("第一段正文")));
    QCOMPARE(irSpy.count(), 1);
    QCOMPARE(irSpy.at(0).at(0).toBool(), true);

    QVERIFY2(tab.setIrModeEnabled(false, &reason), qPrintable(reason));
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QCOMPARE(irSpy.count(), 2);

    // 进入前为全预览：退出 IR 后恢复全预览状态。
    tab.setPreviewOnly(true);
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(tab.setIrModeEnabled(true, &reason));
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.setIrModeEnabled(false, &reason));
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    tab.setPreviewOnly(false);
    QVERIFY(tab.editor()->isVisible());

    // 超过 64K 字符：不进入、视图保持分屏、中文原因。
    QString big = QStringLiteral("# 大文档\n\n");
    big += QString(kInlineEditMaxChars + 128, QLatin1Char('a'));
    tab.setUntitledText(big);
    pump();
    reason.clear();
    QVERIFY(!tab.setIrModeEnabled(true, &reason));
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(reason.contains(QStringLiteral("64K")));
    QVERIFY(reason.contains(QStringLiteral("字符")));
    QVERIFY(reason.contains(QStringLiteral("已保持分屏模式")));
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());

    // 含 HTML 块：源块模型不完整，整篇回退。
    tab.setUntitledText(QStringLiteral("<div>\n原始 HTML 块\n</div>\n\n普通段落\n"));
    pump();
    reason.clear();
    QVERIFY(!tab.setIrModeEnabled(true, &reason));
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(reason.contains(QStringLiteral("不支持")));
    QVERIFY(reason.contains(QStringLiteral("HTML")));
    QVERIFY(reason.contains(QStringLiteral("已保持分屏模式")));
    QVERIFY(tab.editor()->isVisible());

    // 链接引用定义：回退。
    tab.setUntitledText(QStringLiteral("[ref]: https://example.com\n\n普通段落引用 [ref]\n"));
    pump();
    reason.clear();
    QVERIFY(!tab.setIrModeEnabled(true, &reason));
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(reason.contains(QStringLiteral("不支持")));
    QVERIFY(reason.contains(QStringLiteral("链接引用定义")));
    QVERIFY(tab.editor()->isVisible());

    // 回到可支持文档后可重新进入。
    tab.setUntitledText(QStringLiteral("# 恢复\n\n段落\n"));
    pump();
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(tab.setIrModeEnabled(false, &reason));

    // 顶层块数超过 IR 上限：安全降级并提示。
    QString manyBlocks;
    manyBlocks.reserve(13000);
    for (int i = 0; i < DocumentTab::kIrMaxBlocks + 1; ++i) {
        manyBlocks += QStringLiteral("a\n\n");
    }
    tab.setUntitledText(manyBlocks);
    pump();
    reason.clear();
    QVERIFY(!tab.setIrModeEnabled(true, &reason));
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(reason.contains(QStringLiteral("上限")));
    QVERIFY(reason.contains(QStringLiteral("分屏模式")));
    QVERIFY(tab.editor()->isVisible());
}

void TestIrUi::clickOpenOverlayAndPriority()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral(
        "# 点击标题\n\n"
        "第一段落内容 ALPHA\n\n"
        "- 列表项 ONE\n"
        "- 列表项 TWO\n\n"
        "## 次级标题\n\n"
        "第二段落内容 BETA\n");
    tab.setUntitledText(md);
    pump();
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    IrBlockEditor* overlay = overlayOf(tab);
    QVERIFY(overlay != nullptr);
    QCOMPARE(overlay->objectName(), QStringLiteral("IrBlockEditor"));
    QVERIFY(!overlay->isVisible());

    // 点击标题块打开浮层，文本等于源块原文。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("点击标题")));
    QVERIFY(overlay->isVisible());
    QVERIFY(tab.hasActiveIrEdit());
    QPlainTextEdit* edit = overlayTextEdit(tab);
    QVERIFY(edit != nullptr);
    QCOMPARE(edit->toPlainText(), QStringLiteral("# 点击标题"));
    QLabel* hint = overlay->findChild<QLabel*>(QStringLiteral("IrBlockEditorHint"));
    QVERIFY(hint != nullptr);
    QVERIFY(hint->text().contains(QStringLiteral("Esc 取消")));
    QVERIFY(hint->text().contains(QStringLiteral("Ctrl+Enter 提交")));
    QVERIFY2(hint->text().contains(QStringLiteral("标题")), qPrintable(hint->text()));
    QVERIFY2(hint->text().contains(QStringLiteral("第 1 行")), qPrintable(hint->text()));
    QVERIFY(edit->hasFocus());
    QVERIFY(overlay->geometry().intersects(tab.preview()->viewport()->rect()));

    // 取消后点击段落块。
    tab.cancelIrBlockEdit();
    QVERIFY(!overlay->isVisible());
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(openBlockOverlay(tab, QStringLiteral("第一段落内容")));
    QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("第一段落内容 ALPHA"));
    tab.cancelIrBlockEdit();

    // 点击列表块：整组列表作为一个源块。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("列表项 ONE")));
    QCOMPARE(overlayTextEdit(tab)->toPlainText(),
             QStringLiteral("- 列表项 ONE\n- 列表项 TWO"));
    tab.cancelIrBlockEdit();

    // 拖拽选择不打开浮层。
    const QPoint p1 = pointForPreviewBlock(tab, QStringLiteral("第一段落内容"));
    const QPoint p2 = p1 + QPoint(80, 2);
    QTest::mousePress(tab.preview()->viewport(), Qt::LeftButton, Qt::NoModifier, p1);
    QTest::mouseRelease(tab.preview()->viewport(), Qt::LeftButton, Qt::NoModifier, p2);
    pump(20);
    QVERIFY(!overlay->isVisible());
    QVERIFY(!tab.hasActiveIrEdit());

    // 点击空白区域不打开浮层（小文档下方空白）。
    const QPoint blank(tab.preview()->viewport()->width() - 12,
                       tab.preview()->viewport()->height() - 8);
    sendPreviewClick(tab.preview()->viewport(), blank);
    pump(20);
    QVERIFY(!overlay->isVisible());

    // 任务复选框点击优先于块编辑：原有任务切换行为生效且不打开浮层。
    tab.setUntitledText(QStringLiteral("- [ ] 待办任务\n\n普通段落\n"));
    pump();
    QVERIFY(tab.setIrModeEnabled(true, &reason));
    const int taskPos = findAnchorPosition(tab, QStringLiteral("qingmo-task://"));
    QVERIFY(taskPos >= 0);
    const QPoint taskPoint = pointForCharPosition(tab, taskPos);
    sendPreviewClick(tab.preview()->viewport(), taskPoint);
    pump(30);
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("[x] 待办任务")));
    QVERIFY(!overlay->isVisible());
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("待办任务")));

    // wiki 链接点击走原有 wikiLinkActivated 信号，不打开浮层。
    tab.setUntitledText(QStringLiteral("[[目标笔记]] 链接测试\n\n普通段落\n"));
    pump();
    QSignalSpy wikiSpy(&tab, &DocumentTab::wikiLinkActivated);
    QVERIFY(tab.setIrModeEnabled(true, &reason));
    const int wikiPos = findAnchorPosition(tab, QStringLiteral("qingmo-wiki:"));
    QVERIFY(wikiPos >= 0);
    const QPoint wikiPoint = pointForCharPosition(tab, wikiPos);
    sendPreviewClick(tab.preview()->viewport(), wikiPoint);
    pump(20);
    QCOMPARE(wikiSpy.count(), 1);
    QVERIFY(!overlay->isVisible());
    QVERIFY(!tab.hasActiveIrEdit());

    QVERIFY(tab.setIrModeEnabled(false, &reason));
}

void TestIrUi::editCommitUndoAndOutsideClick()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral(
        "# 标题\n\n"
        "第一段原文\n\n"
        "第二段原文\n");
    tab.setUntitledText(md);
    pump();
    QVERIFY(!tab.isModified());
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));

    // 修改第一段并 Ctrl+Enter 提交。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("第一段原文")));
    replaceOverlayText(tab, QStringLiteral("第一段已修改"));
    QPlainTextEdit* edit = overlayTextEdit(tab);
    QTest::keyClick(edit, Qt::Key_Return, Qt::ControlModifier);
    pump(30);
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(!overlayOf(tab)->isVisible());
    QCOMPARE(tab.editor()->toPlainText(),
             QStringLiteral("# 标题\n\n第一段已修改\n\n第二段原文\n"));
    QVERIFY(tab.isModified());
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("第一段已修改")));
    QVERIFY(!tab.preview()->toPlainText().contains(QStringLiteral("第一段原文")));

    // 一次 undo 恢复原块，块外内容不变。
    tab.editor()->undo();
    pump(20);
    QCOMPARE(tab.editor()->toPlainText(), md);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("第一段原文")), 2000);

    // 再次编辑第一段并用点击浮层外部提交（点击不再打开其他块）。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("第一段原文")));
    replaceOverlayText(tab, QStringLiteral("外部点击提交"));
    const QPoint outside = pointForPreviewBlock(tab, QStringLiteral("标题"));
    QVERIFY(outside.x() >= 0);
    sendPreviewClick(tab.preview()->viewport(), outside);
    pump(30);
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(!overlayOf(tab)->isVisible());
    QCOMPARE(tab.editor()->toPlainText(),
             QStringLiteral("# 标题\n\n外部点击提交\n\n第二段原文\n"));

    // 连续编辑不同块（第二段）。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("第二段原文")));
    replaceOverlayText(tab, QStringLiteral("第二段已改"));
    QTest::keyClick(overlayTextEdit(tab), Qt::Key_Enter, Qt::ControlModifier);
    pump(30);
    QVERIFY(!tab.hasActiveIrEdit());
    QCOMPARE(tab.editor()->toPlainText(),
             QStringLiteral("# 标题\n\n外部点击提交\n\n第二段已改\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("第二段已改")), 2000);

    // Tab 在浮层内缩进且焦点不跳出。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("第二段已改")));
    QPlainTextEdit* edit2 = overlayTextEdit(tab);
    edit2->setFocus();
    QTextCursor endCursor = edit2->textCursor();
    endCursor.movePosition(QTextCursor::End);
    edit2->setTextCursor(endCursor);
    QTest::keyClick(edit2, Qt::Key_Tab);
    pump(10);
    QVERIFY(edit2->hasFocus());
    QVERIFY(edit2->toPlainText().endsWith(QStringLiteral("    ")));
    QTest::keyClick(edit2, Qt::Key_Escape);
    pump(10);
    QVERIFY(!tab.hasActiveIrEdit());

    QVERIFY(tab.setIrModeEnabled(false, &reason));
}

void TestIrUi::escCancelZeroSideEffects()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral("# 标题\n\n待取消段落 DELTA\n\n结尾段落\n");
    tab.setUntitledText(md);
    pump();
    const QString sourceBefore = tab.editor()->toPlainText();
    const bool modifiedBefore = tab.isModified();
    const bool undoBefore = tab.editor()->document()->isUndoAvailable();
    const QString previewBefore = tab.preview()->toPlainText();
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(openBlockOverlay(tab, QStringLiteral("待取消段落")));
    QPlainTextEdit* edit = overlayTextEdit(tab);
    QVERIFY(edit != nullptr);
    edit->selectAll();
    QTest::keyClicks(edit, QStringLiteral("DISCARDED BUFFER"));
    QVERIFY(edit->toPlainText().contains(QStringLiteral("DISCARDED")));
    QTest::keyClick(edit, Qt::Key_Escape);
    pump(20);
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(!overlayOf(tab)->isVisible());
    QCOMPARE(tab.editor()->toPlainText(), sourceBefore);
    QCOMPARE(tab.isModified(), modifiedBefore);
    QCOMPARE(tab.editor()->document()->isUndoAvailable(), undoBefore);
    QCOMPARE(tab.preview()->toPlainText(), previewBefore);

    // 浮层内输入后重新打开应恢复源块原文，旧缓冲不残留。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("待取消段落")));
    QCOMPARE(overlayTextEdit(tab)->toPlainText(),
             QStringLiteral("待取消段落 DELTA"));
    tab.cancelIrBlockEdit();
    QCOMPARE(tab.editor()->toPlainText(), sourceBefore);
    QVERIFY(tab.setIrModeEnabled(false, &reason));
}

void TestIrUi::autoCommitLifecycle()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString savePath = dir.filePath(QStringLiteral("auto.md"));
    {
        DocumentTab tab;
        QVERIFY(showTab(tab));
        tab.setUntitledText(QStringLiteral("# 保存\n\n保存前段落\n"));
        pump();
        QString reason;
        QVERIFY(tab.setIrModeEnabled(true, &reason));
        QVERIFY(openBlockOverlay(tab, QStringLiteral("保存前段落")));
        replaceOverlayText(tab, QStringLiteral("保存前已改"));
        QString err;
        QVERIFY2(tab.saveToFile(savePath, &err), qPrintable(err));
        QVERIFY(!tab.hasActiveIrEdit());
        QVERIFY(!tab.isModified());
        const QString disk = readTextFile(savePath);
        QVERIFY(disk.contains(QStringLiteral("保存前已改")));
        QVERIFY(!disk.contains(QStringLiteral("保存前段落")));
        QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("保存前已改")));
        QVERIFY(tab.setIrModeEnabled(false, &reason));
    }
    {
        DocumentTab tab;
        QVERIFY(showTab(tab));
        const QString md = QStringLiteral("# 模式切换\n\n切换前段落\n");
        tab.setUntitledText(md);
        pump();
        QString reason;
        QVERIFY(tab.setIrModeEnabled(true, &reason));
        QVERIFY(openBlockOverlay(tab, QStringLiteral("切换前段落")));
        replaceOverlayText(tab, QStringLiteral("切换已提交"));
        QVERIFY2(tab.setIrModeEnabled(false, &reason), qPrintable(reason));
        QVERIFY(!tab.isIrModeEnabled());
        QVERIFY(!tab.hasActiveIrEdit());
        QCOMPARE(tab.editor()->toPlainText(),
                 QStringLiteral("# 模式切换\n\n切换已提交\n"));
        QVERIFY(tab.editor()->isVisible());
        QVERIFY(tab.preview()->isVisible());
    }
}

void TestIrUi::themeResizeScrollAndStaleSource()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QString md = QStringLiteral("# 主题测试\n\n第一段落 EDIT_ME\n\n---\n\n");
    for (int i = 0; i < 40; ++i) {
        md += QStringLiteral("长文段落 %1：用于撑开滚动区域并验证滚动与重排。\n\n").arg(i);
    }
    tab.setUntitledText(md);
    pump();
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));

    // 主题切换：自动提交活跃浮层并重建锚点映射（切到深色 ink）。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("第一段落 EDIT_ME")));
    replaceOverlayText(tab, QStringLiteral("主题修改已提交"));
    tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    pump(30);
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("主题修改已提交")));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("主题修改已提交")));
    // 主题切换后映射仍有效：可再次点击打开浮层。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("主题修改已提交")));
    tab.cancelIrBlockEdit();

    // 结构型主题（Purple 标题竖条表格 / 公文自动编号与红色分隔线）切换后映射仍有效。
    tab.setTheme(makeThemeById(QStringLiteral("purple")), true);
    pump(30);
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(openBlockOverlay(tab, QStringLiteral("主题修改已提交")));
    tab.cancelIrBlockEdit();
    tab.setTheme(makeThemeById(QStringLiteral("gongwen")), true);
    pump(30);
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(openBlockOverlay(tab, QStringLiteral("主题修改已提交")));
    QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("主题修改已提交"));
    tab.cancelIrBlockEdit();

    // 外观变更（行距/页边距）自动提交并保持 IR。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("主题修改已提交")));
    replaceOverlayText(tab, QStringLiteral("外观修改已提交"));
    AppearanceSettings appearance;
    appearance.lineHeight = 1.4;
    appearance.pageMarginPx = 40;
    tab.setAppearanceSettings(appearance);
    pump(30);
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(tab.isIrModeEnabled());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("外观修改已提交")));
    QVERIFY(openBlockOverlay(tab, QStringLiteral("外观修改已提交")));
    tab.cancelIrBlockEdit();

    // 窗口 resize：浮层重定位/保持可见且不崩溃，随后仍能命中映射。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("外观修改已提交")));
    tab.resize(820, 560);
    pump(60);
    IrBlockEditor* overlay = overlayOf(tab);
    QVERIFY(overlay != nullptr);
    if (overlay->isVisible()) {
        QVERIFY(overlay->geometry().intersects(tab.preview()->viewport()->rect()));
    }
    tab.cancelIrBlockEdit();
    QVERIFY(tab.hasActiveIrEdit() == false);
    tab.resize(1040, 700);
    pump(40);
    QVERIFY(openBlockOverlay(tab, QStringLiteral("外观修改已提交")));
    tab.cancelIrBlockEdit();

    // 预览滚动：自动提交活跃浮层并关闭，数据保留。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("外观修改已提交")));
    replaceOverlayText(tab, QStringLiteral("滚动自动提交"));
    QScrollBar* sb = tab.preview()->verticalScrollBar();
    QVERIFY(sb != nullptr);
    sb->setValue(qMin(sb->maximum(), sb->value() + 120));
    pump(30);
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("滚动自动提交")));

    // 源文被直接外部改动：提交拒绝覆盖，保留外部修改。
    QVERIFY(openBlockOverlay(tab, QStringLiteral("滚动自动提交")));
    replaceOverlayText(tab, QStringLiteral("不应覆盖外部"));
    QTextDocument* edoc = tab.editor()->document();
    const int pos = tab.editor()->toPlainText().indexOf(QStringLiteral("滚动自动提交"));
    QVERIFY(pos >= 0);
    QTextCursor external(edoc);
    external.setPosition(pos);
    external.setPosition(pos + QStringLiteral("滚动自动提交").size(), QTextCursor::KeepAnchor);
    external.insertText(QStringLiteral("外部直接修改"));
    pump(10);
    QString err;
    QVERIFY(!tab.commitIrBlockEdit(&err));
    QVERIFY(!err.isEmpty());
    QVERIFY(err.contains(QStringLiteral("外部修改")));
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("外部直接修改")));
    QVERIFY(!tab.editor()->toPlainText().contains(QStringLiteral("不应覆盖外部")));
    QVERIFY(tab.hasActiveIrEdit());
    tab.cancelIrBlockEdit();
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("外部直接修改")));

    QVERIFY(tab.setIrModeEnabled(false, &reason));
}

void TestIrUi::mappingOtherBlocks()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    const QString md = QStringLiteral(
        "> 引用内容 QUOTE\n\n"
        "```cpp\n"
        "int x = 1;\n"
        "```\n\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| 值1 | 值2 |\n\n"
        "段落前\n\n"
        "---\n\n"
        "段落后\n");
    tab.setUntitledText(md);
    pump();
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));

    // 引用块。
    QVERIFY2(openBlockOverlay(tab, QStringLiteral("引用内容 QUOTE")), "点击引用块应打开浮层");
    QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("> 引用内容 QUOTE"));
    tab.cancelIrBlockEdit();

    // 围栏代码块（整块源码）。
    QVERIFY2(openBlockOverlay(tab, QStringLiteral("int x = 1;")), "点击代码块应打开浮层");
    QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("```cpp\nint x = 1;\n```"));
    tab.cancelIrBlockEdit();

    // GFM 表格：点击单元格映射整表源块。
    QVERIFY2(openBlockOverlay(tab, QStringLiteral("值1")), "点击表格应打开浮层");
    QCOMPARE(overlayTextEdit(tab)->toPlainText(),
             QStringLiteral("| 列A | 列B |\n| --- | --- |\n| 值1 | 值2 |"));
    tab.cancelIrBlockEdit();

    // 原生分隔线（无锚点，走特殊块间隙映射）。
    QTextDocument* doc = tab.preview()->document();
    QTextBlock hrBlock;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)) {
            hrBlock = b;
            break;
        }
    }
    QVERIFY2(hrBlock.isValid(), "预览应包含原生分隔线块");
    {
        const bool opened = openBlockOverlayByFinder(tab, [](QTextDocument* d) {
            for (QTextBlock b = d->begin(); b.isValid(); b = b.next()) {
                if (b.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)) {
                    return b;
                }
            }
            return QTextBlock();
        });
        QVERIFY2(opened, "点击分隔线应打开浮层");
        QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("---"));
        tab.cancelIrBlockEdit();
    }
    QVERIFY(tab.setIrModeEnabled(false, &reason));

    // Front Matter 卡片映射 + 脚注单组可进入 IR。
    tab.setUntitledText(QStringLiteral(
        "---\n"
        "title: 测试文档\n"
        "tags: [a, b]\n"
        "---\n\n"
        "正文第一段 FM_BODY。\n"));
    pump();
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("Front Matter")));
    QVERIFY2(openBlockOverlay(tab, QStringLiteral("Front Matter")), "点击 Front Matter 卡片应打开浮层");
    QCOMPARE(overlayTextEdit(tab)->toPlainText(),
             QStringLiteral("---\ntitle: 测试文档\ntags: [a, b]\n---"));
    tab.cancelIrBlockEdit();
    QVERIFY(openBlockOverlay(tab, QStringLiteral("FM_BODY")));
    QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("正文第一段 FM_BODY。"));
    tab.cancelIrBlockEdit();
    QVERIFY(tab.setIrModeEnabled(false, &reason));

    tab.setUntitledText(QStringLiteral("正文引用[^1]\n\n[^1]: 脚注内容 NOTE_BODY\n"));
    pump();
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("NOTE_BODY")));
    QVERIFY(openBlockOverlay(tab, QStringLiteral("正文引用")));
    QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("正文引用[^1]"));
    tab.cancelIrBlockEdit();
    // 脚注区域当前只读：点击提示暂不支持即时编辑，不打开浮层、不破坏源文。
    {
        QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);
        QVERIFY(clickPreviewBlock(tab, QStringLiteral("NOTE_BODY")));
        QVERIFY(!tab.hasActiveIrEdit());
        bool sawUnsupported = false;
        for (const QList<QVariant>& args : statusSpy) {
            if (args.at(0).toString().contains(QStringLiteral("不支持"))) {
                sawUnsupported = true;
            }
        }
        QVERIFY(sawUnsupported);
    }
    QVERIFY(tab.setIrModeEnabled(false, &reason));

    // 公式块与 Mermaid 块（渲染成功走图片特殊块映射，失败走错误文本锚点）。
    tab.setUntitledText(QStringLiteral(
        "$$\n"
        "x^2 + y^2 = 1\n"
        "$$\n\n"
        "```mermaid\n"
        "flowchart LR\n"
        "  A --> B\n"
        "```\n\n"
        "结尾段落\n"));
    pump();
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY2(findImagePosition(tab) >= 0, "公式块应渲染为图片");
    {
        // 点击公式图片所在块中心（图片块仅含图片对象）；首击落空时按最新布局重试。
        const bool opened = openBlockOverlayByFinder(tab, [](QTextDocument* d) {
            return findImageBlockWithScheme(d, QStringLiteral("qingmo-math://"));
        });
        QVERIFY2(opened, "点击公式块应打开浮层");
        QCOMPARE(overlayTextEdit(tab)->toPlainText(),
                 QStringLiteral("$$\nx^2 + y^2 = 1\n$$"));
        tab.cancelIrBlockEdit();
    }
    {
        // 找到 Mermaid 图片块（图片名 qingmo-diagram://）。
        doc = tab.preview()->document();
        int diagramPos = -1;
        for (QTextBlock b = doc->begin(); b.isValid() && diagramPos < 0; b = b.next()) {
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                if (f.isValid() && f.charFormat().isImageFormat()
                    && f.charFormat().toImageFormat().name().startsWith(QStringLiteral("qingmo-diagram://"))) {
                    diagramPos = f.position();
                    break;
                }
            }
        }
        if (diagramPos >= 0) {
            const QPoint p = pointForCharPosition(tab, diagramPos);
            sendPreviewClick(tab.preview()->viewport(), p);
            pump(60);
            // 图表图片是 qingmo-view:// 链接：优先打开原有图表查看器，不打开块浮层。
            ImageViewerDialog* viewer = tab.findChild<ImageViewerDialog*>();
            QVERIFY2(viewer != nullptr, "点击 Mermaid 图表应打开查看器");
            QVERIFY(!tab.hasActiveIrEdit());
            if (viewer) {
                viewer->close();
            }
            pump(20);
        }
    }
    QVERIFY(tab.setIrModeEnabled(false, &reason));

    // 行内公式：位于段首时锚点跳过公式 span；整段仅行内公式时走图片特殊块映射。
    tab.setUntitledText(QStringLiteral(
        "$a+b$ 开头公式段落 INLINE_MATH\n\n"
        "$c^2$\n\n"
        "结尾段落\n"));
    pump();
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("开头公式段落")));
    QVERIFY2(openBlockOverlay(tab, QStringLiteral("开头公式段落")), "段首行内公式段落应可点击编辑");
    QCOMPARE(overlayTextEdit(tab)->toPlainText(),
             QStringLiteral("$a+b$ 开头公式段落 INLINE_MATH"));
    tab.cancelIrBlockEdit();
    {
        auto findStandaloneMathBlock = [](QTextDocument* d) -> QTextBlock {
            if (!d) {
                return QTextBlock();
            }
            for (QTextBlock b = d->begin(); b.isValid(); b = b.next()) {
                QString plain = b.text();
                plain.remove(QChar::ObjectReplacementCharacter);
                if (!plain.trimmed().isEmpty()) {
                    continue;
                }
                for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                    const QTextFragment f = it.fragment();
                    if (f.isValid() && f.charFormat().isImageFormat()
                        && f.charFormat().toImageFormat().name().startsWith(QStringLiteral("qingmo-math://"))) {
                        return b;
                    }
                }
            }
            return QTextBlock();
        };
        QVERIFY2(findStandaloneMathBlock(tab.preview()->document()).isValid(),
                 "整段行内公式应渲染为图片");
        const bool opened = openBlockOverlayByFinder(tab, findStandaloneMathBlock);
        QVERIFY2(opened, "仅行内公式段落应可点击编辑");
        QCOMPARE(overlayTextEdit(tab)->toPlainText(), QStringLiteral("$c^2$"));
        tab.cancelIrBlockEdit();
    }
    QVERIFY(tab.setIrModeEnabled(false, &reason));
}

void TestIrUi::commitBecomesUnsupportedFallsBack()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral("# 标题\n\n将被替换为 HTML 块\n"));
    pump();
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    QVERIFY(openBlockOverlay(tab, QStringLiteral("将被替换为 HTML 块")));
    replaceOverlayText(tab, QStringLiteral("<div>原始 HTML</div>"));
    QTest::keyClick(overlayTextEdit(tab), Qt::Key_Return, Qt::ControlModifier);
    pump(40);
    // 源文修改已提交，但新结构不受 IR 支持 → 自动退出 IR 回退分屏并提示。
    QVERIFY(!tab.isIrModeEnabled());
    QVERIFY(!tab.hasActiveIrEdit());
    QVERIFY(tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("<div>原始 HTML</div>")));
}

void TestIrUi::mainWindowIntegration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString aPath = dir.filePath(QStringLiteral("a.md"));
    const QString bPath = dir.filePath(QStringLiteral("b.md"));
    const QString cPath = dir.filePath(QStringLiteral("c.md"));
    QVERIFY(writeTextFile(aPath, QStringLiteral("# 文档 A\n\nA 段落内容\n")));
    QVERIFY(writeTextFile(bPath, QStringLiteral("# 文档 B\n\nB 段落内容\n")));
    QVERIFY(writeTextFile(cPath, QStringLiteral("# 文档 C\n\nC 段落内容\n")));

    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    pump(30);

    QAction* irAction = window.findChild<QAction*>(QStringLiteral("ActionIrMode"));
    QVERIFY(irAction != nullptr);
    QVERIFY(irAction->isCheckable());
    QCOMPARE(irAction->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+I")));
    QVERIFY(irAction->statusTip().contains(QStringLiteral("即时渲染")));

    window.openFile(bPath);
    DocumentTab* tabB = findTabByPath(window, bPath);
    QVERIFY(tabB != nullptr);
    pump(30);
    QVERIFY(!tabB->isIrModeEnabled());
    QVERIFY(!irAction->isChecked());

    // 触发动作进入 IR。
    irAction->trigger();
    pump(50);
    QVERIFY(tabB->isIrModeEnabled());
    QVERIFY(irAction->isChecked());
    QVERIFY(tabB->preview()->toPlainText().contains(QStringLiteral("B 段落内容")));

    // 打开浮层并修改，切换标签前自动提交。
    QVERIFY(openBlockOverlay(*tabB, QStringLiteral("B 段落内容")));
    replaceOverlayText(*tabB, QStringLiteral("B 切换提交"));
    QTabWidget* tabs = mainTabs(window);
    QVERIFY(tabs != nullptr);
    window.openFile(aPath);
    DocumentTab* tabA = findTabByPath(window, aPath);
    QVERIFY(tabA != nullptr);
    pump(50);
    QVERIFY(!tabA->isIrModeEnabled());
    QVERIFY(!irAction->isChecked());
    QVERIFY(!tabB->hasActiveIrEdit());
    QVERIFY(tabB->editor()->toPlainText().contains(QStringLiteral("B 切换提交")));

    // 切回 tabB：动作 checked 同步为 true。
    tabs->setCurrentWidget(tabB);
    pump(40);
    QVERIFY(irAction->isChecked());
    QVERIFY(tabB->isIrModeEnabled());

    // 新打开的标签默认非 IR，动作取消勾选。
    window.openFile(cPath);
    DocumentTab* tabC = findTabByPath(window, cPath);
    QVERIFY(tabC != nullptr);
    pump(40);
    QVERIFY(!tabC->isIrModeEnabled());
    QVERIFY(!irAction->isChecked());

    // 快捷键 Ctrl+Alt+I 切换当前标签 IR（应用级拦截，规避表格插入快捷键冲突）。
    QWidget* target = QApplication::focusWidget() ? QApplication::focusWidget() : &window;
    QTest::keyClick(target, Qt::Key_I, Qt::ControlModifier | Qt::AltModifier);
    pump(50);
    QVERIFY(tabC->isIrModeEnabled());
    QVERIFY(irAction->isChecked());
    target = QApplication::focusWidget() ? QApplication::focusWidget() : &window;
    QTest::keyClick(target, Qt::Key_I, Qt::ControlModifier | Qt::AltModifier);
    pump(50);
    QVERIFY(!tabC->isIrModeEnabled());
    QVERIFY(!irAction->isChecked());

    // 与全预览模式互斥：IR 中触发全预览 → 先退出 IR 再进入全预览。
    tabs->setCurrentWidget(tabB);
    pump(40);
    QVERIFY(tabB->isIrModeEnabled());
    QAction* previewOnlyAction = findActionByText(window, QStringLiteral("全预览模式"));
    QVERIFY(previewOnlyAction != nullptr);
    previewOnlyAction->setChecked(true);
    pump(50);
    QVERIFY(!tabB->isIrModeEnabled());
    QVERIFY(tabB->isPreviewOnly());
    QVERIFY(previewOnlyAction->isChecked());
    QVERIFY(!irAction->isChecked());
    previewOnlyAction->setChecked(false);
    pump(30);
    QVERIFY(!tabB->isPreviewOnly());

    // 快捷键一览与关于文案包含 IR。
    QString shortcutsText;
    QTimer::singleShot(0, [&shortcutsText]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            shortcutsText = box->text();
            box->accept();
        }
    });
    QMetaObject::invokeMethod(&window, "showShortcuts", Qt::DirectConnection);
    QVERIFY(shortcutsText.contains(QStringLiteral("Ctrl+Alt+I")));
    QVERIFY(shortcutsText.contains(QStringLiteral("即时渲染")));
    QString aboutText;
    QTimer::singleShot(0, [&aboutText]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            aboutText = box->text();
            box->accept();
        }
    });
    QMetaObject::invokeMethod(&window, "showAbout", Qt::DirectConnection);
    QVERIFY(aboutText.contains(QStringLiteral("即时渲染")));
}

void TestIrUi::mainWindowExportPreCommit()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("export.md"));
    QVERIFY(writeTextFile(path, QStringLiteral("# 导出\n\n导出前段落\n")));

    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    pump(20);
    window.openFile(path);
    DocumentTab* tab = findTabByPath(window, path);
    QVERIFY(tab != nullptr);
    pump(30);
    QAction* irAction = window.findChild<QAction*>(QStringLiteral("ActionIrMode"));
    QVERIFY(irAction != nullptr);
    irAction->trigger();
    pump(40);
    QVERIFY(tab->isIrModeEnabled());
    QVERIFY(openBlockOverlay(*tab, QStringLiteral("导出前段落")));
    replaceOverlayText(*tab, QStringLiteral("导出前修改"));

    // 正常路径：导出动作首先提交浮层；若随后弹出文件对话框则取消它，验证已提交且不崩溃。
    QAction* exportHtml = findActionByText(window, QStringLiteral("导出为 HTML…"));
    QVERIFY(exportHtml != nullptr);
    bool exportDialogSeen = false;
    QTimer::singleShot(30, [&exportDialogSeen]() {
        if (QWidget* modal = QApplication::activeModalWidget()) {
            exportDialogSeen = true;
            modal->close();
        }
    });
    exportHtml->trigger();
    pump(80);
    QVERIFY(!tab->hasActiveIrEdit());
    QVERIFY(tab->editor()->toPlainText().contains(QStringLiteral("导出前修改")));
    Q_UNUSED(exportDialogSeen);

    // 冲突路径：源文已被外部改动 → 导出前提交失败并中止导出（不弹文件对话框）。
    QVERIFY(openBlockOverlay(*tab, QStringLiteral("导出前修改")));
    replaceOverlayText(*tab, QStringLiteral("导出冲突缓冲"));
    QTextDocument* edoc = tab->editor()->document();
    const int pos = tab->editor()->toPlainText().indexOf(QStringLiteral("导出前修改"));
    QVERIFY(pos >= 0);
    QTextCursor external(edoc);
    external.setPosition(pos);
    external.setPosition(pos + QStringLiteral("导出前修改").size(), QTextCursor::KeepAnchor);
    external.insertText(QStringLiteral("外部改写"));
    pump(10);
    exportDialogSeen = false;
    QTimer::singleShot(120, [&exportDialogSeen]() {
        if (QWidget* modal = QApplication::activeModalWidget()) {
            exportDialogSeen = true;
            modal->close();
        }
    });
    exportHtml->trigger();
    pump(120);
    QVERIFY(!exportDialogSeen);
    QVERIFY(tab->hasActiveIrEdit());
    QVERIFY(tab->editor()->toPlainText().contains(QStringLiteral("外部改写")));
    QVERIFY(!tab->editor()->toPlainText().contains(QStringLiteral("导出冲突缓冲")));
    tab->cancelIrBlockEdit();
}

void TestIrUi::previewRegressionBasics()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setUntitledText(QStringLiteral("# 回归\n\n段落内容\n"));
    pump();
    tab.setPreviewOnly(true);
    QVERIFY(tab.isPreviewOnly());
    QVERIFY(!tab.editor()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    tab.setPreviewOnly(false);
    QVERIFY(!tab.isPreviewOnly());
    QVERIFY(tab.editor()->isVisible());

    // 本地图片在 IR 中点击仍打开图片查看器，不打开块浮层。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imgPath = dir.filePath(QStringLiteral("pic.png"));
    QVERIFY(savePng(imgPath));
    const QString mdPath = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeTextFile(mdPath, QStringLiteral("![示例图](pic.png)\n\n图片下方段落\n")));
    QString error;
    QVERIFY2(tab.loadFile(mdPath, &error), qPrintable(error));
    pump(40);
    QString reason;
    QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
    const int imgPos = findImagePosition(tab);
    QVERIFY(imgPos >= 0);
    const QPoint imgPoint = pointForCharPosition(tab, imgPos);
    sendPreviewClick(tab.preview()->viewport(), imgPoint);
    pump(60);
    ImageViewerDialog* viewer = tab.findChild<ImageViewerDialog*>();
    QVERIFY2(viewer != nullptr, "点击本地图片应打开图片查看器");
    QVERIFY(!tab.hasActiveIrEdit());
    if (viewer) {
        viewer->close();
    }
    pump(20);
    QVERIFY(tab.setIrModeEnabled(false, &reason));
}

void TestIrUi::screenshotsLightDark()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString mdPath = dir.filePath(QStringLiteral("shot.md"));
    const QString md = QStringLiteral(
        "# 即时渲染演示\n\n"
        "这是一段用于展示浮层编辑体验的正文，包含 **粗体**、`行内代码` 与 [链接](https://example.com)。\n\n"
        "> 引用段落：源文是唯一真值。\n\n"
        "- 列表项 A\n"
        "- 列表项 B\n\n"
        "```cpp\nint value = 42;\n```\n");
    QVERIFY(writeTextFile(mdPath, md));

    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        // 独立 DocumentTab 测试中同步应用级样式表，模拟真实主窗口主题切换后的背景。
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        DocumentTab tab;
        QVERIFY(showTab(tab, themeId));
        QString error;
        QVERIFY2(tab.loadFile(mdPath, &error), qPrintable(error));
        pump(40);
        QString reason;
        QVERIFY2(tab.setIrModeEnabled(true, &reason), qPrintable(reason));
        pump(60);
        const QString suffix = themeId == QLatin1String("ink") ? QStringLiteral("dark")
                                                               : QStringLiteral("light");
        saveShot(tab, QStringLiteral("ir_%1_preview.png").arg(suffix));

        QVERIFY(openBlockOverlay(tab, QStringLiteral("展示浮层编辑体验")));
        QPlainTextEdit* edit = overlayTextEdit(tab);
        QVERIFY(edit != nullptr);
        edit->setFocus();
        QTextCursor endCursor = edit->textCursor();
        endCursor.movePosition(QTextCursor::End);
        edit->setTextCursor(endCursor);
        edit->insertPlainText(QStringLiteral("（草稿修改中）"));
        pump(40);
        saveShot(tab, QStringLiteral("ir_%1_overlay.png").arg(suffix));
        tab.cancelIrBlockEdit();
        QVERIFY(tab.setIrModeEnabled(false, &reason));
    }
    qApp->setStyleSheet(QString());
}

QTEST_MAIN(TestIrUi)
#include "test_ir_ui.moc"
