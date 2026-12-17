// QingMo - 数据库多视图保存/切换与视图导出单元测试（offscreen）
#include "knowledge/databaseviewstore.h"
#include "knowledge/workspaceindex.h"
#include "theme.h"
#include "ui/databaseviewdialog.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

#include <algorithm>
#include <memory>

using namespace qingmo;

namespace {

const QString kBuiltInName = QStringLiteral("全部笔记");

bool writeTextFile(const QString& path, const QString& content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray bytes = content.toUtf8();
    const bool ok = file.write(bytes) == bytes.size();
    file.close();
    return ok;
}

QString readUtf8File(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

struct Fixture {
    QTemporaryDir dir;
    std::unique_ptr<WorkspaceIndex> index;
    WorkspaceSnapshot snapshot;
    QString alphaPath;
    QString betaPath;
    QString gammaPath;
    QString specialPath;
};

/**
 * 构造工作区 Markdown 笔记（front matter / 标签 / 自定义字段 / 反向链接），
 * 并用 WorkspaceIndex 生成真实快照。
 */
bool buildFixture(Fixture& fixture)
{
    if (!fixture.dir.isValid()) {
        return false;
    }
    const QString root = fixture.dir.path();
    fixture.alphaPath = QDir(root).filePath(QStringLiteral("alpha.md"));
    fixture.betaPath = QDir(root).filePath(QStringLiteral("beta.md"));
    fixture.gammaPath = QDir(root).filePath(QStringLiteral("gamma.md"));
    fixture.specialPath = QDir(root).filePath(QStringLiteral("special.md"));

    const QString alpha =
        QStringLiteral("---\n"
                       "title: Alpha 笔记\n"
                       "tags: [qt, c++]\n"
                       "status: 进行中\n"
                       "author: Kai\n"
                       "---\n\n"
                       "# Alpha 笔记\n\n"
                       "链接到 [[Beta 笔记]] 与 [[Gamma 文档]]。\n");
    const QString beta =
        QStringLiteral("---\n"
                       "title: Beta 笔记\n"
                       "tags: [qt]\n"
                       "priority: 高\n"
                       "status: 待办\n"
                       "---\n\n"
                       "# Beta 笔记\n\n"
                       "引用 [[Alpha 笔记]]。\n");
    const QString gamma =
        QStringLiteral("---\n"
                       "title: Gamma 文档\n"
                       "tags: [知识库]\n"
                       "---\n\n"
                       "# Gamma 文档\n\n"
                       "知识库索引说明。\n");
    const QString special =
        QStringLiteral("---\n"
                       "title: 含逗号, \"引号\" 与中文\n"
                       "tags: [知识库]\n"
                       "remark: 备注,含\"引号\"与|竖线\n"
                       "---\n\n"
                       "# 含逗号, \"引号\" 与中文\n");

    if (!writeTextFile(fixture.alphaPath, alpha)
        || !writeTextFile(fixture.betaPath, beta)
        || !writeTextFile(fixture.gammaPath, gamma)
        || !writeTextFile(fixture.specialPath, special)) {
        return false;
    }

    fixture.index.reset(new WorkspaceIndex(root));
    fixture.snapshot = fixture.index->snapshot();
    return fixture.snapshot.notes.size() == 4;
}

QTreeWidget* treeOf(DatabaseViewDialog& dialog)
{
    return dialog.findChild<QTreeWidget*>(QStringLiteral("DatabaseTree"));
}

QComboBox* viewSelectorOf(DatabaseViewDialog& dialog)
{
    return dialog.findChild<QComboBox*>(QStringLiteral("DatabaseViewSelector"));
}

QLineEdit* searchEditOf(DatabaseViewDialog& dialog)
{
    return dialog.findChild<QLineEdit*>(QStringLiteral("DatabaseSearch"));
}

QComboBox* tagFilterOf(DatabaseViewDialog& dialog)
{
    return dialog.findChild<QComboBox*>(QStringLiteral("DatabaseTagFilter"));
}

QStringList noteTitles(QTreeWidget* tree)
{
    QStringList titles;
    if (!tree) {
        return titles;
    }
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree->topLevelItem(i);
        if (item && !item->data(0, Qt::UserRole).toString().isEmpty()) {
            titles.append(item->text(0));
        }
    }
    return titles;
}

int columnByTitle(QTreeWidget* tree, const QString& title)
{
    if (!tree || !tree->headerItem()) {
        return -1;
    }
    for (int column = 0; column < tree->columnCount(); ++column) {
        if (tree->headerItem()->text(column) == title) {
            return column;
        }
    }
    return -1;
}

QAction* columnAction(QMenu* menu, const QString& name)
{
    if (!menu) {
        return nullptr;
    }
    const QList<QAction*> actions = menu->actions();
    for (QAction* action : actions) {
        if (action->data().toString() == name) {
            return action;
        }
    }
    return nullptr;
}

/** 从树中按显示顺序收集标题与字数列数值。 */
QVector<QPair<QString, int>> visibleTitleWords(QTreeWidget* tree)
{
    QVector<QPair<QString, int>> result;
    if (!tree) {
        return result;
    }
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree->topLevelItem(i);
        if (!item || item->data(0, Qt::UserRole).toString().isEmpty()) {
            continue;
        }
        result.append(qMakePair(item->text(0), item->text(2).toInt()));
    }
    return result;
}

/** 测试用 RFC 4180 CSV 解析器（支持引号、转义引号、字段内逗号与换行）。 */
QVector<QStringList> parseCsv(const QString& text, bool* ok)
{
    QVector<QStringList> rows;
    QStringList row;
    QString field;
    bool inQuotes = false;
    bool fieldStarted = false;
    const int len = text.size();
    int i = 0;
    while (i < len) {
        const QChar ch = text.at(i);
        if (inQuotes) {
            if (ch == QLatin1Char('"')) {
                if (i + 1 < len && text.at(i + 1) == QLatin1Char('"')) {
                    field.append(QLatin1Char('"'));
                    i += 2;
                } else {
                    inQuotes = false;
                    ++i;
                }
            } else {
                field.append(ch);
                ++i;
            }
            continue;
        }
        if (ch == QLatin1Char('"') && !fieldStarted) {
            inQuotes = true;
            fieldStarted = true;
            ++i;
            continue;
        }
        if (ch == QLatin1Char(',')) {
            row.append(field);
            field.clear();
            fieldStarted = false;
            ++i;
            continue;
        }
        if (ch == QLatin1Char('\r') && i + 1 < len && text.at(i + 1) == QLatin1Char('\n')) {
            row.append(field);
            field.clear();
            fieldStarted = false;
            rows.append(row);
            row.clear();
            i += 2;
            continue;
        }
        if (ch == QLatin1Char('\n')) {
            row.append(field);
            field.clear();
            fieldStarted = false;
            rows.append(row);
            row.clear();
            ++i;
            continue;
        }
        field.append(ch);
        fieldStarted = true;
        ++i;
    }
    if (inQuotes) {
        if (ok) {
            *ok = false;
        }
        return QVector<QStringList>();
    }
    if (fieldStarted || !field.isEmpty() || !row.isEmpty()) {
        row.append(field);
        rows.append(row);
    }
    if (ok) {
        *ok = true;
    }
    return rows;
}

