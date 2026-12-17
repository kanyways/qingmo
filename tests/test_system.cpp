// QingMo - 单实例转发与系统集成配置单元测试
#include "services/singleinstance.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStringList>
#include <QThread>
#include <QTemporaryDir>
#include <QUuid>
#include <QXmlStreamReader>
#include <QtTest>

#include <atomic>
#include <functional>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

using namespace qingmo;

namespace {

/** 生成每次测试唯一的隔离键（ASCII，长度在 socket 名上限内）。 */
QString uniqueKey(const QString& tag)
{
    // 短键：macOS sockaddr_un 路径上限约 104 字节，tempPath 较长时 32 位 hex 全量会超出。
    // 10 位随机 hex（40 bit）足以在一次测试进程内唯一，同时保持 ASCII 且长度受控。
    const QString random = QUuid::createUuid().toString(QUuid::Id128).left(10);
    return QStringLiteral("qingmo-test-%1-%2").arg(tag, random);
}

/** 在后台线程执行客户端转发，同时在主线程泵事件循环让同进程服务端读取命名管道。
 *  Windows 的 QLocalServer 管道缓冲区为 0，客户端写阻塞需服务端事件循环同时运行。 */
bool runWithEventPump(const std::function<bool()>& action, int timeoutMs = 5000)
{
    std::atomic<bool> done{false};
    std::atomic<bool> result{false};
    QThread* worker = QThread::create([&]() {
        result.store(action(), std::memory_order_release);
        done.store(true, std::memory_order_release);
    });
    worker->start();
    QElapsedTimer timer;
    timer.start();
    while (!done.load(std::memory_order_acquire) && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTest::qWait(5);
    }
    worker->wait();
    delete worker;
    return done.load(std::memory_order_acquire) && result.load(std::memory_order_acquire);
}

/** 泵事件循环直到条件满足或超时。 */
bool pumpEventsUntil(const std::function<bool()>& condition, int timeoutMs = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTest::qWait(5);
    }
    return condition();
}

/** 读取源码目录中的文件；失败返回空串。 */
QString readSourceFile(const QString& relative)
{
    QFile file(QStringLiteral(QINGMO_SOURCE_DIR "/") + relative);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

/** 写原始文件内容（测试构造陈旧 socket 文件）。 */
bool writeRawFile(const QString& path, const QByteArray& data)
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

/** 检查 XML 是否良构（不解析外部 DTD）。 */
bool isWellFormedXml(const QString& content, QString* error = nullptr)
{
    QXmlStreamReader reader(content);
    while (!reader.atEnd()) {
        reader.readNext();
    }
    if (reader.hasError()) {
        if (error) {
            *error = reader.errorString();
        }
        return false;
    }
    return true;
}

/** 解析桌面文件 [Desktop Entry] 段的简单 Key=Value。 */
QHash<QString, QString> parseDesktopEntry(const QString& content)
{
    QHash<QString, QString> values;
    bool inEntry = false;
    const QStringList lines = content.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QLatin1Char('['))) {
            inEntry = (trimmed == QLatin1String("[Desktop Entry]"));
            continue;
        }
        if (!inEntry || trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int eq = trimmed.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        values.insert(trimmed.left(eq).trimmed(), trimmed.mid(eq + 1).trimmed());
    }
    return values;
}

/** 取 plist 中某个 <key> 后紧跟的 <string> 值（模板解析用）。 */
QString plistStringValue(const QString& xml, const QString& key)
{
    const QString keyTag = QStringLiteral("<key>%1</key>").arg(key);
    const int idx = xml.indexOf(keyTag);
    if (idx < 0) {
        return QString();
    }
    const int stringStart = xml.indexOf(QLatin1String("<string>"), idx + keyTag.size());
    if (stringStart < 0) {
        return QString();
    }
    const int valueStart = stringStart + int(qstrlen("<string>"));
    const int valueEnd = xml.indexOf(QLatin1String("</string>"), valueStart);
    if (valueEnd < 0) {
        return QString();
    }
    return xml.mid(valueStart, valueEnd - valueStart);
}

