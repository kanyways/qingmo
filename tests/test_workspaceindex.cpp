// QingMo - 知识库工作区索引单元测试（笔记解析 / 双链解析 / 反向链接 / 闪卡汇聚 / 嵌入 / 历史版本）
#include "core/textfile.h"
#include "knowledge/historystore.h"
#include "knowledge/workspaceindex.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

using namespace qingmo;

namespace {

bool writeUtf8File(const QString& path, const QString& content)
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

QString expectedCardId(const QString& absPath, const QString& question, const QString& answer)
{
    const QString input = absPath + QLatin1Char('\n') + question + QLatin1Char('\n') + answer;
    return QString::fromLatin1(
        QCryptographicHash::hash(input.toUtf8(), QCryptographicHash::Sha1).toHex());
}

/** 用独立临时连接在指定 SQLite 文件上执行一条 SQL，执行后立即释放连接。 */
bool execRawSql(const QString& dbPath, const QString& sql, QString* error = nullptr)
{
    const QString connName = QStringLiteral("qingmo_wi_raw_")
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool ok = false;
    QString localError;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(dbPath);
        if (!db.open()) {
            localError = db.lastError().text();
        } else {
            QSqlQuery query(db);
            ok = query.exec(sql);
            if (!ok) {
                localError = query.lastError().text();
            }
            query.finish();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    if (!ok && error) {
        *error = localError;
    }
    return ok;
}

/** 读取 SQLite PRAGMA user_version。 */
bool readSchemaVersion(const QString& dbPath, int* version, QString* error = nullptr)
{
    const QString connName = QStringLiteral("qingmo_wi_raw_")
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool ok = false;
    QString localError;
    int value = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(dbPath);
        if (!db.open()) {
            localError = db.lastError().text();
        } else {
            QSqlQuery query(db);
            if (!query.exec(QStringLiteral("PRAGMA user_version"))) {
                localError = query.lastError().text();
            } else if (!query.next()) {
                localError = QStringLiteral("PRAGMA user_version 无结果");
            } else {
                value = query.value(0).toInt();
                ok = true;
            }
            query.finish();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    if (!ok) {
        if (error) {
            *error = localError;
        }
        return false;
    }
    if (version) {
        *version = value;
    }
    return true;
}

/** 将嵌入语法文本解析为 EmbedRef 并返回（语法非法返回 default 结果）。 */
bool parseEmbed(const QString& text, EmbedRef* out)
{
    return WorkspaceIndex::parseEmbedSyntax(text, out);
}

} // namespace

class TestWorkspaceIndex : public QObject
{
    Q_OBJECT

private slots:
    void parseFrontMatterAndTitle();
    void parseTagsAndFence();
    void parseWikiLinks();
    void parseBlockAnchorsAndRefs();
    void parseFlashcards();
    void parseIgnoresFrontMatterAndFence();
    void parseStatsAndModifiedMs();

    void workspaceScanAndResolution();
    void workspaceBacklinksAndUnresolved();
    void workspaceUpdateAndRemove();
    void workspaceRebuildIdempotent();
    void workspaceDuplicateNames();

    void parseEmbedSyntaxAndScan();
    void resolveEmbedSectionsAndBlocks();
    void resolveEmbedSecurity();
    void resolveEmbedExpansionAndCycles();

    void historyStoreBasicsAndTimeline();
    void historyStoreDedupRetentionAndRollback();
    void historyStoreErrorsMigrationAndInjection();
};

void TestWorkspaceIndex::parseFrontMatterAndTitle()
{
    const QString absPath = QStringLiteral("/tmp/kb/我的笔记.md");
    const QString content = QStringLiteral(
        "---\n"
        "title: \"我的笔记\"\n"
        "tags: [知识管理, Qt]\n"
        "aliases:\n"
        "  - first\n"
        "  - \"second\"\n"
        "status: 进行中\n"
        "custom: 'value'\n"
        "---\n"
        "\n"
        "# 一级标题\n"
        "正文\n");
    const NoteMeta meta = parseNoteContent(absPath, content, 12345);
    QCOMPARE(meta.path, absPath);
    QCOMPARE(meta.modifiedMs, qint64(12345));
    QCOMPARE(meta.title, QStringLiteral("我的笔记"));
    QCOMPARE(meta.tags.size(), 2);
    QVERIFY(meta.tags.contains(QStringLiteral("知识管理")));
    QVERIFY(meta.tags.contains(QStringLiteral("Qt")));
    QCOMPARE(meta.frontMatter.value(QStringLiteral("title")), QStringLiteral("我的笔记"));
    QCOMPARE(meta.frontMatter.value(QStringLiteral("tags")), QStringLiteral("知识管理, Qt"));
    QCOMPARE(meta.frontMatter.value(QStringLiteral("aliases")), QStringLiteral("first, second"));
    QCOMPARE(meta.frontMatter.value(QStringLiteral("status")), QStringLiteral("进行中"));
    QCOMPARE(meta.frontMatter.value(QStringLiteral("custom")), QStringLiteral("value"));

    // 无 front matter 时取第一个 H1
    const NoteMeta h1 = parseNoteContent(QStringLiteral("/tmp/kb/demo.md"),
                                         QStringLiteral("正文\n## 二级\n# 真正标题\n## 另一个\n"));
    QCOMPARE(h1.title, QStringLiteral("真正标题"));
    QVERIFY(h1.frontMatter.isEmpty());

    // 无标题时取文件名去扩展名
    const NoteMeta fallback = parseNoteContent(QStringLiteral("/tmp/kb/文件名笔记.md"),
                                               QStringLiteral("只有正文\n"));
    QCOMPARE(fallback.title, QStringLiteral("文件名笔记"));

    // 列表形式的 tags 与自定义字段
    const NoteMeta listMeta = parseNoteContent(QStringLiteral("/tmp/kb/list.md"),
        QStringLiteral("---\n"
                       "tags:\n"
                       "  - alpha\n"
                       "  - beta\n"
                       "owner: 张三\n"
                       "---\n"
                       "正文\n"));
    QCOMPARE(listMeta.frontMatter.value(QStringLiteral("tags")), QStringLiteral("alpha, beta"));
    QCOMPARE(listMeta.frontMatter.value(QStringLiteral("owner")), QStringLiteral("张三"));
    QCOMPARE(listMeta.tags.size(), 2);
    QVERIFY(listMeta.tags.contains(QStringLiteral("alpha")));
    QVERIFY(listMeta.tags.contains(QStringLiteral("beta")));
}

void TestWorkspaceIndex::parseTagsAndFence()
{
    const QString content = QStringLiteral(
        "# 标题不是标签\n"
        "## 二级标题\n"
        "正文 #Qt #qt #工作-1 #中文标签 #_under\n"
        "连在一起 foo#notatag\n"
        "```text\n"
        "#代码标签\n"
        "[[代码链接]]\n"
        "```\n"
        "~~~\n"
        "#波浪代码标签\n"
        "~~~\n"
        "结尾 #after，中文\n");
    const NoteMeta meta = parseNoteContent(QStringLiteral("/tmp/kb/tags.md"), content);
    QCOMPARE(meta.tags.size(), 5);
    QCOMPARE(meta.tags.at(0), QStringLiteral("Qt"));
    QCOMPARE(meta.tags.at(1), QStringLiteral("工作-1"));
    QCOMPARE(meta.tags.at(2), QStringLiteral("中文标签"));
    QCOMPARE(meta.tags.at(3), QStringLiteral("_under"));
    QCOMPARE(meta.tags.at(4), QStringLiteral("after"));
    QVERIFY(!meta.tags.contains(QStringLiteral("标题不是标签")));
    QVERIFY(!meta.tags.contains(QStringLiteral("代码标签")));
    QVERIFY(!meta.tags.contains(QStringLiteral("波浪代码标签")));
    QVERIFY(!meta.tags.contains(QStringLiteral("notatag")));
    QVERIFY(meta.links.isEmpty());

    // front matter 的 tags 与正文合并，大小写不敏感去重
    const NoteMeta merged = parseNoteContent(QStringLiteral("/tmp/kb/merged.md"),
        QStringLiteral("---\n"
                       "tags: [Qt, \"知识管理\"]\n"
                       "---\n"
                       "正文 #qt #新标签\n"));
    QCOMPARE(merged.tags.size(), 3);
    QCOMPARE(merged.tags.at(0), QStringLiteral("Qt"));
    QCOMPARE(merged.tags.at(1), QStringLiteral("知识管理"));
    QCOMPARE(merged.tags.at(2), QStringLiteral("新标签"));
}

void TestWorkspaceIndex::parseWikiLinks()
{
    const QString content = QStringLiteral(
        "[[Target]]\n"
        "[[ target2 | 别名 ]]\n"
        "[[目标三#章节]]\n"
        "[[目标四#小节|显示]]\n"
        "[[#只有标题]]\n"
        "[[ | alias ]]\n"
        "[[跨行\n"
        "继续]]\n"
        "两个 [[A]] 与 [[B#H|X]]\n");
    const NoteMeta meta = parseNoteContent(QStringLiteral("/tmp/kb/links.md"), content);
    QCOMPARE(meta.links.size(), 6);

    QCOMPARE(meta.links.at(0).target, QStringLiteral("Target"));
    QCOMPARE(meta.links.at(0).heading, QString());
    QCOMPARE(meta.links.at(0).alias, QString());
    QCOMPARE(meta.links.at(0).line, 0);
    QCOMPARE(meta.links.at(0).raw, QStringLiteral("[[Target]]"));

    QCOMPARE(meta.links.at(1).target, QStringLiteral("target2"));
    QCOMPARE(meta.links.at(1).alias, QStringLiteral("别名"));
    QCOMPARE(meta.links.at(1).line, 1);
    QCOMPARE(meta.links.at(1).raw, QStringLiteral("[[ target2 | 别名 ]]"));

    QCOMPARE(meta.links.at(2).target, QStringLiteral("目标三"));
    QCOMPARE(meta.links.at(2).heading, QStringLiteral("章节"));
    QCOMPARE(meta.links.at(2).alias, QString());
    QCOMPARE(meta.links.at(2).line, 2);

    QCOMPARE(meta.links.at(3).target, QStringLiteral("目标四"));
    QCOMPARE(meta.links.at(3).heading, QStringLiteral("小节"));
    QCOMPARE(meta.links.at(3).alias, QStringLiteral("显示"));
    QCOMPARE(meta.links.at(3).line, 3);
    QCOMPARE(meta.links.at(3).raw, QStringLiteral("[[目标四#小节|显示]]"));

    QCOMPARE(meta.links.at(4).target, QStringLiteral("A"));
    QCOMPARE(meta.links.at(4).line, 8);
    QCOMPARE(meta.links.at(4).raw, QStringLiteral("[[A]]"));

    QCOMPARE(meta.links.at(5).target, QStringLiteral("B"));
    QCOMPARE(meta.links.at(5).heading, QStringLiteral("H"));
    QCOMPARE(meta.links.at(5).alias, QStringLiteral("X"));
    QCOMPARE(meta.links.at(5).line, 8);
    QCOMPARE(meta.links.at(5).raw, QStringLiteral("[[B#H|X]]"));
}

void TestWorkspaceIndex::parseBlockAnchorsAndRefs()
{
    const QString longText = QStringLiteral("字").repeated(140);
    const QString content = QStringLiteral(
        "段落一。 ^blk-1   \n"
        "^only-anchor\n"
        "这里引用 ((blk-1)) 和 ((blk-2 \"显示文本\")) 还有 ((blk_3 'single'))。\n"
        "非法 ((bad.id)) 与 行内^notanchor\n"
        "```\n"
        "代码内 ^fence-id ((fence-ref))\n"
        "```\n") + longText + QStringLiteral(" ^long\n");
    const NoteMeta meta = parseNoteContent(QStringLiteral("/tmp/kb/blocks.md"), content);
    QCOMPARE(meta.blocks.size(), 3);
    QCOMPARE(meta.blocks.at(0).id, QStringLiteral("blk-1"));
    QCOMPARE(meta.blocks.at(0).line, 0);
    QCOMPARE(meta.blocks.at(0).preview, QStringLiteral("段落一。"));
    QCOMPARE(meta.blocks.at(1).id, QStringLiteral("only-anchor"));
    QCOMPARE(meta.blocks.at(1).line, 1);
    QCOMPARE(meta.blocks.at(1).preview, QString());
    QCOMPARE(meta.blocks.at(2).id, QStringLiteral("long"));
    QCOMPARE(meta.blocks.at(2).line, 7);
    QCOMPARE(meta.blocks.at(2).preview.size(), 120);
    QCOMPARE(meta.blocks.at(2).preview, longText.left(120));
    for (int i = 0; i < meta.blocks.size(); ++i) {
        QVERIFY(meta.blocks.at(i).id != QStringLiteral("notanchor"));
    }

    QCOMPARE(meta.blockRefs.size(), 3);
    QCOMPARE(meta.blockRefs.at(0).id, QStringLiteral("blk-1"));
    QCOMPARE(meta.blockRefs.at(0).anchorText, QString());
    QCOMPARE(meta.blockRefs.at(0).line, 2);
    QCOMPARE(meta.blockRefs.at(1).id, QStringLiteral("blk-2"));
    QCOMPARE(meta.blockRefs.at(1).anchorText, QStringLiteral("显示文本"));
    QCOMPARE(meta.blockRefs.at(1).line, 2);
    QCOMPARE(meta.blockRefs.at(2).id, QStringLiteral("blk_3"));
    QCOMPARE(meta.blockRefs.at(2).anchorText, QStringLiteral("single"));
    QCOMPARE(meta.blockRefs.at(2).line, 2);
}

void TestWorkspaceIndex::parseFlashcards()
{
    const QString absPath = QStringLiteral("/tmp/kb/cards.md");
    const QString content = QStringLiteral(
        "Q: 同题同答 A: 立即回答\n"
        "Q: 多行\n"
        "A: 第一行\n"
        "第二行\n"
        "\n"
        "问：中文问题\n"
        "答：中文答案\n"
        "第二行中文\n"
        "\n"
        "Q: 空答案丢弃\n"
        "A:\n"
        "\n"
        "Q: 最后\n"
        "A: 结尾\n");
    const NoteMeta meta = parseNoteContent(absPath, content);
    QCOMPARE(meta.flashcards.size(), 4);

    QCOMPARE(meta.flashcards.at(0).filePath, absPath);
    QCOMPARE(meta.flashcards.at(0).question, QStringLiteral("同题同答"));
    QCOMPARE(meta.flashcards.at(0).answer, QStringLiteral("立即回答"));
    QCOMPARE(meta.flashcards.at(0).line, 0);
    QCOMPARE(meta.flashcards.at(0).id,
             expectedCardId(absPath, QStringLiteral("同题同答"), QStringLiteral("立即回答")));

    QCOMPARE(meta.flashcards.at(1).question, QStringLiteral("多行"));
    QCOMPARE(meta.flashcards.at(1).answer, QStringLiteral("第一行\n第二行"));
    QCOMPARE(meta.flashcards.at(1).line, 1);
    QCOMPARE(meta.flashcards.at(1).id,
             expectedCardId(absPath, QStringLiteral("多行"), QStringLiteral("第一行\n第二行")));

    QCOMPARE(meta.flashcards.at(2).question, QStringLiteral("中文问题"));
    QCOMPARE(meta.flashcards.at(2).answer, QStringLiteral("中文答案\n第二行中文"));
    QCOMPARE(meta.flashcards.at(2).line, 5);
    QCOMPARE(meta.flashcards.at(2).id,
             expectedCardId(absPath, QStringLiteral("中文问题"),
                            QStringLiteral("中文答案\n第二行中文")));

    QCOMPARE(meta.flashcards.at(3).question, QStringLiteral("最后"));
    QCOMPARE(meta.flashcards.at(3).answer, QStringLiteral("结尾"));
    QCOMPARE(meta.flashcards.at(3).line, 12);

    // 无空行分隔的连续卡片
    const NoteMeta consecutive = parseNoteContent(
        QStringLiteral("/tmp/kb/cards2.md"),
        QStringLiteral("Q: q1\nA: a1\nQ: q2\nA: a2\n"));
    QCOMPARE(consecutive.flashcards.size(), 2);
    QCOMPARE(consecutive.flashcards.at(0).question, QStringLiteral("q1"));
    QCOMPARE(consecutive.flashcards.at(0).answer, QStringLiteral("a1"));
    QCOMPARE(consecutive.flashcards.at(0).line, 0);
    QCOMPARE(consecutive.flashcards.at(1).question, QStringLiteral("q2"));
    QCOMPARE(consecutive.flashcards.at(1).answer, QStringLiteral("a2"));
    QCOMPARE(consecutive.flashcards.at(1).line, 2);

    // id 稳定性：同内容同路径相同；问题变化后不同
    const NoteMeta again = parseNoteContent(absPath, content);
    QCOMPARE(again.flashcards.at(0).id, meta.flashcards.at(0).id);
    const NoteMeta changed = parseNoteContent(absPath, QStringLiteral("Q: 改过的问题\nA: 立即回答\n"));
    QVERIFY(changed.flashcards.at(0).id != meta.flashcards.at(0).id);

    // 代码块内不抽取卡片
    const NoteMeta fenced = parseNoteContent(QStringLiteral("/tmp/kb/cards3.md"),
        QStringLiteral("```\nQ: 代码内\nA: 不应抽取\n```\n"));
    QVERIFY(fenced.flashcards.isEmpty());
}

void TestWorkspaceIndex::parseIgnoresFrontMatterAndFence()
{
    const QString content = QStringLiteral(
        "---\n"
        "title: 隔离测试\n"
        "note: \"[[FrontMatterLink]] #fake-tag\"\n"
        "---\n"
        "正文 [[RealLink]] #real-tag\n"
        "```markdown\n"
        "[[FenceLink]] #fence-tag ((fence-ref)) ^fence-id\n"
        "Q: 围栏内问题\n"
        "A: 围栏内答案\n"
        "```\n"
        "[[AfterFence]]\n");
    const NoteMeta meta = parseNoteContent(QStringLiteral("/tmp/kb/ignore.md"), content);
    QCOMPARE(meta.title, QStringLiteral("隔离测试"));
    QCOMPARE(meta.links.size(), 2);
    QCOMPARE(meta.links.at(0).target, QStringLiteral("RealLink"));
    QCOMPARE(meta.links.at(0).line, 4);
    QCOMPARE(meta.links.at(1).target, QStringLiteral("AfterFence"));
    QCOMPARE(meta.links.at(1).line, 10);
    QCOMPARE(meta.tags.size(), 1);
    QCOMPARE(meta.tags.at(0), QStringLiteral("real-tag"));
    QVERIFY(meta.blocks.isEmpty());
    QVERIFY(meta.blockRefs.isEmpty());
    QVERIFY(meta.flashcards.isEmpty());
}

void TestWorkspaceIndex::parseStatsAndModifiedMs()
{
    const QString content = QStringLiteral("你好 world hello_world\n第二行\n");
    const NoteMeta meta = parseNoteContent(QStringLiteral("/tmp/kb/stats.md"), content);
    const Stats stats = computeStats(content);
    QCOMPARE(meta.wordCount, stats.words);
    QCOMPARE(meta.charCount, static_cast<int>(stats.chars));
    QCOMPARE(meta.lineCount, stats.lines);
    QCOMPARE(meta.modifiedMs, qint64(0));
    QCOMPARE(meta.wordCount, 7);
}

void TestWorkspaceIndex::workspaceScanAndResolution()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());