QStringList headerTexts(QTreeWidget* tree)
{
    QStringList headers;
    if (!tree || !tree->headerItem()) {
        return headers;
    }
    for (int column = 0; column < tree->columnCount(); ++column) {
        headers.append(tree->headerItem()->text(column));
    }
    return headers;
}

/** 记录控件在对话框坐标系中的矩形，用于布局越界/重叠断言。 */
QRect rectInDialog(QWidget* widget, QWidget* dialog)
{
    return QRect(widget->mapTo(dialog, QPoint(0, 0)), widget->size());
}

} // namespace

class TestDbView : public QObject
{
    Q_OBJECT

private slots:
    void multiViewSaveSwitchAndRestart();
    void pendingChangesCrudAndDestructorPersist();
    void updateCurrentViewPersists();
    void corruptAndMissingStoreFallback();
    void exportCsvFilteredEscaped();
    void exportMarkdownTable();
    void exportEmptyAndErrorHandling();
    void suggestedExportFileName();
    void screenshotsAndLayout();
};

void TestDbView::multiViewSaveSwitchAndRestart()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());
    const QString storePath = storeDir.filePath(QStringLiteral("database/views.json"));

    DatabaseViewStore store(storePath);
    QString v1Id;
    QString v2Id;

    {
        DatabaseViewDialog dialog(&store);
        QCOMPARE(dialog.objectName(), QStringLiteral("DatabaseViewDialog"));
        QCOMPARE(dialog.width(), 920);
        QCOMPARE(dialog.height(), 560);
        QCOMPARE(dialog.currentViewName(), kBuiltInName);
        QVERIFY(dialog.currentViewId().isEmpty());

        auto* selector = viewSelectorOf(dialog);
        auto* search = searchEditOf(dialog);
        auto* tags = tagFilterOf(dialog);
        auto* tree = treeOf(dialog);
        auto* nameEdit = dialog.findChild<QLineEdit*>(QStringLiteral("DatabaseViewNameEdit"));
        auto* saveAsButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseSaveAsViewButton"));
        auto* saveButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseSaveViewButton"));
        auto* renameButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseRenameViewButton"));
        auto* deleteButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseDeleteViewButton"));
        auto* defaultButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseDefaultViewButton"));
        auto* badge = dialog.findChild<QLabel*>(QStringLiteral("DatabaseDefaultBadge"));
        auto* columnMenu = dialog.findChild<QMenu*>(QStringLiteral("DatabaseColumnMenu"));
        auto* columnButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseColumnButton"));
        auto* exportButton = dialog.findChild<QPushButton*>(QStringLiteral("DatabaseExportButton"));
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("DatabaseStatusLabel"));
        QVERIFY(selector != nullptr);
        QVERIFY(search != nullptr);
        QVERIFY(tags != nullptr);
        QVERIFY(tree != nullptr);
        QVERIFY(nameEdit != nullptr);
        QVERIFY(saveAsButton != nullptr);
        QVERIFY(saveButton != nullptr);
        QVERIFY(renameButton != nullptr);
        QVERIFY(deleteButton != nullptr);
        QVERIFY(defaultButton != nullptr);
        QVERIFY(badge != nullptr);
        QVERIFY(columnMenu != nullptr);
        QVERIFY(columnButton != nullptr);
        QVERIFY(exportButton != nullptr);
        QVERIFY(status != nullptr);

        // 初始：仅内置“全部笔记”，默认标记显示，自定义视图操作禁用
        QCOMPARE(selector->count(), 1);
        QCOMPARE(selector->currentText(), kBuiltInName);
        QVERIFY(!badge->isHidden());
        QVERIFY(!saveButton->isEnabled());
        QVERIFY(!renameButton->isEnabled());
        QVERIFY(!deleteButton->isEnabled());
        QVERIFY(!defaultButton->isEnabled());

        dialog.setSnapshot(&fixture.snapshot);
        QCOMPARE(tree->topLevelItemCount(), 4);
        const QStringList initialHeaders = headerTexts(tree);
        QCOMPARE(initialHeaders.size(), 10);
        QCOMPARE(initialHeaders.mid(6),
                 QStringList({QStringLiteral("author"), QStringLiteral("priority"),
                              QStringLiteral("remark"), QStringLiteral("status")}));
        const int statusColumn = columnByTitle(tree, QStringLiteral("status"));
        QVERIFY(statusColumn >= 6);

        // 配置视图一：标签 qt、隐藏 status 列、按字数降序
        tags->setCurrentIndex(tags->findText(QStringLiteral("qt")));
        QAction* statusAction = columnAction(columnMenu, QStringLiteral("status"));
        QVERIFY(statusAction != nullptr);
        QVERIFY(statusAction->isCheckable());
        statusAction->setChecked(false);
        QVERIFY(tree->isColumnHidden(statusColumn));
        tree->sortByColumn(2, Qt::DescendingOrder);
        QCOMPARE(tree->header()->sortIndicatorSection(), 2);
        QCOMPARE(tree->header()->sortIndicatorOrder(), Qt::DescendingOrder);

        nameEdit->setText(QStringLiteral("Qt 视图"));
        saveAsButton->click();
        QCOMPARE(selector->count(), 2);
        QCOMPARE(selector->currentText(), QStringLiteral("Qt 视图"));
        QVERIFY(nameEdit->text().isEmpty());
        v1Id = dialog.currentViewId();
        QVERIFY(!v1Id.isEmpty());
        QVERIFY(QFileInfo::exists(storePath));

        DatabaseViewStore disk(storePath);
        QVERIFY(disk.load());
        QCOMPARE(disk.views().size(), 1);
        const DatabaseViewConfig* v1 = disk.findByName(QStringLiteral("Qt 视图"));
        QVERIFY(v1 != nullptr);
        QCOMPARE(v1->tags, QStringList({QStringLiteral("qt")}));
        QCOMPARE(v1->sortColumn, QStringLiteral("words"));
        QCOMPARE(v1->sortDirection, DatabaseViewSortDirection::Descending);
        QVERIFY(!v1->visibleCustomColumns.contains(QStringLiteral("status")));
        QVERIFY(v1->visibleCustomColumns.contains(QStringLiteral("author")));
        QCOMPARE(disk.defaultViewId(), v1->id);
        QVERIFY(!badge->isHidden()); // 首个视图自动成为默认
        QVERIFY(saveButton->isEnabled());
        QVERIFY(renameButton->isEnabled());
        QVERIFY(deleteButton->isEnabled());
        QVERIFY(!defaultButton->isEnabled()); // 已是默认

        // 当前视图筛选与排序结果：qt 标签两篇，按字数降序
        QCOMPARE(noteTitles(tree).size(), 2);
        QVERIFY(noteTitles(tree).contains(QStringLiteral("Alpha 笔记")));
        QVERIFY(noteTitles(tree).contains(QStringLiteral("Beta 笔记")));
        QVector<QPair<QString, int>> ordered = visibleTitleWords(tree);
        QCOMPARE(ordered.size(), 2);
        QVERIFY(ordered.at(0).second >= ordered.at(1).second);

        // 重名提示（内置视图名与已有视图名）
        QString error;
        QVERIFY(!dialog.saveCurrentViewAs(QStringLiteral("全部笔记"), &error));
        QVERIFY(error.contains(QStringLiteral("已存在")));
        nameEdit->setText(QStringLiteral("Qt 视图"));
        saveAsButton->click();
        QCOMPARE(selector->count(), 2);
        QVERIFY(status->text().contains(QStringLiteral("已存在")));
        QVERIFY(!dialog.saveCurrentViewAs(QStringLiteral(""), &error));
        QVERIFY(!error.isEmpty());

        // 配置视图二：搜索 Gamma、显示全部列、按标题升序
        tags->setCurrentIndex(0);
        search->setText(QStringLiteral("Gamma"));
        statusAction->setChecked(true);
        QVERIFY(!tree->isColumnHidden(statusColumn));
        tree->sortByColumn(0, Qt::AscendingOrder);
        QVERIFY(dialog.saveCurrentViewAs(QStringLiteral("知识库视图"), &error));
        v2Id = dialog.currentViewId();
        QVERIFY(!v2Id.isEmpty());
        QVERIFY(v2Id != v1Id);
        QCOMPARE(selector->count(), 3);
        QCOMPARE(selector->currentText(), QStringLiteral("知识库视图"));
        QVERIFY(badge->isHidden()); // 默认仍是视图一
        QVERIFY(defaultButton->isEnabled());
        QCOMPARE(store.views().size(), 2);
        QCOMPARE(store.defaultViewId(), v1Id);

        // 通过下拉框切换回视图一：搜索、标签、排序指示、列可见性同步
        selector->setCurrentIndex(selector->findText(QStringLiteral("Qt 视图")));
        QCOMPARE(dialog.currentViewId(), v1Id);
        QCOMPARE(dialog.currentViewName(), QStringLiteral("Qt 视图"));
        QCOMPARE(search->text(), QString());
        QCOMPARE(tags->currentData().toString(), QStringLiteral("qt"));
        QCOMPARE(tree->header()->sortIndicatorSection(), 2);
        QCOMPARE(tree->header()->sortIndicatorOrder(), Qt::DescendingOrder);
        QVERIFY(tree->isColumnHidden(statusColumn));
        QVERIFY(!badge->isHidden());
        QCOMPARE(noteTitles(tree).size(), 2);

        // 通过公开 API 切换视图二：应用搜索与列可见性
        QVERIFY(dialog.switchToView(v2Id, &error));
        QCOMPARE(selector->currentText(), QStringLiteral("知识库视图"));
        QCOMPARE(search->text(), QStringLiteral("Gamma"));
        QCOMPARE(tags->currentData().toString(), QString());
        QCOMPARE(tree->header()->sortIndicatorSection(), 0);
        QCOMPARE(tree->header()->sortIndicatorOrder(), Qt::AscendingOrder);
        QVERIFY(!tree->isColumnHidden(statusColumn));
        QCOMPARE(noteTitles(tree), QStringList({QStringLiteral("Gamma 文档")}));
        QVERIFY(badge->isHidden()); // 默认视图仍是视图一，切换不改变默认

        // 设为默认并关闭（重启后恢复默认视图）
        QVERIFY(dialog.setCurrentViewAsDefault(&error));
        QCOMPARE(store.defaultViewId(), v2Id);
        QVERIFY(!defaultButton->isEnabled());
        dialog.close();
    }

    // 重启：同一 Store 路径的新 Store + 新对话框恢复 default 视图
    DatabaseViewStore store2(storePath);
    {
        DatabaseViewDialog dialog2(&store2);
        QCOMPARE(store2.views().size(), 2);
        auto* selector = viewSelectorOf(dialog2);
        auto* search = searchEditOf(dialog2);
        auto* tags = tagFilterOf(dialog2);
        auto* tree = treeOf(dialog2);
        auto* badge = dialog2.findChild<QLabel*>(QStringLiteral("DatabaseDefaultBadge"));
        QVERIFY(selector != nullptr);
        QVERIFY(search != nullptr);
        QVERIFY(tags != nullptr);
        QVERIFY(tree != nullptr);
        QVERIFY(badge != nullptr);

        QCOMPARE(selector->currentText(), QStringLiteral("知识库视图"));
        QCOMPARE(dialog2.currentViewId(), v2Id);
        QCOMPARE(search->text(), QStringLiteral("Gamma"));
        QVERIFY(!badge->isHidden());
        dialog2.setSnapshot(&fixture.snapshot);
        QCOMPARE(noteTitles(tree), QStringList({QStringLiteral("Gamma 文档")}));
        const int statusColumn = columnByTitle(tree, QStringLiteral("status"));
        QVERIFY(statusColumn >= 6);
        QVERIFY(!tree->isColumnHidden(statusColumn));

        // 切换回视图一：筛选/排序/隐藏列全部恢复
        selector->setCurrentIndex(selector->findText(QStringLiteral("Qt 视图")));
        QCOMPARE(dialog2.currentViewId(), v1Id);
        QCOMPARE(search->text(), QString());
        QCOMPARE(tags->currentData().toString(), QStringLiteral("qt"));
        QCOMPARE(tree->header()->sortIndicatorSection(), 2);
        QCOMPARE(tree->header()->sortIndicatorOrder(), Qt::DescendingOrder);
        QVERIFY(tree->isColumnHidden(statusColumn));
        QCOMPARE(noteTitles(tree).size(), 2);

        // 切回内置“全部笔记”：重置筛选、排序与列可见性
        selector->setCurrentIndex(0);
        QVERIFY(dialog2.currentViewId().isEmpty());
        QCOMPARE(dialog2.currentViewName(), kBuiltInName);
        QCOMPARE(search->text(), QString());
        QCOMPARE(tags->currentData().toString(), QString());
        QCOMPARE(tree->header()->sortIndicatorSection(), 0);
        QCOMPARE(tree->header()->sortIndicatorOrder(), Qt::AscendingOrder);
        QVERIFY(!tree->isColumnHidden(statusColumn));
        QCOMPARE(noteTitles(tree).size(), 4);
        QVERIFY(badge->isHidden()); // 默认视图是用户视图，内置视图不再是默认
    }
}

