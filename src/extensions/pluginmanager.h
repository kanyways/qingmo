// QingMo - 声明式插件管理器（发现 / 安装 / 启用 / 禁用 / 卸载 / 状态持久化）
#pragma once

#include "extensions/pluginmanifest.h"
#include "knowledge/templatestore.h"
#include "theme.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>

namespace qingmo {

/** 插件来源。 */
enum class PluginSource {
    /** 应用内置只读目录。 */
    Builtin,
    /** 用户配置目录下的可写插件目录。 */
    User
};

/** 插件生命周期状态。 */
enum class PluginStatus {
    /** 已发现但未启用（第三方默认）；或被策略禁用（policyDisabled=true）。 */
    Disabled,
    /** 已启用并加载贡献。 */
    Enabled,
    /** apiVersion / qingmoVersion 不兼容。 */
    Incompatible,
    /** manifest 或资源校验失败。 */
    Invalid,
    /** 重复 ID 被忽略。 */
    Conflict,
    /** 启用后插件目录被外部移除。 */
    Missing
};

/** 插件来源的中文名称。 */
QString pluginSourceName(PluginSource source);
/** 插件状态的中文名称。 */
QString pluginStatusName(PluginStatus status);

/** 已发现或已登记的插件条目。 */
struct PluginEntry {
    /** manifest 中的 ID；无效包回退为目录名（此时 idFromManifest=false）。 */
    QString id;
    /** id 是否来自合法 manifest。 */
    bool idFromManifest = false;
    /** 展示名称；无效包回退为目录名。 */
    QString name;
    /** 版本号。 */
    QString version;
    /** 作者。 */
    QString author;
    /** 许可证标识。 */
    QString license;
    /** 说明。 */
    QString description;
    /** 来源（内置/用户）。 */
    PluginSource source = PluginSource::User;
    /** 插件目录（或用户目录下预期目录）的绝对路径。 */
    QString sourcePath;
    /** 当前状态。 */
    PluginStatus status = PluginStatus::Invalid;
    /** 是否命中策略禁用列表 disabledIds。 */
    bool policyDisabled = false;
    /** 状态原因/错误信息（中文，可复制）。 */
    QString error;
    /** 许可提醒。 */
    QString licenseWarning;
    /** 包内容 SHA-256（无效包为空）。 */
    QString sha256;
    /** 已校验的 manifest（无效包为空）。 */
    PluginManifest manifest;
};

/** 已启用插件的可执行命令。 */
struct ActivePluginCommand {
    /** 所属插件 ID。 */
    QString pluginId;
    /** 所属插件展示名称。 */
    QString pluginName;
    /** 命令 ID。 */
    QString commandId;
    /** 命令标题。 */
    QString title;
    /** 命令说明。 */
    QString description;
    /** 动作定义。 */
    PluginCommandAction action;
    /** 菜单 Action 统一 objectName：PluginAction:<pluginId>:<commandId>。 */
    QString objectName() const
    {
        return QStringLiteral("PluginAction:%1:%2").arg(pluginId, commandId);
    }
};

/** 插件包检查结果（安装前确认 UI 使用，不写入任何文件）。 */
struct PluginPackagePreview {
    /** 包是否通过加载与模板校验。 */
    bool ok = false;
    /** 失败原因（中文）；兼容性不满足时 ok 仍为 true，见 compatible。 */
    QString error;
    /** 来源路径（目录或单文件绝对路径）。 */
    QString sourcePath;
    /** 是否目录包。 */
    bool isDirectory = false;
    /** 已校验的 manifest。 */
    PluginManifest manifest;
    /** 包内容 SHA-256。 */
    QString sha256;
    /** 是否兼容当前应用版本。 */
    bool compatible = true;
    /** 不兼容原因。 */
    QString incompatibilityReason;
    /** 包内模板总数（所有模板文件合计）。 */
    int templateCount = 0;
    /** 包内模板名称列表。 */
    QStringList templateNames;
    /** 与当前 TemplateStore 同分类同名的模板数量（仅预检，不修改存储）。 */
    int conflictingTemplateCount = 0;
    /** 与当前 TemplateStore 冲突的模板名称列表（“分类 / 名称”）。 */
    QStringList conflictingTemplateNames;
    /** 命令数量。 */
    int commandCount = 0;
    /** 主题贡献数量（Phase 2）。 */
    int themeCount = 0;
    /** 导出样式条目数量（Phase 2）。 */
    int exportStyleCount = 0;
    /** 导出样式 CSS 总字节数（Phase 2，清洗前）。 */
    int exportStyleBytes = 0;
    /** 权限协议名列表（templates / commands / exportStyles / themes）。 */
    QStringList permissionNames;
    /** 目标用户目录是否已存在同 ID 插件。 */
    bool alreadyInstalled = false;
    /** 已安装版本且新版本更高时为 true。 */
    bool upgrade = false;
    /** 已安装版本（可解析时非空）。 */
    QString installedVersion;
};

/** 插件安装结果。 */
struct PluginInstallResult {
    /** 是否安装成功。 */
    bool ok = false;
    /** 失败原因（中文）。 */
    QString error;
    /** 插件 ID。 */
    QString pluginId;
    /** 安装后的用户插件目录绝对路径。 */
    QString installedPath;
    /** 是否为升级安装。 */
    bool upgraded = false;
    /** 安装后当前是否处于启用状态。 */
    bool enabled = false;
    /** 包内容 SHA-256。 */
    QString sha256;
    /** 安装并启用时导入的模板总数。 */
    int total = 0;
    /** 新增导入模板数（含重命名）。 */
    int imported = 0;
    /** 其中因冲突重命名的数量。 */
    int renamed = 0;
    /** 覆盖模板数量。 */
    int overwritten = 0;
    /** 跳过模板数量。 */
    int skipped = 0;
    /** 模板导入提示。 */
    QStringList warnings;
};

/**
 * 声明式插件管理器。
 *
 * - 内置目录只读、默认启用；用户目录可写、新装第三方插件默认禁用。
 * - 相同 ID 内置优先，用户重复包标 Conflict；策略禁用列表 disabledIds 优先于一切发现。
 * - 状态文件 plugin-state.json 使用 QSaveFile 原子写；损坏时容错为空状态。
 * - 启用插件时按冲突策略导入模板贡献并立即 save()，写盘失败尝试 load() 回滚。
 */
class PluginManager : public QObject
{
    Q_OBJECT

public:
    /**
     * 构造插件管理器。
     * @param templateStore 模板存储；为空时内部创建并加载默认模板文件（UI 应传入主窗口实例）。
     * @param builtinDir 内置插件目录；为空使用默认 `<应用目录>/qingmo-plugins`。
     * @param userDir 用户插件目录；为空使用 `<AppConfigLocation>/plugins`。
     * @param stateFilePath 状态文件；为空使用 `<AppConfigLocation>/plugin-state.json`。
     * @param parent Qt 父对象。
     */
    explicit PluginManager(TemplateStore* templateStore = nullptr,
                           const QString& builtinDir = QString(),
                           const QString& userDir = QString(),
                           const QString& stateFilePath = QString(),
                           QObject* parent = nullptr);
    /** 析构。 */
    ~PluginManager() override;

