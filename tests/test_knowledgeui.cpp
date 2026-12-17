// QingMo - 知识库界面模块单元测试（侧栏链接面板 / 数据库视图 / 历史版本，offscreen）
#include "editor/codeeditor.h"
#include "knowledge/flashcardstore.h"
#include "knowledge/historystore.h"
#include "knowledge/templatestore.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/backlinkspanel.h"
#include "ui/databaseviewdialog.h"
#include "ui/documenttab.h"
#include "ui/flashcarddialog.h"
#include "ui/historydialog.h"
#include "ui/mainwindow.h"
#include "ui/searchpanel.h"
#include "ui/templatedialog.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPalette>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTime>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest>

using namespace qingmo;

namespace {

QString absPath(const QString& root, const QString& relative)
{
    return QDir::cleanPath(QDir(root).absoluteFilePath(relative));
}

WikiLink makeWikiLink(const QString& target,
                      const QString& heading,
                      const QString& raw,
                      int line,
                      const QString& alias = QString())
{
    WikiLink link;
    link.target = target;
    link.heading = heading;
    link.alias = alias;
    link.line = line;
    link.raw = raw;
    return link;
}

Backlink makeBacklink(const QString& fromPath,
                      int line,
                      const QString& context,
                      const QString& raw)
{
    Backlink backlink;
    backlink.fromPath = fromPath;
    backlink.line = line;
    backlink.context = context;
    backlink.raw = raw;
    return backlink;
}

NoteMeta makeNote(const QString& path,
                  const QString& title,
                  const QStringList& tags,
                  int wordCount,
                  qint64 modifiedMs,
                  const QMap<QString, QString>& frontMatter = QMap<QString, QString>())
{
    NoteMeta note;
    note.path = path;
    note.title = title;
    note.tags = tags;
    note.frontMatter = frontMatter;
    note.wordCount = wordCount;
    note.charCount = wordCount * 2;
    note.lineCount = 10;
    note.modifiedMs = modifiedMs;
    return note;
}

QTreeWidgetItem* findNoteRowByName(QTreeWidget* tree, const QString& title)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toString().isEmpty()) {
            continue;
        }
        if (item->text(0) == title) {
            return item;
        }
    }
    return nullptr;
}

QStringList topLevelTitles(QTreeWidget* tree)
{
    QStringList titles;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        titles.append(tree->topLevelItem(i)->text(0));
    }
    return titles;
}

/** 计算指定顶层条目某一列在 viewport 中的矩形，用于模拟鼠标点击。 */
QRect cellRect(QTreeWidget* tree, QTreeWidgetItem* item, int column)
{
    const int row = tree->indexOfTopLevelItem(item);
    if (row < 0) {
        return QRect();
    }
    return tree->visualRect(tree->model()->index(row, column, QModelIndex()));
}

struct BacklinksFixture {
    WorkspaceSnapshot snapshot;
    QString currentPath;
    QString source1;
    QString source2;
    QString targetPath;
};

/** 构造面板测试数据：2 条反链、2 条出链（其中 1 条未解析）、2 个标签。 */
BacklinksFixture makeBacklinksFixture()
{
    BacklinksFixture fixture;
    const QString root = QStringLiteral("/kb-links-test");
    fixture.currentPath = absPath(root, QStringLiteral("notes/current.md"));
    fixture.source1 = absPath(root, QStringLiteral("notes/source1.md"));
    fixture.source2 = absPath(root, QStringLiteral("notes/source2.md"));
    fixture.targetPath = absPath(root, QStringLiteral("notes/target-a.md"));
    fixture.snapshot.root = root;

    NoteMeta current = makeNote(fixture.currentPath,
                                QStringLiteral("当前笔记"),
                                QStringList{QStringLiteral("qt"), QStringLiteral("知识库")},
                                80,
                                1700000000000LL);
    current.links = {
        makeWikiLink(QStringLiteral("Target-A"),
                     QStringLiteral("概述"),
                     QStringLiteral("[[Target-A#概述]]"),
                     3,
                     QStringLiteral("概述")),
        makeWikiLink(QStringLiteral("MissingNote"),
                     QString(),
                     QStringLiteral("[[MissingNote]]"),
                     5)
    };

    NoteMeta target = makeNote(fixture.targetPath,
                               QStringLiteral("Target-A"),
                               QStringList{QStringLiteral("qt")},
                               30,
                               1700000001000LL);
    NoteMeta source1 = makeNote(fixture.source1, QStringLiteral("来源一"), QStringList(), 10, 1700000002000LL);
    NoteMeta source2 = makeNote(fixture.source2, QStringLiteral("来源二"), QStringList(), 12, 1700000003000LL);

    fixture.snapshot.notes.insert(fixture.currentPath, current);
    fixture.snapshot.notes.insert(fixture.targetPath, target);
    fixture.snapshot.notes.insert(fixture.source1, source1);
    fixture.snapshot.notes.insert(fixture.source2, source2);

    fixture.snapshot.backlinks.insert(
        fixture.currentPath,
        QVector<Backlink>{
            makeBacklink(fixture.source1, 0, QStringLiteral("参见 [[当前笔记]] 的说明"), QStringLiteral("[[当前笔记]]")),
            makeBacklink(fixture.source2, 7, QStringLiteral("另一处引用"), QStringLiteral("[[当前笔记|当前]]"))
        });

    return fixture;
}

struct DatabaseFixture {
    WorkspaceSnapshot snapshot;
    QString pathAlpha;
    QString pathBeta;
    QString pathGamma;
    qint64 alphaModified = 0;
    qint64 betaModified = 0;
    qint64 gammaModified = 0;
};

/** 构造数据库视图测试数据：3 篇不同标签 / 字数 / 自定义字段 / 反链数的笔记。 */
DatabaseFixture makeDatabaseFixture()
{
    DatabaseFixture fixture;
    const QString root = QStringLiteral("/kb-db-test");
    fixture.pathAlpha = absPath(root, QStringLiteral("alpha.md"));
    fixture.pathBeta = absPath(root, QStringLiteral("beta.md"));
    fixture.pathGamma = absPath(root, QStringLiteral("gamma.md"));
    fixture.snapshot.root = root;

    const qint64 baseMs = QDateTime(QDate(2026, 12, 16), QTime(10, 0)).toMSecsSinceEpoch();
    fixture.alphaModified = baseMs;
    fixture.betaModified = baseMs + 3600 * 1000;
    fixture.gammaModified = baseMs + 7200 * 1000;

    QMap<QString, QString> alphaFields;
    alphaFields.insert(QStringLiteral("title"), QStringLiteral("Alpha 笔记"));
    alphaFields.insert(QStringLiteral("tags"), QStringLiteral("qt, c++"));
    alphaFields.insert(QStringLiteral("status"), QStringLiteral("进行中"));
    alphaFields.insert(QStringLiteral("author"), QStringLiteral("Kai"));

    QMap<QString, QString> betaFields;
    betaFields.insert(QStringLiteral("title"), QStringLiteral("Beta 笔记"));
    betaFields.insert(QStringLiteral("status"), QStringLiteral("完成"));
    betaFields.insert(QStringLiteral("priority"), QStringLiteral("高"));

    QMap<QString, QString> gammaFields;
    gammaFields.insert(QStringLiteral("title"), QStringLiteral("Gamma 文档"));
    gammaFields.insert(QStringLiteral("priority"), QStringLiteral("低"));
    gammaFields.insert(QStringLiteral("extra"), QStringLiteral("x"));

    fixture.snapshot.notes.insert(
        fixture.pathAlpha,
        makeNote(fixture.pathAlpha,
                 QStringLiteral("Alpha 笔记"),
                 QStringList{QStringLiteral("qt"), QStringLiteral("c++")},
                 120,
                 fixture.alphaModified,
                 alphaFields));
    fixture.snapshot.notes.insert(
        fixture.pathBeta,
        makeNote(fixture.pathBeta,
                 QStringLiteral("Beta 笔记"),
                 QStringList{QStringLiteral("qt")},
                 42,
                 fixture.betaModified,
                 betaFields));
    fixture.snapshot.notes.insert(
        fixture.pathGamma,
        makeNote(fixture.pathGamma,
                 QStringLiteral("Gamma 文档"),
                 QStringList{QStringLiteral("知识库")},
                 7,
                 fixture.gammaModified,
                 gammaFields));

    fixture.snapshot.backlinks.insert(
        fixture.pathAlpha,
        QVector<Backlink>{
            makeBacklink(absPath(root, QStringLiteral("ref1.md")), 2, QStringLiteral("引用 Alpha"), QStringLiteral("[[Alpha 笔记]]")),
            makeBacklink(absPath(root, QStringLiteral("ref2.md")), 4, QStringLiteral("再次引用"), QStringLiteral("[[Alpha 笔记]]"))
        });
    fixture.snapshot.backlinks.insert(
        fixture.pathBeta,
        QVector<Backlink>{
            makeBacklink(absPath(root, QStringLiteral("ref3.md")), 1, QStringLiteral("引用 Beta"), QStringLiteral("[[Beta 笔记]]"))
        });

    return fixture;
}

} // namespace

class TestKnowledgeUi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void backlinksPanelRendersGroupsAndSignals();
    void backlinksPanelEmptyStatesAndNullSnapshot();
    void databaseViewDialogRendersFiltersAndSorts();
    void databaseViewCustomColumnsSortedAndCapped();
    void historyDialogTimelinePreviewAndRestore();
    void historyDialogEmptyAndErrorStates();
    void historyDialogThemesAndScreenshot();
    void historyDialogActionFailurePaths();
    void historyDialogPaletteFallbackRefresh();
    void mainWindowHistorySnapshotAndRestore();
    void mainWindowHistoryDialogAppliesTheme();
    void searchPanelEnhancementsOffscreen();
    void flashcardDialogEnhancementsOffscreen();
    void templateDialogEnhancementsOffscreen();

private:
    /** 隔离配置目录，避免测试读写真实用户配置。 */
    QTemporaryDir m_configDir;
    /** 隔离数据目录（历史版本 SQLite 默认路径位于 AppDataLocation）。 */
    QTemporaryDir m_dataDir;
    /** 隔离缓存目录。 */
    QTemporaryDir m_cacheDir;
};