void TestDbView::pendingChangesCrudAndDestructorPersist()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());
    const QString storePath = storeDir.filePath(QStringLiteral("views.json"));

    QString viewAId;
    QString viewBId;
    {
        DatabaseViewStore store(storePath);
        DatabaseViewDialog dialog(&store);
        dialog.setSnapshot(&fixture.snapshot);
        auto* search = searchEditOf(dialog);
        auto* tree = treeOf(dialog);
        auto* selector = viewSelectorOf(dialog);
        QVERIFY(search && tree && selector);

        // 视图 A：Alpha + 按字数降序
        search->setText(QStringLiteral("Alpha"));
        tree->sortByColumn(2, Qt::DescendingOrder);
        QString error;
        QVERIFY(dialog.saveCurrentViewAs(QStringLiteral("视图A"), &error));
        viewAId = dialog.currentViewId();

        // 视图 B：Beta
        search->setText(QStringLiteral("Beta"));
        tree->sortByColumn(0, Qt::AscendingOrder);
        QVERIFY(dialog.saveCurrentViewAs(QStringLiteral("视图B"), &error));
        viewBId = dialog.currentViewId();
        QVERIFY(viewAId != viewBId);

        // 切回 A，修改筛选但不显式保存，再切换到 B → 自动持久化 A 的修改
        QVERIFY(dialog.switchToView(viewAId, &error));
        QCOMPARE(search->text(), QStringLiteral("Alpha"));
        search->setText(QStringLiteral("Gamma"));
        QVERIFY(!search->text().isEmpty());
        QVERIFY(dialog.switchToView(viewBId, &error));

        DatabaseViewStore reloaded(storePath);
        QVERIFY(reloaded.load());
        const DatabaseViewConfig* aReloaded = reloaded.find(viewAId);
        QVERIFY(aReloaded != nullptr);
        QCOMPARE(aReloaded->filterText, QStringLiteral("Gamma"));
        const DatabaseViewConfig* bReloaded = reloaded.find(viewBId);
        QVERIFY(bReloaded != nullptr);
        QCOMPARE(bReloaded->filterText, QStringLiteral("Beta"));

        // 修改 B 后直接关闭对话框（Esc/关闭按钮语义）→ done() 持久化
        search->setText(QStringLiteral("Beta 笔记"));
        dialog.reject();
        DatabaseViewStore afterClose(storePath);
        QVERIFY(afterClose.load());
        QCOMPARE(afterClose.find(viewBId)->filterText, QStringLiteral("Beta 笔记"));
    }

    // 重命名 / 重名 / 内置保护 / 删除与默认回退
    DatabaseViewStore store2(storePath);
    {
        DatabaseViewDialog dialog(&store2);
        dialog.setSnapshot(&fixture.snapshot);
        auto* selector = viewSelectorOf(dialog);
        auto* search = searchEditOf(dialog);
        auto* tree = treeOf(dialog);
        QVERIFY(selector && search && tree);

        // 启动恢复默认（视图 A 是首个视图默认）
        QCOMPARE(selector->currentText(), QStringLiteral("视图A"));
        QCOMPARE(search->text(), QStringLiteral("Gamma"));

        QString error;
        QVERIFY(!dialog.renameCurrentView(QStringLiteral("视图B"), &error));
        QVERIFY(error.contains(QStringLiteral("已存在")));
        QVERIFY(!dialog.renameCurrentView(QStringLiteral("全部笔记"), &error));
        QVERIFY(error.contains(QStringLiteral("已存在")));
        QVERIFY(!dialog.renameCurrentView(QStringLiteral("   "), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(dialog.renameCurrentView(QStringLiteral("视图A-改名"), &error));
        QCOMPARE(selector->currentText(), QStringLiteral("视图A-改名"));
        DatabaseViewStore renamedDisk(storePath);
        QVERIFY(renamedDisk.load());
        QVERIFY(renamedDisk.find(viewAId) != nullptr);
        QCOMPARE(renamedDisk.find(viewAId)->name, QStringLiteral("视图A-改名"));

        // 内置视图不可重命名/删除/设为默认/更新
        QVERIFY(dialog.switchToView(QString(), &error));
        QVERIFY(dialog.currentViewId().isEmpty());
        QVERIFY(!dialog.renameCurrentView(QStringLiteral("新名字"), &error));
        QVERIFY(!dialog.deleteCurrentView(&error));
        QVERIFY(!dialog.setCurrentViewAsDefault(&error));
        QVERIFY(!dialog.updateCurrentView(&error));
        QVERIFY(selector->currentText() == kBuiltInName);

        // 删除默认视图 A：Store 语义回退到剩余首个视图 B 并应用其配置
        QVERIFY(dialog.switchToView(viewAId, &error));
        QVERIFY(dialog.deleteCurrentView(&error));
        QCOMPARE(selector->count(), 2);
        QCOMPARE(selector->currentText(), QStringLiteral("视图B"));
        QCOMPARE(dialog.currentViewId(), viewBId);
        QCOMPARE(search->text(), QStringLiteral("Beta 笔记"));
        QCOMPARE(noteTitles(tree), QStringList({QStringLiteral("Beta 笔记")}));
        {
            DatabaseViewStore afterDelete(storePath);
            QVERIFY(afterDelete.load());
            QCOMPARE(afterDelete.views().size(), 1);
            QCOMPARE(afterDelete.views().first().id, viewBId);
            QCOMPARE(afterDelete.defaultViewId(), viewBId);
        }

        // 设为默认（重复设为默认仍成功并落盘）
        QVERIFY(dialog.setCurrentViewAsDefault(&error));

        // 删除唯一剩余自定义视图 → 回到内置视图，默认清空
        QVERIFY(dialog.deleteCurrentView(&error));
        QCOMPARE(selector->count(), 1);
        QCOMPARE(selector->currentText(), kBuiltInName);
        QVERIFY(dialog.currentViewId().isEmpty());
        QCOMPARE(search->text(), QString());
        QCOMPARE(noteTitles(tree).size(), 4);
        {
            DatabaseViewStore afterDeleteAll(storePath);
            QVERIFY(afterDeleteAll.load());
            QVERIFY(afterDeleteAll.views().isEmpty());
            QVERIFY(afterDeleteAll.defaultViewId().isEmpty());
        }
        QVERIFY(!dialog.switchToView(QStringLiteral("not-exist"), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(dialog.currentViewId(), QString());
    }

    // 析构时自动持久化：保存视图后修改筛选，不调用 close 直接离开作用域
    const QString storePath3 = storeDir.filePath(QStringLiteral("destructor/views.json"));
    {
        DatabaseViewStore store3(storePath3);
        {
            DatabaseViewDialog dialog(&store3);
            dialog.setSnapshot(&fixture.snapshot);
            QString error;
            QVERIFY(dialog.saveCurrentViewAs(QStringLiteral("析构视图"), &error));
            searchEditOf(dialog)->setText(QStringLiteral("Special-不匹配"));
            searchEditOf(dialog)->setText(QStringLiteral("Gamma"));
        }
        DatabaseViewStore disk3(storePath3);
        QVERIFY(disk3.load());
        QCOMPARE(disk3.views().size(), 1);
        QCOMPARE(disk3.views().first().filterText, QStringLiteral("Gamma"));
    }
    {
        DatabaseViewStore store4(storePath3);
        DatabaseViewDialog dialog(&store4);
        dialog.setSnapshot(&fixture.snapshot);
        QCOMPARE(viewSelectorOf(dialog)->currentText(), QStringLiteral("析构视图"));
        QCOMPARE(searchEditOf(dialog)->text(), QStringLiteral("Gamma"));
        QCOMPARE(noteTitles(treeOf(dialog)), QStringList({QStringLiteral("Gamma 文档")}));
    }
}

void TestDbView::updateCurrentViewPersists()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());
    const QString storePath = storeDir.filePath(QStringLiteral("views.json"));

    QString viewId;
    {
        DatabaseViewStore store(storePath);
        DatabaseViewDialog dialog(&store);
        dialog.setSnapshot(&fixture.snapshot);
        auto* search = searchEditOf(dialog);
        auto* tree = treeOf(dialog);
        auto* columnMenu = dialog.findChild<QMenu*>(QStringLiteral("DatabaseColumnMenu"));
        QVERIFY(search && tree && columnMenu);

        search->setText(QStringLiteral("Alpha"));
        tree->sortByColumn(2, Qt::DescendingOrder);
        QString error;
        QVERIFY2(dialog.saveCurrentViewAs(QStringLiteral("更新前"), &error), qPrintable(error));
        viewId = dialog.currentViewId();
        QVERIFY(!viewId.isEmpty());

        // 修改筛选、排序与列可见性后通过公开接口更新当前视图
        search->setText(QStringLiteral("Beta"));
        QAction* statusAction = columnAction(columnMenu, QStringLiteral("status"));
        QVERIFY(statusAction != nullptr);
        statusAction->setChecked(false);
        tree->sortByColumn(0, Qt::AscendingOrder);
        QVERIFY2(dialog.updateCurrentView(&error), qPrintable(error));
        QVERIFY(error.isEmpty());

        DatabaseViewStore disk(storePath);
        QVERIFY(disk.load());
        const DatabaseViewConfig* updated = disk.find(viewId);
        QVERIFY(updated != nullptr);
        QCOMPARE(updated->name, QStringLiteral("更新前"));
        QCOMPARE(updated->filterText, QStringLiteral("Beta"));
        QCOMPARE(updated->sortColumn, QStringLiteral("title"));
        QCOMPARE(updated->sortDirection, DatabaseViewSortDirection::Ascending);
        QVERIFY(!updated->visibleCustomColumns.contains(QStringLiteral("status")));
        QVERIFY(updated->visibleCustomColumns.contains(QStringLiteral("author")));
        dialog.close();
    }

    // 重启后恢复更新后的筛选、排序与隐藏列
    DatabaseViewStore store2(storePath);
    {
        DatabaseViewDialog dialog(&store2);
        dialog.setSnapshot(&fixture.snapshot);
        QCOMPARE(viewSelectorOf(dialog)->currentText(), QStringLiteral("更新前"));
        QCOMPARE(searchEditOf(dialog)->text(), QStringLiteral("Beta"));
        QCOMPARE(noteTitles(treeOf(dialog)), QStringList({QStringLiteral("Beta 笔记")}));
        const int statusColumn = columnByTitle(treeOf(dialog), QStringLiteral("status"));
        QVERIFY(statusColumn >= 6);
        QVERIFY(treeOf(dialog)->isColumnHidden(statusColumn));
    }
}

void TestDbView::corruptAndMissingStoreFallback()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());

    // 损坏 JSON：安全回退到“全部笔记”，状态栏提示错误，不崩溃
    const QString corruptPath = storeDir.filePath(QStringLiteral("corrupt.json"));
    QVERIFY(writeTextFile(corruptPath, QStringLiteral("{ this is not valid json ]")));
    {
        DatabaseViewStore store(corruptPath);
        DatabaseViewDialog dialog(&store);
        dialog.setSnapshot(&fixture.snapshot);
        auto* selector = viewSelectorOf(dialog);
        auto* tree = treeOf(dialog);
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("DatabaseStatusLabel"));
        QVERIFY(selector && tree && status);
        QCOMPARE(selector->count(), 1);
        QCOMPARE(selector->currentText(), kBuiltInName);
        QVERIFY(dialog.currentViewId().isEmpty());
        QVERIFY(store.views().isEmpty());
        QVERIFY(!status->text().isEmpty());
        QVERIFY(status->text().contains(QStringLiteral("回退")));
        QCOMPARE(noteTitles(tree).size(), 4);
        const int statusColumn = columnByTitle(tree, QStringLiteral("status"));
        QVERIFY(statusColumn >= 6);
        QVERIFY(!tree->isColumnHidden(statusColumn));
        QVERIFY(!dialog.findChild<QPushButton*>(QStringLiteral("DatabaseSaveViewButton"))->isEnabled());
    }

    // Store 文件不存在：静默回退，不提示噪声，不主动写盘
    const QString missingPath = storeDir.filePath(QStringLiteral("missing/views.json"));
    {
        DatabaseViewStore store(missingPath);
        DatabaseViewDialog dialog(&store);
        dialog.setSnapshot(&fixture.snapshot);
        auto* selector = viewSelectorOf(dialog);
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("DatabaseStatusLabel"));
        QVERIFY(selector && status);
        QCOMPARE(selector->count(), 1);
        QCOMPARE(selector->currentText(), kBuiltInName);
        QVERIFY(status->text().isEmpty());
        QVERIFY(!QFileInfo::exists(missingPath));
        dialog.close();
        QVERIFY(!QFileInfo::exists(missingPath));
    }

    // 版本不符/空数组文件也按 Store 语义回退
    const QString emptyViewsPath = storeDir.filePath(QStringLiteral("empty-views.json"));
    QVERIFY(writeTextFile(emptyViewsPath,
                          QStringLiteral("{\"version\":1,\"defaultViewId\":\"\",\"views\":[]}")));
    {
        DatabaseViewStore store(emptyViewsPath);
        DatabaseViewDialog dialog(&store);
        dialog.setSnapshot(&fixture.snapshot);
        QCOMPARE(viewSelectorOf(dialog)->count(), 1);
        QCOMPARE(viewSelectorOf(dialog)->currentText(), kBuiltInName);
        QVERIFY(dialog.currentViewId().isEmpty());
    }
}

