// QingMo - 模板与代码片段存储实现
#include "knowledge/templatestore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <algorithm>

namespace qingmo {

namespace {

/** 当前模板 JSON 格式版本。 */
const int kTemplateVersion = 1;

/** 模板名称与分类的默认归类。 */
const QString kDefaultCategory = QStringLiteral("模板");

/** 分享包格式标识（对应 manifest.format）。 */
const QString kShareFormatName = QStringLiteral("qingmo-template");

/** 单个变量名最大字符数。 */
constexpr int kMaxShareVariableChars = 64;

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

/** 将 null QString 归一为非 null 空串，避免 JSON 字段输出为 null。 */
QString nonNullString(const QString& value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

/** 解析 ISO-8601 时间字符串（支持带毫秒与不带毫秒）。 */
bool parseIsoTimestamp(const QString& text, QDateTime* out)
{
    if (text.trimmed().isEmpty()) {
        return false;
    }
    QDateTime dt = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(text, Qt::ISODate);
    }
    if (!dt.isValid()) {
        return false;
    }
    if (out) {
        *out = dt;
    }
    return true;
}

/** 受限读取文件（最多读取 maxBytes 字节，防止超大文件耗尽内存）。 */
bool readBoundedFile(const QString& filePath, int maxBytes, QByteArray* out, QString* error)
{
    if (filePath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("文件路径为空"));
        return false;
    }
    QFile file(filePath);
    if (!file.exists()) {
        setError(error, QStringLiteral("文件不存在：%1").arg(filePath));
        return false;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("无法读取文件：%1").arg(file.errorString()));
        return false;
    }
    if (file.size() > maxBytes) {
        setError(error, QStringLiteral("文件超过大小上限（%1 字节）").arg(maxBytes));
        return false;
    }
    const QByteArray bytes = file.read(static_cast<qint64>(maxBytes) + 1);
    if (file.error() != QFileDevice::NoError) {
        setError(error, QStringLiteral("读取文件失败：%1").arg(file.errorString()));
        return false;
    }
    if (bytes.size() > maxBytes) {
        setError(error, QStringLiteral("文件超过大小上限（%1 字节）").arg(maxBytes));
        return false;
    }
    if (out) {
        *out = bytes;
    }
    return true;
}