void TestKnowledgeUi::initTestCase()
{
    QVERIFY(m_configDir.isValid());
    QVERIFY(m_dataDir.isValid());
    QVERIFY(m_cacheDir.isValid());
    qputenv("XDG_CONFIG_HOME", m_configDir.path().toUtf8());
    qputenv("XDG_DATA_HOME", m_dataDir.path().toUtf8());
    qputenv("XDG_CACHE_HOME", m_cacheDir.path().toUtf8());
    QCoreApplication::setOrganizationName(QStringLiteral("QingMoTest"));
    QCoreApplication::setApplicationName(QStringLiteral("QingMoTest"));
}

void TestKnowledgeUi::backlinksPanelRendersGroupsAndSignals()
{
    const BacklinksFixture fixture = makeBacklinksFixture();

    BacklinksPanel panel;
    panel.resize(300, 640);
    panel.show();
    panel.setSnapshot(&fixture.snapshot, fixture.currentPath);
    QCoreApplication::processEvents();

    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("BacklinksTree"));
    QVERIFY(tree != nullptr);
    QVERIFY(tree->isHeaderHidden());
    QCOMPARE(tree->columnCount(), 1);
    QCOMPARE(tree->topLevelItemCount(), 4);

    QTreeWidgetItem* backlinkGroup = tree->topLevelItem(0);
    QTreeWidgetItem* outlinkGroup = tree->topLevelItem(1);
    QTreeWidgetItem* unresolvedGroup = tree->topLevelItem(2);
    QTreeWidgetItem* tagGroup = tree->topLevelItem(3);
    QCOMPARE(backlinkGroup->text(0), QStringLiteral("反向链接 (2)"));
    QCOMPARE(outlinkGroup->text(0), QStringLiteral("出链 (2)"));
    QCOMPARE(unresolvedGroup->text(0), QStringLiteral("未解析 (1)"));
    QCOMPARE(tagGroup->text(0), QStringLiteral("标签"));

    // 反向链接：来源文件名:行号 + 换行上下文，data 存 path 与 0 起始 line
    QCOMPARE(backlinkGroup->childCount(), 2);
    QTreeWidgetItem* firstBacklink = backlinkGroup->child(0);
    QVERIFY(firstBacklink->text(0).contains(QStringLiteral("source1.md:")));
    QVERIFY(firstBacklink->text(0).contains(QStringLiteral("参见 [[当前笔记]] 的说明")));
    QCOMPARE(firstBacklink->data(0, Qt::UserRole).toString(), fixture.source1);
    QCOMPARE(firstBacklink->data(0, Qt::UserRole + 1).toInt(), 0);
    QVERIFY(firstBacklink->toolTip(0).contains(fixture.source1));
    QVERIFY(firstBacklink->toolTip(0).contains(QStringLiteral("参见 [[当前笔记]] 的说明")));

    QTreeWidgetItem* secondBacklink = backlinkGroup->child(1);
    QCOMPARE(secondBacklink->data(0, Qt::UserRole).toString(), fixture.source2);
    QCOMPARE(secondBacklink->data(0, Qt::UserRole + 1).toInt(), 7);
    QVERIFY(secondBacklink->text(0).contains(QStringLiteral("source2.md:8")));
    QVERIFY(secondBacklink->text(0).contains(QStringLiteral("另一处引用")));

    // 出链：2 条，含 target / heading 与原始文本
    QCOMPARE(outlinkGroup->childCount(), 2);
    QTreeWidgetItem* resolvedLink = outlinkGroup->child(0);
    QVERIFY(resolvedLink->text(0).contains(QStringLiteral("Target-A")));
    QVERIFY(resolvedLink->text(0).contains(QStringLiteral("概述")));
    QCOMPARE(resolvedLink->data(0, Qt::UserRole).toString(), QStringLiteral("Target-A"));
    QCOMPARE(resolvedLink->data(0, Qt::UserRole + 1).toString(), QStringLiteral("概述"));

    QTreeWidgetItem* missingLink = outlinkGroup->child(1);
    QCOMPARE(missingLink->data(0, Qt::UserRole).toString(), QStringLiteral("MissingNote"));
    QCOMPARE(missingLink->data(0, Qt::UserRole + 1).toString(), QString());

    // 未解析：仅 MissingNote
    QCOMPARE(unresolvedGroup->childCount(), 1);
    QTreeWidgetItem* unresolvedItem = unresolvedGroup->child(0);
    QVERIFY(unresolvedItem->text(0).contains(QStringLiteral("MissingNote")));
    QCOMPARE(unresolvedItem->data(0, Qt::UserRole).toString(), QStringLiteral("MissingNote"));
    QCOMPARE(unresolvedItem->data(0, Qt::UserRole + 1).toString(), QString());

    // 标签：当前笔记标签
    QCOMPARE(tagGroup->childCount(), 2);
    QCOMPARE(tagGroup->child(0)->text(0), QStringLiteral("qt"));
    QCOMPARE(tagGroup->child(1)->text(0), QStringLiteral("知识库"));

    QSignalSpy locationSpy(&panel, &BacklinksPanel::locationActivated);
    QSignalSpy wikiSpy(&panel, &BacklinksPanel::wikiTargetActivated);
    QVERIFY(locationSpy.isValid());
    QVERIFY(wikiSpy.isValid());

    // 双击反向链接 -> locationActivated(path, 0 起始 line)
    tree->scrollToItem(firstBacklink);
    QTRY_VERIFY_WITH_TIMEOUT(!tree->visualItemRect(firstBacklink).isEmpty(), 3000);
    QTest::mouseDClick(tree->viewport(),
                       Qt::LeftButton,
                       Qt::NoModifier,
                       tree->visualItemRect(firstBacklink).center());
    QTRY_COMPARE_WITH_TIMEOUT(locationSpy.count(), 1, 3000);
    QCOMPARE(locationSpy.at(0).at(0).toString(), fixture.source1);
    QCOMPARE(locationSpy.at(0).at(1).toInt(), 0);

    // Enter / itemActivated 激活出链 -> wikiTargetActivated(target, heading)
    tree->setCurrentItem(resolvedLink);
    tree->setFocus();
    QCoreApplication::processEvents();
#if defined(Q_OS_MACOS)
    // Qt 5.15 在 macOS 上把 Return/Enter 交给 edit()（QAbstractItemView::keyPressEvent），
    // 不可编辑树条目不会发出 itemActivated；直接触发实现所连接的 itemActivated 信号，
    // 保持对激活契约与 target/heading 参数的验证。
    tree->itemActivated(resolvedLink, 0);
#else
    QTest::keyClick(tree, Qt::Key_Return);
#endif
    QTRY_COMPARE_WITH_TIMEOUT(wikiSpy.count(), 1, 3000);
    QCOMPARE(wikiSpy.at(0).at(0).toString(), QStringLiteral("Target-A"));
    QCOMPARE(wikiSpy.at(0).at(1).toString(), QStringLiteral("概述"));

    // 双击未解析链接 -> wikiTargetActivated(target, heading)
    tree->scrollToItem(unresolvedItem);
    QTRY_VERIFY_WITH_TIMEOUT(!tree->visualItemRect(unresolvedItem).isEmpty(), 3000);
    QTest::mouseDClick(tree->viewport(),
                       Qt::LeftButton,
                       Qt::NoModifier,
                       tree->visualItemRect(unresolvedItem).center());
    QTRY_COMPARE_WITH_TIMEOUT(wikiSpy.count(), 2, 3000);
    QCOMPARE(wikiSpy.at(1).at(0).toString(), QStringLiteral("MissingNote"));
    QCOMPARE(wikiSpy.at(1).at(1).toString(), QString());
}

void TestKnowledgeUi::backlinksPanelEmptyStatesAndNullSnapshot()
{
    BacklinksPanel panel;
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("BacklinksTree"));
    QVERIFY(tree != nullptr);

    // 构造后即为空状态；setSnapshot(nullptr) 安全清空
    QCOMPARE(tree->topLevelItemCount(), 1);
    QVERIFY(tree->topLevelItem(0)->text(0).contains(QStringLiteral("暂无")));
    panel.setSnapshot(nullptr, QStringLiteral("/kb/any.md"));
    QCOMPARE(tree->topLevelItemCount(), 1);
    QVERIFY(tree->topLevelItem(0)->text(0).contains(QStringLiteral("暂无")));

    // 有快照但无任何链接与标签时显示各分组占位
    WorkspaceSnapshot snapshot;
    snapshot.root = QStringLiteral("/kb-empty-test");
    const QString path = absPath(snapshot.root, QStringLiteral("empty.md"));
    snapshot.notes.insert(path, makeNote(path, QStringLiteral("空笔记"), QStringList(), 0, 0));
    panel.setSnapshot(&snapshot, path);

    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("反向链接 (0)"));
    QCOMPARE(tree->topLevelItem(0)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->child(0)->text(0), QStringLiteral("无反向链接"));
    QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("出链 (0)"));
    QCOMPARE(tree->topLevelItem(1)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(1)->child(0)->text(0), QStringLiteral("无出链"));
    QCOMPARE(tree->topLevelItem(2)->text(0), QStringLiteral("未解析 (0)"));
    QCOMPARE(tree->topLevelItem(2)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(2)->child(0)->text(0), QStringLiteral("无未解析链接"));
    QCOMPARE(tree->topLevelItem(3)->text(0), QStringLiteral("标签"));
    QCOMPARE(tree->topLevelItem(3)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(3)->child(0)->text(0), QStringLiteral("无标签"));

    // 激活分组/占位条目不产生信号
    QSignalSpy locationSpy(&panel, &BacklinksPanel::locationActivated);
    QSignalSpy wikiSpy(&panel, &BacklinksPanel::wikiTargetActivated);
    tree->itemActivated(tree->topLevelItem(0), 0);
    tree->itemActivated(tree->topLevelItem(0)->child(0), 0);
    tree->itemDoubleClicked(tree->topLevelItem(3)->child(0), 0);
    QCOMPARE(locationSpy.count(), 0);
    QCOMPARE(wikiSpy.count(), 0);
}

