// QingMo - 文件夹全文搜索与搜索面板测试（offscreen）
#include "search/foldersearch.h"
#include "theme.h"
#include "ui/searchpanel.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QtTest>

#include <atomic>
#include <memory>

using namespace qingmo;

namespace {

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

bool writeTextFile(const QString& path, const QString& text)
{
    return writeBytes(path, text.toUtf8());
}

QString absPath(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

} // namespace

class TestSearch : public QObject
{
    Q_OBJECT

private slots:
    void literalSearchLineColumnAndFilters();
    void caseInsensitiveAndWholeWord();
    void regexSearchAndInvalidPattern();
    void emptyQueryAndMissingRoot();
    void maxResultsAndMultipleHitsPerLine();
    void binaryOversizeAndEmptySkipped();
    void cancellationStopsSearch();
    void panelSearchAndActivate();
    void panelEmptyResultInvalidRegexAndOptions();
    void panelRapidResearchAndFocus();
    void tagExtractionAndFilterModes();
    void tagQuerySyntaxAndFindRanges();
    void highlightHtmlEscapingAndContrast();
    void searchHistoryPersistenceAndLimits();
    void panelTagHistoryAndHighlightUi();
    void searchPanelThemesAndScreenshot();
};

void TestSearch::literalSearchLineColumnAndFilters()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("a.md")),
                          QStringLiteral("first line\nhello world\n  foo hello hello bar  \nlast\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("sub/b.txt")),
                          QStringLiteral("中文内容 hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("sub/deep/c.markdown")),
                          QStringLiteral("HELLO\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("d.mdown")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("e.mkd")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("ignore.cpp")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral(".hidden.md")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral(".hidden/secret.md")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("node_modules/pkg.md")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("build/out.md")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("dist/d.md")), QStringLiteral("hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("__pycache__/p.md")), QStringLiteral("hello\n")));
    QVERIFY(writeBytes(dir.filePath(QStringLiteral("bin.md")), QByteArray("hello\0world", 11)));

    SearchOptions options;
    options.caseSensitive = true;
    const SearchResult result = searchInFolder(dir.path(), QStringLiteral("hello"), options);

    QVERIFY(result.error.isEmpty());
    QVERIFY(!result.truncated);
    QCOMPARE(result.filesScanned, 5);
    QCOMPARE(result.hits.size(), 6);

    const QString absA = absPath(dir.filePath(QStringLiteral("a.md")));
    const QString absSub = absPath(dir.filePath(QStringLiteral("sub/b.txt")));
    QCOMPARE(result.hits.at(0).filePath, absA);
    QVERIFY(QDir::isAbsolutePath(result.hits.at(0).filePath));
    QCOMPARE(result.hits.at(0).line, 2);
    QCOMPARE(result.hits.at(0).column, 1);
    QCOMPARE(result.hits.at(0).lineText, QStringLiteral("hello world"));

    QCOMPARE(result.hits.at(1).filePath, absA);
    QCOMPARE(result.hits.at(1).line, 3);
    QCOMPARE(result.hits.at(1).column, 7);
    QCOMPARE(result.hits.at(1).lineText, QStringLiteral("foo hello hello bar"));

    QCOMPARE(result.hits.at(2).filePath, absA);
    QCOMPARE(result.hits.at(2).line, 3);
    QCOMPARE(result.hits.at(2).column, 13);

    QCOMPARE(result.hits.at(3).line, 1);
    QVERIFY(result.hits.at(3).filePath.endsWith(QStringLiteral("/d.mdown")));
    QCOMPARE(result.hits.at(4).line, 1);
    QVERIFY(result.hits.at(4).filePath.endsWith(QStringLiteral("/e.mkd")));

    QCOMPARE(result.hits.at(5).filePath, absSub);
    QCOMPARE(result.hits.at(5).line, 1);
    QCOMPARE(result.hits.at(5).column, 6);
    QCOMPARE(result.hits.at(5).lineText, QStringLiteral("中文内容 hello"));
}

void TestSearch::caseInsensitiveAndWholeWord()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("doc.md")),
                          QStringLiteral("cat\nCat\nconcatenate\na cat! here\n_cat\ncats\n")));

    SearchOptions options;
    options.wholeWord = true;
    SearchResult result = searchInFolder(dir.path(), QStringLiteral("cat"), options);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 3);
    QCOMPARE(result.hits.at(0).line, 1);
    QCOMPARE(result.hits.at(0).column, 1);
    QCOMPARE(result.hits.at(1).line, 2);
    QCOMPARE(result.hits.at(1).column, 1);
    QCOMPARE(result.hits.at(2).line, 4);
    QCOMPARE(result.hits.at(2).column, 3);

    SearchOptions caseOptions;
    caseOptions.caseSensitive = true;
    result = searchInFolder(dir.path(), QStringLiteral("Cat"), caseOptions);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 1);
    QCOMPARE(result.hits.at(0).line, 2);
    QCOMPARE(result.hits.at(0).column, 1);
}

void TestSearch::regexSearchAndInvalidPattern()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("r.md")),
                          QStringLiteral("alpha 123\nbeta 456\nCAT dog\ncat dog\n")));

    SearchOptions options;
    options.useRegex = true;
    SearchResult result = searchInFolder(dir.path(), QStringLiteral("[a-z]+ [0-9]+"), options);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 2);
    QCOMPARE(result.hits.at(0).line, 1);
    QCOMPARE(result.hits.at(0).column, 1);
    QCOMPARE(result.hits.at(0).lineText, QStringLiteral("alpha 123"));
    QCOMPARE(result.hits.at(1).line, 2);
    QCOMPARE(result.hits.at(1).column, 1);
    QCOMPARE(result.hits.at(1).lineText, QStringLiteral("beta 456"));

    options.wholeWord = true;
    result = searchInFolder(dir.path(), QStringLiteral("cat"), options);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 2);
    QCOMPARE(result.hits.at(0).line, 3);
    QCOMPARE(result.hits.at(1).line, 4);

    SearchOptions invalid;
    invalid.useRegex = true;
    result = searchInFolder(dir.path(), QStringLiteral("["), invalid);
    QVERIFY(result.error.contains(QStringLiteral("正则表达式无效")));
    QVERIFY(result.hits.isEmpty());
}