/** 把分享包条目序列化为 JSON 字节，并校验字段长度与包体大小上限。 */
QByteArray buildShareJson(const QVector<TemplateShareItem>& items, QString* error)
{
    if (items.isEmpty()) {
        setError(error, QStringLiteral("没有可导出的模板"));
        return QByteArray();
    }
    if (items.size() > TemplateStore::kMaxShareTemplates) {
        setError(error, QStringLiteral("模板数量超过分享包上限（%1）")
                            .arg(TemplateStore::kMaxShareTemplates));
        return QByteArray();
    }
    QJsonArray templates;
    for (int i = 0; i < items.size(); ++i) {
        const TemplateShareItem& item = items.at(i);
        const QString name = nonNullString(item.name.trimmed());
        const QString category = item.category.trimmed().isEmpty()
            ? kDefaultCategory
            : nonNullString(item.category.trimmed());
        const QString description = nonNullString(item.description.trimmed());
        const QString content = nonNullString(item.content);
        if (name.isEmpty()) {
            setError(error, QStringLiteral("第 %1 条模板名称不能为空").arg(i + 1));
            return QByteArray();
        }
        if (name.size() > TemplateStore::kMaxShareNameChars) {
            setError(error, QStringLiteral("第 %1 条模板名称过长（最多 %2 字符）")
                                .arg(i + 1)
                                .arg(TemplateStore::kMaxShareNameChars));
            return QByteArray();
        }
        if (category.size() > TemplateStore::kMaxShareCategoryChars) {
            setError(error, QStringLiteral("第 %1 条模板分类名称过长（最多 %2 字符）")
                                .arg(i + 1)
                                .arg(TemplateStore::kMaxShareCategoryChars));
            return QByteArray();
        }
        if (description.size() > TemplateStore::kMaxShareDescriptionChars) {
            setError(error, QStringLiteral("第 %1 条模板描述过长（最多 %2 字符）")
                                .arg(i + 1)
                                .arg(TemplateStore::kMaxShareDescriptionChars));
            return QByteArray();
        }
        if (item.content.size() > TemplateStore::kMaxShareContentChars) {
            setError(error, QStringLiteral("第 %1 条模板正文过长（最多 %2 字符）")
                                .arg(i + 1)
                                .arg(TemplateStore::kMaxShareContentChars));
            return QByteArray();
        }
        QJsonArray variables;
        for (const QString& variable : item.variables) {
            variables.append(nonNullString(variable));
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), name);
        obj.insert(QStringLiteral("description"), description);
        obj.insert(QStringLiteral("category"), category);
        obj.insert(QStringLiteral("content"), content);
        obj.insert(QStringLiteral("variables"), variables);
        templates.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("format"), kShareFormatName);
    root.insert(QStringLiteral("version"), TemplateStore::kShareFormatVersion);
    root.insert(QStringLiteral("exportedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    root.insert(QStringLiteral("templates"), templates);

    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (payload.size() > TemplateStore::kMaxSharePackageBytes) {
        setError(error, QStringLiteral("分享包超过大小上限（%1 字节）")
                            .arg(TemplateStore::kMaxSharePackageBytes));
        return QByteArray();
    }
    return payload;
}

/** 校验模板 id 是否只包含 [A-Za-z0-9_-] 且非空。 */
bool isValidTemplateId(const QString& id)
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

/** 规范化模板字段：去除名称/分类/描述首尾空白，空分类归入默认分类。 */
SnippetTemplate normalizedTemplate(const SnippetTemplate& source)
{
    SnippetTemplate result = source;
    result.name = result.name.trimmed();
    result.category = result.category.trimmed();
    if (result.category.isEmpty()) {
        result.category = kDefaultCategory;
    }
    result.description = result.description.trimmed();
    return result;
}

/** 分类 + 名称的唯一键，用于判重。 */
QString templateNameKey(const QString& category, const QString& name)
{
    return category + QChar(0x1f) + name;
}

/** 判断是否已存在同分类同名模板（excludeId 用于更新时排除自身）。 */
bool hasDuplicateName(const QVector<SnippetTemplate>& items,
                      const QString& category,
                      const QString& name,
                      const QString& excludeId)
{
    const QString key = templateNameKey(category, name);
    for (const SnippetTemplate& item : items) {
        if (!excludeId.isEmpty() && item.id == excludeId) {
            continue;
        }
        if (templateNameKey(item.category, item.name) == key) {
            return true;
        }
    }
    return false;
}

/** 查找同分类同名模板的下标；不存在返回 -1。 */
int findTemplateIndex(const QVector<SnippetTemplate>& items,
                      const QString& category,
                      const QString& name)
{
    const QString key = templateNameKey(category, name);
    for (int i = 0; i < items.size(); ++i) {
        if (templateNameKey(items.at(i).category, items.at(i).name) == key) {
            return i;
        }
    }
    return -1;
}

} // namespace

TemplateStore::TemplateStore(const QString& filePath)
    : m_filePath(filePath)
{
}

QString TemplateStore::filePath() const
{
    return m_filePath;
}

bool TemplateStore::load()
{
    m_items.clear();
    if (m_filePath.isEmpty()) {
        return false;
    }
    QFile file(m_filePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray bytes = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonObject root = doc.object();
    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble() || versionValue.toInt(-1) != kTemplateVersion) {
        return false;
    }
    const QJsonValue templatesValue = root.value(QStringLiteral("templates"));
    if (!templatesValue.isArray()) {
        return false;
    }

    QSet<QString> seenIds;
    QSet<QString> seenNames;
    const QJsonArray templates = templatesValue.toArray();
    for (const QJsonValue& value : templates) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject obj = value.toObject();
        SnippetTemplate item;
        item.id = obj.value(QStringLiteral("id")).toString();
        item.name = obj.value(QStringLiteral("name")).toString().trimmed();
        item.category = obj.value(QStringLiteral("category")).toString().trimmed();
        if (item.category.isEmpty()) {
            item.category = kDefaultCategory;
        }
        item.content = obj.value(QStringLiteral("content")).toString();
        item.description = obj.value(QStringLiteral("description")).toString().trimmed();
        const QJsonValue updatedValue = obj.value(QStringLiteral("updatedAtMs"));
        item.updatedAtMs = updatedValue.isDouble()
            ? static_cast<qint64>(updatedValue.toDouble())
            : 0;

        // 跳过损坏条目，保证单个坏数据不影响其余模板
        if (!isValidTemplateId(item.id) || item.name.isEmpty()) {
            continue;
        }
        if (seenIds.contains(item.id)) {
            continue;
        }
        const QString nameKey = templateNameKey(item.category, item.name);
        if (seenNames.contains(nameKey)) {
            continue;
        }
        seenIds.insert(item.id);
        seenNames.insert(nameKey);
        m_items.append(item);
    }
    return true;
}