void TestKnowledgeUi::databaseViewDialogRendersFiltersAndSorts()
{
    const DatabaseFixture fixture = makeDatabaseFixture();

    DatabaseViewDialog dialog;
    QCOMPARE(dialog.objectName(), QStringLiteral("DatabaseViewDialog"));
    QCOMPARE(dialog.width(), 920);
    QCOMPARE(dialog.height(), 560);
    dialog.show();
    QCoreApplication::processEvents();

    auto* tree = dialog.findChild<QTreeWidget*>(QStringLiteral("DatabaseTree"));
    auto* searchEdit = dialog.findChild<QLineEdit*>(QStringLiteral("DatabaseSearch"));
    auto* tagCombo = dialog.findChild<QComboBox*>(QStringLiteral("DatabaseTagFilter"));
    auto* countLabel = dialog.findChild<QLabel*>(QStringLiteral("DatabaseCountLabel"));
    QVERIFY(tree != nullptr);
    QVERIFY(searchEdit != nullptr);
    QVERIFY(tagCombo != nullptr);
    QVERIFY(countLabel != nullptr);
    QVERIFY(tree->isSortingEnabled());
    QVERIFY(tree->header()->sectionsClickable());
    QVERIFY(tree->header()->isSortIndicatorShown());

    dialog.setSnapshot(&fixture.snapshot);
    QCoreApplication::processEvents();

    // 固定 6 列 + 4 个 front matter 自定义列（排除 title/tags，按字母排序）
    QTreeWidgetItem* header = tree->headerItem();
    QVERIFY(header != nullptr);
    QCOMPARE(tree->columnCount(), 10);
    QCOMPARE(header->text(0), QStringLiteral("标题"));
    QCOMPARE(header->text(1), QStringLiteral("标签"));
    QCOMPARE(header->text(2), QStringLiteral("字数"));
    QCOMPARE(header->text(3), QStringLiteral("修改时间"));
    QCOMPARE(header->text(4), QStringLiteral("反链数"));
    QCOMPARE(header->text(5), QStringLiteral("路径"));
    QCOMPARE(header->text(6), QStringLiteral("author"));
    QCOMPARE(header->text(7), QStringLiteral("extra"));
    QCOMPARE(header->text(8), QStringLiteral("priority"));
    QCOMPARE(header->text(9), QStringLiteral("status"));

    QCOMPARE(tree->topLevelItemCount(), 3);
    QCOMPARE(countLabel->text(), QStringLiteral("共 3 篇笔记"));

    QTreeWidgetItem* alphaRow = findNoteRowByName(tree, QStringLiteral("Alpha 笔记"));
    QTreeWidgetItem* betaRow = findNoteRowByName(tree, QStringLiteral("Beta 笔记"));
    QTreeWidgetItem* gammaRow = findNoteRowByName(tree, QStringLiteral("Gamma 文档"));
    QVERIFY(alphaRow != nullptr);
    QVERIFY(betaRow != nullptr);
    QVERIFY(gammaRow != nullptr);

    QCOMPARE(alphaRow->text(1), QStringLiteral("qt, c++"));
    QCOMPARE(alphaRow->text(2), QStringLiteral("120"));
    QCOMPARE(alphaRow->text(3),
             QDateTime::fromMSecsSinceEpoch(fixture.alphaModified)
                 .toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    QCOMPARE(alphaRow->text(4), QStringLiteral("2"));
    QCOMPARE(alphaRow->text(5), fixture.pathAlpha);
    QCOMPARE(alphaRow->text(6), QStringLiteral("Kai"));
    QCOMPARE(alphaRow->text(7), QString());
    QCOMPARE(alphaRow->text(8), QString());
    QCOMPARE(alphaRow->text(9), QStringLiteral("进行中"));

    QCOMPARE(betaRow->text(2), QStringLiteral("42"));
    QCOMPARE(betaRow->text(4), QStringLiteral("1"));
    QCOMPARE(betaRow->text(8), QStringLiteral("高"));
    QCOMPARE(gammaRow->text(2), QStringLiteral("7"));
    QCOMPARE(gammaRow->text(4), QStringLiteral("0"));

    // 字数按数值排序（而非字符串字典序）
    tree->sortByColumn(2, Qt::AscendingOrder);
    QCOMPARE(tree->header()->sortIndicatorSection(), 2);
    QCOMPARE(topLevelTitles(tree),
             QStringList({QStringLiteral("Gamma 文档"),
                          QStringLiteral("Beta 笔记"),
                          QStringLiteral("Alpha 笔记")}));
    // 点击表头「字数」列切换排序方向，仍保持数值排序
    const QRect wordHeaderRect(tree->header()->sectionViewportPosition(2),
                               0,
                               tree->header()->sectionSize(2),
                               tree->header()->height());
    QTest::mouseClick(tree->header()->viewport(), Qt::LeftButton, Qt::NoModifier,
                      wordHeaderRect.center());
    QTRY_COMPARE_WITH_TIMEOUT(tree->header()->sortIndicatorOrder(), Qt::DescendingOrder, 3000);
    QCOMPARE(topLevelTitles(tree),
             QStringList({QStringLiteral("Alpha 笔记"),
                          QStringLiteral("Beta 笔记"),
                          QStringLiteral("Gamma 文档")}));

    // 反链数按数值降序
    tree->sortByColumn(4, Qt::DescendingOrder);
    QCOMPARE(topLevelTitles(tree),
             QStringList({QStringLiteral("Alpha 笔记"),
                          QStringLiteral("Beta 笔记"),
                          QStringLiteral("Gamma 文档")}));
    // 恢复按标题升序便于后续校验
    tree->sortByColumn(0, Qt::AscendingOrder);
    QCOMPARE(topLevelTitles(tree),
             QStringList({QStringLiteral("Alpha 笔记"),
                          QStringLiteral("Beta 笔记"),
                          QStringLiteral("Gamma 文档")}));

    // 搜索过滤：标题（忽略大小写）、自定义字段值、路径、标签
    searchEdit->setText(QStringLiteral("BETA"));
    QCOMPARE(topLevelTitles(tree), QStringList({QStringLiteral("Beta 笔记")}));
    QCOMPARE(countLabel->text(), QStringLiteral("共 1 篇笔记"));

    searchEdit->setText(QStringLiteral("进行中"));
    QCOMPARE(topLevelTitles(tree), QStringList({QStringLiteral("Alpha 笔记")}));

    searchEdit->setText(QStringLiteral("gamma.md"));
    QCOMPARE(topLevelTitles(tree), QStringList({QStringLiteral("Gamma 文档")}));

    searchEdit->setText(QStringLiteral("知识库"));
    QCOMPARE(topLevelTitles(tree), QStringList({QStringLiteral("Gamma 文档")}));

    searchEdit->clear();
    QCOMPARE(tree->topLevelItemCount(), 3);

    // 标签下拉框：「全部标签」+ 排序后的全部标签
    QCOMPARE(tagCombo->count(), 4);
    QCOMPARE(tagCombo->itemText(0), QStringLiteral("全部标签"));
    QCOMPARE(tagCombo->itemText(1), QStringLiteral("c++"));
    QCOMPARE(tagCombo->itemText(2), QStringLiteral("qt"));
    QCOMPARE(tagCombo->itemText(3), QStringLiteral("知识库"));

    tagCombo->setCurrentIndex(tagCombo->findText(QStringLiteral("qt")));
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(topLevelTitles(tree),
             QStringList({QStringLiteral("Alpha 笔记"), QStringLiteral("Beta 笔记")}));
    QCOMPARE(countLabel->text(), QStringLiteral("共 2 篇笔记"));

    tagCombo->setCurrentIndex(tagCombo->findText(QStringLiteral("知识库")));
    QCOMPARE(topLevelTitles(tree), QStringList({QStringLiteral("Gamma 文档")}));
    QCOMPARE(countLabel->text(), QStringLiteral("共 1 篇笔记"));

    // 组合筛选：标签 + 搜索
    tagCombo->setCurrentIndex(tagCombo->findText(QStringLiteral("qt")));
    searchEdit->setText(QStringLiteral("Alpha"));
    QCOMPARE(topLevelTitles(tree), QStringList({QStringLiteral("Alpha 笔记")}));

    searchEdit->clear();
    tagCombo->setCurrentIndex(0);
    QCOMPARE(tree->topLevelItemCount(), 3);
    QCOMPARE(countLabel->text(), QStringLiteral("共 3 篇笔记"));

    // 点击标题列 / 双击行发出 locationActivated(path, 0)
    QSignalSpy locationSpy(&dialog, &DatabaseViewDialog::locationActivated);
    QVERIFY(locationSpy.isValid());
    tree->sortByColumn(0, Qt::AscendingOrder);

    alphaRow = findNoteRowByName(tree, QStringLiteral("Alpha 笔记"));
    QVERIFY(alphaRow != nullptr);
    tree->scrollToItem(alphaRow);
    QTRY_VERIFY_WITH_TIMEOUT(!cellRect(tree, alphaRow, 0).isEmpty(), 3000);
    const QRect alphaTitleRect = cellRect(tree, alphaRow, 0);
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, alphaTitleRect.center());
    QTRY_COMPARE_WITH_TIMEOUT(locationSpy.count(), 1, 3000);
    QCOMPARE(locationSpy.at(0).at(0).toString(), fixture.pathAlpha);
    QCOMPARE(locationSpy.at(0).at(1).toInt(), 0);

    // 单击非标题列不触发激活
    QTest::qWait(200);
    const QRect alphaTagsRect = cellRect(tree, alphaRow, 1);
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, alphaTagsRect.center());
    QCOMPARE(locationSpy.count(), 1);

    // 双击行（非标题列）触发激活
    betaRow = findNoteRowByName(tree, QStringLiteral("Beta 笔记"));
    QVERIFY(betaRow != nullptr);
    tree->scrollToItem(betaRow);
    QTRY_VERIFY_WITH_TIMEOUT(!cellRect(tree, betaRow, 1).isEmpty(), 3000);
    const QRect betaTagsRect = cellRect(tree, betaRow, 1);
    QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, betaTagsRect.center());
    QTRY_COMPARE_WITH_TIMEOUT(locationSpy.count(), 2, 3000);
    QCOMPARE(locationSpy.at(1).at(0).toString(), fixture.pathBeta);
    QCOMPARE(locationSpy.at(1).at(1).toInt(), 0);

    // 重复 setSnapshot：列与行不重复累加
    dialog.setSnapshot(&fixture.snapshot);
    QCOMPARE(tree->columnCount(), 10);
    QCOMPARE(tree->topLevelItemCount(), 3);
    QCOMPARE(tree->headerItem()->text(9), QStringLiteral("status"));

    // 换成另一份快照：列集合应整体替换而非追加
    WorkspaceSnapshot compact;
    compact.root = QStringLiteral("/kb-compact-test");
    const QString compactPath = absPath(compact.root, QStringLiteral("one.md"));
    QMap<QString, QString> compactFields;
    compactFields.insert(QStringLiteral("rating"), QStringLiteral("5"));
    compact.notes.insert(compactPath,
                         makeNote(compactPath, QStringLiteral("One"), QStringList(), 1, 0, compactFields));
    dialog.setSnapshot(&compact);
    QCOMPARE(tree->columnCount(), 7);
    QCOMPARE(tree->headerItem()->text(6), QStringLiteral("rating"));
    QCOMPARE(tree->topLevelItemCount(), 1);
    QCOMPARE(countLabel->text(), QStringLiteral("共 1 篇笔记"));
    QCOMPARE(tagCombo->count(), 1);
    QCOMPARE(tagCombo->itemText(0), QStringLiteral("全部标签"));

    // 空 snapshot 与 nullptr 不崩溃并显示空状态
    const WorkspaceSnapshot emptySnapshot;
    dialog.setSnapshot(&emptySnapshot);
    QCOMPARE(tree->columnCount(), 6);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QVERIFY(tree->topLevelItem(0)->text(0).contains(QStringLiteral("暂无")));
    QCOMPARE(countLabel->text(), QStringLiteral("共 0 篇笔记"));

    dialog.setSnapshot(nullptr);
    QCOMPARE(tree->columnCount(), 6);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QVERIFY(tree->topLevelItem(0)->text(0).contains(QStringLiteral("暂无")));
    QCOMPARE(tagCombo->count(), 1);
}

