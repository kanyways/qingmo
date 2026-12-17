// QingMo - 文档工具测试：大文档加载遮罩、预览进度、Markdown 合并/拆分核心与对话框、主窗口集成
#include "core/documenttools.h"
#include "editor/codeeditor.h"
#include "theme.h"
#include "ui/documenttab.h"
#include "ui/loadingoverlay.h"
#include "ui/mainwindow.h"
#include "ui/mergedocumentsdialog.h"
#include "ui/splitdocumentdialog.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QSet>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest>

#include <functional>

using namespace qingmo;

namespace {

QString shotDir()
{
    return qEnvironmentVariable("QINGMO_DOCTOOLS_SHOT_DIR");
}

void saveShot(QWidget& widget, const QString& fileName)
{
    const QString dir = shotDir();
    if (dir.isEmpty()) {
        return;
    }
    QDir().mkpath(dir);
    QCoreApplication::processEvents();
    widget.grab().save(dir + QLatin1Char('/') + fileName);
}

bool writeRawFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

bool writeUtf8File(const QString& path, const QString& text)
{
    return writeRawFile(path, text.toUtf8());
}

QByteArray readRawFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

QString joinParts(const SplitPlan& plan)
{
    QString joined;
    for (const SplitPart& part : plan.parts) {
        joined += part.content;
    }
    return joined;
}

QTabWidget* mainTabsOf(MainWindow& window)
{
    for (QTabWidget* candidate : window.findChildren<QTabWidget*>()) {
        if (candidate && candidate->tabsClosable()) {
            return candidate;
        }
    }
    return nullptr;
}

DocumentTab* tabForPath(MainWindow& window, const QString& path)
{
    const QString wanted = QFileInfo(path).absoluteFilePath();
    for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
        if (tab && !tab->filePath().isEmpty() && tab->filePath() == wanted) {
            return tab;
        }
    }
    return nullptr;
}

QString makeLargeMarkdownChinese(int minBytes)
{
    QString md;
    md.reserve(minBytes + 1024);
    int i = 0;
    while (md.toUtf8().size() < minBytes) {
        QString block;
        block.reserve(2400);
        for (int k = 0; k < 10; ++k, ++i) {
            block += QStringLiteral(
                         "## 章节 %1\n\n这是用于测试大文档加载遮罩、分块进度与预览渲染的中文段落，包含 **粗体**、`行内代码` 与 English text。\n\n")
                         .arg(i);
        }
        md += block;
    }
    return md;
}

bool waitForLoadStage(DocumentTab& tab, DocumentTab::LoadStage target, int timeoutMs = 20000)
{
    if (tab.loadStage() == target) {
        return true;
    }
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QMetaObject::Connection conn = QObject::connect(
        &tab, &DocumentTab::loadStageChanged, &loop,
        [&](DocumentTab::LoadStage stage, const QString&) {
            if (stage == target) {
                loop.quit();
            }
        });
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    QObject::disconnect(conn);
    return tab.loadStage() == target;
}

QString makeLargeMarkdownAscii(int minChars)
{
    QString md;
    md.reserve(minChars + 1024);
    int i = 0;
    while (md.size() < minChars) {
        QString block;
        block.reserve(2400);
        for (int k = 0; k < 10; ++k, ++i) {
            block += QStringLiteral(
                         "## Section %1\n\nThis is a paragraph used for large document loading and incremental preview tests with plain ASCII text.\n\n")
                         .arg(i);
        }
        md += block;
    }
    return md;
}

/** 临时设置或清除环境变量，析构时恢复原值。 */
class ScopedEnvVar
{
public:
    ScopedEnvVar(const char* name, const QString& value)
        : name_(name)
        , hadValue_(qEnvironmentVariableIsSet(name))
        , oldValue_(qgetenv(name))
    {
        if (value.isNull()) {
            qunsetenv(name);
        } else {
            qputenv(name, value.toUtf8());
        }
    }
    ~ScopedEnvVar()
    {
        if (hadValue_) {
            qputenv(name_.constData(), oldValue_);
        } else {
            qunsetenv(name_.constData());
        }
    }

private:
    QByteArray name_;
    bool hadValue_;
    QByteArray oldValue_;
};

} // namespace

class DocToolsTests : public QObject
{
    Q_OBJECT

private slots:
    void mergeCoreRules();
    void mergeWarningsTitlesAndToc();
    void mergeFilesAtomicAndPaths();
    void splitByHeadingLevelAndFrontMatter();
    void splitByLineCountAndFences();
    void splitByMaxBytesAndUnicode();
    void splitFileNamesAndValidation();
    void splitPerformanceLargeDocument();
    void loadingOverlayComponent();
    void documentTabLargeFileLoading();
    void documentTabAsyncLoadingAndCancellation();
    void documentTabLoadingRegressionFixes();
    void mainWindowMultiFileAsyncQueue();
    void mainWindowMultiFileAsyncQueueCancelAndAppend();
    void mergeDialogUi();
    void splitDialogUi();
    void mainWindowIntegration();
};

void DocToolsTests::mergeCoreRules()
{
    MergeOptions opts;
    MergeResult empty = mergeMarkdownDocuments(QVector<MergeDocumentInput>(), opts);
    QVERIFY(!empty.ok);
    QVERIFY(empty.error.contains(QStringLiteral("没有可合并")));
    QVERIFY(!mergeMarkdownFiles(QStringList(), opts).ok);

    MergeDocumentInput a;
    a.path = QStringLiteral("/tmp/a.md");
    a.content = QString(QChar(0xFEFF)) + QStringLiteral("# A\r\n\r\n第一段  \r\n\r\n\r\n");
    MergeDocumentInput b;
    b.path = QStringLiteral("/tmp/b.md");
    b.title = QStringLiteral("附录");
    b.content = QStringLiteral("第二段\n\n\n");

    opts.separator = MergeSeparator::BlankLine;
    MergeResult r = mergeMarkdownDocuments({a, b}, opts);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.content, QStringLiteral("# A\n\n第一段  \n\n第二段\n"));
    QVERIFY(!r.content.endsWith(QStringLiteral("\n\n")));

    opts.separator = MergeSeparator::HorizontalRule;
    r = mergeMarkdownDocuments({a, b}, opts);
    QVERIFY(r.ok);
    QCOMPARE(r.content, QStringLiteral("# A\n\n第一段  \n\n---\n\n第二段\n"));

    opts.separator = MergeSeparator::Custom;
    opts.customSeparator = QStringLiteral("\n***\n<!-- sep -->\n");
    r = mergeMarkdownDocuments({a, b}, opts);
    QVERIFY(r.ok);
    QCOMPARE(r.content, QStringLiteral("# A\n\n第一段  \n\n***\n<!-- sep -->\n\n第二段\n"));

    opts.customSeparator = QStringLiteral(" \n \n");
    r = mergeMarkdownDocuments({a, b}, opts);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("自定义分隔符")));

    opts.separator = MergeSeparator::BlankLine;
    MergeDocumentInput single;
    single.title = QStringLiteral("单篇");
    single.content = QStringLiteral("one\n\n\n");
    r = mergeMarkdownDocuments({single}, opts);
    QVERIFY(r.ok);
    QCOMPARE(r.content, QStringLiteral("one\n"));
}

void DocToolsTests::mergeWarningsTitlesAndToc()
{
    MergeOptions opts;
    MergeDocumentInput emptyDoc;
    emptyDoc.title = QStringLiteral("空");
    emptyDoc.content = QStringLiteral("  \n\n\t\n");
    MergeDocumentInput doc;
    doc.path = QStringLiteral("/tmp/dir/我的 文档.markdown");
    doc.content = QStringLiteral("正文\n");

    MergeResult r = mergeMarkdownDocuments({emptyDoc, doc}, opts);
    QVERIFY(r.ok);
    QCOMPARE(r.content, QStringLiteral("正文\n"));
    QCOMPARE(r.warnings.size(), 1);
    QVERIFY(r.warnings.first().contains(QStringLiteral("已跳过空文档")));
    QVERIFY(r.warnings.first().contains(QStringLiteral("空")));

    MergeResult allEmpty = mergeMarkdownDocuments({emptyDoc}, opts);
    QVERIFY(!allEmpty.ok);
    QVERIFY(allEmpty.error.contains(QStringLiteral("所有文档均为空")));

    MergeDocumentInput binary;
    binary.title = QStringLiteral("bin");
    binary.content = QStringLiteral("a") + QChar(0) + QStringLiteral("b");
    MergeResult binaryResult = mergeMarkdownDocuments({binary}, opts);
    QVERIFY(!binaryResult.ok);
    QVERIFY(binaryResult.error.contains(QStringLiteral("二进制")));

    opts.addSourceHeadings = true;
    MergeResult titled = mergeMarkdownDocuments({doc}, opts);
    QVERIFY(titled.ok);
    QCOMPARE(titled.content, QStringLiteral("# 我的 文档\n\n正文\n"));

    // 首行已是同名 H1（忽略大小写）时不重复添加
    MergeDocumentInput same;
    same.path = QStringLiteral("/tmp/readme.md");
    same.content = QStringLiteral("# README\n\nbody\n");
    MergeResult sameResult = mergeMarkdownDocuments({same}, opts);
    QVERIFY(sameResult.ok);
    QCOMPARE(sameResult.content, QStringLiteral("# README\n\nbody\n"));

    // front matter 保持在文件开头，源标题与目录插入其后
    MergeDocumentInput fm;
    fm.path = QStringLiteral("/tmp/note.md");
    fm.content = QStringLiteral("---\ntitle: 笔记\n---\n\n正文内容\n");
    opts.generateToc = true;
    MergeResult fmResult = mergeMarkdownDocuments({fm}, opts);
    QVERIFY(fmResult.ok);
    QCOMPARE(fmResult.content,
             QStringLiteral("---\ntitle: 笔记\n---\n\n## 目录\n\n- [note](#note)\n\n# note\n\n正文内容\n"));

    // 后续文档的 front matter 作为普通正文保留并给出提示
    MergeDocumentInput first;
    first.title = QStringLiteral("one");
    first.content = QStringLiteral("body1\n");
    MergeDocumentInput second;
    second.title = QStringLiteral("two");
    second.content = QStringLiteral("---\ntitle: two\n---\nbody2\n");
    MergeOptions plainOpts;
    MergeResult fmWarn = mergeMarkdownDocuments({first, second}, plainOpts);
    QVERIFY(fmWarn.ok);
    QVERIFY(fmWarn.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("front matter")));

    // 目录：层级缩进、中文锚点、重复锚点、围栏/注释伪标题忽略
    MergeOptions tocOpts;
    tocOpts.addSourceHeadings = true;
    tocOpts.generateToc = true;
    MergeDocumentInput d1;
    d1.path = QStringLiteral("/tmp/guide.md");
    d1.content = QStringLiteral(
        "# guide\n\nintro\n\n## 安装\n\n...\n\n### 细节\n\nx\n\n```md\n# 假标题\n```\n\n<!--\n## 注释标题\n-->\n\n## 重复\n\n## 重复\n");
    MergeDocumentInput d2;
    d2.path = QStringLiteral("/tmp/使用 说明.md");
    d2.content = QStringLiteral("## 安装\n\n步骤\n");
    MergeResult tocResult = mergeMarkdownDocuments({d1, d2}, tocOpts);
    QVERIFY2(tocResult.ok, qPrintable(tocResult.error));
    QVERIFY2(tocResult.content.contains(QStringLiteral(
                 "## 目录\n\n- [guide](#guide)\n  - [安装](#安装)\n    - [细节](#细节)\n"
                 "  - [重复](#重复)\n  - [重复](#重复-1)\n- [使用 说明](#使用-说明)\n"
                 "  - [安装](#安装-1)\n\n")),
             qPrintable(tocResult.content.left(700)));
    QVERIFY(!tocResult.content.contains(QStringLiteral("[假标题]")));
    QVERIFY(!tocResult.content.contains(QStringLiteral("[注释标题]")));

    // 无标题时目录跳过并给出提示
    MergeOptions onlyToc;
    onlyToc.generateToc = true;
    MergeDocumentInput plain;
    plain.title = QStringLiteral("plain");
    plain.content = QStringLiteral("only text\n");
    MergeResult plainResult = mergeMarkdownDocuments({plain}, onlyToc);
    QVERIFY(plainResult.ok);
    QCOMPARE(plainResult.content, QStringLiteral("only text\n"));
    QVERIFY(plainResult.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("未找到可生成目录")));
}

void DocToolsTests::mergeFilesAtomicAndPaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString aPath = dir.filePath(QStringLiteral("a.md"));
    const QString bPath = dir.filePath(QStringLiteral("示例.md"));
    QVERIFY(writeUtf8File(aPath, QStringLiteral("A 内容\n")));
    QVERIFY(writeRawFile(bPath, QByteArray("\xEF\xBB\xBF")
                                 + QStringLiteral("# 示例\r\n\r\n内容\r\n").toUtf8()));

    MergeOptions opts;
    MergeResult r = mergeMarkdownFiles({aPath, bPath}, opts);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.content, QStringLiteral("A 内容\n\n# 示例\n\n内容\n"));

    MergeResult missing = mergeMarkdownFiles({dir.filePath(QStringLiteral("missing.md"))}, opts);
    QVERIFY(!missing.ok);
    QVERIFY(missing.error.contains(QStringLiteral("文件不存在")));

    MergeResult dirError = mergeMarkdownFiles({dir.path()}, opts);
    QVERIFY(!dirError.ok);
    QVERIFY(dirError.error.contains(QStringLiteral("不是文件")));

    const QString out = dir.filePath(QStringLiteral("out.md"));
    QString err;
    QVERIFY(writeTextFileAtomic(out, QStringLiteral("第一行\n第二行\n"), &err));
    QVERIFY(err.isEmpty());
    QCOMPARE(readRawFile(out), QStringLiteral("第一行\n第二行\n").toUtf8());
    QVERIFY(writeTextFileAtomic(out, QStringLiteral("覆盖"), &err));
    QCOMPARE(readRawFile(out), QByteArray("覆盖"));
    QVERIFY(!writeTextFileAtomic(dir.filePath(QStringLiteral("no_dir/x.md")), QStringLiteral("x"), &err));
    QVERIFY(!err.isEmpty());

    QDir(dir.path()).mkpath(QStringLiteral("sub"));
    QVERIFY(pathsReferToSameFile(aPath, dir.filePath(QStringLiteral("sub/../a.md"))));
    QVERIFY(!pathsReferToSameFile(aPath, bPath));
    QVERIFY(!pathsReferToSameFile(QString(), aPath));
}

