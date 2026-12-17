// QingMo - 声明式插件 manifest 与插件包校验实现
#include "extensions/pluginmanifest.h"

#include "knowledge/templatestore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <limits>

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

/** 是否存在不允许的控制字符（allowWhitespace=true 时允许 \n \r \t）。 */
bool hasForbiddenControls(const QString& text, bool allowWhitespace)
{
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (u >= 0x20 && u != 0x7F) {
            continue;
        }
        if (allowWhitespace && (u == '\n' || u == '\r' || u == '\t')) {
            continue;
        }
        return true;
    }
    return false;
}

/** 检测未配对的 UTF-16 代理项（防止 QString 转 UTF-8 时被静默替换）。 */
bool hasInvalidSurrogates(const QString& text)
{
    for (int i = 0; i < text.size(); ++i) {
        const ushort u = text.at(i).unicode();
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 >= text.size()) {
                return true;
            }
            const ushort low = text.at(i + 1).unicode();
            if (low < 0xDC00 || low > 0xDFFF) {
                return true;
            }
            ++i;
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            return true;
        }
    }
    return false;
}

/** 字符串是否包含非法 Unicode/控制字符。 */
bool isValidText(const QString& text, bool allowWhitespaceControls)
{
    return !hasInvalidSurrogates(text) && !hasForbiddenControls(text, allowWhitespaceControls);
}

/** 受限读取文件：先检查大小，再最多读取 maxBytes+1 字节确认未超限。 */
bool readBoundedFile(const QString& filePath, qint64 maxBytes, QByteArray* out, QString* error)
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
        setError(error, QStringLiteral("无法读取文件：%1（%2）").arg(filePath, file.errorString()));
        return false;
    }
    if (file.size() > maxBytes) {
        setError(error, QStringLiteral("文件超过大小上限（%1 字节）：%2")
                            .arg(maxBytes)
                            .arg(QFileInfo(filePath).fileName()));
        return false;
    }
    const QByteArray bytes = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        setError(error, QStringLiteral("读取文件失败：%1（%2）").arg(filePath, file.errorString()));
        return false;
    }
    if (bytes.size() > maxBytes) {
        setError(error, QStringLiteral("文件超过大小上限（%1 字节）：%2")
                            .arg(maxBytes)
                            .arg(QFileInfo(filePath).fileName()));
        return false;
    }
    if (out) {
        *out = bytes;
    }
    return true;
}

/** 判断 child 是否严格位于 root 目录内部（两者均为规范路径）。 */
bool isPathInside(const QString& childPath, const QString& rootPath)
{
    if (childPath.isEmpty() || rootPath.isEmpty()) {
        return false;
    }
    const QString root = QDir::cleanPath(rootPath);
    const QString child = QDir::cleanPath(childPath);
    if (root == child) {
        return false;
    }
    QString prefix = root;
    if (!prefix.endsWith(QLatin1Char('/'))) {
        prefix += QLatin1Char('/');
    }
#ifdef Q_OS_WIN
    return child.startsWith(prefix, Qt::CaseInsensitive);
#else
    return child.startsWith(prefix, Qt::CaseSensitive);
#endif
}

/** 判断路径是否符合允许的模板文件布局：templates/<名称>.qingmo-template。 */
bool isAllowedTemplateRelativePath(const QString& path)
{
    static const QRegularExpression re(QStringLiteral("^templates/([^/]+)\\.qingmo-template$"));
    return re.match(path).hasMatch() && isSafeRelativePath(path, nullptr);
}

/** 解析 JSON 对象（严格 UTF-8 / 非空 / 根为对象）。 */
bool parseJsonObject(const QByteArray& data, QJsonObject* out, const QString& label,
                     QString* error)
{
    if (data.isEmpty()) {
        setError(error, QStringLiteral("%1内容为空").arg(label));
        return false;
    }
    if (!isValidUtf8(data)) {
        setError(error, QStringLiteral("%1不是有效的 UTF-8 文本或包含 NUL 字节").arg(label));
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        setError(error, QStringLiteral("%1不是有效的 JSON：%2（偏移 %3）")
                            .arg(label, parseError.errorString())
                            .arg(parseError.offset));
        return false;
    }
    if (!doc.isObject()) {
        setError(error, QStringLiteral("%1根节点必须是 JSON 对象").arg(label));
        return false;
    }
    if (out) {
        *out = doc.object();
    }
    return true;
}

/** 读取必需字符串字段（校验类型、代理项与控制字符）。 */
bool requireStringField(const QJsonObject& obj, const QString& key, const QString& context,
                        bool allowWhitespaceControls, QString* out, QString* error)
{
    if (!obj.contains(key)) {
        setError(error, QStringLiteral("%1缺少必需字段 %2").arg(context, key));
        return false;
    }
    const QJsonValue value = obj.value(key);
    if (!value.isString()) {
        setError(error, QStringLiteral("%1字段 %2 必须是字符串").arg(context, key));
        return false;
    }
    const QString text = value.toString();
    if (!isValidText(text, allowWhitespaceControls)) {
        setError(error, QStringLiteral("%1字段 %2 包含非法控制字符或无效 Unicode").arg(context, key));
        return false;
    }
    if (out) {
        *out = text;
    }
    return true;
}

/** 读取可选字符串字段；不存在时保持 out 不变。 */
bool optionalStringField(const QJsonObject& obj, const QString& key, const QString& context,
                         bool allowWhitespaceControls, QString* out, bool* present, QString* error)
{
    if (present) {
        *present = false;
    }
    if (!obj.contains(key)) {
        return true;
    }
    QString text;
    if (!requireStringField(obj, key, context, allowWhitespaceControls, &text, error)) {
        return false;
    }
    if (out) {
        *out = text;
    }
    if (present) {
        *present = true;
    }
    return true;
}

/** 读取整数 JSON 值（拒绝小数/非有限值/字符串等）。 */
bool jsonIntegerValue(const QJsonValue& value, qint64* out)
{
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number) {
        return false;
    }
    if (number < static_cast<double>(std::numeric_limits<int>::min())
        || number > static_cast<double>(std::numeric_limits<int>::max())) {
        return false;
    }
    if (out) {
        *out = static_cast<qint64>(number);
    }
    return true;
}

/** 检查对象只包含允许的键；发现未知键写入中文错误。 */
bool checkAllowedKeys(const QJsonObject& obj, const QSet<QString>& allowed, const QString& context,
                      QString* error)
{
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (!allowed.contains(it.key())) {
            setError(error, QStringLiteral("%1包含未知字段：%2").arg(context, it.key()));
            return false;
        }
    }
    return true;
}

/** 判断字符串是否全为 ASCII 数字。 */
bool isAsciiDigits(const QString& text)
{
    if (text.isEmpty()) {
        return false;
    }
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (u < '0' || u > '9') {
            return false;
        }
    }
    return true;
}

/** 比较两个无前导零的十进制数字串（避免溢出）。 */
int compareNumericString(const QString& left, const QString& right)
{
    if (left.size() != right.size()) {
        return left.size() < right.size() ? -1 : 1;
    }
    const int cmp = QString::compare(left, right, Qt::CaseSensitive);
    return cmp < 0 ? -1 : (cmp > 0 ? 1 : 0);
}

/** 解析后的 SemVer 片段（main 为数字串，pre 为原始预发布标识）。 */
struct SemVerParts {
    /** 主版本号数字串。 */
    QString major;
    /** 次版本号数字串。 */
    QString minor;
    /** 修订号数字串。 */
    QString patch;
    /** 预发布标识（不含 '-'）。 */
    QString prerelease;
    /** 构建元数据（不含 '+'，比较时忽略）。 */
    QString build;
};

/** 严格解析 SemVer 2.0.0 到片段结构。 */
bool parseSemVerParts(const QString& text, SemVerParts* out, QString* error)
{
    static const QRegularExpression re(QStringLiteral(
        "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)"
        "(?:-((?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)"
        "(?:\\.(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*))*))?"
        "(?:\\+([0-9A-Za-z-]+(?:\\.[0-9A-Za-z-]+)*))?$"));
    if (text.isEmpty()) {
        setError(error, QStringLiteral("版本号不能为空"));
        return false;
    }
    if (text.size() > PluginLimits::kMaxVersionChars) {
        setError(error, QStringLiteral("版本号过长（最多 %1 字符）：%2")
                            .arg(PluginLimits::kMaxVersionChars)
                            .arg(text));
        return false;
    }
    if (!isValidUtf8(text.toUtf8()) || hasInvalidSurrogates(text)) {
        setError(error, QStringLiteral("版本号包含非法字符：%1").arg(text));
        return false;
    }
    const QRegularExpressionMatch match = re.match(text);
    if (!match.hasMatch()) {
        setError(error, QStringLiteral("版本号不符合 SemVer 2.0.0 规范：%1").arg(text));
        return false;
    }
    SemVerParts parts;
    parts.major = match.captured(1);
    parts.minor = match.captured(2);
    parts.patch = match.captured(3);
    parts.prerelease = match.captured(4);
    parts.build = match.captured(5);
    if (out) {
        *out = parts;
    }
    return true;
}

