// QingMo - 界面模块单元测试（文件树面板 / 命令面板，offscreen）
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/appicons.h"
#include "ui/backlinkspanel.h"
#include "ui/commandpalette.h"
#include "ui/databaseviewdialog.h"
#include "ui/filetreepanel.h"
#include "ui/flashcarddialog.h"
#include "ui/mainwindow.h"
#include "ui/titlebar.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWindow>
#include <QtTest>

using namespace qingmo;

namespace {

bool writeTextFile(const QString& path, const QByteArray& content = QByteArray("# 测试\n"))
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(content) == content.size();
}

/** 发送双击事件；视图自身负责兜底处理无前置按下的双击事件。 */
void doubleClickWidget(QWidget* widget, const QPoint& pos)
{
    QTest::mouseDClick(widget, Qt::LeftButton, Qt::NoModifier, pos);
}

QModelIndex findRowByName(QAbstractItemModel* model, const QModelIndex& parent, const QString& name)
{
    if (!model) {
        return QModelIndex();
    }
    const int rows = model->rowCount(parent);
    for (int row = 0; row < rows; ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        if (index.data(Qt::DisplayRole).toString() == name) {
            return index;
        }
    }
    return QModelIndex();
}

QString expandedGroupKey(const QString& rootAbs)
{
    const QByteArray digest = QCryptographicHash::hash(rootAbs.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("fileTree/expanded/") + QString::fromLatin1(digest);
}

} // namespace

class TestUiWidgets : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void fileTreeFilterSortAndActivate();
    void fileTreeExpandedStatePersists();
    void commandPaletteFilterAndTrigger();
    void commandPaletteKeyboardNavigation();
    void commandPaletteDoubleClick();
    void themeCatalogComplete();
    void appIconCacheIncludesAlpha();
    void themeContrastMeetsWcag();
    void databasePlaceholderReadableInThemes();
    void flashcardLongTextScrolls();
    void backlinksLongContextWraps();
    void themeFocusStylesPresent();
    void tabCloseButtonThemedAndClosable();
    void titleBarSystemMoveFallbackAndDoubleClick();
    void themeMenuCheckmarkVisible();
};

void TestUiWidgets::initTestCase()
{
    // 启用测试模式，把 QSettings 重定向到测试目录，避免污染真实用户配置
    QStandardPaths::setTestModeEnabled(true);
}

void TestUiWidgets::fileTreeFilterSortAndActivate()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("file10.md"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("file2.md"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("a.MD"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("note.txt"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("skip.cpp"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral(".hidden.md"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("sub/x.md"))));

    FileTreePanel panel;
    panel.resize(320, 480);
    panel.show();
    panel.setRootPath(dir.path());
    QCOMPARE(panel.rootPath(), QDir::cleanPath(dir.path()));

    auto* tree = panel.findChild<QTreeView*>();
    QVERIFY(tree != nullptr);
    QVERIFY(tree->isHeaderHidden());
    QVERIFY(tree->isColumnHidden(1));
    QVERIFY(tree->isColumnHidden(2));
    QVERIFY(tree->isColumnHidden(3));
    QVERIFY(tree->uniformRowHeights());
    QVERIFY(!tree->isAnimated());
    QCOMPARE(tree->indentation(), 14);

    QTRY_VERIFY_WITH_TIMEOUT(tree->rootIndex().isValid() && tree->model()->rowCount(tree->rootIndex()) == 5, 5000);
    const QModelIndex rootIndex = tree->rootIndex();

    QStringList names;
    for (int row = 0; row < tree->model()->rowCount(rootIndex); ++row) {
        names.append(tree->model()->index(row, 0, rootIndex).data(Qt::DisplayRole).toString());
    }
    QCOMPARE(names, QStringList({QStringLiteral("sub"),
                                 QStringLiteral("a.MD"),
                                 QStringLiteral("file2.md"),
                                 QStringLiteral("file10.md"),
                                 QStringLiteral("note.txt")}));
    QVERIFY(!names.contains(QStringLiteral("skip.cpp")));
    QVERIFY(!names.contains(QStringLiteral(".hidden.md")));

    QSignalSpy spy(&panel, &FileTreePanel::fileActivated);
    const auto findFile = [tree]() {
        return findRowByName(tree->model(), tree->rootIndex(), QStringLiteral("file2.md"));
    };
    QVERIFY(findFile().isValid());
    tree->scrollTo(findFile());
    QTRY_VERIFY(!tree->visualRect(findFile()).isEmpty());
    doubleClickWidget(tree->viewport(), tree->visualRect(findFile()).center());
    QTRY_COMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), QDir(dir.path()).absoluteFilePath(QStringLiteral("file2.md")));

    // 双击目录只展开/折叠，不发出文件激活信号
    const auto findSub = [tree]() {
        return findRowByName(tree->model(), tree->rootIndex(), QStringLiteral("sub"));
    };
    QVERIFY(findSub().isValid());
    QTRY_VERIFY(!tree->visualRect(findSub()).isEmpty());
    QVERIFY(!tree->isExpanded(findSub()));
    doubleClickWidget(tree->viewport(), tree->visualRect(findSub()).center());
    QTRY_VERIFY(tree->isExpanded(findSub()));
    QCOMPARE(spy.count(), 1);
    doubleClickWidget(tree->viewport(), tree->visualRect(findSub()).center());
    QTRY_VERIFY(!tree->isExpanded(findSub()));
    QCOMPARE(spy.count(), 1);
}

