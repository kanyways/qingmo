// QingMo - 数据库视图配置存储实现（多视图 JSON 持久化）
#include "knowledge/databaseviewstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>

namespace qingmo {

namespace {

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

/** 将 null QString 归一为非 null 空串，避免写入 JSON 时变成 null。 */
QString nonNullString(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

/** 规范化标签列表：去空白、去空项、忽略大小写去重并保留首次出现写法。 */
QStringList normalizedTags(const QStringList& tags)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString& raw : tags) {
        const QString tag = raw.trimmed();
        if (tag.isEmpty()) {
            continue;
        }
        const QString key = tag.toLower();
        if (seen.contains(key)) {
            continue;
        }
        seen.insert(key);
        result.append(tag);
    }
    return result;
}

/** 规范化自定义列列表：去空白、去空项、去重并保留顺序。 */
QStringList normalizedColumns(const QStringList& columns)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString& raw : columns) {
        const QString column = raw.trimmed();
        if (column.isEmpty() || seen.contains(column)) {
            continue;
        }
        seen.insert(column);
        result.append(column);
    }
    return result;
}

/** 从 JSON 数组字段提取字符串元素（忽略非字符串元素与非数组值）。 */
QStringList stringArrayField(const QJsonValue& value)
{
    QStringList result;
    if (!value.isArray()) {
        return result;
    }
    const QJsonArray array = value.toArray();
    for (const QJsonValue& item : array) {
        if (item.isString()) {
            result.append(item.toString());
        }
    }
    return result;
}

/** 生成视图 id（view-<12位十六进制>）。 */
QString generateViewId()
{
    QString raw = QUuid::createUuid().toString(QUuid::WithoutBraces);
    raw.remove(QLatin1Char('-'));
    return QStringLiteral("view-") + raw.left(12);
}

} // namespace

DatabaseViewStore::DatabaseViewStore()
    : DatabaseViewStore(defaultFilePath())
{
}

DatabaseViewStore::DatabaseViewStore(const QString& filePath)
    : m_filePath(filePath)
{
}

QString DatabaseViewStore::filePath() const
{
    return m_filePath;
}

QString DatabaseViewStore::defaultFilePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty()) {
        return QString();
    }
    return QDir(base).filePath(QStringLiteral("database/views.json"));
}

