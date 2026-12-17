// QingMo - 声明式插件管理器实现
#include "extensions/pluginmanager.h"

#include "core/appearancesettings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>

namespace qingmo {

namespace {

/** 写入错误信息（error 可为空）。 */
void writeError(QString* error, const QString& message)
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

/** 计算 manifest 兼容性错误；兼容时返回空字符串。 */
QString compatibilityError(const PluginManifest& manifest)
{
    if (manifest.apiVersion != supportedPluginApiVersion()) {
        return QStringLiteral("插件 API 版本不兼容：需要 %1，当前支持 %2")
            .arg(manifest.apiVersion)
            .arg(supportedPluginApiVersion());
    }
    bool satisfied = false;
    QString rangeError;
    if (!versionSatisfiesRange(currentQingmoVersion(), manifest.qingmoVersion, &satisfied,
                               &rangeError)) {
        return QStringLiteral("qingmoVersion 范围无效：%1").arg(rangeError);
    }
    if (!satisfied) {
        return QStringLiteral("需要 QingMo %1，当前版本 %2")
            .arg(manifest.qingmoVersion, currentQingmoVersion());
    }
    return QString();
}

/** 模板唯一键：分类 + 分隔符 + 名称。 */
QString templateKey(const QString& category, const QString& name)
{
    return category + QChar(0x1f) + name;
}

/** 构造只含单条模板的标准分享包 JSON（复用 TemplateStore::importSharePackage）。 */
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

/** 在导入后快照中查找新增的模板条目（不含 before 中已有的分类+名称）。 */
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

/** 列出插件根目录下的候选子目录（跳过隐藏/临时目录）。 */
QFileInfoList listPluginDirectories(const QString& root)
{
    QFileInfoList result;
    if (root.trimmed().isEmpty()) {
        return result;
    }
    QFileInfo rootInfo(root);
    if (!rootInfo.exists() || !rootInfo.isDir()) {
        return result;
    }
    QDir dir(root);
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QFileInfo& entry : entries) {
        if (entry.fileName().startsWith(QLatin1Char('.'))) {
            continue;
        }
        if (entry.isSymLink()) {
            const QString target = entry.symLinkTarget();
            QFileInfo targetInfo(target);
            if (!targetInfo.isAbsolute()) {
                targetInfo = QFileInfo(dir.absoluteFilePath(target));
            }
            if (targetInfo.isDir()) {
                result.append(entry);
            }
            continue;
        }
        if (entry.isDir()) {
            result.append(entry);
        }
    }
    return result;
}

/** 读取状态文件（有界），损坏或缺失返回空对象。 */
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

/** 判断路径 clean 后是否位于 tempDir 内部（用于写入前再次确认不越界）。 */
bool pathInsideDirectory(const QString& targetPath, const QString& dirPath)
{
    const QString dir = QDir::cleanPath(dirPath);
    const QString target = QDir::cleanPath(targetPath);
    if (dir.isEmpty() || target.isEmpty() || target == dir) {
        return false;
    }
    return target.startsWith(dir + QLatin1Char('/'));
}

/** 在多个背景上校正前景对比度，必要时回退到黑/白中最小对比度更优者。 */
QColor ensureContrastOnBackgrounds(const QColor& foreground,
                                   const QList<QColor>& backgrounds, qreal minRatio)
{
    QColor result = foreground.isValid() ? foreground.toRgb() : QColor(Qt::black);
    for (const QColor& bg : backgrounds) {
        if (bg.isValid()) {
            result = ensureContrast(result, bg, minRatio);
        }
    }
    auto minRatioOf = [&backgrounds](const QColor& color) {
        qreal ratio = 21.0;
        for (const QColor& bg : backgrounds) {
            if (bg.isValid()) {
                ratio = qMin(ratio, contrastRatio(color, bg));
            }
        }
        return ratio;
    };
    if (minRatioOf(result) < minRatio) {
        const QColor black(Qt::black);
        const QColor white(Qt::white);
        const QColor pick = minRatioOf(black) >= minRatioOf(white) ? black : white;
        if (minRatioOf(pick) > minRatioOf(result)) {
            result = pick;
        }
    }
    result.setAlpha(255);
    return result;
}

/** 按比例混合两个不透明颜色。 */
QColor mixThemeColors(const QColor& left, const QColor& right, qreal t)
{
    const qreal clamped = qBound<qreal>(0.0, t, 1.0);
    auto mixChannel = [clamped](int a, int b) { return qRound(a + (b - a) * clamped); };
    return QColor(mixChannel(left.red(), right.red()),
                  mixChannel(left.green(), right.green()),
                  mixChannel(left.blue(), right.blue()));
}

/** 由插件主题定义构造完整 Theme（从 simple/ink 派生并校正对比度）。 */
Theme buildPluginTheme(const PluginEntry& entry, const PluginThemeDefinition& def)
{
    Theme t = makeThemeById(def.dark ? QStringLiteral("ink") : QStringLiteral("simple"));
    t.id = pluginThemeFullId(entry.id, def.id);
    t.name = def.name.trimmed();
    t.dark = def.dark;

    const QMap<QString, QString>& colors = def.colors;
    auto has = [&colors](const QString& key) { return colors.contains(key); };
    auto colorOf = [&colors](const QString& key, const QColor& fallback) {
        const auto it = colors.constFind(key);
        if (it == colors.constEnd()) {
            return fallback;
        }
        const QColor parsed(it.value());
        return parsed.isValid() ? parsed : fallback;
    };

    const bool hasBackground = has(QStringLiteral("background"));
    const bool hasPanel = has(QStringLiteral("panel"));
    const bool hasEditorBg = has(QStringLiteral("editorBg"));
    const bool hasText = has(QStringLiteral("text"));
    const bool hasMuted = has(QStringLiteral("muted"));
    const bool hasAccent = has(QStringLiteral("accent"));
    const bool hasHover = has(QStringLiteral("hover"));
    const bool hasQuoteBg = has(QStringLiteral("quoteBg"));
    const bool hasQuoteText = has(QStringLiteral("quoteText"));
    Q_UNUSED(hasText);
    Q_UNUSED(hasMuted);

    const QColor windowBg = colorOf(QStringLiteral("background"), t.windowBg);
    const QColor panelBg = colorOf(QStringLiteral("panel"), t.panelBg);
    const QColor editorBg = colorOf(QStringLiteral("editorBg"), t.editorBg);
    const QColor previewBg = colorOf(QStringLiteral("previewBg"), t.previewBg);
    const QColor border = colorOf(QStringLiteral("border"), t.border);
    const QColor textInput = colorOf(QStringLiteral("text"), t.text);
    const QColor mutedInput = colorOf(QStringLiteral("muted"), t.muted);
    const QColor accentInput = colorOf(QStringLiteral("accent"), t.accent);
    const QColor codeBg = colorOf(QStringLiteral("codeBg"), t.previewCodeBg);
    const QColor codeTextInput = colorOf(QStringLiteral("codeText"), t.mdCode);

    t.windowBg = windowBg;
    t.panelBg = panelBg;
    if (hasPanel) {
        t.sidebarBg = panelBg;
    }
    t.editorBg = editorBg;
    t.previewBg = previewBg;
    t.border = border;
    t.previewBorder = border;
    t.hover = colorOf(QStringLiteral("hover"),
                      (hasBackground || hasPanel)
                          ? (def.dark ? panelBg.lighter(118) : panelBg.darker(106))
                          : t.hover);
    const QColor selection = colorOf(
        QStringLiteral("selection"),
        (hasAccent || hasPanel || hasBackground) ? mixThemeColors(panelBg, accentInput, 0.22)
                                                 : t.selection);
    t.selection = selection;
    t.editorSelection = selection;

    t.text = ensureContrastOnBackgrounds(textInput, {windowBg, panelBg}, 4.5);
    t.editorText = ensureContrast(textInput, editorBg, 4.5);
    t.previewText = ensureContrast(textInput, previewBg, 4.5);
    t.previewHeading = ensureContrast(hasText ? textInput : t.previewHeading, previewBg, 4.5);
    t.muted = ensureContrastOnBackgrounds(mutedInput, {windowBg, panelBg}, 4.5);
    t.previewMuted = ensureContrast(mutedInput, previewBg, 4.5);
    t.mdQuote = t.previewMuted;
    t.accent = ensureContrastOnBackgrounds(accentInput, {windowBg, panelBg, previewBg}, 3.0);

    t.lineNumberBg = (hasPanel || hasEditorBg) ? panelBg : t.lineNumberBg;
    t.lineNumberText = ensureContrast(mutedInput, t.lineNumberBg, 3.0);
    t.lineNumberCurrent = t.accent;
    t.currentLine = hasHover
        ? t.hover
        : ((hasBackground || hasPanel || hasEditorBg)
               ? (def.dark ? editorBg.lighter(115) : editorBg.darker(104))
               : t.currentLine);

    t.previewCodeBg = codeBg;
    t.mdCodeBg = codeBg;
    t.mdInlineCodeBg = codeBg;
    const QColor codeText = ensureContrast(codeTextInput, codeBg, 4.5);
    t.mdCode = codeText;
    t.mdInlineCode = codeText;
    t.previewCodeBlockText = codeText;

    t.mdLink = ensureContrast(hasAccent ? accentInput : t.mdLink, previewBg, 4.5);
    t.linkColor = t.mdLink;
    t.linkUnderlineColor = t.mdLink;
    t.mdHeading = ensureContrast(hasText ? textInput : t.mdHeading, previewBg, 4.5);
    t.mdListMarker = ensureContrast(hasAccent ? t.accent : t.mdListMarker, previewBg, 3.0);
    t.mdEmphasis = ensureContrast(textInput, previewBg, 4.5);
    t.previewQuote = ensureContrast(hasAccent ? accentInput : t.previewQuote, previewBg, 4.5);

    if (hasQuoteBg) {
        t.quotePanelBg = colorOf(QStringLiteral("quoteBg"), t.quotePanelBg);
    }
    if (hasQuoteBg || hasQuoteText) {
        const QColor quoteBg = t.quotePanelBg.isValid() ? t.quotePanelBg : previewBg;
        t.quoteTextColor = ensureContrast(colorOf(QStringLiteral("quoteText"), textInput), quoteBg,
                                          4.5);
        t.quoteBarColor = ensureContrast(t.accent, quoteBg, 3.0);
    }
    // accentText 仅做格式校验：Theme 无独立字段，主题样式表会按 accent 背景自动选择黑/白文字。
    return t;
}

} // namespace

