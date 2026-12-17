// QingMo - 插件管理对话框实现
#include "ui/pluginmanagerdialog.h"

#include "extensions/pluginmanifest.h"
#include "ui/appicons.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace qingmo {

namespace {

/** 空字符串时返回占位文本。 */
QString orPlaceholder(const QString& value, const QString& placeholder)
{
    const QString trimmed = value.trimmed();
    return trimmed.isEmpty() ? placeholder : trimmed;
}

/** 截取名称列表用于摘要展示。 */
QString joinNames(const QStringList& names, int maxCount = 4)
{
    QStringList cleaned;
    for (const QString& name : names) {
        if (!name.trimmed().isEmpty()) {
            cleaned.append(name.trimmed());
        }
    }
    if (cleaned.isEmpty()) {
        return QString();
    }
    if (cleaned.size() <= maxCount) {
        return cleaned.join(QStringLiteral("、"));
    }
    return cleaned.mid(0, maxCount).join(QStringLiteral("、"))
        + QStringLiteral(" 等 %1 项").arg(cleaned.size());
}

/** 构造分组小标题。 */
QLabel* makeSectionLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setProperty("section", true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

/** 构造表单字段名标签。 */
QLabel* makeFieldLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setProperty("fieldLabel", true);
    label->setTextFormat(Qt::PlainText);
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    return label;
}

/** 构造可复制的值标签。 */
QLabel* makeValueLabel(const QString& text, QWidget* parent, bool selectable = false)
{
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    if (selectable) {
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    }
    return label;
}

/** 构造可复制横幅。 */
QLabel* makeBanner(const QString& objectName, QWidget* parent)
{
    auto* label = new QLabel(parent);
    if (!objectName.isEmpty()) {
        label->setObjectName(objectName);
    }
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    label->setProperty("banner", QStringLiteral("plain"));
    return label;
}

/** 创建带滚动区的卡片内容容器，返回内容容器与布局。 */
QWidget* makeCardScrollArea(QWidget* parent, const QString& scrollObjectName,
                            QVBoxLayout** outLayout)
{
    auto* scroll = new QScrollArea(parent);
    scroll->setObjectName(scrollObjectName);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFocusPolicy(Qt::NoFocus);
    scroll->viewport()->setAutoFillBackground(false);
    auto* card = new QFrame(scroll);
    card->setProperty("extCard", true);
    auto* content = new QWidget(card);
    content->setAutoFillBackground(false);
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(14, 12, 14, 12);
    contentLayout->setSpacing(8);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->addWidget(content);
    scroll->setWidget(card);
    if (outLayout) {
        *outLayout = contentLayout;
    }
    return scroll;
}

/** 向网格追加一行字段。 */
void addGridRow(QGridLayout* grid, const QString& field, QWidget* value)
{
    const int row = grid->rowCount();
    QWidget* parent = value ? value->parentWidget() : nullptr;
    grid->addWidget(makeFieldLabel(field, parent), row, 0, Qt::AlignLeft | Qt::AlignTop);
    grid->addWidget(value, row, 1);
}

/** 冲突策略下拉框统一填充。 */
void fillPolicyCombo(QComboBox* combo, bool includeOverwrite)
{
    combo->addItem(QStringLiteral("重命名新模板（推荐）"),
                   static_cast<int>(TemplateImportConflictPolicy::Rename));
    combo->addItem(QStringLiteral("跳过同名模板"),
                   static_cast<int>(TemplateImportConflictPolicy::Skip));
    if (includeOverwrite) {
        combo->addItem(QStringLiteral("覆盖本地同名模板"),
                       static_cast<int>(TemplateImportConflictPolicy::Overwrite));
    }
    combo->setCurrentIndex(0);
}

/** 从下拉框数据读取冲突策略。 */
TemplateImportConflictPolicy policyFromCombo(const QComboBox* combo)
{
    if (!combo) {
        return TemplateImportConflictPolicy::Rename;
    }
    bool ok = false;
    const int value = combo->currentData().toInt(&ok);
    if (!ok) {
        return TemplateImportConflictPolicy::Rename;
    }
    switch (value) {
    case static_cast<int>(TemplateImportConflictPolicy::Skip):
        return TemplateImportConflictPolicy::Skip;
    case static_cast<int>(TemplateImportConflictPolicy::Overwrite):
        return TemplateImportConflictPolicy::Overwrite;
    default:
        return TemplateImportConflictPolicy::Rename;
    }
}

/** 列表项保存插件来源路径的数据角色（区分同 ID 冲突条目）。 */
constexpr int kPluginPathRole = Qt::UserRole + 20;

/** 插件状态徽标色调。 */
QString toneForStatus(PluginStatus status, bool policyDisabled)
{
    switch (status) {
    case PluginStatus::Enabled:
        return QStringLiteral("success");
    case PluginStatus::Disabled:
        return policyDisabled ? QStringLiteral("warning") : QStringLiteral("muted");
    case PluginStatus::Incompatible:
        return QStringLiteral("warning");
    case PluginStatus::Invalid:
    case PluginStatus::Conflict:
    case PluginStatus::Missing:
        return QStringLiteral("error");
    }
    return QStringLiteral("muted");
}

/** 权限中文摘要。 */
QString describePermissions(const PluginManifest& manifest)
{
    if (manifest.permissions.isEmpty()) {
        return QStringLiteral("无额外权限");
    }
    QStringList parts;
    const QStringList names = pluginPermissionNames(manifest.permissions);
    for (const QString& name : names) {
        parts.append(QStringLiteral("%1（%2）")
                         .arg(permissionDisplayLabel(name), permissionDescription(name)));
    }
    return parts.join(QStringLiteral("、"));
}

/** 插件贡献摘要（模板数/命令数与名称）。 */
QString describeContribution(const PluginEntry& entry, const PluginPackagePreview* preview)
{
    const int commandCount = entry.idFromManifest ? entry.manifest.commands.size() : 0;
    QStringList commandTitles;
    if (entry.idFromManifest) {
        for (const PluginCommand& command : entry.manifest.commands) {
            commandTitles.append(command.title);
        }
    }
    const int templateCount = preview && preview->ok ? preview->templateCount : 0;
    const QStringList templateNames = preview && preview->ok ? preview->templateNames : QStringList();
    QStringList parts;
    QString templatePart = QStringLiteral("%1 个模板").arg(templateCount);
    if (!templateNames.isEmpty()) {
        templatePart += QStringLiteral("（%1）").arg(joinNames(templateNames, 4));
    }
    QString commandPart = QStringLiteral("%1 个命令").arg(commandCount);
    if (!commandTitles.isEmpty()) {
        commandPart += QStringLiteral("（%1）").arg(joinNames(commandTitles, 4));
    }
    parts << templatePart << commandPart;
    const int themeCount = preview && preview->ok ? preview->themeCount
                                                  : (entry.idFromManifest ? entry.manifest.themes.size() : 0);
    if (themeCount > 0) {
        parts << QStringLiteral("%1 个主题").arg(themeCount);
    }
    const int styleCount = preview && preview->ok
        ? preview->exportStyleCount
        : (entry.idFromManifest ? entry.manifest.exportStyles.size() : 0);
    if (styleCount > 0) {
        const int styleBytes = preview && preview->ok ? preview->exportStyleBytes : 0;
        parts << QStringLiteral("导出样式 %1 项%2")
                     .arg(styleCount)
                     .arg(styleBytes > 0 ? QStringLiteral("（%1）").arg(humanReadableBytes(styleBytes))
                                         : QString());
    }
    QString text = parts.join(QStringLiteral(" · "));
    if (preview && preview->ok && preview->conflictingTemplateCount > 0) {
        text += QStringLiteral("；与本地同名模板冲突 %1 条").arg(preview->conflictingTemplateCount);
    }
    return text;
}

/** 安装成功后的中文摘要。 */
QString installSummaryText(const PluginInstallResult& result, const QString& name)
{
    QString msg = result.upgraded ? QStringLiteral("已升级插件：%1") : QStringLiteral("已安装插件：%1");
    msg = msg.arg(name);
    if (result.enabled) {
        if (result.total > 0) {
            msg += QStringLiteral("（导入 %1 条模板，重命名 %2，覆盖 %3，跳过 %4）")
                       .arg(result.imported)
                       .arg(result.renamed)
                       .arg(result.overwritten)
                       .arg(result.skipped);
        }
        if (!result.warnings.isEmpty()) {
            msg += QStringLiteral("；") + result.warnings.join(QStringLiteral("；"));
        }
    } else {
        msg += QStringLiteral("（已安装，默认未启用）");
    }
    return msg;
}

} // namespace

// ============================ PluginInstallConfirmDialog ============================