/** 比较两个已解析 SemVer，返回 -1/0/1。 */
int compareSemVerParts(const SemVerParts& left, const SemVerParts& right)
{
    int cmp = compareNumericString(left.major, right.major);
    if (cmp != 0) {
        return cmp;
    }
    cmp = compareNumericString(left.minor, right.minor);
    if (cmp != 0) {
        return cmp;
    }
    cmp = compareNumericString(left.patch, right.patch);
    if (cmp != 0) {
        return cmp;
    }
    if (left.prerelease.isEmpty() && right.prerelease.isEmpty()) {
        return 0;
    }
    if (left.prerelease.isEmpty()) {
        return 1;
    }
    if (right.prerelease.isEmpty()) {
        return -1;
    }
    const QStringList leftParts = left.prerelease.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    const QStringList rightParts = right.prerelease.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    const int count = qMin(leftParts.size(), rightParts.size());
    for (int i = 0; i < count; ++i) {
        const QString& a = leftParts.at(i);
        const QString& b = rightParts.at(i);
        const bool aNumeric = isAsciiDigits(a);
        const bool bNumeric = isAsciiDigits(b);
        if (aNumeric && bNumeric) {
            cmp = compareNumericString(a, b);
            if (cmp != 0) {
                return cmp;
            }
            continue;
        }
        if (aNumeric != bNumeric) {
            return aNumeric ? -1 : 1;
        }
        cmp = QString::compare(a, b, Qt::CaseSensitive);
        if (cmp != 0) {
            return cmp < 0 ? -1 : 1;
        }
    }
    if (leftParts.size() == rightParts.size()) {
        return 0;
    }
    return leftParts.size() < rightParts.size() ? -1 : 1;
}

/** 解析贡献命令数组。 */
bool parseCommands(const QJsonValue& value, QVector<PluginCommand>* out, QString* error)
{
    if (!value.isArray()) {
        setError(error, QStringLiteral("contributes.commands 必须是数组"));
        return false;
    }
    const QJsonArray array = value.toArray();
    if (array.isEmpty()) {
        setError(error, QStringLiteral("contributes.commands 不能为空数组"));
        return false;
    }
    if (array.size() > PluginLimits::kMaxCommandsPerPlugin) {
        setError(error, QStringLiteral("命令数量超过上限（%1）")
                            .arg(PluginLimits::kMaxCommandsPerPlugin));
        return false;
    }
    QVector<PluginCommand> commands;
    QSet<QString> seenIds;
    for (int i = 0; i < array.size(); ++i) {
        const QString context = QStringLiteral("第 %1 个命令").arg(i + 1);
        if (!array.at(i).isObject()) {
            setError(error, QStringLiteral("%1必须是 JSON 对象").arg(context));
            return false;
        }
        const QJsonObject obj = array.at(i).toObject();
        if (!checkAllowedKeys(obj, {QStringLiteral("id"), QStringLiteral("title"),
                                    QStringLiteral("description"), QStringLiteral("action")},
                              context, error)) {
            return false;
        }

        PluginCommand command;
        if (!requireStringField(obj, QStringLiteral("id"), context, false, &command.id, error)) {
            return false;
        }
        if (!isValidPluginCommandId(command.id)) {
            setError(error, QStringLiteral("%1的 id 无效：%2（仅允许 a-z0-9_-，长度 1~32）")
                                .arg(context, command.id));
            return false;
        }
        if (seenIds.contains(command.id)) {
            setError(error, QStringLiteral("命令 ID 重复：%1").arg(command.id));
            return false;
        }
        seenIds.insert(command.id);

        if (!requireStringField(obj, QStringLiteral("title"), context, false, &command.title,
                                error)) {
            return false;
        }
        command.title = command.title.trimmed();
        if (command.title.isEmpty() || command.title.size() > PluginLimits::kMaxNameChars) {
            setError(error, QStringLiteral("%1的 title 长度必须为 1~%2 字符")
                                .arg(context)
                                .arg(PluginLimits::kMaxNameChars));
            return false;
        }

        QString description;
        bool hasDescription = false;
        if (!optionalStringField(obj, QStringLiteral("description"), context, false, &description,
                                 &hasDescription, error)) {
            return false;
        }
        if (hasDescription) {
            description = description.trimmed();
            if (description.size() > PluginLimits::kMaxCommandDescriptionChars) {
                setError(error, QStringLiteral("%1的 description 过长（最多 %2 字符）")
                                    .arg(context)
                                    .arg(PluginLimits::kMaxCommandDescriptionChars));
                return false;
            }
            command.description = description;
        }

        if (!obj.contains(QStringLiteral("action"))) {
            setError(error, QStringLiteral("%1缺少必需字段 action").arg(context));
            return false;
        }
        const QJsonValue actionValue = obj.value(QStringLiteral("action"));
        if (!actionValue.isObject()) {
            setError(error, QStringLiteral("%1的 action 必须是 JSON 对象").arg(context));
            return false;
        }
        const QJsonObject actionObj = actionValue.toObject();
        QString type;
        if (!requireStringField(actionObj, QStringLiteral("type"), context + QStringLiteral("的 action"),
                                false, &type, error)) {
            return false;
        }

        if (type == QStringLiteral("insertText")) {
            if (!checkAllowedKeys(actionObj, {QStringLiteral("type"), QStringLiteral("text")},
                                  context + QStringLiteral("的 action"), error)) {
                return false;
            }
            QString text;
            if (!requireStringField(actionObj, QStringLiteral("text"),
                                    context + QStringLiteral("的 action"), true, &text, error)) {
                return false;
            }
            if (text.toUtf8().size() > PluginLimits::kMaxInsertTextBytes) {
                setError(error, QStringLiteral("%1的 insertText 文本超过上限（%2 字节）")
                                    .arg(context)
                                    .arg(PluginLimits::kMaxInsertTextBytes));
                return false;
            }
            command.action.type = PluginActionType::InsertText;
            command.action.text = text;
        } else if (type == QStringLiteral("wrapSelection")) {
            if (!checkAllowedKeys(actionObj,
                                  {QStringLiteral("type"), QStringLiteral("prefix"),
                                   QStringLiteral("suffix"), QStringLiteral("placeholder")},
                                  context + QStringLiteral("的 action"), error)) {
                return false;
            }
            PluginCommandAction action;
            action.type = PluginActionType::WrapSelection;
            if (!requireStringField(actionObj, QStringLiteral("prefix"),
                                    context + QStringLiteral("的 action"), true, &action.prefix,
                                    error)) {
                return false;
            }
            if (!requireStringField(actionObj, QStringLiteral("suffix"),
                                    context + QStringLiteral("的 action"), true, &action.suffix,
                                    error)) {
                return false;
            }
            QString placeholder;
            bool hasPlaceholder = false;
            if (!optionalStringField(actionObj, QStringLiteral("placeholder"),
                                     context + QStringLiteral("的 action"), true, &placeholder,
                                     &hasPlaceholder, error)) {
                return false;
            }
            action.placeholder = hasPlaceholder ? placeholder : QString();
            if (action.prefix.size() > PluginLimits::kMaxWrapFieldChars
                || action.suffix.size() > PluginLimits::kMaxWrapFieldChars
                || action.placeholder.size() > PluginLimits::kMaxWrapFieldChars) {
                setError(error, QStringLiteral("%1的 prefix/suffix/placeholder 超过上限（每个最多 %2 字符）")
                                    .arg(context)
                                    .arg(PluginLimits::kMaxWrapFieldChars));
                return false;
            }
            command.action = action;
        } else {
            setError(error, QStringLiteral("%1的 action.type 未知：%2（仅支持 insertText / wrapSelection）")
                                .arg(context, type));
            return false;
        }
        commands.append(command);
    }
    if (out) {
        *out = commands;
    }
    return true;
}

/** 目录包遍历上下文。 */
struct DirectoryWalkContext {
    QString rootCanonical;
    QMap<QString, QByteArray> files;
    qint64 totalBytes = 0;
    int fileCount = 0;
};