void TestSearch::emptyQueryAndMissingRoot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("a.md")), QStringLiteral("hello\n")));

    const SearchOptions options;
    SearchResult result = searchInFolder(dir.path(), QString(), options);
    QCOMPARE(result.error, QStringLiteral("请输入搜索内容"));
    QVERIFY(result.hits.isEmpty());
    QCOMPARE(result.filesScanned, 0);

    result = searchInFolder(dir.filePath(QStringLiteral("not_exists")), QStringLiteral("hello"), options);
    QVERIFY(!result.error.isEmpty());
    QVERIFY(result.hits.isEmpty());
}

void TestSearch::maxResultsAndMultipleHitsPerLine()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("many.txt")),
                          QStringLiteral("needle 1\nneedle 2\nneedle 3\nneedle 4\nneedle 5\n")));
    SearchOptions options;
    options.maxResults = 3;
    SearchResult result = searchInFolder(dir.path(), QStringLiteral("needle"), options);
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.truncated);
    QCOMPARE(result.hits.size(), 3);
    QCOMPARE(result.hits.at(0).line, 1);
    QCOMPARE(result.hits.at(1).line, 2);
    QCOMPARE(result.hits.at(2).line, 3);

    QTemporaryDir multiDir;
    QVERIFY(multiDir.isValid());
    QVERIFY(writeTextFile(multiDir.filePath(QStringLiteral("multi.txt")),
                          QStringLiteral("needle needle needle\n")));
    options.maxResults = 2;
    result = searchInFolder(multiDir.path(), QStringLiteral("needle"), options);
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.truncated);
    QCOMPARE(result.hits.size(), 2);
    QCOMPARE(result.hits.at(0).line, 1);
    QCOMPARE(result.hits.at(0).column, 1);
    QCOMPARE(result.hits.at(1).line, 1);
    QCOMPARE(result.hits.at(1).column, 8);
}

void TestSearch::binaryOversizeAndEmptySkipped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("ok.md")), QStringLiteral("needle\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("big.md")),
                          QStringLiteral("needle\nneedle\nneedle\nneedle\nneedle\n"
                                         "needle\nneedle\nneedle\nneedle\nneedle\n")));
    QVERIFY(writeBytes(dir.filePath(QStringLiteral("empty.md")), QByteArray()));
    QVERIFY(writeBytes(dir.filePath(QStringLiteral("binary.md")), QByteArray("needle\0tail", 11)));

    SearchOptions options;
    options.maxFileBytes = 20;
    const SearchResult result = searchInFolder(dir.path(), QStringLiteral("needle"), options);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.filesScanned, 1);
    QCOMPARE(result.hits.size(), 1);
    QVERIFY(result.hits.at(0).filePath.endsWith(QStringLiteral("/ok.md")));
    QCOMPARE(result.hits.at(0).line, 1);
}

void TestSearch::cancellationStopsSearch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (int i = 0; i < 60; ++i) {
        QVERIFY(writeTextFile(dir.filePath(QStringLiteral("f%1.md").arg(i, 2, 10, QLatin1Char('0'))),
                              QStringLiteral("needle\n")));
    }

    SearchOptions options;
    SearchResult result = searchInFolder(dir.path(), QStringLiteral("needle"), options);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.filesScanned, 60);
    QCOMPARE(result.hits.size(), 60);

    auto cancelled = std::make_shared<std::atomic_bool>(true);
    result = searchInFolder(dir.path(), QStringLiteral("needle"), options, cancelled);
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.hits.isEmpty());
    QCOMPARE(result.filesScanned, 0);
    QVERIFY(!result.truncated);
}

