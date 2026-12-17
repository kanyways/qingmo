// QingMo - 草稿存储 / 会话存储 / 自然排序单元测试
#include "core/draftstore.h"
#include "core/naturalcompare.h"
#include "core/sessionstore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

using namespace qingmo;

namespace {

bool writeRawFile(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const bool ok = file.write(data) == data.size();
    file.close();
    return ok;
}

QByteArray readRawFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

Draft makeDraft(const QString& id, const QString& text, qint64 savedAtMs)
{
    Draft d;
    d.id = id;
    d.filePath = QStringLiteral("/tmp/示例/") + id + QStringLiteral(".md");
    d.title = QStringLiteral("草稿_") + id;
    d.text = text;
    d.cursorPosition = 3;
    d.savedAtMs = savedAtMs;
    return d;
}

} // namespace

class TestStores : public QObject
{
    Q_OBJECT

private slots:
    void draftSaveListLoadRemove();
    void draftSaveAutoTimestamp();
    void draftCorruptedJsonIgnored();
    void draftIdForPathStable();
    void draftRejectsPathTraversal();
    void draftPruneByCountAndBytes();
    void draftNewUntitledId();

    void sessionRoundTrip();
    void sessionCorruptedReturnsEmpty();
    void sessionActiveIndexClamped();
    void sessionClear();

    void naturalOrderNumbers();
    void naturalOrderCaseInsensitive();
    void naturalOrderLongNumbers();
    void naturalOrderChineseAndEmpty();
    void naturalOrderEquals();
};

void TestStores::draftSaveListLoadRemove()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dirPath = temp.filePath(QStringLiteral("drafts/nested"));
    DraftStore store(dirPath);
    QCOMPARE(store.directory(), dirPath);
    QVERIFY(QDir(dirPath).exists());
    QVERIFY(store.list().isEmpty());

    const Draft a = makeDraft(QStringLiteral("doc_a-1"), QStringLiteral("第一行\n第二行"), 1000);
    const Draft b = makeDraft(QStringLiteral("doc_b-2"), QStringLiteral("另一份草稿"), 2000);
    QString error = QStringLiteral("旧错误");
    QVERIFY2(store.save(a, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(store.save(b));

    const QVector<Draft> list = store.list();
    QCOMPARE(list.size(), 2);
    QCOMPARE(list.at(0).id, QStringLiteral("doc_b-2"));
    QCOMPARE(list.at(1).id, QStringLiteral("doc_a-1"));
    QCOMPARE(list.at(0).text, b.text);
    QCOMPARE(list.at(0).filePath, b.filePath);
    QCOMPARE(list.at(0).title, b.title);
    QCOMPARE(list.at(0).cursorPosition, 3);
    QCOMPARE(list.at(0).savedAtMs, qint64(2000));

    Draft loaded;
    QVERIFY(store.load(QStringLiteral("doc_a-1"), &loaded));
    QCOMPARE(loaded.id, a.id);
    QCOMPARE(loaded.text, a.text);
    QCOMPARE(loaded.filePath, a.filePath);
    QCOMPARE(loaded.title, a.title);
    QCOMPARE(loaded.cursorPosition, 3);
    QCOMPARE(loaded.savedAtMs, qint64(1000));
    QVERIFY(!store.load(QStringLiteral("missing"), &loaded));
    QVERIFY(!store.load(QStringLiteral("../doc_a-1"), &loaded));

    QVERIFY(store.remove(QStringLiteral("doc_a-1")));
    QVERIFY(store.remove(QStringLiteral("doc_a-1")));
    QCOMPARE(store.list().size(), 1);
    QCOMPARE(store.list().at(0).id, QStringLiteral("doc_b-2"));
}

void TestStores::draftSaveAutoTimestamp()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    DraftStore store(temp.filePath(QStringLiteral("drafts")));
    Draft d = makeDraft(QStringLiteral("auto_ts"), QStringLiteral("内容"), 0);
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    QVERIFY(store.save(d));
    const qint64 after = QDateTime::currentMSecsSinceEpoch();

    const QVector<Draft> list = store.list();
    QCOMPARE(list.size(), 1);
    QVERIFY(list.at(0).savedAtMs >= before);
    QVERIFY(list.at(0).savedAtMs <= after);
}

