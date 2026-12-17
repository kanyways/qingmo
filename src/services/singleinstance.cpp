// QingMo - 单实例转发服务实现
#include "services/singleinstance.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSet>

namespace qingmo {

namespace {

/** 客户端连接主实例超时（毫秒）。 */
constexpr int kConnectTimeoutMs = 800;

/** 等待数据写入本地套接字超时（毫秒）。 */
constexpr int kWriteTimeoutMs = 1500;

/** 探测存活主实例的连接超时（毫秒）。 */
constexpr int kProbeTimeoutMs = 300;

/**
 * 按协议上限把路径列表切分为若干消息块。
 * 同时受文件数与编码后字节数限制（大路径经 JSON 转义后可能变长）。
 */
QList<QStringList> packChunks(const QStringList& files)
{
    QList<QStringList> chunks;
    if (files.isEmpty()) {
        return chunks;
    }
    QStringList current;
    for (const QString& path : files) {
        if (current.size() >= SingleInstance::kMaxFilesPerMessage) {
            chunks.append(current);
            current.clear();
        }
        current.append(path);
        if (SingleInstance::encodeMessage(current).size() > SingleInstance::kMaxMessageBytes) {
            current.removeLast();
            if (!current.isEmpty()) {
                chunks.append(current);
                current.clear();
            }
            // 单个路径编码后仍不超限才单独成块；确实超限的路径直接丢弃
            if (SingleInstance::encodeMessage(QStringList{path}).size()
                <= SingleInstance::kMaxMessageBytes) {
                current.append(path);
            }
        }
    }
    if (!current.isEmpty()) {
        chunks.append(current);
    }
    return chunks;
}

} // namespace

SingleInstance::SingleInstance(const QString& key, QObject* parent)
    : QObject(parent)
    , socketName_(socketNameForKey(key))
{
}

SingleInstance::~SingleInstance()
{
    closeServer();
}

QString SingleInstance::defaultSocketKey()
{
    const QByteArray override = qgetenv("QINGMO_SINGLE_INSTANCE_KEY");
    if (!override.isEmpty()) {
        return QString::fromUtf8(override);
    }
    QString user = qEnvironmentVariable("USER");
    if (user.isEmpty()) {
        user = qEnvironmentVariable("USERNAME");
    }
    if (user.isEmpty()) {
        user = qEnvironmentVariable("LOGNAME");
    }
    if (user.isEmpty()) {
        user = QStringLiteral("user");
    }
    return QStringLiteral("qingmo-single-") + user;
}

QString SingleInstance::socketNameForKey(const QString& key)
{
    const QString raw = key.trimmed().isEmpty() ? defaultSocketKey() : key.trimmed();
    QString sanitized;
    sanitized.reserve(qMin(raw.size(), kMaxSocketNameLength));
    for (const QChar ch : raw) {
        if (sanitized.size() >= kMaxSocketNameLength) {
            break;
        }
        const ushort u = ch.unicode();
        const bool safe = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')
                          || (u >= '0' && u <= '9') || u == '.' || u == '_' || u == '-';
        sanitized.append(safe ? ch : QChar('_'));
    }
    if (sanitized.isEmpty()) {
        sanitized = QStringLiteral("qingmo-single");
    }
    return sanitized;
}

QStringList SingleInstance::normalizePaths(const QStringList& paths)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString& raw : paths) {
        if (raw.isEmpty()) {
            continue;
        }
        const QString cleaned = QDir::cleanPath(QFileInfo(raw).absoluteFilePath());
        if (cleaned.isEmpty() || cleaned.toUtf8().size() > kMaxPathBytes) {
            continue;
        }
        if (seen.contains(cleaned)) {
            continue;
        }
        seen.insert(cleaned);
        result.append(cleaned);
    }
    return result;
}

QByteArray SingleInstance::encodeMessage(const QStringList& files)
{
    QJsonArray array;
    for (const QString& path : files) {
        array.append(path);
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("files"), array);
    QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    payload.append('\n');
    return payload;
}

bool SingleInstance::decodeMessage(const QByteArray& line, QStringList* files)
{
    if (line.size() > kMaxMessageBytes) {
        return false;
    }
    QByteArray trimmed = line;
    while (trimmed.endsWith('\n') || trimmed.endsWith('\r')) {
        trimmed.chop(1);
    }
    if (trimmed.trimmed().isEmpty()) {
        return false;
    }
    QJsonParseError parseError{};
    parseError.error = QJsonParseError::NoError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonValue value = doc.object().value(QStringLiteral("files"));
    if (!value.isArray()) {
        return false;
    }
    const QJsonArray array = value.toArray();
    if (array.size() > kMaxFilesPerMessage) {
        return false;
    }
    QStringList parsed;
    parsed.reserve(array.size());
    for (const QJsonValue& item : array) {
        if (!item.isString()) {
            return false;
        }
        const QString path = item.toString();
        if (path.isEmpty() || path.contains(QChar('\0'))
            || path.toUtf8().size() > kMaxPathBytes) {
            return false;
        }
        parsed.append(path);
    }
    if (files) {
        *files = parsed;
    }
    return true;
}

bool SingleInstance::canConnect(const QString& name)
{
    QLocalSocket probe;
    probe.connectToServer(name);
    if (!probe.waitForConnected(kProbeTimeoutMs)) {
        return false;
    }
    probe.abort();
    return true;
}

