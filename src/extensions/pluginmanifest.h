// QingMo - 声明式插件 manifest 与插件包校验（纯 QtCore）
#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/** 插件权限白名单（Phase 1 + Phase 2）。 */
enum class PluginPermission {
    /** 贡献模板分享包。 */
    Templates,
    /** 贡献声明式编辑命令。 */
    Commands,
    /** 贡献可选导出样式（净化 CSS，仅用于 HTML/EPUB 导出）。 */
    ExportStyles,
    /** 贡献自定义配色主题（启用后可用）。 */
    Themes
};

/** 将权限转换为协议字符串（templates / commands / exportStyles / themes）。 */
QString pluginPermissionName(PluginPermission permission);
/** 解析权限字符串；未知返回 false。 */
bool parsePluginPermission(const QString& name, PluginPermission* out);
/** 将权限列表转换为协议字符串列表（保持原顺序）。 */
QStringList pluginPermissionNames(const QVector<PluginPermission>& permissions);

/** 插件命令动作类型（Phase 1 白名单）。 */
enum class PluginActionType {
    /** 在选区/光标处插入展开变量后的文本。 */
    InsertText,
    /** 包裹选区；无选区时插入前缀+占位+后缀并选中占位。 */
    WrapSelection
};

/** 插件命令动作。 */
struct PluginCommandAction {
    /** 动作类型。 */
    PluginActionType type = PluginActionType::InsertText;
    /** insertText 文本（可含 {{date}}/{{time}}/{{title}}，UTF-8 字节数 ≤8 KiB）。 */
    QString text;
    /** wrapSelection 前缀（≤256 字符）。 */
    QString prefix;
    /** wrapSelection 后缀（≤256 字符）。 */
    QString suffix;
    /** wrapSelection 无选区时插入并选中的占位文本（≤256 字符）。 */
    QString placeholder;
};

/** 插件命令声明。 */
struct PluginCommand {
    /** 命令 ID，限制 [a-z0-9_-]{1,32}。 */
    QString id;
    /** 展示标题，1~60 字符。 */
    QString title;
    /** 可选说明，≤500 字符。 */
    QString description;
    /** 白名单动作。 */
    PluginCommandAction action;
};

/** 插件导出样式条目（Phase 2）。 */
struct PluginExportStyle {
    /** 包内 CSS 文件相对路径（styles/<名称>.css）；内联 CSS 时为空。 */
    QString file;
    /** CSS 源码（内联字符串或包内文件内容；导出时统一经 sanitizeCustomCss 清洗）。 */
    QString css;
};

/** 插件主题定义（Phase 2；颜色以字符串保存，由 PluginManager 解析为 Theme）。 */
struct PluginThemeDefinition {
    /** 插件内主题 ID（完整 ID 为 plugin:<pluginId>:<id>）。 */
    QString id;
    /** 展示名称（1~60 字符）。 */
    QString name;
    /** 是否深色主题（决定基础派生主题 simple / ink）。 */
    bool dark = false;
    /** 颜色键值表：schema 键 -> #RGB/#RRGGBB 字符串（均为已校验的合法十六进制色）。 */
    QMap<QString, QString> colors;
};

/** 插件 manifest（已通过严格校验）。 */
struct PluginManifest {
    /** 固定格式标识 "qingmo-plugin"。 */
    QString format;
    /** 反向域名风格唯一 ID。 */
    QString id;
    /** 展示名称，1~60 字符。 */
    QString name;
    /** 严格 SemVer 2.0.0，长度 ≤32。 */
    QString version;
    /** 作者，1~80 字符。 */
    QString author;
    /** SPDX 风格许可标识，1~80 字符。 */
    QString license;
    /** 说明，≤500 字符。 */
    QString description;
    /** QingMo 版本比较器集合，如 ">=0.1.0 <1.0.0"。 */
    QString qingmoVersion;
    /** 插件 API 版本，当前仅 1 受支持。 */
    int apiVersion = 0;
    /** 声明的权限（必须与 contributes 实际键一致）。 */
    QVector<PluginPermission> permissions;
    /** 声明式命令列表。 */
    QVector<PluginCommand> commands;
    /** 引用的模板文件相对路径（templates/*.qingmo-template）。 */
    QStringList templateFiles;
    /** 导出样式贡献（Phase 2）：每个条目为内联 CSS 或 styles/*.css 文件。 */
    QVector<PluginExportStyle> exportStyles;
    /** 主题贡献（Phase 2）：自定义主题定义列表（颜色待由 Theme 构建器解析）。 */
    QVector<PluginThemeDefinition> themes;
    /** 许可提醒；宽松许可白名单之外或 copyleft 时非空。 */
    QString licenseWarning;
};