QString pluginSourceName(PluginSource source)
{
    return source == PluginSource::Builtin ? QStringLiteral("内置") : QStringLiteral("用户");
}

QString pluginStatusName(PluginStatus status)
{
    switch (status) {
    case PluginStatus::Disabled:
        return QStringLiteral("已停用");
    case PluginStatus::Enabled:
        return QStringLiteral("已启用");
    case PluginStatus::Incompatible:
        return QStringLiteral("不兼容");
    case PluginStatus::Invalid:
        return QStringLiteral("异常");
    case PluginStatus::Conflict:
        return QStringLiteral("冲突");
    case PluginStatus::Missing:
        return QStringLiteral("缺失");
    }
    return QStringLiteral("未知");
}

PluginManager::PluginManager(TemplateStore* templateStore, const QString& builtinDir,
                             const QString& userDir, const QString& stateFilePath,
                             QObject* parent)
    : QObject(parent)
    , m_builtinDir(builtinDir.isEmpty() ? defaultBuiltinPluginsDir()
                                        : QDir(builtinDir).absolutePath())
    , m_userDir(userDir.isEmpty() ? defaultUserPluginsDir() : QDir(userDir).absolutePath())
    , m_stateFile(stateFilePath.isEmpty() ? defaultStateFilePath() : stateFilePath)
{
    if (templateStore) {
        m_store = templateStore;
    } else {
        m_ownedStore.reset(new TemplateStore(defaultTemplateStorePath()));
        m_ownedStore->load();
        m_store = m_ownedStore.get();
    }
    rescanInternal();
}

PluginManager::~PluginManager() = default;

QString PluginManager::defaultBuiltinPluginsDir()
{
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
    const QString resourcesDir = QDir::cleanPath(appDir + QStringLiteral("/../Resources"));
    const QString bundled = QDir(resourcesDir).absoluteFilePath(QStringLiteral("qingmo-plugins"));
    if (QDir(resourcesDir).exists()) {
        return bundled;
    }
    return QDir(appDir).absoluteFilePath(QStringLiteral("qingmo-plugins"));
#else
    return QDir::cleanPath(QDir(appDir).absoluteFilePath(QStringLiteral("qingmo-plugins")));
#endif
}

QString PluginManager::defaultUserPluginsDir()
{
    return QDir(appConfigDir()).absoluteFilePath(QStringLiteral("plugins"));
}

QString PluginManager::defaultStateFilePath()
{
    return QDir(appConfigDir()).absoluteFilePath(QStringLiteral("plugin-state.json"));
}

QString PluginManager::defaultTemplateStorePath()
{
    return QDir(appConfigDir()).absoluteFilePath(QStringLiteral("templates.json"));
}

QString PluginManager::commandObjectName(const QString& pluginId, const QString& commandId)
{
    return QStringLiteral("PluginAction:%1:%2").arg(pluginId, commandId);
}

QString PluginManager::builtinDir() const
{
    return m_builtinDir;
}

QString PluginManager::userDir() const
{
    return m_userDir;
}

