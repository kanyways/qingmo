// QingMo - 文档本地历史版本存储实现（SQLite）
#include "knowledge/historystore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>
#include <QVariant>

namespace qingmo {

namespace {

/** 连接名前缀；后缀为 UUID，保证多实例/多次打开互不冲突。 */
const QString kConnectionPrefix = QStringLiteral("qingmo_history_");

/** 写入错误信息（error 可为空）。 */
void setError(QString* error, const QString& message)
{
    if (error) {
        *error = message;
    }
}

/** 清空错误信息（error 可为空）。 */
void clearError(QString* error)
{
    if (error) {
        error->clear();
    }
}

/** 生成唯一的数据库连接名。 */
QString newConnectionName()
{
    return kConnectionPrefix + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

/** 计算规范化文档路径的 SHA-256 摘要，用于 history_versions.doc_hash。 */
QString documentHash(const QString& normalizedPath)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(normalizedPath.toUtf8(), QCryptographicHash::Sha256).toHex());
}

/** 提取 QSqlError 的可读文本。 */
QString sqlErrorText(const QSqlQuery& query)
{
    const QString text = query.lastError().text().trimmed();
    return text.isEmpty() ? QStringLiteral("未知 SQLite 错误") : text;
}

/**
 * 执行 schema 迁移（当前仅 0 -> 1）。
 * 所有建表与 user_version 更新在同一事务中完成，失败回滚。
 */
bool migrateSchema(QSqlDatabase& db, int currentVersion, QString* error)
{
    if (currentVersion >= HistoryStore::kSchemaVersion) {
        return true;
    }
    if (!db.transaction()) {
        setError(error, QStringLiteral("开启 schema 迁移事务失败：%1").arg(db.lastError().text()));
        return false;
    }

    const auto rollbackFail = [&](const QString& message) {
        db.rollback();
        setError(error, message);
        return false;
    };

    if (currentVersion < 1) {
        const QStringList statements = {
            QStringLiteral("CREATE TABLE IF NOT EXISTS history_versions ("
                           "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                           "doc_path TEXT NOT NULL,"
                           "doc_hash TEXT NOT NULL,"
                           "created_at_ms INTEGER NOT NULL,"
                           "content TEXT NOT NULL,"
                           "size_bytes INTEGER NOT NULL,"
                           "content_hash TEXT NOT NULL,"
                           "label TEXT NOT NULL DEFAULT '')"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_history_doc_time "
                           "ON history_versions (doc_hash, created_at_ms DESC, id DESC)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_history_content "
                           "ON history_versions (doc_hash, content_hash)")
        };
        for (const QString& sql : statements) {
            QString statementError;
            bool ok = false;
            {
                QSqlQuery query(db);
                ok = query.exec(sql);
                if (!ok) {
                    statementError = sqlErrorText(query);
                }
            }
            if (!ok) {
                return rollbackFail(QStringLiteral("创建历史版本表结构失败：%1").arg(statementError));
            }
        }
        QString pragmaError;
        bool pragmaOk = false;
        {
            QSqlQuery query(db);
            pragmaOk = query.exec(QStringLiteral("PRAGMA user_version = %1").arg(HistoryStore::kSchemaVersion));
            if (!pragmaOk) {
                pragmaError = sqlErrorText(query);
            }
        }
        if (!pragmaOk) {
            return rollbackFail(QStringLiteral("写入数据库 schema 版本失败：%1").arg(pragmaError));
        }
    }

    if (!db.commit()) {
        const QString commitError = db.lastError().text().trimmed();
        db.rollback();
        setError(error, QStringLiteral("提交 schema 迁移事务失败：%1").arg(commitError));
        return false;
    }
    return true;
}

/**
 * 删除某文档超出 keep 个的最新之外的全部版本。
 * @param keep >=0；0 表示删除全部版本。调用方负责事务边界。
 */
bool pruneRows(QSqlDatabase& db, const QString& docHash, int keep, int* removed, QString* error)
{
    if (removed) {
        *removed = 0;
    }
    if (keep < 0) {
        setError(error, QStringLiteral("保留版本数量不能为负数"));
        return false;
    }
    QString prepareError;
    bool prepared = false;
    QString execError;
    int affected = 0;
    {
        QSqlQuery query(db);
        prepared = query.prepare(QStringLiteral(
            "DELETE FROM history_versions "
            "WHERE doc_hash = ? AND id NOT IN ("
            "SELECT id FROM history_versions WHERE doc_hash = ? "
            "ORDER BY created_at_ms DESC, id DESC LIMIT ?)"));
        if (!prepared) {
            prepareError = sqlErrorText(query);
        } else {
            query.addBindValue(docHash);
            query.addBindValue(docHash);
            query.addBindValue(keep);
            if (!query.exec()) {
                execError = sqlErrorText(query);
            } else {
                affected = query.numRowsAffected();
            }
        }
    }
    if (!prepared) {
        setError(error, QStringLiteral("清理历史版本语句准备失败：%1").arg(prepareError));
        return false;
    }
    if (!execError.isEmpty()) {
        setError(error, QStringLiteral("清理历史版本失败：%1").arg(execError));
        return false;
    }
    if (removed) {
        *removed = affected > 0 ? affected : 0;
    }
    return true;
}

} // namespace

