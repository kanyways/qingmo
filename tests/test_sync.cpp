// QingMo - 同步与备份测试：核心语义/冲突/manifest、Local/WebDAV(mock)/Git 后端、对话框交互与截图
#include "services/syncservice.h"
#include "theme.h"
#include "ui/syncmanagerdialog.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHostAddress>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QtTest>

#include <atomic>
#include <functional>

using namespace qingmo;

namespace {

constexpr qint64 kMiB = 1024LL * 1024LL;

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

bool writeText(const QString& path, const QString& text)
{
    return writeBytes(path, text.toUtf8());
}

QString readText(const QString& path)
{
    return QString::fromUtf8(readBytes(path));
}

void setMtimeMs(const QString& path, qint64 msecs)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) {
        return;
    }
    file.setFileTime(QDateTime::fromMSecsSinceEpoch(msecs, Qt::UTC),
                     QFileDevice::FileModificationTime);
    file.close();
}

SyncSettings localConfig(const QString& workspace, const QString& target, SyncDirection direction,
                       const QString& manifest = QString())
{
    SyncSettings c;
    c.localDir = workspace;
    c.targetType = SyncTargetType::LocalDirectory;
    c.localTargetDir = target;
    c.direction = direction;
    if (!manifest.isEmpty()) {
        c.manifestPath = manifest;
    }
    return c;
}

QString findSingleFile(const QString& dir, const QStringList& filters)
{
    QDir d(dir);
    const QStringList files = d.entryList(filters, QDir::Files, QDir::Name);
    return files.size() == 1 ? d.filePath(files.first()) : QString();
}

QJsonObject loadManifestJson(const QString& path)
{
    const QJsonDocument doc = QJsonDocument::fromJson(readBytes(path));
    return doc.object();
}

struct CmdResult {
    bool ok = false;
    int exitCode = -1;
    QString out;
    QString err;
};

CmdResult runCmd(const QString& program, const QStringList& args)
{
    CmdResult result;
    QProcess proc;
    proc.setProgram(program);
    proc.setArguments(args);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    proc.setProcessEnvironment(env);
    proc.start();
    if (!proc.waitForStarted(3000)) {
        result.err = proc.errorString();
        return result;
    }
    if (!proc.waitForFinished(10000)) {
        proc.kill();
        proc.waitForFinished(1000);
        result.err = QStringLiteral("timeout");
        return result;
    }
    result.exitCode = proc.exitCode();
    result.out = QString::fromUtf8(proc.readAllStandardOutput());
    result.err = QString::fromUtf8(proc.readAllStandardError());
    result.ok = proc.exitStatus() == QProcess::NormalExit && result.exitCode == 0;
    return result;
}

QString gitEnvValue(const QString& repo, const QStringList& args)
{
    const CmdResult r = runCmd(QStringLiteral("git"),
                               QStringList{QStringLiteral("-C"), repo} + args);
    return r.ok ? r.out.trimmed() : QString();
}

// ---------------------------------------------------------------------------
// 测试用注入服务：模拟慢速同步以验证进度与取消
// ---------------------------------------------------------------------------

class FakeSyncService : public SyncService
{
public:
    FakeSyncService() = default;

    bool testConnection(QString* detail) override
    {
        if (testShouldFail) {
            if (detail) {
                *detail = QStringLiteral("模拟连接失败");
            }
            return false;
        }
        if (detail) {
            *detail = QStringLiteral("模拟连接成功");
        }
        return true;
    }

    SyncPlan preparePlan() override
    {
        resetCancel();
        SyncPlan plan;
        plan.ok = true;
        plan.direction = config().direction;
        SyncPlanItem item;
        item.path = QStringLiteral("note.md");
        item.action = SyncActionType::Upload;
        item.isNew = true;
        item.reason = QStringLiteral("模拟上传");
        plan.items.append(item);
        return plan;
    }

    SyncResult runSync(const SyncPlan& plan) override
    {
        runStarted.store(true);
        SyncResult result;
        result.direction = plan.direction;
        result.items = plan.items;
        result.skipped = plan.skipped;
        result.unchanged = plan.unchanged;
        result.conflicts = plan.conflicts;
        for (int i = 0; i < 200; ++i) {
            if (isCancelRequested()) {
                result.cancelled = true;
                result.error = QStringLiteral("已取消");
                return result;
            }
            reportProgress(i, 200, QStringLiteral("正在上传"), QStringLiteral("note.md"));
            QThread::msleep(15);
            progressTicks.fetch_add(1);
        }
        result.ok = true;
        result.uploaded = 1;
        result.added = 1;
        return result;
    }

    bool testShouldFail = false;
    std::atomic<bool> runStarted{false};
    std::atomic<int> progressTicks{0};
};

// ---------------------------------------------------------------------------
// 本机最小 WebDAV 模拟服务器（内存文件树，支持 Basic Auth/PROPFIND/GET/PUT/MKCOL/DELETE）
// ---------------------------------------------------------------------------

class MiniWebDavServer : public QObject
{
    Q_OBJECT
public:
    explicit MiniWebDavServer(QObject* parent = nullptr)
        : QObject(parent)
    {
        connect(&server_, &QTcpServer::newConnection, this, &MiniWebDavServer::onNewConnection);
    }

    bool start() { return server_.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return server_.serverPort(); }
    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1/dav").arg(server_.serverPort());
    }

    void setCredentials(const QString& user, const QString& pass)
    {
        user_ = user;
        pass_ = pass;
        requireAuth_ = true;
    }
    void setForceStatus(int status) { forceStatus_ = status; }
    void setForcePutStatus(int status) { forcePutStatus_ = status; }
    void setHang(bool hang) { hang_ = hang; }
    void setRedirect(int status, const QString& location)
    {
        redirectStatus_ = status;
        redirectLocation_ = location;
    }

    void seedDir(const QString& rel)
    {
        QString key = baseKey(rel);
        // 逐级创建父目录（包括 /dav 根）
        const QStringList segs = rel.split('/', Qt::SkipEmptyParts);
        QString cur = QStringLiteral("/dav");
        if (!rel.isEmpty()) {
            dirs_.insert(cur);
            for (const QString& seg : segs) {
                cur += QLatin1Char('/') + seg;
                dirs_.insert(cur);
            }
        } else {
            dirs_.insert(cur);
        }
        Q_UNUSED(key);
    }

    void seedFile(const QString& rel, const QByteArray& data, qint64 mtimeMs = 0)
    {
        const int slash = rel.lastIndexOf('/');
        if (slash > 0) {
            seedDir(rel.left(slash));
        } else {
            seedDir(QString());
        }
        files_.insert(baseKey(rel), Entry{data, mtimeMs > 0 ? mtimeMs
                                                           : QDateTime::currentMSecsSinceEpoch()});
    }

    bool hasFile(const QString& rel) const { return files_.contains(baseKey(rel)); }
    bool hasDir(const QString& rel) const { return dirExists(baseKey(rel)); }
    QByteArray fileData(const QString& rel) const { return files_.value(baseKey(rel)).data; }
    int requestCount() const { return targets_.size(); }
    QStringList targets() const { return targets_; }

private slots:
    void onNewConnection()
    {
        while (server_.hasPendingConnections()) {
            QTcpSocket* socket = server_.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { onReadyRead(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
                buffers_.remove(socket);
                responded_.remove(socket);
                socket->deleteLater();
            });
        }
    }

private:
    struct Entry {
        QByteArray data;
        qint64 mtimeMs = 0;
    };

    static QString baseKey(const QString& rel)
    {
        QString r = rel;
        while (r.startsWith('/')) {
            r.remove(0, 1);
        }
        while (r.endsWith('/')) {
            r.chop(1);
        }
        return r.isEmpty() ? QStringLiteral("/dav") : QStringLiteral("/dav/") + r;
    }

    static QString normalizePath(QString path)
    {
        if (!path.startsWith('/')) {
            path.prepend('/');
        }
        while (path.size() > 1 && path.endsWith('/')) {
            path.chop(1);
        }
        return path;
    }

    static QString parentPath(const QString& path)
    {
        if (path == QLatin1String("/")) {
            return QStringLiteral("/");
        }
        const int idx = path.lastIndexOf('/');
        return idx <= 0 ? QStringLiteral("/") : path.left(idx);
    }

    bool dirExists(const QString& key) const
    {
        return key == QLatin1String("/") || dirs_.contains(key);
    }

    static QString encodeHref(const QString& path, bool dir)
    {
        QStringList encoded;
        for (const QString& seg : path.split('/', Qt::SkipEmptyParts)) {
            encoded.append(QString::fromLatin1(QUrl::toPercentEncoding(seg)));
        }
        QString href = QStringLiteral("/") + encoded.join('/');
        if (dir && !href.endsWith('/')) {
            href += QLatin1Char('/');
        }
        return href;
    }

    static QByteArray statusLine(int status)
    {
        switch (status) {
        case 200:
            return QByteArrayLiteral("HTTP/1.1 200 OK\r\n");
        case 201:
            return QByteArrayLiteral("HTTP/1.1 201 Created\r\n");
        case 204:
            return QByteArrayLiteral("HTTP/1.1 204 No Content\r\n");
        case 207:
            return QByteArrayLiteral("HTTP/1.1 207 Multi-Status\r\n");
        case 400:
            return QByteArrayLiteral("HTTP/1.1 400 Bad Request\r\n");
        case 301:
            return QByteArrayLiteral("HTTP/1.1 301 Moved Permanently\r\n");
        case 302:
            return QByteArrayLiteral("HTTP/1.1 302 Found\r\n");
        case 401:
            return QByteArrayLiteral("HTTP/1.1 401 Unauthorized\r\n");
        case 403:
            return QByteArrayLiteral("HTTP/1.1 403 Forbidden\r\n");
        case 404:
            return QByteArrayLiteral("HTTP/1.1 404 Not Found\r\n");
        case 405:
            return QByteArrayLiteral("HTTP/1.1 405 Method Not Allowed\r\n");
        case 409:
            return QByteArrayLiteral("HTTP/1.1 409 Conflict\r\n");
        case 500:
            return QByteArrayLiteral("HTTP/1.1 500 Internal Server Error\r\n");
        case 507:
            return QByteArrayLiteral("HTTP/1.1 507 Insufficient Storage\r\n");
        default:
            return QStringLiteral("HTTP/1.1 %1 Error\r\n").arg(status).toLatin1();
        }
    }

    void respond(QTcpSocket* socket, int status, const QByteArray& body,
                 const QByteArray& contentType = QByteArrayLiteral("text/plain; charset=utf-8"),
                 const QByteArray& extraHeaders = QByteArray())
    {
        if (!socket || responded_.contains(socket)) {
            return;
        }
        responded_.insert(socket);
        QByteArray response = statusLine(status);
        response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        if (!contentType.isEmpty()) {
            response += "Content-Type: " + contentType + "\r\n";
        }
        if (!extraHeaders.isEmpty()) {
            response += extraHeaders;
        }
        response += "Connection: close\r\n\r\n";
        response += body;
        socket->write(response);
        socket->disconnectFromHost();
    }

    QByteArray propfindResponse(const QString& key, const QByteArray& depth)
    {
        QByteArray xml = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                                           "<D:multistatus xmlns:D=\"DAV:\">");
        auto appendEntry = [&](const QString& path, bool isDir, const QByteArray& data, qint64 mtime) {
            xml += QByteArrayLiteral("<D:response><D:href>");
            xml += encodeHref(path, isDir).toUtf8();
            xml += QByteArrayLiteral("</D:href><D:propstat><D:prop>");
            if (isDir) {
                xml += QByteArrayLiteral("<D:resourcetype><D:collection/></D:resourcetype>");
            } else {
                xml += QByteArrayLiteral("<D:resourcetype/>");
                xml += QByteArrayLiteral("<D:getcontentlength>")
                    + QByteArray::number(data.size()) + QByteArrayLiteral("</D:getcontentlength>");
                const QString date = QLocale::c().toString(
                    QDateTime::fromMSecsSinceEpoch(mtime, Qt::UTC),
                    QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'"));
                xml += QByteArrayLiteral("<D:getlastmodified>") + date.toUtf8()
                    + QByteArrayLiteral("</D:getlastmodified>");
            }
            xml += QByteArrayLiteral("</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>");
        };

        if (files_.contains(key)) {
            const Entry& e = files_.value(key);
            appendEntry(key, false, e.data, e.mtimeMs);
        } else if (dirExists(key)) {
            appendEntry(key, true, QByteArray(), 0);
            if (depth != "0") {
                QStringList dirChildren;
                for (const QString& d : dirs_) {
                    if (d != key && parentPath(d) == key) {
                        dirChildren.append(d);
                    }
                }
                std::sort(dirChildren.begin(), dirChildren.end());
                for (const QString& d : dirChildren) {
                    appendEntry(d, true, QByteArray(), 0);
                }
                QStringList fileChildren;
                for (auto it = files_.constBegin(); it != files_.constEnd(); ++it) {
                    if (parentPath(it.key()) == key) {
                        fileChildren.append(it.key());
                    }
                }
                std::sort(fileChildren.begin(), fileChildren.end());
                for (const QString& f : fileChildren) {
                    const Entry& e = files_.value(f);
                    appendEntry(f, false, e.data, e.mtimeMs);
                }
            }
        }
        xml += QByteArrayLiteral("</D:multistatus>");
        return xml;
    }

    void onReadyRead(QTcpSocket* socket)
    {
        if (responded_.contains(socket)) {
            socket->readAll();
            return;
        }
        QByteArray& buf = buffers_[socket];
        buf += socket->readAll();
        const int headerEnd = buf.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            return;
        }
        const QByteArray header = buf.left(headerEnd);
        const QList<QByteArray> lines = header.split('\n');
        if (lines.isEmpty()) {
            return;
        }
        const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
        if (requestLine.size() < 2) {
            respond(socket, 400, QByteArrayLiteral("bad request"));
            return;
        }
        const QByteArray method = requestLine.at(0).toUpper();
        const QString rawTarget = QString::fromLatin1(requestLine.at(1));
        QMap<QByteArray, QByteArray> headers;
        for (int i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const int colon = line.indexOf(':');
            if (colon > 0) {
                headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
            }
        }
        const int contentLength = headers.value("content-length", "0").toInt();
        if (buf.size() < headerEnd + 4 + contentLength) {
            if (headers.value("expect").toLower() == "100-continue"
                && !responded_.contains(socket)) {
                socket->write("HTTP/1.1 100 Continue\r\n\r\n");
                socket->flush();
            }
            return;
        }
        const QByteArray body = buf.mid(headerEnd + 4, contentLength);
        buffers_.remove(socket);
        targets_.append(rawTarget);

        if (hang_) {
            return;
        }
        if (requireAuth_) {
            const QByteArray expected =
                QByteArrayLiteral("Basic ") + (user_ + QLatin1Char(':') + pass_).toUtf8().toBase64();
            if (headers.value("authorization") != expected) {
                respond(socket, 401, QByteArrayLiteral("unauthorized"),
                        QByteArrayLiteral("text/plain"),
                        QByteArrayLiteral("WWW-Authenticate: Basic realm=\"QingMo\"\r\n"));
                return;
            }
        }
        if (forceStatus_ != 0) {
            respond(socket, forceStatus_, QByteArrayLiteral("forced status"));
            return;
        }
        if (forcePutStatus_ != 0 && method == "PUT") {
            respond(socket, forcePutStatus_, QByteArrayLiteral("forced put status"));
            return;
        }
        if (redirectStatus_ != 0) {
            const QByteArray extra =
                "Location: " + redirectLocation_.toUtf8() + "\r\n";
            respond(socket, redirectStatus_, QByteArray(), QByteArrayLiteral("text/plain"), extra);
            return;
        }

        QString decodedPath = rawTarget;
        const int q = decodedPath.indexOf('?');
        if (q >= 0) {
            decodedPath = decodedPath.left(q);
        }
        decodedPath = QUrl::fromPercentEncoding(decodedPath.toUtf8());
        decodedPath = normalizePath(decodedPath);

        if (method == "PROPFIND") {
            const QByteArray depth = headers.value("depth", "1");
            if (!dirExists(decodedPath) && !files_.contains(decodedPath)) {
                respond(socket, 404, QByteArrayLiteral("not found"));
                return;
            }
            const QByteArray xml = propfindResponse(decodedPath, depth);
            respond(socket, 207, xml, QByteArrayLiteral("application/xml; charset=utf-8"));
            return;
        }
        if (method == "GET") {
            if (files_.contains(decodedPath)) {
                respond(socket, 200, files_.value(decodedPath).data,
                        QByteArrayLiteral("application/octet-stream"));
            } else {
                respond(socket, 404, QByteArrayLiteral("not found"));
            }
            return;
        }
        if (method == "PUT") {
            if (dirExists(decodedPath)) {
                respond(socket, 405, QByteArrayLiteral("is collection"));
                return;
            }
            if (!dirExists(parentPath(decodedPath))) {
                respond(socket, 409, QByteArrayLiteral("parent missing"));
                return;
            }
            const bool existed = files_.contains(decodedPath);
            files_.insert(decodedPath,
                          Entry{body, QDateTime::currentMSecsSinceEpoch()});
            respond(socket, existed ? 204 : 201, QByteArray());
            return;
        }
        if (method == "MKCOL") {
            if (dirExists(decodedPath) || files_.contains(decodedPath)) {
                respond(socket, 405, QByteArrayLiteral("exists"));
                return;
            }
            if (!dirExists(parentPath(decodedPath))) {
                respond(socket, 409, QByteArrayLiteral("parent missing"));
                return;
            }
            dirs_.insert(decodedPath);
            respond(socket, 201, QByteArray());
            return;
        }
        if (method == "DELETE") {
            if (files_.remove(decodedPath) > 0) {
                respond(socket, 204, QByteArray());
                return;
            }
            if (dirs_.remove(decodedPath) > 0) {
                const QString prefix = decodedPath + QLatin1Char('/');
                for (auto it = files_.begin(); it != files_.end();) {
                    if (it.key().startsWith(prefix)) {
                        it = files_.erase(it);
                    } else {
                        ++it;
                    }
                }
                for (auto it = dirs_.begin(); it != dirs_.end();) {
                    if ((*it).startsWith(prefix)) {
                        it = dirs_.erase(it);
                    } else {
                        ++it;
                    }
                }
                respond(socket, 204, QByteArray());
                return;
            }
            respond(socket, 404, QByteArrayLiteral("not found"));
            return;
        }
        respond(socket, 405, QByteArrayLiteral("method not allowed"));
    }

    QTcpServer server_;
    QHash<QTcpSocket*, QByteArray> buffers_;
    QSet<QTcpSocket*> responded_;
    QSet<QString> dirs_;
    QHash<QString, Entry> files_;
    QStringList targets_;
    QString user_;
    QString pass_;
    bool requireAuth_ = false;
    int forceStatus_ = 0;
    int forcePutStatus_ = 0;
    int redirectStatus_ = 0;
    QString redirectLocation_;
    bool hang_ = false;
};

