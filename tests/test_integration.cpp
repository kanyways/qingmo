// QingMo - 主窗口集成测试（扩展菜单/插件命令/模板集市、外观设置、嵌入预览）
#include "core/appearancesettings.h"
#include "editor/codeeditor.h"
#include "extensions/pluginmanager.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/appearancesettingsdialog.h"
#include "ui/documenttab.h"
#include "ui/mainwindow.h"
#include "ui/pluginmanagerdialog.h"
#include "ui/templatemarketdialog.h"

#include <QAction>
#include <QApplication>
#include <QDate>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QtTest>

using namespace qingmo;

namespace {

QString shotDir()
{
    return qEnvironmentVariable("QINGMO_M1_SHOT_DIR");
}

void maybeSaveShot(QWidget& widget, const QString& fileName)
{
    const QString dir = shotDir();
    if (dir.isEmpty()) {
        return;
    }
    QDir().mkpath(dir);
    widget.grab().save(dir + QLatin1Char('/') + fileName);
}

bool writeTextFile(const QString& path, const QString& text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(text.toUtf8()) >= 0;
}

bool copyDirectoryRecursive(const QString& src, const QString& dst)
{
    if (!QDir().mkpath(dst)) {
        return false;
    }
    const QFileInfoList entries = QDir(src).entryInfoList(
        QDir::NoDotAndDotDot | QDir::AllEntries, QDir::Name);
    for (const QFileInfo& entry : entries) {
        const QString target = dst + QLatin1Char('/') + entry.fileName();
        if (entry.isDir()) {
            if (!copyDirectoryRecursive(entry.absoluteFilePath(), target)) {
                return false;
            }
        } else if (!QFile::copy(entry.absoluteFilePath(), target)) {
            return false;
        }
    }
    return true;
}

QAction* findThemeAction(QWidget* root, const QString& themeId)
{
    for (QMenu* menu : root->findChildren<QMenu*>()) {
        for (QAction* action : menu->actions()) {
            if (action && action->data().toString() == themeId) {
                return action;
            }
        }
    }
    return nullptr;
}

DocumentTab* findTabByPath(MainWindow& window, const QString& path)
{
    const QString wanted = QFileInfo(path).absoluteFilePath();
    for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
        if (tab && QFileInfo(tab->filePath()).absoluteFilePath() == wanted) {
            return tab;
        }
    }
    return nullptr;
}

} // namespace

class TestIntegration : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void extensionMenuAndDialogs();
    void appearanceSettingsPersistAndApply();
    void embedPreviewInMainWindow();
    void pluginCommandsExecute();
    void newTabTitleHasNoInitialDirtyMarker();
    void exportTitleStripsExtensionInMainWindow();
    void cliOutputsUtf8();

private:
    bool createdBuiltinDir_ = false;
    bool createdStudentKit_ = false;
    QString builtinDir_;
    QString studentKitDest_;
};

void TestIntegration::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("QingMo"));
    QCoreApplication::setApplicationName(QStringLiteral("QingMo"));
    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    settings.clear();
    settings.sync();

    // 准备内置示例插件，验证扩展菜单与插件命令集成（测试结束清理）
    const QString source = QStringLiteral(QINGMO_SOURCE_DIR) + QStringLiteral("/examples/plugins/student-kit");
    if (!QDir(source).exists()) {
        return;
    }
    builtinDir_ = QDir(QCoreApplication::applicationDirPath())
                      .absoluteFilePath(QStringLiteral("qingmo-plugins"));
    if (!QDir(builtinDir_).exists()) {
        if (!QDir().mkpath(builtinDir_)) {
            return;
        }
        createdBuiltinDir_ = true;
    }
    studentKitDest_ = builtinDir_ + QStringLiteral("/student-kit");
    if (!QDir(studentKitDest_).exists()) {
        if (copyDirectoryRecursive(source, studentKitDest_)) {
            createdStudentKit_ = true;
        }
    }
}

void TestIntegration::cleanupTestCase()
{
    if (createdStudentKit_) {
        QDir(studentKitDest_).removeRecursively();
    }
    if (createdBuiltinDir_) {
        QDir(builtinDir_).removeRecursively();
    }
}