void TestSearch::panelSearchAndActivate()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("alpha.md")),
                          QStringLiteral("line one\nhello alpha\nhello again\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("sub/beta.txt")),
                          QStringLiteral("say hello\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("skip.cpp")), QStringLiteral("hello\n")));

    SearchPanel panel;
    panel.setHistoryFilePath(dir.filePath(QStringLiteral("history.json")));
    panel.resize(280, 480);
    panel.show();
    QCoreApplication::processEvents();

    const QString rootAbs = absPath(dir.path());
    panel.setRootPath(dir.path());
    QCOMPARE(panel.rootPath(), rootAbs);

    auto* rootLabel = panel.findChild<QLabel*>(QStringLiteral("SearchRootLabel"));
    QVERIFY(rootLabel != nullptr);
    QCOMPARE(rootLabel->toolTip(), rootAbs);
    QVERIFY(!rootLabel->text().isEmpty());

    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    QVERIFY(edit != nullptr);
    QCOMPARE(edit->placeholderText(), QStringLiteral("搜索文件内容…"));
    QVERIFY(edit->isClearButtonEnabled());

    auto* caseBox = panel.findChild<QCheckBox*>(QStringLiteral("SearchCaseCheck"));
    auto* wholeBox = panel.findChild<QCheckBox*>(QStringLiteral("SearchWholeWordCheck"));
    auto* regexBox = panel.findChild<QCheckBox*>(QStringLiteral("SearchRegexCheck"));
    QVERIFY(caseBox != nullptr);
    QVERIFY(wholeBox != nullptr);
    QVERIFY(regexBox != nullptr);
    QCOMPARE(caseBox->text(), QStringLiteral("区分大小写"));
    QCOMPARE(wholeBox->text(), QStringLiteral("全词"));
    QCOMPARE(regexBox->text(), QStringLiteral("正则"));

    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("SearchResults"));
    QVERIFY(tree != nullptr);
    QVERIFY(tree->isHeaderHidden());
    QCOMPARE(tree->columnCount(), 1);

    auto* status = panel.findChild<QLabel*>(QStringLiteral("SearchStatus"));
    QVERIFY(status != nullptr);

    QSignalSpy hitSpy(&panel, &SearchPanel::hitActivated);
    QSignalSpy statusSpy(&panel, &SearchPanel::statusMessage);

    edit->setText(QStringLiteral("hello"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 3, 5000);
    QVERIFY(status->text().contains(QStringLiteral("3 个结果")));
    QVERIFY(!statusSpy.isEmpty());
    QVERIFY(statusSpy.last().at(0).toString().contains(QStringLiteral("找到 3 个结果")));

    const QString alphaAbs = absPath(dir.filePath(QStringLiteral("alpha.md")));
    const QString betaAbs = absPath(dir.filePath(QStringLiteral("sub/beta.txt")));
    int alphaCount = 0;
    bool alphaLine2 = false;
    bool alphaLine3 = false;
    bool betaLine1 = false;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree->topLevelItem(i);
        const QString path = item->data(0, Qt::UserRole).toString();
        const int line = item->data(0, Qt::UserRole + 1).toInt();
        QVERIFY(QDir::isAbsolutePath(path));
        QVERIFY(item->text(0).contains(QFileInfo(path).fileName() + QStringLiteral(":") + QString::number(line)));
        QVERIFY(item->toolTip(0).contains(path));
        QVERIFY(line >= 1);
        if (path == alphaAbs) {
            ++alphaCount;
            if (line == 2) {
                alphaLine2 = item->text(0).contains(QStringLiteral("hello alpha"))
                    && item->toolTip(0).contains(QStringLiteral("hello alpha"));
            } else if (line == 3) {
                alphaLine3 = item->text(0).contains(QStringLiteral("hello again"));
            }
        } else if (path == betaAbs) {
            betaLine1 = line == 1 && item->text(0).contains(QStringLiteral("say hello"));
        }
    }
    QCOMPARE(alphaCount, 2);
    QVERIFY(alphaLine2);
    QVERIFY(alphaLine3);
    QVERIFY(betaLine1);

    QTreeWidgetItem* first = tree->topLevelItem(0);
    QVERIFY(first != nullptr);
    tree->scrollToItem(first);
    QTRY_VERIFY_WITH_TIMEOUT(!tree->visualItemRect(first).isEmpty(), 3000);
    QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                       tree->visualItemRect(first).center());
    QTRY_VERIFY_WITH_TIMEOUT(hitSpy.count() == 1, 3000);
    QCOMPARE(hitSpy.at(0).at(0).toString(), alphaAbs);
    QCOMPARE(hitSpy.at(0).at(1).toInt(), 2);

    // Enter 激活另一条命中
    QTest::qWait(200);
    QTreeWidgetItem* second = tree->topLevelItem(1);
    QVERIFY(second != nullptr);
    tree->setCurrentItem(second);
    tree->setFocus();
    QCoreApplication::processEvents();
#if defined(Q_OS_MACOS)
    // Qt 5.15 在 macOS 上 Return/Enter 走 edit()，不可编辑树条目不发出 itemActivated；
    // 直接触发 SearchPanel 连接的 itemActivated 信号验证键盘激活契约（参数断言保持不变）。
    tree->itemActivated(second, 0);
#else
    QTest::keyClick(tree, Qt::Key_Return);
#endif
    QTRY_VERIFY_WITH_TIMEOUT(hitSpy.count() == 2, 3000);
    QCOMPARE(hitSpy.at(1).at(0).toString(), alphaAbs);
    QCOMPARE(hitSpy.at(1).at(1).toInt(), 3);
}

void TestSearch::panelEmptyResultInvalidRegexAndOptions()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("case.md")),
                          QStringLiteral("Hello\nhello\n")));

    SearchPanel panel;
    panel.setHistoryFilePath(dir.filePath(QStringLiteral("history.json")));
    panel.resize(280, 480);
    panel.show();
    panel.setRootPath(dir.path());
    QCoreApplication::processEvents();

    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("SearchResults"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("SearchStatus"));
    auto* caseBox = panel.findChild<QCheckBox*>(QStringLiteral("SearchCaseCheck"));
    auto* regexBox = panel.findChild<QCheckBox*>(QStringLiteral("SearchRegexCheck"));
    QVERIFY(edit != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(status != nullptr);
    QVERIFY(caseBox != nullptr);
    QVERIFY(regexBox != nullptr);

    edit->setText(QStringLiteral("Hello"));
    caseBox->setChecked(true);
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 5000);
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole + 1).toInt(), 1);

    caseBox->setChecked(false);
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 2, 5000);
    QCOMPARE(status->text(), QStringLiteral("2 个结果"));

    edit->setText(QStringLiteral("does_not_exist_token"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("未找到匹配内容"), 5000);
    QCOMPARE(tree->topLevelItemCount(), 0);

    edit->clear();
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("请输入搜索内容"), 3000);
    QCOMPARE(tree->topLevelItemCount(), 0);

    regexBox->setChecked(true);
    edit->setText(QStringLiteral("["));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("正则表达式无效")), 5000);
    QCOMPARE(tree->topLevelItemCount(), 0);
}