PluginInstallConfirmDialog::PluginInstallConfirmDialog(const PluginPackagePreview& preview,
                                                       QWidget* parent)
    : QDialog(parent)
    , m_preview(preview)
{
    setObjectName(QStringLiteral("PluginInstallConfirmDialog"));
    setWindowTitle(QStringLiteral("安装插件"));
    resize(560, 480);
    setMinimumSize(480, 380);
    setModal(true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    const QString displayName = preview.ok ? preview.manifest.name
                                           : QFileInfo(preview.sourcePath).fileName();
    auto* title = new QLabel(preview.ok ? QStringLiteral("安装“%1”").arg(orPlaceholder(displayName,
                                                                                       QStringLiteral("插件")))
                                        : QStringLiteral("无法安装此插件包"),
                             this);
    title->setObjectName(QStringLiteral("PluginInstallTitle"));
    title->setTextFormat(Qt::PlainText);
    title->setWordWrap(true);
    root->addWidget(title);

    auto* subtitle = new QLabel(QStringLiteral("请确认来源、权限与模板影响；新装第三方插件默认不启用。"), this);
    subtitle->setProperty("subtitle", true);
    subtitle->setTextFormat(Qt::PlainText);
    subtitle->setWordWrap(true);
    root->addWidget(subtitle);

    QVBoxLayout* contentLayout = nullptr;
    QWidget* scroll = makeCardScrollArea(this, QStringLiteral("PluginInstallScroll"), &contentLayout);
    root->addWidget(scroll, 1);

    m_errorBanner = makeBanner(QStringLiteral("PluginInstallErrorBanner"),
                               contentLayout->parentWidget());
    setBannerTone(m_errorBanner, QStringLiteral("error"));
    m_errorBanner->setVisible(false);
    contentLayout->addWidget(m_errorBanner);

    m_compatBanner = makeBanner(QStringLiteral("PluginInstallCompatBanner"),
                                contentLayout->parentWidget());
    setBannerTone(m_compatBanner, QStringLiteral("warning"));
    m_compatBanner->setVisible(false);
    contentLayout->addWidget(m_compatBanner);

    m_installNote = makeBanner(QStringLiteral("PluginInstallNoteBanner"),
                               contentLayout->parentWidget());
    setBannerTone(m_installNote, QStringLiteral("info"));
    m_installNote->setVisible(false);
    contentLayout->addWidget(m_installNote);

    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);

    if (!preview.ok) {
        m_errorBanner->setText(QStringLiteral("错误：%1").arg(orPlaceholder(preview.error,
                                                                            QStringLiteral("插件包无效"))));
        m_errorBanner->setVisible(true);
        addGridRow(grid, QStringLiteral("来源路径"),
                   makeValueLabel(orPlaceholder(preview.sourcePath, QStringLiteral("—")),
                                  contentLayout->parentWidget(), true));
    } else {
        addGridRow(grid, QStringLiteral("名称"),
                   makeValueLabel(preview.manifest.name, contentLayout->parentWidget()));
        addGridRow(grid, QStringLiteral("ID"),
                   makeValueLabel(preview.manifest.id, contentLayout->parentWidget(), true));
        addGridRow(grid, QStringLiteral("版本"),
                   makeValueLabel(preview.manifest.version, contentLayout->parentWidget()));
        addGridRow(grid, QStringLiteral("作者"),
                   makeValueLabel(preview.manifest.author, contentLayout->parentWidget()));
        addGridRow(grid, QStringLiteral("许可"),
                   makeValueLabel(preview.manifest.license, contentLayout->parentWidget()));
        addGridRow(grid, QStringLiteral("来源路径"),
                   makeValueLabel(preview.sourcePath, contentLayout->parentWidget(), true));
        addGridRow(grid, QStringLiteral("包类型"),
                   makeValueLabel(preview.isDirectory ? QStringLiteral("目录包")
                                                      : QStringLiteral("单文件包（.qingmo-plugin）"),
                                  contentLayout->parentWidget()));
        auto* shaLabel = makeValueLabel(shortHashText(preview.sha256, 16),
                                        contentLayout->parentWidget(), true);
        shaLabel->setToolTip(preview.sha256);
        shaLabel->setAccessibleDescription(preview.sha256);
        addGridRow(grid, QStringLiteral("SHA-256"), shaLabel);
        addGridRow(grid, QStringLiteral("权限"),
                   makeValueLabel(describePermissions(preview.manifest),
                                  contentLayout->parentWidget()));
        PluginEntry entry;
        entry.idFromManifest = true;
        entry.manifest = preview.manifest;
        addGridRow(grid, QStringLiteral("贡献"),
                   makeValueLabel(describeContribution(entry, &preview),
                                  contentLayout->parentWidget()));

        const QString warning = preview.manifest.licenseWarning;
        if (!warning.isEmpty()) {
            auto* licenseBanner = makeBanner(QString(), contentLayout->parentWidget());
            setBannerTone(licenseBanner, QStringLiteral("warning"));
            licenseBanner->setText(QStringLiteral("许可提醒：%1").arg(warning));
            contentLayout->addWidget(licenseBanner);
        }
        if (!preview.compatible) {
            m_compatBanner->setText(QStringLiteral("不兼容：%1（仍可仅安装，但无法启用）")
                                        .arg(orPlaceholder(preview.incompatibilityReason,
                                                           QStringLiteral("版本不满足要求"))));
            m_compatBanner->setVisible(true);
        }
        if (preview.alreadyInstalled) {
            if (preview.upgrade) {
                setBannerTone(m_installNote, QStringLiteral("info"));
                m_installNote->setText(QStringLiteral("将升级已安装插件：%1 → %2")
                                           .arg(orPlaceholder(preview.installedVersion,
                                                              QStringLiteral("旧版本")),
                                                preview.manifest.version));
            } else {
                setBannerTone(m_installNote, QStringLiteral("warning"));
                m_installNote->setText(
                    QStringLiteral("已安装版本 %1；同一 ID 仅支持升级到更高版本，当前包不能安装。")
                        .arg(orPlaceholder(preview.installedVersion, QStringLiteral("未知"))));
            }
            m_installNote->setVisible(true);
        }
        if (preview.conflictingTemplateCount > 0) {
            auto* conflictBanner = makeBanner(QStringLiteral("PluginInstallConflictBanner"),
                                              contentLayout->parentWidget());
            setBannerTone(conflictBanner, QStringLiteral("warning"));
            QString names = joinNames(preview.conflictingTemplateNames, 6);
            conflictBanner->setText(
                QStringLiteral("有 %1 条模板与本地同名冲突%2；启用时按所选策略处理，默认重命名新模板。")
                    .arg(preview.conflictingTemplateCount)
                    .arg(names.isEmpty() ? QString() : QStringLiteral("：%1").arg(names)));
            contentLayout->addWidget(conflictBanner);
        }
    }
    contentLayout->addLayout(grid);

    const bool showPolicy = preview.ok && preview.compatible && preview.templateCount > 0
        && preview.conflictingTemplateCount > 0
        && (!preview.alreadyInstalled || preview.upgrade);
    m_policyRow = new QWidget(contentLayout->parentWidget());
    m_policyRow->setObjectName(QStringLiteral("PluginInstallPolicyRow"));
    auto* policyLayout = new QVBoxLayout(m_policyRow);
    policyLayout->setContentsMargins(0, 4, 0, 0);
    policyLayout->setSpacing(6);
    auto* policyLine = new QHBoxLayout();
    policyLine->setContentsMargins(0, 0, 0, 0);
    policyLine->setSpacing(10);
    policyLine->addWidget(makeFieldLabel(QStringLiteral("冲突处理"), m_policyRow));
    m_policyCombo = new ExtensionComboBox(m_policyRow);
    m_policyCombo->setObjectName(QStringLiteral("PluginInstallPolicyCombo"));
    fillPolicyCombo(m_policyCombo, true);
    m_policyCombo->setAccessibleName(QStringLiteral("模板冲突处理策略"));
    m_policyCombo->setAccessibleDescription(
        QStringLiteral("启用插件时与本地同名模板冲突的处理方式，默认重命名新模板"));
    policyLine->addWidget(m_policyCombo, 1);
    policyLayout->addLayout(policyLine);

    m_overwriteHint = new QLabel(
        QStringLiteral("覆盖会改写本地同名模板的描述与正文，请勾选下方确认后再启用。"), m_policyRow);
    m_overwriteHint->setTextFormat(Qt::PlainText);
    m_overwriteHint->setWordWrap(true);
    setBannerTone(m_overwriteHint, QStringLiteral("warning"));
    m_overwriteHint->setVisible(false);
    policyLayout->addWidget(m_overwriteHint);

    m_overwriteConfirm = new ExtensionCheckBox(
        QStringLiteral("我确认覆盖本地同名模板"), m_policyRow);
    m_overwriteConfirm->setObjectName(QStringLiteral("PluginInstallOverwriteConfirm"));
    m_overwriteConfirm->setAccessibleName(QStringLiteral("确认覆盖本地同名模板"));
    m_overwriteConfirm->setAccessibleDescription(
        QStringLiteral("勾选后才允许以覆盖策略安装并启用插件"));
    m_overwriteConfirm->setVisible(false);
    policyLayout->addWidget(m_overwriteConfirm);
    m_policyRow->setVisible(showPolicy);
    contentLayout->addWidget(m_policyRow);

    contentLayout->addStretch(1);

    auto* buttonRow = new QHBoxLayout();
    buttonRow->setContentsMargins(0, 2, 0, 0);
    buttonRow->setSpacing(8);
    m_cancelButton = new QPushButton(preview.ok ? QStringLiteral("取消") : QStringLiteral("关闭"), this);
    m_cancelButton->setObjectName(QStringLiteral("PluginInstallCancelButton"));
    m_cancelButton->setAutoDefault(false);
    m_cancelButton->setAccessibleName(preview.ok ? QStringLiteral("取消安装") : QStringLiteral("关闭"));
    m_installOnlyButton = new QPushButton(QStringLiteral("仅安装"), this);
    m_installOnlyButton->setObjectName(QStringLiteral("PluginInstallOnlyButton"));
    m_installOnlyButton->setAutoDefault(false);
    m_installOnlyButton->setAccessibleName(QStringLiteral("仅安装插件"));
    m_installOnlyButton->setToolTip(QStringLiteral("仅安装到用户插件目录，保持禁用，稍后可再启用"));
    m_installEnableButton = new QPushButton(QStringLiteral("安装并启用"), this);
    m_installEnableButton->setObjectName(QStringLiteral("PluginInstallEnableButton"));
    m_installEnableButton->setAutoDefault(true);
    m_installEnableButton->setDefault(true);
    m_installEnableButton->setAccessibleName(QStringLiteral("安装并启用插件"));
    m_installEnableButton->setToolTip(QStringLiteral("安装后立即启用（视为同意所声明的权限）"));
    buttonRow->addWidget(m_cancelButton);
    buttonRow->addStretch(1);
    buttonRow->addWidget(m_installOnlyButton);
    buttonRow->addWidget(m_installEnableButton);
    root->addLayout(buttonRow);

    setTabOrder(m_cancelButton, m_installOnlyButton);
    setTabOrder(m_installOnlyButton, m_installEnableButton);
    if (m_policyCombo) {
        setTabOrder(m_policyCombo, m_overwriteConfirm);
        setTabOrder(m_overwriteConfirm, m_cancelButton);
    }

    connect(m_cancelButton, &QPushButton::clicked, this, [this]() { finishWith(Choice::Cancel); });
    connect(m_installOnlyButton, &QPushButton::clicked, this,
            [this]() { finishWith(Choice::InstallOnly); });
    connect(m_installEnableButton, &QPushButton::clicked, this,
            [this]() { finishWith(Choice::InstallAndEnable); });
    if (m_policyCombo) {
        connect(m_policyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { updatePolicyUi(); });
    }
    connect(m_overwriteConfirm, &QCheckBox::toggled, this, [this](bool) { updateActionButtons(); });

    m_theme = defaultExtensionUiTheme(this);
    setTheme(m_theme);
    updatePolicyUi();
}

PluginInstallConfirmDialog::~PluginInstallConfirmDialog() = default;

void PluginInstallConfirmDialog::setTheme(const Theme& theme)
{
    m_theme = theme;
    m_colors = applyExtensionUiTheme(this, theme);
    if (m_overwriteConfirm) {
        m_overwriteConfirm->setColors(m_colors);
    }
    updateIcons();
}

PluginInstallConfirmDialog::Choice PluginInstallConfirmDialog::choice() const
{
    return m_choice;
}

bool PluginInstallConfirmDialog::enableAfterInstall() const
{
    return m_choice == Choice::InstallAndEnable;
}

TemplateImportConflictPolicy PluginInstallConfirmDialog::conflictPolicy() const
{
    if (!m_policyCombo || !m_policyRow || m_policyRow->isHidden()) {
        return TemplateImportConflictPolicy::Rename;
    }
    return policyFromCombo(m_policyCombo);
}

QString PluginInstallConfirmDialog::packagePath() const
{
    return m_preview.sourcePath;
}

void PluginInstallConfirmDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateIcons();
}

void PluginInstallConfirmDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
    }
}

void PluginInstallConfirmDialog::updatePolicyUi()
{
    const bool overwrite = m_policyRow && !m_policyRow->isHidden() && m_policyCombo
        && conflictPolicy() == TemplateImportConflictPolicy::Overwrite;
    if (m_overwriteConfirm) {
        QSignalBlocker blocker(m_overwriteConfirm);
        m_overwriteConfirm->setVisible(overwrite);
        if (!overwrite) {
            m_overwriteConfirm->setChecked(false);
        }
    }
    if (m_overwriteHint) {
        m_overwriteHint->setVisible(overwrite);
    }
    if (overwrite && m_overwriteConfirm) {
        QTimer::singleShot(0, this, [this]() {
            if (!m_overwriteConfirm || !m_overwriteConfirm->isVisible()) {
                return;
            }
            if (auto* scroll = findChild<QScrollArea*>(QStringLiteral("PluginInstallScroll"))) {
                scroll->ensureWidgetVisible(m_overwriteConfirm, 0, 12);
            }
        });
    }
    updateActionButtons();
}

