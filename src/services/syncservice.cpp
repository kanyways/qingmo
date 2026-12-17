// QingMo - 同步与备份核心服务实现（计划生成、冲突策略、manifest 与执行）
#include "services/syncservice.h"

#include "services/syncbackends.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace qingmo {

namespace {

/** manifest 中单个文件的基线记录。 */
struct ManifestEntry {
    /** 上次同步成功时的内容 SHA-256。 */
    QString hash;
    /** 文件大小（字节，仅诊断）。 */
    qint64 size = 0;
    /** 修改时间（毫秒时间戳，仅诊断）。 */
    qint64 mtimeMs = 0;
};

/** 内存中的同步基线。 */
struct SyncManifest {
    /** 清单版本（当前为 1）。 */
    int version = 1;
    /** 目标类型键名（local/webdav/git）。 */
    QString targetType;
    /** 规范化相对路径 → 基线记录。 */
    QHash<QString, ManifestEntry> files;
};

/** 单侧快照（本地或远端）。 */
struct Snapshot {
    /** 内容 SHA-256。 */
    QString hash;
    /** 文件大小。 */
    qint64 size = 0;
    /** 修改时间（毫秒时间戳）。 */
    qint64 mtimeMs = 0;
};

QString targetTypeKey(SyncTargetType type)
{
    return syncTargetTypeKey(type);
}

bool loadManifest(const QString& path, SyncManifest* manifest, QStringList* warnings)
{
    manifest->version = 1;
    manifest->targetType.clear();
    manifest->files.clear();
    if (path.isEmpty()) {
        return true;
    }
    QFile file(path);
    if (!file.exists()) {
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (warnings) {
            warnings->append(QStringLiteral("无法读取同步清单，已重新建立基线：%1")
                                 .arg(file.errorString()));
        }
        return true;
    }
    const QByteArray bytes = file.readAll();
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (warnings) {
            warnings->append(QStringLiteral("同步清单损坏，已忽略并重新建立基线"));
        }
        return true;
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("version")).toInt(-1) != 1) {
        if (warnings) {
            warnings->append(QStringLiteral("同步清单版本不兼容，已忽略并重新建立基线"));
        }
        return true;
    }
    const QJsonValue filesValue = root.value(QStringLiteral("files"));
    if (!filesValue.isObject()) {
        if (warnings) {
            warnings->append(QStringLiteral("同步清单缺少文件记录，已忽略并重新建立基线"));
        }
        return true;
    }
    manifest->targetType = root.value(QStringLiteral("targetType")).toString();
    const QJsonObject filesObject = filesValue.toObject();
    for (auto it = filesObject.constBegin(); it != filesObject.constEnd(); ++it) {
        QString norm;
        if (!normalizeSyncRelativePath(it.key(), &norm)) {
            continue;
        }
        const QJsonValue value = it.value();
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject obj = value.toObject();
        const QString hash = obj.value(QStringLiteral("hash")).toString();
        if (hash.isEmpty()) {
            continue;
        }
        ManifestEntry entry;
        entry.hash = hash;
        entry.size = static_cast<qint64>(obj.value(QStringLiteral("size")).toDouble(0));
        entry.mtimeMs = static_cast<qint64>(obj.value(QStringLiteral("mtimeMs")).toDouble(0));
        manifest->files.insert(norm, entry);
    }
    return true;
}

bool saveManifest(const QString& path, const SyncSettings& config, const SyncManifest& manifest,
                  QString* error)
{
    if (path.isEmpty()) {
        return true;
    }
    const QString parent = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(parent)) {
        if (error) {
            *error = QStringLiteral("无法创建同步清单目录：%1").arg(parent);
        }
        return false;
    }
    QJsonObject filesObject;
    for (auto it = manifest.files.constBegin(); it != manifest.files.constEnd(); ++it) {
        QJsonObject entry;
        entry.insert(QStringLiteral("hash"), it.value().hash);
        entry.insert(QStringLiteral("size"), static_cast<double>(it.value().size));
        entry.insert(QStringLiteral("mtimeMs"), static_cast<double>(it.value().mtimeMs));
        filesObject.insert(it.key(), entry);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("targetType"), targetTypeKey(config.targetType));
    root.insert(QStringLiteral("updatedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QStringLiteral("files"), filesObject);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入同步清单：%1").arg(file.errorString());
        }
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        if (error) {
            *error = QStringLiteral("写入同步清单失败：%1").arg(file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("保存同步清单失败：%1").arg(file.errorString());
        }
        return false;
    }
    return true;
}

