// QingMo - 离线模板分享集市核心（本地目录 / qingmo-market 索引 / 安装登记与保护）
#pragma once

#include "extensions/pluginmanifest.h"
#include "knowledge/templatestore.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include <memory>

namespace qingmo {

/** 集市索引与本地扫描上限（单一常量集中定义，测试锁定）。 */
namespace MarketLimits {
/** 索引 JSON 最大字节数。 */
constexpr int kMaxIndexBytes = 1024 * 1024;
/** 索引最多条目数。 */
constexpr int kMaxIndexItems = 500;
/** 本地目录最多扫描的 .qingmo-template 文件数。 */
constexpr int kMaxLocalScanFiles = 500;
/** 标题最大字符数。 */
constexpr int kMaxTitleChars = 120;
/** 作者最大字符数。 */
constexpr int kMaxAuthorChars = 80;
/** 许可标识最大字符数。 */
constexpr int kMaxLicenseChars = 40;
/** 分类最大字符数。 */
constexpr int kMaxCategoryChars = 60;
/** 摘要最大字符数。 */
constexpr int kMaxSummaryChars = 500;
/** 预览最大 UTF-8 字节数。 */
constexpr int kMaxPreviewBytes = 4096;
/** 标签数量上限。 */
constexpr int kMaxTags = 20;
/** 单个标签最大字符数。 */
constexpr int kMaxTagChars = 32;
/** 索引名称最大字符数。 */
constexpr int kMaxMarketNameChars = 120;
/** 路径最大字符数。 */
constexpr int kMaxPathChars = 256;
/** 远程模板包最大字节数（2 MiB，对齐 TemplateStore 分享包上限）。 */
constexpr int kMaxRemotePackageBytes = 2 * 1024 * 1024;
/** 远程请求默认超时（毫秒）。 */
constexpr int kRemoteTimeoutMs = 15000;
/** 远程重定向最大次数。 */
constexpr int kMaxRemoteRedirects = 3;
} // namespace MarketLimits

/** 当前集市来源类型。 */
enum class MarketSourceKind {
    /** 未选择来源。 */
    None,
    /** 本地目录扫描（*.qingmo-template）。 */
    LocalDirectory,
    /** 导入的 qingmo-market 索引 JSON。 */
    IndexFile,
    /** 在线 HTTPS（或测试模式 localhost HTTP）索引源；仅手动刷新。 */
    RemoteIndex
};

/** 集市列表状态过滤。 */
enum class MarketStateFilter {
    /** 全部条目。 */
    All,
    /** 已安装。 */
    Installed,
    /** 有可用更新。 */
    UpdateAvailable
};

/** 安装登记中的单条模板引用。 */
struct MarketTemplateRef {
    /** 分类。 */
    QString category;
    /** 最终名称（可能带重命名后缀）。 */
    QString name;
    /** 正文内容 SHA-256（UTF-8 字节）。 */
    QString contentSha256;
};

/** 集市列表条目（索引条目或本地扫描条目）。 */
struct MarketItem {
    /** 条目 ID（索引 id；本地扫描为文件 SHA-256 临时 ID）。 */
    QString id;
    /** 标题。 */
    QString title;
    /** 版本（索引 SemVer；本地扫描为 “—”。 */
    QString version;
    /** 作者（本地扫描为“未声明”）。 */
    QString author;
    /** 许可证（本地扫描为“未声明”）。 */
    QString license;
    /** 分类（本地扫描取首条模板分类）。 */
    QString category;
    /** 标签列表。 */
    QStringList tags;
    /** 摘要。 */
    QString summary;
    /** 预览纯文本（无索引声明时由首条模板正文截断生成）。 */
    QString preview;
    /** 索引内相对路径或本地扫描文件名。 */
    QString path;
    /** 解析后的包文件绝对路径。 */
    QString filePath;
    /** 包文件大小（字节；缺失/未知为 -1）。 */
    qint64 size = -1;
    /** 包文件 SHA-256（声明值或实际计算值；未知为空）。 */
    QString sha256;
    /** 包内模板数量。 */
    int templateCount = 0;
    /** 索引提供的参考安装量（未知为 -1）。 */
    qint64 installs = -1;
    /** 是否存在安装量参考信息。 */
    bool hasInstalls = false;
    /** 最低 QingMo 版本范围要求。 */
    QString minQingmoVersion;
    /** 是否来自 qingmo-market 索引。 */
    bool fromIndex = false;
    /** 是否来自远程在线索引（安装/更新时按需下载并校验包）。 */
    bool remote = false;
    /** 远程包绝对 URL（相对 path 已按索引 URL 解析；本地来源为空）。 */
    QString remotePackageUrl;
    /** 远程包是否已存在于本地缓存且基本校验通过（仅作展示/离线判断）。 */
    bool cachedLocally = false;
    /** 包内模板名称列表。 */
    QStringList templateNames;
    /** 包文件是否存在。 */
    bool fileExists = false;
    /** 大小/哈希/模板解析是否全部校验通过。 */
    bool verified = false;
    /** 是否不兼容当前 QingMo 版本。 */
    bool incompatible = false;
    /** 不兼容原因。 */
    QString incompatibilityReason;
    /** 是否已安装（market-state.json 中存在登记）。 */
    bool installed = false;
    /** 是否有可用更新。 */
    bool updateAvailable = false;
    /** 是否同版本但包哈希变化（需确认）。 */
    bool contentChanged = false;
    /** 许可提醒。 */
    QString licenseWarning;
    /** 禁用安装的原因（缺失/校验失败/模板无效等）。 */
    QString error;
};

/** 集市安装登记记录。 */
struct MarketInstalledRecord {
    /** 登记包 ID（索引 id；本地裸包为 sha256）。 */
    QString packageId;
    /** 标题。 */
    QString title;
    /** 版本。 */
    QString version;
    /** 安装时包 SHA-256。 */
    QString sha256;
    /** 来源（包文件绝对路径）。 */
    QString source;
    /** 安装时间（UTC ISO-8601 毫秒）。 */
    QString installedAt;
    /** 是否来自索引条目（本地裸包不支持更新）。 */
    bool fromIndex = false;
    /** 已应用模板的登记引用。 */
    QVector<MarketTemplateRef> templates;
};

/** 安装/更新前的冲突预检汇总。 */
struct MarketConflictSummary {
    /** 包内模板总数。 */
    int total = 0;
    /** 与本地无冲突可直接新增的数量。 */
    int added = 0;
    /** 与本地同分类同名冲突的数量。 */
    int conflicts = 0;
    /** 其中属于未拥有或已被本地修改（受保护）的数量。 */
    int protectedConflicts = 0;
    /** 冲突模板名称（“分类 / 名称”）。 */
    QStringList conflictNames;
    /** 受保护冲突模板名称。 */
    QStringList protectedNames;
};

/** 安装/更新/移除结果。 */
struct MarketOperationResult {
    /** 操作是否成功。 */
    bool ok = false;
    /** 失败原因（中文）。 */
    QString error;
    /** 登记包 ID。 */
    QString packageId;
    /** 条目 ID（同 packageId）。 */
    QString itemId;
    /** 标题。 */
    QString title;
    /** 版本。 */
    QString version;
    /** 包 SHA-256。 */
    QString sha256;
    /** 是否为更新操作。 */
    bool updated = false;
    /** 模板总数。 */
    int total = 0;
    /** 新增导入数（含重命名）。 */
    int imported = 0;
    /** 其中因冲突重命名的数量。 */
    int renamed = 0;
    /** 覆盖模板数量。 */
    int overwritten = 0;
    /** 跳过模板数量。 */
    int skipped = 0;
    /** 移除模板数量。 */
    int removedTemplates = 0;
    /** 因本地修改而保留的模板数量。 */
    int keptModifiedTemplates = 0;
    /** 过程提示（中文）。 */
    QStringList warnings;
    /** 安装登记是否成功写入磁盘。 */
    bool stateSaved = true;
};

/**
 * 离线模板集市核心。
 *
 * - 仅本地目录、导入的 qingmo-market 索引 JSON 与本地 .qingmo-template 包；不联网、无遥测、无脚本。
 * - 安装/更新默认冲突策略 Rename；Overwrite 必须显式传入 confirmOverwrite=true。
 * - 模板存储写盘失败时尝试 load() 从磁盘回滚内存并返回错误，不写入安装记录。
 * - market-state.json 使用 QSaveFile 原子写；损坏时容错为空登记。
 */
class TemplateMarket : public QObject
{
    Q_OBJECT

public:
    /**
     * 构造集市对象。
     * @param templateStore 模板存储；为空时内部创建并加载默认模板文件（UI 应传入主窗口实例）。
     * @param stateFilePath 状态文件；为空使用 `<AppConfigLocation>/market-state.json`。
     * @param parent Qt 父对象。
     */
    explicit TemplateMarket(TemplateStore* templateStore = nullptr,
                            const QString& stateFilePath = QString(),
                            QObject* parent = nullptr);
    /** 析构。 */
    ~TemplateMarket() override;