    /** 默认内置插件目录（Linux/Windows `<exe>/qingmo-plugins`，macOS `.app/Contents/Resources/qingmo-plugins`）。 */
    static QString defaultBuiltinPluginsDir();
    /** 默认用户插件目录 `<AppConfigLocation>/plugins`。 */
    static QString defaultUserPluginsDir();
    /** 默认状态文件 `<AppConfigLocation>/plugin-state.json`。 */
    static QString defaultStateFilePath();
    /** 默认模板存储文件 `<AppConfigLocation>/templates.json`。 */
    static QString defaultTemplateStorePath();
    /** 插件命令菜单 Action 的 objectName。 */
    static QString commandObjectName(const QString& pluginId, const QString& commandId);

    /** 内置插件目录。 */
    QString builtinDir() const;
    /** 用户插件目录。 */
    QString userDir() const;
    /** 状态文件路径。 */
    QString stateFilePath() const;
    /** 模板存储指针。 */
    TemplateStore* templateStore() const;

    /** 重新读取状态并扫描内置/用户目录；返回发现条目数（含异常/冲突条目）。 */
    int scan();
    /** scan() 的别名。 */
    void refresh();

    /** 全部条目（按 ID、内置优先排序）。 */
    QVector<PluginEntry> plugins() const;
    /** 是否存在可定位的主条目（合法 ID）。 */
    bool hasPlugin(const QString& id) const;
    /** 取主条目副本；不存在返回 false。 */
    bool plugin(const QString& id, PluginEntry* out) const;
    /** 已启用插件的全部命令。 */
    QVector<ActivePluginCommand> enabledCommands() const;
    /**
     * 已启用且校验通过插件的导出样式 CSS（按插件顺序拼接）。
     * 每条样式先经 sanitizeCustomCss 清洗，块前附安全注释标记插件 ID；
     * 仅供 HTML/EPUB 等导出可选追加（禁止用于 Qt PDF 受限 CSS）。
     */
    QString exportStylesCss() const;
    /**
     * 已启用且校验通过插件贡献的自定义主题。
     * 主题 ID 形如 plugin:<pluginId>:<themeId>；缺省颜色从 simple/ink 派生，
     * 关键文字/背景对比度经 ensureContrast 自动校正到可读水平。
     */
    QVector<Theme> pluginThemes() const;