bool TemplateStore::save() const
{
    if (m_filePath.isEmpty()) {
        return false;
    }
    const QString parentDir = QFileInfo(m_filePath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return false;
    }

    QJsonArray templates;
    for (const SnippetTemplate& item : m_items) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), item.id);
        obj.insert(QStringLiteral("name"), item.name);
        obj.insert(QStringLiteral("category"), item.category);
        obj.insert(QStringLiteral("content"), item.content);
        obj.insert(QStringLiteral("description"), item.description);
        obj.insert(QStringLiteral("updatedAtMs"), QJsonValue(item.updatedAtMs));
        templates.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kTemplateVersion);
    root.insert(QStringLiteral("templates"), templates);

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QVector<SnippetTemplate> TemplateStore::all() const
{
    QVector<SnippetTemplate> result = m_items;
    std::sort(result.begin(), result.end(), [](const SnippetTemplate& x, const SnippetTemplate& y) {
        if (x.category != y.category) {
            return x.category < y.category;
        }
        if (x.name != y.name) {
            return x.name < y.name;
        }
        return x.id < y.id;
    });
    return result;
}

QStringList TemplateStore::categories() const
{
    const QVector<SnippetTemplate> sorted = all();
    QStringList result;
    for (const SnippetTemplate& item : sorted) {
        if (result.isEmpty() || result.last() != item.category) {
            result.append(item.category);
        }
    }
    return result;
}

bool TemplateStore::add(SnippetTemplate* item, QString* error)
{
    auto fail = [error](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };

    if (!item) {
        return fail(QStringLiteral("模板数据不能为空"));
    }
    SnippetTemplate candidate = normalizedTemplate(*item);
    if (candidate.name.isEmpty()) {
        return fail(QStringLiteral("模板名称不能为空"));
    }
    if (candidate.id.isEmpty()) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            QString raw = QUuid::createUuid().toString(QUuid::WithoutBraces);
            raw.remove(QLatin1Char('-'));
            const QString generated = QStringLiteral("snip-") + raw.left(12);
            if (!find(generated)) {
                candidate.id = generated;
                break;
            }
        }
        if (candidate.id.isEmpty()) {
            return fail(QStringLiteral("无法生成唯一的模板标识"));
        }
    } else if (!isValidTemplateId(candidate.id)) {
        return fail(QStringLiteral("模板标识不合法：仅允许字母、数字、下划线和连字符"));
    }

    if (find(candidate.id) != nullptr) {
        return fail(QStringLiteral("模板标识已存在：%1").arg(candidate.id));
    }
    if (hasDuplicateName(m_items, candidate.category, candidate.name, QString())) {
        return fail(QStringLiteral("同一分类下已存在同名模板：%1").arg(candidate.name));
    }
    if (candidate.updatedAtMs <= 0) {
        candidate.updatedAtMs = QDateTime::currentMSecsSinceEpoch();
    }

    m_items.append(candidate);
    *item = candidate;
    if (error) {
        error->clear();
    }
    return true;
}

bool TemplateStore::update(const SnippetTemplate& item, QString* error)
{
    auto fail = [error](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };

    if (!isValidTemplateId(item.id)) {
        return fail(QStringLiteral("模板标识不合法：仅允许字母、数字、下划线和连字符"));
    }
    int index = -1;
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).id == item.id) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return fail(QStringLiteral("未找到要更新的模板：%1").arg(item.id));
    }

    SnippetTemplate candidate = normalizedTemplate(item);
    if (candidate.name.isEmpty()) {
        return fail(QStringLiteral("模板名称不能为空"));
    }
    if (hasDuplicateName(m_items, candidate.category, candidate.name, candidate.id)) {
        return fail(QStringLiteral("同一分类下已存在同名模板：%1").arg(candidate.name));
    }
    if (candidate.updatedAtMs <= 0) {
        candidate.updatedAtMs = QDateTime::currentMSecsSinceEpoch();
    }

    m_items[index] = candidate;
    if (error) {
        error->clear();
    }
    return true;
}

bool TemplateStore::remove(const QString& id)
{
    if (!isValidTemplateId(id)) {
        return false;
    }
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).id == id) {
            m_items.removeAt(i);
            return true;
        }
    }
    return false;
}