void TestDbView::exportCsvFilteredEscaped()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    // 增加一条含换行/引号/逗号的多行笔记（内存快照，便于测试 CSV 引号内换行）
    WorkspaceSnapshot snap = fixture.snapshot;
    const QString multiPath = QDir(fixture.dir.path()).filePath(QStringLiteral("multi.md"));
    NoteMeta multi;
    multi.path = multiPath;
    multi.title = QStringLiteral("多行\n标题,含\"引号\"");
    multi.tags = QStringList({QStringLiteral("qt")});
    multi.wordCount = 999;
    multi.modifiedMs = QDateTime::fromString(QStringLiteral("2026-01-02 03:04"),
                                             QStringLiteral("yyyy-MM-dd HH:mm"))
                            .toMSecsSinceEpoch();
    multi.frontMatter.insert(QStringLiteral("remark"), QStringLiteral("第一行\n第二行,含\"引号\""));
    multi.frontMatter.insert(QStringLiteral("status"), QStringLiteral("多行状态"));
    multi.frontMatter.insert(QStringLiteral("author"), QStringLiteral("作者,甲"));
    snap.notes.insert(multiPath, multi);

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());
    DatabaseViewStore store(storeDir.filePath(QStringLiteral("views.json")));
    DatabaseViewDialog dialog(&store);
    dialog.setSnapshot(&snap);

    auto* search = searchEditOf(dialog);
    auto* tree = treeOf(dialog);
    auto* columnMenu = dialog.findChild<QMenu*>(QStringLiteral("DatabaseColumnMenu"));
    QVERIFY(search && tree && columnMenu);
    QVERIFY(columnByTitle(tree, QStringLiteral("status")) >= 0);
    QVERIFY(columnByTitle(tree, QStringLiteral("remark")) >= 0);

    // 当前视图：搜索“引号”，隐藏 status 列，按字数降序，保存为“导出视图”
    search->setText(QStringLiteral("引号"));
    QAction* statusAction = columnAction(columnMenu, QStringLiteral("status"));
    QVERIFY(statusAction != nullptr);
    statusAction->setChecked(false);
    tree->sortByColumn(2, Qt::DescendingOrder);
    QString error;
    QVERIFY2(dialog.saveCurrentViewAs(QStringLiteral("导出视图"), &error), qPrintable(error));

    const QString csvPath = QDir(storeDir.path()).filePath(QStringLiteral("out.csv"));
    QVERIFY2(dialog.exportCurrentView(csvPath, QStringLiteral("csv"), &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(csvPath));

    const QByteArray bytes = readBytes(csvPath);
    QVERIFY(bytes.size() > 3);
    QCOMPARE(bytes.left(3), QByteArray("\xEF\xBB\xBF", 3));
    const QString text = QString::fromUtf8(bytes.mid(3));
    QVERIFY(text.contains(QStringLiteral("标题,标签,字数,修改时间,反链数,路径,author,priority,remark\r\n")));
    QVERIFY(text.contains(QStringLiteral("\"\"引号\"\"")));

    bool parseOk = false;
    const QVector<QStringList> rows = parseCsv(text, &parseOk);
    QVERIFY(parseOk);
    QCOMPARE(rows.size(), 3); // 表头 + 2 条筛选结果
    const QStringList expectedHeaders = {
        QStringLiteral("标题"), QStringLiteral("标签"), QStringLiteral("字数"),
        QStringLiteral("修改时间"), QStringLiteral("反链数"), QStringLiteral("路径"),
        QStringLiteral("author"), QStringLiteral("priority"), QStringLiteral("remark")
    };
    QCOMPARE(rows.at(0), expectedHeaders);
    QVERIFY(!rows.at(0).contains(QStringLiteral("status")));

    for (int i = 1; i < rows.size(); ++i) {
        QCOMPARE(rows.at(i).size(), expectedHeaders.size());
    }
    // 按字数降序：多行笔记（999）在前，特殊字符笔记在后
    QCOMPARE(rows.at(1).at(0), QStringLiteral("多行\n标题,含\"引号\""));
    QCOMPARE(rows.at(1).at(2), QStringLiteral("999"));
    QCOMPARE(rows.at(1).at(6), QStringLiteral("作者,甲"));
    QCOMPARE(rows.at(1).at(8), QStringLiteral("第一行\n第二行,含\"引号\""));
    QCOMPARE(rows.at(2).at(0), QStringLiteral("含逗号, \"引号\" 与中文"));
    QCOMPARE(rows.at(2).at(1), QStringLiteral("知识库"));
    QCOMPARE(rows.at(2).at(8), QStringLiteral("备注,含\"引号\"与|竖线"));
    QVERIFY(rows.at(1).at(2).toInt() > rows.at(2).at(2).toInt());

    // 确认未导出被过滤掉的笔记（Beta/Gamma/Alpha）
    for (int i = 1; i < rows.size(); ++i) {
        QVERIFY(!rows.at(i).at(0).contains(QStringLiteral("Alpha")));
        QVERIFY(!rows.at(i).at(0).contains(QStringLiteral("Beta")));
        QVERIFY(!rows.at(i).at(0).contains(QStringLiteral("Gamma")));
    }

    // 导出格式大小写不敏感
    const QString csvPathUpper = QDir(storeDir.path()).filePath(QStringLiteral("out-upper.CSV"));
    QVERIFY(dialog.exportCurrentView(csvPathUpper, QStringLiteral("CSV"), &error));
    QCOMPARE(readBytes(csvPathUpper).left(3), QByteArray("\xEF\xBB\xBF", 3));
}