    /** 默认状态文件 `<AppConfigLocation>/market-state.json`。 */
    static QString defaultStateFilePath();
    /** 默认模板存储文件 `<AppConfigLocation>/templates.json`。 */
    static QString defaultTemplateStorePath();

    /** 状态文件路径。 */
    QString stateFilePath() const;
    /** 模板存储指针。 */
    TemplateStore* templateStore() const;

    /**
     * 扫描本地目录内的 *.qingmo-template 文件（≤500 个）。
     * 坏文件跳过并在 sourceWarnings() 给出“已跳过 N 个无效包”；失败时保留原来源。
     */
    bool loadLocalDirectory(const QString& dirPath, QString* error = nullptr);
    /**
     * 导入 qingmo-market 索引 JSON（≤1 MiB、≤500 项；严格校验，非法项整份拒绝）。
     * 缺包条目保留并标记 error；大小/哈希/模板解析失败标记条目错误并禁用安装。
     * 失败时保留原来源，项数据不部分提交。
     */
    bool importIndexFile(const QString& indexPath, QString* error = nullptr);
    /**
     * 从远程来源加载 qingmo-market 索引（仅手动调用，不会自动联网）。
     *
     * - 仅允许 https；测试模式（allowInsecureLocalhostForTesting）额外允许
     *   http://127.0.0.1 与 http://localhost。
     * - 超时 15 秒（可配置）、最多 3 次同源重定向、索引 ≤1 MiB。
     * - 成功后写入离线缓存（index.json + 元数据）并切换到 RemoteIndex 来源。
     * - 网络失败且存在匹配 URL 的有效离线缓存时载入缓存并返回 false（error 说明原因，
     *   isRemoteOfflineCache() 为 true）；无缓存时保留原来源并返回 false。
     * - 仅对当前 URL 手动请求；不携带 Cookie/账号信息，User-Agent 仅 QingMo/<版本>。
     */
    bool loadRemoteIndex(const QUrl& url, QString* error = nullptr);
    /** 仅从离线缓存加载远程索引（不发起网络请求）；缓存缺失或损坏时返回 false。 */
    bool loadCachedRemoteIndex(const QUrl& url, QString* error = nullptr);
    /** 清除本地远程索引与包缓存；不删除安装登记与已导入模板。 */
    bool clearRemoteCache(QString* error = nullptr);
    /** 重新读取状态并按当前来源刷新条目；未选择来源时仅重载状态。 */
    bool refresh(QString* error = nullptr);
    /** 清空当前来源与条目。 */
    void clearSource();