QString PluginManager::stateFilePath() const
{
    return m_stateFile;
}

TemplateStore* PluginManager::templateStore() const
{
    return m_store;
}

int PluginManager::scan()
{
    rescanInternal();
    emit pluginsChanged();
    emit commandsChanged();
    emit exportStylesChanged();
    emit themesChanged();
    return m_entries.size();
}

void PluginManager::refresh()
{
    scan();
}

QVector<PluginEntry> PluginManager::plugins() const
{
    return m_entries;
}

bool PluginManager::hasPlugin(const QString& id) const
{
    return primaryIndex(id) >= 0;
}

bool PluginManager::plugin(const QString& id, PluginEntry* out) const
{
    const int index = primaryIndex(id);
    if (index < 0) {
        return false;
    }
    if (out) {
        *out = m_entries.at(index);
    }
    return true;
}

QVector<ActivePluginCommand> PluginManager::enabledCommands() const
{
    QVector<ActivePluginCommand> result;
    for (const PluginEntry& entry : m_entries) {
        if (entry.status != PluginStatus::Enabled || entry.policyDisabled) {
            continue;
        }
        for (const PluginCommand& command : entry.manifest.commands) {
            ActivePluginCommand active;
            active.pluginId = entry.id;
            active.pluginName = entry.name;
            active.commandId = command.id;
            active.title = command.title;
            active.description = command.description;
            active.action = command.action;
            result.append(active);
        }
    }
    return result;
}

QString PluginManager::exportStylesCss() const
{
    QStringList blocks;
    for (const PluginEntry& entry : m_entries) {
        if (entry.status != PluginStatus::Enabled || entry.policyDisabled
            || !entry.idFromManifest) {
            continue;
        }
        QStringList pieces;
        for (const PluginExportStyle& style : entry.manifest.exportStyles) {
            const QString cleaned = sanitizeCustomCss(style.css);
            if (!cleaned.trimmed().isEmpty()) {
                pieces.append(cleaned);
            }
        }
        if (pieces.isEmpty()) {
            continue;
        }
        QStringList lines;
        lines.append(QStringLiteral("/* plugin: %1 */").arg(entry.id));
        lines.append(pieces);
        blocks.append(lines.join(QStringLiteral("\n")));
    }
    if (blocks.isEmpty()) {
        return QString();
    }
    return blocks.join(QStringLiteral("\n")) + QLatin1Char('\n');
}

QVector<Theme> PluginManager::pluginThemes() const
{
    QVector<Theme> themes;
    for (const PluginEntry& entry : m_entries) {
        if (entry.status != PluginStatus::Enabled || entry.policyDisabled
            || !entry.idFromManifest) {
            continue;
        }
        for (const PluginThemeDefinition& def : entry.manifest.themes) {
            themes.append(buildPluginTheme(entry, def));
        }
    }
    return themes;
}

QStringList PluginManager::disabledIds() const
{
    return m_state.disabledIds;
}

bool PluginManager::setDisabledIds(const QStringList& ids, QString* error)
{
    QStringList cleaned;
    QSet<QString> seen;
    for (const QString& raw : ids) {
        const QString id = raw.trimmed();
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        seen.insert(id);
        cleaned.append(id);
    }
    const QStringList oldIds = m_state.disabledIds;
    m_state.disabledIds = cleaned;
    QString stateError;
    if (!saveState(&stateError)) {
        m_state.disabledIds = oldIds;
        writeError(error, QStringLiteral("保存插件状态失败：%1").arg(stateError));
        return false;
    }
    rescanInternal();
    emit pluginsChanged();
    emit commandsChanged();
    emit exportStylesChanged();
    emit themesChanged();
    clearError(error);
    return true;
}

bool PluginManager::addDisabledId(const QString& id, QString* error)
{
    const QString trimmed = id.trimmed();
    if (trimmed.isEmpty()) {
        writeError(error, QStringLiteral("禁用 ID 不能为空"));
        return false;
    }
    QStringList ids = m_state.disabledIds;
    if (!ids.contains(trimmed)) {
        ids.append(trimmed);
    }
    return setDisabledIds(ids, error);
}

bool PluginManager::isPolicyDisabled(const QString& id) const
{
    return m_state.disabledIds.contains(id);
}

PluginPackagePreview PluginManager::inspectPackage(const QString& packagePath) const
{
    PluginPackagePreview preview;
    QFileInfo info(packagePath);
    preview.sourcePath = info.absoluteFilePath();
    preview.isDirectory = info.isDir() && !info.isSymLink();

    PluginPackage package;
    QString error;
    if (!loadPluginPackage(packagePath, &package, &error)) {
        preview.error = error;
        return preview;
    }
    preview.manifest = package.manifest;
    preview.sha256 = package.sha256;
    preview.commandCount = package.manifest.commands.size();
    preview.themeCount = package.manifest.themes.size();
    preview.exportStyleCount = package.manifest.exportStyles.size();
    int styleBytes = 0;
    for (const PluginExportStyle& style : package.manifest.exportStyles) {
        styleBytes += style.css.toUtf8().size();
    }
    preview.exportStyleBytes = styleBytes;
    preview.permissionNames = pluginPermissionNames(package.manifest.permissions);

    QSet<QString> storeKeys;
    if (m_store) {
        const QVector<SnippetTemplate> existing = m_store->all();
        for (const SnippetTemplate& item : existing) {
            const QString category = item.category.trimmed().isEmpty()
                ? QStringLiteral("模板")
                : item.category.trimmed();
            storeKeys.insert(category + QChar(0x1f) + item.name.trimmed());
        }
    }

    for (const QString& templatePath : package.manifest.templateFiles) {
        TemplateSharePackage sharePackage;
        QString parseError;
        if (!TemplateStore::parseSharePackage(package.files.value(templatePath), &sharePackage,
                                              &parseError)) {
            preview.error = QStringLiteral("模板文件 %1 无效：%2").arg(templatePath, parseError);
            return preview;
        }
        preview.templateCount += sharePackage.templates.size();
        for (const TemplateShareItem& item : sharePackage.templates) {
            preview.templateNames.append(item.name);
            const QString category = item.category.trimmed().isEmpty()
                ? QStringLiteral("模板")
                : item.category.trimmed();
            const QString key = category + QChar(0x1f) + item.name.trimmed();
            if (storeKeys.contains(key)) {
                ++preview.conflictingTemplateCount;
                preview.conflictingTemplateNames.append(
                    category + QStringLiteral(" / ") + item.name.trimmed());
            }
        }
    }

    preview.compatible = true;
    preview.incompatibilityReason = compatibilityError(package.manifest);
    if (!preview.incompatibilityReason.isEmpty()) {
        preview.compatible = false;
    }

    const QString targetDir = QDir(m_userDir).absoluteFilePath(package.manifest.id);
    const QFileInfo targetInfo(targetDir);
    if (targetInfo.exists() || targetInfo.isSymLink()) {
        preview.alreadyInstalled = true;
        PluginPackage existing;
        QString existingError;
        if (!targetInfo.isSymLink()
            && loadPluginPackageFromDirectory(targetDir, &existing, &existingError)) {
            preview.installedVersion = existing.manifest.version;
            QString cmpError;
            const int cmp = compareSemVer(package.manifest.version, existing.manifest.version,
                                          &cmpError);
            preview.upgrade = cmpError.isEmpty() && cmp > 0;
        }
    }

    preview.ok = true;
    preview.error.clear();
    return preview;
}