const SnippetTemplate* TemplateStore::find(const QString& id) const
{
    for (const SnippetTemplate& item : m_items) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

void TemplateStore::ensureDefaults()
{
    if (!m_items.isEmpty()) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    SnippetTemplate meeting;
    meeting.id = QStringLiteral("default-meeting-minutes");
    meeting.name = QStringLiteral("会议纪要模板");
    meeting.category = QStringLiteral("模板");
    meeting.description = QStringLiteral("记录会议主题、结论与待办事项");
    meeting.content = QStringLiteral(
        "# {{title}}会议纪要\n\n"
        "- 日期：{{date}} {{time}}\n"
        "- 参会人：\n\n"
        "## 议题\n\n"
        "1. \n\n"
        "## 结论\n\n"
        "- \n\n"
        "## 待办事项\n\n"
        "- [ ] 负责人： 截止日期：\n");
    meeting.updatedAtMs = now;
    m_items.append(meeting);

    SnippetTemplate codeReview;
    codeReview.id = QStringLiteral("default-code-review");
    codeReview.name = QStringLiteral("代码 Review 模板");
    codeReview.category = QStringLiteral("模板");
    codeReview.description = QStringLiteral("代码 Review 检查清单");
    codeReview.content = QStringLiteral(
        "# 代码 Review 检查清单\n\n"
        "- 变更背景：\n"
        "- Review 日期：{{date}}\n\n"
        "## 功能与逻辑\n\n"
        "- [ ] 需求覆盖完整，边界条件处理正确\n"
        "- [ ] 异常路径明确，不吞掉错误\n\n"
        "## 可维护性\n\n"
        "- [ ] 命名清晰，注释与逻辑同步\n"
        "- [ ] 无无关改动或重复实现\n\n"
        "## 风险\n\n"
        "- \n\n"
        "## 结论\n\n"
        "- [ ] 通过\n"
        "- [ ] 需修改后复审\n");
    codeReview.updatedAtMs = now;
    m_items.append(codeReview);

    SnippetTemplate todo;
    todo.id = QStringLiteral("default-todo-snippet");
    todo.name = QStringLiteral("TODO 代码片段");
    todo.category = QStringLiteral("代码片段");
    todo.description = QStringLiteral("带日期的待办注释片段");
    todo.content = QStringLiteral("// TODO({{date}}): 在这里填写待办说明\n");
    todo.updatedAtMs = now;
    m_items.append(todo);

    // 默认模板直接落盘，忽略失败（路径为空或只读时仍可在内存中使用）
    save();
}

QString TemplateStore::expandVariables(const QString& content, const QString& title)
{
    const QDateTime now = QDateTime::currentDateTime();
    QString result = content;
    result.replace(QStringLiteral("{{date}}"), now.date().toString(QStringLiteral("yyyy-MM-dd")));
    result.replace(QStringLiteral("{{time}}"), now.time().toString(QStringLiteral("HH:mm")));
    // title 放在最后替换，避免标题内容中的占位符被二次展开
    result.replace(QStringLiteral("{{title}}"), title);
    return result;
}

ExpandedTemplate TemplateStore::expandTemplate(const QString& content,
                                               const QString& title,
                                               const QString& selection)
{
    ExpandedTemplate result;
    const QDateTime now = QDateTime::currentDateTime();
    const QString dateValue = now.date().toString(QStringLiteral("yyyy-MM-dd"));
    const QString timeValue = now.time().toString(QStringLiteral("HH:mm"));

    static const QRegularExpression placeholderRe(
        QStringLiteral("\\{\\{\\s*(date|time|title|selection|cursor)\\s*\\}\\}"));

    // 第一遍仅识别占位符种类，决定选区插入策略。
    {
        QRegularExpressionMatchIterator it = placeholderRe.globalMatch(content);
        while (it.hasNext()) {
            const QString name = it.next().captured(1);
            if (name == QStringLiteral("cursor")) {
                result.hasCursorPlaceholder = true;
            } else if (name == QStringLiteral("selection")) {
                result.hasSelectionPlaceholder = true;
            }
        }
    }

    const bool insertSelectionAtCursor =
        !selection.isEmpty() && !result.hasSelectionPlaceholder && result.hasCursorPlaceholder;
    const bool prefixWrap =
        !selection.isEmpty() && !result.hasSelectionPlaceholder && !result.hasCursorPlaceholder;

    QString out;
    out.reserve(content.size() + selection.size() + 32);
    bool cursorSlotSet = false;
    bool selectionInserted = false;
    int pos = 0;

    QRegularExpressionMatchIterator it = placeholderRe.globalMatch(content);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        out += content.mid(pos, match.capturedStart() - pos);
        pos = match.capturedEnd();
        const QString name = match.captured(1);
        if (name == QStringLiteral("date")) {
            out += dateValue;
        } else if (name == QStringLiteral("time")) {
            out += timeValue;
        } else if (name == QStringLiteral("title")) {
            out += title;
        } else if (name == QStringLiteral("selection")) {
            out += selection;
            if (!selection.isEmpty()) {
                selectionInserted = true;
                result.wrappedSelection = true;
            }
        } else if (name == QStringLiteral("cursor")) {
            // 多个 {{cursor}} 仅首个决定光标位置，其余一律移除。
            if (!cursorSlotSet) {
                if (insertSelectionAtCursor && !selectionInserted) {
                    out += selection;
                    selectionInserted = true;
                    result.wrappedSelection = true;
                    result.cursorOffset = out.size();
                } else {
                    result.cursorOffset = out.size();
                }
                cursorSlotSet = true;
            }
        }
    }
    out += content.mid(pos);

    if (prefixWrap) {
        out += selection;
        selectionInserted = true;
        result.wrappedSelection = true;
        result.cursorOffset = out.size();
    }
    result.text = out;
    if (!result.hasCursorPlaceholder && !prefixWrap) {
        result.cursorOffset = -1;
    }
    return result;
}