void TestUiWidgets::fileTreeExpandedStatePersists()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("sub/x.md"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("sub/deep/y.md"))));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("other.md"))));

    const QString absRoot = QDir::cleanPath(QFileInfo(dir.path()).absoluteFilePath());
    const QString absSub = QDir::cleanPath(QFileInfo(dir.filePath(QStringLiteral("sub"))).absoluteFilePath());
    const QString absDeep = QDir::cleanPath(QFileInfo(dir.filePath(QStringLiteral("sub/deep"))).absoluteFilePath());

    {
        QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
        settings.remove(expandedGroupKey(absRoot));
        settings.sync();
    }

    FileTreePanel panel;
    panel.resize(320, 480);
    panel.show();
    panel.setRootPath(absRoot);
    auto* tree = panel.findChild<QTreeView*>();
    QVERIFY(tree != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(tree->rootIndex().isValid()
                                 && tree->model()->rowCount(tree->rootIndex()) == 2,
                             5000);

    const auto findSub = [tree]() {
        return findRowByName(tree->model(), tree->rootIndex(), QStringLiteral("sub"));
    };
    QModelIndex subIndex = findSub();
    QVERIFY(subIndex.isValid());
    tree->expand(subIndex);
    QTRY_VERIFY(tree->isExpanded(findSub()));
    QTRY_VERIFY(tree->model()->rowCount(findSub()) >= 1);
    const auto findDeep = [tree, &findSub]() {
        return findRowByName(tree->model(), findSub(), QStringLiteral("deep"));
    };
    QModelIndex deepIndex = findDeep();
    QVERIFY(deepIndex.isValid());
    tree->expand(deepIndex);
    QTRY_VERIFY(tree->isExpanded(findDeep()));

    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    const QStringList stored = settings.value(expandedGroupKey(absRoot) + QStringLiteral("/dirs")).toStringList();
    QVERIFY2(stored.contains(absSub), qPrintable(stored.join(QLatin1Char(','))));
    QVERIFY2(stored.contains(absDeep), qPrintable(stored.join(QLatin1Char(','))));
    QVERIFY(stored.size() <= 256);

    // 新建面板并设置同一根目录，应恢复已记住的展开层级
    FileTreePanel restored;
    restored.resize(320, 480);
    restored.show();
    restored.setRootPath(absRoot);
    auto* restoredTree = restored.findChild<QTreeView*>();
    QVERIFY(restoredTree != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(restoredTree->rootIndex().isValid()
                                 && restoredTree->model()->rowCount(restoredTree->rootIndex()) == 2,
                             5000);
    const auto findRestoredSub = [restoredTree]() {
        return findRowByName(restoredTree->model(), restoredTree->rootIndex(), QStringLiteral("sub"));
    };
    QVERIFY(findRestoredSub().isValid());
    QTRY_VERIFY_WITH_TIMEOUT(restoredTree->isExpanded(findRestoredSub()), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(restoredTree->model()->rowCount(findRestoredSub()) >= 1, 5000);
    const auto findRestoredDeep = [restoredTree, &findRestoredSub]() {
        return findRowByName(restoredTree->model(), findRestoredSub(), QStringLiteral("deep"));
    };
    QVERIFY(findRestoredDeep().isValid());
    QTRY_VERIFY_WITH_TIMEOUT(restoredTree->isExpanded(findRestoredDeep()), 5000);
}

void TestUiWidgets::commandPaletteFilterAndTrigger()
{
    QWidget parent;
    parent.resize(900, 640);
    parent.show();

    auto* openAction = new QAction(QStringLiteral("打开文件(&O)"), &parent);
    openAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+O")));
    auto* saveAction = new QAction(QStringLiteral("保存文件(&S)"), &parent);
    saveAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
    auto* exportAction = new QAction(QStringLiteral("Export PDF(&E)"), &parent);
    exportAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));

    CommandPalette palette(&parent);
    palette.setCommands({openAction, saveAction, exportAction});
    palette.popup();

    QVERIFY(palette.isVisible());
    auto* edit = palette.findChild<QLineEdit*>();
    auto* list = palette.findChild<QListWidget*>();
    QVERIFY(edit != nullptr);
    QVERIFY(list != nullptr);
    QCOMPARE(edit->placeholderText(), QStringLiteral("输入命令名称…"));
    QCOMPARE(list->count(), 3);
    QCOMPARE(list->currentRow(), 0);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("打开文件")));
    QVERIFY(!list->item(0)->text().contains(QLatin1Char('&')));
    QVERIFY(list->item(0)->text().contains(
        openAction->shortcut().toString(QKeySequence::NativeText)));

    edit->setText(QStringLiteral("保存"));
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->currentRow(), 0);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("保存文件")));
    QVERIFY(!list->item(0)->text().contains(QLatin1Char('&')));

    // 不区分大小写过滤
    edit->setText(QStringLiteral("pdf"));
    QCOMPARE(list->count(), 1);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("Export PDF")));

    edit->setText(QStringLiteral("保存"));
    QCOMPARE(list->count(), 1);

    int triggeredCount = 0;
    QAction* triggeredAction = nullptr;
    connect(&palette, &CommandPalette::commandTriggered, this,
            [&triggeredCount, &triggeredAction](QAction* action) {
                ++triggeredCount;
                triggeredAction = action;
            });

    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_COMPARE(triggeredCount, 1);
    QCOMPARE(triggeredAction, saveAction);
    QVERIFY(!palette.isVisible());

    // 隐藏后再次收到回车事件不应重复触发命令
    QTest::keyClick(edit, Qt::Key_Return);
    QTest::qWait(50);
    QCOMPARE(triggeredCount, 1);

    // 再次打开应清空输入、默认选中第一项；Esc 隐藏且不重复触发
    palette.popup();
    QVERIFY(palette.isVisible());
    QVERIFY(edit->text().isEmpty());
    QCOMPARE(list->count(), 3);
    QCOMPARE(list->currentRow(), 0);
    QTest::keyClick(edit, Qt::Key_Escape);
    QTRY_VERIFY(!palette.isVisible());
    QCOMPARE(triggeredCount, 1);
}