void TestSearch::panelRapidResearchAndFocus()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (int i = 0; i < 30; ++i) {
        QVERIFY(writeTextFile(dir.filePath(QStringLiteral("many%1.md").arg(i)),
                              QStringLiteral("alpha\n")));
    }
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("beta.md")), QStringLiteral("beta result\n")));

    SearchPanel panel;
    panel.setHistoryFilePath(dir.filePath(QStringLiteral("history.json")));
    panel.resize(280, 480);
    panel.show();
    panel.setRootPath(dir.path());
    QCoreApplication::processEvents();

    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("SearchResults"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("SearchStatus"));
    QVERIFY(edit != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(status != nullptr);

    edit->setText(QStringLiteral("alpha"));
    QTest::keyClick(edit, Qt::Key_Return);
    edit->setText(QStringLiteral("beta"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("1 个结果"), 3000);
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(),
             absPath(dir.filePath(QStringLiteral("beta.md"))));
    QTest::qWait(100);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QVERIFY(tree->topLevelItem(0)->text(0).contains(QStringLiteral("beta.md:1")));

    edit->setText(QStringLiteral("abc"));
    panel.focusSearch();
    QVERIFY(panel.isVisible());
    QCOMPARE(edit->selectedText(), QStringLiteral("abc"));
}

void TestSearch::tagExtractionAndFilterModes()
{
    const QString crlf = QString::fromUtf8(
        "\xEF\xBB\xBF---\r\ntags: [alpha, beta]\r\n---\r\nbody #gamma\r\n");
    const QStringList crlfTags = extractDocumentTags(crlf);
    QCOMPARE(crlfTags.size(), 3);
    QVERIFY(crlfTags.contains(QStringLiteral("alpha")));
    QVERIFY(crlfTags.contains(QStringLiteral("beta")));
    QVERIFY(crlfTags.contains(QStringLiteral("gamma")));

    const QStringList fenced = extractDocumentTags(
        QStringLiteral("```\n#hidden\n```\n#shown\n正文 #中文标签\n"));
    QCOMPARE(fenced, QStringList({QStringLiteral("shown"), QStringLiteral("中文标签")}));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("a.md")),
                          QStringLiteral("---\ntitle: A\ntags: [Qt, c++]\n---\nhello a\n#inline-a\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("b.md")),
                          QStringLiteral("---\ntags:\n  - qt\n  - 中文\n---\nhello b\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("c.md")),
                          QStringLiteral("# 标题\nhello c #qt #docs\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("d.md")),
                          QStringLiteral("hello d\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("e.md")),
                          QStringLiteral("---\ntags: docs\n---\nhello e\n")));

    const QString fileA = QStringLiteral("a.md");
    const QString fileB = QStringLiteral("b.md");
    const QString fileC = QStringLiteral("c.md");
    const QString fileE = QStringLiteral("e.md");

    QCOMPARE(extractDocumentTags(QStringLiteral("---\ntags: [Qt, c++]\n---\nhello a\n#inline-a\n")),
             QStringList({QStringLiteral("Qt"), QStringLiteral("c++"), QStringLiteral("inline-a")}));
    QCOMPARE(extractDocumentTags(QStringLiteral("---\ntags:\n  - qt\n  - 中文\n---\nhello b\n")),
             QStringList({QStringLiteral("qt"), QStringLiteral("中文")}));
    QCOMPARE(extractDocumentTags(QStringLiteral("---\ntags: a, b\n---\n")),
             QStringList({QStringLiteral("a"), QStringLiteral("b")}));
    QCOMPARE(extractDocumentTags(QStringLiteral("---\ntags: \"single tag\"\n---\n")),
             QStringList({QStringLiteral("single tag")}));
    QVERIFY(extractDocumentTags(QStringLiteral("hello\n")).isEmpty());

    SearchOptions qtOptions;
    qtOptions.tags = QStringList{QStringLiteral("QT")};
    SearchResult result = searchInFolder(dir.path(), QStringLiteral("hello"), qtOptions);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.filesScanned, 5);
    QCOMPARE(result.hits.size(), 3);
    QSet<QString> matchedFiles;
    for (const SearchHit& hit : result.hits) {
        matchedFiles.insert(QFileInfo(hit.filePath).fileName());
    }
    QVERIFY(matchedFiles.contains(fileA));
    QVERIFY(matchedFiles.contains(fileB));
    QVERIFY(matchedFiles.contains(fileC));
    QVERIFY(!matchedFiles.contains(QStringLiteral("d.md")));
    QVERIFY(!matchedFiles.contains(fileE));

    SearchOptions textAndTag;
    textAndTag.tags = QStringList{QStringLiteral("qt")};
    result = searchInFolder(dir.path(), QStringLiteral("hello a"), textAndTag);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 1);
    QVERIFY(result.hits.at(0).filePath.endsWith(fileA));

    SearchOptions andOptions;
    andOptions.tags = QStringList{QStringLiteral("qt"), QStringLiteral("docs")};
    andOptions.tagMode = TagFilterMode::And;
    result = searchInFolder(dir.path(), QStringLiteral("hello"), andOptions);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 1);
    QVERIFY(result.hits.at(0).filePath.endsWith(fileC));

    SearchOptions orOptions = andOptions;
    orOptions.tagMode = TagFilterMode::Or;
    result = searchInFolder(dir.path(), QStringLiteral("hello"), orOptions);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 4);
    matchedFiles.clear();
    for (const SearchHit& hit : result.hits) {
        matchedFiles.insert(QFileInfo(hit.filePath).fileName());
    }
    QVERIFY(matchedFiles.contains(fileA));
    QVERIFY(matchedFiles.contains(fileB));
    QVERIFY(matchedFiles.contains(fileC));
    QVERIFY(matchedFiles.contains(fileE));
    QVERIFY(!matchedFiles.contains(QStringLiteral("d.md")));

    // 无标签文档在任意标签过滤模式下都不应命中
    SearchOptions missingOptions;
    missingOptions.tags = QStringList{QStringLiteral("不存在的标签")};
    result = searchInFolder(dir.path(), QStringLiteral("hello"), missingOptions);
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.hits.isEmpty());
    QCOMPARE(result.filesScanned, 5);

    // 仅标签搜索（query 为空）
    SearchOptions tagOnly;
    tagOnly.tags = QStringList{QStringLiteral("docs")};
    result = searchInFolder(dir.path(), QString(), tagOnly);
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.hits.size(), 2);
    for (const SearchHit& hit : result.hits) {
        QVERIFY(hit.line >= 1);
        QVERIFY(!hit.lineText.isEmpty());
        QCOMPARE(hit.column, 1);
        if (hit.filePath.endsWith(fileC)) {
            QCOMPARE(hit.line, 1);
            QCOMPARE(hit.lineText, QStringLiteral("# 标题"));
        } else if (hit.filePath.endsWith(fileE)) {
            QCOMPARE(hit.line, 4);
            QCOMPARE(hit.lineText, QStringLiteral("hello e"));
        } else {
            QFAIL("仅标签搜索返回了未预期文件");
        }
    }

    // query 与 tags 均为空仍报原文案
    result = searchInFolder(dir.path(), QString(), SearchOptions());
    QCOMPARE(result.error, QStringLiteral("请输入搜索内容"));
}