    const QString alphaPath = root + QStringLiteral("/alpha.md");
    const QString betaPath = root + QStringLiteral("/beta.md");
    const QString gammaPath = root + QStringLiteral("/sub/gamma.markdown");

    QVERIFY(writeUtf8File(alphaPath, QStringLiteral(
        "---\n"
        "title: Alpha Title\n"
        "tags: [a]\n"
        "---\n"
        "# Alpha Heading\n"
        "[[beta]]\n"
        "[[sub/gamma]]\n"
        "[[Missing]]\n")));
    QVERIFY(writeUtf8File(betaPath, QStringLiteral(
        "# Beta\n"
        "[[alpha#Alpha Heading]]\n"
        "Q: Beta Q\n"
        "A: Beta A\n")));
    QVERIFY(writeUtf8File(gammaPath, QStringLiteral(
        "---\n"
        "title: Gamma Custom\n"
        "---\n"
        "# Gamma H1\n"
        "[[beta|B]]\n"
        "[[Missing]]\n"
        "Q: Gamma Q\n"
        "A: Gamma A\n")));

    // 应被忽略的文件与目录
    QVERIFY(writeUtf8File(root + QStringLiteral("/.hidden.md"), QStringLiteral("[[hidden]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/.hidden-dir/secret.md"), QStringLiteral("# secret")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/build/skip.md"), QStringLiteral("# build")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/node_modules/skip.md"), QStringLiteral("# nm")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/dist/skip.md"), QStringLiteral("# dist")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/notes.txt"), QStringLiteral("# txt")));

    WorkspaceIndex index(root);
    const WorkspaceSnapshot& snap = index.snapshot();
    QCOMPARE(index.root(), root);
    QCOMPARE(snap.root, root);
    QCOMPARE(snap.notes.size(), 3);
    QVERIFY(snap.notes.contains(alphaPath));
    QVERIFY(snap.notes.contains(betaPath));
    QVERIFY(snap.notes.contains(gammaPath));

    const NoteMeta* alphaNote = index.note(alphaPath);
    QVERIFY(alphaNote != nullptr);
    QCOMPARE(alphaNote->title, QStringLiteral("Alpha Title"));
    QCOMPARE(alphaNote->modifiedMs, QFileInfo(alphaPath).lastModified().toMSecsSinceEpoch());
    QVERIFY(index.note(root + QStringLiteral("/missing.md")) == nullptr);

    // 文件名 / 去扩展名 / 带后缀
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("beta")), betaPath);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("beta.md")), betaPath);
    // 绝对路径
    QCOMPARE(index.resolveLinkTarget(alphaPath), alphaPath);
    QCOMPARE(index.resolveLinkTarget(betaPath), betaPath);
    // 根相对路径
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("sub/gamma")), gammaPath);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("sub/gamma.markdown")), gammaPath);
    // 标题（front matter 与 H1）
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("Gamma Custom")), gammaPath);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("Alpha Title")), alphaPath);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("alpha title")), alphaPath);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("Beta")), betaPath);
    // 相对当前文件
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("../beta"), gammaPath), betaPath);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("sub/gamma"), alphaPath), gammaPath);
    // 未找到
    QVERIFY(index.resolveLinkTarget(QStringLiteral("no-such-note")).isEmpty());
    QVERIFY(index.resolveLinkTarget(QStringLiteral("   ")).isEmpty());
}