HistoryStore::HistoryStore()
    : HistoryStore(defaultDatabasePath(), kDefaultMaxVersionsPerDocument)
{
}

HistoryStore::HistoryStore(const QString& databasePath, int maxVersionsPerDocument)
    : m_dbPath(databasePath)
    , m_maxVersions(maxVersionsPerDocument)
{
}

HistoryStore::~HistoryStore()
{
    close();
}

QString HistoryStore::defaultDatabasePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty()) {
        return QString();
    }
    return QDir(base).filePath(QStringLiteral("history/history.sqlite"));
}

QString HistoryStore::normalizeDocumentPath(const QString& documentPath)
{
    if (documentPath.trimmed().isEmpty()) {
        return QString();
    }
    const QString absolute = QFileInfo(documentPath).absoluteFilePath();
    if (absolute.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(absolute);
}

QString HistoryStore::contentHash(const QString& content)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(content.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString HistoryStore::databasePath() const
{
    return m_dbPath;
}

int HistoryStore::maxVersionsPerDocument() const
{
    return m_maxVersions;
}

void HistoryStore::setMaxVersionsPerDocument(int limit)
{
    m_maxVersions = limit;
}

bool HistoryStore::isOpen() const
{
    return m_open;
}

QSqlDatabase HistoryStore::connection() const
{
    return QSqlDatabase::database(m_connectionName, false);
}

bool HistoryStore::ensureOpen(QString* error) const
{
    if (!m_open || m_connectionName.isEmpty()) {
        setError(error, QStringLiteral("历史数据库尚未打开"));
        return false;
    }
    const QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.isValid() || !db.isOpen()) {
        setError(error, QStringLiteral("历史数据库连接不可用"));
        return false;
    }
    return true;
}

bool HistoryStore::open(QString* error)
{
    if (m_open) {
        clearError(error);
        return true;
    }
    if (m_dbPath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("历史数据库路径为空"));
        return false;
    }
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        setError(error, QStringLiteral("SQLite 驱动（QSQLITE）不可用，请检查 Qt 插件部署"));
        return false;
    }
    const QString parentDir = QFileInfo(m_dbPath).absolutePath();
    if (parentDir.isEmpty() || !QDir().mkpath(parentDir)) {
        setError(error, QStringLiteral("无法创建历史数据库目录：%1").arg(parentDir));
        return false;
    }

    const QString connName = newConnectionName();
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
    db.setDatabaseName(m_dbPath);
    const auto cleanupFail = [&](const QString& message) {
        if (db.isOpen()) {
            db.close();
        }
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(connName);
        m_connectionName.clear();
        m_open = false;
        setError(error, message);
        return false;
    };

    if (!db.open()) {
        const QString err = db.lastError().text().trimmed();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(connName);
        setError(error, QStringLiteral("打开历史数据库失败：%1").arg(err));
        return false;
    }

    QString busyError;
    bool busyOk = false;
    {
        QSqlQuery query(db);
        busyOk = query.exec(QStringLiteral("PRAGMA busy_timeout = 5000"));
        if (!busyOk) {
            busyError = sqlErrorText(query);
        }
    }
    if (!busyOk) {
        return cleanupFail(QStringLiteral("初始化数据库超时设置失败：%1").arg(busyError));
    }

    int schemaVersion = -1;
    QString versionError;
    {
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral("PRAGMA user_version"))) {
            versionError = sqlErrorText(query);
        } else if (!query.next()) {
            versionError = QStringLiteral("未返回版本号");
        } else {
            schemaVersion = query.value(0).toInt();
        }
    }
    if (!versionError.isEmpty()) {
        return cleanupFail(
            QStringLiteral("读取历史数据库版本失败（文件可能已损坏）：%1").arg(versionError));
    }
    if (schemaVersion < 0) {
        return cleanupFail(QStringLiteral("历史数据库版本无效：%1").arg(schemaVersion));
    }
    if (schemaVersion > kSchemaVersion) {
        return cleanupFail(QStringLiteral("历史数据库版本 %1 高于当前支持版本 %2")
                               .arg(schemaVersion)
                               .arg(kSchemaVersion));
    }
    if (schemaVersion < kSchemaVersion) {
        QString migrateError;
        if (!migrateSchema(db, schemaVersion, &migrateError)) {
            return cleanupFail(migrateError);
        }
    }

    QString verifyError;
    bool verifyOk = false;
    {
        QSqlQuery query(db);
        verifyOk = query.exec(QStringLiteral("SELECT id FROM history_versions LIMIT 1"));
        if (!verifyOk) {
            verifyError = sqlErrorText(query);
        }
    }
    if (!verifyOk) {
        return cleanupFail(QStringLiteral("校验历史版本表结构失败：%1").arg(verifyError));
    }

    m_connectionName = connName;
    m_open = true;
    clearError(error);
    return true;
}