void TestKnowledgeUi::databaseViewCustomColumnsSortedAndCapped()
{
    WorkspaceSnapshot snapshot;
    snapshot.root = QStringLiteral("/kb-cols-test");
    const QString path = absPath(snapshot.root, QStringLiteral("fields.md"));
    NoteMeta note = makeNote(path, QStringLiteral("字段测试"), QStringList(), 5, 0);
    const QStringList fields = {
        QStringLiteral("zeta"), QStringLiteral("alpha"), QStringLiteral("Mu"),
        QStringLiteral("beta"), QStringLiteral("delta"), QStringLiteral("gamma"),
        QStringLiteral("epsilon"), QStringLiteral("eta"), QStringLiteral("theta"),
        QStringLiteral("iota")
    };
    for (const QString& field : fields) {
        note.frontMatter.insert(field, field + QStringLiteral("_value"));
    }
    note.frontMatter.insert(QStringLiteral("title"), QStringLiteral("字段测试"));
    note.frontMatter.insert(QStringLiteral("tags"), QStringLiteral("a, b"));
    snapshot.notes.insert(path, note);

    DatabaseViewDialog dialog;
    dialog.setSnapshot(&snapshot);
    auto* tree = dialog.findChild<QTreeWidget*>(QStringLiteral("DatabaseTree"));
    QVERIFY(tree != nullptr);

    // 排除 title / tags，按忽略大小写字母排序，最多追加 8 列
    const QStringList expected = {
        QStringLiteral("alpha"), QStringLiteral("beta"), QStringLiteral("delta"),
        QStringLiteral("epsilon"), QStringLiteral("eta"), QStringLiteral("gamma"),
        QStringLiteral("iota"), QStringLiteral("Mu")
    };
    QCOMPARE(tree->columnCount(), 6 + expected.size());
    for (int i = 0; i < expected.size(); ++i) {
        QCOMPARE(tree->headerItem()->text(6 + i), expected.at(i));
    }
    const QStringList headers = [tree]() {
        QStringList list;
        for (int i = 0; i < tree->columnCount(); ++i) {
            list.append(tree->headerItem()->text(i));
        }
        return list;
    }();
    QVERIFY(!headers.contains(QStringLiteral("title")));
    QVERIFY(!headers.contains(QStringLiteral("tags")));
    QVERIFY(!headers.contains(QStringLiteral("theta")));
    QVERIFY(!headers.contains(QStringLiteral("zeta")));

    QCOMPARE(tree->topLevelItemCount(), 1);
    QTreeWidgetItem* row = tree->topLevelItem(0);
    QVERIFY(row != nullptr);
    QCOMPARE(row->text(0), QStringLiteral("字段测试"));
    QCOMPARE(row->text(6), QStringLiteral("alpha_value"));
}