    /** 策略禁用列表。 */
    QStringList disabledIds() const;
    /** 设置策略禁用列表并持久化；被禁用 ID 不解析贡献且不可启用。 */
    bool setDisabledIds(const QStringList& ids, QString* error = nullptr);
    /** 追加策略禁用 ID。 */
    bool addDisabledId(const QString& id, QString* error = nullptr);
    /** 指定 ID 是否在策略禁用列表中。 */
    bool isPolicyDisabled(const QString& id) const;

    /** 检查插件包（目录或单文件）并返回预览信息，不写入任何文件。 */
    PluginPackagePreview inspectPackage(const QString& packagePath) const;

    /**
     * 安装插件包到用户插件目录（校验后写入隐藏临时目录再原子 rename，不越界）。
     * @param packagePath 目录包或 .qingmo-plugin 单文件包路径。
     * @param enableAfterInstall 安装后立即启用（默认否，第三方默认禁用）。
     * @param allowUpgrade 已存在同 ID 用户插件时是否允许仅升级到更高版本。
     * @param policy 启用时模板导入冲突策略（默认 Rename）。
     */
    PluginInstallResult installPlugin(const QString& packagePath,
                                      bool enableAfterInstall = false,
                                      bool allowUpgrade = false,
                                      TemplateImportConflictPolicy policy =
                                          TemplateImportConflictPolicy::Rename);

    /**
     * 启用插件：按策略导入模板贡献（若尚未应用）并持久化状态。
     * 启用失败时不改变启用状态；模板写盘失败尝试 load() 回滚。
     * @param summary 可选输出：模板导入计数与提示（首次启用模板贡献时填充）。
     */
    bool enablePlugin(const QString& id,
                      TemplateImportConflictPolicy policy = TemplateImportConflictPolicy::Rename,
                      QString* error = nullptr,
                      PluginInstallResult* summary = nullptr);
    /** 停用插件：立即撤下命令贡献，模板保留；状态持久化。 */
    bool disablePlugin(const QString& id, QString* error = nullptr);

    /**
     * 卸载用户插件（内置不可卸载）。
     * @param removeUnmodifiedTemplates 是否同时移除未修改的插件模板（已修改的保留）。
     * @param removedTemplates 输出移除模板数（可为空）。
     * @param keptModifiedTemplates 输出因本地修改而保留的模板数（可为空）。
     */
    bool uninstallPlugin(const QString& id,
                         bool removeUnmodifiedTemplates = false,
                         QString* error = nullptr,
                         int* removedTemplates = nullptr,
                         int* keptModifiedTemplates = nullptr);

    /** 校验包内模板文件（复用 TemplateStore::parseSharePackage）；templateCount 输出模板总数。 */
    static bool validatePackageTemplates(const PluginPackage& package,
                                         QString* error = nullptr,
                                         int* templateCount = nullptr);

signals:
    /** 插件列表/状态发生变化。 */
    void pluginsChanged();
    /** 已启用命令集合发生变化。 */
    void commandsChanged();
    /** 模板存储发生变化（导入/移除）。 */
    void templatesChanged();
    /** 插件导出样式集合可能发生变化（启用/禁用/安装/卸载/扫描）。 */
    void exportStylesChanged();
    /** 插件主题集合可能发生变化（启用/禁用/安装/卸载/扫描）。 */
    void themesChanged();
    /** 状态栏提示文本。 */
    void statusMessage(const QString& message);

private:
    /** 状态文件中的单条模板来源记录。 */
    struct TemplateRecord {
        QString category;
        QString name;
        QString contentSha256;
        QString sourceFile;
    };
    /** 状态文件中的单插件记录。 */
    struct StateRecord {
        bool enabled = false;
        PluginSource source = PluginSource::User;
        QString version;
        QString sha256;
        QString name;
        bool templatesApplied = false;
        QVector<TemplateRecord> templates;
    };
    /** 内存中的插件状态。 */
    struct State {
        QStringList disabledIds;
        QHash<QString, StateRecord> plugins;
    };

    void rescanInternal();
    bool loadState();
    bool saveState(QString* error = nullptr) const;
    int primaryIndex(const QString& id) const;
    bool enablePluginInternal(const QString& id, TemplateImportConflictPolicy policy,
                              PluginInstallResult* summary, QString* error);

    /** 模板存储指针（可能指向 m_ownedStore）。 */
    TemplateStore* m_store = nullptr;
    /** 未注入模板存储时内部持有的默认存储。 */
    std::unique_ptr<TemplateStore> m_ownedStore;
    /** 内置插件目录。 */
    QString m_builtinDir;
    /** 用户插件目录。 */
    QString m_userDir;
    /** 状态文件路径。 */
    QString m_stateFile;
    /** 当前扫描到的全部条目。 */
    QVector<PluginEntry> m_entries;
    /** 当前状态。 */
    State m_state;
};

} // namespace qingmo