void HistoryStore::close()
{
    if (!m_connectionName.isEmpty()) {
        {
            QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
            if (db.isValid() && db.isOpen()) {
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(m_connectionName);
    }
    m_connectionName.clear();
    m_open = false;
}

bool HistoryStore::saveVersion(const QString& documentPath, const QString& content,
                               const QString& label, HistoryVersion* out,
                               bool* created, QString* error)
{
    if (created) {
        *created = false;
    }
    const QString normPath = normalizeDocumentPath(documentPath);
    if (normPath.isEmpty()) {
        setError(error, QStringLiteral("文档路径不能为空"));
        return false;
    }
    if (!ensureOpen(error)) {
        return false;
    }

    const QString docHash = documentHash(normPath);
    // 统一把 null QString 归一为空串：Qt SQLite 会将 null QString 绑定为 SQL NULL，
    // 从而触发 NOT NULL 约束；空正文属于合法快照内容。
    const QString safeContent = content.isNull() ? QStringLiteral("") : content;
    const QByteArray utf8 = safeContent.toUtf8();
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(utf8, QCryptographicHash::Sha256).toHex());
    const qint64 sizeBytes = static_cast<qint64>(utf8.size());
    const QString trimmedLabel = label.trimmed();
    const QString cleanLabel = trimmedLabel.isNull() ? QStringLiteral("") : trimmedLabel;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QSqlDatabase db = connection();

    // 幂等去重：仅与最近一个版本比较；相同则复用且不修改时间戳/标签
    bool findOk = true;
    QString findError;
    bool foundSame = false;
    HistoryVersion latest;
    {
        QSqlQuery query(db);
        if (!query.prepare(QStringLiteral(
                "SELECT id, doc_path, created_at_ms, content, size_bytes, content_hash, label "
                "FROM history_versions WHERE doc_hash = ? "
                "ORDER BY created_at_ms DESC, id DESC LIMIT 1"))) {
            findOk = false;
            findError = sqlErrorText(query);
        } else {
            query.addBindValue(docHash);
            if (!query.exec()) {
                findOk = false;
                findError = sqlErrorText(query);
            } else if (query.next()) {
                latest.id = query.value(0).toLongLong();
                latest.documentPath = query.value(1).toString();
                latest.createdAtMs = query.value(2).toLongLong();
                latest.content = query.value(3).toString();
                latest.sizeBytes = query.value(4).toLongLong();
                latest.contentHash = query.value(5).toString();
                latest.label = query.value(6).toString();
                foundSame = latest.contentHash == hash;
            }
        }
    }
    if (!findOk) {
        setError(error, QStringLiteral("查询最近历史版本失败：%1").arg(findError));
        return false;
    }
    if (foundSame) {
        if (out) {
            *out = latest;
        }
        if (created) {
            *created = false;
        }
        clearError(error);
        return true;
    }

    if (!db.transaction()) {
        setError(error, QStringLiteral("开启保存事务失败：%1").arg(db.lastError().text().trimmed()));
        return false;
    }

    qint64 newId = 0;
    bool insertOk = true;
    QString failMessage;
    {
        QSqlQuery query(db);
        if (!query.prepare(QStringLiteral(
                "INSERT INTO history_versions "
                "(doc_path, doc_hash, created_at_ms, content, size_bytes, content_hash, label) "
                "VALUES (?, ?, ?, ?, ?, ?, ?)"))) {
            insertOk = false;
            failMessage = QStringLiteral("保存历史版本语句准备失败：%1").arg(sqlErrorText(query));
        } else {
            query.addBindValue(normPath);
            query.addBindValue(docHash);
            query.addBindValue(now);
            query.addBindValue(safeContent);
            query.addBindValue(sizeBytes);
            query.addBindValue(hash);
            query.addBindValue(cleanLabel);
            if (!query.exec()) {
                insertOk = false;
                failMessage = QStringLiteral("写入历史版本失败：%1").arg(sqlErrorText(query));
            } else {
                newId = query.lastInsertId().toLongLong();
                if (newId <= 0) {
                    insertOk = false;
                    failMessage = QStringLiteral("写入历史版本后无法获取版本 id");
                }
            }
        }
    }
    if (insertOk && m_maxVersions > 0) {
        int removed = 0;
        QString pruneError;
        if (!pruneRows(db, docHash, m_maxVersions, &removed, &pruneError)) {
            insertOk = false;
            failMessage = pruneError;
        }
    }
    if (!insertOk) {
        db.rollback();
        setError(error, failMessage);
        return false;
    }
    if (!db.commit()) {
        const QString commitError = db.lastError().text().trimmed();
        db.rollback();
        setError(error, QStringLiteral("提交保存事务失败：%1").arg(commitError));
        return false;
    }

    HistoryVersion saved;
    saved.id = newId;
    saved.documentPath = normPath;
    saved.createdAtMs = now;
    saved.content = safeContent;
    saved.sizeBytes = sizeBytes;
    saved.contentHash = hash;
    saved.label = cleanLabel;
    if (out) {
        *out = saved;
    }
    if (created) {
        *created = true;
    }
    clearError(error);
    return true;
}

QVector<HistoryVersion> HistoryStore::versions(const QString& documentPath, int limit,
                                               QString* error) const
{
    QVector<HistoryVersion> result;
    const QString normPath = normalizeDocumentPath(documentPath);
    if (normPath.isEmpty()) {
        setError(error, QStringLiteral("文档路径不能为空"));
        return result;
    }
    if (!ensureOpen(error)) {
        return result;
    }
    QSqlDatabase db = connection();
    QString sql = QStringLiteral(
        "SELECT id, doc_path, created_at_ms, size_bytes, content_hash, label "
        "FROM history_versions WHERE doc_hash = ? "
        "ORDER BY created_at_ms DESC, id DESC");
    if (limit > 0) {
        sql += QStringLiteral(" LIMIT ?");
    }
    QString queryError;
    bool queryOk = false;
    {
        QSqlQuery query(db);
        if (!query.prepare(sql)) {
            queryError = QStringLiteral("查询历史时间线语句准备失败：%1").arg(sqlErrorText(query));
        } else {
            query.addBindValue(documentHash(normPath));
            if (limit > 0) {
                query.addBindValue(limit);
            }
            if (!query.exec()) {
                queryError = QStringLiteral("查询历史时间线失败：%1").arg(sqlErrorText(query));
            } else {
                queryOk = true;
                while (query.next()) {
                    HistoryVersion version;
                    version.id = query.value(0).toLongLong();
                    version.documentPath = query.value(1).toString();
                    version.createdAtMs = query.value(2).toLongLong();
                    version.sizeBytes = query.value(3).toLongLong();
                    version.contentHash = query.value(4).toString();
                    version.label = query.value(5).toString();
                    result.append(version);
                }
            }
        }
    }
    if (!queryOk) {
        result.clear();
        setError(error, queryError);
        return result;
    }
    clearError(error);
    return result;
}

bool HistoryStore::readVersion(qint64 id, HistoryVersion* out, QString* error) const
{
    if (!out) {
        setError(error, QStringLiteral("输出参数不能为空"));
        return false;
    }
    if (id <= 0) {
        setError(error, QStringLiteral("历史版本 id 无效"));
        return false;
    }
    if (!ensureOpen(error)) {
        return false;
    }
    QSqlDatabase db = connection();
    QString queryError;
    bool queryOk = false;
    HistoryVersion version;
    {
        QSqlQuery query(db);
        if (!query.prepare(QStringLiteral(
                "SELECT id, doc_path, created_at_ms, content, size_bytes, content_hash, label "
                "FROM history_versions WHERE id = ?"))) {
            queryError = QStringLiteral("读取历史版本语句准备失败：%1").arg(sqlErrorText(query));
        } else {
            query.addBindValue(id);
            if (!query.exec()) {
                queryError = QStringLiteral("读取历史版本失败：%1").arg(sqlErrorText(query));
            } else if (!query.next()) {
                queryError = QStringLiteral("未找到历史版本：%1").arg(id);
            } else {
                queryOk = true;
                version.id = query.value(0).toLongLong();
                version.documentPath = query.value(1).toString();
                version.createdAtMs = query.value(2).toLongLong();
                version.content = query.value(3).toString();
                version.sizeBytes = query.value(4).toLongLong();
                version.contentHash = query.value(5).toString();
                version.label = query.value(6).toString();
            }
        }
    }
    if (!queryOk) {
        setError(error, queryError);
        return false;
    }
    *out = version;
    clearError(error);
    return true;
}

bool HistoryStore::restore(qint64 id, QString* content, QString* error) const
{
    HistoryVersion version;
    if (!readVersion(id, &version, error)) {
        return false;
    }
    if (content) {
        *content = version.content;
    }
    clearError(error);
    return true;
}

bool HistoryStore::removeVersion(qint64 id, QString* error)
{
    if (id <= 0) {
        setError(error, QStringLiteral("历史版本 id 无效"));
        return false;
    }
    if (!ensureOpen(error)) {
        return false;
    }
    QSqlDatabase db = connection();
    QString queryError;
    bool queryOk = false;
    int affected = 0;
    {
        QSqlQuery query(db);
        if (!query.prepare(QStringLiteral("DELETE FROM history_versions WHERE id = ?"))) {
            queryError = QStringLiteral("删除历史版本语句准备失败：%1").arg(sqlErrorText(query));
        } else {
            query.addBindValue(id);
            if (!query.exec()) {
                queryError = QStringLiteral("删除历史版本失败：%1").arg(sqlErrorText(query));
            } else {
                queryOk = true;
                affected = query.numRowsAffected();
            }
        }
    }
    if (!queryOk) {
        setError(error, queryError);
        return false;
    }
    if (affected <= 0) {
        setError(error, QStringLiteral("未找到历史版本：%1").arg(id));
        return false;
    }
    clearError(error);
    return true;
}

int HistoryStore::clearDocument(const QString& documentPath, QString* error)
{
    const QString normPath = normalizeDocumentPath(documentPath);
    if (normPath.isEmpty()) {
        setError(error, QStringLiteral("文档路径不能为空"));
        return -1;
    }
    if (!ensureOpen(error)) {
        return -1;
    }
    QSqlDatabase db = connection();
    QString queryError;
    bool queryOk = false;
    int affected = 0;
    {
        QSqlQuery query(db);
        if (!query.prepare(QStringLiteral("DELETE FROM history_versions WHERE doc_hash = ?"))) {
            queryError = QStringLiteral("清空历史版本语句准备失败：%1").arg(sqlErrorText(query));
        } else {
            query.addBindValue(documentHash(normPath));
            if (!query.exec()) {
                queryError = QStringLiteral("清空历史版本失败：%1").arg(sqlErrorText(query));
            } else {
                queryOk = true;
                affected = query.numRowsAffected();
            }
        }
    }
    if (!queryOk) {
        setError(error, queryError);
        return -1;
    }
    clearError(error);
    return affected > 0 ? affected : 0;
}

int HistoryStore::prune(const QString& documentPath, int keep, QString* error)
{
    const QString normPath = normalizeDocumentPath(documentPath);
    if (normPath.isEmpty()) {
        setError(error, QStringLiteral("文档路径不能为空"));
        return -1;
    }
    if (!ensureOpen(error)) {
        return -1;
    }
    const int keepCount = keep < 0 ? m_maxVersions : keep;
    if (keep < 0 && keepCount <= 0) {
        // store 配置为不限版本数，无需清理
        clearError(error);
        return 0;
    }
    QSqlDatabase db = connection();
    if (!db.transaction()) {
        setError(error, QStringLiteral("开启清理事务失败：%1").arg(db.lastError().text().trimmed()));
        return -1;
    }
    int removed = 0;
    QString pruneError;
    if (!pruneRows(db, documentHash(normPath), keepCount, &removed, &pruneError)) {
        db.rollback();
        setError(error, pruneError);
        return -1;
    }
    if (!db.commit()) {
        const QString commitError = db.lastError().text().trimmed();
        db.rollback();
        setError(error, QStringLiteral("提交清理事务失败：%1").arg(commitError));
        return -1;
    }
    clearError(error);
    return removed;
}

int HistoryStore::versionCount(const QString& documentPath, QString* error) const
{
    const QString normPath = normalizeDocumentPath(documentPath);
    if (normPath.isEmpty()) {
        setError(error, QStringLiteral("文档路径不能为空"));
        return -1;
    }
    if (!ensureOpen(error)) {
        return -1;
    }
    QSqlDatabase db = connection();
    QString queryError;
    bool queryOk = false;
    int count = 0;
    {
        QSqlQuery query(db);
        if (!query.prepare(QStringLiteral(
                "SELECT COUNT(*) FROM history_versions WHERE doc_hash = ?"))) {
            queryError = QStringLiteral("统计历史版本语句准备失败：%1").arg(sqlErrorText(query));
        } else {
            query.addBindValue(documentHash(normPath));
            if (!query.exec()) {
                queryError = QStringLiteral("统计历史版本失败：%1").arg(sqlErrorText(query));
            } else if (!query.next()) {
                queryError = QStringLiteral("统计历史版本失败：未返回结果");
            } else {
                queryOk = true;
                count = query.value(0).toInt();
            }
        }
    }
    if (!queryOk) {
        setError(error, queryError);
        return -1;
    }
    clearError(error);
    return count;
}

QStringList HistoryStore::documents(QString* error) const
{
    QStringList result;
    if (!ensureOpen(error)) {
        return result;
    }
    QSqlDatabase db = connection();
    QString queryError;
    bool queryOk = false;
    {
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral(
                "SELECT DISTINCT doc_path FROM history_versions ORDER BY doc_path ASC"))) {
            queryError = QStringLiteral("查询历史文档列表失败：%1").arg(sqlErrorText(query));
        } else {
            queryOk = true;
            while (query.next()) {
                result.append(query.value(0).toString());
            }
        }
    }
    if (!queryOk) {
        result.clear();
        setError(error, queryError);
        return result;
    }
    clearError(error);
    return result;
}

} // namespace qingmo