void DocToolsTests::splitByHeadingLevelAndFrontMatter()
{
    const QStringList lines = {
        QStringLiteral("---"),
        QStringLiteral("title: 示例"),
        QStringLiteral("---"),
        QStringLiteral("前言段第一行"),
        QStringLiteral("前言段第二行"),
        QString(),
        QStringLiteral("## 第一章"),
        QStringLiteral("内容一"),
        QString(),
        QStringLiteral("```md"),
        QStringLiteral("## 代码块内伪标题"),
        QStringLiteral("```"),
        QString(),
        QStringLiteral("<!--"),
        QStringLiteral("## 注释内伪标题"),
        QStringLiteral("-->"),
        QString(),
        QStringLiteral("### 子标题"),
        QStringLiteral("子内容"),
        QString(),
        QStringLiteral("## 第二章"),
        QStringLiteral("内容二")
    };
    const QString md = lines.join(QLatin1Char('\n')) + QLatin1Char('\n');

    SplitOptions opts;
    opts.headingLevel = 2;
    opts.fileNamePrefix = QStringLiteral("doc");
    SplitPlan plan = splitMarkdownDocument(md, opts);
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.parts.size(), 3);
    QCOMPARE(joinParts(plan), md);
    QCOMPARE(plan.parts[0].suggestedTitle, QStringLiteral("前言"));
    QCOMPARE(plan.parts[0].fileName, QStringLiteral("doc-00-前言.md"));
    QCOMPARE(plan.parts[0].startLine, 1);
    QCOMPARE(plan.parts[0].endLine, 6);
    QVERIFY(plan.parts[0].content.startsWith(QStringLiteral("---\ntitle: 示例\n---\n前言段第一行")));
    QCOMPARE(plan.parts[1].suggestedTitle, QStringLiteral("第一章"));
    QCOMPARE(plan.parts[1].fileName, QStringLiteral("doc-01-第一章.md"));
    QCOMPARE(plan.parts[1].startLine, 7);
    QCOMPARE(plan.parts[1].endLine, 20);
    QVERIFY(plan.parts[1].content.contains(QStringLiteral("## 代码块内伪标题")));
    QCOMPARE(plan.parts[2].suggestedTitle, QStringLiteral("第二章"));
    QCOMPARE(plan.parts[2].fileName, QStringLiteral("doc-02-第二章.md"));
    QCOMPARE(plan.parts[2].startLine, 21);
    QCOMPARE(plan.parts[2].endLine, 22);
    for (const SplitPart& part : plan.parts) {
        QCOMPARE(part.bytes, part.content.toUtf8().size());
    }

    // 前言并入首段
    SplitOptions mergedOpts = opts;
    mergedOpts.keepPreambleSeparate = false;
    SplitPlan merged = splitMarkdownDocument(md, mergedOpts);
    QVERIFY(merged.ok);
    QCOMPARE(merged.parts.size(), 2);
    QCOMPARE(joinParts(merged), md);
    QVERIFY(merged.parts[0].content.startsWith(QStringLiteral("---\ntitle: 示例\n---\n前言段第一行")));
    QCOMPARE(merged.parts[0].fileName, QStringLiteral("doc-01-第一章.md"));

    // 仅 front matter（无有效前言正文）并入首个标题段
    const QString fmOnly = QStringLiteral("---\ntitle: x\n---\n\n## A\na\n\n## B\nb\n");
    SplitOptions fmOpts;
    fmOpts.headingLevel = 2;
    fmOpts.fileNamePrefix = QStringLiteral("p");
    SplitPlan fmPlan = splitMarkdownDocument(fmOnly, fmOpts);
    QVERIFY(fmPlan.ok);
    QCOMPARE(fmPlan.parts.size(), 2);
    QVERIFY(fmPlan.parts[0].content.startsWith(QStringLiteral("---\ntitle: x\n---\n")));
    QVERIFY(fmPlan.parts[0].content.contains(QStringLiteral("## A")));
    QCOMPARE(fmPlan.parts[0].fileName, QStringLiteral("p-01-A.md"));
    QCOMPARE(joinParts(fmPlan), fmOnly);

    // H1 / H3 精确级别
    const QString h1Doc = QStringLiteral("# One\na\n## Sub\nb\n# Two\nc\n");
    SplitOptions h1Opts;
    h1Opts.headingLevel = 1;
    h1Opts.fileNamePrefix = QStringLiteral("p");
    SplitPlan h1 = splitMarkdownDocument(h1Doc, h1Opts);
    QVERIFY(h1.ok);
    QCOMPARE(h1.parts.size(), 2);
    QCOMPARE(h1.parts[0].suggestedTitle, QStringLiteral("One"));
    QCOMPARE(h1.parts[1].suggestedTitle, QStringLiteral("Two"));
    QCOMPARE(joinParts(h1), h1Doc);

    const QString h3Doc = QStringLiteral("### X\nx\n#### Y\ny\n### Z\nz\n");
    SplitOptions h3Opts;
    h3Opts.headingLevel = 3;
    h3Opts.fileNamePrefix = QStringLiteral("p");
    SplitPlan h3 = splitMarkdownDocument(h3Doc, h3Opts);
    QVERIFY(h3.ok);
    QCOMPARE(h3.parts.size(), 2);
    QCOMPARE(h3.parts[0].suggestedTitle, QStringLiteral("X"));
    QCOMPARE(h3.parts[1].suggestedTitle, QStringLiteral("Z"));
    QCOMPARE(joinParts(h3), h3Doc);

    // 无匹配级别：保留整篇并警告
    SplitOptions noMatchOpts;
    noMatchOpts.headingLevel = 1;
    SplitPlan noMatch = splitMarkdownDocument(QStringLiteral("## A\nbody\n"), noMatchOpts);
    QVERIFY(noMatch.ok);
    QCOMPARE(noMatch.parts.size(), 1);
    QCOMPARE(noMatch.parts[0].content, QStringLiteral("## A\nbody\n"));
    QVERIFY(noMatch.warning.contains(QStringLiteral("未找到 H1 标题")));

    // 标题不保留在分段正文内
    SplitOptions stripOpts;
    stripOpts.headingLevel = 2;
    stripOpts.fileNamePrefix = QStringLiteral("p");
    stripOpts.headingIncludedInPart = false;
    SplitPlan strip = splitMarkdownDocument(
        QStringLiteral("## A\nbody A\n## B\n## C\nbody C\n"), stripOpts);
    QVERIFY(strip.ok);
    QCOMPARE(strip.parts.size(), 2);
    QCOMPARE(strip.parts[0].content, QStringLiteral("body A\n"));
    QCOMPARE(strip.parts[0].fileName, QStringLiteral("p-01-A.md"));
    QCOMPARE(strip.parts[1].content, QStringLiteral("body C\n"));
    QCOMPARE(strip.parts[1].fileName, QStringLiteral("p-02-C.md"));
    QVERIFY(strip.warning.contains(QStringLiteral("已跳过无正文的标题分段")));

    // 非法参数与空文档
    SplitOptions bad = opts;
    bad.headingLevel = 0;
    QVERIFY(!splitMarkdownDocument(md, bad).ok);
    QVERIFY(splitMarkdownDocument(md, bad).error.contains(QStringLiteral("标题级别")));
    bad.headingLevel = 7;
    QVERIFY(!splitMarkdownDocument(md, bad).ok);
    SplitPlan empty = splitMarkdownDocument(QStringLiteral(" \n\n\t"), opts);
    QVERIFY(!empty.ok);
    QVERIFY(empty.error.contains(QStringLiteral("内容为空")));
}

void DocToolsTests::splitByLineCountAndFences()
{
    SplitOptions opts;
    opts.mode = SplitMode::ByLineCount;
    opts.linesPerFile = 2;
    opts.fileNamePrefix = QStringLiteral("p");

    const QString basic = QStringLiteral("l1\nl2\nl3\nl4\nl5\n");
    SplitPlan plan = splitMarkdownDocument(basic, opts);
    QVERIFY(plan.ok);
    QCOMPARE(plan.parts.size(), 3);
    QCOMPARE(plan.parts[0].startLine, 1);
    QCOMPARE(plan.parts[0].endLine, 2);
    QCOMPARE(plan.parts[1].startLine, 3);
    QCOMPARE(plan.parts[1].endLine, 4);
    QCOMPARE(plan.parts[2].startLine, 5);
    QCOMPARE(plan.parts[2].endLine, 5);
    QCOMPARE(joinParts(plan), basic);

    // 围栏代码块不截断
    const QString fenceDoc = QStringLiteral("line1\nline2\n```\ncode1\ncode2\n```\nline7\n");
    SplitPlan fencePlan = splitMarkdownDocument(fenceDoc, opts);
    QVERIFY(fencePlan.ok);
    QCOMPARE(fencePlan.parts.size(), 3);
    QCOMPARE(fencePlan.parts[0].content, QStringLiteral("line1\nline2\n"));
    QCOMPARE(fencePlan.parts[1].content, QStringLiteral("```\ncode1\ncode2\n```\n"));
    QCOMPARE(fencePlan.parts[1].startLine, 3);
    QCOMPARE(fencePlan.parts[1].endLine, 6);
    QCOMPARE(fencePlan.parts[2].content, QStringLiteral("line7\n"));
    QCOMPARE(joinParts(fencePlan), fenceDoc);

    // 未闭合围栏延伸到文末
    const QString unclosed = QStringLiteral("a\n```\nb\nc\nd\n");
    SplitPlan unclosedPlan = splitMarkdownDocument(unclosed, opts);
    QVERIFY(unclosedPlan.ok);
    QCOMPARE(unclosedPlan.parts.size(), 1);
    QCOMPARE(unclosedPlan.parts[0].content, unclosed);

    // 跨行 HTML 注释不截断
    const QString commentDoc = QStringLiteral("line1\nline2\n<!--\ncomment\n-->\nline6\n");
    SplitPlan commentPlan = splitMarkdownDocument(commentDoc, opts);
    QVERIFY(commentPlan.ok);
    QCOMPARE(commentPlan.parts.size(), 3);
    QCOMPARE(commentPlan.parts[1].content, QStringLiteral("<!--\ncomment\n-->\n"));
    QCOMPARE(joinParts(commentPlan), commentDoc);

    // front matter 不截断
    const QString fmDoc = QStringLiteral("---\ntitle: x\n---\nbody\n");
    SplitPlan fmPlan = splitMarkdownDocument(fmDoc, opts);
    QVERIFY(fmPlan.ok);
    QCOMPARE(fmPlan.parts.size(), 2);
    QCOMPARE(fmPlan.parts[0].content, QStringLiteral("---\ntitle: x\n---\n"));
    QCOMPARE(fmPlan.parts[1].content, QStringLiteral("body\n"));

    // 首行标题作为文件名
    SplitOptions lineOpts;
    lineOpts.mode = SplitMode::ByLineCount;
    lineOpts.linesPerFile = 1;
    lineOpts.fileNamePrefix = QStringLiteral("p");
    SplitPlan titled = splitMarkdownDocument(QStringLiteral("# 标题\nbody\nfoo\n"), lineOpts);
    QVERIFY(titled.ok);
    QCOMPARE(titled.parts.size(), 3);
    QCOMPARE(titled.parts[0].suggestedTitle, QStringLiteral("标题"));
    QCOMPARE(titled.parts[0].fileName, QStringLiteral("p-01-标题.md"));
    QCOMPARE(titled.parts[1].fileName, QStringLiteral("p-02.md"));

    // 参数校验
    SplitOptions bad = opts;
    bad.linesPerFile = 0;
    SplitPlan badPlan = splitMarkdownDocument(basic, bad);
    QVERIFY(!badPlan.ok);
    QVERIFY(badPlan.error.contains(QStringLiteral("行数")));
}

void DocToolsTests::splitByMaxBytesAndUnicode()
{
    SplitOptions opts;
    opts.mode = SplitMode::ByMaxBytes;
    opts.maxBytes = 1024;
    opts.fileNamePrefix = QStringLiteral("p");

    QString doc;
    for (int i = 0; i < 100; ++i) {
        doc += QStringLiteral("第%1行：中文内容测试一二三四五六七八九十。\n").arg(i);
        QVERIFY(doc.size() > 0);
    }
    QVERIFY(doc.toUtf8().size() > 4000);
    SplitPlan plan = splitMarkdownDocument(doc, opts);
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QVERIFY(plan.parts.size() >= 4);
    QCOMPARE(joinParts(plan), doc);
    for (const SplitPart& part : plan.parts) {
        QVERIFY(part.bytes <= opts.maxBytes);
        QCOMPARE(part.bytes, part.content.toUtf8().size());
        QVERIFY(part.content.endsWith(QLatin1Char('\n')));
        QVERIFY(!part.content.contains(QChar(0xFFFD)));
    }

    // 单行超过上限：独立成段，不无限循环
    const QString giant(1500, QLatin1Char('a'));
    const QString giantDoc = QStringLiteral("short\n") + giant + QStringLiteral("\nend\n");
    SplitPlan giantPlan = splitMarkdownDocument(giantDoc, opts);
    QVERIFY(giantPlan.ok);
    QCOMPARE(giantPlan.parts.size(), 3);
    QCOMPARE(giantPlan.parts[0].content, QStringLiteral("short\n"));
    QCOMPARE(giantPlan.parts[1].content, giant + QStringLiteral("\n"));
    QVERIFY(giantPlan.parts[1].bytes > opts.maxBytes);
    QCOMPARE(giantPlan.parts[2].content, QStringLiteral("end\n"));
    QCOMPARE(joinParts(giantPlan), giantDoc);

    // 围栏代码块整体保留（即使超过字节上限）
    QStringList fenceLines;
    fenceLines << QStringLiteral("a") << QStringLiteral("```");
    for (int i = 0; i < 60; ++i) {
        fenceLines << QStringLiteral("code line 1234567890");
    }
    fenceLines << QStringLiteral("```") << QStringLiteral("tail");
    const QString fenceDoc = fenceLines.join(QLatin1Char('\n')) + QLatin1Char('\n');
    SplitPlan fencePlan = splitMarkdownDocument(fenceDoc, opts);
    QVERIFY(fencePlan.ok);
    QCOMPARE(fencePlan.parts.size(), 2);
    QVERIFY(fencePlan.parts[0].content.startsWith(QStringLiteral("a\n```\n")));
    QVERIFY(fencePlan.parts[0].content.endsWith(QStringLiteral("```\n")));
    QVERIFY(fencePlan.parts[0].bytes > opts.maxBytes);
    QCOMPARE(fencePlan.parts[1].content, QStringLiteral("tail\n"));
    QCOMPARE(joinParts(fencePlan), fenceDoc);

    // 参数下限与校验
    SplitOptions bad = opts;
    bad.maxBytes = 512;
    SplitPlan badPlan = splitMarkdownDocument(doc, bad);
    QVERIFY(!badPlan.ok);
    QVERIFY(badPlan.error.contains(QStringLiteral("1 KB")));
    QVERIFY(splitMarkdownDocument(QStringLiteral("text\n"), opts).ok);
}

void DocToolsTests::splitFileNamesAndValidation()
{
    QCOMPARE(sanitizeFileComponent(QStringLiteral("a/b:c*d?e\"f<g>h|i")),
             QStringLiteral("a-b-c-d-e-f-g-h-i"));
    QCOMPARE(sanitizeFileComponent(QStringLiteral("  .hidden..  ")), QStringLiteral("hidden"));
    QCOMPARE(sanitizeFileComponent(QStringLiteral("CON")), QStringLiteral("_CON"));
    QCOMPARE(sanitizeFileComponent(QStringLiteral("con.txt")), QStringLiteral("_con.txt"));
    QCOMPARE(sanitizeFileComponent(QStringLiteral("COM1")), QStringLiteral("_COM1"));
    QCOMPARE(sanitizeFileComponent(QStringLiteral("中文 标题")), QStringLiteral("中文-标题"));
    QCOMPARE(sanitizeFileComponent(QString(120, QLatin1Char('a'))).size(), 80);
    const QString emoji = QString::fromUtf8("\xF0\x9F\x98\x80");
    const QString emojiName = sanitizeFileComponent(QString(emoji).repeated(20), 9);
    QCOMPARE(emojiName.size(), 8);

    SplitOptions opts;
    opts.headingLevel = 2;
    opts.fileNamePrefix = QStringLiteral("my/doc");

    // 非法前缀字符清理 + 中文标题保留
    SplitPlan plan = splitMarkdownDocument(
        QStringLiteral("## 第一节 概述\n内容一\n\n## 第二节\n内容二\n"), opts);
    QVERIFY(plan.ok);
    QCOMPARE(plan.parts.size(), 2);
    QCOMPARE(plan.parts[0].fileName, QStringLiteral("my-doc-01-第一节-概述.md"));
    QCOMPARE(plan.parts[1].fileName, QStringLiteral("my-doc-02-第二节.md"));

    // 保留名前缀、空白/非法前缀回退
    SplitOptions reserved;
    reserved.headingLevel = 2;
    reserved.fileNamePrefix = QStringLiteral("CON");
    SplitPlan r1 = splitMarkdownDocument(QStringLiteral("## A\na\n"), reserved);
    QVERIFY(r1.ok);
    QCOMPARE(r1.parts[0].fileName, QStringLiteral("_CON-01-A.md"));

    SplitOptions blankPrefix;
    blankPrefix.headingLevel = 2;
    blankPrefix.fileNamePrefix = QStringLiteral("   ");
    SplitPlan r2 = splitMarkdownDocument(QStringLiteral("## A\na\n"), blankPrefix);
    QVERIFY(r2.ok);
    QCOMPARE(r2.parts[0].fileName, QStringLiteral("part-01-A.md"));

    SplitOptions illegalPrefix;
    illegalPrefix.headingLevel = 2;
    illegalPrefix.fileNamePrefix = QStringLiteral("///");
    SplitPlan r3 = splitMarkdownDocument(QStringLiteral("## A\na\n"), illegalPrefix);
    QVERIFY(r3.ok);
    QCOMPARE(r3.parts[0].fileName, QStringLiteral("part-01-A.md"));

    // 超长标题截断后总基名 <= 80 字符
    const QString longTitle = QString(100, QChar(0x6807)); // “标”
    SplitOptions longOpts;
    longOpts.headingLevel = 2;
    longOpts.fileNamePrefix = QStringLiteral("p");
    SplitPlan longPlan = splitMarkdownDocument(
        QStringLiteral("## ") + longTitle + QStringLiteral("\nbody\n"), longOpts);
    QVERIFY(longPlan.ok);
    QVERIFY(longPlan.parts[0].fileName.endsWith(QStringLiteral(".md")));
    QVERIFY(longPlan.parts[0].fileName.size() - 3 <= 80);
    QVERIFY(longPlan.parts[0].fileName.startsWith(QStringLiteral("p-01-")));

    // 标题作为文件名关闭 / 空标题回退编号
    SplitOptions noTitleOpts = opts;
    noTitleOpts.fileNamePrefix = QStringLiteral("p");
    noTitleOpts.useHeadingAsFilename = false;
    SplitPlan noTitle = splitMarkdownDocument(QStringLiteral("## A\na\n"), noTitleOpts);
    QCOMPARE(noTitle.parts[0].fileName, QStringLiteral("p-01.md"));
    SplitPlan emptyTitle = splitMarkdownDocument(QStringLiteral("## \na\n"), noTitleOpts);
    QCOMPARE(emptyTitle.parts[0].fileName, QStringLiteral("p-01.md"));
    SplitOptions defaultPrefix;
    defaultPrefix.headingLevel = 2;
    defaultPrefix.useHeadingAsFilename = true;
    defaultPrefix.fileNamePrefix = QString();
    SplitPlan fallback = splitMarkdownDocument(QStringLiteral("## \na\n"), defaultPrefix);
    QCOMPARE(fallback.parts[0].fileName, QStringLiteral("part-01.md"));

    // 编号位宽随数量扩展：100 段使用 3 位编号
    QString hundred;
    for (int i = 0; i < 100; ++i) {
        hundred += QStringLiteral("line%1\n").arg(i);
    }
    SplitOptions lineOpts;
    lineOpts.mode = SplitMode::ByLineCount;
    lineOpts.linesPerFile = 1;
    lineOpts.fileNamePrefix = QStringLiteral("p");
    lineOpts.useHeadingAsFilename = false;
    SplitPlan many = splitMarkdownDocument(hundred, lineOpts);
    QVERIFY(many.ok);
    QCOMPARE(many.parts.size(), 100);
    QCOMPARE(many.parts.first().fileName, QStringLiteral("p-001.md"));
    QCOMPARE(many.parts.last().fileName, QStringLiteral("p-100.md"));
    QCOMPARE(joinParts(many), hundred);
}