/** 插件包（已完成结构、路径、大小与 UTF-8 校验，尚未解析模板内容）。 */
struct PluginPackage {
    /** 已校验的 manifest。 */
    PluginManifest manifest;
    /** 包内文件映射：相对路径 -> 原始字节（含 plugin.json 与模板文件）。 */
    QMap<QString, QByteArray> files;
    /** 是否来自 .qingmo-plugin 单文件包。 */
    bool fromSingleFile = false;
    /** 来源目录或单文件绝对路径。 */
    QString sourcePath;
    /** 包内容 SHA-256（按相对路径排序计算，目录包与单文件包一致）。 */
    QString sha256;
};

/** 插件包与 manifest 上限（单一常量集中定义，测试锁定）。 */
namespace PluginLimits {
/** manifest JSON 最大字节数。 */
constexpr int kMaxManifestBytes = 64 * 1024;
/** 目录/单文件包总大小上限（字节）。 */
constexpr int kMaxPackageTotalBytes = 4 * 1024 * 1024;
/** 包内普通文件数上限。 */
constexpr int kMaxPackageFiles = 64;
/** 目录深度上限。 */
constexpr int kMaxPackageDepth = 8;
/** 单个 .qingmo-template 文件上限（字节，对齐 TemplateStore）。 */
constexpr int kMaxTemplateFileBytes = 2 * 1024 * 1024;
/** 单个插件最多引用的模板文件数。 */
constexpr int kMaxTemplatesPerPlugin = 3;
/** 单个插件最多命令数。 */
constexpr int kMaxCommandsPerPlugin = 32;
/** 插件名称/命令标题最大字符数。 */
constexpr int kMaxNameChars = 60;
/** 插件描述/命令描述最大字符数。 */
constexpr int kMaxDescriptionChars = 500;
/** 作者最大字符数。 */
constexpr int kMaxAuthorChars = 80;
/** manifest 许可标识最大字符数。 */
constexpr int kMaxLicenseChars = 80;
/** 版本字符串最大字符数。 */
constexpr int kMaxVersionChars = 32;
/** insertText 文本最大 UTF-8 字节数。 */
constexpr int kMaxInsertTextBytes = 8 * 1024;
/** wrapSelection prefix/suffix/placeholder 最大字符数。 */
constexpr int kMaxWrapFieldChars = 256;
/** 命令描述最大字符数。 */
constexpr int kMaxCommandDescriptionChars = 500;
/** 相对路径最大字符数。 */
constexpr int kMaxPathChars = 256;
/** 单个插件导出样式条目数量上限（内联 + 文件）。 */
constexpr int kMaxExportStyleEntriesPerPlugin = 8;
/** 单个插件导出样式 CSS 总大小上限（字节，32 KiB）。 */
constexpr int kMaxExportStyleTotalBytes = 32 * 1024;
/** 单个插件主题数量上限。 */
constexpr int kMaxThemesPerPlugin = 8;
/** 主题本地 ID 最大字符数。 */
constexpr int kMaxThemeIdChars = 32;
/** 主题展示名称最大字符数。 */
constexpr int kMaxThemeNameChars = 60;
} // namespace PluginLimits

/** 当前 QingMo 应用版本（用于 qingmoVersion 兼容性校验）。 */
QString currentQingmoVersion();
/** 当前支持的插件 API 版本。 */
int supportedPluginApiVersion();

/** 严格 SemVer 2.0.0 解析（x.y.z[-pre][+build]，总长 ≤32）；失败写中文错误。 */
bool parseSemVer(const QString& text, QString* error = nullptr);
/** 比较两个 SemVer：left<right 返回 -1，相等返回 0，大于返回 1；解析失败返回 0 并写错误。 */
int compareSemVer(const QString& left, const QString& right, QString* error = nullptr);
/**
 * 检查版本是否满足比较器集合（>= <= > < = 加空格 AND；不支持预发布范围/OR/通配）。
 * 语法错误返回 false 并写 error；语法正确时 satisfied 写结果并返回 true。
 */
bool versionSatisfiesRange(const QString& version, const QString& range, bool* satisfied,
                           QString* error = nullptr);