/** 递归遍历目录包，严格校验文件数/大小/深度/路径/符号链接。 */
bool walkPackageDirectory(const QString& absDir, const QString& relDir, int depth,
                          DirectoryWalkContext* ctx, QString* error);

/** 校验文件路径允许列表与大小后读取文件。 */
bool readPackageFile(const QFileInfo& info, const QString& relPath, const QString& rootCanonical,
                     DirectoryWalkContext* ctx, QString* error)
{
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty() || !isPathInside(canonical, rootCanonical)) {
        setError(error, QStringLiteral("插件包文件路径越界：%1").arg(relPath));
        return false;
    }
    if (!isSafeRelativePath(relPath, error)) {
        QString detail = error ? *error : QString();
        setError(error, QStringLiteral("插件包包含不安全的文件路径：%1（%2）").arg(relPath, detail));
        return false;
    }
    const bool isManifest = relPath == QStringLiteral("plugin.json");
    const bool isStyle = !isManifest && relPath.startsWith(QStringLiteral("styles/"))
        && isAllowedStyleRelativePath(relPath, nullptr);
    if (!isManifest && !isStyle && !isAllowedTemplateRelativePath(relPath)) {
        setError(error, QStringLiteral("插件包包含不允许的文件：%1").arg(relPath));
        return false;
    }
    ++ctx->fileCount;
    if (ctx->fileCount > PluginLimits::kMaxPackageFiles) {
        setError(error, QStringLiteral("插件包文件数量超过上限（%1）")
                            .arg(PluginLimits::kMaxPackageFiles));
        return false;
    }
    const qint64 maxBytes = isManifest
        ? PluginLimits::kMaxManifestBytes
        : (isStyle ? PluginLimits::kMaxExportStyleTotalBytes
                   : PluginLimits::kMaxTemplateFileBytes);
    if (info.size() < 0 || info.size() > maxBytes) {
        setError(error, QStringLiteral("插件包文件超过大小上限（%1 字节）：%2")
                            .arg(maxBytes)
                            .arg(relPath));
        return false;
    }
    QByteArray bytes;
    if (!readBoundedFile(info.absoluteFilePath(), maxBytes, &bytes, error)) {
        return false;
    }
    ctx->totalBytes += bytes.size();
    if (ctx->totalBytes > PluginLimits::kMaxPackageTotalBytes) {
        setError(error, QStringLiteral("插件包总大小超过上限（%1 字节）")
                            .arg(PluginLimits::kMaxPackageTotalBytes));
        return false;
    }
    ctx->files.insert(relPath, bytes);
    return true;
}

/** 递归遍历实现。 */
bool walkPackageDirectory(const QString& absDir, const QString& relDir, int depth,
                          DirectoryWalkContext* ctx, QString* error)
{
    QDir dir(absDir);
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QFileInfo& entry : entries) {
        const QString relPath = relDir.isEmpty() ? entry.fileName()
                                                 : relDir + QLatin1Char('/') + entry.fileName();
        if (entry.isSymLink()) {
            setError(error, QStringLiteral("插件包不允许包含符号链接：%1").arg(relPath));
            return false;
        }
        if (entry.isDir()) {
            const int nextDepth = depth + 1;
            if (nextDepth > PluginLimits::kMaxPackageDepth) {
                setError(error, QStringLiteral("插件包目录深度超过上限（%1）")
                                    .arg(PluginLimits::kMaxPackageDepth));
                return false;
            }
            const QString canonicalDir = entry.canonicalFilePath();
            if (canonicalDir.isEmpty() || !isPathInside(canonicalDir, ctx->rootCanonical)) {
                setError(error, QStringLiteral("插件包目录路径越界：%1").arg(relPath));
                return false;
            }
            if (!walkPackageDirectory(entry.absoluteFilePath(), relPath, nextDepth, ctx, error)) {
                return false;
            }
        } else if (entry.isFile()) {
            if (depth + 1 > PluginLimits::kMaxPackageDepth) {
                setError(error, QStringLiteral("插件包目录深度超过上限（%1）")
                                    .arg(PluginLimits::kMaxPackageDepth));
                return false;
            }
            if (!readPackageFile(entry, relPath, ctx->rootCanonical, ctx, error)) {
                return false;
            }
        } else {
            setError(error, QStringLiteral("插件包包含非普通文件：%1").arg(relPath));
            return false;
        }
    }
    return true;
}

/** 解析导出样式贡献数组（内联 CSS 或 styles/*.css 相对路径）。 */
bool parseExportStyles(const QJsonValue& value, QVector<PluginExportStyle>* out, QString* error)
{
    if (!value.isArray()) {
        setError(error, QStringLiteral("contributes.exportStyles 必须是数组"));
        return false;
    }
    const QJsonArray array = value.toArray();
    if (array.isEmpty()) {
        setError(error, QStringLiteral("contributes.exportStyles 不能为空数组"));
        return false;
    }
    if (array.size() > PluginLimits::kMaxExportStyleEntriesPerPlugin) {
        setError(error, QStringLiteral("导出样式条目数量超过上限（%1）")
                            .arg(PluginLimits::kMaxExportStyleEntriesPerPlugin));
        return false;
    }
    QVector<PluginExportStyle> styles;
    QSet<QString> seenFiles;
    qint64 totalInlineBytes = 0;
    for (int i = 0; i < array.size(); ++i) {
        const QString context = QStringLiteral("第 %1 个导出样式").arg(i + 1);
        if (!array.at(i).isString()) {
            setError(error, QStringLiteral("%1必须是 CSS 字符串或 styles/*.css 相对路径")
                                .arg(context));
            return false;
        }
        const QString raw = array.at(i).toString();
        if (!isValidText(raw, true)) {
            setError(error, QStringLiteral("%1包含非法控制字符或无效 Unicode").arg(context));
            return false;
        }
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) {
            setError(error, QStringLiteral("%1不能为空").arg(context));
            return false;
        }
        const bool stylePath = trimmed.startsWith(QStringLiteral("styles/"));
        const bool pathLike = stylePath || trimmed.contains(QLatin1Char('\\'))
            || trimmed.startsWith(QLatin1Char('/')) || trimmed.startsWith(QStringLiteral("./"))
            || trimmed.startsWith(QStringLiteral("../"))
            || trimmed.endsWith(QStringLiteral(".css"), Qt::CaseInsensitive);
        if (stylePath) {
            QString pathError;
            if (!isAllowedStyleRelativePath(trimmed, &pathError)) {
                setError(error, QStringLiteral("%1路径无效：%2").arg(context, pathError));
                return false;
            }
            if (seenFiles.contains(trimmed)) {
                setError(error, QStringLiteral("导出样式文件路径重复：%1").arg(trimmed));
                return false;
            }
            seenFiles.insert(trimmed);
            PluginExportStyle style;
            style.file = trimmed;
            styles.append(style);
        } else if (pathLike) {
            setError(error, QStringLiteral("%1路径必须位于 styles/ 且以 .css 结尾：%2")
                                .arg(context, trimmed));
            return false;
        } else {
            const int bytes = raw.toUtf8().size();
            totalInlineBytes += bytes;
            if (totalInlineBytes > PluginLimits::kMaxExportStyleTotalBytes) {
                setError(error, QStringLiteral("导出样式 CSS 总大小超过上限（%1 字节）")
                                    .arg(PluginLimits::kMaxExportStyleTotalBytes));
                return false;
            }
            PluginExportStyle style;
            style.css = raw;
            styles.append(style);
        }
    }
    if (out) {
        *out = styles;
    }
    return true;
}

/** 允许的主题颜色键集合。 */
const QSet<QString>& themeColorKeys()
{
    static const QSet<QString> keys = {
        QStringLiteral("background"), QStringLiteral("panel"),
        QStringLiteral("editorBg"), QStringLiteral("text"),
        QStringLiteral("muted"), QStringLiteral("accent"),
        QStringLiteral("accentText"), QStringLiteral("border"),
        QStringLiteral("previewBg"), QStringLiteral("previewText"),
        QStringLiteral("codeBg"), QStringLiteral("codeText"),
        QStringLiteral("quoteBg"), QStringLiteral("quoteText"),
        QStringLiteral("selection"), QStringLiteral("hover")
    };
    return keys;
}

/** 校验主题本地 ID：[a-z0-9][a-z0-9_-]{1,31}。 */
bool isValidThemeLocalId(const QString& id)
{
    if (id.isEmpty() || id.size() > PluginLimits::kMaxThemeIdChars) {
        return false;
    }
    static const QRegularExpression re(QStringLiteral("^[a-z0-9][a-z0-9_-]{1,31}$"));
    return !hasInvalidSurrogates(id) && !hasForbiddenControls(id, false)
        && re.match(id).hasMatch();
}