void DocToolsTests::splitPerformanceLargeDocument()
{
    QString md;
    md.reserve(650 * 1024);
    int section = 0;
    while (md.size() < 600 * 1024) {
        md += QStringLiteral("## 章节 %1\n\n").arg(section);
        for (int p = 0; p < 6; ++p) {
            md += QStringLiteral(
                      "这是第 %1 节第 %2 段性能测试文本，包含中文、English words、数字 1234567890 与标点符号，用于验证大文档拆分耗时与内容完整性。\n\n")
                      .arg(section)
                      .arg(p);
        }
        ++section;
    }
    const QString normalized = md;

    SplitOptions headingOpts;
    headingOpts.mode = SplitMode::ByHeadingLevel;
    headingOpts.headingLevel = 2;
    headingOpts.fileNamePrefix = QStringLiteral("perf");
    QElapsedTimer timer;
    timer.start();
    SplitPlan headingPlan = splitMarkdownDocument(md, headingOpts);
    const qint64 headingMs = timer.elapsed();
    QVERIFY(headingPlan.ok);
    QCOMPARE(headingPlan.parts.size(), section);
    QCOMPARE(joinParts(headingPlan), normalized);
    QVERIFY2(headingMs < 3000, qPrintable(QStringLiteral("heading split took %1 ms").arg(headingMs)));

    SplitOptions lineOpts;
    lineOpts.mode = SplitMode::ByLineCount;
    lineOpts.linesPerFile = 500;
    lineOpts.fileNamePrefix = QStringLiteral("perf");
    timer.restart();
    SplitPlan linePlan = splitMarkdownDocument(md, lineOpts);
    const qint64 lineMs = timer.elapsed();
    QVERIFY(linePlan.ok);
    QCOMPARE(joinParts(linePlan), normalized);
    QVERIFY2(lineMs < 3000, qPrintable(QStringLiteral("line split took %1 ms").arg(lineMs)));

    SplitOptions byteOpts;
    byteOpts.mode = SplitMode::ByMaxBytes;
    byteOpts.maxBytes = 64 * 1024;
    byteOpts.fileNamePrefix = QStringLiteral("perf");
    timer.restart();
    SplitPlan bytePlan = splitMarkdownDocument(md, byteOpts);
    const qint64 byteMs = timer.elapsed();
    QVERIFY(bytePlan.ok);
    QCOMPARE(joinParts(bytePlan), normalized);
    for (const SplitPart& part : bytePlan.parts) {
        QVERIFY(part.bytes <= byteOpts.maxBytes);
    }
    QVERIFY2(byteMs < 3000, qPrintable(QStringLiteral("byte split took %1 ms").arg(byteMs)));
}

void DocToolsTests::loadingOverlayComponent()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QString());
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QString());

    DocumentTab tab;
    tab.resize(1000, 640);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.setUntitledText(QStringLiteral(
        "# 青墨 QingMo\n\n这是一段用于展示加载遮罩的示例文档。\n\n"
        "- 支持亮色与暗色主题\n- 卡片式遮罩与旋转进度\n- 分块预览确定性进度条\n\n"
        "> 打开大文档时自动显示加载态。\n"));
    tab.show();
    QTest::qWaitForWindowExposed(&tab);
    QCoreApplication::processEvents();

    LoadingOverlay* overlay = tab.loadingOverlay();
    QVERIFY(overlay != nullptr);
    QCOMPARE(overlay->objectName(), QStringLiteral("LoadingOverlay"));
    QCOMPARE(overlay->parentWidget(), static_cast<QWidget*>(&tab));
    QVERIFY(!overlay->isVisible());
    QVERIFY(tab.previewLoadingOverlay() != nullptr);
    QCOMPARE(tab.previewLoadingOverlay()->objectName(), QStringLiteral("PreviewLoadingOverlay"));
    QCOMPARE(tab.previewLoadingOverlay()->focusPolicy(), Qt::NoFocus);
    QCOMPARE(tab.previewLoadingOverlay()->presentation(), LoadingOverlay::Presentation::PreviewPill);
    QVERIFY(tab.previewLoadingOverlay()->testAttribute(Qt::WA_TransparentForMouseEvents));
    QCOMPARE(overlay->presentation(), LoadingOverlay::Presentation::FullCard);

    overlay->showIndeterminate(QStringLiteral("正在加载文档…"), QStringLiteral("large-doc.md · 300.0 KB"));
    QCoreApplication::processEvents();
    QVERIFY(overlay->isVisible());
    QVERIFY(overlay->isActive());
    QVERIFY(!overlay->isProgressMode());
    QCOMPARE(overlay->title(), QStringLiteral("正在加载文档…"));
    QCOMPARE(overlay->detail(), QStringLiteral("large-doc.md · 300.0 KB"));
    QVERIFY(overlay->isAnimationRunning());
    QVERIFY(!overlay->accessibleName().isEmpty());
    QVERIFY(!overlay->toolTip().isEmpty());
    saveShot(tab, QStringLiteral("loading_light.png"));

    tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    QCoreApplication::processEvents();
    QVERIFY(overlay->theme().dark);
    QVERIFY(overlay->isAnimationRunning());
    saveShot(tab, QStringLiteral("loading_dark.png"));

    // 输入拦截：点击与按键不落入编辑器
    const QString before = tab.editor()->toPlainText();
    QTest::mouseClick(overlay, Qt::LeftButton, Qt::NoModifier, overlay->rect().center());
    QTest::keyClick(overlay, Qt::Key_A);
    QCOMPARE(tab.editor()->toPlainText(), before);
    QVERIFY(overlay->isVisible());

    // 确定性进度
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    overlay->showProgress(QStringLiteral("正在渲染预览 5/12"), 42,
                          QStringLiteral("分块生成预览，界面保持可操作"));
    QCoreApplication::processEvents();
    QVERIFY(overlay->isProgressMode());
    QCOMPARE(overlay->progress(), 42);
    QCOMPARE(overlay->title(), QStringLiteral("正在渲染预览 5/12"));
    QVERIFY(overlay->accessibleDescription().contains(QStringLiteral("42%")));
    saveShot(tab, QStringLiteral("progress.png"));
    tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
    QCoreApplication::processEvents();
    saveShot(tab, QStringLiteral("progress_dark.png"));
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);

    overlay->showProgress(QStringLiteral("正在渲染预览 1/1"), 150, QString());
    QCOMPARE(overlay->progress(), 100);
    overlay->showProgress(QStringLiteral("正在渲染预览 0/1"), -5, QString());
    QCOMPARE(overlay->progress(), 0);

    // 淡出后隐藏
    overlay->showProgress(QStringLiteral("正在渲染预览 12/12"), 100, QStringLiteral("预览渲染完成"));
    overlay->hideAnimated(80);
    QTRY_VERIFY_WITH_TIMEOUT(!overlay->isActive(), 2000);
    QVERIFY(!overlay->isVisible());

    // 减少动效：不启动 spinner，淡出直接隐藏
    {
        ScopedEnvVar reduced("QINGMO_REDUCE_MOTION", QStringLiteral("1"));
        QWidget host;
        host.resize(420, 280);
        host.show();
        QTest::qWaitForWindowExposed(&host);
        LoadingOverlay reducedOverlay(&host);
        reducedOverlay.setTheme(makeThemeById(QStringLiteral("simple")));
        QVERIFY(reducedOverlay.isReduceMotion());
        reducedOverlay.showIndeterminate(QStringLiteral("正在加载文档…"), QStringLiteral("reduce motion"));
        QCoreApplication::processEvents();
        QVERIFY(reducedOverlay.isVisible());
        QVERIFY(!reducedOverlay.isAnimationRunning());
        QTest::qWait(30);
        QVERIFY(!reducedOverlay.isAnimationRunning());
        reducedOverlay.hideAnimated(100);
        QVERIFY(!reducedOverlay.isActive());
        QVERIFY(!reducedOverlay.isVisible());
        QVERIFY(!reducedOverlay.isAnimationRunning());
    }

    // 恢复后正常启动动画定时器
    {
        QWidget host;
        host.resize(420, 280);
        host.show();
        QTest::qWaitForWindowExposed(&host);
        LoadingOverlay animated(&host);
        QVERIFY(!animated.isReduceMotion());
        animated.showIndeterminate(QStringLiteral("正在加载文档…"));
        QCoreApplication::processEvents();
        QVERIFY(animated.isVisible());
        QVERIFY(animated.isAnimationRunning());
        animated.hideNow();
        QVERIFY(!animated.isAnimationRunning());
        QVERIFY(!animated.isVisible());
    }

    // 新视觉/API：主卡（文件名、队列、真实阶段、无障碍文案与平滑进度）
    {
        ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QString());
        QWidget host;
        host.resize(1000, 680);
        host.setAttribute(Qt::WA_StyledBackground, true);
        const Theme lightTheme = makeThemeById(QStringLiteral("simple"));
        host.setStyleSheet(QStringLiteral("background-color: %1;").arg(lightTheme.windowBg.name()));
        host.show();
        QTest::qWaitForWindowExposed(&host);

        LoadingOverlay card(&host);
        card.setTheme(lightTheme);
        QCOMPARE(card.presentation(), LoadingOverlay::Presentation::FullCard);
        card.setFileInfo(QStringLiteral("2026年度产品设计与技术规划长文档名称.markdown"));
        QCOMPARE(card.fileName(), QStringLiteral("2026年度产品设计与技术规划长文档名称.markdown"));
        QCOMPARE(card.fileExtension(), QStringLiteral("MARKDOWN"));
        card.setQueueInfo(2, 5);
        QCOMPARE(card.queueCurrent(), 2);
        QCOMPARE(card.queueTotal(), 5);
        card.setStage(1, 4, QStringLiteral("正在读取文件 · 1.2 MB"));
        QCOMPARE(card.stageIndex(), 1);
        QCOMPARE(card.stageTotal(), 4);
        QCOMPARE(card.stageDetail(), QStringLiteral("正在读取文件 · 1.2 MB"));
        card.showProgress(QStringLiteral("正在打开文档"), 42);
        QCoreApplication::processEvents();
        QVERIFY(card.isVisible());
        QVERIFY(card.isProgressMode());
        QCOMPARE(card.progress(), 42);
        QVERIFY(card.isAnimationRunning());
        QVERIFY(card.accessibleName().contains(QStringLiteral("正在打开文档")));
        QVERIFY(card.accessibleName().contains(QStringLiteral("长文档名称.markdown")));
        QVERIFY(card.accessibleName().contains(QStringLiteral("第 2 / 5 个文件")));
        QVERIFY(card.accessibleDescription().contains(QStringLiteral("正在读取文件")));
        QVERIFY(card.accessibleDescription().contains(QStringLiteral("42%")));
        QVERIFY(card.toolTip().contains(QStringLiteral("第 2 / 5 个文件")));
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(card.displayedPercent() - 42.0) < 0.5, 1500);
        saveShot(host, QStringLiteral("loading_card_light.png"));

        const Theme darkTheme = makeThemeById(QStringLiteral("ink"));
        host.setStyleSheet(QStringLiteral("background-color: %1;").arg(darkTheme.windowBg.name()));
        card.setTheme(darkTheme);
        QCoreApplication::processEvents();
        QVERIFY(card.theme().dark);
        saveShot(host, QStringLiteral("loading_card_dark.png"));

        // 不确定态（多文件/长文件名/阶段）暗色
        card.setQueueInfo(3, 5);
        card.setStage(2, 4, QStringLiteral("正在解析 Markdown"));
        card.showIndeterminate(QStringLiteral("正在解析 Markdown"),
                               QStringLiteral("正在准备编辑与预览"));
        QCoreApplication::processEvents();
        QVERIFY(!card.isProgressMode());
        QVERIFY(card.isAnimationRunning());
        QTest::qWait(260);
        saveShot(host, QStringLiteral("loading_indeterminate_dark.png"));

        // 完成态：对勾描边 + 停留 + 淡出；帧定时器在完成态停止
        card.setTheme(lightTheme);
        host.setStyleSheet(QStringLiteral("background-color: %1;").arg(lightTheme.windowBg.name()));
        card.setFileInfo(QStringLiteral("report.md"));
        card.setQueueInfo(1, 1);
        card.setStage(3, 4, QStringLiteral("准备就绪"));
        card.showCompleted();
        QCOMPARE(card.title(), QStringLiteral("已就绪"));
        QVERIFY(card.isCompleted());
        QCOMPARE(card.progress(), 100);
        QVERIFY(!card.isAnimationRunning());
        QTest::qWait(260);
        QVERIFY(card.isActive());
        saveShot(host, QStringLiteral("loading_completed_light.png"));
        QTRY_VERIFY_WITH_TIMEOUT(!card.isVisible(), 2500);
        QVERIFY(!card.isActive());
        QVERIFY(!card.isAnimationRunning());

        // 窄窗 320 / 240 + 长文件名中间省略保留扩展名
        QWidget narrow;
        narrow.resize(320, 360);
        narrow.setAttribute(Qt::WA_StyledBackground, true);
        narrow.setStyleSheet(QStringLiteral("background-color: %1;").arg(lightTheme.windowBg.name()));
        narrow.show();
        QTest::qWaitForWindowExposed(&narrow);
        LoadingOverlay narrowOverlay(&narrow);
        narrowOverlay.setTheme(lightTheme);
        narrowOverlay.setFileInfo(QStringLiteral("very-long-file-name-example-final.markdown"));
        narrowOverlay.setQueueInfo(2, 5);
        narrowOverlay.setStage(1, 4, QStringLiteral("正在读取文件 · 1.2 MB"));
        narrowOverlay.showProgress(QStringLiteral("正在打开文档"), 58);
        QTest::qWait(230);
        saveShot(narrow, QStringLiteral("loading_narrow_320.png"));
        narrowOverlay.hideNow();

        QWidget narrow2;
        narrow2.resize(240, 360);
        narrow2.setAttribute(Qt::WA_StyledBackground, true);
        const Theme darkTheme2 = makeThemeById(QStringLiteral("ink"));
        narrow2.setStyleSheet(QStringLiteral("background-color: %1;").arg(darkTheme2.windowBg.name()));
        narrow2.show();
        QTest::qWaitForWindowExposed(&narrow2);
        LoadingOverlay narrowOverlay2(&narrow2);
        narrowOverlay2.setTheme(darkTheme2);
        narrowOverlay2.setFileInfo(QStringLiteral("notes.md"));
        narrowOverlay2.setQueueInfo(1, 3);
        narrowOverlay2.setStage(2, 4, QStringLiteral("正在解析 Markdown"));
        narrowOverlay2.showProgress(QStringLiteral("正在打开文档"), 35);
        QTest::qWait(230);
        saveShot(narrow2, QStringLiteral("loading_narrow_240_dark.png"));
        narrowOverlay2.hideNow();
    }

    // 预览胶囊：非阻塞、无焦点、鼠标穿透、无障碍文案、完成自动淡出
    {
        ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QString());
        QWidget host;
        host.resize(1000, 360);
        host.setAttribute(Qt::WA_StyledBackground, true);
        const Theme lightTheme = makeThemeById(QStringLiteral("simple"));
        host.setStyleSheet(QStringLiteral("background-color: %1;").arg(lightTheme.windowBg.name()));
        host.show();
        QTest::qWaitForWindowExposed(&host);
        LoadingOverlay pill(&host);
        pill.setTheme(lightTheme);
        pill.setPresentation(LoadingOverlay::Presentation::PreviewPill);
        QCOMPARE(pill.presentation(), LoadingOverlay::Presentation::PreviewPill);
        QVERIFY(pill.testAttribute(Qt::WA_TransparentForMouseEvents));
        QCOMPARE(pill.focusPolicy(), Qt::NoFocus);
        pill.showProgress(QStringLiteral("正在渲染预览 5/12"), 42);
        QCoreApplication::processEvents();
        QVERIFY(pill.isVisible());
        QVERIFY(pill.isProgressMode());
        QVERIFY(pill.isAnimationRunning());
        QVERIFY(pill.accessibleName().contains(QStringLiteral("预览正在渲染 42%")));
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(pill.displayedPercent() - 42.0) < 0.5, 1500);
        saveShot(host, QStringLiteral("loading_pill_light.png"));

        const Theme darkTheme = makeThemeById(QStringLiteral("ink"));
        host.setStyleSheet(QStringLiteral("background-color: %1;").arg(darkTheme.windowBg.name()));
        pill.setTheme(darkTheme);
        QCoreApplication::processEvents();
        saveShot(host, QStringLiteral("loading_pill_dark.png"));

        pill.showIndeterminate(QStringLiteral("正在准备预览…"));
        QCoreApplication::processEvents();
        QVERIFY(!pill.isProgressMode());
        QTest::qWait(200);
        saveShot(host, QStringLiteral("loading_pill_indeterminate_dark.png"));

        pill.showCompleted();
        QCOMPARE(pill.title(), QStringLiteral("预览已就绪"));
        QVERIFY(pill.isCompleted());
        QCOMPARE(pill.progress(), 100);
        QVERIFY(!pill.isAnimationRunning());
        QTRY_VERIFY_WITH_TIMEOUT(!pill.isVisible(), 2500);
        QVERIFY(!pill.isActive());

        QWidget compactHost;
        compactHost.resize(240, 260);
        compactHost.setAttribute(Qt::WA_StyledBackground, true);
        compactHost.setStyleSheet(QStringLiteral("background-color: %1;").arg(lightTheme.windowBg.name()));
        compactHost.show();
        QTest::qWaitForWindowExposed(&compactHost);
        LoadingOverlay compactPill(&compactHost);
        compactPill.setTheme(lightTheme);
        compactPill.setPresentation(LoadingOverlay::Presentation::PreviewPill);
        compactPill.showProgress(QStringLiteral("正在渲染预览 5/12"), 42);
        QTest::qWait(230);
        saveShot(compactHost, QStringLiteral("loading_pill_compact.png"));
        compactPill.hideNow();
    }

    // 减少动效：进度直跳、完成态静态停 120ms 后 hideNow
    {
        ScopedEnvVar reduced("QINGMO_REDUCE_MOTION", QStringLiteral("1"));
        QWidget host;
        host.resize(320, 360);
        host.setAttribute(Qt::WA_StyledBackground, true);
        const Theme lightTheme = makeThemeById(QStringLiteral("simple"));
        host.setStyleSheet(QStringLiteral("background-color: %1;").arg(lightTheme.windowBg.name()));
        host.show();
        QTest::qWaitForWindowExposed(&host);
        LoadingOverlay reducedOverlay(&host);
        reducedOverlay.setTheme(lightTheme);
        reducedOverlay.setFileInfo(QStringLiteral("long-document-name-final.markdown"));
        reducedOverlay.setQueueInfo(2, 5);
        reducedOverlay.setStage(1, 4, QStringLiteral("正在读取文件 · 1.2 MB"));
        reducedOverlay.showProgress(QStringLiteral("正在打开文档"), 37);
        QCoreApplication::processEvents();
        QVERIFY(reducedOverlay.isReduceMotion());
        QVERIFY(reducedOverlay.isVisible());
        QVERIFY(!reducedOverlay.isAnimationRunning());
        QCOMPARE(reducedOverlay.progress(), 37);
        QVERIFY(qAbs(reducedOverlay.displayedPercent() - 37.0) < 0.01);
        saveShot(host, QStringLiteral("loading_reduce_motion_narrow.png"));
        reducedOverlay.setCompleted(true);
        QVERIFY(reducedOverlay.isCompleted());
        QVERIFY(!reducedOverlay.isAnimationRunning());
        QTest::qWait(40);
        QVERIFY(reducedOverlay.isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!reducedOverlay.isVisible(), 800);
        QVERIFY(!reducedOverlay.isActive());
        QVERIFY(!reducedOverlay.isAnimationRunning());
    }
}