void TestUiWidgets::commandPaletteKeyboardNavigation()
{
    auto* firstAction = new QAction(QStringLiteral("第一条命令"), this);
    auto* secondAction = new QAction(QStringLiteral("第二条命令"), this);
    auto* thirdAction = new QAction(QStringLiteral("第三条命令"), this);

    CommandPalette palette;
    palette.setCommands({firstAction, secondAction, thirdAction});
    palette.popup();

    auto* edit = palette.findChild<QLineEdit*>();
    auto* list = palette.findChild<QListWidget*>();
    QVERIFY(edit != nullptr);
    QVERIFY(list != nullptr);
    QCOMPARE(list->currentRow(), 0);

    QTest::keyClick(edit, Qt::Key_Down);
    QCOMPARE(list->currentRow(), 1);
    QTest::keyClick(edit, Qt::Key_Down);
    QCOMPARE(list->currentRow(), 2);
    QTest::keyClick(edit, Qt::Key_Down);
    QCOMPARE(list->currentRow(), 2);
    QTest::keyClick(edit, Qt::Key_Up);
    QCOMPARE(list->currentRow(), 1);

    QAction* triggeredAction = nullptr;
    connect(&palette, &CommandPalette::commandTriggered, this,
            [&triggeredAction](QAction* action) { triggeredAction = action; });
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY(!palette.isVisible());
    QCOMPARE(triggeredAction, secondAction);

    delete firstAction;
    delete secondAction;
    delete thirdAction;
}

void TestUiWidgets::commandPaletteDoubleClick()
{
    auto* actionA = new QAction(QStringLiteral("Alpha"), this);
    auto* actionB = new QAction(QStringLiteral("Beta"), this);
    actionB->setEnabled(false);
    auto* actionEmpty = new QAction(QString(), this);
    auto* actionHidden = new QAction(QStringLiteral("Hidden"), this);
    actionHidden->setVisible(false);

    CommandPalette palette;
    palette.setCommands({actionA, actionB, actionEmpty, actionHidden, nullptr});
    palette.popup();

    auto* list = palette.findChild<QListWidget*>();
    QVERIFY(list != nullptr);
    // 不可用、空文本与不可见的动作被忽略
    QCOMPARE(list->count(), 1);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("Alpha")));

    int triggeredCount = 0;
    QAction* triggeredAction = nullptr;
    connect(&palette, &CommandPalette::commandTriggered, this,
            [&triggeredCount, &triggeredAction](QAction* action) {
                ++triggeredCount;
                triggeredAction = action;
            });
    QTest::qWait(50);
    const QRect rect = list->visualRect(list->model()->index(0, 0));
    QVERIFY(!rect.isEmpty());
    doubleClickWidget(list->viewport(), rect.center());
    QTRY_VERIFY(!palette.isVisible());
    QTRY_COMPARE(triggeredCount, 1);
    QCOMPARE(triggeredAction, actionA);

    // 隐藏后重复双击不应重复触发
    doubleClickWidget(list->viewport(), rect.center());
    QTest::qWait(50);
    QCOMPARE(triggeredCount, 1);

    delete actionA;
    delete actionB;
    delete actionEmpty;
    delete actionHidden;
}

void TestUiWidgets::themeCatalogComplete()
{
    const QList<ThemeInfo> infos = availableThemes();
    QCOMPARE(infos.size(), 23);
    QSet<QString> ids;
    int lightCount = 0;
    int darkCount = 0;
    for (const ThemeInfo& info : infos) {
        QVERIFY(!info.id.isEmpty());
        QVERIFY(!info.name.isEmpty());
        const QString legacyName = QStringLiteral("typo") + QStringLiteral("ra");
        QVERIFY(!info.name.contains(legacyName, Qt::CaseInsensitive));
        QVERIFY(!info.description.contains(legacyName, Qt::CaseInsensitive));
        QVERIFY(!info.id.contains(legacyName, Qt::CaseInsensitive));
        QVERIFY(!ids.contains(info.id));
        ids.insert(info.id);
        const Theme t = makeThemeById(info.id);
        QCOMPARE(t.id, info.id);
        QCOMPARE(t.dark, info.dark);
        if (info.dark) {
            ++darkCount;
        } else {
            ++lightCount;
        }
        const QString qss = t.appStyleSheet();
        const QString css = t.previewCss(11);
        QVERIFY(!qss.isEmpty());
        QVERIFY(!css.isEmpty());
        // 占位符应全部替换，不能残留 %key%
        QVERIFY(!qss.contains(QStringLiteral("%accent%")));
        QVERIFY(!css.contains(QStringLiteral("%accent%")));
        QVERIFY(!css.contains(QStringLiteral("%h1align%")));
        QVERIFY(qss.contains(t.accent.name(QColor::HexRgb), Qt::CaseInsensitive));
    }
    QCOMPARE(lightCount, 12);
    QCOMPARE(darkCount, 11);
    QCOMPARE(makeThemeById(QStringLiteral("not-exists")).id, defaultLightThemeId());
    QCOMPARE(makeThemeById(defaultDarkThemeId()).dark, true);
}

