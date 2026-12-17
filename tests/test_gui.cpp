// QingMo - GUI 冒烟测试（offscreen），验证主窗口、预览、大纲与大文件策略
#include "core/draftstore.h"
#include "core/textfile.h"
#include "editor/codeeditor.h"
#include "ui/documenttab.h"
#include "ui/imageviewer.h"
#include "ui/mainwindow.h"
#include "ui/titlebar.h"
#include "theme.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStatusBar>
#include <QToolBar>
#include <QScreen>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextTable>
#include <QTextTableCellFormat>
#include <QTextTableFormat>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QUrl>
#include <QWheelEvent>
#include <QtTest>

#include <functional>

using namespace qingmo;

namespace {

void resetAppStyleForViewerTest()
{
    qApp->setStyleSheet(QString());
}

void sendViewerWheelEvent(QWidget* canvas, const QPointF& pos, const QPoint& angleDelta,
                          const QPoint& pixelDelta = QPoint())
{
    const QPointF globalPos(canvas->mapToGlobal(pos.toPoint()));
    QWheelEvent event(pos, globalPos, pixelDelta, angleDelta, Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(canvas, &event);
}

void sendViewerMouseMove(QWidget* canvas, const QPointF& pos, Qt::MouseButtons buttons = Qt::NoButton)
{
    const QPointF globalPos(canvas->mapToGlobal(pos.toPoint()));
    QMouseEvent event(QEvent::MouseMove, pos, globalPos, Qt::NoButton, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &event);
}

void sendViewerMouseButton(QWidget* canvas, QEvent::Type type, const QPointF& pos, Qt::MouseButton button,
                           Qt::MouseButtons buttons)
{
    const QPointF globalPos(canvas->mapToGlobal(pos.toPoint()));
    QMouseEvent event(type, pos, globalPos, button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &event);
}

void sendViewerDoubleClick(QWidget* canvas, const QPointF& pos)
{
    sendViewerMouseButton(canvas, QEvent::MouseButtonDblClick, pos, Qt::LeftButton, Qt::LeftButton);
}

struct ScopedEnvGuard {
    QByteArray name;
    bool hadValue = false;
    QByteArray oldValue;
    ScopedEnvGuard(const char* n, const QByteArray& value)
        : name(n)
    {
        hadValue = qEnvironmentVariableIsSet(n);
        oldValue = qgetenv(n);
        qputenv(n, value);
    }
    ~ScopedEnvGuard()
    {
        if (hadValue) {
            qputenv(name.constData(), oldValue);
        } else {
            qunsetenv(name.constData());
        }
    }
};

} // namespace

class TestGui : public QObject
{
    Q_OBJECT

private slots:
    void openFileShowsPreviewAndOutline();
    void editUpdatesPreviewDebounced();
    void savePreservesBomAndCrlf();
    void largeFileRendersIncrementally();
    void fullPreviewModeHidesEditor();
    void outlineClickJumpsPreviewToo();
    void externalModificationEmitsSignal();
    void draftAutosaveCreatesRecoverableDraft();
    void smartListContinuation();
    void imageInsertCreatesAsset();
    void themeSwitchingAndModes();
    void framelessCustomTitleBar();
    void knowledgeWikiLinksAndBacklinks();
    void themeTypographyFidelity();
    void mermaidDiagramRendersInPreview();
    void imageAndDiagramClickOpensViewer();
    void imageViewerFullScreenChrome();
    void imageViewerFitZoomAndAnchor();
    void imageViewerErrorStateAndLimits();
    void imageViewerHudAutoHideAndKeyboard();
    void imageViewerMouseDoubleClickPanAndMenu();
    void imageViewerThemeRenderingResponsive();
    void imageViewerSingleInstanceAndFocusReturn();
    void taskCheckboxToggleFromPreview();
    void themeLinkUnderlineAndCodeBlockBorders();
    void focusModeKeyboardExit();
    void menuBarHoverClearsOnLeave();
};

void TestGui::openFileShowsPreviewAndOutline()
{
    MainWindow window;
    const QString path = QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md");
    window.openFiles({path});
    QVERIFY(window.windowTitle().contains(QStringLiteral("welcome.md")));

    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QCOMPARE(tab->filePath(), QFileInfo(path).absoluteFilePath());
    QVERIFY(!tab->isModified());
    QVERIFY(tab->preview()->toPlainText().contains(QStringLiteral("青墨 QingMo")));
    QVERIFY(tab->preview()->toPlainText().contains(QStringLiteral("快速上手")));

    QTreeWidget* outline = window.findChild<QTreeWidget*>(QStringLiteral("OutlineTree"));
    QVERIFY(outline != nullptr);
    QVERIFY(outline->topLevelItemCount() >= 1);
    QTreeWidgetItem* rootItem = outline->topLevelItem(0);
    QVERIFY(rootItem != nullptr);
    QVERIFY(rootItem->text(0).contains(QStringLiteral("青墨")));
    QVERIFY(rootItem->childCount() >= 3);
}

void TestGui::editUpdatesPreviewDebounced()
{
    DocumentTab tab;
    tab.resize(800, 600);
    tab.setUntitledText(QStringLiteral("# 标题\n\n初始内容"));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("初始内容")));

    QTextCursor c(tab.editor()->document());
    c.movePosition(QTextCursor::End);
    c.insertText(QStringLiteral("\n\n新增段落 UNIQUE_TOKEN_42"));
    QCOMPARE(tab.editor()->toPlainText().contains(QStringLiteral("UNIQUE_TOKEN_42")), true);
    // 防抖 160ms 后预览应更新
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("UNIQUE_TOKEN_42")), 2000);
}

void TestGui::savePreservesBomAndCrlf()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString src = dir.filePath(QStringLiteral("crlf.md"));
    const QString dst = dir.filePath(QStringLiteral("saved.md"));

    QByteArray bytes("\xEF\xBB\xBF", 3);
    bytes.append("# 标题\r\n\r\n正文内容\r\n");
    {
        QFile f(src);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(bytes);
    }

    DocumentTab tab;
    QString err;
    QVERIFY2(tab.loadFile(src, &err), qPrintable(err));
    QCOMPARE(tab.metaLabel(), QStringLiteral("UTF-8 BOM · CRLF"));

    QTextCursor c(tab.editor()->document());
    c.movePosition(QTextCursor::End);
    c.insertText(QStringLiteral("追加一行"));
    QVERIFY2(tab.saveToFile(dst, &err), qPrintable(err));

    QFile rf(dst);
    QVERIFY(rf.open(QIODevice::ReadOnly));
    const QByteArray out = rf.readAll();
    QVERIFY(out.startsWith("\xEF\xBB\xBF"));
    QVERIFY(out.contains("\r\n"));
    // 所有换行都应是 CRLF（不出现裸 LF）
    for (int i = 0; i < out.size(); ++i) {
        if (out.at(i) == '\n') {
            QVERIFY(i > 0 && out.at(i - 1) == '\r');
        }
    }
    QVERIFY(QString::fromUtf8(out).contains(QStringLiteral("追加一行")));
}

void TestGui::largeFileRendersIncrementally()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("big.md"));

    // 约 60 万字符（与真实"超大"文档同量级），走分块增量渲染路径
    const int targetChars = 604000;
    QString big;
    big.reserve(targetChars + 2048);
    big += QStringLiteral("# 大文件标题\n\n");
    const QString unit = QStringLiteral(
        "## 章节 Section\n\n"
        "这是一段用于测试超大文档预览的中文与 English mixed 文本，包含 **粗体**、`inline code`。\n\n"
        "- 列表项一\n- 列表项二\n\n"
        "| 列 A | 列 B |\n| --- | --- |\n| 1 | 2 |\n\n");
    while (big.size() < targetChars) {
        big += unit;
    }
    big += QStringLiteral("\n尾部唯一标记 END_OF_BIG_DOC\n");
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(big.toUtf8());
    }

    DocumentTab tab;
    tab.resize(1000, 700);
    QString err;
    QVERIFY2(tab.loadFile(path, &err), qPrintable(err));
    QVERIFY(tab.editor()->document()->characterCount() > DocumentTab::kSyncPreviewMaxChars);

    // 加载后应开始分块渲染，而不是停在"暂停预览"提示；最终完整内容（含尾部标记）都要出现
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("尾部唯一标记 END_OF_BIG_DOC")),
                             60000);
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("大文件标题")));
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("章节 Section")));
    QVERIFY(!tab.preview()->toPlainText().contains(QStringLiteral("已暂停自动预览")));
}


void TestGui::fullPreviewModeHidesEditor()
{
    MainWindow window;
    window.openFiles({QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md")});
    window.resize(1000, 650);
    window.show();
    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QVERIFY(!tab->isPreviewOnly());
    QVERIFY(tab->editor()->isVisibleTo(tab));

    QAction* previewOnlyAction = nullptr;
    for (QAction* a : window.findChildren<QAction*>()) {
        if (a->text().contains(QStringLiteral("全预览模式"))) {
            previewOnlyAction = a;
            break;
        }
    }
    QVERIFY(previewOnlyAction != nullptr);
    QVERIFY(previewOnlyAction->isCheckable());
    previewOnlyAction->trigger();
    QVERIFY(previewOnlyAction->isChecked());
    QVERIFY(tab->isPreviewOnly());
    QVERIFY(!tab->editor()->isVisibleTo(tab));
    QVERIFY(tab->preview()->isVisibleTo(tab));

    previewOnlyAction->trigger();
    QVERIFY(!previewOnlyAction->isChecked());
    QVERIFY(!tab->isPreviewOnly());
    QVERIFY(tab->editor()->isVisibleTo(tab));
}

void TestGui::outlineClickJumpsPreviewToo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("outline.md"));
    QString md;
    md += QStringLiteral("# 顶层标题\n\n");
    for (int i = 0; i < 60; ++i) {
        md += QStringLiteral("## 章节标题 %1\n\n").arg(i);
        for (int p = 0; p < 8; ++p) {
            md += QStringLiteral("这是第 %1 节第 %2 段正文，用于撑开预览区域高度以验证大纲跳转。\n\n").arg(i).arg(p);
        }
    }
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(md.toUtf8());
    }

    MainWindow window;
    window.resize(1100, 650);
    window.openFiles({path});
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QTreeWidget* outline = window.findChild<QTreeWidget*>(QStringLiteral("OutlineTree"));
    QVERIFY(outline != nullptr);
    QTabWidget* sidebar = window.findChild<QTabWidget*>(QStringLiteral("SidebarTabs"));
    QVERIFY(sidebar != nullptr);
    sidebar->setCurrentWidget(outline);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("章节标题 59")), 3000);

    // 顶层标题一个 + 60 个二级标题作为其子项
    QTreeWidgetItem* rootItem = outline->topLevelItem(0);
    QVERIFY(rootItem != nullptr);
    QCOMPARE(rootItem->childCount(), 60);
    QTreeWidgetItem* target = rootItem->child(50);
    QVERIFY(target != nullptr);
    QCOMPARE(target->text(0), QStringLiteral("章节标题 50"));
    outline->scrollToItem(target);
    QApplication::processEvents();
    const QRect rect = outline->visualItemRect(target);
    QVERIFY(!rect.isEmpty());
    QTest::mouseClick(outline->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());

    QTRY_VERIFY(tab->editor()->textCursor().blockNumber() > 400);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->verticalScrollBar()->value() > 0, 2000);
    // 预览应滚动到对应章节附近，而不是停在开头
    QVERIFY(tab->preview()->textCursor().block().text().contains(QStringLiteral("章节标题 50")));
}