void TestDbView::exportMarkdownTable()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    WorkspaceSnapshot snap = fixture.snapshot;
    const QString multiPath = QDir(fixture.dir.path()).filePath(QStringLiteral("multi.md"));
    NoteMeta multi;
    multi.path = multiPath;
    multi.title = QStringLiteral("多行\n标题,含\"引号\"");
    multi.tags = QStringList({QStringLiteral("qt")});
    multi.wordCount = 999;
    multi.frontMatter.insert(QStringLiteral("remark"), QStringLiteral("第一行\n第二行,含\"引号\""));
    multi.frontMatter.insert(QStringLiteral("status"), QStringLiteral("多行状态"));
    snap.notes.insert(multiPath, multi);

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    DatabaseViewStore store(tempDir.filePath(QStringLiteral("views.json")));
    DatabaseViewDialog dialog(&store);
    dialog.setSnapshot(&snap);

    auto* search = searchEditOf(dialog);
    auto* tree = treeOf(dialog);
    auto* columnMenu = dialog.findChild<QMenu*>(QStringLiteral("DatabaseColumnMenu"));
    QVERIFY(search && tree && columnMenu);

    search->setText(QStringLiteral("引号"));
    QAction* statusAction = columnAction(columnMenu, QStringLiteral("status"));
    QVERIFY(statusAction != nullptr);
    statusAction->setChecked(false);
    tree->sortByColumn(2, Qt::DescendingOrder);
    QString error;
    QVERIFY2(dialog.saveCurrentViewAs(QStringLiteral("Markdown 视图"), &error), qPrintable(error));

    const QString mdPath = QDir(tempDir.path()).filePath(QStringLiteral("out.md"));
    QVERIFY2(dialog.exportCurrentView(mdPath, QStringLiteral("md"), &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QString md = readUtf8File(mdPath);
    QVERIFY(!md.isEmpty());
    QVERIFY(!md.startsWith(QChar(0xFEFF)));

    // 标题含视图名与日期
    QVERIFY(md.contains(QStringLiteral("# Markdown 视图")));
    QVERIFY(md.contains(QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"))));
    QVERIFY(md.contains(QStringLiteral("共 2 篇笔记")));

    // 表头与对齐（字数列、反链数右对齐）
    QVERIFY(md.contains(QStringLiteral("| 标题 | 标签 | 字数 | 修改时间 | 反链数 | 路径 | "
                                       "author | priority | remark |\n")));
    QVERIFY(md.contains(QStringLiteral("| --- | --- | ---: | --- | ---: | --- | --- | --- | --- |\n")));
    QVERIFY(!md.contains(QStringLiteral("| status |")));

    // 单元格转义：换行 -> <br>，竖线 -> \|
    QVERIFY(md.contains(QStringLiteral("多行<br>标题,含\"引号\"")));
    QVERIFY(md.contains(QStringLiteral("第一行<br>第二行,含\"引号\"")));
    QVERIFY(md.contains(QStringLiteral("备注,含\"引号\"与\\|竖线")));

    // 行顺序与排序结果一致：多行笔记（999 字）在特殊字符笔记之前
    const int multiPos = md.indexOf(QStringLiteral("多行<br>标题"));
    const int specialPos = md.indexOf(QStringLiteral("含逗号, \"引号\" 与中文"));
    QVERIFY(multiPos > 0);
    QVERIFY(specialPos > 0);
    QVERIFY(multiPos < specialPos);
    const int multiWordsPos = md.indexOf(QStringLiteral("| 999 |"));
    QVERIFY(multiWordsPos > 0);
    QVERIFY(multiWordsPos < specialPos);

    // 统计表格数据行数（以 "| " 开头且非表头/分隔行）
    int dataRows = 0;
    const QStringList lines = md.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        if (line.startsWith(QStringLiteral("| ")) && !line.startsWith(QStringLiteral("| ---"))
            && !line.startsWith(QStringLiteral("| 标题"))) {
            ++dataRows;
        }
    }
    QCOMPARE(dataRows, 2);

    // "markdown" 别名同样可用
    const QString mdPath2 = QDir(tempDir.path()).filePath(QStringLiteral("out2.markdown"));
    QVERIFY(dialog.exportCurrentView(mdPath2, QStringLiteral("markdown"), &error));
    QVERIFY(readUtf8File(mdPath2).contains(QStringLiteral("# Markdown 视图")));
}

void TestDbView::exportEmptyAndErrorHandling()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    DatabaseViewStore store(tempDir.filePath(QStringLiteral("views.json")));
    DatabaseViewDialog dialog(&store);
    dialog.setSnapshot(&fixture.snapshot);
    auto* search = searchEditOf(dialog);
    auto* tree = treeOf(dialog);
    QVERIFY(search && tree);

    // 空结果：仍导出表头，不二次确认
    search->setText(QStringLiteral("绝对不存在的关键词XYZ"));
    QCOMPARE(tree->topLevelItemCount(), 1); // 只有占位行
    QVERIFY(noteTitles(tree).isEmpty());

    QString error;
    const QString csvPath = QDir(tempDir.path()).filePath(QStringLiteral("empty.csv"));
    QVERIFY2(dialog.exportCurrentView(csvPath, QStringLiteral("csv"), &error), qPrintable(error));
    const QByteArray bytes = readBytes(csvPath);
    QCOMPARE(bytes.left(3), QByteArray("\xEF\xBB\xBF", 3));
    bool parseOk = false;
    const QVector<QStringList> csvRows = parseCsv(QString::fromUtf8(bytes.mid(3)), &parseOk);
    QVERIFY(parseOk);
    QCOMPARE(csvRows.size(), 1);
    QCOMPARE(csvRows.first().first(), QStringLiteral("标题"));
    QVERIFY(csvRows.first().contains(QStringLiteral("路径")));

    const QString mdPath = QDir(tempDir.path()).filePath(QStringLiteral("empty.md"));
    QVERIFY2(dialog.exportCurrentView(mdPath, QStringLiteral("md"), &error), qPrintable(error));
    const QString md = readUtf8File(mdPath);
    QVERIFY(md.contains(QStringLiteral("共 0 篇笔记")));
    QVERIFY(md.contains(QStringLiteral("| 标题 | 标签 |")));
    QVERIFY(!md.contains(QStringLiteral("| Alpha 笔记 |")));

    // 空路径 / 不支持格式 / 写入失败（父目录不存在、目标是目录）
    QVERIFY(!dialog.exportCurrentView(QString(), QStringLiteral("csv"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!dialog.exportCurrentView(csvPath, QStringLiteral("xlsx"), &error));
    QVERIFY(error.contains(QStringLiteral("不支持")));
    const QString missingDirPath = QDir(tempDir.path()).filePath(QStringLiteral("no-such-dir/out.csv"));
    QVERIFY(!dialog.exportCurrentView(missingDirPath, QStringLiteral("csv"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("导出")) || error.contains(QStringLiteral("写入"))
            || error.contains(QStringLiteral("保存")));
    QVERIFY(!QFileInfo::exists(missingDirPath));
    QVERIFY(!dialog.exportCurrentView(tempDir.path(), QStringLiteral("md"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(QDir(tempDir.path()).exists()); // 目标目录未被破坏
}

void TestDbView::suggestedExportFileName()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());
    DatabaseViewStore store(storeDir.filePath(QStringLiteral("views.json")));
    DatabaseViewDialog dialog(&store);
    dialog.setSnapshot(&fixture.snapshot);

    const QString workspaceName = QFileInfo(fixture.dir.path()).fileName();
    QVERIFY(!workspaceName.isEmpty());
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("csv")),
             workspaceName + QStringLiteral("-全部笔记.csv"));
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("md")),
             workspaceName + QStringLiteral("-全部笔记.md"));
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("markdown")),
             workspaceName + QStringLiteral("-全部笔记.md"));
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("unknown")),
             workspaceName + QStringLiteral("-全部笔记.csv"));

    QString error;
    QVERIFY(dialog.saveCurrentViewAs(QStringLiteral("模型/视图:一"), &error));
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("csv")),
             workspaceName + QStringLiteral("-模型_视图_一.csv"));
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("md")),
             workspaceName + QStringLiteral("-模型_视图_一.md"));

    // 工作区根为空时回退“工作区”
    dialog.setSnapshot(nullptr);
    QVERIFY(dialog.switchToView(QString(), &error));
    QCOMPARE(dialog.suggestedExportFileName(QStringLiteral("csv")),
             QStringLiteral("工作区-全部笔记.csv"));
}