/** 解析主题贡献数组。 */
bool parseThemes(const QJsonValue& value, QVector<PluginThemeDefinition>* out, QString* error)
{
    if (!value.isArray()) {
        setError(error, QStringLiteral("contributes.themes 必须是数组"));
        return false;
    }
    const QJsonArray array = value.toArray();
    if (array.isEmpty()) {
        setError(error, QStringLiteral("contributes.themes 不能为空数组"));
        return false;
    }
    if (array.size() > PluginLimits::kMaxThemesPerPlugin) {
        setError(error, QStringLiteral("主题数量超过上限（%1）")
                            .arg(PluginLimits::kMaxThemesPerPlugin));
        return false;
    }
    QSet<QString> allowed = themeColorKeys();
    allowed.insert(QStringLiteral("id"));
    allowed.insert(QStringLiteral("name"));
    allowed.insert(QStringLiteral("dark"));

    QVector<PluginThemeDefinition> themes;
    QSet<QString> seenIds;
    for (int i = 0; i < array.size(); ++i) {
        const QString context = QStringLiteral("第 %1 个主题").arg(i + 1);
        if (!array.at(i).isObject()) {
            setError(error, QStringLiteral("%1必须是 JSON 对象").arg(context));
            return false;
        }
        const QJsonObject obj = array.at(i).toObject();
        if (!checkAllowedKeys(obj, allowed, context, error)) {
            return false;
        }
        PluginThemeDefinition theme;
        if (!requireStringField(obj, QStringLiteral("id"), context, false, &theme.id, error)) {
            return false;
        }
        if (!isValidThemeLocalId(theme.id)) {
            setError(error, QStringLiteral("%1的 id 无效：%2（需匹配 ^[a-z0-9][a-z0-9_-]{1,31}$）")
                                .arg(context, theme.id));
            return false;
        }
        if (seenIds.contains(theme.id)) {
            setError(error, QStringLiteral("主题 ID 重复：%1").arg(theme.id));
            return false;
        }
        seenIds.insert(theme.id);

        if (!requireStringField(obj, QStringLiteral("name"), context, false, &theme.name,
                                error)) {
            return false;
        }
        theme.name = theme.name.trimmed();
        if (theme.name.isEmpty() || theme.name.size() > PluginLimits::kMaxThemeNameChars) {
            setError(error, QStringLiteral("%1的 name 长度必须为 1~%2 字符")
                                .arg(context)
                                .arg(PluginLimits::kMaxThemeNameChars));
            return false;
        }

        if (obj.contains(QStringLiteral("dark"))) {
            if (!obj.value(QStringLiteral("dark")).isBool()) {
                setError(error, QStringLiteral("%1的 dark 必须是布尔值").arg(context));
                return false;
            }
            theme.dark = obj.value(QStringLiteral("dark")).toBool();
        }

        bool hasAnyColor = false;
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            const QString key = it.key();
            if (key == QStringLiteral("id") || key == QStringLiteral("name")
                || key == QStringLiteral("dark")) {
                continue;
            }
            if (!it.value().isString()) {
                setError(error, QStringLiteral("%1的颜色字段 %2 必须是字符串").arg(context, key));
                return false;
            }
            const QString color = it.value().toString();
            if (!isValidHexColor(color)) {
                setError(error, QStringLiteral("%1的颜色 %2 格式无效：%3（仅允许 #RGB 或 #RRGGBB）")
                                    .arg(context, key, color));
                return false;
            }
            theme.colors.insert(key, color);
            hasAnyColor = true;
        }
        if (!hasAnyColor) {
            setError(error, QStringLiteral("%1至少需要声明一个颜色字段").arg(context));
            return false;
        }
        themes.append(theme);
    }
    if (out) {
        *out = themes;
    }
    return true;
}

/** 校验 manifest 引用的文件存在、无未声明文件，并把样式文件内容解析进 manifest。 */
bool validateAndResolvePackageFiles(PluginManifest* manifest,
                                    const QMap<QString, QByteArray>& files, QString* error)
{
    QSet<QString> declared(manifest->templateFiles.begin(), manifest->templateFiles.end());
    for (const PluginExportStyle& style : manifest->exportStyles) {
        if (!style.file.isEmpty()) {
            declared.insert(style.file);
        }
    }
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (it.key() == QStringLiteral("plugin.json")) {
            continue;
        }
        if (!declared.contains(it.key())) {
            setError(error, QStringLiteral("插件包含未在 manifest 中声明的文件：%1").arg(it.key()));
            return false;
        }
    }
    for (const QString& templatePath : manifest->templateFiles) {
        if (!files.contains(templatePath)) {
            setError(error, QStringLiteral("manifest 引用的模板文件不存在：%1").arg(templatePath));
            return false;
        }
    }
    qint64 totalStyleBytes = 0;
    for (PluginExportStyle& style : manifest->exportStyles) {
        if (style.file.isEmpty()) {
            totalStyleBytes += style.css.toUtf8().size();
            continue;
        }
        if (!files.contains(style.file)) {
            setError(error, QStringLiteral("manifest 引用的导出样式文件不存在：%1")
                                .arg(style.file));
            return false;
        }
        const QByteArray bytes = files.value(style.file);
        if (!isValidUtf8(bytes)) {
            setError(error, QStringLiteral("导出样式文件不是有效的 UTF-8 文本或包含 NUL 字节：%1")
                                .arg(style.file));
            return false;
        }
        const QString css = QString::fromUtf8(bytes);
        if (!isValidText(css, true)) {
            setError(error, QStringLiteral("导出样式文件包含非法控制字符：%1").arg(style.file));
            return false;
        }
        totalStyleBytes += bytes.size();
        style.css = css;
    }
    if (totalStyleBytes > PluginLimits::kMaxExportStyleTotalBytes) {
        setError(error, QStringLiteral("导出样式 CSS 总大小超过上限（%1 字节）")
                            .arg(PluginLimits::kMaxExportStyleTotalBytes));
        return false;
    }
    return true;
}

} // namespace

QString pluginPermissionName(PluginPermission permission)
{
    switch (permission) {
    case PluginPermission::Templates:
        return QStringLiteral("templates");
    case PluginPermission::Commands:
        return QStringLiteral("commands");
    case PluginPermission::ExportStyles:
        return QStringLiteral("exportStyles");
    case PluginPermission::Themes:
        return QStringLiteral("themes");
    }
    return QString();
}

bool parsePluginPermission(const QString& name, PluginPermission* out)
{
    if (name == QStringLiteral("templates")) {
        if (out) {
            *out = PluginPermission::Templates;
        }
        return true;
    }
    if (name == QStringLiteral("commands")) {
        if (out) {
            *out = PluginPermission::Commands;
        }
        return true;
    }
    if (name == QStringLiteral("exportStyles")) {
        if (out) {
            *out = PluginPermission::ExportStyles;
        }
        return true;
    }
    if (name == QStringLiteral("themes")) {
        if (out) {
            *out = PluginPermission::Themes;
        }
        return true;
    }
    return false;
}

QStringList pluginPermissionNames(const QVector<PluginPermission>& permissions)
{
    QStringList names;
    for (const PluginPermission permission : permissions) {
        names.append(pluginPermissionName(permission));
    }
    return names;
}

QString currentQingmoVersion()
{
    return QStringLiteral("0.1.0");
}

int supportedPluginApiVersion()
{
    return 1;
}

bool parseSemVer(const QString& text, QString* error)
{
    return parseSemVerParts(text, nullptr, error);
}

int compareSemVer(const QString& left, const QString& right, QString* error)
{
    SemVerParts leftParts;
    SemVerParts rightParts;
    if (!parseSemVerParts(left, &leftParts, error)) {
        return 0;
    }
    if (!parseSemVerParts(right, &rightParts, error)) {
        return 0;
    }
    clearError(error);
    return compareSemVerParts(leftParts, rightParts);
}

