// QingMo - 离线模板分享集市核心实现
#include "extensions/templatemarket.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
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

/** 应用配置目录（AppConfigLocation），为空时回退到 ~/.config/QingMo。 */
QString appConfigDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.config/QingMo");
    }
    return dir;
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

/** 检测未配对的 UTF-16 代理项。 */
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

/** 文本是否合法（控制字符/代理项检查）。 */
bool isValidText(const QString& text, bool allowWhitespaceControls)
{
    return !hasInvalidSurrogates(text) && !hasForbiddenControls(text, allowWhitespaceControls);
}

/** 受限读取文件（最多读取 maxBytes 字节）。 */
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

/** 判断 child 是否严格位于 root 目录内部（规范路径）。 */
bool pathInsideDirectory(const QString& childPath, const QString& rootPath)
{
    if (childPath.isEmpty() || rootPath.isEmpty()) {
        return false;
    }
    const QString root = QDir::cleanPath(rootPath);
    const QString child = QDir::cleanPath(childPath);
    if (root == child) {
        return false;
    }
    if (root == QStringLiteral("/")) {
        return child.startsWith(QLatin1Char('/')) && child.size() > 1;
    }
#ifdef Q_OS_WIN
    return child.startsWith(root + QLatin1Char('/'), Qt::CaseInsensitive);
#else
    return child.startsWith(root + QLatin1Char('/'), Qt::CaseSensitive);
#endif
}

/** 规范化分类名称（空分类归入“模板”）。 */
QString normalizedCategory(const QString& category)
{
    const QString trimmed = category.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("模板") : trimmed;
}

/** 模板唯一键：分类 + 分隔符 + 名称。 */
QString templateKey(const QString& category, const QString& name)
{
    return normalizedCategory(category) + QChar(0x1f) + name.trimmed();
}

/** 构造只含单条模板的标准分享包 JSON。 */
QByteArray buildSingleShareJson(const TemplateShareItem& item)
{
    QJsonArray variables;
    for (const QString& variable : item.variables) {
        variables.append(variable);
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("name"), item.name);
    obj.insert(QStringLiteral("description"), item.description);
    obj.insert(QStringLiteral("category"), item.category);
    obj.insert(QStringLiteral("content"), item.content);
    obj.insert(QStringLiteral("variables"), variables);
    QJsonArray templates;
    templates.append(obj);
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-template"));
    root.insert(QStringLiteral("version"), TemplateStore::kShareFormatVersion);
    root.insert(QStringLiteral("templates"), templates);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

/** 在存储中查找同分类同名模板。 */
bool findLocalTemplate(const QVector<SnippetTemplate>& all, const QString& category,
                       const QString& name, SnippetTemplate* out)
{
    const QString key = templateKey(category, name);
    for (const SnippetTemplate& item : all) {
        if (templateKey(item.category, item.name) == key) {
            if (out) {
                *out = item;
            }
            return true;
        }
    }
    return false;
}

/** 在导入后快照中查找新增模板。 */
bool findAddedTemplate(const QVector<SnippetTemplate>& before,
                       const QVector<SnippetTemplate>& after, SnippetTemplate* out)
{
    QSet<QString> beforeKeys;
    for (const SnippetTemplate& item : before) {
        beforeKeys.insert(templateKey(item.category, item.name));
    }
    for (const SnippetTemplate& item : after) {
        if (!beforeKeys.contains(templateKey(item.category, item.name))) {
            if (out) {
                *out = item;
            }
            return true;
        }
    }
    return false;
}

/** 按分类+名称写入或更新登记模板引用。 */
void upsertTemplateRef(QVector<MarketTemplateRef>* refs, const MarketTemplateRef& ref)
{
    for (int i = 0; i < refs->size(); ++i) {
        if (refs->at(i).category == ref.category && refs->at(i).name == ref.name) {
            (*refs)[i] = ref;
            return;
        }
    }
    refs->append(ref);
}

/** 按 UTF-8 字节上限截断文本（不破坏多字节字符与代理对）。 */
QString truncateToUtf8Bytes(const QString& text, int maxBytes)
{
    if (text.toUtf8().size() <= maxBytes) {
        return text;
    }
    QString result;
    int used = 0;
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        QString piece;
        bool pair = false;
        if (ch.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
            piece = text.mid(i, 2);
            pair = true;
        } else {
            piece = QString(ch);
        }
        const int bytes = piece.toUtf8().size();
        if (used + bytes > maxBytes) {
            break;
        }
        result.append(piece);
        used += bytes;
        if (pair) {
            ++i;
        }
    }
    return result;
}

/** 读取 JSON 整数（拒绝小数/字符串/非有限值/越界）。 */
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

/** 读取必需字符串字段（校验类型/控制字符/代理项）。 */
bool requiredStringField(const QJsonObject& obj, const QString& key, const QString& context,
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

/** 读取可选字符串字段。 */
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
    if (!requiredStringField(obj, key, context, allowWhitespaceControls, &text, error)) {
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

/** 校验 ISO-8601 时间字符串。 */
bool isIsoTimestamp(const QString& text)
{
    if (text.trimmed().isEmpty()) {
        return false;
    }
    QDateTime dt = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(text, Qt::ISODate);
    }
    return dt.isValid();
}

/** 计算条目相对安装登记是否有更新。 */
bool computeUpdateAvailable(const MarketItem& item, const MarketInstalledRecord& record,
                            bool* contentChanged)
{
    if (contentChanged) {
        *contentChanged = false;
    }
    if (!item.fromIndex || !record.fromIndex || item.id != record.packageId) {
        return false;
    }
    if (item.version.isEmpty() || record.version.isEmpty()) {
        return false;
    }
    QString cmpError;
    const int cmp = compareSemVer(item.version, record.version, &cmpError);
    if (!cmpError.isEmpty()) {
        return false;
    }
    if (cmp > 0) {
        return true;
    }
    if (cmp == 0 && !item.sha256.isEmpty() && !record.sha256.isEmpty()
        && item.sha256.compare(record.sha256, Qt::CaseInsensitive) != 0) {
        if (contentChanged) {
            *contentChanged = true;
        }
        return true;
    }
    return false;
}

/** 读取 state JSON 对象（有界）。 */
bool readStateJson(const QString& path, QJsonObject* out)
{
    if (path.trimmed().isEmpty()) {
        return false;
    }
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const qint64 maxBytes = 4 * 1024 * 1024;
    const QByteArray bytes = file.read(maxBytes + 1);
    if (bytes.size() > maxBytes) {
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    *out = doc.object();
    return true;
}

/** 使用 QSaveFile 原子写入文件（自动创建父目录）。 */
bool writeAtomicFile(const QString& path, const QByteArray& data, QString* error)
{
    const QString parent = QFileInfo(path).absolutePath();
    if (parent.isEmpty() || !QDir().mkpath(parent)) {
        setError(error, QStringLiteral("无法创建目录：%1").arg(parent));
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setError(error, QStringLiteral("无法写入文件：%1（%2）").arg(path, file.errorString()));
        return false;
    }
    if (file.write(data) != data.size()) {
        const QString detail = file.errorString();
        file.cancelWriting();
        setError(error, QStringLiteral("写入文件失败：%1（%2）").arg(path, detail));
        return false;
    }
    if (!file.commit()) {
        setError(error, QStringLiteral("提交文件失败：%1（%2）").arg(path, file.errorString()));
        return false;
    }
    clearError(error);
    return true;
}

/** 有效端口（缺省按协议补 443/80）。 */
int effectiveUrlPort(const QUrl& url)
{
    if (url.port() != -1) {
        return url.port();
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QStringLiteral("https")) {
        return 443;
    }
    if (scheme == QStringLiteral("http")) {
        return 80;
    }
    return -1;
}

/** 是否本机回环主机名。 */
bool isLocalhostHost(const QString& host)
{
    const QString lower = host.toLower();
    return lower == QStringLiteral("localhost") || lower == QStringLiteral("127.0.0.1")
        || lower == QStringLiteral("::1") || lower == QStringLiteral("[::1]");
}

/** 两个 URL 是否同源（协议 + 主机 + 有效端口）。 */
bool isSameOriginUrl(const QUrl& left, const QUrl& right)
{
    if (!left.isValid() || !right.isValid()) {
        return false;
    }
    if (left.scheme().compare(right.scheme(), Qt::CaseInsensitive) != 0) {
        return false;
    }
    if (left.host().compare(right.host(), Qt::CaseInsensitive) != 0) {
        return false;
    }
    return effectiveUrlPort(left) == effectiveUrlPort(right);
}

/** 规范化远程 URL 作为来源/缓存键（去掉 fragment 并小写协议/主机）。 */
QString normalizedRemoteUrl(const QUrl& url)
{
    QUrl normalized = url;
    normalized.setScheme(normalized.scheme().toLower());
    normalized.setHost(normalized.host().toLower());
    normalized.setFragment(QString());
    return normalized.toString();
}

/** URL 路径所在目录前缀（以 / 结尾，已 cleanPath）。 */
QString urlDirectoryPrefix(const QString& path)
{
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    QString dir = slash >= 0 ? path.left(slash + 1) : QStringLiteral("/");
    if (dir.isEmpty()) {
        dir = QStringLiteral("/");
    }
    dir = QDir::cleanPath(dir);
    if (!dir.endsWith(QLatin1Char('/'))) {
        dir += QLatin1Char('/');
    }
    return dir;
}

/** 判断是否为 HTTP 重定向状态码。 */
bool isRedirectStatus(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

/** 将网络错误映射为中文提示（不透传敏感信息）。 */
QString networkErrorText(QNetworkReply::NetworkError error, const QString& detail)
{
    switch (error) {
    case QNetworkReply::SslHandshakeFailedError:
        return detail.isEmpty() ? QStringLiteral("TLS 安全连接失败（请检查系统证书与网络）")
                                : QStringLiteral("TLS 安全连接失败：%1").arg(detail);
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("无法解析主机：%1").arg(detail);
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral("连接被拒绝：%1").arg(detail);
    case QNetworkReply::TimeoutError:
        return QStringLiteral("网络请求超时：%1").arg(detail);
    case QNetworkReply::OperationCanceledError:
        return QStringLiteral("网络请求已取消：%1").arg(detail);
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("服务器提前关闭连接：%1").arg(detail);
    default:
        return detail.isEmpty() ? QStringLiteral("网络请求失败")
                                : QStringLiteral("网络请求失败：%1").arg(detail);
    }
}

/** HTTP 状态码中文错误。 */
QString httpStatusErrorText(int status)
{
    switch (status) {
    case 401:
        return QStringLiteral("服务器要求身份验证（HTTP 401）");
    case 403:
        return QStringLiteral("服务器拒绝访问（HTTP 403）");
    case 404:
        return QStringLiteral("服务器未找到资源（HTTP 404）");
    case 429:
        return QStringLiteral("请求过于频繁（HTTP 429）");
    default:
        return QStringLiteral("服务器返回错误：HTTP %1").arg(status);
    }
}

/** 单次 HTTP(S) GET 结果（不自动跟随重定向）。 */
struct HttpGetResult {
    /** 请求是否成功（HTTP 200 且无传输错误）。 */
    bool ok = false;
    /** 响应体（最多 maxBytes）。 */
    QByteArray body;
    /** HTTP 状态码。 */
    int status = 0;
    /** 重定向 Location 头。 */
    QString location;
    /** ETag 响应头。 */
    QString etag;
    /** Last-Modified 响应头。 */
    QString lastModified;
    /** 错误信息（中文）。 */
    QString error;
    /** 是否属于传输层失败（超时/超限/网络错误/TLS 错误）。 */
    bool transportFailed = false;
};

/** 发起单次 GET，严格限制响应体大小与总耗时，不跟随重定向、不发送凭据。 */
HttpGetResult httpGetOnce(const QUrl& url, qint64 maxBytes, int timeoutMs)
{
    HttpGetResult result;
    QNetworkAccessManager manager;
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("QingMo/") + currentQingmoVersion());
    request.setRawHeader("Accept", "application/json, */*");

    QNetworkReply* reply = manager.get(request);
    if (!reply) {
        result.error = QStringLiteral("无法创建网络请求");
        result.transportFailed = true;
        return result;
    }

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    bool finished = false;
    bool timedOut = false;
    bool tooLarge = false;
    QByteArray body;

    auto quitLoop = [&loop, &finished]() {
        finished = true;
        if (loop.isRunning()) {
            loop.quit();
        }
    };
    QObject::connect(reply, &QNetworkReply::finished, &loop, [&]() { quitLoop(); });
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        if (!reply->isFinished()) {
            reply->abort();
        }
        quitLoop();
    });
    QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [&]() {
        if (tooLarge) {
            return;
        }
        const QVariant lengthHeader = reply->header(QNetworkRequest::ContentLengthHeader);
        if (lengthHeader.isValid() && lengthHeader.toLongLong() > maxBytes) {
            tooLarge = true;
            reply->abort();
            quitLoop();
        }
    });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
        if (tooLarge) {
            return;
        }
        body.append(reply->readAll());
        if (body.size() > maxBytes) {
            tooLarge = true;
            reply->abort();
            quitLoop();
        }
    });
    QObject::connect(reply, &QNetworkReply::downloadProgress, &loop,
                     [&](qint64 received, qint64 total) {
                         if (tooLarge) {
                             return;
                         }
                         if (total > maxBytes || received > maxBytes) {
                             tooLarge = true;
                             reply->abort();
                             quitLoop();
                         }
                     });

    timer.start(qMax(1, timeoutMs));
    if (!finished && !reply->isFinished()) {
        loop.exec();
    }
    timer.stop();
    if (!tooLarge && !timedOut) {
        body.append(reply->readAll());
        if (body.size() > maxBytes) {
            tooLarge = true;
        }
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError netError = reply->error();
    const QString netErrorString = reply->errorString();
    result.status = status;
    if (reply->hasRawHeader("Location")) {
        result.location = QString::fromLatin1(reply->rawHeader("Location"));
    }
    if (reply->hasRawHeader("ETag")) {
        result.etag = QString::fromLatin1(reply->rawHeader("ETag"));
    }
    if (reply->hasRawHeader("Last-Modified")) {
        result.lastModified = QString::fromLatin1(reply->rawHeader("Last-Modified"));
    }

    if (tooLarge) {
        result.error = QStringLiteral("响应超过大小上限（%1 字节）").arg(maxBytes);
        result.transportFailed = true;
    } else if (timedOut) {
        result.error = QStringLiteral("请求超时（%1 毫秒）").arg(timeoutMs);
        result.transportFailed = true;
    } else if (status >= 400) {
        // 由调用方按 HTTP 状态码给出中文提示；不视为传输层失败
        result.transportFailed = false;
    } else if (netError != QNetworkReply::NoError) {
        result.error = networkErrorText(netError, netErrorString);
        result.transportFailed = true;
    } else if (status != 200) {
        result.error = status == 0 ? QStringLiteral("服务器未返回有效的 HTTP 响应")
                                   : QStringLiteral("服务器返回错误：HTTP %1").arg(status);
        result.transportFailed = true;
    } else {
        result.ok = true;
        result.body = body;
    }
    reply->deleteLater();
    return result;
}