// ---------------------------------------------------------------------------
// 测试类
// ---------------------------------------------------------------------------

class SyncTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void pathSafetyAndFiltering();
    void localBackupAndManifest();
    void localBackupOverwriteAndDeletion();
    void localTwoWayConflictPolicies();
    void localTwoWayUpdatesAndDeletions();
    void localLimitsAndSymlinkRejection();
    void manifestCorruptionFallback();
    void webdavBackupDownloadAndAuth();
    void webdavConflictAndErrors();
    void gitBackendCommitPush();
    void gitWorkspaceMode();
    void gitPullRebaseOptional();
    void gitMissingExecutableError();
    void dialogValidationAndPersistence();
    void dialogLocalSyncWorkflow();
    void dialogProgressCancelAndError();
    void dialogScreenshotsLightDark();
};

void SyncTests::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void SyncTests::pathSafetyAndFiltering()
{
    QString norm;
    QString err;
    QVERIFY(normalizeSyncRelativePath(QStringLiteral("folder/笔记 01.md"), &norm, &err));
    QCOMPARE(norm, QStringLiteral("folder/笔记 01.md"));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("../evil.md"), &norm, &err));
    QVERIFY(err.contains(QStringLiteral("..")) || err.contains(QStringLiteral("不允许")));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("/abs.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("a/../b.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("a//b.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("a/b?.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("a/b:.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("a\\b.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("con.md"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("a/COM1"), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("trail."), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QStringLiteral("trail "), &norm, &err));
    QVERIFY(!normalizeSyncRelativePath(QString(), &norm, &err));
    QVERIFY(normalizeSyncRelativePath(QStringLiteral("a.b/c.markdown"), &norm, &err));
    QCOMPARE(norm, QStringLiteral("a.b/c.markdown"));
    QCOMPARE(syncSha256Hex(QByteArrayLiteral("abc")),
             QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    QVERIFY(validateWebDavUrl(QStringLiteral("https://example.com/dav/"), &err));
    QVERIFY(validateWebDavUrl(QStringLiteral("http://127.0.0.1:8080/dav"), &err));
    QVERIFY(!validateWebDavUrl(QStringLiteral("ftp://example.com/dav"), &err));
    QVERIFY(err.contains(QStringLiteral("http")));
    QVERIFY(!validateWebDavUrl(QStringLiteral("https://user:pass@example.com/dav"), &err));
    QVERIFY(!validateWebDavUrl(QStringLiteral("https://example.com/../x"), &err));
    QVERIFY(!validateWebDavUrl(QStringLiteral("not a url"), &err));
    QVERIFY(!validateWebDavUrl(QString(), &err));

    QVERIFY(validateGitRemoteUrl(QString(), &err));
    QVERIFY(validateGitRemoteUrl(QStringLiteral("git@github.com:user/repo.git"), &err));
    QVERIFY(validateGitRemoteUrl(QStringLiteral("/tmp/bare.git"), &err));
    QVERIFY(!validateGitRemoteUrl(QStringLiteral("-oops"), &err));
    QVERIFY(!validateGitRemoteUrl(QStringLiteral("https://user:pass@example.com/r.git"), &err));
    QVERIFY(validateGitBranchName(QStringLiteral("main"), &err));
    QVERIFY(validateGitBranchName(QStringLiteral("feature/x-1"), &err));
    QVERIFY(!validateGitBranchName(QStringLiteral("-bad"), &err));
    QVERIFY(!validateGitBranchName(QStringLiteral("a..b"), &err));
    QVERIFY(!validateGitBranchName(QStringLiteral("a b"), &err));

    // 扩展名/隐藏/临时文件过滤
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString remote = dir.filePath(QStringLiteral("remote"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(remote));
    QVERIFY(writeText(ws + QStringLiteral("/note.md"), QStringLiteral("# note")));
    QVERIFY(writeText(ws + QStringLiteral("/pic.PNG"), QStringLiteral("png")));
    QVERIFY(writeText(ws + QStringLiteral("/data.bin"), QStringLiteral("bin")));
    QVERIFY(writeText(ws + QStringLiteral("/.hidden.md"), QStringLiteral("hidden")));
    QVERIFY(writeText(ws + QStringLiteral("/draft.md~"), QStringLiteral("tmp")));
    QVERIFY(writeText(ws + QStringLiteral("/x.tmp"), QStringLiteral("tmp")));
    QVERIFY(writeText(ws + QStringLiteral("/.git/config"), QStringLiteral("git")));
    SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup);
    SyncService service(cfg);
    const SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.items.size(), 2);
    const SyncResult result = service.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/note.md")));
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/pic.PNG")));
    QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/data.bin")));
    QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/.hidden.md")));
    QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/draft.md~")));
    QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/.git")));

    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("remote2"))));
    SyncSettings cfg2 = localConfig(ws, dir.filePath(QStringLiteral("remote2")), SyncDirection::Backup);
    cfg2.syncAssets = false;
    SyncService service2(cfg2);
    const SyncPlan plan2 = service2.preparePlan();
    QVERIFY2(plan2.ok, qPrintable(plan2.error));
    QCOMPARE(plan2.items.size(), 1);
    QCOMPARE(plan2.items.first().path, QStringLiteral("note.md"));
}

void SyncTests::localBackupAndManifest()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString remote = dir.filePath(QStringLiteral("remote"));
    const QString manifest = dir.filePath(QStringLiteral("state/manifest.json"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(remote));
    QVERIFY(writeText(ws + QStringLiteral("/dir/子目录/笔记 一.md"), QStringLiteral("内容一")));
    QVERIFY(writeText(ws + QStringLiteral("/a.txt"), QStringLiteral("txt")));
    QVERIFY(writeText(ws + QStringLiteral("/notes.markdown"), QStringLiteral("md2")));
    QVERIFY(writeText(ws + QStringLiteral("/image.png"), QByteArray("\x89PNG\r\n", 6)));

    SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup, manifest);
    SyncService service(cfg);
    QVector<SyncProgress> progressEvents;
    service.setProgressCallback([&](const SyncProgress& p) { progressEvents.append(p); });

    SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.items.size(), 4);
    QCOMPARE(plan.unchanged, 0);
    for (const SyncPlanItem& item : plan.items) {
        QCOMPARE(item.action, SyncActionType::Upload);
        QVERIFY(item.isNew);
        QVERIFY(!item.localHash.isEmpty());
    }
    SyncResult result = service.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.uploaded, 4);
    QCOMPARE(result.added, 4);
    QCOMPARE(result.failed, 0);
    QVERIFY(result.manifestSaved);
    QCOMPARE(readText(remote + QStringLiteral("/dir/子目录/笔记 一.md")), QStringLiteral("内容一"));
    QCOMPARE(readText(remote + QStringLiteral("/image.png")), QString::fromUtf8(QByteArray("\x89PNG\r\n", 6)));
    QVERIFY(QFileInfo::exists(manifest));
    const QJsonObject m1 = loadManifestJson(manifest);
    QCOMPARE(m1.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(m1.value(QStringLiteral("targetType")).toString(), QStringLiteral("local"));
    QCOMPARE(m1.value(QStringLiteral("files")).toObject().size(), 4);
    QVERIFY(!progressEvents.isEmpty());
    bool sawUpload = false;
    for (const SyncProgress& p : progressEvents) {
        if (p.phase.contains(QStringLiteral("上传"))) {
            sawUpload = true;
        }
    }
    QVERIFY(sawUpload);

    // 二次同步：无变化
    SyncPlan plan2 = service.preparePlan();
    QVERIFY2(plan2.ok, qPrintable(plan2.error));
    QVERIFY(plan2.items.isEmpty());
    QCOMPARE(plan2.unchanged, 4);
    SyncResult result2 = service.runSync(plan2);
    QVERIFY2(result2.ok, qPrintable(result2.error));
    QCOMPARE(result2.uploaded, 0);
    QCOMPARE(result2.unchanged, 4);

    // 修改后增量更新
    QVERIFY(writeText(ws + QStringLiteral("/dir/子目录/笔记 一.md"), QStringLiteral("内容二")));
    SyncPlan plan3 = service.preparePlan();
    QVERIFY2(plan3.ok, qPrintable(plan3.error));
    QCOMPARE(plan3.items.size(), 1);
    QCOMPARE(plan3.items.first().action, SyncActionType::Upload);
    QVERIFY(!plan3.items.first().isNew);
    QVERIFY(plan3.items.first().reason.contains(QStringLiteral("更新")));
    SyncResult result3 = service.runSync(plan3);
    QVERIFY2(result3.ok, qPrintable(result3.error));
    QCOMPARE(result3.uploaded, 1);
    QCOMPARE(result3.added, 0);
    QCOMPARE(result3.updated, 1);
    QCOMPARE(readText(remote + QStringLiteral("/dir/子目录/笔记 一.md")), QStringLiteral("内容二"));

    // 配置校验错误
    SyncSettings bad = localConfig(dir.filePath(QStringLiteral("missing-ws")), remote, SyncDirection::Backup);
    SyncService badService(bad);
    const SyncPlan badPlan = badService.preparePlan();
    QVERIFY(!badPlan.ok);
    QVERIFY(badPlan.error.contains(QStringLiteral("本地目录不存在")));

    SyncSettings same = localConfig(ws, ws, SyncDirection::Backup);
    SyncService sameService(same);
    const SyncPlan samePlan = sameService.preparePlan();
    QVERIFY(!samePlan.ok);
    QVERIFY(samePlan.error.contains(QStringLiteral("相同")));

    SyncSettings missingTarget = localConfig(ws, dir.filePath(QStringLiteral("no-target")), SyncDirection::Backup);
    SyncService missingService(missingTarget);
    const SyncPlan missingPlan = missingService.preparePlan();
    QVERIFY(!missingPlan.ok);
    QVERIFY(missingPlan.error.contains(QStringLiteral("目标文件夹不存在")));
}