void TestGui::externalModificationEmitsSignal()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("watch.md"));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("# 初始\n\n内容\n");
    }
    DocumentTab tab;
    QString err;
    QVERIFY2(tab.loadFile(path, &err), qPrintable(err));
    QSignalSpy changed(&tab, &DocumentTab::externalFileChanged);
    QVERIFY(changed.isValid());
    QTest::qWait(40);

    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("# 外部修改\n\n外部程序写入了更长的内容。\n");
    }
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 5000);
    QCOMPARE(changed.at(0).at(0).toString(), QFileInfo(path).absoluteFilePath());
    tab.acceptExternalChange();
}

void TestGui::draftAutosaveCreatesRecoverableDraft()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("draft.md"));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("# 草稿\n");
    }
    MainWindow window;
    window.openFiles({path});
    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);

    QTextCursor c(tab->editor()->document());
    c.movePosition(QTextCursor::End);
    c.insertText(QStringLiteral("\n未保存的草稿内容 DRAFT_TOKEN\n"));
    QVERIFY(tab->isModified());

    const QString draftDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                             + QStringLiteral("/drafts");
    DraftStore store(draftDir);
    const QString absPath = QFileInfo(path).absoluteFilePath();
    const QString expectedId = DraftStore::idForPath(absPath);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
                                 for (const Draft& d : store.list()) {
                                     if (d.id == expectedId
                                         && d.text.contains(QStringLiteral("DRAFT_TOKEN"))) {
                                         return true;
                                     }
                                 }
                                 return false;
                             })(),
                             4000);
    store.remove(expectedId);
}


void TestGui::smartListContinuation()
{
    CodeEditor editor;
    editor.show();
    editor.setPlainText(QStringLiteral("- item"));
    QTextCursor c = editor.textCursor();
    c.movePosition(QTextCursor::End);
    editor.setTextCursor(c);
    QTest::keyClick(&editor, Qt::Key_Return);
    QCOMPARE(editor.toPlainText(), QStringLiteral("- item\n- "));

    editor.setPlainText(QStringLiteral("1. first"));
    c = editor.textCursor();
    c.movePosition(QTextCursor::End);
    editor.setTextCursor(c);
    QTest::keyClick(&editor, Qt::Key_Return);
    QCOMPARE(editor.toPlainText(), QStringLiteral("1. first\n2. "));

    editor.setPlainText(QStringLiteral("- [ ] task"));
    c = editor.textCursor();
    c.movePosition(QTextCursor::End);
    editor.setTextCursor(c);
    QTest::keyClick(&editor, Qt::Key_Return);
    QCOMPARE(editor.toPlainText(), QStringLiteral("- [ ] task\n- [ ] "));

    // 空列表项回车退出列表
    QTest::keyClick(&editor, Qt::Key_Return);
    QVERIFY(!editor.toPlainText().endsWith(QStringLiteral("- ")));
}

void TestGui::imageInsertCreatesAsset()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("img.md"));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("# 图片\n\n");
    }
    DocumentTab tab;
    QString err;
    QVERIFY2(tab.loadFile(path, &err), qPrintable(err));
    QImage img(24, 16, QImage::Format_ARGB32);
    img.fill(Qt::red);
    tab.insertImage(img);
    const QString text = tab.editor()->toPlainText();
    QVERIFY(text.contains(QStringLiteral("![图片](assets/image-")));
    const int start = text.indexOf(QStringLiteral("assets/image-"));
    const int end = text.indexOf(QLatin1Char(')'), start);
    const QString rel = text.mid(start, end - start);
    const QString abs = dir.filePath(rel);
    QVERIFY2(QFileInfo::exists(abs), qPrintable(abs));
    QImage saved(abs);
    QCOMPARE(saved.size(), QSize(24, 16));
    QVERIFY(tab.isModified());
}

void TestGui::themeSwitchingAndModes()
{
    MainWindow window;
    window.openFiles({QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md")});
    window.resize(1000, 650);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);

    // 主题切换：至少 9 套内置主题，切换后样式表与勾选状态变化
    QList<QAction*> themeActions;
    for (QAction* a : window.findChildren<QAction*>()) {
        if (a->isCheckable() && a->data().toString() == QStringLiteral("tokyo")) {
            themeActions.append(a);
        }
    }
    QVERIFY(!themeActions.isEmpty());
    QAction* tokyo = themeActions.first();
    tokyo->trigger();
    QVERIFY(tokyo->isChecked());
    QVERIFY(qApp->styleSheet().contains(QStringLiteral("#7AA2F7"), Qt::CaseInsensitive));

    // 打字机模式
    QAction* typewriter = nullptr;
    QAction* focus = nullptr;
    for (QAction* a : window.findChildren<QAction*>()) {
        if (a->text().contains(QStringLiteral("打字机模式"))) {
            typewriter = a;
        } else if (a->text().contains(QStringLiteral("专注模式"))) {
            focus = a;
        }
    }
    QVERIFY(typewriter != nullptr);
    QVERIFY(focus != nullptr);
    typewriter->trigger();
    QVERIFY(typewriter->isChecked());
    QVERIFY(tab->editor()->isTypewriterMode());

    // 专注模式：隐藏菜单栏 / 工具栏 / 侧栏 / 状态栏
    focus->trigger();
    QVERIFY(focus->isChecked());
    QMenuBar* appMenu = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(appMenu != nullptr);
    QVERIFY(!appMenu->isVisible());
    QVERIFY(!window.statusBar()->isVisible());
    focus->trigger();
    QVERIFY(!focus->isChecked());
    QVERIFY(appMenu->isVisible());
    QVERIFY(window.statusBar()->isVisible());
}

void TestGui::framelessCustomTitleBar()
{
    MainWindow window;
    window.openFiles({QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md")});
    window.resize(1000, 650);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.windowFlags() & Qt::FramelessWindowHint);
    QWidget* titleBar = window.findChild<QWidget*>(QStringLiteral("TitleBar"));
    QVERIFY(titleBar != nullptr);
    QVERIFY(!titleBar->isHidden());
    QMenuBar* appMenu = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(appMenu != nullptr);
    QStringList menuTitles;
    for (QAction* a : appMenu->actions()) {
        menuTitles.append(a->text());
    }
    QVERIFY(menuTitles.contains(QStringLiteral("文件")));
    QVERIFY(menuTitles.contains(QStringLiteral("编辑")));
    QVERIFY(menuTitles.contains(QStringLiteral("视图")));
    QVERIFY(menuTitles.contains(QStringLiteral("帮助")));
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("MinButton")) != nullptr);
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("MaxButton")) != nullptr);
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("CloseButton")) != nullptr);
}

void TestGui::knowledgeWikiLinksAndBacklinks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString targetPath = dir.path() + QStringLiteral("/目标笔记.md");
    const QString sourcePath = dir.path() + QStringLiteral("/来源.md");
    {
        QFile f(targetPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QStringLiteral("# 目标笔记\n\n## 二级标题\n\n目标正文。\n").toUtf8());
    }
    {
        QFile f(sourcePath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QStringLiteral("# 来源\n\n[[目标笔记#二级标题|跳转到目标]]\n\n#知识\n").toUtf8());
    }

    MainWindow window;
    window.openFolder(dir.path());
    window.openFile(sourcePath);

    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("来源")), 3000);
    QVERIFY(tab->preview()->toHtml().contains(QStringLiteral("qingmo-wiki:")));

    // 预览中 wiki 链接被转换成可点击锚点；点击后由主窗口打开目标笔记并定位到标题
    QSignalSpy wikiSpy(tab, &DocumentTab::wikiLinkActivated);
    const QUrl wikiUrl(QStringLiteral("qingmo-wiki:%E7%9B%AE%E6%A0%87%E7%AC%94%E8%AE%B0%23%E4%BA%8C%E7%BA%A7%E6%A0%87%E9%A2%98"));
    QVERIFY(QMetaObject::invokeMethod(tab, "onAnchorClicked", Q_ARG(QUrl, wikiUrl)));
    QVERIFY(!wikiSpy.isEmpty());
    DocumentTab* targetTab = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((targetTab = [&]() -> DocumentTab* {
        for (DocumentTab* t : window.findChildren<DocumentTab*>()) {
            if (t->filePath() == QFileInfo(targetPath).absoluteFilePath()) {
                return t;
            }
        }
        return nullptr;
    }()) != nullptr, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(targetTab->editor()->textCursor().blockNumber(), 2, 3000);

    // 当前打开目标笔记后，侧栏链接面板应显示来自 来源.md 的反向链接
    QTreeWidget* linksTree = window.findChild<QTreeWidget*>(QStringLiteral("BacklinksTree"));
    QVERIFY(linksTree != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(linksTree->topLevelItemCount() > 0
                                 && linksTree->topLevelItem(0)->text(0).contains(QStringLiteral("反向链接 (1)")),
                             3000);
    QTreeWidgetItem* backlinksGroup = linksTree->topLevelItem(0);
    QVERIFY(backlinksGroup->childCount() >= 1);
    QVERIFY(backlinksGroup->child(0)->text(0).contains(QStringLiteral("来源.md")));

    // 知识库菜单包含数据库视图 / 闪卡复习 / 模板片段
    bool hasKnowledgeMenu = false;
    for (QAction* menuAction : window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"))->actions()) {
        if (menuAction->text() == QStringLiteral("知识库")) {
            hasKnowledgeMenu = true;
            QStringList texts;
            for (QAction* a : menuAction->menu()->actions()) {
                if (!a->isSeparator()) {
                    texts << a->text();
                }
            }
            QVERIFY(texts.contains(QStringLiteral("数据库视图")));
            QVERIFY(texts.contains(QStringLiteral("闪卡复习")));
            QVERIFY(texts.contains(QStringLiteral("模板片段…")));
        }
    }
    QVERIFY(hasKnowledgeMenu);

    // 模板片段对话框可从菜单动作打开，并能把模板插入当前编辑器
    QAction* templateAction = nullptr;
    for (QAction* menuAction : window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"))->actions()) {
        if (menuAction->text() == QStringLiteral("知识库")) {
            for (QAction* a : menuAction->menu()->actions()) {
                if (a->text() == QStringLiteral("模板片段…")) {
                    templateAction = a;
                }
            }
        }
    }
    QVERIFY(templateAction != nullptr);
    templateAction->trigger();
    QWidget* templateDialog = window.findChild<QWidget*>(QStringLiteral("TemplateDialog"));
    QVERIFY(templateDialog != nullptr);
    QVERIFY(templateDialog->isVisible());
    templateDialog->close();
}

void TestGui::themeTypographyFidelity()
{
    DocumentTab tab;
    tab.resize(880, 900);
    tab.setTheme(makeThemeById(QStringLiteral("gongwen")), true);
    tab.setUntitledText(QStringLiteral(
        "# 公文标题\n\n## 工作目标\n\n正文段落内容。\n\n### 小节\n\n#### 细项\n\n---\n\n> 引用内容\n"));
    tab.show();
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("一、工作目标")), 3000);
    const QString gongwenText = tab.preview()->toPlainText();
    QVERIFY(gongwenText.contains(QStringLiteral("（一）小节")));
    QVERIFY(gongwenText.contains(QStringLiteral("1.细项")));
    bool foundIndent = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("正文段落内容")) && b.blockFormat().textIndent() > 1.0) {
            foundIndent = true;
        }
    }
    QVERIFY(foundIndent);

    // Lapis：h2 渲染为蓝底白字胶囊
    tab.setTheme(makeThemeById(QStringLiteral("lapis")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("工作目标"))
                                 && !tab.preview()->toPlainText().contains(QStringLiteral("一、工作目标")),
                             3000);
    bool pill = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() != 2) {
            continue;
        }
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat cf = it.fragment().charFormat();
            if (cf.background().style() != Qt::NoBrush
                && cf.background().color() == QColor(QStringLiteral("#4870AC"))
                && cf.foreground().color() == QColor(QStringLiteral("#FFFFFF"))) {
                pill = true;
            }
        }
    }
    QVERIFY(pill);

    // 切回简约：自动编号、首行缩进等公文结构必须消失（不同结构不能只做原地换色）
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

    // Purple：h2 左侧竖条（表格模拟）与标题下划线装饰，标题字号应按主题生效
    tab.setTheme(makeThemeById(QStringLiteral("purple")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("工作目标")), 3000);
    bool hasHeading = false;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() == 2 && b.text().contains(QStringLiteral("工作目标"))) {
            hasHeading = true;
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat cf = it.fragment().charFormat();
                QVERIFY(!cf.hasProperty(QTextFormat::FontSizeAdjustment));
                QVERIFY(cf.fontPointSize() > 12.0);
            }
        }
    }
    QVERIFY(hasHeading);
}

