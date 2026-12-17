// QingMo - 外部文件变更监听服务单元测试（修改 / 基线刷新 / 删除 / 原子替换 / 清理）
#include "services/filewatchservice.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <cstdio>

using namespace qingmo;

namespace {

/** 写入/截断目标文件；成功返回 true。 */
bool writeFileData(const QString& path, const QByteArray& data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const qint64 written = file.write(data);
    const bool flushed = file.flush();
    file.close();
    return written == data.size() && flushed;
}

/**
 * 原子替换目标文件：写临时文件后用 rename 覆盖目标。
 * Qt 5.15 的 QFile::rename 在目标已存在时会拒绝覆盖（返回 false），
 * 因此先尝试 QFile::rename，失败时退回标准库 std::rename（POSIX 上为原子覆盖）。
 */
bool atomicReplaceFile(const QString& tmpPath, const QString& targetPath)
{
    if (QFile::rename(tmpPath, targetPath)) {
        return true;
    }
#ifdef Q_OS_WIN
    if (!QFile::remove(targetPath)) {
        return false;
    }
    return QFile::rename(tmpPath, targetPath);
#else
    const QByteArray tmp = QFile::encodeName(tmpPath);
    const QByteArray target = QFile::encodeName(targetPath);
    return std::rename(tmp.constData(), target.constData()) == 0;
#endif
}

} // namespace

class TestFileWatch : public QObject
{
    Q_OBJECT

private slots:
    void initialSetFileEmitsNoSignal();
    void externalModificationEmitsOnce();
    void updateBaselineAllowsRetrigger();
    void fileRemovalEmitsOnce();
    void atomicReplaceTriggersAndRewatches();
    void clearStopsMonitoringAndHasExternalChange();
};

void TestFileWatch::initialSetFileEmitsNoSignal()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeFileData(path, QByteArrayLiteral("initial content")));

    ExternalFileWatcher watcher;
    QSignalSpy changed(&watcher, &ExternalFileWatcher::fileChangedExternally);
    QSignalSpy removed(&watcher, &ExternalFileWatcher::fileRemovedExternally);

    watcher.setFile(path);
    QCOMPARE(watcher.filePath(), path);
    QVERIFY(!watcher.hasExternalChange());

    QTest::qWait(500);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(removed.count(), 0);
}

void TestFileWatch::externalModificationEmitsOnce()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeFileData(path, QByteArrayLiteral("v1")));

    ExternalFileWatcher watcher;
    QSignalSpy changed(&watcher, &ExternalFileWatcher::fileChangedExternally);
    QSignalSpy removed(&watcher, &ExternalFileWatcher::fileRemovedExternally);
    watcher.setFile(path);

    // 等待 mtime 跨过毫秒刻度，同时改变文件大小，规避 mtime 分辨率限制
    QTest::qWait(30);
    QVERIFY(writeFileData(path, QByteArrayLiteral("v2 external modification with longer content")));

    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 3000);
    QTest::qWait(400);

    QCOMPARE(changed.count(), 1);
    QCOMPARE(removed.count(), 0);
    QCOMPARE(changed.at(0).at(0).toString(), path);
}

void TestFileWatch::updateBaselineAllowsRetrigger()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeFileData(path, QByteArrayLiteral("baseline content")));

    ExternalFileWatcher watcher;
    QSignalSpy changed(&watcher, &ExternalFileWatcher::fileChangedExternally);
    QSignalSpy removed(&watcher, &ExternalFileWatcher::fileRemovedExternally);
    watcher.setFile(path);
    QTest::qWait(30);

    QVERIFY(writeFileData(path, QByteArrayLiteral("first external change, longer content")));
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 3000);
    QCOMPARE(changed.count(), 1);

    watcher.updateBaseline();
    QVERIFY(!watcher.hasExternalChange());
    QTest::qWait(30);

    QVERIFY(writeFileData(path, QByteArrayLiteral("second external change, even longer content")));
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 2, 3000);
    QTest::qWait(400);

    QCOMPARE(changed.count(), 2);
    QCOMPARE(changed.at(1).at(0).toString(), path);
    QCOMPARE(removed.count(), 0);
}

void TestFileWatch::fileRemovalEmitsOnce()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeFileData(path, QByteArrayLiteral("to be deleted")));

    ExternalFileWatcher watcher;
    QSignalSpy changed(&watcher, &ExternalFileWatcher::fileChangedExternally);
    QSignalSpy removed(&watcher, &ExternalFileWatcher::fileRemovedExternally);
    watcher.setFile(path);

    QVERIFY(QFile::remove(path));

    QTRY_VERIFY_WITH_TIMEOUT(removed.count() >= 1, 3000);
    QTest::qWait(400);

    QCOMPARE(removed.count(), 1);
    QCOMPARE(removed.at(0).at(0).toString(), path);
    QCOMPARE(changed.count(), 0);
}

void TestFileWatch::atomicReplaceTriggersAndRewatches()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeFileData(path, QByteArrayLiteral("atomic v1")));

    ExternalFileWatcher watcher;
    QSignalSpy changed(&watcher, &ExternalFileWatcher::fileChangedExternally);
    QSignalSpy removed(&watcher, &ExternalFileWatcher::fileRemovedExternally);
    watcher.setFile(path);
    QTest::qWait(30);

    // 写临时文件后 rename 覆盖目标，模拟编辑器的原子保存
    const QString tmpPath = dir.filePath(QStringLiteral("note.md.tmp"));
    QVERIFY(writeFileData(tmpPath, QByteArrayLiteral("atomic v2 replacement content longer")));
    QVERIFY(atomicReplaceFile(tmpPath, path));

    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 3000);
    QTest::qWait(400);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.at(0).at(0).toString(), path);
    QCOMPARE(removed.count(), 0);

    // 原子替换后必须重新 addPath，后续直接修改仍能触发
    QTest::qWait(30);
    QVERIFY(writeFileData(path, QByteArrayLiteral("atomic v3 direct modification after replace")));
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 2, 3000);
    QTest::qWait(400);
    QCOMPARE(changed.count(), 2);
    QCOMPARE(changed.at(1).at(0).toString(), path);
    QCOMPARE(removed.count(), 0);
}

void TestFileWatch::clearStopsMonitoringAndHasExternalChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.md"));
    QVERIFY(writeFileData(path, QByteArrayLiteral("base content")));

    ExternalFileWatcher watcher;
    QSignalSpy changed(&watcher, &ExternalFileWatcher::fileChangedExternally);
    QSignalSpy removed(&watcher, &ExternalFileWatcher::fileRemovedExternally);
    watcher.setFile(path);
    QVERIFY(!watcher.hasExternalChange());
    QTest::qWait(30);

    QVERIFY(writeFileData(path, QByteArrayLiteral("changed content larger than base")));
    QVERIFY(watcher.hasExternalChange());

    QTRY_VERIFY_WITH_TIMEOUT(changed.count() >= 1, 3000);
    QVERIFY(watcher.hasExternalChange());
    watcher.updateBaseline();
    QVERIFY(!watcher.hasExternalChange());

    watcher.clear();
    QVERIFY(watcher.filePath().isEmpty());

    QVERIFY(writeFileData(path, QByteArrayLiteral("modified after clear, should be ignored")));
    QTest::qWait(600);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(removed.count(), 0);
}

QTEST_GUILESS_MAIN(TestFileWatch)
#include "test_filewatch.moc"