void SyncTests::localBackupOverwriteAndDeletion()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString remote = dir.filePath(QStringLiteral("remote"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(remote));
    QVERIFY(writeText(ws + QStringLiteral("/a.md"), QStringLiteral("local-a")));
    QVERIFY(writeText(ws + QStringLiteral("/c.md"), QStringLiteral("local-c")));
    QVERIFY(writeText(remote + QStringLiteral("/untracked.md"), QStringLiteral("untracked")));
    QVERIFY(writeText(remote + QStringLiteral("/a.md"), QStringLiteral("remote-a")));
    setMtimeMs(remote + QStringLiteral("/a.md"), 1000);

    SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup);
    cfg.propagateDeletions = false;
    SyncService service(cfg);

    SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.items.size(), 2); // a.md 覆盖 + c.md 新增；untracked.md 跳过
    QVERIFY(plan.skipped >= 1);
    SyncResult result = service.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.uploaded, 2);
    QCOMPARE(readText(remote + QStringLiteral("/a.md")), QStringLiteral("local-a"));
    QCOMPARE(readText(remote + QStringLiteral("/untracked.md")), QStringLiteral("untracked"));

    // 默认不传播删除：远端保留，跳过并告警
    QVERIFY(QFile::remove(ws + QStringLiteral("/c.md")));
    SyncPlan plan2 = service.preparePlan();
    QVERIFY2(plan2.ok, qPrintable(plan2.error));
    QVERIFY(plan2.items.isEmpty());
    QVERIFY(plan2.skipped >= 1);
    QVERIFY(plan2.warnings.join('\n').contains(QStringLiteral("未传播删除")));
    SyncResult result2 = service.runSync(plan2);
    QVERIFY2(result2.ok, qPrintable(result2.error));
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/c.md")));

    // 开启传播删除：删除基线跟踪文件，但未跟踪远端文件不删
    cfg.propagateDeletions = true;
    service.setConfig(cfg);
    SyncPlan plan3 = service.preparePlan();
    QVERIFY2(plan3.ok, qPrintable(plan3.error));
    QCOMPARE(plan3.items.size(), 1);
    QCOMPARE(plan3.items.first().path, QStringLiteral("c.md"));
    QCOMPARE(plan3.items.first().action, SyncActionType::DeleteRemote);
    SyncResult result3 = service.runSync(plan3);
    QVERIFY2(result3.ok, qPrintable(result3.error));
    QCOMPARE(result3.deletedRemote, 1);
    QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/c.md")));
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/untracked.md")));

    // 本地删除但远端已变化：即使开启传播也保留远端
    QVERIFY(writeText(ws + QStringLiteral("/d.md"), QStringLiteral("d-base")));
    QVERIFY(writeText(remote + QStringLiteral("/untracked.md"), QStringLiteral("untracked")));
    SyncPlan plan4 = service.preparePlan();
    QVERIFY2(plan4.ok, qPrintable(plan4.error));
    QCOMPARE(plan4.items.size(), 1);
    QVERIFY(service.runSync(plan4).ok);
    QVERIFY(QFile::remove(ws + QStringLiteral("/d.md")));
    QVERIFY(writeText(remote + QStringLiteral("/d.md"), QStringLiteral("d-remote-changed")));
    SyncPlan plan5 = service.preparePlan();
    QVERIFY2(plan5.ok, qPrintable(plan5.error));
    QVERIFY(plan5.items.isEmpty());
    QVERIFY(plan5.warnings.join('\n').contains(QStringLiteral("远端已变化")));
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/d.md")));
    QCOMPARE(readText(remote + QStringLiteral("/d.md")), QStringLiteral("d-remote-changed"));
}

void SyncTests::localTwoWayConflictPolicies()
{
    // KeepNewest：远端更新 → 下载
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("base")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::TwoWay,
                                     dir.filePath(QStringLiteral("m.json")));
        cfg.conflictPolicy = ConflictPolicy::KeepNewest;
        SyncService service(cfg);
        QVERIFY(service.runSync().ok);
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("local")));
        QVERIFY(writeText(remote + QStringLiteral("/doc.md"), QStringLiteral("remote")));
        setMtimeMs(ws + QStringLiteral("/doc.md"), 1000);
        setMtimeMs(remote + QStringLiteral("/doc.md"), 5000);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().action, SyncActionType::Download);
        QVERIFY(plan.items.first().conflict);
        QVERIFY(plan.items.first().reason.contains(QStringLiteral("较新")));
        QVERIFY(plan.items.first().reason.contains(QStringLiteral("远端")));
        SyncResult result = service.runSync(plan);
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.downloaded, 1);
        QCOMPARE(readText(ws + QStringLiteral("/doc.md")), QStringLiteral("remote"));
    }

    // KeepNewest：本地更新 → 上传
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("base")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::TwoWay,
                                     dir.filePath(QStringLiteral("m.json")));
        cfg.conflictPolicy = ConflictPolicy::KeepNewest;
        SyncService service(cfg);
        QVERIFY(service.runSync().ok);
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("local-new")));
        QVERIFY(writeText(remote + QStringLiteral("/doc.md"), QStringLiteral("remote-old")));
        setMtimeMs(ws + QStringLiteral("/doc.md"), 8000);
        setMtimeMs(remote + QStringLiteral("/doc.md"), 2000);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().action, SyncActionType::Upload);
        QVERIFY(plan.items.first().reason.contains(QStringLiteral("本地")));
        QVERIFY(service.runSync(plan).ok);
        QCOMPARE(readText(remote + QStringLiteral("/doc.md")), QStringLiteral("local-new"));
    }

    // KeepLocal
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("base")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::TwoWay,
                                     dir.filePath(QStringLiteral("m.json")));
        cfg.conflictPolicy = ConflictPolicy::KeepLocal;
        SyncService service(cfg);
        QVERIFY(service.runSync().ok);
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("local-keep")));
        QVERIFY(writeText(remote + QStringLiteral("/doc.md"), QStringLiteral("remote-lose")));
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().action, SyncActionType::Upload);
        QVERIFY(plan.items.first().reason.contains(QStringLiteral("保留本地")));
        QVERIFY(service.runSync(plan).ok);
        QCOMPARE(readText(ws + QStringLiteral("/doc.md")), QStringLiteral("local-keep"));
        QCOMPARE(readText(remote + QStringLiteral("/doc.md")), QStringLiteral("local-keep"));
    }

    // KeepRemote
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("base")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::TwoWay,
                                     dir.filePath(QStringLiteral("m.json")));
        cfg.conflictPolicy = ConflictPolicy::KeepRemote;
        SyncService service(cfg);
        QVERIFY(service.runSync().ok);
        QVERIFY(writeText(ws + QStringLiteral("/doc.md"), QStringLiteral("local-lose")));
        QVERIFY(writeText(remote + QStringLiteral("/doc.md"), QStringLiteral("remote-keep")));
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().action, SyncActionType::Download);
        QVERIFY(plan.items.first().reason.contains(QStringLiteral("保留远端")));
        QVERIFY(service.runSync(plan).ok);
        QCOMPARE(readText(ws + QStringLiteral("/doc.md")), QStringLiteral("remote-keep"));
        QCOMPARE(readText(remote + QStringLiteral("/doc.md")), QStringLiteral("remote-keep"));
    }

    // RenameConflictCopy（含冲突副本命名、双方保留、二次冲突重名追加 -2）
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/docs/doc.md"), QStringLiteral("base")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::TwoWay,
                                     dir.filePath(QStringLiteral("m.json")));
        cfg.conflictPolicy = ConflictPolicy::RenameConflictCopy;
        SyncService service(cfg);
        service.setClock([]() {
            return QDateTime(QDate(2026, 12, 17), QTime(8, 9, 10), Qt::UTC);
        });
        QVERIFY(service.runSync().ok);
        QVERIFY(writeText(ws + QStringLiteral("/docs/doc.md"), QStringLiteral("local-1")));
        QVERIFY(writeText(remote + QStringLiteral("/docs/doc.md"), QStringLiteral("remote-1")));
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().action, SyncActionType::ConflictCopy);
        QVERIFY(plan.items.first().conflict);
        const QString copyPath = QStringLiteral("docs/doc.conflict-20261217-080910.md");
        QCOMPARE(plan.items.first().conflictPath, copyPath);
        QVERIFY(plan.items.first().reason.contains(copyPath));
        SyncResult result = service.runSync(plan);
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.conflictCopies, 1);
        QCOMPARE(result.conflicts, 1);
        QCOMPARE(result.uploaded, 2);
        QCOMPARE(result.failed, 0);
        QCOMPARE(readText(ws + QStringLiteral("/docs/doc.md")), QStringLiteral("local-1"));
        QCOMPARE(readText(ws + QStringLiteral("/docs/") + QStringLiteral("doc.conflict-20261217-080910.md")),
                 QStringLiteral("remote-1"));
        QCOMPARE(readText(remote + QStringLiteral("/docs/doc.md")), QStringLiteral("local-1"));
        QCOMPARE(readText(remote + QStringLiteral("/docs/") + QStringLiteral("doc.conflict-20261217-080910.md")),
                 QStringLiteral("remote-1"));
        const QJsonObject manifest = loadManifestJson(dir.filePath(QStringLiteral("m.json")));
        const QJsonObject files = manifest.value(QStringLiteral("files")).toObject();
        QVERIFY(files.contains(QStringLiteral("docs/doc.md")));
        QVERIFY(files.contains(copyPath));

        // 冲突副本作为普通文件参与后续同步：再次同步无变化
        SyncPlan steady = service.preparePlan();
        QVERIFY2(steady.ok, qPrintable(steady.error));
        QVERIFY(steady.items.isEmpty());
        QCOMPARE(steady.unchanged, 2);

        // 二次冲突：同秒时间戳重名追加 -2
        QVERIFY(writeText(ws + QStringLiteral("/docs/doc.md"), QStringLiteral("local-2")));
        QVERIFY(writeText(remote + QStringLiteral("/docs/doc.md"), QStringLiteral("remote-2")));
        SyncPlan plan2 = service.preparePlan();
        QVERIFY2(plan2.ok, qPrintable(plan2.error));
        QCOMPARE(plan2.items.size(), 1);
        QCOMPARE(plan2.items.first().conflictPath,
                 QStringLiteral("docs/doc.conflict-20261217-080910-2.md"));
        SyncResult result2 = service.runSync(plan2);
        QVERIFY2(result2.ok, qPrintable(result2.error));
        QCOMPARE(result2.conflictCopies, 1);
        QCOMPARE(readText(ws + QStringLiteral("/docs/doc.conflict-20261217-080910-2.md")),
                 QStringLiteral("remote-2"));
        QCOMPARE(readText(remote + QStringLiteral("/docs/doc.conflict-20261217-080910-2.md")),
                 QStringLiteral("remote-2"));
    }
}