bool PluginManager::validatePackageTemplates(const PluginPackage& package, QString* error,
                                             int* templateCount)
{
    int count = 0;
    for (const QString& templatePath : package.manifest.templateFiles) {
        if (!package.files.contains(templatePath)) {
            writeError(error, QStringLiteral("manifest 引用的模板文件不存在：%1").arg(templatePath));
            return false;
        }
        TemplateSharePackage sharePackage;
        QString parseError;
        if (!TemplateStore::parseSharePackage(package.files.value(templatePath), &sharePackage,
                                              &parseError)) {
            writeError(error, QStringLiteral("模板文件 %1 无效：%2").arg(templatePath, parseError));
            return false;
        }
        count += sharePackage.templates.size();
    }
    if (templateCount) {
        *templateCount = count;
    }
    clearError(error);
    return true;
}

PluginInstallResult PluginManager::installPlugin(const QString& packagePath,
                                                 bool enableAfterInstall, bool allowUpgrade,
                                                 TemplateImportConflictPolicy policy)
{
    PluginInstallResult result;
    auto fail = [&result](const QString& message) {
        result.ok = false;
        result.error = message;
        return result;
    };

    rescanInternal();

    PluginPackage package;
    QString error;
    if (!loadPluginPackage(packagePath, &package, &error)) {
        return fail(error);
    }
    int templateCount = 0;
    if (!validatePackageTemplates(package, &error, &templateCount)) {
        return fail(error);
    }
    const PluginManifest& manifest = package.manifest;
    const QString incompat = compatibilityError(manifest);
    if (enableAfterInstall && !incompat.isEmpty()) {
        return fail(incompat);
    }

    const int existingPrimary = primaryIndex(manifest.id);
    if (existingPrimary >= 0
        && m_entries.at(existingPrimary).source == PluginSource::Builtin) {
        return fail(QStringLiteral("插件 ID 与内置插件冲突，不能安装：%1").arg(manifest.id));
    }

    if (!QDir().mkpath(m_userDir)) {
        return fail(QStringLiteral("无法创建用户插件目录：%1").arg(m_userDir));
    }
    const QString targetName = manifest.id;
    const QString targetDir = QDir(m_userDir).absoluteFilePath(targetName);
    const QFileInfo targetInfo(targetDir);
    bool upgrading = false;
    if (targetInfo.exists() || targetInfo.isSymLink()) {
        if (targetInfo.isSymLink()) {
            return fail(QStringLiteral("目标插件目录是符号链接，拒绝覆盖：%1").arg(targetDir));
        }
        if (!targetInfo.isDir()) {
            return fail(QStringLiteral("目标路径已存在且不是目录：%1").arg(targetDir));
        }
        if (!allowUpgrade) {
            return fail(QStringLiteral("插件已安装：%1（升级需要确认并允许升级）")
                            .arg(manifest.id));
        }
        PluginPackage existing;
        QString existingError;
        if (!loadPluginPackageFromDirectory(targetDir, &existing, &existingError)) {
            return fail(QStringLiteral("已存在的插件目录无效，拒绝覆盖：%1").arg(existingError));
        }
        if (existing.manifest.id != manifest.id) {
            return fail(QStringLiteral("目标插件目录内是其他插件（%1），拒绝覆盖")
                            .arg(existing.manifest.id));
        }
        QString cmpError;
        const int cmp = compareSemVer(manifest.version, existing.manifest.version, &cmpError);
        if (!cmpError.isEmpty()) {
            return fail(QStringLiteral("无法比较插件版本：%1").arg(cmpError));
        }
        if (cmp <= 0) {
            return fail(QStringLiteral("同 ID 插件已安装，新版本必须更高（当前 %1，待安装 %2）")
                            .arg(existing.manifest.version, manifest.version));
        }
        upgrading = true;
    }

    const State oldState = m_state;
    const bool hadOldRecord = oldState.plugins.contains(manifest.id);
    const StateRecord oldRecord = oldState.plugins.value(manifest.id);

    const QString uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString tempName = QStringLiteral(".tmp-%1").arg(uuid);
    const QString tempDir = QDir(m_userDir).absoluteFilePath(tempName);
    if (!QDir().mkpath(tempDir)) {
        return fail(QStringLiteral("无法创建临时安装目录：%1").arg(tempDir));
    }
    auto cleanupTemp = [&tempDir]() { QDir(tempDir).removeRecursively(); };

    // 写入隐藏临时目录（逐文件校验目标不越界）
    for (auto it = package.files.constBegin(); it != package.files.constEnd(); ++it) {
        const QString relPath = it.key();
        QString pathError;
        if (!isSafeRelativePath(relPath, &pathError)) {
            cleanupTemp();
            return fail(QStringLiteral("插件包文件路径不安全：%1（%2）").arg(relPath, pathError));
        }
        const QString destination = QDir(tempDir).absoluteFilePath(relPath);
        if (!pathInsideDirectory(destination, tempDir)) {
            cleanupTemp();
            return fail(QStringLiteral("插件包写入路径越界：%1").arg(relPath));
        }
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            cleanupTemp();
            return fail(QStringLiteral("无法创建插件子目录：%1").arg(relPath));
        }
        QSaveFile file(destination);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            const QString fileError = file.errorString();
            cleanupTemp();
            return fail(QStringLiteral("写入插件文件失败：%1（%2）").arg(relPath, fileError));
        }
        const QByteArray& bytes = it.value();
        if (file.write(bytes) != bytes.size()) {
            const QString fileError = file.errorString();
            file.cancelWriting();
            cleanupTemp();
            return fail(QStringLiteral("写入插件文件失败：%1（%2）").arg(relPath, fileError));
        }
        if (!file.commit()) {
            const QString fileError = file.errorString();
            cleanupTemp();
            return fail(QStringLiteral("提交插件文件失败：%1（%2）").arg(relPath, fileError));
        }
    }

    // 写入后再次校验目录结构
    {
        PluginPackage verify;
        QString verifyError;
        if (!loadPluginPackageFromDirectory(tempDir, &verify, &verifyError)
            || verify.manifest.id != manifest.id) {
            cleanupTemp();
            return fail(QStringLiteral("写入后的插件目录校验失败：%1")
                            .arg(verifyError.isEmpty() ? QStringLiteral("清单不一致")
                                                       : verifyError));
        }
    }

    QDir userDirObj(m_userDir);
    QString backupName;
    QString backupDir;
    if (upgrading) {
        backupName = QStringLiteral(".bak-%1").arg(uuid);
        backupDir = userDirObj.absoluteFilePath(backupName);
        if (!userDirObj.rename(targetName, backupName)) {
            cleanupTemp();
            return fail(QStringLiteral("备份现有插件目录失败：%1").arg(targetDir));
        }
    }
    if (!userDirObj.rename(tempName, targetName)) {
        cleanupTemp();
        if (upgrading) {
            userDirObj.rename(backupName, targetName);
        }
        return fail(QStringLiteral("安装插件目录失败（无法移动到 %1）").arg(targetDir));
    }

    auto restoreOldDirectory = [&]() {
        QDir(targetDir).removeRecursively();
        if (upgrading) {
            userDirObj.rename(backupName, targetName);
        }
        cleanupTemp();
    };

    // 写入基础状态记录
    StateRecord record;
    if (upgrading && hadOldRecord && oldRecord.source == PluginSource::User) {
        record = oldRecord;
    } else {
        record = StateRecord();
        record.enabled = false;
        record.source = PluginSource::User;
        record.templatesApplied = false;
    }
    record.source = PluginSource::User;
    record.version = manifest.version;
    record.sha256 = package.sha256;
    record.name = manifest.name;
    m_state.plugins.insert(manifest.id, record);
    QString stateError;
    if (!saveState(&stateError)) {
        m_state = oldState;
        restoreOldDirectory();
        return fail(QStringLiteral("保存插件状态失败：%1").arg(stateError));
    }

    rescanInternal();

    PluginInstallResult summary;
    if (enableAfterInstall) {
        QString enableError;
        if (!enablePluginInternal(manifest.id, policy, &summary, &enableError)) {
            QDir(targetDir).removeRecursively();
            if (upgrading) {
                userDirObj.rename(backupName, targetName);
            }
            m_state = oldState;
            saveState(nullptr);
            cleanupTemp();
            rescanInternal();
            return fail(QStringLiteral("安装后启用失败：%1").arg(enableError));
        }
    }

    if (upgrading && !backupDir.isEmpty()) {
        QDir(backupDir).removeRecursively();
    }

    rescanInternal();
    const int finalIndex = primaryIndex(manifest.id);
    const bool enabledNow = finalIndex >= 0
        && m_entries.at(finalIndex).status == PluginStatus::Enabled;

    result.ok = true;
    result.error.clear();
    result.pluginId = manifest.id;
    result.installedPath = targetDir;
    result.upgraded = upgrading;
    result.enabled = enabledNow;
    result.sha256 = package.sha256;
    result.total = summary.total;
    result.imported = summary.imported;
    result.renamed = summary.renamed;
    result.overwritten = summary.overwritten;
    result.skipped = summary.skipped;
    result.warnings = summary.warnings;

    emit pluginsChanged();
    emit commandsChanged();
    emit exportStylesChanged();
    emit themesChanged();
    if (enableAfterInstall && templateCount > 0 && summary.total > 0) {
        emit templatesChanged();
    }
    emit statusMessage(QStringLiteral("%1插件：%2")
                           .arg(upgrading ? QStringLiteral("已升级") : QStringLiteral("已安装"),
                                manifest.name));
    return result;
}