bool versionSatisfiesRange(const QString& version, const QString& range, bool* satisfied,
                           QString* error)
{
    if (satisfied) {
        *satisfied = false;
    }
    SemVerParts versionParts;
    if (!parseSemVerParts(version, &versionParts, error)) {
        return false;
    }
    const QString trimmedRange = range.trimmed();
    if (trimmedRange.isEmpty()) {
        setError(error, QStringLiteral("版本范围不能为空"));
        return false;
    }
    const QStringList tokens = trimmedRange.split(QRegularExpression(QStringLiteral("\\s+")),
                                                  Qt::SkipEmptyParts);
    if (tokens.isEmpty()) {
        setError(error, QStringLiteral("版本范围不能为空"));
        return false;
    }
    bool allSatisfied = true;
    for (const QString& token : tokens) {
        QString op;
        QString versionText;
        if (token.startsWith(QStringLiteral(">="))) {
            op = QStringLiteral(">=");
            versionText = token.mid(2);
        } else if (token.startsWith(QStringLiteral("<="))) {
            op = QStringLiteral("<=");
            versionText = token.mid(2);
        } else if (token.startsWith(QLatin1Char('>'))) {
            op = QStringLiteral(">");
            versionText = token.mid(1);
        } else if (token.startsWith(QLatin1Char('<'))) {
            op = QStringLiteral("<");
            versionText = token.mid(1);
        } else if (token.startsWith(QLatin1Char('='))) {
            op = QStringLiteral("=");
            versionText = token.mid(1);
        } else {
            setError(error, QStringLiteral("版本范围比较器无效：%1（仅支持 >= <= > < =）").arg(token));
            return false;
        }
        if (versionText.isEmpty() || versionText.contains(QLatin1Char('*'))
            || versionText.contains(QLatin1Char('x')) || versionText.contains(QLatin1Char('X'))
            || versionText.contains(QStringLiteral("||"))) {
            setError(error, QStringLiteral("版本范围包含不支持的写法：%1").arg(token));
            return false;
        }
        SemVerParts boundParts;
        QString boundError;
        if (!parseSemVerParts(versionText, &boundParts, &boundError)) {
            setError(error, QStringLiteral("版本范围中的版本号无效：%1（%2）").arg(token, boundError));
            return false;
        }
        if (!boundParts.prerelease.isEmpty()) {
            setError(error, QStringLiteral("版本范围不支持预发布版本：%1").arg(token));
            return false;
        }
        const int cmp = compareSemVerParts(versionParts, boundParts);
        bool tokenOk = false;
        if (op == QStringLiteral(">=")) {
            tokenOk = cmp >= 0;
        } else if (op == QStringLiteral("<=")) {
            tokenOk = cmp <= 0;
        } else if (op == QStringLiteral(">")) {
            tokenOk = cmp > 0;
        } else if (op == QStringLiteral("<")) {
            tokenOk = cmp < 0;
        } else if (op == QStringLiteral("=")) {
            tokenOk = cmp == 0;
        }
        if (!tokenOk) {
            allSatisfied = false;
        }
    }
    if (satisfied) {
        *satisfied = allSatisfied;
    }
    clearError(error);
    return true;
}

bool isValidPluginId(const QString& id)
{
    static const QRegularExpression re(QStringLiteral("^[a-z0-9][a-z0-9._-]{2,63}$"));
    return !hasInvalidSurrogates(id) && !hasForbiddenControls(id, false) && re.match(id).hasMatch();
}

bool isValidPluginCommandId(const QString& commandId)
{
    static const QRegularExpression re(QStringLiteral("^[a-z0-9_-]{1,32}$"));
    return !hasInvalidSurrogates(commandId) && !hasForbiddenControls(commandId, false)
        && re.match(commandId).hasMatch();
}

bool isValidLicenseId(const QString& license)
{
    if (license.isEmpty() || license.size() > PluginLimits::kMaxLicenseChars) {
        return false;
    }
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9.+-]*$"));
    return !hasInvalidSurrogates(license) && !hasForbiddenControls(license, false)
        && re.match(license).hasMatch();
}

bool isCopyleftLicense(const QString& license)
{
    const QString upper = license.toUpper();
    return upper.contains(QStringLiteral("GPL"));
}

bool isPermissiveLicense(const QString& license)
{
    static const QSet<QString> whitelist = {
        QStringLiteral("MIT"),
        QStringLiteral("APACHE-2.0"),
        QStringLiteral("BSD-2-CLAUSE"),
        QStringLiteral("BSD-3-CLAUSE"),
        QStringLiteral("ISC"),
        QStringLiteral("CC0-1.0"),
        QStringLiteral("UNLICENSE"),
        QStringLiteral("ZLIB"),
        QStringLiteral("BSL-1.0"),
        QStringLiteral("0BSD")
    };
    return whitelist.contains(license.toUpper());
}

QString licenseWarningFor(const QString& license)
{
    if (license.trimmed().isEmpty()) {
        return QStringLiteral("未声明许可证，请确认模板/插件来源与授权");
    }
    if (isCopyleftLicense(license)) {
        return QStringLiteral("许可证 %1 属于 GPL/AGPL/LGPL 家族，可能与商用分发不兼容，请确认授权")
            .arg(license);
    }
    if (!isPermissiveLicense(license)) {
        return QStringLiteral("许可证 %1 不在宽松许可白名单内，请确认授权").arg(license);
    }
    return QString();
}

bool isSafeRelativePath(const QString& path, QString* error)
{
    auto fail = [error](const QString& message) {
        setError(error, message);
        return false;
    };
    if (path.isEmpty()) {
        return fail(QStringLiteral("路径不能为空"));
    }
    if (path.size() > PluginLimits::kMaxPathChars) {
        return fail(QStringLiteral("路径过长（最多 %1 字符）").arg(PluginLimits::kMaxPathChars));
    }
    if (path != path.trimmed()) {
        return fail(QStringLiteral("路径不能包含首尾空白：%1").arg(path));
    }
    if (hasInvalidSurrogates(path) || hasForbiddenControls(path, false)) {
        return fail(QStringLiteral("路径包含非法控制字符或无效 Unicode：%1").arg(path));
    }
    if (path.contains(QLatin1Char('\\'))) {
        return fail(QStringLiteral("路径不能包含反斜杠：%1").arg(path));
    }
    if (path.startsWith(QLatin1Char('/')) || QDir::isAbsolutePath(path)) {
        return fail(QStringLiteral("不允许绝对路径：%1").arg(path));
    }
    if (path.contains(QLatin1Char(':'))) {
        return fail(QStringLiteral("路径不能包含冒号或盘符：%1").arg(path));
    }
    const QStringList parts = path.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    if (parts.size() > PluginLimits::kMaxPackageDepth) {
        return fail(QStringLiteral("路径层级过深（最多 %1 层）：%2")
                        .arg(PluginLimits::kMaxPackageDepth)
                        .arg(path));
    }
    for (const QString& part : parts) {
        if (part.isEmpty()) {
            return fail(QStringLiteral("路径不能包含空路径段：%1").arg(path));
        }
        if (part == QStringLiteral(".") || part == QStringLiteral("..")) {
            return fail(QStringLiteral("路径不允许包含 . 或 ..：%1").arg(path));
        }
        if (part.endsWith(QLatin1Char('.')) || part.endsWith(QLatin1Char(' '))) {
            return fail(QStringLiteral("路径段不能以点或空格结尾：%1").arg(path));
        }
        for (const QChar ch : part) {
            const ushort u = ch.unicode();
            if (u == '<' || u == '>' || u == '"' || u == '|' || u == '?' || u == '*') {
                return fail(QStringLiteral("路径包含非法文件名字符：%1").arg(path));
            }
        }
        const int dotIndex = part.indexOf(QLatin1Char('.'));
        const QString base = (dotIndex >= 0 ? part.left(dotIndex) : part).toUpper();
        bool reserved = base == QStringLiteral("CON") || base == QStringLiteral("PRN")
            || base == QStringLiteral("AUX") || base == QStringLiteral("NUL");
        if (!reserved && base.size() == 4
            && (base.startsWith(QStringLiteral("COM")) || base.startsWith(QStringLiteral("LPT")))) {
            const QChar digit = base.at(3);
            reserved = digit >= QLatin1Char('1') && digit <= QLatin1Char('9');
        }
        if (reserved) {
            return fail(QStringLiteral("路径包含 Windows 保留名：%1").arg(path));
        }
    }
    clearError(error);
    return true;
}

bool isAllowedStyleRelativePath(const QString& path, QString* error)
{
    static const QRegularExpression re(QStringLiteral("^styles/([^/]+)\\.css$"));
    if (!isSafeRelativePath(path, error)) {
        return false;
    }
    if (!re.match(path).hasMatch()) {
        setError(error, QStringLiteral("导出样式路径必须位于 styles/ 且以 .css 结尾：%1").arg(path));
        return false;
    }
    clearError(error);
    return true;
}

bool isValidHexColor(const QString& text)
{
    static const QRegularExpression re(QStringLiteral("^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6})$"));
    return !hasInvalidSurrogates(text) && !hasForbiddenControls(text, false)
        && re.match(text).hasMatch();
}