void TestIntegration::extensionMenuAndDialogs()
{
    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    maybeSaveShot(window, QStringLiteral("main_window.png"));

    QMenuBar* bar = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(bar != nullptr);
    QStringList topTexts;
    for (QAction* action : bar->actions()) {
        topTexts.append(action->text());
    }
    const int knowledgeIdx = topTexts.indexOf(QStringLiteral("知识库"));
    const int extensionIdx = topTexts.indexOf(QStringLiteral("扩展"));
    const int helpIdx = topTexts.indexOf(QStringLiteral("帮助"));
    QVERIFY(knowledgeIdx >= 0);
    QVERIFY(extensionIdx > knowledgeIdx);
    QVERIFY(helpIdx > extensionIdx);

    QMenu* extensionMenu = nullptr;
    for (QAction* action : bar->actions()) {
        if (action->text() == QStringLiteral("扩展")) {
            extensionMenu = action->menu();
        }
    }
    QVERIFY(extensionMenu != nullptr);
    QCOMPARE(extensionMenu->objectName(), QStringLiteral("ExtensionMenu"));
    QStringList extensionTexts;
    for (QAction* action : extensionMenu->actions()) {
        if (!action->isSeparator()) {
            extensionTexts.append(action->text());
        }
    }
    QVERIFY(extensionTexts.contains(QStringLiteral("模板集市…")));
    QVERIFY(extensionTexts.contains(QStringLiteral("插件管理…")));
    QVERIFY(extensionTexts.contains(QStringLiteral("插件命令")));

    QMenu* commandsMenu = window.findChild<QMenu*>(QStringLiteral("PluginCommandsMenu"));
    QVERIFY(commandsMenu != nullptr);
    QVERIFY(commandsMenu->menuAction()->isVisible());
    QStringList commandObjectNames;
    bool allCommandsDisabledWithoutTab = true;
    for (QAction* action : commandsMenu->actions()) {
        commandObjectNames.append(action->objectName());
        if (action->isEnabled()) {
            allCommandsDisabledWithoutTab = false;
        }
    }
    QVERIFY(commandObjectNames.contains(
        QStringLiteral("PluginAction:com.example.student-kit:insert-review")));
    QVERIFY(commandObjectNames.contains(
        QStringLiteral("PluginAction:com.example.student-kit:wrap-bold")));
    QVERIFY(allCommandsDisabledWithoutTab);

    if (!shotDir().isEmpty()) {
        extensionMenu->popup(window.mapToGlobal(QPoint(160, 70)));
        QCoreApplication::processEvents();
        QTest::qWait(30);
        maybeSaveShot(*extensionMenu, QStringLiteral("extension_menu.png"));
        extensionMenu->hide();
    }

    QAction* marketAction = nullptr;
    QAction* pluginAction = nullptr;
    for (QAction* action : extensionMenu->actions()) {
        if (action->text() == QStringLiteral("模板集市…")) {
            marketAction = action;
        } else if (action->text() == QStringLiteral("插件管理…")) {
            pluginAction = action;
        }
    }
    QVERIFY(marketAction != nullptr);
    QVERIFY(pluginAction != nullptr);

    marketAction->trigger();
    QCoreApplication::processEvents();
    TemplateMarketDialog* marketDialog
        = window.findChild<TemplateMarketDialog*>(QStringLiteral("TemplateMarketDialog"));
    QVERIFY(marketDialog != nullptr);
    QVERIFY(marketDialog->isVisible());
    QVERIFY(marketDialog->market() != nullptr);
    marketAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(window.findChildren<TemplateMarketDialog*>(QStringLiteral("TemplateMarketDialog")).size(), 1);
    QVERIFY(marketDialog->isVisible());

    // 主题切换时已打开对话框同步主题
    QAction* inkAction = findThemeAction(&window, QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(marketDialog->currentTheme().id, QStringLiteral("ink"));
    QTest::qWait(30);
    maybeSaveShot(*marketDialog, QStringLiteral("template_market.png"));
    marketDialog->close();
    QCoreApplication::processEvents();

    pluginAction->trigger();
    QCoreApplication::processEvents();
    PluginManagerDialog* pluginDialog
        = window.findChild<PluginManagerDialog*>(QStringLiteral("PluginManagerDialog"));
    QVERIFY(pluginDialog != nullptr);
    QVERIFY(pluginDialog->isVisible());
    QVERIFY(pluginDialog->manager() != nullptr);
    pluginAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(window.findChildren<PluginManagerDialog*>(QStringLiteral("PluginManagerDialog")).size(), 1);
    QCOMPARE(pluginDialog->currentTheme().id, QStringLiteral("ink"));
    QTest::qWait(30);
    maybeSaveShot(*pluginDialog, QStringLiteral("plugin_manager.png"));
    pluginDialog->close();
    QCoreApplication::processEvents();
}

void TestIntegration::appearanceSettingsPersistAndApply()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notePath = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeTextFile(notePath, QStringLiteral(
        "# 外观集成标题\n\n正文段落用于验证主窗口外观设置应用。\n\n- 列表项一\n")));
    const QString secondPath = dir.filePath(QStringLiteral("second.md"));
    QVERIFY(writeTextFile(secondPath, QStringLiteral("# 第二篇\n\n第二篇正文。\n")));

    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    settings.remove(QStringLiteral("appearance"));
    settings.sync();

    AppearanceSettings wanted;
    wanted.fontFamily = QStringLiteral("DejaVu Sans");
    wanted.lineHeight = 1.75;
    wanted.pageMarginPx = 44;
    wanted.customCss = QStringLiteral("p { color: #123456; }");
    const AppearanceSettings normalized = wanted.normalized();

    {
        MainWindow window;
        window.resize(1180, 760);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.openFile(notePath);
        DocumentTab* tab = findTabByPath(window, notePath);
        QVERIFY(tab != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("外观集成标题")),
                                 3000);

        QAction* appearanceAction
            = window.findChild<QAction*>(QStringLiteral("ActionAppearanceSettings"));
        QVERIFY(appearanceAction != nullptr);
        appearanceAction->trigger();
        QCoreApplication::processEvents();
        AppearanceSettingsDialog* dialog
            = window.findChild<AppearanceSettingsDialog*>(QStringLiteral("AppearanceSettingsDialog"));
        QVERIFY(dialog != nullptr);
        QVERIFY(dialog->isVisible());
        dialog->setSettings(wanted);
        QCoreApplication::processEvents();
        QTest::qWait(30);
        maybeSaveShot(*dialog, QStringLiteral("appearance_dialog.png"));
        dialog->accept();
        QCoreApplication::processEvents();
        QVERIFY(!dialog->isVisible());

        QCOMPARE(tab->appearanceSettings(), normalized);
        const QString css = tab->preview()->document()->defaultStyleSheet();
        QVERIFY(css.contains(QStringLiteral("font-family: \"DejaVu Sans\";")));
        QVERIFY(css.contains(QStringLiteral("line-height: 175%;")));
        QVERIFY(css.contains(QStringLiteral("padding: 44px;")));
        QVERIFY(css.contains(QStringLiteral("color: #123456;")));
        QVERIFY(qAbs(tab->preview()->document()->documentMargin() - 44.0) < 0.01);
        QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("正文段落")),
                                 3000);
        QTest::qWait(30);
        maybeSaveShot(window, QStringLiteral("appearance_preview.png"));
        maybeSaveShot(*tab, QStringLiteral("appearance_preview_tab.png"));

        // 持久化到 QSettings
        QSettings persisted(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
        persisted.beginGroup(QStringLiteral("appearance"));
        QCOMPARE(persisted.value(QStringLiteral("fontFamily")).toString(), QStringLiteral("DejaVu Sans"));
        QCOMPARE(persisted.value(QStringLiteral("pageMarginPx")).toInt(), 44);
        QVERIFY(qAbs(persisted.value(QStringLiteral("lineHeight")).toDouble() - 1.75) < 0.001);
        QVERIFY(persisted.value(QStringLiteral("customCss")).toString().contains(QStringLiteral("#123456")));
        persisted.endGroup();

        // 新开标签页继承外观设置
        window.openFile(secondPath);
        DocumentTab* secondTab = findTabByPath(window, secondPath);
        QVERIFY(secondTab != nullptr);
        QCOMPARE(secondTab->appearanceSettings(), normalized);
        for (DocumentTab* t : window.findChildren<DocumentTab*>()) {
            QCOMPARE(t->appearanceSettings(), normalized);
        }

        // 主题切换后外观仍生效
        const QString currentThemeId = tab->theme().id;
        QString otherThemeId;
        for (const ThemeInfo& info : availableThemes()) {
            if (info.id != currentThemeId) {
                otherThemeId = info.id;
                break;
            }
        }
        QVERIFY(!otherThemeId.isEmpty());
        QAction* themeAction = findThemeAction(&window, otherThemeId);
        QVERIFY(themeAction != nullptr);
        themeAction->trigger();
        QCoreApplication::processEvents();
        QTRY_VERIFY_WITH_TIMEOUT(
            tab->preview()->document()->defaultStyleSheet().contains(QStringLiteral("DejaVu Sans")),
            3000);
        const QString themedCss = tab->preview()->document()->defaultStyleSheet();
        QVERIFY(themedCss.contains(QStringLiteral("line-height: 175%;")));
        QVERIFY(themedCss.contains(QStringLiteral("color: #123456;")));
        QVERIFY(qAbs(tab->preview()->document()->documentMargin() - 44.0) < 0.01);
        QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("正文段落")),
                                 3000);
    }

    // 重启（新主窗口）从 QSettings 恢复外观设置
    {
        MainWindow restored;
        restored.openFile(notePath);
        DocumentTab* tab = findTabByPath(restored, notePath);
        QVERIFY(tab != nullptr);
        QCOMPARE(tab->appearanceSettings(), normalized);
        QVERIFY(qAbs(tab->preview()->document()->documentMargin() - 44.0) < 0.01);
        QVERIFY(tab->preview()->document()->defaultStyleSheet().contains(
            QStringLiteral("DejaVu Sans")));
    }
}