void TestGui::mermaidDiagramRendersInPreview()
{
    DocumentTab tab;
    tab.resize(960, 900);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.setUntitledText(QStringLiteral(
        "# 图表\n\n"
        "```mermaid\n"
        "flowchart TD\n"
        "    A[开始] --> B{是否通过}\n"
        "    B -->|是| C[完成]\n"
        "```\n\n"
        "```mermaid\n"
        "sequenceDiagram\n"
        "    participant A as 用户\n"
        "    participant B as 系统\n"
        "    A->>B: 请求\n"
        "    B-->>A: 响应\n"
        "```\n"));
    tab.show();
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toHtml().contains(QStringLiteral("qingmo-diagram://")),
                             3000);
    const QString plain = tab.preview()->toPlainText();
    QVERIFY(!plain.contains(QStringLiteral("flowchart TD")));
    QVERIFY(!plain.contains(QStringLiteral("sequenceDiagram")));

    int imageCount = 0;
    QTextDocument* doc = tab.preview()->document();
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            if (!it.fragment().charFormat().isImageFormat()) {
                continue;
            }
            const QTextImageFormat fmt = it.fragment().charFormat().toImageFormat();
            const QUrl url(fmt.name());
            QVERIFY(url.scheme() == QStringLiteral("qingmo-diagram"));
            const QImage image = doc->resource(QTextDocument::ImageResource, url).value<QImage>();
            QVERIFY(!image.isNull());
            QVERIFY(image.width() > 40);
            ++imageCount;
        }
    }
    QVERIFY2(imageCount >= 2, qPrintable(QStringLiteral("imageCount=%1").arg(imageCount)));
}

void TestGui::imageAndDiagramClickOpensViewer()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pngPath = dir.filePath(QStringLiteral("photo.png"));
    const QSize originalSize(640, 480);
    QImage original(originalSize, QImage::Format_ARGB32);
    original.fill(QColor(QStringLiteral("#1F6FEB")));
    QVERIFY(original.save(pngPath));

    const QString mdPath = dir.filePath(QStringLiteral("viewer.md"));
    {
        QFile f(mdPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QStringLiteral(
                    "# 看图\n\n"
                    "![本地图片](photo.png)\n\n"
                    "```mermaid\n"
                    "flowchart LR\n"
                    "    A[开始] --> B[结束]\n"
                    "```\n\n"
                    "| 表头 |\n| --- |\n| ![表内](photo.png) |\n\n"
                    "- [ ] 任务 ![任务图](photo.png)\n"
                    "- [x] [带链接 ![链接图](photo.png)](https://example.com)\n"
                    "- ![远程](https://example.com/remote.png)\n")
                    .toUtf8());
    }

    DocumentTab tab;
    tab.resize(960, 900);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QString err;
    QVERIFY2(tab.loadFile(mdPath, &err), qPrintable(err));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://local/"))
                                 && tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://diagram/")),
                             3000);

    const QString html = tab.preview()->toHtml();
    // 段落、表格、任务列表中的本地图片都应被包裹；链接内图片与远程图片不重复包裹
    QCOMPARE(html.count(QStringLiteral("qingmo-view://local/photo.png")), 3);
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/https")));
    QVERIFY(!html.contains(QStringLiteral("qingmo-view://local/data:")));

    static const QRegularExpression localRe(QStringLiteral("qingmo-view://local/[^\"'<>\\s]+"));
    static const QRegularExpression diagramRe(QStringLiteral("qingmo-view://diagram/[0-9a-fA-F]+"));
    const QRegularExpressionMatch localMatch = localRe.match(html);
    const QRegularExpressionMatch diagramMatch = diagramRe.match(html);
    QVERIFY(localMatch.hasMatch());
    QVERIFY(diagramMatch.hasMatch());

    // 点击本地图片链接：打开查看器，保留原始像素尺寸，标题为文件名
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(localMatch.captured(0)))));
    ImageViewerDialog* viewer = tab.findChild<ImageViewerDialog*>();
    QVERIFY(viewer != nullptr);
    QVERIFY(!viewer->image().isNull());
    QCOMPARE(viewer->image().size(), originalSize);
    QCOMPARE(viewer->windowTitle(), QStringLiteral("photo.png"));
    QVERIFY(viewer->isVisible());
    QVERIFY(!viewer->isModal());
    viewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    // 绝对路径（percent-encoded）同样可打开
    const QString absSrc = QStringLiteral("qingmo-view://local/")
        + QString::fromLatin1(QUrl::toPercentEncoding(QFileInfo(pngPath).absoluteFilePath()));
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked", Q_ARG(QUrl, QUrl(absSrc))));
    viewer = tab.findChild<ImageViewerDialog*>();
    QVERIFY(viewer != nullptr);
    QCOMPARE(viewer->image().size(), originalSize);
    viewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    // 点击 Mermaid 图表链接：按当前主题高清重渲染并打开查看器
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(diagramMatch.captured(0)))));
    ImageViewerDialog* diagramViewer = tab.findChild<ImageViewerDialog*>();
    QVERIFY(diagramViewer != nullptr);
    QVERIFY(!diagramViewer->image().isNull());
    QVERIFY(diagramViewer->image().width() > 100);
    QVERIFY(diagramViewer->image().height() > 40);
    QCOMPARE(diagramViewer->windowTitle(), QStringLiteral("Mermaid 图表"));
    QVERIFY(diagramViewer->isVisible());
    QVERIFY(!diagramViewer->isModal());
    diagramViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    // 主题切换后图表链接仍可点击并重新打开
    tab.setTheme(makeThemeById(QStringLiteral("tokyo")), true);
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://diagram/")),
                             3000);
    const QRegularExpressionMatch themedDiagram = diagramRe.match(tab.preview()->toHtml());
    QVERIFY(themedDiagram.hasMatch());
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(themedDiagram.captured(0)))));
    diagramViewer = tab.findChild<ImageViewerDialog*>();
    QVERIFY(diagramViewer != nullptr);
    QVERIFY(!diagramViewer->image().isNull());
    diagramViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() == nullptr, 2000);

    // 本地图片丢失时只提示状态，不创建查看器
    QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-view://local/missing-image.png")))));
    QVERIFY(!statusSpy.isEmpty());
    QVERIFY(tab.findChild<ImageViewerDialog*>() == nullptr);

    // 刷新为无图内容后旧预览文档释放、无残留查看链接
    QPointer<QTextDocument> oldDoc = tab.preview()->document();
    tab.setUntitledText(QStringLiteral("# 清空\n\n无图内容\n"));
    QTRY_VERIFY_WITH_TIMEOUT(oldDoc.isNull(), 2000);
    QVERIFY(!tab.preview()->toHtml().contains(QStringLiteral("qingmo-view://")));
}

void TestGui::imageViewerFullScreenChrome()
{
    resetAppStyleForViewerTest();
    DocumentTab tab;
    tab.resize(900, 700);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));

    QImage img(640, 480, QImage::Format_ARGB32);
    img.fill(QColor(QStringLiteral("#1F6FEB")));
    auto* viewer = new ImageViewerDialog(img, QStringLiteral("photo.png"), &tab);
    QPointer<ImageViewerDialog> guard(viewer);
    viewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->isVisible(), 2000);
    QCoreApplication::processEvents();

    QVERIFY(viewer->isFullScreen());
    QVERIFY(viewer->windowState().testFlag(Qt::WindowFullScreen));
    QVERIFY(viewer->windowFlags().testFlag(Qt::FramelessWindowHint));
    // 显式 setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint) 后 offscreen 实测不带 WindowTitleHint
    QVERIFY(!viewer->windowFlags().testFlag(Qt::WindowTitleHint));
    QCOMPARE(viewer->objectName(), QStringLiteral("ImageViewerDialog"));
    QCOMPARE(viewer->windowTitle(), QStringLiteral("photo.png"));
    QCOMPARE(viewer->accessibleName(), QStringLiteral("photo.png"));
    QVERIFY(!viewer->isModal());
    QCOMPARE(viewer->image().size(), img.size());
    QVERIFY(viewer->isFitMode());
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-6);
    QCOMPARE(viewer->size(), QApplication::primaryScreen()->size());

    // 界面不显示标题：没有旧顶栏 / 标题标签，也没有含文件名的 QLabel 文本
    QVERIFY(viewer->findChild<QWidget*>(QStringLiteral("ImageViewerTitle")) == nullptr);
    QVERIFY(viewer->findChild<QWidget*>(QStringLiteral("ImageViewerBar")) == nullptr);
    const QList<QLabel*> labels = viewer->findChildren<QLabel*>();
    for (QLabel* label : labels) {
        QVERIFY(label->text() != QStringLiteral("photo.png"));
        QVERIFY(label->text() != QStringLiteral("Mermaid 图表"));
    }

    QWidget* canvas = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QVERIFY(canvas != nullptr);
    QCOMPARE(canvas->geometry(), viewer->rect());
    QVERIFY(!canvas->accessibleName().isEmpty());

    QWidget* overlay = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    QVERIFY(overlay != nullptr);
    QVERIFY(overlay->isVisible());
    QCOMPARE(overlay->height(), 44);
    const QRect overlayGeom(overlay->mapTo(viewer, QPoint(0, 0)), overlay->size());
    QVERIFY(qAbs((overlayGeom.left() + overlayGeom.width() / 2) - viewer->width() / 2) <= 1);
    const int expectedBottom = viewer->height() < 480 ? 12 : 24;
    QCOMPARE(viewer->height() - (overlayGeom.top() + overlayGeom.height()), expectedBottom);
    QWidget* shadow = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlayShadow"));
    QVERIFY(shadow != nullptr);
    QVERIFY(shadow->testAttribute(Qt::WA_TransparentForMouseEvents));

    auto* zoomOut = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerZoomOutButton"));
    auto* zoomIn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerZoomInButton"));
    auto* fitBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    auto* actualBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerActualButton"));
    auto* closeBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerCloseButton"));
    auto* zoomLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    auto* infoLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerInfo"));
    QVERIFY(zoomOut && zoomIn && fitBtn && actualBtn && closeBtn);
    QVERIFY(zoomLabel && infoLabel);
    const QList<QAbstractButton*> buttons{zoomOut, zoomIn, fitBtn, actualBtn, closeBtn};
    for (QAbstractButton* btn : buttons) {
        QCOMPARE(btn->focusPolicy(), Qt::NoFocus);
        QVERIFY(!btn->accessibleName().isEmpty());
        QVERIFY(!btn->toolTip().isEmpty());
        QCOMPARE(btn->parentWidget(), overlay);
    }
    QCOMPARE(zoomOut->accessibleName(), QStringLiteral("缩小"));
    QCOMPARE(zoomIn->accessibleName(), QStringLiteral("放大"));
    QCOMPARE(fitBtn->text(), QStringLiteral("适应窗口"));
    QCOMPARE(actualBtn->text(), QStringLiteral("100%"));
    QVERIFY(fitBtn->isCheckable() && actualBtn->isCheckable());
    QVERIFY(fitBtn->isChecked());
    QVERIFY(!actualBtn->isChecked());
    QCOMPARE(closeBtn->accessibleName(), QStringLiteral("关闭查看器"));
    QVERIFY(closeBtn->isVisible());
    QVERIFY(zoomOut->isVisible() && zoomIn->isVisible());
    QCOMPARE(zoomLabel->text(), QStringLiteral("100%"));
    QCOMPARE(infoLabel->text(), QStringLiteral("640 × 480 px"));
    QVERIFY(infoLabel->toolTip().contains(QStringLiteral("photo.png")));
    QVERIFY(!zoomLabel->toolTip().isEmpty());
    QVERIFY(!zoomLabel->accessibleName().isEmpty());
    QVERIFY(closeBtn->isEnabled());
    QVERIFY(zoomOut->isEnabled() && zoomIn->isEnabled() && fitBtn->isEnabled() && actualBtn->isEnabled());
    QVERIFY(overlay->findChild<QWidget*>(QStringLiteral("ImageViewerZoomModeSeparator")) != nullptr);
    QVERIFY(overlay->findChild<QWidget*>(QStringLiteral("ImageViewerInfoSeparator")) != nullptr);
    QVERIFY(overlay->findChild<QWidget*>(QStringLiteral("ImageViewerCloseSeparator")) != nullptr);

    QWidget* hint = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerHint"));
    QVERIFY(hint != nullptr);
    QVERIFY(hint->isVisible());
    QVERIFY(!hint->accessibleName().isEmpty());
    QVERIFY(hint->testAttribute(Qt::WA_TransparentForMouseEvents));

    // 浅色画布四角像素（局部覆盖全局 QDialog 背景）
    const QImage grabbed = viewer->grab().toImage();
    QCOMPARE(QColor(grabbed.pixel(4, 4)).name(), QStringLiteral("#e6e9ee"));
    QCOMPARE(QColor(grabbed.pixel(grabbed.width() - 5, 4)).name(), QStringLiteral("#e6e9ee"));

    viewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 2000);
    QVERIFY(tab.isVisible());
}