void TestStores::draftCorruptedJsonIgnored()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dir = temp.filePath(QStringLiteral("drafts"));
    DraftStore store(dir);
    QVERIFY(store.save(makeDraft(QStringLiteral("good_1"), QStringLiteral("有效草稿"), 100)));

    QVERIFY(writeRawFile(dir + QStringLiteral("/broken.json"), "{not json"));
    QVERIFY(writeRawFile(dir + QStringLiteral("/empty.json"), QByteArray()));

    QJsonObject oldObj;
    oldObj.insert(QStringLiteral("version"), 2);
    oldObj.insert(QStringLiteral("id"), QStringLiteral("old_1"));
    oldObj.insert(QStringLiteral("text"), QStringLiteral("旧版本草稿"));
    QVERIFY(writeRawFile(dir + QStringLiteral("/old_1.json"), QJsonDocument(oldObj).toJson()));

    QJsonObject wrongType;
    wrongType.insert(QStringLiteral("version"), 1);
    wrongType.insert(QStringLiteral("id"), QStringLiteral("wrong_1"));
    wrongType.insert(QStringLiteral("text"), 123);
    QVERIFY(writeRawFile(dir + QStringLiteral("/wrong_1.json"), QJsonDocument(wrongType).toJson()));

    // 非 .json 文件不应被读取
    QVERIFY(writeRawFile(dir + QStringLiteral("/ignore.txt"), "whatever"));

    const QVector<Draft> list = store.list();
    QCOMPARE(list.size(), 1);
    QCOMPARE(list.at(0).id, QStringLiteral("good_1"));
    QCOMPARE(list.at(0).text, QStringLiteral("有效草稿"));

    Draft out;
    QVERIFY(!store.load(QStringLiteral("broken"), &out));
    QVERIFY(!store.load(QStringLiteral("empty"), &out));
    QVERIFY(!store.load(QStringLiteral("old_1"), &out));
    QVERIFY(!store.load(QStringLiteral("wrong_1"), &out));
}

void TestStores::draftIdForPathStable()
{
    const QString p = QStringLiteral("/home/示例/文档.md");
    const QString id1 = DraftStore::idForPath(p);
    const QString id2 = DraftStore::idForPath(p);
    const QString id3 = DraftStore::idForPath(QStringLiteral("/home/示例/文档2.md"));
    QCOMPARE(id1.size(), 40);
    QCOMPARE(id1, id2);
    QVERIFY(id1 != id3);
    QCOMPARE(id1, QString::fromLatin1(
                      QCryptographicHash::hash(p.toUtf8(), QCryptographicHash::Sha1).toHex()));
    const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]+$"));
    QVERIFY(re.match(id1).hasMatch());
}

void TestStores::draftRejectsPathTraversal()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dir = temp.filePath(QStringLiteral("drafts"));
    DraftStore store(dir);

    const QStringList badIds = {
        QStringLiteral("../escape"),
        QStringLiteral(".."),
        QStringLiteral("."),
        QStringLiteral("a/b"),
        QStringLiteral("a\\b"),
        QStringLiteral(""),
        QStringLiteral("a b"),
        QStringLiteral("a.b"),
        QStringLiteral("中文"),
        QStringLiteral("../x"),
    };
    for (const QString& id : badIds) {
        Draft d = makeDraft(id, QStringLiteral("x"), 1);
        QString error;
        QVERIFY2(!store.save(d, &error), qPrintable(id));
        QVERIFY(!error.isEmpty());
        Draft out;
        QVERIFY(!store.load(id, &out));
        QVERIFY(!store.remove(id));
    }
    QVERIFY(!QFileInfo::exists(temp.filePath(QStringLiteral("escape.json"))));
    QVERIFY(!QFileInfo::exists(temp.filePath(QStringLiteral("x.json"))));
    QCOMPARE(store.list().size(), 0);
}