bool TemplateStore::saveDocumentAsTemplate(const QString& name,
                                           const QString& content,
                                           const QString& category,
                                           const QString& description,
                                           QString* error)
{
    const auto fail = [error](const QString& message) {
        setError(error, message);
        return false;
    };

    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty()) {
        return fail(QStringLiteral("模板名称不能为空"));
    }
    if (trimmedName.size() > kMaxShareNameChars) {
        return fail(QStringLiteral("模板名称过长（最多 %1 字符）").arg(kMaxShareNameChars));
    }
    if (content.trimmed().isEmpty()) {
        return fail(QStringLiteral("模板内容不能为空"));
    }
    if (content.size() > kMaxShareContentChars) {
        return fail(QStringLiteral("模板正文过长（最多 %1 字符）").arg(kMaxShareContentChars));
    }
    QString trimmedCategory = category.trimmed();
    if (trimmedCategory.isEmpty()) {
        trimmedCategory = kDefaultCategory;
    }
    if (trimmedCategory.size() > kMaxShareCategoryChars) {
        return fail(QStringLiteral("模板分类名称过长（最多 %1 字符）").arg(kMaxShareCategoryChars));
    }
    const QString trimmedDescription = description.trimmed();
    if (trimmedDescription.size() > kMaxShareDescriptionChars) {
        return fail(QStringLiteral("模板描述过长（最多 %1 字符）").arg(kMaxShareDescriptionChars));
    }

    SnippetTemplate item;
    item.name = trimmedName;
    item.category = trimmedCategory;
    item.content = content;
    item.description = trimmedDescription;
    QString addError;
    if (!add(&item, &addError)) {
        return fail(addError.isEmpty() ? QStringLiteral("新增模板失败") : addError);
    }

    if (!m_filePath.isEmpty() && !save()) {
        // 写入失败时回滚刚新增的模板，保持内存与磁盘一致
        for (int i = 0; i < m_items.size(); ++i) {
            if (m_items.at(i).id == item.id) {
                m_items.removeAt(i);
                break;
            }
        }
        return fail(QStringLiteral("写入模板文件失败，已撤销新增模板：%1").arg(m_filePath));
    }
    clearError(error);
    return true;
}

QStringList TemplateStore::extractVariables(const QString& content)
{
    static const QRegularExpression re(
        QStringLiteral("\\{\\{\\s*([^{}\\r\\n]{1,64}?)\\s*\\}\\}"));
    QStringList variables;
    QSet<QString> seen;
    QRegularExpressionMatchIterator it = re.globalMatch(content);
    while (it.hasNext()) {
        const QString name = it.next().captured(1).trimmed();
        if (name.isEmpty() || seen.contains(name)) {
            continue;
        }
        seen.insert(name);
        variables.append(name);
    }
    return variables;
}