bool DatabaseViewStore::isValidViewId(const QString& id)
{
    if (id.isEmpty()) {
        return false;
    }
    for (const QChar ch : id) {
        const ushort u = ch.unicode();
        const bool allowed = (u >= 'A' && u <= 'Z')
            || (u >= 'a' && u <= 'z')
            || (u >= '0' && u <= '9')
            || u == '_' || u == '-';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

DatabaseViewConfig DatabaseViewStore::normalizedView(const DatabaseViewConfig& source)
{
    DatabaseViewConfig result = source;
    result.name = nonNullString(result.name.trimmed());
    result.filterText = nonNullString(result.filterText);
    result.tags = normalizedTags(result.tags);
    result.sortColumn = nonNullString(result.sortColumn.trimmed());
    if (result.sortDirection != DatabaseViewSortDirection::Ascending
        && result.sortDirection != DatabaseViewSortDirection::Descending) {
        result.sortDirection = DatabaseViewSortDirection::Ascending;
    }
    result.visibleCustomColumns = normalizedColumns(result.visibleCustomColumns);
    return result;
}

int DatabaseViewStore::indexOf(const QString& id) const
{
    for (int i = 0; i < m_views.size(); ++i) {
        if (m_views.at(i).id == id) {
            return i;
        }
    }
    return -1;
}

bool DatabaseViewStore::hasDuplicateName(const QString& name, const QString& excludeId) const
{
    const QString key = name.trimmed();
    if (key.isEmpty()) {
        return false;
    }
    for (const DatabaseViewConfig& view : m_views) {
        if (!excludeId.isEmpty() && view.id == excludeId) {
            continue;
        }
        if (view.name.compare(key, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

bool DatabaseViewStore::load(QString* error)
{
    clear();
    const auto fail = [&](const QString& message) {
        clear();
        setError(error, message);
        return false;
    };

    if (m_filePath.trimmed().isEmpty()) {
        return fail(QStringLiteral("视图配置文件路径为空"));
    }
    QFile file(m_filePath);
    if (!file.exists()) {
        return fail(QStringLiteral("视图配置文件不存在：%1").arg(m_filePath));
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("无法读取视图配置文件：%1").arg(file.errorString()));
    }
    if (file.size() > kMaxFileBytes) {
        return fail(QStringLiteral("视图配置文件超过大小上限（%1 字节）").arg(kMaxFileBytes));
    }
    const QByteArray bytes = file.read(static_cast<qint64>(kMaxFileBytes) + 1);
    file.close();
    if (bytes.size() > kMaxFileBytes) {
        return fail(QStringLiteral("视图配置文件超过大小上限（%1 字节）").arg(kMaxFileBytes));
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(QStringLiteral("视图配置文件不是有效的 JSON：%1").arg(parseError.errorString()));
    }
    if (!doc.isObject()) {
        return fail(QStringLiteral("视图配置文件根节点必须是 JSON 对象"));
    }
    const QJsonObject root = doc.object();

    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble()) {
        return fail(QStringLiteral("视图配置文件 version 字段必须是数字"));
    }
    const double versionNumber = versionValue.toDouble();
    if (versionNumber != static_cast<double>(kFileVersion)) {
        return fail(QStringLiteral("不支持的视图配置文件版本：%1").arg(versionNumber));
    }

    const QJsonValue viewsValue = root.value(QStringLiteral("views"));
    if (!viewsValue.isArray()) {
        return fail(QStringLiteral("视图配置文件缺少 views 数组"));
    }

    QSet<QString> seenIds;
    QSet<QString> seenNames;
    const QJsonArray viewsArray = viewsValue.toArray();
    for (const QJsonValue& value : viewsArray) {
        // 单条损坏视图跳过，避免一条坏数据导致整个配置不可用
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject obj = value.toObject();
        DatabaseViewConfig view;
        view.id = obj.value(QStringLiteral("id")).toString();
        if (!isValidViewId(view.id) || seenIds.contains(view.id)) {
            continue;
        }
        view.name = obj.value(QStringLiteral("name")).toString().trimmed();
        if (view.name.isEmpty() || view.name.size() > kMaxNameChars) {
            continue;
        }
        const QString nameKey = view.name.toLower();
        if (seenNames.contains(nameKey)) {
            continue;
        }
        view.filterText = obj.value(QStringLiteral("filterText")).toString();
        view.tags = normalizedTags(stringArrayField(obj.value(QStringLiteral("tags"))));
        view.sortColumn = obj.value(QStringLiteral("sortColumn")).toString().trimmed();
        const QString direction = obj.value(QStringLiteral("sortDirection"))
                                      .toString()
                                      .trimmed()
                                      .toLower();
        view.sortDirection = (direction == QStringLiteral("desc")
                              || direction == QStringLiteral("descending"))
            ? DatabaseViewSortDirection::Descending
            : DatabaseViewSortDirection::Ascending;
        view.visibleCustomColumns = normalizedColumns(
            stringArrayField(obj.value(QStringLiteral("visibleCustomColumns"))));
        view = normalizedView(view);

        seenIds.insert(view.id);
        seenNames.insert(nameKey);
        m_views.append(view);
    }

    m_defaultViewId = root.value(QStringLiteral("defaultViewId")).toString().trimmed();
    if (!m_defaultViewId.isEmpty() && indexOf(m_defaultViewId) < 0) {
        m_defaultViewId.clear();
    }
    if (m_defaultViewId.isEmpty() && !m_views.isEmpty()) {
        m_defaultViewId = m_views.first().id;
    }
    clearError(error);
    return true;
}

bool DatabaseViewStore::save(QString* error) const
{
    if (m_filePath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("视图配置文件路径为空"));
        return false;
    }

    QJsonArray viewsArray;
    for (const DatabaseViewConfig& view : m_views) {
        QJsonArray tags;
        for (const QString& tag : view.tags) {
            tags.append(tag);
        }
        QJsonArray columns;
        for (const QString& column : view.visibleCustomColumns) {
            columns.append(column);
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), view.id);
        obj.insert(QStringLiteral("name"), nonNullString(view.name));
        obj.insert(QStringLiteral("filterText"), nonNullString(view.filterText));
        obj.insert(QStringLiteral("tags"), tags);
        obj.insert(QStringLiteral("sortColumn"), nonNullString(view.sortColumn));
        obj.insert(QStringLiteral("sortDirection"),
                   view.sortDirection == DatabaseViewSortDirection::Descending
                       ? QStringLiteral("desc")
                       : QStringLiteral("asc"));
        obj.insert(QStringLiteral("visibleCustomColumns"), columns);
        viewsArray.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kFileVersion);
    root.insert(QStringLiteral("defaultViewId"), nonNullString(m_defaultViewId));
    root.insert(QStringLiteral("views"), viewsArray);

    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (payload.size() > kMaxFileBytes) {
        setError(error, QStringLiteral("视图配置超过大小上限（%1 字节）").arg(kMaxFileBytes));
        return false;
    }

    const QString parentDir = QFileInfo(m_filePath).absolutePath();
    if (parentDir.isEmpty() || !QDir().mkpath(parentDir)) {
        setError(error, QStringLiteral("无法创建视图配置目录：%1").arg(parentDir));
        return false;
    }
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setError(error, QStringLiteral("无法写入视图配置文件：%1").arg(file.errorString()));
        return false;
    }
    if (file.write(payload) != payload.size()) {
        setError(error, QStringLiteral("写入视图配置失败：%1").arg(file.errorString()));
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        setError(error, QStringLiteral("提交视图配置文件失败：%1").arg(file.errorString()));
        return false;
    }
    clearError(error);
    return true;
}

QVector<DatabaseViewConfig> DatabaseViewStore::views() const
{
    return m_views;
}

const DatabaseViewConfig* DatabaseViewStore::find(const QString& id) const
{
    const int index = indexOf(id);
    if (index < 0) {
        return nullptr;
    }
    return &m_views.at(index);
}

const DatabaseViewConfig* DatabaseViewStore::findByName(const QString& name) const
{
    const QString key = name.trimmed();
    if (key.isEmpty()) {
        return nullptr;
    }
    for (const DatabaseViewConfig& view : m_views) {
        if (view.name.compare(key, Qt::CaseInsensitive) == 0) {
            return &view;
        }
    }
    return nullptr;
}

QString DatabaseViewStore::defaultViewId() const
{
    return m_defaultViewId;
}

const DatabaseViewConfig* DatabaseViewStore::defaultView() const
{
    if (m_defaultViewId.isEmpty()) {
        return nullptr;
    }
    return find(m_defaultViewId);
}

bool DatabaseViewStore::add(DatabaseViewConfig* view, QString* error)
{
    if (!view) {
        setError(error, QStringLiteral("视图配置不能为空"));
        return false;
    }
    DatabaseViewConfig candidate = normalizedView(*view);
    if (candidate.name.isEmpty()) {
        setError(error, QStringLiteral("视图名称不能为空"));
        return false;
    }
    if (candidate.name.size() > kMaxNameChars) {
        setError(error, QStringLiteral("视图名称过长（最多 %1 字符）").arg(kMaxNameChars));
        return false;
    }
    if (candidate.id.isEmpty()) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            const QString generated = generateViewId();
            if (indexOf(generated) < 0) {
                candidate.id = generated;
                break;
            }
        }
        if (candidate.id.isEmpty()) {
            setError(error, QStringLiteral("无法生成唯一的视图标识"));
            return false;
        }
    } else if (!isValidViewId(candidate.id)) {
        setError(error, QStringLiteral("视图标识不合法：仅允许字母、数字、下划线和连字符"));
        return false;
    }
    if (indexOf(candidate.id) >= 0) {
        setError(error, QStringLiteral("视图标识已存在：%1").arg(candidate.id));
        return false;
    }
    if (hasDuplicateName(candidate.name, QString())) {
        setError(error, QStringLiteral("视图名称已存在：%1").arg(candidate.name));
        return false;
    }

    m_views.append(candidate);
    if (m_defaultViewId.isEmpty()) {
        m_defaultViewId = candidate.id;
    }
    *view = candidate;
    clearError(error);
    return true;
}