void PluginInstallConfirmDialog::updateActionButtons()
{
    const bool ok = m_preview.ok;
    const bool canInstall = ok && (!m_preview.alreadyInstalled || m_preview.upgrade);
    const bool overwriteNeedsConfirm = m_policyRow && !m_policyRow->isHidden() && m_policyCombo
        && conflictPolicy() == TemplateImportConflictPolicy::Overwrite;
    const bool overwriteConfirmed = !overwriteNeedsConfirm
        || (m_overwriteConfirm && m_overwriteConfirm->isChecked());
    const bool canEnable = canInstall && m_preview.compatible && overwriteConfirmed;

    if (m_errorBanner) {
        m_errorBanner->setVisible(!ok);
    }
    m_cancelButton->setText(ok ? QStringLiteral("取消") : QStringLiteral("关闭"));
    m_installOnlyButton->setVisible(ok);
    m_installEnableButton->setVisible(ok);
    m_installOnlyButton->setEnabled(canInstall);
    m_installEnableButton->setEnabled(canEnable);

    QString onlyTip = QStringLiteral("仅安装到用户插件目录，保持禁用，稍后可再启用");
    if (!ok) {
        onlyTip = m_preview.error;
    } else if (!canInstall) {
        onlyTip = QStringLiteral("同 ID 插件已安装且版本不更高，无法安装");
    }
    m_installOnlyButton->setToolTip(onlyTip);

    QString enableTip = QStringLiteral("安装后立即启用（视为同意所声明的权限）");
    if (!ok) {
        enableTip = m_preview.error;
    } else if (!canInstall) {
        enableTip = QStringLiteral("同 ID 插件已安装且版本不更高，无法安装");
    } else if (!m_preview.compatible) {
        enableTip = QStringLiteral("不兼容：%1").arg(orPlaceholder(m_preview.incompatibilityReason,
                                                                  QStringLiteral("版本不满足要求")));
    } else if (!overwriteConfirmed) {
        enableTip = QStringLiteral("请先勾选确认覆盖本地同名模板");
    }
    m_installEnableButton->setToolTip(enableTip);
    m_installOnlyButton->setAccessibleDescription(m_installOnlyButton->toolTip());
    m_installEnableButton->setAccessibleDescription(m_installEnableButton->toolTip());
}

void PluginInstallConfirmDialog::updateIcons()
{
    if (m_cancelButton) {
        m_cancelButton->setIcon(makeAppIcon(AppIcon::Close, m_colors.text));
    }
    if (m_installOnlyButton) {
        m_installOnlyButton->setIcon(makeAppIcon(AppIcon::Open, m_colors.text));
    }
    if (m_installEnableButton) {
        m_installEnableButton->setIcon(makeAppIcon(AppIcon::Template, m_colors.accentText));
    }
}

void PluginInstallConfirmDialog::finishWith(Choice choice)
{
    m_choice = choice;
    if (choice == Choice::Cancel) {
        reject();
    } else {
        accept();
    }
}

// ============================ PluginEnableConfirmDialog ============================

PluginEnableConfirmDialog::PluginEnableConfirmDialog(const PluginEntry& entry,
                                                     const PluginPackagePreview& preview,
                                                     QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("PluginEnableConfirmDialog"));
    setWindowTitle(QStringLiteral("启用插件"));
    resize(520, 400);
    setMinimumSize(440, 340);
    setModal(true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    auto* title = new QLabel(QStringLiteral("启用“%1”").arg(orPlaceholder(entry.name, entry.id)), this);
    title->setProperty("dialogTitle", true);
    title->setTextFormat(Qt::PlainText);
    title->setWordWrap(true);
    root->addWidget(title);

    auto* subtitle = new QLabel(QStringLiteral("启用前请确认插件来源与声明的权限；模板冲突策略默认重命名。"), this);
    subtitle->setProperty("subtitle", true);
    subtitle->setTextFormat(Qt::PlainText);
    subtitle->setWordWrap(true);
    root->addWidget(subtitle);

    QVBoxLayout* contentLayout = nullptr;
    QWidget* scroll = makeCardScrollArea(this, QStringLiteral("PluginEnableScroll"), &contentLayout);
    root->addWidget(scroll, 1);

    m_canEnable = preview.ok && preview.compatible;
    if (!preview.ok || !preview.compatible) {
        auto* errorBanner = makeBanner(QStringLiteral("PluginEnableErrorBanner"),
                                       contentLayout->parentWidget());
        setBannerTone(errorBanner, QStringLiteral("error"));
        const QString reason = !preview.ok
            ? orPlaceholder(preview.error, QStringLiteral("插件包无法读取或校验失败"))
            : orPlaceholder(preview.incompatibilityReason, QStringLiteral("与当前版本不兼容"));
        errorBanner->setText(QStringLiteral("无法启用：%1").arg(reason));
        contentLayout->addWidget(errorBanner);
    }

    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    addGridRow(grid, QStringLiteral("名称"),
               makeValueLabel(orPlaceholder(entry.name, entry.id), contentLayout->parentWidget()));
    addGridRow(grid, QStringLiteral("ID"),
               makeValueLabel(entry.id, contentLayout->parentWidget(), true));
    addGridRow(grid, QStringLiteral("来源"),
               makeValueLabel(QStringLiteral("%1插件").arg(pluginSourceName(entry.source)),
                              contentLayout->parentWidget()));
    addGridRow(grid, QStringLiteral("来源路径"),
               makeValueLabel(orPlaceholder(entry.sourcePath, QStringLiteral("—")),
                              contentLayout->parentWidget(), true));
    addGridRow(grid, QStringLiteral("权限"),
               makeValueLabel(describePermissions(entry.manifest), contentLayout->parentWidget()));
    addGridRow(grid, QStringLiteral("贡献"),
               makeValueLabel(describeContribution(entry, preview.ok ? &preview : nullptr),
                              contentLayout->parentWidget()));

    const bool hasConflicts = preview.ok && preview.conflictingTemplateCount > 0;
    if (hasConflicts) {
        auto* conflictBanner = makeBanner(QStringLiteral("PluginEnableConflictBanner"),
                                          contentLayout->parentWidget());
        setBannerTone(conflictBanner, QStringLiteral("warning"));
        QString names = joinNames(preview.conflictingTemplateNames, 6);
        conflictBanner->setText(
            QStringLiteral("有 %1 条模板与本地同名冲突%2；默认重命名新模板，不会覆盖本地模板。")
                .arg(preview.conflictingTemplateCount)
                .arg(names.isEmpty() ? QString() : QStringLiteral("：%1").arg(names)));
        contentLayout->addWidget(conflictBanner);
    }
    contentLayout->addLayout(grid);

    m_policyRow = new QWidget(contentLayout->parentWidget());
    m_policyRow->setObjectName(QStringLiteral("PluginEnablePolicyRow"));
    auto* policyLayout = new QVBoxLayout(m_policyRow);
    policyLayout->setContentsMargins(0, 4, 0, 0);
    policyLayout->setSpacing(6);
    auto* policyLine = new QHBoxLayout();
    policyLine->setContentsMargins(0, 0, 0, 0);
    policyLine->setSpacing(10);
    policyLine->addWidget(makeFieldLabel(QStringLiteral("冲突处理"), m_policyRow));
    m_policyCombo = new ExtensionComboBox(m_policyRow);
    m_policyCombo->setObjectName(QStringLiteral("PluginEnablePolicyCombo"));
    fillPolicyCombo(m_policyCombo, true);
    m_policyCombo->setAccessibleName(QStringLiteral("模板冲突处理策略"));
    m_policyCombo->setAccessibleDescription(
        QStringLiteral("启用时与本地同名模板冲突的处理方式，默认重命名新模板"));
    policyLine->addWidget(m_policyCombo, 1);
    policyLayout->addLayout(policyLine);

    m_overwriteConfirm = new ExtensionCheckBox(
        QStringLiteral("我确认覆盖本地同名模板"), m_policyRow);
    m_overwriteConfirm->setObjectName(QStringLiteral("PluginEnableOverwriteConfirm"));
    m_overwriteConfirm->setAccessibleName(QStringLiteral("确认覆盖本地同名模板"));
    m_overwriteConfirm->setVisible(false);
    policyLayout->addWidget(m_overwriteConfirm);
    m_policyRow->setVisible(hasConflicts && m_canEnable);
    contentLayout->addWidget(m_policyRow);
    contentLayout->addStretch(1);

    auto* buttonRow = new QHBoxLayout();
    buttonRow->setContentsMargins(0, 2, 0, 0);
    buttonRow->setSpacing(8);
    auto* cancelButton = new QPushButton(QStringLiteral("取消"), this);
    cancelButton->setObjectName(QStringLiteral("PluginEnableCancelButton"));
    cancelButton->setAutoDefault(false);
    cancelButton->setAccessibleName(QStringLiteral("取消启用"));
    m_confirmButton = new QPushButton(QStringLiteral("启用"), this);
    m_confirmButton->setObjectName(QStringLiteral("PluginEnableConfirmButton"));
    m_confirmButton->setAutoDefault(true);
    m_confirmButton->setDefault(true);
    m_confirmButton->setAccessibleName(QStringLiteral("确认启用插件"));
    buttonRow->addWidget(cancelButton);
    buttonRow->addStretch(1);
    buttonRow->addWidget(m_confirmButton);
    root->addLayout(buttonRow);

    setTabOrder(m_policyCombo, m_overwriteConfirm);
    setTabOrder(cancelButton, m_confirmButton);

    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_confirmButton, &QPushButton::clicked, this, &QDialog::accept);
    if (m_policyCombo) {
        connect(m_policyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { updatePolicyUi(); });
    }
    connect(m_overwriteConfirm, &QCheckBox::toggled, this, [this](bool) { updatePolicyUi(); });

    m_theme = defaultExtensionUiTheme(this);
    setTheme(m_theme);
    updatePolicyUi();
}

PluginEnableConfirmDialog::~PluginEnableConfirmDialog() = default;

void PluginEnableConfirmDialog::setTheme(const Theme& theme)
{
    m_theme = theme;
    m_colors = applyExtensionUiTheme(this, theme);
    if (m_overwriteConfirm) {
        m_overwriteConfirm->setColors(m_colors);
    }
    updateIcons();
}

TemplateImportConflictPolicy PluginEnableConfirmDialog::conflictPolicy() const
{
    if (!m_policyCombo || !m_policyRow || m_policyRow->isHidden()) {
        return TemplateImportConflictPolicy::Rename;
    }
    return policyFromCombo(m_policyCombo);
}

void PluginEnableConfirmDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateIcons();
}

void PluginEnableConfirmDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
    }
}

void PluginEnableConfirmDialog::updatePolicyUi()
{
    const bool hasPolicy = m_policyCombo && m_policyRow && !m_policyRow->isHidden();
    const bool overwrite = hasPolicy
        && conflictPolicy() == TemplateImportConflictPolicy::Overwrite;
    if (m_overwriteConfirm) {
        QSignalBlocker blocker(m_overwriteConfirm);
        m_overwriteConfirm->setVisible(overwrite);
        if (!overwrite) {
            m_overwriteConfirm->setChecked(false);
        }
    }
    if (overwrite && m_overwriteConfirm) {
        QTimer::singleShot(0, this, [this]() {
            if (!m_overwriteConfirm || !m_overwriteConfirm->isVisible()) {
                return;
            }
            if (auto* scroll = findChild<QScrollArea*>(QStringLiteral("PluginEnableScroll"))) {
                scroll->ensureWidgetVisible(m_overwriteConfirm, 0, 12);
            }
        });
    }
    if (m_confirmButton) {
        const bool overwriteConfirmed = !overwrite
            || (m_overwriteConfirm && m_overwriteConfirm->isChecked());
        m_confirmButton->setEnabled(m_canEnable && overwriteConfirmed);
        m_confirmButton->setToolTip(!m_canEnable
                                        ? QStringLiteral("当前插件不可启用")
                                        : (overwriteConfirmed
                                               ? QStringLiteral("启用插件并加载贡献")
                                               : QStringLiteral("请先勾选确认覆盖本地同名模板")));
    }
}