void TestUiWidgets::appIconCacheIncludesAlpha()
{
    const QColor opaque(200, 40, 40, 255);
    const QColor translucent(200, 40, 40, 96);
    const QIcon opaqueIcon = makeAppIcon(AppIcon::Close, opaque);
    const QIcon translucentIcon = makeAppIcon(AppIcon::Close, translucent);
    const QIcon opaqueAgain = makeAppIcon(AppIcon::Close, opaque);
    const QIcon translucentAgain = makeAppIcon(AppIcon::Close, translucent);
    // 同 RGB 不同 alpha 必须生成不同缓存项，不能串用
    QVERIFY(opaqueIcon.cacheKey() != translucentIcon.cacheKey());
    // 相同颜色重复调用应命中同一缓存项
    QCOMPARE(opaqueAgain.cacheKey(), opaqueIcon.cacheKey());
    QCOMPARE(translucentAgain.cacheKey(), translucentIcon.cacheKey());
    // 实际渲染像素的 alpha 也应不同
    const QImage opaqueImage = opaqueIcon.pixmap(32, 32).toImage();
    const QImage translucentImage = translucentIcon.pixmap(32, 32).toImage();
    int opaqueMaxAlpha = 0;
    int translucentMaxAlpha = 0;
    for (int y = 0; y < opaqueImage.height(); ++y) {
        for (int x = 0; x < opaqueImage.width(); ++x) {
            opaqueMaxAlpha = qMax(opaqueMaxAlpha, opaqueImage.pixelColor(x, y).alpha());
            translucentMaxAlpha = qMax(translucentMaxAlpha, translucentImage.pixelColor(x, y).alpha());
        }
    }
    QVERIFY2(opaqueMaxAlpha >= 220, qPrintable(QString::number(opaqueMaxAlpha)));
    QVERIFY2(translucentMaxAlpha > 0 && translucentMaxAlpha < 160,
             qPrintable(QString::number(translucentMaxAlpha)));
    // 纯 RGB 与 HSV 色彩空间描述同一颜色时应规范化到同一缓存键
    const QColor red(255, 0, 0, 128);
    const QColor redViaHsv = red.toHsv();
    QCOMPARE(redViaHsv.spec(), QColor::Hsv);
    QCOMPARE(redViaHsv.toRgb().rgba(), red.toRgb().rgba());
    const QIcon rgbIcon = makeAppIcon(AppIcon::Close, red);
    const QIcon hsvIcon = makeAppIcon(AppIcon::Close, redViaHsv);
    QCOMPARE(hsvIcon.cacheKey(), rgbIcon.cacheKey());
}

void TestUiWidgets::themeContrastMeetsWcag()
{
    auto verifyContrast = [](const QString& label, const QColor& foreground, const QColor& background,
                             qreal minimum) {
        const qreal ratio = contrastRatio(foreground, background);
        QVERIFY2(ratio + 1e-9 >= minimum,
                 qPrintable(QStringLiteral("%1: %2 on %3 = %4 < %5")
                                .arg(label, foreground.name(), background.name())
                                .arg(ratio, 0, 'f', 2)
                                .arg(minimum)));
    };
    auto blendOver = [](const QColor& foreground, const QColor& background, int alpha) {
        const qreal a = alpha / 255.0;
        return QColor(qRound(foreground.red() * a + background.red() * (1.0 - a)),
                      qRound(foreground.green() * a + background.green() * (1.0 - a)),
                      qRound(foreground.blue() * a + background.blue() * (1.0 - a)));
    };

    for (const ThemeInfo& info : availableThemes()) {
        const Theme t = makeThemeById(info.id);
        const QList<QPair<QString, QColor>> backgrounds = {
            {QStringLiteral("windowBg"), t.windowBg},
            {QStringLiteral("panelBg"), t.panelBg},
            {QStringLiteral("sidebarBg"), t.sidebarBg},
            {QStringLiteral("editorBg"), t.editorBg},
            {QStringLiteral("previewBg"), t.previewBg},
        };
        for (const auto& bg : backgrounds) {
            const QString prefix = info.id + QLatin1Char('/') + bg.first;
            verifyContrast(prefix + QStringLiteral("/text"), t.text, bg.second, 4.5);
            verifyContrast(prefix + QStringLiteral("/muted"), t.muted, bg.second, 4.5);
            verifyContrast(prefix + QStringLiteral("/accent"), t.accent, bg.second, 4.5);
            // 选中态使用 rgba(accent, 38) 叠加在主题背景上，文字仍须达标
            const QColor accentSoft = blendOver(t.accent, bg.second, 38);
            verifyContrast(prefix + QStringLiteral("/accent-on-accentSoft"), t.accent, accentSoft, 4.5);
        }
        verifyContrast(info.id + QStringLiteral("/previewText"), t.previewText, t.previewBg, 4.5);
        verifyContrast(info.id + QStringLiteral("/previewMuted"), t.previewMuted, t.previewBg, 4.5);
        verifyContrast(info.id + QStringLiteral("/previewHeading"), t.previewHeading, t.previewBg, 4.5);
        verifyContrast(info.id + QStringLiteral("/editorText"), t.editorText, t.editorBg, 4.5);
        verifyContrast(info.id + QStringLiteral("/previewMuted-window"), t.previewMuted, t.windowBg, 4.5);
        const QColor accentText = contrastRatio(QColor(Qt::white), t.accent)
                >= contrastRatio(QColor(QStringLiteral("#1F2328")), t.accent)
            ? QColor(Qt::white)
            : QColor(QStringLiteral("#1F2328"));
        verifyContrast(info.id + QStringLiteral("/accentText"), accentText, t.accent, 4.5);
    }
}