void DocToolsTests::documentTabLargeFileLoading()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QString());
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QString());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 小文档：不显示遮罩，同步预览，无进度信号
    const QString smallPath = dir.filePath(QStringLiteral("small.md"));
    QVERIFY(writeUtf8File(smallPath, QStringLiteral("# 小文档\n\n正文内容\n")));

    DocumentTab tab;
    tab.resize(900, 600);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QTest::qWaitForWindowExposed(&tab);
    QCoreApplication::processEvents();
    tab.setLoadingMinDisplayMs(0);

    QSignalSpy loadingSpy(&tab, SIGNAL(loadingChanged(bool)));
    QSignalSpy progressSpy(&tab, SIGNAL(previewProgressChanged(int,int,int)));
    QSignalSpy renderingSpy(&tab, SIGNAL(previewRenderingChanged(bool)));
    QSignalSpy stageSpy(&tab, &DocumentTab::loadStageChanged);

    QCOMPARE(tab.loadingOverlay()->presentation(), LoadingOverlay::Presentation::FullCard);
    QCOMPARE(tab.previewLoadingOverlay()->presentation(), LoadingOverlay::Presentation::PreviewPill);
    QVERIFY(tab.previewLoadingOverlay()->testAttribute(Qt::WA_TransparentForMouseEvents));
    QCOMPARE(tab.previewLoadingOverlay()->focusPolicy(), Qt::NoFocus);

    QString error;
    QVERIFY2(tab.loadFile(smallPath, &error), qPrintable(error));
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QCOMPARE(loadingSpy.count(), 0);
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Ready);
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("正文内容")));
    QCoreApplication::processEvents();
    QVERIFY(!tab.isPreviewRendering());
    QVERIFY(!tab.previewLoadingOverlay()->isVisible());
    QCOMPARE(progressSpy.count(), 0);
    QCOMPARE(renderingSpy.count(), 0);
    QVERIFY(stageSpy.count() >= 3);
    QCOMPARE(stageSpy.last().at(0).value<DocumentTab::LoadStage>(), DocumentTab::LoadStage::Ready);

    // 大文档（>= 256 KiB 字节）：主遮罩真实阶段 + 交棒预览胶囊 + 真实分块完成
    const QString largePath = dir.filePath(QStringLiteral("large-bytes.md"));
    const QString tailSentinel = QStringLiteral("LARGE_TAIL_SENTINEL_9F3A");
    const QString largeContent = makeLargeMarkdownChinese(300 * 1024)
        + QStringLiteral("\n\n末尾哨兵 %1\n").arg(tailSentinel);
    QVERIFY(writeUtf8File(largePath, largeContent));
    QVERIFY(QFileInfo(largePath).size() >= DocumentTab::kLargeFileLoadBytes);

    QStringList titles;
    QList<int> overlayPercents;
    QStringList detailTitles;
    bool overlayActiveAtProgress = false;
    bool tailPresentAt100 = false;
    bool tailPresentOnRenderFinished = false;
    QMetaObject::Connection progressConn = connect(
        &tab, &DocumentTab::previewProgressChanged, this, [&](int percent, int, int) {
            titles.append(tab.previewLoadingOverlay()->title());
            overlayPercents.append(tab.previewLoadingOverlay()->progress());
            detailTitles.append(tab.previewLoadingOverlay()->detail());
            overlayActiveAtProgress = overlayActiveAtProgress
                || tab.previewLoadingOverlay()->isVisible() || tab.previewLoadingOverlay()->isActive();
            if (percent == 100) {
                tailPresentAt100 = tab.preview()->toPlainText().contains(tailSentinel);
            }
        });
    QMetaObject::Connection renderConn = connect(
        &tab, &DocumentTab::previewRenderingChanged, this, [&](bool active) {
            if (!active) {
                tailPresentOnRenderFinished = tab.preview()->toPlainText().contains(tailSentinel);
            }
        });

    loadingSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    stageSpy.clear();
    QVERIFY2(tab.loadFile(largePath, &error), qPrintable(error));
    // 同步入口复用统一阶段逻辑：源文档已装入，预览准备异步进行中
    QVERIFY(tab.editor()->toPlainText().size() >= largeContent.size() - 16);
    QVERIFY(tab.editor()->toPlainText().contains(tailSentinel));
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::PreparingPreview);
    QCOMPARE(loadingSpy.count(), 1);
    QCOMPARE(loadingSpy.at(0).at(0).toBool(), true);
    QVERIFY(tab.isLoading());
    QVERIFY(tab.loadingOverlay()->isVisible());
    QVERIFY(!tab.loadingOverlay()->isProgressMode());
    QCOMPARE(tab.loadingOverlay()->fileName(), QStringLiteral("large-bytes.md"));
    QCOMPARE(tab.loadingOverlay()->fileExtension(), QStringLiteral("MD"));
    QCOMPARE(tab.loadingOverlay()->stageIndex(), 2);
    QCOMPARE(tab.loadingOverlay()->stageTotal(), 4);
    QVERIFY(tab.loadingOverlay()->title().contains(QStringLiteral("正在打开文档")));
    QVERIFY(tab.isPreviewRendering());
    QCOMPARE(renderingSpy.count(), 1);
    QCOMPARE(renderingSpy.at(0).at(0).toBool(), true);
    QCOMPARE(progressSpy.count(), 0); // 真实分块计数形成前不伪造百分比

    // 主遮罩在真实准备完成（分块就绪）后才交棒：等待首个真实 0/total 进度事件
    QTRY_VERIFY_WITH_TIMEOUT(progressSpy.count() >= 1, 20000);
    QCOMPARE(progressSpy.first().at(0).toInt(), 0);
    QCOMPARE(progressSpy.first().at(1).toInt(), 0);
    const int totalChunks = progressSpy.first().at(2).toInt();
    QVERIFY(totalChunks >= 2);
    QVERIFY(tab.previewLoadingOverlay()->isActive() || progressSpy.count() >= 2);
    QVERIFY(tab.previewLoadingOverlay()->isProgressMode());
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isLoading(), 3000);
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QCOMPARE(loadingSpy.count(), 2);
    QCOMPARE(loadingSpy.at(0).at(0).toBool(), true);
    QCOMPARE(loadingSpy.at(1).at(0).toBool(), false);

    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
    QVERIFY(tailPresentAt100);
    QVERIFY(tailPresentOnRenderFinished);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);
    disconnect(progressConn);
    disconnect(renderConn);
    QVERIFY(progressSpy.count() >= 2);
    const QList<QVariant> lastProgress = progressSpy.last();
    QCOMPARE(lastProgress.at(0).toInt(), 100);
    QCOMPARE(lastProgress.at(2).toInt(), totalChunks);
    QCOMPARE(lastProgress.at(1).toInt(), totalChunks);
    int previous = -1;
    for (int i = 0; i < progressSpy.count(); ++i) {
        const int pct = progressSpy.at(i).at(0).toInt();
        QVERIFY(pct >= previous);
        QVERIFY(pct >= 0 && pct <= 100);
        previous = pct;
    }
    QVERIFY(overlayActiveAtProgress);
    QVERIFY(!titles.isEmpty());
    QCOMPARE(titles.first(), QStringLiteral("正在渲染预览 0/%1").arg(totalChunks));
    QCOMPARE(titles.last(), QStringLiteral("正在渲染预览 %1/%2").arg(totalChunks).arg(totalChunks));
    QCOMPARE(overlayPercents.first(), 0);
    QCOMPARE(overlayPercents.last(), 100);
    QVERIFY(!detailTitles.first().isEmpty());
    QCOMPARE(renderingSpy.count(), 2);
    QCOMPARE(renderingSpy.at(0).at(0).toBool(), true);
    QCOMPARE(renderingSpy.at(1).at(0).toBool(), false);
    // 真实阶段按序推进
    QVector<DocumentTab::LoadStage> seenStages;
    for (int i = 0; i < stageSpy.count(); ++i) {
        seenStages.append(stageSpy.at(i).at(0).value<DocumentTab::LoadStage>());
    }
    const QVector<DocumentTab::LoadStage> requiredStages = {
        DocumentTab::LoadStage::Queued, DocumentTab::LoadStage::Reading,
        DocumentTab::LoadStage::SourceReady, DocumentTab::LoadStage::PreparingPreview,
        DocumentTab::LoadStage::FillingPreview, DocumentTab::LoadStage::Finalize,
        DocumentTab::LoadStage::Ready
    };
    int lastStagePos = -1;
    for (DocumentTab::LoadStage stage : requiredStages) {
        const int pos = seenStages.indexOf(stage);
        QVERIFY2(pos > lastStagePos, qPrintable(QStringLiteral("stage %1 pos %2").arg(int(stage)).arg(pos)));
        lastStagePos = pos;
    }
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Ready);

    // 字符阈值（>=128K 字符但文件字节 <256KiB ASCII）
    const QString mediumPath = dir.filePath(QStringLiteral("large-chars.md"));
    const QString mediumContent = makeLargeMarkdownAscii(150 * 1024);
    QVERIFY(writeUtf8File(mediumPath, mediumContent));
    QVERIFY(QFileInfo(mediumPath).size() < DocumentTab::kLargeFileLoadBytes);
    QVERIFY(mediumContent.size() >= DocumentTab::kLargeDocLoadChars);
    loadingSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    QVERIFY2(tab.loadFile(mediumPath, &error), qPrintable(error));
    QCOMPARE(loadingSpy.count(), 1);
    QCOMPARE(loadingSpy.at(0).at(0).toBool(), true);
    QVERIFY(tab.isLoading());
    QVERIFY(tab.loadingOverlay()->isVisible());
    QVERIFY(tab.isPreviewRendering());
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isLoading(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);
    QCOMPARE(loadingSpy.count(), 2);
    QCOMPARE(loadingSpy.at(0).at(0).toBool(), true);
    QCOMPARE(loadingSpy.at(1).at(0).toBool(), false);

    // 预览隐藏（SourceOnly）：不启动预览进度，真实完成进入完成态并受最短展示防闪烁约束
    tab.setPreviewVisible(false);
    tab.setLoadingMinDisplayMs(250);
    loadingSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    QElapsedTimer sourceOnlyClock;
    sourceOnlyClock.start();
    QVERIFY2(tab.loadFile(largePath, &error), qPrintable(error));
    QVERIFY(tab.isLoading());
    QVERIFY(tab.loadingOverlay()->isVisible());
    QCOMPARE(loadingSpy.count(), 1);
    QCOMPARE(loadingSpy.at(0).at(0).toBool(), true);
    QVERIFY(!tab.isPreviewRendering());
    QCOMPARE(renderingSpy.count(), 0);
    QCOMPARE(progressSpy.count(), 0);
    QVERIFY(!tab.previewLoadingOverlay()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(tab.loadingOverlay()->isCompleted(), 2000);
    QVERIFY(tab.isLoading());
    QCOMPARE(loadingSpy.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isLoading(), 3000);
    QVERIFY(sourceOnlyClock.elapsed() >= 250);
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QCOMPARE(loadingSpy.count(), 2);
    QCOMPARE(loadingSpy.at(1).at(0).toBool(), false);
    QCOMPARE(renderingSpy.count(), 0);
    QCOMPARE(progressSpy.count(), 0);
    QVERIFY(!tab.previewLoadingOverlay()->isVisible());
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Ready);
    tab.setLoadingMinDisplayMs(0);
    tab.setPreviewVisible(true);

    // 加载失败不残留遮罩；失败于显示前不发 loadingChanged
    loadingSpy.clear();
    QVERIFY(!tab.loadFile(dir.filePath(QStringLiteral("missing.md")), &error));
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QCOMPARE(loadingSpy.count(), 0);
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Failed);

    // 已显示遮罩后失败：若发过 true 必须配对 false
    const QString binaryPath = dir.filePath(QStringLiteral("large-binary.md"));
    QVERIFY(writeRawFile(binaryPath, QByteArray(300 * 1024, '\0')));
    loadingSpy.clear();
    QVERIFY(!tab.loadFile(binaryPath, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(loadingSpy.count(), 2);
    QCOMPARE(loadingSpy.at(0).at(0).toBool(), true);
    QCOMPARE(loadingSpy.at(1).at(0).toBool(), false);
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Failed);
}