void TestWorkspaceIndex::workspaceBacklinksAndUnresolved()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());
    const QString alphaPath = root + QStringLiteral("/alpha.md");
    const QString betaPath = root + QStringLiteral("/beta.md");
    const QString gammaPath = root + QStringLiteral("/sub/gamma.md");

    QVERIFY(writeUtf8File(alphaPath, QStringLiteral(
        "---\n"
        "title: Alpha Title\n"
        "tags: [a]\n"
        "---\n"
        "# Alpha Heading\n"
        "[[beta]]\n"
        "[[sub/gamma]]\n"
        "[[Missing]]\n")));
    QVERIFY(writeUtf8File(betaPath, QStringLiteral(
        "# Beta\n"
        "[[alpha#Alpha Heading]]\n"
        "Q: Beta Q\n"
        "A: Beta A\n")));
    QVERIFY(writeUtf8File(gammaPath, QStringLiteral(
        "---\n"
        "title: Gamma Custom\n"
        "---\n"
        "# Gamma H1\n"
        "[[beta|B]]\n"
        "[[Missing]]\n"
        "Q: Gamma Q\n"
        "A: Gamma A\n")));

    WorkspaceIndex index;
    index.setRoot(root);

    const QVector<Backlink> betaBacklinks = index.backlinksFor(betaPath);
    QCOMPARE(betaBacklinks.size(), 2);
    QMap<QString, Backlink> bySource;
    for (int i = 0; i < betaBacklinks.size(); ++i) {
        bySource.insert(betaBacklinks.at(i).fromPath, betaBacklinks.at(i));
    }
    QVERIFY(bySource.contains(alphaPath));
    QCOMPARE(bySource.value(alphaPath).line, 5);
    QCOMPARE(bySource.value(alphaPath).context, QStringLiteral("[[beta]]"));
    QCOMPARE(bySource.value(alphaPath).raw, QStringLiteral("[[beta]]"));
    QVERIFY(bySource.contains(gammaPath));
    QCOMPARE(bySource.value(gammaPath).line, 4);
    QCOMPARE(bySource.value(gammaPath).context, QStringLiteral("[[beta|B]]"));
    QCOMPARE(bySource.value(gammaPath).raw, QStringLiteral("[[beta|B]]"));

    const QVector<Backlink> alphaBacklinks = index.backlinksFor(alphaPath);
    QCOMPARE(alphaBacklinks.size(), 1);
    QCOMPARE(alphaBacklinks.at(0).fromPath, betaPath);
    QCOMPARE(alphaBacklinks.at(0).line, 1);
    QCOMPARE(alphaBacklinks.at(0).context, QStringLiteral("[[alpha#Alpha Heading]]"));
    QCOMPARE(alphaBacklinks.at(0).raw, QStringLiteral("[[alpha#Alpha Heading]]"));

    QVERIFY(index.backlinksFor(root + QStringLiteral("/none.md")).isEmpty());

    const QStringList unresolved = index.snapshot().unresolvedTargets;
    QCOMPARE(unresolved.size(), 1);
    QCOMPARE(unresolved.at(0), QStringLiteral("Missing"));

    const QVector<FlashcardSource> cards = index.snapshot().allFlashcards;
    QCOMPARE(cards.size(), 2);
    QCOMPARE(cards.at(0).filePath, betaPath);
    QCOMPARE(cards.at(0).question, QStringLiteral("Beta Q"));
    QCOMPARE(cards.at(0).line, 2);
    QCOMPARE(cards.at(0).id, expectedCardId(betaPath, QStringLiteral("Beta Q"), QStringLiteral("Beta A")));
    QCOMPARE(cards.at(1).filePath, gammaPath);
    QCOMPARE(cards.at(1).question, QStringLiteral("Gamma Q"));
    QCOMPARE(cards.at(1).line, 6);
    QCOMPARE(cards.at(1).id, expectedCardId(gammaPath, QStringLiteral("Gamma Q"), QStringLiteral("Gamma A")));
}