/** 读取离线样式/缓存 JSON 时用的字段校验（严格类型）。 */
bool parseCachedMetaInteger(const QJsonValue& value, qint64* out)
{
    return jsonIntegerValue(value, out);
}

/** 将 UTC ISO 时间格式化为本地 yyyy-MM-dd HH:mm（用于中文提示）。 */
QString formatFetchedForMessage(const QString& fetchedAt)
{
    QDateTime dt = QDateTime::fromString(fetchedAt, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(fetchedAt, Qt::ISODate);
    }
    if (dt.isValid()) {
        return dt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    }
    return fetchedAt;
}

} // namespace

TemplateMarket::TemplateMarket(TemplateStore* templateStore, const QString& stateFilePath,
                               QObject* parent)
    : QObject(parent)
    , m_stateFile(stateFilePath.isEmpty() ? defaultStateFilePath() : stateFilePath)
    , m_cacheDir(defaultCacheDirectory())
{
    if (templateStore) {
        m_store = templateStore;
    } else {
        m_ownedStore.reset(new TemplateStore(defaultTemplateStorePath()));
        m_ownedStore->load();
        m_store = m_ownedStore.get();
    }
    loadState();
}

TemplateMarket::~TemplateMarket() = default;

QString TemplateMarket::defaultStateFilePath()
{
    return QDir(appConfigDir()).absoluteFilePath(QStringLiteral("market-state.json"));
}

QString TemplateMarket::defaultCacheDirectory()
{
    return QDir(appConfigDir()).absoluteFilePath(QStringLiteral("market-cache"));
}

QString TemplateMarket::cacheDirectory() const
{
    return m_cacheDir;
}

void TemplateMarket::setCacheDirectory(const QString& dirPath)
{
    if (!dirPath.trimmed().isEmpty()) {
        m_cacheDir = QDir(dirPath).absolutePath();
    }
}

bool TemplateMarket::allowInsecureLocalhostForTesting() const
{
    return m_allowInsecureLocalhost;
}

void TemplateMarket::setAllowInsecureLocalhostForTesting(bool allow)
{
    m_allowInsecureLocalhost = allow;
}

int TemplateMarket::remoteTimeoutMs() const
{
    return m_remoteTimeoutMs;
}

void TemplateMarket::setRemoteTimeoutMs(int timeoutMs)
{
    if (timeoutMs > 0) {
        m_remoteTimeoutMs = timeoutMs;
    }
}

bool TemplateMarket::validateRemoteUrl(const QUrl& url, bool allowInsecureLocalhost, QString* error)
{
    if (!url.isValid() || url.isEmpty()) {
        setError(error, QStringLiteral("无效的 URL"));
        return false;
    }
    if (!url.userInfo().isEmpty()) {
        setError(error, QStringLiteral("URL 不允许包含用户名或密码"));
        return false;
    }
    if (url.host().isEmpty()) {
        setError(error, QStringLiteral("URL 缺少主机名"));
        return false;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QStringLiteral("https")) {
        if (!QSslSocket::supportsSsl()) {
            setError(error, QStringLiteral(
                "当前环境不支持 TLS/HTTPS（Qt SSL 后端不可用），请改用本地文件夹或离线索引"));
            return false;
        }
        clearError(error);
        return true;
    }
    if (scheme == QStringLiteral("http")) {
        if (!allowInsecureLocalhost) {
            setError(error, QStringLiteral("出于安全考虑，在线集市仅允许 HTTPS 来源"));
            return false;
        }
        if (!isLocalhostHost(url.host())) {
            setError(error, QStringLiteral("测试模式仅允许 HTTPS 或本机 http://127.0.0.1 / "
                                           "http://localhost，拒绝主机：%1")
                                .arg(url.host()));
            return false;
        }
        clearError(error);
        return true;
    }
    setError(error, QStringLiteral("不支持的 URL 协议：%1（仅允许 HTTPS）")
                        .arg(scheme.isEmpty() ? QStringLiteral("(无)") : scheme));
    return false;
}

bool TemplateMarket::isRemoteOfflineCache() const
{
    return m_remoteOfflineCache;
}

QString TemplateMarket::remoteFetchedAt() const
{
    return m_remoteFetchedAt;
}

QString TemplateMarket::defaultTemplateStorePath()
{
    return QDir(appConfigDir()).absoluteFilePath(QStringLiteral("templates.json"));
}

QString TemplateMarket::stateFilePath() const
{
    return m_stateFile;
}

TemplateStore* TemplateMarket::templateStore() const
{
    return m_store;
}

bool TemplateMarket::loadState()
{
    m_records.clear();
    QJsonObject root;
    if (!readStateJson(m_stateFile, &root)) {
        return false;
    }
    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble() || versionValue.toDouble() != 1.0) {
        return false;
    }
    const QJsonValue packagesValue = root.value(QStringLiteral("packages"));
    if (!packagesValue.isObject()) {
        return true;
    }
    const QJsonObject packages = packagesValue.toObject();
    for (auto it = packages.constBegin(); it != packages.constEnd(); ++it) {
        if (!it.value().isObject()) {
            continue;
        }
        const QJsonObject obj = it.value().toObject();
        MarketInstalledRecord record;
        record.packageId = obj.value(QStringLiteral("packageId")).toString().trimmed();
        if (record.packageId.isEmpty()) {
            record.packageId = it.key();
        }
        record.title = obj.value(QStringLiteral("title")).toString();
        record.version = obj.value(QStringLiteral("version")).toString();
        record.sha256 = obj.value(QStringLiteral("sha256")).toString();
        record.source = obj.value(QStringLiteral("source")).toString();
        record.installedAt = obj.value(QStringLiteral("installedAt")).toString();
        record.fromIndex = obj.value(QStringLiteral("fromIndex")).toBool(false);
        const QJsonValue templatesValue = obj.value(QStringLiteral("templates"));
        if (templatesValue.isArray()) {
            for (const QJsonValue& tValue : templatesValue.toArray()) {
                if (!tValue.isObject()) {
                    continue;
                }
                const QJsonObject tObj = tValue.toObject();
                MarketTemplateRef ref;
                ref.category = tObj.value(QStringLiteral("category")).toString().trimmed();
                ref.name = tObj.value(QStringLiteral("name")).toString().trimmed();
                if (ref.category.isEmpty() || ref.name.isEmpty()) {
                    continue;
                }
                ref.contentSha256 = tObj.value(QStringLiteral("contentSha256")).toString();
                record.templates.append(ref);
            }
        }
        m_records.insert(record.packageId, record);
    }
    return true;
}

bool TemplateMarket::saveState(QString* error) const
{
    if (m_stateFile.trimmed().isEmpty()) {
        setError(error, QStringLiteral("集市状态文件路径为空"));
        return false;
    }
    const QString parentDir = QFileInfo(m_stateFile).absolutePath();
    if (parentDir.isEmpty() || !QDir().mkpath(parentDir)) {
        setError(error, QStringLiteral("无法创建集市状态目录：%1").arg(parentDir));
        return false;
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    QJsonObject packagesObj;
    QStringList ids = m_records.keys();
    std::sort(ids.begin(), ids.end());
    for (const QString& id : ids) {
        const MarketInstalledRecord record = m_records.value(id);
        QJsonObject obj;
        obj.insert(QStringLiteral("packageId"), record.packageId);
        obj.insert(QStringLiteral("title"), record.title);
        obj.insert(QStringLiteral("version"), record.version);
        obj.insert(QStringLiteral("sha256"), record.sha256);
        obj.insert(QStringLiteral("source"), record.source);
        obj.insert(QStringLiteral("installedAt"), record.installedAt);
        obj.insert(QStringLiteral("fromIndex"), record.fromIndex);
        QJsonArray templatesArray;
        for (const MarketTemplateRef& ref : record.templates) {
            QJsonObject tObj;
            tObj.insert(QStringLiteral("category"), ref.category);
            tObj.insert(QStringLiteral("name"), ref.name);
            tObj.insert(QStringLiteral("contentSha256"), ref.contentSha256);
            templatesArray.append(tObj);
        }
        obj.insert(QStringLiteral("templates"), templatesArray);
        packagesObj.insert(id, obj);
    }
    root.insert(QStringLiteral("packages"), packagesObj);

    QSaveFile file(m_stateFile);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setError(error, QStringLiteral("无法写入集市状态文件：%1").arg(file.errorString()));
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        const QString fileError = file.errorString();
        file.cancelWriting();
        setError(error, QStringLiteral("写入集市状态文件失败：%1").arg(fileError));
        return false;
    }
    if (!file.commit()) {
        setError(error, QStringLiteral("提交集市状态文件失败：%1").arg(file.errorString()));
        return false;
    }
    clearError(error);
    return true;
}

void TemplateMarket::annotateItems()
{
    for (MarketItem& item : m_items) {
        item.installed = false;
        item.updateAvailable = false;
        item.contentChanged = false;
        const auto it = m_records.constFind(item.id);
        if (it == m_records.constEnd()) {
            continue;
        }
        item.installed = true;
        bool contentChanged = false;
        if (computeUpdateAvailable(item, it.value(), &contentChanged)) {
            item.updateAvailable = true;
            item.contentChanged = contentChanged;
        }
    }
}

bool TemplateMarket::loadLocalDirectory(const QString& dirPath, QString* error)
{
    loadState();
    if (dirPath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("本地目录路径为空"));
        return false;
    }
    const QFileInfo dirInfo(dirPath);
    if (!dirInfo.exists()) {
        setError(error, QStringLiteral("本地目录不存在：%1").arg(dirPath));
        return false;
    }
    if (!dirInfo.isDir()) {
        setError(error, QStringLiteral("路径不是目录：%1").arg(dirPath));
        return false;
    }
    const QString canonicalDir = dirInfo.canonicalFilePath();
    const QString absDir = canonicalDir.isEmpty() ? dirInfo.absoluteFilePath() : canonicalDir;
    QDir dir(absDir);
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);

    QVector<MarketItem> items;
    QStringList warnings;
    int matchedFiles = 0;
    int skipped = 0;
    for (const QFileInfo& entry : entries) {
        if (!entry.fileName().endsWith(QStringLiteral(".qingmo-template"), Qt::CaseInsensitive)) {
            continue;
        }
        ++matchedFiles;
        if (matchedFiles > MarketLimits::kMaxLocalScanFiles) {
            setError(error, QStringLiteral("本地目录模板文件数量超过上限（%1）")
                                .arg(MarketLimits::kMaxLocalScanFiles));
            return false;
        }
        if (entry.isSymLink() || !entry.isFile()) {
            ++skipped;
            continue;
        }
        QByteArray bytes;
        QString readError;
        if (!readBoundedFile(entry.absoluteFilePath(), TemplateStore::kMaxSharePackageBytes, &bytes,
                             &readError)) {
            ++skipped;
            continue;
        }
        if (!isValidUtf8(bytes)) {
            ++skipped;
            continue;
        }
        TemplateSharePackage sharePackage;
        QString parseError;
        if (!TemplateStore::parseSharePackage(bytes, &sharePackage, &parseError)) {
            ++skipped;
            continue;
        }
        MarketItem item;
        item.fromIndex = false;
        item.sha256 = sha256Hex(bytes);
        item.id = item.sha256;
        item.size = bytes.size();
        item.path = entry.fileName();
        item.filePath = entry.absoluteFilePath();
        item.fileExists = true;
        item.verified = true;
        const QString baseName = entry.completeBaseName();
        item.title = baseName.isEmpty() ? entry.fileName() : baseName;
        item.author = QStringLiteral("未声明");
        item.license = QStringLiteral("未声明");
        item.version = QStringLiteral("—");
        item.category = sharePackage.templates.isEmpty()
            ? QStringLiteral("模板")
            : normalizedCategory(sharePackage.templates.first().category);
        item.summary = sharePackage.templates.isEmpty()
            ? QString()
            : sharePackage.templates.first().description.trimmed();
        item.preview = sharePackage.templates.isEmpty()
            ? QString()
            : truncateToUtf8Bytes(sharePackage.templates.first().content,
                                  MarketLimits::kMaxPreviewBytes);
        item.templateCount = sharePackage.templates.size();
        for (const TemplateShareItem& share : sharePackage.templates) {
            item.templateNames.append(share.name);
        }
        item.licenseWarning = QStringLiteral("未声明许可证，请确认模板来源与授权");
        items.append(item);
    }
    if (skipped > 0) {
        warnings.append(QStringLiteral("已跳过 %1 个无效包").arg(skipped));
    }

    m_sourceKind = MarketSourceKind::LocalDirectory;
    m_sourcePath = absDir;
    m_sourceName = QFileInfo(absDir).fileName().isEmpty() ? absDir
                                                          : QFileInfo(absDir).fileName();
    m_sourceWarnings = warnings;
    m_remoteOfflineCache = false;
    m_remoteFetchedAt.clear();
    m_items = items;
    annotateItems();
    emit itemsChanged();
    clearError(error);
    return true;
}