bool PluginManager::enablePlugin(const QString& id, TemplateImportConflictPolicy policy,
                                 QString* error, PluginInstallResult* summaryOut)
{
    PluginInstallResult summary;
    QString enableError;
    if (!enablePluginInternal(id, policy, &summary, &enableError)) {
        writeError(error, enableError);
        return false;
    }
    QString pluginName;
    const int idx = primaryIndex(id);
    if (idx >= 0) {
        pluginName = m_entries.at(idx).name;
    }
    rescanInternal();
    emit pluginsChanged();
    emit commandsChanged();
    emit exportStylesChanged();
    emit themesChanged();
    if (summary.total > 0) {
        emit templatesChanged();
    }
    emit statusMessage(QStringLiteral("已启用插件：%1").arg(pluginName.isEmpty() ? id : pluginName));
    if (summaryOut) {
        *summaryOut = summary;
    }
    clearError(error);
    return true;
}

bool PluginManager::enablePluginInternal(const QString& id, TemplateImportConflictPolicy policy,
                                         PluginInstallResult* summary, QString* error)
{
    auto fail = [error](const QString& message) {
        writeError(error, message);
        return false;
    };

    if (policy != TemplateImportConflictPolicy::Skip
        && policy != TemplateImportConflictPolicy::Rename
        && policy != TemplateImportConflictPolicy::Overwrite) {
        return fail(QStringLiteral("未知的模板冲突处理策略"));
    }

    const int index = primaryIndex(id);
    if (index < 0) {
        return fail(QStringLiteral("未找到插件：%1").arg(id));
    }
    const PluginEntry entry = m_entries.at(index);
    if (entry.policyDisabled) {
        return fail(QStringLiteral("插件已被策略禁用：%1").arg(id));
    }
    if (entry.status == PluginStatus::Incompatible) {
        return fail(entry.error.isEmpty() ? QStringLiteral("插件与当前版本不兼容") : entry.error);
    }
    if (entry.status == PluginStatus::Invalid) {
        return fail(entry.error.isEmpty() ? QStringLiteral("插件无效") : entry.error);
    }
    if (entry.status == PluginStatus::Missing) {
        return fail(QStringLiteral("插件目录已被移除：%1").arg(id));
    }
    if (entry.status == PluginStatus::Conflict) {
        return fail(QStringLiteral("插件存在 ID 冲突，不能启用：%1").arg(id));
    }
    if (entry.source == PluginSource::Builtin && isCopyleftLicense(entry.manifest.license)) {
        return fail(QStringLiteral("内置插件不允许使用 GPL/AGPL/LGPL 许可"));
    }
    const QString incompat = compatibilityError(entry.manifest);
    if (!incompat.isEmpty()) {
        return fail(incompat);
    }

    PluginPackage package;
    QString loadError;
    if (!loadPluginPackageFromDirectory(entry.sourcePath, &package, &loadError)) {
        return fail(loadError);
    }

    StateRecord record = m_state.plugins.value(id);
    const StateRecord oldRecord = record;
    const bool hadRecord = m_state.plugins.contains(id);
    PluginInstallResult localSummary;

    if (!record.templatesApplied) {
        if (!package.manifest.templateFiles.isEmpty()) {
            if (!m_store) {
                return fail(QStringLiteral("未配置模板存储，无法导入插件模板"));
            }
            int totalTemplates = 0;
            QString validateError;
            if (!validatePackageTemplates(package, &validateError, &totalTemplates)) {
                return fail(validateError);
            }

            auto rollbackStore = [this]() {
                return m_store ? m_store->load() : false;
            };

            QVector<TemplateRecord> applied;
            auto upsertApplied = [&applied](const TemplateRecord& rec) {
                for (int i = 0; i < applied.size(); ++i) {
                    if (applied.at(i).category == rec.category
                        && applied.at(i).name == rec.name) {
                        applied[i] = rec;
                        return;
                    }
                }
                applied.append(rec);
            };

            for (const QString& templateFile : package.manifest.templateFiles) {
                const QByteArray data = package.files.value(templateFile);
                TemplateSharePackage sharePackage;
                QString parseError;
                if (!TemplateStore::parseSharePackage(data, &sharePackage, &parseError)) {
                    const bool rolledBack = rollbackStore();
                    return fail(QStringLiteral("模板文件 %1 解析失败：%2%3")
                                    .arg(templateFile, parseError,
                                         rolledBack ? QString()
                                                    : QStringLiteral("（回滚失败，请重启应用）")));
                }
                for (const TemplateShareItem& share : sharePackage.templates) {
                    ++localSummary.total;
                    const QByteArray singleData = buildSingleShareJson(share);
                    const QVector<SnippetTemplate> before = m_store->all();
                    QString importError;
                    const TemplateImportResult importResult =
                        m_store->importSharePackage(singleData, policy, &importError);
                    if (!importResult.ok || !importError.isEmpty()) {
                        const bool rolledBack = rollbackStore();
                        const QString detail = importError.isEmpty()
                            ? (importResult.error.isEmpty() ? QStringLiteral("未知错误")
                                                            : importResult.error)
                            : importError;
                        return fail(QStringLiteral("导入模板失败：%1%2")
                                        .arg(detail,
                                             rolledBack ? QString()
                                                        : QStringLiteral("（回滚失败，请重启应用）")));
                    }
                    localSummary.imported += importResult.imported;
                    localSummary.renamed += importResult.renamed;
                    localSummary.overwritten += importResult.overwritten;
                    localSummary.skipped += importResult.skipped;
                    localSummary.warnings.append(importResult.warnings);

                    if (importResult.imported > 0) {
                        const QVector<SnippetTemplate> after = m_store->all();
                        SnippetTemplate added;
                        if (findAddedTemplate(before, after, &added)) {
                            TemplateRecord ref;
                            ref.category = added.category;
                            ref.name = added.name;
                            ref.contentSha256 = sha256Hex(added.content.toUtf8());
                            ref.sourceFile = templateFile;
                            upsertApplied(ref);
                        }
                    } else if (importResult.overwritten > 0) {
                        const QString category = share.category.trimmed().isEmpty()
                            ? QStringLiteral("模板")
                            : share.category.trimmed();
                        TemplateRecord ref;
                        ref.category = category;
                        ref.name = share.name.trimmed();
                        ref.contentSha256 = sha256Hex(share.content.toUtf8());
                        ref.sourceFile = templateFile;
                        upsertApplied(ref);
                    }
                }
            }

            if (!m_store->save()) {
                const bool rolledBack = rollbackStore();
                return fail(rolledBack
                                ? QStringLiteral("模板写入磁盘失败，已回滚内存中的导入结果")
                                : QStringLiteral("模板写入磁盘失败，无法从磁盘回滚，请重启应用检查模板"));
            }
            record.templates = applied;
        }
        record.templatesApplied = true;
    }

    record.enabled = true;
    record.source = entry.source;
    record.version = entry.manifest.version;
    record.sha256 = entry.sha256;
    record.name = entry.manifest.name;
    m_state.plugins.insert(id, record);

    QString stateError;
    if (!saveState(&stateError)) {
        if (hadRecord) {
            m_state.plugins.insert(id, oldRecord);
        } else {
            m_state.plugins.remove(id);
        }
        return fail(QStringLiteral("保存插件状态失败：%1").arg(stateError));
    }

    if (summary) {
        *summary = localSummary;
    }
    return true;
}