void PluginEnableConfirmDialog::updateIcons()
{
    if (m_confirmButton) {
        m_confirmButton->setIcon(makeAppIcon(AppIcon::Template, m_colors.accentText));
    }
}

// ============================ PluginUninstallConfirmDialog ============================

PluginUninstallConfirmDialog::PluginUninstallConfirmDialog(const PluginEntry& entry,
                                                           int templateCount,
                                                           QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("PluginUninstallConfirmDialog"));
    setWindowTitle(QStringLiteral("卸载插件"));
    resize(500, 280);
    setMinimumSize(440, 240);
    setModal(true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    auto* title = new QLabel(QStringLiteral("卸载“%1”？").arg(orPlaceholder(entry.name, entry.id)), this);
    title->setProperty("dialogTitle", true);
    title->setTextFormat(Qt::PlainText);
    title->setWordWrap(true);
    root->addWidget(title);

    auto* info = makeValueLabel(
        QStringLiteral("将从用户插件目录移除 %1（ID：%2，版本：%3）。")
            .arg(entry.sourcePath, entry.id, orPlaceholder(entry.version, QStringLiteral("—"))),
        this);
    root->addWidget(info);

    if (templateCount > 0) {
        auto* templateInfo = makeValueLabel(
            QStringLiteral("该插件导入了 %1 条模板。禁用插件不会删除模板；卸载时默认保留，"
                           "已本地修改的模板始终保留。")
                .arg(templateCount),
            this);
        root->addWidget(templateInfo);
        m_removeTemplatesBox = new ExtensionCheckBox(
            QStringLiteral("同时移除未修改的插件模板（已修改的模板将保留）"), this);
        m_removeTemplatesBox->setObjectName(QStringLiteral("PluginUninstallRemoveTemplates"));
        m_removeTemplatesBox->setAccessibleName(QStringLiteral("同时移除未修改的插件模板"));
        m_removeTemplatesBox->setAccessibleDescription(
            QStringLiteral("默认不勾选；已本地修改的模板始终保留"));
        root->addWidget(m_removeTemplatesBox);
    } else {
        auto* noTemplateInfo = makeValueLabel(
            QStringLiteral("该插件没有导入模板，卸载仅移除插件目录与状态记录。"), this);
        root->addWidget(noTemplateInfo);
    }
    root->addStretch(1);

    auto* buttonRow = new QHBoxLayout();
    buttonRow->setContentsMargins(0, 2, 0, 0);
    buttonRow->setSpacing(8);
    m_cancelButton = new QPushButton(QStringLiteral("取消"), this);
    m_cancelButton->setObjectName(QStringLiteral("PluginUninstallCancelButton"));
    m_cancelButton->setAutoDefault(true);
    m_cancelButton->setDefault(true);
    m_cancelButton->setAccessibleName(QStringLiteral("取消卸载"));
    auto* confirmButton = new QPushButton(QStringLiteral("卸载"), this);
    confirmButton->setObjectName(QStringLiteral("PluginUninstallConfirmButton"));
    confirmButton->setAutoDefault(false);
    confirmButton->setAccessibleName(QStringLiteral("确认卸载"));
    buttonRow->addStretch(1);
    buttonRow->addWidget(confirmButton);
    buttonRow->addWidget(m_cancelButton);
    root->addLayout(buttonRow);

    setTabOrder(m_removeTemplatesBox ? static_cast<QWidget*>(m_removeTemplatesBox)
                                     : static_cast<QWidget*>(confirmButton),
                confirmButton);
    setTabOrder(confirmButton, m_cancelButton);

    connect(m_cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(confirmButton, &QPushButton::clicked, this, &QDialog::accept);

    m_theme = defaultExtensionUiTheme(this);
    setTheme(m_theme);
}

PluginUninstallConfirmDialog::~PluginUninstallConfirmDialog() = default;

void PluginUninstallConfirmDialog::setTheme(const Theme& theme)
{
    m_theme = theme;
    m_colors = applyExtensionUiTheme(this, theme);
    if (m_removeTemplatesBox) {
        m_removeTemplatesBox->setColors(m_colors);
    }
    updateIcons();
}

bool PluginUninstallConfirmDialog::removeTemplates() const
{
    return m_removeTemplatesBox && m_removeTemplatesBox->isChecked();
}

void PluginUninstallConfirmDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateIcons();
}

void PluginUninstallConfirmDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
    }
}

void PluginUninstallConfirmDialog::updateIcons()
{
    // 文本按钮保持紧凑；仅刷新窗口内自绘控件配色（applyExtensionUiTheme 已处理）。
}

// ============================ PluginManagerDialog ============================

PluginManagerDialog::PluginManagerDialog(PluginManager* manager, QWidget* parent)
    : QDialog(parent)
    , m_manager(manager)
{
    buildUi();
    m_theme = defaultExtensionUiTheme(this);
    applyTheme(m_theme);
    rebuildFromManager();
}

PluginManagerDialog::~PluginManagerDialog() = default;

PluginManager* PluginManagerDialog::manager() const
{
    return m_manager;
}

void PluginManagerDialog::setTheme(const Theme& theme)
{
    applyTheme(theme);
}

Theme PluginManagerDialog::currentTheme() const
{
    return m_theme;
}