bool DatabaseViewStore::update(const DatabaseViewConfig& view, QString* error)
{
    if (!isValidViewId(view.id)) {
        setError(error, QStringLiteral("视图标识不合法：仅允许字母、数字、下划线和连字符"));
        return false;
    }
    const int index = indexOf(view.id);
    if (index < 0) {
        setError(error, QStringLiteral("未找到要更新的视图：%1").arg(view.id));
        return false;
    }
    DatabaseViewConfig candidate = normalizedView(view);
    if (candidate.name.isEmpty()) {
        setError(error, QStringLiteral("视图名称不能为空"));
        return false;
    }
    if (candidate.name.size() > kMaxNameChars) {
        setError(error, QStringLiteral("视图名称过长（最多 %1 字符）").arg(kMaxNameChars));
        return false;
    }
    if (hasDuplicateName(candidate.name, candidate.id)) {
        setError(error, QStringLiteral("视图名称已存在：%1").arg(candidate.name));
        return false;
    }
    m_views[index] = candidate;
    clearError(error);
    return true;
}

bool DatabaseViewStore::rename(const QString& id, const QString& newName, QString* error)
{
    if (!isValidViewId(id)) {
        setError(error, QStringLiteral("视图标识不合法：仅允许字母、数字、下划线和连字符"));
        return false;
    }
    const int index = indexOf(id);
    if (index < 0) {
        setError(error, QStringLiteral("未找到要重命名的视图：%1").arg(id));
        return false;
    }
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty()) {
        setError(error, QStringLiteral("视图名称不能为空"));
        return false;
    }
    if (trimmed.size() > kMaxNameChars) {
        setError(error, QStringLiteral("视图名称过长（最多 %1 字符）").arg(kMaxNameChars));
        return false;
    }
    if (hasDuplicateName(trimmed, id)) {
        setError(error, QStringLiteral("视图名称已存在：%1").arg(trimmed));
        return false;
    }
    m_views[index].name = trimmed;
    clearError(error);
    return true;
}

bool DatabaseViewStore::remove(const QString& id, QString* error)
{
    if (!isValidViewId(id)) {
        setError(error, QStringLiteral("视图标识不合法：仅允许字母、数字、下划线和连字符"));
        return false;
    }
    const int index = indexOf(id);
    if (index < 0) {
        setError(error, QStringLiteral("未找到要删除的视图：%1").arg(id));
        return false;
    }
    m_views.removeAt(index);
    if (m_defaultViewId == id) {
        m_defaultViewId = m_views.isEmpty() ? QString() : m_views.first().id;
    }
    clearError(error);
    return true;
}

bool DatabaseViewStore::setDefault(const QString& id, QString* error)
{
    if (!isValidViewId(id)) {
        setError(error, QStringLiteral("视图标识不合法：仅允许字母、数字、下划线和连字符"));
        return false;
    }
    if (indexOf(id) < 0) {
        setError(error, QStringLiteral("未找到要设为默认的视图：%1").arg(id));
        return false;
    }
    m_defaultViewId = id;
    clearError(error);
    return true;
}

void DatabaseViewStore::clear()
{
    m_views.clear();
    m_defaultViewId.clear();
}

} // namespace qingmo