QString generateConflictPath(const QString& path, const QDateTime& when,
                             const QSet<QString>& occupied, QString* error)
{
    const int slash = path.lastIndexOf('/');
    const QString dir = slash >= 0 ? path.left(slash + 1) : QString();
    const QString fileName = slash >= 0 ? path.mid(slash + 1) : path;
    const QFileInfo fi(fileName);
    const QString suffix = fi.suffix();
    QString stem;
    QString ext;
    if (suffix.isEmpty()) {
        stem = fileName;
    } else {
        stem = fi.completeBaseName();
        ext = QStringLiteral(".") + suffix;
    }
    const QString stamp = when.toUTC().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    for (int attempt = 0; attempt < 1000; ++attempt) {
        QString tag = QStringLiteral(".conflict-") + stamp;
        if (attempt > 0) {
            tag += QStringLiteral("-%1").arg(attempt + 1);
        }
        const QString candidate = dir + stem + tag + ext;
        QString norm;
        QString normError;
        if (!normalizeSyncRelativePath(candidate, &norm, &normError)) {
            if (error) {
                *error = normError;
            }
            return QString();
        }
        if (!occupied.contains(norm)) {
            return norm;
        }
    }
    if (error) {
        *error = QStringLiteral("无法生成唯一的冲突副本文件名");
    }
    return QString();
}

} // namespace

QString defaultSyncManifestPath(const QString& localDir)
{
    const QString root = localDir.trimmed();
    if (root.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QDir(root).filePath(QStringLiteral(".qingmo-sync-manifest.json")));
}

// ---------------------------------------------------------------------------
// SyncService
// ---------------------------------------------------------------------------

SyncService::SyncService(const SyncSettings& config)
    : config_(config)
{
}

SyncService::~SyncService() = default;

void SyncService::setConfig(const SyncSettings& config)
{
    config_ = config;
}

void SyncService::setClock(std::function<QDateTime()> clock)
{
    clock_ = std::move(clock);
}

void SyncService::setProgressCallback(ProgressCallback callback)
{
    progressCallback_ = std::move(callback);
}

void SyncService::setCancelCallback(CancelCallback callback)
{
    cancelCallback_ = std::move(callback);
}

void SyncService::setNetworkAccessManager(QNetworkAccessManager* manager)
{
    networkAccessManager_ = manager;
}

void SyncService::requestCancel()
{
    cancelRequested_.store(true);
}

void SyncService::resetCancel()
{
    cancelRequested_.store(false);
}

bool SyncService::isCancelRequested() const
{
    if (cancelRequested_.load()) {
        return true;
    }
    return cancelCallback_ && cancelCallback_();
}

QString SyncService::manifestPath() const
{
    const QString localDir = config_.localDir.trimmed();
    const QString configured = config_.manifestPath.trimmed();
    if (configured.isEmpty()) {
        return defaultSyncManifestPath(localDir);
    }
    if (QDir::isAbsolutePath(configured)) {
        return QDir::cleanPath(configured);
    }
    if (localDir.isEmpty()) {
        return QDir::cleanPath(configured);
    }
    return QDir::cleanPath(QDir(localDir).filePath(configured));
}

void SyncService::reportProgress(int current, int total, const QString& phase,
                                 const QString& path)
{
    SyncProgress progress;
    progress.current = current;
    progress.total = total;
    progress.phase = phase;
    progress.path = path;
    reportProgress(progress);
}

void SyncService::reportProgress(const SyncProgress& progress)
{
    if (progressCallback_) {
        progressCallback_(progress);
    }
}

QDateTime SyncService::nowUtc() const
{
    if (clock_) {
        return clock_().toUTC();
    }
    return QDateTime::currentDateTimeUtc();
}

bool SyncService::testConnection(QString* detail)
{
    resetCancel();
    const SyncCancelFn cancelFn = [this]() { return isCancelRequested(); };
    const SyncClockFn clockFn = [this]() { return nowUtc(); };
    QString backendError;
    auto backend = createSyncBackend(config_, clockFn, networkAccessManager_, cancelFn,
                                     &backendError);
    if (!backend) {
        if (detail) {
            *detail = backendError;
        }
        return false;
    }
    return backend->testConnection(detail);
}