void SyncTests::localTwoWayUpdatesAndDeletions()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString remote = dir.filePath(QStringLiteral("remote"));
    const QString manifest = dir.filePath(QStringLiteral("m.json"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(remote));
    QVERIFY(writeText(ws + QStringLiteral("/a.md"), QStringLiteral("a1")));
    QVERIFY(writeText(ws + QStringLiteral("/b.md"), QStringLiteral("b1")));

    SyncSettings cfg = localConfig(ws, remote, SyncDirection::TwoWay, manifest);
    SyncService service(cfg);
    SyncResult initial = service.runSync();
    QVERIFY2(initial.ok, qPrintable(initial.error));
    QCOMPARE(initial.uploaded, 2);
    QCOMPARE(initial.added, 2);

    // 远端新增 → 下载
    QVERIFY(writeText(remote + QStringLiteral("/c.md"), QStringLiteral("c1")));
    SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.items.size(), 1);
    QCOMPARE(plan.items.first().action, SyncActionType::Download);
    QVERIFY(plan.items.first().isNew);
    QVERIFY(plan.items.first().reason.contains(QStringLiteral("远端新增")));
    SyncResult r1 = service.runSync(plan);
    QVERIFY2(r1.ok, qPrintable(r1.error));
    QCOMPARE(r1.downloaded, 1);
    QCOMPARE(r1.added, 1);
    QCOMPARE(readText(ws + QStringLiteral("/c.md")), QStringLiteral("c1"));

    // 仅远端修改 → 下载
    QVERIFY(writeText(remote + QStringLiteral("/a.md"), QStringLiteral("a2-remote")));
    SyncPlan plan2 = service.preparePlan();
    QVERIFY2(plan2.ok, qPrintable(plan2.error));
    QCOMPARE(plan2.items.size(), 1);
    QCOMPARE(plan2.items.first().action, SyncActionType::Download);
    QVERIFY(plan2.items.first().reason.contains(QStringLiteral("远端已更新")));
    SyncResult r2 = service.runSync(plan2);
    QVERIFY2(r2.ok, qPrintable(r2.error));
    QCOMPARE(readText(ws + QStringLiteral("/a.md")), QStringLiteral("a2-remote"));

    // 仅本地修改 → 上传
    QVERIFY(writeText(ws + QStringLiteral("/b.md"), QStringLiteral("b2-local")));
    SyncPlan plan3 = service.preparePlan();
    QVERIFY2(plan3.ok, qPrintable(plan3.error));
    QCOMPARE(plan3.items.size(), 1);
    QCOMPARE(plan3.items.first().action, SyncActionType::Upload);
    QVERIFY(plan3.items.first().reason.contains(QStringLiteral("本地已更新")));
    SyncResult r3 = service.runSync(plan3);
    QVERIFY2(r3.ok, qPrintable(r3.error));
    QCOMPARE(readText(remote + QStringLiteral("/b.md")), QStringLiteral("b2-local"));

    // 本地新增 → 上传
    QVERIFY(writeText(ws + QStringLiteral("/d.md"), QStringLiteral("d1")));
    SyncPlan plan4 = service.preparePlan();
    QVERIFY2(plan4.ok, qPrintable(plan4.error));
    QCOMPARE(plan4.items.size(), 1);
    QCOMPARE(plan4.items.first().action, SyncActionType::Upload);
    QVERIFY(plan4.items.first().isNew);
    QVERIFY(service.runSync(plan4).ok);

    // 默认不传播删除：本地删除 → 恢复远端到本地；远端删除 → 恢复本地到远端
    QVERIFY(QFile::remove(ws + QStringLiteral("/d.md")));
    SyncPlan plan5 = service.preparePlan();
    QVERIFY2(plan5.ok, qPrintable(plan5.error));
    QCOMPARE(plan5.items.size(), 1);
    QCOMPARE(plan5.items.first().action, SyncActionType::Download);
    QVERIFY(plan5.items.first().isNew);
    QVERIFY(plan5.items.first().reason.contains(QStringLiteral("未传播删除")));
    SyncResult r5 = service.runSync(plan5);
    QVERIFY2(r5.ok, qPrintable(r5.error));
    QCOMPARE(readText(ws + QStringLiteral("/d.md")), QStringLiteral("d1"));
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/d.md")));

    QVERIFY(QFile::remove(remote + QStringLiteral("/c.md")));
    SyncPlan plan6 = service.preparePlan();
    QVERIFY2(plan6.ok, qPrintable(plan6.error));
    QCOMPARE(plan6.items.size(), 1);
    QCOMPARE(plan6.items.first().action, SyncActionType::Upload);
    QVERIFY(plan6.items.first().isNew);
    QVERIFY(plan6.items.first().reason.contains(QStringLiteral("未传播删除")));
    QVERIFY(service.runSync(plan6).ok);
    QVERIFY(QFileInfo::exists(remote + QStringLiteral("/c.md")));

    // 开启传播删除：本地删除 → DeleteRemote；远端删除 → DeleteLocal
    cfg.propagateDeletions = true;
    service.setConfig(cfg);
    QVERIFY(QFile::remove(ws + QStringLiteral("/d.md")));
    SyncPlan plan7 = service.preparePlan();
    QVERIFY2(plan7.ok, qPrintable(plan7.error));
    QCOMPARE(plan7.items.size(), 1);
    QCOMPARE(plan7.items.first().action, SyncActionType::DeleteRemote);
    SyncResult r7 = service.runSync(plan7);
    QVERIFY2(r7.ok, qPrintable(r7.error));
    QCOMPARE(r7.deletedRemote, 1);
    QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/d.md")));

    QVERIFY(QFile::remove(remote + QStringLiteral("/c.md")));
    SyncPlan plan8 = service.preparePlan();
    QVERIFY2(plan8.ok, qPrintable(plan8.error));
    QCOMPARE(plan8.items.size(), 1);
    QCOMPARE(plan8.items.first().action, SyncActionType::DeleteLocal);
    SyncResult r8 = service.runSync(plan8);
    QVERIFY2(r8.ok, qPrintable(r8.error));
    QCOMPARE(r8.deletedLocal, 1);
    QVERIFY(!QFileInfo::exists(ws + QStringLiteral("/c.md")));

    // 删除 vs 修改冲突：保留修改并恢复缺失端
    QVERIFY(writeText(ws + QStringLiteral("/e.md"), QStringLiteral("e1")));
    QVERIFY(service.runSync().ok);
    QVERIFY(QFile::remove(ws + QStringLiteral("/e.md")));
    QVERIFY(writeText(remote + QStringLiteral("/e.md"), QStringLiteral("e2-remote-modified")));
    SyncPlan plan9 = service.preparePlan();
    QVERIFY2(plan9.ok, qPrintable(plan9.error));
    QCOMPARE(plan9.items.size(), 1);
    QCOMPARE(plan9.items.first().action, SyncActionType::Download);
    QVERIFY(plan9.items.first().reason.contains(QStringLiteral("已修改")));
    SyncResult r9 = service.runSync(plan9);
    QVERIFY2(r9.ok, qPrintable(r9.error));
    QCOMPARE(readText(ws + QStringLiteral("/e.md")), QStringLiteral("e2-remote-modified"));
}

void SyncTests::localLimitsAndSymlinkRejection()
{
    // 单文件大小上限
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/normal.md"), QStringLiteral("small")));
        QVERIFY(writeBytes(ws + QStringLiteral("/big.md"), QByteArray(300, 'x')));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup);
        cfg.maxFileSize = 120;
        SyncService service(cfg);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().path, QStringLiteral("normal.md"));
        QVERIFY(plan.skipped >= 1);
        QVERIFY(plan.warnings.join('\n').contains(QStringLiteral("大小上限")));
        SyncResult result = service.runSync(plan);
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.uploaded, 1);
        QCOMPARE(result.skipped, plan.skipped);
        QVERIFY(QFileInfo::exists(remote + QStringLiteral("/normal.md")));
        QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/big.md")));
    }

    // 文件数量上限
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(writeText(ws + QStringLiteral("/a.md"), QStringLiteral("a")));
        QVERIFY(writeText(ws + QStringLiteral("/b.md"), QStringLiteral("b")));
        QVERIFY(writeText(ws + QStringLiteral("/c.md"), QStringLiteral("c")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup);
        cfg.maxFileCount = 1;
        SyncService service(cfg);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QVERIFY(plan.skipped >= 2);
        QVERIFY(plan.warnings.join('\n').contains(QStringLiteral("数量超过上限")));
        SyncResult result = service.runSync(plan);
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(QDir(remote).entryList(QDir::Files | QDir::NoDotAndDotDot).size(), 1);
    }

    // 源符号链接拒绝（文件与目录均不跟随）
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        const QString outside = dir.filePath(QStringLiteral("outside"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeText(ws + QStringLiteral("/normal.md"), QStringLiteral("normal")));
        QVERIFY(writeText(outside + QStringLiteral("/secret.md"), QStringLiteral("secret")));
        QVERIFY(QFile::link(outside + QStringLiteral("/secret.md"), ws + QStringLiteral("/link.md")));
        QVERIFY(QFile::link(outside, ws + QStringLiteral("/linked-dir")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup);
        SyncService service(cfg);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().path, QStringLiteral("normal.md"));
        QVERIFY(plan.warnings.join('\n').contains(QStringLiteral("符号链接")));
        SyncResult result = service.runSync(plan);
        QVERIFY2(result.ok, qPrintable(result.error));
        QVERIFY(QFileInfo::exists(remote + QStringLiteral("/normal.md")));
        QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/link.md")));
        QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/linked-dir")));
        QVERIFY(!QFileInfo::exists(remote + QStringLiteral("/secret.md")));
    }

    // 目标目录符号链接逃逸拒绝：不覆盖链接目标
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ws = dir.filePath(QStringLiteral("ws"));
        const QString remote = dir.filePath(QStringLiteral("remote"));
        const QString outside = dir.filePath(QStringLiteral("outside"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(QDir().mkpath(remote));
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeText(outside + QStringLiteral("/target.md"), QStringLiteral("outside-original")));
        QVERIFY(QFile::link(outside + QStringLiteral("/target.md"),
                            remote + QStringLiteral("/escape.md")));
        QVERIFY(writeText(ws + QStringLiteral("/escape.md"), QStringLiteral("local-attack")));
        SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup);
        SyncService service(cfg);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        QCOMPARE(plan.items.size(), 1);
        QCOMPARE(plan.items.first().action, SyncActionType::Upload);
        SyncResult result = service.runSync(plan);
        QVERIFY(!result.ok);
        QCOMPARE(result.failed, 1);
        QVERIFY(result.error.contains(QStringLiteral("符号链接")));
        QCOMPARE(readText(outside + QStringLiteral("/target.md")), QStringLiteral("outside-original"));
    }
}

void SyncTests::manifestCorruptionFallback()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString remote = dir.filePath(QStringLiteral("remote"));
    const QString manifest = dir.filePath(QStringLiteral("state/manifest.json"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(remote));
    QVERIFY(writeText(ws + QStringLiteral("/note.md"), QStringLiteral("hello")));
    QVERIFY(writeText(manifest, QStringLiteral("{ this is not valid json")));

    SyncSettings cfg = localConfig(ws, remote, SyncDirection::Backup, manifest);
    SyncService service(cfg);
    SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QVERIFY(plan.warnings.join('\n').contains(QStringLiteral("清单损坏")));
    QCOMPARE(plan.items.size(), 1);
    SyncResult result = service.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.uploaded, 1);
    QVERIFY(result.manifestSaved);
    const QJsonObject rebuilt = loadManifestJson(manifest);
    QCOMPARE(rebuilt.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(rebuilt.value(QStringLiteral("files")).toObject().size(), 1);

    SyncPlan steady = service.preparePlan();
    QVERIFY2(steady.ok, qPrintable(steady.error));
    QVERIFY(steady.items.isEmpty());
    QCOMPARE(steady.unchanged, 1);

    // 版本不兼容同样回退
    QVERIFY(writeText(manifest, QStringLiteral("{\"version\":99,\"files\":{}}")));
    SyncPlan fallback = service.preparePlan();
    QVERIFY2(fallback.ok, qPrintable(fallback.error));
    QVERIFY(fallback.warnings.join('\n').contains(QStringLiteral("版本不兼容")));
    QVERIFY(fallback.items.isEmpty());
    QCOMPARE(fallback.unchanged, 1);
}