void TestIntegration::embedPreviewInMainWindow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).absolutePath();
    const QString targetPath = root + QStringLiteral("/target.md");
    const QString mainPath = root + QStringLiteral("/main.md");
    const QString otherPath = root + QStringLiteral("/other.md");
    QVERIFY(writeTextFile(targetPath, QStringLiteral(
        "# 目标笔记\n\n目标正文 MAIN_EMBED_TARGET。\n\n## 章节\n\n章节内容 SECTION_EMBED。\n")));
    QVERIFY(writeTextFile(mainPath, QStringLiteral(
        "# 主笔记\n\n开头 MAIN_EMBED_DOC。\n\n![[target]]\n\n![[target#章节]]\n\n结尾段落。\n")));
    QVERIFY(writeTextFile(otherPath, QStringLiteral(
        "# 另一篇\n\n开头 OTHER_EMBED_DOC。\n\n![[target]]\n")));

    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFolder(root);

    window.openFile(otherPath);
    DocumentTab* otherTab = findTabByPath(window, otherPath);
    QVERIFY(otherTab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(
        otherTab->preview()->toPlainText().contains(QStringLiteral("MAIN_EMBED_TARGET")), 4000);
    QVERIFY(otherTab->preview()->toPlainText().contains(QStringLiteral("嵌入")));

    window.openFile(mainPath);
    DocumentTab* mainTab = findTabByPath(window, mainPath);
    QVERIFY(mainTab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(
        mainTab->preview()->toPlainText().contains(QStringLiteral("MAIN_EMBED_TARGET")), 4000);
    const QString previewText = mainTab->preview()->toPlainText();
    QVERIFY(previewText.contains(QStringLiteral("嵌入")));
    QVERIFY(previewText.contains(QStringLiteral("SECTION_EMBED")));
    QVERIFY(previewText.contains(QStringLiteral("MAIN_EMBED_DOC")));
    QVERIFY(previewText.contains(QStringLiteral("结尾段落")));

    QCoreApplication::processEvents();
    QTest::qWait(30);
    maybeSaveShot(*mainTab, QStringLiteral("embed_preview.png"));

    // 修改目标笔记并刷新索引，已打开标签页预览同步更新
    QVERIFY(writeTextFile(targetPath, QStringLiteral(
        "# 目标笔记\n\n目标正文 UPDATED_EMBED_TARGET。\n")));
    QAction* refreshAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action && action->text() == QStringLiteral("刷新知识库索引")) {
            refreshAction = action;
            break;
        }
    }
    QVERIFY(refreshAction != nullptr);
    refreshAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(
        mainTab->preview()->toPlainText().contains(QStringLiteral("UPDATED_EMBED_TARGET")), 4000);
    QTRY_VERIFY_WITH_TIMEOUT(
        otherTab->preview()->toPlainText().contains(QStringLiteral("UPDATED_EMBED_TARGET")), 4000);
    QVERIFY(!mainTab->preview()->toPlainText().contains(QStringLiteral("MAIN_EMBED_TARGET")));
}

