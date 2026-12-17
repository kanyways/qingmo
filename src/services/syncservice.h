// QingMo - 同步与备份核心服务（本地文件夹 / WebDAV / Git 后端，备份与双向同步）
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

class QNetworkAccessManager;

namespace qingmo {

/** 同步远端目标类型。 */
enum class SyncTargetType {
    /** 本地文件夹（递归列目录/读写/删除）。 */
    LocalDirectory = 0,
    /** WebDAV（HTTP Basic Auth，QtNetwork 同步等待实现）。 */
    WebDav = 1,
    /** Git 本地仓库（QProcess 调用系统 git，可选 pull/push）。 */
    Git = 2
};

/** 同步方向。 */
enum class SyncDirection {
    /** 备份：单向本地 → 远端（增量镜像，跳过相同内容）。 */
    Backup = 0,
    /** 双向同步：远端 ↔ 本地，按基线判断修改/删除/冲突。 */
    TwoWay = 1
};

/** 冲突处理策略。 */
enum class ConflictPolicy {
    /** 比较修改时间：远端更新则下载，否则上传（相同时间取本地）。 */
    KeepNewest = 0,
    /** 保留本地并覆盖远端。 */
    KeepLocal = 1,
    /** 保留远端并覆盖本地。 */
    KeepRemote = 2,
    /** 规范路径保留本地并上传，远端内容另存为 .conflict-YYYYMMDD-HHMMSS 副本并同步到两端。 */
    RenameConflictCopy = 3
};

/** 同步计划动作。 */
enum class SyncActionType {
    /** 本地 → 远端。 */
    Upload = 0,
    /** 远端 → 本地。 */
    Download = 1,
    /** 删除远端文件。 */
    DeleteRemote = 2,
    /** 删除本地文件。 */
    DeleteLocal = 3,
    /** 生成冲突副本：规范路径保留本地，远端内容写入副本并同步到两端。 */
    ConflictCopy = 4
};

/** 同步配置（密码字段仅驻留内存，不持久化、不写日志）。 */
struct SyncSettings {
    /** 工作区/本地源目录（绝对或相对路径，必须存在）。 */
    QString localDir;
    /** 远端目标类型。 */
    SyncTargetType targetType = SyncTargetType::LocalDirectory;
    /** LocalDirectory 目标目录。 */
    QString localTargetDir;
    /** WebDAV 基础 URL（http/https，可含路径前缀）。 */
    QString webdavUrl;
    /** WebDAV 用户名（可空，匿名访问）。 */
    QString webdavUsername;
    /** WebDAV 密码（仅内存，不落盘明文）。 */
    QString webdavPassword;
    /** Git 远端 URL（可选；认证交给系统 git/credential helper）。 */
    QString gitRemoteUrl;
    /** Git 分支（初始化仓库与推送目标；默认 main）。 */
    QString gitBranch = QStringLiteral("main");
    /** 独立 Git 仓库工作树目录；空表示直接使用 localDir 作为仓库。 */
    QString gitRepoDir;
    /** Git 可执行文件名或路径（默认 git，可注入测试）。 */
    QString gitExecutable = QStringLiteral("git");
    /** 计划前是否执行 git pull --rebase（需远端与已有分支）。 */
    bool gitPullRebase = false;
    /** 同步后是否执行 git push（需远端 URL）。 */
    bool gitPush = false;
    /** 同步方向。 */
    SyncDirection direction = SyncDirection::Backup;
    /** 冲突策略。 */
    ConflictPolicy conflictPolicy = ConflictPolicy::KeepNewest;
    /** 是否传播删除（默认 false：不自动删除另一端文件）。 */
    bool propagateDeletions = false;
    /** 是否同步图片/附件资源。 */
    bool syncAssets = true;
    /** 视为 Markdown 文本的扩展名（小写、不含点；可配置）。 */
    QStringList markdownExtensions = {QStringLiteral("md"), QStringLiteral("markdown"),
                                      QStringLiteral("mdown"), QStringLiteral("mkd"),
                                      QStringLiteral("txt")};
    /** 视为资源附件的扩展名（小写、不含点；syncAssets 为 true 时生效）。 */
    QStringList assetExtensions = {QStringLiteral("png"), QStringLiteral("jpg"),
                                   QStringLiteral("jpeg"), QStringLiteral("gif"),
                                   QStringLiteral("webp"), QStringLiteral("svg"),
                                   QStringLiteral("bmp"), QStringLiteral("ico"),
                                   QStringLiteral("tif"), QStringLiteral("tiff"),
                                   QStringLiteral("pdf")};
    /** 单文件大小上限（字节，默认 50 MiB）。 */
    qint64 maxFileSize = 50LL * 1024 * 1024;
    /** 单侧文件数量上限（默认 10000）。 */
    int maxFileCount = 10000;
    /** WebDAV/Git 单次命令或请求超时（毫秒，默认 15s）。 */
    int timeoutMs = 15000;
    /** WebDAV 响应体大小上限（字节，默认 64 MiB）。 */
    qint64 maxResponseBytes = 64LL * 1024 * 1024;
    /** 同步清单路径；空则使用 <localDir>/.qingmo-sync-manifest.json。 */
    QString manifestPath;
};

/** 同步进度（current/total 为计划项粒度；total 为 0 表示阶段提示）。 */
struct SyncProgress {
    /** 已完成/当前项序号。 */
    int current = 0;
    /** 总项数。 */
    int total = 0;
    /** 阶段中文文案（如「正在上传」）。 */
    QString phase;
    /** 当前处理的相对路径（可空）。 */
    QString path;
};

/** 单个文件级错误/告警。 */
struct SyncIssue {
    /** 相关相对路径（可空）。 */
    QString path;
    /** 中文错误描述。 */
    QString message;
};

/** 同步计划中的单项操作。 */
struct SyncPlanItem {
    /** 规范化相对路径（/ 分隔，UTF-8）。 */
    QString path;
    /** 动作类型。 */
    SyncActionType action = SyncActionType::Upload;
    /** 是否由冲突策略产生。 */
    bool conflict = false;
    /** 目标侧原本不存在（新增）还是覆盖已有文件（更新）。 */
    bool isNew = false;
    /** 中文原因说明（用于 UI tooltip / 诊断）。 */
    QString reason;
    /** RenameConflictCopy 生成的冲突副本相对路径（仅 ConflictCopy 使用）。 */
    QString conflictPath;
    /** 本地文件大小（字节，缺失为 0）。 */
    qint64 localSize = 0;
    /** 远端文件大小（字节，缺失为 0）。 */
    qint64 remoteSize = 0;
    /** 本地修改时间（毫秒时间戳，缺失为 0）。 */
    qint64 localMtimeMs = 0;
    /** 远端修改时间（毫秒时间戳，缺失为 0）。 */
    qint64 remoteMtimeMs = 0;
    /** 本地内容 SHA-256（小写十六进制，缺失为空）。 */
    QString localHash;
    /** 远端内容 SHA-256（小写十六进制，缺失为空）。 */
    QString remoteHash;
};

/** 同步计划（preparePlan 输出，可交给 runSync 执行）。 */
struct SyncPlan {
    /** 计划是否成功生成。 */
    bool ok = false;
    /** 是否被用户取消（生成计划阶段）。 */
    bool cancelled = false;
    /** 失败原因（ok=false 时非空）。 */
    QString error;
    /** 本次计划使用的同步方向。 */
    SyncDirection direction = SyncDirection::Backup;
    /** 需要执行的操作（不含无变化/跳过项）。 */
    QVector<SyncPlanItem> items;
    /** 两端内容一致的文件数。 */
    int unchanged = 0;
    /** 跳过（超限/符号链接/删除不传播等）的文件数。 */
    int skipped = 0;
    /** 冲突数（按策略处理，含生成副本）。 */
    int conflicts = 0;
    /** 中文告警（manifest 损坏、超限、符号链接等）。 */
    QStringList warnings;
    /** 两端一致、需要在执行后写入基线的 路径 → SHA-256。 */
    QHash<QString, QString> unchangedHashes;
    /** 两端都不存在、需要从基线移除的路径。 */
    QStringList removalCandidates;
};

/** 同步执行结果与计数摘要。 */
struct SyncResult {
    /** 是否全部成功（无失败、未取消）。 */
    bool ok = false;
    /** 是否被取消。 */
    bool cancelled = false;
    /** 总体错误（致命错误或首个失败项消息）。 */
    QString error;
    /** 本次方向。 */
    SyncDirection direction = SyncDirection::Backup;
    /** 成功上传（写入远端）的次数。 */
    int uploaded = 0;
    /** 成功下载（写入本地）的次数。 */
    int downloaded = 0;
    /** 成功删除远端文件数。 */
    int deletedRemote = 0;
    /** 成功删除本地文件数。 */
    int deletedLocal = 0;
    /** 生成并同步的冲突副本数。 */
    int conflictCopies = 0;
    /** 计划中按策略处理的冲突数。 */
    int conflicts = 0;
    /** 目标侧原本不存在的新增文件数（上传/下载）。 */
    int added = 0;
    /** 覆盖已存在文件的更新数（上传/下载）。 */
    int updated = 0;
    /** 跳过文件数。 */
    int skipped = 0;
    /** 两端一致未改动文件数。 */
    int unchanged = 0;
    /** 失败项数。 */
    int failed = 0;
    /** 传输字节数（上传+下载+冲突副本）。 */
    qint64 bytesTransferred = 0;
    /** Git 后端本次是否产生提交。 */
    bool gitCommitted = false;
    /** Git 后端本次是否执行推送成功。 */
    bool gitPushed = false;
    /** Git 后端最新提交短哈希/完整哈希（可空）。 */
    QString gitCommitHash;
    /** manifest 是否已成功保存。 */
    bool manifestSaved = false;
    /** 文件级错误列表。 */
    QVector<SyncIssue> issues;
    /** 告警列表。 */
    QStringList warnings;
    /** 本次计划项副本（便于 UI 展示）。 */
    QVector<SyncPlanItem> items;
};

/** 计算默认 manifest 路径（localDir 为空返回空串）。 */
QString defaultSyncManifestPath(const QString& localDir);

/**
 * 把任意输入路径规范化为安全的相对路径（/ 分隔）。
 * 拒绝空路径、绝对路径、`.`/`..` 段、空段、反斜杠、Windows 非法字符（<>:"|?*）、
 * 控制字符、结尾点/空格与 Windows 保留名；限制单段/总长。
 * @param input 待规范化路径。
 * @param normalized 成功时写入规范化结果（失败时清空）。
 * @param error 失败时写入中文原因（可空）。
 * @return 是否合法。
 */
bool normalizeSyncRelativePath(const QString& input, QString* normalized, QString* error = nullptr);

/** 计算字节内容的 SHA-256 小写十六进制字符串。 */
QString syncSha256Hex(const QByteArray& data);

/** 校验 WebDAV URL（http/https、host 非空、无空白与内嵌凭据）；失败写入中文原因。 */
bool validateWebDavUrl(const QString& url, QString* error = nullptr);

/** 校验 Git 远端 URL（可空；禁止以 - 开头、空白/控制字符、内嵌凭据）。 */
bool validateGitRemoteUrl(const QString& url, QString* error = nullptr);

/** 校验 Git 分支名（可空；禁止非法 ref 字符与以 - 开头）。 */
bool validateGitBranchName(const QString& branch, QString* error = nullptr);

/** 同步动作的中文显示名（UI 与测试共用）。 */
QString syncActionDisplayName(SyncActionType action, bool isNew = false, bool conflict = false);

/** 同步目标类型键名（manifest 用：local/webdav/git）。 */
QString syncTargetTypeKey(SyncTargetType type);

/**
 * 同步/备份核心服务（可重入但单实例同一时刻只应执行一个任务）。
 *
 * 典型调用：
 *   SyncService service(config);
 *   service.setProgressCallback(...);
 *   SyncPlan plan = service.preparePlan();
 *   if (plan.ok) { SyncResult result = service.runSync(plan); }
 *
 * 线程模型：方法本身阻塞执行；UI 可放在工作线程调用（回调在调用线程触发），
 * cancel 通过原子标志 + 轮询检查实现。密码仅保存在 config_ 内存中。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class SyncService
{
public:
    /** 进度回调。 */
    using ProgressCallback = std::function<void(const SyncProgress&)>;
    /** 取消检查回调（返回 true 表示请求取消）。 */
    using CancelCallback = std::function<bool()>;