void TestSearch::tagQuerySyntaxAndFindRanges()
{
    ParsedSearchInput parsed = parseSearchInput(QStringLiteral("hello world"));
    QCOMPARE(parsed.textQuery, QStringLiteral("hello world"));
    QVERIFY(parsed.tags.isEmpty());
    QCOMPARE(parsed.tagMode, TagFilterMode::And);

    parsed = parseSearchInput(QStringLiteral("tag:qt hello"));
    QCOMPARE(parsed.textQuery, QStringLiteral("hello"));
    QCOMPARE(parsed.tags, QStringList({QStringLiteral("qt")}));

    parsed = parseSearchInput(
        QStringLiteral("hello tag:qt tag:\"two words\" tag:a,b"),
        TagFilterMode::Or);
    QCOMPARE(parsed.textQuery, QStringLiteral("hello"));
    QCOMPARE(parsed.tags,
             QStringList({QStringLiteral("qt"), QStringLiteral("two words"),
                          QStringLiteral("a"), QStringLiteral("b")}));
    QCOMPARE(parsed.tagMode, TagFilterMode::Or);

    parsed = parseSearchInput(QStringLiteral("tag:Qt tag:qt"));
    QCOMPARE(parsed.textQuery, QString());
    QCOMPARE(parsed.tags, QStringList({QStringLiteral("Qt")}));

    parsed = parseSearchInput(QStringLiteral("foo tag:bar baz"));
    QCOMPARE(parsed.textQuery, QStringLiteral("foo baz"));
    QCOMPARE(parsed.tags, QStringList({QStringLiteral("bar")}));

    parsed = parseSearchInput(QStringLiteral("[a-z]+ [0-9]+"));
    QCOMPARE(parsed.textQuery, QStringLiteral("[a-z]+ [0-9]+"));
    QVERIFY(parsed.tags.isEmpty());

    parsed = parseSearchInput(QStringLiteral("hello tag:"));
    QCOMPARE(parsed.textQuery, QStringLiteral("hello tag:"));
    QVERIFY(parsed.tags.isEmpty());

    // 匹配范围与搜索选项一致
    SearchOptions options;
    QVector<SearchMatchRange> ranges =
        findMatchRanges(QStringLiteral("Hello hello HELLO"), QStringLiteral("hello"), options);
    QCOMPARE(ranges.size(), 3);
    QCOMPARE(ranges.at(0).start, 0);
    QCOMPARE(ranges.at(0).length, 5);
    QCOMPARE(ranges.at(1).start, 6);
    QCOMPARE(ranges.at(2).start, 12);

    SearchOptions caseOptions;
    caseOptions.caseSensitive = true;
    ranges = findMatchRanges(QStringLiteral("Hello hello HELLO"), QStringLiteral("hello"), caseOptions);
    QCOMPARE(ranges.size(), 1);
    QCOMPARE(ranges.at(0).start, 6);

    SearchOptions wordOptions;
    wordOptions.wholeWord = true;
    ranges = findMatchRanges(QStringLiteral("cat scat cat"), QStringLiteral("cat"), wordOptions);
    QCOMPARE(ranges.size(), 2);
    QCOMPARE(ranges.at(0).start, 0);
    QCOMPARE(ranges.at(1).start, 9);

    SearchOptions regexOptions;
    regexOptions.useRegex = true;
    ranges = findMatchRanges(QStringLiteral("a12 b345"), QStringLiteral("\\d+"), regexOptions);
    QCOMPARE(ranges.size(), 2);
    QCOMPARE(ranges.at(0).start, 1);
    QCOMPARE(ranges.at(0).length, 2);
    QCOMPARE(ranges.at(1).start, 5);
    QCOMPARE(ranges.at(1).length, 3);

    ranges = findMatchRanges(QStringLiteral("aaaa"), QStringLiteral("aa"), options);
    QCOMPARE(ranges.size(), 2);
    QCOMPARE(ranges.at(0).start, 0);
    QCOMPARE(ranges.at(1).start, 2);

    ranges = findMatchRanges(QStringLiteral("abc"), QStringLiteral("["), regexOptions);
    QVERIFY(ranges.isEmpty());
    ranges = findMatchRanges(QStringLiteral("abc"), QString(), options);
    QVERIFY(ranges.isEmpty());
}