bool TemplateMarket::parseIndexFile(const QString& indexPath, QString* error,
                                    MarketSourceKind* kind, QString* outSourcePath,
                                    QString* outSourceName,
                                    QVector<MarketItem>* outItems) const
{
    if (indexPath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("索引文件路径为空"));
        return false;
    }
    const QFileInfo fileInfo(indexPath);
    if (fileInfo.isSymLink()) {
        setError(error, QStringLiteral("索引文件不能是符号链接：%1").arg(indexPath));
        return false;
    }
    if (!fileInfo.exists()) {
        setError(error, QStringLiteral("索引文件不存在：%1").arg(indexPath));
        return false;
    }
    if (!fileInfo.isFile()) {
        setError(error, QStringLiteral("索引路径不是普通文件：%1").arg(indexPath));
        return false;
    }

    QByteArray bytes;
    if (!readBoundedFile(fileInfo.absoluteFilePath(), MarketLimits::kMaxIndexBytes, &bytes,
                         error)) {
        return false;
    }
    if (!isValidUtf8(bytes)) {
        setError(error, QStringLiteral("集市索引不是有效的 UTF-8 文本或包含 NUL 字节"));
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        setError(error, QStringLiteral("集市索引不是有效的 JSON：%1（偏移 %2）")
                            .arg(parseError.errorString())
                            .arg(parseError.offset));
        return false;
    }
    if (!doc.isObject()) {
        setError(error, QStringLiteral("集市索引根节点必须是 JSON 对象"));
        return false;
    }
    const QJsonObject root = doc.object();

    QString format;
    if (!requiredStringField(root, QStringLiteral("format"), QStringLiteral("集市索引 "), false,
                             &format, error)) {
        return false;
    }
    if (format != QStringLiteral("qingmo-market")) {
        setError(error, QStringLiteral("集市索引 format 字段必须为 qingmo-market"));
        return false;
    }
    if (!root.contains(QStringLiteral("version"))) {
        setError(error, QStringLiteral("集市索引缺少必需字段 version"));
        return false;
    }
    qint64 versionValue = 0;
    if (!jsonIntegerValue(root.value(QStringLiteral("version")), &versionValue)
        || versionValue != 1) {
        setError(error, QStringLiteral("不支持的集市索引版本（当前仅支持 1）"));
        return false;
    }

    QString marketName;
    bool hasName = false;
    if (!optionalStringField(root, QStringLiteral("name"), QStringLiteral("集市索引 "), false,
                             &marketName, &hasName, error)) {
        return false;
    }
    if (hasName) {
        marketName = marketName.trimmed();
        if (marketName.size() > MarketLimits::kMaxMarketNameChars) {
            setError(error, QStringLiteral("集市索引 name 过长（最多 %1 字符）")
                                .arg(MarketLimits::kMaxMarketNameChars));
            return false;
        }
    }

    QString updatedAt;
    bool hasUpdatedAt = false;
    if (!optionalStringField(root, QStringLiteral("updatedAt"), QStringLiteral("集市索引 "),
                             false, &updatedAt, &hasUpdatedAt, error)) {
        return false;
    }
    if (hasUpdatedAt && !isIsoTimestamp(updatedAt.trimmed())) {
        setError(error, QStringLiteral("集市索引 updatedAt 不是有效的 ISO-8601 时间"));
        return false;
    }

    if (!root.contains(QStringLiteral("items"))) {
        setError(error, QStringLiteral("集市索引缺少必需字段 items"));
        return false;
    }
    const QJsonValue itemsValue = root.value(QStringLiteral("items"));
    if (!itemsValue.isArray()) {
        setError(error, QStringLiteral("集市索引 items 字段必须是数组"));
        return false;
    }
    const QJsonArray itemsArray = itemsValue.toArray();
    if (itemsArray.size() > MarketLimits::kMaxIndexItems) {
        setError(error, QStringLiteral("集市索引条目数量超过上限（%1）")
                            .arg(MarketLimits::kMaxIndexItems));
        return false;
    }

    const QString absIndexDir = QDir::cleanPath(fileInfo.absolutePath());
    const QString canonicalIndexDir = QFileInfo(absIndexDir).canonicalFilePath();
    QVector<MarketItem> items;
    QSet<QString> seenIds;

    for (int i = 0; i < itemsArray.size(); ++i) {
        const QString baseContext = QStringLiteral("第 %1 个条目").arg(i + 1);
        if (!itemsArray.at(i).isObject()) {
            setError(error, QStringLiteral("%1必须是 JSON 对象").arg(baseContext));
            return false;
        }
        const QJsonObject obj = itemsArray.at(i).toObject();
        MarketItem item;
        item.fromIndex = true;

        if (!requiredStringField(obj, QStringLiteral("id"), baseContext, false, &item.id,
                                 error)) {
            return false;
        }
        if (!isValidPluginId(item.id)) {
            setError(error, QStringLiteral("%1的 id 无效：%2").arg(baseContext, item.id));
            return false;
        }
        if (seenIds.contains(item.id)) {
            setError(error, QStringLiteral("集市索引中存在重复条目 ID：%1").arg(item.id));
            return false;
        }
        seenIds.insert(item.id);
        const QString context = QStringLiteral("条目 %1 的").arg(item.id);

        if (!requiredStringField(obj, QStringLiteral("title"), context, false, &item.title,
                                 error)) {
            return false;
        }
        item.title = item.title.trimmed();
        if (item.title.isEmpty() || item.title.size() > MarketLimits::kMaxTitleChars) {
            setError(error, QStringLiteral("条目 %1 的 title 长度必须为 1~%2 字符")
                                .arg(item.id)
                                .arg(MarketLimits::kMaxTitleChars));
            return false;
        }

        if (!requiredStringField(obj, QStringLiteral("version"), context, false, &item.version,
                                 error)) {
            return false;
        }
        item.version = item.version.trimmed();
        {
            QString versionError;
            if (!parseSemVer(item.version, &versionError)) {
                setError(error, QStringLiteral("条目 %1 的 version 无效：%2")
                                    .arg(item.id, versionError));
                return false;
            }
        }

        if (!requiredStringField(obj, QStringLiteral("author"), context, false, &item.author,
                                 error)) {
            return false;
        }
        item.author = item.author.trimmed();
        if (item.author.isEmpty() || item.author.size() > MarketLimits::kMaxAuthorChars) {
            setError(error, QStringLiteral("条目 %1 的 author 长度必须为 1~%2 字符")
                                .arg(item.id)
                                .arg(MarketLimits::kMaxAuthorChars));
            return false;
        }

        if (!requiredStringField(obj, QStringLiteral("license"), context, false, &item.license,
                                 error)) {
            return false;
        }
        item.license = item.license.trimmed();
        if (item.license.isEmpty() || item.license.size() > MarketLimits::kMaxLicenseChars
            || !isValidLicenseId(item.license)) {
            setError(error, QStringLiteral("条目 %1 的 license 无效：%2")
                                .arg(item.id, item.license));
            return false;
        }
        if (isCopyleftLicense(item.license)) {
            setError(error, QStringLiteral("集市索引不允许 GPL/AGPL/LGPL 许可：条目 %1（%2）")
                                .arg(item.id, item.license));
            return false;
        }
        item.licenseWarning = licenseWarningFor(item.license);

        if (!requiredStringField(obj, QStringLiteral("category"), context, false, &item.category,
                                 error)) {
            return false;
        }
        item.category = item.category.trimmed();
        if (item.category.isEmpty()
            || item.category.size() > MarketLimits::kMaxCategoryChars) {
            setError(error, QStringLiteral("条目 %1 的 category 长度必须为 1~%2 字符")
                                .arg(item.id)
                                .arg(MarketLimits::kMaxCategoryChars));
            return false;
        }

        if (obj.contains(QStringLiteral("tags"))) {
            const QJsonValue tagsValue = obj.value(QStringLiteral("tags"));
            if (!tagsValue.isArray()) {
                setError(error, QStringLiteral("%1字段 tags 必须是字符串数组").arg(context));
                return false;
            }
            const QJsonArray tagsArray = tagsValue.toArray();
            if (tagsArray.size() > MarketLimits::kMaxTags) {
                setError(error, QStringLiteral("条目 %1 的 tags 数量超过上限（%2）")
                                    .arg(item.id)
                                    .arg(MarketLimits::kMaxTags));
                return false;
            }
            QSet<QString> seenTags;
            for (const QJsonValue& tagValue : tagsArray) {
                if (!tagValue.isString()) {
                    setError(error, QStringLiteral("条目 %1 的 tags 只能包含字符串").arg(item.id));
                    return false;
                }
                const QString tag = tagValue.toString();
                if (!isValidText(tag, false)) {
                    setError(error, QStringLiteral("条目 %1 的 tag 包含非法控制字符").arg(item.id));
                    return false;
                }
                const QString trimmed = tag.trimmed();
                if (trimmed.isEmpty() || trimmed.size() > MarketLimits::kMaxTagChars) {
                    setError(error, QStringLiteral("条目 %1 的 tag 长度必须为 1~%2 字符")
                                        .arg(item.id)
                                        .arg(MarketLimits::kMaxTagChars));
                    return false;
                }
                if (!seenTags.contains(trimmed)) {
                    seenTags.insert(trimmed);
                    item.tags.append(trimmed);
                }
            }
        }

        if (obj.contains(QStringLiteral("summary"))) {
            QString summary;
            bool hasSummary = false;
            if (!optionalStringField(obj, QStringLiteral("summary"), context, false, &summary,
                                     &hasSummary, error)) {
                return false;
            }
            summary = summary.trimmed();
            if (summary.size() > MarketLimits::kMaxSummaryChars) {
                setError(error, QStringLiteral("条目 %1 的 summary 过长（最多 %2 字符）")
                                    .arg(item.id)
                                    .arg(MarketLimits::kMaxSummaryChars));
                return false;
            }
            item.summary = summary;
        }

        if (obj.contains(QStringLiteral("preview"))) {
            QString preview;
            bool hasPreview = false;
            if (!optionalStringField(obj, QStringLiteral("preview"), context, true, &preview,
                                     &hasPreview, error)) {
                return false;
            }
            if (preview.toUtf8().size() > MarketLimits::kMaxPreviewBytes) {
                setError(error, QStringLiteral("条目 %1 的 preview 超过大小上限（%2 字节）")
                                    .arg(item.id)
                                    .arg(MarketLimits::kMaxPreviewBytes));
                return false;
            }
            item.preview = preview;
        }

        QString relPath;
        if (!requiredStringField(obj, QStringLiteral("path"), context, false, &relPath, error)) {
            return false;
        }
        QString pathError;
        if (!isSafeRelativePath(relPath, &pathError)) {
            setError(error, QStringLiteral("条目 %1 的 path 无效：%2")
                                .arg(item.id, pathError));
            return false;
        }
        if (!relPath.endsWith(QStringLiteral(".qingmo-template"), Qt::CaseInsensitive)) {
            setError(error, QStringLiteral("条目 %1 的 path 必须以 .qingmo-template 结尾：%2")
                                .arg(item.id, relPath));
            return false;
        }
        const QString fullPath = QDir::cleanPath(QDir(absIndexDir).absoluteFilePath(relPath));
        if (!pathInsideDirectory(fullPath, absIndexDir)) {
            setError(error, QStringLiteral("条目 %1 的 path 越出索引目录：%2")
                                .arg(item.id, relPath));
            return false;
        }
        item.path = relPath;
        item.filePath = fullPath;
        const QFileInfo packageInfo(fullPath);
        if (packageInfo.isSymLink()) {
            setError(error, QStringLiteral("条目 %1 的 path 不能是符号链接：%2")
                                .arg(item.id, relPath));
            return false;
        }
        if (packageInfo.exists()) {
            if (!packageInfo.isFile()) {
                setError(error, QStringLiteral("条目 %1 的 path 不是普通文件：%2")
                                    .arg(item.id, relPath));
                return false;
            }
            const QString canonicalFile = packageInfo.canonicalFilePath();
            if (canonicalIndexDir.isEmpty() || canonicalFile.isEmpty()
                || !pathInsideDirectory(canonicalFile, canonicalIndexDir)) {
                setError(error, QStringLiteral("条目 %1 的包路径越出索引目录：%2")
                                    .arg(item.id, relPath));
                return false;
            }
            item.fileExists = true;
        } else {
            item.fileExists = false;
            item.error = QStringLiteral("包文件缺失");
        }

        QString declaredSha256;
        if (obj.contains(QStringLiteral("sha256"))) {
            if (!requiredStringField(obj, QStringLiteral("sha256"), context, false,
                                     &declaredSha256, error)) {
                return false;
            }
            static const QRegularExpression shaRe(QStringLiteral("^[0-9a-fA-F]{64}$"));
            if (!shaRe.match(declaredSha256).hasMatch()) {
                setError(error, QStringLiteral("条目 %1 的 sha256 格式无效（需要 64 位十六进制）")
                                    .arg(item.id));
                return false;
            }
            declaredSha256 = declaredSha256.toLower();
            item.sha256 = declaredSha256;
        }

        bool hasDeclaredSize = false;
        qint64 declaredSize = -1;
        if (obj.contains(QStringLiteral("size"))) {
            qint64 sizeValue = 0;
            if (!jsonIntegerValue(obj.value(QStringLiteral("size")), &sizeValue)
                || sizeValue < 0) {
                setError(error, QStringLiteral("条目 %1 的 size 必须是非负整数").arg(item.id));
                return false;
            }
            if (sizeValue > TemplateStore::kMaxSharePackageBytes) {
                setError(error, QStringLiteral("条目 %1 的 size 超过模板包大小上限")
                                    .arg(item.id));
                return false;
            }
            hasDeclaredSize = true;
            declaredSize = sizeValue;
            item.size = sizeValue;
        }

        if (obj.contains(QStringLiteral("templateCount"))) {
            qint64 countValue = 0;
            if (!jsonIntegerValue(obj.value(QStringLiteral("templateCount")), &countValue)
                || countValue < 0) {
                setError(error, QStringLiteral("条目 %1 的 templateCount 必须是非负整数")
                                    .arg(item.id));
                return false;
            }
            item.templateCount = static_cast<int>(countValue);
        }

        if (obj.contains(QStringLiteral("installs"))) {
            qint64 installsValue = 0;
            if (!jsonIntegerValue(obj.value(QStringLiteral("installs")), &installsValue)
                || installsValue < 0) {
                setError(error, QStringLiteral("条目 %1 的 installs 必须是非负整数")
                                    .arg(item.id));
                return false;
            }
            item.installs = installsValue;
            item.hasInstalls = true;
        }

        if (obj.contains(QStringLiteral("minQingmoVersion"))) {
            QString range;
            bool hasRange = false;
            if (!optionalStringField(obj, QStringLiteral("minQingmoVersion"), context, false,
                                     &range, &hasRange, error)) {
                return false;
            }
            range = range.trimmed();
            bool satisfied = false;
            QString rangeError;
            if (range.isEmpty()
                || !versionSatisfiesRange(currentQingmoVersion(), range, &satisfied,
                                          &rangeError)) {
                setError(error, QStringLiteral("条目 %1 的 minQingmoVersion 无效：%2")
                                    .arg(item.id, rangeError.isEmpty() ? QStringLiteral("为空")
                                                                        : rangeError));
                return false;
            }
            item.minQingmoVersion = range;
            if (!satisfied) {
                item.incompatible = true;
                item.incompatibilityReason = QStringLiteral("需要 QingMo %1，当前版本 %2")
                                                 .arg(range, currentQingmoVersion());
            }
        }

        if (item.fileExists && item.error.isEmpty()) {
            QByteArray packageBytes;
            QString readError;
            if (!readBoundedFile(fullPath, TemplateStore::kMaxSharePackageBytes, &packageBytes,
                                 &readError)) {
                item.error = QStringLiteral("无法读取模板包：%1").arg(readError);
                item.verified = false;
            } else {
                item.size = packageBytes.size();
                const QString actualSha = sha256Hex(packageBytes);
                if (hasDeclaredSize && packageBytes.size() != declaredSize) {
                    item.error = QStringLiteral("包文件大小与索引声明不符（声明 %1，实际 %2）")
                                     .arg(declaredSize)
                                     .arg(packageBytes.size());
                } else if (!declaredSha256.isEmpty() && actualSha != declaredSha256) {
                    item.error = QStringLiteral("包文件 SHA-256 校验失败");
                }
                if (item.sha256.isEmpty()) {
                    item.sha256 = actualSha;
                }
                if (item.error.isEmpty()) {
                    if (!isValidUtf8(packageBytes)) {
                        item.error = QStringLiteral("模板包不是有效的 UTF-8 文本");
                    } else {
                        TemplateSharePackage sharePackage;
                        QString shareError;
                        if (!TemplateStore::parseSharePackage(packageBytes, &sharePackage,
                                                              &shareError)) {
                            item.error = QStringLiteral("模板包无效：%1").arg(shareError);
                        } else {
                            item.verified = true;
                            item.templateNames.clear();
                            for (const TemplateShareItem& share : sharePackage.templates) {
                                item.templateNames.append(share.name);
                            }
                            item.templateCount = sharePackage.templates.size();
                            if (item.preview.trimmed().isEmpty()
                                && !sharePackage.templates.isEmpty()) {
                                item.preview = truncateToUtf8Bytes(
                                    sharePackage.templates.first().content,
                                    MarketLimits::kMaxPreviewBytes);
                            }
                        }
                    }
                }
            }
        } else if (!item.fileExists) {
            if (item.error.isEmpty()) {
                item.error = QStringLiteral("包文件缺失");
            }
            item.verified = false;
        }

        items.append(item);
    }

    *kind = MarketSourceKind::IndexFile;
    *outSourcePath = fileInfo.absoluteFilePath();
    *outSourceName = marketName.isEmpty() ? fileInfo.completeBaseName() : marketName;
    *outItems = items;
    clearError(error);
    return true;
}