    /**
     * 构造服务。
     * @param config 同步配置（默认为空配置）。
     */
    explicit SyncService(const SyncSettings& config = SyncSettings());
    virtual ~SyncService();

    /** 更新配置（不触发同步）。 */
    void setConfig(const SyncSettings& config);
    /** 返回当前配置。 */
    const SyncSettings& config() const { return config_; }

    /** 注入时钟（用于冲突副本时间戳与 Git 提交信息；默认当前 UTC 时间）。 */
    void setClock(std::function<QDateTime()> clock);
    /** 设置进度回调（应在执行线程调用；可空）。 */
    void setProgressCallback(ProgressCallback callback);
    /** 设置额外取消检查回调（可空）。 */
    void setCancelCallback(CancelCallback callback);
    /**
     * 注入 QNetworkAccessManager（非拥有；仅同线程调用时使用）。
     * 为空时 WebDAV 后端在调用线程自行创建。
     */
    void setNetworkAccessManager(QNetworkAccessManager* manager);

    /** 请求取消当前/下一次执行。 */
    void requestCancel();
    /** 清除取消标志（开始新任务前调用）。 */
    void resetCancel();
    /** 是否已请求取消（含 cancelCallback 结果）。 */
    bool isCancelRequested() const;

    /**
     * 测试目标连通性/预检。
     * @param detail 成功时写入中文状态说明，失败时写入中文错误。
     * @return 是否通过。
     */
    virtual bool testConnection(QString* detail = nullptr);