void SyncTests::webdavBackupDownloadAndAuth()
{
    MiniWebDavServer server;
    QVERIFY(server.start());
    server.seedDir(QString());
    server.setCredentials(QStringLiteral("alice"), QStringLiteral("TopSecret123"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsA = dir.filePath(QStringLiteral("wsA"));
    const QString wsB = dir.filePath(QStringLiteral("wsB"));
    const QString wsC = dir.filePath(QStringLiteral("wsC"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));
    QVERIFY(QDir().mkpath(wsC));
    QVERIFY(writeText(wsA + QStringLiteral("/笔记 一.md"), QStringLiteral("中文内容")));
    QVERIFY(writeBytes(wsA + QStringLiteral("/dir/子目录/图 片.png"), QByteArray("\x89PNGdata", 8)));
    QVERIFY(writeText(wsA + QStringLiteral("/sub/a.md"), QStringLiteral("sub")));

    SyncSettings cfgA;
    cfgA.localDir = wsA;
    cfgA.targetType = SyncTargetType::WebDav;
    cfgA.webdavUrl = server.baseUrl();
    cfgA.webdavUsername = QStringLiteral("alice");
    cfgA.webdavPassword = QStringLiteral("TopSecret123");
    cfgA.direction = SyncDirection::Backup;
    cfgA.timeoutMs = 4000;
    SyncService serviceA(cfgA);

    QString detail;
    QVERIFY2(serviceA.testConnection(&detail), qPrintable(detail));
    QVERIFY(detail.contains(QStringLiteral("WebDAV")));

    // 错误密码：401 中文映射，且不泄露密码
    SyncSettings badAuth = cfgA;
    badAuth.webdavPassword = QStringLiteral("WrongPassword999");
    SyncService badService(badAuth);
    QString badDetail;
    QVERIFY(!badService.testConnection(&badDetail));
    QVERIFY2(badDetail.contains(QStringLiteral("401")) || badDetail.contains(QStringLiteral("认证失败")),
             qPrintable(badDetail));
    QVERIFY(!badDetail.contains(QStringLiteral("WrongPassword999")));

    // 备份上传（嵌套目录 + 中文/空格 URL 编码）
    SyncPlan plan = serviceA.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.items.size(), 3);
    SyncResult result = serviceA.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.uploaded, 3);
    QVERIFY(server.hasFile(QStringLiteral("笔记 一.md")));
    QCOMPARE(server.fileData(QStringLiteral("笔记 一.md")), QStringLiteral("中文内容").toUtf8());
    QCOMPARE(server.fileData(QStringLiteral("dir/子目录/图 片.png")),
             QByteArray("\x89PNGdata", 8));
    QVERIFY(server.hasDir(QStringLiteral("dir/子目录")));
    QVERIFY(result.manifestSaved);
    bool sawEncoded = false;
    bool sawSpaceEncoded = false;
    bool sawTraversal = false;
    for (const QString& target : server.targets()) {
        if (target.contains(QStringLiteral("%E7%AC%94%E8%AE%B0"))) {
            sawEncoded = true;
        }
        if (target.contains(QStringLiteral("%20"))) {
            sawSpaceEncoded = true;
        }
        if (target.contains(QStringLiteral(".."))) {
            sawTraversal = true;
        }
    }
    QVERIFY(sawEncoded);
    QVERIFY(sawSpaceEncoded);
    QVERIFY(!sawTraversal);

    // 二次备份无变化
    SyncPlan steady = serviceA.preparePlan();
    QVERIFY2(steady.ok, qPrintable(steady.error));
    QVERIFY(steady.items.isEmpty());
    QCOMPARE(steady.unchanged, 3);

    // 新工作区 B 双向同步 → 下载
    SyncSettings cfgB = cfgA;
    cfgB.localDir = wsB;
    cfgB.direction = SyncDirection::TwoWay;
    SyncService serviceB(cfgB);
    SyncPlan planB = serviceB.preparePlan();
    QVERIFY2(planB.ok, qPrintable(planB.error));
    QCOMPARE(planB.items.size(), 3);
    for (const SyncPlanItem& item : planB.items) {
        QCOMPARE(item.action, SyncActionType::Download);
        QVERIFY(item.isNew);
    }
    SyncResult resultB = serviceB.runSync(planB);
    QVERIFY2(resultB.ok, qPrintable(resultB.error));
    QCOMPARE(resultB.downloaded, 3);
    QCOMPARE(resultB.added, 3);
    QCOMPARE(readText(wsB + QStringLiteral("/笔记 一.md")), QStringLiteral("中文内容"));
    QCOMPARE(readBytes(wsB + QStringLiteral("/dir/子目录/图 片.png")), QByteArray("\x89PNGdata", 8));

    // B 修改后上传；A 双向同步下载
    QVERIFY(writeText(wsB + QStringLiteral("/笔记 一.md"), QStringLiteral("B 修改")));
    SyncPlan planB2 = serviceB.preparePlan();
    QVERIFY2(planB2.ok, qPrintable(planB2.error));
    QCOMPARE(planB2.items.size(), 1);
    QCOMPARE(planB2.items.first().action, SyncActionType::Upload);
    QVERIFY(planB2.items.first().reason.contains(QStringLiteral("本地已更新")));
    SyncResult resultB2 = serviceB.runSync(planB2);
    QVERIFY2(resultB2.ok, qPrintable(resultB2.error));
    QCOMPARE(server.fileData(QStringLiteral("笔记 一.md")), QStringLiteral("B 修改").toUtf8());

    SyncSettings cfgA2 = cfgA;
    cfgA2.direction = SyncDirection::TwoWay;
    SyncService serviceA2(cfgA2);
    SyncPlan planA2 = serviceA2.preparePlan();
    QVERIFY2(planA2.ok, qPrintable(planA2.error));
    QCOMPARE(planA2.items.size(), 1);
    QCOMPARE(planA2.items.first().action, SyncActionType::Download);
    QVERIFY(planA2.items.first().reason.contains(QStringLiteral("远端已更新")));
    SyncResult resultA2 = serviceA2.runSync(planA2);
    QVERIFY2(resultA2.ok, qPrintable(resultA2.error));
    QCOMPARE(readText(wsA + QStringLiteral("/笔记 一.md")), QStringLiteral("B 修改"));

    // 不存在的 404 基础目录：测试连接时逐级 MKCOL 创建，并可继续上传
    SyncSettings cfgC = cfgA;
    cfgC.localDir = wsC;
    cfgC.webdavUrl = server.baseUrl() + QStringLiteral("/fresh");
    QVERIFY(writeText(wsC + QStringLiteral("/fresh.md"), QStringLiteral("fresh-file")));
    SyncService serviceC(cfgC);
    QVERIFY2(serviceC.testConnection(&detail), qPrintable(detail));
    QVERIFY(server.hasDir(QStringLiteral("fresh")));
    SyncResult resultC = serviceC.runSync();
    QVERIFY2(resultC.ok, qPrintable(resultC.error));
    QVERIFY(server.hasFile(QStringLiteral("fresh/fresh.md")));
    QCOMPARE(server.fileData(QStringLiteral("fresh/fresh.md")), QByteArrayLiteral("fresh-file"));
}