void PluginManagerDialog::buildUi()
{
    setObjectName(QStringLiteral("PluginManagerDialog"));
    setWindowTitle(QStringLiteral("插件管理"));
    resize(720, 480);
    setMinimumSize(640, 400);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(8);

    // 标题区
    auto* headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(10);
    auto* titleColumn = new QVBoxLayout();
    titleColumn->setContentsMargins(0, 0, 0, 0);
    titleColumn->setSpacing(2);
    auto* titleLabel = new QLabel(QStringLiteral("插件管理"), this);
    titleLabel->setProperty("dialogTitle", true);
    titleLabel->setTextFormat(Qt::PlainText);
    titleColumn->addWidget(titleLabel);
    auto* subtitleLabel = new QLabel(
        QStringLiteral("管理声明式插件：启用、停用或安装插件包（不执行外部代码）"), this);
    subtitleLabel->setProperty("subtitle", true);
    subtitleLabel->setTextFormat(Qt::PlainText);
    subtitleLabel->setWordWrap(true);
    titleColumn->addWidget(subtitleLabel);
    headerRow->addLayout(titleColumn, 1);
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("PluginSummaryLabel"));
    m_summaryLabel->setTextFormat(Qt::PlainText);
    m_summaryLabel->setAlignment(Qt::AlignCenter);
    m_summaryLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    headerRow->addWidget(m_summaryLabel, 0, Qt::AlignTop);
    root->addLayout(headerRow);

    // 工具栏
    auto* toolbar = new QHBoxLayout();
    toolbar->setContentsMargins(0, 0, 0, 0);
    toolbar->setSpacing(8);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("PluginSearch"));
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索名称、作者或 ID…"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setToolTip(QStringLiteral("按名称、作者、ID 或描述筛选插件（Ctrl+F）"));
    m_searchEdit->setAccessibleName(QStringLiteral("搜索插件"));
    m_searchEdit->setAccessibleDescription(QStringLiteral("按名称、作者或 ID 筛选插件列表，快捷键 Ctrl+F"));
    m_searchIconAction = m_searchEdit->addAction(QIcon(), QLineEdit::LeadingPosition);
    m_searchEdit->setMinimumWidth(140);
    toolbar->addWidget(m_searchEdit, 1);

    m_filterCombo = new ExtensionComboBox(this);
    m_filterCombo->setObjectName(QStringLiteral("PluginFilter"));
    m_filterCombo->addItem(QStringLiteral("全部"), 0);
    m_filterCombo->addItem(QStringLiteral("已启用"), 1);
    m_filterCombo->addItem(QStringLiteral("已禁用"), 2);
    m_filterCombo->addItem(QStringLiteral("异常"), 3);
    m_filterCombo->setAccessibleName(QStringLiteral("筛选插件状态"));
    m_filterCombo->setAccessibleDescription(QStringLiteral("按全部、已启用、已禁用或异常筛选插件"));
    m_filterCombo->setToolTip(QStringLiteral("按启用状态筛选"));
    m_filterCombo->setMinimumWidth(96);
    toolbar->addWidget(m_filterCombo);

    m_refreshButton = new QPushButton(QStringLiteral("刷新"), this);
    m_refreshButton->setObjectName(QStringLiteral("PluginRefreshButton"));
    m_refreshButton->setAutoDefault(false);
    m_refreshButton->setToolTip(QStringLiteral("重新扫描内置与用户插件目录"));
    m_refreshButton->setAccessibleName(QStringLiteral("刷新插件列表"));
    toolbar->addWidget(m_refreshButton);

    m_installButton = new QPushButton(QStringLiteral("安装插件包…"), this);
    m_installButton->setObjectName(QStringLiteral("PluginInstallButton"));
    m_installButton->setAutoDefault(false);
    m_installButton->setToolTip(QStringLiteral("选择 .qingmo-plugin 文件或插件目录进行安装"));
    m_installButton->setAccessibleName(QStringLiteral("安装插件包"));
    m_installButton->setAccessibleDescription(
        QStringLiteral("打开菜单选择安装 .qingmo-plugin 单文件包或插件目录"));
    auto* installMenu = new QMenu(m_installButton);
    installMenu->setObjectName(QStringLiteral("PluginInstallMenu"));
    auto* installFileAction = installMenu->addAction(QStringLiteral("安装 .qingmo-plugin 文件…"));
    installFileAction->setObjectName(QStringLiteral("PluginInstallFileAction"));
    auto* installDirAction = installMenu->addAction(QStringLiteral("安装插件目录…"));
    installDirAction->setObjectName(QStringLiteral("PluginInstallDirectoryAction"));
    m_installButton->setMenu(installMenu);
    toolbar->addWidget(m_installButton);
    root->addLayout(toolbar);

    // 主体
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setObjectName(QStringLiteral("PluginSplitter"));
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(10);

    auto* leftWidget = new QWidget(splitter);
    leftWidget->setMinimumWidth(210);
    auto* leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);

    m_listStack = new QStackedWidget(leftWidget);
    m_listStack->setObjectName(QStringLiteral("PluginListStack"));

    m_list = new QListWidget(m_listStack);
    m_list->setObjectName(QStringLiteral("PluginList"));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setAlternatingRowColors(false);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setMouseTracking(true);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setAccessibleName(QStringLiteral("插件列表"));
    m_list->setAccessibleDescription(QStringLiteral("使用上下方向键选择插件，空格切换启用状态"));
    auto* delegate = new ExtensionCardDelegate(m_list);
    delegate->setRowHeight(84);
    m_list->setItemDelegate(delegate);
    m_list->installEventFilter(this);
    m_listStack->addWidget(m_list);

    m_emptyWidget = new QWidget(m_listStack);
    m_emptyWidget->setObjectName(QStringLiteral("PluginEmptyState"));
    auto* emptyLayout = new QVBoxLayout(m_emptyWidget);
    emptyLayout->setContentsMargins(20, 24, 20, 24);
    emptyLayout->setSpacing(8);
    emptyLayout->addStretch(1);
    m_emptyIconLabel = new QLabel(m_emptyWidget);
    m_emptyIconLabel->setObjectName(QStringLiteral("PluginEmptyIcon"));
    m_emptyIconLabel->setAlignment(Qt::AlignCenter);
    m_emptyIconLabel->setFixedSize(52, 52);
    m_emptyIconLabel->setAccessibleName(QStringLiteral("扩展图标"));
    emptyLayout->addWidget(m_emptyIconLabel, 0, Qt::AlignHCenter);
    m_emptyTitle = new QLabel(m_emptyWidget);
    m_emptyTitle->setObjectName(QStringLiteral("PluginEmptyTitle"));
    m_emptyTitle->setProperty("emptyTitle", true);
    m_emptyTitle->setTextFormat(Qt::PlainText);
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    m_emptyTitle->setWordWrap(true);
    emptyLayout->addWidget(m_emptyTitle);
    m_emptyDesc = new QLabel(m_emptyWidget);
    m_emptyDesc->setObjectName(QStringLiteral("PluginEmptyDesc"));
    m_emptyDesc->setProperty("emptyDesc", true);
    m_emptyDesc->setTextFormat(Qt::PlainText);
    m_emptyDesc->setAlignment(Qt::AlignCenter);
    m_emptyDesc->setWordWrap(true);
    emptyLayout->addWidget(m_emptyDesc);
    auto* emptyButtons = new QHBoxLayout();
    emptyButtons->setContentsMargins(0, 6, 0, 0);
    emptyButtons->setSpacing(8);
    emptyButtons->addStretch(1);
    m_emptyInstallButton = new QPushButton(QStringLiteral("安装插件包…"), m_emptyWidget);
    m_emptyInstallButton->setObjectName(QStringLiteral("PluginEmptyInstallButton"));
    m_emptyInstallButton->setAutoDefault(false);
    m_emptyInstallButton->setAccessibleName(QStringLiteral("安装插件包"));
    m_emptyClearButton = new QPushButton(QStringLiteral("清除搜索与筛选"), m_emptyWidget);
    m_emptyClearButton->setObjectName(QStringLiteral("PluginEmptyClearButton"));
    m_emptyClearButton->setAutoDefault(false);
    m_emptyClearButton->setAccessibleName(QStringLiteral("清除搜索与筛选"));
    emptyButtons->addWidget(m_emptyInstallButton);
    emptyButtons->addWidget(m_emptyClearButton);
    emptyButtons->addStretch(1);
    emptyLayout->addLayout(emptyButtons);
    emptyLayout->addStretch(1);
    m_listStack->addWidget(m_emptyWidget);
    leftLayout->addWidget(m_listStack, 1);

    m_detailFrame = new QFrame(splitter);
    m_detailFrame->setObjectName(QStringLiteral("PluginDetail"));
    m_detailFrame->installEventFilter(this);
    m_detailFrame->setMinimumWidth(300);
    auto* detailFrameLayout = new QVBoxLayout(m_detailFrame);
    detailFrameLayout->setContentsMargins(0, 0, 0, 0);
    detailFrameLayout->setSpacing(0);

    m_detailStack = new QStackedWidget(m_detailFrame);
    m_detailStack->setObjectName(QStringLiteral("PluginDetailStack"));

    auto* detailEmptyPage = new QWidget(m_detailStack);
    detailEmptyPage->setObjectName(QStringLiteral("PluginDetailEmptyPage"));
    auto* detailEmptyLayout = new QVBoxLayout(detailEmptyPage);
    detailEmptyLayout->setContentsMargins(24, 24, 24, 24);
    detailEmptyLayout->setSpacing(8);
    detailEmptyLayout->addStretch(1);
    auto* detailEmptyLabel = new QLabel(QStringLiteral("选择一个插件查看详情"), detailEmptyPage);
    detailEmptyLabel->setObjectName(QStringLiteral("PluginDetailEmptyLabel"));
    detailEmptyLabel->setProperty("subtitle", true);
    detailEmptyLabel->setTextFormat(Qt::PlainText);
    detailEmptyLabel->setAlignment(Qt::AlignCenter);
    detailEmptyLabel->setWordWrap(true);
    detailEmptyLayout->addWidget(detailEmptyLabel);
    detailEmptyLayout->addStretch(1);
    m_detailStack->addWidget(detailEmptyPage);

    auto* detailPanel = new QWidget(m_detailStack);
    detailPanel->setObjectName(QStringLiteral("PluginDetailPanel"));
    auto* detailPanelLayout = new QVBoxLayout(detailPanel);
    detailPanelLayout->setContentsMargins(0, 0, 0, 0);
    detailPanelLayout->setSpacing(0);

    m_detailScroll = new QScrollArea(detailPanel);
    m_detailScroll->setObjectName(QStringLiteral("PluginDetailScroll"));
    m_detailScroll->setWidgetResizable(true);
    m_detailScroll->setFrameShape(QFrame::NoFrame);
    m_detailScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_detailScroll->setFocusPolicy(Qt::NoFocus);
    m_detailScroll->viewport()->setAutoFillBackground(false);
    m_detailScroll->installEventFilter(this);

    m_detailContent = new QWidget(m_detailScroll);
    m_detailContent->setObjectName(QStringLiteral("PluginDetailContent"));
    m_detailContent->setAutoFillBackground(false);
    m_detailContent->installEventFilter(this);
    auto* contentLayout = new QVBoxLayout(m_detailContent);
    contentLayout->setContentsMargins(14, 10, 14, 10);
    contentLayout->setSpacing(6);

    auto* detailHeader = new QHBoxLayout();
    detailHeader->setContentsMargins(0, 0, 0, 0);
    detailHeader->setSpacing(8);
    m_detailName = new QLabel(m_detailContent);
    m_detailName->setObjectName(QStringLiteral("PluginDetailName"));
    m_detailName->setTextFormat(Qt::PlainText);
    m_detailName->setWordWrap(true);
    m_detailName->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    detailHeader->addWidget(m_detailName, 1);
    m_detailBadge = new QLabel(m_detailContent);
    m_detailBadge->setObjectName(QStringLiteral("PluginDetailBadge"));
    m_detailBadge->setTextFormat(Qt::PlainText);
    m_detailBadge->setAlignment(Qt::AlignCenter);
    m_detailBadge->setProperty("badge", QStringLiteral("muted"));
    detailHeader->addWidget(m_detailBadge, 0, Qt::AlignTop);
    contentLayout->addLayout(detailHeader);

    m_detailId = new QLabel(m_detailContent);
    m_detailId->setObjectName(QStringLiteral("PluginDetailId"));
    m_detailId->setTextFormat(Qt::PlainText);
    m_detailId->setWordWrap(true);
    m_detailId->setTextInteractionFlags(Qt::TextSelectableByMouse);
    contentLayout->addWidget(m_detailId);

    m_detailMeta = new QLabel(m_detailContent);
    m_detailMeta->setObjectName(QStringLiteral("PluginDetailMeta"));
    m_detailMeta->setTextFormat(Qt::PlainText);
    m_detailMeta->setWordWrap(true);
    contentLayout->addWidget(m_detailMeta);

    m_detailDescription = new QLabel(m_detailContent);
    m_detailDescription->setObjectName(QStringLiteral("PluginDetailDescription"));
    m_detailDescription->setTextFormat(Qt::PlainText);
    m_detailDescription->setWordWrap(true);
    m_detailDescription->setTextInteractionFlags(Qt::TextSelectableByMouse);
    contentLayout->addWidget(m_detailDescription);

    m_licenseBanner = makeBanner(QStringLiteral("PluginDetailLicenseWarning"), m_detailContent);
    setBannerTone(m_licenseBanner, QStringLiteral("warning"));
    m_licenseBanner->setVisible(false);
    contentLayout->addWidget(m_licenseBanner);

    m_errorBanner = makeBanner(QStringLiteral("PluginDetailError"), m_detailContent);
    setBannerTone(m_errorBanner, QStringLiteral("error"));
    m_errorBanner->setVisible(false);
    contentLayout->addWidget(m_errorBanner);

    contentLayout->addWidget(makeSectionLabel(QStringLiteral("权限"), m_detailContent));
    m_permissionsWidget = new QWidget(m_detailContent);
    m_permissionsWidget->setObjectName(QStringLiteral("PluginPermissionsRow"));
    QSizePolicy permissionsPolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    permissionsPolicy.setHeightForWidth(true);
    m_permissionsWidget->setSizePolicy(permissionsPolicy);
    m_permissionsLayout = new ExtensionFlowLayout(m_permissionsWidget, 6, 6);
    m_permissionsLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->addWidget(m_permissionsWidget);

    contentLayout->addWidget(makeSectionLabel(QStringLiteral("贡献"), m_detailContent));
    m_contributionLabel = new QLabel(m_detailContent);
    m_contributionLabel->setObjectName(QStringLiteral("PluginDetailContributions"));
    m_contributionLabel->setTextFormat(Qt::PlainText);
    m_contributionLabel->setWordWrap(true);
    m_contributionLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    contentLayout->addWidget(m_contributionLabel);

    contentLayout->addWidget(makeSectionLabel(QStringLiteral("来源路径"), m_detailContent));
    m_pathEdit = new QLineEdit(m_detailContent);
    m_pathEdit->setObjectName(QStringLiteral("PluginDetailPath"));
    m_pathEdit->setReadOnly(true);
    m_pathEdit->setAccessibleName(QStringLiteral("插件来源路径"));
    contentLayout->addWidget(m_pathEdit);

    m_shaLabel = new QLabel(m_detailContent);
    m_shaLabel->setObjectName(QStringLiteral("PluginDetailSha"));
    m_shaLabel->setProperty("mutedPanel", true);
    m_shaLabel->setTextFormat(Qt::PlainText);
    m_shaLabel->setWordWrap(true);
    contentLayout->addWidget(m_shaLabel);
    contentLayout->addStretch(1);

    m_detailScroll->setWidget(m_detailContent);
    detailPanelLayout->addWidget(m_detailScroll, 1);

    auto* footer = new QFrame(detailPanel);
    footer->setObjectName(QStringLiteral("PluginDetailFooter"));
    footer->setStyleSheet(QString()); // 局部样式表在对话框级统一提供
    auto* footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(14, 10, 14, 12);
    footerLayout->setSpacing(8);
    m_enabledToggle = new ExtensionCheckBox(QStringLiteral("启用此插件"), footer);
    m_enabledToggle->setObjectName(QStringLiteral("PluginEnabledToggle"));
    m_enabledToggle->setSwitchStyle(true);
    m_enabledToggle->setAccessibleName(QStringLiteral("启用此插件"));
    footerLayout->addWidget(m_enabledToggle);
    footerLayout->addStretch(1);
    detailPanelLayout->addWidget(footer);

    m_detailStack->addWidget(detailPanel);
    detailFrameLayout->addWidget(m_detailStack);
    m_detailStack->setCurrentIndex(0);

    splitter->addWidget(leftWidget);
    splitter->addWidget(m_detailFrame);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({280, 410});
    root->addWidget(splitter, 1);

    // 底部状态与按钮
    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("PluginStatusLabel"));
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_statusLabel->setProperty("tone", QStringLiteral("muted"));
    m_statusLabel->setAccessibleName(QStringLiteral("操作状态"));
    root->addWidget(m_statusLabel);

    auto* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 0, 0, 0);
    bottomRow->setSpacing(8);
    m_openDirButton = new QPushButton(QStringLiteral("打开插件目录"), this);
    m_openDirButton->setObjectName(QStringLiteral("PluginOpenDirButton"));
    m_openDirButton->setAutoDefault(false);
    m_openDirButton->setAccessibleName(QStringLiteral("打开插件目录"));
    m_uninstallButton = new QPushButton(QStringLiteral("卸载"), this);
    m_uninstallButton->setObjectName(QStringLiteral("PluginUninstallButton"));
    m_uninstallButton->setAutoDefault(false);
    m_uninstallButton->setAccessibleName(QStringLiteral("卸载插件"));
    m_closeButton = new QPushButton(QStringLiteral("关闭"), this);
    m_closeButton->setObjectName(QStringLiteral("PluginCloseButton"));
    m_closeButton->setAutoDefault(false);
    m_closeButton->setAccessibleName(QStringLiteral("关闭插件管理"));
    bottomRow->addWidget(m_openDirButton);
    bottomRow->addWidget(m_uninstallButton);
    bottomRow->addStretch(1);
    bottomRow->addWidget(m_closeButton);
    root->addLayout(bottomRow);

    setTabOrder(m_searchEdit, m_filterCombo);
    setTabOrder(m_filterCombo, m_refreshButton);
    setTabOrder(m_refreshButton, m_installButton);
    setTabOrder(m_installButton, m_list);
    setTabOrder(m_list, m_enabledToggle);
    setTabOrder(m_enabledToggle, m_openDirButton);
    setTabOrder(m_openDirButton, m_uninstallButton);
    setTabOrder(m_uninstallButton, m_closeButton);

    // 信号连接
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString&) { rebuildList(); });
    connect(m_filterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { rebuildList(); });
    connect(m_refreshButton, &QPushButton::clicked, this, [this]() { refresh(); });
    connect(m_closeButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_emptyClearButton, &QPushButton::clicked, this, [this]() {
        QSignalBlocker searchBlocker(m_searchEdit);
        QSignalBlocker filterBlocker(m_filterCombo);
        m_searchEdit->clear();
        m_filterCombo->setCurrentIndex(0);
        rebuildList();
    });
    connect(installFileAction, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择插件包"), QDir::homePath(),
            QStringLiteral("QingMo 插件包 (*.qingmo-plugin);;所有文件 (*)"));
        if (!path.isEmpty()) {
            promptInstall(path);
        }
    });
    connect(installDirAction, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择插件目录"), QDir::homePath());
        if (!path.isEmpty()) {
            promptInstall(path);
        }
    });
    connect(m_emptyInstallButton, &QPushButton::clicked, this, [this]() {
        if (m_installButton && m_installButton->menu()) {
            m_installButton->showMenu();
        }
    });
    connect(m_list, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* current, QListWidgetItem*) {
                if (m_updatingUi || !current) {
                    return;
                }
                const QString id = current->data(Qt::UserRole).toString();
                if (!id.isEmpty()) {
                    m_selectedId = id;
                    m_selectedPath = current->data(kPluginPathRole).toString();
                    updateDetail();
                }
            });
    connect(m_enabledToggle, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_updatingUi) {
            return;
        }
        const QString id = m_selectedId;
        PluginEntry entry;
        if (id.isEmpty() || !findSelectedEntry(&entry)) {
            updateDetail();
            return;
        }
        if (!checked) {
            QString error;
            if (!setPluginEnabled(id, false, TemplateImportConflictPolicy::Rename, &error)) {
                updateDetail();
            }
            return;
        }
        if (entry.status != PluginStatus::Disabled || entry.policyDisabled) {
            updateDetail();
            return;
        }
        if (entry.source == PluginSource::Builtin || m_approvedEnableIds.contains(id)) {
            QString error;
            if (!setPluginEnabled(id, true, TemplateImportConflictPolicy::Rename, &error)) {
                updateDetail();
            }
            return;
        }
        const PluginPackagePreview preview = previewInstall(entry.sourcePath);
        PluginEnableConfirmDialog dialog(entry, preview, this);
        dialog.setTheme(m_theme);
        if (dialog.exec() != QDialog::Accepted) {
            m_updatingUi = true;
            m_enabledToggle->setChecked(false);
            m_updatingUi = false;
            updateDetail();
            return;
        }
        QString error;
        if (!setPluginEnabled(id, true, dialog.conflictPolicy(), &error)) {
            updateDetail();
        }
    });
    connect(m_openDirButton, &QPushButton::clicked, this, [this]() {
        if (!m_manager) {
            return;
        }
        const QString dir = m_manager->userDir();
        if (dir.isEmpty()) {
            return;
        }
        QDir().mkpath(dir);
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir))) {
            showStatus(QStringLiteral("无法打开插件目录：%1").arg(dir), QStringLiteral("info"));
        } else {
            showStatus(QStringLiteral("插件目录：%1").arg(dir), QStringLiteral("info"));
        }
    });
    connect(m_uninstallButton, &QPushButton::clicked, this, [this]() {
        PluginEntry entry;
        if (m_selectedId.isEmpty() || !findSelectedEntry(&entry)) {
            return;
        }
        int templateCount = 0;
        if (entry.idFromManifest) {
            const PluginPackagePreview preview = previewInstall(entry.sourcePath);
            if (preview.ok) {
                templateCount = preview.templateCount;
            }
        }
        PluginUninstallConfirmDialog dialog(entry, templateCount, this);
        dialog.setTheme(m_theme);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        QString error;
        uninstallPluginById(entry.id, dialog.removeTemplates(), &error);
    });

    auto* focusSearchShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_F), this);
    focusSearchShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(focusSearchShortcut, &QShortcut::activated, this, [this]() {
        if (m_searchEdit) {
            m_searchEdit->setFocus(Qt::ShortcutFocusReason);
            m_searchEdit->selectAll();
        }
    });

    if (m_manager) {
        connect(m_manager, &PluginManager::pluginsChanged, this, [this]() {
            if (!m_busy) {
                rebuildFromManager();
            }
        });
        connect(m_manager, &PluginManager::statusMessage, this, [this](const QString& message) {
            if (!message.isEmpty()) {
                showStatus(message, QStringLiteral("info"), false);
            }
        });
    }
}