QByteArray TemplateStore::exportSharePackage(const QStringList& ids, QString* error) const
{
    QVector<SnippetTemplate> selected;
    if (ids.isEmpty()) {
        selected = all();
    } else {
        QSet<QString> seen;
        for (const QString& id : ids) {
            if (!isValidTemplateId(id)) {
                setError(error, QStringLiteral("模板标识不合法：%1").arg(id));
                return QByteArray();
            }
            if (seen.contains(id)) {
                continue;
            }
            const SnippetTemplate* item = find(id);
            if (!item) {
                setError(error, QStringLiteral("未找到要导出的模板：%1").arg(id));
                return QByteArray();
            }
            seen.insert(id);
            selected.append(*item);
        }
    }
    if (selected.isEmpty()) {
        setError(error, QStringLiteral("没有可导出的模板"));
        return QByteArray();
    }

    QVector<TemplateShareItem> items;
    items.reserve(selected.size());
    for (const SnippetTemplate& item : selected) {
        TemplateShareItem share;
        share.name = item.name;
        share.description = item.description;
        share.category = item.category;
        share.content = item.content;
        share.variables = extractVariables(item.content);
        items.append(share);
    }
    const QByteArray payload = buildShareJson(items, error);
    if (payload.isEmpty()) {
        return payload;
    }
    clearError(error);
    return payload;
}

bool TemplateStore::exportSharePackageToFile(const QString& filePath, const QStringList& ids,
                                             QString* error) const
{
    if (filePath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("分享包文件路径为空"));
        return false;
    }
    QString exportError;
    const QByteArray payload = exportSharePackage(ids, &exportError);
    if (!exportError.isEmpty() || payload.isEmpty()) {
        setError(error, exportError.isEmpty() ? QStringLiteral("导出分享包失败") : exportError);
        return false;
    }
    const QString parentDir = QFileInfo(filePath).absolutePath();
    if (parentDir.isEmpty() || !QDir().mkpath(parentDir)) {
        setError(error, QStringLiteral("无法创建分享包目录：%1").arg(parentDir));
        return false;
    }
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setError(error, QStringLiteral("无法写入分享包文件：%1").arg(file.errorString()));
        return false;
    }
    if (file.write(payload) != payload.size()) {
        setError(error, QStringLiteral("写入分享包失败：%1").arg(file.errorString()));
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        setError(error, QStringLiteral("提交分享包文件失败：%1").arg(file.errorString()));
        return false;
    }
    clearError(error);
    return true;
}

