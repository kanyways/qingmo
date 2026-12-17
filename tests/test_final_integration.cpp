// QingMo - 最终集成测试（MainWindow 新菜单/对话框/插件主题/导出/视图模式/主题同步与离屏截图）
#include "editor/codeeditor.h"
#include "extensions/pluginmanager.h"
#include "extensions/templatemarket.h"
#include "knowledge/templatestore.h"
#include "theme.h"
#include "ui/backlinkspanel.h"
#include "ui/documenttab.h"
#include "ui/knowledgegraphdialog.h"
#include "ui/mainwindow.h"
#include "ui/mindmapview.h"
#include "ui/searchpanel.h"
#include "ui/syncmanagerdialog.h"
#include "ui/templatedialog.h"
#include "ui/viewmodeswitcher.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QtTest>

using namespace qingmo;

namespace {

const char kPluginId[] = "com.example.integ-theme";
const char kPluginLightId[] = "plugin:com.example.integ-theme:integ-light";
const char kPluginDarkId[] = "plugin:com.example.integ-theme:integ-dark";

QString shotDir()
{
    return qEnvironmentVariable("QINGMO_INTEG_SHOT_DIR");
}

void saveShot(QWidget& widget, const QString& fileName)
{
    const QString dir = shotDir();
    if (dir.trimmed().isEmpty()) {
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
    const QByteArray bytes = text.toUtf8();
    const bool ok = file.write(bytes) == bytes.size();
    file.close();
    return ok;
}

QString readTextFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

QByteArray readBytesFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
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

QAction* findActionByText(QWidget* root, const QString& text)
{
    for (QAction* action : root->findChildren<QAction*>()) {
        if (action && action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

QMenu* findTopMenu(MainWindow& window, const QString& title)
{
    QMenuBar* bar = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    if (!bar) {
        return nullptr;
    }
    for (QAction* action : bar->actions()) {
        if (action && action->text() == title) {
            return action->menu();
        }
    }
    return nullptr;
}

QTabWidget* findMainTabs(MainWindow& window)
{
    for (QTabWidget* candidate : window.findChildren<QTabWidget*>()) {
        if (candidate && candidate->tabsClosable()) {
            return candidate;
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

int findRowByText(QListWidget* list, const QString& text)
{
    for (int row = 0; row < list->count(); ++row) {
        if (list->item(row) && list->item(row)->text() == text) {
            return row;
        }
    }
    return -1;
}

/** 通过模态 QFileDialog 完成一次导出动作（与 test_integration 使用相同的驱动方式）。 */
bool runExportAction(QAction* action, const QString& targetDir, const QString& fileName)
{
    bool picked = false;
    QTimer driver;
    driver.setInterval(20);
    int attempts = 0;
    int stage = 0;
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        ++attempts;
        if (attempts > 400) {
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
            fileDialog->setDirectory(targetDir);
            fileDialog->selectFile(fileName);
            stage = 1;
            return;
        }
        if (auto* edit = fileDialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) {
            edit->setText(fileName);
        }
        QDialogButtonBox* box = fileDialog->findChild<QDialogButtonBox*>();
        QPushButton* saveButton = box ? box->button(QDialogButtonBox::Save) : nullptr;
        if (!saveButton && box) {
            for (QAbstractButton* button : box->buttons()) {
                if (button && box->buttonRole(button) == QDialogButtonBox::AcceptRole) {
                    saveButton = qobject_cast<QPushButton*>(button);
                    if (saveButton) {
                        break;
                    }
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
    action->trigger();
    driver.stop();
    QCoreApplication::processEvents();
    return picked;
}

} // namespace

class TestFinalIntegration : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void newActionsMenusAndIcons();
    void mindMapIntegration();
    void knowledgeGraphSyncAndStaticSite();
    void templateAndSearchIntegration();
    void pluginThemesAndExportStyles();
    void viewModeIntegration();
    void viewModeSwitchLargeDocumentCoalescing();
    void visualScreenshots();

private:
    QString builtinPluginsDir_;
    QString pluginDir_;
    bool createdBuiltinDir_ = false;
};

void TestFinalIntegration::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("QingMo"));
    QCoreApplication::setApplicationName(QStringLiteral("QingMo"));

    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir(configDir).removeRecursively();
    QDir().mkpath(configDir);
    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    settings.clear();
    settings.sync();

    builtinPluginsDir_ =
        QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("qingmo-plugins"));
    if (!QDir(builtinPluginsDir_).exists()) {
        QVERIFY(QDir().mkpath(builtinPluginsDir_));
        createdBuiltinDir_ = true;
    }
    pluginDir_ = builtinPluginsDir_ + QStringLiteral("/integ-theme");
    QDir(pluginDir_).removeRecursively();
    QVERIFY(QDir().mkpath(pluginDir_ + QStringLiteral("/styles")));
    const QString manifest = QStringLiteral(
        "{\n"
        "  \"format\": \"qingmo-plugin\",\n"
        "  \"id\": \"com.example.integ-theme\",\n"
        "  \"name\": \"集成测试主题\",\n"
        "  \"version\": \"1.0.0\",\n"
        "  \"author\": \"Integration Test\",\n"
        "  \"license\": \"MIT\",\n"
        "  \"description\": \"最终集成测试：自定义亮暗主题与导出样式\",\n"
        "  \"qingmoVersion\": \">=0.1.0 <1.0.0\",\n"
        "  \"apiVersion\": 1,\n"
        "  \"permissions\": [\"exportStyles\", \"themes\"],\n"
        "  \"contributes\": {\n"
        "    \"exportStyles\": [\"styles/export.css\"],\n"
        "    \"themes\": [\n"
        "      {\n"
        "        \"id\": \"integ-light\",\n"
        "        \"name\": \"集成·晨光\",\n"
        "        \"dark\": false,\n"
        "        \"background\": \"#F7F8FA\",\n"
        "        \"panel\": \"#FFFFFF\",\n"
        "        \"editorBg\": \"#FFFFFF\",\n"
        "        \"text\": \"#1F2328\",\n"
        "        \"muted\": \"#5F6B7A\",\n"
        "        \"accent\": \"#0F766E\",\n"
        "        \"border\": \"#D8DEE6\",\n"
        "        \"previewBg\": \"#FFFFFF\",\n"
        "        \"previewText\": \"#1F2328\",\n"
        "        \"codeBg\": \"#F3F4F6\",\n"
        "        \"codeText\": \"#0F766E\",\n"
        "        \"quoteBg\": \"#ECFDF5\",\n"
        "        \"quoteText\": \"#134E4A\",\n"
        "        \"selection\": \"#CCFBF1\"\n"
        "      },\n"
        "      {\n"
        "        \"id\": \"integ-dark\",\n"
        "        \"name\": \"集成·夜墨\",\n"
        "        \"dark\": true,\n"
        "        \"background\": \"#0F1419\",\n"
        "        \"panel\": \"#161D24\",\n"
        "        \"editorBg\": \"#111820\",\n"
        "        \"text\": \"#E6EDF3\",\n"
        "        \"muted\": \"#8B98A5\",\n"
        "        \"accent\": \"#5EEAD4\",\n"
        "        \"border\": \"#26323D\",\n"
        "        \"previewBg\": \"#111820\",\n"
        "        \"previewText\": \"#E6EDF3\",\n"
        "        \"codeBg\": \"#172029\",\n"
        "        \"codeText\": \"#5EEAD4\",\n"
        "        \"quoteBg\": \"#122322\",\n"
        "        \"quoteText\": \"#B7E4DC\",\n"
        "        \"selection\": \"#1F4A45\"\n"
        "      }\n"
        "    ]\n"
        "  }\n"
        "}\n");
    QVERIFY(writeTextFile(pluginDir_ + QStringLiteral("/plugin.json"), manifest));
    const QString exportCss = QStringLiteral(
        "@import url(\"https://evil.example/blocked.css\");\n"
        ".integ-export-marker { color: #0F766E; letter-spacing: 0.11em; }\n"
        "/* integration marker comment */\n"
        "p { margin-bottom: 9px; }\n");
    QVERIFY(writeTextFile(pluginDir_ + QStringLiteral("/styles/export.css"), exportCss));
}

void TestFinalIntegration::cleanupTestCase()
{
    if (!pluginDir_.isEmpty()) {
        QDir(pluginDir_).removeRecursively();
    }
    if (createdBuiltinDir_) {
        QDir(builtinPluginsDir_).rmdir(QStringLiteral("."));
    }
}

void TestFinalIntegration::newActionsMenusAndIcons()
{
    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    QAction* mindMap = window.findChild<QAction*>(QStringLiteral("ActionMindMap"));
    QAction* graph = window.findChild<QAction*>(QStringLiteral("ActionKnowledgeGraph"));
    QAction* sync = window.findChild<QAction*>(QStringLiteral("ActionSyncBackup"));
    QAction* site = window.findChild<QAction*>(QStringLiteral("ActionExportStaticSite"));
    QVERIFY(mindMap != nullptr);
    QVERIFY(graph != nullptr);
    QVERIFY(sync != nullptr);
    QVERIFY(site != nullptr);
    QCOMPARE(mindMap->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+M")));
    QCOMPARE(graph->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+G")));
    QVERIFY(mindMap->statusTip().contains(QStringLiteral("思维导图")));
    QVERIFY(site->statusTip().contains(QStringLiteral("静态")));

    QMenu* fileMenu = findTopMenu(window, QStringLiteral("文件"));
    QMenu* viewMenu = findTopMenu(window, QStringLiteral("视图"));
    QMenu* knowledgeMenu = findTopMenu(window, QStringLiteral("知识库"));
    QVERIFY(fileMenu != nullptr);
    QVERIFY(viewMenu != nullptr);
    QVERIFY(knowledgeMenu != nullptr);
    QVERIFY(fileMenu->actions().contains(sync));
    QVERIFY(viewMenu->actions().contains(mindMap));
    QVERIFY(knowledgeMenu->actions().contains(graph));
    QVERIFY(knowledgeMenu->actions().contains(site));

    QMenu* viewModeMenu = window.findChild<QMenu*>(QStringLiteral("ViewModeMenu"));
    QVERIFY(viewModeMenu != nullptr);
    QVERIFY(viewModeMenu->actions().contains(window.findChild<QAction*>(QStringLiteral("ActionViewModeSplit"))));
    QVERIFY(viewModeMenu->actions().contains(window.findChild<QAction*>(QStringLiteral("ActionViewModeSource"))));
    QVERIFY(viewModeMenu->actions().contains(window.findChild<QAction*>(QStringLiteral("ActionViewModeIr"))));
    QVERIFY(viewModeMenu->actions().contains(window.findChild<QAction*>(QStringLiteral("ActionViewModePreview"))));

    // 工具栏视图模式切换器初始无标签时禁用，打开文档后启用
    ViewModeSwitcher* switcher =
        window.findChild<ViewModeSwitcher*>(QStringLiteral("ViewModeSwitcher"));
    QVERIFY(switcher != nullptr);
    QVERIFY(!switcher->isEnabled());
    window.openFiles({QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md")});
    QCoreApplication::processEvents();
    QVERIFY(switcher->isEnabled());
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::Split);
    for (DocumentTab::ViewMode mode : {DocumentTab::ViewMode::Split, DocumentTab::ViewMode::SourceOnly,
                                       DocumentTab::ViewMode::Ir, DocumentTab::ViewMode::PreviewOnly}) {
        QVERIFY(switcher->button(mode) != nullptr);
    }

    // 图标接线
    QAction* history = findActionByText(&window, QStringLiteral("历史版本…"));
    QAction* appearance = window.findChild<QAction*>(QStringLiteral("ActionAppearanceSettings"));
    QAction* market = window.findChild<QAction*>(QStringLiteral("ActionTemplateMarket"));
    QAction* plugins = window.findChild<QAction*>(QStringLiteral("ActionPluginManager"));
    QVERIFY(history && !history->icon().isNull());
    QVERIFY(appearance && !appearance->icon().isNull());
    QVERIFY(market && !market->icon().isNull());
    QVERIFY(plugins && !plugins->icon().isNull());
    QTabWidget* sidebar = window.findChild<QTabWidget*>(QStringLiteral("SidebarTabs"));
    QVERIFY(sidebar != nullptr);
    QCOMPARE(sidebar->count(), 4);
    for (int i = 0; i < sidebar->count(); ++i) {
        QVERIFY2(!sidebar->tabIcon(i).isNull(), qPrintable(QString::number(i)));
    }

    // 快捷键一览与关于文案覆盖新能力
    QString shortcutsText;
    QTimer::singleShot(0, [&shortcutsText]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            shortcutsText = box->text();
            box->accept();
        }
    });
    QMetaObject::invokeMethod(&window, "showShortcuts", Qt::DirectConnection);
    QVERIFY(shortcutsText.contains(QStringLiteral("思维导图")));
    QVERIFY(shortcutsText.contains(QStringLiteral("Ctrl+Alt+M")));
    QVERIFY(shortcutsText.contains(QStringLiteral("知识图谱")));
    QVERIFY(shortcutsText.contains(QStringLiteral("同步与备份")));
    QVERIFY(shortcutsText.contains(QStringLiteral("导出静态站点")));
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
    QVERIFY(aboutText.contains(QStringLiteral("思维导图")));
    QVERIFY(aboutText.contains(QStringLiteral("知识图谱")));
    QVERIFY(aboutText.contains(QStringLiteral("插件主题")));
    QVERIFY(aboutText.contains(QStringLiteral("即时渲染")));
}

void TestFinalIntegration::mindMapIntegration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notePath = dir.filePath(QStringLiteral("集成导图笔记.md"));
    QString markdown = QStringLiteral("# 集成导图笔记\n\n");
    for (int i = 0; i < 12; ++i) {
        markdown += QStringLiteral("## 章节 %1\n\n").arg(i);
        for (int p = 0; p < 6; ++p) {
            markdown += QStringLiteral("这是第 %1 节第 %2 段正文，用于撑开导图跳转与预览滚动。\n\n")
                            .arg(i)
                            .arg(p);
        }
    }
    QVERIFY(writeTextFile(notePath, markdown));

    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(notePath);
    DocumentTab* tab = findTabByPath(window, notePath);
    QVERIFY(tab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("章节 11")), 4000);
    QAction* simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();

    QAction* mindMapAction = window.findChild<QAction*>(QStringLiteral("ActionMindMap"));
    QVERIFY(mindMapAction != nullptr);
    mindMapAction->trigger();
    QCoreApplication::processEvents();
    MindMapDialog* dialog = window.findChild<MindMapDialog*>();
    QVERIFY(dialog != nullptr);
    QVERIFY(dialog->isVisible());
    QVERIFY(!dialog->isModal());
    QCOMPARE(dialog->objectName(), QStringLiteral("MindMapDialog"));
    QCOMPARE(window.findChildren<MindMapDialog*>().size(), 1);
    mindMapAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(window.findChildren<MindMapDialog*>().size(), 1);
    QVERIFY(dialog->isVisible());

    QCOMPARE(dialog->documentTitle(), QStringLiteral("集成导图笔记"));
    MindMapView* view = dialog->view();
    QVERIFY(view != nullptr);
    QVERIFY(view->model().nodeCount() >= 13);
    QVERIFY(view->layout().nodes.size() > 0);

    // 文档变更防抖刷新
    const int nodesBefore = view->model().nodeCount();
    {
        QTextCursor cursor(tab->editor()->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(QStringLiteral("\n## 新增章节\n\n新增内容\n"));
    }
    QTRY_VERIFY_WITH_TIMEOUT(view->model().nodeCount() > nodesBefore, 3000);

    // 标题跳转：编辑器定位 + 预览滚动
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    const int targetLine = lines.indexOf(QStringLiteral("## 章节 9"));
    QVERIFY(targetLine > 0);
    QVERIFY(QMetaObject::invokeMethod(dialog, "headingActivated", Qt::DirectConnection,
                                      Q_ARG(int, targetLine)));
    QCoreApplication::processEvents();
    QCOMPARE(tab->editor()->textCursor().blockNumber(), targetLine);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->verticalScrollBar()->value() > 0, 3000);
    // openLineRequested 同样联动
    const int secondLine = lines.indexOf(QStringLiteral("## 章节 2"));
    QVERIFY(secondLine > 0);
    QVERIFY(QMetaObject::invokeMethod(dialog, "openLineRequested", Qt::DirectConnection,
                                      Q_ARG(int, secondLine)));
    QCoreApplication::processEvents();
    QCOMPARE(tab->editor()->textCursor().blockNumber(), secondLine);

    saveShot(*dialog, QStringLiteral("mindmap_light.png"));
    QAction* inkAction = findThemeAction(&window, QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(dialog->theme().id, QStringLiteral("ink"));
    QTest::qWait(40);
    saveShot(*dialog, QStringLiteral("mindmap_dark.png"));
    simpleAction->trigger();
    QCoreApplication::processEvents();

    // 关闭清理与重新打开
    dialog->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(window.findChild<MindMapDialog*>() == nullptr);
    mindMapAction->trigger();
    QCoreApplication::processEvents();
    MindMapDialog* reopened = window.findChild<MindMapDialog*>();
    QVERIFY(reopened != nullptr);
    QVERIFY(reopened->isVisible());
    QVERIFY(reopened->view()->model().nodeCount() > nodesBefore);
    reopened->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(window.findChild<MindMapDialog*>() == nullptr);

    // 无文档时安全提示
    MainWindow emptyWindow;
    QAction* emptyMindMap = emptyWindow.findChild<QAction*>(QStringLiteral("ActionMindMap"));
    QVERIFY(emptyMindMap != nullptr);
    emptyMindMap->trigger();
    QCoreApplication::processEvents();
    QVERIFY(emptyWindow.findChild<MindMapDialog*>() == nullptr);
    QVERIFY(emptyWindow.statusBar()->currentMessage().contains(QStringLiteral("没有")));
}

void TestFinalIntegration::knowledgeGraphSyncAndStaticSite()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString workspace = dir.filePath(QStringLiteral("ws"));
    QVERIFY(QDir().mkpath(workspace));
    const QString noteA = workspace + QStringLiteral("/笔记A.md");
    const QString noteB = workspace + QStringLiteral("/笔记B.md");
    const QString noteC = workspace + QStringLiteral("/笔记C.md");
    QVERIFY(writeTextFile(noteA, QStringLiteral("# 笔记 A\n\n链接到 [[笔记 B]]。\n")));
    QVERIFY(writeTextFile(noteB, QStringLiteral("# 笔记 B\n\n链接到 [[笔记 A]]。\n")));

    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFolder(workspace);
    window.openFile(noteA);
    QCoreApplication::processEvents();
    QAction* simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();

    // 静态站点导出（动作注入路径）
    const QString siteOut = dir.filePath(QStringLiteral("site-out"));
    window.setStaticSiteExportDirectoryOverride(siteOut);
    QAction* siteAction = window.findChild<QAction*>(QStringLiteral("ActionExportStaticSite"));
    QVERIFY(siteAction != nullptr);
    siteAction->trigger();
    QCoreApplication::processEvents();
    window.setStaticSiteExportDirectoryOverride(QString());
    QVERIFY2(QFileInfo::exists(siteOut + QStringLiteral("/index.html")), qPrintable(siteOut));
    QVERIFY(QDir(siteOut + QStringLiteral("/notes")).exists());
    QVERIFY(!QDir(siteOut + QStringLiteral("/notes"))
                 .entryList({QStringLiteral("*.html")}, QDir::Files)
                 .isEmpty());
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("静态站点已导出")));
    // 非空目录被拒绝
    QTemporaryDir nonEmpty;
    QVERIFY(nonEmpty.isValid());
    QVERIFY(writeTextFile(nonEmpty.filePath(QStringLiteral("occupied.txt")), QStringLiteral("x")));
    QString siteError;
    QVERIFY(!window.exportWorkspaceToStaticSite(nonEmpty.path(), &siteError));
    QVERIFY(!siteError.isEmpty());

    // 知识图谱对话框
    QAction* graphAction = window.findChild<QAction*>(QStringLiteral("ActionKnowledgeGraph"));
    QVERIFY(graphAction != nullptr);
    graphAction->trigger();
    QCoreApplication::processEvents();
    KnowledgeGraphDialog* graph = window.findChild<KnowledgeGraphDialog*>();
    QVERIFY(graph != nullptr);
    QVERIFY(graph->isVisible());
    QVERIFY(!graph->isModal());
    QCOMPARE(graph->objectName(), QStringLiteral("KnowledgeGraphDialog"));
    QCOMPARE(window.findChildren<KnowledgeGraphDialog*>().size(), 1);
    QVERIFY(graph->nodeCount() >= 2);
    graphAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(window.findChildren<KnowledgeGraphDialog*>().size(), 1);

    saveShot(*graph, QStringLiteral("knowledge_graph_light.png"));
    QAction* inkAction = findThemeAction(&window, QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(graph->theme().id, QStringLiteral("ink"));
    QTest::qWait(40);
    saveShot(*graph, QStringLiteral("knowledge_graph_dark.png"));
    simpleAction->trigger();
    QCoreApplication::processEvents();

    // 索引刷新后图谱自动刷新
    const int nodesBefore = graph->nodeCount();
    QVERIFY(writeTextFile(noteC, QStringLiteral("# 笔记 C\n\n链接到 [[笔记 A]]。\n")));
    window.openFile(noteC);
    QTRY_VERIFY_WITH_TIMEOUT(graph->nodeCount() > nodesBefore, 3000);

    // openFileRequested 接入 openFile
    QVERIFY(QMetaObject::invokeMethod(graph, "openFileRequested", Qt::DirectConnection,
                                      Q_ARG(QString, noteB)));
    QCoreApplication::processEvents();
    DocumentTab* openedB = findTabByPath(window, noteB);
    QVERIFY(openedB != nullptr);
    QTabWidget* tabs = findMainTabs(window);
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->currentWidget(), static_cast<QWidget*>(openedB));

    graph->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(window.findChild<KnowledgeGraphDialog*>() == nullptr);

    // 无工作区空态安全
    MainWindow emptyWindow;
    QAction* emptyGraphAction =
        emptyWindow.findChild<QAction*>(QStringLiteral("ActionKnowledgeGraph"));
    QVERIFY(emptyGraphAction != nullptr);
    emptyGraphAction->trigger();
    QCoreApplication::processEvents();
    KnowledgeGraphDialog* emptyGraph = emptyWindow.findChild<KnowledgeGraphDialog*>();
    QVERIFY(emptyGraph != nullptr);
    QCOMPARE(emptyGraph->nodeCount(), 0);
    emptyGraph->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(emptyWindow.findChild<KnowledgeGraphDialog*>() == nullptr);
    // 无工作区静态站点导出提示（无模态框阻塞）
    QAction* emptySiteAction =
        emptyWindow.findChild<QAction*>(QStringLiteral("ActionExportStaticSite"));
    QVERIFY(emptySiteAction != nullptr);
    emptySiteAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(emptyWindow.statusBar()->currentMessage().contains(QStringLiteral("请先打开")));

    // 同步与备份对话框
    QAction* syncAction = window.findChild<QAction*>(QStringLiteral("ActionSyncBackup"));
    QVERIFY(syncAction != nullptr);
    syncAction->trigger();
    QCoreApplication::processEvents();
    SyncManagerDialog* syncDialog = window.findChild<SyncManagerDialog*>();
    QVERIFY(syncDialog != nullptr);
    QVERIFY(syncDialog->isVisible());
    QCOMPARE(syncDialog->objectName(), QStringLiteral("SyncManagerDialog"));
    QCOMPARE(window.findChildren<SyncManagerDialog*>().size(), 1);
    QCOMPARE(syncDialog->workspacePath(), QDir(workspace).absolutePath());
    syncAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(window.findChildren<SyncManagerDialog*>().size(), 1);

    QTest::qWait(40);
    saveShot(*syncDialog, QStringLiteral("sync_dialog_light.png"));
    inkAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(syncDialog->theme().id, QStringLiteral("ink"));
    QTest::qWait(40);
    saveShot(*syncDialog, QStringLiteral("sync_dialog_dark.png"));
    simpleAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(syncDialog->theme().id, QStringLiteral("simple"));

    // 关闭时保存非敏感配置，密码不落盘
    const QString targetDir = dir.filePath(QStringLiteral("sync-target"));
    QVERIFY(QDir().mkpath(targetDir));
    auto* targetEdit = syncDialog->findChild<QLineEdit*>(QStringLiteral("SyncLocalTargetEdit"));
    auto* passwordEdit = syncDialog->findChild<QLineEdit*>(QStringLiteral("SyncWebdavPasswordEdit"));
    QVERIFY(targetEdit != nullptr);
    QVERIFY(passwordEdit != nullptr);
    targetEdit->setText(targetDir);
    passwordEdit->setText(QStringLiteral("SuperSecret123"));
    syncDialog->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(window.findChild<SyncManagerDialog*>() == nullptr);
    QSettings persisted(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    persisted.beginGroup(QStringLiteral("sync"));
    QCOMPARE(persisted.value(QStringLiteral("localDir")).toString(), QDir(workspace).absolutePath());
    QCOMPARE(persisted.value(QStringLiteral("localTargetDir")).toString(), targetDir);
    QVERIFY(!persisted.contains(QStringLiteral("webdavPassword")));
    persisted.endGroup();
    persisted.sync();
    const QString settingsPath = persisted.fileName();
    QVERIFY(!readTextFile(settingsPath).contains(QStringLiteral("SuperSecret123")));

    // 再次打开恢复配置并保持工作区路径
    syncAction->trigger();
    QCoreApplication::processEvents();
    syncDialog = window.findChild<SyncManagerDialog*>();
    QVERIFY(syncDialog != nullptr);
    QVERIFY(syncDialog->isVisible());
    QCOMPARE(syncDialog->workspacePath(), QDir(workspace).absolutePath());
    auto* restoredTarget = syncDialog->findChild<QLineEdit*>(QStringLiteral("SyncLocalTargetEdit"));
    QVERIFY(restoredTarget != nullptr);
    QCOMPARE(restoredTarget->text(), targetDir);
    syncDialog->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(window.findChild<SyncManagerDialog*>() == nullptr);

    // 无工作区同步对话框安全（清空已保存同步配置以模拟全新环境）
    {
        QSettings fresh(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
        fresh.remove(QStringLiteral("sync"));
        fresh.sync();
    }
    syncAction = emptyWindow.findChild<QAction*>(QStringLiteral("ActionSyncBackup"));
    QVERIFY(syncAction != nullptr);
    syncAction->trigger();
    QCoreApplication::processEvents();
    SyncManagerDialog* emptySync = emptyWindow.findChild<SyncManagerDialog*>();
    QVERIFY(emptySync != nullptr);
    QVERIFY(emptySync->workspacePath().isEmpty());
    emptySync->close();
    QCoreApplication::processEvents();
    QTRY_VERIFY(emptyWindow.findChild<SyncManagerDialog*>() == nullptr);
}

void TestFinalIntegration::templateAndSearchIntegration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notePath = dir.filePath(QStringLiteral("模板集成.md"));
    const QString original =
        QStringLiteral("# 模板标题\n\n第一段\n\n第二段\n");
    QVERIFY(writeTextFile(notePath, original));

    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(notePath);
    DocumentTab* tab = findTabByPath(window, notePath);
    QVERIFY(tab != nullptr);
    QCoreApplication::processEvents();
    QAction* simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();

    auto selectText = [tab](const QString& needle) {
        QPlainTextEdit* editor = tab->editor();
        const QString text = editor->toPlainText();
        const int pos = text.indexOf(needle);
        QTextCursor cursor = editor->textCursor();
        cursor.setPosition(pos);
        cursor.setPosition(pos + needle.size(), QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        return pos;
    };
    const int firstPos = selectText(QStringLiteral("第一段"));
    QVERIFY(firstPos >= 0);

    QAction* templatesAction = window.findChild<QAction*>(QStringLiteral("ActionTemplates"));
    QVERIFY(templatesAction != nullptr);
    templatesAction->trigger();
    QCoreApplication::processEvents();
    TemplateDialog* dialog = window.findChild<TemplateDialog*>();
    QVERIFY(dialog != nullptr);
    QVERIFY(dialog->isVisible());
    QCOMPARE(dialog->sourceTitle(), QStringLiteral("模板集成"));
    QCOMPARE(dialog->sourceContent(), original);
    QCOMPARE(dialog->editorSelection(), QStringLiteral("第一段"));
    auto* titleLabel = dialog->findChild<QLabel*>(QStringLiteral("TemplateTitleLabel"));
    auto* subtitleLabel = dialog->findChild<QLabel*>(QStringLiteral("TemplateSubtitleLabel"));
    QVERIFY(titleLabel != nullptr);
    QVERIFY(subtitleLabel != nullptr);
    QCOMPARE(titleLabel->text(), QStringLiteral("模板与片段"));
    QVERIFY(!subtitleLabel->text().isEmpty());
    QVERIFY(!dialog->isDarkTheme());
    QTest::qWait(40);
    saveShot(*dialog, QStringLiteral("template_dialog_light.png"));
    QAction* inkAction = findThemeAction(&window, QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(dialog->isDarkTheme());
    QTest::qWait(40);
    saveShot(*dialog, QStringLiteral("template_dialog_dark.png"));
    simpleAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!dialog->isDarkTheme());

    auto* list = dialog->findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* newButton = dialog->findChild<QPushButton*>(QStringLiteral("TemplateNewButton"));
    auto* saveButton = dialog->findChild<QPushButton*>(QStringLiteral("TemplateSaveButton"));
    auto* nameEdit = dialog->findChild<QLineEdit*>(QStringLiteral("TemplateNameEdit"));
    auto* categoryEdit = dialog->findChild<QLineEdit*>(QStringLiteral("TemplateCategoryEdit"));
    auto* contentEdit = dialog->findChild<QPlainTextEdit*>(QStringLiteral("TemplateContentEdit"));
    auto* insertButton = dialog->findChild<QPushButton*>(QStringLiteral("TemplateInsertButton"));
    auto* wrapButton =
        dialog->findChild<QPushButton*>(QStringLiteral("TemplateWrapSelectionButton"));
    auto* saveDocButton =
        dialog->findChild<QPushButton*>(QStringLiteral("TemplateSaveDocumentButton"));
    QVERIFY(list && newButton && saveButton && nameEdit && categoryEdit && contentEdit);
    QVERIFY(insertButton && wrapButton && saveDocButton);

    // 1) 插入 {{cursor}} 模板：精确定位光标且单次撤销
    newButton->click();
    nameEdit->setText(QStringLiteral("集成光标模板"));
    categoryEdit->setText(QStringLiteral("模板"));
    contentEdit->setPlainText(QStringLiteral("前缀{{cursor}}后缀"));
    saveButton->click();
    QCoreApplication::processEvents();
    const int cursorRow = findRowByText(list, QStringLiteral("集成光标模板"));
    QVERIFY(cursorRow >= 0);
    list->setCurrentRow(cursorRow);
    QCoreApplication::processEvents();

    QPlainTextEdit* editor = tab->editor();
    const int secondPos = original.indexOf(QStringLiteral("第二段"));
    QVERIFY(secondPos > 0);
    QTextCursor atSecond = editor->textCursor();
    atSecond.setPosition(secondPos);
    editor->setTextCursor(atSecond);
    insertButton->click();
    QCoreApplication::processEvents();
    const QString expectedInserted =
        original.left(secondPos) + QStringLiteral("前缀后缀") + original.mid(secondPos);
    QCOMPARE(editor->toPlainText(), expectedInserted);
    QCOMPARE(editor->toPlainText().count(QStringLiteral("前缀后缀")), 1);
    QCOMPARE(editor->textCursor().position(), secondPos + 2);
    editor->undo();
    QCOMPARE(editor->toPlainText(), original);
    tab->setTextFromDraft(original, 0);
    QCoreApplication::processEvents();

    // 2) 用模板包裹选区：替换选区并定位光标
    const int wrapStart = selectText(QStringLiteral("第一段"));
    QVERIFY(wrapStart >= 0);
    templatesAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(dialog->isVisible());
    QCOMPARE(dialog->editorSelection(), QStringLiteral("第一段"));
    newButton->click();
    nameEdit->setText(QStringLiteral("集成引用模板"));
    categoryEdit->setText(QStringLiteral("模板"));
    contentEdit->setPlainText(QStringLiteral("> {{selection}}"));
    saveButton->click();
    QCoreApplication::processEvents();
    const int wrapRow = findRowByText(list, QStringLiteral("集成引用模板"));
    QVERIFY(wrapRow >= 0);
    list->setCurrentRow(wrapRow);
    QCoreApplication::processEvents();
    wrapButton->click();
    QCoreApplication::processEvents();
    const QString wrapped = QStringLiteral("> 第一段");
    const QString expectedWrapped =
        original.left(wrapStart) + wrapped + original.mid(wrapStart + 3);
    QCOMPARE(editor->toPlainText(), expectedWrapped);
    QCOMPARE(editor->textCursor().position(), wrapStart + wrapped.size());
    editor->undo();
    QCOMPARE(editor->toPlainText(), original);
    tab->setTextFromDraft(original, 0);
    QCoreApplication::processEvents();

    // 3) 当前文档另存为模板
    templatesAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(dialog->isVisible());
    QCOMPARE(dialog->sourceContent(), original);
    saveDocButton->click();
    QCoreApplication::processEvents();
    QVERIFY(findRowByText(list, QStringLiteral("模板集成")) >= 0);
    auto* statusLabel = dialog->findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(statusLabel != nullptr);
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("info"));
    const QString templateFile = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
        + QStringLiteral("/templates.json");
    QVERIFY2(readTextFile(templateFile).contains(QStringLiteral("模板集成")),
             qPrintable(templateFile));
    dialog->close();
    QCoreApplication::processEvents();

    // 4) 搜索面板暗色主题同步
    SearchPanel* searchPanel = window.findChild<SearchPanel*>();
    QVERIFY(searchPanel != nullptr);
    QVERIFY(!searchPanel->isDarkTheme());
    inkAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(searchPanel->isDarkTheme());
    simpleAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!searchPanel->isDarkTheme());
}

void TestFinalIntegration::pluginThemesAndExportStyles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notePath = dir.filePath(QStringLiteral("插件导出.md"));
    QVERIFY(writeTextFile(notePath, QStringLiteral("# 插件导出\n\n正文段落内容。\n")));

    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(notePath);
    DocumentTab* tab = findTabByPath(window, notePath);
    QVERIFY(tab != nullptr);
    QAction* simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();

    PluginManager* manager = window.findChild<PluginManager*>();
    QVERIFY(manager != nullptr);
    QString err;
    if (manager->pluginThemes().isEmpty()) {
        QVERIFY2(manager->enablePlugin(QString::fromLatin1(kPluginId),
                                       TemplateImportConflictPolicy::Rename, &err),
                 qPrintable(err));
        QCoreApplication::processEvents();
    }
    QVERIFY(manager->pluginThemes().size() >= 2);

    QAction* pluginLight = findThemeAction(&window, QString::fromLatin1(kPluginLightId));
    QAction* pluginDark = findThemeAction(&window, QString::fromLatin1(kPluginDarkId));
    QVERIFY(pluginLight != nullptr);
    QVERIFY(pluginDark != nullptr);
    QVERIFY(pluginLight->isCheckable());
    QVERIFY(pluginLight->data().toString().startsWith(QStringLiteral("plugin:")));
    QMenu* pluginThemeMenu = window.findChild<QMenu*>(QStringLiteral("PluginThemeMenu"));
    QVERIFY(pluginThemeMenu != nullptr);
    QVERIFY(pluginThemeMenu->actions().size() >= 2);

    // 主题菜单（含插件主题子菜单）离屏截图
    QMenu* themeMenu = nullptr;
    for (QMenu* menu : window.findChildren<QMenu*>()) {
        if (menu->actions().contains(findThemeAction(&window, QStringLiteral("tokyo")))) {
            themeMenu = menu;
            break;
        }
    }
    QVERIFY(themeMenu != nullptr);
    themeMenu->popup(window.mapToGlobal(QPoint(40, 40)));
    QCoreApplication::processEvents();
    QTest::qWait(40);
    saveShot(*themeMenu, QStringLiteral("theme_menu_light.png"));
    pluginThemeMenu->popup(themeMenu->mapToGlobal(QPoint(themeMenu->width() - 20, 40)));
    QCoreApplication::processEvents();
    QTest::qWait(40);
    saveShot(*pluginThemeMenu, QStringLiteral("plugin_theme_menu.png"));
    pluginThemeMenu->hide();
    themeMenu->hide();
    QCoreApplication::processEvents();

    // 应用插件主题（亮/暗）
    pluginLight->trigger();
    QCoreApplication::processEvents();
    QVERIFY(pluginLight->isChecked());
    QCOMPARE(tab->theme().id, QString::fromLatin1(kPluginLightId));
    QVERIFY(!tab->theme().dark);
    QVERIFY(qApp->styleSheet().contains(QStringLiteral("#0F766E"), Qt::CaseInsensitive));
    pluginDark->trigger();
    QCoreApplication::processEvents();
    QVERIFY(pluginDark->isChecked());
    QVERIFY(!pluginLight->isChecked());
    QCOMPARE(tab->theme().id, QString::fromLatin1(kPluginDarkId));
    QVERIFY(tab->theme().dark);
    QVERIFY(qApp->styleSheet().contains(QStringLiteral("#5EEAD4"), Qt::CaseInsensitive));
    QTest::qWait(40);
    saveShot(window, QStringLiteral("main_window_plugin_dark.png"));

    // 禁用插件：菜单移除并回退内置暗色主题，设置立即写回
    QVERIFY2(manager->disablePlugin(QString::fromLatin1(kPluginId), &err), qPrintable(err));
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QVERIFY(findThemeAction(&window, QString::fromLatin1(kPluginDarkId)) == nullptr);
    QVERIFY(findThemeAction(&window, QString::fromLatin1(kPluginLightId)) == nullptr);
    QVERIFY(!tab->theme().id.startsWith(QStringLiteral("plugin:")));
    QCOMPARE(tab->theme().id, defaultDarkThemeId());
    QSettings persisted(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    persisted.beginGroup(QStringLiteral("ui"));
    QCOMPARE(persisted.value(QStringLiteral("themeId")).toString(), defaultDarkThemeId());
    persisted.endGroup();

    // 重新启用后菜单恢复
    QVERIFY2(manager->enablePlugin(QString::fromLatin1(kPluginId),
                                   TemplateImportConflictPolicy::Rename, &err),
             qPrintable(err));
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QVERIFY(findThemeAction(&window, QString::fromLatin1(kPluginLightId)) != nullptr);

    // 启动读到失效插件主题时回退内置浅色并写回设置
    {
        QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
        settings.beginGroup(QStringLiteral("ui"));
        settings.setValue(QStringLiteral("themeId"),
                          QStringLiteral("plugin:com.example.missing:ghost"));
        settings.endGroup();
        settings.sync();
        MainWindow staleWindow;
        QCoreApplication::processEvents();
        staleWindow.openFile(notePath);
        DocumentTab* staleTab = staleWindow.findChild<DocumentTab*>();
        QVERIFY(staleTab != nullptr);
        QCOMPARE(staleTab->theme().id, defaultLightThemeId());
        QSettings check(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
        check.beginGroup(QStringLiteral("ui"));
        QCOMPARE(check.value(QStringLiteral("themeId")).toString(), defaultLightThemeId());
        check.endGroup();
    }

    // 导出样式：HTML / EPUB 追加已清洗插件 CSS，PDF / DOCX 不追加
    simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();
    QAction* htmlAction = findActionByText(&window, QStringLiteral("导出为 HTML…"));
    QVERIFY(htmlAction != nullptr);
    const QString exportDir = dir.filePath(QStringLiteral("exports"));
    QVERIFY(QDir().mkpath(exportDir));
    const QString htmlPath = exportDir + QStringLiteral("/plugin.html");
    QVERIFY(runExportAction(htmlAction, exportDir, QStringLiteral("plugin.html")));
    QVERIFY2(QFileInfo::exists(htmlPath), qPrintable(htmlPath));
    const QString html = readTextFile(htmlPath);
    QVERIFY(html.contains(QStringLiteral("integ-export-marker")));
    QVERIFY(html.contains(QStringLiteral("0.11em")));
    QVERIFY(!html.contains(QStringLiteral("evil.example")));
    QVERIFY(!html.contains(QStringLiteral("@import")));

    // 禁用插件后 HTML 不再包含插件样式
    QVERIFY2(manager->disablePlugin(QString::fromLatin1(kPluginId), &err), qPrintable(err));
    QCoreApplication::processEvents();
    simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    if (simpleAction) {
        simpleAction->trigger();
        QCoreApplication::processEvents();
    }
    const QString htmlPath2 = exportDir + QStringLiteral("/noplugin.html");
    QVERIFY(runExportAction(htmlAction, exportDir, QStringLiteral("noplugin.html")));
    const QString html2 = readTextFile(htmlPath2);
    QVERIFY(!html2.contains(QStringLiteral("integ-export-marker")));
    QVERIFY(!html2.contains(QStringLiteral("evil.example")));
    QVERIFY2(manager->enablePlugin(QString::fromLatin1(kPluginId),
                                   TemplateImportConflictPolicy::Rename, &err),
             qPrintable(err));
    QCoreApplication::processEvents();

    QAction* epubAction = findActionByText(&window, QStringLiteral("导出为 EPUB…"));
    QVERIFY(epubAction != nullptr);
    const QString epubPath = exportDir + QStringLiteral("/plugin.epub");
    QVERIFY(runExportAction(epubAction, exportDir, QStringLiteral("plugin.epub")));
    QVERIFY2(QFileInfo::exists(epubPath), qPrintable(epubPath));
    const QByteArray epubBytes = readBytesFile(epubPath);
    QVERIFY(epubBytes.size() > 1000);
    QVERIFY2(manager->exportStylesCss().contains(QStringLiteral("integ-export-marker")),
             qPrintable(manager->exportStylesCss()));
    QVERIFY2(epubBytes.contains(QByteArrayLiteral("integ-export-marker")),
             qPrintable(QString::fromLatin1(epubBytes.left(400))));
    QVERIFY(epubBytes.contains(QByteArrayLiteral("0.11em")));
    QVERIFY(!epubBytes.contains(QByteArrayLiteral("evil.example")));

    const QString baseCss = QStringLiteral("BASE_CSS");
    const QString pluginCss = QStringLiteral(".integ { color: #0F766E; }");
    QCOMPARE(MainWindow::mergePluginExportCss(baseCss, pluginCss, QStringLiteral("pdf")), baseCss);
    QCOMPARE(MainWindow::mergePluginExportCss(baseCss, pluginCss, QStringLiteral("docx")), baseCss);
    QCOMPARE(MainWindow::mergePluginExportCss(baseCss, pluginCss, QStringLiteral("html")),
             baseCss + QLatin1Char('\n') + pluginCss);
    QCOMPARE(MainWindow::mergePluginExportCss(baseCss, pluginCss, QStringLiteral("EPUB")),
             baseCss + QLatin1Char('\n') + pluginCss);
    QCOMPARE(MainWindow::mergePluginExportCss(baseCss, QString(), QStringLiteral("html")), baseCss);
    QCOMPARE(MainWindow::mergePluginExportCss(QString(), pluginCss, QStringLiteral("epub")),
             pluginCss);
}

void TestFinalIntegration::viewModeIntegration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString noteA = dir.filePath(QStringLiteral("视图A.md"));
    const QString noteB = dir.filePath(QStringLiteral("视图B.md"));
    const QString contentA = QStringLiteral("# 视图 A\n\n用于切换视图模式的正文内容。\n");
    QVERIFY(writeTextFile(noteA, contentA));
    QVERIFY(writeTextFile(noteB, QStringLiteral("# 视图 B\n\n第二篇文档。\n")));

    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(noteA);
    DocumentTab* tabA = findTabByPath(window, noteA);
    QVERIFY(tabA != nullptr);
    QCoreApplication::processEvents();
    QAction* simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();

    ViewModeSwitcher* switcher =
        window.findChild<ViewModeSwitcher*>(QStringLiteral("ViewModeSwitcher"));
    QVERIFY(switcher != nullptr);
    QVERIFY(switcher->isEnabled());
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::Split);
    QToolButton* splitButton = switcher->button(DocumentTab::ViewMode::Split);
    QToolButton* sourceButton = switcher->button(DocumentTab::ViewMode::SourceOnly);
    QToolButton* irButton = switcher->button(DocumentTab::ViewMode::Ir);
    QToolButton* previewButton = switcher->button(DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(splitButton && sourceButton && irButton && previewButton);
    QCOMPARE(splitButton->objectName(), QStringLiteral("ViewModeSplitButton"));
    QCOMPARE(previewButton->objectName(), QStringLiteral("ViewModePreviewButton"));

    QAction* actSplit = window.findChild<QAction*>(QStringLiteral("ActionViewModeSplit"));
    QAction* actSource = window.findChild<QAction*>(QStringLiteral("ActionViewModeSource"));
    QAction* actIr = window.findChild<QAction*>(QStringLiteral("ActionViewModeIr"));
    QAction* actPreview = window.findChild<QAction*>(QStringLiteral("ActionViewModePreview"));
    QVERIFY(actSplit && actSource && actIr && actPreview);
    QVERIFY(actSplit->isChecked());
    QVERIFY(!actSource->isChecked());

    // 菜单动作：纯源码
    actSource->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(tabA->isSourceOnly());
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(actSource->isChecked());
    QVERIFY(!actSplit->isChecked());
    QVERIFY(!tabA->preview()->isVisibleTo(tabA));
    QVERIFY(tabA->editor()->isVisibleTo(tabA));

    // 切换器按钮：全预览
    previewButton->click();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(actPreview->isChecked());
    QAction* oldPreviewOnly = findActionByText(&window, QStringLiteral("全预览模式"));
    QVERIFY(oldPreviewOnly != nullptr);
    QVERIFY(oldPreviewOnly->isChecked());
    QVERIFY(!tabA->editor()->isVisibleTo(tabA));

    // 切换器按钮：即时渲染
    irButton->click();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::Ir);
    QVERIFY(tabA->isIrModeEnabled());
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::Ir);
    QVERIFY(actIr->isChecked());
    QAction* oldIrAction = window.findChild<QAction*>(QStringLiteral("ActionIrMode"));
    QVERIFY(oldIrAction != nullptr);
    QVERIFY(oldIrAction->isChecked());

    // 旧 ActionIrMode 退出即时渲染：恢复进入 IR 前的全预览状态，并同步新菜单/切换器
    oldIrAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!tabA->isIrModeEnabled());
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(actPreview->isChecked());
    QVERIFY(oldPreviewOnly->isChecked());