void TestIntegration::pluginCommandsExecute()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notePath = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeTextFile(notePath, QStringLiteral("hello world\n")));

    MainWindow window;
    window.resize(1000, 700);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(notePath);
    DocumentTab* tab = findTabByPath(window, notePath);
    QVERIFY(tab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("hello world")), 3000);

    QAction* insertAction = window.findChild<QAction*>(
        QStringLiteral("PluginAction:com.example.student-kit:insert-review"));
    QAction* wrapAction = window.findChild<QAction*>(
        QStringLiteral("PluginAction:com.example.student-kit:wrap-bold"));
    QVERIFY(insertAction != nullptr);
    QVERIFY(wrapAction != nullptr);
    QVERIFY(insertAction->isEnabled());
    QVERIFY(wrapAction->isEnabled());
    QCOMPARE(insertAction->text(), QStringLiteral("插入复习提纲"));
    QCOMPARE(wrapAction->text(), QStringLiteral("加粗选区"));

    insertAction->trigger();
    QCoreApplication::processEvents();
    const QString expectedDate = QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"));
    const QString inserted = tab->editor()->toPlainText();
    QVERIFY2(inserted.startsWith(QStringLiteral("# 复习提纲 ") + expectedDate),
             qPrintable(inserted.left(80)));
    QVERIFY(inserted.contains(QStringLiteral("hello world")));
    QVERIFY(tab->editor()->document()->isUndoAvailable());
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("已执行插件命令")));

    // 撤销/重做可用且恢复正确
    tab->editor()->undo();
    QCOMPARE(tab->editor()->toPlainText(), QStringLiteral("hello world\n"));
    tab->editor()->redo();
    QVERIFY(tab->editor()->toPlainText().startsWith(QStringLiteral("# 复习提纲 ")));

    // wrapSelection：保持原选区并包裹
    tab->editor()->setPlainText(QStringLiteral("hello world\n"));
    QTextCursor select(tab->editor()->document());
    select.setPosition(0);
    select.setPosition(5, QTextCursor::KeepAnchor);
    tab->editor()->setTextCursor(select);
    wrapAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tab->editor()->toPlainText(), QStringLiteral("**hello** world\n"));
    QCOMPARE(tab->editor()->textCursor().selectedText(), QStringLiteral("hello"));
    QVERIFY(tab->editor()->document()->isUndoAvailable());
}