void DocToolsTests::documentTabAsyncLoadingAndCancellation()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QString());
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QStringLiteral("0"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString tailA = QStringLiteral("ASYNC_TAIL_SENTINEL_7C1E");
    const QString tailB = QStringLiteral("B_TAIL_SENTINEL_2D44");
    const QString bigA = makeLargeMarkdownChinese(700 * 1024)
        + QStringLiteral("\n\n末尾哨兵 %1\n").arg(tailA);
    const QString bigB = makeLargeMarkdownChinese(300 * 1024)
        + QStringLiteral("\n\n另一个末尾 %1\n").arg(tailB);
    const QString smallC = QStringLiteral("# 小文档 C\n\nC_BODY_SENTINEL\n");
    const QString pathA = dir.filePath(QStringLiteral("big-a.md"));
    const QString pathB = dir.filePath(QStringLiteral("big-b.md"));
    const QString pathC = dir.filePath(QStringLiteral("small-c.md"));
    QVERIFY(writeUtf8File(pathA, bigA));
    QVERIFY(writeUtf8File(pathB, bigB));
    QVERIFY(writeUtf8File(pathC, smallC));

    DocumentTab tab;
    tab.resize(1000, 680);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));
    QCoreApplication::processEvents();

    QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
    QSignalSpy loadingSpy(&tab, &DocumentTab::loadingChanged);
    QSignalSpy stageSpy(&tab, &DocumentTab::loadStageChanged);
    QSignalSpy progressSpy(&tab, &DocumentTab::previewProgressChanged);
    QSignalSpy renderingSpy(&tab, &DocumentTab::previewRenderingChanged);

    // 10ms 心跳证明异步加载期间主线程事件循环持续运转（不阻塞）
    QTimer heartbeat;
    heartbeat.setInterval(10);
    QElapsedTimer heartClock;
    qint64 lastHeart = 0;
    qint64 maxGapMs = 0;
    int heartTicks = 0;
    connect(&heartbeat, &QTimer::timeout, this, [&]() {
        const qint64 now = heartClock.elapsed();
        if (heartTicks > 0) {
            maxGapMs = qMax(maxGapMs, now - lastHeart);
        }
        lastHeart = now;
        ++heartTicks;
    });

    bool tailPresentOnRenderFinished = false;
    bool tailPresentAt100 = false;
    QMetaObject::Connection renderConn = connect(
        &tab, &DocumentTab::previewRenderingChanged, this, [&](bool active) {
            if (!active) {
                // 加载事务真实完成（新预览文档已安装）：停止心跳统计
                heartbeat.stop();
                tailPresentOnRenderFinished = tab.preview()->toPlainText().contains(tailA);
            }
        });
    QMetaObject::Connection progressConn = connect(
        &tab, &DocumentTab::previewProgressChanged, this, [&](int percent, int, int) {
            if (percent == 100) {
                tailPresentAt100 = tab.preview()->toPlainText().contains(tailA);
            }
        });
    heartClock.start();
    heartbeat.start();
    const qint64 callStart = heartClock.elapsed();
    tab.beginLoadFile(pathA);
    const qint64 callElapsed = heartClock.elapsed() - callStart;
    QVERIFY2(callElapsed < 150, qPrintable(QStringLiteral("beginLoadFile blocked %1 ms").arg(callElapsed)));
    QVERIFY(tab.isLoadInProgress());
    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY(tab.isLoading());
    QVERIFY(tab.loadingOverlay()->isVisible());
    QVERIFY(!tab.loadingOverlay()->isProgressMode());
    QCOMPARE(tab.loadingOverlay()->fileName(), QStringLiteral("big-a.md"));
    QCOMPARE(tab.loadingOverlay()->fileExtension(), QStringLiteral("MD"));
    QCOMPARE(tab.previewLoadingOverlay()->presentation(), LoadingOverlay::Presentation::PreviewPill);

    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 20000);
    QVERIFY(finishedSpy.at(0).at(0).toBool());
    QVERIFY(finishedSpy.at(0).at(1).toString().isEmpty());
    QVERIFY(!tab.isLoadInProgress());
    QVERIFY(tab.editor()->toPlainText().contains(tailA));
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::FillingPreview);
    QVector<DocumentTab::LoadStage> asyncStages;
    for (int i = 0; i < stageSpy.count(); ++i) {
        asyncStages.append(stageSpy.at(i).at(0).value<DocumentTab::LoadStage>());
    }
    const int posReading = asyncStages.indexOf(DocumentTab::LoadStage::Reading);
    const int posSource = asyncStages.indexOf(DocumentTab::LoadStage::SourceReady);
    const int posPrepare = asyncStages.indexOf(DocumentTab::LoadStage::PreparingPreview);
    const int posFilling = asyncStages.indexOf(DocumentTab::LoadStage::FillingPreview);
    QVERIFY(posReading >= 0);
    QVERIFY(posSource > posReading);
    QVERIFY(posPrepare > posSource);
    QVERIFY(posFilling > posPrepare);
    QVERIFY(!asyncStages.contains(DocumentTab::LoadStage::Failed));
    QVERIFY(!asyncStages.contains(DocumentTab::LoadStage::Cancelled));

    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);
    heartbeat.stop();
    QVERIFY(!heartbeat.isActive());
    QVERIFY(tailPresentAt100);
    QVERIFY(tailPresentOnRenderFinished);
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Ready);
    QVERIFY(progressSpy.count() >= 2);
    QCOMPARE(progressSpy.last().at(0).toInt(), 100);
    QCOMPARE(renderingSpy.last().at(0).toBool(), false);
    QVERIFY2(heartTicks >= 10, qPrintable(QStringLiteral("heartbeat ticks=%1").arg(heartTicks)));
    qInfo().noquote() << QStringLiteral("async load heartbeat: ticks=%1 maxGap=%2ms total=%3ms")
                             .arg(heartTicks)
                             .arg(maxGapMs)
                             .arg(heartClock.elapsed());
    QVERIFY2(maxGapMs < 300, qPrintable(QStringLiteral("max heartbeat gap %1 ms").arg(maxGapMs)));

    // 取消竞态 1：加载中再次 beginLoadFile（旧 epoch 结果丢弃、新加载正常完成）
    finishedSpy.clear();
    stageSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    tab.beginLoadFile(pathA);
    tab.beginLoadFile(pathB);
    QVERIFY(finishedSpy.count() >= 1);
    QCOMPARE(finishedSpy.at(0).at(0).toBool(), false);
    QVERIFY(!finishedSpy.at(0).at(1).toString().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 2, 20000);
    QVERIFY(finishedSpy.last().at(0).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);
    QVERIFY(tab.editor()->toPlainText().contains(tailB));
    QVERIFY(!tab.editor()->toPlainText().contains(tailA));
    QVERIFY(tab.preview()->toPlainText().contains(tailB));
    QVERIFY(!tab.preview()->toPlainText().contains(tailA));
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Ready);
    QVERIFY(!tab.isLoading());

    // 取消竞态 2：加载中显式 cancelLoad，过期 worker 结果不提交、无残留遮罩/进度
    finishedSpy.clear();
    stageSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    tab.beginLoadFile(pathA);
    QVERIFY(tab.isLoading());
    QVERIFY(tab.isLoadInProgress());
    tab.cancelLoad();
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.isLoadInProgress());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QVERIFY(!tab.isPreviewRendering());
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Cancelled);
    QVERIFY(finishedSpy.count() >= 1);
    QCOMPARE(finishedSpy.last().at(0).toBool(), false);
    QCOMPARE(finishedSpy.last().at(1).toString(), QStringLiteral("已取消"));
    const int progressAfterCancel = progressSpy.count();
    const int renderAfterCancel = renderingSpy.count();
    QTest::qWait(350);
    QCOMPARE(progressSpy.count(), progressAfterCancel);
    QCOMPARE(renderingSpy.count(), renderAfterCancel);
    QVERIFY(!tab.preview()->toPlainText().contains(tailA));

    // 取消竞态 3：加载中隐藏标签（取消事务，不残留遮罩/旧结果）
    finishedSpy.clear();
    stageSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    tab.beginLoadFile(pathA);
    QVERIFY(tab.isLoading());
    tab.hide();
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.isLoadInProgress());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QVERIFY(!tab.isPreviewRendering());
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Cancelled);
    QVERIFY(finishedSpy.count() >= 1);
    QCOMPARE(finishedSpy.last().at(0).toBool(), false);
    QVERIFY(!tab.editor()->toPlainText().contains(tailA));
    QTest::qWait(350);
    QCOMPARE(progressSpy.count(), 0);
    QCOMPARE(renderingSpy.count(), 0);
    QVERIFY(!tab.preview()->toPlainText().contains(tailA));
    tab.show();
    QVERIFY(QTest::qWaitForWindowExposed(&tab));

    // 取消竞态 4：加载中切到纯源码模式，过期结果丢弃、不残留遮罩
    finishedSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    tab.setPreviewVisible(true);
    tab.beginLoadFile(pathA);
    tab.setPreviewVisible(false);
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.isLoadInProgress());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Cancelled);
    QVERIFY(finishedSpy.count() >= 1);
    QCOMPARE(finishedSpy.last().at(0).toBool(), false);
    QTest::qWait(300);
    QCOMPARE(progressSpy.count(), 0);
    QVERIFY(!tab.preview()->toPlainText().contains(tailA));

    // 取消竞态 5：分片装入源文档期间取消，回滚旧文档（无中间文档残留）
    tab.setPreviewVisible(true);
    finishedSpy.clear();
    stageSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    QVERIFY(tab.editor()->toPlainText().contains(tailB));
    const QString beforeText = tab.editor()->toPlainText();
    bool cancelScheduled = false;
    QMetaObject::Connection stageCancelConn = connect(
        &tab, &DocumentTab::loadStageChanged, this,
        [&](DocumentTab::LoadStage stage, const QString&) {
            if (stage == DocumentTab::LoadStage::SourceReady && !cancelScheduled) {
                cancelScheduled = true;
                QTimer::singleShot(0, &tab, [&tab]() { tab.cancelLoad(); });
            }
        });
    tab.beginLoadFile(pathA);
    QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Cancelled, 10000);
    disconnect(stageCancelConn);
    QVERIFY(cancelScheduled);
    QCOMPARE(tab.editor()->toPlainText(), beforeText);
    QVERIFY(!tab.editor()->toPlainText().contains(tailA));
    QVERIFY(!tab.isLoading());
    QVERIFY(!tab.isLoadInProgress());
    QVERIFY(!tab.isPreviewRendering());
    QVERIFY(!tab.loadingOverlay()->isVisible());
    QVERIFY(finishedSpy.count() >= 1);
    QCOMPARE(finishedSpy.last().at(0).toBool(), false);
    QTest::qWait(300);
    QCOMPARE(progressSpy.count(), 0);

    // 取消竞态 6：加载中销毁标签（worker 结果不得回调已销毁对象或崩溃）
    {
        DocumentTab doomed;
        doomed.resize(600, 400);
        doomed.show();
        QVERIFY(QTest::qWaitForWindowExposed(&doomed));
        doomed.beginLoadFile(pathA);
        QVERIFY(doomed.isLoadInProgress());
    }
    QTest::qWait(250);

    // 异步入口 SourceOnly：不启动预览进度，真实完成后才 hidden
    tab.setPreviewVisible(false);
    finishedSpy.clear();
    loadingSpy.clear();
    progressSpy.clear();
    renderingSpy.clear();
    tab.beginLoadFile(pathC);
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 5000);
    QVERIFY(finishedSpy.at(0).at(0).toBool());
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("C_BODY_SENTINEL")));
    QCOMPARE(progressSpy.count(), 0);
    QCOMPARE(renderingSpy.count(), 0);
    QVERIFY(!tab.isPreviewRendering());
    QTRY_VERIFY_WITH_TIMEOUT(!tab.loadingOverlay()->isVisible(), 3000);
    QVERIFY(!tab.isLoading());
    tab.setPreviewVisible(true);

    // 异步入口失败：显示前失败不发 loadingChanged，发出 loadFinished(false)
    finishedSpy.clear();
    loadingSpy.clear();
    tab.beginLoadFile(dir.filePath(QStringLiteral("missing-async.md")));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 5000);
    QCOMPARE(finishedSpy.last().at(0).toBool(), false);
    QVERIFY(!finishedSpy.last().at(1).toString().isEmpty());
    QCOMPARE(loadingSpy.count(), 0);
    QCOMPARE(tab.loadStage(), DocumentTab::LoadStage::Failed);
    QVERIFY(!tab.loadingOverlay()->isVisible());

    disconnect(renderConn);
    disconnect(progressConn);
}