SyncPlan SyncService::preparePlan()
{
    resetCancel();
    const SyncCancelFn cancelFn = [this]() { return isCancelRequested(); };
    const SyncClockFn clockFn = [this]() { return nowUtc(); };

    SyncPlan plan;
    plan.direction = config_.direction;

    const QString localDir = config_.localDir.trimmed();
    if (localDir.isEmpty()) {
        plan.error = QStringLiteral("未设置本地目录");
        return plan;
    }
    const QFileInfo localInfo(localDir);
    if (!localInfo.exists() || !localInfo.isDir()) {
        plan.error = QStringLiteral("本地目录不存在：%1").arg(localDir);
        return plan;
    }
    if (!localInfo.isReadable()) {
        plan.error = QStringLiteral("本地目录不可读：%1").arg(localDir);
        return plan;
    }
    if (config_.maxFileSize <= 0) {
        plan.error = QStringLiteral("单文件大小上限配置不合法");
        return plan;
    }
    if (config_.maxFileCount <= 0) {
        plan.error = QStringLiteral("文件数量上限配置不合法");
        return plan;
    }

    SyncManifest manifest;
    QStringList manifestWarnings;
    loadManifest(manifestPath(), &manifest, &manifestWarnings);
    plan.warnings += manifestWarnings;

    QString backendError;
    auto backend = createSyncBackend(config_, clockFn, networkAccessManager_, cancelFn,
                                     &backendError);
    if (!backend) {
        plan.error = backendError.isEmpty() ? QStringLiteral("同步目标配置无效") : backendError;
        return plan;
    }

    reportProgress(0, 0, QStringLiteral("正在准备远端"), QString());
    if (cancelFn()) {
        plan.cancelled = true;
        plan.error = QStringLiteral("已取消");
        return plan;
    }
    if (!backend->prepare(true, &backendError)) {
        if (cancelFn()) {
            plan.cancelled = true;
            plan.error = QStringLiteral("已取消");
        } else {
            plan.error = backendError.isEmpty() ? QStringLiteral("准备远端失败") : backendError;
        }
        return plan;
    }

    reportProgress(0, 0, QStringLiteral("正在扫描本地文件"), QString());
    QVector<RemoteFileInfo> localRaw;
    QStringList localWarnings;
    QString scanErr;
    if (!scanLocalSyncFiles(localDir, config_, &localRaw, &localWarnings, cancelFn, &scanErr)) {
        plan.error = scanErr;
        return plan;
    }
    plan.warnings += localWarnings;
    if (cancelFn()) {
        plan.cancelled = true;
        plan.error = QStringLiteral("已取消");
        return plan;
    }
    std::sort(localRaw.begin(), localRaw.end(),
              [](const RemoteFileInfo& a, const RemoteFileInfo& b) { return a.path < b.path; });
    if (localRaw.size() > config_.maxFileCount) {
        const int dropped = localRaw.size() - config_.maxFileCount;
        localRaw.resize(config_.maxFileCount);
        plan.warnings.append(QStringLiteral("本地文件数量超过上限（%1），已跳过 %2 个文件")
                                 .arg(config_.maxFileCount)
                                 .arg(dropped));
        plan.skipped += dropped;
    }

    QHash<QString, Snapshot> localMap;
    QHash<QString, QString> skipReasons;
    for (const RemoteFileInfo& info : localRaw) {
        if (cancelFn()) {
            plan.cancelled = true;
            plan.error = QStringLiteral("已取消");
            return plan;
        }
        if (info.size > config_.maxFileSize) {
            skipReasons.insert(info.path, QStringLiteral("超过单文件大小上限"));
            plan.warnings.append(
                QStringLiteral("已跳过超过大小上限的本地文件：%1").arg(info.path));
            plan.skipped++;
            continue;
        }
        QString abs;
        QString pathError;
        if (!resolveLocalSyncPath(localDir, info.path, false, &abs, &pathError)) {
            skipReasons.insert(info.path, pathError);
            plan.warnings.append(
                QStringLiteral("无法访问本地文件 %1：%2").arg(info.path, pathError));
            plan.skipped++;
            continue;
        }
        QString hash;
        qint64 actualSize = 0;
        QString hashError;
        if (!sha256LocalFile(abs, &hash, &actualSize, &hashError)) {
            skipReasons.insert(info.path, hashError);
            plan.warnings.append(
                QStringLiteral("无法读取本地文件 %1：%2").arg(info.path, hashError));
            plan.skipped++;
            continue;
        }
        if (actualSize > config_.maxFileSize) {
            skipReasons.insert(info.path, QStringLiteral("超过单文件大小上限"));
            plan.warnings.append(
                QStringLiteral("已跳过超过大小上限的本地文件：%1").arg(info.path));
            plan.skipped++;
            continue;
        }
        Snapshot snapshot;
        snapshot.hash = hash;
        snapshot.size = actualSize;
        snapshot.mtimeMs = info.mtimeMs;
        localMap.insert(info.path, snapshot);
    }

    reportProgress(0, 0, QStringLiteral("正在读取远端文件"), QString());
    QVector<RemoteFileInfo> remoteRaw;
    QStringList remoteWarnings;
    QString remoteErr;
    if (!backend->listFiles(&remoteRaw, &remoteWarnings, &remoteErr)) {
        if (cancelFn()) {
            plan.cancelled = true;
            plan.error = QStringLiteral("已取消");
        } else {
            plan.error = remoteErr.isEmpty() ? QStringLiteral("读取远端文件列表失败") : remoteErr;
        }
        return plan;
    }
    plan.warnings += remoteWarnings;
    if (cancelFn()) {
        plan.cancelled = true;
        plan.error = QStringLiteral("已取消");
        return plan;
    }
    std::sort(remoteRaw.begin(), remoteRaw.end(),
              [](const RemoteFileInfo& a, const RemoteFileInfo& b) { return a.path < b.path; });
    if (remoteRaw.size() > config_.maxFileCount) {
        const int dropped = remoteRaw.size() - config_.maxFileCount;
        remoteRaw.resize(config_.maxFileCount);
        plan.warnings.append(QStringLiteral("远端文件数量超过上限（%1），已跳过 %2 个文件")
                                 .arg(config_.maxFileCount)
                                 .arg(dropped));
        plan.skipped += dropped;
    }

    QHash<QString, Snapshot> remoteMap;
    for (const RemoteFileInfo& info : remoteRaw) {
        if (cancelFn()) {
            plan.cancelled = true;
            plan.error = QStringLiteral("已取消");
            return plan;
        }
        if (info.size > config_.maxFileSize) {
            skipReasons.insert(info.path, QStringLiteral("超过单文件大小上限"));
            plan.warnings.append(
                QStringLiteral("已跳过超过大小上限的远端文件：%1").arg(info.path));
            plan.skipped++;
            continue;
        }
        QByteArray data;
        QString readError;
        if (!backend->readFile(info.path, &data, &readError)) {
            if (cancelFn()) {
                plan.cancelled = true;
                plan.error = QStringLiteral("已取消");
                return plan;
            }
            skipReasons.insert(info.path, readError);
            plan.warnings.append(
                QStringLiteral("无法读取远端文件 %1：%2").arg(info.path, readError));
            plan.skipped++;
            continue;
        }
        if (data.size() > config_.maxFileSize) {
            skipReasons.insert(info.path, QStringLiteral("超过单文件大小上限"));
            plan.warnings.append(
                QStringLiteral("已跳过超过大小上限的远端文件：%1").arg(info.path));
            plan.skipped++;
            continue;
        }
        Snapshot snapshot;
        snapshot.hash = syncSha256Hex(data);
        snapshot.size = data.size();
        snapshot.mtimeMs = info.mtimeMs;
        remoteMap.insert(info.path, snapshot);
    }

    QSet<QString> keySet;
    for (auto it = localMap.constBegin(); it != localMap.constEnd(); ++it) {
        keySet.insert(it.key());
    }
    for (auto it = remoteMap.constBegin(); it != remoteMap.constEnd(); ++it) {
        keySet.insert(it.key());
    }
    QStringList keys = keySet.values();
    keys.sort();

    QSet<QString> occupied = keySet;
    for (auto it = manifest.files.constBegin(); it != manifest.files.constEnd(); ++it) {
        occupied.insert(it.key());
    }
    const QDateTime conflictTime = nowUtc();

    auto appendUpload = [&](const QString& path, const Snapshot& local, bool hasRemote,
                            const Snapshot& remote, bool isNew, bool conflict, const QString& reason) {
        SyncPlanItem item;
        item.path = path;
        item.action = SyncActionType::Upload;
        item.conflict = conflict;
        item.isNew = isNew;
        item.reason = reason;
        item.localSize = local.size;
        item.localMtimeMs = local.mtimeMs;
        item.localHash = local.hash;
        if (hasRemote) {
            item.remoteSize = remote.size;
            item.remoteMtimeMs = remote.mtimeMs;
            item.remoteHash = remote.hash;
        }
        plan.items.append(item);
    };
    auto appendDownload = [&](const QString& path, bool hasLocal, const Snapshot& local,
                              const Snapshot& remote, bool isNew, bool conflict,
                              const QString& reason) {
        SyncPlanItem item;
        item.path = path;
        item.action = SyncActionType::Download;
        item.conflict = conflict;
        item.isNew = isNew;
        item.reason = reason;
        if (hasLocal) {
            item.localSize = local.size;
            item.localMtimeMs = local.mtimeMs;
            item.localHash = local.hash;
        }
        item.remoteSize = remote.size;
        item.remoteMtimeMs = remote.mtimeMs;
        item.remoteHash = remote.hash;
        plan.items.append(item);
    };
    auto appendDelete = [&](const QString& path, SyncActionType action, bool localSide,
                            const Snapshot& snapshot, const QString& reason) {
        SyncPlanItem item;
        item.path = path;
        item.action = action;
        item.reason = reason;
        if (localSide) {
            item.localSize = snapshot.size;
            item.localMtimeMs = snapshot.mtimeMs;
            item.localHash = snapshot.hash;
        } else {
            item.remoteSize = snapshot.size;
            item.remoteMtimeMs = snapshot.mtimeMs;
            item.remoteHash = snapshot.hash;
        }
        plan.items.append(item);
    };

    for (const QString& key : keys) {
        if (skipReasons.contains(key)) {
            continue;
        }
        const auto lIt = localMap.constFind(key);
        const auto rIt = remoteMap.constFind(key);
        const bool hasL = lIt != localMap.constEnd();
        const bool hasR = rIt != remoteMap.constEnd();
        const Snapshot empty;
        const Snapshot& local = hasL ? lIt.value() : empty;
        const Snapshot& remote = hasR ? rIt.value() : empty;
        const QString baseHash =
            manifest.files.contains(key) ? manifest.files.value(key).hash : QString();
        const bool hasB = !baseHash.isEmpty();

        if (hasL && hasR && local.hash == remote.hash) {
            plan.unchanged++;
            plan.unchangedHashes.insert(key, local.hash);
            continue;
        }

        if (config_.direction == SyncDirection::Backup) {
            if (hasL) {
                appendUpload(key, local, hasR, remote, !hasR, false,
                             hasR ? QStringLiteral("本地内容已更新，覆盖远端")
                                  : QStringLiteral("新增到远端"));
                continue;
            }
            if (!hasR) {
                continue;
            }
            const bool baseMatches = hasB && baseHash == remote.hash;
            if (hasB && config_.propagateDeletions && baseMatches) {
                appendDelete(key, SyncActionType::DeleteRemote, false, remote,
                             QStringLiteral("本地已删除，传播删除到远端"));
            } else {
                plan.skipped++;
                if (hasB) {
                    if (!config_.propagateDeletions) {
                        plan.warnings.append(
                            QStringLiteral("本地已删除但未传播删除，保留远端：%1").arg(key));
                    } else {
                        plan.warnings.append(
                            QStringLiteral("本地已删除但远端已变化，保留远端：%1").arg(key));
                    }
                }
            }
            continue;
        }

        // 双向同步
        if (hasL && !hasR) {
            if (hasB && baseHash == local.hash) {
                if (config_.propagateDeletions) {
                    appendDelete(key, SyncActionType::DeleteLocal, true, local,
                                 QStringLiteral("远端已删除，传播删除到本地"));
                } else {
                    appendUpload(key, local, false, empty, true, false,
                                 QStringLiteral("远端已删除，未传播删除（恢复远端）"));
                }
            } else {
                appendUpload(key, local, false, empty, true, false,
                             hasB ? QStringLiteral("远端已删除但本地已修改，恢复远端")
                                  : QStringLiteral("新增到远端"));
            }
            continue;
        }
        if (!hasL && hasR) {
            if (hasB && baseHash == remote.hash) {
                if (config_.propagateDeletions) {
                    appendDelete(key, SyncActionType::DeleteRemote, false, remote,
                                 QStringLiteral("本地已删除，传播删除到远端"));
                } else {
                    appendDownload(key, false, empty, remote, true, false,
                                   QStringLiteral("本地已删除，未传播删除（恢复本地）"));
                }
            } else {
                appendDownload(key, false, empty, remote, true, false,
                               hasB ? QStringLiteral("本地已删除但远端已修改，恢复本地")
                                    : QStringLiteral("远端新增"));
            }
            continue;
        }
        if (!hasL && !hasR) {
            continue;
        }

        // 两端都存在且内容不同
        if (hasB && baseHash == local.hash) {
            appendDownload(key, true, local, remote, false, false,
                           QStringLiteral("远端已更新"));
            continue;
        }
        if (hasB && baseHash == remote.hash) {
            appendUpload(key, local, true, remote, false, false,
                         QStringLiteral("本地已更新"));
            continue;
        }

        // 冲突：双方都修改，或无基线且内容不同
        plan.conflicts++;
        switch (config_.conflictPolicy) {
        case ConflictPolicy::KeepNewest:
            if (remote.mtimeMs > local.mtimeMs) {
                appendDownload(key, true, local, remote, false, true,
                               QStringLiteral("冲突：保留较新（远端）"));
            } else {
                appendUpload(key, local, true, remote, false, true,
                             QStringLiteral("冲突：保留较新（本地）"));
            }
            break;
        case ConflictPolicy::KeepLocal:
            appendUpload(key, local, true, remote, false, true,
                         QStringLiteral("冲突：保留本地"));
            break;
        case ConflictPolicy::KeepRemote:
            appendDownload(key, true, local, remote, false, true,
                           QStringLiteral("冲突：保留远端"));
            break;
        case ConflictPolicy::RenameConflictCopy: {
            QString conflictError;
            const QString conflictPath =
                generateConflictPath(key, conflictTime, occupied, &conflictError);
            if (conflictPath.isEmpty()) {
                plan.ok = false;
                plan.error = conflictError.isEmpty() ? QStringLiteral("生成冲突副本路径失败")
                                                     : conflictError;
                return plan;
            }
            occupied.insert(conflictPath);
            SyncPlanItem item;
            item.path = key;
            item.action = SyncActionType::ConflictCopy;
            item.conflict = true;
            item.isNew = false;
            item.reason =
                QStringLiteral("冲突：保留双方（冲突副本 %1）").arg(conflictPath);
            item.conflictPath = conflictPath;
            item.localSize = local.size;
            item.localMtimeMs = local.mtimeMs;
            item.localHash = local.hash;
            item.remoteSize = remote.size;
            item.remoteMtimeMs = remote.mtimeMs;
            item.remoteHash = remote.hash;
            plan.items.append(item);
            break;
        }
        }
    }

    for (auto it = manifest.files.constBegin(); it != manifest.files.constEnd(); ++it) {
        const QString key = it.key();
        if (localMap.contains(key) || remoteMap.contains(key) || skipReasons.contains(key)) {
            continue;
        }
        plan.removalCandidates.append(key);
    }
    plan.removalCandidates.sort();
    plan.ok = true;
    return plan;
}