    // 旧“全预览模式”动作与新选项互相同步（退出全预览恢复进入前底层预览隐藏状态 → 纯源码）
    oldPreviewOnly->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::SourceOnly);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(actSource->isChecked());
    oldPreviewOnly->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::PreviewOnly);
    QVERIFY(actPreview->isChecked());
    actSplit->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::Split);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::Split);
    QVERIFY(actSplit->isChecked());

    // 切标签同步
    actSource->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::SourceOnly);
    window.openFile(noteB);
    DocumentTab* tabB = findTabByPath(window, noteB);
    QVERIFY(tabB != nullptr);
    QCoreApplication::processEvents();
    actSplit->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabB->viewMode(), DocumentTab::ViewMode::Split);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::Split);
    QTabWidget* tabs = findMainTabs(window);
    QVERIFY(tabs != nullptr);
    tabs->setCurrentWidget(tabA);
    QCoreApplication::processEvents();
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(actSource->isChecked());
    tabs->setCurrentWidget(tabB);
    QCoreApplication::processEvents();
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::Split);
    QVERIFY(actSplit->isChecked());
    tabs->setCurrentWidget(tabA);
    QCoreApplication::processEvents();

    // 主题同步
    QAction* inkAction = findThemeAction(&window, QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(switcher->theme().id, QStringLiteral("ink"));
    simpleAction->trigger();
    QCoreApplication::processEvents();

    // IR 失败回滚：超长文档保持原模式，勾选回退
    tabs->setCurrentWidget(tabA);
    QCoreApplication::processEvents();
    actSource->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::SourceOnly);
    tabA->setTextFromDraft(QString(66000, QLatin1Char('x')), 0);
    QCoreApplication::processEvents();
    irButton->click();
    QCoreApplication::processEvents();
    QCOMPARE(tabA->viewMode(), DocumentTab::ViewMode::SourceOnly);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::SourceOnly);
    QVERIFY(actSource->isChecked());
    QVERIFY(!actIr->isChecked());
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("即时渲染")));
    tabA->setTextFromDraft(contentA, 0);
    QCoreApplication::processEvents();
}