void TestKnowledgeUi::historyDialogTimelinePreviewAndRestore()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dbPath = temp.filePath(QStringLiteral("history/history.sqlite"));
    const QString docPath = temp.filePath(QStringLiteral("notes/demo.md"));

    HistoryStore store(dbPath);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString content1 = QStringLiteral("# 第一版\n\n初始内容 alpha");
    const QString content2 = QStringLiteral("# 第二版\n\n更新内容 beta");
    const QString content3 = QStringLiteral("# 第三版\n\n最终内容 gamma");
    HistoryVersion v1;
    HistoryVersion v2;
    HistoryVersion v3;
    bool created = false;
    QVERIFY2(store.saveVersion(docPath, content1, QStringLiteral("保存"), &v1, &created, &error),
             qPrintable(error));
    QVERIFY(created);
    QVERIFY2(store.saveVersion(docPath, content2, QStringLiteral("手动快照"), &v2, &created, &error),
             qPrintable(error));
    QVERIFY(created);
    QVERIFY2(store.saveVersion(docPath, content3, QString(), &v3, &created, &error),
             qPrintable(error));
    QVERIFY(created);

    const QVector<HistoryVersion> timeline = store.versions(docPath, 0, &error);
    QVERIFY(error.isEmpty());
    QCOMPARE(timeline.size(), 3);
    QCOMPARE(timeline.at(0).id, v3.id);
    QCOMPARE(timeline.at(1).id, v2.id);
    QCOMPARE(timeline.at(2).id, v1.id);

    HistoryDialog dialog(docPath, &store);
    QCOMPARE(dialog.objectName(), QStringLiteral("HistoryDialog"));
    QCOMPARE(dialog.windowTitle(), QStringLiteral("历史版本"));
    QCOMPARE(dialog.width(), 780);
    QCOMPARE(dialog.height(), 540);
    QCOMPARE(dialog.minimumWidth(), 600);
    QCOMPARE(dialog.minimumHeight(), 400);
    QCOMPARE(dialog.documentPath(), HistoryStore::normalizeDocumentPath(docPath));
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("HistoryList"));
    auto* preview = dialog.findChild<QPlainTextEdit*>(QStringLiteral("HistoryPreview"));
    auto* countLabel = dialog.findChild<QLabel*>(QStringLiteral("HistoryCountLabel"));
    auto* metaLabel = dialog.findChild<QLabel*>(QStringLiteral("HistoryPreviewMetaLabel"));
    auto* emptyLabel = dialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyLabel"));
    auto* restoreButton = dialog.findChild<QPushButton*>(QStringLiteral("HistoryRestoreButton"));
    auto* deleteButton = dialog.findChild<QPushButton*>(QStringLiteral("HistoryDeleteButton"));
    auto* clearButton = dialog.findChild<QPushButton*>(QStringLiteral("HistoryClearButton"));
    auto* refreshButton = dialog.findChild<QPushButton*>(QStringLiteral("HistoryRefreshButton"));
    auto* closeButton = dialog.findChild<QPushButton*>(QStringLiteral("HistoryCloseButton"));
    auto* statusLabel = dialog.findChild<QLabel*>(QStringLiteral("HistoryStatusLabel"));
    QVERIFY(list != nullptr);
    QVERIFY(preview != nullptr);
    QVERIFY(countLabel != nullptr);
    QVERIFY(metaLabel != nullptr);
    QVERIFY(emptyLabel != nullptr);
    QVERIFY(restoreButton != nullptr);
    QVERIFY(deleteButton != nullptr);
    QVERIFY(clearButton != nullptr);
    QVERIFY(refreshButton != nullptr);
    QVERIFY(closeButton != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(preview->isReadOnly());
    QVERIFY(preview->font().styleHint() == QFont::Monospace);

    QCOMPARE(countLabel->text(), QStringLiteral("共 3 个版本"));
    QCOMPARE(list->count(), 3);

    const QString time0 = QDateTime::fromMSecsSinceEpoch(timeline.at(0).createdAtMs)
                              .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    QVERIFY(list->item(0)->text().contains(time0));
    QVERIFY(list->item(0)->text().contains(v3.contentHash.left(8)));
    QVERIFY(list->item(0)->text().contains(QStringLiteral("未命名快照")));
    QVERIFY(list->item(1)->text().contains(QStringLiteral("手动快照")));
    QVERIFY(list->item(1)->text().contains(v2.contentHash.left(8)));
    QVERIFY(list->item(2)->text().contains(QStringLiteral("保存")));
    QVERIFY(list->item(2)->text().contains(QStringLiteral("B")));

    // 默认选中最新版本并加载只读预览
    QCOMPARE(dialog.selectedVersionId(), v3.id);
    QCOMPARE(preview->toPlainText(), content3);
    QVERIFY(metaLabel->text().contains(time0));
    QVERIFY(metaLabel->text().contains(QStringLiteral("未命名快照")));
    QVERIFY(restoreButton->isEnabled());
    QVERIFY(deleteButton->isEnabled());
    QVERIFY(clearButton->isEnabled());
    QVERIFY(refreshButton->isEnabled());

    for (QPushButton* button : {restoreButton, deleteButton, clearButton, refreshButton, closeButton}) {
        QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!button->toolTip().isEmpty());
    }
    QVERIFY(!list->accessibleName().isEmpty());
    QVERIFY(!preview->accessibleName().isEmpty());

    // 选中旧版本 -> 预览切换为只读内容
    list->setCurrentRow(2);
    QCoreApplication::processEvents();
    QCOMPARE(dialog.selectedVersionId(), v1.id);
    QCOMPARE(preview->toPlainText(), content1);
    QVERIFY(metaLabel->text().contains(QStringLiteral("保存")));
    QVERIFY(metaLabel->text().contains(QStringLiteral("B")));

    // 点击恢复按钮发出 restoreRequested(id, content)
    QSignalSpy restoreSpy(&dialog, &HistoryDialog::restoreRequested);
    QVERIFY(restoreSpy.isValid());
    restoreButton->click();
    QCOMPARE(restoreSpy.count(), 1);
    QCOMPARE(restoreSpy.at(0).at(0).toLongLong(), v1.id);
    QCOMPARE(restoreSpy.at(0).at(1).toString(), content1);

    // 删除最旧版本 -> 刷新列表与数量
    QVERIFY(dialog.deleteVersion(v1.id, false));
    QCOMPARE(list->count(), 2);
    QCOMPARE(store.versionCount(docPath), 2);
    QCOMPARE(countLabel->text(), QStringLiteral("共 2 个版本"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已删除")));
    QCOMPARE(dialog.selectedVersionId(), v3.id);
    QCOMPARE(preview->toPlainText(), content3);

    // 选中 v2 删除后再清空历史 -> 空态
    list->setCurrentRow(1);
    QCOMPARE(dialog.selectedVersionId(), v2.id);
    QCOMPARE(preview->toPlainText(), content2);
    QVERIFY(dialog.deleteVersion(v2.id, false));
    QCOMPARE(list->count(), 1);
    QCOMPARE(dialog.selectedVersionId(), v3.id);

    const int removed = dialog.clearHistory(false);
    QCOMPARE(removed, 1);
    QCOMPARE(store.versionCount(docPath), 0);
    QCOMPARE(list->count(), 0);
    QCOMPARE(dialog.selectedVersionId(), 0);
    QVERIFY(emptyLabel->isVisible());
    QCOMPARE(emptyLabel->text(), QStringLiteral("暂无历史版本，保存文档后自动记录"));
    QCOMPARE(countLabel->text(), QStringLiteral("共 0 个版本"));
    QVERIFY(!restoreButton->isEnabled());
    QVERIFY(!deleteButton->isEnabled());
    QVERIFY(!clearButton->isEnabled());
    QVERIFY(refreshButton->isEnabled());
    QVERIFY(preview->toPlainText().isEmpty());
    QVERIFY(statusLabel->text().contains(QStringLiteral("已清空 1")));

    // 空态下刷新安全
    refreshButton->click();
    QCoreApplication::processEvents();
    QCOMPARE(list->count(), 0);
    QVERIFY(emptyLabel->isVisible());
}

void TestKnowledgeUi::historyDialogEmptyAndErrorStates()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dbPath = temp.filePath(QStringLiteral("history/empty.sqlite"));
    const QString docPath = temp.filePath(QStringLiteral("empty.md"));

    HistoryStore store(dbPath);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    HistoryDialog emptyDialog(docPath, &store);
    emptyDialog.show();
    QTRY_VERIFY(emptyDialog.isVisible());
    QCoreApplication::processEvents();

    auto* list = emptyDialog.findChild<QListWidget*>(QStringLiteral("HistoryList"));
    auto* emptyLabel = emptyDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyLabel"));
    auto* detailLabel = emptyDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyDetailLabel"));
    auto* preview = emptyDialog.findChild<QPlainTextEdit*>(QStringLiteral("HistoryPreview"));
    auto* restoreButton = emptyDialog.findChild<QPushButton*>(QStringLiteral("HistoryRestoreButton"));
    auto* deleteButton = emptyDialog.findChild<QPushButton*>(QStringLiteral("HistoryDeleteButton"));
    auto* clearButton = emptyDialog.findChild<QPushButton*>(QStringLiteral("HistoryClearButton"));
    auto* refreshButton = emptyDialog.findChild<QPushButton*>(QStringLiteral("HistoryRefreshButton"));
    QVERIFY(list != nullptr);
    QVERIFY(emptyLabel != nullptr);
    QVERIFY(detailLabel != nullptr);
    QVERIFY(preview != nullptr);
    QVERIFY(restoreButton != nullptr);
    QVERIFY(deleteButton != nullptr);
    QVERIFY(clearButton != nullptr);
    QVERIFY(refreshButton != nullptr);
    QCOMPARE(list->count(), 0);
    QCOMPARE(emptyDialog.selectedVersionId(), 0);
    QVERIFY(emptyLabel->isVisible());
    QCOMPARE(emptyLabel->text(), QStringLiteral("暂无历史版本，保存文档后自动记录"));
    QVERIFY(!detailLabel->text().isEmpty());
    QVERIFY(!restoreButton->isEnabled());
    QVERIFY(!deleteButton->isEnabled());
    QVERIFY(!clearButton->isEnabled());
    QVERIFY(refreshButton->isEnabled());
    QVERIFY(preview->toPlainText().isEmpty());

    // Esc 关闭对话框
    QTest::keyClick(&emptyDialog, Qt::Key_Escape);
    QTRY_VERIFY(!emptyDialog.isVisible());
    QCOMPARE(emptyDialog.result(), int(QDialog::Rejected));

    // 数据库路径为空 -> 打开失败，显示中文错误态且不崩溃
    HistoryStore badStore{QString()};
    QVERIFY(!badStore.open(&error));
    HistoryDialog errorDialog(docPath, &badStore);
    errorDialog.show();
    QTRY_VERIFY(errorDialog.isVisible());
    QCoreApplication::processEvents();
    auto* errorTitle = errorDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyLabel"));
    auto* errorDetail = errorDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyDetailLabel"));
    auto* errorRestore = errorDialog.findChild<QPushButton*>(QStringLiteral("HistoryRestoreButton"));
    auto* errorDelete = errorDialog.findChild<QPushButton*>(QStringLiteral("HistoryDeleteButton"));
    auto* errorClear = errorDialog.findChild<QPushButton*>(QStringLiteral("HistoryClearButton"));
    QVERIFY(errorTitle != nullptr);
    QVERIFY(errorDetail != nullptr);
    QVERIFY(errorRestore != nullptr);
    QVERIFY(errorDelete != nullptr);
    QVERIFY(errorClear != nullptr);
    QVERIFY(errorTitle->isVisible());
    QCOMPARE(errorTitle->text(), QStringLiteral("无法读取历史版本"));
    QVERIFY(!errorDetail->text().isEmpty());
    QVERIFY(errorDetail->text().contains(QStringLiteral("路径为空"))
            || errorDetail->text().contains(QStringLiteral("打开"))
            || errorDetail->text().contains(QStringLiteral("失败")));
    QVERIFY(!errorRestore->isEnabled());
    QVERIFY(!errorDelete->isEnabled());
    QVERIFY(!errorClear->isEnabled());
    QCOMPARE(errorDialog.selectedVersionId(), 0);

    // store 为空指针
    HistoryDialog nullDialog(docPath, nullptr);
    auto* nullDetail = nullDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyDetailLabel"));
    QVERIFY(nullDetail != nullptr);
    QVERIFY(nullDetail->text().contains(QStringLiteral("不可用")));

    // 数据库路径指向目录 -> 打开失败
    QTemporaryDir temp2;
    QVERIFY(temp2.isValid());
    HistoryStore dirStore(temp2.path());
    HistoryDialog dirDialog(docPath, &dirStore);
    auto* dirTitle = dirDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyLabel"));
    auto* dirDetail = dirDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyDetailLabel"));
    QVERIFY(dirTitle != nullptr);
    QVERIFY(dirDetail != nullptr);
    QCOMPARE(dirTitle->text(), QStringLiteral("无法读取历史版本"));
    QVERIFY(!dirDetail->text().isEmpty());
    QCOMPARE(dirDialog.selectedVersionId(), 0);

    // 未保存文档（空路径）显示空态而不崩溃
    HistoryDialog untitledDialog(QString(), &store);
    auto* untitledLabel = untitledDialog.findChild<QLabel*>(QStringLiteral("HistoryEmptyLabel"));
    QVERIFY(untitledLabel != nullptr);
    QCOMPARE(untitledLabel->text(), QStringLiteral("暂无历史版本，保存文档后自动记录"));
}