void TestIntegration::newTabTitleHasNoInitialDirtyMarker()
{
    MainWindow window;
    window.resize(1100, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    QAction* newAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action && action->text() == QStringLiteral("新建")) {
            newAction = action;
            break;
        }
    }
    QVERIFY(newAction != nullptr);
    newAction->trigger();
    QCoreApplication::processEvents();

    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QTabWidget* tabs = nullptr;
    for (QTabWidget* candidate : window.findChildren<QTabWidget*>()) {
        if (candidate && candidate->indexOf(tab) >= 0) {
            tabs = candidate;
            break;
        }
    }
    QVERIFY(tabs != nullptr);
    const int tabIndex = tabs->indexOf(tab);
    QVERIFY(tabIndex >= 0);
    QVERIFY(!tab->isModified());
    QCOMPARE(tabs->tabText(tabIndex), QStringLiteral("未命名"));
    QVERIFY(!tabs->tabText(tabIndex).contains(QStringLiteral("●")));
    QVERIFY(!window.windowTitle().contains(QStringLiteral("●")));

    // 修改后显示脏标记
    tab->editor()->insertPlainText(QStringLiteral("新内容"));
    QCoreApplication::processEvents();
    QVERIFY(tab->isModified());
    QVERIFY2(tabs->tabText(tabIndex).startsWith(QStringLiteral("● ")),
             qPrintable(tabs->tabText(tabIndex)));
    QVERIFY(window.windowTitle().contains(QStringLiteral("●")));

    // 恢复未修改后脏标记消失
    tab->editor()->document()->setModified(false);
    QCoreApplication::processEvents();
    QCOMPARE(tabs->tabText(tabIndex), QStringLiteral("未命名"));

    // 关闭空白未修改标签不弹出保存确认
    QPointer<DocumentTab> guard(tab);
    int modalSeen = 0;
    QTimer modalWatch;
    modalWatch.setInterval(10);
    QObject::connect(&modalWatch, &QTimer::timeout, [&]() {
        if (QWidget* modal = QApplication::activeModalWidget()) {
            ++modalSeen;
            modal->close();
        }
    });
    modalWatch.start();
    QTabBar* bar = tabs->tabBar();
    QWidget* closeButton = bar->tabButton(tabIndex, QTabBar::RightSide);
    QVERIFY(closeButton != nullptr);
    QTest::mouseClick(closeButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    QTest::qWait(50);
    modalWatch.stop();
    QCOMPARE(modalSeen, 0);
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 1000);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 1000);
    QWidget* freshPage = tabs->widget(0);
    QVERIFY(freshPage != nullptr);
    QCOMPARE(tabs->tabText(0), QStringLiteral("未命名"));
    auto* freshTab = qobject_cast<DocumentTab*>(freshPage);
    QVERIFY(freshTab != nullptr);
    QVERIFY(!freshTab->isModified());
}