void TestWorkspaceIndex::workspaceUpdateAndRemove()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());
    const QString aPath = root + QStringLiteral("/a.md");
    const QString bPath = root + QStringLiteral("/b.md");
    const QString cPath = root + QStringLiteral("/c.md");
    const QString longLine = QString(170, QLatin1Char('x')) + QStringLiteral(" [[c]] 尾巴");

    QVERIFY(writeUtf8File(aPath, QStringLiteral("链接 [[b]]\n")));
    QVERIFY(writeUtf8File(bPath, QStringLiteral("# B\n")));
    QVERIFY(writeUtf8File(cPath, QStringLiteral("# C\n")));

    WorkspaceIndex index(root);
    QCOMPARE(index.snapshot().notes.size(), 3);
    QCOMPARE(index.backlinksFor(bPath).size(), 1);
    QCOMPARE(index.backlinksFor(bPath).at(0).fromPath, aPath);

    // 修改 a.md：改为链接 c（长行验证 context 截断 160）
    QVERIFY(writeUtf8File(aPath, QStringLiteral("开头\n") + longLine + QStringLiteral("\n")));
    QVERIFY(index.updateFile(aPath));
    QVERIFY(index.backlinksFor(bPath).isEmpty());
    const QVector<Backlink> cBacklinks = index.backlinksFor(cPath);
    QCOMPARE(cBacklinks.size(), 1);
    QCOMPARE(cBacklinks.at(0).fromPath, aPath);
    QCOMPARE(cBacklinks.at(0).line, 1);
    QCOMPARE(cBacklinks.at(0).context.size(), 160);
    QVERIFY(cBacklinks.at(0).context.startsWith(QString(100, QLatin1Char('x'))));
    QVERIFY(index.snapshot().unresolvedTargets.isEmpty());

    // 修改 b.md 链接 a，c 再无链接后 b 的反链来自 c? 这里先让 b 指向 a
    QVERIFY(writeUtf8File(bPath, QStringLiteral("[[a]]\n")));
    QVERIFY(index.updateFile(bPath));
    QCOMPARE(index.backlinksFor(aPath).size(), 1);
    QCOMPARE(index.backlinksFor(aPath).at(0).fromPath, bPath);
    QCOMPARE(index.note(bPath)->links.size(), 1);

    // 不存在的文件：updateFile 返回 false 并从索引移除
    const QString gonePath = root + QStringLiteral("/gone.md");
    QVERIFY(writeUtf8File(gonePath, QStringLiteral("[[a]]\n")));
    QVERIFY(index.updateFile(gonePath));
    QCOMPARE(index.backlinksFor(aPath).size(), 2);
    QVERIFY(QFile::remove(gonePath));
    QVERIFY(!index.updateFile(gonePath));
    QVERIFY(index.note(gonePath) == nullptr);
    QCOMPARE(index.backlinksFor(aPath).size(), 1);

    // removeFile 移除后相关反链与出链消失，且目标变为未解析
    QVERIFY(index.removeFile(aPath));
    QVERIFY(index.note(aPath) == nullptr);
    QVERIFY(index.backlinksFor(aPath).isEmpty());
    QVERIFY(index.snapshot().unresolvedTargets.contains(QStringLiteral("a")));
    QVERIFY(!index.removeFile(aPath));

    // 修改文件内容使其成为二进制/读取失败时会从索引移除
    QVERIFY(index.removeFile(bPath));
    QCOMPARE(index.snapshot().notes.size(), 1);
    QVERIFY(index.note(cPath) != nullptr);
}

void TestWorkspaceIndex::workspaceRebuildIdempotent()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());
    const QString aPath = root + QStringLiteral("/a.md");
    const QString bPath = root + QStringLiteral("/sub/b.md");
    QVERIFY(writeUtf8File(aPath, QStringLiteral("[[b]] [[b]] [[未知]]\nQ: q\nA: a\n")));
    QVERIFY(writeUtf8File(bPath, QStringLiteral("# B\n[[a]]\n")));

    WorkspaceIndex index(root);
    const int noteCount = index.snapshot().notes.size();
    const int backlinkACount = index.backlinksFor(aPath).size();
    const int backlinkBCount = index.backlinksFor(bPath).size();
    const QStringList unresolved = index.snapshot().unresolvedTargets;
    const int cardCount = index.snapshot().allFlashcards.size();
    QCOMPARE(noteCount, 2);
    QCOMPARE(backlinkBCount, 2);
    QCOMPARE(backlinkACount, 1);
    QCOMPARE(unresolved.size(), 1);
    QCOMPARE(cardCount, 1);

    index.rebuild();
    index.rebuild();
    QCOMPARE(index.snapshot().notes.size(), noteCount);
    QCOMPARE(index.backlinksFor(aPath).size(), backlinkACount);
    QCOMPARE(index.backlinksFor(bPath).size(), backlinkBCount);
    QCOMPARE(index.snapshot().unresolvedTargets, unresolved);
    QCOMPARE(index.snapshot().allFlashcards.size(), cardCount);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("b")), bPath);

    index.clear();
    QVERIFY(index.root().isEmpty());
    QVERIFY(index.snapshot().notes.isEmpty());
    QVERIFY(index.snapshot().backlinks.isEmpty());
    QVERIFY(index.snapshot().unresolvedTargets.isEmpty());
    QVERIFY(index.snapshot().allFlashcards.isEmpty());
}

void TestWorkspaceIndex::workspaceDuplicateNames()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());
    const QString aDup = root + QStringLiteral("/a/dup.md");
    const QString bDup = root + QStringLiteral("/b/dup.md");
    const QString rootNote = root + QStringLiteral("/note.md");
    const QString bNote = root + QStringLiteral("/b/note.md");
    const QString bCaller = root + QStringLiteral("/b/caller.md");
    const QString cOther = root + QStringLiteral("/c/other.md");

    QVERIFY(writeUtf8File(aDup, QStringLiteral("# A dup\n")));
    QVERIFY(writeUtf8File(bDup, QStringLiteral("# B dup\n")));
    QVERIFY(writeUtf8File(rootNote, QStringLiteral("# Root note\n")));
    QVERIFY(writeUtf8File(bNote, QStringLiteral("# B note\n")));
    QVERIFY(writeUtf8File(bCaller, QStringLiteral("[[dup]] [[note]]\n")));
    QVERIFY(writeUtf8File(cOther, QStringLiteral("[[dup]]\n")));

    WorkspaceIndex index(root);
    QCOMPARE(index.snapshot().notes.size(), 6);

    // 多篇同名：优先同目录
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("dup"), bCaller), bDup);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("note"), bCaller), bNote);
    // 不在任一目录：路径字典序最小
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("dup"), cOther), aDup);
    QCOMPARE(index.resolveLinkTarget(QStringLiteral("dup")), aDup);

    // 反向链接落到各自解析到的目标
    const QVector<Backlink> aBacklinks = index.backlinksFor(aDup);
    QCOMPARE(aBacklinks.size(), 1);
    QCOMPARE(aBacklinks.at(0).fromPath, cOther);
    const QVector<Backlink> bBacklinks = index.backlinksFor(bDup);
    QCOMPARE(bBacklinks.size(), 1);
    QCOMPARE(bBacklinks.at(0).fromPath, bCaller);
    QCOMPARE(index.backlinksFor(bNote).size(), 1);
    QVERIFY(index.backlinksFor(rootNote).isEmpty());
}

void TestWorkspaceIndex::parseEmbedSyntaxAndScan()
{
    EmbedRef ref;
    QVERIFY(parseEmbed(QStringLiteral("  ![[笔记#标题]]  "), &ref));
    QVERIFY(!ref.isBlockRef);
    QCOMPARE(ref.raw, QStringLiteral("![[笔记#标题]]"));
    QCOMPARE(ref.target, QStringLiteral("笔记"));
    QCOMPARE(ref.heading, QStringLiteral("标题"));
    QVERIFY(ref.blockId.isEmpty());
    QCOMPARE(ref.line, 0);
    QCOMPARE(ref.column, 0);

    QVERIFY(parseEmbed(QStringLiteral("![[笔记]]"), &ref));
    QCOMPARE(ref.target, QStringLiteral("笔记"));
    QVERIFY(ref.heading.isEmpty());
    QVERIFY(ref.blockId.isEmpty());
    QVERIFY(!ref.isBlockRef);

    QVERIFY(parseEmbed(QStringLiteral("![[笔记#^blk-1]]"), &ref));
    QCOMPARE(ref.target, QStringLiteral("笔记"));
    QVERIFY(ref.heading.isEmpty());
    QCOMPARE(ref.blockId, QStringLiteral("blk-1"));
    QVERIFY(!ref.isBlockRef);

    QVERIFY(parseEmbed(QStringLiteral("![[#本地标题]]"), &ref));
    QVERIFY(ref.target.isEmpty());
    QCOMPARE(ref.heading, QStringLiteral("本地标题"));
    QVERIFY(ref.blockId.isEmpty());

    QVERIFY(parseEmbed(QStringLiteral("![[#^local-block]]"), &ref));
    QVERIFY(ref.target.isEmpty());
    QVERIFY(ref.heading.isEmpty());
    QCOMPARE(ref.blockId, QStringLiteral("local-block"));

    QVERIFY(parseEmbed(QStringLiteral("![[笔记#标题|别名]]"), &ref));
    QCOMPARE(ref.target, QStringLiteral("笔记"));
    QCOMPARE(ref.heading, QStringLiteral("标题"));

    QVERIFY(parseEmbed(QStringLiteral("!((blk-1))"), &ref));
    QVERIFY(ref.isBlockRef);
    QVERIFY(ref.target.isEmpty());
    QCOMPARE(ref.blockId, QStringLiteral("blk-1"));
    QVERIFY(ref.heading.isEmpty());

    QVERIFY(parseEmbed(QStringLiteral("!((note#^blk_2))"), &ref));
    QVERIFY(ref.isBlockRef);
    QCOMPARE(ref.target, QStringLiteral("note"));
    QCOMPARE(ref.blockId, QStringLiteral("blk_2"));

    // 非法形式
    QVERIFY(!parseEmbed(QStringLiteral("![[ ]]"), &ref));
    QVERIFY(!parseEmbed(QStringLiteral("![[#]]"), &ref));
    QVERIFY(!parseEmbed(QStringLiteral("![[note#^bad.id]]"), &ref));
    QVERIFY(!parseEmbed(QStringLiteral("!((bad.id))"), &ref));
    QVERIFY(!parseEmbed(QStringLiteral("[[普通链接]]"), &ref));
    QVERIFY(!parseEmbed(QString(), &ref));
    QVERIFY(!WorkspaceIndex::parseEmbedSyntax(QStringLiteral("![[note]]"), nullptr));

    // 文档内扫描：忽略 front matter 与围栏代码块，记录行列号
    const QString content = QStringLiteral(
        "---\n"
        "embed: \"![[FrontMatter]]\"\n"
        "---\n"
        "![[笔记#标题]] 前文 !((blk-1)) 后文\n"
        "  ![[#本地]]\n"
        "```\n"
        "![[FenceEmbed]] !((fence-ref))\n"
        "```\n"
        "![[笔记2]]\n"
        "非法 ![[ ]] !((bad.id))");
    const NoteMeta meta = parseNoteContent(QStringLiteral("/tmp/kb/embed.md"), content);
    QCOMPARE(meta.embeds.size(), 4);
    QCOMPARE(meta.embeds.at(0).raw, QStringLiteral("![[笔记#标题]]"));
    QCOMPARE(meta.embeds.at(0).line, 3);
    QCOMPARE(meta.embeds.at(0).column, 0);
    QCOMPARE(meta.embeds.at(0).target, QStringLiteral("笔记"));
    QCOMPARE(meta.embeds.at(0).heading, QStringLiteral("标题"));

    QCOMPARE(meta.embeds.at(1).raw, QStringLiteral("!((blk-1))"));
    QCOMPARE(meta.embeds.at(1).line, 3);
    QCOMPARE(meta.embeds.at(1).column, QStringLiteral("![[笔记#标题]] 前文 ").size());
    QVERIFY(meta.embeds.at(1).isBlockRef);
    QCOMPARE(meta.embeds.at(1).blockId, QStringLiteral("blk-1"));

    QCOMPARE(meta.embeds.at(2).raw, QStringLiteral("![[#本地]]"));
    QCOMPARE(meta.embeds.at(2).line, 4);
    QCOMPARE(meta.embeds.at(2).column, 2);
    QVERIFY(meta.embeds.at(2).target.isEmpty());
    QCOMPARE(meta.embeds.at(2).heading, QStringLiteral("本地"));

    QCOMPARE(meta.embeds.at(3).raw, QStringLiteral("![[笔记2]]"));
    QCOMPARE(meta.embeds.at(3).line, 8);
    QCOMPARE(meta.embeds.at(3).column, 0);
}

