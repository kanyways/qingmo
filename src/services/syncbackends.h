// QingMo - 同步后端内部接口与本地文件安全辅助（供 syncservice 与测试使用）
#pragma once

#include "services/syncservice.h"

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

class QNetworkAccessManager;
class QUrl;

namespace qingmo {

/** 远端列目录返回的单个文件元数据（哈希由服务按需读取计算）。 */
struct RemoteFileInfo {
    /** 规范化相对路径。 */
    QString path;
    /** 文件大小（字节；未知为 -1）。 */
    qint64 size = -1;
    /** 修改时间（毫秒时间戳；未知为 0）。 */
    qint64 mtimeMs = 0;
};

/** 同步后端抽象：LocalDirectory / WebDAV / Git。 */
class SyncBackend
{
public:
    virtual ~SyncBackend() = default;

    /**
     * 准备后端（校验根目录/创建远端目录/初始化 Git 仓库/可选拉取）。
     * @param forPlanning true 表示在生成计划前调用（Git 可执行 pull）。
     * @param error 失败时写入中文原因。
     * @return 是否成功。
     */
    virtual bool prepare(bool forPlanning, QString* error) = 0;

    /**
     * 测试连接/预检。
     * @param detail 成功为中文状态说明，失败为中文错误。
     * @return 是否通过。
     */
    virtual bool testConnection(QString* detail) = 0;

    /**
     * 列出远端可同步文件（已过滤隐藏/临时/扩展名；符号链接等记录到 warnings）。
     * @param files 输出文件元数据列表。
     * @param warnings 输出中文告警（可空）。
     * @param error 失败时写入中文原因。
     * @return 是否成功。
     */
    virtual bool listFiles(QVector<RemoteFileInfo>* files, QStringList* warnings, QString* error) = 0;

    /**
     * 读取远端文件全部字节。
     * @param relativePath 规范化相对路径。
     * @param data 输出内容。
     * @param error 失败时写入中文原因。
     * @return 是否成功。
     */
    virtual bool readFile(const QString& relativePath, QByteArray* data, QString* error) = 0;

    /**
     * 写入远端文件（原子覆盖；必要时创建父目录）。
     * @param relativePath 规范化相对路径。
     * @param data 文件内容。
     * @param error 失败时写入中文原因。
     * @return 是否成功。
     */
    virtual bool writeFile(const QString& relativePath, const QByteArray& data, QString* error) = 0;

    /**
     * 删除远端文件。
     * @param relativePath 规范化相对路径。
     * @param error 失败时写入中文原因。
     * @return 是否成功。
     */
    virtual bool removeFile(const QString& relativePath, QString* error) = 0;

    /**
     * 文件操作完成后的收尾（Git：git add/commit/可选 push；其他后端无操作）。
     * @param result 同步结果（写入 gitCommitted/gitPushed/gitCommitHash）。
     * @param error 失败时写入中文原因。
     * @return 是否成功。
     */
    virtual bool finalize(SyncResult* result, QString* error) = 0;

    /** 后端类型键名（local/webdav/git）。 */
    virtual QString typeName() const = 0;
};

/** 取消检查函数。 */
using SyncCancelFn = std::function<bool()>;
/** 时钟函数。 */
using SyncClockFn = std::function<QDateTime()>;

/**
 * 按配置创建后端并做基础配置校验。
 * @param config 同步配置。
 * @param clock 时钟（Git 提交信息等）。
 * @param manager 可注入 QNetworkAccessManager（非拥有，可空）。
 * @param cancelled 取消检查函数。
 * @param error 失败时写入中文原因。
 * @return 后端实例；失败返回 nullptr。
 */
std::unique_ptr<SyncBackend> createSyncBackend(const SyncSettings& config, SyncClockFn clock,
                                               QNetworkAccessManager* manager,
                                               SyncCancelFn cancelled, QString* error);

/** 判断文件名是否隐藏或临时文件（跳过规则）。 */
bool isHiddenOrTempFileName(const QString& fileName);

/** 判断相对路径是否属于可同步文件（路径安全 + 非隐藏/临时 + 允许扩展名）。 */
bool isSyncableRelativePath(const QString& relativePath, const SyncSettings& config);

/**
 * 递归扫描本地目录中的可同步文件（不跟随符号链接；符号链接/非法路径记入 warnings）。
 * @param root 根目录。
 * @param config 配置（扩展名与资源开关）。
 * @param files 输出文件列表（按路径排序）。
 * @param warnings 输出告警（可空）。
 * @param cancelled 取消检查（可空）。
 * @param error 根目录不可用等致命错误。
 * @return 是否成功（取消时返回已扫描部分并成功）。
 */
bool scanLocalSyncFiles(const QString& root, const SyncSettings& config,
                        QVector<RemoteFileInfo>* files, QStringList* warnings,
                        const SyncCancelFn& cancelled, QString* error);

/**
 * 计算本地文件 SHA-256 与大小（流式读取）。
 * @param absolutePath 绝对路径。
 * @param hashHex 输出小写十六进制 SHA-256。
 * @param sizeOut 输出实际字节数（可空）。
 * @param error 失败时写入中文原因。
 * @return 是否成功。
 */
bool sha256LocalFile(const QString& absolutePath, QString* hashHex, qint64* sizeOut,
                     QString* error);

/**
 * 安全解析本地同步路径（逐段检查符号链接并拒绝逃逸根目录）。
 * @param root 根目录。
 * @param relativePath 规范化相对路径。
 * @param allowMissing 是否允许最终文件/中间目录尚不存在（用于写入）。
 * @param absoluteOut 输出绝对路径。
 * @param error 失败时写入中文原因。
 * @return 是否成功。
 */
bool resolveLocalSyncPath(const QString& root, const QString& relativePath, bool allowMissing,
                          QString* absoluteOut, QString* error);

/**
 * 从本地根目录读取文件（拒绝符号链接/越界；可选字节上限）。
 * @param root 根目录。
 * @param relativePath 相对路径。
 * @param data 输出内容。
 * @param maxBytes 最大允许字节数（<0 表示不限制）。
 * @param error 失败时写入中文原因。
 * @return 是否成功。
 */
bool readLocalFileBytes(const QString& root, const QString& relativePath, QByteArray* data,
                        qint64 maxBytes, QString* error);

/**
 * 原子写入本地文件（QSaveFile；自动创建父目录；拒绝符号链接组件）。
 * @param root 根目录。
 * @param relativePath 相对路径。
 * @param data 写入内容。
 * @param error 失败时写入中文原因。
 * @return 是否成功。
 */
bool writeLocalFileAtomic(const QString& root, const QString& relativePath, const QByteArray& data,
                          QString* error);

/**
 * 安全删除本地文件（拒绝符号链接/目录；文件不存在视为成功）。
 * @param root 根目录。
 * @param relativePath 相对路径。
 * @param error 失败时写入中文原因。
 * @return 是否成功。
 */
bool removeLocalFileSafe(const QString& root, const QString& relativePath, QString* error);

} // namespace qingmo