void TestStores::draftPruneByCountAndBytes()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dir = temp.filePath(QStringLiteral("drafts"));
    DraftStore store(dir);
    QVERIFY(store.save(makeDraft(QStringLiteral("old_1"), QStringLiteral("旧草稿内容"), 100)));
    QVERIFY(store.save(makeDraft(QStringLiteral("mid_2"), QStringLiteral("中间草稿内容"), 200)));
    QVERIFY(store.save(makeDraft(QStringLiteral("new_3"), QStringLiteral("最新草稿内容"), 300)));
    QCOMPARE(store.list().size(), 3);

    // 按数量淘汰最旧
    store.prune(2, 0);
    QVector<Draft> afterCount = store.list();
    QCOMPARE(afterCount.size(), 2);
    QCOMPARE(afterCount.at(0).id, QStringLiteral("new_3"));
    QCOMPARE(afterCount.at(1).id, QStringLiteral("mid_2"));
    QVERIFY(!QFileInfo::exists(dir + QStringLiteral("/old_1.json")));

    // 按字节数淘汰最旧：上限恰好容纳最新两条
    QVERIFY(store.save(makeDraft(QStringLiteral("old_4"), QStringLiteral("更旧的草稿"), 400)));
    QVERIFY(store.save(makeDraft(QStringLiteral("big_5"), QStringLiteral("第五份草稿内容"), 500)));
    QCOMPARE(store.list().size(), 4);
    const qint64 sizeNewest = QFileInfo(dir + QStringLiteral("/big_5.json")).size();
    const qint64 sizeSecond = QFileInfo(dir + QStringLiteral("/old_4.json")).size();
    QVERIFY(sizeNewest > 0);
    QVERIFY(sizeSecond > 0);
    store.prune(100, sizeNewest + sizeSecond);
    const QVector<Draft> afterBytes = store.list();
    QCOMPARE(afterBytes.size(), 2);
    QCOMPARE(afterBytes.at(0).id, QStringLiteral("big_5"));
    QCOMPARE(afterBytes.at(1).id, QStringLiteral("old_4"));

    // 单条草稿超过字节上限时仍保留最新一条
    store.prune(100, 1);
    QCOMPARE(store.list().size(), 1);
    QCOMPARE(store.list().at(0).id, QStringLiteral("big_5"));

    // <=0 表示不限制，不触发额外淘汰
    store.prune(0, 0);
    QCOMPARE(store.list().size(), 1);
}

void TestStores::draftNewUntitledId()
{
    const QString id1 = DraftStore::newUntitledId();
    const QString id2 = DraftStore::newUntitledId();
    QVERIFY(!id1.isEmpty());
    QVERIFY(id1 != id2);
    QVERIFY(!id1.contains(QLatin1Char('{')));
    QVERIFY(!id1.contains(QLatin1Char('}')));
    const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]+$"));
    QVERIFY(re.match(id1).hasMatch());
    QVERIFY(re.match(id2).hasMatch());

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    DraftStore store(temp.filePath(QStringLiteral("drafts")));
    QVERIFY(store.save(makeDraft(id1, QStringLiteral("未命名正文"), 0)));
    Draft loaded;
    QVERIFY(store.load(id1, &loaded));
    QCOMPARE(loaded.id, id1);
    QCOMPARE(loaded.text, QStringLiteral("未命名正文"));
}

void TestStores::sessionRoundTrip()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("state/nested/session.json"));
    QVERIFY(!QFileInfo::exists(path));
    SessionStore store(path);
    QCOMPARE(store.filePath(), path);

    Session s;
    s.activeIndex = 1;
    SessionDocument d1;
    d1.path = QStringLiteral("/home/示例/第一章.md");
    d1.cursorPosition = 12;
    d1.editorScroll = 3;
    d1.previewScroll = 4;
    SessionDocument d2;
    d2.path = QStringLiteral("/home/示例/second doc.md");
    d2.cursorPosition = 0;
    d2.editorScroll = 99;
    d2.previewScroll = 7;
    s.documents << d1 << d2;

    QString error = QStringLiteral("旧错误");
    QVERIFY2(store.save(s, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(path));

    const QJsonObject root = QJsonDocument::fromJson(readRawFile(path)).object();
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(root.value(QStringLiteral("activeIndex")).toInt(), 1);
    QCOMPARE(root.value(QStringLiteral("documents")).toArray().size(), 2);

    const Session loaded = store.load();
    QCOMPARE(loaded.activeIndex, 1);
    QCOMPARE(loaded.documents.size(), 2);
    QCOMPARE(loaded.documents.at(0).path, d1.path);
    QCOMPARE(loaded.documents.at(0).cursorPosition, 12);
    QCOMPARE(loaded.documents.at(0).editorScroll, 3);
    QCOMPARE(loaded.documents.at(0).previewScroll, 4);
    QCOMPARE(loaded.documents.at(1).path, d2.path);
    QCOMPARE(loaded.documents.at(1).cursorPosition, 0);
    QCOMPARE(loaded.documents.at(1).editorScroll, 99);
    QCOMPARE(loaded.documents.at(1).previewScroll, 7);
}