void SyncTests::webdavConflictAndErrors()
{
    MiniWebDavServer server;
    QVERIFY(server.start());
    server.seedDir(QString());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsA = dir.filePath(QStringLiteral("wsA"));
    const QString wsB = dir.filePath(QStringLiteral("wsB"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));
    QVERIFY(writeText(wsA + QStringLiteral("/note.md"), QStringLiteral("A1")));

    SyncSettings baseCfg;
    baseCfg.targetType = SyncTargetType::WebDav;
    baseCfg.webdavUrl = server.baseUrl();
    baseCfg.direction = SyncDirection::TwoWay;
    baseCfg.conflictPolicy = ConflictPolicy::RenameConflictCopy;
    baseCfg.timeoutMs = 4000;
    SyncSettings cfgA = baseCfg;
    cfgA.localDir = wsA;
    SyncSettings cfgB = baseCfg;
    cfgB.localDir = wsB;
    SyncService serviceA(cfgA);
    SyncService serviceB(cfgB);
    const QDateTime fixedTime(QDate(2026, 12, 17), QTime(8, 9, 10), Qt::UTC);
    serviceA.setClock([fixedTime]() { return fixedTime; });
    serviceB.setClock([fixedTime]() { return fixedTime; });

    QVERIFY2(serviceA.runSync().ok, "initial A sync");
    SyncResult bInitial = serviceB.runSync();
    QVERIFY2(bInitial.ok, qPrintable(bInitial.error));
    QCOMPARE(readText(wsB + QStringLiteral("/note.md")), QStringLiteral("A1"));

    QVERIFY(writeText(wsA + QStringLiteral("/note.md"), QStringLiteral("A from A")));
    SyncResult aChange = serviceA.runSync();
    QVERIFY2(aChange.ok, qPrintable(aChange.error));
    QCOMPARE(server.fileData(QStringLiteral("note.md")), QByteArrayLiteral("A from A"));

    QVERIFY(writeText(wsB + QStringLiteral("/note.md"), QStringLiteral("B from B")));
    SyncPlan conflictPlan = serviceB.preparePlan();
    QVERIFY2(conflictPlan.ok, qPrintable(conflictPlan.error));
    QCOMPARE(conflictPlan.items.size(), 1);
    QCOMPARE(conflictPlan.items.first().action, SyncActionType::ConflictCopy);
    QCOMPARE(conflictPlan.items.first().conflictPath,
             QStringLiteral("note.conflict-20261217-080910.md"));
    SyncResult conflictResult = serviceB.runSync(conflictPlan);
    QVERIFY2(conflictResult.ok, qPrintable(conflictResult.error));
    QCOMPARE(conflictResult.conflictCopies, 1);
    QCOMPARE(readText(wsB + QStringLiteral("/note.md")), QStringLiteral("B from B"));
    QCOMPARE(readText(wsB + QStringLiteral("/note.conflict-20261217-080910.md")),
             QStringLiteral("A from A"));
    QCOMPARE(server.fileData(QStringLiteral("note.md")), QByteArrayLiteral("B from B"));
    QCOMPARE(server.fileData(QStringLiteral("note.conflict-20261217-080910.md")),
             QByteArrayLiteral("A from A"));

    // 401 认证失败
    {
        MiniWebDavServer authServer;
        QVERIFY(authServer.start());
        authServer.seedDir(QString());
        authServer.setCredentials(QStringLiteral("bob"), QStringLiteral("SecretPass42"));
        const QString ws = dir.filePath(QStringLiteral("wsErr"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = baseCfg;
        cfg.localDir = ws;
        cfg.webdavUrl = authServer.baseUrl();
        cfg.webdavUsername = QStringLiteral("bob");
        cfg.webdavPassword = QStringLiteral("WrongPass42");
        SyncService service(cfg);
        QString detail;
        QVERIFY(!service.testConnection(&detail));
        QVERIFY2(detail.contains(QStringLiteral("401")) || detail.contains(QStringLiteral("认证失败")),
                 qPrintable(detail));
        QVERIFY(!detail.contains(QStringLiteral("WrongPass42")));
        QVERIFY(!detail.contains(QStringLiteral("SecretPass42")));
    }

    // 404 映射
    {
        MiniWebDavServer notFoundServer;
        QVERIFY(notFoundServer.start());
        notFoundServer.seedDir(QString());
        notFoundServer.setForceStatus(404);
        const QString ws = dir.filePath(QStringLiteral("ws404"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = baseCfg;
        cfg.localDir = ws;
        cfg.webdavUrl = notFoundServer.baseUrl();
        SyncService service(cfg);
        QString detail;
        QVERIFY(!service.testConnection(&detail));
        QVERIFY2(detail.contains(QStringLiteral("404")) || detail.contains(QStringLiteral("不存在")),
                 qPrintable(detail));
    }

    // 507 上传失败（逐文件错误收集）
    {
        const QString ws = dir.filePath(QStringLiteral("ws507"));
        QVERIFY(QDir().mkpath(ws));
        QVERIFY(writeText(ws + QStringLiteral("/f.md"), QStringLiteral("data")));
        SyncSettings cfg = cfgA;
        cfg.localDir = ws;
        cfg.direction = SyncDirection::Backup;
        SyncService service(cfg);
        server.setForcePutStatus(507);
        SyncPlan plan = service.preparePlan();
        QVERIFY2(plan.ok, qPrintable(plan.error));
        SyncResult result = service.runSync(plan);
        server.setForcePutStatus(0);
        QVERIFY(!result.ok);
        QVERIFY(result.failed >= 1);
        QVERIFY2(result.error.contains(QStringLiteral("507"))
                     || result.error.contains(QStringLiteral("空间不足")),
                 qPrintable(result.error));
        QVERIFY(!result.issues.isEmpty());
    }

    // 超时（模拟服务器挂起不响应）
    {
        MiniWebDavServer hangServer;
        QVERIFY(hangServer.start());
        hangServer.seedDir(QString());
        hangServer.setHang(true);
        const QString ws = dir.filePath(QStringLiteral("wsTimeout"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = baseCfg;
        cfg.localDir = ws;
        cfg.webdavUrl = hangServer.baseUrl();
        cfg.timeoutMs = 250;
        SyncService service(cfg);
        QString detail;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!service.testConnection(&detail));
        QVERIFY(timer.elapsed() < 4000);
        QVERIFY2(detail.contains(QStringLiteral("超时")), qPrintable(detail));
        SyncPlan plan = service.preparePlan();
        QVERIFY(!plan.ok);
        QVERIFY(plan.error.contains(QStringLiteral("超时")));
    }

    // 响应大小上限
    {
        const QString ws = dir.filePath(QStringLiteral("wsCap"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = cfgA;
        cfg.localDir = ws;
        cfg.direction = SyncDirection::Backup;
        cfg.maxResponseBytes = 32;
        SyncService service(cfg);
        QString detail;
        QVERIFY(!service.testConnection(&detail));
        QVERIFY2(detail.contains(QStringLiteral("大小上限")), qPrintable(detail));
    }

    // 网络连接失败（本机未监听端口，不访问外网）
    {
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const quint16 unusedPort = probe.serverPort();
        probe.close();
        const QString ws = dir.filePath(QStringLiteral("wsNet"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = baseCfg;
        cfg.localDir = ws;
        cfg.webdavUrl = QStringLiteral("http://127.0.0.1:%1/dav").arg(unusedPort);
        cfg.timeoutMs = 2000;
        SyncService service(cfg);
        QString detail;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!service.testConnection(&detail));
        QVERIFY(timer.elapsed() < 4000);
        QVERIFY2(detail.contains(QStringLiteral("无法连接"))
                     || detail.contains(QStringLiteral("网络")),
                 qPrintable(detail));
    }

    // 重定向：拒绝跨源，同源重定向超过上限报错
    {
        MiniWebDavServer redirectServer;
        QVERIFY(redirectServer.start());
        redirectServer.seedDir(QString());
        const QString ws = dir.filePath(QStringLiteral("wsRedirect"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = baseCfg;
        cfg.localDir = ws;
        cfg.webdavUrl = redirectServer.baseUrl();
        redirectServer.setRedirect(302, QStringLiteral("https://example.com/dav/"));
        SyncService crossService(cfg);
        QString detail;
        QVERIFY(!crossService.testConnection(&detail));
        QVERIFY2(detail.contains(QStringLiteral("跨源")), qPrintable(detail));
        redirectServer.setRedirect(302, redirectServer.baseUrl() + QStringLiteral("/"));
        SyncService loopService(cfg);
        QVERIFY(!loopService.testConnection(&detail));
        QVERIFY2(detail.contains(QStringLiteral("重定向次数过多")), qPrintable(detail));
        redirectServer.setRedirect(0, QString());
    }

    // 请求挂起时取消（轮询取消并 abort）
    {
        MiniWebDavServer cancelServer;
        QVERIFY(cancelServer.start());
        cancelServer.seedDir(QString());
        cancelServer.setHang(true);
        const QString ws = dir.filePath(QStringLiteral("wsCancel"));
        QVERIFY(QDir().mkpath(ws));
        SyncSettings cfg = baseCfg;
        cfg.localDir = ws;
        cfg.webdavUrl = cancelServer.baseUrl();
        cfg.timeoutMs = 5000;
        SyncService service(cfg);
        QTimer::singleShot(120, [&service]() { service.requestCancel(); });
        QString detail;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!service.testConnection(&detail));
        QVERIFY(timer.elapsed() < 3000);
        QVERIFY2(detail.contains(QStringLiteral("取消")), qPrintable(detail));
    }
}

void SyncTests::gitBackendCommitPush()
{
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        QSKIP("系统未安装 git，跳过 Git 后端测试");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString repo = dir.filePath(QStringLiteral("repo"));
    const QString bare = dir.filePath(QStringLiteral("bare.git"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("parent"))));
    const CmdResult bareInit = runCmd(QStringLiteral("git"),
                                      {QStringLiteral("init"), QStringLiteral("--bare"),
                                       QStringLiteral("-b"), QStringLiteral("main"), bare});
    QVERIFY2(bareInit.ok, qPrintable(bareInit.err));

    QVERIFY(writeText(ws + QStringLiteral("/README.md"), QStringLiteral("# Hi")));
    QVERIFY(writeText(ws + QStringLiteral("/docs/笔记 一.md"), QStringLiteral("内容")));
    QVERIFY(writeBytes(ws + QStringLiteral("/img/pic.png"), QByteArray("pngdata", 7)));

    SyncSettings cfg;
    cfg.localDir = ws;
    cfg.targetType = SyncTargetType::Git;
    cfg.gitRepoDir = repo;
    cfg.gitRemoteUrl = bare;
    cfg.gitBranch = QStringLiteral("main");
    cfg.gitPush = true;
    cfg.gitPullRebase = false;
    cfg.direction = SyncDirection::Backup;
    SyncService service(cfg);
    const QDateTime fixedTime(QDate(2026, 12, 17), QTime(10, 11, 12), Qt::UTC);
    service.setClock([fixedTime]() { return fixedTime; });

    QString detail;
    QVERIFY2(service.testConnection(&detail), qPrintable(detail));
    QVERIFY(detail.contains(QStringLiteral("Git")));

    SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QCOMPARE(plan.items.size(), 3);
    SyncResult result = service.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.uploaded, 3);
    QVERIFY(result.gitCommitted);
    QVERIFY(result.gitPushed);
    QVERIFY(!result.gitCommitHash.isEmpty());
    QCOMPARE(readText(repo + QStringLiteral("/docs/笔记 一.md")), QStringLiteral("内容"));
    QCOMPARE(gitEnvValue(repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--pretty=%s")}),
             QStringLiteral("QingMo sync 2026-12-17T10:11:12Z"));
    QCOMPARE(gitEnvValue(repo, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
                                QStringLiteral("HEAD")}),
             QStringLiteral("main"));
    QCOMPARE(gitEnvValue(repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--pretty=%an <%ae>")}),
             QStringLiteral("QingMo <qingmo@localhost>"));
    QCOMPARE(gitEnvValue(repo, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                                QStringLiteral("HEAD")}),
             QStringLiteral("1"));
    const CmdResult showBare = runCmd(QStringLiteral("git"),
                                      {QStringLiteral("--git-dir=") + bare, QStringLiteral("show"),
                                       QStringLiteral("main:docs/笔记 一.md")});
    QVERIFY2(showBare.ok, qPrintable(showBare.err));
    QCOMPARE(showBare.out, QStringLiteral("内容"));
    const QString tracked = gitEnvValue(repo, {QStringLiteral("ls-files")});
    QVERIFY(!tracked.contains(QStringLiteral(".qingmo-sync-manifest.json")));

    // 无变化不提交
    SyncPlan steady = service.preparePlan();
    QVERIFY2(steady.ok, qPrintable(steady.error));
    QVERIFY(steady.items.isEmpty());
    SyncResult steadyResult = service.runSync(steady);
    QVERIFY2(steadyResult.ok, qPrintable(steadyResult.error));
    QVERIFY(!steadyResult.gitCommitted);
    QCOMPARE(gitEnvValue(repo, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                                QStringLiteral("HEAD")}),
             QStringLiteral("1"));

    // 修改后产生新提交并推送
    QVERIFY(writeText(ws + QStringLiteral("/README.md"), QStringLiteral("# Hi v2")));
    SyncPlan change = service.preparePlan();
    QVERIFY2(change.ok, qPrintable(change.error));
    QCOMPARE(change.items.size(), 1);
    SyncResult changeResult = service.runSync(change);
    QVERIFY2(changeResult.ok, qPrintable(changeResult.error));
    QVERIFY(changeResult.gitCommitted);
    QVERIFY(changeResult.gitPushed);
    QCOMPARE(gitEnvValue(repo, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                                QStringLiteral("HEAD")}),
             QStringLiteral("2"));
    const CmdResult showBare2 = runCmd(QStringLiteral("git"),
                                       {QStringLiteral("--git-dir=") + bare, QStringLiteral("show"),
                                        QStringLiteral("main:README.md")});
    QVERIFY2(showBare2.ok, qPrintable(showBare2.err));
    QCOMPARE(showBare2.out, QStringLiteral("# Hi v2"));
}

void SyncTests::gitWorkspaceMode()
{
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        QSKIP("系统未安装 git，跳过 Git 后端测试");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(writeText(ws + QStringLiteral("/a.md"), QStringLiteral("a1")));
    QVERIFY(writeBytes(ws + QStringLiteral("/b.png"), QByteArray("png", 3)));
    QVERIFY(writeText(ws + QStringLiteral("/.hidden.md"), QStringLiteral("hidden")));
    QVERIFY(writeText(ws + QStringLiteral("/temp.tmp"), QStringLiteral("tmp")));

    SyncSettings cfg;
    cfg.localDir = ws;
    cfg.targetType = SyncTargetType::Git;
    cfg.gitRepoDir.clear(); // 工作区自身作为仓库
    cfg.gitBranch = QStringLiteral("main");
    cfg.gitPush = false;
    cfg.direction = SyncDirection::Backup;
    SyncService service(cfg);
    QString detail;
    QVERIFY2(service.testConnection(&detail), qPrintable(detail));

    SyncPlan plan = service.preparePlan();
    QVERIFY2(plan.ok, qPrintable(plan.error));
    QVERIFY(plan.items.isEmpty());
    QCOMPARE(plan.unchanged, 2);
    SyncResult result = service.runSync(plan);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(result.gitCommitted);
    QVERIFY(QFileInfo::exists(ws + QStringLiteral("/.git")));
    const QString tracked = gitEnvValue(ws, {QStringLiteral("ls-files")});
    QVERIFY(tracked.contains(QStringLiteral("a.md")));
    QVERIFY(tracked.contains(QStringLiteral("b.png")));
    QVERIFY(!tracked.contains(QStringLiteral(".hidden.md")));
    QVERIFY(!tracked.contains(QStringLiteral("temp.tmp")));
    QVERIFY(!tracked.contains(QStringLiteral(".qingmo-sync-manifest.json")));
    QCOMPARE(gitEnvValue(ws, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                              QStringLiteral("HEAD")}),
             QStringLiteral("1"));
    QCOMPARE(gitEnvValue(ws, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
                              QStringLiteral("HEAD")}),
             QStringLiteral("main"));

    // 无变化不提交
    SyncResult second = service.runSync();
    QVERIFY2(second.ok, qPrintable(second.error));
    QVERIFY(!second.gitCommitted);
    QCOMPARE(gitEnvValue(ws, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                              QStringLiteral("HEAD")}),
             QStringLiteral("1"));

    // 修改后重新提交
    QVERIFY(writeText(ws + QStringLiteral("/a.md"), QStringLiteral("a2")));
    SyncResult third = service.runSync();
    QVERIFY2(third.ok, qPrintable(third.error));
    QVERIFY(third.gitCommitted);
    QCOMPARE(gitEnvValue(ws, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                              QStringLiteral("HEAD")}),
             QStringLiteral("2"));
    QCOMPARE(gitEnvValue(ws, {QStringLiteral("show"), QStringLiteral("HEAD:a.md")}),
             QStringLiteral("a2"));
}

void SyncTests::gitPullRebaseOptional()
{
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        QSKIP("系统未安装 git，跳过 Git 后端测试");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsA = dir.filePath(QStringLiteral("wsA"));
    const QString wsB = dir.filePath(QStringLiteral("wsB"));
    const QString repoA = dir.filePath(QStringLiteral("repoA"));
    const QString repoB = dir.filePath(QStringLiteral("repoB"));
    const QString bare = dir.filePath(QStringLiteral("bare.git"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));
    const CmdResult bareInit = runCmd(QStringLiteral("git"),
                                      {QStringLiteral("init"), QStringLiteral("--bare"),
                                       QStringLiteral("-b"), QStringLiteral("main"), bare});
    QVERIFY2(bareInit.ok, qPrintable(bareInit.err));

    QVERIFY(writeText(wsA + QStringLiteral("/来自A.md"), QStringLiteral("A 内容")));
    QVERIFY(writeText(wsA + QStringLiteral("/docs/说明.md"), QStringLiteral("说明")));
    SyncSettings cfgA;
    cfgA.localDir = wsA;
    cfgA.targetType = SyncTargetType::Git;
    cfgA.gitRepoDir = repoA;
    cfgA.gitRemoteUrl = bare;
    cfgA.gitBranch = QStringLiteral("main");
    cfgA.gitPush = true;
    cfgA.direction = SyncDirection::Backup;
    SyncService serviceA(cfgA);
    const SyncResult ra = serviceA.runSync();
    QVERIFY2(ra.ok, qPrintable(ra.error));
    QVERIFY(ra.gitPushed);

    SyncSettings cfgB;
    cfgB.localDir = wsB;
    cfgB.targetType = SyncTargetType::Git;
    cfgB.gitRepoDir = repoB;
    cfgB.gitRemoteUrl = bare;
    cfgB.gitBranch = QStringLiteral("main");
    cfgB.direction = SyncDirection::TwoWay;
    cfgB.gitPullRebase = true;
    cfgB.gitPush = false;
    SyncService serviceB(cfgB);
    const SyncPlan planB = serviceB.preparePlan();
    QVERIFY2(planB.ok, qPrintable(planB.error));
    QCOMPARE(planB.items.size(), 2);
    for (const SyncPlanItem& item : planB.items) {
        QCOMPARE(item.action, SyncActionType::Download);
        QVERIFY(item.isNew);
    }
    const SyncResult rb = serviceB.runSync(planB);
    QVERIFY2(rb.ok, qPrintable(rb.error));
    QCOMPARE(rb.downloaded, 2);
    QCOMPARE(readText(wsB + QStringLiteral("/来自A.md")), QStringLiteral("A 内容"));
    QCOMPARE(readText(wsB + QStringLiteral("/docs/说明.md")), QStringLiteral("说明"));
    QVERIFY(QFileInfo::exists(repoB + QStringLiteral("/.git")));
}

void SyncTests::gitMissingExecutableError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(writeText(ws + QStringLiteral("/a.md"), QStringLiteral("a")));
    SyncSettings cfg;
    cfg.localDir = ws;
    cfg.targetType = SyncTargetType::Git;
    cfg.gitExecutable = QStringLiteral("/nonexistent/qingmo-git-binary");
    cfg.gitBranch = QStringLiteral("main");
    SyncService service(cfg);
    QString detail;
    QVERIFY(!service.testConnection(&detail));
    QVERIFY2(detail.contains(QStringLiteral("Git")) || detail.contains(QStringLiteral("git")),
             qPrintable(detail));
    SyncPlan plan = service.preparePlan();
    QVERIFY(!plan.ok);
    QVERIFY(plan.error.contains(QStringLiteral("Git")));
    SyncResult result = service.runSync();
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    QVERIFY(result.error.contains(QStringLiteral("Git")));

#ifndef Q_OS_WIN
    // Git 命令超时：使用挂起脚本验证超时与中文错误
    const QString slowScript = dir.filePath(QStringLiteral("slow-git.sh"));
    QVERIFY(writeText(slowScript, QStringLiteral("#!/bin/sh\nexec sleep 3\n")));
    QVERIFY(QFile::setPermissions(slowScript,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                      | QFileDevice::ExeOwner));
    SyncSettings slowCfg = cfg;
    slowCfg.gitExecutable = slowScript;
    slowCfg.timeoutMs = 200;
    SyncService slowService(slowCfg);
    QString slowDetail;
    QElapsedTimer timer;
    timer.start();
    QVERIFY(!slowService.testConnection(&slowDetail));
    QVERIFY(timer.elapsed() < 2500);
    QVERIFY2(slowDetail.contains(QStringLiteral("超时")), qPrintable(slowDetail));
#endif
}