/** 取 plist 中某个 <key> 后紧跟 <array> 的内部文本。 */
QString plistArrayBody(const QString& xml, const QString& key)
{
    const QRegularExpression re(
        QStringLiteral("<key>%1</key>\\s*<array>(.*?)</array>")
            .arg(QRegularExpression::escape(key)),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = re.match(xml);
    return match.hasMatch() ? match.captured(1) : QString();
}

/** 作用域内临时设置/恢复环境变量。 */
struct ScopedEnv {
    QByteArray name;
    QByteArray oldValue;
    bool hadValue = false;

    ScopedEnv(const QByteArray& n, const QByteArray& value)
        : name(n)
        , oldValue(qgetenv(n.constData()))
        , hadValue(qEnvironmentVariableIsSet(n.constData()))
    {
        qputenv(name.constData(), value);
    }

    ~ScopedEnv()
    {
        if (hadValue) {
            qputenv(name.constData(), oldValue);
        } else {
            qunsetenv(name.constData());
        }
    }
};

/** 作用域内切换工作目录并在析构时恢复。 */
struct ScopedCurrentDir {
    QString oldDir;

    explicit ScopedCurrentDir(const QString& dir)
        : oldDir(QDir::currentPath())
    {
        QDir::setCurrent(dir);
    }

    ~ScopedCurrentDir()
    {
        QDir::setCurrent(oldDir);
    }
};

} // namespace

class TestSystem : public QObject
{
    Q_OBJECT

private slots:
    void protocolEncodeDecode();
    void protocolRejectsInvalidAndOversized();
    void normalizePaths();
    void socketNameSanitization();
    void forwardToPrimary();
    void emptyMessageActivates();
    void multiLineChunkedAndMalformedForwarding();
    void staleSocketRecovery();
    void livePrimaryBlocksSecondServer();
    void keyIsolationAndEnvOverride();
    void oversizedMessageDropsConnection();
    void linuxDesktopAndMimePackaging();
    void macosAndWindowsPackaging();
};

void TestSystem::protocolEncodeDecode()
{
    const QStringList input = {
        QStringLiteral("/tmp/中文 空格.md"),
        QStringLiteral("/tmp/line\nbreak.md"),
        QStringLiteral("/tmp/quote\"back\\slash.md"),
    };
    const QByteArray encoded = SingleInstance::encodeMessage(input);
    QVERIFY(encoded.endsWith('\n'));
    // 路径中的换行必须被 JSON 转义，整条消息只含结尾一个换行符
    QCOMPARE(encoded.count('\n'), 1);

    QStringList decoded;
    QVERIFY(SingleInstance::decodeMessage(encoded, &decoded));
    QCOMPARE(decoded, input);

    // 允许 CRLF 结尾
    QStringList decodedCrlf;
    QVERIFY(SingleInstance::decodeMessage(encoded + "\r", &decodedCrlf));
    QCOMPARE(decodedCrlf, input);

    // 空文件列表（仅激活窗口）
    const QByteArray emptyEncoded = SingleInstance::encodeMessage(QStringList());
    QVERIFY(emptyEncoded.endsWith('\n'));
    QStringList emptyDecoded;
    emptyDecoded.append(QStringLiteral("sentinel"));
    QVERIFY(SingleInstance::decodeMessage(emptyEncoded, &emptyDecoded));
    QVERIFY(emptyDecoded.isEmpty());

    // 解码允许不传输出指针
    QVERIFY(SingleInstance::decodeMessage(encoded, nullptr));

    // 忽略额外字段，保持向后兼容
    const QByteArray extra = R"({"files":["/tmp/a.md"],"version":1})";
    QStringList extraDecoded;
    QVERIFY(SingleInstance::decodeMessage(extra, &extraDecoded));
    QCOMPARE(extraDecoded, QStringList{QStringLiteral("/tmp/a.md")});
}