void TestWorkspaceIndex::resolveEmbedSectionsAndBlocks()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());
    const QString targetPath = root + QStringLiteral("/target.md");
    const QString targetContent = QStringLiteral(
        "# Target 标题\n"
        "开头说明\n"
        "\n"
        "## 章节 A\n"
        "章节 A 第一行\n"
        "章节 A 第二行\n"
        "\n"
        "### 子节 A1\n"
        "子节内容\n"
        "\n"
        "## 章节 B\n"
        "章节 B 内容\n"
        "\n"
        "## 章节 C\n"
        "段落一第一行\n"
        "段落一第二行 ^blk-2\n"
        "\n"
        "段落二内容 ^blk-3");
    const QString sourcePath = root + QStringLiteral("/source.md");
    const QString sourceContent = QStringLiteral(
        "# 源\n"
        "本地块内容 ^local-blk\n"
        "\n"
        "![[target#章节 A]]\n"
        "![[target]]\n"
        "![[target#^blk-2]]\n"
        "![[#源]]\n"
        "!((local-blk))");
    QVERIFY(writeUtf8File(targetPath, targetContent));
    QVERIFY(writeUtf8File(sourcePath, sourceContent));

    WorkspaceIndex index(root);
    QCOMPARE(index.snapshot().notes.size(), 2);

    const auto resolveText = [&index](const QString& text, const QString& fromPath) {
        EmbedRef ref;
        if (!WorkspaceIndex::parseEmbedSyntax(text, &ref)) {
            return EmbedResolveResult();
        }
        return index.resolveEmbed(ref, fromPath);
    };

    // 标题章节：标题行到下一同级/上级标题之前，去除末尾空行
    EmbedResolveResult r = resolveText(QStringLiteral("![[target#章节 A]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, targetPath);
    QCOMPARE(r.startLine, 3);
    QCOMPARE(r.endLine, 8);
    QCOMPARE(r.content, QStringLiteral(
        "## 章节 A\n"
        "章节 A 第一行\n"
        "章节 A 第二行\n"
        "\n"
        "### 子节 A1\n"
        "子节内容"));

    // 标题匹配忽略大小写与首尾空白
    r = resolveText(QStringLiteral("![[target#  章节 b  ]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.startLine, 10);
    QCOMPARE(r.endLine, 11);
    QCOMPARE(r.content, QStringLiteral("## 章节 B\n章节 B 内容"));

    // 整篇嵌入
    r = resolveText(QStringLiteral("![[target]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, targetPath);
    QCOMPARE(r.startLine, 0);
    QCOMPARE(r.endLine, 17);
    QCOMPARE(r.content, targetContent);

    // 块嵌入：所在段落到空行/标题边界，并移除 ^id
    r = resolveText(QStringLiteral("![[target#^blk-2]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.startLine, 14);
    QCOMPARE(r.endLine, 15);
    QCOMPARE(r.content, QStringLiteral("段落一第一行\n段落一第二行"));

    r = resolveText(QStringLiteral("![[target#^blk-3]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.startLine, 17);
    QCOMPARE(r.endLine, 17);
    QCOMPARE(r.content, QStringLiteral("段落二内容"));

    // 同文档标题与块嵌入
    r = resolveText(QStringLiteral("![[#源]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, sourcePath);
    QCOMPARE(r.startLine, 0);
    QVERIFY(r.content.startsWith(QStringLiteral("# 源\n本地块内容 ^local-blk")));

    r = resolveText(QStringLiteral("!((local-blk))"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, sourcePath);
    QCOMPARE(r.startLine, 1);
    QCOMPARE(r.endLine, 1);
    QCOMPARE(r.content, QStringLiteral("本地块内容"));

    // 跨文档块引用扩展形式
    r = resolveText(QStringLiteral("!((target#^blk-3))"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, targetPath);
    QCOMPARE(r.content, QStringLiteral("段落二内容"));

    // 自引用标题嵌入（在目标文件内解析）
    r = resolveText(QStringLiteral("![[#章节 B]]"), targetPath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, targetPath);
    QCOMPARE(r.startLine, 10);
    QCOMPARE(r.endLine, 11);
    QCOMPARE(r.content, QStringLiteral("## 章节 B\n章节 B 内容"));

    // 错误路径
    r = resolveText(QStringLiteral("![[target#不存在的标题]]"), sourcePath);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("未找到标题")));
    QVERIFY(r.content.isEmpty());

    r = resolveText(QStringLiteral("![[target#^no-such-block]]"), sourcePath);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("未找到块")));
    QVERIFY(r.content.isEmpty());

    r = resolveText(QStringLiteral("![[missing-note]]"), sourcePath);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("未找到嵌入目标")));

    EmbedRef selfRef;
    QVERIFY(parseEmbed(QStringLiteral("![[#章节 B]]"), &selfRef));
    r = index.resolveEmbed(selfRef);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("来源文档")));

    WorkspaceIndex emptyIndex;
    EmbedRef ref;
    QVERIFY(parseEmbed(QStringLiteral("![[target]]"), &ref));
    r = emptyIndex.resolveEmbed(ref, sourcePath);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("工作区根目录未设置")));

    // 围栏代码块内的块锚点不命中；正文块可命中有空行分隔的段落
    const QString fencedPath = root + QStringLiteral("/fenced.md");
    QVERIFY(writeUtf8File(fencedPath, QStringLiteral("```\n代码 ^fake\n```\n正文 ^real")));
    QVERIFY(index.updateFile(fencedPath));
    r = resolveText(QStringLiteral("![[fenced#^fake]]"), sourcePath);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("未找到块")));
    r = resolveText(QStringLiteral("![[fenced#^real]]"), sourcePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.content, QStringLiteral("正文"));
}

void TestWorkspaceIndex::resolveEmbedSecurity()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString base = QDir::cleanPath(temp.path());
    const QString root = base + QStringLiteral("/workspace");
    const QString outsideDir = base + QStringLiteral("/outside");
    const QString secretPath = base + QStringLiteral("/secret.md");
    const QString outsideLeak = outsideDir + QStringLiteral("/leak.md");
    const QString notePath = root + QStringLiteral("/note.md");

    QVERIFY(writeUtf8File(secretPath, QStringLiteral("SUPER SECRET 越界内容")));
    QVERIFY(writeUtf8File(outsideLeak, QStringLiteral("LEAK 内容")));
    QVERIFY(writeUtf8File(notePath, QStringLiteral(
        "# Note\n"
        "![[../secret]]\n"
        "![[escape]]\n"
        "![[escape.md]]\n"
        "![[escapedir/leak]]\n")));

    // 符号链接：工作区内的文件/目录链接指向工作区外
    const QString linkFile = root + QStringLiteral("/escape.md");
    QVERIFY(QFile::link(secretPath, linkFile));
    QVERIFY(QFileInfo(linkFile).isSymLink());
    const QString linkDir = root + QStringLiteral("/escapedir");
    QVERIFY(QFile::link(outsideDir, linkDir));
    QVERIFY(QFileInfo(linkDir).isSymLink());

    WorkspaceIndex index(root);
    // 索引本身跳过符号链接，仅普通文件 note.md 入索引
    QCOMPARE(index.snapshot().notes.size(), 1);
    QVERIFY(index.note(notePath) != nullptr);
    QVERIFY(index.note(linkFile) == nullptr);

    const auto resolveText = [&index](const QString& text, const QString& fromPath) {
        EmbedRef ref;
        if (!WorkspaceIndex::parseEmbedSyntax(text, &ref)) {
            return EmbedResolveResult();
        }
        return index.resolveEmbed(ref, fromPath);
    };

    const QStringList evilTargets = {
        QStringLiteral("![[../secret]]"),
        QStringLiteral("![[../../") + QFileInfo(base).fileName() + QStringLiteral("/secret]]"),
        QStringLiteral("![[escape]]"),
        QStringLiteral("![[escape.md]]"),
        QStringLiteral("![[escapedir/leak]]"),
        QStringLiteral("![[") + secretPath + QStringLiteral("]]"),
        QStringLiteral("![[") + base + QStringLiteral("/../") + QFileInfo(base).fileName()
            + QStringLiteral("/secret.md]]")
    };
    for (const QString& target : evilTargets) {
        EmbedRef ref;
        QVERIFY2(WorkspaceIndex::parseEmbedSyntax(target, &ref), qPrintable(target));
        const EmbedResolveResult r = index.resolveEmbed(ref, notePath);
        QVERIFY2(!r.ok, qPrintable(target));
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.content.isEmpty());
        QVERIFY(!r.content.contains(QStringLiteral("SECRET")));
        QVERIFY(!r.content.contains(QStringLiteral("LEAK")));
    }

    // 来源文档位于工作区外：自引用与相对解析均拒绝
    EmbedRef localRef;
    QVERIFY(parseEmbed(QStringLiteral("![[#标题]]"), &localRef));
    EmbedResolveResult r = index.resolveEmbed(localRef, secretPath);
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("不在工作区根目录内")));

    EmbedRef relativeRef;
    QVERIFY(parseEmbed(QStringLiteral("![[secret]]"), &relativeRef));
    r = index.resolveEmbed(relativeRef, secretPath);
    QVERIFY(!r.ok);
    QVERIFY(r.content.isEmpty());
    QVERIFY(!r.content.contains(QStringLiteral("SECRET")));

    // 合法目标仍可解析
    const QString okPath = root + QStringLiteral("/ok.md");
    QVERIFY(writeUtf8File(okPath, QStringLiteral("# 正常标题\n正常内容")));
    QVERIFY(index.updateFile(okPath));
    r = resolveText(QStringLiteral("![[ok#正常标题]]"), notePath);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.sourcePath, okPath);
    QCOMPARE(r.content, QStringLiteral("# 正常标题\n正常内容"));
}