QString pluginThemeFullId(const QString& pluginId, const QString& themeId)
{
    return QStringLiteral("plugin:%1:%2").arg(pluginId, themeId);
}

bool parsePluginManifest(const QByteArray& json, PluginManifest* out, QString* error)
{
    if (!out) {
        setError(error, QStringLiteral("输出参数不能为空"));
        return false;
    }
    *out = PluginManifest();
    auto fail = [out, error](const QString& message) {
        *out = PluginManifest();
        setError(error, message);
        return false;
    };

    if (json.size() > PluginLimits::kMaxManifestBytes) {
        return fail(QStringLiteral("manifest 超过大小上限（%1 字节）")
                        .arg(PluginLimits::kMaxManifestBytes));
    }
    QJsonObject root;
    QString parseError;
    if (!parseJsonObject(json, &root, QStringLiteral("manifest "), &parseError)) {
        return fail(parseError);
    }

    PluginManifest manifest;

    // format
    {
        QString format;
        if (!requireStringField(root, QStringLiteral("format"), QStringLiteral("manifest "), false,
                                &format, &parseError)) {
            return fail(parseError);
        }
        if (format != QStringLiteral("qingmo-plugin")) {
            return fail(QStringLiteral("manifest format 字段必须为 qingmo-plugin"));
        }
        manifest.format = format;
    }

    // id
    if (!requireStringField(root, QStringLiteral("id"), QStringLiteral("manifest "), false,
                            &manifest.id, &parseError)) {
        return fail(parseError);
    }
    if (!isValidPluginId(manifest.id)) {
        return fail(QStringLiteral("插件 id 格式无效：%1（需匹配 ^[a-z0-9][a-z0-9._-]{2,63}$）")
                        .arg(manifest.id));
    }

    // name
    if (!requireStringField(root, QStringLiteral("name"), QStringLiteral("manifest "), false,
                            &manifest.name, &parseError)) {
        return fail(parseError);
    }
    manifest.name = manifest.name.trimmed();
    if (manifest.name.isEmpty() || manifest.name.size() > PluginLimits::kMaxNameChars) {
        return fail(QStringLiteral("插件 name 长度必须为 1~%1 字符")
                        .arg(PluginLimits::kMaxNameChars));
    }

    // description（必需字段，可为空字符串，≤500 字符）
    if (!requireStringField(root, QStringLiteral("description"), QStringLiteral("manifest "),
                            false, &manifest.description, &parseError)) {
        return fail(parseError);
    }
    manifest.description = manifest.description.trimmed();
    if (manifest.description.size() > PluginLimits::kMaxDescriptionChars) {
        return fail(QStringLiteral("插件 description 过长（最多 %1 字符）")
                        .arg(PluginLimits::kMaxDescriptionChars));
    }

    // version
    if (!requireStringField(root, QStringLiteral("version"), QStringLiteral("manifest "), false,
                            &manifest.version, &parseError)) {
        return fail(parseError);
    }
    manifest.version = manifest.version.trimmed();
    if (!parseSemVer(manifest.version, &parseError)) {
        return fail(QStringLiteral("插件 version 无效：%1").arg(parseError));
    }

    // author
    if (!requireStringField(root, QStringLiteral("author"), QStringLiteral("manifest "), false,
                            &manifest.author, &parseError)) {
        return fail(parseError);
    }
    manifest.author = manifest.author.trimmed();
    if (manifest.author.isEmpty()
        || manifest.author.size() > PluginLimits::kMaxAuthorChars) {
        return fail(QStringLiteral("插件 author 长度必须为 1~%1 字符")
                        .arg(PluginLimits::kMaxAuthorChars));
    }

    // license
    if (!requireStringField(root, QStringLiteral("license"), QStringLiteral("manifest "), false,
                            &manifest.license, &parseError)) {
        return fail(parseError);
    }
    manifest.license = manifest.license.trimmed();
    if (!isValidLicenseId(manifest.license)) {
        return fail(QStringLiteral("插件 license 不是有效的 SPDX 标识符：%1")
                        .arg(manifest.license));
    }
    manifest.licenseWarning = licenseWarningFor(manifest.license);

    // qingmoVersion
    if (!requireStringField(root, QStringLiteral("qingmoVersion"), QStringLiteral("manifest "),
                            false, &manifest.qingmoVersion, &parseError)) {
        return fail(parseError);
    }
    manifest.qingmoVersion = manifest.qingmoVersion.trimmed();
    {
        bool dummySatisfied = false;
        if (!versionSatisfiesRange(currentQingmoVersion(), manifest.qingmoVersion,
                                   &dummySatisfied, &parseError)) {
            return fail(QStringLiteral("插件 qingmoVersion 无效：%1").arg(parseError));
        }
    }

    // apiVersion（非负整数；高于支持值由 PluginManager 标记 Incompatible）
    if (!root.contains(QStringLiteral("apiVersion"))) {
        return fail(QStringLiteral("manifest 缺少必需字段 apiVersion"));
    }
    {
        qint64 apiValue = 0;
        if (!jsonIntegerValue(root.value(QStringLiteral("apiVersion")), &apiValue)
            || apiValue < 0) {
            return fail(QStringLiteral("manifest 字段 apiVersion 必须是非负整数"));
        }
        manifest.apiVersion = static_cast<int>(apiValue);
    }

    // permissions
    if (!root.contains(QStringLiteral("permissions"))) {
        return fail(QStringLiteral("manifest 缺少必需字段 permissions"));
    }
    {
        const QJsonValue value = root.value(QStringLiteral("permissions"));
        if (!value.isArray()) {
            return fail(QStringLiteral("manifest 字段 permissions 必须是数组"));
        }
        const QJsonArray array = value.toArray();
        QSet<QString> seen;
        for (const QJsonValue& entry : array) {
            if (!entry.isString()) {
                return fail(QStringLiteral("manifest 的 permissions 只能包含字符串"));
            }
            const QString name = entry.toString();
            PluginPermission permission;
            if (!parsePluginPermission(name, &permission)) {
                return fail(QStringLiteral(
                    "未知的插件权限：%1（仅支持 templates / commands / exportStyles / themes）")
                                .arg(name));
            }
            if (seen.contains(name)) {
                return fail(QStringLiteral("权限重复声明：%1").arg(name));
            }
            seen.insert(name);
            manifest.permissions.append(permission);
        }
    }

    // contributes
    if (!root.contains(QStringLiteral("contributes"))) {
        return fail(QStringLiteral("manifest 缺少必需字段 contributes"));
    }
    {
        const QJsonValue contributesValue = root.value(QStringLiteral("contributes"));
        if (!contributesValue.isObject()) {
            return fail(QStringLiteral("manifest 字段 contributes 必须是 JSON 对象"));
        }
        const QJsonObject contributes = contributesValue.toObject();
        if (!checkAllowedKeys(contributes,
                              {QStringLiteral("templates"), QStringLiteral("commands"),
                               QStringLiteral("exportStyles"), QStringLiteral("themes")},
                              QStringLiteral("contributes"), &parseError)) {
            return fail(parseError);
        }

        bool hasTemplates = false;
        if (contributes.contains(QStringLiteral("templates"))) {
            hasTemplates = true;
            const QJsonValue templatesValue = contributes.value(QStringLiteral("templates"));
            if (!templatesValue.isArray()) {
                return fail(QStringLiteral("contributes.templates 必须是字符串数组"));
            }
            const QJsonArray array = templatesValue.toArray();
            if (array.isEmpty()) {
                return fail(QStringLiteral("contributes.templates 不能为空数组"));
            }
            if (array.size() > PluginLimits::kMaxTemplatesPerPlugin) {
                return fail(QStringLiteral("模板文件数量超过上限（%1）")
                                .arg(PluginLimits::kMaxTemplatesPerPlugin));
            }
            QSet<QString> seenPaths;
            for (const QJsonValue& entry : array) {
                if (!entry.isString()) {
                    return fail(QStringLiteral("contributes.templates 只能包含字符串"));
                }
                const QString path = entry.toString();
                QString pathError;
                if (!isSafeRelativePath(path, &pathError)) {
                    return fail(QStringLiteral("模板文件路径无效：%1（%2）").arg(path, pathError));
                }
                if (!isAllowedTemplateRelativePath(path)) {
                    return fail(QStringLiteral("模板文件路径必须位于 templates/ 且以 .qingmo-template 结尾：%1")
                                    .arg(path));
                }
                if (seenPaths.contains(path)) {
                    return fail(QStringLiteral("模板文件路径重复：%1").arg(path));
                }
                seenPaths.insert(path);
                manifest.templateFiles.append(path);
            }
        }

        bool hasCommands = false;
        if (contributes.contains(QStringLiteral("commands"))) {
            hasCommands = true;
            if (!parseCommands(contributes.value(QStringLiteral("commands")), &manifest.commands,
                               &parseError)) {
                return fail(parseError);
            }
        }

        bool hasExportStyles = false;
        if (contributes.contains(QStringLiteral("exportStyles"))) {
            hasExportStyles = true;
            if (!parseExportStyles(contributes.value(QStringLiteral("exportStyles")),
                                   &manifest.exportStyles, &parseError)) {
                return fail(parseError);
            }
        }

        bool hasThemes = false;
        if (contributes.contains(QStringLiteral("themes"))) {
            hasThemes = true;
            if (!parseThemes(contributes.value(QStringLiteral("themes")), &manifest.themes,
                             &parseError)) {
                return fail(parseError);
            }
        }

        if (!hasTemplates && !hasCommands && !hasExportStyles && !hasThemes) {
            return fail(QStringLiteral(
                "contributes 至少需要声明 templates、commands、exportStyles 或 themes 之一"));
        }

        const bool allowsTemplates = manifest.permissions.contains(PluginPermission::Templates);
        const bool allowsCommands = manifest.permissions.contains(PluginPermission::Commands);
        const bool allowsExportStyles =
            manifest.permissions.contains(PluginPermission::ExportStyles);
        const bool allowsThemes = manifest.permissions.contains(PluginPermission::Themes);
        if (hasTemplates && !allowsTemplates) {
            return fail(QStringLiteral("contributes.templates 需要在 permissions 中声明 templates 权限"));
        }
        if (allowsTemplates && !hasTemplates) {
            return fail(QStringLiteral("permissions 声明了 templates，但 contributes 未提供 templates"));
        }
        if (hasCommands && !allowsCommands) {
            return fail(QStringLiteral("contributes.commands 需要在 permissions 中声明 commands 权限"));
        }
        if (allowsCommands && !hasCommands) {
            return fail(QStringLiteral("permissions 声明了 commands，但 contributes 未提供 commands"));
        }
        if (hasExportStyles && !allowsExportStyles) {
            return fail(QStringLiteral(
                "contributes.exportStyles 需要在 permissions 中声明 exportStyles 权限"));
        }
        if (allowsExportStyles && !hasExportStyles) {
            return fail(QStringLiteral(
                "permissions 声明了 exportStyles，但 contributes 未提供 exportStyles"));
        }
        if (hasThemes && !allowsThemes) {
            return fail(QStringLiteral("contributes.themes 需要在 permissions 中声明 themes 权限"));
        }
        if (allowsThemes && !hasThemes) {
            return fail(QStringLiteral("permissions 声明了 themes，但 contributes 未提供 themes"));
        }
    }

    *out = manifest;
    clearError(error);
    return true;
}