void PluginManagerDialog::applyTheme(const Theme& theme)
{
    m_theme = theme;
    m_colors = applyExtensionUiTheme(this, theme);
    if (m_enabledToggle) {
        m_enabledToggle->setColors(m_colors);
    }
    updateIcons();
}

void PluginManagerDialog::updateIcons()
{
    if (m_searchIconAction) {
        m_searchIconAction->setIcon(makeAppIcon(AppIcon::Search, m_colors.mutedOnWindow));
    }
    if (m_installButton) {
        m_installButton->setIcon(makeAppIcon(AppIcon::New, m_colors.accentText));
    }
    if (m_refreshButton) {
        m_refreshButton->setIcon(makeAppIcon(AppIcon::Refresh, m_colors.text));
    }
    if (m_openDirButton) {
        m_openDirButton->setIcon(makeAppIcon(AppIcon::FolderOpen, m_colors.text));
    }
    if (m_uninstallButton) {
        m_uninstallButton->setIcon(makeAppIcon(AppIcon::Delete, m_colors.errorOnWindow));
    }
    if (m_closeButton) {
        m_closeButton->setIcon(makeAppIcon(AppIcon::Close, m_colors.text));
    }
    if (m_emptyInstallButton) {
        m_emptyInstallButton->setIcon(makeAppIcon(AppIcon::New, m_colors.accentText));
    }
    if (m_emptyIconLabel) {
        m_emptyIconLabel->setPixmap(makeAppIcon(AppIcon::Plugin, m_colors.accent).pixmap(40, 40));
    }
    for (QAction* action : findChildren<QAction*>()) {
        if (!action) {
            continue;
        }
        if (action->objectName() == QStringLiteral("PluginInstallFileAction")) {
            action->setIcon(makeAppIcon(AppIcon::Open, m_colors.text));
        } else if (action->objectName() == QStringLiteral("PluginInstallDirectoryAction")) {
            action->setIcon(makeAppIcon(AppIcon::FolderOpen, m_colors.text));
        }
    }
}

void PluginManagerDialog::refresh()
{
    if (!m_manager || m_busy) {
        return;
    }
    m_busy = true;
    m_manager->scan();
    m_busy = false;
    rebuildFromManager();
    showStatus(QStringLiteral("已刷新插件列表：共 %1 个").arg(m_manager->plugins().size()),
               QStringLiteral("info"));
}

void PluginManagerDialog::rebuildFromManager()
{
    const QVector<PluginEntry> all = m_manager ? m_manager->plugins() : QVector<PluginEntry>();
    for (const PluginEntry& entry : all) {
        if (entry.status == PluginStatus::Enabled) {
            m_approvedEnableIds.insert(entry.id);
        }
    }
    updateSummary();
    rebuildList();
}

void PluginManagerDialog::rebuildList()
{
    const QVector<PluginEntry> entries = filteredEntries();
    QSignalBlocker blocker(m_list);
    m_list->clear();

    bool selectedExistsAnywhere = false;
    if (!m_selectedId.isEmpty()) {
        if (!m_selectedPath.isEmpty() && m_manager) {
            const QVector<PluginEntry> all = m_manager->plugins();
            for (const PluginEntry& entry : all) {
                if (entry.id == m_selectedId && entry.sourcePath == m_selectedPath) {
                    selectedExistsAnywhere = true;
                    break;
                }
            }
        }
        PluginEntry probe;
        if (!selectedExistsAnywhere && findEntry(m_selectedId, &probe)) {
            selectedExistsAnywhere = true;
            m_selectedPath = probe.sourcePath;
        }
        if (!selectedExistsAnywhere) {
            m_selectedId.clear();
            m_selectedPath.clear();
        }
    }

    int selectedRow = -1;
    for (int i = 0; i < entries.size(); ++i) {
        const PluginEntry& entry = entries.at(i);
        const QString badgeTone = toneForStatus(entry.status, entry.policyDisabled);
        const QString badgeText = pluginStatusName(entry.status);
        const QString title = orPlaceholder(entry.name, entry.id);
        QString subtitle = QStringLiteral("版本 %1 · %2")
                               .arg(orPlaceholder(entry.version, QStringLiteral("—")),
                                    pluginSourceName(entry.source));
        const QString footer = QStringLiteral("%1 · %2")
                                   .arg(orPlaceholder(entry.author, QStringLiteral("未声明")),
                                        orPlaceholder(entry.license, QStringLiteral("未声明")));

        auto* item = new QListWidgetItem(m_list);
        item->setData(Qt::UserRole, entry.id);
        item->setData(kPluginPathRole, entry.sourcePath);
        item->setData(ExtensionCardRole::Title, title);
        item->setData(ExtensionCardRole::Subtitle, subtitle);
        item->setData(ExtensionCardRole::Footer, footer);
        item->setData(ExtensionCardRole::Badge, badgeText);
        item->setData(ExtensionCardRole::BadgeTone, badgeTone);
        item->setData(ExtensionCardRole::Initial,
                      title.trimmed().isEmpty() ? QStringLiteral("?") : title.trimmed().left(1));
        QString accessible = QStringLiteral("%1，版本 %2，%3")
                                 .arg(title, orPlaceholder(entry.version, QStringLiteral("未知")),
                                      badgeText);
        item->setText(accessible);
        QString tip = QStringLiteral("%1\nID：%2\n版本：%3\n作者：%4\n状态：%5")
                          .arg(title, entry.id, orPlaceholder(entry.version, QStringLiteral("—")),
                               orPlaceholder(entry.author, QStringLiteral("未声明")), badgeText);
        if (!entry.error.isEmpty()) {
            tip += QStringLiteral("\n%1").arg(entry.error);
        }
        item->setToolTip(tip);
        if (!m_selectedId.isEmpty() && entry.id == m_selectedId
            && (m_selectedPath.isEmpty() || entry.sourcePath == m_selectedPath)) {
            selectedRow = i;
        }
    }

    if (selectedRow >= 0) {
        m_list->setCurrentRow(selectedRow);
        m_list->scrollToItem(m_list->item(selectedRow));
    } else if (!entries.isEmpty()) {
        m_selectedId = entries.first().id;
        m_selectedPath = entries.first().sourcePath;
        m_list->setCurrentRow(0);
        m_list->scrollToItem(m_list->item(0));
    } else {
        m_list->setCurrentRow(-1);
    }
    blocker.unblock();

    updateEmptyState(entries.size());
    updateSummary();
    updateDetail();
}