void TestGui::imageViewerFitZoomAndAnchor()
{
    resetAppStyleForViewerTest();

    QImage big(3600, 2228, QImage::Format_ARGB32);
    big.fill(QColor(QStringLiteral("#FFFFFF")));
    auto* viewer = new ImageViewerDialog(big, QStringLiteral("big.png"), nullptr);
    QPointer<ImageViewerDialog> guard(viewer);
    viewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->isVisible(), 2000);
    QCoreApplication::processEvents();

    const qreal W = viewer->width();
    const qreal H = viewer->height();
    const bool compact = (W < 640.0 || H < 480.0);
    const qreal pad = compact ? 16.0 : 32.0;
    const qreal bottomPad = (H < 480.0 ? 12.0 : 24.0) + 44.0 + 8.0;
    const qreal expectedFit = qMin(1.0, qMin((W - 2.0 * pad) / 3600.0, (H - pad - bottomPad) / 2228.0));

    QVERIFY(qAbs(viewer->fitScale() - expectedFit) < 1e-4);
    QVERIFY(qAbs(viewer->zoomFactor() - expectedFit) < 1e-6);
    QVERIFY(viewer->isFitMode());
    const QRectF stage = viewer->stageRect();
    QVERIFY(qAbs(stage.left() - pad) < 0.01);
    QVERIFY(qAbs(stage.top() - pad) < 0.01);
    QVERIFY(qAbs(stage.width() - (W - 2.0 * pad)) < 0.01);
    QVERIFY(qAbs(stage.height() - (H - pad - bottomPad)) < 0.01);

    const QRectF imgRect = viewer->imageRect();
    QVERIFY(imgRect.left() >= stage.left() - 1.0);
    QVERIFY(imgRect.right() <= stage.right() + 1.0);
    QVERIFY(imgRect.top() >= stage.top() - 1.0);
    QVERIFY(imgRect.bottom() <= stage.bottom() + 1.0);
    QWidget* overlay = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    QVERIFY(overlay != nullptr);
    const QRect overlayGeom(overlay->mapTo(viewer, QPoint(0, 0)), overlay->size());
    QVERIFY(!imgRect.intersects(QRectF(overlayGeom)));
    QVERIFY(QRectF(overlayGeom).top() - imgRect.bottom() >= 8.0 - 2.0);

    auto* zoomLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    auto* fitBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    auto* actualBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerActualButton"));
    QVERIFY(zoomLabel && fitBtn && actualBtn);
    QCOMPARE(zoomLabel->text(), QStringLiteral("%1%").arg(qRound(expectedFit * 100.0)));
    QVERIFY(fitBtn->isChecked());
    QVERIFY(!actualBtn->isChecked());

    // 100% 居中后滚轮以鼠标为锚点：单步与连续多步误差 <= 1px
    viewer->resetZoom();
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(viewer->zoomFactor() - 1.0) < 1e-3, 1500);
    QVERIFY(!viewer->isFitMode());
    QCoreApplication::processEvents();
    QWidget* canvas = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QVERIFY(canvas != nullptr);
    const QPointF anchorPos(W * 0.42, H * 0.44);
    const QPointF before = viewer->imagePointAt(anchorPos);
    sendViewerWheelEvent(canvas, anchorPos, QPoint(0, 120));
    QVERIFY(qAbs(viewer->zoomFactor() - 1.15) < 1e-4);
    const QPointF after = viewer->imagePointAt(anchorPos);
    QVERIFY(qAbs(after.x() - before.x()) <= 1.0);
    QVERIFY(qAbs(after.y() - before.y()) <= 1.0);
    QVERIFY(zoomLabel->text() == QStringLiteral("115%"));

    // 同一位置反向滚轮恢复
    sendViewerWheelEvent(canvas, anchorPos, QPoint(0, -120));
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-3);

    // 连续 8 步滚轮同一鼠标位置：复用锚点，无累积漂移
    for (int i = 0; i < 8; ++i) {
        sendViewerWheelEvent(canvas, anchorPos, QPoint(0, 120));
        const QPointF p = viewer->imagePointAt(anchorPos);
        QVERIFY(qAbs(p.x() - before.x()) <= 1.0);
        QVERIFY(qAbs(p.y() - before.y()) <= 1.0);
    }
    QVERIFY(viewer->zoomFactor() > 2.0);

    // 大 delta 单事件因子夹紧 [0.5, 2.0]，总倍率夹紧 16.0
    sendViewerWheelEvent(canvas, anchorPos, QPoint(0, 12000));
    QVERIFY(viewer->zoomFactor() <= 16.0 + 1e-9);
    for (int i = 0; i < 5; ++i) {
        sendViewerWheelEvent(canvas, anchorPos, QPoint(0, 12000));
    }
    QVERIFY(qAbs(viewer->zoomFactor() - 16.0) < 1e-4);

    // 缩小到动态下界
    for (int i = 0; i < 80; ++i) {
        sendViewerWheelEvent(canvas, anchorPos, QPoint(0, -12000));
    }
    QVERIFY(viewer->zoomFactor() >= 0.05 - 1e-9);
    QVERIFY(qAbs(viewer->zoomFactor() - 0.05) < 1e-4);

    // 高精度 pixelDelta：pixelDelta=30 与 pixelDelta=1 均有可观察缩放
    viewer->resetZoom();
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(viewer->zoomFactor() - 1.0) < 1e-3, 1500);
    QCoreApplication::processEvents();
    sendViewerWheelEvent(canvas, anchorPos, QPoint(), QPoint(0, 30));
    QVERIFY(qAbs(viewer->zoomFactor() - qPow(1.15, 0.5)) < 1e-3);
    viewer->resetZoom();
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(viewer->zoomFactor() - 1.0) < 1e-3, 1500);
    QCoreApplication::processEvents();
    sendViewerWheelEvent(canvas, anchorPos, QPoint(), QPoint(0, 1));
    QVERIFY(viewer->zoomFactor() > 1.002);
    QVERIFY(viewer->zoomFactor() < 1.004);

    viewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 2000);

    // 小图 64×48：适应不放大超过 100%，读数 100%，居中于 stage
    QImage small(64, 48, QImage::Format_ARGB32);
    small.fill(QColor(QStringLiteral("#22C55E")));
    auto* smallViewer = new ImageViewerDialog(small, QStringLiteral("small.png"), nullptr);
    QPointer<ImageViewerDialog> smallGuard(smallViewer);
    smallViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(smallViewer->isVisible(), 2000);
    QCoreApplication::processEvents();
    QCOMPARE(smallViewer->fitScale(), 1.0);
    QCOMPARE(smallViewer->zoomFactor(), 1.0);
    QVERIFY(smallViewer->isFitMode());
    auto* smallZoomLabel = smallViewer->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    auto* smallFitBtn = smallViewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    auto* smallActualBtn = smallViewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerActualButton"));
    QVERIFY(smallZoomLabel && smallFitBtn && smallActualBtn);
    QCOMPARE(smallZoomLabel->text(), QStringLiteral("100%"));
    QVERIFY(smallFitBtn->isChecked());
    QVERIFY(!smallActualBtn->isChecked());
    const QRectF smallRect = smallViewer->imageRect();
    QCOMPARE(smallRect.size(), QSizeF(64.0, 48.0));
    const QPointF stageCenter = smallViewer->stageRect().center();
    QVERIFY(qAbs(smallRect.center().x() - stageCenter.x()) <= 1.0);
    QVERIFY(qAbs(smallRect.center().y() - stageCenter.y()) <= 1.0);
    QWidget* smallOverlay = smallViewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    QVERIFY(smallOverlay != nullptr);
    const QRect smallOverlayGeom(smallOverlay->mapTo(smallViewer, QPoint(0, 0)), smallOverlay->size());
    QVERIFY(!smallRect.intersects(QRectF(smallOverlayGeom)));
    smallViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(smallGuard.isNull(), 2000);
}