void DocToolsTests::documentTabLoadingRegressionFixes()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QStringLiteral("1"));
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QStringLiteral("0"));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString tailA = QStringLiteral("REGRESS_TAIL_A_91C3");
    const QString bigA = makeLargeMarkdownAscii(150 * 1024)
        + QStringLiteral("\n\n末尾 %1\n").arg(tailA);
    const QString pathA = dir.filePath(QStringLiteral("regress-big-a.md"));
    QVERIFY(writeUtf8File(pathA, bigA));
    QVERIFY(QFileInfo(pathA).size() < DocumentTab::kLargeFileLoadBytes);
    QVERIFY(bigA.size() >= DocumentTab::kLargeDocLoadChars);

    // 1a) P1#1：异步加载在源已提交、预览准备阶段隐藏标签：不取消，show 后预览最终完成
    {
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        bool hiddenInPrepare = false;
        QMetaObject::Connection conn = connect(
            &tab, &DocumentTab::loadStageChanged, this,
            [&](DocumentTab::LoadStage stage, const QString&) {
                if (stage == DocumentTab::LoadStage::PreparingPreview && !hiddenInPrepare) {
                    hiddenInPrepare = true;
                    tab.hide();
                }
            });
        tab.beginLoadFile(pathA);
        QTRY_VERIFY_WITH_TIMEOUT(hiddenInPrepare, 15000);
        QVERIFY(tab.loadStage() != DocumentTab::LoadStage::Cancelled);
        QVERIFY(tab.editor()->toPlainText().contains(tailA));
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 20000);
        QVERIFY(finishedSpy.at(0).at(0).toBool());
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(tailA), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Ready, 5000);
        disconnect(conn);
        QTest::qWait(100);
        QCOMPARE(finishedSpy.count(), 1);
        QVERIFY(finishedSpy.at(0).at(0).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 3000);
        QVERIFY(!tab.isLoading());
        QVERIFY(tab.preview()->toPlainText().contains(tailA));
    }

    // 1b) P1#1：同步 loadFile 返回时源已提交、预览准备中隐藏，show 后仍完成预览
    {
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        bool hiddenInPrepare = false;
        QString error;
        QMetaObject::Connection conn = connect(
            &tab, &DocumentTab::loadStageChanged, this,
            [&](DocumentTab::LoadStage stage, const QString&) {
                if (stage == DocumentTab::LoadStage::PreparingPreview && !hiddenInPrepare) {
                    hiddenInPrepare = true;
                    tab.hide();
                }
            });
        QVERIFY2(tab.loadFile(pathA, &error), qPrintable(error));
        QVERIFY(hiddenInPrepare);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(tailA), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Ready, 5000);
        disconnect(conn);
        QVERIFY(!tab.isLoading());
    }

    // 2) P1#2 + P2#4：IR 模式打开大文档退出 IR 并完成预览；150KiB ASCII 读取开始即显示主遮罩
    {
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        tab.setUntitledText(QStringLiteral("# 即时\n\n小段落用于进入 IR。\n\n第二段内容。\n"));
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("小段落")), 3000);
        QString reason;
        QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
        QVERIFY(tab.isIrModeEnabled());
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);
        tab.beginLoadFile(pathA);
        QVERIFY(tab.isLoading());
        QVERIFY(tab.loadingOverlay()->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 20000);
        QVERIFY(finishedSpy.at(0).at(0).toBool());
        QVERIFY(!tab.isIrModeEnabled());
        QVERIFY(tab.viewMode() != DocumentTab::ViewMode::Ir);
        QStringList messages;
        for (int i = 0; i < statusSpy.count(); ++i) {
            messages.append(statusSpy.at(i).at(0).toString());
        }
        QVERIFY2(messages.join(QLatin1Char('|')).contains(QStringLiteral("退出即时渲染")),
                 qPrintable(messages.join(QLatin1Char('|'))));
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(tailA), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Ready, 5000);
    }

    // 3) P2#5：64K–128K 字符且 <128KiB 文件在准备阶段显示预览胶囊
    {
        const QString pillTail = QStringLiteral("PILL_TAIL_5B7D");
        const QString pillContent = makeLargeMarkdownAscii(80 * 1024)
            + QStringLiteral("\n\n%1\n").arg(pillTail);
        const QString pillPath = dir.filePath(QStringLiteral("pill-80k.md"));
        QVERIFY(writeUtf8File(pillPath, pillContent));
        QVERIFY(QFileInfo(pillPath).size() < DocumentTab::kLargeDocLoadChars);
        QVERIFY(pillContent.size() > DocumentTab::kSyncPreviewMaxChars);
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        bool sawPill = false;
        bool mainOverlayActiveAtPrepare = true;
        QMetaObject::Connection conn = connect(
            &tab, &DocumentTab::previewRenderingChanged, this, [&](bool active) {
                if (active && tab.loadStage() == DocumentTab::LoadStage::PreparingPreview) {
                    sawPill = tab.previewLoadingOverlay()->isActive()
                        || tab.previewLoadingOverlay()->isVisible();
                    mainOverlayActiveAtPrepare = tab.isLoading();
                }
            });
        tab.beginLoadFile(pillPath);
        QVERIFY(!tab.isLoading());
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 15000);
        QVERIFY(finishedSpy.at(0).at(0).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(pillTail), 20000);
        disconnect(conn);
        QVERIFY2(sawPill, "64K-128K 字符文档准备阶段应显示预览胶囊");
        QVERIFY(!mainOverlayActiveAtPrepare);
    }

    // 4) P1#3：读取期间切主题/刷新预览不误交棒；新文件生效且 loadFinished 只发一次
    {
        const QString oldTail = QStringLiteral("OLD_DOC_TAIL_44A1");
        const QString oldPath = dir.filePath(QStringLiteral("old-big.md"));
        QVERIFY(writeUtf8File(oldPath, makeLargeMarkdownAscii(80 * 1024)
                                           + QStringLiteral("\n\n%1\n").arg(oldTail)));
        const QString newTail = QStringLiteral("NEW_DOC_TAIL_77F2");
        const QString newPath = dir.filePath(QStringLiteral("new-big.md"));
        QVERIFY(writeUtf8File(newPath, makeLargeMarkdownAscii(150 * 1024)
                                           + QStringLiteral("\n\n%1\n").arg(newTail)));
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        QString error;
        QVERIFY2(tab.loadFile(oldPath, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(oldTail), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 15000);
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        bool newDocSeenAtFinished = false;
        QString finishError;
        connect(&tab, &DocumentTab::loadFinished, this, [&](bool ok, const QString& err) {
            if (ok) {
                newDocSeenAtFinished = tab.editor()->toPlainText().contains(newTail);
            } else {
                finishError = err;
            }
        });
        tab.beginLoadFile(newPath);
        tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
        tab.refreshPreview(true);
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 25000);
        QCOMPARE(finishedSpy.count(), 1);
        QVERIFY2(finishedSpy.at(0).at(0).toBool(),
                 qPrintable(finishedSpy.at(0).at(1).toString()));
        QVERIFY2(newDocSeenAtFinished, "loadFinished(true) 必须在新文档源已提交后发出");
        QVERIFY(finishError.isEmpty());
        QVERIFY(tab.editor()->toPlainText().contains(newTail));
        QVERIFY(!tab.editor()->toPlainText().contains(oldTail));
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(newTail), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Ready, 5000);
        QTest::qWait(150);
        QCOMPARE(finishedSpy.count(), 1);
    }

    // 5) P2#6：FillingPreview 阶段编辑/切主题不泄漏会话状态，后续普通预览不误发加载阶段
    {
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        QSignalSpy stageSpy(&tab, &DocumentTab::loadStageChanged);
        tab.beginLoadFile(pathA);
        QVERIFY2(waitForLoadStage(tab, DocumentTab::LoadStage::FillingPreview, 20000), "应进入 FillingPreview");
        QVERIFY(tab.isPreviewRendering());
        const int mark = stageSpy.count();
        const int finishedBefore = finishedSpy.count();
        {
            QTextCursor cursor(tab.editor()->document());
            cursor.movePosition(QTextCursor::End);
            cursor.insertText(QStringLiteral("\n\nEDIT_DURING_FILLING_MARKER\n"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(
                                     QStringLiteral("EDIT_DURING_FILLING_MARKER")),
                                 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        for (int i = mark; i < stageSpy.count(); ++i) {
            const DocumentTab::LoadStage stage = stageSpy.at(i).at(0).value<DocumentTab::LoadStage>();
            QVERIFY2(stage != DocumentTab::LoadStage::FillingPreview
                         && stage != DocumentTab::LoadStage::Finalize
                         && stage != DocumentTab::LoadStage::Ready,
                     qPrintable(QStringLiteral("普通编辑预览误发加载阶段 %1").arg(int(stage))));
        }
        QCOMPARE(finishedSpy.count(), finishedBefore);

        // 切主题打断 FillingPreview
        finishedSpy.clear();
        stageSpy.clear();
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.beginLoadFile(pathA);
        QVERIFY2(waitForLoadStage(tab, DocumentTab::LoadStage::FillingPreview, 20000), "应再次进入 FillingPreview");
        QVERIFY(tab.isPreviewRendering());
        const int markTheme = stageSpy.count();
        tab.setTheme(makeThemeById(QStringLiteral("ink")), true);
        QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(tailA), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        for (int i = markTheme; i < stageSpy.count(); ++i) {
            const DocumentTab::LoadStage stage = stageSpy.at(i).at(0).value<DocumentTab::LoadStage>();
            QVERIFY2(stage != DocumentTab::LoadStage::FillingPreview
                         && stage != DocumentTab::LoadStage::Finalize
                         && stage != DocumentTab::LoadStage::Ready,
                     qPrintable(QStringLiteral("主题刷新误发加载阶段 %1").arg(int(stage))));
        }
    }

    // 6) P3：分片装入文本完全一致（8192 边界/emoji 代理对/标题/代码块/表格）与光标滚动
    {
        QString content = QStringLiteral(
            "# 分片边界标题\n\n```cpp\nint value = 42;\n```\n\n"
            "| 列1 | 列2 |\n| --- | --- |\n| 甲 | 乙 |\n\n");
        while (content.size() < 8191) {
            content += QLatin1Char('a');
        }
        content += QString::fromUtf8("\xF0\x9F\x98\x80");
        content += QStringLiteral("\n\n");
        content += makeLargeMarkdownAscii(150 * 1024);
        content += QStringLiteral("\n\nCHUNK_EQUAL_TAIL_55E2\n");
        QVERIFY(content.size() >= DocumentTab::kLargeDocLoadChars);
        const QString chunkPath = dir.filePath(QStringLiteral("chunk-boundary.md"));
        QVERIFY(writeUtf8File(chunkPath, content));
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        tab.beginLoadFile(chunkPath);
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 20000);
        QVERIFY(finishedSpy.at(0).at(0).toBool());
        QCOMPARE(tab.editor()->toPlainText(), content);
        QCOMPARE(tab.editor()->textCursor().position(), 0);
        QCOMPARE(tab.editor()->verticalScrollBar()->value(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Ready, 5000);
    }

    // 7) P3：分片装入期间取消回滚保留文本/光标/修改标记
    {
        const QString oldText = QStringLiteral(
            "# 旧文档\n\n第一行\n\n第二行内容 CURSOR_ANCHOR\n\n第三行\n");
        DocumentTab tab;
        tab.resize(1000, 680);
        tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        QCoreApplication::processEvents();
        tab.setUntitledText(oldText);
        QCoreApplication::processEvents();
        const int cursorPos = oldText.indexOf(QStringLiteral("CURSOR_ANCHOR")) + 6;
        tab.setCursorPosition(cursorPos);
        const int expectedCursor = tab.cursorPosition();
        const bool oldModified = tab.isModified();
        QSignalSpy finishedSpy(&tab, &DocumentTab::loadFinished);
        bool cancelScheduled = false;
        QMetaObject::Connection conn = connect(
            &tab, &DocumentTab::loadStageChanged, this,
            [&](DocumentTab::LoadStage stage, const QString&) {
                if (stage == DocumentTab::LoadStage::SourceReady && !cancelScheduled) {
                    cancelScheduled = true;
                    QTimer::singleShot(0, &tab, [&tab]() { tab.cancelLoad(); });
                }
            });
        tab.beginLoadFile(pathA);
        QTRY_VERIFY_WITH_TIMEOUT(tab.loadStage() == DocumentTab::LoadStage::Cancelled, 10000);
        disconnect(conn);
        QVERIFY(cancelScheduled);
        QCOMPARE(tab.editor()->toPlainText(), oldText);
        QCOMPARE(tab.cursorPosition(), expectedCursor);
        QCOMPARE(tab.isModified(), oldModified);
        QVERIFY(finishedSpy.count() >= 1);
        QCOMPARE(finishedSpy.last().at(0).toBool(), false);
        QVERIFY(!tab.isLoading());
    }
}

void DocToolsTests::mainWindowMultiFileAsyncQueue()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QStringLiteral("1"));
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QStringLiteral("0"));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    auto makeBig = [&](const QString& name, const QString& sentinel) {
        const QString path = dir.filePath(name);
        const QString content = makeLargeMarkdownAscii(258 * 1024)
            + QStringLiteral("\n\nTAIL %1\n").arg(sentinel);
        if (!writeUtf8File(path, content)) {
            return QString();
        }
        return path;
    };
    const QString p1 = makeBig(QStringLiteral("big-1.md"), QStringLiteral("QUEUE_SENTINEL_1"));
    const QString p2 = makeBig(QStringLiteral("big-2.md"), QStringLiteral("QUEUE_SENTINEL_2"));
    const QString p3 = makeBig(QStringLiteral("big-3.md"), QStringLiteral("QUEUE_SENTINEL_3"));
    const QString p4 = makeBig(QStringLiteral("big-4.md"), QStringLiteral("QUEUE_SENTINEL_4"));
    const QString p5 = makeBig(QStringLiteral("big-5.md"), QStringLiteral("QUEUE_SENTINEL_5"));
    const QString p6 = makeBig(QStringLiteral("big-6.md"), QStringLiteral("QUEUE_SENTINEL_6"));
    const QString p7 = makeBig(QStringLiteral("big-7.md"), QStringLiteral("QUEUE_SENTINEL_7"));
    const QString p8 = makeBig(QStringLiteral("big-8.md"), QStringLiteral("QUEUE_SENTINEL_8"));
    for (const QString& path : {p1, p2, p3, p4, p5, p6, p7, p8}) {
        QVERIFY(!path.isEmpty());
        QVERIFY(QFileInfo(path).size() >= DocumentTab::kLargeFileLoadBytes);
    }

    // 1) 单个/批量小文件保持同步打开行为（不进入异步队列）
    const QString smallA = dir.filePath(QStringLiteral("small-a.md"));
    const QString smallB = dir.filePath(QStringLiteral("small-b.md"));
    QVERIFY(writeUtf8File(smallA, QStringLiteral("# 小 A\n\nSMALL_A_SENTINEL\n")));
    QVERIFY(writeUtf8File(smallB, QStringLiteral("# 小 B\n\nSMALL_B_SENTINEL\n")));
    {
        MainWindow window;
        window.resize(1100, 760);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCoreApplication::processEvents();
        window.openFile(smallA);
        DocumentTab* ta = tabForPath(window, smallA);
        QVERIFY(ta != nullptr);
        QCOMPARE(ta->filePath(), QFileInfo(smallA).absoluteFilePath());
        QVERIFY(ta->editor()->toPlainText().contains(QStringLiteral("SMALL_A_SENTINEL")));
        QVERIFY(!window.isOpenQueueActive());
        window.openFiles({smallA, smallB});
        DocumentTab* tb = tabForPath(window, smallB);
        QVERIFY(tb != nullptr);
        QVERIFY(tb->editor()->toPlainText().contains(QStringLiteral("SMALL_B_SENTINEL")));
        QVERIFY(!window.isOpenQueueActive());
        QTabWidget* tabs = mainTabsOf(window);
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 2);
    }

    // 2) 3 个大文件批次：openFiles 立即返回、心跳不阻塞、队列信息 i/N 真实推进、去重与顺序
    {
        MainWindow window;
        window.resize(1100, 760);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCoreApplication::processEvents();
        QTabWidget* tabs = mainTabsOf(window);
        QVERIFY(tabs != nullptr);

        QStringList queueSamples;
        auto sampleOverlay = [&]() {
            for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
                LoadingOverlay* ov = tab ? tab->loadingOverlay() : nullptr;
                if (!ov) {
                    continue;
                }
                if (ov->isActive() || ov->isVisible()) {
                    const QString key = QStringLiteral("%1/%2|%3")
                                            .arg(ov->queueCurrent())
                                            .arg(ov->queueTotal())
                                            .arg(ov->fileName());
                    if (!queueSamples.contains(key)) {
                        queueSamples.append(key);
                    }
                }
            }
        };
        QTimer heartbeat;
        heartbeat.setInterval(5);
        QElapsedTimer heartClock;
        qint64 lastTick = 0;
        qint64 maxGapMs = 0;
        int heartTicks = 0;
        connect(&heartbeat, &QTimer::timeout, this, [&]() {
            const qint64 now = heartClock.elapsed();
            if (heartTicks > 0) {
                maxGapMs = qMax(maxGapMs, now - lastTick);
            }
            lastTick = now;
            ++heartTicks;
            sampleOverlay();
        });
        heartClock.start();
        heartbeat.start();
        const qint64 callStart = heartClock.elapsed();
        window.openFiles({p1, p2, p1, p3});
        const qint64 callElapsed = heartClock.elapsed() - callStart;
        QVERIFY2(callElapsed < 150,
                 qPrintable(QStringLiteral("openFiles blocked %1 ms").arg(callElapsed)));
        QVERIFY(window.isOpenQueueActive());
        QCOMPARE(window.openQueueTotal(), 3); // 重复 p1 去重后为 3 项
        QVERIFY(window.openQueuePendingCount() >= 1);
        QTRY_VERIFY_WITH_TIMEOUT(!window.isOpenQueueActive(), 60000);
        heartbeat.stop();
        sampleOverlay();
        qInfo().noquote() << QStringLiteral(
                                 "open queue 3 large files: openFiles=%1ms maxGap=%2ms ticks=%3 total=%4ms")
                                 .arg(callElapsed)
                                 .arg(maxGapMs)
                                 .arg(heartTicks)
                                 .arg(heartClock.elapsed());
        QVERIFY2(maxGapMs < 300,
                 qPrintable(QStringLiteral("queue max heartbeat gap %1 ms (ticks=%2)")
                                .arg(maxGapMs)
                                .arg(heartTicks)));
        QVERIFY2(heartTicks >= 5,
                 qPrintable(QStringLiteral("heartbeat ticks=%1").arg(heartTicks)));
        QCOMPARE(tabs->count(), 3);
        const QStringList expected = {p1, p2, p3};
        const QStringList sentinels = {QStringLiteral("QUEUE_SENTINEL_1"),
                                       QStringLiteral("QUEUE_SENTINEL_2"),
                                       QStringLiteral("QUEUE_SENTINEL_3")};
        for (int i = 0; i < expected.size(); ++i) {
            auto* tab = qobject_cast<DocumentTab*>(tabs->widget(i));
            QVERIFY(tab != nullptr);
            QCOMPARE(tab->filePath(), QFileInfo(expected.at(i)).absoluteFilePath());
            QVERIFY2(tab->editor()->toPlainText().contains(sentinels.at(i)),
                     qPrintable(QStringLiteral("tab %1 missing content").arg(i)));
            QVERIFY(!tab->loadingOverlay()->isVisible());
        }
        QVERIFY2(queueSamples.contains(QStringLiteral("1/3|big-1.md")),
                 qPrintable(queueSamples.join(QStringLiteral(" ; "))));
        QVERIFY2(queueSamples.contains(QStringLiteral("2/3|big-2.md")),
                 qPrintable(queueSamples.join(QStringLiteral(" ; "))));
        QVERIFY2(queueSamples.contains(QStringLiteral("3/3|big-3.md")),
                 qPrintable(queueSamples.join(QStringLiteral(" ; "))));

        // 标签按序可切、预览按需恢复完成
        auto* lastTab = qobject_cast<DocumentTab*>(tabs->widget(2));
        QVERIFY(lastTab != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(
            lastTab->preview()->toPlainText().contains(QStringLiteral("QUEUE_SENTINEL_3")), 30000);
        tabs->setCurrentIndex(0);
        QCoreApplication::processEvents();
        QCOMPARE(tabs->currentIndex(), 0);
        auto* firstTab = qobject_cast<DocumentTab*>(tabs->widget(0));
        QVERIFY(firstTab != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(
            firstTab->preview()->toPlainText().contains(QStringLiteral("QUEUE_SENTINEL_1")), 30000);
        QVERIFY(!firstTab->isLoading());
        QVERIFY(!firstTab->loadingOverlay()->isVisible());

        // 重复路径再次打开：聚焦已有标签，不入队、不新增标签
        window.openFiles({p1});
        QCoreApplication::processEvents();
        QVERIFY(!window.isOpenQueueActive());
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->currentIndex(), 0);
    }

    // 3) 单文件大文件 openFile 入队（1 项）+ 批次失败继续（缺失/二进制）+ 无模态阻塞/残留
    {
        MainWindow window;
        window.resize(1100, 760);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCoreApplication::processEvents();
        QTabWidget* tabs = mainTabsOf(window);
        QVERIFY(tabs != nullptr);

        QElapsedTimer singleClock;
        singleClock.start();
        window.openFile(p4);
        QVERIFY(singleClock.elapsed() < 150);
        QVERIFY(window.isOpenQueueActive());
        QCOMPARE(window.openQueueTotal(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!window.isOpenQueueActive(), 30000);
        DocumentTab* t4 = tabForPath(window, p4);
        QVERIFY(t4 != nullptr);
        QVERIFY(t4->editor()->toPlainText().contains(QStringLiteral("QUEUE_SENTINEL_4")));
        QCOMPARE(tabs->count(), 1);

        const QString missingPath = dir.filePath(QStringLiteral("missing-large.md"));
        const QString binaryPath = dir.filePath(QStringLiteral("binary-large.md"));
        QVERIFY(writeRawFile(binaryPath, QByteArray(300 * 1024, '\0')));
        QVERIFY(QFileInfo(binaryPath).size() >= DocumentTab::kLargeFileLoadBytes);
        window.openFiles({p5, missingPath, binaryPath});
        QVERIFY(window.isOpenQueueActive());
        QCOMPARE(window.openQueueTotal(), 3);
        QTRY_VERIFY_WITH_TIMEOUT(!window.isOpenQueueActive(), 40000);
        QCOMPARE(window.lastOpenQueueErrors().size(), 2);
        const QString errorsJoined = window.lastOpenQueueErrors().join(QStringLiteral("|"));
        QVERIFY(errorsJoined.contains(QStringLiteral("missing-large.md")));
        QVERIFY(errorsJoined.contains(QStringLiteral("binary-large.md")));
        QCOMPARE(tabs->count(), 2);
        QVERIFY(tabForPath(window, p4) != nullptr);
        DocumentTab* t5 = tabForPath(window, p5);
        QVERIFY(t5 != nullptr);
        QVERIFY(t5->editor()->toPlainText().contains(QStringLiteral("QUEUE_SENTINEL_5")));
        QVERIFY(tabForPath(window, missingPath) == nullptr);
        QVERIFY(tabForPath(window, binaryPath) == nullptr);
        QLabel* summaryLabel = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (summaryLabel = window.findChild<QLabel*>(QStringLiteral("OpenQueueSummaryLabel"))) != nullptr
                && summaryLabel->text().contains(QStringLiteral("2 个失败")),
            5000);
        QVERIFY(QApplication::activeModalWidget() == nullptr);
        for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
            QVERIFY(!tab->loadingOverlay()->isVisible());
            QVERIFY(!tab->loadingOverlay()->isActive());
        }
    }
}

