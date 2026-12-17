// QingMo - 单实例转发服务（QLocalServer/QLocalSocket + 逐行 JSON 协议）
#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

class QLocalServer;
class QLocalSocket;

namespace qingmo {

/**
 * 单实例转发服务。
 *
 * 启动流程：
 * 1. 新进程构造 SingleInstance 后先调用 notifyPrimary(files)：
 *    若已有主实例，则把待打开文件（规范化为绝对路径）转发过去并返回 true，
 *    调用方直接退出（退出码 0）；files 为空表示仅请求激活已有窗口。
 * 2. 没有主实例时调用 startServer()：成功后监听本地套接字，
 *    每收到一条合法消息就 emit filesReceived(files)（files 可为空）。
 *
 * 协议（UTF-8，每行一条 JSON，以 \n 分帧）：
 *   {"files":["/abs/a.md","/abs/b.md"]}
 * 单条消息不超过 kMaxMessageBytes，最多 kMaxFilesPerMessage 个路径，
 * 单个路径 UTF-8 长度不超过 kMaxPathBytes；非法或超限消息被丢弃，
 * 连接缓冲超过上限时直接断开，防止恶意超大消息占满内存。
 * 同一连接可发送多行；文件过多时客户端自动按上限分块。
 *
 * socket 名：默认 qingmo-single-<用户名>，环境变量 QINGMO_SINGLE_INSTANCE_KEY
 * 可覆盖（便于测试或多配置隔离）；构造时也可显式传入 key。
 * 非法字符统一替换为 '_' 并截断，避免路径穿越或 Unix 套接字路径过长。
 */
class SingleInstance : public QObject
{
    Q_OBJECT

public:
    /** 单条协议消息字节上限（64 KiB）。 */
    static constexpr int kMaxMessageBytes = 64 * 1024;
    /** 单条消息最多携带的文件数。 */
    static constexpr int kMaxFilesPerMessage = 256;
    /** 单个路径 UTF-8 字节上限。 */
    static constexpr int kMaxPathBytes = 4096;
    /** socket 名最大长度，避免 Unix 套接字路径超过系统上限。 */
    static constexpr int kMaxSocketNameLength = 80;

    /**
     * 构造服务对象（构造时即确定 socket 名，环境变量覆盖也在此时读取）。
     * @param key 隔离键；为空时使用 defaultSocketKey()
     * @param parent QObject 父对象
     */
    explicit SingleInstance(const QString& key = QString(), QObject* parent = nullptr);

    /** 关闭本地服务并清理本实例创建的 socket 文件。 */
    ~SingleInstance() override;

    /** 返回默认隔离键（环境变量 QINGMO_SINGLE_INSTANCE_KEY 优先）。 */
    static QString defaultSocketKey();

    /** 将隔离键规范化为合法 socket 名（保留字母数字与 ._-，其余替换为 _，并截断）。 */
    static QString socketNameForKey(const QString& key);

    /** 将命令行路径规范化为去重后的绝对路径列表（空项与超长项跳过，保持原顺序）。 */
    static QStringList normalizePaths(const QStringList& paths);

    /** 编码单条协议消息（带结尾换行符）。 */
    static QByteArray encodeMessage(const QStringList& files);

    /**
     * 解码单条协议消息（允许带结尾 \r/\n）。
     * @param line 一行 UTF-8 数据
     * @param files 输出路径列表（仅成功时写入，可为 nullptr）
     * @return 格式合法且未超限返回 true；空行、非法 JSON、超限均返回 false
     */
    static bool decodeMessage(const QByteArray& line, QStringList* files);

    /**
     * 尝试把待打开文件转发给已有主实例。
     * @param files 文件路径（相对路径会转为绝对路径；为空表示仅激活窗口）
     * @param errorMessage 可选错误信息
     * @return 主实例已接收并完成写出返回 true；无主实例或转发失败返回 false
     */
    bool notifyPrimary(const QStringList& files, QString* errorMessage = nullptr);

    /**
     * 作为主实例启动本地服务。
     * 已有存活主实例返回 false；陈旧 socket 会被清理后重试；
     * 监听失败返回 false，调用方应降级为普通模式继续运行，不得崩溃。
     * @param errorMessage 可选错误信息
     * @return 本对象正在监听返回 true
     */
    bool startServer(QString* errorMessage = nullptr);

    /** 本对象是否正在监听。 */
    bool isListening() const;

    /** 当前使用的 socket 名。 */
    QString socketName() const;

signals:
    /**
     * 收到主实例转发请求。
     * @param files 绝对路径列表；可为空（仅请求激活窗口）
     */
    void filesReceived(const QStringList& files);

private:
    /** 探测指定 socket 名是否有存活服务可连接（区分陈旧 socket 与运行中实例）。 */
    static bool canConnect(const QString& name);

    /** 处理新连接：绑定 readyRead / disconnected / errorOccurred。 */
    void onNewConnection();

    /** 读取指定连接的数据并交给 drainBuffer 解析。 */
    void onClientReadyRead(QLocalSocket* socket);

    /** 连接断开：容错处理残余无换行消息并清理缓冲。 */
    void onClientDisconnected(QLocalSocket* socket);

    /** 从缓冲区切出完整行并分发；返回 false 表示消息/缓冲超限，应断开连接。 */
    bool drainBuffer(QLocalSocket* socket);

    /** 断开并清理指定连接（不处理残余数据）。 */
    void dropClient(QLocalSocket* socket);

    /** 关闭服务并清理 socket 文件。 */
    void closeServer();

    /** 本地服务；startServer 成功后非空。 */
    QLocalServer* server_ = nullptr;

    /** 当前使用的 socket 名（构造时确定）。 */
    QString socketName_;

    /** 每个客户端连接的未完整行缓冲。 */
    QHash<QLocalSocket*, QByteArray> buffers_;
};

} // namespace qingmo