void TestGui::imageViewerErrorStateAndLimits()
{
    resetAppStyleForViewerTest();
    QString reason;
    QVERIFY(!ImageViewerDialog::isWithinSafeImageLimits(QSize(0, 0), &reason));
    QVERIFY(!reason.isEmpty());
    QVERIFY(!ImageViewerDialog::isWithinSafeImageLimits(QSize(40000, 100), &reason));
    QVERIFY(!reason.isEmpty());
    QVERIFY(!ImageViewerDialog::isWithinSafeImageLimits(QSize(10000, 10000), &reason));
    QVERIFY(!ImageViewerDialog::isWithinSafeImageLimits(QSize(32769, 10), &reason));
    QVERIFY(!ImageViewerDialog::isWithinSafeImageLimits(QSize(8001, 8000), &reason));
    QVERIFY(ImageViewerDialog::isWithinSafeImageLimits(QSize(32768, 10)));
    QVERIFY(ImageViewerDialog::isWithinSafeImageLimits(QSize(8000, 8000)));
    QVERIFY(ImageViewerDialog::isWithinSafeImageLimits(QSize(1, 1)));

    auto* viewer = new ImageViewerDialog(QImage(), QStringLiteral("broken.png"), nullptr);
    QPointer<ImageViewerDialog> guard(viewer);
    viewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->isVisible(), 2000);
    QCoreApplication::processEvents();

    QVERIFY(!viewer->hasValidImage());
    QVERIFY(qIsFinite(viewer->zoomFactor()));
    QVERIFY(qIsFinite(viewer->fitScale()));
    QVERIFY(viewer->zoomFactor() > 0.0);
    QVERIFY(viewer->imageRect().isEmpty());
    QVERIFY(viewer->image().isNull());

    auto* titleLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerErrorTitle"));
    auto* messageLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerErrorMessage"));
    QVERIFY(titleLabel && messageLabel);
    QVERIFY(titleLabel->isVisible());
    QVERIFY(messageLabel->isVisible());
    QCOMPARE(titleLabel->text(), QStringLiteral("无法显示图片"));
    QCOMPARE(messageLabel->text(), QStringLiteral("图片数据为空或已损坏"));

    auto* overlay = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    auto* closeBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerCloseButton"));
    auto* zoomOut = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerZoomOutButton"));
    auto* zoomIn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerZoomInButton"));
    auto* fitBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    auto* actualBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerActualButton"));
    auto* zoomLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    auto* infoLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerInfo"));
    QVERIFY(overlay && closeBtn && zoomOut && zoomIn && fitBtn && actualBtn && zoomLabel && infoLabel);
    QVERIFY(overlay->isVisible());
    QVERIFY(viewer->isChromeVisible());
    QVERIFY(closeBtn->isVisible());
    QVERIFY(closeBtn->isEnabled());
    QVERIFY(!zoomOut->isEnabled() && !zoomIn->isEnabled() && !fitBtn->isEnabled() && !actualBtn->isEnabled());
    QVERIFY(zoomLabel->isHidden());
    QVERIFY(infoLabel->isHidden());
    QTimer* autoHide = viewer->findChild<QTimer*>(QStringLiteral("ImageViewerAutoHideTimer"));
    QVERIFY(autoHide != nullptr);
    QVERIFY(!autoHide->isActive());

    QWidget* canvas = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QVERIFY(canvas != nullptr);
    const qreal zBefore = viewer->zoomFactor();
    sendViewerWheelEvent(canvas, QPointF(200, 200), QPoint(0, 120));
    QCOMPARE(viewer->zoomFactor(), zBefore);
    QTest::keyClick(viewer, Qt::Key_Tab);
    QVERIFY(!viewer->isPureImageMode());
    QVERIFY(viewer->isChromeVisible());
    QTest::keyClick(viewer, Qt::Key_1);
    QCOMPARE(viewer->zoomFactor(), zBefore);
    QTest::qWait(40);
    QVERIFY(overlay->isVisible());

    const QImage shot = viewer->grab().toImage();
    QCOMPARE(QColor(shot.pixel(4, 4)).name(), QStringLiteral("#e6e9ee"));

    QTest::keyClick(viewer, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 2000);
}

void TestGui::imageViewerHudAutoHideAndKeyboard()
{
    resetAppStyleForViewerTest();
    QImage img(1000, 700, QImage::Format_ARGB32);
    img.fill(QColor(QStringLiteral("#1F6FEB")));

    auto* viewer = new ImageViewerDialog(img, QStringLiteral("hud.png"), nullptr);
    QPointer<ImageViewerDialog> guard(viewer);
    viewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->isVisible(), 2000);
    QCoreApplication::processEvents();

    QWidget* canvas = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QWidget* overlay = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    QWidget* hint = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerHint"));
    QTimer* autoTimer = viewer->findChild<QTimer*>(QStringLiteral("ImageViewerAutoHideTimer"));
    QTimer* cursorTimer = viewer->findChild<QTimer*>(QStringLiteral("ImageViewerCursorHideTimer"));
    QVERIFY(canvas && overlay && hint && autoTimer && cursorTimer);
    QVERIFY(overlay->isVisible());
    QVERIFY(viewer->isChromeVisible());
    QVERIFY(hint->isVisible());
    QVERIFY(autoTimer->isSingleShot());
    QCOMPARE(autoTimer->interval(), 1800);
    QVERIFY(autoTimer->isActive());
    QVERIFY(cursorTimer->isActive());
    QCOMPARE(cursorTimer->interval(), 2400);

    // 缩短定时器验证自动隐藏链路（不等待真实 1.8s）
    autoTimer->start(30);
    QTRY_VERIFY_WITH_TIMEOUT(!viewer->isChromeVisible(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(!hint->isVisible(), 1000);

    // 光标空闲隐藏（缩短计时）
    cursorTimer->start(10);
    QTRY_COMPARE_WITH_TIMEOUT(canvas->cursor().shape(), Qt::BlankCursor, 800);

    // 鼠标移动 >2px 唤回胶囊并恢复光标、重置计时
    sendViewerMouseMove(canvas, QPointF(120, 140));
    QVERIFY(viewer->isChromeVisible());
    QVERIFY(autoTimer->isActive());
    QCOMPARE(autoTimer->interval(), 1800);
    QTRY_VERIFY_WITH_TIMEOUT(canvas->cursor().shape() != Qt::BlankCursor, 500);

    // 正常模式下胶囊隐藏后滚轮缩放应唤回胶囊并重置计时
    autoTimer->start(20);
    QTRY_VERIFY_WITH_TIMEOUT(!viewer->isChromeVisible(), 1000);
    const qreal zWake = viewer->zoomFactor();
    sendViewerWheelEvent(canvas, QPointF(canvas->width() * 0.45, canvas->height() * 0.40), QPoint(0, 120));
    QVERIFY(viewer->isChromeVisible());
    QVERIFY(viewer->zoomFactor() > zWake * 1.1);
    QVERIFY(autoTimer->isActive());
    QCOMPARE(autoTimer->interval(), 1800);

    // 悬停胶囊暂停计时，离开后恢复满 1800ms
    QEvent enterEv(QEvent::Enter);
    QCoreApplication::sendEvent(overlay, &enterEv);
    QVERIFY(!autoTimer->isActive());
    QEvent leaveEv(QEvent::Leave);
    QCoreApplication::sendEvent(overlay, &leaveEv);
    QVERIFY(autoTimer->isActive());
    QCOMPARE(autoTimer->interval(), 1800);

    // Tab 纯图模式：隐藏控件、提示条一次、鼠标不唤回但滚轮仍缩放
    QTest::keyClick(viewer, Qt::Key_Tab);
    QVERIFY(viewer->isPureImageMode());
    QTRY_VERIFY_WITH_TIMEOUT(!viewer->isChromeVisible(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(hint->isVisible(), 800);
    QVERIFY(hint->accessibleName().contains(QStringLiteral("已隐藏控件")));
    QVERIFY(!autoTimer->isActive());

    sendViewerMouseMove(canvas, QPointF(320, 240));
    QTest::qWait(80);
    QVERIFY(!viewer->isChromeVisible());
    QVERIFY(viewer->isPureImageMode());
    const qreal zBefore = viewer->zoomFactor();
    sendViewerWheelEvent(canvas, QPointF(320, 240), QPoint(0, 120));
    QVERIFY(viewer->zoomFactor() > zBefore * 1.1);
    QVERIFY(!viewer->isChromeVisible());

    QTest::keyClick(viewer, Qt::Key_Tab);
    QVERIFY(!viewer->isPureImageMode());
    QVERIFY(viewer->isChromeVisible());
    QVERIFY(autoTimer->isActive());
    QCOMPARE(autoTimer->interval(), 1800);

    // Esc 关闭普通焦点
    QTest::keyClick(viewer, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 2000);

    // Esc 在按钮被强制聚焦时同样可靠关闭（事件过滤器 + close() 路径）
    auto* viewer2 = new ImageViewerDialog(img, QStringLiteral("esc.png"), nullptr);
    QPointer<ImageViewerDialog> guard2(viewer2);
    viewer2->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer2->isVisible(), 2000);
    auto* button = viewer2->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    QVERIFY(button != nullptr);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    QKeyEvent escEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(button, &escEvent);
    QTRY_VERIFY_WITH_TIMEOUT(guard2.isNull(), 2000);

    // accept/reject/done 统一转 close()，不会绕过清理与删除
    auto* viewer3 = new ImageViewerDialog(img, QStringLiteral("reject.png"), nullptr);
    QPointer<ImageViewerDialog> guard3(viewer3);
    viewer3->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer3->isVisible(), 2000);
    viewer3->reject();
    QTRY_VERIFY_WITH_TIMEOUT(guard3.isNull(), 2000);

    auto* viewer4 = new ImageViewerDialog(img, QStringLiteral("done.png"), nullptr);
    QPointer<ImageViewerDialog> guard4(viewer4);
    viewer4->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer4->isVisible(), 2000);
    viewer4->done(0);
    QTRY_VERIFY_WITH_TIMEOUT(guard4.isNull(), 2000);
}