/** 校验插件 ID：^[a-z0-9][a-z0-9._-]{2,63}$（且不含控制字符）。 */
bool isValidPluginId(const QString& id);
/** 校验命令 ID：[a-z0-9_-]{1,32}。 */
bool isValidPluginCommandId(const QString& commandId);
/** 校验 SPDX 风格许可标识（单个标识符，1~80 字符）。 */
bool isValidLicenseId(const QString& license);
/** 判断许可是否属于 GPL/AGPL/LGPL 等 copyleft 家族。 */
bool isCopyleftLicense(const QString& license);
/** 判断许可是否在宽松许可白名单内。 */
bool isPermissiveLicense(const QString& license);
/** 返回许可提醒文本；宽松许可时为空字符串。 */
QString licenseWarningFor(const QString& license);

/**
 * 校验安全的包内相对路径。
 * 拒绝绝对路径、..、反斜杠、盘符/冒号、UNC、控制字符/NUL、Windows 保留名、
 * 过深路径与 Windows 非法文件名字符；错误信息写入 error。
 */
bool isSafeRelativePath(const QString& path, QString* error = nullptr);

/** 校验导出样式文件路径：必须位于 styles/ 且以 .css 结尾并满足安全相对路径规则。 */
bool isAllowedStyleRelativePath(const QString& path, QString* error = nullptr);
/** 校验十六进制颜色：仅允许 #RGB 或 #RRGGBB（大小写均可）。 */
bool isValidHexColor(const QString& text);
/** 生成插件主题完整 ID：plugin:<pluginId>:<themeId>。 */
QString pluginThemeFullId(const QString& pluginId, const QString& themeId);

/** 解析并严格校验 manifest JSON（≤64 KiB、严格 UTF-8、字段类型/上限/白名单）。 */
bool parsePluginManifest(const QByteArray& json, PluginManifest* out, QString* error = nullptr);

/** 从目录包（plugin.json + templates/*.qingmo-template）加载并校验。 */
bool loadPluginPackageFromDirectory(const QString& dirPath, PluginPackage* out,
                                    QString* error = nullptr);
/** 从 .qingmo-plugin 单文件 JSON 信封加载并校验。 */
bool loadPluginPackageFromFile(const QString& filePath, PluginPackage* out,
                               QString* error = nullptr);
/** 自动识别目录或 .qingmo-plugin 单文件包并加载校验。 */
bool loadPluginPackage(const QString& path, PluginPackage* out, QString* error = nullptr);

/** 计算包内容 SHA-256（按相对路径字典序拼接路径与字节，目录/单文件一致）。 */
QString computePackageSha256(const QMap<QString, QByteArray>& files);
/** 计算字节数据 SHA-256（小写十六进制）。 */
QString sha256Hex(const QByteArray& data);
/** 严格 UTF-8 校验（拒绝非法序列、过长编码、代理区、超范围码点与 NUL）。 */
bool isValidUtf8(const QByteArray& data);

/** 命令执行输入：文档全文、选区与标题变量。 */
struct PluginCommandInput {
    /** 当前文档全文。 */
    QString documentText;
    /** 选区起点（UTF-16 偏移，自动夹紧与排序）。 */
    int selectionStart = 0;
    /** 选区终点（UTF-16 偏移）。 */
    int selectionEnd = 0;
    /** 展开 {{title}} 时使用的标题。 */
    QString title;
};

/** 命令执行结果。 */
struct PluginCommandResult {
    /** 动作是否合法并成功应用。 */
    bool ok = false;
    /** 失败原因（中文）。 */
    QString error;
    /** 应用后的完整文档文本。 */
    QString documentText;
    /** 应用后的光标位置（UTF-16 偏移）。 */
    int cursorPosition = 0;
    /** 应用后的选区起点（start <= end）。 */
    int selectionStart = 0;
    /** 应用后的选区终点（start <= end）。 */
    int selectionEnd = 0;
};

/**
 * 将命令动作应用到文本与选区，返回新文本、光标与选区。
 *
 * - insertText：展开 {{date}}/{{time}}/{{title}}，替换选区或插入光标处，光标落在插入文本后。
 * - wrapSelection：有选区时包裹并保持选中原文本（不含前后缀）；无选区时插入
 *   prefix+placeholder+suffix 并选中 placeholder。
 */
PluginCommandResult applyPluginCommand(const PluginCommandAction& action,
                                       const PluginCommandInput& input);
/** applyPluginCommand 的命令重载。 */
PluginCommandResult applyPluginCommand(const PluginCommand& command,
                                       const PluginCommandInput& input);

} // namespace qingmo
