// QingMo - 同步后端实现（本地文件夹 / WebDAV / Git）与本地文件安全辅助
#include "services/syncbackends.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>

namespace qingmo {

namespace {

constexpr int kMaxScanDepth = 32;
constexpr int kMaxRelativePathBytes = 4096;
constexpr int kMaxSegmentBytes = 255;

QString normalizedExt(const QString& extension)
{
    QString e = extension.trimmed().toLower();
    while (e.startsWith('.')) {
        e.remove(0, 1);
    }
    return e;
}

bool extensionAllowed(const QString& fileName, const SyncSettings& config)
{
    const QString ext = normalizedExt(QFileInfo(fileName).suffix());
    if (ext.isEmpty()) {
        return false;
    }
    for (const QString& candidate : config.markdownExtensions) {
        if (normalizedExt(candidate) == ext) {
            return true;
        }
    }
    if (config.syncAssets) {
        for (const QString& candidate : config.assetExtensions) {
            if (normalizedExt(candidate) == ext) {
                return true;
            }
        }
    }
    return false;
}

QString sha256OfBytes(const QByteArray& data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

bool isReservedWindowsName(const QString& segment)
{
    static const QSet<QString> reserved = {
        QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"), QStringLiteral("NUL"),
        QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"), QStringLiteral("COM4"),
        QStringLiteral("COM5"), QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
        QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"), QStringLiteral("LPT7"),
        QStringLiteral("LPT8"), QStringLiteral("LPT9")};
    const QString stem = segment.section('.', 0, 0).toUpper();
    return reserved.contains(stem);
}

QString webDavStatusText(int status)
{
    switch (status) {
    case 400:
        return QStringLiteral("远端请求格式错误（400）");
    case 401:
        return QStringLiteral("认证失败（401），请检查用户名和密码");
    case 403:
        return QStringLiteral("没有权限访问远端资源（403）");
    case 404:
        return QStringLiteral("远端资源不存在（404）");
    case 405:
        return QStringLiteral("远端服务器不支持该操作（405）");
    case 409:
        return QStringLiteral("远端父目录不存在（409）");
    case 412:
        return QStringLiteral("远端前置条件失败（412）");
    case 423:
        return QStringLiteral("远端资源被锁定（423）");
    case 500:
        return QStringLiteral("远端服务器内部错误（500）");
    case 502:
        return QStringLiteral("远端网关错误（502）");
    case 503:
        return QStringLiteral("远端服务暂不可用（503）");
    case 507:
        return QStringLiteral("远端存储空间不足（507）");
    default:
        return QStringLiteral("远端请求失败（HTTP %1）").arg(status);
    }
}

QString formatWebDavError(int status, const QString& action)
{
    return action + QStringLiteral("：") + webDavStatusText(status);
}

qint64 parseHttpDateMs(const QString& text)
{
    const QString s = text.trimmed();
    if (s.isEmpty()) {
        return 0;
    }
    QLocale c = QLocale::c();
    const QStringList formats = {QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'"),
                                 QStringLiteral("ddd, d MMM yyyy HH:mm:ss 'GMT'"),
                                 QStringLiteral("dd MMM yyyy HH:mm:ss 'GMT'")};
    for (const QString& format : formats) {
        QDateTime dt = c.toDateTime(s, format);
        if (dt.isValid()) {
            dt.setTimeSpec(Qt::UTC);
            return dt.toMSecsSinceEpoch();
        }
    }
    QDateTime iso = QDateTime::fromString(s, Qt::ISODate);
    if (iso.isValid()) {
        return iso.toMSecsSinceEpoch();
    }
    return 0;
}

QByteArray propfindBody()
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                             "<d:propfind xmlns:d=\"DAV:\"><d:prop>"
                             "<d:resourcetype/><d:getlastmodified/><d:getcontentlength/>"
                             "</d:prop></d:propfind>");
}

} // namespace

// ---------------------------------------------------------------------------
// 公共校验与路径辅助
// ---------------------------------------------------------------------------

QString syncSha256Hex(const QByteArray& data)
{
    return sha256OfBytes(data);
}

bool isHiddenOrTempFileName(const QString& fileName)
{
    if (fileName.isEmpty()) {
        return true;
    }
    if (fileName.startsWith('.')) {
        return true;
    }
    if (fileName.endsWith('~') || fileName.startsWith(QStringLiteral("~$"))) {
        return true;
    }
    if (fileName.size() > 1 && fileName.startsWith('#') && fileName.endsWith('#')) {
        return true;
    }
    static const QSet<QString> tempSuffixes = {
        QStringLiteral("tmp"), QStringLiteral("temp"), QStringLiteral("swp"),
        QStringLiteral("swo"), QStringLiteral("bak"), QStringLiteral("part"),
        QStringLiteral("crdownload")};
    return tempSuffixes.contains(QFileInfo(fileName).suffix().toLower());
}