void TestKnowledgeUi::historyDialogThemesAndScreenshot()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    HistoryStore store(temp.filePath(QStringLiteral("history/theme.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    const QString docPath = temp.filePath(QStringLiteral("theme-note.md"));
    HistoryVersion version;
    QVERIFY2(store.saveVersion(docPath,
                               QStringLiteral("# 主题预览\n\n这是一段用于亮/暗主题检查的历史版本内容。\n\n- 条目一\n- 条目二"),
                               QStringLiteral("保存"),
                               &version,
                               nullptr,
                               &error),
             qPrintable(error));

    HistoryDialog dialog(docPath, &store);
    dialog.resize(780, 540);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    const QString shotDir = qEnvironmentVariable("QINGMO_KUI_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QDir().mkpath(shotDir);
    }

    QByteArray lightQss;
    for (const QString& id : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(id);
        dialog.setTheme(theme);
        QCoreApplication::processEvents();
        const QByteArray qss = dialog.styleSheet().toUtf8();
        QVERIFY(!qss.isEmpty());
        QVERIFY2(qss.contains(theme.windowBg.name(QColor::HexRgb).toUtf8()),
                 qPrintable(QStringLiteral("%1 缺少主题窗口背景色").arg(id)));
        if (id == QStringLiteral("simple")) {
            lightQss = qss;
        } else {
            QVERIFY(qss != lightQss);
        }
        const QPixmap shot = dialog.grab();
        QVERIFY(!shot.isNull());
        QVERIFY(shot.width() > 0 && shot.height() > 0);
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(QStringLiteral("history_%1.png").arg(id));
            QVERIFY2(shot.save(path), qPrintable(path));
        }
    }
}

void TestKnowledgeUi::historyDialogActionFailurePaths()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    HistoryStore store(temp.filePath(QStringLiteral("history/failure.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    const QString docPath = temp.filePath(QStringLiteral("failure-note.md"));
    HistoryVersion version;
    QVERIFY2(store.saveVersion(docPath, QStringLiteral("# 历史正文\n\n用于失败路径验证"),
                               QStringLiteral("保存"), &version, nullptr, &error),
             qPrintable(error));

    HistoryDialog dialog(docPath, &store);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();
    auto* statusLabel = dialog.findChild<QLabel*>(QStringLiteral("HistoryStatusLabel"));
    QVERIFY(statusLabel != nullptr);

    // 无效 id 恢复失败：返回 false 且显示错误色调
    QVERIFY(!dialog.restoreVersion(0));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(!statusLabel->text().isEmpty());
    QVERIFY(!dialog.restoreVersion(987654321));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));

    // 无效 id 删除失败：版本数量保持不变
    QVERIFY(!dialog.deleteVersion(0, false));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(!dialog.deleteVersion(987654321, false));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QCOMPARE(store.versionCount(docPath), 1);

    // 有效版本恢复只发信号，不直接修改存储或文件
    QSignalSpy restoreSpy(&dialog, &HistoryDialog::restoreRequested);
    QVERIFY(restoreSpy.isValid());
    QVERIFY(dialog.restoreVersion(version.id));
    QCOMPARE(restoreSpy.count(), 1);
    QCOMPARE(restoreSpy.at(0).at(0).toLongLong(), version.id);
    QCOMPARE(restoreSpy.at(0).at(1).toString(),
             QStringLiteral("# 历史正文\n\n用于失败路径验证"));
    QCOMPARE(store.versionCount(docPath), 1);

    // 重复清空：第一次返回删除数，第二次返回 0 且保持空态
    QCOMPARE(dialog.clearHistory(false), 1);
    QCoreApplication::processEvents();
    QCOMPARE(store.versionCount(docPath), 0);
    QCOMPARE(dialog.selectedVersionId(), 0);
    QCOMPARE(dialog.clearHistory(false), 0);
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("info"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已清空 0")));

    // 有内容时 Esc 同样关闭对话框
    HistoryVersion second;
    QVERIFY2(store.saveVersion(docPath, QStringLiteral("第二版正文"), QStringLiteral("保存"),
                               &second, nullptr, &error),
             qPrintable(error));
    HistoryDialog escDialog(docPath, &store);
    escDialog.show();
    QTRY_VERIFY(escDialog.isVisible());
    QCoreApplication::processEvents();
    QCOMPARE(escDialog.selectedVersionId(), second.id);
    QTest::keyClick(&escDialog, Qt::Key_Escape);
    QTRY_VERIFY(!escDialog.isVisible());
    QCOMPARE(escDialog.result(), int(QDialog::Rejected));

    // store 为空指针的失败路径
    HistoryDialog nullDialog(docPath, nullptr);
    auto* nullStatus = nullDialog.findChild<QLabel*>(QStringLiteral("HistoryStatusLabel"));
    QVERIFY(nullStatus != nullptr);
    QVERIFY(!nullDialog.restoreVersion(1));
    QCOMPARE(nullStatus->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(!nullDialog.deleteVersion(1, false));
    QCOMPARE(nullStatus->property("tone").toString(), QStringLiteral("error"));
    QCOMPARE(nullDialog.clearHistory(false), -1);
    QCOMPARE(nullStatus->property("tone").toString(), QStringLiteral("error"));

    // 未保存文档（空路径）清空返回 -1 并提示错误
    HistoryDialog untitledDialog(QString(), &store);
    auto* untitledStatus = untitledDialog.findChild<QLabel*>(QStringLiteral("HistoryStatusLabel"));
    QVERIFY(untitledStatus != nullptr);
    QCOMPARE(untitledDialog.clearHistory(false), -1);
    QCOMPARE(untitledStatus->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(untitledStatus->text().contains(QStringLiteral("无法清空")));
}

void TestKnowledgeUi::historyDialogPaletteFallbackRefresh()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    HistoryStore store(temp.filePath(QStringLiteral("history/palette.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    const QString docPath = temp.filePath(QStringLiteral("palette-note.md"));
    HistoryVersion version;
    QVERIFY2(store.saveVersion(docPath, QStringLiteral("调色板回退预览"), QStringLiteral("保存"),
                               &version, nullptr, &error),
             qPrintable(error));

    // 未显式 setTheme 时应从控件调色板推导样式，并随 PaletteChange 刷新
    HistoryDialog dialog(docPath, &store);
    QVERIFY(!dialog.styleSheet().isEmpty());

    QPalette dark = dialog.palette();
    dark.setColor(QPalette::Window, QColor(QStringLiteral("#101418")));
    dark.setColor(QPalette::Base, QColor(QStringLiteral("#161b22")));
    dark.setColor(QPalette::Text, QColor(QStringLiteral("#e6edf3")));
    dark.setColor(QPalette::WindowText, QColor(QStringLiteral("#e6edf3")));
    dark.setColor(QPalette::Highlight, QColor(QStringLiteral("#58a6ff")));
    dark.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#0d1117")));
    dialog.setPalette(dark);
    QCoreApplication::processEvents();
    QCOMPARE(dialog.palette().color(QPalette::Window).name(), QStringLiteral("#101418"));
    const QString darkQss = dialog.styleSheet();
    QVERIFY2(darkQss.contains(QStringLiteral("#101418"), Qt::CaseInsensitive),
             qPrintable(darkQss));

    QPalette light = dialog.palette();
    light.setColor(QPalette::Window, QColor(QStringLiteral("#fafafa")));
    light.setColor(QPalette::Base, QColor(QStringLiteral("#ffffff")));
    light.setColor(QPalette::Text, QColor(QStringLiteral("#1f2328")));
    light.setColor(QPalette::WindowText, QColor(QStringLiteral("#1f2328")));
    light.setColor(QPalette::Highlight, QColor(QStringLiteral("#0969da")));
    light.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#ffffff")));
    dialog.setPalette(light);
    QCoreApplication::processEvents();
    const QString lightQss = dialog.styleSheet();
    QVERIFY2(lightQss.contains(QStringLiteral("#fafafa"), Qt::CaseInsensitive),
             qPrintable(lightQss));
    QVERIFY(lightQss != darkQss);
}

void TestKnowledgeUi::mainWindowHistorySnapshotAndRestore()
{
    const QString appDataBase = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QVERIFY(!appDataBase.isEmpty());
    const QString expectedDb = QDir(appDataBase).filePath(QStringLiteral("history/history.sqlite"));
    const QString defaultDb = HistoryStore::defaultDatabasePath();
    QVERIFY(!defaultDb.isEmpty());
    // HistoryStore 使用 AppDataLocation（macOS 忽略 XDG_DATA_HOME，走 ~/Library/Application Support）；
    // 断言与 QStandardPaths 一致，同时保留 Linux 下 XDG_DATA_HOME 隔离验证。
    QCOMPARE(defaultDb, expectedDb);
#if defined(Q_OS_LINUX)
    QVERIFY2(defaultDb.startsWith(m_dataDir.path()), qPrintable(defaultDb));
#endif
    // 若测试新建了历史目录则结束时清理，避免在真实用户目录留下测试数据。
    const QString historyDir = QFileInfo(defaultDb).absolutePath();
    const bool cleanupHistoryDir = !QFileInfo::exists(historyDir);
    QScopeGuard historyCleanup([&]() {
        if (!cleanupHistoryDir) {
            return;
        }
        QDir(historyDir).removeRecursively();
        QDir().rmdir(appDataBase);
        QDir().rmdir(QFileInfo(appDataBase).absolutePath());
    });

    QTemporaryDir docs;
    QVERIFY(docs.isValid());
    const QString docPath = docs.filePath(QStringLiteral("history-note.md"));
    {
        QFile file(docPath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QStringLiteral("# 初始文档\n\n初始正文\n").toUtf8());
        file.close();
    }

    MainWindow window;
    window.openFile(docPath);
    QCoreApplication::processEvents();
    auto* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QCOMPARE(tab->filePath(), QFileInfo(docPath).absoluteFilePath());

    QAction* saveAction = nullptr;
    QAction* historyAction = nullptr;
    QAction* paletteAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (!action) {
            continue;
        }
        if (action->text() == QStringLiteral("保存")) {
            saveAction = action;
        } else if (action->text() == QStringLiteral("历史版本…")) {
            historyAction = action;
        } else if (action->text() == QStringLiteral("命令面板")) {
            paletteAction = action;
        }
    }
    QVERIFY(saveAction != nullptr);
    QVERIFY(historyAction != nullptr);
    QCOMPARE(historyAction->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+H")));

    // 动作位于“文件”菜单
    bool historyInFileMenu = false;
    auto* menuBar = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(menuBar != nullptr);
    for (QAction* menuAction : menuBar->actions()) {
        if (menuAction->text() == QStringLiteral("文件") && menuAction->menu()) {
            historyInFileMenu = menuAction->menu()->actions().contains(historyAction);
        }
    }
    QVERIFY(historyInFileMenu);

    // 命令面板自动收集菜单动作，应包含“历史版本…”
    QVERIFY(paletteAction != nullptr);
    paletteAction->trigger();
    QCoreApplication::processEvents();
    auto* palette = window.findChild<QWidget*>(QStringLiteral("CommandPalette"));
    QVERIFY(palette != nullptr);
    auto* paletteList = palette->findChild<QListWidget*>(QStringLiteral("CommandPaletteList"));
    QVERIFY(paletteList != nullptr);
    bool paletteHasHistory = false;
    for (int row = 0; row < paletteList->count(); ++row) {
        if (paletteList->item(row)->text().contains(QStringLiteral("历史版本…"))) {
            paletteHasHistory = true;
            break;
        }
    }
    QVERIFY(paletteHasHistory);
    palette->close();
    QCoreApplication::processEvents();

    const QString content1 = QStringLiteral("# 第一版\n\n第一版正文");
    const QString content2 = QStringLiteral("# 第二版\n\n第二版正文");

    tab->setTextFromDraft(content1, 0);
    QVERIFY(tab->isModified());
    saveAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isModified(), 3000);
    {
        QFile saved(docPath);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(saved.readAll()), content1);
    }

    tab->setTextFromDraft(content2, 0);
    QVERIFY(tab->isModified());
    saveAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isModified(), 3000);

    // 内容未变化的再次保存应被 HistoryStore 去重
    saveAction->trigger();
    QCoreApplication::processEvents();

    HistoryStore check(defaultDb);
    QString error;
    QVERIFY2(check.open(&error), qPrintable(error));
    const QVector<HistoryVersion> timeline = check.versions(docPath, 0, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(timeline.size(), 2);
    QCOMPARE(timeline.at(0).label, QStringLiteral("保存"));
    QCOMPARE(timeline.at(1).label, QStringLiteral("保存"));
    HistoryVersion latest;
    QVERIFY2(check.readVersion(timeline.at(0).id, &latest, &error), qPrintable(error));
    QCOMPARE(latest.content, content2);
    HistoryVersion older;
    QVERIFY2(check.readVersion(timeline.at(1).id, &older, &error), qPrintable(error));
    QCOMPARE(older.content, content1);
    check.close();

    // 通过“历史版本…”动作打开对话框并恢复最早版本
    QTimer driver;
    driver.setInterval(50);
    int attempts = 0;
    bool clickedRestore = false;
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        ++attempts;
        auto* dialog = qobject_cast<HistoryDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            if (attempts > 80) {
                if (QWidget* modal = QApplication::activeModalWidget()) {
                    modal->close();
                }
                driver.stop();
            }
            return;
        }
        auto* list = dialog->findChild<QListWidget*>(QStringLiteral("HistoryList"));
        auto* restoreButton = dialog->findChild<QPushButton*>(QStringLiteral("HistoryRestoreButton"));
        if (!list || !restoreButton) {
            if (QWidget* modal = QApplication::activeModalWidget()) {
                modal->close();
            }
            driver.stop();
            return;
        }
        if (list->count() >= 2) {
            list->setCurrentRow(list->count() - 1);
        }
        restoreButton->click();
        clickedRestore = true;
        driver.stop();
    });
    driver.start();
    QTimer::singleShot(4000, &window, []() {
        if (QWidget* modal = QApplication::activeModalWidget()) {
            modal->close();
        }
    });
    historyAction->trigger();
    driver.stop();
    QVERIFY(clickedRestore);

    QTRY_COMPARE_WITH_TIMEOUT(tab->editor()->toPlainText(), content1, 3000);
    QVERIFY(tab->isModified());
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("已恢复历史版本")));
    {
        // 恢复不直接写盘，磁盘仍是第二版
        QFile onDisk(docPath);
        QVERIFY(onDisk.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(onDisk.readAll()), content2);
    }

    // 恢复后保存会新增第三版快照
    saveAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isModified(), 3000);
    HistoryStore check2(defaultDb);
    QVERIFY2(check2.open(&error), qPrintable(error));
    QCOMPARE(check2.versionCount(docPath), 3);
    check2.close();
}