void TestDbView::screenshotsAndLayout()
{
    Fixture fixture;
    QVERIFY2(buildFixture(fixture), "构建工作区夹具失败");

    QTemporaryDir storeDir;
    QVERIFY(storeDir.isValid());
    DatabaseViewStore store(storeDir.filePath(QStringLiteral("views.json")));
    DatabaseViewDialog dialog(&store);
    dialog.setSnapshot(&fixture.snapshot);
    QString error;
    QVERIFY(dialog.saveCurrentViewAs(QStringLiteral("演示视图"), &error));
    dialog.resize(920, 560);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCoreApplication::processEvents();

    // 新增控件可访问性与提示完整，键盘可达
    const QList<QWidget*> interactive = {
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseViewSelector")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseViewNameEdit")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseSaveAsViewButton")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseColumnButton")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseSaveViewButton")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseRenameViewButton")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseDeleteViewButton")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseDefaultViewButton")),
        dialog.findChild<QWidget*>(QStringLiteral("DatabaseExportButton"))
    };
    for (QWidget* widget : interactive) {
        QVERIFY(widget != nullptr);
        QVERIFY2(!widget->accessibleName().isEmpty(),
                 qPrintable(QStringLiteral("%1 accessibleName 为空").arg(widget->objectName())));
        QVERIFY2(!widget->toolTip().isEmpty(),
                 qPrintable(QStringLiteral("%1 toolTip 为空").arg(widget->objectName())));
        QVERIFY(widget->focusPolicy() != Qt::NoFocus);
    }
    auto* badge = dialog.findChild<QLabel*>(QStringLiteral("DatabaseDefaultBadge"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("DatabaseStatusLabel"));
    QVERIFY(badge != nullptr);
    QVERIFY(status != nullptr);
    QVERIFY(!badge->accessibleName().isEmpty());
    QVERIFY(!badge->toolTip().isEmpty());
    QVERIFY(!status->accessibleName().isEmpty());
    QVERIFY(!badge->isHidden()); // 演示视图为默认

    // 布局：所有新控件都在对话框内且同排互不重叠
    const auto fitsInDialog = [&dialog](QWidget* widget) {
        const QRect rect = rectInDialog(widget, &dialog);
        const QRect bounds = dialog.rect();
        return !rect.isEmpty() && bounds.contains(rect);
    };
    for (QWidget* widget : interactive) {
        QVERIFY2(fitsInDialog(widget),
                 qPrintable(QStringLiteral("%1 超出对话框：%2")
                                .arg(widget->objectName(),
                                     QStringLiteral("%1,%2 %3x%4")
                                         .arg(rectInDialog(widget, &dialog).x())
                                         .arg(rectInDialog(widget, &dialog).y())
                                         .arg(rectInDialog(widget, &dialog).width())
                                         .arg(rectInDialog(widget, &dialog).height()))));
    }
    if (QWidget* selector = interactive.at(0)) {
        if (QWidget* nameEdit = interactive.at(1)) {
            QVERIFY(!rectInDialog(selector, &dialog).intersects(rectInDialog(nameEdit, &dialog)));
        }
    }
    for (int i = 3; i < interactive.size(); ++i) {
        for (int j = i + 1; j < interactive.size(); ++j) {
            QWidget* a = interactive.at(i);
            QWidget* b = interactive.at(j);
            if (a->isVisible() && b->isVisible()) {
                QVERIFY2(!rectInDialog(a, &dialog).intersects(rectInDialog(b, &dialog)),
                         qPrintable(QStringLiteral("%1 与 %2 重叠")
                                        .arg(a->objectName(), b->objectName())));
            }
        }
    }
    auto* tree = treeOf(dialog);
    QVERIFY(tree != nullptr);
    QVERIFY(tree->height() >= 200);

    // 离屏截图：亮/暗主题
    QVERIFY(QDir().mkpath(QStringLiteral("/tmp/dbview_shots")));
    QImage lightImage;
    QImage darkImage;
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        dialog.setStyleSheet(theme.appStyleSheet());
        QCoreApplication::processEvents();
        QTest::qWait(60);
        const QPixmap pixmap = dialog.grab();
        QVERIFY(!pixmap.isNull());
        const QString shotPath = QStringLiteral("/tmp/dbview_shots/dbview-%1.png").arg(themeId);
        QVERIFY2(pixmap.save(shotPath),
                 qPrintable(QStringLiteral("保存截图失败：%1").arg(shotPath)));
        QVERIFY(QFileInfo::exists(shotPath));
        if (themeId == QStringLiteral("simple")) {
            lightImage = pixmap.toImage();
        } else {
            darkImage = pixmap.toImage();
        }
    }
    QVERIFY(!lightImage.isNull());
    QVERIFY(!darkImage.isNull());
    // 亮/暗主题截图应明显不同
    int differingSamples = 0;
    for (int y = 0; y < lightImage.height(); y += 40) {
        for (int x = 0; x < lightImage.width(); x += 40) {
            if (lightImage.pixel(x, y) != darkImage.pixel(x, y)) {
                ++differingSamples;
            }
        }
    }
    QVERIFY(differingSamples > 20);

    // 最小尺寸 640x360 下控件仍全部可见且不越界
    dialog.resize(dialog.minimumSize());
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QCOMPARE(dialog.width(), 640);
    QCOMPARE(dialog.height(), 360);
    for (QWidget* widget : interactive) {
        QVERIFY2(widget->isVisible(), qPrintable(widget->objectName()));
        QVERIFY2(fitsInDialog(widget),
                 qPrintable(QStringLiteral("最小尺寸下 %1 越界").arg(widget->objectName())));
    }
    QVERIFY(tree->height() >= 100);
    const QPixmap minPixmap = dialog.grab();
    QVERIFY(!minPixmap.isNull());
    QVERIFY(minPixmap.save(QStringLiteral("/tmp/dbview_shots/dbview-min-ink.png")));
    dialog.close();
}

QTEST_MAIN(TestDbView)
#include "test_dbview.moc"