void TestSearch::highlightHtmlEscapingAndContrast()
{
    const SearchHighlightPalette lightColors = searchHighlightPalette(QPalette(), false);
    const SearchHighlightPalette darkColors = searchHighlightPalette(QPalette(), true);
    QVERIFY(lightColors.background.isValid());
    QVERIFY(lightColors.foreground.isValid());
    QVERIFY(darkColors.background.isValid());
    QVERIFY(darkColors.foreground.isValid());
    QVERIFY(lightColors.background != darkColors.background);
    QVERIFY(contrastRatio(lightColors.foreground, lightColors.background) >= 4.5);
    QVERIFY(contrastRatio(darkColors.foreground, darkColors.background) >= 4.5);

    const QColor textColor(QStringLiteral("#112233"));
    const SearchOptions options;

    const QString escaped = buildSearchHighlightHtml(
        QStringLiteral("<script>alert(\"x\")</script> & hello"),
        QStringLiteral("hello"),
        options,
        lightColors.background,
        lightColors.foreground,
        textColor);
    QVERIFY(!escaped.contains(QStringLiteral("<script>")));
    QVERIFY(escaped.contains(QStringLiteral("&lt;script&gt;")));
    QVERIFY(escaped.contains(QStringLiteral("&amp;")));
    QVERIFY(escaped.contains(QStringLiteral("&quot;")));
    QVERIFY(escaped.contains(QStringLiteral("background-color:") + lightColors.background.name()));
    QVERIFY(escaped.contains(QStringLiteral(">hello</span>")));
    QVERIFY(escaped.contains(QStringLiteral("color:#112233")));

    const QString plain = buildSearchHighlightHtml(QStringLiteral("a < b"),
                                                   QStringLiteral("zzz"),
                                                   options,
                                                   lightColors.background,
                                                   lightColors.foreground,
                                                   textColor);
    QVERIFY(!plain.contains(QStringLiteral("background-color:")));
    QVERIFY(plain.contains(QStringLiteral("a &lt; b")));

    SearchOptions wholeOptions;
    wholeOptions.wholeWord = true;
    const QString whole = buildSearchHighlightHtml(QStringLiteral("hello shello hello"),
                                                   QStringLiteral("hello"),
                                                   wholeOptions,
                                                   lightColors.background,
                                                   lightColors.foreground,
                                                   textColor);
    QCOMPARE(whole.count(QStringLiteral("background-color:")), 2);
    const QString loose = buildSearchHighlightHtml(QStringLiteral("hello shello hello"),
                                                   QStringLiteral("hello"),
                                                   options,
                                                   darkColors.background,
                                                   darkColors.foreground,
                                                   darkColors.text);
    QCOMPARE(loose.count(QStringLiteral("background-color:")), 3);

    SearchOptions regexOptions;
    regexOptions.useRegex = true;
    const QString regexHtml = buildSearchHighlightHtml(QStringLiteral("hello hallo hillo"),
                                                       QStringLiteral("h[ae]llo"),
                                                       regexOptions,
                                                       lightColors.background,
                                                       lightColors.foreground,
                                                       textColor);
    QCOMPARE(regexHtml.count(QStringLiteral("background-color:")), 2);

    // 非法正则退化为纯转义文本
    const QString invalid = buildSearchHighlightHtml(QStringLiteral("abc < def"),
                                                     QStringLiteral("["),
                                                     regexOptions,
                                                     lightColors.background,
                                                     lightColors.foreground,
                                                     textColor);
    QVERIFY(!invalid.contains(QStringLiteral("background-color:")));
    QVERIFY(invalid.contains(QStringLiteral("abc &lt; def")));
}