bool SingleInstance::notifyPrimary(const QStringList& files, QString* errorMessage)
{
    const QStringList normalized = normalizePaths(files);
    QList<QStringList> chunks = packChunks(normalized);
    QByteArray payload;
    if (chunks.isEmpty()) {
        // 无文件（含全部无效/超长路径）时仍发送空列表消息，用于激活已有窗口
        payload = encodeMessage(QStringList());
    } else {
        for (const QStringList& chunk : chunks) {
            payload.append(encodeMessage(chunk));
        }
    }

    QLocalSocket socket;
    socket.connectToServer(socketName_);
    if (!socket.waitForConnected(kConnectTimeoutMs)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("无法连接主实例：") + socket.errorString();
        }
        return false;
    }
    const qint64 written = socket.write(payload);
    if (written != payload.size()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("转发数据写出失败：") + socket.errorString();
        }
        socket.abort();
        return false;
    }
    while (socket.bytesToWrite() > 0) {
        if (!socket.waitForBytesWritten(kWriteTimeoutMs)) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("转发数据写出超时：") + socket.errorString();
            }
            socket.abort();
            return false;
        }
    }
    socket.flush();
    // 数据已写入本地套接字，关闭连接让主实例收到 EOF 并处理
    socket.disconnectFromServer();
    return true;
}

bool SingleInstance::startServer(QString* errorMessage)
{
    if (server_ && server_->isListening()) {
        return true;
    }
    closeServer();

    // 先探测是否已有存活主实例；有则让调用方走转发或降级逻辑
    if (canConnect(socketName_)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("已有运行中的实例");
        }
        return false;
    }

    // 清理崩溃残留的陈旧 socket 文件/命名管道
    QLocalServer::removeServer(socketName_);
    auto* server = new QLocalServer(this);
#ifdef Q_OS_UNIX
    // 仅当前用户可连接，避免同机其他用户向编辑器注入任意路径
    server->setSocketOptions(QLocalServer::UserAccessOption);
#endif
    if (!server->listen(socketName_)) {
        // 可能与另一实例竞态：再探测一次；仍无存活实例则清理后重试一次
        if (canConnect(socketName_)) {
            delete server;
            if (errorMessage) {
                *errorMessage = QStringLiteral("已有运行中的实例");
            }
            return false;
        }
        QLocalServer::removeServer(socketName_);
        if (!server->listen(socketName_)) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("本地服务启动失败：") + server->errorString();
            }
            delete server;
            return false;
        }
    }
    server_ = server;
    connect(server_, &QLocalServer::newConnection, this, &SingleInstance::onNewConnection);
    return true;
}

bool SingleInstance::isListening() const
{
    return server_ && server_->isListening();
}

QString SingleInstance::socketName() const
{
    return socketName_;
}

void SingleInstance::closeServer()
{
    if (!server_) {
        return;
    }
    const bool wasListening = server_->isListening();
    server_->close();
    delete server_;
    server_ = nullptr;
    buffers_.clear();
    if (wasListening) {
        QLocalServer::removeServer(socketName_);
    }
}

void SingleInstance::onNewConnection()
{
    if (!server_) {
        return;
    }
    while (QLocalSocket* socket = server_->nextPendingConnection()) {
        buffers_.insert(socket, QByteArray());
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() {
            onClientReadyRead(socket);
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket]() {
            onClientDisconnected(socket);
        });
        connect(socket, &QLocalSocket::errorOccurred, this,
                [this, socket](QLocalSocket::LocalSocketError) {
                    if (socket->state() == QLocalSocket::UnconnectedState) {
                        onClientDisconnected(socket);
                    }
                });
        if (socket->bytesAvailable() > 0) {
            onClientReadyRead(socket);
        }
    }
}

void SingleInstance::onClientReadyRead(QLocalSocket* socket)
{
    auto it = buffers_.find(socket);
    if (it == buffers_.end()) {
        return;
    }
    it.value().append(socket->readAll());
    // 未见换行且缓冲已超上限：恶意或异常超长消息，直接断开
    if (it.value().size() > kMaxMessageBytes && !it.value().contains('\n')) {
        dropClient(socket);
        return;
    }
    if (!drainBuffer(socket)) {
        dropClient(socket);
    }
}

bool SingleInstance::drainBuffer(QLocalSocket* socket)
{
    auto it = buffers_.find(socket);
    if (it == buffers_.end()) {
        return true;
    }
    QByteArray& buffer = it.value();
    QList<QStringList> messages;
    int start = 0;
    for (;;) {
        const int newline = buffer.indexOf('\n', start);
        if (newline < 0) {
            break;
        }
        const int lineLength = newline - start;
        if (lineLength > kMaxMessageBytes) {
            return false;
        }
        const QByteArray line = buffer.mid(start, lineLength);
        start = newline + 1;
        QStringList files;
        if (decodeMessage(line, &files)) {
            messages.append(files);
        }
        // 非法行忽略，继续尝试后续行
    }
    if (start > 0) {
        buffer.remove(0, start);
    }
    if (buffer.size() > kMaxMessageBytes) {
        return false;
    }
    // 先释放对缓冲区的引用再发信号，避免接收方处理事件时重入修改哈希表
    for (const QStringList& files : messages) {
        emit filesReceived(files);
    }
    return true;
}

void SingleInstance::onClientDisconnected(QLocalSocket* socket)
{
    if (!socket || !buffers_.contains(socket)) {
        return;
    }
    const QByteArray pending = buffers_.take(socket);
    if (!pending.isEmpty() && pending.size() <= kMaxMessageBytes) {
        QStringList files;
        if (decodeMessage(pending, &files)) {
            emit filesReceived(files);
        }
    }
    socket->disconnect(this);
    socket->deleteLater();
}

void SingleInstance::dropClient(QLocalSocket* socket)
{
    if (!socket) {
        return;
    }
    buffers_.remove(socket);
    socket->disconnect(this);
    socket->abort();
    socket->deleteLater();
}

} // namespace qingmo