    /** 当前来源类型。 */
    MarketSourceKind sourceKind() const;
    /** 当前来源路径（本地目录绝对路径、索引文件绝对路径或远程索引 URL）。 */
    QString sourcePath() const;
    /** 当前来源展示名（索引 name 字段或目录/索引文件名）。 */
    QString sourceName() const;
    /** 最近一次来源扫描的提示（如坏包跳过数量、缺少 sha256 警告）。 */
    QStringList sourceWarnings() const;
    /** 当前远程来源是否由离线缓存回退载入。 */
    bool isRemoteOfflineCache() const;
    /** 当前远程来源索引获取时间（UTC ISO-8601；非远程/未知为空）。 */
    QString remoteFetchedAt() const;
    /** 远程索引缓存目录（默认 `<AppConfigLocation>/market-cache`）。 */
    QString cacheDirectory() const;
    /** 设置远程缓存目录（测试/集成可注入隔离目录）。 */
    void setCacheDirectory(const QString& dirPath);
    /** 默认远程缓存目录 `<AppConfigLocation>/market-cache`。 */
    static QString defaultCacheDirectory();
    /** 是否允许测试用的 localhost HTTP 地址（生产 UI 必须保持 false）。 */
    bool allowInsecureLocalhostForTesting() const;
    /** 设置测试模式下是否允许 http://127.0.0.1 / http://localhost（默认 false）。 */
    void setAllowInsecureLocalhostForTesting(bool allow);
    /** 远程请求超时（毫秒，默认 15000）。 */
    int remoteTimeoutMs() const;
    /** 设置远程请求超时（毫秒，测试可缩短；<=0 忽略）。 */
    void setRemoteTimeoutMs(int timeoutMs);
    /**
     * 校验远程 URL：仅 https（测试模式额外允许本机 HTTP），拒绝 userinfo/未知协议。
     * @param url 待校验地址。
     * @param allowInsecureLocalhost 是否允许本机 HTTP（仅测试）。
     * @param error 失败原因（中文）。
     */
    static bool validateRemoteUrl(const QUrl& url, bool allowInsecureLocalhost,
                                  QString* error = nullptr);
    /**
     * 条目包是否已有本地可用副本（本地来源：fileExists；远程来源：离线缓存可读且校验通过）。
     * 不发起网络请求。
     */
    bool itemPackageCached(const QString& itemId) const;