void TestUiWidgets::databasePlaceholderReadableInThemes()
{
    for (const ThemeInfo& info : availableThemes()) {
        const Theme t = makeThemeById(info.id);
        DatabaseViewDialog dialog;
        dialog.setStyleSheet(t.appStyleSheet());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QCoreApplication::processEvents();
        auto* tree = dialog.findChild<QTreeWidget*>(QStringLiteral("DatabaseTree"));
        QVERIFY(tree != nullptr);
        QCOMPARE(tree->topLevelItemCount(), 1);
        QTreeWidgetItem* placeholder = tree->topLevelItem(0);
        QVERIFY(placeholder != nullptr);
        QVERIFY(placeholder->text(0).contains(QStringLiteral("暂无")));
        const QColor foreground = placeholder->foreground(0).color();
        QVERIFY2(foreground.alpha() == 255,
                 qPrintable(QStringLiteral("%1 placeholder alpha %2").arg(info.id).arg(foreground.alpha())));
        QColor paletteBg = tree->palette().color(QPalette::Base);
        if (!paletteBg.isValid()) {
            paletteBg = t.panelBg;
        }
        const qreal paletteRatio = contrastRatio(foreground, paletteBg);
        QVERIFY2(paletteRatio + 1e-9 >= 4.5,
                 qPrintable(QStringLiteral("%1 placeholder %2 on palette %3 = %4")
                                .arg(info.id, foreground.name(), paletteBg.name())
                                .arg(paletteRatio, 0, 'f', 2)));
        const qreal themeRatio = contrastRatio(foreground, t.panelBg);
        QVERIFY2(themeRatio + 1e-9 >= 4.5,
                 qPrintable(QStringLiteral("%1 placeholder %2 on panel %3 = %4")
                                .arg(info.id, foreground.name(), t.panelBg.name())
                                .arg(themeRatio, 0, 'f', 2)));
        dialog.close();
    }
}

void TestUiWidgets::flashcardLongTextScrolls()
{
    FlashcardItem item;
    item.id = QStringLiteral("long-card");
    item.line = 0;
    QStringList questionLines;
    QStringList answerLines;
    for (int i = 0; i < 24; ++i) {
        questionLines << QStringLiteral("问题第 %1 行：这是一段很长的闪卡问题文本，用于验证自动换行与滚动阅读不会裁切内容。").arg(i + 1);
        answerLines << QStringLiteral("答案第 %1 行：这是一段很长的闪卡答案文本，包含详细解释、示例与补充说明，确保可以完整滚动查看。").arg(i + 1);
    }
    item.question = questionLines.join(QLatin1Char('\n'));
    item.answer = answerLines.join(QLatin1Char('\n'));

    FlashcardDialog dialog({item}, nullptr);
    QCOMPARE(dialog.width(), 620);
    QCOMPARE(dialog.height(), 460);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("FlashcardCardScroll"));
    auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
    auto* answer = dialog.findChild<QLabel*>(QStringLiteral("FlashcardAnswerLabel"));
    auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
    QVERIFY(scroll != nullptr);
    QVERIFY(question != nullptr);
    QVERIFY(answer != nullptr);
    QVERIFY(showAnswer != nullptr);
    QVERIFY(scroll->widgetResizable());
    QCOMPARE(scroll->horizontalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QVERIFY(question->wordWrap());
    QCOMPARE(question->text(), item.question);
    QCOMPARE(answer->text(), item.answer);

    QTRY_VERIFY_WITH_TIMEOUT(scroll->verticalScrollBar()->maximum() > 0, 2000);
    QCOMPARE(scroll->widget(), static_cast<QWidget*>(question->parentWidget()));
    QVERIFY(scroll->widget()->height() > scroll->viewport()->height());
    QVERIFY2(question->height() > 200,
             qPrintable(QStringLiteral("long question height=%1").arg(question->height())));
    QVERIFY(question->height() + 8 >= question->heightForWidth(question->width()));

    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QVERIFY(answer->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(scroll->verticalScrollBar()->maximum() > 0, 2000);
    QVERIFY2(answer->height() > 200,
             qPrintable(QStringLiteral("long answer height=%1").arg(answer->height())));
    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    QCoreApplication::processEvents();
    QVERIFY(scroll->widget()->rect().contains(answer->geometry().bottomLeft()));
    QVERIFY(scroll->widget()->rect().contains(answer->geometry().bottomRight()));
}

void TestUiWidgets::backlinksLongContextWraps()
{
    WorkspaceSnapshot snapshot;
    snapshot.root = QStringLiteral("/tmp/kb-long-context-test");
    const QString current = snapshot.root + QStringLiteral("/notes/current.md");
    const QString source = snapshot.root + QStringLiteral("/notes/source.md");
    NoteMeta meta;
    meta.path = current;
    meta.title = QStringLiteral("当前笔记");
    meta.tags = QStringList{QStringLiteral("qt")};
    snapshot.notes.insert(current, meta);
    Backlink backlink;
    backlink.fromPath = source;
    backlink.line = 8;
    backlink.raw = QStringLiteral("[[当前笔记]]");
    backlink.context = QStringLiteral("这是一段很长的反向链接上下文，用于验证侧栏在窄宽度下自动换行并按文本高度自适应行高，不会把多行内容截断成单行或半行，确保用户可以完整阅读。参见 [[当前笔记]] 的详细说明、背景资料与补充备注。");
    snapshot.backlinks.insert(current, QVector<Backlink>{backlink});

    BacklinksPanel panel;
    panel.resize(300, 560);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.setSnapshot(&snapshot, current);
    QCoreApplication::processEvents();
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("BacklinksTree"));
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->topLevelItemCount(), 4);
    QTreeWidgetItem* branch = tree->topLevelItem(0);
    QVERIFY(branch != nullptr);
    QCOMPARE(branch->childCount(), 1);
    QTreeWidgetItem* item = branch->child(0);
    QVERIFY(item != nullptr);
    QVERIFY(item->text(0).contains(backlink.context));
    QVERIFY(item->toolTip(0).contains(backlink.context));
    tree->scrollToItem(item);
    QTest::qWait(30);
    const QRect wideRect = tree->visualItemRect(item);
    const int lineSpacing = tree->fontMetrics().lineSpacing();
    QVERIFY2(wideRect.height() >= lineSpacing * 4,
             qPrintable(QStringLiteral("row height=%1 lineSpacing=%2").arg(wideRect.height()).arg(lineSpacing)));
    QVERIFY(tree->wordWrap());
    QCOMPARE(tree->textElideMode(), Qt::ElideRight);

    // 窗口变窄后行高应随可用宽度重新计算（至少不减小）
    panel.resize(220, 560);
    QCoreApplication::processEvents();
    QTest::qWait(30);
    const QRect narrowRect = tree->visualItemRect(item);
    QVERIFY2(narrowRect.height() >= wideRect.height(),
             qPrintable(QStringLiteral("wide=%1 narrow=%2").arg(wideRect.height()).arg(narrowRect.height())));

    // 深色主题下分组/占位弱化文字也应为不透明高对比颜色
    const Theme ink = makeThemeById(QStringLiteral("ink"));
    panel.setStyleSheet(ink.appStyleSheet());
    panel.setSnapshot(nullptr, QString());
    QCoreApplication::processEvents();
    QCOMPARE(tree->topLevelItemCount(), 1);
    QTreeWidgetItem* placeholder = tree->topLevelItem(0);
    QVERIFY(placeholder != nullptr);
    const QColor placeholderColor = placeholder->foreground(0).color();
    QCOMPARE(placeholderColor.alpha(), 255);
    QVERIFY2(contrastRatio(placeholderColor, ink.sidebarBg) >= 4.5,
             qPrintable(QStringLiteral("placeholder %1 on sidebar %2 = %3")
                            .arg(placeholderColor.name(), ink.sidebarBg.name())
                            .arg(contrastRatio(placeholderColor, ink.sidebarBg), 0, 'f', 2)));
}