bool PluginManager::disablePlugin(const QString& id, QString* error)
{
    auto fail = [error](const QString& message) {
        writeError(error, message);
        return false;
    };
    const int index = primaryIndex(id);
    if (index < 0) {
        return fail(QStringLiteral("未找到插件：%1").arg(id));
    }
    const PluginEntry entry = m_entries.at(index);
    if (entry.policyDisabled) {
        return fail(QStringLiteral("插件已被策略禁用：%1").arg(id));
    }

    const bool hadRecord = m_state.plugins.contains(id);
    const StateRecord oldRecord = m_state.plugins.value(id);
    StateRecord record = oldRecord;
    if (!hadRecord) {
        record = StateRecord();
        record.source = entry.source;
        record.version = entry.version;
        record.sha256 = entry.sha256;
        record.name = entry.name;
        record.templatesApplied = false;
    }
    record.enabled = false;
    m_state.plugins.insert(id, record);
    QString stateError;
    if (!saveState(&stateError)) {
        if (hadRecord) {
            m_state.plugins.insert(id, oldRecord);
        } else {
            m_state.plugins.remove(id);
        }
        return fail(QStringLiteral("保存插件状态失败：%1").arg(stateError));
    }
    rescanInternal();
    emit pluginsChanged();
    emit commandsChanged();
    emit exportStylesChanged();
    emit themesChanged();
    const int retainedTemplates = record.templates.size();
    if (retainedTemplates > 0) {
        emit statusMessage(QStringLiteral("已停用插件：%1（已保留 %2 条模板）")
                               .arg(entry.name)
                               .arg(retainedTemplates));
    } else {
        emit statusMessage(QStringLiteral("已停用插件：%1").arg(entry.name));
    }
    clearError(error);
    return true;
}