bool normalizeSyncRelativePath(const QString& input, QString* normalized, QString* error)
{
    if (normalized) {
        normalized->clear();
    }
    auto fail = [&](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (input.isEmpty()) {
        return fail(QStringLiteral("相对路径不能为空"));
    }
    if (input.startsWith('/') || input.startsWith('\\')) {
        return fail(QStringLiteral("不允许绝对路径"));
    }
    if (input.size() > kMaxRelativePathBytes) {
        return fail(QStringLiteral("相对路径过长"));
    }
    const QStringList segments = input.split('/');
    QStringList cleaned;
    cleaned.reserve(segments.size());
    static const QString illegalChars = QStringLiteral("<>:\"|?*\\");
    for (const QString& segment : segments) {
        if (segment.isEmpty()) {
            return fail(QStringLiteral("路径包含空段"));
        }
        if (segment == QLatin1String(".") || segment == QLatin1String("..")) {
            return fail(QStringLiteral("路径不允许包含 . 或 .."));
        }
        if (segment.endsWith('.') || segment.endsWith(' ')) {
            return fail(QStringLiteral("文件名不能以点或空格结尾"));
        }
        for (const QChar ch : segment) {
            if (ch.unicode() < 0x20 || ch.unicode() == 0x7f) {
                return fail(QStringLiteral("路径包含控制字符"));
            }
            if (illegalChars.contains(ch)) {
                return fail(QStringLiteral("路径包含 Windows 非法字符"));
            }
        }
        if (segment.toUtf8().size() > kMaxSegmentBytes) {
            return fail(QStringLiteral("文件名过长（超过 255 字节）"));
        }
        if (isReservedWindowsName(segment)) {
            return fail(QStringLiteral("路径包含 Windows 保留文件名"));
        }
        cleaned.append(segment);
    }
    const QString result = cleaned.join('/');
    if (result.toUtf8().size() > kMaxRelativePathBytes) {
        return fail(QStringLiteral("相对路径过长"));
    }
    if (normalized) {
        *normalized = result;
    }
    return true;
}

bool isSyncableRelativePath(const QString& relativePath, const SyncSettings& config)
{
    QString norm;
    if (!normalizeSyncRelativePath(relativePath, &norm)) {
        return false;
    }
    const QStringList segments = norm.split('/');
    for (const QString& seg : segments) {
        if (seg.startsWith('.')) {
            return false;
        }
    }
    const QString fileName = segments.last();
    if (isHiddenOrTempFileName(fileName)) {
        return false;
    }
    return extensionAllowed(fileName, config);
}

bool validateWebDavUrl(const QString& url, QString* error)
{
    auto fail = [&](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    const QString s = url.trimmed();
    if (s.isEmpty()) {
        return fail(QStringLiteral("请填写 WebDAV URL"));
    }
    for (const QChar ch : s) {
        if (ch.isSpace() || ch.unicode() < 0x20 || ch.unicode() == 0x7f) {
            return fail(QStringLiteral("WebDAV URL 不能包含空白或控制字符"));
        }
    }
    const QUrl u(s, QUrl::TolerantMode);
    if (!u.isValid() || u.scheme().isEmpty()) {
        return fail(QStringLiteral("WebDAV URL 格式不合法"));
    }
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return fail(QStringLiteral("WebDAV URL 仅支持 http:// 或 https://"));
    }
    if (u.host().isEmpty()) {
        return fail(QStringLiteral("WebDAV URL 缺少主机名"));
    }
    if (!u.userInfo().isEmpty()) {
        return fail(QStringLiteral("WebDAV URL 不能包含用户名或密码，请在下方输入框中填写"));
    }
    const QString path = u.path(QUrl::FullyDecoded);
    for (const QString& seg : path.split('/', Qt::SkipEmptyParts)) {
        if (seg == QLatin1String(".") || seg == QLatin1String("..")) {
            return fail(QStringLiteral("WebDAV URL 路径不能包含 . 或 .."));
        }
        if (seg.contains('\\')) {
            return fail(QStringLiteral("WebDAV URL 路径包含非法字符"));
        }
    }
    return true;
}

bool validateGitRemoteUrl(const QString& url, QString* error)
{
    const QString s = url.trimmed();
    if (s.isEmpty()) {
        return true;
    }
    auto fail = [&](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (s.startsWith('-')) {
        return fail(QStringLiteral("Git 远端 URL 不能以 - 开头"));
    }
    for (const QChar ch : s) {
        if (ch.isSpace() || ch.unicode() < 0x20 || ch.unicode() == 0x7f) {
            return fail(QStringLiteral("Git 远端 URL 不能包含空白或控制字符"));
        }
    }
    if (s.startsWith(QStringLiteral("http://")) || s.startsWith(QStringLiteral("https://"))
        || s.startsWith(QStringLiteral("ssh://"))) {
        const QUrl u(s, QUrl::TolerantMode);
        if (!u.isValid() || u.host().isEmpty()) {
            return fail(QStringLiteral("Git 远端 URL 格式不合法"));
        }
        if (!u.userInfo().isEmpty()) {
            return fail(QStringLiteral("Git 远端 URL 请勿包含用户名或密码（认证交给系统 Git 凭据管理器）"));
        }
    }
    return true;
}

bool validateGitBranchName(const QString& branch, QString* error)
{
    const QString b = branch.trimmed();
    if (b.isEmpty()) {
        return true;
    }
    auto fail = [&](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (b.startsWith('-')) {
        return fail(QStringLiteral("Git 分支名不能以 - 开头"));
    }
    if (b.startsWith('/') || b.endsWith('/') || b.endsWith('.')) {
        return fail(QStringLiteral("Git 分支名不合法"));
    }
    if (b.endsWith(QStringLiteral(".lock")) || b.contains(QStringLiteral(".."))
        || b.contains(QStringLiteral("//")) || b.contains(QStringLiteral("@{"))
        || b == QLatin1String("@")) {
        return fail(QStringLiteral("Git 分支名不合法"));
    }
    static const QString illegal = QStringLiteral("~^:?*[\\");
    for (const QChar ch : b) {
        if (ch.isSpace() || ch.unicode() < 0x20 || ch.unicode() == 0x7f || illegal.contains(ch)) {
            return fail(QStringLiteral("Git 分支名不合法"));
        }
    }
    if (b.toUtf8().size() > 255) {
        return fail(QStringLiteral("Git 分支名过长"));
    }
    return true;
}

QString syncTargetTypeKey(SyncTargetType type)
{
    switch (type) {
    case SyncTargetType::LocalDirectory:
        return QStringLiteral("local");
    case SyncTargetType::WebDav:
        return QStringLiteral("webdav");
    case SyncTargetType::Git:
        return QStringLiteral("git");
    }
    return QStringLiteral("local");
}

QString syncActionDisplayName(SyncActionType action, bool isNew, bool conflict)
{
    switch (action) {
    case SyncActionType::Upload:
        if (conflict) {
            return QStringLiteral("冲突 → 上传");
        }
        return isNew ? QStringLiteral("上传（新增）") : QStringLiteral("上传（更新）");
    case SyncActionType::Download:
        if (conflict) {
            return QStringLiteral("冲突 → 下载");
        }
        return isNew ? QStringLiteral("下载（新增）") : QStringLiteral("下载（更新）");
    case SyncActionType::DeleteRemote:
        return QStringLiteral("删除远端");
    case SyncActionType::DeleteLocal:
        return QStringLiteral("删除本地");
    case SyncActionType::ConflictCopy:
        return QStringLiteral("生成冲突副本");
    }
    return QStringLiteral("同步");
}

bool resolveLocalSyncPath(const QString& root, const QString& relativePath, bool allowMissing,
                          QString* absoluteOut, QString* error)
{
    auto fail = [&](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (absoluteOut) {
        absoluteOut->clear();
    }
    const QString rootText = root.trimmed();
    if (rootText.isEmpty()) {
        return fail(QStringLiteral("未设置本地目录"));
    }
    const QFileInfo rootInfo(rootText);
    if (!rootInfo.exists() || !rootInfo.isDir()) {
        return fail(QStringLiteral("本地目录不存在：%1").arg(rootText));
    }
    const QString rootAbs = QDir::cleanPath(rootInfo.absoluteFilePath());
    QString norm;
    QString normError;
    if (!normalizeSyncRelativePath(relativePath, &norm, &normError)) {
        if (error) {
            *error = normError;
        }
        return false;
    }
    const QStringList segments = norm.split('/');
    QString current = rootAbs;
    for (int i = 0; i < segments.size(); ++i) {
        current = QDir(current).filePath(segments.at(i));
        const QFileInfo fi(current);
        if (fi.isSymLink()) {
            return fail(QStringLiteral("拒绝符号链接路径：%1").arg(norm));
        }
        const bool last = (i == segments.size() - 1);
        if (last) {
            if (fi.exists() && fi.isDir()) {
                return fail(QStringLiteral("路径是目录：%1").arg(norm));
            }
            if (!fi.exists() && !allowMissing) {
                return fail(QStringLiteral("文件不存在：%1").arg(norm));
            }
        } else {
            if (fi.exists() && !fi.isDir()) {
                return fail(QStringLiteral("路径父级不是目录：%1").arg(norm));
            }
            if (!fi.exists() && !allowMissing) {
                return fail(QStringLiteral("父目录不存在：%1").arg(norm));
            }
        }
    }
    const QString prefix = rootAbs.endsWith('/') ? rootAbs : rootAbs + QLatin1Char('/');
    if (!current.startsWith(prefix)) {
        return fail(QStringLiteral("路径越界：%1").arg(norm));
    }
    if (absoluteOut) {
        *absoluteOut = current;
    }
    return true;
}

bool sha256LocalFile(const QString& absolutePath, QString* hashHex, qint64* sizeOut,
                     QString* error)
{
    if (hashHex) {
        hashHex->clear();
    }
    QFile file(absolutePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取文件：%1").arg(file.errorString());
        }
        return false;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    char buffer[65536];
    for (;;) {
        const qint64 n = file.read(buffer, sizeof(buffer));
        if (n < 0) {
            if (error) {
                *error = QStringLiteral("读取文件失败：%1").arg(file.errorString());
            }
            return false;
        }
        if (n == 0) {
            break;
        }
        hash.addData(buffer, static_cast<int>(n));
        total += n;
    }
    if (hashHex) {
        *hashHex = QString::fromLatin1(hash.result().toHex());
    }
    if (sizeOut) {
        *sizeOut = total;
    }
    return true;
}

bool readLocalFileBytes(const QString& root, const QString& relativePath, QByteArray* data,
                        qint64 maxBytes, QString* error)
{
    if (data) {
        data->clear();
    }
    QString abs;
    if (!resolveLocalSyncPath(root, relativePath, false, &abs, error)) {
        return false;
    }
    const QFileInfo fi(abs);
    if (!fi.isFile()) {
        if (error) {
            *error = QStringLiteral("不是普通文件：%1").arg(relativePath);
        }
        return false;
    }
    if (maxBytes >= 0 && fi.size() > maxBytes) {
        if (error) {
            *error = QStringLiteral("文件超过大小上限：%1").arg(relativePath);
        }
        return false;
    }
    QFile file(abs);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取文件 %1：%2").arg(relativePath, file.errorString());
        }
        return false;
    }
    QByteArray content;
    if (maxBytes >= 0) {
        content = file.read(maxBytes + 1);
        if (content.size() > maxBytes) {
            if (error) {
                *error = QStringLiteral("文件超过大小上限：%1").arg(relativePath);
            }
            return false;
        }
    } else {
        content = file.readAll();
    }
    if (file.error() != QFileDevice::NoError) {
        if (error) {
            *error = QStringLiteral("读取文件 %1 失败：%2").arg(relativePath, file.errorString());
        }
        return false;
    }
    if (data) {
        *data = content;
    }
    return true;
}

bool writeLocalFileAtomic(const QString& root, const QString& relativePath, const QByteArray& data,
                          QString* error)
{
    QString abs;
    if (!resolveLocalSyncPath(root, relativePath, true, &abs, error)) {
        return false;
    }
    const QString parent = QFileInfo(abs).absolutePath();
    if (!QDir().mkpath(parent)) {
        if (error) {
            *error = QStringLiteral("无法创建目录：%1").arg(parent);
        }
        return false;
    }
    QSaveFile file(abs);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入文件 %1：%2").arg(relativePath, file.errorString());
        }
        return false;
    }
    if (file.write(data) != data.size()) {
        if (error) {
            *error = QStringLiteral("写入文件 %1 失败：%2").arg(relativePath, file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("保存文件 %1 失败：%2").arg(relativePath, file.errorString());
        }
        return false;
    }
    return true;
}

bool removeLocalFileSafe(const QString& root, const QString& relativePath, QString* error)
{
    QString abs;
    if (!resolveLocalSyncPath(root, relativePath, true, &abs, error)) {
        return false;
    }
    const QFileInfo fi(abs);
    if (!fi.exists()) {
        return true;
    }
    if (fi.isSymLink()) {
        if (error) {
            *error = QStringLiteral("拒绝符号链接路径：%1").arg(relativePath);
        }
        return false;
    }
    if (fi.isDir()) {
        if (error) {
            *error = QStringLiteral("路径是目录，拒绝删除：%1").arg(relativePath);
        }
        return false;
    }
    QFile file(abs);
    if (!file.remove()) {
        if (error) {
            *error = QStringLiteral("删除文件 %1 失败：%2").arg(relativePath, file.errorString());
        }
        return false;
    }
    return true;
}

bool scanLocalSyncFiles(const QString& root, const SyncSettings& config,
                        QVector<RemoteFileInfo>* files, QStringList* warnings,
                        const SyncCancelFn& cancelled, QString* error)
{
    if (files) {
        files->clear();
    }
    const QString rootText = root.trimmed();
    const QFileInfo rootInfo(rootText);
    if (rootText.isEmpty() || !rootInfo.exists() || !rootInfo.isDir()) {
        if (error) {
            *error = QStringLiteral("本地目录不存在：%1").arg(rootText);
        }
        return false;
    }
    const QString rootAbs = QDir::cleanPath(rootInfo.absoluteFilePath());
    std::function<void(const QString&, int)> walk = [&](const QString& relPrefix, int depth) {
        if (cancelled && cancelled()) {
            return;
        }
        if (depth > kMaxScanDepth) {
            if (warnings) {
                warnings->append(QStringLiteral("目录层级过深，已跳过：%1")
                                     .arg(relPrefix.isEmpty() ? QStringLiteral(".") : relPrefix));
            }
            return;
        }
        const QString dirAbs = relPrefix.isEmpty() ? rootAbs : QDir(rootAbs).filePath(relPrefix);
        QDir dir(dirAbs);
        const QFileInfoList entries = dir.entryInfoList(
            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
            QDir::Name);
        for (const QFileInfo& fi : entries) {
            if (cancelled && cancelled()) {
                return;
            }
            const QString name = fi.fileName();
            if (name.startsWith('.')) {
                continue;
            }
            const QString rel = relPrefix.isEmpty() ? name : relPrefix + QLatin1Char('/') + name;
            if (fi.isSymLink()) {
                if (warnings) {
                    warnings->append(QStringLiteral("已跳过符号链接：%1").arg(rel));
                }
                continue;
            }
            if (fi.isDir()) {
                walk(rel, depth + 1);
                continue;
            }
            if (!fi.isFile()) {
                continue;
            }
            if (isHiddenOrTempFileName(name) || !extensionAllowed(name, config)) {
                continue;
            }
            QString norm;
            QString normError;
            if (!normalizeSyncRelativePath(rel, &norm, &normError)) {
                if (warnings) {
                    warnings->append(
                        QStringLiteral("已跳过不安全的路径 %1：%2").arg(rel, normError));
                }
                continue;
            }
            RemoteFileInfo info;
            info.path = norm;
            info.size = fi.size();
            info.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
            if (files) {
                files->append(info);
            }
        }
    };
    walk(QString(), 0);
    if (files) {
        std::sort(files->begin(), files->end(), [](const RemoteFileInfo& a, const RemoteFileInfo& b) {
            return a.path < b.path;
        });
    }
    return true;
}

// ---------------------------------------------------------------------------
// LocalDirectory 后端
// ---------------------------------------------------------------------------

namespace {

class LocalDirectoryBackend : public SyncBackend
{
public:
    LocalDirectoryBackend(const QString& root, const SyncSettings& config, SyncCancelFn cancelled)
        : root_(QDir::cleanPath(QFileInfo(root).absoluteFilePath()))
        , config_(config)
        , cancelled_(std::move(cancelled))
    {
    }

    bool prepare(bool, QString* error) override
    {
        const QFileInfo fi(root_);
        if (!fi.exists()) {
            if (error) {
                *error = QStringLiteral("目标文件夹不存在：%1").arg(root_);
            }
            return false;
        }
        if (!fi.isDir()) {
            if (error) {
                *error = QStringLiteral("目标文件夹不是目录：%1").arg(root_);
            }
            return false;
        }
        if (!fi.isWritable()) {
            if (error) {
                *error = QStringLiteral("目标文件夹不可写：%1").arg(root_);
            }
            return false;
        }
        return true;
    }

    bool testConnection(QString* detail) override
    {
        QString err;
        if (!prepare(false, &err)) {
            if (detail) {
                *detail = err;
            }
            return false;
        }
        if (detail) {
            *detail = QStringLiteral("本地目标文件夹可读写");
        }
        return true;
    }

    bool listFiles(QVector<RemoteFileInfo>* files, QStringList* warnings,
                   QString* error) override
    {
        if (!prepare(false, error)) {
            return false;
        }
        return scanLocalSyncFiles(root_, config_, files, warnings, cancelled_, error);
    }

    bool readFile(const QString& relativePath, QByteArray* data, QString* error) override
    {
        return readLocalFileBytes(root_, relativePath, data, -1, error);
    }

    bool writeFile(const QString& relativePath, const QByteArray& data, QString* error) override
    {
        return writeLocalFileAtomic(root_, relativePath, data, error);
    }

    bool removeFile(const QString& relativePath, QString* error) override
    {
        return removeLocalFileSafe(root_, relativePath, error);
    }

    bool finalize(SyncResult*, QString*) override { return true; }

    QString typeName() const override { return QStringLiteral("local"); }

private:
    QString root_;
    SyncSettings config_;
    SyncCancelFn cancelled_;
};

} // namespace

// ---------------------------------------------------------------------------
// WebDAV 后端
// ---------------------------------------------------------------------------

namespace {

class WebDavBackend : public SyncBackend
{
public:
    WebDavBackend(const SyncSettings& config, QNetworkAccessManager* manager,
                  SyncCancelFn cancelled)
        : config_(config)
        , nam_(manager)
        , cancelled_(std::move(cancelled))
        , timeoutMs_(config.timeoutMs > 0 ? config.timeoutMs : 15000)
        , maxResponseBytes_(config.maxResponseBytes > 0 ? config.maxResponseBytes
                                                        : 64LL * 1024 * 1024)
    {
        if (!nam_) {
            ownedNam_ = std::make_unique<QNetworkAccessManager>();
        }
        baseUrl_ = QUrl(config.webdavUrl.trimmed(), QUrl::TolerantMode);
        baseUrl_.setQuery(QString());
        baseUrl_.setFragment(QString());
        const QString scheme = baseUrl_.scheme().toLower();
        authorityEncoded_ = (scheme + QStringLiteral("://")).toUtf8()
            + baseUrl_.authority(QUrl::FullyEncoded).toUtf8();
        const QString decodedPath = baseUrl_.path(QUrl::FullyDecoded);
        for (const QString& seg : decodedPath.split('/', Qt::SkipEmptyParts)) {
            if (seg == QLatin1String(".") || seg == QLatin1String("..")) {
                continue;
            }
            baseSegments_.append(seg);
        }
        QString prefix = QStringLiteral("/") + baseSegments_.join('/');
        if (!baseSegments_.isEmpty()) {
            prefix += QLatin1Char('/');
        }
        baseDecodedPrefix_ = prefix;
    }

    bool prepare(bool, QString* error) override { return ensureRoot(error); }

    bool testConnection(QString* detail) override
    {
        QString err;
        if (!ensureRoot(&err)) {
            if (detail) {
                *detail = err;
            }
            return false;
        }
        if (detail) {
            *detail = QStringLiteral("WebDAV 连接成功");
        }
        return true;
    }

    bool listFiles(QVector<RemoteFileInfo>* files, QStringList* warnings,
                   QString* error) override
    {
        if (files) {
            files->clear();
        }
        const QList<QPair<QByteArray, QByteArray>> headers = {
            {QByteArrayLiteral("Depth"), QByteArrayLiteral("1")},
            {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/xml; charset=utf-8")}};
        struct PendingDir {
            QString rel;
            int depth = 0;
        };
        QVector<PendingDir> queue;
        queue.append(PendingDir{QString(), 0});
        QSet<QString> visitedDirs;
        visitedDirs.insert(QString());
        QSet<QString> seenFiles;

        for (int qi = 0; qi < queue.size(); ++qi) {
            if (cancelled_ && cancelled_()) {
                if (error) {
                    *error = QStringLiteral("已取消");
                }
                return false;
            }
            const PendingDir current = queue.at(qi);
            if (current.depth > 32) {
                if (warnings) {
                    warnings->append(
                        QStringLiteral("远端目录层级过深，已跳过：%1").arg(current.rel));
                }
                continue;
            }
            QString urlError;
            const QUrl url = urlFor(current.rel, true, &urlError);
            if (url.isEmpty()) {
                if (error) {
                    *error = urlError;
                }
                return false;
            }
            const HttpReply reply =
                sendRequest(QByteArrayLiteral("PROPFIND"), url, propfindBody(), headers);
            if (!reply.error.isEmpty()) {
                if (error) {
                    *error = reply.error;
                }
                return false;
            }
            if (reply.status == 404) {
                if (current.rel.isEmpty()) {
                    return true; // 根目录不存在：视为空目录
                }
                if (warnings) {
                    warnings->append(QStringLiteral("远端目录不存在，已跳过：%1").arg(current.rel));
                }
                continue;
            }
            if (reply.status != 207 && reply.status != 200) {
                if (error) {
                    *error = formatWebDavError(reply.status, QStringLiteral("访问远端目录失败"));
                }
                return false;
            }
            QVector<RemoteFileInfo> chunk;
            QStringList childDirs;
            QString parseError;
            if (!parsePropfind(reply.body, url, &chunk, &childDirs, warnings, &parseError)) {
                if (error) {
                    *error = parseError;
                }
                return false;
            }
            for (const RemoteFileInfo& info : chunk) {
                if (seenFiles.contains(info.path)) {
                    continue;
                }
                seenFiles.insert(info.path);
                if (files) {
                    files->append(info);
                }
            }
            for (const QString& dir : childDirs) {
                if (visitedDirs.contains(dir)) {
                    continue;
                }
                visitedDirs.insert(dir);
                queue.append(PendingDir{dir, current.depth + 1});
            }
        }
        return true;
    }

    bool readFile(const QString& relativePath, QByteArray* data, QString* error) override
    {
        if (data) {
            data->clear();
        }
        QString urlError;
        const QUrl url = urlFor(relativePath, false, &urlError);
        if (url.isEmpty()) {
            if (error) {
                *error = urlError;
            }
            return false;
        }
        const HttpReply reply =
            sendRequest(QByteArrayLiteral("GET"), url, QByteArray(), {});
        if (!reply.error.isEmpty()) {
            if (error) {
                *error = reply.error;
            }
            return false;
        }
        if (reply.status != 200) {
            if (error) {
                *error = formatWebDavError(reply.status, QStringLiteral("读取远端文件失败"));
            }
            return false;
        }
        if (data) {
            *data = reply.body;
        }
        return true;
    }

    bool writeFile(const QString& relativePath, const QByteArray& data, QString* error) override
    {
        if (!ensureRoot(error)) {
            return false;
        }
        if (!ensureParentDirectories(relativePath, error)) {
            return false;
        }
        QString urlError;
        const QUrl url = urlFor(relativePath, false, &urlError);
        if (url.isEmpty()) {
            if (error) {
                *error = urlError;
            }
            return false;
        }
        const QList<QPair<QByteArray, QByteArray>> headers = {
            {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/octet-stream")}};
        const HttpReply reply =
            sendRequest(QByteArrayLiteral("PUT"), url, data, headers);
        if (!reply.error.isEmpty()) {
            if (error) {
                *error = reply.error;
            }
            return false;
        }
        if (reply.status != 200 && reply.status != 201 && reply.status != 204) {
            if (error) {
                *error = formatWebDavError(reply.status, QStringLiteral("上传文件失败"));
            }
            return false;
        }
        return true;
    }

    bool removeFile(const QString& relativePath, QString* error) override
    {
        QString urlError;
        const QUrl url = urlFor(relativePath, false, &urlError);
        if (url.isEmpty()) {
            if (error) {
                *error = urlError;
            }
            return false;
        }
        const HttpReply reply =
            sendRequest(QByteArrayLiteral("DELETE"), url, QByteArray(), {});
        if (!reply.error.isEmpty()) {
            if (error) {
                *error = reply.error;
            }
            return false;
        }
        if (reply.status != 200 && reply.status != 202 && reply.status != 204) {
            if (error) {
                *error = formatWebDavError(reply.status, QStringLiteral("删除远端文件失败"));
            }
            return false;
        }
        return true;
    }

    bool finalize(SyncResult*, QString*) override { return true; }

    QString typeName() const override { return QStringLiteral("webdav"); }

private:
    struct HttpReply {
        int status = 0;
        QByteArray body;
        QString error;
    };

    QUrl urlFor(const QString& relativePath, bool isCollection, QString* error) const
    {
        QStringList segments = baseSegments_;
        if (!relativePath.isEmpty()) {
            QString norm;
            QString normError;
            if (!normalizeSyncRelativePath(relativePath, &norm, &normError)) {
                if (error) {
                    *error = normError;
                }
                return QUrl();
            }
            segments += norm.split('/');
        }
        QStringList encoded;
        encoded.reserve(segments.size());
        for (const QString& seg : segments) {
            encoded.append(QString::fromLatin1(QUrl::toPercentEncoding(seg)));
        }
        QString path = QStringLiteral("/") + encoded.join('/');
        if (isCollection && !path.endsWith('/')) {
            path += QLatin1Char('/');
        }
        const QByteArray full = authorityEncoded_ + path.toUtf8();
        const QUrl url = QUrl::fromEncoded(full, QUrl::StrictMode);
        if (!url.isValid()) {
            if (error) {
                *error = QStringLiteral("WebDAV URL 构造失败");
            }
            return QUrl();
        }
        return url;
    }

    QUrl collectionUrlForBasePrefix(int count) const
    {
        QStringList encoded;
        for (int i = 0; i < count; ++i) {
            encoded.append(QString::fromLatin1(QUrl::toPercentEncoding(baseSegments_.at(i))));
        }
        QString path = QStringLiteral("/") + encoded.join('/');
        if (!path.endsWith('/')) {
            path += QLatin1Char('/');
        }
        return QUrl::fromEncoded(authorityEncoded_ + path.toUtf8(), QUrl::StrictMode);
    }

    bool sameOrigin(const QUrl& a, const QUrl& b) const
    {
        auto portOf = [](const QUrl& u) {
            int p = u.port();
            if (p < 0) {
                p = u.scheme().toLower() == QLatin1String("https") ? 443 : 80;
            }
            return p;
        };
        return a.scheme().toLower() == b.scheme().toLower()
            && a.host().compare(b.host(), Qt::CaseInsensitive) == 0 && portOf(a) == portOf(b);
    }

    HttpReply sendRequest(const QByteArray& methodIn, const QUrl& urlIn, const QByteArray& bodyIn,
                          const QList<QPair<QByteArray, QByteArray>>& headers)
    {
        HttpReply result;
        QByteArray method = methodIn;
        QUrl currentUrl = urlIn;
        QByteArray body = bodyIn;
        QNetworkAccessManager* manager = nam_ ? nam_ : ownedNam_.get();
        QElapsedTimer totalTimer;
        totalTimer.start();
        constexpr int kMaxRedirects = 5;

        for (int hop = 0; hop <= kMaxRedirects; ++hop) {
            const int remaining = timeoutMs_ - static_cast<int>(totalTimer.elapsed());
            if (remaining <= 0) {
                result.error = QStringLiteral("请求超时（超过 %1 毫秒）").arg(timeoutMs_);
                return result;
            }
            if (cancelled_ && cancelled_()) {
                result.error = QStringLiteral("已取消");
                return result;
            }
            QNetworkRequest request(currentUrl);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                                 QNetworkRequest::ManualRedirectPolicy);
            request.setRawHeader("User-Agent", QByteArrayLiteral("QingMo/0.1"));
            if (!config_.webdavUsername.isEmpty() || !config_.webdavPassword.isEmpty()) {
                const QByteArray raw =
                    config_.webdavUsername.toUtf8() + ':' + config_.webdavPassword.toUtf8();
                request.setRawHeader("Authorization", QByteArrayLiteral("Basic ") + raw.toBase64());
            }
            for (const auto& header : headers) {
                request.setRawHeader(header.first, header.second);
            }

            QNetworkReply* reply = nullptr;
            if (method == "GET") {
                reply = manager->get(request);
            } else if (method == "PUT") {
                reply = manager->put(request, body);
            } else {
                reply = manager->sendCustomRequest(request, method.constData(), body);
            }
            if (!reply) {
                result.error = QStringLiteral("网络请求创建失败");
                return result;
            }

            QByteArray data;
            bool timedOut = false;
            bool cancelled = false;
            bool exceeded = false;
            QEventLoop loop;
            QTimer timeoutTimer;
            timeoutTimer.setSingleShot(true);
            QTimer cancelTimer;
            cancelTimer.setInterval(50);
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
                data += reply->readAll();
                if (data.size() > maxResponseBytes_) {
                    exceeded = true;
                    reply->abort();
                    loop.quit();
                }
            });
            QObject::connect(&timeoutTimer, &QTimer::timeout, &loop, [&]() {
                timedOut = true;
                reply->abort();
                loop.quit();
            });
            if (cancelled_) {
                QObject::connect(&cancelTimer, &QTimer::timeout, &loop, [&]() {
                    if (cancelled_()) {
                        cancelled = true;
                        reply->abort();
                        loop.quit();
                    }
                });
                cancelTimer.start();
            }
            timeoutTimer.start(qMax(1, remaining));
            if (!reply->isFinished()) {
                loop.exec();
            }
            timeoutTimer.stop();
            cancelTimer.stop();

            if (!timedOut && !cancelled && !exceeded && reply->isOpen()) {
                data += reply->readAll();
            }
            if (cancelled || (cancelled_ && cancelled_())) {
                reply->deleteLater();
                result.error = QStringLiteral("已取消");
                return result;
            }
            if (timedOut) {
                reply->deleteLater();
                result.error = QStringLiteral("请求超时（超过 %1 毫秒）").arg(timeoutMs_);
                return result;
            }
            if (exceeded || data.size() > maxResponseBytes_) {
                reply->deleteLater();
                result.error = QStringLiteral("响应超过大小上限（%1 字节）").arg(maxResponseBytes_);
                return result;
            }

            const int status =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QNetworkReply::NetworkError netError = reply->error();
            const QString netErrorText = reply->errorString();
            const QByteArray location = reply->rawHeader("Location");
            reply->deleteLater();

            if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
                && !location.isEmpty()) {
                if (hop >= kMaxRedirects) {
                    result.error = QStringLiteral("重定向次数过多");
                    return result;
                }
                const QUrl next(location, QUrl::TolerantMode);
                if (!next.isValid()) {
                    result.error = QStringLiteral("重定向地址无效");
                    return result;
                }
                const QUrl resolved = currentUrl.resolved(next);
                if (!resolved.userInfo().isEmpty()) {
                    result.error = QStringLiteral("拒绝包含凭据的重定向");
                    return result;
                }
                if (!sameOrigin(resolved, baseUrl_)) {
                    result.error = QStringLiteral("拒绝跨源重定向");
                    return result;
                }
                if (status == 303) {
                    method = QByteArrayLiteral("GET");
                    body.clear();
                }
                currentUrl = resolved;
                continue;
            }

            if (status == 0) {
                if (netError == QNetworkReply::TimeoutError) {
                    result.error = QStringLiteral("请求超时（超过 %1 毫秒）").arg(timeoutMs_);
                } else if (netError == QNetworkReply::SslHandshakeFailedError) {
                    result.error = QStringLiteral("TLS/SSL 证书校验失败：%1").arg(netErrorText);
                } else if (netError == QNetworkReply::ConnectionRefusedError
                           || netError == QNetworkReply::HostNotFoundError
                           || netError == QNetworkReply::TemporaryNetworkFailureError
                           || netError == QNetworkReply::NetworkSessionFailedError) {
                    result.error = QStringLiteral("无法连接远端服务器：%1").arg(netErrorText);
                } else {
                    result.error = QStringLiteral("网络请求失败：%1").arg(netErrorText);
                }
                return result;
            }
            result.status = status;
            result.body = data;
            return result;
        }
        result.error = QStringLiteral("重定向次数过多");
        return result;
    }

    bool ensureRoot(QString* error)
    {
        if (rootPrepared_) {
            return true;
        }
        QString urlError;
        const QUrl rootUrl = urlFor(QString(), true, &urlError);
        if (rootUrl.isEmpty()) {
            if (error) {
                *error = urlError;
            }
            return false;
        }
        const QList<QPair<QByteArray, QByteArray>> headers = {
            {QByteArrayLiteral("Depth"), QByteArrayLiteral("0")},
            {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/xml; charset=utf-8")}};
        const HttpReply probe =
            sendRequest(QByteArrayLiteral("PROPFIND"), rootUrl, propfindBody(), headers);
        if (!probe.error.isEmpty()) {
            if (error) {
                *error = probe.error;
            }
            return false;
        }
        if (probe.status == 207 || probe.status == 200) {
            rootPrepared_ = true;
            knownDirs_.insert(QString());
            return true;
        }
        if (probe.status != 404) {
            if (error) {
                *error = formatWebDavError(probe.status, QStringLiteral("访问远端目录失败"));
            }
            return false;
        }
        if (baseSegments_.isEmpty()) {
            if (error) {
                *error = formatWebDavError(404, QStringLiteral("访问远端目录失败"));
            }
            return false;
        }
        for (int i = 1; i <= baseSegments_.size(); ++i) {
            const QUrl dirUrl = collectionUrlForBasePrefix(i);
            const HttpReply mkcol =
                sendRequest(QByteArrayLiteral("MKCOL"), dirUrl, QByteArray(), {});
            if (!mkcol.error.isEmpty()) {
                if (error) {
                    *error = QStringLiteral("创建远端目录失败：%1").arg(mkcol.error);
                }
                return false;
            }
            if (!(mkcol.status == 200 || mkcol.status == 201 || mkcol.status == 204
                  || mkcol.status == 405)) {
                if (error) {
                    *error = formatWebDavError(mkcol.status, QStringLiteral("创建远端目录失败"));
                }
                return false;
            }
        }
        rootPrepared_ = true;
        knownDirs_.insert(QString());
        return true;
    }

    bool ensureParentDirectories(const QString& relativePath, QString* error)
    {
        QString norm;
        QString normError;
        if (!normalizeSyncRelativePath(relativePath, &norm, &normError)) {
            if (error) {
                *error = normError;
            }
            return false;
        }
        const QStringList segments = norm.split('/');
        for (int i = 0; i < segments.size() - 1; ++i) {
            const QString prefix = segments.mid(0, i + 1).join('/');
            if (knownDirs_.contains(prefix)) {
                continue;
            }
            QString urlError;
            const QUrl dirUrl = urlFor(prefix, true, &urlError);
            if (dirUrl.isEmpty()) {
                if (error) {
                    *error = urlError;
                }
                return false;
            }
            const HttpReply mkcol =
                sendRequest(QByteArrayLiteral("MKCOL"), dirUrl, QByteArray(), {});
            if (!mkcol.error.isEmpty()) {
                if (error) {
                    *error = QStringLiteral("创建远端目录失败：%1").arg(mkcol.error);
                }
                return false;
            }
            if (mkcol.status == 200 || mkcol.status == 201 || mkcol.status == 204
                || mkcol.status == 405) {
                knownDirs_.insert(prefix);
                continue;
            }
            if (error) {
                *error = formatWebDavError(mkcol.status, QStringLiteral("创建远端目录失败"));
            }
            return false;
        }
        return true;
    }

    bool parsePropfind(const QByteArray& xml, const QUrl& requestUrl,
                       QVector<RemoteFileInfo>* files, QStringList* childDirs,
                       QStringList* warnings, QString* error)
    {
        QXmlStreamReader reader(xml);
        reader.setNamespaceProcessing(false);
        bool inResponse = false;
        QString hrefText;
        QString lastModifiedText;
        qint64 contentLength = -1;
        bool isCollection = false;

        auto localName = [](const QStringRef& name) {
            const QString full = name.toString();
            const int idx = full.lastIndexOf(':');
            return (idx >= 0 ? full.mid(idx + 1) : full).toLower();
        };
        auto stripSlash = [](QString s) {
            if (s.size() > 1 && s.endsWith('/')) {
                s.chop(1);
            }
            return s;
        };
        QString requestNoSlash = stripSlash(requestUrl.path(QUrl::FullyDecoded));
        auto processResponse = [&]() {
            if (hrefText.trimmed().isEmpty()) {
                return;
            }
            const QUrl hrefUrl(hrefText.trimmed(), QUrl::TolerantMode);
            const QUrl resolved = requestUrl.resolved(hrefUrl);
            const QString decodedPath = resolved.path(QUrl::FullyDecoded);
            if (decodedPath.isEmpty()) {
                return;
            }
            QString baseNoSlash = baseDecodedPrefix_;
            if (baseNoSlash.size() > 1 && baseNoSlash.endsWith('/')) {
                baseNoSlash.chop(1);
            }
            const QString comparePath = stripSlash(decodedPath);
            if (comparePath == baseNoSlash || comparePath == requestNoSlash) {
                return;
            }
            if (!decodedPath.startsWith(baseDecodedPrefix_)) {
                if (warnings) {
                    warnings->append(
                        QStringLiteral("忽略超出 WebDAV 基础路径的条目：%1").arg(hrefText.trimmed()));
                }
                return;
            }
            QString rel = decodedPath.mid(baseDecodedPrefix_.length());
            const bool dir = isCollection || decodedPath.endsWith('/');
            if (rel.endsWith('/')) {
                rel.chop(1);
            }
            if (rel.isEmpty()) {
                return;
            }
            QString norm;
            QString normError;
            if (!normalizeSyncRelativePath(rel, &norm, &normError)) {
                if (warnings) {
                    warnings->append(
                        QStringLiteral("忽略不安全的远端路径 %1：%2").arg(rel, normError));
                }
                return;
            }
            if (dir) {
                knownDirs_.insert(norm);
                if (childDirs) {
                    childDirs->append(norm);
                }
                return;
            }
            if (!isSyncableRelativePath(norm, config_)) {
                return;
            }
            if (files) {
                RemoteFileInfo info;
                info.path = norm;
                info.size = contentLength;
                info.mtimeMs = parseHttpDateMs(lastModifiedText);
                files->append(info);
            }
        };

        while (!reader.atEnd()) {
            reader.readNext();
            if (reader.isStartElement()) {
                const QString name = localName(reader.qualifiedName());
                if (name == QLatin1String("response")) {
                    inResponse = true;
                    hrefText.clear();
                    lastModifiedText.clear();
                    contentLength = -1;
                    isCollection = false;
                } else if (inResponse) {
                    if (name == QLatin1String("href")) {
                        hrefText = reader.readElementText();
                    } else if (name == QLatin1String("getlastmodified")) {
                        lastModifiedText = reader.readElementText();
                    } else if (name == QLatin1String("getcontentlength")) {
                        bool ok = false;
                        const qint64 v = reader.readElementText().trimmed().toLongLong(&ok);
                        contentLength = ok ? v : -1;
                    } else if (name == QLatin1String("collection")) {
                        isCollection = true;
                    }
                }
            } else if (reader.isEndElement()) {
                if (localName(reader.qualifiedName()) == QLatin1String("response")) {
                    processResponse();
                    inResponse = false;
                }
            }
        }
        if (reader.hasError()) {
            if (error) {
                *error = QStringLiteral("WebDAV 响应解析失败：%1").arg(reader.errorString());
            }
            return false;
        }
        return true;
    }

    SyncSettings config_;
    QNetworkAccessManager* nam_ = nullptr;
    std::unique_ptr<QNetworkAccessManager> ownedNam_;
    SyncCancelFn cancelled_;
    int timeoutMs_ = 15000;
    qint64 maxResponseBytes_ = 64LL * 1024 * 1024;
    QUrl baseUrl_;
    QByteArray authorityEncoded_;
    QStringList baseSegments_;
    QString baseDecodedPrefix_ = QStringLiteral("/");
    QSet<QString> knownDirs_;
    bool rootPrepared_ = false;
};

} // namespace

// ---------------------------------------------------------------------------
// Git 后端
// ---------------------------------------------------------------------------

namespace {

struct GitProcResult {
    bool started = false;
    bool finished = false;
    bool timedOut = false;
    bool cancelled = false;
    int exitCode = -1;
    QString out;
    QString err;
};

GitProcResult runGitProgram(const QString& program, const QStringList& args, int timeoutMs,
                            const SyncCancelFn& cancelled)
{
    GitProcResult result;
    QProcess proc;
    proc.setProgram(program);
    proc.setArguments(args);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    proc.setProcessEnvironment(env);
    proc.start();
    if (!proc.waitForStarted(3000)) {
        result.err = proc.errorString();
        if (proc.state() != QProcess::NotRunning) {
            proc.kill();
            proc.waitForFinished(500);
        }
        return result;
    }
    result.started = true;
    QElapsedTimer timer;
    timer.start();
    while (proc.state() != QProcess::NotRunning) {
        if (cancelled && cancelled()) {
            result.cancelled = true;
            proc.kill();
            proc.waitForFinished(1000);
            break;
        }
        if (timer.elapsed() >= timeoutMs) {
            result.timedOut = true;
            proc.kill();
            proc.waitForFinished(1000);
            break;
        }
        if (proc.waitForFinished(50)) {
            break;
        }
    }
    if (proc.state() != QProcess::NotRunning) {
        proc.kill();
        proc.waitForFinished(500);
    }
    result.finished = (proc.exitStatus() == QProcess::NormalExit) && !result.timedOut
        && !result.cancelled;
    result.exitCode = proc.exitCode();
    result.out = QString::fromUtf8(proc.readAllStandardOutput());
    result.err = QString::fromUtf8(proc.readAllStandardError());
    return result;
}

QString friendlyGitError(const QString& stdoutText, const QString& stderrText, int exitCode,
                         const QString& fallback)
{
    const QString raw =
        stderrText.trimmed().isEmpty() ? stdoutText.trimmed() : stderrText.trimmed();
    const QString lower = raw.toLower();
    QString friendly;
    if (lower.contains(QStringLiteral("could not read username"))
        || lower.contains(QStringLiteral("could not read password"))
        || lower.contains(QStringLiteral("authentication failed"))
        || lower.contains(QStringLiteral("terminal prompts disabled"))
        || lower.contains(QStringLiteral("permission denied (publickey)"))
        || lower.contains(QStringLiteral("invalid username or password"))) {
        friendly = QStringLiteral(
            "Git 认证失败：请配置系统凭据管理器或 SSH 密钥（QingMo 不保存 Git 凭据）");
    } else if (lower.contains(QStringLiteral("not a git repository"))) {
        friendly = QStringLiteral("不是有效的 Git 仓库");
    } else if (lower.contains(QStringLiteral("could not resolve host"))
               || lower.contains(QStringLiteral("connection timed out"))
               || lower.contains(QStringLiteral("failed to connect"))
               || lower.contains(QStringLiteral("unable to access"))) {
        friendly = QStringLiteral("无法连接 Git 远端仓库");
    } else if (lower.contains(QStringLiteral("permission denied"))) {
        friendly = QStringLiteral("Git 权限不足");
    } else if (lower.contains(QStringLiteral("couldn't find remote ref"))
               || lower.contains(QStringLiteral("no such remote ref"))) {
        friendly = QStringLiteral("Git 远端分支不存在");
    } else if (lower.contains(QStringLiteral("non-fast-forward"))
               || lower.contains(QStringLiteral("rejected"))) {
        friendly = QStringLiteral("Git 推送被拒绝（远端有更新，可先启用拉取）");
    } else {
        friendly = fallback.isEmpty() ? QStringLiteral("Git 操作失败") : fallback;
    }
    if (!raw.isEmpty()) {
        QString snippet = raw;
        if (snippet.size() > 400) {
            snippet = snippet.left(400) + QStringLiteral("…");
        }
        friendly += QStringLiteral("：") + snippet;
    } else {
        friendly += QStringLiteral("（退出码 %1）").arg(exitCode);
    }
    return friendly;
}

class GitBackend : public SyncBackend
{
public:
    GitBackend(const SyncSettings& config, SyncClockFn clock, SyncCancelFn cancelled)
        : config_(config)
        , clock_(std::move(clock))
        , cancelled_(std::move(cancelled))
    {
        QString repo = config_.gitRepoDir.trimmed();
        if (repo.isEmpty()) {
            repo = config_.localDir.trimmed();
        }
        repoDir_ = QDir::cleanPath(QFileInfo(repo).absoluteFilePath());
        timeoutMs_ = config_.timeoutMs > 0 ? config_.timeoutMs : 15000;
    }

    bool prepare(bool forPlanning, QString* error) override
    {
        QString gitVersion;
        if (!ensureGitAvailable(&gitVersion)) {
            if (error) {
                *error = lastError_;
            }
            return false;
        }
        const QFileInfo repoInfo(repoDir_);
        if (repoInfo.exists() && !repoInfo.isDir()) {
            if (error) {
                *error = QStringLiteral("Git 仓库路径不是文件夹：%1").arg(repoDir_);
            }
            return false;
        }
        if (!repoInfo.exists() && !QDir().mkpath(repoDir_)) {
            if (error) {
                *error = QStringLiteral("无法创建 Git 仓库目录：%1").arg(repoDir_);
            }
            return false;
        }
        const QString gitDir = QDir(repoDir_).filePath(QStringLiteral(".git"));
        if (!QFileInfo::exists(gitDir)) {
            QString out;
            QString err;
            int code = -1;
            QStringList initArgs = {QStringLiteral("-C"), repoDir_, QStringLiteral("init")};
            const QString branch = config_.gitBranch.trimmed();
            if (!branch.isEmpty()) {
                initArgs << QStringLiteral("-b") << branch;
            }
            if (!runGitRaw(initArgs, &code, &out, &err, error)) {
                return false;
            }
            if (code != 0) {
                // 旧版本 git 不支持 init -b：回退 init + checkout -B
                if (!QFileInfo::exists(gitDir)) {
                    QStringList legacyInit = {QStringLiteral("-C"), repoDir_,
                                              QStringLiteral("init")};
                    if (!runGitRaw(legacyInit, &code, &out, &err, error)) {
                        return false;
                    }
                    if (code != 0) {
                        if (error) {
                            *error = friendlyGitError(out, err, code,
                                                      QStringLiteral("初始化 Git 仓库失败"));
                        }
                        return false;
                    }
                }
                if (!branch.isEmpty()) {
                    QStringList checkout = {QStringLiteral("-C"), repoDir_, QStringLiteral("checkout"),
                                            QStringLiteral("-B"), branch};
                    if (!runGitRaw(checkout, &code, &out, &err, error)) {
                        return false;
                    }
                    if (code != 0) {
                        if (error) {
                            *error = friendlyGitError(out, err, code,
                                                      QStringLiteral("设置 Git 分支失败"));
                        }
                        return false;
                    }
                }
            }
        }

        const QString remoteUrl = config_.gitRemoteUrl.trimmed();
        if (!remoteUrl.isEmpty()) {
            QString out;
            QString err;
            int code = -1;
            if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("remote"),
                            QStringLiteral("get-url"), QStringLiteral("origin")},
                           &code, &out, &err, error)) {
                return false;
            }
            const QString existing = out.trimmed();
            if (code != 0) {
                if (!runGitChecked({QStringLiteral("-C"), repoDir_, QStringLiteral("remote"),
                                    QStringLiteral("add"), QStringLiteral("origin"), remoteUrl},
                                   &out, &err, QStringLiteral("配置 Git 远端失败"), error)) {
                    return false;
                }
            } else if (existing != remoteUrl) {
                if (!runGitChecked({QStringLiteral("-C"), repoDir_, QStringLiteral("remote"),
                                    QStringLiteral("set-url"), QStringLiteral("origin"), remoteUrl},
                                   &out, &err, QStringLiteral("配置 Git 远端失败"), error)) {
                    return false;
                }
            }
        }

        if (forPlanning && config_.gitPullRebase && !remoteUrl.isEmpty()) {
            QString branch = config_.gitBranch.trimmed();
            if (branch.isEmpty()) {
                QString out;
                QString err;
                int code = -1;
                if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("rev-parse"),
                                QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")},
                               &code, &out, &err, error)) {
                    return false;
                }
                if (code == 0) {
                    branch = out.trimmed();
                }
            }
            if (branch.isEmpty() || branch == QLatin1String("HEAD")) {
                if (error) {
                    *error = QStringLiteral("启用 Git 拉取时需要有效的分支（仓库可能尚无提交）");
                }
                return false;
            }
            QString out;
            QString err;
            int code = -1;
            if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("pull"),
                            QStringLiteral("--rebase"), QStringLiteral("origin"), branch},
                           &code, &out, &err, error)) {
                return false;
            }
            if (code != 0) {
                if (error) {
                    *error = QStringLiteral("拉取远端 Git 仓库失败：")
                        + friendlyGitError(out, err, code, QStringLiteral("git pull 失败"));
                }
                return false;
            }
        }
        return true;
    }

    bool testConnection(QString* detail) override
    {
        QString version;
        if (!ensureGitAvailable(&version)) {
            if (detail) {
                *detail = lastError_;
            }
            return false;
        }
        const QFileInfo repoInfo(repoDir_);
        if (repoInfo.exists() && !repoInfo.isDir()) {
            if (detail) {
                *detail = QStringLiteral("Git 仓库路径不是文件夹：%1").arg(repoDir_);
            }
            return false;
        }
        if (!repoInfo.exists()) {
            const QString parent = QFileInfo(repoDir_).absolutePath();
            const QFileInfo parentInfo(parent);
            if (!parentInfo.exists() || !parentInfo.isDir()) {
                if (detail) {
                    *detail = QStringLiteral("Git 仓库目录的上级目录不存在：%1").arg(parent);
                }
                return false;
            }
            if (!parentInfo.isWritable()) {
                if (detail) {
                    *detail = QStringLiteral("Git 仓库目录的上级目录不可写：%1").arg(parent);
                }
                return false;
            }
        } else if (!repoInfo.isWritable()) {
            if (detail) {
                *detail = QStringLiteral("Git 仓库目录不可写：%1").arg(repoDir_);
            }
            return false;
        }
        if (detail) {
            *detail = QStringLiteral("Git 可用（%1）").arg(version);
        }
        return true;
    }

    bool listFiles(QVector<RemoteFileInfo>* files, QStringList* warnings,
                   QString* error) override
    {
        return scanLocalSyncFiles(repoDir_, config_, files, warnings, cancelled_, error);
    }

    bool readFile(const QString& relativePath, QByteArray* data, QString* error) override
    {
        return readLocalFileBytes(repoDir_, relativePath, data, -1, error);
    }

    bool writeFile(const QString& relativePath, const QByteArray& data, QString* error) override
    {
        return writeLocalFileAtomic(repoDir_, relativePath, data, error);
    }

    bool removeFile(const QString& relativePath, QString* error) override
    {
        return removeLocalFileSafe(repoDir_, relativePath, error);
    }

    bool finalize(SyncResult* result, QString* error) override
    {
        QVector<RemoteFileInfo> existing;
        QStringList scanWarnings;
        QString scanErr;
        if (!scanLocalSyncFiles(repoDir_, config_, &existing, &scanWarnings, cancelled_, &scanErr)) {
            if (error) {
                *error = QStringLiteral("扫描 Git 仓库工作树失败：%1").arg(scanErr);
            }
            return false;
        }
        if (cancelled_ && cancelled_()) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }
        QSet<QString> stageSet;
        for (const RemoteFileInfo& info : existing) {
            stageSet.insert(info.path);
        }

        QString lsOut;
        QString lsErr;
        int lsCode = -1;
        if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("ls-files"), QStringLiteral("-z")},
                       &lsCode, &lsOut, &lsErr, error)) {
            return false;
        }
        if (lsCode != 0) {
            if (error) {
                *error = friendlyGitError(lsOut, lsErr, lsCode, QStringLiteral("读取 Git 跟踪文件失败"));
            }
            return false;
        }
        for (const QString& tracked : lsOut.split(QChar('\0'), Qt::SkipEmptyParts)) {
            QString norm;
            if (normalizeSyncRelativePath(tracked, &norm)
                && isSyncableRelativePath(norm, config_)) {
                stageSet.insert(norm);
            }
        }

        QStringList stagePaths = stageSet.values();
        std::sort(stagePaths.begin(), stagePaths.end());
        constexpr int kChunk = 300;
        for (int start = 0; start < stagePaths.size(); start += kChunk) {
            const QStringList chunk = stagePaths.mid(start, kChunk);
            QString out;
            QString err;
            QStringList args = {QStringLiteral("-C"), repoDir_, QStringLiteral("--literal-pathspecs"),
                                QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("--")};
            args += chunk;
            if (!runGitChecked(args, &out, &err, QStringLiteral("暂存 Git 变更失败"), error)) {
                return false;
            }
        }

        QString diffOut;
        QString diffErr;
        int diffCode = -1;
        if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("diff"), QStringLiteral("--cached"),
                        QStringLiteral("--quiet")},
                       &diffCode, &diffOut, &diffErr, error)) {
            return false;
        }
        if (diffCode != 0 && diffCode != 1) {
            if (error) {
                *error = friendlyGitError(diffOut, diffErr, diffCode,
                                          QStringLiteral("检查 Git 暂存区失败"));
            }
            return false;
        }
        if (diffCode == 1) {
            const QDateTime now = clock_ ? clock_() : QDateTime::currentDateTimeUtc();
            const QString stamp = now.toUTC().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ssZ"));
            const QString message = QStringLiteral("QingMo sync %1").arg(stamp);
            QString out;
            QString err;
            if (!runGitChecked({QStringLiteral("-C"), repoDir_, QStringLiteral("-c"),
                                QStringLiteral("user.name=QingMo"), QStringLiteral("-c"),
                                QStringLiteral("user.email=qingmo@localhost"), QStringLiteral("commit"),
                                QStringLiteral("-m"), message},
                               &out, &err, QStringLiteral("提交 Git 变更失败"), error)) {
                return false;
            }
            if (result) {
                result->gitCommitted = true;
            }
            QString headOut;
            QString headErr;
            int headCode = -1;
            if (runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("rev-parse"),
                           QStringLiteral("HEAD")},
                          &headCode, &headOut, &headErr, nullptr)
                && headCode == 0 && result) {
                result->gitCommitHash = headOut.trimmed();
            }
        }

        const QString remoteUrl = config_.gitRemoteUrl.trimmed();
        if (config_.gitPush && remoteUrl.isEmpty()) {
            if (error) {
                *error = QStringLiteral("已启用 Git 推送但未配置远端 URL");
            }
            return false;
        }
        if (config_.gitPush && !remoteUrl.isEmpty()) {
            QString headOut;
            QString headErr;
            int headCode = -1;
            if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("rev-parse"),
                            QStringLiteral("--verify"), QStringLiteral("HEAD")},
                           &headCode, &headOut, &headErr, error)) {
                return false;
            }
            if (headCode != 0) {
                return true; // 尚无提交，无需推送
            }
            QString branch = config_.gitBranch.trimmed();
            if (branch.isEmpty()) {
                QString out;
                QString err;
                int code = -1;
                if (!runGitRaw({QStringLiteral("-C"), repoDir_, QStringLiteral("rev-parse"),
                                QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")},
                               &code, &out, &err, error)) {
                    return false;
                }
                if (code == 0) {
                    branch = out.trimmed();
                }
            }
            if (branch.isEmpty() || branch == QLatin1String("HEAD")) {
                if (error) {
                    *error = QStringLiteral("无法确定要推送的 Git 分支");
                }
                return false;
            }
            QString out;
            QString err;
            if (!runGitChecked({QStringLiteral("-C"), repoDir_, QStringLiteral("push"),
                                QStringLiteral("origin"),
                                QStringLiteral("HEAD:refs/heads/") + branch},
                               &out, &err, QStringLiteral("推送 Git 远端失败"), error)) {
                return false;
            }
            if (result) {
                result->gitPushed = true;
            }
        }
        return true;
    }

    QString typeName() const override { return QStringLiteral("git"); }