SyncResult SyncService::runSync(const SyncPlan& plan)
{
    SyncResult result;
    result.direction = plan.direction;
    result.items = plan.items;
    result.skipped = plan.skipped;
    result.unchanged = plan.unchanged;
    result.conflicts = plan.conflicts;
    result.warnings = plan.warnings;

    if (plan.cancelled) {
        result.cancelled = true;
        result.error = plan.error.isEmpty() ? QStringLiteral("已取消") : plan.error;
        return result;
    }
    if (!plan.ok) {
        result.error = plan.error.isEmpty() ? QStringLiteral("无法生成同步计划") : plan.error;
        return result;
    }

    const SyncCancelFn cancelFn = [this]() { return isCancelRequested(); };
    const SyncClockFn clockFn = [this]() { return nowUtc(); };
    const QString localDir = config_.localDir.trimmed();

    QString backendError;
    auto backend = createSyncBackend(config_, clockFn, networkAccessManager_, cancelFn,
                                     &backendError);
    if (!backend) {
        result.error = backendError.isEmpty() ? QStringLiteral("同步目标配置无效") : backendError;
        result.failed = 1;
        return result;
    }
    if (cancelFn()) {
        result.cancelled = true;
        result.error = QStringLiteral("已取消");
        return result;
    }
    if (!backend->prepare(false, &backendError)) {
        if (cancelFn()) {
            result.cancelled = true;
            result.error = QStringLiteral("已取消");
        } else {
            result.error = backendError.isEmpty() ? QStringLiteral("准备远端失败") : backendError;
            result.failed = 1;
        }
        return result;
    }

    SyncManifest manifest;
    QStringList loadWarnings;
    loadManifest(manifestPath(), &manifest, &loadWarnings);
    for (const QString& warning : loadWarnings) {
        if (!result.warnings.contains(warning)) {
            result.warnings.append(warning);
        }
    }
    manifest.targetType = targetTypeKey(config_.targetType);

    const int total = plan.items.size();
    auto failItem = [&](const QString& path, const QString& message) {
        result.failed++;
        SyncIssue issue;
        issue.path = path;
        issue.message = message;
        result.issues.append(issue);
    };

    for (int i = 0; i < plan.items.size(); ++i) {
        if (isCancelRequested()) {
            result.cancelled = true;
            result.error = QStringLiteral("已取消");
            break;
        }
        const SyncPlanItem& item = plan.items.at(i);
        QString phase;
        switch (item.action) {
        case SyncActionType::Upload:
            phase = QStringLiteral("正在上传");
            break;
        case SyncActionType::Download:
            phase = QStringLiteral("正在下载");
            break;
        case SyncActionType::DeleteRemote:
            phase = QStringLiteral("正在删除远端文件");
            break;
        case SyncActionType::DeleteLocal:
            phase = QStringLiteral("正在删除本地文件");
            break;
        case SyncActionType::ConflictCopy:
            phase = QStringLiteral("正在生成冲突副本");
            break;
        }
        reportProgress(i, total, phase, item.path);

        bool okItem = true;
        auto failNow = [&](const QString& message) {
            okItem = false;
            failItem(item.path, message);
        };
        QString err;

        if (item.action == SyncActionType::Upload) {
            QByteArray data;
            QString readError;
            if (!readLocalFileBytes(localDir, item.path, &data, config_.maxFileSize, &readError)) {
                failNow(readError);
            } else {
                const QString hash = syncSha256Hex(data);
                if (!item.localHash.isEmpty() && hash != item.localHash) {
                    failNow(QStringLiteral("本地文件在同步期间发生变化：%1").arg(item.path));
                } else if (!backend->writeFile(item.path, data, &err)) {
                    failNow(err.isEmpty() ? QStringLiteral("上传失败：%1").arg(item.path) : err);
                } else {
                    result.uploaded++;
                    if (item.isNew) {
                        result.added++;
                    } else {
                        result.updated++;
                    }
                    result.bytesTransferred += data.size();
                    ManifestEntry entry;
                    entry.hash = hash;
                    entry.size = data.size();
                    entry.mtimeMs = item.localMtimeMs;
                    manifest.files.insert(item.path, entry);
                }
            }
        } else if (item.action == SyncActionType::Download) {
            QByteArray data;
            if (!backend->readFile(item.path, &data, &err)) {
                failNow(err.isEmpty() ? QStringLiteral("读取远端文件失败：%1").arg(item.path) : err);
            } else if (data.size() > config_.maxFileSize) {
                failNow(QStringLiteral("远端文件超过大小上限：%1").arg(item.path));
            } else {
                const QString hash = syncSha256Hex(data);
                if (!item.remoteHash.isEmpty() && hash != item.remoteHash) {
                    failNow(QStringLiteral("远端文件在同步期间发生变化：%1").arg(item.path));
                } else if (!writeLocalFileAtomic(localDir, item.path, data, &err)) {
                    failNow(err);
                } else {
                    result.downloaded++;
                    if (item.isNew) {
                        result.added++;
                    } else {
                        result.updated++;
                    }
                    result.bytesTransferred += data.size();
                    ManifestEntry entry;
                    entry.hash = hash;
                    entry.size = data.size();
                    entry.mtimeMs = item.remoteMtimeMs;
                    manifest.files.insert(item.path, entry);
                }
            }
        } else if (item.action == SyncActionType::DeleteRemote) {
            if (!backend->removeFile(item.path, &err)) {
                failNow(err.isEmpty() ? QStringLiteral("删除远端文件失败：%1").arg(item.path) : err);
            } else {
                result.deletedRemote++;
                manifest.files.remove(item.path);
            }
        } else if (item.action == SyncActionType::DeleteLocal) {
            if (!removeLocalFileSafe(localDir, item.path, &err)) {
                failNow(err.isEmpty() ? QStringLiteral("删除本地文件失败：%1").arg(item.path) : err);
            } else {
                result.deletedLocal++;
                manifest.files.remove(item.path);
            }
        } else if (item.action == SyncActionType::ConflictCopy) {
            QByteArray remoteData;
            if (!backend->readFile(item.path, &remoteData, &err)) {
                failNow(err.isEmpty() ? QStringLiteral("读取远端冲突内容失败：%1").arg(item.path)
                                      : err);
            } else if (remoteData.size() > config_.maxFileSize) {
                failNow(QStringLiteral("远端文件超过大小上限：%1").arg(item.path));
            } else {
                const QString remoteHash = syncSha256Hex(remoteData);
                if (!item.remoteHash.isEmpty() && remoteHash != item.remoteHash) {
                    failNow(QStringLiteral("远端文件在同步期间发生变化：%1").arg(item.path));
                } else {
                    QByteArray localData;
                    QString localError;
                    if (!readLocalFileBytes(localDir, item.path, &localData, config_.maxFileSize,
                                            &localError)) {
                        failNow(localError);
                    } else {
                        const QString localHash = syncSha256Hex(localData);
                        if (!item.localHash.isEmpty() && localHash != item.localHash) {
                            failNow(QStringLiteral("本地文件在同步期间发生变化：%1").arg(item.path));
                        } else if (item.conflictPath.isEmpty()) {
                            failNow(QStringLiteral("缺少冲突副本路径：%1").arg(item.path));
                        } else if (!writeLocalFileAtomic(localDir, item.conflictPath, remoteData,
                                                         &err)) {
                            failNow(QStringLiteral("写入冲突副本失败：%1").arg(err));
                        } else if (!backend->writeFile(item.conflictPath, remoteData, &err)) {
                            failNow(QStringLiteral("上传冲突副本失败：%1").arg(err));
                        } else {
                            ManifestEntry copyEntry;
                            copyEntry.hash = remoteHash;
                            copyEntry.size = remoteData.size();
                            copyEntry.mtimeMs = item.remoteMtimeMs;
                            manifest.files.insert(item.conflictPath, copyEntry);
                            result.conflictCopies++;
                            if (!backend->writeFile(item.path, localData, &err)) {
                                failNow(QStringLiteral("上传规范文件失败：%1").arg(err));
                            } else {
                                result.uploaded += 2;
                                result.bytesTransferred += localData.size() + remoteData.size();
                                ManifestEntry entry;
                                entry.hash = localHash;
                                entry.size = localData.size();
                                entry.mtimeMs = item.localMtimeMs;
                                manifest.files.insert(item.path, entry);
                            }
                        }
                    }
                }
            }
        }

        Q_UNUSED(okItem);
        reportProgress(i + 1, total, phase, item.path);
    }

    if (!result.cancelled) {
        for (auto it = plan.unchangedHashes.constBegin();
             it != plan.unchangedHashes.constEnd(); ++it) {
            auto existing = manifest.files.find(it.key());
            if (existing == manifest.files.end()) {
                ManifestEntry entry;
                entry.hash = it.value();
                manifest.files.insert(it.key(), entry);
            } else {
                existing->hash = it.value();
            }
        }
        for (const QString& path : plan.removalCandidates) {
            manifest.files.remove(path);
        }
        if (cancelFn()) {
            result.cancelled = true;
            result.error = QStringLiteral("已取消");
        } else if (!backend->finalize(&result, &backendError)) {
            failItem(QString(), backendError.isEmpty() ? QStringLiteral("同步收尾失败")
                                                       : backendError);
        }
    }

    if (!manifestPath().isEmpty()) {
        QString saveError;
        if (saveManifest(manifestPath(), config_, manifest, &saveError)) {
            result.manifestSaved = true;
        } else {
            result.warnings.append(saveError);
            SyncIssue issue;
            issue.message = saveError;
            result.issues.append(issue);
            result.failed++;
            if (result.error.isEmpty()) {
                result.error = saveError;
            }
        }
    }

    if (result.cancelled) {
        result.error = QStringLiteral("已取消");
    }
    if (result.failed > 0 && result.error.isEmpty()) {
        result.error = result.issues.isEmpty() ? QStringLiteral("存在失败项")
                                               : result.issues.first().message;
    }
    result.ok = !result.cancelled && result.failed == 0 && result.error.isEmpty();
    QString finalPhase;
    if (result.cancelled) {
        finalPhase = QStringLiteral("同步已取消");
    } else if (result.ok) {
        finalPhase = QStringLiteral("同步完成");
    } else {
        finalPhase = QStringLiteral("同步失败");
    }
    reportProgress(total, total, finalPhase, QString());
    return result;
}

SyncResult SyncService::runSync()
{
    const SyncPlan plan = preparePlan();
    return runSync(plan);
}

} // namespace qingmo