QVector<PluginEntry> PluginManagerDialog::filteredEntries() const
{
    QVector<PluginEntry> result;
    if (!m_manager) {
        return result;
    }
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const int filter = m_filterCombo ? m_filterCombo->currentData().toInt() : 0;
    const QVector<PluginEntry> all = m_manager->plugins();
    for (const PluginEntry& entry : all) {
        bool matchState = true;
        if (filter == 1) {
            matchState = entry.status == PluginStatus::Enabled;
        } else if (filter == 2) {
            matchState = entry.status == PluginStatus::Disabled;
        } else if (filter == 3) {
            matchState = entry.status != PluginStatus::Enabled
                && entry.status != PluginStatus::Disabled;
        }
        if (!matchState) {
            continue;
        }
        if (!query.isEmpty()) {
            const bool match = entry.name.contains(query, Qt::CaseInsensitive)
                || entry.id.contains(query, Qt::CaseInsensitive)
                || entry.author.contains(query, Qt::CaseInsensitive)
                || entry.version.contains(query, Qt::CaseInsensitive)
                || entry.description.contains(query, Qt::CaseInsensitive)
                || entry.license.contains(query, Qt::CaseInsensitive)
                || pluginSourceName(entry.source).contains(query, Qt::CaseInsensitive);
            if (!match) {
                continue;
            }
        }
        result.append(entry);
    }
    return result;
}

bool PluginManagerDialog::findEntry(const QString& id, PluginEntry* out) const
{
    if (m_manager) {
        if (m_manager->plugin(id, out)) {
            return true;
        }
        // 无效包回退 ID、冲突条目等不在主条目索引中，按扫描条目顺序回退查找。
        const QVector<PluginEntry> all = m_manager->plugins();
        for (const PluginEntry& entry : all) {
            if (entry.id == id) {
                if (out) {
                    *out = entry;
                }
                return true;
            }
        }
    }
    if (out) {
        *out = PluginEntry();
    }
    return false;
}

bool PluginManagerDialog::findSelectedEntry(PluginEntry* out) const
{
    if (!m_manager || m_selectedId.isEmpty()) {
        if (out) {
            *out = PluginEntry();
        }
        return false;
    }
    if (!m_selectedPath.isEmpty()) {
        const QVector<PluginEntry> all = m_manager->plugins();
        for (const PluginEntry& entry : all) {
            if (entry.id == m_selectedId && entry.sourcePath == m_selectedPath) {
                if (out) {
                    *out = entry;
                }
                return true;
            }
        }
    }
    return findEntry(m_selectedId, out);
}

void PluginManagerDialog::updateEmptyState(int visibleCount)
{
    if (!m_listStack) {
        return;
    }
    if (visibleCount > 0) {
        m_listStack->setCurrentIndex(0);
        return;
    }
    m_listStack->setCurrentIndex(1);
    const bool noPlugins = !m_manager || m_manager->plugins().isEmpty();
    if (noPlugins) {
        m_emptyTitle->setText(QStringLiteral("尚未安装插件"));
        m_emptyDesc->setText(
            QStringLiteral("安装 .qingmo-plugin 包或把插件目录放入用户插件文件夹"));
        m_emptyInstallButton->setVisible(true);
        m_emptyClearButton->setVisible(false);
    } else {
        m_emptyTitle->setText(QStringLiteral("没有匹配的插件"));
        m_emptyDesc->setText(QStringLiteral("尝试更换关键词或筛选条件"));
        m_emptyInstallButton->setVisible(false);
        m_emptyClearButton->setVisible(true);
    }
}

void PluginManagerDialog::updateSummary()
{
    const int total = m_manager ? m_manager->plugins().size() : 0;
    int enabled = 0;
    if (m_manager) {
        for (const PluginEntry& entry : m_manager->plugins()) {
            if (entry.status == PluginStatus::Enabled) {
                ++enabled;
            }
        }
    }
    if (m_summaryLabel) {
        m_summaryLabel->setText(QStringLiteral("共 %1 个 · 已启用 %2").arg(total).arg(enabled));
        m_summaryLabel->setAccessibleName(
            QStringLiteral("插件统计：共 %1 个，已启用 %2 个").arg(total).arg(enabled));
    }
    if (m_list) {
        m_list->setAccessibleName(QStringLiteral("插件列表：共 %1 个插件").arg(m_list->count()));
    }
}

void PluginManagerDialog::rebuildPermissionChips(const PluginEntry& entry)
{
    if (!m_permissionsLayout) {
        return;
    }
    while (QLayoutItem* item = m_permissionsLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            delete widget;
        }
        delete item;
    }
    auto addChip = [this](const QString& text, const QString& tooltip, bool accent = false) {
        auto* chip = new QLabel(text, m_permissionsWidget);
        chip->setTextFormat(Qt::PlainText);
        chip->setProperty("chip", accent ? QStringLiteral("accent") : QStringLiteral("true"));
        chip->setToolTip(tooltip);
        chip->setAccessibleName(QStringLiteral("权限：%1").arg(text));
        chip->setAccessibleDescription(tooltip);
        repolishWidget(chip);
        m_permissionsLayout->addWidget(chip);
    };
    if (!entry.idFromManifest) {
        auto* label = new QLabel(QStringLiteral("无法解析权限"), m_permissionsWidget);
        label->setProperty("mutedPanel", true);
        label->setTextFormat(Qt::PlainText);
        m_permissionsLayout->addWidget(label);
    } else if (entry.manifest.permissions.isEmpty()) {
        addChip(QStringLiteral("无额外权限"),
                QStringLiteral("不导入模板、不注册编辑命令、不提供主题或导出样式"));
    } else {
        const QStringList names = pluginPermissionNames(entry.manifest.permissions);
        for (const QString& name : names) {
            const QString label = QStringLiteral("%1 · %2")
                                      .arg(permissionDisplayLabel(name),
                                           permissionDescription(name));
            addChip(label, QStringLiteral("权限 %1：%2").arg(name, permissionDescription(name)), true);
        }
    }
    m_permissionsWidget->updateGeometry();
}

void PluginManagerDialog::updateDetail()
{
    if (!m_detailStack) {
        return;
    }
    PluginEntry entry;
    const bool found = !m_selectedId.isEmpty() && findSelectedEntry(&entry);
    if (!found) {
        m_detailStack->setCurrentIndex(0);
        return;
    }
    m_detailStack->setCurrentIndex(1);
    m_detailName->setText(orPlaceholder(entry.name, entry.id));
    const QString tone = toneForStatus(entry.status, entry.policyDisabled);
    m_detailBadge->setText(pluginStatusName(entry.status));
    setBadgeTone(m_detailBadge, tone);
    m_detailBadge->setAccessibleName(QStringLiteral("插件状态：%1").arg(pluginStatusName(entry.status)));

    m_detailId->setText(entry.idFromManifest
                            ? QStringLiteral("ID：%1").arg(entry.id)
                            : QStringLiteral("ID：%1（未从 manifest 解析）").arg(entry.id));

    const QStringList metaParts = {
        QStringLiteral("版本 %1").arg(orPlaceholder(entry.version, QStringLiteral("—"))),
        QStringLiteral("作者 %1").arg(orPlaceholder(entry.author, QStringLiteral("未声明"))),
        QStringLiteral("许可 %1").arg(orPlaceholder(entry.license, QStringLiteral("未声明"))),
        QStringLiteral("来源 %1").arg(pluginSourceName(entry.source))
    };
    m_detailMeta->setText(metaParts.join(QStringLiteral(" · ")));
    m_detailDescription->setText(orPlaceholder(entry.description, QStringLiteral("暂无描述")));

    QString licenseWarning = entry.licenseWarning;
    if (licenseWarning.isEmpty() && !entry.license.trimmed().isEmpty()) {
        licenseWarning = licenseWarningFor(entry.license);
    }
    if (!licenseWarning.isEmpty()) {
        setBannerTone(m_licenseBanner, QStringLiteral("warning"));
        m_licenseBanner->setText(QStringLiteral("许可提醒：%1").arg(licenseWarning));
        m_licenseBanner->setVisible(true);
    } else {
        m_licenseBanner->setVisible(false);
    }

    if (!entry.error.trimmed().isEmpty()) {
        if (entry.status == PluginStatus::Disabled && entry.policyDisabled) {
            setBannerTone(m_errorBanner, QStringLiteral("warning"));
            m_errorBanner->setText(QStringLiteral("策略状态：%1").arg(entry.error));
        } else {
            setBannerTone(m_errorBanner, QStringLiteral("error"));
            m_errorBanner->setText(QStringLiteral("错误详情：%1").arg(entry.error));
        }
        m_errorBanner->setVisible(true);
    } else {
        m_errorBanner->setVisible(false);
    }

    rebuildPermissionChips(entry);

    PluginPackagePreview preview;
    if (m_manager && entry.idFromManifest && entry.status != PluginStatus::Missing) {
        preview = m_manager->inspectPackage(entry.sourcePath);
    }
    if (!entry.idFromManifest) {
        m_contributionLabel->setText(QStringLiteral("贡献：—（无法解析 manifest）"));
    } else {
        m_contributionLabel->setText(
            QStringLiteral("贡献：%1").arg(describeContribution(entry, preview.ok ? &preview : nullptr)));
    }

    m_pathEdit->setText(entry.sourcePath);
    m_pathEdit->setToolTip(entry.sourcePath);
    m_pathEdit->setCursorPosition(0);
    m_pathEdit->setAccessibleName(QStringLiteral("插件来源路径"));
    m_pathEdit->setAccessibleDescription(entry.sourcePath);

    if (!entry.sha256.isEmpty()) {
        m_shaLabel->setText(QStringLiteral("SHA-256：%1").arg(shortHashText(entry.sha256, 16)));
        m_shaLabel->setToolTip(entry.sha256);
        m_shaLabel->setAccessibleName(QStringLiteral("插件包 SHA-256 短码"));
        m_shaLabel->setAccessibleDescription(entry.sha256);
        m_shaLabel->setVisible(true);
    } else {
        m_shaLabel->setVisible(false);
    }

    m_updatingUi = true;
    const bool isEnabled = entry.status == PluginStatus::Enabled;
    m_enabledToggle->setChecked(isEnabled);
    const bool canToggle = !m_busy
        && (entry.status == PluginStatus::Enabled
            || (entry.status == PluginStatus::Disabled && !entry.policyDisabled));
    m_enabledToggle->setEnabled(canToggle);
    QString toggleTip;
    if (m_busy) {
        toggleTip = QStringLiteral("正在处理中，请稍候");
    } else if (entry.policyDisabled) {
        toggleTip = QStringLiteral("已按策略禁用，无法在界面启用");
    } else if (!canToggle) {
        toggleTip = entry.error.isEmpty() ? QStringLiteral("当前状态不可启用") : entry.error;
    } else if (isEnabled) {
        toggleTip = QStringLiteral("点击停用插件（已导入的模板会保留）");
    } else {
        toggleTip = QStringLiteral("点击启用插件（将确认权限与模板冲突）");
    }
    m_enabledToggle->setToolTip(toggleTip);
    m_enabledToggle->setAccessibleDescription(toggleTip);
    m_enabledToggle->setAccessibleName(
        isEnabled ? QStringLiteral("启用此插件（当前已启用）")
                  : QStringLiteral("启用此插件（当前未启用）"));
    m_updatingUi = false;

    const bool canUninstall = !m_busy && entry.source == PluginSource::User
        && entry.idFromManifest && entry.status != PluginStatus::Conflict;
    m_uninstallButton->setEnabled(canUninstall);
    QString uninstallTip;
    if (m_busy) {
        uninstallTip = QStringLiteral("正在处理中，请稍候");
    } else if (entry.source == PluginSource::Builtin) {
        uninstallTip = QStringLiteral("内置插件不可卸载");
    } else if (entry.status == PluginStatus::Conflict) {
        uninstallTip = QStringLiteral("冲突条目不可卸载");
    } else if (!entry.idFromManifest) {
        uninstallTip = QStringLiteral("无效插件目录无法在此卸载，请手动移除");
    } else {
        uninstallTip = QStringLiteral("从用户插件目录卸载此插件");
    }
    m_uninstallButton->setToolTip(uninstallTip);
    m_uninstallButton->setAccessibleDescription(uninstallTip);
}

