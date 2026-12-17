// QingMo - 未保存草稿与崩溃恢复存储实现
#include "core/draftstore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>

namespace qingmo {

namespace {

/** 当前草稿 JSON 格式版本。 */
const int kDraftVersion = 1;

/** 校验草稿 id 是否只包含 [A-Za-z0-9_-] 且非空，防止路径穿越。 */
bool isValidId(const QString& id)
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

/** 拼接目录下的草稿文件路径（调用前必须已校验 id）。 */
QString draftFilePath(const QString& directory, const QString& id)
{
    return QDir(directory).filePath(id + QStringLiteral(".json"));
}

/**
 * 解析单个草稿 JSON 文件。
 * fallbackId 用于文件名确定草稿 id，避免 JSON 内 id 与文件名不一致导致删除错文件。
 */
bool parseDraftFile(const QString& path, const QString& fallbackId, Draft* out)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray bytes = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonObject obj = doc.object();
    const QJsonValue version = obj.value(QStringLiteral("version"));
    if (!version.isDouble() || version.toInt(-1) != kDraftVersion) {
        return false;
    }
    const QJsonValue textValue = obj.value(QStringLiteral("text"));
    if (!textValue.isString()) {
        return false;
    }

    Draft draft;
    const QString jsonId = obj.value(QStringLiteral("id")).toString();
    draft.id = isValidId(fallbackId) ? fallbackId : jsonId;
    if (!isValidId(draft.id)) {
        return false;
    }
    draft.filePath = obj.value(QStringLiteral("filePath")).toString();
    draft.title = obj.value(QStringLiteral("title")).toString();
    draft.text = textValue.toString();
    draft.cursorPosition = obj.value(QStringLiteral("cursorPosition")).toInt(0);
    const QJsonValue savedAtValue = obj.value(QStringLiteral("savedAtMs"));
    draft.savedAtMs = savedAtValue.isDouble() ? static_cast<qint64>(savedAtValue.toDouble()) : 0;
    if (out) {
        *out = draft;
    }
    return true;
}

} // namespace

DraftStore::DraftStore(const QString& directory)
    : m_directory(directory)
{
    if (!m_directory.isEmpty()) {
        QDir().mkpath(m_directory);
    }
}

QString DraftStore::directory() const
{
    return m_directory;
}

bool DraftStore::save(const Draft& draft, QString* error) const
{
    auto fail = [error](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };

    if (!isValidId(draft.id)) {
        return fail(QStringLiteral("草稿标识不合法：仅允许字母、数字、下划线和连字符"));
    }
    if (m_directory.isEmpty()) {
        return fail(QStringLiteral("草稿目录为空"));
    }
    if (!QDir().mkpath(m_directory)) {
        return fail(QStringLiteral("无法创建草稿目录：%1").arg(m_directory));
    }

    Draft stored = draft;
    if (stored.savedAtMs <= 0) {
        stored.savedAtMs = QDateTime::currentMSecsSinceEpoch();
    }

    QJsonObject obj;
    obj.insert(QStringLiteral("version"), kDraftVersion);
    obj.insert(QStringLiteral("id"), stored.id);
    obj.insert(QStringLiteral("filePath"), stored.filePath);
    obj.insert(QStringLiteral("title"), stored.title);
    obj.insert(QStringLiteral("text"), stored.text);
    obj.insert(QStringLiteral("cursorPosition"), stored.cursorPosition);
    obj.insert(QStringLiteral("savedAtMs"), QJsonValue(stored.savedAtMs));

    const QString path = draftFilePath(m_directory, stored.id);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QStringLiteral("无法打开草稿文件写入：%1").arg(path));
    }
    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("写入草稿文件失败：%1").arg(path));
    }
    if (!file.commit()) {
        return fail(QStringLiteral("提交草稿文件失败：%1").arg(path));
    }
    if (error) {
        error->clear();
    }
    return true;
}

QVector<Draft> DraftStore::list() const
{
    QVector<Draft> result;
    if (m_directory.isEmpty()) {
        return result;
    }
    QDir dir(m_directory);
    if (!dir.exists()) {
        return result;
    }
    const QStringList names = dir.entryList(QStringList() << QStringLiteral("*.json"),
                                            QDir::Files | QDir::Readable, QDir::Name);
    result.reserve(names.size());
    for (const QString& name : names) {
        const QFileInfo info(dir.filePath(name));
        const QString id = info.completeBaseName();
        if (!isValidId(id)) {
            continue;
        }
        Draft draft;
        if (parseDraftFile(info.absoluteFilePath(), id, &draft)) {
            result.append(draft);
        }
    }
    std::sort(result.begin(), result.end(), [](const Draft& x, const Draft& y) {
        if (x.savedAtMs != y.savedAtMs) {
            return x.savedAtMs > y.savedAtMs;
        }
        return x.id < y.id;
    });
    return result;
}

bool DraftStore::remove(const QString& id) const
{
    if (!isValidId(id) || m_directory.isEmpty()) {
        return false;
    }
    const QString path = draftFilePath(m_directory, id);
    if (!QFileInfo::exists(path)) {
        return true;
    }
    return QFile::remove(path);
}

bool DraftStore::load(const QString& id, Draft* out) const
{
    if (!isValidId(id) || m_directory.isEmpty()) {
        return false;
    }
    const QString path = draftFilePath(m_directory, id);
    if (!QFileInfo::exists(path)) {
        return false;
    }
    Draft draft;
    if (!parseDraftFile(path, id, &draft)) {
        return false;
    }
    draft.id = id;
    if (out) {
        *out = draft;
    }
    return true;
}

void DraftStore::prune(int maxCount, qint64 maxBytes) const
{
    const QVector<Draft> drafts = list();
    const bool limitCount = maxCount > 0;
    const bool limitBytes = maxBytes > 0;
    qint64 totalBytes = 0;
    int kept = 0;
    bool overflowed = false;

    for (const Draft& draft : drafts) {
        const qint64 size = QFileInfo(draftFilePath(m_directory, draft.id)).size();
        if (!overflowed && limitCount && kept >= maxCount) {
            overflowed = true;
        }
        // 至少保留最新一条，避免把用户最近草稿直接淘汰
        if (!overflowed && limitBytes && kept > 0 && totalBytes + size > maxBytes) {
            overflowed = true;
        }
        if (overflowed) {
            remove(draft.id);
            continue;
        }
        totalBytes += size;
        ++kept;
    }
}

QString DraftStore::idForPath(const QString& absolutePath)
{
    const QByteArray digest = QCryptographicHash::hash(absolutePath.toUtf8(), QCryptographicHash::Sha1);
    return QString::fromLatin1(digest.toHex());
}

QString DraftStore::newUntitledId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

} // namespace qingmo
