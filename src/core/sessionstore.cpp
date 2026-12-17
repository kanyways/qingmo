// QingMo - 会话恢复存储实现
#include "core/sessionstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>

namespace qingmo {

namespace {

/** 当前会话 JSON 格式版本。 */
const int kSessionVersion = 1;

} // namespace

SessionStore::SessionStore(const QString& filePath)
    : m_filePath(filePath)
{
}

QString SessionStore::filePath() const
{
    return m_filePath;
}

bool SessionStore::save(const Session& session, QString* error) const
{
    auto fail = [error](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };

    if (m_filePath.isEmpty()) {
        return fail(QStringLiteral("会话文件路径为空"));
    }
    const QString parentDir = QFileInfo(m_filePath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return fail(QStringLiteral("无法创建会话目录：%1").arg(parentDir));
    }

    QJsonArray documents;
    for (const SessionDocument& doc : session.documents) {
        QJsonObject obj;
        obj.insert(QStringLiteral("path"), doc.path);
        obj.insert(QStringLiteral("cursorPosition"), doc.cursorPosition);
        obj.insert(QStringLiteral("editorScroll"), doc.editorScroll);
        obj.insert(QStringLiteral("previewScroll"), doc.previewScroll);
        documents.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kSessionVersion);
    root.insert(QStringLiteral("activeIndex"), session.activeIndex);
    root.insert(QStringLiteral("documents"), documents);

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QStringLiteral("无法打开会话文件写入：%1").arg(m_filePath));
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("写入会话文件失败：%1").arg(m_filePath));
    }
    if (!file.commit()) {
        return fail(QStringLiteral("提交会话文件失败：%1").arg(m_filePath));
    }
    if (error) {
        error->clear();
    }
    return true;
}

Session SessionStore::load() const
{
    Session session;
    if (m_filePath.isEmpty()) {
        return session;
    }
    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return session;
    }
    const QByteArray bytes = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return session;
    }
    const QJsonObject root = doc.object();
    const QJsonValue version = root.value(QStringLiteral("version"));
    if (!version.isDouble() || version.toInt(-1) != kSessionVersion) {
        return session;
    }
    const QJsonValue documentsValue = root.value(QStringLiteral("documents"));
    if (!documentsValue.isArray()) {
        return session;
    }

    const QJsonArray array = documentsValue.toArray();
    QVector<SessionDocument> documents;
    documents.reserve(array.size());
    for (const QJsonValue& value : array) {
        if (!value.isObject()) {
            return Session();
        }
        const QJsonObject obj = value.toObject();
        SessionDocument item;
        item.path = obj.value(QStringLiteral("path")).toString();
        item.cursorPosition = obj.value(QStringLiteral("cursorPosition")).toInt(0);
        item.editorScroll = obj.value(QStringLiteral("editorScroll")).toInt(0);
        item.previewScroll = obj.value(QStringLiteral("previewScroll")).toInt(0);
        documents.append(item);
    }

    session.documents = documents;
    int activeIndex = root.value(QStringLiteral("activeIndex")).toInt(0);
    if (activeIndex < 0 || activeIndex >= documents.size()) {
        activeIndex = 0;
    }
    session.activeIndex = activeIndex;
    return session;
}

void SessionStore::clear() const
{
    if (m_filePath.isEmpty()) {
        return;
    }
    if (QFileInfo::exists(m_filePath)) {
        QFile::remove(m_filePath);
    }
}

} // namespace qingmo