    /** 当前全部条目。 */
    const QVector<MarketItem>& items() const;
    /** 按 ID 查找条目副本。 */
    bool item(const QString& itemId, MarketItem* out) const;
    /** 读取条目包原始字节（有界并复核存在性/大小/哈希）。 */
    bool itemPackageData(const QString& itemId, QByteArray* out, QString* error = nullptr) const;
    /** 解析条目模板分享包（复用 TemplateStore::parseSharePackage）。 */
    bool parseItemPackage(const QString& itemId, TemplateSharePackage* out,
                          QString* error = nullptr) const;

    /** 关键词搜索（标题/作者/标签/分类/摘要/模板名/ID，忽略大小写）。 */
    QVector<MarketItem> search(const QString& query) const;
    /** 组合过滤：关键词 + 分类（空或“全部”表示不过滤）+ 安装状态。 */
    QVector<MarketItem> filtered(const QString& query = QString(),
                                 const QString& category = QString(),
                                 MarketStateFilter state = MarketStateFilter::All) const;
    /** 当前条目去重排序后的分类列表。 */
    QStringList categories() const;
    /** 当前条目去重排序后的标签列表。 */
    QStringList tags() const;

    /** 预检条目模板与本地 TemplateStore 的冲突（不修改存储）。 */
    MarketConflictSummary previewConflicts(const QString& itemId, QString* error = nullptr) const;

    /**
     * 安装条目（仅未安装条目）。
     * @param policy 冲突策略，默认 Rename；Overwrite 必须 confirmOverwrite=true。
     * @param confirmOverwrite 显式确认覆盖本地同名模板。
     */
    MarketOperationResult installItem(const QString& itemId,
                                      TemplateImportConflictPolicy policy =
                                          TemplateImportConflictPolicy::Rename,
                                      bool confirmOverwrite = false);
    /**
     * 更新已安装的索引条目。
     * 未修改的已登记模板原地覆盖；被修改/非本包拥有的同名模板默认 Skip/Rename 保护，
     * 仅 policy=Overwrite 且 confirmOverwrite=true 时允许覆盖并给出警告。
     */
    MarketOperationResult updateItem(const QString& itemId,
                                     TemplateImportConflictPolicy policy =
                                         TemplateImportConflictPolicy::Rename,
                                     bool confirmOverwrite = false);
    /**
     * 移除安装登记；removeTemplates=true 时仅删除未修改（哈希一致）的登记模板并保留本地修改。
     */
    MarketOperationResult removeItem(const QString& itemId, bool removeTemplates = true);

    /** 全部安装登记记录。 */
    QVector<MarketInstalledRecord> installedRecords() const;
    /** 按包 ID 取安装登记。 */
    bool installedRecord(const QString& packageId, MarketInstalledRecord* out) const;
    /** 从磁盘重新加载 market-state.json（损坏容错为空），并刷新条目安装状态。 */
    bool reloadState();

signals:
    /** 当前来源或条目列表变化。 */
    void itemsChanged();
    /** 安装登记变化。 */
    void stateChanged();
    /** 状态栏提示文本。 */
    void statusMessage(const QString& message);

private:
    /** 应用安装/更新结果并写入登记；内部共用。 */
    MarketOperationResult applyItem(const MarketItem& item, bool isUpdate,
                                    TemplateImportConflictPolicy policy, bool confirmOverwrite);
    /** 根据 m_records 更新条目 installed/updateAvailable/contentChanged。 */
    void annotateItems();
    /** 读取并解析索引文件到临时条目集合。 */
    bool parseIndexFile(const QString& indexPath, QString* error,
                        MarketSourceKind* kind, QString* outSourcePath, QString* outSourceName,
                        QVector<MarketItem>* outItems) const;
    /** 保存 market-state.json（QSaveFile 原子写）。 */
    bool saveState(QString* error = nullptr) const;
    /** 加载 market-state.json（损坏容错）；成功解析有效文件返回 true。 */
    bool loadState();