bool PluginManager::uninstallPlugin(const QString& id, bool removeUnmodifiedTemplates,
                                    QString* error, int* removedTemplates,
                                    int* keptModifiedTemplates)
{
    if (removedTemplates) {
        *removedTemplates = 0;
    }
    if (keptModifiedTemplates) {
        *keptModifiedTemplates = 0;
    }
    auto fail = [error](const QString& message) {
        writeError(error, message);
        return false;
    };

    const int index = primaryIndex(id);
    if (index < 0) {
        return fail(QStringLiteral("未找到插件：%1").arg(id));
    }
    const PluginEntry entry = m_entries.at(index);
    if (entry.source == PluginSource::Builtin) {
        return fail(QStringLiteral("内置插件不可卸载：%1").arg(id));
    }
    if (entry.status == PluginStatus::Conflict) {
        return fail(QStringLiteral("冲突条目不可卸载：%1").arg(id));
    }

    const QString pluginDir = entry.sourcePath;
    const QFileInfo dirInfo(pluginDir);
    if (dirInfo.exists() || dirInfo.isSymLink()) {
        if (dirInfo.isSymLink()) {
            return fail(QStringLiteral("插件目录是符号链接，拒绝删除：%1").arg(pluginDir));
        }
        const QString userCanonical = QFileInfo(m_userDir).canonicalFilePath();
        const QString dirCanonical = dirInfo.canonicalFilePath();
        if (userCanonical.isEmpty() || dirCanonical.isEmpty()
            || !pathInsideDirectory(dirCanonical, userCanonical)) {
            return fail(QStringLiteral("拒绝删除用户插件目录之外的路径：%1").arg(pluginDir));
        }
    }

    int removed = 0;
    int kept = 0;
    if (removeUnmodifiedTemplates && m_store) {
        const StateRecord record = m_state.plugins.value(id);
        bool storeChanged = false;
        for (const TemplateRecord& ref : record.templates) {
            QString targetId;
            QString localHash;
            const QVector<SnippetTemplate> all = m_store->all();
            for (const SnippetTemplate& item : all) {
                if (item.category == ref.category && item.name == ref.name) {
                    targetId = item.id;
                    localHash = sha256Hex(item.content.toUtf8());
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
            m_store->load();
            return fail(QStringLiteral("移除插件模板写入磁盘失败，已回滚内存中的模板"));
        }
    }

    if (dirInfo.exists()) {
        if (!QDir(pluginDir).removeRecursively()) {
            return fail(QStringLiteral("无法删除插件目录：%1").arg(pluginDir));
        }
    }

    const State oldState = m_state;
    m_state.plugins.remove(id);
    QString stateError;
    if (!saveState(&stateError)) {
        m_state = oldState;
        return fail(QStringLiteral("插件目录已删除，但保存插件状态失败：%1").arg(stateError));
    }

    rescanInternal();
    if (removedTemplates) {
        *removedTemplates = removed;
    }
    if (keptModifiedTemplates) {
        *keptModifiedTemplates = kept;
    }
    emit pluginsChanged();
    emit commandsChanged();
    emit exportStylesChanged();
    emit themesChanged();
    if (removed > 0) {
        emit templatesChanged();
    }
    QString uninstallMessage = QStringLiteral("已卸载插件：%1").arg(entry.name);
    if (removed > 0 || kept > 0) {
        uninstallMessage = QStringLiteral("已卸载插件：%1（移除 %2 条模板，保留 %3 条本地修改）")
                               .arg(entry.name)
                               .arg(removed)
                               .arg(kept);
    }
    emit statusMessage(uninstallMessage);
    clearError(error);
    return true;
}

void PluginManager::rescanInternal()
{
    loadState();
    m_entries.clear();

    QSet<QString> claimedBuiltin;
    QSet<QString> claimedUser;

    auto processSource = [this, &claimedBuiltin, &claimedUser](PluginSource source,
                                                               const QString& root) {
        const QFileInfoList entries = listPluginDirectories(root);
        for (const QFileInfo& info : entries) {
            const QString dirPath = info.absoluteFilePath();
            const QString fallbackId = info.fileName();
            PluginEntry entry;
            entry.id = fallbackId;
            entry.name = fallbackId;
            entry.source = source;
            entry.sourcePath = dirPath;
            entry.status = PluginStatus::Invalid;

            if (info.isSymLink()) {
                entry.error = QStringLiteral("插件目录不能是符号链接：%1").arg(dirPath);
                m_entries.append(entry);
                continue;
            }

            PluginPackage package;
            QString loadError;
            if (!loadPluginPackageFromDirectory(dirPath, &package, &loadError)) {
                entry.error = loadError;
                m_entries.append(entry);
                continue;
            }
            entry.id = package.manifest.id;
            entry.idFromManifest = true;
            entry.name = package.manifest.name;
            entry.version = package.manifest.version;
            entry.author = package.manifest.author;
            entry.license = package.manifest.license;
            entry.description = package.manifest.description;
            entry.licenseWarning = package.manifest.licenseWarning;
            entry.sha256 = package.sha256;
            entry.manifest = package.manifest;

            if (source == PluginSource::Builtin
                && isCopyleftLicense(package.manifest.license)) {
                entry.error = QStringLiteral("内置插件不允许使用 GPL/AGPL/LGPL 许可：%1")
                                  .arg(package.manifest.license);
                m_entries.append(entry);
                continue;
            }

            if (source == PluginSource::Builtin) {
                if (claimedBuiltin.contains(entry.id)) {
                    entry.status = PluginStatus::Conflict;
                    entry.error = QStringLiteral("内置插件目录内存在重复 ID，已忽略：%1")
                                      .arg(entry.id);
                    m_entries.append(entry);
                    continue;
                }
                claimedBuiltin.insert(entry.id);
            } else {
                if (claimedBuiltin.contains(entry.id)) {
                    entry.status = PluginStatus::Conflict;
                    entry.error = QStringLiteral("与内置插件 ID 冲突，已忽略：%1").arg(entry.id);
                    m_entries.append(entry);
                    continue;
                }
                if (claimedUser.contains(entry.id)) {
                    entry.status = PluginStatus::Conflict;
                    entry.error = QStringLiteral("用户插件目录内存在重复 ID，已忽略：%1")
                                      .arg(entry.id);
                    m_entries.append(entry);
                    continue;
                }
                claimedUser.insert(entry.id);
            }

            if (m_state.disabledIds.contains(entry.id)) {
                entry.status = PluginStatus::Disabled;
                entry.policyDisabled = true;
                entry.error = QStringLiteral("已按策略禁用");
                m_entries.append(entry);
                continue;
            }

            const QString incompat = compatibilityError(package.manifest);
            if (!incompat.isEmpty()) {
                entry.status = PluginStatus::Incompatible;
                entry.error = incompat;
                m_entries.append(entry);
                continue;
            }

            bool enabled = source == PluginSource::Builtin;
            const auto recordIt = m_state.plugins.constFind(entry.id);
            if (recordIt != m_state.plugins.constEnd()) {
                enabled = recordIt->enabled;
            }
            entry.status = enabled ? PluginStatus::Enabled : PluginStatus::Disabled;
            m_entries.append(entry);
        }
    };

    processSource(PluginSource::Builtin, m_builtinDir);
    processSource(PluginSource::User, m_userDir);

    // 已启用但目录被外部移除 -> Missing
    for (auto it = m_state.plugins.constBegin(); it != m_state.plugins.constEnd(); ++it) {
        const QString& id = it.key();
        const StateRecord& record = it.value();
        if (!record.enabled) {
            continue;
        }
        if (claimedBuiltin.contains(id) || claimedUser.contains(id)) {
            continue;
        }
        if (m_state.disabledIds.contains(id)) {
            continue;
        }
        PluginEntry entry;
        entry.id = id;
        entry.idFromManifest = true;
        entry.name = record.name.isEmpty() ? id : record.name;
        entry.version = record.version;
        entry.source = record.source;
        entry.sha256 = record.sha256;
        entry.sourcePath = QDir(record.source == PluginSource::Builtin ? m_builtinDir
                                                                       : m_userDir)
                               .absoluteFilePath(id);
        entry.status = PluginStatus::Missing;
        entry.error = QStringLiteral("插件目录已被移除");
        m_entries.append(entry);
    }

    std::sort(m_entries.begin(), m_entries.end(),
              [](const PluginEntry& a, const PluginEntry& b) {
                  if (a.id != b.id) {
                      return a.id < b.id;
                  }
                  if (a.idFromManifest != b.idFromManifest) {
                      return a.idFromManifest;
                  }
                  if (a.source != b.source) {
                      return a.source == PluginSource::Builtin;
                  }
                  if (a.status != b.status) {
                      return static_cast<int>(a.status) < static_cast<int>(b.status);
                  }
                  return a.sourcePath < b.sourcePath;
              });
}

int PluginManager::primaryIndex(const QString& id) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        const PluginEntry& entry = m_entries.at(i);
        if (entry.id == id && entry.idFromManifest && entry.source == PluginSource::Builtin
            && entry.status != PluginStatus::Conflict) {
            return i;
        }
    }
    for (int i = 0; i < m_entries.size(); ++i) {
        const PluginEntry& entry = m_entries.at(i);
        if (entry.id == id && entry.idFromManifest && entry.source == PluginSource::User
            && entry.status != PluginStatus::Conflict) {
            return i;
        }
    }
    return -1;
}