bool TemplateMarket::parseRemoteIndexBytes(const QByteArray& bytes, const QUrl& indexUrl,
                                           QString* error, QVector<MarketItem>* outItems,
                                           QString* outSourceName, QStringList* outWarnings) const
{
    if (bytes.size() > MarketLimits::kMaxIndexBytes) {
        setError(error, QStringLiteral("集市索引超过大小上限（%1 字节）")
                            .arg(MarketLimits::kMaxIndexBytes));
        return false;
    }
    if (!isValidUtf8(bytes)) {
        setError(error, QStringLiteral("集市索引不是有效的 UTF-8 文本或包含 NUL 字节"));
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        setError(error, QStringLiteral("集市索引不是有效的 JSON：%1（偏移 %2）")
                            .arg(parseError.errorString())
                            .arg(parseError.offset));
        return false;
    }
    if (!doc.isObject()) {
        setError(error, QStringLiteral("集市索引根节点必须是 JSON 对象"));
        return false;
    }
    const QJsonObject root = doc.object();

    QString format;
    if (!requiredStringField(root, QStringLiteral("format"), QStringLiteral("集市索引 "), false,
                             &format, error)) {
        return false;
    }
    if (format != QStringLiteral("qingmo-market")) {
        setError(error, QStringLiteral("集市索引 format 字段必须为 qingmo-market"));
        return false;
    }
    if (!root.contains(QStringLiteral("version"))) {
        setError(error, QStringLiteral("集市索引缺少必需字段 version"));
        return false;
    }
    qint64 versionValue = 0;
    if (!jsonIntegerValue(root.value(QStringLiteral("version")), &versionValue)
        || versionValue != 1) {
        setError(error, QStringLiteral("不支持的集市索引版本（当前仅支持 1）"));
        return false;
    }

    QString marketName;
    bool hasName = false;
    if (!optionalStringField(root, QStringLiteral("name"), QStringLiteral("集市索引 "), false,
                             &marketName, &hasName, error)) {
        return false;
    }
    if (hasName) {
        marketName = marketName.trimmed();
        if (marketName.size() > MarketLimits::kMaxMarketNameChars) {
            setError(error, QStringLiteral("集市索引 name 过长（最多 %1 字符）")
                                .arg(MarketLimits::kMaxMarketNameChars));
            return false;
        }
    }

    QString updatedAt;
    bool hasUpdatedAt = false;
    if (!optionalStringField(root, QStringLiteral("updatedAt"), QStringLiteral("集市索引 "),
                             false, &updatedAt, &hasUpdatedAt, error)) {
        return false;
    }
    if (hasUpdatedAt && !isIsoTimestamp(updatedAt.trimmed())) {
        setError(error, QStringLiteral("集市索引 updatedAt 不是有效的 ISO-8601 时间"));
        return false;
    }

    if (!root.contains(QStringLiteral("items"))) {
        setError(error, QStringLiteral("集市索引缺少必需字段 items"));
        return false;
    }
    const QJsonValue itemsValue = root.value(QStringLiteral("items"));
    if (!itemsValue.isArray()) {
        setError(error, QStringLiteral("集市索引 items 字段必须是数组"));
        return false;
    }
    const QJsonArray itemsArray = itemsValue.toArray();
    if (itemsArray.size() > MarketLimits::kMaxIndexItems) {
        setError(error, QStringLiteral("集市索引条目数量超过上限（%1）")
                            .arg(MarketLimits::kMaxIndexItems));
        return false;
    }

    const QString basePrefix = urlDirectoryPrefix(indexUrl.path());
    QVector<MarketItem> items;
    QStringList warnings;
    QSet<QString> seenIds;
    int missingShaCount = 0;

    auto resolveRemoteItemUrl = [&](const QString& rawPath, const QString& itemId,
                                    QString* resolvedOut) -> bool {
        const QString trimmed = rawPath.trimmed();
        if (trimmed.isEmpty()) {
            setError(error, QStringLiteral("条目 %1 的 path 不能为空").arg(itemId));
            return false;
        }
        const bool absoluteUrl = trimmed.contains(QStringLiteral("://"));
        if (absoluteUrl) {
            const QUrl parsed(trimmed, QUrl::StrictMode);
            QString urlError;
            if (!validateRemoteUrl(parsed, m_allowInsecureLocalhost, &urlError)) {
                setError(error, QStringLiteral("条目 %1 的 path URL 无效：%2").arg(itemId, urlError));
                return false;
            }
            if (!isSameOriginUrl(parsed, indexUrl)) {
                setError(error, QStringLiteral("条目 %1 的包地址与索引不同源，拒绝：%2")
                                    .arg(itemId, trimmed));
                return false;
            }
            const QString urlPath = parsed.path();
            if (!urlPath.endsWith(QStringLiteral(".qingmo-template"), Qt::CaseInsensitive)) {
                setError(error, QStringLiteral("条目 %1 的 path 必须以 .qingmo-template 结尾：%2")
                                    .arg(itemId, trimmed));
                return false;
            }
            if (urlPath.contains(QStringLiteral("/../")) || urlPath.endsWith(QStringLiteral("/.."))
                || urlPath.contains(QStringLiteral("/./"))
                || urlPath.endsWith(QStringLiteral("/."))) {
                setError(error, QStringLiteral("条目 %1 的 path 不允许包含越界路径段：%2")
                                    .arg(itemId, trimmed));
                return false;
            }
            *resolvedOut = normalizedRemoteUrl(parsed);
            return true;
        }
        if (trimmed.contains(QLatin1Char('?')) || trimmed.contains(QLatin1Char('#'))
            || trimmed.contains(QLatin1Char('%'))) {
            setError(error, QStringLiteral("条目 %1 的相对路径包含不安全字符：%2")
                                .arg(itemId, trimmed));
            return false;
        }
        QString pathError;
        if (!isSafeRelativePath(trimmed, &pathError)) {
            setError(error, QStringLiteral("条目 %1 的 path 无效：%2").arg(itemId, pathError));
            return false;
        }
        if (!trimmed.endsWith(QStringLiteral(".qingmo-template"), Qt::CaseInsensitive)) {
            setError(error, QStringLiteral("条目 %1 的 path 必须以 .qingmo-template 结尾：%2")
                                .arg(itemId, trimmed));
            return false;
        }
        const QUrl resolved = indexUrl.resolved(QUrl(trimmed));
        if (!resolved.isValid() || !isSameOriginUrl(resolved, indexUrl)) {
            setError(error, QStringLiteral("条目 %1 的 path 越过索引同源范围：%2")
                                .arg(itemId, trimmed));
            return false;
        }
        const QString cleaned = QDir::cleanPath(resolved.path());
        if (cleaned.size() <= basePrefix.size() || !cleaned.startsWith(basePrefix)) {
            setError(error, QStringLiteral("条目 %1 的 path 越出索引所在目录：%2")
                                .arg(itemId, trimmed));
            return false;
        }
        *resolvedOut = normalizedRemoteUrl(resolved);
        return true;
    };

    for (int i = 0; i < itemsArray.size(); ++i) {
        const QString baseContext = QStringLiteral("第 %1 个条目").arg(i + 1);
        if (!itemsArray.at(i).isObject()) {
            setError(error, QStringLiteral("%1必须是 JSON 对象").arg(baseContext));
            return false;
        }
        const QJsonObject obj = itemsArray.at(i).toObject();
        MarketItem item;
        item.fromIndex = true;
        item.remote = true;
        item.fileExists = true;

        if (!requiredStringField(obj, QStringLiteral("id"), baseContext, false, &item.id,
                                 error)) {
            return false;
        }
        if (!isValidPluginId(item.id)) {
            setError(error, QStringLiteral("%1的 id 无效：%2").arg(baseContext, item.id));
            return false;
        }
        if (seenIds.contains(item.id)) {
            setError(error, QStringLiteral("集市索引中存在重复条目 ID：%1").arg(item.id));
            return false;
        }
        seenIds.insert(item.id);
        const QString context = QStringLiteral("条目 %1 的").arg(item.id);

        if (!requiredStringField(obj, QStringLiteral("title"), context, false, &item.title,
                                 error)) {
            return false;
        }
        item.title = item.title.trimmed();
        if (item.title.isEmpty() || item.title.size() > MarketLimits::kMaxTitleChars) {
            setError(error, QStringLiteral("条目 %1 的 title 长度必须为 1~%2 字符")
                                .arg(item.id)
                                .arg(MarketLimits::kMaxTitleChars));
            return false;
        }

        if (!requiredStringField(obj, QStringLiteral("version"), context, false, &item.version,
                                 error)) {
            return false;
        }
        item.version = item.version.trimmed();
        {
            QString versionError;
            if (!parseSemVer(item.version, &versionError)) {
                setError(error, QStringLiteral("条目 %1 的 version 无效：%2")
                                    .arg(item.id, versionError));
                return false;
            }
        }

        if (!requiredStringField(obj, QStringLiteral("author"), context, false, &item.author,
                                 error)) {
            return false;
        }
        item.author = item.author.trimmed();
        if (item.author.isEmpty() || item.author.size() > MarketLimits::kMaxAuthorChars) {
            setError(error, QStringLiteral("条目 %1 的 author 长度必须为 1~%2 字符")
                                .arg(item.id)
                                .arg(MarketLimits::kMaxAuthorChars));
            return false;
        }

        if (!requiredStringField(obj, QStringLiteral("license"), context, false, &item.license,
                                 error)) {
            return false;
        }
        item.license = item.license.trimmed();
        if (item.license.isEmpty() || item.license.size() > MarketLimits::kMaxLicenseChars
            || !isValidLicenseId(item.license)) {
            setError(error, QStringLiteral("条目 %1 的 license 无效：%2")
                                .arg(item.id, item.license));
            return false;
        }
        if (isCopyleftLicense(item.license)) {
            setError(error, QStringLiteral("集市索引不允许 GPL/AGPL/LGPL 许可：条目 %1（%2）")
                                .arg(item.id, item.license));
            return false;
        }
        item.licenseWarning = licenseWarningFor(item.license);

        if (!requiredStringField(obj, QStringLiteral("category"), context, false, &item.category,
                                 error)) {
            return false;
        }
        item.category = item.category.trimmed();
        if (item.category.isEmpty()
            || item.category.size() > MarketLimits::kMaxCategoryChars) {
            setError(error, QStringLiteral("条目 %1 的 category 长度必须为 1~%2 字符")
                                .arg(item.id)
                                .arg(MarketLimits::kMaxCategoryChars));
            return false;
        }

        if (obj.contains(QStringLiteral("tags"))) {
            const QJsonValue tagsValue = obj.value(QStringLiteral("tags"));
            if (!tagsValue.isArray()) {
                setError(error, QStringLiteral("%1字段 tags 必须是字符串数组").arg(context));
                return false;
            }
            const QJsonArray tagsArray = tagsValue.toArray();
            if (tagsArray.size() > MarketLimits::kMaxTags) {
                setError(error, QStringLiteral("条目 %1 的 tags 数量超过上限（%2）")
                                    .arg(item.id)
                                    .arg(MarketLimits::kMaxTags));
                return false;
            }
            QSet<QString> seenTags;
            for (const QJsonValue& tagValue : tagsArray) {
                if (!tagValue.isString()) {
                    setError(error, QStringLiteral("条目 %1 的 tags 只能包含字符串").arg(item.id));
                    return false;
                }
                const QString tag = tagValue.toString();
                if (!isValidText(tag, false)) {
                    setError(error, QStringLiteral("条目 %1 的 tag 包含非法控制字符").arg(item.id));
                    return false;
                }
                const QString trimmed = tag.trimmed();
                if (trimmed.isEmpty() || trimmed.size() > MarketLimits::kMaxTagChars) {
                    setError(error, QStringLiteral("条目 %1 的 tag 长度必须为 1~%2 字符")
                                        .arg(item.id)
                                        .arg(MarketLimits::kMaxTagChars));
                    return false;
                }
                if (!seenTags.contains(trimmed)) {
                    seenTags.insert(trimmed);
                    item.tags.append(trimmed);
                }
            }
        }

        if (obj.contains(QStringLiteral("summary"))) {
            QString summary;
            bool hasSummary = false;
            if (!optionalStringField(obj, QStringLiteral("summary"), context, false, &summary,
                                     &hasSummary, error)) {
                return false;
            }
            summary = summary.trimmed();
            if (summary.size() > MarketLimits::kMaxSummaryChars) {
                setError(error, QStringLiteral("条目 %1 的 summary 过长（最多 %2 字符）")
                                    .arg(item.id)
                                    .arg(MarketLimits::kMaxSummaryChars));
                return false;
            }
            item.summary = summary;
        }

        if (obj.contains(QStringLiteral("preview"))) {
            QString preview;
            bool hasPreview = false;
            if (!optionalStringField(obj, QStringLiteral("preview"), context, true, &preview,
                                     &hasPreview, error)) {
                return false;
            }
            if (preview.toUtf8().size() > MarketLimits::kMaxPreviewBytes) {
                setError(error, QStringLiteral("条目 %1 的 preview 超过大小上限（%2 字节）")
                                    .arg(item.id)
                                    .arg(MarketLimits::kMaxPreviewBytes));
                return false;
            }
            item.preview = preview;
        }

        QString rawPath;
        if (!requiredStringField(obj, QStringLiteral("path"), context, false, &rawPath, error)) {
            return false;
        }
        QString resolvedUrl;
        if (!resolveRemoteItemUrl(rawPath, item.id, &resolvedUrl)) {
            return false;
        }
        item.path = rawPath;
        item.remotePackageUrl = resolvedUrl;
        item.filePath = resolvedUrl;

        QString declaredSha256;
        if (obj.contains(QStringLiteral("sha256"))) {
            if (!requiredStringField(obj, QStringLiteral("sha256"), context, false,
                                     &declaredSha256, error)) {
                return false;
            }
            static const QRegularExpression shaRe(QStringLiteral("^[0-9a-fA-F]{64}$"));
            if (!shaRe.match(declaredSha256).hasMatch()) {
                setError(error, QStringLiteral("条目 %1 的 sha256 格式无效（需要 64 位十六进制）")
                                    .arg(item.id));
                return false;
            }
            item.sha256 = declaredSha256.toLower();
        }

        if (obj.contains(QStringLiteral("size"))) {
            qint64 sizeValue = 0;
            if (!jsonIntegerValue(obj.value(QStringLiteral("size")), &sizeValue)
                || sizeValue < 0) {
                setError(error, QStringLiteral("条目 %1 的 size 必须是非负整数").arg(item.id));
                return false;
            }
            if (sizeValue > MarketLimits::kMaxRemotePackageBytes) {
                setError(error, QStringLiteral("条目 %1 的 size 超过模板包大小上限")
                                    .arg(item.id));
                return false;
            }
            item.size = sizeValue;
        }

        if (obj.contains(QStringLiteral("templateCount"))) {
            qint64 countValue = 0;
            if (!jsonIntegerValue(obj.value(QStringLiteral("templateCount")), &countValue)
                || countValue < 0) {
                setError(error, QStringLiteral("条目 %1 的 templateCount 必须是非负整数")
                                    .arg(item.id));
                return false;
            }
            item.templateCount = static_cast<int>(countValue);
        }

        if (obj.contains(QStringLiteral("installs"))) {
            qint64 installsValue = 0;
            if (!jsonIntegerValue(obj.value(QStringLiteral("installs")), &installsValue)
                || installsValue < 0) {
                setError(error, QStringLiteral("条目 %1 的 installs 必须是非负整数")
                                    .arg(item.id));
                return false;
            }
            item.installs = installsValue;
            item.hasInstalls = true;
        }

        if (obj.contains(QStringLiteral("minQingmoVersion"))) {
            QString range;
            bool hasRange = false;
            if (!optionalStringField(obj, QStringLiteral("minQingmoVersion"), context, false,
                                     &range, &hasRange, error)) {
                return false;
            }
            range = range.trimmed();
            bool satisfied = false;
            QString rangeError;
            if (range.isEmpty()
                || !versionSatisfiesRange(currentQingmoVersion(), range, &satisfied,
                                          &rangeError)) {
                setError(error, QStringLiteral("条目 %1 的 minQingmoVersion 无效：%2")
                                    .arg(item.id, rangeError.isEmpty() ? QStringLiteral("为空")
                                                                        : rangeError));
                return false;
            }
            item.minQingmoVersion = range;
            if (!satisfied) {
                item.incompatible = true;
                item.incompatibilityReason = QStringLiteral("需要 QingMo %1，当前版本 %2")
                                                 .arg(range, currentQingmoVersion());
            }
        }

        if (item.sha256.isEmpty()) {
            ++missingShaCount;
        }
        // 轻量标记本地缓存是否存在（不读取大文件）；真正校验在读取/安装时执行
        const QString cachePath = remoteCachePackagePath(item);
        const QFileInfo cacheInfo(cachePath);
        if (cacheInfo.exists() && cacheInfo.isFile() && !cacheInfo.isSymLink()) {
            const qint64 cacheSize = cacheInfo.size();
            if (cacheSize >= 0 && cacheSize <= MarketLimits::kMaxRemotePackageBytes
                && (item.size < 0 || cacheSize == item.size)) {
                item.cachedLocally = true;
            }
        }
        item.verified = true;
        item.error.clear();
        items.append(item);
    }

    if (outItems) {
        *outItems = items;
    }
    if (missingShaCount > 0) {
        warnings.append(QStringLiteral("%1 个条目未声明 sha256，无法校验下载完整性")
                            .arg(missingShaCount));
    }
    if (outSourceName) {
        QString name = marketName;
        if (name.isEmpty()) {
            name = indexUrl.fileName();
            if (name.isEmpty()) {
                name = indexUrl.host();
            }
        }
        *outSourceName = name;
    }
    if (outWarnings) {
        *outWarnings = warnings;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::readIndexCache(const QUrl& url, CachedIndex* out, QString* error) const
{
    if (m_cacheDir.trimmed().isEmpty()) {
        setError(error, QStringLiteral("远程缓存目录为空"));
        return false;
    }
    const QDir dir(m_cacheDir);
    const QString metaPath = dir.absoluteFilePath(QStringLiteral("index-meta.json"));
    const QString indexPath = dir.absoluteFilePath(QStringLiteral("index.json"));

    QByteArray metaBytes;
    QString metaError;
    if (!readBoundedFile(metaPath, 64 * 1024, &metaBytes, &metaError)) {
        setError(error, QStringLiteral("离线缓存不存在或不可读：%1").arg(metaError));
        return false;
    }
    if (!isValidUtf8(metaBytes)) {
        setError(error, QStringLiteral("离线缓存元数据损坏（非 UTF-8）"));
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument metaDoc = QJsonDocument::fromJson(metaBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !metaDoc.isObject()) {
        setError(error, QStringLiteral("离线缓存元数据损坏"));
        return false;
    }
    const QJsonObject meta = metaDoc.object();
    qint64 versionValue = 0;
    if (!parseCachedMetaInteger(meta.value(QStringLiteral("version")), &versionValue)
        || versionValue != 1) {
        setError(error, QStringLiteral("离线缓存元数据版本不受支持"));
        return false;
    }
    const QString cachedUrl = meta.value(QStringLiteral("url")).toString();
    if (cachedUrl != normalizedRemoteUrl(url)) {
        setError(error, QStringLiteral("离线缓存与当前来源 URL 不匹配"));
        return false;
    }
    const QString fetchedAt = meta.value(QStringLiteral("fetchedAt")).toString().trimmed();
    if (fetchedAt.isEmpty() || !isIsoTimestamp(fetchedAt)) {
        setError(error, QStringLiteral("离线缓存缺少有效的获取时间"));
        return false;
    }
    QUrl effectiveUrl = url;
    const QString effectiveText = meta.value(QStringLiteral("effectiveUrl")).toString().trimmed();
    if (!effectiveText.isEmpty()) {
        effectiveUrl = QUrl(effectiveText);
    }
    effectiveUrl.setFragment(QString());
    QString urlError;
    if (!validateRemoteUrl(effectiveUrl, m_allowInsecureLocalhost, &urlError)
        || !isSameOriginUrl(effectiveUrl, url)) {
        setError(error, QStringLiteral("离线缓存元数据 URL 无效：%1").arg(urlError));
        return false;
    }
    qint64 sizeValue = 0;
    if (!parseCachedMetaInteger(meta.value(QStringLiteral("size")), &sizeValue)
        || sizeValue < 0 || sizeValue > MarketLimits::kMaxIndexBytes) {
        setError(error, QStringLiteral("离线缓存元数据 size 无效"));
        return false;
    }
    const QString sha = meta.value(QStringLiteral("sha256")).toString().trimmed().toLower();
    static const QRegularExpression shaRe(QStringLiteral("^[0-9a-f]{64}$"));
    if (!shaRe.match(sha).hasMatch()) {
        setError(error, QStringLiteral("离线缓存元数据 sha256 无效"));
        return false;
    }

    QByteArray indexBytes;
    QString indexError;
    if (!readBoundedFile(indexPath, MarketLimits::kMaxIndexBytes, &indexBytes, &indexError)) {
        setError(error, QStringLiteral("离线缓存索引不可读：%1").arg(indexError));
        return false;
    }
    if (indexBytes.size() != sizeValue) {
        setError(error, QStringLiteral("离线缓存索引大小与元数据不符"));
        return false;
    }
    if (sha256Hex(indexBytes) != sha) {
        setError(error, QStringLiteral("离线缓存索引校验失败（文件可能损坏）"));
        return false;
    }

    CachedIndex result;
    result.bytes = indexBytes;
    result.requestedUrl = url;
    result.effectiveUrl = effectiveUrl;
    result.fetchedAt = fetchedAt;
    result.etag = meta.value(QStringLiteral("etag")).toString();
    result.lastModified = meta.value(QStringLiteral("lastModified")).toString();
    if (out) {
        *out = result;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::writeIndexCache(const CachedIndex& cache, QString* error) const
{
    if (m_cacheDir.trimmed().isEmpty()) {
        setError(error, QStringLiteral("远程缓存目录为空"));
        return false;
    }
    const QDir dir(m_cacheDir);
    const QString indexPath = dir.absoluteFilePath(QStringLiteral("index.json"));
    const QString metaPath = dir.absoluteFilePath(QStringLiteral("index-meta.json"));
    if (!writeAtomicFile(indexPath, cache.bytes, error)) {
        return false;
    }
    QJsonObject meta;
    meta.insert(QStringLiteral("version"), 1);
    meta.insert(QStringLiteral("url"), normalizedRemoteUrl(cache.requestedUrl));
    meta.insert(QStringLiteral("effectiveUrl"),
                normalizedRemoteUrl(cache.effectiveUrl.isValid() ? cache.effectiveUrl
                                                                 : cache.requestedUrl));
    meta.insert(QStringLiteral("fetchedAt"), cache.fetchedAt);
    meta.insert(QStringLiteral("etag"), cache.etag);
    meta.insert(QStringLiteral("lastModified"), cache.lastModified);
    meta.insert(QStringLiteral("size"), static_cast<double>(cache.bytes.size()));
    meta.insert(QStringLiteral("sha256"), sha256Hex(cache.bytes));
    if (!writeAtomicFile(metaPath, QJsonDocument(meta).toJson(QJsonDocument::Indented), error)) {
        return false;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::loadRemoteIndexInternal(const QUrl& url, bool useNetwork, QString* error)
{
    QUrl normalized = url;
    normalized.setFragment(QString());
    QString urlError;
    if (!validateRemoteUrl(normalized, m_allowInsecureLocalhost, &urlError)) {
        setError(error, urlError);
        return false;
    }
    loadState();
    const QUrl requestedUrl = normalized;

    auto applyCached = [&](const CachedIndex& cache, bool offline, const QString& extraWarning) {
        Q_UNUSED(extraWarning);
        QVector<MarketItem> items;
        QString sourceName;
        QStringList warnings;
        QString parseError;
        const QUrl baseUrl = cache.effectiveUrl.isValid() ? cache.effectiveUrl : requestedUrl;
        if (!parseRemoteIndexBytes(cache.bytes, baseUrl, &parseError, &items, &sourceName,
                                   &warnings)) {
            return false;
        }
        m_sourceKind = MarketSourceKind::RemoteIndex;
        m_sourcePath = normalizedRemoteUrl(requestedUrl);
        m_sourceName = sourceName.isEmpty() ? requestedUrl.host() : sourceName;
        m_sourceWarnings = warnings;
        m_items = items;
        m_remoteOfflineCache = offline;
        m_remoteFetchedAt = cache.fetchedAt;
        annotateItems();
        emit itemsChanged();
        return true;
    };

    if (!useNetwork) {
        CachedIndex cache;
        QString cacheError;
        if (!readIndexCache(requestedUrl, &cache, &cacheError)) {
            setError(error, QStringLiteral("离线缓存不可用：%1").arg(cacheError));
            return false;
        }
        QString parseError;
        QVector<MarketItem> probeItems;
        QString probeName;
        QStringList probeWarnings;
        const QUrl baseUrl = cache.effectiveUrl.isValid() ? cache.effectiveUrl : requestedUrl;
        if (!parseRemoteIndexBytes(cache.bytes, baseUrl, &parseError, &probeItems, &probeName,
                                   &probeWarnings)) {
            setError(error, QStringLiteral("离线缓存索引无效：%1").arg(parseError));
            return false;
        }
        applyCached(cache, true, QString());
        clearError(error);
        return true;
    }

    QByteArray bytes;
    QUrl finalUrl;
    QString etag;
    QString lastModified;
    QString fetchError;
    const bool fetched = fetchRemoteBytes(requestedUrl, MarketLimits::kMaxIndexBytes, &bytes,
                                          &finalUrl, &etag, &lastModified, &fetchError);
    if (fetched) {
        const QString fetchedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        QVector<MarketItem> items;
        QString sourceName;
        QStringList warnings;
        QString parseError;
        const QUrl baseUrl = finalUrl.isValid() ? finalUrl : requestedUrl;
        if (!parseRemoteIndexBytes(bytes, baseUrl, &parseError, &items, &sourceName, &warnings)) {
            setError(error, parseError);
            return false;
        }
        CachedIndex cache;
        cache.bytes = bytes;
        cache.requestedUrl = requestedUrl;
        cache.effectiveUrl = baseUrl;
        cache.fetchedAt = fetchedAt;
        cache.etag = etag;
        cache.lastModified = lastModified;
        QString cacheWriteError;
        if (!writeIndexCache(cache, &cacheWriteError)) {
            warnings.append(QStringLiteral("写入离线缓存失败：%1").arg(cacheWriteError));
        }
        m_sourceKind = MarketSourceKind::RemoteIndex;
        m_sourcePath = normalizedRemoteUrl(requestedUrl);
        m_sourceName = sourceName.isEmpty() ? requestedUrl.host() : sourceName;
        m_sourceWarnings = warnings;
        m_items = items;
        m_remoteOfflineCache = false;
        m_remoteFetchedAt = fetchedAt;
        annotateItems();
        emit itemsChanged();
        clearError(error);
        return true;
    }

    CachedIndex cache;
    QString cacheError;
    if (readIndexCache(requestedUrl, &cache, &cacheError)) {
        QString parseError;
        QVector<MarketItem> probeItems;
        QString probeName;
        QStringList probeWarnings;
        const QUrl baseUrl = cache.effectiveUrl.isValid() ? cache.effectiveUrl : requestedUrl;
        if (parseRemoteIndexBytes(cache.bytes, baseUrl, &parseError, &probeItems, &probeName,
                                   &probeWarnings)) {
            applyCached(cache, true, QString());
            setError(error, QStringLiteral("%1；已载入离线缓存（上次获取：%2）")
                                .arg(fetchError, formatFetchedForMessage(cache.fetchedAt)));
            return false;
        }
    }
    setError(error, fetchError);
    return false;
}

bool TemplateMarket::loadRemoteIndex(const QUrl& url, QString* error)
{
    return loadRemoteIndexInternal(url, true, error);
}

bool TemplateMarket::loadCachedRemoteIndex(const QUrl& url, QString* error)
{
    return loadRemoteIndexInternal(url, false, error);
}

bool TemplateMarket::fetchRemoteBytes(const QUrl& url, qint64 maxBytes, QByteArray* out,
                                      QUrl* finalUrl, QString* etag, QString* lastModified,
                                      QString* error) const
{
    QUrl current = url;
    current.setFragment(QString());
    for (int redirectCount = 0; redirectCount <= MarketLimits::kMaxRemoteRedirects;
         ++redirectCount) {
        QString urlError;
        if (!validateRemoteUrl(current, m_allowInsecureLocalhost, &urlError)) {
            setError(error, urlError);
            return false;
        }
        if (!isSameOriginUrl(current, url)) {
            setError(error, QStringLiteral("拒绝跨源请求：%1").arg(current.toString()));
            return false;
        }
        const HttpGetResult result = httpGetOnce(current, maxBytes, m_remoteTimeoutMs);
        if (isRedirectStatus(result.status)) {
            if (result.location.trimmed().isEmpty()) {
                setError(error, QStringLiteral("重定向响应缺少 Location 头"));
                return false;
            }
            if (redirectCount >= MarketLimits::kMaxRemoteRedirects) {
                setError(error, QStringLiteral("重定向次数超过上限（%1）")
                                    .arg(MarketLimits::kMaxRemoteRedirects));
                return false;
            }
            QUrl locationUrl(result.location.trimmed(), QUrl::StrictMode);
            if (!locationUrl.isValid()) {
                locationUrl = QUrl(result.location.trimmed());
            }
            if (!locationUrl.isValid()) {
                setError(error, QStringLiteral("重定向 Location 无效：%1").arg(result.location));
                return false;
            }
            const QUrl target = current.resolved(locationUrl);
            QString targetError;
            if (!validateRemoteUrl(target, m_allowInsecureLocalhost, &targetError)) {
                setError(error, QStringLiteral("重定向目标不允许：%1").arg(targetError));
                return false;
            }
            if (!isSameOriginUrl(target, url)) {
                setError(error, QStringLiteral("拒绝跨源重定向：%1（仅允许同源且保持 HTTPS）")
                                    .arg(target.toString()));
                return false;
            }
            current = target;
            current.setFragment(QString());
            continue;
        }
        if (result.transportFailed) {
            setError(error, result.error.isEmpty() ? QStringLiteral("网络请求失败") : result.error);
            return false;
        }
        if (result.status != 0 && result.status != 200) {
            setError(error, httpStatusErrorText(result.status));
            return false;
        }
        if (!result.ok) {
            setError(error, result.error.isEmpty() ? QStringLiteral("网络请求失败") : result.error);
            return false;
        }
        if (out) {
            *out = result.body;
        }
        if (finalUrl) {
            *finalUrl = current;
        }
        if (etag) {
            *etag = result.etag;
        }
        if (lastModified) {
            *lastModified = result.lastModified;
        }
        clearError(error);
        return true;
    }
    setError(error, QStringLiteral("重定向次数超过上限（%1）")
                        .arg(MarketLimits::kMaxRemoteRedirects));
    return false;
}

QString TemplateMarket::remoteCachePackagePath(const MarketItem& item) const
{
    static const QRegularExpression shaRe(QStringLiteral("^[0-9a-f]{64}$"));
    const QString declared = item.sha256.trimmed().toLower();
    const QString key = shaRe.match(declared).hasMatch()
        ? declared
        : sha256Hex(item.remotePackageUrl.toUtf8());
    return QDir(m_cacheDir).absoluteFilePath(
        QStringLiteral("packages/%1.qingmo-template").arg(key));
}

bool TemplateMarket::readRemoteCachedPackage(const MarketItem& item, QByteArray* out,
                                             QString* error) const
{
    const QString cachePath = remoteCachePackagePath(item);
    const QFileInfo info(cachePath);
    if (!info.exists() || info.isSymLink() || !info.isFile()) {
        setError(error, QStringLiteral("远程条目尚未缓存，安装时将下载模板包"));
        return false;
    }
    QByteArray bytes;
    QString readError;
    if (!readBoundedFile(cachePath, MarketLimits::kMaxRemotePackageBytes, &bytes, &readError)) {
        setError(error, QStringLiteral("读取离线缓存包失败：%1").arg(readError));
        return false;
    }
    if (item.size >= 0 && bytes.size() != item.size) {
        setError(error, QStringLiteral("离线缓存包大小与索引声明不符，请重新下载"));
        return false;
    }
    if (!item.sha256.isEmpty() && sha256Hex(bytes) != item.sha256.toLower()) {
        setError(error, QStringLiteral("离线缓存包 SHA-256 校验失败，请重新下载"));
        return false;
    }
    if (!isValidUtf8(bytes)) {
        setError(error, QStringLiteral("离线缓存包不是有效的 UTF-8 文本"));
        return false;
    }
    TemplateSharePackage share;
    QString parseError;
    if (!TemplateStore::parseSharePackage(bytes, &share, &parseError)) {
        setError(error, QStringLiteral("离线缓存包无效：%1").arg(parseError));
        return false;
    }
    if (out) {
        *out = bytes;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::resolveRemotePackage(const MarketItem& item, QByteArray* out,
                                          bool* usedCache, QStringList* warnings,
                                          QString* error) const
{
    if (usedCache) {
        *usedCache = false;
    }
    QByteArray cached;
    QString cacheError;
    if (readRemoteCachedPackage(item, &cached, &cacheError)) {
        if (out) {
            *out = cached;
        }
        if (usedCache) {
            *usedCache = true;
        }
        if (warnings) {
            warnings->append(QStringLiteral("使用离线缓存包（未联网）"));
            if (item.sha256.isEmpty()) {
                warnings->append(QStringLiteral("该条目未声明 SHA-256，无法校验缓存完整性"));
            }
        }
        clearError(error);
        return true;
    }

    const QUrl packageUrl(item.remotePackageUrl);
    const QUrl indexUrl(m_sourcePath);
    QString urlError;
    if (!validateRemoteUrl(packageUrl, m_allowInsecureLocalhost, &urlError)) {
        setError(error, QStringLiteral("下载模板包地址无效：%1").arg(urlError));
        return false;
    }
    if (!indexUrl.isValid() || !isSameOriginUrl(packageUrl, indexUrl)) {
        setError(error, QStringLiteral("拒绝下载非索引同源的模板包：%1")
                            .arg(packageUrl.toString()));
        return false;
    }
    if (!packageUrl.path().endsWith(QStringLiteral(".qingmo-template"), Qt::CaseInsensitive)) {
        setError(error, QStringLiteral("模板包地址必须以 .qingmo-template 结尾：%1")
                            .arg(packageUrl.toString()));
        return false;
    }

    QByteArray bytes;
    QUrl finalUrl;
    QString etag;
    QString lastModified;
    QString networkError;
    if (!fetchRemoteBytes(packageUrl, MarketLimits::kMaxRemotePackageBytes, &bytes, &finalUrl,
                          &etag, &lastModified, &networkError)) {
        setError(error, QStringLiteral("下载模板包失败：%1").arg(networkError));
        return false;
    }
    if (item.size >= 0 && bytes.size() != item.size) {
        setError(error, QStringLiteral("下载的模板包大小与索引声明不符（声明 %1，实际 %2）")
                            .arg(item.size)
                            .arg(bytes.size()));
        return false;
    }
    const QString actualSha = sha256Hex(bytes);
    if (!item.sha256.isEmpty() && actualSha != item.sha256.toLower()) {
        setError(error, QStringLiteral("下载的模板包 SHA-256 校验失败（声明 %1，实际 %2）")
                            .arg(item.sha256, actualSha));
        return false;
    }
    if (item.sha256.isEmpty() && warnings) {
        warnings->append(QStringLiteral("该条目未声明 SHA-256，已跳过哈希校验（仅防传输错误）"));
    }
    if (!isValidUtf8(bytes)) {
        setError(error, QStringLiteral("下载的模板包不是有效的 UTF-8 文本"));
        return false;
    }
    TemplateSharePackage share;
    QString parseError;
    if (!TemplateStore::parseSharePackage(bytes, &share, &parseError)) {
        setError(error, QStringLiteral("下载的模板包无效：%1").arg(parseError));
        return false;
    }

    const QString cachePath = remoteCachePackagePath(item);
    QString cacheWriteError;
    if (!writeAtomicFile(cachePath, bytes, &cacheWriteError)) {
        if (warnings) {
            warnings->append(QStringLiteral("写入离线缓存失败：%1").arg(cacheWriteError));
        }
    }
    if (out) {
        *out = bytes;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::clearRemoteCache(QString* error)
{
    if (m_cacheDir.trimmed().isEmpty()) {
        setError(error, QStringLiteral("远程缓存目录为空"));
        return false;
    }
    const QDir dir(m_cacheDir);
    if (!dir.exists()) {
        clearError(error);
        return true;
    }
    QStringList failures;
    const QStringList files = {dir.absoluteFilePath(QStringLiteral("index.json")),
                               dir.absoluteFilePath(QStringLiteral("index-meta.json"))};
    for (const QString& path : files) {
        if (QFileInfo::exists(path) && !QFile::remove(path)) {
            failures.append(path);
        }
    }
    const QString packages = dir.absoluteFilePath(QStringLiteral("packages"));
    if (QFileInfo::exists(packages) && !QDir(packages).removeRecursively()) {
        failures.append(packages);
    }
    if (!failures.isEmpty()) {
        setError(error, QStringLiteral("清除远程缓存失败：%1").arg(failures.join(QStringLiteral("；"))));
        return false;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::importIndexFile(const QString& indexPath, QString* error)
{
    loadState();
    MarketSourceKind kind = MarketSourceKind::None;
    QString sourcePath;
    QString sourceName;
    QVector<MarketItem> items;
    if (!parseIndexFile(indexPath, error, &kind, &sourcePath, &sourceName, &items)) {
        return false;
    }
    m_sourceKind = kind;
    m_sourcePath = sourcePath;
    m_sourceName = sourceName;
    m_sourceWarnings.clear();
    m_remoteOfflineCache = false;
    m_remoteFetchedAt.clear();
    m_items = items;
    annotateItems();
    emit itemsChanged();
    clearError(error);
    return true;
}

bool TemplateMarket::refresh(QString* error)
{
    loadState();
    if (m_sourceKind == MarketSourceKind::LocalDirectory) {
        const QString path = m_sourcePath;
        if (!loadLocalDirectory(path, error)) {
            annotateItems();
            return false;
        }
        return true;
    }
    if (m_sourceKind == MarketSourceKind::IndexFile) {
        const QString path = m_sourcePath;
        if (!importIndexFile(path, error)) {
            annotateItems();
            return false;
        }
        return true;
    }
    if (m_sourceKind == MarketSourceKind::RemoteIndex) {
        const QUrl url(m_sourcePath);
        if (!loadRemoteIndex(url, error)) {
            annotateItems();
            return false;
        }
        return true;
    }
    annotateItems();
    emit itemsChanged();
    clearError(error);
    return true;
}

void TemplateMarket::clearSource()
{
    m_sourceKind = MarketSourceKind::None;
    m_sourcePath.clear();
    m_sourceName.clear();
    m_sourceWarnings.clear();
    m_remoteOfflineCache = false;
    m_remoteFetchedAt.clear();
    m_items.clear();
    emit itemsChanged();
}

MarketSourceKind TemplateMarket::sourceKind() const
{
    return m_sourceKind;
}

QString TemplateMarket::sourcePath() const
{
    return m_sourcePath;
}

QString TemplateMarket::sourceName() const
{
    return m_sourceName;
}

QStringList TemplateMarket::sourceWarnings() const
{
    return m_sourceWarnings;
}

const QVector<MarketItem>& TemplateMarket::items() const
{
    return m_items;
}

bool TemplateMarket::item(const QString& itemId, MarketItem* out) const
{
    for (const MarketItem& entry : m_items) {
        if (entry.id == itemId) {
            if (out) {
                *out = entry;
            }
            return true;
        }
    }
    return false;
}

bool TemplateMarket::itemPackageData(const QString& itemId, QByteArray* out, QString* error) const
{
    MarketItem found;
    if (!item(itemId, &found)) {
        setError(error, QStringLiteral("未找到集市条目：%1").arg(itemId));
        return false;
    }
    if (found.remote) {
        QByteArray bytes;
        QString cacheError;
        if (!readRemoteCachedPackage(found, &bytes, &cacheError)) {
            setError(error, cacheError);
            return false;
        }
        if (out) {
            *out = bytes;
        }
        clearError(error);
        return true;
    }
    if (!found.fileExists) {
        setError(error, found.error.isEmpty() ? QStringLiteral("包文件缺失") : found.error);
        return false;
    }
    if (found.filePath.isEmpty()) {
        setError(error, QStringLiteral("集市条目路径为空：%1").arg(itemId));
        return false;
    }
    const QFileInfo fileInfo(found.filePath);
    if (fileInfo.isSymLink()) {
        setError(error, QStringLiteral("包文件不能是符号链接：%1").arg(found.filePath));
        return false;
    }
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        setError(error, QStringLiteral("包文件缺失：%1").arg(found.filePath));
        return false;
    }
    if (m_sourceKind == MarketSourceKind::IndexFile
        || m_sourceKind == MarketSourceKind::LocalDirectory) {
        const QString rootDir = m_sourceKind == MarketSourceKind::IndexFile
            ? QFileInfo(m_sourcePath).absolutePath()
            : m_sourcePath;
        const QString rootCanonical = QFileInfo(rootDir).canonicalFilePath();
        const QString fileCanonical = fileInfo.canonicalFilePath();
        if (rootCanonical.isEmpty() || fileCanonical.isEmpty()
            || !pathInsideDirectory(fileCanonical, rootCanonical)) {
            setError(error, QStringLiteral("包文件路径越出集市来源目录：%1").arg(found.filePath));
            return false;
        }
    }
    QByteArray bytes;
    QString readError;
    if (!readBoundedFile(found.filePath, TemplateStore::kMaxSharePackageBytes, &bytes,
                         &readError)) {
        setError(error, QStringLiteral("读取模板包失败：%1").arg(readError));
        return false;
    }
    if (found.size >= 0 && bytes.size() != found.size) {
        setError(error, QStringLiteral("包文件大小已变化，请刷新集市后重试"));
        return false;
    }
    if (!found.sha256.isEmpty() && sha256Hex(bytes) != found.sha256) {
        setError(error, QStringLiteral("包文件 SHA-256 校验失败（文件可能已变化，请刷新集市）"));
        return false;
    }
    if (out) {
        *out = bytes;
    }
    clearError(error);
    return true;
}

bool TemplateMarket::parseItemPackage(const QString& itemId, TemplateSharePackage* out,
                                      QString* error) const
{
    QByteArray data;
    if (!itemPackageData(itemId, &data, error)) {
        return false;
    }
    return TemplateStore::parseSharePackage(data, out, error);
}

bool TemplateMarket::itemPackageCached(const QString& itemId) const
{
    MarketItem found;
    if (!item(itemId, &found)) {
        return false;
    }
    if (!found.remote) {
        return found.fileExists && found.error.isEmpty();
    }
    QByteArray cached;
    QString cacheError;
    return readRemoteCachedPackage(found, &cached, &cacheError);
}

QVector<MarketItem> TemplateMarket::search(const QString& query) const
{
    return filtered(query, QString(), MarketStateFilter::All);
}

QVector<MarketItem> TemplateMarket::filtered(const QString& query, const QString& category,
                                             MarketStateFilter state) const
{
    const QString keyword = query.trimmed();
    const QString categoryFilter = category.trimmed();
    const bool allCategories = categoryFilter.isEmpty() || categoryFilter == QStringLiteral("全部");
    QVector<MarketItem> result;
    for (const MarketItem& entry : m_items) {
        if (!allCategories && entry.category != categoryFilter) {
            continue;
        }
        if (state == MarketStateFilter::Installed && !entry.installed) {
            continue;
        }
        if (state == MarketStateFilter::UpdateAvailable && !entry.updateAvailable) {
            continue;
        }
        if (!keyword.isEmpty()) {
            bool match = entry.title.contains(keyword, Qt::CaseInsensitive)
                || entry.author.contains(keyword, Qt::CaseInsensitive)
                || entry.category.contains(keyword, Qt::CaseInsensitive)
                || entry.summary.contains(keyword, Qt::CaseInsensitive)
                || entry.id.contains(keyword, Qt::CaseInsensitive)
                || entry.license.contains(keyword, Qt::CaseInsensitive);
            if (!match) {
                for (const QString& tag : entry.tags) {
                    if (tag.contains(keyword, Qt::CaseInsensitive)) {
                        match = true;
                        break;
                    }
                }
            }
            if (!match) {
                for (const QString& name : entry.templateNames) {
                    if (name.contains(keyword, Qt::CaseInsensitive)) {
                        match = true;
                        break;
                    }
                }
            }
            if (!match) {
                continue;
            }
        }
        result.append(entry);
    }
    return result;
}

QStringList TemplateMarket::categories() const
{
    QStringList result;
    for (const MarketItem& entry : m_items) {
        if (!entry.category.isEmpty() && !result.contains(entry.category)) {
            result.append(entry.category);
        }
    }
    result.sort();
    return result;
}

QStringList TemplateMarket::tags() const
{
    QStringList result;
    for (const MarketItem& entry : m_items) {
        for (const QString& tag : entry.tags) {
            if (!tag.isEmpty() && !result.contains(tag)) {
                result.append(tag);
            }
        }
    }
    result.sort();
    return result;
}

MarketConflictSummary TemplateMarket::previewConflicts(const QString& itemId, QString* error) const
{
    MarketConflictSummary summary;
    QByteArray data;
    QString readError;
    if (!itemPackageData(itemId, &data, &readError)) {
        setError(error, readError);
        return summary;
    }
    TemplateSharePackage package;
    QString parseError;
    if (!TemplateStore::parseSharePackage(data, &package, &parseError)) {
        setError(error, QStringLiteral("模板包无效：%1").arg(parseError));
        return summary;
    }
    QHash<QString, QString> storeHashes;
    if (m_store) {
        const QVector<SnippetTemplate> all = m_store->all();
        for (const SnippetTemplate& entry : all) {
            storeHashes.insert(templateKey(entry.category, entry.name),
                               sha256Hex(entry.content.toUtf8()));
        }
    }
    QHash<QString, QString> recordHashes;
    const MarketInstalledRecord record = m_records.value(itemId);
    for (const MarketTemplateRef& ref : record.templates) {
        recordHashes.insert(templateKey(ref.category, ref.name), ref.contentSha256);
    }
    for (const TemplateShareItem& share : package.templates) {
        ++summary.total;
        const QString category = normalizedCategory(share.category);
        const QString name = share.name.trimmed();
        const QString key = templateKey(category, name);
        if (!storeHashes.contains(key)) {
            ++summary.added;
            continue;
        }
        ++summary.conflicts;
        const QString label = category + QStringLiteral(" / ") + name;
        summary.conflictNames.append(label);
        const QString recorded = recordHashes.value(key);
        const QString localHash = storeHashes.value(key);
        if (recorded.isEmpty() || recorded != localHash) {
            ++summary.protectedConflicts;
            summary.protectedNames.append(label);
        }
    }
    clearError(error);
    return summary;
}

MarketOperationResult TemplateMarket::installItem(const QString& itemId,
                                                  TemplateImportConflictPolicy policy,
                                                  bool confirmOverwrite)
{
    loadState();
    annotateItems();
    MarketOperationResult result;
    MarketItem found;
    if (!item(itemId, &found)) {
        result.error = QStringLiteral("未找到集市条目：%1").arg(itemId);
        return result;
    }
    if (m_records.contains(found.id)) {
        result.error = QStringLiteral("模板包已安装：%1（如需更新请使用更新操作）").arg(found.title);
        return result;
    }
    return applyItem(found, false, policy, confirmOverwrite);
}

MarketOperationResult TemplateMarket::updateItem(const QString& itemId,
                                                 TemplateImportConflictPolicy policy,
                                                 bool confirmOverwrite)
{
    loadState();
    annotateItems();
    MarketOperationResult result;
    MarketItem found;
    if (!item(itemId, &found)) {
        result.error = QStringLiteral("未找到集市条目：%1").arg(itemId);
        return result;
    }
    const auto recordIt = m_records.constFind(found.id);
    if (recordIt == m_records.constEnd()) {
        result.error = QStringLiteral("未找到安装记录：%1").arg(itemId);
        return result;
    }
    if (!found.fromIndex || !recordIt.value().fromIndex) {
        result.error = QStringLiteral("无索引 ID 的本地模板包不支持更新：%1").arg(itemId);
        return result;
    }
    bool contentChanged = false;
    if (!computeUpdateAvailable(found, recordIt.value(), &contentChanged)) {
        result.error = QStringLiteral("当前没有可用更新：%1").arg(found.title);
        return result;
    }
    return applyItem(found, true, policy, confirmOverwrite);
}

MarketOperationResult TemplateMarket::applyItem(const MarketItem& item, bool isUpdate,
                                                TemplateImportConflictPolicy policy,
                                                bool confirmOverwrite)
{
    MarketOperationResult result;
    result.packageId = item.id;
    result.itemId = item.id;
    result.title = item.title;
    result.version = item.version;
    result.sha256 = item.sha256;
    result.updated = isUpdate;
    auto fail = [&result](const QString& message) {
        result.ok = false;
        result.error = message;
        return result;
    };

    if (policy != TemplateImportConflictPolicy::Skip
        && policy != TemplateImportConflictPolicy::Rename
        && policy != TemplateImportConflictPolicy::Overwrite) {
        return fail(QStringLiteral("未知的模板冲突处理策略"));
    }
    if (policy == TemplateImportConflictPolicy::Overwrite && !confirmOverwrite) {
        return fail(QStringLiteral("覆盖本地同名模板需要显式确认（confirmOverwrite=true）"));
    }
    if (!m_store) {
        return fail(QStringLiteral("未配置模板存储"));
    }
    if (item.incompatible) {
        return fail(item.incompatibilityReason.isEmpty()
                        ? QStringLiteral("模板包与当前版本不兼容")
                        : QStringLiteral("模板包不兼容：%1").arg(item.incompatibilityReason));
    }
    if (!item.fileExists) {
        return fail(item.error.isEmpty() ? QStringLiteral("包文件缺失") : item.error);
    }
    if (!item.error.isEmpty()) {
        return fail(item.error);
    }
    if (!item.verified) {
        return fail(QStringLiteral("模板包未通过校验"));
    }

    QByteArray raw;
    QString readError;
    if (item.remote) {
        bool usedCache = false;
        QStringList remoteWarnings;
        if (!resolveRemotePackage(item, &raw, &usedCache, &remoteWarnings, &readError)) {
            return fail(readError);
        }
        result.warnings.append(remoteWarnings);
    } else if (!itemPackageData(item.id, &raw, &readError)) {
        return fail(readError);
    }
    TemplateSharePackage package;
    QString parseError;
    if (!TemplateStore::parseSharePackage(raw, &package, &parseError)) {
        return fail(QStringLiteral("模板包无效：%1").arg(parseError));
    }
    const QString packageSha = sha256Hex(raw);
    result.sha256 = packageSha;

    MarketInstalledRecord oldRecord;
    bool hadRecord = false;
    if (isUpdate) {
        const auto recordIt = m_records.constFind(item.id);
        if (recordIt == m_records.constEnd()) {
            return fail(QStringLiteral("未找到安装记录：%1").arg(item.id));
        }
        oldRecord = recordIt.value();
        hadRecord = true;
    }

    QVector<MarketTemplateRef> recordTemplates;
    if (hadRecord) {
        recordTemplates = oldRecord.templates;
    }
    QHash<QString, QString> recordHashes;
    for (const MarketTemplateRef& ref : recordTemplates) {
        recordHashes.insert(templateKey(ref.category, ref.name), ref.contentSha256);
    }

    auto rollbackStore = [this]() {
        return m_store ? m_store->load() : false;
    };

    for (const TemplateShareItem& share : package.templates) {
        ++result.total;
        const QString category = normalizedCategory(share.category);
        const QString name = share.name.trimmed();
        const QString key = templateKey(category, name);
        const QVector<SnippetTemplate> before = m_store->all();
        SnippetTemplate local;
        const bool existsLocal = findLocalTemplate(before, category, name, &local);
        TemplateImportConflictPolicy effective = policy;
        bool protectedConflict = false;
        if (existsLocal) {
            const QString localHash = sha256Hex(local.content.toUtf8());
            const QString recordedHash = recordHashes.value(key);
            const bool unmodifiedOwned = !recordedHash.isEmpty() && recordedHash == localHash;
            protectedConflict = !unmodifiedOwned;
            if (isUpdate && unmodifiedOwned) {
                effective = TemplateImportConflictPolicy::Overwrite;
            } else {
                effective = policy;
            }
        }

        const QByteArray singleData = buildSingleShareJson(share);
        QString importError;
        const TemplateImportResult importResult =
            m_store->importSharePackage(singleData, effective, &importError);
        if (!importResult.ok || !importError.isEmpty()) {
            const bool rolledBack = rollbackStore();
            const QString detail = !importError.isEmpty()
                ? importError
                : (importResult.error.isEmpty() ? QStringLiteral("未知错误")
                                                : importResult.error);
            result.error = QStringLiteral("导入模板失败：%1%2")
                               .arg(detail,
                                    rolledBack ? QString()
                                               : QStringLiteral("（无法从磁盘回滚，请重启应用检查模板）"));
            result.ok = false;
            return result;
        }
        result.imported += importResult.imported;
        result.renamed += importResult.renamed;
        result.overwritten += importResult.overwritten;
        result.skipped += importResult.skipped;
        result.warnings.append(importResult.warnings);

        if (existsLocal && protectedConflict) {
            const QString label = category + QStringLiteral(" / ") + name;
            if (effective == TemplateImportConflictPolicy::Overwrite) {
                result.warnings.append(QStringLiteral("已覆盖受保护的本地模板：%1").arg(label));
            } else if (effective == TemplateImportConflictPolicy::Rename) {
                result.warnings.append(
                    QStringLiteral("本地模板受保护，新版本已重命名导入：%1").arg(label));
            } else {
                result.warnings.append(QStringLiteral("本地模板受保护，已跳过：%1").arg(label));
            }
        } else if (existsLocal && !isUpdate
                   && effective == TemplateImportConflictPolicy::Overwrite
                   && importResult.overwritten > 0) {
            result.warnings.append(
                QStringLiteral("已覆盖本地模板：%1 / %2").arg(category, name));
        }

        if (importResult.imported > 0) {
            const QVector<SnippetTemplate> after = m_store->all();
            SnippetTemplate added;
            if (findAddedTemplate(before, after, &added)) {
                MarketTemplateRef ref;
                ref.category = added.category;
                ref.name = added.name;
                ref.contentSha256 = sha256Hex(added.content.toUtf8());
                upsertTemplateRef(&recordTemplates, ref);
            }
        } else if (importResult.overwritten > 0) {
            MarketTemplateRef ref;
            ref.category = category;
            ref.name = name;
            ref.contentSha256 = sha256Hex(share.content.toUtf8());
            upsertTemplateRef(&recordTemplates, ref);
        }
    }

    if (!m_store->save()) {
        const bool rolledBack = rollbackStore();
        result.ok = false;
        result.error = rolledBack
            ? QStringLiteral("模板写入磁盘失败，已回滚内存中的导入结果")
            : QStringLiteral("模板写入磁盘失败，无法从磁盘回滚，请重启应用检查模板");
        return result;
    }

    MarketInstalledRecord newRecord;
    newRecord.packageId = item.id;
    newRecord.title = item.title;
    newRecord.version = item.version;
    newRecord.sha256 = packageSha;
    newRecord.source = item.remote ? item.remotePackageUrl : item.filePath;
    newRecord.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    newRecord.fromIndex = item.fromIndex;
    newRecord.templates = recordTemplates;

    const QHash<QString, MarketInstalledRecord> oldRecords = m_records;
    m_records.insert(item.id, newRecord);
    QString stateError;
    if (!saveState(&stateError)) {
        m_records = oldRecords;
        result.ok = false;
        result.stateSaved = false;
        result.error = QStringLiteral("模板已导入，但写入安装记录失败：%1").arg(stateError);
        annotateItems();
        emit itemsChanged();
        return result;
    }

    result.ok = true;
    result.stateSaved = true;
    if (item.remote) {
        for (MarketItem& current : m_items) {
            if (current.id == item.id) {
                current.cachedLocally = true;
                break;
            }
        }
    }
    annotateItems();
    emit stateChanged();
    emit itemsChanged();
    emit statusMessage(isUpdate
                           ? QStringLiteral("已更新模板包：%1（覆盖 %2，新增 %3，重命名 %4，跳过 %5）")
                                 .arg(item.title)
                                 .arg(result.overwritten)
                                 .arg(result.imported)
                                 .arg(result.renamed)
                                 .arg(result.skipped)
                           : QStringLiteral("已安装模板包：%1（新增 %2，重命名 %3，覆盖 %4，跳过 %5）")
                                 .arg(item.title)
                                 .arg(result.imported)
                                 .arg(result.renamed)
                                 .arg(result.overwritten)
                                 .arg(result.skipped));
    return result;
}

MarketOperationResult TemplateMarket::removeItem(const QString& itemId, bool removeTemplates)
{
    loadState();
    annotateItems();
    MarketOperationResult result;
    const auto recordIt = m_records.constFind(itemId);
    if (recordIt == m_records.constEnd()) {
        result.error = QStringLiteral("未找到安装记录：%1").arg(itemId);
        return result;
    }
    const MarketInstalledRecord record = recordIt.value();
    result.packageId = record.packageId;
    result.itemId = record.packageId;
    result.title = record.title;
    result.version = record.version;
    result.sha256 = record.sha256;

    int removed = 0;
    int kept = 0;
    if (removeTemplates && m_store) {
        bool storeChanged = false;
        for (const MarketTemplateRef& ref : record.templates) {
            QString targetId;
            QString localHash;
            const QVector<SnippetTemplate> all = m_store->all();
            for (const SnippetTemplate& entry : all) {
                if (entry.category == ref.category && entry.name == ref.name) {
                    targetId = entry.id;
                    localHash = sha256Hex(entry.content.toUtf8());
                    break;
                }
            }
            if (targetId.isEmpty()) {
                continue;
            }
            if (localHash == ref.contentSha256) {
                if (m_store->remove(targetId)) {
                    ++removed;
                    storeChanged = true;
                }
            } else {
                ++kept;
            }
        }
        if (storeChanged && !m_store->save()) {
            const bool rolledBack = m_store->load();
            result.error = rolledBack
                ? QStringLiteral("删除模板写入磁盘失败，已回滚内存中的模板")
                : QStringLiteral("删除模板写入磁盘失败，无法从磁盘回滚，请重启应用检查模板");
            return result;
        }
    }

    const QHash<QString, MarketInstalledRecord> oldRecords = m_records;
    m_records.remove(itemId);
    QString stateError;
    if (!saveState(&stateError)) {
        m_records = oldRecords;
        result.removedTemplates = removed;
        result.keptModifiedTemplates = kept;
        result.error = QStringLiteral("移除安装记录失败：%1").arg(stateError);
        return result;
    }

    result.ok = true;
    result.removedTemplates = removed;
    result.keptModifiedTemplates = kept;
    if (kept > 0) {
        result.warnings.append(QStringLiteral("已保留 %1 条本地修改的模板").arg(kept));
    }
    annotateItems();
    emit stateChanged();
    emit itemsChanged();
    emit statusMessage(QStringLiteral("已移除模板包：%1").arg(record.title));
    return result;
}

QVector<MarketInstalledRecord> TemplateMarket::installedRecords() const
{
    QVector<MarketInstalledRecord> records;
    QStringList ids = m_records.keys();
    std::sort(ids.begin(), ids.end());
    records.reserve(ids.size());
    for (const QString& id : ids) {
        records.append(m_records.value(id));
    }
    return records;
}

bool TemplateMarket::installedRecord(const QString& packageId, MarketInstalledRecord* out) const
{
    const auto it = m_records.constFind(packageId);
    if (it == m_records.constEnd()) {
        return false;
    }
    if (out) {
        *out = it.value();
    }
    return true;
}

bool TemplateMarket::reloadState()
{
    const bool ok = loadState();
    annotateItems();
    return ok;
}

} // namespace qingmo
