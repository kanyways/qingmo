// QingMo - 文档本地历史版本存储（SQLite，纯 QtCore）
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

class QSqlDatabase;

namespace qingmo {

/** 一份文档历史版本快照。 */
struct HistoryVersion {
    /** 版本自增 id。 */
    qint64 id = 0;
    /** 规范化后的文档绝对路径。 */
    QString documentPath;
    /** 快照创建时间（UTC epoch 毫秒）。 */
    qint64 createdAtMs = 0;
    /** 文档正文；时间线列表查询不填充，读取单版本或保存结果时填充。 */
    QString content;
    /** 正文 UTF-8 字节数。 */
    qint64 sizeBytes = 0;
    /** 正文 SHA-256 十六进制摘要。 */
    QString contentHash;
    /** 可选标签或保存原因（如“保存”“手动快照”）。 */
    QString label;
};

/**
 * 文档本地历史版本存储（SQLite）。
 *
 * 设计约定：
 * - 每个实例使用独立连接名（qingmo_history_<uuid>），close/析构时按 QSqlDatabase 规范移除连接；
 * - 数据库默认位于 <AppDataLocation>/history/history.sqlite，构造可注入自定义路径便于测试；
 * - schema 版本记录在 PRAGMA user_version（当前 1），版本过高或文件损坏返回错误不崩溃；
 * - 文档以规范化绝对路径标识，同时保存路径及其 SHA-256 摘要（doc_hash）用于索引；
 * - 幂等去重：与最近版本内容哈希相同则不新增、不改写已有时间戳，直接返回最近版本 id；
 * - 单文档保留上限默认 200 个版本（可注入，<=0 表示不限），保存时同事务内清理最旧版本；
 * - 保存/清理使用显式事务，任一步失败都会回滚；所有值通过绑定参数写入，杜绝 SQL 注入；
 * - 实例与其所在线程绑定，请勿跨线程共享同一实例；多个实例可访问同一数据库文件。
 */
class HistoryStore
{
public:
    /** 单文档默认保留的最大版本数。 */
    static constexpr int kDefaultMaxVersionsPerDocument = 200;
    /** 当前 SQLite schema 版本。 */
    static constexpr int kSchemaVersion = 1;

    /** 使用默认数据库路径与默认保留上限构造。 */
    HistoryStore();
    /**
     * 指定数据库文件路径与单文档保留上限构造（不立即打开数据库）。
     * @param databasePath SQLite 文件路径；传入空路径时 open 会失败。
     * @param maxVersionsPerDocument 单文档最多保留版本数；<=0 表示不限制。
     */
    explicit HistoryStore(const QString& databasePath,
                          int maxVersionsPerDocument = kDefaultMaxVersionsPerDocument);
    /** 关闭连接并清理资源。 */
    ~HistoryStore();

    HistoryStore(const HistoryStore&) = delete;
    HistoryStore& operator=(const HistoryStore&) = delete;

    /** 默认数据库路径：<AppDataLocation>/history/history.sqlite。 */
    static QString defaultDatabasePath();
    /** 规范化文档路径为绝对 clean 路径；空白输入返回空串。 */
    static QString normalizeDocumentPath(const QString& documentPath);
    /** 计算正文 SHA-256 十六进制摘要（按 UTF-8 编码）。 */
    static QString contentHash(const QString& content);

    /** 返回构造时指定的数据库路径。 */
    QString databasePath() const;
    /** 返回单文档保留上限（<=0 表示不限）。 */
    int maxVersionsPerDocument() const;
    /** 修改单文档保留上限（<=0 表示不限），下次保存时生效。 */
    void setMaxVersionsPerDocument(int limit);
    /** 数据库连接当前是否已打开。 */
    bool isOpen() const;

    /**
     * 打开数据库并初始化/迁移 schema；已打开时直接返回 true。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool open(QString* error = nullptr);
    /** 关闭并移除本实例的数据库连接。 */
    void close();

    /**
     * 保存文档快照。
     *
     * 去重策略：若该文档最近一个版本与本次内容的 SHA-256 相同，则不新增版本、
     * 不更新已有版本的时间戳或标签，直接复用最近版本（created=false）。
     * 否则在事务内插入新版本，并按保留上限清理该文档最旧版本。
     *
     * @param documentPath 文档路径（内部会规范化）。
     * @param content 文档正文（UTF-8 文本，允许为空）。
     * @param label 可选标签/原因（会去除首尾空白）。
     * @param out 非空时写入版本元数据（含正文）。
     * @param created 非空时写入是否新建了版本。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 成功（新建或命中去重）返回 true。
     */
    bool saveVersion(const QString& documentPath, const QString& content,
                     const QString& label = QString(), HistoryVersion* out = nullptr,
                     bool* created = nullptr, QString* error = nullptr);

    /**
     * 按文档列出时间线（created_at_ms 倒序，同时间按 id 倒序）。
     * @param limit 最多返回条数；<=0 返回全部。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 版本元数据列表（不加载 content 字段，避免大文本占用内存）。
     */
    QVector<HistoryVersion> versions(const QString& documentPath, int limit = 100,
                                     QString* error = nullptr) const;

    /**
     * 读取指定版本（含正文）。
     * @param error 失败（不存在/未打开/查询失败）时写入错误信息。
     */
    bool readVersion(qint64 id, HistoryVersion* out, QString* error = nullptr) const;

    /**
     * 恢复指定版本：返回该版本正文，不自动写回原文件。
     * @param content 成功后写入正文。
     */
    bool restore(qint64 id, QString* content, QString* error = nullptr) const;

    /** 删除单个版本；不存在返回 false 并写入错误信息。 */
    bool removeVersion(qint64 id, QString* error = nullptr);

    /** 删除某文档的全部历史版本；返回删除数量，失败返回 -1。 */
    int clearDocument(const QString& documentPath, QString* error = nullptr);

    /**
     * 清理某文档超出保留数量的旧版本。
     * @param keep <0 使用 store 配置上限（配置 <=0 时不清理）；0 删除该文档全部版本；
     *             >0 仅保留最新 keep 个版本。
     * @return 实际删除数量；失败返回 -1。
     */
    int prune(const QString& documentPath, int keep = -1, QString* error = nullptr);

    /** 统计某文档的版本数量；失败返回 -1。 */
    int versionCount(const QString& documentPath, QString* error = nullptr) const;

    /** 列出存在历史版本的文档路径（升序）。 */
    QStringList documents(QString* error = nullptr) const;

private:
    /** 确认连接可用；未打开时填写错误信息并返回 false。 */
    bool ensureOpen(QString* error) const;
    /** 返回本实例的数据库连接副本；未建立时返回无效连接。 */
    QSqlDatabase connection() const;

    /** 数据库文件路径。 */
    QString m_dbPath;
    /** 当前连接名（未打开时为空）。 */
    QString m_connectionName;
    /** 单文档保留上限（<=0 表示不限）。 */
    int m_maxVersions = kDefaultMaxVersionsPerDocument;
    /** 是否已成功打开。 */
    bool m_open = false;
};

} // namespace qingmo