bool PluginManager::loadState()
{
    m_state = State();
    QJsonObject root;
    if (!readStateJson(m_stateFile, &root)) {
        return false;
    }
    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble() || versionValue.toDouble() != 1.0) {
        return false;
    }

    const QJsonValue disabledValue = root.value(QStringLiteral("disabledIds"));
    if (disabledValue.isArray()) {
        for (const QJsonValue& value : disabledValue.toArray()) {
            if (!value.isString()) {
                continue;
            }
            const QString id = value.toString().trimmed();
            if (!id.isEmpty() && !m_state.disabledIds.contains(id)) {
                m_state.disabledIds.append(id);
            }
        }
    }

    const QJsonValue pluginsValue = root.value(QStringLiteral("plugins"));
    if (!pluginsValue.isObject()) {
        return true;
    }
    const QJsonObject pluginsObj = pluginsValue.toObject();
    for (auto it = pluginsObj.constBegin(); it != pluginsObj.constEnd(); ++it) {
        if (!it.value().isObject()) {
            continue;
        }
        const QJsonObject obj = it.value().toObject();
        StateRecord record;
        record.enabled = obj.value(QStringLiteral("enabled")).toBool(false);
        record.source = obj.value(QStringLiteral("source")).toString() == QStringLiteral("builtin")
            ? PluginSource::Builtin
            : PluginSource::User;
        record.version = obj.value(QStringLiteral("version")).toString();
        record.sha256 = obj.value(QStringLiteral("sha256")).toString();
        record.name = obj.value(QStringLiteral("name")).toString();
        record.templatesApplied = obj.value(QStringLiteral("templatesApplied")).toBool(false);
        const QJsonValue templatesValue = obj.value(QStringLiteral("templates"));
        if (templatesValue.isArray()) {
            for (const QJsonValue& tValue : templatesValue.toArray()) {
                if (!tValue.isObject()) {
                    continue;
                }
                const QJsonObject tObj = tValue.toObject();
                const QString category = tObj.value(QStringLiteral("category")).toString().trimmed();
                const QString name = tObj.value(QStringLiteral("name")).toString().trimmed();
                if (category.isEmpty() || name.isEmpty()) {
                    continue;
                }
                TemplateRecord ref;
                ref.category = category;
                ref.name = name;
                ref.contentSha256 = tObj.value(QStringLiteral("contentSha256")).toString();
                ref.sourceFile = tObj.value(QStringLiteral("sourceFile")).toString();
                record.templates.append(ref);
            }
        }
        m_state.plugins.insert(it.key(), record);
    }
    return true;
}

bool PluginManager::saveState(QString* error) const
{
    if (m_stateFile.trimmed().isEmpty()) {
        writeError(error, QStringLiteral("插件状态文件路径为空"));
        return false;
    }
    const QString parentDir = QFileInfo(m_stateFile).absolutePath();
    if (parentDir.isEmpty() || !QDir().mkpath(parentDir)) {
        writeError(error, QStringLiteral("无法创建插件状态目录：%1").arg(parentDir));
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    QJsonArray disabledArray;
    for (const QString& id : m_state.disabledIds) {
        disabledArray.append(id);
    }
    root.insert(QStringLiteral("disabledIds"), disabledArray);

    QJsonObject pluginsObj;
    QStringList ids = m_state.plugins.keys();
    std::sort(ids.begin(), ids.end());
    for (const QString& id : ids) {
        const StateRecord record = m_state.plugins.value(id);
        QJsonObject obj;
        obj.insert(QStringLiteral("enabled"), record.enabled);
        obj.insert(QStringLiteral("source"),
                   record.source == PluginSource::Builtin ? QStringLiteral("builtin")
                                                          : QStringLiteral("user"));
        obj.insert(QStringLiteral("version"), record.version);
        obj.insert(QStringLiteral("sha256"), record.sha256);
        obj.insert(QStringLiteral("name"), record.name);
        obj.insert(QStringLiteral("templatesApplied"), record.templatesApplied);
        QJsonArray templatesArray;
        for (const TemplateRecord& ref : record.templates) {
            QJsonObject tObj;
            tObj.insert(QStringLiteral("category"), ref.category);
            tObj.insert(QStringLiteral("name"), ref.name);
            tObj.insert(QStringLiteral("contentSha256"), ref.contentSha256);
            if (!ref.sourceFile.isEmpty()) {
                tObj.insert(QStringLiteral("sourceFile"), ref.sourceFile);
            }
            templatesArray.append(tObj);
        }
        obj.insert(QStringLiteral("templates"), templatesArray);
        pluginsObj.insert(id, obj);
    }
    root.insert(QStringLiteral("plugins"), pluginsObj);

    QSaveFile file(m_stateFile);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        writeError(error, QStringLiteral("无法写入插件状态文件：%1").arg(file.errorString()));
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        const QString fileError = file.errorString();
        file.cancelWriting();
        writeError(error, QStringLiteral("写入插件状态文件失败：%1").arg(fileError));
        return false;
    }
    if (!file.commit()) {
        writeError(error, QStringLiteral("提交插件状态文件失败：%1").arg(file.errorString()));
        return false;
    }
    clearError(error);
    return true;
}

} // namespace qingmo