void TestStores::sessionCorruptedReturnsEmpty()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("session.json"));
    SessionStore store(path);

    // 文件不存在
    Session loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QVERIFY(loaded.documents.isEmpty());

    // 非法 JSON
    QVERIFY(writeRawFile(path, "{broken"));
    loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QVERIFY(loaded.documents.isEmpty());

    // 版本不符
    QJsonObject oldObj;
    oldObj.insert(QStringLiteral("version"), 2);
    oldObj.insert(QStringLiteral("activeIndex"), 1);
    QJsonArray array;
    QJsonObject doc;
    doc.insert(QStringLiteral("path"), QStringLiteral("/tmp/a.md"));
    array.append(doc);
    oldObj.insert(QStringLiteral("documents"), array);
    QVERIFY(writeRawFile(path, QJsonDocument(oldObj).toJson()));
    loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QVERIFY(loaded.documents.isEmpty());

    // documents 类型错误
    QJsonObject badDocs;
    badDocs.insert(QStringLiteral("version"), 1);
    badDocs.insert(QStringLiteral("activeIndex"), 0);
    badDocs.insert(QStringLiteral("documents"), QStringLiteral("not-an-array"));
    QVERIFY(writeRawFile(path, QJsonDocument(badDocs).toJson()));
    loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QVERIFY(loaded.documents.isEmpty());

    // 文档元素不是对象
    QJsonObject badEntry;
    badEntry.insert(QStringLiteral("version"), 1);
    badEntry.insert(QStringLiteral("activeIndex"), 0);
    QJsonArray entries;
    entries.append(QStringLiteral("oops"));
    badEntry.insert(QStringLiteral("documents"), entries);
    QVERIFY(writeRawFile(path, QJsonDocument(badEntry).toJson()));
    loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QVERIFY(loaded.documents.isEmpty());
}

void TestStores::sessionActiveIndexClamped()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("session.json"));
    SessionStore store(path);

    Session s;
    s.activeIndex = 5;
    s.documents.append(SessionDocument{QStringLiteral("/tmp/a.md"), 1, 2, 3});
    s.documents.append(SessionDocument{QStringLiteral("/tmp/b.md"), 4, 5, 6});
    QVERIFY(store.save(s));
    Session loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QCOMPARE(loaded.documents.size(), 2);

    s.activeIndex = -3;
    QVERIFY(store.save(s));
    loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QCOMPARE(loaded.documents.size(), 2);

    s.activeIndex = 1;
    s.documents.clear();
    QVERIFY(store.save(s));
    loaded = store.load();
    QCOMPARE(loaded.activeIndex, 0);
    QVERIFY(loaded.documents.isEmpty());
}

void TestStores::sessionClear()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("nested/session.json"));
    SessionStore store(path);
    Session s;
    s.activeIndex = 0;
    s.documents.append(SessionDocument{QStringLiteral("/tmp/a.md"), 0, 0, 0});
    QVERIFY(store.save(s));
    QVERIFY(QFileInfo::exists(path));

    store.clear();
    QVERIFY(!QFileInfo::exists(path));
    const Session loaded = store.load();
    QVERIFY(loaded.documents.isEmpty());
    QCOMPARE(loaded.activeIndex, 0);

    // 幂等：再次 clear 不报错
    store.clear();
    QVERIFY(!QFileInfo::exists(path));
}

void TestStores::naturalOrderNumbers()
{
    QVERIFY(naturalCompare(QStringLiteral("file2.md"), QStringLiteral("file10.md")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("file10.md"), QStringLiteral("file2.md")) > 0);
    QVERIFY(naturalCompare(QStringLiteral("file2.md"), QStringLiteral("file2.md")) == 0);
    QVERIFY(naturalCompare(QStringLiteral("img1"), QStringLiteral("img2")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("img2"), QStringLiteral("img10")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("a2b"), QStringLiteral("a10a")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("v1.9"), QStringLiteral("v1.10")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("x2"), QStringLiteral("x2a")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("007"), QStringLiteral("7")) == 0);
}