void DocToolsTests::mainWindowMultiFileAsyncQueueCancelAndAppend()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QStringLiteral("1"));
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QStringLiteral("0"));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    auto makeBig = [&](const QString& name, const QString& sentinel) {
        const QString path = dir.filePath(name);
        const QString content = makeLargeMarkdownAscii(258 * 1024)
            + QStringLiteral("\n\nTAIL %1\n").arg(sentinel);
        return writeUtf8File(path, content) ? path : QString();
    };
    const QString p1 = makeBig(QStringLiteral("cancel-1.md"), QStringLiteral("CANCEL_SENTINEL_1"));
    const QString p2 = makeBig(QStringLiteral("cancel-2.md"), QStringLiteral("CANCEL_SENTINEL_2"));
    const QString p3 = makeBig(QStringLiteral("cancel-3.md"), QStringLiteral("CANCEL_SENTINEL_3"));
    for (const QString& path : {p1, p2, p3}) {
        QVERIFY(!path.isEmpty());
        QVERIFY(QFileInfo(path).size() >= DocumentTab::kLargeFileLoadBytes);
    }

    MainWindow window;
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    QTabWidget* tabs = mainTabsOf(window);
    QVERIFY(tabs != nullptr);

    // 批次进行中追加文件：总数实时累加，当前遮罩胶囊同步刷新
    window.openFiles({p1, p2});
    QVERIFY(window.isOpenQueueActive());
    QCOMPARE(window.openQueueTotal(), 2);
    LoadingOverlay* activeOverlay = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        activeOverlay = nullptr;
        for (int i = 0; i < tabs->count(); ++i) {
            auto* tab = qobject_cast<DocumentTab*>(tabs->widget(i));
            if (!tab) {
                continue;
            }
            LoadingOverlay* ov = tab->loadingOverlay();
            if (tab->isLoadInProgress() && ov && ov->isActive()) {
                activeOverlay = ov;
                return true;
            }
        }
        return false;
    }()), 5000);
    QVERIFY(activeOverlay != nullptr);
    QCOMPARE(activeOverlay->queueCurrent(), 1);
    QCOMPARE(activeOverlay->queueTotal(), 2);

    window.openFiles({p3});
    QCOMPARE(window.openQueueTotal(), 3);
    QCOMPARE(window.openQueuePendingCount(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(activeOverlay->queueTotal(), 3, 2000);

    // 关闭正在加载的标签：取消当前项并自动推进下一项，最终完成其余文件且给出汇总
    int activeIndex = -1;
    for (int i = 0; i < tabs->count(); ++i) {
        auto* tab = qobject_cast<DocumentTab*>(tabs->widget(i));
        if (tab && tab->loadingOverlay() == activeOverlay) {
            activeIndex = i;
            break;
        }
    }
    QVERIFY(activeIndex >= 0);
    QVERIFY(QMetaObject::invokeMethod(&window, "closeTab", Qt::DirectConnection,
                                      Q_ARG(int, activeIndex)));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOpenQueueActive(), 60000);
    QCOMPARE(window.openQueueTotal(), 0);
    QCOMPARE(tabs->count(), 2);
    QVERIFY(tabForPath(window, p1) == nullptr);
    DocumentTab* t2 = tabForPath(window, p2);
    DocumentTab* t3 = tabForPath(window, p3);
    QVERIFY(t2 != nullptr);
    QVERIFY(t3 != nullptr);
    QVERIFY(t2->editor()->toPlainText().contains(QStringLiteral("CANCEL_SENTINEL_2")));
    QVERIFY(t3->editor()->toPlainText().contains(QStringLiteral("CANCEL_SENTINEL_3")));
    for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
        QVERIFY(!tab->loadingOverlay()->isVisible());
        QVERIFY(!tab->loadingOverlay()->isActive());
    }
    QLabel* summaryLabel = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        (summaryLabel = window.findChild<QLabel*>(QStringLiteral("OpenQueueSummaryLabel"))) != nullptr
            && summaryLabel->text().contains(QStringLiteral("已打开 2 个文件"))
            && summaryLabel->text().contains(QStringLiteral("1 个已取消")),
        5000);
}

void DocToolsTests::mergeDialogUi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString f1 = dir.filePath(QStringLiteral("f1.md"));
    const QString f2 = dir.filePath(QStringLiteral("f2.md"));
    const QString outPath = dir.filePath(QStringLiteral("merged.md"));
    QVERIFY(writeUtf8File(f1, QStringLiteral("# 第一\n\n内容1\n")));
    QVERIFY(writeUtf8File(f2, QStringLiteral("# 第二\n\n内容2\n")));
    QVERIFY(writeUtf8File(outPath, QStringLiteral("old merged\n")));

    MergeDocumentsDialog dlg(makeThemeById(QStringLiteral("simple")));
    QCOMPARE(dlg.objectName(), QStringLiteral("MergeDocumentsDialog"));
    QVERIFY(dlg.minimumWidth() >= 640);
    QVERIFY(dlg.minimumHeight() >= 440);
    dlg.show();
    QTest::qWaitForWindowExposed(&dlg);
    QCoreApplication::processEvents();
    QSignalSpy acceptedSpy(&dlg, SIGNAL(accepted()));

    QTreeWidget* list = dlg.fileList();
    QVERIFY(list != nullptr);
    QCOMPARE(list->objectName(), QStringLiteral("MergeFileList"));
    QCOMPARE(list->columnCount(), 2);

    // 无文档校验
    QVERIFY(!dlg.performMerge());
    QVERIFY(dlg.errorText().contains(QStringLiteral("至少添加一个")));
    QVERIFY(dlg.findChild<QFrame*>(QStringLiteral("MergeErrorBanner"))->isVisible());

    // 添加与去重
    QString addError;
    QVERIFY(dlg.addFile(f1, &addError));
    QVERIFY(dlg.addFile(f2, &addError));
    QCOMPARE(dlg.documentCount(), 2);
    QCOMPARE(dlg.documentPaths(), QStringList({QFileInfo(f1).absoluteFilePath(),
                                               QFileInfo(f2).absoluteFilePath()}));
    QCOMPARE(list->topLevelItemCount(), 2);
    QVERIFY(list->topLevelItem(0)->text(0).contains(QStringLiteral("f1.md")));
    QVERIFY(!list->topLevelItem(0)->text(1).isEmpty());
    QVERIFY(!dlg.addFile(dir.filePath(QStringLiteral("missing.md")), &addError));
    QVERIFY(addError.contains(QStringLiteral("文件不存在")));
    QVERIFY(dlg.addFile(f1, &addError));
    QCOMPARE(dlg.documentCount(), 2);
    QVERIFY(dlg.findChild<QLabel*>(QStringLiteral("MergeInfoLabel"))->text().contains(QStringLiteral("已在")));

    // 输出路径校验
    dlg.setOutputPath(QString());
    QVERIFY(!dlg.performMerge());
    QVERIFY(dlg.errorText().contains(QStringLiteral("输出文件路径")));
    dlg.setOutputPath(f1);
    QVERIFY(!dlg.performMerge());
    QVERIFY(dlg.errorText().contains(QStringLiteral("不能与输入的源文件相同")));
    dlg.setOutputPath(dir.filePath(QStringLiteral("no_such_dir/out.md")));
    QVERIFY(!dlg.performMerge());
    QVERIFY(dlg.errorText().contains(QStringLiteral("输出目录不存在")));
    dlg.setOutputPath(outPath);
    dlg.setSeparatorMode(MergeSeparator::Custom);
    dlg.setCustomSeparator(QStringLiteral("  "));
    QVERIFY(!dlg.performMerge());
    QVERIFY(dlg.errorText().contains(QStringLiteral("自定义分隔符")));

    // 排序与移除
    QVERIFY(dlg.selectDocumentRow(0));
    dlg.moveDocumentDown();
    QCOMPARE(dlg.documentPaths().first(), QFileInfo(f2).absoluteFilePath());
    dlg.moveDocumentUp();
    QCOMPARE(dlg.documentPaths().first(), QFileInfo(f1).absoluteFilePath());
    QVERIFY(dlg.selectDocumentRow(0));
    dlg.removeSelected();
    QCOMPARE(dlg.documentCount(), 1);
    QVERIFY(dlg.addFile(f1));
    QVERIFY(dlg.selectDocumentRow(1));
    dlg.moveDocumentUp();
    QCOMPARE(dlg.documentPaths().first(), QFileInfo(f1).absoluteFilePath());

    // 当前文档注入与去重
    QPushButton* addCurrent = dlg.findChild<QPushButton*>(QStringLiteral("MergeAddCurrentButton"));
    QVERIFY(addCurrent != nullptr);
    QVERIFY(!addCurrent->isEnabled());
    dlg.setCurrentDocument(dir.filePath(QStringLiteral("current.md")), QStringLiteral("当前.md"),
                           QStringLiteral("# 当前\n\n未保存编辑\n"));
    QVERIFY(addCurrent->isEnabled());
    QVERIFY(dlg.addCurrentDocument());
    QCOMPARE(dlg.documentCount(), 3);
    QVERIFY(list->topLevelItem(2)->text(0).contains(QStringLiteral("当前标签页")));
    QVERIFY(!addCurrent->isEnabled());
    QVERIFY(dlg.addCurrentDocument());
    QCOMPARE(dlg.documentCount(), 3);
    dlg.removeSelected();
    QCOMPARE(dlg.documentCount(), 2);

    // 选项与提示
    MergeOptions opts;
    opts.separator = MergeSeparator::HorizontalRule;
    opts.addSourceHeadings = true;
    opts.generateToc = true;
    dlg.setOptions(opts);
    const MergeOptions readBack = dlg.options();
    QCOMPARE(readBack.separator, MergeSeparator::HorizontalRule);
    QVERIFY(readBack.addSourceHeadings);
    QVERIFY(readBack.generateToc);
    dlg.setOutputPath(outPath);
    QCoreApplication::processEvents();
    QLabel* hint = dlg.findChild<QLabel*>(QStringLiteral("MergeOutputHintLabel"));
    QVERIFY(hint != nullptr);
    QVERIFY(hint->isVisible());
    QVERIFY(hint->text().contains(QStringLiteral("已存在")));

    saveShot(dlg, QStringLiteral("merge_light.png"));
    dlg.setTheme(makeThemeById(QStringLiteral("ink")));
    QCoreApplication::processEvents();
    saveShot(dlg, QStringLiteral("merge_dark.png"));
    dlg.setTheme(makeThemeById(QStringLiteral("simple")));
    QCoreApplication::processEvents();

    // 成功合并
    QVERIFY(dlg.performMerge());
    QCOMPARE(acceptedSpy.count(), 1);
    QCOMPARE(dlg.mergedFilePath(), QFileInfo(outPath).absoluteFilePath());
    QVERIFY(dlg.warnings().isEmpty());
    const QString mergedText = QString::fromUtf8(readRawFile(outPath));
    QVERIFY(!mergedText.startsWith(QChar(0xFEFF)));
    QVERIFY(mergedText.contains(QStringLiteral("## 目录")));
    QVERIFY(mergedText.contains(QStringLiteral("- [f1](#f1)")));
    QVERIFY(mergedText.contains(QStringLiteral("---")));
    QVERIFY(mergedText.contains(QStringLiteral("# f1")));
    QVERIFY(mergedText.endsWith(QStringLiteral("内容2\n")));
    QVERIFY(!mergedText.endsWith(QStringLiteral("\n\n")));

    // 内存文档添加与合并（暗色主题构造）
    MergeDocumentsDialog dlg2(makeThemeById(QStringLiteral("ink")));
    MergeDocumentInput mem;
    mem.title = QStringLiteral("内存文档");
    mem.content = QStringLiteral("内存内容\n");
    dlg2.addDocument(mem);
    QCOMPARE(dlg2.documentCount(), 1);
    const QString memOut = dir.filePath(QStringLiteral("mem_out.md"));
    dlg2.setOutputPath(memOut);
    QVERIFY(dlg2.performMerge());
    QCOMPARE(QString::fromUtf8(readRawFile(memOut)), QStringLiteral("内存内容\n"));
}