void PluginManagerDialog::showStatus(const QString& text, const QString& tone, bool emitSignal)
{
    setStatusTone(m_statusLabel, text, tone);
    if (m_statusLabel) {
        m_statusLabel->setAccessibleName(QStringLiteral("操作状态：%1").arg(text));
    }
    if (emitSignal && !text.isEmpty()) {
        emit statusMessage(text);
    }
}

void PluginManagerDialog::setOperationBusy(bool busy, const QString& label)
{
    m_busy = busy;
    const bool interactive = !busy;
    if (m_searchEdit) {
        m_searchEdit->setEnabled(interactive);
    }
    if (m_filterCombo) {
        m_filterCombo->setEnabled(interactive);
    }
    if (m_refreshButton) {
        m_refreshButton->setEnabled(interactive);
    }
    if (m_installButton) {
        m_installButton->setEnabled(interactive);
    }
    if (m_list) {
        m_list->setEnabled(interactive);
    }
    if (m_openDirButton) {
        m_openDirButton->setEnabled(interactive);
    }
    if (m_emptyInstallButton) {
        m_emptyInstallButton->setEnabled(interactive);
    }
    if (m_emptyClearButton) {
        m_emptyClearButton->setEnabled(interactive);
    }
    if (m_closeButton) {
        m_closeButton->setEnabled(true);
    }
    if (busy) {
        if (m_enabledToggle) {
            m_enabledToggle->setEnabled(false);
        }
        if (m_uninstallButton) {
            m_uninstallButton->setEnabled(false);
        }
        if (!label.isEmpty()) {
            showStatus(label, QStringLiteral("info"), false);
        }
    } else {
        updateDetail();
        if (m_list) {
            updateEmptyState(m_list->count());
        }
    }
}

bool PluginManagerDialog::selectPlugin(const QString& id)
{
    PluginEntry entry;
    if (!findEntry(id, &entry)) {
        return false;
    }
    m_selectedId = id;
    m_selectedPath = entry.sourcePath;
    if (m_list) {
        QSignalBlocker blocker(m_list);
        for (int row = 0; row < m_list->count(); ++row) {
            const QString rowId = m_list->item(row)->data(Qt::UserRole).toString();
            const QString rowPath = m_list->item(row)->data(kPluginPathRole).toString();
            if (rowId == id && (rowPath.isEmpty() || rowPath == entry.sourcePath)) {
                m_list->setCurrentRow(row);
                m_list->scrollToItem(m_list->item(row));
                break;
            }
        }
    }
    updateDetail();
    return true;
}

QString PluginManagerDialog::selectedPluginId() const
{
    return m_selectedId;
}

PluginPackagePreview PluginManagerDialog::previewInstall(const QString& path) const
{
    if (!m_manager) {
        PluginPackagePreview preview;
        preview.sourcePath = path;
        preview.error = QStringLiteral("未配置插件管理器");
        return preview;
    }
    return m_manager->inspectPackage(path);
}

PluginInstallResult PluginManagerDialog::installFromPath(const QString& path,
                                                         bool enableAfterInstall,
                                                         bool allowUpgrade,
                                                         TemplateImportConflictPolicy policy,
                                                         QString* error)
{
    PluginInstallResult result;
    if (!m_manager) {
        result.error = QStringLiteral("未配置插件管理器");
        if (error) {
            *error = result.error;
        }
        showStatus(QStringLiteral("安装失败：%1").arg(result.error), QStringLiteral("error"));
        return result;
    }
    if (m_busy) {
        result.error = QStringLiteral("正在处理其他操作，请稍候");
        if (error) {
            *error = result.error;
        }
        return result;
    }
    setOperationBusy(true, QStringLiteral("正在安装插件…"));
    result = m_manager->installPlugin(path, enableAfterInstall, allowUpgrade, policy);
    setOperationBusy(false);
    if (!result.ok) {
        if (error) {
            *error = result.error;
        }
        showStatus(QStringLiteral("安装失败：%1").arg(orPlaceholder(result.error,
                                                                  QStringLiteral("未知错误"))),
                   QStringLiteral("error"));
        rebuildFromManager();
        return result;
    }
    if (enableAfterInstall) {
        m_approvedEnableIds.insert(result.pluginId);
    }
    if (error) {
        error->clear();
    }
    m_selectedId = result.pluginId;
    rebuildFromManager();
    selectPlugin(result.pluginId);
    PluginEntry installed;
    findEntry(result.pluginId, &installed);
    const QString name = installed.name.isEmpty() ? result.pluginId : installed.name;
    showStatus(installSummaryText(result, name),
               result.enabled ? QStringLiteral("success") : QStringLiteral("info"));
    return result;
}

void PluginManagerDialog::promptInstall(const QString& path)
{
    if (path.trimmed().isEmpty()) {
        return;
    }
    PluginInstallConfirmDialog dialog(previewInstall(path), this);
    dialog.setTheme(m_theme);
    if (dialog.exec() != QDialog::Accepted || dialog.choice() == PluginInstallConfirmDialog::Choice::Cancel) {
        return;
    }
    QString error;
    installFromPath(path,
                    dialog.choice() == PluginInstallConfirmDialog::Choice::InstallAndEnable,
                    true, dialog.conflictPolicy(), &error);
}

bool PluginManagerDialog::setPluginEnabled(const QString& id, bool enabled,
                                           TemplateImportConflictPolicy policy, QString* error)
{
    if (!m_manager) {
        if (error) {
            *error = QStringLiteral("未配置插件管理器");
        }
        return false;
    }
    if (m_busy) {
        if (error) {
            *error = QStringLiteral("正在处理其他操作，请稍候");
        }
        return false;
    }
    PluginEntry before;
    const bool hadEntry = findEntry(id, &before);
    const QString displayName = hadEntry ? orPlaceholder(before.name, before.id) : id;
    setOperationBusy(true, enabled ? QStringLiteral("正在启用插件…")
                                   : QStringLiteral("正在停用插件…"));
    QString enableError;
    PluginInstallResult summary;
    bool ok = false;
    if (enabled) {
        ok = m_manager->enablePlugin(id, policy, &enableError, &summary);
    } else {
        ok = m_manager->disablePlugin(id, &enableError);
    }
    setOperationBusy(false);
    if (!ok) {
        if (error) {
            *error = enableError;
        }
        showStatus(QStringLiteral("%1失败：%2")
                       .arg(enabled ? QStringLiteral("启用") : QStringLiteral("停用"),
                            orPlaceholder(enableError, QStringLiteral("未知错误"))),
                   QStringLiteral("error"));
        rebuildFromManager();
        return false;
    }
    if (enabled) {
        m_approvedEnableIds.insert(id);
    }
    if (error) {
        error->clear();
    }
    m_selectedId = id;
    rebuildFromManager();
    selectPlugin(id);
    if (enabled) {
        QString msg = QStringLiteral("已启用插件：%1").arg(displayName);
        if (summary.total > 0) {
            msg += QStringLiteral("（导入 %1 条模板，重命名 %2，覆盖 %3，跳过 %4）")
                       .arg(summary.imported)
                       .arg(summary.renamed)
                       .arg(summary.overwritten)
                       .arg(summary.skipped);
        }
        if (!summary.warnings.isEmpty()) {
            msg += QStringLiteral("；") + summary.warnings.join(QStringLiteral("；"));
        }
        showStatus(msg, QStringLiteral("success"));
    } else {
        showStatus(QStringLiteral("已停用插件：%1（已导入的模板会保留）").arg(displayName),
                   QStringLiteral("success"));
    }
    return true;
}

bool PluginManagerDialog::uninstallPluginById(const QString& id, bool removeTemplates,
                                              QString* error, int* removedTemplates,
                                              int* keptModifiedTemplates)
{
    if (!m_manager) {
        if (error) {
            *error = QStringLiteral("未配置插件管理器");
        }
        return false;
    }
    if (m_busy) {
        if (error) {
            *error = QStringLiteral("正在处理其他操作，请稍候");
        }
        return false;
    }
    PluginEntry before;
    findEntry(id, &before);
    const QString displayName = before.name.isEmpty() ? id : before.name;
    setOperationBusy(true, QStringLiteral("正在卸载插件…"));
    QString uninstallError;
    int removed = 0;
    int kept = 0;
    const bool ok = m_manager->uninstallPlugin(id, removeTemplates, &uninstallError, &removed, &kept);
    setOperationBusy(false);
    if (removedTemplates) {
        *removedTemplates = removed;
    }
    if (keptModifiedTemplates) {
        *keptModifiedTemplates = kept;
    }
    if (!ok) {
        if (error) {
            *error = uninstallError;
        }
        showStatus(QStringLiteral("卸载失败：%1").arg(orPlaceholder(uninstallError,
                                                                  QStringLiteral("未知错误"))),
                   QStringLiteral("error"));
        rebuildFromManager();
        return false;
    }
    if (error) {
        error->clear();
    }
    m_approvedEnableIds.remove(id);
    if (m_selectedId == id) {
        m_selectedId.clear();
        m_selectedPath.clear();
    }
    rebuildFromManager();
    QString msg = QStringLiteral("已卸载插件：%1").arg(displayName);
    if (removeTemplates || removed > 0 || kept > 0) {
        msg += QStringLiteral("（移除 %1 条模板，保留 %2 条本地修改）").arg(removed).arg(kept);
    }
    showStatus(msg, kept > 0 ? QStringLiteral("info") : QStringLiteral("success"));
    return true;
}

void PluginManagerDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    m_shownOnce = true;
    updateIcons();
    if (m_manager && !m_busy) {
        m_busy = true;
        m_manager->scan();
        m_busy = false;
        rebuildFromManager();
    }
}

void PluginManagerDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
    }
}

bool PluginManagerDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (event && event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        const bool isSpace = keyEvent->key() == Qt::Key_Space;
        const bool onToggleSurface = watched == m_list || watched == m_detailContent
            || watched == m_detailScroll || watched == m_detailFrame;
        if (isSpace && onToggleSurface && m_enabledToggle && m_enabledToggle->isEnabled()) {
            m_enabledToggle->click();
            keyEvent->accept();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

} // namespace qingmo