void TestUiWidgets::themeFocusStylesPresent()
{
    const QStringList requiredSelectors = {
        QStringLiteral("QPushButton:focus"),
        QStringLiteral("QPushButton:default:focus"),
        QStringLiteral("QLineEdit:focus"),
        QStringLiteral("QLineEdit#DatabaseSearch:focus"),
        QStringLiteral("QLineEdit#TemplateSearch:focus"),
        QStringLiteral("QComboBox:focus"),
        QStringLiteral("QComboBox#DatabaseTagFilter:focus"),
        QStringLiteral("QPlainTextEdit:focus"),
        QStringLiteral("QPlainTextEdit#TemplateContentEdit:focus"),
        QStringLiteral("QToolButton:focus"),
        QStringLiteral("QToolBar:focus"),
        QStringLiteral("QTreeView:focus"),
        QStringLiteral("QListView:focus"),
        QStringLiteral("QListWidget:focus"),
        QStringLiteral("QTreeWidget:focus"),
        QStringLiteral("QTreeWidget#BacklinksTree:focus"),
        QStringLiteral("QTreeWidget#DatabaseTree:focus"),
        QStringLiteral("QListWidget#TemplateList:focus"),
        QStringLiteral("QTabBar::tab:focus"),
        QStringLiteral("QTabWidget#SidebarTabs QTabBar::tab:focus"),
        QStringLiteral("QMenu::item:focus"),
        QStringLiteral("QMenu:focus"),
        QStringLiteral("QMenuBar::item:focus"),
        QStringLiteral("QCheckBox:focus"),
        QStringLiteral("QCheckBox::indicator:focus"),
        QStringLiteral("QScrollBar:focus"),
        QStringLiteral("QScrollArea:focus"),
        QStringLiteral("QPushButton#FlashcardShowAnswerButton:focus"),
        QStringLiteral("QPushButton#FlashcardAgainButton:focus"),
        QStringLiteral("QPushButton#TemplateInsertButton:focus"),
    };
    for (const QString& id : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme t = makeThemeById(id);
        const QString qss = t.appStyleSheet();
        for (const QString& selector : requiredSelectors) {
            QVERIFY2(qss.contains(selector), qPrintable(id + QStringLiteral(" missing ") + selector));
        }
        // 焦点环使用 accent，需对各级背景具备至少 3:1 的非文本对比度
        for (const QColor& bg : {t.windowBg, t.panelBg, t.sidebarBg, t.editorBg, t.previewBg}) {
            QVERIFY2(contrastRatio(t.accent, bg) >= 3.0,
                     qPrintable(id + QStringLiteral(" focus accent on ") + bg.name()));
        }
    }
}