void TestSearch::searchHistoryPersistenceAndLimits()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString historyPath = temp.filePath(QStringLiteral("cfg/search_history.json"));

    SearchPanel panel;
    panel.setHistoryFilePath(historyPath);
    QCOMPARE(panel.historyFilePath(), absPath(historyPath));
    QVERIFY(panel.searchHistory().isEmpty());

    auto* historyButton = panel.findChild<QPushButton*>(QStringLiteral("SearchHistoryButton"));
    auto* menu = panel.findChild<QMenu*>(QStringLiteral("SearchHistoryMenu"));
    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    QVERIFY(historyButton != nullptr);
    QVERIFY(menu != nullptr);
    QVERIFY(edit != nullptr);
    QVERIFY(!historyButton->accessibleName().isEmpty());
    QVERIFY(edit->completer() != nullptr);
    QAction* emptyPlaceholder = nullptr;
    QAction* clearAction = nullptr;
    for (QAction* action : menu->actions()) {
        if (action->objectName() == QStringLiteral("SearchHistoryEmptyAction")) {
            emptyPlaceholder = action;
        } else if (action->objectName() == QStringLiteral("SearchClearHistoryAction")) {
            clearAction = action;
        }
    }
    QVERIFY(emptyPlaceholder != nullptr);
    QVERIFY(!emptyPlaceholder->isEnabled());
    QVERIFY(clearAction != nullptr);
    QVERIFY(!clearAction->isEnabled());

    for (int i = 1; i <= 12; ++i) {
        panel.recordSearchHistory(QStringLiteral("query-%1").arg(i));
    }
    QCOMPARE(panel.searchHistory().size(), 10);
    QCOMPARE(panel.searchHistory().first(), QStringLiteral("query-12"));
    QCOMPARE(panel.searchHistory().last(), QStringLiteral("query-3"));
    QVERIFY(!panel.searchHistory().contains(QStringLiteral("query-1")));
    QVERIFY(!panel.searchHistory().contains(QStringLiteral("query-2")));

    // 去重置顶
    panel.recordSearchHistory(QStringLiteral("query-5"));
    QCOMPARE(panel.searchHistory().size(), 10);
    QCOMPARE(panel.searchHistory().first(), QStringLiteral("query-5"));
    QCOMPARE(panel.searchHistory().count(QStringLiteral("query-5")), 1);
    panel.recordSearchHistory(QStringLiteral("   "));
    QCOMPARE(panel.searchHistory().size(), 10);
    panel.recordSearchHistory(QStringLiteral("  trimmed  "));
    QCOMPARE(panel.searchHistory().first(), QStringLiteral("trimmed"));
    panel.recordSearchHistory(QStringLiteral("trimmed"));
    QCOMPARE(panel.searchHistory().size(), 10);
    QCOMPARE(panel.searchHistory().first(), QStringLiteral("trimmed"));
    QVERIFY(QFileInfo::exists(historyPath));

    // 新实例从磁盘恢复
    SearchPanel reloaded;
    reloaded.setHistoryFilePath(historyPath);
    QCOMPARE(reloaded.searchHistory(), panel.searchHistory());
    auto* reloadedEdit = reloaded.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    QVERIFY(reloadedEdit != nullptr);
    QVERIFY(reloadedEdit->completer() != nullptr);
    QCOMPARE(reloadedEdit->completer()->model()->rowCount(), 10);

    // 菜单项数量与触发
    auto* reloadedMenu = reloaded.findChild<QMenu*>(QStringLiteral("SearchHistoryMenu"));
    QVERIFY(reloadedMenu != nullptr);
    int entryCount = 0;
    for (QAction* action : reloadedMenu->actions()) {
        if (action->objectName() == QStringLiteral("SearchHistoryEntryAction")) {
            ++entryCount;
        }
    }
    QCOMPARE(entryCount, 10);

    // 清除历史：内存、菜单与磁盘同步清空
    reloaded.clearSearchHistory();
    QVERIFY(reloaded.searchHistory().isEmpty());
    SearchPanel afterClear;
    afterClear.setHistoryFilePath(historyPath);
    QVERIFY(afterClear.searchHistory().isEmpty());
    auto* afterMenu = afterClear.findChild<QMenu*>(QStringLiteral("SearchHistoryMenu"));
    QVERIFY(afterMenu != nullptr);
    bool hasClear = false;
    for (QAction* action : afterMenu->actions()) {
        if (action->objectName() == QStringLiteral("SearchClearHistoryAction")) {
            hasClear = true;
            QVERIFY(!action->isEnabled());
        }
    }
    QVERIFY(hasClear);

    // 损坏文件按空历史处理，并可恢复写入
    const QString corruptPath = temp.filePath(QStringLiteral("corrupt/history.json"));
    QVERIFY(writeTextFile(corruptPath, QStringLiteral("{not json")));
    SearchPanel corruptPanel;
    corruptPanel.setHistoryFilePath(corruptPath);
    QVERIFY(corruptPanel.searchHistory().isEmpty());
    corruptPanel.recordSearchHistory(QStringLiteral("recovered"));
    QCOMPARE(corruptPanel.searchHistory(), QStringList({QStringLiteral("recovered")}));
    SearchPanel recoveredPanel;
    recoveredPanel.setHistoryFilePath(corruptPath);
    QCOMPARE(recoveredPanel.searchHistory(), QStringList({QStringLiteral("recovered")}));

    // 空路径 = 仅内存
    SearchPanel memoryPanel;
    memoryPanel.setHistoryFilePath(QString());
    QVERIFY(memoryPanel.historyFilePath().isEmpty());
    memoryPanel.recordSearchHistory(QStringLiteral("memory-only"));
    QCOMPARE(memoryPanel.searchHistory(), QStringList({QStringLiteral("memory-only")}));
}