void TestWorkspaceIndex::resolveEmbedExpansionAndCycles()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = QDir::cleanPath(temp.path());
    QVERIFY(writeUtf8File(root + QStringLiteral("/a.md"), QStringLiteral("# A\n![[b]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/b.md"), QStringLiteral("# B\n![[c]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/c.md"), QStringLiteral("# C\n叶子内容")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/mid.md"),
                          QStringLiteral("# 中\n前 ![[c#C]] 后")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/x.md"), QStringLiteral("# X\n![[y]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/y.md"), QStringLiteral("# Y\n![[x]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/s.md"), QStringLiteral("# S\n![[s]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/selfsec.md"),
                          QStringLiteral("# 自\n![[#自]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/p.md"), QStringLiteral("# P\n![[q]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/q.md"), QStringLiteral("# Q\n![[r]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/r.md"), QStringLiteral("# R\n![[end]]")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/end.md"), QStringLiteral("# End\n终点")));
    QVERIFY(writeUtf8File(root + QStringLiteral("/bad.md"), QStringLiteral("# Bad\n![[nope]]")));

    WorkspaceIndex index(root);
    const QString aPath = root + QStringLiteral("/a.md");
    const QString pPath = root + QStringLiteral("/p.md");
    const QString xPath = root + QStringLiteral("/x.md");

    const auto parseRef = [](const QString& text) {
        EmbedRef ref;
        const bool ok = WorkspaceIndex::parseEmbedSyntax(text, &ref);
        return qMakePair(ok, ref);
    };

    // 单层解析不递归展开
    const auto qParsed = parseRef(QStringLiteral("![[q]]"));
    QVERIFY(qParsed.first);
    EmbedResolveResult single = index.resolveEmbed(qParsed.second, pPath);
    QVERIFY2(single.ok, qPrintable(single.error));
    QCOMPARE(single.content, QStringLiteral("# Q\n![[r]]"));

    // 递归展开多层嵌入（maxDepth 3 足够 p -> q -> r -> end）
    EmbedResolveResult expanded = index.resolveEmbedExpanded(qParsed.second, pPath, 3);
    QVERIFY2(expanded.ok, qPrintable(expanded.error));
    QCOMPARE(expanded.content, QStringLiteral("# Q\n# R\n# End\n终点"));

    // 深度不足时失败
    EmbedResolveResult tooDeep = index.resolveEmbedExpanded(qParsed.second, pPath, 2);
    QVERIFY(!tooDeep.ok);
    QVERIFY(tooDeep.error.contains(QStringLiteral("最大深度")));
    QVERIFY(tooDeep.content.isEmpty());

    EmbedResolveResult invalidDepth = index.resolveEmbedExpanded(qParsed.second, pPath, 0);
    QVERIFY(!invalidDepth.ok);
    QVERIFY(invalidDepth.error.contains(QStringLiteral("最大嵌入深度")));

    // 默认深度下多层展开成功
    EmbedResolveResult defaultDepth = index.resolveEmbedExpanded(qParsed.second, pPath);
    QVERIFY2(defaultDepth.ok, qPrintable(defaultDepth.error));
    QVERIFY(defaultDepth.content.contains(QStringLiteral("终点")));

    // 两层链
    const auto bParsed = parseRef(QStringLiteral("![[b]]"));
    QVERIFY(bParsed.first);
    EmbedResolveResult bExpanded = index.resolveEmbedExpanded(bParsed.second, aPath);
    QVERIFY2(bExpanded.ok, qPrintable(bExpanded.error));
    QCOMPARE(bExpanded.content, QStringLiteral("# B\n# C\n叶子内容"));

    // 同行嵌套替换保留前后文本
    const auto midParsed = parseRef(QStringLiteral("![[mid#中]]"));
    QVERIFY(midParsed.first);
    EmbedResolveResult midExpanded = index.resolveEmbedExpanded(midParsed.second, aPath);
    QVERIFY2(midExpanded.ok, qPrintable(midExpanded.error));
    QCOMPARE(midExpanded.content, QStringLiteral("# 中\n前 # C\n叶子内容 后"));

    // 循环嵌入 A <-> B
    const auto yParsed = parseRef(QStringLiteral("![[y]]"));
    QVERIFY(yParsed.first);
    EmbedResolveResult cycle = index.resolveEmbedExpanded(yParsed.second, xPath);
    QVERIFY(!cycle.ok);
    QVERIFY(cycle.error.contains(QStringLiteral("循环")));
    QVERIFY(cycle.content.isEmpty());

    // 自嵌入整篇
    const auto sParsed = parseRef(QStringLiteral("![[s]]"));
    QVERIFY(sParsed.first);
    EmbedResolveResult selfCycle = index.resolveEmbedExpanded(sParsed.second,
                                                              root + QStringLiteral("/s.md"));
    QVERIFY(!selfCycle.ok);
    QVERIFY(selfCycle.error.contains(QStringLiteral("循环")));

    // 自嵌入同标题片段
    const auto selfSecParsed = parseRef(QStringLiteral("![[#自]]"));
    QVERIFY(selfSecParsed.first);
    EmbedResolveResult secCycle = index.resolveEmbedExpanded(
        selfSecParsed.second, root + QStringLiteral("/selfsec.md"));
    QVERIFY(!secCycle.ok);
    QVERIFY(secCycle.error.contains(QStringLiteral("循环")));

    // 嵌套目标缺失时传播错误
    const auto badParsed = parseRef(QStringLiteral("![[bad]]"));
    QVERIFY(badParsed.first);
    EmbedResolveResult badExpanded = index.resolveEmbedExpanded(badParsed.second, aPath);
    QVERIFY(!badExpanded.ok);
    QVERIFY(badExpanded.error.contains(QStringLiteral("未找到嵌入目标")));
}

void TestWorkspaceIndex::historyStoreBasicsAndTimeline()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dbPath = temp.filePath(QStringLiteral("history/history.sqlite"));
    const QString doc1 = temp.filePath(QStringLiteral("notes/doc1.md"));
    const QString doc2 = temp.filePath(QStringLiteral("notes/doc2.md"));

    // 默认路径仅检查格式，不实际打开/写入用户目录
    const QString defaultPath = HistoryStore::defaultDatabasePath();
    QVERIFY(defaultPath.isEmpty()
            || defaultPath.endsWith(QStringLiteral("/history/history.sqlite")));

    // 工具函数
    QVERIFY(HistoryStore::normalizeDocumentPath(QString()).isEmpty());
    QVERIFY(HistoryStore::normalizeDocumentPath(QStringLiteral("   ")).isEmpty());
    QCOMPARE(HistoryStore::normalizeDocumentPath(QStringLiteral("/tmp/a/../b.md")),
             QStringLiteral("/tmp/b.md"));
    QCOMPARE(HistoryStore::contentHash(QStringLiteral("abc")),
             QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    HistoryStore store(dbPath);
    QCOMPARE(store.databasePath(), dbPath);
    QCOMPARE(store.maxVersionsPerDocument(), HistoryStore::kDefaultMaxVersionsPerDocument);
    QVERIFY(!store.isOpen());

    // 未打开前操作应失败并给出错误
    QString error = QStringLiteral("旧错误");
    HistoryVersion out;
    QVERIFY(!store.saveVersion(doc1, QStringLiteral("x"), QString(), &out, nullptr, &error));
    QVERIFY(!error.isEmpty());
    error = QStringLiteral("旧错误");
    QVERIFY(store.versions(doc1, 10, &error).isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.versionCount(doc1, &error), -1);
    QVERIFY(!store.readVersion(1, &out, &error));
    QVERIFY(store.documents(&error).isEmpty());

    error = QStringLiteral("旧错误");
    QVERIFY2(store.open(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(store.isOpen());
    error = QStringLiteral("旧错误");
    QVERIFY(store.open(&error)); // 重复 open 幂等
    QVERIFY(error.isEmpty());

    // schema 版本写入 PRAGMA user_version = 1
    int schemaVersion = -1;
    QString rawError;
    QVERIFY2(readSchemaVersion(dbPath, &schemaVersion, &rawError), qPrintable(rawError));
    QCOMPARE(schemaVersion, HistoryStore::kSchemaVersion);

    const QString firstContent = QStringLiteral("第一版内容");
    HistoryVersion v1;
    bool created = false;
    error = QStringLiteral("旧错误");
    QVERIFY2(store.saveVersion(doc1, firstContent, QStringLiteral("  保存  "), &v1, &created,
                               &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(created);
    QVERIFY(v1.id > 0);
    QCOMPARE(v1.documentPath, QDir::cleanPath(doc1));
    QCOMPARE(v1.content, firstContent);
    QCOMPARE(v1.label, QStringLiteral("保存"));
    QCOMPARE(v1.sizeBytes, static_cast<qint64>(firstContent.toUtf8().size()));
    QCOMPARE(v1.contentHash, HistoryStore::contentHash(firstContent));
    QVERIFY(v1.createdAtMs > 0);

    HistoryVersion v2;
    created = false;
    error = QStringLiteral("旧错误");
    QVERIFY2(store.saveVersion(doc1, QStringLiteral("第二版内容"), QStringLiteral("手动快照"),
                               &v2, &created, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(created);
    QVERIFY(v2.id > v1.id);
    QCOMPARE(v2.label, QStringLiteral("手动快照"));

    HistoryVersion other;
    created = false;
    QVERIFY2(store.saveVersion(doc2, QStringLiteral("其他文档"), QString(), &other, &created,
                               &error), qPrintable(error));
    QVERIFY(created);
    QVERIFY(error.isEmpty());

    // 时间线倒序 + limit
    error = QStringLiteral("旧错误");
    QVector<HistoryVersion> timeline = store.versions(doc1, 10, &error);
    QVERIFY(error.isEmpty());
    QCOMPARE(timeline.size(), 2);
    QCOMPARE(timeline.at(0).id, v2.id);
    QCOMPARE(timeline.at(1).id, v1.id);
    QVERIFY(timeline.at(0).content.isEmpty()); // 时间线不加载正文
    QVERIFY(timeline.at(1).content.isEmpty());
    QCOMPARE(timeline.at(1).contentHash, v1.contentHash);
    QCOMPARE(timeline.at(1).sizeBytes, v1.sizeBytes);
    QCOMPARE(timeline.at(1).label, QStringLiteral("保存"));

    const QVector<HistoryVersion> limited = store.versions(doc1, 1);
    QCOMPARE(limited.size(), 1);
    QCOMPARE(limited.at(0).id, v2.id);
    QCOMPARE(store.versions(doc1, 0).size(), 2); // limit <= 0 返回全部
    QCOMPARE(store.versions(doc2).size(), 1);
    QCOMPARE(store.versionCount(doc1), 2);
    QCOMPARE(store.versionCount(doc2), 1);
    QCOMPARE(store.versionCount(temp.filePath(QStringLiteral("none.md"))), 0);

    // 读取单版本与恢复
    HistoryVersion readBack;
    error = QStringLiteral("旧错误");
    QVERIFY2(store.readVersion(v1.id, &readBack, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(readBack.id, v1.id);
    QCOMPARE(readBack.content, firstContent);
    QCOMPARE(readBack.documentPath, QDir::cleanPath(doc1));
    QVERIFY(!store.readVersion(999999, &readBack, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!store.readVersion(0, &readBack, &error));
    QVERIFY(!store.readVersion(v1.id, nullptr, &error));

    QString restored;
    error = QStringLiteral("旧错误");
    QVERIFY(store.restore(v2.id, &restored, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(restored, QStringLiteral("第二版内容"));
    QVERIFY(!store.restore(999999, &restored, &error));
    QVERIFY(!error.isEmpty());

    // 路径规范化：带冗余段的路径命中同一文档
    const QString unnormalized = temp.filePath(QStringLiteral("notes/sub/../doc1.md"));
    QCOMPARE(store.versions(unnormalized).size(), 2);

    // 删除版本
    error = QStringLiteral("旧错误");
    QVERIFY(store.removeVersion(v1.id, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(store.versionCount(doc1), 1);
    QVERIFY(!store.removeVersion(v1.id, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!store.removeVersion(0, &error));

    // 文档列表与清空
    QStringList docs = store.documents(&error);
    QVERIFY(error.isEmpty());
    QCOMPARE(docs.size(), 2);
    QCOMPARE(docs.at(0), QDir::cleanPath(doc1));
    QCOMPARE(docs.at(1), QDir::cleanPath(doc2));
    QCOMPARE(store.clearDocument(doc2), 1);
    QCOMPARE(store.versionCount(doc2), 0);
    QCOMPARE(store.clearDocument(doc2), 0);
    QVERIFY(store.clearDocument(QString(), &error) == -1);
    QVERIFY(!error.isEmpty());

    // 关闭后拒绝操作；重新打开数据仍在
    store.close();
    QVERIFY(!store.isOpen());
    error = QStringLiteral("旧错误");
    QVERIFY(!store.saveVersion(doc1, QStringLiteral("x"), QString(), nullptr, nullptr, &error));
    QVERIFY(!error.isEmpty());
    error = QStringLiteral("旧错误");
    QVERIFY2(store.open(&error), qPrintable(error));
    QVERIFY(store.restore(v2.id, &restored));
    QCOMPARE(restored, QStringLiteral("第二版内容"));

    // 多实例访问同一数据库 + 析构移除连接
    const int connectionsBefore = QSqlDatabase::connectionNames().size();
    {
        HistoryStore second(dbPath);
        QVERIFY(second.open());
        QCOMPARE(second.versionCount(doc1), 1);
        HistoryVersion third;
        bool secondCreated = false;
        QVERIFY(second.saveVersion(doc1, QStringLiteral("第二实例保存"), QString(),
                                   &third, &secondCreated));
        QVERIFY(secondCreated);
        QCOMPARE(store.versionCount(doc1), 2);
    }
    QCOMPARE(QSqlDatabase::connectionNames().size(), connectionsBefore);
    QCOMPARE(store.versionCount(doc1), 2);
}

void TestWorkspaceIndex::historyStoreDedupRetentionAndRollback()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dbPath = temp.filePath(QStringLiteral("history/retention.sqlite"));
    const QString doc = temp.filePath(QStringLiteral("doc.md"));

    HistoryStore store(dbPath, 3);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    HistoryVersion v1;
    bool created = false;
    QVERIFY(store.saveVersion(doc, QStringLiteral("内容 A"), QStringLiteral("一"), &v1, &created));
    QVERIFY(created);

    // 与最近版本内容相同：不新增、不改时间戳/标签，返回已有 id
    HistoryVersion dup;
    created = true;
    error = QStringLiteral("旧错误");
    QVERIFY2(store.saveVersion(doc, QStringLiteral("内容 A"), QStringLiteral("二"),
                               &dup, &created, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(!created);
    QCOMPARE(dup.id, v1.id);
    QCOMPARE(dup.createdAtMs, v1.createdAtMs);
    QCOMPARE(dup.label, QStringLiteral("一"));
    QCOMPARE(store.versionCount(doc), 1);

    // 超过单文档上限 3：清理最旧版本（同毫秒按 id 倒序稳定）
    HistoryVersion v2;
    HistoryVersion v3;
    HistoryVersion v4;
    created = false;
    QVERIFY(store.saveVersion(doc, QStringLiteral("内容 B"), QString(), &v2, &created));
    QVERIFY(created);
    QVERIFY(store.saveVersion(doc, QStringLiteral("内容 C"), QString(), &v3, &created));
    QVERIFY(created);
    QVERIFY(store.saveVersion(doc, QStringLiteral("内容 D"), QString(), &v4, &created));
    QVERIFY(created);
    QCOMPARE(store.versionCount(doc), 3);
    const QVector<HistoryVersion> timeline = store.versions(doc, 10);
    QCOMPARE(timeline.size(), 3);
    QCOMPARE(timeline.at(0).id, v4.id);
    QCOMPARE(timeline.at(1).id, v3.id);
    QCOMPARE(timeline.at(2).id, v2.id);
    HistoryVersion removed;
    QVERIFY(!store.readVersion(v1.id, &removed, &error));
    QVERIFY(error.contains(QStringLiteral("未找到")));

    created = true;
    QVERIFY(store.saveVersion(doc, QStringLiteral("内容 D"), QString(), &dup, &created));
    QVERIFY(!created);
    QCOMPARE(dup.id, v4.id);
    QCOMPARE(store.versionCount(doc), 3);

    // 去重只比较最近版本：改回更早内容会新增版本
    const QString dbPath2 = temp.filePath(QStringLiteral("history/revert.sqlite"));
    HistoryStore revertStore(dbPath2, 10);
    QVERIFY2(revertStore.open(&error), qPrintable(error));
    HistoryVersion r1;
    HistoryVersion r2;
    HistoryVersion r3;
    created = false;
    QVERIFY(revertStore.saveVersion(doc, QStringLiteral("A"), QString(), &r1, &created));
    QVERIFY(created);
    QVERIFY(revertStore.saveVersion(doc, QStringLiteral("B"), QString(), &r2, &created));
    QVERIFY(created);
    QVERIFY(revertStore.saveVersion(doc, QStringLiteral("A"), QString(), &r3, &created));
    QVERIFY(created);
    QVERIFY(r3.id != r1.id);
    QCOMPARE(revertStore.versionCount(doc), 3);

    // 手动 prune：keep 2 / keep 0 / 默认上限 / 非法参数
    HistoryVersion a;
    HistoryVersion b;
    HistoryVersion c;
    QVERIFY(revertStore.saveVersion(doc, QStringLiteral("C"), QString(), &a, &created));
    QVERIFY(revertStore.saveVersion(doc, QStringLiteral("D"), QString(), &b, &created));
    QVERIFY(revertStore.saveVersion(doc, QStringLiteral("E"), QString(), &c, &created));
    QCOMPARE(revertStore.versionCount(doc), 6);
    error = QStringLiteral("旧错误");
    QCOMPARE(revertStore.prune(doc, 2, &error), 4);
    QVERIFY(error.isEmpty());
    QCOMPARE(revertStore.versionCount(doc), 2);
    const QVector<HistoryVersion> afterPrune = revertStore.versions(doc, 10);
    QCOMPARE(afterPrune.at(0).id, c.id);
    QCOMPARE(afterPrune.at(1).id, b.id);
    QCOMPARE(revertStore.prune(doc, 2, &error), 0);
    QCOMPARE(revertStore.prune(doc, -1, &error), 0); // 使用 store 上限 10，未超限
    QCOMPARE(revertStore.prune(doc, 0, &error), 2);
    QCOMPARE(revertStore.versionCount(doc), 0);
    QVERIFY(revertStore.prune(QString(), 2, &error) == -1);
    QVERIFY(!error.isEmpty());
    error = QStringLiteral("旧错误");
    QCOMPARE(revertStore.prune(doc, 2, &error), 0);
    QVERIFY(error.isEmpty());

    // 事务回滚：清理阶段被触发器中止时，新插入的版本一并回滚
    const QString dbPath3 = temp.filePath(QStringLiteral("history/rollback.sqlite"));
    HistoryStore rollbackStore(dbPath3, 2);
    QVERIFY2(rollbackStore.open(&error), qPrintable(error));
    HistoryVersion old1;
    HistoryVersion old2;
    created = false;
    QVERIFY(rollbackStore.saveVersion(doc, QStringLiteral("旧一"), QString(), &old1, &created));
    QVERIFY(rollbackStore.saveVersion(doc, QStringLiteral("旧二"), QString(), &old2, &created));
    QCOMPARE(rollbackStore.versionCount(doc), 2);

    QString triggerError;
    QVERIFY2(execRawSql(dbPath3,
                        QStringLiteral("CREATE TRIGGER fail_delete BEFORE DELETE ON history_versions "
                                       "BEGIN SELECT RAISE(ABORT, 'forced delete failure'); END;"),
                        &triggerError),
             qPrintable(triggerError));
    HistoryVersion failedOut;
    created = true;
    error = QStringLiteral("旧错误");
    QVERIFY(!rollbackStore.saveVersion(doc, QStringLiteral("新三"), QString(),
                                       &failedOut, &created, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!created);
    QCOMPARE(rollbackStore.versionCount(doc), 2);
    const QVector<HistoryVersion> rolledBack = rollbackStore.versions(doc, 10);
    QCOMPARE(rolledBack.size(), 2);
    QCOMPARE(rolledBack.at(0).id, old2.id);
    QCOMPARE(rolledBack.at(1).id, old1.id);
    QVERIFY2(execRawSql(dbPath3, QStringLiteral("DROP TRIGGER fail_delete;"), &triggerError),
             qPrintable(triggerError));
    error = QStringLiteral("旧错误");
    QVERIFY2(rollbackStore.saveVersion(doc, QStringLiteral("新三"), QString(), &failedOut,
                                       &created, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(created);
    QCOMPARE(rollbackStore.versionCount(doc), 2);
    QCOMPARE(rollbackStore.versions(doc, 10).at(0).id, failedOut.id);
}

void TestWorkspaceIndex::historyStoreErrorsMigrationAndInjection()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    // 空路径
    HistoryStore emptyStore{QString()};
    QString error;
    QVERIFY(!emptyStore.open(&error));
    QVERIFY(error.contains(QStringLiteral("路径为空")));
    QVERIFY(!emptyStore.saveVersion(QStringLiteral("/tmp/a.md"), QStringLiteral("x"),
                                    QString(), nullptr, nullptr, &error));
    QVERIFY(!error.isEmpty());

    // 目录作为数据库路径
    HistoryStore dirStore(QDir::cleanPath(temp.path()));
    error.clear();
    QVERIFY(!dirStore.open(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!dirStore.isOpen());

    // 损坏数据库文件不崩溃
    const QString corruptPath = temp.filePath(QStringLiteral("corrupt.sqlite"));
    QVERIFY(writeUtf8File(corruptPath, QString::fromLatin1(QByteArray(2048, 'x'))));
    HistoryStore corruptStore(corruptPath);
    error.clear();
    QVERIFY(!corruptStore.open(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!corruptStore.isOpen());
    QVERIFY(!corruptStore.saveVersion(QStringLiteral("/tmp/a.md"), QStringLiteral("x"),
                                      QString(), nullptr, nullptr, &error));
    QVERIFY(corruptStore.versions(QStringLiteral("/tmp/a.md")).isEmpty());
    QCOMPARE(corruptStore.versionCount(QStringLiteral("/tmp/a.md")), -1);

    // 数据库 user_version 高于当前支持版本时拒绝打开
    const QString futurePath = temp.filePath(QStringLiteral("future.sqlite"));
    {
        HistoryStore seed(futurePath);
        QVERIFY2(seed.open(&error), qPrintable(error));
        QVERIFY(seed.saveVersion(QStringLiteral("/tmp/future.md"), QStringLiteral("v1")));
        seed.close();
    }
    QString rawError;
    QVERIFY2(execRawSql(futurePath, QStringLiteral("PRAGMA user_version = 99"), &rawError),
             qPrintable(rawError));
    HistoryStore futureStore(futurePath);
    error.clear();
    QVERIFY(!futureStore.open(&error));
    QVERIFY(error.contains(QStringLiteral("版本")));
    QVERIFY(error.contains(QStringLiteral("高于当前支持版本")) || error.contains(QStringLiteral("99")));

    // SQL 注入安全：路径/正文/标签含引号与注入片段时作为普通值保存
    const QString dbPath = temp.filePath(QStringLiteral("safe.sqlite"));
    HistoryStore store(dbPath);
    QVERIFY2(store.open(&error), qPrintable(error));
    const QString evilPath = temp.filePath(
        QStringLiteral("evil' OR 1=1; DROP TABLE history_versions; --.md"));
    const QString evilContent = QStringLiteral("'); DELETE FROM history_versions; --\n正文");
    const QString evilLabel = QStringLiteral("' OR '1'='1");
    HistoryVersion saved;
    bool created = false;
    error = QStringLiteral("旧错误");
    QVERIFY2(store.saveVersion(evilPath, evilContent, evilLabel, &saved, &created, &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(created);
    QCOMPARE(saved.documentPath, HistoryStore::normalizeDocumentPath(evilPath));
    QCOMPARE(saved.content, evilContent);
    QCOMPARE(saved.label, evilLabel);
    QString restored;
    QVERIFY2(store.restore(saved.id, &restored, &error), qPrintable(error));
    QCOMPARE(restored, evilContent);
    QCOMPARE(store.versionCount(evilPath), 1);
    QCOMPARE(store.versionCount(QStringLiteral("' OR 1=1 --")), 0);

    // 数据表仍可正常写入/查询
    HistoryVersion normal;
    created = false;
    QVERIFY2(store.saveVersion(QStringLiteral("/tmp/normal.md"), QStringLiteral("正常内容"),
                               QStringLiteral("正常标签"), &normal, &created, &error),
             qPrintable(error));
    QVERIFY(created);
    QCOMPARE(store.versionCount(QStringLiteral("/tmp/normal.md")), 1);
    const QVector<HistoryVersion> evilTimeline = store.versions(evilPath);
    QCOMPARE(evilTimeline.size(), 1);
    QCOMPARE(evilTimeline.at(0).contentHash, HistoryStore::contentHash(evilContent));
    QCOMPARE(evilTimeline.at(0).label, evilLabel);

    // 空正文允许保存
    HistoryVersion emptyVersion;
    created = false;
    QVERIFY(store.saveVersion(QStringLiteral("/tmp/empty.md"), QString(), QString(),
                              &emptyVersion, &created));
    QVERIFY(created);
    QCOMPARE(emptyVersion.sizeBytes, qint64(0));
    QCOMPARE(emptyVersion.contentHash, HistoryStore::contentHash(QString()));
    QCOMPARE(emptyVersion.contentHash.size(), 64);
    QCOMPARE(emptyVersion.content, QString());
}

QTEST_GUILESS_MAIN(TestWorkspaceIndex)
#include "test_workspaceindex.moc"