bool loadPluginPackageFromDirectory(const QString& dirPath, PluginPackage* out, QString* error)
{
    if (!out) {
        setError(error, QStringLiteral("输出参数不能为空"));
        return false;
    }
    *out = PluginPackage();
    auto fail = [out, error](const QString& message) {
        *out = PluginPackage();
        setError(error, message);
        return false;
    };
    if (dirPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("插件目录路径为空"));
    }
    QFileInfo dirInfo(dirPath);
    if (!dirInfo.exists()) {
        return fail(QStringLiteral("插件目录不存在：%1").arg(dirPath));
    }
    if (dirInfo.isSymLink()) {
        return fail(QStringLiteral("插件目录不能是符号链接：%1").arg(dirPath));
    }
    if (!dirInfo.isDir()) {
        return fail(QStringLiteral("插件路径不是目录：%1").arg(dirPath));
    }
    const QString rootCanonical = dirInfo.canonicalFilePath();
    if (rootCanonical.isEmpty()) {
        return fail(QStringLiteral("无法解析插件目录路径：%1").arg(dirPath));
    }

    DirectoryWalkContext ctx;
    ctx.rootCanonical = rootCanonical;
    if (!walkPackageDirectory(dirInfo.absoluteFilePath(), QString(), 0, &ctx, error)) {
        return fail(error && !error->isEmpty() ? *error : QStringLiteral("读取插件目录失败"));
    }
    if (!ctx.files.contains(QStringLiteral("plugin.json"))) {
        return fail(QStringLiteral("插件目录缺少 plugin.json：%1").arg(dirPath));
    }
    PluginManifest manifest;
    QString manifestError;
    if (!parsePluginManifest(ctx.files.value(QStringLiteral("plugin.json")), &manifest,
                             &manifestError)) {
        return fail(manifestError);
    }
    if (!validateAndResolvePackageFiles(&manifest, ctx.files, &manifestError)) {
        return fail(manifestError);
    }

    PluginPackage package;
    package.manifest = manifest;
    package.files = ctx.files;
    package.fromSingleFile = false;
    package.sourcePath = rootCanonical;
    package.sha256 = computePackageSha256(package.files);
    *out = package;
    clearError(error);
    return true;
}

bool loadPluginPackageFromFile(const QString& filePath, PluginPackage* out, QString* error)
{
    if (!out) {
        setError(error, QStringLiteral("输出参数不能为空"));
        return false;
    }
    *out = PluginPackage();
    auto fail = [out, error](const QString& message) {
        *out = PluginPackage();
        setError(error, message);
        return false;
    };
    if (filePath.trimmed().isEmpty()) {
        return fail(QStringLiteral("插件包文件路径为空"));
    }
    QFileInfo fileInfo(filePath);
    if (fileInfo.isSymLink()) {
        return fail(QStringLiteral("插件包文件不能是符号链接：%1").arg(filePath));
    }
    if (!fileInfo.exists()) {
        return fail(QStringLiteral("插件包文件不存在：%1").arg(filePath));
    }
    if (!fileInfo.isFile()) {
        return fail(QStringLiteral("插件包路径不是普通文件：%1").arg(filePath));
    }
    if (!fileInfo.fileName().endsWith(QStringLiteral(".qingmo-plugin"), Qt::CaseInsensitive)) {
        return fail(QStringLiteral("单文件插件包扩展名必须为 .qingmo-plugin：%1").arg(filePath));
    }

    QByteArray raw;
    if (!readBoundedFile(fileInfo.absoluteFilePath(), PluginLimits::kMaxPackageTotalBytes, &raw,
                         error)) {
        return fail(error && !error->isEmpty() ? *error : QStringLiteral("读取插件包失败"));
    }
    QJsonObject root;
    QString parseError;
    if (!parseJsonObject(raw, &root, QStringLiteral("单文件插件包"), &parseError)) {
        return fail(parseError);
    }
    QString format;
    if (!requireStringField(root, QStringLiteral("format"), QStringLiteral("单文件插件包"), false,
                            &format, &parseError)) {
        return fail(parseError);
    }
    if (format != QStringLiteral("qingmo-plugin-bundle")) {
        return fail(QStringLiteral("单文件插件包 format 必须为 qingmo-plugin-bundle"));
    }
    if (!root.contains(QStringLiteral("version"))) {
        return fail(QStringLiteral("单文件插件包缺少必需字段 version"));
    }
    qint64 versionValue = 0;
    if (!jsonIntegerValue(root.value(QStringLiteral("version")), &versionValue)
        || versionValue != 1) {
        return fail(QStringLiteral("不支持的单文件插件包版本（当前仅支持 1）"));
    }
    if (!root.contains(QStringLiteral("manifest"))) {
        return fail(QStringLiteral("单文件插件包缺少必需字段 manifest"));
    }
    if (!root.value(QStringLiteral("manifest")).isObject()) {
        return fail(QStringLiteral("单文件插件包 manifest 必须是 JSON 对象"));
    }
    if (!root.contains(QStringLiteral("files"))) {
        return fail(QStringLiteral("单文件插件包缺少必需字段 files"));
    }
    if (!root.value(QStringLiteral("files")).isObject()) {
        return fail(QStringLiteral("单文件插件包 files 必须是 JSON 对象"));
    }

    const QJsonObject manifestObj = root.value(QStringLiteral("manifest")).toObject();
    const QByteArray manifestBytes = QJsonDocument(manifestObj).toJson(QJsonDocument::Compact);
    if (manifestBytes.size() > PluginLimits::kMaxManifestBytes) {
        return fail(QStringLiteral("manifest 超过大小上限（%1 字节）")
                        .arg(PluginLimits::kMaxManifestBytes));
    }
    PluginManifest manifest;
    if (!parsePluginManifest(manifestBytes, &manifest, &parseError)) {
        return fail(parseError);
    }

    const QJsonObject filesObj = root.value(QStringLiteral("files")).toObject();
    QSet<QString> declared(manifest.templateFiles.begin(), manifest.templateFiles.end());
    for (const PluginExportStyle& style : manifest.exportStyles) {
        if (!style.file.isEmpty()) {
            declared.insert(style.file);
        }
    }
    if (1 + filesObj.size() > PluginLimits::kMaxPackageFiles) {
        return fail(QStringLiteral("插件包文件数量超过上限（%1）")
                        .arg(PluginLimits::kMaxPackageFiles));
    }

    PluginPackage package;
    package.manifest = manifest;
    package.fromSingleFile = true;
    package.sourcePath = fileInfo.absoluteFilePath();
    package.files.insert(QStringLiteral("plugin.json"), manifestBytes);
    qint64 totalBytes = manifestBytes.size();

    for (auto it = filesObj.begin(); it != filesObj.end(); ++it) {
        const QString relPath = it.key();
        if (relPath == QStringLiteral("plugin.json")) {
            return fail(QStringLiteral("单文件插件包的 files 不能包含 plugin.json"));
        }
        const bool isStylePath = relPath.startsWith(QStringLiteral("styles/"))
            && isAllowedStyleRelativePath(relPath, nullptr);
        QString pathError;
        if (!isSafeRelativePath(relPath, &pathError)
            || (!isAllowedTemplateRelativePath(relPath) && !isStylePath)) {
            return fail(QStringLiteral("单文件插件包包含不安全的文件路径：%1（%2）")
                            .arg(relPath, pathError.isEmpty() ? QStringLiteral("布局不允许")
                                                              : pathError));
        }
        if (!declared.contains(relPath)) {
            return fail(QStringLiteral("单文件插件包包含未在 manifest 中声明的文件：%1").arg(relPath));
        }
        if (!it.value().isString()) {
            return fail(QStringLiteral("单文件插件包的文件内容必须是文本字符串：%1").arg(relPath));
        }
        const QString content = it.value().toString();
        if (hasInvalidSurrogates(content)) {
            return fail(QStringLiteral("单文件插件包文件包含无效 Unicode：%1").arg(relPath));
        }
        const QByteArray bytes = content.toUtf8();
        if (!isValidUtf8(bytes)) {
            return fail(QStringLiteral("单文件插件包文件包含非法 UTF-8/NUL 字节：%1").arg(relPath));
        }
        const qint64 maxBytes = isStylePath ? PluginLimits::kMaxExportStyleTotalBytes
                                            : PluginLimits::kMaxTemplateFileBytes;
        if (bytes.size() > maxBytes) {
            return fail(QStringLiteral("%1超过大小上限（%2 字节）：%3")
                            .arg(isStylePath ? QStringLiteral("导出样式文件")
                                             : QStringLiteral("模板文件"))
                            .arg(maxBytes)
                            .arg(relPath));
        }
        totalBytes += bytes.size();
        if (totalBytes > PluginLimits::kMaxPackageTotalBytes) {
            return fail(QStringLiteral("插件包总大小超过上限（%1 字节）")
                            .arg(PluginLimits::kMaxPackageTotalBytes));
        }
        package.files.insert(relPath, bytes);
    }

    QString refError;
    if (!validateAndResolvePackageFiles(&manifest, package.files, &refError)) {
        return fail(refError);
    }
    package.manifest = manifest;
    package.sha256 = computePackageSha256(package.files);
    *out = package;
    clearError(error);
    return true;
}