void SyncTests::dialogValidationAndPersistence()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString target = dir.filePath(QStringLiteral("target"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(target));

    SyncManagerDialog dlg(makeTheme(ThemeKind::Light));
    QCOMPARE(dlg.objectName(), QStringLiteral("SyncManagerDialog"));
    QVERIFY(dlg.minimumWidth() >= 640);
    QVERIFY(dlg.minimumHeight() >= 440);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));

    const QStringList requiredObjects = {
        QStringLiteral("SyncLocalDirEdit"),       QStringLiteral("SyncBrowseLocalButton"),
        QStringLiteral("SyncTargetTypeCombo"),    QStringLiteral("SyncDirectionCombo"),
        QStringLiteral("SyncLocalTargetEdit"),    QStringLiteral("SyncBrowseTargetButton"),
        QStringLiteral("SyncWebdavUrlEdit"),      QStringLiteral("SyncWebdavUserEdit"),
        QStringLiteral("SyncWebdavPasswordEdit"), QStringLiteral("SyncShowPasswordCheck"),
        QStringLiteral("SyncGitRemoteEdit"),      QStringLiteral("SyncGitBranchEdit"),
        QStringLiteral("SyncGitStrategyCombo"),   QStringLiteral("SyncGitRepoDirEdit"),
        QStringLiteral("SyncGitPullCheck"),       QStringLiteral("SyncGitPushCheck"),
        QStringLiteral("SyncConflictPolicyCombo"), QStringLiteral("SyncAssetsCheck"),
        QStringLiteral("SyncPropagateDeletionsCheck"), QStringLiteral("SyncMaxFileSizeSpin"),
        QStringLiteral("SyncMaxFileCountSpin"),   QStringLiteral("SyncTestConnectionButton"),
        QStringLiteral("SyncPreviewButton"),      QStringLiteral("SyncStartButton"),
        QStringLiteral("SyncCancelButton"),       QStringLiteral("SyncCloseButton"),
        QStringLiteral("SyncPlanList"),           QStringLiteral("SyncProgressBar"),
        QStringLiteral("SyncStatusLabel"),        QStringLiteral("SyncSummaryLabel"),
        QStringLiteral("SyncErrorBanner"),        QStringLiteral("SyncErrorLabel"),
        QStringLiteral("SyncPlanEmptyLabel")};
    for (const QString& name : requiredObjects) {
        QWidget* widget = dlg.findChild<QWidget*>(name);
        QVERIFY2(widget != nullptr, qPrintable(QStringLiteral("缺少控件：") + name));
        if (!name.endsWith(QStringLiteral("Label")) && !name.endsWith(QStringLiteral("Banner"))
            && name != QStringLiteral("SyncPlanList") && name != QStringLiteral("SyncProgressBar")) {
            QVERIFY2(!widget->accessibleName().isEmpty(),
                     qPrintable(QStringLiteral("缺少 accessibleName：") + name));
            QVERIFY2(!widget->toolTip().isEmpty(),
                     qPrintable(QStringLiteral("缺少 toolTip：") + name));
        }
    }

    // 空配置校验 + 同步触发错误条
    QString err;
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("本地目录")));
    QSignalSpy syncSpy(&dlg, SIGNAL(syncFinished(bool, QString)));
    QTest::mouseClick(dlg.findChild<QPushButton*>(QStringLiteral("SyncStartButton")),
                      Qt::LeftButton);
    QCOMPARE(syncSpy.count(), 1);
    QCOMPARE(syncSpy.at(0).at(0).toBool(), false);
    QVERIFY(dlg.errorText().contains(QStringLiteral("本地目录")));
    QVERIFY(dlg.findChild<QFrame*>(QStringLiteral("SyncErrorBanner"))->isVisible());
    QVERIFY(!dlg.isBusy());

    // 本地路径校验
    QLineEdit* localEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalDirEdit"));
    QLineEdit* targetEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalTargetEdit"));
    QComboBox* targetCombo = dlg.findChild<QComboBox*>(QStringLiteral("SyncTargetTypeCombo"));
    localEdit->setText(ws);
    targetEdit->setText(dir.filePath(QStringLiteral("missing-target")));
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("目标文件夹不存在")));
    targetEdit->setText(target);
    QVERIFY2(dlg.validateConfig(&err), qPrintable(err));
    targetEdit->setText(ws);
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("相同")));

    // WebDAV URL 校验（scheme / 内嵌凭据）
    targetCombo->setCurrentIndex(targetCombo->findData(static_cast<int>(SyncTargetType::WebDav)));
    QLineEdit* urlEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncWebdavUrlEdit"));
    QLineEdit* userEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncWebdavUserEdit"));
    QLineEdit* passEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncWebdavPasswordEdit"));
    QCheckBox* showPass = dlg.findChild<QCheckBox*>(QStringLiteral("SyncShowPasswordCheck"));
    QCOMPARE(passEdit->echoMode(), QLineEdit::Password);
    showPass->setChecked(true);
    QCOMPARE(passEdit->echoMode(), QLineEdit::Normal);
    showPass->setChecked(false);
    QCOMPARE(passEdit->echoMode(), QLineEdit::Password);
    urlEdit->setText(QStringLiteral("ftp://example.com/dav"));
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("http")));
    urlEdit->setText(QStringLiteral("https://user:pass@example.com/dav"));
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("用户名")) || err.contains(QStringLiteral("密码")));
    urlEdit->setText(QStringLiteral("ftp://example.com/dav"));
    QSignalSpy testSpy(&dlg, SIGNAL(connectionTestFinished(bool, QString)));
    QTest::mouseClick(dlg.findChild<QPushButton*>(QStringLiteral("SyncTestConnectionButton")),
                      Qt::LeftButton);
    QCOMPARE(testSpy.count(), 1);
    QCOMPARE(testSpy.at(0).at(0).toBool(), false);
    QVERIFY(dlg.errorText().contains(QStringLiteral("http")));
    urlEdit->setText(QStringLiteral("https://example.com/dav"));
    userEdit->setText(QStringLiteral("alice"));
    passEdit->setText(QStringLiteral("TopSecret-Pass-42"));
    QVERIFY2(dlg.validateConfig(&err), qPrintable(err));

    // Git 校验
    targetCombo->setCurrentIndex(targetCombo->findData(static_cast<int>(SyncTargetType::Git)));
    QLineEdit* branchEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncGitBranchEdit"));
    QLineEdit* gitRemote = dlg.findChild<QLineEdit*>(QStringLiteral("SyncGitRemoteEdit"));
    QCheckBox* gitPush = dlg.findChild<QCheckBox*>(QStringLiteral("SyncGitPushCheck"));
    QCheckBox* gitPull = dlg.findChild<QCheckBox*>(QStringLiteral("SyncGitPullCheck"));
    branchEdit->setText(QStringLiteral("bad..branch"));
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("分支")));
    branchEdit->setText(QStringLiteral("main"));
    gitPush->setChecked(true);
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("远端")));
    gitPush->setChecked(false);
    gitPull->setChecked(true);
    QVERIFY(!dlg.validateConfig(&err));
    QVERIFY(err.contains(QStringLiteral("远端")));
    gitPull->setChecked(false);
    QVERIFY2(dlg.validateConfig(&err), qPrintable(err));

    // QSettings 往返（密码不落盘）
    SyncSettings cfg = dlg.config();
    cfg.localDir = ws;
    cfg.targetType = SyncTargetType::WebDav;
    cfg.direction = SyncDirection::TwoWay;
    cfg.localTargetDir = target;
    cfg.webdavUrl = QStringLiteral("https://example.com/dav");
    cfg.webdavUsername = QStringLiteral("alice");
    cfg.webdavPassword = QStringLiteral("TopSecret-Pass-42");
    cfg.gitRemoteUrl = QStringLiteral("git@example.com:user/repo.git");
    cfg.gitBranch = QStringLiteral("dev");
    cfg.gitRepoDir = dir.filePath(QStringLiteral("repo-dir"));
    cfg.gitPullRebase = true;
    cfg.gitPush = false;
    cfg.conflictPolicy = ConflictPolicy::RenameConflictCopy;
    cfg.propagateDeletions = true;
    cfg.syncAssets = false;
    cfg.maxFileSize = 12 * kMiB;
    cfg.maxFileCount = 321;
    dlg.setConfig(cfg);
    QVERIFY(QDir().mkpath(cfg.gitRepoDir));

    const QString iniPath = dir.filePath(QStringLiteral("sync.ini"));
    {
        QSettings settings(iniPath, QSettings::IniFormat);
        settings.setValue(QStringLiteral("sync/webdavPassword"), QStringLiteral("legacy-secret"));
        settings.sync();
        dlg.saveConfig(&settings);
    }
    const QByteArray iniRaw = readBytes(iniPath);
    QVERIFY(!iniRaw.contains("TopSecret-Pass-42"));
    QVERIFY(!iniRaw.contains("legacy-secret"));
    {
        QSettings settings(iniPath, QSettings::IniFormat);
        const QStringList keys = settings.allKeys();
        for (const QString& key : keys) {
            QVERIFY2(!key.contains(QStringLiteral("Password")), qPrintable(key));
        }
    }
    SyncManagerDialog dlg2(makeTheme(ThemeKind::Dark));
    dlg2.findChild<QLineEdit*>(QStringLiteral("SyncWebdavPasswordEdit"))
        ->setText(QStringLiteral("stale-password"));
    {
        QSettings settings(iniPath, QSettings::IniFormat);
        dlg2.loadConfig(&settings);
    }
    const SyncSettings loaded = dlg2.config();
    QCOMPARE(loaded.localDir, cfg.localDir);
    QCOMPARE(loaded.targetType, SyncTargetType::WebDav);
    QCOMPARE(loaded.direction, SyncDirection::TwoWay);
    QCOMPARE(loaded.localTargetDir, target);
    QCOMPARE(loaded.webdavUrl, cfg.webdavUrl);
    QCOMPARE(loaded.webdavUsername, cfg.webdavUsername);
    QVERIFY(loaded.webdavPassword.isEmpty());
    QCOMPARE(loaded.gitRemoteUrl, cfg.gitRemoteUrl);
    QCOMPARE(loaded.gitBranch, cfg.gitBranch);
    QCOMPARE(loaded.gitRepoDir, cfg.gitRepoDir);
    QVERIFY(loaded.gitPullRebase);
    QVERIFY(!loaded.gitPush);
    QCOMPARE(loaded.conflictPolicy, ConflictPolicy::RenameConflictCopy);
    QVERIFY(loaded.propagateDeletions);
    QVERIFY(!loaded.syncAssets);
    QCOMPARE(loaded.maxFileSize, 12 * kMiB);
    QCOMPARE(loaded.maxFileCount, 321);

    // 目标类型切换：仅当前页面可见（不预留隐藏页面高度）
    QComboBox* combo2 = dlg2.findChild<QComboBox*>(QStringLiteral("SyncTargetTypeCombo"));
    QWidget* localPage2 = dlg2.findChild<QWidget*>(QStringLiteral("SyncLocalTargetPage"));
    QWidget* webdavPage2 = dlg2.findChild<QWidget*>(QStringLiteral("SyncWebdavPage"));
    QWidget* gitPage2 = dlg2.findChild<QWidget*>(QStringLiteral("SyncGitPage"));
    QVERIFY(combo2 && localPage2 && webdavPage2 && gitPage2);
    combo2->setCurrentIndex(combo2->findData(static_cast<int>(SyncTargetType::Git)));
    QVERIFY(!gitPage2->isHidden());
    QVERIFY(localPage2->isHidden());
    QVERIFY(webdavPage2->isHidden());
    combo2->setCurrentIndex(combo2->findData(static_cast<int>(SyncTargetType::WebDav)));
    QVERIFY(!webdavPage2->isHidden());
    QVERIFY(gitPage2->isHidden());
    combo2->setCurrentIndex(combo2->findData(static_cast<int>(SyncTargetType::LocalDirectory)));
    QVERIFY(!localPage2->isHidden());
    QVERIFY(webdavPage2->isHidden());
    QVERIFY(gitPage2->isHidden());

    // 关闭按钮
    QSignalSpy rejected(&dlg2, SIGNAL(rejected()));
    QTest::mouseClick(dlg2.findChild<QPushButton*>(QStringLiteral("SyncCloseButton")),
                      Qt::LeftButton);
    QCOMPARE(rejected.count(), 1);
}