void TestGui::imageViewerMouseDoubleClickPanAndMenu()
{
    resetAppStyleForViewerTest();
    ScopedEnvGuard reduceMotion("QINGMO_REDUCE_MOTION", "1");

    QImage img(2000, 1200, QImage::Format_ARGB32);
    img.fill(QColor(QStringLiteral("#0EA5E9")));
    auto* viewer = new ImageViewerDialog(img, QStringLiteral("keys.png"), nullptr);
    QPointer<ImageViewerDialog> guard(viewer);
    viewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->isVisible(), 2000);
    QCoreApplication::processEvents();

    QWidget* canvas = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QWidget* overlay = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    auto* fitBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    auto* actualBtn = viewer->findChild<QAbstractButton*>(QStringLiteral("ImageViewerActualButton"));
    auto* zoomLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    QVERIFY(canvas && overlay && fitBtn && actualBtn && zoomLabel);
    const qreal fit = viewer->fitScale();
    QVERIFY(fit < 0.9);
    QVERIFY(viewer->isFitMode());
    QCOMPARE(canvas->cursor().shape(), Qt::ArrowCursor);

    // 1 → 100%；Ctrl+0 → 100%（不被 0 误判为适应）；0/F → 适应
    QTest::keyClick(viewer, Qt::Key_1);
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-6);
    QVERIFY(!viewer->isFitMode());
    QVERIFY(actualBtn->isChecked());
    QVERIFY(!fitBtn->isChecked());
    QCOMPARE(zoomLabel->text(), QStringLiteral("100%"));

    QTest::keyClick(viewer, Qt::Key_0);
    QVERIFY(viewer->isFitMode());
    QVERIFY(qAbs(viewer->zoomFactor() - fit) < 1e-6);
    QVERIFY(fitBtn->isChecked());
    QVERIFY(!actualBtn->isChecked());

    QTest::keyClick(viewer, Qt::Key_0, Qt::ControlModifier);
    QVERIFY(!viewer->isFitMode());
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-6);
    QVERIFY(actualBtn->isChecked());

    QTest::keyClick(viewer, Qt::Key_F);
    QVERIFY(viewer->isFitMode());
    QVERIFY(qAbs(viewer->zoomFactor() - fit) < 1e-6);

    QTest::keyClick(viewer, Qt::Key_Plus, Qt::ShiftModifier);
    QVERIFY(qAbs(viewer->zoomFactor() - fit * 1.25) < 1e-4);
    QVERIFY(!viewer->isFitMode());
    QTest::keyClick(viewer, Qt::Key_Minus);
    QVERIFY(qAbs(viewer->zoomFactor() - fit) < 1e-4);
    QTest::keyClick(viewer, Qt::Key_0);
    QTest::keyClick(viewer, Qt::Key_Equal);
    QVERIFY(qAbs(viewer->zoomFactor() - fit * 1.25) < 1e-4);

    // 100% 平移：方向键 64px / Shift 256px，边界夹紧
    QTest::keyClick(viewer, Qt::Key_1);
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-6);
    QCOMPARE(canvas->cursor().shape(), Qt::OpenHandCursor);
    const QPointF startTopLeft = viewer->imageRect().topLeft();
    QTest::keyClick(viewer, Qt::Key_Right);
    QVERIFY(qAbs((viewer->imageRect().left() - startTopLeft.x()) + 64.0) <= 1.0);
    const QPointF afterRight = viewer->imageRect().topLeft();
    QTest::keyClick(viewer, Qt::Key_Down, Qt::ShiftModifier);
    QVERIFY(qAbs((viewer->imageRect().top() - afterRight.y()) + 256.0) <= 1.0);
    for (int i = 0; i < 4; ++i) {
        QTest::keyClick(viewer, Qt::Key_Down, Qt::ShiftModifier);
    }
    const qreal minTop = viewer->height() - img.height() * 1.0;
    QVERIFY(qAbs(viewer->imageRect().top() - minTop) <= 1.0);

    QTest::keyClick(viewer, Qt::Key_0);
    QCOMPARE(canvas->cursor().shape(), Qt::ArrowCursor);

    // 双击适应 ↔ 100%（适应态在图片内双击以双击点为锚点）
    const QPointF dblPos(280.0, 230.0);
    QVERIFY(viewer->imageRect().contains(dblPos));
    const QPointF imgPtBefore = viewer->imagePointAt(dblPos);
    sendViewerDoubleClick(canvas, dblPos);
    QVERIFY(!viewer->isFitMode());
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-6);
    const QPointF imgPtAfter = viewer->imagePointAt(dblPos);
    QVERIFY(qAbs(imgPtAfter.x() - imgPtBefore.x()) <= 1.0);
    QVERIFY(qAbs(imgPtAfter.y() - imgPtBefore.y()) <= 1.0);
    sendViewerDoubleClick(canvas, QPointF(300.0, 260.0));
    QVERIFY(viewer->isFitMode());
    QVERIFY(qAbs(viewer->zoomFactor() - fit) < 1e-6);

    // 拖拽平移：阈值内不动、超过阈值进入拖动并隐藏胶囊、松开恢复
    QTest::keyClick(viewer, Qt::Key_1);
    QVERIFY(qAbs(viewer->zoomFactor() - 1.0) < 1e-6);
    QCoreApplication::processEvents();
    const QPointF dragStart(400.0, 300.0);
    const QPointF originBefore = viewer->imageRect().topLeft();
    sendViewerMouseButton(canvas, QEvent::MouseButtonPress, dragStart, Qt::LeftButton, Qt::LeftButton);
    sendViewerMouseMove(canvas, dragStart + QPointF(3.0, 2.0), Qt::LeftButton);
    QCOMPARE(viewer->imageRect().topLeft(), originBefore);
    sendViewerMouseMove(canvas, dragStart + QPointF(60.0, 40.0), Qt::LeftButton);
    QCOMPARE(canvas->cursor().shape(), Qt::ClosedHandCursor);
    QVERIFY(!viewer->isChromeVisible());
    QVERIFY(qAbs(viewer->imageRect().left() - (originBefore.x() + 60.0)) <= 1.0);
    QVERIFY(qAbs(viewer->imageRect().top() - (originBefore.y() + 40.0)) <= 1.0);
    sendViewerMouseButton(canvas, QEvent::MouseButtonRelease, dragStart + QPointF(60.0, 40.0),
                          Qt::LeftButton, Qt::NoButton);
    QVERIFY(viewer->isChromeVisible());
    QCOMPARE(canvas->cursor().shape(), Qt::OpenHandCursor);

    // 右键菜单与信息显隐
    auto* infoLabel = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerInfo"));
    auto* zoomLabelWidget = viewer->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    auto* sepModeInfo = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerInfoSeparator"));
    auto* sepInfoClose = viewer->findChild<QWidget*>(QStringLiteral("ImageViewerCloseSeparator"));
    QVERIFY(infoLabel && zoomLabelWidget && sepModeInfo && sepInfoClose);
    QVERIFY(infoLabel->isVisible());
    QVERIFY(sepModeInfo->isVisible());
    const int wideOverlay = overlay->width();
    viewer->showContextMenuAt(canvas->mapToGlobal(QPoint(360, 260)));
    QMenu* menu = viewer->findChild<QMenu*>(QStringLiteral("ImageViewerMenu"));
    QVERIFY(menu != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(menu->isVisible(), 1000);
    auto* fitAction = menu->findChild<QAction*>(QStringLiteral("ImageViewerMenuFit"));
    auto* showInfoAction = menu->findChild<QAction*>(QStringLiteral("ImageViewerMenuShowInfo"));
    auto* toggleAction = menu->findChild<QAction*>(QStringLiteral("ImageViewerMenuToggleChrome"));
    auto* closeAction = menu->findChild<QAction*>(QStringLiteral("ImageViewerMenuClose"));
    QVERIFY(fitAction && showInfoAction && toggleAction && closeAction);
    QVERIFY(showInfoAction->isCheckable());
    QVERIFY(showInfoAction->isChecked());
    QVERIFY(fitAction->text().contains(QStringLiteral("F")));
    QVERIFY(toggleAction->text().contains(QStringLiteral("Tab")));
    QVERIFY(closeAction->text().contains(QStringLiteral("Esc")));
    showInfoAction->trigger();
    QVERIFY(!viewer->isInfoVisible());
    QVERIFY(zoomLabelWidget->isHidden());
    QVERIFY(infoLabel->isHidden());
    QVERIFY(sepModeInfo->isHidden());
    QVERIFY(!sepInfoClose->isHidden());
    QVERIFY(overlay->width() < wideOverlay);
    showInfoAction->trigger();
    QVERIFY(viewer->isInfoVisible());
    QVERIFY(zoomLabelWidget->isVisible());
    QVERIFY(infoLabel->isVisible());
    QVERIFY(sepModeInfo->isVisible());
    menu->close();
    QCoreApplication::processEvents();
    QVERIFY(viewer->isChromeVisible());

    viewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 2000);

    // 小图 100% 适应：双击无操作
    QImage small(64, 48, QImage::Format_ARGB32);
    small.fill(QColor(QStringLiteral("#22C55E")));
    auto* smallViewer = new ImageViewerDialog(small, QStringLiteral("smallkeys.png"), nullptr);
    QPointer<ImageViewerDialog> smallGuard(smallViewer);
    smallViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(smallViewer->isVisible(), 2000);
    QCoreApplication::processEvents();
    QWidget* smallCanvas = smallViewer->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QVERIFY(smallCanvas != nullptr);
    sendViewerDoubleClick(smallCanvas, QPointF(smallCanvas->width() / 2.0, smallCanvas->height() / 2.0));
    QVERIFY(smallViewer->isFitMode());
    QCOMPARE(smallViewer->zoomFactor(), 1.0);
    smallViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(smallGuard.isNull(), 2000);
}

void TestGui::imageViewerThemeRenderingResponsive()
{
    resetAppStyleForViewerTest();
    QImage img(320, 200, QImage::Format_ARGB32);
    img.fill(QColor(QStringLiteral("#FFFFFF")));

    DocumentTab lightTab;
    lightTab.resize(900, 700);
    lightTab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    lightTab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&lightTab));
    auto* lightViewer = new ImageViewerDialog(img, QStringLiteral("theme.png"), &lightTab);
    QPointer<ImageViewerDialog> lightGuard(lightViewer);
    lightViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(lightViewer->isVisible(), 2000);
    QCoreApplication::processEvents();
    QImage lightShot = lightViewer->grab().toImage();
    QCOMPARE(QColor(lightShot.pixel(4, 4)).name(), QStringLiteral("#e6e9ee"));
    lightViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(lightGuard.isNull(), 2000);

    DocumentTab darkTab;
    darkTab.resize(900, 700);
    darkTab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    darkTab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&darkTab));
    auto* darkViewer = new ImageViewerDialog(img, QStringLiteral("theme.png"), &darkTab);
    QPointer<ImageViewerDialog> darkGuard(darkViewer);
    darkViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(darkViewer->isVisible(), 2000);
    QCoreApplication::processEvents();
    QImage darkShot = darkViewer->grab().toImage();
    QCOMPARE(QColor(darkShot.pixel(4, 4)).name(), QStringLiteral("#0b0d10"));
    darkViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(darkGuard.isNull(), 2000);

    // 透明检测与棋盘格采样
    QImage transparent(120, 80, QImage::Format_ARGB32);
    transparent.fill(Qt::transparent);
    auto* alphaViewer = new ImageViewerDialog(transparent, QStringLiteral("alpha.png"), nullptr);
    QPointer<ImageViewerDialog> alphaGuard(alphaViewer);
    QVERIFY(alphaViewer->hasTransparency());
    alphaViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(alphaViewer->isVisible(), 2000);
    QCoreApplication::processEvents();
    const QRectF alphaRect = alphaViewer->imageRect();
    QCOMPARE(alphaRect.size(), QSizeF(120.0, 80.0));
    const QImage alphaShot = alphaViewer->grab().toImage();
    const QColor checkerPixel(alphaShot.pixel(int(alphaRect.left()) + 3, int(alphaRect.top()) + 3));
    QVERIFY(checkerPixel.name() == QStringLiteral("#dbe0e7")
            || checkerPixel.name() == QStringLiteral("#eaedf2"));
    alphaViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(alphaGuard.isNull(), 2000);

    QImage opaque(120, 80, QImage::Format_ARGB32);
    opaque.fill(QColor(QStringLiteral("#FFFFFF")));
    auto* opaqueViewer = new ImageViewerDialog(opaque, QStringLiteral("opaque.png"), nullptr);
    QPointer<ImageViewerDialog> opaqueGuard(opaqueViewer);
    QVERIFY(!opaqueViewer->hasTransparency());
    opaqueViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(opaqueViewer->isVisible(), 2000);
    QCoreApplication::processEvents();
    const QRectF opaqueRect = opaqueViewer->imageRect();
    const QImage opaqueShot = opaqueViewer->grab().toImage();
    QCOMPARE(QColor(opaqueShot.pixel(int(opaqueRect.left()) + 3, int(opaqueRect.top()) + 3)).name(),
             QStringLiteral("#ffffff"));
    opaqueViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(opaqueGuard.isNull(), 2000);

    // 单像素透明也会被扫描出（ARGB32）
    QImage onePixelTransparent(64, 64, QImage::Format_ARGB32);
    onePixelTransparent.fill(QColor(255, 255, 255, 255));
    onePixelTransparent.setPixel(63, 63, qRgba(0, 0, 0, 0));
    auto* scanViewer = new ImageViewerDialog(onePixelTransparent, QStringLiteral("scan.png"), nullptr);
    QVERIFY(scanViewer->hasTransparency());
    delete scanViewer;

    // 响应式断点与信息隐藏
    QImage respImg(1000, 600, QImage::Format_ARGB32);
    respImg.fill(QColor(QStringLiteral("#FFFFFF")));
    auto* resp = new ImageViewerDialog(respImg, QStringLiteral("resp.png"), nullptr);
    QPointer<ImageViewerDialog> respGuard(resp);
    resp->resize(500, 400);
    resp->show();
    QTRY_VERIFY_WITH_TIMEOUT(resp->isVisible(), 2000);
    QCoreApplication::processEvents();
    QCOMPARE(resp->size(), QSize(500, 400));
    QWidget* respOverlay = resp->findChild<QWidget*>(QStringLiteral("ImageViewerOverlay"));
    auto* respFit = resp->findChild<QAbstractButton*>(QStringLiteral("ImageViewerFitButton"));
    auto* respZoom = resp->findChild<QLabel*>(QStringLiteral("ImageViewerZoomLabel"));
    auto* respInfo = resp->findChild<QLabel*>(QStringLiteral("ImageViewerInfo"));
    auto* respSepZoom = resp->findChild<QWidget*>(QStringLiteral("ImageViewerZoomModeSeparator"));
    auto* respSepInfo = resp->findChild<QWidget*>(QStringLiteral("ImageViewerInfoSeparator"));
    auto* respSepClose = resp->findChild<QWidget*>(QStringLiteral("ImageViewerCloseSeparator"));
    QVERIFY(respOverlay && respFit && respZoom && respInfo && respSepZoom && respSepInfo && respSepClose);
    QVERIFY(respInfo->isHidden());
    QVERIFY(respSepInfo->isHidden());
    QVERIFY(respZoom->isVisible());
    QVERIFY(qAbs(resp->fitScale() - qMin((500.0 - 32.0) / 1000.0, (400.0 - 16.0 - 64.0) / 600.0)) < 1e-4);
    QVERIFY(qAbs(resp->stageRect().left() - 16.0) < 0.01);
    QVERIFY(qAbs(resp->stageRect().height() - 320.0) < 0.01);
    QRect respOverlayGeom(respOverlay->mapTo(resp, QPoint(0, 0)), respOverlay->size());
    QCOMPARE(resp->height() - (respOverlayGeom.top() + respOverlayGeom.height()), 12);
    QVERIFY(respOverlayGeom.width() <= 500 - 48);

    resp->resize(400, 500);
    QCoreApplication::processEvents();
    QCOMPARE(resp->size(), QSize(400, 500));
    QCOMPARE(respFit->width(), 36);
    QCOMPARE(respFit->text(), QStringLiteral("适应窗口"));
    respOverlayGeom = QRect(respOverlay->mapTo(resp, QPoint(0, 0)), respOverlay->size());
    QVERIFY(respOverlayGeom.width() <= 400 - 48);
    QVERIFY(respInfo->isHidden());
    QVERIFY(respZoom->isVisible());

    resp->resize(320, 360);
    QCoreApplication::processEvents();
    QCOMPARE(resp->size(), QSize(320, 360));
    QCOMPARE(respFit->width(), 32);
    QVERIFY(respSepZoom->isHidden());
    QVERIFY(respSepInfo->isHidden());
    QVERIFY(respSepClose->isHidden());
    respOverlayGeom = QRect(respOverlay->mapTo(resp, QPoint(0, 0)), respOverlay->size());
    QVERIFY(respOverlayGeom.width() <= 320 - 48);
    QCOMPARE(respOverlayGeom.height(), 44);
    QCOMPARE(resp->height() - (respOverlayGeom.top() + respOverlayGeom.height()), 12);
    QVERIFY(respZoom->isVisible());

    const int widthWithInfo = respOverlayGeom.width();
    resp->setInfoVisible(false);
    QCoreApplication::processEvents();
    QVERIFY(respZoom->isHidden());
    QVERIFY(respInfo->isHidden());
    respOverlayGeom = QRect(respOverlay->mapTo(resp, QPoint(0, 0)), respOverlay->size());
    QVERIFY(respOverlayGeom.width() < widthWithInfo);
    resp->setInfoVisible(true);
    QCoreApplication::processEvents();
    QVERIFY(respZoom->isVisible());

    resp->close();
    QTRY_VERIFY_WITH_TIMEOUT(respGuard.isNull(), 2000);
}