void TestSearch::panelTagHistoryAndHighlightUi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("a.md")),
                          QStringLiteral("---\ntags: [qt]\n---\nHello world\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("b.md")),
                          QStringLiteral("---\ntags: [docs]\n---\nhello docs\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("c.md")),
                          QStringLiteral("hello untagged\n")));

    SearchPanel panel;
    panel.setHistoryFilePath(dir.filePath(QStringLiteral("history.json")));
    panel.resize(320, 560);
    panel.show();
    panel.setRootPath(dir.path());
    QCoreApplication::processEvents();

    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    auto* tagEdit = panel.findChild<QLineEdit*>(QStringLiteral("SearchTagFilter"));
    auto* tagMode = panel.findChild<QComboBox*>(QStringLiteral("SearchTagMode"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("SearchResults"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("SearchStatus"));
    auto* historyButton = panel.findChild<QPushButton*>(QStringLiteral("SearchHistoryButton"));
    auto* menu = panel.findChild<QMenu*>(QStringLiteral("SearchHistoryMenu"));
    QVERIFY(edit != nullptr);
    QVERIFY(tagEdit != nullptr);
    QVERIFY(tagMode != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(status != nullptr);
    QVERIFY(historyButton != nullptr);
    QVERIFY(menu != nullptr);
    QVERIFY(!tagEdit->accessibleName().isEmpty());
    QVERIFY(!tagMode->accessibleName().isEmpty());
    QVERIFY(edit->completer() != nullptr);
    QCOMPARE(tagMode->count(), 2);
    QCOMPARE(tagMode->itemData(0).toInt(), 0);
    QCOMPARE(tagMode->itemData(1).toInt(), 1);
    QCOMPARE(tagMode->currentIndex(), 0);

    const QString absA = absPath(dir.filePath(QStringLiteral("a.md")));
    const QString absB = absPath(dir.filePath(QStringLiteral("b.md")));

    // 标签输入过滤 + 匹配高亮数据角色
    edit->setText(QStringLiteral("hello"));
    tagEdit->setText(QStringLiteral("qt"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 5000);
    QCOMPARE(status->text(), QStringLiteral("1 个结果"));
    QTreeWidgetItem* item = tree->topLevelItem(0);
    QVERIFY(item != nullptr);
    QCOMPARE(item->data(0, Qt::UserRole).toString(), absA);
    QCOMPARE(item->data(0, Qt::UserRole + 2).toString(), QStringLiteral("Hello world"));
    QCOMPARE(item->data(0, Qt::UserRole + 3).toString(), QStringLiteral("hello"));
    QCOMPARE(item->data(0, Qt::UserRole + 4).toInt(), 0);
    QVERIFY(item->text(0).contains(QStringLiteral("Hello world")));

    // OR 模式
    tagEdit->setText(QStringLiteral("qt docs"));
    tagMode->setCurrentIndex(1);
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 2, 5000);
    QCOMPARE(status->text(), QStringLiteral("2 个结果"));

    // 查询语法 tag:
    tagEdit->clear();
    tagMode->setCurrentIndex(0);
    edit->setText(QStringLiteral("hello tag:docs"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 5000);
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(), absB);
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole + 3).toString(),
             QStringLiteral("hello"));

    // 多个语法标签：AND 无结果，OR 命中两个
    edit->setText(QStringLiteral("tag:qt tag:docs"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("未找到匹配内容"), 5000);
    QCOMPARE(tree->topLevelItemCount(), 0);
    tagMode->setCurrentIndex(1);
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 2, 5000);

    // 仅标签搜索
    tagMode->setCurrentIndex(0);
    edit->setText(QStringLiteral("tag:qt"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 5000);
    QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(), absA);
    QCOMPARE(status->text(), QStringLiteral("1 个结果"));

    // 历史记录：最新在前、去重、上限内
    const QStringList history = panel.searchHistory();
    QCOMPARE(history.size(), 4);
    QCOMPARE(history.first(), QStringLiteral("tag:qt"));
    QVERIFY(history.contains(QStringLiteral("tag:qt tag:docs")));
    QVERIFY(history.contains(QStringLiteral("hello tag:docs")));
    QVERIFY(history.contains(QStringLiteral("hello")));
    QVERIFY(edit->completer() != nullptr);
    QCOMPARE(edit->completer()->model()->rowCount(), 4);

    int entryActions = 0;
    QAction* helloAction = nullptr;
    QAction* clearAction = nullptr;
    for (QAction* action : menu->actions()) {
        if (action->objectName() == QStringLiteral("SearchHistoryEntryAction")) {
            ++entryActions;
            if (action->text() == QStringLiteral("hello")) {
                helloAction = action;
            }
        } else if (action->objectName() == QStringLiteral("SearchClearHistoryAction")) {
            clearAction = action;
        }
    }
    QCOMPARE(entryActions, 4);
    QVERIFY(helloAction != nullptr);
    QVERIFY(clearAction != nullptr);
    QVERIFY(clearAction->isEnabled());

    // 触发历史菜单项回填并搜索
    helloAction->trigger();
    QCOMPARE(edit->text(), QStringLiteral("hello"));
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 3, 5000);

    // 点击历史按钮弹出菜单（非阻塞 popup）
    QTest::mouseClick(historyButton, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(menu->isVisible(), 1500);
    menu->hide();
    QCoreApplication::processEvents();

    // 清除历史
    clearAction = nullptr;
    for (QAction* action : menu->actions()) {
        if (action->objectName() == QStringLiteral("SearchClearHistoryAction")) {
            clearAction = action;
            break;
        }
    }
    QVERIFY(clearAction != nullptr);
    clearAction->trigger();
    QVERIFY(panel.searchHistory().isEmpty());
    QCOMPARE(edit->completer()->model()->rowCount(), 0);
    bool foundEmpty = false;
    for (QAction* action : menu->actions()) {
        if (action->objectName() == QStringLiteral("SearchHistoryEmptyAction")) {
            foundEmpty = true;
            QVERIFY(!action->isEnabled());
        }
    }
    QVERIFY(foundEmpty);
}

void TestSearch::searchPanelThemesAndScreenshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("notes.md")),
                          QStringLiteral("---\ntags: [qt, 笔记]\n---\nhello <span>世界</span> & \"quote\"\n"
                                         "第二行包含 hello 与 #qt 标签\n")));
    QVERIFY(writeTextFile(dir.filePath(QStringLiteral("guide.md")),
                          QStringLiteral("hello 指南\n")));

    SearchPanel panel;
    panel.setHistoryFilePath(dir.filePath(QStringLiteral("history.json")));
    panel.resize(320, 560);
    panel.show();
    panel.setRootPath(dir.path());
    QCoreApplication::processEvents();

    auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("SearchInput"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("SearchResults"));
    auto* historyButton = panel.findChild<QPushButton*>(QStringLiteral("SearchHistoryButton"));
    auto* menu = panel.findChild<QMenu*>(QStringLiteral("SearchHistoryMenu"));
    QVERIFY(edit != nullptr);
    QVERIFY(tree != nullptr);
    QVERIFY(historyButton != nullptr);
    QVERIFY(menu != nullptr);

    panel.recordSearchHistory(QStringLiteral("tag:qt"));
    edit->setText(QStringLiteral("hello"));
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 3, 5000);
    QCoreApplication::processEvents();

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
        const bool expectDark = theme.dark;
        QCOMPARE(panel.isDarkTheme(), expectDark);
        panel.setDarkTheme(expectDark);
        QCoreApplication::processEvents();
        QPixmap shot = panel.grab();
        QVERIFY(!shot.isNull());
        QVERIFY(shot.width() > 0 && shot.height() > 0);
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("search_panel_%1.png").arg(themeId));
            QVERIFY2(shot.save(path), qPrintable(path));
        }

        // 历史菜单截图（弹出后抓取菜单自身）
        QTest::mouseClick(historyButton, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(menu->isVisible(), 1500);
        const QPixmap menuShot = menu->grab();
        QVERIFY(!menuShot.isNull());
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("search_history_menu_%1.png").arg(themeId));
            QVERIFY2(menuShot.save(path), qPrintable(path));
        }
        menu->hide();
        QCoreApplication::processEvents();
    }
    qApp->setStyleSheet(originalStyle);
    panel.clearDarkThemeOverride();
    panel.setDarkTheme(false);
    QCoreApplication::processEvents();
}

QTEST_MAIN(TestSearch)
#include "test_search.moc"