void TestIntegration::exportTitleStripsExtensionInMainWindow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notePath = dir.filePath(QStringLiteral("export.md"));
    QVERIFY(writeTextFile(notePath, QStringLiteral("# 标题\n\n导出正文段落。\n")));

    MainWindow window;
    window.resize(1100, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(notePath);
    DocumentTab* tab = findTabByPath(window, notePath);
    QVERIFY(tab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("导出正文段落")),
                             3000);

    QAction* exportHtmlAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action && action->text() == QStringLiteral("导出为 HTML…")) {
            exportHtmlAction = action;
            break;
        }
    }
    QVERIFY(exportHtmlAction != nullptr);

    const QString outPath = dir.filePath(QStringLiteral("result.html"));
    bool picked = false;
    QTimer driver;
    driver.setInterval(20);
    int attempts = 0;
    int stage = 0;
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        ++attempts;
        if (attempts > 250) {
            if (QWidget* modal = QApplication::activeModalWidget()) {
                modal->close();
            }
            driver.stop();
            return;
        }
        auto* fileDialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!fileDialog) {
            return;
        }
        if (stage == 0) {
            fileDialog->setDirectory(dir.path());
            fileDialog->selectFile(QStringLiteral("result.html"));
            stage = 1;
            return;
        }
        if (auto* edit = fileDialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) {
            edit->setText(QStringLiteral("result.html"));
        }
        QDialogButtonBox* box = fileDialog->findChild<QDialogButtonBox*>();
        QPushButton* saveButton = box ? box->button(QDialogButtonBox::Save) : nullptr;
        if (!saveButton && box) {
            for (QAbstractButton* button : box->buttons()) {
                if (button && box->buttonRole(button) == QDialogButtonBox::AcceptRole) {
                    saveButton = qobject_cast<QPushButton*>(button);
                    break;
                }
            }
        }
        picked = true;
        if (saveButton) {
            saveButton->click();
        } else {
            static_cast<QDialog*>(fileDialog)->accept();
        }
        driver.stop();
    });
    driver.start();
    exportHtmlAction->trigger();
    driver.stop();
    QVERIFY(picked);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(outPath), 1500);
    QFile outFile(outPath);
    QVERIFY(outFile.open(QIODevice::ReadOnly));
    const QString html = QString::fromUtf8(outFile.readAll());
    QVERIFY2(html.contains(QStringLiteral("<title>export</title>")), qPrintable(html.left(400)));
    QVERIFY(!html.contains(QStringLiteral("<title>export.md</title>")));
}