void TestGui::imageViewerSingleInstanceAndFocusReturn()
{
    resetAppStyleForViewerTest();
    QImage img(200, 100, QImage::Format_ARGB32);
    img.fill(QColor(QStringLiteral("#EF4444")));

    QWidget host;
    host.resize(900, 700);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    auto* first = new ImageViewerDialog(img, QStringLiteral("one.png"), &host);
    QPointer<ImageViewerDialog> firstGuard(first);
    first->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(first->isVisible(), 2000);
    QVERIFY(first->isFullScreen());

    QWidget* suppressedTarget = reinterpret_cast<QWidget*>(0x1);
    QObject::connect(first, &ImageViewerDialog::focusReturnRequested, first,
                     [&suppressedTarget](QWidget* target) { suppressedTarget = target; });

    auto* second = new ImageViewerDialog(img, QStringLiteral("two.png"), &host);
    QPointer<ImageViewerDialog> secondGuard(second);
    second->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(firstGuard.isNull(), 2000);
    QVERIFY(secondGuard != nullptr);
    QVERIFY(second->isVisible());
    QVERIFY(second->isFullScreen());
    QCOMPARE(suppressedTarget, reinterpret_cast<QWidget*>(0x1));

    int visibleViewers = 0;
    const QList<ImageViewerDialog*> viewers = host.findChildren<ImageViewerDialog*>();
    for (ImageViewerDialog* v : viewers) {
        if (v->isVisible()) {
            ++visibleViewers;
        }
    }
    QCOMPARE(visibleViewers, 1);

    // 新查看器打开后快捷键/交互立即可用
    QWidget* canvas2 = second->findChild<QWidget*>(QStringLiteral("ImageViewerView"));
    QVERIFY(canvas2 != nullptr);
    const qreal z0 = second->zoomFactor();
    sendViewerWheelEvent(canvas2, QPointF(100, 100), QPoint(0, 120));
    QVERIFY(second->zoomFactor() > z0 * 1.1);
    second->close();
    QTRY_VERIFY_WITH_TIMEOUT(secondGuard.isNull(), 2000);

    // DocumentTab 关闭后焦点归还目标解析与信号
    DocumentTab tab;
    tab.resize(900, 700);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    tab.preview()->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();

    auto* tabViewer = new ImageViewerDialog(img, QStringLiteral("focus.png"), &tab);
    QPointer<ImageViewerDialog> tabGuard(tabViewer);
    QWidget* returnedTarget = nullptr;
    int focusSignals = 0;
    QObject::connect(tabViewer, &ImageViewerDialog::focusReturnRequested, tabViewer,
                     [&returnedTarget, &focusSignals](QWidget* target) {
                         returnedTarget = target;
                         ++focusSignals;
                     });
    tabViewer->showImmersive();
    QTRY_VERIFY_WITH_TIMEOUT(tabViewer->isVisible(), 2000);
    tabViewer->close();
    QTRY_VERIFY_WITH_TIMEOUT(tabGuard.isNull(), 2000);
    QCOMPARE(focusSignals, 1);
    QVERIFY(returnedTarget != nullptr);
    QVERIFY(returnedTarget == tab.preview() || returnedTarget == tab.editor());
    QVERIFY(returnedTarget->isVisible());

    // 父控件销毁时子查看器安全清理（析构幂等清理）
    QPointer<ImageViewerDialog> parentDestroyedGuard;
    {
        auto* owner = new QWidget();
        owner->resize(600, 500);
        owner->show();
        auto* childViewer = new ImageViewerDialog(img, QStringLiteral("parent.png"), owner);
        parentDestroyedGuard = childViewer;
        childViewer->showImmersive();
        QTRY_VERIFY_WITH_TIMEOUT(childViewer->isVisible(), 2000);
        delete owner;
    }
    QTRY_VERIFY_WITH_TIMEOUT(parentDestroyedGuard.isNull(), 2000);
}

void TestGui::taskCheckboxToggleFromPreview()
{
    DocumentTab tab;
    tab.resize(900, 720);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.setUntitledText(QStringLiteral(
        "# 任务\n\n"
        "- [ ] 第一项\n"
        "- [x] 第二项\n\n"
        "```md\n"
        "- [ ] 代码内任务\n"
        "```\n\n"
        "[链接](https://example.com)\n"));
    tab.show();
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("第一项")), 3000);

    // 预览中任务复选框是 qingmo-task:// 链接，且样式不带蓝色下划线/蓝色文字
    QVERIFY(tab.preview()->toHtml().contains(QStringLiteral("qingmo-task://0")));
    QVERIFY(tab.preview()->toHtml().contains(QStringLiteral("qingmo-task://1")));
    QVERIFY(!tab.preview()->toHtml().contains(QStringLiteral("qingmo-task://2")));
    bool foundTaskAnchor = false;
    const QColor accent = tab.theme().accent;
    for (QTextBlock b = tab.preview()->document()->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment fr = it.fragment();
            if (!fr.isValid()) {
                continue;
            }
            const QTextCharFormat cf = fr.charFormat();
            if (!cf.isAnchor() && !cf.hasProperty(QTextFormat::AnchorHref)) {
                continue;
            }
            if (!cf.anchorHref().startsWith(QStringLiteral("qingmo-task://"))) {
                continue;
            }
            foundTaskAnchor = true;
            QCOMPARE(cf.underlineStyle(), QTextCharFormat::NoUnderline);
            QVERIFY(cf.foreground().color() != accent);
            QCOMPARE(cf.foreground().color(), tab.theme().previewText);
        }
    }
    QVERIFY(foundTaskAnchor);

    QStringList lines = tab.editor()->toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.at(2), QStringLiteral("- [ ] 第一项"));
    QCOMPARE(lines.at(3), QStringLiteral("- [x] 第二项"));
    QCOMPARE(tab.preview()->toPlainText().count(QStringLiteral("☑")), 1);

    // 点击第一个任务：只切换 checkbox 字符，缩进/列表符号保持不变，预览同步刷新
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-task://0")))));
    lines = tab.editor()->toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.at(2), QStringLiteral("- [x] 第一项"));
    QCOMPARE(lines.at(3), QStringLiteral("- [x] 第二项"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().count(QStringLiteral("☑")) == 2, 2000);
    QVERIFY(tab.editor()->document()->isUndoAvailable());

    // 再次点击恢复未勾选
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-task://0")))));
    lines = tab.editor()->toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.at(2), QStringLiteral("- [ ] 第一项"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().count(QStringLiteral("☑")) == 1, 2000);

    // 撤销栈可撤销：撤销最后一次切换回到勾选状态，再重做恢复
    tab.editor()->document()->undo();
    lines = tab.editor()->toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.at(2), QStringLiteral("- [x] 第一项"));
    tab.editor()->document()->redo();
    lines = tab.editor()->toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.at(2), QStringLiteral("- [ ] 第一项"));

    // 代码块内的 "- [ ]" 不计入任务索引；越界索引忽略并提示，不修改源文
    const QString before = tab.editor()->toPlainText();
    QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-task://2")))));
    QCOMPARE(tab.editor()->toPlainText(), before);
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("- [ ] 代码内任务")));
    QVERIFY(!statusSpy.isEmpty());
    QVERIFY(QMetaObject::invokeMethod(&tab, "onAnchorClicked",
                                      Q_ARG(QUrl, QUrl(QStringLiteral("qingmo-task://999")))));
    QCOMPARE(tab.editor()->toPlainText(), before);
}