void TestUiWidgets::tabCloseButtonThemedAndClosable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file1 = dir.filePath(QStringLiteral("first.md"));
    const QString file2 = dir.filePath(QStringLiteral("second.md"));
    QVERIFY(writeTextFile(file1));
    QVERIFY(writeTextFile(file2));

    MainWindow window;
    window.openFiles({file1, file2});
    window.resize(1000, 640);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto themeAction = [&window](const QString& id) -> QAction* {
        for (QAction* action : window.findChildren<QAction*>()) {
            if (action->isCheckable() && action->data().toString() == id) {
                return action;
            }
        }
        return nullptr;
    };
    QAction* inkAction = themeAction(QStringLiteral("ink"));
    QVERIFY(inkAction != nullptr);
    inkAction->trigger();
    QCoreApplication::processEvents();

    QTabWidget* tabs = nullptr;
    for (QTabWidget* candidate : window.findChildren<QTabWidget*>()) {
        if (candidate->tabsClosable()) {
            tabs = candidate;
            break;
        }
    }
    QVERIFY(tabs != nullptr);
    QTabBar* bar = tabs->tabBar();
    QVERIFY(bar != nullptr);
    QCOMPARE(bar->count(), 2);

    const Theme dark = makeThemeById(QStringLiteral("ink"));
    auto renderButton = [](QWidget* widget) {
        QImage image(widget->size(), QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        widget->render(&painter, QPoint(), QRegion(), QWidget::DrawChildren);
        painter.end();
        return image;
    };
    auto maxAlphaColor = [](const QImage& image, int* maxAlpha) -> QColor {
        int best = 0;
        QColor bestColor;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor color = image.pixelColor(x, y);
                if (color.alpha() > best) {
                    best = color.alpha();
                    bestColor = color;
                }
            }
        }
        if (maxAlpha) {
            *maxAlpha = best;
        }
        return bestColor;
    };

    for (int i = 0; i < bar->count(); ++i) {
        QWidget* button = bar->tabButton(i, QTabBar::RightSide);
        QVERIFY(button != nullptr);
        QCOMPARE(button->objectName(), QStringLiteral("TabCloseButton"));
        QCOMPARE(button->size(), QSize(18, 18));
        const QImage normalImage = renderButton(button);
        QCOMPARE(normalImage.size(), QSize(18, 18));
        int alpha = 0;
        const QColor iconColor = maxAlphaColor(normalImage, &alpha);
        QVERIFY2(alpha >= 180, qPrintable(QStringLiteral("normal icon alpha=%1").arg(alpha)));
        QVERIFY2(contrastRatio(iconColor, dark.editorBg) >= 4.5,
                 qPrintable(QStringLiteral("normal icon on editorBg ratio=%1")
                                .arg(contrastRatio(iconColor, dark.editorBg), 0, 'f', 2)));
        QVERIFY2(contrastRatio(iconColor, dark.windowBg) >= 4.5,
                 qPrintable(QStringLiteral("normal icon on windowBg ratio=%1")
                                .arg(contrastRatio(iconColor, dark.windowBg), 0, 'f', 2)));
    }

    // 悬停态：强调色圆角底 + 高对比图标
    QWidget* firstButton = bar->tabButton(0, QTabBar::RightSide);
    QVERIFY(firstButton != nullptr);
    QEvent enter(QEvent::Enter);
    QCoreApplication::sendEvent(firstButton, &enter);
    QCoreApplication::processEvents();
    const QImage hoverImage = renderButton(firstButton);
    const QColor hoverBackgroundPixel = hoverImage.pixelColor(4, 9);
    QVERIFY2(hoverBackgroundPixel.alpha() >= 200, qPrintable(QString::number(hoverBackgroundPixel.alpha())));
    QVERIFY2(contrastRatio(hoverBackgroundPixel, dark.editorBg) >= 3.0,
             qPrintable(QStringLiteral("hover bg on editorBg ratio=%1")
                            .arg(contrastRatio(hoverBackgroundPixel, dark.editorBg), 0, 'f', 2)));
    QVERIFY2(contrastRatio(hoverBackgroundPixel, dark.windowBg) >= 3.0,
             qPrintable(QStringLiteral("hover bg on windowBg ratio=%1")
                            .arg(contrastRatio(hoverBackgroundPixel, dark.windowBg), 0, 'f', 2)));
    const QColor hoverIconPixel = hoverImage.pixelColor(9, 9);
    QVERIFY2(contrastRatio(hoverIconPixel, dark.accent) >= 4.5,
             qPrintable(QStringLiteral("hover icon on accent ratio=%1")
                            .arg(contrastRatio(hoverIconPixel, dark.accent), 0, 'f', 2)));
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(firstButton, &leave);
    QCoreApplication::processEvents();

    // 点击关闭按钮仍触发关闭标签页
    QTest::mouseClick(firstButton, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(bar->count(), 1, 3000);

    // 切换浅色主题后按钮应重新着色且满足对比度
    QAction* simpleAction = themeAction(QStringLiteral("simple"));
    QVERIFY(simpleAction != nullptr);
    simpleAction->trigger();
    QCoreApplication::processEvents();
    QWidget* lightButton = bar->tabButton(0, QTabBar::RightSide);
    QVERIFY(lightButton != nullptr);
    const QImage lightImage = renderButton(lightButton);
    int lightAlpha = 0;
    const QColor lightIconColor = maxAlphaColor(lightImage, &lightAlpha);
    QVERIFY(lightAlpha >= 180);
    const Theme light = makeThemeById(QStringLiteral("simple"));
    QVERIFY2(contrastRatio(lightIconColor, light.editorBg) >= 4.5,
             qPrintable(QStringLiteral("light icon on editorBg ratio=%1")
                            .arg(contrastRatio(lightIconColor, light.editorBg), 0, 'f', 2)));
    QVERIFY2(contrastRatio(lightIconColor, light.windowBg) >= 4.5,
             qPrintable(QStringLiteral("light icon on windowBg ratio=%1")
                            .arg(contrastRatio(lightIconColor, light.windowBg), 0, 'f', 2)));
    window.close();
}