void TestIntegration::cliOutputsUtf8()
{
    // 按平台解析可执行文件路径：macOS 为 app bundle，Windows 可能带 .exe 或多配置子目录。
    QStringList candidates;
#ifdef Q_OS_MACOS
    candidates << QStringLiteral(QINGMO_BINARY_DIR "/QingMo.app/Contents/MacOS/QingMo");
#endif
#ifdef Q_OS_WIN
    candidates << QStringLiteral(QINGMO_BINARY_DIR "/QingMo.exe")
               << QStringLiteral(QINGMO_BINARY_DIR "/Release/QingMo.exe")
               << QStringLiteral(QINGMO_BINARY_DIR "/Debug/QingMo.exe");
#endif
    candidates << QStringLiteral(QINGMO_BINARY_DIR "/QingMo");
    QString executable;
    for (const QString& candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            executable = candidate;
            break;
        }
    }
    QVERIFY2(!executable.isEmpty(), qPrintable(candidates.join(QStringLiteral(", "))));
    QTemporaryDir envDir;
    QVERIFY(envDir.isValid());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.insert(QStringLiteral("HOME"), envDir.path());
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), envDir.filePath(QStringLiteral("config")));
    env.insert(QStringLiteral("XDG_DATA_HOME"), envDir.filePath(QStringLiteral("data")));
    env.insert(QStringLiteral("XDG_CACHE_HOME"), envDir.filePath(QStringLiteral("cache")));

    auto runCli = [&](const QStringList& arguments, int* exitCode, QByteArray* stdoutBytes,
                      QByteArray* stderrBytes) {
        QProcess process;
        process.setProcessEnvironment(env);
        process.start(executable, arguments);
        if (!process.waitForStarted(5000)) {
            return false;
        }
        if (!process.waitForFinished(10000)) {
            process.kill();
            process.waitForFinished(1000);
            return false;
        }
        *exitCode = process.exitCode();
        *stdoutBytes = process.readAllStandardOutput();
        *stderrBytes = process.readAllStandardError();
        return true;
    };

    int exitCode = -1;
    QByteArray out;
    QByteArray err;
    QVERIFY2(runCli({QStringLiteral("--help")}, &exitCode, &out, &err), "启动 QingMo --help 失败");
    QCOMPARE(exitCode, 0);
    const QString helpText = QString::fromUtf8(out);
    const QString expectedHelp = QStringLiteral("轻量跨平台 Markdown 编辑器");
    QVERIFY2(helpText.contains(expectedHelp), out.constData());
    QVERIFY(out.contains(expectedHelp.toUtf8()));
    QVERIFY2(!helpText.contains(QChar(0x00C3)) && !helpText.contains(QChar(0x00C2)),
             "帮助输出疑似双重 UTF-8 编码");
    QVERIFY(helpText.contains(QStringLiteral("用法：QingMo")));

    out.clear();
    err.clear();
    QVERIFY2(runCli({QStringLiteral("--no-such-option")}, &exitCode, &out, &err),
             "启动 QingMo --no-such-option 失败");
    QCOMPARE(exitCode, 2);
    const QString errorText = QString::fromUtf8(err);
    QVERIFY2(errorText.contains(QStringLiteral("未知选项")), err.constData());
    QVERIFY(errorText.contains(QStringLiteral("--no-such-option")));
    QVERIFY(err.contains(QString::fromUtf8("未知选项: --no-such-option\n").toUtf8()));
    QVERIFY2(!errorText.contains(QChar(0x00C3)) && !errorText.contains(QChar(0x00C2)),
             "错误输出疑似双重 UTF-8 编码");

    out.clear();
    err.clear();
    QVERIFY2(runCli({QStringLiteral("--version")}, &exitCode, &out, &err), "启动 QingMo --version 失败");
    QCOMPARE(exitCode, 0);
    const QString versionText = QString::fromUtf8(out);
    QVERIFY(versionText.contains(QStringLiteral("QingMo 0.1.0")));
    QVERIFY(versionText.contains(QStringLiteral("Qt ")));
}

QTEST_MAIN(TestIntegration)
#include "test_integration.moc"