void DocToolsTests::splitDialogUi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString content = QStringLiteral(
        "前言内容\n\n## 第一节\n内容一\n\n```md\n## 代码内伪标题\n```\n\n## 第二节\n内容二\n");
    const QString outDir = dir.filePath(QStringLiteral("split_out"));

    SplitDocumentDialog dlg(dir.filePath(QStringLiteral("src.md")), QStringLiteral("src.md"),
                            content, makeThemeById(QStringLiteral("simple")));
    QCOMPARE(dlg.objectName(), QStringLiteral("SplitDocumentDialog"));
    QVERIFY(dlg.minimumWidth() >= 680);
    QVERIFY(dlg.minimumHeight() >= 480);
    dlg.setFilePrefix(QStringLiteral("doc"));
    dlg.setOutputDir(outDir);
    dlg.show();
    QTest::qWaitForWindowExposed(&dlg);
    QCoreApplication::processEvents();
    QSignalSpy acceptedSpy(&dlg, SIGNAL(accepted()));

    QCOMPARE(dlg.mode(), SplitMode::ByHeadingLevel);
    QCOMPARE(dlg.headingLevel(), 2);
    QCOMPARE(dlg.linesPerFile(), 500);
    QCOMPARE(dlg.maxBytes(), 256 * 1024);
    QVERIFY(dlg.keepPreambleSeparate());
    QVERIFY(dlg.headingAsFilename());
    QVERIFY(dlg.headingIncludedInPart());
    QVERIFY(!dlg.autoRename());
    QTableWidget* table = dlg.previewTable();
    QVERIFY(table != nullptr);
    QCOMPARE(table->columnCount(), 6);
    QCOMPARE(dlg.previewRowCount(), 3);
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("doc-00-前言.md"));
    QCOMPARE(table->item(1, 1)->text(), QStringLiteral("doc-01-第一节.md"));
    QCOMPARE(table->item(2, 1)->text(), QStringLiteral("doc-02-第二节.md"));
    QCOMPARE(table->item(0, 5)->text(), QStringLiteral("新建"));
    QVERIFY(dlg.summaryText().contains(QStringLiteral("将生成 3 个文件")));
    QVERIFY(dlg.summaryText().contains(QStringLiteral("输出到")));
    QVERIFY(dlg.errorText().isEmpty());

    // 模式切换与控件启用状态
    dlg.setMode(SplitMode::ByLineCount);
    QVERIFY(!dlg.findChild<QComboBox*>(QStringLiteral("SplitHeadingLevelCombo"))->isEnabled());
    QVERIFY(dlg.findChild<QSpinBox*>(QStringLiteral("SplitLinesSpin"))->isEnabled());
    dlg.setLinesPerFile(5);
    SplitOptions lineOpts;
    lineOpts.mode = SplitMode::ByLineCount;
    lineOpts.linesPerFile = 5;
    lineOpts.fileNamePrefix = QStringLiteral("doc");
    const int expectedLineParts = splitMarkdownDocument(content, lineOpts).parts.size();
    QCOMPARE(dlg.previewRowCount(), expectedLineParts);
    QCOMPARE(dlg.currentPlan().parts.size(), expectedLineParts);

    dlg.setMode(SplitMode::ByMaxBytes);
    QVERIFY(dlg.findChild<QSpinBox*>(QStringLiteral("SplitMaxBytesSpin"))->isEnabled());
    dlg.setMaxBytes(1024);
    QCOMPARE(dlg.maxBytes(), 1024);
    QVERIFY(dlg.currentPlan().ok);
    QVERIFY(dlg.previewRowCount() > 0);
    QCOMPARE(dlg.currentPlan().parts.first().bytes <= 1024 || dlg.currentPlan().parts.size() == 1, true);

    dlg.setMode(SplitMode::ByHeadingLevel);
    dlg.setHeadingLevel(1);
    QCOMPARE(dlg.previewRowCount(), 1);
    QVERIFY(dlg.currentPlan().warning.contains(QStringLiteral("未找到 H1 标题")));
    QVERIFY(dlg.findChild<QLabel*>(QStringLiteral("SplitInfoLabel"))->isVisible());
    QVERIFY(dlg.findChild<QLabel*>(QStringLiteral("SplitInfoLabel"))->text().contains(QStringLiteral("未找到 H1")));
    dlg.setHeadingLevel(2);
    QCOMPARE(dlg.previewRowCount(), 3);

    // 选项变更
    dlg.setKeepPreambleSeparate(false);
    QCOMPARE(dlg.previewRowCount(), 2);
    dlg.setHeadingAsFilename(false);
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("doc-01.md"));
    dlg.setHeadingIncludedInPart(false);
    QVERIFY(!dlg.currentPlan().parts.first().content.startsWith(QStringLiteral("## 第一节")));
    dlg.setKeepPreambleSeparate(true);
    dlg.setHeadingAsFilename(true);
    dlg.setHeadingIncludedInPart(true);
    QCOMPARE(dlg.previewRowCount(), 3);

    // 输出目录为空校验
    dlg.setOutputDir(QString());
    QVERIFY(!dlg.performSplit());
    QVERIFY(dlg.errorText().contains(QStringLiteral("请选择输出目录")));
    dlg.setOutputDir(outDir);
    QCoreApplication::processEvents();

    saveShot(dlg, QStringLiteral("split_light.png"));
    dlg.setTheme(makeThemeById(QStringLiteral("ink")));
    QCoreApplication::processEvents();
    saveShot(dlg, QStringLiteral("split_dark.png"));
    dlg.setTheme(makeThemeById(QStringLiteral("simple")));
    QCoreApplication::processEvents();

    // 拆分成功：自动创建输出目录并原子写入
    QVERIFY(!QFileInfo::exists(outDir));
    QVERIFY(dlg.performSplit());
    QCOMPARE(acceptedSpy.count(), 1);
    QCOMPARE(dlg.generatedCount(), 3);
    QCOMPARE(dlg.outputDirectory(), QDir::cleanPath(QFileInfo(outDir).absoluteFilePath()));
    QVERIFY(QFileInfo(outDir).isDir());
    const QStringList expectedNames = {QStringLiteral("doc-00-前言.md"),
                                      QStringLiteral("doc-01-第一节.md"),
                                      QStringLiteral("doc-02-第二节.md")};
    const QVector<SplitPart> plannedParts = dlg.currentPlan().parts;
    for (int i = 0; i < expectedNames.size(); ++i) {
        const QString filePath = outDir + QLatin1Char('/') + expectedNames.at(i);
        QVERIFY2(QFileInfo::exists(filePath), qPrintable(filePath));
        QVERIFY(dlg.generatedFiles().contains(filePath));
        QCOMPARE(readRawFile(filePath), plannedParts.at(i).content.toUtf8());
    }

    // 覆盖确认：拒绝 -> 不写；确认 -> 覆盖
    const QString out2 = dir.filePath(QStringLiteral("out2"));
    QVERIFY(QDir().mkpath(out2));
    const QString existing2 = out2 + QStringLiteral("/p-01-A.md");
    QVERIFY(writeUtf8File(existing2, QStringLiteral("old\n")));
    SplitDocumentDialog overwriteDlg(QString(), QStringLiteral("t.md"), QStringLiteral("## A\na\n"),
                                     makeThemeById(QStringLiteral("simple")));
    overwriteDlg.setFilePrefix(QStringLiteral("p"));
    overwriteDlg.setOutputDir(out2);
    overwriteDlg.show();
    QTest::qWaitForWindowExposed(&overwriteDlg);
    QCoreApplication::processEvents();
    QCOMPARE(overwriteDlg.previewRowCount(), 1);
    QVERIFY(overwriteDlg.summaryText().contains(QStringLiteral("将覆盖 1 个已有文件")));
    QCOMPARE(overwriteDlg.previewTable()->item(0, 5)->text(), QStringLiteral("将覆盖"));
    overwriteDlg.setOverwriteAnswerForTesting(0);
    QVERIFY(!overwriteDlg.performSplit());
    QCOMPARE(overwriteDlg.overwritePromptCount(), 1);
    QVERIFY(overwriteDlg.errorText().isEmpty());
    QCOMPARE(overwriteDlg.generatedCount(), 0);
    QCOMPARE(readRawFile(existing2), QByteArray("old\n"));

    overwriteDlg.setOverwriteAnswerForTesting(1);
    QVERIFY(overwriteDlg.performSplit());
    QCOMPARE(overwriteDlg.overwritePromptCount(), 2);
    QCOMPARE(overwriteDlg.generatedCount(), 1);
    QCOMPARE(readRawFile(existing2), QByteArray("## A\na\n"));
    QVERIFY(overwriteDlg.lastWrittenOverwritten().contains(existing2));

    // 同名自动重命名
    const QString out3 = dir.filePath(QStringLiteral("out3"));
    QVERIFY(QDir().mkpath(out3));
    const QString existing3 = out3 + QStringLiteral("/p-01-A.md");
    QVERIFY(writeUtf8File(existing3, QStringLiteral("old3\n")));
    SplitDocumentDialog autoDlg(QString(), QStringLiteral("t.md"), QStringLiteral("## A\na\n"),
                                makeThemeById(QStringLiteral("simple")));
    autoDlg.setFilePrefix(QStringLiteral("p"));
    autoDlg.setOutputDir(out3);
    autoDlg.setAutoRename(true);
    QVERIFY(autoDlg.summaryText().contains(QStringLiteral("自动重命名")));
    QCOMPARE(autoDlg.previewTable()->item(0, 5)->text(), QStringLiteral("自动重命名"));
    QVERIFY(autoDlg.performSplit());
    QCOMPARE(autoDlg.generatedCount(), 1);
    QVERIFY(autoDlg.generatedFiles().first().endsWith(QStringLiteral("p-01-A-2.md")));
    QCOMPARE(readRawFile(existing3), QByteArray("old3\n"));
    QCOMPARE(readRawFile(autoDlg.generatedFiles().first()), QByteArray("## A\na\n"));

    // 真实覆盖确认弹窗（驱动 QMessageBox 点击“覆盖”）
    const QString out4 = dir.filePath(QStringLiteral("out4"));
    QVERIFY(QDir().mkpath(out4));
    const QString existing4 = out4 + QStringLiteral("/p-01-A.md");
    QVERIFY(writeUtf8File(existing4, QStringLiteral("old4\n")));
    SplitDocumentDialog promptDlg(QString(), QStringLiteral("t.md"), QStringLiteral("## A\na\n"),
                                  makeThemeById(QStringLiteral("simple")));
    promptDlg.setFilePrefix(QStringLiteral("p"));
    promptDlg.setOutputDir(out4);
    promptDlg.show();
    QTest::qWaitForWindowExposed(&promptDlg);
    QCoreApplication::processEvents();
    QTimer promptTimer;
    int promptAttempts = 0;
    bool promptClicked = false;
    QObject::connect(&promptTimer, &QTimer::timeout, [&]() {
        if (promptClicked || ++promptAttempts > 300) {
            promptTimer.stop();
            return;
        }
        QWidget* modal = QApplication::activeModalWidget();
        auto* box = qobject_cast<QMessageBox*>(modal);
        if (!box) {
            return;
        }
        for (QAbstractButton* button : box->buttons()) {
            if (button->text() == QStringLiteral("覆盖")) {
                promptClicked = true;
                button->click();
                promptTimer.stop();
                return;
            }
        }
        box->reject();
        promptTimer.stop();
    });
    promptTimer.start(10);
    const bool promptOk = promptDlg.performSplit();
    promptTimer.stop();
    QVERIFY(promptClicked);
    QVERIFY(promptOk);
    QCOMPARE(promptDlg.overwritePromptCount(), 1);
    QCOMPARE(readRawFile(existing4), QByteArray("## A\na\n"));

    // 写入中途失败：清理本次新建文件并报告已写入情况
    const QString out5 = dir.filePath(QStringLiteral("out5"));
    QVERIFY(QDir().mkpath(out5));
    QVERIFY(QDir().mkpath(out5 + QStringLiteral("/p-02-B.md")));
    SplitDocumentDialog failDlg(QString(), QStringLiteral("t.md"),
                                QStringLiteral("## A\na\n## B\nb\n"),
                                makeThemeById(QStringLiteral("simple")));
    failDlg.setFilePrefix(QStringLiteral("p"));
    failDlg.setOutputDir(out5);
    failDlg.setOverwriteAnswerForTesting(1);
    failDlg.show();
    QTest::qWaitForWindowExposed(&failDlg);
    QCoreApplication::processEvents();
    QSignalSpy failAccepted(&failDlg, SIGNAL(accepted()));
    QCOMPARE(failDlg.previewTable()->item(1, 5)->text(), QStringLiteral("同名目录"));
    QVERIFY(!failDlg.performSplit());
    QCOMPARE(failAccepted.count(), 0);
    QVERIFY2(failDlg.errorText().contains(QStringLiteral("拆分失败")), qPrintable(failDlg.errorText()));
    QVERIFY(failDlg.errorText().contains(QStringLiteral("已写入 1 / 2")));
    QVERIFY(failDlg.errorText().contains(QStringLiteral("已清理")));
    QVERIFY(!QFileInfo::exists(out5 + QStringLiteral("/p-01-A.md")));
    QVERIFY(QFileInfo(out5 + QStringLiteral("/p-02-B.md")).isDir());
    QVERIFY(failDlg.lastWrittenNew().isEmpty());
    QVERIFY(failDlg.lastWrittenOverwritten().isEmpty());
    QCOMPARE(failDlg.generatedCount(), 0);
}

void DocToolsTests::mainWindowIntegration()
{
    ScopedEnvVar motion("QINGMO_REDUCE_MOTION", QString());
    ScopedEnvVar minMs("QINGMO_LOADING_MIN_MS", QStringLiteral("0"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString f1 = dir.filePath(QStringLiteral("m1.md"));
    const QString f2 = dir.filePath(QStringLiteral("m2.md"));
    QVERIFY(writeUtf8File(f1, QStringLiteral("# 文档一\n\n甲\n")));
    QVERIFY(writeUtf8File(f2, QStringLiteral("# 文档二\n\n乙\n")));
    const QString docPath = dir.filePath(QStringLiteral("split_source.md"));
    QVERIFY(writeUtf8File(docPath, QStringLiteral("# 根\n\n## 第一节\n内容一\n\n## 第二节\n内容二\n")));

    MainWindow window;
    window.resize(1100, 760);
    window.show();
    QTest::qWaitForWindowExposed(&window);
    QCoreApplication::processEvents();

    QAction* mergeAct = window.findChild<QAction*>(QStringLiteral("ActionMergeDocuments"));
    QAction* splitAct = window.findChild<QAction*>(QStringLiteral("ActionSplitDocument"));
    QVERIFY(mergeAct != nullptr);
    QVERIFY(splitAct != nullptr);
    QVERIFY(mergeAct->shortcut() == QKeySequence(QStringLiteral("Ctrl+Shift+M")));
    QVERIFY(splitAct->shortcut() == QKeySequence(QStringLiteral("Ctrl+Shift+L")));
    QVERIFY(mergeAct->isEnabled());
    QVERIFY(!splitAct->isEnabled());

    bool mergeInMenu = false;
    bool splitInMenu = false;
    for (QMenu* menu : window.findChildren<QMenu*>()) {
        if (menu->actions().contains(mergeAct)) {
            mergeInMenu = true;
        }
        if (menu->actions().contains(splitAct)) {
            splitInMenu = true;
        }
    }
    QVERIFY(mergeInMenu);
    QVERIFY(splitInMenu);

    window.openFile(docPath);
    QCoreApplication::processEvents();
    QTRY_VERIFY(splitAct->isEnabled());

    // 合并动作：定时器驱动模态对话框完成合并
    const QString mergedOut = dir.filePath(QStringLiteral("merged_result.md"));
    QTimer mergeTimer;
    int mergeAttempts = 0;
    bool mergeDriven = false;
    QObject::connect(&mergeTimer, &QTimer::timeout, [&]() {
        if (mergeDriven) {
            return;
        }
        if (++mergeAttempts > 500) {
            mergeTimer.stop();
            if (QWidget* modal = QApplication::activeModalWidget()) {
                modal->close();
            }
            return;
        }
        auto* dialog = qobject_cast<MergeDocumentsDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            return;
        }
        mergeDriven = true;
        mergeTimer.stop();
        dialog->addFile(f1);
        dialog->addFile(f2);
        dialog->setOutputPath(mergedOut);
        dialog->performMerge();
    });
    mergeTimer.start(10);
    mergeAct->trigger();
    mergeTimer.stop();
    QVERIFY(mergeDriven);
    QVERIFY2(QFileInfo::exists(mergedOut), "merged output missing");
    QCoreApplication::processEvents();
    const QString mergedAbs = QFileInfo(mergedOut).absoluteFilePath();
    bool mergedTabFound = false;
    for (DocumentTab* tab : window.findChildren<DocumentTab*>()) {
        if (tab->filePath() == mergedAbs) {
            mergedTabFound = true;
        }
    }
    QVERIFY(mergedTabFound);
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("已合并")));
    QVERIFY(QString::fromUtf8(readRawFile(mergedOut)).contains(QStringLiteral("# 文档一")));
    QVERIFY(QString::fromUtf8(readRawFile(mergedOut)).contains(QStringLiteral("# 文档二")));

    // 拆分动作：回到源文档并驱动拆分
    window.openFile(docPath);
    QCoreApplication::processEvents();
    QTRY_VERIFY(splitAct->isEnabled());
    const QString splitOut = dir.filePath(QStringLiteral("split_out"));
    QTimer splitTimer;
    int splitAttempts = 0;
    bool splitDriven = false;
    QObject::connect(&splitTimer, &QTimer::timeout, [&]() {
        if (splitDriven) {
            return;
        }
        if (++splitAttempts > 500) {
            splitTimer.stop();
            if (QWidget* modal = QApplication::activeModalWidget()) {
                modal->close();
            }
            return;
        }
        auto* dialog = qobject_cast<SplitDocumentDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            return;
        }
        splitDriven = true;
        splitTimer.stop();
        dialog->setMode(SplitMode::ByHeadingLevel);
        dialog->setHeadingLevel(2);
        dialog->setFilePrefix(QStringLiteral("s"));
        dialog->setOutputDir(splitOut);
        dialog->performSplit();
    });
    splitTimer.start(10);
    splitAct->trigger();
    splitTimer.stop();
    QVERIFY(splitDriven);
    QVERIFY(QDir(splitOut).exists());
    QVERIFY(QFileInfo::exists(splitOut + QStringLiteral("/s-00-前言.md")));
    QVERIFY(QFileInfo::exists(splitOut + QStringLiteral("/s-01-第一节.md")));
    QVERIFY(QFileInfo::exists(splitOut + QStringLiteral("/s-02-第二节.md")));
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("已拆分")));
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("3 个文件")));
    QVERIFY(window.statusBar()->currentMessage().contains(QDir::cleanPath(QFileInfo(splitOut).absoluteFilePath())));

    window.close();
    QCoreApplication::processEvents();
}

QTEST_MAIN(DocToolsTests)
#include "test_doctools.moc"