bool TemplateStore::parseSharePackage(const QByteArray& data, TemplateSharePackage* out,
                                      QString* error)
{
    if (!out) {
        setError(error, QStringLiteral("输出参数不能为空"));
        return false;
    }
    *out = TemplateSharePackage();
    const auto fail = [&](const QString& message) {
        *out = TemplateSharePackage();
        setError(error, message);
        return false;
    };

    if (data.isEmpty()) {
        return fail(QStringLiteral("分享包内容为空"));
    }
    if (data.size() > kMaxSharePackageBytes) {
        return fail(QStringLiteral("分享包超过大小上限（%1 字节）").arg(kMaxSharePackageBytes));
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(QStringLiteral("分享包不是有效的 JSON：%1").arg(parseError.errorString()));
    }
    if (!doc.isObject()) {
        return fail(QStringLiteral("分享包根节点必须是 JSON 对象"));
    }
    const QJsonObject root = doc.object();

    const QJsonValue formatValue = root.value(QStringLiteral("format"));
    if (!formatValue.isString() || formatValue.toString() != kShareFormatName) {
        return fail(QStringLiteral("分享包 format 字段无效（需要 %1）").arg(kShareFormatName));
    }
    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble()) {
        return fail(QStringLiteral("分享包 version 字段必须是数字"));
    }
    const double versionNumber = versionValue.toDouble();
    if (versionNumber != static_cast<double>(kShareFormatVersion)) {
        return fail(QStringLiteral("不支持的分享包版本：%1").arg(versionNumber));
    }

    TemplateSharePackage package;
    package.format = kShareFormatName;
    package.version = kShareFormatVersion;
    if (root.contains(QStringLiteral("exportedAt"))) {
        const QJsonValue exportedValue = root.value(QStringLiteral("exportedAt"));
        if (!exportedValue.isString()) {
            return fail(QStringLiteral("分享包 exportedAt 字段必须是字符串"));
        }
        const QString exportedAt = exportedValue.toString().trimmed();
        if (!parseIsoTimestamp(exportedAt, nullptr)) {
            return fail(QStringLiteral("分享包 exportedAt 不是有效的 ISO-8601 时间"));
        }
        package.exportedAt = exportedAt;
    }

    const QJsonValue templatesValue = root.value(QStringLiteral("templates"));
    if (!templatesValue.isArray()) {
        return fail(QStringLiteral("分享包 templates 字段必须是数组"));
    }
    const QJsonArray templates = templatesValue.toArray();
    if (templates.isEmpty()) {
        return fail(QStringLiteral("分享包中没有模板"));
    }
    if (templates.size() > kMaxShareTemplates) {
        return fail(QStringLiteral("分享包模板数量超过上限（%1）").arg(kMaxShareTemplates));
    }

    for (int i = 0; i < templates.size(); ++i) {
        if (!templates.at(i).isObject()) {
            return fail(QStringLiteral("第 %1 条模板必须是 JSON 对象").arg(i + 1));
        }
        const QJsonObject obj = templates.at(i).toObject();

        const QJsonValue nameValue = obj.value(QStringLiteral("name"));
        if (!nameValue.isString()) {
            return fail(QStringLiteral("第 %1 条模板缺少字符串字段 name").arg(i + 1));
        }
        const QString name = nameValue.toString().trimmed();
        if (name.isEmpty()) {
            return fail(QStringLiteral("第 %1 条模板名称不能为空").arg(i + 1));
        }
        if (name.size() > kMaxShareNameChars) {
            return fail(QStringLiteral("第 %1 条模板名称过长（最多 %2 字符）")
                            .arg(i + 1)
                            .arg(kMaxShareNameChars));
        }

        const QJsonValue contentValue = obj.value(QStringLiteral("content"));
        if (!contentValue.isString()) {
            return fail(QStringLiteral("第 %1 条模板缺少字符串字段 content").arg(i + 1));
        }
        const QString content = contentValue.toString();
        if (content.size() > kMaxShareContentChars) {
            return fail(QStringLiteral("第 %1 条模板正文过长（最多 %2 字符）")
                            .arg(i + 1)
                            .arg(kMaxShareContentChars));
        }

        QString category = kDefaultCategory;
        if (obj.contains(QStringLiteral("category"))) {
            const QJsonValue categoryValue = obj.value(QStringLiteral("category"));
            if (!categoryValue.isString()) {
                return fail(QStringLiteral("第 %1 条模板 category 字段必须是字符串").arg(i + 1));
            }
            category = categoryValue.toString().trimmed();
            if (category.isEmpty()) {
                category = kDefaultCategory;
            }
            if (category.size() > kMaxShareCategoryChars) {
                return fail(QStringLiteral("第 %1 条模板分类名称过长（最多 %2 字符）")
                                .arg(i + 1)
                                .arg(kMaxShareCategoryChars));
            }
        }

        QString description = QStringLiteral("");
        if (obj.contains(QStringLiteral("description"))) {
            const QJsonValue descriptionValue = obj.value(QStringLiteral("description"));
            if (!descriptionValue.isString()) {
                return fail(QStringLiteral("第 %1 条模板 description 字段必须是字符串")
                                .arg(i + 1));
            }
            description = descriptionValue.toString().trimmed();
            if (description.size() > kMaxShareDescriptionChars) {
                return fail(QStringLiteral("第 %1 条模板描述过长（最多 %2 字符）")
                                .arg(i + 1)
                                .arg(kMaxShareDescriptionChars));
            }
        }

        QStringList variables;
        if (obj.contains(QStringLiteral("variables"))) {
            const QJsonValue variablesValue = obj.value(QStringLiteral("variables"));
            if (!variablesValue.isArray()) {
                return fail(QStringLiteral("第 %1 条模板 variables 字段必须是字符串数组")
                                .arg(i + 1));
            }
            const QJsonArray variableArray = variablesValue.toArray();
            if (variableArray.size() > kMaxShareVariables) {
                return fail(QStringLiteral("第 %1 条模板变量数量超过上限（%2）")
                                .arg(i + 1)
                                .arg(kMaxShareVariables));
            }
            QSet<QString> seen;
            for (const QJsonValue& value : variableArray) {
                if (!value.isString()) {
                    return fail(QStringLiteral("第 %1 条模板 variables 只能包含字符串")
                                    .arg(i + 1));
                }
                const QString variable = value.toString().trimmed();
                if (variable.isEmpty() || variable.size() > kMaxShareVariableChars
                    || variable.contains(QLatin1Char('{'))
                    || variable.contains(QLatin1Char('}'))) {
                    return fail(QStringLiteral("第 %1 条模板包含无效变量名").arg(i + 1));
                }
                if (!seen.contains(variable)) {
                    seen.insert(variable);
                    variables.append(variable);
                }
            }
        } else {
            variables = extractVariables(content);
        }

        TemplateShareItem item;
        item.name = name;
        item.description = description;
        item.category = category;
        item.content = content;
        item.variables = variables;
        package.templates.append(item);
    }

    *out = package;
    clearError(error);
    return true;
}