void TestKnowledgeUi::mainWindowHistoryDialogAppliesTheme()
{
    QTemporaryDir docs;
    QVERIFY(docs.isValid());
    const QString docPath = docs.filePath(QStringLiteral("theme-history.md"));
    {
        QFile file(docPath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QStringLiteral("# 初始\n\n初始正文\n").toUtf8());
        file.close();
    }

    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openFile(docPath);
    QCoreApplication::processEvents();
    auto* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    QCOMPARE(tab->filePath(), QFileInfo(docPath).absoluteFilePath());

    QAction* saveAction = nullptr;
    QAction* historyAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (!action) {
            continue;
        }
        if (action->text() == QStringLiteral("保存")) {
            saveAction = action;
        } else if (action->text() == QStringLiteral("历史版本…")) {
            historyAction = action;
        }
    }
    QVERIFY(saveAction != nullptr);
    QVERIFY(historyAction != nullptr);

    // 通过主窗口保存流程产生两条历史版本。
    tab->setTextFromDraft(QStringLiteral("# 第一版\n\n主题历史正文一"), 0);
    saveAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isModified(), 3000);
    tab->setTextFromDraft(QStringLiteral("# 第二版\n\n主题历史正文二"), 0);
    saveAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isModified(), 3000);

    auto findThemeAction = [&window](const QString& id) -> QAction* {
        for (QAction* action : window.findChildren<QAction*>()) {
            if (action && action->data().toString() == id) {
                return action;
            }
        }
        return nullptr;
    };
    auto colorNear = [](const QColor& a, const QColor& b, int tolerance = 2) {
        return qAbs(a.red() - b.red()) <= tolerance && qAbs(a.green() - b.green()) <= tolerance
            && qAbs(a.blue() - b.blue()) <= tolerance;
    };
    const QString shotDir = qEnvironmentVariable("QINGMO_KUI_SHOTS_DIR");

    // 真实 MainWindow::showHistory 流程（exec 模态）分别在亮/暗主题下抓像素验证绘制结果。
    for (const QString& id : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        QAction* themeAction = findThemeAction(id);
        QVERIFY2(themeAction != nullptr, qPrintable(id));
        themeAction->trigger();
        QCoreApplication::processEvents();
        QTest::qWait(30);

        bool opened = false;
        QColor surfaceColor;
        QColor previewColor;
        QTimer driver;
        driver.setInterval(20);
        int attempts = 0;
        QObject::connect(&driver, &QTimer::timeout, [&]() {
            auto* dialog = qobject_cast<HistoryDialog*>(QApplication::activeModalWidget());
            if (!dialog) {
                if (++attempts > 150) {
                    if (QWidget* modal = QApplication::activeModalWidget()) {
                        modal->close();
                    }
                    driver.stop();
                }
                return;
            }
            if (++attempts < 4) {
                return;
            }
            opened = true;
            QPixmap dialogShot = dialog->grab();
            if (QWidget* surface = dialog->findChild<QWidget*>(QStringLiteral("HistorySurface"))) {
                const QPixmap shot = surface->grab();
                const QImage img = shot.toImage();
                if (!img.isNull() && img.width() > 12 && img.height() > 12) {
                    // 左上角 8px 位于 HistorySurface 外边距内，不覆盖任何子控件。
                    surfaceColor = img.pixelColor(8, 8);
                }
            }
            if (auto* preview = dialog->findChild<QPlainTextEdit*>(QStringLiteral("HistoryPreview"))) {
                if (QWidget* viewport = preview->viewport()) {
                    const QPixmap shot = viewport->grab();
                    const QImage img = shot.toImage();
                    if (!img.isNull() && img.width() > 12 && img.height() > 12) {
                        previewColor = img.pixelColor(img.width() / 2, img.height() - 8);
                    }
                }
            }
            if (!shotDir.isEmpty() && !dialogShot.isNull()) {
                QDir().mkpath(shotDir);
                dialogShot.save(QDir(shotDir).filePath(
                    QStringLiteral("history_mainwindow_%1.png").arg(id)));
            }
            driver.stop();
            dialog->reject();
        });
        driver.start();
        historyAction->trigger();
        driver.stop();
        QVERIFY2(opened, qPrintable(QStringLiteral("主题 %1 未弹出历史版本对话框").arg(id)));

        const Theme theme = makeThemeById(id);
        QVERIFY2(colorNear(surfaceColor, theme.windowBg),
                 qPrintable(QStringLiteral("主题 %1 HistorySurface 背景=%2 期望=%3")
                                .arg(id, surfaceColor.name(), theme.windowBg.name())));
        QVERIFY2(colorNear(previewColor, theme.editorBg),
                 qPrintable(QStringLiteral("主题 %1 HistoryPreview 背景=%2 期望=%3")
                                .arg(id, previewColor.name(), theme.editorBg.name())));
    }
    qApp->setStyleSheet(QString());
}

void TestKnowledgeUi::searchPanelEnhancementsOffscreen()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto writeFile = [&dir](const QString& name, const QString& content) {
        QDir().mkpath(QFileInfo(dir.filePath(name)).absolutePath());
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        const QByteArray bytes = content.toUtf8();
        return file.write(bytes) == bytes.size();
    };
    QVERIFY(writeFile(QStringLiteral("qt.md"),
                      QStringLiteral("---\ntags: [qt, 笔记]\n---\nhello <b>Qt</b> & 高亮\n")));
    QVERIFY(writeFile(QStringLiteral("docs.md"),
                      QStringLiteral("---\ntags: [docs]\n---\nhello 文档\n")));

    SearchPanel panel;
    panel.setHistoryFilePath(m_dataDir.filePath(QStringLiteral("search_history.json")));
    panel.resize(320, 560);
    panel.setRootPath(dir.path());
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    auto* tagEdit = panel.findChild<QLineEdit*>(QStringLiteral("SearchTagFilter"));
    auto* tagMode = panel.findChild<QComboBox*>(QStringLiteral("SearchTagMode"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("SearchResults"));
    auto* historyButton = panel.findChild<QPushButton*>(QStringLiteral("SearchHistoryButton"));
    auto* menu = panel.findChild<QMenu*>(QStringLiteral("SearchHistoryMenu"));
    QVERIFY(edit != nullptr);
    QVERIFY(tagEdit != nullptr);
    QVERIFY(tagMode != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(historyButton != nullptr);
    QVERIFY(menu != nullptr);
    QVERIFY(edit->completer() != nullptr);

    edit->setText(QStringLiteral("hello"));
    tagEdit->setText(QStringLiteral("qt"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 5000);
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(),
             QDir::cleanPath(QFileInfo(dir.filePath(QStringLiteral("qt.md"))).absoluteFilePath()));
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole + 2).toString(),
             QStringLiteral("hello <b>Qt</b> & 高亮"));
    QCOMPARE(panel.searchHistory().size(), 1);
    QCOMPARE(panel.searchHistory().first(), QStringLiteral("hello"));

    // 查询语法 + OR 模式
    tagEdit->clear();
    tagMode->setCurrentIndex(1);
    edit->setText(QStringLiteral("tag:qt tag:docs"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 2, 5000);

    const QString shotDir = qEnvironmentVariable("QINGMO_KNOW_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(shotDir));
    }
    const QString originalStyle = qApp->styleSheet();
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        panel.clearDarkThemeOverride();
        QCoreApplication::processEvents();
        QCOMPARE(panel.isDarkTheme(), theme.dark);
        const QPixmap shot = panel.grab();
        QVERIFY(!shot.isNull());
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("knowledge_search_%1.png").arg(themeId));
            QVERIFY2(shot.save(path), qPrintable(path));
        }
    }
    qApp->setStyleSheet(originalStyle);
    panel.clearDarkThemeOverride();
    QCoreApplication::processEvents();
}