private:
    bool ensureGitAvailable(QString* versionOut = nullptr)
    {
        const QString program = config_.gitExecutable.trimmed().isEmpty()
            ? QStringLiteral("git")
            : config_.gitExecutable.trimmed();
        const GitProcResult r =
            runGitProgram(program, {QStringLiteral("--version")}, timeoutMs_, cancelled_);
        if (!r.started) {
            lastError_ = QStringLiteral("未找到 Git 可执行文件「%1」，请安装 Git 或检查路径")
                             .arg(program);
            return false;
        }
        if (r.cancelled) {
            lastError_ = QStringLiteral("已取消");
            return false;
        }
        if (r.timedOut) {
            lastError_ = QStringLiteral("Git 命令超时（超过 %1 毫秒）").arg(timeoutMs_);
            return false;
        }
        if (!r.finished || r.exitCode != 0) {
            lastError_ = friendlyGitError(r.out, r.err, r.exitCode, QStringLiteral("Git 不可用"));
            return false;
        }
        if (versionOut) {
            *versionOut = r.out.trimmed();
        }
        return true;
    }

    bool runGitRaw(const QStringList& args, int* exitCode, QString* out, QString* err,
                   QString* errorOut)
    {
        const QString program = config_.gitExecutable.trimmed().isEmpty()
            ? QStringLiteral("git")
            : config_.gitExecutable.trimmed();
        const GitProcResult r = runGitProgram(program, args, timeoutMs_, cancelled_);
        if (!r.started) {
            if (errorOut) {
                *errorOut = QStringLiteral("未找到 Git 可执行文件「%1」，请安装 Git 或检查路径")
                                .arg(program);
            }
            return false;
        }
        if (r.cancelled) {
            if (errorOut) {
                *errorOut = QStringLiteral("已取消");
            }
            return false;
        }
        if (r.timedOut) {
            if (errorOut) {
                *errorOut = QStringLiteral("Git 命令超时（超过 %1 毫秒）").arg(timeoutMs_);
            }
            return false;
        }
        if (!r.finished) {
            if (errorOut) {
                *errorOut = QStringLiteral("Git 进程异常退出");
            }
            return false;
        }
        if (exitCode) {
            *exitCode = r.exitCode;
        }
        if (out) {
            *out = r.out;
        }
        if (err) {
            *err = r.err;
        }
        return true;
    }

    bool runGitChecked(const QStringList& args, QString* out, QString* err,
                       const QString& fallback, QString* errorOut)
    {
        int code = -1;
        if (!runGitRaw(args, &code, out, err, errorOut)) {
            return false;
        }
        if (code != 0) {
            if (errorOut) {
                *errorOut = friendlyGitError(out ? *out : QString(), err ? *err : QString(), code,
                                             fallback);
            }
            return false;
        }
        return true;
    }

    SyncSettings config_;
    QString repoDir_;
    SyncClockFn clock_;
    SyncCancelFn cancelled_;
    int timeoutMs_ = 15000;
    QString lastError_;
};

} // namespace