void TestSystem::protocolRejectsInvalidAndOversized()
{
    QStringList out;
    QVERIFY(!SingleInstance::decodeMessage(QByteArray(), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("   \r\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("not json\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("[]\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("{}\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("{\"files\":\"x\"}\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("{\"files\":[1]}\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("{\"files\":[\"\"]}\n"), &out));
    QVERIFY(!SingleInstance::decodeMessage(QByteArrayLiteral("{\"files\":[\"a\\u0000b\"]}\n"), &out));

    // 超过单条消息字节上限
    const QByteArray oversizedLine = QByteArray(SingleInstance::kMaxMessageBytes + 1, 'x');
    QVERIFY(!SingleInstance::decodeMessage(oversizedLine, &out));

    // 文件数量超限
    QStringList tooMany;
    for (int i = 0; i <= SingleInstance::kMaxFilesPerMessage; ++i) {
        tooMany.append(QStringLiteral("/tmp/f%1.md").arg(i));
    }
    const QByteArray tooManyEncoded = SingleInstance::encodeMessage(tooMany);
    QVERIFY(!SingleInstance::decodeMessage(tooManyEncoded, &out));

    // 单个路径超长
    const QString longPath(SingleInstance::kMaxPathBytes + 1, QLatin1Char('a'));
    const QByteArray longEncoded = SingleInstance::encodeMessage(QStringList{longPath});
    QVERIFY(!SingleInstance::decodeMessage(longEncoded, &out));

    // 边界内应成功
    const QString maxPath(SingleInstance::kMaxPathBytes, QLatin1Char('a'));
    const QByteArray maxEncoded = SingleInstance::encodeMessage(QStringList{maxPath});
    QVERIFY(maxEncoded.size() <= SingleInstance::kMaxMessageBytes);
    QVERIFY(SingleInstance::decodeMessage(maxEncoded, &out));
    QCOMPARE(out, QStringList{maxPath});
}

void TestSystem::normalizePaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("sub"))));
    ScopedCurrentDir cwd(dir.path());
    QCOMPARE(QDir::currentPath(), QDir::cleanPath(dir.path()));

    const QString expected = QDir::cleanPath(QFileInfo(QStringLiteral("sub/./note.md")).absoluteFilePath());
    QVERIFY(QFileInfo(expected).isAbsolute());
    const QString overlong(SingleInstance::kMaxPathBytes + 64, QLatin1Char('b'));
    const QStringList input = {
        QStringLiteral("sub/./note.md"),
        expected,
        QString(),
        QStringLiteral("sub/../sub/note.md"),
        QStringLiteral("sub/note.md"),
        overlong,
    };
    const QStringList normalized = SingleInstance::normalizePaths(input);
    QCOMPARE(normalized.size(), 1);
    QCOMPARE(normalized.first(), expected);

    // 不同文件保持原顺序（不排序）
    const QStringList multi = SingleInstance::normalizePaths({
        QStringLiteral("sub/b.md"), QStringLiteral("sub/a.md")});
    QCOMPARE(multi.size(), 2);
    QVERIFY(multi.at(0).endsWith(QStringLiteral("sub/b.md")));
    QVERIFY(multi.at(1).endsWith(QStringLiteral("sub/a.md")));
    QVERIFY(QFileInfo(multi.at(0)).isAbsolute());
    QVERIFY(SingleInstance::normalizePaths({}).isEmpty());
}

void TestSystem::socketNameSanitization()
{
    QCOMPARE(SingleInstance::socketNameForKey(QStringLiteral("bad/name\\x y")),
             QStringLiteral("bad_name_x_y"));
    QCOMPARE(SingleInstance::socketNameForKey(QStringLiteral("../escape")),
             QStringLiteral(".._escape"));
    const QString longKey(200, QLatin1Char('k'));
    const QString truncated = SingleInstance::socketNameForKey(longKey);
    QCOMPARE(truncated.size(), SingleInstance::kMaxSocketNameLength);
    QCOMPARE(truncated, QString(SingleInstance::kMaxSocketNameLength, QLatin1Char('k')));

    const QString name = SingleInstance::socketNameForKey(QStringLiteral("qingmo-single-test"));
    QCOMPARE(name, QStringLiteral("qingmo-single-test"));
    SingleInstance instance(QStringLiteral("qingmo-single-test"));
    QCOMPARE(instance.socketName(), name);
}