void TestFinalIntegration::viewModeSwitchLargeDocumentCoalescing()
{
    MainWindow window;
    window.resize(1100, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString smallPath = tempDir.filePath(QStringLiteral("coalesce-init.md"));
    QVERIFY(writeTextFile(smallPath, QStringLiteral("# 初始化\n\n小文档内容。\n")));
    window.openFile(smallPath);
    DocumentTab* tab = findTabByPath(window, smallPath);
    QVERIFY(tab != nullptr);
    QString big;
    big.reserve(80 * 1024);
    for (int i = 0; i < 1600; ++i) {
        big += QStringLiteral("## 大文档标题 %1\n\n段落 %1：用于验证大文档视图模式快速切换只处理最后一次请求。\n\n").arg(i);
    }
    QVERIFY(big.size() > DocumentTab::kSyncPreviewMaxChars);
    tab->setUntitledText(big);
    QCoreApplication::processEvents();
    QCOMPARE(tab->viewMode(), DocumentTab::ViewMode::Split);

    ViewModeSwitcher* switcher = window.findChild<ViewModeSwitcher*>(QStringLiteral("ViewModeSwitcher"));
    QVERIFY(switcher != nullptr);
    QToolButton* sourceBtn = switcher->button(DocumentTab::ViewMode::SourceOnly);
    QToolButton* previewBtn = switcher->button(DocumentTab::ViewMode::PreviewOnly);
    QToolButton* splitBtn = switcher->button(DocumentTab::ViewMode::Split);
    QVERIFY(sourceBtn && previewBtn && splitBtn);

    QSignalSpy modeSpy(tab, &DocumentTab::viewModeChanged);

    // 连续快速点击：真实 DocumentTab 保持原模式，直到去抖结束只应用最后一次（预览）
    for (int i = 0; i < 3; ++i) {
        sourceBtn->click();
        QCoreApplication::processEvents();
        previewBtn->click();
        QCoreApplication::processEvents();
    }
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(tab->viewMode(), DocumentTab::ViewMode::Split);
    QCOMPARE(modeSpy.count(), 0);

    QTRY_COMPARE_WITH_TIMEOUT(tab->viewMode(), DocumentTab::ViewMode::PreviewOnly, 3000);
    QVERIFY(tab->isPreviewOnly());
    QCOMPARE(modeSpy.count(), 1);
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::PreviewOnly);

    // 快速点走又点回当前真实模式：取消待处理请求，不产生多余切换与重渲染
    const int spyBefore = modeSpy.count();
    sourceBtn->click();
    QCoreApplication::processEvents();
    previewBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(switcher->mode(), DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(tab->viewMode(), DocumentTab::ViewMode::PreviewOnly);
    QTest::qWait(400);
    QCoreApplication::processEvents();
    QCOMPARE(tab->viewMode(), DocumentTab::ViewMode::PreviewOnly);
    QCOMPARE(modeSpy.count(), spyBefore);
}

void TestFinalIntegration::visualScreenshots()
{
    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFiles({QStringLiteral(QINGMO_SOURCE_DIR "/examples/welcome.md")});
    QCoreApplication::processEvents();
    QAction* simpleAction = findThemeAction(&window, QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();
    QTest::qWait(80);
    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(tab->preview()->toPlainText().contains(QStringLiteral("青墨")), 3000);
    QTest::qWait(60);
    saveShot(window, QStringLiteral("main_window_light.png"));

    auto grabMenu = [&window](const QString& title, const QString& fileName, int x) {
        QMenu* menu = findTopMenu(window, title);
        if (!menu) {
            return;
        }
        menu->popup(window.mapToGlobal(QPoint(x, 52)));
        QCoreApplication::processEvents();
        QTest::qWait(40);
        saveShot(*menu, fileName);
        menu->hide();
        QCoreApplication::processEvents();
    };
    grabMenu(QStringLiteral("文件"), QStringLiteral("file_menu_light.png"), 24);
    grabMenu(QStringLiteral("视图"), QStringLiteral("view_menu_light.png"), 110);
    grabMenu(QStringLiteral("知识库"), QStringLiteral("knowledge_menu_light.png"), 240);
    QMenu* viewModeMenu = window.findChild<QMenu*>(QStringLiteral("ViewModeMenu"));
    QVERIFY(viewModeMenu != nullptr);
    viewModeMenu->popup(window.mapToGlobal(QPoint(120, 130)));
    QCoreApplication::processEvents();
    QTest::qWait(40);
    saveShot(*viewModeMenu, QStringLiteral("view_mode_menu.png"));
    viewModeMenu->hide();
    QCoreApplication::processEvents();

    QAction* inkAction = findThemeAction(&window, QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();
    QTest::qWait(80);
    saveShot(window, QStringLiteral("main_window_dark.png"));
    QMenu* themeMenu = nullptr;
    for (QMenu* menu : window.findChildren<QMenu*>()) {
        if (menu->actions().contains(findThemeAction(&window, QStringLiteral("tokyo")))) {
            themeMenu = menu;
            break;
        }
    }
    QVERIFY(themeMenu != nullptr);
    themeMenu->popup(window.mapToGlobal(QPoint(780, 52)));
    QCoreApplication::processEvents();
    QTest::qWait(40);
    saveShot(*themeMenu, QStringLiteral("theme_menu_dark.png"));
    themeMenu->hide();
    QCoreApplication::processEvents();
}

QTEST_MAIN(TestFinalIntegration)
#include "test_final_integration.moc"