// ---------------------------------------------------------------------------
// 工厂
// ---------------------------------------------------------------------------

std::unique_ptr<SyncBackend> createSyncBackend(const SyncSettings& config, SyncClockFn clock,
                                               QNetworkAccessManager* manager,
                                               SyncCancelFn cancelled, QString* error)
{
    auto fail = [&](const QString& message) -> std::unique_ptr<SyncBackend> {
        if (error) {
            *error = message;
        }
        return nullptr;
    };
    if (config.localDir.trimmed().isEmpty()) {
        return fail(QStringLiteral("未设置本地目录"));
    }
    switch (config.targetType) {
    case SyncTargetType::LocalDirectory: {
        const QString target = config.localTargetDir.trimmed();
        if (target.isEmpty()) {
            return fail(QStringLiteral("未设置本地目标文件夹"));
        }
        const QFileInfo targetInfo(target);
        if (!targetInfo.exists()) {
            return fail(QStringLiteral("目标文件夹不存在：%1").arg(target));
        }
        if (!targetInfo.isDir()) {
            return fail(QStringLiteral("目标文件夹不是目录：%1").arg(target));
        }
        if (!targetInfo.isWritable()) {
            return fail(QStringLiteral("目标文件夹不可写：%1").arg(target));
        }
        const QFileInfo localInfo(config.localDir.trimmed());
        if (localInfo.exists() && localInfo.isDir()) {
            const QString lc = localInfo.canonicalFilePath();
            const QString tc = targetInfo.canonicalFilePath();
            if (!lc.isEmpty() && lc == tc) {
                return fail(QStringLiteral("目标文件夹不能与本地目录相同"));
            }
        }
        return std::make_unique<LocalDirectoryBackend>(target, config, std::move(cancelled));
    }
    case SyncTargetType::WebDav: {
        QString urlError;
        if (!validateWebDavUrl(config.webdavUrl, &urlError)) {
            return fail(urlError);
        }
        return std::make_unique<WebDavBackend>(config, manager, std::move(cancelled));
    }
    case SyncTargetType::Git: {
        QString gitError;
        if (!validateGitRemoteUrl(config.gitRemoteUrl, &gitError)) {
            return fail(gitError);
        }
        if (!validateGitBranchName(config.gitBranch, &gitError)) {
            return fail(gitError);
        }
        QString repo = config.gitRepoDir.trimmed();
        if (repo.isEmpty()) {
            repo = config.localDir.trimmed();
        }
        if (repo.isEmpty()) {
            return fail(QStringLiteral("未设置 Git 仓库目录"));
        }
        const QFileInfo repoInfo(repo);
        if (repoInfo.exists() && !repoInfo.isDir()) {
            return fail(QStringLiteral("Git 仓库路径不是文件夹：%1").arg(repo));
        }
        return std::make_unique<GitBackend>(config, std::move(clock), std::move(cancelled));
    }
    }
    return fail(QStringLiteral("未知的同步目标类型"));
}

} // namespace qingmo