void TestGui::themeLinkUnderlineAndCodeBlockBorders()
{
    DocumentTab tab;
    tab.resize(900, 820);
    tab.show();
    const QString md = QStringLiteral(
        "# 标题\n\n"
        "- [ ] 任务\n\n"
        "[示例链接](https://example.com)\n\n"
        "```cpp\n"
        "int answer = 42;\n"
        "int second = 7;\n"
        "```\n\n"
        "正文段落。\n");

    auto findAnchorFormat = [&tab](const QString& href, bool prefix, QTextCharFormat* out) {
        if (!out) {
            return false;
        }
        QTextDocument* doc = tab.preview()->document();
        if (!doc) {
            return false;
        }
        for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment fr = it.fragment();
                if (!fr.isValid()) {
                    continue;
                }
                const QTextCharFormat cf = fr.charFormat();
                if (!cf.isAnchor() && !cf.hasProperty(QTextFormat::AnchorHref)) {
                    continue;
                }
                const QString h = cf.anchorHref();
                if (prefix ? h.startsWith(href) : (h == href)) {
                    *out = cf;
                    return true;
                }
            }
        }
        return false;
    };
    auto findCodeTable = [&tab]() -> QTextTable* {
        QTextDocument* doc = tab.preview()->document();
        if (!doc) {
            return nullptr;
        }
        QTextTable* found = nullptr;
        std::function<void(QTextFrame*)> walk = [&](QTextFrame* frame) {
            for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
                QTextFrame* child = it.currentFrame();
                if (!child) {
                    continue;
                }
                if (!found) {
                    if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                        if (table->rows() == 1 && table->columns() == 1) {
                            QString text;
                            for (QTextFrame::iterator cit = table->cellAt(0, 0).begin(); !cit.atEnd(); ++cit) {
                                text += cit.currentBlock().text();
                            }
                            if (text.contains(QStringLiteral("int answer"))) {
                                found = table;
                            }
                        }
                    }
                }
                walk(child);
            }
        };
        walk(doc->rootFrame());
        return found;
    };

    // 公文：链接文字墨色、下划线公文红；代码块 1px #d9d6d0 边框 + #f6f5f2 背景，且代码行不套首行缩进
    tab.setTheme(makeThemeById(QStringLiteral("gongwen")), true);
    tab.setUntitledText(md);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QTextCharFormat cf;
        return tab.preview()->toPlainText().contains(QStringLiteral("int answer"))
            && findAnchorFormat(QStringLiteral("https://example.com"), false, &cf)
            && cf.underlineColor() == QColor(QStringLiteral("#d40000"));
    }()), 3000);
    QTextCharFormat linkFormat;
    QVERIFY(findAnchorFormat(QStringLiteral("https://example.com"), false, &linkFormat));
    QCOMPARE(linkFormat.underlineStyle(), QTextCharFormat::SingleUnderline);
    QCOMPARE(linkFormat.underlineColor(), QColor(QStringLiteral("#d40000")));
    QCOMPARE(linkFormat.foreground().color(), QColor(QStringLiteral("#111111")));
    QCOMPARE(linkFormat.anchorHref(), QStringLiteral("https://example.com"));
    QTextCharFormat taskFormat;
    QVERIFY(findAnchorFormat(QStringLiteral("qingmo-task://"), true, &taskFormat));
    QCOMPARE(taskFormat.underlineStyle(), QTextCharFormat::NoUnderline);
    QCOMPARE(taskFormat.foreground().color(), QColor(QStringLiteral("#111111")));

    QTextTable* gongwenTable = findCodeTable();
    QVERIFY(gongwenTable != nullptr);
    QVERIFY(gongwenTable->format().property(DocumentTab::kPreviewCodeBlockTableProperty).toBool());
    QTextTableCellFormat gongwenCell = gongwenTable->cellAt(0, 0).format().toTableCellFormat();
    QVERIFY(gongwenCell.topBorder() >= 1.0);
    QCOMPARE(gongwenCell.topBorderBrush().color(), QColor(QStringLiteral("#d9d6d0")));
    QCOMPARE(gongwenCell.background().color(), QColor(QStringLiteral("#f6f5f2")));
    QVERIFY(gongwenCell.topPadding() >= 8.0);
    QString gongwenCodeText;
    for (QTextFrame::iterator cit = gongwenTable->cellAt(0, 0).begin(); !cit.atEnd(); ++cit) {
        const QTextBlock b = cit.currentBlock();
        gongwenCodeText += b.text() + QLatin1Char('\n');
        if (!b.text().isEmpty()) {
            QVERIFY(b.blockFormat().textIndent() < 0.5);
        }
    }
    QVERIFY(gongwenCodeText.contains(QStringLiteral("int answer = 42;")));
    QVERIFY(gongwenCodeText.contains(QStringLiteral("int second = 7;")));

    // Purple：链接文字 #2aa899、下划线 #bbbbbb；代码块 1px #e7e7e7 + 圆角 5px + #fdfdfd 背景
    tab.setTheme(makeThemeById(QStringLiteral("purple")), true);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QTextCharFormat cf;
        return findAnchorFormat(QStringLiteral("https://example.com"), false, &cf)
            && cf.underlineColor() == QColor(QStringLiteral("#bbbbbb"));
    }()), 3000);
    QVERIFY(findAnchorFormat(QStringLiteral("https://example.com"), false, &linkFormat));
    QCOMPARE(linkFormat.underlineStyle(), QTextCharFormat::SingleUnderline);
    QCOMPARE(linkFormat.underlineColor(), QColor(QStringLiteral("#bbbbbb")));
    QCOMPARE(linkFormat.foreground().color(), QColor(QStringLiteral("#2aa899")));
    QTextTable* purpleTable = findCodeTable();
    QVERIFY(purpleTable != nullptr);
    QCOMPARE(purpleTable->format().property(DocumentTab::kPreviewCodeBlockRadiusProperty).toInt(), 5);
    QTextTableCellFormat purpleCell = purpleTable->cellAt(0, 0).format().toTableCellFormat();
    QVERIFY(purpleCell.topBorder() >= 1.0);
    QCOMPARE(purpleCell.topBorderBrush().color(), QColor(QStringLiteral("#e7e7e7")));
    QCOMPARE(purpleCell.background().color(), QColor(QStringLiteral("#fdfdfd")));

    // 悬停反馈：鼠标移到链接上出现高亮 ExtraSelection 与手型光标，离开后清除
    {
        QTextDocument* doc = tab.preview()->document();
        int linkStart = -1;
        int linkLength = 0;
        for (QTextBlock b = doc->begin(); b.isValid() && linkStart < 0; b = b.next()) {
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment fr = it.fragment();
                if (!fr.isValid()) {
                    continue;
                }
                const QTextCharFormat cf = fr.charFormat();
                if (cf.isAnchor() && cf.anchorHref() == QStringLiteral("https://example.com")) {
                    linkStart = fr.position();
                    linkLength = fr.length();
                    break;
                }
            }
        }
        QVERIFY(linkStart >= 0 && linkLength > 0);
        QTextCursor c1(doc);
        c1.setPosition(linkStart);
        QTextCursor c2(doc);
        c2.setPosition(linkStart + linkLength);
        const QRect r1 = tab.preview()->cursorRect(c1);
        const QRect r2 = tab.preview()->cursorRect(c2);
        const QPoint hoverPos((r1.left() + r2.left()) / 2, r1.center().y());
        QCOMPARE(tab.preview()->anchorAt(hoverPos), QStringLiteral("https://example.com"));
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(hoverPos), Qt::NoButton, Qt::NoButton,
                              Qt::NoModifier);
        QApplication::sendEvent(tab.preview()->viewport(), &moveEvent);
        QVERIFY(!tab.preview()->extraSelections().isEmpty());
        QCOMPARE(tab.preview()->viewport()->cursor().shape(), Qt::PointingHandCursor);
        QEvent leaveEvent(QEvent::Leave);
        QApplication::sendEvent(tab.preview()->viewport(), &leaveEvent);
        QVERIFY(tab.preview()->extraSelections().isEmpty());
    }

    // Notion：链接文字 #37352f、下划线同色；代码块无边框、圆角 4px、背景 #f7f6f3
    tab.setTheme(makeThemeById(QStringLiteral("notion")), true);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QTextCharFormat cf;
        return findAnchorFormat(QStringLiteral("https://example.com"), false, &cf)
            && cf.underlineColor() == QColor(QStringLiteral("#37352f"));
    }()), 3000);
    QVERIFY(findAnchorFormat(QStringLiteral("https://example.com"), false, &linkFormat));
    QCOMPARE(linkFormat.underlineColor(), QColor(QStringLiteral("#37352f")));
    QCOMPARE(linkFormat.foreground().color(), QColor(QStringLiteral("#37352f")));
    QTextTable* notionTable = findCodeTable();
    QVERIFY(notionTable != nullptr);
    QCOMPARE(notionTable->format().property(DocumentTab::kPreviewCodeBlockRadiusProperty).toInt(), 4);
    QTextTableCellFormat notionCell = notionTable->cellAt(0, 0).format().toTableCellFormat();
    QVERIFY(notionCell.topBorder() < 0.5);
    QCOMPARE(notionCell.background().color(), QColor(QStringLiteral("#f7f6f3")));

    // 其余主题默认 accent 色下划线
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QTextCharFormat cf;
        return findAnchorFormat(QStringLiteral("https://example.com"), false, &cf)
            && cf.underlineColor() == tab.theme().accent;
    }()), 3000);
    QVERIFY(findAnchorFormat(QStringLiteral("https://example.com"), false, &linkFormat));
    QCOMPARE(linkFormat.underlineColor(), tab.theme().accent);
}

void TestGui::focusModeKeyboardExit()
{
    MainWindow window;
    window.openFiles({QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md")});
    window.resize(1000, 650);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTest::qWait(30);

    QAction* focus = nullptr;
    for (QAction* a : window.findChildren<QAction*>()) {
        if (a->text().contains(QStringLiteral("专注模式"))) {
            focus = a;
            break;
        }
    }
    QVERIFY(focus != nullptr);
    QMenuBar* appMenu = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(appMenu != nullptr);
    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    CodeEditor* editor = tab->editor();
    QVERIFY(editor != nullptr);
    editor->setFocus();
    QTest::qWait(20);

    // 专注模式隐藏菜单/工具栏后，F8 必须仍能再次触发退出（Qt 仅会在可见关联控件上注册 QAction 快捷键）。
    QTest::keyClick(editor, Qt::Key_F8);
    QTRY_VERIFY_WITH_TIMEOUT(focus->isChecked(), 2000);
    QVERIFY(!appMenu->isVisible());
    QTest::keyClick(editor, Qt::Key_F8);
    QTRY_VERIFY_WITH_TIMEOUT(!focus->isChecked(), 2000);
    QVERIFY(appMenu->isVisible());

    // Esc 兜底退出专注模式。
    QTest::keyClick(editor, Qt::Key_F8);
    QTRY_VERIFY_WITH_TIMEOUT(focus->isChecked(), 2000);
    QTest::keyClick(editor, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!focus->isChecked(), 2000);
    QVERIFY(appMenu->isVisible());
}

void TestGui::menuBarHoverClearsOnLeave()
{
    MainWindow window;
    window.resize(1000, 650);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTest::qWait(30);

    QMenuBar* bar = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(bar != nullptr);
    QVERIFY(!bar->actions().isEmpty());

    // 悬停激活项：指针离开菜单栏后应立即清除激活高亮
    const QRect firstItem = bar->actionGeometry(bar->actions().first());
    QVERIFY(firstItem.isValid() && !firstItem.isEmpty());
    QMouseEvent hover(QEvent::MouseMove, QPointF(firstItem.center()), Qt::NoButton, Qt::NoButton,
                      Qt::NoModifier);
    QApplication::sendEvent(bar, &hover);
    QCoreApplication::processEvents();
    QVERIFY(bar->activeAction() != nullptr);
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(bar, &leave);
    QCoreApplication::processEvents();
    QVERIFY(bar->activeAction() == nullptr);

    // 键盘/点击后菜单栏持有焦点：指针离开也应清除，避免“文件”一直保持 :focus 高亮
    bar->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    QVERIFY(bar->hasFocus());
    QApplication::sendEvent(bar, &leave);
    QCoreApplication::processEvents();
    QVERIFY(!bar->hasFocus());
}

QTEST_MAIN(TestGui)
#include "test_gui.moc"