void TestStores::naturalOrderCaseInsensitive()
{
    QCOMPARE(naturalCompare(QStringLiteral("a"), QStringLiteral("A")), 0);
    QCOMPARE(naturalCompare(QStringLiteral("ABC"), QStringLiteral("abc")), 0);
    QCOMPARE(naturalCompare(QStringLiteral("aBc"), QStringLiteral("AbC")), 0);
    QVERIFY(naturalCompare(QStringLiteral("File2.md"), QStringLiteral("file10.md")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("file10.md"), QStringLiteral("File2.md")) > 0);
    QVERIFY(naturalCompare(QStringLiteral("A2"), QStringLiteral("a10")) < 0);
    QCOMPARE(naturalCompare(QStringLiteral("A02"), QStringLiteral("a2")), 0);
}

void TestStores::naturalOrderLongNumbers()
{
    // 28 位 vs 29 位数字，均远超 64 位
    const QString big28 = QStringLiteral("9999999999999999999999999999");
    const QString big29 = QStringLiteral("10000000000000000000000000000");
    QVERIFY(big28.size() < big29.size());
    QVERIFY(naturalCompare(QStringLiteral("f") + big28, QStringLiteral("f") + big29) < 0);
    QVERIFY(naturalCompare(QStringLiteral("f") + big29, QStringLiteral("f") + big28) > 0);

    // 超过 uint64 上限且位数相同，逐位比较
    const QString u64max = QStringLiteral("18446744073709551615");
    const QString u64maxPlus1 = QStringLiteral("18446744073709551616");
    QVERIFY(naturalCompare(u64max, u64maxPlus1) < 0);
    QVERIFY(naturalCompare(u64maxPlus1, u64max) > 0);

    // 120 位数字，仅末位相差 1
    const QString hugeA = QStringLiteral("1") + QString(120, QLatin1Char('0'));
    const QString hugeB = QStringLiteral("1") + QString(119, QLatin1Char('0')) + QStringLiteral("1");
    QCOMPARE(hugeA.size(), hugeB.size());
    QVERIFY(naturalCompare(hugeA, hugeB) < 0);
    QVERIFY(naturalCompare(hugeB, hugeA) > 0);

    // 前导零不参与长度比较
    const QString padded = QStringLiteral("n") + QString(100, QLatin1Char('0')) + big28;
    QVERIFY(naturalCompare(padded, QStringLiteral("n") + big29) < 0);
    QCOMPARE(naturalCompare(QStringLiteral("n000") + big28, QStringLiteral("n") + big28), 0);
}

void TestStores::naturalOrderChineseAndEmpty()
{
    QCOMPARE(naturalCompare(QString(), QString()), 0);
    QCOMPARE(naturalCompare(QStringLiteral(""), QStringLiteral("")), 0);
    QVERIFY(naturalCompare(QString(), QStringLiteral("a")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("a"), QString()) > 0);
    QVERIFY(naturalCompare(QStringLiteral("abc"), QStringLiteral("中文")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("中文"), QStringLiteral("abc")) > 0);
    QVERIFY(naturalCompare(QStringLiteral("文档2"), QStringLiteral("文档10")) < 0);
    QCOMPARE(naturalCompare(QStringLiteral("中文A2"), QStringLiteral("中文a2")), 0);
    QVERIFY(naturalCompare(QStringLiteral("a中"), QStringLiteral("a文")) < 0);
    QVERIFY(naturalCompare(QStringLiteral("文件"), QStringLiteral("文档")) < 0);
    // 补充平面字符按 Unicode 码点排序（U+E000 < U+1F600）
    QVERIFY(naturalCompare(QString(QChar(0xE000)), QStringLiteral("\U0001F600")) < 0);
}

void TestStores::naturalOrderEquals()
{
    QCOMPARE(naturalCompare(QStringLiteral("file2.md"), QStringLiteral("file2.md")), 0);
    QCOMPARE(naturalCompare(QStringLiteral("a1b02"), QStringLiteral("a1b2")), 0);
    QCOMPARE(naturalCompare(QString(), QString()), 0);
    QVERIFY(naturalCompare(QStringLiteral("a10"), QStringLiteral("a2")) > 0);
    QVERIFY(naturalCompare(QStringLiteral("file2x"), QStringLiteral("file2.md")) > 0);
    QVERIFY(naturalCompare(QStringLiteral("file2.md"), QStringLiteral("file2x")) < 0);
}

QTEST_GUILESS_MAIN(TestStores)
#include "test_stores.moc"