    /** 远程索引缓存内容（含元数据）。 */
    struct CachedIndex {
        /** index.json 字节。 */
        QByteArray bytes;
        /** 请求的索引 URL。 */
        QUrl requestedUrl;
        /** 实际生效 URL（考虑同源重定向）。 */
        QUrl effectiveUrl;
        /** 获取时间（UTC ISO-8601）。 */
        QString fetchedAt;
        /** ETag 响应头。 */
        QString etag;
        /** Last-Modified 响应头。 */
        QString lastModified;
    };

    /** 远程索引共用实现：useNetwork=true 联网（失败回退缓存），false 仅读缓存。 */
    bool loadRemoteIndexInternal(const QUrl& url, bool useNetwork, QString* error);
    /** 解析远程索引 JSON 字节为条目（复用 qingmo-market 字段与上限校验）。 */
    bool parseRemoteIndexBytes(const QByteArray& bytes, const QUrl& indexUrl,
                               QString* error, QVector<MarketItem>* outItems,
                               QString* outSourceName, QStringList* outWarnings) const;
    /** 带超时/大小上限/同源重定向限制的同步 HTTP(S) GET。 */
    bool fetchRemoteBytes(const QUrl& url, qint64 maxBytes, QByteArray* out, QUrl* finalUrl,
                          QString* etag, QString* lastModified, QString* error) const;
    /** 读取离线缓存索引（校验元数据、大小与 SHA-256，不解析 JSON）。 */
    bool readIndexCache(const QUrl& url, CachedIndex* out, QString* error) const;
    /** 写入离线缓存索引与元数据（QSaveFile 原子写）。 */
    bool writeIndexCache(const CachedIndex& cache, QString* error) const;
    /** 远程条目对应的缓存包路径。 */
    QString remoteCachePackagePath(const MarketItem& item) const;
    /** 仅从本地缓存读取并校验远程条目包（不联网）。 */
    bool readRemoteCachedPackage(const MarketItem& item, QByteArray* out,
                                 QString* error) const;
    /**
     * 取得远程条目包字节：优先有效缓存，否则联网下载并校验 size/sha256/模板格式，
     * 成功后写入包缓存。warnings 输出离线缓存/缺少哈希等提示。
     */
    bool resolveRemotePackage(const MarketItem& item, QByteArray* out, bool* usedCache,
                              QStringList* warnings, QString* error) const;

    /** 模板存储指针（可能指向 m_ownedStore）。 */
    TemplateStore* m_store = nullptr;
    /** 未注入模板存储时内部持有的默认存储。 */
    std::unique_ptr<TemplateStore> m_ownedStore;
    /** 状态文件路径。 */
    QString m_stateFile;
    /** 远程缓存目录。 */
    QString m_cacheDir;
    /** 当前来源类型。 */
    MarketSourceKind m_sourceKind = MarketSourceKind::None;
    /** 当前来源路径。 */
    QString m_sourcePath;
    /** 当前来源展示名。 */
    QString m_sourceName;
    /** 最近一次扫描提示。 */
    QStringList m_sourceWarnings;
    /** 当前远程来源是否离线缓存回退。 */
    bool m_remoteOfflineCache = false;
    /** 当前远程来源索引获取时间（UTC ISO-8601）。 */
    QString m_remoteFetchedAt;
    /** 测试开关：允许本机 HTTP 地址（生产必须为 false）。 */
    bool m_allowInsecureLocalhost = false;
    /** 远程请求超时（毫秒）。 */
    int m_remoteTimeoutMs = MarketLimits::kRemoteTimeoutMs;
    /** 当前条目列表。 */
    QVector<MarketItem> m_items;
    /** 安装登记（packageId -> 记录）。 */
    QHash<QString, MarketInstalledRecord> m_records;
};

} // namespace qingmo