void TestSystem::forwardToPrimary()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileA = dir.filePath(QStringLiteral("a.md"));
    const QString fileB = dir.filePath(QStringLiteral("b.md"));
    QVERIFY(writeRawFile(fileA, QByteArrayLiteral("# A\n")));
    QVERIFY(writeRawFile(fileB, QByteArrayLiteral("# B\n")));

    const QString key = uniqueKey(QStringLiteral("forward"));
    SingleInstance server(key);
    QSignalSpy spy(&server, &SingleInstance::filesReceived);
    QVERIFY(server.startServer());
    QVERIFY(server.isListening());

    QVERIFY(runWithEventPump([&]() {
        SingleInstance client(key);
        return client.notifyPrimary({fileA, fileB});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 3000);
    QCOMPARE(spy.count(), 1);
    const QStringList received = spy.at(0).at(0).toStringList();
    QCOMPARE(received, SingleInstance::normalizePaths({fileA, fileB}));
}

void TestSystem::emptyMessageActivates()
{
    const QString key = uniqueKey(QStringLiteral("empty"));
    SingleInstance server(key);
    QSignalSpy spy(&server, &SingleInstance::filesReceived);
    QVERIFY(server.startServer());

    QVERIFY(runWithEventPump([&]() {
        SingleInstance client(key);
        return client.notifyPrimary({});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 3000);
    QCOMPARE(spy.count(), 1);
    QVERIFY(spy.at(0).at(0).toStringList().isEmpty());
}

void TestSystem::multiLineChunkedAndMalformedForwarding()
{
    const QString key = uniqueKey(QStringLiteral("multi"));
    SingleInstance server(key);
    QSignalSpy spy(&server, &SingleInstance::filesReceived);
    QVERIFY(server.startServer());

    // 同一连接发送多行（含一行非法 JSON，应被忽略）
    QLocalSocket raw;
    raw.connectToServer(server.socketName());
    QVERIFY(raw.waitForConnected(1000));
    raw.write(QByteArrayLiteral("garbage-not-json\n"));
    raw.write(SingleInstance::encodeMessage({QStringLiteral("/tmp/one.md")}));
    raw.write(SingleInstance::encodeMessage(
        {QStringLiteral("/tmp/two.md"), QStringLiteral("/tmp/three.md")}));
    raw.flush();
    QVERIFY2(pumpEventsUntil([&]() { return raw.bytesToWrite() == 0; }, 3000),
             "等待本地套接字写缓冲清空超时");
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 2, 3000);
    QTest::qWait(100);
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(0).at(0).toStringList(), QStringList{QStringLiteral("/tmp/one.md")});
    QCOMPARE(spy.at(1).at(0).toStringList(),
             (QStringList{QStringLiteral("/tmp/two.md"), QStringLiteral("/tmp/three.md")}));
    raw.disconnectFromServer();

    // 文件数超过单条上限时客户端分块发送（256 + 44 = 300）
    QStringList manyFiles;
    for (int i = 0; i < 300; ++i) {
        manyFiles.append(QStringLiteral("/tmp/qingmo-chunk-%1.md").arg(i));
    }
    QVERIFY(runWithEventPump([&]() {
        SingleInstance client(key);
        return client.notifyPrimary(manyFiles);
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 4, 3000);
    QCOMPARE(spy.count(), 4);
    QStringList combined;
    for (int i = 2; i < 4; ++i) {
        combined.append(spy.at(i).at(0).toStringList());
    }
    QCOMPARE(combined, SingleInstance::normalizePaths(manyFiles));
}

void TestSystem::staleSocketRecovery()
{
#ifdef Q_OS_UNIX
    const QString key = uniqueKey(QStringLiteral("stale"));
    const QString name = SingleInstance::socketNameForKey(key);
    const QString stalePath = QDir(QDir::tempPath()).filePath(name);
    QFile::remove(stalePath);
    QLocalServer::removeServer(name);
    QVERIFY2(writeRawFile(stalePath, QByteArrayLiteral("stale socket placeholder")),
             qPrintable(stalePath));
    QVERIFY(QFileInfo(stalePath).isFile());

    SingleInstance server(key);
    QSignalSpy spy(&server, &SingleInstance::filesReceived);
    QString error;
    QVERIFY2(server.startServer(&error), qPrintable(error));
    QVERIFY(server.isListening());
    // 陈旧普通文件已被清理并替换为真实 Unix 套接字
    struct stat socketStat {};
    QCOMPARE(::stat(QFile::encodeName(stalePath).constData(), &socketStat), 0);
    QVERIFY(S_ISSOCK(socketStat.st_mode));

    QVERIFY(runWithEventPump([&]() {
        SingleInstance client(key);
        return client.notifyPrimary({QStringLiteral("/tmp/stale-recovered.md")});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 3000);
    QCOMPARE(spy.at(0).at(0).toStringList(),
             QStringList{QStringLiteral("/tmp/stale-recovered.md")});
#else
    QSKIP("Windows 命名管道不存在残留套接字文件，跳过陈旧 socket 测试");
#endif
}

void TestSystem::livePrimaryBlocksSecondServer()
{
    const QString key = uniqueKey(QStringLiteral("live"));
    SingleInstance primary(key);
    QVERIFY(primary.startServer());
    QVERIFY(primary.isListening());
    // 同一对象重复 startServer 幂等
    QVERIFY(primary.startServer());
    QVERIFY(primary.isListening());

    SingleInstance second(key);
    QString error;
    QVERIFY(!second.startServer(&error));
    QVERIFY(!second.isListening());
    QVERIFY(!error.isEmpty());
}

void TestSystem::keyIsolationAndEnvOverride()
{
    const QString keyA = uniqueKey(QStringLiteral("isoA"));
    const QString keyB = uniqueKey(QStringLiteral("isoB"));
    SingleInstance serverA(keyA);
    SingleInstance serverB(keyB);
    QSignalSpy spyA(&serverA, &SingleInstance::filesReceived);
    QSignalSpy spyB(&serverB, &SingleInstance::filesReceived);
    QVERIFY(serverA.startServer());
    QVERIFY(serverB.startServer());

    QVERIFY(runWithEventPump([&]() {
        SingleInstance clientA(keyA);
        return clientA.notifyPrimary({QStringLiteral("/tmp/only-a.md")});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spyA.count() >= 1, 3000);
    QTest::qWait(100);
    QCOMPARE(spyA.count(), 1);
    QCOMPARE(spyB.count(), 0);

    QVERIFY(runWithEventPump([&]() {
        SingleInstance clientB(keyB);
        return clientB.notifyPrimary({QStringLiteral("/tmp/only-b.md")});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spyB.count() >= 1, 3000);
    QTest::qWait(100);
    QCOMPARE(spyB.count(), 1);
    QCOMPARE(spyA.at(0).at(0).toStringList(),
             SingleInstance::normalizePaths({QStringLiteral("/tmp/only-a.md")}));

    // 环境变量覆盖默认隔离键
    const QString envKey = uniqueKey(QStringLiteral("env"));
    ScopedEnv env("QINGMO_SINGLE_INSTANCE_KEY", envKey.toUtf8());
    QCOMPARE(SingleInstance::defaultSocketKey(), envKey);
    QCOMPARE(SingleInstance::socketNameForKey(QString()), SingleInstance::socketNameForKey(envKey));

    SingleInstance envPrimary;
    QCOMPARE(envPrimary.socketName(), SingleInstance::socketNameForKey(envKey));
    QSignalSpy envSpy(&envPrimary, &SingleInstance::filesReceived);
    QVERIFY(envPrimary.startServer());
    SingleInstance envClient;
    QVERIFY(runWithEventPump([&]() {
        SingleInstance client(envKey);
        return client.notifyPrimary({QStringLiteral("/tmp/env-forward.md")});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(envSpy.count() >= 1, 3000);
    QCOMPARE(envSpy.at(0).at(0).toStringList(),
             SingleInstance::normalizePaths({QStringLiteral("/tmp/env-forward.md")}));

    // 显式 key 优先于环境变量
    SingleInstance explicitClient(keyA);
    QCOMPARE(explicitClient.socketName(), SingleInstance::socketNameForKey(keyA));
}

void TestSystem::oversizedMessageDropsConnection()
{
    const QString key = uniqueKey(QStringLiteral("oversize"));
    SingleInstance server(key);
    QSignalSpy spy(&server, &SingleInstance::filesReceived);
    QVERIFY(server.startServer());

    QLocalSocket raw;
    raw.connectToServer(server.socketName());
    QVERIFY(raw.waitForConnected(1000));
    const QByteArray huge(SingleInstance::kMaxMessageBytes + 4096, 'x');
    raw.write(huge);
    raw.flush();
    // 服务端缓冲超过上限应主动断开，且不产生任何信号
    QTRY_VERIFY_WITH_TIMEOUT(raw.state() == QLocalSocket::UnconnectedState, 3000);
    QTest::qWait(100);
    QCOMPARE(spy.count(), 0);
    raw.abort();

    // 断开恶意连接后服务仍可正常转发
    QVERIFY(runWithEventPump([&]() {
        SingleInstance client(key);
        return client.notifyPrimary({QStringLiteral("/tmp/after-overflow.md")});
    }));
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 3000);
    QCOMPARE(spy.at(0).at(0).toStringList(),
             SingleInstance::normalizePaths({QStringLiteral("/tmp/after-overflow.md")}));
}

void TestSystem::linuxDesktopAndMimePackaging()
{
    // desktop 文件字段
    const QString desktop = readSourceFile(QStringLiteral("packaging/com.qingmo.editor.desktop"));
    QVERIFY(!desktop.isEmpty());
    const QHash<QString, QString> entries = parseDesktopEntry(desktop);
    QCOMPARE(entries.value(QStringLiteral("Type")), QStringLiteral("Application"));
    QCOMPARE(entries.value(QStringLiteral("Icon")), QStringLiteral("com.qingmo.editor"));
    QCOMPARE(entries.value(QStringLiteral("StartupWMClass")), QStringLiteral("QingMo"));
    QVERIFY(entries.value(QStringLiteral("Exec")).contains(QStringLiteral("%F")));
    const QStringList mimeTypes =
        entries.value(QStringLiteral("MimeType")).split(QLatin1Char(';'), Qt::SkipEmptyParts);
    QVERIFY(mimeTypes.contains(QStringLiteral("text/markdown")));
    QVERIFY(mimeTypes.contains(QStringLiteral("text/x-markdown")));
    QVERIFY(mimeTypes.contains(QStringLiteral("application/x-markdown")));
    QVERIFY(entries.value(QStringLiteral("Categories")).split(QLatin1Char(';')).contains(
        QStringLiteral("TextEditor")));

    // shared-mime-info XML
    const QString mimeXml = readSourceFile(QStringLiteral("packaging/com.qingmo.editor.mime.xml"));
    QVERIFY(!mimeXml.isEmpty());
    QString xmlError;
    QVERIFY2(isWellFormedXml(mimeXml, &xmlError), qPrintable(xmlError));
    QXmlStreamReader reader(mimeXml);
    bool sawMarkdownType = false;
    bool sawSubclass = false;
    QStringList globs;
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement()) {
            continue;
        }
        if (reader.name() == QLatin1String("mime-type")) {
            sawMarkdownType = sawMarkdownType
                              || reader.attributes().value(QStringLiteral("type"))
                                     == QLatin1String("text/markdown");
        } else if (reader.name() == QLatin1String("sub-class-of")) {
            sawSubclass = sawSubclass
                          || reader.attributes().value(QStringLiteral("type"))
                                 == QLatin1String("text/plain");
        } else if (reader.name() == QLatin1String("glob")) {
            globs.append(reader.attributes().value(QStringLiteral("pattern")).toString());
        }
    }
    QVERIFY(!reader.hasError());
    QVERIFY(sawMarkdownType);
    QVERIFY(sawSubclass);
    for (const QString& pattern : {QStringLiteral("*.md"), QStringLiteral("*.markdown"),
                                   QStringLiteral("*.mdown"), QStringLiteral("*.mkd")}) {
        QVERIFY2(globs.contains(pattern), qPrintable(pattern));
    }

    // desktop 蓝本默认使用标准 /usr/bin/qingmo，不再包含 deepin /opt/apps 布局
    QVERIFY(!desktop.contains(QStringLiteral("/opt/apps")));
    QCOMPARE(entries.value(QStringLiteral("Exec")), QStringLiteral("/usr/bin/qingmo %F"));

    // deb 脚本使用标准 /usr 布局安装（/usr/bin/qingmo -> /usr/lib/qingmo/qingmo，MIME/图标/文档到 /usr/share）
    const QString makeDeb = readSourceFile(QStringLiteral("packaging/make_deb.sh"));
    QVERIFY(makeDeb.contains(QStringLiteral("$APPID.mime.xml")));
    QVERIFY(makeDeb.contains(QStringLiteral("/usr/share/mime/packages")));
    QVERIFY(makeDeb.contains(QStringLiteral("/usr/lib/qingmo")));
    QVERIFY(makeDeb.contains(QStringLiteral("$STAGE/usr/bin/qingmo")));
    QVERIFY(makeDeb.contains(QStringLiteral("Exec=/usr/bin/qingmo %F")));
    QVERIFY(makeDeb.contains(QStringLiteral("/usr/share/applications")));
    QVERIFY(makeDeb.contains(QStringLiteral("/usr/share/doc/$APPID")));
    QVERIFY(!makeDeb.contains(QStringLiteral("/opt/apps")));
    QVERIFY(makeDeb.contains(QStringLiteral("update-mime-database")));
    QVERIFY(makeDeb.contains(QStringLiteral("xdg-mime default")));
    QVERIFY(makeDeb.contains(QStringLiteral("mimeapps.list")));
    QVERIFY(makeDeb.contains(QStringLiteral("PKEXEC_UID")));
    QVERIFY(makeDeb.contains(QStringLiteral("[Default Applications]")));

    // 便携包脚本收集 Qt5Network、复制 share 资源与 install-desktop.sh
    const QString bundle = readSourceFile(QStringLiteral("packaging/bundle_linux.sh"));
    QVERIFY(bundle.contains(QStringLiteral("libQt5Network")));
    QVERIFY(bundle.contains(QStringLiteral("install-desktop.sh")));
    QVERIFY(bundle.contains(QStringLiteral("$APPID.mime.xml")));

    const QString installScript = readSourceFile(QStringLiteral("packaging/install-desktop.sh"));
    QVERIFY(!installScript.isEmpty());
    QVERIFY(installScript.contains(QStringLiteral("update-mime-database")));
    QVERIFY(installScript.contains(QStringLiteral("xdg-mime")));
    QVERIFY(installScript.contains(QStringLiteral("--uninstall")));

    // Docker 构建流程运行新的 system 测试
    const QString dockerfile = readSourceFile(QStringLiteral("packaging/Dockerfile"));
    QVERIFY(dockerfile.contains(QStringLiteral("test_system")));
}

void TestSystem::macosAndWindowsPackaging()
{
    const QString cmake = readSourceFile(QStringLiteral("CMakeLists.txt"));
    QVERIFY(cmake.contains(QStringLiteral("Qt5::Network")));
    QVERIFY(cmake.contains(QStringLiteral("packaging/Info.plist.in")));
    QVERIFY(cmake.contains(QStringLiteral("MACOSX_BUNDLE_INFO_PLIST")));
    QVERIFY(cmake.contains(QStringLiteral("set(QINGMO_VERSION \"${PROJECT_VERSION}\")")));
    QVERIFY(cmake.contains(QStringLiteral("set(QINGMO_MACOS_MIN_VERSION")));
    QVERIFY(cmake.contains(QStringLiteral("set(QINGMO_BUNDLE_ID \"com.qingmo.editor\")")));
    QVERIFY(cmake.contains(QStringLiteral("tests/test_system.cpp")));

    // macOS Info.plist 模板：文档类型、扩展名、角色、UTI
    const QString plist = readSourceFile(QStringLiteral("packaging/Info.plist.in"));
    QVERIFY(!plist.isEmpty());
    QString xmlError;
    QVERIFY2(isWellFormedXml(plist, &xmlError), qPrintable(xmlError));
    QVERIFY(plist.contains(QStringLiteral("<key>CFBundleDocumentTypes</key>")));
    QVERIFY(plist.contains(QStringLiteral("<key>UTExportedTypeDeclarations</key>")));
    QCOMPARE(plistStringValue(plist, QStringLiteral("CFBundleTypeRole")), QStringLiteral("Editor"));
    const QString handlerRank = plistStringValue(plist, QStringLiteral("LSHandlerRank"));
    QVERIFY(handlerRank == QLatin1String("Alternate") || handlerRank == QLatin1String("Owner"));
    QCOMPARE(plistStringValue(plist, QStringLiteral("CFBundleIdentifier")),
             QStringLiteral("@QINGMO_BUNDLE_ID@"));
    QVERIFY(plist.contains(QStringLiteral("@QINGMO_VERSION@")));
    const QString extensions = plistArrayBody(plist, QStringLiteral("CFBundleTypeExtensions"));
    for (const QString& ext : {QStringLiteral("md"), QStringLiteral("markdown"),
                               QStringLiteral("mdown"), QStringLiteral("mkd")}) {
        QVERIFY2(extensions.contains(QStringLiteral("<string>%1</string>").arg(ext)),
                 qPrintable(ext));
    }
    const QString itemTypes = plistArrayBody(plist, QStringLiteral("LSItemContentTypes"));
    QVERIFY(itemTypes.contains(QStringLiteral("<string>net.daringfireball.markdown</string>")));
    QVERIFY(itemTypes.contains(QStringLiteral("<string>com.qingmo.editor.markdown</string>")));

    // Quick Look 生成器 plist / 源码（未在 macOS 实机验证）
    const QString qlPlist =
        readSourceFile(QStringLiteral("packaging/macos/QuickLook/Info.plist.in"));
    QVERIFY(!qlPlist.isEmpty());
    QVERIFY2(isWellFormedXml(qlPlist, &xmlError), qPrintable(xmlError));
    QCOMPARE(plistStringValue(qlPlist, QStringLiteral("CFBundleIdentifier")),
             QStringLiteral("com.qingmo.editor.quicklook"));
    QCOMPARE(plistStringValue(qlPlist, QStringLiteral("CFBundleTypeRole")),
             QStringLiteral("QLGenerator"));
    QVERIFY(plistArrayBody(qlPlist, QStringLiteral("QLSupportedContentTypes"))
                .contains(QStringLiteral("<string>net.daringfireball.markdown</string>")));
    const QString qlSource =
        readSourceFile(QStringLiteral("packaging/macos/QuickLook/QingMoQuickLook.m"));
    QVERIFY(qlSource.contains(QStringLiteral("GeneratePreviewForURL")));
    QVERIFY(qlSource.contains(QStringLiteral("CancelPreviewGeneration")));
    QVERIFY(qlSource.contains(QStringLiteral("QLPreviewRequestSetDataRepresentation")));
    QVERIFY(qlSource.contains(QStringLiteral("md_html")));

    // Windows 注册脚本与 .reg 模板
    const QString ps1 =
        readSourceFile(QStringLiteral("packaging/windows/register-file-association.ps1"));
    QVERIFY(ps1.contains(QStringLiteral("QingMo.Markdown")));
    QVERIFY(ps1.contains(QStringLiteral("HKCU:\\Software\\Classes")));
    QVERIFY(ps1.contains(QStringLiteral("-Unregister")));
    for (const QString& ext : {QStringLiteral(".md"), QStringLiteral(".markdown"),
                               QStringLiteral(".mdown"), QStringLiteral(".mkd")}) {
        QVERIFY2(ps1.contains(ext), qPrintable(ext));
    }
    const QString reg = readSourceFile(QStringLiteral("packaging/windows/qingmo-fileassoc.reg"));
    QVERIFY(reg.contains(QStringLiteral("Windows Registry Editor Version 5.00")));
    QVERIFY(reg.contains(QStringLiteral("[HKEY_CURRENT_USER\\Software\\Classes\\QingMo.Markdown]")));
    QVERIFY(reg.contains(QStringLiteral("[HKEY_CURRENT_USER\\Software\\Classes\\.md]")));
    QVERIFY(reg.contains(QStringLiteral("shell\\open\\command")));

    // CI 工作流：覆盖多平台/多架构，构建与打包逻辑全部内联（Docker 构建上下文不含 .github/，仅在存在时校验）
    const QString workflow = readSourceFile(QStringLiteral(".github/workflows/build.yml"));
    if (!workflow.isEmpty()) {
        QVERIFY(workflow.contains(QStringLiteral("msys2/setup-msys2@v2")));
        // MSYS2 mingw32 仓库已下架 mingw-w64-i686-qt5-base/cmake，CI 只保留 Windows x64；
        // 并通过 setup-msys2 的 msys2-location 输出取得真实安装路径（不再假定 C:\msys64）。
        QVERIFY(workflow.contains(QStringLiteral("steps.msys2.outputs.msys2-location")));
        QVERIFY(workflow.contains(QStringLiteral("windeployqt")));
        QVERIFY(workflow.contains(QStringLiteral("macdeployqt")));
        QVERIFY(workflow.contains(QStringLiteral("CMAKE_OSX_ARCHITECTURES=x86_64")));
        QVERIFY(workflow.contains(QStringLiteral("CMAKE_OSX_ARCHITECTURES=arm64")));
        QVERIFY(workflow.contains(QStringLiteral("ubuntu-24.04-arm")));
        QVERIFY(workflow.contains(QStringLiteral("qtbase5-dev")));
        QVERIFY(workflow.contains(QStringLiteral("freebsd-x64")));
        QVERIFY(workflow.contains(QStringLiteral("vmactions/freebsd-vm@v1")));
        // FreeBSD 14.x 正确包名为 qt5-sqldrivers-sqlite3（复数 drivers）
        QVERIFY(workflow.contains(QStringLiteral("qt5-sqldrivers-sqlite3")));
        QVERIFY(workflow.contains(QStringLiteral("test_core")));
        QVERIFY(workflow.contains(QStringLiteral("test_system")));
        QVERIFY(workflow.contains(QStringLiteral("QingMo-linux-x64")));
        QVERIFY(workflow.contains(QStringLiteral("QingMo-linux-arm64")));
        QVERIFY(workflow.contains(QStringLiteral("QingMo-win64")));
        QVERIFY(workflow.contains(QStringLiteral("QingMo-macos-x86_64")));
        QVERIFY(workflow.contains(QStringLiteral("QingMo-macos-arm64")));
        QVERIFY(workflow.contains(QStringLiteral("QingMo-freebsd-x64")));
        // macOS bash 3.2 下变量后紧跟中文字符时必须使用 ${VAR} 花括号形式
        QVERIFY(workflow.contains(QStringLiteral("${QT_PREFIX}")));
        QVERIFY(!workflow.contains(QStringLiteral("windows-x86")));
        // 不再依赖任何外部脚本文件，所有构建/打包命令均内联在工作流中
        QVERIFY(!workflow.contains(QStringLiteral("scripts/")));
    }
}

QTEST_GUILESS_MAIN(TestSystem)
#include "test_system.moc"