bool TemplateStore::parseSharePackageFile(const QString& filePath, TemplateSharePackage* out,
                                          QString* error)
{
    QByteArray data;
    if (!readBoundedFile(filePath, kMaxSharePackageBytes, &data, error)) {
        return false;
    }
    return parseSharePackage(data, out, error);
}

TemplateImportResult TemplateStore::importSharePackage(const QByteArray& data,
                                                       TemplateImportConflictPolicy policy,
                                                       QString* error)
{
    TemplateImportResult result;
    QString parseError;
    TemplateSharePackage package;
    if (!parseSharePackage(data, &package, &parseError)) {
        result.ok = false;
        result.error = parseError;
        setError(error, parseError);
        return result;
    }
    if (policy != TemplateImportConflictPolicy::Skip
        && policy != TemplateImportConflictPolicy::Rename
        && policy != TemplateImportConflictPolicy::Overwrite) {
        result.ok = false;
        result.error = QStringLiteral("未知的同名模板冲突处理策略");
        setError(error, result.error);
        return result;
    }

    result.ok = true;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const TemplateShareItem& share : package.templates) {
        const QString name = share.name.trimmed();
        const QString category = share.category.trimmed().isEmpty()
            ? kDefaultCategory
            : share.category.trimmed();
        const QString description = share.description.trimmed();
        const int existingIndex = findTemplateIndex(m_items, category, name);

        if (existingIndex >= 0 && policy == TemplateImportConflictPolicy::Skip) {
            ++result.skipped;
            result.warnings.append(
                QStringLiteral("跳过同名模板：%1（分类：%2）").arg(name).arg(category));
            continue;
        }
        if (existingIndex >= 0 && policy == TemplateImportConflictPolicy::Overwrite) {
            m_items[existingIndex].content = share.content;
            m_items[existingIndex].description = description;
            m_items[existingIndex].updatedAtMs = now;
            ++result.overwritten;
            continue;
        }

        QString finalName = name;
        bool wasRenamed = false;
        if (existingIndex >= 0) {
            QString uniqueName;
            for (int suffix = 2; suffix <= 1000; ++suffix) {
                const QString tail = QStringLiteral(" (%1)").arg(suffix);
                QString base = name;
                const int maxBase = qMax(1, kMaxShareNameChars - tail.size());
                if (base.size() > maxBase) {
                    base = base.left(maxBase);
                }
                const QString candidate = base + tail;
                if (!hasDuplicateName(m_items, category, candidate, QString())) {
                    uniqueName = candidate;
                    break;
                }
            }
            if (uniqueName.isEmpty()) {
                result.ok = false;
                result.error = QStringLiteral("无法为同名模板生成唯一名称：%1").arg(name);
                setError(error, result.error);
                return result;
            }
            finalName = uniqueName;
            wasRenamed = true;
        }

        SnippetTemplate added;
        added.name = finalName;
        added.category = category;
        added.content = share.content;
        added.description = description;
        added.updatedAtMs = now;
        QString addError;
        if (!add(&added, &addError)) {
            result.ok = false;
            result.error = addError;
            setError(error, addError);
            return result;
        }
        ++result.imported;
        if (wasRenamed) {
            ++result.renamed;
            result.warnings.append(
                QStringLiteral("重命名同名模板：%1 -> %2").arg(name).arg(finalName));
        }
    }
    clearError(error);
    return result;
}

TemplateImportResult TemplateStore::importSharePackageFromFile(
    const QString& filePath,
    TemplateImportConflictPolicy policy,
    QString* error)
{
    TemplateImportResult result;
    QByteArray data;
    QString readError;
    if (!readBoundedFile(filePath, kMaxSharePackageBytes, &data, &readError)) {
        result.ok = false;
        result.error = readError;
        setError(error, readError);
        return result;
    }
    return importSharePackage(data, policy, error);
}

} // namespace qingmo