void SyncTests::dialogLocalSyncWorkflow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString target = dir.filePath(QStringLiteral("target"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(target));
    QVERIFY(writeText(ws + QStringLiteral("/alpha.md"), QStringLiteral("alpha-1")));
    QVERIFY(writeText(ws + QStringLiteral("/docs/说明 文档.md"), QStringLiteral("说明内容")));
    QVERIFY(writeBytes(ws + QStringLiteral("/assets/logo.png"), QByteArray("png-bytes", 9)));

    SyncManagerDialog dlg(makeTheme(ThemeKind::Light));
    dlg.setWorkspacePath(ws);
    dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalTargetEdit"))->setText(target);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QCOMPARE(dlg.workspacePath(), QDir::cleanPath(ws));

    QPushButton* testBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncTestConnectionButton"));
    QPushButton* previewBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncPreviewButton"));
    QPushButton* startBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncStartButton"));
    QTreeWidget* planList = dlg.planList();
    QProgressBar* progress = dlg.progressBar();
    QVERIFY(testBtn && previewBtn && startBtn && planList && progress);

    // 测试连接
    QSignalSpy testSpy(&dlg, SIGNAL(connectionTestFinished(bool, QString)));
    QTest::mouseClick(testBtn, Qt::LeftButton);
    QVERIFY(testSpy.wait(5000));
    QCOMPARE(testSpy.at(0).at(0).toBool(), true);
    QVERIFY(dlg.statusText().contains(QStringLiteral("连接成功")));
    QVERIFY(!dlg.isBusy());

    // 预览差异
    QSignalSpy previewSpy(&dlg, SIGNAL(previewFinished(bool)));
    QSignalSpy progressSpy(&dlg, SIGNAL(progressChanged(int, int)));
    QTest::mouseClick(previewBtn, Qt::LeftButton);
    QVERIFY(previewSpy.wait(5000));
    QCOMPARE(previewSpy.at(0).at(0).toBool(), true);
    QVERIFY(!dlg.isBusy());
    QCOMPARE(dlg.lastPlan().items.size(), 3);
    QCOMPARE(planList->topLevelItemCount(), 3);
    QVERIFY(dlg.statusText().contains(QStringLiteral("生成")));
    QVERIFY(dlg.findChild<QLabel*>(QStringLiteral("SyncPlanCountLabel"))->text().contains(QStringLiteral("3")));
    QVERIFY(dlg.findChild<QLabel*>(QStringLiteral("SyncSummaryLabel"))->text().contains(QStringLiteral("计划 3")));

    // 开始同步
    QSignalSpy syncSpy(&dlg, SIGNAL(syncFinished(bool, QString)));
    QTest::mouseClick(startBtn, Qt::LeftButton);
    QVERIFY(syncSpy.wait(5000));
    QCOMPARE(syncSpy.at(0).at(0).toBool(), true);
    QVERIFY2(dlg.lastResult().ok, qPrintable(dlg.lastResult().error));
    QCOMPARE(dlg.lastResult().uploaded, 3);
    QCOMPARE(dlg.lastResult().added, 3);
    QCOMPARE(dlg.lastResult().failed, 0);
    QVERIFY(QFileInfo::exists(target + QStringLiteral("/alpha.md")));
    QVERIFY(QFileInfo::exists(target + QStringLiteral("/docs/说明 文档.md")));
    QVERIFY(QFileInfo::exists(target + QStringLiteral("/assets/logo.png")));
    QCOMPARE(progress->value(), 100);
    QString summary = dlg.findChild<QLabel*>(QStringLiteral("SyncSummaryLabel"))->text();
    QVERIFY(summary.contains(QStringLiteral("新增 3")));
    QVERIFY(summary.contains(QStringLiteral("失败 0")));
    QVERIFY(dlg.statusText().contains(QStringLiteral("同步完成")));
    QCOMPARE(planList->topLevelItemCount(), 3);
    QVERIFY(!progressSpy.isEmpty());

    // 无变化预览：显示空态提示
    QTest::mouseClick(previewBtn, Qt::LeftButton);
    QVERIFY(previewSpy.wait(5000));
    QCOMPARE(previewSpy.at(previewSpy.count() - 1).at(0).toBool(), true);
    QVERIFY(dlg.lastPlan().items.isEmpty());
    QLabel* emptyLabel = dlg.findChild<QLabel*>(QStringLiteral("SyncPlanEmptyLabel"));
    QVERIFY(emptyLabel != nullptr);
    QVERIFY(emptyLabel->isVisible());
    QVERIFY(emptyLabel->text().contains(QStringLiteral("一致"))
            || emptyLabel->text().contains(QStringLiteral("没有")));
    QVERIFY(dlg.findChild<QLabel*>(QStringLiteral("SyncPlanCountLabel"))
                ->text()
                .contains(QStringLiteral("0")));

    // 修改后增量同步
    QVERIFY(writeText(ws + QStringLiteral("/alpha.md"), QStringLiteral("alpha-2")));
    QTest::mouseClick(previewBtn, Qt::LeftButton);
    QVERIFY(previewSpy.wait(5000));
    QCOMPARE(dlg.lastPlan().items.size(), 1);
    QVERIFY(dlg.lastPlan().items.first().reason.contains(QStringLiteral("更新")));
    QTest::mouseClick(startBtn, Qt::LeftButton);
    QVERIFY(syncSpy.wait(5000));
    QCOMPARE(dlg.lastResult().uploaded, 1);
    QCOMPARE(dlg.lastResult().updated, 1);
    QCOMPARE(dlg.lastResult().added, 0);
    QCOMPARE(readText(target + QStringLiteral("/alpha.md")), QStringLiteral("alpha-2"));

    // 双向同步 + 冲突副本策略
    QComboBox* directionCombo = dlg.findChild<QComboBox*>(QStringLiteral("SyncDirectionCombo"));
    QComboBox* conflictCombo = dlg.findChild<QComboBox*>(QStringLiteral("SyncConflictPolicyCombo"));
    directionCombo->setCurrentIndex(directionCombo->findData(static_cast<int>(SyncDirection::TwoWay)));
    conflictCombo->setCurrentIndex(
        conflictCombo->findData(static_cast<int>(ConflictPolicy::RenameConflictCopy)));
    QVERIFY(writeText(ws + QStringLiteral("/alpha.md"), QStringLiteral("local-edit")));
    QVERIFY(writeText(target + QStringLiteral("/alpha.md"), QStringLiteral("remote-edit")));
    QTest::mouseClick(previewBtn, Qt::LeftButton);
    QVERIFY(previewSpy.wait(5000));
    QCOMPARE(dlg.lastPlan().items.size(), 1);
    QCOMPARE(dlg.lastPlan().items.first().action, SyncActionType::ConflictCopy);
    QCOMPARE(planList->topLevelItemCount(), 1);
    QVERIFY(planList->topLevelItem(0)->text(1).contains(QStringLiteral("冲突副本")));
    QTest::mouseClick(startBtn, Qt::LeftButton);
    QVERIFY(syncSpy.wait(5000));
    QVERIFY2(dlg.lastResult().ok, qPrintable(dlg.lastResult().error));
    QCOMPARE(dlg.lastResult().conflictCopies, 1);
    summary = dlg.findChild<QLabel*>(QStringLiteral("SyncSummaryLabel"))->text();
    QVERIFY(summary.contains(QStringLiteral("冲突副本 1")));
    const QString wsCopy = findSingleFile(ws, {QStringLiteral("alpha.conflict-*.md")});
    const QString targetCopy = findSingleFile(target, {QStringLiteral("alpha.conflict-*.md")});
    QVERIFY(!wsCopy.isEmpty());
    QVERIFY(!targetCopy.isEmpty());
    QCOMPARE(readText(wsCopy), QStringLiteral("remote-edit"));
    QCOMPARE(readText(targetCopy), QStringLiteral("remote-edit"));
    QCOMPARE(readText(ws + QStringLiteral("/alpha.md")), QStringLiteral("local-edit"));
    QCOMPARE(readText(target + QStringLiteral("/alpha.md")), QStringLiteral("local-edit"));

    // 内联错误：目标缺失时点击开始同步立即校验失败
    QLineEdit* targetEdit = dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalTargetEdit"));
    targetEdit->setText(dir.filePath(QStringLiteral("gone-target")));
    const int syncCountBefore = syncSpy.count();
    QTest::mouseClick(startBtn, Qt::LeftButton);
    QCOMPARE(syncSpy.count(), syncCountBefore + 1); // 同步失败信号立即发出（无异步启动）
    QCOMPARE(syncSpy.at(syncCountBefore).at(0).toBool(), false);
    QVERIFY(dlg.errorText().contains(QStringLiteral("目标文件夹不存在")));
    QVERIFY(dlg.findChild<QFrame*>(QStringLiteral("SyncErrorBanner"))->isVisible());
    QVERIFY(!dlg.isBusy());
}

void SyncTests::dialogProgressCancelAndError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString target = dir.filePath(QStringLiteral("target"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(target));

    auto fake = std::make_shared<FakeSyncService>();
    SyncManagerDialog dlg(makeTheme(ThemeKind::Light));
    dlg.setServiceForTest(fake);
    dlg.setWorkspacePath(ws);
    dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalTargetEdit"))->setText(target);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));

    QPushButton* startBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncStartButton"));
    QPushButton* cancelBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncCancelButton"));
    QPushButton* closeBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncCloseButton"));
    QPushButton* testBtn = dlg.findChild<QPushButton*>(QStringLiteral("SyncTestConnectionButton"));
    QSignalSpy syncSpy(&dlg, SIGNAL(syncFinished(bool, QString)));
    QSignalSpy progressSpy(&dlg, SIGNAL(progressChanged(int, int)));

    QTest::mouseClick(startBtn, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(fake->progressTicks.load() > 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(dlg.progressBar()->value() > 0, 3000);
    QVERIFY(dlg.isBusy());
    QVERIFY(dlg.isSyncing());
    QVERIFY(cancelBtn->isEnabled());
    QVERIFY(!startBtn->isEnabled());
    QVERIFY(!closeBtn->isEnabled());
    QVERIFY(!dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalDirEdit"))->isEnabled());
    QVERIFY(!progressSpy.isEmpty());

    // 运行中 Esc/关闭被拦截
    QTest::keyClick(&dlg, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QVERIFY(dlg.isVisible());
    QVERIFY(dlg.isSyncing());

    QTest::mouseClick(cancelBtn, Qt::LeftButton);
    QVERIFY(syncSpy.wait(5000));
    QCOMPARE(syncSpy.at(0).at(0).toBool(), false);
    QVERIFY(dlg.lastResult().cancelled);
    QVERIFY(!dlg.isBusy());
    QVERIFY(dlg.statusText().contains(QStringLiteral("取消")));
    QVERIFY(!cancelBtn->isEnabled());
    QVERIFY(startBtn->isEnabled());
    QVERIFY(closeBtn->isEnabled());
    QVERIFY(dlg.findChild<QLineEdit*>(QStringLiteral("SyncLocalDirEdit"))->isEnabled());

    // 开始后立即取消：即使工作线程尚未进入 preparePlan 也能取消（取消令牌）
    fake->progressTicks.store(0);
    syncSpy.clear();
    QTest::mouseClick(startBtn, Qt::LeftButton);
    QTest::mouseClick(cancelBtn, Qt::LeftButton);
    QVERIFY(syncSpy.wait(5000));
    QCOMPARE(syncSpy.at(0).at(0).toBool(), false);
    QVERIFY(dlg.lastResult().cancelled);
    QVERIFY(!dlg.isBusy());
    QVERIFY(dlg.statusText().contains(QStringLiteral("取消")));

    // 注入服务连接失败 → 内联错误
    fake->testShouldFail = true;
    QSignalSpy testSpy(&dlg, SIGNAL(connectionTestFinished(bool, QString)));
    QTest::mouseClick(testBtn, Qt::LeftButton);
    QVERIFY(testSpy.wait(5000));
    QCOMPARE(testSpy.at(0).at(0).toBool(), false);
    QVERIFY(dlg.errorText().contains(QStringLiteral("模拟连接失败")));
    QVERIFY(dlg.findChild<QFrame*>(QStringLiteral("SyncErrorBanner"))->isVisible());
    QVERIFY(dlg.statusText().contains(QStringLiteral("失败")));
    QVERIFY(!dlg.isBusy());
}

void SyncTests::dialogScreenshotsLightDark()
{
    const QString shotDir = qEnvironmentVariable("QINGMO_SYNC_SHOT_DIR");
    if (shotDir.isEmpty()) {
        QSKIP("未设置 QINGMO_SYNC_SHOT_DIR，跳过截图测试");
    }
    QVERIFY(QDir().mkpath(shotDir));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString target = dir.filePath(QStringLiteral("target"));
    QVERIFY(QDir().mkpath(ws));
    QVERIFY(QDir().mkpath(target));
    QVERIFY(writeText(ws + QStringLiteral("/项目计划.md"), QStringLiteral("# 计划")));
    QVERIFY(writeText(ws + QStringLiteral("/docs/使用 说明.md"), QStringLiteral("说明")));
    QVERIFY(writeText(ws + QStringLiteral("/笔记/会议.md"), QStringLiteral("会议")));
    QVERIFY(writeBytes(ws + QStringLiteral("/assets/插图.png"), QByteArray("png", 3)));

    SyncSettings cfg = localConfig(ws, target, SyncDirection::TwoWay);
    cfg.conflictPolicy = ConflictPolicy::RenameConflictCopy;
    SyncManagerDialog dlg(makeTheme(ThemeKind::Light));
    dlg.setConfig(cfg);
    dlg.resize(760, 580);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QSignalSpy previewSpy(&dlg, SIGNAL(previewFinished(bool)));
    QTest::mouseClick(dlg.findChild<QPushButton*>(QStringLiteral("SyncPreviewButton")),
                      Qt::LeftButton);
    QVERIFY(previewSpy.wait(5000));
    QCoreApplication::processEvents();

    // 默认 760×580 下本地配置关键控件完整可见，不被裁切
    for (const QString& name :
         {QStringLiteral("SyncLocalTargetEdit"), QStringLiteral("SyncConflictPolicyCombo"),
          QStringLiteral("SyncMaxFileSizeSpin"), QStringLiteral("SyncMaxFileCountSpin"),
          QStringLiteral("SyncLimitsHintLabel")}) {
        QWidget* widget = dlg.findChild<QWidget*>(name);
        QVERIFY2(widget != nullptr && widget->isVisible(), qPrintable(name));
        const QPoint topLeft = widget->mapTo(&dlg, QPoint(0, 0));
        QVERIFY2(topLeft.y() >= 0 && topLeft.y() + widget->height() <= dlg.height(),
                 qPrintable(QStringLiteral("控件纵向被裁切：") + name));
        QVERIFY2(topLeft.x() >= 0 && topLeft.x() + widget->width() <= dlg.width(),
                 qPrintable(QStringLiteral("控件横向被裁切：") + name));
    }
    QImage light = dlg.grab().toImage();
    QVERIFY(!light.isNull());
    QVERIFY(light.width() >= 640);
    QVERIFY(light.height() >= 440);
    QVERIFY(light.save(shotDir + QStringLiteral("/sync-light.png")));

    dlg.setTheme(makeTheme(ThemeKind::Dark));
    QCoreApplication::processEvents();
    QImage dark = dlg.grab().toImage();
    QVERIFY(!dark.isNull());
    QVERIFY(dark.save(shotDir + QStringLiteral("/sync-dark.png")));

    auto meanGray = [](const QImage& image) {
        const QImage scaled = image.scaled(48, 36, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                  .convertToFormat(QImage::Format_RGB32);
        qint64 sum = 0;
        for (int y = 0; y < scaled.height(); ++y) {
            for (int x = 0; x < scaled.width(); ++x) {
                const QColor c = QColor::fromRgb(scaled.pixel(x, y));
                sum += (c.red() + c.green() + c.blue()) / 3;
            }
        }
        return double(sum) / double(scaled.width() * scaled.height());
    };
    const double lightGray = meanGray(light);
    const double darkGray = meanGray(dark);
    QVERIFY2(lightGray > darkGray + 30.0,
             qPrintable(QStringLiteral("亮/暗主题差异不足：%1 vs %2").arg(lightGray).arg(darkGray)));
}

} // namespace

QTEST_MAIN(SyncTests)
#include "test_sync.moc"