void TestUiWidgets::titleBarSystemMoveFallbackAndDoubleClick()
{
    QWidget window;
    window.setWindowFlags(Qt::FramelessWindowHint);
    window.resize(480, 320);
    auto* layout = new QVBoxLayout(&window);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* menu = new QMenuBar(&window);
    auto* titleBar = new TitleBar(menu, &window);
    layout->addWidget(titleBar);
    layout->addStretch(1);
    window.move(120, 120);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    QCOMPARE(TitleBar::tryStartSystemMove(nullptr), false);
    QWindow* handle = window.windowHandle();
    QVERIFY(handle != nullptr);
    // offscreen 平台不支持系统交互移动，应返回 false 并触发手工拖动回退
    QCOMPARE(TitleBar::tryStartSystemMove(handle), false);

    const QPoint before = window.pos();
    const QPoint startLocal(60, 20);
    const QPoint startGlobal = titleBar->mapToGlobal(startLocal);
    QMouseEvent press(QEvent::MouseButtonPress, startLocal, startGlobal,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(titleBar, &press);
    const QPoint delta(40, 30);
    QMouseEvent move(QEvent::MouseMove, startLocal + delta, startGlobal + delta,
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(titleBar, &move);
    QCoreApplication::processEvents();
    QCOMPARE(window.pos(), before + delta);
    QMouseEvent release(QEvent::MouseButtonRelease, startLocal + delta, startGlobal + delta,
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(titleBar, &release);

    // 双击最大化/还原行为不变
    QSignalSpy spy(titleBar, &TitleBar::maximizeRestoreRequested);
    QTest::mouseDClick(titleBar, Qt::LeftButton, Qt::NoModifier, QPoint(60, 20));
    QTRY_COMPARE(spy.count(), 1);
}

void TestUiWidgets::themeMenuCheckmarkVisible()
{
    MainWindow window;
    window.resize(900, 600);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QMenu* themeMenu = nullptr;
    for (QMenu* menu : window.findChildren<QMenu*>()) {
        for (QAction* action : menu->actions()) {
            if (action->data().toString() == QStringLiteral("tokyo")) {
                themeMenu = menu;
                break;
            }
        }
        if (themeMenu) {
            break;
        }
    }
    QVERIFY(themeMenu != nullptr);
    for (const QString& id : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        QAction* themeAction = nullptr;
        for (QAction* action : window.findChildren<QAction*>()) {
            if (action->isCheckable() && action->data().toString() == id) {
                themeAction = action;
                break;
            }
        }
        QVERIFY(themeAction != nullptr);
        themeAction->trigger();
        QCoreApplication::processEvents();
        themeMenu->popup(QPoint(120, 120));
        QTRY_VERIFY_WITH_TIMEOUT(themeMenu->isVisible(), 2000);
        QTest::qWait(60);
        const Theme theme = makeThemeById(id);
        const QImage image = themeMenu->grab().toImage();
        QVERIFY(!image.isNull());
        QAction* checkedAction = nullptr;
        for (QAction* action : themeMenu->actions()) {
            if (action->isCheckable() && action->isChecked()) {
                checkedAction = action;
                break;
            }
        }
        QVERIFY(checkedAction != nullptr);
        QCOMPARE(checkedAction->data().toString(), id);
        bool sawCheckPixelsOnChecked = false;
        int accentPixelsOnOther = 0;
        for (QAction* action : themeMenu->actions()) {
            if (!action || action->isSeparator() || !action->isCheckable()) {
                continue;
            }
            const QRect rect = themeMenu->actionGeometry(action);
            QVERIFY(rect.isValid());
            const int left = rect.right() - 27;
            const int right = rect.right() - 3;
            int accentPixels = 0;
            for (int y = rect.top(); y <= rect.bottom(); ++y) {
                for (int x = qMax(rect.left(), left); x <= qMin(rect.right(), right); ++x) {
                    if (!image.rect().contains(x, y)) {
                        continue;
                    }
                    const QColor pixel = image.pixelColor(x, y);
                    if (pixel.alpha() < 128) {
                        continue;
                    }
                    const int distance = qAbs(pixel.red() - theme.accent.red())
                        + qAbs(pixel.green() - theme.accent.green())
                        + qAbs(pixel.blue() - theme.accent.blue());
                    if (distance <= 80) {
                        ++accentPixels;
                    }
                }
            }
            if (action == checkedAction) {
                sawCheckPixelsOnChecked = accentPixels >= 6;
            } else {
                accentPixelsOnOther += accentPixels;
            }
        }
        QVERIFY2(sawCheckPixelsOnChecked,
                 qPrintable(id + QStringLiteral(" checked theme menu item should render accent check mark")));
        QCOMPARE(accentPixelsOnOther, 0);
        themeMenu->close();
        QCoreApplication::processEvents();
    }
}

QTEST_MAIN(TestUiWidgets)
#include "test_ui_widgets.moc"