    /** 生成同步计划（只读分析；会加载 manifest、准备后端/拉取 Git）。 */
    virtual SyncPlan preparePlan();

    /** 执行给定计划（会重新加载 manifest、准备后端但不重复拉取、执行动作并保存 manifest）。 */
    virtual SyncResult runSync(const SyncPlan& plan);

    /** 便捷入口：preparePlan 后执行；计划失败/取消时返回对应结果。 */
    virtual SyncResult runSync();

    /** 当前配置对应的 manifest 路径（空配置返回空串）。 */
    QString manifestPath() const;

protected:
    /** 触发进度回调（空回调安全）。 */
    void reportProgress(int current, int total, const QString& phase,
                        const QString& path = QString());
    /** 触发进度回调。 */
    void reportProgress(const SyncProgress& progress);
    /** 当前 UTC 时间（使用注入时钟或系统时钟）。 */
    QDateTime nowUtc() const;

private:
    /** 当前配置。 */
    SyncSettings config_;
    /** 进度回调。 */
    ProgressCallback progressCallback_;
    /** 额外取消回调。 */
    CancelCallback cancelCallback_;
    /** 可注入时钟。 */
    std::function<QDateTime()> clock_;
    /** 可注入网络管理器（非拥有）。 */
    QNetworkAccessManager* networkAccessManager_ = nullptr;
    /** 取消标志。 */
    mutable std::atomic<bool> cancelRequested_{false};
};

} // namespace qingmo