bool loadPluginPackage(const QString& path, PluginPackage* out, QString* error)
{
    if (path.trimmed().isEmpty()) {
        setError(error, QStringLiteral("插件包路径为空"));
        return false;
    }
    QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        setError(error, QStringLiteral("插件包路径不存在：%1").arg(path));
        return false;
    }
    if (info.isDir() && !info.isSymLink()) {
        return loadPluginPackageFromDirectory(path, out, error);
    }
    return loadPluginPackageFromFile(path, out, error);
}

QString computePackageSha256(const QMap<QString, QByteArray>& files)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (auto it = files.begin(); it != files.end(); ++it) {
        hash.addData(it.key().toUtf8());
        hash.addData("\0", 1);
        hash.addData(it.value());
        hash.addData("\0", 1);
    }
    return QString::fromLatin1(hash.result().toHex());
}

QString sha256Hex(const QByteArray& data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

bool isValidUtf8(const QByteArray& data)
{
    const int size = data.size();
    int i = 0;
    while (i < size) {
        const unsigned char c = static_cast<unsigned char>(data.at(i));
        if (c == 0) {
            return false;
        }
        if (c < 0x80) {
            ++i;
            continue;
        }
        int extra = 0;
        unsigned int codePoint = 0;
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
            codePoint = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
            codePoint = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
            codePoint = c & 0x07;
        } else {
            return false;
        }
        if (i + extra >= size) {
            return false;
        }
        for (int j = 1; j <= extra; ++j) {
            const unsigned char cc = static_cast<unsigned char>(data.at(i + j));
            if ((cc & 0xC0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (cc & 0x3F);
        }
        if (extra == 1 && codePoint < 0x80) {
            return false;
        }
        if (extra == 2 && codePoint < 0x800) {
            return false;
        }
        if (extra == 3 && codePoint < 0x10000) {
            return false;
        }
        if (codePoint > 0x10FFFF) {
            return false;
        }
        if (codePoint >= 0xD800 && codePoint <= 0xDFFF) {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

PluginCommandResult applyPluginCommand(const PluginCommandAction& action,
                                       const PluginCommandInput& input)
{
    PluginCommandResult result;
    const int length = input.documentText.size();
    int start = qMin(input.selectionStart, input.selectionEnd);
    int end = qMax(input.selectionStart, input.selectionEnd);
    start = qBound(0, start, length);
    end = qBound(0, end, length);
    if (start > end) {
        start = end;
    }

    switch (action.type) {
    case PluginActionType::InsertText: {
        if (action.text.toUtf8().size() > PluginLimits::kMaxInsertTextBytes) {
            result.error = QStringLiteral("insertText 文本超过上限（%1 字节）")
                               .arg(PluginLimits::kMaxInsertTextBytes);
            return result;
        }
        if (!isValidText(action.text, true)) {
            result.error = QStringLiteral("insertText 文本包含非法控制字符或无效 Unicode");
            return result;
        }
        const QString inserted = TemplateStore::expandVariables(action.text, input.title);
        result.documentText = input.documentText.left(start) + inserted
            + input.documentText.mid(end);
        result.cursorPosition = start + inserted.size();
        result.selectionStart = result.cursorPosition;
        result.selectionEnd = result.cursorPosition;
        result.ok = true;
        return result;
    }
    case PluginActionType::WrapSelection: {
        if (action.prefix.size() > PluginLimits::kMaxWrapFieldChars
            || action.suffix.size() > PluginLimits::kMaxWrapFieldChars
            || action.placeholder.size() > PluginLimits::kMaxWrapFieldChars) {
            result.error = QStringLiteral("wrapSelection 的 prefix/suffix/placeholder 每个最多 %1 字符")
                               .arg(PluginLimits::kMaxWrapFieldChars);
            return result;
        }
        if (!isValidText(action.prefix, true) || !isValidText(action.suffix, true)
            || !isValidText(action.placeholder, true)) {
            result.error = QStringLiteral("wrapSelection 字段包含非法控制字符或无效 Unicode");
            return result;
        }
        if (start == end) {
            const QString inserted = action.prefix + action.placeholder + action.suffix;
            result.documentText = input.documentText.left(start) + inserted
                + input.documentText.mid(end);
            result.selectionStart = start + action.prefix.size();
            result.selectionEnd = result.selectionStart + action.placeholder.size();
            result.cursorPosition = result.selectionEnd;
            result.ok = true;
            return result;
        }
        const QString selected = input.documentText.mid(start, end - start);
        const QString inserted = action.prefix + selected + action.suffix;
        result.documentText = input.documentText.left(start) + inserted
            + input.documentText.mid(end);
        result.selectionStart = start + action.prefix.size();
        result.selectionEnd = result.selectionStart + selected.size();
        result.cursorPosition = result.selectionEnd;
        result.ok = true;
        return result;
    }
    }
    result.error = QStringLiteral("未知的命令动作类型");
    return result;
}

PluginCommandResult applyPluginCommand(const PluginCommand& command,
                                       const PluginCommandInput& input)
{
    return applyPluginCommand(command.action, input);
}

} // namespace qingmo