void TestKnowledgeUi::flashcardDialogEnhancementsOffscreen()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const qint64 now = QDateTime(QDate(2026, 12, 17), QTime(10, 0)).toMSecsSinceEpoch();
    const qint64 dayMs = 86400000LL;
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));
    store.setDailyLimits(2, 100);
    for (int i = 1; i <= 12; ++i) {
        store.recordReview(QStringLiteral("hist-%1").arg(i), i % 4,
                           now - (1 + (i % 5)) * dayMs);
    }
    QVERIFY(store.save());

    QVector<FlashcardItem> cards;
    auto addCard = [&cards](const QString& id,
                            const QString& file,
                            const QStringList& tags,
                            const QString& q,
                            const QString& a) {
        FlashcardItem item;
        item.id = id;
        item.filePath = file;
        item.tags = tags;
        item.question = q;
        item.answer = a;
        cards.append(item);
    };
    addCard(QStringLiteral("k1"), QStringLiteral("/notes/qt.md"),
            {QStringLiteral("qt")}, QStringLiteral("什么是间隔重复？"),
            QStringLiteral("按遗忘曲线安排复习。"));
    addCard(QStringLiteral("k2"), QStringLiteral("/notes/qt.md"),
            {QStringLiteral("qt")}, QStringLiteral("闪卡如何评分？"),
            QStringLiteral("忘记 / 困难 / 一般 / 简单。"));
    addCard(QStringLiteral("k3"), QStringLiteral("/notes/docs/a.md"),
            {QStringLiteral("docs")}, QStringLiteral("CSV 导出编码？"),
            QStringLiteral("UTF-8 BOM。"));

    FlashcardDialog dialog(cards, &store, nullptr, now);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* deckSelector = dialog.findChild<QComboBox*>(QStringLiteral("FlashcardDeckSelector"));
    auto* heatmap = dialog.findChild<FlashcardHeatmapWidget*>(QStringLiteral("FlashcardHeatmap"));
    auto* stats = dialog.findChild<QLabel*>(QStringLiteral("FlashcardDailyStatsLabel"));
    auto* importButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardImportCsvButton"));
    auto* exportButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardExportCsvButton"));
    QVERIFY(deckSelector != nullptr);
    QVERIFY(heatmap != nullptr);
    QVERIFY(stats != nullptr);
    QVERIFY(importButton != nullptr);
    QVERIFY(exportButton != nullptr);
    QVERIFY(!deckSelector->accessibleName().isEmpty());
    QVERIFY(!heatmap->accessibleName().isEmpty());
    QVERIFY(deckSelector->findData(QStringLiteral("tag:qt")) >= 0);
    QCOMPARE(dialog.decks().first().cardCount, 3);
    QVERIFY(stats->text().contains(QStringLiteral("今日已复习")));
    QVERIFY(stats->text().contains(QStringLiteral("剩余新卡")));

    QVERIFY(dialog.setDeck(QStringLiteral("tag:qt")));
    auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
    QCOMPARE(progress->text(), QStringLiteral("待复习 2 张"));

    const QString csvPath = temp.filePath(QStringLiteral("qt.csv"));
    QString error;
    QVERIFY2(dialog.exportCsvToFile(csvPath, &error), qPrintable(error));
    QFile csvFile(csvPath);
    QVERIFY(csvFile.open(QIODevice::ReadOnly));
    const QByteArray csvBytes = csvFile.readAll();
    csvFile.close();
    QVERIFY(csvBytes.startsWith(QByteArray::fromHex("EFBBBF")));
    const FlashcardCsvImportResult parsed =
        FlashcardStore::importCsv(csvBytes, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY(parsed.ok);
    QCOMPARE(parsed.imported, 2);

    // 达到上限：新卡 2 张全部复习后完成，不消耗其他卡片
    auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
    auto* good = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
    for (int i = 0; i < 2; ++i) {
        QTest::mouseClick(showAnswer, Qt::LeftButton);
        QTest::mouseClick(good, Qt::LeftButton);
    }
    auto* finished = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
    auto* hint = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedHintLabel"));
    QVERIFY(finished->isVisible());
    QCOMPARE(finished->text(), QStringLiteral("今日复习完成"));
    QVERIFY(hint->text().contains(QStringLiteral("今日已完成")));
    QCOMPARE(dialog.reviewedCount(), 2);
    QVERIFY(!store.states().contains(QStringLiteral("k3")));

    const QString shotDir = qEnvironmentVariable("QINGMO_KNOW_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(shotDir));
    }
    const QString originalStyle = qApp->styleSheet();
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        dialog.setDarkTheme(theme.dark);
        QCoreApplication::processEvents();
        const QPixmap shot = dialog.grab();
        QVERIFY(!shot.isNull());
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("knowledge_flashcards_%1.png").arg(themeId));
            QVERIFY2(shot.save(path), qPrintable(path));
        }
    }
    qApp->setStyleSheet(originalStyle);
    QCoreApplication::processEvents();
}

void TestKnowledgeUi::templateDialogEnhancementsOffscreen()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    TemplateStore store(temp.filePath(QStringLiteral("templates.json")));
    SnippetTemplate cursorTpl;
    cursorTpl.name = QStringLiteral("光标模板");
    cursorTpl.category = QStringLiteral("模板");
    cursorTpl.content = QStringLiteral("## {{title}}\n{{cursor}}\n内容：{{selection}}");
    QVERIFY(store.add(&cursorTpl));
    SnippetTemplate wrapTpl;
    wrapTpl.name = QStringLiteral("引用包裹");
    wrapTpl.category = QStringLiteral("模板");
    wrapTpl.content = QStringLiteral("> {{selection}}");
    QVERIFY(store.add(&wrapTpl));
    QVERIFY(store.save());

    TemplateDialog dialog(&store);
    dialog.setSourceDocument(QStringLiteral("知识库周报"),
                             QStringLiteral("# 周报\n\n- 完成搜索增强\n- 完成闪卡增强"));
    dialog.setEditorSelection(QStringLiteral("需要引用的段落"));
    dialog.refresh();
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* saveDocButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateSaveDocumentButton"));
    auto* wrapButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateWrapSelectionButton"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(list != nullptr);
    QVERIFY(saveDocButton != nullptr);
    QVERIFY(wrapButton != nullptr);
    QVERIFY(status != nullptr);
    QVERIFY(saveDocButton->isEnabled());
    QVERIFY(!saveDocButton->accessibleName().isEmpty());
    QVERIFY(!wrapButton->accessibleName().isEmpty());

    // 当前文档另存为模板
    QTest::mouseClick(saveDocButton, Qt::LeftButton);
    bool saved = false;
    for (const SnippetTemplate& item : store.all()) {
        if (item.name == QStringLiteral("知识库周报")) {
            saved = true;
            QCOMPARE(item.content, QStringLiteral("# 周报\n\n- 完成搜索增强\n- 完成闪卡增强"));
        }
    }
    QVERIFY(saved);
    QCOMPARE(status->property("tone").toString(), QStringLiteral("info"));

    // 选区包裹
    int wrapRow = -1;
    for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->text() == QStringLiteral("引用包裹")) {
            wrapRow = row;
            break;
        }
    }
    QVERIFY(wrapRow >= 0);
    list->setCurrentRow(wrapRow);
    QSignalSpy wrapSpy(&dialog, &TemplateDialog::wrapSelectionRequested);
    const ExpandedTemplate preview = dialog.expandCurrentTemplate(QStringLiteral("预览"));
    QCOMPARE(preview.text, QStringLiteral("> 预览"));
    QTest::mouseClick(wrapButton, Qt::LeftButton);
    QCOMPARE(wrapSpy.count(), 1);
    QCOMPARE(wrapSpy.at(0).at(0).toString(), QStringLiteral("> 需要引用的段落"));
    QCOMPARE(dialog.result(), int(QDialog::Accepted));

    // 截图（亮/暗）
    TemplateDialog shotDialog(&store);
    shotDialog.setSourceDocument(QStringLiteral("周报"), QStringLiteral("# 周报\n\n正文"));
    shotDialog.setEditorSelection(QStringLiteral("选区"));
    shotDialog.refresh();
    shotDialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shotDialog));
    const QString shotDir = qEnvironmentVariable("QINGMO_KNOW_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(shotDir));
    }
    const QString originalStyle = qApp->styleSheet();
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        QCoreApplication::processEvents();
        const QPixmap shot = shotDialog.grab();
        QVERIFY(!shot.isNull());
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("knowledge_templates_%1.png").arg(themeId));
            QVERIFY2(shot.save(path), qPrintable(path));
        }
    }
    qApp->setStyleSheet(originalStyle);
    QCoreApplication::processEvents();
}

QTEST_MAIN(TestKnowledgeUi)
#include "test_knowledgeui.moc"
